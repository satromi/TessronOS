/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lockup.h
 *	Finding the machine stopped (design 4.7): between the checks
 *	(lockup.c) and what of them depends on the processor core
 *	(lockup.c and cpu_lockup.h of the core). The calls of the rest of
 *	the system are in include/ts/lockup.h.
 */

#ifndef _LOCKUP_
#define _LOCKUP_

#define LK_SGI_MS	500		/* a processor sent SGI_LOCKUP (or the like) has this long to answer */

IMPORT UD	knl_lk_frq;		/* counts a second, 0 until the first processor sets it */

Inline UD lk_now( void )
{
	return ReadSysCounterSync();
}

Inline UW lk_ms( UD cycles )
{
	return ( knl_lk_frq != 0 ) ? (UW)( cycles * 1000 / knl_lk_frq ) : 0;
}

/*
 * How long ago t was. Another processor may write t after now was
 * read, putting it a little after now: that is no time ago, not the
 * whole range of the counter.
 */
Inline UW lk_ago( UD now, UD t )
{
	return ( now > t ) ? lk_ms(now - t) : 0;
}

Inline UD lk_cyc( UW ms )
{
	return knl_lk_frq * ms / 1000;
}

Inline INT lk_me( void )
{
	return knl_pcpu()->prcid - 1;
}

/* Said by both: the frames from fp on within [lo, hi), a task with where it waits */
IMPORT void knl_lk_say_frames( CONST char *pre, UBINT fp, UBINT lo, UBINT hi );
IMPORT void knl_lk_say_waiting_task( CONST char *pre, TCB *t );

/* From the core's timer interrupt: the processor marked alive, then the checks */
IMPORT void knl_lk_beat( UD now );
IMPORT void knl_lk_look( UD now );
IMPORT void knl_lk_set_clock( UD frq );

/* The handler of SGI_LOCKUP */
IMPORT void knl_lk_sgi_handler( UINT intno, UW iar );

/*
 * The core's: where a task that is not running was stopped, from its
 * saved context, and where the frame of an interrupt says processor me
 * was, both with the frames
 */
IMPORT void knl_lk_say_saved( CONST char *pre, TCB *t );
IMPORT void knl_lk_say_frame( INT me, CONST UD *f );

/*
 * T_LKCPU, what is kept of each processor (LK_NPRC of them at most),
 * and the rest of the core's part
 */
#include "cpu_lockup.h"

#define LKC(i)		knl_lk_of(i)

#endif /* _LOCKUP_ */
