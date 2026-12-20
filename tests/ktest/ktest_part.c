/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_part.c
 *	Parts, panels and menus (design 16.2.2, stage 10b)
 *
 *	What the tests are for is the behaviour, not the look: a definition
 *	is copied and not held, a choice turns its group off, an answer is
 *	given on the release and not the press, and a menu answers with the
 *	command of the item that was chosen.
 *
 *	Labels are not drawn until there is a font, so nothing here reads a
 *	pixel where a word will be.
 *
 *	The test task has a small stack, so a definition comes from the heap.
 */

#include "ktest.h"
#include <ts/part.h>
#include <ts/dbox.h>
#include <ts/wm.h>
#include <ts/disp.h>
#include <ts/hid.h>
#include <ts/fn.h>
#include <ts/sysdef.h>
#include <ts/uuid.h>

/* outer_kernel/wm/wmobj.h: a panel's parts, copied out */
IMPORT INT  knl_pn_count( INT pid, BOOL *p_menu );
IMPORT ER   knl_pn_part( INT pid, INT i, T_WMPART *out );

LOCAL INT	wid = 0;
LOCAL BOOL	ready = FALSE;

/* the parts a test definition has room for: more than any test here puts in one */
#define KT_PN_ROOM	16

LOCAL void ev_at( T_WMEV *ev, UINT type, INT x, INT y )
{
	ev->type = type;
	ev->code = 0;
	ev->mods = 0;
	ev->x    = x;
	ev->y    = y;
	ev->when = 0;
	ev->wid  = wid;
}

/*
 * An event on a row of a menu. Each list of a menu stands in a popup
 * window of its own, and the rows are measured from that window's work
 * area: the event is that window's, in the middle of the row.
 */
LOCAL void ev_row( T_WMEV *ev, UINT type, INT pid, INT row )
{
	T_DPRECT	mr;

	mr.left = 0;  mr.top = 0;  mr.right = 0;
	(void)wm_panel_rect(pid, &mr);
	ev_at(ev, type, ( mr.left + mr.right ) / 2, mr.top + row * wm_menu_row_h()
					+ wm_menu_row_h() / 2);
	ev->wid = wm_panel_wid(pid);
}

LOCAL void part_set( T_WMPART *pt, UINT kind, INT num,
		     INT l, INT t, INT r, INT b )
{
	INT	i;

	{ UB *z = (UB *)pt; SZ k; for ( k = 0; k < (SZ)sizeof(*pt); k++ ) z[k] = 0; }	/* what is not set here is nought */
	pt->type   = kind;
	pt->num    = num;
	pt->r.left = l;  pt->r.top = t;  pt->r.right = r;  pt->r.bottom = b;
	pt->answer = WM_ANS_NONE;
	pt->group  = 0;
	pt->value  = 0;
	pt->colour = 0;
	for ( i = 0; i < WM_LABEL_MAX; i++ ) pt->label[i] = 0;
	for ( i = 0; i < WM_LABEL_MAX; i++ ) pt->text[i] = 0;
	pt->names = NULL;
	pt->count = 0;
	pt->top   = 1;
	pt->rows  = 0;
	pt->caret = 0;
	pt->sb_n = 0;
	pt->sb_at = 0;
	pt->lo = 0;
	pt->hi = 0;
}

/* a window to put panels in */
LOCAL void test_start( void )
{
	T_DPRECT	o;
	T_DISPSPEC	spec;

	if ( ts_disp_ref(&spec) < E_OK ) {
		KT_SKIP("the machine has no screen");
	}
	o.left = 60;  o.top = 60;  o.right = 560;  o.bottom = 440;
	wid = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE, "panels");
	if ( wid < 0 ) {
		KT_SKIP("windows did not start");
	}
	ready = TRUE;
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
}

/* a definition is copied when the panel opens, not held by pointer */
LOCAL void test_copied( void )
{
	T_WMPANEL	*d;
	INT		pid, v = -1;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;

	d->num = 3;
	d->owner = 0;
	d->r.left = 10;  d->r.top = 10;  d->r.right = 210;  d->r.bottom = 110;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_CHECK, 7, 10, 10, 30, 30);
	d->part[0].value = 1;

	pid = wm_panel_open(wid, d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) { wm_panel_free(d); return; }

	/* changing the caller's own definition afterwards changes nothing */
	d->part[0].value = 0;
	d->npart = 0;
	KT_ASSERT_ER(wm_panel_get(pid, 7, &v), E_OK);
	KT_ASSERT_EQ(v, 1);
	wm_panel_free(d);				/* and freeing it is safe */

	KT_ASSERT_ER(wm_panel_get(pid, 7, &v), E_OK);
	KT_ASSERT_EQ(v, 1);
	KT_ASSERT_ER(wm_panel_get(pid, 99, &v), E_NOEXS);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	KT_ASSERT_ER(wm_panel_close(pid), E_ID);
}

/* a choice turns its group off; a check stands alone */
LOCAL void test_choice( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	INT		pid, v;
	UINT		ans = WM_ANS_NONE;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;

	d->num = 1;  d->owner = 0;
	d->r.left = 20;  d->r.top = 20;  d->r.right = 260;  d->r.bottom = 160;
	d->npart = 4;
	part_set(&d->part[0], WM_PT_CHOICE, 1, 10, 10, 40, 40);
	part_set(&d->part[1], WM_PT_CHOICE, 2, 50, 10, 80, 40);
	part_set(&d->part[2], WM_PT_CHOICE, 3, 90, 10, 120, 40);
	part_set(&d->part[3], WM_PT_CHECK, 4, 10, 60, 40, 90);
	d->part[0].value = 1;

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	/* press and let go of the third choice: it comes on and the first goes off */
	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 100, 20 + 20);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 100, 20 + 20);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_NONE);
	KT_ASSERT_ER(wm_panel_get(pid, 3, &v), E_OK);
	KT_ASSERT_EQ(v, 1);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 0);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	/* the check has nothing to do with the choices */
	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 20, 20 + 70);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 20, 20 + 70);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 4, &v), E_OK);
	KT_ASSERT_EQ(v, 1);
	KT_ASSERT_ER(wm_panel_get(pid, 3, &v), E_OK);
	KT_ASSERT_EQ(v, 1);

	/* pressing it again turns it off */
	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 20, 20 + 70);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 20, 20 + 70);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 4, &v), E_OK);
	KT_ASSERT_EQ(v, 0);

	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/* the answer comes on the release, and moving away first takes it back */
LOCAL void test_answer( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	INT		pid;
	UINT		ans = WM_ANS_NONE;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;

	d->num = 2;  d->owner = 0;
	d->r.left = 30;  d->r.top = 30;  d->r.right = 230;  d->r.bottom = 130;
	d->npart = 3;
	part_set(&d->part[0], WM_PT_BUTTON, 1, 10, 50, 70, 80);
	d->part[0].answer = WM_ANS_OK;
	part_set(&d->part[1], WM_PT_BUTTON, 2, 90, 50, 150, 80);
	d->part[1].answer = WM_ANS_CANCEL;
	part_set(&d->part[2], WM_PT_LABEL, 3, 10, 10, 150, 30);

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;

	/* press on the first button, release away from it: no answer */
	ev_at(&ev, HID_EV_BTN_DOWN, 30 + 20, 30 + 60);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_NONE);
	ev_at(&ev, HID_EV_BTN_UP, 30 + 20, 30 + 120);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_NONE);

	/* press and release on it: it answers */
	ev_at(&ev, HID_EV_BTN_DOWN, 30 + 20, 30 + 60);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 30 + 20, 30 + 60);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_OK);

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);

	/* a button that acts answers once and leaves the panel going */
	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 2;  d->owner = 0;
	d->r.left = 30;  d->r.top = 30;  d->r.right = 230;  d->r.bottom = 130;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_BUTTON, 1, 10, 50, 70, 80);
	d->part[0].answer = WM_ANS_ACT + 3;
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	ev_at(&ev, HID_EV_BTN_DOWN, 30 + 20, 30 + 60);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 30 + 20, 30 + 60);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_ACT + 3);
	ev_at(&ev, HID_EV_MOVE, 30 + 25, 30 + 60);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_NONE);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);

	/* a label takes nothing, so pressing one answers nothing */
	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 2;  d->owner = 0;
	d->r.left = 30;  d->r.top = 30;  d->r.right = 230;  d->r.bottom = 130;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_LABEL, 1, 10, 10, 150, 30);
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	ev_at(&ev, HID_EV_BTN_DOWN, 30 + 20, 30 + 20);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 30 + 20, 30 + 20);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_NONE);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/* escape abandons a panel */
LOCAL void test_escape( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	INT		pid;
	UINT		ans = WM_ANS_NONE;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 5;  d->owner = 0;
	d->r.left = 40;  d->r.top = 40;  d->r.right = 200;  d->r.bottom = 120;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_BUTTON, 1, 10, 10, 70, 40);
	d->part[0].answer = WM_ANS_OK;
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;

	ev_at(&ev, HID_EV_KEY_DOWN, 0, 0);
	ev.code = 0x29;
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_CANCEL);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/* a menu is a panel of one column, and it answers with a command */
LOCAL void test_menu( void )
{
	T_WMMENU	*m;
	T_WMEV		ev;
	INT		pid, cmd = -1, i;

	if ( !ready ) KT_SKIP("no window");

	m = (T_WMMENU *)Kcalloc(1, WM_MENU_SIZE(8));
	KT_ASSERT(m != NULL);
	if ( m == NULL ) return;

	m->num = 1;  m->owner = 0;  m->nitem = 4;
	for ( i = 0; i < 4; i++ ) {
		INT k;

		m->item[i].cmd = ( i == 2 ) ? 0 : ( 10 + i );	/* [2] is a line */
		m->item[i].grey = ( i == 1 );
		m->item[i].tick = FALSE;
		for ( k = 0; k < WM_LABEL_MAX; k++ ) m->item[i].label[k] = 0;
	}
	pid = wm_menu_open(wid, m, 100, 100);
	Kfree(m);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	/* the first item: pressing and releasing on it gives its command */
	ev_row(&ev, HID_EV_BTN_DOWN, pid, 0);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 0);			/* not yet: the press is not the answer */
	ev_row(&ev, HID_EV_BTN_UP, pid, 0);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 10);

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);

	/* one that cannot be chosen answers nothing */
	m = (T_WMMENU *)Kcalloc(1, WM_MENU_SIZE(8));
	KT_ASSERT(m != NULL);
	if ( m == NULL ) return;
	m->num = 1;  m->owner = 0;  m->nitem = 2;
	for ( i = 0; i < 2; i++ ) {
		INT k;

		m->item[i].cmd = 20 + i;
		m->item[i].grey = ( i == 0 );
		m->item[i].tick = FALSE;
		for ( k = 0; k < WM_LABEL_MAX; k++ ) m->item[i].label[k] = 0;
	}
	pid = wm_menu_open(wid, m, 100, 200);
	Kfree(m);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	cmd = -1;
	ev_row(&ev, HID_EV_BTN_DOWN, pid, 0);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	ev_row(&ev, HID_EV_BTN_UP, pid, 0);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 0);

	/* the one below it can be chosen */
	ev_row(&ev, HID_EV_BTN_DOWN, pid, 1);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	ev_row(&ev, HID_EV_BTN_UP, pid, 1);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 21);

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/*
 * A row with a list under it. Clicked, it is not chosen: the menu stays
 * and its list opens at once and is held open while the pointer passes
 * over the other rows; an item chosen in that list is the answer. A
 * click on another row with a list puts the first list away.
 */
