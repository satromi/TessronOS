/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lxtest.c
 *	A Linux program for the tests of the Linux system calls (ktest_lx):
 *	static, without a C library, every call made by its Linux number
 *	with the instruction of the architecture. The first word says what
 *	it does; it writes what it found to its 1 and ends with 0, or with
 *	the number of the check that failed.
 *
 *	  hello            "hello lx"
 *	  args W...        "argc N", then "arg W" for each word, "envc N"
 *	  auxv             the auxiliary vector as the C library reads it
 *	  mem              anonymous mappings: map, touch, protect, unmap
 *	  time             the clocks and a sleep
 *	  file PATH        open, read, fstat, lseek, close of a file
 *	  dir PATH         getdents64 of a directory
 *	  fmap PATH        a file mapped privately: its bytes, written to, unmapped
 *	  uname            sysname and machine
 *	  tls              the thread pointer
 *	  exit N           exit_group(N)
 *	  spawn PATH W...  PATH run as posix_spawn runs it: clone(CLONE_VM | CLONE_VFORK)
 *	                   on a stack of its own, execve, its errno back through a pipe
 *	                   with FD_CLOEXEC, then wait4; "spawn ok status S" or
 *	                   "spawn errno E status S"
 *	  pipespawn PATH W... spawned so with its output on a socketpair; its end
 *	                   through a pidfd in epoll, its output read as it comes
 *	  chldwait PATH W... spawned so; its end awaited by another thread through a
 *	                   handler of SIGCHLD, wait4 WNOHANG and poll of an eventfd
 *	  fork             fork: the child's writes to memory (data, stack, a mapping)
 *	                   are its own; its exit code through wait4; a read into pages
 *	                   made and copied by the call after fork; "fork ok"
 *	  forkexec PATH W... fork, the child's execve in its own number, wait4;
 *	                   "forkexec status S"
 *	  sig              handlers: siginfo, the mask, registers back from the
 *	                   ucontext, pending, a Linux-only number, the alternate
 *	                   stack, SIG_IGN, SA_RESETHAND, tkill; "sig ok"
 *	  sigrestart       a read broken into by a handler: SA_RESTART and EINTR; "restart ok"
 *	  sigsuspend       rt_sigsuspend; "suspend ok"
 *	  stopcont         a child stopped, continued, ended by signals, wait4 and
 *	                   SIGCHLD; "stopcont ok"
 *	  sfd              a signal read through a signalfd; "sfd ok"
 *	  ino              inotify of /tmp and of an object in it; "ino ok"
 *	  files            the calls on files besides reading and writing, in a box of
 *	                   /tmp opened as a directory; "files ok"
 *	  procfd           a tree made and walked through /proc/self/fd/N/name and
 *	                   the calls that take a path through it; "procfd ok"
 *	  fdclose          the descriptors counted by reading /proc/self/fd and
 *	                   closed, as a program closes all it does not keep before
 *	                   exec: none left open; "fdclose ok N"
 *	  pclose PATH      threads writing lines to one file, opening and closing it
 *	                   for each, while another chmods it; "pclose ok"
 *	  prw DIR          threads on one descriptor at once: pread, pwrite, preadv,
 *	                   pwritev at offsets of their own, read of it shared,
 *	                   O_APPEND writes; pread, lseek and fallocate of a pipe ESPIPE; "prw ok"
 *	  uid DIR          after a byte read from 0 (the test gives the process a
 *	                   user's credentials first): getuid, geteuid, getresuid
 *	                   agree, getgroups holds getgid, DIR made with mkdirat shows that
 *	                   number as its st_uid (lstat) and getgid as st_gid,
 *	                   access lets it be written; "uid N gid G", "uid ok"
 *	  prio PID         after a byte read from 0 (the test gives the process a
 *	                   user's credentials first): getpriority and setpriority of
 *	                   itself, its group and its user, raised but not lowered
 *	                   again (EACCES), process PID of another user not there for
 *	                   it (ESRCH), and syslog refused (EPERM); "prio ok"
 *	  pipeino          a pipe's number: fstat's st_ino of both ends, readlink of
 *	                   /proc/self/fd/N and /proc/<pid>/fd/M of a copy all
 *	                   "pipe:[ino]", another pipe another; "pipeino ok"
 *	  epfile           epoll's items as open files: a child's close, a dup, the
 *	                   last close; "epfile ok"
 *	  ttyin [SECS]     keys read as a full-screen program of Bun reads them: the
 *	                   terminal raw, opened again by its name without waiting,
 *	                   read through epoll; each read "ttyin got HEX"; at s a
 *	                   child started that closes its 0; "ttyin ok" at q
 *	  imgcode          what Bun does to run the code of its image elsewhere:
 *	                   AT_EXECFN and /proc/self/exe open the program's file,
 *	                   personality asked and set, and mremap keeps what the
 *	                   pages allow (code of the image and of a mapping moved
 *	                   and run, a stretch without access moved); "imgcode ok"
 *	  lock DIR SELF    fcntl's record locks between processes (a conflict, F_GETLK,
 *	                   a child's own, gone at its end and at any close of the
 *	                   file), F_SETLKW's wait, EINTR, EDEADLK, F_OFD_SETLK and
 *	                   flock; then execve of SELF (this program) into lockexec,
 *	                   which finds them kept;
 *	                   "lock ok"
 *	  fifo DIR         a FIFO made by mknodat and opened as Linux opens one
 *	                   (ENXIO, O_NONBLOCK, the wait for the other end); "fifo ok"
 *	  shm DIR          MAP_SHARED of a file and of no file between processes,
 *	                   msync and munmap to the file, a write seen, a futex
 *	                   woken across them; "shm ok"
 *	  devshm           a file of /dev/shm and memfd_create mapped by two
 *	                   processes; "devshm ok"
 */

typedef unsigned long	ul;
typedef long		sl;

#if defined(__aarch64__)
#define NR_getcwd		17
#define NR_openat		56
#define NR_close		57
#define NR_getdents64		61
#define NR_lseek		62
#define NR_read			63
#define NR_write		64
#define NR_fstat		80
#define NR_exit_group		94
#define NR_nanosleep		101
#define NR_clock_gettime	113
#define NR_uname		160
#define NR_getrusage		165
#define NR_getpid		172
#define NR_munmap		215
#define NR_mmap			222
#define NR_mprotect		226
#define NR_getrandom		278
#define NR_pipe2		59
#define NR_exit			93
#define NR_execve		221
#define NR_wait4		260
#define NR_clone		220
#define ST_SIZE			48

static sl sc6( sl n, sl a, sl b, sl c, sl d, sl e, sl f )
{
	register sl x8 __asm__("x8") = n;
	register sl x0 __asm__("x0") = a;
	register sl x1 __asm__("x1") = b;
	register sl x2 __asm__("x2") = c;
	register sl x3 __asm__("x3") = d;
	register sl x4 __asm__("x4") = e;
	register sl x5 __asm__("x5") = f;

	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
}

__asm__(
	".text\n"
	".global _start\n"
	"_start:\n"
	"	mov x29, #0\n"
	"	mov x30, #0\n"
	"	mov x0, sp\n"
	"	and sp, x0, #~15\n"
	"	bl lx_main\n"
	"	b .\n");

/*
 * lxclone(flags, stack, fn, arg): clone with the child on stack calling
 * fn(arg, x19) and then exit with what it returns. x19 is set to a mark
 * before the call: the child must find it, as the kernel keeps it.
 */
__asm__(
	".text\n"
	".global lxclone\n"
	"lxclone:\n"
	"	stp x19, x20, [sp, #-16]!\n"
	"	movz x19, #0x1234\n"
	"	movk x19, #0x5678, lsl #16\n"
	"	and x1, x1, #-16\n"
	"	stp x2, x3, [x1, #-16]!\n"
	"	mov x8, #220\n"
	"	mov x2, #0\n"
	"	mov x3, #0\n"
	"	mov x4, #0\n"
	"	svc #0\n"
	"	cbz x0, 1f\n"
	"	ldp x19, x20, [sp], #16\n"
	"	ret\n"
	"1:	ldp x9, x0, [sp], #16\n"
	"	mov x1, x19\n"
	"	blr x9\n"
	"	mov x8, #93\n"
	"	svc #0\n"
	"	b .\n");

#elif defined(__x86_64__)
#define NR_read			0
#define NR_write		1
#define NR_close		3
#define NR_fstat		5
#define NR_lseek		8
#define NR_mmap			9
#define NR_mprotect		10
#define NR_munmap		11
#define NR_nanosleep		35
#define NR_getpid		39
#define NR_uname		63
#define NR_getrusage		98
#define NR_getcwd		79
#define NR_arch_prctl		158
#define NR_getdents64		217
#define NR_clock_gettime	228
#define NR_exit_group		231
#define NR_openat		257
#define NR_getrandom		318
#define NR_pipe2		293
#define NR_exit			60
#define NR_execve		59
#define NR_wait4		61
#define NR_fork			57
#define ST_SIZE			48

static sl sc6( sl n, sl a, sl b, sl c, sl d, sl e, sl f )
{
	register sl r10 __asm__("r10") = d;
	register sl r8 __asm__("r8") = e;
	register sl r9 __asm__("r9") = f;
	sl ret;

	__asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
			 : "rcx", "r11", "memory");
	return ret;
}

__asm__(
	".text\n"
	".global _start\n"
	"_start:\n"
	"	xor %ebp, %ebp\n"
	"	mov %rsp, %rdi\n"
	"	and $-16, %rsp\n"
	"	call lx_main\n"
	"	hlt\n");

/* lxclone(flags, stack, fn, arg): as on arm64, the mark in rbx */
__asm__(
	".text\n"
	".global lxclone\n"
	"lxclone:\n"
	"	push %rbx\n"
	"	mov $0x56781234, %ebx\n"
	"	and $-16, %rsi\n"
	"	sub $16, %rsi\n"
	"	mov %rdx, (%rsi)\n"
	"	mov %rcx, 8(%rsi)\n"
	"	xor %edx, %edx\n"
	"	xor %r10d, %r10d\n"
	"	xor %r8d, %r8d\n"
	"	mov $56, %eax\n"
	"	syscall\n"
	"	test %eax, %eax\n"
	"	jnz 1f\n"
	"	xor %ebp, %ebp\n"
	"	pop %r9\n"
	"	pop %rdi\n"
	"	mov %rbx, %rsi\n"
	"	call *%r9\n"
	"	mov %eax, %edi\n"
	"	mov $60, %eax\n"
	"	syscall\n"
	"	hlt\n"
	"1:	pop %rbx\n"
	"	ret\n");
#else
#error "lxtest: an architecture of Linux this test knows"
#endif

#define sc1(n, a)		sc6(n, (sl)(a), 0, 0, 0, 0, 0)
#define sc2(n, a, b)		sc6(n, (sl)(a), (sl)(b), 0, 0, 0, 0)
#define sc3(n, a, b, c)		sc6(n, (sl)(a), (sl)(b), (sl)(c), 0, 0, 0)
#define sc4(n, a, b, c, d)	sc6(n, (sl)(a), (sl)(b), (sl)(c), (sl)(d), 0, 0)

#define AT_FDCWD	(-100)
#define O_RDONLY	0
#define PROT_READ	1
#define PROT_WRITE	2
#define MAP_PRIVATE	0x02
#define MAP_ANONYMOUS	0x20
#define CLOCK_REALTIME	0
#define CLOCK_MONOTONIC	1
#define SEEK_SET	0
#define SEEK_END	2
#define O_CLOEXEC	0x80000
#define CLONE_VM	0x100
#define CLONE_VFORK	0x4000
#define SIGCHLD		17
#define CLONE_MARK	0x56781234UL

extern sl lxclone( sl flags, void *stack, sl (*fn)( void *, ul ), void *arg );

#define AT_NULL		0
#define AT_PHDR		3
#define AT_PHNUM	5
#define AT_PAGESZ	6
#define AT_ENTRY	9
#define AT_RANDOM	25
#define AT_EXECFN	31

struct ts { sl sec; sl nsec; };

