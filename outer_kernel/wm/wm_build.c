/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_build.c
 *	The screen built from the windows (design 10.4): the ground, the
 *	windows' look, their opening and closing, what is carried, and a part
 *	of the screen laid from the back forward
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/look.h>
#include <ts/conf.h>
#include <ts/time.h>
#include "tkernel/pfalloc.h"
#include "wmlayer.h"
#include "wm_int.h"
#include <ts/dlog.h>

/* The outlines of what is being carried, on the screen: wm_ndrag of them, room for wm_dcap */
LOCAL T_DPRECT		*wm_drag = NULL;
LOCAL INT		wm_ndrag = 0, wm_dcap = 0;
/*
 * What each carried thing looks like (wm_set_drag_from), taken off the
 * screen where it lay when the carry began; NULL draws its outline. A
 * picture is laid only where the outline given is of its size. There are
 * wm_npict of them, for the first outlines.
 */
#define WM_DRAG_PX_MAX	( 4 * 1024 * 1024 )	/* pixels of all of them together */
LOCAL UW		**wm_dpx = NULL;
LOCAL INT		*wm_dpw = NULL, *wm_dph = NULL;
LOCAL INT		wm_npict = 0;

/* The pictures of the carried things let go (under the lock) */
LOCAL void drag_pict_free( void )
{
	INT	i;

	for ( i = 0; i < wm_npict; i++ ) {
		if ( wm_dpx[i] != NULL ) Kfree(wm_dpx[i]);
	}
	if ( wm_dpx != NULL ) Kfree(wm_dpx);
	if ( wm_dpw != NULL ) Kfree(wm_dpw);
	if ( wm_dph != NULL ) Kfree(wm_dph);
	wm_dpx = NULL;
	wm_dpw = wm_dph = NULL;
	wm_npict = 0;
}

/* Whether carried thing k is laid as its picture (under the lock) */
LOCAL BOOL drag_pict( INT k )
{
	return (BOOL)( k < wm_npict && wm_dpx[k] != NULL && wm_drag[k].right - wm_drag[k].left == wm_dpw[k]
		    && wm_drag[k].bottom - wm_drag[k].top == wm_dph[k] );
}

/* A picture laid over every window (wm_set_loupe), NULL none */
LOCAL UW		*wm_loupe = NULL;
LOCAL T_DPRECT		wm_loupe_at;
LOCAL BOOL		wm_loupe_on = FALSE;
LOCAL T_WMSTAT		wm_count;

/* The picture the windows stand on */
LOCAL CONST UW		*wm_wall = NULL;
LOCAL INT		wm_wall_w = 0, wm_wall_h = 0;
LOCAL UINT		wm_wall_mode = WM_WALL_TILE;

/*
 * The ground, worked out once.
 *
 * Every screen begins with the desk laid down under the windows. Doing
 * that from the picture each time means a division and a look-up for
 * every pixel of the screen, which is a million of each before a single
 * window has been drawn -- and none of it changes between one screen
 * and the next. So it is worked out into a run of pixels the size of
 * the screen, and laying the desk becomes a copy of whole rows.
 *
 * It is thrown away rather than rebuilt when the picture, the colours
 * or the size of the screen change; the next screen builds it again.
 */
LOCAL UW		*wm_ground = NULL;
LOCAL UD		wm_ground_pages = 0;
LOCAL INT		wm_ground_w = 0, wm_ground_h = 0;
LOCAL UW		wm_ground_desk = 0;	/* the desk's colour it was worked out with */
LOCAL UINT		wm_ground_gen = 0;	/* counted up each time it is worked out */
LOCAL BOOL		wm_ground_told = FALSE;	/* a ground that could not be made, said once */

EXPORT void knl_wm_ground_drop( void )
{
	if ( wm_ground != NULL ) {
		knl_vunmap((UB *)wm_ground, wm_ground_pages);
		wm_ground = NULL;
		wm_ground_pages = 0;
		wm_ground_w = wm_ground_h = 0;
	}
}

LOCAL void ground_make( void )
{
	UW	desk = wm_look(WM_LOOK_DESK);
	INT	sw = (INT)knl_wm_spec.width, sh = (INT)knl_wm_spec.height;
	INT	x, y, ox = 0, oy = 0, i, vx, vy, vw, vh;
	CONST UINT	scale = knl_wm_scale;		/* the lock is held: read once for all the pixels */
	SZ	want;

	if ( wm_ground != NULL && wm_ground_w == sw && wm_ground_h == sh
	  && wm_ground_desk == desk ) {
		return;
	}
	knl_wm_ground_drop();
	wm_ground_desk = desk;
	if ( sw <= 0 || sh <= 0 ) {
		return;
	}
	want = (SZ)sw * sh * sizeof(UW);
	wm_ground_pages = (UD)( ( want + 4095 ) / 4096 );
	wm_ground = (UW *)knl_vmap((UD)wm_ground_pages, 0);
	if ( wm_ground == NULL ) {
		wm_ground_pages = 0;
		if ( !wm_ground_told ) {
			wm_ground_told = TRUE;
			DLOG(WM, (UB *)"wm: no room for the ground of %d x %d (%ld pages): the desk is laid without the wallpaper\n",
				  sw, sh, (D)( ( want + 4095 ) / 4096 ));
		}
		return;				/* drawn the long way this time */
	}
	wm_ground_w = sw;
	wm_ground_h = sh;
	wm_ground_gen++;

	/* screens of different sizes leave parts of the back buffer no screen shows: the desk's colour */
	if ( ts_disp_screens() > 1 ) {
		for ( x = 0; x < sw * sh; x++ ) {
			wm_ground[x] = desk;
		}
	}
	/* a picture laid as it is, or in tiles, is laid in view pixels, each as large as the scale makes it */
	for ( i = 0; ts_disp_screen(i, &vx, &vy, &vw, &vh) >= E_OK; i++ ) {
		INT	dx0 = disp_dev_of(vx, scale), dw = disp_dev_of(vx + vw, scale) - dx0;
		INT	dy0 = disp_dev_of(vy, scale), dh = disp_dev_of(vy + vh, scale) - dy0;

		if ( dy0 + dh > sh ) dh = sh - dy0;

		ox = oy = 0;
		if ( wm_wall != NULL && wm_wall_mode == WM_WALL_CENTRE ) {
			ox = (vw - wm_wall_w) / 2;
			oy = (vh - wm_wall_h) / 2;
		}
		for ( y = 0; y < dh; y++ ) {
			UW	*p = wm_ground + (SZ)( dy0 + y ) * sw + dx0;

			if ( wm_wall == NULL ) {
				for ( x = 0; x < dw && dx0 + x < sw; x++ ) {
					*p++ = desk;
				}
				continue;
			}
			for ( x = 0; x < dw && dx0 + x < sw; x++, p++ ) {
				INT	wx, wy;

				switch ( wm_wall_mode ) {
				case WM_WALL_CENTRE:
					wx = disp_view_of(x, scale) - ox;
					wy = disp_view_of(y, scale) - oy;
					if ( wx < 0 || wx >= wm_wall_w
					  || wy < 0 || wy >= wm_wall_h ) {
						*p = desk;
						continue;
					}
					break;
				case WM_WALL_FIT:
					wx = ( dw > 0 ) ? x * wm_wall_w / dw : 0;
					wy = ( dh > 0 ) ? y * wm_wall_h / dh : 0;
					break;
				default:
					wx = disp_view_of(x, scale) % wm_wall_w;
					wy = disp_view_of(y, scale) % wm_wall_h;
					break;
				}
				*p = wm_wall[(SZ)wy * wm_wall_w + wx];
			}
		}
	}
}

/*
 * One of the windows' look (LK_LOOK..LK_OPA_WHOLE) set, within the range
 * the machine's settings give it (cf_look_items): 1 when it changed, 0
 * when it already was that, or an error. The shapes follow a change of
 * the corners and of the switch; what is on the screen is built again
 * by the caller, once for however many were set.
 */
