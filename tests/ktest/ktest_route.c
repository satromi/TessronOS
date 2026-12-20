/*
 *----------------------------------------------------------------------
 *    TessronOS
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_route.c
 *	お回し (docs/design/11-desktop.md 11.35.4): routes made here as
 *	objects of the person's, taken on by the route manager (tacl
 *	--manager), what they came to read back from their records.
 *	- steps: a wait for two seconds, a move of the paper from one box to
 *	  another, a branch on how the move went that passes over a step, a
 *	  link put in a third box; record 2 says each step's state, and the
 *	  paper, a text, carries the route's card named 回覧済み.
 *	- again: the manager ended while a wait is under way and started
 *	  again; the route goes on from that step, begun a second time, and
 *	  the step before it is not taken again.
 *	- script: a script's function run by `tacl --step`; what it returned
 *	  is the step's result.
 *	- part: waits for a part of another program's window ("ktstick" of
 *	  tests/uprog/svcprog.c SP_STICK, its switch "turn"): one until it
 *	  holds 1, one until it changes; the test pushes the switch as a
 *	  script would (lib/libtacl), and each wait ends with the value.
 *	- other: a person step put to a second user: the leave it gives lets
 *	  them write record 4 (their answer) and no record of the route's
 *	  own (0 to 3), which the person's manager takes the answer from.
 *	- migrate: a route of before R1.600 (no pins) found running is
 *	  stopped where it is, its log kept and the reason written; started
 *	  again with its pins it goes on from the step it stopped at.
 *	- copied: a route whose pins were made for another route (a copy)
 *	  is stopped.
 *	- cut: the manager ended at times spread over waits and moves, again
 *	  and again; record 2 stays whole and the paper in a box, and the
 *	  route ends with the paper in the last box alone.
 *	The routes are pinned as 〈始める〉 pins them (route.h): the hashes of
 *	records 0 and 1, of each script, sealed with the person's key.
 *	Skipped when the program object has no executable (CMD_TACL=0).
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include <ts/json.h>
#include <ts/wm.h>
#include <ts/tacl.h>
#include <ts/shc.h>
#include <ts/hid.h>
#include <ts/dtreq.h>
#include <ts/sysdef.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/tacl/tacl_ids.h"

#define SAID_TRIES	600		/* tenths of a second a line of the manager is waited for */
#define SCRIPT_TRIES	3000		/* and a script's step, V8 read in and started under TCG */
#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_STICK	71		/* as tests/uprog/svcprog.c */

#ifdef _X64_
#define RT_ARCH		"x86_64"
#else
#define RT_ARCH		"aarch64"
#endif

LOCAL BOOL	rt_have = FALSE;
LOCAL TS_UUID	rt_prog;
LOCAL TS_UUID	rt_list;
LOCAL BOOL	rt_listed = FALSE;
LOCAL BOOL	rt_list_own = FALSE;	/* rt_list is the person's own list, found in USERS: kept at the end */
LOCAL ID	rt_mgr = 0;

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* Where w first stands in t: -1 nowhere */
LOCAL INT find_at( CONST UB *t, INT len, CONST char *w )
{
	INT	i, k, n = s_len(w);

	for ( i = 0; i + n <= len; i++ ) {
		for ( k = 0; k < n && t[i + k] == (UB)w[k]; k++ ) ;
		if ( k == n ) return i;
	}
	return -1;
}

LOCAL BOOL has( CONST UB *t, INT len, CONST char *w )
{
	return (BOOL)( find_at(t, len, w) >= 0 );
}

LOCAL UB	rt_said[64 * 1024];

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, rt_said, (INT)sizeof(rt_said)) > 0 ) ;
	return pos;
}

