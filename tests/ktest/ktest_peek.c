/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_peek.c
 *	Watching and working the parts of another program's windows
 *	(docs/design/10-display.md 10.11.1). The test is the program the
 *	window, the panel and the part are of; the other program is
 *	tests/uprog/svcprog.c (/boot/SVCPROG.ELF, SP_PEEK), started from a
 *	program object made here, whose metadata says whether it would watch
 *	(tessronos.program.peek) and what the person answered.
 *
 *	- ope: an operation written by the other program is told to the part
 *	  as the person's press is (OB_E_PRESS, OB_E_RELEASE, OB_E_CHANGE),
 *	  and the part is turned; the other program's write of the value is
 *	  told to the test and not back to the writer; the test's writes are
 *	  told to the other program with who wrote them and serials that move
 *	  on; the metadata says the serial now.
 *	- person: the same operation made here as the press over the part's
 *	  middle tells the same notices.
 *	- refused: a program that does not say it would is refused the
 *	  operation, the notices and the value.
 *	- busy: a part the person holds down is not worked (E_BUSY).
 *	- asked: with the desktop running, a program that says it would and
 *	  has no answer kept is asked about once in a panel of the desktop's;
 *	  〈許可〉 lets it work the part and is kept in its program object, and
 *	  a second process of the program is not asked again.
 *	- vclose: マイクロスクリプトの VCLOSE asks the window of the text it
 *	  opened (another program's) to close as its close box asks it: the
 *	  person is asked the first time, and with 〈許可〉 the window goes.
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
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_PEEK		70		/* as tests/uprog/svcprog.c */

#ifdef _X64_
#define PK_ARCH		"x86_64"
#else
#define PK_ARCH		"aarch64"
#endif

LOCAL TS_UUID	pk_win, pk_pnl, pk_part, pk_def, pk_ch;
LOCAL ID	pk_kw = 0, pk_kp = 0, pk_kpart = 0, pk_port = 0;
LOCAL INT	pk_wid = 0;
LOCAL BOOL	pk_up = FALSE;
LOCAL BOOL	pk_desk = FALSE;	/* the desktop was started here: ended at the teardown */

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

/* The panel whose window is in front of the others' (wm_panel_front): 0 none */
LOCAL INT front_panel( void )
{
	INT	wid = wm_panel_front(), pid, last = wm_panel_last();

	for ( pid = 1; wid > 0 && pid <= last; pid++ ) {
		if ( wm_panel_wid(pid) == wid ) return pid;
	}
	return 0;
}

/* Everyone may open what the test makes, as the other program must */
LOCAL T_OBPRT *open_prt( UINT mode )
{
	T_OBPRT	*prt = knl_ob_prt_new(0, 0);

	if ( prt != NULL ) {
		prt->owner = ob_user_system;
		prt->group = ob_group_admin;
		prt->mode = mode;
	}
	return prt;
}

LOCAL ER win_make( UINT sub, CONST char *name, CONST char *json, T_OBPRT *prt, TS_UUID *u )
{
	T_OBCRE	c;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = sub;
	c.name = (CONST UB *)name;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	c.prt = prt;
	return ob_cre_obj(&c, u);
}

/* A program object of SVCPROG with this much said of it in tessronos.program */
LOCAL ER make_prog( CONST char *said, TS_UUID *prog )
{
	UB		meta[400];
	T_OBCRE		c;
	T_OBPRT		*prt;
	UB		*buf;
	SZ		asz;
	INT		fd, n, total = 0, recno, m = 0;
	ID		key;
	ER		er = E_OK;
	CONST char	*parts[] = { "{\"name\":\"ktpeek\",\"refCount\":0,\"tessronos\":{\"program\":{", said,
				     "},\"exec\":{\"record\":0,\"arch\":\"", PK_ARCH, "\"}}}", NULL };

	for ( n = 0; parts[n] != NULL; n++ ) {
		INT	l = s_len(parts[n]);

		if ( m + l >= (INT)sizeof(meta) ) return E_LIMIT;
		knl_memcpy(meta + m, parts[n], l);
		m += l;
	}
	fd = fs_open(SVCPROG, O_RDONLY);
	if ( fd < 0 ) return E_NOEXS;
	prt = open_prt(0755);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = meta;
	c.jsonsz = m;
	c.prt = prt;
	er = ob_cre_obj(&c, prog);
	if ( prt != NULL ) Kfree(prt);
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

/* The process of SP_PEEK, how arg[5] says, started from the program object */
LOCAL ID start_peek( CONST TS_UUID *prog, UW how )
{
	T_OBCRE	c;
	TS_UUID	pu;
	UW	arg[8];
	ER	er;

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_PEEK;
	knl_memcpy(&arg[1], &pk_part, sizeof(pk_part));
	arg[5] = how;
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
	if ( psts.exitcd != 0 ) {
		tm_printf((UB *)"  the program stopped at step %d\n", psts.exitcd);
	}
	return psts.exitcd;
}

/* The next notice of event on the part, other notices passed over: FALSE none in tmo */
LOCAL BOOL take( UINT event, TMO tmo, T_OBNTM *out )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( ob_rea_tmo(pk_port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK ) {
		if ( m.event == event && ts_uuid_cmp(&m.uuid, &pk_part) == 0 ) {
			if ( out != NULL ) *out = m;
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL void drain( void )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( ob_rea_tmo(pk_port, 0, 0, &m, sizeof(m), &asz, 50) >= E_OK ) ;
}

LOCAL INT value( void )
{
	INT	v = -1;
	SZ	asz = 0;

	(void)ob_rea_rec(pk_kpart, OB_WR_STATE, 0, &v, sizeof(v), &asz);
	return v;
}

LOCAL CONST char pk_def_json[] =
	"{\"name\":\"turn\",\"tessronos\":{\"part\":{\"kind\":5,\"rect\":[0,0,80,24]}}}";

/* ---------------------------------------------------------------- the tests */

LOCAL void test_setup( void )
{
	T_OBCRE	cc;
	T_OBMAP	m;
	T_OBNTF	req;
	T_OBPRT	*prt;
	T_FSTAT	st;
	ER	er;

	if ( fs_stat(SVCPROG, &st) < EX_OK ) KT_SKIP("no " SVCPROG);
	prt = open_prt(0666);
	KT_ASSERT(prt != NULL);
	if ( prt == NULL ) return;
	er = win_make(OB_S_WINDOW, "ktpeek", "{\"rect\":[60,60,460,300],\"attr\":3}", prt, &pk_win);
	if ( er == E_NOSPT || er == E_NOEXS ) {
		Kfree(prt);
		KT_SKIP("no window manager");
	}
	KT_ASSERT_ER(er, E_OK);
	pk_kw = ob_opn_obj(&pk_win, OB_OP_ALL);
	KT_ASSERT_ER(win_make(OB_S_PANEL, "ktpeek-pnl", "{\"rect\":[0,0,300,200]}", prt, &pk_pnl), E_OK);
	pk_kp = ob_opn_obj(&pk_pnl, OB_OP_ALL);
	knl_memset(&m, 0, sizeof(m));
	m.x = 10;
	m.y = 10;
	KT_ASSERT_ER(ob_map_rec(pk_kp, 0, pk_kw, &m), E_OK);

	/* a switch, from its definition */
	knl_memset(&cc, 0, sizeof(cc));
	cc.type = OB_T_STORAGE;
	cc.sub = OB_S_MEMORY;
	cc.name = (CONST UB *)"turn";
	cc.json = (CONST UB *)pk_def_json;
	cc.jsonsz = sizeof(pk_def_json) - 1;
	KT_ASSERT_ER(ob_cre_obj(&cc, &pk_def), E_OK);
	knl_memset(&cc, 0, sizeof(cc));
	cc.type = OB_T_WINDOW;
	cc.sub = OB_S_PART;
	cc.prt = prt;
	KT_ASSERT_ER(ob_cpy_obj(&pk_def, &cc, &pk_part), E_OK);
	pk_kpart = ob_opn_obj(&pk_part, OB_OP_ALL);
	m.x = 20;
	m.y = 20;
	KT_ASSERT_ER(ob_map_rec(pk_kpart, 0, pk_kp, &m), E_OK);
	Kfree(prt);

	/* the program the part is of hears what happens to it */
	knl_memset(&cc, 0, sizeof(cc));
	cc.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&cc, &pk_ch), E_OK);
	pk_port = ob_opn_obj(&pk_ch, OB_OP_READ | OB_OP_WRITE);
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_PRESS | OB_E_RELEASE | OB_E_CHANGE;
	KT_ASSERT(ob_ntf_evt(pk_kpart, OB_REC_ANY, &req, pk_port) > 0);
	pk_wid = wm_obj_wid(&pk_win);
	KT_ASSERT(pk_wid > 0 && pk_kw > 0 && pk_kp > 0 && pk_kpart > 0 && pk_port > 0);
	pk_up = (BOOL)( pk_wid > 0 && pk_kpart > 0 && pk_port > 0 );
}

LOCAL void test_ope( void )
{
	TS_UUID	prog;
	T_OBNTM	n;
	T_TSMSG	msg;
	UB	j[512];
	SZ	asz = 0;
	ID	pid, taker = 0;
	INT	t, v;
	UW	before;

	if ( !pk_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(make_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	drain();
	v = 0;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_STATE, 0, &v, sizeof(v), &asz), E_OK);
	drain();
	pid = start_peek(&prog, 0);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) goto done;

	/* pushed through OB_WR_OPE: told as the person's press, and turned */
	KT_ASSERT(take(OB_E_PRESS, 5000, NULL));
	KT_ASSERT(take(OB_E_RELEASE, 2000, NULL));
	KT_ASSERT(take(OB_E_CHANGE, 2000, &n));
	KT_ASSERT(n.serial != 0);
	/* its own write of the value: told to the test, the one it is not of */
	KT_ASSERT(take(OB_E_CHANGE, 5000, NULL));
	KT_ASSERT_EQ(value(), 0);

	/* it watches the panel: the test's writes told to it */
	for ( t = 0; t < 100 && !knl_ob_taker(&pk_pnl, OB_E_CHANGE, &taker); t++ ) tk_dly_tsk(50);
	KT_ASSERT_EQ(taker, pid);
	tk_dly_tsk(600);			/* past its look that its own write was not told back */
	before = knl_ob_chg_serial(&pk_part);
	knl_memset(&msg, 0, sizeof(msg));
	msg.type = 1;
	KT_ASSERT_ER(ts_snd_msg(pid, &msg, 1000), E_OK);
	tk_dly_tsk(100);
	v = 1;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_STATE, 0, &v, sizeof(v), &asz), E_OK);
	v = 0;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_STATE, 0, &v, sizeof(v), &asz), E_OK);
	KT_ASSERT_EQ(end_of(pid, 20000), 0);
	KT_ASSERT(knl_ob_chg_serial(&pk_part) != before);
	/* the metadata says the serial now */
	KT_ASSERT_ER(ob_get_atr(pk_kpart, j, sizeof(j) - 1, &asz), E_OK);
	j[( asz < (SZ)sizeof(j) ) ? asz : (SZ)sizeof(j) - 1] = 0;
	KT_ASSERT(has(j, "\"serial\":"));
