/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_funcdt.c
 *	〈機能〉 with the desktop running (docs/design/10-display.md 10.11.4,
 *	11-desktop.md 11.34.3): the functions programs declare shown only on
 *	the windows they are for, the program started with T_DTFUNC when one
 *	is chosen, and a program that says "once" told the second call as
 *	DT_HOW_FUNC.
 *
 *	- read: what a program object declares read as the desktop holds it:
 *	  sixteen at most, a code declared twice read once, one with no label
 *	  or for no content this system knows left out, "programs" and the
 *	  sandbox's groups.
 *	- list: on a window that shows a document, the functions for a
 *	  document, a line between one program's and the next's, the same
 *	  words from two programs told apart by the program's name, grey
 *	  without a queue of requests or a selection, and 機能の設定...
 *	  last; nothing on a window that shows no content; a sheet's only on
 *	  a sheet; a function for other programs' windows only not shown.
 *	- conf: 機能の設定 puts a program first and hides a function, and the
 *	  name is then needed no more.
 *	- fill: the item 〈機能〉 of a menu shown and hidden as the window has
 *	  functions or not, the same menu filled again.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/wm.h>
#include <ts/mn.h>
#include <ts/shc.h>
#include <ts/sbx.h>
#include <ts/json.h>
#include <ts/conf.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/fs.h>
#include <tm/tmonitor.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../application/desktop/desktop.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#ifdef _X64_
#define FD_ARCH		"x86_64"
#else
#define FD_ARCH		"aarch64"
#endif

LOCAL TS_UUID	fd_box, fd_pa, fd_pb, fd_win, fd_head, fd_q, fd_ps, fd_po;
LOCAL BOOL	fd_have_a = FALSE, fd_have_b = FALSE, fd_desk = FALSE, fd_up = FALSE;
LOCAL BOOL	fd_have_s = FALSE, fd_have_o = FALSE;
LOCAL ID	fd_kw = 0;
LOCAL INT	fd_wid = 0;
LOCAL UB	*fd_conf = NULL;		/* 機能の設定 as it was, put back at the end */
LOCAL SZ	fd_conf_sz = 0;
LOCAL BOOL	fd_conf_had = FALSE;
LOCAL UB	fd_list[2048];

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* Whether the line w is among the lines of t */
LOCAL INT line_at( CONST UB *t, CONST char *w )
{
	INT	i = 0, k, n = s_len(w), at = 0;

	while ( t[i] != 0 ) {
		for ( k = 0; k < n && t[i + k] == (UB)w[k]; k++ ) ;
		if ( k == n && t[i + k] == '\n' ) return at;
		while ( t[i] != 0 && t[i] != '\n' ) i++;
		if ( t[i] == '\n' ) i++;
		at++;
	}
	return -1;
}

LOCAL ER make_prog( CONST char *json, TS_UUID *u )
{
	T_OBCRE	c;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)s_len(json);
	return ob_cre_obj(&c, u);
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
	fd_desk = TRUE;
	for ( t = 0; t < 600 && ( dt_first_win() == NULL || ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ); t++ ) {
		tk_dly_tsk(100);
	}
	/* the windows the start opens by itself come up in front of what is opened before them */
	if ( !kt_desk_settled() ) return FALSE;
	return (BOOL)( dt_first_win() != NULL && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK );
}

/* The window's content: kind, with a queue of requests or not, with the header saying nsel selected */
LOCAL ER set_content( UINT kind, BOOL reqq, UW nsel, BOOL none )
{
	T_OBWCONT	c;
	T_SHCHEAD	h;
	ID		k;
	ER		er;

	knl_memset(&c, 0, sizeof(c));
	if ( !none ) {
		c.content = fd_head;
		c.kind = kind;
		if ( reqq ) c.reqq = fd_q;
		knl_memset(&h, 0, sizeof(h));
		h.magic = SHC_MAGIC;
		h.version = SHC_VERSION;
		h.kind = (UH)kind;
		h.nsel = nsel;
		k = ob_opn_obj(&fd_head, OB_OP_ALL);
		if ( k <= 0 ) return ( k < 0 ) ? (ER)k : E_NOEXS;
		er = ob_wri_rec(k, SHC_R_HEAD, 0, &h, sizeof(h), NULL);
		(void)ob_cls_obj(k);
		if ( er < E_OK ) return er;
	}
	return ob_wri_rec(fd_kw, OB_WR_CONTENT, 0, &c, sizeof(c), NULL);
}

