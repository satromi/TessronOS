/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	cpu_cntl.c (ARMv8-A / AArch64)
 *	CPU control: task register access, kernel state variables.
 */

#include <sys/machine.h>

#ifdef CPU_CORE_ARMV8A

#include "kernel.h"
#include <tm/tmonitor.h>
#include "../../../sysdepend.h"
#include "cpu_task.h"
#include "sysman/pfalloc.h"
#include "sysman/space.h"
#include "../../../../tkernel/task.h"

EXPORT	UBINT	knl_dtb_addr = 0;		/* DTB physical address */
EXPORT	UW	knl_boot_el = 0;		/* exception level at entry (1 or 2) */
EXPORT	UD	knl_cntfrq = CNTFRQ_DEFAULT;	/* Generic Timer frequency */

/* ------------------------------------------------------------------------ */
/*
 * Privileged Access Never (sysdepend.h). The boot processor decides from
 * its ID register before any task is made, and each processor sets
 * itself up as it starts; the processors of a board are all of a kind.
 */
EXPORT	BOOL	knl_pan_on = FALSE;
EXPORT	UW	knl_pan_faults = 0;

EXPORT void knl_pan_setup( void )
{
	UD	mmfr1, sctlr;

	Asm("mrs %0, id_aa64mmfr1_el1" : "=r"(mmfr1));
	if ( ( ( mmfr1 >> ID_MMFR1_PAN_SHIFT ) & 0xf ) == 0 ) {
		return;				/* ARMv8.0: none, everything as before */
	}
	Asm("mrs %0, sctlr_el1" : "=r"(sctlr));
	sctlr &= ~(UD)SCTLR_SPAN;		/* every exception to EL1 sets PAN */
	Asm("msr sctlr_el1, %0" :: "r"(sctlr));
	Asm("isb");
	Asm("msr " PAN_SYSREG ", %0" :: "r"((UD)PSR_PAN) : "memory");
	knl_pan_on = TRUE;
}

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
 * stack: it runs none of its own code at EL1, but says so and ends.
 * tk_sta_tsk refuses such a task, so this is reached only if that
 * check is ever passed by.
 */
EXPORT void knl_task_no_ustack( INT stacd, void *exinf )
{
	TCB	*tcb = knl_self_ctxtsk();

	tm_printf((UB*)"\n!USTACK! task=%d of protection level %d has no user stack: it does not run\n",
		  ( tcb != NULL ) ? tcb->tskid : 0,
		  ( tcb != NULL ) ? (INT)( tcb->tskatr & TA_RNG3 ) >> 8 : 0);
	tk_ext_tsk();
}

#ifdef USE_KTEST
/* For the tests: the next EL0 task made finds no memory for its user stack */
EXPORT BOOL knl_ustack_refuse = FALSE;
#endif

/*
 * TCB system dependent part: EL0 tasks (TA_RNG2/3) get a user stack in the
 * system process space at creation and give it back at deletion. It stays
 * allocated across termination and restart of the task.
 */
EXPORT ER knl_tcb_sysdep_cre( TCB *tcb, CONST T_CTSK *pk_ctsk )
{
	tcb->tskctxb.ustk = NULL;
	tcb->tskctxb.usp = NULL;
	tcb->tskctxb.ustk_npages = 0;
	tcb->tskctxb.ttbr0 = knl_ttbr0_null;
	tcb->tskctxb.lx = 0;
	tcb->tskctxb.uframe = 0;

	if ( (tcb->tskatr & TA_RNG3) >= TA_RNG2 ) {
		UD	size = ( knl_ustack_size != 0 ) ? knl_ustack_size : CNF_USER_STKSZ;
		UD	npages = size >> PAGE_SHIFT;
#ifdef USE_KTEST
		if ( knl_ustack_refuse ) {
			knl_ustack_refuse = FALSE;
			return E_NOMEM;
		}
#endif
		tcb->tskctxb.ustk = knl_ustack_alloc(npages, &tcb->tskctxb.usp);
		if ( tcb->tskctxb.ustk == NULL ) {
			return E_NOMEM;
		}
		tcb->tskctxb.ustk_npages = npages;
		if ( knl_new_task_space != NULL ) {
			tcb->tskctxb.ttbr0 = knl_new_task_space->ttbr0;
		}
	}
	return E_OK;
}

