/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_shcreq.c
 *	Another process asking 基本図形編集, 基本文章編集 and 基本表計算 to change the
 *	content of their windows (docs/design/10-display.md 10.11.3,
 *	ts/shc.h SHC_Q_*). Group shrq (KTONLY=shrq).
 *
 *	The desktop is started and a figure and a document are opened with
 *	their programs running as processes. For each, /boot/SHCPROG.ELF,
 *	allowed to look at other programs' windows, opens the content and
 *	its queue of requests and asks in turn: an element put in at the
 *	end, an attribute of it set, it selected, another element replaced,
 *	a delete under a serial that has moved on (E_CTX), the same delete
 *	under none, again (E_NOEXS: the ID names nothing now), 取消, xmlTAD
 *	with a link (E_NOSPT) and with no element (E_PAR). Each that was
 *	done is an operation whose header says the asking process and the
 *	serial the answer gives; the content the test reads after holds
 *	what was put in, set and replaced, and the element deleted is back.
 *	The queue opened by its UUID is written to by that program and not
 *	read; a program without the leave opens it neither way. A request
 *	made once the program let the content go (its window closed,
 *	SHC_W_END) is answered E_NOEXS.
 *
 *	A document is then asked under SHC_QF_ELEM, which looks at the one
 *	element named, and to select characters within a paragraph
 *	(SHC_QS_RANGE, said back as the header's selfrom and selto); and
 *	基本表計算 is asked of its cells.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/wm.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/tad.h>
#include <ts/shc.h>
#include <ts/fs.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "ktest_shc.h"

#define LOG_MAX		( 128 * 1024 )
#define IDS_MAX		64

LOCAL UB	*logb;
LOCAL BOOL	desk;
LOCAL BOOL	up;
LOCAL UW	ids[IDS_MAX];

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

LOCAL CONST char doc_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n"
	"<text lang=\"0\" bpat=\"0\"/>\n"
	"<p>\nfirst line\n</p>\n"
	"<p>\nsecond line\n</p>\n"
	"<p>\nthird line\n</p>\n"
	"</document>\n</tad>\n";

/* What each program is asked: the xmlTAD and the attribute differ, the steps are the same */
typedef struct {
	CONST char	*app;		/* applist name */
	CONST char	*who;		/* what its lines begin with */
	CONST char	*xml;
	CONST char	*added;		/* put in at the end */
	CONST char	*attr;		/* name, a nought, value */
	INT		attrlen;
	CONST char	*attr_seen;	/* as the element is written after */
	CONST char	*replaced;	/* in place of the third element */
	CONST char	*linked;	/* a link beside something else: not taken (a link alone is) */
	CONST char	*kept;		/* what the element deleted and taken back says */
	CONST char	*gone;		/* what the one replaced said */
	CONST char	*added_seen;
	CONST char	*replaced_seen;
} T_KTAPP;

LOCAL CONST T_KTAPP fig_app = {
	"basic-figure-editor", "figure", fig_xml,
	"<rect left=\"400\" top=\"300\" right=\"440\" bottom=\"340\" lineWidth=\"1\" strokeColor=\"#000000\"/>",
	"left\000410", 8, "left=\"410\"",
	"<ellipse cx=\"150\" cy=\"200\" rx=\"40\" ry=\"30\" lineWidth=\"1\" strokeColor=\"#000000\"/>",
	"<group left=\"400\" top=\"300\" right=\"440\" bottom=\"340\">"
	"<rect left=\"400\" top=\"300\" right=\"440\" bottom=\"340\" lineWidth=\"1\" strokeColor=\"#000000\"/>"
	"<link id=\"00000000-0000-0000-0000-000000000000\"/></group>",
	"left=\"20\" top=\"20\" right=\"120\" bottom=\"80\"",
	"cx=\"100\"", "top=\"300\"", "cx=\"150\""
};

LOCAL CONST T_KTAPP doc_app = {
	"basic-text-editor", "document", doc_xml,
	"<p>\nadded by another\n</p>",
	"kt\0001", 4, "kt=\"1\"",
	"<p>\nreplaced line\n</p>",
	"<p>\nbeside a link <link id=\"00000000-0000-0000-0000-000000000000\"/></p>",
	"first line",
	"third line", "added by another", "replaced line"
};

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

/* ---------------------------------------------------------------- objects and windows */

LOCAL ER make( CONST T_KTAPP *a, CONST char *name, TS_UUID *u )
{
	char	json[320];
	T_OBCRE	c;
	TS_UUID	cab0;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\",\"applist\":{\"%s\":{\"name\":\"x\",\"defaultOpen\":true}},"
		   "\"window\":{\"pos\":{\"x\":300,\"y\":100},\"width\":480,\"height\":360}}", name, a->app);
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
	if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, a->xml, s_len(a->xml), &asz);
	ob_cls_obj(k);
	return er;
}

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

