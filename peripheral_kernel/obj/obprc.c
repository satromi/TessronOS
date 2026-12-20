/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obprc.c
 *	The process manager: running processes as objects (design 18.8)
 *
 *	A process is an object for as long as it lives. Making one is
 *	starting a program object; deleting one ends it. Its metadata says
 *	its number (tessronos.process.pid) for what waits for it or signals
 *	it, and its role; its name is the number, only shown. Record 0 is
 *	what the process is doing, written as xmlTAD when it is read, with a
 *	virtual object of each of its own objects below, one of each socket
 *	it has open (obsock.c) and one of each end of a stream it holds a
 *	key to (obstrm.c). Its owner is the user it acts for: that user and
 *	an administrator may look at it and end it.
 *
 *	A process is seen only by the processes that act for the same user,
 *	by administrators and by the system's tasks (knl_obprc_sees): for
 *	any other it is not there. proc lists, and tells of, only those the
 *	caller sees, and a process not seen, or anything below it, is not
 *	found by its UUID (E_NOEXS), so that its being there is not let out.
 *
 *	proc (ob_uuid_proc, OB_S_PRCLIST) is the list of the processes, kept
 *	by this manager in memory: record 0 links to every process whose end
 *	has not been told yet that the reader sees and to the files of the
 *	whole system, record 1 is the table the list of 強制終了 and ps read,
 *	of the same processes. A process made and one whose end was told are
 *	told to those watching proc who see it, the notice naming the
 *	process (knl_obprc_born, knl_obprc_told). The objects below
 *	a process -- exe, cmdline, status, statm, stat, maps, smaps and fd, and in fd
 *	a link for each descriptor -- and the files of the system, with the
 *	boxes sys and sys/vm they are nested in as on Linux, are made of
 *	what the kernel holds each time they are read, and are never kept:
 *	their UUIDs are made from the process's (or proc's), with the variant
 *	bits 110, which no UUID made by the clock (v7, variant 10) has, the
 *	kind in byte 9 and a number in bytes 10 to 13, both XORed in, so
 *	that an object below a process is found again from its UUID alone,
 *	and goes with the process. All of them are read only; the sandbox
 *	judges them as the process's (TS_SBX_PROC).
 *
 *	The sessions (obsess.c, design 8.7.8) are objects of this manager
 *	too, as long as they are in the table: a session's object
 *	(OB_S_SESSION) is linked from proc, named as its owner, and links to
 *	the owner's user object, the owner's own object in USERS and the
 *	processes of the session the reader sees. The system's is seen by
 *	all, r--r--r--; a user's by its owner, administrators and the
 *	system's tasks alone, r--------, and for any other it is not there.
 *	Its UUID is made by the clock, as a process's is, and is told from
 *	one by the table of the sessions.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/proc.h>
#include <ts/so.h>
#include <ts/fs.h>
#include <ts/dt.h>
#include <ts/umem.h>
#include <ts/sysdef.h>
#include <ts/sbx.h>
#include "sysman/pfalloc.h"
#include <ts/tray.h>
#include <ts/blk.h>
#include <ts/time.h>
#include "lx/lx.h"
#include "obj.h"

EXPORT CONST TS_UUID	ob_uuid_proc = OB_UUID_PROC_INIT;

/* What an object of the manager is */
#define PK_LIST		1		/* proc */
#define PK_PROC		2		/* a process */
#define PK_SYS		3		/* a file of the whole system: num its SF_* */
#define PK_EXE		4		/* a process's program, by another name */
#define PK_FILE		5		/* a file of a process: num its PF_* */
#define PK_FD		6		/* a process's descriptors */
#define PK_FDENT	7		/* one of them: num its number */
#define PK_SESS		8		/* a session: num its number */
#define PK_SDIR		9		/* a box of the system's files: num its SD_* */
#define PK_CWD		10		/* a process's working directory, by another name */
#define PK_NET		11		/* net: num LXN_N; a file of it: num its LXN_* (lx_net.c) */

/* The kinds as they are XORed into byte 9 of the UUID */
#define C_EXE		1
#define C_FILE		2
#define C_FD		3
#define C_FDENT		4
#define C_CWD		5
#define C_SYS		0x10
#define C_SDIR		0x11
#define C_NET		0x12

#define PF_CMDLINE	0
#define PF_STATUS	1
#define PF_STATM	2
#define PF_STAT		3
#define PF_MAPS		4
#define PF_COMM		5
#define PF_ENVIRON	6
#define PF_MOUNTS	7
#define PF_SMAPS	8
#define PF_N		9

#define SF_MEMINFO	0
#define SF_CPUINFO	1
#define SF_STAT		2
#define SF_UPTIME	3
#define SF_VERSION	4
#define SF_LOADAVG	5
#define SF_MMAPMIN	6		/* sys/vm/mmap_min_addr */
#define SF_OVERCOMMIT	7		/* sys/vm/overcommit_memory */
#define SF_MOUNTS	8
#define SF_DISKSTATS	9
#define SF_PARTITIONS	10
#define SF_FILESYSTEMS	11
#define SF_HOSTNAME	12		/* sys/kernel/hostname */
#define SF_OSRELEASE	13		/* sys/kernel/osrelease */
#define SF_OSTYPE	14		/* sys/kernel/ostype */
#define SF_KVERSION	15		/* sys/kernel/version */
#define SF_N		16

/*
 * The boxes of the system's files below proc, nested as Linux's
 * /proc/sys is: each in the box sd_in names, SD_TOP for proc itself
 */
#define SD_TOP		(-1)
#define SD_SYS		0		/* sys */
#define SD_VM		1		/* sys/vm */
#define SD_KERNEL	2		/* sys/kernel */
#define SD_N		3

LOCAL CONST char *pf_name[PF_N] = { "cmdline", "status", "statm", "stat", "maps", "comm", "environ", "mounts",
				    "smaps" };
LOCAL CONST char *sf_name[SF_N] = { "meminfo", "cpuinfo", "stat", "uptime", "version", "loadavg",
				    "mmap_min_addr", "overcommit_memory", "mounts", "diskstats", "partitions",
				    "filesystems", "hostname", "osrelease", "ostype", "version" };
LOCAL CONST INT sf_in[SF_N] = { SD_TOP, SD_TOP, SD_TOP, SD_TOP, SD_TOP, SD_TOP, SD_VM, SD_VM, SD_TOP,
				SD_TOP, SD_TOP, SD_TOP, SD_KERNEL, SD_KERNEL, SD_KERNEL, SD_KERNEL };
/* The mode of each as Linux gives it: a setting of /proc/sys rw-r--r--, though none is written here */
LOCAL CONST UINT sf_mode[SF_N] = { 0444, 0444, 0444, 0444, 0444, 0444, 0644, 0644, 0444,
				   0444, 0444, 0444, 0644, 0444, 0444, 0444 };
LOCAL CONST char *sd_name[SD_N] = { "sys", "vm", "kernel" };
LOCAL CONST INT sd_in[SD_N] = { SD_TOP, SD_SYS, SD_SYS };

#define USER_HZ		100		/* the ticks of the times Linux's files say */
#define PG		4096

typedef struct {
	UINT	kind;			/* PK_* */
	ID	pid;			/* PK_PROC and the objects below one */
	UINT	num;
} PWHAT;

/* The handles: what each opened object is */
typedef struct {
	BOOL	used;
	PWHAT	w;
	TS_UUID	u;
} PHND;

LOCAL PHND	*ph_tab = NULL;
LOCAL INT	ph_cap = 0;
LOCAL ID	ph_mtx = 0;

/* What proc shows that a layer above keeps (knl_prc_view_hook) */
LOCAL CONST T_PRCVIEW *pv_hook = NULL;

EXPORT void knl_prc_view_hook( CONST T_PRCVIEW *v )
{
	pv_hook = v;
}

/* ---------------------------------------------------------------- the UUIDs */

LOCAL void derive( CONST TS_UUID *base, UINT code, UINT num, TS_UUID *u )
{
	*u = *base;
	u->b[8] = (UB)( 0xC0 | ( base->b[8] & 0x1F ) );
	u->b[9] ^= (UB)code;
	u->b[10] ^= (UB)( num >> 24 );
	u->b[11] ^= (UB)( num >> 16 );
	u->b[12] ^= (UB)( num >> 8 );
	u->b[13] ^= (UB)num;
}

/* Whether u was made from base by derive: the kind and the number then */
LOCAL BOOL derived_of( CONST TS_UUID *base, CONST TS_UUID *u, UINT *p_code, UINT *p_num )
{
	INT	i;

	if ( ( u->b[8] & 0xE0 ) != 0xC0 || ( u->b[8] & 0x1F ) != ( base->b[8] & 0x1F )
	  || u->b[14] != base->b[14] || u->b[15] != base->b[15] ) {
		return FALSE;
	}
	for ( i = 0; i < 8; i++ ) {
		if ( u->b[i] != base->b[i] ) return FALSE;
	}
	*p_code = (UINT)( u->b[9] ^ base->b[9] );
	*p_num = ( (UINT)( u->b[10] ^ base->b[10] ) << 24 ) | ( (UINT)( u->b[11] ^ base->b[11] ) << 16 )
	       | ( (UINT)( u->b[12] ^ base->b[12] ) << 8 ) | (UINT)( u->b[13] ^ base->b[13] );
	return TRUE;
}

/*
 * The descriptors of a process, each its number and the object it opens,
 * in memory of their own (Kfree both): those of the layer that keeps its
 * own table of them, or else its sockets. How many, or an error.
 */
LOCAL INT fd_list( ID pid, INT **p_nums, TS_UUID **p_u )
{
	CONST T_PRCVIEW	*v = pv_hook;
	INT		*nums, room = 16, k;
	TS_UUID		*u;

	for ( ;; ) {
		nums = (INT *)Kmalloc(sizeof(INT) * (SZ)room);
		u = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
		if ( nums == NULL || u == NULL ) {
			if ( nums != NULL ) Kfree(nums);
			if ( u != NULL ) Kfree(u);
			return E_NOMEM;
		}
		k = E_NOEXS;
		if ( v != NULL && v->fds != NULL ) {
			k = v->fds(pid, nums, u, room);
		}
		if ( k == E_NOEXS ) {
			k = knl_so_obj_list(pid, nums, u, room);
		}
		if ( k >= 0 && k <= room ) {
			*p_nums = nums;
			*p_u = u;
			return k;
		}
		Kfree(nums);
		Kfree(u);
		if ( k < 0 ) {
			return k;
		}
		room = k;
	}
}

/*
 * Descriptor fd of process pid: E_OK with the object it opens (all zero
 * for one that opens none), E_NOEXS when it has no such descriptor
 */
LOCAL ER fd_entry( ID pid, UINT fd, TS_UUID *p_u )
{
	INT	*nums, n, i;
	TS_UUID	*u;
	ER	er = E_NOEXS;

	n = fd_list(pid, &nums, &u);
	if ( n < 0 ) {
		return (ER)n;
	}
	for ( i = 0; i < n; i++ ) {
		if ( (UINT)nums[i] == fd ) {
			*p_u = u[i];
			er = E_OK;
			break;
		}
	}
	Kfree(nums);
	Kfree(u);
	return er;
}

/* The object descriptor fd of process pid opens, E_NOEXS for one that opens none */
LOCAL ER fd_target( ID pid, UINT fd, TS_UUID *p_u )
{
	ER	er = fd_entry(pid, fd, p_u);

	return ( er >= E_OK && knl_ob_uuid_zero(p_u) ) ? E_NOEXS : er;
}

/* The program a process runs, E_NOEXS when it was started from a file */
LOCAL ER prog_of( ID pid, TS_UUID *p_prog )
{
	if ( knl_prc_uuid(pid, NULL, p_prog) < E_OK || knl_ob_uuid_zero(p_prog) ) {
		return E_NOEXS;
	}
	return E_OK;
}

/* The working directory of a process, E_NOEXS when the layer that keeps it does not say */
LOCAL ER cwd_of( ID pid, TS_UUID *p_u )
{
	CONST T_PRCVIEW	*v = pv_hook;

	return ( v != NULL && v->cwd != NULL ) ? v->cwd(pid, p_u) : E_NOEXS;
}

