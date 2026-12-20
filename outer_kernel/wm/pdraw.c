/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pdraw.c
 *	The parts of panels drawn, and found under the pointer (design 16.5.8)
 *
 *	Each kind is drawn with the measures and in the order BTRON's parts
 *	are drawn: the letters sixteen high on a base line half their height
 *	below the middle, a switch a raised box with a corner of twelve, a
 *	lamp seven eighths of the margin wide and a third of it and eight
 *	high, a push button's name spread out across it, a box's letters a
 *	sixteenth of a letter apart, fields along a line each as wide as its
 *	letters with the field being worked marked by two triangles under
 *	it, a volume a bar with a knob, a scrolling selector a sunken box
 *	with its own bar in the right twenty pixels, a pop-up a switch's
 *	box holding the name chosen with a mark pointing down at its right.
 *	The colours and the patterns are the numbered look table's.
 *
 *	A panel of tags is drawn as the application library's is: a frame
 *	round the sheet, the tags above it on the frame's ground, each tag a
 *	box with its upper corners cut, the tag shown joined to the sheet
 *	under it (or, P_DOWN, a column of them beside the sheet, their left
 *	corners cut), and a second row inside the sheet for an upper tag that
 *	has one.
 *
 *	Everything here is found again by the functions that answer where a
 *	point is, from the same arithmetic, so that a press lands on the
 *	piece that was drawn under it.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/part.h>
#include <ts/wm.h>
#include <ts/look.h>
#include <ts/dp.h>
#include <ts/fn.h>
#include "pdraw.h"

#define RAD		12		/* the corner of a switch */
#define MARGIN		16		/* before a name: the letters' height, and never less */
#define WHITE		0x00FFFFFFU
#define BLACK		0x00000000U
#define GREY		0x007F7F7FU

#define IS_AT(s)	( (s)[0] == 0xEF && (s)[1] == 0xBC && (s)[2] == 0xA0 )	/* ＠ */
#define IS_PLUS(s)	( (s)[0] == 0xEF && (s)[1] == 0xBC && (s)[2] == 0x8B )	/* ＋ */

/* ---------------------------------------------------------------- pieces */

LOCAL void rc( T_DPRECT *q, INT l, INT t, INT r, INT b )
{
	q->left = l;
	q->top = t;
	q->right = r;
	q->bottom = b;
}

/* A rectangle in a pattern of the table */
LOCAL void pfill( INT gid, INT l, INT t, INT r, INT b, UINT look )
{
	T_DPRECT	q;
	T_DPPAT		pat;

	if ( r <= l || b <= t ) {
		return;
	}
	rc(&q, l, t, r, b);
	wm_look_pat(look, &pat);
	dp_fill_rect_pat(gid, &q, &pat);
}

/* And in a colour */
LOCAL void cfill( INT gid, INT l, INT t, INT r, INT b, UW colour )
{
	T_DPRECT	q;

	if ( r <= l || b <= t ) {
		return;
	}
	rc(&q, l, t, r, b);
	dp_fill_rect(gid, &q, colour);
}

LOCAL UW light( void )
{
	return wm_look(LK_LIGHT);
}

LOCAL UW dark( void )
{
	return wm_look(LK_SHADOW);
}

/*
 * Every other dot of a colour, the rest left as it is: the half-tone a
 * secret box's letters are shown as, an underline that cannot be
 * worked, and the veil over a part that cannot be.
 */
LOCAL CONST UW half_mask[4] = { 0xAAAAAAAAU, 0x55555555U, 0xAAAAAAAAU, 0x55555555U };

LOCAL void half_fill( INT gid, CONST T_DPRECT *q, UW colour, BOOL round )
{
	UW	tile[32 * 4];
	T_DPPAT	pat;
	INT	i;

	if ( q->right <= q->left || q->bottom <= q->top ) {
		return;
	}
	for ( i = 0; i < 32 * 4; i++ ) {
		tile[i] = colour;
	}
	knl_memset(&pat, 0, sizeof(pat));
	pat.kind = DP_PAT_TILE;
	pat.tile = tile;
	pat.hs = 32;
	pat.vs = 4;
	pat.mask = half_mask;
	if ( round ) {
		dp_fill_round(gid, q, RAD, RAD, &pat);
	} else {
		dp_fill_rect_pat(gid, q, &pat);
	}
}

/* A rectangle turned over: drawn twice, it is as it was */
LOCAL void xor_rect( INT gid, CONST T_DPRECT *q )
{
	T_DPENV	env;

	if ( q->right <= q->left || q->bottom <= q->top || dp_ref(gid, &env) < E_OK ) {
		return;
	}
	dp_set_mode(gid, DP_MODE_XOR);
	dp_fill_rect(gid, q, WHITE);
	dp_set_mode(gid, env.mode);
}

/* The rounded frame turned over: a push button while it is held */
LOCAL void xor_round( INT gid, CONST T_DPRECT *q )
{
	T_DPENV	env;
	T_DPPAT	pat;

	if ( dp_ref(gid, &env) < E_OK ) {
		return;
	}
	dp_pat_colour(&pat, WHITE);
	dp_set_mode(gid, DP_MODE_XOR);
	dp_frame_round(gid, q, RAD, RAD, 1, &pat);
	dp_set_mode(gid, env.mode);
}

/* What may be drawn narrowed to a rectangle, and put back */
LOCAL void clip_in( INT gid, CONST T_DPRECT *q, T_DPRECT *was )
{
	T_DPENV		env;
	T_DPRECT	c;

	if ( dp_ref(gid, &env) < E_OK ) {
		rc(was, 0, 0, 0, 0);
		return;
	}
	*was = env.visible;
	c = env.visible;
	if ( c.left < q->left )     c.left = q->left;
	if ( c.top < q->top )       c.top = q->top;
	if ( c.right > q->right )   c.right = q->right;
	if ( c.bottom > q->bottom ) c.bottom = q->bottom;
	if ( c.right < c.left )     c.right = c.left;
	if ( c.bottom < c.top )     c.bottom = c.top;
	dp_set_visible(gid, &c);
}

LOCAL void clip_back( INT gid, CONST T_DPRECT *was )
{
	if ( was->right > was->left || was->bottom > was->top ) {
		dp_set_visible(gid, was);
	}
}

/*
 * A rounded box, raised: filled, framed in the dark line, then framed
 * again in the light line with what may be drawn cut a third of the
 * corner short of the right and the foot -- the light falls on the head
 * and the left only.
 */
LOCAL void rrc_raised( INT gid, CONST T_DPRECT *q, UINT ground )
{
	T_DPPAT		pat;
	T_DPRECT	was, cut;

	if ( q->right - q->left < 2 || q->bottom - q->top < 2 ) {
		return;
	}
	wm_look_pat(ground, &pat);
	dp_fill_round(gid, q, RAD, RAD, &pat);
	wm_look_pat(LK_SHADOW, &pat);
	dp_frame_round(gid, q, RAD, RAD, 1, &pat);
	rc(&cut, q->left - 1, q->top - 1, q->right - RAD / 3, q->bottom - RAD / 3);
	clip_in(gid, &cut, &was);
	wm_look_pat(LK_LIGHT, &pat);
	dp_frame_round(gid, q, RAD, RAD, 1, &pat);
	clip_back(gid, &was);
}

/* ---------------------------------------------------------------- letters */

/*
 * The face parts are written in, set to their size. Everything drawn
 * here holds the font layer (pd_part), so the size stays set until the
 * part is done.
 */
LOCAL ID face( T_FNMET *met )
{
	ID	fid = fn_system();

	if ( fid > 0 ) {
		(void)fn_set_size(fid, PD_FH);
	}
	if ( met != NULL ) {
		if ( fid <= 0 || fn_metrics(fid, met) < E_OK ) {
			met->ascent = PD_FH - 3;
			met->descent = 3;
		}
	}
	return fid;
}

/* How many bytes the letter at s takes */
LOCAL INT u8len( CONST UB *s )
{
	INT	n = 1;

	while ( n < 6 && ( s[n] & 0xC0 ) == 0x80 ) {
		n++;
	}
	return n;
}

LOCAL INT s_len( CONST UB *s, INT max )
{
	INT	n = 0;

	while ( s != NULL && n < max && s[n] != 0 ) {
		n++;
	}
	return n;
}

/* How many letters are in n bytes */
LOCAL INT letters( CONST UB *s, INT n )
{
	INT	i = 0, k = 0;

	while ( i < n && s[i] != 0 ) {
		i += u8len(s + i);
		k++;
	}
	return k;
}

/*
 * n bytes of letters from x on the base line y, a letter at a time with
 * 'gap' between them, or all at once when there is none; how far they
 * reach. With gid below nought they are only measured.
 */
LOCAL INT text( INT gid, INT x, INT y, CONST UB *s, INT n, INT gap, UW colour )
{
	ID	fid = face(NULL);
	UB	buf[WM_LABEL_MAX + 8];
	INT	i = 0, x0 = x;

	if ( fid <= 0 || s == NULL ) {
		return 0;
	}
	if ( n < 0 ) {
		n = s_len(s, 0x7FFFFFFF);	/* a name, which ends in its nought */
	}
	if ( gap == 0 && n < (INT)sizeof(buf) ) {
		knl_memcpy(buf, s, n);
		buf[n] = 0;
		if ( gid >= 0 && n > 0 ) {
			fn_draw(gid, fid, x, y, buf, colour);
		}
		return ( n > 0 ) ? fn_width(fid, buf) : 0;
	}
	while ( i < n && s[i] != 0 ) {
		INT	k = u8len(s + i);

		knl_memcpy(buf, s + i, k);
		buf[k] = 0;
		if ( gid >= 0 ) {
			fn_draw(gid, fid, x, y, buf, colour);
		}
		x += fn_width(fid, buf) + gap;
		i += k;
	}
	return x - x0;
}

LOCAL INT width( CONST UB *s, INT n, INT gap )
{
	return text(-1, 0, 0, s, n, gap, 0);
}

/* ---------------------------------------------------------------- names */

#if USE_KTEST
LOCAL INT	pd_nomem = 0;		/* blocks still to be refused, as though the memory had run out */

EXPORT void knl_pn_test_nomem( INT n )
{
	pd_nomem = n;
}
#endif

EXPORT T_WMNAMES *pd_names_new( INT n )
{
	T_WMNAMES	*nm;

	if ( n < 0 ) {
		return NULL;
	}
#if USE_KTEST
	if ( pd_nomem > 0 ) {
		pd_nomem--;
		return NULL;
	}
#endif
	nm = (T_WMNAMES *)Kmalloc(sizeof(T_WMNAMES) + (SZ)n + 1);
	if ( nm != NULL ) {
		nm->size = n + 1;
		nm->len = 0;
		nm->ncol = 0;
		nm->colfid = 0;
		nm->nat = NULL;
		nm->natcap = 0;
		nm->off = NULL;
		nm->noff = 0;
		nm->b[0] = 0;
	}
	return nm;
}

EXPORT T_WMNAMES *pd_names_dup( CONST T_WMNAMES *nm, ER *p_er )
{
	T_WMNAMES	*c;
	INT		k;

	*p_er = E_OK;
	if ( nm == NULL ) {
		return NULL;
	}
	c = pd_names_new(nm->len);
	if ( c == NULL ) {
		*p_er = E_NOMEM;
		return NULL;
	}
	knl_memcpy(c->b, nm->b, nm->len);
	c->b[nm->len] = 0;
	c->len = nm->len;
	/* what the columns measured goes with the copy when it can, else the copy measures them again */
	if ( nm->ncol > 0 && nm->nat != NULL ) {
		c->nat = (INT *)Kmalloc((SZ)nm->ncol * sizeof(INT));
		if ( c->nat != NULL ) {
			for ( k = 0; k < nm->ncol; k++ ) c->nat[k] = nm->nat[k];
			c->natcap = nm->ncol;
			c->ncol = nm->ncol;
			c->colfid = nm->colfid;
		}
	}
	if ( nm->off != NULL && nm->noff > 0 ) {
		c->off = (UW *)Kmalloc((SZ)nm->noff * sizeof(UW));
		if ( c->off == NULL ) {
			Kfree(c);
			*p_er = E_NOMEM;
			return NULL;
		}
		knl_memcpy(c->off, nm->off, (SZ)nm->noff * sizeof(UW));
		c->noff = nm->noff;
	}
	return c;
}

EXPORT void pd_names_free( T_WMNAMES *nm )
{
	if ( nm != NULL ) {
		if ( nm->off != NULL ) {
			Kfree(nm->off);
		}
		if ( nm->nat != NULL ) {
			Kfree(nm->nat);
		}
		Kfree(nm);
	}
}

