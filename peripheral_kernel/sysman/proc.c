/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	proc.c
 *	Process management (design 9.4, 9.5, 9.11).
 *
 *	A process owns an address space, a main task that runs at
 *	protection level 3 in that space, the tasks it makes there, the
 *	objects of the core it makes (semaphores, event flags, mutexes,
 *	message buffers; design 9.7) and the resources the space holds.
 *	When the process ends, its tasks are stopped, its objects deleted,
 *	the space is taken down and every page it mapped is returned; the
 *	control block stays behind holding the exit code until a parent
 *	collects it.
 *
 *	A task of the process inside a call of the files, the sockets, the
 *	objects, drawing, the windows or its own devices is not stopped
 *	there (knl_prc_call_enter): the process is marked to end, and the
 *	last of its tasks to come out of such a call finishes it
 *	(prc_finish). Whichever way it ends -- by its own ts_ext_prc, by
 *	ts_ter_prc, by a fault -- it ends there.
 *
 *	A process that does not come out of such a call -- its task waits
 *	in a driver for a device that is slow to answer -- is ended in two
 *	more steps when it is ended from the keyboard a second time
 *	(knl_prc_kill, design 5.5.4): the waits that only wait for something
 *	to happen are cut, and its tasks in the program are stopped there.
 *	A task inside a call of any class is still not stopped: it ends as
 *	it comes out, as a Linux task ends at its next return from the
 *	kernel. One that never comes out is counted and said, not stopped:
 *	stopped, it would leave the kernel's locks held and what they guard
 *	half changed. execve has the process's other tasks go the same way
 *	(exec_alone).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/fs.h>
#include <ts/tsfs.h>
#include <ts/ob.h>
#include <ts/so.h>
#include <ts/wm.h>
#include <ts/umem.h>
#include <ts/gpu.h>
#include <ts/ser.h>
#include <ts/usb.h>
#include <ts/psx.h>
#include <ts/sbx.h>
#include "pfalloc.h"
#include "space.h"
#include "lx/lx.h"
#include "umem.h"
#include "../obj/obj.h"
#include "cpu_ufault.h"
#include <ts/dlog.h>

IMPORT INT knl_prc_pri_nice( PRI pri );	/* below: the nice value of a priority */

#define PRC_END_FORCE_MS	3000	/* the machine going off: for those ended by force to be gone */

#define PRC_DEFAULT_STKSZ	(64 * 1024)
#define PRC_TSK_STKMAX		(1024 * 1024)	/* the most user stack a task of a process asks for */
#define PRC_ARG_VA		0x0000000000300000ULL	/* start-up argument page */
#define TSK_STOP_TRIES		200		/* ms to wait for a task to leave another processor */
#define PRC_KILL_WAIT		1000		/* ms its tasks are given to come out once their waits are cut */
#define PRC_KILL_STEP		50
#define PRC_WR_MAX		16		/* stretches written by calls under way kept for fork (T_PCB wr) */

typedef struct {
	ID	pid;
	ID	ppid;
	UINT	state;
	INT	exitcd;
	ID	maintsk;
	PRI	basepri;		/* the main task's first: no task of it goes above */
	INT	nice;			/* Linux's nice value (knl_prc_set_nice): the base priority's in the time-shared band */
	T_SPACE	space;
	UD	entry;
	UD	brk;
	UD	memsz;			/* bytes mapped, for ts_ref_prc */
	void	*ustk_base;
	UD	ustk_npages;
	ID	flgid;			/* set when the process ends */
	TS_UUID	uuid;			/* the process as a real object (design 18.8) */
	TS_UUID	prog;			/* the program object it was started from, or 0 */
	UB	file[TS_FLT_FILE];	/* the file it was started from, its last part */
	UB	role[TS_PRC_ROLE];	/* its role among its program's processes (knl_prc_set_role), "" none */
	SZ	argsz;			/* bytes of the start-up argument, 0 for none */
	BOOL	sys;			/* the system needs it (TS_PRC_SYSTEM) */
	BOOL	withpar;		/* ends when its parent does (TS_PRC_WITHPARENT) */
	ID	par_pid;		/* that parent, and which process under its number */
	UW	par_gen;
	/*
	 * The groups of calls it is shut out of and how a call of them goes
	 * (include/ts/sbx.h, knl_prc_set_sbx): written under the lock, read
	 * by the gateway without it, as one word
	 */
	UW	sbx;
	UW	sbx_broke;		/* a call shut out met inside a call: it ends as that returns */
	/* the calls turned away, in all and per group, and the last one's code: atomic adds, 0 at its start */
	UW	sbx_ref_total;
	UW	sbx_ref_grp[TS_SBX_NGROUP];
	UW	sbx_ref_last;

	/*
	 * The sockets it may hold at once, soft and hard (include/ts/so.h,
	 * knl_prc_so_setlimit), its parent's when it is made: written under
	 * the lock
	 */
	INT	so_cur, so_max;

	/* message queue (design 9.9), made on first use */
	T_TSMSG	*msgq;
	INT	msg_head, msg_tail;
	ID	msg_free;		/* room in the queue */
	ID	msg_used;		/* messages waiting */

	/*
	 * Calls of its tasks under way into the file layer, the objects,
	 * the network stack, drawing or the windows (each task's own count is its TCB's svcin);
	 * whether the process is to end, which it does when the last of
	 * them has come out; and whether a task is finishing it
	 * (knl_prc_call_enter, prc_mark, prc_finish).
	 *
	 * incall and ending are read and written with atomic operations,
	 * in sequential consistency, without the table's lock: a call
	 * counts itself in and then looks at ending, and prc_mark sets
	 * ending and then looks at incall, so that of a call coming in and
	 * the process being marked at once, at least one sees the other
	 * (the call goes out again, or the marking leaves the finishing to
	 * the call). Everything else of the end is decided under the lock.
	 */
	INT	incall;
	/*
	 * Of those calls, the ones that have lent a device the kernel's
	 * view of the process's pages (knl_prc_dma; each task's own mark is
	 * its TCB's svcdma). A page the process takes away is held back
	 * only while this is not 0 (umem.c): a call that only waits, or
	 * reaches the process's memory through its own mapping, does not
	 * keep any (design 5.6.1).
	 */
	INT	indma;
	BOOL	ending;
	BOOL	finishing;
	UD	end_at;			/* ns (monotonic) it was marked to end */

	/*
	 * Its end told (prc_finish), and its tasks and space given back
	 * (prc_release, by prc_reaper or the collector): from then on it is
	 * PS_ZOMBIE, the control block with the exit code waiting for
	 * ts_wai_prc.
	 */
	BOOL	told;
	UD	told_at;		/* ns (monotonic) its end was told */
	/*
	 * Its finishing task still telling the end (prc_finish): to the
	 * watchers, the pidfds and the parent's SIGCHLD. Until it is done
	 * nobody releases the process, for that would stop the task in the
	 * middle of a wake it has begun -- a waiter marked woken whose
	 * semaphore is never signalled, so that later wakes pass it by.
	 */
	BOOL	telling;
	BOOL	released;
	UD	zombie_at;		/* ns (monotonic) it became PS_ZOMBIE */
	INT	waiters;		/* ts_wai_prc waiting for it now */

	/*
	 * Ended by force (knl_prc_kill): its waits were cut and its tasks
	 * in the program stopped there. A task inside a call is never
	 * stopped: it ends as it comes out of the call (knl_prc_call_leave).
	 * stuck is how many were still inside when the force was used,
	 * for the record.
	 */
	BOOL	killed;
	INT	stuck;
	UW	stuck_wait;		/* the wait (TTW_*) one of them was in then, 0 running */
	ID	stuck_wid;		/* and the object it waited for */

	/*
	 * The task that makes the process run another program (execve,
	 * exec_others_go), 0 for none: the process's other tasks are let
	 * into no call meanwhile, and those inside one end as they come out.
	 */
	volatile ID	zap_by;

	/*
	 * The kernel met an address of the process that was not there
	 * while it worked for it (knl_prc_kfault), at kfault_va, or
	 * touched a page of it there without opening the way (kfault_pan,
	 * knl_prc_kpan); the process ends as the call returns.
	 */
	volatile BOOL	kfault;
	BOOL	kfault_pan;
	UBINT	kfault_va;
	UD	kfault_esr, kfault_elr, kfault_lr;	/* the exception, and where the kernel was */

	/*
	 * The stretches the kernel was let write (knl_prc_user_ok) for the
	 * Linux calls of the process's tasks still under way, for fork: a
	 * page of them is copied for the child at once and stays the
	 * process's own and writable (knl_space_copy), as Linux does with a
	 * page pinned for I/O, for a call that waits and then writes it (a
	 * read of a pipe) would otherwise find it read-only and shared, and
	 * the kernel's own write does not copy a page (knl_prc_kfault).
	 * wr_all when there was no room for one: every page then.
	 * wr_forking while fork looks at them: a stretch added meanwhile
	 * waits for the fork to end, and finds its pages shared. Under
	 * wr_lock; a task's ones go as its call ends (knl_prc_wr_end).
	 */
	struct {
		ID	tsk;
		UBINT	va, end;
	}	wr[PRC_WR_MAX];
	INT	nwr;
	BOOL	wr_all;
	BOOL	wr_forking;

	/* the reservations and pages it asked for (design 9.8.1, umem.c) */
	T_UMEM	*umem;

	/* the shared image of its program its space maps (elf.c), NULL for none */
	void	*img;

	/* where a fault of its own goes (ts_def_flt), 0 for none: the process ends */
	UD	flt_entry;
	UH	flt_told;		/* how many of those faults the console was told of */
	UD	nflt[3];		/* faults put right by knl_prc_ufault: copied (shared since
					   fork), there already, given a page or turned (knl_umem_fault) */

	/*
	 * What a POSIX program has of a process (design 5.8, include/ts/psx.h):
	 * its group and session, the terminal its session has (-1 none), the
	 * signals it catches, ignores and holds back and those come and not
	 * yet handed over, where they are handed over, whether it is stopped
	 * (and whether its parent has heard so), the descriptors it was given
	 * when it was started, and when it is to be sent SIGALRM.
	 */
	ID	pgid, sid;
	INT	ctty;
	volatile UD sig_pend;
	UD	sig_catch, sig_ign, sig_mask;
	UD	sig_entry;
	UW	sig_chld;		/* a Linux process's SIGCHLD flags (PSX_CHLD_*, design 5.10.10), 0 others */
	BOOL	sus_restore;		/* ts_sig_sus: the mask to put back after the handler */
	UD	sus_mask;
	ID	sig_from[TS_NSIG];	/* who sent each pending one, 0 the kernel */
	volatile BOOL stopping;		/* to stop: its tasks stop as they come out of calls */
	BOOL	stopped;
	INT	stopsig;
	BOOL	stop_new, cont_new;	/* not yet told to a waiter */
	INT	*inh;			/* descriptors it was given (ts_spn_prc) */
	INT	ninh;
	UD	alarm_at;		/* ns (monotonic), 0 none */
	UD	start_at;		/* ns (monotonic) it was made: Linux's starttime (proc's stat) */

	/*
	 * A number set aside for a Linux vfork child (knl_prc_reserve): no
	 * space and no task of its own until the child's execve starts a
	 * program into it (cre_prc), or its end told when the child ends
	 * first (knl_prc_reserved_end).
	 */
	BOOL	rsv;

	BOOL	used;
	UW	gen;			/* which process under this number: a waiter looks again by it */
	QUEUE	link;			/* in prc_all */
} T_PCB;

/*
 * The processes there are. A control block is made when its process is
 * and freed when the process is collected; it is found by its number,
 * by its ASID (the space the running task is on), or by walking them
 * all. The two tables are written under prc_mtxid; the one by ASID is
 * also read without it, by the exception handler, which finds there
 * only a block that stays while a task of its process runs.
 */
LOCAL T_PCB	*prc_by_pid[CNF_PID_MAX];
LOCAL T_PCB	*prc_by_asid[ASID_MAX + 1];
LOCAL QUEUE	prc_all;
LOCAL INT	prc_count = 0;
LOCAL UW	prc_gen = 0;
LOCAL ID	prc_mtxid = 0;
LOCAL ID	prc_next_pid = 1;
LOCAL ID	prc_init_pid = 0;	/* the init process, 0 while there is none */
LOCAL ID	prc_reaper_tid = 0;	/* gives back what an ended process held (prc_reaper) */

/*
 * The process table's lock taken. In the UI tests' builds the takes are
 * counted, and those that had to wait for it (knl_prc_lock_stat).
 */
#ifdef USE_UITEST
LOCAL volatile UD	prc_lock_takes = 0, prc_lock_waits = 0;

EXPORT void knl_prc_lock_stat( UD *p_takes, UD *p_waits )
{
	*p_takes = __atomic_load_n(&prc_lock_takes, __ATOMIC_RELAXED);
	*p_waits = __atomic_load_n(&prc_lock_waits, __ATOMIC_RELAXED);
}

LOCAL void prc_lock( void )
{
	__atomic_fetch_add(&prc_lock_takes, 1, __ATOMIC_RELAXED);
	if ( tk_loc_mtx(prc_mtxid, TMO_POL) < E_OK ) {
		__atomic_fetch_add(&prc_lock_waits, 1, __ATOMIC_RELAXED);
		tk_loc_mtx(prc_mtxid, TMO_FEVR);
	}
}
#else
#define prc_lock()	tk_loc_mtx(prc_mtxid, TMO_FEVR)
#endif

#define PCB_OF(q)	( (T_PCB *)( (UB *)(q) - offsetof(T_PCB, link) ) )

#define INCALL(p)	__atomic_load_n(&(p)->incall, __ATOMIC_SEQ_CST)
#define INDMA(p)	__atomic_load_n(&(p)->indma, __ATOMIC_SEQ_CST)
#define ENDING(p)	__atomic_load_n(&(p)->ending, __ATOMIC_SEQ_CST)
/* Another task of p makes it run another program: the task tid is to go (exec_alone) */
#define ZAPPED(p, tid)	( (p)->zap_by != 0 && (p)->zap_by != (tid) )
#define FOR_EACH_PCB(p, q) \
	for ( (q) = prc_all.next; (q) != &prc_all && ( ( (p) = PCB_OF(q) ) != NULL ); (q) = (q)->next )

#define PRC_FLG_EXIT	0x0001
#define PRC_FLG_CHILD	0x0002		/* a child ended, stopped or went on */
#define PRC_FLG_SIG	0x0004		/* a signal came to be handed over */
#define PRC_FLG_TOLD	0x0008		/* its end told to the last (telling over) */

/* ---------------------------------------------------------------- helpers */

LOCAL T_PCB *pid_to_pcb( ID pid )
{
	return ( pid > 0 && pid < CNF_PID_MAX ) ? prc_by_pid[pid] : NULL;
}

/* The process whose space ttbr0 is */
LOCAL T_PCB *ttbr0_to_pcb( UD ttbr0 )
{
	T_PCB	*p = prc_by_asid[knl_mmu_root_asid(ttbr0)];

	return ( p != NULL && p->used && p->space.ttbr0 == ttbr0 ) ? p : NULL;
}

/*
 * The process the calling task belongs to, found through the space its
 * TTBR0 names. Kernel tasks and the system process give NULL. The task
 * is read once, as the processor's own (knl_self_ctxtsk): with
 * interrupts enabled, two reads could each be of another processor's.
 */
LOCAL T_PCB *cur_pcb( void )
{
	TCB	*me = knl_self_ctxtsk();

	if ( me == NULL ) {
		return NULL;
	}
	return ttbr0_to_pcb(me->tskctxb.ttbr0);
}

#define PRC_REAPER_PRI		12	/* above the programs, so that what ended goes back soon */
#define PRC_REAP_WAIT		2000	/* ms its last task is given to become dormant */
#define PRC_REAP_BATCH		32	/* ended processes looked at in one round */
#define PRC_REAP_SOON		5	/* ms to the next round while some has not ended itself yet */
#define PRC_ORPHAN_KEEP_MS	60000	/* an ended process nobody can collect is kept this long */
#define PRC_ORPHAN_MAX		512	/* and no more of them than this, the oldest going first */
#define PRC_ORPHAN_MIN_MS	2000	/* but none sooner than this, however many there are */
#define PRC_REAP_TICK		1000	/* ms between looks while any is kept */

/*
 * How long an ended process that nobody can collect is kept for one who
 * still asks for its exit code (ts_wai_prc, ts_ref_prc); the tests make
 * it shorter.
 */
EXPORT UW	knl_prc_orphan_ms = PRC_ORPHAN_KEEP_MS;

LOCAL void prc_reaper( INT stacd, void *exinf );
LOCAL void prc_memlog( INT stacd, void *exinf );
LOCAL void prc_free( T_PCB *p );

#define PRC_MEMLOG_PRI		12	/* above the programs, so that a busy machine still tells */

EXPORT ER knl_proc_init( void )
{
	T_CMTX	cmtx;

	if ( prc_mtxid > 0 ) {
		return E_OK;
	}
	QueInit(&prc_all);

	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	prc_mtxid = tk_cre_mtx(&cmtx);
	if ( prc_mtxid <= 0 ) {
		return (ER)prc_mtxid;
	}

	{
		T_CTSK	ctsk;
		ID	memlog_tid;

		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = (FP)prc_reaper;
		ctsk.itskpri = PRC_REAPER_PRI;
		ctsk.stksz   = 8 * 1024;
		prc_reaper_tid = tk_cre_tsk(&ctsk);
		if ( prc_reaper_tid <= 0 || tk_sta_tsk(prc_reaper_tid, 0) < E_OK ) {
			DLOG(SYS, (UB*)"TessronOS: no task to give back what ended processes held (%d)\n",
				  prc_reaper_tid);
			prc_reaper_tid = 0;	/* their collectors do it, as before */
		}

		/* the memory of the processes is only told on the console: no task without DLOG=sys */
		if ( DLOG_ON(SYS) ) {
			ctsk.exinf   = NULL;
			ctsk.tskatr  = TA_HLNG | TA_RNG0;
			ctsk.task    = (FP)prc_memlog;
			ctsk.itskpri = PRC_MEMLOG_PRI;
			ctsk.stksz   = 8 * 1024;
			memlog_tid = tk_cre_tsk(&ctsk);
			if ( memlog_tid <= 0 || tk_sta_tsk(memlog_tid, 0) < E_OK ) {
				DLOG(SYS, (UB*)"TessronOS: no task to tell the processes' memory (%d)\n", memlog_tid);
			}
		}
	}
	if ( knl_psx_init() < E_OK ) {
		DLOG(SYS, (UB*)"TessronOS: no task to send SIGALRM\n");
	}

	return E_OK;
}

/*
 * The objects of the core a process made, deleted: as the process,
 * so that the core deletes only what is still its own, whatever became
 * of an ID since it was listed.
 */
#define OWN_BATCH	16

LOCAL void tk_objs_end( ID pid )
{
	ID	ids[OWN_BATCH];
	INT	kind, n, i, round;

	for ( kind = TK_OWN_SEM; kind <= TK_OWN_MBF; kind++ ) {
		for ( round = 0; round < TS_PRC_SEM_MAX / OWN_BATCH + 8; round++ ) {
			n = knl_own_list(kind, pid, ids, OWN_BATCH);
			if ( n <= 0 ) {
				break;
			}
			knl_svc_own(pid);
			for ( i = 0; i < n && i < OWN_BATCH; i++ ) {
				switch ( kind ) {
				  case TK_OWN_SEM:	(void)tk_del_sem(ids[i]);	break;
				  case TK_OWN_FLG:	(void)tk_del_flg(ids[i]);	break;
				  case TK_OWN_MTX:	(void)tk_del_mtx(ids[i]);	break;
				  default:		(void)tk_del_mbf(ids[i]);	break;
				}
			}
			knl_svc_own(0);
		}
	}
}

IMPORT void knl_dp_prc_end( ID pid );		/* svc_gate.c: its environments of memory */
IMPORT void knl_obmem_prc_end( ID pid );	/* obj/obmem.c: the shared memory mapped into it */

/*
 * What a process has open in the layers above -- its keys to objects,
 * the windows it made, its environments of memory to draw in, its
 * files, its sockets and its BOs of the GPU -- and the objects of the
 * core it made.
 * Closed as it ends, on whichever path it ends by; closing twice is
 * harmless.
 */

LOCAL void prc_close_all( ID pid )
{
	if ( pid <= 0 ) {
		return;
	}
	knl_lx_prc_end(pid);		/* its Linux descriptors: those of the file layer go below */
	knl_ob_prc_end(pid);
	knl_obmem_prc_end(pid);		/* after its keys: what only it held then goes */
	knl_wmobj_prc_end(pid);
	knl_dp_prc_end(pid);
	knl_fs_prc_end(pid);
	knl_so_prc_end(pid);
	knl_gpu_prc_end(pid);
	knl_sr_prc_end(pid);
	knl_us_prc_end(pid);
	tk_objs_end(pid);
}

/*
 * The locks of the kernel's layers each task holds whose holding the
 * core does not know of or does not undo as the task stops -- a
 * volume's, the USB manager's, the input layer's, a disk's, the network
 * stack's --, counted by the layers as they take and give them back.
 * A task of the system that is stopped from outside (the desktop's, as
 * it is started again, fquit.c) is stopped only while it holds none.
 */
LOCAL INT	tsk_klocks[CNF_MAX_TSKID];

EXPORT void knl_klock_hold( INT d )
{
	ID	tid = tk_get_tid();

	if ( tid > 0 && tid <= CNF_MAX_TSKID ) {
		(void)__atomic_add_fetch(&tsk_klocks[tid - 1], d, __ATOMIC_SEQ_CST);
	}
}

EXPORT INT knl_klock_held( ID tid )
{
	return ( tid > 0 && tid <= CNF_MAX_TSKID ) ? __atomic_load_n(&tsk_klocks[tid - 1], __ATOMIC_SEQ_CST) : 0;
}

/* The message queue's semaphore each task waits for in ts_snd_msg or ts_rcv_msg, 0 none (msg_sem_wait) */
LOCAL ID	msg_wsem[CNF_MAX_TSKID];

/*
 * Whether task tid holds a mutex. The core gives a mutex back when its
 * holder is made dormant, but what the mutex guards is left as the
 * holder left it; a task is looked at with this only once it is
 * suspended and off its processor.
 */
EXPORT BOOL knl_tsk_holds_mtx( ID tid )
{
	TCB	*t = knl_tsk_tcb(tid);

	return (BOOL)( t != NULL && t->mtxlist != NULL );
}

/*
 * A task of a process made dormant, but only where that leaves nothing
 * of the kernel half done. The task is suspended first and looked at
 * once it is off its processor, so that it cannot go into a call between
 * the look and the stop. HALT_USER: only in the program (no call of any
 * class under way, svcdepth and svcin 0). HALT_CALL: also in a call the
 * process's end does not wait for (svcin 0): the calls of the process's
 * own objects, of the process layer and of the monitor, which hold no
 * lock the core does not give back as the task stops. A task found
 * inside is resumed as it was and left to come out by itself; TRUE when
 * the task is dormant. Not the calling task.
 */
#define HALT_USER	TRUE
#define HALT_CALL	FALSE

LOCAL BOOL others_inside( T_PCB *p, ID self );

LOCAL BOOL tsk_inside( TCB *t, BOOL user_only )
{
	if ( __atomic_load_n(&t->svcin, __ATOMIC_SEQ_CST) > 0 ) {
		return TRUE;
	}
	return user_only && __atomic_load_n(&t->svcdepth, __ATOMIC_SEQ_CST) > 0;
}

LOCAL BOOL tsk_halt( ID tid, BOOL user_only )
{
	TCB	*t = knl_tsk_tcb(tid);
	T_RTSK	r;
	INT	n;

	for ( n = 0; n < TSK_STOP_TRIES; n++ ) {
		if ( tk_ref_tsk(tid, &r) < E_OK || r.tskstat == TTS_DMT ) {
			return TRUE;
		}
		if ( t == NULL ) {
			return FALSE;
		}
		if ( tsk_inside(t, user_only) ) {
			if ( user_only ) {
				return FALSE;
			}
			tk_dly_tsk(1);		/* going out of a call it was refused */
			continue;
		}
		if ( tk_sus_tsk(tid) < E_OK ) {
			tk_dly_tsk(1);
			continue;
		}
		/* still on another processor: it is taken off at its next dispatch */
		if ( tk_ref_tsk(tid, &r) >= E_OK && ( r.tskstat & TTS_RUN ) != 0 ) {
			(void)tk_rsm_tsk(tid);
			tk_dly_tsk(1);
			continue;
		}
		if ( tsk_inside(t, user_only) ) {
			(void)tk_rsm_tsk(tid);
			if ( user_only ) {
				return FALSE;
			}
			tk_dly_tsk(1);
			continue;
		}
		if ( tk_ter_tsk(tid) >= E_OK ) {
			return TRUE;
		}
		(void)tk_rsm_tsk(tid);
		tk_dly_tsk(1);
	}
	return FALSE;
}

/*
 * The waits of a task that only wait for something to happen -- an
 * event flag, a message buffer, a mailbox or a sleep -- cut
 * (tk_rel_wai): the call it is in sees E_RLWAI and comes out. A wait
 * for a semaphore or a mutex is left: some of the kernel's layers keep
 * their locks in semaphores and go on as if they had the lock when the
 * wait ends, so cutting it would let two into what the lock guards; a
 * message queue's semaphore (msg_sem_wait) is no lock and is cut. A
 * delay (tk_dly_tsk) is left too: it ends by itself, and in the layers
 * it is the step of a loop that looks at a device until it has done or
 * a count of steps has run out, so cutting steps would end the loop
 * before its time while the device still reads or writes the buffer.
 * A wait for a device on an event flag or a sleep sees E_RLWAI as not
 * done and waits again (docs/design 5.5.4).
 */
#define TTW_CUT	( TTW_SLP | TTW_FLG | TTW_MBX | TTW_SMBF | TTW_RMBF )

LOCAL BOOL tsk_cut_wait( ID tid )
{
	T_RTSK	r;

	if ( tk_ref_tsk(tid, &r) < E_OK || ( r.tskstat & TTS_WAI ) == 0 ) {
		return FALSE;
	}
	if ( r.tskwait == TTW_SEM && tid > 0 && tid <= CNF_MAX_TSKID && r.wid > 0
	  && r.wid == __atomic_load_n(&msg_wsem[tid - 1], __ATOMIC_SEQ_CST) ) {
		return (BOOL)( tk_rel_wai(tid) >= E_OK );	/* a message queue's: only waits (msg_sem_wait) */
	}
	return (BOOL)( ( r.tskwait & TTW_CUT ) != 0 && ( r.tskwait & ~TTW_CUT ) == 0
		    && tk_rel_wai(tid) >= E_OK );
}

/*
 * Release everything a process holds except the control block itself:
 * its tasks, then the space. A task that could not be deleted keeps
 * the space: its stack is in it, and it would be given back into
 * tables that were gone.
 */
LOCAL void prc_release( T_PCB *p )
{
	ID	tids[TS_PRC_TSK_MAX];
	INT	n, i, left = 0;

	if ( p->released ) {
		return;
	}
	p->released = TRUE;
	n = knl_own_list(TK_OWN_TSK, p->pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		(void)tsk_halt(tids[i], HALT_CALL);
		if ( tk_del_tsk(tids[i]) < E_OK ) {
			left++;
		}
	}
	p->maintsk = 0;
	/* The stacks and the program pages all live in the space, so taking
	   the space down returns them together. */
	if ( left == 0 ) {
		knl_space_delete(&p->space);
		knl_umem_free(&p->umem);
		knl_elf_img_put(p->img);	/* after the space: the pages it shares are mapped no more */
		p->img = NULL;
	} else {
		DLOG(SYS, (UB*)"TessronOS: pid %d left %d task(s) behind: its space is kept\n",
			  p->pid, left);
		knl_umem_free(&p->umem);
	}
	p->ustk_base = NULL;
	p->memsz = 0;
}

/* Whether every task the process pid still has is dormant */
LOCAL BOOL prc_quiet( ID pid )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_RTSK	r;
	INT	n, i;

	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		if ( tk_ref_tsk(tids[i], &r) >= E_OK && r.tskstat != TTS_DMT ) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * What a process held once its end has been told -- its tasks and its
 * space -- given back without waiting for its collector, which may be
 * long in coming, or never come for one the kernel started. The task
 * that finished it goes on only to end itself (tk_ext_tsk); it is given
 * a moment to do so, so that it is deleted dormant rather than stopped.
 * The process is PS_ZOMBIE from then on, and ts_wai_prc frees its
 * control block and hands over the exit code as before (design 5.5).
 */
