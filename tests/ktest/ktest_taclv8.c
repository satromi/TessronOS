/*
 *----------------------------------------------------------------------
 *    TessronOS
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_taclv8.c
 *	TACL's process (docs/design/11-desktop.md 11.35.2): scripts made
 *	here as text objects, run by the program tacl (V8, make BROWSER=1),
 *	what they give back read on the console ("tacl: result ...").
 *	- value: a module whose default export is worked out; the exit code.
 *	- links: a link put in the text is $v(1), the object it points at.
 *	- import: a module read from a link; a path refused (E_PAR).
 *	- device: the link of 乱数 is a Device; read(1, 16) gives 16 bytes.
 *	- stick: stuck on the window of "ktstick" (tests/uprog/svcprog.c
 *	  SP_STICK) as the desktop sticks it (T_DTSTICK), the script reads
 *	  the switch "turn" of tacl.target by its name and pushes it: 0, then
 *	  1. Its 付箋 is a window subordinate to that one; closed, tacl ends.
 *	- unseen: a 仮身一覧 of one text and one figure; the texts among its
 *	  links are opened off the screen (btron:desk open, unseen) and
 *	  closed (win.close), as the example of design 4.6 does with print.
 *	- devtypes, sound, media: the types of the devices (btron:dev), a
 *	  tone played on the sound device, the microphone and the camera of
 *	  the kernel's test sources, the mark of their use.
 *	- console, time, channel: `tacl 名前 x y`, btron:time, a channel.
 *	- dynimport, needs, lines: import(), a .js taken in as a text, the
 *	  leave of scripts imported, the lines of an import's errors.
 *	- net: fetch against an HTTP server of the test's own.
 *	- abort, ask, func, content, print, vop: 〈中止〉 and TerminateExecution,
 *	  the panels of ask and tell, 〈機能〉, the shared content, 印刷,
 *	  新版作成 and 実身複製.
 *	- hold, batch, bypass, runlog: the principles of TACL (11.35.7): the
 *	  object held by its link through renaming, moving, 新版作成 and a
 *	  backup restored; changes made as one undone at once; the checks in
 *	  C against a runtime made to say yes; the log of runs.
 *	Skipped when the program object has no executable (BROWSER=0).
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/wm.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <tm/tmonitor.h>
#include <ts/tacl.h>
#include <ts/so.h>
#include <ts/snd.h>
#include <ts/cam.h>
#include <ts/hid.h>
#include <ts/disp.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/tacl/tacl_ids.h"
#include <ts/om.h>
#include <ts/fquit.h>
#include <ts/shc.h>
#include "../../application/backup/bk_arg.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_STICK	71		/* as tests/uprog/svcprog.c */
#define RUN_TMO		600000		/* ms: V8 read in and started under TCG */
#define SAID_TRIES	3000		/* tenths of a second a result is waited for */

#ifdef _X64_
#define TV_ARCH		"x86_64"
#define TV_CC_ARCH	"x64"		/* the platform's name in Claude Code's installer */
#else
#define TV_ARCH		"aarch64"
#define TV_CC_ARCH	"arm64"
#endif

LOCAL BOOL	tv_have = FALSE;
LOCAL BOOL	tv_desk = FALSE;
LOCAL TS_UUID	tv_prog;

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

LOCAL UB	tv_said[64 * 1024];

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, tv_said, (INT)sizeof(tv_said)) > 0 ) ;
	return pos;
}

LOCAL BOOL said_since( UD pos, CONST char *w, INT tries )
{
	INT	t, n = 0, k;

	for ( t = 0; t < tries; t++ ) {
		while ( n < (INT)sizeof(tv_said) - 1 && ( k = tm_log_read(&pos, tv_said + n, (INT)sizeof(tv_said) - 1 - n) ) > 0 ) n += k;
		tv_said[n] = 0;
		if ( has(tv_said, w) ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* A stored object with record 0 */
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
	er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	key = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( key <= 0 ) return (ER)key;
	er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, xml, s_len(xml), &asz);
	ob_cls_obj(key);
	return er;
}

LOCAL UB	tv_xml[8192];
LOCAL char	tv_json[512];

/* A script: a text object, the lines given its paragraphs (each a line of the source) */
LOCAL ER make_script( CONST char *name, CONST char *needs, CONST char *body, TS_UUID *u )
{
	tm_sprintf((UB *)tv_json, (UB *)"{\"name\":\"%s\",\"tessronos\":{\"tacl\":{\"needs\":[%s]}},"
		   "\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}}}", name, needs);
	tm_sprintf(tv_xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document>%s</document></tad>", body);
	return make_object(tv_json, (CONST char *)tv_xml, u);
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

/* tacl started with arg: its process */
LOCAL ID start_tacl( CONST void *arg, SZ argsz )
{
	T_OBCRE	c;
	TS_UUID	pu;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = tv_prog;
	c.arg = arg;
	c.argsz = argsz;
	er = ob_cre_obj(&c, &pu);
	if ( er < E_OK ) {
		tm_printf((UB *)"  tacl cannot be started (%d)\n", (INT)er);
		return (ID)er;
	}
	return knl_prc_of_uuid(&pu);
}

/* The script run once: what it ended with, its result looked for on the console */
LOCAL INT run_once( CONST TS_UUID *scr, CONST char *expect )
{
	UD	pos = log_now();
	ID	pid = start_tacl(scr, sizeof(*scr));
	INT	rc;

	if ( pid <= 0 ) return -1000;
	rc = end_of(pid, RUN_TMO);
	tm_printf((UB *)"  tacl ended with %d\n", rc);
	if ( expect != NULL ) KT_ASSERT(said_since(pos, expect, 50));
	return rc;
}

/* The leave to watch and work other windows, kept in tacl's program object */
LOCAL ER answer_set( CONST char *val )
{
	UB	*j = NULL;
	INT	len, cap = 0, at, n;
	ID	key = ob_opn_obj(&tv_prog, OB_OP_ATRRD | OB_OP_ATRWR);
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
	knl_wmobj_peek_forget_prog(&tv_prog);
	return er;
}

LOCAL BOOL desk_up( void )
{
	TS_UUID	d;
	INT	t;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK && dt_first_win() != NULL ) return TRUE;
	if ( dt_start() < E_OK ) return FALSE;
	tv_desk = TRUE;
	for ( t = 0; t < 600 && ( dt_first_win() == NULL || ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ); t++ ) {
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	if ( !kt_desk_settled() ) return FALSE;
	return (BOOL)( dt_first_win() != NULL && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK );
}

/* The window that says it shows obj, hidden or not: 0 none */
LOCAL INT showing( CONST TS_UUID *obj )
{
	INT	n = knl_wm_nwin(), wid;
	TS_UUID	u;

	for ( wid = 1; wid <= n; wid++ ) {
		if ( wm_obj_shown(wid, &u) && ts_uuid_cmp(&u, obj) == 0 ) return wid;
	}
	return 0;
}

/* ---------------------------------------------------------------- the tests */

LOCAL void test_present( void )
{
	T_OBREF	r;

	KT_ASSERT_ER(ts_str_to_uuid(TACL_PROG_UUID, &tv_prog), E_OK);
	if ( ob_ref_obj(&tv_prog, &r) < E_OK ) KT_SKIP("no program object of tacl");
	tm_printf((UB *)"  tacl: %d records, %d bytes\n", r.nrec, (INT)r.size);
	if ( r.nrec < 2 || r.size < 4096 ) KT_SKIP("tacl has no executable (make BROWSER=1)");
	tv_have = TRUE;
}

LOCAL void test_value( void )
{
	TS_UUID	s;

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_script("kt台本の値", "",
		"<p>// 6 かける 7</p>"
		"<p>const a = [1, 2, 3].map((x) =&gt; x * 2);</p>"
		"<p>export default a.reduce((s, x) =&gt; s + x, 0) * 3 + 6;</p>", &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "tacl: result 42"), 0);
	(void)ob_del_obj(&s);

	/* a script that throws ends with 1 and says why, with its line */
	KT_ASSERT_ER(make_script("kt台本の例外", "",
		"<p>const x = 1;</p>"
		"<p>throw new GoneError(\"kt-gone\", 0);</p>", &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "GoneError: kt-gone"), 1);
	(void)ob_del_obj(&s);
}

LOCAL void test_links( void )
{
	TS_UUID	s, o;
	char	us[40];
	UB	body[512];

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_object("{\"name\":\"kt台本の相手\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>相手</p></document></tad>", &o), E_OK);
	ts_uuid_to_str(&o, us, sizeof(us));
	tm_sprintf(body, (UB *)"<p>const o = <link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a10-8a10-7ac1a0000010\"/>;</p>"
		   "<p>export default [o.name, o.kind, o.read().includes(\"相手\")];</p>", us);
	KT_ASSERT_ER(make_script("kt台本の仮身", "", (CONST char *)body, &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "tacl: result [\"kt台本の相手\",\"文章\",true]"), 0);
	(void)ob_del_obj(&s);
	(void)ob_del_obj(&o);
}

LOCAL INT script_run( CONST char *name, CONST char *needs, CONST char *body, CONST char *expect );

/*
 * Obj.read of an object neither given nor linked from the script, named
 * by its UUID: only with objread declared (object declares it too)
 */
LOCAL void test_objread( void )
{
	TS_UUID	o;
	char	os[40];
	UB	body[512];

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");	/* the panel of the leave objread asks */
	KT_ASSERT_ER(make_object("{\"name\":\"kt読めない相手\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>秘密</p></document></tad>", &o), E_OK);
	ts_uuid_to_str(&o, os, sizeof(os));
	tm_sprintf(body, (UB *)
		"<p>import { obj } from \"btron:obj\";</p>"
		"<p>const o = obj(\"%s\");</p>"
		"<p>let r, l;</p>"
		"<p>try { r = o.read().includes(\"秘密\"); } catch (e) { r = e.name; }</p>"
		"<p>try { l = o.links().length; } catch (e) { l = e.name; }</p>"
		"<p>export default [r, l];</p>", os);
	KT_ASSERT_EQ(script_run("kt読めない", "", (CONST char *)body, "tacl: result [\"DeniedError\",\"DeniedError\"]"), 0);
	KT_ASSERT_EQ(script_run("kt読める", "\"objread\"", (CONST char *)body, "tacl: result [true,0]"), 0);
	(void)ob_del_obj(&o);
}

LOCAL void test_import( void )
{
	TS_UUID	m, s;
	char	us[40];
	UB	body[512];

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_script("kt台本の部品", "", "<p>export const twice = (x) =&gt; x * 2;</p>", &m), E_OK);
	ts_uuid_to_str(&m, us, sizeof(us));
	tm_sprintf(body, (UB *)"<p>import { twice } from <link id=\"%s\" vobjid=\"01a0d8c4-7ac1-7a11-8a11-7ac1a0000011\"/>;</p>"
		   "<p>export default twice(21);</p>", us);
	KT_ASSERT_ER(make_script("kt台本の読込み", "", (CONST char *)body, &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "tacl: result 42"), 0);
	(void)ob_del_obj(&s);

	/* a path is no module: E_PAR */
	KT_ASSERT_ER(make_script("kt台本のパス", "", "<p>import { x } from \"/bin/lib\";</p><p>export default x;</p>", &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "E_PAR"), 1);
	(void)ob_del_obj(&s);
	(void)ob_del_obj(&m);
}

LOCAL void test_device( void )
{
	TS_UUID	s;
	UD	pos;
	char	us[40];
	UB	body[768];

	if ( !tv_have ) KT_SKIP("no tacl");
	ts_uuid_to_str(&ob_uuid_random, us, sizeof(us));
	tm_sprintf(body, (UB *)"<p>const d = <link id=\"%s\" vobjid=\"01a0d8c4-7ac1-7a12-8a12-7ac1a0000012\"/>;</p>"
		   "<p>const b = d.read(1, 16);</p>"
		   "<p>export default [b.length, d.constructor.name, b instanceof Uint8Array];</p>", us);
	KT_ASSERT_ER(make_script("kt台本の乱数", "\"device\"", (CONST char *)body, &s), E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run_once(&s, "tacl: result [16,\"Device\",true]"), 0);
	/* the process shut out of the GPU, the other processes and the system's own, and of the network */
	KT_ASSERT(said_since(pos, "tacl: sandbox 1005a", 1));
	(void)ob_del_obj(&s);

	/*
	 * Reading one without declaring it: DeniedError of the script's own
	 * check, and of the sandbox too where the check is gone round (the
	 * read of every object called on the device): the process is shut
	 * out of the devices, and the call is refused (05-process.md 5.9)
	 */
	tm_sprintf(body, (UB *)"<p>const d = <link id=\"%s\"/>;</p>"
		   "<p>let a = \"none\", b = \"none\";</p>"
		   "<p>try { d.read(1, 16); } catch (e) { a = e.name; }</p>"
		   "<p>try { Object.getPrototypeOf(Object.getPrototypeOf(d)).read.call(d, 1, { max: 16 }); } catch (e) { b = e.name; }</p>"
		   "<p>export default [a, b, d.name.length &gt; 0];</p>", us);
	KT_ASSERT_ER(make_script("kt台本の砂場", "", (CONST char *)body, &s), E_OK);
	pos = log_now();
	KT_ASSERT_EQ(run_once(&s, "tacl: result [\"DeniedError\",\"DeniedError\",true]"), 0);
	KT_ASSERT(said_since(pos, "tacl: sandbox 1005e", 1));
	KT_ASSERT(said_since(pos, "is refused by its sandbox", 1));
	(void)ob_del_obj(&s);

	/* writing a device without declaring it: DeniedError */
	tm_sprintf(body, (UB *)"<p>const d = <link id=\"%s\"/>;</p><p>d.write(1, \"x\");</p>", us);
	KT_ASSERT_ER(make_script("kt台本の拒否", "", (CONST char *)body, &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "DeniedError"), 1);
	(void)ob_del_obj(&s);
}

/* A program object of SVCPROG */
LOCAL ER make_prog( TS_UUID *prog )
{
	CONST char	*meta = "{\"name\":\"ktstick\",\"refCount\":0,"
				"\"tessronos\":{\"exec\":{\"record\":0,\"arch\":\"" TV_ARCH "\"}}}";
	T_OBCRE		c;
	UB		*buf;
	SZ		asz;
	INT		fd, n, total = 0, recno;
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
	fs_close(fd);
	if ( buf != NULL ) Kfree(buf);
	if ( key > 0 ) (void)ob_cls_obj(key);
	if ( er < E_OK ) (void)ob_del_obj(prog);
	return er;
}

LOCAL ID start_app( CONST TS_UUID *prog )
{
	T_OBCRE	c;
	TS_UUID	pu;
	UW	arg[8];
	ER	er;

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_STICK;
	arg[1] = 300;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = *prog;
	c.arg = arg;
	c.argsz = sizeof(arg);
	er = ob_cre_obj(&c, &pu);
	return ( er < E_OK ) ? (ID)er : knl_prc_of_uuid(&pu);
}

/* A window of process pid titled name: its number, 0 none in tries tenths of a second */
LOCAL INT win_of( ID pid, CONST char *name, INT tries )
{
	INT	t, wid, n;
	char	b[64];

	for ( t = 0; t < tries; t++ ) {
		n = knl_wm_nwin();
		for ( wid = 1; wid <= n; wid++ ) {
			if ( wm_obj_maker(wid) == pid && wm_title(wid, b, sizeof(b)) >= 0 && has((CONST UB *)b, name)
			  && s_len(b) == s_len(name) ) {
				return wid;
			}
		}
		tk_dly_tsk(100);
	}
	return 0;
}

