/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_dtwin.c
 *	The desktop's windows with a part of their own (DTOWN, design 11.1):
 *	ディスク修復 and its 障害情報, スライド; and a record of 実時間制御TAD
 *	played in MPEG Player's window (design 11.12, 15.5.1)
 *
 *	The desktop is started as it starts on the machine and each of them
 *	is opened as a double press opens it, asked of the desktop as a
 *	program asks (DT_RQ_OPEN). The pointer, its buttons and the keys are
 *	put in as the devices would report them, and each window is worked
 *	as any window of the desktop's is:
 *
 *	  the second button in the work area opens the window's menu (a
 *	  popup comes up, and the desktop says so on the console), Escape
 *	  puts it away; a row of it chosen with the first button does what
 *	  the row says -- the menu opens with 閉じる on the pointer's row the
 *	  first time, the rows MN_ROW apart, a line a row too
 *	  the band carries the window and the corner at its foot sizes it
 *	  a letter with Ctrl chooses the item of the menu that has it: Ctrl+E
 *	  closes it, and the part says it closed
 *
 *	What the parts did is read from the console, where they say it.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/hid.h>
#include <ts/ob.h>
#include <ts/wm.h>
#include <ts/om.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/proc.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include <ts/disp.h>

#define LOG_MAX		( 128 * 1024 )
#define MN_ROW		20		/* a row of a menu */
#define MN_AWAY		99		/* no row chosen: the menu put away with Escape */

#define K_ESC		0x29
#define K_E		0x08
#define K_S		0x16
#define K_RIGHT		0x4F
#define K_SPACE		0x2C

#define DT_SLIDE_DECK	"72c584f2-af6c-45cb-8dfc-3f181d13cd0a"	/* 実時間TADデモ: three slides */
#define DT_PLAYER_10_4	"01a0d8c5-6a04-7a04-8a04-5e1a7d000004"	/* 10.4 アニメーションとの同期 */

LOCAL UB	*logb;
LOCAL BOOL	up;

/* ---------------------------------------------------------------- the console */

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL INT find( CONST UB *s, INT n, CONST char *w, INT from )
{
	INT	i, k, wl = s_len(w);

	for ( i = from; i + wl <= n; i++ ) {
		for ( k = 0; k < wl && s[i + k] == (UB)w[k]; k++ ) ;
		if ( k == wl ) return i;
	}
	return -1;
}

LOCAL INT log_from( UD pos, UB *buf, INT max )
{
	INT	n = 0, k;

	while ( n < max && ( k = tm_log_read(&pos, buf + n, max - n) ) > 0 ) n += k;
	return n;
}

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, logb, LOG_MAX) > 0 ) ;
	return pos;
}