LOCAL BOOL prc_reap_ended( void )
{
	T_PCB	*p;
	QUEUE	*q;
	ID	pids[PRC_REAP_BATCH];
	UW	gens[PRC_REAP_BATCH];
	BOOL	force[PRC_REAP_BATCH], more = FALSE;
	UD	now = 0;
	INT	n = 0, i;

	(void)ts_get_mono(&now);
	prc_lock();
	FOR_EACH_PCB(p, q) {
		if ( p->used && p->told && !p->telling && !p->released ) {
			if ( n == PRC_REAP_BATCH ) {
				more = TRUE;
				break;
			}
			pids[n] = p->pid;
			gens[n] = p->gen;
			force[n] = (BOOL)( now > p->told_at && now - p->told_at >= (UD)PRC_REAP_WAIT * 1000000ULL );
			n++;
		}
	}
	tk_unl_mtx(prc_mtxid);

	/* one whose last task has not ended itself yet is looked at again; none is waited for here */
	for ( i = 0; i < n; i++ ) {
		BOOL	done = FALSE;

		if ( !force[i] && !prc_quiet(pids[i]) ) {
			more = TRUE;
			continue;
		}
		prc_lock();
		p = pid_to_pcb(pids[i]);
		if ( p != NULL && p->gen == gens[i] && p->told && !p->telling && !p->released ) {
			prc_release(p);
			p->state = PS_ZOMBIE;
			p->zombie_at = now;
			done = TRUE;
		}
		tk_unl_mtx(prc_mtxid);
		/*
		 * Ended, nothing of it running: out of its session now, so that
		 * a session logged out of goes with its last program rather than
		 * when the control block kept for its exit code is freed. Its
		 * number is not given to another process before the block goes
		 * (the numbers are handed out in turn), and the session is asked
		 * again then, which does nothing.
		 */
		if ( done ) {
			knl_ses_leave(pids[i]);
		}
	}
	return more;
}

/*
 * Whether anyone may still collect p: a process parent that is running
 * and is not init, which collects nothing. The kernel waits for those
 * it started only while it is in ts_wai_prc for them (waiters).
 */
LOCAL BOOL prc_has_collector( T_PCB *p )
{
	T_PCB	*pp;

	if ( p->waiters > 0 ) {
		return TRUE;
	}
	if ( p->ppid <= 0 || p->ppid == prc_init_pid ) {
		return FALSE;
	}
	pp = pid_to_pcb(p->ppid);
	return (BOOL)( pp != NULL && pp->used && pp->state == PS_RUNNING
		       && ( pp->sig_chld & PSX_CHLD_NOWAIT ) == 0 );
}

/* Whether p's parent asked its ended children not to be kept (SA_NOCLDWAIT). Under the lock */
LOCAL BOOL prc_parent_nowait( T_PCB *p )
{
	T_PCB	*pp = ( p->ppid > 0 ) ? pid_to_pcb(p->ppid) : NULL;

	return (BOOL)( pp != NULL && pp->used && ( pp->sig_chld & PSX_CHLD_NOWAIT ) != 0 );
}

/*
 * The control blocks of ended processes that nobody can collect, freed:
 * each once it has been PS_ZOMBIE for knl_prc_orphan_ms, and the oldest
 * of them sooner when there are more than PRC_ORPHAN_MAX (but none
 * before PRC_ORPHAN_MIN_MS). Its children are init's from then, as when
 * it is collected. TRUE while any such block is still kept.
 */
LOCAL BOOL prc_free_orphans( void )
{
	T_PCB	*p, *c, *old;
	QUEUE	*q, *q2;
	UD	now, age, keep;
	INT	n;
	ID	gone;
	BOOL	more;

	for ( ;; ) {
		now = 0;
		(void)ts_get_mono(&now);
		keep = (UD)knl_prc_orphan_ms * 1000000ULL;
		n = 0;
		old = NULL;
		gone = 0;
		prc_lock();
		FOR_EACH_PCB(p, q) {
			if ( !p->used || p->state != PS_ZOMBIE || !p->released || prc_has_collector(p) ) {
				continue;
			}
			n++;
			if ( old == NULL || p->zombie_at < old->zombie_at ) {
				old = p;
			}
		}
		if ( old != NULL ) {
			age = ( now > old->zombie_at ) ? now - old->zombie_at : 0;
			if ( age >= keep || prc_parent_nowait(old)
			  || ( n > PRC_ORPHAN_MAX && age >= (UD)PRC_ORPHAN_MIN_MS * 1000000ULL ) ) {
				FOR_EACH_PCB(c, q2) {
					if ( c->ppid == old->pid ) {
						c->ppid = prc_init_pid;
					}
				}
				gone = old->pid;
				prc_free(old);
				n--;
			}
		}
		more = (BOOL)( n > 0 );
		tk_unl_mtx(prc_mtxid);
		if ( gone == 0 ) {
			return more;
		}
		prc_close_all(gone);
		knl_ob_prc_gone(gone);
	}
}

/*
 * Whether the parent a process is to end with is ending or gone: the
 * process under that number is not the one it was made by, or it is
 * marked to end. Under the lock.
 */
LOCAL BOOL prc_parent_gone( T_PCB *p )
{
	T_PCB	*pp = pid_to_pcb(p->par_pid);

	return (BOOL)( pp == NULL || !pp->used || pp->gen != p->par_gen || ENDING(pp) );
}

/*
 * The processes that are to end with their parent (TS_PRC_WITHPARENT)
 * whose parent is ending, ended as ts_ter_prc ends one, as SIGKILL
 * from PR_SET_PDEATHSIG does on Linux. Done here, on the reaper, and
 * not on the task that finishes the parent: a chain of them would
 * otherwise be finished one inside another on that task's stack. A
 * child's own end wakes the reaper again, for its children.
 */
#define PRC_WITHPAR_BATCH	32

LOCAL void prc_end_with_parents( void )
{
	T_PCB	*p;
	QUEUE	*q;
	ID	pids[PRC_WITHPAR_BATCH], par[PRC_WITHPAR_BATCH];
	INT	n, i;

	do {
		n = 0;
		prc_lock();
		FOR_EACH_PCB(p, q) {
			if ( n == PRC_WITHPAR_BATCH ) break;
			if ( p->used && p->withpar && p->state == PS_RUNNING && !ENDING(p)
			  && prc_parent_gone(p) ) {
				pids[n] = p->pid;
				par[n] = p->par_pid;
				n++;
			}
		}
		tk_unl_mtx(prc_mtxid);
		for ( i = 0; i < n; i++ ) {
			DLOG(SYS, (UB *)"TessronOS: pid %d ends with its parent pid %d\n", pids[i], par[i]);
			(void)ts_ter_prc(pids[i], TS_ABORT_TERM);
		}
	} while ( n == PRC_WITHPAR_BATCH );
}

/*
 * Whether process pid ends with its parent from now on (on), or no
 * longer. Only a process whose parent is a process has one to end
 * with (E_OBJ). One whose parent is already ending is ended now.
 */
EXPORT ER knl_prc_set_withpar( ID pid, BOOL on )
{
	T_PCB	*p, *pp;
	BOOL	now = FALSE;
	ER	er = E_OK;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->state != PS_RUNNING ) {
		er = E_NOEXS;
	} else if ( !on ) {
		p->withpar = FALSE;
	} else if ( p->withpar ) {
		now = prc_parent_gone(p);
	} else if ( ( pp = pid_to_pcb(p->ppid) ) == NULL || !pp->used || p->ppid == prc_init_pid ) {
		er = E_OBJ;			/* no parent, or init, which has taken it in */
	} else {
		p->withpar = TRUE;
		p->par_pid = pp->pid;
		p->par_gen = pp->gen;
		now = ENDING(pp);
	}
	tk_unl_mtx(prc_mtxid);
	if ( now && prc_reaper_tid > 0 ) {
		(void)tk_wup_tsk(prc_reaper_tid);
	}
	return er;
}

/* Whether process pid ends with its parent: 1 it does, 0 not, or an error */
EXPORT ER knl_prc_withpar( ID pid )
{
	T_PCB	*p;
	ER	er;

	prc_lock();
	p = pid_to_pcb(pid);
	er = ( p == NULL || !p->used ) ? E_NOEXS : p->withpar ? 1 : 0;
	tk_unl_mtx(prc_mtxid);

	return er;
}

/*
 * Restricted processes (include/ts/sbx.h, design 5.9). The set is the
 * process's sbx: the groups in the low half, how in the high half. It
 * is written under the lock and read without it by the gateway on each
 * call, as one word: a call that reads it as it is being added to sees
 * the old set or the new one.
 */
EXPORT ER knl_prc_set_sbx( UINT groups, UINT how )
{
	T_PCB	*p;
	UW	old, now, refuse;
	ER	er = E_OK;

	if ( ( groups & ~TS_SBX_ALL ) != 0 || ( how & ~TS_SBX_REFUSE ) != 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		er = E_CTX;			/* the kernel's and the system's tasks have none */
	} else {
		old = __atomic_load_n(&p->sbx, __ATOMIC_RELAXED);
		refuse = ( how & TS_SBX_REFUSE ) << TS_SBX_HOW_SHIFT;
		if ( refuse != 0 && ( old & TS_SBX_ALL ) != 0 && ( old & refuse ) == 0 ) {
			er = E_OACV;		/* restricted to be ended: refusing is looser */
		} else {
			now = ( old & TS_SBX_ALL ) | groups;
			if ( ( old & TS_SBX_ALL ) == 0 || refuse == 0 ) {
				now |= refuse;	/* the first set chooses; later only stricter */
			} else {
				now |= old & ~(UW)TS_SBX_ALL;
			}
			__atomic_store_n(&p->sbx, now, __ATOMIC_SEQ_CST);
		}
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

/*
 * The groups the process the arming task makes next is shut out of,
 * before its first instruction runs (a program started for a function
 * of 〈機能〉, docs/design/10-display.md 10.11.4): written and read
 * under the lock, so a process another task makes meanwhile is not.
 */
LOCAL ID	sbx_arm_tsk = 0;
LOCAL UINT	sbx_arm_groups = 0;

EXPORT void knl_prc_sbx_arm( UINT groups )
{
	prc_lock();
	groups &= TS_SBX_ALL;
	sbx_arm_tsk = ( groups != 0 ) ? tk_get_tid() : 0;
	sbx_arm_groups = groups;
	tk_unl_mtx(prc_mtxid);
}

/* The caller's set and how; 0 for the kernel's and the system's tasks */
EXPORT UW knl_prc_sbx( void )
{
	T_PCB	*p = cur_pcb();		/* the caller's own: it stays while the caller runs */

	return ( p != NULL ) ? __atomic_load_n(&p->sbx, __ATOMIC_SEQ_CST) : 0;
}

EXPORT void knl_prc_sbx_break( UINT fncd )
{
	T_PCB	*p = cur_pcb();

	if ( p != NULL ) {
		__atomic_store_n(&p->sbx_broke, (UW)fncd, __ATOMIC_SEQ_CST);
	}
}

EXPORT UINT knl_prc_sbx_broke( void )
{
	T_PCB	*p = cur_pcb();

	return ( p != NULL ) ? __atomic_load_n(&p->sbx_broke, __ATOMIC_SEQ_CST) : 0;
}

EXPORT UINT knl_prc_sbx_count( UINT fncd, UINT groups )
{
	T_PCB	*p = cur_pcb();
	UINT	i, first = 0;

	if ( p == NULL ) {
		return 0;
	}
	for ( i = 0; i < TS_SBX_NGROUP; i++ ) {
		if ( ( groups & ( 1U << i ) ) != 0
		  && __atomic_fetch_add(&p->sbx_ref_grp[i], 1, __ATOMIC_SEQ_CST) == 0 ) {
			first |= 1U << i;
		}
	}
	__atomic_fetch_add(&p->sbx_ref_total, 1, __ATOMIC_SEQ_CST);
	__atomic_store_n(&p->sbx_ref_last, (UW)fncd, __ATOMIC_SEQ_CST);
	return first;
}

EXPORT BOOL knl_prc_sbx_refused_of( ID pid, UW out[TS_SBX_NGROUP + 2] )
{
	T_PCB	*p;
	BOOL	ok = FALSE;
	INT	i;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used ) {
		out[0] = __atomic_load_n(&p->sbx_ref_total, __ATOMIC_SEQ_CST);
		for ( i = 0; i < TS_SBX_NGROUP; i++ ) {
			out[1 + i] = __atomic_load_n(&p->sbx_ref_grp[i], __ATOMIC_SEQ_CST);
		}
		out[TS_SBX_NGROUP + 1] = __atomic_load_n(&p->sbx_ref_last, __ATOMIC_SEQ_CST);
		ok = TRUE;
	}
	tk_unl_mtx(prc_mtxid);
	return ok;
}

EXPORT UW knl_prc_sbx_of( ID pid )
{
	T_PCB	*p;
	UW	s = 0;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used ) {
		s = __atomic_load_n(&p->sbx, __ATOMIC_RELAXED);
	}
	tk_unl_mtx(prc_mtxid);
	return s;
}

/*
 * The limits on the sockets of a process (include/ts/so.h, design 9.2.2).
 * An owner that is no process -- the kernel's tests make sockets for
 * such -- has the first ones. Both are held to what the system's limit
 * allows now, which is known only once the stack is up: a process made
 * before that has the first ones as they were reckoned then.
 */
EXPORT ER knl_prc_so_limit( ID pid, INT *p_cur, INT *p_max )
{
	T_PCB	*p = cur_pcb();
	INT	cur, max, ceil = knl_so_prc_ceil();

	knl_so_prc_first(&cur, &max);
	if ( p != NULL && p->pid == pid ) {
		/* the caller's own, as every poll asks: it stays while the caller runs */
		cur = __atomic_load_n(&p->so_cur, __ATOMIC_RELAXED);
		max = __atomic_load_n(&p->so_max, __ATOMIC_RELAXED);
	} else if ( prc_mtxid > 0 ) {
		prc_lock();
		p = pid_to_pcb(pid);
		if ( p != NULL && p->used ) {
			cur = p->so_cur;
			max = p->so_max;
		}
		tk_unl_mtx(prc_mtxid);
	}
	if ( max > ceil ) max = ceil;
	if ( cur > max ) cur = max;
	if ( p_cur != NULL ) *p_cur = cur;
	if ( p_max != NULL ) *p_max = max;
	return E_OK;
}

EXPORT INT knl_prc_so_cur( ID pid )
{
	INT	cur;

	(void)knl_prc_so_limit(pid, &cur, NULL);
	return cur;
}

/*
 * Both set. The soft one no higher than the hard one (E_PAR); the hard
 * one above what it is only when raise (an administrator: E_OACV
 * otherwise), and never past knl_so_prc_ceil (E_PAR). Lowering the soft one
 * below what the process holds closes nothing: it makes no more until
 * it holds fewer.
 */
