/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_shcdoc.c
 *	The content object of 基本文章編集 read from outside the program
 *	(docs/design/10-display.md 10.11.3, 11.3). Run from ktest_shc, in
 *	its group (KTONLY=shc).
 *
 *	The desktop is started, a document is opened with 基本文章編集
 *	running as a process, and the test, another task than the program,
 *	reads the content object the window says (shc_open on the window's
 *	UUID):
 *
 *	- read: the elements are the children of the <document> -- a
 *	  setting and three paragraphs, the second laid in several lines --
 *	  with their kinds; the paragraphs' boxes follow one another down
 *	  the page across its width, each from where it begins to where the
 *	  next does; they are found by a point, a region (overlapping and
 *	  inside), their ID and all of them, in the window's coordinates as
 *	  well; the whole document they make is what tad_write_mem writes of
 *	  the record.
 *	- select: a press in the first paragraph and one with Shift in the
 *	  third select the three paragraphs, a press alone none; each is
 *	  one operation, one notice, the serial on by one.
 *	- type: each letter typed into the second paragraph is one
 *	  operation: one notice, the serial on by one, that paragraph the
 *	  only element changed, its text holding the letters. Enter splits
 *	  it: four paragraphs, the boxes after it moved down.
 *	- save: Ctrl+S writes record 0 the bytes the content object holds,
 *	  the header says the serial saved; closed, the content goes, and
 *	  the document opened again holds the same.
 *	- big: a document of DOC_BIG paragraphs: every paragraph has a box
 *	  once it is laid, one is found by a point, and the times of a key
 *	  typed -- to the screen, and the writing after it -- are said.
 */

#include "ktest.h"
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
#include <ts/shc.h>
#include <ts/time.h>
#include <ts/fs.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "ktest_shc.h"

#define LOG_MAX		( 256 * 1024 )
#define K_ENTER		0x28
#define K_S		0x16
#define IDS_MAX		256
#define DOC_BIG		3000		/* paragraphs of the big document */
#define BIG_KEYS	8		/* letters typed into it */

LOCAL UB	*logb;
LOCAL BOOL	desk;			/* the desktop started here, quit at the end */
LOCAL BOOL	up;
LOCAL TS_UUID	doc, big;
LOCAL BOOL	doc_made, big_made;
LOCAL TS_UUID	dwin;			/* the document's window */
LOCAL INT	dwid = -1;
LOCAL T_SHCRD	*rd;
LOCAL UW	id_set, id_p[4];
LOCAL UW	ids[IDS_MAX];

/* The document: a setting, a line, a paragraph of several lines, a line */
LOCAL CONST char doc_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n"
	"<text lang=\"0\" bpat=\"0\"/>\n"
	"<p>\nfirst line\n</p>\n"
	"<p>\nsecond paragraph, long enough to be laid in more than one line of the window:"
	" one two three four five six seven eight nine ten eleven twelve thirteen fourteen"
	" fifteen sixteen seventeen eighteen nineteen twenty\n</p>\n"
	"<p>\nthird line\n</p>\n"
	"</document>\n</tad>\n";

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

/* The numbers that follow each w in the log since pos: how many, their sum and the most */
LOCAL INT log_nums( UD pos, CONST char *w, INT *p_sum, INT *p_max )
{
	INT	n = log_from(pos, logb, LOG_MAX), at = 0, cnt = 0, v, k;

	*p_sum = *p_max = 0;
	while ( ( at = find(logb, n, w, at) ) >= 0 ) {
		at += s_len(w);
		for ( v = 0, k = at; k < n && logb[k] >= '0' && logb[k] <= '9'; k++ ) v = v * 10 + ( logb[k] - '0' );
		if ( k == at ) continue;
		cnt++;
		*p_sum += v;
		if ( v > *p_max ) *p_max = v;
	}
	return cnt;
}

LOCAL UD mono_ns( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return ns;
}

/* ---------------------------------------------------------------- objects and windows */