/* Waited for (tries tenths of a second) until the console says w after pos */
LOCAL BOOL wait_for( UD pos, CONST char *w, INT tries )
{
	INT	i, n;

	for ( i = 0; i < tries; i++ ) {
		n = log_from(pos, logb, LOG_MAX);
		if ( find(logb, n, w, 0) >= 0 ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* ---------------------------------------------------------------- the hand */

LOCAL void hid( UINT type, INT x, INT y, UINT code, UINT mods )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.x = x;
	e.y = y;
	e.code = code;
	e.mods = mods;
	(void)kt_inject(&e);
	tk_dly_tsk(60);
}

/* A button pressed and let go at a place of the screen */
LOCAL void click( INT x, INT y, UINT button )
{
	hid(HID_EV_MOVE, x, y, 0, 0);
	hid(HID_EV_BTN_DOWN, x, y, button, 0);
	hid(HID_EV_BTN_UP, x, y, button, 0);
	tk_dly_tsk(500);			/* not taken for a second press */
}

/* Pressed at one place, carried to another in steps, let go there */
LOCAL void drag( INT x0, INT y0, INT x1, INT y1 )
{
	INT	k;

	hid(HID_EV_MOVE, x0, y0, 0, 0);
	hid(HID_EV_BTN_DOWN, x0, y0, 0, 0);
	for ( k = 1; k <= 8; k++ ) {
		hid(HID_EV_MOVE, x0 + ( x1 - x0 ) * k / 8, y0 + ( y1 - y0 ) * k / 8, 0, 0);
	}
	hid(HID_EV_BTN_UP, x1, y1, 0, 0);
	tk_dly_tsk(300);
}

LOCAL void key( UINT code, UINT mods )
{
	hid(HID_EV_KEY_DOWN, 0, 0, code, mods);
	hid(HID_EV_KEY_UP, 0, 0, code, mods);
	tk_dly_tsk(200);
}

/* ---------------------------------------------------------------- the windows */

/* The window of that title, waited for a few seconds; 0 when there is none */
LOCAL INT win_titled( CONST char *title, INT tries )
{
	INT	wids[32], n, i, k;
	char	t[WM_TITLE_MAX];

	for ( k = 0; k < tries; k++ ) {
		n = wm_list(wids, 32);
		for ( i = 0; i < n; i++ ) {
			if ( wm_title(wids[i], t, sizeof(t)) >= 0 && knl_strcmp(t, title) == 0 ) return wids[i];
		}
		tk_dly_tsk(100);
	}
	return 0;
}

LOCAL INT popups( void )
{
	T_WMWIN	w;
	INT	wid, n = 0;

	for ( wid = 1; wid <= knl_wm_nwin(); wid++ ) {
		if ( wm_ref(wid, &w) >= E_OK && w.visible && ( w.attr & WM_ATTR_POPUP ) != 0 ) n++;
	}
	return n;
}

/* The desktop asked to open an object, as a process asks it */
LOCAL ER ask_open( CONST char *us )
{
	TS_UUID	d;
	T_DTREQ	rq;
	SZ	asz = 0;
	ID	k;
	ER	er;

	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 9;
	rq.recno = -1;
	er = ts_str_to_uuid(us, &rq.target);
	if ( er >= E_OK ) er = ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	if ( k <= 0 ) return (ER)k;
	er = ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz);
	ob_cls_obj(k);
	return er;
}

/*
 * The menu of the second button opened at a place of the work area: a
 * popup more, and the line its program says of it ('said'); Escape puts
 * it away, or a row 'rows' below the one on the pointer is chosen
 * (MN_AWAY: none)
 */
LOCAL BOOL menu_at( INT wid, INT dx, INT dy, CONST char *said, INT rows )
{
	T_WMWIN	w;
	INT	before = popups(), i, x, y;
	UD	pos;

	if ( wm_ref(wid, &w) < E_OK ) return FALSE;
	x = w.work.left + dx;
	y = w.work.top + dy;
	pos = log_now();
	click(x, y, 1);
	for ( i = 0; i < 30 && popups() == before; i++ ) tk_dly_tsk(100);
	KT_ASSERT(popups() > before);
	KT_ASSERT(wait_for(pos, said, 30));
	if ( rows == MN_AWAY ) {
		key(K_ESC, 0);
		for ( i = 0; i < 30 && popups() > before; i++ ) tk_dly_tsk(100);
		KT_ASSERT_EQ(popups(), before);
		return TRUE;
	}
	hid(HID_EV_MOVE, x + 8, y + rows * MN_ROW / 2, 0, 0);
	click(x + 8, y + rows * MN_ROW, 0);
	return TRUE;
}

/* The band carries the window, the corner at its foot sizes it */
LOCAL void carry_and_size( INT wid, BOOL sizes )
{
	T_WMWIN	w0, w1, w2;

	KT_ASSERT_ER(wm_ref(wid, &w0), E_OK);
	drag(w0.outer.left + 120, w0.outer.top + 8, w0.outer.left + 150, w0.outer.top + 28);
	KT_ASSERT_ER(wm_ref(wid, &w1), E_OK);
	KT_ASSERT_EQ(w1.outer.left, w0.outer.left + 30);
	KT_ASSERT_EQ(w1.outer.top, w0.outer.top + 20);
	KT_ASSERT_EQ(w1.outer.right - w1.outer.left, w0.outer.right - w0.outer.left);
	if ( !sizes ) return;
	drag(w1.outer.right - 3, w1.outer.bottom - 3, w1.outer.right + 37, w1.outer.bottom + 27);
	KT_ASSERT_ER(wm_ref(wid, &w2), E_OK);
	KT_ASSERT_EQ(w2.outer.left, w1.outer.left);
	KT_ASSERT_EQ(w2.outer.right - w2.outer.left, w1.outer.right - w1.outer.left + 40);
	KT_ASSERT_EQ(w2.outer.bottom - w2.outer.top, w1.outer.bottom - w1.outer.top + 30);
}

/* ---------------------------------------------------------------- the tests */

LOCAL void test_setup( void )
{
	UD	pos;
	INT	i;

	pos = log_now();
	KT_ASSERT_ER(dt_start(), E_OK);
	up = wait_for(pos, "TessronOS desktop: start", 100);
	KT_ASSERT(up);
	if ( !up ) return;
	for ( i = 0; i < 50; i++ ) {
		TS_UUID	d;

		if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) break;
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	KT_ASSERT(kt_desk_settled());
}

/*
 * A request of a size a program built for an older form writes, as one of
 * the releases did (R1.000: 368 bytes, answered in 48; R1.100 to R1.400:
 * 904, answered in 280) or as the forms between did: taken, and answered
 * in the size that form read. One of a size of no form is answered E_PAR
 * in the size of the form most programs read, not left unanswered.
 */
LOCAL ER ask_sized( ID ans, TS_UUID *reply, SZ size, UINT seq, SZ *p_asz )
{
	TS_UUID	d;
	UB	*buf = (UB *)Kcalloc(1, ( size > (SZ)sizeof(T_DTANS) ) ? (size_t)size : sizeof(T_DTANS));
	T_DTREQ	*rq = (T_DTREQ *)buf;
	T_DTANS	*an = (T_DTANS *)Kcalloc(1, sizeof(T_DTANS) + 64);
	SZ	asz = 0;
	ID	k;
	ER	er;

	if ( buf == NULL || an == NULL ) {
		if ( buf != NULL ) Kfree(buf);
		if ( an != NULL ) Kfree(an);
		return E_NOMEM;
	}
	rq->req = DT_RQ_WIN_LIST;
	rq->seq = seq;
	rq->recno = -1;
	rq->reply = *reply;
	er = ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d);
	k = ( er >= E_OK ) ? ob_opn_obj(&d, OB_OP_WRITE) : (ID)er;
	if ( k > 0 ) {
		er = ob_wri_rec(k, 0, 0, buf, size, &asz);
		ob_cls_obj(k);
	} else {
		er = (ER)k;
	}
	if ( er >= E_OK ) er = ob_rea_tmo(ans, 0, 0, an, sizeof(T_DTANS) + 64, p_asz, 5000);
	if ( er >= E_OK ) er = ( an->seq == seq ) ? an->er : E_SYS;
	Kfree(buf);
	Kfree(an);
	return er;
}

