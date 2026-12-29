/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wmobj.c
 *	The window manager of the object layer: windows, panels, menus and
 *	the parts of panels as real objects (design 18.13)
 *
 *	The windows and panels themselves stay where they are, in wm.c and
 *	part.c, known there by their numbers. This file gives each a UUID
 *	when it opens, answers the basic operations on it through the name
 *	manager, and turns what happens to it into notices.
 *
 *	The records of a window:
 *	  0  drawing: xmlTAD; writing it has the window show that
 *	  1  shape: xmlTAD figure; what it draws is the window's outline
 *	  2  place: T_OBWPOS; writing it moves the window
 *	  3  state: a part's value, or the text of a box
 *	  4- a panel's links to its parts, or a menu's items (the item's
 *	     state in the record's subtype)
 *
 *	A handle is not a table entry: it says which kind of thing and
 *	which one, so an object that has gone answers E_NOEXS the next
 *	time it is used rather than leaving a slot to be cleaned up.
 *
 *	A panel, a menu or a part can also be made as an object on its own
 *	and then placed with ob_map_rec: a part on a panel, a panel or a
 *	menu on a window. Such an object is kept here whether it is placed
 *	or not (wo_free); while it is placed it has the same UUID in the
 *	window layer's tables, which hold its value and draw it.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/hid.h>
#include <ts/uuid.h>
#include <ts/bytes.h>
#include "obj/obj.h"
#include <ts/img.h>
#include <ts/om.h>
#include <ts/keymap.h>
#include <ts/fquit.h>
#include <ts/gpu.h>
#include "wmobj.h"
#include "pdraw.h"
#include <ts/dlog.h>

#define H_WIN		1
#define H_PNL		2
#define H_PART		3
#define H_FREE		4		/* made on its own: wo_free */
/*
 * A handle: the kind in bits 28 to 30, then a window's number in the 28
 * bits below (WM_WIN_LAST), a panel's or a made one's place the same,
 * or for a part its panel's number in bits 16 to 27 and its place on
 * the panel in the 16 below. A handle is what the objects' layer keeps
 * of an open object, an INT of 31 bits, and this is how the two numbers
 * share it: a part's handle names the parts of the first WO_PNL_H - 1
 * panels open at once, and the first WO_PART_H of a panel's parts (a
 * part is 600 bytes: 40MB of parts on one panel). A panel opened past
 * them is not opened (E_LIMIT, said on the console); a part put past
 * them is not put (E_LIMIT). Neither stands without its object.
 */
#define H_MAKE(k, a, b)	( ( (k) == H_PART ) ? ( ( (k) << 28 ) | ( (a) << 16 ) | (b) ) \
					    : ( ( (k) << 28 ) | (a) ) )
#define H_KIND(h)	( (h) >> 28 )
#define H_A(h)		( ( H_KIND(h) == H_PART ) ? ( ( (h) >> 16 ) & 0xFFF ) : ( (h) & 0x0FFFFFFF ) )
#define H_B(h)		( ( H_KIND(h) == H_PART ) ? ( (h) & 0xFFFF ) : 0 )
#define WO_PNL_H	0x1000
#define WO_PART_H	0x10000

#define WO_REC_MAX	( 1024 * 1024 )	/* bytes of a drawing or a shape */
#define WO_NREC		OB_WR_KIND	/* the records every window has */


/* The protection of a window: its maker's, and nobody else's */
typedef struct {
	TS_UUID	owner;
	TS_UUID	group;
	UINT	mode;
} WOPRT;

typedef struct {
	BOOL	used;
	TS_UUID	uuid;
	WOPRT	prt;
	UB	*rec[2];		/* the drawing and the shape */
	SZ	len[2];
	BOOL	drive;			/* its panels are worked from here */
	BOOL	keys_due;		/* made to take the keys once its program is ready ("keyslater"): not yet given */
	TS_UUID	shows;			/* the object it shows, 0 none said */
	T_OBDROP *drop;			/* the latest drop on it, NULL none */
	SZ	droplen;		/* its bytes: OB_DROP_SIZE(n), or the letters and their nought */
	ID	taker;			/* the process granted that drop's objects */
	BOOL	answered;		/* that drop was answered */
	BOOL	gave;			/* that drop granted its taker rights: a refusal takes them back */
	INT	dropback;		/* the window that had the keys before that drop, 0 none */
	UINT	askseq;			/* the last question asked it (wm_obj_ask), 0 none */
	UINT	askans;			/* and its answer: OB_DR_*, 0 none yet */
	ID	maker;			/* the process that made it, 0 the system */
	ID	forpid;			/* one of the system's opened for a process's
					   request: that process (knl_wmobj_act_for) */
	UINT	seq;			/* drops so far */
	INT	back;			/* a panel of a process's own: the window that had
					   the keys before it, given them back when it goes */
	BOOL	nofocus;		/* it never has the keys (WM_ATTR_NOFOCUS): a screen
					   keyboard, told every key and typing them */
	INT	cand;			/* the window of the candidates listed for it (OB_WR_CAND), 0 none */
	INT	ncand;			/* the names listed there */
	T_WMBAR	cbar;			/* what the list's bar shows as the program last wrote it */
	UINT	hold_code;		/* the key it holds down (WM_KEY_PUT_DOWN), 0 none */
	UINT	hold_mods;		/* the modifiers held with it */
	ID	unseen;			/* kept off the screen for this process (wm_obj_unseen), 0 not */
	T_OBWCONT content;		/* its content object (OB_WR_CONTENT), the UUID zero none */
	BOOL	has_content;
	TS_UUID	*also;			/* the other objects it shows (OB_WR_ALSO), Kmalloc; NULL none */
	INT	nalso;
} WOWIN;

typedef struct {
	BOOL	used;
	TS_UUID	uuid;
	WOPRT	prt;
	INT	npart;
	INT	room;			/* the UUIDs part has room for */
	TS_UUID	*part;			/* each part's, as many as the panel has (NULL none) */
} WOPNL;



/* A menu's item: its words as long as they are, allocated (NULL none) */
typedef struct {
	UB	*label;
	UINT	state;			/* OB_MI_* */
} WOITEM;

typedef struct {
	BOOL	used;
	TS_UUID	uuid;
	WOPRT	prt;
	UINT	sub;			/* OB_S_PANEL, OB_S_MENU or OB_S_PART */
	T_WMPART pt;			/* a part: what it is; all: pt.r its size, pt.label its name */
	UB	*look[2];		/* a part: how it looks released, and pressed */
	SZ	looklen[2];
	INT	nlook;
	UB	*shape;
	SZ	shapelen;
	UB	*draw;			/* what its definition says of it, kept */
	SZ	drawlen;
	WOITEM	*item;			/* a menu's items, room for icap of them */
	INT	nitem, icap;
	TS_UUID	box;			/* a panel: the data box it is made from */
	INT	boxnum;			/* and its number there, 0 none */
	BOOL	beside;			/* a panel beside what its program draws ("beside":1, ui_strip) */
	INT	pid;			/* the panel or menu it is placed as or on, 0 none */
	INT	idx;			/* a part: which of that panel's parts it is */
	ID	maker;			/* the process that made it, 0 the system */
} WOFREE;

/*
 * What is made on its own (panels, menus and parts a program makes), by
 * place (0 up): wo_nfr of them in use or free, the table twice as large
 * when every one is in use. An entry is allocated once and never freed,
 * and the table before a larger one is kept, so that an entry a pointer
 * was taken to stays where it is. Grown under the lock.
 */
LOCAL WOFREE		*wo_ftbl0[1];
LOCAL WOFREE		**wo_ftbl = wo_ftbl0;
LOCAL INT		wo_nfr = 0;
#define WOF(i)		( *wo_ftbl[(i)] )
LOCAL INT		wo_nfree = 0;
/*
 * The windows, by number (1 up): as many as the window layer has room
 * for (knl_wm_nwin), the table made larger when a window of a higher
 * number opens. An entry is allocated once and never freed, and the
 * table before a larger one is kept, so that it may be read while it
 * grows.
 */
LOCAL WOWIN		wo_none;			/* number 0: never used */
LOCAL INT		wo_ncontent = 0;		/* windows that say a content object */
LOCAL WOWIN		*wo_tbl0[1] = { &wo_none };
LOCAL WOWIN		**wo_wtbl = wo_tbl0;
LOCAL INT		wo_nwin = 0;

#define WOW(i)		( *wo_wtbl[(i)] )
/*
 * The panels' objects, by panel number (1 up): as many as there have been
 * panels open at once (wo_npnl), grown as a panel of a higher number
 * opens, in the same way as the windows' table.
 */
LOCAL WOPNL		wo_pnone;			/* number 0: never used */
LOCAL WOPNL		*wo_ptbl0[1] = { &wo_pnone };
LOCAL WOPNL		**wo_ptbl = wo_ptbl0;
LOCAL INT		wo_npnl = 0;
#define WOP(i)		( *wo_ptbl[(i)] )
LOCAL ID		wo_mtx = 0;
LOCAL ER key_put_one( UINT type, UINT code, UINT mods );
LOCAL FP_WMPAINT	wo_paint = NULL;
LOCAL FP_WMSHAPE	wo_shape = NULL;
LOCAL INT		wo_hover = 0;	/* the window the pointer was last over */
LOCAL INT		wo_down = 0;	/* the window the last press went down on */
LOCAL UD		wo_down_ms = 0;	/* and when, ms since start */
LOCAL volatile ID	wo_for_tsk = 0;	/* a task of the system's doing what a process asked */
LOCAL volatile ID	wo_for_pid = 0;	/* and that process */

/*
 * The answers of the processes allowed, or refused, to watch and work
 * other programs' windows (knl_wmobj_peek), by the process's UUID, so
 * that a number used again is not taken for the process before: the
 * latest WO_PEEK_MEMO, the oldest let go first. Under the lock; the
 * person is asked under wo_peek_mtx, one question at a time.
 */
#define WO_PEEK_MEMO	64
#define PEEK_NONE	0		/* not known: the program object is read */
#define PEEK_YES	1
#define PEEK_NO		2
typedef struct {
	TS_UUID	proc;
	ID	pid;
	UB	state;			/* PEEK_* */
} WOPEEK;
LOCAL WOPEEK		wo_peek[WO_PEEK_MEMO];
LOCAL INT		wo_peek_next = 0;
LOCAL ID		wo_peek_mtx = 0;
LOCAL FP_WMPEEK		wo_peek_ask = NULL;

#define LOCK()		tk_loc_mtx(wo_mtx, TMO_FEVR)
#define UNLOCK()	tk_unl_mtx(wo_mtx)

/* Whoever is opening it: the process's user, its first group */
LOCAL void prt_of_maker( WOPRT *p )
{
	CONST T_OBCRD	*crd = knl_ob_crd_of(ts_get_pid());

	knl_memset(p, 0, sizeof(*p));
	p->owner = crd->user;
	if ( crd->ngrp > 0 ) {
		p->group = crd->grp[0];
	}
	p->mode = 0600;
}

EXPORT INT wm_obj_wid( CONST TS_UUID *uuid )
{
	INT	i, wid = E_NOEXS;

	if ( wo_mtx <= 0 || uuid == NULL ) {
		return E_NOEXS;
	}
	LOCK();
	for ( i = 1; i <= wo_nwin; i++ ) {
		if ( WOW(i).used && ts_uuid_same(&WOW(i).uuid, uuid) ) {
			wid = i;
			break;
		}
	}
	UNLOCK();

	return wid;
}

EXPORT ER wm_obj_uuid( INT wid, TS_UUID *p_uuid )
{
	ER	er = E_ID;

	if ( p_uuid == NULL ) {
		return E_PAR;
	}
	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_ID;
	}
	LOCK();
	if ( WOW(wid).used ) {
		*p_uuid = WOW(wid).uuid;
		er = E_OK;
	}
	UNLOCK();

	return er;
}

/*
 * The window's pictogram made the icon of the object it stands for: the
 * object it shows, or the program it belongs to. An object with no icon
 * leaves the pictogram as it was.
 */
LOCAL void icon_of( INT wid, CONST TS_UUID *obj )
{
	UB	*file;
	UW	*px = NULL;
	SZ	size = 0;
	INT	w = 0, h = 0;

	file = knl_obj_icon(obj, &size);
	if ( file == NULL ) {
		return;
	}
	if ( img_decode(file, size, &px, &w, &h) >= E_OK && px != NULL ) {
		(void)wm_set_icon(wid, px, w, h);
		Kfree(px);
	}
	Kfree(file);
}

EXPORT BOOL wm_obj_shown( INT wid, TS_UUID *p_obj )
{
	static CONST TS_UUID	none;
	BOOL			got = FALSE;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin || p_obj == NULL ) {
		return FALSE;
	}
	LOCK();
	if ( WOW(wid).used && ts_uuid_cmp(&WOW(wid).shows, &none) != 0 ) {
		*p_obj = WOW(wid).shows;
		got = TRUE;
	}
	UNLOCK();
	return got;
}

/* Whether window wid has obj among the other objects it shows (OB_WR_ALSO) */
LOCAL BOOL shows_also( INT wid, CONST TS_UUID *obj )
{
	BOOL	got = FALSE;
	INT	i;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return FALSE;
	}
	LOCK();
	if ( WOW(wid).used ) {
		for ( i = 0; i < WOW(wid).nalso && !got; i++ ) {
			got = (BOOL)( ts_uuid_cmp(&WOW(wid).also[i], obj) == 0 );
		}
	}
	UNLOCK();
	return got;
}

/*
 * The window nearest the viewer that shows obj: by "shows", and with also
 * by the other objects too. Looked for among the windows wm_list gives,
 * those of the caller's session and the system's, so that the window of
 * another person showing the same object is not this person's.
 */
LOCAL INT showing( CONST TS_UUID *obj, BOOL also )
{
	INT	*wids, n, i, found = 0;
	TS_UUID	u;

	if ( obj == NULL ) {
		return 0;
	}
	n = knl_wm_nwin();
	wids = (INT *)Kmalloc(sizeof(INT) * (SZ)( n + 1 ));
	if ( wids == NULL ) {
		return 0;
	}
	n = wm_list(wids, n + 1);
	for ( i = 0; i < n && found == 0; i++ ) {
		if ( ( wm_obj_shown(wids[i], &u) && ts_uuid_cmp(&u, obj) == 0 )
		  || ( also && shows_also(wids[i], obj) ) ) {
			found = wids[i];
		}
	}
	Kfree(wids);
	return found;
}

EXPORT INT wm_obj_showing( CONST TS_UUID *obj )
{
	return showing(obj, TRUE);
}

EXPORT BOOL knl_wmobj_shown_any( CONST TS_UUID *obj )
{
	TS_UUID	s;
	INT	n = knl_wm_nwin(), wid;

	for ( wid = 1; wid <= n; wid++ ) {
		if ( wm_obj_shown(wid, &s) && ts_uuid_cmp(&s, obj) == 0 ) return TRUE;
	}
	return FALSE;
}

EXPORT INT wm_obj_showing_main( CONST TS_UUID *obj )
{
	return showing(obj, FALSE);
}

EXPORT ER wm_obj_shows( INT wid, CONST TS_UUID *obj )
{
	ER	er = E_ID;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_ID;
	}
	LOCK();
	if ( WOW(wid).used ) {
		if ( obj != NULL ) {
			WOW(wid).shows = *obj;
		} else {
			knl_memset(&WOW(wid).shows, 0, sizeof(TS_UUID));
		}
		er = E_OK;
	}
	UNLOCK();
	if ( er >= E_OK && obj != NULL ) {
		icon_of(wid, obj);
	}

	return er;
}

EXPORT void wm_obj_painter( FP_WMPAINT paint, FP_WMSHAPE shape )
{
	wo_paint = paint;
	wo_shape = shape;
}

/* ---------------------------------------------------------------- what the windows say */

EXPORT void knl_wmobj_open( INT wid )
{
	TS_UUID	u;
	WOPRT	p;
	T_WMWIN	w;
	BOOL	nofocus;

	if ( wo_mtx <= 0 || wid < 1 || wid > WM_WIN_LAST || ts_gen_uuid(&u) < E_OK ) {
		return;
	}
	prt_of_maker(&p);
	nofocus = (BOOL)( wm_ref(wid, &w) >= E_OK && ( w.attr & WM_ATTR_NOFOCUS ) != 0 );
	LOCK();
	if ( wid > wo_nwin ) {
		/* room up to the window layer's, made whole before it is put in place */
		INT	cap = knl_wm_nwin(), i;
		WOWIN	**t, *e;

		if ( cap < wid ) cap = wid;
		t = (WOWIN **)Kcalloc((SZ)cap + 1, sizeof(WOWIN *));
		e = (WOWIN *)Kcalloc((SZ)( cap - wo_nwin ), sizeof(WOWIN));
		if ( t == NULL || e == NULL ) {
			UNLOCK();
			if ( t != NULL ) Kfree(t);
			if ( e != NULL ) Kfree(e);
			return;
		}
		t[0] = &wo_none;
		for ( i = 1; i <= cap; i++ ) {
			t[i] = ( i <= wo_nwin ) ? wo_wtbl[i] : &e[i - wo_nwin - 1];
		}
		__sync_synchronize();
		wo_wtbl = t;			/* the table before is not freed */
		__sync_synchronize();
		wo_nwin = cap;
	}
	knl_memset(&WOW(wid), 0, sizeof(WOWIN));
	WOW(wid).uuid = u;
	WOW(wid).prt = p;
	WOW(wid).used = TRUE;
	WOW(wid).nofocus = nofocus;
	WOW(wid).hold_code = 0;
	if ( wo_for_pid > 0 && wo_for_tsk == tk_get_tid() ) {
		WOW(wid).forpid = wo_for_pid;
	}
	UNLOCK();
}

EXPORT void knl_wmobj_close( INT wid )
{
	TS_UUID	u;
	UB	*r0 = NULL, *r1 = NULL;
	T_OBDROP *dr = NULL;
	TS_UUID	*also = NULL;
	BOOL	was = FALSE;
	INT	cpop;
	UINT	hold_code = 0, hold_mods = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) {
		u = WOW(wid).uuid;
		r0 = WOW(wid).rec[0];
		r1 = WOW(wid).rec[1];
		dr = WOW(wid).drop;
		WOW(wid).drop = NULL;
		WOW(wid).used = FALSE;
		if ( WOW(wid).has_content ) {
			WOW(wid).has_content = FALSE;
			wo_ncontent--;
		}
		also = WOW(wid).also;
		WOW(wid).also = NULL;
		WOW(wid).nalso = 0;
		was = TRUE;
		hold_code = WOW(wid).hold_code;
		hold_mods = WOW(wid).hold_mods;
		WOW(wid).hold_code = 0;
	}
	cpop = WOW(wid).cand;
	WOW(wid).cand = 0;
	WOW(wid).ncand = 0;
	if ( wo_hover == wid ) {
		wo_hover = 0;			/* the number may come back as another window */
	}
	if ( wo_down == wid ) {
		wo_down = 0;
	}
	UNLOCK();
	if ( hold_code != 0 ) {
		(void)key_put_one(HID_EV_KEY_UP, hold_code, hold_mods);	/* no key stays down for a window gone */
	}
	if ( r0 != NULL ) Kfree(r0);
	if ( r1 != NULL ) Kfree(r1);
	if ( dr != NULL ) Kfree(dr);
	if ( also != NULL ) Kfree(also);
	if ( cpop > 0 ) {
		(void)wm_close(cpop);
		wm_update();
	}
	if ( was ) {
		knl_wmfunc_win_end(wid);	/* its items, its calls and what they lent go with it */
		knl_ob_post(&u, -1, OB_E_DELETE, NULL);
	}
}

EXPORT BOOL knl_wmobj_content_of( INT wid, T_OBWCONT *c )
{
	BOOL	has = FALSE;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin || c == NULL ) {
		return FALSE;
	}
	LOCK();
	if ( WOW(wid).used && WOW(wid).has_content ) {
		*c = WOW(wid).content;
		has = TRUE;
	}
	UNLOCK();
	return has;
}

EXPORT ID knl_wmobj_maker_of( INT wid )
{
	ID	m = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return 0;
	}
	LOCK();
	if ( WOW(wid).used ) m = WOW(wid).maker;
	UNLOCK();
	return m;
}

LOCAL ER fr_remove( INT h );

/*
 * A process ended: the windows it made are closed, with the panels and
 * menus standing in them, and the panels, menus and parts it made on
 * their own (ui_open's panel among them) go. A program closes its
 * windows and deletes its panels itself as it ends; one taken down by a
 * fault or by ts_ter_prc, or ending while a thread of it still had a
 * window up, cannot, and what it made would stay -- on the screen with
 * nobody to draw it or to close it, in the list of the windows
 * (ob_lst_obj), and in the table of what is made on its own. The surfaces
 * it drew any window in go first.
 */
LOCAL void unseen_prc_end( ID pid );

EXPORT void knl_wmobj_prc_end( ID pid )
{
	INT	*wids, n = 0, i;
	INT	*frees, nf = 0;

	if ( wo_mtx <= 0 || pid <= 0 ) {
		return;
	}
	unseen_prc_end(pid);		/* the windows it worked unseen shown to the person */
	knl_wm_surf_prc_end(pid);
	knl_wm_gsurf_prc_end(pid);		/* the BOs it gave: its windows keep the last picture */
	LOCK();
	wids = (INT *)Kmalloc(sizeof(INT) * (SZ)( wo_nwin + 1 ));
	for ( i = 1; i <= wo_nwin && wids != NULL; i++ ) {
		if ( WOW(i).used && WOW(i).maker == pid ) {
			wids[n++] = i;
		}
	}
	frees = ( wo_nfr > 0 ) ? (INT *)Kmalloc(sizeof(INT) * (SZ)wo_nfr) : NULL;
	for ( i = 0; frees != NULL && i < wo_nfr; i++ ) {
		if ( WOF(i).used && WOF(i).maker == pid ) {
			frees[nf++] = i;
		}
	}
	UNLOCK();
	if ( n > 0 ) {
		knl_pn_wins_gone(wids, n);
	}
	for ( i = 0; i < n; i++ ) {
		(void)wm_close(wids[i]);	/* E_ID for one a panel took with it */
	}
	for ( i = 0; i < nf; i++ ) {
		(void)fr_remove(H_MAKE(H_FREE, frees[i], 0));
	}
	if ( wids != NULL ) Kfree(wids);
	if ( frees != NULL ) Kfree(frees);
	if ( n > 0 || nf > 0 ) {
		wm_update();
	}
}

/*
 * The calling task (the desktop's) does what process pid asked, until
 * it is called again with 0: the windows it opens meanwhile -- a panel,
 * the page of 印刷 -- are that process's to 強制終了 (design 5.5.1).
 */
EXPORT void knl_wmobj_act_for( ID pid )
{
	if ( pid > 0 ) {
		wo_for_pid = 0;
		wo_for_tsk = tk_get_tid();
		wo_for_pid = pid;
	} else {
		wo_for_pid = 0;
		wo_for_tsk = 0;
	}
}

/*
 * Who a window is for, for 強制終了: the process that made it, and the
 * process a window of the system's was opened for (0 none). E_TMOUT
 * when the lock is not had within tmo, E_NOEXS for no such window.
 */
EXPORT ER knl_wmobj_who( INT wid, TMO tmo, ID *p_maker, ID *p_for )
{
	ER	er = E_NOEXS;

	*p_maker = 0;
	*p_for = 0;
	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_NOEXS;
	}
	if ( tk_loc_mtx(wo_mtx, tmo) < E_OK ) {
		return E_TMOUT;
	}
	if ( WOW(wid).used ) {
		*p_maker = WOW(wid).maker;
		*p_for = WOW(wid).forpid;
		er = E_OK;
	}
	UNLOCK();

	return er;
}

/* How many windows process pid has made */
EXPORT INT knl_wmobj_count( ID pid, TMO tmo )
{
	INT	i, n = 0;

	if ( wo_mtx <= 0 || pid <= 0 ) {
		return 0;
	}
	if ( tk_loc_mtx(wo_mtx, tmo) < E_OK ) {
		return E_TMOUT;
	}
	for ( i = 1; i <= wo_nwin; i++ ) {
		if ( WOW(i).used && WOW(i).maker == pid ) {
			n++;
		}
	}
	UNLOCK();

	return n;
}

/* The process that made a window, 0 for one of the system's own or none */
EXPORT ID knl_wmobj_maker( INT wid )
{
	ID	pid = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return 0;
	}
	LOCK();
	if ( WOW(wid).used ) {
		pid = WOW(wid).maker;
	}
	UNLOCK();

	return pid;
}

/* Room in the panels' table for panel pid, under the lock: FALSE for no memory */
LOCAL BOOL pnl_slot( INT pid )
{
	INT	cap, i;
	WOPNL	**t, *e;

	if ( pid <= wo_npnl ) {
		return TRUE;
	}
	cap = ( wo_npnl > 0 ) ? wo_npnl * 2 : 32;
	if ( cap < pid ) cap = pid;
	t = (WOPNL **)Kcalloc((SZ)cap + 1, sizeof(WOPNL *));
	e = (WOPNL *)Kcalloc((SZ)( cap - wo_npnl ), sizeof(WOPNL));
	if ( t == NULL || e == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( e != NULL ) Kfree(e);
		return FALSE;
	}
	t[0] = &wo_pnone;
	for ( i = 1; i <= cap; i++ ) {
		t[i] = ( i <= wo_npnl ) ? wo_ptbl[i] : &e[i - wo_npnl - 1];
	}
	__sync_synchronize();
	wo_ptbl = t;			/* the table before is not freed */
	__sync_synchronize();
	wo_npnl = cap;
	return TRUE;
}

/*
 * A choice made on a program's menu before the program's call waits for
 * it (knl_wmobj_menu_run). The menu is an object, and can be worked by a
 * script's operation, from the moment it is opened (wm_menu_open), which
 * is a little before the call begins to wait: a choice made then is kept
 * by the menu's panel, and the wait takes it as it begins. A panel closed,
 * or opened anew under the same number, has none. Under the lock.
 */
#define WO_MPEND	8
typedef struct {
	BOOL	used;
	INT	pid;			/* the menu's root panel */
	INT	cmd;			/* what was chosen, 0 nothing (put away) */
	ID	by;			/* the process that wrote the operation */
} WOMPEND;
LOCAL WOMPEND	wo_mpend[WO_MPEND];

LOCAL void mpend_drop( INT pid )
{
	INT	i;

	for ( i = 0; i < WO_MPEND; i++ ) {
		if ( wo_mpend[i].used && wo_mpend[i].pid == pid ) {
			wo_mpend[i].used = FALSE;
		}
	}
}

/* A choice on menu pid kept until its wait begins: the one before it on that menu replaced */
LOCAL void mpend_keep( INT pid, INT cmd, ID by )
{
	INT	i, at = -1;

	mpend_drop(pid);
	for ( i = 0; i < WO_MPEND && at < 0; i++ ) {
		if ( !wo_mpend[i].used ) at = i;
	}
	if ( at < 0 ) {
		at = 0;				/* every one held: a menu that will not be waited for any more gives way */
	}
	wo_mpend[at].used = TRUE;
	wo_mpend[at].pid = pid;
	wo_mpend[at].cmd = cmd;
	wo_mpend[at].by = by;
}

EXPORT ER knl_wmobj_panel( INT pid )
{
	WOPNL	p;
	TS_UUID	*old;
	INT	n, i;

	if ( wo_mtx <= 0 || pid < 1 ) {
		return E_OK;			/* no objects' layer: nothing to be */
	}
	if ( pid >= WO_PNL_H ) {
		DLOG(WM, (UB *)"wmobj: %d panels open at once: panel %d is not opened, its parts could have no handles\n",
			  pid - 1, pid);
		return E_LIMIT;
	}
	n = knl_pn_count(pid, NULL);
	if ( n < 0 ) {
		return (ER)n;
	}
	if ( n > WO_PART_H ) {
		return E_LIMIT;
	}
	knl_memset(&p, 0, sizeof(p));
	prt_of_maker(&p.prt);
	if ( ts_gen_uuid(&p.uuid) < E_OK ) {
		return E_OK;			/* no name to be known by: the panel is not an object */
	}
	/* a UUID for every part the panel has */
	if ( n > 0 ) {
		if ( (SZ)n > (SZ)( 0x7FFFFFFF / sizeof(TS_UUID) ) ) {
			return E_NOMEM;
		}
		p.part = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n);
		if ( p.part == NULL ) {
			return E_NOMEM;
		}
		p.room = n;
	}
	p.npart = n;
	for ( i = 0; i < p.npart; i++ ) {
		(void)ts_gen_uuid(&p.part[i]);
	}
	p.used = TRUE;
	LOCK();
	if ( !pnl_slot(pid) ) {
		UNLOCK();
		if ( p.part != NULL ) Kfree(p.part);
		return E_NOMEM;
	}
	old = WOP(pid).part;
	WOP(pid) = p;
	mpend_drop(pid);
	UNLOCK();
	if ( old != NULL ) {
		Kfree(old);
	}
	return E_OK;
}

/*
 * Room for want UUIDs of a panel's parts, made before a part is put on
 * the panel so that a part never stands there without one: E_NOMEM when
 * there is not the memory. Under the lock.
 */
LOCAL ER pnl_room( WOPNL *p, INT want )
{
	TS_UUID	*t;
	INT	room;

	if ( want <= p->room ) {
		return E_OK;
	}
	if ( want > WO_PART_H ) {
		return E_LIMIT;			/* past what a part's handle names (WO_PART_H) */
	}
	room = ( p->room > 0 ) ? p->room * 2 : 8;
	if ( room < want ) {
		room = want;
	}
	if ( room > WO_PART_H ) {
		room = WO_PART_H;
	}
	t = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
	if ( t == NULL ) {
		return E_NOMEM;
	}
	if ( p->part != NULL ) {
		knl_memcpy(t, p->part, sizeof(TS_UUID) * (SZ)p->npart);
		Kfree(p->part);
	}
	p->part = t;
	p->room = room;
	return E_OK;
}

LOCAL void fr_keep_state( INT fi );

/*
 * A panel or menu closing. What was placed on it or as it goes back to
 * standing on its own -- a part keeping the value it had -- and only a
 * panel that was never an object of its own is gone.
 */
EXPORT void knl_wmobj_panel_close( INT pid )
{
	TS_UUID	u, *parts;
	BOOL	was = FALSE, own = FALSE;
	INT	i;

	if ( wo_mtx <= 0 || pid < 1 || pid > wo_npnl ) {
		return;
	}
	for ( i = 0; i < wo_nfr && wo_nfree > 0; i++ ) {
		if ( WOF(i).used && WOF(i).pid == pid && WOF(i).sub == OB_S_PART ) {
			fr_keep_state(i);
		}
	}
	LOCK();
	mpend_drop(pid);
	if ( WOP(pid).used ) {
		u = WOP(pid).uuid;
		WOP(pid).used = FALSE;
		was = TRUE;
	}
	parts = WOP(pid).part;		/* the parts' UUIDs go with the panel */
	WOP(pid).part = NULL;
	WOP(pid).room = 0;
	WOP(pid).npart = 0;
	for ( i = 0; i < wo_nfr; i++ ) {
		if ( WOF(i).used && WOF(i).pid == pid ) {
			if ( WOF(i).sub != OB_S_PART ) {
				own = TRUE;
			}
			WOF(i).pid = 0;
		}
	}
	UNLOCK();
	if ( parts != NULL ) {
		Kfree(parts);
	}
	if ( was && !own ) {
		knl_ob_post(&u, -1, OB_E_DELETE, NULL);
	}
}

/* The details of an input as a notice carries them */
LOCAL void notice_of( CONST T_WMEV *ev, T_OBNTM *n )
{
	knl_memset(n, 0, sizeof(*n));
	if ( ev != NULL ) {
		n->code = ev->code;
		n->mods = ev->mods;
		n->x = ev->x;
		n->y = ev->y;
		n->when = ev->when;
		n->dz = ev->dz;
	}
	n->imode = wm_msg_get_mode();	/* as before this key: a mode key works after the notice (wm_read_event) */
}