done:
	drain();
	(void)ob_del_obj(&prog);
}

LOCAL void test_person( void )
{
	T_WMWIN	w;
	T_WMEV	ev;
	T_OBNTM	n;
	INT	was;

	if ( !pk_up ) KT_SKIP("not set up");
	drain();
	was = value();
	KT_ASSERT_ER(wm_ref(pk_wid, &w), E_OK);
	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_BTN_DOWN;
	ev.wid = pk_wid;
	ev.x = 10 + 20 + 40;
	ev.y = 10 + 20 + 12;
	knl_wmobj_event(&ev);
	ev.type = HID_EV_BTN_UP;
	knl_wmobj_event(&ev);
	KT_ASSERT(take(OB_E_PRESS, 2000, NULL));
	KT_ASSERT(take(OB_E_RELEASE, 2000, NULL));
	KT_ASSERT(take(OB_E_CHANGE, 2000, &n));
	KT_ASSERT_EQ(value(), ( was != 0 ) ? 0 : 1);
}

LOCAL void test_refused( void )
{
	TS_UUID	prog;
	T_OBNTM	n;
	SZ	asz = 0;
	ID	pid;

	if ( !pk_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(make_prog("\"kind\":\"app\"", &prog), E_OK);
	drain();
	pid = start_peek(&prog, 1);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT_EQ(end_of(pid, 20000), 0);
	}
	KT_ASSERT(ob_rea_tmo(pk_port, 0, 0, &n, sizeof(n), &asz, 100) == E_TMOUT);	/* nothing was done */
	(void)ob_del_obj(&prog);
}