EXPORT BOOL pd_name_off( CONST T_WMPART *pt, INT idx )
{
	CONST T_WMNAMES	*nm = pt->names;

	if ( nm == NULL || nm->off == NULL || idx < 1 || idx > nm->noff * 32 ) {
		return FALSE;
	}
	return (BOOL)( ( nm->off[( idx - 1 ) / 32] & ( 1U << ( ( idx - 1 ) % 32 ) ) ) != 0 );
}

EXPORT ER pd_names_set_off( T_WMPART *pt, CONST UW *w, INT nw )
{
	T_WMNAMES	*nm = pt->names;
	UW		*c = NULL;
	INT		k;

	for ( k = 0; k < nw && w[k] == 0; k++ ) ;
	if ( k < nw ) {
		if ( nm == NULL ) {
			return E_OK;		/* no names yet: nothing to be off */
		}
		c = (UW *)Kmalloc((SZ)nw * sizeof(UW));
		if ( c == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(c, w, (SZ)nw * sizeof(UW));
	}
	if ( nm != NULL ) {
		if ( nm->off != NULL ) {
			Kfree(nm->off);
		}
		nm->off = c;
		nm->noff = ( c != NULL ) ? nw : 0;
	}
	return E_OK;
}
EXPORT CONST UB *pd_name_at( CONST T_WMPART *pt, INT at, INT i )
{
	CONST T_WMNAMES	*nm = pt->names;
	INT		k = 0;

	if ( nm == NULL || at < 0 || at >= nm->len || i < 0 ) {
		return NULL;
	}
	while ( k < i ) {
		while ( at < nm->len && nm->b[at] != 0 ) {
			at++;
		}
		at++;
		k++;
		if ( at >= nm->len ) {
			return NULL;
		}
	}
	return &nm->b[at];
}

EXPORT CONST UB *pd_name_next( CONST T_WMPART *pt, CONST UB *s )
{
	CONST T_WMNAMES	*nm = pt->names;
	INT		at;

	if ( nm == NULL || s == NULL || s < nm->b || s >= nm->b + nm->len ) {
		return NULL;
	}
	at = (INT)( s - nm->b );
	while ( at < nm->len && nm->b[at] != 0 ) {
		at++;
	}
	at++;
	return ( at < nm->len ) ? &nm->b[at] : NULL;
}

EXPORT INT pd_names_len( CONST T_WMPART *pt, INT count )
{
	CONST UB	*e;

	if ( pt->names == NULL || count <= 0 ) {
		return 0;
	}
	e = pd_name(pt, count);
	return ( e != NULL ) ? (INT)( e - pt->names->b ) : pt->names->len;
}

/* ---------------------------------------------------------------- switches */

/*
 * The lamp before a name: seven eighths of the margin wide and a third
 * of the margin and eight high, in the middle of the name's height; the
 * place filled with the ground first. A lamp that is neither on nor off
 * (sel below nought) leaves the ground; the rest is filled and edged in
 * the table's lamp patterns, the edge one wide while it can be worked
 * and is off and two otherwise -- and two, and not a pixel in, while it
 * is held.
 */
LOCAL void lamp( INT gid, INT l, INT t, INT b, INT sel, BOOL off, BOOL held, UINT ground )
{
	INT		mw = 7 * MARGIN / 8, mh = ( MARGIN + 8 ) / 3, w;
	T_DPRECT	q;
	T_DPPAT		pat;

	rc(&q, l + ( MARGIN - mw ) / 2, t + ( ( b - t ) - mh ) / 2, 0, 0);
	q.right = q.left + mw;
	q.bottom = q.top + mh;
	pfill(gid, q.left, q.top, q.right, q.bottom, ground);
	if ( sel < 0 ) {
		return;
	}
	if ( !off && !held ) {
		q.left++;  q.top++;  q.right--;  q.bottom--;
	}
	w = ( !off && !held && sel == 0 ) ? 1 : 2;
	pfill(gid, q.left, q.top, q.right, q.bottom, sel ? LK_LAMPON_IN : LK_LAMPOFF_IN);
	wm_look_pat(sel ? LK_LAMPON_LT : LK_LAMPOFF_LT, &pat);
	dp_frame_rect_pat(gid, &q, &pat, w);
}

/* ---------------------------------------------------------------- columns */

/*
 * A name with tabs in it is a row of columns, the tabs parting them (a
 * name, a size, a version). Each column has its own width, the same in
 * every row of the part, and what does not fit in it is cut short and
 * ends in "…" -- the letters never run into the next column nor out of
 * the part. The widths are the definition's when it gives them (cols="
 * 0,72r,96" in the data box: a width in pixels for each column from the
 * left, 0 for one that takes an equal share of what the others leave,
 * r for one whose letters stand against its right end), and else come
 * from the letters: every column after the first is as wide as its
 * widest entry in the part, those together being given at most half
 * the row (in proportion when they would take more), and the first
 * takes the rest. The widths are in the window's own pixels, so that
 * a scale draws the same columns larger; every column's letters are
 * also drawn clipped to it, so that letters a scale draws a little
 * wider than they measure still stay inside.
 */
#define COL_KEEP	16		/* columns kept in a PDCOLS itself; more are allocated */
#define COL_GAP		( MARGIN / 2 )	/* between two columns */
#define COL_END		( MARGIN / 2 )	/* left free at the right of the row */

/*
 * A row's columns: x, w and right point into the room of the PDCOLS for
 * up to COL_KEEP of them, and to memory of their own for more (cols_free
 * lets it go). A row whose columns cannot be allocated is drawn as one
 * column (n 1), its tabs and all.
 */
typedef struct {
	INT	n;			/* how many columns */
	INT	*x;			/* where each starts, from the row's first letter */
	INT	*w;			/* how wide each is */
	BOOL	*right;			/* its letters set against its right end */
	INT	kx[COL_KEEP], kw[COL_KEEP];
	BOOL	kr[COL_KEEP];
	BOOL	big;			/* x, w and right allocated */
} PDCOLS;

LOCAL void cols_free( PDCOLS *c )
{
	if ( c->big ) {
		Kfree(c->x);
		Kfree(c->w);
		Kfree(c->right);
		c->big = FALSE;
	}
	c->x = c->kx;
	c->w = c->kw;
	c->right = c->kr;
}

/* Room for n columns; FALSE when there is not the memory (then room for one) */
LOCAL BOOL cols_room( PDCOLS *c, INT n )
{
	c->big = FALSE;
	c->x = c->kx;
	c->w = c->kw;
	c->right = c->kr;
	if ( n <= COL_KEEP ) {
		return TRUE;
	}
	c->x = (INT *)Kmalloc((SZ)n * sizeof(INT));
	c->w = (INT *)Kmalloc((SZ)n * sizeof(INT));
	c->right = (BOOL *)Kmalloc((SZ)n * sizeof(BOOL));
	if ( c->x == NULL || c->w == NULL || c->right == NULL ) {
		if ( c->x != NULL ) Kfree(c->x);
		if ( c->w != NULL ) Kfree(c->w);
		if ( c->right != NULL ) Kfree(c->right);
		c->x = c->kx;
		c->w = c->kw;
		c->right = c->kr;
		return FALSE;
	}
	c->big = TRUE;
	return TRUE;
}

LOCAL CONST UB	ellipsis[] = { 0xE2, 0x80, 0xA6, 0 };	/* … */

/* How many columns n bytes of a name make: one more than its tabs */
LOCAL INT col_count( CONST UB *s, INT n )
{
	INT	i, k = 1;

	for ( i = 0; i < n && s[i] != 0; i++ ) {
		if ( s[i] == 0x09 ) k++;
	}
	return k;
}

/* Where column k (0 up) of n bytes of a name is, [*b, *e); FALSE when there is none */
LOCAL BOOL col_of( CONST UB *s, INT n, INT k, INT *b, INT *e )
{
	INT	i = 0, c = 0;

	while ( c < k ) {
		while ( i < n && s[i] != 0 && s[i] != 0x09 ) i++;
		if ( i >= n || s[i] != 0x09 ) return FALSE;
		i++;
		c++;
	}
	*b = i;
	while ( i < n && s[i] != 0 && s[i] != 0x09 ) i++;
	*e = i;
	return TRUE;
}

/*
 * The columns laid over a row 'room' wide: from the definition's widths
 * (w and f of pt's fields, sb_n of them) where it has them, else from nat[],
 * the widest entry of each column.
 */
LOCAL void cols_lay( CONST T_WMPART *pt, INT n, CONST INT *nat, INT room, PDCOLS *c )
{
	INT	k, avail, sum = 0, x = 0;

	if ( n < 1 || nat == NULL ) n = 1;
	if ( !cols_room(c, n) ) n = 1;		/* no memory for its columns: the row as one */
	avail = room - COL_GAP * ( n - 1 );
	if ( avail < 0 ) avail = 0;
	c->n = n;
	for ( k = 0; k < n; k++ ) {
		c->w[k] = 0;
		c->right[k] = FALSE;
	}
	if ( pt != NULL && pt->sb_n > 0 && WM_PT_SB(pt) != NULL && WM_PT_KIND(pt->type) != SB_PARTS ) {
		CONST T_WMSBF	*sb = WM_PT_SB(pt);
		INT		flex = 0, left;

		for ( k = 0; k < n; k++ ) {
			if ( k < pt->sb_n ) {
				c->w[k] = ( sb[k].w > 0 ) ? sb[k].w : 0;
				c->right[k] = ( sb[k].f & SBF_RIGHT ) != 0;
			}
			if ( c->w[k] == 0 ) flex++;
			sum += c->w[k];
		}
		if ( sum > avail && sum > 0 ) {
			/* more than the row holds: every fixed column narrowed alike */
			for ( k = 0; k < n; k++ ) c->w[k] = (INT)( (D)c->w[k] * avail / sum );
			sum = avail;
		}
		left = avail - sum;
		for ( k = 0; k < n && flex > 0; k++ ) {
			if ( c->w[k] == 0 && ( k >= pt->sb_n || sb[k].w <= 0 ) ) {
				c->w[k] = left / flex;
				left -= c->w[k];
				flex--;
			}
		}
	} else {
		for ( k = 1; k < n; k++ ) sum += nat[k];
		for ( k = 1; k < n; k++ ) {
			c->w[k] = ( sum <= avail / 2 ) ? nat[k] : (INT)( (D)nat[k] * ( avail / 2 ) / sum );
		}
		c->w[0] = avail;
		for ( k = 1; k < n; k++ ) c->w[0] -= c->w[k];
	}
	for ( k = 0; k < n; k++ ) {
		c->x[k] = x;
		x += c->w[k] + COL_GAP;
	}
}

/*
 * The columns of every name of a list or a selector, from its definition
 * or from the widest of each. What the names measure is kept with them
 * (T_WMNAMES), so that only the first drawing after they are set reads
 * every name, and each drawing after it costs the rows it shows.
 */
LOCAL void cols_part( CONST T_WMPART *pt, INT room, PDCOLS *c )
{
	T_WMNAMES	*blk = pt->names;
	INT		keep[COL_KEEP], *nat = keep, n = 1, i, k, b, e;
	ID		fid = face(NULL);
	CONST UB	*nm;

	if ( blk != NULL && blk->ncol > 0 && blk->nat != NULL && blk->colfid == fid ) {
		cols_lay(pt, blk->ncol, blk->nat, room, c);
		return;
	}
	/* how many columns the row with the most has, then the widest entry of each column */
	nm = pd_name(pt, 0);
	for ( i = 0; i < pt->count && nm != NULL; i++, nm = pd_name_next(pt, nm) ) {
		k = col_count(nm, s_len(nm, 0x7FFFFFFF));
		if ( k > n ) n = k;
	}
	if ( blk != NULL && blk->natcap < n ) {
		INT	*nn = (INT *)Kmalloc((SZ)n * sizeof(INT));

		if ( nn != NULL ) {
			if ( blk->nat != NULL ) Kfree(blk->nat);
			blk->nat = nn;
			blk->natcap = n;
		}
	}
	if ( blk != NULL && blk->natcap >= n ) {
		nat = blk->nat;
	} else if ( n > COL_KEEP ) {
		nat = (INT *)Kmalloc((SZ)n * sizeof(INT));
		if ( nat == NULL ) {
			cols_lay(pt, 1, NULL, room, c);	/* no memory: each row as one column */
			return;
		}
	}
	for ( k = 0; k < n; k++ ) nat[k] = 0;
	nm = pd_name(pt, 0);
	for ( i = 0; i < pt->count && nm != NULL; i++ ) {
		INT	len = s_len(nm, 0x7FFFFFFF), m = col_count(nm, len);

		for ( k = 1; k < m; k++ ) {
			if ( col_of(nm, len, k, &b, &e) ) {
				INT	w = width(nm + b, e - b, 0);

				if ( w > nat[k] ) nat[k] = w;
			}
		}
		nm = pd_name_next(pt, nm);
	}
	if ( blk != NULL && nat == blk->nat ) {
		blk->ncol = n;
		blk->colfid = fid;
	}
	cols_lay(pt, n, nat, room, c);
	if ( nat != keep && ( blk == NULL || nat != blk->nat ) ) Kfree(nat);
}

/*
 * n bytes of letters in a column w wide from x on the base line y: as
 * they are when they fit, else as many as fit with room for "…" after
 * them. Drawn twice, as a name's letters are, and clipped to the column
 * from top to bottom. How wide what was drawn is.
 */
LOCAL INT col_put( INT gid, INT x, INT y, INT w, CONST UB *s, INT n, BOOL right,
		   UW fg, UW lt, INT top, INT bottom )
{
	UB		one[WM_LABEL_MAX + 8], *buf = NULL;
	INT		tw = width(s, n, 0), m = n, i = 0, at = 0, ew;
	T_DPRECT	q, was;

	if ( w <= 0 || n <= 0 ) {
		return 0;
	}
	if ( tw > w ) {
		/* the letters that fit before "…", in room as large as they are */
		ew = width(ellipsis, 3, 0);
		while ( i < n && s[i] != 0 ) {
			INT	k = u8len(s + i);

			if ( width(s, i + k, 0) + ew > w ) break;
			i += k;
		}
		buf = ( i + 4 <= (INT)sizeof(one) ) ? one : (UB *)Kmalloc((SZ)i + 4);
		if ( buf == NULL ) {
			return 0;
		}
		knl_memcpy(buf, s, i);
		knl_memcpy(buf + i, ellipsis, 3);
		m = i + 3;
		buf[m] = 0;
		s = buf;
		tw = width(s, m, 0);
	}
	if ( right && tw < w ) at = w - tw;
	rc(&q, x, top, x + w, bottom);
	clip_in(gid, &q, &was);
	if ( fg != lt ) {
		(void)text(gid, x + at + 1, y + 1, s, m, 0, lt);
	}
	(void)text(gid, x + at, y, s, m, 0, fg);
	clip_back(gid, &was);
	if ( buf != NULL && buf != one ) Kfree(buf);
	return ( tw < w ) ? tw : w;
}

/*
 * A name in its cell: after its lamp and the margin, or -- with xoff
 * below nought, a push button's -- spread over the cell with the room
 * beside its letters shared into equal gaps before, between and after
 * them. The base line is half the letters' height below the middle,
 * less one. The letters are drawn twice when their colour is not the
 * light one: a pixel down and to the right in the light colour, then
 * in their own. A name after a lamp is laid in its columns (cols, the
 * part's, or NULL for the name's own), each cut short with "…" when it
 * does not fit. A name in use now is underlined two deep, in half-tone
 * when it cannot be worked. Nothing is drawn outside the part.
 */
LOCAL void name_in( INT gid, CONST T_DPRECT *part, CONST T_DPRECT *cell, CONST UB *name,
		    INT sel, BOOL off, BOOL held, INT xoff, BOOL now, UINT ground, CONST PDCOLS *cols )
{
	INT		y = ( cell->top + cell->bottom + PD_FH ) / 2 - 1;
	INT		x = cell->left + xoff + MARGIN, gap = 0, n = s_len(name, 0x7FFFFFFF), uw = 0;
	UW		fg = wm_look(off ? LK_INACTPARTSCOL : LK_ACTPARTSCOL);
	UW		lt = wm_look(LK_LIGHTPARTSCOL);
	T_DPRECT	was;

	if ( xoff < 0 ) {
		INT	k = letters(name, n);

		gap = ( cell->right - cell->left - width(name, n, 0) ) / ( k + 1 );
		if ( gap < 0 ) {
			gap = 0;
		}
		x = cell->left + gap;
	} else {
		lamp(gid, cell->left, cell->top, cell->bottom, sel, off, held, ground);
	}
	if ( n <= 0 ) {
		return;
	}
	clip_in(gid, part, &was);
	if ( xoff < 0 ) {
		if ( fg != lt ) {
			(void)text(gid, x + 1, y + 1, name, n, gap, lt);
		}
		(void)text(gid, x, y, name, n, gap, fg);
		uw = width(name, n, gap);
	} else {
		PDCOLS	own;
		INT	k, b, e, w;

		if ( cols == NULL ) {
			/*
			 * a name by itself: its columns as wide as its own entries. One
			 * of a single column (a switch's, a choice of a selector) may
			 * run on over the cells after its own to the part's end, as
			 * such names always have; only there is it cut short.
			 */
			INT	keep[COL_KEEP], *nat = keep, m = col_count(name, n), end = cell->right - COL_END;

			if ( m == 1 && part->right - 4 > end ) end = part->right - 4;
			if ( m > COL_KEEP ) {
				nat = (INT *)Kmalloc((SZ)m * sizeof(INT));
				if ( nat == NULL ) {
					nat = keep;
					m = 1;		/* no memory: the name as one column */
				}
			}
			for ( k = 0; k < m; k++ ) {
				nat[k] = col_of(name, n, k, &b, &e) ? width(name + b, e - b, 0) : 0;
			}
			cols_lay(NULL, m, nat, end - x, &own);
			if ( nat != keep ) Kfree(nat);
			cols = &own;
		}
		for ( k = 0; k < cols->n && col_of(name, n, k, &b, &e); k++ ) {
			w = col_put(gid, x + cols->x[k], y, cols->w[k], name + b, e - b, cols->right[k],
				    fg, lt, cell->top, cell->bottom);
			if ( k == 0 ) uw = w;
		}
		if ( cols == &own ) cols_free(&own);
	}
	if ( now ) {
		pd_now_line(gid, x, y, uw, off);
	}
	clip_back(gid, &was);
}

EXPORT void pd_now_line( INT gid, INT x, INT y, INT w, BOOL off )
{
	T_DPRECT	u;

	rc(&u, x, y, x + w, y + 2);
	if ( off ) {
		half_fill(gid, &u, BLACK, FALSE);
	} else {
		dp_fill_rect(gid, &u, BLACK);
	}
}

/*
 * The cell of a selector's name: down one column, across one row when
 * the selector lies sideways, or down two columns when it asks; each
 * an equal share of the part less eight, four in from the head and the
 * left.
 */
LOCAL void ws_cell( CONST T_WMPART *pt, CONST T_DPRECT *r, INT n, INT i, T_DPRECT *out )
{
	INT	cols, rows, cw, ch;

	if ( n <= 0 ) {
		n = 1;
	}
	if ( pt->type & P_DOUBLE ) {
		cols = 2;
		rows = ( n + 1 ) / 2;
	} else if ( pt->type & P_HALIGN ) {
		cols = n;
		rows = 1;
	} else {
		cols = 1;
		rows = n;
	}
	if ( rows <= 0 ) {
		rows = 1;
	}
	cw = ( r->right - r->left - 8 ) / cols;
	ch = ( r->bottom - r->top - 8 ) / rows;
	out->left = r->left + 4 + ( i / rows ) * cw;
	out->top = r->top + 4 + ( i % rows ) * ch;
	out->right = out->left + cw;
	out->bottom = out->top + ch;
}

EXPORT INT pd_ws_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y )
{
	T_DPRECT	c;
	INT		i;

	for ( i = 0; i < pt->count; i++ ) {
		ws_cell(pt, r, pt->count, i, &c);
		if ( x >= c.left && x < c.right && y >= c.top && y < c.bottom ) {
			return i;
		}
	}
	return -1;
}

