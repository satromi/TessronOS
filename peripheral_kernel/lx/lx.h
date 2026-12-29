/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx.h
 *	The Linux compatibility layer inside the kernel (design 5.10).
 *
 *	A process whose program is a Linux one has an LXPRC: its table of
 *	Linux descriptors and what else Linux keeps of a process. Its tasks'
 *	system calls come to knl_lx_syscall instead of the TessronOS tables
 *	(svc_gate.c), which looks the number up in the table of the
 *	machine's architecture (sysdepend/<core>/lx_sysent.c). The handlers
 *	are the same for every architecture; what differs between them --
 *	the numbers, struct stat, the signal frame -- is in sysdepend.
 *
 *	A handler answers what the Linux call returns: a value, or -errno.
 *	It reaches the process's memory only through knl_lx_cpin,
 *	knl_lx_cpout and knl_lx_cstr (lx_main.c), which check that the
 *	memory is the process's before they open the way to it, as the
 *	TessronOS calls do.
 */

#ifndef _LX_LX_H_
#define _LX_LX_H_

#include <sys/machine.h>
#include "kernel.h"
#include "sysdepend/sysdepend.h"
#include "sysdepend/cpu_task.h"
#include "tkernel/pfalloc.h"
#include "tkernel/space.h"
#include "sysman/sysman.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/fswait.h>
#include <ts/lx.h>
#include <ts/dlog.h>
#include <ts/psx.h>
#include <ts/uuid.h>

/* errno: the same numbers on every architecture Linux runs on here */
#define LX_EPERM	1
#define LX_ENOENT	2
#define LX_ESRCH	3
#define LX_EINTR	4
#define LX_EIO		5
#define LX_ENXIO	6
#define LX_E2BIG	7
#define LX_ENOEXEC	8
#define LX_EBADF	9
#define LX_ECHILD	10
#define LX_EAGAIN	11
#define LX_ENOMEM	12
#define LX_EACCES	13
#define LX_EFAULT	14
#define LX_EBUSY	16
#define LX_EEXIST	17
#define LX_EXDEV	18
#define LX_ENODEV	19
#define LX_ENOTDIR	20
#define LX_EISDIR	21
#define LX_EINVAL	22
#define LX_EMFILE	24
#define LX_ENOTTY	25
#define LX_EFBIG	27
#define LX_ENOSPC	28
#define LX_ESPIPE	29
#define LX_EROFS	30
#define LX_EPIPE	32
#define LX_ERANGE	34
#define LX_ENAMETOOLONG	36
#define LX_ENOSYS	38
#define LX_ENOTEMPTY	39
#define LX_ELOOP	40
#define LX_ETIMEDOUT	110
#define LX_EDEADLK	35
#define LX_ENOLCK	37
#define LX_EOVERFLOW	75
#define LX_EOPNOTSUPP	95

/* The descriptors of a Linux process */
#define LX_FD_MAX	1024		/* as RLIMIT_NOFILE's soft limit on Linux */

#define LXF_NONE	0
#define LXF_FS		1		/* h: a descriptor of the file layer (fs.c) */
#define LXF_OBJ		2		/* obj: an eventfd, timerfd or epoll of this layer (lx_ev.c) */

struct lxobj;

typedef struct {
	UB	kind;			/* LXF_* */
	UB	cloexec;		/* FD_CLOEXEC */
	UB	dots;			/* a directory's "." and ".." given by getdents64 so far (0 to 2) */
	INT	h;
	void	*pend;			/* a directory's entry read and not yet given (lx_getdents64) */
	struct lxobj *obj;		/* LXF_OBJ: held by the descriptor */
	UW	gen;			/* reads and writes made through it, for EPOLLET (lx_ev.c) */
} LXFD;

/*
 * Signals (design 5.10.7): Linux's struct sigaction as the kernel's
 * calls take it on arm64 and x86-64, and the values of its fields
 */
#define LX_NSIG		64
typedef struct {
	UD	handler;		/* LX_SIG_DFL, LX_SIG_IGN or the handler's address */
	UD	flags;			/* LX_SA_* */
	UD	restorer;		/* where the handler returns to: rt_sigreturn */
	UD	mask;			/* held back while it runs: bit (signal - 1) */
} LXSIGACT;

#define LX_SIG_DFL	0
#define LX_SIG_IGN	1
#define LX_SA_NOCLDSTOP	0x00000001
#define LX_SA_SIGINFO	0x00000004
#define LX_SA_RESTORER	0x04000000
#define LX_SA_ONSTACK	0x08000000
#define LX_SA_RESTART	0x10000000
#define LX_SA_NODEFER	0x40000000
#define LX_SA_RESETHAND	0x80000000
#define LX_SS_ONSTACK	1
#define LX_SS_DISABLE	2
#define LX_SS_AUTODISARM 0x80000000
#ifdef CPU_CORE_X86_64
#define LX_MINSIGSTKSZ	2048
#else
#define LX_MINSIGSTKSZ	5120
#endif
#define LX_SIGINFO_SIZE	128
#define LX_SI_USER	0
#define LX_SI_KERNEL	0x80
#define LX_SI_TKILL	(-6)
#define LX_SA_NOCLDWAIT	0x00000002

/*
 * A thread (design 5.10.8): what Linux keeps of each task of a process.
 * The number gettid answers; the mask (bit signal - 1), the signals sent
 * to it (tkill, tgkill) and who sent them; the mask to put back after a
 * wait with one of its own; the alternate stack; set_tid_address and
 * set_robust_list; and whether it sleeps in knl_lx_nap, for a signal to
 * wake it.
 */
#define LX_TID_BASE	0x100000		/* past every process number: tskid + this for a thread not the first */

typedef struct lxthr {
	struct lxthr	*next;			/* in its process's list (LXPRC.thr) */
	struct lxprc	*lp;
	ID	tskid;				/* 0: the first thread before its task first calls */
	ID	tid;
	UD	mask;
	UD	tpend;
	ID	tfrom;
	UD	sus_mask;
	BOOL	sus;
	UD	ss_sp, ss_size;
	UW	ss_flags;
	UD	clear_tid;
	UD	robust, robust_len;
	volatile UW	napping;
#if DLOG_ON(LX)
	volatile UW	dbg_nr;			/* its last call, and whether it is in it, for knl_lx_tell */
	volatile UW	dbg_in;
#endif
} LXTHR;