LOCAL void test_old_forms( void )
{
	static CONST SZ	taken[] = { 368, 392, 388, 904, 900, 920, 916 };
	static CONST SZ	ansz[]  = {  48, 280, 280, 280, 280, 280, 280 };
	T_OBCRE		c;
	TS_UUID		reply;
	ID		ans;
	SZ		asz;
	INT		i;

	if ( !up ) KT_SKIP("no desktop");
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &reply), E_OK);
	ans = ob_opn_obj(&reply, OB_OP_READ);
	KT_ASSERT(ans > 0);
	if ( ans <= 0 ) return;
	for ( i = 0; i < (INT)( sizeof(taken) / sizeof(taken[0]) ); i++ ) {
		asz = 0;
		KT_ASSERT_ER(ask_sized(ans, &reply, taken[i], 100 + (UINT)i, &asz), E_OK);
		KT_ASSERT_EQ(asz, ansz[i]);
	}
	/* no form is 500 bytes long */
	asz = 0;
	KT_ASSERT_ER(ask_sized(ans, &reply, (SZ)500, 200, &asz), E_PAR);
	KT_ASSERT_EQ(asz, (SZ)280);
	ob_cls_obj(ans);
	(void)ob_del_obj(&reply);
}

/*
 * ディスク修復 (a process, application/diskfix): its menu, which the
 * program says it opened ("dfix: menu"); ドライブの一覧を更新 and 完全
 * chosen in it, the window carried and sized, and closed with Ctrl+E
 */
