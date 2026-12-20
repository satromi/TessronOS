/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_func.c
 *	〈機能〉 on the kernel's side (docs/design/10-display.md 10.11.4):
 *	the items a process puts on a window (OB_WR_FUNC), the calls made when
 *	one is chosen (OB_WR_FCALL, OB_E_FUNC), and what a call grants the
 *	process that took it. The window, its content object and its queue
 *	of requests are the test's (the system's); the other process is
 *	tests/uprog/svcprog.c (SP_FUNC), started from program objects made
 *	here, one that says it would watch other programs' windows and one
 *	that does not.
 *
 *	- consts: the event's bit is one of OB_E_ALL and no other event's,
 *	  and the records are none of a plain window's others.
 *	- items: items put by the system, in order, with their names; a code
 *	  of another's refused, OB_FN_ITEMS of them and no more; a call of
 *	  one told as OB_E_CHANGE on OB_WR_FCALL, then OB_E_FUNC with its
 *	  number.
 *	- item: a program that may watch others' windows puts an item; the
 *	  call made of it is told to it alone, it takes and ends it; its
 *	  items go as it ends.
 *	- take: a declared call waits in OB_WR_FCALL; another program cannot
 *	  take it; the program that declared it takes it, reads the content
 *	  and writes to the queue only while it goes on, and not the
 *	  operations, the items or another window (svcprog's steps).
 *	- limit: OB_FN_CALLS calls on a window, one more E_LIMIT, the same
 *	  function twice E_BUSY; drop takes a waiting call away.
 *	- expire: a call not taken in OB_FN_WAIT_MS is taken away by the
 *	  round of the input task, and a younger one is not.
 *	- ends: the taker that faults, and the one that ends without
 *	  OB_FN_END, leave no call behind.
 *	- winend: the window closing takes its calls away and tells the
 *	  taker OB_E_DELETE.
 *	- sbx: a taker shut out of the objects and the windows still opens
 *	  the window, its content and its queue, and makes a window under it,
 *	  and nothing else.
 *	- tfadd: tf_add of a code already put renames the one item; tf_del of
 *	  it then lets the window go, so a call on the window is no longer
 *	  told to the library.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/wm.h>
#include <ts/uuid.h>
#include <ts/shc.h>
#include <ts/tvfunc.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_FUNC		72		/* as tests/uprog/svcprog.c */
#define FN_M_ITEM	1
#define FN_M_TAKE	2
#define FN_M_STRANGER	3
#define FN_M_CRASH	4
#define FN_M_QUIT	5
#define FN_M_WINEND	6
#define FN_M_SBX	7

#ifdef _X64_
#define FN_ARCH		"x86_64"
#else
#define FN_ARCH		"aarch64"
#endif

#define FN_LIB_NTF	0x7446		/* T_OBNTM.id of the notices lib/libtv/tv_func.c asks */

IMPORT ER  knl_wmfunc_age( INT wid, INT call, UINT ms );	/* wmfunc.c, USE_KTEST */
IMPORT INT knl_wmfunc_count( INT *p_wait );

typedef struct {
	TS_UUID	win, content, reqq;
	ID	kw;
	INT	wid;
} FNTWIN;

LOCAL FNTWIN	ft_a, ft_b;
LOCAL TS_UUID	ft_ch, ft_prog_peek, ft_prog_plain, ft_prog_other;
LOCAL ID	ft_port = 0;
LOCAL BOOL	ft_up = FALSE;

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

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

/* A window of the system's that says a content object and a queue of requests, as an editor's does */
LOCAL ER win_up( FNTWIN *t, CONST char *name, INT x )
{
	T_OBCRE		c;
	T_OBPRT		*prt = open_prt(0666);
	T_OBWCONT	wc;
	T_SHCHEAD	h;
	char		js[80];
	CONST char	*p;
	INT		n = 0, rn;
	ID		k;
	ER		er;

	knl_memset(t, 0, sizeof(*t));
	for ( p = "{\"rect\":["; *p != 0; p++ ) js[n++] = *p;
	js[n++] = (char)( '0' + x / 100 );
	js[n++] = '0';
	js[n++] = '0';
	for ( p = ",60,"; *p != 0; p++ ) js[n++] = *p;
	js[n++] = (char)( '0' + x / 100 + 3 );
	js[n++] = '0';
	js[n++] = '0';
	for ( p = ",300],\"attr\":3}"; *p != 0; p++ ) js[n++] = *p;
	js[n] = 0;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)name;
	c.json = (CONST UB *)js;
	c.jsonsz = n;
	c.prt = prt;
	er = ob_cre_obj(&c, &t->win);
	if ( er >= E_OK ) {
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_STORAGE;
		c.sub = OB_S_MEMORY;
		c.prt = prt;
		er = ob_cre_obj(&c, &t->content);
	}
	if ( er >= E_OK ) {
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		c.sub = OB_S_QUEUE;
		c.prt = prt;
		er = ob_cre_obj(&c, &t->reqq);
	}
	if ( prt != NULL ) Kfree(prt);
	if ( er < E_OK ) {
		return er;
	}
	/* the header of a content: what a taker reads first */
	k = ob_opn_obj(&t->content, OB_OP_ALL);
	if ( k <= 0 ) return E_OBJ;
	knl_memset(&h, 0, sizeof(h));
	h.magic = SHC_MAGIC;
	h.version = SHC_VERSION;
	h.kind = SHC_C_DOC;
	h.serial = 7;
	h.reqq = t->reqq;
	er = ob_apd_rec(k, OB_RT_SYSDATA, 0, &rn);
	if ( er >= E_OK ) er = ob_wri_rec(k, 0, 0, &h, sizeof(h), NULL);
	(void)ob_cls_obj(k);
	if ( er < E_OK ) return er;
	t->kw = ob_opn_obj(&t->win, OB_OP_ALL);
	if ( t->kw <= 0 ) return E_OBJ;
	knl_memset(&wc, 0, sizeof(wc));
	wc.content = t->content;
	wc.reqq = t->reqq;
	er = ob_wri_rec(t->kw, OB_WR_CONTENT, 0, &wc, sizeof(wc), NULL);
	t->wid = wm_obj_wid(&t->win);
	return ( er < E_OK ) ? er : ( t->wid > 0 ) ? E_OK : E_NOEXS;
}

