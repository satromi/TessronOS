/*
 *----------------------------------------------------------------------
 *    TessronOS
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_taclseal.c
 *	The leave a TACL 付箋 keeps for its script, and its seal
 *	(docs/design/11-desktop.md 11.35.3): scripts and the objects whose
 *	applist holds their 付箋 made here, tacl started on them as the
 *	desktop starts it (T_PRCOPEN and the 固有データ after it), the panel
 *	that asks for the leave answered by a click on its button, and what
 *	the console says read ("tacl: leave: ...", "tacl: result ...").
 *	- made: the first run asks; 〈許可〉 runs the script and seals the
 *	  付箋 in the object's applist (<seal>1 read ...).
 *	- fits: run again, the seal fits: not asked.
 *	- changed: the script written anew: asked again, then sealed anew.
 *	- imported: a script it imports written anew: the seal's hash is of
 *	  the script with what it imports (tsl_digest), so asked again.
 *	- copied: the 付箋 copied to another object: the seal does not fit,
 *	  asked; 〈拒否〉 ends the run with DeniedError (exit 1).
 *	- short: the script declares more than was allowed: asked again.
 *	- none: run by its UUID (no 付箋): asked each time.
 *	- link: run from a link with no 付箋 (a link of a record, as from a
 *	  window's link): the leave is kept in that link's 付箋, written into
 *	  the record by the desktop (DT_RQ_TACL_SEAL); run again, not asked.
 *	- device: a device written asks for that device; 〈拒否〉 DeniedError.
 *	- reset: the user's seal key made anew (ob_seal_reset): asked again.
 *	Skipped when the program object has no executable (BROWSER=0).
 *
 *	kt_tacl_leave_answer(on) is for the other suites of tacl: while on,
 *	a task of its own pushes 〈許可〉 on every panel that asks for the
 *	leave, as the person allowing each script run with no 付箋.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/wm.h>
#include <ts/hid.h>
#include <ts/uuid.h>
#include <ts/dtreq.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/tacl/tacl_ids.h"

#define RUN_TMO		600000		/* ms: V8 read in and started under TCG */
#define SAID_TRIES	3000		/* tenths of a second a line is waited for */
#define LEAVE_W		500		/* the leave's panel is wider than tacl's other panels */
#define B_ALLOW_X	386		/* 〈許可〉 and 〈拒否〉 in the panel (etc/def, TACL's data box 3) */
#define B_DENY_X	494
#define B_Y		264

LOCAL BOOL	ts_have = FALSE;
LOCAL BOOL	ts_desk = FALSE;
LOCAL TS_UUID	ts_prog;

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL has( CONST UB *t, CONST char *w )
{
	INT	i, k, n = s_len(w);

	for ( i = 0; t[i] != 0; i++ ) {
		for ( k = 0; k < n && t[i + k] == (UB)w[k]; k++ ) ;
		if ( k == n ) return TRUE;
	}
	return FALSE;
}

LOCAL UB	ts_said[64 * 1024];

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, ts_said, (INT)sizeof(ts_said)) > 0 ) ;
	return pos;
}

/* What the console said since pos, up to now, in ts_said */
LOCAL void said_read( UD pos )
{
	INT	n = 0, k;

	while ( n < (INT)sizeof(ts_said) - 1 && ( k = tm_log_read(&pos, ts_said + n, (INT)sizeof(ts_said) - 1 - n) ) > 0 ) n += k;
	ts_said[n] = 0;
}

