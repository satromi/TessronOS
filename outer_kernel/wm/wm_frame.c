/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_frame.c
 *	The windows' frames (design 16.2, 16.5.5): what a frame takes of a
 *	window, its lines, bars and band drawn into the window's pixels, the
 *	window's outline, and what of the frame a place is on
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fn.h>
#include <ts/img.h>
#include <ts/look.h>
#include "wm_int.h"

/*
 * What the frame takes, in pixels. One place, per 16.2.2: the numbers
 * below and the two lengths in the look table are the whole of it.
 *
 * A strip of frame is built the same way on every side: the window's
 * outline, a lit line, the band, a shaded line, and then the line round
 * the work area. Three on the left and top, four on the right and the
 * foot, because the lit lines fall on the first two sides and the
 * shaded ones on the other two.
 */
#define EDGE_L		3
#define EDGE_T		3
#define EDGE_R		4
#define EDGE_B		4
#define GRIP_W		12		/* a side that can be pulled but has no bar */
#define BAR_SMALL	12		/* the bar of a window whose size is fixed */
#define WORK_LEAST	16		/* the least work area a window may be left with */

EXPORT INT		knl_wm_sys_gid = -1;	/* what the frames are drawn through */
/*
 * Held while knl_wm_sys_gid is aimed somewhere and drawn through. The one
 * environment is aimed at a window's pixels for its frame, by whatever
 * task changes that window, with or without knl_wm_mtxid, and at the screen
 * for the pointer by whoever builds the screen: two of them at once
 * would draw one window's frame with the other's target, frame and
 * limits, and write past the end of a window's pixels. Taken after
 * knl_wm_mtxid when both are held.
 */
EXPORT ID		knl_wm_sys_mtxid = 0;

EXPORT void knl_wm_sys_lock( void )
{
	(void)tk_loc_mtx(knl_wm_sys_mtxid, TMO_FEVR);
}

EXPORT void knl_wm_sys_unlock( void )
{
	(void)tk_unl_mtx(knl_wm_sys_mtxid);
}

/* A length out of the look table, or what to use when it holds none */
LOCAL INT look_len( UINT n, INT dflt )
{
	UW	v = wm_look(n);

	return ( v > 0 && v < 0x10000U ) ? (INT)v : dflt;
}

/*
 * How far the work area lies inside the outer rectangle on each side.
 * This and knl_wm_work_of() below are the only places that know what a frame
 * takes; everything that needs a measurement asks one of them.
 *
 * Each strip holds, from the outside in: the window's outline, a lit
 * line, the band, a shaded line, and the line round the work area --
 * four lines and the band. A strip with a scroll bar in it is as wide
 * as the bar and two more; a side of a window whose size can be changed
 * keeps the same width whether or not it carries a bar, because that is
 * where the size is taken hold of. The band along the top is as tall as
 * the name plus eight.
 *
 * A window whose size cannot be changed has narrower strips, and a
 * narrower bar with them: there is nothing to take hold of there.
 */
LOCAL void borders_of( UINT attr, INT *l, INT *t, INT *r, INT *b )
{
	INT	th = look_len(WM_LOOK_TITLE_H, 16);
	INT	bw = look_len(WM_LOOK_BAR_W, 20);
	BOOL	big = ( (attr & WM_ATTR_RESIZE) != 0 );

	if ( (attr & (WM_ATTR_FRAME | WM_ATTR_TITLE)) == 0 ) {
		*l = *t = *r = *b = 0;		/* a window with no frame */
		return;
	}
	if ( big ) {
		*l = 4 + ( ((attr & WM_ATTR_LBAR) != 0) ? bw - 2 : 6 );
		*r = ( ((attr & WM_ATTR_RBAR) != 0) ? bw + 2 : GRIP_W - 2 );
		*b = ( ((attr & WM_ATTR_BBAR) != 0) ? bw + 2 : GRIP_W - 2 );
	} else {
		*l = 4 + ( ((attr & WM_ATTR_LBAR) != 0) ? BAR_SMALL - 2 : 2 );
		*r = ( ((attr & WM_ATTR_RBAR) != 0) ? BAR_SMALL + 2 : 6 );
		*b = ( ((attr & WM_ATTR_BBAR) != 0) ? BAR_SMALL + 2 : 6 );
	}
	*t = 4 + ( ((attr & WM_ATTR_TITLE) != 0) ? th + 8 : ( big ? 6 : 2 ) );
}

/*
 * The work area of a window, from its outer rectangle and its
 * attributes. Nothing else knows the measurements of a frame, and
 * nothing else may: this is the one function that does.
 */
EXPORT void knl_wm_work_of( CONST T_DPRECT *outer, UINT attr, T_DPRECT *work )
{
	INT	l, t, r, b;

	borders_of(attr, &l, &t, &r, &b);

	work->left   = outer->left + l;
	work->top    = outer->top + t;
	work->right  = outer->right - r;
	work->bottom = outer->bottom - b;

	/* a window too small for its own frame keeps an empty work area */
	if ( work->right < work->left ) {
		work->right = work->left;
	}
	if ( work->bottom < work->top ) {
		work->bottom = work->top;
	}
}

/* ---------------------------------------------------------------- the frame */

/*
 * Draw a window's frame into that window's own pixels.
 *
 * The frame is the system's, not the program's: the window's own
 * drawing environment is held to the work area on purpose, so this uses
 * a second environment that the manager keeps, pointed at the same
 * pixels but allowed to reach the whole of the window.
 *
 * Every measurement comes from knl_wm_work_of(), the one function that knows
 * what a frame takes, so a frame drawn here can never disagree with the
 * work area a program was given.
 */