/* What the object of UUID u is, FALSE when it is none of the manager's */
LOCAL BOOL what_of( CONST TS_UUID *u, PWHAT *w )
{
	ID	*pids;
	TS_UUID	pu, t;
	UINT	code = 0, num = 0;
	INT	np, i;
	ID	sid;
	BOOL	found = FALSE;

	knl_memset(w, 0, sizeof(*w));
	if ( ts_uuid_cmp(u, &ob_uuid_proc) == 0 ) {
		w->kind = PK_LIST;
		return TRUE;
	}
	if ( ( u->b[8] & 0xE0 ) != 0xC0 && ( sid = knl_ses_find(u) ) >= 0 ) {
		w->kind = PK_SESS;
		w->num = (UINT)sid;
		return TRUE;
	}
	if ( ( u->b[8] & 0xE0 ) != 0xC0 ) {
		w->kind = PK_PROC;
		w->pid = knl_prc_of_uuid(u);
		return (BOOL)( w->pid > 0 );
	}
	if ( derived_of(&ob_uuid_proc, u, &code, &num) ) {
		if ( code == C_SYS && num < SF_N ) {
			w->kind = PK_SYS;
		} else if ( code == C_SDIR && num < SD_N ) {
			w->kind = PK_SDIR;
		} else if ( code == C_NET && num <= LXN_N ) {
			w->kind = PK_NET;
		} else {
			return FALSE;
		}
		w->num = num;
		return TRUE;
	}
	np = knl_prc_list_all(&pids);
	for ( i = 0; i < np && pids != NULL && !found; i++ ) {
		if ( knl_prc_uuid(pids[i], &pu, NULL) >= E_OK && !knl_ob_uuid_zero(&pu)
		  && derived_of(&pu, u, &code, &num) ) {
			w->pid = pids[i];
			found = TRUE;
		}
	}
	if ( pids != NULL ) Kfree(pids);
	if ( !found ) {
		return FALSE;
	}
	w->num = num;
	switch ( code ) {
	case C_EXE:
		w->kind = PK_EXE;
		return (BOOL)( num == 0 && prog_of(w->pid, &t) >= E_OK );
	case C_FILE:
		w->kind = PK_FILE;
		return (BOOL)( num < PF_N );
	case C_FD:
		w->kind = PK_FD;
		return (BOOL)( num == 0 );
	case C_FDENT:
		w->kind = PK_FDENT;
		return (BOOL)( fd_entry(w->pid, num, &t) >= E_OK );
	case C_CWD:
		w->kind = PK_CWD;
		return (BOOL)( num == 0 && cwd_of(w->pid, &t) >= E_OK );
	default:
		return FALSE;
	}
}

/* The UUID of an object below process pid, E_NOEXS when it has none (made before the clock) */
LOCAL ER below( ID pid, UINT code, UINT num, TS_UUID *u )
{
	TS_UUID	pu;

	if ( knl_prc_uuid(pid, &pu, NULL) < E_OK || knl_ob_uuid_zero(&pu) ) {
		return E_NOEXS;
	}
	derive(&pu, code, num, u);
	return E_OK;
}

/* ---------------------------------------------------------------- who sees what */

/*
 * Whether credentials me, of process mine, see process pid: itself, one
 * acting for the same user, or any for an administrator or the system
 */
LOCAL BOOL seen_by( CONST T_OBCRD *me, ID mine, ID pid )
{
	CONST T_OBCRD	*his;

	if ( pid == mine || knl_ob_is_admin(me) ) {
		return TRUE;
	}
	his = knl_ob_crd_of(pid);
	return (BOOL)( !knl_ob_uuid_zero(&me->user) && ts_uuid_cmp(&his->user, &me->user) == 0 );
}

EXPORT BOOL knl_obprc_sees( ID pid )
{
	ID	me = ts_get_pid();

	return seen_by(knl_ob_crd_of(me), me, pid);
}

/*
 * While the system's session is the active one -- the screens of the
 * login and the lock -- nobody is at the machine but the system: the
 * system's credentials see every process, yet the persons' are not the
 * one at the machine's to end, only the system's own are.
 */
EXPORT BOOL knl_obprc_at_machine( ID pid )
{
	ID		front = knl_ses_front();
	CONST T_OBCRD	*sc = ( front > OB_SES_SYSTEM ) ? knl_ses_crd(front) : NULL;

	return (BOOL)( ( sc != NULL && seen_by(sc, -1, pid) )
		    || ts_uuid_cmp(&knl_ob_crd_of(pid)->user, &ob_user_system) == 0 );
}

/*
 * Whether credentials me see session sid: the system's, or one of the
 * same user, or any for an administrator or the system
 */
LOCAL BOOL ses_seen_by( CONST T_OBCRD *me, ID sid )
{
	CONST T_OBCRD	*his;

	if ( sid == OB_SES_SYSTEM || knl_ob_is_admin(me) ) {
		return TRUE;
	}
	his = knl_ses_crd(sid);
	return (BOOL)( his != NULL && !knl_ob_uuid_zero(&me->user)
		    && ts_uuid_cmp(&his->user, &me->user) == 0 );
}

/* what_of, for an object the caller sees: proc, the system's files and their boxes, or what is of a process or a session it sees */
LOCAL BOOL what_seen( CONST TS_UUID *u, PWHAT *w )
{
	if ( !what_of(u, w) ) {
		return FALSE;
	}
	if ( w->kind == PK_SESS ) {
		return ses_seen_by(knl_ob_crd_of(ts_get_pid()), (ID)w->num);
	}
	return (BOOL)( w->kind == PK_LIST || w->kind == PK_SYS || w->kind == PK_SDIR || w->kind == PK_NET
		       || knl_obprc_sees(w->pid) );
}

/* ---------------------------------------------------------------- text */

/* A number in hex, at least digits of them */
LOCAL INT put_hex( UB *t, INT n, INT max, UD v, INT digits )
{
	char	b[20];
	UB	r[17];
	INT	k = 0, i;

	do {
		r[k++] = (UB)"0123456789abcdef"[v & 15];
		v >>= 4;
	} while ( ( v != 0 || k < digits ) && k < 16 );
	for ( i = 0; i < k; i++ ) b[i] = (char)r[k - 1 - i];
	b[k] = 0;
	return knl_oj_put(t, n, max, b);
}

/* Hundredths as "12.34" */
LOCAL INT put_cent( UB *t, INT n, INT max, UD cents )
{
	n = knl_oj_put_num(t, n, max, (D)( cents / 100 ));
	n = knl_oj_put(t, n, max, ( cents % 100 < 10 ) ? ".0" : ".");
	return knl_oj_put_num(t, n, max, (D)( cents % 100 ));
}

/* "key:", the number and " kB" on a line */
LOCAL INT put_kb( UB *t, INT n, INT max, CONST char *key, UD bytes )
{
	n = knl_oj_put(t, n, max, key);
	n = knl_oj_put(t, n, max, ":\t");
	n = knl_oj_put_num(t, n, max, (D)( bytes / 1024 ));
	return knl_oj_put(t, n, max, " kB\n");
}

/* len bytes of s, a tab, a line feed or a nought as a space */
LOCAL INT put_flat( UB *t, INT n, INT max, CONST UB *s, INT len )
{
	char	c[2];
	INT	i;

	c[1] = 0;
	for ( i = 0; i < len && n >= 0; i++ ) {
		c[0] = (char)( ( s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || s[i] == 0 ) ? ' ' : s[i] );
		n = knl_oj_put(t, n, max, c);
	}
	return n;
}

LOCAL INT sysinfo_get( void *ctx, UB *t, INT max );

/* The value of a line "key\tvalue" of the system's information, at most max - 1 bytes; its length, 0 none */
LOCAL INT info_value( CONST char *key, UB *out, INT max )
{
	UB	*t;
	INT	len, i, k, kl = (INT)knl_strlen(key), n = 0;

	out[0] = 0;
	len = knl_oj_make(sysinfo_get, NULL, &t);
	if ( len < 0 ) {
		return 0;
	}
	for ( i = 0; i < len; ) {
		for ( k = 0; k < kl && i + k < len && t[i + k] == (UB)key[k]; k++ ) ;
		if ( k == kl && i + k < len && t[i + k] == '\t' ) {
			for ( i += k + 1; i < len && t[i] != '\n' && n < max - 1; i++ ) out[n++] = t[i];
			out[n] = 0;
			break;
		}
		while ( i < len && t[i] != '\n' ) i++;
		i++;
	}
	Kfree(t);
	return n;
}

LOCAL INT sysinfo_get( void *ctx, UB *t, INT max )
{
	(void)ctx;
	return knl_obsys_text(OB_SYS_INFO, t, max);
}

/* The milliseconds since the start */
LOCAL UD up_ms( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return ns / 1000000ULL;
}

/* What every process has run, and their tasks: runnable, all, and the highest number */
typedef struct {
	UD	cpu_ms;
	INT	nrun, ntsk, nprc;
	ID	last;
} PSUM;

LOCAL void prc_sum( PSUM *s )
{
	ID		*pids, tids[TS_PRC_TSK_MAX];
	T_PRCINFO	pi;
	T_RTSK		rt;
	INT		np, i, k, nt;

	knl_memset(s, 0, sizeof(*s));
	np = knl_prc_list_all(&pids);
	for ( i = 0; i < np && pids != NULL; i++ ) {
		if ( knl_prc_info(pids[i], &pi) < E_OK ) continue;
		s->nprc++;
		s->cpu_ms += pi.cpu_ms;
		if ( pids[i] > s->last ) s->last = pids[i];
		nt = knl_own_list(TK_OWN_TSK, pids[i], tids, TS_PRC_TSK_MAX);
		for ( k = 0; k < nt && k < TS_PRC_TSK_MAX; k++ ) {
			s->ntsk++;
			if ( tk_ref_tsk(tids[k], &rt) >= E_OK && ( rt.tskstat & ( TTS_RUN | TTS_RDY ) ) != 0 ) {
				s->nrun++;
			}
		}
	}
	if ( pids != NULL ) Kfree(pids);
}

/*
 * The load: the runnable tasks of the processes averaged over 1, 5 and
 * 15 minutes, in fixed point of 11 bits, a step each 5 seconds. It is
 * taken when it is read: the steps since the last read all take the
 * count of now.
 */
#define LA_SHIFT	11
#define LA_ONE		( 1 << LA_SHIFT )
#define LA_STEP_MS	5000
#define LA_STEPS_MAX	2000		/* past this the averages are the count of now */

LOCAL CONST UD	la_exp[3] = { 1884, 2014, 2037 };	/* 2048 / e^(5s / 1, 5, 15 min) */
LOCAL UD	la_avg[3];
LOCAL UD	la_at = 0;

LOCAL void la_take( INT nrun, UD out[3] )
{
	UD	now = up_ms(), steps, act = (UD)nrun * LA_ONE;
	INT	i;

	tk_loc_mtx(ph_mtx, TMO_FEVR);
	if ( la_at == 0 ) {
		la_at = now;
	}
	steps = ( now - la_at ) / LA_STEP_MS;
	la_at += steps * LA_STEP_MS;
	if ( steps > LA_STEPS_MAX ) steps = LA_STEPS_MAX;
	while ( steps-- > 0 ) {
		for ( i = 0; i < 3; i++ ) {
			la_avg[i] = ( la_avg[i] * la_exp[i] + act * ( LA_ONE - la_exp[i] ) ) >> LA_SHIFT;
		}
	}
	for ( i = 0; i < 3; i++ ) out[i] = la_avg[i];
	tk_unl_mtx(ph_mtx);
}

/*
 * The load of the whole system as Linux's sysinfo gives it: the averages
 * of loadavg (fixed point of LA_SHIFT bits) and how many processes there are
 */
EXPORT void knl_obprc_load( UD la[3], INT *p_nprc )
{
	PSUM	s;
	INT	i;

	prc_sum(&s);
	if ( ph_mtx > 0 ) {
		la_take(s.nrun, la);
	} else {
		for ( i = 0; i < 3; i++ ) la[i] = 0;
	}
	*p_nprc = s.nprc;
}

/* The kind of a mount's file system as Linux names it */
LOCAL CONST char *fs_type( CONST UB *fimp )
{
	static CONST char *CONST names[][2] = {
		{ "fatfs", "vfat" }, { "exfatfs", "exfat" }, { "ntfsfs", "ntfs" }
	};
	INT	i;

	for ( i = 0; i < (INT)( sizeof(names) / sizeof(names[0]) ); i++ ) {
		if ( knl_strcmp((CONST char *)fimp, names[i][0]) == 0 ) return names[i][1];
	}
	return (CONST char *)fimp;
}

/* A field of mounts: a space, a tab, a line feed and a backslash as Linux writes them (\040 ...) */
LOCAL INT put_field( UB *t, INT n, INT max, CONST UB *s )
{
	char	c[5];
	INT	i;

	for ( i = 0; s[i] != 0 && n >= 0; i++ ) {
		if ( s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\\' ) {
			c[0] = '\\';
			c[1] = (char)( '0' + ( s[i] >> 6 ) );
			c[2] = (char)( '0' + ( ( s[i] >> 3 ) & 7 ) );
			c[3] = (char)( '0' + ( s[i] & 7 ) );
			c[4] = 0;
		} else {
			c[0] = (char)s[i];
			c[1] = 0;
		}
		n = knl_oj_put(t, n, max, c);
	}
	return n;
}

/*
 * Linux's mounts: a line for each mount of the file layer (fs_mounts),
 * its device or else the kind of its file system, where it is, the kind,
 * whether it is written, and two noughts
 */
