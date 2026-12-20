/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_edit.c
 *	コード編集: changing a file, taking back, the tray and saving
 *	(design 11.36)
 *
 *	A line points into the bytes as they were read until it is changed;
 *	then it has bytes of its own (cap > 0). Text is put in and taken out
 *	as bytes with their line ends in them (LF, CR LF, CR), so that a
 *	line end taken out and put back is the one it was; a line made by
 *	Enter or pasted ends as most lines of the file do.
 *
 *	Every change is kept as a step that can be taken back: what was put
 *	in, or what was taken out, and where. Letters typed one after
 *	another are one step until the caret is moved; a step made with the
 *	one before it (the selection a typed letter replaces) is taken back
 *	with it. The steps take at most CE_UNDO_MAX bytes, the oldest going
 *	first. The file is changed when the steps done are not those done
 *	when it was read or saved.
 *
 *	Saving writes the lines with their ends, after the byte order mark
 *	when the file had one, as record 1 whole in one change (ob_rpl_rec),
 *	and has record 0 and "tessronos.file" made again from it
 *	(ts_xf_refresh). A file of xmlTAD, its bytes in record 0, is
 *	written there and nothing is made again.
 */

#include "ce.h"
#include <ts/tray.h>
#include <ts/ob.h>
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define CE_UNDO_MAX	( 64 * 1024 * 1024 )	/* bytes the steps kept may take */
#define PASTE_MAX	( 64 * 1024 * 1024 )
#define TRAY_NAME	30			/* bytes of the first line naming the tray's set */

#define ST_INS		1		/* text put in from (y, x) to (ey, ex) */
#define ST_DEL		2		/* text taken out from (y, x); it ran to (ey, ex) */
#define ST_EOL		3		/* every line's end made x; s the ends they had, one byte a line */

struct CEUNDO {
	UB	kind;
	BOOL	join;			/* taken back with the step before it */
	INT	y, x, ey, ex;
	UB	*s;
	INT	n;
};

/* ---------------------------------------------------------------- the lines */

LOCAL CONST char *eol_bytes( UB eol, INT *p_n )
{
	switch ( eol ) {
	case CE_EOL_LF:		*p_n = 1; return "\n";
	case CE_EOL_CRLF:	*p_n = 2; return "\r\n";
	case CE_EOL_CR:		*p_n = 1; return "\r";
	default:		*p_n = 0; return "";
	}
}

/* Line l made a + b, in bytes of its own (a and b may be in its old bytes) */
LOCAL void set_line( CELINE *l, CONST UB *a, INT na, CONST UB *b, INT nb )
{
	INT	need = na + nb, cap = 16;
	UB	*s;

	while ( cap < need + 1 ) cap *= 2;
	s = (UB *)malloc((size_t)cap);
	if ( s == NULL ) abort();
	if ( na > 0 ) memcpy(s, a, (size_t)na);
	if ( nb > 0 ) memcpy(s + na, b, (size_t)nb);
	if ( l->cap > 0 ) free(l->s);
	l->s = s;
	l->len = need;
	l->cap = cap;
}

/* Room for k more lines after line y, the ones after it moved down */
LOCAL void open_lines( CEFILE *f, INT y, INT k )
{
	if ( f->n + k > f->lroom ) {
		INT	room = ( f->lroom > 0 ) ? f->lroom : 16;
		CELINE	*p;

		while ( room < f->n + k ) room *= 2;
		p = (CELINE *)realloc(f->line, sizeof(CELINE) * (size_t)room);
		if ( p == NULL ) abort();
		f->line = p;
		f->lroom = room;
	}
	memmove(&f->line[y + 1 + k], &f->line[y + 1], sizeof(CELINE) * (size_t)( f->n - y - 1 ));
	memset(&f->line[y + 1], 0, sizeof(CELINE) * (size_t)k);
	f->n += k;
}

