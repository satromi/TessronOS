/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sl_main.c
 *	スライド: the objects a document links to, shown one at a time over
 *	the whole screen, as a program running as a process (design 11.11)
 *
 *	The document opened is the list of the slides (sl_deck.c). A slide
 *	is drawn by the same layout as the editors draw it, linked into this
 *	program (include/ts/tvport.h): its drawing calls are the kernel's,
 *	done on the environment of this program's window, and what its links
 *	show is asked of the kernel's store (lib/libtv/tv_src.c). The window
 *	is an ordinary one without a frame as large as the screen, and
 *	covers the message line too (WM_ATTR_SCREEN): the window manager
 *	takes the line down while it is open and puts it back after, however
 *	the program ends.
 *
 *	A slide that holds a <realtime> is played in this window by the
 *	player linked into this program (lib/librtplay, ts/rtplay.h), as a
 *	slide: fitted to the window as the slides are made for. What the
 *	person does goes to the slide's program first, and what the program
 *	asks of the slides comes back in the player's state (RTP_S_GO),
 *	asked for every tenth of a second while it plays.
 *
 *	The second button opens the slides' menu (SYSDEF_MENU_SLIDE), 実行
 *	for the link under the pointer as the shared part of the programs
 *	does it (lib/libtv/tv_vop.c, ts/tvvop.h); ジャンプ and 背景色変更 choose from a
 *	panel of the slides' data box (SYSDEF_BOX_SLIDE); 印刷 hands each
 *	slide's record to the desktop as a page (ts/uiprn.h). Nothing in the
 *	slides is changed.
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ts/ui.h>
#include <ts/uapp.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/uiprn.h>
#include <ts/hid.h>
#include <ts/time.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/tvsrc.h>
#include <ts/fn.h>
#include <ts/rtad.h>
#include <ts/rtplay.h>
#include <ts/slide.h>
#include <ts/wm.h>
#include <ts/tvvop.h>
#include <ts/tvwork.h>
#include "../dtask.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define SL_PAD		16		/* round a document on the slide, at life size */
#define RT_POLL_MS	100		/* how often a playing slide's program is asked what it wants */
#define SWIPE_X		80		/* how far across a press must go to be a swipe */
#define SWIPE_Y		60

#define PN_JUMP		1
#define PN_GROUND	2
#define P_LIST		11
#define P_CANCEL	101
#define P_OK		102

#define K_ENTER		0x28
#define K_ESC		0x29
#define K_BS		0x2A
#define K_SPACE		0x2C
#define K_HOME		0x4A
#define K_PGUP		0x4B
#define K_END		0x4D
#define K_PGDN		0x4E
#define K_RIGHT		0x4F
#define K_LEFT		0x50
#define K_DOWN		0x51
#define K_UP		0x52
#define K_KPENTER	0x58
#define M_CTRL		( HID_MOD_LCTRL | HID_MOD_RCTRL )

#define C_END		0x00000000U
#define C_END_TEXT	0x00FFFFFFU
#define C_FAIL		0x00FF0000U
#define C_WHITE		0x00FFFFFFU


/* ---------------------------------------------------------------- what it holds */

static TS_UUID	g_doc;			/* the document of the slides */
static UB	*g_name = (UB *)"";	/* the object's name, whole */
static TS_UUID	*g_page;		/* what its links point at, in order: as many as the links (and one more) */
static INT	g_n, g_cur;
static BOOL	g_end;			/* the screen after the last */
static INT	g_tw, g_th;		/* the screen the slides are made for */
static UW	g_back = TAD_COL_NONE;	/* round the slides: chosen in the menu */

static TS_UUID	g_win, g_ch;
static ID	g_kw, g_port;
static INT	g_gid, g_w, g_h;
static UI	g_ui;
static BOOL	g_closing;
static BOOL	g_down;
static INT	g_down_x, g_down_y;

/* the player of the slide shown, when it holds a <realtime> */
static RTPLAY	*g_rt;			/* the player, NULL none */
static INT	g_rt_page;
static UINT	g_rt_flags;		/* RTP_S_* as it said last */

/* the link under the pointer when the menu was opened, for 実行, and where it is drawn */
static T_VOBJ	g_link;
static T_DPRECT	g_link_box;
static BOOL	g_has_link;

/* when the key or press being answered happened (the notice's time, ns since start), 0 none */
static UD	g_input_at;

static void sl_draw( void );
static void sl_go( INT to );

/* ---------------------------------------------------------------- saying things */

#define SL_LOG	320			/* a line said on the console: a long name is cut there */