LOCAL INT mounts_text( UB *t, INT max )
{
	T_FSMNT	*m;
	INT	room, k, i, n = 0;

	room = fs_mounts(NULL, 0);
	for ( ;; ) {
		if ( room <= 0 ) {
			return 0;
		}
		m = (T_FSMNT *)Kmalloc(sizeof(T_FSMNT) * (SZ)room);
		if ( m == NULL ) {
			return E_NOMEM;
		}
		k = fs_mounts(m, room);
		if ( k <= room ) {
			break;
		}
		Kfree(m);
		room = k;
	}
	for ( i = 0; i < k && n >= 0; i++ ) {
		CONST char *type = fs_type(m[i].fimp);

		n = put_field(t, n, max, ( m[i].dev[0] != 0 ) ? m[i].dev : (CONST UB *)type);
		n = knl_oj_put(t, n, max, " ");
		n = put_field(t, n, max, m[i].path);
		n = knl_oj_put(t, n, max, " ");
		n = put_field(t, n, max, (CONST UB *)type);
		n = knl_oj_put(t, n, max, ( m[i].flags & FS_MNT_RDONLY ) ? " ro 0 0\n" : " rw 0 0\n");
	}
	Kfree(m);
	return n;
}

IMPORT UD   knl_ctxsw_total( void );				/* the processors' smp.c */
IMPORT UD   knl_prc_made( void );				/* sysman/proc.c */
IMPORT ER   knl_prc_nice( ID pid, INT *p_nice, PRI *p_base );
IMPORT BOOL knl_dev_io_get( ID devid, BOOL all, UD out[9] );	/* kernel/tkernel/deviceio.c */
IMPORT CONST char *knl_fs_fimp_name( INT i );			/* fs/fs.c */
IMPORT INT  knl_lx_cpuinfo( UB *t, INT n, INT max );		/* lx/sysdepend/<core>/lx_sysent.c */

/* A number right-aligned in width columns */
LOCAL INT put_pad( UB *t, INT n, INT max, D v, INT width )
{
	char	b[24];
	INT	k;

	k = knl_oj_put_num((UB *)b, 0, sizeof(b), v);
	while ( k < width && n >= 0 ) {
		n = knl_oj_put(t, n, max, " ");
		k++;
	}
	return knl_oj_put(t, n, max, b);
}

/* A line of /proc/stat's processors: user, nice, system, idle and six noughts, in USER_HZ */
LOCAL INT cpu_line( UB *t, INT n, INT max, CONST char *name, UD user, UD sys, UD idle )
{
	n = knl_oj_put(t, n, max, name);
	n = knl_oj_put(t, n, max, " ");
	n = knl_oj_put_num(t, n, max, (D)user);
	n = knl_oj_put(t, n, max, " 0 ");
	n = knl_oj_put_num(t, n, max, (D)sys);
	n = knl_oj_put(t, n, max, " ");
	n = knl_oj_put_num(t, n, max, (D)idle);
	return knl_oj_put(t, n, max, " 0 0 0 0 0 0\n");
}

/*
 * /proc/stat. Each processor's time running tasks (ts_ref_cpu) against
 * the time since the start, the rest of it idle. The share the
 * processes' tasks took of all of it is user, the kernel's tasks'
 * system; the kernel keeps the time by processor and by process apart,
 * so every processor's is parted in that same ratio. The line of the
 * whole machine adds the processors' up, as Linux's does. Then the
 * context switches, the start, the processes made since then, and the
 * tasks of processes running or ready.
 */
LOCAL INT stat_text( UB *t, INT max )
{
	T_TSCPU	*c;
	PSUM	s;
	UD	up = up_ms() / ( 1000 / USER_HZ ), per, busy_all = 0, user_all, u[3] = { 0, 0, 0 }, v;
	INT	ncpu = knl_num_prc, i, k, n = 0;
	TS_TIME	now = 0;
	char	name[16];

	prc_sum(&s);
	c = (T_TSCPU *)Kmalloc(TS_TSCPU_SIZE(ncpu));
	if ( c == NULL ) return E_NOMEM;
	ncpu = ts_ref_cpu(c, TS_TSCPU_SIZE(ncpu));
	if ( ncpu > knl_num_prc ) ncpu = knl_num_prc;
	if ( ncpu < 0 ) ncpu = 0;
	per = ( c->freq >= USER_HZ ) ? c->freq / USER_HZ : 1;
	for ( i = 0; i < ncpu; i++ ) {
		c->busy[i] /= per;
		if ( c->busy[i] > up ) c->busy[i] = up;
		busy_all += c->busy[i];
	}
	user_all = s.cpu_ms / ( 1000 / USER_HZ );
	if ( user_all > busy_all ) user_all = busy_all;
	for ( i = 0; i < ncpu; i++ ) {
		u[0] += ( busy_all > 0 ) ? c->busy[i] * user_all / busy_all : 0;
		u[1] += c->busy[i];
		u[2] += up - c->busy[i];
	}
	n = cpu_line(t, n, max, "cpu ", u[0], u[1] - u[0], u[2]);
	for ( i = 0; i < ncpu; i++ ) {
		v = ( busy_all > 0 ) ? c->busy[i] * user_all / busy_all : 0;
		k = knl_oj_put((UB *)name, 0, sizeof(name), "cpu");
		(void)knl_oj_put_num((UB *)name, k, sizeof(name), i);
		n = cpu_line(t, n, max, name, v, c->busy[i] - v, up - c->busy[i]);
	}
	Kfree(c);
	n = knl_oj_put(t, n, max, "intr 0\nctxt ");
	n = knl_oj_put_num(t, n, max, (D)knl_ctxsw_total());
	n = knl_oj_put(t, n, max, "\nbtime ");
	(void)dt_gettime(&now);
	n = knl_oj_put_num(t, n, max, (D)( now + 473385600LL - (D)( up_ms() / 1000 ) ));	/* since 1970 */
	n = knl_oj_put(t, n, max, "\nprocesses ");
	n = knl_oj_put_num(t, n, max, (D)knl_prc_made());
	n = knl_oj_put(t, n, max, "\nprocs_running ");
	n = knl_oj_put_num(t, n, max, s.nrun);
	return knl_oj_put(t, n, max, "\nprocs_blocked 0\n");
}

/*
 * The disks and partitions there are now (knl_obdev_disks), each its
 * device's number (major: the device, minor: its unit, as the device
 * manager numbers them) and how many blocks of 1KB it has
 */
typedef struct {
	UB	name[OB_DV_NAME];
	ID	devid;
	UD	kb;
} PDISK;

LOCAL INT disks_of( PDISK **p_d )
{
	T_RDEV		rd;
	DiskInfo	di;
	PDISK		*d;
	UB		*names;
	SZ		asz;
	ID		dd;
	INT		k, i, m = 0;

	*p_d = NULL;
	k = knl_obdev_disks(NULL, 0);
	if ( k <= 0 ) return 0;
	names = (UB *)Kmalloc((SZ)k * OB_DV_NAME);
	d = (PDISK *)Kmalloc((SZ)k * sizeof(PDISK));
	if ( names == NULL || d == NULL ) {
		if ( names != NULL ) Kfree(names);
		if ( d != NULL ) Kfree(d);
		return E_NOMEM;
	}
	k = knl_obdev_disks(names, k);
	for ( i = 0; i < k; i++ ) {
		knl_memcpy(d[m].name, names + i * OB_DV_NAME, OB_DV_NAME);
		d[m].name[OB_DV_NAME - 1] = 0;
		d[m].devid = tk_ref_dev(d[m].name, &rd);
		if ( d[m].devid <= 0 ) continue;
		d[m].kb = 0;
		dd = tk_opn_dev(d[m].name, TD_READ);
		if ( dd > 0 ) {
			if ( tk_srea_dev(dd, TDN_DISKINFO, &di, sizeof(di), &asz) >= E_OK && di.blocksize > 0 ) {
				d[m].kb = (UD)di.blockcont_d * (UD)di.blocksize / 1024;
			}
			(void)tk_cls_dev(dd, 0);
		}
		m++;
	}
	Kfree(names);
	*p_d = d;
	return m;
}

/* /proc/partitions: major, minor, blocks of 1KB, name */
LOCAL INT partitions_text( UB *t, INT max )
{
	PDISK	*d;
	INT	k = disks_of(&d), i, n;

	if ( k < 0 ) return k;
	n = knl_oj_put(t, 0, max, "major minor  #blocks  name\n\n");
	for ( i = 0; i < k; i++ ) {
		n = put_pad(t, n, max, (D)( d[i].devid >> 8 ), 5);
		n = put_pad(t, n, max, (D)( d[i].devid & 0xff ), 6);
		n = put_pad(t, n, max, (D)d[i].kb, 11);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put(t, n, max, (CONST char *)d[i].name);
		n = knl_oj_put(t, n, max, "\n");
	}
	if ( d != NULL ) Kfree(d);
	return n;
}

/*
 * /proc/diskstats: for each disk and partition what the device manager
 * counted of it (knl_dev_io_get; a disk's own line with its partitions'
 * added in, as Linux's), in sectors of 512 bytes and milliseconds; none
 * of the requests is merged with another, and there is no discard or flush.
 */
LOCAL INT diskstats_text( UB *t, INT max )
{
	PDISK	*d;
	UD	o[9], f[11];
	INT	k = disks_of(&d), i, j, n = 0;

	if ( k < 0 ) return k;
	for ( i = 0; i < k; i++ ) {
		(void)knl_dev_io_get(d[i].devid, (BOOL)( ( d[i].devid & 0xff ) == 0 ), o);
		f[0] = o[0];  f[1] = 0;  f[2] = o[1] / 512;  f[3] = o[2];
		f[4] = o[3];  f[5] = 0;  f[6] = o[4] / 512;  f[7] = o[5];
		f[8] = o[6];  f[9] = o[7];  f[10] = o[8];
		n = put_pad(t, n, max, (D)( d[i].devid >> 8 ), 4);
		n = put_pad(t, n, max, (D)( d[i].devid & 0xff ), 8);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put(t, n, max, (CONST char *)d[i].name);
		for ( j = 0; j < 11; j++ ) {
			n = knl_oj_put(t, n, max, " ");
			n = knl_oj_put_num(t, n, max, (D)f[j]);
		}
		n = knl_oj_put(t, n, max, " 0 0 0 0 0 0\n");
	}
	if ( d != NULL ) Kfree(d);
	return n;
}

/* Whether type is one of the first k lines of /proc/filesystems already written into t */
LOCAL BOOL fs_listed( CONST UB *t, INT n, CONST char *type )
{
	INT	i = 0, k, tl = (INT)knl_strlen(type);

	while ( i < n ) {
		while ( i < n && t[i] != '\t' ) i++;
		i++;
		for ( k = 0; k < tl && i + k < n && t[i + k] == (UB)type[k]; k++ ) ;
		if ( k == tl && i + k < n && t[i + k] == '\n' ) return TRUE;
		while ( i < n && t[i] != '\n' ) i++;
		i++;
	}
	return FALSE;
}

/*
 * /proc/filesystems: the kinds of file system the file layer has
 * (knl_fs_fimp_name), as Linux names them, and then those mounted now
 * that keep no device, "nodev" before them
 */
LOCAL INT filesystems_text( UB *t, INT max )
{
	CONST char	*nm;
	T_FSMNT		*m;
	INT		i, k, room, n = 0;

	for ( i = 0; ( nm = knl_fs_fimp_name(i) ) != NULL && n >= 0; i++ ) {
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put(t, n, max, fs_type((CONST UB *)nm));
		n = knl_oj_put(t, n, max, "\n");
	}
	room = fs_mounts(NULL, 0);
	if ( room <= 0 || n < 0 ) return n;
	m = (T_FSMNT *)Kmalloc(sizeof(T_FSMNT) * (SZ)room);
	if ( m == NULL ) return n;
	k = fs_mounts(m, room);
	if ( k > room ) k = room;
	for ( i = 0; i < k && n >= 0; i++ ) {
		CONST char *type = fs_type(m[i].fimp);

		if ( m[i].dev[0] != 0 || fs_listed(t, ( n < max ) ? n : max, type) ) continue;
		n = knl_oj_put(t, n, max, "nodev\t");
		n = knl_oj_put(t, n, max, type);
		n = knl_oj_put(t, n, max, "\n");
	}
	Kfree(m);
	return n;
}