/* ---------------------------------------------------------------- bars */

/*
 * Where the knob of a bar lies along a rail of len pixels, from the two
 * numbers it covers and the two the bar runs between. The knob is never
 * shorter than a third of the rail, up to sixteen; the rail is
 * shortened by what that takes and what is left shared in proportion,
 * the shortening given back to the end that is not the end of the
 * whole, or half to each. Answered: how far the knob starts from the
 * low end (e) and ends from the high (s), and its middle from its start.
 */
LOCAL void knob_place( BOOL small, D lo, D hi, D clo, D chi, D len, INT *e, INT *s, INT *mid )
{
	D	span = chi - clo, range = hi - lo, m, p = 0, q = 0, L = len, a = clo - lo, b = hi - chi;

	m = L / 3;
	if ( m > 16 ) {
		m = 16;
	}
	if ( small ) {
		m = 2;
	} else if ( ( range + 2 >= 0 && range + 2 <= 4 ) || span == range ) {
		p = 0;
	} else {
		if ( range > 0 ) {
			p = ( range * m - 2 * L ) / ( range - 2 );
		} else {
			p = ( 2 * L + range * m ) / ( range + 2 );
		}
		if ( p < 0 ) {
			p = 0;
		} else {
			L -= p;
		}
	}
	if ( span != range ) {
		q = ( range * m - span * L ) / ( range - span );
		if ( q < 0 ) {
			q = 0;
		} else {
			L -= q;
		}
	}
	if ( range != 0 ) {
		*s = (INT)( L * b / range );
		*e = (INT)( L * a / range );
		if ( a == 0 ) {
			*s += (INT)p;
		} else if ( b == 0 ) {
			*e += (INT)p;
		} else {
			*s += (INT)( p / 2 );
			*e += (INT)( p / 2 );
		}
	} else {
		*e = *s = 0;
	}
	*mid = (INT)( ( p + L + q - *s - *e ) / 2 );
}

/*
 * A volume: unless it has no frame, a line of black round it and the
 * rest a pixel inside; the box sunken, the rail in it in the volume's
 * back pattern, the knob in its own a pixel in, a light and a dark line
 * at each end of the knob and along its sides, and in its middle the
 * mark three wide between a dark line and a light one. One that lies
 * across is laid from the right, as a bar across the foot is; it runs
 * up and down otherwise. An emphasised one has its two triangles in the
 * knob, and one that has the keys takes a working part's ground for its
 * rail.
 */
LOCAL void vl_pieces( CONST T_WMPART *pt, CONST T_DPRECT *r, T_DPRECT *pc )
{
	BOOL	across = ( pt->type & P_HALIGN ) != 0;
	INT	len = across ? r->right - r->left : r->bottom - r->top;
	INT	e, s, mid, i;

	knob_place(FALSE, pt->lo, pt->hi, pt->value, pt->value, len, &e, &s, &mid);
	for ( i = 0; i < 4; i++ ) {
		pc[i] = *r;
	}
	if ( across ) {
		pc[0].left = pc[1].right = r->right - e;
		pc[1].left = pc[2].right = r->left + s;
		pc[3].left = r->left + s + mid - 1;
		pc[3].right = r->left + s + mid + 2;
	} else {
		pc[0].bottom = pc[1].top = r->top + e;
		pc[1].bottom = pc[2].top = r->bottom - s;
		pc[3].top = pc[1].top + mid - 1;
		pc[3].bottom = pc[1].top + mid + 2;
	}
}

LOCAL void tri( INT gid, UINT look, INT x0, INT y0, INT x1, INT y1, INT x2, INT y2 )
{
	T_DPPOINT	p[3];
	T_DPPAT		pat;

	p[0].x = x0;  p[0].y = y0;
	p[1].x = x1;  p[1].y = y1;
	p[2].x = x2;  p[2].y = y2;
	wm_look_pat(look, &pat);
	dp_fill_poly(gid, p, 3, DP_POLY_ODD, &pat);
}

LOCAL void knob_marks( INT gid, INT kl, INT kt, INT kr, INT kb, BOOL across )
{
	INT	d;

	if ( across ) {
		d = kb - kt;
		tri(gid, LK_PEMPHAS, kl + d / 8, kt + d / 2, kl + 3 * d / 8, kt + d / 4,
		    kl + 3 * d / 8, kt + 3 * d / 4);
		tri(gid, LK_PEMPHAS, kr - d / 8, kt + d / 2, kr - 3 * d / 8, kt + d / 4,
		    kr - 3 * d / 8, kt + 3 * d / 4);
	} else {
		d = kr - kl;
		tri(gid, LK_PEMPHAS, kl + d / 2, kt + d / 8, kl + d / 4, kt + 3 * d / 8,
		    kl + 3 * d / 4, kt + 3 * d / 8);
		tri(gid, LK_PEMPHAS, kl + d / 2, kb - d / 8, kl + d / 4, kb - 3 * d / 8,
		    kl + 3 * d / 4, kb - 3 * d / 8);
	}
}

