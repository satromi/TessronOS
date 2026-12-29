/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_int.h
 *	Inside the window manager: the windows, the lock and the calls the
 *	files it is made of share, and nothing else reads
 *
 *	  wm.c		the table of windows, the lock, the view; opening,
 *			closing, moving; start-up and checking
 *	  wm_order.c	the order, subordinate windows, the keys' window
 *	  wm_ses.c	the login gate and the sessions
 *	  wm_event.c	what is pressed where, and the input read
 *	  wm_frame.c	the frame, its bars and band, the outline
 *	  wm_surf.c	what a process draws a work area in: its surface, BOs
 *	  wm_build.c	a part of the screen built from the windows
 *	  wm_comp.c	what is to be built, and the compositor's task
 *	  wm_screen.c	the screens, copies of them, a change of their size
 *
 *	What is said to need the lock is read and written between
 *	knl_wm_lk() and tk_unl_mtx(knl_wm_mtxid).
 */

#ifndef __WM_INT_H__
#define __WM_INT_H__

#include <ts/wm.h>
#include <ts/dp.h>
#include <ts/disp.h>
#include <ts/ob.h>
#include <ts/gpu.h>
#include "../../lib/libcompose/compose.h"

/* ---------------------------------------------------------------- the windows */

/* A surface a process draws a window's work area in (wm_surf_get) */
typedef struct {
	UB		*kva;		/* NULL: none */
	UD		pages;
	UBINT		uva;		/* where its process has it */
	ID		pid;
	INT		w, h;		/* pixels; rows w long */
	UW		serial;
} WMSURF;

/*
 * A work area shown from two BOs of the GPU (wm_gsurf_set): the BOs, a
 * reference held to each and the kernel's view of their pages; the one
 * shown, and the one to be shown once no job of the GPU uses it, with
 * the rectangles it changed. While the window is solid and stands
 * still at the scale of 100, the BO shown is laid over the work area
 * itself and the window's own pixels there are not kept up (laid);
 * otherwise it is copied into them (in_pix says they hold it).
 */
typedef struct {
	struct gpubo	*bo[OB_GS_BUFS];	/* NULL: none given */
	UB		*kva[OB_GS_BUFS];
	ID		pid;		/* the process that gave them */
	INT		w, h;		/* pixels */
	UINT		pitch;
	INT		shown;		/* -1 none yet */
	UW		shown_serial;
	INT		wait;		/* -1 none */
	UW		wait_serial;
	INT		wait_builds;	/* builds that found the one waiting still being drawn */
	BOOL		whole;		/* the one waiting changed all of it */
	INT		nrect;		/* else these */
	T_DPRECT	rect[OB_GS_RECTS];
	BOOL		in_pix;		/* the window's own pixels hold the one shown */
	BOOL		laid;		/* the last build laid the one shown over the work area */
} WMGSURF;

typedef struct {
	BOOL		used;
	UINT		attr;
	T_DPRECT	outer;		/* screen coordinates */
	/*
	 * Where the window was asked to stand: the rectangle it was opened
	 * with or its program placed it at (wm_place), or the one the person
	 * moved it to or gave it. A screen too small for it makes outer
	 * smaller or moves it; a screen with room for it again gives it this
	 * back (outer_on_screen). A move that keeps the size of a window the
	 * screen made smaller moves this along and keeps its size.
	 */
	T_DPRECT	want;
	T_DPRECT	work;		/* worked out from outer and attr */
	T_DPPOINT	scroll;
	INT		gid;
	INT		z;		/* 0 is nearest the viewer */
	INT		parent;		/* a subordinate window's window, kept just in front of it; 0 none */
	BOOL		visible;
	/*
	 * A subordinate window put out of sight because its group is not the
	 * one in use (knl_wm_subs_away): shown as far as its program knows, and
	 * shown again when its group is. visible is FALSE while it is.
	 */
	BOOL		away;
	char		*title;		/* the name in its band, whole (Kmalloc), NULL for none */
	INT		pict;		/* the picture in the band, by number */
	ID		owner;		/* whose pictures and panels are looked in */
	UW		*icon;		/* the icon of the object it stands for, or NULL */
	INT		icon_w, icon_h;

	UB		*pixels;	/* this window's own */
	UD		pix_pages;
	BOOL		dirty;
	T_DPRECT	damage;		/* in work area coordinates */
	T_WMBAR		bar[WM_BAR_MAX];
	T_DPRGN		*shape;		/* NULL: the plain rectangle */
	T_DPRGN		*own;		/* the outline it was given, or NULL */
	T_DPRGN		*shape_dev;	/* the outline it was given, in its pixels where the scale is not 100 */
	UINT		opacity;	/* the program's own: 255, nothing behind it shows */
	UW		tint;		/* laid over the frame before mixing */
	UINT		tint_str;	/* 0: no tint at all */
	UD		mo_t0;		/* when its opening began (ms) */
	UINT		mo_dur;		/* and how long it takes; 0: not opening */
	UW		serial;		/* which opening of its number this is */
	WMSURF		surf;		/* what its process draws in, if any */
	WMGSURF		gs;		/* the BOs its work area is shown from, if any */
	ID		mktsk;		/* the task that opened it */
	ID		mkpid;		/* and its process, 0 none */
	ID		ses;		/* the session it belongs to (design 10.4.12): its process's,
					   for a window of the kernel's the one the opening task works
					   for, a subordinate window its window's, the login screens 0 */
	BOOL		drawn;		/* its process has shown what it drew in it (wm_mark_drawn, wm_surf_put) */
	UINT		rgroup;		/* the group of windows opened together it is one of (wm_set_rank); 0 none */
	UINT		rank;		/* and its place in it: a higher one stands in front */
	INT		wid;		/* its number: its place in the table, from 1 */
	/* what a change of the screen keeps of it between laying the windows and telling their programs */
	UB		*chg_old;
	UD		chg_oldpages;
	BOOL		chg_resized, chg_moved;
	/*
	 * Full screen (wm_full): the work area is the whole screen, over the
	 * message line, with no frame, band or bars. What it was before is
	 * kept, and given back when it leaves full screen.
	 */
	BOOL		full;
	UINT		full_attr;
	T_DPRECT	full_outer, full_want;
	/* where a finger presses at once (wm_obj_press_area), read without the lock; NULL none */
	struct PRESSTBL	*press;
} WMWIN;
typedef struct PRESSTBL PRESSTBL;

