/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lockup.c (x86-64)
 *	Finding the machine stopped: the processor core's part of
 *	kernel/tkernel/lockup.c (design 4.7)
 *
 *	Each processor sets its Local APIC timer to go off every
 *	LK_PERIOD_MS as well (apic.c, which runs the system timer of PRC 1 on
 *	the same timer). A processor that does not take SGI_LOCKUP is sent
 *	an NMI, which it takes with its interrupts masked, and says from
 *	there where it stands. There is no hardware watchdog yet on a PC:
 *	the TCO timer of the chipset is for later.
 *
 *	The checks begin when the start-up is done (knl_lockup_arm). Before
 *	that, the same interrupts keep the start-up's watch on the screen
 *	(knl_fbcon_watch): a step that stands five seconds is named at the
 *	foot of the screen with how long it has stood and how many
 *	processors still take this interrupt.
 */

#include <sys/machine.h>

#ifdef CPU_CORE_X86_64

#include "kernel.h"
#include "../../../sysdepend.h"
#include "../../cpu_ext.h"
#include "../../../../tkernel/task.h"
#include <tm/tmonitor.h>
#include <ts/lockup.h>
#include "tkernel/lockup.h"

#define LK_PERIOD_MS	500		/* the timer of each processor */

LOCAL UD	lk_period = 0;		/* counts of the timer period, 0 until the first processor sets it */

/* The counter these checks read, for others that note when something began (usbman.c) */
EXPORT UD knl_lockup_now( void )
{
	return lk_now();
}

/* Where a task that is not running was stopped: its saved context, and its frames */
EXPORT void knl_lk_say_saved( CONST char *pre, TCB *t )
{
	UD	*ssp, *f;
	UBINT	lo, hi;

	hi = (UBINT)t->isstack;
	lo = hi - (UBINT)t->sstksz;
	ssp = (UD *)t->tskctxb.ssp;
	if ( (UBINT)ssp < lo || (UBINT)ssp + SSF_EXC_SIZE > hi ) {
		return;
	}
	f = ssp;				/* the frame (T_EXCFRAME) */
	tm_printf_urgent((UB *)"%s  at %lx rbp %lx\n", pre, f[FR_RIP], f[FR_RBP]);
	if ( ( f[FR_CS] & SEL_RPL3 ) == 0 ) {
		knl_lk_say_frames(pre, (UBINT)f[FR_RBP], lo, hi);
	}
}

/*
 * Semaphores used as locks (a count of one), whose holder is noted as
 * they are taken and given back (knl_lockup_sem_held): a task waiting
 * for one is followed to the holder as for a mutex
 */
#define LK_SEMS		16

LOCAL struct {
	volatile ID	sem;		/* 0: a free slot */
	volatile ID	tsk;		/* the holder, 0 none */
	volatile UD	at;		/* since */
} lk_sem[LK_SEMS];

EXPORT void knl_lockup_sem_held( ID semid, BOOL held )
{
	INT	i, free = -1;

	for ( i = 0; i < LK_SEMS; i++ ) {
		if ( lk_sem[i].sem == semid ) break;
		if ( lk_sem[i].sem == 0 && free < 0 ) free = i;
	}
	if ( i == LK_SEMS ) {
		ID	none = 0;

		if ( !held || free < 0 ) return;
		if ( !__atomic_compare_exchange_n(&lk_sem[free].sem, &none, semid, FALSE,
						  __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) ) {
			return;			/* taken meanwhile: this one is not noted */
		}
		i = free;
	}
	if ( held ) {
		lk_sem[i].at = lk_now();
		lk_sem[i].tsk = tk_get_tid();
	} else {
		lk_sem[i].tsk = 0;
	}
}

LOCAL INT lk_sem_slot( ID semid )
{
	INT	i;

	for ( i = 0; i < LK_SEMS; i++ ) {
		if ( lk_sem[i].sem == semid ) return i;
	}
	return -1;
}