LOCAL void win_down( FNTWIN *t )
{
	if ( t->kw > 0 ) (void)ob_cls_obj(t->kw);
	t->kw = 0;
	if ( !knl_ob_uuid_zero(&t->win) ) (void)ob_del_obj(&t->win);
	if ( !knl_ob_uuid_zero(&t->content) ) (void)ob_del_obj(&t->content);
	if ( !knl_ob_uuid_zero(&t->reqq) ) (void)ob_del_obj(&t->reqq);
	knl_memset(t, 0, sizeof(*t));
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
	CONST char	*parts[] = { "{\"name\":\"ktfunc\",\"refCount\":0,\"tessronos\":{\"program\":{", said,
				     "},\"exec\":{\"record\":0,\"arch\":\"", FN_ARCH, "\"}}}", NULL };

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

/* SP_FUNC of the program prog on window t: mode, the call, a flag */
LOCAL ID start_fn( CONST TS_UUID *prog, CONST FNTWIN *t, UW mode, INT call, UW flag )
{
	T_OBCRE	c;
	TS_UUID	pu;
	UW	arg[12];
	ER	er;

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_FUNC;
	knl_memcpy(&arg[1], &t->win, sizeof(TS_UUID));
	arg[5] = mode;
	arg[6] = (UW)call;
	arg[7] = flag;
	knl_memcpy(&arg[8], ( t == &ft_a ) ? &ft_b.win : &ft_a.win, sizeof(TS_UUID));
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

	if ( pid <= 0 ) {
		return -3000;
	}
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

/* The calls on window t now, n of them at most into fc: how many */
LOCAL INT calls_of( CONST FNTWIN *t, T_OBWFCALL *fc, INT n )
{
	SZ	asz = 0;

	if ( ob_rea_rec(t->kw, OB_WR_FCALL, 0, fc, sizeof(T_OBWFCALL) * (SZ)n, &asz) < E_OK ) {
		return -1;
	}
	return (INT)( asz / (SZ)sizeof(T_OBWFCALL) );
}

/* An item of the system's put on or taken off window t */
LOCAL ER item_put( CONST FNTWIN *t, UINT op, CONST char *code, CONST char *name )
{
	struct { T_OBWFUNC f; UB name[OB_FN_NAME_MAX]; } it;
	INT	n = ( name != NULL ) ? s_len(name) : 0;

	knl_memset(&it, 0, sizeof(it));
	it.f.op = op;
	knl_memcpy(it.f.code, code, s_len(code));
	if ( n > 0 ) knl_memcpy(it.name, name, n);
	return ob_wri_rec(t->kw, OB_WR_FUNC, 0, &it, (SZ)sizeof(it.f) + n, NULL);
}

/* The next notice of event on the port in tmo, the others passed over */
LOCAL BOOL told( UINT event, INT recno, TMO tmo, T_OBNTM *out )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( ob_rea_tmo(ft_port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK ) {
		if ( m.event == event && ( recno == OB_REC_ANY || m.recno == recno ) ) {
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

	while ( ob_rea_tmo(ft_port, 0, 0, &m, sizeof(m), &asz, 30) >= E_OK ) ;
}

/* ---------------------------------------------------------------- the tests */

LOCAL void test_consts( void )
{
	KT_ASSERT(( OB_E_ALL & OB_E_FUNC ) == OB_E_FUNC);
	KT_ASSERT(( ( OB_E_FUNC - 1 ) & OB_E_FUNC ) == 0);
	KT_ASSERT(( OB_E_ALL & ~( OB_E_FUNC | ( OB_E_FUNC - 1 ) ) ) == 0);
	KT_ASSERT(OB_WR_FUNC != OB_WR_CONTENT && OB_WR_FCALL != OB_WR_CONTENT && OB_WR_FUNC != OB_WR_FCALL);
	KT_ASSERT(OB_WR_FUNC > OB_WR_CONTENT && OB_WR_FCALL > OB_WR_CONTENT);
}

LOCAL void test_setup( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	T_FSTAT	st;
	ER	er;

	if ( fs_stat(SVCPROG, &st) < EX_OK ) KT_SKIP("no " SVCPROG);
	er = win_up(&ft_a, "ktfunc-a", 100);
	if ( er == E_NOSPT ) KT_SKIP("no window manager");
	KT_ASSERT_ER(er, E_OK);
	KT_ASSERT_ER(win_up(&ft_b, "ktfunc-b", 400), E_OK);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &ft_ch), E_OK);
	ft_port = ob_opn_obj(&ft_ch, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(ft_port > 0);
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_FUNC | OB_E_CHANGE;
	KT_ASSERT(ob_ntf_evt(ft_a.kw, OB_REC_ANY, &req, ft_port) > 0);
	KT_ASSERT_ER(make_prog("\"id\":\"ktfunc-peek\",\"peek\":true,\"peekAnswer\":1", &ft_prog_peek), E_OK);
	KT_ASSERT_ER(make_prog("\"id\":\"ktfunc\"", &ft_prog_plain), E_OK);
	KT_ASSERT_ER(make_prog("\"id\":\"ktfunc-other\"", &ft_prog_other), E_OK);
	ft_up = (BOOL)( kt.fails == 0 && ft_a.wid > 0 && ft_b.wid > 0 && ft_port > 0 );
}

LOCAL void test_items( void )
{
	T_OBWFITEM	it[2];
	T_OBNTM		n;
	SZ		asz = 0;
	INT		i, call = 0;
	char		code[8];

	if ( !ft_up ) KT_SKIP("not set up");
	drain();
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_ADD, "kt.one", "\xE4\xB8\x80"), E_OK);	/* 一 */
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_ADD, "kt.two", "two"), E_OK);
	KT_ASSERT_ER(ob_rea_rec(ft_a.kw, OB_WR_FUNC, 0, it, sizeof(it), &asz), E_OK);
	KT_ASSERT_EQ(asz, sizeof(it));
	KT_ASSERT(it[0].code[3] == 'o' && it[1].code[3] == 't' && it[0].pid == 0);
	KT_ASSERT(it[0].name[0] == 0xE4 && it[0].name[3] == 0 && it[1].name[0] == 't');
	KT_ASSERT_ER(knl_wmfunc_item(ft_a.wid, 1, &it[0]), E_OK);
	KT_ASSERT(it[0].code[3] == 't');
	KT_ASSERT_ER(knl_wmfunc_item(ft_a.wid, 2, &it[0]), E_NOEXS);
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_DEL, "kt.none", NULL), E_NOEXS);
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_ADD, "", "x"), E_PAR);

	/* a call of one: OB_E_FUNC with its number, the record changed */
	drain();
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.two", NULL, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT(call > 0);
	KT_ASSERT(told(OB_E_CHANGE, OB_WR_FCALL, 2000, NULL));
	KT_ASSERT(told(OB_E_FUNC, OB_WR_FCALL, 2000, &n));
	KT_ASSERT_EQ(n.code, call);
	KT_ASSERT(knl_wmfunc_busy(ft_a.wid, NULL, (CONST UB *)"kt.two", 0));
	KT_ASSERT(!knl_wmfunc_busy(ft_a.wid, NULL, (CONST UB *)"kt.one", 0));
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.none", NULL, 0, OB_BY_PERSON, NULL), E_NOEXS);
	knl_wmfunc_drop(ft_a.wid, call, E_ABORT);
	KT_ASSERT(!knl_wmfunc_busy(ft_a.wid, NULL, (CONST UB *)"kt.two", 0));

	/* OB_FN_ITEMS of them, then no more */
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_DEL, "kt.one", NULL), E_OK);
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_DEL, "kt.two", NULL), E_OK);
	code[0] = 'k'; code[1] = 't'; code[2] = '.'; code[5] = 0;
	for ( i = 0; i < OB_FN_ITEMS; i++ ) {
		code[3] = (char)( 'a' + i / 10 );
		code[4] = (char)( '0' + i % 10 );
		if ( item_put(&ft_a, OB_FN_ADD, code, code) < E_OK ) break;
	}
	KT_ASSERT_EQ(i, OB_FN_ITEMS);
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_ADD, "kt.more", "more"), E_LIMIT);
	for ( i = 0; i < OB_FN_ITEMS; i++ ) {
		code[3] = (char)( 'a' + i / 10 );
		code[4] = (char)( '0' + i % 10 );
		(void)item_put(&ft_a, OB_FN_DEL, code, NULL);
	}
	asz = 1;
	KT_ASSERT_ER(ob_rea_rec(ft_a.kw, OB_WR_FUNC, 0, it, sizeof(it), &asz), E_OK);
	KT_ASSERT_EQ(asz, 0);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
}