LOCAL void test_diskfix( void )
{
	UD	pos;
	INT	wid;

	if ( !up ) KT_SKIP("no desktop");
	pos = log_now();
	KT_ASSERT_ER(ask_open(SYSDEF_PROG_DISKFIX), E_OK);
	/* opened, or brought to the front when the repair at start (the dfix suite's) had opened it */
	(void)wait_for(pos, "dfix: opened", 30);
	wid = win_titled("ディスク修復", 30);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	tk_dly_tsk(300);
	(void)menu_at(wid, 300, 280, "dfix: menu", MN_AWAY);
	(void)kt_shot("/boot/DTWIN0.PPM");
	/* 完全, the tenth row below 閉じる */
	pos = log_now();
	(void)menu_at(wid, 300, 120, "dfix: menu", 10);
	KT_ASSERT(wait_for(pos, "dfix: chosen dfix.full", 30));
	/* ドライブの一覧を更新, two rows below 完全 now on the pointer's row */
	pos = log_now();
	(void)menu_at(wid, 300, 120, "dfix: menu", 2);
	KT_ASSERT(wait_for(pos, "dfix: chosen dfix.list", 30));
	carry_and_size(wid, TRUE);
	pos = log_now();
	key(K_E, HID_MOD_LCTRL);
	KT_ASSERT(wait_for(pos, "dfix: closed", 30));
	KT_ASSERT_EQ(win_titled("ディスク修復", 3), 0);
}

/*
 * スライド: over the whole screen with no frame; its menu, 次へ進む
 * chosen in it, a key of its own, and closed with Ctrl+E
 */

/*
 * More than one output (10.4.8): the back buffer is larger than the main
 * screen. A touch screen's and a pen's places are then taken on the main
 * screen only, not across the view these tests measure them against.
 */
LOCAL BOOL outputs_more( void )
{
	T_DISPSPEC	s;

	return (BOOL)( ts_disp_ref(&s) >= E_OK && s.width != s.main_w );
}

LOCAL void test_slide( void )
{
	UD	pos;
	INT	wid;

	if ( !up ) KT_SKIP("no desktop");
	if ( outputs_more() ) KT_SKIP("more than one output: the slide's presses are aimed at a view of one screen");
	pos = log_now();
	KT_ASSERT_ER(ask_open(DT_SLIDE_DECK), E_OK);
	if ( !wait_for(pos, "slide: 1 of", 80) ) {
		KT_SKIP("no slides to show");
	}
	/* a window with no band has no name in the list of windows: the one that has the keys */
	tk_dly_tsk(300);
	wid = wm_focused();
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	{
		T_WMWIN	w;
		INT	sw = 0, sh = 0;

		wm_screen(&sw, &sh);
		KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
		KT_ASSERT_EQ(w.outer.left, 0);
		KT_ASSERT_EQ(w.outer.right, sw);
		KT_ASSERT_EQ(w.work.bottom, sh);		/* over the message line too */
	}
	/* the slides are a process (application/slide), which says its menu and choice itself */
	(void)menu_at(wid, 640, 400, "slide: menu", MN_AWAY);
	(void)kt_shot("/boot/DTWIN1.PPM");
	pos = log_now();
	(void)menu_at(wid, 640, 300, "slide: menu", 2);		/* 次へ進む */
	KT_ASSERT(wait_for(pos, "slide: chosen slide.next", 30));
	KT_ASSERT(wait_for(pos, "slide: 2 of", 30));
	pos = log_now();
	key(K_RIGHT, 0);
	KT_ASSERT(wait_for(pos, "slide: 3 of", 30));
	pos = log_now();
	key(K_E, HID_MOD_LCTRL);
	KT_ASSERT(wait_for(pos, "slide: closed", 30));
	KT_ASSERT(wm_focused() != wid);
}

