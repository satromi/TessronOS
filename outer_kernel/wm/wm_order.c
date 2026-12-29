/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_order.c
 *	The order of the windows, nearest the viewer first: the layers kept
 *	apart, windows brought forward and sent back, subordinate windows,
 *	and the window with the keys
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/proc.h>
#include <ts/fquit.h>
#include "wmobj.h"
#include "wmlayer.h"
#include "wm_int.h"

EXPORT INT		knl_wm_focus_wid = 0;
EXPORT INT		knl_wm_lit_wid = 0;		/* shown as having the input (wm_lit), 0 none */
EXPORT INT		knl_wm_pop_from = 0;	/* the window a pop-up with the input took it from, 0 none */

/*
 * The window whose band is drawn as the band of the window with the
 * input: one lit (wm_lit); else, while a pop-up has the input -- a
 * panel of a program's that asks something, in a window of its own
 * with no band -- the window it took the input from, as when the
 * system's own panel stands over its owner and the owner keeps the
 * input; else the window with the input. Called with the lock held.
 */
EXPORT INT knl_wm_band_wid( void )
{
	WMWIN	*f;

	if ( knl_wm_lit_wid != 0 ) {
		return knl_wm_lit_wid;
	}
	f = knl_wm_win_of(knl_wm_focus_wid);
	if ( f != NULL && ( f->attr & WM_ATTR_POPUP ) != 0 && knl_wm_win_of(knl_wm_pop_from) != NULL ) {
		return knl_wm_pop_from;
	}
	return knl_wm_focus_wid;
}

/* The bands drawn again when knl_wm_band_wid changed from before. Called with the lock held. */
EXPORT void knl_wm_band_redraw( INT before )
{
	INT	now = knl_wm_band_wid(), k, ids[2];
	WMWIN	*w;

	if ( now == before ) {
		return;
	}
	ids[0] = before;
	ids[1] = now;
	for ( k = 0; k < 2; k++ ) {
		w = knl_wm_win_of(ids[k]);
		if ( w != NULL ) {
			knl_wm_draw_frame(w);
			if ( w->visible ) knl_wm_gone_add(&w->outer);
		}
	}
}

/* ---------------------------------------------------------------- order */

/* The window at a given place in the order, or NULL */
EXPORT WMWIN *knl_wm_win_at_z( INT z )
{
	INT	i;

	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && WMW(i).z == z ) {
			return &WMW(i);
		}
	}

	return NULL;
}

/*
 * The window in full screen that stands in front, with the windows that
 * are its own in front of it (its panels): the message line is laid
 * under it, and the screen's foot is its. NULL when the front window is
 * not one in full screen nor one of its own.
 */
EXPORT WMWIN *knl_wm_full_front( void )
{
	WMWIN	*w = NULL;
	INT	z, guard;

	for ( z = 0; z < knl_wm_nopen; z++ ) {
		w = knl_wm_win_at_z(z);
		if ( w != NULL && SHOWN(w) && ( w->attr & WM_ATTR_POPUP ) == 0 && !IS_AID(w) ) {
			break;
		}
		w = NULL;
	}
	for ( guard = 0; w != NULL && !w->full && w->parent != 0 && guard < 64; guard++ ) {
		w = knl_wm_win_of(w->parent);
	}
	return ( w != NULL && w->full && SHOWN(w) ) ? w : NULL;
}

/*
 * Whether the message line is over (x, y) for window w: only inside the
 * band, which is the main screen's bottom, nor while w is
 * the full screen's or in front of it, nor over a pop-up or an input aid
 */
EXPORT BOOL knl_wm_msg_over( CONST WMWIN *w, INT x, INT y )
{
	CONST WMWIN	*f;
	T_DPRECT	b;

	if ( !knl_msg_band(&b) || x < b.left || x >= b.right || y < b.top || y >= b.bottom
	  || ( w->attr & WM_ATTR_POPUP ) != 0 || IS_AID(w) ) {
		return FALSE;
	}
	f = knl_wm_full_front();
	return !( f != NULL && w->z <= f->z );
}

/* Close the gap a window left behind when it was removed from the order */
EXPORT void knl_wm_z_close_gap( INT gone )
{
	INT	i;

	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && WMW(i).z > gone ) {
			WMW(i).z--;
		}
	}
}

/*
 * The window nearest the viewer that a person works in: shown, with a
 * name band, and not a menu, panel or other pop-up, nor a window that
 * never has the keys. 0 when there is none. Called with the lock held.
 */
