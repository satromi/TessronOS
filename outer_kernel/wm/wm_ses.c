/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_ses.c
 *	Whose windows are seen and worked (design 10.4.12): the login gate,
 *	the active session, and the switch from one session to another
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/hid.h>
#include <ts/proc.h>
#include <ts/time.h>
#include "wmobj.h"
#include "wmlayer.h"
#include "wm_int.h"

/* ---------------------------------------------------------------- the login gate */

/*
 * While the login gate is on (wm_login_gate) only the windows of the
 * login, lock and first-user screens are built onto the screen, hit by
 * the pointer and given the keys: those with WM_ATTR_LOGIN and those the
 * screen keyboard started for them (wm_gate_helper) made. Every other
 * window is passed over by those paths and by the damage taken from it,
 * nothing else about it changing, so that a program cannot show a
 * picture of a login screen over or under the real one. Written under
 * the lock; read without it where the table is (press_at).
 */
EXPORT volatile BOOL	knl_wm_gate = FALSE;
LOCAL volatile ID	wm_gate_helper = 0;

/*
 * Whether the gate lets window w be seen and worked. With the gate off,
 * only the windows of the active session and of the system's are: those
 * of a session left locked keep their pixels and their programs go on
 * drawing in them, but they are neither built onto the screen nor hit by
 * the pointer nor given the keys (design 10.4.12), every path that asks
 * this passing them over as it passes over what the gate hides.
 */
EXPORT BOOL knl_wm_gate_lets( CONST WMWIN *w )
{
	ID	helper;

	if ( !__atomic_load_n(&knl_wm_gate, __ATOMIC_ACQUIRE) ) {
		return (BOOL)( w->ses == OB_SES_SYSTEM || w->ses == knl_ses_front() );
	}
	if ( ( w->attr & WM_ATTR_LOGIN ) != 0 ) {
		return TRUE;
	}
	helper = __atomic_load_n(&wm_gate_helper, __ATOMIC_ACQUIRE);
	return (BOOL)( helper > 0 && w->mkpid == helper );
}

/*
 * The session a window opened now belongs to: see WMWIN.ses. A process
 * bounded by no session (knl_ses_bound: a person's credentials in the
 * system's session) opens windows of none (WM_SES_NONE), which no screen
 * shows and no other process reaches.
 */

EXPORT ID knl_wm_ses_opening( UINT attr )
{
	ID	pid = ts_get_pid(), sid;

	if ( ( attr & WM_ATTR_LOGIN ) != 0 ) {
		return OB_SES_SYSTEM;
	}
	if ( pid > 0 ) {
		sid = knl_ses_bound(pid);
		return ( sid >= 0 ) ? sid : WM_SES_NONE;
	}
	sid = knl_ses_of(0);
	return ( sid >= 0 ) ? sid : OB_SES_SYSTEM;
}
/* ---------------------------------------------------------------- switching sessions */

/*
 * The keys typed down and not yet let go, by their codes, and the
 * window each went to: what a switch of sessions lets go in the session
 * left (knl_wm_ses_switched). Only the input's task writes it.
 */
EXPORT INT	knl_wm_key_to[KEYS_HELD];		/* the window a key held went to, 0 none */

/*
 * The window with the keys in each session as it was left, by the
 * session's number: given the keys back when it is the active one
 * again. A table that grows as the numbers do.
 */
LOCAL INT	*wm_ses_focus = NULL;
LOCAL INT	wm_ses_cap = 0;

LOCAL void ses_focus_keep( ID sid, INT wid )
{
	INT	*nt, cap, i;

	if ( sid < 0 ) {
		return;
	}
	if ( sid >= wm_ses_cap ) {
		cap = ( wm_ses_cap > 0 ) ? wm_ses_cap : 4;
		while ( cap <= sid ) cap *= 2;
		nt = (INT *)Kmalloc(sizeof(INT) * (SZ)cap);
		if ( nt == NULL ) {
			return;			/* the keys go to the window in front when it comes back */
		}
		for ( i = 0; i < cap; i++ ) nt[i] = ( i < wm_ses_cap ) ? wm_ses_focus[i] : 0;
		if ( wm_ses_focus != NULL ) Kfree(wm_ses_focus);
		wm_ses_focus = nt;
		wm_ses_cap = cap;
	}
	wm_ses_focus[sid] = wid;
}

