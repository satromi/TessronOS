/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_tacl.c
 *	lib/libtacl (include/ts/tacl.h, docs/design/11-desktop.md
 *	11.35.1): its functions called as they are, on the window of another
 *	process ("ktstick", tests/uprog/svcprog.c SP_STICK: a switch "turn"
 *	and a box "memo" on a panel).
 *
 *	- find: the window by its title, none of another title, neither
 *	  named E_PAR; its parts by their names and by their numbers in the
 *	  panel, none of another name.
 *	- read: the box's letters and the switch's number, each with its
 *	  serial.
 *	- ope: a push with the serial read done and told to the program as
 *	  a program's operation; refused with E_CTX once the part changed
 *	  since it was read, done with no serial named; the box's letters
 *	  set; a choice of no value E_PAR.
 *	- watch: a part watched is told by tl_notice with its tag, with who
 *	  did it once tl_who asks it; another's notice is not TACL's; let go,
 *	  not watched twice.
 *	- func: an item of 〈機能〉 put, the same name the same item; its call
 *	  told by tl_notice with the item's tag, taken, ended, and none left
 *	  to take; taken off.
 *	- open: an object opened through the desktop (TL_O_UNSEEN; asked by
 *	  a task, not a process, it is not kept off the screen, which the
 *	  stick group's vopen tries with マイクロスクリプト), its window found
 *	  by what it shows and closed on the person's path. The leave asked:
 *	  a task of the system has it.
 *
 *	The group taclid (ktest_taclid, at the end): panels, parts and menu
 *	items found by the definitions they come from (10-display.md
 *	10.11.5), the same however the window is scaled, placed, coloured,
 *	titled or which sheet it shows.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/uuid.h>
#include <ts/dtreq.h>
#include <ts/tacl.h>
#include <ts/json.h>
#include <ts/disp.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../application/desktop/desktop.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_STICK	71		/* as tests/uprog/svcprog.c */

#ifdef _X64_
#define TT_ARCH		"x86_64"
#else
#define TT_ARCH		"aarch64"
#endif

LOCAL BOOL	tt_desk = FALSE;	/* the desktop was started here: ended at the end */
LOCAL BOOL	tt_up = FALSE;
LOCAL TL	*tt;
LOCAL TS_UUID	tt_prog, tt_ch, tt_win, tt_turn, tt_memo;
LOCAL ID	tt_port, tt_pid;
LOCAL INT	tt_wid;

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

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( ts_uuid_cmp(a, b) == 0 );
}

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
	tt_desk = TRUE;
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
	CONST char	*meta = "{\"name\":\"kttacl\",\"refCount\":0,"
				"\"tessronos\":{\"exec\":{\"record\":0,\"arch\":\"" TT_ARCH "\"}}}";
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

/* What waits at the port read and thrown away */
LOCAL void drain( void )
{
	T_OBNTMW	m;
	SZ		asz = 0;

	while ( ob_rea_tmo(tt_port, 0, 0, &m, sizeof(m), &asz, TMO_POL) >= E_OK ) ;
}

/* The next notice at the port that tl_notice says is TACL's and of type type: TRUE and e */
LOCAL BOOL told( INT type, TMO tmo, TL_EVT *e, SZ *p_len )
{
	T_OBNTMW	m;
	SZ		asz = 0;
	UD		until = tl_now_ms() + (UD)tmo, now;

	while ( ( now = tl_now_ms() ) < until ) {
		if ( ob_rea_tmo(tt_port, 0, 0, &m, sizeof(m), &asz, (TMO)( until - now )) < E_OK ) continue;
		if ( tl_notice(tt, &m, asz, e) && e->type == type ) {
			if ( p_len != NULL ) *p_len = asz;
			return TRUE;
		}
	}
	return FALSE;
}

/* The number in its panel that the part's metadata says ("part" of tessronos.window), -1 none */
LOCAL INT part_num( CONST TS_UUID *u )
{
	static UB	j[8192];
	SZ		asz = 0;
	ID		k = ob_opn_obj(u, OB_OP_ATRRD);
	INT		n = -1;
	T_JSON		root, tf, w;

	if ( k <= 0 ) return -1;
	if ( ob_get_atr(k, j, sizeof(j) - 1, &asz) >= E_OK && asz < (SZ)sizeof(j)
	  && js_parse(j, (INT)asz, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "window", &w) >= E_OK ) {
		n = (INT)js_get_num(&w, "part", -1);
	}
	ob_cls_obj(k);
	return n;
}

/* ---------------------------------------------------------------- setup */

LOCAL void test_setup( void )
{
	T_OBCRE	c;
	TS_UUID	pu;
	UW	arg[8];
	UD	pos;

	tt_up = FALSE;
	if ( !desk_up() ) KT_SKIP("no desktop");
	if ( make_prog(&tt_prog) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &tt_ch), E_OK);
	tt_port = ob_opn_obj(&tt_ch, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(tt_port > 0);
	KT_ASSERT_ER(tl_open(&tt, tt_port), E_OK);
	KT_ASSERT(tt != NULL);
	pos = log_now();
	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_STICK;
	arg[1] = 300;			/* s it waits to be closed */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = tt_prog;
	c.arg = arg;
	c.argsz = sizeof(arg);
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
	tt_pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(tt_pid > 0);
	KT_ASSERT(said_since(pos, "ktstick: up", 200));
	tt_wid = win_of(tt_pid, "ktstick", 50);
	KT_ASSERT(tt_wid > 0);
	KT_ASSERT_ER(wm_obj_uuid(tt_wid, &tt_win), E_OK);
	tt_up = TRUE;
}