LOCAL void test_item( void )
{
	T_OBWFITEM	it;
	T_OBNTM		n;
	T_RPRC		r;
	INT		t, call = 0;
	ID		pid;

	if ( !ft_up ) KT_SKIP("not set up");
	pid = start_fn(&ft_prog_peek, &ft_a, FN_M_ITEM, 0, 0);
	KT_ASSERT(pid > 0);
	for ( t = 0; t < 500 && knl_wmfunc_item(ft_a.wid, 0, &it) < E_OK; t++ ) tk_dly_tsk(20);
	KT_ASSERT(t < 500);
	if ( t == 500 ) {
		(void)end_of(pid, 5000);
		return;				/* no item: the rest would leave the system's own behind */
	}
	KT_ASSERT_EQ(it.pid, pid);
	KT_ASSERT(it.code[3] == 'i' && it.flags == OB_FN_SELECTION && it.name[0] == 0xE9);
	/* the code is the process's: the system's of the same is refused */
	KT_ASSERT_ER(item_put(&ft_a, OB_FN_ADD, "kt.item", "x"), E_OBJ);
	drain();
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.item", NULL, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.item", NULL, 0, OB_BY_PERSON, NULL), E_BUSY);
	/* told to the item's process alone: the test, which asked OB_E_FUNC too, is not */
	KT_ASSERT(!told(OB_E_FUNC, OB_WR_FCALL, 300, &n));
	/* the process keeps the call until woken here, so that the second call above met it */
	KT_ASSERT_ER(ts_ref_prc(pid, &r), E_OK);
	KT_ASSERT_ER(tk_wup_tsk(r.maintsk), E_OK);
	KT_ASSERT_EQ(end_of(pid, 20000), 0);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
	/* its items went as it ended */
	KT_ASSERT_ER(knl_wmfunc_item(ft_a.wid, 0, &it), E_NOEXS);
}

