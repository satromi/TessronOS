/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_main.c
 *	Runner for the in-kernel tests: called from usermain() when the
 *	kernel is built with KTEST=1 (USE_KTEST).
 *
 *	The tests run in a dedicated task at priority KT_PRI_MAIN so that
 *	helper tasks created at higher priorities (smaller numbers) preempt
 *	it immediately and lower priority helpers (KT_PRI_LOW) do not.
 */

#include "ktest.h"
#include <ts/tad.h>
#include "tstdlib.h"
#include <ts/wm.h>
#include <ts/disp.h>
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/xf.h>
#include <ts/fn.h>
#include <ts/sysdef.h>
#include <ts/blk.h>
#include "obj/obj.h"

EXPORT KT_STATE	kt;

LOCAL ID	init_tid;

EXPORT void kt_begin( const char *name )
{
	kt.name = name;
	kt.fails = 0;
	kt.asserts = 0;
	kt.cur_skipped = FALSE;
	tm_printf((UB*)"KTEST %s RUN\n", name);	/* identifies a test that hangs */
}

EXPORT void kt_end( void )
{
	if ( kt.cur_skipped ) return;			/* neither passed nor failed */
	kt.total++;
	if ( kt.fails == 0 ) {
		kt.pass++;
		tm_printf((UB*)"KTEST %s PASS (%d asserts)\n", kt.name, kt.asserts);
	} else {
		tm_printf((UB*)"KTEST %s FAIL (%d/%d asserts failed)\n", kt.name, kt.fails, kt.asserts);
	}
}

EXPORT void kt_fail( const char *file, INT line, const char *expr, BINT a, BINT b )
{
	kt.fails++;
	tm_printf((UB*)"  assert failed: %s:%d: %s (%d, %d)\n", file, line, expr, (INT)a, (INT)b);
}

EXPORT void kt_skip( const char *name, const char *reason )
{
	kt.skipped++;
	kt.cur_skipped = TRUE;
	tm_printf((UB*)"KTEST %s SKIP %s\n", name, reason);
}

/*
 * Helper tasks are pinned to the processor of the caller so that the
 * single-processor ordering the tests rely on (a lower priority task runs
 * only while the test task waits) holds on SMP. kt_cre_tsk_any() leaves
 * the task free to run anywhere.
 */
EXPORT ID kt_cre_tsk_any( FP task, PRI pri, void *exinf )
{
	T_CTSK	ctsk;

	ctsk.exinf   = exinf;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = task;
	ctsk.itskpri = pri;
	ctsk.stksz   = 4096;
	ctsk.assprc  = 0;
	return tk_cre_tsk(&ctsk);
}

IMPORT BOOL dt_test_settled( void );

EXPORT BOOL kt_desk_settled( void )
{
	INT	t;

	for ( t = 0; t < 600 && !dt_test_settled(); t++ ) {
		tk_dly_tsk(100);
	}
	if ( !dt_test_settled() ) {
		tm_printf((UB *)"  the desktop's start is not over in 60 s\n");
		return FALSE;
	}
	return TRUE;
}

EXPORT ID kt_cre_on( T_CTSK *c, ID prc )
{
	UBINT	set[( CNF_MAX_PRCID + 63 ) / 64];
	INT	k;
	ID	id;

	c->tskatr &= ~TA_ASSPRC;
	c->assprc = 0;
	id = tk_cre_tsk(c);
	if ( id <= 0 ) {
		return id;
	}
	for ( k = 0; k < (INT)( sizeof(set) / sizeof(set[0]) ); k++ ) set[k] = 0;
	set[( prc - 1 ) / 64] = (UBINT)1 << ( ( prc - 1 ) % 64 );
	if ( tk_set_asp(id, set, (SZ)sizeof(set)) < E_OK ) {
		(void)tk_del_tsk(id);
		return E_PAR;
	}
	return id;
}

EXPORT ID kt_cre_tsk( FP task, PRI pri, void *exinf )
{
	T_CTSK	ctsk;

	ctsk.exinf   = exinf;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = task;
	ctsk.itskpri = pri;
	ctsk.stksz   = 4096;
	return kt_cre_on(&ctsk, tk_get_prc());
}

/*
 * Which families run. All of them unless one was asked for
 * (make KTGROUP=gui), which is there because a change to the drawing
 * layer should not cost a run of the file system's tests: waiting for
 * what cannot have broken is how a test suite stops being run at all.
 */
#if !defined(KT_ONLY_KERNEL) && !defined(KT_ONLY_FS) \
 && !defined(KT_ONLY_GUI) && !defined(KT_ONLY_NET)
#define KT_KERNEL	1
#define KT_FS		1
#define KT_GUI		1
#define KT_NET		1
#else
#define KT_KERNEL	defined(KT_ONLY_KERNEL)
#define KT_FS		defined(KT_ONLY_FS)
#define KT_GUI		defined(KT_ONLY_GUI)
#define KT_NET		defined(KT_ONLY_NET)
#endif

/*
 * What the kernel lock cost in each suite, and where it was taken from
 * over the whole run (make KLOCKSTAT=1, design 8.6.2). The places are
 * code addresses; tools/klock_report.py names them.
 */
#if CNF_KLOCK_STAT
#include <ts/klstat.h>
IMPORT UD	knl_cntfrq;		/* the system counter's frequency */

LOCAL T_KLSITE	kl_before;

LOCAL UD kl_us( UD ticks )
{
	UD	f = knl_cntfrq;

	return ( f > 0 ) ? ticks * 1000000U / f : 0;
}

#if CNF_KLOCK_MODE >= 1
LOCAL T_KLSITE	kl_cbefore[8];
#endif

LOCAL void kl_before_suite( void )
{
	(void)knl_klock_stat(&kl_before, NULL, 0);
#if CNF_KLOCK_MODE >= 1
	(void)knl_klk_stat(kl_cbefore, 8);
#endif
}