/* A notice to a window by its number, if it is one, and who did what it tells of */
LOCAL void win_post_by( INT wid, UINT event, CONST T_WMEV *ev, ID by, UINT how )
{
	T_OBNTM	n;
	TS_UUID	u;
	BOOL	known = FALSE;

	if ( wid < 1 || wid > wo_nwin ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) {
		u = WOW(wid).uuid;
		known = TRUE;
	}
	UNLOCK();
	if ( known ) {
		notice_of(ev, &n);
		knl_ob_post_by(&u, &u, -1, event, &n, by, how);
	}
}

/* A notice to a window by its number, if it is one */
LOCAL void win_post( INT wid, UINT event, CONST T_WMEV *ev )
{
	T_OBNTM	n;
	TS_UUID	u;
	BOOL	known = FALSE;

	if ( wid < 1 || wid > wo_nwin ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) {
		u = WOW(wid).uuid;
		known = TRUE;
	}
	UNLOCK();
	if ( known ) {
		notice_of(ev, &n);
		knl_ob_post(&u, -1, event, &n);
	}
}

/*
 * The panels and menus on a window that was made as an object: nothing
 * else reads that window's input, so what happens there is handed to
 * them from here, and they tell their parts' notices themselves. A menu
 * placed this way closes once something is chosen in it, or when a
 * button goes down anywhere else.
 */
/* The panels that are objects now, in a table made for the caller (Kfree; NULL none or no memory) */
LOCAL INT *used_pids( INT *p_n )
{
	INT	*pids, i, n = 0;

	LOCK();
	pids = ( wo_npnl > 0 ) ? (INT *)Kmalloc(sizeof(INT) * (SZ)wo_npnl) : NULL;
	for ( i = 1; pids != NULL && i <= wo_npnl; i++ ) {
		if ( WOP(i).used ) {
			pids[n++] = i;
		}
	}
	UNLOCK();
	*p_n = n;
	return pids;
}

/* ---------------------------------------------------------------- keys in their program's order */

/*
 * The keys typed into a program's window are worked on its panels -- a
 * box, the かな漢字変換 in it, the button Enter presses -- when the
 * program has read up to them, not as they come (design 10.11.2, 入力と
 * 応答の順序). A program reads its notices one at a time and answers
 * each before it reads the next: what it does in answer to an input
 * before a key -- a box filled with the cell just pressed, the keys given
 * to another part, a panel put on a window just made -- is then done
 * before the key reaches the panel, as a toolkit's widgets and the input
 * method take a key in the order of the client's queue of events.
 *
 * The key's notice to the window goes into the program's channel marked
 * (knl_ob_post_mark), and the key waits here, by its window. The reader
 * that takes the notice off works the key in its own task before its
 * read returns (kq_taken), on the panels the window has then, in the
 * input mode it was typed in; the program then finds them already
 * changed by it. A key whose notice does not go into a channel of its
 * program (no request for keys, a channel full) is worked as it comes,
 * as is every key of the system's windows and every key while a menu is
 * open; one behind keys still waiting for the same window has those
 * worked first, so that the keys keep their order. A press, a let go or
 * the wheel on the window has the keys still waiting for it worked first,
 * for the same reason, so that a program told of a button pressed reads
 * its boxes with every key typed before the press in them.
 *
 * The queue has no number of its own for how many keys may wait: each
 * waits while its notice is in its program's channel, and the channel's
 * room is what bounds them. A program that stops reading fills its
 * channel, a key's notice no longer goes in, and the window's keys are
 * then worked as they come, the oldest first, as before; so are they
 * when the queue cannot be made larger (no memory, or WO_KQ_MAX places).
 * A window closed lets its keys be worked on nothing when they are read;
 * a channel let go of lets the keys of its notices go.
 *
 * The keys of one window are worked by one task at a time (kq_wmtx): the
 * reader working the key it took, or the input's task working the keys
 * of a window waiting before an input to it that does not wait. The
 * input's task takes kq_wmtx only when the window has keys waiting or
 * being worked (kq_busy), so that typing never holds it back behind a
 * reader; when it does, it waits for one key's work at most. A key the
 * reader has taken off the queue is thus worked before an input the
 * input's task works after it, and a key the input's task has worked
 * from the queue first is not worked again by the reader that comes to
 * its notice after. kq_wmtx is taken before any other lock (the panels',
 * the window manager's, the objects', a channel's), by a task holding
 * none of them; what is put on the screen (wm_update, which waits for
 * the compositor) is asked for once it is let go.
 *
 * The queue's lock (kq_mtx) is taken last of all: under it nothing else
 * is locked but the memory's, and a key is worked after it is let go.
 * kq_dropped is called under a channel's lock and takes this one alone.
 */
LOCAL BOOL menu_open( void );

#define WO_KQ_FIRST	16		/* places the queue starts with; doubled as it needs */
#define WO_KQ_MAX	0xFFFF		/* places a mark can name */

typedef struct {
	BOOL	used;
	UW	mark;			/* the place (low 16 bits, 1 up) and a generation, as the notice carries it */
	UINT	imode;			/* the input mode it was typed in */
	UD	seq;			/* the order the keys came in */
	T_WMEV	ev;			/* ev.wid: the window it was typed into */
} WOKEY;

LOCAL WOKEY	*wo_kq = NULL;		/* wo_kq_cap places, under kq_mtx */
LOCAL INT	wo_kq_cap = 0;
LOCAL UW	wo_kq_gen = 0;
LOCAL UD	wo_kq_seq = 0;
LOCAL volatile INT wo_kq_n = 0;
LOCAL INT	wo_kq_working = 0;	/* the window whose key a reader is working, under kq_wmtx; 0 none */
LOCAL ID	kq_mtx = 0;
LOCAL ID	kq_wmtx = 0;

#define KQLOCK()	tk_loc_mtx(kq_mtx, TMO_FEVR)
#define KQUNLOCK()	tk_unl_mtx(kq_mtx)
#define KQWORK()	( ( kq_wmtx > 0 ) ? (void)tk_loc_mtx(kq_wmtx, TMO_FEVR) : (void)0 )
#define KQDONE()	( ( kq_wmtx > 0 ) ? (void)tk_unl_mtx(kq_wmtx) : (void)0 )

/* A key put to wait for its program: its mark, 0 when there is no room (it is then worked as it comes) */
LOCAL UW kq_add( CONST T_WMEV *ev, UINT imode )
{
	INT	i, free = -1;
	UW	mark = 0;

	if ( kq_mtx <= 0 ) {
		return 0;
	}
	KQLOCK();
	for ( i = 0; i < wo_kq_cap && free < 0; i++ ) {
		if ( !wo_kq[i].used ) free = i;
	}
	if ( free < 0 && wo_kq_cap < WO_KQ_MAX ) {
		/* full: twice as many places, the keys waiting kept in theirs (their marks name them) */
		INT	cap = ( wo_kq_cap > 0 ) ? wo_kq_cap * 2 : WO_KQ_FIRST;
		WOKEY	*t;

		if ( cap > WO_KQ_MAX ) cap = WO_KQ_MAX;
		t = (WOKEY *)Kcalloc((SZ)cap, sizeof(WOKEY));
		if ( t != NULL ) {
			if ( wo_kq != NULL ) {
				knl_memcpy(t, wo_kq, (INT)( sizeof(WOKEY) * (SZ)wo_kq_cap ));
				Kfree(wo_kq);
			}
			free = wo_kq_cap;
			wo_kq = t;
			wo_kq_cap = cap;
		}
	}
	if ( free >= 0 ) {
		WOKEY	*k = &wo_kq[free];

		wo_kq_gen = ( wo_kq_gen + 1 ) & 0xFFFFU;
		if ( wo_kq_gen == 0 ) wo_kq_gen = 1;
		mark = ( wo_kq_gen << 16 ) | (UW)( free + 1 );
		k->used = TRUE;
		k->mark = mark;
		k->imode = imode;
		k->seq = ++wo_kq_seq;
		k->ev = *ev;
		wo_kq_n++;
	}
	KQUNLOCK();
	return mark;
}

/*
 * The key of a mark taken off the queue: FALSE when it is not waiting
 * (worked or let go already). working: the window is marked as having a
 * key worked by the caller, under kq_wmtx, until kq_worked.
 */
LOCAL BOOL kq_take( UW mark, WOKEY *out, BOOL working )
{
	INT	i = (INT)( mark & 0xFFFF ) - 1;
	BOOL	got = FALSE;

	if ( kq_mtx <= 0 || i < 0 ) {
		return FALSE;
	}
	KQLOCK();
	if ( i < wo_kq_cap && wo_kq[i].used && wo_kq[i].mark == mark ) {
		*out = wo_kq[i];
		wo_kq[i].used = FALSE;
		wo_kq_n--;
		if ( working ) {
			wo_kq_working = out->ev.wid;
		}
		got = TRUE;
	}
	KQUNLOCK();
	return got;
}

LOCAL void kq_worked( void )
{
	KQLOCK();
	wo_kq_working = 0;
	KQUNLOCK();
}

/* Whether window wid has keys waiting, or one being worked by a reader */
LOCAL BOOL kq_busy( INT wid )
{
	INT	i;
	BOOL	busy = FALSE;

	if ( kq_mtx <= 0 || wid <= 0 ) {
		return FALSE;
	}
	KQLOCK();
	busy = (BOOL)( wo_kq_working == wid );
	for ( i = 0; i < wo_kq_cap && wo_kq_n > 0 && !busy; i++ ) {
		busy = (BOOL)( wo_kq[i].used && wo_kq[i].ev.wid == wid );
	}
	KQUNLOCK();
	return busy;
}

/* The oldest key waiting for window wid, before 'before' (0: any), taken off */
LOCAL BOOL kq_oldest( INT wid, UD before, WOKEY *out )
{
	INT	i, at = -1;

	if ( kq_mtx <= 0 ) {
		return FALSE;
	}
	KQLOCK();
	for ( i = 0; i < wo_kq_cap && wo_kq_n > 0; i++ ) {
		if ( wo_kq[i].used && wo_kq[i].ev.wid == wid && ( before == 0 || wo_kq[i].seq < before )
		  && ( at < 0 || wo_kq[i].seq < wo_kq[at].seq ) ) {
			at = i;
		}
	}
	if ( at >= 0 ) {
		*out = wo_kq[at];
		wo_kq[at].used = FALSE;
		wo_kq_n--;
	}
	KQUNLOCK();
	return (BOOL)( at >= 0 );
}

/*
 * A key worked on the panels its window has now, as the person's key
 * is, in the mode it was typed in, in the caller's task, under kq_wmtx.
 * TRUE when a panel took it to work (the screen to be brought up to date).
 */
LOCAL BOOL kq_work( CONST WOKEY *k )
{
	INT	*pids, n = 0, i;
	UINT	ans;
	BOOL	menu, any = FALSE;

	pids = used_pids(&n);
	for ( i = 0; i < n; i++ ) {
		if ( wm_panel_wid(pids[i]) == k->ev.wid && knl_pn_count(pids[i], &menu) >= 0 && !menu ) {
			ans = WM_ANS_NONE;
			(void)knl_pn_key_in(pids[i], &k->ev, k->imode, &ans);
			any = TRUE;
		}
	}
	if ( pids != NULL ) Kfree(pids);
	return any;
}

/* Every key waiting for window wid (before 'before', 0 all) worked now, the oldest first; under kq_wmtx */
LOCAL BOOL kq_flush( INT wid, UD before )
{
	WOKEY	k;
	BOOL	any = FALSE;

	while ( wo_kq_n > 0 && kq_oldest(wid, before, &k) ) {
		if ( kq_work(&k) ) any = TRUE;
	}
	return any;
}

/* The reader took the key's notice off its channel: the keys before it, then the key, worked in its task */
LOCAL void kq_taken( UW mark )
{
	WOKEY	k;
	BOOL	any = FALSE;

	KQWORK();
	if ( kq_take(mark, &k, TRUE) ) {
		any = kq_flush(k.ev.wid, k.seq);
		if ( kq_work(&k) ) any = TRUE;
		kq_worked();
	}
	KQDONE();
	if ( any ) {
		wm_update();
	}
}

/* The notice went with its channel: the key is let go of. Under the channel's lock. */
LOCAL void kq_dropped( UW mark )
{
	WOKEY	k;

	(void)kq_take(mark, &k, FALSE);
}

/*
 * Whether a key to the window its event names waits for its program to
 * read up to it: a program's window the window layer works (driven),
 * with no menu open to take the keys first. *p_maker: the program.
 */
LOCAL BOOL kq_waits_for( CONST T_WMEV *ev, ID *p_maker )
{
	BOOL	drive;

	if ( kq_mtx <= 0 || ev->wid < 1 || ev->wid > wo_nwin || menu_open()
	  || ( *p_maker = wm_obj_maker(ev->wid) ) <= 0 ) {
		return FALSE;
	}
	LOCK();
	drive = WOW(ev->wid).used && WOW(ev->wid).drive;
	UNLOCK();
	return drive;
}

/*
 * A key's notice to its window: KQ_WAIT when it went into its program's
 * channel to wait there (its window's panels take it when it is read),
 * KQ_TOLD when it was told unmarked and is worked as it comes, KQ_NONE
 * when it is not one to wait and is still to be told. Either way the
 * keys still waiting for the window are worked before one that does not
 * wait (drive_panels, kq_busy).
 */
#define KQ_NONE		0
#define KQ_WAIT		1
#define KQ_TOLD		2

LOCAL INT kq_post( CONST T_WMEV *ev )
{
	T_OBNTM	n;
	TS_UUID	u;
	WOKEY	k;
	ID	maker = 0;
	UW	mark;
	BOOL	known = FALSE;

	if ( !kq_waits_for(ev, &maker) ) {
		return KQ_NONE;
	}
	mark = kq_add(ev, wm_msg_get_mode());
	if ( mark == 0 ) {
		return KQ_NONE;			/* no room for it: worked as it comes, after the keys waiting */
	}
	LOCK();
	if ( WOW(ev->wid).used ) {
		u = WOW(ev->wid).uuid;
		known = TRUE;
	}
	UNLOCK();
	if ( !known ) {
		(void)kq_take(mark, &k, FALSE);
		return KQ_NONE;
	}
	notice_of(ev, &n);
	if ( knl_ob_post_mark(&u, OB_E_KEY, &n, maker, mark) ) {
		return KQ_WAIT;
	}
	/* in no channel of the program's (no request for keys, a channel full): not waited for */
	(void)kq_take(mark, &k, FALSE);
	return KQ_TOLD;
}

/* waits: the input is a key waiting for its program (kq_post), not worked on the window's panels now */
LOCAL void drive_panels( CONST T_WMEV *ev, BOOL waits )
{
	INT	*pids, n = 0, i, cmd;
	UINT	ans;
	BOOL	menu, drive = FALSE, held = FALSE, drew = FALSE;

	if ( ev->wid < 1 || ev->wid > wo_nwin ) {
		return;
	}
	/*
	 * An input to the window worked now, behind keys still waiting for
	 * it (or one a reader is working): those go first
	 */
	if ( !waits && ( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_BTN_DOWN
		      || ev->type == HID_EV_BTN_UP || ev->type == HID_EV_WHEEL ) && kq_busy(ev->wid) ) {
		KQWORK();
		held = TRUE;
		if ( kq_flush(ev->wid, 0) ) drew = TRUE;
	}
	pids = used_pids(&n);
	LOCK();
	drive = WOW(ev->wid).used && WOW(ev->wid).drive;
	UNLOCK();
	for ( i = 0; i < n; i++ ) {
		INT	pwid = wm_panel_wid(pids[i]);
		BOOL	driven;

		if ( knl_pn_count(pids[i], &menu) < 0 ) {
			continue;
		}
		LOCK();
		driven = ( pwid >= 1 && pwid <= wo_nwin && WOW(pwid).used
			&& WOW(pwid).drive );
		UNLOCK();
		if ( !driven ) {
			continue;
		}
		if ( menu ) {
			if ( pwid == ev->wid ) {
				cmd = 0;
				(void)wm_menu_event(pids[i], ev, &cmd);
				if ( cmd != 0 && ev->type == HID_EV_BTN_UP ) {
					wm_panel_close(pids[i]);
					drew = TRUE;
				}
			} else if ( ev->type == HID_EV_BTN_DOWN ) {
				wm_panel_close(pids[i]);	/* pressed elsewhere: let go of */
				drew = TRUE;
			}
		} else if ( drive && pwid == ev->wid && !waits
			 && !( ( ev->type == HID_EV_BTN_DOWN || ev->type == HID_EV_BTN_UP )
			       && ev->code != 0 ) ) {
			/* the parts are worked by the main button; the other opens the menu */
			ans = WM_ANS_NONE;
			(void)wm_panel_event(pids[i], ev, &ans);
			drew = TRUE;
		}
	}
	if ( pids != NULL ) Kfree(pids);
	if ( held ) {
		KQDONE();
	}
	if ( drew ) {
		wm_update();
	}
}

/*
 * A menu a program running as a process has opened on its window
 * (mn_pop_men). Nothing in the process reads the input, so the menu is
 * worked from here as each input arrives, the way the desktop works its
 * own: it stays up after the press that opened it is let go as a click
 * (wm_click_take), a row is chosen with the first button only, a press
 * elsewhere or Escape puts it away. The process waits for the
 * answer.
 */
#define KEY_ESCAPE	0x29

typedef struct {
	BOOL	used;
	BOOL	done;
	INT	pid;			/* the menu's panel */
	UD	when;			/* when the press that opened it was */
	INT	cmd;			/* what was chosen, 0 nothing */
	ID	tskid;			/* who waits */
	T_WMCLICK ck;			/* the opening press, to its release */
	UD	skip;			/* the opening release, taken before the menu was: not the menu's, 0 none */
	ID	by;			/* who chose: 0 the person, or the process that wrote the operation */
	UINT	how;			/* OB_BY_PERSON, OB_BY_OPE */
} WOMSESS;

/*
 * Who chose what each task's last menu answered (knl_wmobj_menu_by), by
 * the task that waited for it: kept after the menu goes, for what the
 * task does with the answer next (mn_tail_do). The oldest gives way.
 */
#define WO_MBY		16
typedef struct {
	ID	tskid;
	ID	by;
	UINT	how;
} WOMBY;
LOCAL WOMBY		wo_mby[WO_MBY];
LOCAL INT		wo_mby_next = 0;

/*
 * The menus of processes waited for, as many as are open at once: each
 * entry allocated once and never freed (its waiter holds it), the table
 * before a larger one kept, so that the input's task reads it without
 * the lock. Grown under the lock.
 */
LOCAL WOMSESS	*wo_mtbl0[1];
LOCAL WOMSESS	**wo_mtbl = wo_mtbl0;
LOCAL INT	wo_nms = 0;
#define WOM(i)		( *wo_mtbl[(i)] )

/* A free menu's place, the table made larger when none is: NULL for no memory. Under the lock. */
LOCAL WOMSESS *ms_slot( void )
{
	WOMSESS	**t, *e;
	INT	i, cap = ( wo_nms > 0 ) ? wo_nms * 2 : 4;

	t = (WOMSESS **)Kcalloc((SZ)cap, sizeof(WOMSESS *));
	e = (WOMSESS *)Kcalloc((SZ)( cap - wo_nms ), sizeof(WOMSESS));
	if ( t == NULL || e == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( e != NULL ) Kfree(e);
		return NULL;
	}
	for ( i = 0; i < cap; i++ ) {
		t[i] = ( i < wo_nms ) ? wo_mtbl[i] : &e[i - wo_nms];
	}
	__sync_synchronize();
	wo_mtbl = t;			/* the table before is not freed */
	__sync_synchronize();
	i = wo_nms;
	wo_nms = cap;
	return wo_mtbl[i];
}
LOCAL ID	wo_ms_flg = 0;

/*
 * When each button was last let go, as the input arrived here. The
 * process opens its menu after it has heard of the press, so a quick
 * click's release may have come and gone before the menu is there to
 * see it; the menu then knows the click is over and stays. A quick
 * click may come in one report of the device, its press and release
 * with the same time: a release at the press's time is that click's.
 * A release of an earlier click is before the press. 0: never let go.
 */
LOCAL volatile UD	wo_up_when[32];

LOCAL void menu_done( WOMSESS *s, INT cmd )
{
	s->cmd = cmd;
	s->done = TRUE;
	tk_set_flg(wo_ms_flg, 1);
}

/* Whether a menu of a program is open and not yet answered */
LOCAL BOOL menu_open( void )
{
	BOOL	open = FALSE;
	INT	i;

	LOCK();
	for ( i = 0; i < wo_nms && !open; i++ ) {
		open = ( WOM(i).used && !WOM(i).done );
	}
	UNLOCK();

	return open;
}

EXPORT BOOL knl_wmobj_menu_up( void )
{
	return menu_open();
}

LOCAL void drive_menus( CONST T_WMEV *ev )
{
	BOOL	on;
	INT	i, cmd, k;

	for ( i = 0; i < wo_nms; i++ ) {
		WOMSESS	*s = &WOM(i);

		if ( !s->used || s->done ) {
			continue;
		}
		if ( s->skip != 0 && ev->type == HID_EV_BTN_UP && ev->code == s->ck.code && ev->when == s->skip ) {
			s->skip = 0;		/* the click's release, already counted when the menu began */
			continue;
		}
		k = wm_click_take(&s->ck, ev);
		if ( k != WM_CK_PASS ) {
			/* a click: the menu stays; another button while it is held, said as the desktop's menus say it */
			if ( k == WM_CK_EAT ) {
				DLOG(WM, (UB *)"wmobj: menu: button %d %s while the menu's is held: not taken\n",
					  ev->code, ( ev->type == HID_EV_BTN_DOWN ) ? "pressed" : "let go");
			}
			continue;
		}
		on = wm_menu_has(s->pid, ev->wid);
		if ( ev->type == HID_EV_BTN_DOWN && !on ) {
			menu_done(s, 0);	/* a press off the menu puts it away */
			continue;
		}
		cmd = 0;
		if ( wm_menu_event(s->pid, ev, &cmd) < E_OK ) {
			menu_done(s, 0);
			continue;
		}
		wm_update();
		if ( cmd != 0 ) {
			menu_done(s, cmd);
		} else if ( ev->type == HID_EV_BTN_UP && !on ) {
			menu_done(s, 0);	/* held, carried off it and let go */
		} else if ( ev->type == HID_EV_KEY_DOWN && ev->code == KEY_ESCAPE ) {
			menu_done(s, 0);
		}
	}
}

/*
 * Wait for the menu of panel `pid`, opened by a press at `when`, to be
 * answered: the command chosen, 0 for none, or an error. A process
 * ended while it waits (ts_ter_prc, knl_prc_ending) gets nothing, within
 * one slice of the wait, and its call closes the menu on the way out.
 */
EXPORT INT knl_wmobj_menu_run( INT pid, UD when )
{
	WOMSESS	*s = NULL;
	T_CFLG	cflg;
	T_RTSK	rt;
	UINT	ptn;
	INT	i, cmd;

	if ( wo_mtx <= 0 ) {
		return E_NOEXS;
	}
	LOCK();
	if ( wo_ms_flg <= 0 ) {
		cflg.exinf = NULL;
		cflg.flgatr = TA_TFIFO | TA_WMUL;
		cflg.iflgptn = 0;
		wo_ms_flg = tk_cre_flg(&cflg);
	}
	for ( i = 0; i < wo_nms; i++ ) {
		/* a slot whose waiter has gone may be taken again */
		if ( WOM(i).used && tk_ref_tsk(WOM(i).tskid, &rt) < E_OK ) {
			WOM(i).used = FALSE;
		}
		if ( !WOM(i).used && s == NULL ) {
			s = &WOM(i);
		}
	}
	if ( s == NULL ) {
		s = ms_slot();			/* every one waited for: room for one more */
	}
	if ( s != NULL ) {
		s->used = TRUE;
		s->done = FALSE;
		s->pid = pid;
		s->when = when;
		s->cmd = 0;
		s->tskid = tk_get_tid();
		s->by = 0;
		s->how = OB_BY_PERSON;
		wm_click_begin(&s->ck, when, WM_CK_FIND);	/* the button of the press at when */
		s->skip = 0;
		if ( s->ck.code < 32 && wo_up_when[s->ck.code] != 0 && wo_up_when[s->ck.code] >= when ) {
			/* the opening button let go already: a click, the menu stays */
			s->ck.live = FALSE;
			s->skip = wo_up_when[s->ck.code];
		}
		/* chosen already, by an operation written before this wait began */
		for ( i = 0; i < WO_MPEND; i++ ) {
			if ( wo_mpend[i].used && wo_mpend[i].pid == pid ) {
				wo_mpend[i].used = FALSE;
				s->by = wo_mpend[i].by;
				s->how = OB_BY_OPE;
				s->cmd = wo_mpend[i].cmd;
				s->done = TRUE;
			}
		}
	}
	UNLOCK();
	if ( s == NULL || wo_ms_flg <= 0 ) {
		return ( s == NULL ) ? E_NOMEM : E_SYS;
	}
	while ( !s->done ) {
		(void)tk_wai_flg(wo_ms_flg, 1, TWF_ORW, &ptn, 200);
		if ( !s->done && knl_prc_ending() ) {
			LOCK();
			if ( !s->done ) {
				menu_done(s, 0);	/* its process is ending: put away */
			}
			UNLOCK();
		}
	}
	LOCK();
	cmd = s->cmd;
	s->used = FALSE;
	for ( i = 0; i < WO_MBY && wo_mby[i].tskid != s->tskid; i++ ) ;
	if ( i == WO_MBY ) {
		i = wo_mby_next;
		wo_mby_next = ( wo_mby_next + 1 ) % WO_MBY;
	}
	wo_mby[i].tskid = s->tskid;
	wo_mby[i].by = ( cmd > 0 ) ? s->by : 0;
	wo_mby[i].how = ( cmd > 0 ) ? s->how : OB_BY_PERSON;
	for ( i = 0; i < wo_nms && ( !WOM(i).used || WOM(i).done ); i++ ) ;
	if ( i == wo_nms ) {
		tk_clr_flg(wo_ms_flg, 0);	/* nobody else is waiting */
	}
	UNLOCK();
	return cmd;
}

EXPORT ID knl_wmobj_menu_by( UINT *p_how )
{
	ID	tid = tk_get_tid(), by = 0;
	UINT	how = OB_BY_PERSON;
	INT	i;

	if ( wo_mtx > 0 ) {
		LOCK();
		for ( i = 0; i < WO_MBY; i++ ) {
			if ( wo_mby[i].tskid == tid ) {
				by = wo_mby[i].by;
				how = wo_mby[i].how;
				break;
			}
		}
		UNLOCK();
	}
	if ( p_how != NULL ) {
		*p_how = how;
	}
	return by;
}

LOCAL UD now_ms( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return ( (UD)(UW)t.hi << 32 ) | (UD)(UW)t.lo;
}

/* While the desktop asks something over a program's window, the input is its panel's */
LOCAL volatile INT	wo_quiet = 0;

/* Whether the programs are told nothing now (wminput.c: their frames are not worked either) */
EXPORT BOOL knl_wmobj_quiet( void )
{
	return (BOOL)( wo_quiet > 0 );
}

EXPORT void wm_obj_quiet( BOOL on )
{
	if ( on ) {
		wo_quiet++;
	} else if ( wo_quiet > 0 ) {
		wo_quiet--;
	}
}

/*
 * One input, addressed to a window. The pointer arriving over another
 * window is told to both, the one it left first; a press on the
 * pictogram in the band is a request to close as well as a press.
 */
/*
 * The candidates of a conversion, listed for a plain window (OB_WR_CAND):
 * a window of the window manager's own, in front and never having the
 * keys, with the standard frame and a scroll bar down its right side,
 * the names in its work area (pd_cand_draw) and the bar's knob over the
 * page shown among all the candidates. It is the system's, not the
 * program's, so every program that converts shows the same list; the
 * program only says what is in it, and turns its pages when the bar is
 * worked (OB_CAND_PREV, OB_CAND_NEXT, OB_CAND_TO).
 */
#define CAND_ATTR	( WM_ATTR_POPUP | WM_ATTR_NOFOCUS | WM_ATTR_MENU | WM_ATTR_FRAME | WM_ATTR_RBAR )

/* The window the list pop is for, 0 none: called with the lock held */
LOCAL INT cand_owner( INT pop )
{
	INT	i;

	for ( i = 1; i <= wo_nwin; i++ ) {
		if ( WOW(i).used && WOW(i).cand == pop ) {
			return i;
		}
	}
	return 0;
}

/*
 * What the bar shows: the candidates from first (from 1) of total, n of
 * them; all of them when the program says no more than it lists
 */
LOCAL void cand_bar( CONST T_OBWCAND *c, INT n, T_WMBAR *b )
{
	if ( c->first >= 1 && c->total > n && c->first + n - 1 <= c->total ) {
		b->lo = 1;
		b->hi = c->total + 1;
		b->clo = c->first;
		b->chi = c->first + n;
	} else {
		b->lo = b->clo = 0;
		b->hi = b->chi = n;
	}
}

/*
 * The list of c put up for the composition in the work area of window
 * wid, in pop when it is up already or else in a window opened for it:
 * under the composition's box or, with no room below, over it, and kept
 * on the screen. The list's window, 0 when c has no names to show, or an
 * error; with it how many names it shows and what its bar shows. The
 * lists of plain windows (cand_put) and of the boxes of panels (part.c)
 * are put up alike.
 */