/* A file of the whole system */
LOCAL INT sys_text( UINT sf, UB *t, INT max )
{
	UB	v[96];
	PSUM	s;
	UD	up = up_ms(), all_ms, idle;
	INT	n = 0, i;

	switch ( sf ) {
	case SF_MEMINFO: {
		UD	tot = knl_pf_total_count(-1) * PG, fr = knl_pf_free_count(-1) * PG;

		n = put_kb(t, n, max, "MemTotal", tot);
		n = put_kb(t, n, max, "MemFree", fr);
		n = put_kb(t, n, max, "MemAvailable", fr);
		n = put_kb(t, n, max, "Buffers", 0);
		n = put_kb(t, n, max, "Cached", 0);
		n = put_kb(t, n, max, "SwapTotal", 0);
		return put_kb(t, n, max, "SwapFree", 0);
	}
	case SF_CPUINFO:
		(void)info_value("CPU", v, sizeof(v));
		for ( i = 0; i < knl_num_prc; i++ ) {
			n = knl_oj_put(t, n, max, "processor\t: ");
			n = knl_oj_put_num(t, n, max, i);
			n = knl_oj_put(t, n, max, "\nmodel name\t: ");
			n = knl_oj_put(t, n, max, (CONST char *)v);
			n = knl_oj_put(t, n, max, "\n");
			n = knl_lx_cpuinfo(t, n, max);		/* what the processor is, as the architecture's Linux says */
			n = knl_oj_put(t, n, max, "\n");
		}
		return n;
	case SF_STAT:
		return stat_text(t, max);
	case SF_DISKSTATS:
		return diskstats_text(t, max);
	case SF_PARTITIONS:
		return partitions_text(t, max);
	case SF_FILESYSTEMS:
		return filesystems_text(t, max);
	case SF_HOSTNAME:
		/* the name uname tells, the network settings' (so_gethostname) */
		if ( so_gethostname((char *)v, sizeof(v)) < E_OK || v[0] == 0 ) knl_strcpy((char *)v, "tessronos");
		n = knl_oj_put(t, n, max, (CONST char *)v);
		return knl_oj_put(t, n, max, "\n");
	case SF_OSRELEASE:
		return knl_oj_put(t, n, max, LX_UTS_RELEASE "\n");
	case SF_OSTYPE:
		return knl_oj_put(t, n, max, LX_UTS_SYSNAME "\n");
	case SF_KVERSION:
		return knl_oj_put(t, n, max, LX_UTS_VERSION "\n");
	case SF_UPTIME:
		prc_sum(&s);
		all_ms = up * (UD)knl_num_prc;
		idle = ( all_ms > s.cpu_ms ) ? all_ms - s.cpu_ms : 0;
		n = put_cent(t, n, max, up / 10);
		n = knl_oj_put(t, n, max, " ");
		n = put_cent(t, n, max, idle / 10);
		return knl_oj_put(t, n, max, "\n");
	case SF_VERSION:
		/* as Linux's: the release uname tells, what the system is and was built as, uname's version */
		n = knl_oj_put(t, n, max, LX_UTS_SYSNAME " version " LX_UTS_RELEASE " (TessronOS ");
		(void)info_value("VERSION", v, sizeof(v));
		n = knl_oj_put(t, n, max, (CONST char *)v);
		n = knl_oj_put(t, n, max, " ");
		(void)info_value("KERNEL", v, sizeof(v));
		n = knl_oj_put(t, n, max, (CONST char *)v);
		n = knl_oj_put(t, n, max, " ");
		(void)info_value("BUILD", v, sizeof(v));
		n = knl_oj_put(t, n, max, (CONST char *)v);
		return knl_oj_put(t, n, max, ") " LX_UTS_VERSION "\n");
	case SF_LOADAVG: {
		UD	la[3];

		prc_sum(&s);
		la_take(s.nrun, la);
		for ( i = 0; i < 3; i++ ) {
			n = put_cent(t, n, max, ( la[i] * 100 + LA_ONE / 2 ) >> LA_SHIFT);
			n = knl_oj_put(t, n, max, " ");
		}
		n = knl_oj_put_num(t, n, max, s.nrun);
		n = knl_oj_put(t, n, max, "/");
		n = knl_oj_put_num(t, n, max, s.ntsk);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, s.last);
		return knl_oj_put(t, n, max, "\n");
	}
	case SF_MMAPMIN:
		/* the lowest address a Linux program may map (lx.h): nothing of it is below */
		n = knl_oj_put_num(t, n, max, (D)LX_MIN_VA);
		return knl_oj_put(t, n, max, "\n");
	case SF_OVERCOMMIT:
		/* 1, always: a writable reservation takes its pages only as they are touched (ts_map_mem) */
		return knl_oj_put(t, n, max, "1\n");
	case SF_MOUNTS:
		return mounts_text(t, max);
	default:
		return E_NOEXS;
	}
}

/* Whether a task of the process is running or ready to run */
LOCAL BOOL any_runs( ID pid )
{
	ID	tids[TS_PRC_TSK_MAX];
	T_RTSK	rt;
	INT	nt, k;

	nt = knl_own_list(TK_OWN_TSK, pid, tids, TS_PRC_TSK_MAX);
	for ( k = 0; k < nt && k < TS_PRC_TSK_MAX; k++ ) {
		if ( tk_ref_tsk(tids[k], &rt) >= E_OK && ( rt.tskstat & ( TTS_RUN | TTS_RDY ) ) != 0 ) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * The letter of a state, as Linux's files say it: R a task of it runs or
 * is ready to, S all of them wait, T stopped by a signal, X ending, Z
 * ended and not yet waited for
 */
LOCAL char state_letter( UINT st, CONST T_PRCINFO *pi )
{
	if ( st != PS_RUNNING ) {
		return ( st == PS_EXITING ) ? 'X' : 'Z';
	}
	return pi->stopped ? 'T' : any_runs(pi->pid) ? 'R' : 'S';
}

/* What a state letter is called in status */
LOCAL CONST char *state_word( char c )
{
	switch ( c ) {
	case 'R':	return "R (running)";
	case 'S':	return "S (sleeping)";
	case 'T':	return "T (stopped)";
	case 'X':	return "X (dead)";
	default:	return "Z (zombie)";
	}
}

/* The bytes of the pages a process's space has (Linux's resident set): its mapped stretches added up */
LOCAL UD rss_of( ID pid )
{
	UBINT	*s, *e;
	UINT	*pr;
	INT	room = 64, k, i;
	UD	b = 0;

	for ( ;; ) {
		s = (UBINT *)Kmalloc(sizeof(UBINT) * (SZ)room);
		e = (UBINT *)Kmalloc(sizeof(UBINT) * (SZ)room);
		pr = (UINT *)Kmalloc(sizeof(UINT) * (SZ)room);
		k = ( s == NULL || e == NULL || pr == NULL ) ? E_NOMEM : knl_prc_runs(pid, s, e, pr, room, NULL);
		if ( k >= 0 && k <= room ) break;
		if ( s != NULL ) Kfree(s);
		if ( e != NULL ) Kfree(e);
		if ( pr != NULL ) Kfree(pr);
		if ( k < 0 ) return 0;
		room = k;
	}
	for ( i = 0; i < k; i++ ) b += (UD)( e[i] - s[i] );
	Kfree(s);
	Kfree(e);
	Kfree(pr);
	return b;
}

IMPORT ID knl_ttydev_fg( INT no );		/* fs/devfs.c */

/* A terminal's number as Linux's tty_nr says it: the device ptsN is, major 5 and minor N (devfs's st_rdev) */
LOCAL UD tty_nr( INT no )
{
	return ( no < 0 ) ? 0 : (UD)( ( (UINT)no & 0xFF ) | ( 5U << 8 ) | ( ( (UINT)no & ~0xFFU ) << 12 ) );
}

/* The file it was started from, at most 15 bytes as Linux's comm */
LOCAL INT comm_of( ID pid, UB *b )
{
	UB	f[TS_FLT_FILE + 1];
	INT	n = knl_prc_file_peek(pid, f, sizeof(f));

	n = (INT)knl_utf8_fit(f, (SZ)n, 15);
	knl_memcpy(b, f, n);
	b[n] = 0;
	return n;
}

/*
 * maps, or with smaps each stretch followed by what it holds, as Linux's
 * smaps says it: a stretch has its pages as they are touched and none of
 * them is shared or swapped, so all of it is told resident and private
 * (rss_of counts it so too)
 */
LOCAL INT smap_lines( UB *t, INT n, INT max, UD bytes )
{
	static CONST char *CONST all[] = { "Size", "KernelPageSize", "MMUPageSize", "Rss", "Pss",
					    "Shared_Clean", "Shared_Dirty", "Private_Clean", "Private_Dirty",
					    "Referenced", "Anonymous", "Swap", "SwapPss", "Locked" };
	INT	i;

	for ( i = 0; i < (INT)( sizeof(all) / sizeof(all[0]) ) && n >= 0; i++ ) {
		switch ( i ) {
		case 1: case 2:
			n = put_kb(t, n, max, all[i], PG);
			break;
		case 0: case 3: case 4: case 8: case 9: case 10:
			n = put_kb(t, n, max, all[i], bytes);
			break;
		default:
			n = put_kb(t, n, max, all[i], 0);
			break;
		}
	}
	return n;
}

LOCAL INT maps_text( ID pid, UB *t, INT max, BOOL smaps )
{
	UBINT	*s, *e, brk = 0;
	UINT	*pr;
	UB	f[TS_FLT_FILE + 1];
	INT	room = 64, k, i, n = 0;

	for ( ;; ) {
		s = (UBINT *)Kmalloc(sizeof(UBINT) * (SZ)room);
		e = (UBINT *)Kmalloc(sizeof(UBINT) * (SZ)room);
		pr = (UINT *)Kmalloc(sizeof(UINT) * (SZ)room);
		if ( s == NULL || e == NULL || pr == NULL ) {
			k = E_NOMEM;
		} else {
			k = knl_prc_runs(pid, s, e, pr, room, &brk);
		}
		if ( k >= 0 && k <= room ) break;
		if ( s != NULL ) Kfree(s);
		if ( e != NULL ) Kfree(e);
		if ( pr != NULL ) Kfree(pr);
		if ( k < 0 ) return k;
		room = k;
	}
	(void)knl_prc_file_peek(pid, f, sizeof(f));
	for ( i = 0; i < k && n >= 0; i++ ) {
		n = put_hex(t, n, max, (UD)s[i], 8);
		n = knl_oj_put(t, n, max, "-");
		n = put_hex(t, n, max, (UD)e[i], 8);
		n = knl_oj_put(t, n, max, ( pr[i] & TS_MEM_WRITE ) ? " rw" : " r-");
		n = knl_oj_put(t, n, max, ( pr[i] & TS_MEM_EXEC ) ? "xp" : "-p");
		n = knl_oj_put(t, n, max, " 00000000 00:00 0");
		if ( brk != 0 && e[i] <= ( ( brk + PG - 1 ) & ~(UBINT)( PG - 1 ) ) && i == 0 ) {
			n = knl_oj_put(t, n, max, "\t\t");
			n = knl_oj_put(t, n, max, (CONST char *)f);	/* the image, from the lowest address */
		}
		n = knl_oj_put(t, n, max, "\n");
		if ( smaps ) n = smap_lines(t, n, max, (UD)( e[i] - s[i] ));
	}
	Kfree(s);
	Kfree(e);
	Kfree(pr);
	return n;
}

/* A file of a process */
LOCAL INT prc_text( ID pid, UINT pf, UB *t, INT max )
{
	T_RPRC		rp;
	T_PRCINFO	pi;
	CONST T_OBCRD	*crd;
	CONST T_PRCVIEW	*v = pv_hook;
	UB		c[16];
	INT		n = 0, i;
	UD		pages, rss;

	if ( ts_ref_prc(pid, &rp) < E_OK || knl_prc_info(pid, &pi) < E_OK ) {
		return E_NOEXS;
	}
	pages = ( pi.memsz + PG - 1 ) / PG;
	switch ( pf ) {
	case PF_CMDLINE: {
		UB		f[TS_FLT_FILE + 1];

		if ( v != NULL && v->cmdline != NULL ) {
			n = v->cmdline(pid, t, max);
			if ( n != E_NOEXS ) {
				return ( n >= max ) ? -1 : n;
			}
		}
		n = knl_prc_file_peek(pid, f, sizeof(f));	/* its file, ended by a nought */
		if ( n + 1 >= max ) {
			return -1;
		}
		knl_memcpy(t, f, n);
		t[n] = 0;
		return n + 1;
	}
	case PF_ENVIRON:
		if ( v != NULL && v->environ != NULL ) {
			n = v->environ(pid, t, max);
			if ( n != E_NOEXS ) {
				return ( n >= max ) ? -1 : n;
			}
		}
		return 0;
	case PF_COMM:
		(void)comm_of(pid, c);
		n = knl_oj_put(t, n, max, (CONST char *)c);
		return knl_oj_put(t, n, max, "\n");
	case PF_MOUNTS:
		return mounts_text(t, max);
	case PF_STATUS:
		crd = knl_ob_crd_of(pid);
		(void)comm_of(pid, c);
		n = knl_oj_put(t, n, max, "Name:\t");
		n = knl_oj_put(t, n, max, (CONST char *)c);
		n = knl_oj_put(t, n, max, "\nState:\t");
		n = knl_oj_put(t, n, max, state_word(state_letter(rp.state, &pi)));
		n = knl_oj_put(t, n, max, "\nTgid:\t");
		n = knl_oj_put_num(t, n, max, pid);
		n = knl_oj_put(t, n, max, "\nPid:\t");
		n = knl_oj_put_num(t, n, max, pid);
		n = knl_oj_put(t, n, max, "\nPPid:\t");
		n = knl_oj_put_num(t, n, max, rp.ppid);
		for ( i = 0; i < 2; i++ ) {
			UINT	id = ( i == 0 ) ? knl_fs_uid_of(&crd->user)
				   : ( crd->ngrp > 0 ) ? knl_fs_uid_of(&crd->grp[0]) : 0;
			INT	k;

			n = knl_oj_put(t, n, max, ( i == 0 ) ? "\nUid:" : "\nGid:");
			for ( k = 0; k < 4; k++ ) {
				n = knl_oj_put(t, n, max, "\t");
				n = knl_oj_put_num(t, n, max, (D)id);
			}
		}
		n = knl_oj_put(t, n, max, "\nThreads:\t");
		n = knl_oj_put_num(t, n, max, pi.ntsk);
		n = knl_oj_put(t, n, max, "\n");
		n = put_kb(t, n, max, "VmSize", pi.memsz);
		return put_kb(t, n, max, "VmRSS", rss_of(pid));
	case PF_STATM:
		/* size resident shared text lib data dt, in pages */
		rss = rss_of(pid) / PG;
		n = knl_oj_put_num(t, n, max, (D)pages);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, (D)rss);
		n = knl_oj_put(t, n, max, " 0 0 0 ");
		n = knl_oj_put_num(t, n, max, (D)pages);
		return knl_oj_put(t, n, max, " 0\n");
	case PF_STAT: {
		ID	fg = ( pi.ctty >= 0 ) ? knl_ttydev_fg(pi.ctty) : 0;
		INT	nice, rtp;
		PRI	base;

		(void)comm_of(pid, c);
		n = knl_oj_put_num(t, n, max, pid);
		n = knl_oj_put(t, n, max, " (");
		n = knl_oj_put(t, n, max, (CONST char *)c);
		n = knl_oj_put(t, n, max, ") ");
		c[0] = (UB)state_letter(rp.state, &pi);
		c[1] = 0;
		n = knl_oj_put(t, n, max, (CONST char *)c);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, rp.ppid);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, pi.pgid);				/* pgrp */
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, pi.sid);				/* session */
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, (D)tty_nr(pi.ctty));		/* tty_nr */
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, ( fg > 0 ) ? fg : -1);		/* tpgid */
		/* flags minflt cminflt majflt cmajflt */
		n = knl_oj_put(t, n, max, " 0 0 0 0 0 ");
		n = knl_oj_put_num(t, n, max, (D)( pi.cpu_ms / ( 1000 / USER_HZ ) ));	/* utime */
		/* stime cutime cstime */
		n = knl_oj_put(t, n, max, " 0 0 0 ");
		/* priority and nice as Linux's: 20 + nice, or -1 - rt_priority in the real-time band */
		if ( knl_prc_nice(pid, &nice, &base) < E_OK ) {
			nice = 0;
			base = CNF_PRC_PRI;
		}
		rtp = ( base <= CNF_RT_PRI_LAST ) ? CNF_RT_PRI_LAST + 1 - base : 0;	/* 1..15, more urgent higher */
		n = knl_oj_put_num(t, n, max, ( rtp > 0 ) ? -1 - rtp : 20 + nice);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, ( rtp > 0 ) ? 0 : nice);
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, pi.ntsk);
		n = knl_oj_put(t, n, max, " 0 ");			/* itrealvalue */
		n = knl_oj_put_num(t, n, max, (D)( pi.start_ms / ( 1000 / USER_HZ ) ));	/* starttime */
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, (D)pi.memsz);		/* vsize */
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, (D)( rss_of(pid) / PG ));	/* rss */
		for ( i = 25; i <= 52; i++ ) {
			n = knl_oj_put(t, n, max, " ");
			if ( i == 40 ) {				/* rt_priority */
				n = knl_oj_put_num(t, n, max, rtp);
			} else if ( i == 41 ) {				/* policy: SCHED_FIFO or SCHED_OTHER */
				n = knl_oj_put_num(t, n, max, ( rtp > 0 ) ? 1 : 0);
			} else {
				n = knl_oj_put(t, n, max, "0");
			}
		}
		return knl_oj_put(t, n, max, "\n");
	}
	case PF_MAPS:
	case PF_SMAPS:
		return maps_text(pid, t, max, (BOOL)( pf == PF_SMAPS ));
	default:
		return E_NOEXS;
	}
}