/*
 * User stack size of the next EL0 task created. Process creation sets it
 * around tk_cre_tsk under the process mutex; 0 means the default.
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
 * A dormant task of a process to start with its stack pointer at sp
 * and its registers cleared, in place of what knl_setup_context gave
 * it: a Linux program finds argc where the stack pointer is and takes
 * nothing from the registers (peripheral_kernel/lx/lx_load.c).
 */
EXPORT ER knl_tsk_set_ustart( ID tskid, UD sp )
{
	TCB		*tcb;
	SStackFrame	*ssp;

	if ( tskid <= 0 || tskid > NUM_TSKID ) {
		return E_ID;
	}
	tcb = &knl_tcb_table[tskid - 1];
	if ( tcb->state != TS_DORMANT || tcb->tskctxb.ustk == NULL ) {
		return E_OBJ;
	}
	knl_dormant_context(tcb);	/* the frame it starts from, to change */
	ssp = (SStackFrame *)tcb->tskctxb.ssp;
	knl_memset(ssp->x19_28, 0, sizeof(ssp->x19_28));
	knl_memset(ssp->x, 0, sizeof(ssp->x));
	ssp->fp = 0;
	ssp->lr = 0;
	ssp->tpidr_el0 = 0;
	ssp->sp_el0 = sp;
	return E_OK;
}

/*
 * A task of a Linux program from now on (on) or not: its system calls
 * keep its callee-saved registers (vector.S), for knl_tsk_set_uframe.
 */
EXPORT ER knl_tsk_set_lx( ID tskid, BOOL on )
{
	if ( tskid <= 0 || tskid > NUM_TSKID ) {
		return E_ID;
	}
	knl_tcb_table[tskid - 1].tskctxb.lx = on ? 1 : 0;
	return E_OK;
}

/*
 * The calling task's x19-x28 as the entry of its system call kept them
 * (a task of a Linux program only: knl_tsk_set_lx)
 */
EXPORT void knl_tsk_ucallee_get( UD r[10] )
{
	knl_memcpy(r, knl_ctxtsk->tskctxb.ucallee, sizeof(knl_ctxtsk->tskctxb.ucallee));
}

/*
 * ... and those it goes on with when its system call returns: the exit
 * of the call (vector.S) loads them when bit 1 of CTXB.lx is set, and
 * clears it. For rt_sigreturn and execve.
 */
EXPORT void knl_tsk_ucallee_set( CONST UD r[10] )
{
	TCB	*me = knl_ctxtsk;

	if ( ( me->tskctxb.lx & 1 ) == 0 ) {
		return;
	}
	knl_memcpy(me->tskctxb.ucallee, r, sizeof(me->tskctxb.ucallee));
	me->tskctxb.lx |= 2;
}

/*
 * A dormant task of a process made to start where the calling task's
 * system call returns to: the registers of its frame and its x19-x28
 * (kept by the SVC entry, knl_tsk_set_lx), x0 the value given, its own
 * stack pointer and thread pointer, and the FP/SIMD registers as the
 * caller has them now (the kernel never touches them, so they are the
 * caller's own). The calls that start a copy of the caller: clone and fork.
 */
