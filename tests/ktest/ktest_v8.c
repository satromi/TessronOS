/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8.c
 *	V8 as a process (design 17.19): tests/uprog/v8prog.cc, on the boot
 *	volume as /boot/V8PROG.ELF when the build was made with BROWSER=1
 *	(tools/browser/build.sh). It starts V8, runs a script and compares
 *	its answer; its exit code says whether the answer was right. Every
 *	page it used comes back (but a few that other tasks may take
 *	meanwhile). Then it runs loops that V8 compiles to machine code, and
 *	the same loops without machine code (--jitless), and the first must
 *	be the faster. Skipped when the program is not on the volume. Skia
 *	in a window is tried after it.
 *
 *	The group's list is here too. The tests of the application ブラウザ
 *	are in the files ktest_v8_*.c by what they are about, on what
 *	ktest_v8_lib.c (the browser started, the screen looked at) and
 *	ktest_v8_srv.c (the HTTP server the pages come from) give them.
 */

#include "ktest_v8_int.h"

#define PROG		"/boot/V8PROG.ELF"

LOCAL BOOL	have_prog = FALSE;

LOCAL void test_present( void )
{
	T_FSTAT	st;

	if ( fs_stat(PROG, &st) < EX_OK ) {
		KT_SKIP("no " PROG " (make BROWSER=1)");
	}
	tm_printf((UB*)"  %s: %d bytes\n", PROG, (INT)st.size);
	have_prog = TRUE;
}

LOCAL void test_script( void )
{
	T_CPRC	cprc;
	T_PSTS	psts;
	UD	before, after;
	ID	pid;
	ER	er;

	if ( !have_prog ) KT_SKIP("no program");

	before = knl_pf_free_count(-1);
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = NULL;
	cprc.argsz  = 0;
	pid = ts_cre_prc(PROG, &cprc);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;

	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, RUN_TMO);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return;
	}
	tm_printf((UB*)"  exit code %d\n", psts.exitcd);
	KT_ASSERT_EQ(psts.exitcd, 0);
	after = knl_pf_free_count(-1);
	tm_printf((UB*)"  free pages %d -> %d\n", (INT)before, (INT)after);
	/*
	 * The count is the whole system's: a page or two that another task
	 * (the file layer, the network) took meanwhile is no leak of the
	 * process, whose own memory is tens of thousands of pages
	 */
	KT_ASSERT(after + 16 >= before);
}

/*
 * The compilers to machine code (design 14.9): v8prog started with
 * "bench" runs loops V8 compiles (Maglev, Turbofan) and a WebAssembly
 * loop (Liftoff, Turbofan), and answers 0 when the values are right and
 * the functions reached machine code; with "bench --jitless" the same
 * loops are interpreted. Starting the program and V8 takes longer than
 * the loops, and as long either way, so the times compared are the
 * ones the script takes of its JavaScript loops ("v8prog: result ok
 * <ms> ..." on the console): the compiled run must take less than half
 * as long. The time from start to end is said beside it.
 */
#define BENCH_SAID	"v8prog: result ok "
#define BENCH_LOG	( 64 * 1024 )

/* The console from *p_pos on, its last BENCH_LOG bytes; *p_pos moved past them */
LOCAL INT bench_log( UD *p_pos, UB *buf )
{
	INT	n = 0, k;

	while ( ( k = tm_log_read(p_pos, buf + n, BENCH_LOG - n) ) > 0 ) {
		n += k;
		if ( n == BENCH_LOG ) {
			knl_memcpy(buf, buf + BENCH_LOG / 2, BENCH_LOG / 2);	/* the halves do not overlap */
			n = BENCH_LOG / 2;
		}
	}
	return n;
}

/* The milliseconds of the JavaScript loops the script said, -1 when it said none */
LOCAL INT bench_said( CONST UB *s, INT n )
{
	INT	i, k, m = (INT)sizeof(BENCH_SAID) - 1, v = -1;

	for ( i = 0; i + m <= n; i++ ) {
		for ( k = 0; k < m && s[i + k] == (UB)BENCH_SAID[k]; k++ ) ;
		if ( k < m ) continue;
		for ( k = i + m, v = 0; k < n && s[k] >= '0' && s[k] <= '9'; k++ ) v = v * 10 + ( s[k] - '0' );
		if ( k == i + m ) v = -1;
	}
	return v;
}