LOCAL void test_stick( void )
{
	TS_UUID		app, s, wu, fw;
	T_DTSTICK	a;
	T_WMWIN		w, f;
	ID		apid = 0, tpid;
	INT		wid, fwid = 0, t;
	UD		pos;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	if ( make_prog(&app) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(answer_set("1"), E_OK);	/* allowed already: no panel */
	KT_ASSERT_ER(make_script("kt付箋の台本", "\"read\",\"operate\"",
		"<p>const p = tacl.target.part(\"turn\");</p>"
		"<p>const before = p.value;</p>"
		"<p>await p.push();</p>"
		"<p>export default [tacl.mode, before, p.value];</p>", &s), E_OK);
	pos = log_now();
	apid = start_app(&app);
	KT_ASSERT(apid > 0);
	if ( apid <= 0 || !said_since(pos, "ktstick: up", 200) ) {
		KT_ASSERT(FALSE);
		goto done;
	}
	wid = win_of(apid, "ktstick", 50);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto done;
	KT_ASSERT_ER(wm_obj_uuid(wid, &wu), E_OK);
	knl_memcpy(a.magic, DT_STICK_MAGIC, sizeof(a.magic));
	a.script = s;
	a.win = wu;
	pos = log_now();
	tpid = start_tacl(&a, sizeof(a));
	KT_ASSERT(tpid > 0);
	if ( tpid <= 0 ) goto done;
	KT_ASSERT(said_since(pos, "tacl: result [\"stick\",0,1]", SAID_TRIES));
	/* the 付箋: its own window, subordinate to the one it is stuck on, standing up from its band */
	for ( t = 0; t < 100 && ( fwid = showing(&s) ) <= 0; t++ ) tk_dly_tsk(100);
	KT_ASSERT(fwid > 0);
	if ( fwid > 0 ) {
		KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
		KT_ASSERT_ER(wm_ref(fwid, &f), E_OK);
		KT_ASSERT_EQ(f.parent, wid);
		KT_ASSERT(f.outer.top < w.outer.top && f.outer.bottom > w.outer.top);
		KT_ASSERT_EQ(wm_obj_maker(fwid), tpid);
		/* closed: tacl ends */
		KT_ASSERT_ER(wm_obj_uuid(fwid, &fw), E_OK);
		KT_ASSERT_ER(ob_del_obj(&fw), E_OK);
	}
	KT_ASSERT_EQ(end_of(tpid, 30000), 0);
	KT_ASSERT_ER(ob_del_obj(&wu), E_OK);	/* the program asked to close its window */
	KT_ASSERT_EQ(end_of(apid, 20000), 0);
	apid = 0;
done:
	if ( apid > 0 ) (void)end_of(apid, 1);
	(void)ob_del_obj(&s);
	(void)ob_del_obj(&app);
}

LOCAL void test_unseen( void )
{
	TS_UUID	doc, fig, box, s;
	char	ds[40], fs[40], bs[40];
	UB	xml[1024], body[1024];
	INT	t;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"kt隠す文書\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>memo</p></document></tad>", &doc), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"kt隠す図形\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>", &fig), E_OK);
	ts_uuid_to_str(&doc, ds, sizeof(ds));
	ts_uuid_to_str(&fig, fs, sizeof(fs));
	tm_sprintf(xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a13-8a13-7ac1a0000013\" vobjleft=\"10\" vobjtop=\"10\" vobjright=\"160\" vobjbottom=\"29\"/>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a14-8a14-7ac1a0000014\" vobjleft=\"10\" vobjtop=\"40\" vobjright=\"160\" vobjbottom=\"59\"/>"
		   "</figure></tad>", fs, ds);
	KT_ASSERT_ER(make_object("{\"name\":\"kt隠す一覧\"}", (CONST char *)xml, &box), E_OK);
	ts_uuid_to_str(&box, bs, sizeof(bs));
	tm_sprintf(body, (UB *)
		"<p>import { open } from \"btron:desk\";</p>"
		"<p>import { children } from \"btron:obj\";</p>"
		"<p>const done = [];</p>"
		"<p>for (const doc of await children(<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a15-8a15-7ac1a0000015\"/>)) {</p>"
		"<p>  if (doc.kind !== \"文章\") continue;</p>"
		"<p>  const win = await open(doc, { unseen: true });</p>"
		"<p>  console.log(\"kt opened \" + win.shows.name);</p>"
		"<p>  await win.close();</p>"
		"<p>  done.push(doc.name);</p>"
		"<p>}</p>"
		"<p>export default done;</p>", bs);
	KT_ASSERT_ER(make_script("kt画面に出さない", "\"read\",\"operate\"", (CONST char *)body, &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "tacl: result [\"kt隠す文書\"]"), 0);
	for ( t = 0; t < 50 && showing(&doc) > 0; t++ ) tk_dly_tsk(100);
	KT_ASSERT_EQ(showing(&doc), 0);
	(void)ob_del_obj(&s);
	(void)ob_del_obj(&box);
	(void)ob_del_obj(&fig);
	(void)ob_del_obj(&doc);
}

/* ---------------------------------------------------------------- what the tests below share */

LOCAL UB	tv_body[8192];

/* tacl started with arg; its end code, its result looked for on the console */
LOCAL INT run_arg( CONST void *arg, SZ len, CONST char *expect )
{
	UD	pos = log_now();
	ID	pid = start_tacl(arg, len);
	INT	rc;

	if ( pid <= 0 ) return -1000;
	rc = end_of(pid, RUN_TMO);
	tm_printf((UB *)"  tacl ended with %d\n", rc);
	if ( expect != NULL ) KT_ASSERT(said_since(pos, expect, 50));
	return rc;
}

/* A script made and run once: its end code, after it said expect; the script deleted */
LOCAL INT script_run( CONST char *name, CONST char *needs, CONST char *body, CONST char *expect )
{
	TS_UUID	s;
	INT	rc;

	if ( make_script(name, needs, body, &s) < E_OK ) {
		KT_ASSERT(FALSE);
		return -1000;
	}
	rc = run_once(&s, expect);
	(void)ob_del_obj(&s);
	return rc;
}

/* The parts' layer for this task: what pushes the parts of tacl's panels as the person does */
LOCAL TL	*tv_tl;
LOCAL TS_UUID	tv_ch;
LOCAL ID	tv_port;

LOCAL TL *kt_tl( void )
{
	T_OBCRE	c;

	if ( tv_tl != NULL ) return tv_tl;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &tv_ch) < E_OK ) return NULL;
	tv_port = ob_opn_obj(&tv_ch, OB_OP_READ | OB_OP_WRITE);
	if ( tv_port <= 0 || tl_open(&tv_tl, tv_port) < E_OK ) tv_tl = NULL;
	return tv_tl;
}

/*
 * The push button named name of a window of process pid titled title
 * (NULL any), pushed as the person pushes it: TRUE when one came in
 * tries tenths of a second
 */
LOCAL BOOL push_of( ID pid, CONST char *title, CONST char *name, INT tries )
{
	TL	*t = kt_tl();
	TS_UUID	wu, pu;
	INT	k, wid, n;
	char	b[64];

	if ( t == NULL ) return FALSE;
	for ( k = 0; k < tries; k++ ) {
		n = knl_wm_nwin();
		for ( wid = 1; wid <= n; wid++ ) {
			if ( pid > 0 && wm_obj_maker(wid) != pid ) continue;
			if ( title != NULL && ( wm_title(wid, b, sizeof(b)) < 0 || !has((CONST UB *)b, title) ) ) continue;
			if ( wm_obj_uuid(wid, &wu) < E_OK ) continue;
			if ( tl_part_find(t, &wu, (CONST UB *)name, 0, &pu) < E_OK ) continue;
			if ( tl_part_push(t, &pu, 0) >= E_OK ) {
				INT	g;

				tm_printf((UB *)"  pushed %s of window %d\n", name, wid);
				/*
				 * A panel answered goes: one pushed before its program
				 * waits on it may miss the push, and is pushed again
				 */
				for ( g = 0; g < 20 && tl_alive(&wu); g++ ) tk_dly_tsk(100);
				if ( !tl_alive(&wu) ) return TRUE;
				tm_printf((UB *)"  window %d still there: pushed again\n", wid);
			}
		}
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  no %s to push\n", name);
	return FALSE;
}

/*
 * The panel of the leave a script declares (11.35.3): a run started by
 * its UUID or its name has no 付箋 to keep the leave, and asks each time.
 * A task of the test's own answers 〈許可〉 to every such panel while the
 * tests run, with a parts' layer of its own.
 */
LOCAL volatile BOOL	lv_on;
LOCAL volatile INT	lv_done;
LOCAL volatile INT	lv_count;

LOCAL void leave_task( INT stacd, void *exinf )
{
	T_OBCRE	c;
	TS_UUID	ch, wu, pu;
	TL	*t = NULL;
	ID	port;
	INT	wid, n;
	char	b[64];

	(void)stacd;
	(void)exinf;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) {
		lv_done = 1;
		tk_exd_tsk();
	}
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	if ( port <= 0 || tl_open(&t, port) < E_OK ) t = NULL;
	while ( lv_on && t != NULL ) {
		n = knl_wm_nwin();
		for ( wid = 1; wid <= n; wid++ ) {
			if ( wm_title(wid, b, sizeof(b)) < 0 || s_len(b) != 4 || !has((CONST UB *)b, "TACL") ) continue;
			if ( wm_obj_uuid(wid, &wu) < E_OK ) continue;
			if ( tl_part_find(t, &wu, (CONST UB *)"許可", 0, &pu) < E_OK ) continue;
			if ( tl_part_push(t, &pu, 0) >= E_OK ) {
				lv_count++;
				tm_printf((UB *)"  the leave allowed (%d)\n", lv_count);
			}
		}
		tk_dly_tsk(300);
	}
	if ( t != NULL ) tl_close(t);
	if ( port > 0 ) ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	lv_done = 1;
	tk_exd_tsk();
}

/* The notices of TACL's up now (the desktop's, 11.28: "TACL からの通知") */
LOCAL INT tacl_notes( void )
{
	char	b[64];
	INT	i, wid, n = 0;

	for ( i = 0; ( wid = dt_note_wid(i) ) > 0; i++ ) {
		if ( wm_title(wid, b, sizeof(b)) >= 0 && has((CONST UB *)b, "TACL からの通知") ) n++;
	}
	return n;
}

/* The first notice of TACL's closed as its close box closes it, as the person does: TRUE when it went */
LOCAL BOOL tacl_note_close( void )
{
	char	b[64];
	TS_UUID	wu;
	INT	i, wid, t;

	for ( i = 0; ( wid = dt_note_wid(i) ) > 0; i++ ) {
		if ( wm_title(wid, b, sizeof(b)) < 0 || !has((CONST UB *)b, "TACL からの通知") ) continue;
		if ( wm_obj_uuid(wid, &wu) < E_OK || kt_tl() == NULL || tl_win_close(kt_tl(), &wu) < E_OK ) return FALSE;
		for ( t = 0; t < 20 && tl_alive(&wu); t++ ) tk_dly_tsk(50);
		tm_printf((UB *)"  notice window %d closed\n", wid);
		return !tl_alive(&wu);
	}
	return FALSE;
}

/* No notice of TACL's up within tries tenths of a second */
LOCAL BOOL tacl_notes_gone( INT tries )
{
	INT	t;

	for ( t = 0; t < tries; t++ ) {
		if ( tacl_notes() == 0 ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  %d notices of TACL still up\n", tacl_notes());
	return FALSE;
}

/* A key typed, as the keyboard types it */
LOCAL void hid_key( UINT code )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = HID_EV_KEY_DOWN;
	e.code = code;
	(void)kt_inject(&e);
	tk_dly_tsk(80);
	e.type = HID_EV_KEY_UP;
	(void)kt_inject(&e);
	tk_dly_tsk(80);
}

/* An object this task made opened to every one (rw-rw-rw-), for tacl's process to write */
LOCAL ER all_may_write( CONST TS_UUID *u )
{
	static UB	room[512];
	T_OBPRT		*p = (T_OBPRT *)room;
	ER		er = ob_get_prt(u, p, sizeof(room), NULL);

	if ( er < E_OK ) return er;
	p->mode = 0666;
	return ob_set_prt(u, p);
}

/* A task of the test's own, started with code */
LOCAL ID task_go( FP fn, INT code )
{
	T_CTSK	ct;
	ID	tid;

	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG;
	ct.task = fn;
	ct.itskpri = KT_PRI_HIGH;
	ct.stksz = 128 * 1024;		/* a part pushed is drawn by the task that pushes it: letters of FreeType */
	tid = tk_cre_tsk(&ct);
	if ( tid > 0 ) (void)tk_sta_tsk(tid, code);
	return tid;
}

/* The task that answers the panels of the leave started, for the tests that follow */
LOCAL void test_leave_on( void )
{
	if ( !tv_have ) KT_SKIP("no tacl");
	lv_on = TRUE;
	lv_done = 0;
	KT_ASSERT(task_go((FP)leave_task, 0) > 0);
}

/* ---------------------------------------------------------------- devices */

/*
 * The types of the devices, read from their objects: the screen, the
 * input, the clock, the list of devices, the system, the USB devices,
 * the power (none in QEMU is no failure: an empty list); GPIO, which
 * QEMU has not, an empty list and null; and a device of no type of its
 * own read and written by its records (Device.read, write: the sound
 * device's buffer size).
 */
LOCAL void test_devtypes( void )
{
	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_EQ(script_run("kt台本の型", "\"device\"",
		"<p>import * as d from \"btron:dev\";</p>"
		"<p>const bad = [];</p>"
		"<p>const is = (what, ok) =&gt; { console.log(\"kt \" + what + \" \" + ok); if (!ok) bad.push(what); };</p>"
		"<p>is(\"display\", d.display instanceof d.Display &amp;&amp; typeof d.display.mode === \"object\");</p>"
		"<p>is(\"input\", d.input instanceof d.Input &amp;&amp; typeof d.input.events === \"function\");</p>"
		"<p>is(\"clock\", d.clock instanceof d.Clock &amp;&amp; d.clock.now instanceof Date);</p>"
		"<p>is(\"devlist\", d.devices instanceof d.DeviceList &amp;&amp; d.devices.devices.length &gt; 0);</p>"
		"<p>is(\"system\", d.system instanceof d.System &amp;&amp; Object.keys(d.system.info).length &gt; 0);</p>"
		"<p>const usb = d.all(\"usb\");</p>"
		"<p>is(\"usb\", usb.length &gt; 0 &amp;&amp; usb.every((u) =&gt; u instanceof d.Usb &amp;&amp; typeof u.info === \"object\"));</p>"
		"<p>console.log(\"kt usb \" + usb.map((u) =&gt; u.vid + \":\" + u.pid).join(\" \"));</p>"
		"<p>const pw = d.all(\"power\");</p>"
		"<p>is(\"power\", pw.every((p) =&gt; p instanceof d.Power &amp;&amp; typeof p.state === \"object\"));</p>"
		"<p>console.log(\"kt power \" + pw.length);</p>"
		"<p>is(\"gpio\", d.all(\"gpio\").length === 0 &amp;&amp; d.gpio === null);</p>"
		"<p>const s = d.sound;</p>"
		"<p>is(\"sound\", s instanceof d.Sound &amp;&amp; s instanceof d.Device);</p>"
		"<p>const mix = () =&gt; { const v = new DataView(s.read(26, 0).buffer); return [v.getUint32(0, true), v.getUint32(4, true), v.getUint32(8, true)]; };</p>"
		"<p>const set = (l, r, m) =&gt; { const b = new DataView(new ArrayBuffer(36)); b.setUint32(24, l, true); b.setUint32(28, r, true); b.setUint32(32, m, true); s.write(27, b); };</p>"
		"<p>const was = mix(), want = was[0] === 77 ? 76 : 77;</p>"
		"<p>set(want, want, was[2]);</p>"
		"<p>const now = mix();</p>"
		"<p>set(was[0], was[1], was[2]);</p>"
		"<p>console.log(\"kt mixer \" + was + \" then \" + now + \" back \" + mix());</p>"
		"<p>is(\"rw\", now[0] === want &amp;&amp; now[1] === want &amp;&amp; mix()[0] === was[0]);</p>"
		"<p>let bad2 = \"none\";</p>"
		"<p>try { d.all(\"nothing\"); } catch (e) { bad2 = e.name; }</p>"
		"<p>is(\"kind\", bad2 === \"TaclError\");</p>"
		"<p>export default bad.length ? bad : \"ok\";</p>", "tacl: result \"ok\""), 0);
}

/*
 * The sound device: a tone played, every byte taken by the device (the
 * QEMU machine's USB audio, its output nothing); stopped while it
 * plays; tacl's volume in the mixer set and read back. Without device
 * declared, DeniedError.
 */
LOCAL void test_sound( void )
{
	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_EQ(script_run("kt台本の音", "\"device\"",
		"<p>import { sound, Sound } from \"btron:dev\";</p>"
		"<p>import { sleep } from \"btron:time\";</p>"
		"<p>const pcm = Sound.tone(880, 200, 48000);</p>"
		"<p>const r = await sound.play(pcm, { rate: 48000, channels: 1 });</p>"
		"<p>console.log(\"kt played \" + r.bytes);</p>"
		"<p>const long = sound.play(Sound.tone(440, 5000, 48000), { rate: 48000 });</p>"
		"<p>await sleep(500);</p>"
		"<p>sound.volume = 80;</p>"
		"<p>await sleep(200);</p>"
		"<p>const v = sound.volume;</p>"
		"<p>sound.stop();</p>"
		"<p>const s = await long;</p>"
		"<p>sound.volume = 100;</p>"
		"<p>export default [r.bytes === pcm.length * 2, r.stopped, s.stopped, v];</p>",
		"tacl: result [true,false,true,80]"), 0);
	KT_ASSERT_EQ(script_run("kt台本の音の拒否", "",
		"<p>import { sound, Sound } from \"btron:dev\";</p>"
		"<p>await sound.play(Sound.tone(440, 10));</p>", "DeniedError"), 1);
}

LOCAL volatile BOOL	tv_feed;
LOCAL UB		tv_snd_in[4800 * 4];
LOCAL UB		tv_frame[64 * 48 * 2];

/* A tenth of a second of the microphone, left 1000 and right 3000, every tenth of a second */
LOCAL void mic_feeder( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	while ( tv_feed ) {
		knl_snd_feed(tv_snd_in, 4800, 2);
		tk_dly_tsk(100);
	}
	tk_exd_tsk();
}

LOCAL void cam_feeder( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	while ( tv_feed ) {
		knl_cam_feed(tv_frame, sizeof(tv_frame));
		tk_dly_tsk(100);
	}
	tk_exd_tsk();
}

/*
 * The microphone: the sound device's test input (knl_snd_loopback) fed
 * left 1000 and right 3000; 0.2 s recorded at 16 kHz mono are 3200
 * samples, each the mean, 2000. The camera: the kernel's own (knl_cam_
 * loopback, YUY2 64 x 48) fed frames of brightness 200; one picture.
 * While each is used a notice of the desktop's (11.28) says so, and is
 * taken back when it is done with. Without device declared, DeniedError:
 * the camera and the microphone need it to be read.
 *
 * The mark while the microphone records for long: closed by the person
 * meanwhile, it is up again; the run done, it is gone. A run ended from
 * outside while it records leaves none up: the desktop takes back the
 * notices of a process that has ended.
 */
LOCAL void test_media( void )
{
	TS_UUID	s;
	UD	pos;
	ID	tid, pid;
	INT	i;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	for ( i = 0; i < 4800; i++ ) {
		tv_snd_in[i * 4] = (UB)( 1000 & 0xff );
		tv_snd_in[i * 4 + 1] = (UB)( 1000 >> 8 );
		tv_snd_in[i * 4 + 2] = (UB)( 3000 & 0xff );
		tv_snd_in[i * 4 + 3] = (UB)( 3000 >> 8 );
	}
	knl_snd_loopback(TRUE);
	tv_feed = TRUE;
	tid = task_go((FP)mic_feeder, 0);
	KT_ASSERT(tid > 0);
	pos = log_now();
	KT_ASSERT_EQ(script_run("kt台本のマイク", "\"device\"",
		"<p>import { mic } from \"btron:dev\";</p>"
		"<p>const r = await mic.record(200, { rate: 16000, channels: 1 });</p>"
		"<p>console.log(\"kt recorded \" + r.samples.length + \" first \" + r.samples[0]);</p>"
		"<p>export default [r.rate, r.samples.length, r.samples.every((v) =&gt; v === 2000)];</p>",
		"tacl: result [16000,3200,true]"), 0);
	KT_ASSERT(said_since(pos, "notice 1 shown: マイクを使っています", 50));
	KT_ASSERT(tacl_notes_gone(30));

	KT_ASSERT_ER(make_script("kt台本の印", "\"device\"",
		"<p>import { mic } from \"btron:dev\";</p>"
		"<p>const r = await mic.record(8000, { rate: 16000, channels: 1 });</p>"
		"<p>export default r.samples.length;</p>", &s), E_OK);
	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	KT_ASSERT(said_since(pos, "notice 1 shown: マイクを使っています", SAID_TRIES));
	KT_ASSERT_EQ(tacl_notes(), 1);
	pos = log_now();
	KT_ASSERT(tacl_note_close());
	KT_ASSERT(said_since(pos, "notice 1 shown: マイクを使っています", 50));
	KT_ASSERT_EQ(tacl_notes(), 1);
	KT_ASSERT_EQ(end_of(pid, RUN_TMO), 0);
	KT_ASSERT(tacl_notes_gone(30));

	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	KT_ASSERT(said_since(pos, "notice 1 shown: マイクを使っています", SAID_TRIES));
	KT_ASSERT_ER(ts_ter_prc(pid, TS_ABORT_TERM), E_OK);
	(void)end_of(pid, 10000);
	KT_ASSERT(said_since(pos, "notice 1: its process ended", 50));
	KT_ASSERT(tacl_notes_gone(30));
	(void)ob_del_obj(&s);
	tv_feed = FALSE;
	tk_dly_tsk(300);
	knl_snd_loopback(FALSE);

	for ( i = 0; i < 64 * 48; i++ ) {
		tv_frame[i * 2] = 200;
		tv_frame[i * 2 + 1] = 128;
	}
	knl_cam_loopback(TRUE);
	tv_feed = TRUE;
	tid = task_go((FP)cam_feeder, 0);
	KT_ASSERT(tid > 0);
	pos = log_now();
	KT_ASSERT_EQ(script_run("kt台本のカメラ", "\"device\"",
		"<p>import { camera, Camera } from \"btron:dev\";</p>"
		"<p>const p = await camera.shoot();</p>"
		"<p>export default [camera instanceof Camera, p.width, p.height, p.format, p.data.length, p.data[0]];</p>",
		"tacl: result [true,64,48,\"yuy2\",6144,200]"), 0);
	KT_ASSERT(said_since(pos, "notice 1 shown: カメラを使っています", 50));
	KT_ASSERT(tacl_notes_gone(30));
	KT_ASSERT_EQ(script_run("kt台本のカメラの拒否", "",
		"<p>import { camera } from \"btron:dev\";</p>"
		"<p>await camera.shoot();</p>", "DeniedError"), 1);
	tv_feed = FALSE;
	tk_dly_tsk(300);
	knl_cam_loopback(FALSE);
}

/* ---------------------------------------------------------------- the console, time, channels */

/* `tacl 名前 x y` at the console: the words after the command are tacl's argument, a line of them */
LOCAL void test_console( void )
{
	TS_UUID	s;
	CONST char	*line = "kt台本の引数 x y";

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_script("kt台本の引数", "", "<p>export default [tacl.mode, tacl.args];</p>", &s), E_OK);
	KT_ASSERT_EQ(run_arg(line, s_len(line) + 1, "tacl: result [\"once\",[\"x\",\"y\"]]"), 0);
	(void)ob_del_obj(&s);
	line = "kt台本のない名前";
	KT_ASSERT_EQ(run_arg(line, s_len(line) + 1, "tacl: no such script"), 2);
}