LOCAL void draw_volume( T_WMPART *pt, CONST T_DPRECT *r0, T_PDCTX *c )
{
	INT		gid = c->gid;
	T_DPRECT	r = *r0, pc[4], ki, pa, pb;
	BOOL		across = ( pt->type & P_HALIGN ) != 0;
	BOOL		inact = ( pt->type & ( P_INACT | P_DISABLE ) ) == P_INACT;
	UINT		knob = inact ? LK_INACTPARTS : LK_VOLKNOB;
	UINT		back = inact ? LK_INACTPARTS
			     : ( ( pt->type & P_EMPHAS ) || c->focus ) ? LK_ACTPARTS : LK_VOLBACK;
	INT		kl, kt, kr, kb;

	if ( !( pt->type & P_NOFRAME ) ) {
		dp_frame_rect(gid, &r, BLACK, 1);
		r.left++;  r.top++;  r.right--;  r.bottom--;
	}
	vl_pieces(pt, &r, pc);
	rc(&ki, pc[1].left + 1, pc[1].top + 1, pc[1].right - 1, pc[1].bottom - 1);
	/* the box sunken: dark along its head and its left */
	cfill(gid, r.left, r.top, r.right, r.top + 1, dark());
	cfill(gid, r.left, r.top + 1, r.left + 1, r.bottom, dark());
	cfill(gid, r.left + 1, r.bottom - 1, r.right, r.bottom, light());
	cfill(gid, r.right - 1, r.top + 1, r.right, r.bottom - 1, light());
	pa = r;
	pa.left++;  pa.top++;  pa.right--;  pa.bottom--;
	pb = pa;
	if ( across ) {
		pa.right = ki.left;
		pb.left = ki.right;
	} else {
		pa.bottom = ki.top;
		pb.top = ki.bottom;
	}
	pfill(gid, pa.left, pa.top, pa.right, pa.bottom, back);
	pfill(gid, pb.left, pb.top, pb.right, pb.bottom, back);
	pfill(gid, ki.left, ki.top, ki.right, ki.bottom, knob);
	kl = pc[1].left;  kt = pc[1].top;  kr = pc[1].right;  kb = pc[1].bottom;
	if ( across ) {
		dp_line(gid, kl, kt, kl, kb - 1, light());
		dp_line(gid, kl - 1, kt, kl - 1, kb - 1, dark());
		dp_line(gid, kr - 1, kt, kr - 1, kb - 1, dark());
		dp_line(gid, kr, kt, kr, kb - 1, dark());
		dp_line(gid, kl + 1, kt, kr - 2, kt, light());
		dp_line(gid, kl + 1, kb - 1, kr - 2, kb - 1, dark());
	} else {
		dp_line(gid, kl, kt, kr - 1, kt, light());
		dp_line(gid, kl, kt - 1, kr - 1, kt - 1, dark());
		dp_line(gid, kl, kb - 1, kr - 1, kb - 1, dark());
		dp_line(gid, kl, kb, kr - 1, kb, dark());
		dp_line(gid, kl, kt + 1, kl, kb - 2, light());
		dp_line(gid, kr - 1, kt + 1, kr - 1, kb - 2, dark());
	}
	if ( !( pt->type & ( P_DISABLE | P_INACT ) ) ) {
		pfill(gid, pc[3].left, pc[3].top, pc[3].right, pc[3].bottom, LK_VOLTOMBO);
		if ( across ) {
			dp_line(gid, pc[3].left - 1, pc[3].top, pc[3].left - 1, pc[3].bottom - 1, dark());
			dp_line(gid, pc[3].right, pc[3].top, pc[3].right, pc[3].bottom - 1, light());
		} else {
			dp_line(gid, pc[3].left, pc[3].top - 1, pc[3].right - 1, pc[3].top - 1, dark());
			dp_line(gid, pc[3].left, pc[3].bottom, pc[3].right - 1, pc[3].bottom, light());
		}
		if ( pt->type & P_EMPHAS ) {
			knob_marks(gid, kl, kt, kr, kb, across);
		}
	}
}

EXPORT INT pd_vl_at( CONST T_WMPART *pt, CONST T_DPRECT *r0, INT x, INT y )
{
	T_DPRECT	r = *r0, pc[4];
	BOOL		across = ( pt->type & P_HALIGN ) != 0;
	INT		len, klen, at, v, lo = pt->lo, hi = pt->hi;

	if ( !( pt->type & P_NOFRAME ) ) {
		r.left++;  r.top++;  r.right--;  r.bottom--;
	}
	vl_pieces(pt, &r, pc);
	if ( across ) {
		len = r.right - r.left;
		klen = pc[1].right - pc[1].left;
		at = ( r.right - 1 ) - x;		/* laid from the right */
	} else {
		len = r.bottom - r.top;
		klen = pc[1].bottom - pc[1].top;
		at = y - r.top;
	}
	at -= klen / 2;
	len -= klen;
	if ( len <= 0 ) {
		return pt->value;
	}
	if ( at < 0 ) at = 0;
	if ( at > len ) at = len;
	v = lo + (INT)( ( (D)at * ( hi - lo ) + ( ( hi >= lo ) ? len / 2 : -len / 2 ) ) / len );
	if ( lo <= hi ) {
		if ( v < lo ) v = lo;
		if ( v > hi ) v = hi;
	} else {
		if ( v > lo ) v = lo;
		if ( v < hi ) v = hi;
	}
	return v;
}

/*
 * The bar a scrolling selector carries in its right twenty pixels: a
 * black frame round them, and in it a rail eighteen wide, sunken, with
 * the knob raised on it over the rows shown -- a light row at its head,
 * two dark rows at its foot, the dark ones the whole twenty wide -- and
 * the knob's mark in its middle while the selector can be worked.
 */
LOCAL void ss_bar( INT gid, CONST T_DPRECT *r0, INT n, INT first, INT rows, UINT type )
{
	INT	r = r0->right, t = r0->top, b = r0->bottom;
	INT	x0 = r - 20, xl = r - 19, xa = r - 18, xb = r - 3, xr = r - 2, x1 = r - 1;
	INT	L = ( b - 1 ) - ( t + 1 ), e, s, mid, kt, kb, cm;
	INT	chi;
	BOOL	flat = ( type & ( P_INACT | P_DISABLE ) ) != 0;

	if ( n < 1 ) n = 1;
	if ( first < 1 ) first = 1;
	chi = first + rows - 1;
	if ( L <= 0 ) {
		return;
	}
	if ( chi > n ) {
		chi = n;
	}
	knob_place(FALSE, 1, n, first, chi, L, &e, &s, &mid);
	kt = t + 1 + e;
	kb = b - 1 - s;
	cm = kt + mid;
	/* the frame */
	cfill(gid, x0, t, x0 + 1, b, BLACK);
	cfill(gid, x1, t, x1 + 1, b, BLACK);
	cfill(gid, x0, t, x1 + 1, t + 1, BLACK);
	cfill(gid, x0, b - 1, x1 + 1, b, BLACK);
	/* the rail, sunken; its dark head the whole twenty */
	pfill(gid, xa, t + 1, xb + 1, b - 1,
	      ( ( type & ( P_EMPHAS | P_DISABLE | P_INACT ) ) == P_EMPHAS ) ? LK_ACTPARTS : LK_SBARBACK);
	cfill(gid, xl, t + 1, xl + 1, b - 1, dark());
	cfill(gid, xr, t + 1, xr + 1, b - 1, light());
	cfill(gid, x0, t + 1, x1 + 1, t + 2, dark());
	cfill(gid, xa, b - 2, xr + 1, b - 1, light());
	/* the knob */
	if ( kb > kt ) {
		pfill(gid, xa, kt + 1, xb + 1, kb - 1, LK_SBARKNOB);
		cfill(gid, xl, kt, xl + 1, kb - 1, light());
		cfill(gid, xr, kt + 1, xr + 1, kb - 1, dark());
		cfill(gid, xl, kt, xr + 1, kt + 1, light());
		cfill(gid, x0, kb - 1, x1 + 1, kb + 1, dark());
		if ( kt - 1 > t ) {
			cfill(gid, x0, kt - 1, x1 + 1, kt, dark());
		}
		if ( !flat && cm - 2 > kt && cm + 2 < kb - 1 ) {
			cfill(gid, x0, cm - 2, x1 + 1, cm - 1, dark());
			pfill(gid, xl, cm - 1, xr + 1, cm + 2, LK_SBARTOMBO);
			cfill(gid, xl, cm + 2, xr + 1, cm + 3, light());
		}
	}
}

LOCAL void draw_ss_bar( INT gid, CONST T_WMPART *pt, CONST T_DPRECT *r0, INT rows )
{
	ss_bar(gid, r0, pt->count, pt->top, rows, pt->type);
}

/* What a place y on the bar of rows shown from first of n is on: -1 the track before the knob, -2 the knob, -3 after */
LOCAL INT ss_bar_at( CONST T_DPRECT *r, INT n, INT first, INT rows, INT y )
{
	INT	L = r->bottom - r->top - 2, e, s, mid, chi;

	if ( n < 1 ) n = 1;
	if ( first < 1 ) first = 1;
	chi = first + rows - 1;
	if ( chi > n ) chi = n;
	knob_place(FALSE, 1, n, first, chi, L, &e, &s, &mid);
	if ( y < r->top + 1 + e ) return -1;
	if ( y >= r->bottom - 1 - s ) return -3;
	return -2;
}

/* ---------------------------------------------------------------- scrolling selectors */

LOCAL INT ss_row_h( void )
{
	return MARGIN + 1;
}

EXPORT INT pd_ss_rows( CONST T_WMPART *pt, CONST T_DPRECT *r )
{
	INT	rows = ( r->bottom - r->top - 8 ) / ss_row_h();

	if ( rows > pt->count ) {
		rows = pt->count;
	}
	return ( rows > 0 ) ? rows : 1;
}

LOCAL void ss_cell( CONST T_DPRECT *r, INT i, T_DPRECT *out )
{
	out->left = r->left + 1;
	out->top = r->top + 4 + i * ss_row_h();
	out->right = r->right - 21;
	out->bottom = out->top + ss_row_h();
}

EXPORT INT pd_ss_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y )
{
	INT		rows = pd_ss_rows(pt, r), i;
	INT		first = ( pt->top > 0 ) ? pt->top : 1;
	T_DPRECT	c;

	if ( x >= r->right - PD_SS_BAR ) {
		return ss_bar_at(r, pt->count, first, rows, y);
	}
	for ( i = 0; i < rows; i++ ) {
		ss_cell(r, i, &c);
		if ( y >= c.top && y < c.bottom ) {
			return ( first + i <= pt->count ) ? first + i : 0;
		}
	}
	return 0;
}

EXPORT INT pd_ss_top_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT y )
{
	INT	rows = pd_ss_rows(pt, r), n = pt->count;
	INT	L = r->bottom - r->top - 2, e, s, mid, klen, at, top;

	if ( n <= rows ) {
		return 1;
	}
	knob_place(FALSE, 1, n, 1, rows, L, &e, &s, &mid);
	klen = L - e - s;
	at = y - ( r->top + 1 ) - klen / 2;
	if ( L - klen <= 0 ) {
		return 1;
	}
	top = 1 + (INT)( ( (D)at * ( n - rows ) + ( L - klen ) / 2 ) / ( L - klen ) );
	if ( top < 1 ) top = 1;
	if ( top > n - rows + 1 ) top = n - rows + 1;
	return top;
}

LOCAL void draw_scroll( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	INT		gid = c->gid, rows = pd_ss_rows(pt, r), i;
	UINT		ground = ( pt->type & P_EMPHAS ) ? LK_ACTPARTS : LK_INACTPARTS;
	BOOL		off = ( pt->type & ( P_DISABLE | P_INACT ) ) != 0;
	T_DPRECT	cell;
	PDCOLS		cols;
	CONST UB	*nm;

	pt->rows = rows;
	if ( pt->top < 1 ) {
		pt->top = 1;
	}
	if ( pt->top > pt->count - rows + 1 ) {
		pt->top = ( pt->count - rows + 1 > 1 ) ? pt->count - rows + 1 : 1;
	}
	draw_ss_bar(gid, pt, r, rows);
	pfill(gid, r->left, r->top, r->right - PD_SS_BAR, r->bottom, ground);
	if ( !( pt->type & P_NOFRAME ) ) {
		cfill(gid, r->left, r->top, r->right, r->top + 1, dark());
		cfill(gid, r->left, r->top, r->left + 1, r->bottom, dark());
		cfill(gid, r->left + 1, r->bottom - 1, r->right - PD_SS_BAR, r->bottom, light());
		cfill(gid, r->right - 21, r->top + 1, r->right - PD_SS_BAR, r->bottom, light());
	}
	/* the columns, the same for every row: from the definition, or from every name of the list */
	ss_cell(r, 0, &cell);
	cols_part(pt, cell.right - COL_END - ( cell.left + MARGIN ), &cols);
	/* the rows shown, each name found from the one before it */
	nm = pd_name(pt, pt->top - 1);
	for ( i = 0; i < rows && pt->top + i <= pt->count; i++, nm = pd_name_next(pt, nm) ) {
		INT		idx = pt->top + i;
		BOOL		noff = off || pd_name_off(pt, idx);

		if ( nm == NULL ) {
			break;
		}
		ss_cell(r, i, &cell);
		name_in(gid, r, &cell, nm, ( pt->value == idx ) ? 1 : -1, noff,
			(BOOL)( c->held_at == idx ), 0, (BOOL)( pt->now == idx ), ground, &cols);
		if ( c->focus && pt->value == idx && !off ) {
			T_DPRECT	f = cell;

			f.left += MARGIN - 1;
			dp_frame_rect(gid, &f, wm_look(LK_ACTPARTSCOL), 1);
		}
	}
	cols_free(&cols);
}

