/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_sysent.c (AArch64)
 *	The Linux system calls of arm64 by their numbers (the generic table
 *	of Linux, asm-generic/unistd.h), and what of them is the
 *	architecture's own: struct stat, the capabilities of the processor
 *	(AT_HWCAP) and the platform's name (design 5.10.1).
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/sbx.h>
#include <ts/proc.h>
#include "cpu_ufault.h"

EXPORT CONST char knl_lx_platform[] = "aarch64";
EXPORT CONST UINT knl_lx_o_directory = 0x4000;		/* O_DIRECTORY: 040000 */
EXPORT CONST UINT knl_lx_o_nofollow = 0x8000;		/* O_NOFOLLOW: 0100000 */

#define O	TS_SBX_OBJ
#define P	TS_SBX_PROC
#define I	LXS_INSIDE
#define R	LXS_NORESTART

EXPORT CONST LXSYSENT knl_lx_sysent[] = {
	[17]  = LXE(lx_getcwd, 0, 0),
	[23]  = LXE(lx_dup, 0, 0),
	[24]  = LXE(lx_dup3, 0, 0),
	[25]  = LXE(lx_fcntl, 0, I),
	[29]  = LXE(lx_ioctl, 0, I),
	[48]  = LXE(lx_faccessat, O, I),
	[49]  = LXE(lx_chdir, O, I),
	[56]  = LXE(lx_openat, O, I),
	[57]  = LXE(lx_close, 0, I),
	[59]  = LXE(lx_pipe2, 0, I),
	[61]  = LXE(lx_getdents64, 0, I),
	[62]  = LXE(lx_lseek, 0, I),
	[63]  = LXE(lx_read, 0, I),
	[64]  = LXE(lx_write, 0, I),
	[65]  = LXE(lx_readv, 0, I),
	[66]  = LXE(lx_writev, 0, I),
	[67]  = LXE(lx_pread64, 0, I),
	[68]  = LXE(lx_pwrite64, 0, I),
	[69]  = LXE(lx_preadv, 0, I),
	[70]  = LXE(lx_pwritev, 0, I),
	[286] = LXE(lx_preadv2, 0, I),
	[287] = LXE(lx_pwritev2, 0, I),
	[34]  = LXE(lx_mkdirat, O, I),
	[35]  = LXE(lx_unlinkat, O, I),
	[38]  = LXE(lx_renameat, O, I),
	[276] = LXE(lx_renameat2, O, I),
	[72]  = LXE(lx_pselect6, 0, I | R),
	[73]  = LXE(lx_ppoll, 0, I | R),
	[78]  = LXE(lx_readlinkat, O, I),
	[79]  = LXE(lx_newfstatat, O, I),
	[80]  = LXE(lx_fstat, 0, I),
	[93]  = LXE(lx_exit, 0, 0),
	[94]  = LXE(lx_exit_group, 0, 0),
	[96]  = LXE(lx_set_tid_address, 0, 0),
	[98]  = LXE(lx_futex, 0, R),
	[99]  = LXE(lx_set_robust_list, 0, 0),
	[100] = LXE(lx_get_robust_list, 0, 0),
	[101] = LXE(lx_nanosleep, 0, R),
	[113] = LXE(lx_clock_gettime, 0, 0),
	[114] = LXE(lx_clock_getres, 0, 0),
	[115] = LXE(lx_clock_nanosleep, 0, R),
	[123] = LXE(lx_sched_getaffinity, 0, 0),
	[124] = LXE(lx_sched_yield, 0, 0),
	[129] = LXE(lx_kill, P, 0),
	[130] = LXE(lx_tkill, P, 0),
	[131] = LXE(lx_tgkill, P, 0),
	[132] = LXE(lx_sigaltstack, 0, 0),
	[133] = LXE(lx_rt_sigsuspend, 0, R),
	[134] = LXE(lx_rt_sigaction, 0, 0),
	[135] = LXE(lx_rt_sigprocmask, 0, 0),
	[136] = LXE(lx_rt_sigpending, 0, 0),
	[139] = LXE(lx_rt_sigreturn, 0, R),
	[140] = LXE(lx_setpriority, P, 0),
	[141] = LXE(lx_getpriority, 0, 0),
	[116] = LXE(lx_syslog, 0, 0),
	[154] = LXE(lx_setpgid, P, 0),
	[155] = LXE(lx_getpgid, 0, 0),
	[156] = LXE(lx_getsid, 0, 0),
	[157] = LXE(lx_setsid, P, 0),
	[160] = LXE(lx_uname, 0, 0),
	[163] = LXE(lx_getrlimit, 0, 0),
	[169] = LXE(lx_gettimeofday, 0, 0),
	[172] = LXE(lx_getpid, 0, 0),
	[173] = LXE(lx_getppid, 0, 0),
	[174] = LXE(lx_getuid, 0, 0),
	[175] = LXE(lx_getuid, 0, 0),			/* geteuid */
	[176] = LXE(lx_getgid, 0, 0),
	[177] = LXE(lx_getgid, 0, 0),			/* getegid */
	[167] = LXE(lx_prctl, 0, 0),
	[92]  = LXE(lx_personality, 0, 0),
	[178] = LXE(lx_gettid, 0, 0),
	[179] = LXE(lx_sysinfo, 0, 0),
	[424] = LXE(lx_pidfd_send_signal, P, 0),
	[434] = LXE(lx_pidfd_open, 0, I),
	[165] = LXE(lx_getrusage, 0, 0),
	[153] = LXE(lx_times, 0, 0),
	[158] = LXE(lx_getgroups, 0, 0),
	[148] = LXE(lx_getresuid, 0, 0),
	[150] = LXE(lx_getresgid, 0, 0),
	[214] = LXE(lx_brk, 0, 0),
	[215] = LXE(lx_munmap, 0, 0),
	[220] = LXE(lx_clone, P, 0),
	[221] = LXE(lx_execve, P, 0),
	[222] = LXE(lx_mmap, 0, I),
	[226] = LXE(lx_mprotect, 0, 0),
	[233] = LXE(lx_madvise, 0, 0),
	[260] = LXE(lx_wait4, 0, 0),
	[261] = LXE(lx_prlimit64, 0, 0),
	[278] = LXE(lx_getrandom, 0, 0),
	[283] = LXE(lx_membarrier, 0, 0),
	[293] = LXE(knl_lx_enosys, 0, 0),		/* rseq: not offered, the C library goes without */
	[436] = LXE(lx_close_range, 0, I),
	[439] = LXE(lx_faccessat2, O, I),
	[19]  = LXE(lx_eventfd2, 0, I),
	[20]  = LXE(lx_epoll_create1, 0, I),
	[21]  = LXE(lx_epoll_ctl, 0, I),
	[22]  = LXE(lx_epoll_pwait, 0, I | R),
	[85]  = LXE(lx_timerfd_create, 0, I),
	[86]  = LXE(lx_timerfd_settime, 0, I),
	[87]  = LXE(lx_timerfd_gettime, 0, I),
	[441] = LXE(lx_epoll_pwait2, 0, I | R),
	[216] = LXE(lx_mremap, 0, 0),
	[74]  = LXE(lx_signalfd4, 0, I),
	[26]  = LXE(lx_inotify_init1, 0, I),
	[27]  = LXE(lx_inotify_add_watch, O, I),
	[28]  = LXE(lx_inotify_rm_watch, 0, I),
	/* files: sizes, the medium, modes, owners, times, names (lx_fd.c) */
	[45]  = LXE(lx_truncate, O, I),
	[46]  = LXE(lx_ftruncate, 0, I),
	[47]  = LXE(lx_fallocate, 0, I),
	[81]  = LXE(lx_sync, 0, I),
	[82]  = LXE(lx_fsync, 0, I),
	[83]  = LXE(lx_fdatasync, 0, I),
	[267] = LXE(lx_syncfs, 0, I),
	[52]  = LXE(lx_fchmod, 0, I),
	[53]  = LXE(lx_fchmodat, O, I),
	[452] = LXE(lx_fchmodat2, O, I),
	[54]  = LXE(lx_fchownat, O, I),
	[55]  = LXE(lx_fchown, 0, I),
	[88]  = LXE(lx_utimensat, O, I),
	[291] = LXE(lx_statx, O, I),
	[43]  = LXE(lx_statfs, O, I),
	[44]  = LXE(lx_fstatfs, 0, I),
	[36]  = LXE(lx_symlinkat, O, 0),
	[37]  = LXE(lx_linkat, O, I),
	[50]  = LXE(lx_fchdir, 0, I),
	[166] = LXE(lx_umask, 0, 0),
	[102] = LXE(lx_getitimer, 0, 0),
	[103] = LXE(lx_setitimer, 0, 0),
	[71]  = LXE(lx_sendfile, 0, I),
	[285] = LXE(lx_copy_file_range, 0, I),
	[5]   = LXE(lx_setxattr, O, I),		/* setxattr ... fremovexattr */
	[6]   = LXE(lx_lsetxattr, O, I),
	[7]   = LXE(lx_fsetxattr, 0, I),
	[8]   = LXE(lx_getxattr, O, I),
	[9]   = LXE(lx_lgetxattr, O, I),
	[10]  = LXE(lx_fgetxattr, 0, I),
	[11]  = LXE(lx_listxattr, O, I),
	[12]  = LXE(lx_llistxattr, O, I),
	[13]  = LXE(lx_flistxattr, 0, I),
	[14]  = LXE(lx_removexattr, O, I),
	[15]  = LXE(lx_lremovexattr, O, I),
	[16]  = LXE(lx_fremovexattr, 0, I),
	/* locks, FIFOs, shared mappings (lx_fd.c, lx_shm.c) */
	[32]  = LXE(lx_flock, 0, I),
	[33]  = LXE(lx_mknodat, O, I),
	[227] = LXE(lx_msync, 0, I),
	[279] = LXE(lx_memfd_create, O, I),
	/* sockets (lx_sock.c) */
	[198] = LXE(lx_socket, TS_SBX_NET, I),
	[199] = LXE(lx_socketpair, 0, I),
	[200] = LXE(lx_bind, 0, I),
	[201] = LXE(lx_listen, 0, I),
	[202] = LXE(lx_accept, 0, I),
	[203] = LXE(lx_connect, 0, I),
	[204] = LXE(lx_getsockname, 0, I),
	[205] = LXE(lx_getpeername, 0, I),
	[206] = LXE(lx_sendto, 0, I),
	[207] = LXE(lx_recvfrom, 0, I),
	[208] = LXE(lx_setsockopt, 0, I),
	[209] = LXE(lx_getsockopt, 0, I),
	[210] = LXE(lx_shutdown, 0, I),
	[211] = LXE(lx_sendmsg, 0, I),
	[212] = LXE(lx_recvmsg, 0, I),
	[242] = LXE(lx_accept4, 0, I),
};