LOCAL void fill_r( INT gid, INT l, INT t, INT r, INT b, UW colour )
{
	T_DPRECT	q;

	if ( r <= l || b <= t ) {
		return;
	}
	q.left = l;  q.top = t;  q.right = r;  q.bottom = b;
	dp_fill_rect(gid, &q, colour);
}

/* The same in whatever a numbered entry of the look table holds, which
 * may be a tone of two colours rather than one colour */
LOCAL void fill_look( INT gid, INT l, INT t, INT r, INT b, UINT n )
{
	T_DPRECT	q;
	T_DPPAT		pat;

	if ( r <= l || b <= t || wm_look_pat(n, &pat) < E_OK ) {
		return;
	}
	q.left = l;  q.top = t;  q.right = r;  q.bottom = b;
	dp_fill_rect_pat(gid, &q, &pat);
}

/*
 * A scroll bar, in the window's own coordinates: the whole of it,
 * lines and all, and the stretch along which the knob runs. The bar
 * fills the strip its side of the frame would otherwise hold, less one
 * pixel for the window's outline; the knob runs one short of it at
 * each end, which is where the lines past the knob's ends go.
 *
 * FALSE when the window has no bar on that side, or is too small for
 * one.
 */
LOCAL BOOL bar_rect( CONST WMWIN *w, UINT which, T_DPRECT *r, INT *p_from,
		     INT *p_to )
{
	INT	fw = w->outer.right - w->outer.left;
	INT	fh = w->outer.bottom - w->outer.top;
	INT	wl = w->work.left - w->outer.left;
	INT	wt = w->work.top - w->outer.top;
	INT	wr = w->work.right - w->outer.left;
	INT	wb = w->work.bottom - w->outer.top;

	switch ( which ) {
	case WM_BAR_R:
		if ( (w->attr & WM_ATTR_RBAR) == 0 ) return FALSE;
		r->left = wr + 1;  r->right = fw - 1;
		r->top  = wt - 2;  r->bottom = wb + 2;
		*p_from = wt - 1;  *p_to = wb + 1;
		break;
	case WM_BAR_B:
		if ( (w->attr & WM_ATTR_BBAR) == 0 ) return FALSE;
		r->left = wl - 2;  r->right = wr + 2;
		r->top  = wb + 1;  r->bottom = fh - 1;
		*p_from = wl - 1;  *p_to = wr + 1;
		break;
	case WM_BAR_L:
		if ( (w->attr & WM_ATTR_LBAR) == 0 ) return FALSE;
		r->left = 1;       r->right = wl - 1;
		r->top  = wt - 2;  r->bottom = wb + 2;
		*p_from = wt - 1;  *p_to = wb + 1;
		break;
	default:
		return FALSE;
	}

	return ( r->right > r->left + 3 && r->bottom > r->top + 3
		 && *p_to > *p_from );
}

/*
 * Where the pieces of a bar lie along a rail that long: the gap before
 * the knob, the knob itself, and the middle of the mark that lies
 * across it.
 *
 * The knob's length is the shown part as a share of the whole, and its
 * place is how far through the rest the shown part has been wound. Left
 * at that, a long document would have a knob a pixel long, so the knob
 * is never shorter than m -- a third of the rail, and never more than
 * sixteen. That length has to come from somewhere, and two corrections
 * take it:
 *
 *   p  is what the rail gives up when the range is so narrow that the
 *      least knob would leave it no room to move in. It is put back at
 *      the end the knob is not at, so that an end of the rail still
 *      means an end of the document; when the knob is at neither end,
 *      half goes to each.
 *   q  is what the rail gives up when the shown part is not the whole,
 *      which is what pays for the knob being longer than its share.
 *
 * Both are dropped when they come out negative, which is the ordinary
 * case of a knob already longer than the least.
 *
 * The four numbers may run either way. A bar along the foot is given
 * them descending, and the same arithmetic then lays it out from the
 * left; that is what the second form of p is for.
 *
 * The products are a length times a range, in wide integers: a document
 * of a few million lines in a window a thousand pixels wide overflows a
 * narrow one.
 */
EXPORT void wm_bar_pieces( CONST T_WMBAR *bar, INT len, BOOL small_knob,
			   INT *p_off, INT *p_len, INT *p_mark )
{
	D	span, range, ahead, behind;
	D	l, m, p = 0, q = 0, lead = 0, trail = 0, mid;

	if ( bar == NULL || len <= 0 ) {
		if ( p_off != NULL )  *p_off = 0;
		if ( p_len != NULL )  *p_len = ( len > 0 ) ? len : 0;
		if ( p_mark != NULL ) *p_mark = 0;
		return;
	}
	span   = (D)bar->chi - (D)bar->clo;
	range  = (D)bar->hi - (D)bar->lo;
	ahead  = (D)bar->clo - (D)bar->lo;	/* what is behind the knob */
	behind = (D)bar->hi - (D)bar->chi;	/* what is beyond it */
	l = len;

	m = l / 3;
	if ( m > 16 ) {
		m = 16;
	}
	if ( small_knob ) {
		m = 2;
	} else if ( !( ( range >= -2 && range <= 2 ) || span == range ) ) {
		if ( range < 0 ) {
			p = ( 2 * l + m * range ) / ( range + 2 );
		} else {
			p = ( 2 * l - m * range ) / ( 2 - range );
		}
		if ( p < 0 ) {
			p = 0;
		} else {
			l -= p;
		}
	}
	if ( span != range ) {
		q = ( span * l - range * m ) / ( span - range );
		if ( q < 0 ) {
			q = 0;
		} else {
			l -= q;
		}
	}
	if ( range != 0 ) {
		trail = ( l * behind ) / range;
		lead  = ( l * ahead ) / range;
		if ( bar->clo == bar->lo ) {
			trail += p;		/* wound right back: slack beyond */
		} else if ( bar->hi == bar->chi ) {
			lead += p;		/* wound right on: slack before */
		} else {
			D	half = p / 2;

			trail += half;
			lead  += half;
		}
	}
	mid = ( p + l + q - ( lead + trail ) ) / 2;

	if ( p_off != NULL ) {
		*p_off = (INT)lead;
	}
	if ( p_len != NULL ) {
		INT	klen = (INT)( (D)len - lead - trail );

		*p_len = ( klen > 0 ) ? klen : 1;
	}
	if ( p_mark != NULL ) {
		*p_mark = (INT)( lead + mid );
	}
}