/*
 * MPEG Player playing a record of 実時間制御TAD: opened as a double press
 * opens it (its applist names basic-player, the player's alias), the
 * scene played in the player's window by the player it links
 * (lib/librtplay); a press there given to the program, Space begins or
 * holds it, the pointer's moves given to it, the window sized (the scene
 * laid out again), closed with Ctrl+E -- the player let go by its
 * process -- and opened again and ended from outside, its window going
 * with it
 */
LOCAL void test_player( void )
{
	UD	pos;
	INT	wid;
	ID	pid;
	T_WMWIN	w;

	if ( !up ) KT_SKIP("no desktop");
	pos = log_now();
	KT_ASSERT_ER(ask_open(DT_PLAYER_10_4), E_OK);
	if ( !wait_for(pos, "player: hosted", 150) ) {
		KT_SKIP("no MPEG Player to play 実時間制御TAD");
	}
	wid = win_titled("MPEG Player", 30);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	tk_dly_tsk(800);
	(void)kt_shot("/boot/DTWIN2.PPM");

	/* a press on the scene is the program's; the window has the keys after it */
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	pos = log_now();
	click(w.work.left + 200, w.work.top + 150, 0);
	KT_ASSERT(wait_for(pos, "op press", 30));
	/* the pointer over the scene goes to the program too (mouseenter, mouseleave) */
	hid(HID_EV_MOVE, w.work.left + 260, w.work.top + 170, 0, 0);
	hid(HID_EV_MOVE, w.work.left + 300, w.work.top + 190, 0, 0);
	KT_ASSERT(wait_for(pos, "op move", 30));
	pos = log_now();
	key(K_SPACE, 0);
	KT_ASSERT(wait_for(pos, "op toggle", 30));
	tk_dly_tsk(500);
	(void)kt_shot("/boot/DTWIN3.PPM");

	/* the corner sizes the window, and the scene is laid out in the new video area */
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	pos = log_now();
	drag(w.outer.right - 3, w.outer.bottom - 3, w.outer.right + 77, w.outer.bottom + 47);
	KT_ASSERT(wait_for(pos, "op area", 50));

	pos = log_now();
	key(K_E, HID_MOD_LCTRL);
	KT_ASSERT(wait_for(pos, "closed by its process", 100));
	tk_dly_tsk(500);
	KT_ASSERT_EQ(win_titled("MPEG Player", 30), 0);

	/* ended from outside: the player goes with the process, and the window with it */
	pos = log_now();
	KT_ASSERT_ER(ask_open(DT_PLAYER_10_4), E_OK);
	KT_ASSERT(wait_for(pos, "player: hosted", 150));
	wid = win_titled("MPEG Player", 30);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	pid = knl_wmobj_maker(wid);
	KT_ASSERT(pid > 0);
	pos = log_now();
	KT_ASSERT_ER(ts_ter_prc(pid, TS_ABORT_TERM), E_OK);
	tk_dly_tsk(1000);
	KT_ASSERT_EQ(win_titled("MPEG Player", 30), 0);
}

/* ---------------------------------------------------------------- a finger */

#if defined(_QEMU_VIRT_) || defined(X64)
IMPORT BOOL kt_touch_plug( void );
IMPORT void kt_touch_at( INT id, BOOL on, INT sx, INT sy );
IMPORT void kt_touch_unplug( void );

LOCAL INT	finger = 40;

/* A finger touching at one place, carried to another in steps, let go there */
LOCAL void finger_drag( INT x0, INT y0, INT x1, INT y1 )
{
	INT	k;

	finger++;
	kt_touch_at(finger, TRUE, x0, y0);
	tk_dly_tsk(60);
	for ( k = 1; k <= 8; k++ ) {
		kt_touch_at(finger, TRUE, x0 + ( x1 - x0 ) * k / 8, y0 + ( y1 - y0 ) * k / 8);
		tk_dly_tsk(60);
	}
	kt_touch_at(finger, FALSE, x1, y1);
	tk_dly_tsk(600);			/* not the second of a double tap */
}