EXPORT CONST INT knl_lx_nsysent = (INT)( sizeof(knl_lx_sysent) / sizeof(knl_lx_sysent[0]) );

/* The user stack pointer and the thread pointer (TPIDR_EL0) of a call */
EXPORT UD knl_lx_frame_sp( CONST T_EXCFRAME *f )	{ return f->sp_el0; }
EXPORT UD knl_lx_frame_tls( CONST T_EXCFRAME *f )	{ return f->tpidr_el0; }

/* A frame that returns to a program's first instruction: every register 0 but the stack pointer */
#ifdef LX_TRACE
EXPORT UD knl_lx_frame_pc( CONST T_EXCFRAME *f )	{ return f->elr; }

/* Which arguments of call nr are paths, a bit for each (make LXTRACE) */
EXPORT UINT knl_lx_trace_paths( UD nr )
{
	switch ( nr ) {
	  case 49: case 221:
		return 0x1;				/* chdir execve */
	  case 34: case 35: case 48: case 56: case 78: case 79: case 88: case 291:
		return 0x2;				/* mkdirat unlinkat faccessat openat readlinkat newfstatat utimensat statx */
	  case 37: case 38: case 276:
		return 0xA;				/* linkat renameat renameat2 */
	  case 36:
		return 0x5;				/* symlinkat */
	  default:
		return 0;
	}
}
#endif