LOCAL BOOL said_since( UD pos, CONST char *w, INT tries )
{
	INT	t;

	for ( t = 0; t < tries; t++ ) {
		said_read(pos);
		if ( has(ts_said, w) ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

LOCAL ER make_object( CONST char *json, CONST char *xml, TS_UUID *u )
{
	T_OBCRE	c;
	INT	recno = -1;
	SZ	asz = 0;
	ID	key;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	/* the person's, as what the person makes on the desktop is: tacl, run for the person, writes its 付箋 */
	knl_ob_make_for_person(TRUE);
	er = ob_cre_obj(&c, u);
	knl_ob_make_for_person(FALSE);
	if ( er < E_OK ) return er;
	key = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( key <= 0 ) return (ER)key;
	er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, xml, s_len(xml), &asz);
	ob_cls_obj(key);
	return er;
}

LOCAL ER rec_put( CONST TS_UUID *u, CONST char *xml )
{
	ID	key = ob_opn_obj(u, OB_OP_R | OB_OP_W | OB_OP_RECORD);
	ER	er;

	if ( key <= 0 ) return (ER)key;
	er = ob_rpl_rec(key, 0, xml, s_len(xml));
	ob_cls_obj(key);
	return er;
}

LOCAL ER meta_put( CONST TS_UUID *u, CONST char *json )
{
	ID	key = ob_opn_obj(u, OB_OP_ATRRD | OB_OP_ATRWR);
	ER	er;

	if ( key <= 0 ) return (ER)key;
	er = ob_set_atr(key, (CONST UB *)json, s_len(json));
	ob_cls_obj(key);
	return er;
}

LOCAL UB	ts_meta[16 * 1024];

/* A member of an object's metadata, as JSON, in ts_meta: its length, or the error */
LOCAL INT meta_get( CONST TS_UUID *u, CONST char *path )
{
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);
	SZ	asz = 0;
	ER	er;

	ts_meta[0] = 0;
	if ( key <= 0 ) return (ER)key;
	er = ob_get_atv(key, (CONST UB *)path, ts_meta, sizeof(ts_meta) - 1, &asz);
	ob_cls_obj(key);
	if ( er < E_OK ) return er;
	if ( asz > (SZ)sizeof(ts_meta) - 1 ) asz = sizeof(ts_meta) - 1;
	ts_meta[asz] = 0;
	return (INT)asz;
}

LOCAL char	ts_json[2048];
LOCAL UB	ts_xml[2048];

LOCAL ER make_script( CONST char *name, CONST char *needs, CONST char *body, TS_UUID *u )
{
	tm_sprintf((UB *)ts_json, (UB *)"{\"name\":\"%s\",\"tessronos\":{\"tacl\":{\"needs\":[%s]}},"
		   "\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}}}", name, needs);
	tm_sprintf(ts_xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document>%s</document></tad>", body);
	return make_object(ts_json, (CONST char *)ts_xml, u);
}

/* A document whose applist holds a TACL 付箋 of script, its data as given (JSON-escaped) */
LOCAL ER make_paper( CONST char *name, CONST char *data, TS_UUID *u )
{
	tm_sprintf((UB *)ts_json, (UB *)"{\"name\":\"%s\",\"applist\":{\"tacl\":{\"name\":\"kt封印の付箋\","
		   "\"defaultOpen\":true,\"data\":\"%s\"}}}", name, data);
	return make_object(ts_json, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>書類</p></document></tad>", u);
}

LOCAL INT end_of( ID pid, TMO tmo )
{
	T_PSTS	psts;

	psts.exitcd = -1;
	if ( ts_wai_prc(pid, &psts, tmo) < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return -2000;
	}
	return psts.exitcd;
}

LOCAL ID start_tacl( CONST void *arg, SZ argsz )
{
	T_OBCRE	c;
	TS_UUID	pu;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = ts_prog;
	c.arg = arg;
	c.argsz = argsz;
	er = ob_cre_obj(&c, &pu);
	if ( er < E_OK ) {
		tm_printf((UB *)"  tacl cannot be started (%d)\n", (INT)er);
		return (ID)er;
	}
	return knl_prc_of_uuid(&pu);
}

/* The leave's panel of a tacl process (any, pid 0): its window, 0 none in tries tenths of a second */
LOCAL INT leave_win( ID pid, INT tries )
{
	INT	t, wid, n;
	char	b[64];
	T_WMWIN	w;

	for ( t = 0; t < tries; t++ ) {
		n = knl_wm_nwin();
		for ( wid = 1; wid <= n; wid++ ) {
			if ( ( pid == 0 || wm_obj_maker(wid) == pid ) && wm_title(wid, b, sizeof(b)) >= 0
			  && s_len(b) == 4 && has((CONST UB *)b, "TACL") && wm_ref(wid, &w) >= E_OK
			  && w.work.right - w.work.left >= LEAVE_W && w.visible ) {
				return wid;
			}
		}
		if ( tries > 1 ) tk_dly_tsk(100);
	}
	return 0;
}

/* A click on the screen, as the person's */
LOCAL void click_at( INT x, INT y )
{
	T_HIDEV	e;
	INT	k;

	for ( k = 0; k < 3; k++ ) {
		knl_memset(&e, 0, sizeof(e));
		e.type = ( k == 0 ) ? HID_EV_MOVE : ( k == 1 ) ? HID_EV_BTN_DOWN : HID_EV_BTN_UP;
		e.x = x;
		e.y = y;
		(void)knl_hid_inject(0, &e);
		tk_dly_tsk(80);
	}
}

/* The leave asked of the person answered: TRUE when its panel came up */
LOCAL BOOL answer( ID pid, BOOL allow )
{
	INT	wid = leave_win(pid, SAID_TRIES), t;
	T_WMWIN	w;

	if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) {
		tm_printf((UB *)"  no panel asked for the leave\n");
		return FALSE;
	}
	tk_dly_tsk(500);			/* its parts open and keyed */
	for ( t = 0; t < 5 && leave_win(pid, 1) == wid; t++ ) {
		click_at(w.work.left + ( allow ? B_ALLOW_X : B_DENY_X ), w.work.top + B_Y);
		tk_dly_tsk(400);
	}
	return TRUE;
}

/* tacl started on a T_PRCOPEN (target, the link's parent and vobjid) and the 固有データ after it */
LOCAL ID start_open( CONST TS_UUID *target, CONST TS_UUID *parent, CONST TS_UUID *vobjid, CONST char *data )
{
	LOCAL UB	arg[sizeof(T_PRCOPEN) + 1024];
	T_PRCOPEN	*o = (T_PRCOPEN *)arg;
	SZ		n = sizeof(T_PRCOPEN);

	knl_memset(arg, 0, sizeof(arg));
	o->target = *target;
	o->recno = -1;
	o->bgcol = 0xFFFFFFFFU;
	if ( parent != NULL ) {
		o->parent = *parent;
		o->vobjid = *vobjid;
		o->fromlink = TRUE;
	}
	if ( data != NULL ) {
		knl_memcpy(arg + n, data, s_len(data) + 1);
		n += s_len(data) + 1;
	}
	return start_tacl(arg, n);
}

/*
 * One run: asked (ask 0 not asked, 1 allowed, 2 refused), its exit code;
 * expect said on the console when given
 */
LOCAL INT run( ID pid, INT ask, CONST char *expect, UD pos )
{
	INT	rc;

	if ( pid <= 0 ) return -1000;
	if ( ask != 0 ) {
		KT_ASSERT(answer(pid, (BOOL)( ask == 1 )));
		rc = end_of(pid, RUN_TMO);
	} else {
		/* not to be asked: a panel that comes up all the same is a failure, refused at once */
		T_PSTS	psts;
		INT	t;

		rc = -2000;
		for ( t = 0; t < RUN_TMO / 1000; t++ ) {
			psts.exitcd = -1;
			if ( ts_wai_prc(pid, &psts, 1000) >= E_OK ) {
				rc = psts.exitcd;
				break;
			}
			if ( leave_win(pid, 1) > 0 ) {
				tm_printf((UB *)"  asked, though it was not to be\n");
				KT_ASSERT(FALSE);
				(void)answer(pid, FALSE);
			}
		}
		if ( rc == -2000 ) rc = end_of(pid, 1);
	}
	tm_printf((UB *)"  tacl ended with %d\n", rc);
	if ( expect != NULL ) KT_ASSERT(said_since(pos, expect, 50));
	if ( ask == 0 ) {
		said_read(pos);
		KT_ASSERT(!has(ts_said, "leave: allowed"));
	}
	return rc;
}

/* ---------------------------------------------------------------- the leave answered for other suites */

LOCAL volatile BOOL	ts_answering = FALSE;
LOCAL ID		ts_answerer = 0;

LOCAL void answerer( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	while ( ts_answering ) {
		INT	wid = leave_win(0, 1);
		T_WMWIN	w;

		if ( wid > 0 && wm_ref(wid, &w) >= E_OK ) {
			tk_dly_tsk(500);
			if ( leave_win(0, 1) == wid ) click_at(w.work.left + B_ALLOW_X, w.work.top + B_Y);
		}
		tk_dly_tsk(300);
	}
	ts_answerer = 0;
	tk_exd_tsk();
}

EXPORT void kt_tacl_leave_answer( BOOL on )
{
	T_CTSK	c;
	INT	t;

	if ( on && ts_answerer == 0 ) {
		ts_answering = TRUE;
		knl_memset(&c, 0, sizeof(c));
		c.tskatr = TA_HLNG | TA_RNG0;
		c.task = (FP)answerer;
		c.itskpri = KT_PRI_MAIN;
		c.stksz = 8192;
		ts_answerer = tk_cre_tsk(&c);
		if ( ts_answerer > 0 && tk_sta_tsk(ts_answerer, 0) < E_OK ) ts_answerer = 0;
	} else if ( !on ) {
		ts_answering = FALSE;
		for ( t = 0; t < 50 && ts_answerer != 0; t++ ) tk_dly_tsk(100);
	}
}

/* ---------------------------------------------------------------- the tests */

LOCAL TS_UUID	ts_scr, ts_doc, ts_doc2, ts_box;
LOCAL char	ts_data[256];

LOCAL BOOL desk_up( void )
{
	TS_UUID	d;
	INT	t;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK && dt_first_win() != NULL ) return TRUE;
	if ( dt_start() < E_OK ) return FALSE;
	ts_desk = TRUE;
	for ( t = 0; t < 600 && ( dt_first_win() == NULL || ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ); t++ ) {
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	if ( !kt_desk_settled() ) return FALSE;
	return (BOOL)( dt_first_win() != NULL && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK );
}

LOCAL void test_present( void )
{
	T_OBREF	r;
	char	us[40];

	KT_ASSERT_ER(ts_str_to_uuid(TACL_PROG_UUID, &ts_prog), E_OK);
	if ( ob_ref_obj(&ts_prog, &r) < E_OK ) KT_SKIP("no program object of tacl");
	if ( r.nrec < 2 || r.size < 4096 ) KT_SKIP("tacl has no executable (make BROWSER=1)");
	if ( !desk_up() ) KT_SKIP("no desktop");
	ts_have = TRUE;
	KT_ASSERT_ER(make_script("kt封印の台本", "\"read\"", "<p>export default 7;</p>", &ts_scr), E_OK);
	ts_uuid_to_str(&ts_scr, us, sizeof(us));
	tm_sprintf((UB *)ts_data, (UB *)"<link id=\\\"%s_0.xtad\\\" name=\\\"kt封印\\\"/>", us);
	KT_ASSERT_ER(make_paper("kt封印の書類", ts_data, &ts_doc), E_OK);
}

/* The 固有データ the desktop gives tacl for ts_doc (its applist's, unescaped) */
LOCAL char *doc_data( CONST TS_UUID *doc )
{
	LOCAL char	d[2048];
	INT		n = meta_get(doc, "applist.tacl.data"), i, k = 0;

	d[0] = 0;
	/* the JSON string unquoted: \" made " */
	for ( i = 1; n > 1 && i < n - 1 && k < (INT)sizeof(d) - 1; i++ ) {
		if ( ts_meta[i] == '\\' && i + 1 < n - 1 ) i++;
		d[k++] = (char)ts_meta[i];
	}
	d[k] = 0;
	return d;
}

LOCAL void test_made( void )
{
	UD	pos;

	if ( !ts_have ) KT_SKIP("no tacl");
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 7", pos), 0);
	KT_ASSERT(said_since(pos, "leave: allowed", 10));
	KT_ASSERT(said_since(pos, "kept in the object's 付箋 (0)", 10));
	(void)meta_get(&ts_doc, "applist.tacl.data");
	tm_printf((UB *)"  data: %s\n", ts_meta);
	KT_ASSERT(has(ts_meta, "<seal>1 read "));
	KT_ASSERT(has(ts_meta, "kt封印"));
}

LOCAL void test_fits( void )
{
	UD	pos;

	if ( !ts_have ) KT_SKIP("no tacl");
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 0, "tacl: result 7", pos), 0);
	KT_ASSERT(said_since(pos, "leave: sealed, as it was allowed", 10));
	KT_ASSERT_EQ(leave_win(0, 1), 0);
}