/* The table of the windows, by number - 1, and how many it has room for (wm.c) */
IMPORT WMWIN		**knl_wm_wtbl;
IMPORT INT		knl_wm_wcap;

#define WMW(i)		( *knl_wm_wtbl[(i)] )

/* The windows open; the window layer is up; its lock (wm.c) */
IMPORT INT		knl_wm_nopen;
IMPORT BOOL		knl_wm_up;
IMPORT ID		knl_wm_mtxid;

IMPORT void knl_wm_lk( void );

/* ---------------------------------------------------------------- the view */

/* The screen, its scale, the view's size and the bytes of a row of a window's pixels (wm.c) */
IMPORT T_DISPSPEC	knl_wm_spec;
IMPORT UINT		knl_wm_scale;
IMPORT INT		knl_wm_vw, knl_wm_vh;
IMPORT UINT		knl_wm_wpitch;

IMPORT void knl_wm_view_take( void );

/* A length or a place in view pixels as pixels of the screen */
Inline INT dv( INT v )
{
	return disp_dev_of(v, knl_wm_scale);
}

/* Where a window standing at view rectangle o stands on the screen, in pixels */
Inline void win_dev( CONST T_DPRECT *o, T_DPRECT *d )
{
	d->left = dv(o->left);
	d->top = dv(o->top);
	d->right = d->left + dv(o->right - o->left);
	d->bottom = d->top + dv(o->bottom - o->top);
}

/* A view rectangle within a window at o, standing at d, as pixels of the screen */
Inline void in_win_dev( CONST T_DPRECT *o, CONST T_DPRECT *d, CONST T_DPRECT *r, T_DPRECT *out )
{
	out->left = d->left + dv(r->left - o->left);
	out->top = d->top + dv(r->top - o->top);
	out->right = d->left + dv(r->right - o->left);
	out->bottom = d->top + dv(r->bottom - o->top);
}

/*
 * A view rectangle of the screen as the pixels of the screen it may
 * touch: a pixel more on each side, since a window's pixels are placed
 * from its own corner and may lie one pixel off the screen's reckoning
 */
Inline void scr_dev( CONST T_DPRECT *r, T_DPRECT *d )
{
	if ( knl_wm_scale == 100 ) {
		*d = *r;
		return;
	}
	d->left = dv(r->left) - 1;
	d->top = dv(r->top) - 1;
	d->right = dv(r->right) + 1;
	d->bottom = dv(r->bottom) + 1;
}

/* ---------------------------------------------------------------- rectangles, rows of pixels, parts of the screen */

Inline BOOL rect_cut( T_DPRECT *r, CONST T_DPRECT *by )
{
	if ( by->left   > r->left )   r->left   = by->left;
	if ( by->top    > r->top )    r->top    = by->top;
	if ( by->right  < r->right )  r->right  = by->right;
	if ( by->bottom < r->bottom ) r->bottom = by->bottom;

	return ( r->left < r->right && r->top < r->bottom );
}

Inline BOOL rect_covers( CONST T_DPRECT *a, CONST T_DPRECT *b )
{
	return ( a->left <= b->left && a->top <= b->top
	      && a->right >= b->right && a->bottom >= b->bottom );
}

