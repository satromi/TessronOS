/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_srdr.c
 *	画面読み上げ (application/scrreader, docs/design/11-desktop.md
 *	11.34.2).
 *
 *	- words: what is said of windows and of parts (sr_say.c, linked
 *	  here): words, kind and value, a selector's name, a secret box's
 *	  letters never said.
 *	- focus: the screen tells where the keys go (OB_E_FOCUS) only to a
 *	  program allowed to watch other programs' windows: a request of the
 *	  system's task is told a window given the keys and a box given them.
 *	- follow: the program started from its program object, allowed by an
 *	  answer kept there. A window the test makes, showing an object, is
 *	  given the keys: the object's name is said. A switch on its panel
 *	  turned and a button pushed through OB_WR_OPE (as another program
 *	  works them): their words and values are said. The words are read
 *	  from the console ("screenreader: say ..."); while it speaks, what the
 *	  mixer gives the hardware is far from silence (as ktest_tts hears it).
 *	- revoke: the answer taken back (dt_peek_revoke, DT_RQ_PEEK_OFF): the
 *	  program object keeps none, the requests the running process made
 *	  of the screen and of the test's panel are taken off, and nothing it
 *	  was told of before -- the keys moved, a switch turned -- is said.
 *	Without the program built with TTS=1 (the stub stands in its record)
 *	follow and revoke are skipped.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/snd.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/scrreader/sr_say.h"

#define SR_TMO		600000		/* ms: the dictionary inflated under TCG */

IMPORT INT knl_snd_tap( H *dst, INT frames );

LOCAL TS_UUID	sr_prog, sr_win, sr_win2, sr_pnl, sr_def, sr_sw, sr_btn, sr_memo;
LOCAL ID	sr_kw, sr_kw2, sr_kp, sr_ksw, sr_kbtn, sr_pid;
LOCAL INT	sr_wid, sr_wid2;
LOCAL BOOL	sr_up = FALSE, sr_run = FALSE;
LOCAL UD	sr_pos;			/* where the console was read to */

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL s_eq( CONST char *a, CONST char *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && a[i] == b[i]; i++ ) ;
	return a[i] == b[i];
}

/* The console from sr_pos on, searched for w for up to ms, read on past it */
LOCAL BOOL said( CONST char *w, INT ms )
{
	static UB	buf[8192];
	INT		n = 0, k, wl = s_len(w), t, i, j;

	for ( t = 0; t <= ms; t += 100 ) {
		while ( ( k = tm_log_read(&sr_pos, buf + n, (INT)sizeof(buf) - 1 - n) ) > 0 ) {
			n += k;
			for ( i = 0; i + wl <= n; i++ ) {
				for ( j = 0; j < wl && buf[i + j] == (UB)w[j]; j++ ) ;
				if ( j == wl ) return TRUE;
			}
			if ( n > wl ) {
				knl_memcpy(buf, buf + n - wl, wl);
				n = wl;
			}
		}
		tk_dly_tsk(100);
	}
	return FALSE;
}

LOCAL void console_now( void )
{
	UB	tmp[256];

	while ( tm_log_read(&sr_pos, tmp, (INT)sizeof(tmp)) > 0 ) ;
}

/* ---------------------------------------------------------------- words */

LOCAL void test_words( void )
{
	SR_PART	p;
	char	out[256];

	knl_memset(&p, 0, sizeof(p));
	knl_strcpy(p.label, "太字");
	p.kind = AS_PARTS;
	p.value = 1;
	KT_ASSERT(sr_say_part(&p, FALSE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "太字、オン"));
	KT_ASSERT(!sr_say_part(&p, FALSE, TRUE, out, sizeof(out)));	/* let go: its change said it */
	KT_ASSERT(sr_say_part(&p, TRUE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "太字、スイッチ、オン"));

	p.kind = MS_PARTS;
	knl_strcpy(p.label, "保存");
	KT_ASSERT(sr_say_part(&p, FALSE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "保存、ボタン"));

	p.kind = WS_PARTS;
	p.label[0] = 0;
	knl_memcpy(p.names, "遅く\0標準\0速く\0", 22);
	p.nnames = 22;
	p.value = 2;
	KT_ASSERT(sr_say_part(&p, FALSE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "標準"));
	p.value = 9;
	KT_ASSERT(sr_say_part(&p, FALSE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "選択なし"));

	p.kind = TB_PARTS;
	knl_strcpy(p.label, "名前");
	knl_strcpy(p.text, "山田");
	KT_ASSERT(sr_say_part(&p, TRUE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "名前、テキストボックス、山田"));

	p.kind = XB_PARTS;
	knl_strcpy(p.label, "パスワード");
	knl_strcpy(p.text, "secret");
	KT_ASSERT(sr_say_part(&p, TRUE, FALSE, out, sizeof(out)));
	KT_ASSERT(s_eq(out, "パスワード、パスワード"));

	p.kind = WM_PT_LABEL;
	KT_ASSERT(!sr_say_part(&p, TRUE, FALSE, out, sizeof(out)));

	sr_say_window("メモ - 基本文章編集", "メモ", out, sizeof(out));
	KT_ASSERT(s_eq(out, "メモ"));
	sr_say_window("基本文章編集", "メモ", out, sizeof(out));
	KT_ASSERT(s_eq(out, "メモ、基本文章編集"));
	sr_say_window("", "", out, sizeof(out));
	KT_ASSERT(s_eq(out, "ウインドウ"));
	/* cut at a character's start to fit */
	sr_say_window("", "あいうえお", out, 8);
	KT_ASSERT(s_eq(out, "あい"));
}