/*
 * Session after made the active one in the place of before (obsess.c,
 * outside its lock): what is held down in the session left is let go
 * there -- every key and button, each told to the window it went to, so
 * that no Ctrl stays down in a program that will not see the key come
 * up -- the window with the keys there is kept, the one kept for the
 * session now active is given them back (or the one in front of it),
 * and the whole screen is built again from that session's windows.
 */
EXPORT void knl_wm_ses_switched( ID before, ID after )
{
	T_WMEV	up;
	WMWIN	*w;
	INT	wid, x = 0, y = 0, k, prev;
	UINT	b = 0;

	if ( !knl_wm_up ) {
		return;
	}
	knl_hid_repeat_cut();
	knl_memset(&up, 0, sizeof(up));
	(void)ts_get_mono(&up.when);
	for ( k = 0; k < KEYS_HELD; k++ ) {
		wid = __atomic_exchange_n(&knl_wm_key_to[k], 0, __ATOMIC_ACQ_REL);
		if ( wid > 0 ) {
			up.type = HID_EV_KEY_UP;
			up.code = (UINT)k;
			up.wid = wid;
			knl_wmobj_event(&up);
		}
	}
	knl_wm_lk();
	prev = knl_wm_focus_wid;
	w = knl_wm_win_of(prev);
	ses_focus_keep(before, ( w != NULL && w->ses == before ) ? prev : 0);
	tk_unl_mtx(knl_wm_mtxid);
	if ( prev > 0 && ts_hid_pointer(&x, &y, &b) >= E_OK && b != 0 ) {
		up.type = HID_EV_BTN_UP;
		up.wid = prev;
		for ( k = 0; k < 32; k++ ) {
			if ( ( b & ( 1U << k ) ) != 0 ) {
				up.code = (UINT)k;
				knl_wmobj_event(&up);
			}
		}
	}
	knl_wm_lk();
	wid = ( after >= 0 && after < wm_ses_cap ) ? wm_ses_focus[after] : 0;
	w = knl_wm_win_of(wid);
	if ( w == NULL || w->ses != after || !SHOWN(w) ) {
		wid = knl_wm_front_wid();
	}
	w = knl_wm_win_of(wid);
	if ( w != NULL && ( w->attr & WM_ATTR_NOFOCUS ) != 0 ) {
		wid = 0;
	}
	tk_unl_mtx(knl_wm_mtxid);
	(void)wm_focus(wid);
	knl_msg_ses_switched(before, after);
	(void)wm_composite();
}

/* Session sid gone from the table: what was kept for it let go, so that one given its number starts afresh */
EXPORT void knl_wm_ses_gone( ID sid )
{
	if ( !knl_wm_up ) {
		return;
	}
	knl_wm_lk();
	if ( sid >= 0 && sid < wm_ses_cap ) {
		wm_ses_focus[sid] = 0;
	}
	tk_unl_mtx(knl_wm_mtxid);
	knl_msg_ses_gone(sid);
}

/*
 * The login gate put on or taken off, or its helper changed (knl_wm_gate_lets).
 * Which windows are built changes, so the whole screen is built again
 * whenever anything changed; the windows themselves are not touched.
 */
EXPORT void wm_login_gate( BOOL on, ID helper )
{
	BOOL	changed;

	if ( helper < 0 || !on ) {
		helper = 0;
	}
	if ( knl_wm_up ) {
		knl_wm_lk();
	}
	changed = (BOOL)( knl_wm_gate != ( on ? TRUE : FALSE ) || wm_gate_helper != helper );
	__atomic_store_n(&wm_gate_helper, helper, __ATOMIC_RELEASE);
	__atomic_store_n(&knl_wm_gate, on ? TRUE : FALSE, __ATOMIC_RELEASE);
	if ( knl_wm_up ) {
		tk_unl_mtx(knl_wm_mtxid);
	}
	if ( changed ) {
		(void)wm_composite();
	}
}