/* ---------------------------------------------------------------- boxes */

/* The frame of a box: sunken by a line; a box that cannot be worked keeps two at its foot */
LOCAL void box_frame( INT gid, CONST T_WMPART *pt, CONST T_DPRECT *r )
{
	INT	l = r->left, t = r->top, rr = r->right, b = r->bottom;

	if ( pt->type & P_NOFRAME ) {
		return;
	}
	if ( pt->type & P_DISABLE ) {
		INT	wd = ( pt->type & P_EMPHAS ) ? 2 : 1;

		cfill(gid, l, b - wd, rr - wd, b, light());
		cfill(gid, l, b - 2 * wd, rr - wd, b - wd, dark());
		return;
	}
	cfill(gid, l, t, rr, t + 1, dark());
	cfill(gid, l, t, l + 1, b, dark());
	cfill(gid, l + 1, b - 1, rr, b, light());
	cfill(gid, rr - 1, t + 1, rr, b, light());
}

/* What the inside of a box's frame sees */
LOCAL void box_inside( CONST T_WMPART *pt, CONST T_DPRECT *r, T_DPRECT *in )
{
	INT	f = ( pt->type & P_NOFRAME ) ? 0 : ( pt->type & P_EMPHAS ) ? 3 : 1;

	rc(in, r->left + f, r->top, r->right - f, r->bottom);
	if ( pt->type & P_DISABLE ) {
		in->bottom -= 2 * f;
	} else {
		in->top += f;
		in->bottom -= f;
	}
}

/* A box's letters: what it holds, or for a number box its number */
LOCAL INT num_text( INT v, UB *buf, INT max )
{
	UB	tmp[12];
	INT	n = 0, i, neg = ( v < 0 );
	UW	u = (UW)( neg ? -v : v );

	do {
		tmp[n++] = (UB)( '0' + ( u % 10 ) );
		u /= 10;
	} while ( u > 0 && n < 11 );
	if ( neg && n < 11 ) {
		tmp[n++] = '-';
	}
	if ( n > max - 1 ) {
		n = max - 1;
	}
	for ( i = 0; i < n; i++ ) {
		buf[i] = tmp[n - 1 - i];
	}
	buf[n] = 0;
	return n;
}

/* Where a box's letters start, and their base line */
LOCAL INT tb_x( CONST T_WMPART *pt, CONST T_DPRECT *r, CONST UB *s, INT n )
{
	if ( WM_PT_KIND(pt->type) == NB_PARTS ) {
		INT	w = width(s, n, PD_GAP), room = ( r->right - r->left ) - 6;

		return ( r->right - 5 ) - ( ( w < room ) ? w : room );
	}
	return r->left + 3;
}

LOCAL INT tb_y( CONST T_DPRECT *r )
{
	return ( r->top + r->bottom + PD_FH ) / 2 - 1;
}

/* The width of the first n bytes of a box's letters: a secret box shows a block for each */
LOCAL INT tb_width( CONST T_WMPART *pt, CONST UB *s, INT n )
{
	if ( WM_PT_KIND(pt->type) == XB_PARTS ) {
		return letters(s, n) * ( PD_FH + PD_GAP );
	}
	return width(s, n, PD_GAP);
}

EXPORT INT pd_tb_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x )
{
	CONST UB *t = WM_PT_TEXT_S(pt);
	INT	n = s_len(t, 0x7FFFFFFF), i = 0, best = 0, bd = 0x7FFFFFFF;
	INT	x0 = tb_x(pt, r, t, n);

	for ( ;; ) {
		INT	d = x - ( x0 + tb_width(pt, t, i) );

		if ( d < 0 ) d = -d;
		if ( d <= bd ) {
			bd = d;
			best = i;
		}
		if ( i >= n ) {
			break;
		}
		i += u8len(t + i);
	}
	return best;
}

/*
 * A text box, a secret one or a number box: its ground the white of a
 * part being worked while it has the keys and the pale grey otherwise,
 * its frame sunken; the letters a sixteenth apart three in from the
 * left, a number ending five short of the right, a secret box a
 * half-tone block for each letter. While a conversion is under way its
 * letters stand at the caret: framed clause by clause while they are
 * read, and once converted the whole run framed with the clause worked
 * on turned over. The letters chosen are turned over from a line above
 * them to two below; the caret is a line of the letters' height.
 */
LOCAL void draw_box( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	INT		gid = c->gid, kind = WM_PT_KIND(pt->type);
	BOOL		off = ( pt->type & ( P_DISABLE | P_INACT ) ) != 0;
	UW		fg = wm_look(off ? LK_INACTPARTSCOL : LK_ACTPARTSCOL);
	UB		numb[16];
	CONST UB	*s = WM_PT_TEXT_S(pt);
	INT		n, x, y = tb_y(r), cx, caret;
	T_DPRECT	in, was;

	if ( kind == NB_PARTS ) {
		n = num_text(pt->value, numb, sizeof(numb));
		s = numb;
	} else {
		n = s_len(s, 0x7FFFFFFF);
	}
	pfill(gid, r->left, r->top, r->right, r->bottom,
	      ( c->focus && !( pt->type & P_INACT ) ) ? LK_ACTPARTS : LK_INACTPARTS);
	box_frame(gid, pt, r);
	box_inside(pt, r, &in);
	clip_in(gid, &in, &was);
	x = tb_x(pt, r, s, n);
	caret = ( kind == NB_PARTS ) ? n : pt->caret;
	if ( caret > n ) caret = n;
	if ( caret < 0 ) caret = n;

	if ( kind == XB_PARTS ) {
		INT	k, m = letters(s, n), step = PD_FH + PD_GAP;

		for ( k = 0; k < m; k++ ) {
			T_DPRECT	q;

			rc(&q, x + k * step + 1, y - PD_FH + 2, x + k * step + PD_FH - 1, y);
			half_fill(gid, &q, fg, FALSE);
		}
	} else if ( c->conv != NULL && c->conv->ncl > 0 ) {
		T_PDCONV	*cv = c->conv;
		INT		i, x0, x1 = 0, x2 = 0;

		if ( caret > 0 ) {
			x += text(gid, x, y, s, caret, PD_GAP, fg) ;
		}
		x0 = x;
		for ( i = 0; i < cv->ncl; i++ ) {
			INT	a = cv->cl[i], b = cv->cl[i + 1], w;

			if ( b <= a ) continue;
			if ( i == cv->clause ) x1 = x;
			w = text(gid, x, y, cv->text + a, b - a, PD_GAP, fg);
			if ( cv->clause < 0 ) {
				/* being read: each clause in a frame of its own */
				cfill(gid, x - 1, y - PD_FH, x + w, y - PD_FH + 1, dark());
				cfill(gid, x - 1, y + 1, x + w, y + 2, dark());
				cfill(gid, x - 1, y - PD_FH, x, y + 2, dark());
				cfill(gid, x + w - 1, y - PD_FH, x + w, y + 2, dark());
			}
			x += w;
			if ( i == cv->clause ) x2 = x;
		}
		if ( cv->clause >= 0 ) {
			T_DPRECT	q;

			cfill(gid, x0 - 1, y - PD_FH, x, y - PD_FH + 1, dark());
			cfill(gid, x0 - 1, y + 1, x, y + 2, dark());
			cfill(gid, x0 - 1, y - PD_FH, x0, y + 2, dark());
			cfill(gid, x - 1, y - PD_FH, x, y + 2, dark());
			rc(&q, x1, y - PD_FH + 1, x2 - 1, y + 1);
			xor_rect(gid, &q);
		}
		if ( n > caret ) {
			(void)text(gid, x, y, s + caret, n - caret, PD_GAP, fg);
		}
	} else if ( n > 0 ) {
		(void)text(gid, x, y, s, n, PD_GAP, fg);
	}

	/* the letters chosen, and the caret */
	if ( c->focus && !off && ( c->conv == NULL || c->conv->ncl == 0 ) ) {
		INT	sel = ( kind == TB_PARTS || kind == XB_PARTS ) ? pt->sb_at : -1;

		cx = x + tb_width(pt, s, caret);
		if ( kind == NB_PARTS ) {
			cx = tb_x(pt, r, s, n) + tb_width(pt, s, n);
		}
		if ( sel >= 0 && sel != caret && sel <= n ) {
			INT		xs = tb_x(pt, r, s, n) + tb_width(pt, s, sel);
			T_DPRECT	q;

			rc(&q, ( xs < cx ) ? xs : cx, y - PD_FH - 1, ( xs < cx ) ? cx + 1 : xs + 1, y + 2);
			xor_rect(gid, &q);
		} else if ( c->caret ) {
			dp_line(gid, cx, y - PD_FH + 1, cx, y + 1, fg);
		}
	}
	clip_back(gid, &was);
}

/* ---------------------------------------------------------------- fields along a line */

/*
 * The pieces of a box of fields, laid out along the line: the fields
 * in their order, each as wide as its letters; the words between, as
 * wide as they are. Where each starts is measured from the box's left
 * less three. There are as many as the label has runs of hashes and of
 * words between them: sb_items lays them in a table of its own (Kfree
 * it), and works out the fields' widths and how many there are, the
 * table of fields given room for them. NULL with *p_n 0 when there is
 * not the memory: the box then shows its frame alone.
 */
typedef struct {
	INT	field;			/* the field's number, or -1 for words */
	INT	at, n;			/* words: where in the label, how many bytes */
	INT	chars;			/* a field: how many letters wide */
	INT	dx, w;
} SBITEM;

LOCAL SBITEM *sb_items( T_WMPART *pt, INT *p_n )
{
	INT		i = 0, k = 0, f = 0, x = 0, room = 1, nf = 0;
	INT		digit = width((CONST UB *)"0", 1, 0);
	CONST UB	*s = WM_PT_LABEL_S(pt);
	SBITEM		*it;
	T_WMSBF		*sb;

	*p_n = 0;
	/* the pieces counted: a hash after anything else starts a field, anything else after a hash words */
	for ( i = 0; s[i] != 0; i++ ) {
		if ( i == 0 || ( s[i] == '#' ) != ( s[i - 1] == '#' ) ) {
			room++;
			if ( s[i] == '#' ) nf++;
		}
	}
	it = (SBITEM *)Kmalloc(sizeof(SBITEM) * (SZ)room);
	sb = ( nf > 0 ) ? wm_part_sb_room(pt, nf) : WM_PT_SB(pt);
	if ( it == NULL || ( nf > 0 && sb == NULL ) ) {
		if ( it != NULL ) Kfree(it);
		return NULL;
	}
	s = WM_PT_LABEL_S(pt);		/* the table may have made the long words: the label read again */
	i = 0;
	while ( s[i] != 0 && k < room ) {
		if ( s[i] == '#' ) {
			INT	run = 0;

			while ( s[i] == '#' ) {
				run++;
				i++;
			}
			it[k].field = f;
			it[k].chars = run;
			it[k].dx = x;
			/* a field of numbers as wide as its digits, of names as its letters */
			it[k].w = run * ( ( sb[f].f & SBF_NAMES ) ? PD_FH : digit );
			sb[f].w = run;
			x += it[k].w;
			k++;
			f++;
			continue;
		}
		it[k].field = -1;
		it[k].at = i;
		while ( s[i] != 0 && s[i] != '#' ) {
			i += u8len(s + i);
		}
		it[k].n = i - it[k].at;
		it[k].dx = x;
		it[k].w = width(s + it[k].at, it[k].n, 0);
		x += it[k].w;
		k++;
	}
	pt->sb_n = f;
	*p_n = k;
	return it;
}

LOCAL INT sb_ymar( CONST T_DPRECT *r )
{
	return ( ( r->bottom - r->top ) - PD_FH - 2 ) / 2 + 2;
}

