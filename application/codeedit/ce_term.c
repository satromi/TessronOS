/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_term.c
 *	コード編集: the terminal under the window (design 11.36)
 *
 *	A window with a frame and no title, subordinate to the main one
 *	("sub" in its metadata): the window manager keeps it in front of the
 *	main window and carries it when that moves, and the program puts it
 *	again under the main window, as wide, when that changes size. Its
 *	height is the person's, by its frame. The screen is an xterm-like
 *	terminal (lt_vt.c) on a pseudo terminal (lt_pty.c) with a shell on
 *	it: bash when bin has it, tsh otherwise, both found by their links'
 *	names in bin. What is typed goes to the shell as a terminal sends
 *	it, through かな漢字変換 (lt_ime.c). When the shell ends, Enter starts
 *	it again.
 *
 *	The first button takes a stretch of the screen, and a click on an
 *	address opens it in the browser (lt_clip.c). The menu opened on the
 *	terminal is the program's, its 〈編集〉 working on the terminal:
 *	トレーへ複写 (Ctrl+C while there is a stretch; with none Ctrl+C goes to
 *	the shell as ^C) copies the stretch to the tray, トレーから複写
 *	(Ctrl+V) gives the tray's text to the shell, and 〈開く〉 opens the
 *	address where the menu was opened. What the shell puts in the
 *	clipboard (OSC 52) goes into the tray.
 */

#include "ce.h"
#include <ts/hid.h>
#include <ts/proc.h>
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define TERM_ATTR	( WM_ATTR_FRAME | WM_ATTR_RESIZE | WM_ATTR_RBAR )
#define TERM_MIN_H	( 3 * LT_LH + 2 * LT_PAD )
#define KEY_C		0x06
#define KEY_V		0x19

EXPORT BOOL	ce_term_menu = FALSE;


LOCAL LTWIN	tw;
LOCAL BOOL	have = FALSE;		/* the window was made */
LOCAL BOOL	shown = FALSE;
LOCAL INT	term_h = CE_TERM_H;
LOCAL LTVT	vt;
LOCAL LTPTY	pty = { -1, 0, { { 0 } }, 0, 0, 0 };
LOCAL LTIME	ime;
LOCAL BOOL	running = FALSE;	/* the shell is running */
LOCAL BOOL	more = FALSE;
LOCAL BOOL	whole = TRUE;		/* the whole screen to be drawn next */
LOCAL INT	menu_x, menu_y;		/* where the menu was opened */
LOCAL INT	told_back = -1;		/* the view's place last said (DLOG of APP) */

/*
 * The environment of the shell; LINES, COLUMNS and HOME, the person's own
 * object, are added by lt_pty_start, which puts HOME's .local/bin before
 * bin: the person's own programs go there (XDG), as Claude Code's
 * installer puts claude. The shell starts in HOME.
 */
LOCAL CONST char *const shell_env[] = {
	"PATH=/bin", "TERM=tessron", "COLORTERM=truecolor",
	"LANG=ja_JP.UTF-8", NULL
};

/* ---------------------------------------------------------------- the shell */

/* A program linked from bin by this name */
LOCAL BOOL in_bin( CONST char *name, TS_UUID *p_u )
{
	TS_UUID	bin, *ids = NULL;
	INT	n, i;
	BOOL	hit = FALSE;

	if ( ui_uuid(SYSDEF_BIN, &bin) < E_OK || ( n = ui_lst_lnk(&bin, &ids) ) <= 0 ) {
		free(ids);
		return FALSE;
	}
	for ( i = 0; i < n && !hit; i++ ) {
		UB	*nm = ui_obj_name(&ids[i]);

		if ( nm != NULL && strcmp((char *)nm, name) == 0 ) {
			*p_u = ids[i];
			hit = TRUE;
		}
		free(nm);
	}
	free(ids);
	return hit;
}

/* What is typed or pasted to the shell: the view back at the screen, as a terminal's goes */
LOCAL void typed( CONST UB *s, INT n )
{
	if ( !running || n <= 0 ) return;
	lt_vt_wind(&vt, -vt.back);
	lt_pty_write(&pty, s, n);
}

/* What the pointer and the wheel report to the program: the view stays where it is */
LOCAL void put_report( void *arg, CONST UB *s, INT n )
{
	if ( running ) lt_pty_write(&pty, s, n);
}

