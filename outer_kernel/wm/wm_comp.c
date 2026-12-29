/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_comp.c
 *	What of the screen is to be built again, gathered, and the compositor:
 *	the task that builds it (design 10.4.5)
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/time.h>
#include "wmobj.h"
#include "wmlayer.h"
#include "wm_int.h"
#include <ts/dlog.h>

#define WM_PART_SLACK	8192

/* The rectangle round a and b, and how many pixels it holds that neither of them does */
LOCAL UD part_waste( CONST T_DPRECT *a, CONST T_DPRECT *b, T_DPRECT *u )
{
	T_DPRECT	o = *a;
	UD		both = part_area(a) + part_area(b);

	u->left   = ( a->left < b->left ) ? a->left : b->left;
	u->top    = ( a->top < b->top ) ? a->top : b->top;
	u->right  = ( a->right > b->right ) ? a->right : b->right;
	u->bottom = ( a->bottom > b->bottom ) ? a->bottom : b->bottom;
	if ( rect_cut(&o, b) ) {
		both -= part_area(&o);
	}
	return part_area(u) - both;
}

EXPORT void knl_wm_parts_add( PARTS *s, CONST T_DPRECT *r0 )
{
	T_DPRECT	r = *r0, u;
	UD		w, best_w;
	INT		i, best;

	if ( r.right <= r.left || r.bottom <= r.top ) {
		return;
	}
	for ( ;; ) {
		for ( i = 0; i < s->n; i++ ) {
			if ( part_waste(&s->r[i], &r, &u) <= WM_PART_SLACK ) {
				break;
			}
		}
		if ( i == s->n ) {
			if ( s->n < WM_PARTS ) {
				s->r[s->n++] = r;
				return;
			}
			best = 0;
			best_w = part_waste(&s->r[0], &r, &u);
			for ( i = 1; i < s->n; i++ ) {
				w = part_waste(&s->r[i], &r, &u);
				if ( w < best_w ) {
					best_w = w;
					best = i;
				}
			}
			i = best;
			(void)part_waste(&s->r[i], &r, &u);
		}
		r = u;				/* joined, and tried against the rest again */
		s->r[i] = s->r[--s->n];
	}
}

/*
 * Places of the screen to be laid again at the next wm_update that no
 * window's damage covers: where windows stood that have since been
 * closed, a window brought forward or sent back (what it covers has
 * changed, not what it holds), and a frame drawn again when the input
 * moved (the frame is outside the work area the damage speaks of).
 */
LOCAL PARTS	wm_gone;

EXPORT void knl_wm_gone_add( CONST T_DPRECT *r )
{
	knl_wm_parts_add(&wm_gone, r);
}

/* A window's place laid again, with the shadow it throws */
EXPORT void knl_wm_gone_win( CONST WMWIN *w )
{
	T_DPRECT	r;

	knl_wm_reach_of(w, &r);
	knl_wm_gone_add(&r);
}

/* All of the screen laid again: the look, the scheme or the ground changed */
EXPORT void knl_wm_gone_all( void )
{
	T_DPRECT	r;

	r.left = 0;  r.top = 0;
	r.right = knl_wm_vw;
	r.bottom = knl_wm_vh;
	knl_wm_gone_add(&r);
}

/*
 * How the builds and the flips kept to the refresh (T_WMFRAMES,
 * T_DISPFRAME), written every WM_FRAMES_MS while the screen is built at
 * least WM_FRAMES_MIN times a second: something moving, or a program
 * putting frame after frame. Two lines, "wm: frames:" and "disp:
 * frames:", of what the counts came to in that time (design 10.4.5).
 */
#define WM_FRAMES_MS	10000
#define WM_FRAMES_MIN	20
#define WM_FRAME_US	16667		/* a refresh at 60 Hz: the least time between two builds where the sends do not keep it */

LOCAL T_WMFRAMES	wm_fr;
LOCAL UD		wm_fr_t0 = 0;
LOCAL T_WMFRAMES	wm_fr_was;
LOCAL T_DISPFRAME	wm_fr_dwas;

EXPORT ER wm_frames( T_WMFRAMES *st )
{
	if ( st == NULL ) {
		return E_PAR;
	}
	*st = wm_fr;
	return E_OK;
}

