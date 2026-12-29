/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lockup.c
 *	Finding the machine stopped, and the watchdog (design 4.7,
 *	include/ts/lockup.h)
 *
 *	Each processor has a timer interrupt of its own at LK_PERIOD_MS
 *	(lockup.c of the processor core). It marks the processor alive,
 *	notes where the interrupt found it, and looks at the others: one
 *	that has taken no such interrupt for LK_STOP_MS has had its
 *	interrupts masked that long, or is stalled on an access that does
 *	not complete. What is known of it goes to the console at once
 *	(tm_printf_urgent): its task, where it was last seen, the spin
 *	locks it holds or waits for, the kernel lock. It is then sent an
 *	interrupt of its own (SGI_LOCKUP); a processor that takes it says
 *	where it is itself, and one that does not take it is said not to
 *	(on a processor core with an interrupt that is never masked, that
 *	one is sent next).
 *
 *	A processor that waits LK_STOP_MS for a spin lock says so as it
 *	waits (spinlock.c calls lk_spin_stall), naming the processor that
 *	holds the lock and where that one took it. The kernel lock held as
 *	long by one taking, a circle of tasks waiting for each other's
 *	mutexes, and the desktop's loop not coming back for LK_SILENT_S are
 *	told as well, the last with where the desktop's task waits.
 *
 *	The hardware watchdog (the board's, kernel/sysdepend/rpi/wdog.c) is
 *	fed from these interrupts, on a board that has one. Once a
 *	processor stopped, the kernel lock held too long, a processor
 *	stopped by an exception or the desktop's kicks stopped has stood
 *	for the time set (knl_wdog_set), it is no longer fed, and resets
 *	the machine a few seconds later. When every processor stops, nobody
 *	feeds it, and the machine is reset without a word.
 *
 *	Nothing here takes a lock: what is read of the other processors and
 *	of the tasks may be changing as it is read, and is said as it was
 *	found. The checking itself is done by one processor at a time.
 *
 *	What depends on the processor core is in its lockup.c and
 *	cpu_lockup.h: the timer, the registers of a frame, the interrupts
 *	sent to another processor, the data of each processor.
 */

#include <sys/machine.h>
#include <ts/dlog.h>
#include "kernel.h"
#include "task.h"
#include "mutex.h"
#include <tm/tmonitor.h>
#include <ts/lockup.h>
#include "../sysdepend/cpu/lockup_ext.h"
#include <ts/proc.h>
#include "lockup.h"

#define LK_STOP_MS	5000		/* no interrupt, a spin lock, the kernel lock: this long is stopped */
#define LK_SCAN_CHUNK	2048		/* tasks looked at for circles of mutex waits, a check at a time */
#define LK_HW_MS	10000		/* the hardware watchdog, from its last feed to the reset */
#define LK_SPIN_AGAIN	6		/* a waiter for a spin lock says it again every this many periods */

#define NPRC		LK_NPRC
#define LKB(i)		( LKC(i)->beats )

/* The board's watchdog: none unless the board has one (kernel/sysdepend/rpi/wdog.c) */
WEAK_FUNC EXPORT BOOL knl_wdog_hw_feed( UW ms )
{
	return FALSE;
}

WEAK_FUNC EXPORT void knl_wdog_hw_stop( void )
{
}

/* ------------------------------------------------------------------------ */
/*
 * What is kept of the machine as a whole; of each processor: T_LKCPU
 */
LOCAL T_LKSTAT	lk_stat;

EXPORT UD	knl_lk_frq = 0;		/* counts a second */
LOCAL UD	lk_stop;		/* counts of LK_STOP_MS (or the tests') */
LOCAL UD	lk_kick_lim, lk_silent_lim;
LOCAL volatile BOOL	lk_armed = FALSE;
LOCAL volatile UW	lk_busy = 0;	/* the processor checking (PRC ID), 0 none */

/* the kernel lock */
LOCAL UD	lk_kl_count = 0;	/* the taking last seen */
LOCAL BOOL	lk_kl_told = FALSE;

/* the watchdog */
LOCAL volatile INT	lk_reset_s = LK_RESET_S_DEFAULT;
LOCAL BOOL	lk_hw_on = FALSE;	/* the hardware watchdog running */
LOCAL BOOL	lk_hw_told = FALSE;
LOCAL UD	lk_fail_at = 0;		/* something has stood since (0: nothing) */
LOCAL BOOL	lk_starve_told = FALSE;

/* the kicks and the watched loop */
LOCAL volatile UD	lk_kick_at = 0;	/* 0: nobody kicks */
LOCAL volatile ID	lk_kick_tsk = 0;
LOCAL volatile ID	lk_watch_tsk = 0;
LOCAL volatile UD	lk_alive_at = 0;
LOCAL volatile BOOL	lk_watch_idle = FALSE;	/* the watched task waits for input */
LOCAL BOOL	lk_silent_told = FALSE;
LOCAL void	lk_check_loops( UD now );
LOCAL UD	lk_silent_from = 0;	/* when the loop told of had last come round */

/* the circles of waits already told */
#define LK_CIRCLES	8
LOCAL ID	lk_circle[LK_CIRCLES];	/* told, and found in the last round over the tasks */
LOCAL ID	lk_prev[LK_CIRCLES];	/* found in the last round and not told yet, with their waits */
LOCAL UW	lk_prev_sig[LK_CIRCLES];
LOCAL ID	lk_found[LK_CIRCLES];	/* found so far in this one, with their waits, and whether told */
LOCAL UW	lk_found_sig[LK_CIRCLES];
LOCAL BOOL	lk_found_told[LK_CIRCLES];
LOCAL INT	lk_nfound = 0;
LOCAL INT	lk_scan_pos = 0;

LOCAL TCB *lk_tcb_ok( TCB *t )
{
	if ( t == NULL || t < &knl_tcb_table[0] || t >= &knl_tcb_table[NUM_TSKID]
	  || ( (UBINT)t - (UBINT)&knl_tcb_table[0] ) % sizeof(TCB) != 0 ) {
		return NULL;
	}
	return t;
}

/* ------------------------------------------------------------------------ */
/*
 * What is said
 */

/* A task: its number, where it starts, and its process */
LOCAL void lk_say_task( CONST char *pre, TCB *t )
{
	UB	file[TS_FLT_FILE + 1];

	t = lk_tcb_ok(t);
	if ( t == NULL ) {
		tm_printf_urgent((UB *)"%sno task (idle)\n", pre);
		return;
	}
	file[0] = 0;
	if ( t->owner > 0 ) {
		(void)knl_prc_file_peek(t->owner, file, sizeof(file));
	}
	tm_printf_urgent((UB *)"%stask %d entry %lx pri %d state %d process %d %s\n", pre,
			 t->tskid, (UD)(UBINT)t->task, t->priority, t->state, t->owner,
			 ( file[0] != 0 ) ? (char *)file : ( t->owner > 0 ? "?" : "(kernel)" ));
}

/*
 * The frames from fp on, each the place it returns to. A frame is
 * followed only while it is in [lo, hi), aligned, and further up than
 * the last one.
 */
EXPORT void knl_lk_say_frames( CONST char *pre, UBINT fp, UBINT lo, UBINT hi )
{
	INT	i;
	UBINT	next;

	for ( i = 0; i < 10; i++ ) {
		if ( fp == 0 || fp < lo || fp + 16 > hi || ( fp & 0xf ) != 0 ) {
			break;
		}
		if ( ((UD *)fp)[1] == 0 ) {
			break;			/* the first frame of the task or the handler */
		}
		tm_printf_urgent((UB *)"%s  called from %lx\n", pre, ((UD *)fp)[1]);
		next = (UBINT)((UD *)fp)[0];
		if ( next <= fp ) {
			break;
		}
		fp = next;
	}
}

/* A frame is followed within 64KB steps of the last */
LOCAL void lk_say_own_frames( CONST char *pre, UBINT fp )
{
	knl_lk_say_frames(pre, fp, ( fp > 0x10000 ) ? fp - 0x10 : 0, fp + 0x10000);
}

/* Where a task that is not running was stopped: its saved context, and its frames */
EXPORT void knl_lk_say_waiting_task( CONST char *pre, TCB *t )
{
	t = lk_tcb_ok(t);
	if ( t == NULL ) {
		return;
	}
	lk_say_task(pre, t);
	if ( ( t->state & TS_WAIT ) != 0 && t->wspec != NULL ) {
		tm_printf_urgent((UB *)"%s  waits: factor %x object %d\n", pre,
				 (UW)t->wspec->tskwait, t->wid);
	}
	if ( t->runprc != 0 ) {
		tm_printf_urgent((UB *)"%s  running on CPU%d\n", pre, t->runprc);
		return;
	}
	knl_lk_say_saved(pre, t);
}

/*
 * The mutex a task waits for (or the semaphore, where its holder is
 * noted: knl_lk_say_sem), and who holds it, as far as it goes; with
 * 'holders', what each holder is doing too: its state, what it waits
 * for, and where it stopped
 */
LOCAL void lk_say_chain( CONST char *pre, TCB *t, BOOL holders )
{
	INT	n;
	TCB	*first = t;

	for ( n = 0; n < 8; n++ ) {
		MTXCB	*m;
		TCB	*o;

		t = lk_tcb_ok(t);
		if ( t == NULL || ( t->state & TS_WAIT ) == 0 || t->wspec == NULL ) {
			return;
		}
		if ( t->wspec->tskwait == TTW_MTX && CHK_MTXID(t->wid) ) {
			m = get_mtxcb(t->wid);
			o = lk_tcb_ok(m->mtxtsk);
			tm_printf_urgent((UB *)"%s  task %d waits for mutex %d, held by task %d\n", pre,
					 t->tskid, t->wid, ( o != NULL ) ? o->tskid : 0);
		} else if ( !knl_lk_say_sem(pre, t, &o) ) {
			return;
		}
		if ( holders && o != NULL && o != first ) {
			tm_printf_urgent((UB *)"%s  the holder, task %d (state %d: 1 ready, 2 waiting, 4 suspended):\n",
					 pre, o->tskid, o->state);
			knl_lk_say_waiting_task(pre, o);
		}
		t = o;
		if ( t == first ) {
			return;		/* round to where it began: a circle */
		}
	}
}

/* What is known of a processor from outside it */
LOCAL void lk_say_cpu( INT i, UD now )
{
	T_PCPU	*p = knl_lk_pcpu(i);
	T_LKCPU	*c = LKC(i);
	T_SPHELD	*held = knl_lk_held(i);
	char	pre[8];
	INT	k;

	(void)tm_sprintf((UB *)pre, (UB *)" CPU%d ", i);
	if ( p->state != PC_ONLINE ) {
		tm_printf_urgent((UB *)"%soffline (%d)\n", pre, p->state);
		return;
	}
	tm_printf_urgent((UB *)"%slast interrupt %d ms ago; %s, dispatch %s, interrupt nesting %d%s\n", pre,
			 ( c->beat != 0 ) ? (INT)lk_ago(now, c->beat) : -1,
			 c->halted ? "stopped by an exception" : "running",
			 ( p->dispatch_disabled != 0 ) ? "disabled" : "enabled", p->taskindp,
			 c->mute ? " (made to look stopped by the tests)" : "");
	lk_say_task(pre, p->ctxtsk);
	if ( c->s_at != 0 ) {
		tm_printf_urgent((UB *)"%slast seen %d ms ago at pc %lx " LK_W_LINK " %lx sp %lx " LK_W_STAT " %lx, task %d\n", pre,
				 lk_ago(now, c->s_at), c->s_pc, c->s_lr, c->s_sp, c->s_spsr, c->s_tsk);
	}
	if ( knl_klock_holder == i + 1 ) {
		tm_printf_urgent((UB *)"%sholds the kernel lock, taken at %lx %d ms ago\n", pre,
				 (UD)knl_klock_pc, lk_ago(now, knl_klock_since));
	}
#if KLK_FINE
	for ( k = 0; k < p->klk.n && k < KLK_HELD_N; k++ ) {
		tm_printf_urgent((UB *)"%sholds the kernel's lock %lx (rank %d), taken at %lx\n", pre,
				 (UD)(UBINT)p->klk.held[k].l, p->klk.held[k].rank, (UD)p->klk.held[k].pc);
	}
#endif
	for ( k = 0; held != NULL && k < SPIN_HELD_N; k++ ) {
		T_SPHELD	*h = &held[k];
		T_SPLOCK	*l = h->lock;

		if ( l != NULL && l != &knl_klock ) {
			tm_printf_urgent((UB *)"%sholds spin lock %lx, taken at %lx %d ms ago\n", pre,
					 (UD)(UBINT)l, h->pc, lk_ago(now, h->since));
		}
	}
	if ( c->w_lock != NULL ) {
		tm_printf_urgent((UB *)"%swaits for spin lock %lx from %lx, for %d ms\n", pre,
				 (UD)(UBINT)c->w_lock, (UD)c->w_pc, lk_ago(now, c->w_since));
	}
}

LOCAL void lk_say_all_cpus( UD now )
{
	INT	i;

	for ( i = 0; i < knl_num_prc && i < NPRC; i++ ) {
		lk_say_cpu(i, now);
	}
}

/* Who holds a spin lock, from the tables of what each processor holds: -1 when not known */
LOCAL INT lk_holder_of( T_SPLOCK *l, T_SPHELD **ph )
{
	INT	i, k;

	if ( l == &knl_klock ) {
		*ph = NULL;
		return ( knl_klock_holder > 0 ) ? knl_klock_holder - 1 : -1;
	}
	for ( i = 0; i < NPRC; i++ ) {
		T_SPHELD	*held = knl_lk_held(i);

		if ( held == NULL ) continue;
		for ( k = 0; k < SPIN_HELD_N; k++ ) {
			if ( held[k].lock == l ) {
				*ph = &held[k];
				return i;
			}
		}
	}
	return -1;
}

/*
 * A task named by its caller said as a stopped one is (where it runs or
 * waits, its frames, the mutexes it waits for and who holds them), with
 * the reason first: for a caller that finds a step of its own not done
 * in time, before the watch of the desktop's loop would tell it
 */
EXPORT void knl_lockup_tell_task( ID tskid, CONST char *why )
{
	TCB	*t;
	UINT	s;

	if ( !CHK_TSKID(tskid) ) {
		return;
	}
	t = get_tcb(tskid);
	s = tm_urgent_begin();
	tm_printf_urgent((UB *)"%s\n", ( why != NULL ) ? why : "");
	knl_lk_say_waiting_task(" ", t);
	lk_say_chain(" ", t, TRUE);
	tm_urgent_end(s);
}

/* The same for the exception reports (exc_hdl.c) */
EXPORT void knl_lockup_say_task( CONST char *pre, TCB *t )
{
	lk_say_task(pre, t);
}

EXPORT void knl_lockup_say_frames( CONST char *pre, UBINT fp )
{
	lk_say_own_frames(pre, fp);
}

/* ------------------------------------------------------------------------ */
/*
 * Circles of tasks waiting for each other's mutexes. Each circle is
 * told once, by the lowest task number in it, for as long as it stands.
 *
 * The tasks and the mutexes are read without a lock while the other
 * processors change them, so that a look can put together a circle that
 * never was: a task seen waiting for a mutex it has just been handed, or
 * an owner read before the mutex changed hands. A circle that is there
 * waits for good, and is found again the same: it is told only once it
 * has been found in two rounds over the tasks one after the other, with
 * the same tasks waiting for the same mutexes (*p_sig, made from them in
 * the circle's order from its lowest task).
 */
LOCAL BOOL lk_circle_of( TCB *t0, ID *p_low, UW *p_sig )
{
	TCB	*t = t0;
	ID	low = t0->tskid;
	UW	sig = 0;
	INT	n;

	for ( n = 0; n < 16; n++ ) {
		MTXCB	*m;

		if ( ( t->state & TS_WAIT ) == 0 || t->wspec == NULL || t->wspec->tskwait != TTW_MTX
		  || !CHK_MTXID(t->wid) ) {
			return FALSE;
		}
		sig = sig * 31U + ( ( (UW)t->tskid << 16 ) ^ (UW)t->wid );
		m = get_mtxcb(t->wid);
		t = lk_tcb_ok(m->mtxtsk);
		if ( t == NULL ) {
			return FALSE;
		}
		if ( t->tskid < low ) low = t->tskid;
		if ( t == t0 ) {
			*p_low = low;
			*p_sig = sig;
			return TRUE;
		}
	}
	return FALSE;
}

/* Whether a circle of the lowest task low is among n of ids, and with the waits sig when sigs is given */
LOCAL BOOL lk_circle_in( CONST ID *ids, CONST UW *sigs, INT n, ID low, UW sig )
{
	INT	k;

	for ( k = 0; k < n; k++ ) {
		if ( ids[k] == low && ( sigs == NULL || sigs[k] == sig ) ) return TRUE;
	}
	return FALSE;
}

/*
 * n of the tasks looked at, from where the last look stopped; a round
 * over all of them is spread over many checks, so that no check holds
 * its processor long with interrupts disabled.
 */
LOCAL void lk_scan_waits( INT n )
{
	ID	low;
	UW	sig;
	INT	k, nc, np;
	BOOL	tell;

	while ( n-- > 0 ) {
		TCB	*t;

		if ( lk_scan_pos >= NUM_TSKID ) {
			/* a round over: what it found and told stays told, the rest is to be found again */
			nc = np = 0;
			for ( k = 0; k < LK_CIRCLES; k++ ) {
				lk_circle[k] = 0;
				lk_prev[k] = 0;
			}
			for ( k = 0; k < lk_nfound; k++ ) {
				if ( lk_found_told[k] ) {
					lk_circle[nc++] = lk_found[k];
				} else {
					lk_prev[np] = lk_found[k];
					lk_prev_sig[np++] = lk_found_sig[k];
				}
			}
			lk_nfound = 0;
			lk_scan_pos = 0;
		}
		t = &knl_tcb_table[lk_scan_pos++];
		if ( ( t->state & TS_WAIT ) == 0 || t->wspec == NULL || t->wspec->tskwait != TTW_MTX ) {
			continue;
		}
		if ( !lk_circle_of(t, &low, &sig) || low != t->tskid ) {
			continue;
		}
		if ( lk_circle_in(lk_found, NULL, lk_nfound, low, 0) ) {
			continue;
		}
		/* told before, or found the same in the round before: it stands */
		tell = !lk_circle_in(lk_circle, NULL, LK_CIRCLES, low, 0)
		       && lk_circle_in(lk_prev, lk_prev_sig, LK_CIRCLES, low, sig);
		if ( tell ) {
			UINT	s = tm_urgent_begin();

			lk_stat.deadlock++;
			tm_printf_urgent((UB *)"\n!LOCKUP! tasks wait for each other's mutexes in a circle:\n");
			lk_say_chain("", t, FALSE);
			for ( k = 0; k < 8; k++ ) {
				knl_lk_say_waiting_task(" ", t);
				if ( !CHK_MTXID(t->wid) ) break;
				t = lk_tcb_ok(get_mtxcb(t->wid)->mtxtsk);
				if ( t == NULL || t->tskid == low ) break;
			}
			tm_urgent_end(s);
		}
		if ( lk_nfound < LK_CIRCLES ) {
			lk_found[lk_nfound] = low;
			lk_found_sig[lk_nfound] = sig;
			lk_found_told[lk_nfound] = tell || lk_circle_in(lk_circle, NULL, LK_CIRCLES, low, 0);
			lk_nfound++;
		}
	}
}

/* ------------------------------------------------------------------------ */
/*
 * A processor that has taken no interrupt for lk_stop
 */
LOCAL void lk_report_stopped( INT i, INT me, UD now )
{
	T_LKCPU	*c = LKC(i);
	UINT	s;
	UD	t0;

	lk_stat.hard++;
	lk_stat.last_prc = i + 1;
	s = tm_urgent_begin();
	tm_printf_urgent((UB *)"\n!LOCKUP! CPU%d has taken no interrupt for %d ms (seen from CPU%d)%s\n",
			 i, lk_ago(now, c->beat), me,
			 c->halted ? ": stopped by an exception in the kernel, " LK_W_TOLD_WHERE : "");
	lk_say_cpu(i, now);
	tm_urgent_end(s);
	knl_lk_stopped("stopped: a processor takes no interrupt");
	if ( c->halted ) {
		return;
	}

	/* its own interrupt: taken only if its interrupts are not masked after all */
	c->dump_done = FALSE;
	c->dump_req = TRUE;
	knl_lk_send(i);
	t0 = lk_now();
	while ( !c->dump_done && lk_now() - t0 < lk_cyc(LK_SGI_MS) ) {
		;
	}
	s = tm_urgent_begin();
	if ( c->dump_done ) {
		lk_stat.sgi_taken++;
	} else {
		c->dump_req = FALSE;
		lk_stat.sgi_lost++;
		tm_printf_urgent((UB *)" CPU%d did not take the interrupt sent to it in %d ms: "
				 "its interrupts are masked, or it is stalled on an access that does not complete\n",
				 i, LK_SGI_MS);
		s = knl_lk_not_taken(i, c, s);
	}
	tm_printf_urgent((UB *)" the other processors:\n");
	for ( INT j = 0; j < knl_num_prc && j < NPRC; j++ ) {
		if ( j != i ) lk_say_cpu(j, now);
	}
	tm_urgent_end(s);
}

/* SGI_LOCKUP: say where this processor is, from the frame the interrupt saved */
EXPORT void knl_lk_sgi_handler( UINT intno, UW iar )
{
	INT	me = lk_me();
	T_PCPU	*p = knl_pcpu();
	T_LKCPU	*c = LKC(me);

	knl_lk_eoi(iar);
	if ( !c->dump_req ) {
		return;
	}
	c->dump_req = FALSE;
	{
		UINT	s = tm_urgent_begin();
		UD	*f = NULL;

		tm_printf_urgent((UB *)" CPU%d took the interrupt sent to it: its interrupts were not masked\n", me);
		if ( p->taskindp == 1 ) {
			f = *(UD **)( (UB *)p->irq_stack - 16 );
		}
		if ( f != NULL ) {
			knl_lk_say_frame(me, f);
		}
		lk_say_task(" ", p->ctxtsk);
		tm_urgent_end(s);
	}
	c->dump_done = TRUE;
}

/*
 * A spin lock waited for too long (spinlock.c), said by the waiter:
 * waited is how long so far, 0 when the lock came at last.
 */
LOCAL void lk_spin_stall( T_SPLOCK *l, UBINT pc, UD waited )
{
	INT	me = lk_me(), h;
	T_LKCPU	*c;
	T_SPHELD *held = NULL;
	UD	now = lk_now();
	UINT	s;

	if ( me < 0 || me >= NPRC ) {
		return;
	}
	c = LKC(me);
	if ( c->in_hook ) {
		return;				/* the console's lock itself, waited for as this says */
	}
	c->in_hook = TRUE;
	if ( waited == 0 ) {
		if ( c->w_lock != NULL ) {
			tm_printf_urgent((UB *)"!LOCKUP! CPU%d has spin lock %lx at last, after %d ms\n",
					 me, (UD)(UBINT)l, lk_ago(now, c->w_since));
		}
		c->w_lock = NULL;
		c->in_hook = FALSE;
		return;
	}
	if ( c->w_lock != l ) {
		c->w_lock = l;
		c->w_pc = pc;
		c->w_since = now - waited;
		c->w_told = 0;
	} else if ( ++c->w_told % LK_SPIN_AGAIN != 0 ) {
		c->in_hook = FALSE;
		return;
	}
	lk_stat.spin++;
	if ( l == &knl_klock ) {
		lk_stat.klock++;		/* the kernel lock held too long, told by a waiter */
	}
	lk_stat.last_prc = me + 1;
	s = tm_urgent_begin();
	tm_printf_urgent((UB *)"\n!LOCKUP! CPU%d has waited %d ms for %s %lx, from %lx (ticket %d, serving %d)\n",
			 me, lk_ms(waited), ( l == &knl_klock ) ? "the kernel lock" : "spin lock",
			 (UD)(UBINT)l, (UD)pc, l->next, l->owner);
	lk_say_task(" ", knl_pcpu()->ctxtsk);
	lk_say_own_frames(" ", (UBINT)__builtin_frame_address(0));
	h = lk_holder_of(l, &held);
	if ( h < 0 ) {
		tm_printf_urgent((UB *)" the holder is not known\n");
	} else if ( held != NULL ) {
		tm_printf_urgent((UB *)" held by CPU%d, taken at %lx %d ms ago\n", h, held->pc,
				 lk_ago(now, held->since));
	} else {
		tm_printf_urgent((UB *)" held by CPU%d, taken at %lx %d ms ago\n", h,
				 (UD)knl_klock_pc, lk_ago(now, knl_klock_since));
	}
	lk_say_all_cpus(now);
	tm_urgent_end(s);
	c->in_hook = FALSE;
}

/* ------------------------------------------------------------------------ */
/*
 * The checks, by one processor at a time
 */
LOCAL void lk_check( INT me, UD now )
{
	INT	i;
	BOOL	failing = FALSE;
	UW	exp = 0;
	UD	kick_at, alive_at;

	if ( !__atomic_compare_exchange_n(&lk_busy, &exp, (UW)( me + 1 ), FALSE,
					  __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ) {
		return;
	}

	/* processors that take no interrupt */
	for ( i = 0; i < knl_num_prc && i < NPRC; i++ ) {
		T_LKCPU	*c = LKC(i);

		UD	beat = c->beat;

		if ( i == me || knl_lk_pcpu(i)->state != PC_ONLINE || beat == 0 ) {
			continue;
		}
		if ( beat < now && now - beat >= lk_stop ) {
			if ( !c->reported ) {
				c->reported = TRUE;
				c->rep_at = now;
				lk_report_stopped(i, me, now);
			}
			failing = TRUE;
		} else if ( c->reported ) {
			c->reported = FALSE;
			lk_stat.back++;
			tm_printf_urgent((UB *)"!LOCKUP! CPU%d takes interrupts again, after %d ms\n",
					 i, lk_ago(now, c->rep_at) + lk_ms(lk_stop));
		}
		if ( c->halted ) {
			failing = TRUE;
		}
	}
	if ( LKC(me)->halted ) {
		failing = TRUE;
	}

	/* the kernel lock held by one taking for lk_stop */
	{
		ID	h = knl_klock_holder;
		UD	cnt = knl_klock_count, since = knl_klock_since;

		if ( h != 0 && cnt == lk_kl_count && now - since >= lk_stop && now > since ) {
			if ( !lk_kl_told ) {
				UINT	s = tm_urgent_begin();

				lk_kl_told = TRUE;
				lk_stat.klock++;
				lk_stat.last_prc = h;
				tm_printf_urgent((UB *)"\n!LOCKUP! CPU%d has held the kernel lock for %d ms, taken at %lx\n",
						 h - 1, lk_ago(now, since), (UD)knl_klock_pc);
				lk_say_all_cpus(now);
				tm_urgent_end(s);
				knl_lk_stopped("stopped: the kernel lock is not let go");
			}
			failing = TRUE;
		} else if ( cnt != lk_kl_count || h == 0 ) {
			lk_kl_count = cnt;
			lk_kl_told = FALSE;
		}
	}

	/*
	 * the desktop's kicks. The time of the last kick, and of the loop's
	 * last round below, is read once: the desktop's task writes it on
	 * another processor meanwhile, and a second read taken after it
	 * would be later than now, its distance from now going round the
	 * counter (a loop "not come round for 0 ms")
	 */
	kick_at = lk_kick_at;
	if ( kick_at != 0 && kick_at < now && now - kick_at >= lk_kick_lim ) {
		if ( !lk_starve_told ) {
			UINT	s = tm_urgent_begin();

			lk_starve_told = TRUE;
			lk_stat.starved++;
			tm_printf_urgent((UB *)"\n!LOCKUP! the watchdog has not been kicked for %d ms "
					 "(it is kicked by task %d, which waits or does not get to run)\n",
					 lk_ago(now, kick_at), lk_kick_tsk);
			if ( CHK_TSKID(lk_kick_tsk) ) {
				knl_lk_say_waiting_task(" ", get_tcb(lk_kick_tsk));
				lk_say_chain(" ", get_tcb(lk_kick_tsk), TRUE);
			}
			knl_lk_say_more(" ", now);
			lk_say_all_cpus(now);
			tm_urgent_end(s);
			knl_lk_stopped("stopped: the watchdog is not kicked");
		}
		failing = TRUE;
	} else {
		lk_starve_told = FALSE;
	}

	/*
	 * The desktop's loop: told, the machine is not reset for it. A loop
	 * that waits for input is not away, however long nobody presses
	 * anything (knl_wdog_idle).
	 */
	if ( lk_watch_idle ) {
		lk_alive_at = now;
	}
	alive_at = lk_alive_at;
	if ( lk_watch_tsk > 0 && alive_at != 0 && alive_at < now && now - alive_at >= lk_silent_lim ) {
		if ( !lk_silent_told && CHK_TSKID(lk_watch_tsk) ) {
			UINT	s = tm_urgent_begin();

			lk_silent_told = TRUE;
			lk_stat.silent++;
			tm_printf_urgent((UB *)"\n!LOCKUP! the desktop's loop (task %d) has not come round for %d ms\n",
					 lk_watch_tsk, lk_ago(now, alive_at));
			knl_lk_say_waiting_task(" ", get_tcb(lk_watch_tsk));
			lk_say_chain(" ", get_tcb(lk_watch_tsk), TRUE);
			knl_lk_say_more(" ", now);
			lk_say_all_cpus(now);
			tm_printf_urgent((UB *)"!LOCKUP! Shift+Pause ends the program in front; with no program "
					 "there, pressed twice it starts the desktop again (design 5.5.5)\n");
			tm_urgent_end(s);
			knl_lk_loop_away();
			lk_silent_from = lk_alive_at;
		}
	} else {
		if ( LK_TELL_BACK && lk_silent_told && lk_alive_at > lk_silent_from ) {
			tm_printf_urgent((UB *)"!LOCKUP! the desktop's loop came round again, %d ms after it last had\n",
					 lk_ms(lk_alive_at - lk_silent_from));
		}
		lk_silent_told = FALSE;
	}

	/* the other loops watched as the desktop's is (knl_wdog_loop) */
	lk_check_loops(now);

	/* circles of mutex waits */
	lk_scan_waits(LK_SCAN_CHUNK);

	/* the hardware watchdog: fed while nothing stands, or for the time set after */
	if ( !failing ) {
		lk_fail_at = 0;
	} else if ( lk_fail_at == 0 ) {
		lk_fail_at = now;
	}
	lk_stat.failing = ( lk_fail_at != 0 );
	if ( lk_reset_s > 0 ) {
		UD	keep = ( lk_reset_s * 1000 > LK_HW_MS ) ? lk_cyc(lk_reset_s * 1000 - LK_HW_MS) : 0;

		if ( lk_fail_at == 0 || now - lk_fail_at < keep ) {
			if ( knl_wdog_hw_feed(LK_HW_MS) ) {
				lk_hw_on = TRUE;
				lk_stat.feeds++;
			}
			lk_hw_told = FALSE;
		} else if ( !lk_hw_told ) {
			lk_hw_told = TRUE;
			tm_printf_urgent((UB *)"!LOCKUP! %s\n", lk_hw_on
				? "the watchdog is no longer fed: the machine is reset in about 10 seconds"
				: "no hardware watchdog on this machine: it stays as it is");
		}
	} else if ( lk_hw_on ) {
		knl_wdog_hw_stop();
		lk_hw_on = FALSE;
	}

	__atomic_store_n(&lk_busy, 0, __ATOMIC_RELEASE);
}

/* ------------------------------------------------------------------------ */
/*
 * The interrupt of each processor's timer (lockup.c of the processor core)
 */

/* This processor is alive, and where the interrupt found it */
EXPORT void knl_lk_beat( UD now )
{
	T_PCPU	*p = knl_pcpu();
	T_LKCPU	*c = LKC(lk_me());

	if ( c->mute ) {
		return;
	}
	c->beat = now;
	c->beats++;
	if ( p->taskindp == 1 ) {
		knl_lk_note_frame(c, *(UD **)( (UB *)p->irq_stack - 16 ));
	}
	c->s_tsk = ( p->ctxtsk != NULL ) ? p->ctxtsk->tskid : 0;
	c->s_at = now;
}

/* The checks, once they have begun */
EXPORT void knl_lk_look( UD now )
{
	if ( lk_armed ) {
		lk_check(lk_me(), now);
	}
}

/* The counts of a second, and the times the checks go by */
EXPORT void knl_lk_set_clock( UD frq )
{
	knl_lk_frq = frq;
	lk_stop = lk_cyc(LK_STOP_MS);
	lk_kick_lim = lk_cyc(LK_KICK_S * 1000);
	lk_silent_lim = lk_cyc(LK_SILENT_S * 1000);
}

/*
 * The checks begin (the initial task, before usermain): every
 * processor has come up and is marked from now on.
 */
EXPORT void knl_lockup_arm( void )
{
	UD	now = lk_now();
	INT	i;

	for ( i = 0; i < NPRC; i++ ) {
		LKC(i)->beat = ( knl_lk_pcpu(i)->state == PC_ONLINE ) ? now : 0;
		LKC(i)->reported = FALSE;
	}
	knl_spin_stall_cycles = lk_stop;
	knl_spin_stall_hook = lk_spin_stall;
	lk_armed = TRUE;
	if ( lk_reset_s > 0 && knl_wdog_hw_feed(LK_HW_MS) ) {
		lk_hw_on = TRUE;
		DLOG(KNL, (UB *)"TessronOS: watchdog on: the machine is reset %d s after it is found stopped\n",
			  lk_reset_s);
	}
}

EXPORT void knl_lockup_stop( void )
{
	lk_armed = FALSE;
	knl_spin_stall_hook = NULL;
	knl_spin_stall_cycles = 0;
	lk_kick_at = 0;
	lk_watch_tsk = 0;
	if ( lk_hw_on ) {
		knl_wdog_hw_stop();
		lk_hw_on = FALSE;
	}
}

/* ------------------------------------------------------------------------ */
/*
 * The desktop's part
 */
EXPORT void knl_wdog_kick( void )
{
	lk_kick_tsk = tk_get_tid();
	lk_kick_at = lk_now();
}

EXPORT void knl_wdog_kick_stop( void )
{
	lk_kick_at = 0;
	lk_watch_tsk = 0;
}

EXPORT void knl_wdog_watch( ID tskid )
{
	lk_alive_at = lk_now();
	lk_watch_idle = FALSE;
	lk_watch_tsk = tskid;
}

EXPORT void knl_wdog_alive( void )
{
	lk_alive_at = lk_now();
}

EXPORT void knl_wdog_idle( BOOL on )
{
	if ( lk_watch_tsk <= 0 || tk_get_tid() != lk_watch_tsk ) {
		return;
	}
	lk_alive_at = lk_now();
	lk_watch_idle = on;
}

EXPORT BOOL knl_wdog_stuck( UW *p_ms, ID *p_tsk )
{
	UD	now = lk_now(), at = lk_alive_at;
	ID	tsk = lk_watch_tsk;
	UW	ms;

	if ( tsk <= 0 || at == 0 || lk_watch_idle || at >= now ) {
		return FALSE;
	}
	ms = lk_ms(now - at);
	if ( now - at < lk_silent_lim ) {
		return FALSE;
	}
	if ( p_ms != NULL ) *p_ms = ms;
	if ( p_tsk != NULL ) *p_tsk = tsk;
	return TRUE;
}

EXPORT ID knl_wdog_watched( void )
{
	return lk_watch_tsk;
}

EXPORT void knl_wdog_set( INT reset_s )
{
	if ( reset_s < 0 ) reset_s = LK_RESET_S_DEFAULT;
	if ( reset_s > 3600 ) reset_s = 3600;
	if ( reset_s != lk_reset_s && reset_s > 0 ) {
		DLOG(KNL, (UB *)"TessronOS: watchdog on: reset %d s after the machine is found stopped\n", reset_s);
	} else if ( reset_s != lk_reset_s ) {
		DLOG(KNL, (UB *)"TessronOS: watchdog off\n");
	}
	lk_reset_s = reset_s;
}

EXPORT INT knl_wdog_get( BOOL *p_hw )
{
	if ( p_hw != NULL ) {
		*p_hw = lk_hw_on;
	}
	return lk_reset_s;
}

EXPORT void knl_lockup_stat( T_LKSTAT *st )
{
	*st = lk_stat;
	st->hw = lk_hw_on;
}

EXPORT INT knl_lockup_beats( UD *beats, INT n )
{
	INT	i;

	for ( i = 0; i < n && i < knl_num_prc && i < NPRC; i++ ) {
		beats[i] = LKB(i);
	}
	return i;
}

#if USE_KTEST
EXPORT void knl_lockup_tune( UW stop_ms, UW kick_ms, UW silent_ms )
{
	lk_stop = lk_cyc(( stop_ms != 0 ) ? stop_ms : LK_STOP_MS);
	lk_kick_lim = lk_cyc(( kick_ms != 0 ) ? kick_ms : LK_KICK_S * 1000);
	lk_silent_lim = lk_cyc(( silent_ms != 0 ) ? silent_ms : LK_SILENT_S * 1000);
	if ( lk_armed ) {
		knl_spin_stall_cycles = lk_stop;
	}
}

EXPORT void knl_lockup_mute( ID prc, BOOL mute )
{
	if ( prc >= 1 && prc <= NPRC ) {
		LKC(prc - 1)->mute = mute;
		if ( !mute ) {
			LKC(prc - 1)->beat = lk_now();
		}
	}
}

EXPORT void knl_lockup_scan( void )
{
	UW	exp = 0;
	UINT	s = disint();

	while ( !__atomic_compare_exchange_n(&lk_busy, &exp, (UW)( lk_me() + 1 ), FALSE,
					     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ) {
		exp = 0;
	}
	lk_scan_waits(NUM_TSKID);
	__atomic_store_n(&lk_busy, 0, __ATOMIC_RELEASE);
	enaint(s);
}
#endif


/* ------------------------------------------------------------------------ */
/*
 * Loops watched besides the desktop's (include/ts/lockup.h): a task that
 * takes something as it comes and waits for the next -- the window
 * layer's input task -- told when it has not come round for the time a
 * loop may stay away (LK_SILENT_S, or what the tests set), as the
 * desktop's loop is, and as a hung task is: a wait for something to come
 * (knl_wdog_loop_wait) is not being stuck. Told once until it comes round
 * again; the machine is not reset for it.
 */
typedef struct {
	volatile ID	tsk;		/* 0: free */
	volatile UD	at;		/* when it last came round */
	volatile BOOL	waiting;	/* waiting for something to come */
	BOOL		told;
	UD		told_from;
	CONST char	*name;
} LKLOOP;

LOCAL LKLOOP	lk_loops[LK_LOOPS];

EXPORT INT knl_wdog_loop( ID tskid, CONST char *name )
{
	INT	i;

	for ( i = 0; i < LK_LOOPS; i++ ) {
		if ( lk_loops[i].tsk == tskid || lk_loops[i].tsk == 0 ) {
			lk_loops[i].name = name;
			lk_loops[i].at = lk_now();
			lk_loops[i].waiting = FALSE;
			lk_loops[i].told = FALSE;
			__atomic_store_n(&lk_loops[i].tsk, tskid, __ATOMIC_RELEASE);
			return i;
		}
	}
	return -1;
}

EXPORT void knl_wdog_loop_end( INT slot )
{
	if ( slot >= 0 && slot < LK_LOOPS ) {
		__atomic_store_n(&lk_loops[slot].tsk, 0, __ATOMIC_RELEASE);
	}
}

EXPORT void knl_wdog_loop_beat( INT slot )
{
	if ( slot >= 0 && slot < LK_LOOPS ) {
		lk_loops[slot].at = lk_now();
	}
}

EXPORT void knl_wdog_loop_wait( INT slot, BOOL on )
{
	if ( slot >= 0 && slot < LK_LOOPS ) {
		lk_loops[slot].at = lk_now();
		lk_loops[slot].waiting = on;
	}
}

LOCAL void lk_check_loops( UD now )
{
	INT	i;

	for ( i = 0; i < LK_LOOPS; i++ ) {
		LKLOOP	*l = &lk_loops[i];
		ID	tsk = __atomic_load_n(&l->tsk, __ATOMIC_ACQUIRE);
		UD	at;

		if ( tsk <= 0 ) {
			continue;
		}
		if ( l->waiting ) {
			l->at = now;
		}
		at = l->at;
		if ( at != 0 && at < now && now - at >= lk_silent_lim ) {
			if ( !l->told && CHK_TSKID(tsk) ) {
				UINT	s = tm_urgent_begin();

				l->told = TRUE;
				l->told_from = at;
				lk_stat.silent++;
				tm_printf_urgent((UB *)"\n!LOCKUP! %s (task %d) has not come round for %d ms\n",
						 ( l->name != NULL ) ? l->name : "a loop", tsk, lk_ago(now, at));
				knl_lk_say_waiting_task(" ", get_tcb(tsk));
				lk_say_chain(" ", get_tcb(tsk), TRUE);
				tm_urgent_end(s);
			}
		} else if ( l->told ) {
			if ( at > l->told_from ) {
				tm_printf_urgent((UB *)"!LOCKUP! %s came round again, %d ms after it last had\n",
						 ( l->name != NULL ) ? l->name : "a loop", lk_ms(at - l->told_from));
			}
			l->told = FALSE;
		}
	}
}
