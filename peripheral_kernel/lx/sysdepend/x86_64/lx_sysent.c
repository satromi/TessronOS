/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_sysent.c (x86-64)
 *	The Linux system calls of x86-64 by their numbers (Linux's
 *	syscall_64.tbl), and what of them is the architecture's own: struct
 *	stat, arch_prctl, the capabilities of the processor (AT_HWCAP) and
 *	the platform's name (design 5.10.1).
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/sbx.h>
#include <ts/proc.h>
#include "cpu_ufault.h"

EXPORT CONST char knl_lx_platform[] = "x86_64";
EXPORT CONST UINT knl_lx_o_directory = 0x10000;		/* O_DIRECTORY: 0200000 */
EXPORT CONST UINT knl_lx_o_nofollow = 0x20000;		/* O_NOFOLLOW: 0400000 */

IMPORT ER knl_set_tls( UBINT tp );			/* syscall.c: the FS base */

#define ARCH_SET_GS	0x1001
#define ARCH_SET_FS	0x1002
#define ARCH_GET_FS	0x1003
#define ARCH_GET_GS	0x1004

LOCAL BINT lx_arch_prctl( UD code, UD addr, UD a2, UD a3, UD a4, UD a5 )
{
	TCB	*me = knl_ctxtsk;
	UD	v;

	switch ( code ) {
	  case ARCH_SET_FS:
		return ( knl_set_tls((UBINT)addr) < E_OK ) ? -LX_EPERM : 0;
	  case ARCH_GET_FS:
		v = me->tskctxb.fsbase;
		return knl_lx_cpout(addr, &v, sizeof(v)) ? 0 : -LX_EFAULT;
	  default:
		return -LX_EINVAL;		/* GS is the kernel's (swapgs) */
	}
}

/* clone of x86-64: flags, stack, ptid, ctid, tls -- tls and ctid the other way round */
LOCAL BINT lx_clone_x64( UD flags, UD newsp, UD ptid, UD ctid, UD tls, UD a5 )
{
	return lx_clone(flags, newsp, ptid, tls, ctid, 0);
}

#define O	TS_SBX_OBJ
#define P	TS_SBX_PROC
#define I	LXS_INSIDE
#define R	LXS_NORESTART