LOCAL void test_time( void )
{
	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_EQ(script_run("kt台本の時間", "",
		"<p>import { sleep, now, until } from \"btron:time\";</p>"
		"<p>const t0 = Date.now();</p>"
		"<p>await sleep(300);</p>"
		"<p>const a = Date.now() - t0;</p>"
		"<p>await until(new Date(Date.now() + 200));</p>"
		"<p>const b = Date.now() - t0;</p>"
		"<p>let late = \"none\";</p>"
		"<p>try { await sleep(5000, { signal: AbortSignal.timeout(100) }); } catch (e) { late = e.name; }</p>"
		"<p>const c = new AbortController();</p>"
		"<p>setTimeout(() =&gt; c.abort(), 50);</p>"
		"<p>let ab = \"none\";</p>"
		"<p>try { await sleep(5000, { signal: c.signal }); } catch (e) { ab = e.name; }</p>"
		"<p>export default [a &gt;= 280, b &gt;= 480, now() instanceof Date, late, ab, Date.now() - t0 &lt; 3000];</p>",
		"tacl: result [true,true,true,\"TimeoutError\",\"AbortError\",true]"), 0);
}

/* A channel's message sent and received by the script */
LOCAL void test_channel( void )
{
	T_OBCRE	c;
	TS_UUID	ch;
	char	us[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &ch), E_OK);
	KT_ASSERT_ER(all_may_write(&ch), E_OK);
	ts_uuid_to_str(&ch, us, sizeof(us));
	tm_sprintf(tv_body, (UB *)"<p>const ch = <link id=\"%s\"/>;</p>"
		   "<p>ch.send(\"kt-ch\");</p>"
		   "<p>const m = await ch.receive({ as: \"text\", timeout: 5000 });</p>"
		   "<p>let none = \"none\";</p>"
		   "<p>try { await ch.receive({ timeout: 200 }); } catch (e) { none = e.name; }</p>"
		   "<p>export default [ch.constructor.name, m, none];</p>", us);
	KT_ASSERT_EQ(script_run("kt台本の通信", "", (CONST char *)tv_body,
		"tacl: result [\"Channel\",\"kt-ch\",\"TimeoutError\"]"), 0);
	(void)ob_del_obj(&ch);
}

/* ---------------------------------------------------------------- import */

/*
 * import() of a link, of a btron: module; a path refused. A text taken in
 * by ファイル変換 (a .js file as a text: its lines paragraphs, tabs,
 * empty lines and the half width marks kept) imported by its link, and
 * run as the main script.
 */
LOCAL void test_dynimport( void )
{
	TS_UUID	m, f;
	char	us[40], fs[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_script("kt動的な部品", "", "<p>export const twice = (x) =&gt; x * 2;</p>", &m), E_OK);
	ts_uuid_to_str(&m, us, sizeof(us));
	tm_sprintf(tv_body, (UB *)
		   "<p>const m = await import(<link id=\"%s\" vobjid=\"01a0d8c4-7ac1-7a16-8a16-7ac1a0000016\"/>);</p>"
		   "<p>const b = await import(\"btron:time\");</p>"
		   "<p>let p = \"none\";</p>"
		   "<p>try { await import(\"/bin/lib\"); } catch (e) { p = e.name + \" \" + e.code; }</p>"
		   "<p>export default [m.twice(4), typeof b.sleep, p.startsWith(\"TaclError\")];</p>", us);
	KT_ASSERT_EQ(script_run("kt動的なimport", "", (CONST char *)tv_body, "tacl: result [8,\"function\",true]"), 0);

	/* a .js file taken in as a text */
	KT_ASSERT_ER(make_object("{\"name\":\"kt取込み.js\",\"tessronos\":{\"file\":{\"name\":\"kt取込み.js\",\"mediatype\":\"text/javascript\"}},"
		"\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}}}",
		"<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"kt取込み.js\">\n<document>\n"
		"<p>// a file: its tabs, empty lines and marks as they were</p>\n"
		"<p>export function mark(s) {</p>\n"
		"<p><tab/>const o = { a: [1, 2], b: &quot;x&lt;y&gt;&amp;z&quot; };</p>\n"
		"<p></p>\n"
		"<p><tab/>return `${s}|${o.a.length}|${o.b}|${&apos;\\t&apos;.length}`;</p>\n"
		"<p>}</p>\n"
		"<p>export default mark(&quot;main&quot;);</p>\n"
		"</document>\n</tad>\n", &f), E_OK);
	ts_uuid_to_str(&f, fs, sizeof(fs));
	tm_sprintf(tv_body, (UB *)
		   "<p>import { mark } from <link id=\"%s\" vobjid=\"01a0d8c4-7ac1-7a17-8a17-7ac1a0000017\"/>;</p>"
		   "<p>export default mark(\"kt\");</p>", fs);
	KT_ASSERT_EQ(script_run("kt取込みのimport", "", (CONST char *)tv_body, "tacl: result \"kt|2|x<y>&z|1\""), 0);
	KT_ASSERT_EQ(run_once(&f, "tacl: result \"main|2|x<y>&z|1\""), 0);
	(void)ob_del_obj(&f);
	(void)ob_del_obj(&m);
}

/*
 * The leave of scripts imported: one that needs network, imported by a
 * main script that does not declare it, DeniedError naming it; by one
 * that does, it runs. The same for import().
 */
LOCAL void test_needs( void )
{
	TS_UUID	m;
	char	us[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_script("kt網の部品", "\"network\"", "<p>export const n = 7;</p>", &m), E_OK);
	ts_uuid_to_str(&m, us, sizeof(us));
	tm_sprintf(tv_body, (UB *)"<p>import { n } from <link id=\"%s\"/>;</p><p>export default n;</p>", us);
	KT_ASSERT_EQ(script_run("kt許可の和", "\"read\"", (CONST char *)tv_body, "「network」の許可を要りますが"), 1);
	KT_ASSERT_EQ(script_run("kt許可の和2", "\"read\",\"network\"", (CONST char *)tv_body, "tacl: result 7"), 0);
	tm_sprintf(tv_body, (UB *)"<p>let e = \"none\";</p>"
		   "<p>try { await import(<link id=\"%s\"/>); } catch (x) { e = x.name; }</p><p>export default e;</p>", us);
	KT_ASSERT_EQ(script_run("kt許可の和3", "", (CONST char *)tv_body, "tacl: result \"DeniedError\""), 0);
	(void)ob_del_obj(&m);
}

/*
 * An error of an import said with the line of a script: a path refused
 * at the line of the import; a module that throws as it is evaluated,
 * its own line; a module that cannot be read as JavaScript, its line.
 */
LOCAL void test_lines( void )
{
	TS_UUID	m, x;
	char	us[40], xs[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_EQ(script_run("kt行のパス", "",
		"<p>const a = 1;</p>"
		"<p>import { y } from \"/bin/lib\";</p>"
		"<p>export default a;</p>", "(kt行のパス 2行)"), 1);
	KT_ASSERT_ER(make_script("kt行の部品", "", "<p>export const a = 1;</p><p></p><p>throw new GoneError(\"kt-line\", 0);</p>", &m), E_OK);
	ts_uuid_to_str(&m, us, sizeof(us));
	tm_sprintf(tv_body, (UB *)"<p>import { a } from <link id=\"%s\"/>;</p><p>export default a;</p>", us);
	KT_ASSERT_EQ(script_run("kt行の主", "", (CONST char *)tv_body, "(kt行の部品 3行)"), 1);
	KT_ASSERT_ER(make_script("kt行の構文", "", "<p>export const b = 1;</p><p>const = ;</p>", &x), E_OK);
	ts_uuid_to_str(&x, xs, sizeof(xs));
	tm_sprintf(tv_body, (UB *)"<p>// the import</p><p>import { b } from <link id=\"%s\"/>;</p><p>export default b;</p>", xs);
	KT_ASSERT_EQ(script_run("kt行の主2", "", (CONST char *)tv_body, "(kt行の構文 2行)"), 1);
	/* a link to an object that is gone: the import's line */
	(void)ob_del_obj(&x);
	KT_ASSERT_EQ(script_run("kt行の主3", "", (CONST char *)tv_body, "(kt行の主3 2行)"), 1);
	(void)ob_del_obj(&m);
}

/* ---------------------------------------------------------------- 〈中止〉 */

/*
 * A run once shows the panel with the script's name and 〈中止〉: pushed
 * while the script waits, the wait ends with AbortError and tacl with 3;
 * pushed while it computes without coming back, it is stopped 2 s later
 * (TerminateExecution), also 3.
 */
LOCAL void test_abort( void )
{
	TS_UUID	s;
	ID	pid;
	UD	pos;
	SYSTIM	t0, t1;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make_script("kt中止の待ち", "",
		"<p>import { sleep } from \"btron:time\";</p>"
		"<p>console.log(\"kt waiting\");</p>"
		"<p>try { await sleep(600000); } catch (e) { console.log(\"kt aborted \" + e.name + \" \" + tacl.signal.aborted); throw e; }</p>", &s), E_OK);
	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(said_since(pos, "kt waiting", SAID_TRIES));
		KT_ASSERT(win_of(pid, "TACL", 50) > 0);
		KT_ASSERT(push_of(pid, "TACL", "中止", 50));
		KT_ASSERT_EQ(end_of(pid, 30000), 3);
		KT_ASSERT(said_since(pos, "kt aborted AbortError true", 50));
		KT_ASSERT_EQ(win_of(pid, "TACL", 1), 0);
	}
	(void)ob_del_obj(&s);

	KT_ASSERT_ER(make_script("kt中止の計算", "",
		"<p>console.log(\"kt spinning\");</p>"
		"<p>let n = 0;</p>"
		"<p>for (;;) { n++; }</p>", &s), E_OK);
	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(said_since(pos, "kt spinning", SAID_TRIES));
		tk_dly_tsk(500);
		(void)tk_get_otm(&t0);
		KT_ASSERT(push_of(pid, "TACL", "中止", 50));
		KT_ASSERT_EQ(end_of(pid, 30000), 3);
		(void)tk_get_otm(&t1);
		tm_printf((UB *)"  stopped in %d ms\n", (INT)( t1.lo - t0.lo ));
		KT_ASSERT((INT)( t1.lo - t0.lo ) >= 1500);
		KT_ASSERT(said_since(pos, "止めました", 50));
	}
	(void)ob_del_obj(&s);
}

/* ---------------------------------------------------------------- the desktop's panels */

/* ask answered 〈はい〉 and tell 〈了解〉, pushed as the person pushes them; then ask 〈いいえ〉 */
LOCAL void test_ask( void )
{
	TS_UUID	s;
	ID	pid;
	UD	pos;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make_script("kt台本の問い", "",
		"<p>import { ask, tell } from \"btron:desk\";</p>"
		"<p>const a = await ask(\"kt一つ目\");</p>"
		"<p>await tell(\"kt知らせ\");</p>"
		"<p>const b = await ask(\"kt二つ目\");</p>"
		"<p>export default [a, b];</p>", &s), E_OK);
	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(push_of(pid, "TACL", "はい", SAID_TRIES));
		KT_ASSERT(push_of(pid, "TACL", "了解", 100));
		KT_ASSERT(push_of(pid, "TACL", "いいえ", 100));
		KT_ASSERT_EQ(end_of(pid, 30000), 0);
		KT_ASSERT(said_since(pos, "tacl: result [true,false]", 50));
	}
	(void)ob_del_obj(&s);
}

/*
 * 〈機能〉: the script puts an item on the window of "ktstick" and waits
 * for its call; the person's choosing it is made here (knl_wmfunc_call
 * with the item's code); the call ends well.
 */
LOCAL void test_func( void )
{
	TS_UUID		app, s;
	T_OBWFITEM	it;
	ID		apid = 0, tpid;
	INT		wid, i, t, kcall = 0;
	UD		pos;
	BOOL		found = FALSE;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	if ( make_prog(&app) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_script("kt台本の機能", "\"read\",\"operate\"",
		"<p>import { find } from \"btron:win\";</p>"
		"<p>import { add } from \"btron:func\";</p>"
		"<p>const w = await find({ title: \"ktstick\" });</p>"
		"<p>const item = await add(w, \"kt機能v8\");</p>"
		"<p>console.log(\"kt item added\");</p>"
		"<p>let got = \"none\";</p>"
		"<p>for await (const c of item) { got = typeof c.text; c.end(true); break; }</p>"
		"<p>item.remove();</p>"
		"<p>export default got;</p>", &s), E_OK);
	pos = log_now();
	apid = start_app(&app);
	KT_ASSERT(apid > 0);
	if ( apid <= 0 || !said_since(pos, "ktstick: up", 200) ) goto done;
	wid = win_of(apid, "ktstick", 50);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto done;
	pos = log_now();
	tpid = start_tacl(&s, sizeof(s));
	KT_ASSERT(tpid > 0);
	if ( tpid <= 0 ) goto done;
	KT_ASSERT(said_since(pos, "kt item added", SAID_TRIES));
	for ( t = 0; t < 50 && !found; t++ ) {
		for ( i = 0; knl_wmfunc_item(wid, i, &it) >= E_OK; i++ ) {
			if ( has(it.name, "kt機能v8") ) {
				found = TRUE;
				break;
			}
		}
		if ( !found ) tk_dly_tsk(100);
	}
	KT_ASSERT(found);
	if ( found ) {
		KT_ASSERT_EQ(it.pid, tpid);
		KT_ASSERT_ER(knl_wmfunc_call(wid, it.code, NULL, 0, OB_BY_PERSON, &kcall), E_OK);
	}
	KT_ASSERT_EQ(end_of(tpid, 60000), 0);
	KT_ASSERT(said_since(pos, "tacl: result \"function\"", 50));
	{
		TS_UUID	wu;

		if ( wm_obj_uuid(wid, &wu) >= E_OK ) (void)ob_del_obj(&wu);
	}
	KT_ASSERT_EQ(end_of(apid, 20000), 0);
	apid = 0;
done:
	if ( apid > 0 ) (void)end_of(apid, 1);
	(void)ob_del_obj(&s);
	(void)ob_del_obj(&app);
}

