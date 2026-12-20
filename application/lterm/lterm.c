/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lterm.c
 *	Lines of text in a window of a program's own (design 16.5.19)
 */

#include "lterm.h"
#include <ts/fn.h>

#define INK		0x00000000U
#define GROUND		0x00FFFFFFU
#define CARET		0x00303030U

/* ---------------------------------------------------------------- the face */

/*
 * The face the window's letters are drawn in: one whose letters are all
 * of one width (monospace), looked for once. In a face of letters of
 * different widths the columns a program lays out with spaces do not
 * line up, and a letter in a cell of the terminal stands at its left
 * with a gap after a narrow one and a wide one running into the next.
 * fn_find_style answers the system's face when there is no such face;
 * -1 when it answers nothing at all, the letters then going through
 * dp_text.
 */
LOCAL ID	lt_fid = 0;

EXPORT ID lt_face( void )
{
	if ( lt_fid == 0 ) {
		lt_fid = fn_find_style((CONST UB *)"monospace", 0, NULL);
		if ( lt_fid <= 0 ) lt_fid = -1;
	}
	return lt_fid;
}

/*
 * Zero-width spaces, joiners and marks (U+200B..200F) at s[i]: the faces
 * of text have no glyph for them, and drawn they would show as boxes. A
 * zero width joiner after an emoji (a letter of four bytes, or U+FE0F) is
 * kept: the face of the emoji joins the sequence into one. Variation
 * selectors the faces pass over themselves.
 */
LOCAL BOOL unseen_at( CONST UB *s, INT i )
{
	if ( !( s[i] == 0xE2 && s[i + 1] == 0x80 && s[i + 2] >= 0x8B && s[i + 2] <= 0x8F ) ) return FALSE;
	if ( s[i + 2] != 0x8D ) return TRUE;
	if ( i >= 4 && s[i - 4] == 0xF0 ) return FALSE;
	if ( i >= 3 && s[i - 3] == 0xEF && s[i - 2] == 0xB8 && s[i - 1] == 0x8F ) return FALSE;
	return TRUE;
}

EXPORT INT lt_letters( INT gid, INT x, INT y, CONST UB *s, UW ink, INT xpx )
{
	static UB seen[LT_COLS * 4 + 1];	/* kept off the stack: a program's is small */
	T_FNTXT	k;
	INT	r, i, m;

	for ( i = 0; s[i] != 0 && !unseen_at(s, i); i++ ) ;
	if ( s[i] != 0 ) {
		/* the text without those, cut at the buffer's end */
		for ( i = 0, m = 0; s[i] != 0 && m < (INT)sizeof(seen) - 1; ) {
			if ( unseen_at(s, i) ) i += 3;
			else seen[m++] = s[i++];
		}
		seen[m] = 0;
		s = seen;
	}
	if ( lt_face() <= 0 ) {
		return ( gid >= 0 ) ? dp_text(gid, x, y, s, ink, LT_PX) : dp_text_width(s, LT_PX);
	}
	memset(&k, 0, sizeof(k));
	k.op = ( gid >= 0 ) ? FN_OP_DRAW : FN_OP_WIDTH;
	k.gid = gid;
	k.fid = lt_fid;
	k.x = x;
	k.y = y;
	k.text = s;
	k.len = (INT)strlen((CONST char *)s);
	k.colour = ink;
	k.st.px = LT_PX;
	k.st.xpx = xpx;
	r = fn_dra_txt(&k);
	if ( r == E_ID ) {
		/* the face was closed: the system's from now on */
		lt_fid = -1;
		r = ( gid >= 0 ) ? dp_text(gid, x, y, s, ink, LT_PX) : dp_text_width(s, LT_PX);
	}
	return r;
}

LOCAL UB *cur_line( LTERM *t )
{
	return t->line[( t->first + t->n - 1 ) % LT_LINES];
}

LOCAL INT *cur_len( LTERM *t )
{
	/* whoever asks for it may change it: its rows are counted again */
	t->rows[( t->first + t->n - 1 ) % LT_LINES] = 0;
	return &t->len[( t->first + t->n - 1 ) % LT_LINES];
}