LOCAL void put_letters( void *arg, CONST UB *s, INT n )
{
	typed(s, n);
}

LOCAL void say_screen( CONST char *s )
{
	lt_vt_put(&vt, (CONST UB *)s, (INT)strlen(s));
	whole = TRUE;
}

LOCAL void shell_start( void )
{
	TS_UUID	prog;
	CONST char *name = "bash";
	UB	*argv[1];
	ER	er;

	if ( !in_bin(name, &prog) ) {
		name = "tsh";
		if ( !in_bin(name, &prog) ) {
			say_screen("シェル(bash、tsh)が bin にありません\r\n");
			return;
		}
	}
	argv[0] = (UB *)name;
	er = lt_pty_start(&pty, ce_win.port, &prog, (CONST UB *)name, 1, argv, shell_env,
			  NULL, vt.rows, vt.cols, 0);
	if ( er < E_OK ) {
		say_screen("シェルを起動できません\r\n");
		DLOG(APP, "codeedit: shell %s not started (%d)\n", name, (int)er);
		fflush(stdout);
		return;
	}
	running = TRUE;
	DLOG(APP, "codeedit: shell %s started\n", name);
	fflush(stdout);
}

LOCAL void shell_ended( void )
{
	(void)ce_term_pump();
	lt_pty_ended(&pty);
	lt_pty_close(&pty);
	running = FALSE;
	more = FALSE;
	say_screen("\r\n[シェルが終了しました。Enter で起動し直します]\r\n");
	ce_say("codeedit: shell ended\n");
}

/* ---------------------------------------------------------------- the window */

/* The screen as large as the window holds, and the pseudo terminal told */
LOCAL void fit( void )
{
	INT	rows, cols;

	lt_vt_fit(&vt, &tw, &rows, &cols);
	if ( rows != vt.rows || cols != vt.cols ) {
		lt_vt_resize(&vt, rows, cols);
		if ( running ) lt_pty_size(&pty, rows, cols);
	}
	whole = TRUE;
}