/* ---------------------------------------------------------------- the objects */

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

/* A part copied from a definition named name (its label) and placed on the panel at (x, y) */
LOCAL ER part_put( CONST char *name, CONST char *json, T_OBPRT *prt, INT x, INT y, TS_UUID *u, ID *p_key )
{
	T_OBCRE	cc;
	T_OBMAP	m;
	ER	er;

	knl_memset(&cc, 0, sizeof(cc));
	cc.type = OB_T_STORAGE;
	cc.sub = OB_S_MEMORY;
	cc.name = (CONST UB *)name;
	cc.json = (CONST UB *)json;
	cc.jsonsz = s_len(json);
	er = ob_cre_obj(&cc, &sr_def);
	if ( er < E_OK ) return er;
	knl_memset(&cc, 0, sizeof(cc));
	cc.type = OB_T_WINDOW;
	cc.sub = OB_S_PART;
	cc.prt = prt;
	er = ob_cpy_obj(&sr_def, &cc, u);
	(void)ob_del_obj(&sr_def);
	if ( er < E_OK ) return er;
	*p_key = ob_opn_obj(u, OB_OP_ALL);
	if ( *p_key <= 0 ) return (ER)*p_key;
	knl_memset(&m, 0, sizeof(m));
	m.x = x;
	m.y = y;
	return ob_map_rec(*p_key, 0, sr_kp, &m);
}

/* The answer kept in the program object: "1", "0" or "-1" (none) */
LOCAL ER answer_put( CONST TS_UUID *prog, CONST char *v )
{
	UB	*j = NULL;
	INT	len, cap = 0, at, n;
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD | OB_OP_ATRWR);
	ER	er;

	if ( key <= 0 ) return (ER)key;
	len = knl_ob_atr_all(key, 64, &j, &cap);
	er = ( len < 0 ) ? (ER)len : E_OK;
	if ( er >= E_OK ) {
		at = knl_oj_path(j, len, "tessronos", "program");
		n = ( at >= 0 ) ? knl_oj_set(j, len, cap, at, "peekAnswer", (CONST UB *)v, s_len(v)) : -1;
		er = ( n > 0 ) ? ob_set_atr(key, j, n) : E_OBJ;
	}
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	return er;
}

/* What the program object keeps: the first letter of the answer, 0 none */
LOCAL UB answer_of( CONST TS_UUID *prog )
{
	UB	b[8];
	SZ	asz = 0;
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD);
	UB	c = 0;

	if ( key <= 0 ) return 0;
	if ( ob_get_atv(key, (CONST UB *)"tessronos.program.peekAnswer", b, sizeof(b), &asz) >= E_OK && asz >= 1 ) {
		c = ( asz == 1 ) ? b[0] : '-';
	}
	ob_cls_obj(key);
	return c;
}

