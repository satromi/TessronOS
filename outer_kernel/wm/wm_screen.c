/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_screen.c
 *	The screens windows stand on, places kept against them, copies of what
 *	they show, and the windows laid again when their size changes
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/dispout.h>
#include <ts/hid.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include "tkernel/pfalloc.h"
#include "wmobj.h"
#include "wmlayer.h"
#include "wm_int.h"
#include <ts/dlog.h>

EXPORT void wm_screen( INT *p_w, INT *p_h )
{
	*p_w = knl_wm_up ? knl_wm_vw : 0;
	*p_h = knl_wm_up ? knl_wm_vh : 0;
}

/* The main screen's size; where it is in the view is wm_screen_main_rect's */
EXPORT void wm_screen_main( INT *p_w, INT *p_h )
{
	INT	x, y;

	*p_w = *p_h = 0;
	(void)ts_disp_screen(0, &x, &y, p_w, p_h);
}

/* The main screen's rectangle in the view: at the corner unless a screen is left of it or above it */
EXPORT void wm_screen_main_rect( T_DPRECT *r )
{
	INT	x = 0, y = 0, w = 0, h = 0;

	if ( ts_disp_screen(0, &x, &y, &w, &h) < E_OK ) {
		x = y = 0;
		w = knl_wm_vw;
		h = knl_wm_vh;
	}
	r->left = x;
	r->top = y;
	r->right = x + w;
	r->bottom = y + h;
}

/* The screen a point of the view is on, or the nearest one */
EXPORT void wm_screen_at( INT px, INT py, T_DPRECT *r )
{
	INT	i, x = 0, y = 0, w = 0, h = 0, dx, dy;
	D	d, best = -1;

	r->left = r->top = r->right = r->bottom = 0;
	for ( i = 0; ts_disp_screen(i, &x, &y, &w, &h) >= E_OK; i++ ) {
		/* how far the point is outside it, across and down; 0 inside */
		dx = ( px < x ) ? x - px : ( px >= x + w ) ? px - ( x + w - 1 ) : 0;
		dy = ( py < y ) ? y - py : ( py >= y + h ) ? py - ( y + h - 1 ) : 0;
		d = (D)dx * dx + (D)dy * dy;
		if ( best < 0 || d < best ) {
			best = d;
			r->left = x;
			r->top = y;
			r->right = x + w;
			r->bottom = y + h;
			if ( d == 0 ) break;
		}
	}
}

/* Whether a screen's rectangle is the main screen's, which has the message line */
EXPORT BOOL knl_wm_main_screen( CONST T_DPRECT *on )
{
	T_DPRECT	m;

	wm_screen_main_rect(&m);
	return ( on->left == m.left && on->top == m.top );
}

EXPORT BOOL wm_screen_is_main( CONST T_DPRECT *on )
{
	return ( on != NULL && knl_wm_main_screen(on) );
}

EXPORT void wm_screen_of( INT px, INT py, T_DPRECT *r )
{
	INT	i, x, y, w, h;

	/* the main screen unless one contains the point: never the nearest, nor the one at the view's corner */
	wm_screen_main_rect(r);
	for ( i = 0; ts_disp_screen(i, &x, &y, &w, &h) >= E_OK; i++ ) {
		if ( px >= x && px < x + w && py >= y && py < y + h ) {
			r->left = x;
			r->top = y;
			r->right = x + w;
			r->bottom = y + h;
			return;
		}
	}
}

EXPORT void wm_screen_new_rect( T_DPRECT *r )
{
	INT	x = 0, y = 0;
	UINT	b = 0;

	if ( ts_hid_pointer(&x, &y, &b) < E_OK ) {
		wm_screen_main_rect(r);		/* no pointer: the main screen */
		return;
	}
	wm_screen_of(x, y, r);
}

/*
 * Kept places of windows (T_WMPLACE): a screen by the identity of the
 * display on it, which the output layer has from its EDID
 */