#define KT_SUB_LIST	0x3E00		/* the list's number in the data box */

/* The list open beside a row of menu pid: its panel, 0 none */
LOCAL INT menu_child( INT pid )
{
	INT	k, w, pw = wm_panel_wid(pid);

	for ( k = 1; k <= wm_panel_last(); k++ ) {
		w = wm_panel_wid(k);
		if ( k != pid && w > 0 && w != pw && wm_menu_has(pid, w) ) {
			return k;
		}
	}
	return 0;
}

LOCAL void test_menu_sub( void )
{
	T_WMMENU	*m, *s;
	T_WMEV		ev;
	INT		pid, child, cmd = -1, i;

	if ( !ready ) KT_SKIP("no window");

	s = (T_WMMENU *)Kcalloc(1, WM_MENU_SIZE(2));
	m = (T_WMMENU *)Kcalloc(1, WM_MENU_SIZE(3));
	KT_ASSERT(s != NULL && m != NULL);
	if ( s == NULL || m == NULL ) {
		if ( s != NULL ) Kfree(s);
		if ( m != NULL ) Kfree(m);
		return;
	}
	s->num = KT_SUB_LIST;  s->owner = 0;  s->nitem = 2;
	for ( i = 0; i < 2; i++ ) {
		s->item[i].cmd = 50 + i;
		s->item[i].label[0] = (UB)( 'a' + i );
	}
	KT_ASSERT_ER(db_put(DB_MENU, KT_SUB_LIST, 0, s, WM_MENU_SIZE(2)), E_OK);
	Kfree(s);
	/* [0] a plain item, [1] and [2] rows with the list under them */
	m->num = 1;  m->owner = 0;  m->nitem = 3;
	for ( i = 0; i < 3; i++ ) {
		m->item[i].cmd = 40 + i;
		m->item[i].label[0] = (UB)( 'A' + i );
		m->item[i].sub = ( i > 0 ) ? KT_SUB_LIST : 0;
	}
	pid = wm_menu_open(wid, m, 100, 100);
	Kfree(m);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) {
		(void)db_del(DB_MENU, KT_SUB_LIST, 0);
		return;
	}
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	/* a click on the row opens its list and chooses nothing */
	ev_row(&ev, HID_EV_BTN_DOWN, pid, 1);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	ev_row(&ev, HID_EV_BTN_UP, pid, 1);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 0);
	child = menu_child(pid);
	KT_ASSERT(child > 0);

	/* the pointer over the other rows leaves it open */
	ev_row(&ev, HID_EV_MOVE, pid, 0);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 0);
	KT_ASSERT_EQ(menu_child(pid), child);

	/* a click on the other row with a list: that one's list instead */
	ev_row(&ev, HID_EV_BTN_DOWN, pid, 2);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	ev_row(&ev, HID_EV_BTN_UP, pid, 2);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 0);
	child = menu_child(pid);
	KT_ASSERT(child > 0);

	/* an item of the list held open is the answer */
	if ( child > 0 ) {
		ev_row(&ev, HID_EV_MOVE, child, 1);
		KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
		KT_ASSERT_EQ(cmd, 0);
		ev_row(&ev, HID_EV_BTN_DOWN, child, 1);
		KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
		ev_row(&ev, HID_EV_BTN_UP, child, 1);
		KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
		KT_ASSERT_EQ(cmd, 51);
	}
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	(void)db_del(DB_MENU, KT_SUB_LIST, 0);
}

/*
 * A menu of more items than the 32 there once was room for: each is
 * there, the last one is chosen where it is (in a column of its own when
 * the menu is taller than the screen) and answers its command.
 */
#define KT_MENU_MANY	40

LOCAL void test_menu_many( void )
{
	T_WMMENU	*m;
	T_WMEV		ev;
	T_DPRECT	mr;
	INT		pid, cmd = -1, i, rh, rows, cols, last = KT_MENU_MANY - 1;

	if ( !ready ) KT_SKIP("no window");

	m = (T_WMMENU *)Kcalloc(1, WM_MENU_SIZE(KT_MENU_MANY));
	KT_ASSERT(m != NULL);
	if ( m == NULL ) return;
	m->num = 1;  m->owner = 0;  m->nitem = KT_MENU_MANY;
	for ( i = 0; i < KT_MENU_MANY; i++ ) {
		m->item[i].cmd = 100 + i;
		m->item[i].label[0] = (UB)( 'A' + i % 26 );
	}
	pid = wm_menu_open(wid, m, 100, 100);
	Kfree(m);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	/* where the last item is: its column and its row */
	mr.left = 0;  mr.top = 0;  mr.right = 0;  mr.bottom = 0;
	(void)wm_panel_rect(pid, &mr);
	rh = wm_menu_row_h();
	rows = ( rh > 0 ) ? ( mr.bottom - mr.top ) / rh : 0;
	if ( rows > KT_MENU_MANY ) rows = KT_MENU_MANY;
	KT_ASSERT(rows > 0);
	if ( rows <= 0 ) {
		(void)wm_panel_close(pid);
		return;
	}
	cols = ( KT_MENU_MANY + rows - 1 ) / rows;
	ev_at(&ev, HID_EV_BTN_DOWN, mr.left + ( mr.right - mr.left ) * ( 2 * ( last / rows ) + 1 ) / ( 2 * cols ),
	      mr.top + ( last % rows ) * rh + rh / 2);
	ev.wid = wm_panel_wid(pid);
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	ev.type = HID_EV_BTN_UP;
	KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
	KT_ASSERT_EQ(cmd, 100 + last);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/*
 * A panel has as many parts as its definition gives: a definition built
 * a part at a time, past any number a table might once have been fixed
 * at, opens with all of them; one whose table cannot be made, or that
 * lost a part as it was built, is not opened and says why.
 */
#define KT_MANY_PARTS	300
#define KT_MANY_COLS	24

LOCAL void test_many( void )
{
	T_WMPANEL	*d, *e;
	T_WMPART	*pt;
	INT		pid, i, x, y, v = -1;

	if ( !ready ) KT_SKIP("no window");
	d = wm_panel_new(0);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 41;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 0;  d->r.top = 0;  d->r.right = 470;  d->r.bottom = 260;
	for ( i = 0; i < KT_MANY_PARTS; i++ ) {
		pt = wm_panel_part_add(d);
		KT_ASSERT(pt != NULL);
		if ( pt == NULL ) break;
		x = 2 + ( i % KT_MANY_COLS ) * 19;
		y = 2 + ( i / KT_MANY_COLS ) * 19;
		part_set(pt, WM_PT_CHECK, i + 1, x, y, x + 18, y + 18);
		pt->value = ( i == KT_MANY_PARTS - 1 ) ? 1 : 0;
	}
	KT_ASSERT_EQ(d->npart, KT_MANY_PARTS);
	KT_ASSERT(!d->lost);

	pid = wm_panel_open(wid, d);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT_ER(wm_panel_get(pid, KT_MANY_PARTS, &v), E_OK);	/* the last is there */
		KT_ASSERT_EQ(v, 1);
		KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
		KT_ASSERT_EQ(wm_panel_self_check(), 0);
		KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	}

	/* the panel's own table cannot be made: not opened, E_NOMEM */
	knl_pn_test_nomem_parts(1);
	KT_ASSERT_EQ(wm_panel_open(wid, d), E_NOMEM);
	knl_pn_test_nomem_parts(0);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	wm_panel_free(d);

	/* a part that could not be added leaves the definition one that is not opened */
	e = wm_panel_new(0);
	KT_ASSERT(e != NULL);
	if ( e == NULL ) return;
	e->num = 42;
	e->r.left = 0;  e->r.top = 0;  e->r.right = 100;  e->r.bottom = 60;
	knl_pn_test_nomem_parts(1);
	KT_ASSERT(wm_panel_part_add(e) == NULL);
	knl_pn_test_nomem_parts(0);
	KT_ASSERT(e->lost);
	KT_ASSERT_EQ(wm_panel_open(wid, e), E_NOMEM);
	wm_panel_free(e);
}

/*
 * More panels at once than the 32 the table once had: each opens, none
 * is refused, and they close again; then what says nothing sensible is
 * still refused
 */
#define KT_PANELS_MANY	100

LOCAL void test_limit( void )
{
	T_WMPANEL	*d;
	INT		*pid;
	INT		i, n = 0;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	pid = (INT *)Kcalloc(KT_PANELS_MANY, sizeof(INT));
	KT_ASSERT(d != NULL && pid != NULL);
	if ( d == NULL || pid == NULL ) {
		wm_panel_free(d);
		if ( pid != NULL ) Kfree(pid);
		return;
	}
	d->num = 9;  d->owner = 0;
	d->r.left = 10;  d->r.top = 10;  d->r.right = 60;  d->r.bottom = 60;
	d->npart = 0;

	for ( i = 0; i < KT_PANELS_MANY; i++ ) {
		pid[i] = wm_panel_open(wid, d);
		KT_ASSERT(pid[i] > 0);
		if ( pid[i] > 0 ) n++;
	}
	KT_ASSERT_EQ(n, KT_PANELS_MANY);
	KT_ASSERT(wm_panel_last() >= KT_PANELS_MANY);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	/* a definition that says nothing sensible is refused */
	d->r.right = d->r.left;
	KT_ASSERT_EQ(wm_panel_open(wid, d), E_PAR);
	d->r.right = 60;
	d->npart = -1;
	KT_ASSERT_EQ(wm_panel_open(wid, d), E_PAR);
	d->npart = d->room + 1;				/* more parts than its table holds */
	KT_ASSERT_EQ(wm_panel_open(wid, d), E_PAR);
	d->npart = 0;
	wm_panel_free(d);

	for ( i = 0; i < KT_PANELS_MANY; i++ ) {
		if ( pid[i] > 0 ) KT_ASSERT_ER(wm_panel_close(pid[i]), E_OK);
	}
	Kfree(pid);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	if ( wid > 0 ) {
		wm_close(wid);
		wid = 0;
		ready = FALSE;
	}
}

/*
 * Tags that cannot be chosen: 70 names and the bits for names 5, 40 and
 * 66 in a state record of three words. Before, the bits were one word,
 * and the names from the 33rd on could not be made unchoosable.
 */
