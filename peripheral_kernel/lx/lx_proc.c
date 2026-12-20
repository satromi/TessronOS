/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_proc.c
 *	Linux processes: clone, vfork, execve, wait4 and the calls of the
 *	group and the session (design 5.10.5).
 *
 *	A child of clone(CLONE_VM | CLONE_VFORK) -- vfork, and posix_spawn
 *	of the C library -- shares its parent's memory until it calls execve
 *	or _exit, and the parent waits until then. It runs here as a task of
 *	its parent's process (its space is the parent's), with a descriptor
 *	table of its own (knl_lx_task), and a process number fixed at clone
 *	(knl_prc_reserve). Its execve starts the program into that number:
 *	the descriptors without FD_CLOEXEC at their numbers, its working
 *	directory, and the group and session it asked for. A failed execve
 *	returns to the child, which goes on as it was; _exit before execve
 *	ends the number as any process's end, for wait4.
 */

#include "lx/lx.h"
#include "cpu_task.h"
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/psx.h>

/* clone's flags */
#define LX_CSIGNAL		0x000000ffUL
#define LX_CLONE_VM		0x00000100UL
#define LX_CLONE_FS		0x00000200UL
#define LX_CLONE_FILES		0x00000400UL
#define LX_CLONE_SIGHAND	0x00000800UL
#define LX_CLONE_VFORK		0x00004000UL
#define LX_CLONE_PARENT		0x00008000UL
#define LX_CLONE_THREAD		0x00010000UL
#define LX_CLONE_SETTLS		0x00080000UL
#define LX_CLONE_PARENT_SETTID	0x00100000UL
#define LX_CLONE_CHILD_CLEARTID	0x00200000UL
#define LX_CLONE_DETACHED	0x00400000UL
#define LX_CLONE_CHILD_SETTID	0x01000000UL

/* What a vfork child may ask for besides: the rest is not of a vfork child here */
#define LX_VFORK_OK	( LX_CSIGNAL | LX_CLONE_VM | LX_CLONE_VFORK | LX_CLONE_SETTLS \
			| LX_CLONE_PARENT_SETTID | LX_CLONE_CHILD_SETTID | LX_CLONE_CHILD_CLEARTID \
			| LX_CLONE_DETACHED )

/* How many #! interpreters execve follows, as Linux (BINPRM_MAX_RECURSION) */
#define LX_SHEBANG_MAX	4
#define LX_SHEBANG_LEN	256

/* ---------------------------------------------------------------- vfork */

/* The vfork child goes: its parent's process no longer has it, the parent goes on */
LOCAL void vfork_done( LXPRC *lp )
{
	ID	sem = lp->vsem;

	knl_lx_task[lp->vtsk - 1] = NULL;
	knl_lx_thr[lp->vtsk - 1] = NULL;	/* its thread goes with lp (lxprc_free) */
	(void)tk_sig_sem(sem, 1);	/* lp is the parent's from here */
}

LOCAL void lxprc_free( LXPRC *lp )
{
	if ( lp->mtx > 0 ) knl_lx_thr_free_all(lp);
	if ( lp->vsem > 0 ) tk_del_sem(lp->vsem);
	if ( lp->mtx > 0 ) tk_del_mtx(lp->mtx);
	Kfree(lp);
}

EXPORT void knl_lx_vexit( LXPRC *lp, INT code )
{
	knl_lx_fd_drop(lp);
	knl_prc_reserved_end(lp->pid, code);
	vfork_done(lp);
	tk_exd_tsk();			/* no return */
}

/*
 * The parent's process ends with vfork children of its own still before
 * execve: their tasks went with it (prc_finish), their numbers end as
 * if killed, their tables go. Their descriptors are the file layer's of
 * the parent's process, which closes them all as it ends.
 */
EXPORT void knl_lx_vfork_orphans( LXPRC *parent )
{
	LXPRC	*c;
	INT	i;

	for ( i = 0; i < NUM_TSKID; i++ ) {
		c = knl_lx_task[i];
		if ( c == NULL || c->vparent != parent ) continue;
		knl_lx_task[i] = NULL;
		knl_prc_reserved_end(c->pid, TS_ABORT_TERM);
		lxprc_free(c);
	}
}

/*
 * clone(CLONE_VM | CLONE_VFORK): the child a task of this process that
 * starts where this call returns, with 0 in the register of the value,
 * on the stack it is given (the caller's when none: the caller waits,
 * as Linux's vfork), with the thread pointer CLONE_SETTLS gives or the
 * caller's. The caller waits until the child has called execve or
 * _exit, and is answered the child's number.
 */