#define LX_NMAP		2		/* the files of an image: the program, its interpreter */

typedef struct lxprc {
	ID	pid;			/* the number getpid answers */
	ID	fspid;			/* the process its descriptors of the file layer and its rights are of */
	ID	mtx;			/* the descriptor table and what follows */
	/*
	 * A child of clone(CLONE_VM | CLONE_VFORK) or vfork before it calls
	 * execve or _exit (design 5.10.5): a task of its parent's process,
	 * vtsk, with a table of its own; pid the number the kernel set
	 * aside for it (knl_prc_reserve), its parent's Linux process and
	 * the semaphore the parent waits on. What setsid and setpgid asked
	 * for goes with execve.
	 */
	ID	vtsk;
	struct lxprc *vparent;
	ID	vsem;
	UW	vspn;			/* TS_SPN_SETSID or TS_SPN_PGID, 0 none */
	ID	vpgid;
	LXFD	fd[LX_FD_MAX];
	UBINT	brk_start, brk_cur;	/* the end of the program's image */
	LXTHR	*thr;			/* its threads (lx_thr.c), under mtx */
	INT	nthr;			/* of them still running */
	INT	cwdh;			/* the working directory: the process's descriptor of the file
					   layer of it opened, -1 for "/" (the start); named by
					   fs_fdpath at every use (lx_fd.c) */
	UW	umask;			/* the file mode creation mask (umask), 022 to begin with */
	UW	last_nr;		/* the number of the call made last, or being made */
	UW	inside;			/* calls being made now */
	UD	ncalls;			/* calls made */
	/*
	 * What the process cost, told as it ends (lx_main.c): when it
	 * started (ns, monotonic), the device reads of the system then
	 * (knl_dev_rd_get), faults of its image's pages, files mapped
	 * (mmap) and the bytes read in for them.
	 */
	UD	st_t0;
	UD	st_dev0[2];
	UD	st_imgflt;
	UD	st_mapn, st_mapb;
	/*
	 * Signals (lx_sig.c): the handlers, the Linux-only numbers sent to
	 * the process (SIGSTKFLT, SIGPWR, 32-64), and the signals with a
	 * handler. The masks and the alternate stack are each thread's.
	 */
	LXSIGACT act[LX_NSIG];
	UD	lpend;
	UD	lcatch;
	struct lxmap *map[LX_NMAP];	/* the files of its image, its pages read as touched (lx_load.c) */
	/*
	 * What a TessronOS program that started it asked of its terminal
	 * (LXEXEC.tty), done by its first call, as the process itself;
	 * and whether its execve made it a TessronOS program, its Linux
	 * part to go as that call returns (knl_lx_syscall).
	 */
	UW	tty_start;
	BOOL	exec_native;
	/*
	 * The strings of argv and then of envp it was started with (execve
	 * or the spawn), argv's first argv_n bytes of them: proc's cmdline
	 * and environ (lx_proc.c). Changed and read under knl_lx_view_mtx.
	 */
	UB	*args;
	UW	args_n, argv_n;
	/* make LXTRACE=...: the image whose name was last looked at, and whether it is traced */
	struct lxmap *trace_map;
	BOOL	trace_on;
} LXPRC;

/* The Linux process of a process number, NULL for one that is not Linux */
IMPORT LXPRC	*knl_lx_prc[CNF_PID_MAX];
/* A vfork child's table by its task (tskid - 1), NULL for the others: it comes before its process's */
IMPORT LXPRC	*knl_lx_task[NUM_TSKID];
/* Each task's thread (tskid - 1), NULL for a task of no Linux process */
IMPORT LXTHR	*knl_lx_thr[NUM_TSKID];

/*
 * One ELF file mapped for a Linux process (elf.c): ET_EXEC where it says,
 * ET_DYN at dynbase. The program headers as the program sees them, the
 * first address past its segments, and the interpreter it names.
 */
#define LX_MIN_VA	USER_LOW_VA		/* nothing of a Linux program below: mmap_min_addr (/proc/sys/vm) */
#define LX_INTERP_MAX	256
#define LX_MAIN_STKSZ	( 1024 * 1024 )	/* the main thread's stack when the spawn names none */

#define LX_SEG_MAX	16		/* loadable segments of one file */
#define LX_PF_X		1
#define LX_PF_W		2

typedef struct {
	UD	entry;			/* with the bias */
	UD	phdr, phent, phnum;
	UD	bias;			/* 0 for ET_EXEC */
	UD	lo, brk;		/* the first page of its segments, the first address past them */
	char	interp[LX_INTERP_MAX];	/* PT_INTERP, "" for none */
	INT	fd;			/* the kernel's descriptor of the file, its pages read through it; -1 none */
	INT	nseg;
	struct {
		UD	va, memsz, filesz, off;	/* va with the bias */
		UW	flags;			/* p_flags */
	} seg[LX_SEG_MAX];
} LXELF;

/* A file of an image, its pages read as they are touched (lx_load.c) */
typedef struct lxmap LXMAP;
IMPORT ER	knl_elf_load_lx( CONST char *path, void *space, UD dynbase, LXELF *el );
IMPORT ER	knl_elf_load_lx_fd( INT fd, void *space, UD dynbase, LXELF *el );

/* What the loader found, for the stack the program starts with (lx_load.c) */
typedef struct {
	UD	entry;			/* where the first instruction is */
	UD	prog_entry;		/* the program's own entry (AT_ENTRY) */
	UD	phdr;			/* its program headers as mapped (AT_PHDR) */
	UD	phent, phnum;
	UD	base;			/* where the interpreter is, 0 none (AT_BASE) */
	UD	brk;			/* the first address past the program */
	LXMAP	*map[LX_NMAP];		/* its files (knl_lx_prc_setup takes them) */
} LXIMG;