LOCAL BOOL said_since( UD pos, CONST char *w, INT tries )
{
	INT	t, n = 0, k;

	for ( t = 0; t < tries; t++ ) {
		while ( n < (INT)sizeof(rt_said) - 1
		     && ( k = tm_log_read(&pos, rt_said + n, (INT)sizeof(rt_said) - 1 - n) ) > 0 ) n += k;
		rt_said[n] = 0;
		if ( has(rt_said, n, w) ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* An object of the person's (the manager acts for them), with its records */
LOCAL ER make_mode( CONST char *json, CONST char *const *recs, CONST UINT *rts, INT n, UINT mode, TS_UUID *u )
{
	T_OBCRE	c;
	T_OBPRT	prt;
	INT	recno = -1, i;
	SZ	asz = 0;
	ID	key;
	ER	er;

	knl_memset(&prt, 0, sizeof(prt));
	prt.owner = *kt_person();
	prt.group = ob_group_users;
	prt.mode = mode;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	c.prt = &prt;
	er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	key = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( key <= 0 ) return (ER)key;
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		er = ob_apd_rec(key, rts[i], 0, &recno);
		if ( er >= E_OK && recs[i] != NULL ) er = ob_wri_rec(key, recno, 0, recs[i], s_len(recs[i]), &asz);
	}
	ob_cls_obj(key);
	return er;
}

LOCAL ER make_obj( CONST char *json, CONST char *const *recs, CONST UINT *rts, INT n, TS_UUID *u )
{
	return make_mode(json, recs, rts, n, 0644, u);
}

LOCAL UB	rt_x0[2048], rt_x1[2048];

/* A link to u in an xmlTAD text, at the end of out */
LOCAL void link_to( UB *out, CONST TS_UUID *u, INT top )
{
	char	t[40], v[40];
	TS_UUID	vid;

	(void)ts_uuid_to_str(u, t, sizeof(t));
	(void)ts_gen_uuid(&vid);
	(void)ts_uuid_to_str(&vid, v, sizeof(v));
	tm_sprintf(out + s_len((CONST char *)out), (UB *)"<link id=\"%s_0.xtad\" vobjid=\"%s\" vobjleft=\"8\" vobjtop=\"%d\" "
		   "vobjright=\"120\" vobjbottom=\"%d\" height=\"19\"/>", t, v, top, top + 19);
}

LOCAL ER make_box( CONST char *name, TS_UUID *u )
{
	static CONST UINT	rts[] = { OB_RT_TAD };
	CONST char		*recs[1];
	char			j[160];

	tm_sprintf((UB *)j, (UB *)"{\"name\":\"%s\",\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\","
		   "\"defaultOpen\":true}}}", name);
	recs[0] = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n</figure></tad>";
	return make_obj(j, recs, rts, 1, u);
}

LOCAL ER make_paper( TS_UUID *u )
{
	static CONST UINT	rts[] = { OB_RT_TAD };
	CONST char		*recs[1];

	recs[0] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document>\n<p>kt月報</p>\n</document></tad>";
	return make_obj("{\"name\":\"kt月報\",\"applist\":{\"basic-text-editor\":{\"name\":\"基本文章編集\","
			"\"defaultOpen\":true}}}", recs, rts, 1, u);
}

/* n bytes in hex into out (2n + 1 bytes) */
LOCAL void hexn( CONST UB *d, INT n, char *out )
{
	static CONST char	hx[] = "0123456789abcdef";
	INT			i;

	for ( i = 0; i < n; i++ ) {
		out[i * 2] = hx[d[i] >> 4];
		out[i * 2 + 1] = hx[d[i] & 15];
	}
	out[n * 2] = 0;
}

/* A SHA-256 in hex into out (65 bytes) */
LOCAL void hex_of( CONST UB *d, char *out )
{
	hexn(d, OB_SHA256_LEN, out);
}

LOCAL char	rt_pins[1024], rt_pinsrc[1024];
LOCAL UB	rt_meta[1536];

/*
 * The route's pins as the person's 〈始める〉 writes them (route.h):
 * "1 BY SEAL H0 H1 [UUID:DIGEST:NEEDS]", the seal the person's over
 * "tacl-pins 1\nROUTE\nBY\nH0\nH1\nENTRIES\n"; script, when given, the
 * script of a step, which imports nothing and declares nothing. for is
 * the route the seal is made for (another: as a copy carries it)
 */
LOCAL ER pin_route( CONST TS_UUID *route, CONST TS_UUID *script, CONST TS_UUID *for_route )
{
	UB	d[OB_SHA256_LEN], mac[OB_SEAL_LEN];
	char	by[40], ru[40], h0[65], h1[65], ent[200], dg[65], nh[65], su[40], mh[65];
	ID	key;
	ER	er;

	key = ob_opn_obj(route, OB_OP_R | OB_OP_ATRWR);
	if ( key <= 0 ) return (ER)key;
	er = knl_ob_rec_sha256(key, 0, d);
	hex_of(d, h0);
	if ( er >= E_OK ) er = knl_ob_rec_sha256(key, 1, d);
	hex_of(d, h1);
	ent[0] = 0;
	if ( er >= E_OK && script != NULL ) {
		ID	sk = ob_opn_obj(script, OB_OP_R);

		er = ( sk > 0 ) ? knl_ob_rec_sha256(sk, 0, d) : (ER)sk;
		if ( sk > 0 ) ob_cls_obj(sk);
		hex_of(d, dg);
		knl_ob_sha256((CONST UB *)"", 0, d);		/* no leave declared: "" */
		hex_of(d, nh);
		(void)ts_uuid_to_str(script, su, sizeof(su));
		tm_sprintf((UB *)ent, (UB *)"%s:%s:%s", su, dg, nh);
	}
	(void)ts_uuid_to_str(kt_person(), by, sizeof(by));
	(void)ts_uuid_to_str(for_route, ru, sizeof(ru));
	tm_sprintf((UB *)rt_pinsrc, (UB *)"tacl-pins 1\n%s\n%s\n%s\n%s\n%s\n", ru, by, h0, h1, ent);
	if ( er >= E_OK ) er = knl_ob_seal_as(kt_person(), rt_pinsrc, s_len(rt_pinsrc), mac);
	hexn(mac, OB_SEAL_LEN, mh);
	tm_sprintf((UB *)rt_pins, (UB *)"1 %s %s %s %s%s%s", by, mh, h0, h1, ent[0] != 0 ? " " : "", ent);
	tm_sprintf(rt_meta, (UB *)"{\"name\":\"ktお回し\",\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}},"
		   "\"tessronos\":{\"tacl\":{\"route\":true,\"pins\":\"%s\"}}}", rt_pins);
	if ( er >= E_OK ) er = ob_set_atr(key, rt_meta, s_len((CONST char *)rt_meta));
	ob_cls_obj(key);
	return er;
}

/* A route: links to the objects given (numbered from 1), the steps given, under way, not pinned */
LOCAL ER make_route_old( CONST TS_UUID *links, INT nl, CONST char *path, TS_UUID *u )
{
	static CONST UINT	rts[] = { OB_RT_TAD, OB_RT_SYSDATA, OB_RT_SYSDATA, OB_RT_TAD };
	CONST char		*recs[4];
	INT			i;

	tm_sprintf(rt_x0, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document>\n<p>ktお回し");
	for ( i = 0; i < nl; i++ ) link_to(rt_x0, &links[i], 0);
	tm_sprintf(rt_x0 + s_len((CONST char *)rt_x0), (UB *)"</p>\n</document></tad>");
	recs[0] = (CONST char *)rt_x0;
	recs[1] = path;
	recs[2] = "{\"state\":\"run\",\"cur\":1,\"steps\":[]}";
	recs[3] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document>\n</document></tad>";
	return make_obj("{\"name\":\"ktお回し\",\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}},"
			"\"tessronos\":{\"tacl\":{\"route\":true}}}", recs, rts, 4, u);
}

/* The same, pinned as its person started it; script the script of its step (NULL none) */
LOCAL ER make_route_s( CONST TS_UUID *links, INT nl, CONST char *path, CONST TS_UUID *script, TS_UUID *u )
{
	ER	er = make_route_old(links, nl, path, u);

	return ( er < E_OK ) ? er : pin_route(u, script, u);
}

LOCAL ER make_route( CONST TS_UUID *links, INT nl, CONST char *path, TS_UUID *u )
{
	return make_route_s(links, nl, path, NULL, u);
}

/* The person's list of the routes under way, holding these */
LOCAL ER list_put( CONST TS_UUID *ids, INT n )
{
	static CONST UINT	rts[] = { OB_RT_TAD, OB_RT_SYSDATA };
	CONST char		*recs[2];
	char			t[40];
	INT			i;
	ID			key;
	ER			er;
	SZ			asz = 0;
	UB			*w;

	tm_sprintf(rt_x1, (UB *)"{\"routes\":[");
	for ( i = 0; i < n; i++ ) {
		(void)ts_uuid_to_str(&ids[i], t, sizeof(t));
		w = rt_x1 + s_len((CONST char *)rt_x1);
		tm_sprintf(w, (UB *)"%s\"%s\"", ( i > 0 ) ? "," : "", t);
	}
	tm_sprintf(rt_x1 + s_len((CONST char *)rt_x1), (UB *)"]}");
	/*
	 * The person's own list, when their own object already links to one
	 * (a disk a run before has used: the manager took that run's list and
	 * put it in USERS), is the one the manager reads after a restart, as
	 * it would for the person: it is written, not a second list made
	 */
	if ( !rt_listed && knl_usres_find(kt_person(), USRES_K_ROUTES, OB_USR_FIND, &rt_list) >= E_OK ) {
		rt_listed = TRUE;
		rt_list_own = TRUE;
	}
	if ( !rt_listed ) {
		/* theirs alone, as the manager makes it */
		recs[0] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>kt一覧</p></document></tad>";
		recs[1] = (CONST char *)rt_x1;
		er = make_mode("{\"name\":\"お回しの一覧\",\"tessronos\":{\"tacl\":{\"routes\":true}}}", recs, rts, 2, 0600,
			       &rt_list);
		rt_listed = (BOOL)( er >= E_OK );
		return er;
	}
	key = ob_opn_obj(&rt_list, OB_OP_R | OB_OP_W);
	if ( key <= 0 ) return (ER)key;
	er = ob_rpl_rec(key, 1, rt_x1, s_len((CONST char *)rt_x1));
	(void)asz;
	ob_cls_obj(key);
	return er;
}

/*
 * A record whole into rt_x1, ended with 0: its length. Read with control
 * of the object, which records 0 to 3 of a route put to another user ask
 */
LOCAL INT rec_of( CONST TS_UUID *u, INT recno )
{
	SZ	asz = 0;
	ID	key = ob_opn_obj(u, OB_OP_R | OB_OP_EXEC);
	ER	er;

	if ( key <= 0 ) return -1;
	er = ob_rea_rec(key, recno, 0, rt_x1, sizeof(rt_x1) - 1, &asz);
	ob_cls_obj(key);
	if ( er < E_OK ) return -1;
	rt_x1[asz] = 0;
	return (INT)asz;
}

/* A step's member of record 2, as text ("" none) */
LOCAL void step_of( CONST TS_UUID *route, INT n, CONST char *name, char *out, INT max )
{
	T_JSON	root, steps, it;
	INT	len = rec_of(route, 2), i = 0;

	out[0] = 0;
	if ( len <= 0 || js_parse(rt_x1, len, &root) < E_OK || js_get(&root, "steps", &steps) < E_OK ) return;
	it.s = NULL;
	while ( js_next(&steps, &it) ) {
		if ( ++i < n ) continue;
		if ( js_get_str(&it, name, (UB *)out, max) <= 0 ) {
			T_JSON	v;

			/* a number or an object: its text */
			if ( js_get(&it, name, &v) >= E_OK && v.len < max ) {
				knl_memcpy(out, v.s, v.len);
				out[v.len] = 0;
			}
		}
		return;
	}
}

LOCAL void state_of( CONST TS_UUID *route, char *out, INT max )
{
	T_JSON	root;
	INT	len = rec_of(route, 2);

	out[0] = 0;
	if ( len > 0 && js_parse(rt_x1, len, &root) >= E_OK ) (void)js_get_str(&root, "state", (UB *)out, max);
}

/* Whether record 0 of the object links to u */
LOCAL BOOL links_to( CONST TS_UUID *obj, CONST TS_UUID *u )
{
	char	t[40];
	INT	len = rec_of(obj, 0);

	(void)ts_uuid_to_str(u, t, sizeof(t));
	return (BOOL)( len > 0 && has(rt_x1, len, t) );
}

LOCAL ID start_manager( void )
{
	T_OBCRE	c;
	TS_UUID	pu;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = rt_prog;
	c.arg = "--manager";
	c.argsz = 10;
	er = ob_cre_obj(&c, &pu);
	if ( er < E_OK ) {
		tm_printf((UB *)"  tacl --manager cannot be started (%d)\n", (INT)er);
		return (ID)er;
	}
	return knl_prc_of_uuid(&pu);
}

LOCAL void stop_manager( void )
{
	T_PSTS	psts;

	if ( rt_mgr <= 0 ) return;
	(void)ts_ter_prc(rt_mgr, TS_ABORT_TERM);
	(void)ts_wai_prc(rt_mgr, &psts, 5000);
	rt_mgr = 0;
}

/* ---------------------------------------------------------------- the tests */

LOCAL void test_present( void )
{
	T_OBREF	r;

	KT_ASSERT_ER(ts_str_to_uuid(TACL_PROG_UUID, &rt_prog), E_OK);
	if ( ob_ref_obj(&rt_prog, &r) < E_OK ) KT_SKIP("no program object of tacl");
	if ( r.nrec < 2 || r.size < 4096 ) KT_SKIP("tacl has no executable (make BROWSER=1)");
	rt_have = TRUE;
}

LOCAL void test_steps( void )
{
	TS_UUID	links[4], route;
	char	t[40], s[64], v[64];
	UD	pos;

	if ( !rt_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	KT_ASSERT_ER(make_box("kt受付", &links[1]), E_OK);
	KT_ASSERT_ER(make_box("kt提出済み", &links[2]), E_OK);
	KT_ASSERT_ER(make_box("kt控え", &links[3]), E_OK);
	/* the paper starts in 受付 */
	{
		ID	key = ob_opn_obj(&links[1], OB_OP_R | OB_OP_W);

		KT_ASSERT(key > 0);
		tm_sprintf(rt_x0, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n");
		link_to(rt_x0, &links[0], 8);
		tm_sprintf(rt_x0 + s_len((CONST char *)rt_x0), (UB *)"\n</figure></tad>");
		KT_ASSERT_ER(ob_rpl_rec(key, 0, rt_x0, s_len((CONST char *)rt_x0)), E_OK);
		ob_cls_obj(key);
	}
	KT_ASSERT_ER(make_route(links, 4,
		"{\"doc\":1,\"steps\":["
		"{\"kind\":\"wait\",\"name\":\"少し待つ\",\"after\":\"PT2S\"},"
		"{\"kind\":\"move\",\"name\":\"提出\",\"from\":2,\"to\":3},"
		"{\"kind\":\"branch\",\"of\":2,\"status\":\"done\",\"then\":5,\"else\":4},"
		"{\"kind\":\"wait\",\"name\":\"通らない\",\"at\":\"2099-01-01T00:00:00Z\"},"
		"{\"kind\":\"link\",\"name\":\"控え\",\"to\":4}]}", &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	KT_ASSERT(said_since(pos, "tacl route: manager up", SAID_TRIES));
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));

	state_of(&route, v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	step_of(&route, 1, "start", v, sizeof(v));
	KT_ASSERT(s_len(v) == 20);			/* "2026-11-26T09:30:00Z" */
	step_of(&route, 2, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	step_of(&route, 3, "result", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "\"next\":5"));
	step_of(&route, 4, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "wait"));	/* passed over by the branch */
	step_of(&route, 5, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	KT_ASSERT(!links_to(&links[1], &links[0]));	/* moved out of 受付 */
	KT_ASSERT(links_to(&links[2], &links[0]));	/* into 提出済み */
	KT_ASSERT(links_to(&links[3], &links[0]));	/* and a link in 控え */
	/* the card in the paper: a link to the route, named as it ended */
	KT_ASSERT(links_to(&links[0], &route));
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "回覧済み"));
	/* the log says it */
	KT_ASSERT(rec_of(&route, 3) > 0);
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "お回しが終わりました"));
	/* off the list once it is done */
	tm_sprintf((UB *)s, (UB *)"tacl route: %s off the list", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));

	stop_manager();
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[0]);
	(void)ob_del_obj(&links[1]);
	(void)ob_del_obj(&links[2]);
	(void)ob_del_obj(&links[3]);
}