EXPORT ER knl_wm_look( UINT num, INT value )
{
	CONST CF_ITEM	*it = cf_look_look(num);
	INT		i;

	if ( it == NULL || value < it->lo || value > it->hi ) {
		return E_PAR;
	}
	if ( wm_num(num, it->dflt) == value ) {
		return 0;
	}
	if ( !knl_wm_up ) {
		(void)knl_look_setting(num, (UW)value);
		return 1;
	}
	knl_wm_lk();
	(void)knl_look_setting(num, (UW)value);
	if ( num == LK_ROUND || num == LK_LOOK ) {
		for ( i = 0; i < knl_wm_wcap; i++ ) {
			if ( WMW(i).used ) {
				knl_wm_shape_of(&WMW(i));
			}
		}
	}
	if ( ( num == LK_BLUR || num == LK_LOOK ) && value == 0 ) {
		cp_release();			/* the room the spread kept */
	}
	knl_wm_gone_all();
	tk_unl_mtx(knl_wm_mtxid);

	return 1;
}

EXPORT ER wm_set( UINT num, INT value )
{
	ER	er;

	if ( cf_look_look(num) != NULL ) {
		er = knl_wm_look(num, value);
		return ( er < E_OK ) ? er : E_OK;
	}
	if ( value < 0 ) {
		return E_PAR;
	}
	knl_wm_lk();
	er = wm_set_look(num, (UW)value);
	tk_unl_mtx(knl_wm_mtxid);

	return er;
}

EXPORT INT wm_get( UINT num )
{
	return wm_num(num, -1);
}

/*
 * A scheme put on: the colours written, then every window drawn again
 * -- its frame here, and its work area by saying the whole of it needs
 * drawing, which is how the program that owns it hears that the
 * colours it drew with have changed.
 */
EXPORT ER wm_set_scheme( UINT n )
{
	INT	i;
	ER	er;

	knl_wm_lk();
	er = knl_look_scheme(n);
	if ( er < E_OK ) {
		tk_unl_mtx(knl_wm_mtxid);
		return er;
	}
	knl_wm_ground_drop();				/* the kept ground is out of date */
	knl_wm_gone_all();
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		WMWIN	*w = &WMW(i);

		if ( !w->used ) {
			continue;
		}
		knl_wm_draw_frame(w);
		w->dirty = TRUE;
		w->damage.left = 0;
		w->damage.top = 0;
		w->damage.right = w->work.right - w->work.left;
		w->damage.bottom = w->work.bottom - w->work.top;
	}
	tk_unl_mtx(knl_wm_mtxid);
	knl_msg_restyle();

	return E_OK;
}

