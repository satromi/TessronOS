/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_stick.c
 *	スクリプトの付箋 (docs/design/11-desktop.md 11.34.1): a script
 *	stuck on another program's window works its parts as the person
 *	would, and windows worked off the screen.
 *
 *	- serial: an operation that names the serial its writer read
 *	  (OB_OPE_SERIAL) is done while the part is as it was read, refused
 *	  with E_CTX once it changed, and its own write does not move the
 *	  serial; a window's close the same.
 *	- unseen: a window kept off the screen for a process (wm_obj_unseen)
 *	  is made hidden, and shown by another's OB_WP_SHOWN; one asked for
 *	  and then forgotten is made as usual.
 *	- stick: the program of the window ("ktstick", tests/uprog/svcprog.c
 *	  SP_STICK) is another process. The script's link let go on the band
 *	  of its window (dt_stick_carry) starts マイクロスクリプト as its 付箋:
 *	  a window of its own, subordinate to that one ("sub" in its
 *	  metadata). The script finds the window and its parts by their
 *	  names and reads them; its first push asks the person (the panel of
 *	  the desktop's), and once allowed, the program is told the push as
 *	  the person's press is, with who did it. A push after the person
 *	  changed the part since it was read is refused ($ERR 3); its letters
 *	  go into the box; it waits for the person's press. A link let go on
 *	  the work area is not stuck. The 付箋's window closed takes it off:
 *	  the script ends and the program stays. Stuck again (dt_stick_on,
 *	  as 〈実行〉's 付箋として貼る does), it ends with the window.
 *	- vopen: VOPEN ...:1 opens a text off the screen (基本文章編集's
 *	  window hidden, without the keys, its program's own showing it
 *	  refused), and VCLOSE shows it before asking it to close.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/hid.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/tad.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_STICK	71		/* as tests/uprog/svcprog.c */

#ifdef _X64_
#define ST_ARCH		"x86_64"
#else
#define ST_ARCH		"aarch64"
#endif

LOCAL BOOL	st_desk = FALSE;	/* the desktop was started here: ended at the end */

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

LOCAL ER win_make( UINT sub, CONST char *name, CONST char *json, TS_UUID *u )
{
	T_OBCRE	c;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = sub;
	c.name = (CONST UB *)name;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	return ob_cre_obj(&c, u);
}

/* ---------------------------------------------------------------- serial */

LOCAL void test_serial( void )
{
	TS_UUID		win, pnl, part;
	T_OBMAP		m;
	ID		kw, kp, kpt;
	SZ		asz = 0;
	UB		buf[sizeof(T_OBWOPE) + sizeof(UW)];
	T_OBWOPE	op;
	UW		ser;
	INT		v = 0, got = -1;
	ER		er;

	er = win_make(OB_S_WINDOW, "ktstick-ser", "{\"rect\":[60,60,360,260],\"attr\":3}", &win);
	if ( er == E_NOSPT || er == E_NOEXS ) KT_SKIP("no window manager");
	KT_ASSERT_ER(er, E_OK);
	kw = ob_opn_obj(&win, OB_OP_ALL);
	KT_ASSERT_ER(win_make(OB_S_PANEL, "ktstick-pnl", "{\"rect\":[0,0,200,100]}", &pnl), E_OK);
	kp = ob_opn_obj(&pnl, OB_OP_ALL);
	knl_memset(&m, 0, sizeof(m));
	KT_ASSERT_ER(ob_map_rec(kp, 0, kw, &m), E_OK);
	KT_ASSERT_ER(win_make(OB_S_PART, NULL,
		"{\"name\":\"turn\",\"tessronos\":{\"part\":{\"kind\":5,\"rect\":[0,0,80,24]}}}", &part), E_OK);
	kpt = ob_opn_obj(&part, OB_OP_ALL);
	m.x = 10;
	m.y = 10;
	KT_ASSERT_ER(ob_map_rec(kpt, 0, kp, &m), E_OK);
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_STATE, 0, &v, sizeof(v), &asz), E_OK);

	knl_memset(&op, 0, sizeof(op));
	op.op = OB_OPE_PUSH;
	op.flags = OB_OPE_SERIAL;
	knl_memcpy(buf, &op, sizeof(op));
	/* a serial it did not read: nothing done */
	ser = knl_ob_chg_serial(&part) + 1;
	knl_memcpy(buf + sizeof(op), &ser, sizeof(ser));
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_OPE, 0, buf, sizeof(buf), &asz), E_CTX);
	KT_ASSERT_ER(ob_rea_rec(kpt, OB_WR_STATE, 0, &got, sizeof(got), &asz), E_OK);
	KT_ASSERT_EQ(got, 0);
	/* the one it read: done, and the serial moves on with the value, not with the write */
	ser = knl_ob_chg_serial(&part);
	knl_memcpy(buf + sizeof(op), &ser, sizeof(ser));
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_OPE, 0, buf, sizeof(buf), &asz), E_OK);
	KT_ASSERT_ER(ob_rea_rec(kpt, OB_WR_STATE, 0, &got, sizeof(got), &asz), E_OK);
	KT_ASSERT_EQ(got, 1);
	KT_ASSERT(knl_ob_chg_serial(&part) != ser);
	/* read, then changed by another: refused */
	ser = knl_ob_chg_serial(&part);
	v = 0;
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_STATE, 0, &v, sizeof(v), &asz), E_OK);
	knl_memcpy(buf + sizeof(op), &ser, sizeof(ser));
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_OPE, 0, buf, sizeof(buf), &asz), E_CTX);
	/* an operation without the serial is as before, and one too short for its serial is refused */
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_OPE, 0, buf, sizeof(op), &asz), E_PAR);
	ser = knl_ob_chg_serial(&part);
	op.flags = 0;
	KT_ASSERT_ER(ob_wri_rec(kpt, OB_WR_OPE, 0, &op, sizeof(op), &asz), E_OK);
	KT_ASSERT(knl_ob_chg_serial(&part) != ser);
	/* a window's close names the window's serial */
	op.op = OB_OPE_CLOSE;
	op.flags = OB_OPE_SERIAL;
	knl_memcpy(buf, &op, sizeof(op));
	ser = knl_ob_chg_serial(&win) + 1;
	knl_memcpy(buf + sizeof(op), &ser, sizeof(ser));
	KT_ASSERT_ER(ob_wri_rec(kw, OB_WR_OPE, 0, buf, sizeof(buf), &asz), E_CTX);

	ob_cls_obj(kpt);
	ob_cls_obj(kp);
	ob_cls_obj(kw);
	(void)ob_del_obj(&win);
	(void)ob_del_obj(&part);
	(void)ob_del_obj(&pnl);
	wm_update();
}