EXPORT void knl_lx_frame_start( T_EXCFRAME *f, UD pc, UD sp )
{
	static CONST UD	zero[10];

	knl_tsk_ucallee_set(zero);		/* x19-x28 too, as the call returns */
	knl_memset(f->x, 0, sizeof(f->x));
	f->fp = 0;
	f->lr = 0;
	f->elr = pc;
	f->sp_el0 = sp;
	f->tpidr_el0 = 0;
	f->spsr &= ~(UD)PSR_NZCV;
}

/*
 * The frame set to start a TessronOS program (execve of a Linux process
 * into one): every register 0, at pc, on the stack whose top is top, 16
 * byte aligned, as a new task of a process starts (cpu_task.h)
 */
EXPORT void knl_lx_frame_native( T_EXCFRAME *f, UD pc, UD top )
{
	knl_lx_frame_start(f, pc, top & ~(UD)15);
}

/* The capabilities of the processor as Linux's HWCAP_* of arm64, from its ID registers */
EXPORT UD knl_lx_hwcap( UD *p_hwcap2 )
{
	UD	isar0, isar1, pfr0, hw = 0, f;

	Asm("mrs %0, id_aa64isar0_el1" : "=r"(isar0));
	Asm("mrs %0, id_aa64isar1_el1" : "=r"(isar1));
	Asm("mrs %0, id_aa64pfr0_el1" : "=r"(pfr0));
#define FLD(r, s)	( ( (r) >> (s) ) & 0xf )
	f = FLD(pfr0, 16);
	if ( f != 0xf ) hw |= 1ULL << 0;			/* FP */
	if ( f == 1 ) hw |= 1ULL << 9;				/* FPHP */
	f = FLD(pfr0, 20);
	if ( f != 0xf ) hw |= 1ULL << 1;			/* ASIMD */
	if ( f == 1 ) hw |= 1ULL << 10;				/* ASIMDHP */
	hw |= 1ULL << 2;					/* EVTSTRM: the generic timer's event stream */
	f = FLD(isar0, 4);
	if ( f >= 1 ) hw |= 1ULL << 3;				/* AES */
	if ( f >= 2 ) hw |= 1ULL << 4;				/* PMULL */
	if ( FLD(isar0, 8) >= 1 ) hw |= 1ULL << 5;		/* SHA1 */
	f = FLD(isar0, 12);
	if ( f >= 1 ) hw |= 1ULL << 6;				/* SHA2 */
	if ( f >= 2 ) hw |= 1ULL << 21;				/* SHA512 */
	if ( FLD(isar0, 16) >= 1 ) hw |= 1ULL << 7;		/* CRC32 */
	if ( FLD(isar0, 20) >= 2 ) hw |= 1ULL << 8;		/* ATOMICS */
	if ( FLD(isar0, 28) >= 1 ) hw |= 1ULL << 12;		/* ASIMDRDM */
	if ( FLD(isar0, 32) >= 1 ) hw |= 1ULL << 17;		/* SHA3 */
	if ( FLD(isar0, 36) >= 1 ) hw |= 1ULL << 18;		/* SM3 */
	if ( FLD(isar0, 40) >= 1 ) hw |= 1ULL << 19;		/* SM4 */
	if ( FLD(isar0, 44) >= 1 ) hw |= 1ULL << 20;		/* ASIMDDP */
	if ( FLD(isar0, 48) >= 1 ) hw |= 1ULL << 23;		/* ASIMDFHM */
	if ( FLD(isar1, 0) >= 1 ) hw |= 1ULL << 16;		/* DCPOP */
	if ( FLD(isar1, 12) >= 1 ) hw |= 1ULL << 13;		/* JSCVT */
	if ( FLD(isar1, 16) >= 1 ) hw |= 1ULL << 14;		/* FCMA */
	f = FLD(isar1, 20);
	if ( f >= 1 ) hw |= 1ULL << 15;				/* LRCPC */
	if ( f >= 2 ) hw |= 1ULL << 26;				/* ILRCPC */
#undef FLD
	*p_hwcap2 = 0;
	return hw;
}