LOCAL void test_again( void )
{
	TS_UUID	links[1], route;
	char	t[40], s[80], v[64];
	UD	pos;

	if ( !rt_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	KT_ASSERT_ER(make_route(links, 1,
		"{\"steps\":["
		"{\"kind\":\"wait\",\"after\":\"PT1S\"},"
		"{\"kind\":\"wait\",\"name\":\"長く待つ\",\"after\":\"PT8S\"},"
		"{\"kind\":\"wait\",\"after\":\"PT1S\"}]}", &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: %s step 2 begun", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	tk_dly_tsk(500);
	stop_manager();					/* the machine went down under step 2 */
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	step_of(&route, 2, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "run"));
	step_of(&route, 2, "tries", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "1"));

	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: %s step 2 again", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	/* step 1 was not taken again; step 2 was begun twice */
	tm_sprintf((UB *)s, (UB *)"tacl route: %s step 1 begun", t);
	KT_ASSERT(!has(rt_said, s_len((CONST char *)rt_said), s));
	step_of(&route, 1, "tries", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "1"));
	step_of(&route, 2, "tries", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "2"));
	state_of(&route, v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));

	stop_manager();
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[0]);
}

/*
 * Principle 5 (11.35.7): the machine going down at any moment of a
 * route. The manager is ended (TS_ABORT_TERM) at times spread over the
 * waits and the moves of the paper; after each, record 2 is still whole
 * (JSON with every step in it) and the paper is in a box. Started again
 * until it ends, the route is done with the paper in the last box alone.
 */