LOCAL void newline( LTERM *t )
{
	if ( t->n < LT_LINES ) {
		t->n++;
	} else {
		t->first = ( t->first + 1 ) % LT_LINES;	/* the oldest goes */
		if ( t->sel ) {
			/* the stretch's lines are counted from the oldest: one less, and gone with it */
			if ( --t->sa_l < 0 ) t->sa_b = 0;
			if ( --t->sb_l < 0 ) t->sb_b = 0;
			if ( t->sa_l < 0 ) t->sa_l = 0;
			if ( t->sb_l < 0 ) t->sb_l = 0;
			if ( t->sa_l == t->sb_l && t->sa_b == t->sb_b ) t->sel = FALSE;
		}
	}
	*cur_len(t) = 0;
	if ( t->back > 0 ) {
		t->back++;			/* a wound back view stays where it was */
	}
}

EXPORT void lt_clear( LTERM *t )
{
	t->first = 0;
	t->n = 1;
	t->len[0] = 0;
	t->cr = FALSE;
	t->esc = 0;
	t->back = 0;
	t->rows[0] = 0;
	t->wrap_w = 0;
	t->total = t->shown = 0;
	t->grab = -1;
	t->sel = t->held = t->moved = FALSE;
	t->view_first = 0;
}

/*
 * The length of the line the next byte c goes to. A line is LT_COLS bytes;
 * when a new letter would not fit with the room its longest form needs, the
 * text goes on in a new line, so that a long line is shown whole and not cut.
 * The bytes after the first of a letter stay with it.
 */
LOCAL INT *put_room( LTERM *t, UB c )
{
	INT	*len = cur_len(t);

	if ( ( c & 0xC0 ) != 0x80 && *len >= LT_COLS - 4 ) {
		newline(t);
		len = cur_len(t);
	}
	return len;
}

/*
 * Bytes as a terminal shows them: a line feed starts a new line, a
 * carriage return the same one again, a backspace takes the last letter
 * off, a tab is spaces; escape sequences and the other controls are
 * passed over.
 */
EXPORT void lt_put( LTERM *t, CONST UB *s, INT n )
{
	INT	i, *len;
	UB	c;

	for ( i = 0; i < n; i++ ) {
		c = s[i];
		if ( t->esc == 1 ) {
			t->esc = ( c == '[' ) ? 2 : 0;
			continue;
		}
		if ( t->esc == 2 ) {
			if ( c >= 0x40 && c <= 0x7E ) t->esc = 0;
			continue;
		}
		if ( c == '\n' ) {
			t->cr = FALSE;
			newline(t);
			continue;
		}
		if ( c == '\r' ) {
			t->cr = TRUE;
			continue;
		}
		if ( c == 0x1B ) {
			t->esc = 1;
			continue;
		}
		len = cur_len(t);
		if ( t->cr ) {
			*len = 0;		/* written over from its start */
			t->cr = FALSE;
		}
		if ( c == 0x08 || c == 0x7F ) {
			while ( *len > 0 && ( cur_line(t)[--*len] & 0xC0 ) == 0x80 ) ;
			continue;
		}
		if ( c == '\t' ) {
			do {
				len = put_room(t, ' ');
				cur_line(t)[(*len)++] = ' ';
			} while ( ( *len % 8 ) != 0 );
			continue;
		}
		if ( c < 0x20 ) {
			continue;
		}
		len = put_room(t, c);
		cur_line(t)[(*len)++] = c;
	}
}

EXPORT void lt_puts( LTERM *t, CONST char *s )
{
	lt_put(t, (CONST UB *)s, (INT)strlen(s));
}

EXPORT INT lt_num( UB *out, D v )
{
	UB	d[24];
	UD	u = ( v < 0 ) ? (UD)-v : (UD)v;
	INT	n = 0, i = 0;

	if ( v < 0 ) out[n++] = '-';
	do {
		d[i++] = (UB)( '0' + u % 10 );
		u /= 10;
	} while ( u > 0 );
	while ( i > 0 ) out[n++] = d[--i];
	out[n] = 0;
	return n;
}