LOCAL INT list( void )
{
	return dt_func_test_list(fd_wid, fd_list, sizeof(fd_list));
}

LOCAL ER conf_put( CONST char *text )
{
	TS_UUID	u;

	if ( !knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &u) ) return E_NOEXS;
	return knl_obj_record_put(&u, 1, 15, 0, (CONST UB *)text, (SZ)s_len(text));
}

/* ---------------------------------------------------------------- the tests */

LOCAL CONST char fd_json_a[] =
	"{\"name\":\"ktfn-a\",\"refCount\":0,\"tessronos\":{\"program\":{\"id\":\"ktfn-a\",\"name\":\"ＫＴ機能Ａ\","
	"\"kind\":\"accessory\",\"functions\":["
	"{\"code\":\"count\",\"label\":\"数える\",\"contents\":[\"document\",\"figure\"]},"
	"{\"code\":\"zen\",\"label\":\"半角に\",\"contents\":[\"document\"],\"changes\":true,\"selection\":true},"
	"{\"code\":\"sheet\",\"label\":\"表だけ\",\"contents\":[\"sheet\"]},"
	"{\"code\":\"count\",\"label\":\"二度目\"},"
	"{\"code\":\"nolabel\"},"
	"{\"code\":\"unknown\",\"label\":\"知らない中身\",\"contents\":[\"movie\"]}"
	"],\"sandbox\":[\"obj\",\"net\",\"proc\",\"nothing\"]}}}";

LOCAL CONST char fd_json_b[] =
	"{\"name\":\"ktfn-b\",\"refCount\":0,\"tessronos\":{\"program\":{\"id\":\"ktfn-b\",\"name\":\"ＫＴ機能Ｂ\","
	"\"kind\":\"accessory\",\"functions\":["
	"{\"code\":\"count\",\"label\":\"数える\"},"
	"{\"code\":\"other\",\"label\":\"よそだけ\",\"programs\":[\"ktfn-none\",\"ktfn-none2\"]}"
	"]}}}";

LOCAL void test_read( void )
{
	DTPROG	*p = (DTPROG *)Kcalloc(1, sizeof(DTPROG));
	static char big[4096];		/* off the test task's stack */
	INT	at, i;
	TS_UUID	u;

	KT_ASSERT(p != NULL);
	if ( p == NULL ) return;
	KT_ASSERT_ER(make_prog(fd_json_a, &u), E_OK);
	KT_ASSERT(dt_prog_read(&u, p));
	KT_ASSERT(p->nfunc == 3 && p->func != NULL);
	if ( p->nfunc == 3 ) {
		KT_ASSERT(knl_strcmp((CONST char *)p->func[0].code, "count") == 0
			  && knl_strcmp((CONST char *)p->func[0].label, "数える") == 0);
		KT_ASSERT(p->func[0].contents == ( DT_FN_C(SHC_C_DOC) | DT_FN_C(SHC_C_FIG) ) && p->func[0].flags == 0);
		KT_ASSERT(p->func[1].flags == ( OB_FN_CHANGES | OB_FN_SELECTION ));
		KT_ASSERT(p->func[2].contents == DT_FN_C(SHC_C_CALC) && p->func[2].programs == NULL);
	}
	KT_ASSERT(p->sbx == ( TS_SBX_OBJ | TS_SBX_NET | TS_SBX_PROC ));
	dt_prog_clear(p);
	KT_ASSERT(p->func == NULL && p->nfunc == 0 && p->sbx == 0);
	(void)ob_del_obj(&u);

	KT_ASSERT_ER(make_prog(fd_json_b, &u), E_OK);
	KT_ASSERT(dt_prog_read(&u, p));
	KT_ASSERT(p->nfunc == 2 && p->func != NULL && p->func[0].contents == 0
		  && p->func[1].programs != NULL
		  && knl_strcmp((CONST char *)p->func[1].programs, "ktfn-none,ktfn-none2") == 0);
	dt_prog_clear(p);
	(void)ob_del_obj(&u);

	/* twenty declared: the first sixteen read */
	at = tm_sprintf((UB *)big, (CONST UB *)"{\"tessronos\":{\"program\":{\"id\":\"ktfn-many\",\"functions\":[");
	for ( i = 0; i < 20; i++ ) {
		at += tm_sprintf((UB *)big + at, (CONST UB *)"%s{\"code\":\"f%d\",\"label\":\"機能%d\"}",
				 ( i > 0 ) ? "," : "", i, i);
	}
	(void)tm_sprintf((UB *)big + at, (CONST UB *)"]}}}");
	KT_ASSERT_ER(make_prog(big, &u), E_OK);
	KT_ASSERT(dt_prog_read(&u, p));
	KT_ASSERT(p->nfunc == DT_FN_PER_PROG && knl_strcmp((CONST char *)p->func[15].code, "f15") == 0);
	dt_prog_clear(p);
	(void)ob_del_obj(&u);
	Kfree(p);
}