/* What the knob comes to, for whoever wants only those two numbers */
EXPORT void wm_bar_knob( CONST T_WMBAR *b, INT len, INT *p_off, INT *p_len )
{
	wm_bar_pieces(b, len, FALSE, p_off, p_len, NULL);
}

/*
 * One scroll bar, in the window's own coordinates.
 *
 * The rectangle given is the whole of the bar. Along its two long sides
 * it is lit on the near one and shaded on the far one; the ends have no
 * such line, which is what lets bars meeting at a corner run into one
 * another. Inside lies the track, which is filled a row further out at
 * each end than the rail the knob is placed along -- otherwise the row
 * at the corner keeps whatever the last knob to reach the end left
 * there.
 *
 * The knob is filled a pixel inside its place, and its two ends carry
 * four lines: shaded just before it, lit at it, shaded at its last row,
 * lit just after. The mark across the middle is filled in its own
 * colour with a shaded line before it and a lit one after, so that a
 * knob filling the whole track still shows which way it slides.
 *
 * A bar that cannot be worked -- the window does not hold the input --
 * has one colour for track and knob alike and no mark: it should not
 * look as though it can.
 *
 */
EXPORT ER wm_draw_bar( INT gid, CONST T_DPRECT *rect, CONST T_WMBAR *b,
		       BOOL across, BOOL active )
{
	T_DPRECT	r;
	INT		from, to, len, off, klen, mk, k0, k1, mid;
	UW		back, knob, mark, light, dark;

	if ( rect == NULL || b == NULL ) {
		return E_PAR;
	}
	r = *rect;
	if ( r.right <= r.left + 3 || r.bottom <= r.top + 3 ) {
		return E_OK;			/* too small to hold one */
	}
	light = wm_look(WM_LOOK_LIGHT);
	dark  = wm_look(WM_LOOK_SHADOW);
	mark  = wm_look(WM_LOOK_BAR_MARK);
	back  = active ? wm_look(WM_LOOK_BAR_BACK) : wm_look(WM_LOOK_BAR_OFF);
	knob  = active ? wm_look(WM_LOOK_BAR_KNOB) : wm_look(WM_LOOK_BAR_OFF);

	/* the rail: the bar's own length, less a row at each end */
	from = across ? r.left + 1 : r.top + 1;
	to   = across ? r.right - 1 : r.bottom - 1;
	len  = to - from;
	wm_bar_pieces(b, len, FALSE, &off, &klen, &mk);
	k0  = from + off;
	k1  = k0 + klen;
	mid = from + mk;

	if ( across ) {
		/* the long edges, and no line across either end */
		dp_line(gid, r.left, r.top, r.right - 1, r.top, light);
		dp_line(gid, r.left, r.bottom - 1, r.right - 1, r.bottom - 1, dark);

		/* the track, a row past each end of the rail */
		fill_r(gid, r.left, r.top + 1, k0 + 1, r.bottom - 1, back);
		fill_r(gid, k1 - 1, r.top + 1, r.right, r.bottom - 1, back);

		fill_r(gid, k0 + 1, r.top + 1, k1 - 1, r.bottom - 1, knob);
		dp_line(gid, k0 - 1, r.top, k0 - 1, r.bottom - 1, dark);
		dp_line(gid, k0, r.top, k0, r.bottom - 1, light);
		dp_line(gid, k1 - 1, r.top, k1 - 1, r.bottom - 1, dark);
		dp_line(gid, k1, r.top, k1, r.bottom - 1, light);
		if ( active ) {
			fill_r(gid, mid - 1, r.top, mid + 2, r.bottom, mark);
			dp_line(gid, mid - 2, r.top, mid - 2, r.bottom - 1, dark);
			dp_line(gid, mid + 2, r.top, mid + 2, r.bottom - 1, light);
		}
	} else {
		dp_line(gid, r.left, r.top, r.left, r.bottom - 1, light);
		dp_line(gid, r.right - 1, r.top, r.right - 1, r.bottom - 1, dark);

		fill_r(gid, r.left + 1, r.top, r.right - 1, k0 + 1, back);
		fill_r(gid, r.left + 1, k1 - 1, r.right - 1, r.bottom, back);

		fill_r(gid, r.left + 1, k0 + 1, r.right - 1, k1 - 1, knob);
		dp_line(gid, r.left, k0 - 1, r.right - 1, k0 - 1, dark);
		dp_line(gid, r.left, k0, r.right - 1, k0, light);
		dp_line(gid, r.left, k1 - 1, r.right - 1, k1 - 1, dark);
		dp_line(gid, r.left, k1, r.right - 1, k1, light);
		if ( active ) {
			fill_r(gid, r.left, mid - 1, r.right, mid + 2, mark);
			dp_line(gid, r.left, mid - 2, r.right - 1, mid - 2, dark);
			dp_line(gid, r.left, mid + 2, r.right - 1, mid + 2, light);
		}
	}

	return E_OK;
}