EXPORT void lt_putn( LTERM *t, D v )
{
	UB	b[24];

	lt_put(t, b, lt_num(b, v));
}

EXPORT BOOL lt_same( CONST UB *a, CONST char *b )
{
	INT	i;

	for ( i = 0; b[i] != 0; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return (BOOL)( a[i] == 0 || a[i] == ' ' );
}

LOCAL INT hexv( char c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

EXPORT ER lt_uuid( CONST char *s, TS_UUID *u )
{
	INT	i = 0, k = 0, h, l;

	while ( k < 16 ) {
		if ( s[i] == '-' ) {
			i++;
			continue;
		}
		h = hexv(s[i]);
		l = ( h >= 0 ) ? hexv(s[i + 1]) : -1;
		if ( l < 0 ) {
			return E_PAR;
		}
		u->b[k++] = (UB)( h * 16 + l );
		i += 2;
	}
	return E_OK;
}

/* ---------------------------------------------------------------- drawing */

/* The work area's size, from the window's outer edge */
LOCAL void work_size( LTWIN *w, INT *p_w, INT *p_h )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	*p_w = 600;
	*p_h = 360;
	if ( ob_rea_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK
	  && asz >= (SZ)sizeof(wp) ) {
		*p_w = wp.wright - wp.wleft;
		*p_h = wp.wbottom - wp.wtop;
	}
	if ( *p_w < 40 ) *p_w = 40;
	if ( *p_h < LT_LH ) *p_h = LT_LH;
}

EXPORT void lt_wind( LTERM *t, INT rows )
{
	INT	most = t->total - t->shown;

	t->back += rows;
	if ( most < 0 ) most = 0;
	if ( t->back > most ) t->back = most;
	if ( t->back < 0 ) t->back = 0;
}

/* How wide some bytes are, drawn in the letters' size */
LOCAL INT width_of( CONST UB *s, INT n )
{
	static UB buf[LT_COLS + 1];
	INT	i;

	for ( i = 0; i < n && i < LT_COLS; i++ ) buf[i] = s[i];
	buf[i] = 0;
	return ( i > 0 ) ? lt_letters(-1, 0, 0, buf, 0, 0) : 0;
}

/*
 * Where the row that starts at `from` ends: as many whole letters as fit
 * in the width, and at least one, so that a letter wider than the window
 * still goes somewhere. A row is never longer than the LT_COLS bytes
 * width_of measures, so only that much of the text after `from` is looked
 * at: the tail a program draws (the line being typed) may be any length.
 */
LOCAL INT row_end( CONST UB *s, INT from, INT len, INT width )
{
	static INT cut[LT_COLS + 1];	/* kept off the stack: a program's is small */
	INT	n = 0, i, lo, hi, mid, end = len;

	if ( len - from > LT_COLS ) {
		end = from + LT_COLS;
	} else if ( width_of(s + from, len - from) <= width ) {
		return len;
	}
	/* where each letter after the first ends, within end: the places a row may end */
	for ( i = from + 1; i <= end && n < LT_COLS; i++ ) {
		if ( i == len || ( s[i] & 0xC0 ) != 0x80 ) cut[n++] = i;
	}
	if ( n == 0 ) {
		return end;			/* not a letter's start in it: the bytes as they come */
	}
	/* the first letter is taken whatever its width; then the most that fit */
	lo = 0;
	hi = n - 1;
	while ( lo < hi ) {
		mid = ( lo + hi + 1 ) / 2;
		if ( width_of(s + from, cut[mid] - from) <= width ) lo = mid;
		else hi = mid - 1;
	}
	return cut[lo];
}

/* The rows some text takes in the width */
LOCAL INT rows_of( CONST UB *s, INT len, INT width )
{
	INT	at = 0, n = 0;

	if ( len <= 0 ) return 1;
	while ( at < len ) {
		at = row_end(s, at, len, width);
		n++;
	}
	return n;
}

/* The bytes of line li in the stretch: [*p_a, *p_b), FALSE when none of it is */
LOCAL BOOL sel_part( LTERM *t, INT li, INT len, INT *p_a, INT *p_b )
{
	INT	l0, b0, l1, b1;

	if ( !t->sel || li < 0 ) return FALSE;
	if ( t->sa_l < t->sb_l || ( t->sa_l == t->sb_l && t->sa_b <= t->sb_b ) ) {
		l0 = t->sa_l;  b0 = t->sa_b;  l1 = t->sb_l;  b1 = t->sb_b;
	} else {
		l0 = t->sb_l;  b0 = t->sb_b;  l1 = t->sa_l;  b1 = t->sa_b;
	}
	if ( li < l0 || li > l1 ) return FALSE;
	*p_a = ( li == l0 ) ? b0 : 0;
	*p_b = ( li == l1 ) ? b1 : len;
	if ( *p_a > len ) *p_a = len;
	if ( *p_b > len ) *p_b = len;
	return (BOOL)( *p_b > *p_a );
}

/*
 * Draw the rows of some text that fall between the rows first..last of
 * the view, the text's own first row being number `row`. Answers where
 * its last letter ended, for the caret, and how many rows it took. The
 * part of the stretch in it (line li of the lines; -1 the tail, which
 * has none) is turned over as a text's selection is shown: the ground of
 * white drawn over it in XOR.
 */
LOCAL INT draw_rows( LTERM *t, LTWIN *w, INT li, CONST UB *s, INT len, INT width, INT row, INT first, INT last,
		     INT *p_x, INT *p_y )
{
	static UB buf[LT_COLS + 1];
	INT	at = 0, e, n = 0, i, y, sa = 0, sb = 0;
	BOOL	some = sel_part(t, li, len, &sa, &sb);
	T_DPRECT r;

	do {
		e = ( len > 0 ) ? row_end(s, at, len, width) : 0;
		y = LT_PAD + ( row + n - first ) * LT_LH;
		*p_x = LT_PAD;
		*p_y = y;
		if ( row + n >= first && row + n <= last && e > at ) {
			for ( i = 0; i < e - at; i++ ) buf[i] = s[at + i];
			buf[i] = 0;
			*p_x += lt_letters(w->gid, LT_PAD, y + LT_PX, buf, INK, 0);
			if ( some && sb > at && sa < e ) {
				INT	a = ( sa > at ) ? sa : at, b = ( sb < e ) ? sb : e;

				r.left = LT_PAD + width_of(s + at, a - at);
				r.right = LT_PAD + width_of(s + at, b - at);
				r.top = y;
				r.bottom = y + LT_LH;
				(void)dp_set_mode(w->gid, DP_MODE_XOR);
				(void)dp_fill_rect(w->gid, &r, 0x00FFFFFFU);
				(void)dp_set_mode(w->gid, DP_MODE_COPY);
			}
		}
		at = e;
		n++;
	} while ( at < len );
	return n;
}

EXPORT void lt_draw( LTERM *t, LTWIN *w, CONST UB *tail, BOOL caret )
{
	T_DPRECT	all, bar;
	T_OBWBAR	b;
	SZ		asz = 0;
	INT		ww, wh, rows, last, first, row, k, i, nl, width, cx = LT_PAD, cy = LT_PAD;
	INT		tlen = ( tail != NULL ) ? (INT)strlen((CONST char *)tail) : 0;

	work_size(w, &ww, &wh);
	all.left = 0;  all.top = 0;
	all.right = ww;  all.bottom = wh;
	(void)dp_fill_rect(w->gid, &all, GROUND);

	/* the scroll bar is the window's own (WM_ATTR_RBAR), outside the work area */
	width = ww - 2 * LT_PAD;
	if ( width < 16 ) width = 16;
	if ( width != t->wrap_w ) {
		for ( i = 0; i < LT_LINES; i++ ) t->rows[i] = 0;
		t->wrap_w = width;
	}

	rows = ( wh - 2 * LT_PAD ) / LT_LH;
	if ( rows < 1 ) rows = 1;
	/* the line being written, when it is still empty, is where the tail goes */
	nl = t->n;
	if ( tail != NULL && nl > 0 && t->len[( t->first + nl - 1 ) % LT_LINES] == 0 ) nl--;

	/* the rows there are: each line's, counted once for this width */
	t->total = 0;
	for ( row = 0; row < nl; row++ ) {
		k = ( t->first + row ) % LT_LINES;
		if ( t->rows[k] == 0 ) t->rows[k] = rows_of(t->line[k], t->len[k], width);
		t->total += t->rows[k];
	}
	if ( tail != NULL ) t->total += rows_of(tail, tlen, width);
	t->shown = rows;
	lt_wind(t, 0);				/* kept within what there is */

	last = t->total - 1 - t->back;		/* the row at the foot of the view */
	first = last - rows + 1;
	if ( first < 0 ) {
		first = 0;
		last = rows - 1;
	}
	t->view_first = first;
	for ( row = 0, i = 0; i < nl && row <= last; i++ ) {
		k = ( t->first + i ) % LT_LINES;
		if ( row + t->rows[k] - 1 < first ) {
			row += t->rows[k];		/* above the view: nothing to draw */
			continue;
		}
		row += draw_rows(t, w, i, t->line[k], t->len[k], width, row, first, last, &cx, &cy);
	}
	t->tail_x = t->tail_y = -1;
	if ( tail != NULL && row <= last ) {
		(void)draw_rows(t, w, -1, tail, tlen, width, row, first, last, &cx, &cy);
		t->tail_x = cx;
		t->tail_y = cy;
		if ( caret ) {
			bar.left = cx + 1;  bar.right = cx + 3;
			bar.top = cy + 1;   bar.bottom = cy + LT_LH - 1;
			(void)dp_fill_rect(w->gid, &bar, CARET);
		}
	}

	/* the window's bar told what there is and what is shown */
	memset(&b, 0, sizeof(b));
	b.lo = 0;
	b.hi = ( t->total > 0 ) ? t->total : 1;
	b.clo = ( t->total > rows ) ? first : 0;
	b.chi = ( t->total > rows ) ? first + rows : b.hi;
	(void)ob_wri_rec(w->kw, OB_WR_BARS, 0, &b, sizeof(b), &asz);
	if ( !t->hold ) {
		(void)wm_obj_flush(w->kw, NULL);
	}
}

EXPORT BOOL lt_pointer( LTERM *t, CONST T_OBNTM *m )
{
	INT	first;

	if ( m->event == OB_E_WHEEL ) {
		if ( m->code != 0 || m->dz == 0 || wm_look(LK_PD_WHEEL) == 0 ) return FALSE;
		lt_wind(t, m->dz * LT_WHEEL);
		return TRUE;
	}
	if ( m->event == OB_E_SCROLL && m->code == OB_BAR_R ) {
		/* the window's bar worked: the view's first row asked to be x */
		first = m->x;
		t->back = t->total - t->shown - first;
		lt_wind(t, 0);
		return TRUE;
	}
	return FALSE;
}

/* ---------------------------------------------------------------- the stretch taken */

EXPORT CONST UB *lt_line_of( LTERM *t, INT line, INT *p_len )
{
	INT	k;

	if ( line < 0 || line >= t->n ) return NULL;
	k = ( t->first + line ) % LT_LINES;
	*p_len = t->len[k];
	return t->line[k];
}

EXPORT BOOL lt_hit( LTERM *t, INT x, INT y, INT *p_line, INT *p_byte )
{
	INT	want, row = 0, i, k, at, e, j, prev, wp, wj, width = t->wrap_w;
	CONST UB *s;

	if ( t->n <= 0 || width <= 0 ) return FALSE;
	want = t->view_first + ( ( y < LT_PAD ) ? 0 : ( y - LT_PAD ) / LT_LH );
	x -= LT_PAD;
	for ( i = 0; i < t->n; i++ ) {
		k = ( t->first + i ) % LT_LINES;
		if ( t->rows[k] == 0 ) t->rows[k] = rows_of(t->line[k], t->len[k], width);
		if ( want < row + t->rows[k] ) break;
		row += t->rows[k];
	}
	if ( i >= t->n ) {
		/* below the lines: the end of the last */
		*p_line = t->n - 1;
		*p_byte = t->len[( t->first + t->n - 1 ) % LT_LINES];
		return TRUE;
	}
	s = t->line[k];
	*p_line = i;
	/* the row of the line, and the letter in it nearest x */
	at = 0;
	e = ( t->len[k] > 0 ) ? row_end(s, 0, t->len[k], width) : 0;
	while ( row < want && e < t->len[k] ) {
		at = e;
		e = row_end(s, at, t->len[k], width);
		row++;
	}
	prev = at;
	wp = 0;
	for ( j = at + 1; j <= e; j++ ) {
		if ( j < e && ( s[j] & 0xC0 ) == 0x80 ) continue;
		wj = width_of(s + at, j - at);
		if ( x < ( wp + wj ) / 2 ) break;
		prev = j;
		wp = wj;
	}
	*p_byte = prev;
	return TRUE;
}

EXPORT void lt_sel_set( LTERM *t, INT al, INT ab, INT bl, INT bb )
{
	t->sa_l = al;
	t->sa_b = ab;
	t->sb_l = bl;
	t->sb_b = bb;
	t->sel = (BOOL)!( al == bl && ab == bb );
}

EXPORT void lt_sel_clear( LTERM *t )
{
	t->sel = FALSE;
}

EXPORT INT lt_sel_text( LTERM *t, UB *out, INT max )
{
	INT	l0, l1, li, a, b, len, n = 0, i, need = 0;
	CONST UB *s;

	if ( !t->sel ) return 0;
	l0 = ( t->sa_l < t->sb_l ) ? t->sa_l : t->sb_l;
	l1 = ( t->sa_l < t->sb_l ) ? t->sb_l : t->sa_l;
	for ( li = l0; li <= l1; li++ ) {
		s = lt_line_of(t, li, &len);
		if ( s == NULL ) break;
		if ( !sel_part(t, li, len, &a, &b) ) a = b = 0;
		if ( out == NULL ) {
			need += b - a + 1;
			continue;
		}
		for ( i = a; i < b && n < max; i++ ) out[n++] = s[i];
		if ( li < l1 && n < max ) out[n++] = '\n';
	}
	return ( out == NULL ) ? need : n;
}

/* ---------------------------------------------------------------- the window */

EXPORT ER lt_open( LTWIN *w, CONST char *name, CONST char *json )
{
	T_OBCRE	c;
	T_OBNTF	req;
	ER	er;

	memset(w, 0, sizeof(*w));
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)name;
	c.json = (CONST UB *)json;
	c.jsonsz = (INT)strlen(json);
	er = ob_cre_obj(&c, &w->win);
	if ( er < E_OK ) {
		return er;
	}
	w->kw = ob_opn_obj(&w->win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	w->gid = ( w->kw > 0 ) ? wm_obj_gid(w->kw) : E_ID;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	w->port = ( ob_cre_obj(&c, &w->ch) >= E_OK )
		? ob_opn_obj(&w->ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) : E_NOEXS;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY
		   | OB_E_REDRAW | OB_E_DELETE | OB_E_WHEEL | OB_E_SCROLL;
	if ( w->kw <= 0 || w->gid < 0 || w->port <= 0
	  || ob_ntf_evt(w->kw, OB_REC_ANY, &req, w->port) <= 0 ) {
		lt_close(w);
		return E_OBJ;
	}
	return E_OK;
}

EXPORT void lt_close( LTWIN *w )
{
	if ( w->port > 0 ) {
		ob_cls_obj(w->port);
		(void)ob_del_obj(&w->ch);
	}
	if ( w->kw > 0 ) {
		ob_cls_obj(w->kw);
	}
	(void)ob_del_obj(&w->win);
	w->port = w->kw = 0;
}