EXPORT INT knl_wm_front_window( INT but )
{
	INT	i, best = 0, bz = 0;

	for ( i = 1; i <= knl_wm_wcap; i++ ) {
		WMWIN	*w = knl_wm_win_of(i);

		if ( w == NULL || i == but || !SHOWN(w)
		  || ( w->attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS ) ) != 0
		  || ( w->attr & WM_ATTR_OWN ) == 0 ) {
			continue;
		}
		if ( best == 0 || w->z < bz ) {
			best = i;
			bz = w->z;
		}
	}
	return best;
}

/*
 * The windows that have all of 'attr' put back in front of everything,
 * in the order they stood among themselves. They are taken from the
 * furthest back to the nearest, each put at the very front: after k of
 * them the ones taken are at 0..k-1 and the rest further back, so the
 * nearest is taken last and ends in front. Every one of them is taken,
 * the ones already at the front too: one found where it would be after
 * the step is not yet where it ends, since each later step puts another
 * in front of it.
 */
LOCAL void attr_front( UINT attr )
{
	INT	i, k, best;

	for ( k = 0; k < knl_wm_nopen; k++ ) {
		best = -1;
		/* the one furthest back that is not yet taken */
		for ( i = 0; i < knl_wm_wcap; i++ ) {
			if ( WMW(i).used && ( WMW(i).attr & attr ) == attr
			  && WMW(i).z >= k
			  && ( best < 0 || WMW(i).z > WMW(best).z ) ) {
				best = i;
			}
		}
		if ( best < 0 ) {
			break;
		}
		{
			INT	old = WMW(best).z;

			for ( i = 0; i < knl_wm_wcap; i++ ) {
				if ( WMW(i).used && WMW(i).z < old ) {
					WMW(i).z++;
				}
			}
			WMW(best).z = 0;
		}
	}
}

/*
 * The order of the layers, from the back: the ordinary windows, the
 * floating ones (WM_ATTR_FLOAT), the pop-ups (panels, a program's
 * window that asks), the input aids (WM_ATTR_AID), and the menus
 * (WM_ATTR_MENU: a menu's lists, a pop-up list, the conversion's
 * candidates). The pointer is laid over them all. Each of these puts
 * one layer and those above it back in front, each keeping the order
 * its windows stood in among themselves, so that a window brought
 * forward comes up at the front of its own layer and never over a
 * higher one.
 */

/* The menus put back in front of everything: one is gone as soon as a choice is made, and nothing may cover it */
LOCAL void menus_front( void )
{
	attr_front(WM_ATTR_MENU);
}

/*
 * The input aids (WM_ATTR_AID) put back in front of every window but
 * the menus: a screen keyboard stays over the panels it types into
 */
EXPORT void knl_wm_aids_front( void )
{
	attr_front(WM_ATTR_AID);
	menus_front();
}

/*
 * The popups put back in front of the windows: a window brought forward
 * comes up behind them, and behind the input aids and the menus
 */
LOCAL void popups_front( void )
{
	attr_front(WM_ATTR_POPUP);
	knl_wm_aids_front();
}

/* The floating windows put back in front of the others, then the popups in front of them */
EXPORT void knl_wm_floats_front( void )
{
	attr_front(WM_ATTR_FLOAT);
	popups_front();
}

/*
 * The windows with a name in the band that are shown, nearest the
 * viewer first: how many were put in wids. Pop-ups and menus are not
 * among them.
 */