/* A field's letters: its number, with noughts to its width when asked, or its name */
LOCAL INT sb_text( CONST T_WMPART *pt, INT f, INT chars, UB *out, INT max )
{
	CONST T_WMSBF *sb = WM_PT_SB(pt);
	INT	v = sb[f].v, n;

	out[0] = 0;
	if ( pt->type & P_BLANK ) {
		return 0;
	}
	if ( sb[f].f & SBF_NAMES ) {
		CONST UB *nm = pd_name_at(pt, sb[f].pool, v);

		n = s_len(nm, max - 1);
		if ( n > 0 ) {
			knl_memcpy(out, nm, n);
		}
		out[n] = 0;
		return n;
	}
	n = num_text(v, out, max);
	if ( ( ( pt->type & P_ZERO ) || ( sb[f].f & SBF_ZERO ) ) && n < chars && chars < max - 1 ) {
		INT	z = chars - n, j;

		for ( j = n; j >= 0; j-- ) out[j + z] = out[j];
		for ( j = 0; j < z; j++ ) out[j] = '0';
		n = chars;
	}
	return n;
}

EXPORT INT pd_sb_at( T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y, INT *p_half )
{
	INT	k, n, best = -1, hit = -1;
	SBITEM	*it = sb_items(pt, &n);
	INT	ybot = r->bottom - sb_ymar(r) + 1;

	*p_half = 0;
	for ( k = 0; k < n; k++ ) {
		INT	x0 = r->left + 3 + it[k].dx, xr = x0 + it[k].w + 1;

		if ( it[k].field < 0 ) {
			continue;
		}
		if ( best < 0 || x >= x0 ) {
			best = it[k].field;
		}
		if ( x >= x0 && x < xr ) {
			if ( it[k].field == pt->sb_at && y >= ybot ) {
				*p_half = ( x < ( x0 + ( x0 + it[k].w ) + 1 ) / 2 ) ? -2 : -1;
			}
			hit = it[k].field;
			break;
		}
	}
	if ( it != NULL ) Kfree(it);
	return ( hit >= 0 ) ? hit : best;
}

/*
 * Fields along a line: a sunken box on the pale ground, and in it the
 * pieces from three in -- a number set against the right of its field
 * unless it asks for the left, a name, or the words between. The field
 * being worked, while the box has the keys, stands on white with two
 * triangles under it: the left one points down and steps it down, the
 * right one points up and steps it up, and the half being pressed is
 * turned over.
 */
LOCAL void draw_serial( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	INT		gid = c->gid, k, n;
	SBITEM		*it;
	CONST UB	*lab;
	BOOL		off = ( pt->type & ( P_DISABLE | P_INACT ) ) != 0;
	UW		fg = wm_look(off ? LK_INACTPARTSCOL : LK_ACTPARTSCOL);
	INT		fr = ( pt->type & P_NOFRAME ) ? 0 : ( pt->type & P_EMPHAS ) ? 3 : 1;
	INT		top = r->top + fr, bot = r->bottom - fr;
	INT		base = r->bottom - sb_ymar(r), ybot = base + 1;
	T_DPRECT	in, was;
	UB		buf[WM_LABEL_MAX];

	it = sb_items(pt, &n);
	lab = WM_PT_LABEL_S(pt);
	pfill(gid, r->left, r->top, r->right, r->bottom, LK_INACTPARTS);
	box_frame(gid, pt, r);
	box_inside(pt, r, &in);
	clip_in(gid, &in, &was);
	for ( k = 0; k < n; k++ ) {
		INT	x0 = r->left + 3 + it[k].dx, xr = x0 + it[k].w + 1;

		if ( it[k].field < 0 ) {
			(void)text(gid, x0, base, lab + it[k].at, it[k].n, 0, fg);
			continue;
		}
		if ( c->focus && !off && it[k].field == pt->sb_at ) {
			INT		mid = ( x0 + ( x0 + it[k].w ) + 1 ) / 2;
			T_DPRECT	q;

			pfill(gid, x0, ybot - PD_FH, xr, ybot, LK_ACTPARTS);
			tri(gid, LK_PEMPHAS, x0, ybot, ( x0 + mid ) / 2, bot - 1, mid - 1, ybot);
			if ( c->held == -2 ) {
				rc(&q, x0, ybot, mid, bot);
				xor_rect(gid, &q);
			}
			tri(gid, LK_PEMPHAS, mid, bot - 1, ( xr + mid ) / 2, ybot, xr - 1, bot - 1);
			if ( c->held == -1 ) {
				rc(&q, mid, ybot, xr, bot);
				xor_rect(gid, &q);
			}
		}
		{
			INT	f = it[k].field, m = sb_text(pt, f, it[k].chars, buf, sizeof(buf));
			INT	x = x0;

			if ( m <= 0 ) {
				continue;
			}
			if ( !( WM_PT_SB(pt)[f].f & ( SBF_NAMES | SBF_LEFT ) ) ) {
				INT	tw = width(buf, m, 0);

				if ( xr - 1 - tw > x0 ) {
					x = xr - 1 - tw;
				}
			}
			(void)text(gid, x, base, buf, m, 0, fg);
		}
	}
	(void)top;
	clip_back(gid, &was);
	if ( it != NULL ) Kfree(it);
}

/* ---------------------------------------------------------------- tags */

typedef struct {
	INT		num;		/* the tag's number */
	INT		sub;		/* -1 an upper tag with a lower row, 0 an upper tag
					   alone, above nought a lower tag: its upper tag's
					   place + 1 */
	INT		row;		/* which upper tag with a lower row (its field's v), -1 */
	CONST UB	*name;
	T_DPRECT	r;		/* the letters' box */
} PDTAG;

/*
 * The tags laid out from their names. Along each row a tag starts four
 * after where the last one's room ended; its box is as wide as its
 * name and four more, and the next one's room starts three after it.
 * The upper row stands three above the sheet, the letters' height tall;
 * the lower row three above a line the letters' height and ten below
 * the sheet's head, starting again from the sheet's left.
 */
/*
 * The tags of a column (P_DOWN) laid out: the same tags turned on their
 * side. Each stands four below where the last one's room ended, the
 * letters' height tall with seven more round them, and its letters' box
 * ends three left of the sheet; every box is as wide as the widest name.
 */
LOCAL INT tag_column( CONST T_WMPART *pt, PDTAG *t )
{
	INT	i, wide = 0, w, y = pt->inner.top;

	for ( i = 0; i < pt->count; i++ ) {
		CONST UB	*s = pd_name(pt, i);

		if ( s == NULL ) {
			break;
		}
		if ( IS_PLUS(s) || IS_AT(s) ) {
			s += 3;
		}
		t[i].num = i + 1;
		t[i].sub = 0;
		t[i].row = -1;
		t[i].name = s;
		w = width(s, -1, 0);
		if ( w > wide ) wide = w;
	}
	for ( w = 0; w < i; w++ ) {
		t[w].r.right = pt->inner.left - 3;
		t[w].r.left = t[w].r.right - wide - 4;
		y += 4;
		t[w].r.top = y;
		y += PD_FH;
		t[w].r.bottom = y;
		y += 3 + 3;
	}
	return i;
}

LOCAL INT tag_layout( CONST T_WMPART *pt, PDTAG *t )
{
	INT	i = 0, k, num = 1, x = pt->inner.left, saved = -1, grp = 0, nrow = 0, row = -1;
	INT	top2 = pt->inner.top + PD_FH + 10;

	if ( ( pt->type & P_DOWN ) != 0 ) {
		return tag_column(pt, t);
	}
	for ( k = 0; k < pt->count && i < pt->count; k++ ) {
		CONST UB	*s = pd_name(pt, k);
		INT		parent = -1;

		if ( s == NULL ) {
			break;
		}
		if ( IS_PLUS(s) ) {
			s += 3;
		} else {
			if ( saved > 0 ) {
				x = saved;
				saved = -1;
			}
			grp = 0;
			row = -1;
			if ( IS_AT(s) ) {
				s += 3;
				grp = -1;
			}
		}
		for ( ;; ) {
			t[i].num = num;
			t[i].sub = grp;
			t[i].row = row;
			t[i].name = s;
			x += 4;
			t[i].r.left = x;
			x += width(s, -1, 0) + 4;
			t[i].r.right = x;
			x += 3;
			t[i].r.bottom = ( ( grp > 0 ) ? top2 : pt->inner.top ) - 3;
			t[i].r.top = t[i].r.bottom - PD_FH;
			if ( grp >= 0 || i + 1 >= pt->count || k + 1 >= pt->count ) {
				i++;
				break;
			}
			/* an upper tag with a lower row: the name after it is that row's first */
			parent = i;
			t[i].row = nrow;
			row = nrow++;
			i++;
			k++;
			s = pd_name(pt, k);
			if ( s == NULL ) {
				break;
			}
			grp = parent + 1;
			saved = x;
			x = pt->inner.left;
		}
		num++;
	}
	/* an upper tag with a lower row stands for the tag last shown in it */
	for ( k = 0; k < i; k++ ) {
		if ( t[k].sub < 0 && t[k].row >= 0 && t[k].row < WM_PT_SBROOM(pt) && WM_PT_SB(pt)[t[k].row].v > 0 ) {
			t[k].num = WM_PT_SB(pt)[t[k].row].v;
		}
	}
	return i;
}

/*
 * The tags laid out, in a table as large as the part has names (a tag
 * is one of them), to be Kfree'd: NULL with *p_n nought when it has none
 * or there is not the memory -- the tags then are not drawn or worked,
 * and no tag stands for another.
 */
LOCAL PDTAG *tags( CONST T_WMPART *pt, INT *p_n )
{
	PDTAG	*t;

	*p_n = 0;
	if ( pt->count <= 0 ) {
		return NULL;
	}
	t = (PDTAG *)Kmalloc(sizeof(PDTAG) * (SZ)pt->count);
	if ( t != NULL ) {
		*p_n = tag_layout(pt, t);
	}
	return t;
}

LOCAL BOOL tag_off( CONST T_WMPART *pt, INT num )
{
	return pd_name_off(pt, num);
}

/*
 * One tag, over the sheet B it belongs to. The shape is worked out along
 * the row of tags and across it, toward the sheet: along runs left to
 * right in a row over the sheet and top to bottom in a column beside it
 * (P_DOWN), so that a column's tags are a row's turned on their side,
 * lit from the same corner.
 */
#define TAG_AT(i, al, ac)	( down ? ( p[i].x = (ac), p[i].y = (al) ) : ( p[i].x = (al), p[i].y = (ac) ) )

