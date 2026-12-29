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
 *	The lockup checks' part of the processor core (ARMv8-A / AArch64),
 *	taken in by kernel/tkernel/lockup.h
 */

#ifndef _SYSDEPEND_CPU_CORE_LOCKUP_
#define _SYSDEPEND_CPU_CORE_LOCKUP_

#define LK_NPRC		CNF_MAX_PRCID

/* The registers a report names, and where an exception's report is found */
#define LK_W_LINK	"lr"
#define LK_W_STAT	"spsr"
#define LK_W_TOLD_WHERE	"told above"

#define LK_TELL_BACK	0		/* the desktop's loop come round again is not said */

/*
 * What is kept of each processor
 */
typedef struct {
	volatile UD	beat;		/* the counter at its last timer interrupt (0: not started) */
	volatile UD	beats;
	/* where the last interrupt found it */
	volatile UD	s_pc, s_lr, s_sp, s_spsr, s_at;
	volatile ID	s_tsk;
	/* the spin lock it waits for too long (lk_spin_stall) */
	T_SPLOCK * volatile w_lock;
	volatile UBINT	w_pc;
	volatile UD	w_since;
	UW		w_told;
	BOOL		reported;	/* told it stopped: until it beats again */
	UD		rep_at;
	volatile BOOL	dump_req;	/* SGI_LOCKUP: say where you are */
	volatile BOOL	dump_done;
	volatile BOOL	halted;		/* stopped by an exception in the kernel */
	volatile BOOL	in_hook;
	volatile BOOL	mute;		/* the tests: looks stopped */
} T_LKCPU;

IMPORT T_LKCPU	knl_lk_cpu[LK_NPRC];

Inline T_LKCPU *knl_lk_of( INT i )
{
	return &knl_lk_cpu[i];
}

Inline T_PCPU *knl_lk_pcpu( INT i )
{
	return &knl_pcpu_tbl[i];
}

/* The spin locks processor i holds (SPIN_HELD_N of them), NULL when it has no table */
Inline T_SPHELD *knl_lk_held( INT i )
{
	return ( i < SPIN_HELD_PRC ) ? knl_spin_held[i] : NULL;
}

/* SGI_LOCKUP to processor i, and its end in the handler */
Inline void knl_lk_send( INT i )
{
	knl_send_ipi(1U << i, SGI_LOCKUP);
}

Inline void knl_lk_eoi( UW iar )
{
	out_w(GICC_EOIR, iar);
}

/* Not taken: there is no other interrupt to send. s is the urgent output's, as tm_urgent_begin answered */
Inline UINT knl_lk_not_taken( INT i, T_LKCPU *c, UINT s )
{
	(void)i;
	(void)c;
	return s;
}

/* Where an interrupt found the processor, from its frame (vector.S) */
Inline void knl_lk_note_frame( T_LKCPU *c, CONST UD *f )
{
	c->s_pc = f[21];
	c->s_lr = f[20];
	c->s_spsr = f[22];
	c->s_sp = ( ( f[22] & 0xf ) == 0 ) ? f[23] : (UD)(UBINT)( f + 26 );
}

/* No semaphore's holder is noted, there is nothing more to say, and no record files to write */
Inline BOOL knl_lk_say_sem( CONST char *pre, TCB *t, TCB **p_holder )
{
	(void)pre;
	(void)t;
	(void)p_holder;
	return FALSE;
}

Inline void knl_lk_say_more( CONST char *pre, UD now )
{
	(void)pre;
	(void)now;
}

Inline void knl_lk_stopped( CONST char *why )
{
	(void)why;
}

Inline void knl_lk_loop_away( void )
{
}

#endif /* _SYSDEPEND_CPU_CORE_LOCKUP_ */