EXPORT INT knl_wm_cand_show( INT wid, INT pop, CONST T_OBWCAND *c, INT *p_n, T_WMBAR *p_bar )
{
	T_WMWIN		w;
	T_DPRECT	o;
	INT		n, at, cw, ch, fw, fh, sw, sh, gid;

	/* as many of the names as are there whole, each shorter than a box's letters */
	for ( n = 0, at = 0; n < c->n && n < OB_CAND_MAX; n++ ) {
		INT	len = 0;

		while ( at + len < OB_CAND_BYTES && c->names[at + len] != 0 ) len++;
		if ( at + len >= OB_CAND_BYTES || len >= PD_CONV_TEXT ) break;
		at += len + 1;
	}
	*p_n = n;
	if ( n <= 0 ) {
		return 0;
	}
	if ( wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	/* the work area the names take, and the frame and bar round it */
	pd_cand_size(c->names, n, c->total, &cw, &ch);
	wm_frame_of(CAND_ATTR, &fw, &fh);
	{
		T_DPRECT	on;

		wm_screen_at(w.work.left + c->x, w.work.top, &on);
		sw = on.right;
		sh = on.bottom;
	}
	o.left = w.work.left + c->x;
	o.top = w.work.top + c->bottom + 2;
	if ( o.top + ch + fh > sh && w.work.top + c->top - 2 - ch - fh >= 0 ) {
		o.top = w.work.top + c->top - 2 - ch - fh;
	}
	if ( o.left + cw + fw > sw ) o.left = sw - cw - fw;
	if ( o.left < 0 ) o.left = 0;
	o.right = o.left + cw + fw;
	o.bottom = o.top + ch + fh;
	if ( pop > 0 ) {
		(void)wm_move(pop, &o);
		(void)wm_raise(pop);
	} else {
		pop = wm_open(&o, CAND_ATTR, NULL);
		if ( pop <= 0 ) {
			return ( pop < 0 ) ? (ER)pop : E_LIMIT;
		}
	}
	cand_bar(c, n, p_bar);
	(void)wm_set_bar(pop, WM_BAR_R, p_bar);
	gid = wm_gid(pop);
	if ( gid >= 0 ) {
		pd_cand_draw(gid, cw, ch, c->names, n, ( c->chosen < n ) ? c->chosen : -1, c->first, c->total);
		o.left = o.top = 0;
		o.right = cw;
		o.bottom = ch;
		(void)wm_damage(pop, &o);
	}
	wm_update();
	return pop;
}

/* The list put up, changed or taken away as c says (knl_wm_cand_show) */
LOCAL ER cand_put( INT wid, CONST T_OBWCAND *c )
{
	T_WMBAR		bar;
	INT		pop, got, n;

	LOCK();
	pop = WOW(wid).used ? WOW(wid).cand : 0;
	UNLOCK();
	got = knl_wm_cand_show(wid, pop, c, &n, &bar);
	if ( got <= 0 ) {
		if ( got == 0 && pop > 0 ) {
			LOCK();
			if ( WOW(wid).cand == pop ) WOW(wid).cand = 0;
			WOW(wid).ncand = 0;
			UNLOCK();
			(void)wm_close(pop);
			wm_update();
		}
		return ( got < 0 ) ? (ER)got : E_OK;
	}
	LOCK();
	if ( WOW(wid).used ) {
		WOW(wid).cand = got;
		WOW(wid).ncand = n;
		WOW(wid).cbar = bar;
	}
	UNLOCK();
	return E_OK;
}

/*
 * The bar of a list worked: told to the window the list is for as a
 * press on OB_WR_CAND with the code of the page asked for, the track
 * before or after the knob a page back or on, the knob carried the page
 * of the candidate it was carried to. Let go, the knob goes back to the
 * page shown until the program writes the page it turned to.
 */
LOCAL void cand_scroll( INT pop, INT owner, INT pos, UINT how )
{
	T_OBNTM	nt;
	SYSTIM	now;
	TS_UUID	u;
	T_WMBAR	b;
	UINT	code;

	LOCK();
	if ( !WOW(owner).used || WOW(owner).cand != pop ) {
		UNLOCK();
		return;
	}
	u = WOW(owner).uuid;
	b = WOW(owner).cbar;
	UNLOCK();
	if ( how == OB_SCR_DONE ) {
		(void)wm_set_bar(pop, WM_BAR_R, &b);
	}
	if ( b.lo < 1 ) {
		return;				/* the whole list on one page */
	}
	if ( how == OB_SCR_PAGE ) {
		if ( pos < b.lo || pos >= b.hi ) {
			return;			/* no page that way: the first page's or the last's */
		}
		code = ( pos < b.clo ) ? OB_CAND_PREV : OB_CAND_NEXT;
	} else {
		if ( pos < 1 ) pos = 1;
		if ( pos > (INT)OB_CAND_POS ) pos = (INT)OB_CAND_POS;
		code = OB_CAND_TO | (UINT)pos;
	}
	knl_memset(&nt, 0, sizeof(nt));
	nt.code = code;
	if ( tk_get_otm(&now) >= E_OK ) {
		nt.when = ( (UD)(UW)now.hi << 32 ) | (UD)now.lo;
	}
	knl_ob_post(&u, OB_WR_CAND, OB_E_PRESS, &nt);
}

/* The list whose knob is held, 0 none, and where its start was last told */
LOCAL INT	cand_hold = 0;
LOCAL INT	cand_hold_at = 0;

/* The knob held: carried with the pointer, and let go */
LOCAL BOOL cand_carry( CONST T_WMEV *ev, UINT event )
{
	T_WMBAR	b;
	INT	pop = cand_hold, owner, px = 0, py = 0;
	UINT	btn = 0;

	if ( pop == 0 || ( event != OB_E_MOVE && event != OB_E_RELEASE ) ) {
		return FALSE;
	}
	LOCK();
	owner = cand_owner(pop);
	UNLOCK();
	if ( event == OB_E_RELEASE ) {
		if ( ev->code != 0 ) return TRUE;
		cand_hold = 0;
		(void)wm_set_pointer(WM_PT_SELECT);
		if ( owner > 0 && wm_bar(pop, WM_BAR_R, &b) >= E_OK ) {
			cand_scroll(pop, owner, b.clo, OB_SCR_DONE);
		}
		wm_update();
		return TRUE;
	}
	if ( owner <= 0 ) {
		cand_hold = 0;			/* the list went meanwhile */
		return FALSE;
	}
	if ( ts_hid_pointer(&px, &py, &btn) >= E_OK ) {
		(void)wm_bar_drag(pop, WM_BAR_R, px, py);
		if ( wm_num(LK_SCR_LIVE, 1) != 0 && wm_bar(pop, WM_BAR_R, &b) >= E_OK && b.clo != cand_hold_at ) {
			cand_hold_at = b.clo;
			cand_scroll(pop, owner, b.clo, OB_SCR_KNOB);
		}
		wm_update();
	}
	return TRUE;
}

/*
 * A press on a list: the name under it told to the window it is for, as
 * a press on OB_WR_CAND; on its bar, the page turned (cand_scroll) or
 * the knob taken hold of
 */
LOCAL BOOL cand_press( CONST T_WMEV *ev, UINT event )
{
	T_OBNTM	nt;
	T_WMWIN	w;
	T_WMBAR	b;
	TS_UUID	u;
	INT	owner, n = 0, row = -1, hit = WM_BARHIT_NONE;
	UINT	which = 0;

	LOCK();
	owner = cand_owner(ev->wid);
	if ( owner > 0 ) {
		u = WOW(owner).uuid;
		n = WOW(owner).ncand;
	}
	UNLOCK();
	if ( owner <= 0 ) {
		return FALSE;
	}
	if ( event != OB_E_PRESS || ev->code != 0 || wm_ref(ev->wid, &w) < E_OK ) {
		return TRUE;			/* the list's own: no window under it hears it */
	}
	row = pd_cand_row(ev->x, ev->y, w.work.right - w.work.left, w.work.bottom - w.work.top, n);
	if ( row >= 0 ) {
		notice_of(ev, &nt);
		nt.code = (UINT)row;
		knl_ob_post(&u, OB_WR_CAND, OB_E_PRESS, &nt);
		return TRUE;
	}
	if ( row == PD_CAND_PREV || row == PD_CAND_NEXT ) {
		/* a page mark at the foot: as the bar's track before or after the knob */
		if ( wm_bar(ev->wid, WM_BAR_R, &b) >= E_OK ) {
			cand_scroll(ev->wid, owner, ( row == PD_CAND_PREV ) ? b.clo - 1 : b.chi, OB_SCR_PAGE);
		}
		return TRUE;
	}
	hit = wm_bar_at(ev->wid, w.work.left + ev->x, w.work.top + ev->y, &which);
	if ( hit == WM_BARHIT_NONE || which != WM_BAR_R || wm_bar(ev->wid, WM_BAR_R, &b) < E_OK ) {
		return TRUE;
	}
	if ( hit == WM_BARHIT_KNOB ) {
		cand_hold = ev->wid;
		cand_hold_at = b.clo;
		(void)wm_set_pointer(WM_PT_VGRIP);
	} else {
		cand_scroll(ev->wid, owner, ( hit == WM_BARHIT_BEFORE ) ? b.clo - 1 : b.chi, OB_SCR_PAGE);
	}
	wm_update();
	return TRUE;
}

/*
 * A button let go away from the window it went down on: that window is
 * told it was let go, at the place from its own work area (outside it),
 * so that what was begun there by the press -- shapes carried, a band
 * pulled out -- ends where the hand let go, as it would if the program
 * followed the pointer itself. ev->x, ev->y are from the work area of
 * ev->wid, or of the screen for the ground.
 */
LOCAL void release_away( CONST T_WMEV *ev )
{
	T_WMWIN	w;
	T_WMEV	up = *ev;
	INT	sx = ev->x, sy = ev->y;

	if ( ev->wid > 0 ) {
		if ( wm_ref(ev->wid, &w) < E_OK ) {
			return;
		}
		sx += w.work.left;
		sy += w.work.top;
	}
	if ( wm_ref(wo_down, &w) < E_OK ) {
		return;
	}
	up.x = sx - w.work.left;
	up.y = sy - w.work.top;
	up.wid = wo_down;
	win_post(wo_down, OB_E_RELEASE, &up);
}

/* A window made as an object that never has the keys (WM_ATTR_NOFOCUS): a screen keyboard */
LOCAL BOOL keyless( INT wid )
{
	BOOL	k;

	if ( wid < 1 || wid > wo_nwin ) {
		return FALSE;
	}
	LOCK();
	k = (BOOL)( WOW(wid).used && WOW(wid).nofocus );
	UNLOCK();
	return k;
}

/*
 * While the desktop asks something over a program's window (wm_obj_quiet)
 * the program is told nothing, but a window that never has the keys is
 * not the program asked: a screen keyboard is pressed to type into the
 * panel, and is outside the question. Its presses, moves and let-goes still reach
 * it, and a press begun on it is let go there wherever the button comes
 * up; the pointer leaving it for the program's window is told to it as
 * a leave, and the program is not told of the arrival.
 */
LOCAL BOOL quiet_passes( CONST T_WMEV *ev )
{
	INT	was;

	if ( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_KEY_UP ) {
		return FALSE;			/* the keys are the panel's */
	}
	if ( ev->wid > 0 && keyless(ev->wid) ) {
		return TRUE;
	}
	if ( ev->type == HID_EV_BTN_UP && wo_down > 0 && keyless(wo_down) ) {
		release_away(ev);
	} else if ( ev->type == HID_EV_MOVE && wo_hover > 0 && keyless(wo_hover) ) {
		was = wo_hover;
		wo_hover = 0;
		win_post(was, OB_E_LEAVE, NULL);
	}
	return FALSE;
}

EXPORT void knl_wmobj_event( CONST T_WMEV *ev )
{
	UINT	event;
	INT	was, kq = KQ_NONE;

	if ( wo_mtx <= 0 || ev == NULL ) {
		return;
	}
	if ( ev->type == HID_EV_BTN_UP && ev->code < 32 ) {
		wo_up_when[ev->code] = ev->when;	/* before any menu looks at it (knl_wmobj_menu_run) */
	}
	if ( ev->type == HID_EV_BTN_DOWN ) {
		knl_wm_press_seen(ev->when, ev->code);	/* the button a menu opened by it follows */
	}
	if ( wo_quiet > 0 && !quiet_passes(ev) ) {
		return;
	}
	switch ( ev->type ) {
	case HID_EV_BTN_DOWN:	event = OB_E_PRESS;	break;
	case HID_EV_BTN_UP:	event = OB_E_RELEASE;	break;
	case HID_EV_MOVE:	event = OB_E_MOVE;	break;
	case HID_EV_KEY_DOWN:	event = OB_E_KEY;	break;
	case HID_EV_WHEEL:	event = OB_E_WHEEL;	break;
	case HID_EV_KEY_UP:
		/*
		 * A key let go goes to the window with the keys and to no
		 * menu or panel, marked so that only a request that asked
		 * for it (OB_N_KEYUP) hears it.
		 */
		if ( ev->wid > 0 && !menu_open() ) {
			T_WMEV	up = *ev;

			up.mods |= OB_KEY_UP;
			win_post(ev->wid, OB_E_KEY, &up);
		}
		return;
	default:		return;
	}
	/*
	 * While a menu is open the pointer and the keys are the menu's: the
	 * window under it is not told of the moves over it, of the button
	 * that opened it still held, nor of the press that puts it away.
	 */
	if ( menu_open() ) {
		drive_menus(ev);
		return;
	}
	if ( cand_carry(ev, event) || ( ev->wid > 0 && cand_press(ev, event) ) ) {
		return;
	}
	/*
	 * While something is carried (its outlines on the screen), a press
	 * is the carry's -- the second button makes it a copy -- and the
	 * window under the pointer is not told of it: it would take it for
	 * a press of its own and open its menu over the carry.
	 */
	if ( event == OB_E_PRESS && knl_wm_carrying() ) {
		return;
	}
	if ( event == OB_E_PRESS ) {
		wo_down = ev->wid;
		wo_down_ms = now_ms();
	}
	if ( event == OB_E_RELEASE && wo_down > 0 && ev->wid != wo_down ) {
		release_away(ev);
	}
	if ( ev->wid == 0 ) {
		/* the window the pointer was over is left for the ground as for another window */
		if ( event != OB_E_KEY && wo_hover != 0 ) {
			was = wo_hover;
			wo_hover = 0;
			win_post(was, OB_E_LEAVE, NULL);
		}
		drive_menus(ev);		/* on the ground: only a menu cares */
		return;
	}
	if ( event != OB_E_KEY && ev->wid != wo_hover ) {
		was = wo_hover;
		wo_hover = ev->wid;
		win_post(was, OB_E_LEAVE, NULL);
		win_post(ev->wid, OB_E_ENTER, ev);
	}
	/*
	 * A button let go over a window it did not go down on ends
	 * something begun elsewhere -- links carried there and dropped --
	 * and is not a click of that window's; the window it went down on
	 * was told (release_away).
	 */
	if ( event == OB_E_KEY ) {
		kq = kq_post(ev);	/* a key into a program's window waits for the program to read up to it */
	}
	if ( kq == KQ_NONE && ( event != OB_E_RELEASE || ev->wid == wo_down ) ) {
		win_post(ev->wid, event, ev);
	}

	if ( event == OB_E_PRESS && ev->wid > 0 ) {
		T_WMWIN	w;
		INT	got = 0;
		UINT	bar = 0;

		if ( wm_ref(ev->wid, &w) >= E_OK
		  && wm_part_at(w.work.left + ev->x, w.work.top + ev->y, &got, &bar)
		     == WM_PART_PICT && got == ev->wid
		  && wm_pict_close(ev->wid, w.work.left + ev->x, w.work.top + ev->y, ev->when) ) {
			win_post(ev->wid, OB_E_CLOSE, ev);
		}
	}
	drive_menus(ev);
	drive_panels(ev, (BOOL)( kq == KQ_WAIT ));
}

/*
 * A key as the keyboard gave it, told to the windows that never have
 * the keys: OB_E_KEY marked OB_KEY_SEEN (and OB_KEY_UP when let go),
 * which only a request with OB_N_KEYSEEN hears. A screen keyboard
 * lights the keys held with it. Only a window the input could reach
 * hears it (wm_key_heard): not one that is hidden, nor one of a session
 * behind, nor any but the screen keyboard of the login and the lock
 * while their gate is on; and while the keys go into a box of hidden
 * letters, none of another program than the one that has the keys.
 */
#define WO_SEEN_MAX	8		/* windows taken at a time, so that the lock is not held while they are told */

EXPORT void knl_wmobj_key_seen( CONST T_WMEV *ev )
{
	TS_UUID	to[WO_SEEN_MAX];
	INT	wid[WO_SEEN_MAX];
	T_OBNTM	n;
	BOOL	secret;
	INT	i, at = 1, cnt;

	if ( wo_mtx <= 0 || ev == NULL
	  || ( ev->type != HID_EV_KEY_DOWN && ev->type != HID_EV_KEY_UP ) ) {
		return;
	}
	notice_of(ev, &n);
	n.x = 0;
	n.y = 0;
	n.mods |= OB_KEY_SEEN | ( ( ev->type == HID_EV_KEY_UP ) ? OB_KEY_UP : 0 );
	secret = knl_pn_secret_at(wm_focused());
	/* every screen keyboard, a few at a time */
	do {
		cnt = 0;
		LOCK();
		for ( ; at <= wo_nwin && cnt < WO_SEEN_MAX; at++ ) {
			if ( WOW(at).used && WOW(at).nofocus ) {
				to[cnt] = WOW(at).uuid;
				wid[cnt] = at;
				cnt++;
			}
		}
		UNLOCK();
		for ( i = 0; i < cnt; i++ ) {
			if ( wm_key_heard(wid[i], secret) ) {
				knl_ob_post(&to[i], -1, OB_E_KEY, &n);
			}
		}
	} while ( cnt == WO_SEEN_MAX );
}

/*
 * A button or a key pressed, wherever it goes: OB_E_PRESSED on the
 * windows made as objects that the input could reach (wm_key_heard, as
 * for OB_KEY_SEEN), a few at a time so that the lock is not held while
 * they are told. What the press is for counts the turn of what is shown
 * by turns from it, and nothing more: a key's press is told with neither
 * its key nor its modifiers, code 0, so that the keys typed into another
 * program's window are not read from it; a button's carries the button.
 */
EXPORT void knl_wmobj_press_seen( CONST T_WMEV *ev )
{
	TS_UUID	to[WO_SEEN_MAX];
	INT	wid[WO_SEEN_MAX];
	T_OBNTM	n;
	BOOL	secret;
	INT	i, at = 1, cnt;

	if ( wo_mtx <= 0 || ev == NULL
	  || ( ev->type != HID_EV_BTN_DOWN && ev->type != HID_EV_KEY_DOWN ) ) {
		return;
	}
	notice_of(ev, &n);
	n.x = 0;
	n.y = 0;
	if ( ev->type == HID_EV_KEY_DOWN ) {
		n.code = 0;
		n.mods = 0;
	}
	secret = knl_pn_secret_at(wm_focused());
	do {
		cnt = 0;
		LOCK();
		for ( ; at <= wo_nwin && cnt < WO_SEEN_MAX; at++ ) {
			if ( WOW(at).used ) {
				to[cnt] = WOW(at).uuid;
				wid[cnt] = at;
				cnt++;
			}
		}
		UNLOCK();
		for ( i = 0; i < cnt; i++ ) {
			if ( wm_key_heard(wid[i], secret) ) {
				knl_ob_post(&to[i], -1, OB_E_PRESSED, &n);
			}
		}
	} while ( cnt == WO_SEEN_MAX );
}

/* The modifiers a key typed by a screen keyboard may be held with, and the layouts it may carry */
#define WO_PUT_MODS	( 0xFFU | KM_MOD_THUMB_L | KM_MOD_THUMB_R | KM_MOD_LAYOUTS )

/* The layouts a key carries, if any, as they must be: KM_MOD_OWN with numbers there are */
LOCAL BOOL put_layouts_ok( UINT mods )
{
	if ( ( mods & KM_MOD_LAYOUTS ) == 0 ) {
		return TRUE;
	}
	return (BOOL)( ( mods & KM_MOD_OWN ) != 0
		       && ( ( mods >> KM_MOD_LATIN_SHIFT ) & 3U ) < KM_LATIN_N
		       && ( ( mods >> KM_MOD_KANA_SHIFT ) & 3U ) < KM_KANA_N );
}

/*
 * A key's press or let go, put in as if the keyboard had sent it. The
 * modifiers go with the press only: none is held on the keyboard for it,
 * and a let go that carried them would tell a window that follows the
 * keys seen (OB_N_KEYSEEN) they are still down. The layouts the key is
 * read in go with both, so that a program that reads its letter when it
 * is let go reads the same one.
 */
LOCAL ER key_put_one( UINT type, UINT code, UINT mods )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.code = code;
	e.mods = ( type == HID_EV_KEY_DOWN ) ? mods : ( mods & KM_MOD_LAYOUTS );
	return knl_hid_inject(0, &e);
}

EXPORT ER wm_obj_key_put( INT wid, UINT code, UINT mods )
{
	BOOL	nofocus, pressed, held;
	UINT	how = mods & ( WM_KEY_PUT_DOWN | WM_KEY_PUT_UP );
	UINT	other = 0, other_mods = 0;
	UD	now = now_ms();
	ER	er;

	mods &= ~how;
	if ( code == 0 || code > 0xFF || ( mods & ~WO_PUT_MODS ) != 0 || !put_layouts_ok(mods)
	  || how == ( WM_KEY_PUT_DOWN | WM_KEY_PUT_UP ) ) {
		return E_PAR;
	}
	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_ID;
	}
	LOCK();
	nofocus = ( WOW(wid).used && WOW(wid).nofocus );
	pressed = ( wo_down == wid && now - wo_down_ms <= WM_KEY_PUT_MS );
	held = ( nofocus && WOW(wid).hold_code == code );
	if ( nofocus && how == WM_KEY_PUT_UP && held ) {
		mods = WOW(wid).hold_mods;
		WOW(wid).hold_code = 0;
	} else if ( nofocus && how == WM_KEY_PUT_DOWN && ( pressed || held ) ) {
		if ( !held ) {
			other = WOW(wid).hold_code;
			other_mods = WOW(wid).hold_mods;
		}
		WOW(wid).hold_code = code;
		WOW(wid).hold_mods = mods;
	}
	UNLOCK();
	if ( !nofocus ) {
		return E_OBJ;
	}
	if ( how == WM_KEY_PUT_UP ) {
		return held ? key_put_one(HID_EV_KEY_UP, code, mods) : E_OACV;
	}
	if ( !pressed && !( how == WM_KEY_PUT_DOWN && held ) ) {
		return E_OACV;
	}
	if ( other != 0 ) {
		(void)key_put_one(HID_EV_KEY_UP, other, other_mods);
	}
	er = key_put_one(HID_EV_KEY_DOWN, code, mods);
	if ( er < E_OK || how == WM_KEY_PUT_DOWN ) {
		return er;
	}
	return key_put_one(HID_EV_KEY_UP, code, mods);
}

LOCAL void repaint( INT wid );

/*
 * A window moved. One that changed its size has lost what it showed:
 * one drawn from its drawing record is drawn again here, and one its
 * program draws directly is told to.
 */
EXPORT void knl_wmobj_moved( INT wid, BOOL resized )
{
	BOOL	drawn = FALSE, known = FALSE;

	if ( wo_mtx <= 0 || !resized || wid < 1 || wid > wo_nwin ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) {
		known = TRUE;
		drawn = ( WOW(wid).len[OB_WR_DRAW] > 0 );
	}
	UNLOCK();
	if ( !known ) {
		return;
	}
	if ( drawn ) {
		repaint(wid);
	} else {
		INT	pid;

		win_post(wid, OB_E_REDRAW, NULL);
		/* the panels placed on it are drawn again: what was drawn went with the old size */
		for ( pid = 1; pid <= wo_npnl; pid++ ) {
			if ( wm_panel_wid(pid) == wid ) {
				knl_pn_fit(pid);	/* one whose sheets scroll takes the new height */
				wm_panel_draw(pid);
			}
		}
	}
}

/*
 * A panel of the window whose tags' sheet its program draws in (P_VIEW)
 * was drawn, its ground over what the program drew there: the program
 * is told to draw again, as for a window whose size changed
 */
EXPORT void knl_wmobj_view_drawn( INT wid )
{
	if ( wo_mtx <= 0 ) {
		return;
	}
	win_post(wid, OB_E_REDRAW, NULL);
}

/*
 * Something happened to one part of a panel. A menu's items are its
 * records, so there it is the menu that is told, on the item's record;
 * a panel's parts are objects of their own.
 */
EXPORT void knl_wmobj_part( INT pid, INT i, UINT event, CONST T_WMEV *ev )
{
	T_OBNTM	n;
	TS_UUID	u;
	BOOL	menu = FALSE, known = FALSE;
	INT	recno = -1;
	UINT	how = OB_BY_PERSON;
	ID	by;

	if ( wo_mtx <= 0 || pid < 1 || pid > wo_npnl || i < 0 ) {
		return;
	}
	by = knl_pn_ope_by(&how);		/* an operation's, under the panels' lock as this is */
	(void)knl_pn_count(pid, &menu);
	LOCK();
	if ( WOP(pid).used ) {
		if ( menu ) {
			u = WOP(pid).uuid;
			recno = OB_WR_KIND + i;
			known = TRUE;
		} else if ( i < WOP(pid).npart ) {
			u = WOP(pid).part[i];
			known = TRUE;
		}
	}
	UNLOCK();
	if ( known && event == OB_E_CHANGE ) {
		knl_ob_chg_bump(&u);		/* a value changed with no record written: its serial moves on */
	}
	if ( known ) {
		notice_of(ev, &n);
		knl_ob_post_by(&u, &u, recno, event, &n, by, how);
	}
	/*
	 * What happens to a part of a panel is told to the panel too, on
	 * the record that links the part, so that a program working a
	 * whole panel asks the panel once rather than every part.
	 */
	if ( known && !menu ) {
		LOCK();
		known = WOP(pid).used;
		u = WOP(pid).uuid;
		UNLOCK();
		if ( known && event == OB_E_CHANGE ) {
			knl_ob_chg_bump(&u);
		}
		if ( known ) {
			notice_of(ev, &n);
			knl_ob_post_by(&u, &u, OB_WR_KIND + i, event, &n, by, how);
		}
	}
}

/*
 * A part's value, place or names written by a program: told to the
 * panel as a change on the record that links the part, as when the
 * person changes it, but not back to whoever wrote it (knl_ob_post_by,
 * called in the writer's task). The part
 * itself is told by the objects' layer (chg_post).
 */
LOCAL void part_written( INT pid, INT i )
{
	TS_UUID	u;
	BOOL	known = FALSE;

	LOCK();
	if ( pid >= 1 && pid <= wo_npnl && WOP(pid).used && i < WOP(pid).npart ) {
		u = WOP(pid).uuid;
		known = TRUE;
	}
	UNLOCK();
	if ( known ) {
		knl_ob_chg_bump(&u);
		knl_ob_post_by(&u, &u, OB_WR_KIND + i, OB_E_CHANGE, NULL, ts_get_pid(), OB_BY_WRITE);
	}
}

/*
 * Whether anyone asked to hear a tag of part i of panel pid pulled out
 * (OB_E_PULL), of the part or of its panel. A panel no program hears it
 * of -- the system's own -- keeps its tags as they were: a press that
 * moves on the tag still chooses it.
 */
EXPORT BOOL knl_wmobj_pulls( INT pid, INT i )
{
	TS_UUID	pu, uu;
	BOOL	known = FALSE;

	if ( wo_mtx <= 0 || pid < 1 || pid > wo_npnl || i < 0 ) {
		return FALSE;
	}
	LOCK();
	if ( WOP(pid).used && i < WOP(pid).npart ) {
		pu = WOP(pid).uuid;
		uu = WOP(pid).part[i];
		known = TRUE;
	}
	UNLOCK();
	return (BOOL)( known && ( knl_ob_taker(&uu, OB_E_PULL, NULL) || knl_ob_taker(&pu, OB_E_PULL, NULL) ) );
}

/* ---------------------------------------------------------------- drops */

/*
 * What a drop granted its taker, taken back: the drop was refused, or a
 * new one came before it was answered and it can no longer be read.
 */
LOCAL void drop_ungrant( CONST T_OBDROP *d, ID taker )
{
	INT	i;

	for ( i = 0; i < d->n; i++ ) {
		if ( d->v[i].ops != 0 ) {
			knl_ob_grant(taker, &d->v[i].target, 0);
		}
	}
}

EXPORT ID wm_obj_maker( INT wid )
{
	ID	m = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return 0;
	}
	LOCK();
	if ( WOW(wid).used ) m = WOW(wid).maker;
	UNLOCK();
	return m;
}

/*
 * Every window a program made asked to close, as its close box asks it: the
 * programs that made them, up to 'max', in 'pids'; how many. A panel or a list
 * over a window (WM_ATTR_POPUP) has no close box, and is not asked.
 */
EXPORT INT wm_obj_close_programs( ID *pids, INT max )
{
	return wm_obj_close_programs_but(pids, max, 0);
}

/*
 * A program's window asked to close (OB_E_CLOSE), as the person closing
 * it asks: E_NOEXS for no window made by a program
 */
EXPORT ER wm_obj_close_window( INT wid )
{
	T_WMWIN	w;
	ID	m = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_NOEXS;
	}
	LOCK();
	if ( WOW(wid).used ) {
		m = WOW(wid).maker;
	}
	UNLOCK();
	if ( m <= 0 || wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	win_post(wid, OB_E_CLOSE, NULL);
	return E_OK;
}

EXPORT INT wm_obj_close_programs_but( ID *pids, INT max, ID except )
{
	INT	wid, i, n = 0, nwin = wo_nwin;

	if ( wo_mtx <= 0 ) {
		return 0;
	}
	for ( wid = 1; wid <= nwin; wid++ ) {
		T_WMWIN	w;
		ID	m = 0;

		LOCK();
		if ( WOW(wid).used ) {
			m = WOW(wid).maker;
		}
		UNLOCK();
		if ( m <= 0 || m == except || wm_ref(wid, &w) < E_OK || ( w.attr & WM_ATTR_POPUP ) != 0 ) {
			continue;
		}
		win_post(wid, OB_E_CLOSE, NULL);
		for ( i = 0; i < n && pids[i] != m; i++ ) ;
		if ( i == n && n < max ) {
			pids[n++] = m;
		}
	}
	return n;
}

/* A window of its own the process still has, not a panel or a list over one: 0 none */
EXPORT INT wm_obj_program_window( ID pid )
{
	INT	wid, nwin = wo_nwin;

	if ( wo_mtx <= 0 ) {
		return 0;
	}
	for ( wid = 1; wid <= nwin; wid++ ) {
		T_WMWIN	w;
		BOOL	his;

		LOCK();
		his = (BOOL)( WOW(wid).used && WOW(wid).maker == pid );
		UNLOCK();
		if ( his && wm_ref(wid, &w) >= E_OK && ( w.attr & WM_ATTR_POPUP ) == 0 ) {
			return wid;
		}
	}
	return 0;
}

/* Whether the keys are with a question that waits: nothing else takes them from it */
LOCAL BOOL keys_asked( void )
{
	T_WMWIN	f;
	INT	was = wm_focused();

	return (BOOL)( was > 0 && wm_ref(was, &f) >= E_OK && ( f.attr & WM_ATTR_POPUP ) != 0 );
}

/*
 * Something let go on a window goes on there: it comes forward with the
 * keys, as a press on it would, before its program hears of the drop.
 * Which window had them is kept, for a drop it refuses.
 */
LOCAL void drop_activate( INT wid )
{
	T_WMWIN	w;
	INT	was = wm_focused();

	if ( keys_asked() || wm_ref(wid, &w) < E_OK
	  || ( w.attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS ) ) != 0
	  || ( ( w.attr & WM_ATTR_OWN ) == 0 && w.parent <= 0 ) ) {
		was = 0;
	} else {
		wm_raise(wid);
		if ( was == wid || wm_focus(wid) < E_OK ) {
			was = 0;
		}
		wm_update();
	}
	LOCK();
	if ( WOW(wid).used ) WOW(wid).dropback = was;
	UNLOCK();
}

/*
 * A window a program has opened takes the keys when a person's act is
 * why it opened: the first ordinary window of a process started at their
 * asking, while they have not gone on to something else; or one that a
 * program with the keys opens just after a press. Anything else opens
 * without them: a program in the background cannot take what is being
 * typed elsewhere. A panel, a sub-window, a floating window and a window
 * that never has the keys leave the ticket for the window to come.
 */
#define OPEN_FOLLOWS_MS	2000

/*
 * A window given the keys (wm_focus) whose program has a question up
 * (a pop-up of the same process, ui_dlg_open's panel) passes them to
 * the question, as a press on the program's window does while it asks:
 * the question is what the person answers next. When it goes, the keys
 * come back to this window (back).
 */
/*
 * Where the keys went, told to the screen (OB_E_FOCUS): the window, or
 * the part of a panel, whose UUID the notice carries. A window given
 * the keys again while it has them is not told again.
 */
LOCAL TS_UUID	wo_focus_told;		/* the window last told: a window's number is used again, its UUID never */

LOCAL void focus_tell( CONST TS_UUID *u, UINT what )
{
	T_OBNTM	n;

	knl_memset(&n, 0, sizeof(n));
	n.code = what;
	knl_ob_post_as(&ob_uuid_display, u, OB_REC_ANY, OB_E_FOCUS, &n);
}

LOCAL void focus_window( INT wid )
{
	TS_UUID	u;
	BOOL	tell = FALSE;

	LOCK();
	if ( WOW(wid).used && !ts_uuid_same(&WOW(wid).uuid, &wo_focus_told) ) {
		wo_focus_told = WOW(wid).uuid;
		u = WOW(wid).uuid;
		tell = TRUE;
	}
	UNLOCK();
	if ( tell ) {
		focus_tell(&u, OB_FC_WINDOW);
	}
}

EXPORT void knl_wmobj_part_focus( INT pid, INT i )
{
	TS_UUID	u;
	BOOL	tell = FALSE;

	if ( wo_mtx <= 0 || pid < 1 || pid > wo_npnl || i < 0 ) {
		return;
	}
	LOCK();
	if ( WOP(pid).used && i < WOP(pid).npart ) {
		u = WOP(pid).part[i];
		tell = TRUE;
	}
	UNLOCK();
	if ( tell ) {
		focus_tell(&u, OB_FC_PART);
	}
}