/* The end of the line end that starts at s[i], or i when none does; its kind in *p_eol */
LOCAL INT eol_at( CONST UB *s, INT n, INT i, UB *p_eol )
{
	if ( s[i] == '\n' ) {
		*p_eol = CE_EOL_LF;
		return i + 1;
	}
	if ( s[i] == '\r' ) {
		if ( i + 1 < n && s[i + 1] == '\n' ) {
			*p_eol = CE_EOL_CRLF;
			return i + 2;
		}
		*p_eol = CE_EOL_CR;
		return i + 1;
	}
	return i;
}

/* s (n bytes, line ends in it) put in at (y, x); where it ends in *p_ey, *p_ex */
LOCAL void ins_raw( CEFILE *f, INT y, INT x, CONST UB *s, INT n, INT *p_ey, INT *p_ex )
{
	CELINE	*l = &f->line[y];
	UB	*right, oeol = l->eol, eol;
	INT	nright = l->len - x, k = 0, i, j, start, row;

	for ( i = 0; i < n; ) {
		j = eol_at(s, n, i, &eol);
		if ( j > i ) {
			k++;
			i = j;
		} else {
			i++;
		}
	}
	if ( k == 0 ) {
		/* what was put in, then the bytes that were after x */
		UB	*mid = (UB *)malloc((size_t)( n + nright + 1 ));

		if ( mid == NULL ) abort();
		memcpy(mid, s, (size_t)n);
		if ( nright > 0 ) memcpy(mid + n, l->s + x, (size_t)nright);
		set_line(l, l->s, x, mid, n + nright);
		free(mid);
		*p_ey = y;
		*p_ex = x + n;
		ce_text_touched(f, y, y);
		return;
	}
	/* the part of line y after x kept aside: it ends the last line put in */
	right = (UB *)malloc((size_t)nright + 1);
	if ( right == NULL ) abort();
	if ( nright > 0 ) memcpy(right, l->s + x, (size_t)nright);
	open_lines(f, y, k);
	row = y;
	start = 0;
	for ( i = 0; i < n; ) {
		j = eol_at(s, n, i, &eol);
		if ( j == i ) {
			i++;
			continue;
		}
		if ( row == y ) {
			set_line(&f->line[row], f->line[row].s, x, s + start, i - start);
		} else {
			set_line(&f->line[row], s + start, i - start, NULL, 0);
		}
		f->line[row].eol = eol;
		row++;
		i = j;
		start = j;
	}
	set_line(&f->line[row], s + start, n - start, right, nright);
	f->line[row].eol = oeol;
	*p_ey = row;
	*p_ex = n - start;
	free(right);
	ce_text_touched(f, y, row);
}

/* The bytes from (y0, x0) to (y1, x1) taken out; the lines between joined */
LOCAL void del_raw( CEFILE *f, INT y0, INT x0, INT y1, INT x1 )
{
	CELINE	*a = &f->line[y0], *b = &f->line[y1];
	INT	i;

	if ( y0 == y1 ) {
		set_line(a, a->s, x0, a->s + x1, a->len - x1);
		ce_text_touched(f, y0, y0);
		return;
	}
	set_line(a, a->s, x0, b->s + x1, b->len - x1);
	a->eol = b->eol;
	for ( i = y0 + 1; i <= y1; i++ ) {
		if ( f->line[i].cap > 0 ) free(f->line[i].s);
	}
	memmove(&f->line[y0 + 1], &f->line[y1 + 1], sizeof(CELINE) * (size_t)( f->n - y1 - 1 ));
	f->n -= y1 - y0;
	ce_text_touched(f, y0, y0);
}

/* The bytes from (y0, x0) to (y1, x1), with the line ends between, in memory of their own (free it) */
LOCAL UB *text_of( CEFILE *f, INT y0, INT x0, INT y1, INT x1, INT *p_n )
{
	INT	i, n = 0, k, from, to;
	UB	*s, *p;
	CONST char *e;

	for ( i = y0; i <= y1; i++ ) {
		from = ( i == y0 ) ? x0 : 0;
		to = ( i == y1 ) ? x1 : f->line[i].len;
		n += to - from;
		if ( i < y1 ) {
			(void)eol_bytes(f->line[i].eol, &k);
			n += k;
		}
	}
	s = (UB *)malloc((size_t)n + 1);
	if ( s == NULL ) abort();
	p = s;
	for ( i = y0; i <= y1; i++ ) {
		from = ( i == y0 ) ? x0 : 0;
		to = ( i == y1 ) ? x1 : f->line[i].len;
		memcpy(p, f->line[i].s + from, (size_t)( to - from ));
		p += to - from;
		if ( i < y1 ) {
			e = eol_bytes(f->line[i].eol, &k);
			memcpy(p, e, (size_t)k);
			p += k;
		}
	}
	*p = 0;
	*p_n = n;
	return s;
}

