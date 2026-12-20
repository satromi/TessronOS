/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lt_vt.c
 *	A screen of a terminal in a window of a program's own: what
 *	コンソール and コード編集 show of a POSIX program on a pseudo
 *	terminal (design 5.8.4, 16.5.19)
 *
 *	The bytes the program writes are taken as xterm takes them, for the
 *	terminals xterm-256color and tessron (tools/netbsd/port/terminfo.src):
 *	the controls of a VT100 and the sequences of the ANSI standard -- the
 *	cursor addressed and moved, lines and letters put in and taken out, a
 *	scrolling region and origin mode, the colours (eight, sixteen, 256 of
 *	a table, or 24 bits of red, green and blue) with bold, faint, italic,
 *	underline, reverse, strike and overline, a second screen for the
 *	programs that take the whole of it, the lines of the DEC set, the
 *	keys of the cursor in either of their forms. The modes a full-screen
 *	program asks of its terminal -- the mouse reported, focus told, what
 *	is pasted bracketed, output held until it is whole, the cursor's
 *	shape -- are kept for the caller, which reports and draws by them.
 *	UTF-8 throughout: a letter of the wide East Asian kind takes two
 *	cells, marks go on the letter before. The lines that go off the top
 *	of the first screen while its scrolling region is the whole of it go
 *	into the screen's history, their cells' looks with them, shown above
 *	the screen when the view is wound back, and into the window's record
 *	of lines (LTERM) when there is one. Answers the terminal gives (where
 *	the cursor is, what it is, which modes it has, its colours, its size)
 *	are kept for the caller to send. The strings a program sends that a
 *	terminal does not show (DCS, APC, PM, SOS, and OSC but for the title,
 *	the colours asked, the links and the clipboard) are passed over whole.
 *
 *	A row that the letters went on from, past the last column, is marked
 *	as going on (VP_CONT at its column 0), and so is one after a row
 *	filled to its last column that the program then ended with CR LF,
 *	as the programs that break a long line at the screen's width do: the
 *	selection's text and the record of lines join such rows into the one
 *	line they were. The letters written under an OSC 8 link keep its
 *	address; OSC 52 hands what a program puts in the clipboard to the
 *	caller (on_clip), and asking for what is in it (?) is not answered,
 *	so that a program cannot read what the person copied.
 */

#include "lterm.h"
#include <ts/umem.h>

#define INK		0x00000000U
#define GROUND		0x00FFFFFFU

/* The sixteen colours: the eight, then the eight bright ones */
LOCAL CONST UW vt_colour[16] = {
	0x00000000U, 0x00B00000U, 0x00008000U, 0x00806000U,
	0x000030C0U, 0x00900090U, 0x00008080U, 0x00C0C0C0U,
	0x00606060U, 0x00FF3030U, 0x0030C030U, 0x00C0A000U,
	0x004070FFU, 0x00E040E0U, 0x0020C0C0U, 0x00FFFFFFU,
};

/* The states of the parser */
#define VTS_GROUND	0
#define VTS_ESC		1
#define VTS_CSI		2
#define VTS_SKIP	3		/* one byte more, passed over (a set of letters chosen) */
#define VTS_OSC		4
#define VTS_OSC_ESC	5		/* an ESC in an OSC: ST if '\' follows */
#define VTS_STR		6		/* DCS, APC, PM, SOS: up to ST */
#define VTS_STR_ESC	7
#define VTS_GSET0	8		/* ESC ( : the next byte names G0 */
#define VTS_GSET1	9		/* ESC ) : G1 */

#define PCOLON		0x40000000	/* a parameter that came after ':' rather than ';' */
#define PVAL(x)		( (x) & ~PCOLON )

#define SYNC_MAX_MS	150		/* output held (2026) is drawn after this however it stands */

/* ---------------------------------------------------------------- letters */

#include "lt_width.c"

/* A code point in UTF-8: its bytes in u, how many */
LOCAL INT utf8_of( UW c, UB *u )
{
	if ( c < 0x80 ) {
		u[0] = (UB)c;
		return 1;
	}
	if ( c < 0x800 ) {
		u[0] = (UB)( 0xC0 | ( c >> 6 ) );
		u[1] = (UB)( 0x80 | ( c & 0x3F ) );
		return 2;
	}
	if ( c < 0x10000 ) {
		u[0] = (UB)( 0xE0 | ( c >> 12 ) );
		u[1] = (UB)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
		u[2] = (UB)( 0x80 | ( c & 0x3F ) );
		return 3;
	}
	u[0] = (UB)( 0xF0 | ( c >> 18 ) );
	u[1] = (UB)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
	u[2] = (UB)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
	u[3] = (UB)( 0x80 | ( c & 0x3F ) );
	return 4;
}

/* The lines and signs of the DEC set ('0'), for 0x5F..0x7E */
LOCAL CONST UH vt_dec[32] = {
	0x00A0, 0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0,
	0x00B1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C,
	0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534,
	0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7,
};

/* ---------------------------------------------------------------- the screen */

#define VT_PAGE		4096

/*
 * Pages for `size` bytes, zero filled, made at once so that running
 * out is answered here and not as a fault at their first touch; how
 * many bytes they are in *p_got. NULL when there is no memory.
 */
LOCAL void *vt_pages( SZ size, SZ *p_got )
{
	void	*p = NULL;
	SZ	n = ( size + VT_PAGE - 1 ) & ~(SZ)( VT_PAGE - 1 );

	if ( n <= 0 || ts_map_mem(&p, n, 0, TS_MEM_READ) < E_OK ) return NULL;
	if ( ts_ctl_mem(p, n, TS_MEM_RW) < E_OK ) {
		(void)ts_unm_mem(p, n);
		return NULL;
	}
	*p_got = n;
	return p;
}

LOCAL VTCELL *row_of( LTVT *v, INT s, INT row )
{
	return v->room.scr[s] + (SZ)row * v->room.cols;
}

LOCAL VTCELL *cell( LTVT *v, INT row, INT col )
{
	return row_of(v, v->alt, row) + col;
}

LOCAL void blank( LTVT *v, VTCELL *c )
{
	c->ch[0] = ' ';
	c->n = 1;
	c->w = 1;
	c->attr = 0;
	c->pad = 0;
	c->fg = VC_DEFAULT;
	c->bg = v->bg;		/* a line cleared takes the colour of the ground set (bce) */
}

LOCAL void dirty( LTVT *v, INT row )
{
	if ( row >= 0 && row < v->rows ) v->room.dirty[row] = TRUE;
}

LOCAL void dirty_all( LTVT *v )
{
	INT	r;

	for ( r = 0; r < v->rows; r++ ) v->room.dirty[r] = TRUE;
}

LOCAL void clear_cells( LTVT *v, INT row, INT c0, INT c1 )
{
	INT	c;

	if ( row < 0 || row >= v->rows ) return;
	if ( c0 < 0 ) c0 = 0;
	if ( c1 > v->cols ) c1 = v->cols;
	/* half of a wide letter left at either edge goes with the rest */
	if ( c0 > 0 && c0 < v->cols && cell(v, row, c0)->w == 0 ) c0--;
	if ( c1 < v->cols && c1 > 0 && cell(v, row, c1)->w == 0 ) c1++;
	for ( c = c0; c < c1; c++ ) blank(v, cell(v, row, c));
	dirty(v, row);
}

/*
 * A line of the first screen going off its top: into the record of
 * lines, to its last letter that is not a space, however wide the
 * screen is -- handed on a piece at a time.
 */
LOCAL BOOL goes_on( LTVT *v, INT row )
{
	return (BOOL)( row + 1 < v->rows && ( cell(v, row + 1, 0)->pad & VP_CONT ) != 0 );
}

LOCAL void to_log( LTVT *v, INT row )
{
	UB	buf[256];
	INT	c, n = 0, k, last;
	VTCELL	*x;
	BOOL	on = goes_on(v, row);

	if ( v->log == NULL || v->alt ) return;
	for ( last = v->cols - 1; last >= 0 && !on; last-- ) {
		x = cell(v, row, last);
		if ( x->w != 0 && !( x->n == 1 && x->ch[0] == ' ' ) ) break;
	}
	if ( on ) last = v->cols - 1;		/* the line goes on in the next row: whole, without its end */
	for ( c = 0; c <= last; c++ ) {
		x = cell(v, row, c);
		if ( x->w == 0 ) continue;
		if ( n + x->n > (INT)sizeof(buf) ) {
			lt_put(v->log, buf, n);
			n = 0;
		}
		for ( k = 0; k < x->n; k++ ) buf[n++] = x->ch[k];
	}
	if ( n == (INT)sizeof(buf) ) {
		lt_put(v->log, buf, n);
		n = 0;
	}
	if ( !on ) buf[n++] = '\n';
	if ( n > 0 ) lt_put(v->log, buf, n);
}

/* The selection's rows moved by k with the rows top..bot of the screen; given up when they leave */
LOCAL void sel_scrolled( LTVT *v, INT top, INT bot, INT k )
{
	INT	r0, r1;

	if ( !v->sel ) return;
	r0 = ( v->sa_r < v->sb_r ) ? v->sa_r : v->sb_r;
	r1 = ( v->sa_r < v->sb_r ) ? v->sb_r : v->sa_r;
	if ( r1 < top || r0 > bot ) return;
	if ( r0 < top || r1 > bot || r0 + k < top || r1 + k > bot ) {
		v->sel = FALSE;			/* a part goes out of the rows that move: not the text taken any more */
		return;
	}
	v->sa_r += k;
	v->sb_r += k;
}

/* ---------------------------------------------------------------- the history */

/*
 * A line of the history in its bytes: a letter of one byte of ASCII
 * (0x20 .. 0x7E) one cell wide as it is; any other letter HC_ONE or
 * HC_TWO (the cells it takes), its length and its bytes; HC_LOOK and
 * the attributes, the ink and the ground (4 bytes each, the low byte
 * first) where the look changes. A line starts in the window's own
 * look, and each row that goes on in it says its look again.
 */
#define HC_ONE		0x01
#define HC_TWO		0x02
#define HC_LOOK		0x1B
#define HC_LOOK_LEN	9
#define HL_SHARE	4		/* a line is at most this part of the ring of bytes; past it a new one */
#define HL_BYTES	32		/* bytes a line is reckoned at, to part the room between the two rings */

#define HB(h, i)	( (h)->text[(SZ)( (i) % (UD)(h)->tcap )] )
#define HL(h, i)	( &(h)->line[(SZ)( (i) % (UD)(h)->lcap )] )

/* Reading a line's letters */
typedef struct {
	UD	at, end;
	UB	attr;
	UW	fg, bg;
} HREAD;

LOCAL BOOL hist_room( LTVT *v )
{
	VTHIST	*h = &v->hist;
	SZ	b, n;
	void	*p = NULL;

	if ( h->mem != NULL ) return TRUE;
	if ( h->none ) return FALSE;
	b = ( lt_hist_budget() + VT_PAGE - 1 ) & ~(SZ)( VT_PAGE - 1 );
	n = b / ( (SZ)sizeof(VTHLINE) + HL_BYTES );
	/* reserved, its pages made as the history reaches them */
	if ( n < 16 || ts_map_mem(&p, b, 0, TS_MEM_RW) < E_OK || p == NULL ) {
		h->none = TRUE;
		return FALSE;
	}
	h->mem = p;
	h->size = b;
	h->line = (VTHLINE *)p;
	h->lcap = (INT)n;
	h->text = (UB *)p + n * (SZ)sizeof(VTHLINE);
	h->tcap = b - n * (SZ)sizeof(VTHLINE);
	h->t0 = h->t1 = h->l0 = h->l1 = 0;
	h->open = FALSE;
	h->width = 0;
	h->total = 0;
	h->c_ok = h->d_ok = FALSE;
	return TRUE;
}

EXPORT void lt_vt_hist_clear( LTVT *v )
{
	VTHIST	*h = &v->hist;

	h->t0 = h->t1 = h->l0 = h->l1 = 0;
	h->open = FALSE;
	h->total = 0;
	h->endcol = 0;
	h->c_ok = h->d_ok = FALSE;
	if ( v->back != 0 ) v->hdirty = TRUE;
	v->back = 0;
	if ( v->sel && ( v->sa_r < 0 || v->sb_r < 0 ) ) v->sel = FALSE;
	if ( v->held && v->sa_r < 0 ) v->held = FALSE;
}

LOCAL void hist_free( LTVT *v )
{
	if ( v->hist.mem != NULL ) (void)ts_unm_mem(v->hist.mem, v->hist.size);
	memset(&v->hist, 0, sizeof(v->hist));
}

LOCAL void hread_start( VTHIST *h, CONST VTHLINE *l, HREAD *r )
{
	r->at = l->off;
	r->end = l->off + (UD)l->len;
	r->attr = 0;
	r->fg = r->bg = VC_DEFAULT;
}

LOCAL UW hread_w( VTHIST *h, UD at )
{
	return (UW)HB(h, at) | ( (UW)HB(h, at + 1) << 8 ) | ( (UW)HB(h, at + 2) << 16 ) | ( (UW)HB(h, at + 3) << 24 );
}

/* The next letter: the cells it takes, its bytes in buf (room for 44) and their count; 0 at the end */
LOCAL INT hread_letter( VTHIST *h, HREAD *r, UB *buf, INT *p_n )
{
	UB	c;
	INT	n, k;

	while ( r->at < r->end ) {
		c = HB(h, r->at);
		r->at++;
		if ( c == HC_LOOK ) {
			r->attr = HB(h, r->at);
			r->fg = hread_w(h, r->at + 1);
			r->bg = hread_w(h, r->at + 5);
			r->at += HC_LOOK_LEN;
			continue;
		}
		if ( c == HC_ONE || c == HC_TWO ) {
			n = HB(h, r->at);
			r->at++;
			for ( k = 0; k < n; k++ ) {
				if ( k < (INT)sizeof(((VTCELL *)0)->ch) ) buf[k] = HB(h, r->at);
				r->at++;
			}
			if ( n > (INT)sizeof(((VTCELL *)0)->ch) ) n = (INT)sizeof(((VTCELL *)0)->ch);
			if ( n == 0 ) {
				buf[0] = ' ';
				n = 1;
			}
			*p_n = n;
			return (INT)c;
		}
		buf[0] = c;
		*p_n = 1;
		return 1;
	}
	return 0;
}

/* The rows a line takes at a width, and the column its letters end at */
LOCAL INT line_rows( VTHIST *h, CONST VTHLINE *l, INT cols, INT *p_end )
{
	HREAD	r;
	UB	buf[48];
	INT	w, n, col = 0, rows = 1;

	hread_start(h, l, &r);
	while ( ( w = hread_letter(h, &r, buf, &n) ) > 0 ) {
		if ( col + w > cols ) {
			rows++;
			col = 0;
		}
		col += w;
	}
	*p_end = col;
	return rows;
}

/* The rows of the history at the screen's width, counted again when the width changed */
EXPORT INT lt_vt_hist_rows( LTVT *v )
{
	VTHIST	*h = &v->hist;
	VTHLINE	*l;
	UD	i;
	INT	end = 0;

	if ( h->mem == NULL || v->cols <= 0 ) return 0;
	if ( h->width != v->cols ) {
		h->width = v->cols;
		h->total = 0;
		h->c_ok = h->d_ok = FALSE;
		for ( i = h->l0; i < h->l1; i++ ) {
			l = HL(h, i);
			l->rows = line_rows(h, l, h->width, &end);
			h->total += l->rows;
		}
		h->endcol = end;
	}
	return h->total;
}