EXPORT ER knl_prc_so_setlimit( ID pid, INT cur, INT max, BOOL raise )
{
	T_PCB	*p;
	ER	er = E_OK;

	if ( cur < 0 || max < 0 || cur > max || max > knl_so_prc_ceil() ) {
		return E_PAR;
	}
	if ( prc_mtxid <= 0 ) {
		return E_OBJ;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used ) {
		er = E_NOEXS;
	} else if ( max > p->so_max && !raise ) {
		er = E_OACV;
	} else {
		__atomic_store_n(&p->so_cur, cur, __ATOMIC_RELAXED);
		__atomic_store_n(&p->so_max, max, __ATOMIC_RELAXED);
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

#ifdef __x86_64__
IMPORT UW knl_tlb_abandoned( INT *p_cpu );	/* mmu.c: requests of translations answered late */
#endif

/*
 * What is said as processes end: the pages written while free
 * (PF_FREE_CHECK), and, on x86-64, the processors that answered a
 * request to drop translations only past the bound (they are waited for
 * all the same) -- said only when there are any
 */
LOCAL void reaper_tell( void )
{
#ifdef __x86_64__
	static UW	told = 0;
	INT		cpu = -1;
	UW		n = knl_tlb_abandoned(&cpu);

	if ( n != told ) {
		told = n;
		DLOG(SYS, (UB *)"TessronOS x64: %d requests to drop translations were answered only past the bound "
			  "(waited for); the last by processor %d\n", (int)n, (int)cpu);
	}
#endif
	knl_pf_check_tell();
}

/* Woken by prc_finish; looks again now and then while ended processes are kept */
LOCAL void prc_reaper( INT stacd, void *exinf )
{
	BOOL	kept = FALSE, ending = FALSE;

	knl_pf_check_tell();		/* the table of PF_FREE_CHECK, before any process ends */

	for ( ;; ) {
		(void)tk_slp_tsk(( ending ) ? PRC_REAP_SOON : ( kept ) ? PRC_REAP_TICK : TMO_FEVR);
		prc_end_with_parents();
		ending = prc_reap_ended();
		kept = prc_free_orphans();
		if ( knl_pt_reclaim() ) {	/* page tables taken out of the spaces, once it is safe */
			kept = TRUE;
		}
		reaper_tell();
	}
}

/*
 * The memory of the processes that hold much of it, on the console every
 * PRC_MEMLOG_MS (design 5.3.1), one line each, as /proc/<pid>/status
 * tells on Linux: what its image and stacks take (image), the pages it
 * has of what it asked for (asked: the heap, mmap and the reservations
 * of ts_map_mem; a writable page counts once touched, as VmRSS), the
 * writable stretches it reserved, touched or not (writable, as VmSize
 * counts them),
 * the pages it gave back that are held for a call that has them lent to
 * a device (held, no longer the process's and not yet free), the pages
 * of the GPU's BOs of its contexts, its calls under way and those of
 * them with pages lent, and the memory of the machine still free. A
 * process under PRC_MEMLOG_MIN is not told of. What is read of each is
 * taken under the table's lock and said after it.
 */
#define PRC_MEMLOG_MS		30000
#define PRC_MEMLOG_MIN		( 64ULL << 20 )
#define PRC_MEMLOG_MAX		16		/* processes in one look */

IMPORT UD knl_gpu_prc_pages( ID pid, INT *p_bos );	/* device/gpu/gpu_svc.c */
IMPORT INT knl_obmem_stat( UD *p_pages, UD *p_mapped, ID pid, UD *p_pid_pages );	/* obj/obmem.c */

typedef struct {
	ID	pid;
	UB	file[TS_FLT_FILE];
	UD	image, asked, held, lazy;
	INT	incall, indma;
} PRC_MEMNOTE;

#define MB(b)	( (UD)(b) >> 20 )

LOCAL void prc_memlog( INT stacd, void *exinf )
{
	PRC_MEMNOTE	n[PRC_MEMLOG_MAX];
	T_PCB		*p;
	QUEUE		*q;
	INT		k, i, bos, nshm;
	UD		gpu, avail, shm, shm_mapped;

	for ( ;; ) {
		(void)tk_dly_tsk(PRC_MEMLOG_MS);
		k = 0;
		prc_lock();
		FOR_EACH_PCB(p, q) {
			UD	asked = knl_umem_bytes(p->umem), held = knl_umem_held_bytes(p->umem);

			if ( k >= PRC_MEMLOG_MAX ) break;
			if ( !p->used || p->released || p->memsz + asked + held < PRC_MEMLOG_MIN ) continue;
			n[k].pid = p->pid;
			knl_memcpy(n[k].file, p->file, sizeof(n[k].file));
			n[k].file[sizeof(n[k].file) - 1] = '\0';
			n[k].image = p->memsz;
			n[k].asked = asked;
			n[k].held = held;
			n[k].lazy = knl_umem_lazy_bytes(p->umem);
			n[k].incall = INCALL(p);
			n[k].indma = INDMA(p);
			k++;
		}
		tk_unl_mtx(prc_mtxid);
		avail = knl_pf_free_count(-1) * PAGE_SIZE;
		for ( i = 0; i < k; i++ ) {
			bos = 0;
			gpu = knl_gpu_prc_pages(n[i].pid, &bos) * PAGE_SIZE;
			(void)knl_obmem_stat(NULL, NULL, n[i].pid, &shm);
			DLOG(SYS, (UB *)"mem: pid %d %s: image %ldMB asked %ldMB (writable %ldMB) held %ldMB"
				  " gpu %ldMB (%d BOs) shared %ldMB calls %d lent %d; free %ldMB of %ldMB\n",
				  n[i].pid, n[i].file, MB(n[i].image), MB(n[i].asked), MB(n[i].lazy), MB(n[i].held),
				  MB(gpu), bos, MB(shm * PAGE_SIZE), n[i].incall, n[i].indma, MB(avail),
				  MB(knl_pf_total_count(-1) * PAGE_SIZE));
		}
		/* the shared memory as a whole: each page counted once, however many map it */
		nshm = knl_obmem_stat(&shm, &shm_mapped, 0, NULL);
		if ( shm >= ( PRC_MEMLOG_MIN >> PAGE_SHIFT ) ) {
			DLOG(SYS, (UB *)"mem: shared memory: %d objects %ldMB, %ldMB of them mapped;"
				  " window %ldMB in use\n",
				  nshm, MB(shm * PAGE_SIZE), MB(shm_mapped * PAGE_SIZE), MB(knl_shm_va_used(NULL)));
		}
	}
}

/*
 * The queue of a process, made when it is first used. Returns E_OK once
 * the process has one.
 */
LOCAL ER msgq_ready( T_PCB *p )
{
	T_CSEM	csem;

	if ( p->msgq != NULL ) {
		return E_OK;
	}
	p->msgq = (T_TSMSG *)Kmalloc(sizeof(T_TSMSG) * TS_MSG_QLEN);
	if ( p->msgq == NULL ) {
		return E_NOMEM;
	}
	csem.exinf = NULL;
	csem.sematr = TA_TFIFO | TA_FIRST;
	csem.isemcnt = TS_MSG_QLEN;
	csem.maxsem = TS_MSG_QLEN;
	p->msg_free = tk_cre_sem(&csem);
	csem.isemcnt = 0;
	p->msg_used = tk_cre_sem(&csem);
	if ( p->msg_free <= 0 || p->msg_used <= 0 ) {
		if ( p->msg_free > 0 ) tk_del_sem(p->msg_free);
		if ( p->msg_used > 0 ) tk_del_sem(p->msg_used);
		Kfree(p->msgq);
		p->msgq = NULL;
		return E_LIMIT;
	}
	p->msg_head = p->msg_tail = 0;

	return E_OK;
}

LOCAL void msgq_free( T_PCB *p )
{
	if ( p->msgq == NULL ) {
		return;
	}
	tk_del_sem(p->msg_free);
	tk_del_sem(p->msg_used);
	Kfree(p->msgq);
	p->msgq = NULL;
	p->msg_free = p->msg_used = 0;
}

/* The control block let go, with what it still holds. Called with the lock held. */
LOCAL void prc_free( T_PCB *p )
{
	msgq_free(p);
	knl_umem_free(&p->umem);
	if ( p->inh != NULL ) {
		Kfree(p->inh);
		p->inh = NULL;
	}
	if ( p->flgid > 0 ) {
		tk_del_flg(p->flgid);
		p->flgid = 0;
	}
	p->used = FALSE;
	p->state = PS_NONEXIST;
	if ( prc_by_pid[p->pid] == p ) {
		prc_by_pid[p->pid] = NULL;
	}
	if ( p->space.asid != 0 && prc_by_asid[p->space.asid] == p ) {
		prc_by_asid[p->space.asid] = NULL;
	}
	QueRemove(&p->link);
	prc_count--;
	Kfree(p);
}

/* A number no process has, the next in turn; 0 when there is none */
LOCAL ID pid_new( void )
{
	INT	n;
	ID	pid = prc_next_pid;

	for ( n = 1; n < CNF_PID_MAX; n++, pid++ ) {
		if ( pid >= CNF_PID_MAX ) {
			pid = 1;
		}
		if ( prc_by_pid[pid] == NULL ) {
			prc_next_pid = pid + 1;
			return pid;
		}
	}
	return 0;
}

/* ---------------------------------------------------------------- creation */

/* Where a program's image comes from: a file, or a record of an object */
typedef struct {
	CONST char	*path;
	ID		vol;
	CONST TS_UUID	*uuid;		/* the program's UUID, as it is known */
	CONST TS_UUID	*real;		/* its UUID on vol (NULL: the same) */
	INT		recno;
	CONST char	*name;		/* the path in the object world it was found by (NULL: none) */
} PRCIMG;

/*
 * The file a Linux program is read from: its record's own file, or the
 * path it was found by (objfs gives the program's record as the file's
 * bytes) when the store keeps no files of records
 */
#define IMG_FILE(img)	( ( (img)->path != NULL ) ? (img)->path : (img)->name )

LOCAL ID cre_prc( CONST PRCIMG *img, CONST T_CPRC *pk_cprc, CONST T_SPAWN *sp, ID rsv );

IMPORT INT  knl_json_find( CONST UB *j, INT len, CONST char *key );	/* fs/tsfs.c */
IMPORT void knl_json_get_str( CONST UB *j, INT len, CONST char *key, UB *out, INT max );

/*
 * Whether the program of img is a TessronOS or a Linux one (design
 * 5.10.2): the kernel's one place for it, whoever starts the program
 * and however (ts_spn_prc, ts_spn_obj, tsh, a Linux execve). In order:
 * the brand note of the ELF says TessronOS; the metadata's exec.abi
 * "tessronos-1" says TessronOS (a program made before the note was
 * put in); an ELF of this machine with OS/ABI System V or Linux is a
 * Linux one. ELF_KIND_NONE for what is neither: not an ELF of this
 * machine, or one the file layer cannot give (a record read by the
 * TessronOS loader itself), left to the loader the caller's form asks.
 */
LOCAL INT prog_kind( CONST PRCIMG *img )
{
	TS_UUID	u;
	ID	vol = img->vol;
	UB	*json = NULL, abi[16];
	INT	kind, len, o1, o2;

	kind = knl_elf_kind(IMG_FILE(img), img->vol, ( img->real != NULL ) ? img->real : img->uuid, img->recno);
	if ( kind != ELF_KIND_LINUX ) {
		return kind;
	}
	if ( img->uuid != NULL ) {
		u = ( img->real != NULL ) ? *img->real : *img->uuid;
	} else if ( knl_objfs_lookup(img->path, &u) >= EX_OK ) {
		vol = knl_obfile_vol_of(&u);
	} else {
		return kind;			/* a file of another volume: no metadata */
	}
	if ( vol <= 0 ) {
		return kind;
	}
	abi[0] = 0;
	len = knl_tsfs_meta_all(vol, &u, 0, &json, NULL);
	if ( len > 0 && json != NULL
	  && ( o1 = knl_json_find(json, len, "tessronos") ) >= 0 && json[o1] == '{'
	  && ( o2 = knl_json_find(json + o1, len - o1, "exec") ) >= 0 && json[o1 + o2] == '{' ) {
		knl_json_get_str(json + o1 + o2, len - o1 - o2, "abi", abi, sizeof(abi));
	}
	if ( json != NULL ) Kfree(json);
	return ( knl_strcmp((CONST char *)abi, "tessronos-1") == 0 ) ? ELF_KIND_NATIVE : kind;
}

/* The last part of path, after its last '/' */
LOCAL CONST char *path_base( CONST char *path )
{
	CONST char	*b = path;
	INT		i;

	for ( i = 0; path[i] != '\0'; i++ ) {
		if ( path[i] == '/' ) b = &path[i + 1];
	}
	return b;
}

EXPORT ID ts_cre_prc( CONST char *path, CONST T_CPRC *pk_cprc )
{
	PRCIMG	img;

	if ( path == NULL ) {
		return E_PAR;
	}
	img.path = path;
	img.vol = 0;
	img.uuid = NULL;
	img.real = NULL;
	img.recno = 0;
	img.name = NULL;
	return cre_prc(&img, pk_cprc, NULL, 0);
}

/* The pages of the start-up argument: as many as it takes, at most TS_SPN_ARG_MAX */
#define ARG_PAGES(n)	( ( (UD)(n) + PAGE_SIZE - 1 ) / PAGE_SIZE )

/*
 * The program read into a new space, with its start-up argument, before
 * anything else knows of the space. This is where a process takes its
 * time: a program of a hundred megabytes is seconds of reading. It is
 * done without prc_mtxid, which every call of a process into the files,
 * the objects, drawing and the windows takes on its way in and out
 * (knl_prc_call_enter), and which ts_get_pid takes for every check of
 * who is asking: held here, it would stop every program and the desktop
 * until the reading is over. The space is the caller's alone until
 * cre_prc hands it to the control block.
 */
LOCAL ER load_image( CONST PRCIMG *img, CONST T_CPRC *pk_cprc, T_SPACE *sp, UD *p_entry, UD *p_brk,
		       void **p_shared, LXIMG *lx )
{
	ER	er;

	*p_shared = NULL;
	er = knl_space_create(sp);
	if ( er < E_OK ) {
		return er;
	}

	/*
	 * A Linux program: its interpreter with it; its arguments go on its
	 * stack (knl_lx_prc_setup). Its pages are read through a descriptor
	 * of its file: of the path it was found by, or else of the program
	 * object itself, opened by its UUID with the caller's right to read
	 * it (objfs)
	 */
	if ( lx != NULL ) {
		if ( IMG_FILE(img) != NULL ) {
			er = knl_lx_load(IMG_FILE(img), -1, sp, lx);
		} else if ( img->uuid != NULL ) {
			INT	fd = knl_objfs_open_uuid(img->uuid, O_RDONLY, 0);

			er = ( fd >= 0 ) ? knl_lx_load(NULL, fd, sp, lx) : (ER)fd;
			if ( fd >= 0 ) (void)fs_close(fd);
		} else {
			er = E_NOSPT;
		}
		if ( er < E_OK ) {
			knl_space_delete(sp);
			return ( er > -128 ) ? ( ( er == EX_NOENT ) ? E_NOEXS : E_PAR ) : er;
		}
		*p_entry = lx->entry;
		*p_brk = lx->brk;
		return E_OK;
	}
	er = ( img->path != NULL ) ? knl_elf_load(img->path, sp, p_entry, p_brk)
				   : knl_elf_load_rec(img->vol, ( img->real != NULL ) ? img->real : img->uuid, img->recno, sp,
						      p_entry, p_brk, p_shared);
	if ( er < E_OK ) goto err;

	/* the start-up argument, as read only pages in the space */
	if ( pk_cprc->arg != NULL && pk_cprc->argsz > 0 ) {
		UD	np = ARG_PAGES(pk_cprc->argsz), i;
		void	*page;

		er = knl_space_map_zero(sp, PRC_ARG_VA, np * PAGE_SIZE, PTE_PAGE_UDATA);
		if ( er < E_OK ) goto err;
		for ( i = 0; i < np; i++ ) {
			UD	k = (UD)pk_cprc->argsz - i * PAGE_SIZE;

			page = knl_space_page(sp, PRC_ARG_VA + i * PAGE_SIZE);
			if ( page == NULL ) { er = E_SYS; goto err; }
			knl_memcpy(page, (CONST UB *)pk_cprc->arg + i * PAGE_SIZE,
				   (INT)( ( k > PAGE_SIZE ) ? PAGE_SIZE : k ));
		}
		er = knl_space_protect(sp, PRC_ARG_VA, np * PAGE_SIZE, PTE_PAGE_URO);
		if ( er < E_OK ) goto err;
	}
	return E_OK;

    err:
	knl_space_delete(sp);
	knl_elf_img_put(*p_shared);	/* after the space, as when a process ends */
	*p_shared = NULL;
	return er;
}

LOCAL ER psx_child( T_PCB *p, T_PCB *parent, CONST T_SPAWN *sp );

/*
 * rsv > 0: into the number knl_prc_reserve set aside for a child of the
 * caller's process, its control block taken as it is (its number, its
 * generation, its flag, its place among the caller's children); on an
 * error it is left as it was.
 */
LOCAL ID cre_prc_as( CONST PRCIMG *img, CONST T_CPRC *pk_cprc, CONST T_SPAWN *sp, ID rsv, BOOL lx )
{
	CONST char *path = img->path;
	T_PCB	*p = NULL;
	T_CTSK	ctsk;
	T_CFLG	cflg;
	T_PCB	*parent;
	T_SPACE	space;
	void	*shared = NULL;
	UD	stksz, entry = 0, brk = 0;
	PRI	pri;
	ER	er;
	ID	tid, npid = 0, nppid;
	BOOL	room;
	LXIMG	lxim;
	T_PCB	rsv_was;
	T_UMEM	*umem_left;
	BOOL	lx_taken = FALSE;	/* the image's maps are the Linux process's (knl_lx_prc_setup) */

	if ( pk_cprc == NULL ) {
		return E_PAR;
	}
	if ( prc_mtxid <= 0 ) {
		return E_OBJ;
	}
	/*
	 * The start-up argument is copied into pages of the new space: the
	 * pages it may take bound it, the same for every way a process is
	 * made (TS_SPN_ARG_MAX), so that what a program is started with --
	 * a link's 固有データ as long as it is -- is not cut by the way
	 */
	if ( pk_cprc->arg != NULL && (UD)pk_cprc->argsz > (UD)TS_SPN_ARG_MAX ) {
		return E_LIMIT;
	}

	/* no process could be made: not worth reading the program for */
	prc_lock();
	room = (BOOL)( rsv > 0 || prc_count < CNF_MAX_PRC );
	tk_unl_mtx(prc_mtxid);
	if ( !room ) {
		return E_LIMIT;
	}
	/*
	 * A program the kernel starts for a person (TS_PRC_USER) acts as
	 * the owner of the session the starting task works for
	 * (knl_ses_work, the active one when it set none): with the
	 * system's (the screens of the login and the lock) there is nobody
	 * it could act for (design 8.7.8)
	 */
	if ( ts_get_pid() <= 0 && ( pk_cprc->prcatr & ( TS_PRC_USER | TS_PRC_SYSTEM ) ) == TS_PRC_USER
	  && knl_ses_of(0) == OB_SES_SYSTEM ) {
		return E_PAR;
	}

	knl_memset(&space, 0, sizeof(space));
	er = load_image(img, pk_cprc, &space, &entry, &brk, &shared, lx ? &lxim : NULL);
	if ( er < E_OK ) {
		return er;
	}

	prc_lock();

	parent = cur_pcb();
	if ( rsv > 0 ) {
		p = pid_to_pcb(rsv);
		if ( p == NULL || !p->rsv || parent == NULL || p->ppid != parent->pid ) {
			p = NULL;
			er = E_NOEXS;
			goto err0;
		}
		if ( p->ending ) {
			p = NULL;
			er = E_DISWAI;		/* ended (killed) before its execve */
			goto err0;
		}
		rsv_was = *p;
		npid = rsv;
	} else if ( prc_count >= CNF_MAX_PRC || ( npid = pid_new() ) <= 0 ) {
		er = E_LIMIT;
		goto err0;
	} else {
		p = (T_PCB *)Kmalloc(sizeof(T_PCB));
		if ( p == NULL ) {
			er = E_NOMEM;
			goto err0;
		}
	}

	/*
	 * A process starts another no higher than itself, and in the
	 * real-time band (1..CNF_RT_PRI_LAST) only when it is the
	 * administrator's or the system's: a program in that band holds
	 * back everything below it, the desktop and the programs, and the
	 * time-shared band gives them turns (design 4.3.1). The kernel's
	 * callers choose freely.
	 */
	if ( parent != NULL && pk_cprc->pri > 0 ) {
		BOOL	rt_ok = (BOOL)( parent->sys || knl_ob_is_admin(knl_ob_crd_of(parent->pid)) );

		if ( pk_cprc->pri < parent->basepri
		  || ( !rt_ok && pk_cprc->pri <= CNF_RT_PRI_LAST ) ) {
			if ( rsv <= 0 ) Kfree(p);
			er = E_OACV;
			goto err0;
		}
	}

	if ( rsv > 0 ) {
		/* the number, generation, flag and place in the table it was given at vfork */
		p->rsv = FALSE;
		p->file[0] = 0;
	} else {
		knl_memset(p, 0, sizeof(T_PCB));
		p->used    = TRUE;
		p->state   = PS_RUNNING;
		p->pid     = npid;
		p->gen     = ++prc_gen;
		(void)ts_get_mono(&p->start_at);
		p->ppid    = ( parent != NULL ) ? parent->pid : 0;
		prc_by_pid[npid] = p;
		QueInsert(&p->link, &prc_all);
		prc_count++;
	}
	p->maintsk = 0;
	if ( ts_gen_uuid(&p->uuid) < E_OK ) {
		knl_memset(&p->uuid, 0, sizeof(p->uuid));	/* no clock yet: not an object */
	}

	if ( rsv <= 0 ) {
		cflg.exinf = NULL;
		cflg.flgatr = TA_TFIFO | TA_WMUL;
		cflg.iflgptn = 0;
		p->flgid = tk_cre_flg(&cflg);
		if ( p->flgid <= 0 ) { er = (ER)p->flgid; goto err1; }
	}

	/* the space is the process's from here, and goes with it, and so is the image it shares */
	p->space = space;
	space.l0_pa = 0;
	p->img = shared;
	shared = NULL;
	prc_by_asid[p->space.asid] = p;
	p->entry = entry;
	p->brk = brk;

	if ( path != NULL ) {
		CONST char	*b = path;
		INT		i;

		for ( i = 0; path[i] != '\0'; i++ ) {
			if ( path[i] == '/' ) b = &path[i + 1];
		}
		for ( i = 0; b[i] != '\0' && i < TS_FLT_FILE - 1; i++ ) {
			p->file[i] = (UB)b[i];
		}
		p->file[i] = 0;
	}
	if ( img->uuid != NULL ) {
		p->prog = *img->uuid;		/* known before its first instruction */
	}
	/* only the kernel says a process is the system's: a program cannot say it of its child */
	p->sys = (BOOL)( ( pk_cprc->prcatr & TS_PRC_SYSTEM ) != 0 && parent == NULL );
	/* to end with its parent: only a process has one to end with */
	p->withpar = (BOOL)( parent != NULL && ( ( pk_cprc->prcatr & TS_PRC_WITHPARENT ) != 0
					     || ( sp != NULL && ( sp->flags & TS_SPN_WITHPARENT ) != 0 ) ) );
	if ( p->withpar ) {
		p->par_pid = parent->pid;
		p->par_gen = parent->gen;
	}
	/* a restricted parent's child is as restricted from its first instruction */
	p->sbx = ( parent != NULL ) ? __atomic_load_n(&parent->sbx, __ATOMIC_SEQ_CST) : 0;
	/* shut out of the groups its starter armed (the calls of a group shut out end it, as ts_set_sbx without TS_SBX_REFUSE) */
	if ( sbx_arm_groups != 0 && sbx_arm_tsk == tk_get_tid() ) {
		p->sbx |= sbx_arm_groups;
	}
	/* the limits on its sockets are its parent's, as a Linux child's rlimits are */
	if ( parent != NULL ) {
		p->so_cur = parent->so_cur;
		p->so_max = parent->so_max;
	} else {
		knl_so_prc_first(&p->so_cur, &p->so_max);
	}
	if ( pk_cprc->arg != NULL && pk_cprc->argsz > 0 ) {
		p->argsz = pk_cprc->argsz;
	}

	/*
	 * The main task. knl_new_task_space makes tk_cre_tsk put the user
	 * stack of this level 3 task into the process's own space; it is
	 * held only across the call, under this mutex.
	 */
	stksz = ( pk_cprc->stksz > 0 ) ? (UD)pk_cprc->stksz : lx ? LX_MAIN_STKSZ : PRC_DEFAULT_STKSZ;
	/*
	 * CNF_PRC_PRI when the caller does not choose: in the time-shared
	 * band, beside the desktop, so that it takes turns with it (design
	 * 4.3.1); no higher than its parent
	 */
	pri   = ( pk_cprc->pri > 0 ) ? pk_cprc->pri : (PRI)CNF_PRC_PRI;
	if ( parent != NULL && pri < parent->basepri ) pri = parent->basepri;
	if ( pri > CNF_MAX_TSKPRI ) pri = CNF_MAX_TSKPRI;

	/* a program may compute in floating point: its registers go with it */
	ctsk.exinf   = lx ? NULL : p;	/* a Linux program is handed nothing in its registers */
	ctsk.tskatr  = TA_HLNG | TA_RNG3 | TA_FPU;
	ctsk.task    = (FP)(UBINT)p->entry;
	ctsk.itskpri = pri;
	ctsk.stksz   = 0;			/* system stack (EL1): the least a process task has (CNF_SVC_STKSZ) */
	ctsk.assprc  = 0;

	knl_new_task_space = &p->space;
	knl_set_ustack_size(stksz);
	tid = tk_cre_tsk(&ctsk);
	knl_set_ustack_size(0);
	knl_new_task_space = NULL;

	if ( tid <= 0 ) { er = (ER)tid; goto err2; }
	p->maintsk = tid;
	p->basepri = pri;
	/* a child at its parent's base keeps its parent's nice value, as Linux's does */
	p->nice = ( parent != NULL && pri == parent->basepri ) ? parent->nice : knl_prc_pri_nice(pri);
	knl_tsk_set_owner(tid, p->pid);

	/* the task runs in the process space, not in the system process */
	er = knl_tsk_set_space(tid, p->space.ttbr0);
	if ( er < E_OK ) goto err3;

	p->memsz = ( p->brk > USER_TEXT_VA ? p->brk - USER_TEXT_VA : p->brk ) + stksz;

	/*
	 * It acts as its parent did (design 18.10) -- one the kernel
	 * starts as the system, or for the person at the machine when it
	 * says TS_PRC_USER -- from its first instruction: the credentials are there before the task runs, or
	 * its first calls are judged as nobody's. The object layer's lock
	 * is taken under this one; the object layer never takes this one
	 * holding its own, so the order is always this way round.
	 */
	npid = p->pid;
	nppid = p->ppid;
	/* the session it was to join may have begun to end since it was looked at: it is not made then */
	er = knl_ob_prc_start(npid, nppid, (BOOL)( parent == NULL && !p->sys
						  && ( pk_cprc->prcatr & TS_PRC_USER ) != 0 ));
	if ( er < E_OK ) {
		knl_ob_prc_gone(npid);
		goto err3;
	}

	/* its group, session and signals, and the descriptors it is given, before it runs */
	er = psx_child(p, parent, sp);
	if ( er < E_OK ) {
		knl_ob_prc_gone(npid);
		goto err3;
	}

	/* a Linux program: its descriptors and the stack it starts with, as Linux's */
	if ( lx ) {
		UD	usp = 0;

		er = knl_lx_prc_setup(npid, &p->space, knl_tsk_ustack_top(tid), &usp,
				      pk_cprc->arg, pk_cprc->argsz, p->inh, p->ninh, &lxim);
		if ( er >= E_OK ) {
			lx_taken = TRUE;
			er = knl_tsk_set_ustart(tid, usp);
		}
		if ( er >= E_OK ) {
			er = knl_tsk_set_lx(tid, TRUE);
		}
		if ( er < E_OK ) {
			knl_lx_prc_end(npid);
			knl_ob_prc_gone(npid);
			goto err3;
		}
	}

	er = tk_sta_tsk(tid, 0);
	if ( er < E_OK ) {
		knl_ob_prc_gone(npid);
		goto err3;
	}
	tk_unl_mtx(prc_mtxid);
	if ( rsv <= 0 ) {
		knl_obprc_born(npid);	/* told to the watchers of proc, out of the table's lock */
	}

	return npid;

    err3:
	tk_del_tsk(p->maintsk);
	p->maintsk = 0;
    err2:
	prc_by_asid[p->space.asid] = NULL;
	knl_space_delete(&p->space);
	p->space.asid = 0;
	knl_elf_img_put(p->img);
	p->img = NULL;
    err1:
	npid = ( p->inh != NULL ) ? p->pid : 0;
	if ( rsv > 0 ) {
		/* the number set aside again, as vfork left it */
		if ( p->inh != NULL ) Kfree(p->inh);
		umem_left = p->umem;
		*p = rsv_was;
		if ( umem_left != NULL ) knl_umem_free(&umem_left);
	} else {
		prc_free(p);
	}
    err0:
	tk_unl_mtx(prc_mtxid);
	knl_space_delete(&space);	/* a space not handed to a process */
	knl_elf_img_put(shared);	/* and the image it shared */
	if ( lx && !lx_taken ) {
		knl_lx_img_drop(&lxim);	/* the files its pages were to be read from */
	}
	if ( sp != NULL && npid > 0 ) {
		knl_fs_prc_end(npid);		/* what it was given, never to be used */
	}

	return er;
}

/*
 * A process of the program of img. Which loader it takes is the
 * program's to say (prog_kind); the caller's start-up argument is in
 * the form TS_SPN_LINUX says (T_LXARG, or the POSIX layer's). When the
 * two differ, the argument and the descriptors are put in the
 * program's form first (knl_lx_spn_to_lx, knl_lx_spn_to_psx), so that
 * a TessronOS program starting a Linux one, or a Linux one starting a
 * TessronOS one, needs to know nothing of the other's form.
 */
LOCAL ID cre_prc( CONST PRCIMG *img, CONST T_CPRC *pk_cprc, CONST T_SPAWN *sp, ID rsv )
{
	BOOL	lxarg = (BOOL)( sp != NULL && ( sp->flags & TS_SPN_LINUX ) != 0 );
	BOOL	lx;
	INT	kind;
	LXSPN	*cv;
	T_SPAWN	spc;
	T_CPRC	cc;
	CONST LXEXEC *was;
	ID	pid;
	ER	er;

	if ( pk_cprc == NULL ) {
		return E_PAR;
	}
	kind = prog_kind(img);
	lx = ( kind == ELF_KIND_NONE ) ? lxarg : (BOOL)( kind == ELF_KIND_LINUX );
	if ( lx == lxarg ) {
		return cre_prc_as(img, pk_cprc, sp, rsv, lx);
	}
	cv = (LXSPN *)Kmalloc(sizeof(LXSPN));
	if ( cv == NULL ) {
		return E_NOMEM;
	}
	was = knl_lx_exec_of();
	er = lx ? knl_lx_spn_to_lx(sp, pk_cprc->arg, pk_cprc->argsz,
					    ( IMG_FILE(img) != NULL ) ? path_base(IMG_FILE(img)) : "", cv)
		: knl_lx_spn_to_psx(sp, pk_cprc->arg, pk_cprc->argsz, was, cv);
	if ( er < E_OK ) {
		Kfree(cv);
		return er;
	}
	if ( sp != NULL ) {
		spc = *sp;
	} else {
		knl_memset(&spc, 0, sizeof(spc));
	}
	spc.arg = cv->arg;
	spc.argsz = cv->argsz;
	spc.nfd = cv->nfd;
	spc.fds = cv->fds;
	spc.flags = lx ? ( spc.flags | TS_SPN_LINUX ) : ( spc.flags & ~TS_SPN_LINUX );
	cc = *pk_cprc;
	cc.arg = cv->arg;
	cc.argsz = cv->argsz;
	if ( lx ) {
		knl_lx_exec_by(&cv->ex);	/* the numbers, the working directory, the terminal */
	}
	pid = cre_prc_as(img, &cc, &spc, rsv, lx);
	knl_lx_exec_by(was);
	knl_lx_spn_done(cv);
	Kfree(cv);
	return pid;
}

/*
 * Start a program held in a real object (design 9.5, 9.6). The metadata
 * says which record holds the image. On the FAT store that record is a
 * file, and the loader is given its path; on the native store the loader
 * reads the record itself.
 */
LOCAL ID cre_prc_obj( ID vol, CONST TS_UUID *uuid, CONST T_CPRC *pk_cprc, CONST T_SPAWN *sp, CONST char *name );

EXPORT ID ts_cre_prc_obj( ID vol, CONST TS_UUID *uuid, CONST T_CPRC *pk_cprc )
{
	return cre_prc_obj(vol, uuid, pk_cprc, NULL, NULL);
}

LOCAL ID cre_prc_obj( ID vol, CONST TS_UUID *uuid, CONST T_CPRC *pk_cprc, CONST T_SPAWN *sp, CONST char *name )
{
	PRCIMG	img;
	TS_UUID	real;
	UB	*path;
	INT	recno;
	ID	pid, rv;
	ER	er;

	if ( uuid == NULL || pk_cprc == NULL ) {
		return E_PAR;
	}
	/*
	 * A program of another machine's system volume that is named by the
	 * alias of its UUID is read from that volume under its own UUID; the
	 * process keeps the alias as the program it runs.
	 */
	if ( knl_obfile_real(uuid, &rv, &real) >= E_OK && ts_uuid_cmp(&real, uuid) != 0 ) {
		vol = rv;
	} else {
		real = *uuid;
	}
	recno = knl_tsfs_exec_rec(vol, &real);
	if ( recno < 0 ) {
		return (ER)recno;		/* not a program */
	}
	path = (UB *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) {
		return E_NOMEM;
	}
	er = knl_tsfs_rec_path(vol, &real, recno, path, FS_PATH_MAX);
	img.path = ( er >= E_OK ) ? (CONST char *)path : NULL;
	img.vol = vol;
	img.uuid = uuid;
	img.real = &real;
	img.recno = recno;
	img.name = name;
	if ( er < E_OK && er != E_NOSPT ) {
		Kfree(path);
		return er;
	}
	pid = cre_prc(&img, pk_cprc, sp, 0);
	Kfree(path);

	return pid;
}

/* ---------------------------------------------------------------- exit */

LOCAL ER snd_msg_as( ID pid, CONST T_TSMSG *msg, TMO tmout, ID from );
EXPORT UW knl_prc_stuck_wait( ID pid, ID *p_wid );

/*
 * p is to end with code; the code first given stays. TRUE when the
 * caller is to finish it now: none of its tasks is inside a bracketed
 * call (knl_prc_call_enter), and no one else is finishing it.
 * Otherwise the last of its tasks to come out of such a call does
 * (knl_prc_call_leave). From here on none of its tasks is let into one
 * (E_DISWAI), and the long calls it is in stop at their next piece
 * (knl_prc_ending). Called with the lock held.
 */
LOCAL BOOL prc_mark( T_PCB *p, INT code )
{
	if ( !p->ending ) {
		p->exitcd = code;
		p->state  = PS_EXITING;
		p->end_at = 0;
		(void)ts_get_mono(&p->end_at);
		__atomic_store_n(&p->ending, TRUE, __ATOMIC_SEQ_CST);
	}
	if ( INCALL(p) > 0 || p->finishing ) {
		return FALSE;
	}
	p->finishing = TRUE;
	return TRUE;
}

/*
 * A process marked to end and left to the last of its tasks inside a
 * call: the tasks that sleep in a wait are woken to see it -- the waits
 * of the file layer (knl_fs_wait, which looks at knl_psx_intr) and a
 * Linux process's threads in knl_lx_nap, and the waits of the other
 * layers that only wait for something to happen (tsk_cut_wait) --, so
 * that they come out and one of them finishes it, as Linux's exit_group
 * sends SIGKILL to every thread and wakes its interruptible sleeps. A
 * wait for a lock is not cut: its holder comes out first. Called
 * without the lock.
 */
LOCAL void prc_rouse( ID pid )
{
	ID	tids[TS_PRC_TSK_MAX];
	INT	n, i;

	knl_fs_wake_prc(pid);
	knl_lx_prc_rouse(pid);
	/* the waits of the other layers' calls that only wait for something to happen (tsk_cut_wait) */
	prc_lock();
	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	tk_unl_mtx(prc_mtxid);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		(void)tsk_cut_wait(tids[i]);
	}
}

/*
 * The end of a process, on the task that finishes it (prc_mark): its
 * other tasks stopped and deleted, what it had open closed, the objects
 * of the core it made deleted, and only then its end told -- to whoever
 * waits for it and to its parent -- so that whoever collects it finds
 * all that done. A task of the process that finishes it goes on only to
 * end itself; the collector (ts_wai_prc) deletes it with the space.
 * Called without the lock.
 */
LOCAL void prc_finish( T_PCB *p )
{
	ID	tids[TS_PRC_TSK_MAX];
	ID	self = tk_get_tid(), pid, ppid;
	INT	n, i, code;
	UW	ref[TS_SBX_NGROUP + 1];
	UB	file[TS_FLT_FILE];

	prc_lock();
	pid = p->pid;
	ppid = p->ppid;
	code = p->exitcd;
	ref[0] = __atomic_load_n(&p->sbx_ref_total, __ATOMIC_SEQ_CST);
	for ( i = 0; i < TS_SBX_NGROUP; i++ ) {
		ref[1 + i] = __atomic_load_n(&p->sbx_ref_grp[i], __ATOMIC_SEQ_CST);
	}
	knl_memcpy(file, p->file, TS_FLT_FILE);
	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		if ( tids[i] == self ) {
			continue;
		}
		(void)tsk_halt(tids[i], HALT_CALL);
		if ( tk_del_tsk(tids[i]) >= E_OK && tids[i] == p->maintsk ) {
			p->maintsk = 0;
		}
	}
	tk_unl_mtx(prc_mtxid);

	prc_close_all(pid);

	/* the calls its sandbox turned away, said once as it ends */
	if ( ref[0] != 0 ) {
		file[TS_FLT_FILE - 1] = 0;
		DLOG(SYS, (UB *)"TessronOS: pid %d \"%s\" ended with %d calls refused by its sandbox"
			  " (obj %d, net %d, dev %d, gpu %d, proc %d, win %d, sys %d)\n",
			  pid, file, (INT)ref[0], (INT)ref[1], (INT)ref[2], (INT)ref[3], (INT)ref[4],
			  (INT)ref[5], (INT)ref[6], (INT)ref[7]);
	}

	/* the parent told, when it is a process that is listening */
	if ( ppid > 0 ) {
		T_TSMSG	m;

		m.type = TS_MSG_CHILD_EXIT;
		m.from = pid;
		m.size = sizeof(INT);
		knl_memcpy(m.body, &code, sizeof(INT));
		(void)snd_msg_as(ppid, &m, TMO_POL, pid);
	}

	prc_lock();
	tk_set_flg(p->flgid, PRC_FLG_EXIT);
	p->told = TRUE;
	p->telling = TRUE;
	p->told_at = 0;
	(void)ts_get_mono(&p->told_at);
	{
		T_PCB	*pp = pid_to_pcb(ppid);

		if ( pp != NULL && pp->used && pp->flgid > 0 ) {
			tk_set_flg(pp->flgid, PRC_FLG_CHILD);	/* ts_wai_psx looks again */
		}
	}
	tk_unl_mtx(prc_mtxid);
	knl_obprc_told(pid);		/* off proc's list: told to its watchers */
	knl_lx_pid_told(pid);		/* and to Linux's pidfds of it */
	if ( ppid > 0 ) {
		(void)knl_psx_kill(ppid, TS_SIGCHLD);
	}

	/* the telling over: from here a collector or prc_reaper may release it */
	prc_lock();
	p->telling = FALSE;
	tk_set_flg(p->flgid, PRC_FLG_TOLD);
	{
		T_PCB	*pp = pid_to_pcb(ppid);

		if ( pp != NULL && pp->used && pp->flgid > 0 ) {
			tk_set_flg(pp->flgid, PRC_FLG_CHILD);	/* a ts_wai_psx that saw it telling looks again */
		}
	}
	tk_unl_mtx(prc_mtxid);
	if ( prc_reaper_tid > 0 ) {
		(void)tk_wup_tsk(prc_reaper_tid);	/* what it held given back without waiting for its collector */
	}
}

/*
 * End the calling process, from any of its tasks. The task cannot take
 * its own space down while it is running on it, so the space is
 * released by the collector (ts_wai_prc) once the task has left the
 * processor.
 */
EXPORT void ts_ext_prc( INT exitcd )
{
	T_PCB	*p;
	BOOL	fin = FALSE;

	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) {
		fin = prc_mark(p, exitcd);
	}
	tk_unl_mtx(prc_mtxid);

	if ( fin ) {
		prc_finish(p);
	} else if ( p != NULL ) {
		prc_rouse(p->pid);		/* its tasks in a wait come out, and the last one finishes it */
	}
	tk_ext_tsk();			/* no return */
}

LOCAL TCB *prc_task( T_PCB *p );

#ifdef USE_KTEST
EXPORT UW	knl_prc_ter_inside = 0;		/* ts_ter_prc that found the process inside a call */
#endif

/*
 * End a process. Its tasks are stopped where they stand, unless one is
 * in a call of the file layer, the objects, the network stack, drawing
 * or the windows: taken down there, it would leave a volume, a store,
 * the stack, a drawing environment or the font engine half changed, a
 * lock of theirs taken, or memory the call took never given back. The process is then only marked; its tasks look between the
 * pieces of a long call and the slices of a wait whether it is to end,
 * come out, and the last one out finishes it (knl_prc_call_leave).
 * Called by a task of the process itself, it does not come back --
 * unless that task is inside such a call itself (a write to a pipe
 * with no reader sending its own process SIGPIPE): it is counted as
 * inside, so ending it here would leave the count up and nobody to
 * finish the process. It returns, and the task ends as it comes out
 * of the call, as a Linux task meets a fatal signal on its way back
 * from the kernel.
 */
EXPORT ER ts_ter_prc( ID pid, INT abortcd )
{
	T_PCB	*p;
	TCB	*me;
	BOOL	fin = FALSE, mine = FALSE;
	ER	er = E_OK;

	prc_lock();

	p = pid_to_pcb(pid);
	if ( p == NULL ) {
		er = E_NOEXS;
	} else if ( p->ending ) {
		er = E_OBJ;
	} else {
		fin = prc_mark(p, abortcd);
		mine = ( cur_pcb() == p );
#ifdef USE_KTEST
		if ( !fin ) {
			knl_prc_ter_inside++;
		}
#endif
	}

	tk_unl_mtx(prc_mtxid);
	if ( er == E_OK && !fin ) {
		prc_rouse(pid);
	}

	if ( fin ) {
		prc_finish(p);
	}
	me = mine ? prc_task(p) : NULL;
	if ( mine && ( me == NULL || me->svcin == 0 ) ) {
		tk_ext_tsk();		/* no return */
	}
	return er;
}

/*
 * Processes with a fault met in the kernel on their behalf that has not
 * ended them yet: while there is one, every call from a process goes
 * out through knl_prc_call_leave. Changed under kfault_lock.
 */
EXPORT volatile INT	knl_prc_kfaults = 0;
LOCAL T_SPLOCK		kfault_lock;

LOCAL void kfault_count( INT d )
{
	UINT	imask;

	ISpinLock(&kfault_lock, &imask);
	knl_prc_kfaults += d;
	ISpinUnlock(&kfault_lock, &imask);
}