/* ---------------------------------------------------------------- the steps */

LOCAL void step_free( CEUNDO *u )
{
	free(u->s);
	u->s = NULL;
}

/* The steps after the one done last are lost once another is made */
LOCAL void cut_redo( CEFILE *f )
{
	while ( f->nundo > f->uat ) {
		f->nundo--;
		f->ubytes -= f->undo[f->nundo].n;
		step_free(&f->undo[f->nundo]);
	}
	if ( f->usaved > f->uat ) f->usaved = -1;	/* the state saved is not reached again */
}

LOCAL CEUNDO *new_step( CEFILE *f, UB kind, BOOL join, INT y, INT x, INT ey, INT ex, UB *s, INT n )
{
	CEUNDO	*u;

	cut_redo(f);
	/* the oldest go first while the steps take more than they may */
	while ( f->nundo > 0 && f->ubytes + n > CE_UNDO_MAX ) {
		f->ubytes -= f->undo[0].n;
		step_free(&f->undo[0]);
		memmove(&f->undo[0], &f->undo[1], sizeof(CEUNDO) * (size_t)( f->nundo - 1 ));
		f->nundo--;
		f->uat--;
		f->usaved = ( f->usaved > 0 ) ? f->usaved - 1 : -1;
		if ( f->nundo > 0 ) f->undo[0].join = FALSE;
	}
	if ( f->nundo == f->uroom ) {
		INT	room = ( f->uroom > 0 ) ? f->uroom * 2 : 64;
		CEUNDO	*p = (CEUNDO *)realloc(f->undo, sizeof(CEUNDO) * (size_t)room);

		if ( p == NULL ) abort();
		f->undo = p;
		f->uroom = room;
	}
	u = &f->undo[f->nundo++];
	f->uat = f->nundo;
	u->kind = kind;
	u->join = join;
	u->y = y;
	u->x = x;
	u->ey = ey;
	u->ex = ex;
	u->s = s;
	u->n = n;
	f->ubytes += n;
	return u;
}

EXPORT BOOL ce_edit_dirty( CONST CEFILE *f )
{
	return (BOOL)( f->uat != f->usaved );
}

EXPORT void ce_edit_break( CEFILE *f )
{
	f->umerge = FALSE;
}

/* ---------------------------------------------------------------- the selection */

EXPORT BOOL ce_sel_range( CONST CEFILE *f, INT *y0, INT *x0, INT *y1, INT *x1 )
{
	if ( !f->sel || ( f->ay == f->cy && f->ax == f->cx ) ) return FALSE;
	if ( f->ay < f->cy || ( f->ay == f->cy && f->ax < f->cx ) ) {
		*y0 = f->ay; *x0 = f->ax; *y1 = f->cy; *x1 = f->cx;
	} else {
		*y0 = f->cy; *x0 = f->cx; *y1 = f->ay; *x1 = f->ax;
	}
	return TRUE;
}

/* The text from (y0, x0) to (y1, x1) taken out as a step; the caret where it began */
LOCAL void take_out( CEFILE *f, INT y0, INT x0, INT y1, INT x1, BOOL join )
{
	INT	n;
	UB	*s = text_of(f, y0, x0, y1, x1, &n);

	(void)new_step(f, ST_DEL, join, y0, x0, y1, x1, s, n);
	del_raw(f, y0, x0, y1, x1);
	f->cy = y0;
	f->cx = x0;
	f->sel = FALSE;
}

/* The selection taken out, when there is one: TRUE when it was */
LOCAL BOOL take_sel( CEFILE *f )
{
	INT	y0, x0, y1, x1;

	if ( !ce_sel_range(f, &y0, &x0, &y1, &x1) ) {
		f->sel = FALSE;
		return FALSE;
	}
	take_out(f, y0, x0, y1, x1, FALSE);
	return TRUE;
}