EXPORT ER knl_tsk_set_uframe( ID tskid, CONST T_EXCFRAME *f, UD x0, UD sp, UD tls )
{
	TCB		*tcb, *me = knl_ctxtsk;
	SStackFrame	*ssp;

	if ( tskid <= 0 || tskid > NUM_TSKID ) {
		return E_ID;
	}
	tcb = &knl_tcb_table[tskid - 1];
	if ( tcb->state != TS_DORMANT || tcb->tskctxb.ustk == NULL ) {
		return E_OBJ;
	}
	knl_dormant_context(tcb);	/* the frame it starts from, to change */
	ssp = (SStackFrame *)tcb->tskctxb.ssp;
	knl_memcpy(ssp->x, f->x, sizeof(ssp->x));
	knl_memcpy(ssp->x19_28, me->tskctxb.ucallee, sizeof(ssp->x19_28));
	ssp->x[0] = x0;
	ssp->fp = f->fp;
	ssp->lr = f->lr;
	ssp->elr = f->elr;
	ssp->spsr = f->spsr;
	ssp->sp_el0 = sp;
	ssp->tpidr_el0 = tls;
	tcb->tskctxb.lx = me->tskctxb.lx & 1;
	tcb->tskctxb.uframe = 1;
#if USE_FPU
	if ( ( tcb->tskatr & TA_FPU ) != 0 && ( me->tskatr & TA_FPU ) != 0 ) {
		FPUContext *fpu = (FPUContext *)( (UBINT)tcb->isstack & ~(UBINT)0xf ) - 1;

		Asm("stp q0, q1, [%0, #0]\n\tstp q2, q3, [%0, #32]\n\t"
		    "stp q4, q5, [%0, #64]\n\tstp q6, q7, [%0, #96]\n\t"
		    "stp q8, q9, [%0, #128]\n\tstp q10, q11, [%0, #160]\n\t"
		    "stp q12, q13, [%0, #192]\n\tstp q14, q15, [%0, #224]\n\t"
		    "stp q16, q17, [%0, #256]\n\tstp q18, q19, [%0, #288]\n\t"
		    "stp q20, q21, [%0, #320]\n\tstp q22, q23, [%0, #352]\n\t"
		    "stp q24, q25, [%0, #384]\n\tstp q26, q27, [%0, #416]\n\t"
		    "stp q28, q29, [%0, #448]\n\tstp q30, q31, [%0, #480]"
		    : : "r"(fpu->q) : "memory");
		Asm("mrs %0, fpsr" : "=r"(fpu->fpsr));
		Asm("mrs %0, fpcr" : "=r"(fpu->fpcr));
	}
#endif
	return E_OK;
}

/*
 * The calling task of a process given another space and the user stack
 * made in it (execve in the same process): the space installed on this
 * processor at once, with interrupts masked, so that the task returns
 * to the program of the new space; the dispatcher installs it wherever
 * the task runs from then on.
 */
EXPORT void knl_tsk_exec_space( UD ttbr0, void *ustk, UD npages, void *usp )
{
	TCB	*me = knl_ctxtsk;
	UINT	imask;

	DI(imask);
	me->tskctxb.ttbr0 = ttbr0;
	me->tskctxb.ustk = ustk;
	me->tskctxb.ustk_npages = npages;
	me->tskctxb.usp = usp;
	Asm("msr ttbr0_el1, %0; isb" :: "r"(ttbr0) : "memory");
	knl_pcpu()->cur_ttbr0 = ttbr0;
	EI(imask);
}

EXPORT ER knl_tcb_sysdep_del( TCB *tcb )
{
	/*
	 * A task of a process keeps its stack in that process's space. It
	 * goes back as the task goes, so that a process making and
	 * deleting tasks does not pile stacks up in its space; the task's
	 * space is still there, for its tasks go before it is taken down.
	 */
	if ( tcb->tskctxb.ttbr0 != knl_sysprc_ttbr0 ) {
		if ( tcb->tskctxb.ustk != NULL && tcb->tskctxb.ttbr0 != knl_ttbr0_null ) {
			knl_ustack_free_l0(tcb->tskctxb.ttbr0 & 0x0000FFFFFFFFFFFEULL,
					   tcb->tskctxb.ustk, tcb->tskctxb.ustk_npages);
		}
		tcb->tskctxb.ustk = NULL;
		tcb->tskctxb.usp = NULL;
		tcb->tskctxb.ustk_npages = 0;
		return E_OK;
	}
	if ( tcb->tskctxb.ustk != NULL ) {
		knl_ustack_free(tcb->tskctxb.ustk, tcb->tskctxb.ustk_npages);
		tcb->tskctxb.ustk = NULL;
		tcb->tskctxb.usp = NULL;
		tcb->tskctxb.ustk_npages = 0;
	}
	return E_OK;
}

