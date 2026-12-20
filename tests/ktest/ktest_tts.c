/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_tts.c
 *	Speech synthesis (lib/libtts, design 6.5.9).
 *
 *	/boot/TTSPROG.ELF (tests/uprog/ttsprog.c, made with make TTS=1 or
 *	with the browser of Blink) makes a Japanese and an English sentence
 *	into samples, then speaks each on the sound device. While it speaks,
 *	what the mixer gives the hardware is looked at (knl_snd_tap): the
 *	speech is heard when it is far from silence. On the QEMU machine the
 *	hardware is the USB audio function behind the hub, as for ktest_snd.
 *	Without the program (built without TTS=1) the tests are skipped.
 *
 *	shared: two processes that speak Japanese at once share the
 *	dictionary inflated (the memory object both map): the memory the
 *	second takes is far less than the first's, and the object goes when
 *	the last of them ends.
 */

#include <sys/machine.h>
#include "kernel.h"
#include "ktest.h"
#include <ts/snd.h>
#include <ts/proc.h>
#include <ts/fs.h>
#include "sysman/pfalloc.h"

#define TTS_PROG	"/boot/TTSPROG.ELF"
#define TTS_TMO		600000		/* ms: the dictionary inflated under TCG */

IMPORT INT knl_snd_tap( H *dst, INT frames );
IMPORT INT knl_obmem_stat( UD *p_pages, UD *p_mapped, ID pid, UD *p_pid_pages );

LOCAL BOOL	have_prog;

LOCAL ID start( CONST char *mode )
{
	T_CPRC	cprc;
	SZ	n = 0;

	while ( mode[n] != '\0' ) n++;
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = (void *)mode;
	cprc.argsz  = n;
	return ts_cre_prc(TTS_PROG, &cprc);
}

/*
 * The program run to its end with the word: its exit code, or -1; the
 * loudest sample the mixer gave meanwhile in *peak
 */
LOCAL INT run( CONST char *mode, INT *peak )
{
	static H	t[1024 * 2];
	T_PSTS		psts;
	ID		pid;
	ER		er;
	INT		i, n, waited = 0;

	*peak = 0;
	pid = start(mode);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return -1;
	psts.exitcd = -1;
	for ( ;; ) {
		er = ts_wai_prc(pid, &psts, 20);
		if ( er != E_TMOUT ) break;
		n = knl_snd_tap(t, 960);
		for ( i = 0; i < n * 2; i++ ) {
			INT	v = ( t[i] < 0 ) ? -t[i] : t[i];

			if ( v > *peak ) *peak = v;
		}
		waited += 20;
		if ( waited >= TTS_TMO ) break;
	}
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return -1;
	}
	tm_printf((UB *)"  %s: exit %d, the loudest sample %d, %d ms\n", mode, (INT)psts.exitcd, *peak, waited);
	return psts.exitcd;
}

LOCAL void test_present( void )
{
	T_FSTAT	st;

	have_prog = fs_stat(TTS_PROG, &st) >= EX_OK;
	if ( !have_prog ) KT_SKIP("no " TTS_PROG " (make TTS=1)");
	tm_printf((UB *)"  %s: %d bytes\n", TTS_PROG, (INT)st.size);
}

/* Both voices make samples, and the voice is chosen by the text */
LOCAL void test_synth( void )
{
	INT	peak;

	if ( !have_prog ) KT_SKIP("no " TTS_PROG);
	KT_ASSERT_EQ(run("synth", &peak), 0);
}

LOCAL BOOL sound_there( void )
{
	ID	dd = tk_opn_dev((UB *)SND_DEVNM, TD_UPDATE);

	if ( dd <= 0 ) return FALSE;
	tk_cls_dev(dd, 0);
	return TRUE;
}

LOCAL void speak( CONST char *mode )
{
	INT	peak;

	if ( !have_prog ) KT_SKIP("no " TTS_PROG);
	if ( !sound_there() ) KT_SKIP("no sound device");
	KT_ASSERT_EQ(run(mode, &peak), 0);
	KT_ASSERT(peak > 1000);
}

/* A Japanese sentence heard (Open JTalk) */
LOCAL void test_speak_ja( void )	{ speak("ja"); }

/* An English sentence heard (Flite) */
LOCAL void test_speak_en( void )	{ speak("en"); }

/* Stopped while it sounds: the program idle at once, and the queue dropped */
LOCAL void test_stop( void )		{ speak("stop"); }