LOCAL void test_take( void )
{
	T_OBWFCALL	fc[2];
	INT		call = 0;

	if ( !ft_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.decl", &ft_prog_plain, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 1);
	KT_ASSERT(fc[0].call == call && fc[0].state == OB_FN_WAIT && fc[0].pid == 0 && fc[0].permille == -1);
	KT_ASSERT(fc[0].serial == 7 && ts_uuid_cmp(&fc[0].prog, &ft_prog_plain) == 0 && fc[0].how == OB_BY_PERSON);
	KT_ASSERT(fc[0].code[3] == 'd' && fc[0].when > 0);
	KT_ASSERT(knl_wmfunc_busy(ft_a.wid, &ft_prog_plain, (CONST UB *)"kt.decl", 0));
	KT_ASSERT(!knl_wmfunc_busy(ft_a.wid, &ft_prog_other, (CONST UB *)"kt.decl", 0));
	/* another program cannot take it */
	KT_ASSERT_EQ(end_of(start_fn(&ft_prog_other, &ft_a, FN_M_STRANGER, call, 0), 20000), 0);
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 1);
	KT_ASSERT(fc[0].state == OB_FN_WAIT);
	/* the program that declared it does, and is lent what the call lends */
	KT_ASSERT_EQ(end_of(start_fn(&ft_prog_plain, &ft_a, FN_M_TAKE, call, 0), 20000), 0);
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 0);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
}