/* A document object of a name and a record 0, by the system's cabinet */
LOCAL ER make( CONST char *name, CONST char *xml, INT len, TS_UUID *u )
{
	char	json[320];
	T_OBCRE	c;
	TS_UUID	cab0;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\",\"applist\":{\"basic-text-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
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
	Kfree(list);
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
	rq.seq = 12;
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

/* The document opened with 基本文章編集 and its window found; the window's number, -1 none */
LOCAL INT doc_open( CONST TS_UUID *u, CONST char *name, TS_UUID *win, char *line, INT max )
{
	char	w[80];
	UD	pos = log_now();
	INT	wid = -1, i;

	if ( ask_open(u) < E_OK ) return -1;
	tm_sprintf((UB *)w, (UB *)"document: opened %s ", name);
	if ( !wait_for(pos, w, 300, line, max) ) return -1;
	if ( !wait_for(pos, "document: content object shown", 50, NULL, 0) ) return -1;
	for ( i = 0; i < 30 && wid <= 0; i++ ) {
		wid = window_showing(u, win);
		if ( wid <= 0 ) tk_dly_tsk(100);
	}
	return wid;
}

LOCAL void doc_close( CONST TS_UUID *win )
{
	UD	pos = log_now();

	(void)ob_del_obj(win);
	(void)wait_for(pos, "document: closed", 100, NULL, 0);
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

/* A press and a release at a point of the work area */
LOCAL void press_at( INT wid, INT dx, INT dy, UINT mods )
{
	INT	x, y;

	if ( !at_work(wid, dx, dy, &x, &y) ) return;
	hid(HID_EV_MOVE, x, y, mods);
	hid(HID_EV_BTN_DOWN, x, y, mods);
	hid(HID_EV_BTN_UP, x, y, mods);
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
	req.id = 0x5344;
	nid = ob_ntf_evt(shc_key(rd), SHC_R_HEAD, &req, port);
	return (BOOL)( nid > 0 );
}

/* The notices that came, until none has for quiet_ms (first_ms for the first): how many */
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

/* Whether element id's text holds w */
LOCAL BOOL holds( UW id, CONST char *w )
{
	UB	*t;
	SZ	n = 0;
	BOOL	yes;

	t = text_of(id, &n);
	yes = (BOOL)( t != NULL && find(t, (INT)n, w, 0) >= 0 );
	if ( !yes && t != NULL ) {
		if ( n > 160 ) t[160] = 0;
		tm_printf((UB *)"  element %x holds \"%s\"\n", (UINT)id, t);
	}
	if ( t != NULL ) Kfree(t);
	return yes;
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

/*
 * Waiting for every paragraph to have its box (the layout whole): the
 * paragraphs from the back, how many, in p (max of them)
 */
LOCAL INT laid( UW *p, INT max, INT tries )
{
	CONST T_SHCELEM	*e;
	UW		*all;
	INT		i, k, n, np, boxed;

	all = (UW *)Kmalloc(sizeof(UW) * ( DOC_BIG + 64 ));
	if ( all == NULL ) return -1;
	for ( k = 0; k < tries; k++ ) {
		(void)shc_snap(rd);
		n = shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, all, DOC_BIG + 64);
		for ( i = 0, np = 0, boxed = 0; i < n; i++ ) {
			e = shc_elem(rd, all[i]);
			if ( e == NULL || e->kind != SHC_K_TEXT ) continue;
			if ( ( e->flags & SHC_E_BOX ) != 0 ) boxed++;
			if ( np < max ) p[np] = all[i];
			np++;
		}
		if ( np > 0 && boxed == np ) {
			Kfree(all);
			return np;
		}
		tk_dly_tsk(100);
	}
	Kfree(all);
	return -1;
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
	KT_ASSERT_ER(make("KT中身文章", doc_xml, s_len(doc_xml), &doc), E_OK);
	doc_made = TRUE;
	dwid = doc_open(&doc, "KT中身文章", &dwin, NULL, 0);
	KT_ASSERT(dwid > 0);
	if ( dwid <= 0 ) return;
	KT_ASSERT_ER(shc_open(&dwin, &rd), E_OK);
}

LOCAL void test_read( void )
{
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e[3];
	T_SHCKEY	k;
	T_TAD		*d = NULL;
	UB		*all, *t, *w;
	SZ		na = 0, nt = 0, nw = 0;
	INT		n, i;

	if ( rd == NULL ) KT_SKIP("no content object");
	h = snap_at(1);
	KT_ASSERT(h != NULL);
	if ( h == NULL ) return;
	KT_ASSERT_EQ(h->magic, SHC_MAGIC);
	KT_ASSERT_EQ(h->kind, SHC_C_DOC);
	KT_ASSERT_EQ(ts_uuid_cmp(&h->obj, &doc), 0);
	KT_ASSERT_EQ(h->recno, 0);
	KT_ASSERT_EQ(h->view.num, h->view.den);
	KT_ASSERT_EQ(h->view.flags & SHC_V_VERT, 0);

	/* the three paragraphs, every one with its box once laid */
	n = laid(id_p, 4, 50);
	KT_ASSERT_EQ(n, 3);
	if ( n != 3 ) return;
	n = find_all(SHC_A_BACK);
	KT_ASSERT_EQ(n, 4);				/* the setting, then the paragraphs */
	if ( n != 4 ) return;
	id_set = ids[0];
	KT_ASSERT_EQ(shc_elem(rd, id_set)->kind, SHC_K_SETTING);
	KT_ASSERT_EQ(shc_elem(rd, id_set)->flags & SHC_E_BOX, 0);
	KT_ASSERT_EQ(ids[1], id_p[0]);
	KT_ASSERT_EQ(ids[3], id_p[2]);
	for ( i = 0; i < 3; i++ ) {
		e[i] = shc_elem(rd, id_p[i]);
		KT_ASSERT(e[i] != NULL);
		if ( e[i] == NULL ) return;
		tm_printf((UB *)"  paragraph %d: %d,%d - %d,%d\n", i, e[i]->box.left, e[i]->box.top,
			  e[i]->box.right, e[i]->box.bottom);
	}
	/* down the page, one after another, across its width; the long one taller */
	KT_ASSERT_EQ(e[0]->box.top, 0);
	KT_ASSERT_EQ(e[0]->box.bottom, e[1]->box.top);
	KT_ASSERT_EQ(e[1]->box.bottom, e[2]->box.top);
	KT_ASSERT_EQ(e[0]->box.left, 0);
	KT_ASSERT_EQ(e[0]->box.right, h->view.w);
	KT_ASSERT(e[1]->box.bottom - e[1]->box.top >= 2 * ( e[0]->box.bottom - e[0]->box.top ));

	/* by a point: each paragraph under its middle */
	for ( i = 0; i < 3; i++ ) {
		KT_ASSERT_EQ(find_pt(0, 40, ( e[i]->box.top + e[i]->box.bottom ) / 2), 1);
		KT_ASSERT_EQ(ids[0], id_p[i]);
	}
	KT_ASSERT_EQ(find_pt(0, 40, e[2]->box.bottom + 5), 0);	/* below the text */
	/* in the work area, scrolled to the top: the same */
	KT_ASSERT_EQ(find_pt(SHC_A_VIEW, 40 - h->view.sx, ( e[1]->box.top + e[1]->box.bottom ) / 2 - h->view.sy), 1);
	KT_ASSERT_EQ(ids[0], id_p[1]);

	/* by a region */
	KT_ASSERT_EQ(find_rect(SHC_A_OVERLAP | SHC_A_BACK, 0, e[0]->box.bottom - 2, 50, e[1]->box.top + 2), 2);
	KT_ASSERT_EQ(ids[0], id_p[0]);
	KT_ASSERT_EQ(ids[1], id_p[1]);
	KT_ASSERT_EQ(find_rect(SHC_A_OVERLAP | SHC_A_FRONT, 0, 0, 2000, 2000), 3);
	KT_ASSERT_EQ(ids[0], id_p[2]);
	KT_ASSERT_EQ(find_rect(SHC_A_INSIDE, -1, -1, 2000, e[1]->box.bottom), 2);
	KT_ASSERT_EQ(find_rect(SHC_A_INSIDE, 0, 0, 100, 100), 0);	/* none wholly in a corner */

	/* by its ID */
	k.id = id_p[1];
	KT_ASSERT_EQ(shc_find(rd, SHC_A_ID, &k, ids, IDS_MAX), 1);
	KT_ASSERT_EQ(ids[0], id_p[1]);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 0);

	/* the elements' own TAD, and the whole the same as the record written anew */
	t = text_of(id_p[0], &nt);
	KT_ASSERT(t != NULL && starts(t, "<p>") && find(t, (INT)nt, "first line", 0) >= 0);
	if ( t != NULL ) Kfree(t);
	t = text_of(id_set, &nt);
	KT_ASSERT(t != NULL && starts(t, "<text"));
	if ( t != NULL ) Kfree(t);
	all = text_of(0, &na);
	KT_ASSERT(all != NULL);
	KT_ASSERT_ER(tad_parse((CONST UB *)doc_xml, s_len(doc_xml), NULL, &d), E_OK);
	if ( all != NULL && d != NULL ) {
		(void)tad_write_mem(d, NULL, 0, &nw);
		w = (UB *)Kmalloc(nw + 1);
		KT_ASSERT(w != NULL);
		if ( w != NULL ) {
			KT_ASSERT_ER(tad_write_mem(d, w, nw + 1, &nw), E_OK);
			KT_ASSERT(same(all, na, w, nw));
			Kfree(w);
		}
	}
	if ( d != NULL ) tad_free(d);
	if ( all != NULL ) Kfree(all);
}

/* Between the other process's watching and its reading: the three paragraphs selected */
LOCAL void select_three( void *arg )
{
	CONST T_SHCELEM	*e2;
	CONST T_SHCHEAD	*h;

	(void)arg;
	h = snap_at(1);
	e2 = shc_elem(rd, id_p[2]);
	if ( h == NULL || e2 == NULL ) return;
	press_at(dwid, 60, ( e2->box.top + e2->box.bottom ) / 2 - h->view.sy, HID_MOD_LSHIFT);
}

/*
 * Another process, one that may look at other programs' windows, finds
 * the paragraphs by a point, a region, the selection and an ID, and is
 * told of the operation that selected them
 */
LOCAL void test_outside( void )
{
	static T_SHPREQ	rq;
	static T_SHPOUT	out;
	CONST T_SHCELEM	*e0, *e1;
	T_FSTAT		st;
	TS_UUID		prog;
	INT		r;

	if ( rd == NULL || id_p[2] == 0 ) KT_SKIP("no content object");
	if ( fs_stat(KT_SHCPROG, &st) < EX_OK ) KT_SKIP("no " KT_SHCPROG);
	(void)snap_at(1);
	e0 = shc_elem(rd, id_p[0]);
	e1 = shc_elem(rd, id_p[1]);
	/* the caret at the head of the first paragraph, nothing selected */
	press_at(dwid, 2, ( e0->box.top + e0->box.bottom ) / 2 - shc_head(rd)->view.sy, 0);
	tk_dly_tsk(600);
	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.watch = 1;
	rq.tmo = 5000;
	rq.text_id = id_p[1];
	rq.nq = 5;
	rq.q[0].mode = SHC_A_POINT;
	rq.q[0].key.pt.x = 40;
	rq.q[0].key.pt.y = ( e1->box.top + e1->box.bottom ) / 2;
	rq.q[1].mode = SHC_A_REGION | SHC_A_OVERLAP | SHC_A_BACK;
	rq.q[1].key.rect.left = 0;
	rq.q[1].key.rect.top = e0->box.bottom - 2;
	rq.q[1].key.rect.right = 50;
	rq.q[1].key.rect.bottom = e1->box.top + 2;
	rq.q[2].mode = SHC_A_SELECT | SHC_A_BACK;
	rq.q[3].mode = SHC_A_ID;
	rq.q[3].key.id = id_p[2];
	rq.q[4].mode = SHC_A_EVERY;
	r = kt_shc_ask(&prog, &dwin, &rq, &out, select_three, NULL, 10000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT_ER(out.open, E_OK);
	KT_ASSERT(out.notice > 0);
	KT_ASSERT_EQ(out.nseen, 1);
	KT_ASSERT(( out.seen_what[0] & SHC_W_SEL ) != 0);
	KT_ASSERT_EQ(out.head.kind, SHC_C_DOC);
	KT_ASSERT_EQ(out.n[0], 1);
	KT_ASSERT_EQ(out.id[0][0], id_p[1]);
	KT_ASSERT_EQ(out.n[1], 2);
	KT_ASSERT_EQ(out.id[1][0], id_p[0]);
	KT_ASSERT_EQ(out.id[1][1], id_p[1]);
	KT_ASSERT_EQ(out.n[2], 3);
	KT_ASSERT_EQ(out.id[2][0], id_p[0]);
	KT_ASSERT_EQ(out.id[2][2], id_p[2]);
	KT_ASSERT_EQ(out.n[3], 1);
	KT_ASSERT_EQ(out.id[3][0], id_p[2]);
	KT_ASSERT_EQ(out.n[4], 4);
	KT_ASSERT_ER(out.text, E_OK);
	KT_ASSERT(out.textlen > 5 && starts(out.text_buf, "<p>")
		  && find(out.text_buf, (INT)out.textlen, "second paragraph", 0) >= 0);
	kt_shc_prog_del(&prog);
	tk_dly_tsk(500);			/* the next press not taken for a second one */
}

LOCAL void test_select( void )
{
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e0, *e2;
	UW		s0;
	INT		n, y0, y2;

	if ( rd == NULL || id_p[2] == 0 ) KT_SKIP("no content object");
	KT_ASSERT(watch());
	h = snap_at(1);
	e0 = shc_elem(rd, id_p[0]);
	e2 = shc_elem(rd, id_p[2]);
	y0 = ( e0->box.top + e0->box.bottom ) / 2 - h->view.sy;
	y2 = ( e2->box.top + e2->box.bottom ) / 2 - h->view.sy;
	(void)notices(100, 100);
	press_at(dwid, 20, y0, 0);
	(void)notices(2000, 400);
	tk_dly_tsk(500);			/* not taken for a second press */
	h = snap_at(1);
	s0 = h->serial;
	press_at(dwid, 60, y2, HID_MOD_LSHIFT);
	n = notices(3000, 500);
	h = snap_at(s0 + 1);
	tm_printf((UB *)"  selected: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
	KT_ASSERT(n >= 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);		/* a notice for each operation */
	KT_ASSERT(( h->what & SHC_W_SEL ) != 0);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT | SHC_A_BACK, NULL, ids, IDS_MAX), 3);
	KT_ASSERT_EQ(ids[0], id_p[0]);
	KT_ASSERT_EQ(ids[2], id_p[2]);
	KT_ASSERT_EQ(h->nsel, 3);
	KT_ASSERT_EQ(shc_elem(rd, id_set)->flags & SHC_E_SEL, 0);
	tk_dly_tsk(500);
	/* a press alone: nothing selected */
	s0 = h->serial;
	press_at(dwid, 20, y0, 0);
	n = notices(3000, 500);
	h = snap_at(s0 + 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 0);
	tk_dly_tsk(500);
}

LOCAL void test_type( void )
{
	static CONST UINT letters[3] = { 0x1B, 0x1C, 0x1D };	/* x y z */
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e;
	UW		s0, ch[8], p4[4];
	INT		n, i, y1, top2;

	if ( rd == NULL || id_p[2] == 0 ) KT_SKIP("no content object");
	h = snap_at(1);
	e = shc_elem(rd, id_p[0]);
	/* the caret at the end of the first paragraph's line */
	y1 = ( e->box.top + e->box.bottom ) / 2 - h->view.sy;
	press_at(dwid, h->view.w - 8, y1, 0);
	(void)notices(2000, 400);
	tk_dly_tsk(500);
	for ( i = 0; i < 3; i++ ) {
		h = snap_at(1);
		s0 = h->serial;
		key_on(dwid, letters[i], 0);
		n = notices(3000, 400);
		h = snap_at(s0 + 1);
		tm_printf((UB *)"  typed: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
		KT_ASSERT_EQ(n, 1);				/* one operation */
		KT_ASSERT_EQ(h->serial, s0 + 1);
		KT_ASSERT(( h->what & SHC_W_CONTENT ) != 0);
		KT_ASSERT_EQ(shc_changed(rd, s0, ch, 8), 1);	/* that paragraph alone */
		KT_ASSERT_EQ(ch[0], id_p[0]);
	}
	/* typed as the input mode says: letters, or the wide ones of 全角英数 */
	KT_ASSERT(holds(id_p[0], "first linexyz") || holds(id_p[0], "first lineｘｙｚ"));
	KT_ASSERT(shc_elem(rd, id_p[1])->ser <= s0);
	KT_ASSERT(( shc_elem(rd, id_p[0])->flags & SHC_E_BOX ) != 0);

	/* Enter: the paragraph split in two, those after it a line lower */
	top2 = shc_elem(rd, id_p[2])->box.top;
	h = snap_at(1);
	s0 = h->serial;
	key_on(dwid, K_ENTER, 0);
	n = notices(3000, 500);
	h = snap_at(s0 + 1);
	tm_printf((UB *)"  split: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
	KT_ASSERT(n >= 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);
	n = laid(p4, 4, 50);
	KT_ASSERT_EQ(n, 4);
	e = shc_elem(rd, id_p[2]);
	KT_ASSERT(e != NULL && e->box.top > top2);
	KT_ASSERT_EQ(find_pt(0, 40, ( e->box.top + e->box.bottom ) / 2), 1);
	KT_ASSERT_EQ(ids[0], id_p[2]);
}

LOCAL void test_save( void )
{
	CONST T_SHCHEAD	*h;
	UB		*all, *rec;
	SZ		na = 0, nr = 0;
	UD		pos;

	if ( rd == NULL || id_p[2] == 0 ) KT_SKIP("no content object");
	pos = log_now();
	key_on(dwid, K_S, HID_MOD_LCTRL);
	KT_ASSERT(wait_for(pos, "document: saved (0)", 100, NULL, 0));
	h = snap_at(1);
	tk_dly_tsk(200);
	h = snap_at(h->serial);
	KT_ASSERT_EQ(h->saved, h->serial);
	all = text_of(0, &na);
	rec = knl_obj_record(&doc, 0, &nr);
	KT_ASSERT(all != NULL && rec != NULL);
	if ( all != NULL && rec != NULL ) KT_ASSERT(same(all, na, rec, nr));
	if ( rec != NULL ) Kfree(rec);

	/* closed: the content goes with the window; opened again, the same */
	unwatch();
	doc_close(&dwin);
	{
		INT	i;
		ER	er = E_OK;

		for ( i = 0; i < 50 && ( er = shc_snap(rd) ) >= E_OK; i++ ) tk_dly_tsk(100);
		KT_ASSERT_ER(er, E_NOEXS);
	}
	shc_close(rd);
	rd = NULL;
	dwid = doc_open(&doc, "KT中身文章", &dwin, NULL, 0);
	KT_ASSERT(dwid > 0);
	if ( dwid > 0 && shc_open(&dwin, &rd) >= E_OK ) {
		UB	*again;
		SZ	ng = 0;
		UW	p4[4];

		(void)snap_at(1);
		KT_ASSERT_EQ(laid(p4, 4, 50), 4);
		again = text_of(0, &ng);
		KT_ASSERT(again != NULL && all != NULL && same(again, ng, all, na));
		if ( again != NULL ) Kfree(again);
	}
	if ( all != NULL ) Kfree(all);
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	if ( dwid > 0 ) doc_close(&dwin);
	dwid = -1;
}

LOCAL void test_big( void )
{
	static CONST char head[] = "<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n";
	static CONST char tail[] = "</document>\n</tad>\n";
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e;
	TS_UUID		bwin;
	UW		*p = NULL, s0, ch[8];
	char		*x, line[200];
	INT		n = 0, i, bwid, np, cnt, sum, max, ksum, kmax, kcnt;
	UD		t0, t_open, t_laid, pos;

	if ( !up ) KT_SKIP("no desktop");
	x = (char *)Kmalloc(DOC_BIG * 96 + 256);
	KT_ASSERT(x != NULL);
	if ( x == NULL ) return;
	knl_memcpy(x, head, s_len(head));
	n = s_len(head);
	for ( i = 0; i < DOC_BIG; i++ ) {
		n += tm_sprintf((UB *)x + n, (UB *)"<p>\nparagraph %d of the big document, a line of text\n</p>\n", i);
	}
	knl_memcpy(x + n, tail, s_len(tail));
	n += s_len(tail);
	KT_ASSERT_ER(make("KT中身大文章", x, n, &big), E_OK);
	Kfree(x);
	big_made = TRUE;
	t0 = mono_ns();
	bwid = doc_open(&big, "KT中身大文章", &bwin, line, sizeof(line));
	t_open = mono_ns() - t0;
	KT_ASSERT(bwid > 0);
	if ( bwid <= 0 ) return;
	KT_ASSERT_ER(shc_open(&bwin, &rd), E_OK);
	if ( rd == NULL ) goto out;
	p = (UW *)Kmalloc(sizeof(UW) * DOC_BIG);
	if ( p == NULL ) goto out;
	np = laid(p, DOC_BIG, 600);
	t_laid = mono_ns() - t0;
	tm_printf((UB *)"  big document opened in %d ms (%s), every paragraph's box in %d ms\n",
		  (INT)( t_open / 1000000 ), line, (INT)( t_laid / 1000000 ));
	KT_ASSERT_EQ(np, DOC_BIG);
	if ( np != DOC_BIG ) goto out;
	/* paragraph 2000, under a point of its box */
	e = shc_elem(rd, p[2000]);
	KT_ASSERT(e != NULL && e->box.top > shc_elem(rd, p[1999])->box.top);
	KT_ASSERT_EQ(e->box.top, shc_elem(rd, p[1999])->box.bottom);
	KT_ASSERT_EQ(find_pt(0, 30, ( e->box.top + e->box.bottom ) / 2), 1);
	KT_ASSERT_EQ(ids[0], p[2000]);
	KT_ASSERT(holds(p[2000], "paragraph 2000 of"));

	/*
	 * letters typed at the head: for each, the time from the key to the
	 * content object's notice of it (the program shows the key first,
	 * then writes), and the time the program said the writing took
	 */
	KT_ASSERT(watch());
	h = snap_at(1);
	press_at(bwid, h->view.w - 8, 8, 0);
	(void)notices(2000, 400);
	tk_dly_tsk(500);
	pos = log_now();
	h = snap_at(1);
	s0 = h->serial;
	ksum = kmax = kcnt = 0;
	for ( i = 0; i < BIG_KEYS; i++ ) {
		T_WMEV	ev;
		T_OBNTM	m;
		SZ	asz = 0;
		INT	us;

		knl_memset(&ev, 0, sizeof(ev));
		ev.type = HID_EV_KEY_DOWN;
		ev.wid = bwid;
		ev.code = 0x1B;
		t0 = mono_ns();
		knl_wmobj_event(&ev);
		while ( mono_ns() - t0 < 3000000000ULL ) {
			if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) >= E_OK && asz == (SZ)sizeof(m)
			  && m.event == OB_E_CHANGE && m.recno == SHC_R_HEAD ) break;
			tk_dly_tsk(1);
		}
		us = (INT)( ( mono_ns() - t0 ) / 1000 );
		kcnt++;
		ksum += us;
		if ( us > kmax ) kmax = us;
		(void)notices(300, 200);
	}
	h = snap_at(s0 + BIG_KEYS);
	tk_dly_tsk(300);			/* the console's lines of the last key come out */
	cnt = log_nums(pos, "document: content written (0) in ", &sum, &max);
	tm_printf((UB *)"  %d paragraphs, %d keys: from the key to the notice %d us on average (most %d), the writing %d us on average (most %d, %d of them), serial %d to %d\n",
		  np, kcnt, ksum / kcnt, kmax, ( cnt > 0 ) ? sum / cnt : 0, max, cnt, (INT)s0, (INT)h->serial);
	KT_ASSERT_EQ(h->serial, s0 + BIG_KEYS);
	KT_ASSERT_EQ(shc_changed(rd, s0, ch, 8), 1);
	KT_ASSERT_EQ(ch[0], p[0]);
	KT_ASSERT(holds(p[0], "textxxxxxxxx") || holds(p[0], "textｘｘｘｘｘｘｘｘ"));
	KT_ASSERT(cnt >= BIG_KEYS);
	unwatch();
out:
	if ( p != NULL ) Kfree(p);
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	doc_close(&bwin);
}

LOCAL void test_teardown( void )
{
	unwatch();
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	if ( dwid > 0 ) doc_close(&dwin);
	dwid = -1;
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
	if ( doc_made ) (void)ob_del_obj(&doc);
	if ( big_made ) (void)ob_del_obj(&big);
	doc_made = big_made = FALSE;
	wm_update();
}

EXPORT void ktest_shcdoc( void )
{
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_setup);
	KT_RUN(test_read);
	KT_RUN(test_outside);
	KT_RUN(test_select);
	KT_RUN(test_type);
	KT_RUN(test_save);
	KT_RUN(test_big);
	KT_RUN(test_teardown);
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}
