/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_event.c
 *	What a place on the screen belongs to, the presses followed, and an
 *	input read from the devices addressed to its window (design 10.11.2)
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/hid.h>
#include <ts/look.h>
#include <ts/part.h>
#include <ts/mn.h>
#include "wmobj.h"
#include "wminput.h"
#include "wmlayer.h"
#include "wm_int.h"

/* ---------------------------------------------------------------- where a finger presses at once */

/*
 * A window's places: a table of its own, as long as the list it was
 * given, read by the input layer without the lock. A list given again
 * is a new table put in the window's place for it (w->press) as a whole;
 * the one it takes the place of may still be being read, so it is let
 * go only once no reader is inside (wm_press_in counts them). Until then
 * it waits in a list of its own, and the next change that finds no
 * reader lets those go too. Writers are kept apart by knl_wm_mtxid.
 */
struct PRESSTBL {
	struct PRESSTBL	*next;		/* in the list of those waiting to be let go */
	INT		n;
	T_DPRECT	r[];
};

LOCAL volatile INT	wm_press_n = 0;		/* windows with places: no touch looks further while it is 0 */
LOCAL volatile UW	wm_press_in = 0;	/* readers inside knl_wm_press_now */
LOCAL PRESSTBL		*wm_press_old = NULL;	/* tables put aside, waiting for no reader */

/* A window's table put in, or taken away (t NULL); the one it had let go when no reader can be on it. Under the lock. */
EXPORT void knl_wm_press_set( WMWIN *w, PRESSTBL *t )
{
	PRESSTBL	*was = w->press, *o;

	if ( ( was != NULL ) != ( t != NULL ) ) {
		wm_press_n += ( t != NULL ) ? 1 : -1;
	}
	__atomic_store_n(&w->press, t, __ATOMIC_SEQ_CST);
	if ( was != NULL ) {
		was->next = wm_press_old;
		wm_press_old = was;
	}
	/* a reader that comes in after this sees the new table; one already in is counted */
	if ( __atomic_load_n(&wm_press_in, __ATOMIC_SEQ_CST) == 0 ) {
		while ( wm_press_old != NULL ) {
			o = wm_press_old;
			wm_press_old = o->next;
			Kfree(o);
		}
	}
}