/* struct stat of arm64 (asm-generic/stat.h): 128 bytes */
EXPORT BINT knl_lx_stat_out( UD ustat, CONST LXSTAT *st )
{
	UB	b[128];

	knl_memset(b, 0, sizeof(b));
#define PUT(off, v, n)	do { UD v_ = (UD)(v); knl_memcpy(b + (off), &v_, (n)); } while ( 0 )
	PUT(0, st->dev, 8);
	PUT(8, st->ino, 8);
	PUT(16, st->mode, 4);
	PUT(20, st->nlink, 4);
	PUT(24, st->uid, 4);
	PUT(28, st->gid, 4);
	PUT(32, st->rdev, 8);
	PUT(48, st->size, 8);
	PUT(56, st->blksize, 4);
	PUT(64, st->blocks, 8);
	PUT(72, st->atime, 8);
	PUT(80, st->atime_ns, 8);
	PUT(88, st->mtime, 8);
	PUT(96, st->mtime_ns, 8);
	PUT(104, st->ctime, 8);
	PUT(112, st->ctime_ns, 8);
#undef PUT
	return knl_lx_cpout(ustat, b, sizeof(b)) ? 0 : -LX_EFAULT;
}

/* ---------------------------------------------------------------- signals (design 5.10.7) */

/*
 * Linux's struct rt_sigframe of arm64: siginfo (128 bytes), then the
 * ucontext -- uc_flags, uc_link, uc_stack, uc_sigmask, padding to 1024
 * bits of mask, and the sigcontext (16-aligned): fault_address,
 * x0-x30, sp, pc, pstate, and __reserved (4096, 16-aligned), where the
 * FP/SIMD record lies first and a record of 0 ends them
 */