Inline BOOL rect_meets( CONST T_DPRECT *a, CONST T_DPRECT *b )
{
	return ( a->left < b->right && b->left < a->right
	      && a->top < b->bottom && b->top < a->bottom );
}

/* A row of pixels, a word at a time: the two rows need not lie alike against eight bytes */
Inline void row_copy( UW *d, CONST UW *s, INT n )
{
	for ( ; n >= 4; n -= 4, d += 4, s += 4 ) {
		d[0] = s[0];
		d[1] = s[1];
		d[2] = s[2];
		d[3] = s[3];
	}
	for ( ; n > 0; n-- ) {
		*d++ = *s++;
	}
}

/* ---------------------------------------------------------------- parts of the screen */

/*
 * What is to be built, as a few separate rectangles rather than one
 * round all of them: a caret blinking at the top left and a window
 * drawn in at the bottom right are two small parts, not the screen
 * between them. Two that overlap or lie close together are joined when
 * the rectangle round both is at most WM_PART_SLACK pixels larger than
 * the two are, because each part built costs a walk of the windows
 * besides its pixels. When the list is full, a new rectangle is joined
 * to the one it adds least to. Parts may overlap: each is built from
 * the ground up, so a pixel built twice comes out the same.
 */
#define WM_PARTS	16

typedef struct {
	INT		n;
	T_DPRECT	r[WM_PARTS];
} PARTS;

Inline UD part_area( CONST T_DPRECT *r )
{
	return (UD)( r->right - r->left ) * (UD)( r->bottom - r->top );
}

/* wm_comp.c */
IMPORT void knl_wm_parts_add( PARTS *s, CONST T_DPRECT *r0 );

/* ---------------------------------------------------------------- wm.c */

IMPORT WMWIN *knl_wm_win_of( INT wid );
IMPORT UD knl_wm_win_pages( CONST T_DPRECT *outer );
IMPORT INT knl_wm_win_rows( CONST T_DPRECT *outer );
IMPORT BOOL knl_wm_win_fit_wide( T_DPRECT *o );
IMPORT char *knl_wm_title_dup( CONST char *t );
IMPORT INT knl_wm_title_put( CONST char *t, char *buf, INT max );
IMPORT void knl_wm_uncovered_clear( CONST WMWIN *w, CONST T_DPRECT *was_outer, CONST T_DPRECT *was_work );

/* ---------------------------------------------------------------- the gate and the sessions (wm_ses.c) */

IMPORT volatile BOOL	knl_wm_gate;

IMPORT BOOL knl_wm_gate_lets( CONST WMWIN *w );
IMPORT ID knl_wm_ses_opening( UINT attr );

#define WM_SES_NONE	(-1)		/* WMWIN.ses: no session's; never an error code nor a session's number */

/* Shown, and on the screen as far as the gate goes: what is built and what the pointer and the keys reach */
#define SHOWN(w)	( (w)->visible && knl_wm_gate_lets(w) )

#define KEYS_HELD	256
IMPORT INT	knl_wm_key_to[KEYS_HELD];		/* the window a key held went to, 0 none */

/* ---------------------------------------------------------------- the order and the keys' window (wm_order.c) */

/* The window with the keys, one lit, and the window a pop-up took the keys from; under the lock */
IMPORT INT		knl_wm_focus_wid;
IMPORT INT		knl_wm_lit_wid;
IMPORT INT		knl_wm_pop_from;

/* An input aid (WM_ATTR_AID): in front of every other window, the panels and the message line too, behind the menus */
#define IS_AID(w)	( ( (w)->attr & WM_ATTR_AID ) == WM_ATTR_AID )

IMPORT INT knl_wm_band_wid( void );
IMPORT void knl_wm_band_redraw( INT before );
IMPORT WMWIN *knl_wm_win_at_z( INT z );
IMPORT WMWIN *knl_wm_full_front( void );
IMPORT BOOL knl_wm_msg_over( CONST WMWIN *w, INT x, INT y );
IMPORT void knl_wm_z_close_gap( INT gone );
IMPORT INT knl_wm_front_window( INT but );
IMPORT INT knl_wm_front_wid( void );
IMPORT void knl_wm_aids_front( void );
IMPORT void knl_wm_floats_front( void );
IMPORT void knl_wm_subs_away( void );
IMPORT INT knl_wm_focused_gated( void );

/* ---------------------------------------------------------------- the frame (wm_frame.c) */

/* The environment the frames are drawn through, and the lock taken round its use, after knl_wm_mtxid */
IMPORT INT		knl_wm_sys_gid;
IMPORT ID		knl_wm_sys_mtxid;

IMPORT void knl_wm_sys_lock( void );
IMPORT void knl_wm_sys_unlock( void );