/* ---------------------------------------------------------------- find */

LOCAL void test_find( void )
{
	TS_UUID	w, p;
	INT	n;

	if ( !tt_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(tl_win_find(tt, NULL, NULL, &w), E_PAR);
	KT_ASSERT_ER(tl_win_find(tt, NULL, (CONST UB *)"ktstick", &w), E_OK);
	KT_ASSERT(same(&w, &tt_win));
	KT_ASSERT_ER(tl_win_find(tt, NULL, (CONST UB *)"ktstick-none", &w), E_NOEXS);
	KT_ASSERT_ER(tl_part_find(tt, &tt_win, (CONST UB *)"turn", -1, &tt_turn), E_OK);
	KT_ASSERT_ER(tl_part_find(tt, &tt_win, (CONST UB *)"memo", -1, &tt_memo), E_OK);
	KT_ASSERT(!same(&tt_turn, &tt_memo));
	KT_ASSERT_ER(tl_part_find(tt, &tt_win, (CONST UB *)"none", -1, &p), E_NOEXS);
	KT_ASSERT_ER(tl_part_find(tt, &tt_win, NULL, -1, &p), E_PAR);
	/*
	 * By its number in the panel, which a part of the panel's own says
	 * (tessronos.window.part); one a process made and placed there does
	 * not, and is found by its name alone
	 */
	n = part_num(&tt_memo);
	if ( n < 0 ) {
		KT_ASSERT_ER(tl_part_find(tt, &tt_win, NULL, 9999, &p), E_NOEXS);
	} else {
		KT_ASSERT_ER(tl_part_find(tt, &tt_win, NULL, n, &p), E_OK);
		KT_ASSERT(same(&p, &tt_memo));
	}
}

/* ---------------------------------------------------------------- read */

LOCAL void test_read( void )
{
	TL_VAL	v;
	UINT	ser = 0;

	if ( !tt_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(tl_part_get(tt, &tt_memo, &v, &ser), E_OK);
	KT_ASSERT_EQ(v.kind, TL_V_STR);
	KT_ASSERT(v.str != NULL);
	KT_ASSERT_EQ((INT)v.len, 0);
	KT_ASSERT(ser != 0);
	tl_val_free(&v);
	KT_ASSERT(v.str == NULL);
	ser = 0;
	KT_ASSERT_ER(tl_part_get(tt, &tt_turn, &v, &ser), E_OK);
	KT_ASSERT_EQ(v.kind, TL_V_NUM);
	KT_ASSERT_EQ(v.num, 0);
	KT_ASSERT(ser != 0);
	tl_val_free(&v);
}

/* ---------------------------------------------------------------- ope */

LOCAL void test_ope( void )
{
	TL_VAL	v;
	UINT	ser = 0;
	INT	x = 0;
	SZ	asz = 0;
	ID	k;
	UD	pos;

	if ( !tt_up ) KT_SKIP("not set up");
	/* pushed with the serial read: done, and told to the program as a program's operation */
	pos = log_now();
	KT_ASSERT_ER(tl_part_get(tt, &tt_turn, &v, &ser), E_OK);
	KT_ASSERT_ER(tl_part_push(tt, &tt_turn, ser), E_OK);
	KT_ASSERT(said_since(pos, "ktstick: how 2", 100));
	KT_ASSERT_ER(tl_part_get(tt, &tt_turn, &v, NULL), E_OK);
	KT_ASSERT_EQ(v.num, 1);
	/* changed since it was read: refused, and nothing done */
	KT_ASSERT_ER(tl_part_get(tt, &tt_turn, &v, &ser), E_OK);
	k = ob_opn_obj(&tt_turn, OB_OP_R | OB_OP_W);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_wri_rec(k, OB_WR_STATE, 0, &x, sizeof(x), &asz), E_OK);
		ob_cls_obj(k);
	}
	KT_ASSERT_ER(tl_part_push(tt, &tt_turn, ser), E_CTX);
	KT_ASSERT_ER(tl_part_get(tt, &tt_turn, &v, NULL), E_OK);
	KT_ASSERT_EQ(v.num, 0);
	/* no serial named: done whatever it is */
	KT_ASSERT_ER(tl_part_push(tt, &tt_turn, 0), E_OK);
	KT_ASSERT_ER(tl_part_get(tt, &tt_turn, &v, NULL), E_OK);
	KT_ASSERT_EQ(v.num, 1);
	/* the box's letters */
	KT_ASSERT_ER(tl_part_get(tt, &tt_memo, &v, &ser), E_OK);
	tl_val_free(&v);
	KT_ASSERT_ER(tl_part_text(tt, &tt_memo, (CONST UB *)"abc", 3, ser), E_OK);
	KT_ASSERT_ER(tl_part_get(tt, &tt_memo, &v, NULL), E_OK);
	KT_ASSERT_EQ(v.kind, TL_V_STR);
	KT_ASSERT_EQ((INT)v.len, 3);
	KT_ASSERT(v.str != NULL && v.str[0] == 'a' && v.str[2] == 'c');
	tl_val_free(&v);
	/* a choice of no value, and of a name the part does not have */
	knl_memset(&v, 0, sizeof(v));
	v.kind = TL_V_NUM;
	KT_ASSERT_ER(tl_part_choose(tt, &tt_turn, &v, 0), E_PAR);
	v.kind = TL_V_STR;
	v.str = (UB *)"none";
	v.len = 4;
	KT_ASSERT_ER(tl_part_choose(tt, &tt_turn, &v, 0), E_PAR);
}