/*
 * Low power: wait for an interrupt (called from the dispatcher idle loop
 * with IRQ masked; WFI still wakes on a pending interrupt).
 */
EXPORT void low_pow( void )
{
	Asm("wfi");
}

/*
 * Suspend: not supported yet, behaves like low_pow()
 */
EXPORT void off_pow( void )
{
	Asm("wfi");
}

/*
 * Set task register contents (tk_set_reg)
 *	The exception level and PAN of the saved PSTATE stay as the frame
 *	has them, whatever eit->spsr says: only the condition flags are
 *	taken from it, and the exception masks as well where the frame is
 *	one of EL1. A task that was at EL0 goes back to EL0t with
 *	interrupts enabled; no value given here takes a task to a higher
 *	level than it was at, or opens the way to the user pages.
 */
EXPORT void knl_set_reg( TCB *tcb, CONST T_REGS *regs, CONST T_EIT *eit, CONST T_CREGS *cregs )
{
	SStackFrame	*ssp;
	INT		i;

	ssp = tcb->tskctxb.ssp;

	if ( cregs != NULL ) {
		ssp = cregs->ssp;
		tcb->tskctxb.ssp = ssp;
	}

	if ( regs != NULL ) {
		for ( i = 0; i < 19; ++i ) {
			ssp->x[i] = (UD)regs->x[i];
		}
		for ( i = 19; i < 29; ++i ) {
			ssp->x19_28[i - 19] = (UD)regs->x[i];
		}
		ssp->fp = (UD)(UBINT)regs->fp;
		ssp->lr = (UD)(UBINT)regs->lr;
	}

	if ( eit != NULL ) {
		ssp->elr  = (UD)(UBINT)eit->pc;
		if ( ( ssp->spsr & PSR_M_MASK ) == PSR_M_EL0t ) {
			ssp->spsr = ( eit->spsr & PSR_NZCV ) | PSR_M_EL0t;
		} else {
			ssp->spsr = ( eit->spsr & ( PSR_NZCV | PSR_DAIF ) )
				  | ( ssp->spsr & ( PSR_M_MASK | PSR_PAN ) );
		}
	}
}

/*
 * Get task register contents (tk_get_reg)
 */
EXPORT void knl_get_reg( TCB *tcb, T_REGS *regs, T_EIT *eit, T_CREGS *cregs )
{
	SStackFrame	*ssp;
	INT		i;

	ssp = tcb->tskctxb.ssp;

	if ( regs != NULL ) {
		for ( i = 0; i < 19; ++i ) {
			regs->x[i] = (VD)ssp->x[i];
		}
		for ( i = 19; i < 29; ++i ) {
			regs->x[i] = (VD)ssp->x19_28[i - 19];
		}
		regs->fp = (void *)(UBINT)ssp->fp;
		regs->lr = (void *)(UBINT)ssp->lr;
	}

	if ( eit != NULL ) {
		eit->pc       = (void *)(UBINT)ssp->elr;
		eit->spsr     = ssp->spsr;
		eit->taskmode = 0;
	}

	if ( cregs != NULL ) {
		cregs->ssp = tcb->tskctxb.ssp;
	}
}

#if USE_FPU
#ifdef USE_FUNC_TK_SET_CPR
EXPORT ER knl_set_cpr( TCB *tcb, INT copno, CONST T_COPREGS *copregs )
{
	return E_NOSPT;		/* FP/SIMD context switching: later phase */
}
#endif
#ifdef USE_FUNC_TK_GET_CPR
EXPORT ER knl_get_cpr( TCB *tcb, INT copno, T_COPREGS *copregs )
{
	return E_NOSPT;
}
#endif
#endif /* USE_FPU */

#endif /* CPU_CORE_ARMV8A */