#define SF_INFO		0
#define SF_UC		128
#define UC_STACK	16
#define UC_SIGMASK	40
#define UC_MCTX		176
#define MC_REGS		8
#define MC_SP		256
#define MC_PC		264
#define MC_PSTATE	272
#define MC_RES		288
#define SF_SIZE		( SF_UC + UC_MCTX + MC_RES + 4096 )
#define FPSIMD_MAGIC	0x46508001
#define FPSIMD_SIZE	528
#define UC_READ		( UC_MCTX + MC_RES + FPSIMD_SIZE )	/* what rt_sigreturn reads of the ucontext */

/*
 * The frame of a handler below top, and the call's frame turned to the
 * handler: x0 the signal, x1 the siginfo, x2 the ucontext, x29 a frame
 * record of where it was, x30 sa_restorer. ret is what the call
 * answered, the value of x0 in the ucontext. FALSE when the stack has
 * no room.
 */
EXPORT BOOL knl_lx_sig_frame( T_EXCFRAME *f, BINT ret, INT sig, CONST LXSIGACT *a, CONST UB *info,
			      UD oldmask, UD top, CONST UD ss[3], UBINT *p_v )
{
	UD	rec, base, cal[10], r2[2];
	UB	*b, *uc, *mc, *fp;
	T_TSFLT	*c;
	INT	i;
	BOOL	ok;

	rec = ( top - 16 ) & ~(UD)15;
	base = ( rec - SF_SIZE ) & ~(UD)15;
	if ( base >= top || !knl_lx_uok(base, top - base, TRUE) ) {
		return FALSE;
	}
	b = (UB *)Kmalloc(SF_SIZE + sizeof(T_TSFLT) + 16);
	if ( b == NULL ) {
		return FALSE;
	}
	knl_memset(b, 0, SF_SIZE);
	c = (T_TSFLT *)( ( (UBINT)b + SF_SIZE + 15 ) & ~(UBINT)15 );
	knl_uflt_from_call(c, (CONST UD *)f, (UD)ret);
	knl_uflt_save_fp(c);
	knl_tsk_ucallee_get(cal);

	knl_memcpy(b + SF_INFO, info, LX_SIGINFO_SIZE);
	uc = b + SF_UC;
	*(UD *)( uc + UC_STACK ) = ss[0];
	*(INT *)( uc + UC_STACK + 8 ) = (INT)ss[1];
	*(UD *)( uc + UC_STACK + 16 ) = ss[2];
	*(UD *)( uc + UC_SIGMASK ) = oldmask;
	mc = uc + UC_MCTX;
	for ( i = 0; i < 31; i++ ) {
		*(UD *)( mc + MC_REGS + i * 8 ) = ( i >= 19 && i <= 28 ) ? cal[i - 19] : c->regs[i];
	}
	*(UD *)( mc + MC_SP ) = c->sp;
	*(UD *)( mc + MC_PC ) = c->pc;
	*(UD *)( mc + MC_PSTATE ) = f->spsr;
	fp = mc + MC_RES;
	*(UW *)( fp + 0 ) = FPSIMD_MAGIC;
	*(UW *)( fp + 4 ) = FPSIMD_SIZE;
	*(UW *)( fp + 8 ) = (UW)c->fpsr;
	*(UW *)( fp + 12 ) = (UW)c->fpcr;
	knl_memcpy(fp + 16, c->vregs, 512);		/* q0-q31, each its low half first */
	r2[0] = f->fp;
	r2[1] = f->lr;
	ok = knl_lx_cpout(base, b, SF_SIZE) && knl_lx_cpout(rec, r2, sizeof(r2));
	Kfree(b);
	if ( !ok ) {
		return FALSE;
	}
	f->x[0] = (UD)sig;
	f->x[1] = base + SF_INFO;
	f->x[2] = base + SF_UC;
	f->fp = rec;
	f->lr = a->restorer;
	f->sp_el0 = base;
	f->elr = a->handler;
	*p_v = (UBINT)sig;			/* x0, as the call returns */
	return TRUE;
}