/* One of a window's own bars, in the strip its side of the frame keeps */
LOCAL void draw_bar( INT gid, CONST WMWIN *w, UINT which, BOOL active )
{
	T_DPRECT	r;
	INT		from, to;

	if ( !bar_rect(w, which, &r, &from, &to) ) {
		return;
	}
	wm_draw_bar(gid, &r, &w->bar[which], (BOOL)( which == WM_BAR_B ), active);

	/*
	 * The corner where a bar meets the frame is closed with a single
	 * shaded pixel at the head of the rail. The bar down the left side
	 * does not get one; there the frame already reaches the corner.
	 */
	if ( which != WM_BAR_L ) {
		dp_put_pixel(gid, r.left, r.top, wm_look(WM_LOOK_SHADOW));
	}
}

/*
 * The band along the top: the window's pictogram, and then its name.
 *
 * The pictogram stands half the letters' height in from the head of
 * the band, in a square box as tall as the band less its edges, and
 * the name begins four thirds of that height past where the box
 * starts. The box is there whether or not the window has a picture to put
 * in it -- a name that shifts left when a picture is missing is a
 * window that looks different for a reason that has nothing to do with
 * the window -- so a window with none of its own gets the standing
 * mark.
 *
 * It is drawn twice, the second stroke one pixel down and to the right
 * in the other colour, which is what makes it legible on a band of any
 * shade. A name too long for the band is cut where it stops fitting.
 *
 * Nothing is drawn when no system font has been set: a name drawn in
 * something the caller did not choose is worse than no name.
 */
/*
 * The icon of the object a window stands for, in the pictogram's box:
 * scaled to the box's height, the pixels the icon leaves clear left as
 * the band is under them.
 */
LOCAL UW	*wm_def_icon = NULL;	/* what a window with no icon shows (wm_set_icon_default) */
LOCAL INT	wm_def_w, wm_def_h;

LOCAL void draw_icon( INT gid, CONST T_DPRECT *box, CONST UW *px, INT w, INT h )
{
	UW	*sq;
	INT	side = box->bottom - box->top, x, y;

	if ( side <= 0 || w <= 0 || h <= 0 ) {
		return;
	}
	if ( knl_wm_scale != 100 ) {
		T_DPRECT	b = *box;

		/* at a scale the icon is taken again at the box's own pixels, from all of its detail */
		b.right = b.left + side;
		(void)dp_put_image(gid, &b, px, w, h, w, IMG_CLEAR);
		return;
	}
	sq = (UW *)Kmalloc((SZ)side * side * sizeof(UW));
	if ( sq == NULL ) {
		return;
	}
	for ( y = 0; y < side; y++ ) {
		for ( x = 0; x < side; x++ ) {
			sq[y * side + x] = px[(SZ)( y * h / side ) * w + x * w / side];
		}
	}
	dp_put_argb(gid, box->left, box->top, sq, side, side, side, IMG_CLEAR);
	Kfree(sq);
}

LOCAL void draw_title( INT gid, CONST WMWIN *w, INT fw )
{
	INT	th = look_len(WM_LOOK_TITLE_H, 16);
	INT	x = 2 + th / 2 + (4 * (th + 4)) / 3;
	INT	y = th + 5;			/* the baseline */
	INT	room = fw - 2 - 8 - x;
	ID	fid = fn_system();
	INT	n;

	{
		T_DPRECT	box;

		box.left   = 2 + th / 2;
		box.right  = box.left + th + 4;
		box.top    = 4;
		box.bottom = box.top + th + 4;
		if ( box.right < fw - 2 && w->icon != NULL ) {
			draw_icon(gid, &box, w->icon, w->icon_w, w->icon_h);
		} else if ( box.right < fw - 2 && wm_def_icon != NULL ) {
			draw_icon(gid, &box, wm_def_icon, wm_def_w, wm_def_h);
		} else if ( box.right < fw - 2
		  && wm_pict_draw(gid, w->pict, w->owner, &box,
				  wm_look(WM_LOOK_TITLE_TEXT)) < E_OK ) {
			wm_pict_mark(gid, &box, wm_look(WM_LOOK_TITLE_TEXT),
				     wm_look(WM_LOOK_TITLE_BACK));
		}
	}
	if ( fid <= 0 || w->title == NULL || w->title[0] == '\0' || room <= 0 ) {
		return;
	}
	fn_set_size(fid, th);
	n = fn_fit(fid, (CONST UB *)w->title, room);	/* what the band's width shows */
	if ( n <= 0 ) {
		return;
	}
	{
		char	c = w->title[n];

		w->title[n] = '\0';			/* drawn up to there, the title kept whole */
		fn_draw(gid, fid, x, y, (CONST UB *)w->title,
			wm_look(WM_LOOK_TITLE_BACK));
		fn_draw(gid, fid, x + 1, y + 1, (CONST UB *)w->title,
			wm_look(WM_LOOK_TITLE_TEXT));
		w->title[n] = c;
	}
}