/* ---------------------------------------------------------------- unseen */

LOCAL void test_unseen( void )
{
	TS_UUID		obj, win;
	char		us[40], j[160];
	T_WMWIN		w;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		kw;
	INT		wid;
	ER		er;

	(void)ts_gen_uuid(&obj);
	ts_uuid_to_str(&obj, us, sizeof(us));
	tm_sprintf((UB *)j, (UB *)"{\"rect\":[80,80,380,280],\"attr\":7,\"shows\":\"%s\"}", us);
	KT_ASSERT_ER(wm_obj_unseen(&obj, 1), E_OK);
	er = win_make(OB_S_WINDOW, "ktstick-unseen", j, &win);
	if ( er == E_NOSPT || er == E_NOEXS ) KT_SKIP("no window manager");
	KT_ASSERT_ER(er, E_OK);
	wid = wm_obj_wid(&win);
	KT_ASSERT(wid > 0);
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	KT_ASSERT_EQ((INT)w.visible, 0);
	KT_ASSERT(wm_focused() != wid);
	/* shown by a write that is not its program's (the kernel's task, here) */
	kw = ob_opn_obj(&win, OB_OP_ALL);
	KT_ASSERT_ER(ob_rea_rec(kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz), E_OK);
	wp.flags |= OB_WP_SHOWN;
	wp.z = 1;
	KT_ASSERT_ER(ob_wri_rec(kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz), E_OK);
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	KT_ASSERT((INT)w.visible != 0);
	ob_cls_obj(kw);
	(void)ob_del_obj(&win);
	/* asked for and forgotten: as any window */
	KT_ASSERT_ER(wm_obj_unseen(&obj, 1), E_OK);
	KT_ASSERT_ER(wm_obj_unseen(&obj, 0), E_OK);
	KT_ASSERT_ER(win_make(OB_S_WINDOW, "ktstick-seen", j, &win), E_OK);
	wid = wm_obj_wid(&win);
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	KT_ASSERT((INT)w.visible != 0);
	(void)ob_del_obj(&win);
	wm_update();
}

/* ---------------------------------------------------------------- the desktop and the programs */