static void note( CONST char *s )
{
	char	line[SL_LOG];
	INT	n;

	n = snprintf(line, sizeof(line) - 1, "slide: %s", s);
	if ( n >= (INT)sizeof(line) - 1 ) {
		n = (INT)sizeof(line) - 2;
		while ( n > 0 && ( (UB)line[n] & 0xC0 ) == 0x80 ) n--;	/* never half a letter */
	}
	line[n++] = '\n';
	line[n] = 0;
	DLOG(APP, (CONST UB *)line);
}

/* A page's name, whole, in memory to free ("" of its own when it has none); NULL without memory */
static UB *page_name( CONST T_VOBJ *v )
{
	INT	n = tv_src_look(v, NULL, 0, NULL);
	UB	*b = (UB *)malloc(( n > 0 ) ? (size_t)n + 1 : 1);

	if ( b == NULL ) return NULL;
	b[0] = 0;
	if ( n > 0 && tv_src_look(v, b, n + 1, NULL) < 0 ) b[0] = 0;
	return b;
}

static UD now_ns( void )
{
	UD	t = 0;

	(void)ts_get_mono(&t);
	return t;
}

/* ---------------------------------------------------------------- the desktop */

/* The words of the next request and the last answer, as long as they are (dtask.h) */
static DTASK	g_dq;

/* A request to the desktop, its panels over this window; the answer waited for */
static ER ask_desktop( T_DTREQ *rq, T_DTANS *an, INT wait_ms )
{
	return dq_ask(&g_dq, rq, an, &g_win, wait_ms);
}

/* ---------------------------------------------------------------- the player */

static void rt_take( CONST RTP_HOW *st )
{
	g_rt_flags = st->flags;
	if ( ( st->flags & RTP_S_GO ) == 0 ) return;
	/* what the slide's program asked of the slides */
	if ( st->go == RT_ACT_NEXT ) {
		if ( g_end ) g_closing = TRUE;
		else sl_go(g_cur + 1);
	} else if ( st->go == RT_ACT_PREV ) {
		if ( g_end ) sl_go(g_n - 1);
		else if ( g_cur > 0 ) sl_go(g_cur - 1);
	} else if ( st->go == RT_ACT_INDEX ) {
		sl_go(st->go_n);
	}
}

/* Something done to the player; how it goes then taken. FALSE when there is no player */
static BOOL rt_do( UINT op, INT x, INT y )
{
	RTP_HOW	st;

	if ( g_rt == NULL ) return FALSE;
	if ( rtp_do(g_rt, op, x, y, &st) < E_OK ) return FALSE;
	rt_take(&st);
	return TRUE;
}

static void rt_end( void )
{
	if ( g_rt == NULL ) return;
	rtp_close(g_rt);
	g_rt = NULL;
	g_rt_flags = 0;
}

/* The slide shown played in this window, fitted to it as a slide is */
static BOOL rt_open( UW ground, UW paper )
{
	RTP_OPEN	o;

	memset(&o, 0, sizeof(o));
	o.gid = g_gid;
	o.kw = g_kw;
	o.port = g_port;
	o.area.right = g_w;
	o.area.bottom = g_h;
	o.ground = ground;
	o.paper = paper;
	o.slide = TRUE;
	o.tw = g_tw;
	o.th = g_th;
	o.slide_no = g_cur + 1;
	g_rt = rtp_open(&g_page[g_cur], 0, &o);
	if ( g_rt == NULL ) return FALSE;
	g_rt_page = g_cur;
	g_rt_flags = RTP_S_PLAYING;
	(void)rt_do(RTP_STATE, 0, 0);
	return TRUE;
}

/* ---------------------------------------------------------------- drawing */

/* Letters in the system's face, px tall */
static INT text( INT x, INT y, CONST char *s, UW col, INT px, BOOL measure )
{
	ID	fid = fn_system();

	if ( fid <= 0 || fn_set_size(fid, px) < E_OK ) return 0;
	return measure ? fn_width(fid, (CONST UB *)s) : fn_draw(g_gid, fid, x, y, (CONST UB *)s, col);
}

/* A line of words in the middle of the window */
static void centre( CONST char *s, UW col, INT px )
{
	INT	w = text(0, 0, s, col, px, TRUE);

	(void)text(( g_w - w ) / 2, g_h / 2 + px / 3, s, col, px, FALSE);
}

/* A link to an object, as the slides' document has it: only which object */
static void link_to( CONST TS_UUID *id, T_VOBJ *v )
{
	memset(v, 0, sizeof(*v));
	v->target = *id;
	v->disp = TAD_D_DEFAULT;
}

/* The slide's own colour: its window's background colour, or white */
static UW page_paper( void )
{
	T_VOBJ	v = { .recno = 0 };
	UW	paper = C_WHITE;

	link_to(&g_page[g_cur], &v);
	if ( tv_src_look(&v, NULL, 0, &paper) < 0 || paper == TV_PAPER_LOOK ) paper = C_WHITE;
	return paper;
}

