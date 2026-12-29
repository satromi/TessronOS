/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_shcfig.c
 *	The content object of 基本図形編集 read from outside the program
 *	(docs/design/10-display.md 10.11.3, 11.3). Run from ktest_shc, in
 *	its group (KTONLY=shc).
 *
 *	The desktop is started, a figure is opened with 基本図形編集 running
 *	as a process, and the test, another task than the program, reads
 *	the content object the window says (shc_open on the window's UUID):
 *
 *	- read: the elements are the children of the <figure> -- a
 *	  rectangle, a group of two, an ellipse -- with their kinds and
 *	  boxes; they are found by a point, a region (overlapping and
 *	  inside), their ID and all of them, in the window's coordinates
 *	  as well, and in their order; the whole document they make is
 *	  what tad_write_mem writes of the record.
 *	- outside: another process (/boot/SHCPROG.ELF) that may look at
 *	  other programs' windows opens the content by the window, is told
 *	  of the press on the ellipse made meanwhile, and finds the
 *	  elements by a point, a region, the selection and an ID, and the
 *	  rectangle's xmlTAD.
 *	- select: a press on the rectangle in the window is one operation:
 *	  one notice on SHC_R_HEAD, the serial on by one, the rectangle the
 *	  element selected.
 *	- edit: Delete takes it away in one operation: one notice, the
 *	  serial on by one, nothing under its point.
 *	- save: Ctrl+S writes record 0 the bytes the content object holds,
 *	  and the header says the serial saved; closed, the content goes,
 *	  and the figure opened again holds the same.
 *	- big: a figure of FIG_BIG rectangles, opened; regions found by the
 *	  R-tree match a scan of every element's box, and the times of both
 *	  are said.
 */

#include "ktest.h"
#include "ktest_shc.h"
#include "tstdlib.h"
#include <ts/hid.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/wm.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/tad.h>
#include <ts/time.h>
#include <ts/fs.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"

#define LOG_MAX		( 128 * 1024 )
#define K_DEL		0x4C
#define IDS_MAX		256
#define FIG_BIG		4000		/* rectangles of the big figure */
#define BIG_COLS	64
#define BIG_FINDS	1000		/* regions asked of the big figure */

LOCAL UB	*logb;
LOCAL BOOL	desk;			/* the desktop started here, quit at the end */
LOCAL BOOL	up;
LOCAL TS_UUID	fig, big;
LOCAL BOOL	fig_made, big_made;
LOCAL TS_UUID	fwin;			/* the figure's window */
LOCAL INT	fwid = -1;
LOCAL T_SHCRD	*rd;
LOCAL UW	id_rect, id_group, id_ell;
LOCAL UW	ids[IDS_MAX];

/* The figure: a rectangle, a group of two rectangles, an ellipse */
#define R_L	20
#define R_T	20
#define R_R	120
#define R_B	80
LOCAL CONST char fig_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
	"<rect round=\"0\" lineType=\"0\" lineWidth=\"1\" l_pat=\"1\" f_pat=\"0\" angle=\"0\""
	" left=\"20\" top=\"20\" right=\"120\" bottom=\"80\" zIndex=\"1\"/>"
	"<group left=\"200\" top=\"20\" right=\"300\" bottom=\"120\">"
	"<rect left=\"200\" top=\"20\" right=\"300\" bottom=\"60\" fillColor=\"#ff8080\" strokeColor=\"#000000\" lineWidth=\"1\"/>"
	"<rect left=\"200\" top=\"80\" right=\"300\" bottom=\"120\" fillColor=\"#80ff80\" strokeColor=\"#000000\" lineWidth=\"1\"/>"
	"</group>"
	"<ellipse cx=\"100\" cy=\"200\" rx=\"40\" ry=\"30\" lineWidth=\"1\" strokeColor=\"#000000\" fillColor=\"#8080ff\"/>"
	"</figure></tad>\n";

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

LOCAL BOOL wait_for( UD pos, CONST char *w, INT tries, char *line, INT max )
{
	INT	i, n, at, k;

	for ( i = 0; i < tries; i++ ) {
		n = log_from(pos, logb, LOG_MAX);
		at = find(logb, n, w, 0);
		if ( at >= 0 ) {
			if ( line != NULL ) {
				at += s_len(w);
				for ( k = 0; k < max - 1 && at + k < n && logb[at + k] != '\n'; k++ ) line[k] = (char)logb[at + k];
				line[k] = 0;
			}
			return TRUE;
		}
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

LOCAL UD mono_ns( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return ns;
}

/* ---------------------------------------------------------------- objects and windows */

/* A figure object of a name and a record 0, by the system's cabinet */
LOCAL ER make( CONST char *name, CONST char *xml, INT len, TS_UUID *u )
{
	char	json[320];
	T_OBCRE	c;
	TS_UUID	cab0;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\",\"applist\":{\"basic-figure-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
		   "\"window\":{\"pos\":{\"x\":300,\"y\":100},\"width\":480,\"height\":360}}", name);
	(void)ts_str_to_uuid(SYSDEF_CABINET, &cab0);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	c.near = cab0;
	er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(u, OB_OP_ALL);
	if ( k <= 0 ) return E_NOEXS;
	er = ob_apd_rec(k, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, xml, len, &asz);
	ob_cls_obj(k);
	return er;
}

/* The window whose attributes say it shows u: its number, its UUID in *win */
LOCAL INT window_showing( CONST TS_UUID *u, TS_UUID *win )
{
	TS_UUID	*list;
	char	us[40], want[64];
	UB	j[512];
	INT	cnt, i, p, wid = -1;
	SZ	asz = 0;
	D	d = 0;
	ID	kw;

	ts_uuid_to_str(u, us, sizeof(us));
	tm_sprintf((UB *)want, (UB *)"\"shows\":\"%s\"", us);
	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return -1;
	for ( i = 0; i < cnt && wid < 0; i++ ) {
		kw = ob_opn_obj(&list[i], OB_OP_ATRRD);
		if ( kw <= 0 ) continue;
		if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK && find(j, (INT)asz, want, 0) >= 0 ) {
			p = knl_oj_path(j, (INT)asz, "tessronos", "window");
			p = ( p >= 0 ) ? knl_oj_member(j, (INT)asz, p, "number") : -1;
			if ( p >= 0 && knl_oj_num(j, (INT)asz, p, &d) ) {
				wid = (INT)d;
				*win = list[i];
			}
		}
		ob_cls_obj(kw);
	}
	if ( list != NULL ) Kfree(list);
	return wid;
}

/* The desktop asked to open an object, as a process asks it; its answer */
LOCAL ER ask_open( CONST TS_UUID *u )
{
	TS_UUID	d, reply;
	T_DTREQ	rq;
	T_DTANS	an;
	T_OBCRE	c;
	SZ	asz = 0;
	ID	k, ka;
	INT	i;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 11;
	rq.target = *u;
	rq.recno = -1;
	rq.reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	for ( i = 0; er >= E_OK && i < 150; i++ ) {
		if ( ob_rea_rec(ka, 0, 0, &an, sizeof(an), &asz) >= E_OK && asz == (SZ)sizeof(an) && an.seq == rq.seq ) {
			er = an.er;
			break;
		}
		tk_dly_tsk(20);
	}
	if ( i >= 150 ) er = E_TMOUT;
	if ( ka > 0 ) ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/* The figure opened with 基本図形編集 and its window found; the window's number, -1 none */
LOCAL INT fig_open( CONST TS_UUID *u, CONST char *name, TS_UUID *win, char *line, INT max )
{
	char	w[80];
	UD	pos = log_now();
	INT	wid = -1, i;

	if ( ask_open(u) < E_OK ) return -1;
	tm_sprintf((UB *)w, (UB *)"figure: opened %s ", name);
	if ( !wait_for(pos, w, 300, line, max) ) return -1;
	if ( !wait_for(pos, "figure: content object shown", 50, NULL, 0) ) return -1;
	for ( i = 0; i < 30 && wid <= 0; i++ ) {
		wid = window_showing(u, win);
		if ( wid <= 0 ) tk_dly_tsk(100);
	}
	return wid;
}

LOCAL void fig_close( CONST TS_UUID *win )
{
	UD	pos = log_now();

	(void)ob_del_obj(win);
	(void)wait_for(pos, "figure: closed", 100, NULL, 0);
}

/* ---------------------------------------------------------------- the hand */

LOCAL void hid( UINT type, INT x, INT y, UINT mods )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.x = x;
	e.y = y;
	e.mods = mods;
	(void)kt_inject(&e);
	tk_dly_tsk(60);
}

LOCAL BOOL at_work( INT wid, INT dx, INT dy, INT *x, INT *y )
{
	T_WMWIN	w;

	if ( wm_ref(wid, &w) < E_OK ) return FALSE;
	*x = w.work.left + dx;
	*y = w.work.top + dy;
	return TRUE;
}

LOCAL void key_on( INT wid, UINT code, UINT mods )
{
	T_WMEV	ev;

	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.wid = wid;
	ev.code = code;
	ev.mods = mods;
	knl_wmobj_event(&ev);
	tk_dly_tsk(100);
}

/* ---------------------------------------------------------------- the notices */

LOCAL ID	port = 0;
LOCAL TS_UUID	port_u;
LOCAL ID	nid = 0;

/* Notices of the operations of the content object read, to port */
LOCAL BOOL watch( void )
{
	T_OBCRE	c;
	T_OBNTF	req;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( port <= 0 ) {
		if ( ob_cre_obj(&c, &port_u) < E_OK ) return FALSE;
		port = ob_opn_obj(&port_u, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
		if ( port <= 0 ) return FALSE;
	}
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = 0x5348;
	nid = ob_ntf_evt(shc_key(rd), SHC_R_HEAD, &req, port);
	return (BOOL)( nid > 0 );
}

/* The notices that came within ms of the last one: how many */
LOCAL INT notices( INT first_ms, INT quiet_ms )
{
	T_OBNTM	m;
	SZ	asz = 0;
	INT	n = 0, waited = 0, limit = first_ms;

	while ( waited < limit ) {
		if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) >= E_OK && asz == (SZ)sizeof(m) ) {
			if ( m.event == OB_E_CHANGE && m.recno == SHC_R_HEAD ) n++;
			waited = 0;
			limit = quiet_ms;
			continue;
		}
		tk_dly_tsk(20);
		waited += 20;
	}
	return n;
}