LOCAL INT run_bench( CONST char *arg, UW *p_ms, INT *p_js )
{
	T_CPRC	cprc;
	T_PSTS	psts;
	SYSTIM	t0, t1;
	UD	pos = 0;
	UB	*log = (UB *)Kmalloc(BENCH_LOG);
	ID	pid;
	ER	er;

	*p_js = -1;
	if ( log == NULL ) return -1;
	(void)bench_log(&pos, log);
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = (void *)arg;
	cprc.argsz  = (SZ)knl_strlen(arg);
	(void)tk_get_otm(&t0);
	pid = ts_cre_prc(PROG, &cprc);
	if ( pid <= 0 ) {
		Kfree(log);
		return -1;
	}
	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, RUN_TMO);
	(void)tk_get_otm(&t1);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		Kfree(log);
		return -1;
	}
	*p_ms = t1.lo - t0.lo;
	*p_js = bench_said(log, bench_log(&pos, log));
	Kfree(log);
	return psts.exitcd;
}

LOCAL void test_jit( void )
{
	UW	jit = 0, interp = 0;
	INT	jit_js = -1, interp_js = -1;

	if ( !have_prog ) KT_SKIP("no program");

	KT_ASSERT_EQ(run_bench("bench", &jit, &jit_js), 0);
	KT_ASSERT_EQ(run_bench("bench --jitless", &interp, &interp_js), 0);
	tm_printf((UB*)"  machine code %d ms (loops %d ms), interpreted %d ms (loops %d ms)\n",
		  (INT)jit, jit_js, (INT)interp, interp_js);
	KT_ASSERT(jit_js >= 0 && interp_js > 0);
	KT_ASSERT(jit_js * 2 < interp_js);
}

/*
 * Skia's raster in a window: tests/uprog/skiaprog.cc (/boot/SKIAPROG.ELF)
 * draws, shows and checks its pixels; the screen is taken as a picture
 * while its window is up (/boot/SKIA.PPM).
 */
#define SKREADY		"/tmp/SKIAPROG.RDY"

typedef struct {
	UW	stay;
	char	ready[60];
} SKARG;

LOCAL void test_skia( void )
{
	T_CPRC	cprc;
	T_PSTS	psts;
	T_FSTAT	st;
	SKARG	arg;
	INT	i;
	ID	pid;
	ER	er;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("no " SKPROG " (make BROWSER=1)");
	}
	(void)fs_unlink(SKREADY);
	knl_memset(&arg, 0, sizeof(arg));
	arg.stay = 2000;
	knl_strcpy(arg.ready, SKREADY);

	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = &arg;
	cprc.argsz  = sizeof(arg);
	pid = ts_cre_prc(SKPROG, &cprc);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;

	for ( i = 0; i < 1200 && fs_stat(SKREADY, &st) < EX_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 1200);
	if ( i < 1200 && kt_screen() ) {
		(void)kt_shot("/boot/SKIA.PPM");
	}
	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, RUN_TMO);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return;
	}
	tm_printf((UB*)"  exit code %d\n", psts.exitcd);
	KT_ASSERT_EQ(psts.exitcd, 0);
	(void)fs_unlink(SKREADY);
}

/* Whether 'name' is one of a list of names parted by ',', the list ending at end (a ' ' or the string's end) */
LOCAL BOOL v8_listed( CONST char *p, CONST char *name )
{
	INT	i;

	while ( *p != '\0' && *p != ' ' ) {
		for ( i = 0; name[i] != '\0' && p[i] == name[i]; i++ ) ;
		if ( name[i] == '\0' && ( p[i] == ',' || p[i] == '\0' || p[i] == ' ' ) ) return TRUE;
		while ( *p != '\0' && *p != ',' && *p != ' ' ) p++;
		if ( *p == ',' ) p++;
	}
	return FALSE;
}

