/*
 *----------------------------------------------------------------------
 *    micro T-Kernel 3.00.01
 *
 *    Copyright (C) 2006-2020 by Ken Sakamura.
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 *
 *    Released by TRON Forum(http://www.tron.org) at 2020/05/29.
 *
 *----------------------------------------------------------------------
 */

/*
 *	task.c
 *	Task Control
 */

#include "kernel.h"
#include "task.h"
#include "ready_queue.h"
#include "wait.h"
#include "check.h"

#include "../sysdepend/cpu_task.h"

/*
 * Task dispatch disable state
 */

/*
 * Task execution control 
 */

Noinit(EXPORT RDYQUE	knl_ready_queue);	/* Ready queue */

/*
 * Task control information
 */
Noinit(EXPORT TCB	knl_tcb_table[NUM_TSKID]);	/* Task control block */
Noinit(EXPORT QUEUE	knl_free_tcb);	/* FreeQue */

/*
 * TCB Initialization
 */
/*
 * Whether an address is in the unmapped pages below the stack of a task
 * (knl_vmap_stack): the task has run out of its stack. A stack from
 * Imalloc or a task's own buffer has no such pages.
 */
#define STK_PAGE	4096		/* the pages knl_vmap_stack maps */

EXPORT BOOL knl_stack_guard_hit( TCB *tcb, UBINT addr )
{
	UBINT	foot;

	if ( tcb == NULL || tcb->isstack == NULL ) {
		return FALSE;
	}
	foot = (UBINT)tcb->isstack - (UBINT)tcb->sstksz;
	if ( foot < (UBINT)VMAP_VA_BASE || foot >= (UBINT)VMAP_VA_BASE + CNF_VMAP_SIZE
	  || ( foot & ( STK_PAGE - 1 ) ) != 0 ) {
		return FALSE;
	}
	return (BOOL)( addr < foot && addr >= foot - ( (UBINT)TASK_STK_GUARD_PAGES * STK_PAGE ) );
}

EXPORT ER knl_task_initialize( void )
{
	INT	i;
	TCB	*tcb;
	ID	tskid;

	/* Get system information */
	if ( NUM_TSKID < 1 ) {
		return E_SYS;
	}

	/* Initialize task execution control information */
	knl_ctxtsk = knl_schedtsk = NULL;
	knl_ready_queue_initialize(&knl_ready_queue);
	knl_dispatch_disabled = DDS_ENABLE;

	/* Register all TCBs onto FreeQue */
	QueInit(&knl_free_tcb);
	for ( tcb = knl_tcb_table, i = 0; i < NUM_TSKID; tcb++, i++ ) {
		tskid = ID_TSK(i);
		tcb->tskid = tskid;
		tcb->state = TS_NONEXIST;
#if KLK_FINE_OBJ
		tcb->pri_next = NULL;
		tcb->pri_queued = FALSE;
#endif
#if USE_LEGACY_API && USE_RENDEZVOUS
		tcb->wrdvno = tskid;
#endif

		QueInsert(&tcb->tskque, &knl_free_tcb);
	}

	return E_OK;
}

/*
 * Prepare task execution.
 */
EXPORT void knl_make_dormant( TCB *tcb )
{
	/*
	 * The task has stopped running, and the stack it used is about to
	 * be handed back to the next run of it. A task that overran it
	 * wrote over whatever lay below, so name it here rather than let
	 * the damage turn up somewhere unrelated (kernel.h).
	 */
	if ( tcb->isstack != NULL && *TaskStackFoot(tcb) != TASK_STK_MAGIC ) {
		knl_stack_broken(tcb);
	}

	/* Initialize variables which should be reset at DORMANT state */
	tcb->state	= TS_DORMANT;
	tcb->priority	= tcb->bpriority = tcb->ipriority;
	tcb->sysmode	= tcb->isysmode;
	tcb->wupcnt	= 0;
	tcb->suscnt	= 0;
	tcb->svcown	= 0;
	tcb->svcdepth	= 0;
	tcb->svcin	= 0;
	tcb->svcdma	= 0;
	tcb->runcyc	= 0;
	tcb->slicetime	= 0;		/* the turn of its band until tk_chg_slt says otherwise */
	tcb->slice_set	= FALSE;
	tcb->slice_at	= 0;
#if CNF_STK_WATCH
	tcb->swn	= 0;		/* the next run starts on a new stack */
#endif


#if USE_DBGSPT && defined(USE_FUNC_TD_INF_TSK)
	tcb->stime	= 0;
	tcb->utime	= 0;
#endif

	tcb->wercd = NULL;

#if USE_MUTEX == 1
	tcb->mtxlist	= NULL;
#endif

	/*
	 * The frame it starts from is built when it is started
	 * (knl_dormant_context), not here: the stack of a task stopped
	 * where it stood is left as it was, the links of the calls it was
	 * stopped in (TCB obtake) among the frames at its top, for whoever
	 * stopped it to give back their holds (knl_ob_tsk_stopped).
	 */
	tcb->ctxdue = TRUE;
}