LOCAL void kl_after_suite( CONST char *name )
{
	T_KLSITE	now;

	(void)knl_klock_stat(&now, NULL, 0);
	tm_printf((UB *)"KLOCK suite %s acq %ld cont %ld wait_us %ld hold_us %ld\n", name,
		  (UD)( now.acq - kl_before.acq ), (UD)( now.cont - kl_before.cont ),
		  kl_us(now.wait - kl_before.wait), kl_us(now.hold - kl_before.hold));
#if CNF_KLOCK_MODE >= 1
	{
		/* The kernel's locks by rank (design 4.3.3) */
		T_KLSITE	c[8];
		INT		r, nr = knl_klk_stat(c, 8);

		for ( r = 1; r < nr && r < 8; r++ ) {
			if ( c[r].acq == kl_cbefore[r].acq ) continue;
			tm_printf((UB *)"KLOCK suite %s class %s acq %ld cont %ld wait_us %ld hold_us %ld\n",
				  name, knl_klk_rank_name(r), (UD)( c[r].acq - kl_cbefore[r].acq ),
				  (UD)( c[r].cont - kl_cbefore[r].cont ), kl_us(c[r].wait - kl_cbefore[r].wait),
				  kl_us(c[r].hold - kl_cbefore[r].hold));
		}
	}
#endif
}

LOCAL void kl_report( void )
{
	T_KLSITE	all, *s = (T_KLSITE *)Kmalloc(sizeof(T_KLSITE) * 40);
	INT		n, i;

	n = knl_klock_stat(&all, s, 40);
	tm_printf((UB *)"KLOCK all acq %ld cont %ld wait_us %ld hold_us %ld places %d max_wait_us %ld max_hold_us %ld\n",
		  all.acq, all.cont, kl_us(all.wait), kl_us(all.hold), n, kl_us(all.wait_max), kl_us(all.hold_max));
	tm_printf((UB *)"KLOCK holds by length (<1us, <2us, ... <16ms, more):");
	for ( i = 0; i < KL_HIST_N; i++ ) {
		tm_printf((UB *)" %ld", all.hold_hist[i]);
	}
	tm_printf((UB *)"\n");
	for ( i = 0; s != NULL && i < n && i < 40; i++ ) {
		tm_printf((UB *)"KLOCK site %lx acq %ld cont %ld wait_us %ld hold_us %ld max_wait_us %ld max_hold_us %ld\n",
			  (UD)s[i].pc, s[i].acq, s[i].cont, kl_us(s[i].wait), kl_us(s[i].hold),
			  kl_us(s[i].wait_max), kl_us(s[i].hold_max));
	}
	if ( s != NULL ) Kfree(s);
#if CNF_KLOCK_MODE >= 1
	{
		/* The kernel's locks by rank (design 4.3.3) */
		T_KLSITE	c[8];
		INT		r, k, nr = knl_klk_stat(c, 8);

		for ( r = 1; r < nr && r < 8; r++ ) {
			tm_printf((UB *)"KLOCK class %s acq %ld cont %ld wait_us %ld hold_us %ld max_wait_us %ld max_hold_us %ld hist",
				  knl_klk_rank_name(r), c[r].acq, c[r].cont, kl_us(c[r].wait), kl_us(c[r].hold),
				  kl_us(c[r].wait_max), kl_us(c[r].hold_max));
			for ( k = 0; k < KL_HIST_N; k++ ) {
				tm_printf((UB *)" %ld", c[r].hold_hist[k]);
			}
			tm_printf((UB *)"\n");
		}
	}
#endif
}
#define KL_BEFORE()	kl_before_suite()
#define KL_AFTER(n)	kl_after_suite(n)
#else
#define KL_BEFORE()
#define KL_AFTER(n)
#endif

/*
 * One suite instead of all of them: make KTONLY=tv. A change to one
 * layer should cost one suite's run, not the whole book's; a suite that
 * takes ten minutes to answer a question is a suite nobody asks.
 */
#ifdef KT_ONE
LOCAL BOOL kt_wanted( CONST char *name )
{
	CONST char	*want = KT_ONE;			/* one name, or names split by ',' */
	INT		i;

	while ( *want != 0 ) {
		for ( i = 0; want[i] != 0 && want[i] != ',' && want[i] == name[i]; i++ ) ;
		if ( ( want[i] == 0 || want[i] == ',' ) && name[i] == 0 ) {
			return TRUE;
		}
		while ( *want != 0 && *want != ',' ) want++;
		if ( *want == ',' ) want++;
	}
	return FALSE;
}
#define KT_WANTED(n)	kt_wanted(#n)
#else
#define KT_WANTED(n)	TRUE
#endif
#if CNF_STK_USAGE
/* The suite that took the test task's stack deeper than any before it, told (design 4.7.7) */
IMPORT W knl_stk_used_self( void );
LOCAL W	kt_stk_was;
#define STK_AFTER(n)	do { W u_ = knl_stk_used_self(); if ( u_ > kt_stk_was ) { \
		tm_printf((UB *)"stkuse: suite %s takes the test task's stack to %d\n", n, (INT)u_); \
		kt_stk_was = u_; } } while (0)
#else
#define STK_AFTER(n)
#endif

/* The words of links held after a suite, against before it: one let go twice or not at all shows (tad_vobj_held) */
#define VOBJ_BEFORE()	INT vh_ = tad_vobj_held()
#define VOBJ_AFTER(n)	do { INT vh2_ = tad_vobj_held(); \
		tm_printf((UB *)"vobj words: suite %s %d -> %d%s\n", n, vh_, vh2_, ( vh2_ > vh_ ) ? " (more held)" : ""); } while (0)

#define RUN_SUITE(n)	do { if ( KT_WANTED(n) ) { VOBJ_BEFORE(); KL_BEFORE(); ktest_##n(); KL_AFTER(#n); STK_AFTER(#n); VOBJ_AFTER(#n); } } while (0)