LOCAL void test_setup( void )
{
	T_OBCRE	c;
	T_OBPRT	*prt;
	TS_UUID	cu;
	SZ	sz = 0;

	if ( !desk_up() ) KT_SKIP("no desktop");
	KT_ASSERT(knl_sys_find(SYSROLE_PROGS, SYSDEF_PROG_BOX, &fd_box));
	KT_ASSERT_ER(make_prog(fd_json_a, &fd_pa), E_OK);
	KT_ASSERT_ER(make_prog(fd_json_b, &fd_pb), E_OK);
	fd_have_a = (BOOL)( knl_obj_link_add(&fd_box, &fd_pa) >= E_OK );
	fd_have_b = (BOOL)( knl_obj_link_add(&fd_box, &fd_pb) >= E_OK );
	KT_ASSERT(fd_have_a && fd_have_b);
	dt_prog_reread();
	KT_ASSERT(dt_prog_find((CONST UB *)"ktfn-a") != NULL && dt_prog_find((CONST UB *)"ktfn-b") != NULL);

	/* 機能の設定 as it is, kept to be put back */
	if ( knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &cu) ) {
		fd_conf = knl_obj_record(&cu, 1, &sz);
		fd_conf_sz = sz;
		fd_conf_had = TRUE;
	}
	KT_ASSERT(fd_conf_had);
	KT_ASSERT_ER(conf_put("# ktest\n"), E_OK);

	/*
	 * Everyone may open what the test makes, as the program a function
	 * starts must (a window of the person's program is the person's, and
	 * so is the program the function runs as); the grant is the leave to
	 * look at another program's window, not past the protection
	 */
	prt = knl_ob_prt_new(0, 0);
	KT_ASSERT(prt != NULL);
	if ( prt == NULL ) return;
	prt->owner = ob_user_system;
	prt->group = ob_group_admin;
	prt->mode = 0666;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktfuncdt";
	c.json = (CONST UB *)"{\"rect\":[80,80,400,300],\"attr\":3}";
	c.jsonsz = (SZ)s_len((CONST char *)c.json);
	c.prt = prt;
	KT_ASSERT_ER(ob_cre_obj(&c, &fd_win), E_OK);
	fd_kw = ob_opn_obj(&fd_win, OB_OP_ALL);
	fd_wid = wm_obj_wid(&fd_win);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.json = (CONST UB *)"{\"name\":\"ktfuncdt-head\"}";
	c.jsonsz = (SZ)s_len((CONST char *)c.json);
	c.prt = prt;
	KT_ASSERT_ER(ob_cre_obj(&c, &fd_head), E_OK);
	{
		/* its record 0, the header (SHC_R_HEAD), as the writer of a content makes it */
		ID	k = ob_opn_obj(&fd_head, OB_OP_ALL);
		INT	rn = -1;

		KT_ASSERT(k > 0);
		if ( k > 0 ) {
			KT_ASSERT_ER(ob_apd_rec(k, OB_RT_SYSDATA, 0, &rn), E_OK);
			KT_ASSERT(rn == SHC_R_HEAD);
			(void)ob_cls_obj(k);
		}
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.prt = prt;
	KT_ASSERT_ER(ob_cre_obj(&c, &fd_q), E_OK);
	Kfree(prt);
	KT_ASSERT(fd_kw > 0 && fd_wid > 0);
	fd_up = (BOOL)( fd_kw > 0 && fd_wid > 0 && fd_have_a && fd_have_b );
}

