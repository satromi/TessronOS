/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_sig.c
 *	Signals of a Linux process (design 5.10.7, 5.10.10): the handlers
 *	as Linux has them, kept in LXPRC, the masks in each thread's LXTHR,
 *	mirrored into the process's control block in the kernel's (BSD)
 *	numbers, so that what sends a signal and what a signal does by
 *	default are the kernel's own (proc.c, design 5.8). Here: the
 *	numbers, the calls, and the handing over of a caught signal as a
 *	call, an interrupt or an exception returns to the thread; the frame
 *	on the user's stack is each architecture's
 *	(sysdepend/<core>/lx_sysent.c).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include "lx/lx.h"
#ifdef LX_TRACE
#include <tm/tmonitor.h>
#endif
#include <ts/proc.h>
#include <ts/psx.h>

/* ---------------------------------------------------------------- numbers */

#define SIGKILL_L	9
#define SIGCHLD_L	17
#define SIGSTOP_L	19
#define LBIT(s)		( 1ULL << ( (s) - 1 ) )
#define LX_UNCATCH	( LBIT(SIGKILL_L) | LBIT(SIGSTOP_L) )

/* Linux's number -> the kernel's, 0 for one the kernel has not (SIGSTKFLT, SIGPWR, 32-64) */
LOCAL CONST UB lx_ts[32] = {
	0, TS_SIGHUP, TS_SIGINT, TS_SIGQUIT, TS_SIGILL, TS_SIGTRAP, TS_SIGABRT, TS_SIGBUS,
	TS_SIGFPE, TS_SIGKILL, TS_SIGUSR1, TS_SIGSEGV, TS_SIGUSR2, TS_SIGPIPE, TS_SIGALRM, TS_SIGTERM,
	0, TS_SIGCHLD, TS_SIGCONT, TS_SIGSTOP, TS_SIGTSTP, TS_SIGTTIN, TS_SIGTTOU, TS_SIGURG,
	TS_SIGXCPU, TS_SIGXFSZ, TS_SIGVTALRM, TS_SIGPROF, TS_SIGWINCH, TS_SIGIO, 0, TS_SIGSYS
};

/* The kernel's number -> Linux's (SIGEMT as SIGBUS, SIGINFO as SIGPWR: only in a status) */
LOCAL CONST UB ts_lx[TS_NSIG] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 7, 11, 31, 13, 14, 15,
	23, 19, 20, 18, 17, 21, 22, 29, 24, 25, 26, 27, 28, 30, 10, 12
};

EXPORT INT knl_lx_sig_ts( INT sig )
{
	return ( sig > 0 && sig < 32 ) ? lx_ts[sig] : 0;
}

EXPORT INT knl_lx_sig_lx( INT tssig )
{
	return ( tssig > 0 && tssig < TS_NSIG ) ? ts_lx[tssig] : tssig;
}

/* A set of Linux's numbers as the kernel's, those it has not left out */
LOCAL UD set_ts( UD s )
{
	UD	t = 0;
	INT	i;

	for ( i = 1; i < 32; i++ ) {
		if ( ( s & LBIT(i) ) != 0 && lx_ts[i] != 0 ) t |= 1ULL << lx_ts[i];
	}
	return t;
}

/* A set of the kernel's numbers as Linux's, but SIGEMT and SIGINFO, which no Linux handler is for */
LOCAL UD set_lx( UD t )
{
	UD	s = 0;
	INT	i;

	for ( i = 1; i < 32; i++ ) {
		if ( lx_ts[i] != 0 && ( t & ( 1ULL << lx_ts[i] ) ) != 0 ) s |= LBIT(i);
	}
	return s;
}

IMPORT TCB	knl_tcb_table[];
IMPORT BOOL	knl_prc_ufault( UBINT va, UD esr );	/* sysman/proc.c */

LOCAL void lk( LXPRC *lp )	{ tk_loc_mtx(lp->mtx, TMO_FEVR); }
LOCAL void ulk( LXPRC *lp )	{ tk_unl_mtx(lp->mtx); }

/* ---------------------------------------------------------------- the control block as the table says */

/* lp's signals with a handler (lcatch) from its table, and those it ignores */
LOCAL UD caught( LXPRC *lp )
{
	UD	ign = 0, lcatch = 0;
	INT	i;

	for ( i = 1; i <= LX_NSIG; i++ ) {
		if ( lp->act[i - 1].handler > LX_SIG_IGN ) {
			lcatch |= LBIT(i);
		} else if ( lp->act[i - 1].handler == LX_SIG_IGN ) {
			ign |= LBIT(i);
		}
	}
	__atomic_store_n(&lp->lcatch, lcatch, __ATOMIC_RELEASE);
	return ign;
}

/* What every thread of lp holds back: the process holds a signal back only when all of them do */
LOCAL UD all_masked( LXPRC *lp )
{
	LXTHR	*t;
	UD	m = ~0ULL;
	BOOL	any = FALSE;

	lk(lp);
	for ( t = lp->thr; t != NULL; t = t->next ) {
		m &= t->mask;
		any = TRUE;
	}
	ulk(lp);
	return any ? m : 0;
}