/* Whether it is time the counts were written, and what they came to since */
EXPORT BOOL knl_wm_frames_take( UD now, WMFRAMES *o )
{
	T_DISPFRAME	ds;
	INT		i;

	knl_memset(&ds, 0, sizeof(ds));
	(void)ts_disp_frames(&ds);
	if ( wm_fr_t0 == 0 || now < wm_fr_t0 ) {
		wm_fr_t0 = now;
		wm_fr_was = wm_fr;
		wm_fr_dwas = ds;
		return FALSE;
	}
	if ( now - wm_fr_t0 < WM_FRAMES_MS ) {
		return FALSE;
	}
	o->ms = now - wm_fr_t0;
	o->w.builds = wm_fr.builds - wm_fr_was.builds;
	o->w.apart = wm_fr.apart - wm_fr_was.apart;
	o->w.apart_us = wm_fr.apart_us - wm_fr_was.apart_us;
	o->w.late = wm_fr.late - wm_fr_was.late;
	o->w.lay_us = wm_fr.lay_us - wm_fr_was.lay_us;
	o->w.send_us = wm_fr.send_us - wm_fr_was.send_us;
	o->w.paced_us = wm_fr.paced_us - wm_fr_was.paced_us;
	o->w.waits = wm_fr.waits - wm_fr_was.waits;
	o->w.wait_us = wm_fr.wait_us - wm_fr_was.wait_us;
	/* the most of each since it was last written */
	o->w.apart_max = wm_fr.apart_max;
	o->w.lay_max = wm_fr.lay_max;
	o->w.send_max = wm_fr.send_max;
	o->w.wait_max = wm_fr.wait_max;
	wm_fr.apart_max = wm_fr.lay_max = wm_fr.send_max = wm_fr.wait_max = 0;
	o->d = ds;
	o->d.flips = ds.flips - wm_fr_dwas.flips;
	for ( i = 0; i < 5; i++ ) o->d.apart[i] = ds.apart[i] - wm_fr_dwas.apart[i];
	for ( i = 0; i < 4; i++ ) o->d.phase[i] = ds.phase[i] - wm_fr_dwas.phase[i];
	o->d.due = ds.due - wm_fr_dwas.due;
	o->d.taken = ds.taken - wm_fr_dwas.taken;
	o->d.waited = ds.waited - wm_fr_dwas.waited;
	o->d.spin_us = ds.spin_us - wm_fr_dwas.spin_us;
	o->d.sleep_us = ds.sleep_us - wm_fr_dwas.sleep_us;
	o->d.off = ds.off - wm_fr_dwas.off;
	wm_fr_t0 = now;
	wm_fr_was = wm_fr;
	wm_fr_dwas = ds;
	return ( o->w.builds * 1000 >= (UD)WM_FRAMES_MIN * o->ms );
}

/* A build's laying and sending counted, us */
EXPORT void knl_wm_frames_lay( UD lay, UD send )
{
	wm_fr.lay_us += lay;
	if ( lay > wm_fr.lay_max ) wm_fr.lay_max = lay;
	wm_fr.send_us += send;
	if ( send > wm_fr.send_max ) wm_fr.send_max = send;
}