LOCAL BOOL desk_up( void )
{
	TS_UUID	d;
	INT	t;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK && dt_first_win() != NULL ) {
		return TRUE;
	}
	if ( dt_start() < E_OK ) {
		return FALSE;
	}
	st_desk = TRUE;
	for ( t = 0; t < 600 && ( dt_first_win() == NULL || ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ); t++ ) {
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	if ( !kt_desk_settled() ) return FALSE;
	return (BOOL)( dt_first_win() != NULL && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK );
}

/* A program object of SVCPROG */
LOCAL ER make_prog( TS_UUID *prog )
{
	CONST char	*meta = "{\"name\":\"ktstick\",\"refCount\":0,"
				"\"tessronos\":{\"exec\":{\"record\":0,\"arch\":\"" ST_ARCH "\"}}}";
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
	if ( key <= 0 || buf == NULL || ob_apd_rec(key, OB_RT_PROG, 0, &recno) < E_OK ) {
		er = E_OBJ;
	}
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
	arg[1] = 300;			/* s it waits to be closed */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = *prog;
	c.arg = arg;
	c.argsz = sizeof(arg);
	er = ob_cre_obj(&c, &pu);
	return ( er < E_OK ) ? (ID)er : knl_prc_of_uuid(&pu);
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

LOCAL BOOL alive( ID pid )
{
	T_RPRC	rp;

	return (BOOL)( pid > 0 && ts_ref_prc(pid, &rp) >= E_OK );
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

LOCAL UB	said_buf[32 * 1024];

LOCAL BOOL said_since( UD pos, CONST char *w, INT tries )
{
	UB	*buf = said_buf;
	INT	t, n = 0, k;

	for ( t = 0; t < tries; t++ ) {
		while ( n < (INT)sizeof(said_buf) - 1 && ( k = tm_log_read(&pos, buf + n, (INT)sizeof(said_buf) - 1 - n) ) > 0 ) n += k;
		buf[n] = 0;
		if ( has(buf, w) ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, said_buf, (INT)sizeof(said_buf)) > 0 ) ;
	return pos;
}

/*
 * The answer kept in the program object for watching others' windows
 * set ("-1": not asked). The person's own answer, kept in their own
 * object in USERS (tessronos.peek and the program's UUID) by the
 * desktop when they were asked, is taken away too: one kept by an
 * earlier test or run on the same disk would answer for them, and no
 * panel would be shown.
 */
LOCAL ER answer_set( CONST TS_UUID *prog, CONST char *val )
{
	TS_UUID	own;
	char	id[TS_UUID_STRLEN + 1];
	UB	*j = NULL;
	INT	len, cap = 0, at, n;
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD | OB_OP_ATRWR);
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
	if ( er >= E_OK && ts_uuid_to_str(prog, id, sizeof(id)) >= E_OK
	  && knl_usres_find(kt_person(), NULL, OB_USR_FIND, &own) >= E_OK
	  && ( key = ob_opn_obj(&own, OB_OP_ATRRD | OB_OP_ATRWR) ) > 0 ) {
		j = NULL;
		cap = 0;
		len = knl_ob_atr_all(key, 64, &j, &cap);
		if ( len > 0 && ( at = knl_oj_path(j, len, "tessronos", "peek") ) >= 0
		  && ( n = knl_oj_drop(j, len, at, id) ) > 0 ) {
			er = ob_set_atr(key, j, n);
		}
		if ( j != NULL ) Kfree(j);
		ob_cls_obj(key);
	}
	knl_wmobj_peek_forget_prog(prog);	/* what the kernel remembers of the answer, too */
	return er;
}

LOCAL INT front_panel( void )
{
	INT	wid = wm_panel_front(), pid, last = wm_panel_last();

	for ( pid = 1; wid > 0 && pid <= last; pid++ ) {
		if ( wm_panel_wid(pid) == wid ) return pid;
	}
	return 0;
}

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
		tk_dly_tsk(50);
	}
}

LOCAL void click_part( INT pid, INT num )
{
	T_DPRECT	r;

	if ( wm_panel_part_screen(pid, num, &r) >= E_OK ) {
		click_at(( r.left + r.right ) / 2, ( r.top + r.bottom ) / 2);
	}
}

/* The person's press on the switch of "ktstick": at its middle, as SP_STICK places it */
LOCAL void press_turn( INT wid )
{
	T_WMWIN	w;

	if ( wm_ref(wid, &w) >= E_OK ) {
		wm_raise(wid);
		click_at(w.work.left + 10 + 20 + 40, w.work.top + 10 + 20 + 12);
	}
}

