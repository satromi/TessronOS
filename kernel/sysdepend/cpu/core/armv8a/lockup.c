/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lockup.c (ARMv8-A / AArch64)
 *	Finding the machine stopped: the processor core's part of
 *	kernel/tkernel/lockup.c (design 4.7)
 *
 *	Each processor runs its own virtual timer (CNTV, PPI 27), which the
 *	kernel uses for nothing else, at LK_PERIOD_MS.
 */

#include <sys/machine.h>

#ifdef CPU_CORE_ARMV8A

#include "kernel.h"
#include "../../../sysdepend.h"
#include <tm/tmonitor.h>
#include <ts/lockup.h>
#include "tkernel/lockup.h"

#define LK_PERIOD_MS	500		/* the timer of each processor */

EXPORT T_LKCPU	knl_lk_cpu[LK_NPRC];

LOCAL UD	lk_period = 0;		/* counts of the timer period, 0 until the first processor sets it */

/* Where a task that is not running was stopped: its saved context, and its frames */
EXPORT void knl_lk_say_saved( CONST char *pre, TCB *t )
{
	UD	*ssp, *f;
	UBINT	lo, hi;

	hi = (UBINT)t->isstack;
	lo = hi - (UBINT)t->sstksz;
	ssp = (UD *)t->tskctxb.ssp;
	if ( (UBINT)ssp < lo || (UBINT)ssp + 80 + 208 > hi ) {
		return;
	}
	f = ssp + 10;				/* the callee registers, then the exception frame */
	tm_printf_urgent((UB *)"%s  at %lx lr %lx\n", pre, f[21], f[20]);
	knl_lk_say_frames(pre, (UBINT)f[19], lo, hi);
}

/* Where a frame says a processor was */
EXPORT void knl_lk_say_frame( INT me, CONST UD *f )
{
	tm_printf_urgent((UB *)" CPU%d was at pc %lx lr %lx sp %lx spsr %lx x29 %lx\n", me,
			 f[21], f[20], (UD)(UBINT)( f + 26 ), f[22], f[19]);
	if ( ( f[22] & 0xf ) != 0 ) {
		knl_lockup_say_frames(" ", (UBINT)f[19]);
	}
}

/* ------------------------------------------------------------------------ */
/*
 * The timer of each processor
 */
LOCAL void lk_arm_timer( void )
{
	Asm("msr cntv_tval_el0, %0" :: "r"(lk_period));
	Asm("msr cntv_ctl_el0, %0" :: "r"((UD)1));	/* enabled, not masked */
	Asm("isb");
}

LOCAL void lk_tick( UINT intno, UW iar )
{
	UD	now = lk_now();

	lk_arm_timer();				/* the line goes low with the new expiry */
	out_w(GICC_EOIR, iar);
	knl_lk_beat(now);
	knl_lk_look(now);
}

/* This processor's timer and its interrupts (each processor, knl_gic_cpu_init) */
EXPORT void knl_lockup_cpu_init( void )
{
	if ( knl_lk_frq == 0 ) {
		UD	f;

		Asm("mrs %0, cntfrq_el0" : "=r"(f));
		knl_lk_set_clock(( f != 0 ) ? f : 62500000);
		lk_period = lk_cyc(LK_PERIOD_MS);
	}
	EnableInt(SGI_LOCKUP, INTPRI_HIGHEST);
	EnableInt(VTIMER_INTNO, INTPRI_SYSTICK);
	lk_arm_timer();
}

/* The handlers (knl_smp_init_interrupt) */
EXPORT void knl_lockup_init_interrupt( void )
{
	knl_define_inthdr(VTIMER_INTNO, TA_HLNG, (FP)lk_tick);
	knl_define_inthdr(SGI_LOCKUP, TA_HLNG, (FP)knl_lk_sgi_handler);
}

EXPORT void knl_lockup_halted( void )
{
	INT	me = lk_me();

	if ( me >= 0 && me < LK_NPRC ) {
		LKC(me)->halted = TRUE;
	}
}

#endif /* CPU_CORE_ARMV8A */