/*
 * Which tests run: make ... KT_V8=<name>,<name> builds only those in; and
 * a word "ktv8=<name>,<name>" on the kernel's command line (QEMU's
 * -append) runs only those of them, so that one image is run in parts by
 * machines side by side
 */
LOCAL BOOL v8_want( CONST char *name )
{
	CONST char	*a = (CONST char *)knl_bootargs;
	INT		i;

#ifdef KT_V8
	if ( !v8_listed(KT_V8, name) ) return FALSE;
#endif
	for ( i = 0; a[i] != '\0'; i++ ) {
		if ( ( i == 0 || a[i - 1] == ' ' ) && a[i] == 'k' && a[i + 1] == 't' && a[i + 2] == 'v' && a[i + 3] == '8' && a[i + 4] == '=' ) return v8_listed(a + i + 5, name);
	}
	return TRUE;
}
#define V8_RUN(fn)	do { if ( v8_want(#fn) ) KT_RUN(fn); } while ( 0 )

EXPORT void ktest_v8( void )
{
	/* what an interrupted run left there would be read as this one's */
	(void)fs_unlink(BRREADY);
	(void)fs_unlink(BRSET);
	(void)fs_unlink(BRPROCS);
#if defined(KT_NET_USER) && defined(KT_SITE)
	KT_RUN(test_site);
	return;
#endif
	V8_RUN(test_present);
	V8_RUN(test_script);
	V8_RUN(test_jit);
	V8_RUN(test_skia);
	V8_RUN(test_browser);
	V8_RUN(test_blink);
	V8_RUN(test_blink_image);
	V8_RUN(test_blink_input);
	V8_RUN(test_blink_caret);
	V8_RUN(test_blink_ctrll);
	V8_RUN(test_blink_hwheel);
	V8_RUN(test_blink_barstep);
	V8_RUN(test_blink_hide);
	V8_RUN(test_blink_mem);
	V8_RUN(test_blink_keep);
	V8_RUN(test_blink_media);
	V8_RUN(test_blink_gpu);
	V8_RUN(test_blink_gpuproc);
	V8_RUN(test_blink_gsurf);
	V8_RUN(test_blink_gpulost);
	V8_RUN(test_blink_glproc);
	V8_RUN(test_blink_gltex);
	V8_RUN(test_blink_gpuwgpu);
	V8_RUN(test_blink_wasm);
	V8_RUN(test_blink_worker);
	V8_RUN(test_blink_iframe);
	V8_RUN(test_blink_api);
	V8_RUN(test_blink_storage);
	V8_RUN(test_blink_dialog);
	V8_RUN(test_blink_clip);
	V8_RUN(test_blink_cache);
	V8_RUN(test_blink_cachekeep);
	V8_RUN(test_blink_cachefull);
	V8_RUN(test_blink_csevict);
	V8_RUN(test_blink_csquota);
	V8_RUN(test_blink_csvolume);
	V8_RUN(test_blink_cspersist);
	V8_RUN(test_blink_cachecut);
	V8_RUN(test_blink_shared);
	V8_RUN(test_blink_file);
	V8_RUN(test_blink_codecs);
	V8_RUN(test_blink_print);
	V8_RUN(test_blink_drag);
	V8_RUN(test_blink_urldrag);
	V8_RUN(test_blink_session);
	V8_RUN(test_blink_sw);
	V8_RUN(test_blink_swidle);
	V8_RUN(test_blink_swframe);
	V8_RUN(test_blink_swredir);
	V8_RUN(test_blink_owl);
	V8_RUN(test_blink_glw);
	V8_RUN(test_blink_csp);
	V8_RUN(test_blink_hist);
	V8_RUN(test_blink_api2);
	V8_RUN(test_blink_fsa);
	V8_RUN(test_blink_devices);
	V8_RUN(test_blink_capture);
	V8_RUN(test_blink_serial);
	V8_RUN(test_blink_cookie);
	V8_RUN(test_blink_rtc);
	V8_RUN(test_blink_meet);
	V8_RUN(test_blink_share);
	V8_RUN(test_blink_share2);
	V8_RUN(test_blink_ext);
	V8_RUN(test_blink_storebusy);
	V8_RUN(test_blink_cookieshare);
	V8_RUN(test_blink_storeshare);
	V8_RUN(test_blink_subaddr);
	V8_RUN(test_blink_ubol);
	V8_RUN(test_blink_coi);
	V8_RUN(test_blink_api3);
	V8_RUN(test_blink_webgpu);
	V8_RUN(test_blink_windows);
	V8_RUN(test_blink_notify);
	V8_RUN(test_blink_push);
	V8_RUN(test_blink_sync);
	V8_RUN(test_blink_api4);
	V8_RUN(test_blink_api5);
	V8_RUN(test_blink_clipa);
	V8_RUN(test_blink_mpa);
	V8_RUN(test_blink_spa);
	V8_RUN(test_blink_mp);
	V8_RUN(test_blink_crashlog);
	V8_RUN(test_blink_mpnest);
	V8_RUN(test_blink_mpleave);
	V8_RUN(test_blink_mpnav);
	V8_RUN(test_blink_mpeme);
	V8_RUN(test_blink_cdmproc);
	V8_RUN(test_blink_cdmframe);
	V8_RUN(test_blink_mpck);
	V8_RUN(test_blink_mpsock);
	V8_RUN(test_blink_sbx);
	V8_RUN(test_blink_webtransport);
	V8_RUN(test_blink_mpkeep);
	V8_RUN(test_blink_mpstore);
	V8_RUN(test_blink_sbxobj);
	V8_RUN(test_blink_sbxgpu);
	V8_RUN(test_blink_vdecgpu);
	V8_RUN(test_blink_devprobe);
	V8_RUN(test_blink_ui);
	V8_RUN(test_blink_face);
	V8_RUN(test_blink_find);
	V8_RUN(test_blink_wv);
	V8_RUN(test_blink_av1);
	V8_RUN(test_blink_mseav1);
	V8_RUN(test_blink_pw);
	V8_RUN(test_blink_settings);
	V8_RUN(test_blink_clear);
	V8_RUN(test_blink_users);
	V8_RUN(test_blink_history);
	V8_RUN(test_blink_hist_many);
	V8_RUN(test_blink_hsts);
	V8_RUN(test_blink_dl);
	V8_RUN(test_blink_dlatt);
	V8_RUN(test_blink_dlmime);
	V8_RUN(test_blink_dlslow);
	V8_RUN(test_blink_autofill);
	V8_RUN(test_blink_pdf);
	V8_RUN(test_blink_mchunk);
	V8_RUN(test_blink_ai);
	V8_RUN(test_blink_pad);
	V8_RUN(test_blink_midi);
	V8_RUN(test_blink_iwa);
	V8_RUN(test_blink_aa);
	V8_RUN(test_blink_speech);
	V8_RUN(test_blink_webnn);
	V8_RUN(test_blink_wgw);
	V8_RUN(test_blink_glgpu);
	V8_RUN(test_blink_v3dfall);
	V8_RUN(test_blink_dir);
	V8_RUN(test_blink_storelog);
	V8_RUN(test_blink_mic);
	V8_RUN(test_blink_wam);
	V8_RUN(test_blink_cam);
	V8_RUN(test_blink_cam_mjpeg);
	V8_RUN(test_blink_spell);
	V8_RUN(test_blink_zone);
	V8_RUN(test_blink_webusb);
	V8_RUN(test_blink_webhid);
	V8_RUN(test_blink_webusb_iso);
	V8_RUN(test_blink_jit);
	V8_RUN(test_blink_socket);
	V8_RUN(test_blink_idb);
	V8_RUN(test_blink_audio);
	V8_RUN(test_blink_ipv6);
	V8_RUN(test_blink_menu);
	V8_RUN(test_blink_home);
	V8_RUN(test_blink_stuck);
	V8_RUN(test_blink_tool);
	V8_RUN(test_blink_frame);
	V8_RUN(test_desk);
	V8_RUN(test_https);
	V8_RUN(test_http3);
	V8_RUN(test_netswitch);
}