EXPORT void knl_wm_frames_print( CONST WMFRAMES *o )
{
	UD	ms = ( o->ms != 0 ) ? o->ms : 1;
	UD	nb = ( o->w.builds != 0 ) ? o->w.builds : 1;
	UD	na = ( o->w.apart != 0 ) ? o->w.apart : 1;
	UD	nw = ( o->w.waits != 0 ) ? o->w.waits : 1;
	UD	nd = ( o->d.waited != 0 ) ? o->d.waited : 1;

	DLOG(WM, (UB *)"wm: frames: in %ld ms %ld builds, %ld.%ld a second; %ld us apart (most %ld), "
		  "%ld over a refresh and a half; laying %ld us (most %ld), sending %ld us (most %ld), "
		  "asleep for the pace %ld us, a build each; %ld waits for a build, %ld us (most %ld)\n",
		  o->ms, o->w.builds, o->w.builds * 1000 / ms, o->w.builds * 10000 / ms % 10,
		  o->w.apart_us / na, o->w.apart_max, o->w.late,
		  o->w.lay_us / nb, o->w.lay_max, o->w.send_us / nb, o->w.send_max,
		  o->w.paced_us / nb, o->w.waits, o->w.wait_us / nw, o->w.wait_max);
	if ( o->d.flips == 0 ) {
		return;				/* one page: nothing of flips to say */
	}
	DLOG(DISP, (UB *)"disp: frames: refresh %ld us%s; %ld flips, refreshes apart 0:%ld 1:%ld 2:%ld 3:%ld 4+:%ld; "
		  "quarter after the blank %ld/%ld/%ld/%ld; %ld sends during a flip: %ld taken by the clock, "
		  "%ld waited (watching %ld us, asleep %ld us each), %ld blanks off the clock\n",
		  ( o->d.frame_ns != 0 ) ? o->d.frame_ns / 1000 : (UD)WM_FRAME_US,
		  ( o->d.frame_ns != 0 ) ? "" : " (taken to be)", o->d.flips,
		  o->d.apart[0], o->d.apart[1], o->d.apart[2], o->d.apart[3], o->d.apart[4],
		  o->d.phase[0], o->d.phase[1], o->d.phase[2], o->d.phase[3],
		  o->d.due, o->d.taken, o->d.waited, o->d.spin_us / nd, o->d.sleep_us / nd, o->d.off);
}

/* ---------------------------------------------------------------- the compositor */

/*
 * The screen is built by one task of its own, the compositor, and by no
 * one else. Whoever changes something says so -- a part of the screen
 * to be built (wm_composite_at), the whole of it (wm_composite), or
 * whatever has changed (wm_update) -- and the compositor builds what has
 * been asked for since it last built, all of it at once, at most once a
 * refresh of the screen. Ten changes made in the time the screen takes
 * to show one are built once. Where the screen flips and says when a
 * flip was taken, the send of a build waits for the flip before, and
 * that keeps the pace in step with the screen; elsewhere the builds keep
 * to places WM_FRAME_US apart. A build begins at once when none has
 * been made for a refresh; the asks that come while one is being made,
 * or before a refresh is over, wait for the next.
 *
 * What has changed is gathered when the build begins, not when it is
 * asked for: the damage the windows were given (wm_damage), the places
 * windows left or changed (wm_gone), and the rectangles drawn into
 * windows' pixels through their environments (dp_watch), each with as
 * much round it as a spread over it shows of the change. What a task
 * draws is kept apart, its own, until that task asks for a build: a
 * build another asks for, or the pointer moving, does not show a window
 * half drawn -- its page cleared and its letters not yet on it.
 *
 * wm_update, wm_composite and wm_composite_at return once what they asked
 * for is on the screen: what a caller draws next cannot be caught half
 * drawn, and a test reads the back buffer as the call left it. wm_post
 * asks for whatever has changed and returns at once, for one that does
 * not draw again straight away (a window coming in step by step);
 * wm_flush waits for everything asked so far. The pointer is laid at
 * each build where the input says it is; a move of it only wakes
 * the compositor (wm_pointer_moved, and the input layer itself through
 * knl_wm_pointer_hint), so the pointer follows the hand whatever the
 * program that moves it is doing.
 *
 * The compositor owns the FP/SIMD registers (TA_FPU), so the stages use
 * the vector unit there (compose_simd.c). Its priority is below the
 * input and the GPU, which it waits for, and above every program.
 */
#define WM_CP_PRI	10		/* below the input (8) and the GPU (9), above the programs */
#define WM_CP_STACK	( 64 * 1024 )
#define WM_WAITERS	16		/* callers waiting at once for a build, each with a bit of wm_wait_flg */

LOCAL PARTS	wm_ask;			/* the parts asked for, not yet built */
LOCAL UINT	wm_ask_what = 0;	/* and ASK_* */
LOCAL UW	wm_ask_seq = 0;		/* asks made; under the lock */
LOCAL UW	wm_built_seq = 0;	/* of those, built */
LOCAL ID	wm_cp_tsk = 0;
LOCAL UD	wm_cp_due = 0;		/* the earliest the next build may begin, ns */
LOCAL UD	wm_cp_began = 0;	/* when the last build began, ns */
LOCAL UW	wm_ptr_hint = 0;	/* the pointer moved since the compositor last looked */