EXPORT void ce_edit_selall( CEFILE *f )
{
	f->ay = 0;
	f->ax = 0;
	f->cy = f->n - 1;
	f->cx = f->line[f->cy].len;
	f->sel = TRUE;
	f->umerge = FALSE;
}

/* ---------------------------------------------------------------- putting in and taking out */

/* s put in at the caret, over the selection; letters typed one after another make one step */
LOCAL void put_in( CEFILE *f, CONST UB *s, INT n, BOOL typed )
{
	BOOL	joined = take_sel(f);
	INT	ey, ex, i;
	CEUNDO	*u = ( f->uat > 0 && f->uat == f->nundo ) ? &f->undo[f->uat - 1] : NULL;
	BOOL	eol = FALSE;

	if ( n <= 0 ) return;
	for ( i = 0; i < n; i++ ) if ( s[i] == '\n' || s[i] == '\r' ) eol = TRUE;
	ins_raw(f, f->cy, f->cx, s, n, &ey, &ex);
	if ( typed && !joined && !eol && f->umerge && u != NULL && u->kind == ST_INS
	  && u->ey == f->cy && u->ex == f->cx && f->usaved != f->uat ) {
		UB	*t = (UB *)realloc(u->s, (size_t)( u->n + n + 1 ));

		if ( t == NULL ) abort();
		memcpy(t + u->n, s, (size_t)n);
		u->s = t;
		u->n += n;
		u->ey = ey;
		u->ex = ex;
		f->ubytes += n;
	} else {
		UB	*c = (UB *)malloc((size_t)n + 1);

		if ( c == NULL ) abort();
		memcpy(c, s, (size_t)n);
		(void)new_step(f, ST_INS, joined, f->cy, f->cx, ey, ex, c, n);
	}
	f->cy = ey;
	f->cx = ex;
	f->umerge = (BOOL)( typed && !eol );
}

EXPORT void ce_edit_type( CEFILE *f, CONST UB *s, INT n )
{
	put_in(f, s, n, TRUE);
}

/* Enter: a line end as most of the file's, and the blanks the line began with */
EXPORT void ce_edit_enter( CEFILE *f )
{
	CELINE	*l = &f->line[f->cy];
	UB	buf[2 + 256];
	INT	k, i;
	CONST char *e = eol_bytes(f->defeol, &k);

	memcpy(buf, e, (size_t)k);
	for ( i = 0; i < l->len && i < f->cx && i < 256 && ( l->s[i] == ' ' || l->s[i] == '\t' ); i++ ) {
		buf[k++] = l->s[i];
	}
	f->umerge = FALSE;
	put_in(f, buf, k, FALSE);
}

/* Back Space (forward FALSE) or Delete: the selection, or the letter before or after the caret */
EXPORT void ce_edit_erase( CEFILE *f, BOOL forward )
{
	CELINE	*l = &f->line[f->cy];

	f->umerge = FALSE;
	if ( take_sel(f) ) return;
	if ( forward ) {
		if ( f->cx < l->len ) {
			take_out(f, f->cy, f->cx, f->cy, ce_text_step(l, f->cx, TRUE), FALSE);
		} else if ( f->cy < f->n - 1 ) {
			take_out(f, f->cy, f->cx, f->cy + 1, 0, FALSE);
		}
	} else {
		if ( f->cx > 0 ) {
			take_out(f, f->cy, ce_text_step(l, f->cx, FALSE), f->cy, f->cx, FALSE);
		} else if ( f->cy > 0 ) {
			take_out(f, f->cy - 1, f->line[f->cy - 1].len, f->cy, 0, FALSE);
		}
	}
}

/* The end of every line that has one made eol; the end most lines have is the new lines' */
LOCAL void eols_set( CEFILE *f, UB eol )
{
	INT	i;

	for ( i = 0; i < f->n; i++ ) {
		if ( f->line[i].eol != CE_EOL_NONE ) f->line[i].eol = eol;
	}
	f->defeol = eol;
}

