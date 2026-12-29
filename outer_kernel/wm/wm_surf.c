/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_surf.c
 *	What a process draws a window's work area in: a surface of pages it
 *	shares with the kernel, or BOs of the GPU shown in place
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/proc.h>
#include <ts/look.h>
#include "tkernel/pfalloc.h"
#include "wm_int.h"

/* ---------------------------------------------------------------- surfaces of processes */

/*
 * The surface of a window, taken from it with the lock held and let go
 * of after: putting the page of nothing in the process's place waits for
 * the process table, which is not taken while this lock is held.
 */
LOCAL INT	wm_surf_n = 0;		/* surfaces there are; under the lock */
LOCAL UD	wm_surf_pg = 0;		/* and their pages */
LOCAL UW	wm_surf_serial = 0;

EXPORT void knl_wm_surf_take( WMWIN *w, WMSURF *out )
{
	*out = w->surf;
	if ( w->surf.kva != NULL ) {
		wm_surf_n--;
		wm_surf_pg -= w->surf.pages;
	}
	w->surf.kva = NULL;
}

/*
 * The process's addresses first, then the pages: a write the process
 * still makes there after this goes to the page of nothing, never into
 * pages given to something else.
 */
EXPORT void knl_wm_surf_drop( CONST WMSURF *s )
{
	if ( s->kva == NULL ) {
		return;
	}
	(void)knl_prc_sink_shared(s->pid, s->uva, s->pages * PAGE_SIZE);
	knl_vunmap(s->kva, s->pages);
}

LOCAL void surf_tell( CONST WMSURF *s, T_WMSURF *out )
{
	out->addr = (void *)s->uva;
	out->width = s->w;
	out->height = s->h;
	out->pitch = s->w * (INT)sizeof(UW);
	out->serial = s->serial;
}

/*
 * A surface as large as the work area is now: the one the window has
 * when it is the process's and of that size, else a new one in place of
 * whatever it had. The pages are cleared before the process sees them.
 * They are made and mapped with the lock let go of (mapping waits for
 * the process table), so the window is looked for again after, by its
 * serial: its number may have been closed and opened again meanwhile.
 */
EXPORT ER wm_surf_get( INT wid, ID pid, T_WMSURF *s )
{
	WMWIN	*w;
	WMSURF	nw, old;
	INT	ww, wh;
	UW	serial;
	ER	er;

	if ( s == NULL || pid <= 0 ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	ww = w->work.right - w->work.left;
	wh = w->work.bottom - w->work.top;
	serial = w->serial;
	if ( w->surf.kva != NULL && w->surf.pid == pid && w->surf.w == ww && w->surf.h == wh ) {
		surf_tell(&w->surf, s);
		tk_unl_mtx(knl_wm_mtxid);
		return E_OK;
	}
	tk_unl_mtx(knl_wm_mtxid);
	if ( ww <= 0 || wh <= 0 ) {
		return E_OBJ;
	}

	knl_memset(&nw, 0, sizeof(nw));
	nw.pages = ( (UD)ww * (UD)wh * sizeof(UW) + PAGE_SIZE - 1 ) / PAGE_SIZE;
	nw.kva = (UB *)knl_vmap(nw.pages, 0);
	if ( nw.kva == NULL ) {
		return E_NOMEM;
	}
	knl_memset(nw.kva, 0, (SZ)( nw.pages * PAGE_SIZE ));
	er = knl_prc_map_kernel(pid, nw.kva, nw.pages * PAGE_SIZE, &nw.uva);
	if ( er < E_OK ) {
		knl_vunmap(nw.kva, nw.pages);
		return er;
	}
	nw.pid = pid;
	nw.w = ww;
	nw.h = wh;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL || w->serial != serial ) {
		tk_unl_mtx(knl_wm_mtxid);
		knl_wm_surf_drop(&nw);
		return E_ID;
	}
	knl_wm_surf_take(w, &old);
	nw.serial = ++wm_surf_serial;
	w->surf = nw;
	wm_surf_n++;
	wm_surf_pg += nw.pages;
	surf_tell(&w->surf, s);
	tk_unl_mtx(knl_wm_mtxid);
	knl_wm_surf_drop(&old);

	return E_OK;
}

/*
 * A rectangle c of a surface in view pixels into the window's own
 * pixels at the scale, each of the surface's pixels as large as a view
 * pixel is (the nearest one taken for each pixel of the window); ox, oy
 * is the work area's corner from the window's.
 */