/* One slide drawn into area, magnified z / den; FALSE when there was nothing to draw */
static BOOL draw_page( INT gid, CONST TS_UUID *page, CONST T_DPRECT *area, INT z, INT den, UW paper )
{
	T_TAD	*rec = tv_src_get(page, 0);
	T_TVDOC	*d;
	T_TVFIG	*f;

	if ( !sl_model(rec, &d, &f) ) return FALSE;
	tv_src_self(page);
	tv_src_prefetch(rec);
	if ( f != NULL ) {
		f->zoom = z;
		f->zoom_den = den;
		(void)tv_fig_draw(gid, f, area, 0, 0, rec, paper);
		tv_fig_free(f);
	} else {
		T_DPRECT	r = *area;
		INT		pad = SL_PAD * z / den;

		r.left += pad;
		r.top += pad;
		r.right -= pad;
		d->zoom = z;
		d->zoom_den = den;
		(void)tv_doc_draw(gid, d, &r, 0, rec, paper);
		tv_doc_free(d);
	}
	tv_src_self(NULL);
	return TRUE;
}

/* The link a slide shows at a place of the window, when there is one, and where it is drawn (box NULL: not wanted) */
static BOOL link_at( INT x, INT y, T_VOBJ *v, T_DPRECT *box )
{
	T_DPRECT	area, r;
	T_TAD		*rec;
	T_TVDOC		*d;
	T_TVFIG		*f;
	INT		z, den;
	ER		er = E_NOEXS;

	if ( g_end ) return FALSE;
	rec = tv_src_get(&g_page[g_cur], 0);
	if ( !sl_model(rec, &d, &f) ) return FALSE;
	z = sl_fit(g_w, g_h, g_tw, g_th, &area, &den);
	if ( f != NULL ) {
		f->zoom = z;
		f->zoom_den = den;
		er = tv_fig_at(f, &area, 0, 0, rec, x, y, v, box, NULL);
		tv_fig_free(f);
	} else {
		INT	pad = SL_PAD * z / den;

		r = area;
		r.left += pad;
		r.top += pad;
		r.right -= pad;
		d->zoom = z;
		d->zoom_den = den;
		er = tv_doc_at(d, &r, 0, rec, x, y, v, box, NULL);
		tv_doc_free(d);
	}
	return (BOOL)( er >= E_OK );
}

static void sl_draw( void )
{
	T_DPRECT	all, area;
	INT		z, den;
	UW		paper, ground;
	UB		*name;
	char		msg[SL_LOG];
	T_TAD		*rec;
	T_VOBJ		v = { .recno = 0 };
	UD		t0 = now_ns(), f0 = tv_fn_calls();
	T_TVSRCSTAT	s0, s1;

	tv_src_stat(&s0);
	all.left = all.top = 0;
	all.right = g_w;
	all.bottom = g_h;
	if ( g_end ) {
		rt_end();
		dp_fill_rect(g_gid, &all, C_END);
		centre("マウスクリックでスライドを終了します", C_END_TEXT, 24);
		(void)wm_msg_put("スライド終了");
		(void)wm_obj_flush(g_kw, NULL);
		return;
	}
	paper = page_paper();
	/* round the slide: what the menu chose, else the slide's own colour */
	ground = ( g_back != TAD_COL_NONE ) ? g_back : paper;
	link_to(&g_page[g_cur], &v);
	name = page_name(&v);
	z = sl_fit(g_w, g_h, g_tw, g_th, &area, &den);
	rec = tv_src_get(&g_page[g_cur], 0);
	if ( g_rt != NULL && g_rt_page != g_cur ) rt_end();
	if ( sl_has_rt(rec) ) {
		if ( g_rt == NULL ) {
			dp_fill_rect(g_gid, &all, ground);
			if ( !rt_open(ground, paper) ) {
				/* no player: the slide shown as it stands, still */
				dp_fill_rect(g_gid, &area, paper);
				(void)draw_page(g_gid, &g_page[g_cur], &area, z, den, paper);
			}
		} else {
			(void)rt_do(RTP_REDRAW, 0, 0);
		}
	} else {
		rt_end();
		dp_fill_rect(g_gid, &all, ground);
		dp_fill_rect(g_gid, &area, paper);
		if ( !draw_page(g_gid, &g_page[g_cur], &area, z, den, paper) ) {
			snprintf(msg, sizeof(msg), "スライド「%s」の読み込みに失敗しました", ( name != NULL ) ? (char *)name : "");
			centre(msg, C_FAIL, 20);
		}
	}
	/* "2 / 5: name" kept as the message, the slide's place, for when the line is up */
	snprintf(msg, sizeof(msg), "%d / %d: %s", g_cur + 1, g_n, ( name != NULL ) ? (char *)name : "");
	(void)wm_msg_put(msg);		/* the message line: what fits of it */
	free(name);
	snprintf(msg, sizeof(msg), "%d of %d zoom %d/%d at %d,%d %dx%d%s", g_cur + 1, g_n, z, den,
		 area.left, area.top, area.right - area.left, area.bottom - area.top,
		 ( g_rt != NULL ) ? " playing" : "");
	note(msg);
	(void)wm_obj_flush(g_kw, NULL);
	tv_src_stat(&s1);
	snprintf(msg, sizeof(msg), "drew %d in %d us", g_cur + 1, (INT)( ( now_ns() - t0 ) / 1000 ));
	note(msg);
	if ( g_input_at != 0 ) {
		/* from the key or the press, as the keyboard or the pointer told it, to the page shown */
		snprintf(msg, sizeof(msg), "input to screen %d us", (INT)( ( now_ns() - g_input_at ) / 1000 ));
		note(msg);
		g_input_at = 0;
	}
	/* of the calls of the system the drawing made: the letters, the looks of links, the reading of records */
	snprintf(msg, sizeof(msg), "calls %d text %d look %d read", (INT)( tv_fn_calls() - f0 ),
		 (INT)( s1.asks - s0.asks ), (INT)( s1.reads - s0.reads ));
	note(msg);
}