LOCAL void test_setup( void )
{
	T_OBCRE	cc;
	T_OBMAP	m;
	T_OBPRT	*prt;
	ER	er;

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_SCRREADER, &sr_prog), E_OK);
	prt = open_prt(0666);
	KT_ASSERT(prt != NULL);
	if ( prt == NULL ) return;
	/* the object the window shows */
	knl_memset(&cc, 0, sizeof(cc));
	cc.type = OB_T_STORAGE;
	cc.sub = OB_S_MEMORY;
	cc.name = (CONST UB *)"ktsrdrメモ";
	cc.prt = prt;
	KT_ASSERT_ER(ob_cre_obj(&cc, &sr_memo), E_OK);
	er = win_make(OB_S_WINDOW, "ktsrdr", "{\"rect\":[60,60,460,300],\"attr\":3}", prt, &sr_win);
	if ( er == E_NOSPT || er == E_NOEXS ) {
		Kfree(prt);
		KT_SKIP("no window manager");
	}
	KT_ASSERT_ER(er, E_OK);
	sr_kw = ob_opn_obj(&sr_win, OB_OP_ALL);
	KT_ASSERT_ER(win_make(OB_S_WINDOW, "ktsrdr2", "{\"rect\":[480,60,700,200],\"attr\":3}", prt, &sr_win2), E_OK);
	sr_kw2 = ob_opn_obj(&sr_win2, OB_OP_ALL);
	KT_ASSERT_ER(win_make(OB_S_PANEL, "ktsrdr-pnl", "{\"rect\":[0,0,300,200]}", prt, &sr_pnl), E_OK);
	sr_kp = ob_opn_obj(&sr_pnl, OB_OP_ALL);
	knl_memset(&m, 0, sizeof(m));
	m.x = 10;
	m.y = 10;
	KT_ASSERT_ER(ob_map_rec(sr_kp, 0, sr_kw, &m), E_OK);
	KT_ASSERT_ER(part_put("太字", "{\"name\":\"太字\",\"tessronos\":{\"part\":{\"kind\":5,\"rect\":[0,0,80,24]}}}",
			      prt, 20, 20, &sr_sw, &sr_ksw), E_OK);
	KT_ASSERT_ER(part_put("保存", "{\"name\":\"保存\",\"tessronos\":{\"part\":{\"kind\":6,\"rect\":[0,0,80,24]}}}",
			      prt, 20, 60, &sr_btn, &sr_kbtn), E_OK);
	Kfree(prt);
	sr_wid = wm_obj_wid(&sr_win);
	sr_wid2 = wm_obj_wid(&sr_win2);
	KT_ASSERT(sr_wid > 0 && sr_wid2 > 0);
	if ( sr_wid > 0 ) KT_ASSERT_ER(wm_obj_shows(sr_wid, &sr_memo), E_OK);
	sr_up = (BOOL)( sr_wid > 0 && sr_wid2 > 0 && sr_ksw > 0 && sr_kbtn > 0 );
}

/* The screen tells a request of the system's own task where the keys go */
LOCAL void test_focus( void )
{
	static CONST TS_UUID	screen = OB_UUID_DISPLAY_INIT;
	T_OBNTF			req;
	T_OBNTM			m;
	T_OBCRE			c;
	TS_UUID			ch;
	SZ			asz = 0;
	ID			port, dk;
	BOOL			win = FALSE;

	if ( !sr_up ) KT_SKIP("not set up");
	dk = ob_opn_obj(&screen, OB_OP_ATRRD);
	if ( dk <= 0 ) KT_SKIP("no screen object");
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &ch), E_OK);
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_FOCUS;
	req.id = 77;
	KT_ASSERT(ob_ntf_evt(dk, OB_REC_ANY, &req, port) > 0);
	(void)wm_focus(sr_wid2);
	(void)wm_focus(sr_wid);
	while ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, 500) >= E_OK ) {
		if ( m.id == 77 && m.event == OB_E_FOCUS && m.code == OB_FC_WINDOW
		  && ts_uuid_cmp(&m.uuid, &sr_win) == 0 ) {
			win = TRUE;
			break;
		}
	}
	KT_ASSERT(win);
	/* given the keys again while it has them: not told again */
	(void)wm_focus(sr_wid);
	KT_ASSERT(ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, 300) < E_OK);
	ob_cls_obj(port);
	ob_cls_obj(dk);
	(void)ob_del_obj(&ch);
}

/* ---------------------------------------------------------------- the program */

LOCAL void push( ID key )
{
	T_OBWOPE	op;
	SZ		asz = 0;

	knl_memset(&op, 0, sizeof(op));
	op.op = OB_OPE_PUSH;
	KT_ASSERT_ER(ob_wri_rec(key, OB_WR_OPE, 0, &op, sizeof(op), &asz), E_OK);
}

/* The loudest sample the mixer gave in ms */
LOCAL INT heard( INT ms )
{
	static H	t[1024 * 2];
	INT		i, n, t0, peak = 0;

	for ( t0 = 0; t0 < ms && peak <= 1000; t0 += 20 ) {
		n = knl_snd_tap(t, 960);
		for ( i = 0; i < n * 2; i++ ) {
			INT	v = ( t[i] < 0 ) ? -t[i] : t[i];

			if ( v > peak ) peak = v;
		}
		tk_dly_tsk(20);
	}
	return peak;
}