LOCAL void test_cut( void )
{
	TS_UUID	links[4], route;
	char	t[40], s[80], v[64];
	T_JSON	root, steps, it;
	INT	i, len, n, cuts = 0;
	UD	pos;
	BOOL	done = FALSE, whole;

	if ( !rt_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	KT_ASSERT_ER(make_box("kt切断の受付", &links[1]), E_OK);
	KT_ASSERT_ER(make_box("kt切断の途中", &links[2]), E_OK);
	KT_ASSERT_ER(make_box("kt切断の終わり", &links[3]), E_OK);
	{
		ID	key = ob_opn_obj(&links[1], OB_OP_R | OB_OP_W);

		KT_ASSERT(key > 0);
		tm_sprintf(rt_x0, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n");
		link_to(rt_x0, &links[0], 8);
		tm_sprintf(rt_x0 + s_len((CONST char *)rt_x0), (UB *)"\n</figure></tad>");
		KT_ASSERT_ER(ob_rpl_rec(key, 0, rt_x0, s_len((CONST char *)rt_x0)), E_OK);
		ob_cls_obj(key);
	}
	KT_ASSERT_ER(make_route(links, 4,
		"{\"doc\":1,\"steps\":["
		"{\"kind\":\"wait\",\"after\":\"PT1S\"},"
		"{\"kind\":\"move\",\"name\":\"途中へ\",\"from\":2,\"to\":3},"
		"{\"kind\":\"wait\",\"after\":\"PT1S\"},"
		"{\"kind\":\"move\",\"name\":\"終わりへ\",\"from\":3,\"to\":4},"
		"{\"kind\":\"wait\",\"after\":\"PT1S\"}]}", &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	for ( i = 0; i < 10 && !done; i++ ) {
		pos = log_now();
		rt_mgr = start_manager();
		KT_ASSERT(rt_mgr > 0);
		if ( rt_mgr <= 0 || !said_since(pos, "tacl route: manager up", SAID_TRIES) ) break;
		tk_dly_tsk((RELTIM)( 150 + ( i * 337 ) % 1300 ));
		stop_manager();				/* the power went off */
		cuts++;
		len = rec_of(&route, 2);
		whole = (BOOL)( len > 0 && js_parse(rt_x1, len, &root) >= E_OK && js_get(&root, "steps", &steps) >= E_OK );
		n = 0;
		if ( whole ) {
			it.s = NULL;
			while ( js_next(&steps, &it) ) n++;
		}
		if ( !whole || n != 5 ) tm_printf((UB *)"  cut %d: record 2 is not whole (%d steps)\n", cuts, n);
		KT_ASSERT(whole);
		KT_ASSERT_EQ(n, 5);
		KT_ASSERT(links_to(&links[1], &links[0]) || links_to(&links[2], &links[0]) || links_to(&links[3], &links[0]));
		state_of(&route, v, sizeof(v));
		done = has((UB *)v, s_len(v), "done");
	}
	tm_printf((UB *)"  cut %d times\n", cuts);
	KT_ASSERT(cuts >= 3);
	if ( !done ) {
		pos = log_now();
		rt_mgr = start_manager();
		KT_ASSERT(rt_mgr > 0);
		tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
		KT_ASSERT(said_since(pos, s, SAID_TRIES));
		stop_manager();
	}
	state_of(&route, v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	for ( i = 1; i <= 5; i++ ) {
		step_of(&route, i, "status", v, sizeof(v));
		KT_ASSERT(has((UB *)v, s_len(v), "done"));
	}
	KT_ASSERT(!links_to(&links[1], &links[0]));
	KT_ASSERT(!links_to(&links[2], &links[0]));
	KT_ASSERT(links_to(&links[3], &links[0]));

	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[0]);
	(void)ob_del_obj(&links[1]);
	(void)ob_del_obj(&links[2]);
	(void)ob_del_obj(&links[3]);
}

LOCAL void test_script( void )
{
	static CONST UINT	rts[] = { OB_RT_TAD };
	CONST char		*recs[1];
	TS_UUID			links[2], route;
	char			t[40], s[80], v[128];
	UD			pos;

	if ( !rt_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	recs[0] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document>"
		  "<p>export function 整形(doc) { return { n: 6 * 7 }; }</p>"
		  "</document></tad>";
	KT_ASSERT_ER(make_obj("{\"name\":\"kt整形\",\"tessronos\":{\"tacl\":{\"needs\":[]}},"
			      "\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}}}", recs, rts, 1, &links[1]), E_OK);
	KT_ASSERT_ER(make_route_s(links, 2,
		"{\"steps\":[{\"kind\":\"script\",\"name\":\"整形\",\"script\":2,\"fn\":\"整形\"}]}", &links[1], &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	KT_ASSERT(said_since(pos, "tacl route: step 1 started tacl", SAID_TRIES));
	step_of(&route, 1, "proc", v, sizeof(v));
	KT_ASSERT(s_len(v) == 36);			/* the process of tacl, by its object */
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	if ( !said_since(pos, s, SCRIPT_TRIES) ) {
		step_of(&route, 1, "error", v, sizeof(v));
		tm_printf((UB *)"  step 1: %s\n", v);
		KT_ASSERT(FALSE);
	}
	step_of(&route, 1, "result", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "42"));

	stop_manager();
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[1]);
	(void)ob_del_obj(&links[0]);
}

/* ---------------------------------------------------------------- a part of another window */

LOCAL BOOL	rt_desk = FALSE;

LOCAL BOOL desk_up( void )
{
	TS_UUID	d;
	INT	t;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK && dt_first_win() != NULL ) return TRUE;
	if ( dt_start() < E_OK ) return FALSE;
	rt_desk = TRUE;
	for ( t = 0; t < 600 && ( dt_first_win() == NULL || ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ); t++ ) {
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	if ( !kt_desk_settled() ) return FALSE;
	return (BOOL)( dt_first_win() != NULL && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK );
}

/* tacl's answer to the person's leave to watch other programs' windows, kept in its program object */
LOCAL ER answer_set( CONST char *val )
{
	UB	*j = NULL;
	INT	len, cap = 0, at, n;
	ID	key = ob_opn_obj(&rt_prog, OB_OP_ATRRD | OB_OP_ATRWR);
	ER	er;

	if ( key <= 0 ) return (ER)key;
	len = knl_ob_atr_all(key, 64, &j, &cap);
	er = ( len < 0 ) ? (ER)len : E_OK;
	if ( er >= E_OK ) {
		at = knl_oj_path(j, len, "tessronos", "program");
		n = ( at >= 0 ) ? knl_oj_set(j, len, cap, at, "peekAnswer", (CONST UB *)val, s_len(val)) : -1;
		er = ( n > 0 ) ? ob_set_atr(key, j, n) : E_OBJ;
	}
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	knl_wmobj_peek_forget_prog(&rt_prog);
	return er;
}

/* The program of tests/uprog/svcprog.c as an object */
LOCAL ER make_svc( TS_UUID *prog )
{
	CONST char	*meta = "{\"name\":\"ktstick\",\"refCount\":0,"
				"\"tessronos\":{\"exec\":{\"record\":0,\"arch\":\"" RT_ARCH "\"}}}";
	T_OBCRE		c;
	UB		*buf;
	SZ		asz;
	INT		fd, n, recno, total = 0;
	ID		key;
	ER		er = E_OK;

	fd = fs_open(SVCPROG, O_RDONLY);
	if ( fd < 0 ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)meta;
	c.jsonsz = s_len(meta);
	er = ob_cre_obj(&c, prog);
	if ( er < E_OK ) {
		fs_close(fd);
		return er;
	}
	key = ob_opn_obj(prog, OB_OP_R | OB_OP_W);
	buf = (UB *)Kmalloc(4096);
	if ( key <= 0 || buf == NULL || ob_apd_rec(key, OB_RT_PROG, 0, &recno) < E_OK ) er = E_OBJ;
	while ( er >= E_OK && ( n = fs_read(fd, buf, 4096) ) > 0 ) {
		er = ob_wri_rec(key, recno, total, buf, n, &asz);
		total += n;
	}
	if ( buf != NULL ) Kfree(buf);
	if ( key > 0 ) ob_cls_obj(key);
	fs_close(fd);
	return er;
}

LOCAL INT win_of( ID pid, CONST char *name, INT tries )
{
	INT	t, wid, n;
	char	b[64];

	for ( t = 0; t < tries; t++ ) {
		n = knl_wm_nwin();
		for ( wid = 1; wid <= n; wid++ ) {
			if ( wm_obj_maker(wid) == pid && wm_title(wid, b, sizeof(b)) >= 0 && s_len(b) == s_len(name)
			  && has((CONST UB *)b, s_len(b), name) ) {
				return wid;
			}
		}
		tk_dly_tsk(100);
	}
	return 0;
}

LOCAL void test_part( void )
{
	TS_UUID	links[1], route, app, pu, ch, win, turn;
	T_OBCRE	c;
	UW	arg[8];
	TL	*tt = NULL;
	ID	apid = 0, port = 0;
	INT	wid;
	char	t[40], s[96], v[96];
	UD	pos;
	T_PSTS	psts;

	if ( !rt_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	if ( make_svc(&app) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(answer_set("1"), E_OK);		/* allowed already: no panel */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &ch), E_OK);
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(port > 0);
	KT_ASSERT_ER(tl_open(&tt, port), E_OK);
	pos = log_now();
	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_STICK;
	arg[1] = 300;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = app;
	c.arg = arg;
	c.argsz = sizeof(arg);
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
	apid = knl_prc_of_uuid(&pu);
	KT_ASSERT(said_since(pos, "ktstick: up", 200));
	wid = win_of(apid, "ktstick", 50);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 || tt == NULL ) goto done;
	KT_ASSERT_ER(wm_obj_uuid(wid, &win), E_OK);
	KT_ASSERT_ER(tl_part_find(tt, &win, (CONST UB *)"turn", -1, &turn), E_OK);

	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	KT_ASSERT_ER(make_route(links, 1,
		"{\"steps\":["
		"{\"kind\":\"wait\",\"name\":\"入るまで\",\"title\":\"ktstick\",\"part\":\"turn\",\"equals\":1},"
		"{\"kind\":\"wait\",\"name\":\"変わるまで\",\"title\":\"ktstick\",\"part\":\"turn\"}]}", &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	KT_ASSERT(said_since(pos, "tacl route: step 1 watches a part", SAID_TRIES));
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "run"));
	KT_ASSERT_ER(tl_part_push(tt, &turn, 0), E_OK);		/* 0 -> 1 */
	tm_sprintf((UB *)s, (UB *)"tacl route: %s step 1 done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	step_of(&route, 1, "result", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "\"value\":1"));
	KT_ASSERT(said_since(pos, "tacl route: step 2 watches a part", SAID_TRIES));
	/* the mark is in record 2 once the step is told begun, not as it is first watched */
	tm_sprintf((UB *)s, (UB *)"tacl route: %s step 2 begun", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	step_of(&route, 2, "mark", v, sizeof(v));
	KT_ASSERT(s_len(v) > 0);				/* the serial as it began */
	KT_ASSERT_ER(tl_part_push(tt, &turn, 0), E_OK);		/* 1 -> 0 */
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	step_of(&route, 2, "result", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "\"value\":0"));

	stop_manager();
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[0]);
done:
	if ( wid > 0 ) (void)ob_del_obj(&win);		/* the program asked to close its window ends */
	if ( apid > 0 && ts_wai_prc(apid, &psts, 20000) < E_OK ) (void)ts_ter_prc(apid, TS_ABORT_TERM);
	if ( tt != NULL ) tl_close(tt);
	if ( port > 0 ) ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	(void)ob_del_obj(&app);
	(void)answer_set("-1");
}

/* ---------------------------------------------------------------- objects a window shows */

/* The object opened as a double click opens it (DT_RQ_OPEN) */
LOCAL ER desk_open( CONST TS_UUID *u )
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
	rq.seq = 41;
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

/* The window that shows obj: its object in *win; FALSE none in tries tenths of a second */
LOCAL BOOL showing( CONST TS_UUID *obj, TS_UUID *win, INT tries )
{
	INT	t, wid, n;
	TS_UUID	u;

	for ( t = 0; t < tries; t++ ) {
		n = knl_wm_nwin();
		for ( wid = 1; wid <= n; wid++ ) {
			if ( wm_obj_shown(wid, &u) && ts_uuid_cmp(&u, obj) == 0 && wm_obj_uuid(wid, win) >= E_OK ) return TRUE;
		}
		tk_dly_tsk(100);
	}
	return FALSE;
}

/* Whether the content a window shows holds the words w (its program's model, saved or not) */
LOCAL BOOL content_has( CONST TS_UUID *win, CONST char *w, CONST char *also )
{
	T_SHCRD	*rd = NULL;
	UB	*b;
	SZ	asz = 0;
	BOOL	yes = FALSE;

	if ( shc_open(win, &rd) < E_OK ) return FALSE;
	b = (UB *)Kmalloc(64 * 1024);
	if ( b != NULL && shc_snap(rd) >= E_OK && shc_text(rd, 0, b, 64 * 1024 - 1, &asz) >= E_OK ) {
		yes = (BOOL)( has(b, (INT)asz, w) && ( also == NULL || has(b, (INT)asz, also) ) );
	}
	if ( b != NULL ) Kfree(b);
	shc_close(rd);
	return yes;
}

LOCAL void test_shown( void )
{
	TS_UUID	links[3], route, bwin, dwin;
	char	t[40], pt[40], s[96];
	UD	pos;
	INT	i;

	if ( !rt_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);		/* the queues of other programs' windows written */
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	KT_ASSERT_ER(make_box("kt受付2", &links[1]), E_OK);
	KT_ASSERT_ER(make_box("kt提出済み2", &links[2]), E_OK);
	(void)ts_uuid_to_str(&links[0], pt, sizeof(pt));
	/* the box moved into and the paper are open in windows; the box moved out of is not */
	pos = log_now();
	KT_ASSERT_ER(desk_open(&links[2]), E_OK);
	KT_ASSERT(said_since(pos, "cabinet: content object shown", SAID_TRIES));
	KT_ASSERT(showing(&links[2], &bwin, 50));
	pos = log_now();
	KT_ASSERT_ER(desk_open(&links[0]), E_OK);
	KT_ASSERT(said_since(pos, "document: content object shown", SAID_TRIES));
	KT_ASSERT(showing(&links[0], &dwin, 50));
	KT_ASSERT_ER(make_route(links, 3,
		"{\"doc\":1,\"steps\":["
		"{\"kind\":\"move\",\"name\":\"提出\",\"from\":2,\"to\":3},"
		"{\"kind\":\"wait\",\"name\":\"少し待つ\",\"after\":\"PT1S\"}]}", &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	/* the box's program put the link in as its own operation, and the paper's its card */
	KT_ASSERT(said_since(pos, "cabinet: request 1 of", 10));
	KT_ASSERT(said_since(pos, "document: request 1 of", 10));
	KT_ASSERT(said_since(pos, "document: request 4 of", 10));	/* the card named as the route ended */
	KT_ASSERT(content_has(&bwin, pt, NULL));
	KT_ASSERT(content_has(&dwin, t, "回覧済み"));
	/* the record of the box no window shows, written straight */
	{
		INT	len = rec_of(&links[1], 0);

		KT_ASSERT(len > 0 && !has(rt_x1, len, pt));
	}
	stop_manager();
	/* the box's window closed: what it saves holds the link, not the record as it was */
	pos = log_now();
	{
		/* closed as the person closes it (its close box, OB_OPE_CLOSE): the box saves what it holds */
		T_OBCRE	c;
		TS_UUID	ch;
		ID	port;
		TL	*tt = NULL;

		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		KT_ASSERT_ER(ob_cre_obj(&c, &ch), E_OK);
		port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
		KT_ASSERT_ER(tl_open(&tt, port), E_OK);
		if ( tt != NULL ) {
			KT_ASSERT_ER(tl_win_close(tt, &bwin), E_OK);
			tl_close(tt);
		}
		if ( port > 0 ) ob_cls_obj(port);
		(void)ob_del_obj(&ch);
	}
	KT_ASSERT(said_since(pos, "cabinet: closed", SAID_TRIES));
	for ( i = 0; i < 50 && links_to(&links[2], &links[0]) == FALSE; i++ ) tk_dly_tsk(100);
	KT_ASSERT(links_to(&links[2], &links[0]));
	(void)ob_del_obj(&dwin);
	tk_dly_tsk(1000);
	(void)ob_del_obj(&route);
	for ( i = 0; i < 3; i++ ) (void)ob_del_obj(&links[i]);
	(void)answer_set("-1");
}

/* ---------------------------------------------------------------- a step put to another user */

LOCAL void test_other( void )
{
	static T_OBCRD	crd;
	TS_UUID		links[1], route, win, part;
	char		t[40], who[40], s[128], v[160];
	UB		pbuf[OB_PRT_SIZE(16, 4)];
	T_OBPRT		*prt = (T_OBPRT *)pbuf;
	TL		*tt = NULL;
	TS_UUID		ch;
	T_OBCRE		c;
	ID		port = 0, mgr2 = 0;
	SZ		asz = 0;
	INT		i, wid = 0;
	BOOL		granted = FALSE;
	T_WMWIN		w;
	UD		pos;

	if ( !rt_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	/* the second user: one the tests make up, as the person's dictionary's test does */
	crd.user.d.hi = 0x0123456789abcde1ULL;
	crd.user.d.lo = 0x1032547698badcf1ULL;
	crd.ngrp = 1;
	crd.grp[0] = ob_group_users;
	(void)ts_uuid_to_str(&crd.user, who, sizeof(who));
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	tm_sprintf((UB *)s, (UB *)"{\"steps\":[{\"kind\":\"person\",\"name\":\"課長の承認\",\"who\":\"%s\","
		   "\"ask\":\"kt月報を承認しますか\"}]}", who);
	KT_ASSERT_ER(make_route(links, 1, s, &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	/* the person's manager puts the step to the second user: leave to read and write the route */
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: step 1 asks %s", who);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	KT_ASSERT_ER(ob_get_prt(&route, prt, sizeof(pbuf), &asz), E_OK);
	for ( i = 0; i < prt->nacl; i++ ) {
		if ( prt->acl[i].kind == OB_ACE_USER && ts_uuid_cmp(&prt->acl[i].who, &crd.user) == 0
		  && ( prt->acl[i].ops & ( OB_OP_READ | OB_OP_WRITE ) ) == ( OB_OP_READ | OB_OP_WRITE ) ) granted = TRUE;
	}
	KT_ASSERT(granted);
	/*
	 * what that leave lets the second user do: write record 4, their
	 * answer, and none of records 0 to 3 -- the path, the state and the
	 * log are the person's (knl_ob_permit, as ob_opn_obj and ob_rpl_rec
	 * look at it)
	 */
	for ( i = 0; i <= 3; i++ ) KT_ASSERT(( knl_ob_permit(&crd, prt, i) & ( OB_OP_WRITE | OB_OP_RECORD ) ) == 0);
	KT_ASSERT(( knl_ob_permit(&crd, prt, 4) & OB_OP_WRITE ) != 0);
	KT_ASSERT(( knl_ob_permit(&crd, prt, 4) & OB_OP_RECORD ) == 0);
	KT_ASSERT(( knl_ob_permit(&crd, prt, -1) & OB_OP_ATRWR ) == 0);	/* nor the pins */
	stop_manager();					/* the person leaves; the second user comes */

	/* the second user at the machine: their manager finds the step and tells them on a notice */
	KT_ASSERT_ER(kt_session(&crd), E_OK);
	pos = log_now();
	mgr2 = start_manager();
	KT_ASSERT(mgr2 > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: noted %s step 1", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	/* 〈開く〉 of the notice (the work area's x 170..246, the buttons' row at its foot) */
	for ( i = 0; i < 200 && ( wid = dt_note_wid(0) ) == 0; i++ ) tk_dly_tsk(100);
	KT_ASSERT(wid > 0);
	if ( wid > 0 && wm_ref(wid, &w) >= E_OK ) {
		T_HIDEV	e;
		INT	px = w.work.left + 208, py = w.work.bottom - 8 - 13;

		knl_memset(&e, 0, sizeof(e));
		e.type = HID_EV_MOVE;
		e.x = px;
		e.y = py;
		(void)kt_inject(&e);
		tk_dly_tsk(80);
		e.type = HID_EV_BTN_DOWN;
		(void)kt_inject(&e);
		tk_dly_tsk(80);
		e.type = HID_EV_BTN_UP;
		(void)kt_inject(&e);
		tk_dly_tsk(80);
	}
	KT_ASSERT(said_since(pos, "tacl route: panel up for step 1", SAID_TRIES));
	/* the panel's 〈承認〉 pushed as a script would push it, a remark typed first */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &ch), E_OK);
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT_ER(tl_open(&tt, port), E_OK);
	if ( tt != NULL ) {
		for ( i = 0; i < 50 && tl_win_find(tt, NULL, (CONST UB *)"お回しの承認", &win) < E_OK; i++ ) tk_dly_tsk(100);
		KT_ASSERT_ER(tl_part_find(tt, &win, NULL, 2, &part), E_OK);
		KT_ASSERT_ER(tl_part_text(tt, &part, (CONST UB *)"よし", 6, 0), E_OK);
		KT_ASSERT_ER(tl_part_find(tt, &win, NULL, 11, &part), E_OK);
		KT_ASSERT_ER(tl_part_push(tt, &part, 0), E_OK);
	}
	/* their answer goes into record 4 alone: the step is the person's manager's to end */
	KT_ASSERT(said_since(pos, "tacl route: step 1 answered approved (0)", SAID_TRIES));
	KT_ASSERT(rec_of(&route, 4) > 0);
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "\"approved\":true"));
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "run"));
	if ( mgr2 > 0 ) {
		T_PSTS	psts;

		(void)ts_ter_prc(mgr2, TS_ABORT_TERM);
		(void)ts_wai_prc(mgr2, &psts, 5000);
	}
	/* the person back: their manager takes the route on and takes the leave back */
	KT_ASSERT_ER(kt_session(NULL), E_OK);
	pos = log_now();
	rt_mgr = start_manager();
	tm_sprintf((UB *)s, (UB *)"tacl route: step 1 approved by %s", who);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	step_of(&route, 1, "result", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "\"approved\":true"));
	KT_ASSERT(has((UB *)v, s_len(v), "よし"));
	KT_ASSERT(rec_of(&route, 4) == 0);		/* the answer taken: record 4 emptied */
	granted = FALSE;
	asz = 0;
	KT_ASSERT_ER(ob_get_prt(&route, prt, sizeof(pbuf), &asz), E_OK);
	for ( i = 0; i < prt->nacl; i++ ) {
		if ( prt->acl[i].kind == OB_ACE_USER && ts_uuid_cmp(&prt->acl[i].who, &crd.user) == 0 ) granted = TRUE;
	}
	KT_ASSERT(!granted);
	stop_manager();
	if ( tt != NULL ) tl_close(tt);
	if ( port > 0 ) ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[0]);
}