/* The oldest line given up */
LOCAL void hist_drop( VTHIST *h )
{
	VTHLINE	*l = HL(h, h->l0);

	if ( h->l0 >= h->l1 ) return;
	h->total -= l->rows;
	if ( h->c_ok ) {
		if ( h->c_line == h->l0 ) h->c_ok = FALSE;
		else h->c_row -= l->rows;
	}
	if ( h->d_ok && h->d_line == h->l0 ) h->d_ok = FALSE;
	h->l0++;
	h->t0 = ( h->l0 < h->l1 ) ? HL(h, h->l0)->off : h->t1;
	if ( h->l0 == h->l1 ) h->open = FALSE;
}

/* A new line at the foot, empty: a row */
LOCAL void hist_new( VTHIST *h )
{
	VTHLINE	*l;

	if ( h->l1 - h->l0 >= (UD)h->lcap ) hist_drop(h);
	l = HL(h, h->l1);
	l->off = h->t1;
	l->len = 0;
	l->rows = 1;
	h->l1++;
	h->total++;
	h->grown++;
	h->endcol = 0;
	h->open = FALSE;
}

/* Bytes onto the end of the last line; FALSE when it would be longer than a line may be */
LOCAL BOOL hist_bytes( VTHIST *h, CONST UB *s, INT n )
{
	VTHLINE	*l = HL(h, h->l1 - 1);
	INT	i;

	if ( (SZ)l->len + n > h->tcap / HL_SHARE ) return FALSE;
	/* the line itself is less than the ring: room is made by the older ones going */
	while ( h->t1 - h->t0 + (UD)n > (UD)h->tcap ) hist_drop(h);
	for ( i = 0; i < n; i++ ) HB(h, h->t1 + (UD)i) = s[i];
	h->t1 += (UD)n;
	l->len += n;
	return TRUE;
}

/* A letter of w cells laid out after the last line's: a row more when it does not fit */
LOCAL void hist_lay( VTHIST *h, INT w )
{
	if ( h->endcol + w > h->width ) {
		HL(h, h->l1 - 1)->rows++;
		h->total++;
		h->grown++;
		h->endcol = 0;
	}
	h->endcol += w;
}

LOCAL INT look_bytes( UB *b, UB attr, UW fg, UW bg )
{
	INT	k;

	b[0] = HC_LOOK;
	b[1] = attr;
	for ( k = 0; k < 4; k++ ) {
		b[2 + k] = (UB)( fg >> ( 8 * k ) );
		b[6 + k] = (UB)( bg >> ( 8 * k ) );
	}
	return 1 + HC_LOOK_LEN;
}

/* A letter's bytes; past the length a line may be, the rest goes on a new line */
LOCAL void hist_put( VTHIST *h, CONST UB *b, INT n, INT w, UB attr, UW fg, UW bg )
{
	UB	look[16];

	if ( !hist_bytes(h, b, n) ) {
		hist_new(h);
		(void)hist_bytes(h, look, look_bytes(look, attr, fg, bg));
		(void)hist_bytes(h, b, n);
	}
	hist_lay(h, w);
}

/* A blank that is not kept at the end of a line: a space with nothing to show */
LOCAL BOOL plain_blank( CONST VTCELL *x )
{
	return (BOOL)( x->w != 0 && x->n == 1 && x->ch[0] == ' ' && x->bg == VC_DEFAULT
		       && ( x->attr & ( A_REV | A_UNDER | A_STRIKE | A_OVER ) ) == 0 );
}

/*
 * A row of the first screen going off its top, into the history: its
 * cells to the last that shows anything, or all of them when the line
 * goes on in the next row. The rows added at the foot of the history.
 */
LOCAL INT hist_push( LTVT *v, INT row )
{
	VTHIST	*h = &v->hist;
	VTCELL	*x;
	UB	b[64];
	INT	c, k, last, n;
	UB	attr = 0;
	UW	fg = VC_DEFAULT, bg = VC_DEFAULT;
	BOOL	on = goes_on(v, row), first = TRUE;
	UD	was;

	if ( !hist_room(v) ) return 0;
	(void)lt_vt_hist_rows(v);
	was = h->grown;
	last = v->cols - 1;
	if ( !on ) {
		while ( last >= 0 && plain_blank(cell(v, row, last)) ) last--;
	}
	if ( !h->open || h->l1 == h->l0 ) {
		hist_new(h);
		first = FALSE;			/* a new line starts in the window's look */
	}
	for ( c = 0; c <= last; c++ ) {
		x = cell(v, row, c);
		if ( x->w == 0 ) continue;
		if ( first || x->attr != attr || x->fg != fg || x->bg != bg ) {
			attr = x->attr;
			fg = x->fg;
			bg = x->bg;
			n = look_bytes(b, attr, fg, bg);
			if ( !hist_bytes(h, b, n) ) {
				hist_new(h);
				(void)hist_bytes(h, b, n);
			}
			first = FALSE;
		}
		if ( x->n == 1 && x->ch[0] >= 0x20 && x->ch[0] < 0x7F && x->w == 1 ) {
			hist_put(h, x->ch, 1, 1, attr, fg, bg);
			continue;
		}
		n = 0;
		b[n++] = ( x->w == 2 ) ? HC_TWO : HC_ONE;
		b[n++] = ( x->n > 0 ) ? x->n : 1;
		if ( x->n > 0 ) {
			for ( k = 0; k < x->n && k < (INT)sizeof(x->ch); k++ ) b[n++] = x->ch[k];
		} else {
			b[n++] = ' ';
		}
		hist_put(h, b, n, ( x->w == 2 ) ? 2 : 1, attr, fg, bg);
	}
	h->open = on;
	return (INT)( h->grown - was );
}

/* The line a row of the history (from the oldest) is in, and the row the line starts at */
LOCAL BOOL hist_find( VTHIST *h, INT want, UD *p_line, INT *p_first )
{
	UD	i;
	INT	row;

	if ( h->l1 == h->l0 || want < 0 || want >= h->total ) return FALSE;
	if ( h->c_ok ) {
		i = h->c_line;
		row = h->c_row;
	} else {
		i = h->l1 - 1;
		row = h->total - HL(h, i)->rows;
	}
	while ( want < row && i > h->l0 ) {
		i--;
		row -= HL(h, i)->rows;
	}
	while ( want >= row + HL(h, i)->rows && i + 1 < h->l1 ) {
		row += HL(h, i)->rows;
		i++;
	}
	if ( want < row || want >= row + HL(h, i)->rows ) return FALSE;
	h->c_ok = TRUE;
	h->c_line = i;
	h->c_row = row;
	*p_line = i;
	*p_first = row;
	return TRUE;
}

/* A row of the history laid out in cells: o, cols of them */
LOCAL void hist_row( LTVT *v, UD li, INT seg, VTCELL *o )
{
	VTHIST	*h = &v->hist;
	HREAD	rd, was;
	UB	buf[48];
	INT	col = 0, r = 0, w, n, k, c;
	VTCELL	*x;

	for ( c = 0; c < v->cols; c++ ) {
		x = &o[c];
		x->ch[0] = ' ';
		x->n = 1;
		x->w = 1;
		x->attr = 0;
		x->pad = 0;
		x->fg = x->bg = VC_DEFAULT;
	}
	hread_start(h, HL(h, li), &rd);
	if ( h->d_ok && h->d_line == li && h->d_seg <= seg ) {
		/* from the row laid out last, not from the line's start */
		rd.at = h->d_at;
		rd.attr = h->d_attr;
		rd.fg = h->d_fg;
		rd.bg = h->d_bg;
		r = h->d_seg;
	}
	for ( ;; ) {
		was = rd;
		if ( ( w = hread_letter(h, &rd, buf, &n) ) <= 0 ) break;
		if ( col + w > v->cols ) {
			r++;
			col = 0;
			if ( r == seg ) {
				h->d_ok = TRUE;
				h->d_line = li;
				h->d_seg = seg;
				h->d_at = was.at;
				h->d_attr = was.attr;
				h->d_fg = was.fg;
				h->d_bg = was.bg;
			}
		}
		if ( r > seg ) break;
		if ( r == seg && col + w <= v->cols ) {
			x = &o[col];
			for ( k = 0; k < n; k++ ) x->ch[k] = buf[k];
			x->n = (UB)n;
			x->w = (UB)w;
			x->attr = rd.attr;
			x->fg = rd.fg;
			x->bg = rd.bg;
			if ( w == 2 ) {
				x[1].n = 0;
				x[1].w = 0;
				x[1].attr = rd.attr;
				x[1].fg = rd.fg;
				x[1].bg = rd.bg;
			}
		}
		col += w;
	}
	if ( seg > 0 ) o[0].pad |= VP_CONT;
}

EXPORT VTCELL *lt_vt_row( LTVT *v, INT row, INT k )
{
	VTHIST	*h = &v->hist;
	UD	li;
	INT	first, total;

	if ( v->room.mem == NULL || row >= v->rows ) return NULL;
	if ( row >= 0 ) return row_of(v, v->alt, row);
	if ( v->alt ) return NULL;
	total = lt_vt_hist_rows(v);
	if ( row < -total || !hist_find(h, total + row, &li, &first) ) return NULL;
	hist_row(v, li, total + row - first, v->room.hrow[k & 1]);
	return v->room.hrow[k & 1];
}

/* Whether a row of the screen or the history goes on in the next */
LOCAL BOOL row_goes_on( LTVT *v, INT row )
{
	VTCELL	*n = lt_vt_row(v, row + 1, 1);

	return (BOOL)( n != NULL && ( n[0].pad & VP_CONT ) != 0 );
}

/* The rows the view may be wound back: none on the second screen */
LOCAL INT back_max( LTVT *v )
{
	return v->alt ? 0 : lt_vt_hist_rows(v);
}

EXPORT void lt_vt_wind( LTVT *v, INT rows )
{
	INT	m = back_max(v);

	v->back += rows;
	if ( v->back > m ) v->back = m;
	if ( v->back < 0 ) v->back = 0;
}

EXPORT void lt_vt_bar( LTVT *v, INT first )
{
	v->back = 0;
	lt_vt_wind(v, back_max(v) - first);
}

/*
 * The selection moved up with the rows: n rows went into the history
 * at its foot. Given up when its top leaves the history's.
 */
LOCAL void sel_into_hist( LTVT *v, INT n )
{
	if ( !v->sel && !v->held ) return;
	v->sa_r -= n;
	v->sb_r -= n;
	if ( v->sa_r < -lt_vt_hist_rows(v) || ( v->sel && v->sb_r < -lt_vt_hist_rows(v) ) ) {
		v->sel = v->held = FALSE;
	}
}

/*
 * The rows top..bot moved up by k. When they are the whole of the first
 * screen, the rows going off its top go into the history and the record
 * of lines, and the selection and a view wound back go with them, so
 * that what they showed is still what they show.
 */
LOCAL void scroll_up( LTVT *v, INT top, INT bot, INT k )
{
	INT	r, i, n;
	BOOL	keep = (BOOL)( top == 0 && bot == v->rows - 1 && !v->alt );

	if ( k > bot - top + 1 ) k = bot - top + 1;
	if ( !keep ) sel_scrolled(v, top, bot, -k);
	for ( i = 0; i < k; i++ ) {
		if ( keep ) {
			to_log(v, 0);
			n = hist_push(v, 0);
			if ( n == 1 ) {
				sel_into_hist(v, 1);
			} else {
				sel_scrolled(v, top, bot, -1);	/* nothing kept, or a row laid out otherwise */
				if ( v->sel && ( v->sa_r < 0 || v->sb_r < 0 ) ) v->sel = FALSE;
			}
			if ( v->back > 0 ) {
				v->back += n;
				lt_vt_wind(v, 0);
			}
		}
		for ( r = top; r < bot; r++ ) {
			memcpy(row_of(v, v->alt, r), row_of(v, v->alt, r + 1), sizeof(VTCELL) * (SZ)v->cols);
		}
		clear_cells(v, bot, 0, v->cols);
	}
	for ( r = top; r <= bot; r++ ) dirty(v, r);
}

LOCAL void scroll_down( LTVT *v, INT top, INT bot, INT k )
{
	INT	r, i;

	if ( k > bot - top + 1 ) k = bot - top + 1;
	sel_scrolled(v, top, bot, k);
	for ( i = 0; i < k; i++ ) {
		for ( r = bot; r > top; r-- ) {
			memcpy(row_of(v, v->alt, r), row_of(v, v->alt, r - 1), sizeof(VTCELL) * (SZ)v->cols);
		}
		clear_cells(v, top, 0, v->cols);
	}
	for ( r = top; r <= bot; r++ ) dirty(v, r);
}

LOCAL void line_feed( LTVT *v )
{
	if ( v->cy == v->bot ) {
		scroll_up(v, v->top, v->bot, 1);
	} else if ( v->cy < v->rows - 1 ) {
		dirty(v, v->cy);
		v->cy++;
		dirty(v, v->cy);
	}
}

LOCAL void move_to( LTVT *v, INT row, INT col )
{
	dirty(v, v->cy);
	if ( row < 0 ) row = 0;
	if ( row >= v->rows ) row = v->rows - 1;
	if ( col < 0 ) col = 0;
	if ( col >= v->cols ) col = v->cols - 1;
	v->cy = row;
	v->cx = col;
	v->wrapnext = FALSE;
	v->cont = FALSE;
	dirty(v, v->cy);
}

/* A row addressed by the program: within the scrolling region in origin mode */
LOCAL void goto_rc( LTVT *v, INT row, INT col )
{
	if ( v->origin ) {
		row += v->top;
		if ( row > v->bot ) row = v->bot;
		if ( row < v->top ) row = v->top;
	}
	move_to(v, row, col);
}

LOCAL void reset_tabs( LTVT *v )
{
	INT	c;

	for ( c = 0; c < v->room.cols; c++ ) v->room.tabs[c] = (UB)( ( c % 8 ) == 0 && c > 0 );
}

/*
 * Room for a screen of rows by cols: when the pages there are do not
 * hold it, pages for the larger of each are made, what the screens,
 * the stops and the rows to draw held is put in them at its place, and
 * the old pages go. FALSE when there is no memory: the room is as it
 * was.
 */
LOCAL BOOL vt_room( LTVT *v, INT rows, INT cols )
{
	VTROOM	*o = &v->room;
	INT	nr = ( rows > o->rows ) ? rows : o->rows;
	INT	nc = ( cols > o->cols ) ? cols : o->cols;
	SZ	cells, got = 0;
	UB	*m;
	VTCELL	*ns[2], *d, *nh;
	UB	*nt;
	BOOL	*nd;
	INT	s, r, c;

	if ( rows <= o->rows && cols <= o->cols ) return TRUE;
	cells = (SZ)nr * nc;
	m = (UB *)vt_pages((SZ)sizeof(BOOL) * nr + ( 2 * cells + 2 * nc ) * (SZ)sizeof(VTCELL) + nc, &got);
	if ( m == NULL ) return FALSE;
	nd = (BOOL *)m;
	ns[0] = (VTCELL *)( nd + nr );
	ns[1] = ns[0] + cells;
	nh = ns[1] + cells;
	nt = (UB *)( nh + 2 * nc );
	for ( s = 0; s < 2; s++ ) {
		for ( r = 0; r < nr; r++ ) {
			for ( c = 0; c < nc; c++ ) {
				d = &ns[s][(SZ)r * nc + c];
				if ( r < o->rows && c < o->cols ) *d = o->scr[s][(SZ)r * o->cols + c];
				else blank(v, d);
			}
		}
	}
	for ( c = 0; c < nc; c++ ) nt[c] = ( c < o->cols ) ? o->tabs[c] : (UB)( ( c % 8 ) == 0 && c > 0 );
	for ( r = 0; r < o->rows; r++ ) nd[r] = o->dirty[r];
	if ( o->mem != NULL ) (void)ts_unm_mem(o->mem, o->size);
	o->mem = m;
	o->size = got;
	o->rows = nr;
	o->cols = nc;
	o->scr[0] = ns[0];
	o->scr[1] = ns[1];
	o->hrow[0] = nh;
	o->hrow[1] = nh + nc;
	o->tabs = nt;
	o->dirty = nd;
	return TRUE;
}