LOCAL void draw_tag( INT gid, CONST T_WMPART *pt, CONST PDTAG *e, CONST T_DPRECT *B, BOOL shown )
{
	BOOL		down = (BOOL)( ( pt->type & P_DOWN ) != 0 );
	INT		a, b, cc;		/* the tag's start and end along, its head across */
	INT		L, T, R, Bt;		/* the sheet: start and end along, its edge and far side across */
	T_DPPOINT	p[11];
	T_DPPAT		in, blk, wht;
	T_FNMET		met;
	INT		x, y;

	if ( down ) {
		a = e->r.top - 4;   b = e->r.left - 4;  cc = e->r.bottom + 3;
		L = B->top;  T = B->left;  R = B->bottom;  Bt = B->right;
	} else {
		a = e->r.left - 4;  b = e->r.top - 4;   cc = e->r.right + 3;
		L = B->left;  T = B->top;  R = B->right;  Bt = B->bottom;
	}
	wm_look_pat(LK_PNLGROUND, &in);
	dp_pat_colour(&blk, BLACK);
	dp_pat_colour(&wht, WHITE);
	if ( shown ) {
		TAG_AT(0, L, Bt - 1);
		TAG_AT(1, L, T);
		TAG_AT(2, a, T);
		TAG_AT(3, a, b + 4);
		TAG_AT(4, a + 4, b);
		TAG_AT(5, cc - 4, b);
		TAG_AT(6, cc, b + 4);
		TAG_AT(7, cc, T);
		TAG_AT(8, R - 1, T);
		TAG_AT(9, R - 1, Bt - 1);
		TAG_AT(10, L, Bt - 1);
		dp_fill_poly(gid, p, 11, DP_POLY_ODD, &in);
		dp_draw_poly(gid, p, 11, FALSE, 1, DP_LINE_SOLID, &blk);
		TAG_AT(0, R - 2, T + 1);
		TAG_AT(1, R - 2, Bt - 2);
		TAG_AT(2, L + 1, Bt - 2);
		dp_draw_poly(gid, p, 3, FALSE, 1, DP_LINE_SOLID, &blk);
		TAG_AT(0, L + 1, Bt - 2);
		TAG_AT(1, L + 1, T + 1);
		TAG_AT(2, a + 1, T + 1);
		TAG_AT(3, a + 1, b + 4);
		TAG_AT(4, a + 4, b + 1);
		TAG_AT(5, cc - 4, b + 1);
		TAG_AT(6, cc - 1, b + 4);
		TAG_AT(7, cc - 1, T + 1);
		TAG_AT(8, R - 3, T + 1);
		dp_draw_poly(gid, p, 9, FALSE, 1, DP_LINE_SOLID, &wht);
	} else {
		TAG_AT(0, a, T - 1);
		TAG_AT(1, a, b + 4);
		TAG_AT(2, a + 4, b);
		TAG_AT(3, cc - 4, b);
		TAG_AT(4, cc, b + 4);
		TAG_AT(5, cc, T - 1);
		dp_fill_poly(gid, p, 6, DP_POLY_ODD, &in);
		dp_draw_poly(gid, p, 6, FALSE, 1, DP_LINE_SOLID, &blk);
		TAG_AT(0, a + 1, T - 1);
		TAG_AT(1, a + 1, b + 4);
		TAG_AT(2, a + 4, b + 1);
		TAG_AT(3, cc - 4, b + 1);
		dp_draw_poly(gid, p, 4, FALSE, 1, DP_LINE_SOLID, &wht);
	}
	TAG_AT(0, cc - 4, b + 1);
	TAG_AT(1, cc - 1, b + 4);
	TAG_AT(2, cc - 1, T);
	dp_draw_poly(gid, p, 3, FALSE, 1, DP_LINE_SOLID, &blk);

	/* the name: white a pixel down and to the right, then black or grey */
	(void)face(&met);
	if ( down ) {
		/* from the tag's cut head, in the middle of it from top to bottom */
		x = b + 6;
		y = ( a + cc + met.ascent - met.descent ) / 2;
	} else {
		/* in the middle of the tag, from its cut head to the sheet's edge */
		x = a + 6;
		y = ( b + T + met.ascent - met.descent ) / 2;
	}
	(void)text(gid, x + 1, y + 1, e->name, -1, 0, WHITE);
	(void)text(gid, x, y, e->name, -1, 0, tag_off(pt, e->num) ? GREY : BLACK);
}

#undef TAG_AT

/*
 * A panel of tags: the frame round the sheet as wide as the widest of
 * its sides, the ground above the sheet in the frame's pattern, then
 * the upper row -- the tag shown joined to the sheet, which it fills
 * with the panels' ground -- and, under an upper tag shown that has
 * one, its lower row over the sheet's lower part.
 */
LOCAL void draw_tags( T_WMPART *pt, CONST T_DPRECT *F, T_PDCTX *c )
{
	INT		gid = c->gid, n, k, w, lower = -1;
	INT		ox = F->left - pt->r.left, oy = F->top - pt->r.top;
	PDTAG		*t;
	T_DPRECT	I = pt->inner, I2, top;
	T_DPPAT		fr;

	/*
	 * the tags and the sheet are laid out in the panel's coordinates, as
	 * the definition has them; F is in the work area's: moved as far as
	 * the panel stands from the work area's corner
	 */
	t = tags(pt, &n);
	for ( k = 0; k < n; k++ ) {
		t[k].r.left += ox;  t[k].r.right += ox;
		t[k].r.top += oy;   t[k].r.bottom += oy;
	}
	I.left += ox;  I.right += ox;
	I.top += oy;   I.bottom += oy;
	I2 = I;
	I2.top += PD_FH + 10;
	/* the frame as wide as the widest of the sides the tags do not stand on */
	if ( ( pt->type & P_DOWN ) != 0 ) {
		w = I.top - F->top;
	} else {
		w = I.left - F->left;
	}
	if ( F->right - I.right > w ) w = F->right - I.right;
	if ( F->bottom - I.bottom > w ) w = F->bottom - I.bottom;
	wm_look_pat(LK_ACTFRAME, &fr);
	if ( w > 0 ) {
		dp_frame_rect_pat(gid, F, &fr, w);
	}
	top = *F;
	if ( ( pt->type & P_DOWN ) != 0 ) {
		top.right = I.left;
	} else {
		top.bottom = I.top;
	}
	dp_fill_rect_pat(gid, &top, &fr);
	for ( k = 0; k < n; k++ ) {
		if ( t[k].name == NULL || t[k].sub > 0 ) {
			continue;
		}
		draw_tag(gid, pt, &t[k], &I, (BOOL)( t[k].num == pt->value ));
		if ( t[k].num == pt->value && t[k].sub < 0 ) {
			lower = k;
		}
	}
	for ( k = lower + 1; lower >= 0 && k < n && t[k].sub > 0; k++ ) {
		draw_tag(gid, pt, &t[k], &I2, (BOOL)( t[k].num == pt->value ));
	}
	if ( c->held_at > 0 ) {
		for ( k = 0; k < n; k++ ) {
			if ( t[k].num == c->held_at && ( t[k].sub <= 0 || ( lower >= 0 && t[k].sub == lower + 1 ) ) ) {
				pd_tag_turn(gid, &t[k].r);
				break;
			}
		}
	}
	if ( t != NULL ) Kfree(t);
}

EXPORT void pd_tag_turn( INT gid, CONST T_DPRECT *tab )
{
	T_DPRECT	q = *tab;

	q.bottom++;
	xor_rect(gid, &q);
}

/*
 * The tag under a point: of the upper row, or of the lower row of the
 * upper tag shown; none that cannot be chosen.
 */
EXPORT INT pd_tag_at( T_WMPART *pt, INT x, INT y, T_DPRECT *p_tab )
{
	INT	n, k, at = 0;
	PDTAG	*t = tags(pt, &n);

	for ( k = 0; k < n; k++ ) {
		if ( t[k].name == NULL ) {
			continue;
		}
		if ( t[k].sub > 0 && t[t[k].sub - 1].num != pt->value ) {
			continue;		/* a lower row not shown */
		}
		if ( x >= t[k].r.left && x < t[k].r.right && y >= t[k].r.top && y < t[k].r.bottom ) {
			if ( !tag_off(pt, t[k].num) ) {
				if ( p_tab != NULL ) {
					*p_tab = t[k].r;
				}
				at = t[k].num;
			}
			break;
		}
	}
	if ( t != NULL ) Kfree(t);
	return at;
}

/*
 * The tags that can be seen: of the upper row, and of the lower row of
 * the upper tag shown, as pd_tag_at finds them, at most max; frame is
 * each one as drawn (the box of its name widened to the outline)
 */
EXPORT INT pd_tag_list( T_WMPART *pt, INT *num, T_DPRECT *r, T_DPRECT *frame, BOOL *off, INT max )
{
	INT	n, k, m = 0;
	PDTAG	*t = tags(pt, &n);
	BOOL	down = (BOOL)( ( pt->type & P_DOWN ) != 0 );

	for ( k = 0; k < n && m < max; k++ ) {
		if ( t[k].name == NULL ) {
			continue;
		}
		if ( t[k].sub > 0 && t[t[k].sub - 1].num != pt->value ) {
			continue;		/* a lower row not shown */
		}
		num[m] = t[k].num;
		r[m] = t[k].r;
		/* the frame draw_tag outlines: 4 dots beyond the name's box along and across its head, 3 on the sheet's side */
		frame[m] = t[k].r;
		if ( down ) {
			frame[m].left -= 4;  frame[m].top -= 4;  frame[m].right += 3;  frame[m].bottom += 4;
		} else {
			frame[m].left -= 4;  frame[m].top -= 4;  frame[m].right += 4;  frame[m].bottom += 3;
		}
		off[m] = tag_off(pt, t[k].num);
		m++;
	}
	if ( t != NULL ) Kfree(t);
	return m;
}

/*
 * The sheet the parts of the tag shown stand on: the sheet of the panel
 * of tags, below the lower row when the upper tag shown has one.
 */
EXPORT void pd_tag_sheet( T_WMPART *pt, T_DPRECT *out )
{
	INT	n, k;
	PDTAG	*t = tags(pt, &n);

	*out = pt->inner;
	for ( k = 0; k < n; k++ ) {
		if ( t[k].name != NULL && t[k].sub < 0 && t[k].num == pt->value ) {
			out->top += PD_FH + 10;
			break;
		}
	}
	if ( t != NULL ) Kfree(t);
}

/*
 * A tag shown. A lower tag becomes the one its upper tag stands for;
 * the answer is the tag, or 0 when it was the one shown already.
 */
EXPORT INT pd_tag_show( T_WMPART *pt, INT num )
{
	INT	n, k, res = E_PAR;
	PDTAG	*t = tags(pt, &n);

	for ( k = 0; k < n; k++ ) {
		if ( t[k].num != num || t[k].sub < 0 || t[k].name == NULL ) {
			continue;
		}
		if ( t[k].sub > 0 ) {
			INT	up = t[k].sub - 1;

			/* kept for the row however many rows there are; without the memory the row starts again at its first */
			T_WMSBF	*sb = ( t[up].row >= 0 ) ? wm_part_sb_room(pt, t[up].row + 1) : NULL;

			if ( sb != NULL ) {
				sb[t[up].row].v = num;
			}
		}
		if ( num == pt->value ) {
			res = 0;
		} else {
			pt->value = num;
			res = num;
		}
		break;
	}
	if ( t != NULL ) Kfree(t);
	return res;
}

/* ---------------------------------------------------------------- candidates */

#define CAND_RH		( PD_FH + 6 )	/* a row of the list */

/* Row k of a list: its number, a stop, then the name; how many bytes, at most PD_CONV_TEXT + 2 */
LOCAL INT cand_label( INT k, CONST UB *s, UB *row )
{
	INT	n = s_len(s, PD_CONV_TEXT);

	row[0] = (UB)( '1' + k );
	row[1] = '.';
	knl_memcpy(row + 2, s, n);
	return n + 2;
}

/*
 * How wide the widest row of n names is, and how many rows the list
 * keeps: the names of the page, or as many as a page holds when there
 * are more of them than the page shows, so that the list keeps its
 * height as its pages are turned.
 */
LOCAL INT cand_measure( CONST UB *names, INT n, INT total, INT *p_rows )
{
	UB	row[PD_CONV_TEXT + 8];
	INT	k, w = 0, len, rows;

	for ( k = 0; k < n && k < PD_CAND_ROWS; k++ ) {
		len = cand_label(k, names, row);
		if ( width(row, len, 0) > w ) w = width(row, len, 0);
		names += len - 2 + 1;
	}
	rows = k;
	if ( total > rows ) rows = ( total < PD_CAND_ROWS ) ? total : PD_CAND_ROWS;
	*p_rows = rows;
	return w;
}

/* The rows of n names from (left, top) to right, the one chosen turned over */
LOCAL void cand_rows( INT gid, INT left, INT top, INT right, CONST UB *names, INT n, INT chosen )
{
	UB		row[PD_CONV_TEXT + 8];
	INT		k, len, y, base;
	T_DPRECT	q;

	for ( k = 0; k < n && k < PD_CAND_ROWS; k++ ) {
		BOOL	sel = (BOOL)( k == chosen );

		len = cand_label(k, names, row);
		y = top + k * CAND_RH;
		base = y + ( CAND_RH + PD_FH ) / 2 - 2;
		rc(&q, left, y, right, y + CAND_RH);
		if ( sel ) {
			dp_fill_rect(gid, &q, wm_look(LK_ACTPARTSCOL));
		}
		(void)text(gid, left + 5, base, row, len, 0, sel ? WHITE : wm_look(LK_ACTPARTSCOL));
		names += len - 2 + 1;
	}
}

/*
 * The foot of a list in a window of its own: a row under the names with
 * the page marks (a triangle up for the page before, one down for the
 * page after) at its left, each in the parts' ink or, with no page that
 * way, in the ink of a part that cannot be worked; and at its right
 * which of all the chosen one is, "3 / 10"
 */
#define CAND_MARK	16		/* the room of a page mark */

/* "3 / 10": the number among all of the one chosen (from 1), and how many there are */
LOCAL INT cand_count( INT n, INT chosen, INT first, INT total, UB *b )
{
	UB	t[12];
	INT	k = 0, v, m, i;

	if ( first < 1 || total < n ) {
		first = 1;
		total = n;
	}
	for ( i = 0; i < 2; i++ ) {
		v = ( i == 0 ) ? first + ( ( chosen >= 0 ) ? chosen : 0 ) : total;
		m = 0;
		do {
			t[m++] = (UB)( '0' + v % 10 );
			v /= 10;
		} while ( v > 0 && m < 11 );
		while ( m > 0 ) b[k++] = t[--m];
		if ( i == 0 ) {
			b[k++] = ' ';  b[k++] = '/';  b[k++] = ' ';
		}
	}
	b[k] = 0;
	return k;
}