/*
 * A suite the Raspberry Pi 5 cannot run at all -- its PCI Express is
 * not the flat configuration space the generic walk reads -- is said to
 * be skipped once, with the reason, rather than left out without a
 * word; it is not built there. Elsewhere it runs.
 */
#if defined(X64)
#define RUN_SUITE_QEMU(n, why) \
	do { if ( KT_WANTED(n) ) kt_skip(#n, "not run (x64: " why ")"); } while (0)
#elif KT_BOARD
#define RUN_SUITE_QEMU(n, why) \
	do { if ( KT_WANTED(n) ) kt_skip(#n, "not run (Raspberry Pi: " why ")"); } while (0)
#else
#define RUN_SUITE_QEMU(n, why)	RUN_SUITE(n)
#endif

/*
 * A suite that plugs USB devices in through the QEMU monitor: the x64 PC
 * runs it when it was started on the QEMU test machine's USB devices
 * (kt_qemu_devs), as QEMU virt always does.
 */
#if defined(X64)
#define RUN_SUITE_QEMU_USB(n, why) \
	do { if ( kt_qemu_devs() ) { RUN_SUITE(n); } else if ( KT_WANTED(n) ) \
	     kt_skip(#n, "not run (x64 without the QEMU test machine's USB devices: " why ")"); } while (0)
#else
#define RUN_SUITE_QEMU_USB(n, why)	RUN_SUITE_QEMU(n, why)
#endif

/*
 * A suite of the Arm machines' own hardware (the device tree, the SD
 * host controller, the V3D's tables): on the x64 PC it is said to be
 * skipped, with the reason, and is not built there.
 */
#if defined(X64)
#define RUN_SUITE_ARM(n, why) \
	do { if ( KT_WANTED(n) ) kt_skip(#n, "not run (x64: " why ")"); } while (0)
#else
#define RUN_SUITE_ARM(n, why)	RUN_SUITE(n)
#endif

#if KT_WIFINV
IMPORT void ktest_wifinv( void );	/* ktest_wifinv.c, built with WIFI=1 */
#endif
#if KT_WIFIKEY
IMPORT void ktest_wifikey( void );	/* ktest_wifikey.c, built with WIFI=1 */
#endif
#if KT_WIFISIM
IMPORT void ktest_wifisim( void );	/* ktest_wifisim.c, built with WIFI_SIM=1 */
#endif
#if KT_WPAPROC
IMPORT void ktest_wpaproc( void );	/* ktest_wpaproc.c, built with WIFI=1 WPA_MODE=proc */
#endif
#if KT_OBSDWIFI
IMPORT void ktest_obsdwifi( void );	/* ktest_obsdwifi.c, built with WIFI_NET80211=obsd */
#endif

#ifdef X64
IMPORT INT ts_usb_hc_count( void );

/*
 * Started on the QEMU test machine's USB devices: two xHCI controllers.
 * Counted before the suites run, because the simulated controllers some
 * of them register stay in the count.
 */
LOCAL BOOL	kt_two_hc;

EXPORT BOOL kt_qemu_devs( void )
{
	return kt_two_hc;
}
#endif

EXPORT BOOL kt_screen( void )
{
	T_DISPSPEC	spec;

	return (BOOL)( ts_disp_ref(&spec) >= E_OK );
}

/* A suite that draws: skipped whole when no screen was found */
#define RUN_SUITE_SCREEN(n) \
	do { if ( KT_WANTED(n) ) { \
		if ( kt_screen() ) { VOBJ_BEFORE(); KL_BEFORE(); ktest_##n(); KL_AFTER(#n); STK_AFTER(#n); VOBJ_AFTER(#n); } \
		else kt_skip(#n, KT_NO_SCREEN); } } while (0)

/* A suite that formats the scratch partition: skipped whole without one */
#define RUN_SUITE_SCRATCH(n) \
	do { if ( KT_WANTED(n) ) { \
		if ( kt_scratch() != NULL ) { VOBJ_BEFORE(); KL_BEFORE(); ktest_##n(); KL_AFTER(#n); STK_AFTER(#n); VOBJ_AFTER(#n); } \
		else kt_skip(#n, KT_NO_SCRATCH); } } while (0)

/*
 * The screen as a picture on the test disk. The header is the plain one
 * so that anything can read it; the rows are written whole, because a
 * write per pixel through the file layer would take longer than the
 * test it is meant to show.
 */

/*
 * All of it, however many calls that takes.
 *
 * A short write is not an error and the file system is allowed to make
 * one. A picture written with a call per row and no count checked
 * loses a byte somewhere down the page, and every pixel after that
 * point has its colours rotated -- which looks like a fault in the
 * drawing and is not one. That cost an hour to find once.
 */
LOCAL ER write_all( INT fd, CONST UB *buf, INT len )
{
	INT	done = 0;

	while ( done < len ) {
		INT	n = fs_write(fd, buf + done, (SZ)( len - done ));

		if ( n <= 0 ) {
			return E_IO;
		}
		done += n;
	}

	return E_OK;
}

LOCAL ID	kt_in_key = 0;		/* 入力, opened once to put events in */

EXPORT ER kt_inject( const T_HIDEV *ev )
{
	SZ	asz = 0;
	ER	er;

	if ( kt_in_key <= 0 ) {
		kt_in_key = ob_opn_obj(&ob_uuid_input, OB_OP_WRITE | OB_OP_EXEC);
		if ( kt_in_key <= 0 ) {
			er = kt_in_key;
			kt_in_key = 0;
			return er;
		}
	}
	er = ob_wri_rec(kt_in_key, OB_IN_EVENTS, 0, ev, sizeof(*ev), &asz);
	return ( er >= E_OK && asz != (SZ)sizeof(*ev) ) ? E_IO : er;
}

EXPORT ER kt_sysobj( const char *box, const char *file, TS_UUID *p_uuid )
{
	TS_UUID	b;

	if ( ts_str_to_uuid(box, &b) < E_OK ) {
		return E_SYS;
	}
	return xf_find(&b, (CONST UB *)file, p_uuid);
}

EXPORT ID kt_face( void )
{
	ID	fid = 0;
	TS_UUID	u;
	ER	er;

	if ( fn_system() > 0 ) {
		return fn_system();
	}
	er = kt_sysobj(SYSDEF_FONT_BOX, "NotoSansJP-Regular.otf", &u);
	if ( er >= E_OK ) {
		er = fn_open_obj(&u, xf_data_rec(&u), 0, &fid);
	}
	tm_printf((UB *)"  face %d er %d\n", (INT)fid, (INT)er);
	if ( er < E_OK || fid <= 0 ) {
		return 0;
	}
	fn_set_size(fid, 14);
	fn_set_system(fid);
	return fid;
}

/* ---------------------------------------------------------------- names, whole */

EXPORT UB *kt_name( const TS_UUID *uuid )
{
	UB	*nm = knl_ob_name(uuid, NULL, NULL);

	if ( nm == NULL ) {
		nm = (UB *)Kmalloc(1);
		if ( nm != NULL ) nm[0] = 0;
	}
	return nm;
}

LOCAL BOOL kt_at( const UB *s, const char *w )
{
	INT	k;

	for ( k = 0; w[k] != 0 && s[k] == (UB)w[k]; k++ ) ;
	return (BOOL)( w[k] == 0 );
}

EXPORT BOOL kt_name_is( const TS_UUID *uuid, const char *want )
{
	UB	*nm = kt_name(uuid);
	BOOL	r = (BOOL)( nm != NULL && kt_at(nm, want) && nm[knl_strlen(want)] == 0 );

	if ( nm != NULL ) Kfree(nm);
	return r;
}

EXPORT BOOL kt_name_has( const TS_UUID *uuid, const char *part )
{
	UB	*nm = kt_name(uuid);
	BOOL	r = FALSE;
	INT	i;

	for ( i = 0; nm != NULL; i++ ) {
		if ( kt_at(nm + i, part) ) {
			r = TRUE;
			break;
		}
		if ( nm[i] == 0 ) break;
	}
	if ( nm != NULL ) Kfree(nm);
	return r;
}

EXPORT BOOL kt_name_starts( const TS_UUID *uuid, const char *pre )
{
	UB	*nm = kt_name(uuid);
	BOOL	r = (BOOL)( nm != NULL && kt_at(nm, pre) );

	if ( nm != NULL ) Kfree(nm);
	return r;
}

#define KT_LST_PAGE	64

EXPORT INT kt_lst_obj( UINT type, UINT sub, TS_UUID **p_list )
{
	TS_UUID	*l = NULL, *nl;
	INT	n = 0, cap = 0, got;
	ER	er;

	*p_list = NULL;
	for ( ;; ) {
		if ( n + KT_LST_PAGE > cap ) {
			nl = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( cap + KT_LST_PAGE ));
			if ( nl == NULL ) {
				if ( l != NULL ) Kfree(l);
				return E_NOMEM;
			}
			if ( l != NULL ) {
				knl_memcpy(nl, l, sizeof(TS_UUID) * (SZ)n);
				Kfree(l);
			}
			l = nl;
			cap += KT_LST_PAGE;
		}
		got = 0;
		er = ob_lst_obj(type, sub, ( n > 0 ) ? &l[n - 1] : NULL, l + n, KT_LST_PAGE, &got);
		if ( er < E_OK ) {
			Kfree(l);
			return (INT)er;
		}
		n += got;
		if ( got < KT_LST_PAGE ) break;
	}
	*p_list = l;
	return n;
}

EXPORT UB *kt_obj_data( const TS_UUID *uuid, SZ *p_size )
{
	T_OBREC	rec[4];
	UB	*d = NULL;
	SZ	size = 0, asz;
	D	at = 0;
	INT	cnt = 0, i, r = xf_data_rec(uuid);
	ID	key = ob_opn_obj(uuid, OB_OP_R);

	if ( key <= 0 ) {
		return NULL;
	}
	if ( ob_lst_rec(key, rec, 4, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt; i++ ) {
			if ( rec[i].recno == r ) size = (SZ)rec[i].size;
		}
	}
	if ( size > 0 ) {
		d = (UB *)Kmalloc(size);
	}
	while ( d != NULL && at < (D)size ) {
		asz = 0;
		if ( ob_rea_rec(key, r, at, d + at, size - at, &asz) < E_OK || asz <= 0 ) {
			Kfree(d);
			d = NULL;
			break;
		}
		at += asz;
	}
	ob_cls_obj(key);
	if ( d != NULL ) {
		*p_size = size;
	}
	return d;
}

/*
 * Room for a picture of 'need' bytes at path. A picture of the whole
 * screen is some MB, and the pictures of a run of all the suites are
 * more than the FAT volume of the test disk holds next to its own
 * files: written regardless, they fill it and the suites after them
 * fail to make their files there. A picture that would leave less than
 * KT_SHOT_KEEP free is not written, and the log says so; the same
 * picture written again takes the place of the old one.
 */
#define KT_SHOT_KEEP	( (UD)16 * 1024 * 1024 )

EXPORT BOOL kt_room( const char *path, UD need )
{
	T_FSSTAT	fst;
	T_FSTAT		old;
	UD		room;

	if ( fs_statvfs(path, &fst) < EX_OK ) {
		return TRUE;			/* not known: tried, as before */
	}
	room = fst.bfree * fst.bsize;
	if ( fs_stat(path, &old) >= EX_OK ) {
		room += old.size;
	}
	if ( room < need + KT_SHOT_KEEP ) {
		tm_printf((UB *)"KTEST %s not written: %d KB free, %d KB kept for the suites\n",
			  path, (INT)( room / 1024 ), (INT)( KT_SHOT_KEEP / 1024 ));
		return FALSE;
	}
	return TRUE;
}

/*
 * The pictures a run before this one left on the FAT volume of the test
 * disk, which is kept from run to run: removed as the run starts, so
 * that they neither take the room of this run's files nor are taken for
 * this run's pictures.
 */
#define KT_SHOT_DIR	"/boot"
#define KT_SHOT_OLD	64

LOCAL BOOL shot_name( CONST UB *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return (BOOL)( n > 4 && s[n - 4] == '.' && ( s[n - 3] | 0x20 ) == 'p'
		       && ( s[n - 2] | 0x20 ) == 'p' && ( s[n - 1] | 0x20 ) == 'm' );
}

/*
 * What it works with is taken from the heap: called from the test task,
 * it would otherwise sit on that task's stack for the whole run.
 */
typedef struct {
	T_DIRENT	de[4];
	char		path[FS_PATH_MAX];
	UB		old[KT_SHOT_OLD][FS_NAME_MAX];
} SHOTS_OLD;

LOCAL void kt_clear_shots( void )
{
	SHOTS_OLD	*w = (SHOTS_OLD *)Kmalloc(sizeof(SHOTS_OLD));
	T_DIRENT	*de;
	UB		(*old)[FS_NAME_MAX];
	char		*path;
	INT		fd, n, i, cnt = 0, gone = 0;

	if ( w == NULL ) {
		return;
	}
	de = w->de;
	old = w->old;
	path = w->path;
	fd = fs_open(KT_SHOT_DIR, O_RDONLY | O_DIRECTORY);
	while ( fd >= 0 && cnt < KT_SHOT_OLD && ( n = fs_getdents(fd, de, 4) ) > 0 ) {
		for ( i = 0; i < n && cnt < KT_SHOT_OLD; i++ ) {
			if ( ( de[i].mode & FS_IFMT ) != FS_IFDIR && shot_name(de[i].name) ) {
				INT	k;

				for ( k = 0; k < FS_NAME_MAX - 1 && de[i].name[k] != 0; k++ ) old[cnt][k] = de[i].name[k];
				old[cnt++][k] = 0;
			}
		}
	}
	if ( fd >= 0 ) {
		fs_close(fd);
	}
	for ( i = 0; i < cnt; i++ ) {
		CONST char	*d = KT_SHOT_DIR "/";
		INT		k = 0, j;

		while ( d[k] != 0 ) { path[k] = d[k]; k++; }
		for ( j = 0; old[i][j] != 0 && k < FS_PATH_MAX - 1; j++ ) path[k++] = (char)old[i][j];
		path[k] = 0;
		if ( fs_unlink(path) >= EX_OK ) {
			gone++;
		}
	}
	Kfree(w);
	if ( gone > 0 ) {
		tm_printf((UB *)"KTEST %d pictures of an earlier run removed from " KT_SHOT_DIR "\n", gone);
	}
}

EXPORT ER kt_shot( const char *path )
{
	T_DISPSPEC	spec;
	UB		*fb, *row;
	UW		*shot;
	INT		fd, x, y;
	UB		head[32];
	INT		n = 0;

	if ( ts_disp_ref(&spec) < E_OK ) {
		return E_NOEXS;
	}
	fb = (UB *)ts_disp_buffer();
	if ( fb == NULL ) {
		return E_NOEXS;
	}
	if ( !kt_room(path, (UD)spec.width * spec.height * 3 + 32) ) {
		return EX_NOSPC;
	}
	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) {
		return (ER)fd;
	}
	/* "P6
<w> <h>
255
" written out by hand: there is no printf here */
	head[n++] = 'P';  head[n++] = '6';  head[n++] = 0x0A;
	{
		INT	v[2], k, i, d;

		v[0] = (INT)spec.width;
		v[1] = (INT)spec.height;
		for ( k = 0; k < 2; k++ ) {
			UB	tmp[8];
			INT	m = 0;

			d = v[k];
			do {
				tmp[m++] = (UB)('0' + (d % 10));
				d /= 10;
			} while ( d > 0 );
			for ( i = m - 1; i >= 0; i-- ) {
				head[n++] = tmp[i];
			}
			head[n++] = ( k == 0 ) ? ' ' : 0x0A;
		}
	}
	head[n++] = '2';  head[n++] = '5';  head[n++] = '5';  head[n++] = 0x0A;
	write_all(fd, head, n);

	row = (UB *)Kmalloc((SZ)spec.width * 3);
	if ( row == NULL ) {
		fs_close(fd);
		return E_NOMEM;
	}
	/*
	 * Once the window manager is up, the screen is copied whole while it
	 * builds nothing: read row by row as the file is written, a screen
	 * rebuilt meanwhile would leave rows of the ground in the picture.
	 */
	shot = (UW *)Kmalloc((SZ)spec.width * spec.height * sizeof(UW));
	if ( shot != NULL && wm_copy_screen(shot, (INT)spec.width) < E_OK ) {
		Kfree(shot);
		shot = NULL;
	}
	for ( y = 0; y < (INT)spec.height; y++ ) {
		UW	*p = ( shot != NULL ) ? shot + (SZ)y * spec.width
					      : (UW *)(fb + (UBINT)y * spec.pitch);

		for ( x = 0; x < (INT)spec.width; x++ ) {
			UW	c = p[x];

			row[x * 3]     = (UB)((c >> 16) & 0xFF);
			row[x * 3 + 1] = (UB)((c >> 8) & 0xFF);
			row[x * 3 + 2] = (UB)(c & 0xFF);
		}
		if ( write_all(fd, row, (INT)spec.width * 3) < E_OK ) {
			break;
		}
	}
	Kfree(row);
	if ( shot != NULL ) {
		Kfree(shot);
	}
	fs_close(fd);

	return E_OK;
}

/*
 * The partition the tests may format. On the QEMU machine it is the
 * first partition of the test disk. On the Raspberry Pi 5 it is the
 * partition of the card whose GPT type is the scratch type that
 * tools/mksd.py --scratch-mb gives, 54465331-0000-4000-8000-5446532d5343:
 * the type says it was made for this, which a place on the card or a
 * size would not. The system volume and /boot are never it.
 */
#if KT_BOARD
LOCAL CONST UB	scratch_type[16] = {		/* in GPT mixed-endian form */
	0x31, 0x53, 0x46, 0x54, 0x00, 0x00, 0x00, 0x40,
	0x80, 0x00, 0x54, 0x46, 0x53, 0x2d, 0x53, 0x43
};

LOCAL ER disk_read( void *exinf, UD start, UD nsect, void *buf )
{
	SZ	asz = 0;

	return tk_srea_dev(*(ID *)exinf, (W)start, buf, (SZ)( nsect * BLK_SECTOR_SIZE ), &asz);
}

LOCAL BOOL same_str( CONST char *a, CONST char *b )
{
	while ( *a != '\0' && *a == *b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == *b );
}

EXPORT CONST char *kt_scratch( void )
{
	static char	name[8];
	static BOOL	looked = FALSE, found = FALSE;
	T_PARTTBL	*tbl;
	DiskInfo	di;
	SZ		asz = 0;
	ID		dd;
	INT		i, k, n;

	if ( looked ) {
		return found ? name : NULL;
	}
	looked = TRUE;
	tbl = (T_PARTTBL *)Kmalloc(sizeof(T_PARTTBL));
	dd = tk_opn_dev((UB *)KT_DISK, TD_READ);
	if ( tbl != NULL && dd > 0
	  && tk_srea_dev(dd, TDN_DISKINFO, &di, sizeof(di), &asz) >= E_OK
	  && ( n = knl_read_parttbl(disk_read, &dd, (UD)di.blockcont, tbl) ) > 0 && tbl->gpt ) {
		for ( i = 0; i < n && !found; i++ ) {
			for ( k = 0; k < 16 && tbl->part[i].type_guid[k] == scratch_type[k]; k++ ) ;
			if ( k < 16 || !tbl->part[i].valid || i > 9 ) {
				continue;
			}
			for ( k = 0; KT_DISK[k] != '\0'; k++ ) {
				name[k] = KT_DISK[k];
			}
			name[k++] = (char)( '0' + i );
			name[k] = '\0';
			found = (BOOL)( !same_str(name, KT_BOOTDEV) && !same_str(name, CNF_OB_SYSVOL) );
		}
	}
	if ( dd > 0 ) {
		tk_cls_dev(dd, 0);
	}
	if ( tbl != NULL ) {
		Kfree(tbl);
	}
	if ( found ) {
		tm_printf((UB *)"KTEST scratch partition %s\n", name);
	} else {
		tm_printf((UB *)"KTEST no scratch partition on %s: the tests that format one are skipped\n", KT_DISK);
	}
	return found ? name : NULL;
}
#else
EXPORT CONST char *kt_scratch( void )
{
	return "vblka0";
}
#endif

/*
 * A machine whose clock was never set (a Raspberry Pi 5 without the RTC
 * battery) makes no UUIDs, so no objects either (design 11.4). For the
 * suites after the clock's own, such a clock is set to the time the
 * tests were built, and the log says so.
 */
LOCAL void kt_clock_floor( void )
{
#ifdef KT_BUILD_UNIX
	SYSTIM	tim;
	D	ms;

	if ( tk_get_tim(&tim) < E_OK ) {
		return;
	}
	ms = ((D)tim.hi << 32) | tim.lo;
	if ( ms + 473385600000LL >= 1000000000000LL ) {
		return;				/* set */
	}
	ms = (D)KT_BUILD_UNIX * 1000 - 473385600000LL;
	tim.hi = (W)(ms >> 32);
	tim.lo = (UW)ms;
	if ( tk_set_tim(&tim) >= E_OK ) {
		tm_printf((UB *)"KTEST the clock was not set: set to the build time for the suites that follow\n");
	}
#endif
}

/* ---------------------------------------------------------------- the person logged in */

LOCAL TS_UUID	kt_me;			/* the test person's account */
LOCAL T_OBCRD	kt_me_crd;		/* and the credentials its login gave */
LOCAL ID	kt_me_sid = 0;		/* its session */

EXPORT CONST TS_UUID *kt_person( void )
{
	return &kt_me;
}

/* The test person's session made again when it has ended, and made the active one */
LOCAL ER kt_home( void )
{
	T_SESINFO	si;
	ER		er;

	if ( kt_me_sid <= 0 || knl_ses_info(kt_me_sid, &si) < E_OK ) {
		kt_me_sid = 0;
	} else {
		if ( si.name != NULL ) Kfree(si.name);
		if ( si.state == OB_SES_ENDING ) kt_me_sid = 0;
	}
	if ( kt_me_sid <= 0 ) {
		kt_me_sid = knl_ses_create(&kt_me_crd);
		if ( kt_me_sid < E_OK ) {
			er = (ER)kt_me_sid;
			kt_me_sid = 0;
			return er;
		}
	}
	return knl_ses_switch(kt_me_sid);
}

EXPORT ER kt_session( CONST T_OBCRD *crd )
{
	ID	was = knl_ses_front(), sid;
	ER	er;

	if ( crd == NULL ) {
		er = kt_home();
	} else {
		sid = knl_ses_create(crd);
		if ( sid < E_OK ) {
			return (ER)sid;
		}
		er = knl_ses_switch(sid);
	}
	if ( er >= E_OK && was != knl_ses_front() && was != kt_me_sid && was != OB_SES_SYSTEM ) {
		(void)knl_ses_end(was);		/* logged out of: one person's session at a time */
	}
	return er;
}

/*
 * The test person logged in: the account "ktest" found, or made and
 * given what was 利用者's; without a store for accounts, credentials of
 * a person of the users' group alone, so that the person's processes
 * still have someone to act for
 */
LOCAL void kt_login( void )
{
	TS_UUID	*users = NULL;
	INT	n, i;
	BOOL	found = FALSE;
	ER	er;

	n = knl_usres_users(&users);
	for ( i = 0; i < n && !found; i++ ) {
		if ( kt_name_is(&users[i], "ktest") ) {
			kt_me = users[i];
			found = TRUE;
		}
	}
	if ( users != NULL ) Kfree(users);
	er = found ? E_OK : knl_ob_user_make((CONST UB *)"ktest", (CONST UB *)KT_PW, TRUE, &kt_me);
	if ( er >= E_OK && !found ) {
		ER	ad = knl_usres_adopt(&kt_me);

		tm_printf((UB *)"KTEST the test person made, 利用者's taken over (%d)\n", (INT)ad);
	}
	if ( er >= E_OK ) {
		er = knl_ob_login_check(&kt_me, (CONST UB *)KT_PW, &kt_me_crd);
	}
	if ( er >= E_OK ) {
		(void)knl_usres_ready(&kt_me, NULL);
	} else {
		tm_printf((UB *)"KTEST no account for the test person (%d): a person of the users' group\n", (INT)er);
		knl_memset(&kt_me_crd, 0, sizeof(kt_me_crd));
		(void)ts_gen_uuid(&kt_me_crd.user);
		kt_me_crd.ngrp = 1;
		kt_me_crd.grp[0] = ob_group_users;
		kt_me = kt_me_crd.user;
	}
	er = kt_home();
	tm_printf((UB *)"KTEST logged in as the test person: session %d (%d)\n", (INT)kt_me_sid, (INT)er);
}

LOCAL void kt_main_task( INT stacd, void *exinf )
{
	tm_printf((UB*)"KTEST START\n");
	kt_login();
#ifdef X64
	kt_two_hc = ( ts_usb_hc_count() >= 2 );
#endif
	kt_clear_shots();

	/*
	 * No pointer while the tests run. Several of them read single
	 * pixels of the screen and compare them with what the look
	 * table says; an arrow lying across one of those places would
	 * fail a test that is about something else entirely. The suite
	 * that takes pictures turns it back on for its own.
	 */
	wm_show_pointer(FALSE);

#if KT_KERNEL
	RUN_SUITE(task);
	RUN_SUITE(sync);
	RUN_SUITE(time);
	kt_clock_floor();
	RUN_SUITE(mem);
	RUN_SUITE(el0);
	RUN_SUITE(smp);
	RUN_SUITE(klk);
	RUN_SUITE(lockup);
	RUN_SUITE_ARM(board, "no device tree");
	RUN_SUITE(proc);
	RUN_SUITE(prcobj);
	RUN_SUITE(sysnote);
	RUN_SUITE(pan);
	RUN_SUITE(cred);
	RUN_SUITE(cxx);
	RUN_SUITE(chan2);
	RUN_SUITE(shm2);
	RUN_SUITE(sbx);
	RUN_SUITE(v8);
	RUN_SUITE_ARM(gpu, "no V3D");
#ifdef X64
	RUN_SUITE(igt);
#endif
#endif
	kt_clock_floor();		/* when the clock's suite did not run */
#if KT_FS
	/*
	 * The SD card first, before any suite writes to a disk. On the
	 * Raspberry Pi 5 the card is the one the machine started from; if
	 * its driver fails its own checks, nothing more is written to it
	 * and the book stops here.
	 */
	{
#if KT_BOARD
		INT	failed = kt.total - kt.pass - kt.skipped;
#endif

		RUN_SUITE(sd);
#if KT_BOARD
		if ( kt.total - kt.pass - kt.skipped > failed ) {
			tm_printf((UB *)"KTEST the SD card driver failed its checks: "
				  "no further suite runs, so nothing more is written to the card\n");
			goto summary;
		}
#endif
	}
	RUN_SUITE(blk);
	RUN_SUITE(discard);
	RUN_SUITE(ser);
	RUN_SUITE(fs);
	RUN_SUITE(fat);
	RUN_SUITE(uuid);
	RUN_SUITE(tsfs);
	RUN_SUITE_SCRATCH(tsfsblk);
	RUN_SUITE_SCRATCH(tsfsbtree);
	RUN_SUITE_SCRATCH(tsfsjrnl);
	RUN_SUITE_SCRATCH(tsfsobj);
	RUN_SUITE_SCRATCH(dfix);
	RUN_SUITE_SCRATCH(tsfsconv);
	RUN_SUITE(ob);
	RUN_SUITE(psx);
	RUN_SUITE(lx);
	RUN_SUITE(fsimp);
	RUN_SUITE_QEMU_USB(vols, "no QEMU monitor to plug disks in through");
	RUN_SUITE_QEMU_USB(grow, "no QEMU monitor to plug a disk in through");
#ifdef KT_ONE
	RUN_SUITE_SCRATCH(tsfscut);	/* without end: only when it is named */
	RUN_SUITE(iob);			/* wipes a disk of its own: only when it is named */
	RUN_SUITE(stkg);		/* stops processors for good: only when it is named */
#endif
#endif
#if KT_GUI
	RUN_SUITE(tad);
	RUN_SUITE(om);
	RUN_SUITE_SCREEN(disp);
	RUN_SUITE_SCREEN(dp);
	/* the font comes before the windows: a window's name is drawn with
	   it, so a run that set it up afterwards would test the names
	   against a system that had none */
	RUN_SUITE(fn);
	RUN_SUITE_SCREEN(wm);
	RUN_SUITE_ARM(gl, "no V3D");
	RUN_SUITE_SCREEN(part);
	RUN_SUITE_SCREEN(mn);
	RUN_SUITE_SCREEN(ms);
	RUN_SUITE(lterm);
	RUN_SUITE(unp);
	RUN_SUITE(arc);
	RUN_SUITE(btbk);
	RUN_SUITE(bkp);
	RUN_SUITE(tray);
	RUN_SUITE(xf);
	RUN_SUITE(xfu);
	RUN_SUITE_SCREEN(xfc);
	RUN_SUITE_QEMU_USB(btcd, "no QEMU monitor to plug a CD-ROM drive in through");
	RUN_SUITE_SCREEN(drop);
	RUN_SUITE_SCREEN(peek);
	RUN_SUITE_SCREEN(shc);
	RUN_SUITE_SCREEN(shrq);
	RUN_SUITE_SCREEN(fncv);
	RUN_SUITE_SCREEN(func);
	RUN_SUITE_SCREEN(funcdt);
	RUN_SUITE_SCREEN(stick);
	RUN_SUITE_SCREEN(tacl);
	RUN_SUITE_SCREEN(taclid);
	RUN_SUITE_SCREEN(taclv8);
	RUN_SUITE_SCREEN(taclseal);
	RUN_SUITE_SCREEN(route);
	RUN_SUITE_SCREEN(dtwin);
	RUN_SUITE_SCREEN(fault);
	RUN_SUITE_SCREEN(fq);
	RUN_SUITE_SCREEN(cab);
	RUN_SUITE_SCREEN(tv);
	RUN_SUITE_SCREEN(vt);
	RUN_SUITE_SCREEN(prn);
	RUN_SUITE_SCREEN(scr);
	RUN_SUITE(cal);
	RUN_SUITE(calc);
	RUN_SUITE(kana);
	RUN_SUITE(applim);
	RUN_SUITE(udic);
	RUN_SUITE(bt);
	RUN_SUITE(btuart);
	RUN_SUITE(emu);
	RUN_SUITE(calcu);
	RUN_SUITE(km);
	RUN_SUITE(skb);
	RUN_SUITE(mcard);
	RUN_SUITE(techo);
	RUN_SUITE(chs);
	RUN_SUITE(slide);
	RUN_SUITE(rt);
	RUN_SUITE(store);
	RUN_SUITE(aplink);
	RUN_SUITE(sysup);
	/* last: every resource the suites before made is looked for as an object */
	RUN_SUITE(bt2);
#endif
#if KT_NET
	RUN_SUITE_QEMU(pcie, "no flat PCI Express configuration space");
	RUN_SUITE(snd);
	RUN_SUITE(tts);
	RUN_SUITE(srdr);
	RUN_SUITE(cam);
	RUN_SUITE(nicring);
	RUN_SUITE(usb);
	RUN_SUITE(digi);
	RUN_SUITE(devob);
	RUN_SUITE(tpanel);
#ifdef X64
	RUN_SUITE(pcdev);
	RUN_SUITE(camisp);		/* the built-in camera's raw pictures made into NV12 and YUY2 */
	RUN_SUITE(sysinst);		/* the system put on another NVMe disk (NVME2=, NVME3=) */
#endif
	RUN_SUITE(net);
	RUN_SUITE(so);
	RUN_SUITE(rump);
	RUN_SUITE(svcio);
#ifdef KT_ONE
	RUN_SUITE(wg);		/* needs tools/wg_peer.py on the host: only when it is named */
#endif
#endif
#if KT_WIFINV
	RUN_SUITE(wifinv);		/* the Raspberry Pi 5 Wi-Fi's board settings (WIFI=1) */
#endif
#if KT_WIFIKEY
	RUN_SUITE(wifikey);		/* the Wi-Fi's saved networks and their keys (WIFI=1) */
#endif
#if KT_WIFISIM
	RUN_SUITE(wifisim);		/* the Wi-Fi through the simulator, the scan to the data (WIFI_SIM=1) */
#endif
#if KT_WPAPROC
	RUN_SUITE(wpaproc);		/* wpa_supplicant's process answering the kernel (WPA_MODE=proc) */
#endif
#if KT_OBSDWIFI
	RUN_SUITE(obsdwifi);		/* what OpenBSD's 802.11 layer stands on (WIFI_NET80211=obsd) */
#endif

#if KT_BOARD && KT_FS
summary:
#endif
#if CNF_KLOCK_STAT
	kl_report();
#endif
#if CNF_STK_USAGE
	{
		/* the deepest use of every stack the tests made (design 4.7.7) */
		IMPORT void knl_stk_usage_say( void );

		knl_stk_usage_say();
	}
#endif
	tm_printf((UB*)"KTEST SUMMARY %d/%d (skipped %d)\n", kt.pass, kt.total, kt.skipped);
	tk_wup_tsk(init_tid);
	tk_ext_tsk();
}

EXPORT INT ktest_main( void )
{
	ID	id;

	init_tid = tk_get_tid();
	/*
	 * A stack of its own, larger than the helper tasks get. Turning a
	 * CFF outline into pixels needs about 16KB of stack on its own --
	 * the interpreter keeps its working state there -- and a task that
	 * runs out writes past the bottom of its stack into whatever the
	 * allocator handed out below it, silently. The tests draw and save
	 * documents and figures as the desktop and a process's system calls
	 * do, so the stack is the one those get (CNF_SVC_STKSZ, 64KB): with
	 * 32KB, the drop suite took it to 35KB of the 36KB there was
	 * (CNF_STK_USAGE, design 4.7.7).
	 */
	{
		T_CTSK	ctsk;

		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0 | TA_ASSPRC;
		ctsk.task    = (FP)kt_main_task;
		ctsk.itskpri = KT_PRI_MAIN;
		ctsk.stksz   = CNF_SVC_STKSZ;
		id = kt_cre_on(&ctsk, tk_get_prc());
	}
	if ( id <= 0 ) {
		tm_printf((UB*)"KTEST FAIL cannot create the test task (%d)\n", id);
		return 1;
	}
	tk_sta_tsk(id, 0);
	tk_slp_tsk(TMO_FEVR);		/* woken up by kt_main_task at the end */
	tk_del_tsk(id);
	return ( kt.pass == kt.total ) ? 0 : 1;
}