/*
 * The processes ended by an exception, for the desktop to show: a few
 * kept, the oldest let go when there is no room, so that faults one
 * after another cannot pile up without bound. Written from the
 * exception handler's side, under a spin lock only.
 */
#define FLT_QLEN	4

LOCAL T_PRCFLT		flt_q[FLT_QLEN];
LOCAL INT		flt_head = 0, flt_n = 0;
LOCAL UW		flt_seq = 0, flt_lost = 0;
LOCAL T_SPLOCK		flt_lock;

/* The record of p's end by an exception: f's kind and registers, p's own. Called with prc_mtxid held. */
LOCAL void flt_note( T_PCB *p, INT code, CONST T_PRCFLT *f, T_PRCFLT *out )
{
	*out = *f;
	out->pid = p->pid;
	out->exitcd = code;
	out->prog = p->prog;
	knl_memcpy(out->file, p->file, TS_FLT_FILE);
	knl_memcpy(out->role, p->role, TS_PRC_ROLE);
}

LOCAL void flt_put( T_PRCFLT *f )
{
	UINT	imask;

	ISpinLock(&flt_lock, &imask);
	f->seq = ++flt_seq;
	if ( flt_n == FLT_QLEN ) {
		flt_head = ( flt_head + 1 ) % FLT_QLEN;	/* the oldest makes room */
		flt_n--;
		flt_lost++;
	}
	flt_q[( flt_head + flt_n ) % FLT_QLEN] = *f;
	flt_n++;
	ISpinUnlock(&flt_lock, &imask);
}

EXPORT BOOL knl_prc_fault_take( T_PRCFLT *f, UW *p_lost )
{
	UINT	imask;
	BOOL	got = FALSE;

	if ( f == NULL ) {
		return FALSE;
	}
	ISpinLock(&flt_lock, &imask);
	if ( flt_n > 0 ) {
		*f = flt_q[flt_head];
		flt_head = ( flt_head + 1 ) % FLT_QLEN;
		flt_n--;
		got = TRUE;
	}
	if ( p_lost != NULL ) {
		*p_lost = flt_lost;
	}
	flt_lost = 0;
	ISpinUnlock(&flt_lock, &imask);

	return got;
}

/* The running task, when it is one of p's */
LOCAL TCB *prc_task( T_PCB *p )
{
	TCB	*t = knl_tsk_self();

	return ( p != NULL && t != NULL && t->owner == p->pid ) ? t : NULL;
}

/*
 * A call of a task of a process into the file layer, the objects, the
 * network stack, drawing or the windows begins. Every task of the process is counted, on
 * its own and for the process: none is taken down while it is inside.
 * A process that is to end lets no task in (E_DISWAI).
 *
 * No lock is taken on the way in: the calling task's process and its
 * control block stay while the task runs, the task's own count is
 * written only by the task, and the process's is counted atomically
 * before ending is looked at (prc_mark looks the other way round). A
 * call that finds the process marked goes out again; when the marking
 * left the finishing to it, it finishes the process and ends.
 */
EXPORT ER knl_prc_call_enter( void )
{
	T_PCB	*p = cur_pcb();
	TCB	*t = prc_task(p);
	BOOL	fin = FALSE;

	if ( t == NULL ) {
		return E_OK;
	}
	t->svcin++;
	(void)__atomic_add_fetch(&p->incall, 1, __ATOMIC_SEQ_CST);
	if ( !ENDING(p) && !ZAPPED(p, t->tskid) ) {
		return E_OK;
	}
	if ( !ENDING(p) ) {
		t->svcin--;
		(void)__atomic_sub_fetch(&p->incall, 1, __ATOMIC_SEQ_CST);
		return E_DISWAI;		/* it goes as it comes out (exec_alone) */
	}
	t->svcin--;
	if ( __atomic_sub_fetch(&p->incall, 1, __ATOMIC_SEQ_CST) == 0 ) {
		prc_lock();
		fin = prc_mark(p, p->exitcd);	/* marked already: only who finishes it is decided */
		tk_unl_mtx(prc_mtxid);
	}
	if ( fin ) {
		prc_finish(p);
		tk_ext_tsk();			/* no return */
	}
	return E_DISWAI;
}

/*
 * A call of a task of a process ends: 'entered' when it began with
 * knl_prc_call_enter. When the process is to end -- marked while the
 * task was inside, or the kernel met an address of the process that
 * was not there while it worked for it -- the task does not go back to
 * the program: it ends, and the last task of the process to come out
 * finishes the process on the way.
 *
 * The way out takes no lock unless there is something to do under it:
 * the process is to end, the kernel met a bad address of it, or this
 * was the last call that had pages lent to a device (knl_prc_dma) to
 * come out while pages it gave back are held for such calls (umem.c).
 * The counts go down before ending is looked at, as on the way in.
 */
EXPORT void knl_prc_call_leave( BOOL entered )
{
	T_PCB	*p;
	TCB	*t;
	BOOL	end = FALSE, fin = FALSE, fault = FALSE, note = FALSE, pan = FALSE;
	UBINT	va = 0;
	ID	pid = 0;
	INT	lent;
	T_PRCFLT info;

	p = cur_pcb();
	t = prc_task(p);
	if ( t == NULL ) {
		return;
	}
	if ( entered && t->svcin > 0 ) {
		t->svcin--;
		(void)__atomic_sub_fetch(&p->incall, 1, __ATOMIC_SEQ_CST);
	}
	/* the pages lent to a device (knl_prc_dma) are the call's no longer once it is out */
	if ( t->svcin == 0 && t->svcdma != 0 ) {
		t->svcdma = 0;
		lent = __atomic_sub_fetch(&p->indma, 1, __ATOMIC_SEQ_CST);
	} else {
		lent = INDMA(p);
	}
	if ( !p->kfault && !ENDING(p) && !ZAPPED(p, t->tskid) && !( lent == 0 && knl_umem_held(p->umem) ) ) {
		return;
	}

	prc_lock();
	{
		if ( INDMA(p) == 0 ) {
			knl_umem_flush(p->umem);	/* no call has its pages lent now */
		}
		if ( p->kfault ) {
			p->kfault = FALSE;
			kfault_count(-1);
			fault = TRUE;
			pan = p->kfault_pan;
			p->kfault_pan = FALSE;
			va = p->kfault_va;
			pid = p->pid;
			if ( !p->ending ) {
				T_PRCFLT	f;

				knl_memset(&f, 0, sizeof(f));
				f.kind = pan ? TS_FLT_KPAN : TS_FLT_KCALL;
				f.tskid = t->tskid;
				f.esr = p->kfault_esr;
				f.far = (UD)va;
				f.elr = p->kfault_elr;
				f.lr = p->kfault_lr;
				flt_note(p, TS_ABORT_FAULT, &f, &info);
				note = TRUE;
				p->exitcd = TS_ABORT_FAULT;
				p->state  = PS_EXITING;
				p->end_at = 0;
				(void)ts_get_mono(&p->end_at);
				__atomic_store_n(&p->ending, TRUE, __ATOMIC_SEQ_CST);
			}
		}
		if ( p->ending && p->killed ) {
			/*
			 * Ended by force: the last of its tasks to come out of a
			 * call of any class finishes it. This one counts as out.
			 */
			end = TRUE;
			if ( t->svcin > 0 ) {
				(void)__atomic_sub_fetch(&p->incall, t->svcin, __ATOMIC_SEQ_CST);
				t->svcin = 0;
			}
			t->svcdepth = 0;
			fin = !others_inside(p, t->tskid) && prc_mark(p, p->exitcd);
			if ( fin && p->stuck > 0 ) {
				DLOG(SYS, (UB*)"TessronOS: pid %d: the last task inside a call came out\n", p->pid);
			}
		} else if ( p->ending ) {
			end = TRUE;
			fin = prc_mark(p, p->exitcd);	/* marked: only who finishes it is decided */
		} else if ( ZAPPED(p, t->tskid) ) {
			end = TRUE;			/* exec_alone deletes it */
			if ( t->svcin > 0 ) {
				(void)__atomic_sub_fetch(&p->incall, t->svcin, __ATOMIC_SEQ_CST);
				t->svcin = 0;
			}
			t->svcdepth = 0;
		}
	}
	tk_unl_mtx(prc_mtxid);

	if ( fault && pan ) {
		tm_printf((UB*)"TessronOS: the kernel touched %lx of pid %d without making sure of it: it ends\n",
			  va, pid);
	} else if ( fault ) {
		tm_printf((UB*)"TessronOS: pid %d handed the kernel %lx, not its own: it ends\n",
			  pid, va);
	}
	if ( note ) {
		flt_put(&info);
	}
	if ( end ) {
		if ( fin ) {
			prc_finish(p);
		} else if ( fault ) {
			prc_rouse(pid);		/* marked here: its other tasks in a wait come out */
		}
		tk_ext_tsk();			/* no return */
	}
}

/*
 * The kernel met an address below the kernel half that was not mapped,
 * or not to be written, while the task on the space ttbr0 was in a call
 * (the exception handler, interrupts disabled). When the address is in
 * a process's half and the task is one of that process's, the page
 * is given a page of nothing (knl_space_sink) so that the call can run
 * to its end without leaving a volume, a store or a lock half done, and
 * the process is marked to end as the call returns. FALSE leaves the
 * fault to stop the system. No lock is taken: the faulting code may
 * hold any of them. The control blocks of the running task and of its
 * process stay while it runs.
 */
EXPORT BOOL knl_prc_kfault( UD ttbr0, ID tskid, UBINT va, UD esr, UD elr, UD lr )
{
	T_PCB	*p;
	TCB	*t = knl_tsk_tcb(tskid);

	if ( va < USER_LOW_VA || va >= USER_STACK_TOP ) {
		return FALSE;
	}
	p = ttbr0_to_pcb(ttbr0);
	if ( p == NULL || t == NULL || t->owner != p->pid || p->space.l0_pa == 0 ) {
		return FALSE;
	}
	if ( knl_space_sink(&p->space, va) < E_OK ) {
		return FALSE;
	}
	if ( !p->kfault ) {
		p->kfault_va = va;
		p->kfault_esr = esr;
		p->kfault_elr = elr;
		p->kfault_lr = lr;
		p->kfault_pan = FALSE;
		p->kfault = TRUE;
		kfault_count(1);
	}
	return TRUE;
}

/*
 * The kernel touched a page of the process on the space ttbr0, one EL0
 * may reach, without opening the way to it (PAN; the exception handler,
 * interrupts disabled): it had not made sure of the address, or forgot
 * to say it had. The exception handler lets the call go on to its end
 * with the way open, as a call cut short would leave a volume, a store
 * or a lock half done; the process, which can no longer be trusted to
 * have handed only what it meant to, is marked to end as the call
 * returns. FALSE when the task is not one of the process's. No lock is
 * taken, as in knl_prc_kfault.
 */
EXPORT BOOL knl_prc_kpan( UD ttbr0, ID tskid, UBINT va, UD esr, UD elr, UD lr )
{
	T_PCB	*p = ttbr0_to_pcb(ttbr0);
	TCB	*t = knl_tsk_tcb(tskid);

	if ( p == NULL || t == NULL || t->owner != p->pid ) {
		return FALSE;
	}
	if ( !p->kfault ) {
		p->kfault_va = va;
		p->kfault_esr = esr;
		p->kfault_elr = elr;
		p->kfault_lr = lr;
		p->kfault_pan = TRUE;
		p->kfault = TRUE;
		kfault_count(1);
	}
	return TRUE;
}

/*
 * A translation or permission fault of the calling task at EL0 (the
 * exception handler, with interrupts enabled; esr and va as the
 * processor gave them). TRUE when the access is to be made again: the
 * page's entry allows it by now (another task of the process changed
 * it while the access was under way: a page changed is unmapped for a
 * moment), or it is a page of a stretch written and run by turns,
 * turned for the access (knl_umem_fault). FALSE leaves the fault to end
 * the process.
 */
EXPORT BOOL knl_prc_ufault( UBINT va, UD esr )
{
	T_PCB	*p;
	UD	ent;
	UINT	acc;
	INT	k = 0;
	BOOL	ok = FALSE;

	if ( knl_ufault_unfixable(esr) || va < USER_LOW_VA || va >= USER_STACK_TOP ) {
		return FALSE;
	}
	if ( knl_ufault_is_exec(esr) ) {
		acc = UM_ACC_EXEC;
	} else if ( knl_ufault_is_data(esr) ) {
		acc = knl_ufault_is_write(esr) ? UM_ACC_WRITE : UM_ACC_READ;
	} else {
		return FALSE;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL && p->space.l0_pa != 0 ) {
		ent = knl_pt_entry(p->space.l0_pa, va & ~(UBINT)( PAGE_SIZE - 1 ));
		if ( acc == UM_ACC_WRITE && ( ent & PTE_SW_COWW ) != 0 ) {
			ok = knl_space_cow(&p->space, va);	/* shared since fork: copied first (design 5.10.6) */
			k = 0;
		} else if ( ent != 0 && PTE_USER_R(ent)
		  && ( acc != UM_ACC_WRITE || PTE_USER_W(ent) )
		  && ( acc != UM_ACC_EXEC || PTE_USER_X(ent) ) ) {
			knl_tlb_flush_va(va);
			ok = TRUE;
			k = 1;
		} else {
			ok = knl_umem_fault(p->umem, &p->space, va, acc);
			k = 2;
		}
		if ( ok ) p->nflt[k]++;		/* under prc_lock */
	}
	tk_unl_mtx(prc_mtxid);

	return ok;
}

/* ---------------------------------------------------------------- a fault handed back (ts_def_flt) */

/* The faults handed to a process's entry the console is told of (the first ones) */
#define FLT_TELL_MAX	8

EXPORT ER ts_def_flt( void (*f)( T_TSFLT *flt ) )
{
	T_PCB	*p;
	UBINT	va = (UBINT)f;
	ER	er = E_OK;

	if ( f != NULL && ( va < USER_LOW_VA || va >= USER_STACK_TOP || ( va & UFLT_PC_MASK ) != 0 ) ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) {
		p->flt_entry = (UD)va;
	} else {
		er = E_CTX;			/* a task of the system's own has no such entry */
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

/* Calls only from the SVC gateway, which hands it the frame (knl_prc_flt_return) */
EXPORT ER ts_flt_ret( CONST T_TSFLT *flt )
{
	(void)flt;
	return E_CTX;
}

EXPORT BOOL knl_prc_flt_give( void *frame, UD esr, UD far )
{
	UD	*f = (UD *)frame;
	T_PCB	*p;
	T_TSFLT	c;
	UD	entry = 0;
	UBINT	sp;
	ID	pid = 0;
	BOOL	tell = FALSE;

	if ( !knl_ufault_is_data(esr) ) {
		return FALSE;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL && !p->ending ) {
		entry = p->flt_entry;
		pid = p->pid;
		if ( entry != 0 && p->flt_told < FLT_TELL_MAX ) {
			p->flt_told++;
			tell = TRUE;
		}
	}
	tk_unl_mtx(prc_mtxid);
	if ( entry == 0 ) {
		return FALSE;
	}

	knl_memset(&c, 0, sizeof(c));
	knl_uflt_from_frame(&c, f);
	knl_uflt_set_fault(&c, far, esr);
	knl_uflt_save_fp(&c);

	/*
	 * The picture goes on the task's own stack, below where it was and
	 * below the red zone the function there may be using, at the
	 * alignment of T_TSFLT: the entry's code reads it as such (on x86-64
	 * with SSE loads that fault on an address not a multiple of 16),
	 * while the task's own stack pointer may be only a multiple of 8.
	 */
	sp = ( (UBINT)knl_uframe_sp(f) - UFLT_RED_ZONE - sizeof(c) )
	   & ~(UBINT)( UFLT_SP_MASK | ( __alignof__(T_TSFLT) - 1 ) );
	if ( sp >= (UBINT)knl_uframe_sp(f) || !knl_prc_user_ok(pid, (CONST void *)sp, sizeof(c), TRUE) ) {
		return FALSE;
	}

	/*
	 * What the fault was, on the console: when the entry cannot put it
	 * right the process ends on the same access again, and if the entry
	 * itself fails, this is all that tells of the first one. The first
	 * few of each process only.
	 */
	if ( tell ) {
		DLOG(SYS, (UB*)"TessronOS: pid %d task %d: fault handed to the program, syndrome %lx"
			  " address %lx pc %lx sp %lx\n",
			  pid, tk_get_tid(), esr, far, (UD)c.pc, (UD)c.sp);
	}
	knl_ua_put((void *)sp, &c, sizeof(c));
	knl_uframe_arg(f, 0, sp);
	knl_uframe_call(f, entry, sp);		/* the entry does not return: it calls ts_flt_ret */

	return TRUE;
}

EXPORT ER knl_prc_flt_return( void *frame, CONST T_TSFLT *uflt )
{
	UD	*f = (UD *)frame;
	T_TSFLT	c;

	if ( !knl_prc_user_ok(ts_get_pid(), uflt, sizeof(c), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(&c, uflt, sizeof(c));
	if ( c.pc < USER_LOW_VA || c.pc >= USER_STACK_TOP || ( c.pc & UFLT_PC_MASK ) != 0
	  || c.sp < USER_LOW_VA || c.sp > USER_STACK_TOP || ( c.sp & UFLT_SP_MASK ) != 0 ) {
		return E_PAR;
	}
	knl_uflt_to_frame(f, &c);
	knl_uflt_load_fp(&c);

	return E_OK;
}

/*
 * The faults of process pid's tasks put right by knl_prc_ufault, by
 * kind (T_PCB.nflt). For measuring what a program costs.
 */
EXPORT ER knl_prc_faults( ID pid, UD out[3] )
{
	T_PCB	*p;
	ER	er = E_NOEXS;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used ) {
		out[0] = p->nflt[0];
		out[1] = p->nflt[1];
		out[2] = p->nflt[2];
		er = E_OK;
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

/*
 * What the pages of process pid's reservations allow (knl_umem_wx):
 * pages there, writable, executable, both, and the turns of the
 * stretches written and run by turns. For the tests.
 */
EXPORT ER knl_prc_mem_wx( ID pid, UD out[6] )
{
	T_PCB	*p;
	ER	er = E_NOEXS;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used && p->space.l0_pa != 0 ) {
		knl_umem_wx(p->umem, &p->space, out);
		er = E_OK;
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

/*
 * The kernel's view of a process's memory for a transfer by a device
 * (design 10.8): the linear map address of the memory at uaddr in the
 * calling process, and how many bytes from there up to len lie in pages
 * that follow one another in memory. 'into' is TRUE when the device
 * writes the memory: the pages must then be the process's to write.
 * A process's pages outside the shared window go only when the space
 * is taken down, which does not happen while one of its tasks is inside
 * a call (knl_prc_call_enter), or when the process takes them away
 * itself, which then holds them back until every call that was lent
 * pages by this is out (indma); so the answer holds until the call
 * returns; the shared window's pages may be taken out by another
 * process and are not given, nor are the tasks' stacks above it, which
 * go with their tasks. E_PAR when
 * the caller is not a task of a process inside such a call, or the
 * first page is not there. Nothing is locked: the caller holds the
 * file layer's locks, and the only tables read are of the caller's own
 * space.
 */
EXPORT INT knl_prc_dma( CONST void *uaddr, INT len, BOOL into, void **p_kaddr )
{
	T_PCB	*p;
	TCB	*t;
	UBINT	va = (UBINT)uaddr, end, pg;
	UD	e, pa, first = 0, next = 0;

	if ( len <= 0 || p_kaddr == NULL || knl_self_ctxtsk() == NULL ) {
		return E_PAR;
	}
	p = cur_pcb();
	t = prc_task(p);
	if ( t == NULL || t->svcin <= 0 || p->space.l0_pa == 0 ) {
		return E_PAR;
	}
	end = va + (UBINT)len;
	if ( end < va || va < USER_TEXT_VA || va >= SHM_WINDOW_BASE ) {
		return E_PAR;
	}
	if ( end > SHM_WINDOW_BASE ) {
		end = SHM_WINDOW_BASE;
	}
	/*
	 * The call counted among those that lend the pages before the
	 * tables are read, past a full barrier: a page taken away meanwhile
	 * is either seen gone here, or held back by the count until the call
	 * is out (umem_settle, knl_prc_call_leave)
	 */
	if ( t->svcdma == 0 ) {
		t->svcdma = 1;
		(void)__atomic_add_fetch(&p->indma, 1, __ATOMIC_SEQ_CST);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
	}
	for ( pg = va & PAGE_MASK; pg < end; pg += PAGE_SIZE ) {
		e = knl_pt_entry(p->space.l0_pa, pg);

		/* the process may read it, and write it when it is to be written into */
		if ( e == 0 || !PTE_USER_OK(e, into) ) {
			break;
		}
		pa = e & PTE_ADDR_MASK;
		if ( pg == ( va & PAGE_MASK ) ) {
			first = pa;
		} else if ( pa != next ) {
			break;
		}
		next = pa + PAGE_SIZE;
	}
	if ( pg == ( va & PAGE_MASK ) ) {
		return E_PAR;			/* not even the first page */
	}
	*p_kaddr = PA2VA(first + ( va & ~PAGE_MASK ));

	return (INT)( ( ( pg < end ) ? pg : end ) - va );
}

/* Whether the calling task's process is to end as soon as it is out of the layer it is in */
EXPORT BOOL knl_prc_ending( void )
{
	T_PCB	*p = cur_pcb();		/* the caller's own: it stays while the caller runs */

	return (BOOL)( p != NULL && ( ENDING(p) || ZAPPED(p, tk_get_tid()) ) );
}

/*
 * Called from the kernel when a task of a process faults at EL0 (design
 * 9.11), on that task, which ends when this returns. The process ends
 * with it: finished here, or by the last of its other tasks to come
 * out of a bracketed call. The fault is recorded for the desktop when
 * it is what ends the process: not for a process already ending, nor
 * for a second task of it faulting as well.
 */
/*
 * The code around where a task of the process at EL0 met its exception,
 * as the process's pages hold it, into the record: read through the
 * process's own mapping (the faulting task's space is the one in use),
 * four bytes at a time, those on a page not mapped left out. Set beside
 * the instruction the processor reported, it tells a program that is
 * not the one thought apart from pages that changed under it. Put on
 * the console too.
 */
LOCAL void flt_code( UD ttbr0, T_PRCFLT *f )
{
	UD	l0 = ttbr0 & PTE_ADDR_MASK;
	UBINT	va = (UBINT)f->elr - TS_FLT_CODE_BACK, w;
	UW	*code = (UW *)f->code;
	INT	i;

	f->codeok = 0;
	f->codepa = knl_pt_lookup(l0, (UBINT)f->elr & PAGE_MASK);
	if ( f->codepa != ~(UD)0 ) {
		f->codepa += (UBINT)f->elr & ~PAGE_MASK;
	}
	for ( i = 0; i < TS_FLT_CODE / 4; i++ ) {
		w = va + (UBINT)i * 4;
		code[i] = 0;
		if ( w < USER_LOW_VA || w + 4 > USER_STACK_TOP
		  || knl_pt_lookup(l0, w & PAGE_MASK) == ~(UD)0
		  || knl_pt_lookup(l0, ( w + 3 ) & PAGE_MASK) == ~(UD)0 ) {
			continue;
		}
		knl_ua_get(&code[i], (CONST void *)w, 4);
		f->codeok |= 1U << i;
	}
	tm_printf((UB*)"TessronOS: task %d code at %lx (pa %lx) from -%d:"
		  " %08x %08x %08x %08x [%08x] %08x %08x %08x (read %02x)\n",
		  f->tskid, f->elr, f->codepa, TS_FLT_CODE_BACK,
		  code[0], code[1], code[2], code[3], code[4], code[5], code[6], code[7], f->codeok);
}

EXPORT void knl_prc_abort( UD ttbr0, INT abortcd, CONST T_PRCFLT *f )
{
	T_PCB	*p;
	BOOL	fin = FALSE, note = FALSE;
	T_PRCFLT info, fc;

	if ( f != NULL && f->kind == TS_FLT_EL0 ) {
		fc = *f;
		flt_code(ttbr0, &fc);
		f = &fc;
	}
	prc_lock();
	p = ttbr0_to_pcb(ttbr0);
	if ( p != NULL ) {
		if ( !p->ending && f != NULL ) {
			flt_note(p, abortcd, f, &info);
			note = TRUE;
		}
		fin = prc_mark(p, abortcd);
	}
	tk_unl_mtx(prc_mtxid);

	if ( note ) {
		flt_put(&info);
	}
	if ( fin ) {
		prc_finish(p);
	}
}

/* The role's bytes, at most TS_PRC_ROLE - 1 */
LOCAL INT role_len( CONST UB *role )
{
	INT	n = 0;

	while ( role != NULL && n < TS_PRC_ROLE - 1 && role[n] != 0 ) {
		n++;
	}
	return n;
}

/*
 * A name a person knows the program by: the name of the program object
 * it was started from, or else the file, or else its number; its role
 * after it in parentheses when it has one, the name cut short to leave
 * room for it. max is at least 16.
 */
LOCAL INT name_of( ID pid, CONST TS_UUID *prog, CONST UB *file, CONST UB *role, UB *buf, INT max )
{
	UB	*nm;
	SZ	nl = 0;
	INT	n = 0, rl = role_len(role), room = max - 1;

	if ( buf == NULL || max < 16 ) {
		return 0;
	}
	if ( rl > 0 && rl + 2 + 8 <= room ) {
		room -= rl + 2;			/* "(" role ")" after the name, which keeps 8 bytes at least */
	} else {
		rl = 0;
	}
	buf[0] = 0;
	if ( prog != NULL && !( prog->d.hi == 0 && prog->d.lo == 0 )
	  && ( nm = knl_ob_name(prog, &nl, NULL) ) != NULL ) {
		n = (INT)knl_utf8_fit(nm, nl, room);		/* never half a character */
		knl_memcpy(buf, nm, n);
		Kfree(nm);
	}
	if ( n == 0 && file != NULL ) {
		while ( n < room && n < TS_FLT_FILE && file[n] != 0 ) {
			buf[n] = file[n];
			n++;
		}
	}
	if ( n == 0 ) {
		n = tm_sprintf(buf, (CONST UB *)"pid %d", pid);
	}
	if ( rl > 0 ) {
		buf[n++] = '(';
		knl_memcpy(buf + n, role, rl);
		n += rl;
		buf[n++] = ')';
	}
	buf[n] = 0;
	return n;
}

/* The same whole: the program object's name as long as it is, else the file or the number, and the role */
EXPORT UB *knl_prc_name_dup( ID pid, SZ *p_len )
{
	T_PCB	*p;
	TS_UUID	prog;
	UB	file[TS_FLT_FILE], role[TS_PRC_ROLE], *nm = NULL, *all;
	SZ	nl = 0;
	INT	rl;

	knl_memset(&prog, 0, sizeof(prog));
	file[0] = 0;
	role[0] = 0;
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL ) {
		prog = p->prog;
		knl_memcpy(file, p->file, TS_FLT_FILE);
		knl_memcpy(role, p->role, TS_PRC_ROLE);
	}
	tk_unl_mtx(prc_mtxid);

	if ( !( prog.d.hi == 0 && prog.d.lo == 0 ) ) {
		nm = knl_ob_name(&prog, &nl, NULL);
		if ( nm != NULL && nl == 0 ) {
			Kfree(nm);
			nm = NULL;
		}
	}
	if ( nm == NULL ) {
		/* the file, or the number, and the role: as knl_prc_name puts them, never longer than these */
		nm = (UB *)Kmalloc(TS_FLT_FILE + TS_PRC_ROLE + 16);
		if ( nm == NULL ) {
			return NULL;
		}
		nl = name_of(pid, NULL, file, role, nm, TS_FLT_FILE + TS_PRC_ROLE + 16);
	} else if ( ( rl = role_len(role) ) > 0 ) {
		all = (UB *)Kmalloc(nl + rl + 3);
		if ( all != NULL ) {
			knl_memcpy(all, nm, nl);
			all[nl] = '(';
			knl_memcpy(all + nl + 1, role, rl);
			all[nl + 1 + rl] = ')';
			all[nl + 2 + rl] = 0;
			Kfree(nm);
			nm = all;
			nl += rl + 2;
		}
	}
	if ( p_len != NULL ) {
		*p_len = nl;
	}
	return nm;
}

EXPORT INT knl_prc_name( ID pid, UB *buf, INT max )
{
	T_PCB	*p;
	TS_UUID	prog;
	UB	file[TS_FLT_FILE], role[TS_PRC_ROLE];

	knl_memset(&prog, 0, sizeof(prog));
	file[0] = 0;
	role[0] = 0;
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL ) {
		prog = p->prog;
		knl_memcpy(file, p->file, TS_FLT_FILE);
		knl_memcpy(role, p->role, TS_PRC_ROLE);
	}
	tk_unl_mtx(prc_mtxid);

	return name_of(pid, &prog, file, role, buf, max);
}

EXPORT ER knl_prc_set_role( ID pid, CONST UB *role, INT len )
{
	T_PCB	*p;
	ER	er = E_OK;
	INT	n;

	if ( len < 0 || ( len > 0 && role == NULL ) ) {
		return E_PAR;
	}
	n = ( len > 0 ) ? (INT)knl_utf8_fit(role, (SZ)len, TS_PRC_ROLE - 1) : 0;	/* never half a character */
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->state != PS_RUNNING ) {
		er = E_NOEXS;
	} else {
		knl_memset(p->role, 0, TS_PRC_ROLE);
		if ( n > 0 ) {
			knl_memcpy(p->role, role, n);
		}
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

EXPORT INT knl_prc_role( ID pid, UB *buf, INT max )
{
	T_PCB	*p;
	INT	n = E_NOEXS;

	if ( buf == NULL || max <= 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used ) {
		for ( n = 0; n < TS_PRC_ROLE && p->role[n] != 0; n++ ) ;
		n = (INT)knl_utf8_fit(p->role, (SZ)n, (SZ)( max - 1 ));	/* never half a character */
		knl_memcpy(buf, p->role, n);
		buf[n] = 0;
	}
	tk_unl_mtx(prc_mtxid);
	return n;
}

/* The space walked under the table's lock, which keeps it while it is read */
EXPORT INT knl_prc_runs( ID pid, UBINT *s, UBINT *e, UINT *prot, INT max, UBINT *p_brk )
{
	T_PCB	*p;
	INT	n = E_NOEXS;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used && p->space.l0_pa != 0 ) {
		n = knl_umem_runs(&p->space, USER_LOW_VA, USER_STACK_TOP, s, e, prot, max);
		if ( p_brk != NULL ) *p_brk = (UBINT)p->brk;
	}
	tk_unl_mtx(prc_mtxid);
	return n;
}

/*
 * The file a process was started from, read without the table's lock
 * and without allocating: for what is said as the system stops
 * (lockup.c), where neither can be had. The name may be one being
 * written; at worst it is wrong, never out of the table. Answers the
 * length put in buf, 0 when there is no such process.
 */
EXPORT INT knl_prc_file_peek( ID pid, UB *buf, INT max )
{
	T_PCB	*p = pid_to_pcb(pid);
	INT	n = 0;

	if ( p != NULL && p->used ) {
		while ( n < max - 1 && n < TS_FLT_FILE && p->file[n] != 0 ) {
			buf[n] = p->file[n];
			n++;
		}
	}
	if ( max > 0 ) {
		buf[n] = 0;
	}
	return n;
}

EXPORT INT knl_prc_flt_name( CONST T_PRCFLT *f, UB *buf, INT max )
{
	return ( f != NULL ) ? name_of(f->pid, &f->prog, f->file, f->role, buf, max) : 0;
}

/*
 * End a process from the keyboard. A process the system needs is left
 * alone: init, and whatever the kernel started with TS_PRC_SYSTEM.
 */
EXPORT ER knl_prc_force_end( ID pid )
{
	T_PCB	*p;
	ER	er = E_OK;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || p->state == PS_ZOMBIE || p->state == PS_NONEXIST ) {
		er = E_NOEXS;
	} else if ( p->sys || pid == prc_init_pid ) {
		er = E_OACV;
	} else if ( p->ending ) {
		er = E_OBJ;
	}
	tk_unl_mtx(prc_mtxid);
	if ( er < E_OK ) {
		return er;
	}
	DLOG(SYS, (UB*)"TessronOS: pid %d ended from the keyboard (Shift+Pause)\n", pid);

	return ts_ter_prc(pid, TS_ABORT_TERM);
}

/* Whether the process pid of generation gen has finished: gone, or its end told */
LOCAL BOOL prc_done( ID pid, UW gen )
{
	T_PCB	*p;
	T_RFLG	rf;
	BOOL	done;

	prc_lock();
	p = pid_to_pcb(pid);
	done = (BOOL)( p == NULL || !p->used || p->gen != gen
		    || ( p->flgid > 0 && tk_ref_flg(p->flgid, &rf) >= E_OK
		      && ( rf.flgptn & PRC_FLG_EXIT ) != 0 ) );
	tk_unl_mtx(prc_mtxid);

	return done;
}

/* The waits of a process's tasks that only wait for something to happen, cut (tsk_cut_wait): how many were */
LOCAL INT prc_cut_waits( ID pid )
{
	ID	tids[TS_PRC_TSK_MAX];
	INT	n, i, cut = 0;

	prc_lock();
	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	tk_unl_mtx(prc_mtxid);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		if ( tsk_cut_wait(tids[i]) ) {
			cut++;
		}
	}
	return cut;
}

/*
 * Whether a task of p other than self is inside a call of any class,
 * not dormant. Called with the lock held.
 */
LOCAL BOOL others_inside( T_PCB *p, ID self )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_RTSK	r;
	INT	n, i;

	n = knl_own_list(TK_OWN_TSK, p->pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		TCB	*t = knl_tsk_tcb(tids[i]);

		if ( tids[i] == self || t == NULL || tk_ref_tsk(tids[i], &r) < E_OK || r.tskstat == TTS_DMT ) {
			continue;
		}
		if ( tsk_inside(t, HALT_USER) ) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * End a process that did not end when it was asked to (design 5.5.4).
 * First as ts_ter_prc would, then its waits that are not for a lock are
 * cut and it is given PRC_KILL_WAIT to come out of its calls by itself.
 * What has not ended by then is ended as a process's task may be ended:
 * the tasks in the program are stopped there, and a task inside a call
 * of any class is not stopped -- it holds the kernel's locks, and what
 * they guard would be left half changed. Such a task ends as it comes
 * out of its call, and the last of them to come out finishes the
 * process (knl_prc_call_leave). One that never comes out stays,
 * counted (stuck) and said; the process is then left ending.
 * E_BUSY when some were still inside.
 */
EXPORT ER knl_prc_kill( ID pid )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_PCB	*p;
	UW	gen = 0;
	INT	n, i, k, inside = 0, held = 0, cut = 0;
	BOOL	fin = FALSE;
	ER	er = E_OK;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->state == PS_ZOMBIE || p->state == PS_NONEXIST ) {
		er = E_NOEXS;
	} else if ( p->sys || pid == prc_init_pid ) {
		er = E_OACV;
	} else if ( p->killed ) {
		er = E_OBJ;			/* done once: only its calls' coming out is left */
	} else {
		gen = p->gen;
		fin = prc_mark(p, TS_ABORT_TERM);
	}
	tk_unl_mtx(prc_mtxid);
	if ( er < E_OK ) {
		return er;
	}
	if ( fin ) {
		prc_finish(p);			/* it was in no call after all */
		return E_OK;
	}
	DLOG(SYS, (UB*)"TessronOS: pid %d is ended by force: the waits of its tasks are cut\n", pid);

	for ( k = 0; k < PRC_KILL_WAIT / PRC_KILL_STEP; k++ ) {
		if ( prc_done(pid, gen) ) {
			return E_OK;
		}
		if ( k % 4 == 0 ) {
			cut += prc_cut_waits(pid);
		}
		tk_dly_tsk(PRC_KILL_STEP);
	}
	if ( prc_done(pid, gen) ) {
		return E_OK;
	}

	/* those in the program stopped there; those inside a call left to come out */
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || p->gen != gen ) {
		tk_unl_mtx(prc_mtxid);
		return E_OK;
	}
	p->killed = TRUE;			/* from here every call that comes out ends its task */
	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		TCB	*t = knl_tsk_tcb(tids[i]);

		if ( !tsk_halt(tids[i], HALT_USER) ) {
			inside++;
			if ( t != NULL && t->mtxlist != NULL ) {
				held++;
			}
		}
	}
	p->stuck = inside;
	if ( inside == 0 && !p->finishing ) {
		p->finishing = TRUE;
		fin = TRUE;
	}
	tk_unl_mtx(prc_mtxid);

	if ( inside > 0 ) {
		ID	wid = 0;
		UW	w = knl_prc_stuck_wait(pid, &wid);

		prc_lock();
		if ( pid_to_pcb(pid) == p && p->gen == gen ) {
			p->stuck_wait = w;
			p->stuck_wid = wid;
		}
		tk_unl_mtx(prc_mtxid);
		DLOG(SYS, (UB*)"TessronOS: pid %d: %d wait(s) cut, %d task(s) still inside a call "
			  "(%d holding a mutex, wait %x on %d): not stopped there, they end as they come out\n",
			  pid, cut, inside, held, w, wid);
		(void)prc_cut_waits(pid);
		return E_BUSY;
	}
	DLOG(SYS, (UB*)"TessronOS: pid %d: %d wait(s) cut, its tasks stopped in the program\n", pid, cut);
	if ( fin ) {
		prc_finish(p);
	}
	return E_OK;
}