/*
 * The parameters of a sequence, twice as many places as there are:
 * pages for them, what came so far put in. FALSE when there is no
 * memory.
 */
LOCAL BOOL par_grow( LTVT *v )
{
	SZ	got = 0;
	INT	*np = (INT *)vt_pages((SZ)sizeof(INT) * v->parcap * 2, &got);

	if ( np == NULL ) return FALSE;
	memcpy(np, v->par, sizeof(INT) * (SZ)v->npar);
	if ( v->room.par != NULL ) (void)ts_unm_mem(v->room.par, v->room.parsize);
	v->room.par = np;
	v->room.parsize = got;
	v->par = np;
	v->parcap = (INT)( got / (SZ)sizeof(INT) );
	return TRUE;
}

/* rows and cols the screen can be, with the room made for them: as asked, or the room there is */
LOCAL void vt_size( LTVT *v, INT *p_rows, INT *p_cols )
{
	if ( *p_rows < 2 ) *p_rows = 2;
	if ( *p_cols < 10 ) *p_cols = 10;
	if ( vt_room(v, *p_rows, *p_cols) ) return;
	if ( *p_rows > v->room.rows ) *p_rows = v->room.rows;
	if ( *p_cols > v->room.cols ) *p_cols = v->room.cols;
}

/* The modes and the pen as a terminal has them when it starts, and after DECSTR */
LOCAL void soft_reset( LTVT *v )
{
	v->top = 0;
	v->bot = v->rows - 1;
	v->show_cursor = TRUE;
	v->autowrap = TRUE;
	v->insert = FALSE;
	v->appkeys = FALSE;
	v->origin = FALSE;
	v->attr = 0;
	v->fg = v->bg = VC_DEFAULT;
	v->gset[0] = v->gset[1] = 'B';
	v->gl = 0;
	v->scx = v->scy = 0;
	v->sattr = 0;
	v->sfg = v->sbg = VC_DEFAULT;
	v->sorigin = FALSE;
	v->cursor_shape = 0;
}

/* The screen as it starts; keep: the history kept as it is (the reset a program asks for) */
LOCAL void vt_init( LTVT *v, LTERM *log, INT rows, INT cols, BOOL keep )
{
	VTROOM	room = v->room;
	VTHIST	hist = v->hist;
	UW	ink = v->ink, ground = v->ground;
	BOOL	coloured = v->coloured;
	void	(*on_clip)( void *arg, CONST UB *s, INT n ) = v->on_clip;
	void	*clip_arg = v->clip_arg;
	INT	wide = v->wide, high = v->high;
	INT	s, r, c;

	memset(v, 0, sizeof(*v));
	v->room = room;
	v->hist = hist;
	v->wide = wide;			/* the window stays as large as it was */
	v->high = high;
	v->bar_hi = -1;
	if ( !keep ) {
		v->hist.none = FALSE;		/* room is asked for again */
		lt_vt_hist_clear(v);
	}
	v->on_clip = on_clip;
	v->clip_arg = clip_arg;
	v->par = ( room.par != NULL ) ? room.par : v->par0;
	v->parcap = ( room.par != NULL ) ? (INT)( room.parsize / (SZ)sizeof(INT) ) : VT_PAR_FIRST;
	v->osc = ( room.str != NULL ) ? room.str : v->osc0;
	v->osccap = ( room.str != NULL ) ? (INT)room.strsize : VT_OSC_MAX;
	v->linknext = 1;
	v->log = log;
	v->coloured = coloured;
	v->ink = coloured ? ink : INK;
	v->ground = coloured ? ground : GROUND;
	v->mono = -1;
	v->fg = v->bg = VC_DEFAULT;
	vt_size(v, &rows, &cols);
	v->rows = rows;
	v->cols = cols;
	soft_reset(v);
	if ( v->room.mem == NULL ) {
		/* no memory even for the least: a screen of nothing, which nothing is written to */
		v->rows = v->cols = 0;
		v->bot = -1;
		return;
	}
	reset_tabs(v);
	for ( s = 0; s < 2; s++ ) {
		for ( r = 0; r < v->room.rows; r++ ) {
			for ( c = 0; c < v->room.cols; c++ ) blank(v, &row_of(v, s, r)[c]);
		}
	}
	dirty_all(v);
}

EXPORT void lt_vt_init( LTVT *v, LTERM *log, INT rows, INT cols )
{
	vt_init(v, log, rows, cols, FALSE);
}

EXPORT void lt_vt_free( LTVT *v )
{
	if ( v->room.mem != NULL ) (void)ts_unm_mem(v->room.mem, v->room.size);
	if ( v->room.par != NULL ) (void)ts_unm_mem(v->room.par, v->room.parsize);
	if ( v->room.str != NULL ) (void)ts_unm_mem(v->room.str, v->room.strsize);
	if ( v->room.links != NULL ) (void)ts_unm_mem(v->room.links, v->room.linksize);
	memset(&v->room, 0, sizeof(v->room));
	hist_free(v);
	v->back = 0;
	v->par = v->par0;
	v->parcap = VT_PAR_FIRST;
	v->npar = 0;
	v->osc = v->osc0;
	v->osccap = VT_OSC_MAX;
	v->nosc = 0;
	v->link = 0;
	v->sel = v->held = FALSE;
	v->rows = v->cols = 0;
	v->bot = -1;
}

EXPORT void lt_vt_colours( LTVT *v, UW ink, UW ground )
{
	v->ink = ink & 0x00FFFFFFU;
	v->ground = ground & 0x00FFFFFFU;
	v->coloured = TRUE;
	if ( v->room.mem != NULL ) dirty_all(v);
}

EXPORT void lt_vt_resize( LTVT *v, INT rows, INT cols )
{
	INT	s, r, c;

	if ( v->room.mem == NULL ) return;
	vt_size(v, &rows, &cols);
	if ( rows == v->rows && cols == v->cols ) return;
	/* the rows that no longer fit above the cursor go off the top as text scrolled would */
	while ( v->cy >= rows ) {
		scroll_up(v, 0, v->rows - 1, 1);
		v->cy--;
	}
	/* what was outside the screen shown is blank when it comes into it */
	for ( s = 0; s < 2; s++ ) {
		for ( r = 0; r < v->room.rows; r++ ) {
			for ( c = ( r < v->rows ) ? v->cols : 0; c < v->room.cols; c++ ) {
				blank(v, &row_of(v, s, r)[c]);
			}
		}
	}
	v->rows = rows;
	v->cols = cols;
	v->top = 0;
	v->bot = rows - 1;
	if ( v->cx >= cols ) v->cx = cols - 1;
	v->wrapnext = FALSE;
	v->sel = v->held = FALSE;	/* the cells it named are not where they were */
	lt_vt_wind(v, 0);		/* the history is laid out again at the new width */
	v->hdirty = TRUE;
	dirty_all(v);
}

EXPORT void lt_vt_flush( LTVT *v )
{
	INT	r, last = -1, c;

	v->alt = 0;
	for ( r = 0; r < v->rows; r++ ) {
		for ( c = 0; c < v->cols; c++ ) {
			VTCELL	*x = cell(v, r, c);

			if ( x->w != 0 && !( x->n == 1 && x->ch[0] == ' ' ) ) {
				last = r;
				break;
			}
		}
	}
	if ( v->cy > last ) last = v->cy - 1;	/* the cursor's own line is the prompt's to come */
	for ( r = 0; r <= last; r++ ) to_log(v, r);
	if ( last >= 0 && goes_on(v, last) && v->log != NULL ) lt_put(v->log, (CONST UB *)"\n", 1);
}

/* ---------------------------------------------------------------- letters put */

/*
 * The letter at col of the cursor's row, one cell wide, made two: it
 * takes the cell after it when the cursor is still there
 */
LOCAL void widen( LTVT *v, VTCELL *c, INT col )
{
	VTCELL	*d;

	if ( c->w != 1 || v->wrapnext || v->cx != col + 1 || col + 1 >= v->cols ) return;
	d = cell(v, v->cy, col + 1);
	if ( d->w == 2 && col + 2 < v->cols ) blank(v, cell(v, v->cy, col + 2));
	c->w = 2;
	d->n = 0;
	d->w = 0;
	d->attr = c->attr;
	d->fg = c->fg;
	d->bg = c->bg;
	d->pad = (UB)( c->pad & ~VP_CONT );
	if ( v->cx + 1 >= v->cols ) {
		v->cx = v->cols - 1;
		v->wrapnext = TRUE;
	} else {
		v->cx++;
	}
}

/* The cell of the letter before the cursor, and its column in *p_col */
LOCAL VTCELL *cell_before( LTVT *v, INT *p_col )
{
	INT	col = ( v->wrapnext || v->cx == 0 ) ? v->cx : v->cx - 1;
	VTCELL	*c = cell(v, v->cy, col);

	if ( c->w == 0 && col > 0 ) {
		col--;
		c = cell(v, v->cy, col);
	}
	*p_col = col;
	return c;
}

LOCAL BOOL is_ri( UW c )
{
	return (BOOL)( c >= 0x1F1E6 && c <= 0x1F1FF );
}

LOCAL void put_letter( LTVT *v, CONST UB *u, INT n, UW cp )
{
	INT	w, k, col;
	VTCELL	*c;
	UB	dec[4];

	if ( cp >= 0x80 && cp < 0xA0 ) return;		/* C1 controls in UTF-8: not shown */
	if ( cp >= 0x5F && cp <= 0x7E && v->gset[v->gl] == '0' ) {
		cp = vt_dec[cp - 0x5F];
		n = utf8_of(cp, dec);
		u = dec;
	}
	w = lt_cp_width(cp);
	if ( w == 0 ) {
		/* onto the letter before, when there is room in its cell */
		c = cell_before(v, &col);
		if ( c->n + n <= (INT)sizeof(c->ch) ) {
			for ( k = 0; k < n; k++ ) c->ch[c->n++] = u[k];
		}
		/*
		 * U+FE0F after a letter that is also an emoji shows it as the
		 * emoji, and U+20E3 after a digit, # or * shows it as a key, two
		 * cells wide, as the program counted it (lt_seq_width)
		 */
		if ( ( cp == 0xFE0F && lt_cp_vs16_wide(v->lastcp) ) || ( cp == 0x20E3 && lt_cp_keycap(v->lastcp) ) ) {
			widen(v, c, col);
		}
		dirty(v, v->cy);
		return;
	}
	/*
	 * An emoji after a zero width joiner that follows an emoji, and the
	 * second of a pair of regional indicators (a flag), go in the cell of
	 * the letter before: the sequence is one emoji, two cells wide
	 */
	if ( ( lt_cp_joins(cp) && lt_cp_joins(v->lastcp) ) || ( is_ri(cp) && is_ri(v->lastcp) ) ) {
		c = cell_before(v, &col);
		if ( c->w != 0 && c->n + n <= (INT)sizeof(c->ch)
		  && ( is_ri(cp) ? ( c->n == 4 )
				 : ( c->n >= 3 && c->ch[c->n - 3] == 0xE2 && c->ch[c->n - 2] == 0x80 && c->ch[c->n - 1] == 0x8D ) ) ) {
			for ( k = 0; k < n; k++ ) c->ch[c->n++] = u[k];
			widen(v, c, col);
			v->lastcp = is_ri(cp) ? 0 : cp;
			dirty(v, v->cy);
			return;
		}
	}
	for ( k = 0; k < n && k < (INT)sizeof(v->last); k++ ) v->last[k] = u[k];
	v->nlast = k;
	v->lastcp = cp;
	if ( v->wrapnext && v->autowrap ) {
		v->cx = 0;
		v->wrapnext = FALSE;
		line_feed(v);
		v->cont = TRUE;
	}
	if ( v->cx + w > v->cols ) {
		if ( !v->autowrap ) {
			v->cx = v->cols - w;
		} else {
			clear_cells(v, v->cy, v->cx, v->cols);
			v->cx = 0;
			line_feed(v);
			v->cont = TRUE;
		}
	}
	if ( v->insert ) {

		for ( col = v->cols - 1; col >= v->cx + w; col-- ) {
			*cell(v, v->cy, col) = *cell(v, v->cy, col - w);
		}
	}
	/* half of a wide letter written over takes the other half with it */
	c = cell(v, v->cy, v->cx);
	if ( c->w == 0 && v->cx > 0 ) blank(v, cell(v, v->cy, v->cx - 1));
	if ( c->w == 2 && v->cx + 1 < v->cols ) blank(v, cell(v, v->cy, v->cx + 1));
	if ( w == 2 && v->cx + 1 < v->cols && cell(v, v->cy, v->cx + 1)->w == 2 && v->cx + 2 < v->cols ) {
		blank(v, cell(v, v->cy, v->cx + 2));
	}

	for ( k = 0; k < n && k < (INT)sizeof(c->ch); k++ ) c->ch[k] = u[k];
	c->n = (UB)k;
	c->w = (UB)w;
	c->attr = v->attr;
	c->fg = v->fg;
	c->bg = v->bg;
	/*
	 * A letter at column 0 marks its row as going on from the one above
	 * when it came on from there; written over, the row keeps what it was
	 * until it is cleared
	 */
	c->pad = (UB)( ( ( v->cx == 0 ) ? ( ( c->pad & VP_CONT ) | ( v->cont ? VP_CONT : 0 ) ) : 0 ) | v->link );
	v->cont = FALSE;
	v->fullrow = FALSE;
	if ( w == 2 ) {
		VTCELL	*d = cell(v, v->cy, v->cx + 1);

		d->n = 0;
		d->w = 0;
		d->attr = v->attr;
		d->fg = v->fg;
		d->bg = v->bg;
		d->pad = (UB)v->link;
	}
	dirty(v, v->cy);
	if ( v->cx + w >= v->cols ) {
		v->cx = v->cols - 1;
		v->wrapnext = TRUE;
	} else {
		v->cx += w;
	}
}

/* ---------------------------------------------------------------- answers */

LOCAL void reply( LTVT *v, CONST char *s )
{
	while ( *s != 0 && v->nreply < (INT)sizeof(v->reply) ) v->reply[v->nreply++] = (UB)*s++;
}

LOCAL void reply_num( LTVT *v, INT n )
{
	UB	b[16];

	(void)lt_num(b, n);
	reply(v, (CONST char *)b);
}

LOCAL void reply_hex4( LTVT *v, UW c8 )
{
	static CONST char hex[] = "0123456789abcdef";
	char	b[5];

	/* 8 bits as the 16 X11 writes: the byte twice */
	b[0] = hex[( c8 >> 4 ) & 15];
	b[1] = hex[c8 & 15];
	b[2] = b[0];
	b[3] = b[1];
	b[4] = 0;
	reply(v, b);
}

LOCAL void reply_rgb( LTVT *v, UW rgb )
{
	reply(v, "rgb:");
	reply_hex4(v, ( rgb >> 16 ) & 0xFF);
	reply(v, "/");
	reply_hex4(v, ( rgb >> 8 ) & 0xFF);
	reply(v, "/");
	reply_hex4(v, rgb & 0xFF);
}