/*
 * What was drawn into windows' pixels, each task's apart (a task with no
 * place of its own shares the last), under a lock of its own taken last
 * of all; and what the tasks that asked had drawn, to be built.
 */
#define WM_DRAWERS	16

typedef struct {
	ID	tid;			/* 0: free */
	PARTS	p;
} DRAWN;

LOCAL DRAWN	wm_drawn[WM_DRAWERS];
LOCAL PARTS	wm_drawn_any;
LOCAL ID	wm_touch_mtx = 0;
LOCAL PARTS	wm_ask_chg;		/* drawn and asked for; under the lock */

/*
 * The places of the callers waiting for a build; under the lock. A
 * caller waits for its place in wm_wait_room, then for its bit of
 * wm_wait_flg, which the compositor sets once the ask is built. The
 * wait for the bit is one a process's end cuts (E_RLWAI), and the caller
 * then gives its place back itself; a task stopped where it stood has
 * its place taken back with its windows (knl_wm_tsk_end).
 */
typedef struct {
	BOOL	used;
	BOOL	told;
	UW	seq;			/* waiting for this ask to be built */
	ID	tid;			/* the task waiting in it */
} WMWAIT;

#if WM_WAITERS > 32
#error "WM_WAITERS: one bit of an event flag each"
#endif

LOCAL WMWAIT	wm_wait[WM_WAITERS];
LOCAL ID	wm_wait_flg = 0;	/* bit i: place i's ask built */
LOCAL ID	wm_wait_room = 0;	/* the places free */

LOCAL BOOL seq_reached( UW done, UW seq )
{
	return (BOOL)( (INT)( done - seq ) >= 0 );
}

/*
 * A rectangle drawn into a window's pixels (dp_watch). One that lies
 * inside one kept already, which is most of them -- the letters of a
 * line, the parts of a frame -- changes nothing.
 */
EXPORT void knl_wm_touched( CONST T_DPRECT *r )
{
	PARTS	*p = &wm_drawn_any;
	ID	tid = tk_get_tid();
	INT	i, k, spare = -1;

	if ( wm_touch_mtx <= 0 || r->right <= r->left || r->bottom <= r->top ) {
		return;
	}
	tk_loc_mtx(wm_touch_mtx, TMO_FEVR);
	for ( k = 0; k < WM_DRAWERS; k++ ) {
		if ( wm_drawn[k].tid == tid ) {
			break;
		}
		if ( wm_drawn[k].tid == 0 && spare < 0 ) {
			spare = k;
		}
	}
	if ( k < WM_DRAWERS ) {
		p = &wm_drawn[k].p;
	} else if ( spare >= 0 ) {
		wm_drawn[spare].tid = tid;
		wm_drawn[spare].p.n = 0;
		p = &wm_drawn[spare].p;
	}
	for ( i = p->n - 1; i >= 0; i-- ) {
		if ( rect_covers(&p->r[i], r) ) {
			break;
		}
	}
	if ( i < 0 ) {
		knl_wm_parts_add(p, r);
	}
	tk_unl_mtx(wm_touch_mtx);
}

/*
 * What the task asking has drawn, and what tasks with no place of their
 * own have, given over to be built. Called with the lock held.
 */
LOCAL void drawn_give( void )
{
	ID	tid = tk_get_tid();
	INT	i, k;

	if ( wm_touch_mtx <= 0 ) {
		return;
	}
	tk_loc_mtx(wm_touch_mtx, TMO_FEVR);
	for ( k = 0; k < WM_DRAWERS; k++ ) {
		if ( wm_drawn[k].tid == tid ) {
			for ( i = 0; i < wm_drawn[k].p.n; i++ ) {
				knl_wm_parts_add(&wm_ask_chg, &wm_drawn[k].p.r[i]);
			}
			wm_drawn[k].p.n = 0;
			wm_drawn[k].tid = 0;
		}
	}
	for ( i = 0; i < wm_drawn_any.n; i++ ) {
		knl_wm_parts_add(&wm_ask_chg, &wm_drawn_any.r[i]);
	}
	wm_drawn_any.n = 0;
	tk_unl_mtx(wm_touch_mtx);
}