/* What the list of 強制終了 shows of a process */
LOCAL UD cyc_ms( UD cyc )
{
	UD	f;

	f = SysCounterFreq();
	return ( f != 0 ) ? cyc / ( f / 1000 ) : 0;
}

EXPORT ER knl_prc_info( ID pid, T_PRCINFO *pi )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_PCB	*p;
	T_RFLG	rf;
	UD	now = 0, cyc = 0;
	INT	n, i;

	if ( pi == NULL ) {
		return E_PAR;
	}
	knl_memset(pi, 0, sizeof(*pi));
	(void)ts_get_mono(&now);
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	pi->pid = p->pid;
	pi->ppid = p->ppid;
	pi->state = p->state;
	pi->sys = (BOOL)( p->sys || pid == prc_init_pid );
	pi->ending = p->ending;
	pi->killed = p->killed;
	pi->ending_ms = ( p->ending && p->end_at != 0 && now > p->end_at )
		      ? (UW)( ( now - p->end_at ) / 1000000ULL ) : 0;
	pi->incall = INCALL(p);
	pi->done = (BOOL)( p->flgid > 0 && tk_ref_flg(p->flgid, &rf) >= E_OK
			&& ( rf.flgptn & PRC_FLG_EXIT ) != 0 );
	pi->memsz = p->memsz + knl_umem_bytes(p->umem);
	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	pi->ntsk = n;
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		TCB	*t = knl_tsk_tcb(tids[i]);

		if ( t != NULL && t->owner == pid ) {
			cyc += t->runcyc;
		}
	}
	pi->pgid = p->pgid;
	pi->sid = p->sid;
	pi->ctty = p->ctty;
	pi->stopped = p->stopped;
	pi->start_ms = p->start_at / 1000000ULL;
	tk_unl_mtx(prc_mtxid);
	pi->cpu_ms = cyc_ms(cyc);

	return E_OK;
}

/*
 * What holds a process left ending (design 5.5.4): the wait (TTW_*) of
 * the first of its tasks still inside a call that waits, and the
 * object it waits for in *p_wid; 0 when those inside are running, or
 * none is inside. Shown in the list of 強制終了 for the person to see
 * what the process stays for.
 */
EXPORT UW knl_prc_stuck_wait( ID pid, ID *p_wid )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_RTSK	r;
	INT	n, i;
	UW	w = 0;

	if ( p_wid != NULL ) *p_wid = 0;
	prc_lock();
	n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX && w == 0; i++ ) {
		TCB	*t = knl_tsk_tcb(tids[i]);

		if ( t == NULL || !tsk_inside(t, HALT_USER) || tk_ref_tsk(tids[i], &r) < E_OK
		  || ( r.tskstat & TTS_WAI ) == 0 ) {
			continue;
		}
		w = r.tskwait;
		if ( p_wid != NULL ) *p_wid = r.wid;
	}
	tk_unl_mtx(prc_mtxid);
	return w;
}

/*
 * Start the init process (design 9.14). It is the first program the
 * system runs by itself, and it takes over the children of any process
 * that ends before them. Returns its pid, or an error when there is no
 * program to start; a system without one keeps running usermain() alone.
 */
EXPORT ID knl_start_init( CONST char *path )
{
	T_CPRC	cprc;
	T_FSTAT	st;
	UW	arg[2];
	ID	pid;

	if ( path == NULL ) {
		return E_PAR;
	}
	if ( fs_stat(path, &st) < EX_OK ) {
		return E_NOEXS;
	}
	/* init is given an argument block of zeros, so a program that reads
	   one finds a mapped page rather than faulting */
	arg[0] = 0;
	arg[1] = 0;

	cprc.pri    = CNF_INIT_PRI;
	cprc.prcatr = TS_PRC_SYSTEM;
	cprc.stksz  = 0;
	cprc.arg    = arg;
	cprc.argsz  = sizeof(arg);

	pid = ts_cre_prc(path, &cprc);
	if ( pid > 0 ) {
		prc_lock();
		prc_init_pid = pid;
		tk_unl_mtx(prc_mtxid);
		DLOG(SYS, (UB*)"TessronOS: init started as pid %d from %s\n", pid, path);
	}

	return pid;
}

/* The control blocks there are: processes running, ending, and ended and not yet freed */
EXPORT ID knl_prc_reaper_tid( void )
{
	return prc_reaper_tid;
}

EXPORT INT knl_prc_count( void )
{
	return prc_count;
}

EXPORT ID knl_init_pid( void )
{
	return prc_init_pid;
}

/* ---------------------------------------------------------------- messages */

/*
 * Put a message in the queue of another process. Waits while the queue
 * is full, up to the timeout.
 */
EXPORT ER ts_snd_msg( ID pid, CONST T_TSMSG *msg, TMO tmout )
{
	T_PCB	*self;
	ID	from;

	prc_lock();
	self = cur_pcb();
	from = ( self != NULL ) ? self->pid : 0;
	tk_unl_mtx(prc_mtxid);

	return snd_msg_as(pid, msg, tmout, from);
}

/*
 * A wait for a message queue's semaphore, marked as one that only waits
 * for something to happen (msg_wsem), so that a process marked to end
 * has it cut (tsk_cut_wait) and the call comes out with E_DISWAI. A
 * semaphore wait that is cut takes no count: the count goes to the next
 * waiter, and no message or room is lost.
 */
LOCAL ER msg_sem_wait( ID sem, TMO tmout )
{
	ID	tid = tk_get_tid();
	BOOL	mark = (BOOL)( tid > 0 && tid <= CNF_MAX_TSKID );
	ER	er;

	if ( mark ) __atomic_store_n(&msg_wsem[tid - 1], sem, __ATOMIC_SEQ_CST);
	if ( knl_prc_ending() ) {
		er = E_RLWAI;			/* already to end: not waited */
	} else {
		er = tk_wai_sem(sem, 1, tmout);
	}
	if ( mark ) __atomic_store_n(&msg_wsem[tid - 1], 0, __ATOMIC_SEQ_CST);
	return ( er == E_RLWAI ) ? E_DISWAI : er;
}

/* The same, the message said to be from 'from' */
LOCAL ER snd_msg_as( ID pid, CONST T_TSMSG *msg, TMO tmout, ID from )
{
	T_PCB	*p;
	ID	sem;
	UW	gen;
	ER	er;

	if ( msg == NULL || msg->size > TS_MSG_MAX ) {
		return E_PAR;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || p->state != PS_RUNNING ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	er = msgq_ready(p);
	sem = p->msg_free;
	gen = p->gen;
	tk_unl_mtx(prc_mtxid);
	if ( er < E_OK ) {
		return er;
	}

	er = msg_sem_wait(sem, tmout);
	if ( er < E_OK ) {
		return er;			/* the queue stayed full */
	}

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || p->gen != gen || p->msgq == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;			/* it ended while we waited */
	}
	p->msgq[p->msg_tail] = *msg;
	p->msgq[p->msg_tail].from = from;
	p->msg_tail = (p->msg_tail + 1) % TS_MSG_QLEN;
	sem = p->msg_used;
	tk_unl_mtx(prc_mtxid);

	tk_sig_sem(sem, 1);

	return E_OK;
}

/*
 * Take the oldest message of the calling process.
 */
EXPORT ER ts_rcv_msg( T_TSMSG *buf, TMO tmout )
{
	T_PCB	*p;
	ID	sem;
	ER	er;

	if ( buf == NULL ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;			/* not a process */
	}
	er = msgq_ready(p);
	sem = p->msg_used;
	tk_unl_mtx(prc_mtxid);
	if ( er < E_OK ) {
		return er;
	}

	er = msg_sem_wait(sem, tmout);
	if ( er < E_OK ) {
		return er;			/* nothing arrived */
	}

	prc_lock();
	*buf = p->msgq[p->msg_head];
	p->msg_head = (p->msg_head + 1) % TS_MSG_QLEN;
	sem = p->msg_free;
	tk_unl_mtx(prc_mtxid);

	tk_sig_sem(sem, 1);

	return E_OK;
}

/* ---------------------------------------------------------------- wait */

EXPORT ER ts_wai_prc( ID pid, T_PSTS *pk_psts, TMO tmout )
{
	T_PCB	*p = NULL, *c;
	T_PCB	*self;
	QUEUE	*q;
	UINT	ptn;
	ID	flgid, gone;
	UW	gen;
	ER	er;

	prc_lock();
	self = cur_pcb();

	if ( pid == TS_PRC_ANY ) {
		ID	myid = ( self != NULL ) ? self->pid : 0;

		FOR_EACH_PCB(c, q) {
			if ( c->ppid == myid ) { p = c; break; }
		}
	} else {
		p = pid_to_pcb(pid);
	}
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	flgid = p->flgid;
	pid = p->pid;
	gen = p->gen;
	p->waiters++;			/* not freed for want of a collector meanwhile */
	tk_unl_mtx(prc_mtxid);

	er = tk_wai_flg(flgid, PRC_FLG_TOLD, TWF_ORW, &ptn, tmout);	/* its end told to the last */

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->gen == gen ) {
		p->waiters--;
	}
	if ( er < E_OK ) {
		tk_unl_mtx(prc_mtxid);
		return er;
	}
	if ( p == NULL || p->gen != gen ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;			/* someone else collected it */
	}
	if ( pk_psts != NULL ) {
		pk_psts->exitcd = p->exitcd;
	}
	/* its children lose their parent: init takes them (design 9.5) */
	FOR_EACH_PCB(c, q) {
		if ( c->ppid == p->pid ) {
			c->ppid = prc_init_pid;
		}
	}
	/* collect: its tasks are leaving the space or have left it, so it can be freed */
	gone = p->pid;
	prc_release(p);			/* unless prc_reaper has done it already */
	p->state = PS_ZOMBIE;
	prc_free(p);			/* p is gone from here */
	tk_unl_mtx(prc_mtxid);

	/* a process that faulted closed nothing itself; its credentials go now */
	prc_close_all(gone);
	knl_ob_prc_gone(gone);

	return E_OK;
}

EXPORT ER ts_ref_prc( ID pid, T_RPRC *pk_rprc )
{
	T_PCB	*p;
	ER	er = E_OK;

	if ( pk_rprc == NULL ) {
		return E_PAR;
	}
	prc_lock();

	p = ( pid == 0 ) ? cur_pcb() : pid_to_pcb(pid);
	if ( p == NULL ) {
		er = E_NOEXS;
	} else {
		pk_rprc->pid     = p->pid;
		pk_rprc->ppid    = p->ppid;
		pk_rprc->state   = p->state;
		pk_rprc->exitcd  = p->exitcd;
		pk_rprc->ntsk    = knl_own_list(TK_OWN_TSK, p->pid, NULL, 0);
		pk_rprc->memsz   = p->memsz + knl_umem_bytes(p->umem);
		pk_rprc->maintsk = p->maintsk;
	}

	tk_unl_mtx(prc_mtxid);

	return er;
}

/* ---------------------------------------------------------------- objects of the core */

/*
 * How many objects of each kind one process may have, and all
 * processes together (design 9.7): a process does not use up a table
 * the kernel and the others draw on. Its main task counts among its
 * tasks.
 */
LOCAL CONST struct {
	INT	one;
	INT	all;
} own_quota[TK_OWN_MBF + 1] = {
	{ TS_PRC_TSK_MAX, CNF_MAX_TSKID - CNF_KNL_TSK_ROOM },
	{ TS_PRC_SEM_MAX, CNF_MAX_SEMID - CNF_KNL_TSK_ROOM },
	{ TS_PRC_FLG_MAX, CNF_MAX_FLGID - CNF_KNL_TSK_ROOM },
	{ TS_PRC_MTX_MAX, CNF_MAX_MTXID - CNF_KNL_TSK_ROOM },
	{ TS_PRC_MBF_MAX, CNF_MAX_MBFID - CNF_KNL_TSK_ROOM },
};

/* ---------------------------------------------------------------- nice (design 5.10.15) */

/*
 * Linux's nice value (-20..19) and the priority of a process's tasks,
 * here alone. Nice 0 is CNF_PRC_PRI, where a process starts whose
 * creator names no priority. The values below 0 share the steps of the
 * time-shared band above it (CNF_RT_PRI_LAST + 1 .. CNF_PRC_PRI - 1),
 * five values a step; those above 0 the steps below it (.. CNF_MAX_TSKPRI).
 * No nice value reaches the real-time band: what runs there (the sound,
 * the input, the drawing) is never overtaken by a process for its nice.
 */
#define NICE_MIN	(-20)
#define NICE_MAX	19
#define TS_PRI_FIRST	( CNF_RT_PRI_LAST + 1 )

EXPORT PRI knl_prc_nice_pri( INT nice )
{
	INT	up = CNF_PRC_PRI - TS_PRI_FIRST, down = CNF_MAX_TSKPRI - CNF_PRC_PRI;

	if ( nice < NICE_MIN ) nice = NICE_MIN;
	if ( nice > NICE_MAX ) nice = NICE_MAX;
	if ( nice < 0 ) {
		return (PRI)( CNF_PRC_PRI - ( -nice * up - NICE_MIN - 1 ) / -NICE_MIN );
	}
	return (PRI)( CNF_PRC_PRI + ( nice * down + NICE_MAX - 1 ) / NICE_MAX );
}

/* The nice value a priority stands for: the least that gives it; 0 in the real-time band */
EXPORT INT knl_prc_pri_nice( PRI pri )
{
	INT	nice;

	if ( pri < TS_PRI_FIRST ) return 0;
	for ( nice = NICE_MIN; nice < NICE_MAX; nice++ ) {
		if ( knl_prc_nice_pri(nice) >= pri ) return nice;
	}
	return NICE_MAX;
}

/* A process's nice value and base priority: E_NOEXS for none */
EXPORT ER knl_prc_nice( ID pid, INT *p_nice, PRI *p_base )
{
	T_PCB	*p;
	ER	er = E_NOEXS;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used ) {
		if ( p_nice != NULL ) *p_nice = p->nice;
		if ( p_base != NULL ) *p_base = p->basepri;
		er = E_OK;
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

/*
 * A process's nice value set (who may is the caller's to say): a process
 * of the time-shared band has its base priority the nice value's, and
 * each of its tasks of that band moved by as much, none above the new
 * base nor past the lowest. One of the real-time band keeps the value
 * only, as Linux's does under SCHED_FIFO: its tasks stay where they are.
 */
EXPORT ER knl_prc_set_nice( ID pid, INT nice )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_RTSK	rt;
	T_PCB	*p;
	PRI	nb;
	INT	n, i, d, np;

	if ( nice < NICE_MIN ) nice = NICE_MIN;
	if ( nice > NICE_MAX ) nice = NICE_MAX;
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->state != PS_RUNNING ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	p->nice = nice;
	if ( p->basepri >= TS_PRI_FIRST ) {
		nb = knl_prc_nice_pri(nice);
		d = (INT)nb - (INT)p->basepri;
		p->basepri = nb;
		n = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
		for ( i = 0; i < n && i < TS_PRC_TSK_MAX && d != 0; i++ ) {
			if ( tk_ref_tsk(tids[i], &rt) < E_OK || rt.tskbpri < TS_PRI_FIRST ) continue;
			np = (INT)rt.tskbpri + d;
			if ( np < nb ) np = nb;
			if ( np > CNF_MAX_TSKPRI ) np = CNF_MAX_TSKPRI;
			if ( np != rt.tskbpri ) (void)tk_chg_pri(tids[i], (PRI)np);
		}
	}
	tk_unl_mtx(prc_mtxid);
	return E_OK;
}

/* The processes made since the start (Linux's processes of /proc/stat) */
EXPORT UD knl_prc_made( void )
{
	return (UD)__atomic_load_n(&prc_gen, __ATOMIC_RELAXED);
}

/* The calling process: its number, main task and base priority; 0 when the caller is not one */
EXPORT ID knl_prc_self( ID *p_main, PRI *p_base )
{
	T_PCB	*p;
	ID	pid = 0;

	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) {
		pid = p->pid;
		if ( p_main != NULL ) *p_main = p->maintsk;
		if ( p_base != NULL ) *p_base = p->basepri;
	}
	tk_unl_mtx(prc_mtxid);

	return pid;
}

LOCAL ER own_room( INT kind, ID pid )
{
	if ( knl_own_list(kind, pid, NULL, 0) >= own_quota[kind].one
	  || knl_own_list(kind, TK_OWN_ANY, NULL, 0) >= own_quota[kind].all ) {
		return E_LIMIT;
	}
	return E_OK;
}

/*
 * An object of the core made for the calling process, when it has room
 * for one more of the kind: the packet (in the kernel) as tk_cre_sem,
 * tk_cre_flg, tk_cre_mtx or tk_cre_mbf take it. The object is the
 * process's from the moment it is made. A process that is to end makes
 * nothing more (E_DISWAI).
 */
EXPORT ID knl_prc_tk_cre( INT kind, CONST void *pk )
{
	T_PCB	*p;
	ID	id;

	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		id = E_OBJ;
	} else if ( p->ending ) {
		id = E_DISWAI;
	} else if ( ( id = own_room(kind, p->pid) ) >= E_OK ) {
		knl_svc_own(p->pid);
		switch ( kind ) {
		  case TK_OWN_SEM:	id = tk_cre_sem((CONST T_CSEM *)pk);	break;
		  case TK_OWN_FLG:	id = tk_cre_flg((CONST T_CFLG *)pk);	break;
		  case TK_OWN_MTX:	id = tk_cre_mtx((CONST T_CMTX *)pk);	break;
		  case TK_OWN_MBF:	id = tk_cre_mbf((CONST T_CMBF *)pk);	break;
		  default:		id = E_PAR;				break;
		}
		knl_svc_own(0);
	}
	tk_unl_mtx(prc_mtxid);

	return id;
}

/*
 * A task made for the calling process, in its space: at protection
 * level 3, with the FPU, a user stack of ustksz bytes in the process's
 * space (0: the default), and no higher priority than the process was
 * started with (E_PAR). What else the packet may ask for is the
 * process's to choose: the processors it runs on and its name. The
 * task is the process's from the moment it is made.
 */
EXPORT ID knl_prc_cre_tsk( CONST T_CTSK *pk )
{
	T_PCB	*p;
	T_CTSK	c;
	UD	ustk;
	ID	tid;

	ustk = ( pk->stksz > 0 ) ? (UD)pk->stksz : PRC_DEFAULT_STKSZ;
	ustk = ( ustk + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( pk->stksz < 0 || ustk > PRC_TSK_STKMAX ) {
		return E_PAR;
	}
	c = *pk;
	c.tskatr = TA_HLNG | TA_RNG3 | TA_FPU | ( pk->tskatr & ( TA_ASSPRC | TA_DSNAME ) );
	c.stksz  = 0;			/* the system stack: the least a task of a process has */
	c.bufptr = NULL;

	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		tid = E_OBJ;
	} else if ( p->ending ) {
		tid = E_DISWAI;
	} else if ( c.itskpri < p->basepri || c.itskpri > CNF_MAX_TSKPRI ) {
		tid = E_PAR;
	} else if ( ( tid = own_room(TK_OWN_TSK, p->pid) ) >= E_OK ) {
		knl_new_task_space = &p->space;
		knl_set_ustack_size(ustk);
		knl_svc_own(p->pid);
		tid = tk_cre_tsk(&c);
		knl_svc_own(0);
		knl_set_ustack_size(0);
		knl_new_task_space = NULL;
		if ( tid > 0 && knl_tsk_set_space(tid, p->space.ttbr0) < E_OK ) {
			(void)tk_del_tsk(tid);
			tid = E_SYS;
		}
	}
	tk_unl_mtx(prc_mtxid);

	return tid;
}

/* ---------------------------------------------------------------- as objects */

/* The UUID of a process and of the program it came from (design 18.8) */
/* ---------------------------------------------------------------- the shared window */