/* The screen a point of the view is on, or the nearest: its number and rectangle */
LOCAL INT screen_num_at( INT px, INT py, T_DPRECT *r )
{
	INT	i, best = 0, x = 0, y = 0, w = 0, h = 0, dx, dy;
	D	d, bd = -1;

	wm_screen_main_rect(r);
	for ( i = 0; ts_disp_screen(i, &x, &y, &w, &h) >= E_OK; i++ ) {
		dx = ( px < x ) ? x - px : ( px >= x + w ) ? px - ( x + w - 1 ) : 0;
		dy = ( py < y ) ? y - py : ( py >= y + h ) ? py - ( y + h - 1 ) : 0;
		d = (D)dx * dx + (D)dy * dy;
		if ( bd < 0 || d < bd ) {
			bd = d;
			best = i;
			r->left = x;
			r->top = y;
			r->right = x + w;
			r->bottom = y + h;
			if ( d == 0 ) break;
		}
	}
	return best;
}

/* The identity of the display on a screen (1 or more), 0 when it has none to be known by */
LOCAL UW screen_ident( INT s )
{
	T_DISPOUTINFO	oi;
	INT		i, n = ts_disp_outputs();

	for ( i = 0; i < n; i++ ) {
		if ( ts_disp_output(i, &oi) >= E_OK && oi.screen == s ) return oi.ident;
	}
	return 0;
}

/* The screen showing the display of an identity, besides the main one: its number, or -1 */
LOCAL INT screen_of_ident( UW ident )
{
	T_DISPOUTINFO	oi;
	INT		i, n = ts_disp_outputs();

	for ( i = 0; i < n && ident != 0; i++ ) {
		if ( ts_disp_output(i, &oi) >= E_OK && oi.ident == ident && oi.screen > 0 ) return oi.screen;
	}
	return -1;
}

EXPORT ER wm_place_keep( CONST T_DPRECT *view, T_WMPLACE *p )
{
	T_DPRECT	on;
	INT		s;

	if ( view == NULL || p == NULL ) {
		return E_PAR;
	}
	/* the screen of its top left corner; one across two screens is the first's */
	s = screen_num_at(view->left, view->top, &on);
	p->screen = ( s > 0 ) ? screen_ident(s) : 0;
	if ( s > 0 && p->screen == 0 ) {
		wm_screen_main_rect(&on);	/* a display not to be known again: kept from the main screen */
	}
	p->r.left = view->left - on.left;
	p->r.top = view->top - on.top;
	p->r.right = view->right - on.left;
	p->r.bottom = view->bottom - on.top;
	return E_OK;
}

EXPORT ER wm_place_open( CONST T_WMPLACE *p, T_DPRECT *view )
{
	T_DPRECT	on;
	INT		s, x, y, w, h, wide, high;

	if ( p == NULL || view == NULL ) {
		return E_PAR;
	}
	s = ( p->screen != 0 ) ? screen_of_ident(p->screen) : 0;
	if ( s > 0 && ts_disp_screen(s, &x, &y, &w, &h) >= E_OK ) {
		view->left = x + p->r.left;
		view->top = y + p->r.top;
		view->right = x + p->r.right;
		view->bottom = y + p->r.bottom;
		return 1;
	}
	wm_screen_main_rect(&on);
	view->left = on.left + p->r.left;
	view->top = on.top + p->r.top;
	view->right = on.left + p->r.right;
	view->bottom = on.top + p->r.bottom;
	if ( p->screen != 0 ) {
		/* its screen is not on: moved in to stand inside the main screen, above the message line */
		wide = view->right - view->left;
		high = view->bottom - view->top;
		on.bottom -= wm_msg_height();
		if ( view->left + wide > on.right ) view->left = on.right - wide;
		if ( view->top + high > on.bottom ) view->top = on.bottom - high;
		if ( view->left < on.left ) view->left = on.left;
		if ( view->top < on.top ) view->top = on.top;
		view->right = view->left + wide;
		view->bottom = view->top + high;
	}
	return 0;
}

/*
 * The view rectangle r of the screen into dst, a pixel for each view
 * pixel, the first pixel of the screen it covers (cut to the screen);
 * without the pointer where 'pointer' is FALSE. With the lock held.
 */
LOCAL void grab_scaled( UB *back, UW *dst, INT pitch, CONST T_DPRECT *r, BOOL pointer )
{
	CONST UINT	scale = knl_wm_scale, spitch = knl_wm_spec.pitch;	/* the lock is held */
	CONST INT	sw = (INT)knl_wm_spec.width, sh = (INT)knl_wm_spec.height;
	INT	x, y;

	for ( y = r->top; y < r->bottom; y++ ) {
		INT	Y = disp_dev_of(y, scale);

		if ( Y >= sh ) Y = sh - 1;
		for ( x = r->left; x < r->right; x++ ) {
			INT	X = disp_dev_of(x, scale);
			UW	c;

			if ( X >= sw ) X = sw - 1;
			if ( pointer || !knl_pt_under_px(X, Y, &c) ) {
				c = *(UW *)( back + (UBINT)Y * spitch + (UBINT)X * sizeof(UW) );
			}
			dst[(SZ)( y - r->top ) * pitch + ( x - r->left )] = c;
		}
	}
}