LOCAL void test_list( void )
{
	INT	a1, a2, b1, ln, set, n;

	if ( !fd_up ) KT_SKIP("not set up");
	/* no content: nothing */
	KT_ASSERT_ER(set_content(0, FALSE, 0, TRUE), E_OK);
	KT_ASSERT(list() == 0);

	/* a document, no queue, nothing selected */
	KT_ASSERT_ER(set_content(SHC_C_DOC, FALSE, 0, FALSE), E_OK);
	n = list();
	KT_ASSERT(n >= 6);
	a1 = line_at(fd_list, "数える(ＫＴ機能Ａ)");
	a2 = line_at(fd_list, "*半角に");
	b1 = line_at(fd_list, "数える(ＫＴ機能Ｂ)");
	set = line_at(fd_list, "機能の設定...");
	KT_ASSERT(a1 >= 0 && a2 == a1 + 1 && b1 == a1 + 3 && set == n - 1);
	KT_ASSERT(line_at(fd_list, "表だけ") < 0 && line_at(fd_list, "よそだけ") < 0);
	ln = 0;
	{
		/* the line between the two programs, and before 機能の設定... */
		INT	i = 0, at = 0;

		for ( ; fd_list[i] != 0; i++ ) {
			if ( fd_list[i] == '\n' ) {
				at++;
				if ( ( at == a2 + 1 || at == set - 1 ) && fd_list[i + 1] == '-' && fd_list[i + 2] == '\n' ) ln++;
			}
		}
	}
	KT_ASSERT(ln == 2);

	/* with a queue and a selection the one that changes is not grey */
	KT_ASSERT_ER(set_content(SHC_C_DOC, TRUE, 2, FALSE), E_OK);
	(void)list();
	KT_ASSERT(line_at(fd_list, "半角に") >= 0 && line_at(fd_list, "*半角に") < 0);
	/* a queue, nothing selected: grey still */
	KT_ASSERT_ER(set_content(SHC_C_DOC, TRUE, 0, FALSE), E_OK);
	(void)list();
	KT_ASSERT(line_at(fd_list, "*半角に") >= 0);

	/* a sheet: A's sheet function and B's for any content */
	KT_ASSERT_ER(set_content(SHC_C_CALC, FALSE, 0, FALSE), E_OK);
	(void)list();
	KT_ASSERT(line_at(fd_list, "表だけ") >= 0 && line_at(fd_list, "数える") >= 0
		  && line_at(fd_list, "数える(ＫＴ機能Ｂ)") < 0 && line_at(fd_list, "半角に") < 0);
}

LOCAL void test_conf( void )
{
	INT	a2, b1;

	if ( !fd_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(conf_put("FUNC\tktfn-b\tcount\tshow\nFUNC\tktfn-a\tcount\thide\n"), E_OK);
	KT_ASSERT_ER(set_content(SHC_C_DOC, FALSE, 0, FALSE), E_OK);
	(void)list();
	b1 = line_at(fd_list, "数える");
	a2 = line_at(fd_list, "*半角に");
	/* B first, A's 数える hidden, and B's then needs no name after it */
	KT_ASSERT(b1 == 0 && a2 == 2 && line_at(fd_list, "数える(ＫＴ機能Ａ)") < 0
		  && line_at(fd_list, "数える(ＫＴ機能Ｂ)") < 0);
	KT_ASSERT_ER(conf_put("# ktest\n"), E_OK);
}

LOCAL void test_fill( void )
{
	TS_UUID	td;
	ID	mid = 0;
	INT	a;

	if ( !fd_up ) KT_SKIP("not set up");
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_MENU_TAIL, &td), E_OK);
	KT_ASSERT_ER(mn_cre_men(&td, &mid), E_OK);
	if ( mid <= 0 ) return;
	/* as made, hidden */
	a = mn_get_atr(mid, &td, "func");
	KT_ASSERT(a >= 0 && ( a & MN_HIDE ) != 0);
	KT_ASSERT_ER(set_content(SHC_C_DOC, FALSE, 0, FALSE), E_OK);
	dt_func_fill(mid, fd_wid);
	a = mn_get_atr(mid, &td, "func");
	KT_ASSERT(a >= 0 && ( a & MN_HIDE ) == 0);
	/* the same menu opened again over a window with nothing for it */
	KT_ASSERT_ER(set_content(0, FALSE, 0, TRUE), E_OK);
	dt_func_fill(mid, fd_wid);
	a = mn_get_atr(mid, &td, "func");
	KT_ASSERT(a >= 0 && ( a & MN_HIDE ) != 0);
	/* and again with something: shown, its list filled anew */
	KT_ASSERT_ER(set_content(SHC_C_CALC, FALSE, 0, FALSE), E_OK);
	dt_func_fill(mid, fd_wid);
	a = mn_get_atr(mid, &td, "func");
	KT_ASSERT(a >= 0 && ( a & MN_HIDE ) == 0);
	(void)mn_del_men(mid);
}