/*
 * A window's frame, drawn into the window's own pixels.
 *
 * The outline goes round the whole window and round the work area, both
 * in the frame's own colour. Between the two lie four strips. Each is
 * built the same way: a lit line along its outer top and left edges, a
 * shaded line along the other two, and the band between them. Where a
 * scroll bar stands, the bar fills the strip instead.
 *
 * Everything is measured from the window's corner, which is what the
 * drawing environment means by a coordinate once its origin is set, and
 * every measurement comes from knl_wm_work_of(), so the frame drawn here can
 * never disagree with the work area a program was given.
 */
EXPORT void knl_wm_draw_frame( CONST WMWIN *w )
{
	INT	fw, fh, wl, wt, wr, wb, x0, y0;
	BOOL	active;
	UW	edge, light, dark;
	UINT	band;

	if ( knl_wm_sys_gid < 0 || w->pixels == NULL ) {
		return;
	}
	if ( (w->attr & (WM_ATTR_FRAME | WM_ATTR_TITLE)) == 0 ) {
		return;				/* a window with no frame has none */
	}
	knl_wm_sys_lock();
	dp_set_target(knl_wm_sys_gid, w->pixels, knl_wm_wpitch, knl_wm_win_rows(&w->outer),
			      w->outer.left, w->outer.top);
	dp_set_origin(knl_wm_sys_gid, w->outer.left, w->outer.top);
	dp_set_frame(knl_wm_sys_gid, &w->outer);

	fw = w->outer.right - w->outer.left;
	fh = w->outer.bottom - w->outer.top;
	{
		T_DPRECT	v;

		v.left = 0;  v.top = 0;  v.right = fw;  v.bottom = fh;
		dp_set_visible(knl_wm_sys_gid, &v);
	}
	wl = w->work.left - w->outer.left;
	wt = w->work.top - w->outer.top;
	wr = w->work.right - w->outer.left;
	wb = w->work.bottom - w->outer.top;

	/* a pop-up that never has the keys (the list of candidates) is worked by the pointer whenever it is up */
	active = (BOOL)( knl_wm_band_wid() == w->wid
			 || ( w->attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS ) ) == ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS ) );
	edge  = wm_look(WM_LOOK_FRAME);
	band  = active ? WM_LOOK_TITLE_ON : WM_LOOK_TITLE_OFF;
	light = wm_look(WM_LOOK_LIGHT);
	dark  = wm_look(WM_LOOK_SHADOW);

	/* the two outlines */
	{
		T_DPRECT	q;

		q.left = 0;  q.top = 0;  q.right = fw;  q.bottom = fh;
		dp_frame_rect(knl_wm_sys_gid, &q, edge, 1);
		q.left = wl - 1;  q.top = wt - 1;
		q.right = wr + 1;  q.bottom = wb + 1;
		dp_frame_rect(knl_wm_sys_gid, &q, edge, 1);
	}

	/* the strip along the top, which carries the name */
	dp_line(knl_wm_sys_gid, 1, 1, 1, wt - 3, light);
	dp_line(knl_wm_sys_gid, 1, 1, fw - 2, 1, light);
	dp_line(knl_wm_sys_gid, fw - 2, 2, fw - 2, wt - 3, dark);
	dp_line(knl_wm_sys_gid, wl - 1, wt - 2, wr + 1, wt - 2, dark);
	fill_look(knl_wm_sys_gid, 2, 2, fw - 2, wt - 2, band);

	/* the strip on the left */
	if ( (w->attr & WM_ATTR_LBAR) != 0 ) {
		draw_bar(knl_wm_sys_gid, w, WM_BAR_L, active);
		y0 = wb + 2;
	} else {
		dp_line(knl_wm_sys_gid, wl - 2, wt - 2, wl - 2, wb + 1, dark);
		y0 = wt - 2;
	}
	dp_line(knl_wm_sys_gid, 1, y0, 1, fh - 2, light);
	dp_line(knl_wm_sys_gid, 2, fh - 2, wl - 2, fh - 2, dark);
	fill_look(knl_wm_sys_gid, 2, y0, wl - 2, fh - 2, band);

	/* the strip along the foot */
	if ( (w->attr & WM_ATTR_BBAR) != 0 ) {
		draw_bar(knl_wm_sys_gid, w, WM_BAR_B, active);
		x0 = wr + 2;
	} else {
		dp_line(knl_wm_sys_gid, wl - 1, wb + 1, wr + 1, wb + 1, light);
		x0 = wl - 2;
	}
	dp_line(knl_wm_sys_gid, x0, fh - 2, fw - 2, fh - 2, dark);
	dp_line(knl_wm_sys_gid, fw - 2, wb + 2, fw - 2, fh - 3, dark);
	fill_look(knl_wm_sys_gid, x0, wb + 2, fw - 2, fh - 2, band);

	/* and the one on the right */
	if ( (w->attr & WM_ATTR_RBAR) != 0 ) {
		draw_bar(knl_wm_sys_gid, w, WM_BAR_R, active);
	} else {
		dp_line(knl_wm_sys_gid, fw - 2, wt - 2, fw - 2, wb + 1, dark);
		dp_line(knl_wm_sys_gid, wr + 1, wt - 1, wr + 1, wb + 1, light);
		fill_look(knl_wm_sys_gid, wr + 2, wt - 2, fw - 2, wb + 3, band);
	}

	if ( (w->attr & WM_ATTR_TITLE) != 0 ) {
		draw_title(knl_wm_sys_gid, w, fw);
	}
	knl_wm_sys_unlock();
}

/* ------------------------------------------------------------ scroll bars */

/*
 * An outline of a window, rows from its corner in view pixels, as the
 * rows of the window's own pixels at the scale: each row of pixels
 * takes the row of view pixels it belongs to, each run widened to the
 * pixels its view pixels cover. NULL when there is no room.
 */