/* ---------------------------------------------------------------- content, print, 仮身操作 */

/*
 * A document of the test person's: the editor and the desktop work for
 * the person and save into it, and one the test task makes alone is the
 * system's, rw-r--r--, read only to them
 */
LOCAL ER make_doc( CONST char *name, CONST char *paras, TS_UUID *u )
{
	ER	er;

	tm_sprintf((UB *)tv_json, (UB *)"{\"name\":\"%s\"}", name);
	tm_sprintf(tv_xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document>%s</document></tad>", paras);
	knl_ob_make_for_person(TRUE);
	er = make_object(tv_json, (CONST char *)tv_xml, u);
	knl_ob_make_for_person(FALSE);
	return er;
}

/*
 * The content of 基本文章編集's window (its shared content): the
 * paragraphs' elements and their letters, one found by its ID and by a
 * point in its box, every element changed since 0 and none since the
 * serial now, nothing selected.
 */
LOCAL void test_content( void )
{
	TS_UUID	doc;
	char	ds[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_doc("kt中身の文書", "<p>alpha</p><p>beta</p>", &doc), E_OK);
	ts_uuid_to_str(&doc, ds, sizeof(ds));
	tm_sprintf(tv_body, (UB *)
		"<p>import { open } from \"btron:desk\";</p>"
		"<p>import { content } from \"btron:content\";</p>"
		"<p>import { sleep } from \"btron:time\";</p>"
		"<p>const w = await open(<link id=\"%s\"/>, { unseen: true });</p>"
		"<p>let c = null;</p>"
		"<p>for (let i = 0; i &lt; 50 &amp;&amp; (c === null || c.serial === 0); i++) { c = content(w); if (c === null || c.serial === 0) await sleep(200); }</p>"
		"<p>const ps = c.elements().filter((e) =&gt; e.kind === \"text\");</p>"
		"<p>console.log(\"kt head \" + JSON.stringify(c.head));</p>"
		"<p>const texts = ps.map((e) =&gt; e.text.trim());</p>"
		"<p>const one = c.byId(ps[0].id);</p>"
		"<p>const b = ps[0].box;</p>"
		"<p>const at = b === null ? \"nobox\" : c.at(b[0] + 1, b[1] + 1).some((e) =&gt; e.id === ps[0].id);</p>"
		"<p>const reg = b === null ? \"nobox\" : c.region(b[0], b[1], b[2], b[3]).some((e) =&gt; e.id === ps[0].id);</p>"
		"<p>const r = [texts, one !== null &amp;&amp; one.id === ps[0].id, at, reg, c.changedSince(0).length &gt; 0, c.changedSince(c.serial).length, c.selection().length, c.xml.includes(\"beta\")];</p>"
		"<p>c.close();</p>"
		"<p>await w.close();</p>"
		"<p>export default r;</p>", ds);
	KT_ASSERT_EQ(script_run("kt台本の中身", "\"read\",\"operate\"", (CONST char *)tv_body,
		"tacl: result [[\"alpha\",\"beta\"],true,true,true,true,0,0,true]"), 0);
	(void)ob_del_obj(&doc);
}

/*
 * The content changed through its window (edit): a paragraph replaced
 * and 〈取消〉 asked, as operations of 基本文章編集's own; the object's
 * record written while the window shows it, BusyError; without edit
 * declared, DeniedError
 */
LOCAL void test_edit( void )
{
	TS_UUID	doc;
	char	ds[40];
	static CONST char	tail[] =
		"<p>const ps = c.elements().filter((e) =&gt; e.kind === \"text\");</p>"
		"<p>let a = \"none\";</p>"
		"<p>try { await c.replace(ps[0], \"&lt;p&gt;gamma&lt;/p&gt;\"); a = \"ok\"; } catch (e) { a = e.name; }</p>"
		"<p>void c.head;</p>"
		"<p>const x1 = c.xml.includes(\"gamma\") &amp;&amp; !c.xml.includes(\"alpha\");</p>"
		"<p>let u = \"none\";</p>"
		"<p>if (a === \"ok\") { try { await c.undo(); u = \"ok\"; } catch (e) { u = e.name; } }</p>"
		"<p>void c.head;</p>"
		"<p>const x2 = c.xml.includes(\"alpha\");</p>"
		"<p>let b = \"none\";</p>"
		"<p>try { w.shows.write(0, \"x\"); b = \"ok\"; } catch (e) { b = e.name; }</p>"
		"<p>c.close();</p>"
		"<p>await w.close();</p>"
		"<p>export default [a, x1, u, x2, b];</p>";

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_doc("kt書き換える文書", "<p>alpha</p><p>beta</p>", &doc), E_OK);
	ts_uuid_to_str(&doc, ds, sizeof(ds));
	tm_sprintf(tv_body, (UB *)
		"<p>import { open } from \"btron:desk\";</p>"
		"<p>import { sleep } from \"btron:time\";</p>"
		"<p>const w = await open(<link id=\"%s\"/>, { unseen: true });</p>"
		"<p>let c = null;</p>"
		"<p>for (let i = 0; i &lt; 50 &amp;&amp; (c === null || c.serial === 0); i++) { c = w.content(); if (c === null || c.serial === 0) await sleep(200); }</p>"
		"%s", ds, tail);
	KT_ASSERT_EQ(script_run("kt台本の書換え", "\"read\",\"operate\",\"edit\",\"object\"", (CONST char *)tv_body,
		"tacl: result [\"ok\",true,\"ok\",true,\"BusyError\"]"), 0);
	KT_ASSERT_EQ(script_run("kt台本の書換えの拒否", "\"read\",\"operate\"", (CONST char *)tv_body,
		"tacl: result [\"DeniedError\",false,\"none\",true,\"DeniedError\"]"), 0);
	(void)ob_del_obj(&doc);
}

/*
 * 印刷 of 基本文章編集's window as the person does it: 〈書式〉〈印刷...〉
 * chosen in its menu (tl_menu_choose), 〈印刷〉 of 基本印刷's panel
 * 印刷設定 pushed; 基本印刷 says it printed.
 */
LOCAL void test_print( void )
{
	TS_UUID	doc;
	char	ds[40];
	UD	pos;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_doc("kt印刷の文書", "<p>print me</p>", &doc), E_OK);
	ts_uuid_to_str(&doc, ds, sizeof(ds));
	tm_sprintf(tv_body, (UB *)
		"<p>import { open, print } from \"btron:desk\";</p>"
		"<p>const w = await open(<link id=\"%s\"/>);</p>"
		"<p>await print(w);</p>"
		"<p>await w.close();</p>"
		"<p>export default \"printed\";</p>", ds);
	pos = log_now();
	KT_ASSERT_EQ(script_run("kt台本の印刷", "\"read\",\"operate\"", (CONST char *)tv_body, "tacl: result \"printed\""), 0);
	KT_ASSERT(said_since(pos, "bprint:", 50));
	(void)ob_del_obj(&doc);
}

/*
 * print of the programs whose 印刷 item has the code print as well
 * (docs/design/10-display.md 10.11.5): スライド (the sample of
 * 実時間TADデモ) and 予定表 (its sample, the month shown), each through
 * its menu and 基本印刷's 〈印刷〉 as the person does it, then closed by
 * the item close of its menu (a slide's window has no close box)
 */
LOCAL void test_print_apps( void )
{
	static CONST struct {
		CONST char	*obj;
		CONST char	*what;
		CONST char	*said;
	} apps[] = {
		{ "72c584f2-af6c-45cb-8dfc-3f181d13cd0a", "slide", "slide: print asked" },
		{ "019d6f00-1a2b-7c3d-8e4f-a1b2c3d4e5f6", "calendar", "calendar: print asked" },
	};
	TS_UUID	u;
	T_OBREF	r;
	UD	pos;
	INT	i;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);
	for ( i = 0; i < (INT)( sizeof(apps) / sizeof(apps[0]) ); i++ ) {
		if ( ts_str_to_uuid(apps[i].obj, &u) < E_OK || ob_ref_obj(&u, &r) < E_OK ) {
			tm_printf((UB *)"  %s: the sample is not on this disk\n", apps[i].what);
			continue;
		}
		tm_sprintf(tv_body, (UB *)
			"<p>import { open, print } from \"btron:desk\";</p>"
			"<p>const w = await open(<link id=\"%s\"/>);</p>"
			"<p>await print(w);</p>"
			"<p>await w.menu(\"close\");</p>"
			"<p>await w.gone({ timeout: 30000 });</p>"
			"<p>export default \"printed\";</p>", apps[i].obj);
		pos = log_now();
		tm_printf((UB *)"  %s\n", apps[i].what);
		KT_ASSERT_EQ(script_run("kt台本のアプリの印刷", "\"read\",\"operate\"", (CONST char *)tv_body,
					"tacl: result \"printed\""), 0);
		KT_ASSERT(said_since(pos, apps[i].said, 50));
		KT_ASSERT(said_since(pos, "bprint: printed (0)", 50));
	}
}

/*
 * 新版作成 of a link, its copy's link put in the box; 実身複製, the name
 * asked in the desktop's panel answered with Enter, the copy put in the
 * box with place.
 */
LOCAL void test_vop( void )
{
	TS_UUID	doc, box, s;
	char	ds[40], bs[40];
	ID	pid;
	UD	pos;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make_doc("kt版の文書", "<p>v1</p>", &doc), E_OK);
	ts_uuid_to_str(&doc, ds, sizeof(ds));
	tm_sprintf(tv_xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a18-8a18-7ac1a0000018\" vobjleft=\"10\" vobjtop=\"10\" vobjright=\"160\" vobjbottom=\"29\"/>"
		   "</figure></tad>", ds);
	KT_ASSERT_ER(make_object("{\"name\":\"kt版の一覧\"}", (CONST char *)tv_xml, &box), E_OK);
	KT_ASSERT_ER(all_may_write(&box), E_OK);
	ts_uuid_to_str(&box, bs, sizeof(bs));
	tm_sprintf(tv_body, (UB *)
		"<p>import { newVersion, duplicate, place, children } from \"btron:obj\";</p>"
		"<p>const box = <link id=\"%s\"/>, doc = <link id=\"%s\"/>;</p>"
		"<p>const nv = await newVersion(doc, { in: box });</p>"
		"<p>const a = children(box).some((o) =&gt; o.uuid === nv.uuid);</p>"
		"<p>console.log(\"kt new version \" + nv.name);</p>"
		"<p>const dup = await duplicate(doc);</p>"
		"<p>place(box, dup);</p>"
		"<p>const b = children(box).some((o) =&gt; o.uuid === dup.uuid);</p>"
		"<p>const r = [nv.name, nv.uuid !== doc.uuid, a, dup.name, b, dup.read().includes(\"v1\")];</p>"
		"<p>export default r;</p>", bs, ds);
	KT_ASSERT_ER(make_script("kt台本の仮身操作", "\"object\"", (CONST char *)tv_body, &s), E_OK);
	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(said_since(pos, "kt new version", SAID_TRIES));
		tk_dly_tsk(1500);		/* the panel of the name */
		hid_key(0x28);
		KT_ASSERT_EQ(end_of(pid, 60000), 0);
		KT_ASSERT(said_since(pos, "tacl: result [\"kt版の文書\",true,true,\"kt版の文書のコピー\",true,true]", 50));
	}
	(void)ob_del_obj(&s);
	{
		/* the copies, linked from the box alone, go with it */
		TS_UUID	l[8];
		INT	n = 0, i;

		(void)ob_lst_lnk(&box, NULL, l, 8, &n);
		(void)ob_del_obj(&box);
		for ( i = 0; i < n && i < 8; i++ ) {
			if ( ts_uuid_cmp(&l[i], &doc) != 0 ) (void)ob_del_obj(&l[i]);
		}
	}
	(void)ob_del_obj(&doc);
}

/* ---------------------------------------------------------------- the network */

#define NET_PORT	18190

LOCAL volatile BOOL	net_stop;
LOCAL volatile INT	net_done;
LOCAL UB		net_buf[4096];

LOCAL void net_addr( struct sockaddr_in *sa, UW addr, UH port )
{
	knl_memset(sa, 0, sizeof(*sa));
	sa->sin_len = sizeof(*sa);
	sa->sin_family = AF_INET;
	sa->sin_port = lwip_htons(port);
	sa->sin_addr.s_addr = lwip_htonl(addr);
}

LOCAL INT net_put( INT c, CONST char *s )
{
	return so_send(c, s, s_len(s), 0);
}

/* A request read whole (its head, and its body as Content-Length says): its length */
LOCAL INT net_read( INT c )
{
	INT	n = 0, k, i, hend = -1, cl = 0;

	while ( n < (INT)sizeof(net_buf) - 1 ) {
		fd_set	rd;

		FD_ZERO(&rd);
		FD_SET(c, &rd);
		if ( so_select(c + 1, &rd, NULL, NULL, 3000) <= 0 ) break;
		k = so_recv(c, net_buf + n, (SZ)( sizeof(net_buf) - 1 - n ), 0);
		if ( k <= 0 ) break;
		n += k;
		net_buf[n] = 0;
		if ( hend < 0 ) {
			for ( i = 0; i + 3 < n; i++ ) {
				if ( net_buf[i] == '\r' && net_buf[i + 1] == '\n' && net_buf[i + 2] == '\r' && net_buf[i + 3] == '\n' ) {
					hend = i + 4;
					break;
				}
			}
			if ( hend >= 0 ) {
				for ( i = 0; i + 15 < hend; i++ ) {
					if ( ( net_buf[i] == 'C' || net_buf[i] == 'c' ) && has(net_buf + i, "ontent-") && i + 16 < hend
					  && ( net_buf[i + 8] == 'L' || net_buf[i + 8] == 'l' ) ) {
						CONST UB	*p = net_buf + i + 15;

						while ( *p == ' ' ) p++;
						while ( *p >= '0' && *p <= '9' ) cl = cl * 10 + ( *p++ - '0' );
						break;
					}
				}
			}
		}
		if ( hend >= 0 && n >= hend + cl ) break;
	}
	return ( hend >= 0 ) ? n : -1;
}

/*
 * The test's HTTP server on 127.0.0.1: GET /kt "hello tacl" with X-Kt,
 * POST /echo the body it was sent, GET /chunk a chunked body; anything
 * else (a TLS handshake) is closed without an answer.
 */