/* The ends the lines had put back (one byte a line), and the end most of them have */
LOCAL void eols_back( CEFILE *f, CONST UB *was, INT n )
{
	INT	i, c[4] = { 0, 0, 0, 0 };

	for ( i = 0; i < f->n && i < n; i++ ) {
		f->line[i].eol = was[i];
		c[was[i] & 3]++;
	}
	f->defeol = CE_EOL_LF;
	if ( c[CE_EOL_CRLF] > c[f->defeol] ) f->defeol = CE_EOL_CRLF;
	if ( c[CE_EOL_CR] > c[f->defeol] ) f->defeol = CE_EOL_CR;
}

EXPORT UB ce_edit_eol_all( CONST CEFILE *f )
{
	UB	e = CE_EOL_NONE;
	INT	i;

	for ( i = 0; i < f->n; i++ ) {
		if ( f->line[i].eol == CE_EOL_NONE ) continue;
		if ( e == CE_EOL_NONE ) {
			e = f->line[i].eol;
		} else if ( f->line[i].eol != e ) {
			return CE_EOL_NONE;
		}
	}
	return e;
}

EXPORT void ce_edit_eols( CEFILE *f, UB eol )
{
	UB	*was;
	INT	i;

	f->umerge = FALSE;
	if ( ce_edit_eol_all(f) == eol ) return;
	was = (UB *)malloc((size_t)f->n + 1);
	if ( was == NULL ) abort();
	for ( i = 0; i < f->n; i++ ) was[i] = f->line[i].eol;
	(void)new_step(f, ST_EOL, FALSE, f->cy, eol, 0, 0, was, f->n);
	eols_set(f, eol);
}

EXPORT void ce_edit_replace( CEFILE *f, INT y, INT x0, INT x1, CONST UB *s, INT n, BOOL join )
{
	INT	ey, ex;
	UB	*c;

	f->umerge = FALSE;
	f->sel = FALSE;
	if ( x1 > x0 ) {
		take_out(f, y, x0, y, x1, join);
		join = TRUE;
	}
	if ( n > 0 ) {
		c = (UB *)malloc((size_t)n + 1);
		if ( c == NULL ) abort();
		memcpy(c, s, (size_t)n);
		ins_raw(f, y, x0, s, n, &ey, &ex);
		(void)new_step(f, ST_INS, join, y, x0, ey, ex, c, n);
		f->cy = ey;
		f->cx = ex;
	} else {
		f->cy = y;
		f->cx = x0;
	}
}

/* 取消 (redo FALSE) and やり直し: one step, and those made with it */
EXPORT BOOL ce_edit_undo( CEFILE *f, BOOL redo )
{
	CEUNDO	*u;
	INT	ey, ex;
	BOOL	more;

	f->umerge = FALSE;
	f->sel = FALSE;
	if ( !redo ) {
		if ( f->uat == 0 ) return FALSE;
		do {
			u = &f->undo[--f->uat];
			if ( u->kind == ST_EOL ) {
				eols_back(f, u->s, u->n);
			} else if ( u->kind == ST_INS ) {
				del_raw(f, u->y, u->x, u->ey, u->ex);
			} else {
				ins_raw(f, u->y, u->x, u->s, u->n, &ey, &ex);
			}
			f->cy = u->y;
			f->cx = u->x;
		} while ( u->join && f->uat > 0 );
		return TRUE;
	}
	if ( f->uat >= f->nundo ) return FALSE;
	do {
		u = &f->undo[f->uat++];
		if ( u->kind == ST_EOL ) {
			eols_set(f, (UB)u->x);
			f->cy = u->y;
			f->cx = 0;
		} else if ( u->kind == ST_INS ) {
			ins_raw(f, u->y, u->x, u->s, u->n, &ey, &ex);
			f->cy = ey;
			f->cx = ex;
		} else {
			del_raw(f, u->y, u->x, u->ey, u->ex);
			f->cy = u->y;
			f->cx = u->x;
		}
		more = (BOOL)( f->uat < f->nundo && f->undo[f->uat].join );
	} while ( more );
	return TRUE;
}