LOCAL void unwatch( void )
{
	if ( nid > 0 ) (void)ob_can_evt(nid);
	nid = 0;
}

/* ---------------------------------------------------------------- what is found */

LOCAL INT find_pt( UINT mode, INT x, INT y )
{
	T_SHCKEY	k;

	knl_memset(&k, 0, sizeof(k));
	k.pt.x = x;
	k.pt.y = y;
	return shc_find(rd, SHC_A_POINT | mode, &k, ids, IDS_MAX);
}

LOCAL INT find_rect( UINT mode, INT l, INT t, INT r, INT b )
{
	T_SHCKEY	k;

	k.rect.left = l;
	k.rect.top = t;
	k.rect.right = r;
	k.rect.bottom = b;
	return shc_find(rd, SHC_A_REGION | mode, &k, ids, IDS_MAX);
}

LOCAL INT find_all( UINT mode )
{
	return shc_find(rd, SHC_A_EVERY | mode, NULL, ids, IDS_MAX);
}

/* The xmlTAD of element id (0 the whole), in memory of its own ending in 0; NULL none */
LOCAL UB *text_of( UW id, SZ *p_len )
{
	SZ	need = 0;
	UB	*b;

	*p_len = 0;
	if ( shc_text(rd, id, NULL, 0, &need) < E_OK && need <= 0 ) return NULL;
	b = (UB *)Kmalloc(need + 1);
	if ( b == NULL ) return NULL;
	if ( shc_text(rd, id, b, need + 1, p_len) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	b[*p_len] = 0;
	return b;
}

LOCAL BOOL starts( CONST UB *s, CONST char *w )
{
	INT	i;

	for ( i = 0; w[i] != 0; i++ ) {
		if ( s[i] != (UB)w[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL same( CONST UB *a, SZ na, CONST UB *b, SZ nb )
{
	SZ	i;

	if ( na != nb ) return FALSE;
	for ( i = 0; i < na; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

/* The snapshot made the newest, waiting for the program to have written serial at least */
LOCAL CONST T_SHCHEAD *snap_at( UW serial )
{
	CONST T_SHCHEAD	*h = NULL;
	INT		i;

	for ( i = 0; i < 100; i++ ) {
		if ( shc_snap(rd) >= E_OK && ( h = shc_head(rd) ) != NULL && h->serial >= serial ) return h;
		tk_dly_tsk(20);
	}
	return h;
}

/* ---------------------------------------------------------------- the tests */

LOCAL void test_setup( void )
{
	UD	pos;
	TS_UUID	d;
	INT	i;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) {
		up = TRUE;
	} else {
		pos = log_now();
		KT_ASSERT_ER(dt_start(), E_OK);
		up = desk = wait_for(pos, "TessronOS desktop: start", 100, NULL, 0);
		for ( i = 0; up && i < 50 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
		/* the windows the start opens by itself come up in front of what is opened before them */
		if ( up ) KT_ASSERT(kt_desk_settled());
	}
	KT_ASSERT(up);
	if ( !up ) return;
	KT_ASSERT_ER(make("KT中身図形", fig_xml, s_len(fig_xml), &fig), E_OK);
	fig_made = TRUE;
	fwid = fig_open(&fig, "KT中身図形", &fwin, NULL, 0);
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) return;
	KT_ASSERT_ER(shc_open(&fwin, &rd), E_OK);
}

LOCAL void test_read( void )
{
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e;
	T_SHCKEY	k;
	T_TAD		*doc = NULL;
	UB		*all, *t, *w;
	SZ		na = 0, nt = 0, nw = 0;
	INT		n;

	if ( rd == NULL ) KT_SKIP("no content object");
	h = snap_at(1);
	KT_ASSERT(h != NULL);
	if ( h == NULL ) return;
	KT_ASSERT_EQ(h->magic, SHC_MAGIC);
	KT_ASSERT_EQ(h->kind, SHC_C_FIG);
	KT_ASSERT_EQ(ts_uuid_cmp(&h->obj, &fig), 0);
	KT_ASSERT_EQ(h->recno, 0);
	KT_ASSERT_EQ(h->view.num, h->view.den);		/* 100% */

	/* every element, from the back: the rectangle, the group, the ellipse */
	n = find_all(SHC_A_BACK);
	KT_ASSERT_EQ(n, 3);
	if ( n != 3 ) return;
	id_rect = ids[0];
	id_group = ids[1];
	id_ell = ids[2];
	n = find_all(SHC_A_FRONT);
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT_EQ(ids[0], id_ell);
	e = shc_elem(rd, id_rect);
	KT_ASSERT(e != NULL);
	if ( e == NULL ) return;
	KT_ASSERT_EQ(e->kind, SHC_K_SHAPE);
	KT_ASSERT(( e->flags & SHC_E_BOX ) != 0);
	KT_ASSERT(e->box.left <= R_L && e->box.top <= R_T && e->box.right >= R_R && e->box.bottom >= R_B);
	KT_ASSERT(e->box.left >= R_L - 4 && e->box.right <= R_R + 4);
	KT_ASSERT_EQ(shc_elem(rd, id_group)->kind, SHC_K_GROUP);
	e = shc_elem(rd, id_group);
	KT_ASSERT(e->box.left <= 200 && e->box.top <= 20 && e->box.right >= 300 && e->box.bottom >= 120);
	KT_ASSERT_EQ(shc_elem(rd, id_ell)->kind, SHC_K_SHAPE);

	/* by a point */
	KT_ASSERT_EQ(find_pt(0, 70, 50), 1);
	KT_ASSERT_EQ(ids[0], id_rect);
	KT_ASSERT_EQ(find_pt(0, 250, 70), 1);		/* between the group's two: the group's box */
	KT_ASSERT_EQ(ids[0], id_group);
	KT_ASSERT_EQ(find_pt(0, 100, 200), 1);
	KT_ASSERT_EQ(ids[0], id_ell);
	KT_ASSERT_EQ(find_pt(0, 170, 150), 0);
	/* in the window's work area: scrolled to 0 at 100%, the same */
	KT_ASSERT_EQ(find_pt(SHC_A_VIEW, 70 - h->view.sx, 50 - h->view.sy), 1);

	/* by a region */
	KT_ASSERT_EQ(find_rect(SHC_A_OVERLAP, 0, 0, 150, 100), 1);
	KT_ASSERT_EQ(find_rect(SHC_A_OVERLAP, 0, 0, 400, 300), 3);
	KT_ASSERT_EQ(find_rect(SHC_A_OVERLAP | SHC_A_BACK, 100, 60, 220, 180), 3);
	KT_ASSERT_EQ(ids[0], id_rect);
	KT_ASSERT_EQ(find_rect(SHC_A_INSIDE, 0, 0, 160, 260), 2);
	KT_ASSERT_EQ(find_rect(SHC_A_INSIDE, 190, 10, 310, 130), 1);
	KT_ASSERT_EQ(ids[0], id_group);

	/* by its ID; one gone names nothing */
	k.id = id_ell;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_ID, &k, ids, IDS_MAX), 1);
	KT_ASSERT_EQ(ids[0], id_ell);
	k.id = id_ell + ( 1U << SHC_ID_BITS );
	KT_ASSERT_EQ(shc_find(rd, SHC_A_ID, &k, ids, IDS_MAX), 0);
	KT_ASSERT(shc_elem(rd, k.id) == NULL);

	/* nothing selected yet */
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 0);

	/* the elements' own TAD, and the whole the same as the record written anew */
	t = text_of(id_rect, &nt);
	KT_ASSERT(t != NULL && starts(t, "<rect"));
	if ( t != NULL ) Kfree(t);
	t = text_of(id_group, &nt);
	KT_ASSERT(t != NULL && starts(t, "<group") && find(t, (INT)nt, "</group>", 0) >= 0);
	if ( t != NULL ) Kfree(t);
	all = text_of(0, &na);
	KT_ASSERT(all != NULL);
	KT_ASSERT_ER(tad_parse((CONST UB *)fig_xml, s_len(fig_xml), NULL, &doc), E_OK);
	if ( all != NULL && doc != NULL ) {
		(void)tad_write_mem(doc, NULL, 0, &nw);
		w = (UB *)Kmalloc(nw + 1);
		KT_ASSERT(w != NULL);
		if ( w != NULL ) {
			KT_ASSERT_ER(tad_write_mem(doc, w, nw + 1, &nw), E_OK);
			KT_ASSERT(same(all, na, w, nw));
			Kfree(w);
		}
	}
	if ( doc != NULL ) tad_free(doc);
	if ( all != NULL ) Kfree(all);
}

/* What the other process waits for: the ellipse pressed in the window, one operation */
LOCAL void press_ellipse( void *arg )
{
	INT	x, y;

	(void)arg;
	if ( !at_work(fwid, 100, 200, &x, &y) ) return;
	hid(HID_EV_MOVE, x, y, 0);
	hid(HID_EV_BTN_DOWN, x, y, 0);
	hid(HID_EV_BTN_UP, x, y, 0);
}

LOCAL void test_outside( void )
{
	static T_SHPREQ	rq;
	static T_SHPOUT	out;
	T_FSTAT		st;
	TS_UUID		prog;
	INT		r;

	if ( rd == NULL || id_rect == 0 ) KT_SKIP("no content object");
	if ( fs_stat(KT_SHCPROG, &st) < EX_OK ) KT_SKIP("no " KT_SHCPROG);
	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.watch = 1;
	rq.tmo = 5000;
	rq.text_id = id_rect;
	rq.nq = 5;
	rq.q[0].mode = SHC_A_POINT;
	rq.q[0].key.pt.x = 70;
	rq.q[0].key.pt.y = 50;
	rq.q[1].mode = SHC_A_REGION | SHC_A_INSIDE | SHC_A_BACK;
	rq.q[1].key.rect.left = 0; rq.q[1].key.rect.top = 0;
	rq.q[1].key.rect.right = 160; rq.q[1].key.rect.bottom = 260;
	rq.q[2].mode = SHC_A_SELECT;
	rq.q[3].mode = SHC_A_ID;
	rq.q[3].key.id = id_group;
	rq.q[4].mode = SHC_A_REGION | SHC_A_OVERLAP;
	rq.q[4].key.rect.left = 0; rq.q[4].key.rect.top = 0;
	rq.q[4].key.rect.right = 400; rq.q[4].key.rect.bottom = 300;
	r = kt_shc_ask(&prog, &fwin, &rq, &out, press_ellipse, NULL, 10000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT_ER(out.open, E_OK);
	KT_ASSERT(out.notice > 0);
	KT_ASSERT_EQ(out.nseen, 1);
	KT_ASSERT(( out.seen_what[0] & SHC_W_SEL ) != 0);
	KT_ASSERT_EQ(out.head.kind, SHC_C_FIG);
	KT_ASSERT_EQ(out.n[0], 1);
	KT_ASSERT_EQ(out.id[0][0], id_rect);
	KT_ASSERT_EQ(out.n[1], 2);			/* the rectangle and the ellipse, from the back */
	KT_ASSERT_EQ(out.id[1][0], id_rect);
	KT_ASSERT_EQ(out.id[1][1], id_ell);
	KT_ASSERT_EQ(out.n[2], 1);
	KT_ASSERT_EQ(out.id[2][0], id_ell);
	KT_ASSERT_EQ(out.n[3], 1);
	KT_ASSERT_EQ(out.id[3][0], id_group);
	KT_ASSERT_EQ(out.n[4], 3);
	KT_ASSERT_ER(out.text, E_OK);
	KT_ASSERT(out.textlen > 5 && starts(out.text_buf, "<rect"));
	kt_shc_prog_del(&prog);
	tk_dly_tsk(500);			/* the next press not taken for a second one */
}

LOCAL void test_select( void )
{
	CONST T_SHCHEAD	*h;
	UW		s0;
	INT		x, y, n;

	if ( rd == NULL || id_rect == 0 ) KT_SKIP("no content object");
	KT_ASSERT(watch());
	h = snap_at(1);
	s0 = h->serial;
	(void)notices(100, 100);
	KT_ASSERT(at_work(fwid, 70, 50, &x, &y));
	hid(HID_EV_MOVE, x, y, 0);
	hid(HID_EV_BTN_DOWN, x, y, 0);
	hid(HID_EV_BTN_UP, x, y, 0);
	n = notices(3000, 500);
	h = snap_at(s0 + 1);
	tm_printf((UB *)"  pressed: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
	KT_ASSERT(n >= 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);		/* a notice for each operation */
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 1);
	KT_ASSERT_EQ(ids[0], id_rect);
	KT_ASSERT_EQ(h->nsel, 1);
	KT_ASSERT(( shc_elem(rd, id_rect)->flags & SHC_E_SEL ) != 0);
	tk_dly_tsk(500);			/* not taken for a second press */
}

LOCAL void test_edit( void )
{
	CONST T_SHCHEAD	*h;
	UW		s0, ch[8];
	INT		n;

	if ( rd == NULL || id_rect == 0 ) KT_SKIP("no content object");
	h = snap_at(1);
	s0 = h->serial;
	(void)notices(100, 100);
	key_on(fwid, K_DEL, 0);
	n = notices(3000, 500);
	h = snap_at(s0 + 1);
	tm_printf((UB *)"  deleted: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
	KT_ASSERT_EQ(n, 1);					/* one operation */
	KT_ASSERT_EQ(h->serial, s0 + 1);
	KT_ASSERT(( h->what & SHC_W_CONTENT ) != 0);
	KT_ASSERT(shc_elem(rd, id_rect) == NULL);		/* its ID names nothing now */
	KT_ASSERT_EQ(find_pt(0, 70, 50), 0);
	KT_ASSERT_EQ(find_all(0), 2);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 0);
	/* the others not changed by it */
	KT_ASSERT_EQ(shc_changed(rd, s0, ch, 8), 0);
	KT_ASSERT(shc_elem(rd, id_group)->ser <= s0);
}

LOCAL void test_save( void )
{
	CONST T_SHCHEAD	*h;
	UB		*all, *rec;
	SZ		na = 0, nr = 0;
	UD		pos;
	T_WMEV		ev;

	if ( rd == NULL || id_rect == 0 ) KT_SKIP("no content object");
	pos = log_now();
	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.wid = fwid;
	ev.code = 0x16;			/* S */
	ev.mods = HID_MOD_LCTRL;
	knl_wmobj_event(&ev);
	KT_ASSERT(wait_for(pos, "figure: saved (0)", 100, NULL, 0));
	h = snap_at(1);
	tk_dly_tsk(200);
	h = snap_at(h->serial);
	KT_ASSERT_EQ(h->saved, h->serial);
	all = text_of(0, &na);
	rec = knl_obj_record(&fig, 0, &nr);
	KT_ASSERT(all != NULL && rec != NULL);
	if ( all != NULL && rec != NULL ) KT_ASSERT(same(all, na, rec, nr));
	if ( rec != NULL ) Kfree(rec);

	/* closed: the content goes with the window; opened again, the same */
	unwatch();
	fig_close(&fwin);
	{
		INT	i;
		ER	er = E_OK;

		for ( i = 0; i < 50 && ( er = shc_snap(rd) ) >= E_OK; i++ ) tk_dly_tsk(100);
		KT_ASSERT_ER(er, E_NOEXS);
	}
	shc_close(rd);
	rd = NULL;
	fwid = fig_open(&fig, "KT中身図形", &fwin, NULL, 0);
	KT_ASSERT(fwid > 0);
	if ( fwid > 0 && shc_open(&fwin, &rd) >= E_OK ) {
		UB	*again;
		SZ	ng = 0;

		(void)snap_at(1);
		KT_ASSERT_EQ(find_all(0), 2);
		again = text_of(0, &ng);
		KT_ASSERT(again != NULL && all != NULL && same(again, ng, all, na));
		if ( again != NULL ) Kfree(again);
	}
	if ( all != NULL ) Kfree(all);
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	if ( fwid > 0 ) fig_close(&fwin);
	fwid = -1;
}

/* A box of the big figure: rectangle i of the grid */
LOCAL void big_box( INT i, T_SHCRECT *r )
{
	r->left = 10 + ( i % BIG_COLS ) * 24;
	r->top = 10 + ( i / BIG_COLS ) * 18;
	r->right = r->left + 20;
	r->bottom = r->top + 14;
}

LOCAL void test_big( void )
{
	static CONST char head[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure>";
	static CONST char tail[] = "</figure></tad>\n";
	CONST T_SHCHEAD	*h;
	T_SHCRECT	r;
	T_SHCKEY	k;
	TS_UUID		bwin;
	UW		*every = NULL, seed = 12345;
	char		*x, line[200];
	INT		n = 0, i, j, cnt, nall, bwid, hits_rt = 0, hits_lin = 0;
	UD		t0, t_rt, t_lin, t_open;

	if ( !up ) KT_SKIP("no desktop");
	x = (char *)Kmalloc(FIG_BIG * 160 + 256);
	KT_ASSERT(x != NULL);
	if ( x == NULL ) return;
	knl_memcpy(x, head, s_len(head));
	n = s_len(head);
	for ( i = 0; i < FIG_BIG; i++ ) {
		big_box(i, &r);
		n += tm_sprintf((UB *)x + n, (UB *)"<rect lineWidth=\"1\" strokeColor=\"#000000\" fillColor=\"#c0c0ff\""
				" left=\"%d\" top=\"%d\" right=\"%d\" bottom=\"%d\"/>", r.left, r.top, r.right, r.bottom);
	}
	knl_memcpy(x + n, tail, s_len(tail));
	n += s_len(tail);
	KT_ASSERT_ER(make("KT中身大図形", x, n, &big), E_OK);
	Kfree(x);
	big_made = TRUE;
	t0 = mono_ns();
	bwid = fig_open(&big, "KT中身大図形", &bwin, line, sizeof(line));
	t_open = mono_ns() - t0;
	KT_ASSERT(bwid > 0);
	if ( bwid <= 0 ) return;
	tm_printf((UB *)"  big figure opened in %d ms, the content object filled with it (%s)\n",
		  (INT)( t_open / 1000000 ), line);
	KT_ASSERT_ER(shc_open(&bwin, &rd), E_OK);
	if ( rd == NULL ) goto out;
	h = snap_at(1);
	KT_ASSERT(h != NULL && h->nelem >= FIG_BIG);
	every = (UW *)Kmalloc(sizeof(UW) * ( FIG_BIG + 16 ));
	nall = ( every != NULL ) ? shc_find(rd, SHC_A_EVERY, NULL, every, FIG_BIG + 16) : 0;
	KT_ASSERT_EQ(nall, FIG_BIG);
	if ( every == NULL || nall != FIG_BIG ) goto out;

	/* regions a few rectangles wide, by the R-tree */
	t0 = mono_ns();
	for ( j = 0; j < BIG_FINDS; j++ ) {
		seed = seed * 1103515245U + 12345U;
		k.rect.left = (INT)( ( seed >> 8 ) % 1540 );
		k.rect.top = (INT)( ( seed >> 20 ) % 1130 );
		k.rect.right = k.rect.left + 60;
		k.rect.bottom = k.rect.top + 45;
		hits_rt += shc_find(rd, SHC_A_REGION, &k, ids, IDS_MAX);
	}
	t_rt = mono_ns() - t0;
	/* and the same by every element's box */
	seed = 12345;
	t0 = mono_ns();
	for ( j = 0; j < BIG_FINDS; j++ ) {
		seed = seed * 1103515245U + 12345U;
		k.rect.left = (INT)( ( seed >> 8 ) % 1540 );
		k.rect.top = (INT)( ( seed >> 20 ) % 1130 );
		k.rect.right = k.rect.left + 60;
		k.rect.bottom = k.rect.top + 45;
		for ( i = 0, cnt = 0; i < nall; i++ ) {
			CONST T_SHCELEM	*e = shc_elem(rd, every[i]);

			if ( e != NULL && e->box.left < k.rect.right && k.rect.left < e->box.right
			  && e->box.top < k.rect.bottom && k.rect.top < e->box.bottom ) cnt++;
		}
		hits_lin += cnt;
	}
	t_lin = mono_ns() - t0;
	tm_printf((UB *)"  %d elements, %d regions: R-tree %d us each, every box %d us each, %d found\n",
		  nall, BIG_FINDS, (INT)( t_rt / 1000 / BIG_FINDS ), (INT)( t_lin / 1000 / BIG_FINDS ), hits_rt);
	KT_ASSERT_EQ(hits_rt, hits_lin);
	KT_ASSERT(hits_rt > 0);
	KT_ASSERT(t_rt * 4 < t_lin);
	/* a point on rectangle 1000 */
	big_box(1000, &r);
	KT_ASSERT_EQ(find_pt(0, r.left + 5, r.top + 5), 1);
out:
	if ( every != NULL ) Kfree(every);
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	fig_close(&bwin);
}

LOCAL void test_teardown( void )
{
	unwatch();
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	if ( fwid > 0 ) fig_close(&fwin);
	fwid = -1;
	if ( port > 0 ) {
		ob_cls_obj(port);
		(void)ob_del_obj(&port_u);
		port = 0;
	}
	if ( desk ) {
		dt_quit();
		desk = FALSE;
	}
	up = FALSE;
	if ( fig_made ) (void)ob_del_obj(&fig);
	if ( big_made ) (void)ob_del_obj(&big);
	fig_made = big_made = FALSE;
	wm_update();
}

EXPORT void ktest_shcfig( void )
{
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_setup);
	KT_RUN(test_read);
	KT_RUN(test_outside);
	KT_RUN(test_select);
	KT_RUN(test_edit);
	KT_RUN(test_save);
	KT_RUN(test_big);
	KT_RUN(test_teardown);
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}