LOCAL void test_limit( void )
{
	T_OBWFCALL	fc[OB_FN_CALLS + 1];
	UB		code[8];
	INT		i, calls[OB_FN_CALLS], n;

	if ( !ft_up ) KT_SKIP("not set up");
	code[0] = 'k'; code[1] = 't'; code[2] = '.'; code[4] = 0;
	for ( i = 0; i < OB_FN_CALLS; i++ ) {
		code[3] = (UB)( 'a' + i );
		KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, code, &ft_prog_plain, 0, OB_BY_PERSON, &calls[i]), E_OK);
	}
	code[3] = 'z';
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, code, &ft_prog_plain, 0, OB_BY_PERSON, NULL), E_LIMIT);
	code[3] = 'a';
	KT_ASSERT_ER(knl_wmfunc_call(ft_b.wid, code, &ft_prog_plain, 0, OB_BY_PERSON, NULL), E_OK);	/* another window's own */
	n = calls_of(&ft_a, fc, OB_FN_CALLS + 1);
	KT_ASSERT_EQ(n, OB_FN_CALLS);
	for ( i = 1; i < n; i++ ) {
		KT_ASSERT(fc[i].call > fc[i - 1].call);		/* in the order they were made */
	}
	for ( i = 0; i < OB_FN_CALLS; i++ ) {
		knl_wmfunc_drop(ft_a.wid, calls[i], E_ABORT);
	}
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 0);
	n = calls_of(&ft_b, fc, 2);
	KT_ASSERT_EQ(n, 1);
	if ( n == 1 ) knl_wmfunc_drop(ft_b.wid, fc[0].call, E_ABORT);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
	/* numbers are not used again */
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.x", &ft_prog_plain, 0, OB_BY_PERSON, &i), E_OK);
	KT_ASSERT(i > calls[OB_FN_CALLS - 1]);
	knl_wmfunc_drop(ft_a.wid, i, E_ABORT);
}