/* ---------------------------------------------------------------- watch */

LOCAL void test_watch( void )
{
	T_OBNTM	m;
	TL_EVT	e;
	SZ	len = 0;

	if ( !tt_up ) KT_SKIP("not set up");
	drain();
	tl_who(tt, TRUE);
	KT_ASSERT_ER(tl_part_watch(tt, &tt_turn, 7), E_OK);
	KT_ASSERT_ER(tl_part_watch(tt, &tt_turn, 8), E_OK);	/* watched once, the tag the last one */
	tl_who(tt, FALSE);
	KT_ASSERT_ER(tl_part_push(tt, &tt_turn, 0), E_OK);
	KT_ASSERT(told(TL_E_CHANGE, 3000, &e, &len));
	KT_ASSERT_EQ((INT)e.tag, 8);
	KT_ASSERT(same(&e.obj, &tt_turn));
	KT_ASSERT(e.serial != 0);
	KT_ASSERT_EQ((INT)len, (INT)sizeof(T_OBNTMW));
	KT_ASSERT_EQ(e.how, OB_BY_OPE);
	/* another's notice is not TACL's */
	knl_memset(&m, 0, sizeof(m));
	m.id = 1;
	m.event = OB_E_CHANGE;
	KT_ASSERT(!tl_notice(tt, &m, sizeof(m), &e));
	KT_ASSERT(!tl_notice(tt, &m, 4, &e));
	/* let go: no more told */
	KT_ASSERT_ER(tl_part_unwatch(tt, &tt_turn), E_OK);
	KT_ASSERT_ER(tl_part_unwatch(tt, &tt_turn), E_NOEXS);
	drain();
	KT_ASSERT_ER(tl_part_push(tt, &tt_turn, 0), E_OK);
	KT_ASSERT(!told(TL_E_CHANGE, 500, &e, NULL));
}

/* ---------------------------------------------------------------- func */

LOCAL void test_func( void )
{
	TL_EVT	e;
	TS_UUID	w;
	INT	item = 0, again = 0, call = 0, kcall = 0, no = 0;
	ER	opened = E_OK;
	UB	*s = NULL;
	SZ	len = 0;
	CONST UB *nm;

	if ( !tt_up ) KT_SKIP("not set up");
	drain();
	KT_ASSERT_ER(tl_func_add(tt, &tt_win, (CONST UB *)"kt機能", TL_F_CHANGES, (CONST UB *)"kt.tacl", 9, &item), E_OK);
	KT_ASSERT(item > 0);
	KT_ASSERT_ER(tl_func_add(tt, &tt_win, (CONST UB *)"kt機能", 0, (CONST UB *)"kt.other", 10, &again), E_OK);
	KT_ASSERT_EQ(again, item);			/* the same name on the same window: the item put */
	KT_ASSERT_EQ(tl_func_find(tt, &tt_win, (CONST UB *)"kt機能"), item);
	KT_ASSERT_EQ(tl_func_find(tt, &tt_win, (CONST UB *)"kt-none"), 0);
	nm = tl_func_name(tt, item, &w);
	KT_ASSERT(nm != NULL && has(nm, "kt機能"));
	KT_ASSERT(same(&w, &tt_win));
	KT_ASSERT_ER(tl_func_add(tt, &tt_win, (CONST UB *)"", 0, NULL, 0, &again), E_PAR);
	KT_ASSERT_ER(tl_func_take(tt, item, &call), E_NOEXS);	/* nothing chosen yet */
	/* chosen as the person chooses it: told, taken, ended */
	KT_ASSERT_ER(knl_wmfunc_call(tt_wid, (CONST UB *)"kt.tacl", NULL, 0, OB_BY_PERSON, &kcall), E_OK);
	KT_ASSERT(told(TL_E_FUNC, 3000, &e, NULL));
	KT_ASSERT_EQ((INT)e.tag, 9);
	KT_ASSERT_EQ(e.item, item);
	KT_ASSERT_EQ(e.call, kcall);
	KT_ASSERT(same(&e.obj, &tt_win));
	/*
	 * Only the process that put the item takes its call (OB_FN_TAKE): a
	 * task of the system is refused, and the call told is let go, so
	 * there is nothing left to take, read or end. A process takes it in
	 * tools/tests/ui_stick_func.steps (マイクロスクリプトの FUNCWAIT).
	 */
	KT_ASSERT_ER(tl_func_take(tt, item, &call), E_NOEXS);
	KT_ASSERT_EQ(call, 0);
	KT_ASSERT_ER(tl_func_take(tt, item, &call), E_NOEXS);
	KT_ASSERT_ER(tl_func_info(tt, 1, &no, &opened), E_NOEXS);
	KT_ASSERT_ER(tl_func_text(tt, 1, &s, &len), E_NOEXS);
	KT_ASSERT(s == NULL);
	KT_ASSERT_ER(tl_func_end(tt, 1, E_OK), E_NOEXS);
	knl_wmfunc_drop(tt_wid, kcall, E_ABORT);
	/* taken off */
	KT_ASSERT_ER(tl_func_del(tt, item), E_OK);
	KT_ASSERT(tl_func_name(tt, item, NULL) == NULL);
	KT_ASSERT_ER(tl_func_del(tt, item), E_NOEXS);
	KT_ASSERT_ER(knl_wmfunc_call(tt_wid, (CONST UB *)"kt.tacl", NULL, 0, OB_BY_PERSON, NULL), E_NOEXS);
}