/*
 * What is to be built now, taken from what was asked: the number of the
 * last ask it answers. The BOs waiting whose jobs are over are shown
 * (told: the windows to tell, *p_ntold of them). Called with the lock
 * held.
 */
LOCAL UW take_asks( PARTS *p, GSTOLD *told, INT *p_ntold )
{
	LOOKNOW		look;
	T_DPRECT	r;
	UD		now;
	UINT		what = wm_ask_what;
	INT		i;

	p->n = 0;
	knl_wm_look_now(&look);
	now = knl_wm_now_ms();
	if ( ( what & ASK_ALL ) != 0
	  || ( wm_ask_seq != wm_built_seq && !wm_pointer_last(NULL, NULL, NULL) ) ) {
		/* all of it (the pointer never laid: everything is laid) */
		r.left = 0;  r.top = 0;
		r.right = knl_wm_vw;
		r.bottom = knl_wm_vh;
		knl_wm_parts_add(p, &r);
		wm_gone.n = 0;
	} else {
		for ( i = 0; i < wm_ask.n; i++ ) {
			knl_wm_parts_add(p, &wm_ask.r[i]);
		}
	}
	if ( ( what & ASK_UPD ) != 0 ) {
		for ( i = 0; i < knl_wm_wcap; i++ ) {
			WMWIN	*w = &WMW(i);

			if ( !w->used || !w->dirty ) {
				continue;
			}
			w->dirty = FALSE;
			if ( !SHOWN(w) ) {
				continue;
			}
			r.left   = w->work.left + w->damage.left;
			r.top    = w->work.top + w->damage.top;
			r.right  = w->work.left + w->damage.right;
			r.bottom = w->work.top + w->damage.bottom;
			knl_wm_spread_add(p, &r, &look, now);
		}
		for ( i = 0; i < wm_gone.n; i++ ) {
			knl_wm_spread_add(p, &wm_gone.r[i], &look, now);
		}
		wm_gone.n = 0;
	}

	/* what the tasks that asked had drawn into the windows */
	for ( i = 0; i < wm_ask_chg.n; i++ ) {
		knl_wm_spread_add(p, &wm_ask_chg.r[i], &look, now);
	}
	*p_ntold = knl_wm_gs_switch(p, &look, now, told);

	wm_ask_chg.n = 0;
	wm_ask.n = 0;
	wm_ask_what = 0;
	return wm_ask_seq;
}

#if USE_UITEST
EXPORT volatile UW	knl_wm_torn = 0;
#endif

/* One build of what was asked, and those who waited for it told */
LOCAL void build_asked( void )
{
	PARTS	p;
	GSTOLD	told[GS_TELL_MAX];
	UW	seq;
	INT	i, ntold = 0;
	UD	t, d, frame;

	/* how far from the one before it began */
	(void)ts_get_mono(&t);
	wm_fr.builds++;
	knl_gpu_interactive();			/* frames come: the GPU, if it keeps a pace, answers quickly */
	if ( wm_cp_began != 0 && t > wm_cp_began && t - wm_cp_began < (UD)WM_APART_MS * 1000000 ) {
		d = ( t - wm_cp_began ) / 1000;
		frame = ts_disp_paced();
		if ( frame == 0 ) frame = WM_FRAME_US;
		wm_fr.apart++;
		wm_fr.apart_us += d;
		if ( d > wm_fr.apart_max ) wm_fr.apart_max = d;
		if ( d * 2 > frame * 3 ) wm_fr.late++;
	}
	wm_cp_began = t;

	(void)__atomic_exchange_n(&wm_ptr_hint, 0, __ATOMIC_ACQ_REL);
	(void)__atomic_exchange_n(&knl_wm_gs_hint, 0, __ATOMIC_ACQ_REL);
	knl_wm_lk();
	seq = take_asks(&p, told, &ntold);
	tk_unl_mtx(knl_wm_mtxid);

#if USE_UITEST
	{
		/* a build that read the windows while a panel was being drawn, counted for pnstat */
		UW	d0 = knl_pn_draws, b0 = knl_pn_drawing;

		(void)knl_wm_compose_parts(&p);
		if ( b0 != 0 || knl_pn_drawing != 0 || knl_pn_draws != d0 ) knl_wm_torn++;
	}
#else
	(void)knl_wm_compose_parts(&p);
#endif

	knl_wm_lk();
	if ( seq_reached(seq, wm_built_seq) ) {
		wm_built_seq = seq;
	}
	{
		UINT	wake = 0;

		for ( i = 0; i < WM_WAITERS; i++ ) {
			WMWAIT	*k = &wm_wait[i];

			if ( k->used && !k->told && seq_reached(wm_built_seq, k->seq) ) {
				k->told = TRUE;
				wake |= 1U << i;
			}
		}
		/* set under the lock, so that a place taken anew never gets the last holder's */
		if ( wake != 0 ) (void)tk_set_flg(wm_wait_flg, wake);
	}
	tk_unl_mtx(knl_wm_mtxid);

	/* the BOs now on the screen, told to their windows: the ones shown before may be drawn again */
	for ( i = 0; i < ntold; i++ ) {
		knl_wmobj_gsurf_shown(told[i].wid, told[i].idx, told[i].serial);
	}
}