EXPORT ER wm_set_wall( CONST UW *pixels, INT w, INT h, UINT mode )
{
	if ( pixels != NULL && ( w <= 0 || h <= 0 || mode > WM_WALL_FIT ) ) {
		return E_PAR;
	}
	knl_wm_lk();
	wm_wall = pixels;
	wm_wall_w = ( pixels != NULL ) ? w : 0;
	wm_wall_h = ( pixels != NULL ) ? h : 0;
	wm_wall_mode = mode;
	knl_wm_ground_drop();				/* the kept ground is out of date */
	if ( knl_wm_up ) knl_wm_gone_all();
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT INT knl_wm_within( INT v, INT lo, INT hi )
{
	return ( v < lo ) ? lo : ( v > hi ) ? hi : v;
}

/* The most a setting of the windows' look may be (lib/libconf cf_look_items) */
LOCAL INT look_hi( UINT num )
{
	CONST CF_ITEM	*it = cf_look_look(num);

	return ( it != NULL ) ? it->hi : 0;
}

EXPORT void knl_wm_look_now( LOOKNOW *l )
{
	UINT	from = (UINT)wm_num(LK_FROM, 1);

	knl_memset(l, 0, sizeof(*l));
	l->opa = 255;
	if ( wm_num(LK_LOOK, 1) == 0 ) {
		return;
	}
	l->opa = (UINT)knl_wm_within(wm_num(LK_OPACITY, 255), 0, 255);
	l->whole = (BOOL)( wm_num(LK_OPA_WHOLE, 0) != 0 );
	l->wash = (UW)wm_num(LK_WASH, 0) & 0x00FFFFFFU;
	l->wash_str = ( ( from & 1 ) != 0 ) ? 0 : (UINT)knl_wm_within(wm_num(LK_WASH_STR, 0), 0, 255);
	l->bar_wash = (UW)wm_num(LK_BAR_WASH, 0) & 0x00FFFFFFU;
	l->bar_str = ( ( from & 2 ) != 0 ) ? 0 : (UINT)knl_wm_within(wm_num(LK_BAR_STR, 0), 0, 255);
	l->round = knl_wm_within(wm_num(LK_ROUND, 0), 0, look_hi(LK_ROUND));
	l->dx = knl_wm_within(wm_num(LK_SHD_DX, 4), -32, 32);
	l->dy = knl_wm_within(wm_num(LK_SHD_DY, 4), -32, 32);
	l->size = knl_wm_within(wm_num(LK_SHD_SIZE, 2), 0, 32);
	l->dark = (UINT)knl_wm_within(wm_num(LK_SHD_DARK, 0), 0, 255);
	l->blur = knl_wm_within(wm_num(LK_BLUR, 0), 0, look_hi(LK_BLUR));
	l->motion = knl_wm_within(wm_num(LK_MOTION, 0), 0, 2000);
}

/*
 * A window as the stages lay it (compose.c). The look is on the windows
 * with a frame: a menu or a list that pops up has none, draws its own
 * shadow and stays as it drew itself. The program's own opacity and
 * tint are on every window, as they always were.
 */
LOCAL void cp_of_view( CONST LOOKNOW *l, CONST T_DPRECT *outer, CONST T_DPRECT *work,
		       UINT attr, CONST UB *pixels, UINT opacity, UW tint, UINT tint_str,
		       T_CPWIN *cp )
{
	BOOL	fx = (BOOL)( ( attr & ( WM_ATTR_FRAME | WM_ATTR_TITLE ) ) != 0 );
	UINT	a = ( opacity > 255 ) ? 255 : opacity;

	knl_memset(cp, 0, sizeof(*cp));
	cp->outer = *outer;
	cp->work = *work;
	cp->band = *outer;
	cp->band.bottom = ( ( attr & WM_ATTR_TITLE ) != 0 ) ? work->top : outer->top;
	cp->pixels = pixels;
	cp->pitch = knl_wm_spec.pitch;
	if ( fx ) {
		a = a * l->opa / 255U;
	}
	cp->a_frame = a;
	cp->a_work = ( fx && l->whole ) ? a : 255;
	cp->keyed = (BOOL)( ( attr & WM_ATTR_POPUP ) != 0 );
	cp->tint = tint;
	cp->tint_str = tint_str;
	if ( fx ) {
		cp->round = l->round;
		cp->wash = l->wash;
		cp->wash_str = l->wash_str;
		cp->bar_wash = l->bar_wash;
		cp->bar_str = l->bar_str;
		cp->blur = l->blur;
		cp->shd_dx = l->dx;
		cp->shd_dy = l->dy;
		cp->shd_size = l->size;
		cp->shd_dark = l->dark;
	}
	cp->shown = *outer;
	cp->fade = 255;
}

/*
 * A window as the stages lay it, in the pixels of the screen: where it
 * stands and its parts as its own pixels lie on the screen, and the
 * look's lengths (the corners, the shadow, the spread) at the scale.
 */
LOCAL void cp_of( CONST LOOKNOW *l, CONST T_DPRECT *outer, CONST T_DPRECT *work,
		  UINT attr, CONST UB *pixels, UINT opacity, UW tint, UINT tint_str,
		  T_CPWIN *cp )
{
	T_DPRECT	o, d;

	cp_of_view(l, outer, work, attr, pixels, opacity, tint, tint_str, cp);
	cp->pitch = knl_wm_wpitch;
	if ( knl_wm_scale == 100 ) {
		return;
	}
	o = cp->outer;
	win_dev(&o, &d);
	in_win_dev(&o, &d, &cp->work, &cp->work);
	in_win_dev(&o, &d, &cp->band, &cp->band);
	cp->outer = d;
	cp->shown = d;
	/* in the screen's pixels, as large as the scale makes them (compose.c works out its tables for any) */
	cp->round = dv(cp->round);
	cp->blur = dv(cp->blur);
	cp->shd_dx = dv(cp->shd_dx);
	cp->shd_dy = dv(cp->shd_dy);
	cp->shd_size = dv(cp->shd_size);
}

/* ---------------------------------------------------------------- opening and closing */

/*
 * A window that opens comes from a little smaller and fainter, and one
 * that closes goes the same way out, over LK_MOTION milliseconds. How
 * far it has come is worked out from the clock whenever the screen is
 * built, so a machine that cannot keep up shows fewer steps rather than
 * a slower motion. A task of this file builds the part of the screen
 * the motion covers until it is over.
 *
 * A window that closes lets go of everything at once but its pixels,
 * which stay as a ghost laid over the screen until its motion is over.
 */
#define MO_SCALE0	236		/* how large it starts or ends, of 256 */
#define MO_FADE0	72		/* how much of it shows then */
#define MO_TICK		16		/* ms between the steps */
#define GHOST_MAX	8

typedef struct {
	BOOL		used;
	UB		*pixels;
	UD		pages;
	T_DPRECT	outer, work;
	UINT		attr;
	UINT		opacity;
	UW		tint;
	UINT		tint_str;
	UD		t0;
	UINT		dur;
} GHOST;

LOCAL GHOST	wm_ghost[GHOST_MAX];
EXPORT ID	knl_wm_mo_tsk = 0;

EXPORT UD knl_wm_now_ms( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return ( (UD)(UW)t.hi << 32 ) | (UW)t.lo;
}

/* How far a motion has come, 0..255: quickly at first, settling at the end */
LOCAL UINT mo_part( UD t0, UINT dur, UD now )
{
	UD	gone = ( now > t0 ) ? now - t0 : 0;
	UINT	p, q;

	if ( dur == 0 || gone >= dur ) {
		return 255;
	}
	p = (UINT)( gone * 255U / dur );
	q = 255U - p;
	return 255U - q * q / 255U * q / 255U;
}

LOCAL void mo_place( T_CPWIN *cp, UINT e, BOOL closing )
{
	INT	w = cp->outer.right - cp->outer.left, h = cp->outer.bottom - cp->outer.top;
	INT	s = closing ? 256 - ( 256 - MO_SCALE0 ) * (INT)e / 255
			    : MO_SCALE0 + ( 256 - MO_SCALE0 ) * (INT)e / 255;
	INT	nw = w * s / 256, nh = h * s / 256;

	cp->shown.left = cp->outer.left + ( w - nw ) / 2;
	cp->shown.top = cp->outer.top + ( h - nh ) / 2;
	cp->shown.right = cp->shown.left + nw;
	cp->shown.bottom = cp->shown.top + nh;
	cp->fade = closing ? 255U - ( 255U - MO_FADE0 ) * e / 255U
			   : MO_FADE0 + ( 255U - MO_FADE0 ) * e / 255U;
}

/* A window as the stages lay it now, its own outline and its motion with it */
EXPORT void knl_wm_win_cp( CONST WMWIN *w, CONST LOOKNOW *l, UD now, T_CPWIN *cp )
{
	cp_of(l, &w->outer, &w->work, w->attr, w->pixels, w->opacity, w->tint, w->tint_str, cp);
	if ( w->own != NULL ) {
		cp->shape = ( knl_wm_scale != 100 ) ? w->shape_dev : w->shape;
		cp->round = 0;
	}
	if ( w->mo_dur != 0 ) {
		mo_place(cp, mo_part(w->mo_t0, w->mo_dur, now), FALSE);
	}
}

LOCAL void ghost_cp( CONST GHOST *g, CONST LOOKNOW *l, UD now, T_CPWIN *cp )
{
	cp_of(l, &g->outer, &g->work, g->attr, g->pixels, g->opacity, g->tint, g->tint_str, cp);
	mo_place(cp, mo_part(g->t0, g->dur, now), TRUE);
}

/* How far a window reaches on the screen, its shadow with it */
EXPORT void knl_wm_reach_of( CONST WMWIN *w, T_DPRECT *r )
{
	LOOKNOW		l;
	T_CPWIN		cp;
	T_DPRECT	s;

	knl_wm_look_now(&l);
	cp_of_view(&l, &w->outer, &w->work, w->attr, w->pixels, w->opacity, 0, 0, &cp);
	*r = w->outer;
	if ( cp_shadow_extent(&cp, &s) ) {
		if ( s.left < r->left )     r->left = s.left;
		if ( s.top < r->top )       r->top = s.top;
		if ( s.right > r->right )   r->right = s.right;
		if ( s.bottom > r->bottom ) r->bottom = s.bottom;
	}
}

/*
 * The windows on their way in or out carried a step on: the screen
 * under them built again, a window that has arrived left as it is and a
 * ghost that has gone let go of. Whether any are still on their way.
 */
LOCAL BOOL mo_step( void )
{
	T_DPRECT	r;
	PARTS		p;
	LOOKNOW		look;
	UB		*drop[GHOST_MAX];
	UD		drop_pages[GHOST_MAX];
	BOOL		more = FALSE;
	UD		now = knl_wm_now_ms();
	INT		i, nd = 0;

	p.n = 0;
	knl_wm_lk();
	knl_wm_look_now(&look);
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		WMWIN	*w = &WMW(i);

		if ( !w->used || w->mo_dur == 0 ) {
			continue;
		}
		knl_wm_reach_of(w, &r);
		if ( now >= w->mo_t0 + w->mo_dur ) {
			w->mo_dur = 0;		/* arrived: laid as itself from now on */
		} else {
			more = TRUE;
		}
		knl_wm_spread_add(&p, &r, &look, now);
	}
	for ( i = 0; i < GHOST_MAX; i++ ) {
		GHOST	*g = &wm_ghost[i];

		if ( !g->used ) {
			continue;
		}
		r = g->outer;
		if ( now >= g->t0 + g->dur ) {
			g->used = FALSE;
			drop[nd] = g->pixels;
			drop_pages[nd++] = g->pages;
		} else {
			more = TRUE;
		}
		knl_wm_spread_add(&p, &r, &look, now);
	}
	tk_unl_mtx(knl_wm_mtxid);

	if ( p.n > 0 ) {
		(void)knl_wm_ask(0, &p);		/* the compositor builds it; nothing waits */
	}
	for ( i = 0; i < nd; i++ ) {
		knl_vunmap(drop[i], drop_pages[i]);
	}
	return more;
}

EXPORT void knl_wm_mo_task( INT stacd, void *exinf )
{
	for ( ;; ) {
		(void)tk_slp_tsk(TMO_FEVR);
		while ( mo_step() ) {
			(void)tk_dly_tsk(MO_TICK);
		}
	}
}

EXPORT void knl_wm_mo_wake( void )
{
	if ( knl_wm_mo_tsk > 0 ) {
		(void)tk_wup_tsk(knl_wm_mo_tsk);
	}
}

/*
 * A window that closes kept as a ghost, its pixels taken from it: TRUE
 * when it was, and the pixels are the ghost's to let go of. Called with
 * the lock held.
 */
EXPORT BOOL knl_wm_ghost_of( WMWIN *w )
{
	LOOKNOW	l;
	INT	i;

	knl_wm_look_now(&l);
	if ( l.motion <= 0 || knl_wm_mo_tsk <= 0 || !SHOWN(w) || w->pixels == NULL
	  || ( w->attr & ( WM_ATTR_FRAME | WM_ATTR_TITLE ) ) == 0 ) {
		return FALSE;
	}
	for ( i = 0; i < GHOST_MAX && wm_ghost[i].used; i++ ) ;
	if ( i == GHOST_MAX ) {
		return FALSE;
	}
	wm_ghost[i].pixels = w->pixels;
	wm_ghost[i].pages = w->pix_pages;
	wm_ghost[i].outer = w->outer;
	wm_ghost[i].work = w->work;
	wm_ghost[i].attr = w->attr;
	wm_ghost[i].opacity = w->opacity;
	wm_ghost[i].tint = w->tint;
	wm_ghost[i].tint_str = w->tint_str;
	wm_ghost[i].t0 = knl_wm_now_ms();
	wm_ghost[i].dur = (UINT)l.motion;
	wm_ghost[i].used = TRUE;
	w->pixels = NULL;
	w->pix_pages = 0;

	return TRUE;
}