LOCAL void net_task( INT stacd, void *exinf )
{
	struct sockaddr_in	me;
	INT			srv, c, n, one = 1;
	char			head[160];

	(void)stacd;
	(void)exinf;
	srv = so_socket(AF_INET, SOCK_STREAM, 0);
	net_addr(&me, 0x7f000001UL, NET_PORT);
	(void)so_setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if ( srv < 0 || so_bind(srv, (struct sockaddr *)&me, sizeof(me)) < E_OK || so_listen(srv, 4) < E_OK ) {
		tm_printf((UB *)"  http: no socket\n");
		net_done = -1;
		tk_exd_tsk();
	}
	net_done = 1;
	while ( !net_stop ) {
		fd_set	rd;

		FD_ZERO(&rd);
		FD_SET(srv, &rd);
		if ( so_select(srv + 1, &rd, NULL, NULL, 200) <= 0 ) continue;
		c = so_accept(srv, NULL, NULL);
		if ( c < 0 ) continue;
		n = net_read(c);
		if ( n > 0 && has(net_buf, "GET /kt ") ) {
			(void)net_put(c, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nX-Kt: 1\r\nContent-Length: 10\r\n\r\nhello tacl");
		} else if ( n > 0 && has(net_buf, "POST /echo ") ) {
			CONST UB	*b = net_buf;
			INT		i;

			for ( i = 0; i + 3 < n; i++ ) {
				if ( b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n' ) break;
			}
			tm_sprintf((UB *)head, (UB *)"HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n",
				   n - ( i + 4 ));
			(void)net_put(c, head);
			(void)so_send(c, b + i + 4, (SZ)( n - ( i + 4 ) ), 0);
		} else if ( n > 0 && has(net_buf, "GET /chunk ") ) {
			(void)net_put(c, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nkt-c\r\n5\r\nhunks\r\n0\r\n\r\n");
		}
		(void)so_close(c);
	}
	(void)so_close(srv);
	net_done = 2;
	tk_exd_tsk();
}

/*
 * fetch: a GET with a header and a body read as text, a POST of JSON
 * echoed back and read as JSON, a chunked body put together; HTTPS to
 * a server that is no TLS server fails in the handshake (the system's
 * TLS was used); a URL that is no http or https one, TaclError; without
 * network declared, DeniedError.
 */
LOCAL void test_net( void )
{
	ID	tid;
	INT	t;

	if ( !tv_have ) KT_SKIP("no tacl");
	net_stop = FALSE;
	net_done = 0;
	tid = task_go((FP)net_task, 0);
	KT_ASSERT(tid > 0);
	for ( t = 0; t < 50 && net_done == 0; t++ ) tk_dly_tsk(100);
	if ( net_done != 1 ) KT_SKIP("no network stack");
	KT_ASSERT_EQ(script_run("kt台本の網", "\"network\",\"network:local\"",
		"<p>import { fetch } from \"btron:net\";</p>"
		"<p>const r = await fetch(\"http://127.0.0.1:18190/kt\");</p>"
		"<p>const t = await r.text();</p>"
		"<p>const p = await fetch(\"http://127.0.0.1:18190/echo\", { method: \"POST\", body: { a: 1, s: \"日本\" } });</p>"
		"<p>const j = await p.json();</p>"
		"<p>const ch = await (await fetch(\"http://127.0.0.1:18190/chunk\")).text();</p>"
		"<p>let tls = \"none\";</p>"
		"<p>try { await fetch(\"https://127.0.0.1:18190/kt\", { timeout: 5000 }); tls = \"ok\"; } catch (e) { tls = e.name + \" \" + e.message.includes(\"TLS\"); }</p>"
		"<p>let bad = \"none\";</p>"
		"<p>try { await fetch(\"ftp://127.0.0.1/\"); } catch (e) { bad = e.name; }</p>"
		"<p>export default [r.status, r.ok, t, r.headers.get(\"X-Kt\"), p.status, j.a, j.s, ch, tls, bad];</p>",
		"tacl: result [200,true,\"hello tacl\",\"1\",201,1,\"日本\",\"kt-chunks\",\"TaclError true\",\"TaclError\"]"), 0);
	KT_ASSERT_EQ(script_run("kt台本の網の拒否", "",
		"<p>import { fetch } from \"btron:net\";</p>"
		"<p>await fetch(\"http://127.0.0.1:18190/kt\");</p>", "DeniedError"), 1);
	/* this machine's address: network alone does not reach it, nor a host named (the address is looked at) */
	KT_ASSERT_EQ(script_run("kt台本の網の内側", "\"network\"",
		"<p>import { fetch } from \"btron:net\";</p>"
		"<p>await fetch(\"http://127.0.0.1:18190/kt\");</p>", "network:local の宣言が要ります"), 1);
	KT_ASSERT_EQ(script_run("kt台本の網の名指し", "\"network:localhost\"",
		"<p>import { fetch } from \"btron:net\";</p>"
		"<p>await fetch(\"http://localhost:18190/kt\");</p>", "network:local の宣言が要ります"), 1);
	/* network:local alone: this machine, and nothing of the Internet */
	KT_ASSERT_EQ(script_run("kt台本の網の内側だけ", "\"network:local\"",
		"<p>import { fetch } from \"btron:net\";</p>"
		"<p>const t = await (await fetch(\"http://127.0.0.1:18190/kt\")).text();</p>"
		"<p>let out = \"none\";</p>"
		"<p>try { await fetch(\"http://93.184.216.34/\", { timeout: 3000 }); out = \"ok\"; } catch (e) { out = e.name; }</p>"
		"<p>export default [t, out];</p>", "tacl: result [\"hello tacl\",\"DeniedError\"]"), 0);
	net_stop = TRUE;
	for ( t = 0; t < 50 && net_done != 2; t++ ) tk_dly_tsk(100);
}

/*
 * TextDecoder of Shift_JIS, EUC-JP and TRON code (tacl_text.c): the
 * characters, a lead byte at the end as U+FFFD, fatal as TypeError, a
 * character split over two calls with stream, an ASCII byte after a
 * lead byte read again, the UTF-8 BOM taken off, an unknown label as
 * RangeError; btron:text's encode to Shift_JIS with U+00A5 as 0x5C.
 */
LOCAL void test_text( void )
{
	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_EQ(script_run("kt台本の文字コード", "",
		"<p>import { encode } from \"btron:text\";</p>"
		"<p>const B = (...a) =&gt; new Uint8Array(a);</p>"
		"<p>const d = new TextDecoder(\"shift_jis\").decode(B(0x82, 0xA0, 0x41, 0x83, 0x41, 0xB1, 0x5C, 0x81));</p>"
		"<p>let f = \"none\";</p>"
		"<p>try { new TextDecoder(\"shift_jis\", { fatal: true }).decode(B(0x82)); } catch (e) { f = e.name; }</p>"
		"<p>const eu = new TextDecoder(\"euc-jp\").decode(B(0xA4, 0xA2, 0x8E, 0xB1));</p>"
		"<p>const td = new TextDecoder(\"shift_jis\");</p>"
		"<p>const st = td.decode(B(0x82), { stream: true }) + td.decode(B(0xA0));</p>"
		"<p>const rs = new TextDecoder(\"shift_jis\").decode(B(0x82, 0x20));</p>"
		"<p>const tr = new TextDecoder(\"x-tron\").decode(B(0x22, 0x24));</p>"
		"<p>const bom = new TextDecoder().decode(B(0xEF, 0xBB, 0xBF, 0x61));</p>"
		"<p>let r = \"none\";</p>"
		"<p>try { new TextDecoder(\"koi9\"); } catch (e) { r = e.name; }</p>"
		"<p>const en = Array.from(encode(\"\\u3042\\u00A5\", \"shift_jis\")).join(\".\");</p>"
		"<p>export default [d === \"\\u3042A\\u30A2\\uFF71\\\\\\uFFFD\", f, eu === \"\\u3042\\uFF71\", st === \"\\u3042\",</p>"
		"<p><tab/>rs === \"\\uFFFD \", tr === \"\\u3042\", bom, r, en];</p>",
		"tacl: result [true,\"TypeError\",true,true,true,true,\"a\",\"RangeError\",\"130.160.92\"]"), 0);
}

/*
 * What asks the desktop: btron:user's names (the asker first, no UUID
 * among them), a notice put up and taken down again when its wait is
 * stopped, and createFile's object of the file's form with its link
 * put in the box given.
 */
LOCAL void test_user( void )
{
	TS_UUID	box;
	char	bs[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make_doc("ktファイルの箱", "", &box), E_OK);
	KT_ASSERT_ER(all_may_write(&box), E_OK);
	ts_uuid_to_str(&box, bs, sizeof(bs));
	tm_sprintf(tv_body, (UB *)
		"<p>import { me, list } from \"btron:user\";</p>"
		"<p>import { notify } from \"btron:desk\";</p>"
		"<p>import { obj, createFile, unplace } from \"btron:obj\";</p>"
		"<p>const l = list();</p>"
		"<p>let n = \"none\";</p>"
		"<p>try { n = await notify(\"kt通知\", \"ktの本文\", { signal: AbortSignal.timeout(1500) }); } catch (e) { n = e.name; }</p>"
		"<p>const b = obj(\"%s\");</p>"
		"<p>const was = b.read(0);</p>"
		"<p>const f = createFile(\"kt.csv\", \"a,b\", { in: b });</p>"
		"<p>const got = [f.name, f.read(1).length, b.links().some((x) =&gt; x.equals(f))];</p>"
		"<p>b.write(0, was);</p>"
		"<p>unplace(b, f);</p>"
		"<p>f.delete();</p>"
		"<p>export default [l.length &gt;= 1, l[0] === me, l.some((x) =&gt; /^[0-9a-f]{8}-/.test(x)), n, ...got];</p>", bs);
	KT_ASSERT_EQ(script_run("kt台本の利用者", "\"object\"", (CONST char *)tv_body,
		"tacl: result [true,true,false,\"TimeoutError\",\"kt\",3,true]"), 0);
	(void)ob_del_obj(&box);
}

/* ---------------------------------------------------------------- panels, parts and items by their definitions */

/*
 * The same as ktest_tacl's group taclid through the script's API
 * (10.11.5): win.find({ panel }), win.panel(), panel.part() and
 * win.menu() on the windows of tests/uprog/svcprog.c SP_IDS. The script
 * is run as things are, then at another scale with the window moved,
 * then in another colour scheme with the window titled anew; what it
 * comes to and what the program says it was given are to be the same.
 */
#define SP_IDS		73		/* as tests/uprog/svcprog.c */

LOCAL CONST char vi_box_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\"><databox>"
	"<panel num=\"1\" rect=\"0,0,360,200\" title=\"ktids\" kind=\"bare\">"
	"<tags num=\"100\" rect=\"0,0,360,200\" inner=\"4,28,356,196\" value=\"1\"><tag>一</tag><tag>二</tag></tags>"
	"<box num=\"3\" rect=\"12,40,200,64\"/>"
	"<button num=\"22\" sheet=\"1\" rect=\"12,80,100,104\">確認</button>"
	"<button num=\"22\" sheet=\"2\" rect=\"120,80,208,104\">確認</button>"
	"</panel>"
	"<panel num=\"2\" rect=\"0,0,240,100\" title=\"ktids-dlg\" kind=\"bare\">"
	"<box num=\"2\" rect=\"12,12,200,36\"/>"
	"<button num=\"1\" rect=\"12,50,100,74\">了解</button>"
	"</panel>"
	"<panel num=\"3\" rect=\"0,0,140,60\" title=\"ktids-side\" kind=\"bare\">"
	"<box num=\"3\" rect=\"8,8,130,32\"/>"
	"</panel>"
	"</databox></tad>";

/* The script run once on the windows: TRUE when it came to what it is to and the program was given each */
LOCAL BOOL vi_run( CONST TS_UUID *scr, CONST char *what )
{
	char	b[64];
	UD	pos = log_now();
	ID	pid = start_tacl(scr, sizeof(*scr));
	INT	rc;
	BOOL	ok;

	if ( pid <= 0 ) return FALSE;
	rc = end_of(pid, RUN_TMO);
	tm_printf((UB *)"  %s: tacl ended with %d\n", what, rc);
	tm_sprintf((UB *)b, (UB *)"tacl: result [\"v8-one\",\"v8-side\",%d,%d]", E_PAR, E_NOEXS);
	ok = ( rc == 0 && said_since(pos, b, 50)
	    && said_since(pos, "ktids: pushed 22 1", 10)
	    && said_since(pos, "ktids: chose kt.say 2", 10)
	    && said_since(pos, "ktids: chose kt.deep 5", 10)
	    && said_since(pos, "ktids: chose kt.list 0 1", 10)
	    && said_since(pos, "ktids: dlg pushed 1", 10) );
	tm_printf((UB *)"  %s: %s\n", what, ok ? "the same" : "not the same");
	return ok;
}

LOCAL void test_ids( void )
{
	TS_UUID		app, box, menu, sub, doc, s, pu, wu;
	T_OBCRE		c;
	T_OBWPOS	wp, was;
	T_DISPSPEC	s0;
	UW		arg[16];
	char		bs[40], ss[40], xml[1024];
	CONST char	*nm = "{\"name\":\"ktids-改名\"}";
	ID		apid = 0, k;
	INT		wid, did;
	UINT		scheme;
	SZ		asz = 0;
	UD		pos;
	ER		er;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	if ( make_prog(&app) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktv8idsのデータボックス\"}", vi_box_xml, &box), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktv8idsの下のメニュー\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><menu><item code=\"kt.deep\" value=\"5\">深い</item></menu></tad>",
		&sub), E_OK);
	ts_uuid_to_str(&sub, ss, sizeof(ss));
	tm_sprintf((UB *)xml, (UB *)
		"<tad version=\"1.0\" encoding=\"UTF-8\"><menu>"
		"<item code=\"kt.say\" value=\"1\">言う一</item>"
		"<item code=\"kt.say\" value=\"2\">言う二</item>"
		"<line/>"
		"<item>下へ<link id=\"%s_0.xtad\"/></item>"
		"<line/>"
		"<list code=\"kt.list\"/>"
		"</menu></tad>", ss);
	KT_ASSERT_ER(make_object("{\"name\":\"ktv8idsのメニュー\"}", xml, &menu), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktids\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ids</p></document></tad>", &doc), E_OK);
	ts_uuid_to_str(&box, bs, sizeof(bs));
	/* the panels and the dialog by their data box and numbers, the parts by their numbers, the items by their codes */
	tm_sprintf(tv_body, (UB *)
		"<p>import { find } from \"btron:win\";</p>"
		"<p>const B = <link id=\"%s\"/>;</p>"
		"<p>const w = await find({ panel: { box: B, panel: 1 } });</p>"
		"<p>const p1 = w.panel({ box: B, panel: 1 });</p>"
		"<p>const p3 = w.panel({ box: B, panel: 3 });</p>"
		"<p>await p1.part(3).text(\"v8-one\");</p>"
		"<p>await p3.part({ num: 3 }).text(\"v8-side\");</p>"
		"<p>const out = [p1.part(3).value, p3.part(3).value];</p>"
		"<p>await p1.part(22).push();</p>"
		"<p>await w.menu(\"kt.say\", { value: 2 });</p>"
		"<p>try { await w.menu(\"kt.say\"); out.push(0); } catch (e) { out.push(e.code); }</p>"
		"<p>await w.menu(\"kt.deep\");</p>"
		"<p>await w.menu(\"kt.list\", { label: \"beta\" });</p>"
		"<p>try { await w.menu(\"kt.none\"); out.push(0); } catch (e) { out.push(e.code); }</p>"
		"<p>const d = await find({ panel: { box: B, panel: 2 } });</p>"
		"<p>await d.panel({ box: B, panel: 2 }).part(1).push();</p>"
		"<p>export default out;</p>", bs);
	KT_ASSERT_ER(make_script("kt識別子の台本", "\"read\",\"operate\"", (CONST char *)tv_body, &s), E_OK);
	pos = log_now();
	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_IDS;
	arg[1] = 1200;
	knl_memcpy(&arg[2], &box, sizeof(TS_UUID));
	knl_memcpy(&arg[6], &menu, sizeof(TS_UUID));
	knl_memcpy(&arg[10], &doc, sizeof(TS_UUID));
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = app;
	c.arg = arg;
	c.argsz = sizeof(arg);
	er = ob_cre_obj(&c, &pu);
	KT_ASSERT_ER(er, E_OK);
	apid = ( er >= E_OK ) ? knl_prc_of_uuid(&pu) : 0;
	KT_ASSERT(apid > 0);
	if ( apid <= 0 || !said_since(pos, "ktids: up", 200) ) goto done;
	wid = win_of(apid, "ktids", 50);
	did = win_of(apid, "ktids-dlg", 50);
	KT_ASSERT(wid > 0 && did > 0);
	if ( wid <= 0 || did <= 0 ) goto done;
	KT_ASSERT_ER(wm_obj_uuid(wid, &wu), E_OK);
	tk_dly_tsk(500);

	KT_ASSERT(vi_run(&s, "first"));

	/* another scale, the window at the screen's right foot and smaller */
	KT_ASSERT_ER(ts_disp_ref(&s0), E_OK);
	er = ts_disp_setscale(200);
	if ( er == E_NOSPT ) er = ts_disp_setscale(150);
	if ( er == E_NOSPT ) tm_printf((UB *)"  no other scale on this screen\n");
	else KT_ASSERT_ER(er, E_OK);
	tk_dly_tsk(1500);
	k = ob_opn_obj(&wu, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_rea_rec(k, OB_WR_PLACE, 0, &was, sizeof(was), &asz), E_OK);
		wp = was;
		wp.left = was.sw - 240;
		wp.top = was.sh - 160;
		wp.right = wp.left + 300;
		wp.bottom = wp.top + 200;
		KT_ASSERT_ER(ob_wri_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz), E_OK);
		tk_dly_tsk(800);
	}
	KT_ASSERT(vi_run(&s, "scale and place"));
	if ( k > 0 ) {
		(void)ob_wri_rec(k, OB_WR_PLACE, 0, &was, sizeof(was), &asz);
		ob_cls_obj(k);
	}
	KT_ASSERT_ER(ts_disp_setscale(( s0.scale > 0 ) ? (INT)s0.scale : 100), E_OK);
	tk_dly_tsk(1500);

	/* another colour scheme, the object it shows and the window named anew */
	scheme = wm_scheme();
	KT_ASSERT_ER(wm_set_scheme(( scheme == WM_SCHEME_DARK ) ? WM_SCHEME_LIGHT : WM_SCHEME_DARK), E_OK);
	k = ob_opn_obj(&doc, OB_OP_R | OB_OP_W);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_set_atr(k, (CONST UB *)nm, s_len(nm)), E_OK);
		ob_cls_obj(k);
	}
	k = ob_opn_obj(&wu, OB_OP_R | OB_OP_W);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_set_atr(k, (CONST UB *)nm, s_len(nm)), E_OK);
		ob_cls_obj(k);
	}
	tk_dly_tsk(800);
	KT_ASSERT_EQ(win_of(apid, "ktids", 1), 0);
	KT_ASSERT(vi_run(&s, "colour and title"));
	KT_ASSERT_ER(wm_set_scheme(scheme), E_OK);

	KT_ASSERT_ER(ob_del_obj(&wu), E_OK);	/* the program asked to close its window */
	KT_ASSERT_EQ(end_of(apid, 20000), 0);
	apid = 0;
done:
	if ( apid > 0 ) (void)end_of(apid, 1);
	(void)ob_del_obj(&s);
	(void)ob_del_obj(&app);
	(void)ob_del_obj(&box);
	(void)ob_del_obj(&menu);
	(void)ob_del_obj(&sub);
	(void)ob_del_obj(&doc);
	wm_update();
}

/* ---------------------------------------------------------------- the principles of TACL (11.35.7) */

/* A record whole, ended with 0 (Kfree it); NULL when it cannot be read */
LOCAL UB *rec_get( CONST TS_UUID *u, INT recno, INT *p_len )
{
	T_OBREC	r[8];
	INT	cnt = 0, i, size = -1;
	SZ	asz = 0;
	D	at = 0;
	UB	*buf;
	ID	k = ob_opn_obj(u, OB_OP_R);

	*p_len = 0;
	if ( k <= 0 ) return NULL;
	if ( ob_lst_rec(k, r, 8, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 8; i++ ) {
			if ( r[i].recno == recno ) size = (INT)r[i].size;
		}
	}
	buf = ( size >= 0 ) ? (UB *)Kmalloc((SZ)size + 1) : NULL;
	while ( buf != NULL && at < (D)size ) {
		if ( ob_rea_rec(k, recno, at, buf + at, (SZ)size - (SZ)at, &asz) < E_OK || asz <= 0 ) break;
		at += asz;
	}
	ob_cls_obj(k);
	if ( buf != NULL && at != (D)size ) {
		Kfree(buf);
		return NULL;
	}
	if ( buf != NULL ) {
		buf[size] = 0;
		*p_len = size;
	}
	return buf;
}

/* How many times w is in t */
LOCAL INT count_of( CONST UB *t, CONST char *w )
{
	INT	i, k, n = s_len(w), c = 0;

	for ( i = 0; t[i] != 0; i++ ) {
		for ( k = 0; k < n && t[i + k] == (UB)w[k]; k++ ) ;
		if ( k == n ) c++;
	}
	return c;
}