LOCAL void test_follow( void )
{
	T_OBCRE	c;
	TS_UUID	pu;
	INT	peak, v = 0;
	SZ	asz = 0;
	BOOL	sound = FALSE;

	if ( !sr_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(answer_put(&sr_prog, "1"), E_OK);
	console_now();
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = sr_prog;
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
	sr_pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(sr_pid > 0);
	if ( sr_pid <= 0 ) return;
	sr_run = TRUE;
	if ( !said("screenreader: ready", 60000) ) {
		KT_SKIP("the program was not built with TTS=1");
	}
	{
		ID	dd = tk_opn_dev((UB *)SND_DEVNM, TD_UPDATE);

		sound = ( dd > 0 );
		if ( dd > 0 ) tk_cls_dev(dd, 0);
	}
	(void)ob_wri_rec(sr_ksw, OB_WR_STATE, 0, &v, sizeof(v), &asz);
	(void)wm_focus(sr_wid2);
	(void)wm_focus(sr_wid);
	KT_ASSERT(said("screenreader: say ktsrdrメモ", 30000));
	if ( sound ) {
		/* the first Japanese inflates the dictionary: it is heard once that is done */
		peak = heard(SR_TMO);
		tm_printf((UB *)"  the loudest sample %d\n", peak);
		KT_ASSERT(peak > 1000);
	}
	console_now();
	push(sr_ksw);
	KT_ASSERT(said("screenreader: say 太字、オン", 30000));
	console_now();
	push(sr_kbtn);
	KT_ASSERT(said("screenreader: say 保存、ボタン", 30000));
}

LOCAL void test_revoke( void )
{
	if ( !sr_up || !sr_run ) KT_SKIP("not following");
	KT_ASSERT_EQ(answer_of(&sr_prog), '1');
	KT_ASSERT_ER(dt_peek_revoke(&sr_prog, 0), E_OK);
	KT_ASSERT(answer_of(&sr_prog) != '1' && answer_of(&sr_prog) != '0');
	KT_ASSERT_ER(dt_peek_revoke(&sr_prog, 0), E_NOEXS);	/* nothing kept to take back */
	/* the requests it made with the leave are gone: where the keys go, and the panel */
	{
		ID	nid[16];
		TS_UUID	u[16];
		UINT	ev[16];
		INT	at = 0, n, i, others = 0;

		while ( ( n = knl_ob_ntf_list(sr_pid, &at, nid, u, ev, 16) ) > 0 ) {
			for ( i = 0; i < n; i++ ) {
				if ( ( ev[i] & OB_E_FOCUS ) != 0 || ts_uuid_cmp(&u[i], &sr_pnl) == 0 ) others++;
			}
		}
		KT_ASSERT_EQ(others, 0);
	}
	/* nothing is told to it now: the keys moved and the switch turned are not said */
	console_now();
	(void)wm_focus(sr_wid2);
	(void)wm_focus(sr_wid);
	push(sr_ksw);
	KT_ASSERT(!said("screenreader: say", 5000));
}

LOCAL void test_teardown( void )
{
	T_PSTS	psts;

	if ( sr_pid > 0 ) {
		(void)ts_ter_prc(sr_pid, TS_ABORT_TERM);
		(void)ts_wai_prc(sr_pid, &psts, 10000);
		sr_pid = 0;
	}
	(void)answer_put(&sr_prog, "-1");
	if ( sr_ksw > 0 ) ob_cls_obj(sr_ksw);
	if ( sr_kbtn > 0 ) ob_cls_obj(sr_kbtn);
	if ( sr_kp > 0 ) ob_cls_obj(sr_kp);
	if ( sr_kw > 0 ) ob_cls_obj(sr_kw);
	if ( sr_kw2 > 0 ) ob_cls_obj(sr_kw2);
	(void)ob_del_obj(&sr_sw);
	(void)ob_del_obj(&sr_btn);
	(void)ob_del_obj(&sr_pnl);
	(void)ob_del_obj(&sr_win);
	(void)ob_del_obj(&sr_win2);
	(void)ob_del_obj(&sr_memo);
	sr_ksw = sr_kbtn = sr_kp = sr_kw = sr_kw2 = 0;
	sr_up = sr_run = FALSE;
	wm_update();
}

EXPORT void ktest_srdr( void )
{
	KT_RUN(test_words);
	KT_RUN(test_setup);
	KT_RUN(test_focus);
	KT_RUN(test_follow);
	KT_RUN(test_revoke);
	KT_RUN(test_teardown);
}