LOCAL void test_tags_off_many( void )
{
	T_WMPANEL	*d;
	UB		*names, *w;
	INT		pid, i, k, len = 0, v[4];
	BOOL		ok = TRUE;

	if ( !ready ) KT_SKIP("no window");
	d = wm_panel_new(KT_PN_ROOM);
	names = (UB *)Kmalloc(70 * 8);
	KT_ASSERT(d != NULL && names != NULL);
	if ( d == NULL || names == NULL ) {
		wm_panel_free(d);
		if ( names != NULL ) Kfree(names);
		return;
	}
	d->num = 53;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 0;  d->r.top = 0;  d->r.right = 400;  d->r.bottom = 120;
	d->npart = 1;
	part_set(&d->part[0], TG_PARTS, 1, 4, 4, 390, 100);
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) {
		Kfree(names);
		return;
	}
	w = names;
	for ( i = 1; i <= 70; i++ ) {
		INT	l = 0;

		if ( i >= 10 ) w[l++] = (UB)( '0' + i / 10 );
		w[l++] = (UB)( '0' + i % 10 );
		w[l++] = 0;
		w += l;
		len += l;
	}
	KT_ASSERT_ER(knl_pn_set_names(pid, 0, names, len), E_OK);
	v[0] = 1;
	v[1] = 1 << 4;				/* name 5 */
	v[2] = 1 << 7;				/* name 40: bit 39, bit 7 of the second word */
	v[3] = 1 << 1;				/* name 66: bit 65, bit 1 of the third word */
	KT_ASSERT(knl_pn_set_state(pid, 0, (UB *)v, sizeof(v)) >= E_OK);
	for ( k = 1; k <= 70; k++ ) {
		BOOL	want = (BOOL)( k == 5 || k == 40 || k == 66 );

		if ( knl_pn_name_off(pid, 0, k) != want ) ok = FALSE;
	}
	KT_ASSERT(ok);
	/* other names clear them (the same names written again change nothing) */
	KT_ASSERT_ER(knl_pn_set_names(pid, 0, names, len - 3), E_OK);
	KT_ASSERT(!knl_pn_name_off(pid, 0, 40));
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	Kfree(names);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
}

/*
 * Words longer than a part's field (127 bytes): a box typed into past
 * 127 bytes takes every letter, its letters set and read whole, a
 * label's words and a menu row's words and keys whole. Before, typing
 * stopped at 126 bytes and the words were cut at 127.
 */
#define KT_LONG_N	300

/* Whether n bytes are the same */
LOCAL BOOL kt_same( CONST void *a, CONST void *b, SZ n )
{
	CONST UB	*x = (CONST UB *)a, *y = (CONST UB *)b;
	SZ		k;

	for ( k = 0; k < n; k++ ) {
		if ( x[k] != y[k] ) return FALSE;
	}
	return TRUE;
}

LOCAL void kt_cpy( void *d, CONST void *s, SZ n )
{
	SZ	k;

	for ( k = 0; k < n; k++ ) ((UB *)d)[k] = ((CONST UB *)s)[k];
}

LOCAL INT kt_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL void long_words( UB *s, INT n, UB c )
{
	INT	i;

	/* three-byte letters (あ...), the bytes left over a mark, n bytes in all */
	for ( i = 0; i + 3 <= n; i += 3 ) {
		s[i] = 0xE3;  s[i + 1] = 0x81;  s[i + 2] = (UB)( 0x82 + ( ( i / 3 ) % 8 ) * 2 );
	}
	for ( ; i < n; i++ ) s[i] = c;
	s[n] = 0;
}

LOCAL void test_long_words( void )
{
	T_WMPANEL	*d;
	T_WMMENU	*m;
	UB		*s, *got = NULL, small[16];
	INT		pid, n, i, mp;
	CONST char	*key = "Ctrl+Shift+F12";
	SZ		size;

	if ( !ready ) KT_SKIP("no window");
	s = (UB *)Kmalloc(KT_LONG_N * 2 + 1);
	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(s != NULL && d != NULL);
	if ( s == NULL || d == NULL ) {
		if ( s != NULL ) Kfree(s);
		wm_panel_free(d);
		return;
	}
	d->num = 51;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 0;  d->r.top = 0;  d->r.right = 400;  d->r.bottom = 120;
	d->npart = 2;
	part_set(&d->part[0], WM_PT_BOX, 1, 10, 10, 380, 36);
	part_set(&d->part[1], WM_PT_LABEL, 2, 10, 50, 380, 76);
	long_words(s, KT_LONG_N, 'x');
	KT_ASSERT_ER(wm_part_set_label(&d->part[1], s, -1), E_OK);
	KT_ASSERT(d->part[1].lng != NULL);
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);				/* the panel has its own copy */
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) {
		Kfree(s);
		return;
	}

	/* typed in past the field, a letter at a time as a converter commits them */
	for ( i = 0; i < KT_LONG_N; i += 3 ) {
		KT_ASSERT(wm_panel_type(wm_panel_wid(pid), s + i, ( i + 3 <= KT_LONG_N ) ? 3 : KT_LONG_N - i));
	}
	n = wm_panel_text_all(pid, 1, &got);
	KT_ASSERT_EQ(n, KT_LONG_N);
	if ( got != NULL ) {
		KT_ASSERT(kt_same(got, s, KT_LONG_N));
		Kfree(got);
		got = NULL;
	}
	/* what a short room gets is whole letters only */
	KT_ASSERT_ER(wm_panel_text(pid, 1, small, sizeof(small)), E_OK);
	KT_ASSERT_EQ(kt_len((CONST char *)small), 15);
	/* set whole, and short again */
	long_words(s, KT_LONG_N * 2, 'y');
	KT_ASSERT_ER(wm_panel_set_text(pid, 1, s), E_OK);
	n = wm_panel_text_all(pid, 1, &got);
	KT_ASSERT_EQ(n, KT_LONG_N * 2);
	if ( got != NULL ) {
		KT_ASSERT(kt_same(got, s, KT_LONG_N * 2));
		Kfree(got);
		got = NULL;
	}
	KT_ASSERT_ER(wm_panel_set_text(pid, 1, (CONST UB *)"abc"), E_OK);
	n = wm_panel_text_all(pid, 1, &got);
	KT_ASSERT_EQ(n, 3);
	if ( got != NULL ) Kfree(got);
	got = NULL;
	/* the label as its record carries it: the whole */
	long_words(s, KT_LONG_N, 'x');
	n = knl_pn_label(pid, 1, &got);
	KT_ASSERT_EQ(n, KT_LONG_N);
	if ( got != NULL ) {
		KT_ASSERT(kt_same(got, s, KT_LONG_N));
		Kfree(got);
		got = NULL;
	}
	KT_ASSERT_EQ(knl_pn_state(pid, 1, small, sizeof(small)), KT_LONG_N);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);

	/* a menu row: its words after the items, and keys longer than their field */
	n = kt_len(key);
	size = WM_MENU_SIZE(2) + KT_LONG_N + 1 + (SZ)n + 1;
	m = (T_WMMENU *)Kcalloc(1, size);
	KT_ASSERT(m != NULL);
	if ( m != NULL ) {
		m->num = 52;
		m->nitem = 2;
		m->item[0].cmd = 1;
		kt_cpy(m->item[0].label, s, WM_LABEL_MAX - 3);	/* the head, as a field keeps it */
		m->item[0].llabel = (UINT)WM_MENU_SIZE(2);
		kt_cpy((UB *)m + WM_MENU_SIZE(2), s, KT_LONG_N + 1);
		m->item[0].lkey = (UINT)( WM_MENU_SIZE(2) + KT_LONG_N + 1 );
		kt_cpy((UB *)m + m->item[0].lkey, key, (SZ)n + 1);
		m->item[1].cmd = 2;
		kt_cpy(m->item[1].label, "short", 6);
		mp = wm_menu_open(wid, m, 50, 50);
		KT_ASSERT(mp > 0);
		if ( mp > 0 ) {
			i = knl_pn_label(mp, 0, &got);
			KT_ASSERT_EQ(i, KT_LONG_N);
			if ( got != NULL ) {
				KT_ASSERT(kt_same(got, s, KT_LONG_N));
				Kfree(got);
				got = NULL;
			}
			KT_ASSERT_ER(wm_panel_close(mp), E_OK);
		}
		Kfree(m);
	}
	Kfree(s);
}

/* More definitions in the data box than its 64, and one larger than its 128KB */
#define KT_DB_MANY	100
#define KT_DB_BIG	( 200 * 1024 )

LOCAL void test_dbox_many( void )
{
	UB	*big, *back;
	INT	i, n0 = db_count(), v;

	for ( i = 0; i < KT_DB_MANY; i++ ) {
		v = i * 7;
		KT_ASSERT_ER(db_put(DB_PICT, 0x7000 + i, 77, &v, sizeof(v)), E_OK);
	}
	KT_ASSERT_EQ(db_count(), n0 + KT_DB_MANY);
	for ( i = 0; i < KT_DB_MANY; i++ ) {
		v = -1;
		KT_ASSERT_EQ(db_get(DB_PICT, 0x7000 + i, 77, &v, sizeof(v)), (INT)sizeof(v));
		KT_ASSERT_EQ(v, i * 7);
	}
	KT_ASSERT_EQ(db_del_owner(77), KT_DB_MANY);
	KT_ASSERT_EQ(db_count(), n0);

	big = (UB *)Kmalloc(KT_DB_BIG);
	back = (UB *)Kmalloc(KT_DB_BIG);
	KT_ASSERT(big != NULL && back != NULL);
	if ( big != NULL && back != NULL ) {
		for ( i = 0; i < KT_DB_BIG; i++ ) big[i] = (UB)( i * 13 );
		KT_ASSERT_ER(db_put(DB_PICT, 0x7FFF, 78, big, KT_DB_BIG), E_OK);
		KT_ASSERT_EQ(db_size(DB_PICT, 0x7FFF, 78), KT_DB_BIG);
		KT_ASSERT_EQ(db_get(DB_PICT, 0x7FFF, 78, back, KT_DB_BIG), KT_DB_BIG);
		KT_ASSERT(kt_same(big, back, KT_DB_BIG));
		KT_ASSERT_ER(db_del(DB_PICT, 0x7FFF, 78), E_OK);
	}
	if ( big != NULL ) Kfree(big);
	if ( back != NULL ) Kfree(back);
}

/* A message longer than the 255 bytes the line kept is kept whole */
LOCAL void test_msg_long( void )
{
	UB	*s, *back;
	INT	n;

	s = (UB *)Kmalloc(601);
	back = (UB *)Kmalloc(1024);
	KT_ASSERT(s != NULL && back != NULL);
	if ( s != NULL && back != NULL ) {
		long_words(s, 600, 'z');
		KT_ASSERT_ER(wm_msg_put((CONST char *)s), E_OK);
		n = wm_msg_text((char *)back, 1024);
		KT_ASSERT_EQ(n, 600);
		KT_ASSERT(kt_same(back, s, 600));
		/* a short room: whole letters */
		n = wm_msg_text((char *)back, 10);
		KT_ASSERT_EQ(n, 9);
		KT_ASSERT_ER(wm_msg_put(NULL), E_OK);
		KT_ASSERT_EQ(wm_msg_text((char *)back, 1024), 0);
	}
	if ( s != NULL ) Kfree(s);
	if ( back != NULL ) Kfree(back);
}