EXPORT INT wm_list( INT *wids, INT max )
{
	INT	i, k, n = 0, z;
	ID	mine;

	if ( wids == NULL || max <= 0 ) {
		return 0;
	}
	mine = ( ts_get_pid() > 0 ) ? knl_ses_bound(ts_get_pid()) : knl_ses_of(0);
	knl_wm_lk();
	for ( z = 0; z < knl_wm_wcap && n < max; z++ ) {
		for ( i = 0; i < knl_wm_wcap && n < max; i++ ) {
			WMWIN	*w = &WMW(i);

			if ( !w->used || w->z != z || !w->visible
			  || ( w->attr & WM_ATTR_POPUP ) || !( w->attr & WM_ATTR_TITLE ) ) {
				continue;
			}
			if ( w->ses != OB_SES_SYSTEM && w->ses != mine ) {
				continue;		/* another person's session: not theirs to see */
			}
			for ( k = 0; k < n && wids[k] != i + 1; k++ ) ;
			if ( k == n ) wids[n++] = i + 1;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);
	return n;
}

/*
 * Subordinate windows: each is kept just in front of the window it
 * belongs to, whatever is raised or lowered, as a tool panel stays over
 * the window it works. One whose window has closed is on its own.
 */
LOCAL void sub_place( WMWIN *s, WMWIN *p )
{
	INT	i, old = s->z, pz;
	BOOL	between = FALSE;

	if ( s->z == p->z - 1 ) {
		return;
	}
	if ( s->z < p->z ) {
		/* in front of it with only others of its window between: it stays */
		for ( i = 0; i < knl_wm_wcap && !between; i++ ) {
			if ( WMW(i).used && WMW(i).z > s->z && WMW(i).z < p->z
			  && WMW(i).parent != s->parent ) {
				between = TRUE;
			}
		}
		if ( !between ) {
			return;
		}
	}
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && &WMW(i) != s && WMW(i).z > old ) {
			WMW(i).z--;
		}
	}
	pz = p->z;
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && &WMW(i) != s && WMW(i).z >= pz ) {
			WMW(i).z++;
		}
	}
	s->z = pz;
	if ( s->visible ) {
		knl_wm_gone_win(s);
	}
}

LOCAL void subs_front( void )
{
	INT	i;

	for ( i = 0; i < knl_wm_wcap; i++ ) {
		WMWIN	*s = &WMW(i);
		WMWIN	*p;

		if ( !s->used || s->parent <= 0 ) {
			continue;
		}
		p = knl_wm_win_of(s->parent);
		if ( p == NULL || p == s ) {
			s->parent = 0;
			continue;
		}
		sub_place(s, p);
	}
}

/*
 * The window a window belongs with in the end: its window's window and
 * so on, up to one that is subordinate to none. Called with the lock held.
 */
LOCAL INT root_of( INT wid )
{
	WMWIN	*w;
	INT	guard;

	for ( guard = 0; guard < knl_wm_wcap; guard++ ) {
		w = knl_wm_win_of(wid);
		if ( w == NULL || w->parent <= 0 || w->parent == wid
		  || knl_wm_win_of(w->parent) == NULL ) {
			break;
		}
		wid = w->parent;
	}
	return wid;
}

/*
 * The group in use, by the window it is rooted at: that of the window
 * nearest the viewer that a person works in -- shown, with a name band
 * or subordinate to a window, and not a pop-up (a menu, a panel asking
 * something, which stands over the window it was opened from) nor a
 * window that never has the keys (a screen keyboard). A floating window
 * counts only while it has the keys: it stays in front of the others
 * whichever is worked in. A window a program opens comes up in front,
 * so its group is the one in use from then on, as it is when a window
 * is pressed and brought forward. 0 when there is none. Called with the
 * lock held.
 */
LOCAL INT active_root( void )
{
	INT	i, best = 0, bz = 0;

	for ( i = 1; i <= knl_wm_wcap; i++ ) {
		WMWIN	*w = knl_wm_win_of(i);

		if ( w == NULL || !w->visible
		  || ( w->attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS ) ) != 0
		  || ( ( w->attr & WM_ATTR_OWN ) == 0 && w->parent <= 0 )
		  || ( ( w->attr & WM_ATTR_FLOAT ) != 0 && i != knl_wm_focus_wid ) ) {
			continue;
		}
		if ( best == 0 || w->z < bz ) {
			best = i;
			bz = w->z;
		}
	}
	return ( best > 0 ) ? root_of(best) : 0;
}

/*
 * The subordinate windows of every group but the one in use put out of
 * sight, and those of the one in use shown again. A tool panel works
 * the window it belongs to and nothing else: over another program's
 * window it would only be in the way, and pressed there it would bring
 * its own window forward unasked. Its place among the others stays as
 * it is (sub_place), so it comes back just in front of its window. A
 * pop-up is left as it is: it is up only while it is answered. Called
 * with the lock held, after anything that changes which group is in use.
 */
