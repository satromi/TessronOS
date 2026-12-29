/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	usertask.c
 *	Tasks of user mode: the copies to and from the user pages, and what
 *	is set of such a task between its creation and its start. What
 *	builds its first context is in cpu_cntl.c of the processor core.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tm/tmonitor.h>
#include "../sysdepend/sysdepend.h"
#include "cpu_task.h"
#include "task.h"

EXPORT void knl_ua_get( void *dst, CONST void *usrc, SZ len )
{
	BOOL	o = knl_ua_open();

	knl_memcpy(dst, usrc, len);
	knl_ua_close(o);
}

EXPORT void knl_ua_put( void *udst, CONST void *src, SZ len )
{
	BOOL	o = knl_ua_open();

	knl_memcpy(udst, src, len);
	knl_ua_close(o);
}

/*
 * The start a task of protection level 2/3 is given when it has no user
 * stack: it runs none of its own code in the kernel's mode, but says so
 * and ends. tk_sta_tsk refuses such a task, so this is reached only if
 * that check is ever passed by.
 */
EXPORT void knl_task_no_ustack( INT stacd, void *exinf )
{
	TCB	*tcb = knl_self_ctxtsk();

	tm_printf((UB*)"\n!USTACK! task=%d of protection level %d has no user stack: it does not run\n",
		  ( tcb != NULL ) ? tcb->tskid : 0,
		  ( tcb != NULL ) ? (INT)( tcb->tskatr & TA_RNG3 ) >> 8 : 0);
	tk_ext_tsk();
}

/*
 * User stack size of the next user task created. Process creation sets
 * it around tk_cre_tsk under the process mutex; 0 means the default.
 */
EXPORT UD knl_ustack_size = 0;

EXPORT void knl_set_ustack_size( UD size )
{
	knl_ustack_size = size;
}

/*
 * Install a process space on a dormant task. The context was built for
 * the system process when the task was created, so the value saved in
 * the task's frame is replaced here as well.
 */
EXPORT ER knl_tsk_set_space( ID tskid, UD ttbr0 )
{
	TCB	*tcb;

	if ( tskid <= 0 || tskid > NUM_TSKID ) {
		return E_ID;
	}
	tcb = &knl_tcb_table[tskid - 1];
	if ( tcb->state != TS_DORMANT ) {
		return E_OBJ;
	}
	tcb->tskctxb.ttbr0 = ttbr0;

	return E_OK;
}

/*
 * The top of the user stack a dormant task of a process was given
 * (knl_tcb_sysdep_cre), 0 for none.
 */
EXPORT UD knl_tsk_ustack_top( ID tskid )
{
	TCB	*tcb;

	if ( tskid <= 0 || tskid > NUM_TSKID ) {
		return 0;
	}
	tcb = &knl_tcb_table[tskid - 1];
	return ( tcb->state == TS_DORMANT ) ? (UD)(UBINT)tcb->tskctxb.usp : 0;
}

/*
 * Marks a task as a Linux program's from now on (on) or not (CTXB.lx
 * bit 0), for the entry and the return of its system calls (vector.S):
 * what is kept of its registers and the look at its signals
 */
EXPORT ER knl_tsk_set_lx( ID tskid, BOOL on )
{
	if ( tskid <= 0 || tskid > NUM_TSKID ) {
		return E_ID;
	}
	knl_tcb_table[tskid - 1].tskctxb.lx = on ? 1 : 0;
	return E_OK;
}
