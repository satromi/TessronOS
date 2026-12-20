/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wminput.c
 *	The input's task, the desktop's queue, and the frames of the
 *	programs' windows (design 10.11.2).
 *
 *	The input is read by a task of the window layer's own, not by the
 *	desktop's loop. The task reads each input from the devices, addresses
 *	it to a window and works what the window layer works for every window
 *	-- the parts, the menus, the panels' lists, the input modes, the
 *	notices to the processes (knl_wm_take_input, knl_wmobj_event) -- and
 *	then gives it to whoever reads that window's input. A process reads
 *	its windows' input from its channel, as before. Whatever is the
 *	system's -- a window the system made (wm_obj_maker 0: the desktop's
 *	own, its panels and menus, the dialog of a program ended), the ground,
 *	no window with the keys -- goes into the desktop's queue, which
 *	wm_read_event reads. A stopped desktop then only stops its own
 *	windows: the programs' windows go on taking keys, presses and moves,
 *	their parts and menus work, and their frames are worked here.
 *
 *	Which queue a pointer's input goes to is decided when a button goes
 *	down with none held: the window under it decides, and every move,
 *	press and let go until the last button is up goes the same way (an
 *	implicit grab), so that a drag begun on the desktop's window and let
 *	go over a program's ends where it began. The desktop takes the input
 *	of every window besides its own while it needs it (wm_input_grab):
 *	while it carries a program's links, while 画面印刷 waits for its key
 *	or its rectangle, and in its own loops that wait for a menu or a panel
 *	to be answered, as a press anywhere else puts those away. Taken so, a
 *	program's window is still told as before; only its frame is left to
 *	the desktop.
 *
 *	The task runs above the processes (WM_IN_PRI) in the time-shared
 *	layer: it runs briefly and waits, and a program that computes
 *	without end does not hold back the input of the others.
 *
 *	The queue is a ring under a mutex, read by any task (the desktop's,
 *	the tests'). A move after a move to the same window replaces it, as
 *	what is wanted of a move is where the pointer is now; when the ring is
 *	full the input is dropped and counted (a desktop stopped that long has
 *	lost its hold on what the person does anyway).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/hid.h>
#include <ts/look.h>
#include <ts/time.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/lockup.h>
#include "wmobj.h"
#include "wminput.h"

#define WM_IN_PRI	19		/* above the processes and the desktop (20) */
#define WM_IN_STACK	( 64 * 1024 )	/* the parts are drawn on it, the letters of a face with them */
#define IQ_SIZE		1024		/* inputs the desktop's queue holds */
/*
 * The longest the task waits for the devices: the message line's clock
 * and the notes it puts back after a while (knl_msg_tick) are moved on
 * when it comes round, as the desktop's loop moved them every 100 ms
 */
#define WM_IN_TICK_MS	100

#define IQ_FLG_EV	0x01		/* something for the reader: an input, or a wake */

LOCAL volatile INT	in_state = 0;	/* 0 not started, 1 starting, 2 running, -1 could not */
LOCAL ID		in_tsk = 0;
LOCAL ID		iq_mtx = 0;
LOCAL ID		iq_flg = 0;
LOCAL ID		fr_mtx = 0;

LOCAL T_WMEV		iq_ring[IQ_SIZE];
LOCAL INT		iq_head = 0, iq_n = 0;
LOCAL BOOL		iq_woken = FALSE;
LOCAL volatile UINT	iq_grab = 0;	/* WM_GRAB_*: what of the others' the desktop takes */
LOCAL UW		iq_queued = 0, iq_dropped = 0;

/* The buttons held, and where their input goes while they are (the implicit grab) */
LOCAL UINT		in_held = 0;
LOCAL BOOL		in_held_desk = FALSE;
LOCAL volatile BOOL	in_busy = FALSE;	/* taking an input, not waiting for one */

/* The first button's last let go: where, with which keys, and whether since its last press */
LOCAL BOOL		up_seen = FALSE;
LOCAL INT		up_x = 0, up_y = 0;
LOCAL UINT		up_mods = 0;

#define IQLOCK()	tk_loc_mtx(iq_mtx, TMO_FEVR)
#define IQUNLOCK()	tk_unl_mtx(iq_mtx)

LOCAL void in_task( INT stacd, void *exinf );

/* Started on the first read of the desktop's queue: before that nobody reads the input */
LOCAL BOOL in_start( void )
{
	T_CMTX	cm;
	T_CFLG	cf;
	T_CTSK	ct;
	INT	was = 0;

	if ( in_state == 2 ) {
		return TRUE;
	}
	if ( !knl_wm_ready() ) {
		return FALSE;
	}
	if ( !__atomic_compare_exchange_n(&in_state, &was, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		while ( in_state == 1 ) {
			tk_dly_tsk(1);		/* another task is starting it */
		}
		return (BOOL)( in_state == 2 );
	}
	knl_memset(&cm, 0, sizeof(cm));
	cm.mtxatr = TA_INHERIT;
	iq_mtx = tk_cre_mtx(&cm);
	fr_mtx = tk_cre_mtx(&cm);
	knl_memset(&cf, 0, sizeof(cf));
	cf.flgatr = TA_TFIFO | TA_WMUL;
	iq_flg = tk_cre_flg(&cf);
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)in_task;
	ct.itskpri = WM_IN_PRI;
	ct.stksz = WM_IN_STACK;
	in_tsk = ( iq_mtx > 0 && fr_mtx > 0 && iq_flg > 0 ) ? tk_cre_tsk(&ct) : E_LIMIT;
	if ( in_tsk <= 0 || tk_sta_tsk(in_tsk, 0) < E_OK ) {
		tm_printf((UB *)"wm: no task for the input (%d)\n", (INT)in_tsk);
		in_tsk = 0;
		__atomic_store_n(&in_state, -1, __ATOMIC_RELEASE);
		return FALSE;
	}
	__atomic_store_n(&in_state, 2, __ATOMIC_RELEASE);
	return TRUE;
}

EXPORT ID knl_wm_input_task( void )
{
	return in_tsk;
}

/*
 * The input's task kept from reading the devices, for the tests that read
 * them themselves (ts_hid_read): the input layer has one reader. Returns
 * once the task is seen holding off, out of its read, or after half a
 * second. Counted: as many FALSE as TRUE let it read again.
 */
LOCAL volatile INT	in_hold = 0;
LOCAL volatile BOOL	in_held_off = FALSE;

EXPORT void knl_wm_input_hold( BOOL on )
{
	INT	i;

	if ( !on ) {
		if ( __atomic_load_n(&in_hold, __ATOMIC_ACQUIRE) > 0 ) {
			__atomic_fetch_sub(&in_hold, 1, __ATOMIC_ACQ_REL);
		}
		return;
	}
	__atomic_fetch_add(&in_hold, 1, __ATOMIC_ACQ_REL);
	for ( i = 0; i < 50 && in_state == 2 && !__atomic_load_n(&in_held_off, __ATOMIC_ACQUIRE); i++ ) {
		tk_dly_tsk(10);
	}
}

/* ---------------------------------------------------------------- the desktop's queue */

/* Into the ring, under its lock: a move after a move to the same window replaces it */
LOCAL void iq_put( CONST T_WMEV *ev )
{
	if ( ev->type == HID_EV_MOVE && iq_n > 0 ) {
		T_WMEV	*last = &iq_ring[( iq_head + iq_n - 1 ) % IQ_SIZE];

		if ( last->type == HID_EV_MOVE && last->wid == ev->wid ) {
			*last = *ev;
			return;
		}
	}
	if ( iq_n >= IQ_SIZE ) {
		iq_dropped++;
		return;
	}
	iq_ring[( iq_head + iq_n ) % IQ_SIZE] = *ev;
	iq_n++;
	iq_queued++;
}

LOCAL void iq_give( CONST T_WMEV *ev )
{
	IQLOCK();
	iq_put(ev);
	IQUNLOCK();
	tk_set_flg(iq_flg, IQ_FLG_EV);
}

/*
 * The next input of the system's windows. While it waits, the watch on
 * the desktop's loop counts it as come round (knl_wdog_idle): waiting
 * for a person is not being stuck. E_TMOUT when nothing came in tmout,
 * or at once when the reader was woken (wm_input_wake) with nothing in
 * the queue.
 */
EXPORT ER wm_read_event( T_WMEV *ev, TMO tmout )
{
	UD	end = 0, now = 0;
	UINT	ptn;
	TMO	left;
	BOOL	woken;

	if ( ev == NULL ) {
		return E_PAR;
	}
	if ( !in_start() ) {
		return E_NOEXS;
	}
	if ( tmout > 0 ) {
		(void)ts_get_mono(&now);
		end = now + (UD)tmout * 1000000ULL;
	}
	for ( ;; ) {
		IQLOCK();
		if ( iq_n > 0 ) {
			*ev = iq_ring[iq_head];
			iq_head = ( iq_head + 1 ) % IQ_SIZE;
			iq_n--;
			IQUNLOCK();
			return E_OK;
		}
		woken = iq_woken;
		iq_woken = FALSE;
		IQUNLOCK();
		if ( woken || tmout == TMO_POL ) {
			return E_TMOUT;
		}
		left = TMO_FEVR;
		if ( tmout > 0 ) {
			(void)ts_get_mono(&now);
			if ( now >= end ) {
				return E_TMOUT;
			}
			left = (TMO)( ( end - now + 999999ULL ) / 1000000ULL );
		}
		knl_wdog_idle(TRUE);
		(void)tk_wai_flg(iq_flg, IQ_FLG_EV, TWF_ORW | TWF_CLR, &ptn, left);
		knl_wdog_idle(FALSE);
	}
}

EXPORT void wm_input_wake( void )
{
	if ( !in_start() ) {
		return;
	}
	IQLOCK();
	iq_woken = TRUE;
	IQUNLOCK();
	tk_set_flg(iq_flg, IQ_FLG_EV);
}

EXPORT UINT wm_input_grab( UINT what )
{
	UINT	was;

	if ( in_state != 2 ) {
		return __atomic_exchange_n(&iq_grab, what, __ATOMIC_SEQ_CST);
	}
	IQLOCK();
	was = iq_grab;
	iq_grab = what;
	IQUNLOCK();
	return was;
}

EXPORT BOOL wm_input_up_seen( INT *p_x, INT *p_y, UINT *p_mods )
{
	BOOL	seen;

	if ( !in_start() ) {
		return FALSE;
	}
	IQLOCK();
	seen = up_seen;
	if ( p_x != NULL ) *p_x = up_x;
	if ( p_y != NULL ) *p_y = up_y;
	if ( p_mods != NULL ) *p_mods = up_mods;
	IQUNLOCK();
	return seen;
}

EXPORT BOOL wm_input_idle( void )
{
	return (BOOL)( in_state == 2 && !in_busy );
}

EXPORT void wm_input_stat( UW *p_queued, UW *p_dropped )
{
	*p_queued = iq_queued;
	*p_dropped = iq_dropped;
}

/* ---------------------------------------------------------------- the frames */

/*
 * A window's frame worked by the window layer, for a window that is not
 * the desktop's own: its band carries it, the corner at its foot sizes it,
 * its scroll bars are wound and where they are asked to go is told to its
 * program (OB_E_SCROLL), and a press on it brings it to the front with
 * the keys. A double press on the corner asks the desktop for 全画面表示
 * (WM_EV_FULL in its queue), as the desktop keeps where the window was.
 * One drag at a time, of the window the first button went down on; the
 * task that began it (the input's, or the desktop's for a window of the
 * system's it reads) is the one that is given its moves.
 */
LOCAL INT	fr_move_wid = 0;	/* the window carried or sized */
LOCAL BOOL	fr_sizing = FALSE;
LOCAL INT	fr_dx = 0, fr_dy = 0;	/* where it was taken hold of */
LOCAL BOOL	fr_outline = FALSE;	/* LK_LIVE 0: only its outline follows */
LOCAL T_DPRECT	fr_outline_to;
LOCAL INT	fr_hold_wid = 0;	/* a bar's knob held */
LOCAL UINT	fr_hold_bar = 0;
LOCAL INT	fr_hold_at = 0;		/* the start last told */
LOCAL BOOL	fr_on_grip = FALSE;	/* the pointer took the shape of the hand holding here */
LOCAL ID	fr_owner = 0;		/* the task that began the drag: only its moves and let go work it */

LOCAL INT	gr_wid = 0;		/* the corner pressed last, for a double press */
LOCAL INT	gr_x, gr_y;
LOCAL UD	gr_when;

#define FRLOCK()	tk_loc_mtx(fr_mtx, TMO_FEVR)
#define FRUNLOCK()	tk_unl_mtx(fr_mtx)

LOCAL BOOL fr_grip_at( CONST T_WMWIN *w, INT sx, INT sy, UD when )
{
	INT	slop = wm_hit_slop(when);
	INT	cx = wm_hit_in(WM_GRIP_CORNER, slop, w->outer.right - w->outer.left);
	INT	cy = wm_hit_in(WM_GRIP_CORNER, slop, w->outer.bottom - w->outer.top);

	return (BOOL)( sx > w->outer.right - cx && sy > w->outer.bottom - cy );
}

/* The same window's corner pressed again within the double press time, no farther off than LK_DBL_W */
LOCAL BOOL fr_grip_twice( INT wid, INT sx, INT sy, UD when )
{
	UD	gap = (UD)wm_num(WM_LOOK_DBLTIME, 400) * 1000000U;
	INT	near = wm_num(LK_DBL_W, 10);
	BOOL	twice;

	twice = (BOOL)( gr_wid == wid && when >= gr_when && when - gr_when <= gap
		     && sx - gr_x <= near && gr_x - sx <= near
		     && sy - gr_y <= near && gr_y - sy <= near );
	if ( twice ) {
		gr_wid = 0;		/* a third press starts again */
	} else {
		gr_wid = wid;
		gr_x = sx;
		gr_y = sy;
		gr_when = when;
	}
	return twice;
}

/* The pointer over the corner that sizes a window, as a press there would find it */
LOCAL BOOL fr_grip_under( INT px, INT py, UD when )
{
	T_WMWIN	w;
	UINT	which = 0;
	INT	wid = wm_at(px, py);

	if ( wid <= 0 || wm_ref(wid, &w) < E_OK
	  || ( w.attr & ( WM_ATTR_RESIZE | WM_ATTR_POPUP ) ) != WM_ATTR_RESIZE ) {
		return FALSE;
	}
	if ( px >= w.work.left && px < w.work.right && py >= w.work.top && py < w.work.bottom ) {
		return FALSE;
	}
	if ( wm_bar_at(wid, px, py, &which) != WM_BARHIT_NONE ) {
		return FALSE;
	}
	return fr_grip_at(&w, px, py, when);
}

/*
 * Only the ordinary pointer is changed, to the hand holding and back:
 * a shape something else has set stays. fresh: the caller has just put
 * the ordinary pointer back itself.
 */
LOCAL void fr_hover( INT px, INT py, UD when, BOOL fresh )
{
	BOOL	on = fr_grip_under(px, py, when);

	if ( fresh ) {
		fr_on_grip = FALSE;
	}
	if ( on && !fr_on_grip ) {
		if ( wm_pointer_kind() != WM_PT_SELECT ) {
			return;
		}
		(void)wm_set_pointer(WM_PT_GRIP);
		fr_on_grip = TRUE;
	} else if ( !on && fr_on_grip ) {
		if ( wm_pointer_kind() == WM_PT_GRIP ) {
			(void)wm_set_pointer(WM_PT_SELECT);
		}
		fr_on_grip = FALSE;
	} else {
		return;
	}
	(void)wm_pointer_moved(px, py);		/* laid again in its new shape */
}

EXPORT void wm_frame_hover( INT x, INT y, UD when, BOOL fresh )
{
	if ( !in_start() ) {
		return;
	}
	FRLOCK();
	fr_hover(x, y, when, fresh);
	FRUNLOCK();
}

/* The window carried to o: moved there, or only its outline with LK_LIVE 0 */
LOCAL void fr_carry( INT wid, CONST T_DPRECT *o )
{
	T_WMWIN		w;
	T_DPRECT	r = *o;
	INT		wide, high;

	if ( wm_num(LK_LIVE, 1) != 0 ) {
		(void)wm_move(wid, o);
		return;
	}
	if ( wm_ref(wid, &w) >= E_OK && wm_least(w.attr, &wide, &high) >= E_OK ) {
		if ( r.right - r.left < wide ) r.right = r.left + wide;
		if ( r.bottom - r.top < high ) r.bottom = r.top + high;
	}
	fr_outline = TRUE;
	fr_outline_to = r;
	(void)wm_set_drag(&r, 1);
}

LOCAL BOOL fr_press( CONST T_WMEV *ev )
{
	T_WMWIN	w;
	T_WMBAR	b;
	T_WMEV	full;
	INT	sx, sy, got = 0, hit;
	UINT	bar = 0, which = 0;

	if ( ev->wid <= 0 || wm_ref(ev->wid, &w) < E_OK
	  || ( w.attr & WM_ATTR_POPUP ) != 0 || ( ( w.attr & WM_ATTR_OWN ) == 0 && w.parent <= 0 ) ) {
		return FALSE;			/* a menu, a panel: not a window of its own */
	}
	wm_raise(ev->wid);
	wm_focus(ev->wid);
	sx = w.work.left + ev->x;
	sy = w.work.top + ev->y;
	hit = ( ev->code == 0 ) ? wm_bar_at(ev->wid, sx, sy, &which) : WM_BARHIT_NONE;
	if ( hit != WM_BARHIT_NONE && wm_bar(ev->wid, which, &b) >= E_OK ) {
		INT	page = b.chi - b.clo, last = b.hi - page, to = b.clo;

		if ( last < b.lo ) last = b.lo;
		switch ( hit ) {
		case WM_BARHIT_BEFORE:
		case WM_BARHIT_AFTER:
			to += ( hit == WM_BARHIT_BEFORE ) ? -page : page;
			if ( to > last ) to = last;
			if ( to < b.lo ) to = b.lo;
			wm_obj_scroll(ev->wid, which, to, OB_SCR_PAGE);
			break;
		default:
			/* the knob: it is held until the button is let go */
			fr_hold_wid = ev->wid;
			fr_hold_bar = which;
			fr_hold_at = b.clo;
			wm_set_pointer(( which == WM_BAR_B ) ? WM_PT_HGRIP : WM_PT_VGRIP);
			break;
		}
		wm_update();
		return TRUE;
	}
	if ( ev->code == 0 && ( ev->x < 0 || ev->y < 0
			       || sx >= w.work.right || sy >= w.work.bottom )
	  && !( wm_part_at(sx, sy, &got, &bar) == WM_PART_PICT && got == ev->wid ) ) {
		/* a double press on the corner that sizes it: 全画面表示, or back, by the desktop */
		if ( ( w.attr & WM_ATTR_RESIZE ) != 0 && fr_grip_at(&w, sx, sy, ev->when)
		  && fr_grip_twice(ev->wid, sx, sy, ev->when) ) {
			knl_memset(&full, 0, sizeof(full));
			full.type = WM_EV_FULL;
			full.wid = ev->wid;
			full.x = sx;
			full.y = sy;
			full.when = ev->when;
			iq_give(&full);
			wm_update();
			return TRUE;
		}
		fr_move_wid = ev->wid;
		fr_sizing = (BOOL)( ( w.attr & WM_ATTR_RESIZE ) != 0 && fr_grip_at(&w, sx, sy, ev->when) );
		fr_dx = sx - ( fr_sizing ? w.outer.right : w.outer.left );
		fr_dy = sy - ( fr_sizing ? w.outer.bottom : w.outer.top );
		wm_set_pointer(fr_sizing ? WM_PT_PICK : WM_PT_MOVE);
	}
	wm_update();
	return TRUE;
}

LOCAL BOOL fr_move( void )
{
	T_WMWIN	w;
	T_WMBAR	b;
	INT	px = 0, py = 0;
	UINT	btn = 0;

	if ( fr_move_wid == 0 && fr_hold_wid == 0 ) {
		return FALSE;
	}
	if ( ts_hid_pointer(&px, &py, &btn) < E_OK ) {
		return TRUE;
	}
	if ( fr_move_wid != 0 ) {
		if ( wm_ref(fr_move_wid, &w) >= E_OK ) {
			T_DPRECT	o = w.outer;

			if ( fr_sizing ) {
				o.right  = px - fr_dx;
				o.bottom = py - fr_dy;
			} else {
				INT	dw = o.right - o.left;
				INT	dh = o.bottom - o.top;

				o.left = px - fr_dx;
				o.top  = py - fr_dy;
				o.right = o.left + dw;
				o.bottom = o.top + dh;
			}
			fr_carry(fr_move_wid, &o);
			wm_update();
		}
	} else {
		/* the program is told where the knob went */
		wm_bar_drag(fr_hold_wid, fr_hold_bar, px, py);
		if ( wm_num(LK_SCR_LIVE, 1) != 0
		  && wm_bar(fr_hold_wid, fr_hold_bar, &b) >= E_OK && b.clo != fr_hold_at ) {
			fr_hold_at = b.clo;
			wm_obj_scroll(fr_hold_wid, fr_hold_bar, b.clo, OB_SCR_KNOB);
		}
		wm_update();
	}
	return TRUE;
}

LOCAL BOOL fr_release( CONST T_WMEV *ev )
{
	T_WMBAR	b;
	INT	px = 0, py = 0;
	UINT	btn = 0;

	if ( fr_move_wid == 0 && fr_hold_wid == 0 ) {
		return FALSE;
	}
	if ( fr_hold_wid != 0 && wm_bar(fr_hold_wid, fr_hold_bar, &b) >= E_OK ) {
		wm_obj_scroll(fr_hold_wid, fr_hold_bar, b.clo, OB_SCR_DONE);	/* where it rests */
	}
	if ( fr_move_wid != 0 && fr_outline ) {
		fr_outline = FALSE;
		(void)wm_set_drag(NULL, 0);
		(void)wm_move(fr_move_wid, &fr_outline_to);
	}
	fr_move_wid = 0;
	fr_hold_wid = 0;
	wm_set_pointer(WM_PT_SELECT);
	if ( ts_hid_pointer(&px, &py, &btn) >= E_OK ) {
		fr_hover(px, py, ev->when, TRUE);	/* still over the corner */
	}
	wm_update();
	return TRUE;
}

EXPORT BOOL wm_frame_event( CONST T_WMEV *ev )
{
	BOOL	did = FALSE;

	if ( ev == NULL || !in_start() ) {
		return FALSE;
	}
	FRLOCK();
	switch ( ev->type ) {
	case HID_EV_BTN_DOWN:
		if ( ev->code == 0 && ( fr_move_wid != 0 || fr_hold_wid != 0 ) ) {
			/* the first button down again: the let go of the drag before was lost, or its task went */
			(void)fr_release(ev);
			fr_owner = 0;
		}
		if ( fr_move_wid == 0 && fr_hold_wid == 0 ) {
			did = fr_press(ev);
			if ( fr_move_wid != 0 || fr_hold_wid != 0 ) {
				fr_owner = tk_get_tid();
			}
		}
		break;
	case HID_EV_MOVE:
		/* a move another task read late (one queued before the drag began) is not the drag's */
		if ( fr_owner == tk_get_tid() ) {
			did = fr_move();
		}
		break;
	case HID_EV_BTN_UP:
		if ( ev->code == 0 && fr_owner == tk_get_tid() ) {
			did = fr_release(ev);
			fr_owner = 0;
		}
		break;
	default:
		break;
	}
	FRUNLOCK();
	return did;
}

LOCAL BOOL fr_busy( void )
{
	BOOL	b;

	FRLOCK();
	b = (BOOL)( fr_move_wid != 0 || fr_hold_wid != 0 );
	FRUNLOCK();
	return b;
}

/*
 * Ctrl+Tab and Ctrl+Shift+Tab (design 11.34.2): the keys moved to the next
 * or the window before in the group in front -- a window and the windows
 * subordinate to it (wm_front_group), such as the panel a program keeps
 * beside its sheet (ui_strip) -- and a panel there given its first or
 * last part. Tab itself is the program's (the next cell, a tab in a
 * text); Ctrl+Tab leaves a window whose content takes Tab, as a toolkit
 * moves out of a widget that does. Taken here only when the group has
 * another window to go to; its let go is taken too. Only the input's task.
 */
#define PANE_KEY_TAB	0x2B
#define PANE_MOD_CTRL	( HID_MOD_LCTRL | HID_MOD_RCTRL )
#define PANE_MOD_SHIFT	( HID_MOD_LSHIFT | HID_MOD_RSHIFT )
#define PANE_MAX	16

LOCAL BOOL	pane_held = FALSE;	/* the press was taken: its let go is too */

EXPORT BOOL knl_wm_pane_key( CONST T_WMEV *ev )
{
	INT	g[PANE_MAX], n, i, at = -1, k, d;
	T_WMWIN	w;

	if ( ev->code != PANE_KEY_TAB ) {
		return FALSE;
	}
	if ( ev->type == HID_EV_KEY_UP ) {
		if ( pane_held ) {
			pane_held = FALSE;
			return TRUE;
		}
		return FALSE;
	}
	if ( ev->type != HID_EV_KEY_DOWN || ( ev->mods & PANE_MOD_CTRL ) == 0 ) {
		return FALSE;
	}
	n = wm_front_group(g, PANE_MAX);
	if ( n > PANE_MAX ) n = PANE_MAX;
	for ( i = 0; i < n; i++ ) {
		if ( g[i] == ev->wid ) at = i;
	}
	if ( n < 2 || at < 0 ) {
		return FALSE;			/* nowhere else to go: the program's Ctrl+Tab */
	}
	d = ( ev->mods & PANE_MOD_SHIFT ) ? -1 : 1;
	for ( k = 1; k < n; k++ ) {
		i = ( at + d * k + n * 2 ) % n;
		if ( wm_ref(g[i], &w) < E_OK || !w.visible || ( w.attr & WM_ATTR_NOFOCUS ) != 0 ) {
			continue;
		}
		if ( wm_focus(g[i]) < E_OK ) {
			continue;
		}
		(void)knl_pn_tab_enter(g[i], d);
		wm_update();
		pane_held = TRUE;
		return TRUE;
	}
	return FALSE;
}

/* ---------------------------------------------------------------- the task */

/* A window of its own (not a menu, a panel or a list) brought forward with the keys */
LOCAL void own_front( INT wid )
{
	T_WMWIN	w;

	if ( wid <= 0 || wm_ref(wid, &w) < E_OK
	  || ( w.attr & WM_ATTR_POPUP ) != 0 || ( ( w.attr & WM_ATTR_OWN ) == 0 && w.parent <= 0 ) ) {
		return;
	}
	wm_raise(wid);
	wm_focus(wid);
}

/* A window whose input is the system's to read: none (the ground, no window with the keys), or one the system made */
LOCAL BOOL desk_window( INT wid )
{
	return (BOOL)( wid <= 0 || wm_obj_maker(wid) <= 0 );
}

/*
 * When the person last did something -- a key, a button, the pointer, a
 * wheel -- on the monotonic clock (ns), whichever window it went to: the
 * desktop's 自動ロック counts from it (design 8.7.8)
 */
LOCAL UD	in_last_ns = 0;

EXPORT UD wm_input_last( void )
{
	return __atomic_load_n(&in_last_ns, __ATOMIC_ACQUIRE);
}

/*
 * What asks that its session be not locked for want of input while it
 * plays a video (wm_idle_hold): the processes, and the tasks of the
 * kernel, each with the session it was in, in a table that grows. A
 * hold whose process or task has gone counts no more, and its entry is
 * taken again.
 */
typedef struct {
	ID	pid;		/* the process, 0 a task of the kernel */
	ID	tid;		/* for a task of the kernel, the task; 0 a free entry with pid 0 */
	ID	sid;
	TS_UUID	puid;		/* the process's own UUID, so that a number used again is not taken for it */
} IDLEHOLD;

LOCAL IDLEHOLD	*ih_tab = NULL;
LOCAL INT	ih_cap = 0;
LOCAL ID	ih_mtx = 0;

LOCAL BOOL ih_live( CONST IDLEHOLD *h )
{
	T_PRCINFO	pi;
	T_RTSK		r;
	TS_UUID		u;

	if ( h->pid > 0 ) {
		return (BOOL)( knl_prc_uuid(h->pid, &u, NULL) >= E_OK && ts_uuid_cmp(&u, &h->puid) == 0
			       && knl_prc_info(h->pid, &pi) >= E_OK && !pi.done );
	}
	return (BOOL)( h->tid > 0 && tk_ref_tsk(h->tid, &r) >= E_OK && r.tskstat != TTS_DMT );
}

LOCAL BOOL ih_used( CONST IDLEHOLD *h )
{
	return (BOOL)( h->pid > 0 || h->tid > 0 );
}

LOCAL void ih_lock( void )
{
	if ( ih_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_TFIFO;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( atomic_cmpxchg((UW *)&ih_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);	/* another task made it first */
	}
	(void)tk_loc_mtx(ih_mtx, TMO_FEVR);
}

EXPORT ER wm_idle_hold( BOOL on )
{
	ID		pid = ( ts_get_pid() > 0 ) ? ts_get_pid() : 0;
	ID		tid = ( pid > 0 ) ? 0 : tk_get_tid();
	IDLEHOLD	*h = NULL, *nt;
	INT		i, cap;
	ER		er = E_OK;

	ih_lock();
	for ( i = 0; i < ih_cap; i++ ) {
		IDLEHOLD	*e = &ih_tab[i];

		if ( ih_used(e) && !ih_live(e) ) {
			knl_memset(e, 0, sizeof(*e));		/* its holder went without letting go */
		}
		if ( ih_used(e) && e->pid == pid && e->tid == tid ) {
			h = e;
		}
	}
	if ( !on ) {
		if ( h != NULL ) knl_memset(h, 0, sizeof(*h));
	} else if ( h == NULL ) {
		for ( i = 0; i < ih_cap && h == NULL; i++ ) {
			if ( !ih_used(&ih_tab[i]) ) h = &ih_tab[i];
		}
		if ( h == NULL ) {
			cap = ( ih_cap > 0 ) ? ih_cap * 2 : 4;
			nt = (IDLEHOLD *)Kmalloc(sizeof(IDLEHOLD) * (SZ)cap);
			if ( nt != NULL ) {
				knl_memset(nt, 0, sizeof(IDLEHOLD) * (SZ)cap);
				if ( ih_tab != NULL ) {
					knl_memcpy(nt, ih_tab, (INT)( sizeof(IDLEHOLD) * (SZ)ih_cap ));
					Kfree(ih_tab);
				}
				h = &nt[ih_cap];
				ih_tab = nt;
				ih_cap = cap;
			}
		}
		if ( h == NULL ) {
			er = E_NOMEM;
		} else {
			h->pid = pid;
			h->tid = tid;
			h->sid = knl_ses_of(pid);
			if ( pid > 0 && knl_prc_uuid(pid, &h->puid, NULL) < E_OK ) {
				knl_memset(h, 0, sizeof(*h));
				er = E_NOEXS;
			}
		}
	}
	(void)tk_unl_mtx(ih_mtx);
	return er;
}

EXPORT BOOL wm_idle_held( ID sid )
{
	BOOL	held = FALSE;
	INT	i;

	if ( ih_cap == 0 ) {
		return FALSE;
	}
	ih_lock();
	for ( i = 0; i < ih_cap && !held; i++ ) {
		held = (BOOL)( ih_used(&ih_tab[i]) && ih_tab[i].sid == sid && ih_live(&ih_tab[i]) );
	}
	(void)tk_unl_mtx(ih_mtx);
	return held;
}

LOCAL void in_route( CONST T_WMEV *ev )
{
	BOOL	key = (BOOL)( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_KEY_UP );
	BOOL	btn = (BOOL)( ev->type == HID_EV_BTN_DOWN || ev->type == HID_EV_BTN_UP );
	BOOL	desk_win = desk_window(ev->wid), desk, own, hover, first, frames;
	UINT	bit = ( btn && ev->code < 32 ) ? ( 1U << ev->code ) : 0, grab;
	INT	px = 0, py = 0;
	UINT	b = 0;
	UD	now = 0;

	(void)ts_get_mono(&now);
	__atomic_store_n(&in_last_ns, now, __ATOMIC_RELEASE);
	IQLOCK();
	grab = iq_grab;
	first = (BOOL)( ev->type == HID_EV_BTN_DOWN && ( in_held == 0 || ( in_held & bit ) != 0 ) );
	if ( key ) {
		own = desk_win;
		desk = (BOOL)( ( grab & WM_GRAB_KEYS ) != 0 || own );
	} else {
		if ( ev->type == HID_EV_BTN_DOWN && ( in_held == 0 || ( in_held & bit ) != 0 ) ) {
			/* the first button down, or one down again whose let go was lost: the window decides */
			in_held = 0;
			in_held_desk = desk_win;
		}
		own = ( in_held != 0 || ev->type == HID_EV_BTN_DOWN ) ? in_held_desk : desk_win;
		desk = (BOOL)( ( grab & ( WM_GRAB_POINTER | WM_GRAB_SEE ) ) != 0 || own );
		if ( ev->type == HID_EV_BTN_DOWN ) {
			in_held |= bit;
		} else if ( ev->type == HID_EV_BTN_UP ) {
			in_held &= ~bit;
		}
		if ( btn && ev->code == 0 ) {
			up_seen = (BOOL)( ev->type == HID_EV_BTN_UP && ts_hid_pointer(&up_x, &up_y, &b) >= E_OK );
			up_mods = ev->mods;
		}
	}
	if ( desk ) {
		iq_put(ev);
	}
	hover = (BOOL)( ev->type == HID_EV_MOVE && in_held == 0 && ( grab & WM_GRAB_POINTER ) == 0 );
	IQUNLOCK();
	/*
	 * The programs' frames are worked here unless the desktop holds the
	 * pointer for itself (a carry, 画面印刷's rectangle, the dropper),
	 * or asks something over a program's window, when the programs are
	 * told nothing (wm_obj_quiet). Seen by it (WM_GRAB_SEE: a menu or a
	 * panel of its own up), they are worked as well.
	 */
	frames = (BOOL)( !key && ( grab & WM_GRAB_POINTER ) == 0 && !knl_wmobj_quiet() );
	if ( desk ) {
		tk_set_flg(iq_flg, IQ_FLG_EV);
	}
	if ( own ) {
		/*
		 * A window of the system's pressed comes forward with the keys
		 * here, as it is pressed, as a program's does in its frame:
		 * the keys typed straight after go to it, not to the window
		 * that had them while the desktop had not yet read the press.
		 */
		if ( first && ( grab & WM_GRAB_POINTER ) == 0 ) {
			own_front(ev->wid);
		}
	} else {
		/* a program's: what the desktop did for it when it read it is done here */
		if ( ev->type == HID_EV_BTN_DOWN || ev->type == HID_EV_KEY_DOWN ) {
			(void)wm_msg_put(NULL);		/* a message stays until the next thing done */
		}
		if ( frames ) {
			(void)wm_frame_event(ev);
		}
	}
	/* nothing held: the pointer over the corner that sizes a window, whichever window that is */
	if ( hover && !fr_busy() && ts_hid_pointer(&px, &py, &b) >= E_OK ) {
		wm_frame_hover(px, py, ev->when, FALSE);
	}
}

/*
 * The task is watched as the desktop's loop is (knl_wdog_loop): it comes
 * round at least every WM_IN_TICK_MS, and its wait for the devices is
 * not being stuck. One that stays away -- a lock not let go, a part's
 * drawing that does not end -- is told with where it waits.
 */
LOCAL INT	in_slot = -1;

EXPORT void knl_wm_input_waiting( BOOL on )
{
	if ( in_slot >= 0 && tk_get_tid() == in_tsk ) {
		knl_wdog_loop_wait(in_slot, on);
	}
}

LOCAL void in_task( INT stacd, void *exinf )
{
	T_WMEV	ev;
	ER	er;

	(void)stacd;
	(void)exinf;
	in_slot = knl_wdog_loop(tk_get_tid(), "the window layer's input task");
	for ( ;; ) {
		knl_wdog_loop_beat(in_slot);
		__atomic_store_n(&in_busy, FALSE, __ATOMIC_RELEASE);
		if ( __atomic_load_n(&in_hold, __ATOMIC_ACQUIRE) > 0 ) {
			__atomic_store_n(&in_held_off, TRUE, __ATOMIC_RELEASE);
			tk_dly_tsk(10);
			continue;
		}
		__atomic_store_n(&in_held_off, FALSE, __ATOMIC_RELEASE);
		er = knl_wm_take_input(&ev, WM_IN_TICK_MS);
		__atomic_store_n(&in_busy, TRUE, __ATOMIC_RELEASE);
		knl_wmfunc_tick();	/* calls of 〈機能〉 not taken in OB_FN_WAIT_MS taken away */
		if ( er == E_NOEXS ) {
			tk_dly_tsk(50);
			continue;
		}
		if ( er < E_OK ) {
			continue;		/* nothing came: a menu's row, a caret or the message line was due */
		}
		in_route(&ev);
	}
}