/*
 * rt_sigreturn: the frame at the stack pointer back into the call's
 * frame, x19-x28 for the return of the call (knl_tsk_ucallee_set), the
 * FP/SIMD registers, and its uc_sigmask. Of pstate only NZCV. FALSE
 * when it is not a frame to go back by.
 */
EXPORT BOOL knl_lx_sig_restore( T_EXCFRAME *f, UD *p_mask, BINT *p_ret, UD ss[3] )
{
	UD	base = f->sp_el0, cal[10];
	UB	*b, *mc, *fp;
	T_TSFLT	*c;
	INT	i;
	BOOL	ok = FALSE;

	if ( ( base & 15 ) != 0 ) {
		return FALSE;
	}
	b = (UB *)Kmalloc(UC_READ + sizeof(T_TSFLT) + 16);
	if ( b == NULL ) {
		return FALSE;
	}
	c = (T_TSFLT *)( ( (UBINT)b + UC_READ + 15 ) & ~(UBINT)15 );
	if ( knl_lx_cpin(b, base + SF_UC, UC_READ) ) {
		mc = b + UC_MCTX;
		fp = mc + MC_RES;
		if ( *(UW *)( fp + 0 ) == FPSIMD_MAGIC && *(UW *)( fp + 4 ) >= FPSIMD_SIZE ) {
			for ( i = 0; i < 31; i++ ) {
				c->regs[i] = *(UD *)( mc + MC_REGS + i * 8 );
			}
			for ( i = 0; i < 10; i++ ) {
				cal[i] = c->regs[19 + i];
			}
			c->sp = *(UD *)( mc + MC_SP );
			c->pc = *(UD *)( mc + MC_PC );
			c->pstate = *(UD *)( mc + MC_PSTATE );
			c->fpsr = *(UW *)( fp + 8 );
			c->fpcr = *(UW *)( fp + 12 );
			knl_memcpy(c->vregs, fp + 16, 512);
			knl_uflt_to_frame((UD *)f, c);
			knl_uflt_load_fp(c);
			knl_tsk_ucallee_set(cal);
			*p_mask = *(UD *)( b + UC_SIGMASK );
			*p_ret = (BINT)c->regs[0];
			ss[0] = *(UD *)( b + UC_STACK );
			ss[1] = (UD)*(UW *)( b + UC_STACK + 8 );
			ss[2] = *(UD *)( b + UC_STACK + 16 );
			ok = TRUE;
		}
	}
	Kfree(b);
	return ok;
}

/* x0: the value of a call, the register a signal's number goes in */
EXPORT UBINT knl_lx_frame_ret( CONST T_EXCFRAME *f )
{
	return f->x[0];
}

EXPORT void knl_lx_frame_set_ret( T_EXCFRAME *f, UBINT v )
{
	f->x[0] = v;
}

/*
 * The signal of a fault (design 5.10.10), by ESR_EL1: an abort SIGSEGV
 * (SEGV_MAPERR for a translation fault, SEGV_ACCERR for the rest), an
 * alignment fault SIGBUS (BUS_ADRALN), an instruction that is not one
 * or the illegal state SIGILL (ILL_ILLOPC), BRK SIGTRAP (TRAP_BRKPT), a
 * trapped floating-point exception SIGFPE
 */
#define EC_UNKNOWN	0x00
#define EC_ILLSTATE	0x0e
#define EC_IABT_EL0	0x20
#define EC_PCALIGN	0x22
#define EC_DABT_EL0	0x24
#define EC_SPALIGN	0x26
#define EC_FPEXC	0x2c
#define EC_BRK		0x3c