LOCAL BINT vfork_child( UD flags, UD newsp, UD ptid, UD tls, UD ctid )
{
	LXPRC	*me = knl_lx_me(), *c;
	LXTHR	*cth;
	T_EXCFRAME *f = knl_lx_frame();
	T_CTSK	ct;
	T_CSEM	cs;
	T_CMTX	cm;
	T_RTSK	rt;
	ID	pid, tid;
	BINT	r;
	INT	v;

	if ( me == NULL || f == NULL ) {
		return -LX_EINVAL;
	}
	if ( me->vtsk != 0 ) {
		return -LX_EAGAIN;		/* a vfork child's own vfork: its parent is not a process here */
	}
	pid = knl_prc_reserve();
	if ( pid < E_OK ) {
		return ( pid == E_NOMEM ) ? -LX_ENOMEM : -LX_EAGAIN;
	}
	c = (LXPRC *)Kmalloc(sizeof(LXPRC));
	if ( c == NULL ) {
		knl_prc_reserved_end(pid, TS_ABORT_TERM);
		return -LX_ENOMEM;
	}
	knl_memset(c, 0, sizeof(*c));
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	c->mtx = tk_cre_mtx(&cm);
	cs.exinf = NULL;
	cs.sematr = TA_TFIFO | TA_FIRST;
	cs.isemcnt = 0;
	cs.maxsem = 1;
	c->vsem = tk_cre_sem(&cs);
	if ( c->mtx <= 0 || c->vsem <= 0 ) {
		r = -LX_EAGAIN;
		goto err0;
	}
	c->pid = pid;
	c->fspid = me->fspid;
	c->vparent = me;
	c->brk_start = me->brk_start;
	c->brk_cur = me->brk_cur;
	knl_lx_sig_fork(c, me);			/* its own table until execve: its process stays the parent's */
	cth = knl_lx_thr_new(c, pid, knl_lx_thr_me());	/* its thread: the caller's mask, its number the child's */
	if ( cth == NULL ) {
		r = -LX_ENOMEM;
		goto err0;
	}
	r = knl_lx_fd_copy(c, me);
	if ( r < 0 ) {
		goto err0;
	}

	(void)tk_ref_tsk(TSK_SELF, &rt);
	knl_memset(&ct, 0, sizeof(ct));
	ct.exinf = NULL;
	ct.tskatr = TA_HLNG | TA_RNG3;
	ct.task = (FP)(UBINT)knl_lx_frame_sp(f);	/* where it starts is its frame's (knl_tsk_set_uframe) */
	ct.itskpri = rt.tskbpri;
	ct.stksz = PAGE_SIZE;			/* the stack it runs on is the one it is given */
	tid = knl_prc_cre_tsk(&ct);
	if ( tid <= 0 ) {
		r = ( tid == E_NOMEM ) ? -LX_ENOMEM : -LX_EAGAIN;
		goto err1;
	}
	if ( knl_tsk_set_uframe(tid, f, 0, ( newsp != 0 ) ? newsp : knl_lx_frame_sp(f),
				( ( flags & LX_CLONE_SETTLS ) != 0 ) ? tls : knl_lx_frame_tls(f)) < E_OK ) {
		r = -LX_EAGAIN;
		goto err2;
	}
	v = (INT)pid;
	if ( ( flags & LX_CLONE_PARENT_SETTID ) != 0 && !knl_lx_cpout(ptid, &v, sizeof(v)) ) {
		r = -LX_EFAULT;
		goto err2;
	}
	if ( ( flags & LX_CLONE_CHILD_SETTID ) != 0 && !knl_lx_cpout(ctid, &v, sizeof(v)) ) {
		r = -LX_EFAULT;			/* the same memory: the child's is the parent's */
		goto err2;
	}
	c->vtsk = tid;
	knl_lx_task[tid - 1] = c;
	cth->tskid = tid;
	knl_lx_thr[tid - 1] = cth;
	if ( tk_sta_tsk(tid, 0) < E_OK ) {
		knl_lx_task[tid - 1] = NULL;
		knl_lx_thr[tid - 1] = NULL;
		r = -LX_EAGAIN;
		goto err2;
	}

	/*
	 * Until the child has let go of the memory. Signals to this process
	 * meanwhile wait, and are handed over as the call returns; one that
	 * ends the process ends it here, the child with it.
	 */
	(void)tk_wai_sem(c->vsem, 1, TMO_FEVR);
	lxprc_free(c);
	return (BINT)pid;

    err2:
	(void)tk_del_tsk(tid);
    err1:
	knl_lx_fd_drop(c);
    err0:
	lxprc_free(c);
	knl_prc_reserved_end(pid, TS_ABORT_TERM);
	return r;
}

/* The arguments as arm64 and most others have them: flags, stack, ptid, tls, ctid */
EXPORT BINT lx_clone( UD flags, UD newsp, UD ptid, UD tls, UD ctid, UD a5 )
{
	if ( ( flags & LX_CLONE_THREAD ) != 0 ) {
		return knl_lx_clone_thread(flags, newsp, ptid, tls, ctid);	/* design 5.10.8 */
	}
	if ( ( flags & ( LX_CLONE_VM | LX_CLONE_VFORK ) ) == ( LX_CLONE_VM | LX_CLONE_VFORK ) ) {
		if ( ( flags & ~LX_VFORK_OK ) != 0 ) {
			return -LX_EINVAL;
		}
		return vfork_child(flags, newsp, ptid, tls, ctid);
	}
	if ( ( flags & ( LX_CLONE_VM | LX_CLONE_SIGHAND | LX_CLONE_FILES | LX_CLONE_FS | LX_CLONE_PARENT ) ) == 0 ) {
		return lx_fork(0, 0, 0, 0, 0, 0);
	}
	return -LX_EINVAL;
}

EXPORT BINT lx_vfork( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return vfork_child(LX_CLONE_VM | LX_CLONE_VFORK | 17, 0, 0, 0, 0);
}

/*
 * The working directory handed on with the descriptors fds (n of them,
 * room for one more): its descriptor put after them, where it is
 * returned; -1 for "/", when none is put.
 */
LOCAL INT cwd_give( LXPRC *lp, INT *fds, INT *p_n )
{
	INT	h, at = -1;

	tk_loc_mtx(lp->mtx, TMO_FEVR);
	h = lp->cwdh;
	tk_unl_mtx(lp->mtx);
	if ( h >= 0 ) {
		at = *p_n;
		fds[(*p_n)++] = h;
	}
	return at;
}

/*
 * A copy of the process (design 5.10.6): its space copied on write,
 * every descriptor at its number, the child starting where this call
 * returns with 0. A vfork child before its execve forks too, as a
 * daemon's start does (BusyBox's timeout): the copy is of the memory it
 * runs on, its parent's, with its own descriptors, and the new process
 * is its child.
 */
EXPORT BINT lx_fork( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	T_EXCFRAME *f = knl_lx_frame();
	INT	*fds, n;
	LXEXEC	ex;
	ID	pid;

	if ( lp == NULL || f == NULL ) {
		return -LX_EINVAL;
	}
	fds = (INT *)Kmalloc(sizeof(INT) * TS_SPN_FD_MAX * 2);
	if ( fds == NULL ) {
		return -LX_ENOMEM;
	}
	n = knl_lx_fd_exec(lp, fds, fds + TS_SPN_FD_MAX, TS_SPN_FD_MAX - 1, TRUE);
	if ( n < 0 ) {
		Kfree(fds);
		return n;
	}
	ex.fdno = fds + TS_SPN_FD_MAX;
	ex.n = n;
	ex.cwdat = cwd_give(lp, fds, &n);
	ex.umask = lp->umask;
	ex.from = NULL;			/* the objects: knl_lx_prc_fork */
	ex.tty = 0;
	knl_lx_exec_by(&ex);
	pid = knl_prc_fork(f, knl_lx_frame_sp(f), knl_lx_frame_tls(f), fds, n, ( lp->vtsk != 0 ) ? lp->pid : 0);
	knl_lx_exec_by(NULL);
	Kfree(fds);
	if ( pid < 0 ) {
		return ( pid == E_NOMEM ) ? -LX_ENOMEM : ( pid == E_NOSPT ) ? -LX_ENOSYS : -LX_EAGAIN;
	}
	knl_lx_shm_fork_map(pid);		/* its MAP_SHARED segments, unless it touched them first */
	return pid;
}

/* ---------------------------------------------------------------- the start-up argument in the other form */

/*
 * The form of the POSIX layer's spawn (lib/libposix/psx_spawn.c,
 * psx_start.c): a magic, these numbers, the POSIX number of each
 * descriptor handed over, then argv, the environment and the working
 * directory, each ended by a 0 byte.
 */
#define PSX_MAGIC_LEN	8
LOCAL CONST UB psx_magic[PSX_MAGIC_LEN] = { 0, 'T', 'S', 'P', 'X', '1', 0, 0 };

typedef struct {
	UW	size;
	UW	argc;
	UW	envc;
	UW	nfd;
	UW	umask;
	UW	flags;
	UW	fdmap;
	UW	strs;
} PSXARG;