EXPORT BOOL ce_term_open( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	char	json[256], ws[40];
	INT	l = ce_win.pos.left, r = ce_win.pos.right, t = ce_win.pos.bottom;

	(void)ts_uuid_to_str(&ce_win.win, ws, sizeof(ws));
	snprintf(json, sizeof(json), "{\"rect\":[%d,%d,%d,%d],\"attr\":%d,\"sub\":\"%s\"}",
		 l, t, r, t + term_h, TERM_ATTR, ws);
	memset(&tw, 0, sizeof(tw));
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"端末";
	c.json = (CONST UB *)json;
	c.jsonsz = (INT)strlen(json);
	if ( ob_cre_obj(&c, &tw.win) < E_OK ) return FALSE;
	have = TRUE;
	tw.kw = ob_opn_obj(&tw.win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	tw.gid = ( tw.kw > 0 ) ? wm_obj_gid(tw.kw) : E_ID;
	tw.port = ce_win.port;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY | OB_E_REDRAW | OB_E_DELETE
		   | OB_E_WHEEL | OB_E_SCROLL;
	req.id = CE_ID_TERM;
	if ( tw.kw <= 0 || tw.gid < 0 || ob_ntf_evt(tw.kw, OB_REC_ANY, &req, ce_win.port) <= 0 ) {
		ce_term_close();
		return FALSE;
	}
	shown = TRUE;
	lt_vt_colours(&vt, CE_INK, CE_GROUND);
	vt.on_clip = lt_clip_osc52;		/* kept by lt_vt_init */
	lt_vt_init(&vt, NULL, 24, 80);
	fit();
	lt_ime_init(&ime, put_letters, NULL);
	shell_start();
	ce_term_draw(TRUE);
	return TRUE;
}

EXPORT void ce_term_place( void )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	if ( !have || ob_rea_rec(tw.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) < E_OK ) return;
	if ( wp.left == ce_win.pos.left && wp.right == ce_win.pos.right && wp.top == ce_win.pos.bottom ) return;
	wp.left = ce_win.pos.left;
	wp.right = ce_win.pos.right;
	wp.top = ce_win.pos.bottom;
	wp.bottom = wp.top + term_h;
	(void)ob_wri_rec(tw.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
}

EXPORT void ce_term_show( BOOL on )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	if ( !have || on == shown || ob_rea_rec(tw.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) < E_OK ) return;
	wp.flags = on ? ( wp.flags | OB_WP_SHOWN ) : ( wp.flags & ~OB_WP_SHOWN );
	if ( ob_wri_rec(tw.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		shown = on;
		ce_say(on ? "codeedit: terminal shown\n" : "codeedit: terminal hidden\n");
		if ( on ) {
			ce_term_place();
			ce_term_draw(TRUE);
		}
	}
}

EXPORT BOOL ce_term_shown( void )
{
	return (BOOL)( have && shown );
}

EXPORT void ce_term_close( void )
{
	if ( running ) {
		lt_pty_close(&pty);		/* the terminal hangs up: the shell is sent SIGHUP */
		lt_pty_ended(&pty);
		running = FALSE;
	}
	lt_ime_end(&ime);
	lt_vt_free(&vt);
	if ( tw.kw > 0 ) ob_cls_obj(tw.kw);
	if ( have ) (void)ob_del_obj(&tw.win);
	tw.kw = 0;
	have = shown = FALSE;
}

EXPORT void ce_term_draw( BOOL all )
{
	if ( !have || !shown ) return;
	lt_vt_draw(&vt, &tw, TRUE, (BOOL)( all || whole ));
	whole = FALSE;
	if ( vt.back != told_back && DLOG_ON(APP) ) {
		/* where the view stands, when it moved: a test sees the scroll bar and the keys work */
		char	t[64];

		told_back = vt.back;
		snprintf(t, sizeof(t), "codeedit: view back %d of %d\n", vt.back, lt_vt_hist_rows(&vt));
		ce_say(t);
	}
	if ( lt_ime_busy(&ime) ) {
		lt_ime_draw(&ime, &tw, vt.caret_x, vt.caret_y);
	}
	(void)wm_obj_flush(tw.kw, NULL);
}

/* ---------------------------------------------------------------- the shell's output */

/*
 * What the shell wrote, to the console's record as one line (DLOG of
 * APP): the bytes that are not printable ASCII as '.', so that a test
 * sees what came on the terminal
 */
LOCAL void seen( CONST UB *b, INT n )
{
	static UB	line[1024 + 32];
	INT		i, k = 0;
	CONST char	*head = "codeedit: pty [";

	for ( i = 0; head[i] != 0; i++ ) line[k++] = (UB)head[i];
	for ( i = 0; i < n && k < (INT)sizeof(line) - 3; i++ ) {
		line[k++] = ( b[i] >= 0x20 && b[i] < 0x7F ) ? b[i] : '.';
	}
	line[k++] = ']';
	line[k++] = '\n';
	line[k] = 0;
	ce_say((CONST char *)line);
}

EXPORT BOOL ce_term_pump( void )
{
	static UB	buf[1024];
	INT		n = 0, k = 0;
	BOOL		got = FALSE;

	if ( !running ) return FALSE;
	while ( k++ < 64 && ( n = lt_pty_read(&pty, buf, sizeof(buf)) ) > 0 ) {
		if ( DLOG_ON(APP) ) seen(buf, n);
		lt_vt_put(&vt, buf, n);
		got = TRUE;
	}
	more = (BOOL)( n > 0 );
	while ( ( n = lt_vt_reply(&vt, buf, sizeof(buf)) ) > 0 ) lt_pty_write(&pty, buf, n);
	return got;
}

EXPORT BOOL ce_term_more( void )
{
	return more;
}

EXPORT void ce_term_poll( void )
{
	static T_TSMSG	msg;
	T_PSTS		ps;
	ER		er;
	INT		k;

	/*
	 * Called at the end of every round. A loop waiting on the channel is
	 * woken by the shell's end: lt_pty_start watches OB_E_EXIT of its
	 * process object, which the kernel sends after the end is set for
	 * ts_wai_prc (sysman/proc.c, knl_obprc_told), so the wait without
	 * waiting below finds it in the round that notice starts.
	 */
	if ( !running || pty.pid <= 0 ) return;
	er = ts_wai_prc(pty.pid, &ps, TMO_POL);
	if ( er == E_TMOUT ) return;
	/* the end told to the process's queue as well: taken off, as the wait answered it */
	for ( k = 0; k < TS_MSG_QLEN && ts_rcv_msg(&msg, TMO_POL) >= E_OK; k++ ) ;
	DLOG(APP, "codeedit: shell exit %d (%d)\n", ( er >= E_OK ) ? (int)ps.exitcd : 0, (int)er);
	fflush(stdout);
	shell_ended();
	ce_term_draw(TRUE);
}

/* ---------------------------------------------------------------- the tray and the addresses */

EXPORT BOOL ce_term_can_copy( void )
{
	return vt.sel;
}

EXPORT BOOL ce_term_can_paste( void )
{
	return (BOOL)( running && lt_tray_text_in() );
}

EXPORT BOOL ce_term_can_open( void )
{
	return (BOOL)( vt.sel || lt_vt_link_xy(&vt, menu_x, menu_y, NULL, 0) > 0 );
}

/* The stretch into the tray; taken, it is shown no longer */
EXPORT void ce_term_copy( void )
{
	if ( lt_vt_copy(&vt) >= E_OK ) lt_vt_sel_clear(&vt);
}

/* A piece of what is pasted, to the shell: what it writes back read meanwhile, so that neither waits */
LOCAL void put_paste( void *arg, CONST UB *s, INT n )
{
	if ( !running ) return;
	typed(s, n);
	(void)ce_term_pump();
}

EXPORT void ce_term_paste( void )
{
	if ( running ) (void)lt_vt_paste_tray(&vt, put_paste, NULL);
}

EXPORT void ce_term_open_link( void )
{
	(void)lt_vt_open_at(&vt, menu_x, menu_y);
}

/* ---------------------------------------------------------------- the keys */

LOCAL void key( CONST T_OBNTM *m )
{
	BOOL	ctrl = (BOOL)( ( m->mods & ( HID_MOD_LCTRL | HID_MOD_RCTRL ) ) != 0 );
	BOOL	shift = (BOOL)( ( m->mods & ( HID_MOD_LSHIFT | HID_MOD_RSHIFT ) ) != 0 );
	BOOL	alt = (BOOL)( ( m->mods & ( HID_MOD_LALT | HID_MOD_RALT ) ) != 0 );
	UINT	vm = ( shift ? VTM_SHIFT : 0 ) | ( alt ? VTM_ALT : 0 ) | ( ctrl ? VTM_CTRL : 0 );
	UB	b[16];
	INT	n = 0;

	if ( !running ) {
		if ( m->code == KEY_ENTER || m->code == KEY_KPENTER ) {
			lt_vt_init(&vt, NULL, vt.rows, vt.cols);
			whole = TRUE;
			shell_start();
		}
		return;
	}
	if ( lt_ime_busy(&ime) && lt_ime_key(&ime, m->code, m->mods, m->imode) ) {
		lt_vt_wind(&vt, -vt.back);	/* what is being converted is drawn at the cursor */
		return;
	}
	/* トレーへ複写 and トレーから複写, the keys of 〈編集〉; Ctrl+C with nothing taken is ^C */
	if ( ctrl && !alt && wm_key_cmd(m->code) == KEY_C && vt.sel ) {
		ce_term_copy();
		return;
	}
	if ( ctrl && !alt && wm_key_cmd(m->code) == KEY_V ) {
		ce_term_paste();
		return;
	}
	if ( ( m->code == KEY_PGUP || m->code == KEY_PGDN ) && shift && !ctrl && !alt && !vt.alt ) {
		/* the history wound back or on a screen's height but a row; on the second screen the program's */
		lt_vt_wind(&vt, ( m->code == KEY_PGUP ) ? vt.rows - 1 : -( vt.rows - 1 ));
		return;
	}
	switch ( m->code ) {
	case KEY_ENTER:
	case KEY_KPENTER:	b[n++] = '\r'; break;
	case KEY_BS:		b[n++] = 0x7F; break;
	case KEY_TAB:		if ( shift ) n = lt_vt_key(&vt, VTK_BTAB, b); else b[n++] = '\t'; break;
	case KEY_ESC:		b[n++] = 0x1B; break;
	case KEY_UP:		n = lt_vt_key_mod(&vt, VTK_UP, vm, b); break;
	case KEY_DOWN:		n = lt_vt_key_mod(&vt, VTK_DOWN, vm, b); break;
	case KEY_RIGHT:		n = lt_vt_key_mod(&vt, VTK_RIGHT, vm, b); break;
	case KEY_LEFT:		n = lt_vt_key_mod(&vt, VTK_LEFT, vm, b); break;
	case KEY_HOME:		n = lt_vt_key_mod(&vt, VTK_HOME, vm, b); break;
	case KEY_END:		n = lt_vt_key_mod(&vt, VTK_END, vm, b); break;
	case KEY_INS:		n = lt_vt_key_mod(&vt, VTK_INS, vm, b); break;
	case KEY_DEL:		n = lt_vt_key_mod(&vt, VTK_DEL, vm, b); break;
	case KEY_PGUP:		n = lt_vt_key_mod(&vt, VTK_PGUP, vm, b); break;
	case KEY_PGDN:		n = lt_vt_key_mod(&vt, VTK_PGDN, vm, b); break;
	default:
		if ( m->code >= KEY_F1 && m->code <= KEY_F12 ) {
			n = lt_vt_key_mod(&vt, VTK_F1 + (INT)( m->code - KEY_F1 ), vm, b);
			break;
		}
		if ( ctrl && wm_key_cmd(m->code) >= KEY_A && wm_key_cmd(m->code) <= KEY_Z ) {
			b[n++] = (UB)( wm_key_cmd(m->code) - KEY_A + 1 );	/* ^A .. ^Z: ^C stops what runs */
			break;
		}
		if ( !alt && lt_ime_key(&ime, m->code, m->mods, m->imode) ) {
			lt_vt_wind(&vt, -vt.back);	/* its letters come through put_letters */
			return;
		}
		b[n] = wm_key_char(m->code, m->mods);
		if ( !ctrl && b[n] >= 0x20 && b[n] < 0x7F ) {
			if ( alt ) {
				b[1] = b[0];		/* Alt with a letter: ESC before it, as xterm sends it */
				b[0] = 0x1B;
				n = 2;
			} else {
				n = 1;
			}
		}
		break;
	}
	if ( n > 0 ) typed(b, n);
}

/* ---------------------------------------------------------------- the notices */

EXPORT BOOL ce_term_mine( CONST T_OBNTM *m )
{
	/* the window's own, and those of the pseudo terminal and the shell's process (asked with no id) */
	return (BOOL)( m->id == CE_ID_TERM || m->id == 0 );
}

EXPORT void ce_term_event( CONST T_OBNTM *m, BOOL *p_done )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	if ( m->id == 0 ) {
		/* the shell wrote, or ended: the round's end reads what it wrote and waits for its end (ce_term_poll) */
		return;
	}
	switch ( m->event ) {
	case OB_E_CLOSE:
		ce_term_show(FALSE);
		break;
	case OB_E_DELETE:
		have = shown = FALSE;
		break;
	case OB_E_PRESS:
		if ( m->recno == OB_WR_CAND ) {
			lt_ime_pick(&ime, (INT)m->code);
		} else if ( m->code == 1 ) {
			menu_x = m->x;
			menu_y = m->y;
			ce_term_menu = TRUE;
			ce_menu(m, tw.kw, p_done);
			ce_term_menu = FALSE;
		} else {
			lt_ime_commit(&ime);
			(void)lt_vt_pointer(&vt, m, put_report, NULL);
		}
		ce_term_draw(FALSE);
		break;
	case OB_E_MOVE:
	case OB_E_RELEASE:
	case OB_E_WHEEL:
	case OB_E_SCROLL:
		if ( lt_vt_pointer(&vt, m, put_report, NULL) ) ce_term_draw(FALSE);
		break;
	case OB_E_KEY:
		key(m);
		ce_term_draw(FALSE);
		break;
	case OB_E_REDRAW:
		/* the person changed its height by the frame: kept, the screen fitted to it */
		if ( ob_rea_rec(tw.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
			if ( wp.bottom - wp.top >= TERM_MIN_H ) term_h = wp.bottom - wp.top;
		}
		fit();
		ce_term_draw(TRUE);
		break;
	default:
		break;
	}
}