EXPORT void knl_dormant_context( TCB *tcb )
{
	if ( tcb->ctxdue ) {
		tcb->ctxdue = FALSE;
		knl_setup_context(tcb);
	}
}

/* ------------------------------------------------------------------------ */

/*
 * Set task to READY state.
 *	Update the task state and insert in the ready queue. If necessary, 
 *	update 'knl_schedtsk' and request to start task dispatcher. 
 */
EXPORT void knl_make_ready( TCB *tcb )
{
	KLK_SCHED_DI();
	tcb->state = TS_READY;
	knl_ready_queue_insert(&knl_ready_queue, tcb);
	knl_reschedule_lazy();
	KLK_UNSCHED();
}

/*
 * Set task to non-executable state.
 *	Delete the task from the ready queue.
 *	If the deleted task is 'knl_schedtsk', set 'knl_schedtsk' to the
 *	highest priority task in the ready queue. 
 *	'tcb' task must be READY.
 */
EXPORT void knl_make_non_ready( TCB *tcb )
{
	KLK_SCHED_DI();
	knl_ready_queue_delete(&knl_ready_queue, tcb);
	knl_reschedule_lazy();
	KLK_UNSCHED();
}

/*
 * Change task priority.
 */
EXPORT void knl_change_task_priority( TCB *tcb, INT priority )
{
	INT	oldpri;

	KLK_SCHED_DI();
#if KLK_FINE_OBJ && CNF_KLOCK_CHECK
	/* A task that waits is moved in its queue: the lock of the queue is held */
	if ( (tcb->state & TS_WAIT) != 0 && tcb->wspec->wlock != NULL ) {
		KLK_ASSERT((*tcb->wspec->wlock)(tcb), "a priority of a task that waits");
	}
#endif
	if ( tcb->state == TS_READY ) {
		/*
		 * When deleting a task from the ready queue, 
		 * a value in the 'priority' field in TCB is needed. 
		 * Therefore you need to delete the task from the
		 * ready queue before changing 'tcb->priority.'
		 */
		knl_ready_queue_delete(&knl_ready_queue, tcb);
		tcb->priority = (UB)priority;
		knl_ready_queue_insert(&knl_ready_queue, tcb);
		knl_reschedule_lazy();
	} else {
		oldpri = tcb->priority;
		tcb->priority = (UB)priority;

		/* If the hook routine at the task priority change is defined,
		   execute it */
		if ( (tcb->state & TS_WAIT) != 0 && tcb->wspec->chg_pri_hook) {
			(*tcb->wspec->chg_pri_hook)(tcb, oldpri);
		}
	}
	KLK_UNSCHED();
}

/*
 * Rotate ready queue.
 */
EXPORT void knl_rotate_ready_queue( INT priority )
{
	KLK_SCHED_DI();
	knl_ready_queue_rotate(&knl_ready_queue, priority);
	knl_reschedule_lazy();
	KLK_UNSCHED();
}

/*
 * Rotate the ready queue including the highest priority task.
 */
EXPORT void knl_rotate_ready_queue_run( void )
{
	KLK_SCHED_DI();
	if ( knl_schedtsk != NULL ) {
		knl_ready_queue_rotate(&knl_ready_queue,
				knl_ready_queue_top_priority(&knl_ready_queue));
		knl_reschedule_lazy();
	}
	KLK_UNSCHED();
}

/* ------------------------------------------------------------------------ */
/*
 *	Debug support function
 */
#if USE_DBGSPT

#ifdef USE_FUNC_TD_RDY_QUE
/*
 * Refer ready queue
 */
SYSCALL INT td_rdy_que( PRI pri, ID list[], INT nent )
{
	QUEUE	*q, *tskque;
	INT	n = 0;

	CHECK_PRI(pri);

	BEGIN_CRITICAL_SECTION;
	KLK_SCHED();
	tskque = &knl_ready_queue.tskque[int_priority(pri)];
	for ( q = tskque->next; q != tskque; q = q->next ) {
		if ( n++ < nent ) {
			*(list++) = ((TCB*)q)->tskid;
		}
	}
	KLK_UNSCHED();
	END_CRITICAL_SECTION;

	return n;
}
#endif /* USE_FUNC_TD_RDY_QUE */

#endif /* USE_DBGSPT */
