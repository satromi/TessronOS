/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	cpu_lockup.h
 *	The lockup checks' part of the processor core (x86-64), taken in by
 *	kernel/tkernel/lockup.h
 */

#ifndef _SYSDEPEND_CPU_CORE_LOCKUP_
#define _SYSDEPEND_CPU_CORE_LOCKUP_

#include "cpu_task.h"
#include "cpu_ufault.h"
#include "sysdepend/x64/boot_ext.h"

/* What is kept of each processor is in its own data (T_PCPU.lk), so that only the processors found take memory */
#define LK_NPRC		knl_num_prc

/* The registers a report names, and where an exception's report is found */
#define LK_W_LINK	"rbp"
#define LK_W_STAT	"rflags"
#define LK_W_TOLD_WHERE	"kept under the band at the top"

#define LK_TELL_BACK	1		/* the desktop's loop come round again is said */

/* An NMI taken: TRUE when the lockup checks sent it to have this processor say where it is */
IMPORT BOOL	knl_lockup_nmi( T_EXCFRAME *f );

Inline T_LKCPU *knl_lk_of( INT i )
{
	return &knl_pcpu_of(i)->lk;
}

Inline T_PCPU *knl_lk_pcpu( INT i )
{
	return knl_pcpu_of(i);
}

/* The spin locks processor i holds (SPIN_HELD_N of them), NULL when it has no table */
Inline T_SPHELD *knl_lk_held( INT i )
{
	return ( i < knl_spin_held_n ) ? knl_spin_held_p[i] : NULL;
}

/* SGI_LOCKUP to processor i, and its end in the handler */
Inline void knl_lk_send( INT i )
{
	knl_send_ipi_one(i, SGI_LOCKUP);
}

Inline void knl_lk_eoi( UW iar )
{
	(void)iar;
	knl_apic_eoi();
}

/* Not taken: an NMI is sent. s is the urgent output's, as tm_urgent_begin answered, let go meanwhile */
IMPORT UINT	knl_lk_not_taken( INT i, T_LKCPU *c, UINT s );

/* Where an interrupt found the processor, from its frame (vector.S) */
Inline void knl_lk_note_frame( T_LKCPU *c, CONST UD *f )
{
	c->s_pc = f[FR_RIP];
	c->s_lr = f[FR_RBP];
	c->s_spsr = f[FR_RFLAGS];
	c->s_sp = f[FR_SP];
}

/* A task waiting for a semaphore: TRUE with the holder, when it is noted (knl_lockup_sem_held) */
IMPORT BOOL	knl_lk_say_sem( CONST char *pre, TCB *t, TCB **p_holder );

/* The USB manager's lock */
IMPORT void	knl_lk_say_more( CONST char *pre, UD now );

/* The record files are written at once, the machine being stopped */
Inline void knl_lk_stopped( CONST char *why )
{
	knl_bootlog_stopped(why);
}

/* The loop may come round again: the records written in 2 s */
Inline void knl_lk_loop_away( void )
{
	knl_bootlog_soon();
}

#endif /* _SYSDEPEND_CPU_CORE_LOCKUP_ */
