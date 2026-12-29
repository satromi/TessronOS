/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm.c
 *	Windows (design 16.4, 16.5.5): the table of them, their lock, and
 *	opening, closing, moving and describing them. What the files of the
 *	window manager are is in wm_int.h.
 *
 *	Three invariants hold everything here together, and each of them is
 *	checked by wm_self_check() rather than only believed.
 *
 *	The work area is a function of the outer rectangle and the window's
 *	attributes, and of nothing else. It is worked out by
 *	knl_wm_work_of() and stored only as a convenience; the check
 *	recomputes it. That is what lets the frame be redesigned in one
 *	place.
 *
 *	A window's own pixels are laid out as if they were a piece of the
 *	screen: the same number of bytes in a row as the screen has. The
 *	offset of a pixel is taken from the window's own corner, never from
 *	the corner of whatever is drawing. Getting that wrong writes
 *	outside the surface.
 *
 *	The order of the windows is a permutation of 0..n-1 with no gaps and
 *	no repeats, 0 being nearest the viewer. Compositing walks it from
 *	the back forwards, so what is in front is written last.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/hid.h>
#include <ts/keymap.h>
#include <ts/proc.h>
#include <ts/conf.h>
#include <ts/look.h>
#include <ts/time.h>
#include "tkernel/pfalloc.h"
#include <ts/fquit.h>
#include <ts/tray.h>
#include "obj/obj.h"
#include "wmobj.h"
#include "wminput.h"
#include "wmlayer.h"
#include "../om/omlayer.h"
#include "../svc/svclayer.h"
#include "wm_int.h"
#include "../../device/usb/usb_ext.h"
#include "../../device/disp/disp_ext.h"
#include <ts/dlog.h>

/*
 * The windows, by number - 1: as many as are open at once. Each is
 * allocated once and never freed, and keeps its number; the table of
 * them grows twice as large when every one is in use, made whole before
 * it is put in place (the one before is kept), so that whoever holds a
 * window, or walks the table without the lock, finds it where it was.
 * The number goes into a window's handle (wmobj.c) in 28 bits.
 */
#define WM_WIN_FIRST	64

EXPORT WMWIN		**knl_wm_wtbl = NULL;
EXPORT INT		knl_wm_wcap = 0;

EXPORT INT knl_wm_nwin( void )
{
	return knl_wm_wcap;
}

/* Twice as many windows, with the lock held: FALSE for no memory, or no more numbers */
LOCAL BOOL win_grow( void )
{
	INT	cap = ( knl_wm_wcap > 0 ) ? knl_wm_wcap * 2 : WM_WIN_FIRST, i;
	WMWIN	**t, *e;

	if ( cap > WM_WIN_LAST ) {
		cap = WM_WIN_LAST;
	}
	if ( cap <= knl_wm_wcap ) {
		return FALSE;
	}
	t = (WMWIN **)Kmalloc(sizeof(WMWIN *) * (SZ)cap);
	e = (WMWIN *)Kcalloc((SZ)( cap - knl_wm_wcap ), sizeof(WMWIN));
	if ( t == NULL || e == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( e != NULL ) Kfree(e);
		return FALSE;
	}
	for ( i = 0; i < cap; i++ ) {
		t[i] = ( i < knl_wm_wcap ) ? knl_wm_wtbl[i] : &e[i - knl_wm_wcap];
		t[i]->wid = i + 1;
	}
	__sync_synchronize();
	knl_wm_wtbl = t;
	__sync_synchronize();
	knl_wm_wcap = cap;
	return TRUE;
}

LOCAL UW		wm_win_serial = 0;	/* counted up as windows open */
EXPORT INT		knl_wm_nopen = 0;
EXPORT BOOL		knl_wm_up = FALSE;
EXPORT ID		knl_wm_mtxid = 0;
EXPORT T_DISPSPEC	knl_wm_spec;

/*
 * The window manager's lock taken, with the waits for it counted: the
 * takings that found it held, how long they waited in all and the
 * longest, for every task, for those that waited behind the compositor
 * (which holds it while it builds the screen), and for the input's task
 * (wminput.c), whose reading of the order and the outlines (wm_at) is
 * what the person waits for. A taking that finds the lock free costs
 * what it cost before; only one that has to wait reads the clock.
 * wm_lock_stat reads them.
 */
LOCAL volatile UW	lk_n[3], lk_us[3], lk_max[3];	/* 0 every task, 1 behind the compositor, 2 the input's */

LOCAL void lk_note( INT k, UW us )
{
	UW	m;

	__atomic_fetch_add(&lk_n[k], 1, __ATOMIC_RELAXED);
	__atomic_fetch_add(&lk_us[k], us, __ATOMIC_RELAXED);
	m = __atomic_load_n(&lk_max[k], __ATOMIC_RELAXED);
	while ( us > m && !__atomic_compare_exchange_n(&lk_max[k], &m, us, FALSE,
						      __ATOMIC_RELAXED, __ATOMIC_RELAXED) ) ;
}

EXPORT void knl_wm_lk( void )
{
	T_RMTX	rm;
	UD	t0 = 0, t1 = 0;
	BOOL	cp;
	UW	us;

	if ( tk_loc_mtx(knl_wm_mtxid, TMO_POL) != E_TMOUT ) {
		return;				/* taken, or an error a wait would give too */
	}
	cp = (BOOL)( tk_ref_mtx(knl_wm_mtxid, &rm) >= E_OK && rm.htsk > 0 && rm.htsk == knl_wm_compositor() );
	(void)ts_get_mono(&t0);
	tk_loc_mtx(knl_wm_mtxid, TMO_FEVR);
	(void)ts_get_mono(&t1);
	us = (UW)( ( t1 - t0 ) / 1000ULL );
	lk_note(0, us);
	if ( cp ) {
		lk_note(1, us);
	}
	if ( tk_get_tid() == knl_wm_input_task() ) {
		lk_note(2, us);
	}
}

EXPORT void wm_lock_stat( T_WMLKSTAT *s )
{
	INT	k;

	for ( k = 0; k < 3; k++ ) {
		T_WMLKWAIT	*w = ( k == 0 ) ? &s->all : ( k == 1 ) ? &s->cp : &s->input;

		w->n = __atomic_load_n(&lk_n[k], __ATOMIC_RELAXED);
		w->us = __atomic_load_n(&lk_us[k], __ATOMIC_RELAXED);
		w->max_us = __atomic_exchange_n(&lk_max[k], 0, __ATOMIC_RELAXED);	/* the longest since the last asked */
	}
	wm_input_stat(&s->queued, &s->dropped);
}