/* ---------------------------------------------------------------- the tray */

/* The selection as an xmlTAD text of one paragraph: a line end <br/>, a tab <tab/> */
LOCAL UB *as_tad( CONST UB *s, INT n, INT *p_n )
{
	static CONST char head[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>";
	static CONST char tail[] = "</p></document></tad>";
	INT	room = (INT)sizeof(head) + (INT)sizeof(tail) + n * 6 + 16, o = 0, i;
	UB	*t = (UB *)malloc((size_t)room);
	UB	eol;

	if ( t == NULL ) abort();
	memcpy(t, head, sizeof(head) - 1);
	o = (INT)sizeof(head) - 1;
	for ( i = 0; i < n; ) {
		INT	j = eol_at(s, n, i, &eol);
		CONST char *r = NULL;

		if ( j > i ) {
			r = "<br/>";
			i = j;
		} else {
			switch ( s[i] ) {
			case '<':	r = "&lt;"; break;
			case '>':	r = "&gt;"; break;
			case '&':	r = "&amp;"; break;
			case '\t':	r = "<tab/>"; break;
			default:	break;
			}
			if ( r == NULL ) {
				t[o++] = s[i++];
				continue;
			}
			i++;
		}
		memcpy(t + o, r, strlen(r));
		o += (INT)strlen(r);
	}
	memcpy(t + o, tail, sizeof(tail) - 1);
	o += (INT)sizeof(tail) - 1;
	t[o] = 0;
	*p_n = o;
	return t;
}

/* 複写 (cut FALSE) and 移動 to the tray: the selection */
EXPORT ER ce_edit_copy( CEFILE *f, BOOL cut )
{
	T_TRREC	r;
	INT	y0, x0, y1, x1, n, tn, k;
	UB	*s, *t, name[TRAY_NAME + 4];
	ER	er;

	if ( !ce_sel_range(f, &y0, &x0, &y1, &x1) ) return E_NOEXS;
	s = text_of(f, y0, x0, y1, x1, &n);
	t = as_tad(s, n, &tn);
	/* the set named by its first letters, cut where a letter ends */
	for ( k = 0; k < n && k < TRAY_NAME && s[k] != '\n' && s[k] != '\r'; k++ ) ;
	while ( k > 0 && k < n && ( s[k] & 0xC0 ) == 0x80 ) k--;
	memcpy(name, s, (size_t)k);
	name[k] = 0;
	memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = t;
	r.size = (SZ)tn;
	er = tr_psh_dat(&r, 1, name);
	free(t);
	free(s);
	if ( er >= E_OK && cut ) {
		f->umerge = FALSE;
		(void)take_sel(f);
	}
	return ( er < E_OK ) ? er : E_OK;		/* the level it went to is no matter here */
}

/* The letters of an xmlTAD text: a paragraph's end and <br/> a line end, <tab/> a tab, entities read */
LOCAL INT text_from_tad( UB *s, INT n )
{
	INT	i = 0, o = 0, para = 0;
	UB	*d = (UB *)strstr((char *)s, "<document");

	if ( d != NULL ) i = (INT)( d - s );
	while ( i < n ) {
		if ( s[i] == '<' ) {
			INT	j = i + 1, k;

			while ( j < n && s[j] != '>' ) j++;
			k = j - i - 1;
			if ( ( k >= 2 && memcmp(s + i + 1, "br", 2) == 0 && ( k == 2 || s[i + 3] == '/' || s[i + 3] == ' ' ) ) ) {
				s[o++] = '\n';
			} else if ( k >= 3 && memcmp(s + i + 1, "tab", 3) == 0 && ( k == 3 || s[i + 4] == '/' || s[i + 4] == ' ' ) ) {
				s[o++] = '\t';
			} else if ( k >= 1 && s[i + 1] == 'p' && ( k == 1 || s[i + 2] == ' ' || s[i + 2] == '/' ) ) {
				if ( para++ > 0 ) s[o++] = '\n';	/* a paragraph after another starts a line */
			} else if ( k >= 9 && memcmp(s + i + 1, "/document", 9) == 0 ) {
				break;
			}
			i = j + 1;
			continue;
		}
		if ( s[i] == '\r' || s[i] == '\n' ) {
			i++;				/* the xmlTAD's own layout, no line of the text */
			continue;
		}
		if ( s[i] == '&' ) {
			static CONST char *ent[] = { "&lt;", "&gt;", "&amp;", "&quot;", "&apos;" };
			static CONST char ch[] = { '<', '>', '&', '"', '\'' };
			INT	k, l;

			for ( k = 0; k < 5; k++ ) {
				l = (INT)strlen(ent[k]);
				if ( i + l <= n && memcmp(s + i, ent[k], (size_t)l) == 0 ) break;
			}
			if ( k < 5 ) {
				s[o++] = (UB)ch[k];
				i += l;
				continue;
			}
			if ( i + 2 < n && s[i + 1] == '#' ) {
				/* a character by its number, as UTF-8 */
				UW	cp = 0;
				INT	j = i + 2, base = 10;

				if ( s[j] == 'x' || s[j] == 'X' ) {
					base = 16;
					j++;
				}
				for ( ; j < n && s[j] != ';'; j++ ) {
					INT	v = ( s[j] >= '0' && s[j] <= '9' ) ? s[j] - '0'
						  : ( base == 16 && ( s[j] | 0x20 ) >= 'a' && ( s[j] | 0x20 ) <= 'f' ) ? ( s[j] | 0x20 ) - 'a' + 10 : -1;

					if ( v < 0 ) break;
					cp = cp * (UW)base + (UW)v;
				}
				if ( j < n && s[j] == ';' && cp > 0 && cp <= 0x10FFFF && o + 4 <= j + 1 ) {
					if ( cp < 0x80 ) {
						s[o++] = (UB)cp;
					} else if ( cp < 0x800 ) {
						s[o++] = (UB)( 0xC0 | ( cp >> 6 ) );
						s[o++] = (UB)( 0x80 | ( cp & 0x3F ) );
					} else if ( cp < 0x10000 ) {
						s[o++] = (UB)( 0xE0 | ( cp >> 12 ) );
						s[o++] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
						s[o++] = (UB)( 0x80 | ( cp & 0x3F ) );
					} else {
						s[o++] = (UB)( 0xF0 | ( cp >> 18 ) );
						s[o++] = (UB)( 0x80 | ( ( cp >> 12 ) & 0x3F ) );
						s[o++] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
						s[o++] = (UB)( 0x80 | ( cp & 0x3F ) );
					}
					i = j + 1;
					continue;
				}
			}
		}
		s[o++] = s[i++];
	}
	return o;
}

/* 複写 (move FALSE) and 移動 from the tray: the first text of the set in hand, at the caret */
EXPORT ER ce_edit_paste( CEFILE *f, BOOL move )
{
	T_TRINF	inf;
	SZ	asz = 0;
	UB	*b, *t;
	INT	i, n, k, o, e;
	CONST char *eol = eol_bytes(f->defeol, &e);
	ER	er = E_NOEXS;

	for ( i = 0; tr_ref_rec(TR_HAND, i, &inf) >= E_OK; i++ ) {
		if ( inf.kind == TR_TAD && inf.size > 0 && inf.size <= PASTE_MAX ) break;
	}
	if ( tr_ref_rec(TR_HAND, i, &inf) < E_OK ) return E_NOEXS;
	b = (UB *)malloc((size_t)inf.size + 1);
	if ( b == NULL ) return E_NOMEM;
	if ( tr_rea_rec(TR_HAND, i, b, inf.size, &asz) >= E_OK ) {
		b[asz] = 0;
		n = text_from_tad(b, (INT)asz);
		/* a line end as most of the file's */
		for ( k = 0, o = 0; k < n; k++ ) if ( b[k] == '\n' ) o++;
		t = (UB *)malloc((size_t)( n + o * e + 1 ));
		if ( t == NULL ) abort();
		for ( k = 0, o = 0; k < n; k++ ) {
			if ( b[k] == '\n' ) {
				memcpy(t + o, eol, (size_t)e);
				o += e;
			} else {
				t[o++] = b[k];
			}
		}
		f->umerge = FALSE;
		put_in(f, t, o, FALSE);
		free(t);
		er = E_OK;
		if ( move ) (void)tr_del_dat(TR_HAND);
	}
	free(b);
	return er;
}

/* ---------------------------------------------------------------- reading and saving */

EXPORT void ce_edit_init( CEFILE *f )
{
	INT	i, c[4] = { 0, 0, 0, 0 };

	for ( i = 0; i < f->n; i++ ) c[f->line[i].eol]++;
	f->defeol = CE_EOL_LF;
	if ( c[CE_EOL_CRLF] > c[f->defeol] ) f->defeol = CE_EOL_CRLF;
	if ( c[CE_EOL_CR] > c[f->defeol] ) f->defeol = CE_EOL_CR;
	f->lroom = f->n;
	f->uat = f->usaved = f->nundo = 0;
}

EXPORT void ce_edit_free( CEFILE *f )
{
	INT	i;

	for ( i = 0; i < f->n; i++ ) {
		if ( f->line[i].cap > 0 ) free(f->line[i].s);
	}
	for ( i = 0; i < f->nundo; i++ ) step_free(&f->undo[i]);
	free(f->undo);
	f->undo = NULL;
	f->nundo = f->uroom = f->uat = 0;
}

EXPORT ER ce_edit_save( CEFILE *f )
{
	T_OBREF	ref;
	SZ	n = ( f->bom && f->enc == TXC_UTF8 ) ? 3 : 0;
	INT	i, k;
	UB	*b, *p;
	ID	key;
	ER	er, rf = E_OK;
	INT	rec;

	if ( ob_ref_obj(&f->u, &ref) < E_OK ) return E_NOEXS;
	rec = ( ref.nrec >= 2 ) ? 1 : 0;
	for ( i = 0; i < f->n; i++ ) {
		(void)eol_bytes(f->line[i].eol, &k);
		n += f->line[i].len + k;
	}
	b = (UB *)malloc((size_t)n + 1);
	if ( b == NULL ) return E_NOMEM;
	p = b;
	if ( f->bom && f->enc == TXC_UTF8 ) {
		*p++ = 0xEF;
		*p++ = 0xBB;
		*p++ = 0xBF;
	}
	for ( i = 0; i < f->n; i++ ) {
		CONST char *e = eol_bytes(f->line[i].eol, &k);

		memcpy(p, f->line[i].s, (size_t)f->line[i].len);
		p += f->line[i].len;
		memcpy(p, e, (size_t)k);
		p += k;
	}
	if ( f->enc != TXC_UTF8 ) {
		/* written back in the encoding it was read in; what that has no place for becomes 〓 */
		INT	bad = 0;
		SZ	m = txc_from_utf8(f->enc, b, n, NULL, 0, NULL);
		UB	*e = (UB *)malloc((size_t)m + 1);

		if ( e == NULL ) {
			free(b);
			return E_NOMEM;
		}
		(void)txc_from_utf8(f->enc, b, n, e, m + 1, &bad);
		free(b);
		b = e;
		n = m;
		if ( bad > 0 ) {
			DLOG(APP, "codeedit: saved with %d letters as geta\n", bad);
		}
	}
	key = ob_opn_obj(&f->u, OB_OP_R | OB_OP_W);
	if ( key <= 0 ) {
		free(b);
		return ( key < E_OK ) ? (ER)key : E_SYS;
	}
	er = ob_rpl_rec(key, rec, b, n);
	ob_cls_obj(key);
	if ( er >= E_OK ) {
		/* what its object holds now: the notice of this save finds the same bytes and is let be */
		f->sum = ce_sum(b, n);
		f->ssize = n;
	}
	free(b);
	if ( er >= E_OK && rec == 1 ) rf = ts_xf_refresh(&f->u);
	DLOG(APP, "codeedit: saved %s lines %d bytes %d (%d %d)\n", (char *)f->name, f->n, (int)n, (int)er, (int)rf);
	fflush(stdout);
	if ( er < E_OK ) return er;
	f->usaved = f->uat;
	f->umerge = FALSE;
	return E_OK;
}