EXPORT INT lt_vt_reply( LTVT *v, UB *out, INT max )
{
	INT	n = ( v->nreply < max ) ? v->nreply : max, i;

	memcpy(out, v->reply, (SZ)n);
	for ( i = n; i < v->nreply; i++ ) v->reply[i - n] = v->reply[i];
	v->nreply -= n;
	return n;
}

/* ---------------------------------------------------------------- colours */

/* One of the 256 as 0x00RRGGBB: the sixteen, the cube of 6 by 6 by 6, the greys */
LOCAL UW index_rgb( INT i )
{
	static CONST UB level[6] = { 0, 95, 135, 175, 215, 255 };

	if ( i < 16 ) return vt_colour[i];
	if ( i < 232 ) {
		i -= 16;
		return ( (UW)level[i / 36] << 16 ) | ( (UW)level[( i / 6 ) % 6] << 8 ) | level[i % 6];
	}
	i = 8 + ( i - 232 ) * 10;
	return ( (UW)i << 16 ) | ( (UW)i << 8 ) | (UW)i;
}

EXPORT UW lt_vt_rgb( LTVT *v, UW c, BOOL fore )
{
	switch ( VC_KIND(c) ) {
	case VC_INDEX:	return index_rgb((INT)( c & 0xFF ));
	case VC_RGB:	return c & 0x00FFFFFFU;
	default:	return fore ? v->ink : v->ground;
	}
}

/* ---------------------------------------------------------------- the sequences */

LOCAL INT par( LTVT *v, INT i, INT dflt )
{
	return ( i < v->npar && PVAL(v->par[i]) > 0 ) ? PVAL(v->par[i]) : dflt;
}

/*
 * A colour of SGR 38 or 48 from parameter i on (the 5 or the 2): set in
 * *p_c, and the index of its last parameter answered. The parameters
 * come after ';' (38;5;n, 38;2;r;g;b) or after ':' (38:5:n, 38:2::r:g:b,
 * 38:2:r:g:b, the colour space left empty or left out).
 */
LOCAL INT sgr_colour( LTVT *v, INT i, UW *p_c )
{
	INT	kind, k, n;
	BOOL	colon = (BOOL)( i < v->npar && ( v->par[i] & PCOLON ) != 0 );

	if ( i >= v->npar ) return i - 1;
	kind = PVAL(v->par[i]);
	if ( colon ) {
		/* the group: what follows after ':' */
		for ( n = 0; i + 1 + n < v->npar && ( v->par[i + 1 + n] & PCOLON ) != 0; n++ ) ;
		if ( kind == 5 && n >= 1 ) {
			*p_c = VC_IDX(PVAL(v->par[i + 1]));
		} else if ( kind == 2 && n >= 3 ) {
			k = ( n >= 4 ) ? i + 2 : i + 1;
			*p_c = VC_RGB | ( (UW)( PVAL(v->par[k]) & 0xFF ) << 16 )
			     | ( (UW)( PVAL(v->par[k + 1]) & 0xFF ) << 8 ) | (UW)( PVAL(v->par[k + 2]) & 0xFF );
		}
		return i + n;
	}
	if ( kind == 5 && i + 1 < v->npar ) {
		*p_c = VC_IDX(PVAL(v->par[i + 1]));
		return i + 1;
	}
	if ( kind == 2 && i + 3 < v->npar ) {
		*p_c = VC_RGB | ( (UW)( PVAL(v->par[i + 1]) & 0xFF ) << 16 )
		     | ( (UW)( PVAL(v->par[i + 2]) & 0xFF ) << 8 ) | (UW)( PVAL(v->par[i + 3]) & 0xFF );
		return i + 3;
	}
	return v->npar - 1;
}

LOCAL void sgr( LTVT *v )
{
	INT	i, p;
	UW	c;

	if ( v->npar == 0 ) {
		v->attr = 0;
		v->fg = v->bg = VC_DEFAULT;
		return;
	}
	for ( i = 0; i < v->npar; i++ ) {
		p = PVAL(v->par[i]);
		/* 4 with a kind after ':' (4:3 and the like): every kind of underline drawn as one */
		if ( p == 4 && i + 1 < v->npar && ( v->par[i + 1] & PCOLON ) != 0 ) {
			if ( PVAL(v->par[i + 1]) == 0 ) v->attr &= (UB)~A_UNDER;
			else v->attr |= A_UNDER;
			for ( i++; i + 1 < v->npar && ( v->par[i + 1] & PCOLON ) != 0; i++ ) ;
			continue;
		}
		if ( p == 0 ) {
			v->attr = 0;
			v->fg = v->bg = VC_DEFAULT;
		} else if ( p == 1 ) v->attr |= A_BOLD;
		else if ( p == 2 ) v->attr |= A_DIM;
		else if ( p == 3 ) v->attr |= A_ITALIC;
		else if ( p == 4 || p == 21 ) v->attr |= A_UNDER;
		else if ( p == 5 || p == 6 ) ;			/* blinking: shown steady */
		else if ( p == 7 ) v->attr |= A_REV;
		else if ( p == 8 ) v->attr |= A_INVIS;
		else if ( p == 9 ) v->attr |= A_STRIKE;
		else if ( p == 22 ) v->attr &= (UB)~( A_BOLD | A_DIM );
		else if ( p == 23 ) v->attr &= (UB)~A_ITALIC;
		else if ( p == 24 ) v->attr &= (UB)~A_UNDER;
		else if ( p == 27 ) v->attr &= (UB)~A_REV;
		else if ( p == 28 ) v->attr &= (UB)~A_INVIS;
		else if ( p == 29 ) v->attr &= (UB)~A_STRIKE;
		else if ( p >= 30 && p <= 37 ) v->fg = VC_IDX(p - 30);
		else if ( p == 39 ) v->fg = VC_DEFAULT;
		else if ( p >= 40 && p <= 47 ) v->bg = VC_IDX(p - 40);
		else if ( p == 49 ) v->bg = VC_DEFAULT;
		else if ( p == 53 ) v->attr |= A_OVER;
		else if ( p == 55 ) v->attr &= (UB)~A_OVER;
		else if ( p >= 90 && p <= 97 ) v->fg = VC_IDX(p - 90 + 8);
		else if ( p >= 100 && p <= 107 ) v->bg = VC_IDX(p - 100 + 8);
		else if ( p == 38 || p == 48 || p == 58 ) {
			c = ( p == 48 ) ? v->bg : v->fg;
			i = sgr_colour(v, i + 1, &c);
			if ( p == 38 ) v->fg = c;
			else if ( p == 48 ) v->bg = c;
			/* 58, the underline's own colour: the underline is drawn in the letter's */
		} else {
			/* the others are passed over, with what follows them after ':' */
			while ( i + 1 < v->npar && ( v->par[i + 1] & PCOLON ) != 0 ) i++;
		}
	}
}

LOCAL void save_cursor( LTVT *v )
{
	v->scx = v->cx;
	v->scy = v->cy;
	v->sattr = v->attr;
	v->sfg = v->fg;
	v->sbg = v->bg;
	v->sorigin = v->origin;
}

LOCAL void restore_cursor( LTVT *v )
{
	move_to(v, v->scy, v->scx);
	v->attr = v->sattr;
	v->fg = v->sfg;
	v->bg = v->sbg;
	v->origin = v->sorigin;
}

LOCAL void alt_screen( LTVT *v, INT p, BOOL on )
{
	INT	r;

	if ( on != ( v->alt != 0 ) ) v->sel = v->held = FALSE;	/* the other screen: what was taken is not shown */
	if ( on && !v->alt ) {
		if ( p == 1049 ) save_cursor(v);
		v->alt = 1;
		v->back = 0;			/* the second screen has no history */
		if ( p != 47 ) for ( r = 0; r < v->rows; r++ ) clear_cells(v, r, 0, v->cols);
	} else if ( !on && v->alt ) {
		if ( p == 1047 || p == 1049 ) for ( r = 0; r < v->rows; r++ ) clear_cells(v, r, 0, v->cols);
		v->alt = 0;
		if ( p == 1049 ) restore_cursor(v);
	}
	dirty_all(v);
}

LOCAL void set_dec_mode( LTVT *v, INT p, BOOL on )
{
	switch ( p ) {
	case 1:		v->appkeys = on; break;
	case 6:		v->origin = on; goto_rc(v, 0, 0); break;
	case 7:		v->autowrap = on; break;
	case 25:	v->show_cursor = on; dirty(v, v->cy); break;
	case 47:
	case 1047:
	case 1049:	alt_screen(v, p, on); break;
	case 1048:	if ( on ) save_cursor(v); else restore_cursor(v); break;
	case 1000:
	case 1002:
	case 1003:
		if ( on ) v->mouse = p;
		else if ( v->mouse == p ) v->mouse = VT_MOUSE_OFF;
		break;
	case 1006:	v->mouse_sgr = on; break;
	case 1004:	v->focus = on; break;
	case 2004:	v->paste = on; break;
	case 2026:
		if ( on && !v->sync ) {
			UD	now = 0;

			(void)ts_get_mono(&now);
			v->sync_at = now;
		}
		v->sync = on;
		if ( !on ) dirty_all(v);
		break;
	default:
		break;			/* 12 (blinking) and the rest: not kept */
	}
}

/* Whether a mode is set (1), reset (2) or not known (0), for DECRQM */
LOCAL INT mode_state( LTVT *v, INT p, BOOL dec )
{
	BOOL	on;

	if ( !dec ) {
		if ( p == 4 ) return v->insert ? 1 : 2;
		if ( p == 20 ) return 2;
		return 0;
	}
	switch ( p ) {
	case 1:		on = v->appkeys; break;
	case 6:		on = v->origin; break;
	case 7:		on = v->autowrap; break;
	case 12:	on = FALSE; break;
	case 25:	on = v->show_cursor; break;
	case 47:
	case 1047:
	case 1049:	on = (BOOL)( v->alt != 0 ); break;
	case 1000:
	case 1002:
	case 1003:	on = (BOOL)( v->mouse == p ); break;
	case 1006:	on = v->mouse_sgr; break;
	case 1004:	on = v->focus; break;
	case 2004:	on = v->paste; break;
	case 2026:	on = v->sync; break;
	default:	return 0;
	}
	return on ? 1 : 2;
}

LOCAL void set_mode( LTVT *v, BOOL on )
{
	INT	i, p;

	for ( i = 0; i < v->npar; i++ ) {
		p = PVAL(v->par[i]);
		if ( v->pfx == '?' ) set_dec_mode(v, p, on);
		else if ( v->pfx == 0 && p == 4 ) v->insert = on;
	}
}

LOCAL void tab_forward( LTVT *v, INT n )
{
	while ( n-- > 0 ) {
		do {
			v->cx++;
		} while ( v->cx < v->cols - 1 && !v->room.tabs[v->cx] );
		if ( v->cx >= v->cols ) v->cx = v->cols - 1;
	}
	v->wrapnext = FALSE;
}

LOCAL void tab_back( LTVT *v, INT n )
{
	while ( n-- > 0 && v->cx > 0 ) {
		do {
			v->cx--;
		} while ( v->cx > 0 && !v->room.tabs[v->cx] );
	}
	v->wrapnext = FALSE;
}

/* The window operations a program may ask (CSI t): only the reports of size */
LOCAL void window_op( LTVT *v )
{
	INT	cw = ( v->cw > 0 ) ? v->cw : LT_PX / 2 + 1;

	switch ( par(v, 0, 0) ) {
	case 14:
		reply(v, "\033[4;");
		reply_num(v, v->rows * LT_LH);
		reply(v, ";");
		reply_num(v, v->cols * cw);
		reply(v, "t");
		break;
	case 16:
		reply(v, "\033[6;");
		reply_num(v, LT_LH);
		reply(v, ";");
		reply_num(v, cw);
		reply(v, "t");
		break;
	case 18:
		reply(v, "\033[8;");
		reply_num(v, v->rows);
		reply(v, ";");
		reply_num(v, v->cols);
		reply(v, "t");
		break;
	default:
		break;
	}
}

/* A sequence with an intermediate byte */
LOCAL void csi_imd( LTVT *v, UB f )
{
	INT	n;

	if ( v->imd == ' ' && f == 'q' ) {
		n = par(v, 0, 0);
		v->cursor_shape = ( n <= 6 ) ? n : 0;
		dirty(v, v->cy);
	} else if ( v->imd == '!' && f == 'p' ) {
		soft_reset(v);
		v->wrapnext = FALSE;
		dirty_all(v);
	} else if ( v->imd == '$' && f == 'p' ) {
		n = par(v, 0, 0);
		reply(v, ( v->pfx == '?' ) ? "\033[?" : "\033[");
		reply_num(v, n);
		reply(v, ";");
		reply_num(v, mode_state(v, n, (BOOL)( v->pfx == '?' )));
		reply(v, "$y");
	}
	/* the others (DECSCA, DECSACE and the like) are passed over */
}

/* Where the cursor is, as DSR 6 answers it (and DECXCPR with '?') */
LOCAL void reply_cursor( LTVT *v, BOOL dec )
{
	reply(v, dec ? "\033[?" : "\033[");
	reply_num(v, v->cy + 1 - ( v->origin ? v->top : 0 ));
	reply(v, ";");
	reply_num(v, v->cx + 1);
	reply(v, "R");
}

LOCAL void erase_display( LTVT *v, INT n )
{
	INT	r;

	if ( n == 0 ) {
		clear_cells(v, v->cy, v->cx, v->cols);
		for ( r = v->cy + 1; r < v->rows; r++ ) clear_cells(v, r, 0, v->cols);
	} else if ( n == 1 ) {
		for ( r = 0; r < v->cy; r++ ) clear_cells(v, r, 0, v->cols);
		clear_cells(v, v->cy, 0, v->cx + 1);
	} else if ( n == 2 ) {
		for ( r = 0; r < v->rows; r++ ) clear_cells(v, r, 0, v->cols);
	} else if ( n == 3 ) {
		lt_vt_hist_clear(v);		/* the lines kept, not the screen */
	}
}

LOCAL void erase_line( LTVT *v, INT n )
{
	if ( n == 0 ) clear_cells(v, v->cy, v->cx, v->cols);
	else if ( n == 1 ) clear_cells(v, v->cy, 0, v->cx + 1);
	else clear_cells(v, v->cy, 0, v->cols);
}