/*
 * The scale the screen is drawn at (ts_disp_setscale) and the view the
 * windows are laid in. Everything a window is -- where it stands, its
 * work area, its damage, where it is pressed -- is in view pixels; the
 * pixels of a window, the back buffer and what the compositor is handed
 * are the screen's. A window's view pixel x lies at the window's pixel
 * floor((x - outer.left) * scale / 100), and the window's pixels stand
 * on the screen from floor(outer.left * scale / 100). A row of a
 * window's pixels is knl_wm_wpitch bytes: the screen's, or more where a
 * window as wide as the view is wider in pixels than the screen (the
 * view is rounded up). At 100 all of it is the screen as it is.
 */
EXPORT UINT		knl_wm_scale = 100;
EXPORT INT		knl_wm_vw = 0, knl_wm_vh = 0;
EXPORT UINT		knl_wm_wpitch = 0;

EXPORT void knl_wm_view_take( void )
{
	UINT	need;

	knl_wm_scale = ( knl_wm_spec.scale >= 100 ) ? knl_wm_spec.scale : 100;
	knl_wm_vw = ( knl_wm_spec.view_w > 0 ) ? (INT)knl_wm_spec.view_w : (INT)knl_wm_spec.width;
	knl_wm_vh = ( knl_wm_spec.view_h > 0 ) ? (INT)knl_wm_spec.view_h : (INT)knl_wm_spec.height;
	need = (UINT)disp_dev_of(knl_wm_vw, knl_wm_scale) * 4;
	knl_wm_wpitch = ( need > knl_wm_spec.pitch ) ? ( ( need + 63 ) & ~63U ) : knl_wm_spec.pitch;
	(void)knl_look_setting(LK_SCALE, knl_wm_scale);
	knl_pt_scale(knl_wm_scale);
}

/* ---------------------------------------------------------------- shapes */

EXPORT WMWIN *knl_wm_win_of( INT wid )
{
	if ( wid < 1 || wid > knl_wm_wcap ) {
		return NULL;
	}
	if ( !WMW(wid - 1).used ) {
		return NULL;
	}

	return &WMW(wid - 1);
}

/* ---------------------------------------------------------------- pixels */

/*
 * A window's own surface: its rows as long as the screen's, each pixel
 * found from the window's corner (compose.c reads it so).
 */

EXPORT UD knl_wm_win_pages( CONST T_DPRECT *outer )
{
	UD	h = (UD)dv(outer->bottom - outer->top);

	return ((UD)knl_wm_wpitch * h + PAGE_SIZE - 1) / PAGE_SIZE;
}

/* The rows of a window's surface, in pixels of the screen: what dp may write to */
EXPORT INT knl_wm_win_rows( CONST T_DPRECT *outer )
{
	return dv(outer->bottom - outer->top);
}

/*
 * The widest a window can be, in view pixels: as wide as a row of its
 * surface (knl_wm_wpitch) holds. A window's surface has rows of the one
 * length knl_wm_wpitch, so a window wider than that would have no pixels
 * for what lies past the row's end.
 */
LOCAL INT win_widest( void )
{
	return disp_view_of((INT)( knl_wm_wpitch / 4 ), knl_wm_scale);
}

/*
 * A window's outside made no wider than its surface holds (win_widest),
 * kept at its left edge: what the frame is dragged out to past the
 * screen's edge, or a size asked for past it. TRUE when it was cut.
 */
EXPORT BOOL knl_wm_win_fit_wide( T_DPRECT *o )
{
	INT	most = win_widest();

	if ( most <= 0 || o->right - o->left <= most ) {
		return FALSE;
	}
	DLOG(WM, "wm: outer %d,%d-%d,%d wider than a surface row (%d, pitch %d): cut\n",
	     (INT)o->left, (INT)o->top, (INT)o->right, (INT)o->bottom, most, (INT)knl_wm_wpitch);
	o->right = o->left + most;
	return TRUE;
}

/* ---------------------------------------------------------------- windows */

LOCAL void screen_win( BOOL opened );

/* A title kept whole (Kmalloc): NULL for none, or for want of memory */
EXPORT char *knl_wm_title_dup( CONST char *t )
{
	SZ	n;
	char	*d;

	if ( t == NULL || t[0] == '\0' ) {
		return NULL;
	}
	n = (SZ)knl_strlen(t);
	d = (char *)Kmalloc(n + 1);
	if ( d != NULL ) {
		knl_memcpy(d, t, n + 1);
	}
	return d;
}

/* What fits of a title in buf (max bytes, with its terminator), cut at a whole letter: the bytes put */
EXPORT INT knl_wm_title_put( CONST char *t, char *buf, INT max )
{
	INT	k;

	if ( max <= 0 ) {
		return 0;
	}
	for ( k = 0; t != NULL && k < max - 1 && t[k] != '\0'; k++ ) {
		buf[k] = t[k];
	}
	while ( k > 0 && t != NULL && t[k] != '\0' && ( (UB)t[k] & 0xC0 ) == 0x80 ) {
		k--;
	}
	buf[k] = '\0';
	return k;
}