/* A link of a figure stuck: the figure opened with マイクロスクリプト */
LOCAL void link_of( CONST TS_UUID *fig, T_VOBJ *v )
{
	tad_vobj_init(v);
	v->target = *fig;
	v->recno = -1;
}

LOCAL CONST char st_script[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\"><document>"
	"<p>VERSION 3</p>"
	"<p>PROLOGUE</p>"
	"<p>  LOCAL W, P, M, V</p>"
	"<p>  WFIND W</p>"
	"<p>  LOG \"st win %d\", $ERR</p>"
	"<p>  PARTFIND P, W, \"turn\"</p>"
	"<p>  PARTFIND M, W, \"memo\"</p>"
	"<p>  LOG \"st find %d\", $ERR</p>"
	"<p>  PARTGET V, P</p>"
	"<p>  LOG \"st get %d %d\", $ERR, V</p>"
	"<p>  PARTPUSH P</p>"
	"<p>  LOG \"st push %d\", $ERR</p>"
	"<p>  PARTGET V, P</p>"
	"<p>  LOG \"st got %d\", V</p>"
	"<p>  LOG \"st ready\"</p>"
	"<p>  SLEEP 3000</p>"
	"<p>  PARTPUSH P</p>"
	"<p>  LOG \"st stale %d\", $ERR</p>"
	"<p>  PARTTEXT M, \"abc\"</p>"
	"<p>  LOG \"st text %d\", $ERR</p>"
	"<p>  PARTWAIT V, P : 30</p>"
	"<p>  LOG \"st wait %d %d\", $ERR, V</p>"
	"<p>  PARTWAIT V, P : 300</p>"
	"<p>END</p>"
	"</document></tad>";

LOCAL CONST char st_app_json[] =
	",\"applist\":{\"microscript\":{\"name\":\"マイクロスクリプト\",\"defaultOpen\":true}}}";

/* A script: a figure linking a text whose name begins with SCRIPT */
LOCAL ER make_script( CONST char *name, CONST char *text, CONST TS_UUID *also, TS_UUID *fig, TS_UUID *scr )
{
	static UB	xml[1400];
	static char	json[256];
	char		us[40], vs[40], ua[40], va[40];
	TS_UUID		v1, v2;
	ER		er;

	er = make_object("{\"name\":\"SCRIPT:ktstick\"}", text, scr);
	if ( er < E_OK ) return er;
	(void)ts_gen_uuid(&v1);
	(void)ts_gen_uuid(&v2);
	ts_uuid_to_str(scr, us, sizeof(us));
	ts_uuid_to_str(&v1, vs, sizeof(vs));
	if ( also != NULL ) {
		ts_uuid_to_str(also, ua, sizeof(ua));
		ts_uuid_to_str(&v2, va, sizeof(va));
		tm_sprintf(xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
			   "<link id=\"%s_0.xtad\" vobjid=\"%s\" vobjleft=\"10\" vobjtop=\"10\" vobjright=\"160\" vobjbottom=\"41\"/>"
			   "<link id=\"%s_0.xtad\" vobjid=\"%s\" vobjleft=\"10\" vobjtop=\"60\" vobjright=\"160\" vobjbottom=\"91\"/>"
			   "</figure></tad>", us, vs, ua, va);
	} else {
		tm_sprintf(xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
			   "<link id=\"%s_0.xtad\" vobjid=\"%s\" vobjleft=\"10\" vobjtop=\"10\" vobjright=\"160\" vobjbottom=\"41\"/>"
			   "</figure></tad>", us, vs);
	}
	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\"%s", name, st_app_json);
	er = make_object(json, (CONST char *)xml, fig);
	if ( er < E_OK ) (void)ob_del_obj(scr);
	return er;
}