LOCAL void test_expire( void )
{
	T_OBWFCALL	fc[2];
	INT		old = 0, young = 0, wait = -1;
	char		msg[160];

	if ( !ft_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.old", &ft_prog_plain, 0, OB_BY_PERSON, &old), E_OK);
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.young", &ft_prog_plain, 0, OB_BY_PERSON, &young), E_OK);
	knl_wmfunc_tick();
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 2);
	/* as if OB_FN_WAIT_MS had gone since the first was made: the input task's round takes it */
	KT_ASSERT_ER(knl_wmfunc_age(ft_a.wid, old, OB_FN_WAIT_MS - 50), E_OK);
	knl_wmfunc_tick();
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 2);		/* not before its time */
	KT_ASSERT_ER(knl_wmfunc_age(ft_a.wid, old, 100), E_OK);
	tk_dly_tsk(300);				/* the round, if the input task runs, or the call below */
	knl_wmfunc_tick();
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 1);
	KT_ASSERT_EQ(fc[0].call, young);
	KT_ASSERT_EQ(knl_wmfunc_count(&wait), 1);
	KT_ASSERT_EQ(wait, 1);
	msg[0] = 0;
	(void)wm_msg_text(msg, sizeof(msg));
	tm_printf((UB *)"  message line: %s\n", msg);
	knl_wmfunc_drop(ft_a.wid, young, E_ABORT);
}

LOCAL void test_ends( void )
{
	T_OBWFCALL	fc[2];
	INT		call = 0, r;

	if ( !ft_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.crash", &ft_prog_plain, 0, OB_BY_PERSON, &call), E_OK);
	r = end_of(start_fn(&ft_prog_plain, &ft_a, FN_M_CRASH, call, 0), 20000);
	KT_ASSERT(r < 0 && r > -2000);
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 0);
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.quit", &ft_prog_plain, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT_EQ(end_of(start_fn(&ft_prog_plain, &ft_a, FN_M_QUIT, call, 0), 20000), 0);
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 0);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
}