EXPORT void knl_lx_fault_sig( CONST T_EXCFRAME *f, UD esr, UD far, INT *p_sig, INT *p_code, UD *p_addr )
{
	UW	ec = (UW)( esr >> 26 ) & 0x3f, fsc = (UW)esr & 0x3f;

	*p_addr = far;
	switch ( ec ) {
	  case EC_IABT_EL0:
	  case EC_DABT_EL0:
		if ( fsc == 0x21 ) {
			*p_sig = 7;			/* SIGBUS */
			*p_code = 1;			/* BUS_ADRALN */
		} else {
			*p_sig = 11;			/* SIGSEGV */
			*p_code = ( fsc >= 0x04 && fsc <= 0x07 ) ? 1 : 2;	/* SEGV_MAPERR, SEGV_ACCERR */
		}
		break;
	  case EC_PCALIGN:
	  case EC_SPALIGN:
		*p_sig = 7;
		*p_code = 1;
		break;
	  case EC_FPEXC:
		*p_sig = 8;				/* SIGFPE */
		*p_code = 0;
		*p_addr = f->elr;
		break;
	  case EC_BRK:
		*p_sig = 5;				/* SIGTRAP */
		*p_code = 1;				/* TRAP_BRKPT */
		*p_addr = f->elr;
		break;
	  default:
		*p_sig = 4;				/* SIGILL: EC_UNKNOWN, EC_ILLSTATE and the rest */
		*p_code = 1;				/* ILL_ILLOPC */
		*p_addr = f->elr;
		break;
	}
}

/* The call made again as the frame returns: back to the svc, x0 the first argument it had */
EXPORT UBINT knl_lx_frame_restart( T_EXCFRAME *f )
{
	f->elr -= 4;
	return f->x[0];
}

/* A number in hex after "0x", at least digits of them */
LOCAL INT ci_hex( UB *t, INT n, INT max, UD v, INT digits )
{
	char	b[20], one[2];
	INT	k = 0;

	do {
		b[k++] = "0123456789abcdef"[v & 15];
		v >>= 4;
	} while ( v != 0 || k < digits );
	n = knl_oj_put(t, n, max, "0x");
	one[1] = 0;
	while ( k > 0 && n >= 0 ) {
		one[0] = b[--k];
		n = knl_oj_put(t, n, max, one);
	}
	return n;
}

/*
 * The lines of /proc/cpuinfo that tell the processor, after its number,
 * as Linux's arm64 writes them: BogoMIPS (twice the generic timer's
 * rate in MHz), the features of AT_HWCAP by Linux's names, and the
 * fields of MIDR_EL1. The processors are taken to be alike: those of
 * the processor that reads it.
 */
EXPORT INT knl_lx_cpuinfo( UB *t, INT n, INT max )
{
	static CONST char *CONST hw_name[] = {
		"fp", "asimd", "evtstrm", "aes", "pmull", "sha1", "sha2", "crc32", "atomics", "fphp",
		"asimdhp", "cpuid", "asimdrdm", "jscvt", "fcma", "lrcpc", "dcpop", "sha3", "sm3", "sm4",
		"asimddp", "sha512", "sve", "asimdfhm", "dit", "uscat", "ilrcpc"
	};
	UD	midr, frq, h2, hw = knl_lx_hwcap(&h2), bm;
	INT	i;

	Asm("mrs %0, midr_el1" : "=r"(midr));
	Asm("mrs %0, cntfrq_el0" : "=r"(frq));
	bm = frq / 5000;				/* BogoMIPS in hundredths: 2 * frq / 10^6 */
	n = knl_oj_put(t, n, max, "BogoMIPS\t: ");
	n = knl_oj_put_num(t, n, max, (D)( bm / 100 ));
	n = knl_oj_put(t, n, max, ( bm % 100 < 10 ) ? ".0" : ".");
	n = knl_oj_put_num(t, n, max, (D)( bm % 100 ));
	n = knl_oj_put(t, n, max, "\nFeatures\t:");
	for ( i = 0; i < (INT)( sizeof(hw_name) / sizeof(hw_name[0]) ); i++ ) {
		if ( ( hw & ( 1ULL << i ) ) == 0 ) continue;
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put(t, n, max, hw_name[i]);
	}
	n = knl_oj_put(t, n, max, "\nCPU implementer\t: ");
	n = ci_hex(t, n, max, ( midr >> 24 ) & 0xff, 2);
	n = knl_oj_put(t, n, max, "\nCPU architecture: 8\nCPU variant\t: ");
	n = ci_hex(t, n, max, ( midr >> 20 ) & 0xf, 1);
	n = knl_oj_put(t, n, max, "\nCPU part\t: ");
	n = ci_hex(t, n, max, ( midr >> 4 ) & 0xfff, 3);
	n = knl_oj_put(t, n, max, "\nCPU revision\t: ");
	n = knl_oj_put_num(t, n, max, (D)( midr & 0xf ));
	return knl_oj_put(t, n, max, "\n");
}