/* The console from pos on, searched for w for up to ms; a long log is read through, its tail kept */
LOCAL BOOL said_since( UD pos, CONST char *w, INT ms )
{
	static UB	buf[8192];
	INT		n = 0, k, wl = 0, t, i, j;

	while ( w[wl] != '\0' ) wl++;
	for ( t = 0; t <= ms; t += 100 ) {
		while ( ( k = tm_log_read(&pos, buf + n, (INT)sizeof(buf) - 1 - n) ) > 0 ) {
			n += k;
			for ( i = 0; i + wl <= n; i++ ) {
				for ( j = 0; j < wl && buf[i + j] == (UB)w[j]; j++ ) ;
				if ( j == wl ) return TRUE;
			}
			if ( n > wl ) {
				knl_memcpy(buf, buf + n - wl, wl);	/* a word cut at the end found next time */
				n = wl;
			}
		}
		tk_dly_tsk(100);
	}
	return FALSE;
}

LOCAL UD pages_mb( UD pages )
{
	return ( pages * PAGE_SIZE ) >> 20;
}

/*
 * Two processes that hold the Japanese voice ready at once: the second
 * maps the dictionary the first inflated, and takes far less memory
 */
LOCAL void test_shared( void )
{
	UB	tmp[256];
	UD	pos = 0, f0, f1, f2, pk0, pk1, pk2, pk3;
	ID	a, b;
	T_PSTS	psts;
	INT	t;

	if ( !have_prog ) KT_SKIP("no " TTS_PROG);
	while ( tm_log_read(&pos, tmp, (INT)sizeof(tmp)) > 0 ) ;	/* where the console is now */
	(void)knl_obmem_stat(&pk0, NULL, 0, NULL);
	f0 = knl_pf_free_count(-1);
	a = start("hold");
	KT_ASSERT(a > 0);
	if ( a <= 0 ) return;
	KT_ASSERT(said_since(pos, "ttsprog: hold ready", TTS_TMO));
	(void)knl_obmem_stat(&pk1, NULL, 0, NULL);
	f1 = knl_pf_free_count(-1);
	while ( tm_log_read(&pos, tmp, (INT)sizeof(tmp)) > 0 ) ;
	b = start("hold");
	KT_ASSERT(b > 0);
	if ( b > 0 ) {
		KT_ASSERT(said_since(pos, "ttsprog: hold ready", TTS_TMO));
	}
	(void)knl_obmem_stat(&pk2, NULL, 0, NULL);
	f2 = knl_pf_free_count(-1);
	tm_printf((UB *)"  free %d MB; first %d MB (shared %d MB), second %d MB (shared %d MB more)\n",
		  (INT)pages_mb(f0), (INT)pages_mb(f0 - f1), (INT)pages_mb(pk1 - pk0),
		  (INT)pages_mb(f1 - f2), (INT)pages_mb(pk2 - pk1));
	/* the dictionary, 103 MB of it, once: the second process takes its program and its own heap */
	KT_ASSERT(pages_mb(pk1 - pk0) >= 100);
	KT_ASSERT(pk2 >= pk1 && pages_mb(pk2 - pk1) < 2);	/* no second copy */
	KT_ASSERT(f1 - f2 + ( 80ULL << 20 ) / PAGE_SIZE < f0 - f1);
	(void)ts_ter_prc(a, TS_ABORT_TERM);
	(void)ts_wai_prc(a, &psts, 10000);
	if ( b > 0 ) {
		(void)ts_ter_prc(b, TS_ABORT_TERM);
		(void)ts_wai_prc(b, &psts, 10000);
	}
	/* the last that mapped it gone, the dictionary goes with it */
	for ( t = 0; t < 50; t++ ) {
		(void)knl_obmem_stat(&pk3, NULL, 0, NULL);
		if ( pk3 < pk0 + ( 1ULL << 20 ) / PAGE_SIZE ) break;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  after both: shared %d MB, free %d MB\n", (INT)pages_mb(pk3 > pk0 ? pk3 - pk0 : 0),
		  (INT)pages_mb(knl_pf_free_count(-1)));
	KT_ASSERT(pk3 < pk0 + ( 1ULL << 20 ) / PAGE_SIZE);
}

EXPORT void ktest_tts( void )
{
	KT_RUN(test_present);
	KT_RUN(test_synth);
	KT_RUN(test_speak_ja);
	KT_RUN(test_speak_en);
	KT_RUN(test_stop);
	KT_RUN(test_shared);
}