LOCAL ER rec0_set( CONST TS_UUID *u, CONST char *xml )
{
	ID	key = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	ER	er;

	if ( key <= 0 ) return (ER)key;
	er = ob_rpl_rec(key, 0, xml, s_len(xml));
	ob_cls_obj(key);
	return er;
}

/* The object the first link of record 0 points at */
LOCAL BOOL first_link( CONST TS_UUID *u, TS_UUID *out )
{
	INT	len, at, i;
	UB	*x = rec_get(u, 0, &len);
	char	s[37];
	BOOL	ok = FALSE;

	if ( x == NULL ) return FALSE;
	for ( at = 0; at + 10 < len; at++ ) {
		for ( i = 0; i < 10 && x[at + i] == (UB)"<link id=\""[i]; i++ ) ;
		if ( i == 10 ) break;
	}
	if ( at + 10 + 36 <= len ) {
		for ( i = 0; i < 36; i++ ) s[i] = (char)x[at + 10 + i];
		s[36] = 0;
		ok = (BOOL)( ts_str_to_uuid(s, out) >= E_OK );
	}
	Kfree(x);
	return ok;
}

/* The paragraphs "kt触った" in record 0 */
LOCAL INT touched( CONST TS_UUID *u )
{
	INT	len, n;
	UB	*x = rec_get(u, 0, &len);

	if ( x == NULL ) return -1;
	n = count_of(x, "kt触った");
	Kfree(x);
	return n;
}

/* The backup program run as the system runs it (as ktest_bkp does): its exit code, -1 not run */
LOCAL INT bk_run( CONST void *arg, SZ argsz )
{
	TS_UUID	prog;
	T_CPRC	cp;
	T_PSTS	psts;
	ID	vol, pid;

	if ( ts_str_to_uuid(SYSDEF_PROG_BACKUP, &prog) < E_OK ) return -1;
	vol = knl_obfile_vol_of(&prog);
	if ( vol <= 0 ) return -1;
	knl_memset(&cp, 0, sizeof(cp));
	cp.prcatr = TS_PRC_SYSTEM;
	cp.arg = arg;
	cp.argsz = argsz;
	pid = ts_cre_prc_obj(vol, &prog, &cp);
	psts.exitcd = -1;
	if ( pid <= 0 || ts_wai_prc(pid, &psts, 120000) < E_OK ) return -1;
	return psts.exitcd;
}

LOCAL void hold_run( CONST TS_UUID *scr, CONST char *name, INT n )
{
	char	exp[128];

	tm_sprintf((UB *)exp, (UB *)"tacl: result [\"%s\",%d]", name, n);
	KT_ASSERT_EQ(run_once(scr, exp), 0);
}

#define HOLD_FILE	"/boot/１・KT保持.TAD"
#define EMPTY_FIG	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n</figure></tad>"

/*
 * Principle 1: a script holds its object by a link (its UUID), and the
 * same script works the same object after it is renamed, moved from one
 * box to another, has a new version made beside it under the same name,
 * and after the script and the object are saved and restored from a
 * backup (copies with UUIDs of their own, the script's link joined to
 * the copy of the object). Each run adds a paragraph to the object and
 * says its name and how many there are.
 */
LOCAL void test_hold( void )
{
	static T_BKARG	a;
	static UB	box[640];
	TS_UUID		o, s, b1, b2, nv, cab, s2, o2;
	char		os[40];
	BOOL		restored = FALSE;

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_doc("kt保持の相手", "<p>alpha</p>", &o), E_OK);
	KT_ASSERT_ER(all_may_write(&o), E_OK);
	ts_uuid_to_str(&o, os, sizeof(os));
	tm_sprintf(tv_body, (UB *)
		"<p>const o = <link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-7ac1-7a10-8a10-7ac1a0000011\"/>;</p>"
		"<p>const x = o.read();</p>"
		"<p>o.write(0, x.replace(\"&lt;/document&gt;\", \"&lt;p&gt;kt触った&lt;/p&gt;&lt;/document&gt;\"));</p>"
		"<p>export default [o.name, o.read().split(\"kt触った\").length - 1];</p>", os);
	KT_ASSERT_ER(make_script("kt保持の台本", "\"object\"", (CONST char *)tv_body, &s), E_OK);
	hold_run(&s, "kt保持の相手", 1);

	/* renamed */
	KT_ASSERT_ER(om_store_rename(&o, (CONST UB *)"kt保持の改名"), E_OK);
	hold_run(&s, "kt保持の改名", 2);

	/* moved: its link taken out of one box and put in another */
	tm_sprintf(box, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n<link id=\"%s_0.xtad\" "
		   "vobjid=\"01a0d8c4-7ac1-7a10-8a10-7ac1a0000012\" vobjleft=\"8\" vobjtop=\"8\" vobjright=\"120\" "
		   "vobjbottom=\"27\" height=\"19\"/>\n</figure></tad>", os);
	KT_ASSERT_ER(make_object("{\"name\":\"kt保持の箱1\"}", (CONST char *)box, &b1), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"kt保持の箱2\"}", EMPTY_FIG, &b2), E_OK);
	KT_ASSERT_ER(rec0_set(&b2, (CONST char *)box), E_OK);
	KT_ASSERT_ER(rec0_set(&b1, EMPTY_FIG), E_OK);
	hold_run(&s, "kt保持の改名", 3);

	/* 新版作成 (as the desktop does it): a copy under the same name; the script keeps to the one it holds */
	KT_ASSERT_ER(om_store_copy(&o, (CONST UB *)"kt保持の改名", FALSE, &nv), E_OK);
	hold_run(&s, "kt保持の改名", 4);
	KT_ASSERT_EQ(touched(&nv), 3);
	KT_ASSERT_EQ(touched(&o), 4);

	/* saved with the backup program and restored into a cabinet of its own */
	(void)fs_unlink(HOLD_FILE);
	knl_memset(&a, 0, sizeof(a));
	a.magic = BK_ARG_MAGIC;
	a.op = BK_OP_SAVE;
	a.obj = s;
	knl_strcpy((char *)a.path, "/boot");
	knl_strcpy((char *)a.base, "KT保持");
	KT_ASSERT_EQ(bk_run(&a, sizeof(a)), 0);
	KT_ASSERT_ER(make_object("{\"name\":\"kt保持の復帰箱\",\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\","
				 "\"defaultOpen\":true}}}", EMPTY_FIG, &cab), E_OK);
	knl_memset(&a, 0, sizeof(a));
	a.magic = BK_ARG_MAGIC;
	a.op = BK_OP_RESTORE;
	a.obj = cab;
	knl_strcpy((char *)a.path, HOLD_FILE);
	KT_ASSERT_EQ(bk_run(&a, sizeof(a)), 0);
	if ( first_link(&cab, &s2) && first_link(&s2, &o2) ) {
		restored = TRUE;
		KT_ASSERT(ts_uuid_cmp(&s2, &s) != 0 && ts_uuid_cmp(&o2, &o) != 0);
		/* restored by the system: given to the person as the person's objects are */
		KT_ASSERT_ER(all_may_write(&s2), E_OK);
		KT_ASSERT_ER(all_may_write(&o2), E_OK);
		hold_run(&s2, "kt保持の改名", 5);
		KT_ASSERT_EQ(touched(&o2), 5);
		KT_ASSERT_EQ(touched(&o), 4);
	}
	KT_ASSERT(restored);

	(void)ob_del_obj(&s);
	(void)ob_del_obj(&b1);
	(void)ob_del_obj(&b2);
	(void)ob_del_obj(&cab);
	if ( restored ) {
		(void)ob_del_obj(&s2);
		(void)ob_del_obj(&o2);
	}
	(void)ob_del_obj(&nv);
	(void)ob_del_obj(&o);
	(void)fs_unlink(HOLD_FILE);
}

/*
 * Principle 3: changes made as one (Content.batch, SHC_QF_JOIN) are
 * taken back by one 〈取消〉 of 基本文章編集's own; a batch whose second
 * change fails (its element replaced by the first: stale) leaves none of
 * them.
 */
LOCAL void test_batch( void )
{
	TS_UUID	doc;
	char	ds[40];

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(answer_set("1"), E_OK);
	KT_ASSERT_ER(make_doc("ktまとめる文書", "<p>alpha</p><p>beta</p>", &doc), E_OK);
	ts_uuid_to_str(&doc, ds, sizeof(ds));
	tm_sprintf(tv_body, (UB *)
		"<p>import { open } from \"btron:desk\";</p>"
		"<p>import { sleep } from \"btron:time\";</p>"
		"<p>const w = await open(<link id=\"%s\"/>, { unseen: true });</p>"
		"<p>let c = null;</p>"
		"<p>for (let i = 0; i &lt; 50 &amp;&amp; (c === null || c.serial === 0); i++) { c = w.content(); if (c === null || c.serial === 0) await sleep(200); }</p>"
		"<p>const has = (s) =&gt; { void c.head; return c.xml.includes(s); };</p>"
		"<p>const ps = c.elements().filter((e) =&gt; e.kind === \"text\");</p>"
		"<p>await c.batch(async (c) =&gt; {</p>"
		"<p>  await c.replace(ps[0], \"&lt;p&gt;gamma&lt;/p&gt;\");</p>"
		"<p>  await c.replace(ps[1], \"&lt;p&gt;delta&lt;/p&gt;\");</p>"
		"<p>  await c.insert(\"&lt;p&gt;epsilon&lt;/p&gt;\");</p>"
		"<p>});</p>"
		"<p>const x1 = has(\"gamma\") &amp;&amp; has(\"delta\") &amp;&amp; has(\"epsilon\");</p>"
		"<p>await c.undo();</p>"
		"<p>const x2 = has(\"alpha\") &amp;&amp; has(\"beta\") &amp;&amp; !has(\"gamma\") &amp;&amp; !has(\"delta\") &amp;&amp; !has(\"epsilon\");</p>"
		"<p>const qs = c.elements().filter((e) =&gt; e.kind === \"text\");</p>"
		"<p>let f = \"none\";</p>"
		"<p>try { await c.batch(async (c) =&gt; { await c.replace(qs[0], \"&lt;p&gt;zeta&lt;/p&gt;\"); await c.replace(qs[0], \"&lt;p&gt;kappa&lt;/p&gt;\"); }); f = \"ok\"; } catch (e) { f = e.name; }</p>"
		"<p>console.log(\"kt batch failed with \" + f);</p>"
		"<p>const x3 = has(\"alpha\") &amp;&amp; has(\"beta\") &amp;&amp; !has(\"zeta\") &amp;&amp; !has(\"kappa\");</p>"
		"<p>c.close();</p>"
		"<p>await w.close();</p>"
		"<p>export default [x1, x2, f !== \"ok\" &amp;&amp; f !== \"none\", x3];</p>", ds);
	KT_ASSERT_EQ(script_run("kt台本のまとめ", "\"read\",\"operate\",\"edit\",\"object\"", (CONST char *)tv_body,
		"tacl: result [true,true,true,true]"), 0);
	(void)ob_del_obj(&doc);
}

/*
 * Principle 4, the checks in C: a script that makes the runtime's own
 * checks say yes to everything (Set.prototype.has, which the leave is
 * asked of, and Array.prototype.includes, which "given to it" is) is
 * still refused writing, making, copying, deleting and looking at other
 * windows by tacl_v8.cc; with the leave declared the write is let through.
 * A leave too long to be shown whole on the panel is never asked (and
 * the run refused); one of many items is shown by their names.
 */
