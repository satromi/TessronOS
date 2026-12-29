/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	offlimit.c
 *	The time the machine going off has to finish in (knl_off_limit,
 *	ts/lockup.h; design 4.7)
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/lockup.h>
#include <ts/bootlog.h>
#include <ts/dlog.h>

#if USE_SHUTDOWN
/*
 * The machine going off is not left to what it waits for: a disk that no
 * longer answers, a lock never given back. A task above the others looks
 * at the time; past it, it says so and turns the machine off or starts it
 * again as asked, without the steps that remain. What was committed is in
 * the volumes' logs, and the next start puts it back as after a cut in the
 * power.
 */
/* kernel/sysdepend/x64/bootlog.c; weak: only the x64 kernel writes record files */
#pragma weak knl_bootlog_soon

LOCAL volatile UW	off_at = 0;
LOCAL volatile INT	off_fin = 0;
LOCAL BOOL		off_started = FALSE;
LOCAL ID		off_tid = 0;

LOCAL UW off_now( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return (UW)t.lo;
}

/*
 * The task sleeps until the time set, or for good while none is; a
 * change of it (knl_off_limit) wakes it to look again. The wake-up is
 * counted, so one made before it sleeps is not lost.
 */
LOCAL void off_task( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		UW	at = off_at;
		INT	left;

		if ( at == 0 ) {
			(void)tk_slp_tsk(TMO_FEVR);
			continue;
		}
		left = (INT)( at - off_now() );
		if ( left <= 0 ) break;
		(void)tk_slp_tsk(left);
	}
	DLOG(SYS, (UB *)"shutdown: NOT FINISHED IN TIME: %s without the steps that remain\n",
		  ( off_fin < 0 ) ? "starting again" : "turning off");
	if ( knl_bootlog_soon != NULL ) {
		knl_bootlog_soon();
		tk_dly_tsk(1000);
	}
	if ( off_fin < 0 ) {
		knl_restart_hw(off_fin);
	}
	/* the last steps of knl_tkernel_exit (sysinit.c), which is above this file */
	knl_timer_shutdown();
	knl_shutdown_hw();
	for ( ;; ) ;
}

EXPORT void knl_off_limit( UW ms, INT fin )
{
	off_fin = fin;
	if ( ms == 0 ) {
		off_at = 0;		/* the going off was cancelled */
		if ( off_started ) (void)tk_wup_tsk(off_tid);
		return;
	}
	off_at = off_now() + ms;
	if ( off_at == 0 ) off_at = 1;	/* 0 is "none" */
	if ( off_started ) {
		(void)tk_wup_tsk(off_tid);
	} else {
		T_CTSK	c;
		ID	t;

		knl_memset(&c, 0, sizeof(c));
		c.tskatr = TA_HLNG | TA_RNG0;
		c.task = (FP)off_task;
		c.itskpri = 2;
		c.stksz = 64 * 1024;
		t = tk_cre_tsk(&c);
		if ( t > 0 && tk_sta_tsk(t, 0) >= E_OK ) {
			off_tid = t;
			off_started = TRUE;
		}
	}
}
#else
EXPORT void knl_off_limit( UW ms, INT fin )
{
	(void)ms;
	(void)fin;
}
#endif /* USE_SHUTDOWN */