EXPORT BOOL knl_lk_say_sem( CONST char *pre, TCB *t, TCB **p_holder )
{
	INT	k;
	ID	h;

	if ( t->wspec->tskwait != TTW_SEM ) {
		return FALSE;
	}
	k = lk_sem_slot(t->wid);
	h = ( k >= 0 ) ? lk_sem[k].tsk : 0;
	if ( k < 0 ) {
		tm_printf_urgent((UB *)"%s  task %d waits for semaphore %d, not one whose holder is noted\n",
				 pre, t->tskid, t->wid);
		return FALSE;
	}
	if ( h <= 0 || !CHK_TSKID(h) ) {
		tm_printf_urgent((UB *)"%s  task %d waits for semaphore %d, noted as free\n", pre,
				 t->tskid, t->wid);
		return FALSE;
	}
	*p_holder = get_tcb(h);
	tm_printf_urgent((UB *)"%s  task %d waits for semaphore %d, held by task %d for %d ms\n", pre,
			 t->tskid, t->wid, h, lk_ago(lk_now(), lk_sem[k].at));
	return TRUE;
}

/* The USB manager's lock (device/usb/usbman.c): who holds it, and since when; weak: a build without the USB has none */
IMPORT volatile ID	knl_usb_lock_tsk __attribute__((weak));
IMPORT volatile UD	knl_usb_lock_at __attribute__((weak));

EXPORT void knl_lk_say_more( CONST char *pre, UD now )
{
	ID	t;

	if ( &knl_usb_lock_tsk == NULL || &knl_usb_lock_at == NULL ) {
		return;
	}
	t = knl_usb_lock_tsk;
	if ( t > 0 ) {
		tm_printf_urgent((UB *)"%sthe USB manager's lock is held by task %d, for %d ms\n", pre, t,
				 lk_ago(now, knl_usb_lock_at));
		if ( CHK_TSKID(t) ) {
			knl_lk_say_waiting_task(pre, get_tcb(t));
		}
	} else {
		tm_printf_urgent((UB *)"%sthe USB manager's lock is free\n", pre);
	}
}

/* Where a frame says a processor was */
EXPORT void knl_lk_say_frame( INT me, CONST UD *f )
{
	tm_printf_urgent((UB *)" CPU%d was at pc %lx sp %lx rflags %lx rbp %lx%s\n", me,
			 f[FR_RIP], f[FR_SP], f[FR_RFLAGS], f[FR_RBP],
			 ( f[FR_CS] & SEL_RPL3 ) ? " (user mode)" : "");
	if ( ( f[FR_CS] & SEL_RPL3 ) == 0 ) {
		knl_lockup_say_frames(" ", (UBINT)f[FR_RBP]);
	}
}

/* SGI_LOCKUP not taken: an NMI is taken all the same */
EXPORT UINT knl_lk_not_taken( INT i, T_LKCPU *c, UINT s )
{
	UD	t0;

	tm_urgent_end(s);
	c->nmi_done = FALSE;
	c->nmi_req = TRUE;
	knl_apic_send(knl_pcpu_of(i)->apic_id, 0, APIC_DM_NMI);
	t0 = lk_now();
	while ( !c->nmi_done && lk_now() - t0 < lk_cyc(LK_SGI_MS) ) {
		;
	}
	s = tm_urgent_begin();
	if ( !c->nmi_done ) {
		c->nmi_req = FALSE;
		tm_printf_urgent((UB *)" CPU%d did not take an NMI either: it is stalled\n", i);
	}
	return s;
}

/* NMI (exc_hdl.c): where this processor is, asked of one that did not take SGI_LOCKUP */
EXPORT BOOL knl_lockup_nmi( T_EXCFRAME *f )
{
	INT	me = lk_me();
	T_LKCPU	*c;

	if ( me < 0 || me >= LK_NPRC || !LKC(me)->nmi_req ) {
		return FALSE;
	}
	c = LKC(me);
	c->nmi_req = FALSE;
	{
		UINT	s = tm_urgent_begin();

		tm_printf_urgent((UB *)" CPU%d took the NMI sent to it: its interrupts were masked\n", me);
		knl_lk_say_frame(me, (CONST UD *)f);
		knl_lockup_say_task(" ", knl_pcpu()->ctxtsk);
		tm_urgent_end(s);
	}
	c->nmi_done = TRUE;
	return TRUE;
}

/* ------------------------------------------------------------------------ */
/*
 * The timer of each processor
 */
LOCAL void lk_arm_timer( void )
{
	knl_apic_lk_arm(lk_period);
}

/*
 * The start-up's watch on the screen (fbcon.c), checked before the
 * checks above are armed as well: the processors online, those of them
 * whose timer's interrupt came within the last second, and the first
 * that did not: whether an exception stopped it or how long it has
 * taken no timer's interrupt, and where it was last seen (the
 * instruction and the task, from its last timer's interrupt or from the
 * interrupt it stopped in), with how many more there are like it
 */