/*
 * The control block of lp's process made to say what lp's table and
 * its threads' masks say: a handler is a signal caught, SIG_IGN one
 * ignored, and what every thread holds back held back; SIGCHLD's
 * SA_NOCLDSTOP and SA_NOCLDWAIT (SIG_IGN is the latter too) for
 * proc.c. A vfork child's table is its own until execve (design
 * 5.10.5): its process is its parent's, and is left alone.
 */
LOCAL void sync( LXPRC *lp )
{
	UD	ign = caught(lp);
	CONST LXSIGACT *c = &lp->act[SIGCHLD_L - 1];
	UW	cf = 0;

	if ( lp->vparent != NULL ) {
		return;
	}
	if ( ( c->flags & LX_SA_NOCLDSTOP ) != 0 ) cf |= PSX_CHLD_NOSTOP;
	if ( ( c->flags & LX_SA_NOCLDWAIT ) != 0 || c->handler == LX_SIG_IGN ) cf |= PSX_CHLD_NOWAIT;
	(void)knl_psx_sig_lx(lp->pid, set_ts(lp->lcatch), set_ts(ign), set_ts(all_masked(lp)));
	(void)knl_psx_sig_lxflags(lp->pid, cf);
}

EXPORT void knl_lx_sig_sync( LXPRC *lp )
{
	sync(lp);
}

/*
 * The table of a process the kernel is making (cre_prc, under the
 * process table's lock) and its first thread t: what it ignores and
 * holds back is in its control block already, and it catches nothing
 */
EXPORT void knl_lx_sig_init( LXPRC *lp, LXTHR *t )
{
	UD	ign = 0, mask = 0, l;
	INT	i;

	knl_memset(lp->act, 0, sizeof(lp->act));
	knl_psx_sig_held(lp->pid, &ign, &mask);
	l = set_lx(ign);
	for ( i = 1; i <= LX_NSIG; i++ ) {
		if ( ( l & LBIT(i) ) != 0 ) lp->act[i - 1].handler = LX_SIG_IGN;
	}
	lp->lpend = 0;
	lp->lcatch = 0;
	if ( t != NULL ) {
		t->mask = set_lx(mask);
		t->sus = FALSE;
		t->ss_sp = t->ss_size = 0;
		t->ss_flags = LX_SS_DISABLE;
	}
}

/*
 * A child of fork (under the process table's lock: its control block
 * has its parent's, knl_prc_fork), or a vfork child: the table, none
 * pending. Its thread is made with the caller's mask.
 */
EXPORT void knl_lx_sig_fork( LXPRC *to, CONST LXPRC *from )
{
	knl_memcpy(to->act, from->act, sizeof(to->act));
	to->lpend = 0;
	(void)caught(to);
}

/* execve in the same number by thread t: a handler is the default again, the alternate stack goes */
EXPORT void knl_lx_sig_exec( LXPRC *lp, LXTHR *t )
{
	INT	i;

	for ( i = 0; i < LX_NSIG; i++ ) {
		if ( lp->act[i].handler > LX_SIG_IGN ) {
			knl_memset(&lp->act[i], 0, sizeof(lp->act[i]));
		}
	}
	if ( t != NULL ) {
		t->sus = FALSE;
		t->tpend = 0;
		t->ss_sp = t->ss_size = 0;
		t->ss_flags = LX_SS_DISABLE;
	}
	sync(lp);
}

/* What a vfork child's execve hands the new process: what it ignores and holds back, the kernel's numbers */
EXPORT void knl_lx_sig_spawn( CONST LXPRC *lp, UD *p_ign, UD *p_mask )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	ign = 0;
	INT	i;

	for ( i = 1; i <= LX_NSIG; i++ ) {
		if ( lp->act[i - 1].handler == LX_SIG_IGN ) ign |= LBIT(i);
	}
	*p_ign = set_ts(ign);
	*p_mask = set_ts(( t != NULL ) ? t->mask : 0);
}

/*
 * Whether the calling thread has a signal to hand over: one sent to it,
 * a Linux-only one sent to its process, or tspend (the kernel's numbers,
 * caught and pending in the control block), each not held back by its
 * mask. From knl_psx_intr, under the process table's lock: nothing here
 * takes it.
 */
EXPORT BOOL knl_lx_sig_ready( ID pid, UD tspend )
{
	LXTHR	*t = knl_lx_thr[knl_ctxtsk->tskid - 1];
	LXPRC	*lp;

	if ( t == NULL || t->tskid != knl_ctxtsk->tskid ) {
		lp = ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;
		if ( lp == NULL ) return tspend != 0;
		return tspend != 0 || ( __atomic_load_n(&lp->lpend, __ATOMIC_ACQUIRE)
					& __atomic_load_n(&lp->lcatch, __ATOMIC_ACQUIRE) ) != 0;
	}
	lp = t->lp;
	return ( ( ( ( __atomic_load_n(&t->tpend, __ATOMIC_ACQUIRE) | __atomic_load_n(&lp->lpend, __ATOMIC_ACQUIRE) )
		     & __atomic_load_n(&lp->lcatch, __ATOMIC_ACQUIRE) ) | set_lx(tspend) ) & ~t->mask ) != 0;
}

/* The same, from outside that lock */
EXPORT BOOL knl_lx_sig_pending( LXTHR *t )
{
	LXPRC	*lp = t->lp;
	UD	ign, mask, pend = 0;

	if ( lp->vparent == NULL ) knl_psx_sig_get(lp->pid, &ign, &mask, &pend);
	return ( ( ( ( t->tpend | lp->lpend ) & lp->lcatch ) | ( set_lx(pend) & lp->lcatch ) ) & ~t->mask ) != 0;
}