static ul slen( const char *s )
{
	ul n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

static int seq( const char *a, const char *b )
{
	while ( *a != 0 && *a == *b ) { a++; b++; }
	return *a == *b;
}

static void out( const char *s )
{
	sc3(NR_write, 1, s, slen(s));
}

static void outn( sl v )
{
	char b[24];
	int i = 23, neg = v < 0;
	ul u = neg ? (ul)-v : (ul)v;

	b[i] = 0;
	do { b[--i] = (char)( '0' + u % 10 ); u /= 10; } while ( u != 0 );
	if ( neg ) b[--i] = '-';
	out(b + i);
}

static sl num( const char *s )
{
	sl v = 0;

	while ( *s >= '0' && *s <= '9' ) v = v * 10 + ( *s++ - '0' );
	return v;
}

static __attribute__((noreturn)) void quit( sl code )
{
	sc1(NR_exit_group, code);
	for ( ;; ) ;
}

#define CHECK(n, c)	do { if ( !( c ) ) { out("fail " #n "\n"); quit(n); } } while ( 0 )

static void t_auxv( sl *sp )
{
	sl argc = sp[0];
	char **envp = (char **)( sp + 1 + argc + 1 );
	ul *av, pagesz = 0, phdr = 0, phnum = 0, entry = 0, rnd = 0, execfn = 0;
	int i;

	while ( *envp != 0 ) envp++;
	for ( av = (ul *)( envp + 1 ); av[0] != AT_NULL; av += 2 ) {
		switch ( av[0] ) {
		  case AT_PAGESZ:	pagesz = av[1]; break;
		  case AT_PHDR:		phdr = av[1]; break;
		  case AT_PHNUM:	phnum = av[1]; break;
		  case AT_ENTRY:	entry = av[1]; break;
		  case AT_RANDOM:	rnd = av[1]; break;
		  case AT_EXECFN:	execfn = av[1]; break;
		}
	}
	CHECK(10, pagesz == 4096);
	CHECK(11, phnum > 0);
	/* the headers are where AT_PHDR says only when a segment loads them; this program's do not */
	CHECK(12, phdr == 0 || *(const unsigned int *)phdr == 6 || *(const unsigned int *)phdr == 1);
	CHECK(13, entry != 0);
	CHECK(14, rnd != 0 && ( rnd & 15 ) == 0);
	for ( i = 0; i < 16 && ((const unsigned char *)rnd)[i] == 0; i++ ) ;
	CHECK(15, i < 16);
	CHECK(16, execfn != 0);
	out("auxv ok\n");
}

static void t_mem( void )
{
	ul len = 1024 * 1024, i;
	unsigned char *p;
	sl r;

	r = sc6(NR_mmap, 0, (sl)len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(20, r > 0 && ( r & 4095 ) == 0);
	p = (unsigned char *)r;
	CHECK(21, p[0] == 0 && p[len - 1] == 0);
	for ( i = 0; i < len; i += 4096 ) p[i] = (unsigned char)( i >> 12 );
	for ( i = 0; i < len; i += 4096 ) CHECK(22, p[i] == (unsigned char)( i >> 12 ));
	CHECK(23, sc3(NR_mprotect, p, 4096, PROT_READ) == 0);
	CHECK(24, p[4096] == 1);
	CHECK(25, sc2(NR_munmap, p, len) == 0);
	r = sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, 5, 0);
	CHECK(26, r > 0);		/* the descriptor of an anonymous mapping is ignored */
	CHECK(27, sc2(NR_munmap, r, 4096) == 0);
	out("mem ok\n");
}

/*
 * minaddr: /proc/sys/vm/mmap_min_addr read as Bun reads it (a read of
 * more than it holds, then a step back by lseek), a regular file of
 * mode 0644 in a directory; nothing is mapped below the address it
 * says: a fixed mapping or move there is EPERM as on Linux, and one
 * placed by the kernel lies above it; "minaddr ok <address>"
 */
#define SEEK_CUR_C		1
#define MAP_FIXED_C		0x10
#define MAP_FIXED_NOREPLACE_C	0x100000
#define MREMAP_MAYMOVE_C	1
#define MREMAP_FIXED_C		2
#if defined(__aarch64__)
#define NR_mremap_C		216
#define NR_newfstatat_C		79
#define ST_MODE_C		16
#define ST_SIZE_C		48
#else
#define NR_mremap_C		25
#define NR_newfstatat_C		262
#define ST_MODE_C		24
#define ST_SIZE_C		48
#endif

static void t_minaddr( void )
{
	static unsigned char st[256];
	char b[1024];
	sl fd, n, r, p;
	ul min = 0;
	int i;

	fd = sc4(NR_openat, AT_FDCWD, "/proc/sys/vm/mmap_min_addr", O_RDONLY, 0);
	CHECK(890, fd >= 0);
	n = sc3(NR_read, fd, b, sizeof(b));
	CHECK(891, n == 6);
	b[n] = 0;
	CHECK(891, seq(b, "65536\n"));
	for ( i = 0; i < 5; i++ ) min = min * 10 + (ul)( b[i] - '0' );
	CHECK(892, sc3(NR_lseek, fd, -1, SEEK_CUR_C) == 5);
	CHECK(893, sc3(NR_read, fd, b, sizeof(b)) == 1 && b[0] == '\n');
	CHECK(894, sc3(NR_read, fd, b, sizeof(b)) == 0);
	CHECK(895, sc2(NR_fstat, fd, st) == 0 && *(unsigned *)( st + ST_MODE_C ) == 0100644);
	sc1(NR_close, fd);
	CHECK(896, sc4(NR_newfstatat_C, AT_FDCWD, "/proc/sys/vm", st, 0) == 0
		   && ( *(unsigned *)( st + ST_MODE_C ) & 0170000 ) == 0040000);
	CHECK(897, sc4(NR_openat, AT_FDCWD, "/proc/sys/vm/no-such", O_RDONLY, 0) == -2);

	/* below it: refused when fixed, placed above it when only asked for */
	CHECK(898, sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_C, -1, 0) == -1);
	CHECK(899, sc6(NR_mmap, min - 4096, 4096, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE_C, -1, 0) == -1);
	r = sc6(NR_mmap, 4096, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(900, r > 0 && (ul)r >= min);
	p = sc6(NR_mremap_C, r, 4096, 4096, MREMAP_MAYMOVE_C | MREMAP_FIXED_C, 8192, 0);
	CHECK(901, p == -1);
	CHECK(902, sc2(NR_munmap, r, 4096) == 0);
	out("minaddr ok ");
	outn((sl)min);
	out("\n");
}

/*
 * imgcode: what Bun 1.4.6 does to run the code of its image at a random
 * address (JSC's AOT image loading): the program's file opened by
 * /proc/self/exe and by AT_EXECFN, the same file; personality(0xffffffff)
 * asked; the code moved with mremap -- MREMAP_DONTUNMAP away from the
 * image, then MREMAP_FIXED onto a reservation without access -- and run
 * there, as code of a mapping moved so is run
 */
#define PROT_EXEC_C		4
#define MAP_NORESERVE_C		0x4000
#define MREMAP_DONTUNMAP_C	4
#if defined(__aarch64__)
#define NR_personality_C	92
#else
#define NR_personality_C	135
#endif

/* A leaf that answers 42 and refers to nothing: it runs wherever it is copied */
__attribute__((noinline, aligned(64))) static sl ret42( void )
{
	return 42;
}

/* The instructions of "answer 42, return", for a mapping */
static void put_ret42( unsigned char *p )
{
#if defined(__aarch64__)
	static const unsigned int code[2] = { 0xd2800540, 0xd65f03c0 };	/* mov x0, #42; ret */
#else
	static const unsigned char code[8] = { 0x48, 0xc7, 0xc0, 0x2a, 0, 0, 0, 0xc3 };	/* mov rax, 42; ret */
#endif
	const unsigned char *c = (const unsigned char *)code;
	ul i;

	for ( i = 0; i < sizeof(code); i++ ) p[i] = c[i];
}

static void t_imgcode( sl *sp )
{
	static unsigned char st[256];
	sl argc = sp[0];
	char **envp = (char **)( sp + 1 + argc + 1 );
	const char *execfn = 0;
	unsigned char b[4];
	ul *av, pg, size;
	sl fd, r, q, t;
	sl (*fn)( void );

	while ( *envp != 0 ) envp++;
	for ( av = (ul *)( envp + 1 ); av[0] != AT_NULL; av += 2 ) {
		if ( av[0] == AT_EXECFN ) execfn = (const char *)av[1];
	}
	/* the file the program was started from, by both ways, even when argv[0] is not a path */
	CHECK(920, execfn != 0);
	fd = sc4(NR_openat, AT_FDCWD, execfn, O_RDONLY, 0);
	CHECK(921, fd >= 0 && sc3(NR_read, fd, b, 4) == 4 && b[0] == 0x7f && b[1] == 'E' && b[2] == 'L' && b[3] == 'F');
	CHECK(921, sc2(NR_fstat, fd, st) == 0);
	size = *(ul *)( st + ST_SIZE_C );
	sc1(NR_close, fd);
	fd = sc4(NR_openat, AT_FDCWD, "/proc/self/exe", O_RDONLY | O_CLOEXEC, 0);
	CHECK(922, fd >= 0 && sc3(NR_read, fd, b, 4) == 4 && b[0] == 0x7f && b[1] == 'E');
	CHECK(923, sc2(NR_fstat, fd, st) == 0 && *(ul *)( st + ST_SIZE_C ) == size);
	sc1(NR_close, fd);
	CHECK(924, sc4(NR_newfstatat_C, AT_FDCWD, "/proc/self/exe", st, 0) == 0 && *(ul *)( st + ST_SIZE_C ) == size);

	/* the execution domain: Linux's, and what is set is answered back */
	CHECK(925, sc1(NR_personality_C, 0xffffffffUL) == 0);
	CHECK(926, sc1(NR_personality_C, 0x0040000) == 0);	/* ADDR_NO_RANDOMIZE */
	CHECK(926, sc1(NR_personality_C, 0xffffffffUL) == 0x0040000);
	CHECK(926, sc1(NR_personality_C, 0) == 0x0040000);

	/* code of a mapping, moved onto a reservation without access, run there */
	r = sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(927, r > 0);
	put_ret42((unsigned char *)r);
	CHECK(927, sc3(NR_mprotect, r, 4096, PROT_READ | PROT_EXEC_C) == 0);
	t = sc6(NR_mmap, 0, 8192, 0, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE_C, -1, 0);
	CHECK(928, t > 0);
	q = sc6(NR_mremap_C, r, 4096, 4096, MREMAP_MAYMOVE_C | MREMAP_FIXED_C, t + 4096, 0);
	CHECK(929, q == t + 4096);
	fn = (sl (*)( void ))q;
	CHECK(930, fn() == 42);
	CHECK(930, sc2(NR_munmap, t, 8192) == 0);

	/* code of the image, moved as Bun moves it: left where it was, and run at both places */
	pg = (ul)ret42 & ~4095UL;
	q = sc6(NR_mremap_C, pg, 4096, 4096, MREMAP_MAYMOVE_C | MREMAP_DONTUNMAP_C, 0, 0);
	CHECK(931, q > 0 && ( q & 4095 ) == 0);
	t = sc6(NR_mmap, 0, 4096, 0, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE_C, -1, 0);
	CHECK(932, t > 0);
	r = sc6(NR_mremap_C, q, 4096, 4096, MREMAP_MAYMOVE_C | MREMAP_FIXED_C, t, 0);
	CHECK(933, r == t);
	fn = (sl (*)( void ))( t + ( (ul)ret42 & 4095 ) );
	CHECK(934, fn() == 42);
	CHECK(935, ret42() == 42);
	CHECK(935, sc2(NR_munmap, t, 4096) == 0);

	/* a stretch without access moves and grows as any other */
	r = sc6(NR_mmap, 0, 65536, 0, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE_C, -1, 0);
	CHECK(936, r > 0);
	q = sc6(NR_mremap_C, r, 65536, 131072, MREMAP_MAYMOVE_C, 0, 0);
	CHECK(937, q > 0);
	CHECK(937, sc2(NR_munmap, q, 131072) == 0);
	out("imgcode ok\n");
}

static void t_time( void )
{
	struct ts a, b, d = { 0, 20 * 1000 * 1000 }, rt;
	sl ms;

	CHECK(30, sc2(NR_clock_gettime, CLOCK_MONOTONIC, &a) == 0);
	CHECK(31, sc2(NR_nanosleep, &d, 0) == 0);
	CHECK(32, sc2(NR_clock_gettime, CLOCK_MONOTONIC, &b) == 0);
	ms = ( b.sec - a.sec ) * 1000 + ( b.nsec - a.nsec ) / 1000000;
	CHECK(33, ms >= 19 && ms < 2000);
	CHECK(34, a.nsec >= 0 && a.nsec < 1000000000);
	CHECK(35, sc2(NR_clock_gettime, CLOCK_REALTIME, &rt) == 0);
	CHECK(36, rt.sec > 1577836800);		/* after 2020-01-01 */
	CHECK(37, sc2(NR_clock_gettime, 12345, &rt) < 0);
	out("time ok ");
	outn(ms);
	out("\n");
}

static void t_file( const char *path )
{
	unsigned char b[64], st[160];
	sl fd, size, r;

	fd = sc4(NR_openat, AT_FDCWD, path, O_RDONLY, 0);
	CHECK(40, fd >= 3);
	CHECK(41, sc3(NR_read, fd, b, 4) == 4);
	CHECK(42, b[0] == 0x7f && b[1] == 'E' && b[2] == 'L' && b[3] == 'F');
	CHECK(43, sc2(NR_fstat, fd, st) == 0);
	size = *(sl *)( st + ST_SIZE );
	CHECK(44, size > 64);
	CHECK(45, sc3(NR_lseek, fd, 0, SEEK_END) == size);
	CHECK(46, sc3(NR_lseek, fd, 1, SEEK_SET) == 1);
	CHECK(47, sc3(NR_read, fd, b, 3) == 3 && b[0] == 'E');
	CHECK(48, sc1(NR_close, fd) == 0);
	CHECK(49, sc1(NR_close, fd) < 0);
	r = sc4(NR_openat, AT_FDCWD, "/no/such/file", O_RDONLY, 0);
	CHECK(50, r == -2);			/* ENOENT */
	out("file ok ");
	outn(size);
	out("\n");
}

static void t_fmap( const char *path )
{
	unsigned char b[64], st[160], *p;
	sl fd, size, r, off;
	int i;

	fd = sc4(NR_openat, AT_FDCWD, path, O_RDONLY, 0);
	CHECK(90, fd >= 0);
	CHECK(91, sc2(NR_fstat, fd, st) == 0);
	size = *(sl *)( st + ST_SIZE );
	CHECK(92, size > 8192 + 64);
	r = sc6(NR_mmap, 0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	CHECK(93, r > 0 && ( r & 4095 ) == 0);
	p = (unsigned char *)r;
	CHECK(94, p[0] == 0x7f && p[1] == 'E' && p[2] == 'L' && p[3] == 'F');
	/* a page further in, as read() gives it */
	off = 8192;
	CHECK(95, sc3(NR_lseek, fd, off, SEEK_SET) == off);
	CHECK(96, sc3(NR_read, fd, b, 64) == 64);
	for ( i = 0; i < 64; i++ ) CHECK(97, p[off + i] == b[i]);
	/* the last page past the end of the file reads 0 */
	if ( ( size & 4095 ) != 0 ) CHECK(98, p[( size | 4095 )] == 0);
	/* written to: the process's own copy, the file as it was */
	p[0] = 'X';
	CHECK(99, sc3(NR_lseek, fd, 0, SEEK_SET) == 0);
	CHECK(100, sc3(NR_read, fd, b, 4) == 4 && b[0] == 0x7f);
	CHECK(101, sc2(NR_munmap, p, size) == 0);
	/* at an offset, read only */
	r = sc6(NR_mmap, 0, 4096, PROT_READ, MAP_PRIVATE, fd, 8192);
	CHECK(102, r > 0);
	p = (unsigned char *)r;
	for ( i = 0; i < 64; i++ ) CHECK(103, p[i] == b[i] || i < 4);
	CHECK(104, sc2(NR_munmap, p, 4096) == 0);
	CHECK(105, sc6(NR_mmap, 0, 4096, PROT_READ, MAP_PRIVATE, 77, 0) == -9);	/* EBADF */
	sc1(NR_close, fd);
	out("fmap ok\n");
}

static void t_dir( const char *path )
{
	static unsigned char b[4096];
	sl fd, n, k, total = 0;

	fd = sc4(NR_openat, AT_FDCWD, path, O_RDONLY | 0, 0);
	CHECK(60, fd >= 0);
	while ( ( n = sc3(NR_getdents64, fd, b, sizeof(b)) ) > 0 ) {
		for ( k = 0; k < n; ) {
			unsigned short reclen = *(unsigned short *)( b + k + 16 );
			CHECK(61, reclen >= 20 && ( reclen & 7 ) == 0);
			k += reclen;
			total++;
		}
	}
	CHECK(62, n == 0);
	CHECK(63, total > 0);
	sc1(NR_close, fd);
	out("dir ok ");
	outn(total);
	out("\n");
}

static void t_uname( void )
{
	char u[6 * 65];

	long ru[18];

	CHECK(70, sc1(NR_uname, u) == 0);
	ru[4] = ru[8] = -1;	/* getrusage: the largest set and the faults put right so far */
	CHECK(71, sc2(NR_getrusage, 0, ru) == 0 && ru[4] > 0 && ru[8] >= 0);
	CHECK(72, sc2(NR_getrusage, -1, ru) == 0 && ru[0] == 0 && ru[8] == 0);
	CHECK(73, sc2(NR_getrusage, 5, ru) == -22);	/* EINVAL */
	out(u);
	out(" ");
	out(u + 4 * 65);
	out("\n");
}

static void t_tls( void )
{
	static ul block[4] = { 0, 0x1234567, 0, 0 };
	ul v;

	block[0] = (ul)block;
#if defined(__aarch64__)
	__asm__ volatile("msr tpidr_el0, %0" : : "r"(block));
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(v));
	CHECK(80, v == (ul)block);
	v = ((ul *)v)[1];
#else
	CHECK(80, sc2(NR_arch_prctl, 0x1002, block) == 0);
	__asm__ volatile("mov %%fs:8, %0" : "=r"(v));
#endif
	CHECK(81, v == 0x1234567);
	out("tls ok\n");
}

static int sp_fd[2];
static char **sp_argv, **sp_envp;

static sl sp_child( void *arg, ul mark )
{
	int e;
	sl r;

	if ( mark != CLONE_MARK ) {
		e = 1000;
		sc3(NR_write, sp_fd[1], &e, sizeof(e));
		sc1(NR_exit, 126);
	}
	r = sc3(NR_execve, sp_argv[0], sp_argv, sp_envp);
	e = (int)-r;
	sc3(NR_write, sp_fd[1], &e, sizeof(e));
	return 127;
}

static void t_spawn( char **argv, char **envp )
{
	static unsigned char stk[16384] __attribute__((aligned(16)));
	int e = 0, st = 0;
	sl pid, n;

	CHECK(110, sc2(NR_pipe2, sp_fd, O_CLOEXEC) == 0);
	sp_argv = argv;
	sp_envp = envp;
	pid = lxclone(CLONE_VM | CLONE_VFORK | SIGCHLD, stk + sizeof(stk), sp_child, 0);
	CHECK(111, pid > 0);
	CHECK(112, pid != sc1(NR_getpid, 0));
	sc1(NR_close, sp_fd[1]);
	n = sc3(NR_read, sp_fd[0], &e, sizeof(e));
	sc1(NR_close, sp_fd[0]);
	CHECK(113, sc4(NR_wait4, pid, &st, 0, 0) == pid);
	if ( n == sizeof(e) ) {
		out("spawn errno ");
		outn(e);
	} else {
		out("spawn ok");
	}
	out(" status ");
	outn(st);
	out("\n");
}

static sl do_fork( void )
{
#if defined(__aarch64__)
	return sc6(NR_clone, SIGCHLD, 0, 0, 0, 0, 0);
#else
	return sc1(NR_fork, 0);
#endif
}

static volatile int fk_data = 11;

static void t_fork( void )
{
	volatile int stk = 22;
	volatile int *m;
	int st = 0;
	sl pid;

	m = (volatile int *)sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(120, (sl)m > 0);
	*m = 33;
	pid = do_fork();
	CHECK(121, pid >= 0);
	if ( pid == 0 ) {
		fk_data = 12;
		stk = 23;
		*m = 34;
		if ( fk_data != 12 || stk != 23 || *m != 34 ) sc1(NR_exit_group, 99);
		out("child ok\n");
		sc1(NR_exit_group, 7);
	}
	CHECK(122, sc4(NR_wait4, pid, &st, 0, 0) == pid);
	CHECK(123, st == ( 7 << 8 ));
	CHECK(124, fk_data == 11 && stk == 22 && *m == 33);
	/* the parent's own writes after the child is gone */
	fk_data = 13;
	*m = 35;
	CHECK(125, fk_data == 13 && *m == 35);

	/*
	 * A read the kernel writes into pages after fork: one never touched
	 * (made by the call) and then one shared with the child since fork
	 * (copied by the call), as GNU tar's -z reads its archive
	 */
	{
		volatile char	*b;
		int		p[2], i;
		static char	w[6000];

		b = (volatile char *)sc6(NR_mmap, 0, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		CHECK(126, (sl)b > 0);
		b[2 * 4096 + 4000] = 1;
		CHECK(127, sc2(NR_pipe2, p, 0) == 0);
		pid = do_fork();
		if ( pid == 0 ) {
			sc1(NR_exit_group, ( b[2 * 4096 + 4000] == 1 ) ? 8 : 98);
		}
		for ( i = 0; i < (int)sizeof(w); i++ ) w[i] = (char)( i % 251 );
		CHECK(128, sc3(NR_write, p[1], w, sizeof(w)) == (sl)sizeof(w));
		/* 4096 + 100 .. 4096 + 6100: the rest of page 1, then into page 2 */
		CHECK(129, sc3(NR_read, p[0], (char *)b + 4096 + 100, sizeof(w)) == (sl)sizeof(w));
		CHECK(140, b[4096 + 100] == 0 && b[4096 + 100 + 5000] == (char)( 5000 % 251 ));
		CHECK(141, b[2 * 4096 + 4000] == 1);
		CHECK(142, sc4(NR_wait4, pid, &st, 0, 0) == pid && st == ( 8 << 8 ));
		sc1(NR_close, p[0]);
		sc1(NR_close, p[1]);
	}
	out("fork ok\n");
}

static void t_forkexec( char **argv, char **envp )
{
	int st = 0;
	sl pid, r;

	pid = do_fork();
	CHECK(130, pid >= 0);
	if ( pid == 0 ) {
		r = sc3(NR_execve, argv[0], argv, envp);
		sc1(NR_exit_group, 100 + (int)-r);
	}
	CHECK(131, sc4(NR_wait4, pid, &st, 0, 0) == pid);
	out("forkexec status ");
	outn(st);
	out("\n");
}

/* ---------------------------------------------------------------- signals */

#if defined(__aarch64__)
#define NR_kill			129
#define NR_tkill		130
#define NR_sigaltstack		132
#define NR_rt_sigsuspend	133
#define NR_rt_sigaction		134
#define NR_rt_sigprocmask	135
#define NR_rt_sigpending	136
#define NR_getppid		173
#define NR_gettid		178

/* rt_sigreturn, where a handler returns to (sa_restorer) */
__asm__(
	".text\n"
	".global lx_restorer\n"
	"lx_restorer:\n"
	"	mov x8, #139\n"
	"	svc #0\n"
	"	b .\n");

/*
 * kill_mark(pid, sig, out): kill with x19 set to 0x1111 across it;
 * out[0] what x19 is after it (a handler may change it in the ucontext)
 */
__asm__(
	".text\n"
	".global kill_mark\n"
	"kill_mark:\n"
	"	stp x19, x20, [sp, #-16]!\n"
	"	mov x19, #0x1111\n"
	"	mov x8, #129\n"
	"	svc #0\n"
	"	str x19, [x2]\n"
	"	ldp x19, x20, [sp], #16\n"
	"	ret\n");

/* The ucontext's x19 */
#define UC_MARK(uc)	( (ul *)( (char *)(uc) + 176 + 8 + 19 * 8 ) )
#else
#define NR_kill			62
#define NR_tkill		200
#define NR_sigaltstack		131
#define NR_rt_sigsuspend	130
#define NR_rt_sigaction		13
#define NR_rt_sigprocmask	14
#define NR_rt_sigpending	127
#define NR_getppid		110
#define NR_gettid		186

__asm__(
	".text\n"
	".global lx_restorer\n"
	"lx_restorer:\n"
	"	mov $15, %eax\n"
	"	syscall\n"
	"	hlt\n");

/*
 * kill_mark(pid, sig, out): kill with rbx set to 0x1111 across it;
 * out[0] what rbx is after it, out[1] rcx (a handler may change both in
 * the ucontext: rcx back as it says needs the way back by IRET)
 */
__asm__(
	".text\n"
	".global kill_mark\n"
	"kill_mark:\n"
	"	push %rbx\n"
	"	mov $0x1111, %ebx\n"
	"	mov %rdx, %r8\n"
	"	mov $62, %eax\n"
	"	syscall\n"
	"	mov %rbx, (%r8)\n"
	"	mov %rcx, 8(%r8)\n"
	"	pop %rbx\n"
	"	ret\n");

/* The ucontext's rbx and rcx */
#define UC_MARK(uc)	( (ul *)( (char *)(uc) + 40 + 11 * 8 ) )
#define UC_RCX(uc)	( (ul *)( (char *)(uc) + 40 + 14 * 8 ) )
#endif

extern void lx_restorer( void );
extern sl kill_mark( sl pid, sl sig, ul *out );

#define SIGUSR1		10
#define SIGUSR2		12
#define SIGTERM		15
#define SIGCONT		18
#define SIGSTOP		19
#define SIGKILL		9
#define SIGRT		40
#define SA_SIGINFO	0x00000004
#define SA_RESTORER	0x04000000
#define SA_ONSTACK	0x08000000
#define SA_RESTART	0x10000000
#define SA_RESETHAND	0x80000000
#define SIG_BLOCK	0
#define SIG_UNBLOCK	1
#define SIG_SETMASK	2
#define SIG_IGN		1
#define WUNTRACED	2
#define WCONTINUED	8
#define EINTR		4
#define BIT(s)		( 1UL << ( (s) - 1 ) )

struct ksa { ul handler; ul flags; ul restorer; ul mask; };

static volatile int hits, hit_sig, hit_code, hit_pid, hit_rt, hit_chld;
static volatile ul hit_mask, hit_sp;

static void sig_on( int sig, void (*h)( int, void *, void * ), ul flags, ul mask )
{
	struct ksa a;

	a.handler = (ul)h;
	a.flags = flags | SA_SIGINFO | SA_RESTORER;
	a.restorer = (ul)lx_restorer;
	a.mask = mask;
	CHECK(200, sc4(NR_rt_sigaction, sig, &a, 0, 8) == 0);
}

static ul mask_now( void )
{
	ul m = 0;

	sc4(NR_rt_sigprocmask, SIG_BLOCK, 0, &m, 8);
	return m;
}

static void h_count( int sig, void *info, void *uc )
{
	volatile char here;

	hits++;
	hit_sig = *(int *)info;
	hit_code = *(int *)( (char *)info + 8 );
	hit_pid = *(int *)( (char *)info + 16 );
	hit_mask = mask_now();
	hit_sp = (ul)&here;
	/* only inside kill_mark: elsewhere the register holds the caller's own value */
	if ( *UC_MARK(uc) == 0x1111 ) {
		*UC_MARK(uc) = 0x5678;
#if defined(__x86_64__)
		*UC_RCX(uc) = 0x77;
#endif
	}
}

static void h_rt( int sig, void *info, void *uc )
{
	hit_rt++;
}

static void h_chld( int sig, void *info, void *uc )
{
	hit_chld++;
}

static void nap( sl ms )
{
	struct ts d = { 0, ms * 1000000 };

	sc2(NR_nanosleep, &d, 0);
}

/*
 * sig: a handler run as the call that sent it returns -- its siginfo,
 * the mask while it runs and after, every register back from its
 * ucontext --, a signal held back and pending until let through, a
 * Linux-only one (40), the alternate stack, SIG_IGN, SA_RESETHAND, tkill
 */
static void t_sig( void )
{
	struct ksa a;
	ul o[2] = { 0, 0 }, ss[3], pend = 0, me = sc1(NR_getpid, 0);
	char *alt;
	sl r;

	sig_on(SIGUSR1, h_count, 0, 0);
	r = kill_mark(me, SIGUSR1, o);
	CHECK(201, r == 0 && hits == 1);
	CHECK(202, hit_sig == SIGUSR1 && hit_code == 0 && hit_pid == (int)me);
	CHECK(203, ( hit_mask & BIT(SIGUSR1) ) != 0);
	CHECK(204, ( mask_now() & BIT(SIGUSR1) ) == 0);
	CHECK(205, o[0] == 0x5678);
#if defined(__x86_64__)
	CHECK(206, o[1] == 0x77);
#endif

	/* held back: pending, then handed over as the mask lets it through */
	sig_on(SIGUSR2, h_count, 0, 0);
	CHECK(207, sc4(NR_rt_sigprocmask, SIG_BLOCK, &(ul){ BIT(SIGUSR2) }, 0, 8) == 0);
	sc2(NR_kill, me, SIGUSR2);
	CHECK(208, hits == 1);
	CHECK(209, sc2(NR_rt_sigpending, &pend, 8) == 0 && ( pend & BIT(SIGUSR2) ) != 0);
	CHECK(210, sc4(NR_rt_sigprocmask, SIG_UNBLOCK, &(ul){ BIT(SIGUSR2) }, 0, 8) == 0);
	CHECK(211, hits == 2 && hit_sig == SIGUSR2);

	/* a Linux-only number */
	sig_on(SIGRT, h_rt, 0, 0);
	sc2(NR_kill, me, SIGRT);
	CHECK(212, hit_rt == 1);

	/* the alternate stack */
	alt = (char *)sc6(NR_mmap, 0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(213, (sl)alt > 0);
	ss[0] = (ul)alt;
	ss[1] = 0;
	ss[2] = 65536;
	CHECK(214, sc2(NR_sigaltstack, ss, 0) == 0);
	sig_on(SIGUSR1, h_count, SA_ONSTACK, 0);
	sc2(NR_kill, me, SIGUSR1);
	CHECK(215, hits == 3 && hit_sp > (ul)alt && hit_sp < (ul)alt + 65536);

	/* ignored: nothing happens */
	a.handler = SIG_IGN;
	a.flags = SA_RESTORER;
	a.restorer = (ul)lx_restorer;
	a.mask = 0;
	CHECK(216, sc4(NR_rt_sigaction, SIGUSR1, &a, 0, 8) == 0);
	sc2(NR_kill, me, SIGUSR1);
	CHECK(217, hits == 3);

	/* SA_RESETHAND: the default again after one */
	sig_on(SIGUSR2, h_count, SA_RESETHAND, 0);
	sc2(NR_tkill, sc1(NR_gettid, 0), SIGUSR2);
	CHECK(218, hits == 4);
	CHECK(219, sc4(NR_rt_sigaction, SIGUSR2, 0, &a, 8) == 0 && a.handler == 0);
	out("sig ok\n");
}

/* A child that sends sig to its parent after ms, writes a byte to fd after ms2 more, and ends */
static sl poke_child( int sig, sl ms, int fd, sl ms2 )
{
	sl pid = do_fork();

	if ( pid == 0 ) {
		nap(ms);
		sc2(NR_kill, sc1(NR_getppid, 0), sig);
		if ( fd >= 0 ) {
			nap(ms2);
			sc3(NR_write, fd, "x", 1);
		}
		sc1(NR_exit_group, 0);
	}
	return pid;
}

/* sigrestart: a read a handler broke into, made again with SA_RESTART and EINTR without */
#define O_NONBLOCK_S	0x800

static void t_sigrestart( void )
{
	int p[2], q[2], st, was;
	char c = 0;
	sl pid, r;

	CHECK(220, sc2(NR_pipe2, p, 0) == 0);
	sig_on(SIGUSR1, h_count, SA_RESTART, 0);
	pid = poke_child(SIGUSR1, 50, p[1], 100);
	r = sc3(NR_read, p[0], &c, 1);
	CHECK(221, r == 1 && c == 'x' && hits == 1);
	CHECK(222, sc4(NR_wait4, pid, &st, 0, 0) == pid);

	/*
	 * Without SA_RESTART the read is to end with EINTR, which only a
	 * signal that comes while it waits does: the child sends one every
	 * 20 ms until the parent says, through a pipe of its own, that its
	 * read has ended. Those that come before the read only run the
	 * handler, so however late the parent gets to it the read is broken
	 * into; then the child writes the byte the second read takes.
	 */
	CHECK(226, sc2(NR_pipe2, q, O_NONBLOCK_S) == 0);
	sig_on(SIGUSR1, h_count, 0, 0);
	was = hits;
	pid = do_fork();
	if ( pid == 0 ) {
		sl me = sc1(NR_getppid, 0), i;

		for ( i = 0; i < 500 && sc3(NR_read, q[0], &c, 1) != 1; i++ ) {
			nap(20);
			sc2(NR_kill, me, SIGUSR1);
		}
		sc3(NR_write, p[1], "x", 1);
		sc1(NR_exit_group, 0);
	}
	r = sc3(NR_read, p[0], &c, 1);
	/* a last signal may still be on its way: with SA_RESTART again it breaks nothing below */
	sig_on(SIGUSR1, h_count, SA_RESTART, 0);
	sc3(NR_write, q[1], "s", 1);
	CHECK(223, r == -EINTR && hits > was);
	CHECK(224, sc3(NR_read, p[0], &c, 1) == 1 && c == 'x');
	CHECK(225, sc4(NR_wait4, pid, &st, 0, 0) == pid);
	sc1(NR_close, q[0]);
	sc1(NR_close, q[1]);
	out("restart ok\n");
}

/* sigsuspend: a signal held back let through only while it waits; the mask back after */
static void t_sigsuspend( void )
{
	ul none = 0;
	int st;
	sl pid, r;

	sig_on(SIGUSR1, h_count, 0, 0);
	CHECK(230, sc4(NR_rt_sigprocmask, SIG_BLOCK, &(ul){ BIT(SIGUSR1) }, 0, 8) == 0);
	pid = poke_child(SIGUSR1, 50, -1, 0);
	r = sc2(NR_rt_sigsuspend, &none, 8);
	CHECK(231, r == -EINTR && hits == 1);
	CHECK(232, ( mask_now() & BIT(SIGUSR1) ) != 0);
	CHECK(233, sc4(NR_wait4, pid, &st, 0, 0) == pid);
	out("suspend ok\n");
}

/*
 * stopcont: a child that sleeps stopped, continued and ended, wait4
 * telling each, SIGCHLD each time; one that runs without calls stopped
 * and killed; one ended by a signal's default
 */
static void t_stopcont( void )
{
	int st = 0;
	sl pid;

	sig_on(SIGCHLD, h_chld, SA_RESTART, 0);
	pid = do_fork();
	if ( pid == 0 ) {
		for ( ;; ) nap(10);
	}
	nap(30);
	CHECK(240, sc2(NR_kill, pid, SIGSTOP) == 0);
	CHECK(241, sc4(NR_wait4, pid, &st, WUNTRACED, 0) == pid && st == ( ( SIGSTOP << 8 ) | 0x7f ));
	CHECK(242, sc2(NR_kill, pid, SIGCONT) == 0);
	CHECK(243, sc4(NR_wait4, pid, &st, WCONTINUED, 0) == pid && st == 0xffff);
	CHECK(244, sc2(NR_kill, pid, SIGTERM) == 0);
	CHECK(245, sc4(NR_wait4, pid, &st, 0, 0) == pid && ( st & 0x7f ) == SIGTERM);
	CHECK(246, hit_chld >= 2);

	pid = do_fork();
	if ( pid == 0 ) {
		for ( ;; ) __asm__ volatile("" ::: "memory");
	}
	nap(30);
	CHECK(247, sc2(NR_kill, pid, SIGSTOP) == 0);
	CHECK(248, sc4(NR_wait4, pid, &st, WUNTRACED, 0) == pid && st == ( ( SIGSTOP << 8 ) | 0x7f ));
	CHECK(249, sc2(NR_kill, pid, SIGKILL) == 0);
	CHECK(250, sc4(NR_wait4, pid, &st, 0, 0) == pid && ( st & 0x7f ) == SIGKILL);

	pid = do_fork();
	if ( pid == 0 ) {
		for ( ;; ) nap(10);
	}
	CHECK(251, sc2(NR_kill, pid, SIGUSR1) == 0);
	CHECK(252, sc4(NR_wait4, pid, &st, 0, 0) == pid && ( st & 0x7f ) == SIGUSR1);
	out("stopcont ok\n");
}

/* ---------------------------------------------------------------- threads (design 5.10.8 - 5.10.10) */

#if defined(__aarch64__)
#define NR_futex		98
#define NR_set_robust_list	99
#define NR_tgkill		131

/*
 * lxthread(flags, stack, ptid, tls, ctid, fn, arg): clone a thread on
 * stack calling fn(arg), which ends with exit (the thread only) and
 * what fn returns
 */
__asm__(
	".text\n"
	".global lxthread\n"
	"lxthread:\n"
	"	and x1, x1, #-16\n"
	"	stp x5, x6, [x1, #-16]!\n"
	"	mov x8, #220\n"
	"	svc #0\n"
	"	cbz x0, 1f\n"
	"	ret\n"
	"1:	ldp x9, x0, [sp], #16\n"
	"	blr x9\n"
	"	mov x8, #93\n"
	"	svc #0\n"
	"	b .\n");

/* A load from addr that faults; the handler sends it on to fault_ret */
__asm__(
	".text\n"
	".global fault_at\n"
	"fault_at:\n"
	"	ldr x0, [x0]\n"
	"	ret\n"
	".global fault_ret\n"
	"fault_ret:\n"
	"	mov x0, #77\n"
	"	ret\n");

static ul tp_now( void )
{
	ul v;

	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(v));
	return v;
}

#define UC_PC(uc)	( (ul *)( (char *)(uc) + 176 + 264 ) )
#else
#define NR_futex		202
#define NR_set_robust_list	273
#define NR_tgkill		234
#define NR_arch_prctl_t		158

__asm__(
	".text\n"
	".global lxthread\n"
	"lxthread:\n"
	"	and $-16, %rsi\n"
	"	sub $16, %rsi\n"
	"	mov %r9, (%rsi)\n"
	"	mov 8(%rsp), %rax\n"
	"	mov %rax, 8(%rsi)\n"
	"	mov %r8, %r10\n"
	"	mov %rcx, %r8\n"
	"	mov $56, %eax\n"
	"	syscall\n"
	"	test %rax, %rax\n"
	"	jz 1f\n"
	"	ret\n"
	"1:	xor %ebp, %ebp\n"
	"	pop %r9\n"
	"	pop %rdi\n"
	"	call *%r9\n"
	"	mov %eax, %edi\n"
	"	mov $60, %eax\n"
	"	syscall\n"
	"	hlt\n");

__asm__(
	".text\n"
	".global fault_at\n"
	"fault_at:\n"
	"	mov (%rdi), %rax\n"
	"	ret\n"
	".global fault_ret\n"
	"fault_ret:\n"
	"	mov $77, %eax\n"
	"	ret\n");

static ul tp_now( void )
{
	ul v = 0;

	sc2(NR_arch_prctl_t, 0x1003, &v);		/* ARCH_GET_FS */
	return v;
}

#define UC_PC(uc)	( (ul *)( (char *)(uc) + 40 + 16 * 8 ) )
#endif

extern sl lxthread( sl flags, void *stack, int *ptid, ul tls, int *ctid, sl (*fn)( void * ), void *arg );
extern sl fault_at( ul addr );
extern void fault_ret( void );

#define CLONE_FS		0x200
#define CLONE_FILES		0x400
#define CLONE_SIGHAND		0x800
#define CLONE_THREAD		0x10000
#define CLONE_SYSVSEM		0x40000
#define CLONE_SETTLS		0x80000
#define CLONE_PARENT_SETTID	0x100000
#define CLONE_CHILD_CLEARTID	0x200000
#define CLONE_THREADS		( CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD \
				| CLONE_SYSVSEM | CLONE_SETTLS | CLONE_PARENT_SETTID | CLONE_CHILD_CLEARTID )
#define FUTEX_WAIT		0
#define FUTEX_WAKE		1
#define FUTEX_PRIVATE		128
#define ETIMEDOUT		110
#define EAGAIN			11
#define SIGSEGV			11
#define SA_NOCLDSTOP		1
#define SA_NOCLDWAIT		2
#define ECHILD			10
#define NTHR			4

struct thr {
	volatile int	ptid, ctid;
	volatile int	tid;
	volatile int	go, started, flag;
	volatile ul	tp;
	ul		tls;
	char		*stack;
};

static struct thr th[NTHR];
static volatile int counter;

static sl futex( volatile int *a, int op, int val, struct ts *tmo )
{
	return sc6(NR_futex, (sl)a, op | FUTEX_PRIVATE, val, (sl)tmo, 0, 0);
}

/* Until thread t's clear_child_tid is 0 (as pthread_join), up to ms: TRUE when it ended */
static int join( struct thr *t, sl ms )
{
	struct ts d = { 0, 10 * 1000000 };
	sl i;

	for ( i = 0; i < ms / 10; i++ ) {
		int v = t->ctid;

		if ( v == 0 ) return 1;
		futex(&t->ctid, FUTEX_WAIT, v, &d);
	}
	return t->ctid == 0;
}

static sl start( struct thr *t, sl (*fn)( void * ) )
{
	sl r;

	if ( t->stack == 0 ) {
		t->stack = (char *)sc6(NR_mmap, 0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	}
	t->ctid = -1;
	t->ptid = 0;
	t->go = t->started = t->flag = 0;
	t->tls = (ul)t + 0x40;
	r = lxthread(CLONE_THREADS, t->stack + 65536, (int *)&t->ptid, t->tls, (int *)&t->ctid, fn, t);
	return r;
}

/* Counts up, notes its number and thread pointer */
static sl f_count( void *a )
{
	struct thr *t = (struct thr *)a;
	int i;

	t->tid = (int)sc1(NR_gettid, 0);
	t->tp = tp_now();
	for ( i = 0; i < 1000; i++ ) __atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED);
	return 0;
}

/* Waits on go until it is set and woken */
static sl f_wait( void *a )
{
	struct thr *t = (struct thr *)a;

	t->started = 1;
	while ( t->go == 0 ) futex(&t->go, FUTEX_WAIT, 0, 0);
	t->flag = 1;
	return 0;
}

static struct thr *volatile spin_t;
static volatile int spin_tid;

static void h_spin( int sig, void *info, void *uc )
{
	if ( spin_t != 0 && (int)sc1(NR_gettid, 0) == spin_t->tid ) spin_t->flag = 1;
	spin_tid = (int)sc1(NR_gettid, 0);
}

/* Runs without a call until its flag is set by a handler (an interrupt hands it over) */
static sl f_spin( void *a )
{
	struct thr *t = (struct thr *)a;

	t->tid = (int)sc1(NR_gettid, 0);
	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( __atomic_load_n(&t->flag, __ATOMIC_ACQUIRE) == 0 ) ;
	return 0;
}

/* Blocks SIGUSR2, then naps until go */
static sl f_block( void *a )
{
	struct thr *t = (struct thr *)a;

	sc4(NR_rt_sigprocmask, SIG_BLOCK, &(ul){ BIT(SIGUSR2) }, 0, 8);
	t->tid = (int)sc1(NR_gettid, 0);
	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( t->go == 0 ) nap(5);
	return 0;
}

static volatile ul seg_addr;
static volatile int seg_code;

static void h_segv( int sig, void *info, void *uc )
{
	seg_code = *(int *)( (char *)info + 8 );
	seg_addr = *(ul *)( (char *)info + 16 );
	*UC_PC(uc) = (ul)fault_ret;
}

/*
 * thread: threads that count together and are joined by their
 * clear_child_tid, their numbers and thread pointers; a futex wait woken
 * by another thread; a futex's time running out and its value not met;
 * tkill to a thread running without calls (on another processor: an
 * interrupt hands it over); a signal to the process going to the thread
 * that does not hold it back; SIGSEGV of a fault to its handler
 */
static void t_thread( void )
{
	struct ts d = { 0, 50 * 1000000 };
	volatile int w = 0;
	sl me = sc1(NR_getpid, 0), r;
	int i, j;

	CHECK(300, sc1(NR_gettid, 0) == me);
	counter = 0;
	for ( i = 0; i < NTHR; i++ ) {
		r = start(&th[i], f_count);
		CHECK(301, r > 0 && r != me);
		CHECK(302, th[i].ptid == (int)r);
	}
	for ( i = 0; i < NTHR; i++ ) {
		CHECK(303, join(&th[i], 3000));
		CHECK(304, th[i].tid == th[i].ptid);
		CHECK(305, th[i].tp == th[i].tls);
		for ( j = 0; j < i; j++ ) CHECK(306, th[j].tid != th[i].tid);
	}
	CHECK(307, counter == NTHR * 1000);

	r = start(&th[0], f_wait);
	CHECK(310, r > 0);
	while ( th[0].started == 0 ) nap(1);
	nap(20);
	CHECK(311, th[0].flag == 0);
	th[0].go = 1;
	futex(&th[0].go, FUTEX_WAKE, 1, 0);
	CHECK(312, join(&th[0], 3000) && th[0].flag == 1);

	CHECK(313, futex(&w, FUTEX_WAIT, 0, &d) == -ETIMEDOUT);
	CHECK(314, futex(&w, FUTEX_WAIT, 1, &d) == -EAGAIN);
	CHECK(315, futex(&w, FUTEX_WAKE, 5, 0) == 0);

	/* tkill to a thread that makes no calls */
	sig_on(SIGUSR1, h_spin, 0, 0);
	spin_t = &th[1];
	r = start(&th[1], f_spin);
	CHECK(320, r > 0);
	while ( __atomic_load_n(&th[1].started, __ATOMIC_ACQUIRE) == 0 ) nap(1);
	nap(20);
	CHECK(321, sc2(NR_tkill, th[1].tid, SIGUSR1) == 0);
	CHECK(322, join(&th[1], 3000) && th[1].flag == 1);
	CHECK(323, sc3(NR_tgkill, me + 1, me, 0) != 0);	/* not its group: ESRCH */

	/* to the process: the thread holding it back is passed over */
	spin_t = 0;
	spin_tid = 0;
	sig_on(SIGUSR2, h_spin, 0, 0);
	r = start(&th[2], f_block);
	CHECK(330, r > 0);
	while ( __atomic_load_n(&th[2].started, __ATOMIC_ACQUIRE) == 0 ) nap(1);
	CHECK(331, sc2(NR_kill, me, SIGUSR2) == 0);
	for ( i = 0; i < 100 && spin_tid == 0; i++ ) nap(5);
	CHECK(332, spin_tid == (int)me);
	th[2].go = 1;
	CHECK(333, join(&th[2], 3000));

	/* a fault to its handler, and on past it */
	sig_on(SIGSEGV, h_segv, 0, 0);
	CHECK(340, fault_at(0x18) == 77);
	CHECK(341, seg_addr == 0x18 && seg_code == 1);	/* SEGV_MAPERR */
	out("thread ok\n");
}

/*
 * chld: SA_NOCLDSTOP (no SIGCHLD for a child's stop and going on, one
 * for its end), SA_NOCLDWAIT (an ended child is not kept: wait4 gives
 * ECHILD once there is none), and a child ended by a Linux-only signal
 * (40) as wait4 gives it
 */
static void t_chld( void )
{
	struct ksa a;
	int st = 0;
	sl pid;

	hit_chld = 0;
	sig_on(SIGCHLD, h_chld, SA_RESTART | SA_NOCLDSTOP, 0);
	pid = do_fork();
	if ( pid == 0 ) {
		for ( ;; ) nap(10);
	}
	nap(30);
	CHECK(350, sc2(NR_kill, pid, SIGSTOP) == 0);
	CHECK(351, sc4(NR_wait4, pid, &st, WUNTRACED, 0) == pid);
	CHECK(352, sc2(NR_kill, pid, SIGCONT) == 0);
	nap(50);
	CHECK(353, hit_chld == 0);
	CHECK(354, sc2(NR_kill, pid, SIGKILL) == 0);
	CHECK(355, sc4(NR_wait4, pid, &st, 0, 0) == pid);
	nap(20);
	CHECK(356, hit_chld == 1);

	pid = do_fork();
	if ( pid == 0 ) {
		for ( ;; ) nap(10);
	}
	CHECK(360, sc2(NR_kill, pid, SIGRT) == 0);
	CHECK(361, sc4(NR_wait4, pid, &st, 0, 0) == pid && ( st & 0x7f ) == SIGRT);

	a.handler = SIG_IGN;
	a.flags = SA_RESTORER | SA_NOCLDWAIT;
	a.restorer = (ul)lx_restorer;
	a.mask = 0;
	CHECK(362, sc4(NR_rt_sigaction, SIGCHLD, &a, 0, 8) == 0);
	pid = do_fork();
	if ( pid == 0 ) {
		nap(30);
		sc1(NR_exit_group, 3);
	}
	CHECK(363, sc4(NR_wait4, -1, &st, 0, 0) == -ECHILD);
	out("chld ok\n");
}

/* ---------------------------------------------------------------- eventfd, timerfd, epoll (design 5.10.11) */

#if defined(__aarch64__)
#define NR_eventfd2		19
#define NR_epoll_create1	20
#define NR_epoll_ctl		21
#define NR_epoll_pwait		22
#define NR_timerfd_create	85
#define NR_timerfd_settime	86
#define NR_ppoll_t		73
#define EPEV_SZ			16
#define EPEV_DATA		8
#else
#define NR_eventfd2		290
#define NR_epoll_create1	291
#define NR_epoll_ctl		233
#define NR_epoll_pwait		281
#define NR_timerfd_create	283
#define NR_timerfd_settime	286
#define NR_ppoll_t		271
#define EPEV_SZ			12
#define EPEV_DATA		4
#endif
#define EFD_NONBLOCK		0x800
#define EFD_CLOEXEC		0x80000
#define EPOLLIN			1
#define EPOLLET			( 1U << 31 )
#define EP_ADD			1
#define EP_DEL			2
#define EP_MOD			3

static int ev_ctl( int ep, int op, int fd, unsigned ev, ul data )
{
	unsigned char e[16] = { 0 };

	*(unsigned *)e = ev;
	__builtin_memcpy(e + EPEV_DATA, &data, 8);
	return (int)sc4(NR_epoll_ctl, ep, op, fd, e);
}

/*
 * epoll_pwait for up to ms, one event at most: how many (0 or 1), its
 * events and data. The others stay ready for the next wait; one given
 * and not looked at would be lost for an EPOLLONESHOT or EPOLLET item.
 */
static int ev_wait( int ep, int ms, unsigned *p_ev, ul *p_data )
{
	unsigned char e[16];
	int n = (int)sc6(NR_epoll_pwait, ep, (sl)e, 1, ms, 0, 8);

	if ( n > 0 ) {
		*p_ev = *(unsigned *)e;
		__builtin_memcpy(p_data, e + EPEV_DATA, 8);
	}
	return n;
}

static volatile int ev_efd;

/* Writes the eventfd after a while: the epoll waiting in another thread wakes */
static sl f_evpost( void *a )
{
	ul one = 1;

	nap(30);
	sc3(NR_write, ev_efd, &one, 8);
	return 0;
}

/*
 * ev: an eventfd's count and EAGAIN, epoll of it (level and edge), a
 * timerfd's expiry through epoll and read, poll of an eventfd, a write
 * from another thread waking epoll_pwait, a closed descriptor taken out
 */
static void t_ev( void )
{
	ul v = 0, data = 0;
	unsigned ev = 0;
	int efd, ep, tfd;
	sl its[4] = { 0, 0, 0, 30 * 1000000 };
	struct { int fd; short ev, rev; } pf;
	struct ts z = { 0, 0 };

	efd = (int)sc2(NR_eventfd2, 0, EFD_NONBLOCK | EFD_CLOEXEC);
	CHECK(400, efd >= 0);
	CHECK(401, sc3(NR_read, efd, &v, 8) == -EAGAIN);
	v = 3;
	CHECK(402, sc3(NR_write, efd, &v, 8) == 8);
	v = 4;
	CHECK(403, sc3(NR_write, efd, &v, 8) == 8);
	v = 0;
	CHECK(404, sc3(NR_read, efd, &v, 8) == 8 && v == 7);

	ep = (int)sc1(NR_epoll_create1, 0);
	CHECK(410, ep >= 0);
	CHECK(411, ev_ctl(ep, EP_ADD, efd, EPOLLIN, 0x1234) == 0);
	CHECK(412, ev_ctl(ep, EP_ADD, efd, EPOLLIN, 0x1234) == -17);	/* EEXIST */
	CHECK(413, ev_wait(ep, 0, &ev, &data) == 0);
	v = 1;
	sc3(NR_write, efd, &v, 8);
	CHECK(414, ev_wait(ep, 0, &ev, &data) == 1 && ev == EPOLLIN && data == 0x1234);
	CHECK(415, ev_wait(ep, 0, &ev, &data) == 1);			/* level: still there */
	CHECK(416, ev_ctl(ep, EP_MOD, efd, EPOLLIN | EPOLLET, 0x55) == 0);
	CHECK(417, ev_wait(ep, 0, &ev, &data) == 1 && data == 0x55);
	CHECK(418, ev_wait(ep, 0, &ev, &data) == 0);			/* edge: nothing new */
	sc3(NR_write, efd, &v, 8);
	CHECK(419, ev_wait(ep, 0, &ev, &data) == 1);			/* written again */
	sc3(NR_read, efd, &v, 8);

	pf.fd = efd;
	pf.ev = EPOLLIN;
	pf.rev = 0;
	CHECK(420, sc4(NR_ppoll_t, &pf, 1, &z, 0) == 0);
	v = 2;
	sc3(NR_write, efd, &v, 8);
	CHECK(421, sc4(NR_ppoll_t, &pf, 1, &z, 0) == 1 && ( pf.rev & EPOLLIN ));
	sc3(NR_read, efd, &v, 8);

	tfd = (int)sc2(NR_timerfd_create, 1, EFD_CLOEXEC);
	CHECK(430, tfd >= 0);
	CHECK(431, ev_ctl(ep, EP_ADD, tfd, EPOLLIN, 7) == 0);
	CHECK(432, sc4(NR_timerfd_settime, tfd, 0, its, 0) == 0);
	CHECK(433, ev_wait(ep, 1000, &ev, &data) == 1 && data == 7);
	v = 0;
	CHECK(434, sc3(NR_read, tfd, &v, 8) == 8 && v == 1);

	ev_efd = efd;
	CHECK(440, start(&th[0], f_evpost) > 0);
	CHECK(441, ev_wait(ep, 3000, &ev, &data) == 1 && data == 0x55);
	CHECK(442, join(&th[0], 3000));

	sc1(NR_close, efd);
	CHECK(450, ev_ctl(ep, EP_DEL, efd, 0, 0) == -9);	/* EBADF: closed */
	sc1(NR_close, tfd);
	sc1(NR_close, ep);
	out("ev ok\n");
}

/* ---------------------------------------------------------------- the user's numbers (design 5.10.3) */

#if defined(__aarch64__)
#define NR_mkdirat_U		34
#define NR_unlinkat_U		35
#define NR_faccessat_U		48
#define NR_getuid_U		174
#define NR_geteuid_U		175
#define NR_getgid_U		176
#define NR_getegid_U		177
#define NR_getresuid_U		148
#define NR_getresgid_U		150
#define NR_getgroups_U		158
#define ST_UID_U		24
#define ST_GID_U		28
#else
#define NR_mkdirat_U		258
#define NR_unlinkat_U		263
#define NR_faccessat_U		269
#define NR_getuid_U		102
#define NR_geteuid_U		107
#define NR_getgid_U		104
#define NR_getegid_U		108
#define NR_getresuid_U		118
#define NR_getresgid_U		120
#define NR_getgroups_U		115
#define ST_UID_U		28
#define ST_GID_U		32
#endif
#define AT_SYMLINK_NOFOLLOW_U	0x100
#define AT_REMOVEDIR_U		0x200

static void t_uid( const char *dir )
{
	static unsigned char st[256];
	unsigned int r[3], g[3], grp[64];
	sl uid, gid, n, i, in = 0;
	char c;

	CHECK(1201, sc3(NR_read, 0, &c, 1) == 1);	/* the credentials are set by now */
	uid = sc6(NR_getuid_U, 0, 0, 0, 0, 0, 0);
	gid = sc6(NR_getgid_U, 0, 0, 0, 0, 0, 0);
	CHECK(1202, uid >= 0 && gid >= 0);
	CHECK(1203, sc6(NR_geteuid_U, 0, 0, 0, 0, 0, 0) == uid);
	CHECK(1204, sc6(NR_getegid_U, 0, 0, 0, 0, 0, 0) == gid);
	CHECK(1205, sc3(NR_getresuid_U, &r[0], &r[1], &r[2]) == 0
	       && r[0] == (unsigned int)uid && r[1] == (unsigned int)uid && r[2] == (unsigned int)uid);
	CHECK(1206, sc3(NR_getresgid_U, &g[0], &g[1], &g[2]) == 0
	       && g[0] == (unsigned int)gid && g[1] == (unsigned int)gid && g[2] == (unsigned int)gid);
	n = sc2(NR_getgroups_U, 0, 0);
	CHECK(1207, n >= 0 && n <= 64 && sc2(NR_getgroups_U, n, grp) == n);
	for ( i = 0; i < n; i++ ) {
		if ( grp[i] == (unsigned int)gid ) in = 1;
	}
	CHECK(1208, n == 0 || in);
	out("uid ");
	outn(uid);
	out(" gid ");
	outn(gid);
	out("\n");
	sc3(NR_unlinkat_U, AT_FDCWD, dir, AT_REMOVEDIR_U);
	CHECK(1210, sc3(NR_mkdirat_U, AT_FDCWD, dir, 0700) == 0);
	CHECK(1211, sc4(NR_newfstatat_C, AT_FDCWD, dir, st, AT_SYMLINK_NOFOLLOW_U) == 0);
	out("st_uid ");
	outn(*(unsigned int *)( st + ST_UID_U ));
	out(" st_gid ");
	outn(*(unsigned int *)( st + ST_GID_U ));
	out("\n");
	CHECK(1212, *(unsigned int *)( st + ST_UID_U ) == (unsigned int)uid);
	CHECK(1213, *(unsigned int *)( st + ST_GID_U ) == (unsigned int)gid);
	CHECK(1214, sc3(NR_faccessat_U, AT_FDCWD, dir, 7) == 0);
	CHECK(1215, sc3(NR_unlinkat_U, AT_FDCWD, dir, AT_REMOVEDIR_U) == 0);
	out("uid ok\n");
}

/* ---------------------------------------------------------------- getpwuid(getuid()) (design 8.7.10) */

/*
 * The line of a file of ':'-separated fields (/etc/passwd, /etc/group)
 * whose third field is the number want, cut as a C library cuts it: the
 * fields into f[0..nf), each ended by a nought put in b. Whether there
 * is one with exactly nf fields.
 */
static int pw_line( char *b, sl n, ul want, char **f, int nf )
{
	char	*s = b, *e;
	int	k;
	sl	i;

	for ( i = 0; i < n; i++ ) {
		if ( b[i] == '\n' ) b[i] = 0;
	}
	b[n] = 0;
	while ( s < b + n ) {
		e = s;
		while ( *e != 0 ) e++;
		k = 0;
		f[k++] = s;
		for ( i = 0; s + i < e; i++ ) {
			if ( s[i] != ':' ) continue;
			s[i] = 0;
			if ( k < nf ) f[k] = s + i + 1;
			k++;
		}
		if ( k == nf && f[2][0] >= '0' && f[2][0] <= '9' && (ul)num(f[2]) == want ) return 1;
		for ( i = 0; s + i < e; i++ ) {
			if ( s[i] == 0 ) s[i] = ':';	/* put back: not this line */
		}
		s = e + 1;
	}
	return 0;
}

/* The whole of a small file into b (max bytes less one): its length */
static sl pw_read( const char *path, char *b, sl max )
{
	sl	fd, n = 0, r;

	fd = sc4(NR_openat, AT_FDCWD, path, O_RDONLY, 0);
	if ( fd < 0 ) return fd;
	while ( n < max - 1 && ( r = sc3(NR_read, fd, b + n, max - 1 - n) ) > 0 ) n += r;
	sc1(NR_close, fd);
	return n;
}

/*
 * What getpwuid(getuid()) gives, read as musl reads it: the line of
 * /etc/passwd with the process's number, its group the one getgid
 * answers, and that group's line in /etc/group. The credentials are
 * given after it starts, before it reads its byte.
 */
static void t_pw( void )
{
	static char pb[16384], gb[16384];
	char	*f[7], *g[4], c;
	sl	uid, gid, n;

	CHECK(1221, sc3(NR_read, 0, &c, 1) == 1);	/* the credentials are set by now */
	uid = sc6(NR_getuid_U, 0, 0, 0, 0, 0, 0);
	gid = sc6(NR_getgid_U, 0, 0, 0, 0, 0, 0);
	n = pw_read("/etc/passwd", pb, sizeof(pb));
	CHECK(1222, n > 0);
	CHECK(1223, pw_line(pb, n, (ul)uid, f, 7));
	CHECK(1224, f[0][0] != 0 && f[5][0] == '/' && f[6][0] == '/');
	CHECK(1225, num(f[3]) == gid);
	n = pw_read("/etc/group", gb, sizeof(gb));
	CHECK(1226, n > 0);
	CHECK(1227, pw_line(gb, n, (ul)gid, g, 4));
	out("pw uid ");
	outn(uid);
	out("\npw name [");
	out(f[0]);
	out("]\npw gecos [");
	out(f[4]);
	out("]\npw dir [");
	out(f[5]);
	out("]\npw shell [");
	out(f[6]);
	out("]\npw group [");
	out(g[0]);
	out("]\npw ok\n");
}

/* ---------------------------------------------------------------- signalfd, inotify (design 5.10.11) */

#if defined(__aarch64__)
#define NR_signalfd4		74
#define NR_inotify_init1	26
#define NR_inotify_add_watch	27
#define NR_inotify_rm_watch	28
#define NR_unlinkat		35
#define NR_renameat2		276
#else
#define NR_signalfd4		289
#define NR_inotify_init1	294
#define NR_inotify_add_watch	254
#define NR_inotify_rm_watch	255
#define NR_unlinkat		263
#define NR_renameat2		316
#endif
#define SIGUSR1_N		10
#define SFD_NONBLOCK		0x800
#define IN_NONBLOCK		0x800
#define IN_MODIFY		0x002
#define IN_ATTRIB		0x004
#define IN_CLOSE_WRITE		0x008
#define IN_MOVED_FROM		0x040
#define IN_MOVED_TO		0x080
#define IN_CREATE		0x100
#define IN_DELETE		0x200
#define IN_DELETE_SELF		0x400
#define IN_IGNORED		0x8000
#define O_WRONLY_C		0x1
#define O_CREAT_C		0x40
#define O_TRUNC_C		0x200

/* Whether fd has something to read within ms */
static int ready_in( int fd, sl ms )
{
	struct { int fd; short ev, rev; } pf;
	struct ts t;

	t.sec = ms / 1000;
	t.nsec = ( ms % 1000 ) * 1000000;
	pf.fd = fd;
	pf.ev = EPOLLIN;
	pf.rev = 0;
	return sc4(NR_ppoll_t, &pf, 1, &t, 0) == 1 && ( pf.rev & EPOLLIN );
}

/*
 * sfd: SIGUSR1 blocked and read through a signalfd: EAGAIN with none,
 * poll ready when one is sent, its number and sender, gone once read
 */
static void t_sfd( void )
{
	ul set = 1UL << ( SIGUSR1_N - 1 ), old = 0;
	unsigned char si[128];
	int sfd, me = (int)sc1(NR_getpid, 0);

	CHECK(500, sc4(NR_rt_sigprocmask, 0, &set, &old, 8) == 0);	/* SIG_BLOCK */
	sfd = (int)sc4(NR_signalfd4, -1, &set, 8, SFD_NONBLOCK | O_CLOEXEC);
	CHECK(501, sfd >= 0);
	CHECK(502, sc3(NR_read, sfd, si, sizeof(si)) == -EAGAIN);
	CHECK(503, !ready_in(sfd, 0));
	CHECK(504, sc2(NR_kill, me, SIGUSR1_N) == 0);
	CHECK(505, ready_in(sfd, 1000));
	CHECK(506, sc3(NR_read, sfd, si, sizeof(si)) == 128);
	CHECK(507, *(unsigned *)( si + 0 ) == SIGUSR1_N);		/* ssi_signo */
	CHECK(508, *(unsigned *)( si + 12 ) == (unsigned)me);		/* ssi_pid */
	CHECK(509, sc3(NR_read, sfd, si, sizeof(si)) == -EAGAIN);
	sc1(NR_close, sfd);
	out("sfd ok\n");
}

static unsigned char ino_buf[4096];
static int ino_n, ino_at;

/*
 * The next event of fd read within ms whose mask has bits of want, and
 * whose name is name (NULL: any): its wd, *p_mask and *p_cookie; -1 none
 */
static int ino_get( int fd, unsigned want, const char *name, sl ms, unsigned *p_mask, unsigned *p_cookie )
{
	for ( ;; ) {
		while ( ino_at < ino_n ) {
			unsigned char *e = ino_buf + ino_at;
			unsigned len = *(unsigned *)( e + 12 );

			ino_at += 16 + (int)len;
			if ( ( *(unsigned *)( e + 4 ) & want ) == 0 ) continue;
			if ( name != 0 && ( len == 0 || !seq((const char *)( e + 16 ), name) ) ) continue;
			*p_mask = *(unsigned *)( e + 4 );
			*p_cookie = *(unsigned *)( e + 8 );
			return *(int *)e;
		}
		if ( !ready_in(fd, ms) ) return -1;
		ino_n = (int)sc3(NR_read, fd, ino_buf, sizeof(ino_buf));
		ino_at = 0;
		if ( ino_n <= 0 ) return -1;
	}
}

static int put_file( const char *path, const char *s )
{
	int fd = (int)sc4(NR_openat, AT_FDCWD, path, O_WRONLY_C | O_CREAT_C | O_TRUNC_C | O_CLOEXEC, 0644);

	if ( fd < 0 ) return fd;
	sc3(NR_write, fd, s, slen(s));
	sc1(NR_close, fd);
	return 0;
}

/*
 * ino: inotify of a box of objects (/tmp) and of an object in it: an
 * object made, written, renamed and deleted is told with its names; the
 * object watched itself told its change and its deletion; rm_watch's
 * IN_IGNORED; a path of a volume of files (/boot) taken and told nothing
 */
static void t_ino( void )
{
	unsigned m = 0, ck = 0, ck2 = 0;
	int fd, wd, wf, wb;

	sc3(NR_unlinkat, AT_FDCWD, "/tmp/ino_a", 0);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/ino_b", 0);
	fd = (int)sc1(NR_inotify_init1, IN_NONBLOCK | O_CLOEXEC);
	CHECK(520, fd >= 0);
	CHECK(521, sc3(NR_read, fd, ino_buf, sizeof(ino_buf)) == -EAGAIN);
	wd = (int)sc3(NR_inotify_add_watch, fd, "/tmp",
		      IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_FROM | IN_MOVED_TO);
	CHECK(522, wd > 0);
	CHECK(523, sc3(NR_inotify_add_watch, fd, "/tmp/no_such_ino", IN_MODIFY) == -2);	/* ENOENT */

	CHECK(530, put_file("/tmp/ino_a", "1") == 0);
	CHECK(531, ino_get(fd, IN_CREATE, "ino_a", 3000, &m, &ck) == wd);
	CHECK(532, put_file("/tmp/ino_a", "22") == 0);
	CHECK(533, ino_get(fd, IN_MODIFY, "ino_a", 3000, &m, &ck) == wd);

	CHECK(540, sc6(NR_renameat2, AT_FDCWD, (sl)"/tmp/ino_a", AT_FDCWD, (sl)"/tmp/ino_b", 0, 0) == 0);
	CHECK(541, ino_get(fd, IN_MOVED_FROM, "ino_a", 3000, &m, &ck) == wd && ck != 0);
	CHECK(542, ino_get(fd, IN_MOVED_TO, "ino_b", 3000, &m, &ck2) == wd && ck2 == ck);

	wf = (int)sc3(NR_inotify_add_watch, fd, "/tmp/ino_b", IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE_SELF);
	CHECK(550, wf > 0 && wf != wd);
	CHECK(551, put_file("/tmp/ino_b", "333") == 0);
	CHECK(552, ino_get(fd, IN_MODIFY, 0, 3000, &m, &ck) > 0);
	CHECK(553, sc3(NR_unlinkat, AT_FDCWD, "/tmp/ino_b", 0) == 0);
	CHECK(554, ino_get(fd, IN_DELETE, "ino_b", 3000, &m, &ck) == wd);
	ino_n = ino_at = 0;

	wb = (int)sc3(NR_inotify_add_watch, fd, "/boot", IN_CREATE);
	CHECK(560, wb > 0);
	CHECK(561, sc2(NR_inotify_rm_watch, fd, wb) == 0);
	CHECK(562, ino_get(fd, IN_IGNORED, 0, 3000, &m, &ck) == wb);
	CHECK(563, sc2(NR_inotify_rm_watch, fd, wb) == -22);	/* EINVAL */
	sc1(NR_close, fd);
	out("ino ok\n");
}

/* ---------------------------------------------------------------- the calls on files besides reading and writing (design 5.10.3) */

#if defined(__aarch64__)
#define NR_mkdirat		34
#define NR_symlinkat		36
#define NR_linkat		37
#define NR_statfs		43
#define NR_fstatfs		44
#define NR_truncate		45
#define NR_ftruncate		46
#define NR_fallocate		47
#define NR_chdir		49
#define NR_fchdir		50
#define NR_fchmod		52
#define NR_fchmodat		53
#define NR_fchown		55
#define NR_sendfile		71
#define NR_readlinkat		78
#define NR_newfstatat		79
#define NR_fsync		82
#define NR_utimensat		88
#define NR_umask		166
#define NR_copy_file_range	285
#define NR_statx		291
#define NR_setxattr		5
#define NR_getxattr		8
#define NR_listxattr		11
#define NR_removexattr		14
#define O_DIRECTORY_C		0x4000
#define ST_MODE_AT		16
#else
#define NR_mkdirat		258
#define NR_symlinkat		266
#define NR_linkat		265
#define NR_statfs		137
#define NR_fstatfs		138
#define NR_truncate		76
#define NR_ftruncate		77
#define NR_fallocate		285
#define NR_chdir		80
#define NR_fchdir		81
#define NR_fchmod		91
#define NR_fchmodat		268
#define NR_fchown		93
#define NR_sendfile		40
#define NR_readlinkat		267
#define NR_newfstatat		262
#define NR_fsync		74
#define NR_utimensat		280
#define NR_umask		95
#define NR_copy_file_range	326
#define NR_statx		332
#define NR_setxattr		188
#define NR_getxattr		191
#define NR_listxattr		194
#define NR_removexattr		197
#define O_DIRECTORY_C		0x10000
#define ST_MODE_AT		24
#endif
#define O_RDWR_C		0x2
#define AT_EMPTY_PATH_C		0x1000
#define AT_REMOVEDIR_C		0x200
#define UTIME_OMIT_C		0x3FFFFFFEL

static unsigned char fst[256];

/* What stat tells of dirfd and path ("" with AT_EMPTY_PATH: dirfd itself): its size, *p_mode and *p_mtime; -1 for none */
static sl st_of( int dirfd, const char *path, unsigned *p_mode, sl *p_mtime )
{
	if ( sc4(NR_newfstatat, dirfd, path, fst, path[0] == 0 ? AT_EMPTY_PATH_C : 0) != 0 ) return -1;
	*p_mode = *(unsigned *)( fst + ST_MODE_AT );
	*p_mtime = *(sl *)( fst + 88 );
	return *(sl *)( fst + 48 );
}

/*
 * files: in a box of /tmp opened as a directory, the calls by it (*at
 * with a dirfd, fchdir, AT_EMPTY_PATH); a file's size cut and grown
 * (ftruncate, truncate, fallocate), fsync, its bits (fchmod, fchmodat),
 * its owner asked for (fchown), its time set (utimensat), statx, bytes
 * moved by the kernel (copy_file_range, sendfile to a pipe), link, a
 * symbolic link made and read (symlink, readlink), statfs, umask,
 * and no extended attributes; "files ok"
 */
static void t_files( void )
{
	struct ts tm[2];
	char	b[64];
	unsigned mode = 0;
	sl	mt = 0, off, r;
	int	dfd, fd, fd2, p[2];

	r = sc3(NR_mkdirat, AT_FDCWD, "/tmp/lxf_d", 0755);
	CHECK(800, r == 0 || r == -17);					/* EEXIST */
	dfd = (int)sc4(NR_openat, AT_FDCWD, "/tmp/lxf_d", O_RDONLY | O_DIRECTORY_C | O_CLOEXEC, 0);
	CHECK(801, dfd >= 0);
	fd = (int)sc4(NR_openat, dfd, "a", O_RDWR_C | O_CREAT_C | O_TRUNC_C | O_CLOEXEC, 0644);
	CHECK(802, fd >= 0);
	CHECK(803, sc3(NR_write, fd, "hello", 5) == 5);
	CHECK(804, sc2(NR_ftruncate, fd, 4) == 0 && st_of(fd, "", &mode, &mt) == 4);
	CHECK(805, sc2(NR_truncate, "/tmp/lxf_d/a", 2) == 0 && st_of(dfd, "a", &mode, &mt) == 2);
	CHECK(806, sc4(NR_fallocate, fd, 0, 0, 100) == 0 && st_of(fd, "", &mode, &mt) == 100);
	CHECK(807, sc1(NR_fsync, fd) == 0);
	CHECK(808, sc2(NR_fchmod, fd, 0600) == 0 && st_of(dfd, "a", &mode, &mt) >= 0 && ( mode & 0777 ) == 0600);
	CHECK(809, sc4(NR_fchmodat, dfd, "a", 0644, 0) == 0 && st_of(dfd, "a", &mode, &mt) >= 0 && ( mode & 0777 ) == 0644);
	tm[0].sec = 0;
	tm[0].nsec = UTIME_OMIT_C;
	tm[1].sec = 1000000000;
	tm[1].nsec = 0;
	/* the time of modification set, the time of access left */
	CHECK(810, sc4(NR_utimensat, dfd, "a", tm, 0) == 0 && st_of(dfd, "a", &mode, &mt) >= 0 && mt == 1000000000);
	CHECK(811, sc6(NR_statx, dfd, (sl)"a", 0, 0x7FF, (sl)fst, 0) == 0);
	CHECK(812, *(sl *)( fst + 40 ) == 100 && ( *(unsigned short *)( fst + 28 ) & 0777 ) == 0644
		   && *(sl *)( fst + 112 ) == mt);
	CHECK(813, sc6(NR_statx, fd, (sl)"", AT_EMPTY_PATH_C, 0x7FF, (sl)fst, 0) == 0 && *(sl *)( fst + 40 ) == 100);
	CHECK(814, sc3(NR_fchown, fd, -1, -1) == 0 && sc3(NR_fchown, fd, 12345, -1) == -1);	/* EPERM */

	/* bytes moved by the kernel: from an offset given, to a file and to a pipe */
	CHECK(815, sc2(NR_ftruncate, fd, 0) == 0 && sc3(NR_lseek, fd, 0, 0) == 0 && sc3(NR_write, fd, "copyme", 6) == 6);
	fd2 = (int)sc4(NR_openat, dfd, "b", O_RDWR_C | O_CREAT_C | O_TRUNC_C | O_CLOEXEC, 0644);
	CHECK(816, fd2 >= 0);
	off = 0;
	CHECK(817, sc6(NR_copy_file_range, fd, (sl)&off, fd2, 0, 6, 0) == 6 && off == 6);
	CHECK(818, sc3(NR_lseek, fd, 0, 1) == 6);			/* its own offset as it was */
	CHECK(819, sc3(NR_lseek, fd2, 0, 0) == 0 && sc3(NR_read, fd2, b, 6) == 6 && b[0] == 'c' && b[5] == 'e');
	sc1(NR_close, fd2);
	CHECK(820, sc2(NR_pipe2, p, O_CLOEXEC) == 0);
	off = 2;
	CHECK(821, sc4(NR_sendfile, p[1], fd, &off, 4) == 4 && off == 6);
	CHECK(822, sc3(NR_read, p[0], b, sizeof(b)) == 4 && b[0] == 'p' && b[3] == 'e');
	sc1(NR_close, p[0]);
	sc1(NR_close, p[1]);

	/* names: a second one where the volume has them, a symbolic link (a link object, design 7.2) */
	r = sc6(NR_linkat, dfd, (sl)"a", dfd, (sl)"c", 0, 0);
	CHECK(823, r == 0 || r == -1 || r == -18);			/* EPERM, EXDEV */
	CHECK(824, sc3(NR_symlinkat, "a", dfd, "s") == 0 && sc4(NR_readlinkat, dfd, "s", b, sizeof(b)) == 1 && b[0] == 'a');
	CHECK(825, sc4(NR_readlinkat, dfd, "a", b, sizeof(b)) == -22);	/* EINVAL: not a link */
	CHECK(826, sc4(NR_readlinkat, dfd, "nosuch", b, sizeof(b)) == -2);	/* ENOENT */

	/* the volume, the working directory by a descriptor, the mask, the attributes */
	CHECK(827, sc2(NR_statfs, "/tmp", fst) == 0 && *(sl *)( fst + 8 ) > 0);
	CHECK(828, sc2(NR_fstatfs, fd, fst) == 0 && *(sl *)( fst + 8 ) > 0);
	CHECK(829, st_of(dfd, "", &mode, &mt) >= 0 && ( mode & 0170000 ) == 0040000);
	CHECK(830, sc1(NR_fchdir, dfd) == 0 && sc2(NR_getcwd, b, sizeof(b)) > 0 && seq(b, "/tmp/lxf_d"));
	fd2 = (int)sc4(NR_openat, AT_FDCWD, "b", O_RDONLY | O_CLOEXEC, 0);
	CHECK(831, fd2 >= 0);
	sc1(NR_close, fd2);

	/* the start kept as the directory itself: renamed, dirfd, the working directory and getcwd follow it */
	CHECK(837, sc6(NR_renameat2, AT_FDCWD, (sl)"/tmp/lxf_d", AT_FDCWD, (sl)"/tmp/lxf_e", 0, 0) == 0);
	fd2 = (int)sc4(NR_openat, dfd, "b", O_RDONLY | O_CLOEXEC, 0);
	CHECK(838, fd2 >= 0);
	sc1(NR_close, fd2);
	CHECK(839, sc2(NR_getcwd, b, sizeof(b)) > 0 && seq(b, "/tmp/lxf_e"));
	fd2 = (int)sc4(NR_openat, AT_FDCWD, "b", O_RDONLY | O_CLOEXEC, 0);
	CHECK(840, fd2 >= 0);
	sc1(NR_close, fd2);
	CHECK(841, sc6(NR_renameat2, AT_FDCWD, (sl)"/tmp/lxf_e", AT_FDCWD, (sl)"/tmp/lxf_d", 0, 0) == 0
		   && sc2(NR_getcwd, b, sizeof(b)) > 0 && seq(b, "/tmp/lxf_d"));
	CHECK(832, sc1(NR_umask, 077) == 022 && sc1(NR_umask, 022) == 077);
	/* extended attributes of the user's namespace: set, read, listed, taken out (ENODATA 61, EOPNOTSUPP 95) */
	CHECK(833, sc4(NR_getxattr, "/tmp/lxf_d/a", "user.x", b, 16) == -61);
	CHECK(833, sc6(NR_setxattr, (sl)"/tmp/lxf_d/a", (sl)"user.x", (sl)"v1z", 3, 0, 0) == 0);
	CHECK(833, sc4(NR_getxattr, "/tmp/lxf_d/a", "user.x", 0, 0) == 3);
	CHECK(833, sc4(NR_getxattr, "/tmp/lxf_d/a", "user.x", b, 16) == 3 && b[0] == 'v' && b[2] == 'z');
	CHECK(833, sc3(NR_listxattr, "/tmp/lxf_d/a", b, sizeof(b)) == 7 && seq(b, "user.x"));
	CHECK(833, sc6(NR_setxattr, (sl)"/tmp/lxf_d/a", (sl)"trusted.x", (sl)"v", 1, 0, 0) == -95);
	CHECK(833, sc2(NR_removexattr, "/tmp/lxf_d/a", "user.x") == 0);
	CHECK(833, sc4(NR_getxattr, "/tmp/lxf_d/a", "user.x", b, 16) == -61);
	CHECK(834, sc4(NR_openat, 999, "a", O_RDONLY, 0) == -9);	/* EBADF: no such dirfd */
	CHECK(835, sc4(NR_openat, fd, "x", O_RDONLY, 0) < 0);		/* a file's descriptor as dirfd */

	sc1(NR_close, fd);
	sc3(NR_unlinkat, dfd, "a", 0);
	sc3(NR_unlinkat, dfd, "b", 0);
	sc3(NR_unlinkat, dfd, "c", 0);
	sc3(NR_unlinkat, dfd, "s", 0);
	sc1(NR_close, dfd);
	CHECK(836, sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxf_d", AT_REMOVEDIR_C) == 0);
	/* the working directory taken out: no path names it, as Linux says */
	CHECK(842, sc2(NR_getcwd, b, sizeof(b)) == -2);			/* ENOENT */
	CHECK(843, sc1(NR_chdir, "/") == 0 && sc2(NR_getcwd, b, sizeof(b)) == 2 && seq(b, "/"));
	/* realpath's way: a descriptor's link in /proc names its file now */
	fd = (int)sc4(NR_openat, AT_FDCWD, "/tmp", O_RDONLY, 0);
	{
		char	lk[32] = "/proc/self/fd/";
		int	k = 14, v = fd, nd = 0;
		char	dg[12];

		do { dg[nd++] = (char)( '0' + v % 10 ); v /= 10; } while ( v > 0 );
		while ( nd > 0 ) lk[k++] = dg[--nd];
		lk[k] = 0;
		for ( k = 0; k < (int)sizeof(b); k++ ) b[k] = 0;
		CHECK(844, fd >= 0 && sc4(NR_readlinkat, AT_FDCWD, lk, b, sizeof(b)) == 4 && seq(b, "/tmp"));
	}
	sc1(NR_close, fd);
	out("files ok\n");
}

/*
 * hlink: in dir, a read-only file made in one directory, given a second
 * name (the same, and another) in other directories, its first name and
 * its directory then taken out, as git moves the objects it received;
 * the names left lead to it, with its bytes; "hlink ok"
 */
static char hl_p[8][160];

static const char *hl_path( int k, const char *dir, const char *rest )
{
	char	*d = hl_p[k];
	int	i = 0, j;

	for ( j = 0; dir[j] != 0 && i < 100; j++ ) d[i++] = dir[j];
	for ( j = 0; rest[j] != 0 && i < 159; j++ ) d[i++] = rest[j];
	d[i] = 0;
	return d;
}

static void t_hlink( const char *dir )
{
	char	b[8];
	int	fd, i;

	static const char *const tidy[] = { "/hl_o/ad/f", "/hl_o/ad/g", "/hl_q/ad/f", "/hl_q/ad/t" };
	static const char *const tidyd[] = { "/hl_q/ad", "/hl_q", "/hl_o/ad", "/hl_o" };

	for ( i = 0; i < 4; i++ ) sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, tidy[i]), 0);
	for ( i = 0; i < 4; i++ ) sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, tidyd[i]), AT_REMOVEDIR_C);
	CHECK(850, sc3(NR_mkdirat, AT_FDCWD, hl_path(0, dir, "/hl_q"), 0755) == 0);
	CHECK(851, sc3(NR_mkdirat, AT_FDCWD, hl_path(0, dir, "/hl_q/ad"), 0755) == 0);
	CHECK(852, sc3(NR_mkdirat, AT_FDCWD, hl_path(0, dir, "/hl_o"), 0755) == 0);
	fd = (int)sc4(NR_openat, AT_FDCWD, hl_path(0, dir, "/hl_q/ad/t"), O_RDWR_C | O_CREAT_C | 0x80 | O_CLOEXEC, 0444);
	CHECK(853, fd >= 0);
	CHECK(854, sc3(NR_write, fd, "obj1", 4) == 4);
	sc1(NR_close, fd);
	/* the same directory, another name: the temporary name to the final one */
	CHECK(855, sc6(NR_linkat, AT_FDCWD, (sl)hl_path(0, dir, "/hl_q/ad/t"), AT_FDCWD, (sl)hl_path(1, dir, "/hl_q/ad/f"), 0, 0) == 0);
	CHECK(856, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_q/ad/t"), 0) == 0);
	CHECK(857, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/hl_q/ad/f"), fst, 0) == 0);
	/* another directory, made for it, the same name */
	CHECK(858, sc3(NR_mkdirat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad"), 0755) == 0);
	CHECK(859, sc6(NR_linkat, AT_FDCWD, (sl)hl_path(0, dir, "/hl_q/ad/f"), AT_FDCWD, (sl)hl_path(1, dir, "/hl_o/ad/f"), 0, 0) == 0);
	CHECK(860, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/f"), fst, 0) == 0);
	CHECK(861, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_q/ad/f"), 0) == 0);
	CHECK(862, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/f"), fst, 0) == 0);
	CHECK(863, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_q/ad"), AT_REMOVEDIR_C) == 0);
	CHECK(864, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_q"), AT_REMOVEDIR_C) == 0);
	CHECK(865, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/f"), fst, 0) == 0);
	fd = (int)sc4(NR_openat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/f"), O_RDONLY | O_CLOEXEC, 0);
	CHECK(866, fd >= 0 && sc3(NR_read, fd, b, sizeof(b)) == 4 && b[0] == 'o' && b[3] == '1');
	sc1(NR_close, fd);
	/* a second name there, the first taken out: the second leads to it */
	CHECK(867, sc6(NR_linkat, AT_FDCWD, (sl)hl_path(0, dir, "/hl_o/ad/f"), AT_FDCWD, (sl)hl_path(1, dir, "/hl_o/ad/g"), 0, 0) == 0);
	CHECK(868, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/f"), 0) == 0);
	CHECK(869, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/g"), fst, 0) == 0);
	CHECK(870, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/f"), fst, 0) == -2);
	CHECK(871, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad/g"), 0) == 0);
	CHECK(872, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_o/ad"), AT_REMOVEDIR_C) == 0);
	CHECK(873, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/hl_o"), AT_REMOVEDIR_C) == 0);
	out("hlink ok\n");
}

/*
 * ronames: in dir, read-only (0444) files renamed in their box and into
 * another, a second name made and the first taken out, and taken out,
 * as Linux lets anyone who may write the directory; in a box that may
 * not be written (0555), rename and unlink EACCES. One file is left,
 * named dir/ro_kept, for the caller to look at; "ronames ok"
 */
static void t_ronames( const char *dir )
{
	static const char *const tidy[] = { "/ro_a", "/ro_b", "/ro_s/c", "/ro_s/d", "/ro_n/e", "/ro_n/f", "/ro_kept" };
	static const char *const tidyd[] = { "/ro_s", "/ro_n" };
	int	fd, i;

	sc4(NR_fchmodat, AT_FDCWD, hl_path(0, dir, "/ro_n"), 0755, 0);
	for ( i = 0; i < 7; i++ ) sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, tidy[i]), 0);
	for ( i = 0; i < 2; i++ ) sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, tidyd[i]), AT_REMOVEDIR_C);
	fd = (int)sc4(NR_openat, AT_FDCWD, hl_path(0, dir, "/ro_a"), O_RDWR_C | O_CREAT_C | 0x80 | O_CLOEXEC, 0444);
	CHECK(880, fd >= 0 && sc3(NR_write, fd, "ro", 2) == 2);
	sc1(NR_close, fd);
	/* in its box, then into another */
	CHECK(881, sc6(NR_renameat2, AT_FDCWD, (sl)hl_path(0, dir, "/ro_a"), AT_FDCWD, (sl)hl_path(1, dir, "/ro_b"), 0, 0) == 0);
	CHECK(882, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/ro_b"), fst, 0) == 0
		   && sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/ro_a"), fst, 0) == -2);
	CHECK(883, sc3(NR_mkdirat, AT_FDCWD, hl_path(0, dir, "/ro_s"), 0755) == 0);
	CHECK(884, sc6(NR_renameat2, AT_FDCWD, (sl)hl_path(0, dir, "/ro_b"), AT_FDCWD, (sl)hl_path(1, dir, "/ro_s/c"), 0, 0) == 0);
	CHECK(885, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/ro_s/c"), fst, 0) == 0);
	/* a second name, the first taken out: the object takes the second as its own */
	CHECK(886, sc6(NR_linkat, AT_FDCWD, (sl)hl_path(0, dir, "/ro_s/c"), AT_FDCWD, (sl)hl_path(1, dir, "/ro_s/d"), 0, 0) == 0);
	CHECK(887, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/ro_s/c"), 0) == 0);
	CHECK(888, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/ro_s/d"), fst, 0) == 0
		   && sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/ro_s/c"), fst, 0) == -2);
	CHECK(889, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/ro_s/d"), 0) == 0);
	CHECK(890, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/ro_s"), AT_REMOVEDIR_C) == 0);
	/* a box that may not be written: its names stay */
	CHECK(891, sc3(NR_mkdirat, AT_FDCWD, hl_path(0, dir, "/ro_n"), 0755) == 0);
	fd = (int)sc4(NR_openat, AT_FDCWD, hl_path(0, dir, "/ro_n/e"), O_RDWR_C | O_CREAT_C | 0x80 | O_CLOEXEC, 0444);
	CHECK(892, fd >= 0);
	sc1(NR_close, fd);
	CHECK(893, sc4(NR_fchmodat, AT_FDCWD, hl_path(0, dir, "/ro_n"), 0555, 0) == 0);
	CHECK(894, sc6(NR_renameat2, AT_FDCWD, (sl)hl_path(0, dir, "/ro_n/e"), AT_FDCWD, (sl)hl_path(1, dir, "/ro_n/f"), 0, 0) == -13);
	CHECK(895, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/ro_n/e"), 0) == -13);
	CHECK(896, sc4(NR_newfstatat, AT_FDCWD, hl_path(0, dir, "/ro_n/e"), fst, 0) == 0);
	CHECK(897, sc4(NR_fchmodat, AT_FDCWD, hl_path(0, dir, "/ro_n"), 0755, 0) == 0);
	CHECK(898, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/ro_n/e"), 0) == 0);
	CHECK(899, sc3(NR_unlinkat, AT_FDCWD, hl_path(0, dir, "/ro_n"), AT_REMOVEDIR_C) == 0);
	/* left for the caller: a read-only file of the person's */
	fd = (int)sc4(NR_openat, AT_FDCWD, hl_path(0, dir, "/ro_kept"), O_RDWR_C | O_CREAT_C | 0x80 | O_CLOEXEC, 0444);
	CHECK(900, fd >= 0);
	sc1(NR_close, fd);
	out("ronames ok\n");
}

#if defined(__aarch64__)
#define NR_dup3_FC		24
#define NR_fcntl_FC		25
#else
#define NR_dup3_FC		292
#define NR_fcntl_FC		72
#endif

/*
 * fdclose: descriptors of every kind opened (a pipe, a box, an eventfd,
 * numbers far up), then those /proc/self/fd lists closed but 0, 1, 2:
 * every one is closed after, none missed by the list
 */
static void t_fdclose( void )
{
	static unsigned char b[2048];
	static int got[256];
	int p[2];
	sl dfd, n, k, r;
	int ng = 0, i, left = 0;

	CHECK(5000, sc2(NR_pipe2, p, 0) == 0);
	CHECK(5001, sc4(NR_openat, AT_FDCWD, "/tmp", O_RDONLY | O_DIRECTORY_C, 0) >= 0);
	CHECK(5002, sc2(NR_eventfd2, 0, 0) >= 0);
	CHECK(5003, sc3(NR_dup3_FC, p[0], 40, 0) == 40);
	CHECK(5004, sc3(NR_dup3_FC, p[1], 61, 0) == 61);
	dfd = sc4(NR_openat, AT_FDCWD, "/proc/self/fd", O_RDONLY | O_DIRECTORY_C | O_CLOEXEC, 0);
	CHECK(5005, dfd >= 0);
	while ( ( n = sc3(NR_getdents64, dfd, b, sizeof(b)) ) > 0 ) {
		for ( k = 0; k < n; ) {
			unsigned short reclen = *(unsigned short *)( b + k + 16 );
			const char *nm = (const char *)( b + k + 19 );

			if ( nm[0] >= '0' && nm[0] <= '9' && ng < 256 ) got[ng++] = (int)num(nm);
			k += reclen;
		}
	}
	CHECK(5006, n == 0);
	sc1(NR_close, dfd);
	for ( i = 0; i < ng; i++ ) {
		if ( got[i] > 2 && got[i] != dfd ) sc1(NR_close, got[i]);
	}
	for ( i = 3; i < 128; i++ ) {
		r = sc3(NR_fcntl_FC, i, 1, 0);		/* F_GETFD: EBADF once closed */
		if ( r >= 0 ) {
			out("fdclose left ");
			outn(i);
			out("\n");
			left++;
		}
	}
	CHECK(5007, left == 0);
	CHECK(5008, ng >= 8);
	out("fdclose ok ");
	outn(ng);
	out("\n");
}

/*
 * procfd: a tree made and walked a step at a time through the links of
 * /proc to open directories, as a program that will not follow a link
 * another put in its way does: open O_PATH|O_DIRECTORY, readlink of
 * /proc/self/fd/N to see the path, mkdir and open of /proc/self/fd/N/name
 * (O_NOFOLLOW), a file made O_CREAT|O_EXCL there, statx of it by the
 * descriptor (AT_EMPTY_PATH) and by name. The other calls that take a
 * path, the other spellings (/proc/thread-self, /proc/<pid>, /dev/fd),
 * a start renamed after it was opened, and ENOTDIR through a file's
 * descriptor. Each step says what it got; "procfd ok" at the end, else
 * the number of the first step that went wrong.
 */
#if defined(__aarch64__)
#define O_NOFOLLOW_C		0x8000
#else
#define O_NOFOLLOW_C		0x20000
#endif
#define O_PATH_C		0x200000
#define O_EXCL_PF		0x80
#define AT_SYMLINK_NOFOLLOW_C	0x100
#define STX_NLINK		16
#define STX_MODE		28
#define STX_INO			32
#define STX_DEV_MAJ		136
#define STX_DEV_MIN		140
#if defined(__aarch64__)
#define ST_NLINK_GET(b)		( *(unsigned *)( (b) + 20 ) )
#else
#define ST_NLINK_GET(b)		( *(ul *)( (b) + 16 ) )
#endif

static int pf_bad;

static void pf_step( int n, sl r, int ok )
{
	out("procfd ");
	outn(n);
	out(" = ");
	outn(r);
	out(ok ? "\n" : " wrong\n");
	if ( !ok && pf_bad == 0 ) pf_bad = n;
}

/* "<head><fd>/<tail>" into b */
static const char *pf_path( char *b, const char *head, sl fd, const char *tail )
{
	char	dg[24];
	int	k = 0, nd = 0;

	while ( *head != 0 ) b[k++] = *head++;
	do { dg[nd++] = (char)( '0' + fd % 10 ); fd /= 10; } while ( fd > 0 );
	while ( nd > 0 ) b[k++] = dg[--nd];
	if ( tail != 0 ) {
		b[k++] = '/';
		while ( *tail != 0 ) b[k++] = *tail++;
	}
	b[k] = 0;
	return b;
}

/* readlink of /proc/self/fd/fd is want */
static sl pf_link_is( sl fd, const char *want )
{
	char	p[64], b[128];
	sl	n, i;

	for ( i = 0; i < (sl)sizeof(b); i++ ) b[i] = 0;
	n = sc4(NR_readlinkat, AT_FDCWD, pf_path(p, "/proc/self/fd/", fd, 0), b, sizeof(b) - 1);
	if ( n < 0 ) return n;
	if ( !seq(b, want) ) {
		out("procfd link ");
		out(b);
		out("\n");
		return -1000;
	}
	return n;
}

#if defined(__aarch64__)
#define NR_getpriority_P	141
#define NR_setpriority_P	140
#define NR_syslog_P		116
#define NR_dup3_P		24
#else
#define NR_getpriority_P	140
#define NR_setpriority_P	141
#define NR_syslog_P		103
#define NR_dup3_P		292
#endif
#define ST_INO_P		8

static void t_prio( sl other )
{
	static char b[256];
	char c;

	CHECK(5100, sc3(NR_read, 0, &c, 1) == 1);	/* the credentials are set by now */
	CHECK(5101, sc2(NR_getpriority_P, 0, 0) == 20);
	CHECK(5102, sc3(NR_setpriority_P, 0, 0, 5) == 0);
	CHECK(5103, sc2(NR_getpriority_P, 0, 0) == 15);
	CHECK(5104, sc3(NR_setpriority_P, 0, 0, 2) == -13);		/* EACCES: lower only for an administrator */
	CHECK(5105, sc3(NR_setpriority_P, 0, 0, 10) == 0);
	CHECK(5106, sc2(NR_getpriority_P, 0, 0) == 10);
	CHECK(5107, sc2(NR_getpriority_P, 1, 0) == 10);			/* PRIO_PGRP: its own group */
	CHECK(5108, sc2(NR_getpriority_P, 2, 0) == 10);			/* PRIO_USER: its user's processes */
	CHECK(5109, sc3(NR_setpriority_P, 0, other, 19) == -3);	/* another's: not there for it */
	CHECK(5110, sc2(NR_getpriority_P, 0, other) == -3);
	CHECK(5111, sc3(NR_setpriority_P, 3, 0, 0) == -22);		/* no such set */
	CHECK(5112, sc3(NR_syslog_P, 10, 0, 0) == -1);			/* EPERM: the kernel's log */
	CHECK(5113, sc3(NR_syslog_P, 3, b, sizeof(b)) == -1);
	CHECK(5114, sc3(NR_syslog_P, 5, 0, 0) == -1);
	out("prio ok\n");
}

/* "pipe:[<ino>]" into b */
static void pipe_name( char *b, ul ino )
{
	char	d[24];
	int	k = 0, n = 0;

	for ( ; "pipe:["[k] != 0; k++ ) b[k] = "pipe:["[k];
	do { d[n++] = (char)( '0' + ino % 10 ); ino /= 10; } while ( ino != 0 );
	while ( n > 0 ) b[k++] = d[--n];
	b[k++] = ']';
	b[k] = 0;
}

/*
 * A pipe's number: fstat's st_ino of both ends the same, another pipe's
 * another; readlink of /proc/self/fd/N and of /proc/<pid>/fd/N "pipe:[ino]"
 */
static void t_pipeino( void )
{
	static unsigned char st[256];
	char	want[64], p[64], b[128];
	int	a[2], z[2];
	ul	ino;
	sl	n, me = sc1(NR_getpid, 0);

	CHECK(5200, sc2(NR_pipe2, a, 0) == 0 && sc2(NR_pipe2, z, 0) == 0);
	CHECK(5201, sc2(NR_fstat, a[0], st) == 0);
	ino = *(ul *)( st + ST_INO_P );
	CHECK(5202, ino != 0 && sc2(NR_fstat, a[1], st) == 0 && *(ul *)( st + ST_INO_P ) == ino);
	CHECK(5203, sc2(NR_fstat, z[0], st) == 0 && *(ul *)( st + ST_INO_P ) != ino);
	CHECK(5204, sc3(NR_dup3_P, a[1], 50, 0) == 50);
	pipe_name(want, ino);
	CHECK(5205, pf_link_is(a[0], want) > 0);
	CHECK(5206, pf_link_is(50, want) > 0);
	for ( n = 0; n < (sl)sizeof(b); n++ ) b[n] = 0;
	n = sc4(NR_readlinkat, AT_FDCWD, pf_path(p, "/proc/", me, "fd/50"), b, sizeof(b) - 1);
	CHECK(5207, n > 0 && seq(b, want));
	CHECK(5208, pf_link_is(z[0], want) == -1000);
	out("pipeino ");
	out(want);
	out("\npipeino ok\n");
}

/* statx of dirfd and path into b */
static sl pf_statx( int dirfd, const char *path, int flags, unsigned char *b )
{
	return sc6(NR_statx, dirfd, (sl)path, flags, 0x7FF, (sl)b, 0);
}

/* Whether two statx tell the same dev, ino, mode and nlink */
static int pf_same_stx( const unsigned char *a, const unsigned char *b )
{
	return *(const unsigned *)( a + STX_DEV_MAJ ) == *(const unsigned *)( b + STX_DEV_MAJ )
	    && *(const unsigned *)( a + STX_DEV_MIN ) == *(const unsigned *)( b + STX_DEV_MIN )
	    && *(const ul *)( a + STX_INO ) == *(const ul *)( b + STX_INO )
	    && *(const unsigned short *)( a + STX_MODE ) == *(const unsigned short *)( b + STX_MODE )
	    && *(const unsigned *)( a + STX_NLINK ) == *(const unsigned *)( b + STX_NLINK );
}

/* Whether two struct stat tell the same dev, ino, mode and nlink */
static int pf_same_st( const unsigned char *a, const unsigned char *b )
{
	return *(const ul *)a == *(const ul *)b && *(const ul *)( a + 8 ) == *(const ul *)( b + 8 )
	    && *(const unsigned *)( a + ST_MODE_AT ) == *(const unsigned *)( b + ST_MODE_AT )
	    && ST_NLINK_GET(a) == ST_NLINK_GET(b);
}

static void t_procfd( void )
{
	static unsigned char s1[256], s2[256];
	char	p[128], q[128], b[64];
	sl	r, top, d1, d2, f, f2, me = sc1(NR_getpid, 0);

	/* what an earlier run left */
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x/tasks/a.output", 0);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x/tasks/b.output", 0);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x/tasks/c", 0);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x/tasks/s", 0);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x/lnk", 0);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x/tasks", AT_REMOVEDIR_C);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-y/tasks", AT_REMOVEDIR_C);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-x", AT_REMOVEDIR_C);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf/-U-y", AT_REMOVEDIR_C);
	r = sc3(NR_mkdirat, AT_FDCWD, "/tmp/lxpf", 0777);
	pf_step(4000, r, r == 0 || r == -17);

	/* 1, 2: the top opened O_PATH|O_DIRECTORY, its link read */
	top = sc4(NR_openat, AT_FDCWD, "/tmp/lxpf", O_PATH_C | O_DIRECTORY_C | O_CLOEXEC, 0);
	pf_step(4001, top, top >= 0);
	r = pf_link_is(top, "/tmp/lxpf");
	pf_step(4002, r, r > 0);

	/* 3, 4, 5: a box made through the link, opened O_NOFOLLOW|O_PATH|O_DIRECTORY, its link read */
	r = sc3(NR_mkdirat, AT_FDCWD, pf_path(p, "/proc/self/fd/", top, "-U-x"), 0777);
	pf_step(4003, r, r == 0);
	d1 = sc4(NR_openat, AT_FDCWD, p, O_NOFOLLOW_C | O_PATH_C | O_DIRECTORY_C | O_CLOEXEC, 0);
	pf_step(4004, d1, d1 >= 0);
	r = pf_link_is(d1, "/tmp/lxpf/-U-x");
	pf_step(4005, r, r > 0);

	/* 6: one more step down */
	r = sc3(NR_mkdirat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d1, "tasks"), 0777);
	pf_step(4006, r, r == 0);
	r = sc3(NR_mkdirat, AT_FDCWD, p, 0777);
	pf_step(4007, r, r == -17);					/* EEXIST */
	d2 = sc4(NR_openat, AT_FDCWD, p, O_NOFOLLOW_C | O_PATH_C | O_DIRECTORY_C | O_CLOEXEC, 0);
	pf_step(4008, d2, d2 >= 0);
	r = pf_link_is(d2, "/tmp/lxpf/-U-x/tasks");
	pf_step(4009, r, r > 0);
	/* a link put in the way: O_NOFOLLOW|O_PATH|O_DIRECTORY will not go through it */
	r = sc3(NR_symlinkat, "tasks", AT_FDCWD, pf_path(q, "/proc/self/fd/", d1, "lnk"));
	pf_step(4050, r, r == 0);
	r = sc4(NR_openat, AT_FDCWD, q, O_NOFOLLOW_C | O_PATH_C | O_DIRECTORY_C | O_CLOEXEC, 0);
	pf_step(4051, r, r == -20);
	if ( r >= 0 ) sc1(NR_close, r);
	r = sc3(NR_unlinkat, AT_FDCWD, q, 0);
	pf_step(4052, r, r == 0);

	/* 7: the output file: statx (none yet), O_CREAT|O_EXCL|O_NOFOLLOW, statx of the descriptor */
	r = pf_statx(AT_FDCWD, pf_path(p, "/proc/self/fd/", d2, "a.output"), AT_SYMLINK_NOFOLLOW_C, s1);
	pf_step(4010, r, r == -2);					/* ENOENT */
	f = sc4(NR_openat, AT_FDCWD, p, O_RDWR_C | O_CREAT_C | O_EXCL_PF | O_NOFOLLOW_C | O_CLOEXEC, 0600);
	pf_step(4011, f, f >= 0);
	r = sc4(NR_openat, AT_FDCWD, p, O_RDWR_C | O_CREAT_C | O_EXCL_PF | O_NOFOLLOW_C | O_CLOEXEC, 0600);
	pf_step(4012, r, r == -17);
	r = pf_statx((int)f, "", AT_EMPTY_PATH_C, s1);
	pf_step(4013, r, r == 0 && ( *(unsigned short *)( s1 + STX_MODE ) & 0170000 ) == 0100000);
	r = pf_statx(AT_FDCWD, p, AT_SYMLINK_NOFOLLOW_C, s2);
	pf_step(4014, r, r == 0 && pf_same_stx(s1, s2));
	r = pf_statx(AT_FDCWD, "/tmp/lxpf/-U-x/tasks/a.output", 0, s2);
	pf_step(4015, r, r == 0 && pf_same_stx(s1, s2));
	r = sc3(NR_write, f, "out", 3);
	pf_step(4016, r, r == 3);

	/* the same thing told alike by every way of asking: a directory by an O_PATH descriptor, by name, by fstat */
	r = pf_statx((int)d2, "", AT_EMPTY_PATH_C, s1);
	pf_step(4017, r, r == 0 && ( *(unsigned short *)( s1 + STX_MODE ) & 0170000 ) == 0040000);
	r = pf_statx(AT_FDCWD, "/tmp/lxpf/-U-x/tasks", 0, s2);
	pf_step(4018, r, r == 0 && pf_same_stx(s1, s2));
	r = pf_statx((int)d1, "tasks", 0, s2);
	pf_step(4019, r, r == 0 && pf_same_stx(s1, s2));
	r = sc2(NR_fstat, d2, s1);
	pf_step(4020, r, r == 0);
	r = sc4(NR_newfstatat, AT_FDCWD, "/tmp/lxpf/-U-x/tasks", s2, 0);
	pf_step(4021, r, r == 0 && pf_same_st(s1, s2));
	r = sc4(NR_newfstatat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d1, "tasks"), s2, 0);
	pf_step(4022, r, r == 0 && pf_same_st(s1, s2));
	r = sc2(NR_fstat, f, s1);
	pf_step(4023, r, r == 0);
	r = sc4(NR_newfstatat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d2, "a.output"), s2, AT_SYMLINK_NOFOLLOW_C);
	pf_step(4024, r, r == 0 && pf_same_st(s1, s2));

	/* the other calls that take a path */
	r = sc3(NR_faccessat_U, AT_FDCWD, p, 6);
	pf_step(4025, r, r == 0);
	r = sc4(NR_utimensat, AT_FDCWD, p, 0, 0);
	pf_step(4026, r, r == 0);
	r = sc3(NR_symlinkat, "a.output", AT_FDCWD, pf_path(q, "/proc/self/fd/", d2, "s"));
	pf_step(4027, r, r == 0);
	r = sc4(NR_readlinkat, AT_FDCWD, q, b, sizeof(b));
	pf_step(4028, r, r == 8 && b[0] == 'a' && b[7] == 't');
	r = sc4(NR_renameat2, AT_FDCWD, p, AT_FDCWD, pf_path(q, "/proc/self/fd/", d2, "b.output"));
	pf_step(4029, r, r == 0);
	r = pf_statx(AT_FDCWD, "/tmp/lxpf/-U-x/tasks/b.output", 0, s2);
	pf_step(4030, r, r == 0);

	/* the other spellings of the link */
	f2 = sc4(NR_openat, AT_FDCWD, pf_path(p, "/proc/thread-self/fd/", d2, "b.output"), O_RDONLY | O_CLOEXEC, 0);
	pf_step(4031, f2, f2 >= 0);
	if ( f2 >= 0 ) sc1(NR_close, f2);
	pf_path(q, "/proc/", me, "fd/");
	f2 = sc4(NR_openat, AT_FDCWD, pf_path(p, q, d2, "b.output"), O_RDONLY | O_CLOEXEC, 0);
	pf_step(4032, f2, f2 >= 0);
	if ( f2 >= 0 ) sc1(NR_close, f2);
	f2 = sc4(NR_openat, AT_FDCWD, pf_path(p, "/dev/fd/", d2, "b.output"), O_RDONLY | O_CLOEXEC, 0);
	pf_step(4033, f2, f2 >= 0);
	if ( f2 >= 0 ) sc1(NR_close, f2);
	/* through a descriptor that is not of a directory: ENOTDIR */
	r = sc4(NR_openat, AT_FDCWD, pf_path(p, "/proc/self/fd/", f, "x"), O_RDONLY | O_CLOEXEC, 0);
	pf_step(4034, r, r == -20);
	r = sc3(NR_mkdirat, AT_FDCWD, p, 0777);
	pf_step(4035, r, r == -20);
	/* a dirfd and a relative path into the link: the same */
	f2 = sc4(NR_openat, top, pf_path(p, "/proc/self/fd/", d2, "b.output"), O_RDONLY | O_CLOEXEC, 0);
	pf_step(4036, f2, f2 >= 0);
	if ( f2 >= 0 ) sc1(NR_close, f2);
	/* ".." goes up from the directory the descriptor is */
	r = pf_statx(AT_FDCWD, pf_path(p, "/proc/self/fd/", d2, ".."), 0, s1);
	pf_step(4037, r, r == 0);
	r = pf_statx((int)d1, "", AT_EMPTY_PATH_C, s2);
	pf_step(4038, r, r == 0 && pf_same_stx(s1, s2));
	if ( !pf_same_stx(s1, s2) ) {
		out("procfd ino ");
		outn((sl)*(ul *)( s1 + STX_INO ));
		out(" ");
		outn((sl)*(ul *)( s2 + STX_INO ));
		out("\n");
	}

	/* the start renamed after it was opened: the link and the paths through it follow the box */
	r = sc6(NR_renameat2, AT_FDCWD, (sl)"/tmp/lxpf/-U-x", AT_FDCWD, (sl)"/tmp/lxpf/-U-y", 0, 0);
	pf_step(4039, r, r == 0);
	r = pf_link_is(d1, "/tmp/lxpf/-U-y");
	pf_step(4040, r, r > 0);
	f2 = sc4(NR_openat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d1, "tasks/b.output"), O_RDONLY | O_CLOEXEC, 0);
	pf_step(4041, f2, f2 >= 0);
	if ( f2 >= 0 ) sc1(NR_close, f2);
	r = sc3(NR_mkdirat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d1, "more"), 0777);
	pf_step(4042, r, r == 0);
	r = pf_statx(AT_FDCWD, "/tmp/lxpf/-U-y/more", 0, s1);
	pf_step(4043, r, r == 0);
	r = sc3(NR_unlinkat, AT_FDCWD, p, AT_REMOVEDIR_C);
	pf_step(4044, r, r == 0);
	r = sc6(NR_renameat2, AT_FDCWD, (sl)"/tmp/lxpf/-U-y", AT_FDCWD, (sl)"/tmp/lxpf/-U-x", 0, 0);
	pf_step(4045, r, r == 0);

	/* taken away through the link */
	sc1(NR_close, f);
	r = sc3(NR_unlinkat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d2, "s"), 0);
	pf_step(4046, r, r == 0);
	r = sc3(NR_unlinkat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d2, "b.output"), 0);
	pf_step(4047, r, r == 0);
	sc1(NR_close, d2);
	r = sc3(NR_unlinkat, AT_FDCWD, pf_path(p, "/proc/self/fd/", d1, "tasks"), AT_REMOVEDIR_C);
	pf_step(4048, r, r == 0);
	sc1(NR_close, d1);
	r = sc3(NR_unlinkat, AT_FDCWD, pf_path(p, "/proc/self/fd/", top, "-U-x"), AT_REMOVEDIR_C);
	pf_step(4049, r, r == 0);
	sc1(NR_close, top);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxpf", AT_REMOVEDIR_C);
	if ( pf_bad != 0 ) quit(pf_bad);
	out("procfd ok\n");
}

/*
 * ftime: the times of a file to the nanosecond (design 7.3): two
 * writes in the same second differ in st_mtim, fstat after a write
 * tells the new time, CLOCK_REALTIME is never before a file's time
 * just written, statx gives the time it was made, utimensat sets times,
 * leaves those of UTIME_OMIT, takes now for UTIME_NOW and NULL, refuses
 * a nanosecond part of a second or more, futimens sets them by a
 * descriptor, and a rename does not move the time of modification;
 * "ftime ok"
 */
#define UTIME_NOW_C		0x3FFFFFFFL
#define ST_ATIM_C		72
#define ST_MTIM_C		88
#define STX_BTIM_C		80
#define STX_MTIM_C		112

static sl ns_of( const unsigned char *p )
{
	return *(const sl *)p * 1000000000L + *(const sl *)( p + 8 );
}

static void t_ftime( void )
{
	static unsigned char st[256];
	struct ts tm[2], rt;
	sl	m1, m2, a, b, i;
	int	fd;

	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxft_b", 0);
	fd = (int)sc4(NR_openat, AT_FDCWD, "/tmp/lxft_a", O_RDWR_C | O_CREAT_C | O_TRUNC_C | O_CLOEXEC, 0644);
	CHECK(2100, fd >= 0);
	CHECK(2101, sc3(NR_write, fd, "x", 1) == 1 && sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
	m1 = ns_of(st + ST_MTIM_C);
	CHECK(2102, sc3(NR_write, fd, "y", 1) == 1 && sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
	m2 = ns_of(st + ST_MTIM_C);
	CHECK(2103, m2 > m1);					/* by nanoseconds, after a write */
	for ( i = 0; i < 200; i++ ) {
		CHECK(2104, sc3(NR_write, fd, "z", 1) == 1);
		CHECK(2105, sc2(NR_clock_gettime, CLOCK_REALTIME, &rt) == 0);
		CHECK(2106, sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
		CHECK(2107, rt.sec * 1000000000L + rt.nsec >= ns_of(st + ST_MTIM_C));
	}
	CHECK(2108, sc6(NR_statx, AT_FDCWD, (sl)"/tmp/lxft_a", 0, 0xFFF, (sl)st, 0) == 0);
	CHECK(2109, ( *(unsigned *)st & 0x800 ) != 0 && *(sl *)( st + STX_BTIM_C ) > 0
		    && *(sl *)( st + STX_BTIM_C ) <= *(sl *)( st + STX_MTIM_C ));

	/* values, then one of them left */
	tm[0].sec = 1000000000;
	tm[0].nsec = 5;
	tm[1].sec = 1100000000;
	tm[1].nsec = 123456789;
	CHECK(2110, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_a", tm, 0) == 0);
	CHECK(2111, sc4(NR_newfstatat, AT_FDCWD, "/tmp/lxft_a", st, 0) == 0);
	CHECK(2112, ns_of(st + ST_ATIM_C) == 1000000000000000005L && ns_of(st + ST_MTIM_C) == 1100000000123456789L);
	tm[0].nsec = UTIME_OMIT_C;
	tm[1].sec = 1200000000;
	tm[1].nsec = 1;
	CHECK(2113, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_a", tm, 0) == 0 && sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
	CHECK(2114, ns_of(st + ST_ATIM_C) == 1000000000000000005L && ns_of(st + ST_MTIM_C) == 1200000000000000001L);
	/* now: by NULL and by UTIME_NOW */
	CHECK(2115, sc2(NR_clock_gettime, CLOCK_REALTIME, &rt) == 0);
	a = rt.sec * 1000000000L + rt.nsec;
	CHECK(2116, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_a", 0, 0) == 0);
	CHECK(2117, sc2(NR_clock_gettime, CLOCK_REALTIME, &rt) == 0 && sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
	b = rt.sec * 1000000000L + rt.nsec;
	CHECK(2118, ns_of(st + ST_MTIM_C) >= a && ns_of(st + ST_MTIM_C) <= b);
	tm[0].nsec = UTIME_OMIT_C;
	tm[1].sec = 0;
	tm[1].nsec = 0;
	CHECK(2119, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_a", tm, 0) == 0 && sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
	/* a volume of version 6 holds a time before 1985 as it is (design 7.3) */
	CHECK(2120, *(sl *)( st + ST_MTIM_C ) == 0 && *(sl *)( st + ST_MTIM_C + 8 ) == 0);
	tm[0].sec = 1000000000;
	tm[0].nsec = 7;
	tm[1].nsec = UTIME_NOW_C;
	CHECK(2121, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_a", tm, 0) == 0 && sc4(NR_newfstatat, fd, "", st, AT_EMPTY_PATH_C) == 0);
	CHECK(2122, ns_of(st + ST_ATIM_C) == 1000000000000000007L && ns_of(st + ST_MTIM_C) >= b);
	tm[1].nsec = 1000000000;
	CHECK(2123, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_a", tm, 0) == -22);	/* EINVAL */
	CHECK(2124, sc4(NR_utimensat, AT_FDCWD, "/tmp/lxft_nosuch", 0, 0) == -2);	/* ENOENT */

	/* futimens: by the descriptor */
	tm[0].nsec = UTIME_OMIT_C;
	tm[1].sec = 1300000000;
	tm[1].nsec = 42;
	CHECK(2125, sc4(NR_utimensat, fd, 0, tm, 0) == 0 && sc4(NR_newfstatat, AT_FDCWD, "/tmp/lxft_a", st, 0) == 0);
	CHECK(2126, ns_of(st + ST_MTIM_C) == 1300000000000000042L);

	/* a new name is not new contents */
	CHECK(2127, sc6(NR_renameat2, AT_FDCWD, (sl)"/tmp/lxft_a", AT_FDCWD, (sl)"/tmp/lxft_b", 0, 0) == 0);
	CHECK(2128, sc4(NR_newfstatat, AT_FDCWD, "/tmp/lxft_b", st, 0) == 0 && ns_of(st + ST_MTIM_C) == 1300000000000000042L);
	sc1(NR_close, fd);
	sc3(NR_unlinkat, AT_FDCWD, "/tmp/lxft_b", 0);
	out("ftime ok\n");
}

/*
 * ftmode path mode: the file made when missing and its bits set to mode
 * (decimal); ftperm path w: the times set by one who does not own it:
 * now as Linux lets one who may write (w 1) and refuses with EACCES
 * one who may not (w 0), and values refused with EPERM; "ftperm ok"
 */
static void t_ftmode( const char *path, sl mode )
{
	int fd = (int)sc4(NR_openat, AT_FDCWD, path, O_RDWR_C | O_CREAT_C | O_CLOEXEC, 0644);

	CHECK(2130, fd >= 0);
	sc1(NR_close, fd);
	CHECK(2131, sc4(NR_fchmodat, AT_FDCWD, path, mode, 0) == 0);
	out("ftmode ok\n");
}

static void t_ftperm( const char *path, int w )
{
	struct ts tm[2];
	sl	r;

	r = sc4(NR_utimensat, AT_FDCWD, path, 0, 0);
	CHECK(2132, w ? r == 0 : r == -13);			/* EACCES */
	tm[0].sec = 1000000000;
	tm[0].nsec = 0;
	tm[1].sec = 1000000000;
	tm[1].nsec = 0;
	CHECK(2133, sc4(NR_utimensat, AT_FDCWD, path, tm, 0) == -1);	/* EPERM */
	tm[0].nsec = UTIME_NOW_C;
	tm[1].nsec = UTIME_NOW_C;
	r = sc4(NR_utimensat, AT_FDCWD, path, tm, 0);
	CHECK(2134, w ? r == 0 : r == -13);
	out("ftperm ok\n");
}

/* ---------------------------------------------------------------- sockets (design 5.10.13) */

#if defined(__aarch64__)
#define NR_socket		198
#define NR_bind			200
#define NR_listen		201
#define NR_connect		203
#define NR_getsockname		204
#define NR_sendto		206
#define NR_recvfrom		207
#define NR_setsockopt		208
#define NR_getsockopt		209
#define NR_shutdown		210
#define NR_accept4		242
#else
#define NR_socket		41
#define NR_connect		42
#define NR_sendto		44
#define NR_recvfrom		45
#define NR_shutdown		48
#define NR_bind			49
#define NR_listen		50
#define NR_getsockname		51
#define NR_setsockopt		54
#define NR_getsockopt		55
#define NR_accept4		288
#endif
#define AF_INET			2
#define SOCK_STREAM		1
#define SOCK_DGRAM		2
#define SOCK_NONBLOCK		0x800
#define SOCK_CLOEXEC		0x80000
#define SOL_SOCKET		1
#define SO_TYPE			3
#define SO_ERROR		4
#define SO_RCVTIMEO		20
#define IPPROTO_TCP		6
#define TCP_NODELAY		1
#define EINPROGRESS		115
#define EPOLLOUT		4

struct sin {
	unsigned short	family, port;
	unsigned	addr;
	unsigned char	zero[8];
};

static unsigned short be16( unsigned short v )	{ return (unsigned short)( ( v >> 8 ) | ( v << 8 ) ); }

static void sin_set( struct sin *a, unsigned addr, unsigned short port )
{
	__builtin_memset(a, 0, sizeof(*a));
	a->family = AF_INET;
	a->port = be16(port);
	a->addr = __builtin_bswap32(addr);
}

/* A listening TCP socket on 127.0.0.1, the port the stack gave in *p_port */
static int tcp_listener( unsigned short *p_port )
{
	struct sin a;
	unsigned len = sizeof(a);
	int s = (int)sc3(NR_socket, AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);

	if ( s < 0 ) return s;
	sin_set(&a, 0x7f000001, 0);
	if ( sc3(NR_bind, s, &a, sizeof(a)) != 0 ) return -1;
	if ( sc2(NR_listen, s, 4) != 0 ) return -2;
	if ( sc3(NR_getsockname, s, &a, &len) != 0 || len != sizeof(a) || a.port == 0 ) return -3;
	*p_port = be16(a.port);
	return s;
}

static volatile unsigned short sk_port;

/* Connects to sk_port after a while and writes: an accept and a read that wait wake */
static sl f_sockpeer( void *arg )
{
	struct sin a;
	int s;

	nap(30);
	s = (int)sc3(NR_socket, AF_INET, SOCK_STREAM, 0);
	sin_set(&a, 0x7f000001, sk_port);
	if ( sc3(NR_connect, s, &a, sizeof(a)) != 0 ) return 1;
	nap(30);
	sc6(NR_sendto, s, (sl)"late", 4, 0, 0, 0);
	nap(30);
	sc1(NR_close, s);
	return 0;
}

/*
 * sock: TCP over the loopback (a connect that does not wait, accept,
 * epoll for writing and reading, send and recv, shutdown and the end),
 * a blocking accept and recv woken by another thread, UDP with the
 * address it came from, SO_RCVTIMEO, the options of SOL_SOCKET and TCP
 */
static void t_sock( void )
{
	struct sin a, from;
	unsigned len, ev = 0;
	unsigned short port;
	ul data = 0;
	int ls, c, s, ep, v, u1, u2;
	char buf[16];
	sl tv[2] = { 0, 100000 };
	struct ts t0, t1;

	ls = tcp_listener(&port);
	CHECK(500, ls >= 0);
	c = (int)sc3(NR_socket, AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
	CHECK(501, c >= 0);
	sin_set(&a, 0x7f000001, port);
	v = (int)sc3(NR_connect, c, &a, sizeof(a));
	CHECK(502, v == 0 || v == -EINPROGRESS);
	ep = (int)sc1(NR_epoll_create1, 0);
	CHECK(503, ev_ctl(ep, EP_ADD, c, EPOLLOUT, 0x77) == 0);
	CHECK(504, ev_wait(ep, 3000, &ev, &data) == 1 && ( ev & EPOLLOUT ) && data == 0x77);
	v = -1;
	len = sizeof(v);
	CHECK(505, sc6(NR_getsockopt, c, SOL_SOCKET, SO_ERROR, (sl)&v, (sl)&len, 0) == 0 && v == 0);
	len = sizeof(from);
	s = (int)sc4(NR_accept4, ls, &from, &len, SOCK_CLOEXEC);
	CHECK(506, s >= 0 && len == sizeof(from) && from.addr == __builtin_bswap32(0x7f000001));
	CHECK(507, ev_ctl(ep, EP_ADD, s, EPOLLIN, 0x88) == 0);
	CHECK(508, ev_ctl(ep, EP_DEL, c, 0, 0) == 0);
	CHECK(509, ev_wait(ep, 0, &ev, &data) == 0);
	CHECK(510, sc6(NR_sendto, c, (sl)"ping", 4, 0, 0, 0) == 4);
	CHECK(511, ev_wait(ep, 3000, &ev, &data) == 1 && data == 0x88);
	CHECK(512, sc6(NR_recvfrom, s, (sl)buf, sizeof(buf), 0, 0, 0) == 4 && buf[0] == 'p' && buf[3] == 'g');
	CHECK(514, sc3(NR_write, s, "pong!", 5) == 5);
	nap(20);
	CHECK(515, sc3(NR_read, c, buf, sizeof(buf)) == 5 && buf[4] == '!');
	CHECK(516, sc3(NR_read, c, buf, sizeof(buf)) == -EAGAIN);
	CHECK(517, sc2(NR_shutdown, s, 1) == 0);
	nap(20);
	CHECK(518, sc3(NR_read, c, buf, sizeof(buf)) == 0);		/* the end */
	v = 1;
	CHECK(519, sc6(NR_setsockopt, c, IPPROTO_TCP, TCP_NODELAY, (sl)&v, sizeof(v), 0) == 0);
	v = 0;
	len = sizeof(v);
	CHECK(520, sc6(NR_getsockopt, c, SOL_SOCKET, SO_TYPE, (sl)&v, (sl)&len, 0) == 0 && v == SOCK_STREAM);
	sc1(NR_close, s);
	sc1(NR_close, c);

	/* a blocking accept and recv, woken by a connection and data from another thread */
	sk_port = port;
	CHECK(530, start(&th[0], f_sockpeer) > 0);
	len = sizeof(from);
	s = (int)sc4(NR_accept4, ls, &from, &len, 0);
	CHECK(531, s >= 0);
	CHECK(532, sc3(NR_read, s, buf, sizeof(buf)) == 4 && buf[0] == 'l');
	CHECK(533, sc3(NR_read, s, buf, sizeof(buf)) == 0);
	CHECK(534, join(&th[0], 3000));
	sc1(NR_close, s);
	sc1(NR_close, ls);

	/* UDP: the datagram and where it came from */
	u1 = (int)sc3(NR_socket, AF_INET, SOCK_DGRAM, 0);
	u2 = (int)sc3(NR_socket, AF_INET, SOCK_DGRAM, 0);
	CHECK(540, u1 >= 0 && u2 >= 0);
	sin_set(&a, 0x7f000001, 0);
	CHECK(541, sc3(NR_bind, u1, &a, sizeof(a)) == 0);
	len = sizeof(a);
	CHECK(542, sc3(NR_getsockname, u1, &a, &len) == 0 && a.port != 0);
	CHECK(543, sc6(NR_sendto, u2, (sl)"dgram", 5, 0, (sl)&a, sizeof(a)) == 5);
	len = sizeof(from);
	CHECK(544, sc6(NR_recvfrom, u1, (sl)buf, sizeof(buf), 0, (sl)&from, (sl)&len) == 5 && buf[0] == 'd');
	CHECK(545, len == sizeof(from) && from.family == AF_INET && from.port != 0);

	/* SO_RCVTIMEO: a recv with nothing to come ends with EAGAIN after it */
	CHECK(550, sc6(NR_setsockopt, u1, SOL_SOCKET, SO_RCVTIMEO, (sl)tv, sizeof(tv), 0) == 0);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t0);
	CHECK(551, sc6(NR_recvfrom, u1, (sl)buf, sizeof(buf), 0, 0, 0) == -EAGAIN);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t1);
	v = (int)( ( t1.sec - t0.sec ) * 1000 + ( t1.nsec - t0.nsec ) / 1000000 );
	CHECK(552, v >= 90 && v < 2000);
	sc1(NR_close, u1);
	sc1(NR_close, u2);
	sc1(NR_close, ep);
	out("sock ok\n");
}

#if defined(__aarch64__)
#define NR_socketpair		199
#define NR_getpeername		205
#define NR_unlinkat		35
#define NR_ioctl		29
#else
#define NR_socketpair		53
#define NR_getpeername		52
#define NR_unlinkat		263
#define NR_ioctl		16
#endif
#define AF_UNIX			1
#define MSG_NOSIGNAL		0x4000
#define EPIPE			32
#define ENOENT_			2
#define ECONNREFUSED		111
#define EADDRINUSE		98
#define FIONREAD		0x541B
#define UX_PATH			"/tmp/lxtest.sock"

struct sun {
	unsigned short	family;
	char		path[108];
};

static int sun_set( struct sun *a, const char *name, int abstract )
{
	int n = 0;

	__builtin_memset(a, 0, sizeof(*a));
	a->family = AF_UNIX;
	if ( abstract ) a->path[n++] = 0;
	while ( *name != 0 ) a->path[n++] = *name++;
	return 2 + n + ( abstract ? 0 : 1 );
}

static volatile int ux_fd_w;
static volatile int ux_big_ok;

#define UX_BIG	( 300 * 1024 )		/* more than an end holds: the writer waits for room */

/* Writes UX_BIG bytes of a pattern to ux_fd_w, then closes it */
static sl f_uxbig( void *arg )
{
	static unsigned char b[8192];
	sl done = 0, n;
	int i;

	while ( done < UX_BIG ) {
		for ( i = 0; i < (int)sizeof(b); i++ ) b[i] = (unsigned char)( ( done + i ) * 7 );
		n = sc3(NR_write, ux_fd_w, b, ( UX_BIG - done < (sl)sizeof(b) ) ? UX_BIG - done : (sl)sizeof(b));
		if ( n <= 0 ) return 1;
		done += n;
	}
	ux_big_ok = 1;
	sc1(NR_close, ux_fd_w);
	return 0;
}

/* Writes to ux_fd_w until the other end goes (EPIPE): a change of the end meeting its close */
static sl f_uxspam( void *arg )
{
	int i;

	for ( i = 0; i < 100000; i++ ) {
		if ( sc6(NR_sendto, ux_fd_w, (sl)"x", 1, MSG_NOSIGNAL, 0, 0) == -EPIPE ) return 0;
	}
	return 1;
}

/* Connects to UX_PATH after a while and writes: a blocking accept and read woken */
static sl f_uxpeer( void *arg )
{
	struct sun a;
	int s, n;

	nap(30);
	s = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	n = sun_set(&a, UX_PATH, 0);
	if ( sc3(NR_connect, s, &a, n) != 0 ) return 1;
	nap(30);
	sc3(NR_write, s, "late", 4);
	nap(30);
	sc1(NR_close, s);
	return 0;
}

/*
 * unix: AF_UNIX stream sockets over the stream objects. socketpair both
 * ways, epoll, a read that does not wait, FIONREAD, shutdown and the end,
 * EPIPE; more than an end holds between two threads; close meeting the
 * other end's writes; a name in the abstract space and a path (an object
 * made there), connect, a blocking accept and read, getsockname and
 * getpeername, ECONNREFUSED and EADDRINUSE.
 */
static void t_unix( void )
{
	struct sun a, b;
	unsigned len, ev = 0;
	ul data = 0;
	int sv[2], ep, v, i, n, ls, c, s;
	char buf[64];
	static unsigned char big[8192];
	sl got, k;

	CHECK(600, sc4(NR_socketpair, AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0);
	CHECK(601, sc3(NR_write, sv[0], "ping", 4) == 4);
	CHECK(602, sc3(NR_read, sv[1], buf, sizeof(buf)) == 4 && buf[0] == 'p' && buf[3] == 'g');
	CHECK(603, sc6(NR_sendto, sv[1], (sl)"pong!", 5, 0, 0, 0) == 5);
	v = 0;
	CHECK(604, sc3(NR_ioctl, sv[0], FIONREAD, &v) == 0 && v == 5);
	CHECK(605, sc6(NR_recvfrom, sv[0], (sl)buf, sizeof(buf), 0, 0, 0) == 5 && buf[4] == '!');
	v = 1;
	CHECK(606, sc3(NR_ioctl, sv[0], 0x5421, &v) == 0);		/* FIONBIO */
	CHECK(607, sc3(NR_read, sv[0], buf, sizeof(buf)) == -EAGAIN);
	ep = (int)sc1(NR_epoll_create1, 0);
	CHECK(608, ev_ctl(ep, EP_ADD, sv[0], EPOLLIN, 0x99) == 0);
	CHECK(609, ev_wait(ep, 0, &ev, &data) == 0);
	CHECK(610, sc3(NR_write, sv[1], "e", 1) == 1);
	CHECK(611, ev_wait(ep, 3000, &ev, &data) == 1 && ( ev & 1 ) && data == 0x99);
	CHECK(612, sc3(NR_read, sv[0], buf, sizeof(buf)) == 1);
	v = 0;
	len = sizeof(v);
	CHECK(613, sc6(NR_getsockopt, sv[0], SOL_SOCKET, SO_TYPE, (sl)&v, (sl)&len, 0) == 0 && v == SOCK_STREAM);
	CHECK(614, sc2(NR_shutdown, sv[1], 1) == 0);
	CHECK(615, sc3(NR_read, sv[0], buf, sizeof(buf)) == 0);			/* the end */
	CHECK(616, sc3(NR_write, sv[0], "z", 1) == 1);				/* the other way still open */
	CHECK(617, sc3(NR_read, sv[1], buf, sizeof(buf)) == 1 && buf[0] == 'z');
	sc1(NR_close, sv[1]);
	CHECK(618, sc6(NR_sendto, sv[0], (sl)"q", 1, MSG_NOSIGNAL, 0, 0) == -EPIPE);
	sc1(NR_close, sv[0]);

	/* more than an end holds, written by another thread: the writer and the reader each wait */
	CHECK(620, sc4(NR_socketpair, AF_UNIX, SOCK_STREAM, 0, sv) == 0);
	ux_fd_w = sv[0];
	ux_big_ok = 0;
	CHECK(621, start(&th[0], f_uxbig) > 0);
	got = 0;
	while ( ( k = sc3(NR_read, sv[1], big, sizeof(big)) ) > 0 ) {
		for ( i = 0; i < k; i++ ) {
			if ( big[i] != (unsigned char)( ( got + i ) * 7 ) ) break;
		}
		CHECK(622, i == k);
		got += k;
	}
	CHECK(623, k == 0 && got == UX_BIG && ux_big_ok);
	CHECK(624, join(&th[0], 3000));
	sc1(NR_close, sv[1]);

	/* the other end closed while one thread writes on and the writes wake it, again and again */
	for ( n = 0; n < 50; n++ ) {
		CHECK(630, sc4(NR_socketpair, AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) == 0);
		if ( n & 1 ) CHECK(631, ev_ctl(ep, EP_ADD, sv[1], EPOLLIN, 1) == 0);	/* watched by epoll too */
		ux_fd_w = sv[0];
		CHECK(632, start(&th[0], f_uxspam) > 0);
		nap(n % 3);
		sc1(NR_close, sv[1]);		/* epoll lets it go with its last descriptor */
		CHECK(633, join(&th[0], 3000));
		sc1(NR_close, sv[0]);
	}

	/* the abstract space */
	ls = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(640, ls >= 0);
	n = sun_set(&a, "lxtest-abs", 1);
	CHECK(641, sc3(NR_bind, ls, &a, n) == 0);
	CHECK(642, sc2(NR_listen, ls, 4) == 0);
	c = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(643, sc3(NR_connect, c, &a, n) == 0);
	len = sizeof(b);
	s = (int)sc4(NR_accept4, ls, &b, &len, 0);
	CHECK(644, s >= 0 && len == 2 && b.family == AF_UNIX);
	CHECK(645, sc3(NR_write, c, "abs", 3) == 3);
	CHECK(646, sc3(NR_read, s, buf, sizeof(buf)) == 3 && buf[0] == 'a');
	{
		int cr[3] = { -2, -2, -2 };

		len = sizeof(cr);	/* SO_PEERCRED: this process at both ends, with its getuid and getgid */
		CHECK(662, sc6(NR_getsockopt, s, SOL_SOCKET, 17, (sl)cr, (sl)&len, 0) == 0 && len == sizeof(cr)
		       && cr[0] == (int)sc1(NR_getpid, 0) && cr[1] == (int)sc1(NR_getuid_U, 0)
		       && cr[2] == (int)sc1(NR_getgid_U, 0));
		cr[0] = -2;
		len = sizeof(cr);
		CHECK(663, sc6(NR_getsockopt, c, SOL_SOCKET, 17, (sl)cr, (sl)&len, 0) == 0
		       && cr[0] == (int)sc1(NR_getpid, 0));
	}
	len = sizeof(b);
	CHECK(647, sc3(NR_getpeername, c, &b, &len) == 0 && len == (unsigned)n && b.path[0] == 0 && b.path[1] == 'l');
	v = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(648, sc3(NR_bind, v, &a, n) == -EADDRINUSE);
	sc1(NR_close, v);
	sc1(NR_close, s);
	sc1(NR_close, c);
	sc1(NR_close, ls);
	c = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(649, sc3(NR_connect, c, &a, n) == -ECONNREFUSED);		/* nobody listens there now */
	sc1(NR_close, c);

	/* a path: an object made there, a blocking accept and read woken by another thread */
	sc3(NR_unlinkat, AT_FDCWD, UX_PATH, 0);
	ls = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	n = sun_set(&a, UX_PATH, 0);
	CHECK(650, sc3(NR_bind, ls, &a, n) == 0);
	len = sizeof(b);
	CHECK(651, sc3(NR_getsockname, ls, &b, &len) == 0 && len == (unsigned)n && b.path[0] == '/');
	c = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(652, sc3(NR_connect, c, &a, n) == -ECONNREFUSED);		/* bound, not listening */
	sc1(NR_close, c);
	CHECK(653, sc2(NR_listen, ls, 4) == 0);
	CHECK(654, start(&th[0], f_uxpeer) > 0);
	s = (int)sc4(NR_accept4, ls, 0, 0, 0);
	CHECK(655, s >= 0);
	CHECK(656, sc3(NR_read, s, buf, sizeof(buf)) == 4 && buf[0] == 'l');
	CHECK(657, sc3(NR_read, s, buf, sizeof(buf)) == 0);
	CHECK(658, join(&th[0], 3000));
	sc1(NR_close, s);
	v = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(659, sc3(NR_bind, v, &a, n) == -EADDRINUSE);			/* the object is there */
	sc1(NR_close, v);
	sc1(NR_close, ls);
	CHECK(660, sc3(NR_unlinkat, AT_FDCWD, UX_PATH, 0) == 0);
	c = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(661, sc3(NR_connect, c, &a, n) == -ENOENT_);
	sc1(NR_close, c);
	sc1(NR_close, ep);
	out("unix ok\n");
}

/*
 * AF_UNIX sockets held for secs seconds, for ss -xa to see: a listener
 * at the abstract name, one connection accepted and one waiting in its
 * queue, and a socketpair
 */
static void t_uxhold( const char *name, sl secs )
{
	struct sun a;
	struct ts d = { 0, 0 };
	int ls, c1, c2, s, sv[2], n;

	ls = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	n = sun_set(&a, name, 1);
	CHECK(670, sc3(NR_bind, ls, &a, n) == 0);
	CHECK(671, sc2(NR_listen, ls, 5) == 0);
	c1 = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(672, sc3(NR_connect, c1, &a, n) == 0);
	s = (int)sc4(NR_accept4, ls, 0, 0, 0);
	CHECK(673, s >= 0);
	c2 = (int)sc3(NR_socket, AF_UNIX, SOCK_STREAM, 0);
	CHECK(674, sc3(NR_connect, c2, &a, n) == 0);
	CHECK(675, sc4(NR_socketpair, AF_UNIX, SOCK_STREAM, 0, sv) == 0);
	out("uxhold up\n");
	d.sec = secs;
	sc2(NR_nanosleep, &d, 0);
	sc1(NR_close, sv[0]);
	sc1(NR_close, sv[1]);
	sc1(NR_close, c2);
	sc1(NR_close, s);
	sc1(NR_close, c1);
	sc1(NR_close, ls);
}

/* ---------------------------------------------------------------- a child's output and end awaited (pidfd, epoll) */

#define NR_pidfd_open		434
#define NR_close_range		436
#if defined(__aarch64__)
#define NR_dup3_			24
#else
#define NR_dup3_			292
#endif
#define EPOLLHUP_		0x10
#define EPOLLONESHOT_		( 1U << 30 )
#define MSG_DONTWAIT_		0x40
#define WNOHANG_		1
#define PIDFD_NONBLOCK_		0x800

static int ps_sv[2];

/* The vfork child: one end of the socketpair as its output, every other descriptor close-on-exec */
static sl ps_child( void *arg, ul mark )
{
	if ( mark != CLONE_MARK ) sc1(NR_exit, 126);
	sc3(NR_dup3_, ps_sv[1], 1, 0);
	sc1(NR_close, ps_sv[1]);
	sc3(NR_close_range, 3, 0x7fffffff, 4);		/* CLOSE_RANGE_CLOEXEC */
	sc3(NR_execve, sp_argv[0], sp_argv, sp_envp);
	sc1(NR_exit, 127);
	return 127;
}

/*
 * pipespawn PATH W...: PATH run with its output on a socketpair, its end
 * awaited through a pidfd in epoll and its output read as it comes
 * (EPOLLONESHOT, armed again after each EAGAIN), as Bun.spawn does
 */
static void t_pipespawn( char **argv, char **envp )
{
	static unsigned char stk[16384] __attribute__((aligned(16)));
	char buf[256];
	int pfd, ep, got_exit = 0, got_eof = 0, n = 0, tmo = 0, i, st = -1;
	unsigned ev = 0;
	ul data = 0;
	sl pid, r;

	CHECK(870, sc4(NR_socketpair, AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ps_sv) == 0);
	sp_argv = argv;
	sp_envp = envp;
	pid = lxclone(CLONE_VM | CLONE_VFORK | SIGCHLD, stk + sizeof(stk), ps_child, 0);
	CHECK(871, pid > 0);
	pfd = (int)sc2(NR_pidfd_open, pid, PIDFD_NONBLOCK_);
	CHECK(872, pfd >= 0);
	out("[spawned]");
	sc1(NR_close, ps_sv[1]);
	ep = (int)sc1(NR_epoll_create1, O_CLOEXEC);
	CHECK(873, ep >= 0);
	CHECK(874, ev_ctl(ep, EP_ADD, pfd, EPOLLIN | EPOLLHUP_, 1) == 0);
	CHECK(875, ev_ctl(ep, EP_ADD, ps_sv[0], EPOLLIN | EPOLLHUP_ | EPOLLONESHOT_, 2) == 0);
	for ( i = 0; i < 15 && !( got_exit && got_eof ); i++ ) {
		r = ev_wait(ep, 200, &ev, &data);
		if ( r <= 0 ) {
			tmo++;
			continue;
		}
		out( ( data == 1 ) ? "[pidfd]" : "[sock]" );
		if ( data == 1 ) {
			r = sc4(NR_wait4, pid, &st, WNOHANG_, 0);
			if ( r == pid ) {
				got_exit = 1;
				ev_ctl(ep, EP_DEL, pfd, 0, 0);
			}
			continue;
		}
		for ( ;; ) {
			r = sc6(NR_recvfrom, ps_sv[0], (sl)( buf + n ), sizeof(buf) - 1 - n, MSG_DONTWAIT_, 0, 0);
			if ( r > 0 ) {
				n += (int)r;
				continue;
			}
			if ( r == 0 ) got_eof = 1;
			break;
		}
		if ( !got_eof ) ev_ctl(ep, EP_MOD, ps_sv[0], EPOLLIN | EPOLLHUP_ | EPOLLONESHOT_, 2);
	}
	buf[n] = 0;
	if ( !got_exit ) {
		struct { int fd; short ev, rev; } pf = { pfd, EPOLLIN, 0 };
		struct ts z = { 0, 0 };

		out("[pidfd poll ");
		outn(sc4(NR_ppoll_t, &pf, 1, &z, 0));
		out(" wait4 ");
		outn(sc4(NR_wait4, pid, &st, WNOHANG_, 0));
		out("]");
	}
	out("pipespawn [");
	out(buf);
	out("] exit ");
	outn(got_exit);
	out(" eof ");
	outn(got_eof);
	out(" status ");
	outn(st);
	out(" waits out ");
	outn(tmo);
	out("\n");
	sc1(NR_close, ep);
	sc1(NR_close, pfd);
	sc1(NR_close, ps_sv[0]);
}

/* ---------------------------------------------------------------- a child's end awaited without a pidfd */

static volatile int cw_efd, cw_done_fd, cw_hits, cw_reaped, cw_polls, cw_tmo, cw_eintr;
static volatile sl cw_pid;
static volatile int cw_status;

static void h_cw( int sig, void *info, void *uc )
{
	ul one = 1;

	cw_hits++;
	sc3(NR_write, cw_efd, &one, 8);
}

/*
 * The waiting thread, as programs wait for their children where there
 * is no pidfd: a handler of SIGCHLD that writes an eventfd, then wait4
 * with WNOHANG and poll of the eventfd in turn
 */
static sl f_cw( void *a )
{
	struct { int fd; short ev, rev; } pf;
	struct ts t = { 1, 0 };
	ul v, one = 1;
	int st = 0, i;
	sl r;

	sig_on(SIGCHLD, h_cw, SA_RESTART | SA_NOCLDSTOP, 0);
	for ( i = 0; i < 10; i++ ) {
		r = sc4(NR_wait4, cw_pid, &st, WNOHANG_, 0);
		if ( r == cw_pid ) {
			cw_reaped = 1;
			cw_status = st;
			break;
		}
		pf.fd = cw_efd;
		pf.ev = EPOLLIN;
		pf.rev = 0;
		r = sc4(NR_ppoll_t, &pf, 1, &t, 0);
		cw_polls++;
		if ( r == 0 ) cw_tmo++;
		if ( r == -EINTR ) cw_eintr++;
		if ( r > 0 ) sc3(NR_read, cw_efd, &v, 8);
	}
	sc3(NR_write, cw_done_fd, &one, 8);
	return 0;
}

/*
 * chldwait PATH W...: PATH spawned (vfork, execve), then its end awaited
 * by another thread through SIGCHLD and wait4 while this one waits in
 * epoll, as Bun does where pidfd_open is not there
 */
static void t_chldwait( char **argv, char **envp )
{
	static unsigned char stk[16384] __attribute__((aligned(16)));
	unsigned ev = 0;
	ul data = 0;
	int ep;

	cw_efd = (int)sc2(NR_eventfd2, 0, EFD_NONBLOCK | EFD_CLOEXEC);
	cw_done_fd = (int)sc2(NR_eventfd2, 0, EFD_NONBLOCK | EFD_CLOEXEC);
	CHECK(880, cw_efd >= 0 && cw_done_fd >= 0);
	ep = (int)sc1(NR_epoll_create1, O_CLOEXEC);
	CHECK(881, ev_ctl(ep, EP_ADD, cw_done_fd, EPOLLIN, 9) == 0);
	CHECK(882, sc2(NR_pipe2, sp_fd, O_CLOEXEC) == 0);
	sp_argv = argv;
	sp_envp = envp;
	cw_pid = lxclone(CLONE_VM | CLONE_VFORK | SIGCHLD, stk + sizeof(stk), sp_child, 0);
	CHECK(883, cw_pid > 0);
	sc1(NR_close, sp_fd[1]);
	sc1(NR_close, sp_fd[0]);
	CHECK(884, start(&th[0], f_cw) > 0);
	ev_wait(ep, 15000, &ev, &data);
	join(&th[0], 3000);
	out("chldwait reaped ");
	outn(cw_reaped);
	out(" status ");
	outn(cw_status);
	out(" hits ");
	outn(cw_hits);
	out(" polls ");
	outn(cw_polls);
	out(" out ");
	outn(cw_tmo);
	out(" eintr ");
	outn(cw_eintr);
	out("\n");
	sc1(NR_close, ep);
}


/* ---------------------------------------------------------------- names added to one directory by threads at once (design 5.8.1) */

#define PM_ROUNDS	6
#define EEXIST_N	17
#define ENOENT_N	2
#define O_EXCL_C	0x80
#define S_IFMT_C	0170000
#define S_IFDIR_C	0040000

static char pm_rd[128];			/* the round's directory */
static volatile int pm_go;
static volatile int pm_what;		/* 0 mkdir -p of four trees, 1 one name O_CREAT|O_EXCL, 2 files of their own made, renamed, linked, taken out */
static volatile sl pm_res[NTHR];

static const char *const pm_tail[NTHR] = {
	"/.local/share/claude/versions", "/.local/state/claude/locks", "/.cache/claude/staging", "/.local/bin"
};

static void pm_cat( char *d, const char *a, const char *b )
{
	while ( *a != 0 ) *d++ = *a++;
	while ( *b != 0 ) *d++ = *b++;
	*d = 0;
}

/* The mode of path, stat'ed into a buffer of the caller's thread; 0 when there is none */
static unsigned pm_mode( const char *path )
{
	unsigned char b[256];

	if ( sc4(NR_newfstatat, AT_FDCWD, path, b, 0) != 0 ) return 0;
	return *(unsigned *)( b + ST_MODE_AT );
}

/*
 * mkdir -p as Bun's fs.mkdir with recursive: the path itself first, its
 * parent made on ENOENT and the path tried again; EEXIST of a directory
 * is done. 0, or the first other answer.
 */
static sl pm_mkdir_p( char *p )
{
	sl	r = sc3(NR_mkdirat, AT_FDCWD, p, 0777);
	int	k;

	if ( r == 0 ) return 0;
	if ( r == -EEXIST_N ) return ( ( pm_mode(p) & S_IFMT_C ) == S_IFDIR_C ) ? 0 : r;
	if ( r != -ENOENT_N ) return r;
	for ( k = (int)slen(p) - 1; k > 0 && p[k] != '/'; k-- ) ;
	if ( k <= 0 ) return r;
	p[k] = 0;
	r = pm_mkdir_p(p);
	p[k] = '/';
	if ( r != 0 ) return r;
	r = sc3(NR_mkdirat, AT_FDCWD, p, 0777);
	return ( r == -EEXIST_N && ( pm_mode(p) & S_IFMT_C ) == S_IFDIR_C ) ? 0 : r;
}

static sl f_pm( void *a )
{
	struct thr *t = (struct thr *)a;
	int	i = (int)( t - th );
	char	p[192], q[192], s[192], n[4] = { '/', 'f', (char)( '0' + i ), 0 };
	sl	r, fd;

	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( __atomic_load_n(&pm_go, __ATOMIC_ACQUIRE) == 0 ) ;
	if ( pm_what == 0 ) {
		pm_cat(p, pm_rd, pm_tail[i]);
		r = pm_mkdir_p(p);
	} else if ( pm_what == 1 ) {
		pm_cat(p, pm_rd, "/x");
		fd = sc4(NR_openat, AT_FDCWD, p, O_WRONLY_C | O_CREAT_C | O_EXCL_C, 0644);
		if ( fd >= 0 ) sc1(NR_close, fd);
		r = ( fd >= 0 ) ? 0 : fd;
	} else {
		pm_cat(p, pm_rd, n);
		n[1] = 'g';
		pm_cat(q, pm_rd, n);
		n[1] = 's';
		pm_cat(s, pm_rd, n);
		fd = sc4(NR_openat, AT_FDCWD, p, O_WRONLY_C | O_CREAT_C, 0644);
		r = ( fd >= 0 ) ? 0 : fd;
		if ( fd >= 0 ) sc1(NR_close, fd);
		if ( r == 0 ) r = sc6(NR_renameat2, AT_FDCWD, (sl)p, AT_FDCWD, (sl)q, 0, 0);
		if ( r == 0 ) r = sc3(NR_symlinkat, q, AT_FDCWD, s);
		if ( r == 0 ) r = sc3(NR_unlinkat, AT_FDCWD, s, 0);
		if ( r == 0 ) r = sc3(NR_unlinkat, AT_FDCWD, q, 0);
	}
	pm_res[i] = r;
	return 0;
}

/* The four threads run on job what at once; the answers in pm_res */
static void pm_run( int what )
{
	int	i;

	pm_what = what;
	pm_go = 0;
	for ( i = 0; i < NTHR; i++ ) {
		pm_res[i] = -9999;
		CHECK(900, start(&th[i], f_pm) > 0);
	}
	for ( i = 0; i < NTHR; i++ ) {
		while ( __atomic_load_n(&th[i].started, __ATOMIC_ACQUIRE) == 0 ) ;
	}
	__atomic_store_n(&pm_go, 1, __ATOMIC_RELEASE);
	for ( i = 0; i < NTHR; i++ ) CHECK(901, join(&th[i], 20000));
}

/* How many names of the directory dir are name */
static int pm_count( const char *dir, const char *name )
{
	static unsigned char b[4096];
	sl	fd, n, k;
	int	c = 0;

	fd = sc4(NR_openat, AT_FDCWD, dir, O_RDONLY | O_DIRECTORY_C, 0);
	if ( fd < 0 ) return -1;
	while ( ( n = sc3(NR_getdents64, fd, b, sizeof(b)) ) > 0 ) {
		for ( k = 0; k < n; ) {
			unsigned short reclen = *(unsigned short *)( b + k + 16 );

			if ( seq((const char *)b + k + 19, name) ) c++;
			k += reclen;
		}
	}
	sc1(NR_close, fd);
	return c;
}

static void pm_say( int round, const char *what, int i, sl r )
{
	out("pmkdir round ");
	outn(round);
	out(" ");
	out(what);
	out(" thread ");
	outn(i);
	out(" answered ");
	outn(r);
	out("\n");
}

/*
 * pmkdir base: four threads at once add names to one directory, as
 * Claude Code's installer makes ~/.local/share/claude/versions,
 * ~/.local/state/claude/locks, ~/.cache/claude/staging and
 * ~/.local/bin together, each with a mkdir -p of Bun's order: every
 * thread ends with its tree made, ".local" is there once, and a name
 * that is there is EEXIST. Then one name made with O_CREAT|O_EXCL by
 * all four (one made, three EEXIST), and files of their own made,
 * renamed, given a symbolic link and taken out; "pmkdir round N done"
 * after each round, "pmkdir ok" at the end
 */
static void t_pmkdir( const char *base )
{
	char	p[192];
	int	round, i, bad = 0, made;

	for ( round = 0; round < PM_ROUNDS; round++ ) {
		char	r[4] = { '/', 'r', (char)( '0' + round ), 0 };

		pm_cat(pm_rd, base, r);
		sc3(NR_mkdirat, AT_FDCWD, base, 0777);
		CHECK(902, sc3(NR_mkdirat, AT_FDCWD, pm_rd, 0777) == 0);

		pm_run(0);
		for ( i = 0; i < NTHR; i++ ) {
			pm_cat(p, pm_rd, pm_tail[i]);
			if ( pm_res[i] != 0 || ( pm_mode(p) & S_IFMT_C ) != S_IFDIR_C ) {
				pm_say(round, "mkdir -p", i, pm_res[i]);
				bad = 1;
			}
		}
		if ( pm_count(pm_rd, ".local") != 1 || pm_count(pm_rd, ".cache") != 1 ) {
			out("pmkdir round ");
			outn(round);
			out(" .local ");
			outn(pm_count(pm_rd, ".local"));
			out(" .cache ");
			outn(pm_count(pm_rd, ".cache"));
			out("\n");
			bad = 1;
		}
		pm_cat(p, pm_rd, "/.local");
		if ( sc3(NR_mkdirat, AT_FDCWD, p, 0777) != -EEXIST_N ) {
			pm_say(round, "mkdir of a name there", 0, sc3(NR_mkdirat, AT_FDCWD, p, 0777));
			bad = 1;
		}

		pm_run(1);
		for ( i = made = 0; i < NTHR; i++ ) {
			if ( pm_res[i] == 0 ) {
				made++;
			} else if ( pm_res[i] != -EEXIST_N ) {
				pm_say(round, "O_EXCL", i, pm_res[i]);
				bad = 1;
			}
		}
		if ( made != 1 || pm_count(pm_rd, "x") != 1 ) {
			pm_say(round, "O_EXCL made", made, pm_count(pm_rd, "x"));
			bad = 1;
		}

		pm_run(2);
		for ( i = 0; i < NTHR; i++ ) {
			if ( pm_res[i] != 0 ) {
				pm_say(round, "create rename symlink unlink", i, pm_res[i]);
				bad = 1;
			}
		}
		if ( bad ) quit(903);
		/* a line each round: the reader's wait is for a hang, not for six rounds of durable changes */
		out("pmkdir round ");
		outn(round);
		out(" done\n");
	}
	out("pmkdir ok\n");
}
/*
 * tcphost a.b.c.d port: an HTTP request to the host's test server
 * through QEMU's user network, a blocking connect and read; the first
 * line of the answer is written out
 */
static void t_tcphost( const char *ip, const char *port )
{
	static const char req[] = "GET /hello HTTP/1.0\r\nHost: test\r\n\r\n";
	struct sin a;
	unsigned addr = 0, part = 0;
	char buf[512];
	sl n, got = 0;
	int s, i;

	for ( i = 0; ip[i] != 0; i++ ) {
		if ( ip[i] == '.' ) {
			addr = ( addr << 8 ) | part;
			part = 0;
		} else {
			part = part * 10 + (unsigned)( ip[i] - '0' );
		}
	}
	addr = ( addr << 8 ) | part;
	s = (int)sc3(NR_socket, AF_INET, SOCK_STREAM, 0);
	CHECK(560, s >= 0);
	sin_set(&a, addr, (unsigned short)num(port));
	CHECK(561, sc3(NR_connect, s, &a, sizeof(a)) == 0);
	CHECK(562, sc3(NR_write, s, req, sizeof(req) - 1) == (sl)( sizeof(req) - 1 ));
	while ( got < (sl)sizeof(buf) - 1 && ( n = sc3(NR_read, s, buf + got, sizeof(buf) - 1 - got) ) > 0 ) got += n;
	CHECK(563, got > 12 && buf[0] == 'H' && buf[4] == '/');
	for ( i = 0; i < got && buf[i] != '\r' && buf[i] != '\n'; i++ ) ;
	buf[i] = 0;
	out(buf);
	out("\ntcphost ok\n");
	sc1(NR_close, s);
}

/* ---------------------------------------------------------------- one file written, closed and chmod'ed by threads at once (design 7.2) */

#define PC_ROUNDS	30
#define PC_LEN		16
#define O_APPEND_C	0x400

static const char *pc_path;
static volatile sl pc_res[NTHR];

/*
 * Threads 0 to NTHR-2 open the file, write one line after its end and
 * close it, PC_ROUNDS times; the last thread changes its mode as many
 * times, 0755 and 0644 in turn. The first answer that was not what it
 * should be in pc_res, else 0.
 */
static sl f_pc( void *a )
{
	struct thr *t = (struct thr *)a;
	int	i = (int)( t - th ), k;
	char	b[PC_LEN];
	sl	fd, r = 0;

	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( __atomic_load_n(&pm_go, __ATOMIC_ACQUIRE) == 0 ) ;
	for ( k = 0; k < PC_ROUNDS && r == 0; k++ ) {
		if ( i == NTHR - 1 ) {
			r = sc4(NR_fchmodat, AT_FDCWD, pc_path, ( k & 1 ) ? 0644 : 0755, 0);
			continue;
		}
		fd = sc4(NR_openat, AT_FDCWD, pc_path, O_WRONLY_C | O_APPEND_C, 0);
		if ( fd < 0 ) {
			r = fd;
			break;
		}
		b[0] = 'P';
		b[1] = (char)( '0' + i );
		for ( r = 2; r < PC_LEN - 1; r++ ) b[r] = '.';
		b[PC_LEN - 1] = '\n';
		r = sc3(NR_write, fd, b, PC_LEN);
		r = ( r == PC_LEN ) ? 0 : ( r < 0 ) ? r : -5;
		if ( sc1(NR_close, fd) != 0 && r == 0 ) r = -5;
	}
	pc_res[i] = r;
	return 0;
}

/*
 * pclose PATH: threads write lines to one file, each opening and
 * closing it for each line, while another changes its mode: every
 * write, close and chmod answered 0, every line there, and the mode
 * the last chmod gave; "pclose ok"
 */
static void t_pclose( const char *path )
{
	unsigned mode = 0;
	sl	fd, mt = 0;
	int	i;

	pc_path = path;
	fd = sc4(NR_openat, AT_FDCWD, path, O_WRONLY_C | O_CREAT_C | O_TRUNC_C, 0644);
	CHECK(910, fd >= 0);
	sc1(NR_close, fd);
	pm_go = 0;
	for ( i = 0; i < NTHR; i++ ) {
		pc_res[i] = -9999;
		CHECK(911, start(&th[i], f_pc) > 0);
	}
	for ( i = 0; i < NTHR; i++ ) {
		while ( __atomic_load_n(&th[i].started, __ATOMIC_ACQUIRE) == 0 ) ;
	}
	__atomic_store_n(&pm_go, 1, __ATOMIC_RELEASE);
	for ( i = 0; i < NTHR; i++ ) CHECK(912, join(&th[i], 60000));
	for ( i = 0; i < NTHR; i++ ) {
		if ( pc_res[i] != 0 ) {
			out("pclose thread ");
			outn(i);
			out(" answered ");
			outn(pc_res[i]);
			out("\n");
		}
	}
	for ( i = 0; i < NTHR; i++ ) CHECK(913, pc_res[i] == 0);
	CHECK(914, st_of(AT_FDCWD, path, &mode, &mt) == (sl)( NTHR - 1 ) * PC_ROUNDS * PC_LEN);
	CHECK(915, ( mode & 0777 ) == 0644);
	CHECK(916, sc3(NR_unlinkat, AT_FDCWD, path, 0) == 0);
	out("pclose ok\n");
}

/* ---------------------------------------------------------------- reading and writing at an offset by threads at once (design 7.2) */

#if defined(__aarch64__)
#define NR_pread64_P		67
#define NR_pwrite64_P		68
#define NR_preadv_P		69
#define NR_pwritev_P		70
#else
#define NR_pread64_P		17
#define NR_pwrite64_P		18
#define NR_preadv_P		295
#define NR_pwritev_P		296
#endif
#define ESPIPE_P		29
#define PR_BLK			256		/* the bytes of one block */
#define PR_NBLK			64		/* blocks of the file, NTHR threads taking every NTHR-th */
#define PR_ROUNDS		500		/* each thread writes and reads back this many times */
#define PR_REC			8		/* the shared read: records of 8 bytes, each its number */
#define PR_NREC			4096
#define PR_RREC			8		/* records one read asks for */
#define PA_ROUNDS		200		/* the appends: each thread's chunks */
#define PA_LEN			32

static const char *pr_dir;
static char pr_path[256];
static volatile sl pr_fd, pr_res[NTHR];
static volatile unsigned char pr_seen[PR_NREC];

struct iov_p { void *base; ul len; };

/* path of pr_dir and name in pr_path */
static void pr_name( const char *name )
{
	ul i = 0, j;

	for ( j = 0; pr_dir[j] != 0 && i < sizeof(pr_path) - 2; j++ ) pr_path[i++] = pr_dir[j];
	pr_path[i++] = '/';
	for ( j = 0; name[j] != 0 && i < sizeof(pr_path) - 1; j++ ) pr_path[i++] = name[j];
	pr_path[i] = 0;
}

/*
 * Thread t writes its blocks at their offsets (pwrite64, or pwritev in
 * two pieces) and reads each back at once (pread64, or preadv): what it
 * reads is what it wrote, whatever the other threads do meanwhile
 */
static sl f_prw( void *a )
{
	struct thr *t = (struct thr *)a;
	int me = (int)( t - th ), r, k, b, bad = 0;
	unsigned char w[PR_BLK], g[PR_BLK];
	struct iov_p v[2];

	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( __atomic_load_n(&pm_go, __ATOMIC_ACQUIRE) == 0 ) ;
	for ( r = 0; r < PR_ROUNDS && bad == 0; r++ ) {
		b = me + NTHR * ( r % ( PR_NBLK / NTHR ) );
		for ( k = 0; k < PR_BLK; k++ ) w[k] = (unsigned char)( me * 61 + r * 7 + k );
		if ( ( r & 1 ) == 0 ) {
			if ( sc4(NR_pwrite64_P, pr_fd, w, PR_BLK, (sl)b * PR_BLK) != PR_BLK ) bad = 1;
			else if ( sc4(NR_pread64_P, pr_fd, g, PR_BLK, (sl)b * PR_BLK) != PR_BLK ) bad = 2;
		} else {
			v[0].base = w;
			v[0].len = 100;
			v[1].base = w + 100;
			v[1].len = PR_BLK - 100;
			if ( sc4(NR_pwritev_P, pr_fd, v, 2, (sl)b * PR_BLK) != PR_BLK ) bad = 3;
			v[0].base = g;
			v[1].base = g + 100;
			if ( bad == 0 && sc4(NR_preadv_P, pr_fd, v, 2, (sl)b * PR_BLK) != PR_BLK ) bad = 4;
		}
		for ( k = 0; k < PR_BLK && bad == 0; k++ ) {
			if ( g[k] != w[k] ) bad = 5;
		}
	}
	pr_res[me] = bad;
	return 0;
}

/* Thread t reads the shared descriptor on until its end, each record's number marked as seen */
static sl f_rd( void *a )
{
	struct thr *t = (struct thr *)a;
	int me = (int)( t - th ), k, bad = 0;
	ul rec[PR_RREC];
	sl n;

	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( __atomic_load_n(&pm_go, __ATOMIC_ACQUIRE) == 0 ) ;
	while ( bad == 0 && ( n = sc3(NR_read, pr_fd, rec, sizeof(rec)) ) > 0 ) {
		if ( n % PR_REC != 0 ) bad = 1;
		for ( k = 0; k < n / PR_REC && bad == 0; k++ ) {
			/* one read's records follow one another: no other read came between */
			if ( rec[k] >= PR_NREC || ( k > 0 && rec[k] != rec[k - 1] + 1 ) ) bad = 2;
			else __atomic_fetch_add(&pr_seen[rec[k]], 1, __ATOMIC_RELAXED);
		}
	}
	if ( n < 0 ) bad = 3;
	pr_res[me] = bad;
	return 0;
}

/* Thread t appends its chunks: threads 0 and 1 through the shared descriptor, the rest each through one of its own */
static sl f_apd( void *a )
{
	struct thr *t = (struct thr *)a;
	int me = (int)( t - th ), r, k, bad = 0;
	unsigned char c[PA_LEN];
	sl fd = pr_fd;

	if ( me >= 2 ) fd = sc4(NR_openat, AT_FDCWD, pr_path, O_WRONLY_C | O_APPEND_C, 0);
	__atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
	while ( __atomic_load_n(&pm_go, __ATOMIC_ACQUIRE) == 0 ) ;
	if ( fd < 0 ) bad = 1;
	for ( r = 0; r < PA_ROUNDS && bad == 0; r++ ) {
		for ( k = 0; k < PA_LEN; k++ ) c[k] = (unsigned char)( ( me << 6 ) | ( r & 63 ) );
		if ( sc3(NR_write, fd, c, PA_LEN) != PA_LEN ) bad = 2;
	}
	if ( me >= 2 && fd >= 0 ) sc1(NR_close, fd);
	pr_res[me] = bad;
	return 0;
}

/* The threads of fn started together and joined: each one's answer 0 */
static void pr_run( sl (*fn)( void * ), int base )
{
	int i;

	pm_go = 0;
	for ( i = 0; i < NTHR; i++ ) {
		pr_res[i] = -9999;
		CHECK(1300, start(&th[i], fn) > 0);
	}
	for ( i = 0; i < NTHR; i++ ) {
		while ( __atomic_load_n(&th[i].started, __ATOMIC_ACQUIRE) == 0 ) ;
	}
	__atomic_store_n(&pm_go, 1, __ATOMIC_RELEASE);
	for ( i = 0; i < NTHR; i++ ) CHECK(1301, join(&th[i], 120000));
	for ( i = 0; i < NTHR; i++ ) {
		if ( pr_res[i] != 0 ) {
			out("prw thread ");
			outn(i);
			out(" answered ");
			outn(pr_res[i]);
			out(" in part ");
			outn(base);
			out("\n");
		}
		CHECK(1302, pr_res[i] == 0);
	}
}

/*
 * prw: NTHR threads on one descriptor at once. pread64, pwrite64,
 * preadv and pwritev at offsets of their own, thousands of times,
 * each reading back what it wrote, the descriptor's offset not moved;
 * read of one descriptor shared, the records read neither twice nor
 * left out, each read's records in a row; O_APPEND writes (two threads
 * sharing a descriptor, two with their own), no chunk over another;
 * pread and pwrite of a pipe ESPIPE; "prw ok"
 */
/*
 * forkrd: a thread waits in read of a pipe, to fill a page of the
 * process's; another thread forks meanwhile, and the pipe is then
 * written: the read fills the page, the process goes on (the child's
 * copy of the page as it was at the fork), as git's sideband thread
 * reads while git push starts its helpers; "forkrd ok"
 */
static int	fr_pipe[2];
static char	*fr_buf;
static volatile sl fr_got;

static sl f_forkrd( void *a )
{
	struct thr *t = (struct thr *)a;

	t->started = 1;
	fr_got = sc3(NR_read, fr_pipe[0], fr_buf + 100, 64);
	return 0;
}

static void t_forkrd( void )
{
	struct ts d = { 0, 200 * 1000000 };
	int	st = 0;
	sl	pid;

	fr_buf = (char *)sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	CHECK(1350, (sl)fr_buf > 0);
	fr_buf[0] = 1;
	CHECK(1351, sc2(NR_pipe2, fr_pipe, 0) == 0);
	fr_got = -1000;
	CHECK(1352, start(&th[0], f_forkrd) > 0);
	while ( th[0].started == 0 ) sc2(NR_nanosleep, &d, 0);
	sc2(NR_nanosleep, &d, 0);			/* the thread waiting in read by now */
	pid = do_fork();
	CHECK(1353, pid >= 0);
	if ( pid == 0 ) {
		sc1(NR_exit_group, ( fr_buf[0] == 1 && fr_buf[100] == 0 ) ? 9 : 97);
	}
	CHECK(1354, sc3(NR_write, fr_pipe[1], "0123456789", 10) == 10);
	CHECK(1355, join(&th[0], 5000));
	CHECK(1356, fr_got == 10 && fr_buf[100] == '0' && fr_buf[109] == '9');
	CHECK(1357, sc4(NR_wait4, pid, &st, 0, 0) == pid && st == ( 9 << 8 ));
	sc1(NR_close, fr_pipe[0]);
	sc1(NR_close, fr_pipe[1]);
	out("forkrd ok\n");
}

static void t_prw( const char *dir )
{
	static unsigned char all[NTHR * PA_ROUNDS * PA_LEN];
	static ul recs[PR_NREC];
	int	cnt[NTHR], i, k, p[2];
	char	c;
	sl	n;

	pr_dir = dir;

	/* at offsets */
	pr_name("lxprw.bin");
	pr_fd = sc4(NR_openat, AT_FDCWD, pr_path, O_RDWR_C | O_CREAT_C | O_TRUNC_C, 0644);
	CHECK(1310, pr_fd >= 0);
	CHECK(1311, sc4(NR_pwrite64_P, pr_fd, "x", 1, PR_NBLK * PR_BLK - 1) == 1);
	CHECK(1312, sc3(NR_lseek, pr_fd, 7, SEEK_SET) == 7);
	pr_run(f_prw, 1);
	CHECK(1313, sc3(NR_lseek, pr_fd, 0, SEEK_CUR_C) == 7);
	CHECK(1314, sc4(NR_pread64_P, pr_fd, &c, 1, -1) == -22);	/* EINVAL */
	sc1(NR_close, pr_fd);
	CHECK(1315, sc3(NR_unlinkat, AT_FDCWD, pr_path, 0) == 0);

	/* read by threads sharing the descriptor */
	pr_name("lxprd.bin");
	pr_fd = sc4(NR_openat, AT_FDCWD, pr_path, O_RDWR_C | O_CREAT_C | O_TRUNC_C, 0644);
	CHECK(1320, pr_fd >= 0);
	for ( i = 0; i < PR_NREC; i++ ) {
		recs[i] = (ul)i;
		pr_seen[i] = 0;
	}
	CHECK(1321, sc3(NR_write, pr_fd, recs, sizeof(recs)) == (sl)sizeof(recs));
	CHECK(1322, sc3(NR_lseek, pr_fd, 0, SEEK_SET) == 0);
	pr_run(f_rd, 2);
	for ( i = 0; i < PR_NREC; i++ ) {
		if ( pr_seen[i] != 1 ) {
			out("prw record ");
			outn(i);
			out(" seen ");
			outn(pr_seen[i]);
			out("\n");
		}
		CHECK(1323, pr_seen[i] == 1);
	}
	sc1(NR_close, pr_fd);
	CHECK(1324, sc3(NR_unlinkat, AT_FDCWD, pr_path, 0) == 0);

	/* O_APPEND */
	pr_name("lxpapd.bin");
	pr_fd = sc4(NR_openat, AT_FDCWD, pr_path, O_WRONLY_C | O_CREAT_C | O_TRUNC_C | O_APPEND_C, 0644);
	CHECK(1330, pr_fd >= 0);
	pr_run(f_apd, 3);
	sc1(NR_close, pr_fd);
	pr_fd = sc4(NR_openat, AT_FDCWD, pr_path, O_RDONLY, 0);
	CHECK(1331, pr_fd >= 0);
	n = 0;
	while ( n < (sl)sizeof(all) ) {
		sl r = sc3(NR_read, pr_fd, all + n, sizeof(all) - n);

		if ( r <= 0 ) break;
		n += r;
	}
	CHECK(1332, n == (sl)sizeof(all) && sc3(NR_read, pr_fd, &c, 1) == 0);
	for ( i = 0; i < NTHR; i++ ) cnt[i] = 0;
	for ( i = 0; i < NTHR * PA_ROUNDS; i++ ) {
		unsigned char *q = all + i * PA_LEN;

		for ( k = 1; k < PA_LEN; k++ ) CHECK(1333, q[k] == q[0]);
		CHECK(1334, ( q[0] >> 6 ) < NTHR);
		/* a thread's chunks in the order it wrote them */
		CHECK(1335, ( q[0] & 63 ) == ( cnt[q[0] >> 6] & 63 ));
		cnt[q[0] >> 6]++;
	}
	for ( i = 0; i < NTHR; i++ ) CHECK(1336, cnt[i] == PA_ROUNDS);
	sc1(NR_close, pr_fd);
	CHECK(1337, sc3(NR_unlinkat, AT_FDCWD, pr_path, 0) == 0);

	/* a pipe has no offset */
	CHECK(1340, sc2(NR_pipe2, p, O_CLOEXEC) == 0);
	CHECK(1341, sc4(NR_pread64_P, p[0], &c, 1, 0) == -ESPIPE_P);
	CHECK(1342, sc4(NR_pwrite64_P, p[1], "y", 1, 0) == -ESPIPE_P);
	CHECK(1343, sc3(NR_lseek, p[0], 0, 1) == -ESPIPE_P);	/* GNU grep asks where stdin is */
	CHECK(1344, sc4(NR_fallocate, p[1], 0, 0, 1) == -ESPIPE_P);
	sc1(NR_close, p[0]);
	sc1(NR_close, p[1]);
	out("prw ok\n");
}

/* ---------------------------------------------------------------- epoll's items are open files (design 5.10.11) */

#if defined(__aarch64__)
#define NR_dup_E		23
#define NR_dup3_E		24
#else
#define NR_dup_E		32
#define NR_dup3_E		292
#endif

static int epf_fd, epf_to;

/* A child sharing its parent's open files closes its copy of one and gives the number to another */
static sl epf_child( void *arg, ul mark )
{
	(void)arg;
	(void)mark;
	sc1(NR_close, epf_fd);
	sc3(NR_dup3_E, epf_to, epf_fd, 0);
	return 0;
}

static void epf_vfork( int fd, int to )
{
	static unsigned char stk[8192] __attribute__((aligned(16)));
	int st = -1;
	sl pid;

	epf_fd = fd;
	epf_to = to;
	pid = lxclone(CLONE_VM | CLONE_VFORK | SIGCHLD, stk + sizeof(stk), epf_child, 0);
	CHECK(959, pid > 0 && sc4(NR_wait4, pid, &st, 0, 0) == pid && st == 0);
}

/*
 * epfile: an item of an epoll is the open file and the number it was
 * added by, as Linux keeps it. A child's closing of its copy (vfork, the
 * number given to another file) leaves the parent's item; the parent's
 * closing of the number while a dup names the file leaves it too, its
 * events still told, EPOLL_CTL_MOD of the closed number EBADF and of the
 * dup ENOENT; once no descriptor names the file the item is gone. For a
 * pipe of the file layer and for an eventfd of the Linux layer.
 */
static void t_epfile( void )
{
	int p[2], q[2], ep, a, b, e, e2;
	unsigned ev = 0;
	ul data = 0, one = 1;
	char c;

	CHECK(950, sc2(NR_pipe2, p, 0) == 0);
	ep = (int)sc1(NR_epoll_create1, 0);
	CHECK(951, ep >= 0);
	a = p[0];
	CHECK(952, ev_ctl(ep, EP_ADD, a, EPOLLIN, 0x11) == 0);

	/* the child's own copy closed and its number given to the write end */
	epf_vfork(a, p[1]);
	sc3(NR_write, p[1], "x", 1);
	CHECK(960, ev_wait(ep, 0, &ev, &data) == 1 && data == 0x11);
	CHECK(961, ev_ctl(ep, EP_MOD, a, EPOLLIN, 0x12) == 0);
	CHECK(962, sc3(NR_read, a, &c, 1) == 1);

	/* the number closed while a dup names the file */
	b = (int)sc1(NR_dup_E, a);
	CHECK(963, b >= 0);
	sc1(NR_close, a);
	sc3(NR_write, p[1], "y", 1);
	CHECK(964, ev_wait(ep, 0, &ev, &data) == 1 && data == 0x12);
	CHECK(965, ev_ctl(ep, EP_MOD, a, EPOLLIN, 0x13) == -9);	/* EBADF */
	CHECK(966, ev_ctl(ep, EP_MOD, b, EPOLLIN, 0x13) == -2);	/* ENOENT */
	CHECK(967, ev_ctl(ep, EP_ADD, b, EPOLLIN, 0x14) == 0);
	CHECK(968, sc3(NR_read, b, &c, 1) == 1);

	/* every descriptor of it closed: its items gone, its numbers free for others */
	sc1(NR_close, b);
	sc1(NR_close, p[1]);
	CHECK(969, ev_wait(ep, 0, &ev, &data) == 0);
	CHECK(970, sc2(NR_pipe2, q, 0) == 0);
	CHECK(971, ev_ctl(ep, EP_MOD, a, EPOLLIN, 0x15) == ( q[0] == a || q[1] == a ? -2 : -9 ));
	CHECK(972, ev_wait(ep, 0, &ev, &data) == 0);
	sc1(NR_close, q[0]);
	sc1(NR_close, q[1]);

	/* the same of an object of the Linux layer */
	e = (int)sc2(NR_eventfd2, 0, 0);
	CHECK(973, e >= 0);
	CHECK(974, sc2(NR_pipe2, q, 0) == 0);
	CHECK(975, ev_ctl(ep, EP_ADD, e, EPOLLIN, 0x21) == 0);
	epf_vfork(e, q[1]);
	sc3(NR_write, e, &one, 8);
	CHECK(976, ev_wait(ep, 0, &ev, &data) == 1 && data == 0x21);
	CHECK(977, ev_ctl(ep, EP_MOD, e, EPOLLIN, 0x22) == 0);
	e2 = (int)sc1(NR_dup_E, e);
	CHECK(978, e2 >= 0);
	sc1(NR_close, e);
	CHECK(979, ev_wait(ep, 0, &ev, &data) == 1 && data == 0x22);	/* still counted */
	CHECK(980, ev_ctl(ep, EP_DEL, e, 0, 0) == -9);
	sc1(NR_close, e2);
	CHECK(981, ev_wait(ep, 0, &ev, &data) == 0);
	sc1(NR_close, q[0]);
	sc1(NR_close, q[1]);
	sc1(NR_close, ep);
	out("epfile ok\n");
}

/* ---------------------------------------------------------------- keys read in raw mode (design 5.10.6) */

#define TCGETS_T		0x5401
#define TCSETSW_T		0x5403
#define TIOCGWINSZ_T		0x5413
#define TIOCGPTN_T		0x80045430
#define O_NONBLOCK_T		0x800
#define O_NOCTTY_T		0x100
#define EPOLLHUP_T		0x10
#define EPOLLONESHOT_T		( 1U << 30 )
#if defined(__aarch64__)
#define NR_fcntl_T		25
#else
#define NR_fcntl_T		72
#endif

/* "head HEX\n" in one write, so a reader of the terminal sees the line whole */
static void outhex( const char *head, const unsigned char *b, sl n )
{
	static const char hx[] = "0123456789abcdef";
	char t[160];
	sl i, k = 0;

	while ( *head != 0 && k < 32 ) t[k++] = *head++;
	for ( i = 0; i < n && k < (sl)sizeof(t) - 3; i++ ) {
		t[k++] = hx[b[i] >> 4];
		t[k++] = hx[b[i] & 15];
	}
	t[k++] = '\n';
	sc3(NR_write, 1, t, k);
}

/* "head N\n" in one write */
static void outkv( const char *head, sl v )
{
	char t[64];
	char d[24];
	int i = 23, neg = v < 0;
	ul u = neg ? (ul)-v : (ul)v;
	sl k = 0;

	while ( *head != 0 && k < 32 ) t[k++] = *head++;
	d[i] = 0;
	do { d[--i] = (char)( '0' + u % 10 ); u /= 10; } while ( u != 0 );
	if ( neg ) d[--i] = '-';
	while ( d[i] != 0 ) t[k++] = d[i++];
	t[k++] = '\n';
	sc3(NR_write, 1, t, k);
}

/* A child as a program of Bun starts one: its standard input closed (made /dev/null) before it ends */
static sl ti_child( void *arg, ul mark )
{
	(void)arg;
	(void)mark;
	sc1(NR_close, 0);
	return 0;
}

/*
 * ttyin: the terminal of 0 set as a program of Bun sets it for keys
 * (raw: no ICANON, ECHO, ISIG, IEXTEN, ICRNL, IXON; VMIN 1, TCSETSW),
 * TIOCGPTN asked (a slave refuses it), the terminal opened again by the
 * name /proc/self/fd/0 leads to when that name is the same file as 0
 * (stat against fstat), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC,
 * the modes of the full-screen programs turned on (bracketed paste,
 * focus reports, the keyboard protocol of the flags), and the keys read
 * from that descriptor through epoll with EPOLLONESHOT armed again
 * after each event. Every step is told ("ttyin ..."); each read as
 * "ttyin got HEX". At s a child is started with vfork, whose closing of
 * its own 0 is not to take the parent's 0 out of the epoll they share
 * ("ttyin child N"). It ends at q, or after secs seconds with nothing.
 */
static void t_ttyin( sl secs )
{
	unsigned char tio[60], raw[60], b[256];
	char path[256];
	unsigned long st0[16], st1[16];
	unsigned short ws[4];
	unsigned ev = 0;
	ul data = 0;
	sl n, fd, ep, quiet = 0, done = 0;
	unsigned *w;

	CHECK(940, sc3(NR_ioctl, 0, TCGETS_T, tio) == 0);
	__builtin_memcpy(raw, tio, sizeof(raw));
	w = (unsigned *)raw;
	w[0] &= ~( 0x2U | 0x100U | 0x10U | 0x20U | 0x400U );	/* BRKINT ICRNL INPCK ISTRIP IXON */
	w[1] |= 0x4U;						/* ONLCR */
	w[2] |= 0x30U;						/* CS8 */
	w[3] &= ~( 0x8U | 0x2U | 0x8000U | 0x1U );		/* ECHO ICANON IEXTEN ISIG */
	raw[17 + 6] = 1;					/* VMIN */
	raw[17 + 5] = 0;					/* VTIME */
	CHECK(941, sc3(NR_ioctl, 0, TCSETSW_T, raw) == 0);

	n = sc3(NR_ioctl, 0, TIOCGPTN_T, &ws);
	outkv("ttyin ptn ", n);
	n = sc4(NR_readlinkat, AT_FDCWD, "/proc/self/fd/0", path, sizeof(path) - 1);
	if ( n > 0 ) {
		path[n] = 0;
		out("ttyin name ");
		out(path);
		out("\n");
	} else {
		outkv("ttyin name errno ", n);
	}
	fd = -1;
	if ( n > 0 ) {
		sl a = sc4(NR_newfstatat, AT_FDCWD, path, st0, 0);
		sl c = sc2(NR_fstat, 0, st1);

		out("ttyin stat ");
		outn(a);
		out(" dev ");
		outn((sl)st0[0]);
		out(" ino ");
		outn((sl)st0[1]);
		out(" fstat ");
		outn(c);
		out(" dev ");
		outn((sl)st1[0]);
		out(" ino ");
		outn((sl)st1[1]);
		out("\n");
		if ( a == 0 && c == 0 && st0[0] == st1[0] && st0[1] == st1[1] ) {
			fd = sc4(NR_openat, AT_FDCWD, path, O_RDONLY | O_NONBLOCK_T | O_NOCTTY_T | O_CLOEXEC, 0);
			outkv("ttyin reopen ", fd);
		}
	}
	if ( fd < 0 ) {
		/* no name of its own: 0 itself, made not to wait */
		fd = 0;
		(void)sc3(NR_fcntl_T, 0, 4, O_NONBLOCK_T);		/* F_SETFL */
	}

	n = sc3(NR_ioctl, 1, TIOCGWINSZ_T, ws);
	out("ttyin winsz ");
	outn(n);
	out(" ");
	outn(ws[1]);
	out("x");
	outn(ws[0]);
	out("\n");
	out("\033[?2004h\033[?1004h\033[>1u");

	ep = sc1(NR_epoll_create1, O_CLOEXEC);
	CHECK(942, ep >= 0);
	n = sc3(NR_read, fd, b, sizeof(b));
	outkv("ttyin first read ", n);
	if ( n > 0 ) {
		outhex("ttyin got ", b, n);
	}
	CHECK(943, ev_ctl(ep, EP_ADD, (int)fd, EPOLLIN | EPOLLHUP_T | EPOLLONESHOT_T, 0x77) == 0);
	out("ttyin ready\n");
	while ( !done && quiet < secs ) {
		n = ev_wait((int)ep, 1000, &ev, &data);
		if ( n == 0 ) {
			quiet++;
			continue;
		}
		if ( n < 0 ) {
			outkv("ttyin epoll errno ", n);
			break;
		}
		quiet = 0;
		for ( ;; ) {
			n = sc3(NR_read, fd, b, sizeof(b));
			if ( n <= 0 ) break;
			outhex("ttyin got ", b, n);
			for ( sl i = 0; i < n; i++ ) {
				if ( b[i] == 'q' ) done = 1;
				if ( b[i] == 's' ) {
					static unsigned char stk[8192] __attribute__((aligned(16)));
					int st = -1;
					sl pid = lxclone(CLONE_VM | CLONE_VFORK | SIGCHLD, stk + sizeof(stk), ti_child, 0);

					if ( pid > 0 ) (void)sc4(NR_wait4, pid, &st, 0, 0);
					outkv("ttyin child ", st);
				}
			}
		}
		if ( n != -EAGAIN ) outkv("ttyin read ", n);
		if ( n == 0 ) break;
		n = ev_ctl(ep, EP_MOD, (int)fd, EPOLLIN | EPOLLHUP_T | EPOLLONESHOT_T, 0x77);
		if ( n != 0 ) {
			outkv("ttyin epoll_ctl errno ", n);
			quit(944);
		}
	}
	out("\033[<u\033[?1004l\033[?2004l");
	(void)sc3(NR_ioctl, 0, TCSETSW_T, tio);
	out(done ? "ttyin ok\n" : "ttyin nothing\n");
	if ( !done ) quit(945);
}

/* ---------------------------------------------------------------- stat, access and open agree (design 5.10.3, 7.2) */

#define NR_faccessat2_D		439
#define AT_EACCESS_D		0x200
#define O_RDONLY_D		0
#define O_WRONLY_D		0x1
#define O_TRUNC_D		0x200
#define MAP_PRIVATE_D		0x02
#define EBUSY_D			16
#if defined(__aarch64__)
#define NR_getuid_D		174
#define NR_getgid_D		176
#define NR_getgroups_D		158
#define NR_pread64_D		67
#define NR_pwrite64_D		68
#define ST_MODE_D		16
#define ST_UID_D		24
#define ST_GID_D		28
#else
#define NR_getuid_D		102
#define NR_getgid_D		104
#define NR_getgroups_D		115
#define NR_pread64_D		17
#define NR_pwrite64_D		18
#define ST_MODE_D		24
#define ST_UID_D		28
#define ST_GID_D		32
#endif

static unsigned char dbuf[1 << 20], dbuf2[1 << 20];

static void outo( ul v )
{
	char b[24];
	int i = 23;

	b[i] = 0;
	do { b[--i] = (char)( '0' + ( v & 7 ) ); v >>= 3; } while ( v != 0 );
	out(b + i);
}

/* Whether the caller is in group gid: its own or one of its others */
static int in_grp( unsigned int gid )
{
	static unsigned int g[64];
	sl n = sc2(NR_getgroups_D, 64, g), i;

	if ( (unsigned int)sc1(NR_getgid_D, 0) == gid ) return 1;
	for ( i = 0; i < n; i++ ) if ( g[i] == gid ) return 1;
	return 0;
}

static int acc_bad;

static void acc_mis( const char *what, const char *p )
{
	out("MISMATCH ");
	out(what);
	out(" ");
	out(p);
	out("\n");
	acc_bad++;
}

/*
 * acc path...: for each, what stat says (mode, uid, gid, the class the
 * caller is in), what access and faccessat2 with AT_EACCESS answer for
 * R_OK, W_OK and X_OK, what open to read and a read (getdents of a
 * directory) and open to write give, on one line; a MISMATCH line for
 * each of them that does not agree with another: access and open, and
 * for one who is not the system the bits of the caller's class and
 * access. Opening to write writes nothing. "acc done N", N mismatches.
 */
static void acc_one( const char *p )
{
	unsigned char *st = dbuf2;
	sl r, aR, aW, aX, eR, eW, oR, rd = 0, oW = 0, cw = 0, fd;
	unsigned int mode, uid, gid, me = (unsigned int)sc1(NR_getuid_D, 0), cls;
	int dir, reg;

	r = sc4(NR_newfstatat, AT_FDCWD, p, st, 0);
	if ( r < 0 ) {
		out("acc ");
		out(p);
		outkv(" stat ", r);
		return;
	}
	mode = *(unsigned int *)( st + ST_MODE_D );
	uid = *(unsigned int *)( st + ST_UID_D );
	gid = *(unsigned int *)( st + ST_GID_D );
	cls = ( uid == me ? mode >> 6 : in_grp(gid) ? mode >> 3 : mode ) & 7;
	dir = ( mode & 0170000 ) == 0040000;
	reg = ( mode & 0170000 ) == 0100000;
	aR = sc3(NR_faccessat_U, AT_FDCWD, p, 4);
	aW = sc3(NR_faccessat_U, AT_FDCWD, p, 2);
	aX = sc3(NR_faccessat_U, AT_FDCWD, p, 1);
	eR = sc4(NR_faccessat2_D, AT_FDCWD, p, 4, AT_EACCESS_D);
	eW = sc4(NR_faccessat2_D, AT_FDCWD, p, 2, AT_EACCESS_D);
	oR = sc4(NR_openat, AT_FDCWD, p, O_RDONLY_D | ( dir ? O_DIRECTORY_C : 0 ) | O_CLOEXEC, 0);
	if ( oR >= 0 ) {
		rd = dir ? sc3(NR_getdents64, oR, dbuf, 4096) : sc3(NR_read, oR, dbuf, 64);
		sc1(NR_close, oR);
	}
	if ( reg ) {
		oW = fd = sc4(NR_openat, AT_FDCWD, p, O_WRONLY_D | O_CLOEXEC, 0);
		if ( fd >= 0 ) cw = sc1(NR_close, fd);
	}
	out("acc ");
	out(p);
	out(" mode ");
	outo(mode);
	outkv(" uid ", uid);
	outkv(" gid ", gid);
	outkv(" cls ", cls);
	outkv(" aR ", aR);
	outkv(" aW ", aW);
	outkv(" aX ", aX);
	outkv(" eR ", eR);
	outkv(" eW ", eW);
	outkv(" oR ", oR >= 0 ? 0 : oR);
	outkv(" rd ", rd);
	if ( reg ) {
		outkv(" oW ", oW >= 0 ? 0 : oW);
		outkv(" cw ", cw);
	}
	out("\n");
	if ( ( aR == 0 ) != ( oR >= 0 ) ) acc_mis("R access/open", p);
	if ( oR >= 0 && rd < 0 ) acc_mis("R open/read", p);
	if ( eR != aR || eW != aW ) acc_mis("AT_EACCESS", p);
	if ( reg && oW != -EBUSY_D && ( aW == 0 ) != ( oW >= 0 ) ) acc_mis("W access/open", p);
	if ( me != 0 ) {
		if ( ( ( cls & 4 ) != 0 ) != ( aR == 0 ) ) acc_mis("R mode/access", p);
		if ( ( ( cls & 2 ) != 0 ) != ( aW == 0 ) && aW != -30 ) acc_mis("W mode/access", p);	/* EROFS */
		if ( dir && ( ( cls & 1 ) != 0 ) != ( aX == 0 ) ) acc_mis("X mode/access", p);
	}
}

/* A byte read from 0: the credentials the test gives after the start are set by now */
static void crd_gate( void )
{
	char c;

	(void)sc3(NR_read, 0, &c, 1);
}

/* asrun prog words...: prog run in this process once the credentials are set */
static void t_asrun( char **argv, char **envp )
{
	sl r;

	crd_gate();
	r = sc3(NR_execve, argv[2], argv + 2, envp);
	outkv("asrun execve ", r);
	out("\n");
	quit(2219);
}

static void t_acc( int argc, char **argv )
{
	int i;

	crd_gate();
	for ( i = 2; i < argc; i++ ) acc_one(argv[i]);
	outkv("acc done ", acc_bad);
	out("\n");
}

/* A simple sum of n bytes, to tell one text from another in what is said */
static ul dsum( const unsigned char *b, sl n )
{
	ul s = 0;
	sl i;

	for ( i = 0; i < n; i++ ) s = s * 31 + b[i];
	return s;
}

/*
 * docrd path: the file read whole in small pieces, its size as fstat and
 * lseek SEEK_END say it, a piece read again with pread from the middle
 * and the whole mapped (PROT_READ, MAP_PRIVATE): all the same bytes;
 * write to it refused (EBADF). "docrd ok <size> <sum>"
 */
static void t_docrd( const char *p )
{
	sl fd, n, tot = 0, size, h;
	unsigned char *m;

	crd_gate();
	fd = sc4(NR_openat, AT_FDCWD, p, O_RDONLY_D | O_CLOEXEC, 0);
	if ( fd < 0 ) {
		outkv("docrd open ", fd);
		out("\n");
		quit(2200);
	}
	CHECK(2201, sc2(NR_fstat, fd, dbuf2) == 0);
	size = *(sl *)( dbuf2 + ST_SIZE );
	while ( ( n = sc3(NR_read, fd, dbuf + tot, 1000) ) > 0 && tot + 1000 < (sl)sizeof(dbuf) ) tot += n;
	CHECK(2202, n >= 0);
	CHECK(2203, tot == size);
	CHECK(2204, sc3(NR_lseek, fd, 0, SEEK_END) == size);
	h = size / 2;
	if ( size > 0 ) {
		n = sc4(NR_pread64_D, fd, dbuf2, size - h < 16 ? size - h : 16, h);
		CHECK(2205, n > 0 && dsum(dbuf2, n) == dsum(dbuf + h, n));
		m = (unsigned char *)sc6(NR_mmap, 0, size, PROT_READ, MAP_PRIVATE_D, fd, 0);
		CHECK(2206, (unsigned long)m < (unsigned long)-4095L);
		CHECK(2207, dsum(m, size) == dsum(dbuf, size));
		sc2(NR_munmap, m, size);
	}
	CHECK(2208, sc3(NR_write, fd, "x", 1) == -9);
	sc1(NR_close, fd);
	outkv("docrd ok ", size);
	outkv(" ", (sl)( dsum(dbuf, size) & 0x7FFFFFFF ));
	out("\n");
}

/* The bytes of file src into dbuf: how many */
static sl src_read( const char *src )
{
	sl fd = sc4(NR_openat, AT_FDCWD, src, O_RDONLY_D | O_CLOEXEC, 0), n, tot = 0;

	CHECK(2210, fd >= 0);
	while ( ( n = sc3(NR_read, fd, dbuf + tot, 4096) ) > 0 ) tot += n;
	sc1(NR_close, fd);
	return tot;
}

/*
 * docwr path src [s]: the file opened O_WRONLY|O_TRUNC, the bytes of src
 * written in two halves (the second with pwrite), more after them cut
 * off again with ftruncate; with s fsync first. "docwr sync R" and
 * "docwr close R" say what each answered.
 */
static void t_docwr( const char *p, const char *src, int sync )
{
	sl n, h, fd, r;

	crd_gate();
	n = src_read(src);
	h = n / 2;
	fd = sc4(NR_openat, AT_FDCWD, p, O_WRONLY_D | O_TRUNC_D | O_CLOEXEC, 0);
	if ( fd < 0 ) {
		outkv("docwr open ", fd);
		out("\n");
		return;
	}
	CHECK(2211, sc3(NR_write, fd, dbuf, h) == h);
	CHECK(2212, sc4(NR_pwrite64_D, fd, dbuf + h, n - h, h) == n - h);
	CHECK(2213, sc3(NR_lseek, fd, 0, SEEK_END) == n);
	CHECK(2214, sc3(NR_write, fd, "XXXX", 4) == 4);
	CHECK(2215, sc2(NR_ftruncate, fd, n) == 0);
	if ( sync ) {
		r = sc1(NR_fsync, fd);
		outkv("docwr sync ", r);
		out("\n");
	}
	r = sc1(NR_close, fd);
	outkv("docwr close ", r);
	out("\n");
}

/*
 * docwait path src: the bytes of src written to the file opened
 * O_WRONLY|O_TRUNC, "docwait wrote" said, then a byte waited for on 0
 * before the close: "docwait close R"
 */
static void t_docwait( const char *p, const char *src )
{
	sl n, fd, r;
	char c;

	crd_gate();
	n = src_read(src);
	fd = sc4(NR_openat, AT_FDCWD, p, O_WRONLY_D | O_TRUNC_D | O_CLOEXEC, 0);
	if ( fd < 0 ) {
		outkv("docwait open ", fd);
		out("\n");
		return;
	}
	CHECK(2216, sc3(NR_write, fd, dbuf, n) == n);
	out("docwait wrote\n");
	(void)sc3(NR_read, 0, &c, 1);
	r = sc1(NR_close, fd);
	outkv("docwait close ", r);
	out("\n");
}

/* ---------------------------------------------------------------- locks, FIFOs, MAP_SHARED */

#if defined(__aarch64__)
#define NR_flock_K		32
#define NR_mknodat_K		33
#define NR_msync_K		227
#define NR_memfd_create_K	279
#else
#define NR_flock_K		73
#define NR_mknodat_K		259
#define NR_msync_K		26
#define NR_memfd_create_K	319
#endif

#define F_GETLK_K		5
#define F_SETLK_K		6
#define F_SETLKW_K		7
#define F_OFD_GETLK_K		36
#define F_OFD_SETLK_K		37
#define F_RDLCK_K		0
#define F_WRLCK_K		1
#define F_UNLCK_K		2
#define LOCK_EX_K		2
#define LOCK_NB_K		4
#define LOCK_UN_K		8
#define EDEADLK_K		35
#define ENXIO_K			6
#define EACCES_K		13
#define O_NONBLOCK_K		0x800
#define S_IFMT_K		0170000
#define S_IFIFO_K		0010000
#define S_IFREG_K		0100000
#define MAP_SHARED_K		0x01
#define MS_SYNC_K		4
#define MFD_CLOEXEC_K		1

struct lxfl { short type; short whence; int pad; sl start; sl len; int pid; int pad2; };

static char lk_path[256];

static void lk_name( const char *dir, const char *name )
{
	pm_cat(lk_path, dir, name);
}

static int lk_open( void )
{
	return (int)sc4(NR_openat, AT_FDCWD, lk_path, O_RDWR_C | O_CREAT_C, 0644);
}

/* fcntl's lock of [start, start + len) */
static sl lk( int fd, int cmd, int type, sl start, sl len )
{
	struct lxfl f;

	f.type = (short)type;
	f.whence = SEEK_SET;
	f.pad = 0;
	f.start = start;
	f.len = len;
	f.pid = 0;
	f.pad2 = 0;
	return sc3(NR_fcntl_FC, fd, cmd, &f);
}

static int lk_wait( sl pid )
{
	int st = -1;

	if ( sc4(NR_wait4, pid, &st, 0, 0) != pid ) return -1;
	return st;
}

/*
 * lock DIR: the record locks of fcntl between processes (a conflict,
 * F_GETLK naming the holder, a child's not its parent's, gone as the
 * child ends and as any descriptor of the file is closed), F_SETLKW
 * waiting for the holder, broken by a handler (EINTR), a deadlock found
 * (EDEADLK), the locks of an open file (F_OFD_SETLK, flock); then
 * execve of self (this program's path) into "lockexec", which finds
 * the lock kept
 */
static void t_lock( const char *dir, const char *self, char **envp )
{
	struct lxfl q;
	int	fd, f2, fa, fb, p[2];
	sl	me = sc1(NR_getpid, 0), pid;
	char	c;
	char	*av[5];

	lk_name(dir, "/lxlock.bin");
	fd = lk_open();
	CHECK(5300, fd >= 0);

	/* a conflict, F_GETLK, a child's own lock */
	CHECK(5301, lk(fd, F_SETLK_K, F_WRLCK_K, 0, 10) == 0);
	pid = do_fork();
	if ( pid == 0 ) {
		f2 = lk_open();
		if ( lk(f2, F_SETLK_K, F_WRLCK_K, 5, 10) != -EAGAIN ) quit(1);
		q.type = F_WRLCK_K; q.whence = SEEK_SET; q.start = 5; q.len = 10; q.pid = 0;
		if ( sc3(NR_fcntl_FC, f2, F_GETLK_K, &q) != 0 ) quit(2);
		if ( q.type != F_WRLCK_K || q.pid != me || q.start != 0 || q.len != 10 ) quit(3);
		if ( lk(f2, F_SETLK_K, F_WRLCK_K, 10, 10) != 0 ) quit(4);
		if ( lk(fd, F_SETLK_K, F_RDLCK_K, 0, 1) != -EAGAIN ) quit(5);	/* the parent's, through the same open file */
		quit(0);
	}
	CHECK(5302, lk_wait(pid) == 0);
	CHECK(5303, lk(fd, F_SETLK_K, F_WRLCK_K, 10, 10) == 0);	/* the child's went with it */
	q.type = F_WRLCK_K; q.whence = SEEK_SET; q.start = 0; q.len = 0; q.pid = 0;
	CHECK(5304, sc3(NR_fcntl_FC, fd, F_GETLK_K, &q) == 0 && q.type == F_UNLCK_K);	/* its own do not conflict */

	/* any descriptor of the file closed: the process's locks of it gone */
	f2 = lk_open();
	CHECK(5305, f2 >= 0);
	sc1(NR_close, f2);
	pid = do_fork();
	if ( pid == 0 ) {
		f2 = lk_open();
		quit(( lk(f2, F_SETLK_K, F_WRLCK_K, 0, 20) == 0 ) ? 0 : 1);
	}
	CHECK(5306, lk_wait(pid) == 0);

	/* F_SETLKW waits until the holder ends */
	CHECK(5307, sc2(NR_pipe2, p, 0) == 0);
	pid = do_fork();
	if ( pid == 0 ) {
		f2 = lk_open();
		if ( lk(f2, F_SETLK_K, F_WRLCK_K, 0, 1) != 0 ) quit(1);
		sc3(NR_write, p[1], "x", 1);
		nap(200);
		quit(0);
	}
	CHECK(5308, sc3(NR_read, p[0], &c, 1) == 1);
	CHECK(5309, lk(fd, F_SETLK_K, F_WRLCK_K, 0, 1) == -EAGAIN);
	CHECK(5310, lk(fd, F_SETLKW_K, F_WRLCK_K, 0, 1) == 0);
	CHECK(5311, lk_wait(pid) == 0);
	CHECK(5312, lk(fd, F_SETLK_K, F_UNLCK_K, 0, 0) == 0);

	/* a handler breaks the wait: EINTR without SA_RESTART */
	hits = 0;
	sig_on(SIGUSR1, h_count, 0, 0);
	pid = do_fork();
	if ( pid == 0 ) {
		f2 = lk_open();
		if ( lk(f2, F_SETLK_K, F_WRLCK_K, 0, 1) != 0 ) quit(1);
		sc3(NR_write, p[1], "x", 1);
		nap(150);
		sc2(NR_kill, sc1(NR_getppid, 0), SIGUSR1);
		nap(300);
		quit(0);
	}
	CHECK(5313, sc3(NR_read, p[0], &c, 1) == 1);
	CHECK(5314, lk(fd, F_SETLKW_K, F_WRLCK_K, 0, 1) == -EINTR && hits == 1);
	CHECK(5315, lk_wait(pid) == 0);

	/* a deadlock: the child waits for ours, we would wait for the child's */
	CHECK(5316, lk(fd, F_SETLK_K, F_WRLCK_K, 0, 1) == 0);
	pid = do_fork();
	if ( pid == 0 ) {
		f2 = lk_open();
		if ( lk(f2, F_SETLK_K, F_WRLCK_K, 1, 1) != 0 ) quit(1);
		sc3(NR_write, p[1], "x", 1);
		quit(( lk(f2, F_SETLKW_K, F_WRLCK_K, 0, 1) == 0 ) ? 0 : 2);
	}
	CHECK(5317, sc3(NR_read, p[0], &c, 1) == 1);
	nap(200);
	CHECK(5318, lk(fd, F_SETLKW_K, F_WRLCK_K, 1, 1) == -EDEADLK_K);
	CHECK(5319, lk(fd, F_SETLK_K, F_UNLCK_K, 0, 1) == 0);
	CHECK(5320, lk_wait(pid) == 0);
	sc1(NR_close, p[0]);
	sc1(NR_close, p[1]);

	/* the locks of an open file: two opens of one process conflict; gone at the last close */
	fa = lk_open();
	fb = lk_open();
	CHECK(5321, fa >= 0 && fb >= 0);
	CHECK(5322, lk(fa, F_OFD_SETLK_K, F_WRLCK_K, 100, 10) == 0);
	CHECK(5323, lk(fb, F_OFD_SETLK_K, F_WRLCK_K, 105, 10) == -EAGAIN);
	q.type = F_WRLCK_K; q.whence = SEEK_SET; q.start = 100; q.len = 1; q.pid = 0;
	CHECK(5324, sc3(NR_fcntl_FC, fb, F_OFD_GETLK_K, &q) == 0 && q.type == F_WRLCK_K && q.pid == -1);
	sc1(NR_close, fa);
	CHECK(5325, lk(fb, F_OFD_SETLK_K, F_WRLCK_K, 105, 10) == 0);
	sc1(NR_close, fb);
	fa = lk_open();
	fb = lk_open();
	CHECK(5326, sc2(NR_flock_K, fa, LOCK_EX_K) == 0);
	CHECK(5327, sc2(NR_flock_K, fb, LOCK_EX_K | LOCK_NB_K) == -EAGAIN);
	pid = do_fork();
	if ( pid == 0 ) {
		quit(( sc2(NR_flock_K, fa, LOCK_EX_K | LOCK_NB_K) == 0 ) ? 0 : 1);	/* the same open file's */
	}
	CHECK(5328, lk_wait(pid) == 0);
	sc1(NR_close, fa);
	CHECK(5329, sc2(NR_flock_K, fb, LOCK_EX_K | LOCK_NB_K) == 0);
	CHECK(5330, sc2(NR_flock_K, fb, LOCK_UN_K) == 0);
	sc1(NR_close, fb);

	/* execve keeps the process's locks: "lockexec" finds them held by this number */
	CHECK(5331, lk(fd, F_SETLK_K, F_WRLCK_K, 0, 1) == 0);
	av[0] = (char *)self;
	av[1] = "lockexec";
	av[2] = (char *)dir;
	av[3] = 0;
	sc3(NR_execve, self, av, envp);
	CHECK(5332, 0);
}

static void t_lockexec( const char *dir )
{
	struct lxfl q;
	sl	me = sc1(NR_getpid, 0), pid;
	int	f2;

	lk_name(dir, "/lxlock.bin");
	pid = do_fork();
	if ( pid == 0 ) {
		f2 = lk_open();
		q.type = F_WRLCK_K; q.whence = SEEK_SET; q.start = 0; q.len = 1; q.pid = 0;
		if ( sc3(NR_fcntl_FC, f2, F_GETLK_K, &q) != 0 ) quit(1);
		quit(( q.type == F_WRLCK_K && q.pid == me ) ? 0 : 2);
	}
	CHECK(5340, lk_wait(pid) == 0);
	sc3(NR_unlinkat, AT_FDCWD, lk_path, 0);
	out("lock ok\n");
}

/*
 * fifo DIR: a FIFO made by mknodat, a regular file by it too; the opens
 * of Linux (ENXIO for a writer without a reader with O_NONBLOCK, a
 * reader with it at once, a blocking open waiting for the other end),
 * bytes through it and the end of them
 */
static void t_fifo( const char *dir )
{
	unsigned mode;
	sl	mt, pid;
	int	r, w;
	char	b[4];

	lk_name(dir, "/lxfifo");
	sc3(NR_unlinkat, AT_FDCWD, lk_path, 0);
	CHECK(5350, sc4(NR_mknodat_K, AT_FDCWD, lk_path, S_IFIFO_K | 0644, 0) == 0);
	CHECK(5351, st_of(AT_FDCWD, lk_path, &mode, &mt) >= 0 && ( mode & S_IFMT_K ) == S_IFIFO_K);
	CHECK(5352, sc4(NR_openat, AT_FDCWD, lk_path, O_WRONLY_C | O_NONBLOCK_K, 0) == -ENXIO_K);
	r = (int)sc4(NR_openat, AT_FDCWD, lk_path, O_RDONLY | O_NONBLOCK_K, 0);
	CHECK(5353, r >= 0);
	CHECK(5354, sc3(NR_read, r, b, 4) == 0);		/* no writer: the end */
	w = (int)sc4(NR_openat, AT_FDCWD, lk_path, O_WRONLY_C | O_NONBLOCK_K, 0);
	CHECK(5355, w >= 0);
	CHECK(5356, sc3(NR_write, w, "ab", 2) == 2);
	CHECK(5357, sc3(NR_read, r, b, 4) == 2 && b[0] == 'a' && b[1] == 'b');
	sc1(NR_close, w);
	sc1(NR_close, r);

	pid = do_fork();
	if ( pid == 0 ) {
		w = (int)sc4(NR_openat, AT_FDCWD, lk_path, O_WRONLY_C, 0);	/* waits for the reader */
		if ( w < 0 ) quit(1);
		quit(( sc3(NR_write, w, "hi", 2) == 2 ) ? 0 : 2);
	}
	nap(100);
	r = (int)sc4(NR_openat, AT_FDCWD, lk_path, O_RDONLY, 0);
	CHECK(5358, r >= 0);
	CHECK(5359, sc3(NR_read, r, b, 2) == 2 && b[0] == 'h' && b[1] == 'i');
	CHECK(5360, lk_wait(pid) == 0);
	CHECK(5361, sc3(NR_read, r, b, 2) == 0);
	sc1(NR_close, r);
	CHECK(5362, sc3(NR_unlinkat, AT_FDCWD, lk_path, 0) == 0);

	lk_name(dir, "/lxmknod.bin");
	sc3(NR_unlinkat, AT_FDCWD, lk_path, 0);
	CHECK(5363, sc4(NR_mknodat_K, AT_FDCWD, lk_path, S_IFREG_K | 0644, 0) == 0);
	CHECK(5364, st_of(AT_FDCWD, lk_path, &mode, &mt) == 0 && ( mode & S_IFMT_K ) == S_IFREG_K);
	CHECK(5365, sc4(NR_mknodat_K, AT_FDCWD, lk_path, S_IFREG_K | 0644, 0) == -17);	/* EEXIST */
	sc3(NR_unlinkat, AT_FDCWD, lk_path, 0);
	out("fifo ok\n");
}

static int bytes_are( const volatile char *p, const char *s )
{
	while ( *s != 0 ) {
		if ( *p++ != *s++ ) return 0;
	}
	return 1;
}

static void put_bytes( volatile char *p, const char *s )
{
	while ( *s != 0 ) *p++ = *s++;
}

/* A child that maps fd's first n bytes shared itself and writes s at off; its exit code */
static int shm_child_put( int fd, sl n, sl off, const char *s )
{
	sl	pid = do_fork();
	volatile char *m;

	if ( pid == 0 ) {
		m = (volatile char *)sc6(NR_mmap, 0, n, PROT_READ | PROT_WRITE, MAP_SHARED_K, fd, 0);
		if ( (sl)m < 0 ) quit(1);
		put_bytes(m + off, s);
		sc2(NR_munmap, (sl)m, n);
		quit(0);
	}
	return lk_wait(pid);
}

/*
 * shm DIR: MAP_SHARED of a file: a fork's child and another mapping of
 * another process see the same pages, msync and munmap write them to
 * the file, a write of the file is seen in them; of no file, shared
 * with a child; a futex in it woken from another process; EACCES for a
 * writable one of a file opened to read
 */
static void t_shm( const char *dir )
{
	volatile char *m;
	volatile int *a;
	char	b[8];
	int	fd, ro;
	sl	pid;
	struct ts tmo;

	lk_name(dir, "/lxshm.bin");
	fd = (int)sc4(NR_openat, AT_FDCWD, lk_path, O_RDWR_C | O_CREAT_C | O_TRUNC_C, 0644);
	CHECK(5370, fd >= 0);
	CHECK(5371, sc2(NR_ftruncate, fd, 8192) == 0);
	m = (volatile char *)sc6(NR_mmap, 0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED_K, fd, 0);
	CHECK(5372, (sl)m > 0);
	put_bytes(m, "parent");
	pid = do_fork();
	if ( pid == 0 ) {
		if ( !bytes_are(m, "parent") ) quit(1);
		put_bytes(m + 100, "child");
		if ( sc3(NR_msync_K, (sl)m, 8192, MS_SYNC_K) != 0 ) quit(2);
		quit(0);
	}
	CHECK(5373, lk_wait(pid) == 0);
	CHECK(5374, bytes_are(m + 100, "child"));
	CHECK(5375, sc4(NR_pread64_P, fd, b, 5, 100) == 5 && bytes_are(b, "child"));
	CHECK(5376, shm_child_put(fd, 8192, 200, "again") == 0);
	CHECK(5377, bytes_are(m + 200, "again"));
	CHECK(5378, sc4(NR_pwrite64_P, fd, "WRT", 3, 300) == 3 && bytes_are(m + 300, "WRT"));
	put_bytes(m + 400, "unmap");
	CHECK(5379, sc2(NR_munmap, (sl)m, 8192) == 0);
	CHECK(5380, sc4(NR_pread64_P, fd, b, 5, 400) == 5 && bytes_are(b, "unmap"));
	sc1(NR_close, fd);
	ro = (int)sc4(NR_openat, AT_FDCWD, lk_path, O_RDONLY, 0);
	CHECK(5381, ro >= 0);
	CHECK(5382, sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED_K, ro, 0) == -EACCES_K);
	m = (volatile char *)sc6(NR_mmap, 0, 4096, PROT_READ, MAP_SHARED_K, ro, 0);
	CHECK(5383, (sl)m > 0 && bytes_are(m, "parent"));
	sc2(NR_munmap, (sl)m, 4096);
	sc1(NR_close, ro);
	sc3(NR_unlinkat, AT_FDCWD, lk_path, 0);

	/* of no file, and a futex in it */
	a = (volatile int *)sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED_K | MAP_ANONYMOUS, -1, 0);
	CHECK(5384, (sl)a > 0);
	pid = do_fork();
	if ( pid == 0 ) {
		a[0] = 42;
		tmo.sec = 3;
		tmo.nsec = 0;
		while ( a[1] == 0 ) {
			if ( sc6(NR_futex, (sl)( a + 1 ), FUTEX_WAIT, 0, (sl)&tmo, 0, 0) == -ETIMEDOUT ) quit(1);
		}
		quit(0);
	}
	nap(200);
	CHECK(5385, a[0] == 42);
	a[1] = 1;
	CHECK(5386, sc6(NR_futex, (sl)( a + 1 ), FUTEX_WAKE, 1, 0, 0, 0) >= 0);
	CHECK(5387, lk_wait(pid) == 0);
	sc2(NR_munmap, (sl)a, 4096);
	out("shm ok\n");
}

/* devshm: a file of /dev/shm as shm_open makes it, and memfd_create, each mapped by two processes */
static void t_devshm( void )
{
	volatile char *m;
	int	fd, mf;
	sl	pid;

	fd = (int)sc4(NR_openat, AT_FDCWD, "/dev/shm/lxtest.shm", O_RDWR_C | O_CREAT_C | O_TRUNC_C, 0600);
	CHECK(5390, fd >= 0);
	CHECK(5391, sc2(NR_ftruncate, fd, 4096) == 0);
	m = (volatile char *)sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED_K, fd, 0);
	CHECK(5392, (sl)m > 0);
	pid = do_fork();
	if ( pid == 0 ) {
		int f2 = (int)sc4(NR_openat, AT_FDCWD, "/dev/shm/lxtest.shm", O_RDWR_C, 0);

		quit(( f2 >= 0 && shm_child_put(f2, 4096, 0, "devshm") == 0 ) ? 0 : 1);
	}
	CHECK(5393, lk_wait(pid) == 0 && bytes_are(m, "devshm"));
	sc2(NR_munmap, (sl)m, 4096);
	sc1(NR_close, fd);
	CHECK(5394, sc3(NR_unlinkat, AT_FDCWD, "/dev/shm/lxtest.shm", 0) == 0);

	mf = (int)sc2(NR_memfd_create_K, "lxtest", MFD_CLOEXEC_K);
	CHECK(5395, mf >= 0);
	CHECK(5396, sc2(NR_ftruncate, mf, 4096) == 0);
	m = (volatile char *)sc6(NR_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED_K, mf, 0);
	CHECK(5397, (sl)m > 0);
	CHECK(5398, shm_child_put(mf, 4096, 10, "memfd") == 0 && bytes_are(m + 10, "memfd"));
	sc2(NR_munmap, (sl)m, 4096);
	sc1(NR_close, mf);
	out("devshm ok\n");
}


/*
 * What one stat costs as a Linux program sees it, in ns, n of each:
 * getpid (the way in and out of the kernel alone), stat and lstat of
 * path, fstat of it open, stat of a name not there beside it
 */
static sl bench_ns( const struct ts *a, const struct ts *b, sl n )
{
	return ( ( b->sec - a->sec ) * 1000000000 + ( b->nsec - a->nsec ) ) / n;
}

static void t_statbench( const char *path, sl n )
{
	static char st[256], none[512];
	struct ts t0, t1;
	sl i, k, fd;

	for ( k = 0; path[k] != 0 && k < 400; k++ ) none[k] = path[k];
	while ( k > 0 && none[k - 1] != '/' ) k--;
	for ( i = 0; "lxsb_none_here"[i] != 0; i++ ) none[k++] = "lxsb_none_here"[i];
	none[k] = 0;
	fd = sc4(NR_openat, AT_FDCWD, path, O_RDONLY, 0);
	if ( fd < 0 || n <= 0 ) {
		out("statbench: cannot open\n");
		quit(1);
	}
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t0);
	for ( i = 0; i < n; i++ ) sc1(NR_getpid, 0);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t1);
	out("statbench getpid "); outn(bench_ns(&t0, &t1, n)); out(" ns\n");
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t0);
	for ( i = 0; i < n; i++ ) sc4(NR_newfstatat_C, AT_FDCWD, path, st, 0);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t1);
	out("statbench stat "); outn(bench_ns(&t0, &t1, n)); out(" ns\n");
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t0);
	for ( i = 0; i < n; i++ ) sc4(NR_newfstatat_C, AT_FDCWD, path, st, 0x100);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t1);
	out("statbench lstat "); outn(bench_ns(&t0, &t1, n)); out(" ns\n");
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t0);
	for ( i = 0; i < n; i++ ) sc2(NR_fstat, fd, st);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t1);
	out("statbench fstat "); outn(bench_ns(&t0, &t1, n)); out(" ns\n");
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t0);
	for ( i = 0; i < n; i++ ) sc4(NR_newfstatat_C, AT_FDCWD, none, st, 0);
	sc2(NR_clock_gettime, CLOCK_MONOTONIC, &t1);
	out("statbench noent "); outn(bench_ns(&t0, &t1, n)); out(" ns\n");
	sc1(NR_close, fd);
	out("statbench ok\n");
}

void __attribute__((used)) lx_main( sl *sp )
{
	sl argc = sp[0], i;
	char **argv = (char **)( sp + 1 ), **envp = argv + argc + 1;
	const char *cmd = ( argc > 1 ) ? argv[1] : "hello";

	if ( seq(cmd, "hello") ) {
		out("hello lx\n");
	} else if ( seq(cmd, "args") ) {
		out("argc ");
		outn(argc);
		out("\n");
		for ( i = 2; i < argc; i++ ) {
			out("arg ");
			out(argv[i]);
			out("\n");
		}
		for ( i = 0; envp[i] != 0; i++ ) ;
		out("envc ");
		outn(i);
		out("\n");
	} else if ( seq(cmd, "auxv") ) {
		t_auxv(sp);
	} else if ( seq(cmd, "mem") ) {
		t_mem();
	} else if ( seq(cmd, "minaddr") ) {
		t_minaddr();
	} else if ( seq(cmd, "imgcode") ) {
		t_imgcode(sp);
	} else if ( seq(cmd, "time") ) {
		t_time();
	} else if ( seq(cmd, "file") && argc > 2 ) {
		t_file(argv[2]);
	} else if ( seq(cmd, "fmap") && argc > 2 ) {
		t_fmap(argv[2]);
	} else if ( seq(cmd, "dir") && argc > 2 ) {
		t_dir(argv[2]);
	} else if ( seq(cmd, "uid") && argc > 2 ) {
		t_uid(argv[2]);
	} else if ( seq(cmd, "prio") && argc > 2 ) {
		t_prio(num(argv[2]));
	} else if ( seq(cmd, "pipeino") ) {
		t_pipeino();
	} else if ( seq(cmd, "pw") ) {
		t_pw();
	} else if ( seq(cmd, "uname") ) {
		t_uname();
	} else if ( seq(cmd, "tls") ) {
		t_tls();
	} else if ( seq(cmd, "sig") ) {
		t_sig();
	} else if ( seq(cmd, "sigrestart") ) {
		t_sigrestart();
	} else if ( seq(cmd, "sigsuspend") ) {
		t_sigsuspend();
	} else if ( seq(cmd, "stopcont") ) {
		t_stopcont();
	} else if ( seq(cmd, "thread") ) {
		t_thread();
	} else if ( seq(cmd, "chld") ) {
		t_chld();
	} else if ( seq(cmd, "ev") ) {
		t_ev();
	} else if ( seq(cmd, "sfd") ) {
		t_sfd();
	} else if ( seq(cmd, "ino") ) {
		t_ino();
	} else if ( seq(cmd, "files") ) {
		t_files();
	} else if ( seq(cmd, "procfd") ) {
		t_procfd();
	} else if ( seq(cmd, "fdclose") ) {
		t_fdclose();
	} else if ( seq(cmd, "ftime") ) {
		t_ftime();
	} else if ( seq(cmd, "ftmode") && argc > 3 ) {
		t_ftmode(argv[2], num(argv[3]));
	} else if ( seq(cmd, "ftperm") && argc > 3 ) {
		t_ftperm(argv[2], argv[3][0] == '1');
	} else if ( seq(cmd, "acc") ) {
		t_acc((int)argc, argv);
	} else if ( seq(cmd, "docrd") && argc > 2 ) {
		t_docrd(argv[2]);
	} else if ( seq(cmd, "docwr") && argc > 3 ) {
		t_docwr(argv[2], argv[3], argc > 4 && argv[4][0] == 's');
	} else if ( seq(cmd, "docwait") && argc > 3 ) {
		t_docwait(argv[2], argv[3]);
	} else if ( seq(cmd, "asrun") && argc > 2 ) {
		t_asrun(argv, envp);
	} else if ( seq(cmd, "sock") ) {
		t_sock();
	} else if ( seq(cmd, "unix") ) {
		t_unix();
	} else if ( seq(cmd, "uxhold") && argc > 3 ) {
		t_uxhold(argv[2], num(argv[3]));
	} else if ( seq(cmd, "pmkdir") && argc > 2 ) {
		t_pmkdir(argv[2]);
	} else if ( seq(cmd, "pclose") && argc > 2 ) {
		t_pclose(argv[2]);
	} else if ( seq(cmd, "lock") && argc > 3 ) {
		t_lock(argv[2], argv[3], envp);
	} else if ( seq(cmd, "lockexec") && argc > 2 ) {
		t_lockexec(argv[2]);
	} else if ( seq(cmd, "fifo") && argc > 2 ) {
		t_fifo(argv[2]);
	} else if ( seq(cmd, "shm") && argc > 2 ) {
		t_shm(argv[2]);
	} else if ( seq(cmd, "devshm") ) {
		t_devshm();
	} else if ( seq(cmd, "prw") && argc > 2 ) {
		t_prw(argv[2]);
	} else if ( seq(cmd, "forkrd") ) {
		t_forkrd();
	} else if ( seq(cmd, "hlink") && argc > 2 ) {
		t_hlink(argv[2]);
	} else if ( seq(cmd, "ronames") && argc > 2 ) {
		t_ronames(argv[2]);
	} else if ( seq(cmd, "tcphost") && argc > 3 ) {
		t_tcphost(argv[2], argv[3]);
	} else if ( seq(cmd, "statbench") && argc > 3 ) {
		t_statbench(argv[2], num(argv[3]));
	} else if ( seq(cmd, "fork") ) {
		t_fork();
	} else if ( seq(cmd, "forkexec") && argc > 2 ) {
		t_forkexec(argv + 2, envp);
	} else if ( seq(cmd, "spawn") && argc > 2 ) {
		t_spawn(argv + 2, envp);
	} else if ( seq(cmd, "pipespawn") && argc > 2 ) {
		t_pipespawn(argv + 2, envp);
	} else if ( seq(cmd, "chldwait") && argc > 2 ) {
		t_chldwait(argv + 2, envp);
	} else if ( seq(cmd, "epfile") ) {
		t_epfile();
	} else if ( seq(cmd, "ttyin") ) {
		t_ttyin(( argc > 2 ) ? num(argv[2]) : 20);
	} else if ( seq(cmd, "exit") && argc > 2 ) {
		quit(num(argv[2]));
	} else {
		out("unknown\n");
		quit(99);
	}
	quit(0);
}