/* A handler of a system call: its six arguments in, the Linux value out */
typedef BINT (*LXFN)( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 );

typedef struct {
	LXFN	fn;
	UH	sbx;			/* TS_SBX_* group the call is of, 0 none */
	UH	flags;
} LXSYSENT;

#define LXS_INSIDE	0x0001		/* reaches the file layer: the end of the process waits for it */
#define LXS_NORESTART	0x0002		/* not made again after a handler, SA_RESTART or not (design 5.10.7) */

/* An entry of a table: the handler, the group of the sandbox, the flags */
#define LXE(fn, g, f)	{ (LXFN)(fn), (g), (f) }

/* sysdepend/<core>/lx_sysent.c */
IMPORT CONST LXSYSENT	knl_lx_sysent[];
IMPORT CONST INT	knl_lx_nsysent;
IMPORT CONST char	knl_lx_platform[];		/* AT_PLATFORM */
IMPORT CONST UINT	knl_lx_o_directory;		/* O_DIRECTORY of the architecture */
IMPORT CONST UINT	knl_lx_o_nofollow;		/* O_NOFOLLOW of the architecture */
IMPORT INT	knl_lx_cpuinfo( UB *t, INT n, INT max );	/* /proc/cpuinfo (obprc.c) */

/*
 * What uname says of the kernel besides the machine, and what
 * /proc/sys/kernel and /proc/version say of it alike (design 5.10.15)
 */
#define LX_UTS_SYSNAME	"Linux"
#define LX_UTS_RELEASE	"6.1.0-tessronos"
#define LX_UTS_VERSION	"#1 SMP TessronOS"
IMPORT UD	knl_lx_hwcap( UD *p_hwcap2 );		/* AT_HWCAP, AT_HWCAP2 */

/*
 * struct stat as each architecture lays it out, filled from this
 * (sysdepend, lx_stat_out)
 */
typedef struct {
	UD	dev, ino, nlink, rdev;
	UINT	mode, uid, gid;
	D	size, blksize, blocks;
	D	atime, mtime, ctime;		/* seconds since 1970 */
	UD	atime_ns, mtime_ns, ctime_ns;
	D	btime;				/* statx's alone: when it was made */
	UD	btime_ns;
	BOOL	has_btime;
} LXSTAT;
IMPORT BINT	knl_lx_stat_out( UD ustat, CONST LXSTAT *st );