/*
 * A signal came to process pid (only: to that thread of it): each
 * thread it may go to marked (CTXB.lx bit 2: looked at as it returns to
 * the user, design 5.10.10), woken if it sleeps in knl_lx_nap, and the
 * processors running the process interrupted. Not under the process
 * table's lock.
 */
LOCAL BOOL thr_rouse( ID pid, LXTHR *only )
{
	LXPRC	*lp = ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;
	LXTHR	*t;
	TCB	*tcb;
	UD	ttbr0 = 0;

	if ( lp == NULL ) {
		return FALSE;
	}
	lk(lp);
	for ( t = lp->thr; t != NULL; t = t->next ) {
		if ( ( only != NULL && t != only ) || t->tskid <= 0 ) continue;
		tcb = &knl_tcb_table[t->tskid - 1];
		__atomic_fetch_or(&tcb->tskctxb.lx, (UD)LX_CTXB_SIGCHK, __ATOMIC_ACQ_REL);
		ttbr0 = tcb->tskctxb.ttbr0;
		if ( __atomic_load_n(&t->napping, __ATOMIC_SEQ_CST) != 0 ) {
			(void)tk_wup_tsk(t->tskid);
		}
	}
	ulk(lp);
	if ( ttbr0 != 0 ) {
		knl_sync_cores(ttbr0);
	}
	return TRUE;
}

EXPORT void knl_lx_sig_kick( ID pid, LXTHR *only )
{
	if ( thr_rouse(pid, only) ) {
		knl_fs_wake();			/* the waits of the file layer look again (knl_psx_intr) */
	}
}

/*
 * Process pid is to end (proc.c prc_rouse): its threads marked and
 * woken from knl_lx_nap as for a signal. The waits of the file layer
 * are its caller's to wake, those of the process only.
 */
EXPORT void knl_lx_prc_rouse( ID pid )
{
	(void)thr_rouse(pid, NULL);
}

/* ---------------------------------------------------------------- what a signalfd reads */

/* Which of set (Linux's numbers) are pending for the calling thread: sent to it, to its process, Linux's own */
EXPORT UD knl_lx_sig_pend_of( UD set )
{
	LXTHR	*t = knl_lx_thr_me();
	LXPRC	*lp;
	UD	ign, mask, pend = 0;

	if ( t == NULL ) return 0;
	lp = t->lp;
	if ( lp->vparent == NULL ) knl_psx_sig_get(lp->pid, &ign, &mask, &pend);
	return ( set_lx(pend) | __atomic_load_n(&lp->lpend, __ATOMIC_ACQUIRE)
		 | __atomic_load_n(&t->tpend, __ATOMIC_ACQUIRE) ) & set;
}

/*
 * One signal of set taken from those pending for the calling thread,
 * the lowest first, as a signalfd reads it: the number, its si_code in
 * *p_code and who sent it in *p_from; 0 when none of them is pending
 */
EXPORT INT knl_lx_sig_take( UD set, INT *p_code, ID *p_from )
{
	LXTHR	*t = knl_lx_thr_me();
	LXPRC	*lp;
	UD	l, ign, mask, pend = 0;
	INT	sig;
	ID	from = 0;

	if ( t == NULL ) return 0;
	lp = t->lp;
	for ( ;; ) {
		l = __atomic_load_n(&t->tpend, __ATOMIC_ACQUIRE) & set;
		if ( l == 0 ) break;
		sig = __builtin_ctzll(l) + 1;
		if ( ( __atomic_fetch_and(&t->tpend, ~LBIT(sig), __ATOMIC_ACQ_REL) & LBIT(sig) ) != 0 ) {
			*p_code = LX_SI_TKILL;
			*p_from = t->tfrom;
			return sig;
		}
	}
	if ( lp->vparent == NULL ) knl_psx_sig_get(lp->pid, &ign, &mask, &pend);
	l = set_lx(pend) & set;
	while ( l != 0 ) {
		sig = __builtin_ctzll(l) + 1;
		l &= ~LBIT(sig);
		if ( sig < 32 && lx_ts[sig] != 0 && knl_psx_sig_take(lx_ts[sig], &from) ) {
			*p_code = ( from > 0 ) ? LX_SI_USER : LX_SI_KERNEL;
			*p_from = from;
			return sig;
		}
	}
	for ( ;; ) {
		l = __atomic_load_n(&lp->lpend, __ATOMIC_ACQUIRE) & set;
		if ( l == 0 ) break;
		sig = __builtin_ctzll(l) + 1;
		if ( ( __atomic_fetch_and(&lp->lpend, ~LBIT(sig), __ATOMIC_ACQ_REL) & LBIT(sig) ) != 0 ) {
			*p_code = LX_SI_USER;
			*p_from = 0;
			return sig;
		}
	}
	return 0;
}

/* ---------------------------------------------------------------- a mask for the time of a wait */

/*
 * rt_sigsuspend, ppoll and pselect6 with a mask: mask is the calling
 * thread's while it waits; the one before goes back as the call returns,
 * or, when a signal is handed over, as its handler returns (it is the
 * handler's uc_sigmask)
 */