LOCAL void test_stick( void )
{
	TS_UUID		app, ms, fig, scr, fw;
	T_OBREF		r;
	T_WMWIN		w, f;
	T_VOBJ		v;
	T_DTREQ		rq;
	UB		j[1024];
	SZ		asz = 0;
	ID		apid, mpid, k;
	INT		wid, fwid = 0, panels, front = 0, t;
	UD		pos;
	char		fs[40], ws[40];

	link_of(&fig, &v);			/* let go at the end whatever happens */
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_MICROSCRIPT, &ms), E_OK);
	if ( ob_ref_obj(&ms, &r) < E_OK ) KT_SKIP("no microscript program");
	if ( make_prog(&app) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(answer_set(&ms, "-1"), E_OK);	/* the first time: asked */
	KT_ASSERT_ER(make_script("ktstick付箋", st_script, NULL, &fig, &scr), E_OK);
	pos = log_now();
	apid = start_app(&app);
	KT_ASSERT(apid > 0);
	if ( !said_since(pos, "ktstick: up", 200) ) {
		tm_printf((UB *)"  the program of the window ended with %d\n", end_of(apid, 3000));
		apid = 0;
		KT_ASSERT(FALSE);
		goto done;
	}
	wid = win_of(apid, "ktstick", 50);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto done;
	link_of(&fig, &v);
	KT_ASSERT(dt_stick_able(&v));

	/* let go on the work area: not stuck */
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_CARRY;
	rq.target = fig;
	KT_ASSERT(!dt_stick_carry(&rq, w.work.left + 200, w.work.top + 150));
	KT_ASSERT_EQ(showing(&fig), 0);

	/* let go on its band: stuck there */
	panels = dt_peek_panels();
	KT_ASSERT(dt_stick_carry(&rq, ( w.outer.left + w.outer.right ) / 2, w.outer.top + 8));
	for ( t = 0; t < 300 && ( fwid = showing(&fig) ) <= 0; t++ ) tk_dly_tsk(100);
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) goto done;
	mpid = wm_obj_maker(fwid);
	KT_ASSERT(mpid > 0 && mpid != apid);
	KT_ASSERT_ER(wm_ref(fwid, &f), E_OK);
	KT_ASSERT_EQ(f.parent, wid);			/* subordinate to it */
	KT_ASSERT(f.outer.top < w.outer.top && f.outer.bottom > w.outer.top);	/* standing up from its band */
	/* what is stuck where, in the 付箋's window object */
	KT_ASSERT_ER(wm_obj_uuid(fwid, &fw), E_OK);
	k = ob_opn_obj(&fw, OB_OP_ATRRD);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_get_atr(k, j, sizeof(j) - 1, &asz), E_OK);
		j[( asz < (SZ)sizeof(j) ) ? asz : (SZ)sizeof(j) - 1] = 0;
		ts_uuid_to_str(&fig, fs, sizeof(fs));
		{
			TS_UUID	wu;

			(void)wm_obj_uuid(wid, &wu);
			ts_uuid_to_str(&wu, ws, sizeof(ws));
		}
		KT_ASSERT(has(j, "\"shows\":"));
		KT_ASSERT(has(j, "\"sub\":"));
		KT_ASSERT(has(j, fs));			/* the script it shows */
		KT_ASSERT(has(j, ws));			/* and the window it is stuck on */
		ob_cls_obj(k);
	}
	KT_ASSERT(said_since(pos, "st win 0", 200));
	KT_ASSERT(said_since(pos, "st find 0", 100));
	KT_ASSERT(said_since(pos, "st get 0 0", 100));
	/* the first push: the person asked, and 〈許可〉 */
	for ( t = 0; t < 400 && dt_peek_panels() == panels; t++ ) tk_dly_tsk(50);
	KT_ASSERT_EQ(dt_peek_panels(), panels + 1);
	for ( t = 0; t < 40 && ( front = front_panel() ) <= 0; t++ ) tk_dly_tsk(50);
	KT_ASSERT(front > 0);
	tk_dly_tsk(300);
	click_part(front, DT_PN_CANCEL);		/* 〈許可〉, where 取消 stands on other panels */
	KT_ASSERT(said_since(pos, "st push 0", 200));
	KT_ASSERT(said_since(pos, "st got 1", 100));
	/* the program told as of the person's press, with who did it (OB_BY_OPE) */
	KT_ASSERT(said_since(pos, "ktstick: how 2", 100));
	/* changed by the person after it was read: the next push refused */
	KT_ASSERT(said_since(pos, "st ready", 100));
	pos = log_now();
	press_turn(wid);
	KT_ASSERT(said_since(pos, "ktstick: how 0", 100));
	KT_ASSERT(said_since(pos, "st stale 3", 100));
	KT_ASSERT(said_since(pos, "st text 0", 100));
	/* it waits for the person's press */
	tk_dly_tsk(500);
	press_turn(wid);
	KT_ASSERT(said_since(pos, "st wait 0 1", 100));

	/* the 付箋's window closed: taken off, the script ends, the program stays */
	KT_ASSERT_ER(ob_del_obj(&fw), E_OK);
	KT_ASSERT_EQ(end_of(mpid, 20000), 0);
	KT_ASSERT_EQ(showing(&fig), 0);
	KT_ASSERT(alive(apid));

	/* stuck again as 〈実行〉's 付箋として貼る does, it goes with the window it is on */
	KT_ASSERT_ER(dt_stick_on(&v, wid), E_OK);
	for ( t = 0; t < 300 && ( fwid = showing(&fig) ) <= 0; t++ ) tk_dly_tsk(100);
	KT_ASSERT(fwid > 0);
	mpid = ( fwid > 0 ) ? wm_obj_maker(fwid) : 0;
	/* stuck once: a second time it is not */
	KT_ASSERT(dt_stick_on(&v, wid) < E_OK);
	{
		TS_UUID	wu;

		KT_ASSERT_ER(wm_obj_uuid(wid, &wu), E_OK);
		KT_ASSERT_ER(ob_del_obj(&wu), E_OK);	/* the program asked to close its window */
	}
	KT_ASSERT_EQ(end_of(apid, 20000), 0);
	if ( mpid > 0 ) KT_ASSERT_EQ(end_of(mpid, 20000), 0);
	apid = 0;