LOCAL T_DPRGN *rgn_dev( CONST T_DPRGN *src, INT h )
{
	CONST UINT	scale = knl_wm_scale;		/* the lock is held */
	INT	H = disp_dev_of(h, scale), Y, *x0, *x1;
	T_DPRGN	*out = NULL;

	if ( H <= 0 ) {
		return NULL;
	}
	x0 = (INT *)Kmalloc((SZ)H * 2 * sizeof(INT));
	if ( x0 == NULL ) {
		return NULL;
	}
	x1 = x0 + H;
	for ( Y = 0; Y < H; Y++ ) {
		CONST INT	*sp = NULL;
		INT		ns = dp_rgn_row(src, disp_view_of(Y, scale), &sp);

		/* a row of one run: the first and the last of the view row's, what lies between taken too */
		x0[Y] = ( ns > 0 ) ? disp_dev_of(sp[0], scale) : 0;
		x1[Y] = ( ns > 0 ) ? disp_dev_of(sp[ns * 2 - 1], scale) : 0;
	}
	if ( dp_rgn_from_rows(0, H, x0, x1, &out) < E_OK ) {
		out = NULL;
	}
	Kfree(x0);
	return out;
}

/*
 * The shape a window is found in. A square window has none; one with
 * round corners (LK_ROUND, a window with a frame while the look is on)
 * is the rows its corners cover at least half of each pixel of, from
 * the same cover the corners are laid with (compose.c), so that where
 * a press finds the window is where it shows. It is worked out once
 * here, when the size or the corners change, not at every press.
 */
EXPORT void knl_wm_shape_of( WMWIN *w )
{
	T_DPRECT	r;
	T_DPRGN		*rgn = NULL;
	CONST UB	*cov;
	INT		rad, y, *x0;

	dp_rgn_free(w->shape);
	w->shape = NULL;
	dp_rgn_free(w->shape_dev);
	w->shape_dev = NULL;
	if ( w->own != NULL ) {
		if ( dp_rgn_copy(w->own, &rgn) >= E_OK ) {
			w->shape = rgn;		/* the one it was given wins */
		}
		if ( knl_wm_scale != 100 ) {
			w->shape_dev = rgn_dev(w->own, w->outer.bottom - w->outer.top);
		}
		return;
	}
	if ( wm_num(LK_LOOK, 1) == 0 || ( w->attr & ( WM_ATTR_FRAME | WM_ATTR_TITLE ) ) == 0 ) {
		return;
	}
	r.left = 0;  r.top = 0;
	r.right = w->outer.right - w->outer.left;
	r.bottom = w->outer.bottom - w->outer.top;
	rad = cp_round_of(&r, wm_num(LK_ROUND, 0));
	cov = cp_corner_cov(rad);
	if ( cov == NULL ) {
		return;
	}
	x0 = (INT *)Kmalloc((SZ)r.bottom * 2 * sizeof(INT));
	if ( x0 == NULL ) {
		return;
	}
	for ( y = 0; y < r.bottom; y++ ) {
		INT	ey = ( y < r.bottom - 1 - y ) ? y : r.bottom - 1 - y, ex = 0;

		if ( ey < rad ) {
			while ( ex < rad && cov[ey * rad + ex] < 128 ) {
				ex++;
			}
		}
		x0[y] = ex;
		x0[r.bottom + y] = r.right - ex;
	}
	if ( dp_rgn_from_rows(0, r.bottom, x0, x0 + r.bottom, &rgn) >= E_OK ) {
		w->shape = rgn;
	}
	Kfree(x0);
}

