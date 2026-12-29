/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_wm.c
 *	The windows, the menus, かな漢字変換, the look, the key layouts and
 *	the tray (class 9: wm_, mn_, kc_, km_, tr_) as a process calls them.
 *	What it hands by pointer is made sure of (user_ok) and copied
 *	through the kernel's own memory; a window is reached by a key that
 *	may write it. The table is given to the gateway (sysman/svc_gate.h)
 *	as the windows start.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <ts/svc.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/dp.h>
#include <ts/wm.h>
#include <ts/mn.h>
#include <ts/kconv.h>
#include <ts/hid.h>
#include <ts/bytes.h>
#include <ts/conf.h>
#include <ts/tray.h>
#include <ts/keymap.h>
#include <ts/sysdef.h>
#include "obj/obj.h"
#include "../wm/wmlayer.h"
#include "svc_int.h"
#include "svclayer.h"

#define F(fn)	((FP)(fn))

/*
 * An object a call of 〈機能〉 the caller took grants it (10.11.4): its
 * window, that window's content and queue of requests, the window of a
 * call still waiting for the caller to take it, and the caller's own
 * windows made under a window lent it (ob_cre_obj with "sub"), which it
 * opens to draw in. NULL: whether it holds any such call.
 */
EXPORT BOOL knl_svc_wm_granted( CONST TS_UUID *uuid )
{
	T_WMWIN	w;
	TS_UUID	pu;
	INT	wid;

	if ( knl_wmfunc_granted(uuid, WM_FN_GRANT_ALL | WM_FN_GRANT_TAKE) ) {
		return TRUE;
	}
	if ( uuid == NULL || ( wid = wm_obj_wid(uuid) ) <= 0 || wm_obj_maker(wid) != ts_get_pid()
	  || wm_ref(wid, &w) < E_OK || w.parent <= 0 || wm_obj_uuid(w.parent, &pu) < E_OK ) {
		return FALSE;
	}
	return knl_wmfunc_granted(&pu, WM_FN_GRANT_SUB);
}

/*
 * A string of the process's ending at its nought or (stop) at a line's
 * end, as long as it is: copied in, allocated (*p_out, to be Kfree'd),
 * and its bytes answered; E_MACV when it cannot be read, E_NOMEM.
 */