/* A route of before R1.600: stopped where it is, and started again goes on from there */
LOCAL void test_migrate( void )
{
	static CONST UINT	rts[] = { OB_RT_TAD, OB_RT_SYSDATA, OB_RT_SYSDATA, OB_RT_TAD };
	CONST char		*recs[4];
	TS_UUID			links[1], route;
	char			t[40], s[128], v[64];
	ID			key;
	UD			pos;

	if ( !rt_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	/* step 1 done before the update, step 2 under way; a line of its log; four records, no pins */
	tm_sprintf(rt_x0, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document>\n<p>ktお回し");
	link_to(rt_x0, &links[0], 0);
	tm_sprintf(rt_x0 + s_len((CONST char *)rt_x0), (UB *)"</p>\n</document></tad>");
	recs[0] = (CONST char *)rt_x0;
	recs[1] = "{\"steps\":[{\"kind\":\"wait\",\"after\":\"PT1S\"},{\"kind\":\"wait\",\"name\":\"続き\",\"after\":\"PT1S\"}]}";
	recs[2] = "{\"state\":\"run\",\"cur\":2,\"steps\":[{\"status\":\"done\",\"tries\":1},{\"status\":\"run\",\"tries\":1}]}";
	recs[3] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document>\n<p>kt前からの記録</p>\n</document></tad>";
	KT_ASSERT_ER(make_obj("{\"name\":\"ktお回し\",\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}},"
			      "\"tessronos\":{\"tacl\":{\"route\":true}}}", recs, rts, 4, &route), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));

	/* read by the manager of now: stopped, nothing of it lost, the reason in its log */
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: %s stopped: 新しい形のお回しにするため", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	KT_ASSERT(said_since(pos, "tacl route: stopped, told: 新しい形のお回しにするため", SAID_TRIES));
	stop_manager();
	state_of(&route, v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "stopped"));
	KT_ASSERT(rec_of(&route, 2) > 0);
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "\"cur\":2"));
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	step_of(&route, 2, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "wait"));	/* the step under way begins again */
	KT_ASSERT(rec_of(&route, 3) > 0);
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "kt前からの記録"));
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "開始し直してください"));
	KT_ASSERT(rec_of(&route, 4) >= 0);		/* the record the new form adds */

	/* 〈始める〉: pinned with the person's seal, under way again from where it was */
	KT_ASSERT_ER(pin_route(&route, NULL, &route), E_OK);
	key = ob_opn_obj(&route, OB_OP_R | OB_OP_W);
	KT_ASSERT(key > 0);
	KT_ASSERT(rec_of(&route, 2) > 0);
	{
		static CONST char	from[] = "\"state\":\"stopped\"";
		INT			k = find_at(rt_x1, s_len((CONST char *)rt_x1), from);

		KT_ASSERT(k >= 0);
		knl_memcpy(rt_x0, rt_x1, k);
		tm_sprintf(rt_x0 + k, (UB *)"\"state\":\"run\"%s", (CONST char *)rt_x1 + k + s_len(from));
	}
	KT_ASSERT_ER(ob_rpl_rec(key, 2, rt_x0, s_len((CONST char *)rt_x0)), E_OK);
	ob_cls_obj(key);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: %s done", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	tm_sprintf((UB *)s, (UB *)"tacl route: %s step 1 begun", t);
	KT_ASSERT(!has(rt_said, s_len((CONST char *)rt_said), s));	/* step 1 not taken again */
	step_of(&route, 1, "tries", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "1"));
	step_of(&route, 2, "status", v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "done"));
	KT_ASSERT(rec_of(&route, 3) > 0);
	KT_ASSERT(has(rt_x1, s_len((CONST char *)rt_x1), "kt前からの記録"));

	stop_manager();
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&links[0]);
}