#define PSX_AF_TCSETPGRP 0x0001		/* its group the terminal's foreground first */
#define PSX_AF_SETCTTY	0x0002		/* a session leader: its descriptor 0 its terminal */
#define PSX_FDM_NUM	0x0000ffff
#define PSX_FDM_CONS	0x00030000	/* the console of the debug monitor: no descriptor */

/* What the POSIX layer starts a program with when the argument is not its form */
LOCAL CONST char *CONST psx_env0[] = {
	"PATH=/bin", "HOME=/home", "LANG=ja_JP.UTF-8", "LC_CTYPE=ja_JP.UTF-8",
	"TERM=vt100", "SHELL=/bin/tsh", NULL
};

typedef struct {
	UB	*b;
	SZ	n, max;
} SBUF;

LOCAL BOOL sb_put( SBUF *s, CONST void *p, SZ n )
{
	if ( s->n + n > s->max ) {
		return FALSE;
	}
	knl_memcpy(s->b + s->n, p, n);
	s->n += n;
	return TRUE;
}

LOCAL BOOL sb_str( SBUF *s, CONST char *p, SZ n )
{
	return (BOOL)( sb_put(s, p, n) && sb_put(s, "", 1) );
}

LOCAL SZ str_len( CONST char *p, SZ max )
{
	SZ	n = 0;

	while ( n < max && p[n] != '\0' ) n++;
	return n;
}

/*
 * TZ=, the system's zone as POSIX writes it (design 5.10.15), for a
 * program not given one: musl then tells the local time as the zone
 * is, the summer time too. FALSE when it does not fit.
 */
#define LX_TZ_MAX	64
IMPORT INT knl_dt_posix_tz( char *buf, INT max );	/* sysman/datetime.c */

LOCAL BOOL sb_tz( SBUF *s )
{
	char	t[3 + LX_TZ_MAX];
	INT	n;

	knl_memcpy(t, "TZ=", 3);
	n = knl_dt_posix_tz(t + 3, LX_TZ_MAX);
	if ( n >= LX_TZ_MAX ) return TRUE;	/* longer than any zone's: none given */
	return sb_str(s, t, (SZ)( 3 + n ));
}