EXPORT void knl_wmobj_focused( INT wid )
{
	T_WMWIN	w;
	ID	mk = 0;
	INT	i, q = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return;
	}
	focus_window(wid);
	if ( wm_ref(wid, &w) < E_OK || ( w.attr & WM_ATTR_POPUP ) != 0 ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) mk = WOW(wid).maker;
	UNLOCK();
	if ( mk <= 0 ) {
		return;				/* the system's windows ask nothing of their own here */
	}
	for ( i = 1; i <= wo_nwin; i++ ) {
		T_WMWIN	p;
		BOOL	his;

		if ( i == wid ) continue;
		LOCK();
		his = (BOOL)( WOW(i).used && WOW(i).maker == mk );
		UNLOCK();
		if ( his && wm_ref(i, &p) >= E_OK && ( p.attr & WM_ATTR_POPUP ) != 0
		  && ( p.attr & WM_ATTR_NOFOCUS ) == 0 ) {
			q = i;			/* the latest of them */
		}
	}
	if ( q > 0 ) {
		LOCK();
		if ( WOW(q).used ) WOW(q).back = wid;
		UNLOCK();
		(void)wm_focus(q);
	}
}


/* Whether a window just made takes the keys (the ticket of the press that started its program used up) */
LOCAL BOOL open_wants( INT wid, ID maker, UINT attr, BOOL sub )
{
	INT	f;
	UINT	t;

	if ( maker <= 0 || sub || ( attr & WM_ATTR_OWN ) == 0
	  || ( attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS | WM_ATTR_FLOAT ) ) != 0 ) {
		return FALSE;
	}
	t = knl_ob_act_take(maker);
	f = wm_focused();
	return (BOOL)( !keys_asked() && ( wm_act_good(t)
				       || ( f != wid && wm_obj_maker(f) == maker && wm_act_age() < OPEN_FOLLOWS_MS ) ) );
}

LOCAL void open_activate( INT wid, ID maker, UINT attr, BOOL sub )
{
	if ( open_wants(wid, maker, attr, sub) ) {
		(void)wm_focus(wid);
	}
}

/*
 * The first ordinary window of a process started as one of a group
 * opened together (knl_ob_rank_arm: the links a window opens with it)
 * takes its place among the group's windows as it comes up, before
 * anything of it is shown: where it stands then is the place its link
 * gives it, not the moment its program happened to be ready at.
 */
LOCAL void open_rank( INT wid, ID maker, UINT attr, BOOL sub )
{
	UINT	g, r;

	if ( maker <= 0 || sub || ( attr & WM_ATTR_OWN ) == 0
	  || ( attr & ( WM_ATTR_POPUP | WM_ATTR_NOFOCUS | WM_ATTR_FLOAT ) ) != 0 ) {
		return;
	}
	g = knl_ob_rank_take(maker, &r);
	if ( g != 0 ) {
		(void)wm_set_rank(wid, g, r);
	}
}

/* What a process may do to an object: by its credentials, and what a drop granted it */
LOCAL UINT rights_of( ID pid, CONST TS_UUID *target )
{
	return knl_ob_permit_on(target, knl_ob_crd_of(pid)) | knl_ob_granted(pid, target);
}

EXPORT ER wm_obj_drop_may( INT wid, ID giver, CONST TS_UUID *target )
{
	TS_UUID	u;
	ID	taker = 0;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_PAR;
	}
	if ( wm_obj_uuid(wid, &u) < E_OK ) {
		return E_NOEXS;
	}
	if ( !knl_ob_taker(&u, OB_E_DROP, &taker) ) {
		return E_NOSPT;
	}
	if ( target != NULL
	  && ( ( rights_of(giver, target) & OB_OP_R ) != OB_OP_R
	    || ( rights_of(taker, target) & OB_OP_R ) != OB_OP_R ) ) {
		return E_OACV;
	}
	return E_OK;
}

/*
 * A question whether links would be taken: told to whoever asked
 * OB_E_ASK of the window, numbered so that an answer to one asked before
 * is not taken for this one's.
 */
LOCAL UINT	ask_count = 0;

/* The question of links, or with letters of letters, asked of the one who takes them */
LOCAL ER ask_window( INT wid, INT sx, INT sy, UINT mods, BOOL letters, UINT *p_seq )
{
	T_OBNTM	nt;
	T_WMWIN	w;
	SYSTIM	now;
	TS_UUID	u;
	ID	taker = 0;
	UINT	seq;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin || p_seq == NULL ) {
		return E_PAR;
	}
	if ( wm_obj_uuid(wid, &u) < E_OK || wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	if ( !knl_ob_taker(&u, OB_E_ASK, &taker)
	  || !knl_ob_taker(&u, letters ? OB_E_TEXT : OB_E_DROP, &taker) ) {
		return E_NOSPT;
	}
	LOCK();
	if ( ++ask_count == 0 ) {
		ask_count = 1;
	}
	seq = ask_count;
	WOW(wid).askseq = seq;
	WOW(wid).askans = 0;
	UNLOCK();
	knl_memset(&nt, 0, sizeof(nt));
	nt.code = seq;
	nt.mods = mods | ( letters ? OB_ASK_LETTERS : 0 );
	nt.x = sx - w.work.left;
	nt.y = sy - w.work.top;
	if ( tk_get_otm(&now) >= E_OK ) {
		nt.when = ( (UD)(UW)now.hi << 32 ) | (UD)now.lo;
	}
	knl_ob_post(&u, OB_WR_ASK, OB_E_ASK, &nt);
	*p_seq = seq;
	return E_OK;
}

EXPORT ER wm_obj_ask( INT wid, INT sx, INT sy, UINT mods, UINT *p_seq )
{
	return ask_window(wid, sx, sy, mods, FALSE, p_seq);
}

EXPORT ER wm_obj_ask_text( INT wid, INT sx, INT sy, UINT mods, UINT *p_seq )
{
	return ask_window(wid, sx, sy, mods, TRUE, p_seq);
}

EXPORT ER wm_obj_asked( INT wid, UINT seq )
{
	ER	er;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return E_PAR;
	}
	LOCK();
	er = ( !WOW(wid).used || WOW(wid).askseq != seq ) ? E_OBJ
	   : ( WOW(wid).askans == OB_DR_ACCEPT ) ? E_OK
	   : ( WOW(wid).askans == OB_DR_REFUSE ) ? E_NOEXS : E_TMOUT;
	UNLOCK();
	return er;
}

/* The answer to a question, written by whoever takes the window's drops */
LOCAL ER ask_answer( INT wid, CONST T_OBDRANS *an )
{
	ER	er = E_OBJ;

	if ( an->answer != OB_DR_ACCEPT && an->answer != OB_DR_REFUSE ) {
		return E_PAR;
	}
	LOCK();
	if ( WOW(wid).used && WOW(wid).askseq == an->seq && WOW(wid).askans == 0 ) {
		WOW(wid).askans = an->answer;
		er = E_OK;
	}
	UNLOCK();
	return er;
}

/*
 * byprog: the links come from the process giver, not from the person at
 * the desktop. Each must be readable by both processes, and the taker
 * gains nothing: ops only says what it already may do that the giver may
 * too. Otherwise the taker is granted what the caller may do.
 */
LOCAL ER drop_links( INT wid, INT sx, INT sy, UINT mods, CONST TS_UUID *from,
		     BOOL byprog, ID giver, CONST T_OBDROPV *v, INT n, CONST UB *words, SZ strsz )
{
	CONST T_OBCRD	*crd;
	T_OBDROP	*d, *old = NULL;
	T_WMWIN		w;
	T_OBNTM		nt;
	SYSTIM		now;
	TS_UUID		u;
	ID		taker = 0, oldtaker = 0;
	INT		i;
	BOOL		revoke = FALSE;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin || v == NULL || n <= 0 ) {
		return E_PAR;
	}
	if ( wm_obj_uuid(wid, &u) < E_OK || wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	if ( !knl_ob_taker(&u, OB_E_DROP, &taker) ) {
		return E_NOSPT;			/* nobody there takes drops */
	}
	if ( byprog ) {
		for ( i = 0; i < n; i++ ) {
			if ( wm_obj_drop_may(wid, giver, &v[i].target) == E_OACV ) {
				return E_OACV;
			}
		}
	}
	/* every link let go */
	if ( strsz < 0 || ( strsz > 0 && words == NULL ) ) {
		return E_PAR;
	}
	d = (T_OBDROP *)Kcalloc(1, OB_DROP_SIZE(n) + strsz);
	if ( d == NULL ) {
		return E_NOMEM;
	}
	d->n = n;
	d->strsz = (UINT)strsz;
	if ( strsz > 0 ) knl_memcpy(OB_DROP_WORDS(d), words, strsz);
	d->x = sx - w.work.left;
	d->y = sy - w.work.top;
	d->mods = mods;
	if ( from != NULL ) {
		INT	fw = wm_obj_wid(from);

		d->from = *from;
		LOCK();
		if ( fw >= 1 && fw <= wo_nwin && WOW(fw).used ) {
			d->fromobj = WOW(fw).shows;	/* what the links were in */
		}
		UNLOCK();
	}

	/*
	 * The taker acts on each object with the right of the one who
	 * dropped it, not with its own: it is granted what that one may do
	 * to it, but never deleting it nor changing its protection.
	 */
	crd = knl_ob_crd_of(ts_get_pid());
	for ( i = 0; i < n; i++ ) {
		d->v[i] = v[i];
		if ( byprog ) {
			d->v[i].ops = rights_of(giver, &v[i].target) & rights_of(taker, &v[i].target) & OB_DROP_OPS;
			continue;
		}
		d->v[i].ops = knl_ob_permit_on(&v[i].target, crd) & OB_DROP_OPS;
		if ( d->v[i].ops != 0 ) {
			knl_ob_grant(taker, &v[i].target, d->v[i].ops);
		}
	}

	LOCK();
	if ( !WOW(wid).used || !ts_uuid_same(&WOW(wid).uuid, &u) ) {
		UNLOCK();
		if ( !byprog ) {
			drop_ungrant(d, taker);
		}
		Kfree(d);
		return E_NOEXS;			/* it closed meanwhile */
	}
	old = WOW(wid).drop;
	if ( old != NULL && !WOW(wid).answered && WOW(wid).gave ) {
		oldtaker = WOW(wid).taker;
		revoke = TRUE;
	}
	d->seq = ++WOW(wid).seq;
	WOW(wid).drop = d;
	WOW(wid).droplen = (SZ)OB_DROP_SIZE(n) + strsz;
	WOW(wid).taker = taker;
	WOW(wid).answered = FALSE;
	WOW(wid).gave = !byprog;
	UNLOCK();
	if ( old != NULL ) {
		if ( revoke ) {
			/* only what the new one does not give again */
			for ( i = 0; i < old->n; i++ ) {
				INT	k;

				for ( k = 0; k < n && !ts_uuid_same(&old->v[i].target, &v[k].target); k++ ) ;
				if ( k == n || oldtaker != taker ) {
					knl_ob_grant(oldtaker, &old->v[i].target, 0);
				}
			}
		}
		Kfree(old);
	}

	knl_memset(&nt, 0, sizeof(nt));
	nt.code = (UINT)n;
	nt.mods = mods;
	nt.x = sx - w.work.left;
	nt.y = sy - w.work.top;
	if ( tk_get_otm(&now) >= E_OK ) {
		nt.when = ( (UD)(UW)now.hi << 32 ) | (UD)now.lo;
	}
	drop_activate(wid);
	knl_ob_post(&u, OB_WR_DROP, OB_E_DROP, &nt);

	return E_OK;
}

EXPORT ER wm_obj_drop( INT wid, INT sx, INT sy, UINT mods, CONST TS_UUID *from,
		       CONST T_OBDROPV *v, INT n, CONST UB *words, SZ strsz )
{
	return drop_links(wid, sx, sy, mods, from, FALSE, 0, v, n, words, strsz);
}

EXPORT ER wm_obj_drop_for( INT wid, INT sx, INT sy, UINT mods, CONST TS_UUID *from,
			   ID giver, CONST T_OBDROPV *v, INT n, CONST UB *words, SZ strsz )
{
	return drop_links(wid, sx, sy, mods, from, TRUE, giver, v, n, words, strsz);
}

EXPORT ER wm_obj_drop_text( INT wid, INT sx, INT sy, UINT mods, CONST TS_UUID *from,
			    CONST UB *text, INT n )
{
	T_OBDROP	*d, *old = NULL;
	T_WMWIN		w;
	T_OBNTM		nt;
	SYSTIM		now;
	TS_UUID		u;
	ID		taker = 0, oldtaker = 0;
	BOOL		revoke = FALSE;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin || text == NULL || n <= 0 ) {
		return E_PAR;
	}
	if ( wm_obj_uuid(wid, &u) < E_OK || wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	if ( !knl_ob_taker(&u, OB_E_TEXT, &taker) ) {
		return E_NOSPT;			/* nobody there takes letters */
	}
	/* every letter let go, and a nought after them */
	d = (T_OBDROP *)Kcalloc(1, sizeof(T_OBDROP) + (SZ)n + 1);
	if ( d == NULL ) {
		return E_NOMEM;
	}
	d->x = sx - w.work.left;
	d->y = sy - w.work.top;
	d->mods = mods;
	knl_memcpy(OB_DROP_LETTERS(d), text, n);
	if ( from != NULL ) {
		INT	fw = wm_obj_wid(from);

		d->from = *from;
		LOCK();
		if ( fw >= 1 && fw <= wo_nwin && WOW(fw).used ) {
			d->fromobj = WOW(fw).shows;
		}
		UNLOCK();
	}

	LOCK();
	if ( !WOW(wid).used || !ts_uuid_same(&WOW(wid).uuid, &u) ) {
		UNLOCK();
		Kfree(d);
		return E_NOEXS;			/* it closed meanwhile */
	}
	old = WOW(wid).drop;
	if ( old != NULL && !WOW(wid).answered && WOW(wid).gave ) {
		oldtaker = WOW(wid).taker;
		revoke = TRUE;
	}
	d->seq = ++WOW(wid).seq;
	WOW(wid).drop = d;
	WOW(wid).droplen = (SZ)sizeof(T_OBDROP) + (SZ)n + 1;
	WOW(wid).taker = taker;
	WOW(wid).answered = FALSE;
	WOW(wid).gave = FALSE;
	UNLOCK();
	if ( old != NULL ) {
		if ( revoke ) {
			drop_ungrant(old, oldtaker);	/* the links not taken: nothing granted any more */
		}
		Kfree(old);
	}

	knl_memset(&nt, 0, sizeof(nt));
	nt.code = 0;
	nt.mods = mods;
	nt.x = d->x;
	nt.y = d->y;
	if ( tk_get_otm(&now) >= E_OK ) {
		nt.when = ( (UD)(UW)now.hi << 32 ) | (UD)now.lo;
	}
	drop_activate(wid);
	knl_ob_post(&u, OB_WR_DROP, OB_E_DROP, &nt);

	return E_OK;
}

/*
 * The answer to a drop, written by its taker: taken or not, said on the
 * message line to the one who dropped it. A refused drop's grants go.
 */
/*
 * A bar of a window worked by the user, told to whoever asked
 * OB_E_SCROLL of it: where the bar's start is asked to go, and how.
 */
EXPORT void wm_obj_scroll( INT wid, UINT which, INT pos, UINT how )
{
	T_OBNTM	nt;
	SYSTIM	now;
	TS_UUID	u;
	BOOL	known = FALSE;

	if ( wid < 1 || wid > wo_nwin ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) {
		u = WOW(wid).uuid;
		known = TRUE;
	}
	UNLOCK();
	if ( !known ) {
		return;
	}
	if ( which == WM_BAR_R && knl_pn_scroll(wid, pos) ) {
		return;				/* the bar of a panel whose sheets scroll: the panel's own */
	}
	knl_memset(&nt, 0, sizeof(nt));
	nt.code = which;
	nt.x = pos;
	nt.y = (INT)how;
	if ( tk_get_otm(&now) >= E_OK ) {
		nt.when = ( (UD)(UW)now.hi << 32 ) | (UD)now.lo;
	}
	knl_ob_post(&u, OB_WR_BARS, OB_E_SCROLL, &nt);
}

LOCAL ER drop_answer( INT wid, CONST T_OBDRANS *an )
{
	T_OBDROP	*d, *keep = NULL;
	ID		taker = 0;
	BOOL		refuse;
	INT		back;

	if ( an->answer != OB_DR_ACCEPT && an->answer != OB_DR_REFUSE ) {
		return E_PAR;
	}
	refuse = (BOOL)( an->answer == OB_DR_REFUSE );
	LOCK();
	d = WOW(wid).drop;
	if ( !WOW(wid).used || d == NULL || d->seq != an->seq || WOW(wid).answered ) {
		UNLOCK();
		return E_OBJ;			/* not the drop there is, or answered already */
	}
	if ( refuse && WOW(wid).gave ) {
		/* the links it gave, kept to take their grants back outside the lock */
		keep = (T_OBDROP *)Kmalloc(WOW(wid).droplen);
		if ( keep == NULL ) {
			UNLOCK();
			return E_NOMEM;
		}
		knl_memcpy(keep, d, (INT)WOW(wid).droplen);
	}
	WOW(wid).answered = TRUE;
	taker = WOW(wid).taker;
	back = WOW(wid).dropback;
	WOW(wid).dropback = 0;
	UNLOCK();
	/* refused, nothing came in: the keys go back, unless the person has moved them since */
	if ( refuse && back > 0 && wm_focused() == wid ) {
		wm_raise(back);
		(void)wm_focus(back);
		wm_update();
	}
	if ( keep != NULL ) {
		drop_ungrant(keep, taker);
		Kfree(keep);
	}

	if ( an->msg[0] != 0 ) {
		(void)wm_msg_put((CONST char *)an->msg);
	} else if ( refuse ) {
		(void)wm_msg_put("このウインドウには置けません");
	}
	return E_OK;
}

/* ---------------------------------------------------------------- finding */

LOCAL INT locate( CONST TS_UUID *uuid )
{
	INT	i, k, h = 0;

	if ( wo_mtx <= 0 ) {
		return E_NOEXS;
	}
	LOCK();
	for ( i = 0; i < wo_nfr && h == 0; i++ ) {
		if ( WOF(i).used && ts_uuid_same(&WOF(i).uuid, uuid) ) {
			h = H_MAKE(H_FREE, i, 0);	/* first: placed, it is also below */
		}
	}
	for ( i = 1; i <= wo_nwin && h == 0; i++ ) {
		if ( WOW(i).used && ts_uuid_same(&WOW(i).uuid, uuid) ) {
			h = H_MAKE(H_WIN, i, 0);
		}
	}
	for ( i = 1; i <= wo_npnl && h == 0; i++ ) {
		if ( !WOP(i).used ) {
			continue;
		}
		if ( ts_uuid_same(&WOP(i).uuid, uuid) ) {
			h = H_MAKE(H_PNL, i, 0);
		}
		for ( k = 0; k < WOP(i).npart && k < WO_PART_H && h == 0; k++ ) {
			if ( ts_uuid_same(&WOP(i).part[k], uuid) ) {
				h = H_MAKE(H_PART, i, k);
			}
		}
	}
	UNLOCK();

	return ( h != 0 ) ? h : E_NOEXS;
}

/* Whether what a handle names is still there */
LOCAL BOOL alive( INT h )
{
	BOOL	yes = FALSE;

	LOCK();
	switch ( H_KIND(h) ) {
	case H_WIN:
		yes = ( H_A(h) >= 1 && H_A(h) <= wo_nwin && WOW(H_A(h)).used );
		break;
	case H_PNL:
	case H_PART:
		yes = ( H_A(h) >= 1 && H_A(h) <= wo_npnl && WOP(H_A(h)).used
		     && ( H_KIND(h) == H_PNL || H_B(h) < WOP(H_A(h)).npart ) );
		break;
	case H_FREE:
		yes = ( H_A(h) < wo_nfr && WOF(H_A(h)).used );
		break;
	default:
		break;
	}
	UNLOCK();

	return yes;
}

/* ---------------------------------------------------------------- other programs' windows */

/*
 * The process a window object is of: the one that made the window, the
 * object made on its own, or the panel a part or a menu stands on, a
 * panel the window it was opened for; 0 the system's
 */
LOCAL ID owner_of( INT h )
{
	INT	i, pid, wid;
	ID	m = 0;
	BOOL	found = FALSE;

	switch ( H_KIND(h) ) {
	case H_WIN:
		LOCK();
		if ( WOW(H_A(h)).used ) m = WOW(H_A(h)).maker;
		UNLOCK();
		return m;
	case H_FREE:
		LOCK();
		if ( WOF(H_A(h)).used ) m = WOF(H_A(h)).maker;
		UNLOCK();
		return m;
	case H_PNL:
	case H_PART:
		break;
	default:
		return 0;
	}
	pid = H_A(h);
	LOCK();
	for ( i = 0; i < wo_nfr && !found; i++ ) {
		if ( WOF(i).used && WOF(i).pid == pid && WOF(i).sub != OB_S_PART ) {
			m = WOF(i).maker;	/* the panel a program made and placed as this one */
			found = TRUE;
		}
	}
	UNLOCK();
	if ( found ) {
		return m;
	}
	wid = knl_pn_owner_wid(pid);
	return ( wid > 0 ) ? wm_obj_maker(wid) : 0;
}

EXPORT void wm_obj_peek_asker( FP_WMPEEK ask )
{
	wo_peek_ask = ask;
}

/* What is kept of process pid: PEEK_*. Under the lock. */
LOCAL UINT peek_kept( ID pid, CONST TS_UUID *proc )
{
	INT	i;

	for ( i = 0; i < WO_PEEK_MEMO; i++ ) {
		if ( wo_peek[i].state != PEEK_NONE && wo_peek[i].pid == pid && ts_uuid_same(&wo_peek[i].proc, proc) ) {
			return wo_peek[i].state;
		}
	}
	return PEEK_NONE;
}

LOCAL void peek_keep( ID pid, CONST TS_UUID *proc, UINT state )
{
	INT	i;

	LOCK();
	for ( i = 0; i < WO_PEEK_MEMO; i++ ) {
		if ( wo_peek[i].state != PEEK_NONE && wo_peek[i].pid == pid ) {
			break;
		}
	}
	if ( i == WO_PEEK_MEMO ) {
		i = wo_peek_next;
		wo_peek_next = ( wo_peek_next + 1 ) % WO_PEEK_MEMO;
	}
	wo_peek[i].pid = pid;
	wo_peek[i].proc = *proc;
	wo_peek[i].state = (UB)state;
	UNLOCK();
}

EXPORT void knl_wmobj_peek_forget( ID pid )
{
	INT	i;

	if ( wo_mtx <= 0 ) {
		return;
	}
	LOCK();
	for ( i = 0; i < WO_PEEK_MEMO; i++ ) {
		if ( wo_peek[i].pid == pid ) {
			wo_peek[i].state = PEEK_NONE;
		}
	}
	UNLOCK();
}

/*
 * What a program object says: PEEK_NO when it does not say it would
 * watch others' windows (tessronos.program.peek), the answer kept in it
 * (tessronos.program.peekAnswer) when there is one, PEEK_NONE when the
 * person is yet to be asked. Read with the process's own rights: it may
 * read the metadata of the program it runs.
 */
LOCAL UINT peek_said( CONST TS_UUID *prog )
{
	UB	b[8];
	SZ	asz = 0;
	ID	key;
	UINT	st = PEEK_NO;

	if ( knl_ob_uuid_zero(prog) || ( key = ob_opn_obj(prog, OB_OP_ATRRD) ) <= 0 ) {
		return PEEK_NO;			/* started from a file: no program object to say it */
	}
	if ( ob_get_atv(key, (CONST UB *)"tessronos.program.peek", b, sizeof(b), &asz) >= E_OK
	  && asz == 4 && b[0] == 't' && b[1] == 'r' && b[2] == 'u' && b[3] == 'e' ) {
		st = PEEK_NONE;
		asz = 0;
		if ( ob_get_atv(key, (CONST UB *)"tessronos.program.peekAnswer", b, sizeof(b), &asz) >= E_OK
		  && asz == 1 ) {
			st = ( b[0] == '1' ) ? PEEK_YES : ( b[0] == '0' ) ? PEEK_NO : PEEK_NONE;
		}
	}
	ob_cls_obj(key);
	return st;
}

/* Whether process pid may: from what is kept, or the program object, or the person when ask */
LOCAL ER peek_may( ID pid, BOOL ask )
{
	TS_UUID	proc, prog;
	UINT	st;
	ER	er;

	if ( knl_prc_uuid(pid, &proc, &prog) < E_OK ) {
		return E_OACV;
	}
	LOCK();
	st = peek_kept(pid, &proc);
	UNLOCK();
	if ( st != PEEK_NONE || !ask ) {
		return ( st == PEEK_YES ) ? E_OK : E_OACV;
	}
	if ( wo_peek_mtx > 0 ) {
		tk_loc_mtx(wo_peek_mtx, TMO_FEVR);
	}
	LOCK();
	st = peek_kept(pid, &proc);		/* asked meanwhile by another of its tasks */
	UNLOCK();
	if ( st == PEEK_NONE ) {
		st = peek_said(&prog);
		if ( st == PEEK_NONE && wo_peek_ask != NULL ) {
			er = (*wo_peek_ask)(pid);
			st = ( er >= E_OK ) ? PEEK_YES : ( er == E_OACV ) ? PEEK_NO : PEEK_NONE;
			if ( st == PEEK_NONE ) {
				DLOG(WM, (UB *)"wmobj: pid %d: watching other programs' windows not answered (%d)\n",
					  (INT)pid, (INT)er);
			}
		}
		if ( st != PEEK_NONE ) {
			peek_keep(pid, &proc, st);
		}
	}
	if ( wo_peek_mtx > 0 ) {
		tk_unl_mtx(wo_peek_mtx);
	}
	return ( st == PEEK_YES ) ? E_OK : E_OACV;
}

/* Whether a write of record recno of h needs the leave: an operation, or a part's value, place or names */
LOCAL BOOL peek_record( INT h, INT recno )
{
	if ( recno == OB_REC_ANY || recno == OB_WR_OPE ) {
		return TRUE;
	}
	if ( ( recno == OB_WR_CONTENT || recno == OB_WR_FUNC || recno == OB_WR_FCALL ) && H_KIND(h) == H_WIN ) {
		return TRUE;			/* what the program edits in it, and the functions it is lent to */
	}
	if ( recno != OB_WR_PLACE && recno != OB_WR_STATE && recno != OB_WR_KIND ) {
		return FALSE;
	}
	return (BOOL)( H_KIND(h) == H_PART || ( H_KIND(h) == H_FREE && WOF(H_A(h)).sub == OB_S_PART ) );
}

/*
 * Whether a call of 〈機能〉 the caller took lends it window h for record
 * recno (10.11.4): the window opened and watched, its content and its
 * calls read. Not its items, its parts or an operation (OB_WR_OPE).
 */
LOCAL BOOL peek_lent( INT h, INT recno )
{
	TS_UUID	u;

	if ( H_KIND(h) != H_WIN
	  || ( recno != OB_REC_ANY && recno != OB_WR_CONTENT && recno != OB_WR_FCALL ) ) {
		return FALSE;
	}
	if ( wm_obj_uuid(H_A(h), &u) < E_OK ) {
		return FALSE;
	}
	return knl_wmfunc_granted(&u, WM_FN_GRANT_WIN);
}

/*
 * Whether window h's content may be read and changed through its queue
 * by the calling process as a write of the object the window shows,
 * without the leave to look at other programs' windows: the process
 * holds a key that writes that object (opened under the object layer's
 * rights), and its program says it changes what it writes in the
 * window that shows it (tessronos.program.peekWrite). For the content
 * only: not the window's parts, operations or the watching of it.
 */
LOCAL BOOL peek_write_lent( INT h )
{
	TS_UUID	shows, proc, prog, none;
	UB	b[8];
	SZ	asz = 0;
	ID	pid = ts_get_pid(), key;
	BOOL	yes = FALSE;

	if ( pid <= 0 || H_KIND(h) != H_WIN ) {
		return FALSE;
	}
	knl_memset(&none, 0, sizeof(none));
	LOCK();
	shows = WOW(H_A(h)).shows;
	yes = WOW(H_A(h)).used;
	UNLOCK();
	if ( !yes || ts_uuid_cmp(&shows, &none) == 0 || !knl_ob_key_held(pid, &shows, OB_OP_WRITE) ) {
		return FALSE;
	}
	if ( knl_prc_uuid(pid, &proc, &prog) < E_OK || knl_ob_uuid_zero(&prog)
	  || ( key = ob_opn_obj(&prog, OB_OP_ATRRD) ) <= 0 ) {
		return FALSE;
	}
	yes = (BOOL)( ob_get_atv(key, (CONST UB *)"tessronos.program.peekWrite", b, sizeof(b), &asz) >= E_OK
		      && asz == 4 && b[0] == 't' && b[1] == 'r' && b[2] == 'u' && b[3] == 'e' );
	ob_cls_obj(key);
	return yes;
}

LOCAL ER peek_check( INT h, INT recno, BOOL ask )
{
	ID	pid = ts_get_pid();

	if ( pid <= 0 || !peek_record(h, recno) || owner_of(h) == pid ) {
		return E_OK;			/* the system's tasks, or what is the process's own */
	}
	if ( peek_lent(h, recno) ) {
		return E_OK;			/* lent it by the person's choice, for the call */
	}
	if ( recno == OB_WR_CONTENT && peek_write_lent(h) ) {
		return E_OK;			/* its content read as a write of the object it shows */
	}
	return peek_may(pid, ask);
}

EXPORT ER knl_wmobj_peek_self( void )
{
	ID	pid = ts_get_pid();

	return ( wo_mtx <= 0 || pid <= 0 ) ? E_OK : peek_may(pid, TRUE);
}

/*
 * The requests for notices process pid made with the leave taken back
 * from it: where the keys go (OB_E_FOCUS), and the windows, panels,
 * parts and menus of other programs. Its own stay. A request made again
 * asks the person again (knl_wmobj_peek). Read from the objects' layer a
 * few at a time and judged with neither lock held, each taken off only
 * if it still watches what it was read watching.
 */
#define PEEK_DROP_PIECE	16

LOCAL void peek_requests_drop( ID pid )
{
	ID	nid[PEEK_DROP_PIECE];
	TS_UUID	u[PEEK_DROP_PIECE];
	UINT	ev[PEEK_DROP_PIECE];
	INT	at = 0, n, i, h, cnt = 0;

	while ( ( n = knl_ob_ntf_list(pid, &at, nid, u, ev, PEEK_DROP_PIECE) ) > 0 ) {
		for ( i = 0; i < n; i++ ) {
			BOOL	others = FALSE;

			if ( ( ev[i] & OB_E_FOCUS ) != 0 ) {
				others = TRUE;
			} else if ( ( h = locate(&u[i]) ) >= 0 ) {
				others = (BOOL)( owner_of(h) != pid );
			}
			if ( others && knl_ob_ntf_take(nid[i], pid, &u[i]) ) cnt++;
		}
	}
	if ( cnt > 0 ) {
		DLOG(WM, (UB *)"wmobj: pid %d: %d requests for other programs' notices taken off\n", (INT)pid, cnt);
	}
}

EXPORT void knl_wmobj_peek_forget_prog( CONST TS_UUID *prog )
{
	TS_UUID	proc, pg;
	ID	pids[WO_PEEK_MEMO];
	INT	i, n = 0;

	if ( wo_mtx <= 0 || prog == NULL ) {
		return;
	}
	LOCK();
	for ( i = 0; i < WO_PEEK_MEMO; i++ ) {
		if ( wo_peek[i].state != PEEK_NONE ) pids[n++] = wo_peek[i].pid;
	}
	UNLOCK();
	/* the program of each is read outside the lock: the process layer has locks of its own */
	for ( i = 0; i < n; i++ ) {
		if ( knl_prc_uuid(pids[i], &proc, &pg) >= E_OK && ts_uuid_same(&pg, prog) ) {
			knl_wmobj_peek_forget(pids[i]);
			peek_requests_drop(pids[i]);
		}
	}
}

EXPORT ER knl_wmobj_peek( CONST TS_UUID *uuid, INT recno )
{
	INT	h;

	if ( wo_mtx <= 0 || uuid == NULL || ts_get_pid() <= 0 ) {
		return E_OK;
	}
	h = locate(uuid);
	if ( h < 0 ) {
		return E_OK;			/* gone: what was asked answers that itself */
	}
	return peek_check(h, recno, TRUE);
}