EXPORT CONST LXSYSENT knl_lx_sysent[] = {
	[0]   = LXE(lx_read, 0, I),
	[1]   = LXE(lx_write, 0, I),
	[2]   = LXE(lx_open, O, I),
	[3]   = LXE(lx_close, 0, I),
	[4]   = LXE(lx_stat, O, I),
	[5]   = LXE(lx_fstat, 0, I),
	[6]   = LXE(lx_lstat, O, I),
	[7]   = LXE(lx_poll, 0, I | R),
	[8]   = LXE(lx_lseek, 0, I),
	[9]   = LXE(lx_mmap, 0, I),
	[10]  = LXE(lx_mprotect, 0, 0),
	[11]  = LXE(lx_munmap, 0, 0),
	[12]  = LXE(lx_brk, 0, 0),
	[13]  = LXE(lx_rt_sigaction, 0, 0),
	[14]  = LXE(lx_rt_sigprocmask, 0, 0),
	[15]  = LXE(lx_rt_sigreturn, 0, R),
	[16]  = LXE(lx_ioctl, 0, I),
	[17]  = LXE(lx_pread64, 0, I),
	[18]  = LXE(lx_pwrite64, 0, I),
	[19]  = LXE(lx_readv, 0, I),
	[20]  = LXE(lx_writev, 0, I),
	[295] = LXE(lx_preadv, 0, I),
	[296] = LXE(lx_pwritev, 0, I),
	[327] = LXE(lx_preadv2, 0, I),
	[328] = LXE(lx_pwritev2, 0, I),
	[82]  = LXE(lx_rename, O, I),
	[83]  = LXE(lx_mkdir, O, I),
	[84]  = LXE(lx_rmdir, O, I),
	[87]  = LXE(lx_unlink, O, I),
	[258] = LXE(lx_mkdirat, O, I),
	[263] = LXE(lx_unlinkat, O, I),
	[264] = LXE(lx_renameat, O, I),
	[316] = LXE(lx_renameat2, O, I),
	[21]  = LXE(lx_access, O, I),
	[22]  = LXE(lx_pipe, 0, I),
	[23]  = LXE(lx_select, 0, I | R),
	[24]  = LXE(lx_sched_yield, 0, 0),
	[28]  = LXE(lx_madvise, 0, 0),
	[32]  = LXE(lx_dup, 0, 0),
	[33]  = LXE(lx_dup2, 0, I),
	[34]  = LXE(lx_pause, 0, R),
	[35]  = LXE(lx_nanosleep, 0, R),
	[37]  = LXE(lx_alarm, 0, 0),
	[36]  = LXE(lx_getitimer, 0, 0),
	[38]  = LXE(lx_setitimer, 0, 0),
	[39]  = LXE(lx_getpid, 0, 0),
	[56]  = LXE(lx_clone_x64, P, 0),
	[57]  = LXE(lx_fork, P, 0),
	[58]  = LXE(lx_vfork, P, 0),
	[59]  = LXE(lx_execve, P, 0),
	[60]  = LXE(lx_exit, 0, 0),
	[61]  = LXE(lx_wait4, 0, 0),
	[62]  = LXE(lx_kill, P, 0),
	[63]  = LXE(lx_uname, 0, 0),
	[72]  = LXE(lx_fcntl, 0, I),
	[79]  = LXE(lx_getcwd, 0, 0),
	[80]  = LXE(lx_chdir, O, I),
	[89]  = LXE(lx_readlink, O, I),
	[96]  = LXE(lx_gettimeofday, 0, 0),
	[97]  = LXE(lx_getrlimit, 0, 0),
	[99]  = LXE(lx_sysinfo, 0, 0),
	[85]  = LXE(lx_creat, O, I),
	[98]  = LXE(lx_getrusage, 0, 0),
	[100] = LXE(lx_times, 0, 0),
	[115] = LXE(lx_getgroups, 0, 0),
	[118] = LXE(lx_getresuid, 0, 0),
	[120] = LXE(lx_getresgid, 0, 0),
	[102] = LXE(lx_getuid, 0, 0),
	[104] = LXE(lx_getgid, 0, 0),
	[107] = LXE(lx_getuid, 0, 0),			/* geteuid */
	[108] = LXE(lx_getgid, 0, 0),			/* getegid */
	[109] = LXE(lx_setpgid, P, 0),
	[110] = LXE(lx_getppid, 0, 0),
	[111] = LXE(lx_getpgrp, 0, 0),
	[112] = LXE(lx_setsid, P, 0),
	[121] = LXE(lx_getpgid, 0, 0),
	[124] = LXE(lx_getsid, 0, 0),
	[127] = LXE(lx_rt_sigpending, 0, 0),
	[130] = LXE(lx_rt_sigsuspend, 0, R),
	[131] = LXE(lx_sigaltstack, 0, 0),
	[157] = LXE(lx_prctl, 0, 0),
	[135] = LXE(lx_personality, 0, 0),
	[140] = LXE(lx_getpriority, 0, 0),
	[141] = LXE(lx_setpriority, P, 0),
	[103] = LXE(lx_syslog, 0, 0),
	[158] = LXE(lx_arch_prctl, 0, 0),
	[186] = LXE(lx_gettid, 0, 0),
	[200] = LXE(lx_tkill, P, 0),
	[202] = LXE(lx_futex, 0, R),
	[204] = LXE(lx_sched_getaffinity, 0, 0),
	[217] = LXE(lx_getdents64, 0, I),
	[218] = LXE(lx_set_tid_address, 0, 0),
	[228] = LXE(lx_clock_gettime, 0, 0),
	[229] = LXE(lx_clock_getres, 0, 0),
	[230] = LXE(lx_clock_nanosleep, 0, R),
	[231] = LXE(lx_exit_group, 0, 0),
	[234] = LXE(lx_tgkill, P, 0),
	[257] = LXE(lx_openat, O, I),
	[262] = LXE(lx_newfstatat, O, I),
	[267] = LXE(lx_readlinkat, O, I),
	[269] = LXE(lx_faccessat, O, I),
	[270] = LXE(lx_pselect6, 0, I | R),
	[271] = LXE(lx_ppoll, 0, I | R),
	[273] = LXE(lx_set_robust_list, 0, 0),
	[274] = LXE(lx_get_robust_list, 0, 0),
	[292] = LXE(lx_dup3, 0, I),
	[293] = LXE(lx_pipe2, 0, I),
	[302] = LXE(lx_prlimit64, 0, 0),
	[318] = LXE(lx_getrandom, 0, 0),
	[324] = LXE(lx_membarrier, 0, 0),
	[334] = LXE(knl_lx_enosys, 0, 0),		/* rseq: not offered, the C library goes without */
	[424] = LXE(lx_pidfd_send_signal, P, 0),
	[434] = LXE(lx_pidfd_open, 0, I),
	[436] = LXE(lx_close_range, 0, I),
	[439] = LXE(lx_faccessat2, O, I),
	[213] = LXE(lx_epoll_create, 0, I),
	[232] = LXE(lx_epoll_wait, 0, I | R),
	[233] = LXE(lx_epoll_ctl, 0, I),
	[281] = LXE(lx_epoll_pwait, 0, I | R),
	[283] = LXE(lx_timerfd_create, 0, I),
	[284] = LXE(lx_eventfd, 0, I),
	[286] = LXE(lx_timerfd_settime, 0, I),
	[287] = LXE(lx_timerfd_gettime, 0, I),
	[290] = LXE(lx_eventfd2, 0, I),
	[291] = LXE(lx_epoll_create1, 0, I),
	[441] = LXE(lx_epoll_pwait2, 0, I | R),
	[25]  = LXE(lx_mremap, 0, 0),
	[282] = LXE(lx_signalfd, 0, I),
	[289] = LXE(lx_signalfd4, 0, I),
	[253] = LXE(lx_inotify_init, 0, I),
	[254] = LXE(lx_inotify_add_watch, O, I),
	[255] = LXE(lx_inotify_rm_watch, 0, I),
	/* files: sizes, the medium, modes, owners, times, names (lx_fd.c) */
	[76]  = LXE(lx_truncate, O, I),
	[77]  = LXE(lx_ftruncate, 0, I),
	[285] = LXE(lx_fallocate, 0, I),
	[162] = LXE(lx_sync, 0, I),
	[74]  = LXE(lx_fsync, 0, I),
	[75]  = LXE(lx_fdatasync, 0, I),
	[306] = LXE(lx_syncfs, 0, I),
	[90]  = LXE(lx_chmod, O, I),
	[91]  = LXE(lx_fchmod, 0, I),
	[268] = LXE(lx_fchmodat, O, I),
	[452] = LXE(lx_fchmodat2, O, I),
	[92]  = LXE(lx_chown, O, I),
	[93]  = LXE(lx_fchown, 0, I),
	[94]  = LXE(lx_lchown, O, I),
	[260] = LXE(lx_fchownat, O, I),
	[280] = LXE(lx_utimensat, O, I),
	[235] = LXE(lx_utimes, O, I),
	[132] = LXE(lx_utime, O, I),
	[261] = LXE(lx_futimesat, O, I),
	[332] = LXE(lx_statx, O, I),
	[137] = LXE(lx_statfs, O, I),
	[138] = LXE(lx_fstatfs, 0, I),
	[86]  = LXE(lx_link, O, I),
	[265] = LXE(lx_linkat, O, I),
	[88]  = LXE(lx_symlink, O, 0),
	[266] = LXE(lx_symlinkat, O, 0),
	[81]  = LXE(lx_fchdir, 0, I),
	[95]  = LXE(lx_umask, 0, 0),
	[40]  = LXE(lx_sendfile, 0, I),
	[326] = LXE(lx_copy_file_range, 0, I),
	[188] = LXE(lx_setxattr, O, I),		/* setxattr ... fremovexattr */
	[189] = LXE(lx_lsetxattr, O, I),
	[190] = LXE(lx_fsetxattr, 0, I),
	[191] = LXE(lx_getxattr, O, I),
	[192] = LXE(lx_lgetxattr, O, I),
	[193] = LXE(lx_fgetxattr, 0, I),
	[194] = LXE(lx_listxattr, O, I),
	[195] = LXE(lx_llistxattr, O, I),
	[196] = LXE(lx_flistxattr, 0, I),
	[197] = LXE(lx_removexattr, O, I),
	[198] = LXE(lx_lremovexattr, O, I),
	[199] = LXE(lx_fremovexattr, 0, I),
	[294] = LXE(lx_inotify_init1, 0, I),
	/* locks, FIFOs, shared mappings (lx_fd.c, lx_shm.c) */
	[73]  = LXE(lx_flock, 0, I),
	[133] = LXE(lx_mknod, O, I),
	[259] = LXE(lx_mknodat, O, I),
	[26]  = LXE(lx_msync, 0, I),
	[319] = LXE(lx_memfd_create, O, I),
	/* sockets (lx_sock.c) */
	[41]  = LXE(lx_socket, TS_SBX_NET, I),
	[42]  = LXE(lx_connect, 0, I),
	[43]  = LXE(lx_accept, 0, I),
	[44]  = LXE(lx_sendto, 0, I),
	[45]  = LXE(lx_recvfrom, 0, I),
	[46]  = LXE(lx_sendmsg, 0, I),
	[47]  = LXE(lx_recvmsg, 0, I),
	[48]  = LXE(lx_shutdown, 0, I),
	[49]  = LXE(lx_bind, 0, I),
	[50]  = LXE(lx_listen, 0, I),
	[51]  = LXE(lx_getsockname, 0, I),
	[52]  = LXE(lx_getpeername, 0, I),
	[53]  = LXE(lx_socketpair, 0, I),
	[54]  = LXE(lx_setsockopt, 0, I),
	[55]  = LXE(lx_getsockopt, 0, I),
	[288] = LXE(lx_accept4, 0, I),
};