LOCAL void csi( LTVT *v, UB f )
{
	INT	n, r, c;

	if ( v->imd != 0 ) {
		csi_imd(v, f);
		return;
	}
	if ( v->pfx == '>' ) {
		if ( f == 'c' ) {
			reply(v, "\033[>0;10;1c");		/* a VT100 of version 10 */
		} else if ( f == 'q' ) {
			reply(v, "\033P>|tessron(1)\033\\");
		}
		return;					/* modifyOtherKeys, the kitty keys pushed: not taken */
	}
	if ( v->pfx == '<' || v->pfx == '=' ) return;
	if ( v->pfx == '?' ) {
		switch ( f ) {
		case 'h':	set_mode(v, TRUE); break;
		case 'l':	set_mode(v, FALSE); break;
		case 'n':	if ( par(v, 0, 0) == 6 ) reply_cursor(v, TRUE); break;
		case 'J':	erase_display(v, ( v->npar > 0 ) ? PVAL(v->par[0]) : 0); break;	/* selective erase as erase */
		case 'K':	erase_line(v, ( v->npar > 0 ) ? PVAL(v->par[0]) : 0); break;
		default:	break;		/* the kitty keys asked (u), XTSAVE and XTRESTORE: no answer */
		}
		return;
	}

	switch ( f ) {
	  case 'A':	move_to(v, v->cy - par(v, 0, 1), v->cx); break;
	  case 'B':
	  case 'e':	move_to(v, v->cy + par(v, 0, 1), v->cx); break;
	  case 'C':
	  case 'a':	move_to(v, v->cy, v->cx + par(v, 0, 1)); break;
	  case 'D':	move_to(v, v->cy, v->cx - par(v, 0, 1)); break;
	  case 'E':	move_to(v, v->cy + par(v, 0, 1), 0); break;
	  case 'F':	move_to(v, v->cy - par(v, 0, 1), 0); break;
	  case 'G':
	  case '`':	move_to(v, v->cy, par(v, 0, 1) - 1); break;
	  case 'd':	goto_rc(v, par(v, 0, 1) - 1, v->cx); break;
	  case 'H':
	  case 'f':	goto_rc(v, par(v, 0, 1) - 1, par(v, 1, 1) - 1); break;
	  case 'I':	tab_forward(v, par(v, 0, 1)); break;
	  case 'Z':	tab_back(v, par(v, 0, 1)); break;
	  case 'J':	erase_display(v, ( v->npar > 0 ) ? PVAL(v->par[0]) : 0); break;
	  case 'K':	erase_line(v, ( v->npar > 0 ) ? PVAL(v->par[0]) : 0); break;
	  case 'L':
		if ( v->cy >= v->top && v->cy <= v->bot ) scroll_down(v, v->cy, v->bot, par(v, 0, 1));
		break;
	  case 'M':
		if ( v->cy >= v->top && v->cy <= v->bot ) {
			n = par(v, 0, 1);
			if ( n > v->bot - v->cy + 1 ) n = v->bot - v->cy + 1;
			for ( r = 0; r < n; r++ ) {
				for ( c = v->cy; c < v->bot; c++ ) {
					memcpy(row_of(v, v->alt, c), row_of(v, v->alt, c + 1), sizeof(VTCELL) * (SZ)v->cols);
				}
				clear_cells(v, v->bot, 0, v->cols);
			}
			for ( r = v->cy; r <= v->bot; r++ ) dirty(v, r);
		}
		break;
	  case 'P':
		n = par(v, 0, 1);
		for ( c = v->cx; c < v->cols; c++ ) {
			if ( c + n < v->cols ) *cell(v, v->cy, c) = *cell(v, v->cy, c + n);
			else blank(v, cell(v, v->cy, c));
		}
		dirty(v, v->cy);
		break;
	  case '@':
		n = par(v, 0, 1);
		for ( c = v->cols - 1; c >= v->cx; c-- ) {
			if ( c - n >= v->cx ) *cell(v, v->cy, c) = *cell(v, v->cy, c - n);
			else blank(v, cell(v, v->cy, c));
		}
		dirty(v, v->cy);
		break;
	  case 'X':
		clear_cells(v, v->cy, v->cx, v->cx + par(v, 0, 1));
		break;
	  case 'b':
		/* the last letter again, as many times as asked: no more than the screen holds */
		n = par(v, 0, 1);
		if ( n > v->rows * v->cols ) n = v->rows * v->cols;
		while ( v->nlast > 0 && n-- > 0 ) put_letter(v, v->last, v->nlast, v->lastcp);
		break;
	  case 'S':	scroll_up(v, v->top, v->bot, par(v, 0, 1)); break;
	  case 'T':	scroll_down(v, v->top, v->bot, par(v, 0, 1)); break;
	  case 'm':	sgr(v); break;
	  case 'r':
		r = par(v, 0, 1) - 1;
		c = par(v, 1, v->rows) - 1;
		if ( c >= v->rows ) c = v->rows - 1;
		if ( r < c ) {
			v->top = r;
			v->bot = c;
			goto_rc(v, 0, 0);
		}
		break;
	  case 's':	save_cursor(v); break;
	  case 'u':	restore_cursor(v); break;
	  case 'h':	set_mode(v, TRUE); break;
	  case 'l':	set_mode(v, FALSE); break;
	  case 't':	window_op(v); break;
	  case 'g':
		n = ( v->npar > 0 ) ? PVAL(v->par[0]) : 0;
		if ( n == 0 ) v->room.tabs[v->cx] = 0;
		else if ( n == 3 ) memset(v->room.tabs, 0, (SZ)v->room.cols);
		break;
	  case 'n':
		n = par(v, 0, 0);
		if ( n == 6 ) reply_cursor(v, FALSE);
		else if ( n == 5 ) reply(v, "\033[0n");
		break;
	  case 'c':
		if ( par(v, 0, 0) == 0 ) reply(v, "\033[?1;2c");	/* a VT100 with the advanced video option */
		break;
	  default:
		break;				/* the others are passed over */
	}
}

/* ---------------------------------------------------------------- strings */

LOCAL INT osc_num( CONST UB *s, INT n, INT *p_at )
{
	INT	v = -1, i = *p_at;

	while ( i < n && s[i] >= '0' && s[i] <= '9' ) {
		v = ( ( v < 0 ) ? 0 : v * 10 ) + ( s[i] - '0' );
		if ( v > 100000 ) v = 100000;
		i++;
	}
	*p_at = i;
	return v;
}

/*
 * OSC 8: "params;URI" -- the letters that follow are written under the
 * address URI, up to an OSC 8 with none. Each address takes the next of
 * VT_LINKS places, the oldest given up; one too long is not kept.
 */
LOCAL void osc_link( LTVT *v, CONST UB *s, INT n )
{
	INT	i = 0, k;
	SZ	got = 0;
	UB	*d;

	while ( i < n && s[i] != ';' ) i++;		/* the parameters (id=...) are not used */
	if ( i >= n ) return;
	s += i + 1;
	n -= i + 1;
	if ( n <= 0 || n >= VT_LINK_MAX ) {
		v->link = 0;
		return;
	}
	if ( v->room.links == NULL ) {
		v->room.links = (UB *)vt_pages((SZ)VT_LINKS * VT_LINK_MAX, &got);
		if ( v->room.links == NULL ) return;
		v->room.linksize = got;
	}
	if ( v->linknext < 1 || v->linknext > VT_LINKS ) v->linknext = 1;
	k = v->linknext++;
	d = v->room.links + (SZ)( k - 1 ) * VT_LINK_MAX;
	memcpy(d, s, (SZ)n);
	d[n] = 0;
	v->link = k;
}

/* The value of a letter of base 64, -1 for one that is not */
LOCAL INT b64( UB c )
{
	if ( c >= 'A' && c <= 'Z' ) return c - 'A';
	if ( c >= 'a' && c <= 'z' ) return c - 'a' + 26;
	if ( c >= '0' && c <= '9' ) return c - '0' + 52;
	if ( c == '+' ) return 62;
	if ( c == '/' ) return 63;
	return -1;
}

/*
 * OSC 52: "Pc;Pd" -- Pd, in base 64, put in the clipboard, whichever Pc
 * names. Pd "?" asks what is in it: not answered. Decoded in place, over
 * the letters it is decoded from, and handed to on_clip.
 */
LOCAL void osc_clip( LTVT *v, CONST UB *s, INT n )
{
	INT	i = 0, k = 0, bits = 0, d;
	UW	acc = 0;
	UB	*out;

	while ( i < n && s[i] != ';' ) i++;
	if ( i >= n || v->on_clip == NULL ) return;
	i++;
	if ( i >= n || s[i] == '?' ) return;
	out = (UB *)s + i;			/* the string is the screen's own: written over as it is read */
	for ( ; i < n; i++ ) {
		if ( s[i] == '=' ) break;
		d = b64(s[i]);
		if ( d < 0 ) return;		/* not base 64: nothing taken */
		acc = ( acc << 6 ) | (UW)d;
		bits += 6;
		if ( bits >= 8 ) {
			bits -= 8;
			out[k++] = (UB)( acc >> bits );
		}
	}
	if ( k > 0 ) v->on_clip(v->clip_arg, out, k);
}

/* An OSC string ended: st TRUE when it ended with ST rather than BEL */
LOCAL void osc_end( LTVT *v, BOOL st )
{
	INT	at = 0, k, i, n = v->nosc;
	CONST UB *s = v->osc;
	CONST char *end = st ? "\033\\" : "\007";

	if ( v->osc_long ) {
		if ( n >= 2 && s[0] == '8' && s[1] == ';' ) v->link = 0;	/* an address too long: none */
		return;
	}
	k = osc_num(s, n, &at);
	if ( at >= n || s[at] != ';' ) return;
	at++;
	switch ( k ) {
	case 0:
	case 2:
		for ( i = 0; at + i < n && i < VT_TITLE_MAX - 1; i++ ) v->title[i] = s[at + i];
		/* not cut in the middle of a letter */
		while ( i > 0 && at + i < n && ( s[at + i] & 0xC0 ) == 0x80 ) i--;
		v->title[i] = 0;
		v->titled = TRUE;
		break;
	case 10:
	case 11:
	case 12:
		if ( at < n && s[at] == '?' ) {
			reply(v, "\033]");
			reply_num(v, k);
			reply(v, ";");
			reply_rgb(v, ( k == 11 ) ? v->ground : v->ink);
			reply(v, end);
		}
		break;
	case 4:
		/* 4;n;? asks colour n of the table, as many as are asked */
		while ( at < n ) {
			INT	idx = osc_num(s, n, &at);

			if ( idx < 0 || at + 1 >= n || s[at] != ';' ) break;
			at++;
			if ( s[at] == '?' && idx < 256 ) {
				reply(v, "\033]4;");
				reply_num(v, idx);
				reply(v, ";");
				reply_rgb(v, index_rgb(idx));
				reply(v, end);
			}
			while ( at < n && s[at] != ';' ) at++;
			if ( at < n ) at++;
		}
		break;
	case 8:
		osc_link(v, s + at, n - at);
		break;
	case 52:
		osc_clip(v, s + at, n - at);
		break;
	default:
		break;			/* the rest: their text alone is shown */
	}
}

/* A DCS ended: the capabilities of the terminfo and the settings asked are answered as not known */
LOCAL void dcs_end( LTVT *v )
{
	if ( v->nosc >= 2 && v->osc[0] == '+' && v->osc[1] == 'q' ) {
		reply(v, "\033P0+r\033\\");
	} else if ( v->nosc >= 2 && v->osc[0] == '$' && v->osc[1] == 'q' ) {
		reply(v, "\033P0$r\033\\");
	}
}

/*
 * A byte of a string: past what there is room for, pages for twice as
 * much, what came put in, up to VT_STR_MAX; past that, or with no
 * memory, the string is passed over
 */
LOCAL void str_byte( LTVT *v, UB c )
{
	if ( v->osc_long ) return;
	if ( v->state == VTS_STR && v->nosc >= VT_OSC_MAX ) {
		v->osc_long = TRUE;		/* of a DCS only its head is read */
		return;
	}
	if ( v->nosc >= v->osccap ) {
		SZ	got = 0;
		UB	*np;

		if ( v->osccap >= VT_STR_MAX
		  || ( np = (UB *)vt_pages((SZ)v->osccap * 2, &got) ) == NULL ) {
			v->osc_long = TRUE;
			return;
		}
		memcpy(np, v->osc, (SZ)v->nosc);
		if ( v->room.str != NULL ) (void)ts_unm_mem(v->room.str, v->room.strsize);
		v->room.str = np;
		v->room.strsize = got;
		v->osc = np;
		v->osccap = (INT)got;
	}
	v->osc[v->nosc++] = c;
}

LOCAL void esc( LTVT *v, UB c )
{
	v->state = VTS_GROUND;
	switch ( c ) {
	  case '[':
		v->state = VTS_CSI;
		v->npar = 0;
		v->priv = FALSE;
		v->pfx = 0;
		v->imd = 0;
		return;
	  case ']':
		v->state = VTS_OSC;
		v->nosc = 0;
		v->osc_long = FALSE;
		v->imd = 0;
		return;
	  case 'P':
	  case 'X':
	  case '^':
	  case '_':
		v->state = VTS_STR;		/* DCS, SOS, PM, APC: up to ST */
		v->nosc = 0;
		v->osc_long = FALSE;
		v->imd = c;
		return;
	  case '(':	v->state = VTS_GSET0; return;
	  case ')':	v->state = VTS_GSET1; return;
	  case '*':
	  case '+':
	  case '-':
	  case '.':
	  case '/':
	  case '#':
	  case '%':
	  case ' ':
		v->state = VTS_SKIP;		/* G2, G3, DECALN, the coding: one more byte, passed over */
		return;
	  case '7':	save_cursor(v); break;
	  case '8':	restore_cursor(v); break;
	  case 'D':	line_feed(v); break;
	  case 'E':	v->cx = 0; line_feed(v); break;
	  case 'M':
		if ( v->cy == v->top ) scroll_down(v, v->top, v->bot, 1);
		else move_to(v, v->cy - 1, v->cx);
		break;
	  case 'H':	v->room.tabs[v->cx] = 1; break;
	  case '=':	v->appkeys = TRUE; break;
	  case '>':	v->appkeys = FALSE; break;
	  case 'c':
		vt_init(v, v->log, v->rows, v->cols, TRUE);
		break;
	  default:
		break;				/* ST alone, SS2, SS3 and the rest */
	}
}

/* A byte of a CSI sequence */
LOCAL void csi_byte( LTVT *v, UB c )
{
	if ( v->npar == 0 && ( ( c >= '0' && c <= '9' ) || c == ';' || c == ':' ) ) {
		v->npar = 1;
		v->par[0] = 0;
	}
	if ( c >= '0' && c <= '9' ) {
		/* the value stops growing past any row or column there can be, not to run over */
		INT	*p = &v->par[v->npar - 1];

		if ( PVAL(*p) < 10000 ) *p = ( *p & PCOLON ) | ( PVAL(*p) * 10 + ( c - '0' ) );
	} else if ( c == ';' || c == ':' ) {
		/* without room for another, what follows runs into the last */
		if ( v->npar < v->parcap || par_grow(v) ) {
			v->par[v->npar++] = ( c == ':' ) ? PCOLON : 0;
		}
	} else if ( c == '?' || c == '>' || c == '=' || c == '<' ) {
		v->priv = TRUE;
		if ( v->pfx == 0 ) v->pfx = c;
	} else if ( c >= 0x20 && c <= 0x2F ) {
		v->imd = c;
	} else if ( c >= 0x40 && c <= 0x7E ) {
		v->state = VTS_GROUND;
		csi(v, c);
	}
}