/*
 * A window's content object (OB_WR_CONTENT, design 10.11.3): said by
 * the process that made the window, or by the system, alone. A UUID of
 * zero says there is none.
 */
LOCAL ER content_write( INT h, D off, CONST void *buf, SZ size )
{
	T_OBWCONT	c;
	ID		pid = ts_get_pid();
	BOOL		zero = TRUE;
	INT		i;

	if ( off != 0 || size != (SZ)sizeof(T_OBWCONT) ) {
		return E_PAR;
	}
	if ( pid > 0 && owner_of(h) != pid ) {
		return E_OACV;
	}
	knl_memcpy(&c, buf, sizeof(c));
	for ( i = 0; i < (INT)sizeof(c.content); i++ ) {
		if ( ((UB *)&c.content)[i] != 0 ) zero = FALSE;
	}
	LOCK();
	if ( !WOW(H_A(h)).used ) {
		UNLOCK();
		return E_NOEXS;
	}
	if ( WOW(H_A(h)).has_content && zero ) wo_ncontent--;
	if ( !WOW(H_A(h)).has_content && !zero ) wo_ncontent++;
	WOW(H_A(h)).has_content = !zero;
	if ( zero ) {
		knl_memset(&WOW(H_A(h)).content, 0, sizeof(T_OBWCONT));
	} else {
		WOW(H_A(h)).content = c;
	}
	UNLOCK();
	return E_OK;
}

/*
 * The other objects a window shows (OB_WR_ALSO): written whole by the
 * process that made the window, or by the system; an empty write takes
 * them all away
 */
LOCAL ER also_write( INT h, D off, CONST void *buf, SZ size )
{
	ID	pid = ts_get_pid();
	INT	n = (INT)( size / (SZ)sizeof(TS_UUID) );
	TS_UUID	*t = NULL, *old;

	if ( off != 0 || size % (SZ)sizeof(TS_UUID) != 0 || n > OB_ALSO_MAX ) {
		return E_PAR;
	}
	if ( pid > 0 && owner_of(h) != pid ) {
		return E_OACV;
	}
	if ( n > 0 ) {
		t = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n);
		if ( t == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(t, buf, sizeof(TS_UUID) * (SZ)n);
	}
	LOCK();
	if ( !WOW(H_A(h)).used ) {
		UNLOCK();
		if ( t != NULL ) Kfree(t);
		return E_NOEXS;
	}
	old = WOW(H_A(h)).also;
	WOW(H_A(h)).also = t;
	WOW(H_A(h)).nalso = n;
	UNLOCK();
	if ( old != NULL ) Kfree(old);
	return E_OK;
}

/*
 * An object a process opens or watches that is a window's content
 * object: another program's only with the leave to look at other
 * programs' windows, asked as knl_wmobj_peek asks. E_OK for anything
 * that is no window's content.
 */
EXPORT ER knl_wmobj_content_peek( CONST TS_UUID *uuid )
{
	TS_UUID	win;
	INT	i, h;
	BOOL	found = FALSE;

	if ( wo_mtx <= 0 || uuid == NULL || ts_get_pid() <= 0 || wo_ncontent <= 0 ) {
		return E_OK;
	}
	if ( knl_wmfunc_granted(uuid, WM_FN_GRANT_CONTENT) ) {
		return E_OK;			/* a call of 〈機能〉 taken on its window */
	}
	LOCK();
	for ( i = 1; i <= wo_nwin && !found; i++ ) {
		if ( WOW(i).used && WOW(i).has_content && ts_uuid_same(&WOW(i).content.content, uuid) ) {
			win = WOW(i).uuid;
			found = TRUE;
		}
	}
	UNLOCK();
	if ( !found || ( h = locate(&win) ) < 0 ) {
		return E_OK;
	}
	if ( owner_of(h) != ts_get_pid() && peek_write_lent(h) ) {
		return E_OK;			/* a write of the object the window shows */
	}
	return peek_check(h, OB_REC_ANY, TRUE);
}

/*
 * A queue a process opens that is the queue of requests of a window's
 * content (T_OBWCONT.reqq): the window's own program opens it as it
 * will; another program only to write, as one that may look at other
 * programs' windows -- the same leave as reading the content, since
 * what it asks is done as an operation of the window's program, as an
 * operation written to a part is (OB_WR_OPE). What others ask is read
 * by the owner alone, so that nobody takes another's requests.
 */
EXPORT ER knl_wmobj_reqq_peek( CONST TS_UUID *uuid, UINT ops )
{
	TS_UUID	win;
	INT	i, h;
	ID	pid = ts_get_pid();
	BOOL	found = FALSE;

	if ( wo_mtx <= 0 || uuid == NULL || pid <= 0 || wo_ncontent <= 0 ) {
		return E_OK;
	}
	LOCK();
	for ( i = 1; i <= wo_nwin && !found; i++ ) {
		if ( WOW(i).used && WOW(i).has_content && ts_uuid_same(&WOW(i).content.reqq, uuid) ) {
			win = WOW(i).uuid;
			found = TRUE;
		}
	}
	UNLOCK();
	if ( !found || ( h = locate(&win) ) < 0 || owner_of(h) == pid ) {
		return E_OK;
	}
	if ( ( ops & ~OB_OP_WRITE ) != 0 ) {
		return E_OACV;
	}
	if ( knl_wmfunc_granted(uuid, WM_FN_GRANT_REQQ) ) {
		return E_OK;			/* a call of 〈機能〉 taken on its window: written only, as above */
	}
	if ( peek_write_lent(h) ) {
		return E_OK;			/* a write of the object the window shows: written only, as above */
	}
	return peek_check(h, OB_REC_ANY, TRUE);
}

/* The UUID of what a handle names: FALSE when it is gone */
LOCAL BOOL uuid_of( INT h, TS_UUID *u )
{
	BOOL	yes = FALSE;

	if ( !alive(h) ) {
		return FALSE;
	}
	LOCK();
	switch ( H_KIND(h) ) {
	case H_WIN:	*u = WOW(H_A(h)).uuid;	yes = WOW(H_A(h)).used;	break;
	case H_PNL:	*u = WOP(H_A(h)).uuid;	yes = WOP(H_A(h)).used;	break;
	case H_PART:
		if ( WOP(H_A(h)).used && H_B(h) < WOP(H_A(h)).npart ) {
			*u = WOP(H_A(h)).part[H_B(h)];
			yes = TRUE;
		}
		break;
	case H_FREE:	*u = WOF(H_A(h)).uuid;	yes = WOF(H_A(h)).used;	break;
	default:	break;
	}
	UNLOCK();
	return yes;
}

LOCAL BOOL is_menu( INT h )
{
	BOOL	menu = FALSE;

	return ( H_KIND(h) == H_PNL && knl_pn_count(H_A(h), &menu) >= 0 && menu );
}

LOCAL UINT sub_of( INT h )
{
	switch ( H_KIND(h) ) {
	case H_WIN:	return OB_S_WINDOW;
	case H_PART:	return OB_S_PART;
	case H_FREE:	return WOF(H_A(h)).sub;
	default:	return is_menu(h) ? OB_S_MENU : OB_S_PANEL;
	}
}

LOCAL INT nrec_of( INT h )
{
	INT	n = 0;

	if ( H_KIND(h) == H_WIN ) {
		return OB_WR_ALSO + 1;		/* and the drop record, the bars, the candidates, the question, the BOs,
						   the content, the items of 〈機能〉 and their calls, the other objects shown */
	}
	if ( H_KIND(h) == H_PART ) {
		return OB_WR_TAGS + 1;		/* and a selector's names, a panel of tags' tags */
	}
	if ( H_KIND(h) != H_PNL ) {
		return WO_NREC;
	}
	LOCK();
	if ( WOP(H_A(h)).used ) {
		n = WOP(H_A(h)).npart;
	}
	UNLOCK();

	return WO_NREC + n;
}

LOCAL WOPRT *prt_slot( INT h )
{
	return ( H_KIND(h) == H_WIN ) ? &WOW(H_A(h)).prt
	     : ( H_KIND(h) == H_FREE ) ? &WOF(H_A(h)).prt : &WOP(H_A(h)).prt;
}

/* A part of a panel copied out, in memory the caller frees */
LOCAL T_WMPART *part_copy( INT pid, INT i )
{
	T_WMPART	*pt = (T_WMPART *)Kmalloc(sizeof(T_WMPART));

	if ( pt != NULL && knl_pn_part(pid, i, pt) < E_OK ) {
		Kfree(pt);
		pt = NULL;
	}
	return pt;
}

/* Whether a part's state is text rather than a number */
LOCAL BOOL part_is_text( CONST T_WMPART *pt )
{
	UINT	k = WM_PT_KIND(pt->type);

	return (BOOL)( k == TB_PARTS || k == XB_PARTS || k == NB_PARTS || k == SB_PARTS );
}

LOCAL INT str_len( CONST UB *s, INT max )
{
	INT	n = 0;

	while ( n < max && s[n] != 0 ) n++;
	return n;
}

/* ---------------------------------------------------------------- records */

/*
 * A record's bytes, made afresh into memory the caller frees. What the
 * window layer holds is asked of it each time, so what is read is what
 * is on the screen.
 */
LOCAL ER rec_bytes( INT h, INT recno, UB **p_buf, SZ *p_len )
{
	UB		*b = NULL;
	SZ		n = 0;
	T_WMPART	*pt;
	ER		er = E_OK;

	*p_buf = NULL;
	*p_len = 0;
	if ( recno < 0 || recno >= nrec_of(h) ) {
		return E_NOEXS;
	}
	if ( recno == OB_WR_DRAW || recno == OB_WR_SHAPE ) {
		if ( H_KIND(h) != H_WIN ) {
			return E_OK;			/* a panel draws itself */
		}
		LOCK();
		n = WOW(H_A(h)).len[recno];
		if ( n > 0 ) {
			b = (UB *)Kmalloc(n);
			if ( b != NULL ) {
				knl_memcpy(b, WOW(H_A(h)).rec[recno], (INT)n);
			}
		}
		UNLOCK();
		if ( n > 0 && b == NULL ) {
			return E_NOMEM;
		}
		*p_buf = b;
		*p_len = n;
		return E_OK;
	}
	if ( H_KIND(h) == H_WIN && ( recno == OB_WR_FUNC || recno == OB_WR_FCALL ) ) {
		SZ	max = ( recno == OB_WR_FUNC ) ? (SZ)sizeof(T_OBWFITEM) * OB_FN_ITEMS
						  : (SZ)sizeof(T_OBWFCALL) * OB_FN_CALLS;

		b = (UB *)Kmalloc(max);
		if ( b == NULL ) {
			return E_NOMEM;
		}
		er = knl_wmfunc_read(H_A(h), recno, b, max, &n);
		if ( er < E_OK || n == 0 ) {
			Kfree(b);
			return er;
		}
		*p_buf = b;
		*p_len = n;
		return E_OK;
	}
	if ( H_KIND(h) == H_WIN && recno == OB_WR_ALSO ) {
		TS_UUID	*t;
		INT	n;

		LOCK();
		n = WOW(H_A(h)).nalso;
		UNLOCK();
		if ( n <= 0 ) {
			return E_OK;		/* none: an empty record */
		}
		t = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n);
		if ( t == NULL ) {
			return E_NOMEM;
		}
		LOCK();
		if ( WOW(H_A(h)).nalso < n ) n = WOW(H_A(h)).nalso;	/* fewer since: as many as there are */
		if ( n > 0 ) knl_memcpy(t, WOW(H_A(h)).also, sizeof(TS_UUID) * (SZ)n);
		UNLOCK();
		if ( n <= 0 ) {
			Kfree(t);
			return E_OK;
		}
		*p_buf = (UB *)t;
		*p_len = sizeof(TS_UUID) * (SZ)n;
		return E_OK;
	}
	if ( H_KIND(h) == H_WIN && recno == OB_WR_CONTENT ) {
		T_OBWCONT	*c = (T_OBWCONT *)Kmalloc(sizeof(T_OBWCONT));
		BOOL		has;

		if ( c == NULL ) {
			return E_NOMEM;
		}
		LOCK();
		has = WOW(H_A(h)).has_content;
		*c = WOW(H_A(h)).content;
		UNLOCK();
		if ( !has ) {
			Kfree(c);		/* none said: an empty record */
			return E_OK;
		}
		*p_buf = (UB *)c;
		*p_len = sizeof(*c);
		return E_OK;
	}
	if ( recno == OB_WR_PLACE ) {
		T_OBWPOS	*wp = (T_OBWPOS *)Kmalloc(sizeof(T_OBWPOS));

		if ( wp == NULL ) {
			return E_NOMEM;
		}
		knl_memset(wp, 0, sizeof(*wp));
		wm_screen(&wp->sw, &wp->sh);
		if ( H_KIND(h) == H_WIN ) {
			T_WMWIN	w;

			er = wm_ref(H_A(h), &w);
			wp->left = w.outer.left;
			wp->top = w.outer.top;
			wp->right = w.outer.right;
			wp->bottom = w.outer.bottom;
			wp->wleft = w.work.left;
			wp->wtop = w.work.top;
			wp->wright = w.work.right;
			wp->wbottom = w.work.bottom;
			wp->z = w.z;
			wp->flags = w.visible ? OB_WP_SHOWN : 0;
			if ( er >= E_OK && wm_full_is(H_A(h)) ) {
				wp->flags |= OB_WP_FULL;
			}
			if ( er >= E_OK && wm_focused() == H_A(h) ) {
				wp->flags |= OB_WP_FOCUS;	/* the keys go to it */
			}
		} else if ( H_KIND(h) == H_PNL ) {
			T_DPRECT	r;
			INT		wid = wm_panel_wid(H_A(h));

			er = wm_panel_rect(H_A(h), &r);
			wp->left = r.left;
			wp->top = r.top;
			wp->right = r.right;
			wp->bottom = r.bottom;
			wp->flags = OB_WP_SHOWN;
			LOCK();
			if ( wid >= 1 && wid <= wo_nwin && WOW(wid).used ) {
				wp->parent = WOW(wid).uuid;
			}
			UNLOCK();
		} else {
			pt = part_copy(H_A(h), H_B(h));
			if ( pt == NULL ) {
				er = E_NOEXS;
			} else {
				wp->left = pt->r.left;
				wp->top = pt->r.top;
				wp->right = pt->r.right;
				wp->bottom = pt->r.bottom;
				if ( WM_PT_KIND(pt->type) == TG_PARTS ) {
					/* a panel of tags: its sheet, in the panel */
					wp->wleft = pt->inner.left;
					wp->wtop = pt->inner.top;
					wp->wright = pt->inner.right;
					wp->wbottom = pt->inner.bottom;
				}
				wp->flags = knl_pn_flags(H_A(h), H_B(h));
				Kfree(pt);
			}
			LOCK();
			wp->parent = WOP(H_A(h)).uuid;
			UNLOCK();
		}
		if ( er < E_OK ) {
			Kfree(wp);
			return er;
		}
		*p_buf = (UB *)wp;
		*p_len = sizeof(*wp);
		return E_OK;
	}
	if ( recno == OB_WR_STATE ) {
		if ( H_KIND(h) != H_PART ) {
			return E_OK;
		}
		/* as long as the state is: asked again with room for it all when the first was short */
		INT	room = WM_LABEL_MAX;

		for ( ;; ) {
			b = (UB *)Kmalloc((SZ)room);
			if ( b == NULL ) {
				return E_NOMEM;
			}
			n = knl_pn_state(H_A(h), H_B(h), b, room);
			if ( n < 0 ) {
				Kfree(b);
				return (ER)n;
			}
			if ( n <= room ) {
				break;
			}
			Kfree(b);
			room = n;
		}
		*p_buf = b;
		*p_len = n;
		return E_OK;
	}
	if ( H_KIND(h) == H_PART && recno == OB_WR_TAGS ) {
		/* a panel of tags: the tags that can be seen now, empty for another part */
		/* as many as it has: a tag is one of its names */
		T_WMPART *tp = part_copy(H_A(h), H_B(h));
		INT	nt = ( tp != NULL && tp->count > 0 ) ? tp->count : 1;
		T_OBTAG	*tg;

		if ( tp != NULL ) Kfree(tp);
		tg = (T_OBTAG *)Kmalloc(sizeof(T_OBTAG) * (SZ)nt);
		if ( tg == NULL ) {
			return E_NOMEM;
		}
		nt = knl_pn_tags(H_A(h), H_B(h), tg, nt);
		if ( nt <= 0 ) {
			Kfree(tg);
			return ( nt < 0 ) ? (ER)nt : E_OK;
		}
		*p_buf = (UB *)tg;
		*p_len = (SZ)sizeof(T_OBTAG) * nt;
		return E_OK;
	}
	if ( H_KIND(h) == H_PART ) {
		/* a selector's names, each ending in a nought */
		CONST UB	*e;

		pt = part_copy(H_A(h), H_B(h));
		if ( pt == NULL ) {
			return E_NOEXS;
		}
		if ( pt->count > 0 && ( WM_PT_KIND(pt->type) == WS_PARTS || WM_PT_KIND(pt->type) == SS_PARTS
				    || WM_PT_KIND(pt->type) == WM_PT_POPUP ) ) {
			/* as many bytes as the names take, copied as they are now */
			n = knl_pn_names(H_A(h), H_B(h), &b);
			if ( n < 0 ) {
				Kfree(pt);
				return (ER)n;
			}
		}
		(void)e;
		Kfree(pt);
		*p_buf = b;
		*p_len = n;
		return E_OK;
	}

	if ( H_KIND(h) == H_WIN && recno == OB_WR_BARS ) {
		T_OBWBARS	*bs = (T_OBWBARS *)Kmalloc(sizeof(T_OBWBARS));
		UINT		i;

		if ( bs == NULL ) {
			return E_NOMEM;
		}
		knl_memset(bs, 0, sizeof(*bs));
		for ( i = 0; i < OB_BAR_MAX && i < WM_BAR_MAX; i++ ) {
			T_WMBAR	b;

			if ( wm_bar(H_A(h), i, &b) >= E_OK ) {
				bs->bar[i].lo = b.lo;
				bs->bar[i].hi = b.hi;
				bs->bar[i].clo = b.clo;
				bs->bar[i].chi = b.chi;
			}
		}
		*p_buf = (UB *)bs;
		*p_len = sizeof(*bs);
		return E_OK;
	}
	if ( H_KIND(h) == H_WIN && ( recno == OB_WR_CAND || recno == OB_WR_ASK ) ) {
		return E_OK;			/* written only: nothing to read */
	}
	if ( H_KIND(h) == H_WIN && recno == OB_WR_GSURF ) {
		T_OBWGSTAT	*st = (T_OBWGSTAT *)Kmalloc(sizeof(T_OBWGSTAT));

		if ( st == NULL ) {
			return E_NOMEM;
		}
		er = wm_gsurf_ref(H_A(h), st);
		if ( er < E_OK ) {
			Kfree(st);
			return er;
		}
		*p_buf = (UB *)st;
		*p_len = sizeof(*st);
		return E_OK;
	}
	if ( H_KIND(h) == H_WIN ) {
		/* the latest drop, empty when there has been none */
		LOCK();
		if ( WOW(H_A(h)).drop != NULL ) {
			n = WOW(H_A(h)).droplen;
			b = (UB *)Kmalloc(n);
			if ( b != NULL ) {
				knl_memcpy(b, WOW(H_A(h)).drop, (INT)n);
			}
		}
		UNLOCK();
		if ( n > 0 && b == NULL ) {
			return E_NOMEM;
		}
		*p_buf = b;
		*p_len = n;
		return E_OK;
	}

	/* a panel's links, a menu's items */
	if ( is_menu(h) ) {
		/* the item's words whole */
		n = knl_pn_label(H_A(h), recno - OB_WR_KIND, &b);
		if ( n < 0 ) {
			return ( n == E_NOMEM ) ? E_NOMEM : E_NOEXS;
		}
	} else {
		n = sizeof(TS_UUID);
		b = (UB *)Kmalloc(n);
		if ( b != NULL ) {
			LOCK();
			knl_memcpy(b, &WOP(H_A(h)).part[recno - OB_WR_KIND], (INT)n);
			UNLOCK();
		}
	}
	if ( b == NULL ) {
		return E_NOMEM;
	}
	*p_buf = b;
	*p_len = n;
	return E_OK;
}

/* A menu item's state, as its record's subtype says it */
LOCAL UINT item_state( INT pid, INT i )
{
	T_WMPART	*pt = part_copy(pid, i);
	UINT		s = 0;

	if ( pt == NULL ) {
		return 0;
	}
	if ( ( pt->type & P_DISABLE ) != 0 ) s |= OB_MI_GREY;
	if ( pt->value != 0 ) s |= OB_MI_TICK;
	if ( ( pt->type & P_NOW ) != 0 ) s |= OB_MI_NOW;
	if ( WM_PT_KIND(pt->type) == WM_PT_LABEL ) s |= OB_MI_LINE;
	if ( pt->sub > 0 ) s |= OB_MI_SUB;
	Kfree(pt);

	return s;
}

LOCAL ER fr_lrc( INT h, T_OBREC *buf, INT n, INT *p_cnt );
LOCAL ER fr_bytes( INT h, INT recno, UB **p_buf, SZ *p_len );
LOCAL ER fr_wri( INT h, INT recno, D off, CONST void *buf, SZ size );
LOCAL ER fr_trn( INT h, INT recno, UD size );

LOCAL ER wo_lrc( INT h, T_OBREC *buf, INT n, INT *p_cnt )
{
	INT	i, nrec, cnt = 0;

	if ( !alive(h) ) {
		return E_NOEXS;
	}
	if ( H_KIND(h) == H_FREE ) {
		return fr_lrc(h, buf, n, p_cnt);
	}
	nrec = nrec_of(h);
	for ( i = 0; i < nrec && cnt < n; i++ ) {
		UB	*b;
		SZ	len = 0;

		buf[cnt].recno = i;
		buf[cnt].sub = 0;
		if ( i <= OB_WR_SHAPE ) {
			buf[cnt].rt = OB_RT_TAD;
		} else if ( i < OB_WR_KIND || H_KIND(h) == H_WIN ) {
			buf[cnt].rt = OB_RT_SYSDATA;
		} else if ( is_menu(h) ) {
			buf[cnt].rt = OB_RT_TAD;
			buf[cnt].sub = item_state(H_A(h), i - OB_WR_KIND);
		} else {
			buf[cnt].rt = OB_RT_LINK;
		}
		if ( rec_bytes(h, i, &b, &len) >= E_OK && b != NULL ) {
			Kfree(b);
		}
		buf[cnt].size = (UD)len;
		cnt++;
	}
	*p_cnt = cnt;

	return E_OK;
}

LOCAL ER wo_rea( INT h, INT recno, D off, void *buf, SZ size, SZ *p_asize, BOOL nowait )
{
	UB	*b;
	SZ	len, n = 0;
	ER	er;

	(void)nowait;
	if ( !alive(h) ) {
		return E_NOEXS;
	}
	if ( off < 0 || size < 0 ) {
		return E_PAR;
	}
	/* another program's content and 〈機能〉: only with the leave asked for before the read (svc_rea_rec) */
	if ( H_KIND(h) == H_WIN && ( recno == OB_WR_CONTENT || recno == OB_WR_FUNC || recno == OB_WR_FCALL )
	  && ( er = peek_check(h, recno, FALSE) ) < E_OK ) {
		return er;
	}
	er = ( H_KIND(h) == H_FREE ) ? fr_bytes(h, recno, &b, &len)
				     : rec_bytes(h, recno, &b, &len);
	if ( er < E_OK ) {
		return er;
	}
	if ( off < len ) {
		n = len - (SZ)off;
		if ( n > size ) n = size;
		knl_memcpy(buf, b + off, (INT)n);
	}
	if ( b != NULL ) Kfree(b);
	if ( p_asize != NULL ) {
		*p_asize = n;
	}
	return E_OK;
}

/* A window drawn from its drawing record, and shown */
LOCAL void repaint( INT wid )
{
	T_WMWIN		w;
	T_DPRECT	r;
	UB		*text = NULL;
	SZ		len;
	INT		gid = wm_gid(wid);

	if ( gid < 0 || wm_ref(wid, &w) < E_OK ) {
		return;
	}
	r.left = 0;
	r.top = 0;
	r.right = w.work.right - w.work.left;
	r.bottom = w.work.bottom - w.work.top;

	LOCK();
	len = WOW(wid).used ? WOW(wid).len[OB_WR_DRAW] : 0;
	if ( len > 0 ) {
		text = (UB *)Kmalloc(len);
		if ( text != NULL ) {
			knl_memcpy(text, WOW(wid).rec[OB_WR_DRAW], (INT)len);
		}
	}
	UNLOCK();
	if ( wo_paint != NULL ) {
		(void)wo_paint(gid, &r, text, ( text != NULL ) ? len : 0);
	} else {
		dp_fill_rect(gid, &r, wm_look(WM_LOOK_WORK));
	}
	if ( text != NULL ) {
		Kfree(text);
	}
	wm_damage(wid, &r);
	wm_update();
}

/*
 * A window's outline from its shape record: whatever the figure draws,
 * over the whole window. An empty record gives the rectangle back.
 */