EXPORT INT wm_open( CONST T_DPRECT *outer, UINT attr, CONST char *title )
{
	WMWIN		*w;
	INT		i, k;
	UD		pages;
	T_DPRECT	fit, ask;
	T_DPRECT	on;
	INT		base;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( outer == NULL || outer->right <= outer->left
	  || outer->bottom <= outer->top ) {
		return E_PAR;
	}
	ask = *outer;
	wm_screen_at(( outer->left + outer->right ) / 2, ( outer->top + outer->bottom ) / 2, &on);
	base = knl_wm_main_screen(&on) ? wm_msg_height() : 0;
	if ( outer->right - outer->left > on.right - on.left
	  || outer->bottom - outer->top > on.bottom - on.top ) {
		/*
		 * Larger than its screen (a window kept from a larger screen,
		 * or one drawn at a larger scale than it was kept at): made as
		 * large as the screen above the message line, at its corner
		 */
		fit = *outer;
		if ( fit.right - fit.left > on.right - on.left ) {
			fit.left = on.left;
			fit.right = on.right;
		}
		if ( fit.bottom - fit.top > on.bottom - on.top ) {
			fit.top = on.top;
			fit.bottom = on.bottom - base;
		}
		/* and the rest of it moved onto the screen as far as it reaches past it */
		if ( fit.right > on.right ) {
			fit.left -= fit.right - on.right;
			fit.right = on.right;
			if ( fit.left < on.left ) fit.left = on.left;
		}
		if ( fit.bottom > on.bottom - base && fit.top > on.top ) {
			INT	d = fit.bottom - ( on.bottom - base );

			if ( d > fit.top - on.top ) d = fit.top - on.top;
			fit.top -= d;
			fit.bottom -= d;
		}
		outer = &fit;
	}
	knl_wm_lk();
	if ( outer->right - outer->left > win_widest() ) {
		fit = *outer;
		(void)knl_wm_win_fit_wide(&fit);
		outer = &fit;
	}

	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( !WMW(i).used ) {
			break;
		}
	}
	if ( i == knl_wm_wcap && !win_grow() ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_NOMEM;
	}
	w = &WMW(i);
	knl_memset(w, 0, sizeof(*w));
	w->wid = i + 1;
	w->serial = ++wm_win_serial;

	/*
	 * The mark of the login screens is the kernel's to give: a process
	 * that asks for it does not get it. A pop-up a kernel task opens
	 * while the login gate is on (a panel, a menu, the candidates of a
	 * conversion over those screens) is one of theirs and gets it.
	 */
	if ( ts_get_pid() > 0 ) {
		attr &= ~(UINT)WM_ATTR_LOGIN;
	} else if ( knl_wm_gate && ( attr & WM_ATTR_POPUP ) != 0 ) {
		attr |= WM_ATTR_LOGIN;
	}
	w->attr = attr;
	w->outer = *outer;
	w->want = ask;
	knl_wm_work_of(outer, attr, &w->work);
	w->shape = NULL;
	w->shape_dev = NULL;
	w->own = NULL;
	knl_wm_shape_of(w);
	w->opacity = 255;			/* the look's own comes on top, as it is set */
	w->tint = 0;
	w->tint_str = 0;
	w->mo_dur = 0;
	if ( wm_num(LK_LOOK, 1) != 0 && wm_num(LK_MOTION, 0) > 0 && knl_wm_mo_tsk > 0
	  && ( attr & ( WM_ATTR_FRAME | WM_ATTR_TITLE ) ) != 0 ) {
		w->mo_t0 = knl_wm_now_ms();
		w->mo_dur = (UINT)knl_wm_within(wm_num(LK_MOTION, 0), 0, 2000);
	}

	pages = knl_wm_win_pages(outer);
	w->pixels = (UB *)knl_vmap(pages, 0);
	if ( w->pixels == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_NOMEM;
	}
	w->pix_pages = pages;
	knl_memset(w->pixels, 0, (SZ)(pages * PAGE_SIZE));

	w->pict = 0;
	w->owner = 0;
	w->mktsk = tk_get_tid();
	w->mkpid = ( ts_get_pid() > 0 ) ? ts_get_pid() : 0;
	w->ses = knl_wm_ses_opening(attr);
	w->title = knl_wm_title_dup(title);
	if ( w->title == NULL && title != NULL && title[0] != '\0' ) {
		DLOG(WM, (UB *)"wm: no memory for the title of window %d\n", (INT)w->wid);
	}

	/* it comes up in front of everything else (of the windows that do not float, when it does not) */
	for ( k = 0; k < knl_wm_wcap; k++ ) {
		if ( WMW(k).used ) {
			WMW(k).z++;
		}
	}
	w->z = 0;
	w->used = TRUE;
	w->visible = TRUE;
	knl_wm_nopen++;
	if ( ( attr & ( WM_ATTR_POPUP | WM_ATTR_FLOAT ) ) == 0 ) {
		knl_wm_floats_front();
	} else {
		knl_wm_aids_front();		/* a panel or a floating window comes up behind the input aids, an input aid behind the menus */
	}
	knl_wm_subs_away();			/* it is in front: another group may be in use now */

	/*
	 * The environment that draws into this window. Its origin is the
	 * corner of the work area and its frame is the work area, so the
	 * program draws in its own coordinates and can reach nothing else.
	 */
	w->gid = dp_open();
	if ( w->gid > 0 ) {
		(void)dp_set_watch(w->gid, TRUE);	/* what is drawn in it is built again */
		(void)dp_set_scale(w->gid, knl_wm_scale);	/* in view pixels, into pixels of the screen */
	}
	if ( w->gid < 0 ) {
		INT	er = w->gid;		/* no memory for its drawing environment */

		knl_vunmap(w->pixels, pages);
		if ( w->title != NULL ) {
			Kfree(w->title);
			w->title = NULL;
		}
		w->used = FALSE;
		knl_wm_nopen--;
		knl_wm_z_close_gap(0);
		tk_unl_mtx(knl_wm_mtxid);
		return er;
	}
	tk_unl_mtx(knl_wm_mtxid);

	/* the work area starts as the look says, not as black */
	{
		T_DPRECT	work;

		/* from the window's own corner, like everything the frame draws */
		work.left   = w->work.left - w->outer.left;
		work.top    = w->work.top - w->outer.top;
		work.right  = w->work.right - w->outer.left;
		work.bottom = w->work.bottom - w->outer.top;

		if ( knl_wm_sys_gid >= 0 && work.right > work.left ) {
			knl_wm_sys_lock();
			dp_set_target(knl_wm_sys_gid, w->pixels, knl_wm_wpitch, knl_wm_win_rows(&w->outer),
					      w->outer.left, w->outer.top);
			dp_set_origin(knl_wm_sys_gid, w->outer.left, w->outer.top);
			dp_set_frame(knl_wm_sys_gid, &w->outer);
			{
				T_DPRECT v;

				v.left = 0;  v.top = 0;
				v.right = w->outer.right - w->outer.left;
				v.bottom = w->outer.bottom - w->outer.top;
				dp_set_visible(knl_wm_sys_gid, &v);
			}
			dp_fill_rect(knl_wm_sys_gid, &work,
				     ( ( attr & WM_ATTR_POPUP ) != 0 )
				     ? WM_CLEAR : wm_look(WM_LOOK_WORK));
			knl_wm_sys_unlock();
		}
	}
	knl_wm_draw_frame(w);

	/* it draws into this window's own pixels, not onto the screen, as wm_move places it */
	{
		T_DPRECT	v = w->work;

		dp_set_place(w->gid, w->pixels, knl_wm_wpitch, knl_wm_win_rows(&w->outer), w->outer.left, w->outer.top, &v);
	}
	knl_wmobj_open(i + 1);			/* it is an object from now on */
	if ( w->mo_dur != 0 ) {
		knl_wm_mo_wake();			/* it comes in step by step */
	}
	if ( ( attr & WM_ATTR_SCREEN ) != 0 ) {
		screen_win(TRUE);
	}

	return i + 1;
}