EXPORT void knl_wm_subs_away( void )
{
	INT	i, act = active_root();
	BOOL	out;

	for ( i = 0; i < knl_wm_wcap; i++ ) {
		WMWIN	*s = &WMW(i);

		if ( !s->used ) {
			continue;
		}
		if ( s->parent <= 0 || knl_wm_win_of(s->parent) == NULL
		  || ( s->attr & WM_ATTR_POPUP ) != 0 ) {
			out = FALSE;
		} else {
			out = (BOOL)( act != 0 && root_of(i + 1) != act );
		}
		if ( out && s->visible ) {
			knl_wm_gone_win(s);
			s->visible = FALSE;
			s->away = TRUE;
		} else if ( !out && s->away ) {
			s->away = FALSE;
			s->visible = TRUE;
			knl_wm_gone_win(s);
		}
	}
}

/* wid made a subordinate window of parent (0: its own again) */
EXPORT ER wm_set_parent( INT wid, INT parent )
{
	WMWIN	*w;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL || ( parent != 0 && ( parent == wid || knl_wm_win_of(parent) == NULL ) ) ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_PAR;
	}
	w->parent = parent;
	if ( parent != 0 ) {
		w->ses = knl_wm_win_of(parent)->ses;	/* a panel stands with its window, in that one's session */
	}
	subs_front();
	knl_wm_floats_front();
	knl_wm_subs_away();
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_raise( INT wid )
{
	WMWIN	*w;
	INT	old, i;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	/* a subordinate window comes forward with its window, just in front of it */
	if ( w->parent > 0 && knl_wm_win_of(w->parent) != NULL && knl_wm_win_of(w->parent) != w ) {
		w = knl_wm_win_of(w->parent);
	}
	old = w->z;
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && WMW(i).z < old ) {
			WMW(i).z++;
		}
	}
	w->z = 0;
	subs_front();
	if ( ( w->attr & WM_ATTR_POPUP ) == 0 ) {
		if ( ( w->attr & WM_ATTR_FLOAT ) == 0 ) {
			knl_wm_floats_front();
		} else {
			popups_front();
		}
	} else {
		knl_wm_aids_front();
	}
	if ( old != w->z && w->visible ) {
		knl_wm_gone_win(w);		/* it now covers what covered it */
	}
	knl_wm_subs_away();
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_lower( INT wid )
{
	WMWIN	*w;
	INT	old, i;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	old = w->z;
	for ( i = 0; i < knl_wm_wcap; i++ ) {
		if ( WMW(i).used && WMW(i).z > old ) {
			WMW(i).z--;
		}
	}
	w->z = knl_wm_nopen - 1;
	subs_front();
	knl_wm_aids_front();			/* an input aid sent back still stands in front */
	if ( old != w->z && w->visible ) {
		knl_wm_gone_win(w);		/* what it covered shows now */
	}
	knl_wm_subs_away();
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * A window of a group opened together, given its place in the group.
 * Of the group's windows that are up, the ones of a higher rank stand in
 * front of it: when one of them is behind it, it goes back just behind
 * the hindmost of them, which keeps the order the ranks say whichever of
 * them came up first, and leaves where every other window stands, those
 * a person brought forward in the meantime among them, as it was. One
 * already behind them all stays where it is.
 */
EXPORT ER wm_set_rank( INT wid, UINT group, UINT rank )
{
	WMWIN	*w, *ref = NULL;
	INT	i, old, rz;

	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		tk_unl_mtx(knl_wm_mtxid);
		return E_ID;
	}
	w->rgroup = group;
	w->rank = rank;
	for ( i = 0; i < knl_wm_wcap && group != 0; i++ ) {
		WMWIN	*o = &WMW(i);

		if ( !o->used || o == w || !o->visible || o->parent > 0
		  || o->rgroup != group || o->rank <= rank ) {
			continue;
		}
		if ( ref == NULL || o->z > ref->z ) {
			ref = o;
		}
	}
	if ( ref != NULL && w->z < ref->z ) {
		old = w->z;
		rz = ref->z;
		for ( i = 0; i < knl_wm_wcap; i++ ) {
			if ( WMW(i).used && &WMW(i) != w && WMW(i).z > old && WMW(i).z <= rz ) {
				WMW(i).z--;
			}
		}
		w->z = rz;
		subs_front();
		if ( w->visible ) {
			knl_wm_gone_win(w);		/* what was behind it shows now */
		}
		knl_wm_subs_away();
	}
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

EXPORT ER wm_focus( INT wid )
{
	WMWIN	*w, *was;
	INT	was_wid, band_at;

	knl_wm_lk();
	was_wid = knl_wm_focus_wid;
	band_at = knl_wm_band_wid();
	if ( wid == 0 ) {
		knl_wm_focus_wid = 0;
	} else {
		w = knl_wm_win_of(wid);
		if ( w == NULL ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_ID;
		}
		if ( ( w->attr & WM_ATTR_NOFOCUS ) != 0 ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_OBJ;		/* a screen keyboard: the keys stay where they are */
		}
		if ( !knl_wm_gate_lets(w) ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_OBJ;		/* hidden by the login gate: the keys stay on those screens */
		}
		/* a pop-up given the input: the window it was taken from keeps its band lit */
		if ( ( w->attr & WM_ATTR_POPUP ) == 0 ) {
			knl_wm_pop_from = 0;
		} else if ( wid != was_wid ) {
			WMWIN	*f = knl_wm_win_of(was_wid);

			if ( f != NULL && ( f->attr & WM_ATTR_POPUP ) == 0 ) {
				knl_wm_pop_from = was_wid;
			}
		}
		knl_wm_focus_wid = wid;
	}
	if ( wid == 0 ) {
		knl_wm_pop_from = 0;
	}
	/*
	 * Both bars change: the one that had the input and the one that has
	 * it now. Drawing them here is what keeps "which window is live"
	 * something a person can see without asking.
	 */
	was = knl_wm_win_of(was_wid);
	if ( was != NULL && was_wid != knl_wm_focus_wid ) {
		knl_wm_draw_frame(was);
		if ( was->visible ) knl_wm_gone_add(&was->outer);
	}
	w = knl_wm_win_of(knl_wm_focus_wid);
	if ( w != NULL ) {
		knl_wm_draw_frame(w);
		if ( w->visible ) knl_wm_gone_add(&w->outer);
	}
	knl_wm_band_redraw(band_at);
	knl_wm_subs_away();			/* another group may be in use now */
	tk_unl_mtx(knl_wm_mtxid);
	/* a question of that window's program, up without the keys, takes them */
	if ( wid > 0 ) knl_wmobj_focused(wid);

	return E_OK;
}

EXPORT ER wm_lit( INT wid, BOOL on )
{
	WMWIN	*w;
	INT	was;

	knl_wm_lk();
	if ( !on ) {
		if ( knl_wm_lit_wid != wid ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_OK;		/* another is lit, or none */
		}
		wid = 0;
	} else {
		w = knl_wm_win_of(wid);
		if ( w == NULL ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_ID;
		}
		if ( ( w->attr & WM_ATTR_NOFOCUS ) == 0 ) {
			tk_unl_mtx(knl_wm_mtxid);
			return E_OBJ;
		}
	}
	was = knl_wm_band_wid();
	knl_wm_lit_wid = wid;
	knl_wm_band_redraw(was);
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * The window with the keys as the input's task routes them: none (the
 * desktop's queue) while the login gate hides it, so that what is typed
 * on the login screens never reaches a window not shown.
 */
EXPORT INT knl_wm_focused_gated( void )
{
	WMWIN	*w;
	INT	wid;

	knl_wm_lk();
	w = knl_wm_win_of(knl_wm_focus_wid);
	wid = ( w != NULL && knl_wm_gate_lets(w) ) ? knl_wm_focus_wid : 0;
	tk_unl_mtx(knl_wm_mtxid);

	return wid;
}

EXPORT INT wm_focused( void )
{
	INT	wid;

	knl_wm_lk();
	/* one that has been closed no longer has it */
	if ( knl_wm_focus_wid != 0 && knl_wm_win_of(knl_wm_focus_wid) == NULL ) {
		knl_wm_focus_wid = 0;
	}
	wid = knl_wm_focus_wid;
	tk_unl_mtx(knl_wm_mtxid);

	return wid;
}

/* ---------------------------------------------------------------- 強制終了 */

/* The window nearest the viewer that is not a popup, 0 none. Called with the lock held. */
EXPORT INT knl_wm_front_wid( void )
{
	WMWIN	*w;
	INT	z;

	for ( z = 0; z < knl_wm_nopen; z++ ) {
		w = knl_wm_win_at_z(z);
		if ( w != NULL && SHOWN(w) && ( w->attr & WM_ATTR_POPUP ) == 0 ) {
			return w->wid;
		}
	}
	return 0;
}

/*
 * For 強制終了 (fquit.c): the window a person works in -- the one with
 * the keys, unless an ordinary window stands in front of it, or else the
 * one nearest the viewer that is not a popup -- in
 * *p_wid (0 none), and the popups shown in front of it, nearest first:
 * a panel the desktop shows for a program stands there. E_TMOUT when
 * the lock of the windows is not had within tmo: a task that holds it
 * and does not let it go must not stop the keyboard's last resort.
 */
EXPORT ER knl_wm_front_pick( TMO tmo, INT *p_wid, INT *pops, INT max, INT *p_npop )
{
	WMWIN	*f, *fw, *w;
	INT	wid, z, n = 0;

	*p_wid = 0;
	*p_npop = 0;
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( tk_loc_mtx(knl_wm_mtxid, tmo) < E_OK ) {
		return E_TMOUT;
	}
	wid = knl_wm_focus_wid;
	if ( wid != 0 && ( knl_wm_win_of(wid) == NULL || !knl_wm_gate_lets(knl_wm_win_of(wid)) ) ) {
		wid = 0;			/* one the login gate hides is not the one worked in */
	}
	f = knl_wm_win_of(wid);
	if ( f == NULL ) {
		wid = knl_wm_front_wid();
	} else {
		/*
		 * An ordinary window brought in front of the one with the keys
		 * is the one the person sees in front: a process's window does
		 * not take the keys when it is pressed, and the keys may stay
		 * with a window of another process behind it (the desktop's
		 * first window is 仮身一覧's process). Floating windows and those
		 * that never have the keys (a screen keyboard, a palette) are
		 * not looked at: they stand in front of the window worked in.
		 */
		for ( z = 0; z < f->z; z++ ) {
			fw = knl_wm_win_at_z(z);
			if ( fw != NULL && SHOWN(fw)
			  && ( fw->attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS | WM_ATTR_FLOAT ) ) == 0 ) {
				wid = fw->wid;
				break;
			}
		}
	}
	f = knl_wm_win_of(wid);
	for ( z = 0; z < knl_wm_nopen && n < max; z++ ) {
		w = knl_wm_win_at_z(z);
		if ( w == NULL ) {
			continue;
		}
		if ( f != NULL && w->z >= f->z ) {
			break;
		}
		if ( SHOWN(w) && ( w->attr & WM_ATTR_POPUP ) != 0 ) {
			pops[n++] = w->wid;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);
	*p_wid = wid;
	*p_npop = n;

	return E_OK;
}

/*
 * For 強制終了: the window nearest the viewer that is not a popup, in
 * *p_wid (0 none), whether it has the keys or not. E_TMOUT as above.
 */
EXPORT ER knl_wm_front_any( TMO tmo, INT *p_wid )
{
	*p_wid = 0;
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( tk_loc_mtx(knl_wm_mtxid, tmo) < E_OK ) {
		return E_TMOUT;
	}
	*p_wid = knl_wm_front_wid();
	tk_unl_mtx(knl_wm_mtxid);

	return E_OK;
}

/*
 * The window in front and those that belong with it: the nearest window
 * with a name band (knl_wm_front_window), taken back to the window it is
 * subordinate to, and every shown window subordinate to that one, at any
 * depth. The first is the one they belong to. 0 when there is none.
 */
EXPORT INT wm_front_group( INT *wids, INT max )
{
	INT	root, i, p, guard, n = 0;
	WMWIN	*w;

	if ( ( wids == NULL && max > 0 ) || max < 0 || !knl_wm_up ) {
		return 0;
	}
	knl_wm_lk();
	root = knl_wm_front_window(0);
	for ( guard = 0; root != 0 && guard < knl_wm_wcap; guard++ ) {
		w = knl_wm_win_of(root);
		if ( w == NULL || w->parent == 0 || knl_wm_win_of(w->parent) == NULL ) {
			break;
		}
		root = w->parent;
	}
	/* every one counted, those that fit written */
	if ( root != 0 ) {
		if ( n < max ) wids[n] = root;
		n++;
		for ( i = 1; i <= knl_wm_wcap; i++ ) {
			w = knl_wm_win_of(i);
			if ( w == NULL || i == root || !w->visible ) {
				continue;
			}
			for ( p = w->parent, guard = 0; p != 0 && p != root && guard < knl_wm_wcap; guard++ ) {
				WMWIN	*q = knl_wm_win_of(p);

				p = ( q != NULL ) ? q->parent : 0;
			}
			if ( p == root ) {
				if ( n < max ) wids[n] = i;
				n++;
			}
		}
	}
	tk_unl_mtx(knl_wm_mtxid);

	return n;
}