EXPORT void knl_lx_sig_temp( UD mask )
{
	LXTHR	*t = knl_lx_thr_me();

	if ( t == NULL ) return;
	t->sus_mask = t->mask;
	t->sus = TRUE;
	t->mask = mask & ~LX_UNCATCH;
	sync(t->lp);
}

EXPORT void knl_lx_sig_untemp( BINT r )
{
	LXTHR	*t = knl_lx_thr_me();

	if ( t == NULL || !t->sus || r == -LX_EINTR ) {
		return;			/* knl_lx_sig_deliver puts it back */
	}
	t->mask = t->sus_mask;
	t->sus = FALSE;
	sync(t->lp);
}

/* ---------------------------------------------------------------- handing over */

/* Where the frame goes: the alternate stack's top when the handler asks for it and the thread is not on it already */
LOCAL BOOL on_alt( CONST LXTHR *t, UD sp )
{
	return t->ss_size != 0 && sp > t->ss_sp && sp <= t->ss_sp + t->ss_size;
}

/*
 * sig handed over to thread t by its handler a: the frame on its stack,
 * its mask for the handler. FALSE when no frame could be made (the
 * process has been ended with SIGSEGV then). *p_v the value for the
 * register of the call's value.
 */
LOCAL BOOL hand_over( T_EXCFRAME *f, LXPRC *lp, LXTHR *t, INT sig, CONST LXSIGACT *a,
		      CONST UB *info, BINT ret, UBINT *p_v )
{
	UD	top, sp, ss[3], old;

	sp = knl_lx_frame_sp(f);
	ss[0] = t->ss_sp;
	ss[1] = ( t->ss_size == 0 ) ? LX_SS_DISABLE : on_alt(t, sp) ? LX_SS_ONSTACK : 0;
	ss[2] = t->ss_size;
	top = ( ( a->flags & LX_SA_ONSTACK ) != 0 && t->ss_size != 0 && !on_alt(t, sp) )
		? t->ss_sp + t->ss_size : sp;
	old = t->sus ? t->sus_mask : t->mask;
	t->sus = FALSE;

	if ( ( a->flags & LX_SA_RESTORER ) == 0
	  || !knl_lx_sig_frame(f, ret, sig, a, info, old, top, ss, p_v) ) {
		/* nowhere to hand it over, or nothing to come back through: as Linux, SIGSEGV */
#ifdef LX_TRACE
		tm_printf((UB *)"lxt: %d signal %d not handed over: flags %lx sp %lx top %lx\n",
			  (INT)lp->pid, sig, (long)a->flags, (long)sp, (long)top);
#endif
		t->mask = old;
		(void)ts_ter_prc(lp->pid, TS_ABORT_SIG(TS_SIGSEGV));
		return FALSE;
	}
	t->mask = ( t->mask | a->mask | ( ( a->flags & LX_SA_NODEFER ) ? 0 : LBIT(sig) ) ) & ~LX_UNCATCH;
	if ( ( a->flags & LX_SA_RESETHAND ) != 0 ) {
		lp->act[sig - 1].handler = LX_SIG_DFL;
		lp->act[sig - 1].flags &= ~LX_SA_SIGINFO;
	}
	sync(lp);
	return TRUE;
}

/*
 * As a call of lp's process returns (knl_lx_syscall), or an interrupt
 * returns to its thread (knl_lx_uret, nowait): while the process is
 * stopped the thread waits here, but for nowait; then the signal let
 * through by its mask with the smallest number is handed over, those
 * sent to the thread first, the frame turned to its handler. ret is
 * what the call answered (what the register holds, for an interrupt);
 * what comes back is the value for the register the call's value goes
 * in.
 */
EXPORT UBINT knl_lx_sig_deliver( T_EXCFRAME *f, LXPRC *lp, BINT ret, BOOL restartable, BOOL nowait )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	due, l, pend, ign, mask;
	UB	info[LX_SIGINFO_SIZE];
	LXSIGACT a;
	INT	sig, ts, code;
	ID	from = 0;
	UBINT	v;

	if ( t == NULL ) {
		return (UBINT)ret;
	}
	for ( ;; ) {
		code = LX_SI_USER;
		l = __atomic_load_n(&t->tpend, __ATOMIC_ACQUIRE) & ~t->mask & lp->lcatch;
		if ( l != 0 ) {
			sig = __builtin_ctzll(l) + 1;
			if ( ( __atomic_fetch_and(&t->tpend, ~LBIT(sig), __ATOMIC_ACQ_REL) & LBIT(sig) ) != 0 ) {
				from = t->tfrom;
				code = LX_SI_TKILL;
				break;
			}
			continue;
		}
		if ( nowait ) {
			pend = 0;
			knl_psx_sig_get(lp->pid, &ign, &mask, &pend);
			due = set_lx(pend) & lp->lcatch;
		} else {
			due = set_lx(knl_psx_sig_due());	/* the stopped process waits in it */
		}
		due |= __atomic_load_n(&lp->lpend, __ATOMIC_ACQUIRE) & lp->lcatch;
		due &= ~t->mask;
		if ( due == 0 ) {
			if ( t->sus ) {
				t->mask = t->sus_mask;	/* came back without one */
				t->sus = FALSE;
				sync(lp);
			}
			return (UBINT)ret;
		}
		sig = __builtin_ctzll(due) + 1;
		ts = lx_ts[( sig < 32 ) ? sig : 0];
		if ( sig < 32 && ts != 0 ) {
			if ( knl_psx_sig_got(ts, &from) ) break;
		} else if ( ( __atomic_fetch_and(&lp->lpend, ~LBIT(sig), __ATOMIC_ACQ_REL) & LBIT(sig) ) != 0 ) {
			from = 0;
			break;
		}
	}
	a = lp->act[sig - 1];
	if ( a.handler <= LX_SIG_IGN ) {
		return (UBINT)ret;		/* changed meanwhile: what the default does was done when it came */
	}

	/* a call a signal broke into, made again after the handler when it asks so */
	if ( ret == -LX_EINTR && restartable && ( a.flags & LX_SA_RESTART ) != 0 ) {
		ret = (BINT)knl_lx_frame_restart(f);
	}

	knl_memset(info, 0, sizeof(info));
	*(INT *)( info + 0 ) = sig;
	*(INT *)( info + 8 ) = ( code == LX_SI_TKILL ) ? LX_SI_TKILL : ( from > 0 ) ? LX_SI_USER : LX_SI_KERNEL;
	*(INT *)( info + 16 ) = from;

	if ( !hand_over(f, lp, t, sig, &a, info, ret, &v) ) {
		return (UBINT)ret;
	}
	return v;
}