/*
 * The windows over the whole screen (WM_ATTR_SCREEN): the message line
 * taken down when the first opens, and put back when the last closes if
 * it was up when the first came
 */
LOCAL INT	wm_screen_n = 0;
LOCAL BOOL	wm_screen_took = FALSE;

LOCAL void screen_win( BOOL opened )
{
	BOOL	down = FALSE, up = FALSE;

	knl_wm_lk();
	if ( opened ) {
		if ( wm_screen_n++ == 0 && wm_msg_height() > 0 ) {
			wm_screen_took = TRUE;
			down = TRUE;
		}
	} else if ( wm_screen_n > 0 && --wm_screen_n == 0 && wm_screen_took ) {
		wm_screen_took = FALSE;
		up = TRUE;
	}
	tk_unl_mtx(knl_wm_mtxid);
	if ( down ) (void)wm_msg_show(FALSE);
	if ( up ) (void)wm_msg_show(TRUE);
}

EXPORT ER wm_close( INT wid )
{
	WMWIN	*w;
	WMSURF	surf;
	WMGSURF	gs;
	INT	z, band_at;
	BOOL	ghost, screen;

	knl_hid_repeat_cut();		/* a key held for the window repeats into no other */
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	knl_wm_press_set(w, NULL);		/* its places go with it */
	knl_wm_surf_take(w, &surf);
	knl_wm_gs_keep(w);			/* what the BO showed stays in its pixels, for the ghost */
	knl_wm_gs_take(w, &gs);
	z = w->z;
	screen = (BOOL)( ( w->attr & WM_ATTR_SCREEN ) != 0 );
	if ( w->visible ) {
		knl_wm_gone_win(w);
	}
	if ( w->gid > 0 ) {
		dp_close(w->gid);
	}
	/* nothing draws in its pixels now: they go out as a ghost, or go */
	ghost = knl_wm_ghost_of(w);
	if ( w->pixels != NULL ) {
		knl_vunmap(w->pixels, w->pix_pages);
	}
	w->pixels = NULL;
	w->mo_dur = 0;
	dp_rgn_free(w->shape);
	w->shape = NULL;
	dp_rgn_free(w->shape_dev);
	w->shape_dev = NULL;
	dp_rgn_free(w->own);
	if ( w->icon != NULL ) {
		Kfree(w->icon);
		w->icon = NULL;
	}
	if ( w->title != NULL ) {
		Kfree(w->title);
		w->title = NULL;
	}
	w->own = NULL;
	w->used = FALSE;
	w->away = FALSE;
	knl_wm_nopen--;
	knl_wm_z_close_gap(z);
	{
		/*
		 * Its subordinate windows are on their own now: a later window
		 * given the same number must not take them as its own. One put
		 * out of sight comes back (knl_wm_subs_away below), so that what its
		 * program has not closed can still be seen and closed.
		 */
		INT	i;

		for ( i = 0; i < knl_wm_wcap; i++ ) {
			if ( WMW(i).used && WMW(i).parent == wid ) {
				WMW(i).parent = 0;
			}
		}
	}
	band_at = knl_wm_band_wid();
	if ( knl_wm_lit_wid == wid ) {
		knl_wm_lit_wid = 0;
	}
	if ( knl_wm_pop_from == wid ) {
		knl_wm_pop_from = 0;
	}
	if ( knl_wm_focus_wid == wid ) {
		/*
		 * The input goes on to the window that was behind: the one in
		 * front of those left. A person who closes a window goes on
		 * working in the next without having to press it first.
		 */
		WMWIN	*n;

		knl_wm_focus_wid = knl_wm_front_window(wid);
		knl_wm_pop_from = 0;		/* knl_wm_front_window gives no pop-up */
		n = knl_wm_win_of(knl_wm_focus_wid);
		if ( n != NULL ) {
			knl_wm_draw_frame(n);
			knl_wm_gone_add(&n->outer);
		}
	}
	if ( band_at != wid ) {
		knl_wm_band_redraw(band_at);
	} else {
		knl_wm_band_redraw(0);
	}
	knl_wm_subs_away();
	tk_unl_mtx(knl_wm_mtxid);
	knl_wm_surf_drop(&surf);
	knl_wm_gs_drop(&gs);
	knl_wmobj_close(wid);
	if ( ghost ) {
		knl_wm_mo_wake();			/* it goes out step by step */
	}
	if ( screen ) {
		screen_win(FALSE);
	}

	return E_OK;
}

/* A window's title, for what reads it as the object's name: what fits, at a whole letter */
EXPORT ER knl_wm_title( INT wid, char *buf, INT max )
{
	WMWIN	*w;
	INT	k = 0;

	if ( buf == NULL || max <= 0 ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w != NULL ) {
		k = knl_wm_title_put(w->title, buf, max);
	}
	buf[k] = '\0';
	tk_unl_mtx(knl_wm_mtxid);

	return ( w != NULL ) ? E_OK : E_ID;
}

