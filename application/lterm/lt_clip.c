/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lt_clip.c
 *	What the pointer and the tray do with what a window of lines
 *	(lterm.c) or a terminal's screen (lt_vt.c) shows (design 11.36.4,
 *	16.5.19)
 *
 *	The first button pressed and moved takes a stretch, shown turned
 *	over; let go where it was pressed, on an address, it opens the
 *	address in the browser. The stretch goes into the tray as an xmlTAD
 *	text of one paragraph, as a text's selection does (複写), a line the
 *	screen broke at its width joined into one; the text of the set in
 *	hand goes to the program on the pseudo terminal (貼り込み) with its
 *	line ends as CR, as a terminal sends Enter, between the marks of a
 *	bracketed paste when the program asked for them, its ESC bytes
 *	taken out so that it cannot end the paste itself. What a program
 *	puts in the clipboard (OSC 52) goes into the tray the same way.
 *
 *	The address is opened as the browser opens one with no opener: the
 *	program ブラウザ (SYSDEF_PROG_BROWSER) started as a process of its
 *	own, the address the first line of its start-up argument. Only
 *	http:// and https:// are opened.
 *
 *	コンソール keeps no heap: the memory here is pages (lt_mem).
 */

#include "lterm.h"
#include <ts/umem.h>
#include <ts/tray.h>
#include <ts/sysdef.h>
#include <ts/dlog.h>

#define NAME_MAX_B	30		/* bytes of the first line naming the tray's set */
#define PASTE_MAX	( 4 * 1024 * 1024 )	/* the most of a tray's text taken */
#define PIECE		256		/* bytes handed to the program at a time */
#define URL_MAX		4095		/* the browser takes a start-up argument of 4096 bytes */
#define LINE_ROOM	8192		/* cells of a line looked through for an address */

/* ---------------------------------------------------------------- memory */

#define MEM_PAGE	4096
#define MEM_HEAD	16

EXPORT void *lt_mem( SZ n )
{
	void	*p = NULL;
	SZ	size = ( n + MEM_HEAD + MEM_PAGE - 1 ) & ~(SZ)( MEM_PAGE - 1 );

	if ( n < 0 || ts_map_mem(&p, size, 0, TS_MEM_RW) < E_OK || p == NULL ) return NULL;
	*(SZ *)p = size;
	return (UB *)p + MEM_HEAD;
}

EXPORT void lt_mem_free( void *p )
{
	UB	*h;

	if ( p == NULL ) return;
	h = (UB *)p - MEM_HEAD;
	(void)ts_unm_mem(h, *(SZ *)h);
}

/* ---------------------------------------------------------------- the history's room */

#define HIST_SHARE	256			/* the history's room is this part of the memory */
#define HIST_LEAST	( 1024 * 1024 )
#define HIST_MOST	( 256 * 1024 * 1024 )
#define INFO_MAX	8192

/* The memory there is, in MB, as the system says it (OB_SYS_INFO, MEMORY_MB); 0 not known */
LOCAL D memory_mb( void )
{
	TS_UUID	u;
	ID	key;
	SZ	asz = 0;
	UB	*b;
	CONST char *k = "MEMORY_MB\t";
	INT	i, j, n;
	D	mb = 0;

	if ( lt_uuid(SYSDEF_SYSTEM, &u) < E_OK || ( key = ob_opn_obj(&u, OB_OP_R) ) < E_OK ) return 0;
	b = (UB *)lt_mem(INFO_MAX);
	if ( b != NULL && ob_rea_rec(key, OB_SYS_INFO, 0, b, INFO_MAX - 1, &asz) >= E_OK ) {
		n = ( asz < INFO_MAX - 1 ) ? (INT)asz : INFO_MAX - 1;
		for ( i = 0; i < n; i++ ) {
			if ( i > 0 && b[i - 1] != '\n' ) continue;
			for ( j = 0; k[j] != 0 && i + j < n && b[i + j] == (UB)k[j]; j++ ) ;
			if ( k[j] != 0 ) continue;
			for ( i += j; i < n && b[i] >= '0' && b[i] <= '9'; i++ ) mb = mb * 10 + ( b[i] - '0' );
			break;
		}
	}
	lt_mem_free(b);
	ob_cls_obj(key);
	return mb;
}