LOCAL BOOL psx_form( CONST UB *a )
{
	INT	i;

	for ( i = 0; i < PSX_MAGIC_LEN; i++ ) {
		if ( a[i] != psx_magic[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL void spn_init( LXSPN *o )
{
	knl_memset(o, 0, sizeof(*o));
	o->cwdh = -1;
	o->ex.cwdat = -1;
	o->ex.fdno = o->fdno;
}

EXPORT void knl_lx_spn_done( LXSPN *o )
{
	if ( o->arg != NULL ) {
		Kfree(o->arg);
		o->arg = NULL;
	}
	if ( o->cwdh >= 0 ) {
		(void)fs_close(o->cwdh);
		o->cwdh = -1;
	}
}

/*
 * A TessronOS caller's argument for a Linux program (design 5.10.2):
 * T_LXARG with argv and the environment as they are; each descriptor
 * handed over at the POSIX number the map gives it, the debug
 * monitor's console, which is no descriptor, left out; the working
 * directory opened as the caller, handed over after them (cwdat); the
 * umask, and what the program was to do to its terminal, done by its
 * first call (LX_TTY_*). An argument of another form (a line of words,
 * a link's 固有データ) is the program's name and the words, a space
 * apart, with the environment the POSIX layer starts with then. TZ is
 * put in from the system's zone when the environment has none.
 */
EXPORT ER knl_lx_spn_to_lx( CONST T_SPAWN *sp, CONST void *arg, SZ argsz, CONST char *name, LXSPN *o )
{
	CONST UB	*a = (CONST UB *)arg;
	CONST PSXARG	*h = NULL;
	CONST UW	*map = NULL;
	CONST char	*s, *end, *cwd = NULL;
	T_LXARG		lh;
	SBUF		b;
	INT		i, nfd = ( sp != NULL ) ? sp->nfd : 0;
	SZ		n;
	BOOL		tz = FALSE;

	spn_init(o);
	if ( nfd < 0 || nfd > TS_SPN_FD_MAX || ( nfd > 0 && sp->fds == NULL ) ) {
		return E_PAR;
	}
	o->arg = (UB *)Kmalloc(TS_SPN_ARG_MAX);
	if ( o->arg == NULL ) {
		return E_NOMEM;
	}
	b.b = o->arg;
	b.n = sizeof(T_LXARG);
	b.max = TS_SPN_ARG_MAX;
	lh.argc = lh.envc = 0;
	o->ex.umask = 022;

	if ( a != NULL && argsz >= (SZ)( PSX_MAGIC_LEN + sizeof(PSXARG) )
	  && psx_form(a) ) {
		h = (CONST PSXARG *)( a + PSX_MAGIC_LEN );
		if ( h->size > (UW)argsz || h->strs > h->size || h->fdmap > h->size
		  || h->nfd > TS_SPN_FD_MAX || h->fdmap + h->nfd * sizeof(UW) > h->size
		  || ( h->fdmap & 3 ) != 0 ) {
			knl_lx_spn_done(o);
			return E_PAR;
		}
		map = (CONST UW *)( a + h->fdmap );
		s = (CONST char *)a + h->strs;
		end = (CONST char *)a + h->size;
		for ( i = 0; i < (INT)( h->argc + h->envc ) && s < end; i++ ) {
			n = str_len(s, end - s);
			if ( !sb_str(&b, s, n) ) goto big;
			if ( i < (INT)h->argc ) {
				lh.argc++;
			} else {
				lh.envc++;
				if ( n >= 3 && s[0] == 'T' && s[1] == 'Z' && s[2] == '=' ) tz = TRUE;
			}
			s += n + 1;
		}
		if ( !tz ) {
			if ( !sb_tz(&b) ) goto big;
			lh.envc++;
		}
		if ( s < end && s[0] == '/' ) {
			cwd = s;
		}
		o->ex.umask = h->umask & 0777;
		if ( ( h->flags & PSX_AF_TCSETPGRP ) != 0 ) o->ex.tty |= LX_TTY_FG;
		if ( ( h->flags & PSX_AF_SETCTTY ) != 0 ) o->ex.tty |= LX_TTY_SCTTY;
	} else {
		if ( !sb_str(&b, name, str_len(name, FS_PATH_MAX)) ) goto big;
		lh.argc = 1;
		if ( a != NULL && argsz > 0 && argsz != (SZ)sizeof(TS_UUID) && a[0] != 0 ) {
			s = (CONST char *)a;
			end = s + str_len(s, argsz);
			while ( s < end ) {
				while ( s < end && *s == ' ' ) s++;
				for ( n = 0; s + n < end && s[n] != ' '; n++ ) ;
				if ( n > 0 ) {
					if ( !sb_str(&b, s, n) ) goto big;
					lh.argc++;
				}
				s += n;
			}
		}
		for ( i = 0; psx_env0[i] != NULL; i++ ) {
			if ( !sb_str(&b, psx_env0[i], str_len(psx_env0[i], 256)) ) goto big;
			lh.envc++;
		}
		if ( !sb_tz(&b) ) goto big;
		lh.envc++;
	}
	knl_memcpy(o->arg, &lh, sizeof(lh));
	o->argsz = b.n;

	for ( i = 0; i < nfd; i++ ) {
		UW	m = ( map != NULL && i < (INT)h->nfd ) ? map[i] : (UW)i;

		if ( ( m & PSX_FDM_CONS ) != 0 ) continue;
		o->fds[o->nfd] = sp->fds[i];
		o->fdno[o->nfd] = (INT)( m & PSX_FDM_NUM );
		o->nfd++;
	}
	o->ex.n = o->nfd;
	if ( cwd != NULL ) {
		o->cwdpid = ts_get_pid();
		o->cwdh = knl_fs_open_as(cwd, O_RDONLY | O_DIRECTORY, o->cwdpid);
		if ( o->cwdh >= 0 && fs_fsearch(o->cwdh) < EX_OK ) {
			(void)fs_close(o->cwdh);	/* not one to look names up in (no x): "/" as below */
			o->cwdh = -1;
		}
		if ( o->cwdh >= 0 ) {
			o->ex.cwdat = o->nfd;
			o->fds[o->nfd++] = o->cwdh;
		} else {
			o->cwdh = -1;		/* gone meanwhile: it starts at "/" */
		}
	}
	return E_OK;

    big:
	knl_lx_spn_done(o);
	return E_LIMIT;
}

/*
 * A Linux caller's argument (T_LXARG) for a TessronOS program, in the
 * POSIX layer's form: argv and the environment as they are, each
 * descriptor at the number ex gives it (knl_lx_exec_by), the working
 * directory handed over at cwdat named by its path as it is now, and
 * the umask. The descriptor of the working directory is not handed
 * over: the program's working directory is a path.
 */
EXPORT ER knl_lx_spn_to_psx( CONST T_SPAWN *sp, CONST void *arg, SZ argsz, CONST LXEXEC *ex, LXSPN *o )
{
	CONST UB	*a = (CONST UB *)arg;
	T_LXARG		lh;
	PSXARG		h;
	SBUF		b;
	CONST char	*s, *end;
	char		*cwd;
	INT		i, nfd = ( sp != NULL ) ? sp->nfd : 0;
	SZ		n;
	UW		k;

	spn_init(o);
	if ( a == NULL || argsz < (SZ)sizeof(T_LXARG) || nfd < 0 || nfd > TS_SPN_FD_MAX + 1
	  || ( nfd > 0 && sp->fds == NULL ) ) {
		return E_PAR;
	}
	knl_memcpy(&lh, a, sizeof(lh));
	o->arg = (UB *)Kmalloc(TS_SPN_ARG_MAX + FS_PATH_MAX);
	if ( o->arg == NULL ) {
		return E_NOMEM;
	}
	cwd = (char *)o->arg + TS_SPN_ARG_MAX;
	cwd[0] = '/';
	cwd[1] = '\0';
	for ( i = 0; i < nfd; i++ ) {
		if ( ex != NULL && i == ex->cwdat ) {
			if ( fs_fdpath(sp->fds[i], cwd, FS_PATH_MAX) < E_OK || cwd[0] != '/' ) {
				cwd[0] = '/';
				cwd[1] = '\0';
			}
			continue;
		}
		if ( o->nfd == TS_SPN_FD_MAX ) {
			knl_lx_spn_done(o);
			return E_LIMIT;
		}
		o->fds[o->nfd] = sp->fds[i];
		o->fdno[o->nfd] = ( ex != NULL && i < ex->n ) ? ex->fdno[i] : i;
		o->nfd++;
	}

	knl_memset(&h, 0, sizeof(h));
	h.nfd = (UW)o->nfd;
	h.umask = ( ex != NULL ) ? ( ex->umask & 0777 ) : 022;
	h.fdmap = PSX_MAGIC_LEN + sizeof(PSXARG);
	h.strs = h.fdmap + (UW)( sizeof(UW) * (SZ)o->nfd );
	b.b = o->arg;
	b.n = h.strs;
	b.max = TS_SPN_ARG_MAX;
	if ( b.n > b.max ) goto big;
	for ( i = 0; i < o->nfd; i++ ) {
		k = (UW)o->fdno[i];
		knl_memcpy(o->arg + h.fdmap + sizeof(UW) * (SZ)i, &k, sizeof(UW));
	}
	s = (CONST char *)a + sizeof(T_LXARG);
	end = (CONST char *)a + argsz;
	for ( k = 0; k < lh.argc + lh.envc && s < end; k++ ) {
		n = str_len(s, end - s);
		if ( !sb_str(&b, s, n) ) goto big;
		if ( k < lh.argc ) h.argc++; else h.envc++;
		s += n + 1;
	}
	if ( !sb_str(&b, cwd, str_len(cwd, FS_PATH_MAX)) ) goto big;
	h.size = (UW)b.n;
	knl_memcpy(o->arg, psx_magic, PSX_MAGIC_LEN);
	knl_memcpy(o->arg + PSX_MAGIC_LEN, &h, sizeof(h));
	o->argsz = b.n;
	o->ex.umask = h.umask;
	return E_OK;

    big:
	knl_lx_spn_done(o);
	return E_LIMIT;
}

/* ---------------------------------------------------------------- execve */

typedef struct {
	UB	*buf;			/* T_LXARG, then the strings */
	SZ	len, max;
	UW	argc, envc;
} ARGS;

LOCAL BINT args_put( ARGS *a, CONST char *s )
{
	SZ	n = 0;

	while ( s[n] != '\0' ) n++;
	if ( a->len + n + 1 > a->max ) {
		return -LX_E2BIG;
	}
	knl_memcpy(a->buf + a->len, s, n + 1);
	a->len += n + 1;
	return 0;
}

/* The strings of a vector of the process (argv, envp) after what is in a */
LOCAL BINT args_user( ARGS *a, UD uvec, UW *p_count, UW max, UW skip )
{
	UD	up;
	BINT	n;
	UW	i;

	if ( uvec == 0 ) {
		return 0;			/* NULL: none, as Linux takes it */
	}
	for ( i = 0; ; i++ ) {
		if ( !knl_lx_cpin(&up, uvec + i * sizeof(UD), sizeof(UD)) ) {
			return -LX_EFAULT;
		}
		if ( up == 0 ) {
			return 0;
		}
		if ( i < skip ) {
			continue;
		}
		if ( *p_count >= max ) {
			return -LX_E2BIG;
		}
		n = knl_lx_cstr((char *)a->buf + a->len, up, (INT)( a->max - a->len ));
		if ( n < 0 ) {
			return ( n == -LX_ENAMETOOLONG ) ? -LX_E2BIG : n;
		}
		a->len += n + 1;
		( *p_count )++;
	}
}

/*
 * A #! line at the head of the file at path: the interpreter into interp
 * and its one argument into arg ("" none). 1 for a script, 0 for not one,
 * or -errno.
 */
LOCAL BINT shebang( LXPRC *lp, CONST char *path, char *interp, char *arg )
{
	char	hb[LX_SHEBANG_LEN + 1];
	INT	h, n, i, k;

	h = knl_fs_open_as(path, O_RDONLY, lp->fspid);
	if ( h < 0 ) {
		return knl_lx_errno(h);
	}
	n = fs_read(h, hb, LX_SHEBANG_LEN);
	(void)fs_close(h);
	if ( n < 2 || hb[0] != '#' || hb[1] != '!' ) {
		return 0;
	}
	hb[n] = '\0';
	for ( i = 2; hb[i] == ' ' || hb[i] == '\t'; i++ ) ;
	for ( k = 0; hb[i] != '\0' && hb[i] != ' ' && hb[i] != '\t' && hb[i] != '\n'; i++ ) {
		interp[k++] = hb[i];
	}
	interp[k] = '\0';
	if ( k == 0 ) {
		return -LX_ENOEXEC;
	}
	for ( ; hb[i] == ' ' || hb[i] == '\t'; i++ ) ;
	for ( k = 0; hb[i] != '\0' && hb[i] != '\n'; i++ ) {
		arg[k++] = hb[i];
	}
	while ( k > 0 && ( arg[k - 1] == ' ' || arg[k - 1] == '\t' ) ) k--;
	arg[k] = '\0';
	return 1;
}

/* What a failed start says to a Linux program */
LOCAL BINT exec_errno( ER er )
{
	switch ( er ) {
	  case E_NOEXS:		return -LX_ENOENT;
	  case E_PAR:		return -LX_ENOEXEC;
	  case E_NOMEM:		return -LX_ENOMEM;
	  case E_LIMIT:		return -LX_EAGAIN;
	  case E_OACV:		return -LX_EACCES;
	  case E_NOSPT:		return -LX_ENOSYS;
	  default:		return knl_lx_errno(er);
	}
}

/*
 * execve. The program's file and, for a script, its interpreter, the
 * arguments and the environment are taken in first; nothing of the
 * caller is touched until the new program is there, so that a failure
 * returns to the caller as it was. A vfork child's program takes the
 * number set aside for it; a process's own execve replaces its image
 * in the same number (knl_prc_exec_lx, design 5.10.6).
 */
#define EXEC_GONE	1		/* the vfork child's program started: the child goes */
#define EXEC_KILLED	2		/* its number was ended meanwhile: the child goes */

LOCAL BINT do_execve( LXPRC *lp, UD upath, UD uargv, UD uenvp )
{
	char	*path = NULL, *upathk = NULL, *interp = NULL, *iarg = NULL;
	ARGS	a, b;
	INT	*fds = NULL, *fdno = NULL, nfd, depth;
	T_SPAWN	sp;
	LXEXEC	ex;
	T_LXARG	hdr;
	ID	pid;
	BINT	r;
	UB	*s;
	UW	i;

	a.buf = NULL;
	b.buf = NULL;
	path = (char *)Kmalloc(FS_PATH_MAX * 4);
	a.buf = (UB *)Kmalloc(TS_SPN_ARG_MAX);
	b.buf = (UB *)Kmalloc(TS_SPN_ARG_MAX);
	fds = (INT *)Kmalloc(sizeof(INT) * TS_SPN_FD_MAX * 2);
	if ( path == NULL || a.buf == NULL || b.buf == NULL || fds == NULL ) {
		r = -LX_ENOMEM;
		goto out;
	}
	upathk = path + FS_PATH_MAX;
	interp = upathk + FS_PATH_MAX;
	iarg = interp + FS_PATH_MAX;
	fdno = fds + TS_SPN_FD_MAX;

	r = knl_lx_cstr(upathk, upath, FS_PATH_MAX);
	if ( r >= 0 && upathk[0] == '\0' ) r = -LX_ENOENT;
	if ( r < 0 ) goto out;
	r = knl_lx_path(lp, upath, path);
	if ( r < 0 ) goto out;

	a.max = b.max = TS_SPN_ARG_MAX;
	a.len = sizeof(T_LXARG);
	a.argc = a.envc = 0;
	r = args_user(&a, uargv, &a.argc, LX_ARGC_MAX, 0);
	if ( r >= 0 ) r = args_user(&a, uenvp, &a.envc, LX_ENVC_MAX, 0);
	if ( r < 0 ) goto out;

	/*
	 * A script: its interpreter in its place, argv the interpreter, its
	 * argument, the path as it was given, and the rest of argv after
	 * argv[0]
	 */
	for ( depth = 0; ; depth++ ) {
		r = shebang(lp, path, interp, iarg);
		if ( r <= 0 ) break;
		if ( depth == LX_SHEBANG_MAX ) {
			r = -LX_ELOOP;
			goto out;
		}
		b.len = sizeof(T_LXARG);
		b.argc = b.envc = 0;
		r = args_put(&b, interp);
		if ( r >= 0 && iarg[0] != '\0' ) { r = args_put(&b, iarg); b.argc++; }
		if ( r >= 0 ) r = args_put(&b, upathk);
		if ( r < 0 ) goto out;
		b.argc += 2;
		/* a's strings after its argv[0], argv and then envp, as they are */
		s = a.buf + sizeof(T_LXARG);
		for ( i = 0; i < a.argc + a.envc; i++ ) {
			SZ n = 0;

			while ( s[n] != '\0' ) n++;
			if ( i > 0 || a.argc == 0 ) {
				if ( b.len + n + 1 > b.max ) { r = -LX_E2BIG; goto out; }
				knl_memcpy(b.buf + b.len, s, n + 1);
				b.len += n + 1;
				if ( i < a.argc ) b.argc++; else b.envc++;
			}
			s += n + 1;
		}
		{ UB *t = a.buf; a.buf = b.buf; b.buf = t; }
		a.len = b.len;
		a.argc = b.argc;
		a.envc = b.envc;
		/* the interpreter's path, against the working directory */
		for ( i = 0; interp[i] != '\0'; i++ ) upathk[i] = interp[i];
		upathk[i] = '\0';
		r = ( interp[0] == '/' ) ? 0 : -LX_ENOENT;
		if ( r < 0 ) goto out;
		for ( i = 0; interp[i] != '\0'; i++ ) path[i] = interp[i];
		path[i] = '\0';
	}
	if ( r < 0 ) goto out;
	hdr.argc = a.argc;
	hdr.envc = a.envc;
	knl_memcpy(a.buf, &hdr, sizeof(hdr));

	nfd = knl_lx_fd_exec(lp, fds, fdno, TS_SPN_FD_MAX - 1, FALSE);
	if ( nfd < 0 ) {
		r = nfd;
		goto out;
	}
	ex.n = nfd;
	ex.cwdat = cwd_give(lp, fds, &nfd);
	knl_memset(&sp, 0, sizeof(sp));
	sp.arg = a.buf;
	sp.argsz = a.len;
	sp.nfd = nfd;
	sp.fds = fds;
	sp.flags = TS_SPN_LINUX | TS_SPN_SIGDEF | lp->vspn;
	sp.pgid = lp->vpgid;
	knl_lx_sig_spawn(lp, &sp.sigign, &sp.sigmask);	/* what it ignores and holds back goes on */
	sp.sigdef = ~sp.sigign;
	ex.fdno = fdno;
	ex.umask = lp->umask;
	ex.from = lp;
	ex.tty = 0;

	if ( lp->vtsk == 0 ) {
		UD	brk = 0;

		/* in the same number: the descriptors with FD_CLOEXEC go once the program is there */
		knl_lx_exec_by(&ex);
		pid = knl_prc_exec_lx(path, &sp, knl_lx_frame(), &brk);
		knl_lx_exec_by(NULL);
		if ( pid == PRC_EXEC_NATIVE ) {
			LXTHR	*t = knl_lx_thr_me();
			INT	h;

			/*
			 * A TessronOS program: it has the descriptors without
			 * FD_CLOEXEC (sp.fds, ts_get_inh) and its working
			 * directory by its path; the rest of the Linux part
			 * goes as this call returns (knl_lx_syscall)
			 */
			knl_lx_thr_only(lp, t);
			knl_lx_shm_end(lp->pid);	/* the old image's MAP_SHARED: written back, let go of */
			knl_lx_fd_cloexec(lp);
			tk_loc_mtx(lp->mtx, TMO_FEVR);
			h = lp->cwdh;
			lp->cwdh = -1;
			tk_unl_mtx(lp->mtx);
			if ( h >= 0 ) (void)fs_close(h);
			lp->exec_native = TRUE;
			r = 0;
		} else if ( pid >= E_OK ) {
			LXTHR	*t = knl_lx_thr_me();

			knl_lx_thr_only(lp, t);		/* the other threads' tasks are gone: the caller is the first */
			knl_lx_shm_end(lp->pid);	/* the old image's MAP_SHARED: written back, let go of */
			knl_lx_fd_cloexec(lp);
			knl_lx_sig_exec(lp, t);
			lp->brk_start = lp->brk_cur = (UBINT)brk;
			knl_lx_args_set(lp, a.buf, a.len);	/* proc's cmdline and environ: the new program's */
			r = 0;
		} else {
			r = exec_errno(pid);
		}
		goto out;
	}
	knl_lx_exec_by(&ex);
	pid = knl_prc_spn_into(path, &sp, lp->pid);
	knl_lx_exec_by(NULL);
	r = ( pid > 0 ) ? EXEC_GONE : ( pid == E_DISWAI ) ? EXEC_KILLED : exec_errno(pid);

    out:
	if ( path != NULL ) Kfree(path);
	if ( a.buf != NULL ) Kfree(a.buf);
	if ( b.buf != NULL ) Kfree(b.buf);
	if ( fds != NULL ) Kfree(fds);
	return r;
}

/*
 * The file layer is read here (the program, a script's #! line): the
 * end of the process waits for the call as for any call into the files
 * (knl_prc_call_enter), and a vfork child that goes leaves the call
 * first.
 */
EXPORT BINT lx_execve( UD upath, UD uargv, UD uenvp, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	BINT	r;

	if ( lp == NULL ) {
		return -LX_EINVAL;
	}
	if ( knl_prc_call_enter() < E_OK ) {
		return -LX_EINTR;
	}
	r = do_execve(lp, upath, uargv, uenvp);
	if ( r == EXEC_GONE || r == EXEC_KILLED ) {
		knl_lx_fd_drop(lp);
	}
	knl_prc_call_leave(TRUE);
	if ( r == EXEC_KILLED ) {
		knl_lx_vexit(lp, TS_ABORT_TERM);	/* no return */
	}
	if ( r == EXEC_GONE ) {
		vfork_done(lp);
		tk_exd_tsk();			/* no return */
	}
	return r;
}

/* ---------------------------------------------------------------- wait4 */

#define LX_WNOHANG	0x00000001
#define LX_WUNTRACED	0x00000002
#define LX_WCONTINUED	0x00000008
#define LX_WNOTHREAD	0x20000000
#define LX_WALL		0x40000000
#define LX_WCLONE	0x80000000

#define LX_RUSAGE_SIZE	144		/* struct rusage of a 64-bit Linux */

/* The kernel's signal numbers (BSD's) as Linux's */
#define sig_of(s)	knl_lx_sig_lx(s)

/* A status of ts_wai_psx (the kernel's signal numbers) as Linux's */
LOCAL INT status_lx( INT st )
{
	if ( ( st & 0x7F ) == 0 ) {
		return st;					/* exited */
	}
	if ( ( st & 0xFF ) == 0x7F ) {
		return ( sig_of(( st >> 8 ) & 0xFF) << 8 ) | 0x7F;	/* stopped */
	}
	if ( st == 0xFFFF ) {
		return st;					/* continued */
	}
	if ( ( st & 0x7F ) > 32 ) {
		return ( st & ~0x7F ) | ( ( st & 0x7F ) - 32 );	/* by a Linux-only one (TS_ABORT_LXSIG) */
	}
	return ( st & ~0x7F ) | sig_of(st & 0x7F);	/* killed */
}

EXPORT BINT lx_wait4( UD upid, UD ustatus, UD options, UD urusage, UD a4, UD a5 )
{
	UB	ru[LX_RUSAGE_SIZE];
	UINT	o = 0;
	INT	st = 0;
	ID	r;

	if ( ( options & ~(UD)( LX_WNOHANG | LX_WUNTRACED | LX_WCONTINUED
				| LX_WNOTHREAD | LX_WALL | LX_WCLONE ) ) != 0 ) {
		return -LX_EINVAL;
	}
	if ( options & LX_WNOHANG )	o |= TS_WP_NOHANG;
	if ( options & LX_WUNTRACED )	o |= TS_WP_UNTRACED;
	if ( options & LX_WCONTINUED )	o |= TS_WP_CONTINUED;
	if ( (INT)upid == (INT)0x80000000 ) {
		return -LX_ESRCH;
	}
	r = ts_wai_psx((ID)(INT)upid, o, &st);
	if ( r < 0 ) {
		return ( r == E_NOEXS ) ? -LX_ECHILD : ( r == E_RLWAI ) ? -LX_EINTR : knl_lx_errno(r);
	}
	if ( r > 0 ) {
		st = status_lx(st);
		if ( ustatus != 0 && !knl_lx_cpout(ustatus, &st, sizeof(st)) ) {
			return -LX_EFAULT;
		}
	}
	if ( urusage != 0 ) {
		knl_memset(ru, 0, sizeof(ru));
		if ( !knl_lx_cpout(urusage, ru, sizeof(ru)) ) {
			return -LX_EFAULT;
		}
	}
	return r;
}

/* ---------------------------------------------------------------- group and session */

LOCAL BINT psx_errno( ER er )
{
	switch ( er ) {
	  case E_NOEXS:		return -LX_ESRCH;
	  case E_OACV:		return -LX_EPERM;
	  case E_OBJ:		return -LX_EPERM;
	  case E_PAR:		return -LX_EINVAL;
	  default:		return knl_lx_errno(er);
	}
}

/* A vfork child's group and session, which go with its execve */
LOCAL ID v_pgid( LXPRC *lp )
{
	if ( ( lp->vspn & TS_SPN_SETSID ) != 0 ) return lp->pid;
	if ( ( lp->vspn & TS_SPN_PGID ) != 0 ) return ( lp->vpgid != 0 ) ? lp->vpgid : lp->pid;
	return ts_get_pgid(0);
}

EXPORT BINT lx_setsid( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	ID	r;

	if ( lp != NULL && lp->vtsk != 0 ) {
		if ( v_pgid(lp) == lp->pid ) {
			return -LX_EPERM;	/* a group's leader already */
		}
		lp->vspn = TS_SPN_SETSID;
		return lp->pid;
	}
	r = ts_set_sid();
	return ( r < 0 ) ? psx_errno(r) : (BINT)r;
}

EXPORT BINT lx_setpgid( UD upid, UD upgid, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	ID	pid = (ID)(INT)upid, pgid = (ID)(INT)upgid;
	ER	er;

	if ( pid < 0 || pgid < 0 ) {
		return -LX_EINVAL;
	}
	if ( lp != NULL && lp->vtsk != 0 && ( pid == 0 || pid == lp->pid ) ) {
		if ( ( lp->vspn & TS_SPN_SETSID ) != 0 ) {
			return -LX_EPERM;	/* a session's leader */
		}
		lp->vspn = TS_SPN_PGID;
		lp->vpgid = ( pgid == lp->pid ) ? 0 : pgid;
		return 0;
	}
	er = ts_set_pgid(pid, pgid);
	return ( er < E_OK ) ? psx_errno(er) : 0;
}

EXPORT BINT lx_getpgid( UD upid, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	ID	pid = (ID)(INT)upid, r;

	if ( lp != NULL && lp->vtsk != 0 && ( pid == 0 || pid == lp->pid ) ) {
		return v_pgid(lp);
	}
	r = ts_get_pgid(pid);
	return ( r < 0 ) ? psx_errno(r) : (BINT)r;
}

EXPORT BINT lx_getpgrp( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_getpgid(0, 0, 0, 0, 0, 0);
}

EXPORT BINT lx_getsid( UD upid, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	ID	pid = (ID)(INT)upid, r;

	if ( lp != NULL && lp->vtsk != 0 && ( pid == 0 || pid == lp->pid ) ) {
		if ( ( lp->vspn & TS_SPN_SETSID ) != 0 ) return lp->pid;
		pid = 0;
	}
	r = ts_get_sid(pid);
	return ( r < 0 ) ? psx_errno(r) : (BINT)r;
}

/* ---------------------------------------------------------------- what proc shows (design 5.10.15) */

/*
 * A process's table is let go only after it has gone from knl_lx_prc
 * under this lock (knl_lx_prc_end), so that what proc reads of another
 * process (its arguments, descriptors and working directory) is there
 * while the lock is held. Its arguments are changed under it too.
 */
EXPORT ID	knl_lx_view_mtx = 0;

/* The strings of arg (T_LXARG, then argv's and envp's strings, each ended) kept as lp's */
EXPORT void knl_lx_args_set( LXPRC *lp, CONST void *arg, SZ argsz )
{
	T_LXARG	h;
	CONST UB *s;
	UB	*cp = NULL, *old;
	SZ	n, at, av = 0;
	UW	i;

	if ( lp == NULL ) {
		return;
	}
	if ( arg != NULL && argsz > (SZ)sizeof(T_LXARG) ) {
		knl_memcpy(&h, arg, sizeof(h));
		s = (CONST UB *)arg + sizeof(T_LXARG);
		n = argsz - (SZ)sizeof(T_LXARG);
		for ( at = 0, i = 0; i < h.argc && at < n; i++ ) {
			while ( at < n && s[at] != 0 ) at++;
			if ( at < n ) at++;
		}
		av = at;
		cp = (UB *)Kmalloc(n);
		if ( cp != NULL ) knl_memcpy(cp, s, n);
	} else {
		n = 0;
	}
	if ( knl_lx_view_mtx > 0 ) tk_loc_mtx(knl_lx_view_mtx, TMO_FEVR);
	old = lp->args;
	lp->args = cp;
	lp->args_n = ( cp != NULL ) ? (UW)n : 0;
	lp->argv_n = ( cp != NULL ) ? (UW)av : 0;
	if ( knl_lx_view_mtx > 0 ) tk_unl_mtx(knl_lx_view_mtx);
	if ( old != NULL ) Kfree(old);
}

/* A child of fork: the arguments of the one it was copied from (a vfork child's: its parent's) */
EXPORT void knl_lx_args_copy( LXPRC *to, CONST LXPRC *from )
{
	UB	*cp = NULL;
	UW	n = 0, av = 0;

	if ( to == NULL || from == NULL ) {
		return;
	}
	if ( knl_lx_view_mtx > 0 ) tk_loc_mtx(knl_lx_view_mtx, TMO_FEVR);
	if ( from->args == NULL && from->vparent != NULL ) {
		from = from->vparent;
	}
	if ( from->args != NULL && ( cp = (UB *)Kmalloc(from->args_n) ) != NULL ) {
		knl_memcpy(cp, from->args, from->args_n);
		n = from->args_n;
		av = from->argv_n;
	}
	if ( knl_lx_view_mtx > 0 ) tk_unl_mtx(knl_lx_view_mtx);
	knl_lx_args_free(to);
	to->args = cp;
	to->args_n = n;
	to->argv_n = av;
}

EXPORT void knl_lx_args_free( LXPRC *lp )
{
	if ( lp != NULL && lp->args != NULL ) {
		Kfree(lp->args);
		lp->args = NULL;
		lp->args_n = lp->argv_n = 0;
	}
}

/* The Linux process of number pid with knl_lx_view_mtx held (the caller lets it go), NULL for none */
LOCAL LXPRC *view_lock( ID pid )
{
	LXPRC	*lp;

	tk_loc_mtx(knl_lx_view_mtx, TMO_FEVR);
	lp = ( pid > 0 && pid < CNF_PID_MAX ) ? __atomic_load_n(&knl_lx_prc[pid], __ATOMIC_ACQUIRE) : NULL;
	if ( lp == NULL ) {
		tk_unl_mtx(knl_lx_view_mtx);
	}
	return lp;
}

/* cmdline and environ: argv's strings or envp's, as many bytes as there are (more than max: not all put) */
LOCAL INT view_strs( ID pid, UB *buf, INT max, BOOL env )
{
	LXPRC	*lp = view_lock(pid);
	INT	from, n;

	if ( lp == NULL ) {
		return E_NOEXS;
	}
	if ( lp->args == NULL ) {
		tk_unl_mtx(knl_lx_view_mtx);
		return E_NOEXS;			/* started with none kept: proc says its file */
	}
	from = env ? (INT)lp->argv_n : 0;
	n = env ? (INT)( lp->args_n - lp->argv_n ) : (INT)lp->argv_n;
	if ( n <= max ) {
		knl_memcpy(buf, lp->args + from, n);
	}
	tk_unl_mtx(knl_lx_view_mtx);
	return n;
}

LOCAL INT view_cmdline( ID pid, UB *buf, INT max )
{
	return view_strs(pid, buf, max, FALSE);
}

LOCAL INT view_environ( ID pid, UB *buf, INT max )
{
	return view_strs(pid, buf, max, TRUE);
}

/*
 * Every descriptor, each with the object it opens: a file of objfs its
 * object, a socket its own; all zero for the rest (a pipe, a terminal, a
 * file of another volume, an eventfd), which proc lists by its number
 * all the same, as Linux's /proc/<pid>/fd does. The numbers are taken
 * under the table's lock, the objects after it.
 */
LOCAL INT view_fds( ID pid, INT *nums, TS_UUID *objs, INT max )
{
	LXPRC	*lp = view_lock(pid);
	INT	*hs, *no, k = 0, i, n = 0;
	struct lxobj **os;
	TS_UUID	u;

	if ( lp == NULL ) {
		return E_NOEXS;
	}
	hs = (INT *)Kmalloc(sizeof(INT) * LX_FD_MAX * 2);
	os = (struct lxobj **)Kmalloc(sizeof(struct lxobj *) * LX_FD_MAX);
	if ( hs == NULL || os == NULL ) {
		tk_unl_mtx(knl_lx_view_mtx);
		if ( hs != NULL ) Kfree(hs);
		if ( os != NULL ) Kfree(os);
		return E_NOMEM;
	}
	no = hs + LX_FD_MAX;
	tk_loc_mtx(lp->mtx, TMO_FEVR);
	for ( i = 0; i < LX_FD_MAX; i++ ) {
		if ( lp->fd[i].kind == LXF_FS ) {
			hs[k] = lp->fd[i].h;
			os[k] = NULL;
			no[k++] = i;
		} else if ( lp->fd[i].kind == LXF_OBJ && lp->fd[i].obj != NULL ) {
			hs[k] = -1;
			os[k] = lp->fd[i].obj;
			knl_lx_obj_hold(os[k]);
			no[k++] = i;
		}
	}
	tk_unl_mtx(lp->mtx);
	tk_unl_mtx(knl_lx_view_mtx);
	for ( i = 0; i < k; i++ ) {
		ER	er;

		if ( os[i] != NULL ) {
			er = ( knl_lx_obj_sock(os[i]) != NULL ) ? knl_lx_sock_uuid(knl_lx_obj_sock(os[i]), &u) : E_NOEXS;
			knl_lx_obj_drop(os[i]);
		} else {
			er = knl_objfs_fd_uuid(hs[i], &u);
		}
		if ( er < E_OK ) knl_memset(&u, 0, sizeof(u));
		if ( n < max ) {
			nums[n] = no[i];
			objs[n] = u;
		}
		n++;
	}
	Kfree(hs);
	Kfree(os);
	return n;
}

/* The working directory's object: the box its descriptor opens, or the top of the tree; all zero for one of another volume */
LOCAL ER view_cwd( ID pid, TS_UUID *obj )
{
	LXPRC	*lp = view_lock(pid);
	INT	h, rec;
	BOOL	dir;

	if ( lp == NULL ) {
		return E_NOEXS;
	}
	tk_loc_mtx(lp->mtx, TMO_FEVR);
	h = lp->cwdh;
	tk_unl_mtx(lp->mtx);
	tk_unl_mtx(knl_lx_view_mtx);
	if ( h >= 0 ) {
		if ( knl_objfs_fd_uuid(h, obj) < E_OK ) {
			knl_memset(obj, 0, sizeof(*obj));	/* a box of another volume: by its path only */
		}
		return E_OK;
	}
	return ( knl_objfs_uuid_of("/", obj, &dir, &rec) >= E_OK ) ? E_OK : E_NOEXS;
}

/* What readlink of /proc/<pid>/fd/num (num LX_FD_CWD: cwd) says, as the process's own readlink does */
LOCAL INT view_fdpath( ID pid, INT num, char *buf, INT max )
{
	LXPRC	*lp = view_lock(pid);
	char	*p;
	BINT	r;
	INT	n;

	if ( lp == NULL ) {
		return E_NOEXS;
	}
	p = (char *)Kmalloc(FS_PATH_MAX);
	if ( p == NULL ) {
		tk_unl_mtx(knl_lx_view_mtx);
		return E_NOMEM;
	}
	r = knl_lx_fd_link(lp, num, p);
	tk_unl_mtx(knl_lx_view_mtx);
	if ( r < 0 ) {
		Kfree(p);
		return ( r == -LX_EBADF ) ? E_NOEXS : E_IO;
	}
	n = (INT)knl_strlen(p);
	if ( n < max ) {
		knl_memcpy(buf, p, (SZ)n + 1);
	}
	Kfree(p);
	return n;
}

LOCAL CONST T_PRCVIEW lx_view = {
	.fds = view_fds,
	.cmdline = view_cmdline,
	.environ = view_environ,
	.cwd = view_cwd,
	.fdpath = view_fdpath
};

/* From the first Linux process on: the lock, and the hook set once */
EXPORT void knl_lx_view_init( void )
{
	static BOOL done = FALSE;
	T_CMTX	cm;

	if ( !__atomic_exchange_n(&done, TRUE, __ATOMIC_ACQ_REL) ) {
		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		knl_lx_view_mtx = tk_cre_mtx(&cm);
		if ( knl_lx_view_mtx > 0 ) {
			knl_prc_view_hook(&lx_view);
		}
	}
}