LOCAL void test_busy( void )
{
	T_WMEV		ev;
	T_OBWOPE	op;
	SZ		asz = 0;

	if ( !pk_up ) KT_SKIP("not set up");
	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_BTN_DOWN;
	ev.wid = pk_wid;
	ev.x = 10 + 20 + 40;
	ev.y = 10 + 20 + 12;
	knl_wmobj_event(&ev);
	knl_memset(&op, 0, sizeof(op));
	op.op = OB_OPE_PUSH;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_OPE, 0, &op, sizeof(op), &asz), E_BUSY);
	ev.type = HID_EV_BTN_UP;
	knl_wmobj_event(&ev);
	op.op = OB_OPE_CHOOSE;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_OPE, 0, &op, sizeof(op), &asz), E_NOSPT);
	op.op = OB_OPE_PUSH;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_OPE, 0, &op, sizeof(op), &asz), E_OK);
	op.op = OB_OPE_CLOSE;
	KT_ASSERT_ER(ob_wri_rec(pk_kpart, OB_WR_OPE, 0, &op, sizeof(op), &asz), E_NOSPT);
	drain();
}

/* The button of the desktop's panel numbered num pressed as the person presses it */
LOCAL void click_part( INT pid, INT num )
{
	T_DPRECT	r;
	T_HIDEV		e;
	INT		x, y, k;

	if ( wm_panel_part_screen(pid, num, &r) < E_OK ) {
		return;
	}
	x = ( r.left + r.right ) / 2;
	y = ( r.top + r.bottom ) / 2;
	for ( k = 0; k < 3; k++ ) {
		knl_memset(&e, 0, sizeof(e));
		e.type = ( k == 0 ) ? HID_EV_MOVE : ( k == 1 ) ? HID_EV_BTN_DOWN : HID_EV_BTN_UP;
		e.x = x;
		e.y = y;
		(void)knl_hid_inject(0, &e);
		tk_dly_tsk(50);
	}
}