EXPORT ER wm_set_shape( INT wid, CONST T_DPRGN *rgn )
{
	WMWIN	*w;
	T_DPRGN	*copy = NULL;

	if ( rgn != NULL && dp_rgn_copy(rgn, &copy) < E_OK ) {
		return E_NOMEM;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		dp_rgn_free(copy);
		return E_ID;
	}
	dp_rgn_free(w->own);
	w->own = copy;
	knl_wm_shape_of(w);
	knl_wm_gone_win(w);			/* what showed round it shows again */
	w->dirty = TRUE;
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/* Whether a place on the screen is inside a window's outline */
EXPORT BOOL knl_wm_in_shape( CONST WMWIN *w, INT x, INT y )
{
	return ( w->shape == NULL
	      || dp_rgn_has(w->shape, x - w->outer.left, y - w->outer.top) );
}

/*
 * Which picture stands in the window's title band, and whose pictures
 * are looked in for it. The number alone is not enough: two programs
 * may each have a picture 3 and they are not the same picture, so the
 * owner is set with it. An owner of 0 is the system's own.
 */
/*
 * The icon that stands in the window's title band in place of a picture
 * by number: the pixels (0x00rrggbb, IMG_CLEAR where clear) are copied.
 * NULL takes it away.
 */
EXPORT ER wm_set_icon( INT wid, CONST UW *px, INT w, INT h )
{
	WMWIN	*win;
	UW	*copy = NULL, *old;

	if ( px != NULL && w > 0 && h > 0 ) {
		copy = (UW *)Kmalloc((SZ)w * h * sizeof(UW));
		if ( copy == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(copy, px, (INT)( (SZ)w * h * sizeof(UW) ));
	}
	knl_wm_lk();
	win = knl_wm_win_of(wid);
	if ( win == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		if ( copy != NULL ) Kfree(copy);
		return E_ID;
	}
	old = win->icon;
	win->icon = copy;
	win->icon_w = ( copy != NULL ) ? w : 0;
	win->icon_h = ( copy != NULL ) ? h : 0;
	knl_wm_draw_frame(win);
	if ( win->visible ) knl_wm_gone_add(&win->outer);
	tk_unl_mtx(knl_wm_mtxid);
	if ( old != NULL ) Kfree(old);
	(void)wm_update();

	return E_OK;
}

/*
 * The icon a window with none of its own shows in its band, in colour,
 * in place of the plain pictogram drawn in the band's text colour: the
 * pixels are copied. Until it is given (early in the start) the plain
 * pictogram stands.
 */
EXPORT ER wm_set_icon_default( CONST UW *px, INT w, INT h )
{
	UW	*copy, *old;
	WMWIN	*win;
	INT	z;

	if ( px == NULL || w <= 0 || h <= 0 ) {
		return E_PAR;
	}
	copy = (UW *)Kmalloc((SZ)w * h * sizeof(UW));
	if ( copy == NULL ) {
		return E_NOMEM;
	}
	knl_memcpy(copy, px, (INT)( (SZ)w * h * sizeof(UW) ));
	knl_wm_lk();
	old = wm_def_icon;
	wm_def_icon = copy;
	wm_def_w = w;
	wm_def_h = h;
	for ( z = 0; z < knl_wm_nopen; z++ ) {
		win = knl_wm_win_at_z(z);
		if ( win != NULL && win->icon == NULL ) {
			knl_wm_draw_frame(win);
			if ( win->visible ) knl_wm_gone_add(&win->outer);
		}
	}
	tk_unl_mtx(knl_wm_mtxid);
	if ( old != NULL ) Kfree(old);
	(void)wm_update();

	return E_OK;
}

EXPORT ER wm_set_pict( INT wid, INT num, ID owner )
{
	WMWIN	*w;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	w->pict = num;
	w->owner = owner;
	knl_wm_draw_frame(w);
	if ( w->visible ) knl_wm_gone_add(&w->outer);
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * A new name in the title band, kept whole: the band shows what its
 * width holds. E_NOMEM when there is no memory for it (the old one stays).
 */
EXPORT ER wm_set_title( INT wid, CONST char *title )
{
	WMWIN	*w;
	char	*t = knl_wm_title_dup(title);

	if ( t == NULL && title != NULL && title[0] != '\0' ) {
		return E_NOMEM;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		if ( t != NULL ) Kfree(t);
		return E_ID;
	}
	if ( w->title != NULL ) Kfree(w->title);
	w->title = t;
	knl_wm_draw_frame(w);
	if ( w->visible ) knl_wm_gone_add(&w->outer);
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_set_opacity( INT wid, UINT opacity )
{
	WMWIN	*w;

	if ( opacity > 255 ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	w->opacity = opacity;
	if ( w->visible ) knl_wm_gone_win(w);		/* and what shows through it */
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_opacity( INT wid, UINT *p_opacity )
{
	WMWIN	*w;

	if ( p_opacity == NULL ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	*p_opacity = w->opacity;
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_set_tint( INT wid, UW colour, UINT strength )
{
	WMWIN	*w;

	if ( strength > 255 ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	w->tint = colour;
	w->tint_str = strength;
	if ( w->visible ) knl_wm_gone_add(&w->outer);
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_set_bar( INT wid, UINT which, CONST T_WMBAR *b )
{
	WMWIN	*w;

	if ( b == NULL || which >= WM_BAR_MAX ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	if ( w->bar[which].lo == b->lo && w->bar[which].hi == b->hi
	  && w->bar[which].clo == b->clo && w->bar[which].chi == b->chi ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OK;			/* as it was: nothing to draw or build */
	}
	w->bar[which] = *b;
	knl_wm_draw_frame(w);
	if ( w->visible ) knl_wm_gone_add(&w->outer);	/* the frame goes to the screen too */
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_bar( INT wid, UINT which, T_WMBAR *b )
{
	WMWIN	*w;

	if ( b == NULL || which >= WM_BAR_MAX ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	*b = w->bar[which];
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT INT wm_bar_at( INT wid, INT x, INT y, UINT *p_which )
{
	WMWIN		*w;
	T_DPRECT	r;
	UINT		i;
	INT		hit = WM_BARHIT_NONE;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return WM_BARHIT_NONE;
	}
	x -= w->outer.left;
	y -= w->outer.top;
	for ( i = 0; i < WM_BAR_MAX; i++ ) {
		BOOL	across;
		INT	from, to, len, off, klen, at, k0;

		if ( !bar_rect(w, i, &r, &from, &to) ) {
			continue;
		}
		if ( x < r.left || x >= r.right || y < r.top || y >= r.bottom ) {
			continue;
		}
		across = ( i == WM_BAR_B );
		len = to - from;
		wm_bar_knob(&w->bar[i], len, &off, &klen);
		at = ( across ? x : y ) - from;
		k0 = off;
		if ( at < k0 ) {
			hit = WM_BARHIT_BEFORE;
		} else if ( at >= k0 + klen ) {
			hit = WM_BARHIT_AFTER;
		} else {
			hit = WM_BARHIT_KNOB;
		}
		if ( p_which != NULL ) {
			*p_which = i;
		}
		break;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return hit;
}

EXPORT ER wm_bar_drag( INT wid, UINT which, INT x, INT y )
{
	WMWIN		*w;
	T_DPRECT	r;
	T_WMBAR		*b;
	BOOL		across;
	INT		from, to, len, off, klen, at, room, span, range, clo;

	if ( which >= WM_BAR_MAX ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL || !bar_rect(w, which, &r, &from, &to) ) {
		tk_unl_mtx(knl_wm_mtxid);
		return ( w == NULL ) ? E_ID : E_OBJ;
	}
	b = &w->bar[which];
	span  = b->chi - b->clo;
	range = b->hi - b->lo;
	if ( range <= 0 || span >= range ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OK;			/* all of it is shown already */
	}
	across = ( which == WM_BAR_B );
	len = to - from;
	wm_bar_knob(b, len, &off, &klen);

	/* the knob's middle goes where the pointer is */
	at = ( across ? (x - w->outer.left) : (y - w->outer.top) ) - from;
	at -= klen / 2;
	room = len - klen;
	if ( at < 0 )    at = 0;
	if ( at > room ) at = room;

	clo = ( room > 0 ) ? b->lo + (INT)(((D)at * (range - span)) / room) : b->lo;
	b->clo = clo;
	b->chi = clo + span;
	knl_wm_draw_frame(w);
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_least( UINT attr, INT *p_wide, INT *p_high )
{
	INT	l, t, r, b;

	if ( p_wide == NULL || p_high == NULL ) {
		return E_PAR;
	}
	borders_of(attr, &l, &t, &r, &b);
	*p_wide = l + r + WORK_LEAST;
	*p_high = t + b + WORK_LEAST;

	return E_OK;
}

EXPORT void wm_frame_of( UINT attr, INT *p_wide, INT *p_high )
{
	INT	l, t, r, b;

	borders_of(attr, &l, &t, &r, &b);
	*p_wide = l + r;
	*p_high = t + b;
}

EXPORT INT wm_part_at( INT x, INT y, INT *p_wid, UINT *p_bar )
{
	WMWIN		*w;
	T_DPRECT	r;
	INT		wid, part = WM_PART_NONE;
	UINT		i;

	wid = wm_at(x, y);
	if ( p_wid != NULL ) {
		*p_wid = wid;
	}
	if ( wid <= 0 ) {
		return WM_PART_NONE;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return WM_PART_NONE;
	}
	if ( x >= w->work.left && x < w->work.right
	  && y >= w->work.top && y < w->work.bottom ) {
		part = WM_PART_WORK;
	} else {
		INT	wx = x - w->outer.left;
		INT	wy = y - w->outer.top;

		part = WM_PART_FRAME;
		for ( i = 0; i < WM_BAR_MAX; i++ ) {
			INT	from, to;

			if ( !bar_rect(w, i, &r, &from, &to) ) {
				continue;
			}
			if ( wx >= r.left && wx < r.right
			  && wy >= r.top && wy < r.bottom ) {
				part = WM_PART_BAR;
				if ( p_bar != NULL ) {
					*p_bar = i;
				}
				break;
			}
		}
		if ( part == WM_PART_FRAME ) {
			BOOL	right = ( x >= w->work.right );
			BOOL	foot  = ( y >= w->work.bottom );

			if ( (w->attr & WM_ATTR_RESIZE) != 0 && right && foot ) {
				part = WM_PART_GRIP_BR;
			} else if ( (w->attr & WM_ATTR_RESIZE) != 0 && right ) {
				part = WM_PART_GRIP_R;
			} else if ( (w->attr & WM_ATTR_RESIZE) != 0 && foot ) {
				part = WM_PART_GRIP_B;
			} else if ( (w->attr & WM_ATTR_TITLE) != 0
				 && y < w->work.top ) {
				INT	th = look_len(WM_LOOK_TITLE_H, 16);
				INT	pl = w->outer.left + 2 + th / 2;
				INT	pt = w->outer.top + 4;

				/* the box draw_title puts the pictogram in */
				part = ( x >= pl && x < pl + th + 4 && y >= pt && y < pt + th + 4 )
				     ? WM_PART_PICT : WM_PART_TITLE;
			}
		}
	}
	tk_unl_mtx(knl_wm_mtxid);

	return part;
}

/*
 * A press on a window's pictogram. The window closes on the second press
 * of a double press there: the same window's pictogram pressed again
 * within the double press time (LK_DBLTIME) and no further off than a
 * double press may be (LK_DBL_W). One press alone does nothing, so a
 * slip of the pointer onto the band does not close anything.
 */
LOCAL INT	pict_wid = 0;
LOCAL INT	pict_x, pict_y;
LOCAL UD	pict_when;
LOCAL INT	pict_last_wid = 0;	/* the press asked about last, and the answer */
LOCAL UD	pict_last_when;
LOCAL BOOL	pict_last;

EXPORT BOOL wm_pict_close( INT wid, INT sx, INT sy, UD when )
{
	UD	gap = (UD)wm_num(WM_LOOK_DBLTIME, 400) * 1000000U;
	INT	near = wm_num(LK_DBL_W, 10);
	BOOL	twice;

	/*
	 * One press may be asked about twice -- by the window objects'
	 * layer as it passes the press on, and by the program that draws
	 * the window -- and is one press both times.
	 */
	if ( wid == pict_last_wid && when == pict_last_when ) {
		return pict_last;
	}
	twice = (BOOL)( pict_wid == wid && when >= pict_when && when - pict_when <= gap
		     && sx - pict_x <= near && pict_x - sx <= near
		     && sy - pict_y <= near && pict_y - sy <= near );
	if ( twice ) {
		pict_wid = 0;		/* a third press starts again */
	} else {
		pict_wid = wid;
		pict_x = sx;
		pict_y = sy;
		pict_when = when;
	}
	pict_last_wid = wid;
	pict_last_when = when;
	pict_last = twice;
	return twice;
}