/*
 * An interrupt returns to a thread marked for a look (CTXB.lx bit 2:
 * vector.S, int_asm.S, dispatch.S), with interrupts disabled, from the
 * outermost level and with dispatching allowed. The mark is taken
 * away, and a signal let through is handed over as a call's return
 * would, but without waiting: a stop of the process is the kernel's
 * stopping of tasks outside calls (stop_tasks). Only making the frame
 * may wait, for a fault of the stack's pages.
 */
EXPORT void knl_lx_uret( T_EXCFRAME *f )
{
	TCB	*me = knl_ctxtsk;
	LXPRC	*lp;
	UBINT	v, r;

	__atomic_fetch_and(&me->tskctxb.lx, ~(UD)LX_CTXB_SIGCHK, __ATOMIC_ACQ_REL);
	me->svcdepth++;
	enaint(0);
	lp = knl_lx_me();
	if ( lp != NULL && lp == knl_lx_prc[ts_get_pid()] ) {
		r = knl_lx_frame_ret(f);
		v = knl_lx_sig_deliver(f, lp, (BINT)r, FALSE, TRUE);
		if ( v != r ) knl_lx_frame_set_ret(f, v);
	}
	disint();
	me->svcdepth--;
}

/*
 * A fault of a thread that knl_prc_ufault did not put right
 * (knl_el0_fault, design 5.10.10): the signal it is handed to its
 * handler when it has one it lets through; FALSE otherwise, *p_abort
 * the end the process is given then (the signal's default).
 */
EXPORT BOOL knl_lx_fault( T_EXCFRAME *f, UD esr, UD far, INT *p_abort )
{
	LXPRC	*lp = knl_lx_me();
	LXTHR	*t = knl_lx_thr_me();
	UB	info[LX_SIGINFO_SIZE];
	LXSIGACT a;
	INT	sig = 11, code = 0;
	UD	addr = 0;
	UBINT	v, r;

	if ( knl_lx_img_fill((UBINT)far) ) {
		return TRUE;			/* a page of the image read in: the access made again */
	}
	/*
	 * The page may have been put in by another task after knl_prc_ufault
	 * looked: the parent mapping a fork's MAP_SHARED segments into this
	 * child (lx_shm.c), another thread reading the same page of the
	 * image. The page table as it is now decides: a page that is there
	 * and lets the access through makes the fault a spurious one, and
	 * the access is made again, as Linux's fault handler does.
	 */
	if ( knl_prc_ufault((UBINT)far, esr) ) {
		return TRUE;
	}
	knl_lx_fault_sig(f, esr, far, &sig, &code, &addr);
#ifdef LX_TRACE
	if ( knl_lx_traced(lp) ) {
		tm_printf((UB *)"lxt: %d fault: signal %d code %d addr %lx esr %lx far %lx pc %lx\n",
			  ( lp != NULL ) ? (INT)lp->pid : -1, sig, code, (long)addr, (long)esr, (long)far,
			  (long)knl_lx_frame_pc(f));
	}
#endif
	*p_abort = ( sig == 11 ) ? TS_ABORT_FAULT : ( sig == 4 ) ? TS_ABORT_ILL : TS_ABORT_SIG(lx_ts[sig]);
	if ( lp == NULL || t == NULL || lp != knl_lx_prc[ts_get_pid()] ) {
		return FALSE;
	}
	a = lp->act[sig - 1];
	if ( a.handler <= LX_SIG_IGN || ( t->mask & LBIT(sig) ) != 0 ) {
		return FALSE;			/* as Linux: held back or ignored, the default */
	}
	knl_memset(info, 0, sizeof(info));
	*(INT *)( info + 0 ) = sig;
	*(INT *)( info + 8 ) = code;
	*(UD *)( info + 16 ) = addr;
	r = knl_lx_frame_ret(f);
	if ( !hand_over(f, lp, t, sig, &a, info, (BINT)r, &v) ) {
		return FALSE;
	}
	knl_lx_frame_set_ret(f, v);
	return TRUE;
}

/* ---------------------------------------------------------------- the calls */