EXPORT void lt_vt_put( LTVT *v, CONST UB *s, INT n )
{
	INT	i;
	UB	c;

	if ( v->room.mem == NULL ) return;
	for ( i = 0; i < n; i++ ) {
		c = s[i];

		/* a letter of several bytes */
		if ( v->uneed > 0 ) {
			if ( ( c & 0xC0 ) == 0x80 ) {
				v->utf[v->un++] = c;
				v->ucp = ( v->ucp << 6 ) | ( c & 0x3F );
				if ( --v->uneed == 0 ) put_letter(v, v->utf, v->un, v->ucp);
				continue;
			}
			v->uneed = 0;		/* broken: what came is taken as itself */
		}
		switch ( v->state ) {
		case VTS_OSC:
			if ( c == 0x07 ) {
				v->state = VTS_GROUND;
				osc_end(v, FALSE);
			} else if ( c == 0x1B ) {
				v->state = VTS_OSC_ESC;
			} else if ( c == 0x18 || c == 0x1A ) {
				v->state = VTS_GROUND;
			} else {
				str_byte(v, c);
			}
			continue;
		case VTS_OSC_ESC:
			v->state = VTS_GROUND;
			osc_end(v, TRUE);
			if ( c != '\\' ) esc(v, c);	/* an ESC that begins something else ends it */
			continue;
		case VTS_STR:
			if ( c == 0x1B ) v->state = VTS_STR_ESC;
			else if ( c == 0x18 || c == 0x1A ) v->state = VTS_GROUND;
			else if ( v->imd == 'P' ) str_byte(v, c);
			continue;
		case VTS_STR_ESC:
			v->state = VTS_GROUND;
			if ( v->imd == 'P' ) dcs_end(v);
			if ( c != '\\' ) esc(v, c);
			continue;
		case VTS_SKIP:
			v->state = VTS_GROUND;
			continue;
		case VTS_GSET0:
		case VTS_GSET1:
			v->gset[( v->state == VTS_GSET0 ) ? 0 : 1] = ( c == '0' ) ? '0' : 'B';
			v->state = VTS_GROUND;
			continue;
		default:
			break;
		}
		if ( c < 0x20 || c == 0x7F ) {
			switch ( c ) {
			  case 0x07:	break;
			  case 0x08:
				if ( v->cx > 0 ) move_to(v, v->cy, v->cx - ( v->wrapnext ? 0 : 1 ));
				v->wrapnext = FALSE;
				break;
			  case 0x09:	tab_forward(v, 1); break;
			  case 0x0A:
			  case 0x0B:
			  case 0x0C: {
				/* after a row filled to its last column, the next row is the same line broken */
				BOOL	full = (BOOL)( v->wrapnext || v->fullrow );

				line_feed(v);
				v->wrapnext = FALSE;
				v->fullrow = FALSE;
				v->cont = (BOOL)( full && v->cx == 0 );
				break;
			  }
			  case 0x0D:
				dirty(v, v->cy);
				if ( v->wrapnext ) v->fullrow = TRUE;
				v->cx = 0;
				v->wrapnext = FALSE;
				break;
			  case 0x0E:	v->gl = 1; break;
			  case 0x0F:	v->gl = 0; break;
			  case 0x1B:	v->state = VTS_ESC; break;
			  case 0x18:
			  case 0x1A:	v->state = VTS_GROUND; break;
			  default:	break;
			}
			continue;
		}
		if ( v->state == VTS_ESC ) {
			esc(v, c);
			continue;
		}
		if ( v->state == VTS_CSI ) {
			if ( c < 0x80 ) {
				csi_byte(v, c);
				continue;
			}
			v->state = VTS_GROUND;		/* not a sequence: taken as a letter below */
		}
		if ( c < 0x80 ) {
			put_letter(v, &c, 1, c);
		} else if ( ( c & 0xE0 ) == 0xC0 ) {
			v->utf[0] = c; v->un = 1; v->uneed = 1; v->ucp = c & 0x1F;
		} else if ( ( c & 0xF0 ) == 0xE0 ) {
			v->utf[0] = c; v->un = 1; v->uneed = 2; v->ucp = c & 0x0F;
		} else if ( ( c & 0xF8 ) == 0xF0 ) {
			v->utf[0] = c; v->un = 1; v->uneed = 3; v->ucp = c & 0x07;
		}
	}
}

/* ---------------------------------------------------------------- the keys */

EXPORT INT lt_vt_key_mod( LTVT *v, INT key, UINT mods, UB *out )
{
	/* the final byte of each key, or the number before ~ */
	static CONST char fin[] = { 0, 'A', 'B', 'C', 'D', 'H', 'F' };
	static CONST UB tilde[] = { 2, 3, 5, 6 };			/* INS DEL PGUP PGDN */
	static CONST UB fnum[] = { 15, 17, 18, 19, 20, 21, 23, 24 };	/* F5..F12 */
	INT	n = 0, m = 1 + (INT)( mods & ( VTM_SHIFT | VTM_ALT | VTM_CTRL ) ), num = 0, k, i;
	char	f = 0;
	UB	d[16];

	if ( key >= VTK_UP && key <= VTK_END ) {
		f = fin[key];
		if ( m == 1 ) {
			out[n++] = 0x1B;
			out[n++] = v->appkeys ? 'O' : '[';
			out[n++] = (UB)f;
			return n;
		}
	} else if ( key >= VTK_INS && key <= VTK_PGDN ) {
		num = tilde[key - VTK_INS];
	} else if ( key == VTK_BTAB ) {
		out[n++] = 0x1B;
		out[n++] = '[';
		out[n++] = 'Z';
		return n;
	} else if ( key >= VTK_F1 && key < VTK_F1 + 4 ) {
		f = (char)( 'P' + ( key - VTK_F1 ) );
		if ( m == 1 ) {
			out[n++] = 0x1B;
			out[n++] = 'O';
			out[n++] = (UB)f;
			return n;
		}
	} else if ( key >= VTK_F1 + 4 && key <= VTK_F12 ) {
		num = fnum[key - VTK_F1 - 4];
	} else {
		return 0;
	}
	out[n++] = 0x1B;
	out[n++] = '[';
	if ( num > 0 ) {
		k = lt_num(d, num);
		for ( i = 0; i < k; i++ ) out[n++] = d[i];
		if ( m > 1 ) {
			out[n++] = ';';
			out[n++] = (UB)( '0' + m );
		}
		out[n++] = '~';
	} else {
		out[n++] = '1';
		out[n++] = ';';
		out[n++] = (UB)( '0' + m );
		out[n++] = (UB)f;
	}
	return n;
}

EXPORT INT lt_vt_key( LTVT *v, INT key, UB *out )
{
	return lt_vt_key_mod(v, key, 0, out);
}

LOCAL INT put_num( UB *out, INT n, INT v )
{
	UB	d[16];
	INT	k = lt_num(d, v), i;

	for ( i = 0; i < k; i++ ) out[n++] = d[i];
	return n;
}

EXPORT INT lt_vt_mouse( LTVT *v, INT what, INT button, UINT mods, INT col, INT row, BOOL held, UB *out )
{
	INT	b, n = 0;

	if ( v->mouse == VT_MOUSE_OFF ) return 0;
	if ( what == VTP_MOVE ) {
		if ( v->mouse == VT_MOUSE_PRESS ) return 0;
		if ( v->mouse == VT_MOUSE_DRAG && !held ) return 0;
	}
	if ( col >= v->cols ) col = v->cols - 1;
	if ( row >= v->rows ) row = v->rows - 1;
	if ( col < 0 ) col = 0;
	if ( row < 0 ) row = 0;
	switch ( what ) {
	case VTP_WHEEL_UP:	b = 64; break;
	case VTP_WHEEL_DOWN:	b = 65; break;
	case VTP_MOVE:		b = 32 + ( held ? ( button & 3 ) : 3 ); break;
	case VTP_RELEASE:	b = v->mouse_sgr ? ( button & 3 ) : 3; break;
	default:		b = button & 3; break;
	}
	if ( mods & VTM_SHIFT ) b += 4;
	if ( mods & VTM_ALT ) b += 8;
	if ( mods & VTM_CTRL ) b += 16;
	out[n++] = 0x1B;
	out[n++] = '[';
	if ( v->mouse_sgr ) {
		out[n++] = '<';
		n = put_num(out, n, b);
		out[n++] = ';';
		n = put_num(out, n, col + 1);
		out[n++] = ';';
		n = put_num(out, n, row + 1);
		out[n++] = ( what == VTP_RELEASE ) ? 'm' : 'M';
		return n;
	}
	/* the old form: one byte each, so nothing past column and row 223 */
	if ( col > 222 ) col = 222;
	if ( row > 222 ) row = 222;
	out[n++] = 'M';
	out[n++] = (UB)( 32 + b );
	out[n++] = (UB)( 33 + col );
	out[n++] = (UB)( 33 + row );
	return n;
}

LOCAL INT cell_w( LTVT *v );

/* The cell of the screen under x, y of the work area, the view at its foot */
LOCAL void screen_cell( LTVT *v, INT x, INT y, INT *p_row, INT *p_col )
{
	*p_row = ( y < LT_PAD ) ? 0 : ( y - LT_PAD ) / LT_LH;
	*p_col = ( x < LT_PAD ) ? 0 : ( x - LT_PAD ) / cell_w(v);
}

EXPORT INT lt_vt_report( LTVT *v, INT what, INT button, UINT mods, INT x, INT y, BOOL held, UB *out )
{
	INT	r, c;

	if ( v->mouse == VT_MOUSE_OFF || ( mods & VTM_SHIFT ) != 0 || v->back != 0 || v->rows <= 0 ) return -1;
	screen_cell(v, x, y, &r, &c);
	return lt_vt_mouse(v, what, button, mods, c, r, held, out);
}

EXPORT INT lt_vt_wheel( LTVT *v, INT dz, UINT mods, INT x, INT y, UB *out, INT max )
{
	UB	b[40];
	INT	notches = ( dz < 0 ) ? -dz : dz, i, k, j, n = 0, r, c;

	if ( dz == 0 || v->rows <= 0 ) return 0;
	if ( notches > 8 ) notches = 8;
	if ( v->mouse != VT_MOUSE_OFF && ( mods & VTM_SHIFT ) == 0 && v->back == 0 ) {
		/* the program asked for the mouse: buttons 64 and 65, a press for each notch */
		screen_cell(v, x, y, &r, &c);
		for ( i = 0; i < notches; i++ ) {
			k = lt_vt_mouse(v, ( dz > 0 ) ? VTP_WHEEL_UP : VTP_WHEEL_DOWN, 0, mods, c, r, FALSE, b);
			if ( n + k > max ) break;
			for ( j = 0; j < k; j++ ) out[n++] = b[j];
		}
		return n;
	}
	if ( v->alt && ( mods & VTM_SHIFT ) == 0 ) {
		/* a program of the whole screen with no history: the keys of the cursor, three a notch */
		for ( i = 0; i < notches * 3; i++ ) {
			k = lt_vt_key(v, ( dz > 0 ) ? VTK_UP : VTK_DOWN, b);
			if ( n + k > max ) break;
			for ( j = 0; j < k; j++ ) out[n++] = b[j];
		}
		return n;
	}
	lt_vt_wind(v, dz * LT_WHEEL);
	return 0;
}

EXPORT INT lt_vt_focus( LTVT *v, BOOL in, UB *out )
{
	if ( !v->focus ) return 0;
	out[0] = 0x1B;
	out[1] = '[';
	out[2] = in ? 'I' : 'O';
	return 3;
}

EXPORT INT lt_vt_paste( LTVT *v, BOOL start, UB *out )
{
	CONST char *s = start ? "\033[200~" : "\033[201~";
	INT	n;

	if ( !v->paste ) return 0;
	for ( n = 0; s[n] != 0; n++ ) out[n] = (UB)s[n];
	return n;
}

EXPORT INT lt_vt_paste_clean( UB *s, INT n )
{
	INT	i, k = 0;

	for ( i = 0; i < n; i++ ) {
		if ( s[i] != 0x1B ) s[k++] = s[i];
	}
	return k;
}

EXPORT INT lt_vt_holding( LTVT *v )
{
	UD	now = 0;
	D	ms;

	if ( !v->sync ) return 0;
	(void)ts_get_mono(&now);
	ms = (D)( ( now - v->sync_at ) / 1000000 );
	if ( ms >= SYNC_MAX_MS || ms < 0 ) return 0;
	return (INT)( SYNC_MAX_MS - ms );
}

/* ---------------------------------------------------------------- drawing */

/*
 * The size of a cell, measured once: a half-width letter's in the face
 * of the window's text (lt_face, monospace when there is one), and
 * whether ASCII's letters are each that wide
 */
LOCAL INT cell_w( LTVT *v )
{
	if ( v->cw <= 0 ) {
		v->cw = lt_letters(-1, 0, 0, (CONST UB *)"0", 0, 0);
		if ( v->cw < 4 || v->cw > LT_PX ) v->cw = LT_PX / 2 + 1;
	}
	if ( v->mono < 0 ) {
		v->mono = ( lt_letters(-1, 0, 0, (CONST UB *)"iiii", 0, 0) == 4 * v->cw
			 && lt_letters(-1, 0, 0, (CONST UB *)"WWWW", 0, 0) == 4 * v->cw
			 && lt_letters(-1, 0, 0, (CONST UB *)"0 0 ", 0, 0) == 4 * v->cw ) ? 1 : 0;
	}
	return v->cw;
}

/*
 * One letter (with the marks on it) in its cells, cells wide: a letter
 * wider than its cells -- one of the East Asian ambiguous width that the
 * face draws a full em wide, as the lines and the circles, in a cell of
 * one -- is drawn narrowed to them, so that it neither runs over the next
 * letter nor leaves a line of boxes broken; a narrower one stands in the
 * middle of them. Answers nothing: the cells say where the next one is.
 */
LOCAL void cell_letter( LTVT *v, LTWIN *w, INT x, INT y, CONST UB *s, UW ink, INT cells, BOOL bold )
{
	INT	room = cells * cell_w(v), gw, xpx = 0;

	/* a wide letter in a face of one width is two cells wide: not measured */
	gw = ( cells == 2 && v->mono == 1 ) ? room : lt_letters(-1, 0, 0, s, 0, 0);
	if ( gw > room && lt_face() > 0 ) {
		xpx = ( LT_PX * room ) / gw;
		if ( xpx < 1 ) xpx = 1;
		gw = lt_letters(-1, 0, 0, s, 0, xpx);
	}
	if ( gw > 0 && gw < room ) x += ( room - gw ) / 2;
	(void)lt_letters(w->gid, x, y, s, ink, xpx);
	/* an emoji (a letter of four bytes) is drawn in its colours, not made bold */
	if ( bold && s[0] != 0xF0 ) (void)lt_letters(w->gid, x + 1, y, s, ink, xpx);
}

/* ---------------------------------------------------------------- shapes drawn, not lettered */

/*
 * The lines of boxes, the blocks, the patterns of Braille and the signs
 * of a player (⏴ to ⏺) are drawn as shapes filling their cell rather
 * than as letters. A face's line is as long as its em, not as tall as a
 * row (LT_LH is more than LT_PX), so the lines of a box drawn as letters
 * would not meet the row above and below; Braille's patterns, which
 * programs turn as a spinner, and the signs of a player are in no face
 * the system has.
 */

/* The arms of a line of a box, 2 bits each: 0 none, 1 light, 2 heavy, 3 double */
#define ARM_L(a)	( ( a ) & 3 )
#define ARM_R(a)	( ( ( a ) >> 2 ) & 3 )
#define ARM_U(a)	( ( ( a ) >> 4 ) & 3 )
#define ARM_D(a)	( ( ( a ) >> 6 ) & 3 )
#define ARMS(l, r, u, d)	(UB)( ( l ) | ( ( r ) << 2 ) | ( ( u ) << 4 ) | ( ( d ) << 6 ) )