/* ---------------------------------------------------------------- the records */

/* What a record is made of: the object and the record */
typedef struct {
	PWHAT	w;
	TS_UUID	u;
	INT	recno;
} PREC;

/* The name of an object of the manager, at most max - 1 bytes */
LOCAL INT name_of( CONST PWHAT *w, UB *out, INT max )
{
	switch ( w->kind ) {
	case PK_LIST:	return knl_oj_put(out, 0, max, "proc");
	case PK_PROC:	return knl_oj_put_num(out, 0, max, w->pid);
	case PK_SYS:	return knl_oj_put(out, 0, max, sf_name[w->num]);
	case PK_SDIR:	return knl_oj_put(out, 0, max, sd_name[w->num]);
	case PK_NET:	return knl_oj_put(out, 0, max, ( w->num < LXN_N ) ? knl_lx_net_name[w->num] : "net");
	case PK_EXE:	return knl_oj_put(out, 0, max, "exe");
	case PK_CWD:	return knl_oj_put(out, 0, max, "cwd");
	case PK_FILE:	return knl_oj_put(out, 0, max, pf_name[w->num]);
	case PK_FD:	return knl_oj_put(out, 0, max, "fd");
	case PK_FDENT:	return knl_oj_put_num(out, 0, max, (D)w->num);
	case PK_SESS: {
		INT	n = knl_oj_put(out, 0, max, "session ");

		return knl_oj_put_num(out, n, max, (D)w->num);
	}
	default:	return E_NOEXS;
	}
}


/* The head of a record of xmlTAD, named as the object */
LOCAL INT tad_head( CONST PWHAT *w, UB *t, INT max )
{
	UB	name[24];
	INT	n;

	(void)name_of(w, name, sizeof(name));
	n = knl_oj_put(t, 0, max, "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"");
	n = knl_oj_put(t, n, max, (CONST char *)name);
	return knl_oj_put(t, n, max, "\"><document>");
}

LOCAL INT tad_tail( UB *t, INT n, INT max )
{
	return knl_oj_put(t, n, max, "</document></tad>");
}

/* A link to the object below process pid, named */
LOCAL INT below_link( ID pid, UINT code, UINT num, CONST char *name, UB *t, INT n, INT max )
{
	TS_UUID	u;

	if ( below(pid, code, num, &u) < E_OK ) {
		return n;
	}
	return knl_obdev_link(t, n, max, &u, (CONST UB *)name);
}

/*
 * A paragraph with a link for each socket the process has open: the
 * table is asked how many there are first and taken as large, asked
 * again larger when more were opened in between. Answers the position,
 * -1 when t is full, or E_NOMEM.
 */
LOCAL INT socket_links( ID pid, UB *t, INT n, INT max )
{
	INT	*nums;
	TS_UUID	*u;
	UB	name[24];
	INT	room, k, i;

	room = knl_so_obj_list(pid, NULL, NULL, 0);
	for ( ;; ) {
		if ( room <= 0 ) {
			return n;
		}
		nums = (INT *)Kmalloc(sizeof(INT) * (SZ)room);
		u = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
		if ( nums == NULL || u == NULL ) {
			if ( nums != NULL ) Kfree(nums);
			if ( u != NULL ) Kfree(u);
			return E_NOMEM;
		}
		k = knl_so_obj_list(pid, nums, u, room);
		if ( k <= room ) {
			break;
		}
		Kfree(nums);
		Kfree(u);
		room = k;
	}
	for ( i = 0; i < k; i++ ) {
		INT	p = knl_oj_put(name, 0, sizeof(name), "socket ");

		(void)knl_oj_put_num(name, p, sizeof(name), nums[i]);
		n = knl_obdev_link(t, n, max, &u[i], name);
	}
	Kfree(nums);
	Kfree(u);
	return n;
}

/*
 * A paragraph with a link for each end of a stream the process holds a
 * key to (obstrm.c), as many as there are, taken the same way
 */
LOCAL INT stream_links( ID pid, UB *t, INT n, INT max )
{
	TS_UUID	*u;
	INT	room, k, i;

	room = knl_ob_key_objs(pid, OB_T_CHANNEL, OB_S_STREAM, NULL, 0);
	for ( ;; ) {
		if ( room <= 0 ) {
			return n;
		}
		u = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
		if ( u == NULL ) {
			return E_NOMEM;
		}
		k = knl_ob_key_objs(pid, OB_T_CHANNEL, OB_S_STREAM, u, room);
		if ( k <= room ) {
			break;
		}
		Kfree(u);
		room = k;
	}
	for ( i = 0; i < k; i++ ) {
		n = knl_obdev_link(t, n, max, &u[i], (CONST UB *)"stream");
	}
	Kfree(u);
	return n;
}

LOCAL CONST char *state_name( UINT st )
{
	switch ( st ) {
	case PS_RUNNING:	return "running";
	case PS_EXITING:	return "exiting";
	case PS_ZOMBIE:		return "ended";
	default:		return "none";
	}
}

/* What the process is doing, as xmlTAD, and the objects below it */
LOCAL INT status_text( CONST PWHAT *w, UB *t, INT max )
{
	T_RPRC	rp;
	TS_UUID	prog;
	INT	n, i;
	ID	pid = w->pid;

	if ( ts_ref_prc(pid, &rp) < E_OK ) {
		return E_NOEXS;
	}
	n = tad_head(w, t, max);
	n = knl_oj_put(t, n, max, "<p>pid ");
	n = knl_oj_put_num(t, n, max, rp.pid);
	n = knl_oj_put(t, n, max, ", parent ");
	n = knl_oj_put_num(t, n, max, rp.ppid);
	n = knl_oj_put(t, n, max, ", ");
	n = knl_oj_put(t, n, max, state_name(rp.state));
	n = knl_oj_put(t, n, max, ", exit code ");
	n = knl_oj_put_num(t, n, max, rp.exitcd);
	n = knl_oj_put(t, n, max, ", memory ");
	n = knl_oj_put_num(t, n, max, (D)rp.memsz);
	n = knl_oj_put(t, n, max, " bytes</p>");
	if ( prog_of(pid, &prog) >= E_OK ) {
		n = below_link(pid, C_EXE, 0, "exe", t, n, max);
	}
	if ( cwd_of(pid, &prog) >= E_OK ) {
		n = below_link(pid, C_CWD, 0, "cwd", t, n, max);
	}
	for ( i = 0; i < PF_N; i++ ) {
		n = below_link(pid, C_FILE, (UINT)i, pf_name[i], t, n, max);
	}
	n = below_link(pid, C_FD, 0, "fd", t, n, max);
	n = socket_links(pid, t, n, max);
	if ( n < -1 ) {
		return n;
	}
	n = stream_links(pid, t, n, max);
	if ( n < -1 ) {
		return n;
	}
	return tad_tail(t, n, max);
}

/*
 * The numbers of the sessions there are, in memory of their own (Kfree
 * it), the table asked how many first and asked again larger when more
 * were made in between: how many, or E_NOMEM
 */
LOCAL INT ses_all( ID **p_sids )
{
	ID	*sids;
	INT	room = knl_ses_list(NULL, 0), k;

	for ( ;; ) {
		sids = (ID *)Kmalloc(sizeof(ID) * (SZ)( room + 1 ));
		if ( sids == NULL ) {
			return E_NOMEM;
		}
		k = knl_ses_list(sids, room + 1);
		if ( k <= room + 1 ) {
			*p_sids = sids;
			return k;
		}
		Kfree(sids);
		room = k;
	}
}

/* A link to each session credentials me see, named as its owner */
LOCAL INT session_links( CONST T_OBCRD *me, UB *t, INT n, INT max )
{
	T_SESINFO	si;
	ID		*sids;
	INT		ns, i;

	ns = ses_all(&sids);
	if ( ns < 0 ) {
		return n;
	}
	for ( i = 0; i < ns && n >= 0; i++ ) {
		if ( !ses_seen_by(me, sids[i]) || knl_ses_info(sids[i], &si) < E_OK ) {
			continue;
		}
		if ( !knl_ob_uuid_zero(&si.uuid) ) {
			n = knl_obdev_link(t, n, max, &si.uuid, ( si.name != NULL ) ? si.name : (CONST UB *)"");
		}
		if ( si.name != NULL ) Kfree(si.name);
	}
	Kfree(sids);
	return n;
}

LOCAL CONST char *ses_state_name( UINT st )
{
	switch ( st ) {
	case OB_SES_ACTIVE:	return "active";
	case OB_SES_LOCKED:	return "locked";
	case OB_SES_ENDING:	return "ending";
	default:		return "none";
	}
}

/*
 * A session's record 0: its number and state, and links to its owner's
 * user object, the owner's own object in USERS, its tray, what the session's
 * scripts share (SYSROLE_MS_SHARED), and the processes of the session
 * the reader sees, each named by its number
 */
LOCAL INT session_text( CONST PWHAT *w, UB *t, INT max )
{
	T_SESINFO	si;
	T_OBREF		r;
	TS_UUID		u;
	ID		*pids, mine = ts_get_pid();
	CONST T_OBCRD	*me = knl_ob_crd_of(mine);
	T_PRCINFO	pi;
	UB		name[16];
	INT		n, np, i;

	if ( knl_ses_info((ID)w->num, &si) < E_OK ) {
		return E_NOEXS;
	}
	n = tad_head(w, t, max);
	n = knl_oj_put(t, n, max, "<p>session ");
	n = knl_oj_put_num(t, n, max, si.sid);
	n = knl_oj_put(t, n, max, ", ");
	n = knl_oj_put(t, n, max, ses_state_name(si.state));
	n = knl_oj_put(t, n, max, ", processes ");
	n = knl_oj_put_num(t, n, max, si.nprc);
	n = knl_oj_put(t, n, max, "</p>");
	if ( ob_ref_obj(&si.user, &r) >= E_OK ) {
		n = knl_obdev_link(t, n, max, &si.user, ( si.name != NULL ) ? si.name : (CONST UB *)"user");
	}
	if ( si.sid != OB_SES_SYSTEM && knl_usres_find(&si.user, NULL, OB_USR_FIND, &u) >= E_OK ) {
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)"usres");
	}
	if ( knl_tray_uuid(si.sid, &u) >= E_OK ) {
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)"tray");
	}
	if ( knl_ses_shared(si.sid, &u) >= E_OK ) {
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)"microscript");
	}
	if ( si.name != NULL ) Kfree(si.name);
	np = knl_prc_list_all(&pids);
	for ( i = 0; i < np && pids != NULL && n >= 0; i++ ) {
		if ( knl_ses_of(pids[i]) != si.sid || !seen_by(me, mine, pids[i])
		  || knl_prc_info(pids[i], &pi) < E_OK || pi.done
		  || knl_prc_uuid(pids[i], &u, NULL) < E_OK || knl_ob_uuid_zero(&u) ) {
			continue;
		}
		(void)knl_oj_put_num(name, 0, sizeof(name), pids[i]);
		n = knl_obdev_link(t, n, max, &u, name);
	}
	if ( pids != NULL ) Kfree(pids);
	return tad_tail(t, n, max);
}