/* Every ghost let go of at once: the screen they were laid on is gone */
EXPORT void knl_wm_ghosts_drop( void )
{
	INT	i;

	for ( i = 0; i < GHOST_MAX; i++ ) {
		if ( wm_ghost[i].used ) {
			wm_ghost[i].used = FALSE;
			knl_vunmap(wm_ghost[i].pixels, wm_ghost[i].pages);
		}
	}
}

/* ---------------------------------------------------------------- screen */

/*
 * The part of a window nothing behind it shows through, which a window
 * behind it may be left out under: the whole of it when it is solid,
 * its work area when only its frame is seen through, less the rows of
 * its round corners; none when it is seen through all over, is on its
 * way in, has an outline of its own or pops up (a menu draws round
 * itself what it does not cover). FALSE for none.
 */
LOCAL BOOL solid_of( CONST WMWIN *f, CONST LOOKNOW *l, UD now, T_DPRECT *r )
{
	T_CPWIN	cp;
	INT	rad;

	if ( !SHOWN(f) || ( f->attr & WM_ATTR_POPUP ) != 0 || f->own != NULL ) {
		return FALSE;
	}
	knl_wm_win_cp(f, l, now, &cp);
	if ( CP_MOVING(&cp) || cp.a_work < 255 ) {
		return FALSE;
	}
	/* in pixels of the screen, as what it is laid over is */
	*r = ( cp.a_frame < 255 ) ? cp.work : cp.outer;
	rad = cp_round_of(&cp.outer, cp.round);
	if ( r->top < cp.outer.top + rad )       r->top = cp.outer.top + rad;
	if ( r->bottom > cp.outer.bottom - rad ) r->bottom = cp.outer.bottom - rad;

	return ( r->left < r->right && r->top < r->bottom );
}

/* How many windows seen through and spread stand within 'near' of a part of the screen */
LOCAL INT seen_through_near( CONST T_DPRECT *box, CONST LOOKNOW *l, UD now, INT near )
{
	T_CPWIN		cp;
	T_DPRECT	r;
	INT		i, n = 0;

	for ( i = 0; i < knl_wm_wcap; i++ ) {
		CONST WMWIN	*w = &WMW(i);

		if ( !w->used || !SHOWN(w) ) {
			continue;
		}
		knl_wm_win_cp(w, l, now, &cp);
		if ( cp.blur <= 0 || ( cp.a_frame >= 255 && cp.a_work >= 255 ) ) {
			continue;
		}
		r = cp.outer;			/* in pixels of the screen, as box is */
		r.left -= near;  r.top -= near;  r.right += near;  r.bottom += near;
		if ( rect_cut(&r, box) ) {
			n++;
		}
	}
	return n;
}

/*
 * What the windows' look asks of whoever builds the screen (CP_FX_*): a
 * look beyond solid and square makes a part dearer on the processor, and
 * a spread dearer again, differently on the GPU.
 */
LOCAL UINT look_fx( CONST LOOKNOW *l )
{
	UINT	fx = 0;

	if ( l->opa < 255 || l->whole || l->wash_str != 0 || l->bar_str != 0
	  || l->round > 0 || l->dark != 0 || l->blur > 0 ) {
		fx |= CP_FX_LOOK;
	}
	if ( l->blur > 0 && ( l->opa < 255 || l->whole ) ) {
		fx |= CP_FX_BLUR;
	}
	return fx;
}

/*
 * Whether the window at place z of the order, visible and with pixels,
 * is laid into 'abox': its description in 'cp'. Not when no part of it
 * or its shadow is there, nor when a window in front of it covers all
 * of that with a solid part (counted when 'count').
 */
LOCAL BOOL lay_test( CONST WMWIN *w, INT z, CONST LOOKNOW *look, UD now, CONST T_DPRECT *abox,
		     T_CPWIN *cp, BOOL count )
{
	T_DPRECT	vis;
	INT		fz;

	knl_wm_win_cp(w, look, now, cp);

	/* how far it reaches, with its shadow */
	vis = cp->shown;
	if ( !CP_MOVING(cp) ) {
		T_DPRECT	s;

		if ( cp_shadow_extent(cp, &s) ) {
			if ( s.left < vis.left )     vis.left = s.left;
			if ( s.top < vis.top )       vis.top = s.top;
			if ( s.right > vis.right )   vis.right = s.right;
			if ( s.bottom > vis.bottom ) vis.bottom = s.bottom;
		}
	}
	if ( !rect_cut(&vis, abox) ) {
		return FALSE;			/* no part of it is being built */
	}

	/* anything in front whose solid part covers the whole of that */
	for ( fz = z - 1; fz >= 0; fz-- ) {
		WMWIN		*f = knl_wm_win_at_z(fz);
		T_DPRECT	s;

		if ( f != NULL && solid_of(f, look, now, &s) && rect_covers(&s, &vis) ) {
			if ( count ) {
				wm_count.windows_skipped++;
			}
			return FALSE;
		}
	}
	return TRUE;
}

/* The windows handed to the GPU, and those the processor lays together, under the lock */
LOCAL T_CPWIN		wm_gcp[CP_GPU_MAX];
LOCAL T_CPWIN		wm_lcp[CP_LAY_MAX];

/*
 * How wide a margin a part of the screen needs round it for what is
 * spread near it: as far as a spread reaches for each window seen
 * through and spread that stands within that of it, since what a window
 * spreads is what the windows under it left, and theirs reaches as far
 * again. 0 when nothing near is spread or the part is the whole screen.
 * The same width says how far a change spreads out: a pixel of a window
 * seen through changes when what lies within it under the window does.
 */
LOCAL INT spread_margin( CONST T_DPRECT *box, CONST LOOKNOW *look, UD now )
{
	INT	sw = (INT)knl_wm_spec.width, sh = (INT)knl_wm_spec.height;
	INT	reach, n, margin = 0;

	if ( look->blur <= 0
	  || ( box->left <= 0 && box->top <= 0 && box->right >= sw && box->bottom >= sh ) ) {
		return 0;
	}
	reach = cp_spread_reach(dv(look->blur));
	for ( n = seen_through_near(box, look, now, reach); n * reach > margin;
	      n = seen_through_near(box, look, now, margin) ) {
		margin = n * reach;
	}
	return margin;
}

/*
 * A part of the screen whose content changed, with it as much round it
 * as a window seen through and spread over it shows the change in: a
 * part built alone then comes out as the whole screen built would.
 * Called with the lock held.
 */
EXPORT void knl_wm_spread_add( PARTS *p, CONST T_DPRECT *r, CONST LOOKNOW *look, UD now )
{
	T_DPRECT	g = *r, d;
	INT		m;

	/* the margin is the screen's pixels: as many view pixels as cover them */
	scr_dev(r, &d);
	m = spread_margin(&d, look, now);
	if ( knl_wm_scale != 100 ) {
		m = (INT)( ( (UINT)m * 100 + knl_wm_scale - 1 ) / knl_wm_scale );
	}

	g.left -= m;   g.top -= m;
	g.right += m;  g.bottom += m;
	knl_wm_parts_add(p, &g);
}

/*
 * One part of the screen as it is to be built: what is built and sent,
 * that with the margin round it a spread needs (built for the spread and
 * put back as it was), and the GPU when the GPU builds it.
 */
typedef struct {
	T_DPRECT	box;
	T_DPRECT	abox;
	CONST T_CPGPU	*gpu;
} PLAN;

LOCAL BOOL gs_lay_test( CONST WMWIN *w, INT z, CONST LOOKNOW *look, UD now, CONST T_DPRECT *abox,
			T_CPWIN *cp, BOOL count );

/*
 * A picture in view pixels laid over the view rectangle at, within the
 * part box of the screen's pixels: each of its pixels as large as a
 * view pixel is. Rows of the picture are 'pw' long.
 */