/* a label is drawn when there is a font to draw it with */
LOCAL void test_label( void )
{
	T_WMPANEL	*d;
	T_DISPSPEC	spec;
	T_WMWIN		w;
	INT		pid, i, j, ink = 0;
	UB		*fb;

	if ( !ready ) KT_SKIP("no window");
	if ( fn_system() == 0 ) KT_SKIP("no system font");
	if ( ts_disp_ref(&spec) < E_OK ) KT_SKIP("the machine has no screen");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 8;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 20;  d->r.top = 200;  d->r.right = 260;  d->r.bottom = 250;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_LABEL, 1, 10, 10, 200, 34);
	d->part[0].label[0] = 'A';
	d->part[0].label[1] = 'V';
	d->part[0].label[2] = 0;

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_ER(wm_composite(), E_OK);

	/*
	 * Something was put down where the label sits. The place is
	 * measured from the work area's corner, which is where a panel's
	 * own coordinates start; taking it from the window's outer corner
	 * would measure from the frame and find the frame's own lines
	 * rather than the words.
	 */
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	fb = (UB *)ts_disp_buffer();
	for ( j = 200 + 10; j < 200 + 34; j++ ) {
		for ( i = 20 + 4; i < 20 + 200; i++ ) {
			INT	sx = w.work.left + i, sy = w.work.top + j;
			UW	px = *(UW *)(fb + (UBINT)sy * spec.pitch
					     + (UBINT)sx * 4) & 0x00FFFFFF;

			if ( px == wm_look(WM_LOOK_PART_TEXT) ) {
				ink++;
			}
		}
	}
	KT_ASSERT(ink > 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/* a key, as the keyboard sends it */
LOCAL void ev_key( T_WMEV *ev, UINT code, UINT mods )
{
	ev->type = HID_EV_KEY_DOWN;
	ev->code = code;
	ev->mods = mods;
	ev->x    = 0;
	ev->y    = 0;
	ev->when = 0;
	ev->wid  = wid;
}

/*
 * A list shows a few of its names at a time, says which was chosen, and
 * is wound by its own bar. Nothing scrolls by itself: what is shown is
 * what it was told to show.
 */
LOCAL void test_list( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	UINT		ans;
	INT		pid, i, at, value = 0;
	UB		name[8];

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 11;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 20;  d->r.top = 20;  d->r.right = 260;  d->r.bottom = 140;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_LIST, 1, 10, 10, 220, 110);

	/* ten names, the part's own, the first of them at its start */
	at = -1;
	for ( i = 0; i < 10; i++ ) {
		INT	k;

		name[0] = 'n';  name[1] = 'a';  name[2] = 'm';  name[3] = 'e';
		name[4] = (UB)('0' + i);  name[5] = 0;
		k = wm_part_name(&d->part[0], name);
		KT_ASSERT(k >= 0);
		if ( at < 0 ) at = k;
	}
	KT_ASSERT_EQ(at, 0);
	d->part[0].count = 10;
	d->part[0].top   = 1;

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	/* the wheel turned toward the person over the list rolls it three rows: the first row is the fourth name */
	ev_at(&ev, HID_EV_WHEEL, 20 + 10 + 40, 20 + 10 + 30);
	ev.dz = -1;
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 10 + 40, 20 + 10 + 2 + 9);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 10 + 40, 20 + 10 + 2 + 9);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &value), E_OK);
	KT_ASSERT_EQ(value, 4);
	/* and back, turned away; not past the first */
	ev_at(&ev, HID_EV_WHEEL, 20 + 10 + 40, 20 + 10 + 30);
	ev.dz = 2;
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 10 + 40, 20 + 10 + 2 + 9);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 10 + 40, 20 + 10 + 2 + 9);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &value), E_OK);
	KT_ASSERT_EQ(value, 1);

	/* pressing the second row chooses the second name */
	{
		INT	rowh = 0, y;

		/* the rows start two inside the box; one row is the letters
		   and two more, which is what the layer uses */
		y = 20 + 10 + 2;
		rowh = 18;
		ev_at(&ev, HID_EV_BTN_DOWN, 20 + 10 + 40, y + rowh + 2);
		KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
		ev_at(&ev, HID_EV_BTN_UP, 20 + 10 + 40, y + rowh + 2);
		KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	}
	KT_ASSERT_ER(wm_panel_get(pid, 1, &value), E_OK);
	KT_ASSERT(value >= 1 && value <= 10);

	/* pressing low on its bar winds it down */
	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 220 - 10, 20 + 100);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 220 - 10, 20 + 100);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/*
 * A list of many names, more than a panel ever had room for: five
 * thousand rows, over a hundred thousand bytes, set by the record a
 * program writes, read back whole, wound and chosen in, at the speed of
 * the rows shown. Each part keeps its own names, so that one that cannot
 * be set (no memory) leaves the part as it was and moves no other part's
 * names; and nothing is kept once the panel is closed.
 */
IMPORT SZ	knl_Iused( INT *p_areas );

#define BIG_ROWS	5000

/* The names of n rows, "行 NNNN" and a long address after a tab, one after another: how many bytes */
LOCAL INT big_names( UB *b, INT n, CONST char *tag )
{
	INT	i, k = 0, j;

	for ( i = 0; i < n; i++ ) {
		CONST char	*h = "https://example.test/path/to/a/page/";
		UB		num[5];

		num[0] = (UB)( '0' + ( i / 1000 ) % 10 );
		num[1] = (UB)( '0' + ( i / 100 ) % 10 );
		num[2] = (UB)( '0' + ( i / 10 ) % 10 );
		num[3] = (UB)( '0' + i % 10 );
		num[4] = 0;
		b[k++] = 0xE8;  b[k++] = 0xA1;  b[k++] = 0x8C;	/* 行 */
		b[k++] = ' ';
		for ( j = 0; tag[j] != 0; j++ ) b[k++] = (UB)tag[j];
		for ( j = 0; j < 4; j++ ) b[k++] = num[j];
		b[k++] = 0x09;
		for ( j = 0; h[j] != 0; j++ ) b[k++] = (UB)h[j];
		for ( j = 0; j < 4; j++ ) b[k++] = num[j];
		b[k++] = 0;
	}
	return k;
}

LOCAL void cpy( UB *to, CONST char *from, INT n )
{
	INT	k;

	for ( k = 0; k < n; k++ ) to[k] = (UB)from[k];
}

/* Whether part i of a panel holds just these len bytes of names */
LOCAL BOOL names_are( INT pid, INT i, CONST UB *want, INT len )
{
	UB	*b = NULL;
	INT	n = knl_pn_names(pid, i, &b), k;
	BOOL	same = ( n == len );

	for ( k = 0; same && k < len; k++ ) {
		if ( b[k] != want[k] ) same = FALSE;
	}
	if ( b != NULL ) Kfree(b);
	return same;
}

LOCAL void test_names_big( void )
{
	T_WMPANEL	*d = NULL;
	T_WMEV		ev;
	UINT		ans;
	SYSTIM		t0, t1;
	UB		*big, *other, small[32], pops[16], sels[16];
	INT		pid, len, len2, npop, nsel, value = 0, k, a0, a1, round;
	SZ		u0, u1;

	if ( !ready ) KT_SKIP("no window");
	big = (UB *)Kmalloc(BIG_ROWS * 64);
	other = (UB *)Kmalloc(BIG_ROWS * 64);
	KT_ASSERT(big != NULL && other != NULL);
	if ( big == NULL || other == NULL ) goto out;
	len = big_names(big, BIG_ROWS, "");
	len2 = big_names(other, BIG_ROWS, "x");
	KT_ASSERT(len > 100 * 1024);
	tm_printf((UB *)"  %d rows, %d bytes of names\n", BIG_ROWS, len);

	u0 = knl_Iused(&a0);
	for ( round = 0; round < 3; round++ ) {
		d = wm_panel_new(KT_PN_ROOM);
		KT_ASSERT(d != NULL);
		if ( d == NULL ) break;
		d->num = 40;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
		d->r.left = 20;  d->r.top = 20;  d->r.right = 440;  d->r.bottom = 470;
		part_set(&d->part[0], WM_PT_LIST, 1, 10, 10, 400, 380);
		d->part[0].top = 1;
		part_set(&d->part[1], WM_PT_POPUP, 2, 10, 390, 200, 416);
		(void)wm_part_name(&d->part[1], (CONST UB *)"p1");
		(void)wm_part_name(&d->part[1], (CONST UB *)"p2");
		KT_ASSERT_EQ(wm_part_name(&d->part[1], (CONST UB *)"p3"), 6);
		d->part[1].count = 3;
		d->part[1].value = 1;
		part_set(&d->part[2], WS_PARTS, 3, 210, 390, 400, 416);
		(void)wm_part_name(&d->part[2], (CONST UB *)"w1");
		(void)wm_part_name(&d->part[2], (CONST UB *)"w2");
		d->part[2].count = 2;
		d->part[2].value = 1;
		d->npart = 3;
		npop = 9;  cpy(pops, "p1\0p2\0p3\0", 9);
		nsel = 6;  cpy(sels, "w1\0w2\0", 6);

		/* a definition whose names cannot be copied is not opened, and keeps nothing */
		if ( round == 0 ) {
			knl_pn_test_nomem(2);
			KT_ASSERT_EQ(wm_panel_open(wid, d), E_NOMEM);
			knl_pn_test_nomem(0);
		}
		pid = wm_panel_open(wid, d);
		wm_panel_free(d);		/* the panel has names of its own */
		KT_ASSERT(pid > 0);
		if ( pid <= 0 ) break;
		KT_ASSERT(names_are(pid, 1, pops, npop));
		KT_ASSERT(names_are(pid, 2, sels, nsel));

		/* the names set whole, as a program's record 4 sets them, and read back whole */
		(void)tk_get_otm(&t0);
		KT_ASSERT_ER(knl_pn_set_names(pid, 0, big, len), E_OK);
		(void)tk_get_otm(&t1);
		if ( round == 0 ) tm_printf((UB *)"  set: %d ms\n", (INT)( t1.lo - t0.lo ));
		KT_ASSERT(names_are(pid, 0, big, len));
		KT_ASSERT(names_are(pid, 1, pops, npop));
		KT_ASSERT(names_are(pid, 2, sels, nsel));

		/* drawn: the rows shown, the first drawing measuring the columns once */
		(void)tk_get_otm(&t0);
		KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
		(void)tk_get_otm(&t1);
		if ( round == 0 ) tm_printf((UB *)"  first drawing: %d ms\n", (INT)( t1.lo - t0.lo ));
		(void)tk_get_otm(&t0);
		for ( k = 0; k < 10; k++ ) {
			KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
		}
		(void)tk_get_otm(&t1);
		if ( round == 0 ) tm_printf((UB *)"  ten drawings: %d ms\n", (INT)( t1.lo - t0.lo ));
		KT_ASSERT((INT)( t1.lo - t0.lo ) < 2000);

		/* wound by the wheel, ten turns of three rows, each drawn: the first row is then the 31st */
		(void)tk_get_otm(&t0);
		for ( k = 0; k < 10; k++ ) {
			ev_at(&ev, HID_EV_WHEEL, 20 + 10 + 40, 20 + 10 + 30);
			ev.dz = -1;
			KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
		}
		(void)tk_get_otm(&t1);
		if ( round == 0 ) tm_printf((UB *)"  ten turns of the wheel: %d ms\n", (INT)( t1.lo - t0.lo ));
		KT_ASSERT((INT)( t1.lo - t0.lo ) < 2000);
		ev_at(&ev, HID_EV_BTN_DOWN, 20 + 10 + 40, 20 + 10 + 2 + 9);
		KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
		ev_at(&ev, HID_EV_BTN_UP, 20 + 10 + 40, 20 + 10 + 2 + 9);
		KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
		KT_ASSERT_ER(wm_panel_get(pid, 1, &value), E_OK);
		KT_ASSERT_EQ(value, 31);

		/* the last row chosen and shown */
		KT_ASSERT_ER(wm_panel_set(pid, 1, BIG_ROWS), E_OK);
		KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
		KT_ASSERT_ER(wm_panel_get(pid, 1, &value), E_OK);
		KT_ASSERT_EQ(value, BIG_ROWS);
		KT_ASSERT_EQ(wm_panel_self_check(), 0);

		/*
		 * names that cannot be set, as when the memory has run out: the
		 * part keeps the ones it had, and the parts after it and before
		 * it keep theirs where they were
		 */
		knl_pn_test_nomem(1);
		KT_ASSERT_EQ(knl_pn_set_names(pid, 0, other, len2), E_NOMEM);
		knl_pn_test_nomem(1);
		KT_ASSERT_EQ(knl_pn_set_names(pid, 1, (CONST UB *)"q1\0q2\0", 6), E_NOMEM);
		knl_pn_test_nomem(0);
		KT_ASSERT(names_are(pid, 0, big, len));
		KT_ASSERT(names_are(pid, 1, pops, npop));
		KT_ASSERT(names_are(pid, 2, sels, nsel));

		/* a part's names set anew move no other part's */
		cpy(small, "s1\0s2\0s3\0s4\0", 12);
		KT_ASSERT_ER(knl_pn_set_names(pid, 1, small, 12), E_OK);
		KT_ASSERT_ER(knl_pn_set_names(pid, 0, other, len2), E_OK);
		KT_ASSERT(names_are(pid, 0, other, len2));
		KT_ASSERT(names_are(pid, 1, small, 12));
		KT_ASSERT(names_are(pid, 2, sels, nsel));
		KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
		/* and none at all */
		KT_ASSERT_ER(knl_pn_set_names(pid, 0, NULL, 0), E_OK);
		KT_ASSERT(names_are(pid, 0, NULL, 0));
		KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
		KT_ASSERT_ER(knl_pn_set_names(pid, 0, big, len), E_OK);

		KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	}
	/* three panels opened and closed with them: what the names took is all given back */
	u1 = knl_Iused(&a1);
	tm_printf((UB *)"  heap in use before %d, after %d bytes\n", (INT)u0, (INT)u1);
	KT_ASSERT(u1 < u0 + 64 * 1024);
out:
	if ( big != NULL ) Kfree(big);
	if ( other != NULL ) Kfree(other);
}