/* lx_main.c */
/* n bytes the same */
Inline BOOL knl_lx_same( CONST void *a, CONST void *b, INT n )
{
	CONST UB *x = (CONST UB *)a, *y = (CONST UB *)b;
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

IMPORT LXPRC	*knl_lx_me( void );
IMPORT BOOL	knl_lx_cpin( void *dst, UD usrc, SZ len );
IMPORT BOOL	knl_lx_cpout( UD udst, CONST void *src, SZ len );
IMPORT BINT	knl_lx_cstr( char *dst, UD usrc, INT max );
IMPORT BOOL	knl_lx_uok( UD uaddr, SZ len, BOOL write );
IMPORT BINT	knl_lx_ts_in( UD uts, D *p_ns );	/* lx_sys.c: a struct timespec of the process's in ns, -errno */
IMPORT BINT	knl_lx_errno( INT er );
IMPORT BINT	knl_lx_enosys( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 );
IMPORT BINT	knl_lx_zero( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 );

/* lx_load.c */
IMPORT ER	knl_lx_load( CONST char *path, INT fd, void *space, LXIMG *im );	/* path, or else fd (the caller's) */
IMPORT ER	knl_lx_stack( ID pid, void *space, UD top, UD *p_sp, CONST void *arg, SZ argsz,
			      CONST LXIMG *im );
IMPORT void	knl_lx_img_drop( LXIMG *im );
IMPORT void	knl_lx_img_take( ID pid, LXIMG *im );	/* lx_main.c: execve's new image */
IMPORT void	knl_lx_map_hold( LXMAP *m );
IMPORT void	knl_lx_map_drop( LXMAP *m );
IMPORT void	knl_lx_map_tell( ID pid, CONST LXMAP *m );
IMPORT BOOL	knl_lx_img_prot( LXPRC *lp, UBINT va, UD len, UINT *p_prot );
IMPORT INT	knl_lx_exe_path( LXPRC *lp, char *out, INT max );
#ifdef LX_TRACE
IMPORT BOOL	knl_lx_traced( LXPRC *lp );	/* its program among make LXTRACE's names (lx_main.c) */
IMPORT UD	knl_lx_frame_pc( CONST T_EXCFRAME *f );	/* where the fault was (lx_sysent.c) */
IMPORT UINT	knl_lx_trace_paths( UD nr );		/* the arguments that are paths (lx_sysent.c) */
#endif	/* the program's file: /proc/self/exe */
IMPORT BOOL	knl_lx_img_fill( UBINT va );		/* proc.c too: a page of the image read in */

/* For the kernel around: the gateway, and the start and end of a process (lx_main.c) */
IMPORT ER	knl_lx_prc_setup( ID pid, void *space, UD ustack_top, UD *p_sp, CONST void *arg, SZ argsz,
				  CONST INT *fds, INT nfd, CONST LXIMG *im );
IMPORT void	knl_lx_prc_end( ID pid );
IMPORT void	knl_lx_tell( ID pid );		/* the call a Linux process is in or made last, to the console */
IMPORT void	knl_lx_name_init( void );		/* lx_name.c */
IMPORT BOOL	knl_lx_fd_ok( UD fd );			/* lx_fd.c: for mmap of a file */
IMPORT BINT	knl_lx_file_fill( UD fd, UD va, UD len, UD off );
IMPORT INT	knl_lx_fd_kdup( UD fd );		/* a descriptor of the kernel's of fd's open file, or -errno */

/* lx_shm.c: MAP_SHARED (design 5.10.17) */
IMPORT BINT	knl_lx_shm_mmap( UD fd, UD len, UD prot, UD off, BOOL anon );
IMPORT BOOL	knl_lx_shm_munmap( UD addr, UD len );
IMPORT BOOL	knl_lx_shm_files( void );
IMPORT void	knl_lx_shm_rw( INT h, D pos, UD len, BOOL wrote );
IMPORT ER	knl_lx_shm_fork( ID from, ID to );	/* under the process table's lock */
IMPORT void	knl_lx_shm_fork_map( ID pid );
IMPORT BOOL	knl_lx_shm_fill( UBINT va );
IMPORT void	knl_lx_shm_end( ID pid );
IMPORT UBINT	knl_lx_syscall( T_EXCFRAME *frame, ID prc );
IMPORT ER	knl_tsk_set_uframe( ID tskid, CONST T_EXCFRAME *f, UD x0, UD sp, UD tls );	/* cpu_cntl.c */
IMPORT T_EXCFRAME *knl_lx_frame( void );		/* the frame of the calling task's call */

/*
 * What execve hands the process it starts besides the spawn: the numbers
 * the descriptors given take (fdno[i] for the i-th, n of them) and the
 * working directory: the descriptor given at cwdat (after the n), -1
 * for "/"; and the table whose descriptors of objects of this layer
 * (sockets, pipes of socketpair, eventfd ...) without FD_CLOEXEC go on
 * at their numbers, held again (from, a vfork child's execve; NULL
 * none). Set by the starting task around the spawn (knl_lx_exec_by),
 * read by knl_lx_prc_setup.
 */
typedef struct {
	CONST INT	*fdno;
	INT		n;
	INT		cwdat;
	UW		umask;
	struct lxprc	*from;
	UW		tty;		/* LX_TTY_*: what its first call does to its terminal */
} LXEXEC;
IMPORT void	knl_lx_exec_by( CONST LXEXEC *ex );
IMPORT CONST LXEXEC *knl_lx_exec_of( void );	/* what knl_lx_exec_by set for the calling task */

#define LX_TTY_SCTTY	0x0001		/* its descriptor 0 the terminal of the session it leads */
#define LX_TTY_FG	0x0002		/* its group the foreground of its terminal */

/*
 * Which loader a program takes is told by the program itself, at the
 * kernel's one entry for starting one (cre_prc, design 5.10.2): the
 * brand note, then the metadata's exec.abi, then e_machine and OS/ABI.
 * knl_elf_kind reads the head of the file at path, or of the record
 * recno of the object uuid on vol (elf.c): ELF_KIND_NATIVE
 * for one with the note, ELF_KIND_LINUX for an ELF of this machine
 * without it whose OS/ABI is System V or Linux, ELF_KIND_NONE for
 * anything else (left to the TessronOS loader, which says why not).
 */
#define ELF_KIND_NONE	0
#define ELF_KIND_NATIVE	1
#define ELF_KIND_LINUX	2
IMPORT INT	knl_elf_kind( CONST char *path, ID vol, CONST TS_UUID *uuid, INT recno );

/*
 * A start-up argument put in the other form, when the caller's form
 * (TS_SPN_LINUX: T_LXARG; otherwise the POSIX layer's, lib/libposix/
 * psx_start.c) is not the program's (lx_proc.c). arg and fds are what
 * the spawn takes instead; ex what knl_lx_prc_setup is handed for a
 * Linux program; cwdh a descriptor of cwdpid's opened for it, closed
 * by knl_lx_spn_done after the spawn.
 */
typedef struct {
	UB	*arg;
	SZ	argsz;
	INT	nfd;
	INT	fds[TS_SPN_FD_MAX + 1];
	INT	fdno[TS_SPN_FD_MAX + 1];
	INT	cwdh;
	ID	cwdpid;
	LXEXEC	ex;
} LXSPN;
IMPORT ER	knl_lx_spn_to_lx( CONST T_SPAWN *sp, CONST void *arg, SZ argsz, CONST char *name, LXSPN *o );
IMPORT ER	knl_lx_spn_to_psx( CONST T_SPAWN *sp, CONST void *arg, SZ argsz, CONST LXEXEC *ex, LXSPN *o );
IMPORT void	knl_lx_spn_done( LXSPN *o );

/* lx_fd.c: for clone and execve */
IMPORT BINT	knl_lx_path( LXPRC *lp, UD upath, char *out );
IMPORT BINT	knl_lx_fd_copy( LXPRC *to, LXPRC *from );
IMPORT void	knl_lx_fd_drop( LXPRC *lp );
IMPORT INT	knl_lx_fd_exec( LXPRC *lp, INT *fds, INT *fdno, INT max, BOOL all );
IMPORT void	knl_lx_fd_cloexec( LXPRC *lp );

/* lx_proc.c */
IMPORT void	knl_lx_vfork_orphans( LXPRC *parent );	/* its vfork children, as the parent ends */
IMPORT void	knl_lx_vexit( LXPRC *lp, INT code );	/* a vfork child's _exit: no return */

/* sysdepend/<core>/lx_sysent.c: the user stack pointer and thread pointer of a call */
IMPORT UD	knl_lx_frame_sp( CONST T_EXCFRAME *f );
IMPORT UD	knl_lx_frame_tls( CONST T_EXCFRAME *f );

/*
 * proc.c: a process number set aside for a vfork child (its control
 * block a child of the caller's process, with nothing in it), the end
 * of one that never called execve, and a Linux program started into it.
 */
IMPORT ID	knl_prc_reserve( void );
IMPORT void	knl_prc_reserved_end( ID pid, INT code );
IMPORT ID	knl_prc_spn_into( CONST char *path, CONST T_SPAWN *sp, ID rsv );
/*
 * lx_proc.c: what proc shows of a Linux process (knl_prc_view_hook):
 * the arguments it was started with kept (T_LXARG and the strings), a
 * child of fork given its parent's, and the hook set once. A process's
 * table goes from knl_lx_prc only under knl_lx_view_mtx.
 */
IMPORT ID	knl_lx_view_mtx;
IMPORT void	knl_lx_view_init( void );
IMPORT void	knl_lx_args_set( LXPRC *lp, CONST void *arg, SZ argsz );
IMPORT void	knl_lx_args_copy( LXPRC *to, CONST LXPRC *from );
IMPORT void	knl_lx_args_free( LXPRC *lp );
/*
 * proc.c: fork, and execve in the same number (design 5.10.6). vppid is
 * the number of the vfork child that forks (the copy is of its parent's
 * space, which it runs on, and the child is its child), 0 for a process
 */
IMPORT ID	knl_prc_fork( CONST T_EXCFRAME *f, UD sp, UD tls, CONST INT *fds, INT nfd, ID vppid );
/*
 * execve in the same number: the program at path, its start-up argument
 * and descriptors as sp gives them (T_LXARG; the numbers and the
 * working directory knl_lx_exec_by set). E_OK when it is a Linux
 * program; PRC_EXEC_NATIVE when it is a TessronOS one, which the
 * descriptors sp gives go to (ts_get_inh), the caller's Linux part to
 * be let go of as the call returns.
 */
#define PRC_EXEC_NATIVE	1
IMPORT ER	knl_prc_exec_lx( CONST char *path, CONST T_SPAWN *sp, T_EXCFRAME *f, UD *p_brk );
/* lx_main.c: the Linux part of a child of fork, from the caller's (its descriptors fds, at the numbers knl_lx_exec_by says) */
IMPORT ER	knl_lx_prc_fork( ID pid, CONST INT *fds, INT nfd );
/* sysdepend/<core>/lx_sysent.c: a frame set to start a program at pc with the stack pointer sp */
IMPORT void	knl_lx_frame_start( T_EXCFRAME *f, UD pc, UD sp );
/* ... and to start a TessronOS program at pc on the stack whose top is top, as a new task starts */
IMPORT void	knl_lx_frame_native( T_EXCFRAME *f, UD pc, UD top );

/*
 * Signals (design 5.10.7). lx_sig.c: the numbers, a process's table
 * made, copied by fork and vfork and reset by execve, what a vfork
 * child's execve hands on, a wait with a mask of its own, and the
 * handing over as a call returns
 */
IMPORT INT	knl_lx_sig_ts( INT sig );		/* Linux's number -> the kernel's, 0 none */
IMPORT INT	knl_lx_sig_lx( INT tssig );		/* the kernel's number -> Linux's */
IMPORT void	knl_lx_sig_init( LXPRC *lp, LXTHR *t );	/* under the process table's lock */
IMPORT void	knl_lx_sig_fork( LXPRC *to, CONST LXPRC *from );
IMPORT void	knl_lx_sig_exec( LXPRC *lp, LXTHR *t );
IMPORT void	knl_lx_sig_spawn( CONST LXPRC *lp, UD *p_ign, UD *p_mask );
IMPORT BOOL	knl_lx_sig_ready( ID pid, UD tspend );	/* proc.c, knl_psx_intr: under its lock */
IMPORT void	knl_lx_sig_temp( UD mask );
IMPORT void	knl_lx_sig_untemp( BINT r );

/*
 * Threads and futexes (lx_thr.c, design 5.10.8, 5.10.9): the calling
 * task's thread (made for the first thread as it first calls), a
 * thread made for a process or a vfork child, the threads of a process
 * that ends, the end of one thread, and a sleep a signal or a futex
 * wakes (TMO_FEVR: none; E_OK woken, E_TMOUT, E_RLWAI a signal)
 */
IMPORT LXTHR	*knl_lx_thr_me( void );
IMPORT LXTHR	*knl_lx_thr_new( LXPRC *lp, ID tid, CONST LXTHR *from );
IMPORT void	knl_lx_thr_free_all( LXPRC *lp );
IMPORT void	knl_lx_thr_only( LXPRC *lp, LXTHR *keep );	/* execve in the same number */
IMPORT void	knl_lx_thr_exit( LXTHR *t, INT code );
IMPORT ER	knl_lx_nap( LXTHR *t, TMO_U tmo );
IMPORT BINT	knl_lx_futex_wake( UD uaddr, INT n, UW bits );
IMPORT void	knl_lx_futex_end( ID pid );
#define LX_FX_ANSWERS		6
IMPORT UD	knl_lx_fx_count[16][LX_FX_ANSWERS];
IMPORT BINT	knl_lx_clone_thread( UD flags, UD newsp, UD ptid, UD tls, UD ctid );
IMPORT UBINT	knl_lx_sig_deliver( T_EXCFRAME *f, LXPRC *lp, BINT ret, BOOL restartable, BOOL nowait );
IMPORT BOOL	knl_lx_sig_pending( LXTHR *t );		/* one to hand over to t now */
IMPORT void	knl_lx_sig_kick( ID pid, LXTHR *only );	/* proc.c too: a signal came (only: to that thread) */
IMPORT void	knl_lx_prc_rouse( ID pid );	/* proc.c: process pid is to end: its threads look */
IMPORT UD	knl_lx_sig_pend_of( UD set );			/* signalfd: which of set are pending for the caller */
IMPORT INT	knl_lx_sig_take( UD set, INT *p_code, ID *p_from );
IMPORT void	knl_lx_sig_sync( LXPRC *lp );		/* the control block as the threads' masks say */
/* sysdepend/<core>/lx_sysent.c: a handler's frame, rt_sigreturn's way back, a call made again */
IMPORT BOOL	knl_lx_sig_frame( T_EXCFRAME *f, BINT ret, INT sig, CONST LXSIGACT *a, CONST UB *info,
				  UD oldmask, UD top, CONST UD ss[3], UBINT *p_v );
IMPORT BOOL	knl_lx_sig_restore( T_EXCFRAME *f, UD *p_mask, BINT *p_ret, UD ss[3] );
/* ... and the register of a call's value, and the signal of a fault (si_signo, si_code, si_addr) */
IMPORT UBINT	knl_lx_frame_ret( CONST T_EXCFRAME *f );
IMPORT void	knl_lx_frame_set_ret( T_EXCFRAME *f, UBINT v );
IMPORT void	knl_lx_fault_sig( CONST T_EXCFRAME *f, UD esr, UD far, INT *p_sig, INT *p_code, UD *p_addr );

/*
 * Bit 2 of CTXB.lx: a signal may be there for the task, looked at as an
 * interrupt returns to it (design 5.10.10); knl_lx_uret from there, and
 * knl_lx_fault from knl_el0_fault
 */
#define LX_CTXB_SIGCHK	4
IMPORT void	knl_lx_uret( T_EXCFRAME *f );
IMPORT BOOL	knl_lx_fault( T_EXCFRAME *f, UD esr, UD far, INT *p_abort );
IMPORT BINT	knl_lx_clock_ns( UD clk, D *p_ns );	/* lx_sys.c: a clock in ns, or -errno */

/* eventfd, timerfd and epoll (lx_ev.c, design 5.10.11), and their descriptors (lx_fd.c) */
IMPORT void	knl_lx_obj_hold( struct lxobj *o );
IMPORT void	knl_lx_obj_drop( struct lxobj *o );
IMPORT BINT	knl_lx_obj_rw( struct lxobj *o, UD ubuf, UD len, BOOL wr );
IMPORT UINT	knl_lx_obj_poll( struct lxobj *o, UD *p_wake, UW *p_seq );
IMPORT BOOL	knl_lx_obj_nonblock( struct lxobj *o, INT on );
IMPORT void	knl_lx_obj_wait( struct lxobj *o, T_FSWAITER *w );
IMPORT UD	knl_lx_ep_fid( LXPRC *lp, INT fd, UB *p_kind );	/* under lp's lock */
IMPORT void	knl_lx_ep_closed( LXPRC *lp, UB kind, UD fid );	/* under lp's lock */
/* A wait of the file layer up to end and wake (monotonic ns, 0 none): 0 to look again, 1 end has come, -EINTR */
IMPORT BINT	knl_lx_wait( T_FSWAITER *w, UD end, UD wake );
IMPORT INT	knl_lx_fd_what( LXPRC *lp, INT fd, INT *p_h, struct lxobj **p_o, UW *p_gen );
/*
 * What readlink of /proc/<pid>/fd/N says of descriptor fd of the table
 * lp (LX_FD_CWD: of /proc/<pid>/cwd) into out of FS_PATH_MAX: 0 or -errno
 */
#define LX_FD_CWD	(-1)
IMPORT BINT	knl_lx_fd_link( LXPRC *lp, INT fd, char *out );
IMPORT BINT	knl_lx_fd_obj( LXPRC *lp, struct lxobj *o, BOOL cloexec );
IMPORT void	knl_lx_fd_objs( LXPRC *to, LXPRC *from, BOOL exec );	/* and the names of the descriptors */
IMPORT UBINT	knl_lx_frame_restart( T_EXCFRAME *f );
/*
 * proc.c: the control block's signals (the kernel's numbers) set from a
 * Linux process's table, read (knl_psx_sig_held: by one holding the
 * process table's lock), the one to hand over taken, a wait for one,
 * and a wait given up for a Linux-only one (knl_psx_poke)
 */
IMPORT ER	knl_psx_sig_lx( ID pid, UD catch_, UD ign, UD mask );
IMPORT void	knl_psx_sig_get( ID pid, UD *p_ign, UD *p_mask, UD *p_pend );
IMPORT void	knl_psx_sig_held( ID pid, UD *p_ign, UD *p_mask );
IMPORT UD	knl_psx_sig_due( void );
IMPORT BOOL	knl_psx_sig_got( INT sig, ID *p_from );
IMPORT BOOL	knl_psx_sig_take( INT sig, ID *p_from );	/* pending, caught or held back: taken (signalfd) */
IMPORT BOOL	knl_psx_sig_wait( TMO ms );
IMPORT void	knl_psx_poke( ID pid );
/* proc.c: SIGCHLD's SA_NOCLDSTOP and SA_NOCLDWAIT of a Linux process (design 5.10.10) */
#define PSX_CHLD_NOSTOP	0x01
#define PSX_CHLD_NOWAIT	0x02
IMPORT ER	knl_psx_sig_lxflags( ID pid, UW flags );

/* The handlers, shared by every architecture's table (lx_*.c) */
#define LXDECL(name)	IMPORT BINT name( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
/* lx_fd.c */
LXDECL(lx_read);	LXDECL(lx_write);	LXDECL(lx_readv);	LXDECL(lx_writev);
LXDECL(lx_pread64);	LXDECL(lx_pwrite64);	LXDECL(lx_close);	LXDECL(lx_lseek);
LXDECL(lx_openat);	LXDECL(lx_open);	LXDECL(lx_dup);		LXDECL(lx_dup2);
LXDECL(lx_dup3);	LXDECL(lx_fcntl);	LXDECL(lx_ioctl);	LXDECL(lx_fstat);
LXDECL(lx_newfstatat);	LXDECL(lx_stat);	LXDECL(lx_lstat);	LXDECL(lx_getcwd);
LXDECL(lx_chdir);	LXDECL(lx_getdents64);	LXDECL(lx_faccessat);	LXDECL(lx_access);
LXDECL(lx_preadv);	LXDECL(lx_pwritev);	LXDECL(lx_preadv2);	LXDECL(lx_pwritev2);
LXDECL(lx_mkdirat);	LXDECL(lx_unlinkat);	LXDECL(lx_renameat);	LXDECL(lx_renameat2);
LXDECL(lx_mkdir);	LXDECL(lx_rmdir);	LXDECL(lx_unlink);	LXDECL(lx_rename);
LXDECL(lx_ppoll);	LXDECL(lx_poll);	LXDECL(lx_pselect6);	LXDECL(lx_select);
LXDECL(lx_pipe2);	LXDECL(lx_pipe);
LXDECL(lx_faccessat2);	LXDECL(lx_readlinkat);	LXDECL(lx_readlink);	LXDECL(lx_close_range);
LXDECL(lx_truncate);	LXDECL(lx_ftruncate);	LXDECL(lx_fallocate);	LXDECL(lx_fsync);
LXDECL(lx_fdatasync);	LXDECL(lx_sync);	LXDECL(lx_syncfs);	LXDECL(lx_fchmod);
LXDECL(lx_fchmodat);	LXDECL(lx_fchmodat2);	LXDECL(lx_chmod);	LXDECL(lx_fchown);
LXDECL(lx_fchownat);	LXDECL(lx_chown);	LXDECL(lx_lchown);	LXDECL(lx_utimensat);
LXDECL(lx_utimes);	LXDECL(lx_utime);	LXDECL(lx_futimesat);	LXDECL(lx_statx);
LXDECL(lx_statfs);	LXDECL(lx_fstatfs);	LXDECL(lx_linkat);	LXDECL(lx_link);
LXDECL(lx_symlinkat);	LXDECL(lx_symlink);	LXDECL(lx_fchdir);	LXDECL(lx_umask);
LXDECL(lx_copy_file_range); LXDECL(lx_sendfile);
LXDECL(lx_setxattr); LXDECL(lx_lsetxattr); LXDECL(lx_fsetxattr);
LXDECL(lx_getxattr); LXDECL(lx_lgetxattr); LXDECL(lx_fgetxattr);
LXDECL(lx_listxattr); LXDECL(lx_llistxattr); LXDECL(lx_flistxattr);
LXDECL(lx_removexattr); LXDECL(lx_lremovexattr); LXDECL(lx_fremovexattr);
LXDECL(lx_flock);	LXDECL(lx_mknodat);	LXDECL(lx_mknod);
/* lx_sys.c */
LXDECL(lx_exit);	LXDECL(lx_exit_group);	LXDECL(lx_set_tid_address);
LXDECL(lx_getpid);	LXDECL(lx_getppid);	LXDECL(lx_gettid);
LXDECL(lx_getuid);	LXDECL(lx_getgid);	LXDECL(lx_uname);
LXDECL(lx_brk);		LXDECL(lx_mmap);	LXDECL(lx_munmap);	LXDECL(lx_mprotect);
LXDECL(lx_madvise);	LXDECL(lx_clock_gettime); LXDECL(lx_clock_getres);
LXDECL(lx_gettimeofday); LXDECL(lx_nanosleep);	LXDECL(lx_clock_nanosleep);
LXDECL(lx_getrandom);	LXDECL(lx_sched_yield);	LXDECL(lx_prlimit64);
LXDECL(lx_getrlimit);	LXDECL(lx_sched_getaffinity); LXDECL(lx_sysinfo);
LXDECL(lx_getrusage);	LXDECL(lx_times);	LXDECL(lx_getgroups);	LXDECL(lx_creat);
LXDECL(lx_getresuid);	LXDECL(lx_getresgid);
LXDECL(lx_getpriority);	LXDECL(lx_setpriority);	LXDECL(lx_syslog);
LXDECL(lx_msync);	LXDECL(lx_memfd_create);
/* the numbers of a process's user and first group (getuid, getgid) */
IMPORT UINT	knl_lx_uid( ID pid );
IMPORT UINT	knl_lx_gid( ID pid );
/* lx_thr.c */
LXDECL(lx_futex);	LXDECL(lx_set_robust_list); LXDECL(lx_get_robust_list);
LXDECL(lx_mremap);
LXDECL(lx_eventfd);	LXDECL(lx_eventfd2);	LXDECL(lx_timerfd_create);
LXDECL(lx_timerfd_settime);	LXDECL(lx_timerfd_gettime);
LXDECL(lx_epoll_create);	LXDECL(lx_epoll_create1);	LXDECL(lx_epoll_ctl);
LXDECL(lx_epoll_wait);	LXDECL(lx_epoll_pwait);	LXDECL(lx_epoll_pwait2);
LXDECL(lx_signalfd);	LXDECL(lx_signalfd4);
LXDECL(lx_membarrier);	LXDECL(lx_prctl);	LXDECL(lx_personality);
/* lx_sig.c */
LXDECL(lx_rt_sigaction); LXDECL(lx_rt_sigprocmask); LXDECL(lx_rt_sigpending);
LXDECL(lx_rt_sigsuspend); LXDECL(lx_rt_sigreturn); LXDECL(lx_sigaltstack);
LXDECL(lx_pidfd_open);	LXDECL(lx_pidfd_send_signal);
IMPORT void	knl_lx_pid_told( ID pid );		/* proc.c: the end of a process told */
LXDECL(lx_kill);	LXDECL(lx_tkill);	LXDECL(lx_tgkill);	LXDECL(lx_pause);
LXDECL(lx_alarm);	LXDECL(lx_setitimer);	LXDECL(lx_getitimer);
/* lx_proc.c */
LXDECL(lx_clone);	LXDECL(lx_vfork);	LXDECL(lx_fork);	LXDECL(lx_execve);
LXDECL(lx_wait4);	LXDECL(lx_setsid);	LXDECL(lx_setpgid);	LXDECL(lx_getpgid);
LXDECL(lx_getsid);	LXDECL(lx_getpgrp);

/*
 * Sockets (lx_sock.c, design 5.10.13): objects of kind LXO_SOCK of
 * lx_ev.c, which hands them their reading, writing, polling, ioctl and
 * freeing
 */
struct lxsock;
IMPORT BINT	knl_lx_obj_new_sock( struct lxsock *sk, T_FSWQ **p_wq, BOOL nonblock, BOOL cloexec );
IMPORT struct lxsock *knl_lx_obj_sock( struct lxobj *o );
IMPORT ER	knl_lx_sock_uuid( struct lxsock *sk, TS_UUID *p_uuid );	/* its object, as proc's fd lists it */
IMPORT BINT	knl_lx_obj_ioctl( struct lxobj *o, UD cmd, UD arg );
IMPORT UINT	knl_lx_obj_mode( struct lxobj *o );
IMPORT void	knl_lx_sock_free( struct lxsock *sk );
IMPORT BINT	knl_lx_sock_rw( struct lxobj *o, struct lxsock *sk, UD ubuf, UD len, BOOL wr );
IMPORT BINT	knl_lx_sock_rwv( struct lxobj *o, struct lxsock *sk, UD uiov, UD cnt, BOOL wr );
IMPORT UINT	knl_lx_sock_poll( struct lxsock *sk, UW *p_seq );
IMPORT BINT	knl_lx_sock_ioctl( struct lxsock *sk, UD cmd, UD arg );
LXDECL(lx_socket);	LXDECL(lx_socketpair);	LXDECL(lx_bind);	LXDECL(lx_listen);
LXDECL(lx_connect);	LXDECL(lx_accept);	LXDECL(lx_accept4);	LXDECL(lx_shutdown);
LXDECL(lx_getsockname);	LXDECL(lx_getpeername);	LXDECL(lx_sendto);	LXDECL(lx_recvfrom);
LXDECL(lx_sendmsg);	LXDECL(lx_recvmsg);	LXDECL(lx_setsockopt);	LXDECL(lx_getsockopt);
IMPORT BOOL	knl_lx_sock_who( INT s, UD *p_ino, UINT *p_uid, INT *p_backlog );	/* /proc/net: who holds socket s of the stack */
/* An AF_UNIX socket as NETLINK_SOCK_DIAG shows it */
typedef struct {
	UD	ino, peer;		/* its inode, the other end's (0 none) */
	INT	type;			/* Linux's SOCK_* */
	INT	state;			/* Linux's TCP_LISTEN (10), TCP_ESTABLISHED (1), TCP_CLOSE (7) */
	UINT	uid;			/* the user of the process that made it */
	INT	rq, wq;			/* a listener's connections waiting and backlog; 0 for the others */
	BOOL	rdshut;			/* shutdown(SHUT_RD) */
	INT	nlen;			/* bytes of name, 0 unnamed */
	UB	name[108];		/* sun_path as given: 0 first for an abstract name */
} T_LXUXDIAG;
IMPORT INT	knl_lx_sock_unix_list( T_LXUXDIAG **p_list );
IMPORT INT	knl_lx_sock_unix_text( UB *t, INT n, INT max );		/* /proc/net/unix: the lines after n */

/*
 * The network as Linux's programs see it (lx_net.c, design 5.10.15):
 * netlink sockets of NETLINK_ROUTE and NETLINK_SOCK_DIAG, the ioctls of
 * the interfaces and the files of /proc/net, all read from the stack's
 * state; the changes of an administrator made to it
 */
struct lxnl;
IMPORT struct lxnl *knl_lx_nl_new( INT proto, BINT *p_err );
IMPORT void	knl_lx_nl_free( struct lxnl *nl );
IMPORT BINT	knl_lx_nl_bind( struct lxnl *nl, CONST UB *sa, UINT len );
IMPORT void	knl_lx_nl_name( struct lxnl *nl, UB *sa );
IMPORT BINT	knl_lx_nl_send( struct lxnl *nl, CONST UB *buf, SZ len, UW dst );
IMPORT BINT	knl_lx_nl_recv( struct lxnl *nl, UB *buf, SZ room, BOOL peek, BOOL *p_trunc );
IMPORT BOOL	knl_lx_nl_ready( struct lxnl *nl );
IMPORT INT	knl_lx_nl_next( struct lxnl *nl );
IMPORT BINT	knl_lx_nl_setopt( struct lxnl *nl, INT level, INT name, INT val );
IMPORT BINT	knl_lx_nl_getopt( struct lxnl *nl, INT level, INT name, INT *p_val );
IMPORT BINT	knl_lx_net_ioctl( UD cmd, UD arg, INT domain );	/* domain: of the socket, AF_INET6 for in6_ifreq */

/* The files of /proc/net, in the order of knl_lx_net_name */
#define LXN_DEV		0
#define LXN_ROUTE	1
#define LXN_TCP		2
#define LXN_TCP6	3
#define LXN_UDP		4
#define LXN_UDP6	5
#define LXN_RAW		6
#define LXN_RAW6	7
#define LXN_UNIX	8
#define LXN_ARP		9
#define LXN_IF_INET6	10
#define LXN_IPV6_ROUTE	11
#define LXN_SOCKSTAT	12
#define LXN_SOCKSTAT6	13
#define LXN_SNMP	14
#define LXN_N		15
IMPORT CONST char *CONST knl_lx_net_name[LXN_N];
IMPORT INT	knl_lx_net_text( UINT which, UB *t, INT max );

/*
 * inotify (lx_ino.c, design 5.10.11): objects of kind LXO_INOTIFY of
 * lx_ev.c, which hands them their reading, polling, ioctl and freeing
 */
struct lxino;
IMPORT BINT	knl_lx_obj_new_ino( BOOL nonblock, BOOL cloexec );
IMPORT struct lxino *knl_lx_obj_ino( UD fd, struct lxobj **p_o, BINT *p_err );
IMPORT struct lxino *knl_lx_ino_new( T_FSWQ *wq, UW *seq );
IMPORT void	knl_lx_ino_free( struct lxino *in );
IMPORT BINT	knl_lx_ino_read( struct lxino *in, UD ubuf, UD len );
IMPORT BOOL	knl_lx_ino_ready( struct lxino *in );
IMPORT BINT	knl_lx_ino_ioctl( struct lxino *in, UD cmd, UD arg );
/* The object a path of the tree of objects names (objfs.c): *p_dir a box, *p_rec the record of its bytes, -1 none */
IMPORT ER	knl_objfs_uuid_of( CONST char *path, TS_UUID *p_uuid, BOOL *p_dir, INT *p_rec );
LXDECL(lx_inotify_init);	LXDECL(lx_inotify_init1);	LXDECL(lx_inotify_add_watch);
LXDECL(lx_inotify_rm_watch);

/* Seconds from 1970-01-01 to 1985-01-01, where the file layer's times start (TS_TIME) */
#define LX_TS_EPOCH	473385600ULL

#endif /* _LX_LX_H_ */