EXPORT SZ lt_hist_budget( void )
{
	static SZ	budget = 0;
	SZ		b;

	if ( budget == 0 ) {
		b = (SZ)( memory_mb() * 1024 * 1024 / HIST_SHARE );
		if ( b < HIST_LEAST ) b = HIST_LEAST;
		if ( b > HIST_MOST ) b = HIST_MOST;
		budget = b;
	}
	return budget;
}

/* ---------------------------------------------------------------- what the tests read */

/* A line for the console's record (DLOG of APP): the head, n bytes of s as printable ASCII, and an end */
LOCAL void told( CONST char *head, CONST UB *s, INT n, CONST char *tail )
{
	static UB	line[400];
	INT		k = 0, i;

	if ( !DLOG_ON(APP) ) return;
	for ( i = 0; head[i] != 0 && k < 64; i++ ) line[k++] = (UB)head[i];
	for ( i = 0; s != NULL && i < n && k < (INT)sizeof(line) - 40; i++ ) {
		line[k++] = ( s[i] >= 0x20 && s[i] < 0x7F ) ? s[i] : '.';
	}
	for ( i = 0; tail[i] != 0 && k < (INT)sizeof(line) - 1; i++ ) line[k++] = (UB)tail[i];
	line[k] = 0;
	(void)tm_putstring(line);
}

LOCAL void told_num( CONST char *head, INT v, CONST char *tail )
{
	UB	b[24];

	(void)lt_num(b, v);
	told(head, b, (INT)strlen((CONST char *)b), tail);
}

/* ---------------------------------------------------------------- addresses */

LOCAL BOOL url_char( UB c )
{
	CONST char	*no = "<>\"`{}|\\^";
	INT		i;

	if ( c <= 0x20 || c >= 0x7F ) return FALSE;
	for ( i = 0; no[i] != 0; i++ ) {
		if ( c == (UB)no[i] ) return FALSE;
	}
	return TRUE;
}

/* The scheme at s[p]: the bytes of "http://" or "https://", 0 neither */
LOCAL INT scheme_at( CONST UB *s, INT n, INT p )
{
	CONST char	*h = "http";
	INT		i;

	for ( i = 0; i < 4; i++ ) {
		if ( p + i >= n || ( s[p + i] | 0x20 ) != (UB)h[i] ) return 0;
	}
	i = p + 4;
	if ( i < n && ( s[i] | 0x20 ) == 's' ) i++;
	if ( i + 3 > n || s[i] != ':' || s[i + 1] != '/' || s[i + 2] != '/' ) return 0;
	return i + 3 - p;
}

EXPORT INT lt_url_find( CONST UB *s, INT n, INT at, INT *p_start )
{
	INT	a, b, p, k, e, open, close;

	if ( at < 0 || at >= n || !url_char(s[at]) ) return 0;
	for ( a = at; a > 0 && url_char(s[a - 1]); a-- ) ;
	for ( b = at + 1; b < n && url_char(s[b]); b++ ) ;
	/* the last scheme that starts at or before the letter */
	for ( p = at, k = 0; p >= a; p-- ) {
		if ( ( k = scheme_at(s, b, p) ) > 0 ) break;
	}
	if ( k == 0 ) return 0;
	/* signs at its end are the sentence's, a closing bracket only when it opens none */
	e = b;
	for ( ;; ) {
		UB	c = s[e - 1];

		if ( e <= p + k ) break;
		if ( c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == '\'' ) {
			e--;
			continue;
		}
		if ( c == ')' || c == ']' ) {
			INT	i;

			open = close = 0;
			for ( i = p; i < e; i++ ) {
				if ( s[i] == ( ( c == ')' ) ? '(' : '[' ) ) open++;
				if ( s[i] == c ) close++;
			}
			if ( close > open ) {
				e--;
				continue;
			}
		}
		break;
	}
	if ( e <= p + k || at >= e ) return 0;
	*p_start = p;
	return e - p;
}

/* An address of n bytes at s copied to out (room max): its length, 0 when it is none to open */
LOCAL INT url_copy( CONST UB *s, INT n, UB *out, INT max )
{
	INT	i;

	if ( n <= 0 || n >= max || n > URL_MAX || scheme_at(s, n, 0) == 0 ) return 0;
	for ( i = 0; i < n; i++ ) {
		if ( s[i] <= 0x20 || s[i] >= 0x7F ) return 0;
		out[i] = s[i];
	}
	out[n] = 0;
	return n;
}