/* ---------------------------------------------------------------- moving through them */

static void sl_go( INT to )
{
	if ( to >= g_n ) {
		g_end = TRUE;
	} else {
		g_end = FALSE;
		g_cur = ( to < 0 ) ? 0 : to;
	}
	sl_draw();
}

/* The next step: the next slide, or after the last the end, and after the end closed */
static void sl_next( void )
{
	if ( g_end ) {
		g_closing = TRUE;
		return;
	}
	sl_go(g_cur + 1);
}

static void sl_prev( void )
{
	if ( g_end ) {
		sl_go(g_n - 1);
	} else if ( g_cur > 0 ) {
		sl_go(g_cur - 1);
	}
}

/*
 * One of a list chosen in a panel of the slides' data box, over the
 * window: its index, or -1 when it was put away
 */
static INT choose( INT panel, CONST char *const *names, INT n, INT at )
{
	UI	q;
	T_OBNTM	m;
	INT	num, ev, done = 0, got = -1;

	if ( ui_dlg_open(&g_ui, panel, &q) < E_OK ) return -1;
	ui_names(&q, P_LIST, names, n);
	if ( at >= 0 ) ui_set_value(&q, P_LIST, at + 1);	/* a list's value counts its rows from 1, 0 none */
	while ( done == 0 ) {
		ev = ( ui_wait(&g_ui, &m, TMO_FEVR) >= E_OK ) ? ui_dlg_take(&q, &m, &num) : UI_EV_CLOSE;
		switch ( ev ) {
		case UI_EV_BUTTON:
			done = ( num == P_OK ) ? 1 : -1;
			break;
		case UI_EV_CLOSE:
			done = -1;
			break;
		case UI_EV_NONE:
			if ( m.event == OB_E_KEY && ( m.code == K_ENTER || m.code == K_KPENTER ) ) done = 1;
			break;
		case UI_EV_OTHER:
			if ( m.event == OB_E_CLOSE || m.event == OB_E_DELETE ) {
				g_closing = TRUE;
				done = -1;
			}
			break;
		default:
			break;
		}
	}
	if ( done > 0 ) got = ui_value(&q, P_LIST) - 1;
	ui_dlg_close(&q);
	return ( got >= 0 && got < n ) ? got : -1;
}

/* ジャンプ: the slides by their names, one chosen */
static void sl_jump( void )
{
	char	**names = (char **)calloc((size_t)g_n, sizeof(char *));
	INT	i, at;

	if ( names == NULL ) return;
	for ( i = 0; i < g_n; i++ ) {
		UB	*nm;
		T_VOBJ	v = { .recno = 0 };
		size_t	l;

		link_to(&g_page[i], &v);
		nm = page_name(&v);
		l = ( ( nm != NULL ) ? strlen((char *)nm) : 0 ) + 16;
		names[i] = (char *)malloc(l);
		if ( names[i] != NULL ) snprintf(names[i], l, "%d. %s", i + 1, ( nm != NULL ) ? (char *)nm : "");
		free(nm);
	}
	at = choose(PN_JUMP, (CONST char *const *)names, g_n, g_end ? g_n - 1 : g_cur);
	for ( i = 0; i < g_n; i++ ) free(names[i]);
	free(names);
	if ( g_closing ) return;
	if ( at >= 0 ) sl_go(at);
	else sl_draw();
}