LOCAL void cp_task( INT stacd, void *exinf )
{
	UD	t, t2, gap;
	BOOL	more;

	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		(void)tk_slp_tsk(TMO_FEVR);
		for ( ;; ) {
			knl_wm_lk();
			more = (BOOL)( wm_ask_seq != wm_built_seq );
			tk_unl_mtx(knl_wm_mtxid);
			if ( !more && __atomic_load_n(&wm_ptr_hint, __ATOMIC_ACQUIRE) == 0
			  && __atomic_load_n(&knl_wm_gs_hint, __ATOMIC_ACQUIRE) == 0 ) {
				break;
			}

			/*
			 * At most one build a refresh: what comes meanwhile is
			 * built with the next. Where the sends wait for the flip
			 * before (ts_disp_paced), they keep that pace themselves,
			 * in step with the screen, and a build begins as soon as
			 * it is asked for; a pace kept here as well would put a
			 * wait of its own before theirs. Else the builds keep to
			 * places a refresh apart, each from where the last was
			 * due rather than from when it began, slept for to the
			 * microsecond, so that they come sixty times a second and
			 * not fewer.
			 */
			(void)ts_get_mono(&t);
			gap = ( ts_disp_paced() != 0 ) ? 0 : (UD)WM_FRAME_US * 1000;
			if ( gap != 0 && wm_cp_due != 0 && t < wm_cp_due ) {
				(void)tk_dly_tsk_u((RELTIM_U)( ( wm_cp_due - t + 999 ) / 1000 ));
				(void)ts_get_mono(&t2);
				wm_fr.paced_us += ( t2 - t ) / 1000;
				t = t2;
			}
			if ( gap != 0 && wm_cp_due != 0 && t < wm_cp_due + gap ) {
				/* in its place: the next a refresh on, but never within half of one */
				wm_cp_due += gap;
				if ( wm_cp_due < t + gap / 2 ) wm_cp_due = t + gap / 2;
			} else {
				wm_cp_due = t + gap;
			}
			build_asked();
		}
	}
}

EXPORT void knl_wm_cp_wake( void )
{
	if ( wm_cp_tsk > 0 ) {
		(void)tk_wup_tsk(wm_cp_tsk);
	}
}

/* An ask put in: its number, the compositor woken */
EXPORT UW knl_wm_ask( UINT what, CONST PARTS *parts )
{
	UW	seq;
	INT	i;

	knl_wm_lk();
	wm_ask_what |= what;
	for ( i = 0; parts != NULL && i < parts->n; i++ ) {
		knl_wm_parts_add(&wm_ask, &parts->r[i]);
	}
	drawn_give();
	seq = ++wm_ask_seq;
	tk_unl_mtx(knl_wm_mtxid);
	knl_wm_cp_wake();

	return seq;
}

/*
 * Until the ask 'seq' is built. With no compositor -- before it is made,
 * or when it could not be -- and in the compositor itself, the caller
 * builds it, as everyone did before there was one. More callers than
 * places wait for a place to come free (wm_wait_room). A wait cut by
 * the caller's process ending (E_RLWAI) comes out before the build.
 */