LOCAL void pict_scaled( UB *back, CONST T_DPRECT *box, CONST T_DPRECT *at, CONST UW *px, INT pw )
{
	T_DPRECT	e;
	INT		x, y;
	CONST UINT	scale = knl_wm_scale, pitch = knl_wm_spec.pitch;	/* the lock is held */

	e.left = dv(at->left);  e.top = dv(at->top);
	e.right = dv(at->right);  e.bottom = dv(at->bottom);
	if ( px == NULL || !rect_cut(&e, box) ) {
		return;
	}
	for ( y = e.top; y < e.bottom; y++ ) {
		UW		*p = (UW *)( back + (UBINT)y * pitch );
		CONST UW	*s = px + (SZ)( disp_view_of(y, scale) - at->top ) * pw - at->left;

		for ( x = e.left; x < e.right; x++ ) {
			p[x] = s[disp_view_of(x, scale)];
		}
	}
}

/*
 * One part of the screen built afresh, from the ground up, with the
 * outlines of what is carried over it. Called with the lock held, the
 * screen held and the pointer taken up from it if it lay there.
 */
LOCAL void build_part( CONST PLAN *pl, UB *back, CONST LOOKNOW *look, UD now )
{
	WMWIN		*w;
	BOOL		laid, kept = FALSE;
	T_DPRECT	box = pl->box, abox = pl->abox;
	T_CPDST		dst;
	T_CPWIN		cp;
	UD		t0 = 0, t1;
	INT		z, x, y, i, gdone = -1, seen, nl;
	INT		sw = (INT)knl_wm_spec.width, sh = (INT)knl_wm_spec.height;
	CONST T_CPGPU	*gpu = pl->gpu;
	WMWIN		*fw = knl_wm_full_front();	/* the message line under it */

	if ( cp_gpu_get() != NULL ) {
		(void)ts_get_mono(&t0);
	}
	if ( abox.left != box.left || abox.top != box.top
	  || abox.right != box.right || abox.bottom != box.bottom ) {
		kept = cp_margin_keep(back, knl_wm_spec.pitch, &abox, &box);
		if ( !kept ) {
			abox = box;
		}
	}

	/*
	 * What was built is what has changed. Saying otherwise leaves the
	 * ground in the back buffer and never on the screen, and what the
	 * person then sees around the windows is whatever was in the card's
	 * memory when the machine started.
	 */
	{
		T_DISPRECT	all;

		all.left = box.left;  all.top = box.top;
		all.right = box.right;  all.bottom = box.bottom;
		ts_disp_damage(&all);
	}

	dst.back = back;
	dst.pitch = knl_wm_spec.pitch;
	dst.box = abox;
	dst.rows = sh;

	/* the ground and the windows up to the first that pops up, on the GPU */
	if ( gpu != NULL && wm_ground != NULL ) {
		INT	n = 0;

		for ( z = knl_wm_nopen - 1; z >= 0 && n < CP_GPU_MAX; z-- ) {
			w = knl_wm_win_at_z(z);
			if ( w == NULL || !SHOWN(w) || w->pixels == NULL ) {
				continue;
			}
			if ( ( w->attr & WM_ATTR_POPUP ) != 0 || IS_AID(w) || w == fw ) {
				break;			/* the message line goes under it */
			}
			if ( lay_test(w, z, look, now, &abox, &wm_gcp[n], FALSE) ) {
				n++;
			}
			if ( n < CP_GPU_MAX && gs_lay_test(w, z, look, now, &abox, &wm_gcp[n], FALSE) ) {
				n++;			/* the BO its work area is shown from, just in front of it */
			}
		}
		gdone = gpu->lay(&dst, wm_ground, (UINT)sw * sizeof(UW), wm_ground_gen, wm_gcp, n);
	}

	if ( gdone < 0 ) {
		INT	wide = abox.right - abox.left;

		if ( wm_ground != NULL ) {
			for ( y = abox.top; y < abox.bottom; y++ ) {
				cp_copy((UW *)( back + (UBINT)y * knl_wm_spec.pitch ) + abox.left,
					wm_ground + (SZ)y * sw + abox.left, wide);
			}
		} else {
			UW	desk = wm_look(WM_LOOK_DESK);

			/* no room to keep it: the plain desk, laid straight */
			for ( y = abox.top; y < abox.bottom; y++ ) {
				UW	*p = (UW *)(back + (UBINT)y * knl_wm_spec.pitch);

				for ( x = abox.left; x < abox.right; x++ ) {
					p[x] = desk;
				}
			}
		}
	}

	/*
	 * The windows up to the first that pops up are laid together, each
	 * where those in front of it leave it to show (cp_lay); the menus
	 * over the message line one by one
	 */
	laid = FALSE;
	seen = 0;
	nl = 0;
	for ( z = knl_wm_nopen - 1; z >= 0; z-- ) {
		INT	k;

		w = knl_wm_win_at_z(z);
		if ( w == NULL || !SHOWN(w) || w->pixels == NULL ) {
			continue;
		}
		if ( !laid && ( ( w->attr & WM_ATTR_POPUP ) != 0 || IS_AID(w) || w == fw ) ) {
			/* the message line over the windows, under the menus, the input aids and a window in full screen */
			cp_lay(&dst, wm_lcp, nl);
			nl = 0;
			knl_msg_lay(back, knl_wm_spec.pitch, &abox);
			laid = TRUE;
		}
		/* the window, and then the BO its work area is shown from, as the GPU's list has them */
		for ( k = 0; k < 2; k++ ) {
			if ( k == 0 ? !lay_test(w, z, look, now, &abox, &cp, TRUE)
				    : !gs_lay_test(w, z, look, now, &abox, &cp, TRUE) ) {
				continue;
			}
			wm_count.windows_drawn++;
			if ( seen++ < gdone ) {
				continue;		/* the GPU laid it */
			}
			if ( laid ) {
				cp_window(&dst, &cp);
				continue;
			}
			if ( nl >= CP_LAY_MAX ) {
				cp_lay(&dst, wm_lcp, nl);
				nl = 0;
			}
			wm_lcp[nl++] = cp;
		}
	}
	cp_lay(&dst, wm_lcp, nl);

	/* the windows that have closed, on their way out over the rest */
	for ( i = 0; i < GHOST_MAX; i++ ) {
		if ( wm_ghost[i].used ) {
			ghost_cp(&wm_ghost[i], look, now, &cp);
			cp_moving(&dst, &cp);
		}
	}
	if ( !laid ) {
		knl_msg_lay(back, knl_wm_spec.pitch, &abox);
	}
	if ( kept ) {
		cp_margin_put(back, knl_wm_spec.pitch, &abox, &box);
	}

	/*
	 * What is being carried, over every window: the outline of each
	 * thing, drawn by turning each pixel on its edge to its opposite.
	 * It belongs to no window -- it goes wherever the hand takes it,
	 * across windows and the ground between them -- so it is laid on
	 * the screen, like the pointer, and not into any window's pixels.
	 * Only inside the part, which was built afresh: a pixel turned
	 * there is turned once whatever other part also holds it.
	 */
	{
		INT	k;

		for ( k = 0; k < wm_ndrag; k++ ) {
			T_DPRECT	e[4], d = wm_drag[k];
			INT		j, t = 1;

			if ( knl_wm_scale != 100 ) {
				/* in pixels of the screen, the line as wide as a view pixel */
				if ( drag_pict(k) ) {
					pict_scaled(back, &box, &wm_drag[k], wm_dpx[k], wm_dpw[k]);
					continue;
				}
				d.left = dv(d.left);  d.top = dv(d.top);
				d.right = dv(d.right);  d.bottom = dv(d.bottom);
				t = dv(1);
			}
			if ( drag_pict(k) ) {
				/* the thing itself, as it looked where it was taken */
				e[0] = d;
				if ( rect_cut(&e[0], &box) ) {
					for ( y = e[0].top; y < e[0].bottom; y++ ) {
						UW	*p = (UW *)(back + (UBINT)y * knl_wm_spec.pitch);
						CONST UW *s = wm_dpx[k] + (UBINT)( y - d.top ) * (UBINT)wm_dpw[k] - d.left;

						for ( x = e[0].left; x < e[0].right; x++ ) {
							p[x] = s[x];
						}
					}
				}
				continue;
			}
			e[0].left = d.left;  e[0].right = d.right;
			e[0].top = d.top;    e[0].bottom = d.top + t;
			e[1].left = d.left;  e[1].right = d.right;
			e[1].top = d.bottom - t;  e[1].bottom = d.bottom;
			e[2].left = d.left;  e[2].right = d.left + t;
			e[2].top = d.top + t;  e[2].bottom = d.bottom - t;
			e[3].left = d.right - t;  e[3].right = d.right;
			e[3].top = d.top + t;  e[3].bottom = d.bottom - t;
			for ( j = 0; j < 4; j++ ) {
				if ( !rect_cut(&e[j], &box) ) {
					continue;
				}
				for ( y = e[j].top; y < e[j].bottom; y++ ) {
					UW	*p = (UW *)(back + (UBINT)y * knl_wm_spec.pitch);

					for ( x = e[j].left; x < e[j].right; x++ ) {
						p[x] ^= 0x00FFFFFFU;
					}
				}
			}
		}
	}

	/* the picture over every window, after the outlines, as it was given */
	if ( wm_loupe_on && knl_wm_scale != 100 ) {
		pict_scaled(back, &box, &wm_loupe_at, wm_loupe, wm_loupe_at.right - wm_loupe_at.left);
	} else if ( wm_loupe_on ) {
		T_DPRECT	e = wm_loupe_at;
		INT		lw = wm_loupe_at.right - wm_loupe_at.left;

		if ( rect_cut(&e, &box) ) {
			for ( y = e.top; y < e.bottom; y++ ) {
				UW	*p = (UW *)(back + (UBINT)y * knl_wm_spec.pitch);
				CONST UW *s = wm_loupe + (UBINT)( y - wm_loupe_at.top ) * lw - wm_loupe_at.left;

				for ( x = e.left; x < e.right; x++ ) {
					p[x] = s[x];
				}
			}
		}
	}

	wm_count.parts++;
	wm_count.pixels += part_area(&abox);
	if ( cp_gpu_get() != NULL ) {
		(void)ts_get_mono(&t1);
		cp_gpu_get()->note(gdone >= 0, &box, ( t1 - t0 ) / 1000);
	}
}