/* a box takes letters, keeps them in order, and gives them back */
LOCAL void test_box( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	UINT		ans;
	INT		pid;
	UB		buf[WM_LABEL_MAX];

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 12;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 20;  d->r.top = 160;  d->r.right = 280;  d->r.bottom = 210;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_BOX, 1, 10, 10, 200, 36);

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;

	/* the first box has the letters from the moment the panel opens */
	ev_key(&ev, 0x04, 0);				/* 'a' */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 'a');
	KT_ASSERT_EQ((INT)buf[1], 0);
	KT_ASSERT_ER(wm_panel_set_text(pid, 1, (CONST UB *)""), E_OK);

	ev_at(&ev, HID_EV_BTN_DOWN, 20 + 20, 160 + 20);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 20 + 20, 160 + 20);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);

	ev_key(&ev, 0x04, 0);				/* a */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_key(&ev, 0x05, HID_MOD_LSHIFT);		/* B */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_key(&ev, 0x06, 0);				/* c */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 'a');
	KT_ASSERT_EQ((INT)buf[1], 'B');
	KT_ASSERT_EQ((INT)buf[2], 'c');
	KT_ASSERT_EQ((INT)buf[3], 0);

	/* what was typed before the caret goes away */
	ev_key(&ev, 0x2A, 0);				/* backspace */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[2], 0);

	/* the caret moves, and a letter goes in where it is */
	ev_key(&ev, 0x50, 0);				/* left */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_key(&ev, 0x07, 0);				/* d */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 'a');
	KT_ASSERT_EQ((INT)buf[1], 'd');
	KT_ASSERT_EQ((INT)buf[2], 'B');
	KT_ASSERT_EQ((INT)buf[3], 0);

	/*
	 * A letter of a Japanese name is three bytes, and the caret steps
	 * over it and takes it away whole: half a letter is no letter.
	 */
	KT_ASSERT_ER(wm_panel_set_text(pid, 1,
		(CONST UB *)"\xE3\x81\x82\xE3\x81\x84"), E_OK);	/* あい */
	ev_key(&ev, 0x2A, 0);				/* backspace */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 0xE3);
	KT_ASSERT_EQ((INT)buf[2], 0x82);
	KT_ASSERT_EQ((INT)buf[3], 0);
	ev_key(&ev, 0x50, 0);				/* left, over あ */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_key(&ev, 0x04, 0);				/* a, before it */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 'a');
	KT_ASSERT_EQ((INT)buf[1], 0xE3);
	KT_ASSERT_EQ((INT)buf[4], 0);
	ev_key(&ev, 0x4C, 0);				/* delete: あ, whole */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 'a');
	KT_ASSERT_EQ((INT)buf[1], 0);

	/* and setting it outright replaces the lot */
	KT_ASSERT_ER(wm_panel_set_text(pid, 1, (CONST UB *)"hi"), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, buf, sizeof(buf)), E_OK);
	KT_ASSERT_EQ((INT)buf[0], 'h');
	KT_ASSERT_EQ((INT)buf[1], 'i');
	KT_ASSERT_EQ((INT)buf[2], 0);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/* One pixel of the screen as it is shown, without its alpha */
LOCAL UW screen_px( CONST UB *fb, CONST T_DISPSPEC *sp, INT x, INT y )
{
	return *(CONST UW *)( fb + (UBINT)y * sp->pitch + (UBINT)x * 4 ) & 0x00FFFFFF;
}

/* a menu's row follows the pointer, and a row with nothing in it is a line */
LOCAL void test_menu_look( void )
{
	T_WMMENU	*m;
	T_WMEV		ev;
	T_WMWIN		w;
	T_DISPSPEC	spec;
	UB		*fb;
	UW		*before;
	INT		pid, cmd = 0, i, lit = 0, black = 0;

	if ( !ready ) KT_SKIP("no window");
	if ( ts_disp_ref(&spec) < E_OK ) KT_SKIP("the machine has no screen");

	m = (T_WMMENU *)Kcalloc(1, WM_MENU_SIZE(8));
	KT_ASSERT(m != NULL);
	if ( m == NULL ) return;
	m->num = 3;  m->owner = 0;  m->nitem = 3;
	for ( i = 0; i < 3; i++ ) {
		INT	k;

		m->item[i].cmd  = ( i == 1 ) ? 0 : ( 21 + i / 2 );
		m->item[i].grey = FALSE;
		m->item[i].tick = FALSE;
		for ( k = 0; k < WM_LABEL_MAX; k++ ) m->item[i].label[k] = 0;
	}
	m->item[0].label[0] = 'h';  m->item[0].label[1] = 'i';
	m->item[2].label[0] = 't';  m->item[2].label[1] = 'o';

	pid = wm_menu_open(wid, m, 300, 30);
	Kfree(m);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	{
		T_DPRECT	mr;
		INT		my;

		KT_ASSERT_ER(wm_panel_rect(pid, &mr), E_OK);
		my = mr.top + wm_menu_row_h() / 2;	/* the middle of the first row */

		/*
		 * The pointer over the first row lights it: the row is
		 * turned over, so every pixel across its middle becomes the
		 * other colour of what it was -- the white ground black and
		 * the letters' pixels light. The row is looked at before and
		 * after, not for black alone: the list is as narrow as its
		 * names, and with the system's font set up the letters of a
		 * name of two can be most of a narrow row's middle.
		 */
		KT_ASSERT_ER(wm_composite(), E_OK);
		KT_ASSERT_ER(wm_ref(wm_panel_wid(pid), &w), E_OK);
		fb = (UB *)ts_disp_buffer();
		before = (UW *)Kmalloc(sizeof(UW) * (SZ)( mr.right - mr.left ));
		KT_ASSERT(before != NULL);
		if ( before == NULL ) {
			(void)wm_panel_close(pid);
			return;
		}
		for ( i = mr.left + 2; i < mr.right - 2; i++ ) {
			before[i - mr.left] = screen_px(fb, &spec, w.work.left + i, w.work.top + my);
		}
		ev_row(&ev, HID_EV_MOVE, pid, 0);
		KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
		KT_ASSERT_ER(wm_composite(), E_OK);
		for ( i = mr.left + 2; i < mr.right - 2; i++ ) {
			UW	px = screen_px(fb, &spec, w.work.left + i, w.work.top + my);

			if ( px == ( before[i - mr.left] ^ 0x00FFFFFF ) ) {
				lit++;
			}
			if ( px == 0 ) {
				black++;
			}
		}
		Kfree(before);
		tm_printf((UB *)"  the first row, %d wide: %d of %d pixels across its middle turned over, %d black\n",
			  mr.right - mr.left, lit, mr.right - mr.left - 4, black);
		KT_ASSERT(lit > ( mr.right - mr.left ) / 2);
		KT_ASSERT(black > 0);

		/* and pressing it answers with that item's command */
		ev_row(&ev, HID_EV_BTN_DOWN, pid, 0);
		KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
		ev_row(&ev, HID_EV_BTN_UP, pid, 0);
		KT_ASSERT_ER(wm_menu_event(pid, &ev, &cmd), E_OK);
		KT_ASSERT_EQ(cmd, 21);
	}

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/*
 * The data box: definitions kept by kind, number and owner. Nothing is
 * handed out by pointer, and what a program owned goes when it does.
 */
LOCAL void test_dbox( void )
{
	T_WMPANEL	*d, *back;
	UB		*flat;
	INT		n, pid;
	SZ		fs = WM_PANEL_BYTES(1);

	KT_ASSERT(knl_db_init() != 0);

	d = wm_panel_new(KT_PN_ROOM);
	flat = (UB *)Kcalloc(1, fs);
	back = (T_WMPANEL *)Kcalloc(1, fs);
	KT_ASSERT(d != NULL && flat != NULL && back != NULL);
	if ( d == NULL || flat == NULL || back == NULL ) {
		wm_panel_free(d);
		if ( flat != NULL ) Kfree(flat);
		if ( back != NULL ) Kfree(back);
		return;
	}

	d->num = 30;  d->owner = 7;  d->kind = WM_PNL_PLAIN;
	d->r.left = 10;  d->r.top = 10;  d->r.right = 210;  d->r.bottom = 90;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_BUTTON, 1, 10, 10, 90, 40);
	d->part[0].answer = WM_ANS_OK;

	/* the box keeps the definition as bytes: the definition, its parts after it */
	cpy(flat, (CONST char *)d, (INT)sizeof(T_WMPANEL));
	cpy(flat + sizeof(T_WMPANEL), (CONST char *)&d->part[0], (INT)sizeof(T_WMPART));
	KT_ASSERT_ER(db_put(DB_PANEL, 30, 7, flat, fs), E_OK);
	KT_ASSERT_EQ(db_size(DB_PANEL, 30, 7), (INT)fs);

	/* what comes back is a copy, not the caller's own */
	((T_WMPANEL *)flat)->npart = 99;
	n = db_get(DB_PANEL, 30, 7, back, fs);
	KT_ASSERT_EQ(n, (INT)fs);
	KT_ASSERT_EQ(back->npart, 1);

	/* a number is not a name: another owner's 30 is another panel */
	KT_ASSERT_EQ(db_get(DB_PANEL, 30, 8, back, fs), E_NOEXS);

	/* the system's own is what a program falls back on */
	((T_WMPANEL *)flat)->npart = 1;
	KT_ASSERT_ER(db_put(DB_PANEL, 31, 0, flat, fs), E_OK);
	KT_ASSERT_EQ(db_get(DB_PANEL, 31, 8, back, fs), (INT)fs);

	/* too little room says so and writes nothing */
	KT_ASSERT_EQ(db_get(DB_PANEL, 30, 7, back, 8), E_LIMIT);

	/* and a panel opens straight out of the box */
	if ( ready ) {
		pid = wm_panel_open_box(wid, 30, 7);
		KT_ASSERT(pid > 0);
		if ( pid > 0 ) {
			KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
			KT_ASSERT_ER(wm_panel_close(pid), E_OK);
		}
		/* bytes that say more parts than they hold, or fewer than none, are not a definition */
		((T_WMPANEL *)flat)->npart = 2;
		KT_ASSERT_ER(db_put(DB_PANEL, 32, 7, flat, fs), E_OK);
		KT_ASSERT_EQ(wm_panel_open_box(wid, 32, 7), E_PAR);
		((T_WMPANEL *)flat)->npart = -1;
		KT_ASSERT_ER(db_put(DB_PANEL, 32, 7, flat, fs), E_OK);
		KT_ASSERT_EQ(wm_panel_open_box(wid, 32, 7), E_PAR);
	}

	/* what a program owned goes when it does */
	KT_ASSERT(db_del_owner(7) >= 1);
	KT_ASSERT_EQ(db_get(DB_PANEL, 30, 7, back, fs), E_NOEXS);
	KT_ASSERT_ER(db_del(DB_PANEL, 31, 0), E_OK);
	KT_ASSERT_ER(db_del(DB_PANEL, 31, 0), E_NOEXS);

	wm_panel_free(d);
	Kfree(flat);
	Kfree(back);
}