EXPORT void knl_wm_wait_built( UW seq )
{
	WMWAIT	*k = NULL;
	INT	i;
	UINT	bit, ptn;
	UD	t0, t1, d;
	ER	er;

	if ( wm_cp_tsk <= 0 || tk_get_tid() == wm_cp_tsk ) {
		build_asked();
		return;
	}
	knl_wm_lk();
	if ( seq_reached(wm_built_seq, seq) ) {
		tk_unl_mtx(knl_wm_mtxid);
		return;
	}
	tk_unl_mtx(knl_wm_mtxid);

	/* a place to wait in; a task stopped while it waits for one holds nothing */
	if ( tk_wai_sem(wm_wait_room, 1, TMO_FEVR) < E_OK ) {
		return;
	}
	knl_wm_lk();
	if ( seq_reached(wm_built_seq, seq) ) {
		tk_unl_mtx(knl_wm_mtxid);
		(void)tk_sig_sem(wm_wait_room, 1);
		return;
	}
	for ( i = 0; i < WM_WAITERS && wm_wait[i].used; i++ ) ;	/* the semaphore says one is free */
	k = &wm_wait[i];
	k->used = TRUE;
	k->told = FALSE;
	k->seq = seq;
	k->tid = tk_get_tid();
	bit = 1U << i;
	(void)tk_clr_flg(wm_wait_flg, ~bit);	/* a tell to the place's last holder, who left before it came */
	tk_unl_mtx(knl_wm_mtxid);

	(void)ts_get_mono(&t0);
	er = tk_wai_flg(wm_wait_flg, bit, TWF_ORW | TWF_BITCLR, &ptn, TMO_FEVR);
	(void)ts_get_mono(&t1);
	knl_wm_lk();
	k->used = FALSE;
	k->tid = 0;
	if ( er >= E_OK ) {
		d = ( t1 - t0 ) / 1000;
		wm_fr.waits++;
		wm_fr.wait_us += d;
		if ( d > wm_fr.wait_max ) wm_fr.wait_max = d;
	}
	tk_unl_mtx(knl_wm_mtxid);
	(void)tk_sig_sem(wm_wait_room, 1);
}

/* The places of the tasks tids, stopped where they stood, taken back; under the lock */
EXPORT void knl_wm_wait_gone( CONST ID *tids, INT ntid )
{
	INT	i, j;

	if ( wm_wait_room <= 0 ) {
		return;				/* no compositor: nobody waits in a place */
	}
	for ( i = 0; i < WM_WAITERS; i++ ) {
		if ( !wm_wait[i].used ) {
			continue;
		}
		for ( j = 0; j < ntid; j++ ) {
			if ( wm_wait[i].tid == tids[j] ) {
				wm_wait[i].used = FALSE;
				wm_wait[i].tid = 0;
				(void)tk_sig_sem(wm_wait_room, 1);
				break;
			}
		}
	}
}

/*
 * The screen, or a part of it, built afresh: 'area' is what is to be
 * built, NULL the whole screen. Building only part of it is what keeps
 * a change to a corner of the screen cheap; the rest is not touched.
 * Returns once it is built.
 */
EXPORT ER wm_composite_at( CONST T_DPRECT *area )
{
	PARTS	p;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( area == NULL ) {
		knl_wm_wait_built(knl_wm_ask(ASK_ALL, NULL));
		return E_OK;
	}
	p.n = 0;
	knl_wm_parts_add(&p, area);
	knl_wm_wait_built(knl_wm_ask(0, &p));

	return E_OK;
}

/*
 * The whole screen built afresh, for what changes all of it: the look,
 * the scheme, the wallpaper, the screen's size. Returns once it is built.
 */
EXPORT ER wm_composite( void )
{
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	knl_wm_wait_built(knl_wm_ask(ASK_ALL, NULL));

	return E_OK;
}

/*
 * The pointer moved: what it covered where it was is put back, and it
 * is laid where it is now, what it covers there kept first. No window
 * is laid again, and the two squares are all that goes to the screen.
 *
 * A screen is a megapixel and the pointer is a few hundred, so the
 * difference between this and building the screen is the difference
 * between a pointer that follows the hand and one that catches up
 * afterwards. It is laid where the input layer says it is when the
 * compositor gets to it, which is where the hand has got to by then, so
 * to_x and to_y only say that it moved. Returns at once; wm_flush waits
 * until it is laid.
 */