/*
 * The counts written to the console now and then while the screen is
 * being built, as so much a second: what was built, what was sent, and
 * how often the pointer moved with nothing built for it.
 */
#define WM_STATS_MS	60000

LOCAL UD		wm_st_t0 = 0;
LOCAL T_WMSTAT		wm_st_was;
LOCAL T_DISPSTAT	wm_st_dwas;

/*
 * Whether it is time the counts were written, and what they came to
 * since they last were: taken with the lock held, written after it is
 * let go of, since writing to the console is slow.
 */
typedef struct {
	UD		secs;
	T_WMSTAT	w;
	T_DISPSTAT	d;
	UD		hidden;		/* pixels of windows left out under others */
} WMSTATS;

LOCAL UD		wm_st_hid;

LOCAL BOOL stats_take( UD now, WMSTATS *o )
{
	T_DISPSTAT	ds;

	if ( wm_st_t0 == 0 ) {
		wm_st_t0 = now;
		wm_st_was = wm_count;
		wm_st_hid = cp_hidden();
		(void)ts_disp_stat(&wm_st_dwas);
		return FALSE;
	}
	if ( now - wm_st_t0 < WM_STATS_MS ) {
		return FALSE;
	}
	(void)ts_disp_stat(&ds);
	o->secs = ( now - wm_st_t0 ) / 1000;
	o->w.composites = wm_count.composites - wm_st_was.composites;
	o->w.parts = wm_count.parts - wm_st_was.parts;
	o->w.pixels = wm_count.pixels - wm_st_was.pixels;
	o->w.ptr_moves = wm_count.ptr_moves - wm_st_was.ptr_moves;
	o->w.ptr_built = wm_count.ptr_built - wm_st_was.ptr_built;
	o->d.sends = ds.sends - wm_st_dwas.sends;
	o->d.rects = ds.rects - wm_st_dwas.rects;
	o->d.pixels = ds.pixels - wm_st_dwas.pixels;
	o->d.send_us = ds.send_us - wm_st_dwas.send_us;
	o->d.flips = ds.flips - wm_st_dwas.flips;
	o->d.waits = ds.waits - wm_st_dwas.waits;
	o->d.wait_us = ds.wait_us - wm_st_dwas.wait_us;
	o->hidden = cp_hidden() - wm_st_hid;
	wm_st_t0 = now;
	wm_st_was = wm_count;
	wm_st_hid = cp_hidden();
	wm_st_dwas = ds;
	return ( o->w.composites != 0 || o->w.ptr_moves != 0 );
}

LOCAL void stats_print( CONST WMSTATS *o )
{
	UD	s = ( o->secs != 0 ) ? o->secs : 1;
	UD	ns = ( o->d.sends != 0 ) ? o->d.sends : 1;
	UD	nw = ( o->d.waits != 0 ) ? o->d.waits : 1;

	DLOG(WM, (UB *)"wm: in %ld s: %ld builds (%ld parts), %ld kpx built, %ld kpx/s, "
		  "%ld kpx of windows hidden and left out; "
		  "%ld rects sent, %ld kpx, %ld kpx/s; pointer moved %ld times, %ld with something built; "
		  "%ld sends of %ld us each, %ld flips, %ld waited for a flip, %ld us each\n",
		  o->secs, o->w.composites, o->w.parts, o->w.pixels / 1000, o->w.pixels / 1000 / s,
		  o->hidden / 1000,
		  o->d.rects, o->d.pixels / 1000, o->d.pixels / 1000 / s, o->w.ptr_moves, o->w.ptr_built,
		  o->d.sends, o->d.send_us / ns, o->d.flips, o->d.waits, o->d.wait_us / nw);
}

/*
 * How far in from each edge of each corner the lines run parallel to
 * it, for bending them round the corners: the frame's strip, from the
 * outline to the work area, where the edge is plain, but where a
 * scroll bar fills the strip or the title band lies along the top only
 * the outline and the line inside it (the bar and the band are not
 * lines, and the band carries the pictogram). The work area is never
 * among them: what a program draws there -- a panel's buttons, a
 * border round its sheet -- is not lines of the frame, and drawn again
 * from the edges it would be bent out of shape near a large corner; it
 * is only cut where the frame's curve passes over it.
 */
LOCAL void frame_lines( CONST WMWIN *w, CONST T_DPRECT *wd, T_CPLINES *ln )
{
	T_DPRECT	wk;
	INT		l, r, t, b;

	win_dev(&w->work, &wk);
	l = wk.left - wd->left;
	r = wd->right - wk.right;
	t = wk.top - wd->top;
	b = wd->bottom - wk.bottom;
	/* the outline and the line inside it, as many pixels as they cover */
	if ( ( w->attr & WM_ATTR_LBAR ) != 0 ) l = dv(2);
	if ( ( w->attr & WM_ATTR_RBAR ) != 0 ) r = dv(2);
	if ( ( w->attr & WM_ATTR_TITLE ) != 0 ) t = dv(2);
	if ( ( w->attr & WM_ATTR_BBAR ) != 0 ) b = dv(2);
	ln->side[0] = l;  ln->end[0] = t;
	ln->side[1] = r;  ln->end[1] = t;
	ln->side[2] = l;  ln->end[2] = b;
	ln->side[3] = r;  ln->end[3] = b;
}

/*
 * The parts of the screen asked for built afresh, each by itself, and
 * the pointer brought to where it is now.
 *
 * Each part is laid the same way -- the ground, then the windows from
 * the back forward -- because a screen built two different ways is two
 * different screens. Each window goes down in the stages of compose.c:
 * its shadow, what shows through it spread, its pixels mixed over that
 * and its frame washed. A window that some single window in front of
 * it covers with a solid part, its shadow and all, is not laid down at
 * all, which is what the order is for; of the rest, each is laid only
 * where the windows in front of it do not lay their pixels solid over
 * it (compose.c cp_lay).
 *
 * Where a GPU composites (compose.h T_CPGPU), each part is put to it on
 * its own: one large enough to be worth it is widened to the GPU's step
 * and the GPU lays the ground and the windows up to the first that pops
 * up, the stages here the rest over them; a small one is built here.
 * A spread needs what lies round what it spreads, so when a window seen
 * through stands near a part, a margin as wide as the spread reaches is
 * built round it as well, from the ground up like the rest, and what
 * the back buffer held there is put back afterwards.
 *
 * The pointer lies in the back buffer with what it covers kept
 * (pointer.c). It is taken up first when a part to be built (with its
 * margin) touches it, or when it is to be laid elsewhere, in another
 * shape or not at all; it is laid again last, over the outlines of
 * what is carried. With no part asked for this moves the pointer and
 * nothing else: two small squares sent and no window laid.
 */