/*
 * The desktop running, started here when it is not: what it takes
 * requests at (DT_REQ_NAME) is there only while it runs. A suite before
 * may have ended it and left its first window's number behind, so the
 * first window alone does not say it runs.
 */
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
	pk_desk = TRUE;
	for ( t = 0; t < 600 && ( dt_first_win() == NULL || ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ); t++ ) {
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	if ( !kt_desk_settled() ) return FALSE;
	return (BOOL)( dt_first_win() != NULL && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK );
}

/* The person's own answer for program prog, kept in their own object (tessronos.peek and its UUID): '1', '0', 0 none */
LOCAL UB person_answer( CONST TS_UUID *prog )
{
	TS_UUID	own;
	char	path[16 + TS_UUID_STRLEN + 1];
	UB	b[8], a = 0;
	SZ	asz = 0;
	ID	key;

	knl_strcpy(path, "tessronos.peek.");
	if ( ts_uuid_to_str(prog, path + 15, sizeof(path) - 15) < E_OK
	  || knl_usres_find(kt_person(), NULL, OB_USR_FIND, &own) < E_OK
	  || ( key = ob_opn_obj(&own, OB_OP_ATRRD) ) <= 0 ) {
		return 0;
	}
	if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b), &asz) >= E_OK && asz == 1 ) {
		a = b[0];
	}
	ob_cls_obj(key);
	return a;
}

LOCAL void test_asked( void )
{
	TS_UUID	prog;
	UB	b[8];
	SZ	asz = 0;
	ID	pid, key;
	INT	t, panels, front = 0;

	if ( !pk_up ) KT_SKIP("not set up");
	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make_prog("\"peek\":true", &prog), E_OK);
	panels = dt_peek_panels();
	pid = start_peek(&prog, 2);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) goto done;
	for ( t = 0; t < 200 && dt_peek_panels() == panels; t++ ) tk_dly_tsk(50);
	KT_ASSERT_EQ(dt_peek_panels(), panels + 1);
	for ( t = 0; t < 40 && ( front = front_panel() ) <= 0; t++ ) tk_dly_tsk(50);
	KT_ASSERT(front > 0);
	tk_dly_tsk(300);
	click_part(front, DT_PN_CANCEL);	/* 〈許可〉, where 取消 stands on other panels */
	KT_ASSERT_EQ(end_of(pid, 20000), 0);
	/* kept as the person's own answer, in their own object; the program object is left as it was */
	KT_ASSERT_EQ(person_answer(&prog), '1');
	key = ob_opn_obj(&prog, OB_OP_ATRRD);
	KT_ASSERT(key > 0);
	if ( key > 0 ) {
		KT_ASSERT(ob_get_atv(key, (CONST UB *)"tessronos.program.peekAnswer", b, sizeof(b), &asz) < E_OK);
		ob_cls_obj(key);
	}
	/* another process of the program: not asked again */
	pid = start_peek(&prog, 2);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT_EQ(end_of(pid, 20000), 0);
	}
	KT_ASSERT_EQ(dt_peek_panels(), panels + 1);