/* a volume: a knob on a track, set to a number between its two ends */
LOCAL void test_volume( void )
{
	T_WMPANEL	*d;
	INT		pid, value = 0;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 13;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 300;  d->r.top = 160;  d->r.right = 540;  d->r.bottom = 220;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_VOL, 1, 10, 10, 220, 42);
	d->part[0].type |= P_HALIGN;
	d->part[0].lo = 0;
	d->part[0].hi = 100;
	d->part[0].value = 50;

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &value), E_OK);
	KT_ASSERT_EQ(value, 50);
	KT_ASSERT_ER(wm_panel_set(pid, 1, 80), E_OK);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/*
 * A box of twelve fields along a line, more than the six once kept in
 * the part, with a label longer than the label's field: every field is
 * worked out from the label, its value written and read in the state
 * record whole, and set and read one at a time.
 */
LOCAL void test_fields_many( void )
{
	T_WMPANEL	*d;
	INT		pid, k, v = 0, st[12], back[12];
	UB		lab[200];
	INT		n = 0;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 15;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 40;  d->r.top = 240;  d->r.right = 760;  d->r.bottom = 340;
	d->npart = 1;
	part_set(&d->part[0], SB_PARTS, 1, 10, 10, 700, 42);
	/* "項目の欄##" twelve times: 168 bytes, more than the label's field */
	for ( k = 0; k < 12; k++ ) {
		CONST char *w = "項目の欄##";
		INT	j;

		for ( j = 0; w[j] != 0; j++ ) lab[n++] = (UB)w[j];
	}
	lab[n] = 0;
	KT_ASSERT(n >= WM_LABEL_MAX);
	KT_ASSERT_ER(wm_part_set_label(&d->part[0], lab, n), E_OK);
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	for ( k = 0; k < 12; k++ ) st[k] = 10 + k;
	KT_ASSERT(knl_pn_set_state(pid, 0, (UB *)st, sizeof(st)) >= E_OK);
	KT_ASSERT_EQ(knl_pn_state(pid, 0, (UB *)back, sizeof(back)), (INT)sizeof(back));	/* twelve fields, all of them */
	for ( k = 0; k < 12; k++ ) KT_ASSERT_EQ(back[k], 10 + k);
	KT_ASSERT_ER(wm_panel_set_field(pid, 1, 11, 77), E_OK);
	KT_ASSERT_ER(wm_panel_field(pid, 1, 11, &v), E_OK);
	KT_ASSERT_EQ(v, 77);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/*
 * A number box takes digits and steps; a box of fields along a line
 * reads its fields out of its own words, one field per run of hashes.
 */
LOCAL void test_boxes( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	UINT		ans;
	INT		pid, v = 0;

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 14;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 300;  d->r.top = 240;  d->r.right = 600;  d->r.bottom = 340;
	d->npart = 2;
	part_set(&d->part[0], WM_PT_NUMBOX, 1, 10, 10, 120, 40);
	part_set(&d->part[1], SB_PARTS, 2, 10, 50, 280, 82);
	{
		INT	k;
		CONST char *tmpl = "####/##/##";

		for ( k = 0; tmpl[k] != 0; k++ ) {
			d->part[1].label[k] = (UB)tmpl[k];
		}
		d->part[1].label[k] = 0;
		{
			T_WMSBF	*sb = wm_part_sb_room(&d->part[1], 3);

			KT_ASSERT(sb != NULL);
			if ( sb != NULL ) {
				sb[0].lo = 0;  sb[0].hi = 9999;
				sb[1].lo = 1;  sb[1].hi = 12;
				sb[2].lo = 1;  sb[2].hi = 31;
			}
		}
	}

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	/* the number box: press it, then type */
	ev_at(&ev, HID_EV_BTN_DOWN, 300 + 40, 240 + 25);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 300 + 40, 240 + 25);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_key(&ev, 0x21, 0);				/* 4 */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_key(&ev, 0x22, 0);				/* 5 */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 45);
	ev_key(&ev, 0x52, 0);				/* up */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 46);

	/* the fields: three of them, and each keeps to its range */
	KT_ASSERT_ER(wm_panel_set_field(pid, 2, 0, 2026), E_OK);
	KT_ASSERT_ER(wm_panel_set_field(pid, 2, 1, 99), E_OK);
	KT_ASSERT_ER(wm_panel_field(pid, 2, 0, &v), E_OK);
	KT_ASSERT_EQ(v, 2026);
	KT_ASSERT_ER(wm_panel_field(pid, 2, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 12);				/* cut to its range */
	KT_ASSERT_ER(wm_panel_field(pid, 2, 9, &v), E_PAR);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

/* A pop-up's part pressed, at a time given in ms: its list opens */
LOCAL INT popup_press( INT pid, UD ms, INT *p_lw )
{
	T_WMEV	ev;
	UINT	ans;

	ev_at(&ev, HID_EV_BTN_DOWN, 40 + 60, 260 + 30);
	ev.when = ms * 1000000ULL;
	(void)wm_panel_event(pid, &ev, &ans);
	return knl_pn_list(p_lw);
}

/* An input to the open list: on a row of it, at a time given in ms */
LOCAL BOOL popup_row( UINT type, INT lp, INT row, UD ms )
{
	T_WMEV	ev;

	ev_row(&ev, type, lp, row);
	ev.when = ms * 1000000ULL;
	return knl_pn_list_event(&ev);
}

LOCAL BOOL popup_key( UINT code )
{
	T_WMEV	ev;

	ev_key(&ev, code, 0);
	return knl_pn_list_event(&ev);
}

/*
 * A pop-up: pressed, its list opens in a window of its own with the row
 * of the name chosen over the part. A click leaves the list standing; a
 * row pressed and let go on is chosen; held and let go on another row
 * at once, that row is chosen. Up and Down move the lit row, Enter
 * chooses it, Escape puts the list away unchanged, and so does a press
 * off it. Closing the panel takes the list with it. A panel that warns
 * wears its frame.
 */
LOCAL void test_popup_warn( void )
{
	T_WMPANEL	*d;
	T_WMEV		ev;
	T_WMWIN		pw, lwin;
	T_DPRECT	mr;
	INT		pid, at0, i, v = 0, lp, lw = 0, mid;
	UB		name[8];

	if ( !ready ) KT_SKIP("no window");

	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 15;  d->owner = 0;  d->kind = WM_PNL_WARN;
	d->r.left = 40;  d->r.top = 260;  d->r.right = 280;  d->r.bottom = 340;
	d->npart = 1;
	part_set(&d->part[0], WM_PT_POPUP, 1, 10, 10, 200, 44);
	at0 = -1;
	for ( i = 0; i < 3; i++ ) {
		INT	k;

		name[0] = 'h';  name[1] = 'i';  name[2] = (UB)('1' + i);  name[3] = 0;
		k = wm_part_name(&d->part[0], name);
		KT_ASSERT(k >= 0);
		if ( at0 < 0 ) at0 = k;
	}
	KT_ASSERT_EQ(at0, 0);
	d->part[0].count = 3;
	d->part[0].value = 2;

	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	ev_at(&ev, HID_EV_MOVE, 5, 5);
	KT_ASSERT(!knl_pn_list_event(&ev));	/* none open: nothing taken */

	/* pressed: the list opens, the row of hi2 over the part */
	lp = popup_press(pid, 1000, &lw);
	KT_ASSERT(lp > 0);
	if ( lp <= 0 ) {
		(void)wm_panel_close(pid);
		return;
	}
	KT_ASSERT(lw > 0 && lw != wid);
	KT_ASSERT_ER(wm_ref(wid, &pw), E_OK);
	KT_ASSERT_ER(wm_ref(lw, &lwin), E_OK);
	KT_ASSERT_ER(wm_panel_rect(lp, &mr), E_OK);
	mid = pw.work.top + 260 + ( 10 + 44 ) / 2;
	tm_printf((UB *)"  list at %d..%d, row %d, the part's middle %d\n",
		  lwin.work.top + mr.top, lwin.work.top + mr.bottom, wm_menu_row_h(), mid);
	KT_ASSERT(mid >= lwin.work.top + 1 + wm_menu_row_h() && mid < lwin.work.top + 1 + 2 * wm_menu_row_h() + 2);
	KT_ASSERT(lwin.work.right - lwin.work.left >= 190 - 4);	/* as wide as the part */

	/* the click's release: the list stays */
	KT_ASSERT(popup_row(HID_EV_BTN_UP, lp, 1, 1050));
	KT_ASSERT_EQ(knl_pn_list(NULL), lp);
	/* the second button chooses nothing */
	ev_row(&ev, HID_EV_BTN_DOWN, lp, 2);
	ev.code = 1;
	KT_ASSERT(knl_pn_list_event(&ev));
	KT_ASSERT_EQ(knl_pn_list(NULL), lp);
	/* hi3 pressed and let go on: chosen, the list gone */
	KT_ASSERT(popup_row(HID_EV_MOVE, lp, 2, 3000));
	KT_ASSERT(popup_row(HID_EV_BTN_DOWN, lp, 2, 3000));
	KT_ASSERT(popup_row(HID_EV_BTN_UP, lp, 2, 3100));
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	KT_ASSERT(wm_ref(lw, &lwin) < E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 3);

	/* held and let go on hi1 at once: chosen */
	lp = popup_press(pid, 5000, &lw);
	KT_ASSERT(lp > 0);
	KT_ASSERT(popup_row(HID_EV_MOVE, lp, 0, 5040));
	KT_ASSERT(popup_row(HID_EV_BTN_UP, lp, 0, 5080));
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 1);

	/* Down and Enter: hi2 */
	lp = popup_press(pid, 7000, &lw);
	KT_ASSERT(lp > 0);
	KT_ASSERT(popup_key(0x51));
	KT_ASSERT(popup_key(0x28));
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 2);

	/* Up, then Escape: unchanged */
	lp = popup_press(pid, 9000, &lw);
	KT_ASSERT(lp > 0);
	KT_ASSERT(popup_key(0x52));
	KT_ASSERT(popup_key(0x29));
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 2);

	/* a press off the list puts it away unchanged, and goes no further */
	lp = popup_press(pid, 11000, &lw);
	KT_ASSERT(lp > 0);
	ev_at(&ev, HID_EV_BTN_DOWN, 5, 5);
	KT_ASSERT(knl_pn_list_event(&ev));
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	KT_ASSERT_ER(wm_panel_get(pid, 1, &v), E_OK);
	KT_ASSERT_EQ(v, 2);

	/* closing the panel takes the list with it */
	lp = popup_press(pid, 13000, &lw);
	KT_ASSERT(lp > 0);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	KT_ASSERT_EQ(knl_pn_list(NULL), 0);
	KT_ASSERT(wm_ref(lw, &lwin) < E_OK);
}