LOCAL void test_bypass( void )
{
	static char	j[1024];
	TS_UUID		o, s, f;
	char		os[40];
	INT		len, i, n;
	UB		*x;

	if ( !tv_have ) KT_SKIP("no tacl");
	KT_ASSERT_ER(make_object("{\"name\":\"kt抜け道の相手\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>まもる</p></document></tad>", &o), E_OK);
	KT_ASSERT_ER(all_may_write(&o), E_OK);
	ts_uuid_to_str(&o, os, sizeof(os));
	tm_sprintf(tv_body, (UB *)
		"<p>import { obj, create } from \"btron:obj\";</p>"
		"<p>import { find } from \"btron:win\";</p>"
		"<p>const o = obj(\"%s\");</p>"
		"<p>const has = Set.prototype.has, inc = Array.prototype.includes;</p>"
		"<p>Set.prototype.has = function () { return true; };</p>"
		"<p>Array.prototype.includes = function () { return true; };</p>"
		"<p>const r = [];</p>"
		"<p>const t = async (f) =&gt; { try { await f(); r.push(\"ok\"); } catch (e) { r.push(e.name); } };</p>"
		"<p>await t(() =&gt; o.write(0, \"x\"));</p>"
		"<p>await t(() =&gt; create(\"kt抜け道で作る\"));</p>"
		"<p>await t(() =&gt; o.copy(\"kt抜け道の複製\"));</p>"
		"<p>await t(() =&gt; find({ title: \"kt\" }));</p>"
		"<p>await t(() =&gt; o.delete());</p>"
		"<p>Set.prototype.has = has;</p>"
		"<p>Array.prototype.includes = inc;</p>"
		"<p>export default r;</p>", os);
	KT_ASSERT_EQ(script_run("kt抜け道", "", (CONST char *)tv_body,
		"tacl: result [\"DeniedError\",\"DeniedError\",\"DeniedError\",\"DeniedError\",\"DeniedError\"]"), 0);
	x = rec_get(&o, 0, &len);
	KT_ASSERT(x != NULL && has(x, "まもる"));
	if ( x != NULL ) Kfree(x);
	KT_ASSERT(ob_fnd_nam((CONST UB *)"kt抜け道で作る", &f) < E_OK);
	KT_ASSERT(ob_fnd_nam((CONST UB *)"kt抜け道の複製", &f) < E_OK);
	/* the same write with the leave declared */
	tm_sprintf(tv_body, (UB *)
		"<p>import { obj } from \"btron:obj\";</p>"
		"<p>const o = obj(\"%s\");</p>"
		"<p>o.write(0, o.read());</p>"
		"<p>export default \"kt書けた\";</p>", os);
	KT_ASSERT_EQ(script_run("kt抜け道でない", "\"object\"", (CONST char *)tv_body, "tacl: result \"kt書けた\""), 0);
	(void)ob_del_obj(&o);

	/* a host of 400 letters: the leave cannot be shown whole, the run is refused */
	tm_sprintf((UB *)j, (UB *)"{\"name\":\"kt長い許可\",\"tessronos\":{\"tacl\":{\"needs\":[\"network:");
	n = s_len(j);
	for ( i = 0; i < 400; i++ ) j[n++] = 'a';
	tm_sprintf((UB *)j + n, (UB *)".example\"]}},\"applist\":{\"tacl\":{\"name\":\"TACL\",\"defaultOpen\":true}}}");
	KT_ASSERT_ER(make_object(j, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>export default 1;</p></document></tad>", &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "LimitError"), 1);
	(void)ob_del_obj(&s);

	/* seven items: more than the panel's lines as words, named instead */
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_EQ(script_run("kt許可の多い台本", "\"read\",\"operate\",\"object\",\"edit\",\"objread\",\"person\",\"network\"",
		"<p>export default 7;</p>", "leave: line ・read、operate、object、edit、objread、person、network"), 0);
}

/* The lines of a text */
LOCAL INT lines_in( CONST UB *x, INT len )
{
	INT	i, n = 0;

	for ( i = 0; i < len; i++ ) {
		if ( x[i] == '\n' ) n++;
	}
	return n;
}

/* The last line of a text (ended with '\n') */
LOCAL CONST UB *last_line( CONST UB *x, INT len )
{
	INT	i = len - 1;

	if ( i >= 0 && x[i] == '\n' ) i--;
	while ( i >= 0 && x[i] != '\n' ) i--;
	return x + i + 1;
}

/*
 * Principle 6: the log of runs, an object of the person's linked from
 * their own object (USRES_K_TACL_LOG). A run adds one line to record 1
 * with its script, its leave, what it wrote and how it ended, and record
 * 0 says it as a text. A script, even with the object leave, cannot
 * write the log, delete it, or take it out of the own object. It is the
 * person's alone. With max lowered (tacl --log), the oldest lines go.
 */
LOCAL void test_runlog( void )
{
	static T_OBCRD	crd;
	static UB	pbuf[OB_PRT_SIZE(16, 4)];
	T_OBPRT		*p = (T_OBPRT *)pbuf;
	TS_UUID		lg, own, d, again;
	char		ls[40], owns[40], ds[40];
	CONST char	*line;
	CONST UB	*l;
	UB		*x;
	INT		len, n0, n1, n2;
	SZ		asz = 0;

	if ( !tv_have ) KT_SKIP("no tacl");
	/* a run: the log is made by the first one that finds none */
	KT_ASSERT_EQ(script_run("kt記録の最初", "", "<p>export default 5;</p>", "tacl: result 5"), 0);
	KT_ASSERT_ER(knl_usres_find(kt_person(), USRES_K_TACL_LOG, OB_USR_FIND, &lg), E_OK);
	KT_ASSERT_ER(knl_usres_ready(kt_person(), &own), E_OK);
	x = rec_get(&lg, 1, &len);
	KT_ASSERT(x != NULL);
	if ( x == NULL ) return;
	n0 = lines_in(x, len);
	KT_ASSERT(n0 >= 1);
	Kfree(x);

	/* a run that writes an object: one line more, saying what it did */
	KT_ASSERT_ER(make_doc("kt記録の相手", "<p>alpha</p>", &d), E_OK);
	KT_ASSERT_ER(all_may_write(&d), E_OK);
	ts_uuid_to_str(&d, ds, sizeof(ds));
	tm_sprintf(tv_body, (UB *)
		"<p>import { obj } from \"btron:obj\";</p>"
		"<p>const d = obj(\"%s\");</p>"
		"<p>d.write(0, d.read());</p>"
		"<p>export default 6;</p>", ds);
	KT_ASSERT_EQ(script_run("kt記録の台本", "\"object\"", (CONST char *)tv_body, "tacl: result 6"), 0);
	x = rec_get(&lg, 1, &len);
	KT_ASSERT(x != NULL);
	if ( x == NULL ) return;
	n1 = lines_in(x, len);
	KT_ASSERT_EQ(n1, n0 + 1);
	l = last_line(x, len);
	tm_printf((UB *)"  the last line: %s", l);
	KT_ASSERT(has(l, "\"name\":\"kt記録の台本\""));
	KT_ASSERT(has(l, "\"start\":\"20") && has(l, "\"end\":\"20"));
	KT_ASSERT(has(l, "\"script\":\""));
	KT_ASSERT(has(l, "\"hash\":\"") && !has(l, "\"hash\":\"\""));
	KT_ASSERT(has(l, "\"via\":\""));
	KT_ASSERT(has(l, "\"needs\":\"object\""));
	KT_ASSERT(has(l, "\"op\":\"書込み\""));
	KT_ASSERT(has(l, ds));
	KT_ASSERT(has(l, "\"name\":\"kt記録の相手\""));
	KT_ASSERT(has(l, "\"result\":\"ok\""));
	Kfree(x);
	x = rec_get(&lg, 0, &len);
	KT_ASSERT(x != NULL && has(x, "kt記録の台本") && has(x, "kt記録の相手") && has(x, "結果"));
	if ( x != NULL ) Kfree(x);
	(void)ob_del_obj(&d);

	/* the script cannot write it, delete it, or take it away */
	ts_uuid_to_str(&lg, ls, sizeof(ls));
	ts_uuid_to_str(&own, owns, sizeof(owns));
	tm_sprintf(tv_body, (UB *)
		"<p>import { obj, unplace } from \"btron:obj\";</p>"
		"<p>const l = obj(\"%s\"), own = obj(\"%s\");</p>"
		"<p>const r = [];</p>"
		"<p>const t = (f) =&gt; { try { f(); r.push(\"ok\"); } catch (e) { r.push(e.name); } };</p>"
		"<p>t(() =&gt; l.write(1, \"{}\"));</p>"
		"<p>t(() =&gt; l.write(0, \"x\"));</p>"
		"<p>t(() =&gt; l.delete());</p>"
		"<p>t(() =&gt; unplace(own, l));</p>"
		"<p>t(() =&gt; own.write(0, \"x\"));</p>"
		"<p>export default r;</p>", ls, owns);
	KT_ASSERT_EQ(script_run("kt記録を消す台本", "\"object\"", (CONST char *)tv_body,
		"tacl: result [\"DeniedError\",\"DeniedError\",\"DeniedError\",\"DeniedError\",\"DeniedError\"]"), 0);
	KT_ASSERT_ER(knl_usres_find(kt_person(), USRES_K_TACL_LOG, OB_USR_FIND, &again), E_OK);
	KT_ASSERT_EQ(ts_uuid_cmp(&again, &lg), 0);
	x = rec_get(&lg, 1, &len);
	KT_ASSERT(x != NULL);
	if ( x == NULL ) return;
	n2 = lines_in(x, len);
	KT_ASSERT_EQ(n2, n1 + 1);
	KT_ASSERT(has(last_line(x, len), "\"name\":\"kt記録を消す台本\""));
	Kfree(x);

	/* the person's alone: no one else reads or writes it */
	KT_ASSERT_ER(ob_get_prt(&lg, p, sizeof(pbuf), &asz), E_OK);
	KT_ASSERT_EQ(ts_uuid_cmp(&p->owner, kt_person()), 0);
	KT_ASSERT_EQ(p->mode & 077, 0);
	KT_ASSERT_EQ(p->nacl, 0);
	crd.user.d.hi = 0x0123456789abcde1ULL;
	crd.user.d.lo = 0x1032547698badcf1ULL;
	crd.ngrp = 1;
	crd.grp[0] = ob_group_users;
	KT_ASSERT_EQ(knl_ob_permit(&crd, p, 0) & ( OB_OP_READ | OB_OP_WRITE ), 0);
	KT_ASSERT_EQ(knl_ob_permit(&crd, p, 1) & ( OB_OP_READ | OB_OP_WRITE ), 0);
	crd.user = *kt_person();
	KT_ASSERT_EQ(knl_ob_permit(&crd, p, 1) & ( OB_OP_READ | OB_OP_WRITE ), OB_OP_READ | OB_OP_WRITE);

	/* the limit lowered: the oldest lines go, the run's own stays */
	line = "--log max=700";
	KT_ASSERT_EQ(run_arg(line, s_len(line) + 1, "log: max 700 bytes, 0 days (0)"), 0);
	KT_ASSERT_EQ(script_run("kt記録の削り", "", "<p>export default 8;</p>", "tacl: result 8"), 0);
	x = rec_get(&lg, 1, &len);
	KT_ASSERT(x != NULL);
	if ( x != NULL ) {
		tm_printf((UB *)"  %d lines, %d bytes kept (%d before)\n", lines_in(x, len), len, n2);
		KT_ASSERT(len <= 700 || lines_in(x, len) == 1);
		KT_ASSERT(lines_in(x, len) < n2 + 1);
		KT_ASSERT(has(last_line(x, len), "\"name\":\"kt記録の削り\""));
		KT_ASSERT(!has(x, "\"name\":\"kt記録の最初\""));
		Kfree(x);
	}
	x = rec_get(&lg, 0, &len);
	KT_ASSERT(x != NULL && has(x, "kt記録の削り") && !has(x, "kt記録の最初"));
	if ( x != NULL ) Kfree(x);
	line = "--log max=1048576";
	KT_ASSERT_EQ(run_arg(line, s_len(line) + 1, "log: max 1048576 bytes, 0 days (0)"), 0);
}

/* ---------------------------------------------------------------- programs started (11.35.2 btron:prog, 11.35.6) */

/* A part of the suite asked by name with it (make KTONLY=taclv8,ccinst): only that part runs */
#ifdef KT_ONE
LOCAL BOOL tv_part( CONST char *want )
{
	CONST char	*p = KT_ONE;
	INT		i;

	while ( *p != 0 ) {
		for ( i = 0; want[i] != 0 && p[i] == want[i]; i++ ) ;
		if ( want[i] == 0 && ( p[i] == 0 || p[i] == ',' ) ) return TRUE;
		while ( *p != 0 && *p != ',' ) p++;
		if ( *p == ',' ) p++;
	}
	return FALSE;
}
#else
#define tv_part(w)	FALSE
#endif

/*
 * A program the script declares (spawn:lxpkg) runs on a pseudo terminal
 * and hands back its lines and its exit code (lxpkg with no words says
 * how it is used and ends with 2). One it does not declare (bash) is
 * not started: refused by the runtime, and by the native call below it
 * when the runtime's check is got past (Set.prototype.has and
 * Array.prototype.includes made always true).
 */
LOCAL void test_spawn( void )
{
	T_FSTAT	st;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( fs_stat("/bin/lxpkg", &st) < EX_OK ) KT_SKIP("no lxpkg in bin (make CMDS=1)");
	if ( !desk_up() ) KT_SKIP("no desktop");	/* the panel of the leave spawn:lxpkg asks */
	KT_ASSERT_EQ(script_run("kt起動", "\"spawn:lxpkg\"",
		"<p>import { run } from \"btron:prog\";</p>"
		"<p>const out = [];</p>"
		"<p>const r = await run(\"lxpkg\", []);</p>"
		"<p>out.push(r.code, r.lines.some((l) =&gt; l.includes(\"usage: lxpkg add\")));</p>"
		"<p>const t = async () =&gt; { try { await run(\"bash\", [\"-c\", \"echo ran\"]); out.push(\"ran\"); }"
		" catch (e) { out.push(e.name); } };</p>"
		"<p>await t();</p>"
		"<p>Set.prototype.has = function () { return true; };</p>"
		"<p>Array.prototype.includes = function () { return true; };</p>"
		"<p>await t();</p>"
		"<p>export default out;</p>",
		"tacl: result [2,true,\"DeniedError\",\"DeniedError\"]"), 0);
}

/*
 * The log made as it was before R1.600's changes, and grown by many
 * runs: its applist empty, record 0 a large text with control characters
 * in it (written before rt_buf_xml left them out), record 1 about 900KB
 * of runs, each with a program's long output (lxpkg's lines of packages,
 * tabs in them). The run's end then takes a while to write.
 */
#define OL_RUNS		330
#define OL_OUT		40
LOCAL ER old_log( CONST TS_UUID *lg )
{
	static CONST char	out[] = "\"(%d/33) Installing ncurses-terminfo-base\\t(6.5_p20241006-r3)\"";
	UB	*b = (UB *)Kmalloc(1200 * 1024), *j = NULL;
	INT	n = 0, i, k, len, cap = 0, at;
	ID	key;
	ER	er;

	if ( b == NULL ) return E_NOMEM;
	key = ob_opn_obj(lg, OB_OP_R | OB_OP_W | OB_OP_ATRRD | OB_OP_ATRWR);
	if ( key <= 0 ) {
		Kfree(b);
		return (ER)key;
	}
	for ( i = 0; i < OL_RUNS; i++ ) {
		n += tm_sprintf(b + n, (UB *)"{\"id\":\"1-%d\",\"start\":\"2026-12-01T00:00:00Z\",\"end\":\"2026-12-01T00:00:10Z\","
				"\"script\":\"01a0d8c4-5c3a-7a3a-8b3a-3c4d5e6f5c3a\",\"name\":\"kt古い実行\",\"hash\":\"\",\"via\":\"once\","
				"\"from\":\"\",\"needs\":\"spawn:lxpkg\",\"leave\":\"allowed\",\"ops\":[],\"progs\":[{\"name\":\"lxpkg\","
				"\"uuid\":\"01a0d8c4-5480-7c04-a5c3-cba68472ea9d\",\"args\":\"add bash curl git\",\"code\":0,\"out\":[", i);
		for ( k = 0; k < OL_OUT; k++ ) {
			if ( k > 0 ) b[n++] = ',';
			n += tm_sprintf(b + n, (UB *)out, k + 1);
		}
		n += tm_sprintf(b + n, (UB *)"]}],\"result\":\"ok\",\"error\":\"\"}\n");
	}
	er = ob_rpl_rec(key, 1, b, n);
	tm_printf((UB *)"  the old log: record 1 %d bytes (%d)\n", n, er);
	n = tm_sprintf(b, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<p>TACLの実行記録(新しいものが先)</p>\n");
	for ( i = 0; i < OL_RUNS * OL_OUT && n < 1100 * 1024; i++ ) {
		n += tm_sprintf(b + n, (UB *)"<p>　(%d/33) Installing\tbusybox \x1b(B\x0f(1.37.0-r12)</p>\n", i % 33 + 1);
	}
	n += tm_sprintf(b + n, (UB *)"</document>\n</tad>\n");
	if ( er >= E_OK ) er = ob_rpl_rec(key, 0, b, n);
	tm_printf((UB *)"  the old log: record 0 %d bytes (%d)\n", n, er);
	/* the applist empty, as make_log wrote it before */
	len = knl_ob_atr_all(key, 64, &j, &cap);
	at = ( len > 0 ) ? knl_oj_root(j, len) : -1;
	n = ( at >= 0 ) ? knl_oj_set(j, len, cap, at, "applist", (CONST UB *)"{}", 2) : -1;
	if ( er >= E_OK ) er = ( n > 0 ) ? ob_set_atr(key, j, n) : E_OBJ;
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	Kfree(b);
	return er;
}

/* Whether the log's applist names 基本文章編集 */
LOCAL BOOL log_names_editor( CONST TS_UUID *lg )
{
	UB	*j = NULL;
	INT	len, cap = 0;
	BOOL	yes;
	ID	key = ob_opn_obj(lg, OB_OP_ATRRD);

	if ( key <= 0 ) return FALSE;
	len = knl_ob_atr_all(key, 64, &j, &cap);
	ob_cls_obj(key);
	if ( len <= 0 || j == NULL ) return FALSE;
	j[( len < cap ) ? len : cap - 1] = 0;
	yes = has(j, "basic-text-editor");
	Kfree(j);
	return yes;
}

/*
 * What a program writes comes to the script as the text the terminal
 * shows (tacl_job.c sp_bytes): OSC, DCS, the sequences with
 * intermediates (ESC ( B, ESC # 8), the other two-byte ones (ESC 7,
 * ESC \), colours and control characters left out; CR, BS and the CSI
 * that move the cursor (C, G) place what follows, the cells skipped as
 * blanks; the line the cursor is moved up onto (CSI A) is written over,
 * as Claude Code's installer (Bun's Ink) draws its lines: only the
 * cells that differ from the line before, the rest reached by CSI G.
 * The bare escape at the end (ESC ( B ESC [ m, which tput sgr0 writes)
 * makes no line. tail holds the last three lines. The log is first made
 * as it was before (old_log): tellLog's 〈実行記録を開く〉 opens it once
 * the run's end is written, its applist made to name 基本文章編集, and
 * its record 1 keeps the same lines.
 */
LOCAL void test_proglog( void )
{
	T_FSTAT	st;
	TS_UUID	s, lg, *list = NULL;
	ID	pid;
	UD	pos;
	UB	*x;
	INT	len, k, n;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( fs_stat("/bin/tsh", &st) < EX_OK ) KT_SKIP("no tsh in bin (make CMDS=1)");
	if ( !desk_up() ) KT_SKIP("no desktop");	/* the panels of the leave and of tellLog */
	KT_ASSERT_EQ(script_run("kt記録を作る", "", "<p>export default 1;</p>", "tacl: result 1"), 0);
	KT_ASSERT_ER(knl_usres_find(kt_person(), USRES_K_TACL_LOG, OB_USR_FIND, &lg), E_OK);
	KT_ASSERT_ER(old_log(&lg), E_OK);
	KT_ASSERT(!log_names_editor(&lg));
	KT_ASSERT_ER(make_script("kt出力の行", "\"spawn:tsh\"",
		"<p>import { run } from \"btron:prog\";</p>"
		"<p>import { tellLog } from \"btron:desk\";</p>"
		"<p>const E = String.fromCharCode(27);</p>"
		"<p>const out = [`a${E}[1mbold${E}[m\\n`, `${E}]0;title\\x07x${E}(By${E})0z\\n`, '50%\\r100%\\r\\n',"
		" 'q\\bw\\x01\\n', `${E}7${E}[?25l${E}P1$r${E}\\\\v${E}#8\\n`, `a${E}[3Cb\\n`, `日本${E}[6Gx\\n`,"
		" `Checking${E}[10Ginstallation…\\r\\r\\n${E}[?25l\\r${E}[1AInstalling Cl${E}[15Gude C${E}[21Gde${E}[24Gnative`,"
		" `${E}[31Gbuild${E}[37Glatest…\\r\\r\\n\\r${E}[1A✘ Cou${E}[7Gdn't${E}[12Ginstall Claude Code${E}[K\\r\\r\\n`,"
		" `${E}(B${E}[m`].join('');</p>"
		"<p>const r = await run(\"tsh\", [\"-c\", 'printf \"%s\" \"$1\"; exit 1', \"kt\", out]);</p>"
		"<p>const opened = await tellLog(\"kt失敗の知らせ\", ...r.tail);</p>"
		"<p>export default [r.code, r.lines, r.tail, opened];</p>", &s), E_OK);
	pos = log_now();
	pid = start_tacl(&s, sizeof(s));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(push_of(pid, "TACL", "実行記録を開く", SAID_TRIES));
		KT_ASSERT_EQ(end_of(pid, RUN_TMO), 0);
		KT_ASSERT(said_since(pos,
			"tacl: result [1,[\"abold\",\"xyz\",\"100%\",\"w\",\"v\",\"a   b\",\"日本 x\","
			"\"Checking installation…\",\"Installing Claude Code native build latest…\",\"✘ Couldn't install Claude Code\"],"
			"[\"Checking installation…\",\"Installing Claude Code native build latest…\",\"✘ Couldn't install Claude Code\"],true]", 50));
	}
	(void)ob_del_obj(&s);

	/* the log opened in a window of 基本文章編集 after the run's end, its record 1 with the same lines */
	KT_ASSERT(log_names_editor(&lg));
	KT_ASSERT(said_since(pos, "tacl: log: opened for the person", 50));
	for ( k = 0; k < 300 && showing(&lg) == 0; k++ ) tk_dly_tsk(100);
	if ( showing(&lg) == 0 ) {
		char	m[256];

		m[0] = 0;
		(void)wm_msg_text(m, sizeof(m));
		tm_printf((UB *)"  no window of the log; the message line: [%s]\n", m);
	}
	KT_ASSERT(showing(&lg) != 0);
	x = rec_get(&lg, 1, &len);
	KT_ASSERT(x != NULL);
	if ( x != NULL ) {
		tm_printf((UB *)"  the last line: %s", last_line(x, len));
		KT_ASSERT(has(last_line(x, len), "\"out\":[\"abold\",\"xyz\",\"100%\",\"w\",\"v\",\"a   b\",\"日本 x\","
			     "\"Checking installation…\",\"Installing Claude Code native build latest…\",\"✘ Couldn't install Claude Code\"]"));
		/* the arguments keep what the script gave; the lines it wrote do not */
		{
			CONST UB	*o = last_line(x, len);

			for ( ; *o != 0 && !( o[0] == '"' && o[1] == 'o' && o[2] == 'u' && o[3] == 't' && o[4] == '"' ); o++ ) ;
			KT_ASSERT(*o != 0 && !has(o, "\\u001b"));
		}
		Kfree(x);
	}
	/* closed again: record 0 is made again only while no window shows it (test_runlog) */
	n = tl_win_showing(&lg, &list);
	for ( k = 0; k < n; k++ ) {
		if ( kt_tl() != NULL ) (void)tl_win_close(kt_tl(), &list[k]);
	}
	if ( list != NULL ) Kfree(list);
	for ( k = 0; k < 100 && showing(&lg) != 0; k++ ) tk_dly_tsk(100);
	KT_ASSERT_EQ(showing(&lg), 0);
}

#define CC_SCRIPT	"01a0d8c4-5c3a-7a3a-8b3a-3c4d5e6f5c3a"	/* 「Claude Codeを入れる」 of TACLの見本 */
#define CC_HOST		"http://10.0.2.2:2180"			/* the host's test server (tools/httpd_test.py) */
#define CC_HOSTS	"https://10.0.2.2:2182"			/* its TLS port: the test CA's certificate for 10.0.2.2 */
#define CC_LXPKG	"/boot/LXPKG.ELF"			/* lxpkg built for the tests: -m names the mirror */
#define CC_PROGS_TRIES	18000				/* tenths of a second: the packages put in under TCG */
#define CC_HOME		"/USERS/ktest"			/* the test person's own object, by the path from "/" */
#define CC_OTHER	"ktother"			/* another person, whose own object is not the test person's to read */

/* The host's test server answers (NET=user): the address of the user mode network asked of its DHCP server first */
LOCAL BOOL cc_host_up( void )
{
	struct sockaddr_in	sa;
	UW			addr = 0, mask = 0, gw = 0;
	INT			c, i;
	BOOL			up;

	if ( so_getifaddr(&addr, &mask, &gw) < E_OK ) return FALSE;
	if ( addr == 0 || ( lwip_ntohl(addr) >> 24 ) != 10 ) {
		if ( so_dhcp_start() < E_OK ) return FALSE;
		for ( i = 0; i < 150; i++ ) {
			if ( so_getifaddr(&addr, &mask, &gw) >= E_OK && ( lwip_ntohl(addr) >> 24 ) == 10 ) break;
			tk_dly_tsk(100);
		}
		if ( ( lwip_ntohl(addr) >> 24 ) != 10 ) return FALSE;
	}
	c = so_socket(AF_INET, SOCK_STREAM, 0);
	if ( c < 0 ) return FALSE;
	net_addr(&sa, 0x0a000202, 2180);
	up = (BOOL)( so_connect(c, (struct sockaddr *)&sa, sizeof(sa)) >= 0 );
	so_close(c);
	return up;
}

/*
 * The desktop's panel that asks for the administrator's password (dtadmin.c),
 * once one more than seen has come up, answered as the person would: the
 * test person's password put in its box (part 1) and Enter
 */
LOCAL BOOL cc_admin_answer( INT seen, INT tries )
{
	T_WMPART	pt;
	BOOL		menu;
	INT		pid, i, n, k;

	for ( k = 0; k < tries && dt_admin_panels() <= seen; k++ ) tk_dly_tsk(100);
	if ( dt_admin_panels() <= seen ) {
		tm_printf((UB *)"  no panel asking for the administrator's password\n");
		return FALSE;
	}
	for ( k = 0; k < 50; k++ ) {
		/* the open panel with a box of hidden letters numbered 1 */
		for ( pid = wm_panel_last(); pid >= 1; pid-- ) {
			n = knl_pn_count(pid, &menu);
			for ( i = 0; i < n && !menu; i++ ) {
				if ( knl_pn_part(pid, i, &pt) < E_OK || WM_PT_KIND(pt.type) != WM_PT_SECRET || pt.num != 1 ) continue;
				if ( wm_panel_set_text(pid, 1, (CONST UB *)KT_PW) < E_OK ) continue;
				tk_dly_tsk(200);
				hid_key(0x28);		/* Enter agrees (dt_pn_run) */
				tm_printf((UB *)"  the administrator's password given in panel %d\n", pid);
				return TRUE;
			}
		}
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  the panel asking for the password not found\n");
	return FALSE;
}

/*
 * The run to its end: the administrator's password given in each panel
 * that asks for it -- lxpkg asks again when the rights given have gone
 * by while it still writes, as it does under TCG -- and 〈了解〉 pushed
 * at the end. Whether the password was asked for at least once.
 */
LOCAL BOOL cc_until_end( ID pid, INT seen, INT tries )
{
	INT	k, n = 0;

	for ( k = 0; k < tries; k += 300 ) {
		if ( dt_admin_panels() > seen ) {
			if ( !cc_admin_answer(seen, 10) ) return FALSE;
			seen = dt_admin_panels();
			n++;
			continue;
		}
		if ( push_of(pid, "TACL", "了解", 300) ) {
			tm_printf((UB *)"  the administrator's password asked for %d times\n", n);
			return ( n > 0 );
		}
	}
	return FALSE;
}

/*
 * Whether a window that shows box holds an element whose xmlTAD names w:
 * a link put while the box is shown goes into the window's content, and
 * reaches the box's record 0 only when the window saves
 */
LOCAL BOOL cc_shown_has( CONST TS_UUID *box, CONST char *w )
{
	TS_UUID	*list = NULL;
	T_SHCRD	*rd;
	UW	ids[64];
	UB	*b;
	SZ	need, len;
	INT	n = tl_win_showing(box, &list), i, k, m;
	BOOL	found = FALSE;

	for ( i = 0; i < n && !found; i++ ) {
		if ( shc_open(&list[i], &rd) < E_OK ) continue;
		m = ( shc_snap(rd) >= E_OK ) ? shc_find(rd, SHC_A_EVERY, NULL, ids, 64) : 0;
		for ( k = 0; k < m && k < 64 && !found; k++ ) {
			need = 0;
			if ( shc_text(rd, ids[k], NULL, 0, &need) < E_OK && need <= 0 ) continue;
			b = (UB *)Kmalloc(need + 1);
			if ( b == NULL ) continue;
			if ( shc_text(rd, ids[k], b, need + 1, &len) >= E_OK ) {
				b[len] = 0;
				found = has(b, w);
			}
			Kfree(b);
		}
		shc_close(rd);
	}
	if ( list != NULL ) Kfree(list);
	return found;
}

/*
 * The script run to its end, the administrator's password given in each
 * panel that asks for it while it runs (lxpkg del asks as lxpkg add
 * does): what it ended with, its result looked for on the console
 */
LOCAL INT cc_run_admin( CONST TS_UUID *scr, CONST char *expect )
{
	UD	pos = log_now();
	INT	seen = dt_admin_panels(), k;
	T_PSTS	psts;
	ID	pid = start_tacl(scr, sizeof(*scr));

	if ( pid <= 0 ) return -1000;
	psts.exitcd = -1;
	for ( k = 0; k < RUN_TMO / 1000; k++ ) {
		if ( dt_admin_panels() > seen ) {
			(void)cc_admin_answer(seen, 10);
			seen = dt_admin_panels();
		}
		if ( ts_wai_prc(pid, &psts, 1000) >= E_OK ) break;
	}
	if ( k >= RUN_TMO / 1000 ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		psts.exitcd = -2000;
	}
	tm_printf((UB *)"  tacl ended with %d\n", psts.exitcd);
	if ( expect != NULL ) KT_ASSERT(said_since(pos, expect, 50));
	return psts.exitcd;
}

/*
 * The script 「Claude Codeを入れる」 run from start to end against the
 * host's copy of Alpine's mirror and the fake of Claude Code's installer
 * (tools/tests/claude_test): no mirror outside and no claude.ai asked,
 * no program of Claude Code on the disk. The installer and what it
 * fetches come over HTTPS, as the real ones do: Alpine's curl (OpenSSL)
 * checks the certificate of the host's TLS port against the test CA the
 * script is given (cacert, CURL_CA_BUNDLE). The fake installer goes the
 * official one's steps with its commands (id -u, command -v, the
 * manifest read by bash, sha256sum); the fake claude checks what the
 * real one needs as it starts (/proc/sys/vm/mmap_min_addr, /proc/self/exe
 * of a program loaded by ld-musl) and installs itself by coreutils' cp,
 * which tries FICLONE and copies by copy_file_range, as Bun's copyFile. lxpkg of bin is the one built
 * for the tests while it runs. The person's answers: 〈はい〉 to what it
 * will do, 〈了解〉 to the end. It puts in the packages, runs the
 * installer with Linux's uname (the fake one stops on any other), finds
 * claude in HOME's .local/bin, and puts a link to コード編集 in the box.
 * What it put in is taken out again by a script of the same API.
 */
LOCAL void test_ccinst( void )
{
	static char	line[256];
	T_FSTAT		st;
	TS_UUID		box, s;
	ID		pid;
	UD		pos;
	TS_UUID		other;
	UB		*x;
	INT		len, rc, admins;

	if ( !tv_have ) KT_SKIP("no tacl");
	if ( fs_stat("/bin/lxpkg", &st) < EX_OK || fs_stat(CC_LXPKG, &st) < EX_OK ) KT_SKIP("no lxpkg (make CMDS=1)");
	if ( !cc_host_up() ) KT_SKIP("no host test server (NET=user)");
	if ( !desk_up() ) KT_SKIP("no desktop");
	/*
	 * No answer kept for watching other windows: putting the link in the
	 * cabinet the desktop shows is a write of the cabinet the script may
	 * make, which asks nothing (tessronos.program.peekWrite)
	 */
	KT_ASSERT_ER(answer_set("-1"), E_OK);
	/* the test's lxpkg in place of the system's while the script runs */
	KT_ASSERT(fs_rename("/bin/lxpkg", "/bin/lxpkg.sys") >= EX_OK);
	{
		INT	in = fs_open(CC_LXPKG, O_RDONLY), out = fs_open("/bin/lxpkg", O_WRONLY | O_CREAT | O_TRUNC), n;
		UB	*b = (UB *)Kmalloc(64 * 1024);

		KT_ASSERT(in >= 0 && out >= 0 && b != NULL);
		while ( in >= 0 && out >= 0 && b != NULL && ( n = fs_read(in, b, 64 * 1024) ) > 0 ) {
			KT_ASSERT_EQ(fs_write(out, b, n), n);
		}
		if ( b != NULL ) Kfree(b);
		if ( in >= 0 ) fs_close(in);
		if ( out >= 0 ) fs_close(out);
		KT_ASSERT(fs_chmod("/bin/lxpkg", 0755) >= EX_OK);
	}
	tm_sprintf((UB *)line, (UB *)"%s mirror=" CC_HOST "/alpine installer=" CC_HOSTS "/claude-test/install.sh"
		   " cacert=" CC_HOST "/claude-test-ca.pem", CC_SCRIPT);
	admins = dt_admin_panels();
	pos = log_now();
	pid = start_tacl(line, s_len(line) + 1);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(push_of(pid, "TACL", "はい", SAID_TRIES));
		KT_ASSERT(cc_until_end(pid, admins, CC_PROGS_TRIES));
		rc = end_of(pid, RUN_TMO);
		tm_printf((UB *)"  tacl ended with %d\n", rc);
		KT_ASSERT_EQ(rc, 0);
		KT_ASSERT(said_since(pos, "tacl: spawn 1: lxpkg started", 50));
		KT_ASSERT(said_since(pos, "put in coreutils-", 50));
		KT_ASSERT(said_since(pos, "downloader curl, jq false, zstd false", 50));
		KT_ASSERT(said_since(pos, "platform linux-" TV_CC_ARCH "-musl", 50));
		KT_ASSERT(said_since(pos, "mmap_min_addr 65536, execPath checked", 50));
		KT_ASSERT(said_since(pos, "fake claude installed in " CC_HOME "/.local/bin", 50));
		KT_ASSERT(said_since(pos, CC_HOME "/.local/bin/claude", 50));
		KT_ASSERT(said_since(pos, "1.0.0-test (fake Claude Code)", 50));
		KT_ASSERT(said_since(pos, "tacl: result \"installed\"", 50));
		KT_ASSERT(!said_since(pos, "watching other programs' windows", 1));
	}
	KT_ASSERT(fs_stat(CC_HOME "/.local/bin/claude", &st) >= EX_OK);
	KT_ASSERT(fs_stat(CC_HOME "/.local/share/claude/versions/1.0.0-test", &st) >= EX_OK);
	KT_ASSERT(fs_stat(CC_HOME "/.claude.json", &st) >= EX_OK);
	/* the roots the real installer's curl checks claude.ai's certificate with, put in by lxpkg (ca-certificates-bundle) */
	KT_ASSERT(fs_stat("/etc/ssl/certs/ca-certificates.crt", &st) >= EX_OK && st.size > 100000);
	/* the link to コード編集 in the box: the test person's cabinet (th_user_box), the machine's when there is none */
	if ( knl_usres_find(kt_person(), USRES_K_CABINET, OB_USR_FIND, &box) < E_OK ) {
		KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_CABINET, &box), E_OK);
	}
	x = rec_get(&box, 0, &len);
	KT_ASSERT(( x != NULL && has(x, "01a0d8c4-5620-7a01-8b12-3c4d5e6f5620") )
		  || cc_shown_has(&box, "01a0d8c4-5620-7a01-8b12-3c4d5e6f5620"));
	if ( x != NULL ) Kfree(x);

	/*
	 * HOME is the test person's own object, and another person's is there
	 * in USERS but not to be read (0700, the object layer judging)
	 */
	KT_ASSERT(knl_ob_user_make((CONST UB *)CC_OTHER, (CONST UB *)"kt-other-pw", FALSE, &other) >= E_OK);
	KT_ASSERT(knl_usres_ready(&other, &s) >= E_OK);
	KT_ASSERT_ER(make_script("ktHOME", "\"spawn:bash\"",
		"<p>import { run } from \"btron:prog\";</p>"
		"<p>const r = await run(\"bash\", [\"-c\", 'echo \"$HOME\"; shopt -s nullglob dotglob; m=(\"$HOME\"/*);"
		" [ ${#m[@]} -gt 0 ] &amp;&amp; echo mine; test -e /USERS/" CC_OTHER " &amp;&amp; echo there;"
		" o=(/USERS/" CC_OTHER "/*); [ ${#o[@]} -gt 0 ] &amp;&amp; echo read || echo denied']);</p>"
		"<p>export default r.lines;</p>", &s), E_OK);
	KT_ASSERT_EQ(run_once(&s, "tacl: result [\"" CC_HOME "\",\"mine\",\"there\",\"denied\"]"), 0);
	(void)ob_del_obj(&s);

	/* what it put in taken out: the same API, the packages, HOME's files, the link */
	KT_ASSERT_ER(make_script("kt入れたものを除く", "\"spawn:lxpkg\",\"spawn:bash\",\"object\"",
		"<p>import { run } from \"btron:prog\";</p>"
		"<p>import { obj, unplace } from \"btron:obj\";</p>"
		"<p>import { box } from \"btron:user\";</p>"
		"<p>const a = await run(\"bash\", [\"-c\", 'rm -rf \"$HOME/.claude\" \"$HOME/.local\" \"$HOME/.claude.json\"']);</p>"
		"<p>const b = await run(\"lxpkg\", [\"del\", \"bash\", \"curl\", \"git\", \"ripgrep\", \"coreutils\"]);</p>"
		"<p>unplace(box(), obj(\"01a0d8c4-5620-7a01-8b12-3c4d5e6f5620\"));</p>"
		"<p>export default [a.code, b.code];</p>", &s), E_OK);
	KT_ASSERT_EQ(cc_run_admin(&s, "tacl: result [0,0]"), 0);
	(void)ob_del_obj(&s);
	KT_ASSERT(fs_unlink("/bin/lxpkg") >= EX_OK);
	KT_ASSERT(fs_rename("/bin/lxpkg.sys", "/bin/lxpkg") >= EX_OK);
}