/*
 * The flags of sa_flags Linux knows (UAPI_SA_FLAGS, the same on x86-64
 * and arm64): the others are cleared, in what is kept and in what is
 * answered, so that a program may see which flags are there (it sets
 * SA_UNSUPPORTED, 0x400, and reads it back cleared). sa_flags is an
 * unsigned long of 64 bits; Bun passes its 32 upper bits all set.
 */
#define LX_SA_EXPOSE_TAGBITS	0x00000800
#define LX_SA_KNOWN	( LX_SA_NOCLDSTOP | LX_SA_NOCLDWAIT | LX_SA_SIGINFO | LX_SA_ONSTACK | LX_SA_RESTART \
			| LX_SA_NODEFER | LX_SA_RESETHAND | LX_SA_EXPOSE_TAGBITS | LX_SA_RESTORER )

EXPORT BINT lx_rt_sigaction( UD sig, UD unew, UD uold, UD sz, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	LXSIGACT n;

	if ( sig == 0 || sig > LX_NSIG || sz != 8 ) return -LX_EINVAL;
	if ( unew != 0 && ( sig == SIGKILL_L || sig == SIGSTOP_L ) ) return -LX_EINVAL;
	if ( unew != 0 && !knl_lx_cpin(&n, unew, sizeof(n)) ) return -LX_EFAULT;
	if ( uold != 0 && !knl_lx_cpout(uold, &lp->act[sig - 1], sizeof(LXSIGACT)) ) return -LX_EFAULT;
	if ( unew != 0 ) {
		n.flags &= LX_SA_KNOWN;
		n.mask &= ~LX_UNCATCH;
		lp->act[sig - 1] = n;
		if ( n.handler == LX_SIG_IGN ) {
			LXTHR	*t;

			(void)__atomic_fetch_and(&lp->lpend, ~LBIT(sig), __ATOMIC_ACQ_REL);
			lk(lp);
			for ( t = lp->thr; t != NULL; t = t->next ) {
				(void)__atomic_fetch_and(&t->tpend, ~LBIT(sig), __ATOMIC_ACQ_REL);
			}
			ulk(lp);
		}
		sync(lp);
	}
	return 0;
}

#define LX_SIG_BLOCK	0
#define LX_SIG_UNBLOCK	1
#define LX_SIG_SETMASK	2

EXPORT BINT lx_rt_sigprocmask( UD how, UD unew, UD uold, UD sz, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	n = 0, m;

	if ( sz != 8 ) return -LX_EINVAL;
	if ( t == NULL ) return -LX_EINVAL;
	if ( unew != 0 ) {
		if ( how > LX_SIG_SETMASK ) return -LX_EINVAL;
		if ( !knl_lx_cpin(&n, unew, sizeof(n)) ) return -LX_EFAULT;
	}
	if ( uold != 0 && !knl_lx_cpout(uold, &t->mask, sizeof(UD)) ) return -LX_EFAULT;
	if ( unew != 0 ) {
		m = ( how == LX_SIG_BLOCK ) ? ( t->mask | n )
		  : ( how == LX_SIG_UNBLOCK ) ? ( t->mask & ~n ) : n;
		t->mask = m & ~LX_UNCATCH;
		sync(t->lp);
	}
	return 0;
}

EXPORT BINT lx_rt_sigpending( UD uset, UD sz, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();
	LXPRC	*lp;
	UD	ign, mask, pend = 0, s;

	if ( sz != 8 ) return -LX_EINVAL;
	if ( t == NULL ) return -LX_EINVAL;
	lp = t->lp;
	if ( lp->vparent == NULL ) (void)knl_psx_sig_get(lp->pid, &ign, &mask, &pend);
	s = ( set_lx(pend) | lp->lpend | t->tpend ) & t->mask;
	return knl_lx_cpout(uset, &s, sizeof(s)) ? 0 : -LX_EFAULT;
}

/* Wait with mask until a signal is handed over: always EINTR, the handler run as it returns */
LOCAL BINT suspend( LXTHR *t, UD mask )
{
	knl_lx_sig_temp(mask);
	while ( !knl_psx_intr() ) {
		(void)knl_lx_nap(t, 100000);
	}
	return -LX_EINTR;
}

EXPORT BINT lx_rt_sigsuspend( UD uset, UD sz, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	m;

	if ( sz != 8 ) return -LX_EINVAL;
	if ( t == NULL ) return -LX_EINVAL;
	if ( !knl_lx_cpin(&m, uset, sizeof(m)) ) return -LX_EFAULT;
	return suspend(t, m);
}

EXPORT BINT lx_pause( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();

	if ( t == NULL ) return -LX_EINVAL;
	return suspend(t, t->mask);
}