/* U+2500 to U+257F; 0 for the dashed lines and the diagonals, drawn apart */
LOCAL CONST UB vt_arms[128] = {
	ARMS(1,1,0,0), ARMS(2,2,0,0), ARMS(0,0,1,1), ARMS(0,0,2,2),		/* 2500 */
	0, 0, 0, 0, 0, 0, 0, 0,							/* 2504 dashes */
	ARMS(0,1,0,1), ARMS(0,2,0,1), ARMS(0,1,0,2), ARMS(0,2,0,2),		/* 250C */
	ARMS(1,0,0,1), ARMS(2,0,0,1), ARMS(1,0,0,2), ARMS(2,0,0,2),		/* 2510 */
	ARMS(0,1,1,0), ARMS(0,2,1,0), ARMS(0,1,2,0), ARMS(0,2,2,0),		/* 2514 */
	ARMS(1,0,1,0), ARMS(2,0,1,0), ARMS(1,0,2,0), ARMS(2,0,2,0),		/* 2518 */
	ARMS(0,1,1,1), ARMS(0,2,1,1), ARMS(0,1,2,1), ARMS(0,1,1,2),		/* 251C */
	ARMS(0,1,2,2), ARMS(0,2,2,1), ARMS(0,2,1,2), ARMS(0,2,2,2),		/* 2520 */
	ARMS(1,0,1,1), ARMS(2,0,1,1), ARMS(1,0,2,1), ARMS(1,0,1,2),		/* 2524 */
	ARMS(1,0,2,2), ARMS(2,0,2,1), ARMS(2,0,1,2), ARMS(2,0,2,2),		/* 2528 */
	ARMS(1,1,0,1), ARMS(2,1,0,1), ARMS(1,2,0,1), ARMS(2,2,0,1),		/* 252C */
	ARMS(1,1,0,2), ARMS(2,1,0,2), ARMS(1,2,0,2), ARMS(2,2,0,2),		/* 2530 */
	ARMS(1,1,1,0), ARMS(2,1,1,0), ARMS(1,2,1,0), ARMS(2,2,1,0),		/* 2534 */
	ARMS(1,1,2,0), ARMS(2,1,2,0), ARMS(1,2,2,0), ARMS(2,2,2,0),		/* 2538 */
	ARMS(1,1,1,1), ARMS(2,1,1,1), ARMS(1,2,1,1), ARMS(2,2,1,1),		/* 253C */
	ARMS(1,1,2,1), ARMS(1,1,1,2), ARMS(1,1,2,2), ARMS(2,1,2,1),		/* 2540 */
	ARMS(1,2,2,1), ARMS(2,1,1,2), ARMS(1,2,1,2), ARMS(2,2,2,1),		/* 2544 */
	ARMS(2,2,1,2), ARMS(2,1,2,2), ARMS(1,2,2,2), ARMS(2,2,2,2),		/* 2548 */
	0, 0, 0, 0,								/* 254C dashes */
	ARMS(3,3,0,0), ARMS(0,0,3,3), ARMS(0,3,0,1), ARMS(0,1,0,3),		/* 2550 */
	ARMS(0,3,0,3), ARMS(3,0,0,1), ARMS(1,0,0,3), ARMS(3,0,0,3),		/* 2554 */
	ARMS(0,3,1,0), ARMS(0,1,3,0), ARMS(0,3,3,0), ARMS(3,0,1,0),		/* 2558 */
	ARMS(1,0,3,0), ARMS(3,0,3,0), ARMS(0,3,1,1), ARMS(0,1,3,3),		/* 255C */
	ARMS(0,3,3,3), ARMS(3,0,1,1), ARMS(1,0,3,3), ARMS(3,0,3,3),		/* 2560 */
	ARMS(3,3,0,1), ARMS(1,1,0,3), ARMS(3,3,0,3), ARMS(3,3,1,0),		/* 2564 */
	ARMS(1,1,3,0), ARMS(3,3,3,0), ARMS(3,3,1,1), ARMS(1,1,3,3),		/* 2568 */
	ARMS(3,3,3,3), ARMS(0,1,0,1), ARMS(1,0,0,1), ARMS(1,0,1,0),		/* 256C; 256D-256F round */
	ARMS(0,1,1,0), 0, 0, 0,							/* 2570 round; 2571-2573 diagonals */
	ARMS(1,0,0,0), ARMS(0,0,1,0), ARMS(0,1,0,0), ARMS(0,0,0,1),		/* 2574 */
	ARMS(2,0,0,0), ARMS(0,0,2,0), ARMS(0,2,0,0), ARMS(0,0,0,2),		/* 2578 */
	ARMS(1,2,0,0), ARMS(0,0,1,2), ARMS(2,1,0,0), ARMS(0,0,2,1),		/* 257C */
};

LOCAL void sh_rect( LTWIN *w, INT l, INT t, INT r, INT b, UW ink )
{
	T_DPRECT	q;

	if ( r <= l || b <= t ) return;
	q.left = l;
	q.top = t;
	q.right = r;
	q.bottom = b;
	(void)dp_fill_rect(w->gid, &q, ink);
}

/* A colour part of the way from the ground to the ink, in 256ths */
LOCAL UW sh_mix( UW ink, UW ground, INT k )
{
	UW	c = 0;
	INT	sh;

	for ( sh = 0; sh <= 16; sh += 8 ) {
		INT	a = (INT)( ( ink >> sh ) & 0xFF ), b = (INT)( ( ground >> sh ) & 0xFF );

		c |= (UW)( ( b + ( a - b ) * k / 256 ) & 0xFF ) << sh;
	}
	return c;
}

/*
 * One arm of a line of a box, from the middle (mx, my) to the edge of
 * the cell in the direction (dx, dy), of a weight: light one pixel,
 * heavy two, double two of one pixel a pixel apart. A round corner
 * (round) leaves the corner's pixel out, the two arms meeting across it.
 */
LOCAL void sh_arm( LTWIN *w, INT x, INT y, INT cw, INT mx, INT my, INT dx, INT dy, INT wt, BOOL round, UW ink )
{
	INT	k, n = ( wt == 3 ) ? 2 : 1, th = ( wt == 2 ) ? 2 : 1;

	for ( k = 0; k < n; k++ ) {
		INT	off = ( wt == 3 ) ? ( k == 0 ? -1 : 1 ) : ( ( wt == 2 ) ? 0 : 0 );
		INT	s = ( wt == 3 ) ? -1 : 0;	/* a double line goes past the middle to meet the other */
		INT	e = round ? 1 : 0;

		if ( dy == 0 ) {
			INT	yy = my + off;

			if ( dx < 0 ) sh_rect(w, x, yy, mx + th - s - e, yy + th, ink);
			else sh_rect(w, mx + s + e, yy, x + cw, yy + th, ink);
		} else {
			INT	xx = mx + off;

			if ( dy < 0 ) sh_rect(w, xx, y, xx + th, my + th - s - e, ink);
			else sh_rect(w, xx, my + s + e, xx + th, y + LT_LH, ink);
		}
	}
}

/* A dashed line of n dashes, along the row (across) or down the cell */
LOCAL void sh_dashes( LTWIN *w, INT x, INT y, INT cw, INT mx, INT my, INT n, INT th, BOOL across, UW ink )
{
	INT	k, len = across ? cw : LT_LH;

	for ( k = 0; k < n; k++ ) {
		INT	a = k * len / n, b = ( k + 1 ) * len / n - 1;

		if ( b <= a ) b = a + 1;
		if ( across ) sh_rect(w, x + a, my, x + b, my + th, ink);
		else sh_rect(w, mx, y + a, mx + th, y + b, ink);
	}
}

/* The first code point of a cell's bytes; 0 when they are not one */
LOCAL UW cell_cp( CONST VTCELL *c )
{
	UB	b = ( c->n > 0 ) ? c->ch[0] : 0;

	if ( b < 0x80 ) return b;
	if ( ( b & 0xE0 ) == 0xC0 && c->n >= 2 ) return ( (UW)( b & 0x1F ) << 6 ) | ( c->ch[1] & 0x3F );
	if ( ( b & 0xF0 ) == 0xE0 && c->n >= 3 ) {
		return ( (UW)( b & 0x0F ) << 12 ) | ( (UW)( c->ch[1] & 0x3F ) << 6 ) | ( c->ch[2] & 0x3F );
	}
	return 0;
}

/*
 * A code point drawn as a shape in its cell at (x, y), cw wide and a
 * row high, in ink over ground; FALSE when it is not one of those drawn
 * so, for the face to draw.
 */
LOCAL BOOL cell_shape( LTWIN *w, INT x, INT y, INT cw, UW cp, UW ink, UW ground )
{
	INT	mx = x + ( cw - 1 ) / 2, my = y + ( LT_LH - 1 ) / 2, k;

	if ( cp >= 0x2500 && cp <= 0x257F ) {
		UB	a = vt_arms[cp - 0x2500];
		BOOL	round = (BOOL)( cp >= 0x256D && cp <= 0x2570 );

		if ( a != 0 ) {
			if ( ARM_L(a) ) sh_arm(w, x, y, cw, mx, my, -1, 0, ARM_L(a), round, ink);
			if ( ARM_R(a) ) sh_arm(w, x, y, cw, mx, my, 1, 0, ARM_R(a), round, ink);
			if ( ARM_U(a) ) sh_arm(w, x, y, cw, mx, my, 0, -1, ARM_U(a), round, ink);
			if ( ARM_D(a) ) sh_arm(w, x, y, cw, mx, my, 0, 1, ARM_D(a), round, ink);
			return TRUE;
		}
		switch ( cp ) {
		case 0x2504: case 0x2505: case 0x2508: case 0x2509: case 0x254C: case 0x254D:
			sh_dashes(w, x, y, cw, mx, my, ( cp >= 0x254C ) ? 2 : ( cp >= 0x2508 ) ? 4 : 3,
				  ( cp & 1 ) ? 2 : 1, TRUE, ink);
			return TRUE;
		case 0x2506: case 0x2507: case 0x250A: case 0x250B: case 0x254E: case 0x254F:
			sh_dashes(w, x, y, cw, mx, my, ( cp >= 0x254C ) ? 2 : ( cp >= 0x2508 ) ? 4 : 3,
				  ( cp & 1 ) ? 2 : 1, FALSE, ink);
			return TRUE;
		default:
			/* 2571 ╱, 2572 ╲, 2573 ╳: a pixel a row, corner to corner */
			for ( k = 0; k < LT_LH; k++ ) {
				INT	px = k * cw / LT_LH;

				if ( cp != 0x2572 ) sh_rect(w, x + cw - 1 - px, y + k, x + cw - px, y + k + 1, ink);
				if ( cp != 0x2571 ) sh_rect(w, x + px, y + k, x + px + 1, y + k + 1, ink);
			}
			return TRUE;
		}
	}
	if ( cp >= 0x2580 && cp <= 0x259F ) {
		INT	hx = x + cw / 2, hy = y + LT_LH / 2;
		static CONST UB quad[10] = { 4, 8, 1, 1 | 4 | 8, 1 | 8, 1 | 2 | 4, 1 | 2 | 8, 2, 2 | 4, 2 | 4 | 8 };

		if ( cp == 0x2580 ) sh_rect(w, x, y, x + cw, hy, ink);
		else if ( cp <= 0x2588 ) sh_rect(w, x, y + LT_LH - (INT)( cp - 0x2580 ) * LT_LH / 8, x + cw, y + LT_LH, ink);
		else if ( cp <= 0x258F ) sh_rect(w, x, y, x + (INT)( 0x2590 - cp ) * cw / 8, y + LT_LH, ink);
		else if ( cp == 0x2590 ) sh_rect(w, hx, y, x + cw, y + LT_LH, ink);
		else if ( cp <= 0x2593 ) sh_rect(w, x, y, x + cw, y + LT_LH, sh_mix(ink, ground, 64 * (INT)( cp - 0x2590 )));
		else if ( cp == 0x2594 ) sh_rect(w, x, y, x + cw, y + LT_LH / 8, ink);
		else if ( cp == 0x2595 ) sh_rect(w, x + cw - cw / 8 - 1, y, x + cw, y + LT_LH, ink);
		else {
			UB	q = quad[cp - 0x2596];

			if ( q & 1 ) sh_rect(w, x, y, hx, hy, ink);
			if ( q & 2 ) sh_rect(w, hx, y, x + cw, hy, ink);
			if ( q & 4 ) sh_rect(w, x, hy, hx, y + LT_LH, ink);
			if ( q & 8 ) sh_rect(w, hx, hy, x + cw, y + LT_LH, ink);
		}
		return TRUE;
	}
	if ( cp >= 0x2800 && cp <= 0x28FF ) {
		/* dots 1-3 and 7 down the left, 4-6 and 8 down the right */
		static CONST UB col[8] = { 0, 0, 0, 1, 1, 1, 0, 1 }, row[8] = { 0, 1, 2, 0, 1, 2, 3, 3 };
		INT	d = ( cw >= 6 ) ? 2 : 1, gx = ( cw - 2 * d ) / 3, gy = ( LT_LH - 4 * d ) / 5;

		for ( k = 0; k < 8; k++ ) {
			if ( ( cp - 0x2800 ) & ( 1U << k ) ) {
				INT	px = x + gx + col[k] * ( gx + d ), py = y + gy + row[k] * ( gy + d );

				sh_rect(w, px, py, px + d, py + d, ink);
			}
		}
		return TRUE;
	}
	if ( cp >= 0x23F4 && cp <= 0x23FA ) {
		/* the signs of a player in a square as wide as the cell, on the middle of the row */
		INT	sz = ( cw < LT_PX ) ? cw - 1 : LT_PX - 1, l = x + ( cw - sz ) / 2, t = my - sz / 2;

		for ( k = 0; k < sz; k++ ) {
			INT	h = ( k < ( sz + 1 ) / 2 ) ? k : sz - 1 - k;	/* half the width at k, of a triangle */

			switch ( cp ) {
			case 0x23F4: sh_rect(w, l + sz - 1 - 2 * h, t + k, l + sz, t + k + 1, ink);	break;	/* ⏴ */
			case 0x23F5: sh_rect(w, l, t + k, l + 2 * h + 1, t + k + 1, ink);		break;	/* ⏵ */
			case 0x23F6: sh_rect(w, l + sz / 2 - k / 2, t + k, l + sz / 2 + k / 2 + 1, t + k + 1, ink); break;
			case 0x23F7: sh_rect(w, l + k / 2, t + k, l + sz - k / 2, t + k + 1, ink);	break;
			case 0x23F8:
				sh_rect(w, l, t + k, l + sz / 3, t + k + 1, ink);
				sh_rect(w, l + sz - sz / 3, t + k, l + sz, t + k + 1, ink);
				break;
			case 0x23F9: sh_rect(w, l, t + k, l + sz, t + k + 1, ink);			break;
			default: {
				/* ⏺: as wide at each row as a circle is there */
				INT	r2 = sz * sz, dy2 = 2 * k + 1 - sz, half = 0;

				while ( ( 2 * half + 2 ) * ( 2 * half + 2 ) + dy2 * dy2 <= r2 ) half++;
				sh_rect(w, l + sz / 2 - half, t + k, l + sz / 2 + half + ( sz & 1 ), t + k + 1, ink);
				break;
			}
			}
		}
		return TRUE;
	}
	return FALSE;
}

EXPORT void lt_vt_fit( LTVT *v, LTWIN *w, INT *p_rows, INT *p_cols )
{
	T_OBWPOS	wp;
	SZ		asz = 0;
	INT		ww = 600, wh = 360;

	if ( ob_rea_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK
	  && asz >= (SZ)sizeof(wp) ) {
		ww = wp.wright - wp.wleft;
		wh = wp.wbottom - wp.wtop;
		v->wide = ww;
		v->high = wh;
	}
	*p_cols = ( ww - 2 * LT_PAD ) / cell_w(v);
	*p_rows = ( wh - 2 * LT_PAD ) / LT_LH;
	/* as many as the window holds, or as many as there is memory for */
	vt_size(v, p_rows, p_cols);
}