/* The address at a cell of the screen: its OSC 8 link, or the address written there */
LOCAL INT vt_link( LTVT *v, INT row, INT col, UB *out, INT max )
{
	static UB	line[LINE_ROOM];
	INT		n, at = 0, st = 0, k;

	n = lt_vt_cell_link(v, row, col, out, max);
	if ( n > 0 ) return url_copy(out, n, out, max);
	n = lt_vt_line(v, row, col, line, sizeof(line), &at);
	k = lt_url_find(line, n, at, &st);
	return ( k > 0 ) ? url_copy(line + st, k, out, max) : 0;
}

/* The address at a byte of a line of the lines */
LOCAL INT line_link( LTERM *t, INT li, INT at, UB *out, INT max )
{
	CONST UB *s;
	INT	len = 0, st = 0, k;

	s = lt_line_of(t, li, &len);
	if ( s == NULL ) return 0;
	k = lt_url_find(s, len, at, &st);
	return ( k > 0 ) ? url_copy(s + st, k, out, max) : 0;
}

/* With out NULL only whether there is one: the address is put in a room of its full size */
LOCAL UB	ask_room[URL_MAX + 1];

EXPORT INT lt_vt_link_xy( LTVT *v, INT x, INT y, UB *out, INT max )
{
	INT	r, c;

	if ( out == NULL ) { out = ask_room; max = sizeof(ask_room); }
	return lt_vt_cell(v, x, y, &r, &c) ? vt_link(v, r, c, out, max) : 0;
}

EXPORT INT lt_link_xy( LTERM *t, INT x, INT y, UB *out, INT max )
{
	INT	l, b;

	if ( out == NULL ) { out = ask_room; max = sizeof(ask_room); }
	return lt_hit(t, x, y, &l, &b) ? line_link(t, l, b, out, max) : 0;
}

EXPORT ER lt_url_open( CONST UB *url, INT n )
{
	T_OBCRE	c;
	TS_UUID	pu;
	UB	*arg;
	ER	er;

	if ( n <= 0 || n > URL_MAX || scheme_at(url, n, 0) == 0 ) return E_PAR;
	arg = (UB *)lt_mem((SZ)n + 1);
	if ( arg == NULL ) return E_NOMEM;
	memcpy(arg, url, (SZ)n);
	arg[n] = 0;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	er = lt_uuid(SYSDEF_PROG_BROWSER, &c.prog);
	if ( er >= E_OK ) {
		/* a browser of its own, as one opens an address with no opener: the address its first line */
		c.arg = arg;
		c.argsz = (SZ)n + 1;
		er = ob_cre_obj(&c, &pu);
	}
	told("lterm: browser asked for ", url, n, "");
	told_num(" (", er, ")\n");
	lt_mem_free(arg);
	return ( er < E_OK ) ? er : E_OK;
}

/* The first address in some text: its length and *p_start, 0 none */
LOCAL INT first_url( CONST UB *s, INT n, INT *p_start )
{
	INT	p, k;

	for ( p = 0; p < n; p++ ) {
		if ( scheme_at(s, n, p) > 0 && ( k = lt_url_find(s, n, p, p_start) ) > 0 ) return k;
	}
	return 0;
}

/* The first address in the text of a stretch opened */
LOCAL ER open_in_text( UB *s, INT n )
{
	INT	st = 0, k = first_url(s, n, &st);

	return ( k > 0 && k <= URL_MAX ) ? lt_url_open(s + st, k) : E_NOEXS;
}

EXPORT ER lt_vt_open_at( LTVT *v, INT x, INT y )
{
	UB	*b;
	INT	n;
	ER	er = E_NOEXS;

	b = (UB *)lt_mem(URL_MAX + 1);
	if ( b == NULL ) return E_NOMEM;
	n = lt_vt_link_xy(v, x, y, b, URL_MAX + 1);
	if ( n > 0 ) {
		er = lt_url_open(b, n);
	} else if ( v->sel ) {
		INT	room = lt_vt_sel_text(v, NULL, 0);
		UB	*t = (UB *)lt_mem((SZ)room + 1);

		if ( t != NULL ) {
			er = open_in_text(t, lt_vt_sel_text(v, t, room));
			lt_mem_free(t);
		}
	}
	lt_mem_free(b);
	return er;
}