LOCAL void test_end( void )
{
	INT	t;

	if ( lv_on ) {
		lv_on = FALSE;
		for ( t = 0; t < 30 && !lv_done; t++ ) tk_dly_tsk(100);
	}
	if ( tv_tl != NULL ) {
		tl_close(tv_tl);
		tv_tl = NULL;
		ob_cls_obj(tv_port);
		(void)ob_del_obj(&tv_ch);
	}
	if ( tv_have ) (void)answer_set("-1");
	if ( tv_desk ) {
		dt_quit();
		tv_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_taclv8( void )
{
	/* the leave of the scripts run with no 付箋 allowed as they are asked (ktest_taclseal.c) */
	kt_tacl_leave_answer(TRUE);
	if ( tv_part("tacllog") ) {
		/* the lines of programs started, and the panel that opens the log of runs, alone */
		KT_RUN(test_present);
		KT_RUN(test_proglog);
		KT_RUN(test_runlog);
		KT_RUN(test_end);
		kt_tacl_leave_answer(FALSE);
		return;
	}
	if ( tv_part("ccinst") ) {
		/* programs started, and the script that brings in Claude Code, alone */
		KT_RUN(test_present);
		KT_RUN(test_spawn);
		KT_RUN(test_ccinst);
		KT_RUN(test_end);
		kt_tacl_leave_answer(FALSE);
		return;
	}
	KT_RUN(test_present);
	KT_RUN(test_value);
	KT_RUN(test_links);
	KT_RUN(test_objread);
	KT_RUN(test_import);
	KT_RUN(test_device);
	KT_RUN(test_leave_on);
	KT_RUN(test_devtypes);
	KT_RUN(test_sound);
	KT_RUN(test_console);
	KT_RUN(test_time);
	KT_RUN(test_channel);
	KT_RUN(test_dynimport);
	KT_RUN(test_needs);
	KT_RUN(test_lines);
	KT_RUN(test_net);
	KT_RUN(test_stick);
	KT_RUN(test_unseen);
	KT_RUN(test_media);
	KT_RUN(test_abort);
	KT_RUN(test_ask);
	KT_RUN(test_func);
	KT_RUN(test_content);
	KT_RUN(test_edit);
	KT_RUN(test_print);
	KT_RUN(test_print_apps);
	KT_RUN(test_vop);
	KT_RUN(test_text);
	KT_RUN(test_user);
	KT_RUN(test_ids);
	KT_RUN(test_hold);
	KT_RUN(test_batch);
	KT_RUN(test_bypass);
	KT_RUN(test_proglog);
	KT_RUN(test_runlog);
	KT_RUN(test_spawn);
	KT_RUN(test_end);
	kt_tacl_leave_answer(FALSE);
}