EXPORT CONST INT knl_lx_nsysent = (INT)( sizeof(knl_lx_sysent) / sizeof(knl_lx_sysent[0]) );

/* The user stack pointer and the thread pointer (the FS base, as knl_set_tls keeps it) of a call */
EXPORT UD knl_lx_frame_sp( CONST T_EXCFRAME *f )	{ return f->rsp; }
EXPORT UD knl_lx_frame_tls( CONST T_EXCFRAME *f )	{ return knl_ctxtsk->tskctxb.fsbase; }

/* A frame that returns to a program's first instruction: every register 0 but the stack pointer, no FS base */
EXPORT void knl_lx_frame_start( T_EXCFRAME *f, UD pc, UD sp )
{
	f->rax = f->rbx = f->rcx = f->rdx = f->rsi = f->rdi = f->rbp = 0;
	f->r8 = f->r9 = f->r10 = f->r11 = f->r12 = f->r13 = f->r14 = f->r15 = 0;
	f->rip = pc;
	f->rsp = sp;
	f->rflags = 0x202;		/* IF, and the bit that is always 1 */
	(void)knl_set_tls(0);
}

/*
 * The frame set to start a TessronOS program (execve of a Linux process
 * into one): every register 0, at pc, with the stack pointer as a new
 * task of a process starts with it (cpu_task.h): 8 below a 16 byte
 * boundary, as a function is entered
 */