EXPORT ER knl_wm_compose_parts( CONST PARTS *ask )
{
	PLAN		plan[WM_PARTS];
	T_DPRECT	box, was, want;
	LOOKNOW		look;
	UD		now;
	UB		*back;
	CONST T_CPGPU	*gpu;
	BOOL		on, wanted, lift, moved, print, fprint;
	INT		i, z, np = 0, sw, sh, margin;
	WMSTATS		st;
	WMFRAMES	fs;
	UD		t0, t1, t2;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	(void)ts_get_mono(&t0);
	ts_disp_hold();
	knl_wm_lk();
	back = (UB *)ts_disp_buffer();		/* under the lock: the screen's size may change */
	if ( back == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		ts_disp_release();
		return E_NOEXS;
	}
	sw = (INT)knl_wm_spec.width;
	sh = (INT)knl_wm_spec.height;
	knl_wm_look_now(&look);
	now = knl_wm_now_ms();

	gpu = cp_gpu_get();
	if ( gpu != NULL && wm_num(LK_GPU, 1) == 0 ) {
		gpu = NULL;
	}
	for ( i = 0; i < ask->n; i++ ) {
		PLAN	*pl = &plan[np];

		scr_dev(&ask->r[i], &box);	/* the parts are in view pixels, the build in the screen's */
		if ( box.left < 0 )    box.left = 0;
		if ( box.top < 0 )     box.top = 0;
		if ( box.right > sw )  box.right = sw;
		if ( box.bottom > sh ) box.bottom = sh;
		if ( box.right <= box.left || box.bottom <= box.top ) {
			continue;			/* nothing of it is on the screen */
		}
		np++;

		/*
		 * What the GPU builds starts on a whole number of its steps,
		 * so a part it builds is widened to that: a part built wider
		 * is the same screen, and goes to the screen with the rest.
		 */
		pl->gpu = ( gpu != NULL && gpu->wants(&box, look_fx(&look)) ) ? gpu : NULL;
		if ( pl->gpu != NULL && pl->gpu->align > 1 ) {
			INT	a = (INT)pl->gpu->align;

			box.left -= box.left % a;
			box.right += ( a - box.right % a ) % a;
			if ( box.right > sw ) box.right = sw;
		}
		pl->box = box;
		pl->abox = box;
		margin = spread_margin(&box, &look, now);
		if ( margin > 0 ) {
			pl->abox.left -= margin;    pl->abox.top -= margin;
			pl->abox.right += margin;   pl->abox.bottom += margin;
			if ( pl->abox.left < 0 )    pl->abox.left = 0;
			if ( pl->abox.top < 0 )     pl->abox.top = 0;
			if ( pl->abox.right > sw )  pl->abox.right = sw;
			if ( pl->abox.bottom > sh ) pl->abox.bottom = sh;
			if ( pl->gpu != NULL && pl->gpu->align > 1 ) {
				pl->abox.left -= pl->abox.left % (INT)pl->gpu->align;
			}
		}
	}

	/* the pointer: where it lies, where it is to lie, and whether it is in the way */
	on = knl_pt_on(&was);
	wanted = knl_pt_want(&want);
	lift = ( on && !( wanted && knl_pt_fresh(&want) ) );
	for ( i = 0; on && !lift && i < np; i++ ) {
		lift = rect_meets(&was, &plan[i].abox);
	}
	if ( np == 0 && !lift && ( on || !wanted ) ) {
		tk_unl_mtx(knl_wm_mtxid);
		ts_disp_release();
		return E_OK;			/* nothing changed at all */
	}
	moved = ( wanted && ( !on || was.left != want.left || was.top != want.top
			      || was.right != want.right ) );
	if ( lift ) {
		T_DISPRECT	d;

		knl_pt_lift(back, knl_wm_spec.pitch, sw, sh);
		d.left = was.left;  d.top = was.top;
		d.right = was.right;  d.bottom = was.bottom;
		ts_disp_damage(&d);
	}

	if ( np > 0 ) {
		ground_make();
		knl_wm_gs_ready(&look, now);

		/*
		 * The frames' lines bent round the corners, in the windows' own
		 * pixels, before anything reads them: what a program drew into
		 * a corner since is put right, and the GPU and the processor
		 * read the same pixels
		 */
		if ( look.round > 0 ) {
			for ( z = 0; z < knl_wm_nopen; z++ ) {
				WMWIN		*w = knl_wm_win_at_z(z);
				T_DPRECT	wd;

				if ( w == NULL || !w->visible || w->pixels == NULL || w->own != NULL
				  || ( w->attr & ( WM_ATTR_FRAME | WM_ATTR_TITLE ) ) == 0 ) {
					continue;
				}
				win_dev(&w->outer, &wd);
				for ( i = 0; i < np; i++ ) {
					if ( rect_meets(&wd, &plan[i].abox) ) {
						T_CPLINES	ln;

						frame_lines(w, &wd, &ln);
						cp_corner_lines(w->pixels, knl_wm_wpitch, &wd,
								dv(look.round), &ln);
						break;
					}
				}
			}
		}
		for ( i = 0; i < np; i++ ) {
			build_part(&plan[i], back, &look, now);
		}
		wm_count.composites++;
	}

	/* the pointer goes on last, over everything */
	if ( wanted && !knl_pt_on(NULL) ) {
		T_DISPRECT	d;

		knl_pt_lay(back, knl_wm_spec.pitch, sw, sh, &want);
		d.left = want.left;  d.top = want.top;
		d.right = want.right;  d.bottom = want.bottom;
		ts_disp_damage(&d);
	}
	if ( moved ) {
		wm_count.ptr_moves++;
		if ( np > 0 ) {
			wm_count.ptr_built++;
		}
	}
	print = stats_take(now, &st);
	fprint = knl_wm_frames_take(now, &fs);
	tk_unl_mtx(knl_wm_mtxid);
	(void)ts_get_mono(&t1);
	ts_disp_release();
	(void)ts_get_mono(&t2);
	knl_wm_frames_lay(( t1 - t0 ) / 1000, ( t2 - t1 ) / 1000);
	if ( print ) {
		stats_print(&st);
	}
	if ( fprint ) {
		knl_wm_frames_print(&fs);
	}

	return E_OK;
}

/*
 * The BO shown as the stages lay it: a window with no frame over the
 * work area from its corner, as far as the BO reaches, solid, its pixels
 * the BO's pages, its rows the BO's. FALSE when nothing of it is in the
 * work area.
 */
LOCAL BOOL gs_cp( CONST WMWIN *w, T_CPWIN *cp )
{
	CONST WMGSURF	*g = &w->gs;

	knl_memset(cp, 0, sizeof(*cp));
	cp->outer.left = w->work.left;
	cp->outer.top = w->work.top;
	cp->outer.right = w->work.left + g->w;
	cp->outer.bottom = w->work.top + g->h;
	if ( cp->outer.right > w->work.right )   cp->outer.right = w->work.right;
	if ( cp->outer.bottom > w->work.bottom ) cp->outer.bottom = w->work.bottom;
	if ( cp->outer.right <= cp->outer.left || cp->outer.bottom <= cp->outer.top ) {
		return FALSE;
	}
	cp->work = cp->outer;
	cp->band = cp->outer;
	cp->band.bottom = cp->band.top;
	cp->pixels = g->kva[g->shown];
	cp->pitch = g->pitch;
	cp->a_frame = 255;
	cp->a_work = 255;
	cp->shown = cp->outer;
	cp->fade = 255;
	return TRUE;
}

/*
 * As lay_test, for the BO laid in front of the window at place z: its
 * description in 'cp', FALSE when nothing of it is in 'abox' or what is
 * there is covered by a solid window in front.
 */