LOCAL ER reshape( INT wid )
{
	T_WMWIN	w;
	T_DPRGN	*rgn = NULL;
	UB	*fig = NULL;
	SZ	len;
	ER	er;

	if ( wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	LOCK();
	len = WOW(wid).used ? WOW(wid).len[OB_WR_SHAPE] : 0;
	if ( len > 0 ) {
		fig = (UB *)Kmalloc(len);
		if ( fig != NULL ) {
			knl_memcpy(fig, WOW(wid).rec[OB_WR_SHAPE], (INT)len);
		}
	}
	UNLOCK();
	if ( len > 0 && fig == NULL ) {
		return E_NOMEM;
	}
	if ( fig == NULL ) {
		er = wm_set_shape(wid, NULL);
	} else if ( wo_shape == NULL ) {
		er = E_NOSPT;			/* nothing here reads a figure */
	} else {
		er = wo_shape(fig, len, w.outer.right - w.outer.left,
			      w.outer.bottom - w.outer.top, &rgn);
		if ( er >= E_OK ) {
			er = wm_set_shape(wid, rgn);
		}
		dp_rgn_free(rgn);
	}
	if ( fig != NULL ) {
		Kfree(fig);
	}
	wm_update();

	return er;
}

/* A drawing or a shape written: the bytes kept grow to hold it */
LOCAL ER keep_bytes( INT wid, INT which, D off, CONST void *buf, SZ size )
{
	WOWIN	*w = &WOW(wid);
	SZ	need = (SZ)off + size;
	UB	*nb = NULL;

	if ( off < 0 || size < 0 || need > WO_REC_MAX ) {
		return E_PAR;
	}
	LOCK();
	if ( !w->used ) {
		UNLOCK();
		return E_NOEXS;
	}
	if ( off > w->len[which] ) {
		UNLOCK();
		return E_PAR;			/* no gap is left in a record */
	}
	if ( need > w->len[which] ) {
		UNLOCK();
		nb = (UB *)Kmalloc(need);	/* not under the lock */
		if ( nb == NULL ) {
			return E_NOMEM;
		}
		LOCK();
		if ( !w->used ) {
			UNLOCK();
			Kfree(nb);
			return E_NOEXS;
		}
		if ( w->len[which] > 0 ) {
			knl_memcpy(nb, w->rec[which], (INT)w->len[which]);
		}
		if ( w->rec[which] != NULL ) {
			Kfree(w->rec[which]);
		}
		w->rec[which] = nb;
		w->len[which] = need;
	}
	knl_memcpy(w->rec[which] + off, buf, (INT)size);
	UNLOCK();

	return E_OK;
}

LOCAL BOOL panel_seen( INT pid );
LOCAL void panels_draw_on( INT wid );

/*
 * Record OB_WR_GSURF written (ts/ob.h): the BOs taken by the writer's
 * keys to their objects, each needing the right to read it, and handed
 * to the window manager, which holds its own references to them.
 */
LOCAL ER gsurf_write( INT wid, D off, CONST void *buf, SZ size )
{
	T_OBWGSURF	*g;
	T_GPUBO		*bo[OB_GS_BUFS];
	T_DPRECT	r[OB_GS_RECTS];
	ID		pid = ts_get_pid();
	INT		i;
	ER		er = E_PAR;

	if ( off != 0 || size < (SZ)sizeof(UINT) ) {
		return E_PAR;
	}
	g = (T_OBWGSURF *)Kcalloc(1, sizeof(T_OBWGSURF));
	if ( g == NULL ) {
		return E_NOMEM;
	}
	knl_memcpy(g, buf, (INT)( ( size < (SZ)sizeof(*g) ) ? size : (SZ)sizeof(*g) ));
	switch ( g->op ) {
	case OB_GS_SET:
		if ( g->format != OB_GS_XRGB8888 ) {
			break;
		}
		for ( i = 0; i < OB_GS_BUFS; i++ ) {
			bo[i] = NULL;
		}
		for ( i = 0, er = E_OK; i < OB_GS_BUFS && er >= E_OK; i++ ) {
			er = knl_gpu_bo_of_key(g->bo[i], OB_OP_READ, &bo[i]);
		}
		if ( er >= E_OK ) {
			er = wm_gsurf_set(wid, pid, bo, g->w, g->h, g->pitch);
		}
		for ( i = 0; i < OB_GS_BUFS; i++ ) {
			if ( bo[i] != NULL ) {
				knl_gpu_bo_put(bo[i]);
			}
		}
		break;
	case OB_GS_SHOW:
		if ( g->nrect < 0 || g->nrect > OB_GS_RECTS ) {
			break;
		}
		for ( i = 0; i < g->nrect; i++ ) {
			r[i].left = g->rect[i].left;
			r[i].top = g->rect[i].top;
			r[i].right = g->rect[i].right;
			r[i].bottom = g->rect[i].bottom;
		}
		er = wm_gsurf_show(wid, pid, g->idx, g->serial, r, g->nrect);
		break;
	case OB_GS_DROP:
		er = wm_gsurf_drop(wid, pid);
		break;
	default:
		break;
	}
	Kfree(g);
	return er;
}

/* A BO shown in a window's work area (OB_WR_GSURF), told to whoever asked: code the BO, x the serial */
EXPORT void knl_wmobj_gsurf_shown( INT wid, INT idx, UW serial )
{
	T_OBNTM	nt;
	SYSTIM	now;
	TS_UUID	u;
	BOOL	known = FALSE;

	if ( wo_mtx <= 0 || wid < 1 || wid > wo_nwin ) {
		return;
	}
	LOCK();
	if ( WOW(wid).used ) {
		u = WOW(wid).uuid;
		known = TRUE;
	}
	UNLOCK();
	if ( !known ) {
		return;
	}
	knl_memset(&nt, 0, sizeof(nt));
	nt.code = (UINT)idx;
	nt.x = (INT)serial;
	if ( tk_get_otm(&now) >= E_OK ) {
		nt.when = ( (UD)(UW)now.hi << 32 ) | (UD)now.lo;
	}
	knl_ob_post(&u, OB_WR_GSURF, OB_E_CHANGE, &nt);
}

LOCAL INT fr_placed( INT h );

/*
 * A menu's item chosen by an operation: the program waiting for the
 * menu (knl_wmobj_menu_run) answered as a click on the row answers it,
 * and a menu placed on a window that is an object closed as a click
 * there closes it (drive_panels).
 */
LOCAL void menu_chosen( INT pid, INT cmd, ID by )
{
	INT	root = knl_pn_menu_root(pid), i, pwid;
	BOOL	waited = FALSE, driven;

	LOCK();
	for ( i = 0; i < wo_nms; i++ ) {
		if ( WOM(i).used && !WOM(i).done && WOM(i).pid == root ) {
			WOM(i).by = by;
			WOM(i).how = OB_BY_OPE;
			menu_done(&WOM(i), cmd);
			waited = TRUE;
		}
	}
	pwid = wm_panel_wid(root);
	driven = ( pwid >= 1 && pwid <= wo_nwin && WOW(pwid).used && WOW(pwid).drive );
	if ( !waited && !driven ) {
		mpend_keep(root, cmd, by);	/* its program's call has not begun to wait: it takes it when it does */
	}
	UNLOCK();
	if ( !waited && driven ) {
		wm_panel_close(root);
	}
}

/* A window asked to close as its close box asks it: one with no close box is not */
LOCAL ER ope_close( INT wid, ID by )
{
	T_WMWIN	w;

	if ( wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	if ( ( w.attr & WM_ATTR_TITLE ) == 0 || ( w.attr & WM_ATTR_POPUP ) != 0 ) {
		return E_OBJ;
	}
	win_post_by(wid, OB_E_CLOSE, NULL, by, OB_BY_OPE);
	return E_OK;
}

#define OPE_MENU_BTN	1		/* the button a menu is opened with: the right one */

/*
 * A window's menu asked for as the person asks for it: the right button
 * pressed and let go on the middle of its work area, told to the program
 * with who did it. The press is kept as one read (knl_wm_press_seen) and
 * its release as come (wo_up_when), so that the menu the program opens
 * for it (knl_wmobj_menu_run) takes it as a click and stays open. A
 * pop-up has no menu.
 */
LOCAL ER ope_menu( INT wid, ID by )
{
	T_WMWIN	w;
	T_WMEV	ev;
	UD	now = 0;

	if ( wm_ref(wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	if ( ( w.attr & WM_ATTR_POPUP ) != 0 ) {
		return E_OBJ;
	}
	(void)ts_get_mono(&now);
	knl_memset(&ev, 0, sizeof(ev));
	ev.wid = wid;
	ev.code = OPE_MENU_BTN;
	ev.x = ( w.work.right - w.work.left ) / 2;
	ev.y = ( w.work.bottom - w.work.top ) / 2;
	ev.when = now;			/* ns, as the input has it */
	knl_wm_press_seen(now, OPE_MENU_BTN);
	wo_up_when[OPE_MENU_BTN] = now;
	ev.type = HID_EV_BTN_DOWN;
	win_post_by(wid, OB_E_PRESS, &ev, by, OB_BY_OPE);
	ev.type = HID_EV_BTN_UP;
	win_post_by(wid, OB_E_RELEASE, &ev, by, OB_BY_OPE);
	return E_OK;
}

/* Record OB_WR_OPE written (ts/ob.h): the operation worked as the person's press would be */
LOCAL ER ope_write( INT h, CONST void *buf, SZ size )
{
	T_OBWOPE	op;
	CONST UB	*text = NULL;
	INT		tlen = 0, pid, i, cmd = 0, pl;
	SZ		head = (SZ)sizeof(op);
	ID		by = ts_get_pid();
	TS_UUID		su;
	UW		serial = 0;
	BOOL		check;
	ER		er;

	if ( buf == NULL || size < (SZ)sizeof(op) ) {
		return E_PAR;
	}
	knl_memcpy(&op, buf, sizeof(op));
	if ( ( op.flags & ~(UINT)OB_OPE_SERIAL ) != 0 ) {
		return E_PAR;
	}
	/* the serial the writer read, after the structure and before the letters */
	check = (BOOL)( ( op.flags & OB_OPE_SERIAL ) != 0 );
	if ( check ) {
		if ( size < head + (SZ)sizeof(serial) ) {
			return E_PAR;
		}
		knl_memcpy(&serial, (CONST UB *)buf + head, sizeof(serial));
		head += (SZ)sizeof(serial);
		if ( !uuid_of(h, &su) ) {
			return E_NOEXS;
		}
	}
	if ( size > head ) {
		SZ	rest = size - head;

		text = (CONST UB *)buf + head;
		tlen = str_len(text, ( rest < 0x7FFFFFFF ) ? (INT)rest : 0x7FFFFFFF);
	}
	if ( by < 0 ) {
		by = 0;
	}
	if ( H_KIND(h) == H_FREE ) {
		pl = fr_placed(h);		/* what it works is where it is placed */
		if ( pl <= 0 ) {
			return E_OBJ;
		}
		h = pl;
	}
	if ( H_KIND(h) == H_WIN ) {
		if ( op.op != OB_OPE_CLOSE && op.op != OB_OPE_MENU ) {
			return E_NOSPT;
		}
		if ( check && knl_ob_chg_serial(&su) != serial ) {
			return E_CTX;
		}
		return ( op.op == OB_OPE_MENU ) ? ope_menu(H_A(h), by) : ope_close(H_A(h), by);
	}
	if ( op.op == OB_OPE_CLOSE && H_KIND(h) == H_PNL && is_menu(h) ) {
		/* a menu put away as Esc puts it away: nothing chosen */
		menu_chosen(H_A(h), 0, by);
		wm_update();
		return E_OK;
	}
	if ( op.op == OB_OPE_CLOSE || op.op == OB_OPE_MENU ) {
		return E_NOSPT;
	}
	if ( H_KIND(h) == H_PART ) {
		pid = H_A(h);
		i = H_B(h);
	} else if ( H_KIND(h) == H_PNL && ( op.op == OB_OPE_PUSH || is_menu(h) ) ) {
		pid = H_A(h);
		i = op.value;			/* the part, or the item, by its record OB_WR_KIND + i */
	} else {
		return E_NOSPT;
	}
	er = knl_pn_operate_if(pid, i, &op, text, tlen, by, &cmd, check ? &su : NULL, serial);
	if ( er >= E_OK && cmd != 0 ) {
		menu_chosen(pid, cmd, by);
	}
	if ( er >= E_OK ) {
		wm_update();
	}
	return er;
}

LOCAL ER wo_wri( INT h, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize,
		 BOOL nowait )
{
	ER		er = E_NOSPT;

	(void)nowait;
	if ( !alive(h) ) {
		return E_NOEXS;
	}
	if ( buf == NULL && size > 0 ) {
		return E_PAR;
	}
	/*
	 * The calls of 〈機能〉 are written by the process that is to take
	 * each, which may have no leave to watch others' windows: knl_wmfunc_write
	 * says who may (10.11.4)
	 */
	if ( H_KIND(h) == H_WIN && recno == OB_WR_FCALL ) {
		if ( off != 0 ) {
			return E_PAR;
		}
		er = knl_wmfunc_write(H_A(h), recno, buf, size);
		if ( er >= E_OK && p_asize != NULL ) {
			*p_asize = size;
		}
		return er;
	}
	/* another program's: only with the leave asked for before the write (svc_wri_rec) */
	if ( ( er = peek_check(h, recno, FALSE) ) < E_OK ) {
		return er;
	}
	if ( H_KIND(h) == H_WIN && recno == OB_WR_FUNC ) {
		if ( off != 0 ) {
			return E_PAR;
		}
		er = knl_wmfunc_write(H_A(h), recno, buf, size);
		if ( er >= E_OK && p_asize != NULL ) {
			*p_asize = size;
		}
		return er;
	}
	if ( recno == OB_WR_OPE ) {
		if ( off != 0 ) {
			return E_PAR;
		}
		er = ope_write(h, buf, size);
		if ( er >= E_OK && p_asize != NULL ) {
			*p_asize = size;
		}
		return er;
	}
	er = E_NOSPT;
	if ( H_KIND(h) == H_FREE ) {
		er = fr_wri(h, recno, off, buf, size);
		if ( er >= E_OK && p_asize != NULL ) {
			*p_asize = size;
		}
		return er;
	}
	if ( H_KIND(h) == H_WIN && ( recno == OB_WR_DRAW || recno == OB_WR_SHAPE ) ) {
		er = keep_bytes(H_A(h), recno, off, buf, size);
		if ( er >= E_OK && recno == OB_WR_DRAW ) {
			repaint(H_A(h));
		}
		if ( er >= E_OK && recno == OB_WR_SHAPE ) {
			er = reshape(H_A(h));
		}
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_PLACE ) {
		T_OBWPOS	wp;
		T_DPRECT	r;

		if ( off != 0 || size < (SZ)sizeof(wp) ) {
			return E_PAR;
		}
		knl_memcpy(&wp, buf, sizeof(wp));
		r.left = wp.left;
		r.top = wp.top;
		r.right = wp.right;
		r.bottom = wp.bottom;
		if ( ( wp.flags & OB_WP_FULL ) != 0 ) {
			er = wm_full(H_A(h), TRUE);	/* the whole screen; the rectangle is not looked at */
		} else if ( wm_full_is(H_A(h)) ) {
			er = wm_full(H_A(h), FALSE);	/* back where it was; the rectangle is not looked at */
		} else {
			er = wm_place(H_A(h), &r);	/* on the screen; what was asked kept for a larger one */
		}
		/*
		 * A window kept off the screen (wm_obj_unseen) is not shown by
		 * its own program; another process's OB_WP_SHOWN shows it, and
		 * it is then a window like any other
		 */
		if ( ( wp.flags & OB_WP_SHOWN ) != 0 ) {
			ID	writer = ts_get_pid();

			LOCK();
			if ( WOW(H_A(h)).used && WOW(H_A(h)).unseen > 0 ) {
				if ( writer > 0 && writer == WOW(H_A(h)).maker ) {
					wp.flags &= ~(UINT)OB_WP_SHOWN;
				} else {
					WOW(H_A(h)).unseen = 0;
				}
			}
			UNLOCK();
		}
		if ( er >= E_OK && ( wp.flags & OB_WP_SHOWN ) != 0 ) {
			panels_draw_on(H_A(h));	/* what a hidden window's parts were set to, drawn once */
		}
		if ( er >= E_OK ) er = wm_show(H_A(h), ( wp.flags & OB_WP_SHOWN ) != 0);
		if ( er >= E_OK && wp.z == 0 ) er = wm_raise(H_A(h));
		/* the program ready for the keys of a window made to take them later: they are given now */
		if ( er >= E_OK && ( wp.flags & OB_WP_FOCUS ) != 0 && ( wp.flags & OB_WP_SHOWN ) != 0 ) {
			ID	writer = ts_get_pid();
			BOOL	due = FALSE;
			T_WMWIN	ww;

			LOCK();
			if ( WOW(H_A(h)).used && WOW(H_A(h)).keys_due && writer > 0 && writer == WOW(H_A(h)).maker ) {
				WOW(H_A(h)).keys_due = FALSE;
				due = TRUE;
			}
			UNLOCK();
			if ( due ) {
				if ( wm_ref(H_A(h), &ww) >= E_OK && ( ww.attr & WM_ATTR_POPUP ) != 0 ) {
					INT	was = wm_focused();

					LOCK();
					if ( WOW(H_A(h)).used ) WOW(H_A(h)).back = was;
					UNLOCK();
				}
				(void)wm_focus(H_A(h));
			}
		}
		wm_update();
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_DROP ) {
		T_OBDRANS	an;

		if ( off != 0 || size < (SZ)( sizeof(UINT) * 2 ) ) {
			return E_PAR;
		}
		knl_memset(&an, 0, sizeof(an));
		knl_memcpy(&an, buf, (INT)( ( size < (SZ)sizeof(an) ) ? size : (SZ)sizeof(an) ));
		an.msg[OB_DROP_MSG - 1] = 0;
		er = drop_answer(H_A(h), &an);
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_GSURF ) {
		er = gsurf_write(H_A(h), off, buf, size);
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_CONTENT ) {
		er = content_write(h, off, buf, size);
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_ALSO ) {
		er = also_write(h, off, buf, size);
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_ASK ) {
		T_OBDRANS	an;

		if ( off != 0 || size < (SZ)( sizeof(UINT) * 2 ) ) {
			return E_PAR;
		}
		knl_memset(&an, 0, sizeof(an));
		knl_memcpy(&an, buf, (INT)( sizeof(UINT) * 2 ));
		er = ask_answer(H_A(h), &an);
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_CAND ) {
		T_OBWCAND	*c;

		if ( off != 0 || size < (SZ)( sizeof(INT) * 7 ) ) {
			return E_PAR;
		}
		c = (T_OBWCAND *)Kcalloc(1, sizeof(T_OBWCAND));
		if ( c == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(c, buf, (INT)( ( size < (SZ)sizeof(*c) ) ? size : (SZ)sizeof(*c) ));
		c->names[OB_CAND_BYTES - 1] = 0;
		er = cand_put(H_A(h), c);
		Kfree(c);
	} else if ( H_KIND(h) == H_WIN && recno == OB_WR_BARS ) {
		T_OBWBAR	v;
		T_WMBAR		b, was;
		INT		i, n;
		BOOL		moved = FALSE;

		n = (INT)( size / (SZ)sizeof(v) );
		if ( off != 0 || n < 1 ) {
			return E_PAR;
		}
		for ( i = 0; i < n && i < OB_BAR_MAX && i < WM_BAR_MAX; i++ ) {
			knl_memcpy(&v, (CONST UB *)buf + i * (INT)sizeof(v), sizeof(v));
			b.lo = v.lo;
			b.hi = v.hi;
			b.clo = v.clo;
			b.chi = v.chi;
			if ( wm_bar(H_A(h), (UINT)i, &was) < E_OK || was.lo != b.lo || was.hi != b.hi
			  || was.clo != b.clo || was.chi != b.chi ) {
				moved = TRUE;
			}
			er = wm_set_bar(H_A(h), (UINT)i, &b);
			if ( er < E_OK ) {
				break;
			}
		}
		/*
		 * Built only when a bar changed: a build asked for within the
		 * refresh of the one before waits for the next refresh, and a
		 * program that writes its bars after each drawing would wait
		 * that long for nothing.
		 */
		if ( moved ) {
			wm_update();
		}
	} else if ( H_KIND(h) == H_PART && ( recno == OB_WR_STATE || recno == OB_WR_PLACE
					      || recno == OB_WR_KIND ) ) {
		if ( off != 0 ) {
			return E_PAR;
		}
		if ( recno == OB_WR_STATE ) {
			er = knl_pn_set_state(H_A(h), H_B(h), (CONST UB *)buf, (INT)size);
		} else if ( recno == OB_WR_KIND ) {
			/* the names whole in one write, as many as there are */
			er = ( size > (SZ)0x7FFFFFFF ) ? E_PAR
			   : knl_pn_set_names(H_A(h), H_B(h), (CONST UB *)buf, (INT)size);
			if ( er >= E_OK ) {
				er = 1;		/* the names are not compared: drawn again */
			}
		} else if ( size < (SZ)sizeof(T_OBWPOS) ) {
			er = E_PAR;
		} else {
			T_OBWPOS	wp;
			T_WMPART	*was = part_copy(H_A(h), H_B(h));
			T_DPRECT	r, in;
			BOOL		moved = FALSE;

			knl_memcpy(&wp, buf, sizeof(wp));
			/*
			 * Its rectangle in the panel, and a panel of tags its
			 * sheet in the work area's fields: what reads as it is
			 * leaves the part where it is, so that the flags alone
			 * are changed by writing back what was read
			 */
			r.left = wp.left;
			r.top = wp.top;
			r.right = wp.right;
			r.bottom = wp.bottom;
			in.left = wp.wleft;
			in.top = wp.wtop;
			in.right = wp.wright;
			in.bottom = wp.wbottom;
			if ( was != NULL && r.right > r.left && r.bottom > r.top
			  && ( r.left != was->r.left || r.top != was->r.top
			    || r.right != was->r.right || r.bottom != was->r.bottom ) ) {
				(void)knl_pn_set_rect(H_A(h), H_B(h), &r);
				moved = TRUE;
			}
			if ( was != NULL && WM_PT_KIND(was->type) == TG_PARTS && in.right > in.left && in.bottom > in.top
			  && ( in.left != was->inner.left || in.top != was->inner.top
			    || in.right != was->inner.right || in.bottom != was->inner.bottom ) ) {
				(void)knl_pn_set_inner(H_A(h), H_B(h), &in);
				moved = TRUE;
			}
			if ( was != NULL ) Kfree(was);
			er = knl_pn_set_flags(H_A(h), H_B(h), wp.flags);
			if ( er == E_OK && moved ) {
				er = 1;			/* moved: drawn again */
			}
		}
		/*
		 * A part written as it already was (the state and the flags
		 * say: knl_pn_set_state, knl_pn_set_flags) leaves the panel as
		 * it is: nothing is drawn or built for it.
		 */
		if ( er > E_OK && panel_seen(H_A(h)) ) {
			/*
			 * The panel drawn again and the screen asked to show it,
			 * without the writer waiting for it to be built: a program
			 * that changes a part and then draws its window has both
			 * shown in one build, not one after the other. On a window
			 * still hidden it is drawn once, as the window is shown.
			 * The panel is drawn whole, its ground first, into the
			 * pixels the compositor builds the screen from: what was
			 * asked before is built first (wm_flush, which returns at
			 * once when nothing waits), so that a build never reads the
			 * panel with its ground laid and its parts not yet on it,
			 * as it would while a program writes its parts one after
			 * another.
			 */
			(void)wm_flush();
			wm_panel_draw(H_A(h));
			wm_post();
		}
		if ( er > E_OK ) {
			part_written(H_A(h), H_B(h));	/* changed: told to the panel, as the person's change is */
			er = E_OK;
		}
	}
	if ( er >= E_OK && p_asize != NULL ) {
		*p_asize = size;
	}
	return er;
}

/* The window panel pid is placed on can be seen: what is written of its parts is drawn at once */
LOCAL BOOL panel_seen( INT pid )
{
	T_WMWIN	w;
	INT	wid = wm_panel_wid(pid);

	return (BOOL)( wid <= 0 || wm_ref(wid, &w) < E_OK || w.visible );
}

/* The panels placed on window wid drawn, as it comes out of hiding */
LOCAL void panels_draw_on( INT wid )
{
	T_WMWIN	w;
	INT	*pids, n = 0, i;

	if ( wm_ref(wid, &w) < E_OK || w.visible ) {
		return;				/* drawn already, as each part was set */
	}
	pids = used_pids(&n);
	for ( i = 0; i < n; i++ ) {
		if ( wm_panel_wid(pids[i]) == wid ) {
			wm_panel_draw(pids[i]);
		}
	}
	if ( pids != NULL ) Kfree(pids);
}

LOCAL ER wo_trn( INT h, INT recno, UD size )
{
	BOOL	redraw = FALSE;

	if ( !alive(h) ) {
		return E_NOEXS;
	}
	if ( H_KIND(h) == H_FREE ) {
		return fr_trn(h, recno, size);
	}
	if ( H_KIND(h) == H_WIN && ( recno == OB_WR_DRAW || recno == OB_WR_SHAPE ) ) {
		LOCK();
		if ( (UD)WOW(H_A(h)).len[recno] > size ) {
			WOW(H_A(h)).len[recno] = (SZ)size;
			redraw = ( recno == OB_WR_DRAW );
		}
		UNLOCK();
		if ( redraw ) {
			repaint(H_A(h));
		}
		return ( recno == OB_WR_SHAPE ) ? reshape(H_A(h)) : E_OK;
	}
	/* the place, the state, a drop and the bars are rewritten whole: nothing to cut */
	if ( recno == OB_WR_PLACE || recno == OB_WR_STATE
	  || ( H_KIND(h) == H_WIN && ( recno == OB_WR_DROP || recno == OB_WR_BARS || recno == OB_WR_CAND
				      || recno == OB_WR_ASK || recno == OB_WR_GSURF || recno == OB_WR_CONTENT
				      || recno == OB_WR_FUNC || recno == OB_WR_FCALL || recno == OB_WR_ALSO ) ) ) {
		return E_OK;
	}
	return E_NOSPT;
}


/* ---------------------------------------------------------------- objects made on their own */

LOCAL WOFREE *fr_of( INT h )
{
	return &WOF(H_A(h));
}

/* The handle of what it is placed as, 0 while it is not placed */
LOCAL INT fr_placed( INT h )
{
	WOFREE	*e = fr_of(h);
	INT	r = 0;

	LOCK();
	if ( e->used && e->pid > 0 ) {
		r = ( e->sub == OB_S_PART ) ? H_MAKE(H_PART, e->pid, e->idx)
					    : H_MAKE(H_PNL, e->pid, 0);
	}
	UNLOCK();

	return r;
}

/* What a placed part holds now, kept for when it is taken off */
LOCAL void fr_keep_state( INT fi )
{
	WOFREE		*e = &WOF(fi);
	T_WMPART	*pt;
	INT		pid, idx;

	LOCK();
	pid = e->pid;
	idx = e->idx;
	UNLOCK();
	if ( pid <= 0 || ( pt = part_copy(pid, idx) ) == NULL ) {
		return;
	}
	{
		/* a box's letters whole, as the part holds them now */
		UB	*t = NULL;
		INT	n = 0, room = WM_LABEL_MAX;

		while ( WM_PT_KIND(pt->type) == TB_PARTS || WM_PT_KIND(pt->type) == XB_PARTS ) {
			t = (UB *)Kmalloc((SZ)room + 1);
			if ( t == NULL ) break;
			n = knl_pn_state(pid, idx, t, room);
			if ( n < 0 || n <= room ) break;
			Kfree(t);
			t = NULL;
			room = n;
		}
		LOCK();
		if ( e->used ) {
			e->pt.value = pt->value;
			if ( t != NULL && n >= 0 && wm_part_set_text(&e->pt, t, n) >= E_OK ) {
				/* kept whole */
			} else {
				knl_memcpy(e->pt.text, pt->text, WM_LABEL_MAX);	/* no memory: its head */
			}
		}
		UNLOCK();
		if ( t != NULL ) Kfree(t);
	}
	Kfree(pt);
}

LOCAL INT fr_nrec( INT h )
{
	WOFREE	*e = fr_of(h);
	INT	n = WO_NREC, pl = fr_placed(h);

	LOCK();
	if ( e->sub == OB_S_PART ) {
		n += e->nlook;
	} else if ( e->sub == OB_S_MENU ) {
		n += e->nitem;
	}
	UNLOCK();
	if ( e->sub == OB_S_PANEL && pl > 0 ) {
		n = nrec_of(pl);			/* its links are the panel's */
	}
	return n;
}

/* Bytes kept here copied out, in memory the caller frees */
LOCAL ER fr_copy( CONST UB *src, SZ len, UB **p_buf, SZ *p_len )
{
	UB	*b = NULL;

	if ( len > 0 ) {
		b = (UB *)Kmalloc(len);
		if ( b == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(b, src, (INT)len);
	}
	*p_buf = b;
	*p_len = len;
	return E_OK;
}

LOCAL ER fr_bytes( INT h, INT recno, UB **p_buf, SZ *p_len )
{
	WOFREE	*e = fr_of(h);
	INT	pl = fr_placed(h);
	ER	er = E_OK;

	*p_buf = NULL;
	*p_len = 0;
	if ( recno < 0 || recno >= fr_nrec(h) ) {
		return E_NOEXS;
	}
	if ( pl > 0 && ( recno == OB_WR_PLACE || recno == OB_WR_STATE
		      || ( e->sub == OB_S_PANEL && recno >= OB_WR_KIND ) ) ) {
		return rec_bytes(pl, recno, p_buf, p_len);
	}
	LOCK();
	if ( !e->used ) {
		er = E_NOEXS;
	} else if ( recno == OB_WR_DRAW ) {
		er = fr_copy(e->draw, e->drawlen, p_buf, p_len);
	} else if ( recno == OB_WR_SHAPE ) {
		er = fr_copy(e->shape, e->shapelen, p_buf, p_len);
	} else if ( recno == OB_WR_PLACE ) {
		T_OBWPOS	wp;

		knl_memset(&wp, 0, sizeof(wp));
		wp.left = e->pt.r.left;
		wp.top = e->pt.r.top;
		wp.right = e->pt.r.right;
		wp.bottom = e->pt.r.bottom;
		er = fr_copy((CONST UB *)&wp, sizeof(wp), p_buf, p_len);
	} else if ( recno == OB_WR_STATE ) {
		if ( e->sub != OB_S_PART ) {
			er = E_OK;
		} else if ( part_is_text(&e->pt) ) {
			er = fr_copy(WM_PT_TEXT_S(&e->pt), str_len(WM_PT_TEXT_S(&e->pt), 0x7FFFFFFF), p_buf, p_len);
		} else {
			er = fr_copy((CONST UB *)&e->pt.value, sizeof(INT), p_buf, p_len);
		}
	} else if ( e->sub == OB_S_PART ) {
		INT	k = recno - OB_WR_KIND;

		er = fr_copy(e->look[k], e->looklen[k], p_buf, p_len);
	} else if ( e->sub == OB_S_MENU ) {
		CONST UB *l = e->item[recno - OB_WR_KIND].label;

		er = ( l != NULL ) ? fr_copy(l, str_len(l, 0x7FFFFFFF), p_buf, p_len) : E_OK;
	} else {
		er = E_NOEXS;
	}
	UNLOCK();

	return er;
}

LOCAL ER fr_lrc( INT h, T_OBREC *buf, INT n, INT *p_cnt )
{
	WOFREE	*e = fr_of(h);
	INT	i, nrec = fr_nrec(h), cnt = 0;

	for ( i = 0; i < nrec && cnt < n; i++ ) {
		UB	*b = NULL;
		SZ	len = 0;

		buf[cnt].recno = i;
		buf[cnt].sub = 0;
		if ( i <= OB_WR_SHAPE ) {
			buf[cnt].rt = OB_RT_TAD;
		} else if ( i < OB_WR_KIND ) {
			buf[cnt].rt = OB_RT_SYSDATA;
		} else if ( e->sub == OB_S_PANEL ) {
			buf[cnt].rt = OB_RT_LINK;
		} else {
			buf[cnt].rt = OB_RT_TAD;
			if ( e->sub == OB_S_MENU ) {
				LOCK();
				buf[cnt].sub = e->item[i - OB_WR_KIND].state;
				UNLOCK();
			}
		}
		if ( fr_bytes(h, i, &b, &len) >= E_OK && b != NULL ) {
			Kfree(b);
		}
		buf[cnt].size = (UD)len;
		cnt++;
	}
	*p_cnt = cnt;

	return E_OK;
}

/*
 * Bytes written into one of the blocks an object keeps here: a look or
 * the shape. They grow to hold what is written; the allocation is made
 * with the lock let go, and the entry looked at again after.
 */
LOCAL ER fr_keep( INT fi, INT which, D off, CONST void *buf, SZ size )
{
	WOFREE	*e = &WOF(fi);
	UB	**pp;
	SZ	*pl, need = (SZ)off + size;
	UB	*nb = NULL;

	if ( off < 0 || size < 0 || need > WO_REC_MAX ) {
		return E_PAR;
	}
	pp = ( which < 2 ) ? &e->look[which] : ( which == 2 ) ? &e->shape : &e->draw;
	pl = ( which < 2 ) ? &e->looklen[which] : ( which == 2 ) ? &e->shapelen : &e->drawlen;
	LOCK();
	if ( !e->used || off > *pl ) {
		UNLOCK();
		return e->used ? E_PAR : E_NOEXS;
	}
	if ( need > *pl ) {
		UNLOCK();
		nb = (UB *)Kmalloc(need);
		if ( nb == NULL ) {
			return E_NOMEM;
		}
		LOCK();
		if ( !e->used ) {
			UNLOCK();
			Kfree(nb);
			return E_NOEXS;
		}
		if ( *pl > 0 ) {
			knl_memcpy(nb, *pp, (INT)*pl);
		}
		if ( *pp != NULL ) {
			Kfree(*pp);
		}
		*pp = nb;
		*pl = need;
	}
	knl_memcpy(*pp + off, buf, (INT)size);
	UNLOCK();

	return E_OK;
}

/* A placed part drawn again, when how it looks or where it is changed */
LOCAL void fr_redraw( INT h )
{
	WOFREE	*e = fr_of(h);
	INT	pid;

	LOCK();
	pid = e->pid;
	UNLOCK();
	if ( pid > 0 ) {
		wm_panel_draw(pid);
		wm_update();
	}
}

LOCAL ER fr_wri( INT h, INT recno, D off, CONST void *buf, SZ size )
{
	WOFREE	*e = fr_of(h);
	INT	fi = H_A(h), pl = fr_placed(h);
	ER	er = E_NOSPT;

	if ( recno == OB_WR_SHAPE ) {
		return fr_keep(fi, 2, off, buf, size);
	}
	if ( recno == OB_WR_DRAW ) {
		return fr_keep(fi, 3, off, buf, size);	/* kept; a part draws itself */
	}
	if ( recno == OB_WR_PLACE ) {
		T_OBWPOS	wp;
		T_DPRECT	r;

		if ( off != 0 || size < (SZ)sizeof(wp) ) {
			return E_PAR;
		}
		knl_memcpy(&wp, buf, sizeof(wp));
		r.left = wp.left;
		r.top = wp.top;
		r.right = wp.right;
		r.bottom = wp.bottom;
		if ( r.right <= r.left || r.bottom <= r.top ) {
			return E_PAR;
		}
		if ( pl > 0 && e->sub == OB_S_PANEL && H_KIND(pl) == H_PNL ) {
			/*
			 * A placed panel stays where it was put; its size may
			 * change, for a panel the program lays out to its
			 * window's size
			 */
			er = knl_pn_set_size(H_A(pl), r.right - r.left, r.bottom - r.top);
			if ( er >= E_OK ) {
				wm_panel_draw(H_A(pl));
				wm_update();
			}
			return er;
		}
		if ( pl > 0 && e->sub != OB_S_PART ) {
			return E_NOSPT;			/* a placed panel stays where it was put */
		}
		if ( pl > 0 ) {
			er = knl_pn_set_rect(H_A(pl), H_B(pl), &r);
			if ( er < E_OK ) {
				return er;
			}
		}
		LOCK();
		e->pt.r = r;
		UNLOCK();
		fr_redraw(h);
		return E_OK;
	}
	if ( recno == OB_WR_STATE ) {
		if ( e->sub != OB_S_PART ) {
			return E_NOSPT;
		}
		if ( pl > 0 ) {
			return wo_wri(pl, recno, off, buf, size, NULL, FALSE);
		}
		if ( off != 0 ) {
			return E_PAR;
		}
		LOCK();
		if ( WM_PT_KIND(e->pt.type) == TB_PARTS || WM_PT_KIND(e->pt.type) == XB_PARTS ) {
			/* a box's letters as long as they are, to a nought in them */
			INT	n = str_len((CONST UB *)buf, ( size < 0x7FFFFFFF ) ? (INT)size : 0x7FFFFFFF);

			er = wm_part_set_text(&e->pt, (CONST UB *)buf, n);
		} else if ( part_is_text(&e->pt) ) {
			/* a number's or fields' state, kept as its bytes until it is placed */
			SZ	n = ( size < WM_LABEL_MAX - 1 ) ? size : WM_LABEL_MAX - 1;

			knl_memcpy(e->pt.text, buf, (INT)n);
			e->pt.text[n] = 0;
			er = E_OK;
		} else if ( size >= (SZ)sizeof(INT) ) {
			knl_memcpy(&e->pt.value, buf, sizeof(INT));
			er = E_OK;
		} else {
			er = E_PAR;
		}
		UNLOCK();
		return er;
	}
	if ( recno >= OB_WR_KIND && recno < fr_nrec(h) ) {
		if ( e->sub == OB_S_PART ) {
			er = fr_keep(fi, recno - OB_WR_KIND, off, buf, size);
			if ( er >= E_OK ) {
				fr_redraw(h);
			}
		} else if ( e->sub == OB_S_MENU ) {
			/* the item's words as long as they are */
			INT	n = str_len((CONST UB *)buf, ( size < 0x7FFFFFFF ) ? (INT)size : 0x7FFFFFFF);
			UB	*l, *old;

			if ( off != 0 ) {
				return E_PAR;
			}
			l = (UB *)Kmalloc((SZ)n + 1);
			if ( l == NULL ) {
				return E_NOMEM;
			}
			knl_memcpy(l, buf, (SZ)n);
			l[n] = 0;
			LOCK();
			old = e->item[recno - OB_WR_KIND].label;
			e->item[recno - OB_WR_KIND].label = l;
			UNLOCK();
			if ( old != NULL ) Kfree(old);
			er = E_OK;
		}
	}
	return er;
}

LOCAL ER fr_apd( INT h, UINT rt, UINT sub, INT *p_recno )
{
	WOFREE	*e = fr_of(h);
	ER	er = E_NOSPT;

	(void)rt;
	LOCK();
	if ( e->sub == OB_S_PART ) {
		if ( e->nlook < 2 ) {
			*p_recno = OB_WR_KIND + e->nlook++;
			er = E_OK;
		} else {
			er = E_LIMIT;			/* a switch looks two ways */
		}
	} else if ( e->sub == OB_S_MENU && e->pid == 0 ) {
		if ( e->nitem == e->icap ) {
			/* as many items as are added: twice the room when it is full */
			INT	cap = ( e->icap > 0 ) ? e->icap * 2 : 16;
			WOITEM	*t = (WOITEM *)Kmalloc(sizeof(WOITEM) * (SZ)cap);

			if ( t != NULL ) {
				if ( e->item != NULL ) {
					knl_memcpy(t, e->item, sizeof(WOITEM) * (SZ)e->nitem);
					Kfree(e->item);
				}
				e->item = t;
				e->icap = cap;
			}
		}
		if ( e->nitem < e->icap ) {
			knl_memset(&e->item[e->nitem], 0, sizeof(WOITEM));
			e->item[e->nitem].state = sub;
			*p_recno = OB_WR_KIND + e->nitem++;
			er = E_OK;
		} else {
			er = E_NOMEM;
		}
	}
	UNLOCK();

	return er;
}

LOCAL ER fr_trn( INT h, INT recno, UD size )
{
	WOFREE	*e = fr_of(h);
	SZ	*pl = NULL;

	if ( recno == OB_WR_PLACE || recno == OB_WR_STATE ) {
		return E_OK;
	}
	LOCK();
	if ( recno == OB_WR_DRAW ) {
		pl = &e->drawlen;
	} else if ( recno == OB_WR_SHAPE ) {
		pl = &e->shapelen;
	} else if ( e->sub == OB_S_PART && recno - OB_WR_KIND < e->nlook ) {
		pl = &e->looklen[recno - OB_WR_KIND];
	} else if ( e->sub == OB_S_MENU && recno - OB_WR_KIND < e->nitem ) {
		UB	*l = e->item[recno - OB_WR_KIND].label;

		if ( l != NULL && size < (UD)str_len(l, 0x7FFFFFFF) ) {
			l[size] = 0;		/* cut where it was asked to be, at a letter's end */
			while ( size > 0 && ( l[size] & 0xC0 ) == 0x80 ) l[--size] = 0;
		}
		UNLOCK();
		return E_OK;
	}
	if ( pl != NULL && (UD)*pl > size ) {
		*pl = (SZ)size;
	}
	UNLOCK();
	if ( pl == NULL ) {
		return E_NOEXS;
	}
	fr_redraw(h);
	return E_OK;
}

/* A number for a part put on a panel: one past the largest there */
LOCAL INT next_num( INT pid )
{
	T_WMPART	*pt;
	INT		i, n = knl_pn_count(pid, NULL), top = 0;

	for ( i = 0; i < n; i++ ) {
		pt = part_copy(pid, i);
		if ( pt != NULL ) {
			if ( pt->num > top ) top = pt->num;
			Kfree(pt);
		}
	}
	return top + 1;
}

/*
 * Placing it: a part on a panel at (x, y) in the panel, a panel or a
 * menu on a window at (x, y) in its work area. The window layer takes
 * it from there under the same UUID.
 */
LOCAL ER fr_map( INT h, INT target, CONST T_OBMAP *m )
{
	WOFREE		*e = fr_of(h);
	T_WMPART	*pt = NULL;
	INT		t = target, pid, i, w, hgt;
	ER		er = E_OK;

	if ( H_KIND(t) == H_FREE ) {
		t = fr_placed(t);			/* onto a panel that was itself placed */
	}
	if ( t <= 0 || !alive(t) ) {
		return E_NOEXS;
	}
	if ( fr_placed(h) > 0 ) {
		return E_OBJ;				/* take it off first */
	}
	if ( e->sub == OB_S_PART ) {
		if ( H_KIND(t) != H_PNL || is_menu(t) ) {
			return E_PAR;
		}
		pid = H_A(t);
		pt = (T_WMPART *)Kmalloc(sizeof(T_WMPART));
		if ( pt == NULL ) {
			return E_NOMEM;
		}
		LOCK();
		*pt = e->pt;
		if ( !wm_part_long_dup(pt) ) {		/* its own copy of the long words, taken under the lock */
			UNLOCK();
			Kfree(pt);
			return E_NOMEM;
		}
		UNLOCK();
		w = pt->r.right - pt->r.left;
		hgt = pt->r.bottom - pt->r.top;
		pt->r.left = m->x;
		pt->r.top = m->y;
		pt->r.right = m->x + w;
		pt->r.bottom = m->y + hgt;
		pt->num = next_num(pid);
		/* its UUID's room first: a part on the panel is always an object */
		i = knl_pn_count(pid, NULL);
		LOCK();
		er = pnl_room(&WOP(pid), i + 1);
		UNLOCK();
		if ( er < E_OK ) {
			wm_part_long_free(pt);
			Kfree(pt);
			return er;
		}
		i = knl_pn_add(pid, pt);
		wm_part_long_free(pt);
		Kfree(pt);
		if ( i < 0 ) {
			return (ER)i;
		}
		LOCK();
		er = pnl_room(&WOP(pid), i + 1);	/* the panel had more parts by then */
		if ( er < E_OK ) {
			UNLOCK();
			(void)knl_pn_del(pid, i);
			return er;
		}
		WOP(pid).part[i] = e->uuid;
		if ( i >= WOP(pid).npart ) {
			WOP(pid).npart = i + 1;
		}
		e->pid = pid;
		e->idx = i;
		UNLOCK();
		wm_panel_draw(pid);
		wm_update();
		return E_OK;
	}

	if ( H_KIND(t) != H_WIN ) {
		return E_PAR;				/* a panel or a menu goes on a window */
	}
	if ( e->sub == OB_S_PANEL ) {
		T_WMPANEL	*def = wm_panel_new(0);

		if ( def == NULL ) {
			return E_NOMEM;
		}
		LOCK();
		w = e->pt.r.right - e->pt.r.left;
		hgt = e->pt.r.bottom - e->pt.r.top;
		UNLOCK();
		if ( e->boxnum > 0 ) {
			TS_UUID	box = e->box;

			er = knl_pn_load(&box, e->boxnum, def, NULL, 0);
			if ( er < E_OK ) {
				wm_panel_free(def);
				return ( er == E_NOMEM ) ? E_NOMEM : E_OBJ;
			}
			w = def->r.right - def->r.left;
			hgt = def->r.bottom - def->r.top;
		}
		def->r.left = m->x;
		def->r.top = m->y;
		def->r.right = m->x + w;
		def->r.bottom = m->y + hgt;
		/* a panel made on its own may say what it is for: "kind":3 the ground alone (WM_PNL_BARE) */
		LOCK();
		if ( e->boxnum == 0 && e->pt.type <= WM_PNL_BARE ) {
			def->kind = e->pt.type;
		}
		UNLOCK();
		pid = wm_panel_open(H_A(t), def);
		wm_panel_free(def);
		if ( pid > 0 ) {
			BOOL	bs;

			LOCK();
			bs = e->beside;
			UNLOCK();
			if ( bs ) knl_pn_set_beside(pid);	/* ui_strip's: its boxes wait for a press */
		}
	} else {
		T_WMMENU	*md;

		SZ		size, at;

		LOCK();
		/* the items, and after them the words too long for their fields (T_WMITEM) */
		size = WM_MENU_SIZE(e->nitem);
		for ( i = 0; i < e->nitem; i++ ) {
			INT	ln = ( e->item[i].label != NULL ) ? str_len(e->item[i].label, 0x7FFFFFFF) : 0;

			if ( ln >= WM_LABEL_MAX ) size += (SZ)ln + 1;
		}
		md = (T_WMMENU *)Kcalloc(1, size);
		if ( md == NULL ) {
			UNLOCK();
			return E_NOMEM;
		}
		at = WM_MENU_SIZE(e->nitem);
		md->nitem = e->nitem;
		for ( i = 0; i < e->nitem; i++ ) {
			WOITEM	*it = &e->item[i];

			if ( ( it->state & OB_MI_LINE ) == 0 ) {
				INT	ln = ( it->label != NULL ) ? str_len(it->label, 0x7FFFFFFF) : 0, k;

				md->item[i].cmd = i + 1;
				for ( k = 0; k < ln && k < WM_LABEL_MAX - 1; k++ ) md->item[i].label[k] = it->label[k];
				while ( k > 0 && k < ln && ( it->label[k] & 0xC0 ) == 0x80 ) k--;
				md->item[i].label[k] = 0;
				if ( ln >= WM_LABEL_MAX ) {
					knl_memcpy((UB *)md + at, it->label, (SZ)ln + 1);
					md->item[i].llabel = (UINT)at;
					at += (SZ)ln + 1;
				}
			}
			md->item[i].grey = ( it->state & OB_MI_GREY ) != 0;
			md->item[i].tick = ( it->state & OB_MI_TICK ) != 0;
			md->item[i].now = ( it->state & OB_MI_NOW ) != 0;
		}
		UNLOCK();
		pid = wm_menu_open(H_A(t), md, m->x, m->y);
		Kfree(md);
	}
	if ( pid < 0 ) {
		return (ER)pid;
	}
	LOCK();
	WOP(pid).uuid = e->uuid;
	WOP(pid).prt = e->prt;
	e->pid = pid;
	UNLOCK();
	if ( e->sub == OB_S_MENU ) {
		INT	pop = wm_panel_wid(pid);

		LOCK();
		if ( pop >= 1 && pop <= wo_nwin && WOW(pop).used ) {
			WOW(pop).drive = TRUE;	/* its list is worked from here */
		}
		UNLOCK();
	}
	if ( e->sub == OB_S_MENU || panel_seen(pid) ) {
		wm_panel_draw(pid);	/* a panel on a window still hidden: drawn once as it is shown */
		wm_update();
	}

	return er;
}

/* Taking it off what it was placed on; it keeps what it was */
LOCAL ER fr_unm( INT h, INT target )
{
	WOFREE	*e = fr_of(h);
	INT	pl = fr_placed(h), pid, idx, i, k;
	ER	er;

	(void)target;
	if ( pl <= 0 ) {
		return E_OBJ;				/* it is not placed */
	}
	if ( e->sub != OB_S_PART ) {
		er = wm_panel_close(H_A(pl));		/* the close sees it is ours */
		wm_update();
		return er;
	}
	fr_keep_state(H_A(h));
	pid = H_A(pl);
	idx = H_B(pl);
	er = knl_pn_del(pid, idx);
	if ( er < E_OK ) {
		return er;
	}
	LOCK();
	for ( k = idx; k + 1 < WOP(pid).npart; k++ ) {
		WOP(pid).part[k] = WOP(pid).part[k + 1];
	}
	if ( WOP(pid).npart > 0 ) {
		WOP(pid).npart--;
	}
	for ( i = 0; i < wo_nfr; i++ ) {
		if ( WOF(i).used && WOF(i).pid == pid && WOF(i).sub == OB_S_PART
		  && WOF(i).idx > idx ) {
			WOF(i).idx--;
		}
	}
	e->pid = 0;
	UNLOCK();
	wm_panel_draw(pid);
	wm_update();

	return E_OK;
}

/*
 * Parts of an open panel copied whole after its last ones (knl_pn_clone),
 * each copy an object with a UUID of its own like every part of the
 * panel. The room for the UUIDs is made before the parts are copied, so
 * that a copy never stands without one; when it cannot be, or the
 * window layer runs out of memory on the way, nothing is added.
 */
EXPORT INT knl_wmobj_panel_clone( INT pid, INT first, INT n, INT *map )
{
	INT	was, at = 0, cnt, i;
	ER	er;

	if ( n <= 0 || map == NULL ) {
		return E_PAR;
	}
	was = knl_pn_count(pid, NULL);
	if ( was < 0 ) {
		return was;
	}
	if ( wo_mtx > 0 ) {
		if ( was > WO_PART_H - n ) {
			return E_LIMIT;		/* past what a part's handle names (WO_PART_H) */
		}
		LOCK();
		er = ( pid <= wo_npnl && WOP(pid).used ) ? pnl_room(&WOP(pid), was + n) : E_OK;
		UNLOCK();
		if ( er < E_OK ) {
			return er;
		}
	}
	cnt = knl_pn_clone(pid, first, n, map, &at);
	if ( cnt <= 0 ) {
		return cnt;
	}
	if ( wo_mtx > 0 ) {
		LOCK();
		er = ( pid <= wo_npnl && WOP(pid).used ) ? pnl_room(&WOP(pid), at + cnt) : E_OK;
		if ( er >= E_OK && pid <= wo_npnl && WOP(pid).used ) {
			for ( i = at; i < at + cnt; i++ ) {
				(void)ts_gen_uuid(&WOP(pid).part[i]);
			}
			if ( at + cnt > WOP(pid).npart ) {
				WOP(pid).npart = at + cnt;
			}
		}
		UNLOCK();
		if ( er < E_OK ) {
			/* the panel had more parts by then and there is no room for their names: taken off again */
			for ( i = at + cnt - 1; i >= at; i-- ) {
				(void)knl_pn_del(pid, i);
			}
			for ( i = 0; i < n; i++ ) {
				map[i] = 0;
			}
			return er;
		}
	}
	if ( panel_seen(pid) ) {
		wm_panel_draw(pid);
		wm_update();
	}
	return cnt;
}

/*
 * The same for a program, by the panel's UUID: a panel it made itself,
 * placed on a window (or one on a window it made). Another's is E_OACV.
 */
EXPORT INT wm_obj_panel_clone( CONST TS_UUID *pnl, INT first, INT n, INT *map )
{
	INT	h, pid;
	ID	me = knl_prc_self(NULL, NULL), mk = -1;

	if ( pnl == NULL || map == NULL || n <= 0 ) {
		return E_PAR;
	}
	h = locate(pnl);
	if ( h < 0 ) {
		return h;
	}
	if ( H_KIND(h) == H_FREE ) {
		LOCK();
		if ( WOF(H_A(h)).sub == OB_S_PANEL ) {
			mk = WOF(H_A(h)).maker;
		}
		UNLOCK();
		h = fr_placed(h);		/* the panel it is placed as */
	} else if ( H_KIND(h) == H_PNL ) {
		mk = wm_obj_maker(wm_panel_wid(H_A(h)));
	}
	if ( h <= 0 || H_KIND(h) != H_PNL || mk < 0 || is_menu(h) ) {
		return E_OBJ;			/* not a panel on a window */
	}
	if ( me > 0 && mk != me ) {
		return E_OACV;
	}
	pid = H_A(h);
	return knl_wmobj_panel_clone(pid, first, n, map);
}

EXPORT BOOL knl_wmobj_part_look( INT pid, INT i, INT gid, CONST T_DPRECT *r, BOOL on )
{
	UB	*b = NULL;
	SZ	len = 0;
	INT	k;

	if ( wo_nfree == 0 || wo_paint == NULL ) {
		return FALSE;
	}
	LOCK();
	for ( k = 0; k < wo_nfr; k++ ) {
		WOFREE	*e = &WOF(k);
		INT	which;

		if ( !e->used || e->sub != OB_S_PART || e->pid != pid || e->idx != i
		  || e->nlook == 0 ) {
			continue;
		}
		which = ( on && e->nlook > 1 ) ? 1 : 0;
		if ( e->looklen[which] > 0 ) {
			(void)fr_copy(e->look[which], e->looklen[which], &b, &len);
		}
		break;
	}
	UNLOCK();
	if ( b == NULL ) {
		return FALSE;
	}
	(void)wo_paint(gid, r, b, len);
	Kfree(b);

	return TRUE;
}

/* A rectangle from a JSON array [l, t, r, b] */
LOCAL BOOL json_rect( CONST UB *j, INT len, INT v, T_DPRECT *r )
{
	INT	pos = v, e, k = 0;
	D	val[4];

	while ( v >= 0 && k < 4 && ( e = knl_oj_next(j, len, v, &pos) ) >= 0 ) {
		if ( !knl_oj_num(j, len, e, &val[k]) ) break;
		k++;
	}
	if ( k != 4 || val[2] <= val[0] || val[3] <= val[1] ) {
		return FALSE;
	}
	r->left = (INT)val[0];
	r->top = (INT)val[1];
	r->right = (INT)val[2];
	r->bottom = (INT)val[3];
	return TRUE;
}

/*
 * A panel, a menu or a part made on its own. What it is comes from the
 * metadata, as a definition carries it:
 *   {"name":"OK","tessronos":{"part":{"kind":6,"rect":[0,0,80,24]}}}
 * and a plain {"rect":[...]} does as well. The name is its label.
 */

/*
 * A free place for one made on its own, the table made larger when none
 * is: E_NOMEM. Under the lock.
 */
LOCAL INT fr_slot( void )
{
	WOFREE	**t, *e;
	INT	i, cap;

	for ( i = 0; i < wo_nfr; i++ ) {
		if ( !WOF(i).used ) {
			return i;
		}
	}
	if ( wo_nfr >= 0x0FFFFFFF / 2 ) {
		return E_NOMEM;
	}
	cap = ( wo_nfr > 0 ) ? wo_nfr * 2 : 64;
	t = (WOFREE **)Kcalloc((SZ)cap, sizeof(WOFREE *));
	e = (WOFREE *)Kcalloc((SZ)( cap - wo_nfr ), sizeof(WOFREE));
	if ( t == NULL || e == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( e != NULL ) Kfree(e);
		return E_NOMEM;
	}
	for ( i = 0; i < cap; i++ ) {
		t[i] = ( i < wo_nfr ) ? wo_ftbl[i] : &e[i - wo_nfr];
	}
	__sync_synchronize();
	wo_ftbl = t;			/* the table before is not freed */
	__sync_synchronize();
	i = wo_nfr;
	wo_nfr = cap;
	return i;
}

LOCAL ER fr_create( CONST T_OBCRE *c, CONST T_OBPRT *prt, TS_UUID *p_uuid )
{
	WOFREE	*e = NULL;
	WOITEM	*items = NULL;
	TS_UUID	u, box;
	T_DPRECT r;
	UINT	kind = MS_PARTS;
	INT	i, n, boxnum = 0;
	BOOL	beside = FALSE;
	UB	title[WM_LABEL_MAX];
	ID	maker;

	title[0] = 0;

	if ( c->sub == OB_S_PART ) {
		r.left = 0;  r.top = 0;  r.right = 80;  r.bottom = 24;
	} else {
		r.left = 0;  r.top = 0;  r.right = 200;  r.bottom = 100;
	}
	if ( c->json != NULL && c->jsonsz > 0 ) {
		CONST UB	*j = c->json;
		INT		len = (INT)c->jsonsz;
		INT		root = knl_oj_root(j, len);
		INT		pdef = knl_oj_path(j, len, "tessronos", "part");
		INT		v;
		D		d;

		if ( pdef >= 0 && ( v = knl_oj_member(j, len, pdef, "kind") ) >= 0
		  && knl_oj_num(j, len, v, &d) ) {
			kind = (UINT)d;
		}
		if ( pdef >= 0 && ( v = knl_oj_member(j, len, pdef, "beside") ) >= 0
		  && knl_oj_num(j, len, v, &d) && d != 0 ) {
			beside = TRUE;
		}
		if ( !( pdef >= 0 && ( v = knl_oj_member(j, len, pdef, "rect") ) >= 0
		     && json_rect(j, len, v, &r) ) && root >= 0 ) {
			v = knl_oj_member(j, len, root, "rect");
			(void)json_rect(j, len, v, &r);
		}
	}
	/* a panel of a data box: its size and its name from the definition */
	if ( c->sub == OB_S_PANEL && c->json != NULL && c->jsonsz > 0 ) {
		INT	pdef = knl_oj_path(c->json, (INT)c->jsonsz, "tessronos", "part");
		INT	v = ( pdef >= 0 ) ? knl_oj_member(c->json, (INT)c->jsonsz, pdef, "box") : -1;
		UB	us[40];
		D	d;

		if ( v >= 0 && knl_oj_str(c->json, (INT)c->jsonsz, v, us, sizeof(us)) > 0
		  && ts_str_to_uuid((CONST char *)us, &box) >= E_OK ) {
			T_WMPANEL	*def = wm_panel_new(0);
			ER		le;

			v = knl_oj_member(c->json, (INT)c->jsonsz, pdef, "num");
			boxnum = ( v >= 0 && knl_oj_num(c->json, (INT)c->jsonsz, v, &d) ) ? (INT)d : 1;
			if ( def == NULL ) {
				if ( items != NULL ) Kfree(items);
				return E_NOMEM;
			}
			le = knl_pn_load(&box, boxnum, def, title, sizeof(title));
			if ( le < E_OK ) {
				wm_panel_free(def);
				if ( items != NULL ) Kfree(items);
				return ( le == E_NOMEM ) ? E_NOMEM : E_OBJ;
			}
			r.left = 0;
			r.top = 0;
			r.right = def->r.right - def->r.left;
			r.bottom = def->r.bottom - def->r.top;
			wm_panel_free(def);
		}
	}
	if ( ts_gen_uuid(&u) < E_OK ) {
		if ( items != NULL ) Kfree(items);
		return E_SYS;
	}
	maker = knl_prc_self(NULL, NULL);
	LOCK();
	i = fr_slot();
	e = ( i >= 0 ) ? &WOF(i) : NULL;
	if ( e != NULL ) {
		knl_memset(e, 0, sizeof(*e));
		e->uuid = u;
		e->sub = c->sub;
		e->prt.owner = prt->owner;
		e->prt.group = prt->group;
		e->prt.mode = prt->mode & 0777;
		e->pt.type = kind;
		e->pt.r = r;
		e->pt.answer = WM_ANS_NONE;
		/* its name whole: the one it was made with, else its panel's title */
		if ( c->name != NULL && c->name[0] != 0 ) {
			n = wm_part_set_label(&e->pt, c->name, -1);
		} else if ( boxnum > 0 && title[0] != 0 ) {
			n = wm_part_set_label(&e->pt, title, -1);
		} else {
			n = E_OK;
		}
		if ( n < E_OK ) {
			UNLOCK();
			if ( items != NULL ) Kfree(items);
			return E_NOMEM;
		}
		e->boxnum = boxnum;
		e->beside = beside;
		if ( boxnum > 0 ) {
			e->box = box;
		}
		e->item = items;
		e->maker = maker;
		e->used = TRUE;
		wo_nfree++;
	}
	UNLOCK();
	if ( e == NULL ) {
		if ( items != NULL ) Kfree(items);
		return E_NOMEM;
	}
	*p_uuid = u;

	return E_OK;
}

/* One made on its own gone: taken off first, then forgotten */
LOCAL ER fr_remove( INT h )
{
	WOFREE	*e = fr_of(h);
	TS_UUID	u;
	UB	*l0, *l1, *sh, *dr;
	WOITEM	*it;

	if ( fr_placed(h) > 0 ) {
		(void)fr_unm(h, 0);
	}
	LOCK();
	if ( !e->used ) {
		UNLOCK();
		return E_NOEXS;
	}
	u = e->uuid;
	l0 = e->look[0];
	l1 = e->look[1];
	sh = e->shape;
	dr = e->draw;
	it = e->item;
	if ( it != NULL ) {
		INT	k;

		for ( k = 0; k < e->nitem; k++ ) {
			if ( it[k].label != NULL ) Kfree(it[k].label);
		}
	}
	wm_part_long_free(&e->pt);
	e->used = FALSE;
	wo_nfree--;
	UNLOCK();
	if ( l0 != NULL ) Kfree(l0);
	if ( l1 != NULL ) Kfree(l1);
	if ( sh != NULL ) Kfree(sh);
	if ( dr != NULL ) Kfree(dr);
	if ( it != NULL ) Kfree(it);
	knl_ob_post(&u, -1, OB_E_DELETE, NULL);

	return E_OK;
}

/* ---------------------------------------------------------------- attributes */

LOCAL CONST char *sub_name( UINT sub )
{
	switch ( sub ) {
	case OB_S_WINDOW:	return "window";
	case OB_S_PANEL:	return "panel";
	case OB_S_MENU:		return "menu";
	default:		return "part";
	}
}

/*
 * The name a thing shows, whole: a window's title, a part's label, in a
 * copy made for the caller (*p_out, Kfree, ending in a nought), and its
 * bytes; E_NOMEM
 */
LOCAL INT name_all( INT h, UB **p_out )
{
	UB	*b = NULL;
	INT	n = 0;
	char	probe[1];

	*p_out = NULL;
	if ( H_KIND(h) == H_WIN ) {
		/* the title's length asked first, then the title in room for it all */
		n = wm_title(H_A(h), probe, 1);
		if ( n < 0 ) n = 0;
		b = (UB *)Kmalloc((SZ)n + 1);
		if ( b == NULL ) return E_NOMEM;
		b[0] = 0;
		if ( n > 0 && wm_title(H_A(h), (char *)b, n + 1) < 0 ) b[0] = 0;
		n = str_len(b, n);
	} else if ( H_KIND(h) == H_FREE ) {
		CONST UB *l;

		LOCK();
		l = WM_PT_LABEL_S(&WOF(H_A(h)).pt);
		n = str_len(l, 0x7FFFFFFF);
		b = (UB *)Kmalloc((SZ)n + 1);
		if ( b != NULL ) {
			knl_memcpy(b, l, (SZ)n);
			b[n] = 0;
		}
		UNLOCK();
		if ( b == NULL ) return E_NOMEM;
	} else if ( H_KIND(h) == H_PART ) {
		n = knl_pn_label(H_A(h), H_B(h), &b);
		if ( n == E_NOMEM ) return E_NOMEM;
	}
	if ( b == NULL ) {
		b = (UB *)Kmalloc(1);
		if ( b == NULL ) return E_NOMEM;
		b[0] = 0;
		n = 0;
	}
	*p_out = b;
	return n;
}

/*
 * What a script names a panel, a part and a menu's items by
 * (docs/design/10-display.md 10.11.5), put after the rest of the
 * metadata: the definitions they are made from, which do not change as
 * the window is placed, scaled, coloured or titled.
 */

/* ,"box":"...","panel":n of a panel made from a definition: nothing when it says none */
LOCAL INT defid_put( UB *t, INT n, INT max, CONST TS_UUID *box, INT num )
{
	if ( knl_ob_uuid_zero(box) ) {
		return n;
	}
	n = knl_oj_put(t, n, max, "\"box\":");
	n = knl_oj_put_uuid(t, n, max, box);
	n = knl_oj_put(t, n, max, ",\"panel\":");
	return knl_oj_put_num(t, n, max, (D)num);
}

/* The lists a menu's list was opened from, the nearest first: one that would open itself is not followed */
typedef struct WOCHAIN {
	INT			num;
	CONST struct WOCHAIN	*up;
} WOCHAIN;

LOCAL INT items_put( UB *t, INT n, INT max, CONST T_WMMENU *md, ID owner, CONST WOCHAIN *up );

/*
 * One item of a menu: its row, the item it is (its definition, code and
 * value; its place in a list the program filled, with its words), whether
 * it is grey, and the items of the list it opens (sub, owner's), which a
 * script reaches by pushing it
 */
LOCAL INT item_put( UB *t, INT n, INT max, BOOL *first, INT row, CONST TS_UUID *def, CONST UB *code, D value,
		    INT inlist, CONST UB *label, BOOL grey, INT sub, ID owner, CONST WOCHAIN *up )
{
	CONST WOCHAIN	*c;
	T_WMMENU	*md = NULL;
	BOOL		has = (BOOL)( code != NULL && code[0] != 0 );

	for ( c = up; c != NULL && sub > 0; c = c->up ) {
		if ( c->num == sub ) sub = 0;
	}
	if ( sub > 0 && knl_mn_list_get(sub, owner, &md) < 0 ) {
		md = NULL;
	}
	if ( !has && md == NULL ) {
		return n;			/* a line, or an item no definition names */
	}
	n = knl_oj_put(t, n, max, *first ? "{\"row\":" : ",{\"row\":");
	*first = FALSE;
	n = knl_oj_put_num(t, n, max, (D)row);
	if ( has ) {
		n = knl_oj_put(t, n, max, ",\"def\":");
		n = knl_oj_put_uuid(t, n, max, def);
		n = knl_oj_put(t, n, max, ",\"code\":");
		n = knl_oj_put_str(t, n, max, code);
		n = knl_oj_put(t, n, max, ",\"value\":");
		n = knl_oj_put_num(t, n, max, value);
	}
	if ( inlist > 0 ) {
		n = knl_oj_put(t, n, max, ",\"index\":");
		n = knl_oj_put_num(t, n, max, (D)( inlist - 1 ));
		n = knl_oj_put(t, n, max, ",\"label\":");
		n = knl_oj_put_str(t, n, max, ( label != NULL ) ? label : (CONST UB *)"");
	}
	if ( grey ) {
		n = knl_oj_put(t, n, max, ",\"grey\":true");
	}
	if ( md != NULL ) {
		WOCHAIN	me;

		me.num = sub;
		me.up = up;
		n = knl_oj_put(t, n, max, ",\"sub\":");
		n = items_put(t, n, max, md, owner, &me);
		Kfree(md);
	}
	return knl_oj_put(t, n, max, "}");
}

/* The items of a list a row opens, read from the data box: [ ... ], a row each item */
LOCAL INT items_put( UB *t, INT n, INT max, CONST T_WMMENU *md, ID owner, CONST WOCHAIN *up )
{
	BOOL	first = TRUE;
	INT	i;

	n = knl_oj_put(t, n, max, "[");
	for ( i = 0; i < md->nitem && n >= 0; i++ ) {
		CONST T_WMITEM	*it = &md->item[i];

		n = item_put(t, n, max, &first, i, &it->def, WM_ITEM_CODE(md, it), it->value, it->inlist,
			     WM_ITEM_LABEL(md, it), it->grey, it->sub, owner, up);
	}
	return knl_oj_put(t, n, max, "]");
}

/* The items of an open menu, its rows the panel's parts: ,"items":[ ... ] */
LOCAL INT menu_items_put( UB *t, INT n, INT max, INT pid )
{
	T_WMPART	pt;
	T_WMIDENT	*id;
	BOOL		first = TRUE;
	ID		owner = 0;
	INT		i, cnt = knl_pn_count(pid, NULL);

	(void)knl_pn_defid(pid, NULL, NULL, &owner);
	n = knl_oj_put(t, n, max, ",\"items\":[");
	for ( i = 0; i < cnt && n >= 0; i++ ) {
		UB	*label = NULL;

		if ( knl_pn_part(pid, i, &pt) < E_OK ) continue;
		id = NULL;
		if ( knl_pn_ident(pid, i, &id, NULL) < E_OK ) return E_NOMEM;
		if ( id != NULL && id->inlist > 0 && knl_pn_label(pid, i, &label) == E_NOMEM ) {
			Kfree(id);
			return E_NOMEM;
		}
		n = item_put(t, n, max, &first, i, ( id != NULL ) ? &id->def : NULL, ( id != NULL ) ? id->code : NULL,
			     ( id != NULL ) ? id->value : 0, ( id != NULL ) ? id->inlist : 0, label,
			     (BOOL)( ( pt.type & P_DISABLE ) != 0 ), pt.sub, owner, NULL);
		if ( label != NULL ) Kfree(label);
		if ( id != NULL ) Kfree(id);
	}
	return knl_oj_put(t, n, max, "]");
}

/* The panels on window wid made from a definition: ,"panels":[{"box":...,"panel":n}, ...] */
LOCAL INT win_panels_put( UB *t, INT n, INT max, INT wid )
{
	TS_UUID	box;
	BOOL	first = TRUE;
	INT	i, num, np;

	LOCK();
	np = wo_npnl;
	UNLOCK();
	for ( i = 1; i <= np && n >= 0; i++ ) {
		BOOL	used;

		LOCK();
		used = WOP(i).used;
		UNLOCK();
		if ( !used || wm_panel_wid(i) != wid || knl_pn_defid(i, &box, &num, NULL) < E_OK
		  || knl_ob_uuid_zero(&box) ) {
			continue;
		}
		n = knl_oj_put(t, n, max, first ? ",\"panels\":[{" : ",{");
		first = FALSE;
		n = defid_put(t, n, max, &box, num);
		n = knl_oj_put(t, n, max, "}");
	}
	if ( !first ) {
		n = knl_oj_put(t, n, max, "]");
	}
	return n;
}

/* All of it for what handle *ctx names, in t of max bytes: its length, -1 short of room (knl_oj_make) */
LOCAL INT ids_put( void *ctx, UB *t, INT max )
{
	INT	h = *(INT *)ctx, n = knl_oj_put(t, 0, max, "");

	switch ( H_KIND(h) ) {
	case H_WIN:
		n = win_panels_put(t, n, max, H_A(h));
		break;
	case H_PNL: {
		TS_UUID	box;
		INT	num = 0;

		if ( knl_pn_defid(H_A(h), &box, &num, NULL) >= E_OK && !knl_ob_uuid_zero(&box) ) {
			n = knl_oj_put(t, n, max, ",");
			n = defid_put(t, n, max, &box, num);
		}
		if ( is_menu(h) ) {
			INT	from = 0, row = -1;
			TS_UUID	fu;

			n = menu_items_put(t, n, max, H_A(h));
			/* a list a row opened: the menu it hangs from and that row, so a script pushing the row knows the list */
			if ( knl_pn_menu_from(H_A(h), &from, &row) >= E_OK && from > 0
			  && uuid_of(H_MAKE(H_PNL, from, 0), &fu) ) {
				n = knl_oj_put(t, n, max, ",\"from\":");
				n = knl_oj_put_uuid(t, n, max, &fu);
				n = knl_oj_put(t, n, max, ",\"fromrow\":");
				n = knl_oj_put_num(t, n, max, (D)row);
			}
		}
		break;
	}
	case H_FREE: {
		TS_UUID	box;
		INT	num;

		LOCK();
		box = WOF(H_A(h)).box;
		num = WOF(H_A(h)).boxnum;
		UNLOCK();
		if ( num > 0 ) {
			n = knl_oj_put(t, n, max, ",");
			n = defid_put(t, n, max, &box, num);
		}
		break;
	}
	case H_PART: {
		T_WMIDENT	*id = NULL;
		INT		sheet = 0;

		if ( knl_pn_ident(H_A(h), H_B(h), &id, &sheet) == E_NOMEM ) return E_NOMEM;
		n = knl_oj_put(t, n, max, ",\"sheet\":");
		n = knl_oj_put_num(t, n, max, (D)sheet);
		if ( id != NULL && !knl_ob_uuid_zero(&id->def) ) {
			n = knl_oj_put(t, n, max, ",\"def\":");
			n = knl_oj_put_uuid(t, n, max, &id->def);
			n = knl_oj_put(t, n, max, ",\"code\":");
			n = knl_oj_put_str(t, n, max, id->code);
			n = knl_oj_put(t, n, max, ",\"value\":");
			n = knl_oj_put_num(t, n, max, id->value);
			if ( id->inlist > 0 ) {
				n = knl_oj_put(t, n, max, ",\"index\":");
				n = knl_oj_put_num(t, n, max, (D)( id->inlist - 1 ));
			}
		} else if ( id != NULL ) {
			n = knl_oj_put(t, n, max, ",\"key\":");
			n = knl_oj_put_str(t, n, max, id->code);
		}
		if ( id != NULL ) Kfree(id);
		break;
	}
	default:
		break;
	}
	return n;
}

LOCAL ER wo_gat( INT h, UB *json, SZ size, SZ *p_asize )
{
	TS_UUID	su;
	UB	*name;
	UB	*j, *ids = NULL;
	INT	n, max, ni;

	if ( !alive(h) ) {
		return E_NOEXS;
	}
	ni = knl_oj_make(ids_put, &h, &ids);
	if ( ni < 0 ) {
		return ( ni == -1 ) ? E_LIMIT : (ER)ni;
	}
	n = name_all(h, &name);
	if ( n < 0 ) {
		Kfree(ids);
		return (ER)n;
	}
	/* the name, each byte of it escaped at most six wide, a few numbers, and the definitions */
	max = ( n < ( 0x7FFFFFFF - 1024 - ni ) / 6 ) ? n * 6 + 1024 + ni : 0x7FFFFFFF;
	j = (UB *)Kmalloc(max);
	if ( j == NULL ) {
		Kfree(name);
		Kfree(ids);
		return E_NOMEM;
	}
	n = knl_oj_put(j, 0, max, "{\"name\":");
	n = knl_oj_put_str(j, n, max, name);
	n = knl_oj_put(j, n, max, ",\"tessronos\":{\"window\":{\"sub\":\"");
	n = knl_oj_put(j, n, max, sub_name(sub_of(h)));
	n = knl_oj_put(j, n, max, "\",\"number\":");
	/* one made on its own has a number only while it is placed */
	n = knl_oj_put_num(j, n, max, (D)( ( H_KIND(h) != H_FREE ) ? H_A(h)
					 : ( fr_placed(h) > 0 ) ? H_A(fr_placed(h)) : 0 ));
	if ( H_KIND(h) == H_WIN ) {
		TS_UUID	sh;

		LOCK();
		sh = WOW(H_A(h)).shows;
		UNLOCK();
		if ( !knl_ob_uuid_zero(&sh) ) {
			n = knl_oj_put(j, n, max, ",\"shows\":");
			n = knl_oj_put_uuid(j, n, max, &sh);
		}
		/*
		 * the window it is subordinate to, as it was made with "sub": a
		 * script stuck on a window (11.34.1) is found from either
		 */
		{
			T_WMWIN	w;
			TS_UUID	pu;

			if ( wm_ref(H_A(h), &w) >= E_OK && w.parent > 0 && wm_obj_uuid(w.parent, &pu) >= E_OK ) {
				n = knl_oj_put(j, n, max, ",\"sub\":");
				n = knl_oj_put_uuid(j, n, max, &pu);
			}
		}
	}
	if ( H_KIND(h) == H_FREE ) {
		INT	pl = fr_placed(h);

		n = knl_oj_put(j, n, max, ",\"placed\":");
		n = knl_oj_put(j, n, max, ( pl > 0 ) ? "true" : "false");
		if ( WOF(H_A(h)).sub == OB_S_PART ) {
			n = knl_oj_put(j, n, max, ",\"kind\":");
			n = knl_oj_put_num(j, n, max, (D)WM_PT_KIND(WOF(H_A(h)).pt.type));
		}
	}
	if ( H_KIND(h) == H_PART ) {
		T_WMPART	*pt = part_copy(H_A(h), H_B(h));

		if ( pt != NULL ) {
			n = knl_oj_put(j, n, max, ",\"part\":");
			n = knl_oj_put_num(j, n, max, (D)pt->num);
			n = knl_oj_put(j, n, max, ",\"kind\":");
			n = knl_oj_put_num(j, n, max, (D)WM_PT_KIND(pt->type));
			Kfree(pt);
		}
	}
	if ( uuid_of(h, &su) ) {
		/* the change serial now, as a notice carries it after a change (T_OBNTM.serial) */
		n = knl_oj_put(j, n, max, ",\"serial\":");
		n = knl_oj_put_num(j, n, max, (D)knl_ob_chg_serial(&su));
	}
	n = knl_oj_put(j, n, max, (CONST char *)ids);
	n = knl_oj_put(j, n, max, "}}}");
	Kfree(name);
	Kfree(ids);
	if ( n < 0 ) {
		Kfree(j);
		return E_LIMIT;
	}
	if ( p_asize != NULL ) {
		*p_asize = n;		/* as long as it is: a caller whose room was short knows */
	}
	if ( n > size ) n = (INT)size;
	knl_memcpy(json, j, n);
	Kfree(j);
	return E_OK;
}

/*
 * A part's key (10.11.5), written as "key" of its metadata: by the
 * process that made the panel it is on and placed it (ui_key), so that
 * a script's leave to work other programs' windows does not rename what
 * it names them by. An empty key, or null, takes it away.
 */
LOCAL ER part_key_set( INT h, CONST UB *json, SZ size )
{
	TS_UUID		pu;
	UB		*key;
	ID		maker = 0;
	INT		root, v, n, i, pid = H_A(h);
	ER		er;

	root = knl_oj_root(json, (INT)size);
	v = ( root >= 0 ) ? knl_oj_member(json, (INT)size, root, "key") : -1;
	if ( v < 0 ) {
		return E_OK;
	}
	LOCK();
	pu = WOP(pid).uuid;
	for ( i = 0; i < wo_nfr; i++ ) {
		if ( WOF(i).used && WOF(i).sub == OB_S_PANEL && ts_uuid_same(&WOF(i).uuid, &pu) ) {
			maker = WOF(i).maker;
		}
	}
	UNLOCK();
	if ( maker == 0 || maker != knl_prc_self(NULL, NULL) ) {
		return E_OACV;
	}
	key = (UB *)Kmalloc(size + 1);		/* unescaped, a string is never longer than the text it is in */
	if ( key == NULL ) {
		return E_NOMEM;
	}
	n = knl_oj_str(json, (INT)size, v, key, (INT)size + 1);
	if ( n < 0 ) {
		n = 0;				/* null: none */
	}
	er = knl_pn_set_key(pid, H_B(h), key, n);
	Kfree(key);
	return er;
}

/* A window's title comes from the name written; nothing else is kept */
LOCAL ER wo_sat( INT h, CONST UB *json, SZ size )
{
	UB	*name;
	INT	root, v, n;
	ER	er = E_OK;

	if ( !alive(h) ) {
		return E_NOEXS;
	}
	if ( H_KIND(h) == H_PART ) {
		return part_key_set(h, json, size);
	}
	if ( H_KIND(h) != H_WIN && H_KIND(h) != H_FREE ) {
		return E_OK;
	}
	root = knl_oj_root(json, (INT)size);
	v = ( root >= 0 ) ? knl_oj_member(json, (INT)size, root, "name") : -1;
	if ( v < 0 ) {
		return E_OK;
	}
	/* the name whole: unescaped, a string is never longer than the text it is in */
	name = (UB *)Kmalloc(size + 1);
	if ( name == NULL ) {
		return E_NOMEM;
	}
	n = knl_oj_str(json, (INT)size, v, name, (INT)size + 1);
	if ( n >= 0 && H_KIND(h) == H_FREE ) {
		LOCK();
		er = wm_part_set_label(&WOF(H_A(h)).pt, name, n);	/* whole: E_NOMEM leaves it as it was */
		UNLOCK();
		if ( er >= E_OK ) fr_redraw(h);
	} else if ( n >= 0 ) {
		er = wm_set_title(H_A(h), (CONST char *)name);
		wm_update();		/* the band, drawn through the frames' watched environment */
	}
	Kfree(name);
	return er;
}

/* ---------------------------------------------------------------- objects */

LOCAL ER wo_find( CONST TS_UUID *uuid )
{
	INT	h = locate(uuid);

	return ( h > 0 ) ? E_OK : (ER)h;
}

LOCAL INT wo_open( CONST TS_UUID *uuid, UINT ops )
{
	(void)ops;

	return locate(uuid);
}

LOCAL ER wo_close( INT h )
{
	(void)h;

	return E_OK;
}

LOCAL ER wo_refnam( CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize )
{
	UB	*nm;
	INT	h = locate(uuid);
	ER	er;

	if ( h < 0 ) {
		return (ER)h;
	}
	/* the name whole: the title or the label, as long as the window manager keeps it */
	er = name_all(h, &nm);
	if ( er < E_OK ) {
		return er;
	}
	er = knl_ob_name_put(nm, -1, buf, size, p_asize);
	Kfree(nm);
	return er;
}

LOCAL ER wo_ref( CONST TS_UUID *uuid, T_OBREF *r )
{
	T_OBREC	*recs;
	INT	h = locate(uuid), cnt = 0, i, n;

	if ( h < 0 ) {
		return (ER)h;
	}
	r->type = OB_T_WINDOW;
	r->sub = sub_of(h);
	r->flags = OB_F_VOLATILE;
	r->refcnt = 0;
	/* a panel's: one for each part it has; one made on its own counts as it is made */
	n = ( H_KIND(h) == H_FREE ) ? fr_nrec(h) : nrec_of(h);
	recs = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * (SZ)n);
	if ( recs != NULL && wo_lrc(h, recs, n, &cnt) >= E_OK ) {
		r->nrec = cnt;
		r->size = 0;
		for ( i = 0; i < cnt; i++ ) {
			r->size += recs[i].size;
		}
	}
	if ( recs != NULL ) {
		Kfree(recs);
	}
	return E_OK;
}

LOCAL ER wo_prot( CONST TS_UUID *uuid, T_OBPRT **p_prt )
{
	INT	h = locate(uuid);
	T_OBPRT	*prt;

	if ( h < 0 ) {
		return (ER)h;
	}
	prt = knl_ob_prt_new(0, 0);
	if ( prt == NULL ) {
		return E_NOMEM;
	}
	*p_prt = prt;
	LOCK();
	prt->owner = prt_slot(h)->owner;
	prt->group = prt_slot(h)->group;
	prt->mode = prt_slot(h)->mode;
	UNLOCK();

	return E_OK;
}

/* The owner, the group and the mode are kept; a window has no ACL */
LOCAL ER wo_setprot( CONST TS_UUID *uuid, CONST T_OBPRT *prt )
{
	INT	h = locate(uuid);

	if ( h < 0 ) {
		return (ER)h;
	}
	if ( prt->nacl > 0 || prt->nrmask > 0 ) {
		return E_NOSPT;
	}
	LOCK();
	prt_slot(h)->owner = prt->owner;
	prt_slot(h)->group = prt->group;
	prt_slot(h)->mode = prt->mode & 0777;
	UNLOCK();

	return E_OK;
}


/*
 * The windows asked to be kept off the screen (wm_obj_unseen): the object
 * each is to show and the process it is kept off the screen for, until
 * such a window is made or WM_UNSEEN_MS passes. A table grown twice as
 * long when full, under the lock.
 */
typedef struct {
	TS_UUID	obj;
	ID	pid;
	UD	at;			/* ms, when it was asked */
} WOUNSEEN;
LOCAL WOUNSEEN	*wo_uns = NULL;
LOCAL INT	wo_nuns = 0, wo_uns_cap = 0;

/* Under the lock: entry k let go */
LOCAL void uns_drop( INT k )
{
	wo_uns[k] = wo_uns[--wo_nuns];
}

/* Under the lock: what was asked too long ago forgotten */
LOCAL void uns_expire( void )
{
	UD	now = now_ms();
	INT	k;

	for ( k = wo_nuns - 1; k >= 0; k-- ) {
		if ( now - wo_uns[k].at > WM_UNSEEN_MS ) uns_drop(k);
	}
}

EXPORT ER wm_obj_unseen( CONST TS_UUID *obj, ID pid )
{
	INT	k;
	ER	er = E_OK;

	if ( wo_mtx <= 0 || obj == NULL ) {
		return E_PAR;
	}
	LOCK();
	uns_expire();
	for ( k = wo_nuns - 1; k >= 0; k-- ) {
		if ( ts_uuid_same(&wo_uns[k].obj, obj) ) uns_drop(k);	/* the latest ask is the one kept */
	}
	if ( pid > 0 ) {
		if ( wo_nuns == wo_uns_cap ) {
			INT		cap = ( wo_uns_cap < 8 ) ? 8 : wo_uns_cap * 2;
			WOUNSEEN	*t = (WOUNSEEN *)Kmalloc(sizeof(WOUNSEEN) * (SZ)cap);

			if ( t == NULL ) {
				er = E_NOMEM;
			} else {
				if ( wo_nuns > 0 ) knl_memcpy(t, wo_uns, sizeof(WOUNSEEN) * (SZ)wo_nuns);
				if ( wo_uns != NULL ) Kfree(wo_uns);
				wo_uns = t;
				wo_uns_cap = cap;
			}
		}
		if ( er >= E_OK ) {
			wo_uns[wo_nuns].obj = *obj;
			wo_uns[wo_nuns].pid = pid;
			wo_uns[wo_nuns].at = now_ms();
			wo_nuns++;
		}
	}
	UNLOCK();
	return er;
}

/* A window made to show obj: the process it is to be kept off the screen for, taken; 0 none */
LOCAL ID unseen_take( CONST TS_UUID *obj )
{
	ID	pid = 0;
	INT	k;

	LOCK();
	uns_expire();
	for ( k = 0; k < wo_nuns; k++ ) {
		if ( ts_uuid_same(&wo_uns[k].obj, obj) ) {
			pid = wo_uns[k].pid;
			uns_drop(k);
			break;
		}
	}
	UNLOCK();
	return pid;
}

/* A process ended: what it asked kept off the screen shown, what it asked for forgotten */
LOCAL void unseen_prc_end( ID pid )
{
	INT	*wids, n = 0, i;

	LOCK();
	for ( i = wo_nuns - 1; i >= 0; i-- ) {
		if ( wo_uns[i].pid == pid ) uns_drop(i);
	}
	wids = (INT *)Kmalloc(sizeof(INT) * (SZ)( wo_nwin + 1 ));
	for ( i = 1; i <= wo_nwin && wids != NULL; i++ ) {
		if ( WOW(i).used && WOW(i).unseen == pid ) {
			WOW(i).unseen = 0;
			wids[n++] = i;
		}
	}
	UNLOCK();
	for ( i = 0; i < n; i++ ) {
		panels_draw_on(wids[i]);	/* what its parts were set to while unseen, drawn once */
		(void)wm_show(wids[i], TRUE);
	}
	if ( wids != NULL ) Kfree(wids);
	if ( n > 0 ) {
		wm_update();
	}
}

/*
 * A window made as an object: where it goes and what frame it wears
 * are in the metadata given, {"rect":[l,t,r,b],"attr":n}, and its title
 * is the name. "full":1 makes it the whole screen, "wide":1 as wide as
 * the screen, "shows":"uuid" names the object it shows, and
 * "sub":"uuid" makes it a subordinate window of that window, kept just
 * in front of it (a tool panel over the window it works), and "hidden":1
 * makes it hidden, to be shown once what is in it is set (OB_WR_PLACE
 * with OB_WP_SHOWN). A panel, a
 * menu or a part is made from its definition, which comes in a later
 * stage.
 */
LOCAL ER wo_create( CONST T_OBCRE *c, CONST T_OBPRT *prt, TS_UUID *p_uuid )
{
	T_DPRECT	r;
	UINT		attr = 0;
	INT		wid;
	ER		er = E_SYS;
	TS_UUID		shows, icon, parent;
	BOOL		has_shows = FALSE, has_icon = FALSE, has_parent = FALSE, hidden = FALSE, later = FALSE;
	UB		sh[40];
	ID		maker, unseen;

	if ( c->sub == 0 && c->json != NULL && c->jsonsz > 0 ) {
		/* a copy of a definition is what the definition says it is */
		INT	pdef = knl_oj_path(c->json, (INT)c->jsonsz, "tessronos", "part");
		INT	v = ( pdef >= 0 ) ? knl_oj_member(c->json, (INT)c->jsonsz, pdef, "sub") : -1;
		UB	sub[8];
		T_OBCRE	cc = *c;

		if ( v >= 0 && knl_oj_str(c->json, (INT)c->jsonsz, v, sub, sizeof(sub)) > 0 ) {
			cc.sub = ( sub[0] == 'p' && sub[1] == 'a' && sub[2] == 'n' ) ? OB_S_PANEL
			       : ( sub[0] == 'm' ) ? OB_S_MENU : OB_S_PART;
			return fr_create(&cc, prt, p_uuid);
		}
	}
	if ( c->sub == OB_S_PANEL || c->sub == OB_S_MENU || c->sub == OB_S_PART ) {
		return fr_create(c, prt, p_uuid);
	}
	if ( c->sub != 0 && c->sub != OB_S_WINDOW ) {
		return E_PAR;
	}
	/* a window asked for with no rectangle: from the corner of the screen new windows open on */
	r.left = wm_new_x(100);
	r.top = wm_new_y(100);
	r.right = r.left + 400;
	r.bottom = r.top + 300;
	if ( c->json != NULL && c->jsonsz > 0 ) {
		CONST UB	*j = c->json;
		INT		len = (INT)c->jsonsz;
		INT		root = knl_oj_root(j, len);
		INT		v, pos, e, k = 0;
		D		d, val[4];

		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "rect") : -1;
		pos = v;
		while ( v >= 0 && k < 4 && ( e = knl_oj_next(j, len, v, &pos) ) >= 0 ) {
			if ( !knl_oj_num(j, len, e, &val[k]) ) break;
			k++;
		}
		if ( k == 4 ) {
			r.left = (INT)val[0];
			r.top = (INT)val[1];
			r.right = (INT)val[2];
			r.bottom = (INT)val[3];
		}
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "attr") : -1;
		if ( v >= 0 && knl_oj_num(j, len, v, &d) ) {
			attr = (UINT)d;
		}
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "full") : -1;
		if ( v >= 0 && knl_oj_num(j, len, v, &d) && d != 0 ) {
			INT	sw, sh;

			T_DPRECT	on;

			(void)sw;
			(void)sh;
			wm_screen_at(( r.left + r.right ) / 2, ( r.top + r.bottom ) / 2, &on);
			r = on;
		}
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "wide") : -1;
		if ( v >= 0 && knl_oj_num(j, len, v, &d) && d != 0 ) {
			INT	sw, sh;

			T_DPRECT	on;

			(void)sw;
			(void)sh;
			wm_screen_at(( r.left + r.right ) / 2, ( r.top + r.bottom ) / 2, &on);
			r.left = on.left;
			r.right = on.right;
		}
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "shows") : -1;
		if ( v >= 0 && knl_oj_str(j, len, v, sh, sizeof(sh)) > 0
		  && ts_str_to_uuid((CONST char *)sh, &shows) >= E_OK ) {
			has_shows = TRUE;
		}
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "sub") : -1;
		if ( v >= 0 && knl_oj_str(j, len, v, sh, sizeof(sh)) > 0
		  && ts_str_to_uuid((CONST char *)sh, &parent) >= E_OK ) {
			has_parent = TRUE;
		}
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "hidden") : -1;
		hidden = (BOOL)( v >= 0 && knl_oj_num(j, len, v, &d) && d != 0 );
		/* the keys given once the program says it is ready for them (OB_WP_FOCUS written), not now */
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "keyslater") : -1;
		later = (BOOL)( v >= 0 && knl_oj_num(j, len, v, &d) && d != 0 );
		/* the object whose icon the window wears: the program's, for a program's own window */
		v = ( root >= 0 ) ? knl_oj_member(j, len, root, "icon") : -1;
		if ( v >= 0 && knl_oj_str(j, len, v, sh, sizeof(sh)) > 0
		  && ts_str_to_uuid((CONST char *)sh, &icon) >= E_OK ) {
			has_icon = TRUE;
		}
	}
	maker = knl_prc_self(NULL, NULL);
	/* a window a script asked to work unseen: made hidden, and it stays so (wm_obj_unseen) */
	unseen = has_shows ? unseen_take(&shows) : 0;
	if ( unseen > 0 ) {
		hidden = TRUE;
	}
	wid = wm_open(&r, attr, (CONST char *)c->name);
	if ( wid < 0 ) {
		return (ER)wid;
	}
	if ( hidden ) {
		(void)wm_show(wid, FALSE);	/* before anything of it is built */
	}
	LOCK();
	if ( wid <= wo_nwin && WOW(wid).used ) {
		WOW(wid).prt.owner = prt->owner;
		WOW(wid).prt.group = prt->group;
		WOW(wid).prt.mode = prt->mode & 0777;
		WOW(wid).drive = TRUE;	/* nobody else reads its input */
		WOW(wid).maker = maker;
		WOW(wid).unseen = unseen;
		if ( has_shows ) {
			WOW(wid).shows = shows;
		}
		*p_uuid = WOW(wid).uuid;
		er = E_OK;
	}
	UNLOCK();
	if ( er >= E_OK && has_parent ) {
		INT	pw = wm_obj_wid(&parent);

		if ( pw > 0 ) {
			(void)wm_set_parent(wid, pw);
		}
	}
	if ( er >= E_OK ) {
		open_rank(wid, maker, attr, has_parent);
	}
	/*
	 * A window a program asks something in (a pop-up, over its own) has
	 * the keys while it is up: what is typed is typed into it.
	 */
	if ( er >= E_OK && later && maker > 0
	  && ( ( attr & WM_ATTR_POPUP ) != 0 || ( unseen <= 0 && open_wants(wid, maker, attr, has_parent) ) ) ) {
		/*
		 * Made to take the keys once its program is ready for them: it
		 * takes them when the program writes OB_WP_FOCUS, after it has
		 * asked for its keys and put its panel on it (10.11.2), so that
		 * no key typed into it goes before there is anything to take it
		 */
		LOCK();
		if ( wid <= wo_nwin && WOW(wid).used ) WOW(wid).keys_due = TRUE;
		UNLOCK();
	} else if ( er >= E_OK && later ) {
		/* it would not have taken them now: nor does it later */
	} else if ( er >= E_OK && ( attr & WM_ATTR_POPUP ) != 0 ) {
		INT	was = wm_focused();

		LOCK();
		if ( wid <= wo_nwin && WOW(wid).used ) WOW(wid).back = was;
		UNLOCK();
		(void)wm_focus(wid);
	} else if ( er >= E_OK && unseen <= 0 ) {
		open_activate(wid, maker, attr, has_parent);	/* one kept off the screen does not take the keys */
	}
	if ( er < E_OK ) {
		(void)wm_close(wid);
	} else if ( has_icon ) {
		icon_of(wid, &icon);
	} else if ( has_shows ) {
		icon_of(wid, &shows);
	}
	wm_update();			/* a new window: its frame as well as its work area */

	return er;
}