/* The ink and the ground a cell is drawn in */
LOCAL void cell_colours( LTVT *v, CONST VTCELL *c, BOOL cur, UW *p_ink, UW *p_ground )
{
	UW	ink, ground, t;
	UW	fg = c->fg;

	if ( ( c->attr & A_BOLD ) && VC_KIND(fg) == VC_INDEX && ( fg & 0xFF ) < 8 ) fg += 8;
	ink = lt_vt_rgb(v, fg, TRUE);
	ground = lt_vt_rgb(v, c->bg, FALSE);
	if ( c->attr & A_DIM ) {
		/* halfway to the ground */
		ink = ( ( ( ( ink >> 16 ) & 0xFF ) + ( ( ground >> 16 ) & 0xFF ) ) / 2 << 16 )
		    | ( ( ( ( ink >> 8 ) & 0xFF ) + ( ( ground >> 8 ) & 0xFF ) ) / 2 << 8 )
		    | ( ( ( ink & 0xFF ) + ( ground & 0xFF ) ) / 2 );
	}
	if ( ( ( c->attr & A_REV ) != 0 ) != cur ) {
		t = ink;
		ink = ground;
		ground = t;
	}
	*p_ink = ink;
	*p_ground = ground;
}

/* The lines a cell's attributes draw over it: under, through, over */
LOCAL void cell_lines( LTWIN *w, CONST VTCELL *c, INT x, INT y, INT wd, UW ink )
{
	T_DPRECT	r;

	r.left = x;
	r.right = x + wd;
	if ( c->attr & A_UNDER ) {
		r.top = y + LT_LH - 2;
		r.bottom = y + LT_LH - 1;
		(void)dp_fill_rect(w->gid, &r, ink);
	}
	if ( c->attr & A_STRIKE ) {
		r.top = y + LT_LH / 2;
		r.bottom = r.top + 1;
		(void)dp_fill_rect(w->gid, &r, ink);
	}
	if ( c->attr & A_OVER ) {
		r.top = y;
		r.bottom = y + 1;
		(void)dp_fill_rect(w->gid, &r, ink);
	}
}

/* The cursor in a shape other than the block: a line under the cell or a bar at its left */
LOCAL void cursor_mark( LTVT *v, LTWIN *w, INT x, INT y, INT wd )
{
	T_DPRECT	r;

	if ( v->cursor_shape == 3 || v->cursor_shape == 4 ) {
		r.left = x;
		r.right = x + wd;
		r.top = y + LT_LH - 2;
		r.bottom = y + LT_LH;
	} else {
		r.left = x;
		r.right = x + 2;
		r.top = y;
		r.bottom = y + LT_LH;
	}
	(void)dp_fill_rect(w->gid, &r, v->ink);
}

/* A run of letters of the same look, gathered to be drawn at once */
typedef struct {
	UB	buf[LT_COLS + 8];
	INT	n, x, col;
	UW	ink;
	UB	attr;
} VTRUN;

LOCAL void run_flush( LTWIN *w, VTRUN *u, INT y )
{
	if ( u->n > 0 ) {
		u->buf[u->n] = 0;
		(void)lt_letters(w->gid, u->x, y + LT_PX, u->buf, u->ink, 0);
		if ( u->attr & A_BOLD ) (void)lt_letters(w->gid, u->x + 1, y + LT_PX, u->buf, u->ink, 0);
	}
	u->n = 0;
}

/* The selection's ends in the order of the screen: (r0, c0) up to (r1, c1), both taken */
LOCAL void sel_order( LTVT *v, INT *r0, INT *c0, INT *r1, INT *c1 )
{
	if ( v->sa_r < v->sb_r || ( v->sa_r == v->sb_r && v->sa_c <= v->sb_c ) ) {
		*r0 = v->sa_r;  *c0 = v->sa_c;  *r1 = v->sb_r;  *c1 = v->sb_c;
	} else {
		*r0 = v->sb_r;  *c0 = v->sb_c;  *r1 = v->sa_r;  *c1 = v->sa_c;
	}
}

/*
 * The part of the selection on a row, turned over as a text's selection
 * is shown: the ground of white drawn over it in XOR
 */
LOCAL void sel_mark( LTVT *v, LTWIN *w, INT row, CONST VTCELL *cells, INT y )
{
	T_DPRECT	r;
	INT		r0, c0, r1, c1, a, b, cw = cell_w(v);

	if ( !v->sel ) return;
	sel_order(v, &r0, &c0, &r1, &c1);
	if ( row < r0 || row > r1 ) return;
	a = ( row == r0 ) ? c0 : 0;
	b = ( row == r1 ) ? c1 : v->cols - 1;
	if ( a > 0 && cells[a].w == 0 ) a--;		/* a wide letter whole */
	if ( b + 1 < v->cols && cells[b].w == 2 ) b++;
	if ( b < a ) return;
	r.left = LT_PAD + a * cw;
	r.right = LT_PAD + ( b + 1 ) * cw;
	r.top = y;
	r.bottom = y + LT_LH;
	(void)dp_set_mode(w->gid, DP_MODE_XOR);
	(void)dp_fill_rect(w->gid, &r, 0x00FFFFFFU);
	(void)dp_set_mode(w->gid, DP_MODE_COPY);
}

/* The row `row` of the screen or the history (< 0), drawn at the row `at` of the window */
LOCAL void draw_row( LTVT *v, LTWIN *w, INT row, INT at, BOOL caret )
{
	static VTRUN	u;		/* kept off the stack: a program's is small */
	static UB	buf[48];
	T_DPRECT	r;
	VTCELL		*c, *cells = lt_vt_row(v, row, 0);
	INT		col, k, x, y = LT_PAD + at * LT_LH, cw = cell_w(v);
	UW		ink, ground;
	BOOL		cur, block;

	r.left = 0;
	r.right = LT_PAD + v->cols * cw + LT_PAD;
	r.top = y;
	r.bottom = y + LT_LH;
	(void)dp_fill_rect(w->gid, &r, v->ground);
	if ( cells == NULL ) return;
	u.n = 0;
	for ( col = 0; col < v->cols; col++ ) {
		c = &cells[col];
		if ( c->w == 0 ) continue;
		x = LT_PAD + col * cw;
		cur = (BOOL)( caret && v->show_cursor && row == v->cy && col == v->cx && v->back == 0 );
		block = (BOOL)( cur && v->cursor_shape <= 2 );
		cell_colours(v, c, block, &ink, &ground);
		if ( ground != v->ground ) {
			r.left = x;
			r.right = x + c->w * cw;
			r.top = y;
			r.bottom = y + LT_LH;
			(void)dp_fill_rect(w->gid, &r, ground);
		}
		if ( c->n > 0 && !( c->attr & A_INVIS ) && !( c->n == 1 && c->ch[0] == ' ' ) ) {
			if ( c->n == 1 && c->ch[0] > 0x20 && c->ch[0] < 0x7F && v->mono == 1 && !block ) {
				/* a letter of ASCII: drawn with the others of its look that touch it */
				if ( u.n > 0 && ( u.ink != ink || u.attr != c->attr || u.col + u.n != col
						  || u.n >= LT_COLS ) ) {
					run_flush(w, &u, y);
				}
				if ( u.n == 0 ) {
					u.x = x;
					u.col = col;
					u.ink = ink;
					u.attr = c->attr;
				}
				u.buf[u.n++] = c->ch[0];
			} else {
				run_flush(w, &u, y);
				if ( !cell_shape(w, x, y, c->w * cw, cell_cp(c), ink, ground) ) {
					for ( k = 0; k < c->n; k++ ) buf[k] = c->ch[k];
					buf[k] = 0;
					cell_letter(v, w, x, y + LT_PX, buf, ink, c->w, (BOOL)( c->attr & A_BOLD ));
				}
			}
		}
		cell_lines(w, c, x, y, c->w * cw, ink);
		if ( cur && !block ) cursor_mark(v, w, x, y, c->w * cw);
	}
	run_flush(w, &u, y);
	sel_mark(v, w, row, cells, y);
}

/*
 * The window's scroll bar told what there is: the history's rows and
 * the screen's, the view wound back from the foot. Written only when
 * it changed.
 */
LOCAL void tell_bar( LTVT *v, LTWIN *w )
{
	T_OBWBAR	b;
	SZ		asz = 0;
	INT		h = back_max(v);

	if ( v->bar_hi == h + v->rows && v->bar_clo == h - v->back && v->bar_rows == v->rows ) return;
	memset(&b, 0, sizeof(b));
	b.lo = 0;
	b.hi = h + v->rows;
	b.clo = h - v->back;
	b.chi = b.clo + v->rows;
	if ( ob_wri_rec(w->kw, OB_WR_BARS, 0, &b, sizeof(b), &asz) >= E_OK ) {
		v->bar_hi = b.hi;
		v->bar_clo = b.clo;
		v->bar_rows = v->rows;
	}
}

EXPORT void lt_vt_draw( LTVT *v, LTWIN *w, BOOL caret, BOOL all )
{
	T_DPRECT	r;
	INT		row, at, ww = 600, wh = 360;
	T_OBWPOS	wp;
	SZ		asz = 0;
	BOOL		hist;

	lt_vt_wind(v, 0);			/* within what there is */
	if ( all ) {
		if ( ob_rea_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK
		  && asz >= (SZ)sizeof(wp) ) {
			ww = wp.wright - wp.wleft;
			wh = wp.wbottom - wp.wtop;
		}
		r.left = 0;
		r.top = 0;
		r.right = ww;
		r.bottom = wh;
		(void)dp_fill_rect(w->gid, &r, v->ground);
		dirty_all(v);
	} else if ( lt_vt_holding(v) > 0 && v->back == v->drawn_back && !v->hdirty ) {
		return;			/* the program has not finished the picture: drawn when it has */
	}
	if ( v->back != v->drawn_back ) {
		dirty_all(v);		/* every row of the view shows another */
		v->hdirty = TRUE;
	}
	hist = (BOOL)( all || v->hdirty );
	/* the cursor's row, where it was and where it is */
	dirty(v, v->drawn_cy);
	dirty(v, v->cy);
	for ( at = 0; at < v->rows; at++ ) {
		row = at - v->back;
		if ( row < 0 ? !hist : !v->room.dirty[row] ) continue;
		draw_row(v, w, row, at, caret);
	}
	for ( row = 0; row < v->rows; row++ ) v->room.dirty[row] = FALSE;
	v->hdirty = FALSE;
	v->drawn_back = v->back;
	v->drawn_cy = v->cy;
	v->caret_x = LT_PAD + v->cx * cell_w(v);
	v->caret_y = LT_PAD + ( v->cy + v->back ) * LT_LH;
	tell_bar(v, w);
}

/* ---------------------------------------------------------------- the selection */

EXPORT BOOL lt_vt_cell( LTVT *v, INT x, INT y, INT *p_row, INT *p_col )
{
	INT	cw = cell_w(v), r, c;

	if ( v->rows <= 0 || v->cols <= 0 ) return FALSE;
	r = ( y - LT_PAD ) / LT_LH;
	c = ( x - LT_PAD ) / cw;
	if ( y < LT_PAD ) r = 0;
	if ( x < LT_PAD ) c = 0;
	if ( r >= v->rows ) r = v->rows - 1;
	if ( c >= v->cols ) c = v->cols - 1;
	*p_row = r - v->back;			/* the row of the view, in the history when it is wound back */
	*p_col = c;
	return TRUE;
}

/* The rows of the selection, before and after a change, to be drawn again */
LOCAL void sel_dirty( LTVT *v )
{
	INT	r0, c0, r1, c1, r;

	if ( !v->sel ) return;
	sel_order(v, &r0, &c0, &r1, &c1);
	if ( r0 < 0 ) v->hdirty = TRUE;
	for ( r = ( r0 < 0 ) ? 0 : r0; r <= r1; r++ ) dirty(v, r);
}

EXPORT void lt_vt_sel( LTVT *v, INT ar, INT ac, INT br, INT bc )
{
	sel_dirty(v);
	v->sa_r = ar;
	v->sa_c = ac;
	v->sb_r = br;
	v->sb_c = bc;
	v->sel = (BOOL)( v->rows > 0 && v->cols > 0 );
	sel_dirty(v);
}

EXPORT void lt_vt_sel_clear( LTVT *v )
{
	sel_dirty(v);
	v->sel = FALSE;
}

EXPORT INT lt_vt_sel_text( LTVT *v, UB *out, INT max )
{
	INT	r0, c0, r1, c1, r, c, a, b, k, n = 0, keep, top = -back_max(v);
	VTCELL	*x, *cells;

	if ( !v->sel || v->rows <= 0 ) return 0;
	sel_order(v, &r0, &c0, &r1, &c1);
	if ( r0 < top ) {
		r0 = top;
		c0 = 0;
	}
	if ( r1 >= v->rows ) r1 = v->rows - 1;
	if ( r1 < r0 ) return 0;
	if ( out == NULL ) return ( r1 - r0 + 1 ) * ( v->cols * (INT)sizeof(x->ch) + 1 );
	for ( r = r0; r <= r1; r++ ) {
		if ( ( cells = lt_vt_row(v, r, 0) ) == NULL ) continue;
		a = ( r == r0 ) ? c0 : 0;
		b = ( r == r1 ) ? c1 : v->cols - 1;
		keep = n;			/* where the spaces at the end began */
		for ( c = a; c <= b && c < v->cols; c++ ) {
			x = &cells[c];
			if ( x->w == 0 ) continue;
			if ( n + x->n + 1 > max ) return n;
			for ( k = 0; k < x->n; k++ ) out[n++] = x->ch[k];
			if ( !( x->n == 1 && x->ch[0] == ' ' ) ) keep = n;
		}
		if ( r < r1 && b == v->cols - 1 && row_goes_on(v, r) ) continue;	/* the line goes on, as it was written */
		n = keep;
		if ( r < r1 ) {
			if ( n + 1 > max ) return n;
			out[n++] = '\n';
		}
	}
	return n;
}

EXPORT INT lt_vt_line( LTVT *v, INT row, INT col, UB *out, INT max, INT *p_at )
{
	INT	r0 = row, r1 = row, r, c, n = 0, top = -back_max(v);
	VTCELL	*x, *cells;

	*p_at = 0;
	if ( v->rows <= 0 || row < top || row >= v->rows ) return 0;
	while ( r0 > top && ( cells = lt_vt_row(v, r0, 0) ) != NULL && ( cells[0].pad & VP_CONT ) != 0 ) r0--;
	while ( r1 < v->rows - 1 && row_goes_on(v, r1) ) r1++;
	/* as many rows of it round the cell as there is room for */
	while ( ( r1 - r0 + 1 ) * v->cols > max && r0 < row ) r0++;
	while ( ( r1 - r0 + 1 ) * v->cols > max && r1 > row ) r1--;
	for ( r = r0; r <= r1; r++ ) {
		if ( ( cells = lt_vt_row(v, r, 0) ) == NULL ) continue;
		for ( c = 0; c < v->cols && n < max; c++ ) {
			x = &cells[c];
			if ( r == row && c == col ) *p_at = n;
			out[n++] = ( x->n == 1 && x->ch[0] > 0x20 && x->ch[0] < 0x7F ) ? x->ch[0] : ' ';
		}
	}
	return n;
}

EXPORT INT lt_vt_cell_link( LTVT *v, INT row, INT col, UB *out, INT max )
{
	INT	k, n;
	CONST UB *d;

	if ( v->rows <= 0 || row < 0 || row >= v->rows || col < 0 || col >= v->cols || v->room.links == NULL ) return 0;
	k = cell(v, row, col)->pad & VP_LINK;
	if ( k == 0 ) return 0;
	d = v->room.links + (SZ)( k - 1 ) * VT_LINK_MAX;
	for ( n = 0; d[n] != 0 && n < max - 1; n++ ) out[n] = d[n];
	out[n] = 0;
	return n;
}
