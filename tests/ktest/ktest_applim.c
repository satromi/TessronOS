/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_applim.c
 *	The programs' lists that have no bound but the memory (design 8.12)
 *
 *	A program that is a process is started with "selftest" instead of an
 *	object: it makes its lists from data of its own with more entries,
 *	and longer ones, than a table of a fixed size held before, says on
 *	the console what it found, and answers 0 when every entry is there
 *	whole. システム環境設定 makes the rows of 〈ネットワークアダプタ〉
 *	from a record of 40 adapters, the last with a name of 300 bytes (the
 *	rows were 8 adapters of 127 bytes before).
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/conf.h>
#include <ts/figedit.h>

#define RUN_TMO		30000		/* ms */

/* The program of that object started with "selftest": its exit code, or -1 when it did not end */
LOCAL INT selftest_of( CONST char *progid )
{
	TS_UUID	prog, pu;
	T_OBCRE	c;
	T_PSTS	psts;
	ID	pid;
	ER	er;

	if ( ts_str_to_uuid(progid, &prog) < E_OK ) return -1;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = "selftest";
	c.argsz = 8;
	er = ob_cre_obj(&c, &pu);
	if ( er < E_OK ) {
		tm_printf((UB *)"  the program cannot be started (%d)\n", (INT)er);
		return -2;
	}
	pid = knl_prc_of_uuid(&pu);
	if ( pid <= 0 ) return -1;
	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, RUN_TMO);
	if ( er < E_OK ) {
		tm_printf((UB *)"  the program did not end (%d)\n", (INT)er);
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return -1;
	}
	tm_printf((UB *)"  exit code %d\n", psts.exitcd);
	return psts.exitcd;
}

/* システム環境設定's 〈ネットワークアダプタ〉: 40 adapters, a name of 300 bytes */
LOCAL void test_sysenv_adapters( void )
{
	INT	code = selftest_of(SYSDEF_PROG_SYSENV);

	if ( code == -2 ) KT_SKIP("no program object of システム環境設定");
	KT_ASSERT_EQ(code, 0);
}

/* A setting's link whose role and label are 300 bytes (128 were the most, -1 beyond): written whole, read back by the role */
LOCAL void test_conf_link_long( void )
{
	static UB	text[2048];
	static char	role[301], label[301];
	CONST char	*head = "<tad version=\"1.0\" encoding=\"UTF-8\"><document>\n</document></tad>\n";
	TS_UUID		u, v, got;
	INT		i, len = 0, n;

	for ( i = 0; head[i] != 0; i++ ) text[len++] = (UB)head[i];
	for ( i = 0; i < 300; i++ ) {
		role[i] = (char)( 'a' + i % 26 );
		label[i] = (char)( 'A' + i % 26 );
	}
	role[300] = label[300] = 0;
	KT_ASSERT_ER(ts_str_to_uuid("019d0000-0000-7000-8000-0000000000a1", &u), E_OK);
	KT_ASSERT_ER(ts_str_to_uuid("019d0000-0000-7000-8000-0000000000a2", &v), E_OK);
	n = cf_link_put(text, len, (INT)sizeof(text), role, &u, &v, label, NULL);
	KT_ASSERT(n > len);
	if ( n <= len ) return;
	len = n;
	KT_ASSERT(cf_link_get(text, len, role, &got));
	KT_ASSERT_EQ(ts_uuid_cmp(&got, &u), 0);
	/* put again: the one there is replaced, the record does not grow */
	n = cf_link_put(text, len, (INT)sizeof(text), role, &v, &v, label, &got);
	KT_ASSERT_EQ(n, len);
	KT_ASSERT_EQ(ts_uuid_cmp(&got, &u), 0);
	KT_ASSERT(cf_link_get(text, len, role, &got));
	KT_ASSERT_EQ(ts_uuid_cmp(&got, &v), 0);
}

/* 整頓 in 100 columns (the columns were 64 at most): each box has a column of its own, left to right */
LOCAL void test_arrange_columns( void )
{
	T_FEARBOX	b[100];
	T_FEARLAY	o;
	INT		i, ok = 0;

	for ( i = 0; i < 100; i++ ) {
		knl_memset(&b[i], 0, sizeof(b[i]));
		b[i].r.left = 0;
		b[i].r.right = 20;
		b[i].r.top = 0;
		b[i].r.bottom = 10;
		b[i].id = i;
	}
	knl_memset(&o, 0, sizeof(o));
	o.column = FE_AR_MULTI_H;
	o.columns = 100;
	fe_arrange_lay(b, 100, &o);
	for ( i = 1; i < 100; i++ ) {
		if ( b[i].r.left > b[i - 1].r.left && b[i].r.top == b[0].r.top ) ok++;
	}
	KT_ASSERT_EQ(ok, 99);
}

EXPORT void ktest_applim( void )
{
	tm_printf((UB *)"\n[applim] the programs' lists without a fixed bound (design 8.12)\n");
	KT_RUN(test_sysenv_adapters);
	KT_RUN(test_conf_link_long);
	KT_RUN(test_arrange_columns);
}