LOCAL ER wo_remove( CONST TS_UUID *uuid )
{
	INT	h = locate(uuid);
	ER	er;

	if ( h < 0 ) {
		return (ER)h;
	}
	switch ( H_KIND(h) ) {
	case H_FREE:
		return fr_remove(h);
	case H_WIN: {
		BOOL	drive;
		INT	back;

		LOCK();
		drive = WOW(H_A(h)).drive;
		back = WOW(H_A(h)).back;
		UNLOCK();
		if ( !drive ) {
			/*
			 * A window its program opened is the program's to
			 * close: it has things to keep before it goes. It is
			 * asked, and closes when it has.
			 */
			win_post(H_A(h), OB_E_CLOSE, NULL);
			return E_OK;
		}
		{
			BOOL	had = (BOOL)( wm_focused() == H_A(h) );

			er = wm_close(H_A(h));
			if ( had && back > 0 ) (void)wm_focus(back);	/* the keys back where they were */
		}
		wm_update();
		return er;
	}
	case H_PNL:
		er = wm_panel_close(H_A(h));
		wm_update();
		return er;
	default:
		return E_NOSPT;			/* a part goes with its panel */
	}
}

/* Every window, panel and part, after 'from', in UUID order */
LOCAL ER wo_lst( CONST TS_UUID *from, TS_UUID *buf, INT n, INT *p_cnt )
{
	TS_UUID	*all;
	INT	max;
	INT	cnt = 0, i, k;

	LOCK();
	max = wo_nfr + wo_nwin;
	for ( i = 1; i <= wo_npnl; i++ ) {
		if ( WOP(i).used ) max += 1 + WOP(i).npart;
	}
	all = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)max);
	if ( all == NULL ) {
		UNLOCK();
		return E_NOMEM;
	}
	for ( i = 0; i < wo_nfr; i++ ) {
		if ( WOF(i).used ) all[cnt++] = WOF(i).uuid;
	}
	for ( i = 1; i <= wo_nwin; i++ ) {
		if ( WOW(i).used ) all[cnt++] = WOW(i).uuid;
	}
	for ( i = 1; i <= wo_npnl; i++ ) {
		if ( !WOP(i).used ) continue;
		all[cnt++] = WOP(i).uuid;
		for ( k = 0; k < WOP(i).npart; k++ ) {
			all[cnt++] = WOP(i).part[k];
		}
	}
	UNLOCK();

	/* the few there are, in order */
	for ( i = 1; i < cnt; i++ ) {
		TS_UUID	u = all[i];

		for ( k = i; k > 0 && ts_uuid_cmp(&all[k - 1], &u) > 0; k-- ) {
			all[k] = all[k - 1];
		}
		all[k] = u;
	}
	for ( i = 0, k = 0; i < cnt && k < n; i++ ) {
		if ( i > 0 && ts_uuid_cmp(&all[i], &all[i - 1]) == 0 ) {
			continue;			/* one placed is in two tables */
		}
		if ( from == NULL || knl_ob_uuid_zero(from) || ts_uuid_cmp(&all[i], from) > 0 ) {
			buf[k++] = all[i];
		}
	}
	Kfree(all);
	*p_cnt = k;

	return E_OK;
}