EXPORT BINT lx_rt_sigreturn( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	LXTHR	*t = knl_lx_thr_me();
	T_EXCFRAME *f = knl_lx_frame();
	UD	mask = 0, ss[3], sp;
	BINT	r;

	if ( t == NULL || !knl_lx_sig_restore(f, &mask, &r, ss) ) {
#ifdef LX_TRACE
		tm_printf((UB *)"lxt: %d rt_sigreturn: no frame to go back by (sp %lx)\n", (INT)lp->pid,
			  (long)knl_lx_frame_sp(f));
#endif
		(void)ts_ter_prc(lp->pid, TS_ABORT_SIG(TS_SIGSEGV));	/* a frame it cannot go back by */
		return -LX_EFAULT;
	}
	t->mask = mask & ~LX_UNCATCH;

	/* the alternate stack as uc_stack says, when it is not in use (Linux's restore_altstack) */
	sp = knl_lx_frame_sp(f);
	if ( !on_alt(t, sp) ) {
		UW	fl = (UW)ss[1] & ~( LX_SS_AUTODISARM | LX_SS_ONSTACK );

		if ( fl == LX_SS_DISABLE ) {
			t->ss_sp = t->ss_size = 0;
			t->ss_flags = LX_SS_DISABLE;
		} else if ( fl == 0 && ss[2] >= LX_MINSIGSTKSZ ) {
			t->ss_sp = ss[0];
			t->ss_size = ss[2];
			t->ss_flags = 0;
		}
	}
	sync(lp);
	return r;
}

EXPORT BINT lx_sigaltstack( UD unew, UD uold, UD a2, UD a3, UD a4, UD a5 )
{
	LXTHR	*t = knl_lx_thr_me();
	UD	ss[3], sp = knl_lx_frame_sp(knl_lx_frame());
	BOOL	on;

	if ( t == NULL ) return -LX_EINVAL;
	on = on_alt(t, sp);
	if ( unew != 0 && !knl_lx_cpin(ss, unew, sizeof(ss)) ) return -LX_EFAULT;
	if ( uold != 0 ) {
		UD	o[3];

		o[0] = t->ss_sp;
		o[1] = ( t->ss_size == 0 ) ? LX_SS_DISABLE : on ? LX_SS_ONSTACK : 0;
		o[2] = t->ss_size;
		if ( !knl_lx_cpout(uold, o, sizeof(o)) ) return -LX_EFAULT;
	}
	if ( unew != 0 ) {
		UW	fl = (UW)ss[1] & ~LX_SS_AUTODISARM;

		if ( on ) return -LX_EPERM;
		if ( fl == LX_SS_DISABLE ) {
			t->ss_sp = t->ss_size = 0;
			t->ss_flags = LX_SS_DISABLE;
		} else if ( fl != 0 ) {
			return -LX_EINVAL;
		} else if ( ss[2] < LX_MINSIGSTKSZ ) {
			return -LX_ENOMEM;
		} else {
			t->ss_sp = ss[0];
			t->ss_size = ss[2];
			t->ss_flags = 0;
		}
	}
	return 0;
}

LOCAL BINT kill_errno( ER er )
{
	switch ( er ) {
	  case E_NOEXS:	return -LX_ESRCH;
	  case E_OACV:	return -LX_EPERM;
	  case E_PAR:	return -LX_EINVAL;
	  default:	return ( er < E_OK ) ? knl_lx_errno(er) : 0;
	}
}

/*
 * A Linux-only signal to process pid: pending in its table, a wait it is
 * in given up when it catches it; ending it when nothing catches, holds
 * back or ignores it (its default)
 */
LOCAL BINT kill_lx_only( ID pid, INT sig )
{
	LXPRC	*lp = ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;
	UD	h;

	if ( lp == NULL || lp->vparent != NULL ) {
		return 0;			/* nothing of a Linux process to come to */
	}
	h = lp->act[sig - 1].handler;
	if ( h == LX_SIG_IGN ) {
		return 0;
	}
	if ( h == LX_SIG_DFL && ( all_masked(lp) & LBIT(sig) ) == 0 ) {
		return kill_errno(ts_ter_prc(pid, TS_ABORT_LXSIG(sig)));
	}
	(void)__atomic_fetch_or(&lp->lpend, LBIT(sig), __ATOMIC_ACQ_REL);
	knl_psx_poke(pid);
	knl_lx_sig_kick(pid, NULL);
	return 0;
}

EXPORT BINT lx_kill( UD upid, UD usig, UD a2, UD a3, UD a4, UD a5 )
{
	INT	pid = (INT)upid, sig = (INT)usig, ts;
	ER	er;

	if ( sig < 0 || sig > LX_NSIG ) return -LX_EINVAL;
	if ( pid == -1 ) return -LX_ESRCH;		/* every process: not taken (design 5.10.7) */
	ts = knl_lx_sig_ts(sig);
	if ( sig == 0 || ts != 0 ) {
		return kill_errno(ts_kil_prc((ID)pid, ts));
	}
	if ( pid <= 0 ) return -LX_EINVAL;		/* a group: only the kernel's numbers */
	er = ts_kil_prc((ID)pid, 0);			/* there, and allowed */
	if ( er < E_OK ) return kill_errno(er);
	return kill_lx_only((ID)pid, sig);
}

/* The thread numbered tid, NULL when there is none */
LOCAL LXTHR *thr_of( ID tid )
{
	LXPRC	*lp;
	LXTHR	*t, *found = NULL;

	if ( tid > 0 && tid < CNF_PID_MAX ) {
		lp = knl_lx_prc[tid];
		if ( lp == NULL ) return NULL;
		lk(lp);
		for ( t = lp->thr; t != NULL; t = t->next ) {
			if ( t->tid == tid ) {
				found = t;
				break;
			}
		}
		ulk(lp);
		return found;
	}
	if ( tid > LX_TID_BASE && tid <= LX_TID_BASE + NUM_TSKID ) {
		t = knl_lx_thr[tid - LX_TID_BASE - 1];
		if ( t != NULL && t->tid == tid ) return t;
	}
	return NULL;
}