/*
 * A pop-up written in a data box's panel: システム環境設定's フォント設定
 * has two, 個別定義 and ファミリ, whose names the program sets.
 */
LOCAL void test_popup_box( void )
{
	T_WMPANEL	*d;
	TS_UUID		box;
	INT		i, n = 0;
	ER		er;

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BOX_SYSENV, &box), E_OK);
	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	er = knl_pn_load(&box, 14, d, NULL, 0);
	if ( er == E_NOEXS ) {
		wm_panel_free(d);
		KT_SKIP("no system data box");
	}
	KT_ASSERT_ER(er, E_OK);
	for ( i = 0; i < d->npart; i++ ) {
		if ( WM_PT_KIND(d->part[i].type) == WM_PT_POPUP ) {
			KT_ASSERT(d->part[i].num == 1 || d->part[i].num == 16);
			KT_ASSERT_EQ(d->part[i].count, 0);
			KT_ASSERT(d->part[i].r.bottom - d->part[i].r.top <= 30);
			n++;
		}
	}
	KT_ASSERT_EQ(n, 2);
	wm_panel_free(d);
}

/*
 * A panel that asks something, in a window of its own in the middle of
 * the screen: in front of the window it asks for, the keys given for
 * that window reaching its box, and a press anywhere but on it not an
 * answer.
 */
LOCAL void test_centre( void )
{
	T_WMPANEL	*def;
	T_WMWIN		w;
	T_WMEV		ev;
	INT		pid, pw;
	UINT		ans = WM_ANS_NONE;
	UB		txt[8];

	if ( !ready ) KT_SKIP("no window");
	def = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(def != NULL);
	if ( def == NULL ) return;
	def->num = 7;
	def->r.left = 10;  def->r.top = 10;
	def->r.right = 310;  def->r.bottom = 130;	/* only the size counts */
	def->npart = 2;
	part_set(&def->part[0], WM_PT_BOX, 1, 20, 20, 280, 46);
	part_set(&def->part[1], WM_PT_BUTTON, 2, 200, 80, 280, 106);
	def->part[1].answer = WM_ANS_OK;
	pid = wm_panel_open_centre(wid, def);
	wm_panel_free(def);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;

	pw = wm_panel_wid(pid);
	KT_ASSERT(pw > 0 && pw != wid);
	KT_ASSERT_ER(wm_ref(pw, &w), E_OK);
	{
		T_DISPSPEC	spec;

		if ( ts_disp_ref(&spec) >= E_OK ) {
			KT_ASSERT_EQ(w.outer.left, ( (INT)spec.width - 300 ) / 2);
			KT_ASSERT_EQ(w.outer.top, ( (INT)spec.height - 120 ) / 2);
		}
	}
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);

	/* a key given for the window it asks for goes into its box */
	ev_at(&ev, HID_EV_KEY_DOWN, 0, 0);
	ev.code = 0x04;			/* a */
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_ER(wm_panel_text(pid, 1, txt, sizeof(txt)), E_OK);
	KT_ASSERT_EQ((INT)txt[0], 'a');

	/* a press in the window it asks for is not a press on it */
	ev_at(&ev, HID_EV_BTN_DOWN, 240, 90);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 240, 90);
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_NONE);

	/* one on its own button is */
	ev_at(&ev, HID_EV_BTN_DOWN, 240, 90);
	ev.wid = pw;
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	ev_at(&ev, HID_EV_BTN_UP, 240, 90);
	ev.wid = pw;
	KT_ASSERT_ER(wm_panel_event(pid, &ev, &ans), E_OK);
	KT_ASSERT_EQ((INT)ans, WM_ANS_OK);

	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
	KT_ASSERT(wm_ref(pw, &w) < E_OK);	/* its window went with it */
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
}

/*
 * A panel whose sheet scrolls (P_SCROLL), drawn by two tasks at once on
 * two processors, as a program writing a part and the input taking a
 * press both draw it: each drawing narrows what may be drawn to the
 * sheet for the parts that scroll and puts it back, so once both are
 * done what may be drawn is what it was, and the panel stays as short as
 * its window lets it.
 */
#define SD_ROUNDS	60

LOCAL INT	sd_pid;
LOCAL INT	sd_left;

LOCAL void sd_draw( INT stacd, void *exinf )
{
	INT	k;

	(void)exinf;
	for ( k = 0; k < SD_ROUNDS; k++ ) {
		(void)wm_panel_draw(sd_pid);
		if ( ( k & 7 ) == stacd ) {
			(void)knl_pn_scroll(wid, k * 3);	/* the bar worked meanwhile */
		}
		if ( stacd == 1 ) {
			(void)wm_panel_set_text(sd_pid, 1 + k % 10, ( k & 1 ) ? (CONST UB *)"abc" : (CONST UB *)"");	/* a program writing a part */
		}
	}
	sd_left--;
	tk_exd_tsk();
}

LOCAL void test_scroll_draw( void )
{
	T_WMPANEL	*d;
	T_DPENV		e0, e1;
	T_DPRECT	pr;
	T_CTSK		ctsk;
	ID		t[2];
	INT		gid, i, k, at;

	if ( !ready ) KT_SKIP("no window");
	d = wm_panel_new(KT_PN_ROOM);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 30;  d->owner = 0;  d->kind = WM_PNL_BARE;
	d->r.left = 0;  d->r.top = 0;  d->r.right = 400;  d->r.bottom = 700;
	part_set(&d->part[0], WM_PT_TAGS | P_SCROLL, 100, 0, 0, 400, 700);
	d->part[0].inner.left = 4;  d->part[0].inner.top = 28;
	d->part[0].inner.right = 396;  d->part[0].inner.bottom = 696;
	at = wm_part_name(&d->part[0], (CONST UB *)"a");
	KT_ASSERT_EQ(at, 0);
	(void)wm_part_name(&d->part[0], (CONST UB *)"b");
	d->part[0].count = 2;
	d->part[0].value = 1;
	for ( i = 1; i <= 10; i++ ) {
		part_set(&d->part[i], WM_PT_BOX, i, 10, 40 + ( i - 1 ) * 60, 380, 66 + ( i - 1 ) * 60);
		d->part[i].sheet = 1;
	}
	part_set(&d->part[11], WM_PT_BUTTON, 20, 300, 660, 380, 684);
	d->part[11].type |= P_FOOT;
	d->part[11].sheet = 1;
	d->npart = 12;
	sd_pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(sd_pid > 0);
	if ( sd_pid <= 0 ) return;
	KT_ASSERT_ER(wm_panel_rect(sd_pid, &pr), E_OK);
	KT_ASSERT(pr.bottom - pr.top < 700);		/* made as short as the window */
	gid = wm_gid(wid);
	KT_ASSERT_ER(dp_ref(gid, &e0), E_OK);

	sd_left = 2;
	for ( k = 0; k < 2; k++ ) {
		{ UB *z = (UB *)&ctsk; SZ n; for ( n = 0; n < (SZ)sizeof(ctsk); n++ ) z[n] = 0; }
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = (FP)sd_draw;
		ctsk.itskpri = KT_PRI_LOW;
		ctsk.stksz   = 32768;		/* the letters are made on the way */
		t[k] = tk_cre_tsk(&ctsk);	/* free to run on any processor */
		KT_ASSERT(t[k] > 0);
		if ( t[k] > 0 ) {
			KT_ASSERT_ER(tk_sta_tsk(t[k], k), E_OK);
		} else {
			sd_left--;
		}
	}
	for ( k = 0; k < 600 && sd_left > 0; k++ ) {
		tk_dly_tsk(50);
	}
	KT_ASSERT_EQ(sd_left, 0);
	KT_ASSERT_ER(dp_ref(gid, &e1), E_OK);
	tm_printf((UB *)"  what may be drawn %d,%d-%d,%d before, %d,%d-%d,%d after\n", e0.visible.left,
		  e0.visible.top, e0.visible.right, e0.visible.bottom, e1.visible.left, e1.visible.top,
		  e1.visible.right, e1.visible.bottom);
	KT_ASSERT(e1.visible.left == e0.visible.left && e1.visible.top == e0.visible.top
		  && e1.visible.right == e0.visible.right && e1.visible.bottom == e0.visible.bottom);
	KT_ASSERT_ER(wm_panel_rect(sd_pid, &pr), E_OK);
	KT_ASSERT(pr.bottom - pr.top < 700);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(sd_pid), E_OK);
}