/* Opened with its program and its window found: the window's number, -1 none */
LOCAL INT app_open( CONST T_KTAPP *a, CONST TS_UUID *u, CONST char *name, TS_UUID *win )
{
	char	w[96];
	UD	pos = log_now();
	INT	wid = -1, i;

	if ( ask_open(u) < E_OK ) return -1;
	tm_sprintf((UB *)w, (UB *)"%s: opened %s ", a->who, name);
	if ( !wait_for(pos, w, 300) ) return -1;
	tm_sprintf((UB *)w, (UB *)"%s: content object shown", a->who);
	if ( !wait_for(pos, w, 50) ) return -1;
	for ( i = 0; i < 30 && wid <= 0; i++ ) {
		wid = window_showing(u, win);
		if ( wid <= 0 ) tk_dly_tsk(100);
	}
	return wid;
}

typedef struct {
	CONST T_KTAPP	*a;
	TS_UUID		win;
} T_KTCLOSE;

LOCAL void app_close( void *arg )
{
	T_KTCLOSE	*c = (T_KTCLOSE *)arg;
	char		w[64];
	UD		pos = log_now();

	(void)ob_del_obj(&c->win);
	tm_sprintf((UB *)w, (UB *)"%s: closed", c->a->who);
	(void)wait_for(pos, w, 100);
}