EXPORT ER knl_prc_map_shared( ID pid, UBINT va, UD pa, UD size, BOOL write )
{
	T_PCB	*p;
	ER	er;

	if ( va < SHM_WINDOW_BASE || va + size > SHM_WINDOW_END || size == 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || p->space.l0_pa == 0 ) {
		er = E_NOEXS;
	} else {
		/* mapped afresh: a number used before may be a new process */
		(void)knl_pt_unmap(p->space.l0_pa, va, size);
		er = knl_pt_map(p->space.l0_pa, va, pa, size,
				write ? PTE_PAGE_UDATA : PTE_PAGE_URO);
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

EXPORT ER knl_prc_unmap_shared( ID pid, UBINT va, UD size )
{
	T_PCB	*p;
	ER	er = E_NOEXS;

	if ( va < SHM_WINDOW_BASE || va + size > SHM_WINDOW_END ) {
		return E_PAR;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->space.l0_pa != 0 ) {
		er = knl_pt_unmap(p->space.l0_pa, va, size);
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

EXPORT ER knl_prc_space_call( ID pid, ER (*fn)( void *space, void *arg ), void *arg )
{
	T_PCB	*p;
	ER	er = E_NOEXS;

	if ( fn == NULL ) {
		return E_PAR;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->space.l0_pa != 0 ) {
		er = fn(&p->space, arg);
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

IMPORT UBINT	knl_pt_l0_k_pa;

/*
 * The pages of a knl_vmap area are not one run of memory: each is found
 * where the kernel's own tables put it and mapped by itself.
 */
EXPORT ER knl_prc_map_kernel( ID pid, CONST void *kva, UD size, UBINT *p_va )
{
	T_PCB	*p;
	UBINT	va;
	UD	off = 0, pa;
	ER	er = E_OK;

	if ( kva == NULL || size == 0 || ( ( (UBINT)kva | size ) & ( PAGE_SIZE - 1 ) ) != 0 || p_va == NULL ) {
		return E_PAR;
	}
	va = knl_shm_va_alloc(size);
	if ( va == 0 ) {
		return E_LIMIT;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || p->space.l0_pa == 0 ) {
		er = E_NOEXS;
	}
	for ( ; er >= E_OK && off < size; off += PAGE_SIZE ) {
		pa = knl_pt_lookup(knl_pt_l0_k_pa, (UBINT)kva + off);
		if ( pa == ~(UD)0 ) {
			er = E_PAR;		/* not the kernel's pages */
		} else {
			er = knl_pt_map(p->space.l0_pa, va + off, pa, PAGE_SIZE, PTE_PAGE_UDATA);
		}
	}
	if ( er < E_OK && p != NULL && p->space.l0_pa != 0 && off > 0 ) {
		(void)knl_pt_unmap(p->space.l0_pa, va, off);
	}
	tk_unl_mtx(prc_mtxid);
	if ( er >= E_OK ) {
		*p_va = va;
	}
	return er;
}

EXPORT ER knl_prc_sink_shared( ID pid, UBINT va, UD size )
{
	T_PCB	*p;
	UD	off;
	ER	er = E_NOEXS;

	if ( va < SHM_WINDOW_BASE || va + size > SHM_WINDOW_END || ( ( va | size ) & ( PAGE_SIZE - 1 ) ) != 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->space.l0_pa != 0 ) {
		er = E_OK;
		for ( off = 0; off < size && er >= E_OK; off += PAGE_SIZE ) {
			er = knl_space_sink(&p->space, va + off);
		}
		if ( er < E_OK ) {
			/* no page of nothing to put there: the pages are taken away all the same */
			(void)knl_pt_unmap(p->space.l0_pa, va, size);
		}
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

/* ---------------------------------------------------------------- the stretches calls write, kept for fork (T_PCB wr) */

LOCAL T_SPLOCK	wr_lock;

/*
 * A stretch va..end the calling task tsk's call is to write, kept; when
 * a fork is looking at them now, the fork is waited for (it holds the
 * table's lock), and the pages it shared are then found so and copied
 * by knl_prc_user_ok, as a write of the process's own would
 */
LOCAL void wr_note( T_PCB *p, ID tsk, UBINT va, UBINT end )
{
	UINT	imask;
	INT	i;
	BOOL	forking;

	ISpinLock(&wr_lock, &imask);
	for ( i = 0; i < p->nwr; i++ ) {
		if ( p->wr[i].tsk == tsk && p->wr[i].va <= va && end <= p->wr[i].end ) break;
	}
	if ( i == p->nwr ) {
		if ( p->nwr < PRC_WR_MAX ) {
			p->wr[i].tsk = tsk;
			p->wr[i].va = va;
			p->wr[i].end = end;
			p->nwr++;
		} else {
			p->wr_all = TRUE;
		}
	}
	forking = p->wr_forking;
	ISpinUnlock(&wr_lock, &imask);
	if ( forking ) {
		prc_lock();
		tk_unl_mtx(prc_mtxid);
	}
}

/* The calling task's call has ended: what it was to write no longer kept */
EXPORT void knl_prc_wr_end( void )
{
	T_PCB	*p = cur_pcb();
	TCB	*me = knl_self_ctxtsk();
	UINT	imask;
	INT	i;

	if ( p == NULL || me == NULL || __atomic_load_n(&p->nwr, __ATOMIC_RELAXED) == 0 ) {
		return;
	}
	ISpinLock(&wr_lock, &imask);
	for ( i = p->nwr - 1; i >= 0; i-- ) {
		if ( p->wr[i].tsk == me->tskid ) p->wr[i] = p->wr[--p->nwr];
	}
	if ( p->nwr == 0 ) p->wr_all = FALSE;
	ISpinUnlock(&wr_lock, &imask);
}

/* What fork keeps from sharing: the stretches of the other tasks' calls, taken as it starts */
typedef struct {
	INT	n;
	BOOL	all;
	UBINT	va[PRC_WR_MAX], end[PRC_WR_MAX];
} WRKEEP;

LOCAL void wr_fork_begin( T_PCB *p, ID self, WRKEEP *k )
{
	UINT	imask;
	INT	i;

	ISpinLock(&wr_lock, &imask);
	p->wr_forking = TRUE;
	k->n = 0;
	k->all = p->wr_all;
	for ( i = 0; i < p->nwr; i++ ) {
		if ( p->wr[i].tsk == self ) continue;
		k->va[k->n] = p->wr[i].va & PAGE_MASK;
		k->end[k->n] = p->wr[i].end;
		k->n++;
	}
	ISpinUnlock(&wr_lock, &imask);
}

LOCAL void wr_fork_end( T_PCB *p )
{
	UINT	imask;

	ISpinLock(&wr_lock, &imask);
	p->wr_forking = FALSE;
	ISpinUnlock(&wr_lock, &imask);
}

/* knl_space_copy's question: is the page at va one a call is to write */
LOCAL BOOL wr_keep( void *ctx, UBINT va )
{
	WRKEEP	*k = (WRKEEP *)ctx;
	INT	i;

	if ( k->all ) return TRUE;
	for ( i = 0; i < k->n; i++ ) {
		if ( va >= k->va[i] && va < k->end[i] ) return TRUE;
	}
	return FALSE;
}

EXPORT BOOL knl_prc_user_ok( ID pid, CONST void *p, SZ len, BOOL write )
{
	T_PCB	*pc;
	UBINT	va = (UBINT)p, end, pg = 0;
	UD	e = ~(UD)0;
	BOOL	ok = TRUE, mine;

	if ( p == NULL || len < 0 ) {
		return FALSE;
	}
	end = va + (UBINT)len;
	if ( end < va || end > USER_STACK_TOP || va < USER_LOW_VA ) {
		return FALSE;			/* not in the process's half at all */
	}
	/*
	 * The caller's own process -- every call asks of its own -- needs no
	 * lock: its control block and its space stay while the caller runs,
	 * and the tables are walked as knl_pt_entry walks them, without the
	 * lock of the tables. Another process's block may go meanwhile, and
	 * is looked at under the table's lock.
	 */
	pc = cur_pcb();
	mine = ( pc != NULL && pc->pid == pid );
	if ( !mine ) {
		prc_lock();
		pc = pid_to_pcb(pid);
	}
	if ( pc == NULL || pc->space.l0_pa == 0 ) {
		ok = FALSE;
	}
	/* a stretch a Linux call is to write: kept from fork's sharing until the call ends */
	if ( ok && write && mine && len > 0 ) {
		TCB	*me = knl_self_ctxtsk();

		if ( me != NULL && knl_lx_thr[me->tskid - 1] != NULL ) wr_note(pc, me->tskid, va, end);
	}
	for ( pg = va & PAGE_MASK; ok && pg < end; pg += PAGE_SIZE ) {
		e = knl_pt_entry(pc->space.l0_pa, pg);

		/*
		 * a page of a Linux program's image not read yet: read with no
		 * lock held and mapped (lx_load.c), as a fault of the program's would; a
		 * page of the file is then shared with the other processes of it. The
		 * entry is read again whatever it answers: another task may have put
		 * the page in meanwhile (the parent mapping a fork's MAP_SHARED, another
		 * thread reading the page of the image)
		 */
		if ( e == 0 && mine ) {
			(void)knl_lx_img_fill(pg);
			e = knl_pt_entry(pc->space.l0_pa, pg);
		}

		/* shared since fork, and to be written: made the process's own first, as a write of its own would */
		if ( write && ( e & PTE_SW_COWW ) != 0 ) {
			if ( mine ) prc_lock();
			(void)knl_space_cow(&pc->space, pg);
			if ( mine ) tk_unl_mtx(prc_mtxid);
			e = knl_pt_entry(pc->space.l0_pa, pg);
		}

		/* the process may read it, and write it when it is to be written */
		if ( e == 0 || !PTE_USER_OK(e, write) ) {
			ok = FALSE;
			break;
		}
	}
	/*
	 * The first page missing, when it is of a writable stretch not yet
	 * touched, is made now with the others of the range after it, under
	 * the table's lock, as a fault of the process would make them
	 * (umem.c): the kernel's own accesses do not fault pages in. The
	 * walk stops at the first page that is not the process's, so a
	 * length said to be larger than the process's memory costs no more
	 * than the pages it has.
	 */
	if ( !ok && e == 0 && pc != NULL && pc->space.l0_pa != 0 && pc->umem != NULL ) {
		if ( mine ) prc_lock();
		ok = knl_umem_touch(pc->umem, &pc->space, pg, end);
		for ( ; ok && pg < end; pg += PAGE_SIZE ) {
			e = knl_pt_entry(pc->space.l0_pa, pg);
			/*
			 * a page after the one made that is there already, shared
			 * since fork: made the process's own as above (the table's
			 * lock is held here)
			 */
			if ( write && ( e & PTE_SW_COWW ) != 0 ) {
				(void)knl_space_cow(&pc->space, pg);
				e = knl_pt_entry(pc->space.l0_pa, pg);
			}
			ok = ( e != 0 && PTE_USER_OK(e, write) );
		}
		if ( mine ) tk_unl_mtx(prc_mtxid);
	}
#ifdef LX_TRACE
	if ( !ok && pc != NULL ) {
		tm_printf((UB *)"lxt: %d user_ok %lx+%lx %s: page %lx entry %lx\n", (INT)pid, (long)va, (long)len,
			  write ? "w" : "r", (long)pg, (long)e);
	}
#endif
	if ( !mine ) {
		tk_unl_mtx(prc_mtxid);
	}

	return ok;
}

/*
 * A page the caller made (pa) mapped at va in its own process's space
 * with the entry bits attr, where nothing is mapped: E_OBJ when a page
 * is there already (the caller frees its own), E_CTX for a task of no
 * process. The page is the space's from then on.
 */
EXPORT ER knl_prc_map_page( UBINT va, UD pa, UD attr )
{
	T_PCB	*p;
	ER	er = E_CTX;

	if ( va < USER_LOW_VA || va >= USER_STACK_TOP || ( va & ~PAGE_MASK ) != 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL && p->space.l0_pa != 0 ) {
		if ( knl_pt_entry(p->space.l0_pa, va) != 0 ) {
			er = E_OBJ;
		} else {
			er = knl_pt_map(p->space.l0_pa, va, pa, PAGE_SIZE, attr);
		}
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

EXPORT UD knl_prc_lookup( ID pid, UBINT va )
{
	T_PCB	*p;
	UD	pa = ~(UD)0;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->space.l0_pa != 0 ) {
		pa = knl_pt_lookup(p->space.l0_pa, va & PAGE_MASK);
		if ( pa != ~(UD)0 ) {
			pa += va & ~PAGE_MASK;
		}
	}
	tk_unl_mtx(prc_mtxid);

	return pa;
}

EXPORT ER knl_prc_uuid( ID pid, TS_UUID *p_uuid, TS_UUID *p_prog )
{
	T_PCB	*p;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL ) {
		if ( p_uuid != NULL ) *p_uuid = p->uuid;
		if ( p_prog != NULL ) *p_prog = p->prog;
	}
	tk_unl_mtx(prc_mtxid);

	return ( p != NULL ) ? E_OK : E_NOEXS;
}

EXPORT ID knl_prc_of_uuid( CONST TS_UUID *uuid )
{
	ID	pid = E_NOEXS;
	T_PCB	*p;
	QUEUE	*q;

	if ( uuid == NULL || ( uuid->d.hi == 0 && uuid->d.lo == 0 ) ) {
		return E_NOEXS;
	}
	prc_lock();
	FOR_EACH_PCB(p, q) {
		if ( ts_uuid_cmp(&p->uuid, uuid) == 0 ) {
			pid = p->pid;
			break;
		}
	}
	tk_unl_mtx(prc_mtxid);

	return pid;
}

/* The processes there are: how many were put in pids */
EXPORT INT knl_prc_list( ID *pids, INT n )
{
	INT	k = 0;
	T_PCB	*p;
	QUEUE	*q;

	prc_lock();
	FOR_EACH_PCB(p, q) {
		if ( k >= n ) {
			break;
		}
		pids[k++] = p->pid;
	}
	tk_unl_mtx(prc_mtxid);

	return k;
}

/* Every process's number, in memory of the caller's to Kfree: how many, 0 when there is no room */
EXPORT INT knl_prc_list_all( ID **p_pids )
{
	INT	max = 64, n;
	ID	*pids;

	*p_pids = NULL;
	for ( ;; ) {
		pids = (ID *)Kmalloc(sizeof(ID) * (SZ)max);
		if ( pids == NULL ) {
			return 0;
		}
		n = knl_prc_list(pids, max);
		if ( n < max ) {
			*p_pids = pids;
			return n;
		}
		Kfree(pids);
		max *= 2;
	}
}

/* Whether the machine going off still waits for the process */
LOCAL BOOL prc_end_left( ID pid )
{
	T_PRCINFO	pi;

	return (BOOL)( knl_prc_info(pid, &pi) >= E_OK && !pi.sys && !pi.done
		    && pi.state != PS_ZOMBIE && pi.state != PS_NONEXIST );
}

/* Milliseconds since t0 on the clock that does not change; with 0, the clock itself */
LOCAL UW prc_end_since( UW t0 )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return (UW)t.lo - t0;
}

/* What is left of the processes, named on the console after why: how many */
LOCAL INT prc_end_tell( CONST char *why )
{
	ID	*pids;
	UB	name[64];
	INT	n = knl_prc_list_all(&pids), i, left = 0;

	for ( i = 0; i < n; i++ ) {
		if ( !prc_end_left(pids[i]) ) {
			continue;
		}
		left++;
		if ( why != NULL ) {
			name[0] = 0;
			(void)knl_prc_name(pids[i], name, sizeof(name));
			DLOG(SYS, (UB *)"shutdown: pid %d %s %s\n", (INT)pids[i], name, why);
		}
	}
	if ( pids != NULL ) Kfree(pids);
	return left;
}

/*
 * The machine going off: every process the system does not need told to
 * end (SIGTERM, which one that has not asked for it dies of), and term_ms
 * given to them. What has not ended by then, a process that ignores the
 * signal or is held inside a call, is ended by force. Those the system
 * needs (TS_PRC_SYSTEM) go with the machine. 'tick' is called as this
 * waits. The list is taken anew each time, so that a process started
 * meanwhile, and any number of them, is not missed.
 */
EXPORT INT knl_prc_end_all( UW term_ms, void (*tick)( void ) )
{
	ID	*pids;
	INT	n, i, told = 0, left;
	UW	t0 = prc_end_since(0);

	n = knl_prc_list_all(&pids);
	for ( i = 0; i < n; i++ ) {
		if ( prc_end_left(pids[i]) && knl_psx_kill(pids[i], TS_SIGTERM) >= E_OK ) {
			told++;
		}
	}
	if ( pids != NULL ) Kfree(pids);
	DLOG(SYS, (UB *)"shutdown: %d processes told to end\n", told);

	while ( ( left = prc_end_tell(NULL) ) > 0 && prc_end_since(t0) < term_ms ) {
		if ( tick != NULL ) tick();
		tk_dly_tsk(50);
	}
	if ( left == 0 ) {
		DLOG(SYS, (UB *)"shutdown: every process ended\n");
		return 0;
	}

	(void)prc_end_tell("has not ended: ended by force");
	n = knl_prc_list_all(&pids);
	for ( i = 0; i < n; i++ ) {
		if ( prc_end_left(pids[i]) ) {
			(void)knl_prc_kill(pids[i]);	/* a second at the most, for one held inside a call */
			if ( tick != NULL ) tick();
		}
	}
	if ( pids != NULL ) Kfree(pids);
	t0 = prc_end_since(0);
	while ( ( left = prc_end_tell(NULL) ) > 0 && prc_end_since(t0) < PRC_END_FORCE_MS ) {
		if ( tick != NULL ) tick();
		tk_dly_tsk(50);
	}
	if ( left > 0 ) {
		(void)prc_end_tell("still has not ended");
	}
	DLOG(SYS, (UB *)"shutdown: after force, %d processes left\n", left);
	return left;
}

/* ---------------------------------------------------------------- memory asked for */

/*
 * Pages a change of the reservations takes away are always held, and
 * given back at once unless a call of the process has the kernel's view
 * of its pages lent to a device (knl_prc_dma, umem.c). The count of those
 * calls is looked at after the change, past a full barrier: such a call
 * counts itself in before it reads the tables, so either it finds the
 * page gone or the count shows it, and the page then waits for the last
 * of them to come out (knl_prc_call_leave). A call that only waits (a
 * poll of the sockets, a wait for an event) holds nothing back: were it
 * to, a process with a task always inside one would never get a page
 * back while it runs.
 */
LOCAL void umem_settle( T_PCB *p )
{
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if ( INDMA(p) == 0 ) {
		knl_umem_flush(p->umem);
	}
}

/*
 * A reservation or change of UMEM_TELL_MIN bytes or more that gives
 * access, on the console (after the lock), with the pages the process
 * has after it: who asks for a large stretch is seen in the log
 */
#define UMEM_TELL_MIN	( 64ULL << 20 )

LOCAL void umem_tell( CONST char *what, ID pid, UBINT va, SZ size, UINT prot, ER er, UD asked )
{
	if ( (UD)size < UMEM_TELL_MIN || prot == TS_MEM_NONE ) return;
	DLOG(SYS, (UB *)"mem: pid %d %s %ldMB at %lx prot %x: %d, asked %ldMB\n",
		  pid, what, (UD)size >> 20, (UD)va, prot, er, asked >> 20);
}

/*
 * Reservations and pages in the calling process's own half (design
 * 9.8.1, include/ts/umem.h). A page taken away while a call of the
 * process has pages lent to a device is held back until none has (umem.c).
 * The kernel's tasks have no such memory (E_NOSPT).
 */
EXPORT ER ts_map_mem( void **p_adr, SZ size, SZ align, UINT prot )
{
	T_PCB	*p;
	UBINT	va = 0;
	ID	pid = 0;
	UD	asked = 0;
	ER	er;

	if ( p_adr == NULL || size <= 0 || align < 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p == NULL || p->space.l0_pa == 0 ) {
		er = E_NOSPT;
	} else {
		va = (UBINT)*p_adr;
		er = knl_umem_map(&p->umem, &p->space, &va, (UD)size, (UD)align, prot, TRUE);
		if ( er == E_OK ) {
			*p_adr = (void *)va;
		}
		umem_settle(p);
		pid = p->pid;
		asked = knl_umem_bytes(p->umem);
	}
	tk_unl_mtx(prc_mtxid);
	umem_tell("maps", pid, va, size, prot, er, asked);

	return er;
}

EXPORT ER ts_unm_mem( void *adr, SZ size )
{
	T_PCB	*p;
	ER	er;

	if ( size <= 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p == NULL || p->space.l0_pa == 0 ) {
		er = E_NOSPT;
	} else {
		er = knl_umem_unmap(&p->umem, &p->space, (UBINT)adr, (UD)size, TRUE);
		umem_settle(p);
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}

EXPORT ER ts_ctl_mem( void *adr, SZ size, UINT prot )
{
	T_PCB	*p;
	ID	pid = 0;
	UD	asked = 0;
	ER	er;

	if ( size <= 0 ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p == NULL || p->space.l0_pa == 0 ) {
		er = E_NOSPT;
	} else {
		er = knl_umem_ctl(&p->umem, &p->space, (UBINT)adr, (UD)size, prot, TRUE);
		umem_settle(p);
		pid = p->pid;
		asked = knl_umem_bytes(p->umem);
	}
	tk_unl_mtx(prc_mtxid);
	if ( prot != TS_MEM_DISCARD ) umem_tell("changes", pid, (UBINT)adr, size, prot, er, asked);

	return er;
}

/* What a part of the calling process's reservations allows, all of it alike (knl_umem_prot) */
EXPORT ER knl_prc_mem_prot( void *adr, SZ size, UINT *p_prot )
{
	T_PCB	*p;
	ER	er;

	if ( size <= 0 || p_prot == NULL ) {
		return E_PAR;
	}
	prc_lock();
	p = cur_pcb();
	if ( p == NULL || p->space.l0_pa == 0 ) {
		er = E_NOSPT;
	} else {
		er = knl_umem_prot(p->umem, &p->space, (UBINT)adr, (UD)size, p_prot);
	}
	tk_unl_mtx(prc_mtxid);

	return er;
}


/*
 * The start-up argument of the calling process, as far as `size` holds
 * it; answers its whole size, 0 when it was started without one.
 */
EXPORT SZ ts_get_arg( void *buf, SZ size )
{
	T_PCB	*p;
	SZ	n = 0;
	void	*page;

	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;
	}
	n = p->argsz;
	if ( n > 0 && buf != NULL && size > 0 ) {
		SZ	want = ( size < n ) ? size : n, at;

		for ( at = 0; at < want; at += PAGE_SIZE ) {
			SZ	k = want - at;

			page = knl_space_page(&p->space, PRC_ARG_VA + (UBINT)at);
			if ( page == NULL ) break;
			knl_memcpy((UB *)buf + at, page, (INT)( ( k > (SZ)PAGE_SIZE ) ? (SZ)PAGE_SIZE : k ));
		}
	}
	tk_unl_mtx(prc_mtxid);

	return n;
}

/* The caller's process: its block stays while the caller runs, so no lock is taken */
EXPORT ID ts_get_pid( void )
{
	T_PCB	*p = cur_pcb();

	return ( p != NULL ) ? p->pid : 0;
}

/* ---------------------------------------------------------------- POSIX (design 5.8) */

#define SIG_BIT(n)	( 1ULL << (n) )
#define SIG_UNCATCH	( SIG_BIT(TS_SIGKILL) | SIG_BIT(TS_SIGSTOP) )
#define SIG_STOPS	( SIG_BIT(TS_SIGSTOP) | SIG_BIT(TS_SIGTSTP) | SIG_BIT(TS_SIGTTIN) | SIG_BIT(TS_SIGTTOU) )
#define SIG_DFL_IGN	( SIG_BIT(TS_SIGCHLD) | SIG_BIT(TS_SIGURG) | SIG_BIT(TS_SIGWINCH) \
			| SIG_BIT(TS_SIGINFO) | SIG_BIT(TS_SIGCONT) | SIG_BIT(TS_SIGIO) )
#define SIG_ALL		( ( SIG_BIT(TS_NSIG) - 1 ) & ~1ULL )

/* What a signal sent does at once, done once the lock is let go */
#define ACT_NONE	0
#define ACT_TERM	1
#define ACT_STOP	2
#define ACT_CONT	3
#define ACT_WAKE	4		/* caught: the waits of its calls are to look */

/* sig_entry of a Linux process: its own layer hands its signals over (knl_psx_sig_lx) */
#define PSX_ENTRY_LX	1

#define PSX_ALARM_PRI	12

LOCAL ID	psx_alarm_tid = 0;

/*
 * The child's group, session, terminal and signals, from its parent's
 * and what the spawn says, and the descriptors it is given. Under the
 * lock, before the child's main task starts.
 */
LOCAL ER psx_child( T_PCB *p, T_PCB *parent, CONST T_SPAWN *sp )
{
	T_PCB	*g;
	QUEUE	*q;
	BOOL	found;
	ER	er;

	if ( parent != NULL ) {
		p->pgid = parent->pgid;
		p->sid = parent->sid;
		p->ctty = parent->ctty;
		p->sig_ign = parent->sig_ign;
		p->sig_mask = parent->sig_mask;
	} else {
		p->pgid = p->sid = p->pid;	/* one the kernel starts leads a session of its own */
		p->ctty = -1;
	}
	p->sig_catch = 0;
	p->sig_entry = 0;
	p->sig_chld = 0;
	p->sig_pend = 0;
	if ( sp == NULL ) {
		return E_OK;
	}
	if ( ( sp->flags & TS_SPN_SETSID ) != 0 ) {
		p->sid = p->pgid = p->pid;
		p->ctty = -1;
	} else if ( ( sp->flags & TS_SPN_PGID ) != 0 ) {
		if ( sp->pgid == 0 || sp->pgid == p->pid ) {
			p->pgid = p->pid;
		} else {
			found = FALSE;
			FOR_EACH_PCB(g, q) {
				if ( g->used && g->pgid == sp->pgid && g->sid == p->sid && g->state == PS_RUNNING ) {
					found = TRUE;
					break;
				}
			}
			if ( !found ) {
				return E_PAR;
			}
			p->pgid = sp->pgid;
		}
	}
	p->sig_ign |= sp->sigign & ~SIG_UNCATCH;
	if ( ( sp->flags & TS_SPN_SIGDEF ) != 0 ) {
		p->sig_ign &= ~sp->sigdef;
	}
	p->sig_mask = sp->sigmask & ~SIG_UNCATCH;
	if ( sp->nfd > 0 ) {
		if ( sp->nfd > TS_SPN_FD_MAX || sp->fds == NULL ) {
			return E_PAR;
		}
		p->inh = (INT *)Kmalloc(sizeof(INT) * (SZ)sp->nfd);
		if ( p->inh == NULL ) {
			return E_NOMEM;
		}
		er = knl_fs_give(sp->fds, sp->nfd, ( parent != NULL ) ? parent->pid : 0, p->pid, p->inh);
		if ( er < EX_OK ) {
			Kfree(p->inh);
			p->inh = NULL;
			return ( er == EX_MFILE ) ? E_LIMIT : E_PAR;
		}
		p->ninh = sp->nfd;
	}
	return E_OK;
}

LOCAL ID spn_obj( CONST TS_UUID *prog, CONST T_SPAWN *sp, CONST char *name );

EXPORT ID ts_spn_prc( CONST char *path, CONST T_SPAWN *sp )
{
	T_CPRC	cprc;
	TS_UUID	uuid;
	ER	er;

	if ( path == NULL || sp == NULL ) {
		return E_PAR;
	}
	if ( ts_get_pid() <= 0 && knl_objfs_lookup(path, &uuid) < EX_OK ) {
		PRCIMG	img;

		/* the kernel's own (the tests): a program file of the file layer */
		knl_memset(&cprc, 0, sizeof(cprc));
		cprc.pri = sp->pri;
		cprc.stksz = sp->stksz;
		cprc.arg = sp->arg;
		cprc.argsz = sp->argsz;
		img.path = path;
		img.vol = 0;
		img.uuid = NULL;
		img.real = NULL;
		img.recno = 0;
		img.name = NULL;
		return cre_prc(&img, &cprc, sp, 0);
	}
	er = knl_objfs_lookup(path, &uuid);
	if ( er < EX_OK ) {
		return ( er == EX_NOENT || er == EX_NOTDIR ) ? E_NOEXS
		     : ( er == EX_ACCES ) ? E_OACV
		     : ( er == EX_ISDIR ) ? E_OBJ : E_PAR;
	}
	return spn_obj(&uuid, sp, path);
}

/*
 * A process number for a Linux vfork child (design 5.10.5): the child
 * runs as a task of its parent's process until it calls execve or
 * _exit, but its number is fixed from vfork on, as Linux's is. The
 * control block is a child of the caller's process, in its group and
 * session, with no space and no task; the watchers of proc hear of it
 * now, once (knl_obprc_born), and of its end once, whichever way it
 * comes. E_LIMIT when no number is left.
 */
EXPORT ID knl_prc_reserve( void )
{
	T_PCB	*p, *parent;
	T_CFLG	cflg;
	ID	pid;
	ER	er;

	prc_lock();
	parent = cur_pcb();
	if ( parent == NULL || parent->ending ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;
	}
	if ( prc_count >= CNF_MAX_PRC || ( pid = pid_new() ) <= 0 ) {
		tk_unl_mtx(prc_mtxid);
		return E_LIMIT;
	}
	p = (T_PCB *)Kmalloc(sizeof(T_PCB));
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOMEM;
	}
	knl_memset(p, 0, sizeof(T_PCB));
	cflg.exinf = NULL;
	cflg.flgatr = TA_TFIFO | TA_WMUL;
	cflg.iflgptn = 0;
	p->flgid = tk_cre_flg(&cflg);
	if ( p->flgid <= 0 ) {
		er = (ER)p->flgid;
		Kfree(p);
		tk_unl_mtx(prc_mtxid);
		return er;
	}
	p->used    = TRUE;
	p->rsv     = TRUE;
	p->state   = PS_RUNNING;
	p->pid     = pid;
	p->gen     = ++prc_gen;
	(void)ts_get_mono(&p->start_at);
	p->ppid    = parent->pid;
	p->basepri = parent->basepri;
	p->nice    = parent->nice;
	p->sbx     = __atomic_load_n(&parent->sbx, __ATOMIC_SEQ_CST);
	knl_memcpy(p->file, parent->file, TS_FLT_FILE);
	(void)psx_child(p, parent, NULL);
	prc_by_pid[pid] = p;
	QueInsert(&p->link, &prc_all);
	prc_count++;
	tk_unl_mtx(prc_mtxid);
	knl_obprc_born(pid);

	return pid;
}

/* The vfork child of number pid ended before execve: its end told, as any process's */
EXPORT void knl_prc_reserved_end( ID pid, INT code )
{
	T_PCB	*p;
	BOOL	fin = FALSE;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->rsv && !p->ending ) {
		fin = prc_mark(p, code);
	}
	tk_unl_mtx(prc_mtxid);
	if ( fin ) {
		prc_finish(p);
	}
}

/*
 * The program of the file layer a Linux vfork child's execve names,
 * started into the number vfork set aside (cre_prc): sp gives its
 * argument in Linux's form; it may be a Linux or a TessronOS program
 */
EXPORT ID knl_prc_spn_into( CONST char *path, CONST T_SPAWN *sp, ID rsv )
{
	T_CPRC	cprc;
	PRCIMG	img;

	if ( path == NULL || sp == NULL || rsv <= 0 || ( sp->flags & TS_SPN_LINUX ) == 0 ) {
		return E_PAR;
	}
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.pri = sp->pri;
	cprc.stksz = sp->stksz;
	cprc.arg = sp->arg;
	cprc.argsz = sp->argsz;
	img.path = path;
	img.vol = 0;
	img.uuid = NULL;
	img.real = NULL;
	img.recno = 0;
	img.name = NULL;
	return cre_prc(&img, &cprc, sp, rsv);
}

/*
 * fork of a Linux process (design 5.10.6): a child with a copy of the
 * calling process's space -- its pages shared, copied when either
 * writes (knl_space_copy) --, its reservations, its group, session and
 * signals, and the descriptors of the file layer fds given to it in
 * their order (knl_fs_give; the Linux table is made from them by
 * knl_lx_prc_fork). Its main task starts where the caller's call
 * returns, with 0 as the value, on the caller's stack pointer sp and
 * thread pointer tls. The child's number, or an error with nothing
 * left of the child.
 */
EXPORT ID knl_prc_fork( CONST T_EXCFRAME *f, UD sp, UD tls, CONST INT *fds, INT nfd, ID vppid )
{
	T_PCB	*p, *parent;
	T_CFLG	cflg;
	T_CTSK	ctsk;
	T_SPAWN	spn;
	T_RTSK	rt;
	ID	tid, npid, nppid;
	ER	er;

	if ( nfd < 0 || nfd > TS_SPN_FD_MAX || ( nfd > 0 && fds == NULL ) ) {
		return E_PAR;
	}
	(void)tk_ref_tsk(TSK_SELF, &rt);
	prc_lock();
	parent = cur_pcb();
	if ( parent == NULL || parent->ending ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;
	}
	if ( parent->img != NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOSPT;			/* a program of the shared images: not a Linux one */
	}
	if ( vppid > 0 ) {
		/* a vfork child of this process, its number set aside and not yet given a program */
		T_PCB	*v = pid_to_pcb(vppid);

		if ( v == NULL || !v->used || !v->rsv || v->ppid != parent->pid || v->ending ) {
			tk_unl_mtx(prc_mtxid);
			return E_OBJ;
		}
	}
	if ( prc_count >= CNF_MAX_PRC || ( npid = pid_new() ) <= 0 ) {
		tk_unl_mtx(prc_mtxid);
		return E_LIMIT;
	}
	p = (T_PCB *)Kmalloc(sizeof(T_PCB));
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOMEM;
	}
	knl_memset(p, 0, sizeof(T_PCB));
	p->used    = TRUE;
	p->state   = PS_RUNNING;
	p->pid     = npid;
	p->gen     = ++prc_gen;
	(void)ts_get_mono(&p->start_at);
	p->ppid    = parent->pid;
	prc_by_pid[npid] = p;
	QueInsert(&p->link, &prc_all);
	prc_count++;
	if ( ts_gen_uuid(&p->uuid) < E_OK ) {
		knl_memset(&p->uuid, 0, sizeof(p->uuid));
	}
	cflg.exinf = NULL;
	cflg.flgatr = TA_TFIFO | TA_WMUL;
	cflg.iflgptn = 0;
	p->flgid = tk_cre_flg(&cflg);
	if ( p->flgid <= 0 ) { er = (ER)p->flgid; goto err1; }

	er = knl_space_create(&p->space);
	if ( er < E_OK ) goto err1;
	prc_by_asid[p->space.asid] = p;
	{
		WRKEEP	k;

		wr_fork_begin(parent, knl_self_ctxtsk()->tskid, &k);
		er = knl_space_copy(&p->space, &parent->space, wr_keep, &k);
		wr_fork_end(parent);
	}
	if ( er >= E_OK ) er = knl_umem_copy(&p->umem, parent->umem);
	if ( er < E_OK ) goto err2;
	p->entry = parent->entry;
	p->brk = parent->brk;
	p->memsz = parent->memsz;
	knl_memcpy(p->file, parent->file, TS_FLT_FILE);
	p->prog = parent->prog;
	p->sbx = __atomic_load_n(&parent->sbx, __ATOMIC_SEQ_CST);
	p->so_cur = parent->so_cur;
	p->so_max = parent->so_max;
	p->basepri = parent->basepri;
	p->nice = parent->nice;

	/* the main task: a stack of a page of its own, never used (it runs on the copy of the caller's) */
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG3 | TA_FPU;
	ctsk.task    = (FP)(UBINT)p->entry;
	ctsk.itskpri = ( rt.tskbpri >= parent->basepri ) ? rt.tskbpri : parent->basepri;
	ctsk.stksz   = 0;
	ctsk.assprc  = 0;
	knl_new_task_space = &p->space;
	knl_set_ustack_size(PAGE_SIZE);
	tid = tk_cre_tsk(&ctsk);
	knl_set_ustack_size(0);
	knl_new_task_space = NULL;
	if ( tid <= 0 ) { er = (ER)tid; goto err2; }
	p->maintsk = tid;
	knl_tsk_set_owner(tid, p->pid);
	er = knl_tsk_set_space(tid, p->space.ttbr0);
	if ( er >= E_OK ) er = knl_tsk_set_uframe(tid, f, 0, sp, tls);
	if ( er < E_OK ) goto err3;

	nppid = p->ppid;
	er = knl_ob_prc_start(npid, nppid, FALSE);	/* E_NOEXS: its parent's session is ending */
	knl_memset(&spn, 0, sizeof(spn));
	spn.nfd = nfd;
	spn.fds = fds;
	spn.sigmask = parent->sig_mask;
	if ( er >= E_OK ) er = psx_child(p, parent, &spn);
	if ( er >= E_OK ) {
		/* the handlers go with fork (design 5.10.7): those it catches too */
		p->sig_catch = parent->sig_catch;
		p->sig_entry = parent->sig_entry;
		p->sig_chld = parent->sig_chld;
		er = knl_lx_prc_fork(npid, p->inh, p->ninh);
	}
	if ( er < E_OK ) {
		knl_ob_prc_gone(npid);
		goto err3;
	}
	if ( vppid > 0 ) {
		p->ppid = vppid;		/* the vfork child's: it waits for it, and its end goes to init */
	}
	er = tk_sta_tsk(tid, 0);
	if ( er < E_OK ) {
		knl_lx_prc_end(npid);
		knl_ob_prc_gone(npid);
		goto err3;
	}
	tk_unl_mtx(prc_mtxid);
	knl_obprc_born(npid);
	return npid;

    err3:
	tk_del_tsk(p->maintsk);
	p->maintsk = 0;
    err2:
	prc_by_asid[p->space.asid] = NULL;
	knl_space_delete(&p->space);
	p->space.asid = 0;
    err1:
	npid = ( p->inh != NULL ) ? p->pid : 0;
	prc_free(p);
	tk_unl_mtx(prc_mtxid);
	if ( npid > 0 ) {
		knl_fs_prc_end(npid);
	}
	return er;
}

/*
 * execve of a Linux process in its own number (design 5.10.6): the
 * program at path read into a new space with a stack laid out from arg
 * (T_LXARG and the strings) before anything of the caller changes; an
 * error then leaves the caller as it was. Then the process's other
 * tasks go, the new space becomes the process's and the calling task's,
 * the old one goes with its reservations, and the caller's frame f is
 * set to start the program. *p_brk: the first address past it.
 */
/*
 * The process's other tasks gone for execve, as Linux's de_thread has
 * them go: those in the program are stopped there, and those inside a
 * call are let into no other (zap_by), have their waits cut and end as
 * they come out of it (knl_prc_call_leave); the caller waits for them.
 * E_OK with the lock held and the caller the process's only task;
 * E_DISWAI, the lock not held, when the process is to end meanwhile.
 */
#define EXEC_ZAP_STEP	10		/* ms between looks at the tasks still inside a call */

LOCAL ER exec_alone( ID self, T_PCB **pp )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_PCB	*p;
	INT	n, i, left;

	for ( ;; ) {
		prc_lock();
		p = cur_pcb();
		if ( p == NULL || p->ending ) {
			if ( p != NULL ) p->zap_by = 0;
			tk_unl_mtx(prc_mtxid);
			return E_DISWAI;
		}
		p->zap_by = self;
		n = knl_own_list(TK_OWN_TSK, p->pid, tids, TS_PRC_TSK_MAX);
		left = 0;
		for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
			if ( tids[i] == self ) continue;
			if ( tsk_halt(tids[i], HALT_USER) ) {
				(void)tk_del_tsk(tids[i]);
			} else {
				left++;
			}
		}
		if ( left == 0 ) {
			p->zap_by = 0;
			*pp = p;
			return E_OK;
		}
		tk_unl_mtx(prc_mtxid);
		for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
			if ( tids[i] != self ) (void)tsk_cut_wait(tids[i]);
		}
		tk_dly_tsk(EXEC_ZAP_STEP);
	}
}