EXPORT ER wm_ref( INT wid, T_WMWIN *out )
{
	WMWIN	*w;

	if ( out == NULL ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w != NULL ) {
		out->attr    = w->attr;
		out->outer   = w->outer;
		out->work    = w->work;
		out->scroll  = w->scroll;
		out->gid     = w->gid;
		out->z       = w->z;
		out->visible = ( w->visible || w->away ) ? 1 : 0;
		out->parent  = w->parent;
		out->away    = ( w->away ) ? 1 : 0;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return ( w != NULL ) ? E_OK : E_ID;
}

/*
 * One conversion serves all six directions, because both sides go
 * through the work area. Nothing else knows how the three relate.
 */
EXPORT ER wm_convert( INT wid, UINT from, UINT to, CONST T_DPRECT *in,
		      T_DPRECT *out )
{
	WMWIN		*w;
	T_DPRECT	work;
	INT		dx, dy;

	if ( in == NULL || out == NULL || from > WM_RECT_DRAW
	  || to > WM_RECT_DRAW ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}

	/* first into the work area's own coordinates */
	work = *in;
	if ( from == WM_RECT_OUTER ) {
		dx = -w->work.left;
		dy = -w->work.top;
	} else if ( from == WM_RECT_DRAW ) {
		dx = -w->scroll.x;
		dy = -w->scroll.y;
	} else {
		dx = 0;
		dy = 0;
	}
	work.left += dx;  work.right  += dx;
	work.top  += dy;  work.bottom += dy;

	/* then out of them again */
	if ( to == WM_RECT_OUTER ) {
		dx = w->work.left;
		dy = w->work.top;
	} else if ( to == WM_RECT_DRAW ) {
		dx = w->scroll.x;
		dy = w->scroll.y;
	} else {
		dx = 0;
		dy = 0;
	}
	work.left += dx;  work.right  += dx;
	work.top  += dy;  work.bottom += dy;

	tk_unl_mtx(knl_wm_mtxid);
	*out = work;

	return E_OK;
}

/*
 * The subordinate windows of a window that was carried by (dx, dy)
 * carried with it, so that a tool panel stays where it was against the
 * window it works; one that would go above the screen stops at its top.
 */
LOCAL void subs_follow( INT wid, INT dx, INT dy )
{
	INT		*subs, n = 0, i;
	T_DPRECT	*o;

	if ( dx == 0 && dy == 0 ) {
		return;
	}
	/* every window it carries: room for as many as there are windows */
	knl_wm_lk();
	subs = (INT *)Kmalloc(sizeof(INT) * (SZ)( knl_wm_wcap + 1 ));
	o = (T_DPRECT *)Kmalloc(sizeof(T_DPRECT) * (SZ)( knl_wm_wcap + 1 ));
	if ( subs == NULL || o == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		if ( subs != NULL ) Kfree(subs);
		if ( o != NULL ) Kfree(o);
		return;
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && WMW(i).parent == wid && i + 1 != wid ) {
			subs[n] = i + 1;
			o[n] = WMW(i).outer;
			n++;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);
	for ( i = 0; i < n; i++ ) {
		INT	ddy = dy;

		if ( o[i].top + ddy < 0 ) {
			ddy = -o[i].top;
		}
		o[i].left += dx;
		o[i].right += dx;
		o[i].top += ddy;
		o[i].bottom += ddy;
		(void)wm_move(subs[i], &o[i]);
	}
	Kfree(subs);
	Kfree(o);
}

/*
 * A window moved to outer, and where it was asked to stand set: to ask
 * when it is given (wm_place), or else as the person's move makes it --
 * outer itself, but for a window the screen made smaller that keeps its
 * size: there only its corner moves, and the size asked for stays.
 */
LOCAL ER move_win( INT wid, CONST T_DPRECT *outer, CONST T_DPRECT *ask );

EXPORT ER wm_move( INT wid, CONST T_DPRECT *outer )
{
	return move_win(wid, outer, NULL);
}

/*
 * A program's window placed where it asks (OB_WR_PLACE): kept on the
 * screen above the message line, made smaller only when it is larger
 * than that, and moved up and left as far as it reaches past it. What
 * it asked for is kept, for a larger screen to give back.
 */
EXPORT ER wm_place( INT wid, CONST T_DPRECT *outer )
{
	T_DPRECT	o;
	INT		sh, wide, high;
	T_DPRECT	on;

	if ( outer == NULL || outer->right <= outer->left
	  || outer->bottom <= outer->top ) {
		return E_PAR;
	}
	o = *outer;
	wm_screen_at(( o.left + o.right ) / 2, ( o.top + o.bottom ) / 2, &on);
	sh = on.bottom - ( knl_wm_main_screen(&on) ? wm_msg_height() : 0 );
	wide = o.right - o.left;
	high = o.bottom - o.top;
	if ( wide > on.right - on.left ) wide = on.right - on.left;
	if ( high > sh - on.top ) high = sh - on.top;
	if ( o.left + wide > on.right ) o.left = on.right - wide;
	if ( o.top + high > sh ) o.top = sh - high;
	if ( o.left < on.left ) o.left = on.left;
	if ( o.top < on.top ) o.top = on.top;
	o.right = o.left + wide;
	o.bottom = o.top + high;

	return move_win(wid, &o, outer);
}

/*
 * A window in full screen, as a program asks with OB_WP_FULL in
 * OB_WR_PLACE: its work area made the whole screen it stands on, the
 * message line under it, no frame, band or bars (the window keeps its
 * place in front and its keys); and out of it, the frame, the place and
 * the size it had before given back. The desktop's 全画面表示
 * (dt_fullscreen), which fills the screen above the message line with
 * the frame on, is not this.
 */
EXPORT ER wm_full( INT wid, BOOL on )
{
	WMWIN		*w;
	T_DPRECT	o, want, scr;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	if ( ( w->full != FALSE ) == ( on != FALSE ) ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OK;
	}
	if ( on ) {
		wm_screen_at(( w->outer.left + w->outer.right ) / 2, ( w->outer.top + w->outer.bottom ) / 2, &scr);
		w->full_outer = w->outer;
		w->full_want = w->want;
		w->full_attr = w->attr;
		w->attr &= ~(UINT)( WM_ATTR_FRAME | WM_ATTR_TITLE | WM_ATTR_RESIZE | WM_ATTR_RBAR | WM_ATTR_BBAR | WM_ATTR_LBAR );
		w->full = TRUE;
		o = scr;
		want = scr;
	} else {
		w->attr = w->full_attr;
		w->full = FALSE;
		o = w->full_outer;
		want = w->full_want;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return move_win(wid, &o, &want);
}

/* Whether a window is in full screen (wm_full) */
EXPORT BOOL wm_full_is( INT wid )
{
	WMWIN	*w;
	BOOL	full;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	full = ( w != NULL && w->full );
	tk_unl_mtx(knl_wm_mtxid);
	return full;
}

/*
 * A rectangle of a window's own pixels, in view pixels from its outer
 * corner, filled with one colour, as far as the pixels reach
 */
LOCAL void pixels_fill( CONST WMWIN *w, CONST T_DPRECT *r, UW colour )
{
	CONST UINT	wpitch = knl_wm_wpitch;		/* the lock is held */
	INT	X0 = dv(r->left), X1 = dv(r->right), Y0 = dv(r->top), Y1 = dv(r->bottom);
	INT	cols = (INT)( wpitch / sizeof(UW) );
	INT	rows = (INT)( ( w->pix_pages * PAGE_SIZE ) / wpitch );
	INT	X, Y;

	if ( X0 < 0 ) X0 = 0;
	if ( Y0 < 0 ) Y0 = 0;
	if ( X1 > cols ) X1 = cols;
	if ( Y1 > rows ) Y1 = rows;
	for ( Y = Y0; Y < Y1; Y++ ) {
		UW	*d = (UW *)( w->pixels + (UD)Y * wpitch );

		for ( X = X0; X < X1; X++ ) {
			d[X] = colour;
		}
	}
}

/*
 * What a window's new work area takes in that its old one did not (the
 * strips the window grew by, the old frame and bars among them) laid
 * with the colour a work area starts with (wm_open), with the lock
 * held: its program, told to draw again, draws there in its own time,
 * and until then the window shows its own colour rather than black or
 * what its pixels held before. A work area that grew from a corner of
 * its own (the frame measured anew) is laid whole.
 */
EXPORT void knl_wm_uncovered_clear( CONST WMWIN *w, CONST T_DPRECT *was_outer, CONST T_DPRECT *was_work )
{
	T_DPRECT	o, n, r;
	UW		colour = ( ( w->attr & WM_ATTR_POPUP ) != 0 ) ? WM_CLEAR : wm_look(WM_LOOK_WORK);

	if ( w->pixels == NULL ) {
		return;
	}
	n.left = w->work.left - w->outer.left;
	n.top = w->work.top - w->outer.top;
	n.right = w->work.right - w->outer.left;
	n.bottom = w->work.bottom - w->outer.top;
	o.left = was_work->left - was_outer->left;
	o.top = was_work->top - was_outer->top;
	o.right = was_work->right - was_outer->left;
	o.bottom = was_work->bottom - was_outer->top;
	if ( o.left != n.left || o.top != n.top ) {
		pixels_fill(w, &n, colour);
		return;
	}
	if ( n.right > o.right ) {
		r.left = o.right;  r.top = n.top;  r.right = n.right;  r.bottom = n.bottom;
		pixels_fill(w, &r, colour);
	}
	if ( n.bottom > o.bottom ) {
		r.left = n.left;  r.top = o.bottom;
		r.right = ( n.right < o.right ) ? n.right : o.right;
		r.bottom = n.bottom;
		if ( r.right > r.left ) pixels_fill(w, &r, colour);
	}
}

LOCAL ER move_win( INT wid, CONST T_DPRECT *outer, CONST T_DPRECT *ask )
{
	WMWIN		*w;
	T_DPRECT	v, was, fit;
	UD		pages, oldpages = 0;
	UB		*pixels, *old;
	BOOL		resized;

	if ( outer == NULL || outer->right <= outer->left
	  || outer->bottom <= outer->top ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	/* no wider than a row of its surface: the frame dragged past the screen's edge stops there */
	fit = *outer;
	if ( knl_wm_win_fit_wide(&fit) ) {
		outer = &fit;
	}
	{
		INT	wide, high;

		wm_least(w->attr, &wide, &high);
		if ( outer->right - outer->left < wide
		  || outer->bottom - outer->top < high ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_PAR;		/* smaller than its own frame */
		}
	}

	/*
	 * A taller window needs a larger surface. What it showed is
	 * carried over as far as both reach, so that until its program
	 * has drawn it again at the new size it shows what it did, and
	 * not black; the rows are laid alike in both (knl_wm_wpitch).
	 */
	pages = knl_wm_win_pages(outer);
	old = NULL;
	if ( pages != w->pix_pages ) {
		UD	keep = ( w->pixels == NULL ) ? 0 : ( pages < w->pix_pages ) ? pages : w->pix_pages;

		pixels = (UB *)knl_vmap(pages, 0);
		if ( pixels == NULL ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_NOMEM;
		}
		if ( keep > 0 ) {
			knl_memcpy(pixels, w->pixels, (SZ)( keep * PAGE_SIZE ));
		}
		knl_memset(pixels + keep * PAGE_SIZE, 0, (SZ)( ( pages - keep ) * PAGE_SIZE ));
		old = w->pixels;		/* let go of once nothing draws there */
		oldpages = w->pix_pages;
		w->pixels = pixels;
		w->pix_pages = pages;
	}
	resized = ( outer->right - outer->left != w->outer.right - w->outer.left
		 || outer->bottom - outer->top != w->outer.bottom - w->outer.top );
	if ( w->visible ) {
		knl_wm_gone_win(w);			/* where it stood, and its shadow */
	}
	w->mo_dur = 0;				/* a window moved has arrived */
	v = w->work;
	was = w->outer;
	if ( ask != NULL ) {
		w->want = *ask;
	} else if ( !resized && ( w->want.right - w->want.left != was.right - was.left
				  || w->want.bottom - w->want.top != was.bottom - was.top ) ) {
		INT	ww = w->want.right - w->want.left, wh = w->want.bottom - w->want.top;

		w->want.left = outer->left;
		w->want.top = outer->top;
		w->want.right = outer->left + ww;
		w->want.bottom = outer->top + wh;
	} else {
		w->want = *outer;
	}
	w->outer = *outer;
	knl_wm_work_of(outer, w->attr, &w->work);
	/* the same outside with a frame measured anew is a new work area too */
	resized = (BOOL)( resized || v.right - v.left != w->work.right - w->work.left
			  || v.bottom - v.top != w->work.bottom - w->work.top );
	knl_wm_shape_of(w);				/* a new size is a new shape */
	knl_wm_uncovered_clear(w, &was, &v);		/* what it grew by, the work area's colour until drawn */
	if ( resized ) {
		w->gs.in_pix = FALSE;		/* the BO reaches where its pixels were cleared */
	}
	if ( w->visible ) {
		knl_wm_gone_win(w);			/* and where it stands now */
	}
	w->dirty = TRUE;
	w->damage.left = 0;
	w->damage.top = 0;
	w->damage.right = w->work.right - w->work.left;
	w->damage.bottom = w->work.bottom - w->work.top;
	v = w->work;
	pixels = w->pixels;
	tk_unl_mtx(knl_wm_mtxid);

	/*
	 * The environment follows the window, in one step: its program may
	 * be drawing in it just now, and a draw between the surface and the
	 * frame would take one new and the other old. The old surface goes
	 * after, when no draw can still be on it.
	 */
	dp_set_place(w->gid, pixels, knl_wm_wpitch, knl_wm_win_rows(outer), outer->left, outer->top, &v);
	if ( old != NULL ) {
		knl_vunmap(old, oldpages);
	}

	knl_wm_draw_frame(w);				/* the frame moved with it */
	knl_wmobj_moved(wid, resized);
	subs_follow(wid, outer->left - was.left, outer->top - was.top);

	return E_OK;
}

/*
 * The name's height or the scroll bars' width changed (ユーザ環境設定):
 * every window measured again as wm_move measures it, its frame drawn
 * and its program told that its work area has a new size. A window
 * that would now be smaller than its own frame is made as large as the
 * frame needs. The serial number tells a program that draws its windows
 * itself, not through their objects, that it has to draw them all again.
 */
LOCAL UW	wm_layout_gen = 0;

EXPORT UW wm_layout_serial( void )
{
	return wm_layout_gen;
}

EXPORT void wm_relayout( void )
{
	T_DPRECT	o;
	UINT		attr;
	BOOL		used;
	INT		i, wide, high;

	if ( !knl_wm_up ) {
		return;
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		knl_wm_lk();
		used = WMW(i).used;
		o = WMW(i).outer;
		attr = WMW(i).attr;
		tk_unl_mtx(knl_wm_mtxid);
		if ( !used ) {
			continue;
		}
		if ( wm_least(attr, &wide, &high) >= E_OK ) {
			if ( o.right - o.left < wide ) o.right = o.left + wide;
			if ( o.bottom - o.top < high ) o.bottom = o.top + high;
		}
		(void)wm_move(i + 1, &o);
	}
	wm_layout_gen++;
	(void)wm_composite();
}

/* The name in a window's band: its length, or an error */
EXPORT INT wm_title( INT wid, char *buf, INT max )
{
	WMWIN	*w;
	INT	n;

	if ( buf == NULL || max <= 0 ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	/* what fits, at a whole letter; the length of the whole, as snprintf answers */
	(void)knl_wm_title_put(w->title, buf, max);
	n = ( w->title != NULL ) ? (INT)knl_strlen(w->title) : 0;
	tk_unl_mtx(knl_wm_mtxid);
	return n;
}

EXPORT ER wm_show( INT wid, BOOL on )
{
	WMWIN	*w;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w != NULL ) {
		if ( w->visible != on ) {
			knl_wm_gone_win(w);		/* it shows, or what it covered does */
		}
		w->visible = on;
		/* shown while its group is not in use: it waits out of sight */
		w->away = FALSE;
		knl_wm_subs_away();
	}
	tk_unl_mtx(knl_wm_mtxid);

	return ( w != NULL ) ? E_OK : E_ID;
}

EXPORT ER wm_set_scroll( INT wid, INT x, INT y )
{
	WMWIN	*w;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w != NULL ) {
		w->scroll.x = x;
		w->scroll.y = y;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return ( w != NULL ) ? E_OK : E_ID;
}

EXPORT INT wm_gid( INT wid )
{
	WMWIN	*w;
	INT	gid;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	gid = ( w != NULL ) ? w->gid : E_ID;
	tk_unl_mtx(knl_wm_mtxid);

	return gid;
}

/* ---------------------------------------------------------------- damage */

/*
 * A window remembers one rectangle of what needs drawing again. The
 * change from nothing outstanding to something is what a program would
 * be told about; until events are carried, taking it is how a program
 * asks.
 */
EXPORT void wm_mark_drawn( INT wid )
{
	WMWIN	*w;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w != NULL ) {
		w->drawn = TRUE;
	}
	tk_unl_mtx(knl_wm_mtxid);
}

EXPORT BOOL wm_prc_drawn( ID pid )
{
	INT	i;
	BOOL	drawn = FALSE;

	if ( pid <= 0 || !knl_wm_up ) {
		return FALSE;
	}
	knl_wm_lk();
	for ( i = 0; i < knl_wm_wcap && !drawn; i++ ) {
		drawn = (BOOL)( WMW(i).used && WMW(i).mkpid == pid && WMW(i).drawn );
	}
	tk_unl_mtx(knl_wm_mtxid);

	return drawn;
}

EXPORT ER wm_damage( INT wid, CONST T_DPRECT *r )
{
	WMWIN	*w;

	if ( r == NULL || r->right <= r->left || r->bottom <= r->top ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	if ( !w->dirty ) {
		w->damage = *r;
		w->dirty = TRUE;
	} else {
		if ( r->left   < w->damage.left )   w->damage.left   = r->left;
		if ( r->top    < w->damage.top )    w->damage.top    = r->top;
		if ( r->right  > w->damage.right )  w->damage.right  = r->right;
		if ( r->bottom > w->damage.bottom ) w->damage.bottom = r->bottom;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_take_damage( INT wid, T_DPRECT *r )
{
	WMWIN	*w;
	ER	er;

	if ( r == NULL ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		er = E_ID;
	} else if ( !w->dirty ) {
		er = E_NOEXS;			/* nothing is outstanding */
	} else {
		*r = w->damage;
		w->dirty = FALSE;
		er = E_OK;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return er;
}

/*
 * The windows the tasks tids opened, closed with the panels and menus
 * standing in them, and what those tasks may have left laid over the
 * screen -- outlines being carried, the loupe, the pointer's shape --
 * put back: the desktop's tasks were stopped, and it starts again
 * (fquit.c). Their places in the wait for a build are taken back too.
 * Answers how many windows were closed.
 */
EXPORT INT knl_wm_tsk_end( CONST ID *tids, INT ntid )
{
	INT	*wids, n = 0, i, k;

	if ( !knl_wm_up || ntid <= 0 ) {
		return 0;
	}
	knl_wm_lk();
	wids = (INT *)Kmalloc(sizeof(INT) * (SZ)( knl_wm_wcap + 1 ));
	if ( wids == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_NOMEM;
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( !WMW(i).used ) {
			continue;
		}
		for ( k = 0; k < ntid; k++ ) {
			if ( WMW(i).mktsk == tids[k] ) {
				wids[n++] = i + 1;
				break;
			}
		}
	}
	knl_wm_wait_gone(tids, ntid);
	tk_unl_mtx(knl_wm_mtxid);
	knl_pn_wins_gone(wids, n);
	for ( i = 0; i < n; i++ ) {
		(void)wm_close(wids[i]);	/* E_ID for one a panel took with it */
	}
	Kfree(wids);
	(void)wm_set_drag(NULL, 0);
	(void)wm_set_loupe(NULL, 0, 0, 0, 0);
	(void)wm_set_pointer(WM_PT_SELECT);
	(void)wm_show_pointer(TRUE);
	wm_update();

	return n;
}

/*
 * Over a window manager's lock, for whoever has to use the stages of
 * compose.c beside it (the GPU's check at start-up, on scenes of its own).
 */
LOCAL void hold_stages( BOOL hold )
{
	if ( !knl_wm_up ) {
		return;
	}
	if ( hold ) {
		knl_wm_lk();
	} else {
		tk_unl_mtx(knl_wm_mtxid);
	}
}

/* ---------------------------------------------------------------- checking */

EXPORT INT wm_self_check( void )
{
	T_DPRECT	work;
	INT		faults = 0;
	INT		i, z, seen;

	if ( !knl_wm_up ) {
		return 0;
	}
	knl_wm_lk();

	/* the order is a permutation of 0..n-1 */
	for ( z = 0; z < knl_wm_nopen; z++ ) {
		seen = 0;
		for ( i = 0; i < knl_wm_wcap; i++ ) {
			if ( WMW(i).used && WMW(i).z == z ) {
				seen++;
			}
		}
		if ( seen != 1 ) {
			faults++;
		}
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( !WMW(i).used ) {
			continue;
		}
		if ( WMW(i).z < 0 || WMW(i).z >= knl_wm_nopen ) {
			faults++;
		}

		/* one out of sight for its group is a subordinate window, and not shown */
		if ( WMW(i).away && ( WMW(i).visible || WMW(i).parent <= 0 ) ) {
			faults++;
		}

		/* the work area is what the one function says it is */
		knl_wm_work_of(&WMW(i).outer, WMW(i).attr, &work);
		if ( work.left != WMW(i).work.left
		  || work.top != WMW(i).work.top
		  || work.right != WMW(i).work.right
		  || work.bottom != WMW(i).work.bottom ) {
			faults++;
		}

		/* the surface is large enough for the window it belongs to */
		if ( WMW(i).pix_pages < knl_wm_win_pages(&WMW(i).outer) ) {
			faults++;
		}
		if ( WMW(i).pixels == NULL ) {
			faults++;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);

	return faults;
}

/* ---------------------------------------------------------------- start-up */

/* What the object layer asks of the windows and the trays (obj.h) */
LOCAL CONST T_OBWIN wm_obwin = {
	knl_wmobj_peek, knl_wmobj_peek_self, knl_wmobj_content_peek, knl_wmobj_reqq_peek,
	knl_wmfunc_granted, knl_wmfunc_prc_end, knl_wmobj_prc_end,
	knl_wmobj_shown_any, wm_obj_showing_main,
	knl_svc_wm_granted, knl_dp_prc_end
};
LOCAL CONST T_SESWIN wm_seswin = {
	knl_wm_ses_switched, knl_wm_ses_gone, knl_tray_ses_made, knl_tray_ses_gone, knl_tray_uuid
};

/*
 * Given before the screen is looked for: a machine without one has the
 * objects, the sessions and the trays all the same
 */
LOCAL void ob_regist( void )
{
	knl_obwin_regist(&wm_obwin);
	knl_seswin_regist(&wm_seswin);
	knl_uconf_regist();
	knl_om_regist();
	knl_svc_dp_regist();
	knl_svc_wm_regist();
}

/*
 * What the input layer and the screen driver call of the window layer.
 * Registered before the input devices are read; each function looks for
 * itself whether the windows are up yet.
 */
LOCAL CONST T_HIDHOOK	wm_hid_hook = {
	.moved		= knl_wm_pointer_hint,
	.event		= knl_fq_input,
	.grabbing	= knl_fq_grabbing,
	.press_now	= knl_wm_press_now,
	.hold		= knl_pt_hold,
	.remap		= km_remap,
	.mods_away	= km_mods_away,
	.kana		= km_kana,
};

LOCAL CONST T_DISPHOOK	wm_disp_hook = {
	.changing	= knl_wm_screen_changing,
	.kept		= knl_wm_screen_kept,
	.changed	= knl_wm_screen_changed,
};

LOCAL void wm_dev_hook( void )
{
	knl_hid_hook(&wm_hid_hook);
	knl_disp_hook(&wm_disp_hook);
}

EXPORT INT knl_wm_init( void )
{
	T_CMTX	cmtx;

	ob_regist();
	if ( knl_wm_up ) {
		return 1;
	}
	wm_dev_hook();
	if ( ts_disp_ref(&knl_wm_spec) < E_OK ) {
		return 0;			/* no screen to put windows on */
	}
	knl_look_init();			/* the numbers before anything reads them */
	knl_wm_view_take();
	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	knl_wm_mtxid = tk_cre_mtx(&cmtx);
	if ( knl_wm_mtxid <= 0 ) {
		return E_LIMIT;
	}
	knl_wm_sys_mtxid = tk_cre_mtx(&cmtx);
	if ( knl_wm_sys_mtxid <= 0 ) {
		tk_del_mtx(knl_wm_mtxid);
		knl_wm_mtxid = 0;
		return E_LIMIT;
	}
	(void)knl_pn_init();			/* the panels drawn one task at a time */
	/*
	 * One environment for the frames of every window. It is retargeted
	 * at each window's own pixels as that window's frame is drawn,
	 * which is why one is enough.
	 */
	knl_wm_sys_gid = dp_open();
	if ( knl_wm_sys_gid < 0 ) {
		tk_del_mtx(knl_wm_sys_mtxid);
		tk_del_mtx(knl_wm_mtxid);
		knl_wm_sys_mtxid = 0;
		knl_wm_mtxid = 0;
		return E_LIMIT;
	}
	(void)dp_set_watch(knl_wm_sys_gid, TRUE);	/* the frames drawn are built again */
	(void)dp_set_scale(knl_wm_sys_gid, knl_wm_scale);
	cp_hold_set(hold_stages);
	knl_wm_up = TRUE;
	knl_wm_cp_start();				/* the compositor (without it each caller builds) */
	knl_gpu_end_hook = knl_wm_gs_job_over;		/* a BO waiting for the GPU shown once its jobs are over */

	/* the task that carries the windows opening and closing; without it they just appear */
	{
		T_CTSK	ct;

		knl_memset(&ct, 0, sizeof(ct));
		ct.tskatr = TA_HLNG | TA_RNG0;
		ct.task = (FP)knl_wm_mo_task;
		ct.itskpri = MO_PRI;
		ct.stksz = 32 * 1024;
		knl_wm_mo_tsk = tk_cre_tsk(&ct);
		if ( knl_wm_mo_tsk > 0 && tk_sta_tsk(knl_wm_mo_tsk, 0) < E_OK ) {
			(void)tk_del_tsk(knl_wm_mo_tsk);
			knl_wm_mo_tsk = 0;
		}
		if ( knl_wm_mo_tsk < 0 ) {
			knl_wm_mo_tsk = 0;
		}
	}
	(void)knl_fq_init();			/* 強制終了: Shift+Pause and its window */

	return 1;
}