LOCAL void test_changed( void )
{
	UD	pos;

	if ( !ts_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(rec_put(&ts_scr, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>export default 8;</p></document></tad>"),
		     E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 8", pos), 0);
	KT_ASSERT(said_since(pos, "the script was changed", 10));
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 0, "tacl: result 8", pos), 0);
}

LOCAL void test_imported( void )
{
	static UB	xml[512];
	TS_UUID		m;
	char		us[40];
	UD		pos;

	if ( !ts_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_script("kt封印の部品", "", "<p>export const n = 9;</p>", &m), E_OK);
	ts_uuid_to_str(&m, us, sizeof(us));
	tm_sprintf(xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document>"
		   "<p>import { n } from <link id=\"%s\" vobjid=\"01a0d8c4-7ac1-7a16-8a16-7ac1a0000016\"/>;</p>"
		   "<p>export default n;</p></document></tad>", us);
	KT_ASSERT_ER(rec_put(&ts_scr, (CONST char *)xml), E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 9", pos), 0);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 0, "tacl: result 9", pos), 0);
	/* the script itself as it was; only what it imports written anew */
	KT_ASSERT_ER(rec_put(&m, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>export const n = 10;</p></document></tad>"),
		     E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 10", pos), 0);
	KT_ASSERT(said_since(pos, "the script was changed", 10));
	/* back as test_changed left it, for the tests after */
	KT_ASSERT_ER(rec_put(&ts_scr, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>export default 8;</p></document></tad>"),
		     E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 8", pos), 0);
	(void)ob_del_obj(&m);
}

LOCAL void test_copied( void )
{
	UD	pos;
	char	*d = doc_data(&ts_doc), esc[2048];
	INT	i, k = 0;

	if ( !ts_have ) KT_SKIP("no tacl");
	/* the 付箋 as it is, seal and all, written into another object's applist */
	for ( i = 0; d[i] != 0 && k < (INT)sizeof(esc) - 2; i++ ) {
		if ( d[i] == '"' ) esc[k++] = '\\';
		esc[k++] = d[i];
	}
	esc[k] = 0;
	KT_ASSERT_ER(make_paper("kt写した書類", esc, &ts_doc2), E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc2, NULL, NULL, doc_data(&ts_doc2)), 2, "DeniedError", pos), 1);
	KT_ASSERT(said_since(pos, "the seal does not fit", 10));
	KT_ASSERT(said_since(pos, "leave: refused", 10));
	(void)ob_del_obj(&ts_doc2);
}

LOCAL void test_short( void )
{
	UD	pos;

	if ( !ts_have ) KT_SKIP("no tacl");
	/* the script now declares more than the 付箋 allowed */
	KT_ASSERT_ER(meta_put(&ts_scr, "{\"name\":\"kt封印の台本\",\"tessronos\":{\"tacl\":{\"needs\":[\"read\",\"operate\"]}},"
				       "\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}}}"), E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 8", pos), 0);
	KT_ASSERT(said_since(pos, "より多くのことを宣言しています", 10));
	(void)meta_get(&ts_doc, "applist.tacl.data");
	KT_ASSERT(has(ts_meta, "<seal>1 read,operate "));
}

LOCAL void test_none( void )
{
	UD	pos;
	INT	i;

	if ( !ts_have ) KT_SKIP("no tacl");
	for ( i = 0; i < 2; i++ ) {
		pos = log_now();
		KT_ASSERT_EQ(run(start_tacl(&ts_scr, sizeof(ts_scr)), 1, "tacl: result 8", pos), 0);
		KT_ASSERT(said_since(pos, "付箋から動かしていない", 10));
	}
}

LOCAL void test_link( void )
{
	UD		pos;
	char		us[40];
	UB		xml[1024];
	TS_UUID		vid;
	UB		*r = NULL;
	INT		len;

	if ( !ts_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(ts_str_to_uuid("01a0d8c4-7ac1-7a20-8a20-7ac1a0000020", &vid), E_OK);
	ts_uuid_to_str(&ts_scr, us, sizeof(us));
	tm_sprintf(xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a20-8a20-7ac1a0000020\" vobjleft=\"10\" vobjtop=\"10\""
		   " vobjright=\"160\" vobjbottom=\"29\"/></figure></tad>", us);
	/* the person's box: the desktop, working for the person, writes the link's 付箋 into it */
	knl_ob_make_for_person(TRUE);
	KT_ASSERT_ER(make_object("{\"name\":\"kt封印の一覧\"}", (CONST char *)xml, &ts_box), E_OK);
	knl_ob_make_for_person(FALSE);
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_scr, &ts_box, &vid, NULL), 1, "tacl: result 8", pos), 0);
	KT_ASSERT(said_since(pos, "kept in the link's 付箋 (0)", 50));
	{
		/* the record as the desktop saved it: the link given its 付箋 */
		ID	key = ob_opn_obj(&ts_box, OB_OP_R);

		len = ( key > 0 ) ? knl_ob_rea_all(key, 0, 0, &r, NULL) : -1;
		if ( key > 0 ) ob_cls_obj(key);
		KT_ASSERT(len > 0 && r != NULL);
		if ( len > 0 && r != NULL ) {
			INT	k = ( len < (INT)sizeof(ts_meta) - 1 ) ? len : (INT)sizeof(ts_meta) - 1;

			knl_memcpy(ts_meta, r, k);
			ts_meta[k] = 0;
			tm_printf((UB *)"  record: %s\n", ts_meta);
			KT_ASSERT(has(ts_meta, "applist=") && has(ts_meta, "seal") && has(ts_meta, "1 read,operate "));
		}
		if ( r != NULL ) Kfree(r);
	}
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_scr, &ts_box, &vid, NULL), 0, "tacl: result 8", pos), 0);
	KT_ASSERT(said_since(pos, "leave: sealed, as it was allowed", 10));
	(void)ob_del_obj(&ts_box);
}