LOCAL INT user_str_all( CONST UB *src, BOOL stop, UB **p_out )
{
	INT	n = 0;
	UB	c, *d;

	for ( ;; ) {
		if ( ( n == 0 || ( ( (UBINT)( src + n ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + n, 1, FALSE) ) {
			return E_MACV;
		}
		c = UACCESS(src[n]);
		if ( c == 0 || ( stop && c == '\n' ) ) {
			break;
		}
		if ( n == 0x7FFFFFFE ) {
			return E_PAR;
		}
		n++;
	}
	d = (UB *)Kmalloc((SZ)n + 1);
	if ( d == NULL ) {
		return E_NOMEM;
	}
	if ( n > 0 ) knl_ua_get(d, src, (SZ)n);
	d[n] = 0;
	*p_out = d;
	return n;
}

/* An item's code of the process's: whole, never longer than MN_CODE_MAX - 1 (E_PAR) */
LOCAL ER user_code( CONST UB *src, UB *dst )
{
	INT	i;

	for ( i = 0; i < MN_CODE_MAX; i++ ) {
		if ( ( i == 0 || ( ( (UBINT)( src + i ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + i, 1, FALSE) ) {
			return E_MACV;
		}
		dst[i] = UACCESS(src[i]);
		if ( dst[i] == 0 ) {
			return E_OK;
		}
	}
	return E_PAR;
}

/* What was drawn in a window, shown: the rectangle of its work area, or all of it */
/*
 * Parts of a panel the key may write, copied whole after its last ones
 * (wm_panel_clone, include/ts/uapp.h): map[k] the number of the copy of
 * part first + k. The map is the caller's, n of them.
 */
LOCAL INT svc_wm_panel_clone( ID key, INT first, INT n, INT *map )
{
	TS_UUID	u;
	INT	*m, res;
	ER	er;

	if ( n <= 0 || (SZ)n > (SZ)( 0x7FFFFFFF / sizeof(INT) ) ) {
		return E_PAR;
	}
	if ( !user_ok(map, (SZ)n * (SZ)sizeof(INT), TRUE) ) {
		return E_MACV;
	}
	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);
	if ( er < E_OK ) {
		return er;
	}
	m = (INT *)Kmalloc((SZ)n * (SZ)sizeof(INT));
	if ( m == NULL ) {
		return E_NOMEM;
	}
	res = wm_obj_panel_clone(&u, first, n, m);
	if ( res >= 0 ) {
		knl_ua_put(map, m, (SZ)n * (SZ)sizeof(INT));
	}
	Kfree(m);
	return res;
}

LOCAL ER svc_wm_obj_flush( ID key, CONST T_DPRECT *r )
{
	TS_UUID		u;
	T_DPRECT	k;
	T_WMWIN		w;
	INT		wid;
	ER		er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	if ( r != NULL ) {
		if ( user_rect(r, &k) < E_OK ) return E_MACV;
	} else if ( wm_ref(wid, &w) >= E_OK ) {
		k.left = 0;
		k.top = 0;
		k.right = w.work.right - w.work.left;
		k.bottom = w.work.bottom - w.work.top;
	} else {
		return E_OBJ;
	}
	(void)wm_damage(wid, &k);
	wm_mark_drawn(wid);
	return wm_update();
}

/*
 * A surface the process draws its window's work area in, mapped into the
 * process (wm_surf_get); from a key that may write the window
 */
LOCAL ER svc_wm_obj_surf( ID key, T_WMSURF *s )
{
	TS_UUID		u;
	T_WMSURF	k;
	ID		pid = ts_get_pid();
	INT		wid;
	ER		er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	if ( pid <= 0 ) return E_OBJ;
	if ( !user_ok(s, sizeof(*s), TRUE) ) return E_MACV;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_surf_get(wid, pid, &k);
	if ( er >= E_OK ) knl_ua_put(s, &k, sizeof(k));
	return er;
}

/* Rectangles of the work area drawn in the surface, put in the window and shown */
LOCAL ER svc_wm_obj_put( ID key, CONST T_DPRECT *r, INT n )
{
	TS_UUID		u;
	T_DPRECT	k[WM_PUT_MAX];
	ID		pid = ts_get_pid();
	INT		wid;
	ER		er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	if ( pid <= 0 ) return E_OBJ;
	if ( n <= 0 || n > WM_PUT_MAX ) return E_PAR;
	if ( !user_ok(r, (SZ)n * (SZ)sizeof(T_DPRECT), FALSE) ) return E_MACV;
	knl_ua_get(k, r, (SZ)n * (SZ)sizeof(T_DPRECT));
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_surf_put(wid, pid, k, n);
	if ( er < E_OK ) return er;
	return wm_update();
}

LOCAL UB svc_wm_key_char( UINT code, UINT mods )
{
	return wm_key_char(code, mods);
}

/*
 * Menus for a process. A menu is the process's that made it (the menu
 * keeps it, knl_mn_owner); one whose process has ended is let go of when
 * the next is made.
 */
LOCAL BOOL mn_mine( ID mid )
{
	ID	pid = knl_mn_owner(mid);

	return (BOOL)( pid > 0 && pid == ts_get_pid() );
}

LOCAL BOOL mn_prc_gone( ID pid )
{
	T_RPRC	r;

	return (BOOL)( ts_ref_prc(pid, &r) < E_OK );
}

LOCAL ER svc_mn_cre_men( CONST TS_UUID *def, ID *p_mid )
{
	TS_UUID	d;
	ID	mid;
	ER	er;

	if ( !user_ok(def, sizeof(*def), FALSE) || !user_ok(p_mid, sizeof(*p_mid), TRUE) ) {
		return E_MACV;
	}
	knl_mn_reap(mn_prc_gone);		/* those whose process has gone */
	knl_ua_get(&d, def, sizeof(d));
	er = mn_cre_men(&d, &mid);
	if ( er < E_OK ) {
		return er;
	}
	knl_mn_set_owner(mid, ts_get_pid());
	knl_ua_put(p_mid, &mid, sizeof(mid));
	return E_OK;
}

LOCAL ER svc_mn_del_men( ID mid )
{
	if ( !mn_mine(mid) ) return E_ID;
	return mn_del_men(mid);
}

/* A definition named by the process, or none */
LOCAL ER user_def( CONST TS_UUID *def, TS_UUID *out, CONST TS_UUID **p )
{
	*p = NULL;
	if ( def != NULL ) {
		if ( !user_ok(def, sizeof(*def), FALSE) ) return E_MACV;
		knl_ua_get(out, def, sizeof(*out));
		*p = out;
	}
	return E_OK;
}

LOCAL INT svc_mn_chg_atr( ID mid, CONST TS_UUID *def, CONST char *code, UINT atr )
{
	TS_UUID		d;
	CONST TS_UUID	*pd;
	UB		c[MN_CODE_MAX];
	ER		er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( user_def(def, &d, &pd) < E_OK ) return E_MACV;
	er = user_code((CONST UB *)code, c);
	if ( er < E_OK ) return er;
	return mn_chg_atr(mid, pd, (CONST char *)c, atr);
}

/*
 * The labels of a list: n of them stride bytes apart, or (stride 0) one
 * after another each ending in its nought, as long as each is
 */
LOCAL ER svc_mn_set_lst( ID mid, CONST TS_UUID *def, CONST char *code,
			 CONST UB *labels, INT stride, INT n )
{
	TS_UUID		d;
	CONST TS_UUID	*pd;
	UB		c[MN_CODE_MAX], *l = NULL;
	SZ		size;
	INT		k;
	ER		er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( n < 0 || stride < 0 ) return E_PAR;
	if ( user_def(def, &d, &pd) < E_OK ) return E_MACV;
	er = user_code((CONST UB *)code, c);
	if ( er < E_OK ) return er;
	if ( stride > 0 ) {
		if ( (SZ)stride * n > (SZ)0x7FFFFFFF ) return E_PAR;
		size = (SZ)stride * n;
		if ( n > 0 && !user_ok(labels, size, FALSE) ) return E_MACV;
		l = (UB *)Kmalloc(( size > 0 ) ? size : 1);
		if ( l == NULL ) return E_NOMEM;
		if ( n > 0 ) knl_ua_get(l, labels, size);
	} else {
		/* each label measured and copied in turn, into one block that grows */
		CONST UB *s = labels;
		SZ	at = 0, room = 0;

		for ( k = 0; k < n; k++ ) {
			UB	*one, *g;
			INT	len = user_str_all(s, FALSE, &one);

			if ( len < 0 ) {
				if ( l != NULL ) Kfree(l);
				return (ER)len;
			}
			if ( at + len + 1 > room ) {
				room = ( at + len + 1 ) * 2;
				g = (UB *)Kmalloc(room);
				if ( g == NULL ) {
					Kfree(one);
					if ( l != NULL ) Kfree(l);
					return E_NOMEM;
				}
				if ( l != NULL ) {
					knl_memcpy(g, l, at);
					Kfree(l);
				}
				l = g;
			}
			knl_memcpy(l + at, one, (SZ)len + 1);
			Kfree(one);
			at += (SZ)len + 1;
			s += len + 1;
		}
		if ( l == NULL ) {
			l = (UB *)Kmalloc(1);
			if ( l == NULL ) return E_NOMEM;
		}
	}
	er = mn_set_lst(mid, pd, (CONST char *)c, l, stride, n);
	Kfree(l);
	return er;
}

LOCAL ER svc_mn_chg_idx( ID mid, CONST TS_UUID *def, CONST char *code, INT index, UINT atr )
{
	TS_UUID		d;
	CONST TS_UUID	*pd;
	UB		c[MN_CODE_MAX];
	ER		er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( user_def(def, &d, &pd) < E_OK ) return E_MACV;
	er = user_code((CONST UB *)code, c);
	if ( er < E_OK ) return er;
	return mn_chg_idx(mid, pd, (CONST char *)c, index, atr);
}

/* Shown on the process's window and waited for; what was chosen */
LOCAL ER svc_mn_pop_men( ID mid, ID wkey, INT x, INT y, UD when, T_MNSEL *sel )
{
	T_MNSEL	s;
	TS_UUID	u;
	INT	wid, pid, cmd;
	ER	er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( !user_ok(sel, sizeof(*sel), TRUE) ) return E_MACV;
	er = knl_ob_key_uuid(wkey, OB_OP_WRITE, &u);
	if ( er < E_OK ) return er;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	mn_winlist_fill(mid);			/* ウインドウ, when the menu has it */
	mn_tail_fill(mid, wid);			/* 機能, 小物 and 実行 */
	pid = mn_opn_men(mid, wid, x, y);
	if ( pid < 0 ) return (ER)pid;
	wm_panel_draw(pid);
	wm_update();
	cmd = knl_wmobj_menu_run(pid, when);
	wm_panel_close(pid);
	wm_update();
	if ( cmd <= 0 ) {
		return ( cmd < 0 ) ? (ER)cmd : E_NOEXS;
	}
	er = mn_get_sel(mid, cmd, &s);
	if ( er >= E_OK && ( mn_winlist_do(&s) || mn_tail_do(&s, wid) ) ) {
		return E_NOEXS;			/* the system's: nothing for the program to do */
	}
	if ( er >= E_OK ) {
		knl_ua_put(sel, &s, sizeof(s));
	}
	return er;
}

/*
 * かな漢字変換 for a process: a session of the converter that is the
 * process's, keys given as the keyboard gives them and turned into the
 * converter's in the input mode each key came in. A session whose
 * process has ended is closed when the next is opened. The converter
 * learns for the person at the machine and offers what they learnt and
 * registered: a process of a session behind (knl_ses_at_front) is
 * answered E_BUSY until its session is the active one again, so that it
 * neither reads the candidates made from another person's learning nor
 * teaches it its own input (design 8.7.8).
 */
/*
 * As many sessions as the processes open: each made once and kept for the
 * next (its place does not move), in a table that doubles when it is
 * full, the one before left in place, so that kc_slot reads it without
 * the lock. Opening and closing are under kc_mtx.
 */
typedef struct {
	ID	owner;
	TS_UUID	prc;			/* the owner's process object: another process given the same number is not it */
	INT	kid;
	INT	roman;			/* how its letters were last typed: 1 romaji, 0 kana, -1 not yet */
} KCSLOT;

LOCAL KCSLOT	**volatile kc_tab = NULL;
LOCAL volatile INT kc_n = 0;
LOCAL INT	kc_cap = 0;
LOCAL ID	kc_mtx = 0;

LOCAL BOOL kc_lock( void )
{
	if ( kc_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( id <= 0 ) return FALSE;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&kc_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	return (BOOL)( tk_loc_mtx(kc_mtx, TMO_FEVR) >= E_OK );
}

/* The caller's process object, zero for one made before there was a clock */
LOCAL void kc_prc_of( ID pid, TS_UUID *u )
{
	knl_memset(u, 0, sizeof(*u));
	if ( pid > 0 && knl_prc_uuid(pid, u, NULL) < E_OK ) {
		knl_memset(u, 0, sizeof(*u));
	}
}

LOCAL INT kc_slot( INT kid )
{
	INT	i, n = kc_n;
	KCSLOT	**t = kc_tab;
	ID	pid = ts_get_pid();
	TS_UUID	me;

	if ( kid <= 0 ) return -1;
	kc_prc_of(pid, &me);
	for ( i = 0; t != NULL && i < n; i++ ) {
		if ( t[i]->owner == pid && t[i]->kid == kid && ts_uuid_same(&t[i]->prc, &me) ) return i;
	}
	return -1;
}

/* The caller converts only while its session is the active one, or it is the system's */
LOCAL ER kc_front( void )
{
	return knl_ses_at_front(ts_get_pid()) ? E_OK : E_BUSY;
}

/* A slot not in use, one more made when every one is: NULL without memory. Under kc_mtx. */
LOCAL KCSLOT *kc_free_slot( void )
{
	KCSLOT	**t = kc_tab, *e;
	T_RPRC	r;
	INT	i, cap = kc_cap;

	for ( i = 0; i < kc_n; i++ ) {
		TS_UUID	now;

		e = kc_tab[i];
		if ( e->owner > 0 ) kc_prc_of(e->owner, &now);
		if ( e->owner > 0 && ( ts_ref_prc(e->owner, &r) < E_OK || !ts_uuid_same(&e->prc, &now) ) ) {
			kc_close(e->kid);		/* its process has gone, its number perhaps another's now */
			e->owner = 0;
		}
		if ( e->owner == 0 ) return e;
	}
	if ( kc_n >= kc_cap ) {
		cap = ( kc_cap > 0 ) ? kc_cap * 2 : 16;
		t = (KCSLOT **)Kcalloc((SZ)cap, sizeof(KCSLOT *));
		if ( t == NULL ) return NULL;
		for ( i = 0; i < kc_n; i++ ) t[i] = kc_tab[i];
	}
	e = (KCSLOT *)Kcalloc(1, sizeof(KCSLOT));
	if ( e == NULL ) {
		if ( t != kc_tab ) Kfree(t);
		return NULL;
	}
	t[kc_n] = e;
	kc_tab = t;
	kc_cap = cap;
	kc_n++;
	return e;
}

LOCAL INT svc_kc_open( void )
{
	KCSLOT	*e;
	INT	kid;

	if ( !kc_lock() ) return E_SYS;
	e = kc_free_slot();
	if ( e == NULL ) {
		tk_unl_mtx(kc_mtx);
		return E_NOMEM;
	}
	kid = kc_open();
	if ( kid <= 0 ) {
		tk_unl_mtx(kc_mtx);
		return ( kid < 0 ) ? kid : E_LIMIT;
	}
	e->kid = kid;
	e->roman = -1;
	kc_prc_of(ts_get_pid(), &e->prc);
	e->owner = ts_get_pid();
	tk_unl_mtx(kc_mtx);
	return kid;
}

/* Under kc_mtx, as opening is: a slot given back is not taken by an opening between the two */
LOCAL ER svc_kc_close( INT kid )
{
	INT	i;

	if ( !kc_lock() ) return E_SYS;
	i = kc_slot(kid);
	if ( i < 0 ) {
		tk_unl_mtx(kc_mtx);
		return E_ID;
	}
	kc_close(kid);
	kc_tab[i]->owner = 0;
	tk_unl_mtx(kc_mtx);
	return E_OK;
}

LOCAL UINT svc_kc_mode( void )
{
	return wm_msg_get_mode();
}

/* The composition, handed back to the process when the call has made it */
LOCAL INT kc_answer( INT r, CONST T_KCOUT *o, T_KCOUT *out )
{
	if ( r >= 0 && r != KC_NOTMINE ) {
		knl_ua_put(out, o, sizeof(T_KCOUT));
	}
	return r;
}

/*
 * A key as the keyboard gave it, in the input mode it came in (T_OBNTM
 * imode: the mode once the key was worked, in the keys' order). In 日本語
 * a key that is not a letter is the converter's while it is composing,
 * and a letter always: romaji as the letter, kana keys as the kana on
 * the key. In 英語 no key is the converter's. The mode is the caller's,
 * never the one the message line shows now: a mode key pressed after
 * this key may have changed that already.
 */
LOCAL INT svc_kc_hid_key( INT kid, UINT key, UINT mods, UINT mode, T_KCOUT *out )
{
	INT	i = kc_slot(kid), r, roman;
	UINT	code, stat = 0;
	BOOL	shift = (BOOL)( ( mods & ( HID_MOD_LSHIFT | HID_MOD_RSHIFT ) ) != 0 );
	UB	ch;
	T_KCOUT	*o;

	if ( i < 0 ) return E_ID;
	if ( kc_front() < E_OK ) return E_BUSY;
	if ( !user_ok(out, sizeof(*out), TRUE) ) return E_MACV;
	if ( ( mode & WM_MODE_ALPH ) != 0 ) {
		return KC_NOTMINE;
	}
	roman = ( ( mode & WM_MODE_ROMAN ) != 0 ) ? 1 : 0;
	if ( roman != kc_tab[i]->roman ) {
		(void)kc_input(kid, roman ? TSMOZC_M_ROMAN : 0);
		kc_tab[i]->roman = roman;
	}
	if ( shift ) stat |= TSMOZC_S_SHIFT;
	if ( ( mode & WM_MODE_KANA ) != 0 ) stat |= TSMOZC_S_KANA;
	code = kc_code_key(key, mods);
	if ( code == TSMOZC_K_PG_U || code == TSMOZC_K_PG_D ) {
		/* while candidates are listed the page keys turn the list's pages, as in a box of a panel */
		UB	*lb = (UB *)Kmalloc(256);
		INT	cnt = 0, first = 0, total = 0;

		if ( lb != NULL && kc_list(kid, lb, 256, &cnt, &first, &total) > 0 && cnt > 0 ) {
			code = ( code == TSMOZC_K_PG_U ) ? TSMOZC_K_LIST_PREV : TSMOZC_K_LIST_NEXT;
		}
		if ( lb != NULL ) Kfree(lb);
	}
	if ( code == 0 ) {
		ch = wm_key_char(key, mods);
		code = roman ? ( ( ch > 0x20 && ch < 0x7F ) ? ch : 0 ) : kc_kana_key_m(key, mods);
		if ( code == 0 ) return KC_NOTMINE;
	}
	o = (T_KCOUT *)Kmalloc(sizeof(T_KCOUT));
	if ( o == NULL ) return E_NOMEM;
	r = kc_answer(kc_key(kid, code, stat, o), o, out);
	Kfree(o);
	return r;
}

LOCAL INT svc_kc_choose( INT kid, INT n, T_KCOUT *out )
{
	T_KCOUT	*o;
	INT	r;

	if ( kc_slot(kid) < 0 ) return E_ID;
	if ( kc_front() < E_OK ) return E_BUSY;
	if ( !user_ok(out, sizeof(*out), TRUE) ) return E_MACV;
	o = (T_KCOUT *)Kmalloc(sizeof(T_KCOUT));
	if ( o == NULL ) return E_NOMEM;
	r = kc_answer(kc_choose(kid, n, o), o, out);
	Kfree(o);
	return r;
}

LOCAL INT svc_kc_list( INT kid, UB *buf, INT size, INT *p_count, INT *p_first, INT *p_total )
{
	UB	*b;
	INT	r, count = 0, first = 0, total = 0;

	if ( kc_slot(kid) < 0 ) return E_ID;
	if ( kc_front() < E_OK ) return E_BUSY;
	if ( size <= 0 || size > 65536 ) return E_PAR;
	if ( !user_ok(buf, size, TRUE) || !user_ok(p_count, sizeof(INT), TRUE)
	  || !user_ok(p_first, sizeof(INT), TRUE) || !user_ok(p_total, sizeof(INT), TRUE) ) return E_MACV;
	b = (UB *)Kmalloc(size);
	if ( b == NULL ) return E_NOMEM;
	r = kc_list(kid, b, size, &count, &first, &total);
	if ( r >= 0 ) {
		knl_ua_put(buf, b, size);
		knl_ua_put(p_count, &count, sizeof(count));
		knl_ua_put(p_first, &first, sizeof(first));
		knl_ua_put(p_total, &total, sizeof(total));
	}
	Kfree(b);
	return r;
}

/*
 * A message of a process on the system's message line (the band at the
 * foot of the screen): a line of UTF-8, taken into the kernel first, or
 * NULL to take the one there away. It stays until the next press or key.
 */
LOCAL ER svc_wm_msg_put( CONST UB *utf8 )
{
	UB	*line;
	INT	n;
	ER	er;

	if ( utf8 == NULL ) {
		return wm_msg_put(NULL);
	}
	/* the line as long as it is, to its nought or its line's end */
	n = user_str_all(utf8, TRUE, &line);
	if ( n < 0 ) {
		return (ER)n;
	}
	er = wm_msg_put((CONST char *)line);
	Kfree(line);
	return er;
}

/*
 * The look table: read by anyone, since everything drawn on the screen
 * shows it anyway. An entry ユーザ環境設定 sets (the pointer, the
 * keyboard, the sizes and times, the sound) is written by whoever may
 * write the user information it is kept in; the windows' look by
 * whoever may write the machine's settings; any other only by an
 * administrator, since it is what every window is drawn with.
 *
 * The table is the one of the screen, which shows the active session:
 * it is written from that session alone, and from the system's
 * (knl_ses_at_front; design 8.7.8). A person's setting written from a
 * session behind is theirs to keep in their ユーザ情報, which the program
 * writes: it is taken (wm_conf_apply) when their session is the active
 * one again, and E_OK is answered without the table changing. Anything
 * else from there is refused (E_BUSY).
 */
LOCAL UW svc_wm_look( UINT num )
{
	return wm_look(num);
}

LOCAL ER svc_wm_set_look( UINT num, UW value )
{
	CONST T_OBCRD	*crd = knl_ob_crd_of(ts_get_pid());
	BOOL		may;

	if ( cf_user_look(num) != NULL ) {
		may = knl_svc_may_on(SYSROLE_CONF_USER, SYSDEF_CONF_USER, crd, OB_OP_WRITE);
	} else if ( cf_look_look(num) != NULL ) {
		may = knl_svc_may_on(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, crd, OB_OP_WRITE);
	} else {
		may = knl_ob_is_admin(crd);
	}
	if ( !may ) {
		knl_ob_deny_note("wm_set_look", NULL, num, 0);
		return E_OACV;
	}
	if ( cf_user_look(num) != NULL ) {
		CONST CF_ITEM	*it = cf_user_look(num);

		if ( (INT)value < it->lo || (INT)value > it->hi ) {
			return E_PAR;
		}
		if ( !knl_ses_at_front(ts_get_pid()) ) {
			return E_OK;			/* kept in the person's ユーザ情報 only, taken when they are back */
		}
		return knl_look_setting(num, value);	/* a person's setting, not the scheme's */
	}
	if ( !knl_ses_at_front(ts_get_pid()) ) {
		return E_BUSY;
	}
	if ( cf_look_look(num) != NULL ) {
		/* the windows' look: on every window with a frame, at once */
		ER	er = knl_wm_look(num, (INT)value);

		if ( er > 0 ) {
			(void)wm_composite();
		}
		return ( er < E_OK ) ? er : E_OK;
	}
	return wm_set_look(num, value);
}

/* A key typed by a screen keyboard: its window, by a key that may write it */
/*
 * While the login gate is on (wm_login_gate) only the screen keyboard
 * started for the login, lock and first-user screens may type or set
 * where a finger presses: no other process reaches those screens.
 */
LOCAL BOOL login_gate_bars( void )
{
	ID	helper;

	if ( !wm_login_gated() ) {
		return FALSE;
	}
	helper = wm_login_helper();
	return (BOOL)( helper <= 0 || ts_get_pid() != helper );
}

/*
 * A key typed by a screen keyboard, or the places of a window where a
 * finger presses, go to a window of the caller's own session alone
 * (design 8.7.8 安全の境目, wm_ses_reach): a key that may write another
 * person's window -- one they were given, or an administrator's -- does
 * not reach into their session. A key goes in only while the caller's
 * session is the one on the screen.
 */
LOCAL ER svc_wm_key_put( ID key, UINT code, UINT mods )
{
	TS_UUID	u;
	INT	wid;
	ER	er;

	if ( login_gate_bars() ) return E_OACV;
	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);
	if ( er < E_OK ) return er;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_ses_reach(ts_get_pid(), wid, TRUE);
	if ( er < E_OK ) return er;
	return wm_obj_key_put(wid, code, mods);
}

/*
 * The places of a window where a finger presses at once, by a key that may
 * write it. The list is copied off the process's stack room: it is large.
 */
LOCAL ER svc_wm_press_area( ID key, CONST T_DPRECT *r, INT n )
{
	TS_UUID		u;
	T_DPRECT	*k = NULL;
	INT		wid;
	ER		er;

	if ( login_gate_bars() ) return E_OACV;
	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);
	if ( er < E_OK ) return er;
	if ( n < 0 || (SZ)n > (SZ)0x7FFFFFFF / (SZ)sizeof(T_DPRECT) ) return E_PAR;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_ses_reach(ts_get_pid(), wid, FALSE);
	if ( er < E_OK ) return er;
	if ( n > 0 ) {
		if ( !user_ok(r, (SZ)n * (SZ)sizeof(T_DPRECT), FALSE) ) return E_MACV;
		k = (T_DPRECT *)Kmalloc((SZ)n * (SZ)sizeof(T_DPRECT));
		if ( k == NULL ) return E_NOMEM;
		knl_ua_get(k, r, (SZ)n * (SZ)sizeof(T_DPRECT));
	}
	er = wm_obj_press_area(wid, k, n);
	if ( k != NULL ) Kfree(k);
	return er;
}

LOCAL ER svc_km_get( T_KMSTATE *st )
{
	T_KMSTATE	s;
	ER		er;

	if ( !user_ok(st, sizeof(*st), TRUE) ) {
		return E_MACV;
	}
	er = km_get(&s);
	if ( er >= E_OK ) {
		knl_ua_put(st, &s, sizeof(s));
	}
	return er;
}

/*
 * The layouts and the keys given others are the machine's settings: set
 * only by a process that may write them (SYSDEF_CONF_DEV), as システム
 * 環境設定 writes them, and asked here before anything is set.
 */
LOCAL ER svc_km_set( CONST T_KMSTATE *st, UINT what )
{
	T_KMSTATE	s;
	TS_UUID		u;
	ID		k;
	INT		n;

	if ( !user_ok(st, sizeof(*st), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(&s, st, sizeof(s));
	if ( ob_fnd_sys(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) < E_OK ) {
		return E_SYS;
	}
	/* whether the caller may write them: readers not kept out, a writer met waited for (up to a second) */
	for ( n = 0; ( k = ob_opn_obj(&u, OB_OP_WRITE | OB_O_WEXCL) ) == E_BUSY && n < 100; n++ ) {
		tk_dly_tsk(10);
	}
	if ( k < E_OK ) {
		return ( k == E_NOEXS ) ? E_NOEXS : E_OACV;
	}
	(void)ob_cls_obj(k);
	return km_set(&s, what);
}

LOCAL ER svc_km_getv( T_KMSTATEV *st )
{
	T_KMSTATEV	*s;
	ER		er;

	if ( !user_ok(st, sizeof(*st), TRUE) ) {
		return E_MACV;
	}
	s = (T_KMSTATEV *)Kmalloc(sizeof(*s));
	if ( s == NULL ) {
		return E_NOMEM;
	}
	er = km_getv(s);
	if ( er >= E_OK ) {
		knl_ua_put(st, s, sizeof(*s));
	}
	Kfree(s);
	return er;
}

/* The same as svc_km_set, for every key */
LOCAL ER svc_km_setv( CONST T_KMSTATEV *st, UINT what )
{
	T_KMSTATEV	*s;
	TS_UUID		u;
	ID		k;
	INT		n;
	ER		er;

	if ( !user_ok(st, sizeof(*st), FALSE) ) {
		return E_MACV;
	}
	if ( ob_fnd_sys(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) < E_OK ) {
		return E_SYS;
	}
	for ( n = 0; ( k = ob_opn_obj(&u, OB_OP_WRITE | OB_O_WEXCL) ) == E_BUSY && n < 100; n++ ) {
		tk_dly_tsk(10);
	}
	if ( k < E_OK ) {
		return ( k == E_NOEXS ) ? E_NOEXS : E_OACV;
	}
	(void)ob_cls_obj(k);
	s = (T_KMSTATEV *)Kmalloc(sizeof(*s));
	if ( s == NULL ) {
		return E_NOMEM;
	}
	knl_ua_get(s, st, sizeof(*s));
	er = km_setv(s, what);
	Kfree(s);
	return er;
}

LOCAL INT svc_km_label( UINT what, UINT code, UINT mods, char *buf, INT max )
{
	char	s[64];
	INT	n;

	if ( max <= 0 || !user_ok(buf, (SZ)max, TRUE) ) {
		return E_MACV;
	}
	n = km_label(what, code, mods, s, ( max < (INT)sizeof(s) ) ? max : (INT)sizeof(s));
	if ( n >= 0 ) {
		knl_ua_put(buf, s, n + 1);
	}
	return n;
}

/* A rectangle of an environment the process may draw in, filled as the system fills with an entry of the look table */
LOCAL ER svc_wm_fill_look( INT gid, CONST T_DPRECT *r, UINT num )
{
	T_DPRECT	k;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return wm_fill_look(gid, &k, num);
}

/* The size of the screen (a page's screen.width and height, among others) */
LOCAL ER svc_wm_screen( INT *p_w, INT *p_h )
{
	INT	w = 0, h = 0;

	if ( !user_ok(p_w, sizeof(*p_w), TRUE) || !user_ok(p_h, sizeof(*p_h), TRUE) ) {
		return E_MACV;
	}
	wm_screen_main(&w, &h);		/* programs centre and keep what they open on it */
	knl_ua_put(p_w, &w, sizeof(w));
	knl_ua_put(p_h, &h, sizeof(h));
	return E_OK;
}

/* The main screen's rectangle in the view: where wm_screen's size stands, not at the corner when a screen is left of it or above it */
LOCAL ER svc_wm_screen_main( T_DPRECT *r )
{
	T_DPRECT	m;

	if ( !user_ok(r, sizeof(*r), TRUE) ) {
		return E_MACV;
	}
	wm_screen_main_rect(&m);
	knl_ua_put(r, &m, sizeof(m));
	return E_OK;
}

/* The screen a window with no place kept opens on: the pointer's, else the main one */
LOCAL ER svc_wm_screen_new( T_DPRECT *r )
{
	T_DPRECT	m;

	if ( !user_ok(r, sizeof(*r), TRUE) ) {
		return E_MACV;
	}
	wm_screen_new_rect(&m);
	knl_ua_put(r, &m, sizeof(m));
	return E_OK;
}

/* The screen a point of the view is on, the main one when it is on none */
LOCAL ER svc_wm_screen_of( INT x, INT y, T_DPRECT *r )
{
	T_DPRECT	m;

	if ( !user_ok(r, sizeof(*r), TRUE) ) {
		return E_MACV;
	}
	wm_screen_of(x, y, &m);
	knl_ua_put(r, &m, sizeof(m));
	return E_OK;
}

/* A rectangle of the view as a place to keep (its screen, and from that screen's corner) */
LOCAL ER svc_wm_place_keep( CONST T_DPRECT *view, T_WMPLACE *p )
{
	T_DPRECT	v;
	T_WMPLACE	k;
	ER		er;

	if ( user_rect(view, &v) < E_OK || !user_ok(p, sizeof(*p), TRUE) ) {
		return E_MACV;
	}
	er = wm_place_keep(&v, &k);
	if ( er >= E_OK ) knl_ua_put(p, &k, sizeof(k));
	return er;
}

/* A kept place back into the view: 1 on its screen, 0 on the main screen in place of one not there */
LOCAL ER svc_wm_place_open( CONST T_WMPLACE *p, T_DPRECT *view )
{
	T_WMPLACE	k;
	T_DPRECT	v;
	ER		er;

	if ( !user_ok(p, sizeof(*p), FALSE) || !user_ok(view, sizeof(*view), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&k, p, sizeof(k));
	er = wm_place_open(&k, &v);
	if ( er >= E_OK ) knl_ua_put(view, &v, sizeof(v));
	return er;
}

/* How much farther a handle is reached by the press made at when: a number, nothing to copy */
LOCAL INT svc_wm_hit_slop( UD when )
{
	return wm_hit_slop(when);
}

/*
 * A rectangle of the screen copied into the process's memory (a program
 * that shares the screen the person chose to share, as the browser's
 * getDisplayMedia does), 'pitch' pixels to a row. The rows pass through
 * a band of the kernel's memory, GRAB_BAND pixels at most, each band
 * copied under the manager's lock as wm_grab_screen copies it.
 */
#define GRAB_BAND	( 64 * 1024 )

LOCAL ER svc_wm_grab_screen( UW *dst, INT pitch, CONST T_DPRECT *r, BOOL pointer )
{
	T_DPRECT	k, band;
	UW		*buf;
	INT		w, h, y, i, rows;
	ER		er = E_OK;

	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	w = k.right - k.left;
	h = k.bottom - k.top;
	if ( w <= 0 || h <= 0 || pitch < w ) return E_PAR;
	if ( !user_ok(dst, ( (SZ)( h - 1 ) * pitch + w ) * (SZ)sizeof(UW), TRUE) ) return E_MACV;
	/* only while the caller's session is on the screen: never another person's, nor the login's (wm_ses_screen) */
	er = wm_ses_screen(ts_get_pid());
	if ( er < E_OK ) return er;
	rows = GRAB_BAND / w;
	if ( rows < 1 ) rows = 1;
	if ( rows > h ) rows = h;
	buf = (UW *)Kmalloc((size_t)rows * (size_t)w * sizeof(UW));
	if ( buf == NULL ) return E_NOMEM;
	for ( y = 0; y < h && er >= E_OK; y += rows ) {
		band = k;
		band.top = k.top + y;
		band.bottom = ( band.top + rows < k.bottom ) ? band.top + rows : k.bottom;
		er = wm_grab_screen(buf, w, &band, pointer);
		for ( i = 0; er >= E_OK && i < band.bottom - band.top; i++ ) {
			knl_ua_put(dst + (SZ)( y + i ) * pitch, buf + (SZ)i * w, (SZ)w * (SZ)sizeof(UW));
		}
	}
	Kfree(buf);
	return er;
}

/* The windows that can be shared, into the process's memory */
LOCAL INT svc_wm_share_list( T_WMSHARE *v, INT max )
{
	T_WMSHARE	*k;
	INT		cap = knl_wm_nwin(), n;

	if ( max <= 0 ) return 0;
	if ( max > cap ) max = cap;
	if ( !user_ok(v, (SZ)max * (SZ)sizeof(*v), TRUE) ) return E_MACV;
	k = (T_WMSHARE *)Kmalloc((size_t)max * sizeof(*k));
	if ( k == NULL ) return E_NOMEM;
	n = wm_share_list(k, max);
	if ( n > 0 ) knl_ua_put(v, k, (SZ)n * (SZ)sizeof(*k));
	Kfree(k);
	return n;
}

/*
 * A window's work area copied into the process's memory, through a band
 * of the kernel's memory as a rectangle of the screen is. The window can
 * change size between two bands; what was copied is then no one picture,
 * and E_BUSY says to take the next.
 */
LOCAL ER svc_wm_grab_window( T_WMGRAB *ug )
{
	T_WMGRAB	g;
	UW		*buf;
	INT		rows, y, i, w = 0, h = 0, ww = 0, wh = 0, cw, ch;
	ER		er = E_OK;

	if ( !user_ok(ug, sizeof(*ug), TRUE) ) return E_MACV;
	knl_ua_get(&g, ug, sizeof(g));
	if ( g.maxw <= 0 || g.maxh <= 0 || g.pitch < g.maxw ) return E_PAR;
	/*
	 * a window of the caller's session alone, while that session is on
	 * the screen (wm_ses_reach), and none while the screens of the login
	 * and the lock are up (wm_ses_screen): what is typed there is shown
	 */
	if ( ts_get_pid() > 0 && wm_login_gated() ) return E_OACV;
	er = wm_ses_reach(ts_get_pid(), g.wid, TRUE);
	if ( er == E_ID ) return E_NOEXS;
	if ( er < E_OK ) return er;
	if ( !user_ok(g.dst, ( (SZ)( g.maxh - 1 ) * g.pitch + g.maxw ) * (SZ)sizeof(UW), TRUE) ) return E_MACV;
	rows = GRAB_BAND / g.maxw;
	if ( rows < 1 ) rows = 1;
	if ( rows > g.maxh ) rows = g.maxh;
	buf = (UW *)Kmalloc((size_t)rows * (size_t)g.maxw * sizeof(UW));
	if ( buf == NULL ) return E_NOMEM;
	er = wm_grab_rows(g.wid, g.serial, buf, g.maxw, 0, rows, g.maxw, &ww, &wh);
	cw = ( ww < g.maxw ) ? ww : g.maxw;
	ch = ( wh < g.maxh ) ? wh : g.maxh;
	for ( y = 0; er >= E_OK && y < ch; y += rows ) {
		if ( y > 0 ) {
			er = wm_grab_rows(g.wid, g.serial, buf, g.maxw, y, rows, g.maxw, &w, &h);
			if ( er >= E_OK && ( w != ww || h != wh ) ) er = E_BUSY;
		}
		for ( i = 0; er >= E_OK && i < rows && y + i < ch; i++ ) {
			knl_ua_put(g.dst + (SZ)( y + i ) * g.pitch, buf + (SZ)i * g.maxw, (SZ)cw * (SZ)sizeof(UW));
		}
	}
	Kfree(buf);
	if ( er < E_OK ) return er;
	g.w = cw;
	g.h = ch;
	knl_ua_put(ug, &g, sizeof(g));
	return E_OK;
}

/* A scroll bar as the windows' own are drawn, in a window of the process's */
LOCAL ER svc_wm_draw_bar( INT gid, CONST T_DPRECT *r, CONST T_WMBAR *b, BOOL across, BOOL active )
{
	T_DPRECT	k;
	T_WMBAR		kb;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK || !user_ok(b, sizeof(*b), FALSE) ) return E_MACV;
	knl_ua_get(&kb, b, sizeof(kb));
	return wm_draw_bar(gid, &k, &kb, across, active);
}

/*
 * The tray for a process (design 18.16). The tray is an object of the
 * system's, kept open with a key of the kernel's, and a key answers
 * only the one that opened it; so a process's call is done by a task
 * of the kernel's, one call at a time, and what goes in and comes out
 * passes through memory of the kernel's. What a process puts in and
 * takes out is the person's, as the desktop's windows' is. The task
 * works for the caller's session (knl_ses_work), so that the call uses
 * that session's tray.
 */
#define TJ_PSH		1
#define TJ_ADD		2
#define TJ_SET		3
#define TJ_STS		4
#define TJ_REF		5
#define TJ_REA		6
#define TJ_SEL		7
#define TJ_MOV		8
#define TJ_DEL		9
#define TJ_CLR		10
#define TJ_STSV		11
#define TJ_BYTES_MAX	( 16 * 1024 * 1024 )	/* bytes of one set going in or one record coming out */
#define TJ_PRI		12

typedef struct {
	INT	op;
	INT	level, rec, to, n;
	T_TRREC	*r;			/* n of them, each one's bytes copied in */
	UB	*name;			/* the set's name, whole, or NULL */
	UB	*buf;
	SZ	size, asz;
	T_TRSTS	sts;
	T_TRINF	inf;
	ID	sid;			/* the caller's session, whose tray the task uses */
	ER	er;
} TRJOB;

LOCAL ID	tj_mtx = 0;		/* one call at a time */
LOCAL ID	tj_go = 0, tj_done = 0;
LOCAL ID	tj_tsk = 0;
LOCAL TRJOB	tj;

LOCAL void tj_task( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		if ( tk_wai_sem(tj_go, 1, TMO_FEVR) < E_OK ) {
			continue;
		}
		if ( tj.sid < 0 ) {
			tj.er = (ER)tj.sid;		/* a process with no session has no tray */
			(void)tk_sig_sem(tj_done, 1);
			continue;
		}
		(void)knl_ses_work(tj.sid);
		switch ( tj.op ) {
		case TJ_PSH:	tj.er = tr_psh_dat(tj.r, tj.n, tj.name);			break;
		case TJ_ADD:	tj.er = tr_add_dat(tj.r, tj.n);				break;
		case TJ_SET:	tj.er = tr_set_dat(( tj.n > 0 ) ? tj.r : NULL, tj.n);		break;
		case TJ_STS:	tj.er = tr_get_sts(&tj.sts);					break;
		case TJ_STSV:	tj.er = tr_get_stsv((T_TRSTSV *)tj.buf, tj.size);		break;
		case TJ_REF:	tj.er = tr_ref_rec(tj.level, tj.rec, &tj.inf);			break;
		case TJ_REA:	tj.er = tr_rea_rec(tj.level, tj.rec, tj.buf, tj.size, &tj.asz);	break;
		case TJ_SEL:	tj.er = tr_sel_dat(tj.level);					break;
		case TJ_MOV:	tj.er = tr_mov_dat(tj.level, tj.to);				break;
		case TJ_DEL:	tj.er = tr_del_dat(tj.level);					break;
		case TJ_CLR:	tj.er = tr_clr_tra();						break;
		default:	tj.er = E_PAR;							break;
		}
		(void)tk_sig_sem(tj_done, 1);
	}
}

/* The task and what it waits on, made the first time a process asks; the lock taken */
LOCAL ER tj_begin( void )
{
	if ( tj_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( id <= 0 ) return E_NOMEM;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&tj_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	if ( tk_loc_mtx(tj_mtx, TMO_FEVR) < E_OK ) return E_SYS;
	if ( tj_tsk <= 0 ) {
		T_CSEM	cs;
		T_CTSK	ct;

		knl_memset(&cs, 0, sizeof(cs));
		cs.sematr = TA_TFIFO | TA_FIRST;
		cs.maxsem = 1;
		if ( tj_go <= 0 ) tj_go = tk_cre_sem(&cs);
		if ( tj_done <= 0 ) tj_done = tk_cre_sem(&cs);
		knl_memset(&ct, 0, sizeof(ct));
		ct.tskatr = TA_HLNG | TA_RNG0;
		ct.task = (FP)tj_task;
		ct.itskpri = TJ_PRI;
		ct.stksz = 16 * 1024;
		if ( tj_go > 0 && tj_done > 0 ) {
			tj_tsk = tk_cre_tsk(&ct);
			if ( tj_tsk > 0 && tk_sta_tsk(tj_tsk, 0) < E_OK ) {
				(void)tk_del_tsk(tj_tsk);
				tj_tsk = 0;
			}
		}
		if ( tj_tsk <= 0 ) {
			tj_tsk = 0;
			(void)tk_unl_mtx(tj_mtx);
			return E_NOMEM;
		}
	}
	knl_memset(&tj, 0, sizeof(tj));
	return E_OK;
}

/* The call done by the task; its answer, the lock still held */
LOCAL ER tj_run( INT op )
{
	tj.op = op;
	tj.sid = knl_ses_of(ts_get_pid());
	(void)tk_sig_sem(tj_go, 1);
	(void)tk_wai_sem(tj_done, 1, TMO_FEVR);
	return tj.er;
}

LOCAL void tj_end( void )
{
	INT	i;

	for ( i = 0; tj.r != NULL && i < tj.n; i++ ) {
		if ( tj.r[i].data != NULL ) Kfree((void *)tj.r[i].data);
	}
	if ( tj.r != NULL ) Kfree(tj.r);
	if ( tj.name != NULL ) Kfree(tj.name);
	if ( tj.buf != NULL ) Kfree(tj.buf);
	tj.r = NULL;
	tj.name = NULL;
	tj.buf = NULL;
	tj.n = 0;
	(void)tk_unl_mtx(tj_mtx);
}

/* The tray records of a process's set, each one's bytes copied in */
LOCAL ER tj_recs( CONST T_TRREC *recs, INT n )
{
	SZ	total = 0;
	INT	i;

	if ( n <= 0 || (SZ)n > TJ_BYTES_MAX / (SZ)sizeof(T_TRREC) ) return E_PAR;
	if ( !user_ok(recs, sizeof(T_TRREC) * (SZ)n, FALSE) ) return E_MACV;
	tj.r = (T_TRREC *)Kmalloc(sizeof(T_TRREC) * (SZ)n);
	if ( tj.r == NULL ) return E_NOMEM;
	for ( i = 0; i < n; i++ ) {
		T_TRREC	r;

		knl_ua_get(&r, &recs[i], sizeof(r));

		tj.r[i] = r;
		tj.r[i].data = NULL;
		tj.n = i + 1;
		if ( r.size < 0 || r.size > TJ_BYTES_MAX - total ) return E_LIMIT;
		total += r.size;
		if ( r.size > 0 ) {
			if ( !user_ok(r.data, r.size, FALSE) ) return E_MACV;
			tj.r[i].data = Kmalloc(r.size);
			if ( tj.r[i].data == NULL ) return E_NOMEM;
			knl_ua_get((void *)tj.r[i].data, r.data, r.size);
		}
	}
	return E_OK;
}

LOCAL ER svc_tr_put( INT op, CONST T_TRREC *recs, INT n, CONST UB *name )
{
	ER	er = tj_begin();

	if ( er < E_OK ) return er;
	if ( op == TJ_SET && n == 0 ) {
		er = E_OK;
	} else {
		er = tj_recs(recs, n);
	}
	if ( er >= E_OK && name != NULL ) {
		INT	k = user_str_all(name, FALSE, &tj.name);

		if ( k < 0 ) er = (ER)k;
	}
	if ( er >= E_OK ) er = tj_run(op);
	tj_end();
	return er;
}

LOCAL ER svc_tr_psh_dat( CONST T_TRREC *recs, INT n, CONST UB *name )
{
	return svc_tr_put(TJ_PSH, recs, n, name);
}

LOCAL ER svc_tr_add_dat( CONST T_TRREC *recs, INT n )
{
	return svc_tr_put(TJ_ADD, recs, n, NULL);
}

LOCAL ER svc_tr_set_dat( CONST T_TRREC *recs, INT n )
{
	return svc_tr_put(TJ_SET, recs, n, NULL);
}

LOCAL ER svc_tr_get_sts( T_TRSTS *sts )
{
	ER	er;

	if ( !user_ok(sts, sizeof(*sts), TRUE) ) return E_MACV;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	er = tj_run(TJ_STS);
	if ( er >= E_OK ) knl_ua_put(sts, &tj.sts, sizeof(tj.sts));
	tj_end();
	return er;
}

/* The tray whole: the bytes it takes, copied out when they fit in size (tray.h) */
LOCAL ER svc_tr_get_stsv( T_TRSTSV *sts, SZ size )
{
	ER	er;

	if ( size < 0 || ( size > 0 && ( sts == NULL || !user_ok(sts, size, TRUE) ) ) ) return E_MACV;
	if ( size > TJ_BYTES_MAX ) size = TJ_BYTES_MAX;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	if ( size > 0 ) {
		tj.buf = (UB *)Kmalloc(size);
		tj.size = ( tj.buf != NULL ) ? size : 0;
	}
	er = ( size > 0 && tj.buf == NULL ) ? E_NOMEM : tj_run(TJ_STSV);
	/* the whole when it fitted, else the head alone when there was room for it */
	if ( er >= E_OK && tj.buf != NULL && size >= TR_STSV_HEAD ) {
		knl_ua_put(sts, tj.buf, ( (SZ)er <= size ) ? (SZ)er : TR_STSV_HEAD);
	}
	tj_end();
	return er;
}

LOCAL ER svc_tr_ref_rec( INT level, INT rec, T_TRINF *inf )
{
	ER	er;

	if ( !user_ok(inf, sizeof(*inf), TRUE) ) return E_MACV;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	tj.level = level;
	tj.rec = rec;
	er = tj_run(TJ_REF);
	if ( er >= E_OK ) knl_ua_put(inf, &tj.inf, sizeof(tj.inf));
	tj_end();
	return er;
}

LOCAL ER svc_tr_rea_rec( INT level, INT rec, void *buf, SZ size, SZ *p_asize )
{
	ER	er;

	if ( size < 0 || ( buf != NULL && size > 0 && !user_ok(buf, size, TRUE) )
	  || ( p_asize != NULL && !user_ok(p_asize, sizeof(*p_asize), TRUE) ) ) {
		return E_MACV;
	}
	if ( size > TJ_BYTES_MAX ) size = TJ_BYTES_MAX;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	tj.level = level;
	tj.rec = rec;
	if ( buf != NULL && size > 0 ) {
		tj.buf = (UB *)Kmalloc(size);
		tj.size = ( tj.buf != NULL ) ? size : 0;
	}
	er = ( buf != NULL && size > 0 && tj.buf == NULL ) ? E_NOMEM : tj_run(TJ_REA);
	if ( er >= E_OK ) {
		if ( tj.buf != NULL ) {
			knl_ua_put(buf, tj.buf, ( tj.asz < size ) ? tj.asz : size);
		}
		if ( p_asize != NULL ) knl_ua_put(p_asize, &tj.asz, sizeof(tj.asz));
	}
	tj_end();
	return er;
}

LOCAL ER svc_tr_one( INT op, INT level, INT to )
{
	ER	er = tj_begin();

	if ( er < E_OK ) return er;
	tj.level = level;
	tj.to = to;
	er = tj_run(op);
	tj_end();
	return er;
}

LOCAL ER svc_tr_sel_dat( INT level )		{ return svc_tr_one(TJ_SEL, level, 0); }
LOCAL ER svc_tr_mov_dat( INT level, INT to )	{ return svc_tr_one(TJ_MOV, level, to); }
LOCAL ER svc_tr_del_dat( INT level )		{ return svc_tr_one(TJ_DEL, level, 0); }
LOCAL ER svc_tr_clr_tra( void )			{ return svc_tr_one(TJ_CLR, 0, 0); }

LOCAL const FP wm_svc_tbl[TSN_WM_MAX + 1] = {
	[TSN_NUMBER(TSN_WM_OBJ_GID)]	= F(knl_svc_wm_obj_gid),
	[TSN_NUMBER(TSN_WM_OBJ_FLUSH)]	= F(svc_wm_obj_flush),
	[TSN_NUMBER(TSN_WM_KEY_CHAR)]	= F(svc_wm_key_char),
	[TSN_NUMBER(TSN_MN_CRE_MEN)]	= F(svc_mn_cre_men),
	[TSN_NUMBER(TSN_MN_DEL_MEN)]	= F(svc_mn_del_men),
	[TSN_NUMBER(TSN_MN_CHG_ATR)]	= F(svc_mn_chg_atr),
	[TSN_NUMBER(TSN_MN_SET_LST)]	= F(svc_mn_set_lst),
	[TSN_NUMBER(TSN_MN_CHG_IDX)]	= F(svc_mn_chg_idx),
	[TSN_NUMBER(TSN_MN_POP_MEN)]	= F(svc_mn_pop_men),
	[TSN_NUMBER(TSN_KC_OPEN)]	= F(svc_kc_open),
	[TSN_NUMBER(TSN_KC_CLOSE)]	= F(svc_kc_close),
	[TSN_NUMBER(TSN_KC_HID_KEY)]	= F(svc_kc_hid_key),
	[TSN_NUMBER(TSN_KC_CHOOSE)]	= F(svc_kc_choose),
	[TSN_NUMBER(TSN_KC_LIST)]	= F(svc_kc_list),
	[TSN_NUMBER(TSN_KC_MODE)]	= F(svc_kc_mode),
	[TSN_NUMBER(TSN_WM_MSG_PUT)]	= F(svc_wm_msg_put),
	[TSN_NUMBER(TSN_WM_LOOK)]	= F(svc_wm_look),
	[TSN_NUMBER(TSN_WM_SET_LOOK)]	= F(svc_wm_set_look),
	[TSN_NUMBER(TSN_WM_DRAW_BAR)]	= F(svc_wm_draw_bar),
	[TSN_NUMBER(TSN_TR_PSH_DAT)]	= F(svc_tr_psh_dat),
	[TSN_NUMBER(TSN_TR_ADD_DAT)]	= F(svc_tr_add_dat),
	[TSN_NUMBER(TSN_TR_SET_DAT)]	= F(svc_tr_set_dat),
	[TSN_NUMBER(TSN_TR_GET_STS)]	= F(svc_tr_get_sts),
	[TSN_NUMBER(TSN_TR_REF_REC)]	= F(svc_tr_ref_rec),
	[TSN_NUMBER(TSN_TR_REA_REC)]	= F(svc_tr_rea_rec),
	[TSN_NUMBER(TSN_TR_SEL_DAT)]	= F(svc_tr_sel_dat),
	[TSN_NUMBER(TSN_TR_MOV_DAT)]	= F(svc_tr_mov_dat),
	[TSN_NUMBER(TSN_TR_DEL_DAT)]	= F(svc_tr_del_dat),
	[TSN_NUMBER(TSN_TR_CLR_TRA)]	= F(svc_tr_clr_tra),
	[TSN_NUMBER(TSN_WM_OBJ_SURF)]	= F(svc_wm_obj_surf),
	[TSN_NUMBER(TSN_WM_OBJ_PUT)]	= F(svc_wm_obj_put),
	[TSN_NUMBER(TSN_WM_KEY_PUT)]	= F(svc_wm_key_put),
	[TSN_NUMBER(TSN_KM_GET)]	= F(svc_km_get),
	[TSN_NUMBER(TSN_KM_SET)]	= F(svc_km_set),
	[TSN_NUMBER(TSN_KM_LABEL)]	= F(svc_km_label),
	[TSN_NUMBER(TSN_WM_SCREEN)]	= F(svc_wm_screen),
	[TSN_NUMBER(TSN_WM_HIT_SLOP)]	= F(svc_wm_hit_slop),
	[TSN_NUMBER(TSN_WM_GRAB_SCREEN)]	= F(svc_wm_grab_screen),
	[TSN_NUMBER(TSN_WM_SHARE_LIST)]		= F(svc_wm_share_list),
	[TSN_NUMBER(TSN_WM_GRAB_WINDOW)]	= F(svc_wm_grab_window),
	[TSN_NUMBER(TSN_WM_PRESS_AREA)]		= F(svc_wm_press_area),
	[TSN_NUMBER(TSN_WM_FILL_LOOK)]		= F(svc_wm_fill_look),
	[TSN_NUMBER(TSN_WM_SCREEN_MAIN)]	= F(svc_wm_screen_main),
	[TSN_NUMBER(TSN_WM_PLACE_KEEP)]		= F(svc_wm_place_keep),
	[TSN_NUMBER(TSN_WM_PLACE_OPEN)]		= F(svc_wm_place_open),
	[TSN_NUMBER(TSN_WM_SCREEN_NEW)]		= F(svc_wm_screen_new),
	[TSN_NUMBER(TSN_WM_SCREEN_OF)]		= F(svc_wm_screen_of),
	[TSN_NUMBER(TSN_KM_GETV)]	= F(svc_km_getv),
	[TSN_NUMBER(TSN_KM_SETV)]	= F(svc_km_setv),
	[TSN_NUMBER(TSN_TR_GET_STSV)]	= F(svc_tr_get_stsv),
	[TSN_NUMBER(TSN_WM_PANEL_CLONE)]	= F(svc_wm_panel_clone),
	[TSN_NUMBER(TSN_WM_IDLE_HOLD)]	= F(wm_idle_hold),
};

EXPORT void knl_svc_wm_regist( void )
{
	(void)knl_svc_regist(TSN_CLASS_WM, wm_svc_tbl);
}