/* 背景色変更: what is round the slides, for as long as the window is open */
static void sl_ground( void )
{
	static CONST char *CONST names[4] = { "白", "黒", "グレー", "青" };
	static CONST UW		cols[4] = { 0x00FFFFFFU, 0x00000000U, 0x00808080U, 0x00000080U };
	INT			at = choose(PN_GROUND, names, 4, -1);

	if ( at >= 0 ) g_back = cols[at];
	if ( !g_closing ) sl_draw();
}

/*
 * 印刷 asked of the desktop and not answered yet (ts/tvwork.h,
 * TV_PRINTS): the answer comes when 基本印刷 has printed or been put
 * away, and the window goes on being drawn and worked meanwhile
 */
static TV_PRINTS	g_prn;

static void printed( ER er, void *arg )
{
	char	s[48];

	snprintf(s, sizeof(s), "print answered %d", (INT)er);
	note(s);
}

/* 印刷: each slide's record a page, handed to the desktop to print; its answer comes later */
static void sl_print( void )
{
	T_UIPRN	*up = tw_print_room(&g_prn);
	T_DTREQ	rq;
	ER	er;
	INT	i;
	char	s[64];

	if ( up == NULL ) {
		(void)wm_msg_put("前の印刷が終わってから印刷してください");
		return;
	}
	er = ui_prn_open(up, &g_doc);
	for ( i = 0; er >= E_OK && i < g_n; i++ ) {
		SZ	len = 0;
		UB	*x = tv_src_read(&g_page[i], 0, &len);

		if ( x == NULL ) continue;
		er = ui_prn_page(up, x, (INT)len);
		free(x);
	}
	if ( er >= E_OK ) er = ui_prn_ready(up);
	snprintf(s, sizeof(s), "print %d pages (%d)", up->pages, (INT)er);
	note(s);
	if ( er >= E_OK ) {
		memset(&rq, 0, sizeof(rq));
		rq.req = DT_RQ_PRINT;
		rq.target = up->obj;
		(void)dq_part(&g_dq, DT_TAIL_NAME, g_name, -1);
		/* the person works the desktop's panels: answered whenever that ends */
		er = dq_print(&g_dq, &g_prn, up, &rq, &g_win, g_port, printed, NULL);
		note(( er >= E_OK ) ? "print asked" : "print not asked");
	} else {
		ui_prn_close(up);
	}
	sl_draw();
}

/* ---------------------------------------------------------------- the menu */

/*
 * 実行 for a link of a slide, as the shared part does it for every
 * program (ts/tvvop.h): the slides are only shown, so nothing of a link
 * is written back, and the menu has 実行 alone of its items
 */
static BOOL vop_put( T_TVLINK *l, UINT what, CONST T_TVPUT *p )
{
	(void)l; (void)what; (void)p;
	return FALSE;
}

static void vop_put_copy( T_TVLINK *l, CONST TS_UUID *copy, UINT why )
{
	(void)l; (void)copy; (void)why;
}

static CONST T_TVVOP *sl_vop( void )
{
	static T_TVVOP	h;
	static DQTV	d;

	if ( h.put == NULL ) {
		dq_tv_asker(&h.ask, &d, &g_dq, &g_win, NULL);
		h.note = note;
		h.put = vop_put;
		h.put_copy = vop_put_copy;
	}
	return &h;
}

static void sl_tvlink( T_TVLINK *l )
{
	tv_vop_vobj(l, &g_link, &g_link_box);
	l->app = (void *)&g_link;
}

static void command( CONST char *code, INT index )
{
	if ( strcmp(code, "close") == 0 ) g_closing = TRUE;
	else if ( strcmp(code, "slide.next") == 0 ) sl_next();
	else if ( strcmp(code, "slide.prev") == 0 ) sl_prev();
	else if ( strcmp(code, "slide.jump") == 0 ) sl_jump();
	else if ( strcmp(code, "slide.refresh") == 0 ) {
		rt_end();		/* shown again from its start, read again */
		tv_src_forget(NULL);
		sl_draw();
	} else if ( strcmp(code, "slide.bg") == 0 ) sl_ground();
	else if ( strcmp(code, "print") == 0 ) {
		rt_end();
		sl_print();
	} else if ( g_has_link ) {
		T_TVLINK	l;

		sl_tvlink(&l);
		(void)tv_vop_command(sl_vop(), &l, code, index);
	}
}