/* ---------------------------------------------------------------- open */

LOCAL void test_open( void )
{
	TS_UUID	doc, w;
	INT	t;
	ER	er = E_NOEXS;

	if ( !tt_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(tl_peek_ask(tt), E_OK);		/* a task of the system has the leave */
	KT_ASSERT_ER(make_object("{\"name\":\"kttacl文書\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>tacl</p></document></tad>", &doc), E_OK);
	KT_ASSERT_ER(tl_win_find(tt, &doc, NULL, &w), E_NOEXS);
	KT_ASSERT_EQ(tl_win_showing(&doc, NULL), 0);
	KT_ASSERT_ER(tl_obj_open(tt, NULL, 0), E_PAR);
	KT_ASSERT_ER(tl_obj_open(tt, &doc, TL_O_UNSEEN), E_OK);
	for ( t = 0; t < 300 && ( er = tl_win_find(tt, &doc, NULL, &w) ) < E_OK; t++ ) tk_dly_tsk(100);
	KT_ASSERT_ER(er, E_OK);
	if ( er >= E_OK ) {
		KT_ASSERT_EQ(tl_win_showing(&doc, NULL), 1);
		/* closed as its close box closes it: its program closes it */
		KT_ASSERT_ER(tl_win_close(tt, &w), E_OK);
		for ( t = 0; t < 300 && tl_win_showing(&doc, NULL) > 0; t++ ) tk_dly_tsk(100);
		KT_ASSERT_EQ(tl_win_showing(&doc, NULL), 0);
		KT_ASSERT(!tl_alive(&w));
	}
	tk_dly_tsk(500);
	(void)ob_del_obj(&doc);
}

/* ---------------------------------------------------------------- menu */

LOCAL INT menus_now( void )
{
	TS_UUID	*l = NULL;
	INT	n = tl_objs_all(OB_T_WINDOW, OB_S_MENU, &l);

	if ( l != NULL ) Kfree(l);
	return n;
}

LOCAL void test_menu( void )
{
	static CONST UB	*none[] = { (CONST UB *)"kt-none" };
	static CONST UB	*shut[] = { (CONST UB *)"閉じる" };
	TS_UUID	doc, w;
	INT	t, before;
	ER	er = E_NOEXS;

	if ( !tt_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(make_object("{\"name\":\"kttaclメニュー\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>menu</p></document></tad>", &doc), E_OK);
	KT_ASSERT_ER(tl_obj_open(tt, &doc, 0), E_OK);
	for ( t = 0; t < 300 && ( er = tl_win_find(tt, &doc, NULL, &w) ) < E_OK; t++ ) tk_dly_tsk(100);
	KT_ASSERT_ER(er, E_OK);
	if ( er >= E_OK ) {
		tk_dly_tsk(1500);			/* its program ready for the press */
		before = menus_now();
		KT_ASSERT_ER(tl_menu_choose(tt, &w, NULL, 1), E_PAR);
		/* no such item: the menu opened, put away again, the window as it was */
		KT_ASSERT_ER(tl_menu_choose(tt, &w, none, 1), E_NOEXS);
		for ( t = 0; t < 30 && menus_now() > before; t++ ) tk_dly_tsk(100);
		KT_ASSERT_EQ(menus_now(), before);
		KT_ASSERT(tl_alive(&w));
		/* 〈閉じる〉 chosen in its menu: its program closes it as for the person's choice */
		KT_ASSERT_ER(tl_menu_choose(tt, &w, shut, 1), E_OK);
		for ( t = 0; t < 300 && tl_win_showing(&doc, NULL) > 0; t++ ) tk_dly_tsk(100);
		KT_ASSERT_EQ(tl_win_showing(&doc, NULL), 0);
		KT_ASSERT_EQ(menus_now(), before);
		if ( tl_alive(&w) ) (void)tl_win_close(tt, &w);
	}
	tk_dly_tsk(500);
	(void)ob_del_obj(&doc);
}

LOCAL void test_end( void )
{
	if ( tt != NULL ) tl_close(tt);
	tt = NULL;
	if ( tt_up ) {
		KT_ASSERT_ER(ob_del_obj(&tt_win), E_OK);	/* the program asked to close its window */
		KT_ASSERT_EQ(end_of(tt_pid, 20000), 0);
	} else if ( tt_pid > 0 ) {
		(void)end_of(tt_pid, 1);
	}
	tt_pid = 0;
	tt_up = FALSE;
	if ( tt_port > 0 ) (void)ob_cls_obj(tt_port);
	tt_port = 0;
	if ( !knl_ob_uuid_zero(&tt_ch) ) (void)ob_del_obj(&tt_ch);
	if ( !knl_ob_uuid_zero(&tt_prog) ) (void)ob_del_obj(&tt_prog);
	knl_memset(&tt_ch, 0, sizeof(tt_ch));
	knl_memset(&tt_prog, 0, sizeof(tt_prog));
	if ( tt_desk ) {
		dt_quit();
		tt_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_tacl( void )
{
	KT_RUN(test_setup);
	KT_RUN(test_find);
	KT_RUN(test_read);
	KT_RUN(test_ope);
	KT_RUN(test_watch);
	KT_RUN(test_func);
	KT_RUN(test_open);
	KT_RUN(test_menu);
	KT_RUN(test_end);
}

/* ================================================================ taclid */

/*
 * The group taclid: the program's windows worked by what lib/libtacl
 * names their panels, parts and menu items by -- the definitions they
 * come from (docs/design/10-display.md 10.11.5) -- on "ktids"
 * (tests/uprog/svcprog.c SP_IDS). One round of the same operations is
 * done and what came of it written down; the scale (100, 150, 200 %),
 * the window's place and size, the colour scheme, its title (the name
 * of the object it shows) and the sheet its panel of tags shows are then
 * changed one at a time, the round done again, and what came of it is to
 * be the same. The title found by its words is no longer found once it
 * changed: the round does not rest on it.
 */

#define SP_IDS		73		/* as tests/uprog/svcprog.c */
#define TI_TAGS		100		/* the panel of tags of panel 1 */

LOCAL CONST char ti_box_xml[] =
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

LOCAL BOOL	ti_up = FALSE;
LOCAL TL	*ti;
LOCAL TS_UUID	ti_prog, ti_ch, ti_box, ti_menu, ti_sub, ti_doc, ti_win, ti_dlg;
LOCAL ID	ti_port, ti_pid;
LOCAL UB	ti_was[512];		/* what the first round came to */

/* s put after what out holds (room bytes in all) */
LOCAL void ti_cat( UB *out, INT room, CONST char *s )
{
	INT	n = s_len((CONST char *)out);

	while ( *s != '\0' && n + 1 < room ) out[n++] = (UB)*s++;
	out[n] = 0;
}

LOCAL void ti_cat_num( UB *out, INT room, INT v )
{
	char	b[16];

	tm_sprintf((UB *)b, (UB *)"%d", v);
	ti_cat(out, room, b);
}

/* A part's value as letters: what a box holds, or the number */
LOCAL void ti_cat_val( UB *out, INT room, CONST TS_UUID *part )
{
	TL_VAL	v;

	if ( tl_part_get(ti, part, &v, NULL) < E_OK ) {
		ti_cat(out, room, "?");
		return;
	}
	if ( v.kind == TL_V_STR ) ti_cat(out, room, (CONST char *)v.str);
	else ti_cat_num(out, room, v.num);
	tl_val_free(&v);
}

/* The number of a part's metadata named key ("sheet", "part"), -1 none */
LOCAL INT ti_meta( CONST TS_UUID *u, CONST char *key )
{
	static UB	j[8192];
	SZ		asz = 0;
	ID		k = ob_opn_obj(u, OB_OP_ATRRD);
	INT		n = -1;
	T_JSON		root, tf, w;

	if ( k <= 0 ) return -1;
	if ( ob_get_atr(k, j, sizeof(j) - 1, &asz) >= E_OK && asz < (SZ)sizeof(j)
	  && js_parse(j, (INT)asz, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "window", &w) >= E_OK ) {
		n = (INT)js_get_num(&w, key, -1);
	}
	ob_cls_obj(k);
	return n;
}

/* A menu's item chosen by its code and what the program said it chose */
LOCAL void ti_menu_round( UB *out, INT room, CONST char *code, CONST D *value, CONST UB *label, CONST char *said )
{
	UD	pos = log_now();
	ER	er = tl_menu_choose_code(ti, &ti_win, NULL, (CONST UB *)code, value, label);

	ti_cat(out, room, code);
	ti_cat(out, room, "=");
	ti_cat_num(out, room, er);
	if ( er >= E_OK ) {
		ti_cat(out, room, said_since(pos, said, 50) ? "+said" : "-said");
	}
	ti_cat(out, room, ";");
}

/*
 * One round: what each operation came to written into out. The
 * operations name the panels by their data box and number, the parts
 * by their numbers in them, the items by their codes.
 */
LOCAL void ti_round( UB *out, INT room )
{
	TS_UUID	w, p1, p3, dw, dp, b1, b3, ok, tags, bd;
	INT	shown, sheet;
	D	two = 2;
	UD	pos;
	ER	er;

	out[0] = 0;
	/* the window, by the panel it holds: not by its title */
	er = tl_win_panel(ti, &ti_box, 1, &w);
	ti_cat(out, room, ( er >= E_OK && same(&w, &ti_win) ) ? "win;" : "win?;");
	er = tl_panel_find(ti, &ti_win, &ti_box, 1, &p1);
	if ( er >= E_OK ) er = tl_panel_find(ti, &ti_win, &ti_box, 3, &p3);
	ti_cat(out, room, ( er >= E_OK && !same(&p1, &p3) ) ? "panels;" : "panels?;");
	if ( er < E_OK ) return;
	/* box 3 of each panel: two parts of the same number, told apart by their panels */
	er = tl_part_lookup(ti, &p1, NULL, 3, NULL, &b1);
	if ( er >= E_OK ) er = tl_part_lookup(ti, &p3, NULL, 3, NULL, &b3);
	ti_cat(out, room, ( er >= E_OK && !same(&b1, &b3) ) ? "box3;" : "box3?;");
	if ( er >= E_OK ) {
		(void)tl_part_text(ti, &b1, (CONST UB *)"kt-one", 6, 0);
		(void)tl_part_text(ti, &b3, (CONST UB *)"kt-side", 7, 0);
		ti_cat(out, room, "b1=");
		ti_cat_val(out, room, &b1);
		ti_cat(out, room, ",b3=");
		ti_cat_val(out, room, &b3);
		ti_cat(out, room, ";");
	}
	/* 〈確認〉 22 is on each sheet: the one on the sheet shown is the one found, and it is pushed */
	shown = -1;
	if ( tl_part_lookup(ti, &p1, NULL, TI_TAGS, NULL, &tags) >= E_OK ) {
		TL_VAL	v;

		if ( tl_part_get(ti, &tags, &v, NULL) >= E_OK ) {
			shown = v.num;
			tl_val_free(&v);
		}
	}
	er = tl_part_lookup(ti, &p1, NULL, 22, NULL, &ok);
	sheet = ( er >= E_OK ) ? ti_meta(&ok, "sheet") : -1;
	ti_cat(out, room, ( er >= E_OK && sheet == shown && shown > 0 ) ? "ok22:shown;" : "ok22?;");
	if ( er >= E_OK ) {
		pos = log_now();
		er = tl_part_push(ti, &ok, 0);
		ti_cat(out, room, ( er >= E_OK && said_since(pos, "ktids: pushed 22", 50) ) ? "push22;" : "push22?;");
	}
	/* the menu's items by their codes: one of two of the same code by its value, one in a list under a row, one of the program's list by its words */
	ti_menu_round(out, room, "kt.say", &two, NULL, "ktids: chose kt.say 2");
	ti_menu_round(out, room, "kt.say", NULL, NULL, "-");
	ti_menu_round(out, room, "kt.deep", NULL, NULL, "ktids: chose kt.deep 5");
	ti_menu_round(out, room, "kt.list", NULL, (CONST UB *)"beta", "ktids: chose kt.list 0 1");
	ti_menu_round(out, room, "kt.none", NULL, NULL, "-");
	/* the dialog, by the panel it holds, and its 〈了解〉 */
	er = tl_win_panel(ti, &ti_box, 2, &dw);
	ti_cat(out, room, ( er >= E_OK && same(&dw, &ti_dlg) ) ? "dlg;" : "dlg?;");
	if ( er >= E_OK && tl_panel_find(ti, &dw, &ti_box, 2, &dp) >= E_OK
	  && tl_part_lookup(ti, &dp, NULL, 1, NULL, &bd) >= E_OK ) {
		pos = log_now();
		er = tl_part_push(ti, &bd, 0);
		ti_cat(out, room, ( er >= E_OK && said_since(pos, "ktids: dlg pushed 1", 50) ) ? "dlgok;" : "dlgok?;");
	}
}

/* A round now, against the first: TRUE when they are the same */
LOCAL BOOL ti_same( CONST char *what )
{
	static UB	now[512];

	ti_round(now, sizeof(now));
	if ( knl_strcmp((CONST char *)now, (CONST char *)ti_was) != 0 ) {
		tm_printf((UB *)"taclid: %s: %s\n  was %s\n", what, now, ti_was);
		return FALSE;
	}
	tm_printf((UB *)"taclid: %s: the same\n", what);
	return TRUE;
}

LOCAL void ti_setup( void )
{
	T_OBCRE	c;
	TS_UUID	pu;
	UW	arg[16];
	char	sub[40], xml[1024];
	UD	pos;
	INT	wid, did;

	ti_up = FALSE;
	if ( !desk_up() ) KT_SKIP("no desktop");
	if ( make_prog(&ti_prog) == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(make_object("{\"name\":\"ktidsのデータボックス\"}", ti_box_xml, &ti_box), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktidsの下のメニュー\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><menu><item code=\"kt.deep\" value=\"5\">深い</item></menu></tad>",
		&ti_sub), E_OK);
	ts_uuid_to_str(&ti_sub, sub, sizeof(sub));
	tm_sprintf((UB *)xml, (UB *)
		"<tad version=\"1.0\" encoding=\"UTF-8\"><menu>"
		"<item code=\"kt.say\" value=\"1\">言う一</item>"
		"<item code=\"kt.say\" value=\"2\">言う二</item>"
		"<line/>"
		"<item>下へ<link id=\"%s_0.xtad\"/></item>"
		"<line/>"
		"<list code=\"kt.list\"/>"
		"</menu></tad>", sub);
	KT_ASSERT_ER(make_object("{\"name\":\"ktidsのメニュー\"}", xml, &ti_menu), E_OK);
	KT_ASSERT_ER(make_object("{\"name\":\"ktids\"}",
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ids</p></document></tad>", &ti_doc), E_OK);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &ti_ch), E_OK);
	ti_port = ob_opn_obj(&ti_ch, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(ti_port > 0);
	KT_ASSERT_ER(tl_open(&ti, ti_port), E_OK);
	pos = log_now();
	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_IDS;
	arg[1] = 600;			/* s it waits to be closed */
	knl_memcpy(&arg[2], &ti_box, sizeof(TS_UUID));
	knl_memcpy(&arg[6], &ti_menu, sizeof(TS_UUID));
	knl_memcpy(&arg[10], &ti_doc, sizeof(TS_UUID));
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = ti_prog;
	c.arg = arg;
	c.argsz = sizeof(arg);
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
	ti_pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(ti_pid > 0);
	KT_ASSERT(said_since(pos, "ktids: up", 200));
	wid = win_of(ti_pid, "ktids", 50);
	did = win_of(ti_pid, "ktids-dlg", 50);
	KT_ASSERT(wid > 0 && did > 0);
	KT_ASSERT_ER(wm_obj_uuid(wid, &ti_win), E_OK);
	KT_ASSERT_ER(wm_obj_uuid(did, &ti_dlg), E_OK);
	tk_dly_tsk(500);
	ti_up = TRUE;
}

/* The first round: everything as it is to be */
LOCAL void ti_base( void )
{
	if ( !ti_up ) KT_SKIP("not set up");
	ti_round(ti_was, sizeof(ti_was));
	tm_printf((UB *)"taclid: first: %s\n", ti_was);
	KT_ASSERT(has(ti_was, "win;"));
	KT_ASSERT(has(ti_was, "panels;"));
	KT_ASSERT(has(ti_was, "box3;"));
	KT_ASSERT(has(ti_was, "b1=kt-one,b3=kt-side;"));
	KT_ASSERT(has(ti_was, "ok22:shown;"));
	KT_ASSERT(has(ti_was, "push22;"));
	KT_ASSERT(has(ti_was, "kt.say=0+said;"));
	KT_ASSERT(has(ti_was, "kt.deep=0+said;"));
	KT_ASSERT(has(ti_was, "kt.list=0+said;"));
	KT_ASSERT(has(ti_was, "dlg;"));
	KT_ASSERT(has(ti_was, "dlgok;"));
	{
		char	b[32];

		/* two items of the code and no value: which is not said; none of a code */
		tm_sprintf((UB *)b, (UB *)"kt.say=%d;", E_PAR);
		KT_ASSERT(has(ti_was, b));
		tm_sprintf((UB *)b, (UB *)"kt.none=%d;", E_NOEXS);
		KT_ASSERT(has(ti_was, b));
	}
}

/* The scale of the screen: 150 and 200 % (a view smaller than the least the screen takes skipped) */
LOCAL void ti_scale( void )
{
	static CONST INT	sc[] = { 150, 200 };
	T_DISPSPEC		s0;
	INT			k;
	ER			er;

	if ( !ti_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(ts_disp_ref(&s0), E_OK);
	for ( k = 0; k < (INT)( sizeof(sc) / sizeof(sc[0]) ); k++ ) {
		er = ts_disp_setscale(sc[k]);
		if ( er == E_NOSPT ) {
			tm_printf((UB *)"taclid: scale %d not on this screen\n", sc[k]);
			continue;
		}
		KT_ASSERT_ER(er, E_OK);
		tk_dly_tsk(1500);		/* the windows laid again at the scale */
		KT_ASSERT(ti_same(( sc[k] == 150 ) ? "scale 150" : "scale 200"));
	}
	KT_ASSERT_ER(ts_disp_setscale(( s0.scale > 0 ) ? (INT)s0.scale : 100), E_OK);
	tk_dly_tsk(1500);
}

/* The window's place and size: at the screen's right foot, partly off it, and smaller */
LOCAL void ti_place( void )
{
	T_OBWPOS	wp, was;
	SZ		asz = 0;
	ID		kw;

	if ( !ti_up ) KT_SKIP("not set up");
	kw = ob_opn_obj(&ti_win, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(kw > 0);
	if ( kw <= 0 ) return;
	KT_ASSERT_ER(ob_rea_rec(kw, OB_WR_PLACE, 0, &was, sizeof(was), &asz), E_OK);
	wp = was;
	wp.left = was.sw - 240;
	wp.top = was.sh - 160;
	wp.right = wp.left + 300;
	wp.bottom = wp.top + 200;
	KT_ASSERT_ER(ob_wri_rec(kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz), E_OK);
	tk_dly_tsk(800);
	KT_ASSERT(ti_same("place"));
	KT_ASSERT_ER(ob_wri_rec(kw, OB_WR_PLACE, 0, &was, sizeof(was), &asz), E_OK);
	ob_cls_obj(kw);
	tk_dly_tsk(500);
}

/* Another colour scheme */
LOCAL void ti_colour( void )
{
	UINT	was;

	if ( !ti_up ) KT_SKIP("not set up");
	was = wm_scheme();
	KT_ASSERT_ER(wm_set_scheme(( was == WM_SCHEME_DARK ) ? WM_SCHEME_LIGHT : WM_SCHEME_DARK), E_OK);
	tk_dly_tsk(800);
	KT_ASSERT(ti_same("colour"));
	KT_ASSERT_ER(wm_set_scheme(was), E_OK);
	tk_dly_tsk(500);
}

/* Another title: the object it shows named anew, and the window titled so as its program titles it */
LOCAL void ti_title( void )
{
	CONST char	*nm = "{\"name\":\"ktids-改名\"}";
	TS_UUID		w;
	ID		k;

	if ( !ti_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(tl_win_find(ti, NULL, (CONST UB *)"ktids", &w), E_OK);
	k = ob_opn_obj(&ti_doc, OB_OP_R | OB_OP_W);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_set_atr(k, (CONST UB *)nm, s_len(nm)), E_OK);
		ob_cls_obj(k);
	}
	k = ob_opn_obj(&ti_win, OB_OP_R | OB_OP_W);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_set_atr(k, (CONST UB *)nm, s_len(nm)), E_OK);
		ob_cls_obj(k);
	}
	tk_dly_tsk(300);
	/* by its words it is gone; by what it shows and by its panel it is there */
	KT_ASSERT_ER(tl_win_find(ti, NULL, (CONST UB *)"ktids", &w), E_NOEXS);
	KT_ASSERT_ER(tl_win_find(ti, &ti_doc, NULL, &w), E_OK);
	KT_ASSERT(same(&w, &ti_win));
	KT_ASSERT(ti_same("title"));
}

/* The other sheet of the panel of tags shown: its 〈確認〉 is the one found */
LOCAL void ti_sheet( void )
{
	TS_UUID	p1, tags;
	TL_VAL	v;

	if ( !ti_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(tl_panel_find(ti, &ti_win, &ti_box, 1, &p1), E_OK);
	KT_ASSERT_ER(tl_part_lookup(ti, &p1, NULL, TI_TAGS, NULL, &tags), E_OK);
	knl_memset(&v, 0, sizeof(v));
	v.kind = TL_V_NUM;
	v.num = 2;
	KT_ASSERT_ER(tl_part_choose(ti, &tags, &v, 0), E_OK);
	tk_dly_tsk(500);
	KT_ASSERT_ER(tl_part_get(ti, &tags, &v, NULL), E_OK);
	KT_ASSERT_EQ(v.num, 2);
	tl_val_free(&v);
	KT_ASSERT(ti_same("sheet 2"));
	v.kind = TL_V_NUM;
	v.num = 1;
	(void)tl_part_choose(ti, &tags, &v, 0);
}

LOCAL void ti_end( void )
{
	if ( ti != NULL ) tl_close(ti);
	ti = NULL;
	if ( ti_up ) {
		KT_ASSERT_ER(ob_del_obj(&ti_win), E_OK);	/* the program asked to close its window */
		KT_ASSERT_EQ(end_of(ti_pid, 20000), 0);
	} else if ( ti_pid > 0 ) {
		(void)end_of(ti_pid, 1);
	}
	ti_pid = 0;
	ti_up = FALSE;
	if ( ti_port > 0 ) (void)ob_cls_obj(ti_port);
	ti_port = 0;
	if ( !knl_ob_uuid_zero(&ti_ch) ) (void)ob_del_obj(&ti_ch);
	if ( !knl_ob_uuid_zero(&ti_prog) ) (void)ob_del_obj(&ti_prog);
	if ( !knl_ob_uuid_zero(&ti_box) ) (void)ob_del_obj(&ti_box);
	if ( !knl_ob_uuid_zero(&ti_menu) ) (void)ob_del_obj(&ti_menu);
	if ( !knl_ob_uuid_zero(&ti_sub) ) (void)ob_del_obj(&ti_sub);
	if ( !knl_ob_uuid_zero(&ti_doc) ) (void)ob_del_obj(&ti_doc);
	knl_memset(&ti_ch, 0, sizeof(ti_ch));
	knl_memset(&ti_prog, 0, sizeof(ti_prog));
	knl_memset(&ti_box, 0, sizeof(ti_box));
	knl_memset(&ti_menu, 0, sizeof(ti_menu));
	knl_memset(&ti_sub, 0, sizeof(ti_sub));
	knl_memset(&ti_doc, 0, sizeof(ti_doc));
	if ( tt_desk ) {
		dt_quit();
		tt_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_taclid( void )
{
	KT_RUN(ti_setup);
	KT_RUN(ti_base);
	KT_RUN(ti_scale);
	KT_RUN(ti_place);
	KT_RUN(ti_colour);
	KT_RUN(ti_title);
	KT_RUN(ti_sheet);
	KT_RUN(ti_end);
}