/* The content as one document, in memory of its own ending in 0; NULL none */
LOCAL UB *text_of( T_SHCRD *rd, SZ *p_len )
{
	SZ	need = 0;
	UB	*b;

	*p_len = 0;
	(void)shc_snap(rd);
	if ( shc_text(rd, 0, NULL, 0, &need) < E_OK && need <= 0 ) return NULL;
	b = (UB *)Kmalloc(need + 1);
	if ( b == NULL ) return NULL;
	if ( shc_text(rd, 0, b, need + 1, p_len) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	b[*p_len] = 0;
	return b;
}

LOCAL void req( T_SHPREQ *rq, UINT op, UINT flags, UW id, UW value, CONST char *data, INT len )
{
	T_SHPR	*r = &rq->r[rq->nreq++];

	r->op = op;
	r->flags = flags;
	r->id = id;
	r->value = value;
	r->len = ( data != NULL ) ? (UINT)( ( len >= 0 ) ? len : s_len(data) ) : 0;
	if ( r->len > SHP_RDATA ) r->len = SHP_RDATA;
	if ( data != NULL ) knl_memcpy(r->data, data, (INT)r->len);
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
		up = desk = wait_for(pos, "TessronOS desktop: start", 100);
		for ( i = 0; up && i < 50 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
		/* the windows the start opens by itself come up in front of what is opened before them */
		if ( up ) KT_ASSERT(kt_desk_settled());
	}
	KT_ASSERT(up);
}

/*
 * One program asked every kind of request by a process allowed to, and
 * asked again by one not allowed to, and after its window closed
 */
LOCAL void asked( CONST T_KTAPP *a, CONST char *name, CONST char *name2 )
{
	static T_SHPREQ	rq;
	static T_SHPOUT	out;
	CONST T_SHCHEAD	*h;
	T_KTCLOSE	cl;
	TS_UUID		obj, obj2, win, prog, noprog, reqq;
	T_SHCRD		*rd = NULL;
	T_FSTAT		st;
	UW		first, third, s0;
	UB		*all;
	SZ		na = 0;
	INT		wid, n, r, i, nall;
	BOOL		made = FALSE, made2 = FALSE, pmade = FALSE;

	if ( !up ) KT_SKIP("no desktop");
	if ( fs_stat(KT_SHCPROG, &st) < EX_OK ) KT_SKIP("no " KT_SHCPROG);
	KT_ASSERT_ER(make(a, name, &obj), E_OK);
	made = TRUE;
	wid = app_open(a, &obj, name, &win);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto out;
	KT_ASSERT_ER(shc_open(&win, &rd), E_OK);
	if ( rd == NULL ) goto out;
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	h = shc_head(rd);
	KT_ASSERT(h != NULL);
	if ( h == NULL ) goto out;
	reqq = h->reqq;
	for ( i = 0; i < (INT)sizeof(reqq) && ((UB *)&reqq)[i] == 0; i++ ) ;
	KT_ASSERT(i < (INT)sizeof(reqq));		/* the program takes requests */
	s0 = h->serial;
	nall = shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, IDS_MAX);
	KT_ASSERT(nall >= 3);
	if ( nall < 3 ) goto out;
	first = ids[nall - 3];
	third = ids[nall - 1];

	/* allowed: every kind asked in turn */
	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	pmade = TRUE;
	knl_memset(&rq, 0, sizeof(rq));
	rq.tmo = 5000;
	rq.text_id = SHP_NOTEXT;
	rq.rawq = reqq;
	req(&rq, SHC_Q_INSERT, SHP_F_SER_NOW, SHC_END_AT, 0, a->added, -1);		/* 0 */
	req(&rq, SHC_Q_ATTR, SHP_F_SER_NOW | SHP_F_ID_ANS, 0, 0, a->attr, a->attrlen);	/* 1 */
	req(&rq, SHC_Q_SELECT, 0, 0, SHC_QS_ONLY, NULL, 0);				/* 2 */
	rq.r[2].flags = SHP_F_ID_ANS;
	req(&rq, SHC_Q_REPLACE, SHP_F_SER_NOW, third, 0, a->replaced, -1);		/* 3 */
	req(&rq, SHC_Q_DELETE, SHP_F_SER_OLD, first, 0, NULL, 0);			/* 4 */
	req(&rq, SHC_Q_DELETE, 0, first, 0, NULL, 0);					/* 5 */
	req(&rq, SHC_Q_DELETE, 0, first, 0, NULL, 0);					/* 6 */
	req(&rq, SHC_Q_UNDO, SHP_F_SER_NOW, 0, 0, NULL, 0);				/* 7 */
	req(&rq, SHC_Q_INSERT, 0, SHC_END_AT, 0, a->linked, -1);			/* 8 */
	req(&rq, SHC_Q_INSERT, 0, SHC_END_AT, 0, "no element here", -1);		/* 9 */
	r = kt_shc_ask(&prog, &win, &rq, &out, NULL, NULL, 20000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT_ER(out.open, E_OK);
	KT_ASSERT_ER(out.rqopen, E_OK);
	KT_ASSERT_ER(out.raw_w, E_OK);
	KT_ASSERT_ER(out.raw_r, E_OACV);		/* the requests are the program's to read */
	for ( i = 0; i < (INT)rq.nreq; i++ ) {
		tm_printf((UB *)"  %s request %d: er %d id %08x serial %u, header %u by %d (asker %d)\n", a->who, i,
			  out.ans[i].er, out.ans[i].id, out.ans[i].serial, out.ser[i], out.by[i], out.pid);
	}
	KT_ASSERT_ER(out.ans[0].er, E_OK);
	KT_ASSERT(out.ans[0].id != 0);
	KT_ASSERT_ER(out.ans[1].er, E_OK);
	KT_ASSERT_ER(out.ans[2].er, E_OK);
	KT_ASSERT_ER(out.ans[3].er, E_OK);
	KT_ASSERT(out.ans[3].id != 0 && out.ans[3].id != third);
	KT_ASSERT_ER(out.ans[4].er, E_CTX);
	KT_ASSERT_EQ(out.ans[4].serial, 0);
	KT_ASSERT_ER(out.ans[5].er, E_OK);
	KT_ASSERT_ER(out.ans[6].er, E_NOEXS);
	KT_ASSERT_ER(out.ans[7].er, E_OK);
	KT_ASSERT_ER(out.ans[8].er, E_NOSPT);
	KT_ASSERT_ER(out.ans[9].er, E_PAR);
	/* each done: an operation of its own, the asker's, the one the header has after it */
	for ( i = 0; i <= 7; i++ ) {
		if ( out.ans[i].er != E_OK ) continue;
		KT_ASSERT(out.ans[i].serial > s0);
		KT_ASSERT_EQ(out.ans[i].by, out.pid);
		KT_ASSERT_EQ(out.ser[i], out.ans[i].serial);
		KT_ASSERT_EQ(out.by[i], out.pid);
		if ( i > 0 && out.ans[i - 1].serial != 0 ) KT_ASSERT(out.ans[i].serial > out.ans[i - 1].serial);
	}
	/* what the content holds now: what was put in, set, replaced, and the element deleted back */
	all = text_of(rd, &na);
	KT_ASSERT(all != NULL);
	if ( all != NULL ) {
		KT_ASSERT(find(all, (INT)na, a->added_seen, 0) >= 0);
		KT_ASSERT(find(all, (INT)na, a->attr_seen, 0) >= 0);
		KT_ASSERT(find(all, (INT)na, a->replaced_seen, 0) >= 0);
		KT_ASSERT(find(all, (INT)na, a->gone, 0) < 0);
		KT_ASSERT(find(all, (INT)na, a->kept, 0) >= 0);
		KT_ASSERT(find(all, (INT)na, "<link", 0) < 0);
		Kfree(all);
	}
	n = shc_find(rd, SHC_A_EVERY, NULL, ids, IDS_MAX);
	KT_ASSERT_EQ(n, nall + 1);

	/* not allowed: the queue is opened neither way */
	KT_ASSERT_ER(kt_shc_prog("\"kind\":\"app\"", &noprog), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.tmo = 3000;
	rq.text_id = SHP_NOTEXT;
	rq.rawq = reqq;
	req(&rq, SHC_Q_INSERT, 0, SHC_END_AT, 0, a->added, -1);
	r = kt_shc_ask(&noprog, &win, &rq, &out, NULL, NULL, 10000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT(out.open < E_OK);
	KT_ASSERT_ER(out.raw_w, E_OACV);
	KT_ASSERT_ER(out.raw_r, E_OACV);
	kt_shc_prog_del(&noprog);

	/* the window closed while the asker holds the queue: what it asks then is E_NOEXS */
	KT_ASSERT_ER(make(a, name2, &obj2), E_OK);
	made2 = TRUE;
	cl.a = a;
	wid = app_open(a, &obj2, name2, &cl.win);
	KT_ASSERT(wid > 0);
	if ( wid > 0 ) {
		knl_memset(&rq, 0, sizeof(rq));
		rq.tmo = 5000;
		rq.text_id = SHP_NOTEXT;
		rq.wait_end = 1;
		req(&rq, SHC_Q_INSERT, 0, SHC_END_AT, 0, a->added, -1);
		r = kt_shc_ask(&prog, &cl.win, &rq, &out, app_close, &cl, 20000);
		KT_ASSERT_EQ(r, 0);
		KT_ASSERT_ER(out.rqopen, E_OK);
		KT_ASSERT_ER(out.ended, E_NOEXS);
		KT_ASSERT_ER(out.ans[0].er, E_NOEXS);
	}

out:
	if ( pmade ) kt_shc_prog_del(&prog);
	if ( rd != NULL ) shc_close(rd);
	cl.a = a;
	if ( made && window_showing(&obj, &cl.win) > 0 ) app_close(&cl);
	if ( made ) (void)ob_del_obj(&obj);
	if ( made2 ) (void)ob_del_obj(&obj2);
}

LOCAL void test_fig( void )
{
	asked(&fig_app, "KT依頼図形", "KT依頼図形2");
}

LOCAL void test_doc( void )
{
	asked(&doc_app, "KT依頼文章", "KT依頼文章2");
}

/* ---------------------------------------------------------------- elements looked at alone, a range of characters */

/*
 * The document asked with SHC_QF_ELEM: a paragraph that did not change
 * since the serial given is replaced although another one did meanwhile,
 * the one that did is refused (E_CTX), 取消 under it is no request
 * (E_PAR); and the characters "second" of the second paragraph
 * selected, which the header says back as selfrom and selto
 */
LOCAL void test_doc_elem( void )
{
	static T_SHPREQ	rq;
	static T_SHPOUT	out;
	CONST T_SHCHEAD	*h;
	T_KTCLOSE	cl;
	TS_UUID		obj, win, prog;
	T_SHCRD		*rd = NULL;
	T_SHCQSEL	qs;
	T_FSTAT		st;
	UW		first, second, third;
	INT		wid, r, i, nall;
	BOOL		made = FALSE, pmade = FALSE;

	if ( !up ) KT_SKIP("no desktop");
	if ( fs_stat(KT_SHCPROG, &st) < EX_OK ) KT_SKIP("no " KT_SHCPROG);
	KT_ASSERT_ER(make(&doc_app, "KT依頼文章3", &obj), E_OK);
	made = TRUE;
	wid = app_open(&doc_app, &obj, "KT依頼文章3", &win);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto out;
	KT_ASSERT_ER(shc_open(&win, &rd), E_OK);
	if ( rd == NULL ) goto out;
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	h = shc_head(rd);
	if ( h == NULL ) goto out;
	nall = shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, IDS_MAX);
	KT_ASSERT(nall >= 3);
	if ( nall < 3 ) goto out;
	first = ids[nall - 3];
	second = ids[nall - 2];
	third = ids[nall - 1];

	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	pmade = TRUE;
	knl_memset(&rq, 0, sizeof(rq));
	rq.tmo = 5000;
	rq.text_id = SHP_NOTEXT;
	rq.nq = 1;
	rq.q[0].mode = SHC_A_SELECT;
	req(&rq, SHC_Q_ATTR, SHP_F_SER_NOW, third, 0, "kt\0001", 4);				/* 0 */
	req(&rq, SHC_Q_REPLACE, SHP_F_ELEM | SHP_F_SER_FIRST, first, 0, "<p>\nfirst again\n</p>", -1);	/* 1 */
	req(&rq, SHC_Q_ATTR, SHP_F_ELEM | SHP_F_SER_FIRST, third, 0, "kt\0002", 4);		/* 2 */
	req(&rq, SHC_Q_UNDO, SHP_F_ELEM | SHP_F_SER_NOW, 0, 0, NULL, 0);			/* 3 */
	knl_memset(&qs, 0, sizeof(qs));
	qs.from = 1;		/* after the newline the paragraph is written with */
	qs.end = 7;
	req(&rq, SHC_Q_SELECT, 0, second, SHC_QS_RANGE, (CONST char *)&qs, sizeof(qs));		/* 4 */
	r = kt_shc_ask(&prog, &win, &rq, &out, NULL, NULL, 20000);
	KT_ASSERT_EQ(r, 0);
	for ( i = 0; i < (INT)rq.nreq; i++ ) {
		tm_printf((UB *)"  document request %d: er %d id %08x serial %u\n", i, out.ans[i].er, out.ans[i].id,
			  out.ans[i].serial);
	}
	KT_ASSERT_ER(out.ans[0].er, E_OK);
	KT_ASSERT_ER(out.ans[1].er, E_OK);		/* the header moved on, the paragraph did not */
	KT_ASSERT(out.ans[1].id != 0 && out.ans[1].id != first);
	KT_ASSERT_ER(out.ans[2].er, E_CTX);		/* that paragraph did */
	KT_ASSERT_ER(out.ans[3].er, E_PAR);
	KT_ASSERT_ER(out.ans[4].er, E_OK);
	KT_ASSERT_EQ(out.head.nsel, 1);
	KT_ASSERT_EQ(out.head.selfrom, 1);
	KT_ASSERT_EQ(out.head.selto, 7);
	KT_ASSERT_EQ(out.n[0], 1);
	KT_ASSERT_EQ(out.id[0][0], second);
	KT_ASSERT_EQ(out.by[4], out.pid);

out:
	if ( pmade ) kt_shc_prog_del(&prog);
	if ( rd != NULL ) shc_close(rd);
	cl.a = &doc_app;
	if ( made && window_showing(&obj, &cl.win) > 0 ) app_close(&cl);
	if ( made ) (void)ob_del_obj(&obj);
}

/* ---------------------------------------------------------------- 基本表計算 */

LOCAL CONST char calc_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n"
	"<p><calcPos cell=\"A1\"/>1\t<calcPos cell=\"B1\"/>2\t<calcPos cell=\"C1\"/>=A1+B1</p>\n"
	"<p><calcPos cell=\"A2\"/>x</p>\n"
	"</document>\n</tad>\n";

LOCAL CONST T_KTAPP calc_app = {
	"basic-calc-editor", "calc", calc_xml,
	NULL, NULL, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL
};

/* The cell element of col, row: 0 none */
LOCAL UW calc_cell( T_SHCRD *rd, INT col, INT row )
{
	INT	n = shc_find(rd, SHC_A_EVERY, NULL, ids, IDS_MAX), i;

	for ( i = 0; i < n && i < IDS_MAX; i++ ) {
		CONST T_SHCELEM	*e = shc_elem(rd, ids[i]);

		if ( e != NULL && e->kind == SHC_K_CELL && e->aux[0] == (UW)col && e->aux[1] == (UW)row ) return ids[i];
	}
	return 0;
}

/* Whether element id's piece is w, or (whole FALSE) holds it */
LOCAL BOOL calc_piece( T_SHCRD *rd, UW id, CONST char *w, BOOL whole )
{
	static UB	b[512];
	SZ		n = 0;
	BOOL		ok;

	if ( shc_text(rd, id, b, sizeof(b) - 1, &n) < E_OK ) return FALSE;
	b[n] = 0;
	ok = whole ? (BOOL)( n == s_len(w) && find(b, (INT)n, w, 0) == 0 ) : (BOOL)( find(b, (INT)n, w, 0) >= 0 );
	if ( !ok ) tm_printf((UB *)"  element %x is \"%s\", not \"%s\"\n", (UINT)id, b, w);
	return ok;
}

/*
 * 基本表計算 asked of its cells: B1's words set, A2's piece replaced
 * (bold now), A1:B2 selected, C1 deleted under a serial moved on
 * (E_CTX), A1 deleted under SHC_QF_ELEM and the serial before any
 * request (done: A1 had not changed), B1 under the same (E_CTX: it had),
 * 取消 (A1 back), 取消 under SHC_QF_ELEM (E_PAR), and what a sheet does
 * not take: SHC_Q_INSERT, a piece with a link, an attribute but "text"
 */
LOCAL void test_calc( void )
{
	static T_SHPREQ	rq;
	static T_SHPOUT	out;
	CONST T_SHCHEAD	*h = NULL;
	T_KTCLOSE	cl;
	TS_UUID		obj, win, prog, reqq;
	T_SHCRD		*rd = NULL;
	T_SHCQSEL	qs;
	T_FSTAT		st;
	UW		a1, b1, c1, a2, b2, s0;
	UD		pos;
	INT		wid = -1, r, i;
	BOOL		made = FALSE, pmade = FALSE;

	if ( !up ) KT_SKIP("no desktop");
	if ( fs_stat(KT_SHCPROG, &st) < EX_OK ) KT_SKIP("no " KT_SHCPROG);
	KT_ASSERT_ER(make(&calc_app, "KT依頼表", &obj), E_OK);
	made = TRUE;
	pos = log_now();
	KT_ASSERT_ER(ask_open(&obj), E_OK);
	if ( wait_for(pos, "calc: ready KT依頼表", 600) ) {
		for ( i = 0; i < 30 && wid <= 0; i++ ) {
			wid = window_showing(&obj, &win);
			if ( wid <= 0 ) tk_dly_tsk(100);
		}
	}
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto out;
	KT_ASSERT_ER(shc_open(&win, &rd), E_OK);
	if ( rd == NULL ) goto out;
	for ( i = 0; i < 100; i++ ) {
		if ( shc_snap(rd) >= E_OK && ( h = shc_head(rd) ) != NULL && h->nelem > 0 && calc_cell(rd, 2, 2) != 0 ) break;
		tk_dly_tsk(50);
	}
	KT_ASSERT(h != NULL);
	if ( h == NULL ) goto out;
	reqq = h->reqq;
	for ( i = 0; i < (INT)sizeof(reqq) && ((UB *)&reqq)[i] == 0; i++ ) ;
	KT_ASSERT(i < (INT)sizeof(reqq));		/* the sheet takes requests */
	s0 = h->serial;
	a1 = calc_cell(rd, 1, 1);
	b1 = calc_cell(rd, 2, 1);
	c1 = calc_cell(rd, 3, 1);
	a2 = calc_cell(rd, 1, 2);
	b2 = calc_cell(rd, 2, 2);
	KT_ASSERT(a1 != 0 && b1 != 0 && c1 != 0 && a2 != 0 && b2 != 0);
	if ( a1 == 0 || b1 == 0 || c1 == 0 || a2 == 0 || b2 == 0 ) goto out;

	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	pmade = TRUE;
	knl_memset(&rq, 0, sizeof(rq));
	rq.tmo = 8000;
	rq.text_id = SHP_NOTEXT;
	rq.nq = 1;
	rq.q[0].mode = SHC_A_SELECT;
	req(&rq, SHC_Q_ATTR, SHP_F_SER_NOW, b1, 0, "text\0005", 6);					/* 0 */
	req(&rq, SHC_Q_REPLACE, SHP_F_SER_NOW, a2, 0, "<calcPos cell=\"A2\"/><bold>y</bold>", -1);	/* 1 */
	knl_memset(&qs, 0, sizeof(qs));
	qs.to = b2;
	req(&rq, SHC_Q_SELECT, 0, a1, SHC_QS_RANGE, (CONST char *)&qs, sizeof(qs));			/* 2 */
	req(&rq, SHC_Q_DELETE, SHP_F_SER_OLD, c1, 0, NULL, 0);						/* 3 */
	req(&rq, SHC_Q_DELETE, SHP_F_ELEM | SHP_F_SER_FIRST, a1, 0, NULL, 0);				/* 4 */
	req(&rq, SHC_Q_ATTR, SHP_F_ELEM | SHP_F_SER_FIRST, b1, 0, "text\0006", 6);			/* 5 */
	req(&rq, SHC_Q_UNDO, 0, 0, 0, NULL, 0);								/* 6 */
	req(&rq, SHC_Q_UNDO, SHP_F_ELEM | SHP_F_SER_NOW, 0, 0, NULL, 0);				/* 7 */
	req(&rq, SHC_Q_INSERT, 0, SHC_END_AT, 0, "<calcPos cell=\"D1\"/>9", -1);			/* 8 */
	req(&rq, SHC_Q_REPLACE, 0, a2, 0, "<calcPos cell=\"A2\"/><link id=\"00000000-0000-0000-0000-000000000000\"/>", -1);	/* 9 */
	req(&rq, SHC_Q_ATTR, 0, b1, 0, "colour\000x", 8);						/* 10 */
	r = kt_shc_ask(&prog, &win, &rq, &out, NULL, NULL, 30000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT_ER(out.rqopen, E_OK);
	for ( i = 0; i < (INT)rq.nreq; i++ ) {
		tm_printf((UB *)"  calc request %d: er %d id %08x serial %u, header %u by %d (asker %d)\n", i,
			  out.ans[i].er, out.ans[i].id, out.ans[i].serial, out.ser[i], out.by[i], out.pid);
	}
	KT_ASSERT_ER(out.ans[0].er, E_OK);
	KT_ASSERT_ER(out.ans[1].er, E_OK);
	KT_ASSERT_EQ(out.ans[1].id, a2);		/* a cell keeps its element */
	KT_ASSERT_ER(out.ans[2].er, E_OK);
	KT_ASSERT_ER(out.ans[3].er, E_CTX);
	KT_ASSERT_ER(out.ans[4].er, E_OK);
	KT_ASSERT_ER(out.ans[5].er, E_CTX);
	KT_ASSERT_ER(out.ans[6].er, E_OK);
	KT_ASSERT_ER(out.ans[7].er, E_PAR);
	KT_ASSERT_ER(out.ans[8].er, E_NOSPT);
	KT_ASSERT_ER(out.ans[9].er, E_NOSPT);
	KT_ASSERT_ER(out.ans[10].er, E_NOSPT);
	for ( i = 0; i <= 6; i++ ) {
		if ( out.ans[i].er != E_OK ) continue;
		KT_ASSERT(out.ans[i].serial > s0);
		KT_ASSERT_EQ(out.ser[i], out.ans[i].serial);
		KT_ASSERT_EQ(out.by[i], out.pid);
	}
	KT_ASSERT_EQ(out.n[0], 4);			/* A1:B2 */
	(void)shc_snap(rd);
	KT_ASSERT(calc_piece(rd, b1, "\t<calcPos cell=\"B1\"/>5", TRUE));
	KT_ASSERT(calc_piece(rd, a2, "<bold>y</bold>", FALSE));
	KT_ASSERT(calc_piece(rd, a1, "<calcPos cell=\"A1\"/>1", TRUE));	/* deleted, and taken back */
	KT_ASSERT(calc_piece(rd, c1, "=A1+B1", FALSE));

out:
	if ( pmade ) kt_shc_prog_del(&prog);
	if ( rd != NULL ) shc_close(rd);
	cl.a = &calc_app;
	if ( made && window_showing(&obj, &cl.win) > 0 ) app_close(&cl);
	if ( made ) (void)ob_del_obj(&obj);
}

LOCAL void test_teardown( void )
{
	if ( desk ) {
		dt_quit();
		desk = FALSE;
	}
	up = FALSE;
	wm_update();
}

EXPORT void ktest_shrq( void )
{
	tm_printf((UB *)"\n=== requests to the content (ts/shc.h SHC_Q_*) ===\n");
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_setup);
	KT_RUN(test_fig);
	KT_RUN(test_doc);
	KT_RUN(test_doc_elem);
	KT_RUN(test_calc);
	KT_RUN(test_teardown);
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}