static void menu( CONST T_OBNTM *m )
{
	TS_UUID	def;
	T_MNSEL	sel;
	ID	mid;
	BOOL	chosen;
	char	s[MN_CODE_MAX + 16];

	if ( ui_uuid(SYSDEF_MENU_SLIDE, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	g_has_link = link_at(m->x, m->y, &g_link, &g_link_box);
	if ( g_has_link ) {
		T_TVLINK	l;

		sl_tvlink(&l);
		note( tv_vop_menu(sl_vop(), mid, &l) > 0 ? "exec menu on" : "exec menu grey" );
	} else {
		(void)tv_vop_menu(sl_vop(), mid, NULL);
		note("exec menu grey");
	}
	note("menu");
	chosen = (BOOL)( mn_pop_men(mid, g_kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( chosen ) {
		snprintf(s, sizeof(s), "chosen %s", (char *)sel.code);
		note(s);
		command((CONST char *)sel.code, sel.index);
	}
}

/* ---------------------------------------------------------------- what the person does */

static void sl_key( UINT code )
{
	switch ( code ) {
	case K_RIGHT: case K_DOWN: case K_PGDN: case K_SPACE: case K_ENTER: case K_KPENTER:
		sl_next();
		break;
	case K_LEFT: case K_UP: case K_PGUP: case K_BS:
		sl_prev();
		break;
	case K_HOME:
		sl_go(0);
		break;
	case K_END:
		sl_go(g_n - 1);
		break;
	case K_ESC:
		g_closing = TRUE;
		break;
	default:
		break;
	}
}

static void key( CONST T_OBNTM *m )
{
	BOOL	up = (BOOL)( ( m->mods & OB_KEY_UP ) != 0 );

	if ( up ) {
		if ( g_rt != NULL ) (void)rt_do(RTP_KEY, (INT)m->code, RTP_KEY_UP);
		return;
	}
	if ( ( m->mods & M_CTRL ) != 0 ) {
		/* the letters of the menu's items */
		switch ( wm_key_char(m->code, 0) ) {
		case 'n': case 'N':	command("slide.next", 0);	break;
		case 'p': case 'P':	command("slide.prev", 0);	break;
		case 'j': case 'J':	command("slide.jump", 0);	break;
		case 'e': case 'E':	command("close", 0);		break;
		default:		break;
		}
		return;
	}
	if ( g_rt != NULL && !g_end ) {
		/* the program's own key first; a program waiting to be begun is begun by Space and Enter */
		if ( rt_do(RTP_KEY, (INT)m->code, RTP_KEY_MINE) && ( g_rt_flags & RTP_S_TAKEN ) != 0 ) return;
		if ( ( g_rt_flags & RTP_S_WAITING ) != 0 && ( m->code == K_SPACE || m->code == K_ENTER ) ) {
			(void)rt_do(RTP_TOGGLE, 0, 0);
			return;
		}
		(void)rt_do(RTP_KEY, (INT)m->code, 0);
	}
	sl_key(m->code);
}

static void press( CONST T_OBNTM *m )
{
	T_VOBJ	v = { .recno = 0 };

	g_down = TRUE;
	g_down_x = m->x;
	g_down_y = m->y;
	if ( g_rt != NULL && !g_end ) {
		/* a program waiting to be begun is begun; a click it waits for is its */
		if ( ( g_rt_flags & RTP_S_WAITING ) != 0 ) {
			(void)rt_do(RTP_TOGGLE, 0, 0);
			return;
		}
		if ( rt_do(RTP_PRESS, m->x, m->y) && ( g_rt_flags & RTP_S_TAKEN ) != 0 ) return;
	}
	/* a press on a link does not turn the page */
	tad_vobj_init(&v);
	if ( link_at(m->x, m->y, &v, NULL) ) {
		tad_vobj_clear(&v);
		return;
	}
	tad_vobj_clear(&v);
	sl_next();
}

static void released( CONST T_OBNTM *m )
{
	INT	dx = m->x - g_down_x, dy = m->y - g_down_y;

	if ( !g_down ) return;
	g_down = FALSE;
	if ( g_rt != NULL && rt_do(RTP_RELEASE, m->x, m->y) && ( g_rt_flags & RTP_S_TAKEN ) != 0 ) return;
	/* a swipe across the slide, when its program does not take it */
	if ( ( dx > SWIPE_X || dx < -SWIPE_X ) && ( dy < SWIPE_Y && dy > -SWIPE_Y ) ) {
		if ( dx < 0 ) sl_next();
		else sl_prev();
	}
}

/* The window's work area as it is now */
static void work_size( void )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	if ( ob_rea_rec(g_kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		g_w = wp.wright - wp.wleft;
		g_h = wp.wbottom - wp.wtop;
	}
	g_ui.w = g_w;
	g_ui.h = g_h;
}

static void watch_gone( CONST TS_UUID *id );

static void event( CONST T_OBNTM *m )
{
	if ( tw_print_event(&g_prn, m) ) return;	/* 印刷 answered */
	if ( memcmp(&m->uuid, &g_win, sizeof(TS_UUID)) != 0 ) {
		/* a slide or the document changed: what was read of it is read again */
		if ( m->event == OB_E_CHANGE ) {
			tv_src_forget(&m->uuid);
			sl_draw();
		} else if ( m->event == OB_E_DETACH ) {
			/* its medium went: the key let go, what was read of it kept on the screen */
			watch_gone(&m->uuid);
		} else if ( m->event == OB_E_DELETE ) {
			/* the document of the slides gone: the window goes with it; a slide gone is shown as it fails */
			if ( memcmp(&m->uuid, &g_doc, sizeof(TS_UUID)) == 0 ) {
				g_closing = TRUE;
			} else {
				if ( g_rt != NULL && memcmp(&m->uuid, &g_page[g_rt_page], sizeof(TS_UUID)) == 0 ) rt_end();
				tv_src_forget(&m->uuid);
				sl_draw();
			}
		}
		return;
	}
	switch ( m->event ) {
	case OB_E_CLOSE:
	case OB_E_DELETE:
		g_closing = TRUE;
		break;
	case OB_E_PRESS:
		if ( m->code == 1 ) menu(m);
		else if ( m->code == 0 ) {
			g_input_at = m->when;
			press(m);
			g_input_at = 0;
		}
		break;
	case OB_E_RELEASE:
		if ( m->code == 0 ) released(m);
		break;
	case OB_E_MOVE:
		if ( g_rt != NULL ) (void)rt_do(RTP_MOVE, m->x, m->y);
		break;
	case OB_E_KEY:
		if ( ( m->mods & OB_KEY_UP ) == 0 ) g_input_at = m->when;
		key(m);
		g_input_at = 0;
		break;
	case OB_E_WHEEL:
		if ( m->code != HID_WHEEL_V ) break;	/* the slides go one way: across is let go */
		if ( m->dz < 0 ) sl_next();
		else if ( m->dz > 0 ) sl_prev();
		break;
	case OB_E_REDRAW:
		work_size();
		if ( g_rt != NULL ) (void)rt_do(RTP_AREA, g_w, g_h);
		sl_draw();
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- start and end */

/* Notices of changes to an object, at the window's channel */
static TS_UUID	*g_watched;		/* the document and each page: room for g_n + 1 */
static ID	*g_watch_key;
static INT	g_nwatched;

static void watch( CONST TS_UUID *id )
{
	T_OBNTF	req;
	ID	k;
	INT	i;

	for ( i = 0; i < g_nwatched; i++ ) {
		if ( memcmp(&g_watched[i], id, sizeof(TS_UUID)) == 0 ) return;
	}
	if ( g_watched == NULL || g_nwatched > g_n ) return;
	k = ob_opn_obj(id, OB_OP_READ | OB_OP_ATRRD);	/* that it changed is told to one who may read its attributes */
	if ( k <= 0 ) return;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_DELETE | OB_E_DETACH;
	req.id = 1;
	(void)ob_ntf_evt(k, OB_REC_ANY, &req, g_port);
	/*
	 * the request goes with the key: the key is kept until the program
	 * ends, or until the medium of the object goes (OB_E_DETACH), when it
	 * is let go at once so that the volume is not held (design 11.26)
	 */
	g_watch_key[g_nwatched] = k;
	g_watched[g_nwatched++] = *id;
}

/* The medium of a watched object went: its key closed */
static void watch_gone( CONST TS_UUID *id )
{
	INT	i;

	for ( i = 0; i < g_nwatched; i++ ) {
		if ( memcmp(&g_watched[i], id, sizeof(TS_UUID)) == 0 ) break;
	}
	if ( i >= g_nwatched ) return;
	(void)ob_cls_obj(g_watch_key[i]);
	g_nwatched--;
	g_watched[i] = g_watched[g_nwatched];
	g_watch_key[i] = g_watch_key[g_nwatched];
}

static ER win_open( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	char	json[200], shown[TS_UUID_STRLEN + 1];

	ts_uuid_text(&g_doc, shown);
	/* the whole screen, the message line too, with no frame */
	/* on the screen new windows open on: a rectangle from its corner tells which */
	snprintf(json, sizeof(json), "{\"rect\":[%d,%d,%d,%d],\"attr\":%d,\"full\":1,\"icon\":\"%s\",\"shows\":\"%s\"}",
		 wm_new_x(0), wm_new_y(0), wm_new_x(640), wm_new_y(480), WM_ATTR_SCREEN, SYSDEF_PROG_SLIDE, shown);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = g_name;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	if ( ob_cre_obj(&c, &g_win) < E_OK ) return E_OBJ;
	g_kw = ob_opn_obj(&g_win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	g_gid = ( g_kw > 0 ) ? wm_obj_gid(g_kw) : E_ID;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY | OB_E_REDRAW
		   | OB_E_DELETE | OB_E_WHEEL;
	req.flags = OB_N_KEYUP;		/* a key let go goes to a playing slide's program */
	if ( g_kw <= 0 || g_gid < 0 || ob_ntf_evt(g_kw, OB_REC_ANY, &req, g_port) <= 0 ) {
		if ( g_kw > 0 ) ob_cls_obj(g_kw);
		(void)ob_del_obj(&g_win);
		g_kw = 0;
		return E_OBJ;
	}
	g_ui.kw = g_kw;
	g_ui.port = g_port;
	(void)ui_uuid(SYSDEF_BOX_SLIDE, &g_ui.box);
	work_size();
	return E_OK;
}

int main( void )
{
	T_OBCRE	c;
	T_OBNTM	m;
	T_OBREF	ref;
	T_TAD	*rec;
	SZ	asz = 0;
	UD	t0 = now_ns();
	char	s[160];
	INT	i, nlink;

	if ( ts_get_arg(&g_doc, sizeof(g_doc)) < (SZ)sizeof(g_doc) || ob_ref_obj(&g_doc, &ref) < E_OK ) {
		note("no object to open");
		(void)wm_msg_put("スライドを開けません");
		return 1;
	}
	{
		UB	*nm = ui_obj_name(&g_doc);

		if ( nm != NULL ) g_name = nm;	/* kept while it runs */
	}
	tv_src_init();
	rec = tv_src_get(&g_doc, 0);
	if ( rec == NULL ) {
		note("the object cannot be read");
		(void)wm_msg_put("スライドを開けません");
		return 2;
	}
	/* the links are counted first, and the table made for as many */
	nlink = sl_pages(rec, NULL, 0, &g_tw, &g_th);
	g_page = (TS_UUID *)calloc((size_t)nlink + 1, sizeof(TS_UUID));
	g_watched = (TS_UUID *)calloc((size_t)nlink + 2, sizeof(TS_UUID));
	g_watch_key = (ID *)calloc((size_t)nlink + 2, sizeof(ID));
	if ( g_page == NULL || g_watched == NULL || g_watch_key == NULL ) {
		note("no memory");
		(void)wm_msg_put("メモリが足りないため、スライドを開けません");
		return 4;
	}
	g_n = sl_pages(rec, g_page, nlink, &g_tw, &g_th);
	if ( g_n <= 0 && sl_has_rt(rec) ) {
		/* a program of its own and no links: the one slide is itself, at the size it is made for */
		g_page[0] = g_doc;
		g_n = 1;
		sl_scene_size(rec, &g_tw, &g_th);
	}
	snprintf(s, sizeof(s), "%d pages, made for %d x %d", g_n, g_tw, g_th);
	note(s);
	if ( g_n <= 0 ) {
		(void)wm_msg_put("スライドがありません。仮身を追加してください");
		return 0;
	}
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	g_port = ( ob_cre_obj(&c, &g_ch) >= E_OK ) ? ob_opn_obj(&g_ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) : E_NOEXS;
	if ( g_port <= 0 ) {
		note("no channel");
		return 3;
	}
	if ( win_open() < E_OK ) {
		note("no window");
		ob_cls_obj(g_port);
		(void)ob_del_obj(&g_ch);
		return 3;
	}
	tv_src_host(&g_doc);
	watch(&g_doc);
	for ( i = 0; i < g_n; i++ ) watch(&g_page[i]);
	sl_draw();
	snprintf(s, sizeof(s), "up in %d us", (INT)( ( now_ns() - t0 ) / 1000 ));
	note(s);

	while ( !g_closing ) {
		ER	er;
		TMO	tmo = ( g_rt != NULL ) ? RT_POLL_MS : TMO_FEVR;

		er = ob_rea_tmo(g_port, 0, 0, &m, sizeof(m), &asz, tmo);
		if ( er >= E_OK ) {
			event(&m);
			(void)tw_print_event(&g_prn, NULL);
		} else if ( er == E_TMOUT && g_rt != NULL ) {
			/* what a playing slide's program asks of the slides */
			(void)rt_do(RTP_STATE, 0, 0);
		} else if ( er != E_TMOUT ) {
			break;
		}
	}
	rt_end();
	tw_print_drop(&g_prn);
	if ( g_kw > 0 ) ob_cls_obj(g_kw);
	(void)ob_del_obj(&g_win);
	ob_cls_obj(g_port);
	(void)ob_del_obj(&g_ch);
	(void)wm_msg_put(NULL);
	note("closed");
	return 0;
}