EXPORT ER lt_open_at( LTERM *t, INT x, INT y )
{
	UB	*b;
	INT	n;
	ER	er = E_NOEXS;

	b = (UB *)lt_mem(URL_MAX + 1);
	if ( b == NULL ) return E_NOMEM;
	n = lt_link_xy(t, x, y, b, URL_MAX + 1);
	if ( n > 0 ) {
		er = lt_url_open(b, n);
	} else if ( t->sel ) {
		INT	room = lt_sel_text(t, NULL, 0);
		UB	*s = (UB *)lt_mem((SZ)room + 1);

		if ( s != NULL ) {
			er = open_in_text(s, lt_sel_text(t, s, room));
			lt_mem_free(s);
		}
	}
	lt_mem_free(b);
	return er;
}

/* ---------------------------------------------------------------- the pointer */

/* An address at a cell, or a line's byte, opened: let go where it was pressed */
LOCAL void open_cell( LTVT *v, INT row, INT col )
{
	UB	*b = (UB *)lt_mem(URL_MAX + 1);
	INT	n;

	if ( b == NULL ) return;
	n = vt_link(v, row, col, b, URL_MAX + 1);
	if ( n > 0 ) (void)lt_url_open(b, n);
	lt_mem_free(b);
}

LOCAL void open_byte( LTERM *t, INT li, INT at )
{
	UB	*b = (UB *)lt_mem(URL_MAX + 1);
	INT	n;

	if ( b == NULL ) return;
	n = line_link(t, li, at, b, URL_MAX + 1);
	if ( n > 0 ) (void)lt_url_open(b, n);
	lt_mem_free(b);
}

EXPORT BOOL lt_vt_select( LTVT *v, CONST T_OBNTM *m )
{
	INT	r, c;
	BOOL	was;

	switch ( m->event ) {
	case OB_E_PRESS:
		if ( m->code != 0 || !lt_vt_cell(v, m->x, m->y, &r, &c) ) return FALSE;
		was = v->sel;
		lt_vt_sel_clear(v);
		v->sa_r = r;			/* where it was pressed, until it is moved off */
		v->sa_c = c;
		v->held = TRUE;
		v->moved = FALSE;
		return was;
	case OB_E_MOVE:
		if ( !v->held || !lt_vt_cell(v, m->x, m->y, &r, &c) ) return FALSE;
		if ( !v->moved && r == v->sa_r && c == v->sa_c ) return FALSE;
		v->moved = TRUE;
		if ( v->sel && r == v->sb_r && c == v->sb_c ) return FALSE;
		lt_vt_sel(v, v->sa_r, v->sa_c, r, c);
		return TRUE;
	case OB_E_RELEASE:
		if ( !v->held ) return FALSE;
		v->held = FALSE;
		if ( !v->moved ) open_cell(v, v->sa_r, v->sa_c);
		return v->moved;
	default:
		return FALSE;
	}
}

/* The modifiers of a notice (HID_MOD_*, either hand) as the terminal's (VTM_*) */
LOCAL UINT vt_mods( UINT mods )
{
	return ( ( mods & 0x22 ) ? VTM_SHIFT : 0 ) | ( ( mods & 0x44 ) ? VTM_ALT : 0 ) | ( ( mods & 0x11 ) ? VTM_CTRL : 0 );
}

