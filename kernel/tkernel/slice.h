/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	slice.h
 *	The turns the tasks of one priority take (design 4.3.1): which tasks
 *	take them, and how long a turn is. The clock and the processors'
 *	part are in smp.c of the processor core.
 */

#ifndef _SLICE_
#define _SLICE_

/* The code of the desktop (linker script) */
IMPORT UB	__dt_text_start[], __dt_text_end[];

/* Whether t takes turns at all: a task of a process, or one of the desktop */
Inline BOOL slice_taker( TCB *t )
{
	UBINT	a = (UBINT)t->task;

	if ( t->owner > 0 && ( t->tskatr & TA_RNG3 ) >= TA_RNG2 ) {
		return TRUE;
	}
	return (BOOL)( a >= (UBINT)__dt_text_start && a < (UBINT)__dt_text_end );
}

/* t's turn (ms), 0 when it is not made to give way */
Inline UW slice_ms( TCB *t )
{
	BOOL	rt;

	if ( !slice_taker(t) ) {
		return 0;
	}
	rt = (BOOL)( ext_tskpri(t->priority) <= CNF_RT_PRI_LAST );
	if ( t->slice_set ) {
		return ( t->slicetime == 0 && !rt ) ? CNF_SLICE_MS : t->slicetime;
	}
	return rt ? 0 : CNF_SLICE_MS;
}

Inline UD slice_cyc( UW ms )
{
	return knl_cntfrq / 1000 * ms;
}

#endif /* _SLICE_ */