/*
 * Rows of parts copied whole (design 16.2.2, wm_panel_clone): a panel of
 * three rows given twenty more, each a copy of the first. A copy is of
 * the same kind, rectangle, words and names as its original; its number
 * is new and no two parts share one; the number box its volume names and
 * the group of its choice are its own row's. The memory running out
 * while a copy's names are made leaves the panel as it was.
 */
#define KT_CL_ROWS	3
#define KT_CL_MORE	20
#define KT_CL_F		6		/* words, a box, a volume, its number box, a pop-up, a choice */
#define KT_CL_ROW(k)	( 100 + (k) * 10 )

LOCAL BOOL clone_same( INT pid, INT i, INT j )
{
	T_WMPART	*a = (T_WMPART *)Kmalloc(sizeof(T_WMPART));
	T_WMPART	*b = (T_WMPART *)Kmalloc(sizeof(T_WMPART));
	BOOL		same = FALSE;
	INT		k;

	if ( a != NULL && b != NULL && knl_pn_part(pid, i, a) >= E_OK && knl_pn_part(pid, j, b) >= E_OK ) {
		same = ( a->type == b->type && a->r.left == b->r.left && a->r.top == b->r.top
		      && a->r.right == b->r.right && a->r.bottom == b->r.bottom
		      && a->lo == b->lo && a->hi == b->hi && a->value == b->value );
		for ( k = 0; same && k < WM_LABEL_MAX && ( a->label[k] != 0 || b->label[k] != 0 ); k++ ) {
			if ( a->label[k] != b->label[k] ) same = FALSE;
		}
	}
	if ( a != NULL ) Kfree(a);
	if ( b != NULL ) Kfree(b);
	return same;
}

LOCAL INT part_field( INT pid, INT i, INT which )
{
	T_WMPART	*a = (T_WMPART *)Kmalloc(sizeof(T_WMPART));
	INT		v = -1;

	if ( a != NULL && knl_pn_part(pid, i, a) >= E_OK ) {
		v = ( which == 0 ) ? a->num : ( which == 1 ) ? a->sub : a->group;
	}
	if ( a != NULL ) Kfree(a);
	return v;
}

/* Whether no two parts of the panel have the same number */
LOCAL BOOL nums_apart( INT pid )
{
	INT	n = knl_pn_count(pid, NULL), i, k, a;

	for ( i = 0; i < n; i++ ) {
		a = part_field(pid, i, 0);
		for ( k = i + 1; k < n; k++ ) {
			if ( part_field(pid, k, 0) == a ) return FALSE;
		}
	}
	return TRUE;
}

LOCAL void test_clone( void )
{
	T_WMPANEL	*d;
	T_WMPART	*pt;
	INT		pid, k, f, j, n, at, top, v = -1, map[KT_CL_F], big[40];
	UB		nm[16];

	if ( !ready ) KT_SKIP("no window");
	d = wm_panel_new(0);
	KT_ASSERT(d != NULL);
	if ( d == NULL ) return;
	d->num = 43;  d->owner = 0;  d->kind = WM_PNL_PLAIN;
	d->r.left = 0;  d->r.top = 0;  d->r.right = 470;  d->r.bottom = 8 + ( KT_CL_ROWS + KT_CL_MORE ) * 30;
	for ( k = 0; k < KT_CL_ROWS; k++ ) {
		INT	y = 4 + k * 30;

		pt = wm_panel_part_add(d);
		if ( pt == NULL ) break;
		part_set(pt, WM_PT_LABEL, KT_CL_ROW(k), 4, y, 60, y + 26);
		pt->label[0] = 'r';  pt->label[1] = (UB)( '0' + k );
		pt = wm_panel_part_add(d);
		if ( pt == NULL ) break;
		part_set(pt, WM_PT_BOX, KT_CL_ROW(k) + 1, 64, y, 180, y + 26);
		pt = wm_panel_part_add(d);
		if ( pt == NULL ) break;
		part_set(pt, WM_PT_VOL, KT_CL_ROW(k) + 2, 184, y + 2, 300, y + 24);
		pt->type |= P_HALIGN;
		pt->lo = 100;  pt->hi = 0;  pt->value = 50;
		pt->sub = KT_CL_ROW(k) + 3;
		pt = wm_panel_part_add(d);
		if ( pt == NULL ) break;
		part_set(pt, WM_PT_NUMBOX, KT_CL_ROW(k) + 3, 304, y, 340, y + 26);
		pt = wm_panel_part_add(d);
		if ( pt == NULL ) break;
		part_set(pt, WM_PT_POPUP, KT_CL_ROW(k) + 4, 344, y, 420, y + 26);
		pt = wm_panel_part_add(d);
		if ( pt == NULL ) break;
		part_set(pt, WM_PT_CHOICE, KT_CL_ROW(k) + 5, 424, y, 466, y + 26);
		pt->group = k + 1;
		pt->label[0] = 'c';
	}
	KT_ASSERT_EQ(d->npart, KT_CL_ROWS * KT_CL_F);
	pid = wm_panel_open(wid, d);
	wm_panel_free(d);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	/* each pop-up its names: the first row's three */
	for ( k = 0; k < KT_CL_ROWS; k++ ) {
		cpy(nm, "one\0two\0three\0", 14);
		nm[0] = (UB)( 'a' + k );
		KT_ASSERT_ER(knl_pn_set_names(pid, k * KT_CL_F + 4, nm, 14), E_OK);
	}
	cpy(nm, "one\0two\0three\0", 14);
	nm[0] = 'a';				/* the first row's, which every copy has */
	KT_ASSERT_ER(wm_panel_set(pid, KT_CL_ROW(0) + 4, 1), E_OK);

	/* nothing numbered so: nothing copied */
	KT_ASSERT_EQ(knl_wmobj_panel_clone(pid, 5000, KT_CL_F, map), E_NOEXS);
	KT_ASSERT_EQ(knl_pn_count(pid, NULL), KT_CL_ROWS * KT_CL_F);

	top = KT_CL_ROW(KT_CL_ROWS - 1) + KT_CL_F - 1;
	for ( j = 0; j < KT_CL_MORE; j++ ) {
		at = knl_pn_count(pid, NULL);
		n = knl_wmobj_panel_clone(pid, KT_CL_ROW(0), KT_CL_F, map);
		KT_ASSERT_EQ(n, KT_CL_F);
		if ( n != KT_CL_F ) break;
		KT_ASSERT_EQ(knl_pn_count(pid, NULL), at + KT_CL_F);
		for ( f = 0; f < KT_CL_F; f++ ) {
			KT_ASSERT_EQ(map[f], top + 1 + f);		/* one past the largest, the row's offsets kept */
			KT_ASSERT_EQ(part_field(pid, at + f, 0), map[f]);
			KT_ASSERT(clone_same(pid, f, at + f));
		}
		KT_ASSERT(names_are(pid, at + 4, nm, 14));
		KT_ASSERT_EQ(part_field(pid, at + 2, 1), map[3]);	/* its volume's number box is its own */
		KT_ASSERT_EQ(part_field(pid, at + 5, 2), 1 + KT_CL_ROWS + j);	/* a group of its own */
		top = map[KT_CL_F - 1];
	}
	n = knl_pn_count(pid, NULL);
	KT_ASSERT_EQ(n, ( KT_CL_ROWS + KT_CL_MORE ) * KT_CL_F);
	KT_ASSERT(nums_apart(pid));
	/* a copy is worked on its own: its pop-up chosen, the first row's stays */
	KT_ASSERT_ER(wm_panel_set(pid, map[4], 3), E_OK);
	KT_ASSERT_ER(wm_panel_get(pid, KT_CL_ROW(0) + 4, &v), E_OK);
	KT_ASSERT_EQ(v, 1);
	KT_ASSERT_ER(wm_panel_get(pid, map[4], &v), E_OK);
	KT_ASSERT_EQ(v, 3);
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);

	/*
	 * the memory running out at the third pop-up's names of four rows
	 * copied at once (the three of the definition and the first copy):
	 * E_NOMEM, and the panel as it was, no number given
	 */
	knl_pn_test_nomem(2);
	KT_ASSERT_EQ(knl_wmobj_panel_clone(pid, KT_CL_ROW(0), KT_CL_ROW(KT_CL_ROWS) + 1 - KT_CL_ROW(0), big),
		     E_NOMEM);
	knl_pn_test_nomem(0);
	KT_ASSERT_EQ(knl_pn_count(pid, NULL), n);
	for ( k = 0; k < KT_CL_ROW(KT_CL_ROWS) + 1 - KT_CL_ROW(0); k++ ) {
		KT_ASSERT_EQ(big[k], 0);
	}
	KT_ASSERT(nums_apart(pid));
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	/* the table of parts not made larger: the same */
	knl_pn_test_nomem_parts(1);
	n = knl_wmobj_panel_clone(pid, KT_CL_ROW(0), KT_CL_F, map);
	knl_pn_test_nomem_parts(0);
	KT_ASSERT(n == KT_CL_F || n == E_NOMEM);	/* E_NOMEM only when the table had to grow */
	if ( n == E_NOMEM ) {
		KT_ASSERT_EQ(knl_pn_count(pid, NULL), ( KT_CL_ROWS + KT_CL_MORE ) * KT_CL_F);
	}
	KT_ASSERT_ER(wm_panel_draw(pid), E_OK);
	KT_ASSERT_EQ(wm_panel_self_check(), 0);
	KT_ASSERT_ER(wm_panel_close(pid), E_OK);
}

EXPORT void ktest_part( void )
{
	KT_RUN(test_start);
	KT_RUN(test_copied);
	KT_RUN(test_choice);
	KT_RUN(test_answer);
	KT_RUN(test_escape);
	KT_RUN(test_menu);
	KT_RUN(test_menu_many);
	KT_RUN(test_menu_sub);
	KT_RUN(test_label);
	KT_RUN(test_list);
	KT_RUN(test_names_big);
	KT_RUN(test_box);
	KT_RUN(test_menu_look);
	KT_RUN(test_centre);
	KT_RUN(test_volume);
	KT_RUN(test_dbox);
	KT_RUN(test_boxes);
	KT_RUN(test_popup_warn);
	KT_RUN(test_popup_box);
	KT_RUN(test_scroll_draw);
	KT_RUN(test_many);
	KT_RUN(test_tags_off_many);
	KT_RUN(test_long_words);
	KT_RUN(test_dbox_many);
	KT_RUN(test_msg_long);
	KT_RUN(test_fields_many);
	KT_RUN(test_clone);
	KT_RUN(test_limit);		/* last: it closes the window the others draw in */
}