LOCAL void surf_put_scaled( CONST WMWIN *w, CONST T_DPRECT *c, INT ox, INT oy )
{
	INT	Y0 = dv(oy + c->top), Y1 = dv(oy + c->bottom), X0 = dv(ox + c->left), X1 = dv(ox + c->right);
	CONST UINT	scale = knl_wm_scale, wpitch = knl_wm_wpitch;	/* the lock is held */
	INT	X, Y;

	for ( Y = Y0; Y < Y1; Y++ ) {
		INT		y = disp_view_of(Y, scale) - oy;
		UW		*d = (UW *)( w->pixels + (UD)Y * wpitch );
		CONST UW	*s = (CONST UW *)w->surf.kva + (UD)y * (UD)w->surf.w;

		for ( X = X0; X < X1; X++ ) {
			d[X] = s[disp_view_of(X, scale) - ox];
		}
	}
}

/*
 * Rectangles of the surface (work area coordinates) into the window's
 * own pixels, as far as both reach, and noted as drawn by the calling
 * task: its next wm_update builds them. The copy is made with the lock
 * held, which the compositor holds while it builds, so no build reads
 * the window half written.
 */
EXPORT ER wm_surf_put( INT wid, ID pid, CONST T_DPRECT *r, INT n )
{
	WMWIN		*w;
	T_DPRECT	c, lim, s;
	INT		i, y, ox, oy;

	if ( r == NULL || n <= 0 || n > WM_PUT_MAX ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	if ( w->surf.kva == NULL || w->surf.pid != pid || w->pixels == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OBJ;			/* no surface of this process's */
	}
	w->drawn = TRUE;
	lim.left = 0;
	lim.top = 0;
	lim.right = w->work.right - w->work.left;
	lim.bottom = w->work.bottom - w->work.top;
	if ( lim.right > w->surf.w )  lim.right = w->surf.w;
	if ( lim.bottom > w->surf.h ) lim.bottom = w->surf.h;
	ox = w->work.left - w->outer.left;
	oy = w->work.top - w->outer.top;
	for ( i = 0; i < n; i++ ) {
		c = r[i];
		if ( !rect_cut(&c, &lim) ) {
			continue;
		}
		if ( knl_wm_scale != 100 ) {
			surf_put_scaled(w, &c, ox, oy);
		} else {
			for ( y = c.top; y < c.bottom; y++ ) {
				row_copy((UW *)( w->pixels + (UD)( oy + y ) * knl_wm_spec.pitch ) + ox + c.left,
					 (CONST UW *)w->surf.kva + (UD)y * (UD)w->surf.w + c.left, c.right - c.left);
			}
		}
		s.left = c.left + w->work.left;
		s.top = c.top + w->work.top;
		s.right = c.right + w->work.left;
		s.bottom = c.bottom + w->work.top;
		knl_wm_touched(&s);
	}
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT void knl_wm_surf_prc_end( ID pid )
{
	WMSURF	gone[16];
	INT	i, n;

	if ( pid <= 0 || knl_wm_mtxid <= 0 ) {
		return;
	}
	do {
		n = 0;
		knl_wm_lk();
		for ( i = 0; i < knl_wm_wcap && n < 16; i++ ) {
			if ( WMW(i).used && WMW(i).surf.kva != NULL && WMW(i).surf.pid == pid ) {
				knl_wm_surf_take(&WMW(i), &gone[n++]);
			}
		}
		tk_unl_mtx(knl_wm_mtxid);
		for ( i = 0; i < n; i++ ) {
			knl_wm_surf_drop(&gone[i]);
		}
	} while ( n == 16 );
}

EXPORT INT knl_wm_surf_count( UD *p_pages )
{
	INT	n;

	knl_wm_lk();
	n = wm_surf_n;
	if ( p_pages != NULL ) {
		*p_pages = wm_surf_pg;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return n;
}

EXPORT ER knl_wm_surf_ref( INT wid, ID *p_pid, UBINT *p_va, UD *p_pages )
{
	WMWIN	*w;
	ER	er = E_NOEXS;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		er = E_ID;
	} else if ( w->surf.kva != NULL ) {
		if ( p_pid != NULL )   *p_pid = w->surf.pid;
		if ( p_va != NULL )    *p_va = w->surf.uva;
		if ( p_pages != NULL ) *p_pages = w->surf.pages;
		er = E_OK;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return er;
}

/* ---------------------------------------------------------------- work areas shown from BOs of the GPU */

/*
 * A program whose pictures the GPU draws gives a window two BOs and says
 * which to show (OB_WR_GSURF, wmobj.c). The BO shown is laid over the
 * work area as a window of its own with no frame, solid, just in front
 * of the window, so whoever builds the screen -- the processor or the
 * GPU -- reads the BO's pages where it would read the window's, and the
 * picture is never copied. Where it cannot be so laid (the window seen
 * through, at another scale, opening, with an outline of its own, its
 * corners round into the work area), the processor copies the BO into
 * the window's own pixels instead and the window is laid as it always
 * was.
 *
 * A BO asked to be shown waits until no job of the GPU that uses it is
 * left, so that a picture is never seen half drawn; the compositor
 * looks at that as each build begins, and is woken each time a job is
 * over while one waits (knl_wm_gs_job_over). Once shown, the window is told,
 * and its program may have the other BO drawn: no build reads the BO
 * shown before once this one is.
 */
LOCAL INT	wm_gs_n = 0;		/* windows given BOs; under the lock */
LOCAL UW	wm_gs_waits = 0;	/* BOs waiting to be shown; read without the lock */
EXPORT UW	knl_wm_gs_hint = 0;		/* a job was over while one waited */

/* A job of the GPU is over: the compositor woken when a BO waits for its jobs */
EXPORT void knl_wm_gs_job_over( void )
{
	if ( __atomic_load_n(&wm_gs_waits, __ATOMIC_ACQUIRE) == 0 ) {
		return;
	}
	__atomic_store_n(&knl_wm_gs_hint, 1, __ATOMIC_RELEASE);
	knl_wm_cp_wake();
}

/* What a window was given taken from it under the lock, let go of after (knl_wm_gs_drop) */
EXPORT void knl_wm_gs_take( WMWIN *w, WMGSURF *out )
{
	*out = w->gs;
	if ( w->gs.bo[0] != NULL ) {
		wm_gs_n--;
		if ( w->gs.wait >= 0 ) {
			__atomic_sub_fetch(&wm_gs_waits, 1, __ATOMIC_ACQ_REL);
		}
	}
	knl_memset(&w->gs, 0, sizeof(w->gs));
	w->gs.shown = -1;
	w->gs.wait = -1;
}

/*
 * Without the lock: taking the kernel's view away tells whatever
 * entered its pages in a GPU's MMU (knl_vunmap_hook), and the BO goes
 * with the last reference.
 */
EXPORT void knl_wm_gs_drop( CONST WMGSURF *g )
{
	INT	i;

	for ( i = 0; i < OB_GS_BUFS; i++ ) {
		if ( g->bo[i] == NULL ) {
			continue;
		}
		if ( g->kva[i] != NULL ) {
			knl_gpu_bo_kunmap(g->bo[i], g->kva[i]);
		}
		knl_gpu_bo_put(g->bo[i]);
	}
}

/*
 * A rectangle r of the work area (view pixels) of the BO shown into the
 * window's own pixels, as far as the work area and the BO both reach;
 * at a scale other than 100, each of the BO's pixels as large as a view
 * pixel (the nearest one taken for each pixel of the window).
 */
LOCAL void gs_put( CONST WMWIN *w, CONST T_DPRECT *r )
{
	CONST WMGSURF	*g = &w->gs;
	CONST UB	*src;
	T_DPRECT	c = *r, lim;
	CONST UINT	scale = knl_wm_scale, wpitch = knl_wm_wpitch;	/* the lock is held */
	INT		ox, oy, x, y;

	if ( g->shown < 0 || w->pixels == NULL ) {
		return;
	}
	src = g->kva[g->shown];
	lim.left = 0;
	lim.top = 0;
	lim.right = w->work.right - w->work.left;
	lim.bottom = w->work.bottom - w->work.top;
	if ( lim.right > g->w )  lim.right = g->w;
	if ( lim.bottom > g->h ) lim.bottom = g->h;
	if ( !rect_cut(&c, &lim) ) {
		return;
	}
	ox = w->work.left - w->outer.left;
	oy = w->work.top - w->outer.top;
	if ( scale != 100 ) {
		INT	Y0 = dv(oy + c.top), Y1 = dv(oy + c.bottom), X0 = dv(ox + c.left), X1 = dv(ox + c.right);

		for ( y = Y0; y < Y1; y++ ) {
			INT		sy = disp_view_of(y, scale) - oy;
			UW		*d = (UW *)( w->pixels + (UD)y * wpitch );
			CONST UW	*s = (CONST UW *)( src + (UD)sy * g->pitch );

			for ( x = X0; x < X1; x++ ) {
				d[x] = s[disp_view_of(x, scale) - ox];
			}
		}
		return;
	}
	for ( y = c.top; y < c.bottom; y++ ) {
		row_copy((UW *)( w->pixels + (UD)( oy + y ) * wpitch ) + ox + c.left,
			 (CONST UW *)( src + (UD)y * g->pitch ) + c.left, c.right - c.left);
	}
}

/* The window's own pixels made to hold the BO shown, when they do not */
EXPORT void knl_wm_gs_keep( WMWIN *w )
{
	T_DPRECT	all;

	if ( w->gs.bo[0] == NULL || w->gs.shown < 0 || w->gs.in_pix || w->pixels == NULL ) {
		return;
	}
	all.left = 0;
	all.top = 0;
	all.right = w->gs.w;
	all.bottom = w->gs.h;
	gs_put(w, &all);
	w->gs.in_pix = TRUE;
}

/*
 * Whether the BO shown may be laid over the work area itself: the work
 * area solid and keyed by no colour, the window standing still with no
 * outline of its own, at the scale of 100, and no round corner cutting
 * into the work area. A window seen through is laid as it was, from its
 * own pixels with the BO copied into them, so that what shows through
 * it and what is spread behind it are worked out as before.
 */
LOCAL BOOL gs_front( CONST WMWIN *w, CONST LOOKNOW *l, UD now )
{
	T_CPWIN	cp;
	INT	rad;

	if ( w->gs.bo[0] == NULL || w->gs.shown < 0 || !w->visible || w->pixels == NULL
	  || knl_wm_scale != 100 || w->own != NULL || ( w->attr & WM_ATTR_POPUP ) != 0 ) {
		return FALSE;
	}
	knl_wm_win_cp(w, l, now, &cp);
	if ( CP_MOVING(&cp) || cp.a_work < 255 || cp.keyed ) {
		return FALSE;
	}
	rad = cp_round_of(&cp.outer, cp.round);
	if ( rad > 0
	  && ( cp.work.left < cp.outer.left + rad || cp.work.right > cp.outer.right - rad )
	  && ( cp.work.top < cp.outer.top + rad || cp.work.bottom > cp.outer.bottom - rad ) ) {
		return FALSE;
	}
	return TRUE;
}

/*
 * As a build begins, with the lock held: how each window given BOs is to
 * be laid in it, and its own pixels made to hold the BO shown where the
 * BO is not laid itself.
 */
EXPORT void knl_wm_gs_ready( CONST LOOKNOW *l, UD now )
{
	INT	i;

	if ( wm_gs_n == 0 ) {
		return;
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		WMWIN	*w = &WMW(i);

		if ( !w->used || w->gs.bo[0] == NULL ) {
			continue;
		}
		w->gs.laid = gs_front(w, l, now);
		if ( !w->gs.laid ) {
			knl_wm_gs_keep(w);
		}
	}
}

/*
 * As a build begins, with the lock held: each BO waiting whose jobs are
 * all over is shown, what it changed added to what is to be built, and
 * the window put in 'told'; how many. Those left over for want of room
 * there are shown at the next build.
 */
EXPORT INT knl_wm_gs_switch( PARTS *p, CONST LOOKNOW *l, UD now, GSTOLD *told )
{
	INT	i, k, n = 0;

	if ( __atomic_load_n(&wm_gs_waits, __ATOMIC_ACQUIRE) == 0 ) {
		return 0;
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		WMWIN		*w = &WMW(i);
		WMGSURF		*g = &w->gs;
		T_GPUBOINFO	bi;
		T_DPRECT	all, r;
		CONST T_DPRECT	*rs;
		INT		nr;

		if ( !w->used || g->bo[0] == NULL || g->wait < 0 ) {
			continue;
		}
		if ( knl_gpu_bo_ref(g->bo[g->wait], &bi) < E_OK || bi.busy != 0 ) {
			/*
			 * The GPU is still drawing it. Still so a build after the
			 * one it was asked for, the frame is late: its jobs that
			 * have not started are hurried.
			 */
			if ( g->wait_builds++ >= 1 ) knl_gpu_bo_boost(g->bo[g->wait]);
			continue;
		}
		if ( n == GS_TELL_MAX ) {
			__atomic_store_n(&knl_wm_gs_hint, 1, __ATOMIC_RELEASE);
			break;
		}
		g->shown = g->wait;
		g->shown_serial = g->wait_serial;
		g->wait = -1;
		__atomic_sub_fetch(&wm_gs_waits, 1, __ATOMIC_ACQ_REL);
		all.left = 0;
		all.top = 0;
		all.right = g->w;
		all.bottom = g->h;
		rs = g->whole ? &all : g->rect;
		nr = g->whole ? 1 : g->nrect;
		if ( gs_front(w, l, now) ) {
			g->in_pix = FALSE;		/* the BO itself is laid: its pixels are not kept up */
		} else if ( !g->in_pix ) {
			knl_wm_gs_keep(w);
		} else {
			for ( k = 0; k < nr; k++ ) {
				gs_put(w, &rs[k]);
			}
		}
		if ( SHOWN(w) ) {
			for ( k = 0; k < nr; k++ ) {
				r = rs[k];
				if ( !rect_cut(&r, &all) ) {
					continue;
				}
				r.left += w->work.left;
				r.right += w->work.left;
				r.top += w->work.top;
				r.bottom += w->work.top;
				knl_wm_spread_add(p, &r, l, now);
			}
		}
		told[n].wid = w->wid;
		told[n].idx = g->shown;
		told[n].serial = g->shown_serial;
		n++;
	}
	return n;
}

EXPORT ER wm_gsurf_set( INT wid, ID pid, struct gpubo *CONST *bo, INT gw, INT gh, UINT pitch )
{
	WMWIN		*w;
	WMGSURF		nw, old;
	T_GPUBOINFO	bi;
	UW		serial;
	INT		i;
	ER		er;

	if ( bo == NULL || gw <= 0 || gh <= 0 || gw > 16384 || gh > 16384
	  || pitch % OB_GS_PITCH != 0 || pitch < (UINT)gw * sizeof(UW) ) {
		return E_PAR;
	}
	for ( i = 0; i < OB_GS_BUFS; i++ ) {
		if ( bo[i] == NULL || knl_gpu_bo_ref(bo[i], &bi) < E_OK
		  || (UD)bi.size < (UD)pitch * (UD)gh ) {
			return E_PAR;
		}
	}
	if ( bo[0] == bo[1] ) {
		return E_PAR;			/* one is drawn while the other is shown */
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	serial = w->serial;
	tk_unl_mtx(knl_wm_mtxid);

	/* the kernel's view of their pages, made with the lock let go of */
	knl_memset(&nw, 0, sizeof(nw));
	nw.shown = -1;
	nw.wait = -1;
	er = E_OK;
	for ( i = 0; i < OB_GS_BUFS && er >= E_OK; i++ ) {
		void	*va = NULL;

		knl_gpu_bo_get(bo[i]);
		nw.bo[i] = bo[i];
		er = knl_gpu_bo_kmap(bo[i], &va);
		nw.kva[i] = (UB *)va;
	}
	if ( er < E_OK ) {
		knl_wm_gs_drop(&nw);
		return er;
	}
	nw.pid = pid;
	nw.w = gw;
	nw.h = gh;
	nw.pitch = pitch;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL || w->serial != serial ) {
		tk_unl_mtx(knl_wm_mtxid);
		knl_wm_gs_drop(&nw);
		return E_ID;
	}
	knl_wm_gs_keep(w);			/* the window goes on showing what it did until one is shown */
	knl_wm_gs_take(w, &old);
	w->gs = nw;
	wm_gs_n++;
	tk_unl_mtx(knl_wm_mtxid);
	knl_wm_gs_drop(&old);

	return E_OK;
}

EXPORT ER wm_gsurf_show( INT wid, ID pid, INT idx, UW serial, CONST T_DPRECT *r, INT n )
{
	WMWIN	*w;
	WMGSURF	*g;
	INT	i;

	if ( idx < 0 || idx >= OB_GS_BUFS || n < 0 || n > OB_GS_RECTS || ( n > 0 && r == NULL ) ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	g = &w->gs;
	if ( g->bo[0] == NULL || g->pid != pid ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OBJ;			/* no BOs given by this process */
	}
	if ( g->wait < 0 ) {
		g->whole = FALSE;
		g->nrect = 0;
		__atomic_add_fetch(&wm_gs_waits, 1, __ATOMIC_ACQ_REL);
	}
	/* one waiting already gives its rectangles to this one, which takes its place */
	if ( n == 0 || g->nrect + n > OB_GS_RECTS ) {
		g->whole = TRUE;
	}
	for ( i = 0; !g->whole && i < n; i++ ) {
		g->rect[g->nrect++] = r[i];
	}
	g->wait = idx;
	g->wait_serial = serial;
	g->wait_builds = 0;
	w->drawn = TRUE;
	tk_unl_mtx(knl_wm_mtxid);
	(void)knl_wm_ask(ASK_UPD, NULL);		/* not waited for: shown once the GPU is done with it */

	return E_OK;
}

EXPORT ER wm_gsurf_drop( INT wid, ID pid )
{
	WMWIN	*w;
	WMGSURF	old;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	if ( w->gs.bo[0] == NULL || w->gs.pid != pid ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_OBJ;
	}
	knl_wm_gs_keep(w);			/* the last picture stays, in its own pixels */
	knl_wm_gs_take(w, &old);
	if ( w->visible ) {
		knl_wm_gone_add(&w->work);
	}
	tk_unl_mtx(knl_wm_mtxid);
	knl_wm_gs_drop(&old);
	(void)knl_wm_ask(ASK_UPD, NULL);

	return E_OK;
}

EXPORT ER wm_gsurf_ref( INT wid, T_OBWGSTAT *st )
{
	WMWIN	*w;

	if ( st == NULL ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	knl_memset(st, 0, sizeof(*st));
	st->set = (BOOL)( w->gs.bo[0] != NULL );
	st->shown = st->set ? w->gs.shown : -1;
	st->shown_serial = w->gs.shown_serial;
	st->waiting = st->set ? w->gs.wait : -1;
	st->waiting_serial = w->gs.wait_serial;
	st->laid = (BOOL)( st->set && w->gs.laid );
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/* The BOs a process gave, let go of as it ends: the windows keep the last picture */
EXPORT void knl_wm_gsurf_prc_end( ID pid )
{
	WMGSURF	gone[16];
	INT	i, n;

	if ( pid <= 0 || knl_wm_mtxid <= 0 ) {
		return;
	}
	do {
		n = 0;
		knl_wm_lk();
		for ( i = 0; i < knl_wm_wcap && n < 16; i++ ) {
			WMWIN	*w = &WMW(i);

			if ( w->used && w->gs.bo[0] != NULL && w->gs.pid == pid ) {
				knl_wm_gs_keep(w);
				knl_wm_gs_take(w, &gone[n++]);
				if ( w->visible ) {
					knl_wm_gone_add(&w->work);
				}
			}
		}
		tk_unl_mtx(knl_wm_mtxid);
		for ( i = 0; i < n; i++ ) {
			knl_wm_gs_drop(&gone[i]);
		}
	} while ( n == 16 );
}

EXPORT INT knl_wm_gsurf_count( void )
{
	INT	n;

	knl_wm_lk();
	n = wm_gs_n;
	tk_unl_mtx(knl_wm_mtxid);

	return n;
}

EXPORT ER knl_wm_gsurf_bo( INT wid, INT idx, struct gpubo **p_bo )
{
	WMWIN	*w;
	ER	er = E_NOEXS;

	if ( idx < 0 || idx >= OB_GS_BUFS || p_bo == NULL ) {
		return E_PAR;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		er = E_ID;
	} else if ( w->gs.bo[0] != NULL ) {
		*p_bo = w->gs.bo[idx];
		er = E_OK;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return er;
}

/* The window's own pixel at (x, y) of its work area, in view pixels */
EXPORT ER knl_wm_gsurf_own_px( INT wid, INT x, INT y, UW *p_px )
{
	WMWIN	*w;
	ER	er = E_OK;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL || w->pixels == NULL ) {
		er = E_ID;
	} else if ( x < 0 || y < 0 || x >= w->work.right - w->work.left || y >= w->work.bottom - w->work.top ) {
		er = E_PAR;
	} else {
		INT	px = dv(w->work.left - w->outer.left + x), py = dv(w->work.top - w->outer.top + y);

		*p_px = ((CONST UW *)( w->pixels + (UD)py * knl_wm_wpitch ))[px] & 0x00FFFFFFU;
	}
	tk_unl_mtx(knl_wm_mtxid);

	return er;
}