/*
 * Whether window wid may be told of a key or a button as it is pressed,
 * wherever it goes (OB_E_PRESSED, OB_KEY_SEEN; design 10.4.12): only a
 * window the input could reach -- shown, of the active session or the
 * system's, and while the gate is on of the screens of the login and
 * the lock or their screen keyboard (SHOWN) --, so that what is typed
 * on another person's screen, or on the screens of the login and the
 * lock, is told to no program of the sessions behind. While the keys go
 * into a box whose letters are hidden (secret: a password), not even the
 * other programs of the same session hear of them: only the program
 * whose window has the keys.
 */
EXPORT BOOL wm_key_heard( INT wid, BOOL secret )
{
	WMWIN	*w, *f;
	BOOL	heard;

	if ( !knl_wm_up ) {
		return FALSE;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	heard = (BOOL)( w != NULL && SHOWN(w) );
	if ( heard && secret ) {
		f = knl_wm_win_of(knl_wm_focus_wid);
		heard = (BOOL)( f != NULL && f->mkpid > 0 && w->mkpid == f->mkpid );
	}
	tk_unl_mtx(knl_wm_mtxid);
	return heard;
}

EXPORT BOOL wm_login_gated( void )
{
	return __atomic_load_n(&knl_wm_gate, __ATOMIC_ACQUIRE);
}

EXPORT ID wm_login_helper( void )
{
	return __atomic_load_n(&knl_wm_gate, __ATOMIC_ACQUIRE) ? __atomic_load_n(&wm_gate_helper, __ATOMIC_ACQUIRE) : 0;
}

/*
 * The bounds between the sessions (design 8.7.8, 10.4.12): what a
 * process may do to the screen and to the windows of the others. A
 * process acting as an administrator is no exception: only the kernel's
 * tasks reach every session's windows.
 */
EXPORT ID wm_win_ses( INT wid )
{
	WMWIN	*w;
	ID	sid;

	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	sid = ( w != NULL ) ? w->ses : E_ID;
	tk_unl_mtx(knl_wm_mtxid);
	return sid;
}

/*
 * Whether process pid may reach window wid -- grab its pixels, type into
 * it, set where a finger presses on it: E_OK for a window of its own
 * session, E_OACV for another's, and with active E_OACV too while its
 * session is not the one on the screen (its keys and its pictures are
 * then of a screen nobody sees). E_ID for no such window. A task of the
 * kernel (pid 0) reaches every window; a process bounded by no session
 * (knl_ses_bound) none, the system's among them.
 */
EXPORT ER wm_ses_reach( ID pid, INT wid, BOOL active )
{
	ID	mine, theirs;

	theirs = wm_win_ses(wid);
	if ( theirs < 0 && theirs != WM_SES_NONE ) {
		return E_ID;
	}
	if ( pid <= 0 ) {
		return E_OK;
	}
	mine = knl_ses_bound(pid);
	if ( mine < 0 || theirs != mine ) {
		return E_OACV;
	}
	if ( active && mine != OB_SES_SYSTEM && mine != knl_ses_front() ) {
		return E_OACV;
	}
	return E_OK;
}

/*
 * Whether process pid may copy what the screen shows: only while its
 * own person's session is the one on the screen, which then shows that
 * session's windows and the system's alone. Not from a session left
 * locked, nor from the system's, nor while the screens of the login and
 * the lock are up: those would be another person's screen, or the
 * password typed in.
 */
EXPORT ER wm_ses_screen( ID pid )
{
	ID	mine;

	if ( pid <= 0 ) {
		return E_OK;
	}
	mine = knl_ses_bound(pid);
	if ( mine <= OB_SES_SYSTEM || mine != knl_ses_front() || wm_login_gated() ) {
		return E_OACV;
	}
	return E_OK;
}