done:
	if ( apid > 0 && alive(apid) ) (void)end_of(apid, 1);
	tad_vobj_clear(&v);
	(void)ob_del_obj(&fig);
	(void)ob_del_obj(&scr);
	(void)ob_del_obj(&app);
}

LOCAL CONST char vo_script[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\"><document>"
	"<p>VERSION 3</p>"
	"<p>PROLOGUE</p>"
	"<p>  LOCAL W</p>"
	"<p>  VOPEN ktstickメモ : 1</p>"
	"<p>  LOG \"st vopen %d\", $ERR</p>"
	"<p>  SLEEP 1500</p>"
	"<p>  WFIND W, ktstickメモ</p>"
	"<p>  LOG \"st found %d\", $ERR</p>"
	"<p>  SLEEP 3000</p>"
	"<p>  VCLOSE ktstickメモ</p>"
	"<p>  LOG \"st vclose %d\", $ERR</p>"
	"<p>  VWAIT ktstickメモ : 30</p>"
	"<p>  LOG \"st vwait %d\", $ERR</p>"
	"<p>  FINISH</p>"
	"<p>END</p>"
	"</document></tad>";

LOCAL void test_vopen( void )
{
	TS_UUID	ms, fig, scr, memo, pu;
	T_OBREF	r;
	T_OBCRE	c;
	T_WMWIN	w;
	ID	pid;
	INT	t, mw = 0;
	UD	pos;

	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_MICROSCRIPT, &ms), E_OK);
	if ( ob_ref_obj(&ms, &r) < E_OK ) KT_SKIP("no microscript program");
	KT_ASSERT_ER(answer_set(&ms, "1"), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktstickメモ\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>memo</p></document></tad>", &memo), E_OK);
	KT_ASSERT_ER(make_script("ktstick隠す", vo_script, &memo, &fig, &scr), E_OK);
	pos = log_now();
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = ms;
	c.arg = &fig;
	c.argsz = sizeof(fig);
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
	pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) goto done;
	KT_ASSERT(said_since(pos, "st vopen 0", 300));
	/* its window made, hidden, without the keys, whatever its program does to show it */
	for ( t = 0; t < 300 && ( mw = showing(&memo) ) <= 0; t++ ) tk_dly_tsk(100);
	KT_ASSERT(mw > 0);
	KT_ASSERT(said_since(pos, "st found 0", 100));
	if ( mw > 0 ) {
		KT_ASSERT_ER(wm_ref(mw, &w), E_OK);
		KT_ASSERT_EQ((INT)w.visible, 0);
		KT_ASSERT(wm_focused() != mw);
		KT_ASSERT_EQ(wm_obj_showing(&memo), 0);	/* not among the windows on the screen */
	}
	/* shown before it is asked to close, and closed */
	KT_ASSERT(said_since(pos, "st vclose 0", 200));
	KT_ASSERT(said_since(pos, "st vwait 0", 400));
	KT_ASSERT_EQ(showing(&memo), 0);
	KT_ASSERT_EQ(end_of(pid, 30000), 0);
done:
	(void)ob_del_obj(&fig);
	(void)ob_del_obj(&scr);
	(void)ob_del_obj(&memo);
}

LOCAL void test_end( void )
{
	if ( st_desk ) {
		dt_quit();
		st_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_stick( void )
{
	KT_RUN(test_serial);
	KT_RUN(test_unseen);
	KT_RUN(test_stick);
	KT_RUN(test_vopen);
	KT_RUN(test_end);
}