EXPORT void pd_cand_size( CONST UB *names, INT n, INT total, INT *p_w, INT *p_h )
{
	UB	b[32];
	INT	rows, w = cand_measure(names, n, total, &rows), len, fw;

	len = cand_count(n, n - 1, ( total > n ) ? total - n + 1 : 1, total, b);
	fw = 2 * CAND_MARK + 8 + width(b, len, 0);
	if ( fw > w ) w = fw;
	*p_w = w + 12;
	*p_h = ( rows + 1 ) * CAND_RH + 2;
}

/* The page marks' places in the foot from the top foot: the one before at the left, after it the one after */
LOCAL void cand_marks( INT foot, T_DPRECT *up, T_DPRECT *down )
{
	rc(up, 4, foot, 4 + CAND_MARK, foot + CAND_RH);
	rc(down, 4 + CAND_MARK, foot, 4 + 2 * CAND_MARK, foot + CAND_RH);
}

EXPORT void pd_cand_draw( INT gid, INT w, INT h, CONST UB *names, INT n, INT chosen, INT first, INT total )
{
	T_DPRECT	all, up, down;
	UB		b[32];
	INT		foot = h - 1 - CAND_RH, len, cx, cy;
	BOOL		before, after;

	rc(&all, 0, 0, w, h);
	dp_fill_rect(gid, &all, WHITE);
	cand_rows(gid, 0, 1, w, names, n, chosen);
	dp_line(gid, 0, foot - 1, w - 1, foot - 1, dark());
	before = (BOOL)( first > 1 && total > n );
	after = (BOOL)( first >= 1 && first + n - 1 < total );
	cand_marks(foot, &up, &down);
	cx = ( up.left + up.right ) / 2;
	cy = ( up.top + up.bottom ) / 2;
	tri(gid, before ? LK_ACTPARTSCOL : LK_INACTPARTSCOL, cx, cy - 5, cx - 6, cy + 5, cx + 6, cy + 5);
	cx = ( down.left + down.right ) / 2;
	tri(gid, after ? LK_ACTPARTSCOL : LK_INACTPARTSCOL, cx, cy + 5, cx - 6, cy - 5, cx + 6, cy - 5);
	len = cand_count(n, chosen, first, total, b);
	(void)text(gid, w - 6 - width(b, len, 0), foot + ( CAND_RH + PD_FH ) / 2 - 2, b, len, 0,
		   wm_look(LK_ACTPARTSCOL));
}

EXPORT INT pd_cand_row( INT x, INT y, INT w, INT h, INT n )
{
	T_DPRECT	up, down;
	INT		k = ( y - 1 ) / CAND_RH, foot = h - 1 - CAND_RH;

	if ( x < 0 || x >= w || y < 1 || y >= h ) {
		return PD_CAND_NONE;
	}
	if ( y >= foot ) {
		cand_marks(foot, &up, &down);
		if ( x >= up.left && x < up.right ) return PD_CAND_PREV;
		if ( x >= down.left && x < down.right ) return PD_CAND_NEXT;
		return PD_CAND_NONE;
	}
	return ( k >= 0 && k < n && k < PD_CAND_ROWS ) ? k : PD_CAND_NONE;
}

/* ---------------------------------------------------------------- one part */

/* A switch: its body, a ring when it answers, then its name or names */
LOCAL void draw_switch( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	INT		gid = c->gid, kind = WM_PT_KIND(pt->type);
	BOOL		off = ( pt->type & P_DISABLE ) != 0;
	T_DPRECT	e;
	T_DPPAT		pat;

	if ( kind == WS_PARTS && pt->count == 0 ) {
		/* a choice of a group: the first draws the box round them all */
		if ( c->first ) {
			T_DPRECT	g = c->group;

			g.left -= 4;  g.top -= 4;  g.right += 4;  g.bottom += 4;
			if ( pt->type & P_NOFRAME ) {
				wm_look_pat(LK_INACTPARTS, &pat);
				dp_fill_round(gid, &g, RAD, RAD, &pat);
			} else {
				rrc_raised(gid, &g, LK_INACTPARTS);
			}
		}
		name_in(gid, r, r, WM_PT_LABEL_S(pt), pt->value != 0 ? 1 : 0, off || ( pt->type & P_INACT ),
			(BOOL)( c->held != 0 ), 0, (BOOL)( ( pt->type & P_NOW ) != 0 ), LK_INACTPARTS, NULL);
		return;
	}
	if ( pt->type & P_NOFRAME ) {
		wm_look_pat(LK_INACTPARTS, &pat);
		dp_fill_round(gid, r, RAD, RAD, &pat);
	} else {
		rrc_raised(gid, r, LK_INACTPARTS);
	}
	if ( kind != WS_PARTS && ( pt->type & P_EMPHAS ) ) {
		rc(&e, r->left + 2, r->top + 2, r->right - 2, r->bottom - 2);
		wm_look_pat(LK_PEMPHAS, &pat);
		dp_frame_round(gid, &e, 6, 6, 2, &pat);
	}
	switch ( kind ) {
	case AS_PARTS:
		name_in(gid, r, r, WM_PT_LABEL_S(pt), pt->value ? 1 : 0, off, (BOOL)( c->held != 0 ), 0,
			FALSE, LK_INACTPARTS, NULL);
		break;
	case MS_PARTS:
		name_in(gid, r, r, WM_PT_LABEL_S(pt), 0, off, FALSE, -1, FALSE, LK_INACTPARTS, NULL);
		if ( c->held != 0 && !( pt->type & P_NOFRAME ) ) {
			xor_round(gid, r);
		} else if ( c->held != 0 ) {
			xor_rect(gid, r);
		}
		break;
	case WS_PARTS: {
		INT		i;
		CONST UB	*nm = pd_name(pt, 0);

		for ( i = 0; i < pt->count; i++, nm = pd_name_next(pt, nm) ) {
			BOOL		noff = off || pd_name_off(pt, i + 1);

			if ( nm == NULL ) {
				break;
			}
			ws_cell(pt, r, pt->count, i, &e);
			name_in(gid, r, &e, nm, ( pt->value == i + 1 ) ? 1 : 0, noff,
				(BOOL)( c->held_at == i + 1 ), 0, (BOOL)( pt->now == i + 1 ), LK_INACTPARTS, NULL);
			if ( c->held_at == i + 1 ) {
				xor_rect(gid, &e);
			}
		}
		break;
	}
	default:
		break;
	}
}

/*
 * A pop-up: the body of a switch -- a raised box, or only its ground
 * when it has no frame, with the ring inside it when it answers -- and
 * in it the name chosen, after the margin as a selector's names stand
 * but with no lamp, a name with tabs laid in its own columns over the
 * room left of the mark and cut short with "…" where it does not fit.
 * The mark stands in a column at the right the margin and eight wide:
 * a triangle pointing down, three quarters of
 * the margin across and three eighths of it high, in the pattern of the
 * triangles a volume's knob and a field being worked carry. While the
 * part's list is open its frame is turned over, as a push button's is
 * while it is held.
 */
#define POP_MARK	( MARGIN + 8 )

LOCAL void draw_popup( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	INT		gid = c->gid, cx, cy, w = 3 * MARGIN / 4, h = 3 * MARGIN / 8;
	BOOL		off = ( pt->type & ( P_DISABLE | P_INACT ) ) != 0;
	CONST UB	*nm = NULL;
	T_DPRECT	clip, cell, e;
	T_DPPAT		pat;

	if ( pt->value >= 1 && pt->value <= pt->count ) {
		nm = pd_name(pt, pt->value - 1);
	}
	if ( pt->type & P_NOFRAME ) {
		wm_look_pat(LK_INACTPARTS, &pat);
		dp_fill_round(gid, r, RAD, RAD, &pat);
	} else {
		rrc_raised(gid, r, LK_INACTPARTS);
	}
	if ( pt->type & P_EMPHAS ) {
		rc(&e, r->left + 2, r->top + 2, r->right - 2, r->bottom - 2);
		wm_look_pat(LK_PEMPHAS, &pat);
		dp_frame_round(gid, &e, 6, 6, 2, &pat);
	}
	clip = *r;
	clip.right = r->right - POP_MARK;
	cell = *r;
	cell.right = clip.right + COL_END;
	if ( nm != NULL && clip.right > clip.left ) {
		name_in(gid, &clip, &cell, nm, -1, off, FALSE, 0, FALSE, LK_INACTPARTS, NULL);
	}
	cx = r->right - POP_MARK / 2 - 2;
	cy = ( r->top + r->bottom ) / 2;
	tri(gid, LK_PEMPHAS, cx - w / 2, cy - h / 2, cx + w / 2, cy - h / 2, cx, cy + h / 2);
	if ( c->held != 0 ) {
		if ( pt->type & P_NOFRAME ) {
			xor_rect(gid, r);
		} else {
			xor_round(gid, r);
		}
	}
}

/*
 * Words on the panel: from the left of the rectangle on its foot as
 * the base line (P_BASE), or in the middle of it; in the colour of a
 * part's words.
 */
LOCAL void draw_label( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	BOOL		off = ( pt->type & ( P_DISABLE | P_INACT ) ) != 0;
	UW		fg = wm_look(off ? LK_INACTPARTSCOL : LK_ACTPARTSCOL);
	T_FNMET		met;
	T_DPRECT	was;

	(void)face(&met);
	clip_in(c->gid, r, &was);
	if ( pt->type & P_BASE ) {
		(void)text(c->gid, r->left, r->bottom - 4, WM_PT_LABEL_S(pt), -1, 0, fg);
	} else {
		(void)text(c->gid, r->left + 4,
			   r->top + ( r->bottom - r->top + met.ascent - met.descent ) / 2,
			   WM_PT_LABEL_S(pt), -1, 0, fg);
	}
	clip_back(c->gid, &was);
}

EXPORT void pd_part( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c )
{
	ID		fid;
	T_FNSTATE	st;
	BOOL		veil = FALSE;

	fn_hold();
	fid = fn_system();
	if ( fid > 0 ) {
		(void)fn_state_get(fid, &st);
	}
	switch ( WM_PT_KIND(pt->type) ) {
	case TB_PARTS:
	case XB_PARTS:
	case NB_PARTS:
		draw_box(pt, r, c);
		break;
	case SB_PARTS:
		draw_serial(pt, r, c);
		break;
	case AS_PARTS:
	case MS_PARTS:
	case WS_PARTS:
		draw_switch(pt, r, c);
		veil = TRUE;
		break;
	case SS_PARTS:
		draw_scroll(pt, r, c);
		veil = TRUE;
		break;
	case WM_PT_POPUP:
		draw_popup(pt, r, c);
		veil = TRUE;
		break;
	case VL_PARTS:
		draw_volume(pt, r, c);
		break;
	case TG_PARTS:
		draw_tags(pt, r, c);
		break;
	case WM_PT_LABEL:
		draw_label(pt, r, c);
		break;
	case WM_PT_LINE:
		/* a rule one pixel high or wide lies along the rectangle's top or left row, its far
		   edges being outside it; any other rectangle is a line from corner to corner */
		if ( r->bottom - r->top <= 1 ) {
			dp_line(c->gid, r->left, r->top, r->right - 1, r->top, dark());
		} else if ( r->right - r->left <= 1 ) {
			dp_line(c->gid, r->left, r->top, r->left, r->bottom - 1, dark());
		} else {
			dp_line(c->gid, r->left, r->top, r->right, r->bottom, dark());
		}
		break;
	default:
		break;
	}
	/* a switch that cannot be worked is veiled in a half-tone of white */
	if ( veil && ( pt->type & P_DISABLE ) ) {
		half_fill(c->gid, r, WHITE, TRUE);
	}
	/*
	 * A switch or a button chosen with Tab (design 11.34.2): framed inside
	 * its edge in the colour of the parts that take the input, as a
	 * scrolling selector frames the name chosen when it has the keys
	 */
	if ( c->focus && !( pt->type & ( P_DISABLE | P_INACT ) )
	  && ( WM_PT_KIND(pt->type) == AS_PARTS || WM_PT_KIND(pt->type) == MS_PARTS
	    || WM_PT_KIND(pt->type) == WS_PARTS ) && r->right - r->left > 6 && r->bottom - r->top > 6 ) {
		T_DPRECT	f = *r;

		f.left += 2;  f.top += 2;  f.right -= 2;  f.bottom -= 2;
		dp_frame_rect(c->gid, &f, wm_look(LK_ACTPARTSCOL), 1);
	}
	if ( fid > 0 ) {
		(void)fn_state_set(fid, &st);
	}
	fn_release();
}