/* A link to each box and file of the system's in box sd (SD_TOP: proc), named as Linux names it */
LOCAL INT sys_links( INT sd, UB *t, INT n, INT max )
{
	TS_UUID	u;
	INT	i;

	for ( i = 0; i < SD_N; i++ ) {
		if ( sd_in[i] != sd ) continue;
		derive(&ob_uuid_proc, C_SDIR, (UINT)i, &u);
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)sd_name[i]);
	}
	for ( i = 0; i < SF_N; i++ ) {
		if ( sf_in[i] != sd ) continue;
		derive(&ob_uuid_proc, C_SYS, (UINT)i, &u);
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)sf_name[i]);
	}
	if ( sd == SD_TOP ) {
		derive(&ob_uuid_proc, C_NET, LXN_N, &u);	/* net */
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)"net");
	}
	return n;
}

/* net: its record 0, a link to each of its files, the network as Linux's programs read it */
LOCAL INT net_text( CONST PWHAT *w, UB *t, INT max )
{
	TS_UUID	u;
	INT	i, n = tad_head(w, t, max);

	for ( i = 0; i < LXN_N; i++ ) {
		derive(&ob_uuid_proc, C_NET, (UINT)i, &u);
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)knl_lx_net_name[i]);
	}
	return tad_tail(t, n, max);
}

/* proc's record 0: the processes the reader sees whose end is not told yet, the sessions it sees, and the system's files and boxes */
LOCAL INT list_text( CONST PWHAT *w, UB *t, INT max )
{
	ID		*pids, mine = ts_get_pid();
	CONST T_OBCRD	*me = knl_ob_crd_of(mine);
	T_PRCINFO	pi;
	TS_UUID		u;
	UB		name[16];
	INT		np, i, n;

	n = tad_head(w, t, max);
	np = knl_prc_list_all(&pids);
	for ( i = 0; i < np && pids != NULL && n >= 0; i++ ) {
		if ( !seen_by(me, mine, pids[i])
		  || knl_prc_info(pids[i], &pi) < E_OK || pi.done
		  || knl_prc_uuid(pids[i], &u, NULL) < E_OK || knl_ob_uuid_zero(&u) ) {
			continue;
		}
		(void)knl_oj_put_num(name, 0, sizeof(name), pids[i]);
		n = knl_obdev_link(t, n, max, &u, name);
	}
	if ( pids != NULL ) Kfree(pids);
	n = session_links(me, t, n, max);
	n = sys_links(SD_TOP, t, n, max);
	return tad_tail(t, n, max);
}

/* A box of the system's files: its record 0, a link to each box and file in it */
LOCAL INT sdir_text( CONST PWHAT *w, UB *t, INT max )
{
	INT	n = tad_head(w, t, max);

	n = sys_links((INT)w->num, t, n, max);
	return tad_tail(t, n, max);
}

/* proc's record 1: the table of the processes the reader sees */
LOCAL INT table_text( UB *t, INT max )
{
	ID		*pids, mine = ts_get_pid();
	CONST T_OBCRD	*me = knl_ob_crd_of(mine);
	T_PRCINFO	pi;
	UB		*nm, role[TS_PRC_ROLE];
	SZ		nl;
	INT		np, i, n;

	n = knl_oj_put(t, 0, max, "pid\tppid\tstate\tflags\tincall\ttasks\tmemory\tcpu_ms\tuid\tsession\trole\tname\n");
	np = knl_prc_list_all(&pids);
	for ( i = 0; i < np && pids != NULL && n >= 0; i++ ) {
		char	fl[4];
		INT	k = 0, rl;

		if ( !seen_by(me, mine, pids[i]) || knl_prc_info(pids[i], &pi) < E_OK || pi.done ) {
			continue;
		}
		n = knl_oj_put_num(t, n, max, pi.pid);
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, pi.ppid);
		n = knl_oj_put(t, n, max, ( pi.state == PS_RUNNING && !pi.ending ) ? "\tR\t"
			       : ( pi.state == PS_RUNNING || pi.state == PS_EXITING ) ? "\tX\t" : "\tZ\t");
		if ( pi.sys ) fl[k++] = 's';
		if ( pi.ending ) fl[k++] = 'e';
		if ( pi.killed ) fl[k++] = 'k';
		if ( k == 0 ) fl[k++] = '-';
		fl[k] = 0;
		n = knl_oj_put(t, n, max, fl);
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, pi.incall);
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, pi.ntsk);
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, (D)pi.memsz);
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, (D)pi.cpu_ms);
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, (D)knl_fs_uid_of(&knl_ob_crd_of(pi.pid)->user));
		n = knl_oj_put(t, n, max, "\t");
		n = knl_oj_put_num(t, n, max, (D)knl_ses_of(pi.pid));
		n = knl_oj_put(t, n, max, "\t");
		rl = knl_prc_role(pi.pid, role, sizeof(role));
		n = put_flat(t, n, max, role, ( rl > 0 ) ? rl : 0);
		n = knl_oj_put(t, n, max, "\t");
		nl = 0;
		nm = knl_prc_name_dup(pi.pid, &nl);
		if ( nm != NULL ) {
			n = put_flat(t, n, max, nm, (INT)nl);
			Kfree(nm);
		}
		n = knl_oj_put(t, n, max, "\n");
	}
	if ( pids != NULL ) Kfree(pids);
	return n;
}

/* fd's record 0: a link named by each descriptor's number */
LOCAL INT fd_text( CONST PWHAT *w, UB *t, INT max )
{
	INT	*nums, k, i, n;
	TS_UUID	*u, d;
	UB	name[16];

	k = fd_list(w->pid, &nums, &u);
	if ( k < 0 ) {
		return k;
	}
	n = tad_head(w, t, max);
	for ( i = 0; i < k; i++ ) {
		if ( below(w->pid, C_FDENT, (UINT)nums[i], &d) < E_OK ) continue;
		(void)knl_oj_put_num(name, 0, sizeof(name), nums[i]);
		n = knl_obdev_link(t, n, max, &d, name);
	}
	Kfree(nums);
	Kfree(u);
	return tad_tail(t, n, max);
}

/*
 * The link text of a descriptor or of the working directory of a
 * process the caller sees, as readlink of /proc/<pid>/fd/N and cwd says
 * it (T_PRCVIEW's fdpath): its length; with buf NULL only whether u is
 * such a link (0)
 */
EXPORT INT knl_obprc_link_text( CONST TS_UUID *u, char *buf, INT max )
{
	CONST T_PRCVIEW	*v = pv_hook;
	PWHAT		w;

	if ( v == NULL || v->fdpath == NULL || !what_seen(u, &w) || ( w.kind != PK_FDENT && w.kind != PK_CWD ) ) {
		return E_NOEXS;
	}
	if ( buf == NULL ) {
		char	c[1];
		INT	n = v->fdpath(w.pid, ( w.kind == PK_CWD ) ? -1 : (INT)w.num, c, 0);

		return ( n < 0 ) ? E_NOEXS : 0;
	}
	return v->fdpath(w.pid, ( w.kind == PK_CWD ) ? -1 : (INT)w.num, buf, max);
}

/* The object another name stands for: exe's program, cwd's box, a descriptor's object */
LOCAL ER alias_target( CONST PWHAT *w, TS_UUID *p_u )
{
	ER	er;

	if ( w->kind == PK_EXE ) {
		return prog_of(w->pid, p_u);
	}
	if ( w->kind == PK_CWD ) {
		er = cwd_of(w->pid, p_u);
		return ( er >= E_OK && knl_ob_uuid_zero(p_u) ) ? E_NOEXS : er;
	}
	return fd_target(w->pid, w->num, p_u);
}

/* The text of a file of the system or of a process */
LOCAL INT file_text( CONST PWHAT *w, UB *t, INT max )
{
	return ( w->kind == PK_SYS ) ? sys_text(w->num, t, max)
	     : ( w->kind == PK_NET ) ? knl_lx_net_text(w->num, t, max) : prc_text(w->pid, w->num, t, max);
}

LOCAL INT file_make( void *ctx, UB *t, INT max )
{
	return file_text((CONST PWHAT *)ctx, t, max);
}

/* A file's text as xmlTAD: a paragraph for each line */
LOCAL INT file_tad( CONST PWHAT *w, UB *t, INT max )
{
	UB	*x;
	INT	len, i, n;

	len = knl_oj_make(file_make, (void *)w, &x);
	if ( len < 0 ) {
		return len;
	}
	n = tad_head(w, t, max);
	n = knl_oj_put(t, n, max, "<p>");
	for ( i = 0; i < len && n >= 0; i++ ) {
		char	c[2];

		switch ( x[i] ) {
		case '<':	n = knl_oj_put(t, n, max, "&lt;"); break;
		case '>':	n = knl_oj_put(t, n, max, "&gt;"); break;
		case '&':	n = knl_oj_put(t, n, max, "&amp;"); break;
		case '"':	n = knl_oj_put(t, n, max, "&quot;"); break;
		case '\n':	n = knl_oj_put(t, n, max, ( i + 1 < len ) ? "</p><p>" : ""); break;
		default:
			c[0] = (char)( ( x[i] == 0 || x[i] == '\t' ) ? ' ' : x[i] );
			c[1] = 0;
			n = knl_oj_put(t, n, max, c);
		}
	}
	Kfree(x);
	n = knl_oj_put(t, n, max, "</p>");
	return tad_tail(t, n, max);
}

/* A record of any object of the manager */
LOCAL INT rec_make( void *ctx, UB *t, INT max )
{
	CONST PREC	*r = (CONST PREC *)ctx;
	CONST PWHAT	*w = &r->w;
	TS_UUID		u;
	INT		n;

	switch ( w->kind ) {
	case PK_LIST:
		return ( r->recno == OB_PRC_LIST ) ? list_text(w, t, max)
		     : ( r->recno == OB_PRC_TABLE ) ? table_text(t, max) : E_NOEXS;
	case PK_PROC:
		return ( r->recno == 0 ) ? status_text(w, t, max) : E_NOEXS;
	case PK_NET:
		if ( w->num == LXN_N ) {
			return ( r->recno == 0 ) ? net_text(w, t, max) : E_NOEXS;
		}
		return ( r->recno == 0 ) ? file_tad(w, t, max)
		     : ( r->recno == OB_PRC_TEXT ) ? file_text(w, t, max) : E_NOEXS;
	case PK_SYS:
	case PK_FILE:
		return ( r->recno == 0 ) ? file_tad(w, t, max)
		     : ( r->recno == OB_PRC_TEXT ) ? file_text(w, t, max) : E_NOEXS;
	case PK_FD:
		return ( r->recno == 0 ) ? fd_text(w, t, max) : E_NOEXS;
	case PK_SDIR:
		return ( r->recno == 0 ) ? sdir_text(w, t, max) : E_NOEXS;
	case PK_SESS:
		return ( r->recno == 0 ) ? session_text(w, t, max) : E_NOEXS;
	case PK_EXE:
	case PK_CWD:
	case PK_FDENT:
		if ( r->recno != 0 || alias_target(w, &u) < E_OK ) {
			return E_NOEXS;
		}
		n = tad_head(w, t, max);
		n = knl_obdev_link(t, n, max, &u, (CONST UB *)"");
		return tad_tail(t, n, max);
	default:
		return E_NOEXS;
	}
}

/* How many records an object has */
LOCAL INT nrec_of( CONST PWHAT *w )
{
	return ( w->kind == PK_LIST || w->kind == PK_SYS || w->kind == PK_FILE
		 || ( w->kind == PK_NET && w->num < LXN_N ) ) ? 2 : 1;
}