/*
 * The record a program's window shows, as it is stored: with save, the
 * window told to save first (Ctrl+S) and its program's word waited for.
 * NULL when it shows none; the caller frees it.
 */
LOCAL T_TAD *shown_rec( INT wid, BOOL save )
{
	TS_UUID	u;
	UB	*xml;
	SZ	size = 0;
	T_TAD	*rec = NULL;

	if ( !wm_obj_shown(wid, &u) ) return NULL;
	if ( save ) {
		UD	pos = log_now();

		wm_raise(wid);
		(void)wm_focus(wid);
		key(K_S, HID_MOD_LCTRL);
		(void)wait_for(pos, "saved (", 30);
	}
	om_store_forget(&u);
	xml = om_obj_record(&u, 0, &size);
	if ( xml == NULL ) return NULL;
	if ( tad_parse(xml, size, NULL, &rec) < E_OK ) rec = NULL;
	Kfree(xml);
	return rec;
}

/*
 * Link lk of the record a cabinet's window shows, where it is on the
 * screen (a cabinet shows its record at life size from the corner of the
 * work area, unscrolled) and where it is in the record
 */
LOCAL BOOL link_screen( INT wid, CONST T_TAD *rec, INT lk, T_DPRECT *b, T_DPRECT *in )
{
	T_WMWIN	w;
	T_VOBJ	v = { .recno = 0 };

	if ( rec == NULL || tad_lnk_get(rec, lk, &v) < E_OK || wm_ref(wid, &w) < E_OK ) return FALSE;
	if ( in != NULL ) {
		in->left = v.left;
		in->top = v.top;
		in->right = v.right;
		in->bottom = v.bottom;
	}
	b->left = w.work.left + v.left;
	b->top = w.work.top + v.top;
	b->right = w.work.left + v.right;
	b->bottom = w.work.top + v.bottom;
	return TRUE;
}

/* The width link lk comes to in the record the window saves */
LOCAL INT saved_w( INT wid, INT lk )
{
	T_TAD		*rec = shown_rec(wid, TRUE);
	T_DPRECT	b, in;
	INT		w = -1;

	if ( link_screen(wid, rec, lk, &b, &in) ) w = in.right - in.left;
	if ( rec != NULL ) tad_free(rec);
	return w;
}

/* A real object of the store with a record 0 of xmlTAD, the program app its own */
LOCAL ER make_obj( CONST char *name, CONST char *app, CONST char *win, CONST char *xml, TS_UUID *u )
{
	char	json[320];
	T_OBCRE	c;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\",\"applist\":{\"%s\":{\"name\":\"x\",\"defaultOpen\":true}}%s}",
		   name, app, win);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	er = ts_str_to_uuid(SYSDEF_CABINET, &c.near);
	if ( er >= E_OK ) er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(u, OB_OP_ALL);
	if ( k <= 0 ) return E_NOEXS;
	er = ob_apd_rec(k, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, xml, s_len(xml), &asz);
	ob_cls_obj(k);
	return er;
}

/* Whether a place of the screen is on none of the links of the window there, or on the ground */
LOCAL BOOL bare_at( INT x, INT y )
{
	INT		wid = wm_at(x, y), k, n;
	T_TAD		*rec;
	T_DPRECT	b;
	BOOL		bare = TRUE;

	if ( wid <= 0 ) return TRUE;
	rec = shown_rec(wid, FALSE);
	if ( rec == NULL ) return FALSE;	/* a window that shows no figure: not bare */
	n = tad_lnk_count(rec);
	for ( k = 0; k < n && bare; k++ ) {
		if ( link_screen(wid, rec, k, &b, NULL)
		  && x >= b.left - 2 && x < b.right + 2 && y >= b.top - 2 && y < b.bottom + 2 ) bare = FALSE;
	}
	tad_free(rec);
	return bare;
}