LOCAL void lk_startup_watch( INT me, UD now )
{
	INT	i, online = 0, ticking = 0, nquiet = 0, q = -1;
	UB	quiet[96];

	for ( i = 0; i < knl_num_prc && i < LK_NPRC; i++ ) {
		UD	beat = LKC(i)->beat;

		if ( knl_pcpu_of(i)->state != PC_ONLINE ) {
			continue;
		}
		online++;
		if ( beat != 0 && beat <= now && now - beat < knl_lk_frq ) {
			ticking++;
		} else {
			if ( q < 0 ) q = i;
			nquiet++;
		}
	}
	quiet[0] = '\0';
	if ( q >= 0 ) {
		T_LKCPU	*c = LKC(q);
		UD	beat = c->beat;
		INT	n;

		if ( c->halted ) {
			n = tm_sprintf(quiet, (CONST UB *)"CPU%d stopped by an exception", q);
			if ( c->s_at != 0 ) {
				n += tm_sprintf(quiet + n, (CONST UB *)", last at %lx task %d", c->s_pc, c->s_tsk);
			}
		} else if ( beat == 0 ) {
			n = tm_sprintf(quiet, (CONST UB *)"CPU%d has not ticked", q);
		} else if ( beat > now ) {
			/* its counter ahead of this processor's: the two are not in step */
			n = tm_sprintf(quiet, (CONST UB *)"CPU%d's counter %ld ms ahead of CPU%d's", q,
				       (D)lk_ms(beat - now), me);
		} else {
			n = tm_sprintf(quiet, (CONST UB *)"CPU%d silent %ld s, last at %lx task %d", q,
				       (D)( ( now - beat ) / knl_lk_frq ), c->s_pc, c->s_tsk);
		}
		if ( nquiet > 1 ) {
			(void)tm_sprintf(quiet + n, (CONST UB *)" (+%d)", nquiet - 1);
		}
	}
	knl_fbcon_watch(now, knl_lk_frq, me, ticking, online, quiet);
}

/* The task that writes the record files told of a stop marked: none in a build without them */
IMPORT void	knl_bootlog_kick( void ) __attribute__((weak));	/* kernel/sysdepend/x64/bootlog.c */

/* From the Local APIC timer's interrupt (apic.c), which ends the interrupt itself */
LOCAL void lk_tick( void )
{
	UD	now = lk_now();

	lk_arm_timer();
	if ( knl_bootlog_kick != NULL ) {
		knl_bootlog_kick();	/* a stop marked where nothing could be called (bootlog.c) */
	}
	knl_lk_beat(now);
	lk_startup_watch(lk_me(), now);
	knl_lk_look(now);
}

/* This processor's part of the timer (each processor, after its Local APIC is set up) */
EXPORT void knl_lockup_cpu_init( void )
{
	if ( knl_lk_frq == 0 ) {
		knl_lk_set_clock(( knl_cntfrq != 0 ) ? knl_cntfrq : 1000000000);
		lk_period = lk_cyc(LK_PERIOD_MS);
	}
	knl_apic_lk_hook = lk_tick;
	lk_arm_timer();
}

/* The handlers (knl_smp_init_interrupt) */
EXPORT void knl_lockup_init_interrupt( void )
{
	knl_define_inthdr(INTVEC_IPI(SGI_LOCKUP), TA_HLNG, (FP)knl_lk_sgi_handler);
}

/*
 * This processor stops (exc_hdl.c). Stopped inside an interrupt, where
 * that interrupt found it is kept as the last place it was seen, for the
 * start-up's watch and the lockup reports.
 */
EXPORT void knl_lockup_halted( void )
{
	INT	me = lk_me();
	T_PCPU	*p = knl_pcpu();
	T_LKCPU	*c;

	if ( me < 0 || me >= LK_NPRC ) {
		return;
	}
	c = LKC(me);
	if ( p->taskindp == 1 ) {
		knl_lk_note_frame(c, *(UD **)( (UB *)p->irq_stack - 16 ));
		c->s_tsk = ( p->ctxtsk != NULL ) ? p->ctxtsk->tskid : 0;
		c->s_at = lk_now();
	}
	c->halted = TRUE;
}

#endif /* CPU_CORE_X86_64 */