LOCAL BOOL gs_lay_test( CONST WMWIN *w, INT z, CONST LOOKNOW *look, UD now, CONST T_DPRECT *abox,
			T_CPWIN *cp, BOOL count )
{
	T_DPRECT	vis;
	INT		fz;

	if ( !w->gs.laid || !gs_cp(w, cp) ) {
		return FALSE;
	}
	vis = cp->outer;
	if ( !rect_cut(&vis, abox) ) {
		return FALSE;
	}
	for ( fz = z - 1; fz >= 0; fz-- ) {
		WMWIN		*f = knl_wm_win_at_z(fz);
		T_DPRECT	s;

		if ( f != NULL && solid_of(f, look, now, &s) && rect_covers(&s, &vis) ) {
			if ( count ) {
				wm_count.windows_skipped++;
			}
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * The pages the window layer keeps between screens and lets go of only
 * when what they were worked out for changes: the ground (the desk and
 * its picture, the size of the screen) and the room of the spread
 * (compose.c). The first screen built with them makes them, and they
 * stay after the windows that screen showed are gone. A test that
 * counts free pages around such screens counts these with the free ones.
 */
EXPORT UD knl_wm_kept_pages( void )
{
	UD	n;

	knl_wm_lk();
	n = wm_ground_pages + cp_kept_pages();
	tk_unl_mtx(knl_wm_mtxid);

	return n;
}

/* The four edges of each outline, as parts of the screen */
LOCAL void drag_parts( PARTS *p, CONST T_DPRECT *r, INT n )
{
	T_DPRECT	e;
	INT		i;

	for ( i = 0; i < n; i++ ) {
		if ( drag_pict(i) ) {
			knl_wm_parts_add(p, &r[i]);	/* a picture covers all of it */
			continue;
		}
		e = r[i];
		e.bottom = e.top + 1;
		knl_wm_parts_add(p, &e);
		e = r[i];
		e.top = e.bottom - 1;
		knl_wm_parts_add(p, &e);
		e = r[i];
		e.right = e.left + 1;
		knl_wm_parts_add(p, &e);
		e = r[i];
		e.left = e.right - 1;
		knl_wm_parts_add(p, &e);
	}
}

/*
 * The outlines of what is being carried, in screen coordinates, or none
 * (n 0). The edges where they were and where they are now are built
 * again, and nothing else: what lies inside an outline is not touched
 * by it. Returns once they are on the screen.
 */
EXPORT ER wm_set_drag( CONST T_DPRECT *r, INT n )
{
	PARTS	p;
	INT	i;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( n < 0 || ( n > 0 && r == NULL ) ) {
		return E_PAR;
	}
	p.n = 0;
	knl_wm_lk();
	if ( n > wm_dcap ) {
		/* room for the outlines, as many as there are */
		T_DPRECT	*nd = (T_DPRECT *)Kmalloc((SZ)n * sizeof(T_DPRECT));

		if ( nd == NULL ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_NOMEM;
		}
		for ( i = 0; i < wm_ndrag; i++ ) nd[i] = wm_drag[i];
		if ( wm_drag != NULL ) Kfree(wm_drag);
		wm_drag = nd;
		wm_dcap = n;
	}
	drag_parts(&p, wm_drag, wm_ndrag);
	for ( i = 0; i < n; i++ ) {
		wm_drag[i] = r[i];
	}
	wm_ndrag = n;
	drag_parts(&p, wm_drag, wm_ndrag);
	if ( n == 0 ) {
		drag_pict_free();	/* the carry is over */
	}
	tk_unl_mtx(knl_wm_mtxid);

	if ( p.n == 0 ) {
		return E_OK;
	}
	knl_wm_wait_built(knl_wm_ask(0, &p));

	return E_OK;
}

EXPORT BOOL knl_wm_carrying( void )
{
	BOOL	on;

	if ( !knl_wm_up ) {
		return FALSE;
	}
	knl_wm_lk();
	on = (BOOL)( wm_ndrag > 0 );
	tk_unl_mtx(knl_wm_mtxid);

	return on;
}

/*
 * What the things about to be carried look like: each rectangle of the
 * screen (where the thing lies now, in screen coordinates) copied as it
 * is shown, without the pointer, to be laid in place of the outline
 * wm_set_drag gives for it at the same place in the list. A rectangle
 * not wholly on the screen, or past WM_DRAG_PX_MAX pixels in all, keeps
 * its outline. They are let go with the outlines (wm_set_drag n 0).
 */
EXPORT ER wm_set_drag_from( CONST T_DPRECT *r, INT n )
{
	UW	**px = NULL;
	INT	*pw = NULL, *ph = NULL;
	INT	i, w, h;
	SZ	total = 0;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( n < 0 || ( n > 0 && r == NULL ) ) {
		return E_PAR;
	}
	if ( n > 0 ) {
		px = (UW **)Kmalloc((SZ)n * sizeof(UW *));
		pw = (INT *)Kmalloc((SZ)n * sizeof(INT));
		ph = (INT *)Kmalloc((SZ)n * sizeof(INT));
		if ( px == NULL || pw == NULL || ph == NULL ) {
			if ( px != NULL ) Kfree(px);
			if ( pw != NULL ) Kfree(pw);
			if ( ph != NULL ) Kfree(ph);
			return E_NOMEM;		/* the outlines are drawn as outlines */
		}
	}
	for ( i = 0; i < n; i++ ) {
		px[i] = NULL;
		w = r[i].right - r[i].left;
		h = r[i].bottom - r[i].top;
		if ( w <= 0 || h <= 0 || r[i].left < 0 || r[i].top < 0
		  || r[i].right > knl_wm_vw || r[i].bottom > knl_wm_vh
		  || total + (SZ)w * h > WM_DRAG_PX_MAX ) {
			continue;
		}
		px[i] = (UW *)Kmalloc((SZ)w * h * sizeof(UW));
		if ( px[i] == NULL ) {
			continue;
		}
		if ( wm_grab_screen(px[i], w, &r[i], FALSE) < E_OK ) {
			Kfree(px[i]);
			px[i] = NULL;
			continue;
		}
		total += (SZ)w * h;
	}
	for ( i = 0; i < n; i++ ) {
		pw[i] = r[i].right - r[i].left;
		ph[i] = r[i].bottom - r[i].top;
	}
	knl_wm_lk();
	drag_pict_free();
	wm_dpx = px;
	wm_dpw = pw;
	wm_dph = ph;
	wm_npict = n;
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * A picture of w by h pixels laid on the screen with its corner at
 * (x, y), over every window and the outlines, or none (px NULL). Where
 * it was and where it is now are built again. Returns once it is on the
 * screen.
 */
EXPORT ER wm_set_loupe( CONST UW *px, INT w, INT h, INT x, INT y )
{
	PARTS	p;
	INT	i;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( px != NULL && ( w <= 0 || h <= 0 || w > WM_LOUPE_MAX || h > WM_LOUPE_MAX ) ) {
		return E_PAR;
	}
	if ( px != NULL && wm_loupe == NULL ) {
		wm_loupe = (UW *)Kmalloc((SZ)WM_LOUPE_MAX * WM_LOUPE_MAX * sizeof(UW));
		if ( wm_loupe == NULL ) {
			return E_NOMEM;
		}
	}
	p.n = 0;
	knl_wm_lk();
	if ( wm_loupe_on ) {
		knl_wm_parts_add(&p, &wm_loupe_at);
	}
	wm_loupe_on = (BOOL)( px != NULL );
	if ( px != NULL ) {
		for ( i = 0; i < w * h; i++ ) {
			wm_loupe[i] = px[i];
		}
		wm_loupe_at.left = x;
		wm_loupe_at.top = y;
		wm_loupe_at.right = x + w;
		wm_loupe_at.bottom = y + h;
		knl_wm_parts_add(&p, &wm_loupe_at);
	}
	tk_unl_mtx(knl_wm_mtxid);

	if ( p.n == 0 ) {
		return E_OK;
	}
	knl_wm_wait_built(knl_wm_ask(0, &p));

	return E_OK;
}

EXPORT ER wm_stat( T_WMSTAT *st )
{
	if ( !knl_wm_up || st == NULL ) {
		return E_NOEXS;
	}
	*st = wm_count;

	return E_OK;
}