IMPORT void knl_wm_work_of( CONST T_DPRECT *outer, UINT attr, T_DPRECT *work );
IMPORT void knl_wm_draw_frame( CONST WMWIN *w );
IMPORT void knl_wm_shape_of( WMWIN *w );
IMPORT BOOL knl_wm_in_shape( CONST WMWIN *w, INT x, INT y );

/* ---------------------------------------------------------------- where a finger presses at once (wm_event.c) */

IMPORT void knl_wm_press_set( WMWIN *w, PRESSTBL *t );

/* ---------------------------------------------------------------- the look */

/*
 * The windows' look as it stands (LK_LOOK..LK_OPA_WHOLE), read once for
 * each screen built rather than for every window of it. With the look
 * turned off every one of them reads as nothing: solid, square, no
 * wash, no shadow, no spread, no motion.
 */
typedef struct {
	UINT	opa;			/* how solid a frame is */
	BOOL	whole;			/* the work area as well */
	UW	wash, bar_wash;
	UINT	wash_str, bar_str;
	INT	round;
	INT	dx, dy, size;
	UINT	dark;
	INT	blur;
	INT	motion;
} LOOKNOW;

/* ---------------------------------------------------------------- the surfaces and the BOs (wm_surf.c) */

IMPORT void knl_wm_surf_take( WMWIN *w, WMSURF *out );
IMPORT void knl_wm_surf_drop( CONST WMSURF *s );

IMPORT UW	knl_wm_gs_hint;		/* a job of the GPU was over while a BO waited to be shown */

/* A window told that a BO is shown, once the build that shows it is over */
typedef struct {
	INT	wid;
	INT	idx;
	UW	serial;
} GSTOLD;

#define GS_TELL_MAX	16

IMPORT void knl_wm_gs_job_over( void );
IMPORT void knl_wm_gs_take( WMWIN *w, WMGSURF *out );
IMPORT void knl_wm_gs_drop( CONST WMGSURF *g );
IMPORT void knl_wm_gs_keep( WMWIN *w );
IMPORT void knl_wm_gs_ready( CONST LOOKNOW *l, UD now );
IMPORT INT knl_wm_gs_switch( PARTS *p, CONST LOOKNOW *l, UD now, GSTOLD *told );

/* ---------------------------------------------------------------- the building of the screen (wm_build.c) */

IMPORT void knl_wm_ground_drop( void );
IMPORT INT knl_wm_within( INT v, INT lo, INT hi );
IMPORT void knl_wm_look_now( LOOKNOW *l );
IMPORT void knl_wm_win_cp( CONST WMWIN *w, CONST LOOKNOW *l, UD now, T_CPWIN *cp );
IMPORT void knl_wm_reach_of( CONST WMWIN *w, T_DPRECT *r );
IMPORT void knl_wm_spread_add( PARTS *p, CONST T_DPRECT *r, CONST LOOKNOW *look, UD now );
IMPORT ER knl_wm_compose_parts( CONST PARTS *ask );

/* The windows opening and closing */
#define MO_PRI		21		/* behind the desktop's own work */
IMPORT ID	knl_wm_mo_tsk;

IMPORT UD knl_wm_now_ms( void );
IMPORT void knl_wm_mo_task( INT stacd, void *exinf );
IMPORT void knl_wm_mo_wake( void );
IMPORT BOOL knl_wm_ghost_of( WMWIN *w );
IMPORT void knl_wm_ghosts_drop( void );

/* ---------------------------------------------------------------- the compositor (wm_comp.c) */

/* What an ask is for */
#define ASK_UPD		0x01		/* whatever has changed */
#define ASK_ALL		0x02		/* the whole screen */

IMPORT UW knl_wm_ask( UINT what, CONST PARTS *parts );
IMPORT void knl_wm_wait_built( UW seq );
IMPORT void knl_wm_wait_gone( CONST ID *tids, INT ntid );
IMPORT void knl_wm_touched( CONST T_DPRECT *r );
IMPORT void knl_wm_cp_wake( void );
IMPORT void knl_wm_cp_start( void );

IMPORT void knl_wm_gone_add( CONST T_DPRECT *r );
IMPORT void knl_wm_gone_win( CONST WMWIN *w );
IMPORT void knl_wm_gone_all( void );

/* The builds counted (wm_frames) */
typedef struct {
	UD		ms;
	T_WMFRAMES	w;
	T_DISPFRAME	d;
} WMFRAMES;

IMPORT BOOL knl_wm_frames_take( UD now, WMFRAMES *o );
IMPORT void knl_wm_frames_lay( UD lay, UD send );
IMPORT void knl_wm_frames_print( CONST WMFRAMES *o );

/* ---------------------------------------------------------------- the screens (wm_screen.c) */

IMPORT BOOL knl_wm_main_screen( CONST T_DPRECT *on );

#endif /* __WM_INT_H__ */