/* ---------------------------------------------------------------- the handles */

LOCAL INT ph_open( CONST TS_UUID *u, CONST PWHAT *w )
{
	INT	i;

	tk_loc_mtx(ph_mtx, TMO_FEVR);
	for ( i = 0; i < ph_cap && ph_tab[i].used; i++ ) ;
	if ( i == ph_cap ) {
		INT	cap = ( ph_cap > 0 ) ? ph_cap * 2 : 32;
		PHND	*nt = (PHND *)Kcalloc((SZ)cap, sizeof(PHND));

		if ( nt == NULL ) {
			tk_unl_mtx(ph_mtx);
			return E_NOMEM;
		}
		if ( ph_tab != NULL ) {
			knl_memcpy(nt, ph_tab, (INT)( sizeof(PHND) * (SZ)ph_cap ));
			Kfree(ph_tab);
		}
		ph_tab = nt;
		ph_cap = cap;
	}
	ph_tab[i].used = TRUE;
	ph_tab[i].w = *w;
	ph_tab[i].u = *u;
	tk_unl_mtx(ph_mtx);
	return i + 1;
}

LOCAL BOOL ph_get( INT h, PWHAT *w, TS_UUID *u )
{
	BOOL	ok = FALSE;

	tk_loc_mtx(ph_mtx, TMO_FEVR);
	if ( h >= 1 && h <= ph_cap && ph_tab[h - 1].used ) {
		*w = ph_tab[h - 1].w;
		if ( u != NULL ) *u = ph_tab[h - 1].u;
		ok = TRUE;
	}
	tk_unl_mtx(ph_mtx);
	return ok;
}

/* ---------------------------------------------------------------- the manager */

LOCAL ER obp_find( CONST TS_UUID *uuid )
{
	PWHAT	w;

	return what_seen(uuid, &w) ? E_OK : E_NOEXS;
}

/* The number of an ID and more: the most a name takes */
#define OBP_NAME_ROOM	24

LOCAL ER obp_refnam( CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize )
{
	UB	t[OBP_NAME_ROOM];
	PWHAT	w;

	if ( !what_seen(uuid, &w) ) {
		return E_NOEXS;
	}
	if ( w.kind == PK_SESS ) {
		T_SESINFO	si;
		ER		er;

		if ( knl_ses_info((ID)w.num, &si) < E_OK ) {
			return E_NOEXS;
		}
		if ( si.name == NULL ) {
			return E_NOMEM;
		}
		er = knl_ob_name_put(si.name, -1, buf, size, p_asize);
		Kfree(si.name);
		return er;
	}
	if ( name_of(&w, t, (INT)sizeof(t)) < 0 ) {
		return E_NOEXS;
	}
	return knl_ob_name_put(t, -1, buf, size, p_asize);
}

LOCAL ER obp_ref( CONST TS_UUID *uuid, T_OBREF *r )
{
	T_RPRC	rp;
	PWHAT	w;

	if ( !what_seen(uuid, &w) ) {
		return E_NOEXS;
	}
	if ( w.kind == PK_PROC ) {
		if ( ts_ref_prc(w.pid, &rp) < E_OK ) {
			return E_NOEXS;
		}
		r->flags = OB_F_VOLATILE;
		r->nrec = 1;
		r->size = rp.memsz;
		return E_OK;
	}
	if ( w.kind == PK_SESS ) {
		r->sub = OB_S_SESSION;
		r->flags = OB_F_VOLATILE;
		r->nrec = 1;
		r->size = 0;
		return E_OK;
	}
	r->sub = ( w.kind == PK_LIST ) ? OB_S_PRCLIST
	       : ( w.kind == PK_SYS || w.kind == PK_FILE || ( w.kind == PK_NET && w.num < LXN_N ) ) ? OB_S_PRCFILE
	       : ( w.kind == PK_FD || w.kind == PK_SDIR || w.kind == PK_NET ) ? OB_S_PRCDIR : OB_S_PRCLINK;
	r->flags = OB_F_VIRTUAL;
	r->nrec = nrec_of(&w);
	r->size = 0;
	return E_OK;
}

/*
 * A process: the user it acts for owns it, rwx------. proc and the
 * boxes of the system's files: the system's, r-xr-xr-x; the system's
 * files r--r--r--, those of a setting rw-r--r-- (sf_mode), though the
 * manager writes none of them. What is below a
 * process: its owner's, r-------- (its descriptors r-x------). The
 * boxes have x, which looks names up in them. Others than the owner and an administrator have
 * nothing of a process, as they do not see it (what_seen); the
 * protection says the same for one judged with other credentials than
 * the caller's (knl_ob_permit_on).
 */
LOCAL ER obp_prot( CONST TS_UUID *uuid, T_OBPRT **p_prt )
{
	PWHAT	w;
	UINT	mode;

	if ( !what_of(uuid, &w) ) {
		return E_NOEXS;
	}
	*p_prt = knl_ob_prt_new(0, 0);
	if ( *p_prt == NULL ) {
		return E_NOMEM;
	}
	if ( w.kind == PK_SESS ) {
		CONST T_OBCRD	*sc = knl_ses_crd((ID)w.num);

		if ( sc == NULL ) {
			Kfree(*p_prt);
			*p_prt = NULL;
			return E_NOEXS;
		}
		knl_ob_prt_default(*p_prt, &knl_ob_crd_system);
		(*p_prt)->owner = sc->user;
		(*p_prt)->group = ob_group_admin;
		(*p_prt)->mode = ( (*p_prt)->mode & ~0777U ) | ( ( w.num == OB_SES_SYSTEM ) ? 0555 : 0500 );
		return E_OK;
	}
	if ( w.kind == PK_LIST || w.kind == PK_SYS || w.kind == PK_SDIR || w.kind == PK_NET ) {
		knl_ob_prt_default(*p_prt, &knl_ob_crd_system);
		(*p_prt)->owner = ob_user_system;
		(*p_prt)->group = ob_group_admin;
		(*p_prt)->mode = ( (*p_prt)->mode & ~0777U ) | ( ( w.kind == PK_SYS ) ? sf_mode[w.num]
					: ( w.kind == PK_NET && w.num < LXN_N ) ? 0444 : 0555 );
		return E_OK;
	}
	knl_ob_prt_default(*p_prt, knl_ob_crd_of(w.pid));
	mode = ( w.kind == PK_PROC ) ? 0700 : ( w.kind == PK_FD ) ? 0500 : 0400;
	(*p_prt)->mode = ( (*p_prt)->mode & ~0777U ) | mode;
	return E_OK;
}

/*
 * The programs the system trusts with its own rights when the kernel
 * starts them: helpers the desktop runs for its own work (実時間メディア,
 * what the player of 実時間制御TAD sounds and shows with), which work on
 * the channels and memory objects it makes for them and are never
 * started for a person's own use. None is in a program box. Such a
 * program says so in its metadata (tessronos.program.trusted), and
 * counts as one only when it is also on the volume of the system box,
 * owned by the system, and not to be written or have its protection
 * changed by anyone but an administrator: only those who may make the
 * system's objects can make one, and an object that only says it is one
 * does not count.
 */
LOCAL BOOL obp_says_trusted( CONST TS_UUID *prog )
{
	UB	b[8];
	SZ	asz = 0;
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD);
	BOOL	yes = FALSE;

	if ( key <= 0 ) {
		return FALSE;
	}
	if ( ob_get_atv(key, (CONST UB *)"tessronos.program.trusted", b, sizeof(b), &asz) >= E_OK
	  && asz == 4 && b[0] == 't' && b[1] == 'r' && b[2] == 'u' && b[3] == 'e' ) {
		yes = TRUE;
	}
	ob_cls_obj(key);
	return yes;
}

EXPORT BOOL knl_ob_trusted( CONST TS_UUID *prog )
{
	CONST T_OBMGR	*m;
	T_OBPRT		*prt;
	TS_UUID		box;
	INT		k;
	BOOL		ok = FALSE;

	if ( prog == NULL ) {
		return FALSE;
	}
	if ( !obp_says_trusted(prog) || ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK
	  || knl_obfile_vol_of(prog) <= 0 || knl_obfile_vol_of(prog) != knl_obfile_vol_of(&box) ) {
		return FALSE;
	}
	m = knl_ob_mgr_of(prog);
	prt = NULL;
	if ( m != NULL && m->prot != NULL && m->prot(prog, &prt) >= E_OK && prt != NULL ) {
		ok = (BOOL)( ts_uuid_cmp(&prt->owner, &ob_user_system) == 0
			  && ( prt->mode & 0002 ) == 0
			  && ( ts_uuid_cmp(&prt->group, &ob_group_admin) == 0 || ( prt->mode & 0020 ) == 0 ) );
		for ( k = 0; ok && k < prt->nacl; k++ ) {
			if ( ( prt->acl[k].ops & ( OB_OP_W | OB_OP_PROT ) ) != 0 ) {
				ok = FALSE;
			}
		}
	}
	if ( prt != NULL ) Kfree(prt);
	return ok;
}

/*
 * Starting a program object, with the argument given. One the kernel
 * starts -- the desktop, for the person working it -- acts for that
 * person (TS_PRC_USER), but for a helper the system trusts, which acts
 * as the system; one a process starts acts as the process does.
 */
LOCAL INT says_withpar( CONST UB *json, INT len );
LOCAL INT says_role( CONST UB *json, INT len, UB *role );

/*
 * The metadata given may say that it ends with its maker
 * (tessronos.process.withParent, TS_PRC_WITHPARENT), and its role among
 * the processes of its program (tessronos.process.role).
 */
LOCAL ER obp_create( CONST T_OBCRE *c, CONST T_OBPRT *prt, TS_UUID *p_uuid )
{
	T_CPRC	cprc;
	ID	vol, pid;

	(void)prt;
	vol = knl_obfile_vol_of(&c->prog);
	if ( vol <= 0 ) {
		return E_NOEXS;
	}
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.arg = c->arg;
	cprc.argsz = c->argsz;
	if ( c->json != NULL && c->jsonsz > 0 && c->jsonsz < 0x3FFFFFFF
	  && says_withpar(c->json, (INT)c->jsonsz) == 1 ) {
		cprc.prcatr |= TS_PRC_WITHPARENT;
	}
	if ( ts_get_pid() <= 0 && !knl_ob_trusted(&c->prog) ) {
		cprc.prcatr = TS_PRC_USER;
	}
	pid = ts_cre_prc_obj(vol, &c->prog, &cprc);
	if ( pid <= 0 ) {
		return ( pid < 0 ) ? (ER)pid : E_SYS;
	}
	if ( c->json != NULL && c->jsonsz > 0 && c->jsonsz < 0x3FFFFFFF ) {
		UB	role[TS_PRC_ROLE];
		INT	rl = says_role(c->json, (INT)c->jsonsz, role);

		if ( rl > 0 ) {
			(void)knl_prc_set_role(pid, role, rl);
		}
	}
	return knl_prc_uuid(pid, p_uuid, NULL);
}

/* Deleting a process ends it; what is below one and proc are not deleted */
LOCAL ER obp_remove( CONST TS_UUID *uuid )
{
	PWHAT	w;

	if ( !what_seen(uuid, &w) ) {
		return E_NOEXS;
	}
	return ( w.kind == PK_PROC ) ? ts_ter_prc(w.pid, TS_ABORT_TERM) : E_OBJ;
}

/* The handle names what the object is, found again from it at each call */
LOCAL INT obp_open( CONST TS_UUID *uuid, UINT ops )
{
	PWHAT	w;

	(void)ops;
	if ( !what_seen(uuid, &w) ) {
		return E_NOEXS;
	}
	return ph_open(uuid, &w);
}

LOCAL ER obp_close( INT h )
{
	tk_loc_mtx(ph_mtx, TMO_FEVR);
	if ( h >= 1 && h <= ph_cap ) {
		ph_tab[h - 1].used = FALSE;
	}
	tk_unl_mtx(ph_mtx);
	return E_OK;
}

LOCAL ER obp_rea( INT h, INT recno, D off, void *buf, SZ size, SZ *p_asize, BOOL nowait )
{
	PREC	r;

	(void)nowait;
	if ( !ph_get(h, &r.w, &r.u) ) {
		return E_ID;
	}
	if ( recno < 0 || recno >= nrec_of(&r.w) ) {
		return E_NOEXS;
	}
	r.recno = recno;
	return knl_oj_make_rea(rec_make, &r, off, buf, size, p_asize);
}

LOCAL ER obp_lrc( INT h, T_OBREC *buf, INT n, INT *p_cnt )
{
	PREC	r;
	UB	*t;
	INT	len, k, nr;

	if ( !ph_get(h, &r.w, &r.u) ) {
		return E_ID;
	}
	nr = nrec_of(&r.w);
	for ( k = 0; k < nr; k++ ) {
		r.recno = k;
		len = knl_oj_make(rec_make, &r, &t);
		if ( len < 0 ) {
			return (ER)len;
		}
		Kfree(t);
		if ( k < n ) {
			buf[k].recno = k;
			buf[k].rt = ( k == 0 ) ? OB_RT_TAD : OB_RT_SYSDATA;
			buf[k].sub = 0;
			buf[k].size = (UD)len;
		}
	}
	*p_cnt = ( n < nr ) ? n : nr;

	return E_OK;
}