/* A program object of SVCPROG whose tessronos.program is said, linked from the program box */
LOCAL ER svc_prog( CONST char *said, TS_UUID *prog )
{
	UB		meta[600];
	T_OBCRE		c;
	UB		*buf;
	SZ		asz;
	INT		fd, n, total = 0, recno, m = 0;
	ID		key;
	ER		er;
	CONST char	*parts[] = { "{\"name\":\"ktfnsvc\",\"refCount\":0,\"tessronos\":{\"program\":{", said,
				     "},\"exec\":{\"record\":0,\"arch\":\"", FD_ARCH, "\"}}}", NULL };

	for ( n = 0; parts[n] != NULL; n++ ) {
		INT	l = s_len(parts[n]);

		if ( m + l >= (INT)sizeof(meta) ) return E_LIMIT;
		knl_memcpy(meta + m, parts[n], l);
		m += l;
	}
	fd = fs_open(SVCPROG, O_RDONLY);
	if ( fd < 0 ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = meta;
	c.jsonsz = m;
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
	if ( er >= E_OK ) er = knl_obj_link_add(&fd_box, prog);
	if ( er < E_OK ) (void)ob_del_obj(prog);
	return er;
}

/* Whether the console said w n times after pos, looked at for up to tries tenths of a second */
LOCAL UB	fd_said[16 * 1024];

/* Where the console's log is now: what was said before is passed over */
LOCAL UD log_now( void )
{
	UD	pos = 0;
	UB	tmp[512];

	while ( tm_log_read(&pos, tmp, (INT)sizeof(tmp)) > 0 ) ;
	return pos;
}

LOCAL INT said_count( CONST UB *t, CONST char *w )
{
	INT	i, k, n = s_len(w), c = 0;

	for ( i = 0; t[i] != 0; i++ ) {
		for ( k = 0; k < n && t[i + k] == (UB)w[k]; k++ ) ;
		if ( k == n ) c++;
	}
	return c;
}

LOCAL BOOL said_since( UD *pos, INT *p_n, CONST char *w, INT times, INT tries )
{
	INT	t, k;

	for ( t = 0; t < tries; t++ ) {
		while ( *p_n < (INT)sizeof(fd_said) - 1
		     && ( k = tm_log_read(pos, fd_said + *p_n, (INT)sizeof(fd_said) - 1 - *p_n) ) > 0 ) *p_n += k;
		fd_said[*p_n] = 0;
		if ( said_count(fd_said, w) >= times ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

/* The function whose words are w chosen on the window, as the menu's choice is made: FALSE when it is not there */
LOCAL BOOL choose( CONST char *w )
{
	TS_UUID	td;
	T_MNSEL	sel;
	ID	mid = 0;
	INT	at;
	BOOL	done;

	(void)list();
	at = line_at(fd_list, w);
	if ( at < 0 || ts_str_to_uuid(SYSDEF_MENU_TAIL, &td) < E_OK || mn_cre_men(&td, &mid) < E_OK ) {
		return FALSE;
	}
	dt_func_fill(mid, fd_wid);
	knl_memset(&sel, 0, sizeof(sel));
	(void)ts_str_to_uuid(SYSDEF_MENU_FUNC, &sel.def);
	knl_strcpy((char *)sel.code, "func.item");
	sel.index = at;
	done = mn_tail_do(&sel, fd_wid);	/* the way a choice in a process's menu goes (svc_mn_pop_men) */
	(void)mn_del_men(mid);
	return done;
}

/* No call of the program's code left on the window, looked at for up to tries tenths of a second */
LOCAL BOOL calls_gone( CONST TS_UUID *prog, CONST char *code, INT tries )
{
	INT	t;

	for ( t = 0; t < tries; t++ ) {
		if ( !knl_wmfunc_busy(fd_wid, prog, (CONST UB *)code, 0) ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

/* A declared function chosen: its program started with T_DTFUNC, the call taken and ended */
LOCAL void test_start( void )
{
	T_FSTAT	st;
	UD	pos;
	INT	n = 0;

	if ( !fd_up ) KT_SKIP("not set up");
	if ( fs_stat(SVCPROG, &st) < EX_OK ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(svc_prog("\"id\":\"ktfn-svc\",\"name\":\"ＫＴ起動\",\"kind\":\"accessory\","
			      "\"functions\":[{\"code\":\"provide\",\"label\":\"起動の試験\",\"contents\":[\"document\"]}]",
			      &fd_ps), E_OK);
	fd_have_s = TRUE;
	dt_prog_reread();
	KT_ASSERT_ER(set_content(SHC_C_DOC, FALSE, 0, FALSE), E_OK);
	pos = log_now();
	KT_ASSERT(choose("起動の試験"));
	/* the call is there until the program ends it; the item grey meanwhile */
	KT_ASSERT(knl_wmfunc_busy(fd_wid, &fd_ps, (CONST UB *)"provide", 0)
		  || said_since(&pos, &n, "svcprog: func took", 1, 1));
	KT_ASSERT(said_since(&pos, &n, "svcprog: func took", 1, 150));
	KT_ASSERT(said_count(fd_said, " provide") >= 1);
	KT_ASSERT(calls_gone(&fd_ps, "provide", 100));
}

/* A program that says "once": the first call starts it, the second is told it at its channel (DT_HOW_FUNC) */
LOCAL void test_once( void )
{
	T_FSTAT	st;
	UD	pos;
	INT	n = 0;

	if ( !fd_up ) KT_SKIP("not set up");
	if ( fs_stat(SVCPROG, &st) < EX_OK ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(svc_prog("\"id\":\"ktfn-once\",\"name\":\"ＫＴ一度\",\"kind\":\"accessory\",\"once\":true,"
			      "\"functions\":[{\"code\":\"once\",\"label\":\"一度の試験\",\"contents\":[\"document\"]}]",
			      &fd_po), E_OK);
	fd_have_o = TRUE;
	dt_prog_reread();
	KT_ASSERT_ER(set_content(SHC_C_DOC, FALSE, 0, FALSE), E_OK);
	pos = log_now();
	KT_ASSERT(choose("一度の試験"));
	KT_ASSERT(said_since(&pos, &n, "svcprog: func took", 1, 150));
	KT_ASSERT(calls_gone(&fd_po, "once", 100));
	tk_dly_tsk(500);			/* its channel named before it took the first */
	KT_ASSERT(choose("一度の試験"));
	KT_ASSERT(said_since(&pos, &n, "desktop: func told ktfn-once", 1, 50));
	KT_ASSERT(said_since(&pos, &n, "svcprog: func took", 2, 150));
	KT_ASSERT(calls_gone(&fd_po, "once", 100));
	/* told, not started again: one start of it */
	KT_ASSERT(said_count(fd_said, "desktop: func told ktfn-once") == 1);
}

LOCAL void test_teardown( void )
{
	TS_UUID	cu;

	if ( fd_have_s ) {
		(void)knl_obj_link_del(&fd_box, &fd_ps);
		(void)ob_del_obj(&fd_ps);
		fd_have_s = FALSE;
	}
	if ( fd_have_o ) {
		(void)knl_obj_link_del(&fd_box, &fd_po);
		(void)ob_del_obj(&fd_po);
		fd_have_o = FALSE;
	}

	if ( fd_kw > 0 ) {
		(void)ob_cls_obj(fd_kw);
		(void)ob_del_obj(&fd_win);
	}
	(void)ob_del_obj(&fd_head);
	(void)ob_del_obj(&fd_q);
	fd_kw = 0;
	if ( fd_have_a ) (void)knl_obj_link_del(&fd_box, &fd_pa);
	if ( fd_have_b ) (void)knl_obj_link_del(&fd_box, &fd_pb);
	(void)ob_del_obj(&fd_pa);
	(void)ob_del_obj(&fd_pb);
	fd_have_a = fd_have_b = FALSE;
	if ( fd_up || fd_desk ) dt_prog_reread();
	if ( fd_conf_had && knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &cu) ) {
		(void)knl_obj_record_put(&cu, 1, 15, 0, ( fd_conf != NULL ) ? fd_conf : (UB *)"", fd_conf_sz);
	}
	if ( fd_conf != NULL ) Kfree(fd_conf);
	fd_conf = NULL;
	fd_conf_had = FALSE;
	fd_up = FALSE;
	if ( fd_desk ) {
		dt_quit();
		fd_desk = FALSE;
	}
	wm_update();
}

EXPORT void ktest_funcdt( void )
{
	KT_RUN(test_read);
	KT_RUN(test_setup);
	KT_RUN(test_list);
	KT_RUN(test_conf);
	KT_RUN(test_fill);
	KT_RUN(test_start);
	KT_RUN(test_once);
	KT_RUN(test_teardown);
}