EXPORT ER wm_pointer_moved( INT to_x, INT to_y )
{
	(void)to_x;
	(void)to_y;
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	(void)knl_wm_ask(0, NULL);

	return E_OK;
}

/*
 * The input layer saw the pointer move. Called from its task, which is
 * not to wait for anything here: no lock is taken, the compositor is
 * only woken.
 */
EXPORT void knl_wm_pointer_hint( void )
{
	if ( !knl_wm_up || wm_cp_tsk <= 0 ) {
		return;
	}
	__atomic_store_n(&wm_ptr_hint, 1, __ATOMIC_RELEASE);
	knl_wm_cp_wake();
}

/*
 * Whatever has changed since the screen was last built, built again,
 * and only that: the parts of windows that were drawn in, and the places
 * windows left or changed (wm_gone), each with as much round it as a
 * window spread over it shows of the change; and the pointer moved. A
 * menu whose lit row follows the pointer changes a row at a time, and
 * building a megapixel for each row is what makes a menu fall seconds
 * behind the hand. Returns once it is built.
 */
EXPORT ER wm_update( void )
{
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	knl_wm_wait_built(knl_wm_ask(ASK_UPD, NULL));

	return E_OK;
}

/* The same, without waiting for it */
EXPORT ER wm_post( void )
{
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( wm_cp_tsk <= 0 ) {
		return wm_update();
	}
	(void)knl_wm_ask(ASK_UPD, NULL);

	return E_OK;
}

/* Until everything asked for so far is on the screen */
EXPORT ER wm_flush( void )
{
	UW	seq;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	knl_wm_lk();
	seq = wm_ask_seq;
	tk_unl_mtx(knl_wm_mtxid);
	if ( wm_cp_tsk > 0 && tk_get_tid() != wm_cp_tsk ) {
		knl_wm_wait_built(seq);
	} else if ( !seq_reached(wm_built_seq, seq) ) {
		build_asked();
	}
	return E_OK;
}

/*
 * The compositor, made once the windows are: its own task, owning the
 * FP/SIMD registers, and the event flag and the semaphore its callers
 * wait on. Without it every caller builds for itself.
 */
EXPORT void knl_wm_cp_start( void )
{
	T_CTSK	ct;
	T_CFLG	cf;
	T_CSEM	cs;
	T_CMTX	cm;
	INT	i;
	ID	tid;

	knl_memset(&cf, 0, sizeof(cf));
	cf.flgatr = TA_TFIFO | TA_WMUL;
	cf.iflgptn = 0;
	wm_wait_flg = tk_cre_flg(&cf);
	knl_memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO | TA_FIRST;
	cs.isemcnt = WM_WAITERS;
	cs.maxsem = WM_WAITERS;
	wm_wait_room = tk_cre_sem(&cs);
	if ( wm_wait_flg <= 0 || wm_wait_room <= 0 ) {
		/* no compositor: every caller builds for itself */
		wm_wait_flg = 0;
		wm_wait_room = 0;
		return;
	}
	for ( i = 0; i < WM_WAITERS; i++ ) {
		wm_wait[i].used = FALSE;
		wm_wait[i].tid = 0;
	}

	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	wm_touch_mtx = tk_cre_mtx(&cm);
	if ( wm_touch_mtx <= 0 ) {
		wm_touch_mtx = 0;
		return;
	}
	knl_memset(wm_drawn, 0, sizeof(wm_drawn));
	wm_drawn_any.n = 0;
	wm_ask_chg.n = 0;
	dp_watch(knl_wm_touched);

	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0 | TA_FPU;
	ct.task = (FP)cp_task;
	ct.itskpri = WM_CP_PRI;
	ct.stksz = WM_CP_STACK;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 ) {
		return;
	}
	cp_simd_allow(tid, TRUE);
	wm_cp_tsk = tid;
	if ( tk_sta_tsk(tid, 0) < E_OK ) {
		wm_cp_tsk = 0;
		cp_simd_allow(tid, FALSE);
		(void)tk_del_tsk(tid);
	}
}

/* The compositor's task, for a test that needs to know what it does */
EXPORT ID knl_wm_compositor( void )
{
	return wm_cp_tsk;
}