done:
	drain();
	(void)ob_del_obj(&prog);
}

/* An object of the store with a name and one xmlTAD record */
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

/* Whether the console said w after pos, looked at for up to tries tenths of a second */
LOCAL UB	said_buf[16 * 1024];

LOCAL BOOL said_since( UD pos, CONST char *w, INT tries )
{
	UB		*buf = said_buf;
	INT		t, n = 0, k;

	for ( t = 0; t < tries; t++ ) {
		while ( n < (INT)sizeof(said_buf) - 1 && ( k = tm_log_read(&pos, buf + n, (INT)sizeof(said_buf) - 1 - n) ) > 0 ) n += k;
		buf[n] = 0;
		if ( has(buf, w) ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

/*
 * The answers for a program put back to "not asked": the one the
 * program object carries for everyone and the person's own, which a run
 * before on the same disk kept, and the question is what is tested. A
 * value other than 0 and 1 is not taken as an answer.
 */
LOCAL ER answer_forget( CONST TS_UUID *prog )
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
		n = ( at >= 0 ) ? knl_oj_set(j, len, cap, at, "peekAnswer", (CONST UB *)"-1", 2) : -1;
		er = ( n > 0 ) ? ob_set_atr(key, j, n) : E_OBJ;
	}
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	if ( er < E_OK || ts_uuid_to_str(prog, id, sizeof(id)) < E_OK
	  || knl_usres_find(kt_person(), NULL, OB_USR_FIND, &own) < E_OK
	  || ( key = ob_opn_obj(&own, OB_OP_ATRRD | OB_OP_ATRWR) ) <= 0 ) {
		return er;			/* no own object: no answer of the person's */
	}
	j = NULL;
	cap = 0;
	len = knl_ob_atr_all(key, 64, &j, &cap);
	if ( len > 0 && ( at = knl_oj_path(j, len, "tessronos", "peek") ) >= 0
	  && ( n = knl_oj_drop(j, len, at, id) ) > 0 ) {
		er = ob_set_atr(key, j, n);
	}
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	return er;
}

LOCAL CONST char vc_script[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\"><document>"
	"<p>VERSION 3</p>"
	"<p>PROLOGUE</p>"
	"<p>  VOPEN ktpeekメモ</p>"
	"<p>  LOG \"pk vopen %d\", $ERR</p>"
	"<p>  LOG \"pk pid %d;\", ktpeekメモ.PID</p>"
	"<p>  VWAIT ktpeekメモ : 10</p>"
	"<p>  VCLOSE ktpeekメモ</p>"
	"<p>  LOG \"pk vclose %d\", $ERR</p>"
	"<p>  VWAIT ktpeekメモ : 30</p>"
	"<p>  LOG \"pk vwait %d\", $ERR</p>"
	"<p>  FINISH</p>"
	"<p>END</p>"
	"</document></tad>";

/*
 * マイクロスクリプトの VCLOSE: the window of the text the script opened
 * (基本文章編集, another program) asked to close on the person's path,
 * the person asked the first time, and the window gone once 〈許可〉 is
 * pressed: the program was told OB_E_CLOSE, as its close box tells it
 */
LOCAL void test_vclose( void )
{
	TS_UUID	prog, scr, memo, fig, vs, vm, pu;
	T_OBCRE	c;
	T_OBREF	r;
	static UB figxml[1200];
	char	us[40], vss[40], um[40], vmm[40];
	UD	pos = 0;
	INT	n = 0, i, t, panels, front = 0;

	ID	pid;

	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_MICROSCRIPT, &prog), E_OK);
	if ( ob_ref_obj(&prog, &r) < E_OK ) KT_SKIP("no microscript program");
	KT_ASSERT_ER(answer_forget(&prog), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"SCRIPT:ktpeek\"}", vc_script, &scr), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktpeekメモ\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>memo</p></document></tad>", &memo), E_OK);
	(void)ts_gen_uuid(&vs);
	(void)ts_gen_uuid(&vm);
	ts_uuid_to_str(&scr, us, sizeof(us));
	ts_uuid_to_str(&vs, vss, sizeof(vss));
	ts_uuid_to_str(&memo, um, sizeof(um));
	ts_uuid_to_str(&vm, vmm, sizeof(vmm));
	{
		CONST char *parts[] = {
			"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
			"<link id=\"", us, "_0.xtad\" vobjid=\"", vss,
			"\" vobjleft=\"400\" vobjtop=\"50\" vobjright=\"600\" vobjbottom=\"81\"/>"
			"<link id=\"", um, "_0.xtad\" vobjid=\"", vmm,
			"\" vobjleft=\"400\" vobjtop=\"100\" vobjright=\"600\" vobjbottom=\"131\"/></figure></tad>",
			NULL
		};

		for ( i = 0; parts[i] != NULL; i++ ) {
			INT	k = s_len(parts[i]);

			knl_memcpy(figxml + n, parts[i], k);
			n += k;
		}
		figxml[n] = 0;
	}
	KT_ASSERT_ER(make_object("{\"name\":\"ktpeek図形\"}", (CONST char *)figxml, &fig), E_OK);
	while ( tm_log_read(&pos, figxml, (INT)sizeof(figxml)) > 0 ) ;	/* where the console is now */
	panels = dt_peek_panels();
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = &fig;
	c.argsz = sizeof(fig);
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
	pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) goto done;
	KT_ASSERT(said_since(pos, "pk vopen 0", 300));
	/* the text open in a window of its program's, and then the question */
	for ( t = 0; t < 300 && wm_obj_showing(&memo) <= 0; t++ ) tk_dly_tsk(100);
	KT_ASSERT(wm_obj_showing(&memo) > 0);
	for ( t = 0; t < 400 && dt_peek_panels() == panels; t++ ) tk_dly_tsk(50);
	KT_ASSERT_EQ(dt_peek_panels(), panels + 1);
	for ( t = 0; t < 40 && ( front = front_panel() ) <= 0; t++ ) tk_dly_tsk(50);
	KT_ASSERT(front > 0);
	tk_dly_tsk(300);
	click_part(front, DT_PN_CANCEL);	/* 〈許可〉 */
	KT_ASSERT(said_since(pos, "pk vclose 0", 200));
	if ( !said_since(pos, "pk vwait 0", 400) ) {
		/* what VWAIT still saw: the window, or the process started for the text */
		CONST UB	*q = said_buf;
		T_RPRC		rp;
		INT		dpid = 0;

		while ( *q != 0 && !( q[0] == 'p' && q[1] == 'k' && q[2] == ' ' && q[3] == 'p' && q[4] == 'i' && q[5] == 'd' ) ) q++;
		for ( q += ( *q != 0 ) ? 7 : 0; *q >= '0' && *q <= '9'; q++ ) dpid = dpid * 10 + ( *q - '0' );
		knl_memset(&rp, 0, sizeof(rp));
		tm_printf((UB *)"  VWAIT went on: window %d, process %d %s (state %d, parent %d, tasks %d)\n",
			  wm_obj_showing(&memo), dpid,
			  ( dpid > 0 && ts_ref_prc(dpid, &rp) >= E_OK ) ? "still there" : "gone",
			  (INT)rp.state, (INT)rp.ppid, rp.ntsk);
		KT_ASSERT(FALSE);
	}
	KT_ASSERT(wm_obj_showing(&memo) <= 0);
	KT_ASSERT(end_of(pid, 30000) == 0);
done:
	(void)ob_del_obj(&fig);
	(void)ob_del_obj(&scr);
	(void)ob_del_obj(&memo);
}

LOCAL void test_teardown( void )
{
	if ( pk_port > 0 ) {
		ob_cls_obj(pk_port);
		(void)ob_del_obj(&pk_ch);
	}
	if ( pk_kpart > 0 ) ob_cls_obj(pk_kpart);
	if ( pk_kp > 0 ) ob_cls_obj(pk_kp);
	if ( pk_kw > 0 ) {
		ob_cls_obj(pk_kw);
		(void)ob_del_obj(&pk_win);
	}
	(void)ob_del_obj(&pk_part);
	(void)ob_del_obj(&pk_pnl);
	(void)ob_del_obj(&pk_def);
	pk_port = pk_kpart = pk_kp = pk_kw = 0;
	pk_up = FALSE;
	if ( pk_desk ) {
		dt_quit();
		pk_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_peek( void )
{
	KT_RUN(test_setup);
	KT_RUN(test_ope);
	KT_RUN(test_person);
	KT_RUN(test_refused);
	KT_RUN(test_busy);
	KT_RUN(test_asked);
	KT_RUN(test_vclose);
	KT_RUN(test_teardown);
}