/*
 * execve of a Linux process into a TessronOS program in its own number
 * (design 5.10.2): the program read into a new space with its start-up
 * argument in the POSIX layer's form before anything of the caller
 * changes, as knl_prc_exec_lx does. Then the process's other tasks go,
 * the new space becomes the process's and the calling task's, the
 * descriptors sp gives (those without FD_CLOEXEC, still the process's)
 * become those it is handed (ts_get_inh), and the caller's frame is set
 * to start the program as a new task starts. The Linux part of the
 * process goes as the call returns (knl_lx_syscall).
 */
LOCAL ER exec_native( CONST PRCIMG *img, CONST T_SPAWN *sp, T_EXCFRAME *f )
{
	ID	self = tk_get_tid();
	T_PCB	*p;
	T_CPRC	cprc;
	T_SPACE	space, old;
	LXSPN	*cv;
	void	*shared = NULL, *ustk, *top = NULL, *oldimg;
	UD	entry = 0, brk = 0, npages = PRC_DEFAULT_STKSZ / PAGE_SIZE;
	INT	*inh = NULL, *oldinh, i;
	CONST char *b;
	ER	er;

	cv = (LXSPN *)Kmalloc(sizeof(LXSPN));
	if ( cv == NULL ) {
		return E_NOMEM;
	}
	er = knl_lx_spn_to_psx(sp, sp->arg, sp->argsz, knl_lx_exec_of(), cv);
	if ( er < E_OK ) {
		Kfree(cv);
		return er;
	}
	if ( cv->nfd > 0 ) {
		inh = (INT *)Kmalloc(sizeof(INT) * (SZ)cv->nfd);
		if ( inh == NULL ) {
			er = E_NOMEM;
			goto out;
		}
		for ( i = 0; i < cv->nfd; i++ ) inh[i] = cv->fds[i];
	}
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.arg = cv->arg;
	cprc.argsz = cv->argsz;
	knl_memset(&space, 0, sizeof(space));
	er = load_image(img, &cprc, &space, &entry, &brk, &shared, NULL);
	if ( er < E_OK ) {
		goto out;
	}
	ustk = knl_ustack_alloc_sp(&space, npages, &top);
	if ( ustk == NULL ) {
		knl_space_delete(&space);
		knl_elf_img_put(shared);
		er = E_NOMEM;
		goto out;
	}

	er = exec_alone(self, &p);		/* with the lock held from here */
	if ( er < E_OK ) {
		knl_space_delete(&space);
		knl_elf_img_put(shared);
		goto out;
	}
	p->maintsk = self;
	old = p->space;
	oldimg = p->img;
	if ( prc_by_asid[old.asid] == p ) {
		prc_by_asid[old.asid] = NULL;
	}
	p->space = space;
	prc_by_asid[space.asid] = p;
	p->img = shared;
	p->entry = entry;
	p->brk = brk;
	p->memsz = ( brk > USER_TEXT_VA ? brk - USER_TEXT_VA : brk ) + npages * PAGE_SIZE;
	p->argsz = cv->argsz;
	b = path_base(img->path);
	for ( i = 0; b[i] != '\0' && i < TS_FLT_FILE - 1; i++ ) {
		p->file[i] = (UB)b[i];
	}
	p->file[i] = 0;
	oldinh = p->inh;
	p->inh = inh;
	p->ninh = cv->nfd;
	inh = NULL;
	p->sig_catch = 0;		/* its handlers were the Linux program's */
	p->sig_entry = 0;
	p->sig_chld = 0;
	knl_umem_free(&p->umem);
	knl_tsk_exec_space(space.ttbr0, ustk, npages, top);
	tk_unl_mtx(prc_mtxid);

	knl_space_delete(&old);
	knl_elf_img_put(oldimg);
	if ( oldinh != NULL ) Kfree(oldinh);
	knl_lx_frame_native(f, entry, (UD)(UBINT)top);
	er = PRC_EXEC_NATIVE;

    out:
	if ( inh != NULL ) Kfree(inh);
	knl_lx_spn_done(cv);
	Kfree(cv);
	return er;
}

EXPORT ER knl_prc_exec_lx( CONST char *path, CONST T_SPAWN *sp, T_EXCFRAME *f, UD *p_brk )
{
	ID	self = tk_get_tid();
	T_PCB	*p;
	T_CPRC	cprc;
	PRCIMG	img;
	T_SPACE	space, old;
	LXIMG	lxim;
	void	*shared = NULL, *ustk, *top = NULL, *oldimg;
	UD	entry = 0, brk = 0, usp = 0, npages = LX_MAIN_STKSZ / PAGE_SIZE;
	INT	i;
	ER	er;

	CONST void *arg;
	SZ	argsz;

	if ( path == NULL || sp == NULL || f == NULL ) {
		return E_PAR;
	}
	img.path = path;
	img.vol = 0;
	img.uuid = NULL;
	img.real = NULL;
	img.recno = 0;
	img.name = NULL;
	if ( prog_kind(&img) == ELF_KIND_NATIVE ) {
		return exec_native(&img, sp, f);
	}
	arg = sp->arg;
	argsz = sp->argsz;
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.arg = arg;
	cprc.argsz = argsz;
	knl_memset(&space, 0, sizeof(space));
	er = load_image(&img, &cprc, &space, &entry, &brk, &shared, &lxim);
	if ( er < E_OK ) {
		return er;
	}
	ustk = knl_ustack_alloc_sp(&space, npages, &top);
	if ( ustk == NULL ) {
		knl_space_delete(&space);
		knl_lx_img_drop(&lxim);
		return E_NOMEM;
	}
	er = knl_lx_stack(ts_get_pid(), &space, (UD)(UBINT)top, &usp, arg, argsz, &lxim);
	if ( er < E_OK ) {
		knl_space_delete(&space);
		knl_lx_img_drop(&lxim);
		return er;
	}

	er = exec_alone(self, &p);		/* with the lock held from here */
	if ( er < E_OK ) {
		knl_space_delete(&space);
		knl_lx_img_drop(&lxim);
		return er;
	}
	p->maintsk = self;
	old = p->space;
	oldimg = p->img;
	if ( prc_by_asid[old.asid] == p ) {
		prc_by_asid[old.asid] = NULL;
	}
	p->space = space;
	prc_by_asid[space.asid] = p;
	p->img = NULL;
	p->entry = entry;
	p->brk = brk;
	p->memsz = ( brk > USER_LOW_VA ? brk - USER_LOW_VA : brk ) + LX_MAIN_STKSZ;
	{
		CONST char *b = path;

		for ( i = 0; path[i] != '\0'; i++ ) {
			if ( path[i] == '/' ) b = &path[i + 1];
		}
		for ( i = 0; b[i] != '\0' && i < TS_FLT_FILE - 1; i++ ) {
			p->file[i] = (UB)b[i];
		}
		p->file[i] = 0;
	}
	knl_umem_free(&p->umem);
	knl_tsk_exec_space(space.ttbr0, ustk, npages, (void *)(UBINT)usp);
	tk_unl_mtx(prc_mtxid);

	knl_space_delete(&old);
	knl_elf_img_put(oldimg);
	knl_lx_img_take(p->pid, &lxim);	/* the new image's files, the old ones let go */
	knl_lx_frame_start(f, lxim.entry, usp);
	if ( p_brk != NULL ) *p_brk = brk;
	return E_OK;
}

EXPORT ID ts_spn_obj( CONST TS_UUID *prog, CONST T_SPAWN *sp )
{
	return spn_obj(prog, sp, NULL);
}

/* The program object prog, found by the path name when one is known */
LOCAL ID spn_obj( CONST TS_UUID *prog, CONST T_SPAWN *sp, CONST char *name )
{
	T_CPRC	cprc;
	TS_UUID	uuid;
	ID	vol, me;
	PRI	base = 0;

	if ( prog == NULL || sp == NULL ) {
		return E_PAR;
	}
	uuid = *prog;
	if ( ( knl_ob_permit_on(&uuid, knl_ob_crd_of(ts_get_pid())) & OB_OP_EXEC ) == 0 ) {
		knl_ob_deny_note("run", &uuid, OB_OP_EXEC, 0);
		return E_OACV;
	}
	vol = knl_obfile_vol_of(&uuid);
	if ( vol <= 0 ) {
		return E_NOEXS;
	}
	me = knl_prc_self(NULL, &base);
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.pri = ( sp->pri > 0 ) ? sp->pri : ( me > 0 ) ? base : 0;
	cprc.stksz = sp->stksz;
	cprc.arg = sp->arg;
	cprc.argsz = sp->argsz;
	return cre_prc_obj(vol, &uuid, &cprc, sp, name);
}

EXPORT INT ts_get_inh( INT *fds, INT max )
{
	T_PCB	*p;
	INT	n = 0, i;

	prc_lock();
	p = cur_pcb();
	if ( p != NULL && p->inh != NULL ) {
		n = p->ninh;
		for ( i = 0; i < n && i < max && fds != NULL; i++ ) {
			fds[i] = p->inh[i];
		}
	}
	tk_unl_mtx(prc_mtxid);
	return n;
}

/* The status ts_wai_psx gives for an exit code */
LOCAL INT exit_status( INT code )
{
	if ( TS_ABORT_IS_SIG(code) ) return TS_ABORT_SIGNO(code) & 0x7F;
	if ( TS_ABORT_IS_LXSIG(code) ) return 32 + TS_ABORT_LXSIGNO(code);	/* Linux's wait4 takes 32 off */
	if ( code == TS_ABORT_TERM ) return TS_SIGKILL;
	if ( code == TS_ABORT_FAULT ) return TS_SIGSEGV;
	if ( code == TS_ABORT_ILL ) return TS_SIGILL;
	return ( code & 0xFF ) << 8;
}

/* Whether process pid asked for no SIGCHLD when its children stop or go on (SA_NOCLDSTOP). Under the lock */
LOCAL BOOL chld_nostop( ID pid )
{
	T_PCB	*pp = pid_to_pcb(pid);

	return (BOOL)( pp != NULL && pp->used && ( pp->sig_chld & PSX_CHLD_NOSTOP ) != 0 );
}

/* p's parent told that p changed: its waiters look again, and it is sent SIGCHLD. Under the lock */
LOCAL ID tell_parent( T_PCB *p )
{
	T_PCB	*pp = pid_to_pcb(p->ppid);

	if ( pp != NULL && pp->used && pp->flgid > 0 ) {
		tk_set_flg(pp->flgid, PRC_FLG_CHILD);
		return pp->pid;
	}
	return 0;
}

/*
 * A signal come to p: what it does now, by p's dispositions. A stop
 * cancels a SIGCONT not yet handed over, and SIGCONT a stop. Under the
 * lock.
 */
LOCAL INT post( T_PCB *p, INT sig, ID from )
{
	UD	bit = SIG_BIT(sig);
	INT	act = ACT_NONE;

	if ( sig <= 0 || sig >= TS_NSIG || !p->used || p->ending ) {
		return ACT_NONE;
	}
	if ( sig == TS_SIGKILL ) {
		return ACT_TERM;
	}
	if ( sig == TS_SIGCONT ) {
		p->sig_pend &= ~SIG_STOPS;
		if ( p->stopped || p->stopping ) act = ACT_CONT;
	} else if ( ( bit & SIG_STOPS ) != 0 ) {
		p->sig_pend &= ~SIG_BIT(TS_SIGCONT);
	}
	if ( sig == TS_SIGSTOP ) {
		return ACT_STOP;
	}
	if ( ( p->sig_ign & bit ) != 0 ) {
		return act;
	}
	if ( ( p->sig_catch & bit ) != 0 && p->sig_entry != 0 ) {
		p->sig_pend |= bit;
		p->sig_from[sig] = from;
		if ( ( p->sig_mask & bit ) == 0 && p->flgid > 0 ) tk_set_flg(p->flgid, PRC_FLG_SIG);
		return ( act == ACT_CONT ) ? ACT_CONT : ACT_WAKE;
	}
	if ( ( p->sig_mask & bit ) != 0 ) {
		p->sig_pend |= bit;		/* its default, once it is let through */
		p->sig_from[sig] = from;
		/* a Linux process may read it from a signalfd: its waits look again */
		return ( act == ACT_NONE && p->sig_entry == PSX_ENTRY_LX ) ? ACT_WAKE : act;
	}
	if ( ( bit & SIG_DFL_IGN ) != 0 ) {
		return act;
	}
	if ( ( bit & SIG_STOPS ) != 0 ) {
		p->stopsig = sig;
		return ACT_STOP;
	}
	return ACT_TERM;
}

/* The tasks of p stopped, those in no call at once and the rest as they come out of theirs */
LOCAL void stop_tasks( T_PCB *p )
{
	ID	tids[TS_PRC_TSK_MAX], self = tk_get_tid();
	INT	n, i;

	n = knl_own_list(TK_OWN_TSK, p->pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		TCB	*t = knl_tsk_tcb(tids[i]);

		if ( tids[i] == self || t == NULL || t->svcdepth > 0 || t->svcin > 0 ) {
			continue;
		}
		if ( tk_sus_tsk(tids[i]) >= E_OK && ( t->svcdepth > 0 || t->svcin > 0 ) ) {
			(void)tk_rsm_tsk(tids[i]);	/* it had gone into a call: it stops coming out */
		}
	}
}

LOCAL void cont_tasks( T_PCB *p )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_RTSK	r;
	INT	n, i;

	n = knl_own_list(TK_OWN_TSK, p->pid, tids, TS_PRC_TSK_MAX);
	for ( i = 0; i < n && i < TS_PRC_TSK_MAX; i++ ) {
		if ( tk_ref_tsk(tids[i], &r) >= E_OK && ( r.tskstat & TTS_SUS ) != 0 ) {
			(void)tk_frsm_tsk(tids[i]);
		}
	}
}

/* What post said, done; the caller holds no lock */
LOCAL void act_on( ID pid, INT act, INT sig )
{
	T_PCB	*p;
	ID	parent = 0;

	switch ( act ) {
	  case ACT_TERM:
		prc_lock();
		p = pid_to_pcb(pid);
		if ( p != NULL && ( p->stopped || p->stopping ) ) {
			p->stopped = p->stopping = FALSE;
			cont_tasks(p);
		}
		tk_unl_mtx(prc_mtxid);
		(void)ts_ter_prc(pid, TS_ABORT_SIG(sig));
		break;
	  case ACT_STOP:
		prc_lock();
		p = pid_to_pcb(pid);
		if ( p != NULL && p->used && !p->ending && !p->stopped ) {
			p->stopping = TRUE;
			p->stopped = TRUE;
			p->stopsig = sig;
			p->stop_new = TRUE;
			p->cont_new = FALSE;
			stop_tasks(p);
			parent = tell_parent(p);
			if ( parent > 0 && chld_nostop(parent) ) parent = 0;
		}
		tk_unl_mtx(prc_mtxid);
		if ( parent > 0 ) (void)knl_psx_kill(parent, TS_SIGCHLD);
		break;
	  case ACT_CONT:
		prc_lock();
		p = pid_to_pcb(pid);
		if ( p != NULL && p->used && ( p->stopped || p->stopping ) ) {
			p->stopping = FALSE;
			p->stopped = FALSE;
			p->stop_new = FALSE;
			p->cont_new = TRUE;
			cont_tasks(p);
			parent = tell_parent(p);
			if ( parent > 0 && chld_nostop(parent) ) parent = 0;
		}
		tk_unl_mtx(prc_mtxid);
		knl_fs_wake();
		if ( parent > 0 ) (void)knl_psx_kill(parent, TS_SIGCHLD);
		break;
	  case ACT_WAKE:
		knl_fs_wake();
		break;
	  default:
		break;
	}
}

LOCAL ER kill_one( ID pid, INT sig, ID from )
{
	T_PCB	*p;
	INT	act;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->state == PS_ZOMBIE ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	act = ( sig == 0 ) ? ACT_NONE : post(p, sig, from);
	tk_unl_mtx(prc_mtxid);
	act_on(pid, act, sig);
	if ( sig != 0 ) {
		knl_lx_sig_kick(pid, NULL);	/* a Linux process's threads look (design 5.10.10) */
	}
	return E_OK;
}

EXPORT ER knl_psx_kill( ID pid, INT sig )
{
	if ( pid <= 0 || prc_mtxid <= 0 ) {
		return E_NOEXS;
	}
	return kill_one(pid, sig, 0);
}

/*
 * Each process of a group, as allowed (may NULL: all). E_OACV when one
 * was refused and none was sent to; one the sender does not see
 * (E_NOEXS from may) is passed over as though it were not in the group.
 */
LOCAL ER kill_group( ID pgid, INT sig, ID from, ER (*may)( ID pid ) )
{
	ID	*pids;
	T_PCB	*p;
	QUEUE	*q;
	INT	n = 0, i, sent = 0;
	BOOL	denied = FALSE;

	pids = (ID *)Kmalloc(sizeof(ID) * 1024);
	if ( pids == NULL ) {
		return E_NOMEM;
	}
	prc_lock();
	FOR_EACH_PCB(p, q) {
		if ( p->used && p->pgid == pgid && p->state == PS_RUNNING && n < 1024 ) {
			pids[n++] = p->pid;
		}
	}
	tk_unl_mtx(prc_mtxid);
	for ( i = 0; i < n; i++ ) {
		ER	er = ( may != NULL ) ? may(pids[i]) : E_OK;

		if ( er < E_OK ) {
			if ( er != E_NOEXS ) denied = TRUE;
			continue;
		}
		if ( kill_one(pids[i], sig, from) >= E_OK ) sent++;
	}
	Kfree(pids);
	return ( sent > 0 ) ? E_OK : denied ? E_OACV : E_NOEXS;
}

EXPORT ER knl_psx_killpg( ID pgid, INT sig )
{
	if ( pgid <= 0 || prc_mtxid <= 0 ) {
		return E_NOEXS;
	}
	return kill_group(pgid, sig, 0, NULL);
}

/*
 * A process may signal its children, those that act for the same user,
 * and as an administrator any: E_OK, E_OACV, or E_NOEXS for one it
 * does not see (knl_obprc_may)
 */
LOCAL ER may_signal( ID pid )
{
	ID	me = ts_get_pid();

	if ( me <= 0 || pid == me ) {
		return E_OK;
	}
	return knl_obprc_may(pid, OB_OP_DELETE, OBP_PARENT);
}

EXPORT ER ts_kil_prc( ID pid, INT sig )
{
	ID	me = ts_get_pid(), pg;

	if ( sig < 0 || sig >= TS_NSIG ) {
		return E_PAR;
	}
	if ( pid > 0 ) {
		ER	er = may_signal(pid);

		if ( er < E_OK ) return er;
		return kill_one(pid, sig, me);
	}
	if ( pid == 0 ) {
		pg = knl_psx_pgid();
		return ( pg > 0 ) ? kill_group(pg, sig, me, may_signal) : E_NOEXS;
	}
	if ( pid < -1 ) {
		return kill_group(-pid, sig, me, may_signal);
	}
	return E_PAR;				/* -1, every process: not taken */
}

