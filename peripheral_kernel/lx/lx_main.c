/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_main.c
 *	Linux processes: their system calls, how they are started and how
 *	what they hold goes when they end (design 5.10).
 *
 *	knl_svc_gateway sends every call of a task of a Linux process here.
 *	The number is Linux's; the table of the architecture gives the
 *	handler and the group of the sandbox the call is of. The steps
 *	around the handler are those of the TessronOS gateway: the task is
 *	marked as inside a call (svcdepth), interrupts are let in, a
 *	restricted process's call of a group it is shut out of is refused
 *	or ends it before anything of it is done, and the end of the
 *	process waits for a call into the files to come out
 *	(knl_prc_call_enter). A handler reaches the process's memory only
 *	through the copies below, which check it first.
 */

#include "lx/lx.h"
#include "cpu_task.h"
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/psx.h>
#include <ts/sbx.h>
#include <ts/svc.h>
#include <ts/ob.h>
#include <ts/time.h>
#include <ts/dlog.h>

EXPORT LXPRC	*knl_lx_prc[CNF_PID_MAX];
EXPORT LXPRC	*knl_lx_task[NUM_TSKID];

/* The frame of the call each task is in (knl_lx_frame) */
LOCAL T_EXCFRAME	*lx_frame[NUM_TSKID];

/* What execve hands the process it starts, by the task that starts it (knl_lx_exec_by) */
LOCAL CONST LXEXEC	*lx_exec[NUM_TSKID];

/* The call numbers a sandbox refusal is told under: the class past the TessronOS ones */
#define LX_FNCD(nr)	( ( 0xFFU << TSN_CLASS_SHIFT ) | ( (UINT)(nr) & 0xFFFFU ) )

/* Numbers not in the table told once each, up to this many */
#define LX_UNKNOWN_TOLD	64
LOCAL UH	unknown_told[LX_UNKNOWN_TOLD];
LOCAL INT	unknown_n = 0;

EXPORT LXPRC *knl_lx_me( void )
{
	ID	tid = knl_ctxtsk->tskid, pid;
	LXPRC	*lp = knl_lx_task[tid - 1];

	if ( lp != NULL ) {
		return lp;
	}
	pid = ts_get_pid();
	return ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;
}

/* The frame of the call the calling task is in */
EXPORT T_EXCFRAME *knl_lx_frame( void )
{
	return lx_frame[knl_ctxtsk->tskid - 1];
}

/* What the process the calling task starts next is handed (NULL: nothing more than the spawn says) */
EXPORT void knl_lx_exec_by( CONST LXEXEC *ex )
{
	lx_exec[knl_ctxtsk->tskid - 1] = ex;
}

EXPORT CONST LXEXEC *knl_lx_exec_of( void )
{
	return lx_exec[knl_ctxtsk->tskid - 1];
}

/* ---------------------------------------------------------------- the process's memory */

EXPORT BOOL knl_lx_uok( UD uaddr, SZ len, BOOL write )
{
	if ( len == 0 ) {
		return TRUE;
	}
	if ( len < 0 || uaddr + (UD)len < uaddr ) {
		return FALSE;
	}
	return knl_prc_user_ok(ts_get_pid(), (CONST void *)(UBINT)uaddr, len, write);
}

EXPORT BOOL knl_lx_cpin( void *dst, UD usrc, SZ len )
{
	if ( !knl_lx_uok(usrc, len, FALSE) ) {
		return FALSE;
	}
	if ( len > 0 ) knl_ua_get(dst, (CONST void *)(UBINT)usrc, len);
	return TRUE;
}

EXPORT BOOL knl_lx_cpout( UD udst, CONST void *src, SZ len )
{
	if ( !knl_lx_uok(udst, len, TRUE) ) {
		return FALSE;
	}
	if ( len > 0 ) knl_ua_put((void *)(UBINT)udst, src, len);
	return TRUE;
}