LOCAL void test_device( void )
{
	UD	pos;
	char	us[40];
	UB	body[512];
	TS_UUID	s;

	if ( !ts_have ) KT_SKIP("no tacl");
	ts_uuid_to_str(&ob_uuid_random, us, sizeof(us));
	tm_sprintf(body, (UB *)"<p>const d = <link id=\"%s\"/>;</p><p>d.write(1, \"x\");</p><p>export default 1;</p>", us);
	KT_ASSERT_ER(make_script("kt封印のデバイス", "\"device\"", (CONST char *)body, &s), E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run(start_tacl(&s, sizeof(s)), 2, "DeniedError", pos), 1);
	KT_ASSERT(said_since(pos, "leave: a device asked", 10));
	KT_ASSERT(said_since(pos, "leave: the device refused", 10));
	(void)ob_del_obj(&s);
}

LOCAL void test_reset( void )
{
	UD	pos;

	if ( !ts_have ) KT_SKIP("no tacl");
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 0, "tacl: result 8", pos), 0);
	{
		/* the key of the person tacl runs for: the test person logged in */
		KT_ASSERT_ER(ob_seal_reset(kt_person()), E_OK);
	}
	pos = log_now();
	KT_ASSERT_EQ(run(start_open(&ts_doc, NULL, NULL, doc_data(&ts_doc)), 1, "tacl: result 8", pos), 0);
	KT_ASSERT(said_since(pos, "the seal does not fit", 10));
}

LOCAL void test_end( void )
{
	if ( ts_have ) {
		(void)ob_del_obj(&ts_doc);
		(void)ob_del_obj(&ts_scr);
	}
	if ( ts_desk ) {
		dt_quit();
		ts_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_taclseal( void )
{
	KT_RUN(test_present);
	KT_RUN(test_made);
	KT_RUN(test_fits);
	KT_RUN(test_changed);
	KT_RUN(test_imported);
	KT_RUN(test_copied);
	KT_RUN(test_short);
	KT_RUN(test_none);
	KT_RUN(test_link);
	KT_RUN(test_device);
	KT_RUN(test_reset);
	KT_RUN(test_end);
}