/*
 * The handles a finger reaches farther (design 10.4.6): in a cabinet (a
 * window of 仮身一覧, a process), a link taken; the pointer on its right
 * edge sizes it, pressed just out of it draws a band and sizes nothing,
 * a finger pressed there sizes it. What it came to is read from the
 * record the window saves (Ctrl+S). The
 * window's foot corner: the pointer pressed just out of the window
 * sizes nothing, a finger pressed there sizes it.
 */
LOCAL void test_touch_reach( void )
{
	T_DPRECT	b;
	T_WMWIN		w0, w1;
	T_TAD		*rec;
	INT		i, lk = 0, px, py, sw = 0, sh = 0, wid, w_was, w_now;
	TS_UUID		cu;
	char		us[40];
	static char	xml[512];

	if ( !up ) KT_SKIP("no desktop");
	if ( outputs_more() ) KT_SKIP("more than one output: a touch is taken on the main screen, not the whole view");
	/* a cabinet of one link, in a window of 仮身一覧's (a process) */
	tm_sprintf((UB *)xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-0000-7000-8000-00000000e001\" vobjleft=\"20\" vobjtop=\"20\""
		   " vobjright=\"170\" vobjbottom=\"45\" height=\"25\" chsz=\"14\"/></figure></tad>\n", SYSDEF_CABINET);
	KT_ASSERT_ER(make_obj("KT指の箱", "virtual-object-list",
			      ",\"window\":{\"pos\":{\"x\":20,\"y\":80},\"width\":320,\"height\":240}", xml, &cu), E_OK);
	ts_uuid_to_str(&cu, us, sizeof(us));
	KT_ASSERT_ER(ask_open(us), E_OK);
	wid = win_titled("KT指の箱", 50);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	tk_dly_tsk(800);
	rec = shown_rec(wid, FALSE);
	if ( rec == NULL || !link_screen(wid, rec, lk, &b, NULL) ) {
		if ( rec != NULL ) tad_free(rec);
		KT_SKIP("the cabinet not shown");
	}
	tad_free(rec);
	if ( !bare_at(b.right + 6, b.top + 5) ) KT_SKIP("no link with room beside it");
	if ( !kt_touch_plug() ) KT_SKIP("no touch screen plugged in");

	/* taken by the pointer */
	tm_printf((UB *)"  link at %d,%d..%d,%d\n", b.left, b.top, b.right, b.bottom);
	w_was = b.right - b.left;
	click(( b.left + b.right ) / 2, ( b.top + b.bottom ) / 2, 0);
	px = b.right + 6;
	py = b.top + 5;
	/* the pointer on its right edge: it is sized, as it always was */
	drag(b.right - 2, py, b.right + 18, py);
	tk_dly_tsk(300);
	w_now = saved_w(wid, lk);
	tm_printf((UB *)"  by the pointer on its edge: %d wide, was %d\n", w_now, w_was);
	KT_ASSERT_EQ(w_now, w_was + 20);
	w_was = w_now;
	rec = shown_rec(wid, FALSE);
	KT_ASSERT(link_screen(wid, rec, lk, &b, NULL));
	if ( rec != NULL ) tad_free(rec);
	px = b.right + 6;
	/* the pointer 6 pixels out of its right edge: a band, the link as it was */
	drag(px, py, px + 40, py);
	tk_dly_tsk(300);
	KT_ASSERT_EQ(saved_w(wid, lk), w_was);
	/* taken again, and a finger there: it is sized */
	click(( b.left + b.right ) / 2, ( b.top + b.bottom ) / 2, 0);
	finger_drag(px, py, px + 40, py);
	tk_dly_tsk(300);
	w_now = saved_w(wid, lk);
	tm_printf((UB *)"  by a finger 6 pixels out: %d wide, was %d\n", w_now, w_was);
	KT_ASSERT(w_now >= w_was + 30);

	/* the window's corner, 6 pixels out of it, over a bare place: the window put where there is one */
	wm_screen(&sw, &sh);
	KT_ASSERT_ER(wm_ref(wid, &w0), E_OK);
	for ( i = 0; i < 6; i++ ) {
		T_DPRECT	o = w0.outer;
		INT		cx = sw - 80 - ( i % 3 ) * ( sw / 4 ), cy = sh - 120 - ( i / 3 ) * ( sh / 4 );

		o.right = cx;
		o.bottom = cy;
		o.left = cx - ( w0.outer.right - w0.outer.left );
		o.top = cy - ( w0.outer.bottom - w0.outer.top );
		if ( o.left < 0 || o.top < 0 ) continue;
		(void)wm_move(wid, &o);
		wm_update();
		tk_dly_tsk(200);
		KT_ASSERT_ER(wm_ref(wid, &w0), E_OK);
		px = w0.outer.right + 6;
		py = w0.outer.bottom + 6;
		if ( bare_at(px, py) && bare_at(px + 30, py + 20) ) break;
	}
	if ( i == 6 || ( w0.attr & WM_ATTR_RESIZE ) == 0 ) {
		tm_printf((UB *)"  the window's corner: nothing bare out of it, not tried\n");
		kt_touch_unplug();
		return;
	}
	tm_printf((UB *)"  the window at %d,%d..%d,%d\n", w0.outer.left, w0.outer.top, w0.outer.right, w0.outer.bottom);
	drag(px, py, px + 30, py + 20);
	KT_ASSERT_ER(wm_ref(wid, &w1), E_OK);
	KT_ASSERT_EQ(w1.outer.right, w0.outer.right);
	KT_ASSERT_EQ(w1.outer.bottom, w0.outer.bottom);
	finger_drag(px, py, px + 30, py + 20);
	KT_ASSERT_ER(wm_ref(wid, &w1), E_OK);
	tm_printf((UB *)"  the window by a finger out of its corner: %d by %d, was %d by %d\n",
		  w1.outer.right - w1.outer.left, w1.outer.bottom - w1.outer.top,
		  w0.outer.right - w0.outer.left, w0.outer.bottom - w0.outer.top);
	KT_ASSERT_EQ(w1.outer.right - w1.outer.left, w0.outer.right - w0.outer.left + 30);
	KT_ASSERT_EQ(w1.outer.bottom - w1.outer.top, w0.outer.bottom - w0.outer.top + 20);
	kt_touch_unplug();
}
#endif