/* A string of the process's, ended by 0, into dst of max bytes: its length or -errno */
EXPORT BINT knl_lx_cstr( char *dst, UD usrc, INT max )
{
	INT	i;

	if ( usrc == 0 ) {
		return -LX_EFAULT;
	}
	for ( i = 0; i < max; i++ ) {
		if ( ( i == 0 || ( ( usrc + (UD)i ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !knl_lx_uok(usrc + (UD)i, 1, FALSE) ) {
			return -LX_EFAULT;
		}
		dst[i] = UACCESS(*(CONST char *)(UBINT)( usrc + (UD)i ));
		if ( dst[i] == '\0' ) {
			return i;
		}
	}
	return -LX_ENAMETOOLONG;
}

/* An error of the kernel's (E_* or EX_*) as Linux's -errno */
EXPORT BINT knl_lx_errno( INT er )
{
	if ( er >= 0 ) {
		return er;
	}
	if ( er > -128 ) {
		return er;		/* EX_*: the file layer's numbers are Linux's */
	}
	switch ( er ) {
	  case E_NOMEM:		return -LX_ENOMEM;
	  case E_LIMIT:		return -LX_EAGAIN;
	  case E_PAR:		return -LX_EINVAL;
	  case E_ID:		return -LX_ESRCH;
	  case E_NOEXS:		return -LX_ENOENT;
	  case E_OACV:		return -LX_EPERM;
	  case E_MACV:		return -LX_EFAULT;
	  case E_TMOUT:		return -LX_EAGAIN;
	  case E_DISWAI:	return -LX_EINTR;
	  case E_RLWAI:		return -LX_EINTR;
	  case E_NOSPT:		return -LX_ENOSYS;
	  case E_OBJ:		return -LX_EINVAL;
	  case E_IO:		return -LX_EIO;
	  default:		return -LX_EINVAL;
	}
}

EXPORT BINT knl_lx_enosys( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return -LX_ENOSYS;
}

EXPORT BINT knl_lx_zero( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return 0;
}

/* ---------------------------------------------------------------- the calls */

LOCAL void tell_unknown( UD nr )
{
	INT	i;

	for ( i = 0; i < unknown_n; i++ ) {
		if ( unknown_told[i] == (UH)nr ) return;
	}
	if ( unknown_n < LX_UNKNOWN_TOLD ) {
		unknown_told[unknown_n++] = (UH)nr;
	}
	DLOG(LX, (UB *)"lx: pid %d: system call %d is not there (ENOSYS)\n", ts_get_pid(), (INT)nr);
}

/*
 * What the calls of Linux processes cost, by number: how many were made
 * and the time spent in them, summed over every process since it was
 * last told. A process that made LX_STAT_CALLS or more tells the ones
 * that took the longest as it ends (on the console), and the sums start
 * again.
 */
#define LX_STAT_NR	512
#define LX_STAT_CALLS	2000
#define LX_STAT_MS	200		/* a process that ran this long tells too */
#define LX_STAT_TOP	10

LOCAL UD	stat_n[LX_STAT_NR];
LOCAL UD	stat_ns[LX_STAT_NR];

IMPORT ER knl_prc_mem_wx( ID pid, UD out[6] );
IMPORT ER knl_prc_faults( ID pid, UD out[3] );		/* proc.c */
IMPORT void knl_dev_rd_get( UD out[2] );		/* deviceio.c */
IMPORT void knl_lx_map_tell( ID pid, CONST LXMAP *m );	/* lx_load.c */
IMPORT UD knl_lx_fx_count[16][6];	/* lx_thr.c */
IMPORT void knl_lx_futex_end( ID pid );	/* lx_thr.c */

LOCAL void stat_tell( ID pid, CONST LXPRC *lp, UD now )
{
	UD	n[LX_STAT_TOP], ns[LX_STAT_TOP], all = 0, wx[6], fl[3], dv[2];
	INT	nr[LX_STAT_TOP], i, j, k;

	for ( k = 0; k < LX_STAT_TOP; k++ ) {
		nr[k] = -1;
		ns[k] = 0;
		n[k] = 0;
	}
	for ( i = 0; i < LX_STAT_NR; i++ ) {
		UD	c = __atomic_exchange_n(&stat_n[i], 0, __ATOMIC_RELAXED);
		UD	t = __atomic_exchange_n(&stat_ns[i], 0, __ATOMIC_RELAXED);

		all += t;
		for ( k = 0; k < LX_STAT_TOP && ( nr[k] >= 0 && ns[k] >= t ); k++ ) ;
		if ( c == 0 || k == LX_STAT_TOP ) continue;
		for ( j = LX_STAT_TOP - 1; j > k; j-- ) {
			nr[j] = nr[j - 1];
			ns[j] = ns[j - 1];
			n[j] = n[j - 1];
		}
		nr[k] = i;
		ns[k] = t;
		n[k] = c;
	}
	DLOG(LX, (UB *)"lx: pid %d ends after %ld ms: %ld calls, %ld ms in them; the longest:", pid,
		  (D)( ( now - lp->st_t0 ) / 1000000 ), (D)lp->ncalls, (D)( all / 1000000 ));
	for ( k = 0; k < LX_STAT_TOP && nr[k] >= 0; k++ ) {
		DLOG(LX, (UB *)" %d:%ldx%ldms", nr[k], (D)n[k], (D)( ns[k] / 1000000 ));
	}
	DLOG(LX, (UB *)"\n");
	/* the futex calls by operation: answered 0, EAGAIN, ETIMEDOUT, EINTR, another error; woken by wakes */
	for ( i = 0; i < 16; i++ ) {
		UD	c[6];

		for ( j = 0; j < 6; j++ ) c[j] = __atomic_exchange_n(&knl_lx_fx_count[i][j], 0, __ATOMIC_RELAXED);
		if ( c[0] + c[1] + c[2] + c[3] + c[4] == 0 ) continue;
		DLOG(LX, (UB *)"lx: pid %d futex op %d: ok %ld eagain %ld etimedout %ld eintr %ld other %ld woken %ld\n",
			  pid, i, (D)c[0], (D)c[1], (D)c[2], (D)c[3], (D)c[4], (D)c[5]);
	}
	/*
	 * Faults: of its image's pages (read in from the file when no
	 * process read them yet), and those the kernel put right (copied,
	 * there already, given a page); the files it mapped and the bytes
	 * read in for them; the devices' reads of the whole system while it
	 * ran; and what its image's files cost (every process of them).
	 */
	if ( knl_prc_faults(pid, fl) < E_OK ) fl[0] = fl[1] = fl[2] = 0;
	knl_dev_rd_get(dv);
	DLOG(LX, (UB *)"lx: pid %d faults: image %ld, copied %ld, there %ld, given %ld; mmap of files %ld,"
		  " %ld KB read; device reads %ld, %ld KB\n",
		  pid, (D)lp->st_imgflt, (D)fl[0], (D)fl[1], (D)fl[2], (D)lp->st_mapn, (D)( lp->st_mapb >> 10 ),
		  (D)( dv[0] - lp->st_dev0[0] ), (D)( ( dv[1] - lp->st_dev0[1] ) >> 10 ));
	for ( i = 0; i < LX_NMAP; i++ ) {
		if ( lp->map[i] != NULL ) knl_lx_map_tell(pid, lp->map[i]);
	}
	/* the pages written and run by turns (a compiler to machine code): how often they were turned */
	if ( knl_prc_mem_wx(pid, wx) >= E_OK ) {
		DLOG(LX, (UB *)"lx: pid %d: %ld pages, turned to run %ld times, to write %ld times\n",
			  pid, (D)wx[0], (D)wx[4], (D)wx[5]);
	}
}

/*
 * What the TessronOS program that started the process asked of its
 * terminal (LXEXEC.tty), as the POSIX layer's start does it for a
 * TessronOS program (lib/libposix/psx_start.c): its descriptor 0 the
 * terminal of the session it leads, and its group the foreground. Done
 * once, by the first call of the process, so that it is the process's
 * own doing, as a session leader's TIOCSCTTY and a job's tcsetpgrp are.
 */
LOCAL void tty_start( LXPRC *lp )
{
	UW	what = __atomic_exchange_n(&lp->tty_start, 0, __ATOMIC_ACQ_REL);
	INT	h, pg;

	if ( ( what & LX_TTY_SCTTY ) != 0 ) {
		h = ( lp->fd[0].kind == LXF_FS ) ? lp->fd[0].h : -1;
		if ( h >= 0 ) (void)fs_ioctl(h, FS_IOC_SCTTY, NULL);
	}
	if ( ( what & LX_TTY_FG ) != 0 ) {
		h = knl_fs_open_as("/dev/tty", O_RDWR | FS_O_NOCTTY, lp->fspid);
		if ( h >= 0 ) {
			pg = (INT)knl_psx_pgid();
			(void)fs_ioctl(h, FS_IOC_SPGRP, &pg);
			(void)fs_close(h);
		}
	}
}

#ifdef LX_TRACE
/*
 * make LXTRACE=git,grep: each call of a process whose program's last
 * name is one of those, its first four arguments and what it answered,
 * on the console ("lxt: pid.task nr(a0,a1,a2,a3) = ret"), as strace
 * gives them. For looking into a program only; never in a usual build.
 */
EXPORT BOOL knl_lx_traced( LXPRC *lp )
{
	static char	path[256];
	CONST char	*b, *w = LX_TRACE, *e;
	INT		n, k;

	if ( lp == NULL ) return FALSE;
	if ( lp->trace_map == lp->map[0] ) return lp->trace_on;
	lp->trace_map = lp->map[0];
	lp->trace_on = FALSE;
	n = knl_lx_exe_path(lp, path, (INT)sizeof(path));
	if ( n <= 0 ) return FALSE;
	for ( b = path + n; b > path && b[-1] != '/'; b-- ) ;
	for ( ; *w != 0; w = ( *e == ',' ) ? e + 1 : e ) {
		for ( e = w; *e != 0 && *e != ','; e++ ) ;
		for ( k = 0; w + k < e && b[k] == w[k]; k++ ) ;
		if ( w + k == e && b[k] == 0 ) {
			lp->trace_on = TRUE;
			break;
		}
	}
	return lp->trace_on;
}
#endif

/*
 * From knl_svc_gateway, interrupts still disabled: the call of a task
 * of a Linux process, by its frame. Answers the value for the register
 * the call returns in.
 */
EXPORT UBINT knl_lx_syscall( T_EXCFRAME *frame, ID prc )
{
	UD	nr = (UD)KNL_SVC_FNCD(frame);
	TCB	*me = knl_ctxtsk;
	CONST LXSYSENT *e = NULL;
	BINT	ret;
	BOOL	inside = FALSE;
	UW	sbx;
	UD	t0 = 0, t1 = 0;

	LXPRC	*lp = knl_lx_task[me->tskid - 1];

	if ( lp == NULL ) {
		lp = knl_lx_prc[prc];
	}
	lx_frame[me->tskid - 1] = frame;
	if ( nr < (UD)knl_lx_nsysent && knl_lx_sysent[nr].fn != NULL ) {
		e = &knl_lx_sysent[nr];
	}
	me->svcdepth++;
	enaint(0);
	if ( knl_lx_thr[me->tskid - 1] == NULL ) {
		(void)knl_lx_thr_me();		/* the first thread takes its LXTHR as it first calls */
	}
	if ( lp->tty_start != 0 ) {
		tty_start(lp);
	}
	lp->last_nr = (UW)nr;
#if DLOG_ON(LX)
	if ( knl_lx_thr[me->tskid - 1] != NULL ) {
		knl_lx_thr[me->tskid - 1]->dbg_nr = (UW)nr;
		knl_lx_thr[me->tskid - 1]->dbg_in = 1;
	}
#endif
	__atomic_fetch_add(&lp->inside, 1, __ATOMIC_RELAXED);
	__atomic_fetch_add(&lp->ncalls, 1, __ATOMIC_RELAXED);

	if ( e == NULL ) {
		tell_unknown(nr);
		ret = -LX_ENOSYS;
		goto out;
	}

	/* a restricted process: a call of a group it is shut out of refused, or it ends */
	if ( e->sbx != 0 ) {
		sbx = knl_prc_sbx();
		if ( ( sbx & e->sbx & TS_SBX_ALL ) != 0 && knl_sbx_may(e->sbx, LX_FNCD(nr)) < E_OK ) {
			ret = -LX_EPERM;
			if ( knl_prc_sbx_broke() != 0 ) {
				(void)ts_ter_prc(prc, TS_ABORT_SBX);	/* no return */
			}
			goto out;
		}
	}

	if ( ( e->flags & LXS_INSIDE ) != 0 ) {
		if ( knl_prc_call_enter() < E_OK ) {
			ret = -LX_EINTR;
			goto out;
		}
		inside = TRUE;
	}
	(void)ts_get_mono(&t0);
	ret = e->fn(KNL_SVC_ARG(frame, 0), KNL_SVC_ARG(frame, 1), KNL_SVC_ARG(frame, 2),
		    KNL_SVC_ARG(frame, 3), KNL_SVC_ARG(frame, 4), KNL_SVC_ARG(frame, 5));
	(void)ts_get_mono(&t1);
	knl_prc_wr_end();
#ifdef LX_TRACE
	if ( knl_lx_traced(lp) ) {
		/* one line made whole first, so that the lines of other tasks do not cut into it */
		UB	ln[480];
		char	tp[160];
		UINT	pa = knl_lx_trace_paths(nr);
		INT	k, n;

		n = tm_sprintf(ln, (UB *)"lxt: %d.%d %ld(%lx,%lx,%lx,%lx) = %ld", (INT)lp->pid, (INT)me->tskid, (long)nr,
			       (long)KNL_SVC_ARG(frame, 0), (long)KNL_SVC_ARG(frame, 1), (long)KNL_SVC_ARG(frame, 2),
			       (long)KNL_SVC_ARG(frame, 3), (long)ret);
		for ( k = 0; k < 4 && n < 300; k++ ) {
			if ( ( pa & ( 1U << k ) ) != 0 && knl_lx_cstr(tp, KNL_SVC_ARG(frame, k), (INT)sizeof(tp) - 1) >= 0 ) {
				n += tm_sprintf(ln + n, (UB *)" \"%s\"", tp);
			}
		}
		tm_printf((UB *)"%s\n", ln);
	}
#endif
	if ( nr < LX_STAT_NR ) {
		__atomic_add_fetch(&stat_n[nr], 1, __ATOMIC_RELAXED);
		__atomic_add_fetch(&stat_ns[nr], t1 - t0, __ATOMIC_RELAXED);
	}
	/*
	 * A thread whose process is to end does not go back to the program,
	 * after a call of any kind: it ends there, as a thread does on Linux
	 * at its next look for a fatal signal (knl_prc_call_leave, design 5.5)
	 */
	if ( inside || knl_prc_kfaults > 0 || knl_prc_ending() ) {
		knl_prc_call_leave(inside);
	}

    out:
#if DLOG_ON(LX)
	if ( knl_lx_thr[me->tskid - 1] != NULL ) {
		knl_lx_thr[me->tskid - 1]->dbg_in = 0;
	}
#endif
	__atomic_fetch_sub(&lp->inside, 1, __ATOMIC_RELAXED);
	/*
	 * execve made the process a TessronOS one (knl_prc_exec_lx): its
	 * Linux part goes once nothing of this call uses it, and its next
	 * call goes to the TessronOS tables. The task keeps no Linux
	 * registers from here on.
	 */
	if ( lp->exec_native && lp == knl_lx_prc[prc] ) {
		knl_lx_prc_end(prc);
		(void)knl_tsk_set_lx(me->tskid, FALSE);
		me->svcdepth--;
		disint();
		return (UBINT)ret;
	}
	/*
	 * As the call returns, a caught signal is handed over and a stopped
	 * process waits (design 5.10.7); not to a vfork child before its
	 * execve (design 5.10.5)
	 */
	if ( lp == knl_lx_prc[prc] ) {
		ret = (BINT)knl_lx_sig_deliver(frame, lp, ret, e != NULL && ( e->flags & LXS_NORESTART ) == 0, FALSE);
	}
	me->svcdepth--;
	disint();
	return (UBINT)ret;
}

EXPORT void knl_lx_tell( ID pid )
{
	LXPRC	*lp = ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;

	if ( lp == NULL ) {
		DLOG(LX, (UB *)"lx: pid %d: not a Linux process now\n", pid);
		return;
	}
	DLOG(LX, (UB *)"lx: pid %d: %s call %d, %d calls made\n", pid,
		  ( lp->inside > 0 ) ? "in" : "after", (INT)lp->last_nr, (INT)lp->ncalls);
#if DLOG_ON(LX)
	{
		/* each thread: its task's state and wait, and its own last call; read unlocked, for a hang only */
		LXTHR	*t;
		T_RTSK	rt;
		T_RMTX	rm;

		if ( tk_ref_mtx(lp->mtx, &rm) == E_OK ) {
			DLOG(LX, (UB *)"lx: pid %d: mtx %d held by task %d, %d waiting\n",
			     pid, lp->mtx, rm.htsk, rm.wtsk);
		}
		for ( t = lp->thr; t != NULL; t = t->next ) {
			if ( t->tskid <= 0 || tk_ref_tsk(t->tskid, &rt) != E_OK ) {
				DLOG(LX, (UB *)"lx:   tid %d task %d: no task\n", t->tid, t->tskid);
				continue;
			}
			DLOG(LX, (UB *)"lx:   tid %d task %d: stat 0x%x wait 0x%x wid %d pri %d, %s call %d\n",
			     t->tid, t->tskid, rt.tskstat, rt.tskwait, rt.wid, rt.tskpri,
			     t->dbg_in ? "in" : "after", (INT)t->dbg_nr);
			if ( ( rt.tskwait & TTW_MTX ) != 0 && tk_ref_mtx(rt.wid, &rm) == E_OK ) {
				DLOG(LX, (UB *)"lx:     its mutex %d held by task %d\n", rt.wid, rm.htsk);
			}
		}
	}
#endif
}

/* ---------------------------------------------------------------- start and end */

/*
 * The Linux part of a process being made, from cre_prc before its main
 * task first runs: the descriptors it was handed (fds, the file layer's
 * of the new process) become its 0, 1, 2 ..., and the stack is laid out
 * as Linux lays it out. *p_sp is where the stack pointer starts.
 */
EXPORT ER knl_lx_prc_setup( ID pid, void *space, UD ustack_top, UD *p_sp,
			    CONST void *arg, SZ argsz, CONST INT *fds, INT nfd, CONST LXIMG *im )
{
	LXPRC	*lp;
	LXTHR	*t;
	T_CMTX	cm;
	INT	i;
	ER	er;
	CONST LXEXEC *ex;

	if ( pid <= 0 || pid >= CNF_PID_MAX || nfd > LX_FD_MAX ) {
		return E_PAR;
	}
	er = knl_lx_stack(pid, space, ustack_top, p_sp, arg, argsz, im);
	if ( er < E_OK ) {
		return er;
	}
	lp = (LXPRC *)Kmalloc(sizeof(LXPRC));
	if ( lp == NULL ) {
		return E_NOMEM;
	}
	knl_memset(lp, 0, sizeof(*lp));
	(void)ts_get_mono(&lp->st_t0);
	knl_dev_rd_get(lp->st_dev0);
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	lp->mtx = tk_cre_mtx(&cm);
	if ( lp->mtx <= 0 ) {
		Kfree(lp);
		return E_LIMIT;
	}
	knl_lx_name_init();
	knl_lx_view_init();
	lp->pid = pid;
	lp->fspid = pid;
	ex = lx_exec[knl_ctxtsk->tskid - 1];
	lp->cwdh = -1;
	for ( i = 0; i < nfd; i++ ) {
		INT	no = ( ex != NULL && i < ex->n ) ? ex->fdno[i] : i;

		if ( ex != NULL && i == ex->cwdat ) {
			lp->cwdh = fds[i];		/* the working directory handed on */
			continue;
		}
		if ( fds[i] >= 0 && no >= 0 && no < LX_FD_MAX ) {
			lp->fd[no].kind = LXF_FS;
			lp->fd[no].h = fds[i];
		}
	}
	if ( ex != NULL && ex->from != NULL ) {
		knl_lx_fd_objs(lp, ex->from, TRUE);	/* the objects execve hands on */
	}
	lp->brk_start = lp->brk_cur = (UBINT)im->brk;
	t = knl_lx_thr_new(lp, pid, NULL);	/* its first thread, taken by its task as it first calls */
	if ( t == NULL ) {
		tk_del_mtx(lp->mtx);
		Kfree(lp);
		return E_NOMEM;
	}
	knl_lx_sig_init(lp, t);
	lp->umask = ( ex != NULL ) ? ( ex->umask & 0777 ) : 022;
	lp->tty_start = ( ex != NULL ) ? ex->tty : 0;
	knl_lx_args_set(lp, arg, argsz);
	for ( i = 0; i < LX_NMAP; i++ ) {
		lp->map[i] = im->map[i];	/* its image's files, the process's from here */
	}
	__atomic_store_n(&knl_lx_prc[pid], lp, __ATOMIC_RELEASE);
	return E_OK;
}

/* execve in the same process: the new image's maps lp's, the old ones let go */
EXPORT void knl_lx_img_take( ID pid, LXIMG *im )
{
	LXPRC	*lp = ( pid > 0 && pid < CNF_PID_MAX ) ? knl_lx_prc[pid] : NULL;
	LXMAP	*old;
	INT	i;

	for ( i = 0; i < LX_NMAP; i++ ) {
		if ( lp == NULL ) {
			knl_lx_map_drop(im->map[i]);
		} else {
			old = lp->map[i];
			lp->map[i] = im->map[i];
			knl_lx_map_drop(old);
		}
		im->map[i] = NULL;
	}
}

/*
 * The Linux part of a child of fork, before its main task runs: its
 * descriptor table from the caller's -- the descriptors of the file
 * layer it was given (fds, its own) at the numbers knl_lx_exec_by
 * says, FD_CLOEXEC as the caller has them --, the end of the image and
 * the working directory. E_NOMEM, E_LIMIT.
 */
EXPORT ER knl_lx_prc_fork( ID pid, CONST INT *fds, INT nfd )
{
	LXPRC	*lp, *from = knl_lx_me();
	CONST LXEXEC *ex = lx_exec[knl_ctxtsk->tskid - 1];
	T_CMTX	cm;
	INT	i, no;

	if ( pid <= 0 || pid >= CNF_PID_MAX || from == NULL || ex == NULL ) {
		return E_PAR;
	}
	lp = (LXPRC *)Kmalloc(sizeof(LXPRC));
	if ( lp == NULL ) {
		return E_NOMEM;
	}
	knl_memset(lp, 0, sizeof(*lp));
	(void)ts_get_mono(&lp->st_t0);
	knl_dev_rd_get(lp->st_dev0);
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	lp->mtx = tk_cre_mtx(&cm);
	if ( lp->mtx <= 0 ) {
		Kfree(lp);
		return E_LIMIT;
	}
	lp->pid = pid;
	lp->fspid = pid;
	lp->cwdh = ( ex->cwdat >= 0 && ex->cwdat < nfd ) ? fds[ex->cwdat] : -1;
	for ( i = 0; i < nfd && i < ex->n; i++ ) {
		no = ex->fdno[i];
		if ( fds[i] < 0 || no < 0 || no >= LX_FD_MAX ) continue;
		lp->fd[no].kind = LXF_FS;
		lp->fd[no].h = fds[i];
		lp->fd[no].cloexec = from->fd[no].cloexec;
	}
	lp->brk_start = from->brk_start;
	lp->brk_cur = from->brk_cur;
	lp->umask = from->umask;
	{
		/* the image is the child's too: its pages not read yet are read from the same files */
		ID	me = ts_get_pid();
		LXPRC	*own = ( me > 0 && me < CNF_PID_MAX ) ? knl_lx_prc[me] : NULL;

		for ( i = 0; own != NULL && i < LX_NMAP; i++ ) {
			lp->map[i] = own->map[i];
			knl_lx_map_hold(lp->map[i]);
		}
	}
	knl_lx_sig_fork(lp, from);
	/* its MAP_SHARED segments: the child's too, mapped once the parent is back (lx_shm.c) */
	if ( knl_lx_shm_fork(ts_get_pid(), pid) < E_OK
	  || knl_lx_thr_new(lp, pid, knl_lx_thr[knl_ctxtsk->tskid - 1]) == NULL ) {	/* the caller's mask */
		knl_lx_shm_end(pid);
		for ( i = 0; i < LX_NMAP; i++ ) knl_lx_map_drop(lp->map[i]);
		tk_del_mtx(lp->mtx);
		Kfree(lp);
		return E_NOMEM;
	}
	knl_lx_fd_objs(lp, from, FALSE);	/* eventfd, timerfd, epoll: held again */
	knl_lx_args_copy(lp, from);
	__atomic_store_n(&knl_lx_prc[pid], lp, __ATOMIC_RELEASE);
	return E_OK;
}

/*
 * What a Linux process holds of its own, as it ends (prc_close_all):
 * its descriptors of this layer's objects let go -- the last of a
 * socket's closes it, and its peer reads the end --, the entries of a
 * directory read and not yet given. Its descriptors of the file layer
 * are closed by the file layer's own end of the process, which follows.
 */
EXPORT void knl_lx_prc_end( ID pid )
{
	LXPRC	*lp;
	INT	i;

	if ( pid <= 0 || pid >= CNF_PID_MAX ) {
		return;
	}
	if ( knl_lx_view_mtx > 0 ) tk_loc_mtx(knl_lx_view_mtx, TMO_FEVR);	/* proc reads it no more */
	lp = __atomic_exchange_n(&knl_lx_prc[pid], NULL, __ATOMIC_ACQ_REL);
	if ( knl_lx_view_mtx > 0 ) tk_unl_mtx(knl_lx_view_mtx);
	knl_lx_shm_end(pid);			/* its MAP_SHARED segments written back and let go of */
	if ( lp == NULL ) {
		return;
	}
	knl_lx_args_free(lp);
	{
		UD	now = 0;

		(void)ts_get_mono(&now);
		if ( lp->ncalls >= LX_STAT_CALLS || ( lp->st_t0 != 0 && now - lp->st_t0 >= (UD)LX_STAT_MS * 1000000 ) ) {
			stat_tell(pid, lp, now);
		}
	}
	knl_lx_vfork_orphans(lp);
	knl_lx_futex_end(pid);			/* its tasks were made dormant, some in a futex's wait */
	if ( lp->mtx > 0 ) {
		knl_lx_thr_free_all(lp);
		tk_del_mtx(lp->mtx);
	}
	for ( i = 0; i < LX_FD_MAX; i++ ) {	/* no thread of it is left to use them */
		if ( lp->fd[i].pend != NULL ) Kfree(lp->fd[i].pend);
		if ( lp->fd[i].kind == LXF_OBJ && lp->fd[i].obj != NULL ) knl_lx_obj_drop(lp->fd[i].obj);
		lp->fd[i].kind = LXF_NONE;
		lp->fd[i].pend = NULL;
		lp->fd[i].obj = NULL;
	}
	for ( i = 0; i < LX_NMAP; i++ ) {
		knl_lx_map_drop(lp->map[i]);
	}
	Kfree(lp);
}