EXPORT BOOL lt_vt_pointer( LTVT *v, CONST T_OBNTM *m, void (*put)( void *arg, CONST UB *s, INT n ), void *arg )
{
	UB	b[160];
	INT	n, button, what;
	UINT	mods = vt_mods(m->mods);

	switch ( m->event ) {
	case OB_E_WHEEL:
		if ( m->code != 0 || m->dz == 0 || wm_look(LK_PD_WHEEL) == 0 ) return FALSE;
		n = lt_vt_wheel(v, m->dz, mods, m->x, m->y, b, sizeof(b));
		if ( n > 0 ) put(arg, b, n);
		return (BOOL)( n == 0 );
	case OB_E_SCROLL:
		if ( m->code != OB_BAR_R ) return FALSE;
		lt_vt_bar(v, m->x);
		return TRUE;
	case OB_E_PRESS:
		/* the first button and the middle one; the right one is the menu's */
		if ( m->code != 0 && m->code != 2 ) return FALSE;
		/* a press on the frame (the scroll bar, the corner) is the window layer's, told here as well */
		if ( v->wide > 0 && ( m->x < 0 || m->y < 0 || m->x >= v->wide || m->y >= v->high ) ) return FALSE;
		button = ( m->code == 0 ) ? 0 : 1;
		n = lt_vt_report(v, VTP_PRESS, button, mods, m->x, m->y, TRUE, b);
		if ( n < 0 ) return ( button == 0 ) ? lt_vt_select(v, m) : FALSE;
		v->mdown = button + 1;
		if ( n > 0 ) put(arg, b, n);
		return FALSE;
	case OB_E_MOVE:
	case OB_E_RELEASE:
		if ( v->held ) return lt_vt_select(v, m);	/* a stretch being taken goes on being one */
		if ( m->event == OB_E_RELEASE && v->mdown == 0 ) return FALSE;
		what = ( m->event == OB_E_MOVE ) ? VTP_MOVE : VTP_RELEASE;
		button = ( v->mdown > 0 ) ? v->mdown - 1 : 0;
		/* a button reported pressed is reported let go whatever is held with it */
		n = lt_vt_report(v, what, button, ( v->mdown > 0 ) ? ( mods & ~(UINT)VTM_SHIFT ) : mods,
				 m->x, m->y, (BOOL)( v->mdown > 0 ), b);
		if ( m->event == OB_E_RELEASE ) v->mdown = 0;
		if ( n > 0 ) put(arg, b, n);
		return FALSE;
	default:
		return FALSE;
	}
}

EXPORT BOOL lt_select( LTERM *t, CONST T_OBNTM *m )
{
	INT	l, b;
	BOOL	was;

	switch ( m->event ) {
	case OB_E_PRESS:
		if ( m->code != 0 || !lt_hit(t, m->x, m->y, &l, &b) ) return FALSE;
		was = t->sel;
		t->sel = FALSE;
		t->sa_l = l;
		t->sa_b = b;
		t->held = TRUE;
		t->moved = FALSE;
		return was;
	case OB_E_MOVE:
		if ( !t->held || !lt_hit(t, m->x, m->y, &l, &b) ) return FALSE;
		if ( !t->moved && l == t->sa_l && b == t->sa_b ) return FALSE;
		t->moved = TRUE;
		if ( t->sel && l == t->sb_l && b == t->sb_b ) return FALSE;
		lt_sel_set(t, t->sa_l, t->sa_b, l, b);
		return TRUE;
	case OB_E_RELEASE:
		if ( !t->held ) return FALSE;
		t->held = FALSE;
		if ( !t->moved ) open_byte(t, t->sa_l, t->sa_b);
		return t->moved;
	default:
		return FALSE;
	}
}

/* ---------------------------------------------------------------- the tray */