EXPORT ER wm_copy_screen( UW *dst, INT pitch )
{
	UB	*back;
	INT	y;

	if ( !knl_wm_up || dst == NULL ) {
		return E_PAR;
	}
	knl_wm_lk();
	back = (UB *)ts_disp_buffer();
	if ( back == NULL || pitch < knl_wm_vw ) {
		tk_unl_mtx(knl_wm_mtxid);
		return ( back == NULL ) ? E_NOEXS : E_PAR;
	}
	if ( knl_wm_scale != 100 ) {
		T_DPRECT	all;

		all.left = 0;  all.top = 0;  all.right = knl_wm_vw;  all.bottom = knl_wm_vh;
		grab_scaled(back, dst, pitch, &all, TRUE);
		tk_unl_mtx(knl_wm_mtxid);
		return E_OK;
	}
	for ( y = 0; y < (INT)knl_wm_spec.height; y++ ) {
		knl_memcpy(dst + (SZ)y * pitch, back + (UBINT)y * knl_wm_spec.pitch,
			   (SZ)knl_wm_spec.width * sizeof(UW));
	}
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * A rectangle of the screen as last built, copied under the same lock as
 * wm_copy_screen. Without the pointer, the pixels it lies on are those it
 * covers, kept as it was laid (knl_pt_under), so the copy is what the
 * screen shows with the pointer taken away.
 */
EXPORT ER wm_grab_screen( UW *dst, INT pitch, CONST T_DPRECT *r, BOOL pointer )
{
	UB	*back;
	INT	y, w;

	if ( !knl_wm_up || dst == NULL || r == NULL
	  || r->left < 0 || r->top < 0 || r->right > knl_wm_vw || r->bottom > knl_wm_vh
	  || r->left >= r->right || r->top >= r->bottom || pitch < r->right - r->left ) {
		return E_PAR;
	}
	w = r->right - r->left;
	knl_wm_lk();
	back = (UB *)ts_disp_buffer();
	if ( back == NULL || r->right > knl_wm_vw || r->bottom > knl_wm_vh ) {
		tk_unl_mtx(knl_wm_mtxid);
		return ( back == NULL ) ? E_NOEXS : E_PAR;
	}
	if ( knl_wm_scale != 100 ) {
		grab_scaled(back, dst, pitch, r, pointer);
		tk_unl_mtx(knl_wm_mtxid);
		return E_OK;
	}
	for ( y = r->top; y < r->bottom; y++ ) {
		knl_memcpy(dst + (SZ)( y - r->top ) * pitch,
			   back + (UBINT)y * knl_wm_spec.pitch + (UBINT)r->left * sizeof(UW), (SZ)w * sizeof(UW));
	}
	if ( !pointer ) {
		knl_pt_under(dst, pitch, r);
	}
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * The windows that can be shared, nearest the viewer first. Whose program
 * each is of is asked after the lock is let go: the process table has its
 * own lock.
 */
EXPORT INT wm_share_list( T_WMSHARE *v, INT max )
{
	INT	i, z, n = 0;
	ID	me = ts_get_pid(), ses;
	TS_UUID	mine, other;

	if ( v == NULL || max <= 0 || !knl_wm_up ) {
		return 0;
	}
	ses = ( me > 0 ) ? knl_ses_bound(me) : knl_ses_of(0);	/* only the asker's session's: another person's are not theirs to share */
	knl_wm_lk();
	for ( z = 0; z < knl_wm_wcap && n < max; z++ ) {
		for ( i = 0; i < knl_wm_wcap && n < max; i++ ) {
			WMWIN		*w = &WMW(i);
			T_WMSHARE	*s = &v[n];

			if ( !w->used || w->z != z || !w->visible || w->parent != 0
			  || ( w->attr & WM_ATTR_POPUP ) || !( w->attr & WM_ATTR_TITLE ) || w->ses != ses ) {
				continue;
			}
			s->wid = i + 1;
			s->serial = w->serial;
			s->gid = w->gid;
			s->pid = w->mkpid;
			s->w = w->work.right - w->work.left;
			s->h = w->work.bottom - w->work.top;
			s->flags = 0;
			(void)knl_wm_title_put(w->title, s->title, (INT)sizeof(s->title));	/* the record's room, at a whole letter */
			n++;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);
	knl_memset(&mine, 0, sizeof(mine));
	if ( me > 0 ) {
		(void)knl_prc_uuid(me, NULL, &mine);
	}
	for ( i = 0; i < n; i++ ) {
		if ( me > 0 && v[i].pid == me ) {
			v[i].flags |= WM_SHARE_OWN | WM_SHARE_SAMEPROG;
		} else if ( me > 0 && v[i].pid > 0 && knl_prc_uuid(v[i].pid, NULL, &other) >= E_OK
			 && ts_uuid_cmp(&mine, &other) == 0 ) {
			v[i].flags |= WM_SHARE_SAMEPROG;
		}
	}

	return n;
}

EXPORT ER wm_grab_rows( INT wid, UINT serial, UW *dst, INT pitch, INT top, INT rows, INT maxw, INT *p_w, INT *p_h )
{
	WMWIN	*w;
	UINT	scale, wpitch;
	INT	ww, wh, ox, oy, x, y;

	if ( dst == NULL || top < 0 || rows <= 0 || maxw <= 0 || pitch < maxw || !knl_wm_up ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL || w->serial != serial ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_NOEXS;
	}
	if ( w->pixels == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OBJ;
	}
	knl_wm_gs_keep(w);				/* a work area shown from a BO: its pixels made to hold it */
	ww = w->work.right - w->work.left;
	wh = w->work.bottom - w->work.top;
	ox = w->work.left - w->outer.left;
	oy = w->work.top - w->outer.top;
	if ( p_w != NULL ) *p_w = ww;
	if ( p_h != NULL ) *p_h = wh;
	if ( maxw > ww ) maxw = ww;
	scale = knl_wm_scale;				/* neither changes while the lock is held */
	wpitch = knl_wm_wpitch;
	for ( y = top; y < top + rows && y < wh; y++ ) {
		UW		*d = dst + (SZ)( y - top ) * pitch;

		if ( scale != 100 ) {
			CONST UW	*s = (CONST UW *)( w->pixels + (UD)disp_dev_of(oy + y, scale) * wpitch );

			for ( x = 0; x < maxw; x++ ) {
				d[x] = s[disp_dev_of(ox + x, scale)];
			}
		} else {
			row_copy(d, (CONST UW *)( w->pixels + (UD)( oy + y ) * wpitch ) + ox, maxw);
		}
	}
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * The screen is about to come to another size (ts_disp_setmode): the
 * lock is taken and kept until knl_wm_screen_changed (or
 * knl_wm_screen_kept when the size could not be had), so that nothing
 * builds the screen in the back buffer that is being replaced, and no
 * window is drawn while its rows are laid again.
 */
LOCAL BOOL	wm_chg_held = FALSE;

EXPORT void knl_wm_screen_changing( void )
{
	if ( !knl_wm_up ) {
		return;
	}
	knl_wm_lk();
	wm_chg_held = TRUE;
}

EXPORT void knl_wm_screen_kept( void )
{
	if ( !knl_wm_up || !wm_chg_held ) {
		return;
	}
	wm_chg_held = FALSE;
	tk_unl_mtx(knl_wm_mtxid);
}

/*
 * Where a window stands on the new screen. One that was as large as the
 * old screen above the message line (全画面表示) is made as large as the
 * new one. Any other is laid from where it was asked to stand (want),
 * not from what an earlier, smaller screen left of it: one asked for
 * inside the old screen, or one a screen made smaller or moved, is kept
 * inside the new, moved up and left as far as it has to be and made
 * smaller only when it is larger than the screen -- so a screen with
 * room again gives it its size and place back; one that stood partly
 * off the old screen keeps at least a corner of its frame on the new one.
 *
 * With screens of their own (10.4.8) a window goes with the screen it
 * stands on (knl_disp_follow), dx, dy: the main screen moves in the view
 * when a screen is put left of it or above it. One whose screen was taken
 * away or moved goes to the main screen (keep), at the same place from
 * its corner, and is kept inside it above the message line. The screen
 * it is on now is on; a window in full screen is made as large as it.
 */
LOCAL void outer_on_screen( CONST WMWIN *w, INT ow, INT oh, INT sw, INT sh, INT mh,
			    INT dx, INT dy, CONST T_DPRECT *on, BOOL keep, T_DPRECT *o )
{
	INT	wide, high, least_w = 0, least_h = 0;
	BOOL	fitted, inside;

	if ( w->full ) {
		if ( on != NULL ) {
			*o = *on;
			return;
		}
		o->left = 0;
		o->top = 0;
		o->right = sw;
		o->bottom = sh;
		return;
	}
	fitted = (BOOL)( w->want.left != w->outer.left || w->want.top != w->outer.top
			 || w->want.right != w->outer.right || w->want.bottom != w->outer.bottom );
	*o = w->outer;
	wide = o->right - o->left;
	high = o->bottom - o->top;
	if ( !fitted && on == NULL && o->left == 0 && o->top == 0 && wide == ow && ( high == oh - mh || high == oh ) ) {
		o->right = sw;
		o->bottom = ( high == oh ) ? sh : sh - mh;
		return;
	}
	*o = w->want;
	wide = o->right - o->left;
	high = o->bottom - o->top;
	inside = (BOOL)( o->left >= 0 && o->top >= 0 && o->right <= ow && o->bottom <= oh );
	o->left += dx;
	o->top += dy;
	(void)wm_least(w->attr, &least_w, &least_h);
	if ( wide > sw ) wide = ( sw > least_w ) ? sw : least_w;
	if ( high > sh - mh ) high = ( sh - mh > least_h ) ? sh - mh : least_h;
	if ( fitted || inside ) {
		if ( o->left + wide > sw ) o->left = sw - wide;
		if ( o->top + high > sh - mh ) o->top = sh - mh - high;
		if ( o->left < 0 ) o->left = 0;
		if ( o->top < 0 ) o->top = 0;
	} else {
		if ( o->left > sw - 64 ) o->left = sw - 64;
		if ( o->top > sh - mh - 24 ) o->top = sh - mh - 24;
		if ( o->top < 0 ) o->top = 0;
	}
	if ( keep && on != NULL ) {
		INT	bottom = on->bottom - mh;

		if ( wide > on->right - on->left ) wide = ( on->right - on->left > least_w ) ? on->right - on->left : least_w;
		if ( high > bottom - on->top ) high = ( bottom - on->top > least_h ) ? bottom - on->top : least_h;
		if ( o->left + wide > on->right ) o->left = on->right - wide;
		if ( o->top + high > bottom ) o->top = bottom - high;
		if ( o->left < on->left ) o->left = on->left;
		if ( o->top < on->top ) o->top = on->top;
	}
	o->right = o->left + wide;
	o->bottom = o->top + high;
}

/*
 * A window's pixels at the scale it was drawn at (from, rows 'fpitch'
 * bytes, standing at view rectangle fo) into its new pixels at the scale
 * now (to, rows knl_wm_wpitch, at o): each new pixel the nearest old one,
 * by the view pixel it belongs to, as far as both reach.
 */
LOCAL void pixels_rescale( UB *to, CONST UB *from, UINT fpitch, UINT fscale,
			   CONST T_DPRECT *o, CONST T_DPRECT *fo )
{
	INT	W = dv(o->right - o->left), H = dv(o->bottom - o->top);
	INT	fw = disp_dev_of(fo->right - fo->left, fscale), fh = disp_dev_of(fo->bottom - fo->top, fscale);
	CONST UINT	scale = knl_wm_scale, wpitch = knl_wm_wpitch;	/* the lock is held */
	INT	X, Y;

	for ( Y = 0; Y < H; Y++ ) {
		INT		fy = disp_dev_of(disp_view_of(Y, scale), fscale);
		UW		*d = (UW *)( to + (UD)Y * wpitch );
		CONST UW	*s = (CONST UW *)( from + (UD)fy * fpitch );

		if ( fy >= fh ) {
			break;
		}
		for ( X = 0; X < W; X++ ) {
			INT	fx = disp_dev_of(disp_view_of(X, scale), fscale);

			if ( fx >= fw ) {
				break;
			}
			d[X] = s[fx];
		}
	}
}

/*
 * The screen came to another size: what is kept of it taken again, and
 * all of it laid. A window's pixels are rows as long as the screen's
 * (knl_wm_win_pages), so every window is given new pixels of the new row
 * length, with what it held copied across as far as it still reaches,
 * after it is put where it stands on the new screen; its program is told
 * it moved, and the environments that draw into it follow it as wm_move
 * makes them.
 */
/*
 * What a change of the screen keeps of each window between laying them
 * and telling their programs is kept in the window itself (chg_*): not
 * on the stack of the task that changed the screen, which goes on to
 * draw every frame again and may make letters of a new size on the way.
 */
#define old(i)		( WMW(i).chg_old )
#define oldpages(i)	( WMW(i).chg_oldpages )
#define resized(i)	( WMW(i).chg_resized )
#define moved(i)	( WMW(i).chg_moved )

EXPORT void knl_wm_screen_changed( void )
{
	T_DISPSPEC	was;
	UINT		was_scale, was_wpitch;
	INT		was_vw, was_vh;
	INT		i, r, rows, bytes, mh, nwin;
	BOOL		multi;

	if ( !knl_wm_up ) {
		return;
	}
	if ( !wm_chg_held ) {
		knl_wm_lk();
	}
	wm_chg_held = FALSE;
	was = knl_wm_spec;
	was_scale = knl_wm_scale;
	was_vw = knl_wm_vw;
	was_vh = knl_wm_vh;
	was_wpitch = knl_wm_wpitch;
	(void)ts_disp_ref(&knl_wm_spec);
	knl_wm_view_take();
	(void)dp_set_scale(knl_wm_sys_gid, knl_wm_scale);
	knl_wm_ghosts_drop();				/* their rows were the old screen's */
	knl_pt_forget();			/* and what the pointer covered */
	knl_dp_screen_changed();
	knl_wm_ground_drop();				/* the screens may stand elsewhere in a view of the same size */
	mh = wm_msg_height();
	nwin = knl_wm_wcap;
	/* screens of their own, now or before: each window goes with the one it is on */
	multi = (BOOL)( ( knl_wm_spec.main_w > 0 && ( knl_wm_spec.main_w != knl_wm_spec.width || knl_wm_spec.main_h != knl_wm_spec.height ) )
			|| ( was.main_w > 0 && ( was.main_w != was.width || was.main_h != was.height ) ) );
	for ( i = 0; i < nwin; i++ ) {
		WMWIN		*w = &WMW(i);
		T_DPRECT	o, on;
		UD		pages;
		UB		*pixels;
		INT		cx, cy, dx = 0, dy = 0;
		BOOL		keep = FALSE;

		old(i) = NULL;
		oldpages(i) = 0;
		resized(i) = moved(i) = FALSE;
		if ( !w->used ) {
			continue;
		}
		w->gs.in_pix = FALSE;		/* its pixels are made again at the new screen's */
		if ( multi ) {
			/* by the middle of where it was asked to stand; one in full screen by where it stood before */
			CONST T_DPRECT	*by = w->full ? &w->full_want : &w->want;
			T_DISPRECT	s;

			cx = ( by->left + by->right ) / 2;
			cy = ( by->top + by->bottom ) / 2;
			dx = cx;
			dy = cy;
			s.left = s.top = 0;
			s.right = knl_wm_vw;
			s.bottom = knl_wm_vh;
			keep = knl_disp_follow(&dx, &dy, &s);
			on.left = s.left;  on.top = s.top;  on.right = s.right;  on.bottom = s.bottom;
			dx -= cx;
			dy -= cy;
			if ( w->full ) {
				/* full screen on the screen it is now on: the one the window's place went to */
				wm_screen_at(( by->left + by->right ) / 2 + dx, ( by->top + by->bottom ) / 2 + dy, &on);
			}
		}
		outer_on_screen(w, was_vw, was_vh, knl_wm_vw, knl_wm_vh, mh, dx, dy, multi ? &on : NULL, keep, &o);
		(void)knl_wm_win_fit_wide(&o);		/* the rows of the new surface may be shorter */
		if ( multi ) {
			/* what it asks for from now on is of the new view */
			if ( keep && !w->full ) {
				w->want = o;
			} else {
				w->want.left += dx;  w->want.right += dx;
				w->want.top += dy;  w->want.bottom += dy;
			}
			if ( w->full ) {
				w->full_want.left += dx;  w->full_want.right += dx;
				w->full_want.top += dy;  w->full_want.bottom += dy;
				w->full_outer.left += dx;  w->full_outer.right += dx;
				w->full_outer.top += dy;  w->full_outer.bottom += dy;
			}
		}
		pages = knl_wm_win_pages(&o);
		pixels = (UB *)knl_vmap(pages, 0);
		if ( pixels == NULL ) {
			w->visible = FALSE;		/* nothing to show it from; its program is told below */
			o = w->outer;
		} else {
			knl_memset(pixels, 0, (SZ)( pages * PAGE_SIZE ));
			if ( w->pixels != NULL && was_scale != knl_wm_scale ) {
				/* until its program draws it again, what it held at the old scale, the nearest pixel */
				pixels_rescale(pixels, w->pixels, was_wpitch, was_scale, &o, &w->outer);
			} else if ( w->pixels != NULL ) {
				rows = o.bottom - o.top;
				if ( rows > w->outer.bottom - w->outer.top ) rows = w->outer.bottom - w->outer.top;
				bytes = ( o.right - o.left ) * (INT)sizeof(UW);
				if ( bytes > ( w->outer.right - w->outer.left ) * (INT)sizeof(UW) ) {
					bytes = ( w->outer.right - w->outer.left ) * (INT)sizeof(UW);
				}
				for ( r = 0; r < dv(rows); r++ ) {
					knl_memcpy(pixels + (UD)r * knl_wm_wpitch, w->pixels + (UD)r * was_wpitch,
						   (SZ)dv(bytes / (INT)sizeof(UW)) * sizeof(UW));
				}
			}
			old(i) = w->pixels;
			oldpages(i) = w->pix_pages;
			w->pixels = pixels;
			w->pix_pages = pages;
		}
		resized(i) = (BOOL)( o.right - o.left != w->outer.right - w->outer.left
				  || o.bottom - o.top != w->outer.bottom - w->outer.top
				  || was_scale != knl_wm_scale );
		moved(i) = (BOOL)( resized(i) || o.left != w->outer.left || o.top != w->outer.top );
		w->mo_dur = 0;
		{
			T_DPRECT	was_o = w->outer, was_w = w->work;

			w->outer = o;
			knl_wm_work_of(&o, w->attr, &w->work);
			if ( pixels != NULL ) {
				knl_wm_uncovered_clear(w, &was_o, &was_w);	/* what it grew by, as wm_move lays it */
			}
		}
		knl_wm_shape_of(w);
		w->dirty = TRUE;
		w->damage.left = 0;
		w->damage.top = 0;
		w->damage.right = w->work.right - w->work.left;
		w->damage.bottom = w->work.bottom - w->work.top;
	}
	knl_msg_screen_changed();
	tk_unl_mtx(knl_wm_mtxid);

	/* the environments follow, then the old pixels go, as wm_move lets them go */
	for ( i = 0; i < nwin; i++ ) {
		WMWIN		*w = &WMW(i);
		T_DPRECT	v;

		if ( !w->used ) {
			continue;
		}
		v = w->work;
		(void)dp_set_scale(w->gid, knl_wm_scale);
		if ( w->pixels != NULL ) {
			dp_set_place(w->gid, w->pixels, knl_wm_wpitch, knl_wm_win_rows(&w->outer), w->outer.left, w->outer.top, &v);
		}
		if ( old(i) != NULL ) {
			knl_vunmap(old(i), oldpages(i));
		}
		knl_wm_draw_frame(w);
		if ( moved(i) ) {
			knl_wmobj_moved(i + 1, resized(i));
		}
	}
	DLOG(WM, (UB *)"wm: screen %d x %d -> %d x %d, the windows laid again\n", (INT)was.width,
		  (INT)was.height, (INT)knl_wm_spec.width, (INT)knl_wm_spec.height);
	if ( was_scale != knl_wm_scale || knl_wm_scale != 100 ) {
		DLOG(WM, (UB *)"wm: drawn at %d%% (was %d%%), a view of %d x %d\n", (INT)knl_wm_scale,
			  (INT)was_scale, knl_wm_vw, knl_wm_vh);
	}
	wm_composite();
}

#undef old
#undef oldpages
#undef resized
#undef moved