LOCAL ER obp_gat( INT h, UB *json, SZ size, SZ *p_asize )
{
	PWHAT	w;
	UB	name[OBP_NAME_ROOM];
	INT	n;

	if ( !ph_get(h, &w, NULL) ) {
		return E_ID;
	}
	(void)name_of(&w, name, sizeof(name));
	n = knl_oj_put(json, 0, (INT)size, "{\"name\":");
	n = knl_oj_put_str(json, n, (INT)size, name);
	if ( w.kind == PK_PROC ) {
		UB	role[TS_PRC_ROLE];
		INT	rl;
		ID	pid = w.pid;

		/* its number as an attribute of its own, so that no one reads it out of the name */
		n = knl_oj_put(json, n, (INT)size, ",\"tessronos\":{\"process\":{\"pid\":");
		n = knl_oj_put_num(json, n, (INT)size, (D)pid);
		n = knl_oj_put(json, n, (INT)size, ( knl_prc_withpar(pid) == 1 )
			       ? ",\"withParent\":true" : ",\"withParent\":false");
		rl = knl_prc_role(pid, role, sizeof(role));
		n = knl_oj_put(json, n, (INT)size, ",\"role\":");
		if ( rl < 0 ) role[0] = 0;
		n = knl_oj_put_str(json, n, (INT)size, role);
		/* the groups of calls it is shut out of (include/ts/sbx.h), 0 for none */
		n = knl_oj_put(json, n, (INT)size, ",\"sandbox\":");
		n = knl_oj_put_num(json, n, (INT)size, (D)( knl_prc_sbx_of(pid) & TS_SBX_ALL ));
		/* the calls its sandbox turned away: in all, per group, and the last one's code */
		{
			UW	r[TS_SBX_NGROUP + 2];
			UB	txt[96];

			if ( !knl_prc_sbx_refused_of(pid, r) ) {
				knl_memset(r, 0, sizeof(r));
			}
			(void)tm_sprintf(txt, (CONST UB *)"total=%d obj=%d net=%d dev=%d gpu=%d proc=%d win=%d sys=%d last=%x",
					 (INT)r[0], (INT)r[1], (INT)r[2], (INT)r[3], (INT)r[4], (INT)r[5], (INT)r[6],
					 (INT)r[7], (UINT)r[8]);
			n = knl_oj_put(json, n, (INT)size, ",\"sandbox_refused\":");
			n = knl_oj_put_str(json, n, (INT)size, txt);
		}
		/* the session it belongs to (obsess.c) */
		n = knl_oj_put(json, n, (INT)size, ",\"session\":");
		n = knl_oj_put_num(json, n, (INT)size, (D)knl_ses_of(pid));
		n = knl_oj_put(json, n, (INT)size, "}}");
	}
	if ( w.kind == PK_SESS ) {
		T_SESINFO	si;
		char		us[TS_UUID_STRLEN + 1];

		if ( knl_ses_info((ID)w.num, &si) < E_OK ) {
			return E_NOEXS;
		}
		n = knl_oj_put(json, 0, (INT)size, "{\"name\":");
		n = knl_oj_put_str(json, n, (INT)size, ( si.name != NULL ) ? si.name : (CONST UB *)"");
		if ( si.name != NULL ) Kfree(si.name);
		(void)ts_uuid_to_str(&si.user, us, sizeof(us));
		n = knl_oj_put(json, n, (INT)size, ",\"tessronos\":{\"session\":{\"id\":");
		n = knl_oj_put_num(json, n, (INT)size, (D)si.sid);
		n = knl_oj_put(json, n, (INT)size, ",\"user\":");
		n = knl_oj_put_str(json, n, (INT)size, (CONST UB *)us);
		n = knl_oj_put(json, n, (INT)size, ",\"state\":");
		n = knl_oj_put_str(json, n, (INT)size, (CONST UB *)ses_state_name(si.state));
		n = knl_oj_put(json, n, (INT)size, ",\"login\":");
		n = knl_oj_put_num(json, n, (INT)size, si.login);
		n = knl_oj_put(json, n, (INT)size, ",\"locked\":");
		n = knl_oj_put_num(json, n, (INT)size, si.locked);
		n = knl_oj_put(json, n, (INT)size, "}}");
	}
	n = knl_oj_put(json, n, (INT)size, "}");
	if ( n < 0 ) {
		return E_LIMIT;
	}
	if ( p_asize != NULL ) {
		*p_asize = n;
	}
	return E_OK;
}

/* tessronos.process.withParent of metadata: 1 true, 0 false, -1 not said */
LOCAL INT says_withpar( CONST UB *json, INT len )
{
	INT	v;
	BOOL	b;

	if ( json == NULL || len <= 0 ) {
		return -1;
	}
	v = knl_oj_path(json, len, "tessronos", "process");
	v = ( v >= 0 ) ? knl_oj_member(json, len, v, "withParent") : -1;
	return ( v >= 0 && knl_oj_bool(json, len, v, &b) ) ? ( b ? 1 : 0 ) : -1;
}

/*
 * tessronos.process.role of metadata: its length put in role (at most
 * TS_PRC_ROLE - 1 bytes, ending in 0), 0 for an empty one, -1 not said
 */
LOCAL INT says_role( CONST UB *json, INT len, UB *role )
{
	UB	buf[TS_PRC_ROLE * 2];
	INT	v, n;

	role[0] = 0;
	if ( json == NULL || len <= 0 ) {
		return -1;
	}
	v = knl_oj_path(json, len, "tessronos", "process");
	v = ( v >= 0 ) ? knl_oj_member(json, len, v, "role") : -1;
	n = ( v >= 0 ) ? knl_oj_str(json, len, v, buf, (INT)sizeof(buf)) : -1;
	if ( n < 0 ) {
		return -1;
	}
	n = (INT)knl_utf8_fit(buf, (SZ)n, TS_PRC_ROLE - 1);	/* never half a character */
	knl_memcpy(role, buf, n);
	role[n] = 0;
	return n;
}

/*
 * What of a process's attributes may be changed: whether it ends with
 * its parent (tessronos.process.withParent) and its role
 * (tessronos.process.role). The rest is made from the process each time
 * it is read and is not kept, and nothing of the other objects is kept.
 */
LOCAL ER obp_sat( INT h, CONST UB *json, SZ size )
{
	PWHAT	w;
	INT	wp = says_withpar(json, (INT)size);
	UB	role[TS_PRC_ROLE];
	INT	rl = says_role(json, (INT)size, role);
	ER	er = E_OK;

	if ( !ph_get(h, &w, NULL) ) {
		return E_ID;
	}
	if ( w.kind != PK_PROC ) {
		return E_OBJ;
	}
	if ( rl >= 0 ) {
		er = knl_prc_set_role(w.pid, role, rl);
	}
	if ( er >= E_OK && wp >= 0 ) {
		er = knl_prc_set_withpar(w.pid, (BOOL)( wp == 1 ));
	}
	return er;
}

/*
 * proc and the process objects the caller sees after from, in the order
 * of their UUIDs: every process there is is looked at, so that asking on
 * from the last one answered reaches them all. What is below them is
 * reached through their links.
 */
LOCAL ER obp_lst( CONST TS_UUID *from, TS_UUID *buf, INT n, INT *p_cnt )
{
	ID	*pids, mine = ts_get_pid();
	CONST T_OBCRD	*me = knl_ob_crd_of(mine);
	TS_UUID	*u;
	ID	*sids;
	INT	np, ns, nu = 0, i, cnt = 0;

	*p_cnt = 0;
	np = knl_prc_list_all(&pids);
	if ( pids == NULL ) {
		return E_NOMEM;
	}
	ns = ses_all(&sids);
	if ( ns < 0 ) {
		Kfree(pids);
		return E_NOMEM;
	}
	u = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( np + ns + 1 ));
	if ( u == NULL ) {
		Kfree(pids);
		Kfree(sids);
		return E_NOMEM;
	}
	u[nu++] = ob_uuid_proc;
	for ( i = 0; i < np; i++ ) {
		if ( seen_by(me, mine, pids[i])
		  && knl_prc_uuid(pids[i], &u[nu], NULL) >= E_OK && !knl_ob_uuid_zero(&u[nu]) ) {
			nu++;
		}
	}
	for ( i = 0; i < ns; i++ ) {
		if ( ses_seen_by(me, sids[i]) && knl_ses_uuid(sids[i], &u[nu]) >= E_OK ) {
			nu++;
		}
	}
	Kfree(pids);
	Kfree(sids);
	while ( cnt < n ) {
		INT	best = -1;

		for ( i = 0; i < nu; i++ ) {
			if ( cnt > 0 && ts_uuid_cmp(&u[i], &buf[cnt - 1]) <= 0 ) continue;
			if ( cnt == 0 && from != NULL && ts_uuid_cmp(&u[i], from) <= 0 ) continue;
			if ( best < 0 || ts_uuid_cmp(&u[i], &u[best]) < 0 ) best = i;
		}
		if ( best < 0 ) break;
		buf[cnt++] = u[best];
	}
	Kfree(u);
	*p_cnt = cnt;

	return E_OK;
}

/*
 * Whether the calling process may do ops (OB_OP_*) to process pid:
 * what its process object's protection gives the caller's credentials
 * (the user the process acts for owns it, others may read, an
 * administrator may do anything), as a key opened on it would carry.
 * A process may do anything to itself, and what 'kin' names besides:
 * OBP_PARENT to its children, OBP_CHILD to its parent. E_NOEXS when
 * there is no such process, or when it is one the caller does not see
 * (knl_obprc_sees), whatever was asked of it: a refusal would tell that
 * it is there; E_OACV when it may not. The kernel's own tasks do not
 * come here.
 */
EXPORT ER knl_obprc_may( ID pid, UINT ops, UINT kin )
{
	T_RPRC	rp, mine;
	TS_UUID	u;
	ID	me = ts_get_pid();

	if ( pid <= 0 || ts_ref_prc(pid, &rp) < E_OK || knl_prc_uuid(pid, &u, NULL) < E_OK ) {
		return E_NOEXS;
	}
	if ( pid == me ) {
		return E_OK;
	}
	if ( ( kin & OBP_PARENT ) != 0 && rp.ppid == me ) {
		return E_OK;
	}
	if ( ( kin & OBP_CHILD ) != 0 && ts_ref_prc(me, &mine) >= E_OK && mine.ppid == pid ) {
		return E_OK;
	}
	if ( !knl_obprc_sees(pid) ) {
		return E_NOEXS;		/* another user's is not there for the caller */
	}
	if ( knl_ob_uuid_zero(&u) ) {
		/* made before there was a clock: not an object, an administrator's only */
		return knl_ob_is_admin(knl_ob_crd_of(me)) ? E_OK : E_OACV;
	}
	return ( ( knl_ob_permit_on(&u, knl_ob_crd_of(me)) & ops ) == ops ) ? E_OK : E_OACV;
}

/*
 * proc's watchers told of a process, naming it, those who see it alone
 * (the processes of the user it acts for, administrators and the
 * system's tasks); what lists proc reads it again
 */
LOCAL void tell( ID pid, UINT event )
{
	TS_UUID	u, user;

	if ( knl_prc_uuid(pid, &u, NULL) < E_OK || knl_ob_uuid_zero(&u) ) {
		return;
	}
	user = knl_ob_crd_of(pid)->user;
	knl_ob_chg_bump(&ob_uuid_proc);
	knl_ob_post_for(&ob_uuid_proc, &u, OB_PRC_LIST, event, &user);
}

EXPORT void knl_obprc_born( ID pid )
{
	tell(pid, OB_E_CHANGE);
}

EXPORT void knl_obprc_told( ID pid )
{
	tell(pid, OB_E_EXIT);
}

LOCAL CONST T_OBMGR obp_mgr = {
	OB_T_PROCESS, 0, "process",
	obp_find, obp_ref, obp_prot, NULL, obp_create, obp_remove,
	obp_open, obp_close, obp_rea, NULL, NULL, NULL, NULL, obp_lrc,
	obp_gat, obp_sat, NULL, obp_lst, NULL,
	NULL, NULL, NULL, NULL,
	NULL, NULL,
	/* no icon of their own */
	NULL, NULL,
	NULL,			/* records replaced by writing over them */
	NULL,			/* nothing to wait for */
	NULL,			/* nothing comes in to wait for (ob_rea_tmo) */
	NULL,
	obp_refnam,
	NULL			/* nothing written after the end (O_APPEND) */
};

EXPORT ER knl_obprc_init( void )
{
	T_CMTX	c;
	INT	no;

	c.exinf = NULL;
	c.mtxatr = TA_TFIFO;
	ph_mtx = tk_cre_mtx(&c);
	if ( ph_mtx <= 0 ) {
		return (ER)ph_mtx;
	}
	no = knl_ob_regist(&obp_mgr);
	return ( no > 0 ) ? E_OK : (ER)no;
}