LOCAL void test_winend( void )
{
	FNTWIN		c;
	T_OBWFCALL	fc[2];
	INT		call = 0, t, n = 0;
	ID		pid;

	if ( !ft_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(win_up(&c, "ktfunc-c", 200), E_OK);
	if ( c.wid <= 0 ) return;
	KT_ASSERT_ER(knl_wmfunc_call(c.wid, (CONST UB *)"kt.win", &ft_prog_plain, 0, OB_BY_PERSON, &call), E_OK);
	pid = start_fn(&ft_prog_plain, &c, FN_M_WINEND, call, 0);
	KT_ASSERT(pid > 0);
	/* taken, and its request for OB_E_DELETE in place: it says so by the step 1 */
	for ( t = 0; t < 500; t++ ) {
		n = calls_of(&c, fc, 2);
		if ( n == 1 && fc[0].state == OB_FN_RUN && fc[0].permille == 1 ) break;
		tk_dly_tsk(20);
	}
	KT_ASSERT(t < 500);
	(void)ob_cls_obj(c.kw);
	c.kw = 0;
	KT_ASSERT_ER(ob_del_obj(&c.win), E_OK);
	knl_memset(&c.win, 0, sizeof(c.win));
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
	KT_ASSERT_EQ(end_of(pid, 20000), 0);
	win_down(&c);
}

LOCAL void test_sbx( void )
{
	T_OBWFCALL	fc[2];
	INT		call = 0;

	if ( !ft_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(knl_wmfunc_call(ft_a.wid, (CONST UB *)"kt.sbx", &ft_prog_plain, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT_EQ(end_of(start_fn(&ft_prog_plain, &ft_a, FN_M_SBX, call, 0), 20000), 0);
	KT_ASSERT_EQ(calls_of(&ft_a, fc, 2), 0);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
}

/* The next OB_E_FUNC at the port that the library asked (tvfunc.h, its id), the others passed over */
LOCAL BOOL told_lib( TMO tmo, T_OBNTM *out )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( ob_rea_tmo(ft_port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK ) {
		if ( m.event == OB_E_FUNC && m.id == FN_LIB_NTF ) {
			if ( out != NULL ) *out = m;
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL void test_tfadd( void )
{
	T_OBWFITEM	it[2];
	T_OBNTM		n;
	TV_FUNC		f;
	SZ		asz = 0;
	INT		call = 0;

	if ( !ft_up ) KT_SKIP("not set up");
	drain();
	/* the same code written again renames the one item */
	KT_ASSERT_ER(tf_add(&ft_b.win, ft_port, (CONST UB *)"kt.tf", 0, (CONST UB *)"one"), E_OK);
	KT_ASSERT_ER(tf_add(&ft_b.win, ft_port, (CONST UB *)"kt.tf", OB_FN_SELECTION, (CONST UB *)"two"), E_OK);
	KT_ASSERT_ER(ob_rea_rec(ft_b.kw, OB_WR_FUNC, 0, it, sizeof(it), &asz), E_OK);
	KT_ASSERT_EQ(asz, sizeof(it[0]));
	KT_ASSERT(it[0].name[0] == 't' && it[0].flags == OB_FN_SELECTION);
	/* a call of it is told at the port and read as a call */
	KT_ASSERT_ER(knl_wmfunc_call(ft_b.wid, (CONST UB *)"kt.tf", NULL, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT(told_lib(2000, &n));
	KT_ASSERT_EQ(tf_event(&f, &n), TF_CALL);
	KT_ASSERT_EQ(f.call, call);
	knl_wmfunc_drop(ft_b.wid, call, E_ABORT);
	/* taken off once, the window is let go: no OB_E_FUNC of it is told to the library again */
	KT_ASSERT_ER(tf_del(&ft_b.win, (CONST UB *)"kt.tf"), E_OK);
	asz = 1;
	KT_ASSERT_ER(ob_rea_rec(ft_b.kw, OB_WR_FUNC, 0, it, sizeof(it), &asz), E_OK);
	KT_ASSERT_EQ(asz, 0);
	drain();
	KT_ASSERT_ER(item_put(&ft_b, OB_FN_ADD, "kt.probe", "probe"), E_OK);
	call = 0;
	KT_ASSERT_ER(knl_wmfunc_call(ft_b.wid, (CONST UB *)"kt.probe", NULL, 0, OB_BY_PERSON, &call), E_OK);
	KT_ASSERT(!told_lib(300, &n));
	if ( call > 0 ) knl_wmfunc_drop(ft_b.wid, call, E_ABORT);
	KT_ASSERT_ER(item_put(&ft_b, OB_FN_DEL, "kt.probe", NULL), E_OK);
	KT_ASSERT_ER(tf_del(&ft_b.win, (CONST UB *)"kt.tf"), E_NOEXS);
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
}

LOCAL void test_teardown( void )
{
	if ( ft_port > 0 ) (void)ob_cls_obj(ft_port);
	ft_port = 0;
	if ( !knl_ob_uuid_zero(&ft_ch) ) (void)ob_del_obj(&ft_ch);
	win_down(&ft_a);
	win_down(&ft_b);
	if ( !knl_ob_uuid_zero(&ft_prog_peek) ) (void)ob_del_obj(&ft_prog_peek);
	if ( !knl_ob_uuid_zero(&ft_prog_plain) ) (void)ob_del_obj(&ft_prog_plain);
	if ( !knl_ob_uuid_zero(&ft_prog_other) ) (void)ob_del_obj(&ft_prog_other);
	ft_up = FALSE;
	KT_ASSERT_EQ(knl_wmfunc_count(NULL), 0);
}

EXPORT void ktest_func( void )
{
	KT_RUN(test_consts);
	KT_RUN(test_setup);
	KT_RUN(test_items);
	KT_RUN(test_item);
	KT_RUN(test_take);
	KT_RUN(test_limit);
	KT_RUN(test_expire);
	KT_RUN(test_ends);
	KT_RUN(test_winend);
	KT_RUN(test_sbx);
	KT_RUN(test_tfadd);
	KT_RUN(test_teardown);
}