/*
 * The changes of windows whose disk went, kept until the disk is back:
 * more of them than room is made for first (16), every one kept
 */
IMPORT INT dt_disk_wait_test( INT n );

LOCAL void test_disk_wait_many( void )
{
	KT_ASSERT_EQ(dt_disk_wait_test(40), 40);
	KT_ASSERT_EQ(dt_disk_wait_test(3), 3);		/* the room grown before is used again */
}

/*
 * More links of programs' windows than the 64 kept once (the oldest was
 * written over, its window's changes no longer going back to the
 * program), and more of the desktop's own windows than its 32: all kept
 */
IMPORT INT dt_tables_test( INT n );

LOCAL void test_tables_many( void )
{
	KT_ASSERT_EQ(dt_tables_test(100), 100);
	KT_ASSERT_EQ(dt_tables_test(5), 5);		/* the room grown before is used again */
}

/*
 * More notices than the eight that fitted (the oldest was put away),
 * and more lines than the three shown: every one kept
 */
IMPORT INT dt_notes_test( INT n, INT nlines, INT *p_lines );

LOCAL void test_notes_many( void )
{
	INT	lines = 0;

	KT_ASSERT_EQ(dt_notes_test(12, 2, &lines), 12);
	KT_ASSERT_EQ(lines, 2);
	KT_ASSERT_EQ(dt_notes_test(2, 30, &lines), 2);
	KT_ASSERT_EQ(lines, 30);
}

EXPORT void ktest_dtwin( void )
{
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_setup);
	KT_RUN(test_old_forms);
	KT_RUN(test_diskfix);
	KT_RUN(test_slide);
	KT_RUN(test_player);
	KT_RUN(test_disk_wait_many);
	KT_RUN(test_tables_many);
	KT_RUN(test_notes_many);
#if defined(_QEMU_VIRT_) || defined(X64)
	KT_RUN(test_touch_reach);
#endif
	if ( up ) {
		dt_quit();
		up = FALSE;
	}
	wm_update();
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}