/*
 * A signal to one thread (design 5.10.10): with a handler, pending in
 * that thread; ignored, nothing; by default, what it does to the process
 */
LOCAL BINT kill_thread( ID tgid, ID tid, INT sig )
{
	LXTHR	*t;
	LXPRC	*lp;
	ID	pid;
	ER	er;

	if ( tid <= 0 || ( tgid != 0 && tgid <= 0 ) ) return -LX_EINVAL;
	if ( sig < 0 || sig > LX_NSIG ) return -LX_EINVAL;
	t = thr_of(tid);
	if ( t == NULL ) {
		/* a process that is not Linux's: its number is the thread's */
		if ( tid < CNF_PID_MAX && ( tgid == 0 || tgid == tid ) && knl_lx_prc[tid] == NULL ) {
			return lx_kill((UD)tid, (UD)sig, 0, 0, 0, 0);
		}
		return -LX_ESRCH;
	}
	lp = t->lp;
	pid = lp->pid;
	if ( tgid != 0 && tgid != pid ) return -LX_ESRCH;
	er = ts_kil_prc(pid, 0);			/* there, and allowed */
	if ( er < E_OK ) return kill_errno(er);
	if ( sig == 0 ) return 0;
	if ( lp->act[sig - 1].handler == LX_SIG_IGN ) return 0;
	if ( lp->act[sig - 1].handler == LX_SIG_DFL || lp->vparent != NULL ) {
		return lx_kill((UD)pid, (UD)sig, 0, 0, 0, 0);
	}
	t->tfrom = ts_get_pid();
	(void)__atomic_fetch_or(&t->tpend, LBIT(sig), __ATOMIC_ACQ_REL);
	knl_lx_sig_kick(pid, t);
	return 0;
}

EXPORT BINT lx_tkill( UD tid, UD sig, UD a2, UD a3, UD a4, UD a5 )
{
	return kill_thread(0, (ID)(INT)tid, (INT)sig);
}

EXPORT BINT lx_tgkill( UD tgid, UD tid, UD sig, UD a3, UD a4, UD a5 )
{
	if ( (INT)tgid <= 0 ) return -LX_EINVAL;
	return kill_thread((ID)(INT)tgid, (ID)(INT)tid, (INT)sig);
}

EXPORT BINT lx_alarm( UD sec, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	INT	left = ts_sig_alm(( sec > 0x3FFFFF ) ? 0x3FFFFF * 1000U : (UINT)sec * 1000U);

	return ( left > 0 ) ? ( left + 999 ) / 1000 : 0;
}

/*
 * setitimer and getitimer: ITIMER_REAL is the process's alarm clock
 * (ts_sig_alm, in milliseconds), the same one alarm sets. A repeating
 * timer (it_interval not 0) and the timers of CPU time (ITIMER_VIRTUAL,
 * ITIMER_PROF) the POSIX layer does not have: EINVAL rather than a timer
 * that does not do what was asked.
 */
#define LX_ITIMER_REAL		0
#define LX_ITIMER_MS_MAX	0x7FFFFFFFU

LOCAL void itv_of( INT left_ms, D v[4] )
{
	v[0] = 0;
	v[1] = 0;
	v[2] = ( left_ms > 0 ) ? left_ms / 1000 : 0;
	v[3] = ( left_ms > 0 ) ? ( left_ms % 1000 ) * 1000 : 0;
}

EXPORT BINT lx_getitimer( UD which, UD uold, UD a2, UD a3, UD a4, UD a5 )
{
	D	v[4];
	INT	left;

	if ( which != LX_ITIMER_REAL ) return -LX_EINVAL;
	left = ts_sig_alm(0);			/* taken to be read, and put back as it was */
	if ( left > 0 ) (void)ts_sig_alm((UINT)left);
	itv_of(left, v);
	return knl_lx_cpout(uold, v, sizeof(v)) ? 0 : -LX_EFAULT;
}

EXPORT BINT lx_setitimer( UD which, UD unew, UD uold, UD a3, UD a4, UD a5 )
{
	D	nv[4] = { 0, 0, 0, 0 }, ov[4];
	UD	ms;
	INT	left;

	if ( which != LX_ITIMER_REAL ) return -LX_EINVAL;
	if ( unew != 0 && !knl_lx_cpin(nv, unew, sizeof(nv)) ) return -LX_EFAULT;
	if ( nv[0] < 0 || nv[1] < 0 || nv[1] >= 1000000 || nv[2] < 0 || nv[3] < 0 || nv[3] >= 1000000 ) {
		return -LX_EINVAL;
	}
	if ( nv[0] != 0 || nv[1] != 0 ) return -LX_EINVAL;	/* repeating: not offered */
	ms = (UD)nv[2] * 1000ULL + ( (UD)nv[3] + 999ULL ) / 1000ULL;	/* never shorter than asked */
	if ( ms > LX_ITIMER_MS_MAX ) ms = LX_ITIMER_MS_MAX;
	left = ts_sig_alm((UINT)ms);
	if ( uold != 0 ) {
		itv_of(left, ov);
		if ( !knl_lx_cpout(uold, ov, sizeof(ov)) ) return -LX_EFAULT;
	}
	return 0;
}