LOCAL ER wo_apd( INT h, UINT rt, UINT sub, INT *p_recno )
{
	if ( !alive(h) ) {
		return E_NOEXS;
	}
	return ( H_KIND(h) == H_FREE && p_recno != NULL ) ? fr_apd(h, rt, sub, p_recno)
							 : E_NOSPT;
}

LOCAL ER wo_map( INT h, INT recno, INT target, T_OBMAP *m )
{
	if ( target < 0 ) {
		return E_NOSPT;			/* a window is not mapped into a space */
	}
	if ( !alive(h) || !alive(target) ) {
		return E_NOEXS;
	}
	if ( recno != 0 ) {
		return E_PAR;			/* the object as a whole */
	}
	return ( H_KIND(h) == H_FREE ) ? fr_map(h, target, m) : E_NOSPT;
}

LOCAL ER wo_unm( INT h, INT recno, INT target )
{
	if ( !alive(h) ) {
		return E_NOEXS;
	}
	if ( recno != 0 ) {
		return E_PAR;
	}
	return ( H_KIND(h) == H_FREE ) ? fr_unm(h, target) : E_NOSPT;
}

LOCAL CONST T_OBMGR wo_mgr = {
	OB_T_WINDOW, 0, "window",
	wo_find, wo_ref, wo_prot, wo_setprot, wo_create, wo_remove,
	wo_open, wo_close, wo_rea, wo_wri, wo_apd, wo_trn, NULL, wo_lrc,
	wo_gat, wo_sat, NULL, wo_lst, NULL,
	NULL, NULL, NULL, NULL,
	wo_map, wo_unm,
	/* no icon of their own */
	NULL, NULL,
	NULL,			/* records replaced by writing over them */
	NULL,			/* nothing to wait for */
	NULL,			/* nothing comes in to wait for (ob_rea_tmo) */
	NULL,
	wo_refnam,
	NULL			/* nothing written after the end (O_APPEND) */
};

/* The window manager registered with the name manager, which must be up */
EXPORT ER knl_wmobj_init( void )
{
	T_CMTX	cmtx;
	INT	no;

	if ( wo_mtx > 0 ) {
		return E_OK;
	}
	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	wo_mtx = tk_cre_mtx(&cmtx);
	if ( wo_mtx <= 0 ) {
		return (ER)wo_mtx;
	}
	cmtx.mtxatr = TA_TFIFO;
	wo_peek_mtx = tk_cre_mtx(&cmtx);	/* one question of the person's at a time; none: asked as they come */
	if ( wo_peek_mtx < 0 ) {
		wo_peek_mtx = 0;
	}
	cmtx.mtxatr = TA_TFIFO;
	kq_mtx = tk_cre_mtx(&cmtx);
	cmtx.mtxatr = TA_INHERIT;		/* the input's task may wait on a reader of a program's */
	kq_wmtx = tk_cre_mtx(&cmtx);
	if ( kq_mtx > 0 && kq_wmtx > 0 ) {
		knl_obchan_hooks(kq_taken, kq_dropped);
	} else {
		/* none: every key is worked as it comes */
		if ( kq_mtx > 0 ) (void)tk_del_mtx(kq_mtx);
		if ( kq_wmtx > 0 ) (void)tk_del_mtx(kq_wmtx);
		kq_mtx = kq_wmtx = 0;
	}
	no = knl_ob_regist(&wo_mgr);

	return ( no > 0 ) ? E_OK : (ER)no;
}