/* Some text as an xmlTAD text of one paragraph: a line end <br/>, a tab <tab/>, the other controls left out */
LOCAL UB *as_tad( CONST UB *s, INT n, INT *p_n )
{
	static CONST char head[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>";
	static CONST char tail[] = "</p></document></tad>";
	INT	o, i, k;
	UB	*t = (UB *)lt_mem((SZ)sizeof(head) + (SZ)sizeof(tail) + (SZ)n * 6 + 16);

	if ( t == NULL ) return NULL;
	memcpy(t, head, sizeof(head) - 1);
	o = (INT)sizeof(head) - 1;
	for ( i = 0; i < n; i++ ) {
		CONST char *r = NULL;

		switch ( s[i] ) {
		case '<':	r = "&lt;"; break;
		case '>':	r = "&gt;"; break;
		case '&':	r = "&amp;"; break;
		case '\t':	r = "<tab/>"; break;
		case '\r':
			if ( i + 1 < n && s[i + 1] == '\n' ) continue;	/* CR LF: one line end */
			r = "<br/>";
			break;
		case '\n':	r = "<br/>"; break;
		default:
			if ( s[i] < 0x20 || s[i] == 0x7F ) continue;
			t[o++] = s[i];
			continue;
		}
		for ( k = 0; r[k] != 0; k++ ) t[o++] = (UB)r[k];
	}
	memcpy(t + o, tail, sizeof(tail) - 1);
	o += (INT)sizeof(tail) - 1;
	t[o] = 0;
	*p_n = o;
	return t;
}

EXPORT ER lt_tray_put( CONST UB *s, INT n )
{
	T_TRREC	r;
	UB	name[NAME_MAX_B + 4], *t;
	INT	tn = 0, k;
	ER	er;

	if ( n <= 0 ) return E_NOEXS;
	t = as_tad(s, n, &tn);
	if ( t == NULL ) return E_NOMEM;
	/* the set named by its first letters, cut where a letter ends */
	for ( k = 0; k < n && k < NAME_MAX_B && s[k] != '\n' && s[k] != '\r'; k++ ) ;
	while ( k > 0 && k < n && ( s[k] & 0xC0 ) == 0x80 ) k--;
	memcpy(name, s, (SZ)k);
	name[k] = 0;
	memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = t;
	r.size = (SZ)tn;
	er = tr_psh_dat(&r, 1, name);
	lt_mem_free(t);
	told("lterm: tray put [", s, n, "]");
	told_num(" (", er, ")\n");
	return ( er < E_OK ) ? er : E_OK;
}

EXPORT void lt_clip_osc52( void *arg, CONST UB *s, INT n )
{
	told_num("lterm: osc52 ", n, " bytes\n");
	(void)lt_tray_put(s, n);
}

/* A number of an xmlTAD's &#...; as UTF-8 at d: its bytes */
LOCAL INT put_cp( UB *d, UW cp )
{
	if ( cp < 0x80 ) {
		d[0] = (UB)cp;
		return 1;
	}
	if ( cp < 0x800 ) {
		d[0] = (UB)( 0xC0 | ( cp >> 6 ) );
		d[1] = (UB)( 0x80 | ( cp & 0x3F ) );
		return 2;
	}
	if ( cp < 0x10000 ) {
		d[0] = (UB)( 0xE0 | ( cp >> 12 ) );
		d[1] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
		d[2] = (UB)( 0x80 | ( cp & 0x3F ) );
		return 3;
	}
	d[0] = (UB)( 0xF0 | ( cp >> 18 ) );
	d[1] = (UB)( 0x80 | ( ( cp >> 12 ) & 0x3F ) );
	d[2] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
	d[3] = (UB)( 0x80 | ( cp & 0x3F ) );
	return 4;
}

LOCAL BOOL tag_is( CONST UB *s, INT k, CONST char *name )
{
	INT	i;

	for ( i = 0; name[i] != 0; i++ ) {
		if ( i >= k || s[i] != (UB)name[i] ) return FALSE;
	}
	return (BOOL)( i == k || s[i] == '/' || s[i] == ' ' );
}

/*
 * The letters of an xmlTAD text, in place: a paragraph after the first
 * and <br/> a line end ('\n'), <tab/> a tab, the entities read, the other
 * tags and the xmlTAD's own line ends left out. Its length.
 */
LOCAL INT tad_text( UB *s, INT n )
{
	static CONST char *ent[] = { "&lt;", "&gt;", "&amp;", "&quot;", "&apos;" };
	static CONST char ch[] = { '<', '>', '&', '"', '\'' };
	INT	i = 0, o = 0, para = 0, j, k, l;

	for ( j = 0; j + 9 <= n; j++ ) {
		if ( s[j] == '<' && tag_is(s + j + 1, 8, "document") ) {
			i = j;
			break;
		}
	}
	while ( i < n ) {
		if ( s[i] == '<' ) {
			for ( j = i + 1; j < n && s[j] != '>'; j++ ) ;
			k = j - i - 1;
			if ( tag_is(s + i + 1, k, "br") ) {
				s[o++] = '\n';
			} else if ( tag_is(s + i + 1, k, "tab") ) {
				s[o++] = '\t';
			} else if ( tag_is(s + i + 1, k, "p") ) {
				if ( para++ > 0 ) s[o++] = '\n';
			} else if ( tag_is(s + i + 1, k, "/document") ) {
				break;
			}
			i = j + 1;
			continue;
		}
		if ( s[i] == '\r' || s[i] == '\n' ) {
			i++;
			continue;
		}
		if ( s[i] == '&' ) {
			for ( k = 0; k < 5; k++ ) {
				for ( l = 0; ent[k][l] != 0 && i + l < n && s[i + l] == (UB)ent[k][l]; l++ ) ;
				if ( ent[k][l] == 0 ) break;
			}
			if ( k < 5 ) {
				s[o++] = (UB)ch[k];
				i += l;
				continue;
			}
			if ( i + 2 < n && s[i + 1] == '#' ) {
				UW	cp = 0;
				INT	base = 10, d;

				j = i + 2;
				if ( s[j] == 'x' || s[j] == 'X' ) {
					base = 16;
					j++;
				}
				for ( ; j < n && s[j] != ';'; j++ ) {
					d = ( s[j] >= '0' && s[j] <= '9' ) ? s[j] - '0'
					  : ( base == 16 && ( s[j] | 0x20 ) >= 'a' && ( s[j] | 0x20 ) <= 'f' ) ? ( s[j] | 0x20 ) - 'a' + 10 : -1;
					if ( d < 0 || cp > 0x10FFFF ) break;
					cp = cp * (UW)base + (UW)d;
				}
				/* its UTF-8 is never longer than the reference it is read from */
				if ( j < n && s[j] == ';' && cp > 0 && cp <= 0x10FFFF && o + 4 <= j + 1 ) {
					o += put_cp(s + o, cp);
					i = j + 1;
					continue;
				}
			}
		}
		s[o++] = s[i++];
	}
	return o;
}

/* The first text of the set in hand, in memory to be given back (lt_mem_free): its length, or an error */
LOCAL INT tray_text( UB **p_s )
{
	T_TRINF	inf;
	SZ	asz = 0;
	UB	*b;
	INT	i;

	for ( i = 0; tr_ref_rec(TR_HAND, i, &inf) >= E_OK; i++ ) {
		if ( inf.kind == TR_TAD && inf.size > 0 && inf.size <= PASTE_MAX ) break;
	}
	if ( tr_ref_rec(TR_HAND, i, &inf) < E_OK ) return E_NOEXS;
	b = (UB *)lt_mem(inf.size + 1);
	if ( b == NULL ) return E_NOMEM;
	if ( tr_rea_rec(TR_HAND, i, b, inf.size, &asz) < E_OK ) {
		lt_mem_free(b);
		return E_IO;
	}
	b[asz] = 0;
	*p_s = b;
	return tad_text(b, (INT)asz);
}

EXPORT BOOL lt_tray_text_in( void )
{
	T_TRINF	inf;
	INT	i;

	for ( i = 0; tr_ref_rec(TR_HAND, i, &inf) >= E_OK; i++ ) {
		if ( inf.kind == TR_TAD && inf.size > 0 && inf.size <= PASTE_MAX ) return TRUE;
	}
	return FALSE;
}

/* Bytes handed on a piece at a time */
LOCAL void in_pieces( void (*put)( void *arg, CONST UB *s, INT n ), void *arg, CONST UB *s, INT n )
{
	INT	k;

	while ( n > 0 ) {
		k = ( n > PIECE ) ? PIECE : n;
		put(arg, s, k);
		s += k;
		n -= k;
	}
}

EXPORT ER lt_vt_paste_tray( LTVT *v, void (*put)( void *arg, CONST UB *s, INT n ), void *arg )
{
	UB	*s = NULL, mark[8];
	INT	n = tray_text(&s), i, o, k;

	if ( n < 0 ) return (ER)n;
	/* the line ends as Enter sends them: CR, a CR LF one CR */
	for ( i = 0, o = 0; i < n; i++ ) {
		if ( s[i] == '\r' && i + 1 < n && s[i + 1] == '\n' ) continue;
		s[o++] = ( s[i] == '\n' ) ? '\r' : s[i];
	}
	n = o;
	k = lt_vt_paste(v, TRUE, mark);
	if ( k > 0 ) {
		n = lt_vt_paste_clean(s, n);	/* nothing in it ends the paste */
		put(arg, mark, k);
	}
	in_pieces(put, arg, s, n);
	if ( k > 0 ) put(arg, mark, lt_vt_paste(v, FALSE, mark));
	told_num("lterm: paste ", n, ( k > 0 ) ? " bytes bracketed\n" : " bytes\n");
	lt_mem_free(s);
	return E_OK;
}

EXPORT ER lt_paste_line( void (*put)( void *arg, CONST UB *s, INT n ), void *arg )
{
	UB	*s = NULL;
	INT	n = tray_text(&s), i, o;

	if ( n < 0 ) return (ER)n;
	for ( i = 0, o = 0; i < n; i++ ) {
		if ( s[i] == '\r' && i + 1 < n && s[i + 1] == '\n' ) continue;
		s[o++] = ( s[i] < 0x20 || s[i] == 0x7F ) ? ' ' : s[i];
	}
	in_pieces(put, arg, s, o);
	told_num("lterm: paste ", o, " bytes into the line\n");
	lt_mem_free(s);
	return E_OK;
}

EXPORT ER lt_vt_copy( LTVT *v )
{
	INT	room = lt_vt_sel_text(v, NULL, 0), n;
	UB	*s;
	ER	er;

	if ( !v->sel || room <= 0 ) return E_NOEXS;
	s = (UB *)lt_mem((SZ)room + 1);
	if ( s == NULL ) return E_NOMEM;
	n = lt_vt_sel_text(v, s, room);
	er = ( n > 0 ) ? lt_tray_put(s, n) : E_NOEXS;
	lt_mem_free(s);
	return er;
}

EXPORT ER lt_copy( LTERM *t )
{
	INT	room = lt_sel_text(t, NULL, 0), n;
	UB	*s;
	ER	er;

	if ( !t->sel || room <= 0 ) return E_NOEXS;
	s = (UB *)lt_mem((SZ)room + 1);
	if ( s == NULL ) return E_NOMEM;
	n = lt_sel_text(t, s, room);
	er = ( n > 0 ) ? lt_tray_put(s, n) : E_NOEXS;
	lt_mem_free(s);
	return er;
}

/* ---------------------------------------------------------------- 〈トレー〉 */

LOCAL BOOL code_is( CONST T_MNSEL *sel, CONST char *code )
{
	INT	i;

	for ( i = 0; code[i] != 0; i++ ) {
		if ( sel->code[i] != (UB)code[i] ) return FALSE;
	}
	return (BOOL)( sel->code[i] == 0 );
}

EXPORT void lt_tray_menu( ID mid )
{
	TS_UUID		td;
	T_TRSTSV	*s = NULL;
	SZ		n = (SZ)sizeof(T_TRSTSV) + 1024, got;
	UB		*rows;
	INT		i, at, room = 0, k;
	CONST UB	*nm;

	for ( i = 0; i < 4; i++ ) {
		s = (T_TRSTSV *)lt_mem(n);
		if ( s == NULL ) return;
		got = tr_get_stsv(s, n);
		if ( got >= E_OK && got <= n ) break;
		lt_mem_free(s);
		s = NULL;
		if ( got < E_OK ) return;
		n = got;
	}
	if ( s == NULL ) return;
	if ( lt_uuid(SYSDEF_MENU_TRAY, &td) >= E_OK ) {
		for ( i = 1; i <= s->nlevel; i++ ) room += 12 + s->set[i].namelen + 1;
		rows = (UB *)lt_mem((SZ)room + 1);
		if ( rows != NULL ) {
			/* "N name" for each level, one after another */
			for ( i = 1, at = 0; i <= s->nlevel; i++ ) {
				at += lt_num(rows + at, i);
				rows[at++] = ' ';
				nm = TR_STSV_NAME(s, i);
				for ( k = 0; k < s->set[i].namelen; k++ ) rows[at++] = nm[k];
				rows[at++] = 0;
			}
			(void)mn_set_lst(mid, &td, "tray.level", rows, 0, s->nlevel);
			lt_mem_free(rows);
		}
		if ( s->hand > 0 ) (void)mn_chg_idx(mid, &td, "tray.level", s->hand - 1, MN_TICK);
		(void)mn_chg_atr(mid, &td, "tray.clear", ( s->nlevel == 0 ) ? MN_GREY : 0);
	}
	lt_mem_free(s);
}

EXPORT BOOL lt_tray_cmd( CONST T_MNSEL *sel )
{
	if ( code_is(sel, "tray.level") ) {
		(void)tr_sel_dat(sel->index + 1);
		return TRUE;
	}
	if ( code_is(sel, "tray.clear") ) {
		(void)tr_clr_tra();
		return TRUE;
	}
	return FALSE;
}