EXPORT void knl_lx_frame_native( T_EXCFRAME *f, UD pc, UD top )
{
	knl_lx_frame_start(f, pc, ( top & ~(UD)15 ) - 8);
}

/* AT_HWCAP of x86-64: CPUID leaf 1's EDX, as Linux gives it */
EXPORT UD knl_lx_hwcap( UD *p_hwcap2 )
{
	UW	a = 1, b, c, d;

	Asm("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
	*p_hwcap2 = 0;
	return (UD)d;
}

/* struct stat of x86-64 (asm/stat.h): 144 bytes */
EXPORT BINT knl_lx_stat_out( UD ustat, CONST LXSTAT *st )
{
	UB	b[144];

	knl_memset(b, 0, sizeof(b));
#define PUT(off, v, n)	do { UD v_ = (UD)(v); knl_memcpy(b + (off), &v_, (n)); } while ( 0 )
	PUT(0, st->dev, 8);
	PUT(8, st->ino, 8);
	PUT(16, st->nlink, 8);
	PUT(24, st->mode, 4);
	PUT(28, st->uid, 4);
	PUT(32, st->gid, 4);
	PUT(40, st->rdev, 8);
	PUT(48, st->size, 8);
	PUT(56, st->blksize, 8);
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
 * Linux's struct rt_sigframe of x86-64: the return address
 * (sa_restorer), the ucontext -- uc_flags, uc_link, uc_stack, the
 * sigcontext (r8-r15, rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip,
 * eflags, cs/gs/fs/ss, err, trapno, oldmask, cr2, fpstate, 8 reserved),
 * uc_sigmask -- and the siginfo. The FXSAVE image of the x87 and SSE
 * registers lies above it, 64-aligned, fpstate pointing to it.
 */
#define SF_UC		8
#define UC_STACK	16
#define UC_MCTX		40
#define UC_SIGMASK	296
#define SF_INFO		312
#define SF_SIZE		440
#define MC_RSP		( 15 * 8 )
#define MC_RIP		( 16 * 8 )
#define MC_EFLAGS	( 17 * 8 )
#define MC_CS		144
#define MC_SS		150
#define MC_FPSTATE	184
#define UC_READ		( UC_SIGMASK + 8 )
#define RED_ZONE	128

/* The sigcontext's slot (8 bytes each) of each register of the frame, rax to r15 */
LOCAL CONST UB mc_of[15] = { 13, 11, 14, 12, 9, 8, 10, 0, 1, 2, 3, 4, 5, 6, 7 };

/*
 * The frame of a handler below top (below the red zone when it is the
 * task's own stack), and the call's frame turned to the handler: rdi
 * the signal, rsi the siginfo, rdx the ucontext, rax 0, the stack
 * pointer at the return address, 8 below a multiple of 16. ret is what
 * the call answered, rax in the ucontext. FALSE when the stack has no
 * room.
 */
EXPORT BOOL knl_lx_sig_frame( T_EXCFRAME *f, BINT ret, INT sig, CONST LXSIGACT *a, CONST UB *info,
			      UD oldmask, UD top, CONST UD ss[3], UBINT *p_v )
{
	UD	*fr = (UD *)f, sp, fpa, base;
	UB	*b, *uc, *mc;
	T_TSFLT	*c;
	INT	i;
	BOOL	ok;

	sp = ( top == fr[FR_SP] ) ? top - RED_ZONE : top;
	fpa = ( sp - 512 ) & ~(UD)63;
	base = ( ( fpa - SF_SIZE ) & ~(UD)15 ) - 8;
	if ( base >= top || !knl_lx_uok(base, top - base, TRUE) ) {
		return FALSE;
	}
	b = (UB *)Kmalloc(SF_SIZE + sizeof(T_TSFLT) + 16);
	if ( b == NULL ) {
		return FALSE;
	}
	knl_memset(b, 0, SF_SIZE);
	c = (T_TSFLT *)( ( (UBINT)b + SF_SIZE + 15 ) & ~(UBINT)15 );
	knl_uflt_save_fp(c);

	*(UD *)( b + 0 ) = a->restorer;
	uc = b + SF_UC;
	*(UD *)( uc + UC_STACK ) = ss[0];
	*(INT *)( uc + UC_STACK + 8 ) = (INT)ss[1];
	*(UD *)( uc + UC_STACK + 16 ) = ss[2];
	mc = uc + UC_MCTX;
	for ( i = FR_RAX; i <= FR_R15; i++ ) {
		*(UD *)( mc + mc_of[i] * 8 ) = fr[i];
	}
	*(UD *)( mc + mc_of[FR_RAX] * 8 ) = (UD)ret;
	*(UD *)( mc + MC_RSP ) = fr[FR_SP];
	*(UD *)( mc + MC_RIP ) = fr[FR_RIP];
	*(UD *)( mc + MC_EFLAGS ) = fr[FR_RFLAGS];
	*(UH *)( mc + MC_CS ) = (UH)fr[FR_CS];
	*(UH *)( mc + MC_SS ) = (UH)fr[FR_SS];
	*(UD *)( mc + MC_FPSTATE ) = fpa;
	*(UD *)( uc + UC_SIGMASK ) = oldmask;
	knl_memcpy(b + SF_INFO, info, LX_SIGINFO_SIZE);
	ok = knl_lx_cpout(base, b, SF_SIZE) && knl_lx_cpout(fpa, c->vregs, 512);
	Kfree(b);
	if ( !ok ) {
		return FALSE;
	}
	fr[FR_RDI] = (UD)sig;
	fr[FR_RSI] = base + SF_INFO;
	fr[FR_RDX] = base + SF_UC;
	fr[FR_RAX] = 0;
	fr[FR_SP] = base;
	fr[FR_RIP] = a->handler;
	fr[FR_RFLAGS] &= ~(UD)( RFL_DF | RFL_TF );
	*p_v = 0;				/* rax, as the call returns */
	return TRUE;
}

/*
 * rt_sigreturn: the frame 8 below the stack pointer (sa_restorer's ret
 * took the return address) back into the call's frame -- every general
 * register, the arithmetic flags, the x87 and SSE registers -- and its
 * uc_sigmask. The way out of the call (vector.S) goes by IRET when rcx
 * and r11 are not what SYSRET would make them. FALSE when it is not a
 * frame to go back by.
 */
EXPORT BOOL knl_lx_sig_restore( T_EXCFRAME *f, UD *p_mask, BINT *p_ret, UD ss[3] )
{
	UD	*fr = (UD *)f, base = fr[FR_SP] - 8, fpa;
	UB	*b, *mc;
	T_TSFLT	*c;
	INT	i;
	BOOL	ok = FALSE;

	b = (UB *)Kmalloc(UC_READ + sizeof(T_TSFLT) + 16);
	if ( b == NULL ) {
		return FALSE;
	}
	c = (T_TSFLT *)( ( (UBINT)b + UC_READ + 15 ) & ~(UBINT)15 );
	if ( knl_lx_cpin(b, base + SF_UC, UC_READ) ) {
		mc = b + UC_MCTX;
		fpa = *(UD *)( mc + MC_FPSTATE );
		ok = ( fpa == 0 ) || knl_lx_cpin(c->vregs, fpa, 512);
		if ( ok ) {
			for ( i = FR_RAX; i <= FR_R15; i++ ) {
				fr[i] = *(UD *)( mc + mc_of[i] * 8 );
			}
			fr[FR_SP] = *(UD *)( mc + MC_RSP );
			fr[FR_RIP] = *(UD *)( mc + MC_RIP );
			fr[FR_RFLAGS] = ( fr[FR_RFLAGS] & ~(UD)( RFL_ARITH | RFL_DF ) )
				      | ( *(UD *)( mc + MC_EFLAGS ) & ( RFL_ARITH | RFL_DF ) );
			if ( fpa != 0 ) {
				CONST UB *img = (CONST UB *)c->vregs;

				c->fpsr = *(CONST UW *)( img + 24 );
				c->fpcr = (UD)*(CONST UH *)( img + 0 ) | ( (UD)*(CONST UH *)( img + 2 ) << 16 );
				knl_uflt_load_fp(c);
			}
			*p_mask = *(UD *)( b + UC_SIGMASK );
			*p_ret = (BINT)fr[FR_RAX];
			ss[0] = *(UD *)( b + UC_STACK );
			ss[1] = (UD)*(UW *)( b + UC_STACK + 8 );
			ss[2] = *(UD *)( b + UC_STACK + 16 );
		}
	}
	Kfree(b);
	return ok;
}

/* rax: the value of a call */
EXPORT UBINT knl_lx_frame_ret( CONST T_EXCFRAME *f )
{
	return ( (CONST UD *)f )[FR_RAX];
}

EXPORT void knl_lx_frame_set_ret( T_EXCFRAME *f, UBINT v )
{
	( (UD *)f )[FR_RAX] = v;
}

/*
 * The signal of a fault (design 5.10.10), by the vector (esr's upper
 * half) and the error code: #PF SIGSEGV (SEGV_MAPERR when the page was
 * not there, SEGV_ACCERR otherwise, si_addr CR2), #GP SIGSEGV
 * (SI_KERNEL), #UD SIGILL (ILL_ILLOPN), #DE SIGFPE (FPE_INTDIV), #MF
 * and #XM SIGFPE, #BP and #DB SIGTRAP, #AC, #NP and #SS SIGBUS
 */
EXPORT void knl_lx_fault_sig( CONST T_EXCFRAME *f, UD esr, UD far, INT *p_sig, INT *p_code, UD *p_addr )
{
	UW	vec = (UW)( esr >> 32 ), err = (UW)esr;
	UD	rip = ( (CONST UD *)f )[FR_RIP];

	*p_addr = rip;
	*p_code = 0x80;				/* SI_KERNEL */
	switch ( vec ) {
	  case 14:
		*p_sig = 11;
		*p_code = ( ( err & 1 ) == 0 ) ? 1 : 2;	/* SEGV_MAPERR, SEGV_ACCERR */
		*p_addr = far;
		break;
	  case 6:
		*p_sig = 4;
		*p_code = 2;			/* ILL_ILLOPN */
		break;
	  case 0:
		*p_sig = 8;
		*p_code = 1;			/* FPE_INTDIV */
		break;
	  case 16:
	  case 19:
		*p_sig = 8;
		*p_code = 0;
		break;
	  case 1:
	  case 3:
		*p_sig = 5;
		break;
	  case 11:
	  case 12:
	  case 17:
		*p_sig = 7;
		*p_code = ( vec == 17 ) ? 1 : 0x80;	/* BUS_ADRALN */
		break;
	  default:
		*p_sig = 11;			/* #GP and the rest */
		*p_addr = 0;
		break;
	}
}

#ifdef LX_TRACE
EXPORT UD knl_lx_frame_pc( CONST T_EXCFRAME *f )	{ return ( (CONST UD *)f )[FR_RIP]; }

/* Which arguments of call nr are paths, a bit for each (make LXTRACE) */
EXPORT UINT knl_lx_trace_paths( UD nr )
{
	switch ( nr ) {
	  case 2: case 4: case 6: case 21: case 59: case 80: case 83: case 84: case 87: case 89:
		return 0x1;				/* open stat lstat access execve chdir mkdir rmdir unlink readlink */
	  case 82: case 86: case 88:
		return 0x3;				/* rename link symlink */
	  case 257: case 258: case 262: case 263: case 267: case 269: case 332: case 280:
		return 0x2;				/* openat mkdirat newfstatat unlinkat readlinkat faccessat statx utimensat */
	  case 264: case 265: case 316:
		return 0xA;				/* renameat linkat renameat2 */
	  case 266:
		return 0x5;				/* symlinkat */
	  default:
		return 0;
	}
}
#endif

/* The call made again as the frame returns: back to the syscall instruction, rax its number */
EXPORT UBINT knl_lx_frame_restart( T_EXCFRAME *f )
{
	UD	*fr = (UD *)f;

	fr[FR_RIP] -= 2;
	return fr[FR_RAX];
}

LOCAL void ci_cpuid( UW leaf, UW sub, UW r[4] )
{
	Asm("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}

/*
 * The lines of /proc/cpuinfo that tell the processor, after its number,
 * as Linux's x86 writes them: the vendor, family, model and stepping of
 * CPUID, and a part of the flags by Linux's names. The processors are
 * taken to be alike: those of the processor that reads it.
 */
EXPORT INT knl_lx_cpuinfo( UB *t, INT n, INT max )
{
	static CONST struct { UB reg, bit; CONST char *name; } fl[] = {
		{ 3, 0, "fpu" }, { 3, 4, "tsc" }, { 3, 5, "msr" }, { 3, 6, "pae" }, { 3, 8, "cx8" },
		{ 3, 9, "apic" }, { 3, 11, "sep" }, { 3, 15, "cmov" }, { 3, 16, "pat" }, { 3, 19, "clflush" },
		{ 3, 23, "mmx" }, { 3, 24, "fxsr" }, { 3, 25, "sse" }, { 3, 26, "sse2" }, { 3, 28, "ht" },
		{ 2, 0, "pni" }, { 2, 1, "pclmulqdq" }, { 2, 9, "ssse3" }, { 2, 12, "fma" }, { 2, 13, "cx16" },
		{ 2, 19, "sse4_1" }, { 2, 20, "sse4_2" }, { 2, 22, "movbe" }, { 2, 23, "popcnt" },
		{ 2, 25, "aes" }, { 2, 26, "xsave" }, { 2, 28, "avx" }, { 2, 29, "f16c" }, { 2, 30, "rdrand" },
	};
	UW	r[4], v[4], fam, mod;
	char	vendor[13];
	INT	i;

	ci_cpuid(0, 0, v);
	knl_memcpy(vendor + 0, &v[1], 4);
	knl_memcpy(vendor + 4, &v[3], 4);
	knl_memcpy(vendor + 8, &v[2], 4);
	vendor[12] = 0;
	ci_cpuid(1, 0, r);
	fam = ( r[0] >> 8 ) & 0xf;
	mod = ( r[0] >> 4 ) & 0xf;
	if ( fam == 0xf ) fam += ( r[0] >> 20 ) & 0xff;
	if ( fam == 6 || fam >= 0xf ) mod += ( ( r[0] >> 16 ) & 0xf ) << 4;
	n = knl_oj_put(t, n, max, "vendor_id\t: ");
	n = knl_oj_put(t, n, max, vendor);
	n = knl_oj_put(t, n, max, "\ncpu family\t: ");
	n = knl_oj_put_num(t, n, max, (D)fam);
	n = knl_oj_put(t, n, max, "\nmodel\t\t: ");
	n = knl_oj_put_num(t, n, max, (D)mod);
	n = knl_oj_put(t, n, max, "\nstepping\t: ");
	n = knl_oj_put_num(t, n, max, (D)( r[0] & 0xf ));
	n = knl_oj_put(t, n, max, "\nflags\t\t:");
	for ( i = 0; i < (INT)( sizeof(fl) / sizeof(fl[0]) ); i++ ) {
		if ( ( r[fl[i].reg] & ( 1U << fl[i].bit ) ) == 0 ) continue;
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put(t, n, max, fl[i].name);
	}
	ci_cpuid(0x80000001, 0, v);
	if ( v[3] & ( 1U << 11 ) ) n = knl_oj_put(t, n, max, " syscall");
	if ( v[3] & ( 1U << 20 ) ) n = knl_oj_put(t, n, max, " nx");
	if ( v[3] & ( 1U << 29 ) ) n = knl_oj_put(t, n, max, " lm");
	return knl_oj_put(t, n, max, "\n");
}