EXPORT ER wm_obj_press_area( INT wid, CONST T_DPRECT *r, INT n )
{
	WMWIN		*w;
	PRESSTBL	*t = NULL;
	ER		er = E_OK;
	INT		i;

	if ( n < 0 || ( n > 0 && r == NULL ) ) {
		return E_PAR;
	}
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
	if ( n > 0 ) {
		t = (PRESSTBL *)Kmalloc(sizeof(PRESSTBL) + (SZ)n * sizeof(T_DPRECT));
		if ( t == NULL ) {
			return E_NOMEM;
		}
		t->next = NULL;
		t->n = n;
		for ( i = 0; i < n; i++ ) {
			t->r[i] = r[i];
		}
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	if ( w == NULL ) {
		er = E_ID;
		if ( t != NULL ) Kfree(t);
	} else {
		knl_wm_press_set(w, t);
	}
	tk_unl_mtx(knl_wm_mtxid);
	return er;
}

/*
 * Without the lock, so nothing is followed that a window's closing frees:
 * a window with a shape covers all of its outer rectangle here. That errs
 * on the side of the touch waiting to be known, as anywhere else. The
 * tables of pointers and the windows themselves stay once made, and a
 * window's places stay while this is inside (wm_press_in).
 */
EXPORT BOOL knl_wm_press_now( INT x, INT y )
{
	CONST WMWIN	*w, *top = NULL;
	CONST PRESSTBL	*p;
	INT		cap, i, wx, wy, z, top_z = 0;
	BOOL		in = FALSE;

	if ( !knl_wm_up || wm_press_n == 0 ) {
		return FALSE;
	}
	cap = knl_wm_wcap;
	__sync_synchronize();
	for ( i = 0; i < cap; i++ ) {
		w = knl_wm_wtbl[i];
		if ( !w->used || !SHOWN(w) ) {
			continue;
		}
		if ( knl_wm_msg_over(w, x, y) ) {
			continue;
		}
		z = w->z;
		if ( x >= w->outer.left && x < w->outer.right && y >= w->outer.top && y < w->outer.bottom
		  && ( top == NULL || z < top_z ) ) {
			top = w;
			top_z = z;
		}
	}
	if ( top == NULL || x < top->work.left || x >= top->work.right
	  || y < top->work.top || y >= top->work.bottom ) {
		return FALSE;
	}
	wx = x - top->work.left;
	wy = y - top->work.top;
	__atomic_fetch_add(&wm_press_in, 1, __ATOMIC_SEQ_CST);
	p = __atomic_load_n(&top->press, __ATOMIC_SEQ_CST);
	for ( i = 0; p != NULL && i < p->n; i++ ) {
		if ( wx >= p->r[i].left && wx < p->r[i].right && wy >= p->r[i].top && wy < p->r[i].bottom ) {
			in = TRUE;
			break;
		}
	}
	__atomic_fetch_sub(&wm_press_in, 1, __ATOMIC_SEQ_CST);
	return in;
}

/* ---------------------------------------------------------------- events */

/*
 * Which window covers a place on the screen: the one nearest the viewer
 * whose outer rectangle contains it. Walking forwards through the order
 * finds that one first.
 */
EXPORT INT wm_at( INT x, INT y )
{
	WMWIN	*w;
	INT	z, found = 0;

	if ( !knl_wm_up ) {
		return 0;
	}
	knl_wm_lk();
	for ( z = 0; z < knl_wm_nopen; z++ ) {
		w = knl_wm_win_at_z(z);
		if ( w == NULL || !SHOWN(w) ) {
			continue;
		}
		if ( knl_wm_msg_over(w, x, y) ) {
			continue;		/* the message line is over it */
		}
		if ( x >= w->outer.left && x < w->outer.right
		  && y >= w->outer.top && y < w->outer.bottom && knl_wm_in_shape(w, x, y) ) {
			found = w->wid;
			break;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);

	return found;
}

/* Whether (x, y) is on an input aid, which the message line is not over */
LOCAL BOOL aid_at( INT x, INT y )
{
	WMWIN	*w;
	INT	wid = wm_at(x, y);
	BOOL	aid;

	if ( wid <= 0 ) {
		return FALSE;
	}
	knl_wm_lk();
	w = knl_wm_win_of(wid);
	aid = (BOOL)( w != NULL && IS_AID(w) );
	tk_unl_mtx(knl_wm_mtxid);
	return aid;
}

/*
 * Which window a finger's press at (x, y) is for, its handles reaching
 * slop farther: the one nearest the viewer that covers the place, or
 * whose corner that sizes it (WM_GRIP_CORNER) the place is within slop
 * outside of. A window's corner reached so is before the windows behind
 * it, as its frame is; a window in front of it covering the place is
 * before it.
 */
LOCAL INT at_reach( INT x, INT y, INT slop )
{
	WMWIN	*w;
	INT	z, found = 0;

	knl_wm_lk();
	for ( z = 0; z < knl_wm_nopen; z++ ) {
		w = knl_wm_win_at_z(z);
		if ( w == NULL || !SHOWN(w) ) {
			continue;
		}
		if ( knl_wm_msg_over(w, x, y) ) {
			continue;
		}
		if ( x >= w->outer.left && x < w->outer.right
		  && y >= w->outer.top && y < w->outer.bottom && knl_wm_in_shape(w, x, y) ) {
			found = w->wid;
			break;
		}
		if ( ( w->attr & WM_ATTR_RESIZE ) != 0 && ( w->attr & WM_ATTR_POPUP ) == 0
		  && ( w->attr & ( WM_ATTR_FRAME | WM_ATTR_TITLE ) ) != 0
		  && x > w->outer.right - WM_GRIP_CORNER && x < w->outer.right + slop
		  && y > w->outer.bottom - WM_GRIP_CORNER && y < w->outer.bottom + slop ) {
			found = w->wid;
			break;
		}
	}
	tk_unl_mtx(knl_wm_mtxid);

	return found;
}

/* Presses of buttons and keys, modifiers aside: never 0, which is no ticket */
LOCAL UINT	act_seq = 1;
LOCAL UD	act_when;		/* the press counted last: read, then handed on, it is one */
LOCAL UD	act_ms;			/* when it was read */

LOCAL UD act_now( void )
{
	SYSTIM	t;

	if ( tk_get_otm(&t) < E_OK ) {
		return 0;
	}
	return ( (UD)(UW)t.hi << 32 ) | (UD)t.lo;
}

LOCAL void act_press( UD when )
{
	if ( when != act_when ) {
		act_when = when;
		act_seq++;
		if ( act_seq == 0 ) act_seq = 1;
		act_ms = act_now();
	}
}

EXPORT UINT wm_act_ticket( void )
{
	return act_seq;
}

EXPORT UW wm_act_age( void )
{
	UD	d = act_now() - act_ms;

	return ( d > 0xFFFFFFFFUL ) ? 0xFFFFFFFFU : (UW)d;
}

/*
 * A press that came after the ticket's ends it as well while it still
 * waits to be read: the reader may be late (the desktop's loop held up
 * for a while), and a key typed before the window came is the person
 * going on, however late it is read.
 */
EXPORT BOOL wm_act_good( UINT ticket )
{
	return (BOOL)( ticket != 0 && ticket == act_seq && wm_act_age() < WM_ACT_MS
		       && !ts_hid_press_waiting() );
}

/*
 * The last press read and where the pointer was at the last event of
 * the pointer read, on the screen: what a menu or a pop-up's list opened
 * by that press measures its release against (wm_click_*)
 */
LOCAL UD	lp_when = 0;
LOCAL UINT	lp_code = 0;
LOCAL INT	lp_x = 0, lp_y = 0;
LOCAL INT	lr_x = 0, lr_y = 0;

#define CLICK_SLOP	8		/* pixels the pointer may move in a click */

/*
 * The opening press: its button as its notice says it, and where it went
 * down when it is the last press read from the input (a press handed in
 * directly, as the tests hand one, has no place, and is followed by time
 * and by what its list says of it)
 */
#define PRESS_KEPT	8

LOCAL UD	ps_when[PRESS_KEPT];
LOCAL UINT	ps_code[PRESS_KEPT];
LOCAL INT	ps_next = 0;

EXPORT void knl_wm_press_seen( UD when, UINT code )
{
	INT	i;

	for ( i = 0; i < PRESS_KEPT; i++ ) {
		if ( ps_when[i] == when && ps_code[i] == code ) {
			return;			/* read, then handed on: one press */
		}
	}
	ps_when[ps_next] = when;
	ps_code[ps_next] = code;
	ps_next = ( ps_next + 1 ) % PRESS_KEPT;
}

/*
 * The presses of a finger read lately: when each was made and the view
 * pixels in 100 mm of the screen it touched, for wm_hit_slop. Only a
 * finger's are kept; a press not among them is a mouse's, a pen's or
 * one put in.
 */
LOCAL UD	tp_when[PRESS_KEPT];
LOCAL INT	tp_px[PRESS_KEPT];
LOCAL INT	tp_next = 0;

#define TCH_HIT_MM10	40		/* a handle a finger reaches 4 mm farther, unless set */

EXPORT void knl_wm_touch_note( UD when )
{
	INT	px = 0, i;

	if ( !knl_hid_taken_touch(&px) || px <= 0 || when == 0 ) {
		return;
	}
	for ( i = 0; i < PRESS_KEPT; i++ ) {
		if ( tp_when[i] == when ) {
			tp_px[i] = px;
			return;
		}
	}
	tp_when[tp_next] = when;
	tp_px[tp_next] = px;
	tp_next = ( tp_next + 1 ) % PRESS_KEPT;
}

EXPORT INT wm_hit_slop( UD when )
{
	INT	i;

	if ( when == 0 || wm_num(LK_TCH_ON, 1) == 0 ) {
		return 0;
	}
	for ( i = 0; i < PRESS_KEPT; i++ ) {
		if ( tp_when[i] == when && tp_px[i] > 0 ) {
			return (INT)( (D)wm_num(LK_TCH_HIT, TCH_HIT_MM10) * tp_px[i] / 1000 );
		}
	}
	return 0;
}

EXPORT void wm_click_begin( T_WMCLICK *c, UD when, UINT code )
{
	INT	i;

	knl_memset(c, 0, sizeof(*c));
	c->when = when;
	if ( code == WM_CK_FIND ) {
		for ( i = 0; i < PRESS_KEPT; i++ ) {
			if ( when != 0 && ps_when[i] == when ) {
				code = ps_code[i];
			}
		}
		if ( code == WM_CK_FIND ) {
			return;			/* no press known: nothing to follow */
		}
	}
	c->live = TRUE;
	c->code = code;
	if ( lp_when == when && lp_code == code ) {
		c->x = lp_x;
		c->y = lp_y;
		c->placed = TRUE;
	}
}

EXPORT INT wm_click_take( T_WMCLICK *c, CONST T_WMEV *ev )
{
	UD	gap = (UD)wm_num(WM_LOOK_DBLTIME, 400) * 1000000U;
	UINT	bit;

	if ( ev->type != HID_EV_MOVE && ev->type != HID_EV_BTN_DOWN && ev->type != HID_EV_BTN_UP ) {
		return WM_CK_PASS;
	}
	if ( c->placed && c->live
	  && ( lr_x - c->x > CLICK_SLOP || c->x - lr_x > CLICK_SLOP
	    || lr_y - c->y > CLICK_SLOP || c->y - lr_y > CLICK_SLOP ) ) {
		c->moved = TRUE;
	}
	if ( ev->type == HID_EV_MOVE || ev->code >= 32 ) {
		return WM_CK_PASS;
	}
	bit = 1U << ev->code;
	if ( ev->type == HID_EV_BTN_UP && ( c->eaten & bit ) != 0 ) {
		c->eaten &= ~bit;
		return WM_CK_EAT;		/* the release of a press not passed on */
	}
	if ( !c->live ) {
		return WM_CK_PASS;
	}
	if ( ev->code != c->code ) {
		/* another button while the opening one is held: not the menu's */
		if ( ev->type == HID_EV_BTN_DOWN ) {
			c->eaten |= bit;
		}
		return WM_CK_EAT;
	}
	if ( ev->type == HID_EV_BTN_DOWN ) {
		c->live = FALSE;		/* pressed again: let go unseen, and over */
		return WM_CK_PASS;
	}
	c->live = FALSE;
	/*
	 * A click only while the pointer has not moved: carried farther than
	 * a click allows, or onto another row of a list (moved, set by the
	 * list), it is let go where it is however soon
	 */
	if ( !c->moved && ( ev->when < c->when || ev->when - c->when < gap || c->placed ) ) {
		return WM_CK_KEPT;
	}
	return WM_CK_PASS;
}

/*
 * Address one thing that happened to a window. A key goes to whoever
 * has the input; anything with a place goes to the window under that
 * place, whatever has the input. The place is then measured from that
 * window's work area, because that is what its program draws in.
 *
 * Shift+Pause never comes here: the input layer hands it to 強制終了
 * as the keyboard reports it (fquit.c, design 5.5.1). The input's task
 * reads here (wminput.c), and gives what it read to whoever reads that
 * window's input.
 *
 * Nothing here changes the order. Pressing a button does not bring a
 * window forward: the press is carried, and coming forward is something
 * a program asks for when it decides to.
 */
/* The key that types a letter in the latin layout in use; was when none does */
LOCAL UINT key_of_letter( UB letter, UINT was )
{
	UINT	c;

	for ( c = 0x04; c <= 0x38; c++ ) {
		if ( wm_key_char(c, 0) == letter ) {
			return c;
		}
	}
	return was;
}

EXPORT BOOL knl_wm_ready( void )
{
	return knl_wm_up;
}

EXPORT ER knl_wm_take_input( T_WMEV *ev, TMO tmout )
{
	T_HIDEV	h;
	WMWIN	*w;
	ER	er;

	if ( ev == NULL ) {
		return E_PAR;
	}
	if ( !knl_wm_up ) {
		return E_NOEXS;
	}
again:
	/* a row waiting for its list: not waited past when it is due */
	{
		INT	left = knl_menu_wait(), blink = knl_pn_wait();

		if ( blink >= 0 && ( left < 0 || blink < left ) ) {
			left = blink;			/* a caret's blink is due */
		}
		if ( left >= 0 && ( tmout == TMO_FEVR || tmout > left ) ) {
			tmout = ( left > 0 ) ? left : 1;
		}
	}
	knl_wm_input_waiting(TRUE);		/* waiting for a person is not being stuck */
	er = ts_hid_read(&h, tmout);
	knl_wm_input_waiting(FALSE);
	/*
	 * A press counted as soon as it is taken from the input layer, before
	 * anything else is done: until then it is seen waiting there
	 * (ts_hid_press_waiting), and a window opening meanwhile does not take
	 * the keys on a ticket it has ended (wm_act_good)
	 */
	if ( er >= E_OK && ( h.type == HID_EV_BTN_DOWN || ( h.type == HID_EV_KEY_DOWN && h.code < 0xE0 ) ) ) {
		act_press(h.when);
	}
	knl_msg_tick();
	knl_menu_tick();	/* a row stayed on: its list opens */
	knl_pn_tick();		/* the caret of a panel's box blinks */
	if ( er < E_OK ) {
		return er;
	}
	if ( h.type == HID_EV_BTN_DOWN ) {
		knl_wm_touch_note(h.when);
		if ( knl_wm_full_front() == NULL && !aid_at(h.x, h.y) ) knl_msg_press(h.x, h.y);
		knl_wm_press_seen(h.when, h.code);
		lp_when = h.when;
		lp_code = h.code;
		lp_x = h.x;
		lp_y = h.y;
	}
	if ( h.type == HID_EV_MOVE || h.type == HID_EV_BTN_DOWN || h.type == HID_EV_BTN_UP ) {
		lr_x = h.x;
		lr_y = h.y;
	}
	/* every key as it came, to the screen keyboards that asked (OB_N_KEYSEEN) */
	if ( h.type == HID_EV_KEY_DOWN || h.type == HID_EV_KEY_UP ) {
		T_WMEV	seen;

		knl_memset(&seen, 0, sizeof(seen));
		seen.type = h.type;
		seen.code = h.code;
		seen.mods = h.mods;
		seen.when = h.when;
		knl_wmobj_key_seen(&seen);
	}
	/*
	 * The volume keys are the system's: the whole's volume a step up
	 * or down at each press, and at each repeat while one is held, as
	 * any key repeats; the mute key turns the mute over. They go to no
	 * window.
	 */
	if ( ( h.type == HID_EV_KEY_DOWN || h.type == HID_EV_KEY_UP )
	  && ( h.code == HID_KEY_VOLUP || h.code == HID_KEY_VOLDOWN || h.code == HID_KEY_MUTE ) ) {
		if ( h.type == HID_EV_KEY_DOWN ) {
			(void)knl_wm_volume_key(h.code);
		}
		goto again;
	}
	/* the clicks a person asked for (ユーザ環境設定〈音属性〉) */
	if ( ( h.type == HID_EV_KEY_DOWN && h.code < 0xE0 && wm_num(LK_CLK_KEY, 0) != 0 )
	  || ( h.type == HID_EV_BTN_DOWN && wm_num(LK_CLK_BTN, 0) != 0 ) ) {
		(void)wm_beep(WM_BEEP_PRESS);
	} else if ( h.type == HID_EV_BTN_UP && wm_num(LK_CLK_BTN, 0) != 0 ) {
		(void)wm_beep(WM_BEEP_RELEASE);
	}
	/*
	 * The edit menus' keys laid out as Windows lays them (〈キー操作〉):
	 * Ctrl+V takes from the tray as Ctrl+Z does, Ctrl+X puts in it as
	 * Ctrl+V does, Ctrl+Z moves from it as Ctrl+X does. Ctrl+C is the
	 * same both ways.
	 */
	if ( ( h.type == HID_EV_KEY_DOWN || h.type == HID_EV_KEY_UP )
	  && ( h.mods & ( HID_MOD_LCTRL | HID_MOD_RCTRL ) ) != 0 && wm_num(LK_EDITKEYS, 0) != 0 ) {
		/* by the letters the keys type, as the commands are taken (wm_key_cmd) */
		switch ( wm_key_cmd(h.code) ) {
		case 0x19:	h.code = key_of_letter('z', h.code);	break;	/* V as Z */
		case 0x1B:	h.code = key_of_letter('v', h.code);	break;	/* X as V */
		case 0x1D:	h.code = key_of_letter('x', h.code);	break;	/* Z as X */
		default:	break;
		}
	}
	ev->type = h.type;
	ev->code = h.code;
	ev->mods = h.mods;
	ev->when = h.when;
	ev->x = h.x;
	ev->y = h.y;
	ev->dz = h.dz;

	if ( h.type == HID_EV_KEY_DOWN || h.type == HID_EV_KEY_UP ) {
		ev->wid = knl_wm_focused_gated();
		if ( h.code < KEYS_HELD ) {
			if ( h.type == HID_EV_KEY_UP ) {
				__atomic_store_n(&knl_wm_key_to[h.code], 0, __ATOMIC_RELEASE);
			} else if ( ev->wid > 0 ) {
				__atomic_store_n(&knl_wm_key_to[h.code], ev->wid, __ATOMIC_RELEASE);
			}
		}
	} else {
		INT	slop = ( h.type == HID_EV_BTN_DOWN && h.code == 0 ) ? wm_hit_slop(h.when) : 0;

		/* a finger's press: a window's corner is reached farther (wm_hit_slop) */
		ev->wid = ( slop > 0 ) ? at_reach(h.x, h.y, slop) : wm_at(h.x, h.y);
		/*
		 * The second button anywhere is the menu, and the menu is the
		 * active window's: a press of it on the ground, where no window
		 * is, goes to that window as if made at the same place of the
		 * screen, outside its work area.
		 */
		if ( ev->wid == 0 && h.code == 1
		  && ( h.type == HID_EV_BTN_DOWN || h.type == HID_EV_BTN_UP ) ) {
			ev->wid = knl_wm_focused_gated();
			if ( ev->wid == 0 ) {
				/* no window has the input: the one in front answers */
				knl_wm_lk();
				ev->wid = knl_wm_front_window(0);
				tk_unl_mtx(knl_wm_mtxid);
			}
		}
	}

	if ( ev->wid != 0 ) {
		knl_wm_lk();
		w = knl_wm_win_of(ev->wid);
		if ( w != NULL ) {
			ev->x -= w->work.left;
			ev->y -= w->work.top;
		}
		tk_unl_mtx(knl_wm_mtxid);
	}
	/* Ctrl+Tab: the keys to the next window of the group in front, a panel of its own (wminput.c) */
	if ( knl_wm_pane_key(ev) ) {
		goto again;
	}
	/* while a pop-up's list is open, every input is the list's and goes no further */
	if ( knl_pn_list_event(ev) ) {
		goto again;
	}
	/*
	 * The input mode worked here, in the keys' order: the notice of
	 * this key and of each key after it carries the mode as it then
	 * stands (msgline.c).
	 */
	if ( h.type == HID_EV_KEY_DOWN ) {
		(void)knl_msg_mode_key(h.code, h.mods);
	}
	/* a press, wherever it goes, to the programs that count a turn from it (OB_E_PRESSED) */
	knl_wmobj_press_seen(ev);
	/* to whoever asked to be told; a press on the ground too, which puts
	   a program's menu away */
	knl_wmobj_event(ev);

	return E_OK;
}