/* Signals let through that now do what they do by default (a mask taken away). Under the lock */
LOCAL INT unblocked( T_PCB *p, INT *p_sig )
{
	UD	now = p->sig_pend & ~p->sig_mask & ~p->sig_catch;
	INT	sig;

	for ( sig = 1; sig < TS_NSIG; sig++ ) {
		if ( ( now & SIG_BIT(sig) ) == 0 ) continue;
		p->sig_pend &= ~SIG_BIT(sig);
		if ( ( p->sig_ign & SIG_BIT(sig) ) != 0 || ( SIG_BIT(sig) & SIG_DFL_IGN ) != 0 ) {
			continue;
		}
		*p_sig = sig;
		return ( ( SIG_BIT(sig) & SIG_STOPS ) != 0 ) ? ACT_STOP : ACT_TERM;
	}
	return ACT_NONE;
}

EXPORT ER ts_sig_set( UINT what, CONST T_TSSIG *in, T_TSSIG *old )
{
	T_PCB	*p;
	INT	act = ACT_NONE, sig = 0;
	ID	pid;

	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;
	}
	if ( old != NULL ) {
		old->catch_ = p->sig_catch;
		old->ign = p->sig_ign;
		old->mask = p->sig_mask;
		old->entry = p->sig_entry;
		old->pend = p->sig_pend;
	}
	if ( in != NULL ) {
		if ( ( what & TS_SS_ENTRY ) != 0 ) {
			UD	va = in->entry;

			if ( va != 0 && ( va < USER_LOW_VA || va >= USER_STACK_TOP || ( va & 3 ) != 0 ) ) {
				tk_unl_mtx(prc_mtxid);
				return E_PAR;
			}
			p->sig_entry = va;
		}
		if ( ( what & TS_SS_CATCH ) != 0 ) p->sig_catch = in->catch_ & SIG_ALL & ~SIG_UNCATCH;
		if ( ( what & TS_SS_IGN ) != 0 ) {
			p->sig_ign = in->ign & SIG_ALL & ~SIG_UNCATCH;
			p->sig_pend &= ~p->sig_ign;
		}
		if ( ( what & TS_SS_MASK ) != 0 ) p->sig_mask = in->mask;
		if ( ( what & TS_SS_BLOCK ) != 0 ) p->sig_mask |= in->mask;
		if ( ( what & TS_SS_UNBLOCK ) != 0 ) p->sig_mask &= ~in->mask;
		p->sig_mask &= SIG_ALL & ~SIG_UNCATCH;
		if ( ( p->sig_pend & p->sig_catch & ~p->sig_mask ) != 0 && p->flgid > 0 ) {
			tk_set_flg(p->flgid, PRC_FLG_SIG);
		}
		act = unblocked(p, &sig);
	}
	pid = p->pid;
	tk_unl_mtx(prc_mtxid);
	act_on(pid, act, sig);
	return E_OK;
}


EXPORT BOOL knl_psx_intr( void )
{
	T_PCB	*p;
	TCB	*me = knl_self_ctxtsk();
	BOOL	yes = FALSE;

	if ( prc_mtxid <= 0 || me == NULL || me->owner <= 0 ) {
		return FALSE;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) {
		if ( p->sig_entry == PSX_ENTRY_LX ) {
			/* by the calling thread's mask, and the Linux-only ones (design 5.10.10) */
			yes = (BOOL)( p->ending || knl_lx_sig_ready(p->pid, p->sig_pend & p->sig_catch) );
		} else {
			yes = (BOOL)( p->ending || ( p->sig_pend & p->sig_catch & ~p->sig_mask ) != 0
				      || knl_lx_sig_ready(p->pid, 0) );	/* a vfork child's parent */
		}
	}
	tk_unl_mtx(prc_mtxid);
	return yes;
}

/* Wait on the caller's flags for a signal to be handed over, up to ms; TRUE when one came or it ends */
LOCAL BOOL sig_wait( T_PCB *p, ID flgid, TMO ms )
{
	UINT	ptn;

	(void)p;
	(void)tk_wai_flg(flgid, PRC_FLG_SIG, TWF_ORW | TWF_BITCLR, &ptn, ms);
	return knl_psx_intr();
}

/* ---------------------------------------------------------------- for a Linux process (design 5.10.7) */

/*
 * The signals of a Linux process are its table's (peripheral_kernel/lx/
 * lx_sig.c), set here in the kernel's numbers: those with a handler
 * caught, SIG_IGN ignored, and the mask. The Linux layer hands a caught
 * one over itself (knl_lx_sig_deliver), so sig_entry only says that
 * there is one to do so (post).
 */

EXPORT ER knl_psx_sig_lx( ID pid, UD catch_, UD ign, UD mask )
{
	T_PCB	*p;
	INT	act, sig = 0;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->rsv ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	p->sig_entry = PSX_ENTRY_LX;
	p->sig_catch = catch_ & SIG_ALL & ~SIG_UNCATCH;
	p->sig_ign = ign & SIG_ALL & ~SIG_UNCATCH;
	p->sig_pend &= ~p->sig_ign;
	p->sig_mask = mask & SIG_ALL & ~SIG_UNCATCH;
	p->sus_restore = FALSE;
	if ( ( p->sig_pend & p->sig_catch & ~p->sig_mask ) != 0 && p->flgid > 0 ) {
		tk_set_flg(p->flgid, PRC_FLG_SIG);
	}
	act = unblocked(p, &sig);
	tk_unl_mtx(prc_mtxid);
	act_on(pid, act, sig);
	return E_OK;
}

/* SIGCHLD's SA_NOCLDSTOP and SA_NOCLDWAIT of a Linux process (PSX_CHLD_*) */
EXPORT ER knl_psx_sig_lxflags( ID pid, UW flags )
{
	T_PCB	*p;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p == NULL || !p->used || p->rsv ) {
		tk_unl_mtx(prc_mtxid);
		return E_NOEXS;
	}
	p->sig_chld = flags & ( PSX_CHLD_NOSTOP | PSX_CHLD_NOWAIT );
	tk_unl_mtx(prc_mtxid);
	if ( ( flags & PSX_CHLD_NOWAIT ) != 0 && prc_reaper_tid > 0 ) {
		(void)tk_wup_tsk(prc_reaper_tid);	/* those ended already freed */
	}
	return E_OK;
}

EXPORT void knl_psx_sig_get( ID pid, UD *p_ign, UD *p_mask, UD *p_pend )
{
	T_PCB	*p;

	*p_ign = *p_mask = *p_pend = 0;
	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used ) {
		*p_ign = p->sig_ign;
		*p_mask = p->sig_mask;
		*p_pend = p->sig_pend;
	}
	tk_unl_mtx(prc_mtxid);
}

/* The same, by one that holds the process table's lock (cre_prc, as a Linux process is made) */
EXPORT void knl_psx_sig_held( ID pid, UD *p_ign, UD *p_mask )
{
	T_PCB	*p = pid_to_pcb(pid);

	*p_ign = ( p != NULL ) ? p->sig_ign : 0;
	*p_mask = ( p != NULL ) ? p->sig_mask : 0;
}

/*
 * As a call of the calling process returns: while the process is
 * stopped, the task waits here, out of the call (stop_tasks leaves a
 * task in a call to stop so); then the caught signals let through, 0
 * when it is ending
 */
EXPORT UD knl_psx_sig_due( void )
{
	T_PCB	*p = cur_pcb();

	if ( p == NULL ) {
		return 0;
	}
	while ( p->stopping && !p->ending ) {
		tk_dly_tsk(20);
	}
	return p->ending ? 0 : ( p->sig_pend & p->sig_catch & ~p->sig_mask );
}

/* sig, caught and let through, taken out of what is pending; FALSE when it is not there any more */
EXPORT BOOL knl_psx_sig_got( INT sig, ID *p_from )
{
	T_PCB	*p;
	BOOL	got = FALSE;

	if ( sig <= 0 || sig >= TS_NSIG ) {
		return FALSE;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL && !p->ending && ( p->sig_pend & p->sig_catch & ~p->sig_mask & SIG_BIT(sig) ) != 0 ) {
		p->sig_pend &= ~SIG_BIT(sig);
		*p_from = p->sig_from[sig];
		got = TRUE;
	}
	tk_unl_mtx(prc_mtxid);
	return got;
}

/*
 * Signal sig of the calling process taken from those pending, whether
 * caught or held back (a Linux process's signalfd reads it): TRUE with
 * who sent it in *p_from when it was pending
 */
EXPORT BOOL knl_psx_sig_take( INT sig, ID *p_from )
{
	T_PCB	*p;
	BOOL	got = FALSE;

	if ( sig <= 0 || sig >= TS_NSIG ) {
		return FALSE;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL && !p->ending && ( p->sig_pend & SIG_BIT(sig) ) != 0 ) {
		p->sig_pend &= ~SIG_BIT(sig);
		*p_from = p->sig_from[sig];
		got = TRUE;
	}
	tk_unl_mtx(prc_mtxid);
	return got;
}

/* Wait up to ms for a signal to be handed over: TRUE when one is, or the process ends */
EXPORT BOOL knl_psx_sig_wait( TMO ms )
{
	T_PCB	*p;
	ID	flgid;

	prc_lock();
	p = cur_pcb();
	flgid = ( p != NULL ) ? p->flgid : 0;
	tk_unl_mtx(prc_mtxid);
	if ( p == NULL || flgid <= 0 ) {
		return TRUE;
	}
	return sig_wait(p, flgid, ms);
}

/* A wait of process pid given up: a Linux-only signal came that it catches */
EXPORT void knl_psx_poke( ID pid )
{
	T_PCB	*p;

	prc_lock();
	p = pid_to_pcb(pid);
	if ( p != NULL && p->used && p->flgid > 0 ) {
		tk_set_flg(p->flgid, PRC_FLG_SIG);
	}
	tk_unl_mtx(prc_mtxid);
	knl_fs_wake();
}

EXPORT ER ts_sig_sus( UD mask )
{
	T_PCB	*p;
	ID	flgid;

	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;
	}
	p->sus_mask = p->sig_mask;
	p->sus_restore = TRUE;
	p->sig_mask = mask & SIG_ALL & ~SIG_UNCATCH;
	flgid = p->flgid;
	tk_unl_mtx(prc_mtxid);

	while ( !sig_wait(p, flgid, 100) ) ;

	prc_lock();
	if ( p->ending ) {
		p->sig_mask = p->sus_mask;
		p->sus_restore = FALSE;
	}
	tk_unl_mtx(prc_mtxid);
	return E_RLWAI;
}

EXPORT ER ts_slp_psx( UD ns, UD *p_left )
{
	T_PCB	*p;
	ID	flgid;
	UD	start = 0, now = 0, left;

	prc_lock();
	p = cur_pcb();
	flgid = ( p != NULL ) ? p->flgid : 0;
	tk_unl_mtx(prc_mtxid);
	if ( p == NULL ) {
		if ( ns >= 1000 ) tk_dly_tsk_u((RELTIM_U)( ns / 1000 ));
		return E_OK;
	}
	(void)ts_get_mono(&start);
	for ( ;; ) {
		(void)ts_get_mono(&now);
		left = ( now - start < ns ) ? ns - ( now - start ) : 0;
		if ( knl_psx_intr() ) {
			if ( p_left != NULL ) *p_left = left;
			return E_RLWAI;
		}
		if ( left == 0 ) break;
		if ( left < 1000000ULL ) {
			tk_dly_tsk_u((RELTIM_U)( left / 1000 + 1 ));
			continue;
		}
		(void)sig_wait(p, flgid, (TMO)( ( left / 1000000ULL > 100 ) ? 100 : left / 1000000ULL ));
	}
	if ( p_left != NULL ) *p_left = 0;
	return E_OK;
}

/* SIGALRM: the task that sends it when a process's time comes */
LOCAL void psx_alarm( INT stacd, void *exinf )
{
	T_PCB	*p;
	QUEUE	*q;
	UD	now, next;
	ID	due[16];
	INT	n, i;

	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		now = 0;
		(void)ts_get_mono(&now);
		next = 0;
		n = 0;
		prc_lock();
		FOR_EACH_PCB(p, q) {
			if ( !p->used || p->alarm_at == 0 ) continue;
			if ( p->alarm_at <= now ) {
				if ( n < 16 ) {
					due[n++] = p->pid;
					p->alarm_at = 0;
				}
			} else if ( next == 0 || p->alarm_at < next ) {
				next = p->alarm_at;
			}
		}
		tk_unl_mtx(prc_mtxid);
		for ( i = 0; i < n; i++ ) {
			(void)knl_psx_kill(due[i], TS_SIGALRM);
		}
		if ( n > 0 ) continue;
		(void)tk_slp_tsk( ( next == 0 ) ? TMO_FEVR : (TMO)( ( next - now ) / 1000000ULL + 1 ) );
	}
}

EXPORT INT ts_sig_alm( UINT ms )
{
	T_PCB	*p;
	UD	now = 0;
	INT	left = 0;

	(void)ts_get_mono(&now);
	prc_lock();
	p = cur_pcb();
	if ( p == NULL ) {
		tk_unl_mtx(prc_mtxid);
		return E_OBJ;
	}
	if ( p->alarm_at > now ) {
		left = (INT)( ( p->alarm_at - now + 999999ULL ) / 1000000ULL );
	}
	p->alarm_at = ( ms > 0 ) ? now + (UD)ms * 1000000ULL : 0;
	tk_unl_mtx(prc_mtxid);
	if ( psx_alarm_tid > 0 ) {
		(void)tk_wup_tsk(psx_alarm_tid);
	}
	return left;
}

/* ---------------------------------------------------------------- handing a signal over */

EXPORT BOOL knl_psx_deliver( void *frame, UD ret )
{
	UD		*f = (UD *)frame;
	T_PCB		*p;
	T_TSSIGFR	*c;
	UD		deliv, entry;
	UBINT		sp;
	ID		pid;
	INT		sig;

	p = cur_pcb();
	if ( p == NULL || p->ending ) {
		return FALSE;
	}
	/* stopped: it waits here, out of every call, until it goes on */
	while ( p->stopping && !p->ending ) {
		tk_dly_tsk(20);
	}
	if ( ( p->sig_pend & p->sig_catch & ~p->sig_mask ) == 0 || p->sig_entry == 0 ) {
		return FALSE;
	}
	c = (T_TSSIGFR *)Kmalloc(sizeof(T_TSSIGFR));
	if ( c == NULL ) {
		return FALSE;
	}
	knl_memset(c, 0, sizeof(*c));

	prc_lock();
	deliv = p->sig_pend & p->sig_catch & ~p->sig_mask;
	entry = p->sig_entry;
	for ( sig = 1; sig < TS_NSIG && ( deliv & SIG_BIT(sig) ) == 0; sig++ ) ;
	if ( sig >= TS_NSIG || entry == 0 || p->ending ) {
		tk_unl_mtx(prc_mtxid);
		Kfree(c);
		return FALSE;
	}
	p->sig_pend &= ~SIG_BIT(sig);
	c->oldmask = p->sus_restore ? p->sus_mask : p->sig_mask;
	p->sus_restore = FALSE;
	p->sig_mask |= SIG_BIT(sig);
	c->sig = sig;
	c->from = p->sig_from[sig];
	c->code = ( c->from > 0 ) ? TS_SI_USER : TS_SI_KERNEL;
	pid = p->pid;
	tk_unl_mtx(prc_mtxid);

	knl_uflt_from_call(&c->flt, f, ret);
	knl_uflt_save_fp(&c->flt);

	/* the picture on the task's own stack, below where it was and below its red zone */
	sp = ( (UBINT)knl_uframe_sp(f) - sizeof(*c) - 256 ) & ~(UBINT)UFLT_SP_MASK;
	if ( sp >= (UBINT)knl_uframe_sp(f) || !knl_prc_user_ok(pid, (CONST void *)sp, sizeof(*c), TRUE) ) {
		Kfree(c);
		(void)knl_psx_kill(pid, TS_SIGKILL);	/* nowhere to hand it over */
		return FALSE;
	}
	knl_ua_put((void *)sp, c, sizeof(*c));
	Kfree(c);
	knl_uframe_arg(f, 0, sp);
	knl_uframe_arg(f, 1, (UD)sig);
	knl_uframe_call(f, entry, sp);		/* the entry does not return: it calls ts_sig_ret */
	return TRUE;
}

/* ts_sig_ret from the SVC gateway, with the call's own frame */
EXPORT ER knl_psx_sig_return( void *frame, CONST T_TSSIGFR *ufr )
{
	T_PCB	*p;
	UD	mask;
	INT	act = ACT_NONE, sig = 0;
	ID	pid;
	ER	er;

	if ( !knl_prc_user_ok(ts_get_pid(), ufr, sizeof(*ufr), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(&mask, &ufr->oldmask, sizeof(mask));
	er = knl_prc_flt_return(frame, &ufr->flt);
	if ( er < E_OK ) {
		return er;
	}
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) {
		p->sig_mask = mask & SIG_ALL & ~SIG_UNCATCH;
		act = unblocked(p, &sig);
		pid = p->pid;
	} else {
		pid = 0;
	}
	tk_unl_mtx(prc_mtxid);
	if ( pid > 0 ) act_on(pid, act, sig);
	return E_OK;
}

/* Calls only from the SVC gateway, which hands it the frame (knl_psx_sig_return) */
EXPORT ER ts_sig_ret( CONST T_TSSIGFR *fr )
{
	(void)fr;
	return E_CTX;
}

/* ---------------------------------------------------------------- groups and sessions */

EXPORT ID knl_psx_pgid( void )
{
	T_PCB	*p;
	ID	g = 0;

	if ( prc_mtxid <= 0 ) return 0;
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) g = p->pgid;
	tk_unl_mtx(prc_mtxid);
	return g;
}

EXPORT ID knl_psx_sid( void )
{
	T_PCB	*p;
	ID	s = 0;

	if ( prc_mtxid <= 0 ) return 0;
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) s = p->sid;
	tk_unl_mtx(prc_mtxid);
	return s;
}

EXPORT BOOL knl_psx_pg_in_sid( ID pgid, ID sid )
{
	T_PCB	*p;
	QUEUE	*q;
	BOOL	yes = FALSE;

	prc_lock();
	FOR_EACH_PCB(p, q) {
		if ( p->used && p->pgid == pgid && p->sid == sid && p->state == PS_RUNNING ) {
			yes = TRUE;
			break;
		}
	}
	tk_unl_mtx(prc_mtxid);
	return yes;
}

EXPORT BOOL knl_psx_sig_blocked( INT sig )
{
	T_PCB	*p;
	BOOL	yes = FALSE;

	if ( sig <= 0 || sig >= TS_NSIG ) return FALSE;
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) yes = (BOOL)( ( ( p->sig_ign | p->sig_mask ) & SIG_BIT(sig) ) != 0 );
	tk_unl_mtx(prc_mtxid);
	return yes;
}

EXPORT INT knl_psx_ctty( void )
{
	T_PCB	*p;
	INT	t = -1;

	if ( prc_mtxid <= 0 ) return -1;
	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) t = p->ctty;
	tk_unl_mtx(prc_mtxid);
	return t;
}

/* The caller's session has the terminal tty from now on: each of its processes knows */
EXPORT ER knl_psx_set_ctty( INT tty )
{
	T_PCB	*p, *c;
	QUEUE	*q;
	ER	er = E_OK;

	prc_lock();
	p = cur_pcb();
	if ( p == NULL || p->sid != p->pid ) {
		er = E_OBJ;
	} else {
		FOR_EACH_PCB(c, q) {
			if ( c->used && c->sid == p->sid ) c->ctty = tty;
		}
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

EXPORT void knl_psx_tty_gone( INT tty )
{
	T_PCB	*c;
	QUEUE	*q;

	prc_lock();
	FOR_EACH_PCB(c, q) {
		if ( c->used && c->ctty == tty ) c->ctty = -1;
	}
	tk_unl_mtx(prc_mtxid);
}

EXPORT ER ts_set_pgid( ID pid, ID pgid )
{
	T_PCB	*me, *p, *g;
	QUEUE	*q;
	ER	er = E_OK;
	BOOL	found;

	if ( pid < 0 || pgid < 0 ) {
		return E_PAR;
	}
	prc_lock();
	me = cur_pcb();
	p = ( pid == 0 ) ? me : pid_to_pcb(pid);
	if ( me == NULL || p == NULL || !p->used ) {
		er = E_NOEXS;
	} else if ( p != me && ( p->ppid != me->pid || p->sid != me->sid ) ) {
		er = E_NOEXS;			/* ESRCH: not the caller nor its child in its session */
	} else if ( p->sid == p->pid ) {
		er = E_OBJ;			/* EPERM: a session's leader stays in its group */
	} else {
		if ( pgid == 0 ) pgid = p->pid;
		found = ( pgid == p->pid );
		FOR_EACH_PCB(g, q) {
			if ( found ) break;
			if ( g->used && g->pgid == pgid && g->sid == p->sid && g->state == PS_RUNNING ) found = TRUE;
		}
		if ( !found ) {
			er = E_OBJ;
		} else {
			p->pgid = pgid;
		}
	}
	tk_unl_mtx(prc_mtxid);
	return er;
}

/*
 * A process the caller asks of by its number, and does not see
 * (knl_obprc_sees: another user's), is not there for it: E_NOEXS, as
 * proc does not list it. Asked before the table's lock, which the
 * caller's number is found under.
 */
LOCAL BOOL unseen( ID pid )
{
	return (BOOL)( pid != 0 && !knl_obprc_sees(pid) );
}

EXPORT ID ts_get_pgid( ID pid )
{
	T_PCB	*p;
	ID	g;

	if ( unseen(pid) ) {
		return E_NOEXS;
	}
	prc_lock();
	p = ( pid == 0 ) ? cur_pcb() : pid_to_pcb(pid);
	g = ( p != NULL && p->used ) ? p->pgid : E_NOEXS;
	tk_unl_mtx(prc_mtxid);
	return g;
}

EXPORT ID ts_set_sid( void )
{
	T_PCB	*p, *g;
	QUEUE	*q;
	ID	s = E_OBJ;

	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) {
		BOOL	leads = FALSE;

		FOR_EACH_PCB(g, q) {
			if ( g != p && g->used && g->pgid == p->pid && g->state == PS_RUNNING ) leads = TRUE;
		}
		if ( !leads && p->sid != p->pid ) {
			p->sid = p->pgid = p->pid;
			p->ctty = -1;
			s = p->pid;
		} else if ( !leads && p->sid == p->pid && p->pgid == p->pid ) {
			s = E_OBJ;		/* leads its own session already */
		}
	}
	tk_unl_mtx(prc_mtxid);
	return s;
}

EXPORT ID ts_get_sid( ID pid )
{
	T_PCB	*p;
	ID	s;

	if ( unseen(pid) ) {
		return E_NOEXS;
	}
	prc_lock();
	p = ( pid == 0 ) ? cur_pcb() : pid_to_pcb(pid);
	s = ( p != NULL && p->used ) ? p->sid : E_NOEXS;
	tk_unl_mtx(prc_mtxid);
	return s;
}

EXPORT ID ts_get_ppid( void )
{
	T_PCB	*p;
	ID	pp = 0;

	prc_lock();
	p = cur_pcb();
	if ( p != NULL ) pp = p->ppid;
	tk_unl_mtx(prc_mtxid);
	return pp;
}

EXPORT ER ts_ref_psx( ID pid, T_PSXREF *pk )
{
	T_PCB	*p;
	ER	er = E_OK;

	if ( unseen(pid) ) {
		return E_NOEXS;
	}
	prc_lock();
	p = ( pid == 0 ) ? cur_pcb() : pid_to_pcb(pid);
	if ( p == NULL || !p->used ) {
		er = E_NOEXS;
	} else {
		pk->pid = p->pid;
		pk->ppid = p->ppid;
		pk->pgid = p->pgid;
		pk->sid = p->sid;
		pk->tty = p->ctty;
		pk->stopped = p->stopped;
		pk->catch_ = p->sig_catch;
		pk->ign = p->sig_ign;
		pk->mask = p->sig_mask;
		pk->pend = p->sig_pend;
	}
	tk_unl_mtx(prc_mtxid);
	if ( er == E_OK ) {
		T_PRCINFO pi;

		/* what ps shows besides: taken with the table's lock of their own */
		pk->state = PS_NONEXIST;
		pk->memsz = 0;
		pk->cpu_ms = 0;
		if ( knl_prc_info(pk->pid, &pi) >= E_OK ) {
			pk->state = pi.state;
			pk->memsz = pi.memsz;
			pk->cpu_ms = pi.cpu_ms;
		}
		(void)knl_prc_name(pk->pid, pk->name, (INT)sizeof(pk->name));
	}
	return er;
}

/* The processes the caller sees (knl_obprc_sees), at most max of them: how many were put in pids */
EXPORT INT ts_lst_prc( ID *pids, INT max )
{
	ID	*all;
	INT	n = knl_prc_list_all(&all), i, k = 0;

	if ( all == NULL ) {
		return ( n == 0 ) ? 0 : E_NOMEM;
	}
	for ( i = 0; i < n && k < max; i++ ) {
		if ( knl_obprc_sees(all[i]) ) {
			pids[k++] = all[i];
		}
	}
	Kfree(all);
	return k;
}

/* ---------------------------------------------------------------- waiting for children */

/* Whether child c is one the wait names */
LOCAL BOOL wait_names( T_PCB *me, T_PCB *c, ID pid )
{
	if ( !c->used || c->ppid != me->pid ) return FALSE;
	if ( pid > 0 ) return ( c->pid == pid );
	if ( pid == -1 ) return TRUE;
	if ( pid == 0 ) return ( c->pgid == me->pgid );
	return ( c->pgid == -pid );
}

EXPORT ID ts_wai_psx( ID pid, UINT options, INT *p_status )
{
	T_PCB	*me, *c, *cc;
	QUEUE	*q, *q2;
	ID	flgid, got, gone;
	INT	status;
	BOOL	have, telling;

	for ( ;; ) {
		got = 0;
		gone = 0;
		have = FALSE;
		telling = FALSE;
		status = 0;
		prc_lock();
		me = cur_pcb();
		if ( me == NULL ) {
			tk_unl_mtx(prc_mtxid);
			return E_OBJ;
		}
		flgid = me->flgid;
		(void)tk_clr_flg(flgid, ~(UINT)( PRC_FLG_CHILD | PRC_FLG_SIG ));
		FOR_EACH_PCB(c, q) {
			if ( !wait_names(me, c, pid) ) continue;
			have = TRUE;
			if ( c->told && c->telling ) {
				telling = TRUE;		/* ended, its end not yet told to the last */
				continue;
			}
			if ( c->told ) {
				status = exit_status(c->exitcd);
				got = ( ( me->sig_chld & PSX_CHLD_NOWAIT ) != 0 ) ? 0 : c->pid;	/* SA_NOCLDWAIT: not told */
				/* collected: as ts_wai_prc does */
				FOR_EACH_PCB(cc, q2) {
					if ( cc->ppid == c->pid ) cc->ppid = prc_init_pid;
				}
				gone = c->pid;
				prc_release(c);
				c->state = PS_ZOMBIE;
				prc_free(c);
				break;
			}
			if ( ( options & TS_WP_UNTRACED ) != 0 && c->stop_new ) {
				c->stop_new = FALSE;
				status = ( ( c->stopsig & 0xFF ) << 8 ) | 0x7F;
				got = c->pid;
				break;
			}
			if ( ( options & TS_WP_CONTINUED ) != 0 && c->cont_new ) {
				c->cont_new = FALSE;
				status = 0xFFFF;
				got = c->pid;
				break;
			}
		}
		tk_unl_mtx(prc_mtxid);
		if ( gone > 0 ) {
			prc_close_all(gone);
			knl_ob_prc_gone(gone);
		}
		if ( got > 0 ) {
			if ( p_status != NULL ) *p_status = status;
			return got;
		}
		if ( gone > 0 ) {
			continue;			/* one collected untold: the rest looked at again */
		}
		if ( !have ) {
			return E_NOEXS;
		}
		if ( ( options & TS_WP_NOHANG ) != 0 && !telling ) {
			return 0;		/* one still telling its end is waited for: it has ended */
		}
		/* with WNOHANG only a child still telling is waited for here: no signal cuts that */
		if ( ( options & TS_WP_NOHANG ) == 0 && knl_psx_intr() ) {
			return E_RLWAI;
		}
		{
			UINT	ptn;

			(void)tk_wai_flg(flgid, PRC_FLG_CHILD | PRC_FLG_SIG, TWF_ORW, &ptn, 100);
		}
		if ( ( options & TS_WP_NOHANG ) == 0 && knl_psx_intr() ) {
			return E_RLWAI;
		}
	}
}

EXPORT ER knl_psx_init( void )
{
	T_CTSK	ctsk;

	if ( psx_alarm_tid > 0 ) {
		return E_OK;
	}
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)psx_alarm;
	ctsk.itskpri = PSX_ALARM_PRI;
	ctsk.stksz   = 4 * 1024;
	psx_alarm_tid = tk_cre_tsk(&ctsk);
	if ( psx_alarm_tid <= 0 || tk_sta_tsk(psx_alarm_tid, 0) < E_OK ) {
		psx_alarm_tid = 0;
		return E_SYS;
	}
	return E_OK;
}