/* A route carrying the pins of another (a copy of it): stopped, not taken on with the person's rights */
LOCAL void test_copied( void )
{
	TS_UUID	links[1], route, other;
	char	t[40], s[128], v[64];
	UD	pos;

	if ( !rt_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_paper(&links[0]), E_OK);
	KT_ASSERT_ER(make_paper(&other), E_OK);
	KT_ASSERT_ER(make_route_old(links, 1, "{\"steps\":[{\"kind\":\"wait\",\"after\":\"PT1S\"}]}", &route), E_OK);
	KT_ASSERT_ER(pin_route(&route, NULL, &other), E_OK);
	KT_ASSERT_ER(list_put(&route, 1), E_OK);
	(void)ts_uuid_to_str(&route, t, sizeof(t));
	pos = log_now();
	rt_mgr = start_manager();
	KT_ASSERT(rt_mgr > 0);
	tm_sprintf((UB *)s, (UB *)"tacl route: %s stopped: お回しの確認の印が合いません", t);
	KT_ASSERT(said_since(pos, s, SAID_TRIES));
	stop_manager();
	state_of(&route, v, sizeof(v));
	KT_ASSERT(has((UB *)v, s_len(v), "stopped"));
	step_of(&route, 1, "status", v, sizeof(v));
	KT_ASSERT(!has((UB *)v, s_len(v), "done"));
	(void)ob_del_obj(&route);
	(void)ob_del_obj(&other);
	(void)ob_del_obj(&links[0]);
}

LOCAL void test_end( void )
{
	stop_manager();
	if ( rt_listed ) {
		if ( rt_list_own ) {
			(void)list_put(NULL, 0);		/* the person's list kept, with no route of the tests in it */
		} else {
			(void)ob_del_obj(&rt_list);
		}
		rt_listed = FALSE;
		rt_list_own = FALSE;
	}
	if ( rt_desk ) {
		dt_quit();
		rt_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_route( void )
{
	KT_RUN(test_present);
	KT_RUN(test_steps);
	KT_RUN(test_again);
	KT_RUN(test_cut);
	KT_RUN(test_script);
	KT_RUN(test_part);
	KT_RUN(test_shown);
	KT_RUN(test_other);
	KT_RUN(test_migrate);
	KT_RUN(test_copied);
	KT_RUN(test_end);
}
