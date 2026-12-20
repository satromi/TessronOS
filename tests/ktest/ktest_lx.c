/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_lx.c
 *	Linux programs run as they are (design 5.10): a static Linux program
 *	(tests/uprog/lxtest.c, /boot/LXTEST.ELF) started with TS_SPN_LINUX,
 *	its 1 and 2 a pipe the test reads, says what it found of the
 *	system calls it made and ends with the code it was told.
 */

#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/fs.h>
#include <ts/psx.h>
#include <ts/lx.h>
#include <ts/so.h>
IMPORT void knl_lx_tell( ID pid );

#include "ktest.h"
#include "obj/obj.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/xf.h>
#include <ts/blk.h>
#include "tstdlib.h"
#include "../../application/desktop/desktop.h"

#define LXTEST		"/boot/LXTEST.ELF"

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* Whether a contains b */
LOCAL BOOL s_has( CONST UB *a, INT n, CONST char *b )
{
	INT	i, j, k = s_len(b);

	for ( i = 0; i + k <= n; i++ ) {
		for ( j = 0; j < k && a[i + j] == (UB)b[j]; j++ ) ;
		if ( j == k ) return TRUE;
	}
	return FALSE;
}

/* Everything readable from fd until its end or ms: the first max - 1 bytes into buf, the rest read and dropped */
LOCAL INT read_all( INT fd, UB *buf, INT max, INT ms )
{
	T_FSPOLL p;
	UB	drop[256];
	INT	n = 0, r = 0, pr = 0;
	UD	t0 = 0, t1 = 0;

	(void)ts_get_mono(&t0);
	for ( ;; ) {
		p.fd = fd;
		p.events = FS_POLL_IN;
		p.revents = 0;
		pr = fs_poll(&p, 1, ms);
		if ( pr <= 0 ) break;
		if ( n < max - 1 ) {
			r = fs_read(fd, buf + n, max - 1 - n);
			if ( r > 0 ) n += r;
		} else {
			r = fs_read(fd, drop, sizeof(drop));
		}
		if ( r <= 0 ) break;
	}
	buf[n] = 0;
	if ( n == 0 ) {
		/* nothing said: why the reading stopped -- poll's answer (0: time out), what it told, the read's, how long */
		(void)ts_get_mono(&t1);
		tm_printf((UB *)"lx: read_all got nothing: poll %d revents 0x%x read %d after %d ms\n",
			  pr, (INT)p.revents, r, (INT)( ( t1 - t0 ) / 1000000ULL ));
	}
	return n;
}

/* The start-up argument of a Linux program: T_LXARG, the words, then the environment */
LOCAL INT lxarg_make( UB *a, INT max, CONST char *const *words, INT nw, CONST char *const *env, INT ne )
{
	T_LXARG	*h = (T_LXARG *)a;
	INT	at = sizeof(T_LXARG), i, k;

	h->argc = (UW)nw;
	h->envc = (UW)ne;
	for ( i = 0; i < nw + ne; i++ ) {
		CONST char *s = ( i < nw ) ? words[i] : env[i - nw];

		for ( k = 0; s[k] != 0 && at < max - 1; k++ ) a[at++] = (UB)s[k];
		a[at++] = 0;
	}
	return at;
}

/* The program at path run with the words; its output into out, its exit code into *p_code */
/* How long run_prog waits for the program's output and end (ms) */
LOCAL INT run_ms = 5000;
/* Whether run_prog keeps what the program said off the console (the caller shows it its own way) */
LOCAL BOOL run_quiet = FALSE;

LOCAL INT run_prog( CONST char *path, CONST char *const *words, INT nw, UB *out, INT max, INT *p_code )
{
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=dumb" };
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	p[2], in[2], fds[3], n;
	ID	pid;

	*p_code = -9999;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) return -1;
	if ( fs_pipe(p) < EX_OK ) {
		Kfree(a);
		return -1;
	}
	if ( fs_pipe(in) < EX_OK ) {
		fs_close(p[0]);
		fs_close(p[1]);
		Kfree(a);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = in[0];		/* its 0: a pipe nothing is written to */
	fds[1] = p[1];
	fds[2] = p[1];
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, words, nw, env, 3);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(path, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	if ( pid <= 0 ) {
		fs_close(p[0]);
		tm_printf((UB *)"lx: spawn %d\n", (INT)pid);
		return (INT)pid;
	}
	n = read_all(p[0], out, max, run_ms);
	fs_close(p[0]);
	if ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) {
		*p_code = ps.exitcd;
	} else {
		knl_lx_tell(pid);		/* still running: where it is */
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	if ( !run_quiet ) {
		tm_printf((UB *)"lx: %s %s said [%s] code %d\n", words[0], ( nw > 1 ) ? words[1] : "", out, *p_code);
	}
	return n;
}

LOCAL INT run( CONST char *const *words, INT nw, UB *out, INT max, INT *p_code )
{
	return run_prog(LXTEST, words, nw, out, max, p_code);
}

#define NEED_PROG()	do { T_FSTAT st_; if ( fs_stat(LXTEST, &st_) < EX_OK ) KT_SKIP("no " LXTEST); } while ( 0 )

LOCAL void test_hello( void )
{
	static CONST char *const w[] = { "lxtest", "hello" };
	UB	b[128];
	INT	n, code;

	NEED_PROG();
	n = run(w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "hello lx\n"));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_args( void )
{
	static CONST char *const w[] = { "lxtest", "args", "one", "日本語の 語" };
	UB	b[256];
	INT	n, code;

	NEED_PROG();
	n = run(w, 4, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "argc 4\narg one\narg 日本語の 語\nenvc 3\n"));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_exit( void )
{
	static CONST char *const w[] = { "lxtest", "exit", "42" };
	UB	b[64];
	INT	code;

	NEED_PROG();
	(void)run(w, 3, b, sizeof(b), &code);
	KT_ASSERT_EQ(code, 42);
}

#define SIMPLE(name, word, said) \
LOCAL void test_##name( void ) \
{ \
	static CONST char *const w[] = { "lxtest", word }; \
	UB	b[256]; \
	INT	n, code; \
\
	NEED_PROG(); \
	n = run(w, 2, b, sizeof(b), &code); \
	KT_ASSERT(s_has(b, n, said)); \
	KT_ASSERT_EQ(code, 0); \
}

SIMPLE(auxv, "auxv", "auxv ok\n")
SIMPLE(mem, "mem", "mem ok\n")
/* /proc/sys/vm/mmap_min_addr as Linux writes it, and nothing mapped below it */
SIMPLE(minaddr, "minaddr", "minaddr ok 65536\n")
SIMPLE(imgcode, "imgcode", "imgcode ok\n")
SIMPLE(time, "time", "time ok ")
SIMPLE(uname, "uname", "Linux ")
SIMPLE(tls, "tls", "tls ok\n")

LOCAL void test_file( void )
{
	static CONST char *const w[] = { "lxtest", "file", LXTEST };
	UB	b[128];
	INT	n, code;

	NEED_PROG();
	n = run(w, 3, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "file ok "));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_fmap( void )
{
	static CONST char *const w[] = { "lxtest", "fmap", "/boot/busybox.static" };
	UB	b[128];
	INT	n, code;
	T_FSTAT	st;

	NEED_PROG();
	if ( fs_stat("/boot/busybox.static", &st) < EX_OK ) KT_SKIP("no /boot/busybox.static");
	n = run(w, 3, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "fmap ok\n"));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_dir( void )
{
	static CONST char *const w[] = { "lxtest", "dir", "/boot" };
	UB	b[128];
	INT	n, code;

	NEED_PROG();
	n = run(w, 3, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "dir ok "));
	KT_ASSERT_EQ(code, 0);
}

/* ---------------------------------------------------------------- BusyBox, static with musl */

#define BUSYBOX		"/boot/busybox.static"
#define NEED_BUSYBOX()	do { T_FSTAT st_; if ( fs_stat(BUSYBOX, &st_) < EX_OK ) KT_SKIP("no " BUSYBOX " (tools/lx/testroot.sh)"); } while ( 0 )

LOCAL void bb( CONST char *const *w, INT nw, CONST char *said )
{
	static UB b[1024];
	INT	n, code;

	NEED_BUSYBOX();
	n = run_prog(BUSYBOX, w, nw, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, said));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_bb_echo( void )
{
	static CONST char *const w[] = { "busybox", "echo", "hello", "from", "musl" };
	bb(w, 5, "hello from musl\n");
}

LOCAL void test_bb_uname( void )
{
	static CONST char *const w[] = { "busybox", "uname", "-sm" };
	bb(w, 3, "Linux ");
}

LOCAL void test_bb_ls( void )
{
	static CONST char *const w[] = { "busybox", "ls", "-l", BUSYBOX };
	bb(w, 4, " " BUSYBOX "\n");
}

LOCAL void test_bb_wc( void )
{
	static CONST char *const w[] = { "busybox", "wc", "-c", BUSYBOX };
	bb(w, 4, BUSYBOX);
}

LOCAL void test_bb_sh( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c", "x=3; echo $((x * 7)) $PATH" };
	bb(w, 4, "21 /bin\n");
}

/* ---------------------------------------------------------------- BusyBox, dynamic with musl */

#define BUSYBOX_DYN	"/boot/busybox"
#ifdef CPU_CORE_X86_64
#define LDSO_NAME	"ld-musl-x86_64.so.1"
#else
#define LDSO_NAME	"ld-musl-aarch64.so.1"
#endif
#define LDSO_BOOT	"/boot/" LDSO_NAME
#define LDSO		"/lib/" LDSO_NAME

/* A copy of the file from at to, unless to is there already */
LOCAL ER copy_file( CONST char *from, CONST char *to )
{
	T_FSTAT	st;
	UB	*b;
	INT	in, out, n;
	ER	er = EX_OK;

	if ( fs_stat(to, &st) >= EX_OK ) return EX_OK;
	in = fs_open(from, O_RDONLY);
	if ( in < 0 ) return in;
	out = fs_open(to, O_WRONLY | O_CREAT | O_TRUNC);
	if ( out < 0 ) {
		fs_close(in);
		return out;
	}
	b = (UB *)Kmalloc(64 * 1024);
	if ( b == NULL ) {
		er = EX_NOMEM;
	}
	while ( er >= EX_OK && ( n = fs_read(in, b, 64 * 1024) ) > 0 ) {
		INT	w = fs_write(out, b, n);

		if ( w != n ) {
			er = ( w < 0 ) ? w : EX_NOSPC;	/* short: the volume is full */
			tm_printf((UB *)"lx: copy to %s: %d\n", to, er);
		}
	}
	if ( b != NULL ) Kfree(b);
	fs_close(in);
	fs_close(out);
	if ( er < EX_OK ) (void)fs_unlink(to);		/* nothing half copied left */
	return er;
}

/* ---------------------------------------------------------------- the pages of programs kept */

/*
 * The first "hello lx" of the file at path made "Hello lx", written in
 * place: its size stays, and its time as well within the second, so
 * that only what tells the change of the file shows it
 */
LOCAL ER patch_hello( CONST char *path )
{
	static CONST char said[] = "hello lx";
	UB	*b;
	D	off = 0;
	INT	fd, n, i, k;
	ER	er = EX_NOENT;

	fd = fs_open(path, O_RDWR);
	if ( fd < 0 ) return fd;
	b = (UB *)Kmalloc(64 * 1024);
	while ( b != NULL && er == EX_NOENT && fs_lseek(fd, off, SEEK_SET_) >= 0
		&& ( n = fs_read(fd, b, 64 * 1024) ) >= 8 ) {
		for ( i = 0; i + 8 <= n; i++ ) {
			for ( k = 0; k < 8 && b[i + k] == (UB)said[k]; k++ );
			if ( k == 8 ) break;
		}
		if ( i + 8 <= n ) {
			er = ( fs_lseek(fd, off + i, SEEK_SET_) >= 0 && fs_write(fd, "H", 1) == 1 ) ? EX_OK : EX_IO;
		} else {
			off += n - 7;		/* the words may lie across the end of what was read */
		}
	}
	if ( b != NULL ) Kfree(b);
	fs_close(fd);
	return er;
}

/*
 * The pages of a program are kept past its run (lx_load.c): the next run
 * of the same file takes them, and a file written in place is read anew.
 * On TSFS (a record of an object, its change serial) and on FAT (the file
 * layer telling the write), each copied to by the open with O_TRUNC.
 */
LOCAL void img_kept( CONST char *t )
{
	static CONST char *const w[] = { "lxtest", "hello" };
	static UB b[256];
	INT	n, code, i;

	(void)fs_unlink(t);
	KT_ASSERT(copy_file(LXTEST, t) >= EX_OK);
	for ( i = 0; i < 2; i++ ) {
		n = run_prog(t, w, 2, b, sizeof(b), &code);
		KT_ASSERT(s_has(b, n, "hello lx\n"));
		KT_ASSERT_EQ(code, 0);
	}
	KT_ASSERT_EQ(patch_hello(t), EX_OK);
	n = run_prog(t, w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "Hello lx\n"));
	KT_ASSERT_EQ(code, 0);
	(void)fs_unlink(t);
	KT_ASSERT(copy_file(LXTEST, t) >= EX_OK);	/* made anew, maybe on the clusters of the one unlinked */
	n = run_prog(t, w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "hello lx\n"));
	KT_ASSERT_EQ(code, 0);
	(void)fs_unlink(t);
}

LOCAL void test_imgkept( void )
{
	NEED_PROG();
	img_kept("/tmp/lxkept");
	img_kept("/boot/LXKEPT.ELF");
}

/*
 * The interpreter where the program names it (PT_INTERP): an object
 * named lib under the root, holding a copy of the one the disk of the
 * tests has in /boot
 */
LOCAL BOOL ldso_ready( void )
{
	T_FSTAT	st;
	ER	e1, e2;

	e1 = fs_stat(LDSO_BOOT, &st);
	e2 = fs_stat(BUSYBOX_DYN, &st);
	if ( e1 < EX_OK || e2 < EX_OK ) {
		if ( e1 != EX_NOENT || e2 != EX_NOENT ) {
			tm_printf((UB *)"lx: stat %s %d, %s %d\n", LDSO_BOOT, e1, BUSYBOX_DYN, e2);
		}
		return FALSE;
	}
	if ( fs_stat("/lib", &st) < EX_OK ) (void)fs_mkdir("/lib");
	e1 = copy_file(LDSO_BOOT, LDSO);
	if ( e1 < EX_OK ) tm_printf((UB *)"lx: copy %s to %s: %d\n", LDSO_BOOT, LDSO, e1);
	return ( e1 >= EX_OK );
}

#define NEED_LDSO()	do { if ( !ldso_ready() ) KT_SKIP("no " BUSYBOX_DYN " or " LDSO_BOOT " (tools/lx/testroot.sh)"); } while ( 0 )

LOCAL void bbd( CONST char *const *w, INT nw, CONST char *said )
{
	static UB b[1024];
	INT	n, code;

	NEED_LDSO();
	n = run_prog(BUSYBOX_DYN, w, nw, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, said));
	KT_ASSERT_EQ(code, 0);
}

/* The interpreter loaded with the program, run first, relocates itself and the program */
LOCAL void test_dyn_echo( void )
{
	static CONST char *const w[] = { "busybox", "echo", "hello", "from", "ld-musl" };
	bbd(w, 5, "hello from ld-musl\n");
}

LOCAL void test_dyn_sh( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c", "for i in 1 2 3; do echo -n $i; done; echo" };
	bbd(w, 4, "123\n");
}

/* ---------------------------------------------------------------- vfork, execve, wait4 */

/* lxtest's spawn: clone(CLONE_VM | CLONE_VFORK) on a stack of its own, execve, wait4 */
LOCAL void spawn( CONST char *const *w, INT nw, CONST char *said, CONST char *said2 )
{
	static UB b[1024];
	INT	n, code;

	NEED_PROG();
	NEED_BUSYBOX();
	n = run(w, nw, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, said));
	if ( said2 != NULL ) KT_ASSERT(s_has(b, n, said2));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_spawn( void )
{
	static CONST char *const w[] = { "lxtest", "spawn", BUSYBOX, "busybox", "echo", "spawned" };
	spawn(w, 6, "spawned\n", "spawn ok status 0\n");
}

/* The child's exit code through wait4 */
LOCAL void test_spawn_code( void )
{
	static CONST char *const w[] = { "lxtest", "spawn", BUSYBOX, "busybox", "sh", "-c", "exit 3" };
	spawn(w, 7, "spawn ok status 768\n", NULL);
}

/* A failed execve returns to the child: its errno back through the pipe, then _exit(127) */
LOCAL void test_spawn_fail( void )
{
	static CONST char *const w[] = { "lxtest", "spawn", "/boot/no-such-program" };
	spawn(w, 3, "spawn errno 2 status 32512\n", NULL);
}

/* A script: its #! interpreter run with the script's path */
LOCAL void test_spawn_script( void )
{
	static CONST char *const w[] = { "lxtest", "spawn", "/lxscript.sh", "a1" };
	static CONST char sc[] = "#!" BUSYBOX " sh\necho script $0 $1\n";
	INT	h;

	NEED_BUSYBOX();
	h = fs_open("/lxscript.sh", O_WRONLY | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	KT_ASSERT_EQ(fs_write(h, sc, (SZ)sizeof(sc) - 1), (INT)sizeof(sc) - 1);
	fs_close(h);
	spawn(w, 4, "script /lxscript.sh a1\n", "spawn ok status 0\n");
}

/* The child's output on a socketpair and its end through a pidfd in epoll, as Bun.spawn waits */
LOCAL void test_pipespawn( void )
{
	static CONST char *const w[] = { "lxtest", "pipespawn", BUSYBOX, "busybox", "echo", "child" };
	spawn(w, 6, "pipespawn [child\n] exit 1 eof 1 status 0 ", NULL);
}

/*
 * A child's end awaited without a pidfd: a handler of SIGCHLD writing an
 * eventfd, wait4 WNOHANG and poll in another thread. The child ending
 * at once (before the handler is there) and after a while (its SIGCHLD
 * to the handler, the poll woken by it).
 */
LOCAL void test_chldwait( void )
{
	static CONST char *const w[] = { "lxtest", "chldwait", BUSYBOX, "busybox", "true" };
	spawn(w, 5, "chldwait reaped 1 status 0 ", NULL);
}

LOCAL void test_chldwait_late( void )
{
	static CONST char *const w[] = { "lxtest", "chldwait", BUSYBOX, "busybox", "sleep", "0.3" };
	static UB b[256];
	INT	n, code;

	NEED_PROG();
	NEED_BUSYBOX();
	n = run(w, 6, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "chldwait reaped 1 status 0 hits 1 "));
	KT_ASSERT(s_has(b, n, " out 0 "));
	KT_ASSERT_EQ(code, 0);
}

/*
 * The two above, again and again: a child that starts from pages kept
 * of its program runs and ends at once, before its parent goes on
 */
LOCAL void test_spawn_many( void )
{
	static CONST char *const p[] = { "lxtest", "pipespawn", BUSYBOX, "busybox", "echo", "child" };
	static CONST char *const c[] = { "lxtest", "chldwait", BUSYBOX, "busybox", "true" };
	static UB b[1024];
	INT	n, code, i, badp = 0, badc = 0;

	NEED_PROG();
	NEED_BUSYBOX();
	for ( i = 0; i < 20; i++ ) {
		n = run(p, 6, b, sizeof(b), &code);
		if ( !s_has(b, n, "pipespawn [child\n] exit 1 eof 1 status 0 ") ) {
			b[( n > 0 && n < (INT)sizeof(b) ) ? n : 0] = '\0';
			tm_printf((UB *)"lx: pipespawn %d said [%s]\n", i, b);
			badp++;
		}
		n = run(c, 5, b, sizeof(b), &code);
		if ( !s_has(b, n, "chldwait reaped 1 status 0 ") ) {
			b[( n > 0 && n < (INT)sizeof(b) ) ? n : 0] = '\0';
			tm_printf((UB *)"lx: chldwait %d said [%s]\n", i, b);
			badc++;
		}
	}
	tm_printf((UB *)"lx: spawn_many: pipespawn %d and chldwait %d of 20 wrong\n", badp, badc);
	KT_ASSERT_EQ(badp, 0);
	KT_ASSERT_EQ(badc, 0);
}

/* ---------------------------------------------------------------- fork, copy on write */

/* The child's writes are its own, the parent's after it its own too */
LOCAL void test_fork( void )
{
	static CONST char *const w[] = { "lxtest", "fork" };
	static UB b[256];
	INT	n, code;

	NEED_PROG();
	n = run(w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "child ok\n"));
	KT_ASSERT(s_has(b, n, "fork ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/* fork, then execve in the child's own number */
LOCAL void test_forkexec( void )
{
	static CONST char *const w[] = { "lxtest", "forkexec", BUSYBOX, "busybox", "echo", "forked" };
	spawn(w, 6, "forked\n", "forkexec status 0\n");
}

/* ---------------------------------------------------------------- between TessronOS and Linux programs */

#define PSXTEST		"/boot/PSXTEST.ELF"
#define NEED_PSX()	do { T_FSTAT st_; if ( fs_stat(PSXTEST, &st_) < EX_OK ) KT_SKIP("no " PSXTEST); } while ( 0 )

/*
 * The start-up argument of the POSIX layer's spawn (lib/libposix/
 * psx_spawn.c): a magic, the numbers, the POSIX number of each
 * descriptor handed over, the words, the environment, the working
 * directory
 */
LOCAL INT psxarg_make( UB *a, INT max, CONST char *const *w, INT nw, CONST char *const *env, INT ne,
		       CONST UW *map, INT nfd, CONST char *cwd )
{
	UW	*h;
	INT	at, i, k;

	for ( i = 0; i < 8; i++ ) a[i] = (UB)"\0TSPX1\0"[i];
	h = (UW *)( a + 8 );
	at = 8 + 8 * 4;
	h[1] = (UW)nw;
	h[2] = (UW)ne;
	h[3] = (UW)nfd;
	h[4] = 022;
	h[5] = 0;
	h[6] = (UW)at;
	for ( i = 0; i < nfd; i++ ) ((UW *)( a + at ))[i] = map[i];
	at += 4 * nfd;
	h[7] = (UW)at;
	for ( i = 0; i < nw + ne; i++ ) {
		CONST char *s = ( i < nw ) ? w[i] : env[i - nw];

		for ( k = 0; s[k] != 0 && at < max - 2; k++ ) a[at++] = (UB)s[k];
		a[at++] = 0;
	}
	for ( k = 0; cwd[k] != 0 && at < max - 2; k++ ) a[at++] = (UB)cwd[k];
	a[at++] = 0;
	h[0] = (UW)at;
	return at;
}

/*
 * A Linux program started the way a TessronOS program starts one
 * (posix_spawn, tsh): no TS_SPN_LINUX, the argument in the POSIX
 * layer's form. The kernel finds it is a Linux program (no brand note)
 * and puts the words, the environment and the descriptors at their
 * POSIX numbers in Linux's form: what it writes to its 1 comes out of
 * the pipe given second in the list. By its path (path), or as the
 * program object itself (uuid), as the desktop and the code editor
 * start a program by its link.
 */
LOCAL void from_native( CONST char *path, CONST TS_UUID *uuid )
{
	static CONST char *const w[] = { "lxtest", "args", "x", "y y" };
	static CONST char *const env[] = { "A=1" };
	static CONST UW map[] = { 1, 0, 2 };
	UB	*a, b[256];
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	p[2], in[2], fds[3], n, code = -9999;
	ID	pid;

	a = (UB *)Kmalloc(4096);
	KT_ASSERT(a != NULL);
	KT_ASSERT(fs_pipe(p) >= EX_OK);
	KT_ASSERT(fs_pipe(in) >= EX_OK);
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = p[1];		/* its 1 */
	fds[1] = in[0];		/* its 0 */
	fds[2] = p[1];		/* its 2 */
	sp.argsz = psxarg_make(a, 4096, w, 4, env, 1, map, 3, "/tmp");
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ( uuid != NULL ) ? ts_spn_obj(uuid, &sp) : ts_spn_prc(path, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	if ( pid <= 0 ) {
		tm_printf((UB *)"lx: from native %s: spawn %d\n", ( uuid != NULL ) ? "by uuid" : path, (INT)pid);
		fs_close(p[0]);
	}
	KT_ASSERT(pid > 0);
	n = read_all(p[0], b, sizeof(b), run_ms);
	fs_close(p[0]);
	if ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) code = ps.exitcd;
	tm_printf((UB *)"lx: from native %s said [%s] code %d\n", ( uuid != NULL ) ? "by uuid" : path, b, code);
	KT_ASSERT(s_has(b, n, "argc 4\narg x\narg y y\nenvc 2\n"));	/* A=1, and TZ the kernel put in */
	KT_ASSERT_EQ(code, 0);
}

#define LXOBJ	"/tmp/lxobj"

LOCAL void test_from_native( void )
{
	TS_UUID	u;

	NEED_PROG();
	from_native(LXTEST, NULL);
	/* a program object of the object world: written, made executable (chmod +x), found, started by its UUID */
	(void)fs_unlink(LXOBJ);
	KT_ASSERT(copy_file(LXTEST, LXOBJ) >= EX_OK);
	KT_ASSERT(fs_chmod(LXOBJ, 0755) >= EX_OK);
	KT_ASSERT(knl_objfs_lookup(LXOBJ, &u) >= EX_OK);
	from_native(NULL, &u);
	from_native(LXOBJ, NULL);
	(void)fs_unlink(LXOBJ);
}

/* A TessronOS program a Linux vfork child's execve names: started into the child's number */
LOCAL void test_to_native( void )
{
	static CONST char *const w[] = { "lxtest", "spawn", PSXTEST, "args", "p", "q" };
	static UB b[1024];
	INT	n, code;

	NEED_PROG();
	NEED_PSX();
	n = run(w, 6, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "arg p\narg q\n"));
	KT_ASSERT(s_has(b, n, "spawn ok status 0\n"));
	KT_ASSERT_EQ(code, 0);
}

/* ... and one a forked child's execve names: the child's own number becomes a TessronOS process */
LOCAL void test_to_native_exec( void )
{
	static CONST char *const w[] = { "lxtest", "forkexec", PSXTEST, "args", "r", "s" };
	static UB b[1024];
	INT	n, code;

	NEED_PROG();
	NEED_PSX();
	n = run(w, 6, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "arg r\narg s\n"));
	KT_ASSERT(s_has(b, n, "forkexec status 0\n"));
	KT_ASSERT_EQ(code, 0);
}

/* BusyBox's shell: a pipeline and a command substitution, each a fork */
LOCAL void test_bb_pipe( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"x=$(echo sub); echo $x; echo hello | " BUSYBOX " tr a-z A-Z" };
	static UB b[512];
	INT	n, code;

	NEED_BUSYBOX();
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "sub\nHELLO\n"));
	KT_ASSERT_EQ(code, 0);
}

/* ---------------------------------------------------------------- signals (design 5.10.7) */

/* lxtest's word w run, its answer "said" and its exit code 0 */
LOCAL void lx_says( CONST char *w1, CONST char *said )
{
	CONST char *w[2];
	static UB b[512];
	INT	n, code;

	w[0] = "lxtest";
	w[1] = w1;
	n = run(w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, said));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_sig( void )
{
	NEED_PROG();
	lx_says("sig", "sig ok\n");
}

LOCAL void test_sig_restart( void )
{
	NEED_PROG();
	lx_says("sigrestart", "restart ok\n");
}

LOCAL void test_sig_suspend( void )
{
	NEED_PROG();
	lx_says("sigsuspend", "suspend ok\n");
}

LOCAL void test_sig_stop( void )
{
	NEED_PROG();
	lx_says("stopcont", "stopcont ok\n");
}

/* ---------------------------------------------------------------- threads (design 5.10.8 - 5.10.10) */

/* threads, futex, tkill to a thread on another processor, a fault's signal */
LOCAL void test_thread( void )
{
	NEED_PROG();
	lx_says("thread", "thread ok\n");
}

/*
 * The same, many times over: clone answers the caller the new thread's
 * number even when the thread has already ended by then (a thread that
 * ends at once, on another processor)
 */
#define THREAD_RUNS	20

LOCAL void test_thread_many( void )
{
	static CONST char *const w[] = { "lxtest", "thread" };
	static UB b[512];
	INT	i, n, code, bad = 0;

	NEED_PROG();
	for ( i = 0; i < THREAD_RUNS; i++ ) {
		n = run(w, 2, b, sizeof(b), &code);
		if ( !s_has(b, n, "thread ok\n") || code != 0 ) {
			bad++;
			tm_printf((UB *)"lx: thread run %d: code %d\n", i, code);
		}
	}
	tm_printf((UB *)"lx: thread_many: %d of %d wrong\n", bad, THREAD_RUNS);
	KT_ASSERT_EQ(bad, 0);
}

#ifdef KT_ONE
/*
 * KTONLY=lx,<part>: of this group, one part alone -- lxthr the thread
 * tests, lxspn the spawn and wait tests, lxtty the keys read on a pty, lxdir names added to
 * one directory by threads at once, lxgit git, lxlnk symbolic links
 * (both with lxtest's files), lxpkg the command lxpkg; the last four
 * may be asked together. lxnet: ip, ifconfig, netstat, ss and ping.
 * lxcc: /etc/claude-code/CLAUDE.md. lxblk: a medium put in as a block
 * device file. lxdev: the development on TessronOS (git, the build;
 * make SELFDEV_TEST=...).
 */
LOCAL BOOL lx_part( CONST char *want )
{
	CONST char	*p = KT_ONE;
	INT		i;

	while ( *p != 0 ) {
		for ( i = 0; want[i] != 0 && p[i] == want[i]; i++ ) ;
		if ( want[i] == 0 && ( p[i] == 0 || p[i] == ',' ) ) return TRUE;
		while ( *p != 0 && *p != ',' ) p++;
		if ( *p == ',' ) p++;
	}
	return FALSE;
}
#else
#define lx_part(w)	FALSE
#endif

/*
 * The numbers of a user (design 5.10.3): lxtest uid run with the
 * credentials of an account made here, given after it started and
 * before it reads its 0, makes a box of /tmp and finds the st_uid of its
 * lstat to be its getuid, the number stat gives for the account's UUID
 * (knl_fs_uid_of). The two accounts have numbers of their own, neither 0.
 */
/*
 * lxtest run with the words w and the credentials crd, given after it
 * started and before it reads its 0: what it said into b (n bytes in
 * *p_n), its code returned
 */
LOCAL INT crd_run( CONST T_OBCRD *crd, CONST char *const *w, INT nw, UB *b, INT bsz, INT *p_n )
{
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=dumb" };
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	p[2], in[2], fds[3], code = -9999;
	ID	pid;

	*p_n = 0;
	b[0] = 0;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) return -1;
	if ( fs_pipe(p) < EX_OK ) {
		Kfree(a);
		return -1;
	}
	if ( fs_pipe(in) < EX_OK ) {
		fs_close(p[0]);
		fs_close(p[1]);
		Kfree(a);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = in[0];
	fds[1] = p[1];
	fds[2] = p[1];
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, w, nw, env, 3);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(LXTEST, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	if ( pid > 0 && knl_ob_set_crd(pid, crd) < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
	}
	(void)fs_write(in[1], (CONST UB *)"g", 1);
	fs_close(in[1]);
	if ( pid <= 0 ) {
		fs_close(p[0]);
		return -1;
	}
	*p_n = read_all(p[0], b, bsz, run_ms);
	fs_close(p[0]);
	if ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) {
		code = ps.exitcd;
	} else {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	tm_printf((UB *)"lx: %s %s said [%s] code %d\n", w[1], ( nw > 2 ) ? w[2] : "", b, code);
	return code;
}

LOCAL INT uid_run( CONST T_OBCRD *crd, CONST char *dir, UINT *p_uid )
{
	CONST char *w[3];
	static UB b[512];
	INT	n, code;
	CONST UB *q;

	*p_uid = ~0U;
	w[0] = "lxtest";
	w[1] = "uid";
	w[2] = dir;
	code = crd_run(crd, w, 3, b, sizeof(b), &n);
	if ( code != 0 || !s_has(b, n, "uid ok\n") ) return -1;
	for ( q = b; *q != 0 && !( q[0] == 'u' && q[1] == 'i' && q[2] == 'd' && q[3] == ' ' ); q++ ) ;
	if ( *q == 0 ) return -1;
	q += 4;
	*p_uid = 0;
	while ( *q >= '0' && *q <= '9' ) *p_uid = *p_uid * 10 + (UINT)( *q++ - '0' );
	return 0;
}

LOCAL void uid_drop( CONST TS_UUID *u )
{
	static UD	p_b[KT_PRT_UD];
	T_OBPRT		*p = (T_OBPRT *)p_b;

	if ( ob_get_prt(u, p, KT_PRT_SIZE, NULL) >= E_OK ) {
		p->attr &= ~OB_A_PERM;
		(void)ob_set_prt(u, p);
	}
	(void)ob_del_obj(u);
}

LOCAL void test_uid( void )
{
	TS_UUID	u1, u2;
	T_OBCRD	*c1, *c2;
	UINT	id1 = ~0U, id2 = ~0U, id0 = ~0U;

	NEED_PROG();
	if ( knl_ob_user_make((CONST UB *)"ktuid1", (CONST UB *)"ktest-uid1", FALSE, &u1) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	if ( knl_ob_user_make((CONST UB *)"ktuid2", (CONST UB *)"ktest-uid2", FALSE, &u2) < E_OK ) {
		uid_drop(&u1);
		KT_SKIP("no store for an account");
	}
	c1 = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	c2 = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c1 != NULL && c2 != NULL);
	if ( c1 != NULL && c2 != NULL ) {
		KT_ASSERT_ER(knl_ob_login_check(&u1, (CONST UB *)"ktest-uid1", c1), E_OK);
		KT_ASSERT_ER(knl_ob_login_check(&u2, (CONST UB *)"ktest-uid2", c2), E_OK);
		KT_ASSERT_EQ(uid_run(c1, "/tmp/lxuid1", &id1), 0);
		KT_ASSERT_EQ(uid_run(c2, "/tmp/lxuid2", &id2), 0);
		KT_ASSERT_EQ(uid_run(&knl_ob_crd_system, "/tmp/lxuid0", &id0), 0);
		KT_ASSERT_EQ(id1, knl_fs_uid_of(&u1));
		KT_ASSERT_EQ(id2, knl_fs_uid_of(&u2));
		KT_ASSERT(id1 != 0 && id2 != 0 && id1 != id2);
		KT_ASSERT_EQ(id0, 0);
	}
	if ( c1 != NULL ) Kfree(c1);
	if ( c2 != NULL ) Kfree(c2);
	uid_drop(&u1);
	uid_drop(&u2);
}

/* eventfd, timerfd and epoll (design 5.10.11) */
LOCAL void test_ev( void )
{
	NEED_PROG();
	lx_says("ev", "ev ok\n");
}

/*
 * epoll's items are open files, as Linux's: a child's closing of its own
 * copy, a dup, the last close (design 5.10.11)
 */
LOCAL void test_epfile( void )
{
	NEED_PROG();
	lx_says("epfile", "epfile ok\n");
}

/* signalfd (design 5.10.11) */
LOCAL void test_sfd( void )
{
	NEED_PROG();
	lx_says("sfd", "sfd ok\n");
}

/* inotify on the objects' notices (design 5.10.11) */
LOCAL void test_ino( void )
{
	NEED_PROG();
	lx_says("ino", "ino ok\n");
}

/* The calls on files besides reading and writing: by a directory's descriptor, sizes, bits, times, statx, copies */
LOCAL void test_files( void )
{
	NEED_PROG();
	lx_says("files", "files ok\n");
}

/*
 * A tree made and walked a step at a time through /proc/self/fd/N/name
 * (design 5.10.3): mkdir, openat O_PATH|O_NOFOLLOW|O_DIRECTORY, readlink
 * of the link, O_CREAT|O_EXCL, statx by descriptor and by name alike,
 * the other calls that take a path, a start renamed since it was opened
 */
LOCAL void test_procfd( void )
{
	static CONST char *const w[] = { "lxtest", "procfd" };
	static UB b[4096];
	INT	n, code;

	NEED_PROG();
	n = run(w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "procfd ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/* The times of a file to the nanosecond, utimensat, futimens, statx's time it was made (design 7.3) */
LOCAL void test_ftime( void )
{
	NEED_PROG();
	lx_says("ftime", "ftime ok\n");
}

/* lxtest w1 w2 w3 run with the credentials crd: whether it said what is wanted and ended with 0 */
LOCAL BOOL crd_says( CONST T_OBCRD *crd, CONST char *w1, CONST char *w2, CONST char *w3, CONST char *said )
{
	CONST char *w[4];
	static UB b[256];
	INT	n, code;

	w[0] = "lxtest";
	w[1] = w1;
	w[2] = w2;
	w[3] = w3;
	code = crd_run(crd, w, 4, b, sizeof(b), &n);
	return (BOOL)( code == 0 && s_has(b, n, said) );
}

/*
 * The times set by one who does not own the file, as Linux lets it:
 * now only with the right to write (else EACCES), values never (EPERM)
 */
LOCAL void test_ftperm( void )
{
	TS_UUID	u;
	T_OBCRD	*c;

	NEED_PROG();
	if ( knl_ob_user_make((CONST UB *)"ktftp", (CONST UB *)"ktest-ftp", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	if ( c != NULL ) {
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-ftp", c), E_OK);
		KT_ASSERT(crd_says(&knl_ob_crd_system, "ftmode", "/tmp/lxft_p", "420", "ftmode ok\n"));	/* 0644 */
		KT_ASSERT(crd_says(c, "ftperm", "/tmp/lxft_p", "0", "ftperm ok\n"));
		KT_ASSERT(crd_says(&knl_ob_crd_system, "ftmode", "/tmp/lxft_p", "438", "ftmode ok\n"));	/* 0666 */
		KT_ASSERT(crd_says(c, "ftperm", "/tmp/lxft_p", "1", "ftperm ok\n"));
		(void)fs_unlink("/tmp/lxft_p");
		Kfree(c);
	}
	uid_drop(&u);
}


/*
 * Names added to one directory by four threads at once (design 5.8.1):
 * the mkdir -p of Claude Code's installer in Bun's order, a name made
 * with O_CREAT|O_EXCL by all four, files of their own made, renamed,
 * linked and taken out. Each ends as on Linux: made, or EEXIST.
 */
/*
 * path and everything under it taken out, as rm -r, so that /tmp is left
 * as the test found it (the devob tests count what tmp holds). The box
 * is read again until a pass finds nothing, so that names a program
 * still running adds meanwhile go too.
 */
LOCAL void rm_tree( char *path, INT len )
{
	T_DIRENT *d;
	INT	fd, n, i, k, gone;

	d = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * 4);
	if ( d == NULL ) return;
	do {
		gone = 0;
		fd = fs_open(path, O_RDONLY);
		if ( fd < 0 ) break;
		while ( ( n = fs_getdents(fd, d, 4) ) > 0 ) {
			for ( i = 0; i < n; i++ ) {
				CONST UB *nm = d[i].name;

				if ( nm[0] == '.' && ( nm[1] == 0 || ( nm[1] == '.' && nm[2] == 0 ) ) ) continue;
				k = s_len((CONST char *)nm);
				if ( len + 1 + k >= FS_PATH_MAX ) continue;
				path[len] = '/';
				knl_memcpy(path + len + 1, nm, k + 1);
				if ( d[i].mode == FS_IFDIR ) {
					rm_tree(path, len + 1 + k);
				} else {
					(void)fs_unlink(path);
				}
				path[len] = 0;
				gone++;
			}
		}
		fs_close(fd);
	} while ( gone > 0 );
	Kfree(d);
	(void)fs_rmdir(path);
}

LOCAL void test_dir_race( void )
{
	static CONST char *const w[] = { "lxtest", "pmkdir", "/tmp/lxpm" };
	static UB b[2048];
	static char top[FS_PATH_MAX] = "/tmp/lxpm";
	T_FSTAT	st;
	INT	n, code;

	NEED_PROG();
	rm_tree(top, s_len(top));
	run_ms = 60000;
	n = run(w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "pmkdir ok\n"));
	KT_ASSERT_EQ(code, 0);
	rm_tree(top, s_len(top));
	KT_ASSERT_EQ(fs_stat(top, &st), EX_NOENT);
}

/*
 * rm -rf of a box holding more names than one getdents64 gives
 * (BusyBox's rm reads the box while it takes the names out, design
 * 7.3): every name goes, the box with them, and rm reports nothing.
 * musl reads 2048 bytes of entries at once, 32 of these names; each
 * box holds 40.
 */
LOCAL void test_rm_rf( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"exec 2>&1; B=" BUSYBOX "; D=/tmp/lxrmrf; $B mkdir -p $D/sub; i=0;"
		"while [ $i -lt 40 ]; do echo $i > $D/name_long_enough_to_fill_a_buffer_soon_$i;"
		" echo $i > $D/sub/name_long_enough_to_fill_a_buffer_soon_$i; i=$((i+1)); done;"
		"echo made $($B ls $D | $B wc -l); $B rm -rf $D && echo rm ok; [ -e $D ] || echo rmrf gone" };
	static UB b[2048];
	static char top[FS_PATH_MAX] = "/tmp/lxrmrf";
	T_FSTAT	st;
	INT	n, code;

	NEED_BUSYBOX();
	rm_tree(top, s_len(top));
	run_ms = 180000;
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "made 41\nrm ok\nrmrf gone\n"));
	KT_ASSERT_EQ(code, 0);
	rm_tree(top, s_len(top));
	KT_ASSERT_EQ(fs_stat(top, &st), EX_NOENT);
}

/* BusyBox's sh -c script run: what it said, its code 0 */
LOCAL BOOL gone_sh( CONST char *script, CONST char *said )
{
	CONST char *w[4];
	static UB b[1024];
	INT	n, code;

	w[0] = "busybox";
	w[1] = "sh";
	w[2] = "-c";
	w[3] = script;
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	if ( code != 0 || !s_has(b, n, said) ) {
		tm_printf((UB *)"  gone: \"%s\" said %d bytes, code %d\n", script, n, code);
		return FALSE;
	}
	return TRUE;
}

LOCAL BOOL obj_there( CONST TS_UUID *u )
{
	T_OBREF	r;

	return (BOOL)( ob_ref_obj(u, &r) >= E_OK );
}

#define GD		"/tmp/lxgone"
#define GB		"B=" BUSYBOX "; "

/*
 * What a Linux program made and took the last name of goes, as unlink(2)
 * deletes a file (design 7.2): a file removed (a symbolic link with it), the
 * file a rename replaced, a file removed while open -- still read through
 * the descriptor, gone once it is closed -- and an empty directory
 * removed. A document the desktop made and a Linux program removed stays
 * a 屑実身, to be given back.
 */
LOCAL void test_unlink_gone( void )
{
	static char top[FS_PATH_MAX] = GD;
	TS_UUID	ua, ub, uc, ud, doc;
	T_OBCRE	c;
	T_FSTAT	st;
	ER	er;
	static CONST char meta[] = "{\"name\":\"gonedoc\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
				   "\"recordCount\":1,\"editable\":true,\"deletable\":true,\"readable\":true,"
				   "\"applist\":{\"basic-text-editor\":{\"defaultOpen\":true}}}";
	static CONST char rec0[] = "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"gonedoc\">\n"
				   "<document>\n<p>kept</p>\n</document>\n</tad>\n";

	NEED_BUSYBOX();
	rm_tree(top, s_len(top));
	KT_ASSERT(gone_sh(GB "$B mkdir -p " GD " && echo a > " GD "/a && echo b > " GD "/b && $B ln -s a " GD "/s"
			  " && echo made", "made\n"));
	KT_ASSERT_ER(knl_objfs_obj_of(GD "/a", &ua), EX_OK);
	KT_ASSERT_ER(knl_objfs_obj_of(GD "/b", &ub), EX_OK);
	KT_ASSERT_ER(knl_objfs_obj_of(GD, &ud), EX_OK);

	/* removed: the file and the link go */
	KT_ASSERT(gone_sh(GB "$B rm " GD "/a " GD "/s && echo removed", "removed\n"));
	KT_ASSERT(!obj_there(&ua));

	/* replaced by a rename: the one replaced goes, the one renamed stays with its one name */
	KT_ASSERT(gone_sh("echo c > " GD "/c && echo made", "made\n"));
	KT_ASSERT_ER(knl_objfs_obj_of(GD "/c", &uc), EX_OK);
	KT_ASSERT(gone_sh(GB "$B mv " GD "/c " GD "/b && echo moved", "moved\n"));
	KT_ASSERT(!obj_there(&ub));
	KT_ASSERT(obj_there(&uc));
	KT_ASSERT_EQ(om_store_refs(&uc), 1);

	/* removed while open: read through the descriptor after, gone when it is closed */
	KT_ASSERT(gone_sh(GB "exec 3<" GD "/b; $B rm " GD "/b; [ -e " GD "/b ] || echo unnamed; $B cat <&3; exec 3<&-",
			  "unnamed\nc\n"));
	KT_ASSERT(!obj_there(&uc));

	/* a document made by the desktop: removed by a Linux program, it stays a 屑実身 */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)meta;
	c.jsonsz = s_len(meta);
	c.near = ud;
	er = ob_cre_obj(&c, &doc);
	KT_ASSERT_ER(er, E_OK);
	if ( er >= E_OK ) {
		KT_ASSERT_ER(om_obj_record_put(&doc, 0, OB_RT_TAD, 0, (CONST UB *)rec0, s_len(rec0)), E_OK);
		KT_ASSERT_ER(om_obj_link_add(&ud, &doc), E_OK);
		KT_ASSERT(gone_sh(GB "$B rm " GD "/gonedoc && echo removed", "removed\n"));
		KT_ASSERT(obj_there(&doc));
		KT_ASSERT_EQ(om_store_refs(&doc), 0);
		KT_ASSERT_ER(om_store_delete(&doc), E_OK);
		KT_ASSERT(!obj_there(&doc));
	}

	/* the directory, empty, removed */
	KT_ASSERT(gone_sh(GB "$B rmdir " GD " && echo removed", "removed\n"));
	KT_ASSERT(!obj_there(&ud));
	rm_tree(top, s_len(top));
	KT_ASSERT_EQ(fs_stat(top, &st), EX_NOENT);
}

/*
 * Linux threads write lines to one file of /tmp, each opening and closing
 * it for each line, while another chmods it (design 7.2): no EBUSY, every
 * line there, the mode the last chmod gave
 */
LOCAL void test_close_race( void )
{
	static CONST char *const w[] = { "lxtest", "pclose", "/tmp/lxpclose.txt" };
	static UB b[1024];
	INT	n, code;

	NEED_PROG();
	(void)fs_unlink("/tmp/lxpclose.txt");
	run_ms = 60000;
	n = run(w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "pclose ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * Reading and writing at an offset by threads sharing one descriptor
 * (design 7.2): pread, pwrite, preadv and pwritev neither read nor move
 * the descriptor's offset, read of a shared descriptor takes the
 * offset in turn, O_APPEND writes do not land on one another, and a
 * pipe has no offset (ESPIPE)
 */
LOCAL void test_prw( void )
{
	static CONST char *const w[] = { "lxtest", "prw", "/tmp" };
	static UB b[1024];
	INT	n, code;

	NEED_PROG();
	(void)fs_unlink("/tmp/lxprw.bin");
	(void)fs_unlink("/tmp/lxprd.bin");
	(void)fs_unlink("/tmp/lxpapd.bin");
	run_ms = 120000;
	n = run(w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "prw ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * fork while another thread waits in read (design 5.10.6): the page the
 * read is to fill stays the process's own and writable, so the read
 * fills it and the process goes on; the child has the page as it was
 */
LOCAL void test_forkrd( void )
{
	static CONST char *const w[] = { "lxtest", "forkrd" };
	static UB b[512];
	INT	n, code;

	NEED_PROG();
	n = run(w, 2, b, sizeof(b), &code);
	if ( !s_has(b, n, "forkrd ok\n") ) tm_printf((UB *)"lx: forkrd [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "forkrd ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * Second names of a file (design 7.2): a read-only file linked into
 * another directory and its first name and directory taken out, as git
 * moves the objects of a push out of its quarantine; the names left
 * lead to the file and its bytes
 */
LOCAL void test_hlink( void )
{
	static CONST char *const w[] = { "lxtest", "hlink", "/tmp" };
	static UB b[1024];
	INT	n, code;

	NEED_PROG();
	n = run(w, 3, b, sizeof(b), &code);
	if ( !s_has(b, n, "hlink ok\n") ) tm_printf((UB *)"lx: hlink [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "hlink ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * The locks of files (design 7.2.6): fcntl's record locks between
 * processes -- a conflict, F_GETLK naming the holder, a fork's child
 * without its parent's, all of a process's gone at any close of the
 * file and at its end --, F_SETLKW waiting for the holder, broken by a
 * signal (EINTR), a deadlock refused (EDEADLK), the locks of an open
 * file (F_OFD_SETLK, flock), and the locks kept across execve
 */
LOCAL void test_lock( void )
{
	static CONST char *const w[] = { "lxtest", "lock", "/tmp", LXTEST };
	static UB b[512];
	INT	n, code;

	NEED_PROG();
	(void)fs_unlink("/tmp/lxlock.bin");
	run_ms = 30000;
	n = run(w, 4, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "lock ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/* The same locks from the file layer (fs_lock): the locks of open files between two kernel descriptors, a record lock refused without a process */
LOCAL void test_lock_layer( void )
{
	T_FSLOCK lk;
	INT	a, c;

	a = fs_open("/tmp/lxlockl.bin", O_RDWR | O_CREAT);
	KT_ASSERT(a >= 0);
	lk.type = FS_LK_WRLCK;
	lk.start = 0;
	lk.len = 10;
	lk.pid = 0;
	KT_ASSERT_EQ(fs_lock(a, FS_LK_SET, &lk), EX_INVAL);	/* a kernel descriptor has no process to hold a record lock */
	KT_ASSERT_EQ(fs_lock(a, FS_LK_SET | FS_LK_OFD, &lk), EX_OK);
	c = fs_open("/tmp/lxlockl.bin", O_RDWR);
	KT_ASSERT(c >= 0);
	lk.type = FS_LK_WRLCK;
	lk.start = 5;
	lk.len = 1;
	KT_ASSERT_EQ(fs_lock(c, FS_LK_SET | FS_LK_OFD, &lk), EX_AGAIN);	/* another open file's lock */
	lk.type = FS_LK_WRLCK;
	lk.start = 5;
	lk.len = 1;
	KT_ASSERT_EQ(fs_lock(c, FS_LK_GET | FS_LK_OFD, &lk), EX_OK);
	KT_ASSERT_EQ(lk.type, FS_LK_WRLCK);
	KT_ASSERT_EQ(lk.start, 0);
	KT_ASSERT_EQ(lk.len, 10);
	fs_close(a);
	KT_ASSERT_EQ(fs_lock(c, FS_LK_SET | FS_LK_FLOCK, &lk), EX_OK);
	fs_close(c);
	(void)fs_unlink("/tmp/lxlockl.bin");
}

/* The names of a file at path: its nlink, -1 when there is none */
LOCAL INT nlink_of( CONST char *path, UD *p_ino )
{
	T_FSXSTAT x;

	if ( fs_lxstat(path, &x) < EX_OK ) return -1;
	if ( p_ino != NULL ) *p_ino = x.st.ino;
	return (INT)x.nlink;
}

/*
 * Second names (design 7.2, links): link(2) to another name makes no
 * second object; both names reach the same, nlink counts them, the
 * object takes the second name as its own when its own goes (as musl's
 * sem_open leaves it), a second name renamed and one in another box
 */
LOCAL void test_link_alias( void )
{
	UD	i1 = 0, i2 = 0;
	UB	b[8];
	INT	h;

	(void)fs_unlink("/tmp/lxal_a");
	(void)fs_unlink("/tmp/lxal_b");
	(void)fs_unlink("/tmp/lxal_c");
	(void)fs_unlink("/tmp/lxal_d");
	(void)fs_unlink("/tmp/lxal_dir/e");
	(void)fs_rmdir("/tmp/lxal_dir");
	h = fs_open("/tmp/lxal_a", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	KT_ASSERT_EQ(fs_write(h, "xyz", 3), 3);
	fs_close(h);
	KT_ASSERT_ER(fs_link("/tmp/lxal_a", "/tmp/lxal_b"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_a", &i1), 2);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_b", &i2), 2);
	KT_ASSERT(i1 == i2);
	KT_ASSERT_ER(fs_link("/tmp/lxal_a", "/tmp/lxal_b"), EX_EXIST);
	h = fs_open("/tmp/lxal_b", O_RDONLY);
	KT_ASSERT(h >= 0);
	knl_memset(b, 0, sizeof(b));
	KT_ASSERT_EQ(fs_read(h, b, sizeof(b)), 3);
	KT_ASSERT(b[0] == 'x' && b[2] == 'z');
	fs_close(h);
	/* the own name goes: the object is named by the second name now, which is no second name any more */
	KT_ASSERT_ER(fs_unlink("/tmp/lxal_a"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_a", NULL), -1);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_b", &i2), 1);
	KT_ASSERT(i1 == i2);
	/* a second name renamed, then taken away */
	KT_ASSERT_ER(fs_link("/tmp/lxal_b", "/tmp/lxal_c"), EX_OK);
	KT_ASSERT_ER(fs_rename("/tmp/lxal_c", "/tmp/lxal_d"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_c", NULL), -1);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_d", NULL), 2);
	KT_ASSERT_ER(fs_unlink("/tmp/lxal_d"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_b", NULL), 1);
	/* a second name in another box keeps the object when the own name goes */
	KT_ASSERT_ER(fs_mkdir("/tmp/lxal_dir"), EX_OK);
	KT_ASSERT_ER(fs_link("/tmp/lxal_b", "/tmp/lxal_dir/e"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_dir/e", NULL), 2);
	KT_ASSERT_ER(fs_unlink("/tmp/lxal_b"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_b", NULL), -1);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_dir/e", NULL), 1);
	KT_ASSERT_ER(fs_unlink("/tmp/lxal_dir/e"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxal_dir/e", NULL), -1);
	KT_ASSERT_ER(fs_rmdir("/tmp/lxal_dir"), EX_OK);
}

IMPORT BOOL knl_objal_find( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name );	/* peripheral_kernel/fs/objalias.c */
IMPORT BOOL knl_objal_idle( void );
IMPORT INT  knl_objal_parse( CONST UB *meta, INT len, CONST TS_UUID *box, UB **alias, INT max, BOOL *p_own );

/* Until the links that went are taken out of the second names (objalias.c's task), 5 s at most */
LOCAL void alias_settle( void )
{
	INT	i;

	for ( i = 0; i < 500 && !knl_objal_idle(); i++ ) tk_dly_tsk(10);
}

/* Whether u's metadata keeps entries of second names */
LOCAL BOOL alias_kept( CONST TS_UUID *u )
{
	UB	*meta = NULL;
	INT	len, cap = 0;
	BOOL	is;

	len = knl_ob_meta_all(u, 0, &meta, &cap);
	is = (BOOL)( len > 0 && ( knl_oj_path(meta, len, "tessronos", "alias") >= 0
				  || knl_oj_path(meta, len, "tessronos", "noown") >= 0 ) );
	if ( meta != NULL ) Kfree(meta);
	return is;
}

/*
 * A box's link taken out as the desktop takes it out (om_obj_link_del,
 * the link thrown away or taken out of the box): the box's second names
 * go from the object's metadata with it
 */
LOCAL void test_alias_gone( void )
{
	TS_UUID	u, d;
	INT	h;

	(void)fs_unlink("/tmp/lxag_dir/e");
	(void)fs_rmdir("/tmp/lxag_dir");
	(void)fs_unlink("/tmp/lxag_a");
	h = fs_open("/tmp/lxag_a", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	fs_close(h);
	KT_ASSERT_ER(fs_mkdir("/tmp/lxag_dir"), EX_OK);
	KT_ASSERT_ER(fs_link("/tmp/lxag_a", "/tmp/lxag_dir/e"), EX_OK);
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp/lxag_a", &u), EX_OK);
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp/lxag_dir", &d), EX_OK);
	KT_ASSERT(knl_objal_find(&d, &u, (CONST UB *)"e"));
	KT_ASSERT(alias_kept(&u));
	KT_ASSERT_EQ(nlink_of("/tmp/lxag_a", NULL), 2);

	KT_ASSERT_ER(om_obj_link_del(&d, &u), E_OK);
	alias_settle();
	KT_ASSERT(!knl_objal_find(&d, &u, (CONST UB *)"e"));
	KT_ASSERT(!alias_kept(&u));
	KT_ASSERT_EQ(nlink_of("/tmp/lxag_a", NULL), 1);
	KT_ASSERT_EQ(nlink_of("/tmp/lxag_dir/e", NULL), -1);
	KT_ASSERT_ER(fs_rmdir("/tmp/lxag_dir"), EX_OK);
	KT_ASSERT_ER(fs_unlink("/tmp/lxag_a"), EX_OK);
}

/*
 * A second name and an object's own name the same in one box: the
 * second name keeps it -- the program finds and takes away the name it
 * gave --, the object linked before it is numbered ("~2")
 */
LOCAL void test_alias_num( void )
{
	TS_UUID	ub, box;
	UD	ia = 0, ib = 0, i = 0;
	INT	h;

	(void)fs_unlink("/tmp/lxan_n");
	(void)fs_unlink("/tmp/lxan_n");
	(void)fs_unlink("/tmp/lxan_a");
	(void)fs_unlink("/tmp/lxan_b");
	h = fs_open("/tmp/lxan_b", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	fs_close(h);
	h = fs_open("/tmp/lxan_a", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	fs_close(h);
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_a", &ia), 1);
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_b", &ib), 1);
	KT_ASSERT_ER(fs_link("/tmp/lxan_a", "/tmp/lxan_n"), EX_OK);
	/* b, linked before a, renamed to a's second name, as the desktop renames */
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp/lxan_b", &ub), EX_OK);
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp", &box), EX_OK);
	KT_ASSERT_ER(xf_rename(&ub, (CONST UB *)"lxan_n"), E_OK);
	knl_ob_chg_bump(&box);
	tk_dly_tsk(2100);			/* past what objfs keeps of the box (OBJ_KEEP_MS) */
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_n", &i), 2);
	KT_ASSERT(i == ia);
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_n~2", &i), 1);
	KT_ASSERT(i == ib);
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_b", NULL), -1);
	/* the second name taken away, not b */
	KT_ASSERT_ER(fs_unlink("/tmp/lxan_n"), EX_OK);
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_a", &i), 1);
	KT_ASSERT(i == ia);
	KT_ASSERT_EQ(nlink_of("/tmp/lxan_n", &i), 1);
	KT_ASSERT(i == ib);
	KT_ASSERT_ER(fs_unlink("/tmp/lxan_n"), EX_OK);
	KT_ASSERT_ER(fs_unlink("/tmp/lxan_a"), EX_OK);
}

/*
 * What stat of a file without second names costs, and what reading its
 * metadata for them, as each stat did before it was kept by the serial
 * (objalias.c's ac_get), costs: told, not judged
 */
LOCAL void test_alias_speed( void )
{
	T_FSXSTAT x;
	TS_UUID	u;
	SYSTIM_U t0, t1, t2;
	UB	*meta, *one[1];
	INT	i, h, len, cap, n = 2000;
	BOOL	own;

	(void)fs_unlink("/tmp/lxsp_a");
	h = fs_open("/tmp/lxsp_a", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	fs_close(h);
	KT_ASSERT_EQ(nlink_of("/tmp/lxsp_a", NULL), 1);
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp/lxsp_a", &u), EX_OK);
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)fs_lxstat("/tmp/lxsp_a", &x);
	(void)tk_get_otm_u(&t1, NULL);
	for ( i = 0; i < n; i++ ) {
		meta = NULL;
		cap = 0;
		len = knl_ob_meta_all(&u, 0, &meta, &cap);
		if ( len > 0 ) (void)knl_objal_parse(meta, len, &u, one, 1, &own);
		if ( meta != NULL ) Kfree(meta);
	}
	(void)tk_get_otm_u(&t2, NULL);
	tm_printf((UB *)"lx: stat %d ns each; the metadata read for second names %d ns each (each stat before)\n",
		  (INT)( ( t1 - t0 ) * 1000 / n ), (INT)( ( t2 - t1 ) * 1000 / n ));
	KT_ASSERT_ER(fs_unlink("/tmp/lxsp_a"), EX_OK);
}

IMPORT BOOL knl_ob_may_search( CONST TS_UUID *box );	/* peripheral_kernel/obj/obj.h */
IMPORT INT  knl_objal_extra( CONST TS_UUID *u );	/* peripheral_kernel/fs/objalias.c */

/* ns of one of the n just timed from t0 */
LOCAL INT sp_ns( SYSTIM_U t0, INT n )
{
	SYSTIM_U t1;

	(void)tk_get_otm_u(&t1, NULL);
	return (INT)( ( t1 - t0 ) * 1000 / n );
}

/*
 * Where a stat's time goes (design 7.2, stat): the whole of it from
 * the kernel and from a Linux program, and each part it is made of on
 * its own, n times each: told, not judged
 */
LOCAL void test_stat_parts( void )
{
	static CONST char *const w[] = { "lxtest", "statbench", "/tmp/lxsp_b", "2000" };
	static UB b[512];
	T_FSXSTAT x;
	T_OBREF	r;
	T_OBTIM	tm;
	T_OBREC	*rec;
	T_OBPRT	*prt;
	TS_UUID	u, box, one;
	SYSTIM_U t0;
	INT	i, h, fd, cnt = 0, nb, code, n = 1000;
	ID	key;

	(void)fs_unlink("/tmp/lxsp_b");
	h = fs_open("/tmp/lxsp_b", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	fs_close(h);
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp/lxsp_b", &u), EX_OK);
	KT_ASSERT_ER(knl_objfs_obj_of("/tmp", &box), EX_OK);
	(void)knl_ob_lnk_all(&box, &one, 1, &cnt);
	rec = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * 256);
	KT_ASSERT(rec != NULL);
	if ( rec == NULL ) return;
	fd = fs_open("/tmp/lxsp_b", O_RDONLY);
	KT_ASSERT(fd >= 0);

	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)fs_lxstat("/tmp/lxsp_b", &x);
	tm_printf((UB *)"statpart: /tmp holds %d; fs_lxstat %d ns\n", cnt, sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)fs_lxstat("/tmp/lxsp_none_here", &x);
	tm_printf((UB *)"statpart: fs_lxstat of no name %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)fs_lxstat("/tmp", &x);
	tm_printf((UB *)"statpart: fs_lxstat /tmp %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)fs_fxstat(fd, &x);
	tm_printf((UB *)"statpart: fs_fxstat %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)knl_objfs_obj_of("/tmp/lxsp_b", &one);
	tm_printf((UB *)"statpart: the walk (knl_objfs_obj_of) %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)knl_ob_may_search(&box);
	tm_printf((UB *)"statpart: knl_ob_may_search of the box %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)ob_ref_obj(&box, &r);
	tm_printf((UB *)"statpart: ob_ref_obj of the box %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)knl_ob_chg_serial(&u);
	tm_printf((UB *)"statpart: knl_ob_chg_serial %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)ob_ref_tim(&u, &tm);
	tm_printf((UB *)"statpart: ob_ref_tim %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) {
		prt = knl_ob_prt_get(&u);
		if ( prt != NULL ) Kfree(prt);
	}
	tm_printf((UB *)"statpart: knl_ob_prt_get %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)ob_ref_obj(&u, &r);
	tm_printf((UB *)"statpart: ob_ref_obj %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)knl_objal_extra(&u);
	tm_printf((UB *)"statpart: knl_objal_extra %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) {
		key = ob_opn_obj(&u, OB_OP_ATRRD);
		if ( key >= E_OK ) {
			(void)ob_lst_rec(key, rec, 256, &nb);
			ob_cls_obj(key);
		}
	}
	tm_printf((UB *)"statpart: the size of the record (open, list, close) %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)knl_ob_mgr_of(&u);
	tm_printf((UB *)"statpart: knl_ob_mgr_of %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)knl_obfile_vol_of(&u);
	tm_printf((UB *)"statpart: knl_obfile_vol_of %d ns\n", sp_ns(t0, n));
	(void)tk_get_otm_u(&t0, NULL);
	for ( i = 0; i < n; i++ ) (void)ob_acc_obj(&u, OB_OP_ATRRD);
	tm_printf((UB *)"statpart: ob_acc_obj %d ns\n", sp_ns(t0, n));
	{
		UB	*meta = NULL;
		INT	len, cap = 0;
		T_OBPRT	*p;

		len = knl_ob_meta_all(&u, 0, &meta, &cap);
		(void)tk_get_otm_u(&t0, NULL);
		for ( i = 0; i < n && len > 0; i++ ) {
			p = NULL;
			if ( knl_ob_prt_parse(meta, len, &p) >= E_OK && p != NULL ) Kfree(p);
		}
		tm_printf((UB *)"statpart: knl_ob_prt_parse of %d bytes %d ns\n", len, sp_ns(t0, n));
		if ( meta != NULL ) Kfree(meta);
	}
	fs_close(fd);
	Kfree(rec);

	NEED_PROG();
	run_ms = 120000;
	nb = run(w, 4, b, sizeof(b) - 1, &code);
	run_ms = 5000;
	if ( nb > 0 ) {
		b[nb] = 0;
		tm_printf((UB *)"%s", b);
	}
	KT_ASSERT(s_has(b, nb, "statbench ok\n"));
	KT_ASSERT_ER(fs_unlink("/tmp/lxsp_b"), EX_OK);
}

/* FIFOs (design 7.2.7): made by mknodat, opened as Linux opens one, bytes through it */
LOCAL void test_fifo( void )
{
	static CONST char *const w[] = { "lxtest", "fifo", "/tmp" };
	static UB b[256];
	INT	n, code;

	NEED_PROG();
	(void)fs_unlink("/tmp/lxfifo");
	(void)fs_unlink("/tmp/lxmknod.bin");
	run_ms = 20000;
	n = run(w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "fifo ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * MAP_SHARED (design 5.10.4): of a file, the same pages for a fork's
 * child and for another process's mapping, written to the file by msync
 * and munmap, a write of the file seen in them; of no file, shared with
 * a child, a futex in it woken across processes
 */
LOCAL void test_shm( void )
{
	static CONST char *const w[] = { "lxtest", "shm", "/tmp" };
	static UB b[256];
	INT	n, code;

	NEED_PROG();
	(void)fs_unlink("/tmp/lxshm.bin");
	run_ms = 20000;
	n = run(w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "shm ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/* BusyBox's mkfifo and flock(1): a FIFO between two of its processes, a lock held by one seen by another */
LOCAL void test_bb_lock( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"BB=" BUSYBOX "; $BB rm -f /tmp/lxbbf /tmp/lxbbl; "
		"$BB mkfifo /tmp/lxbbf && echo mkfifo ok; "
		"( echo through > /tmp/lxbbf ) & $BB cat /tmp/lxbbf; wait; "
		"$BB flock /tmp/lxbbl $BB sleep 2 & $BB sleep 1; "
		"$BB flock -n /tmp/lxbbl $BB echo got || echo busy; wait; "
		"$BB flock -n /tmp/lxbbl $BB echo got; $BB rm -f /tmp/lxbbf /tmp/lxbbl" };
	static UB b[512];
	INT	n, code;

	NEED_BUSYBOX();
	run_ms = 20000;
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "mkfifo ok\nthrough\nbusy\ngot\n"));
	KT_ASSERT_EQ(code, 0);
}

/* /dev/shm, the object shm linked from dev, and memfd_create */
LOCAL void test_devshm( void )
{
	static CONST char *const w[] = { "lxtest", "devshm" };
	static UB b[256];
	T_FSTAT	st;
	INT	n, code;

	NEED_PROG();
	KT_ASSERT_EQ(fs_stat("/dev/shm", &st), EX_OK);
	KT_ASSERT_EQ(st.mode & FS_IFMT, FS_IFDIR);
	(void)fs_unlink("/dev/shm/lxtest.shm");
	run_ms = 20000;
	n = run(w, 2, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "devshm ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/* Whether fs_fdpath of h names it as want */
LOCAL BOOL path_is( INT h, CONST char *want )
{
	char	p[FS_PATH_MAX];

	if ( fs_fdpath(h, p, sizeof(p)) < EX_OK ) return FALSE;
	return ( knl_strcmp(p, want) == 0 ) ? TRUE : FALSE;
}

/* out made top and rest */
LOCAL void path_cat( char *out, CONST char *top, CONST char *rest )
{
	knl_strcpy(out, top);
	knl_strcat(out, rest);
}

/*
 * The path that names an open file now (fs_fdpath, the start of the
 * *at calls and the working directory, design 5.10.3): on FAT (/boot)
 * and in the objects' world (/tmp), a directory on the way renamed is
 * followed; one taken out is EX_NOENT
 */
LOCAL void test_fdpath( void )
{
	CONST char *top[2] = { "/boot", "/tmp" };
	char	a[64], b[64], s[64], f[64], w[80];
	INT	i, hf, hd, hp;

	for ( i = 0; i < 2; i++ ) {
		T_FSTAT	st;

		if ( fs_stat(top[i], &st) < EX_OK ) continue;		/* no /boot on this machine */
		path_cat(a, top[i], "/lxnm_a");
		path_cat(b, top[i], "/lxnm_b");
		path_cat(s, top[i], "/lxnm_a/sub");
		path_cat(f, top[i], "/lxnm_a/sub/f.txt");
		(void)fs_mkdir(a);
		KT_ASSERT_ER(fs_mkdir(s), EX_OK);
		hf = fs_open(f, O_RDWR | O_CREAT | O_TRUNC);
		KT_ASSERT(hf >= 0);
		hd = fs_open(s, O_RDONLY);
		KT_ASSERT(hd >= 0);
		hp = fs_open(top[i], O_RDONLY);
		KT_ASSERT(hp >= 0);
		KT_ASSERT(path_is(hf, f));
		KT_ASSERT(path_is(hd, s));
		KT_ASSERT(path_is(hp, top[i]));
		KT_ASSERT_ER(fs_rename(a, b), EX_OK);
		path_cat(w, top[i], "/lxnm_b/sub/f.txt");
		KT_ASSERT(path_is(hf, w));
		path_cat(w, top[i], "/lxnm_b/sub");
		KT_ASSERT(path_is(hd, w));
		KT_ASSERT_ER(fs_rename(b, a), EX_OK);
		KT_ASSERT(path_is(hf, f));
		fs_close(hf);
		KT_ASSERT_ER(fs_unlink(f), EX_OK);
		KT_ASSERT_ER(fs_rmdir(s), EX_OK);
		{
			char	p[FS_PATH_MAX];

			KT_ASSERT_ER(fs_fdpath(hd, p, sizeof(p)), EX_NOENT);	/* taken out */
		}
		fs_close(hd);
		fs_close(hp);
		(void)fs_rmdir(a);
	}
}

/* ---------------------------------------------------------------- Bun (design 5.10.8 - 5.10.12) */

#define BUN		"/boot/bun"

/*
 * Bun's build for musl: threads, futex, epoll, eventfd, timerfd, signals
 * and the JIT's memory. Its libraries where ld-musl looks for them.
 */
LOCAL void test_bun( void )
{
	static CONST char *const w[] = { "bun", "-e", "console.log(1)" };
	static UB b[1024];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(BUN, &st) < EX_OK ) KT_SKIP("no " BUN " (tools/lx/testroot.sh)");
	NEED_LDSO();
	KT_ASSERT(copy_file("/boot/libstdc++.so.6", "/lib/libstdc++.so.6") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libgcc_s.so.1", "/lib/libgcc_s.so.1") >= EX_OK);
	run_ms = 120000;
	n = run_prog(BUN, w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "1\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * Claude Code's executable, a program of Bun with its scripts in it, of
 * 400MB: it is never in an image, and is there only when put on the
 * test disk by hand for a run. Its pages are read as touched. Only what
 * needs no sign-in is asked: its version and its help.
 */
#define CLAUDE		"/boot/claude"
#define CLAUDE_OBJ	"/tmp/claude"	/* a real object of TSFS */
#ifdef CPU_CORE_X86_64
#define MUSL_LIBC	"/lib/libc.musl-x86_64.so.1"
#else
#define MUSL_LIBC	"/lib/libc.musl-aarch64.so.1"
#endif

/* One run of Claude Code's executable at path with the words w, how long it took told */
LOCAL INT claude_run( CONST char *path, CONST char *const *w, UB *b, INT max, INT *p_code )
{
	SYSTIM	t0, t1;
	INT	n;

	(void)tk_get_otm(&t0);
	n = run_prog(path, w, 2, b, max, p_code);
	(void)tk_get_otm(&t1);
	tm_printf((UB *)"lx: claude %s from %s: %d ms\n", w[1], path, (INT)( t1.lo - t0.lo ));
	return n;
}

LOCAL void test_claude( void )
{
	static CONST char *const v[] = { "claude", "--version" };
	static CONST char *const h[] = { "claude", "--help" };
	static UB b[65536];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(CLAUDE, &st) < EX_OK ) KT_SKIP("no " CLAUDE " (put on the test disk by hand)");
	NEED_LDSO();
	KT_ASSERT(copy_file(LDSO_BOOT, MUSL_LIBC) >= EX_OK);	/* the C library by the name it is linked with */
	run_ms = 300000;
	n = claude_run(CLAUDE, v, b, sizeof(b) - 1, &code);
	KT_ASSERT(s_has(b, n, "Claude Code"));
	KT_ASSERT_EQ(code, 0);
	n = claude_run(CLAUDE, v, b, sizeof(b) - 1, &code);	/* from the pages the first run left kept */
	KT_ASSERT(s_has(b, n, "Claude Code"));
	KT_ASSERT_EQ(code, 0);
	n = claude_run(CLAUDE, h, b, sizeof(b) - 1, &code);
	KT_ASSERT(s_has(b, n, "Usage"));
	KT_ASSERT_EQ(code, 0);

	/* again from a record of a real object of TSFS, where it is put to be used */
	KT_ASSERT(copy_file(CLAUDE, CLAUDE_OBJ) >= EX_OK);
	n = claude_run(CLAUDE_OBJ, v, b, sizeof(b) - 1, &code);
	KT_ASSERT(s_has(b, n, "Claude Code"));
	KT_ASSERT_EQ(code, 0);
	n = claude_run(CLAUDE_OBJ, v, b, sizeof(b) - 1, &code);
	KT_ASSERT(s_has(b, n, "Claude Code"));
	KT_ASSERT_EQ(code, 0);
	(void)fs_unlink(CLAUDE_OBJ);
	run_ms = 5000;
}

/* ---------------------------------------------------------------- the toolchains for lx (design 12.1) */

#define TCHAIN		"/boot/tchain.sh"

/* KB free on the volume of "/" */
LOCAL INT kb_free( void )
{
	T_FSSTAT	st;

	return ( fs_statvfs("/", &st) >= EX_OK ) ? (INT)( st.bfree * st.bsize / 1024 ) : -1;
}

/* ms since t0 */
LOCAL INT ms_since( CONST SYSTIM *t0 )
{
	SYSTIM	t1;

	(void)tk_get_otm(&t1);
	return (INT)( t1.lo - t0->lo );
}

/*
 * One package of a toolchain (tools/mktpk.py --tree) on /boot installed
 * as the バージョン sheet installs one: taken in as ファイル変換 takes a
 * file in, then installed in steps (dt_pkg_install_begin, dt_pkg_step), the
 * longest step said. Installed again it is not newer, and goes on
 * only when told to, as an update over the same objects. The package
 * object is deleted after, as the person would. Its top in *p_top.
 */
LOCAL void tchain_install( CONST char *path, TS_UUID *p_top )
{
	TS_UUID	pkg, again;
	SYSTIM	t0;
	UINT	how = 0;
	INT	f0, f1, left = 0, done = 0, steps = 0, most = 0, ms;
	ER	er;

	f0 = kb_free();
	(void)tk_get_otm(&t0);
	er = xf_import_path(path, "boot", NULL, NULL, NULL, &pkg);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) return;
	f1 = kb_free();
	tm_printf((UB *)"lx: tchain: %s taken in in %d ms, %d KB\n", path, ms_since(&t0), f0 - f1);
	(void)tk_get_otm(&t0);
	er = dt_pkg_install_begin(&pkg, FALSE, 0, NULL, p_top, &how, &left);
	if ( er == E_LIMIT ) {
		/* on the disk from a run before */
		er = dt_pkg_install_begin(&pkg, TRUE, 0, NULL, p_top, &how, &left);
	}
	KT_ASSERT_ER(er, E_OK);
	KT_ASSERT(left > 1);
	/* a step at a time, each short, as the desktop's loop is let answer between them */
	while ( er >= E_OK && done < left ) {
		SYSTIM	s0;

		(void)tk_get_otm(&s0);
		er = dt_pkg_step(0, &done, &left);
		ms = ms_since(&s0);
		if ( ms > most ) most = ms;
		steps++;
	}
	KT_ASSERT_ER(er, E_OK);
	tm_printf((UB *)"lx: tchain: %s installed in %d ms (how %d), %d KB, %d steps in %d calls, longest %d ms\n",
		  path, ms_since(&t0), (INT)how, f1 - kb_free(), left, steps, most);
	KT_ASSERT_ER(dt_pkg_install(&pkg, FALSE, 0, NULL, &again, &how), E_LIMIT);
	(void)tk_get_otm(&t0);
	KT_ASSERT_ER(dt_pkg_install(&pkg, TRUE, 0, NULL, &again, &how), E_OK);
	KT_ASSERT_EQ((INT)how, (INT)DT_PKG_UPDATED);
	KT_ASSERT(ts_uuid_cmp(&again, p_top) == 0);
	tm_printf((UB *)"lx: tchain: %s updated in %d ms\n", path, ms_since(&t0));
	KT_ASSERT_ER(ob_del_obj(&pkg), E_OK);
}

/*
 * The cross compilers built as static musl programs (the packages of
 * tools/toolchain/build_toolchain.sh): a part of the aarch64-none-elf and
 * of the x86_64-elf toolchain, each a package of a tree, installed from
 * /boot and linked from "/"; BusyBox's sh then compiles a C file with
 * each compiler from there and lists the code of the objects. Only on a
 * test disk made with TCHAIN_TEST (build_make/posix.mk).
 */
LOCAL void test_tchain( void )
{
	static CONST char *const w[] = { "busybox", "sh", TCHAIN };
	static CONST char *const pk[] = { "/boot/tchain-aarch64.tpk", "/boot/tchain-x86_64.tpk" };
	static CONST char *const at[] = { "/aarch64-none-elf-gcc", "/x86_64-elf-gcc" };
	static UB b[8192];
	T_FSTAT	st;
	TS_UUID	top[2];
	SYSTIM	t0, t1;
	INT	n, code, i, f0;

	if ( fs_stat(TCHAIN, &st) < EX_OK ) KT_SKIP("no " TCHAIN " (make TCHAIN_TEST=...)");
	NEED_BUSYBOX();
	(void)dt_prog_start();
	for ( i = 0; i < (INT)( sizeof(pk) / sizeof(pk[0]) ); i++ ) {
		KT_ASSERT(fs_stat(pk[i], &st) >= EX_OK);
		tchain_install(pk[i], &top[i]);
	}
	run_ms = 1200000;
	(void)tk_get_otm(&t0);
	n = run_prog(BUSYBOX, w, 3, b, sizeof(b) - 1, &code);
	(void)tk_get_otm(&t1);
	run_ms = 5000;
	tm_printf((UB *)"lx: tchain took %d ms\n", (INT)( t1.lo - t0.lo ));
	KT_ASSERT(s_has(b, n, "tchain: aarch64-none-elf ok"));
	KT_ASSERT(s_has(b, n, "tchain: x86_64-elf ok"));
	KT_ASSERT(s_has(b, n, "tchain: all ok"));
	KT_ASSERT_EQ(code, 0);

	/* deleted as 削除 of the バージョン sheet deletes them: out of "/", the space given back */
	for ( i = 0; i < 2; i++ ) {
		f0 = kb_free();
		(void)tk_get_otm(&t0);
		KT_ASSERT_ER(dt_pkg_remove(&top[i], 0), E_OK);
		tm_printf((UB *)"lx: tchain: %s deleted in %d ms, %d KB\n", at[i], ms_since(&t0), kb_free() - f0);
		KT_ASSERT(fs_stat(at[i], &st) < EX_OK);
		KT_ASSERT_ER(dt_pkg_remove(&top[i], 0), E_OBJ);
	}
}

/* ---------------------------------------------------------------- sockets (design 5.10.13) */

/* TCP and UDP over the loopback, epoll and a blocking accept and recv, SO_RCVTIMEO */
LOCAL void test_sock( void )
{
	NEED_PROG();
	lx_says("sock", "sock ok\n");
}

/* AF_UNIX stream sockets over the stream objects: socketpair, names, close meeting writes */
LOCAL void test_unix( void )
{
	NEED_PROG();
	run_ms = 30000;
	lx_says("unix", "unix ok\n");
	run_ms = 5000;
}

#ifdef KT_NET_USER
/*
 * On QEMU's user network (make ... NET=user): the address and name
 * server asked of its DHCP, as the test machine does not ask by itself,
 * and waited for up to 30 s. Not getting them is the test's failure.
 */
LOCAL BOOL net_user( void )
{
	UW	dns = 0;
	INT	i;

	if ( so_getdns(&dns) >= E_OK && dns != 0 ) return TRUE;
	(void)so_dhcp_start();
	for ( i = 0; i < 300; i++ ) {
		if ( so_getdns(&dns) >= E_OK && dns != 0 ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

#define NEED_NET()	do { if ( !net_user() ) { KT_ASSERT(FALSE); return; } } while ( 0 )
#else
#define NEED_NET()	KT_SKIP("not on the user network (NET=user)")
#endif

/* The host's HTTP server for the tests (tools/httpd_test.py, port 2180 of the makefile) */
#define HOST_HTTP	"2180"

LOCAL void test_sock_host( void )
{
	static CONST char *const w[] = { "lxtest", "tcphost", "10.0.2.2", HOST_HTTP };
	static UB b[512];
	INT	n, code;

	NEED_PROG();
	NEED_NET();
	n = run(w, 4, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "HTTP/1."));
	KT_ASSERT(s_has(b, n, "tcphost ok\n"));
	KT_ASSERT_EQ(code, 0);
}

/* /etc/resolv.conf as the network settings say, and /etc/hosts */
LOCAL void test_resolv( void )
{
	static UB b[512];
	INT	fd, n;

	NEED_NET();
	for ( n = 0; n < 50; n++ ) {
		T_FSTAT	st;

		if ( fs_stat("/etc/resolv.conf", &st) >= EX_OK ) break;
		tk_dly_tsk(100);
	}
	fd = fs_open("/etc/resolv.conf", O_RDONLY);
	KT_ASSERT(fd >= 0);
	n = fs_read(fd, b, sizeof(b) - 1);
	fs_close(fd);
	KT_ASSERT(n > 0);
	b[n] = 0;
	tm_printf((UB *)"lx: resolv.conf [%s]\n", b);
	KT_ASSERT(s_has(b, n, "nameserver 10.0.2.3\n"));
	fd = fs_open("/etc/hosts", O_RDONLY);
	KT_ASSERT(fd >= 0);
	n = fs_read(fd, b, sizeof(b) - 1);
	fs_close(fd);
	KT_ASSERT(n > 0 && s_has(b, n, "localhost"));
}

/* BusyBox's wget: musl's name lookup of a number, a connection and HTTP over it */
LOCAL void test_bb_wget( void )
{
	static CONST char *const w[] = { "busybox", "wget", "-q", "-O", "-", "http://10.0.2.2:" HOST_HTTP "/hello" };

	NEED_NET();
	bb(w, 6, "TessronOS\n");
}

/*
 * Bun on the network as Claude Code uses it: its own HTTP client to the
 * host (fetch), and names looked up through musl's resolver with
 * /etc/hosts and /etc/resolv.conf (dns.lookup)
 */
LOCAL void test_bun_net( void )
{
	static CONST char *const w[] = { "bun", "-e",
		"const r = await fetch('http://10.0.2.2:" HOST_HTTP "/todos/1'); const j = await r.json();"
		"console.log('fetch', r.status, j.id);"
		"const dns = require('dns').promises;"
		"const l = await dns.lookup('localhost', { family: 4 }); console.log('local', l.address);"
		"const g = await dns.lookup('www.raspberrypi.com'); console.log('dns', g.family);" };
	static UB b[1024];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(BUN, &st) < EX_OK ) KT_SKIP("no " BUN " (tools/lx/testroot.sh)");
	NEED_LDSO();
	NEED_NET();
	KT_ASSERT(copy_file("/boot/libstdc++.so.6", "/lib/libstdc++.so.6") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libgcc_s.so.1", "/lib/libgcc_s.so.1") >= EX_OK);
	run_ms = 120000;
	n = run_prog(BUN, w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "fetch 200 1\n"));
	KT_ASSERT(s_has(b, n, "local 127.0.0.1\n"));
	KT_ASSERT(s_has(b, n, "dns "));
	KT_ASSERT_EQ(code, 0);
}

/* SA_NOCLDSTOP, SA_NOCLDWAIT, a Linux-only signal's end as wait4 gives it */
LOCAL void test_chld( void )
{
	NEED_PROG();
	lx_says("chld", "chld ok\n");
}

/* ---------------------------------------------------------------- on a pseudo terminal */

LOCAL BOOL dev_ready( void )
{
	T_FSXSTAT x;
	INT	i;

	for ( i = 0; i < 50; i++ ) {
		if ( fs_xstat("/dev/ptmx", &x) >= EX_OK ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

/* The slave of a new pty, its master in *p_m and its number in *p_no */
LOCAL INT pty_open( INT *p_m, INT *p_no )
{
	char	path[24] = "/dev/pts";
	char	dg[12];
	INT	m, s, no = -1, k = 8, nd = 0, v;

	m = fs_open("/dev/ptmx", O_RDWR);
	if ( m < 0 ) return m;
	if ( fs_ioctl(m, FS_IOC_GPTN, &no) < EX_OK ) {
		fs_close(m);
		return EX_IO;
	}
	v = no;
	do { dg[nd++] = (char)( '0' + v % 10 ); v /= 10; } while ( v > 0 );
	while ( nd > 0 ) path[k++] = dg[--nd];
	path[k] = 0;
	s = fs_open(path, O_RDWR);
	if ( s < 0 ) {
		fs_close(m);
		return s;
	}
	*p_m = m;
	*p_no = no;
	return s;
}

/* BusyBox run with the words on the pty m, sl (both closed), what is typed written to its master first */
LOCAL INT run_on( INT m, INT sl, CONST char *const *words, INT nw, CONST char *typed, UB *out, INT max, INT *p_code )
{
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=vt100" };
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	fds[3], n;
	ID	pid;

	*p_code = -9999;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) {
		fs_close(sl);
		fs_close(m);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = fds[1] = fds[2] = sl;
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, words, nw, env, 3);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(BUSYBOX, &sp);
	Kfree(a);
	fs_close(sl);
	if ( pid <= 0 ) {
		fs_close(m);
		return (INT)pid;
	}
	if ( typed != NULL ) {
		(void)fs_write(m, typed, s_len(typed));
	}
	n = read_all(m, out, max, 2000);
	if ( ts_wai_prc(pid, &ps, 5000) >= E_OK ) {
		*p_code = ps.exitcd;
	} else {
		knl_lx_tell(pid);		/* still running: where it is */
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	fs_close(m);
	tm_printf((UB *)"lx: tty %s said [%s] code %d\n", words[1], out, *p_code);
	return n;
}

LOCAL INT run_tty( CONST char *const *words, INT nw, CONST char *typed, UB *out, INT max, INT *p_code )
{
	INT	m = -1, sl, no;

	*p_code = -9999;
	sl = pty_open(&m, &no);
	if ( sl < 0 ) return sl;
	return run_on(m, sl, words, nw, typed, out, max, p_code);
}

#define NEED_TTY()	do { NEED_BUSYBOX(); if ( !dev_ready() ) KT_SKIP("no /dev/ptmx"); } while ( 0 )

/* stty reads the terminal's termios as Linux's: the flags it says are those of a new pty */
LOCAL void test_tty_stty( void )
{
	static CONST char *const w[] = { "busybox", "stty", "-a" };
	static UB b[1024];
	INT	n, code;

	NEED_TTY();
	n = run_tty(w, 3, NULL, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "speed 38400 baud"));
	KT_ASSERT(s_has(b, n, " icanon"));
	KT_ASSERT(s_has(b, n, " echo"));
	KT_ASSERT(s_has(b, n, " icrnl"));
	KT_ASSERT(s_has(b, n, "opost -olcuc"));
	KT_ASSERT(s_has(b, n, " onlcr"));
	KT_ASSERT_EQ(code, 0);
}

/* A line typed, edited by the line discipline and read by the shell, which waits for it with ppoll */
LOCAL void test_tty_read( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c", "read x; echo got $x" };
	static UB b[512];
	INT	n, code;

	NEED_TTY();
	n = run_tty(w, 4, "abd\177c\r", b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "got abc\r\n"));
	KT_ASSERT_EQ(code, 0);
}

/* The names of Linux's that are not the objects': /dev/pts/N, /dev/stdout, /dev/fd/N */
LOCAL void test_tty_names( void )
{
	static UB b[512];
	char	cmd[96] = "echo one > /dev/stdout; echo two > /dev/fd/1; echo three > /dev/pts/";
	CONST char *w[4];
	INT	n, code, m = -1, sl, no, k, nd = 0;
	char	dg[12];

	NEED_TTY();
	sl = pty_open(&m, &no);
	KT_ASSERT(sl >= 0);
	if ( sl < 0 ) return;
	k = s_len(cmd);
	do { dg[nd++] = (char)( '0' + no % 10 ); no /= 10; } while ( no > 0 );
	while ( nd > 0 ) cmd[k++] = dg[--nd];
	cmd[k] = 0;
	w[0] = "busybox";
	w[1] = "sh";
	w[2] = "-c";
	w[3] = cmd;
	n = run_on(m, sl, w, 4, NULL, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "one\r\n"));
	KT_ASSERT(s_has(b, n, "two\r\n"));
	KT_ASSERT(s_has(b, n, "three\r\n"));
	KT_ASSERT_EQ(code, 0);
}

/* ---------------------------------------------------------------- bash on a pseudo terminal (design 5.10.7) */

#define BASH		"/boot/bash"

/* bash and the libraries it needs where ld-musl looks for them: /lib, as the interpreter */
LOCAL BOOL bash_ready( void )
{
	T_FSTAT	st;

	if ( !dev_ready() || fs_stat(BASH, &st) < EX_OK || fs_stat(BUSYBOX, &st) < EX_OK || !ldso_ready() ) {
		return FALSE;
	}
	return copy_file("/boot/libreadline.so.8", "/lib/libreadline.so.8") >= EX_OK
	    && copy_file("/boot/libncursesw.so.6", "/lib/libncursesw.so.6") >= EX_OK;
}

/* What is typed, and how long to read what comes back after it */
typedef struct {
	CONST char	*in;
	INT		ms;
} TYPED;

/*
 * An interactive bash, the session leader with the pty as its
 * controlling terminal (BusyBox's setsid -c), the lines typed one by
 * one; what it wrote to the terminal in out
 */
LOCAL INT bash_talk( CONST TYPED *t, INT nt, UB *out, INT max )
{
	static CONST char *const w[] = { "busybox", "setsid", "-c", BASH, "--norc", "--noprofile", "-i" };
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=dumb", "PS1=$ " };
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	fds[3], n = 0, i, m = -1, sl, no;
	ID	pid;

	sl = pty_open(&m, &no);
	if ( sl < 0 ) return sl;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) {
		fs_close(sl);
		fs_close(m);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = fds[1] = fds[2] = sl;
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, w, 7, env, 4);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(BUSYBOX, &sp);
	Kfree(a);
	fs_close(sl);
	if ( pid <= 0 ) {
		fs_close(m);
		return (INT)pid;
	}
	n = read_all(m, out, max, 3000);		/* its prompt */
	for ( i = 0; i < nt; i++ ) {
		(void)fs_write(m, t[i].in, s_len(t[i].in));
		n += read_all(m, out + n, max - n, t[i].ms);
	}
	(void)ts_wai_prc(pid, &ps, 2000);		/* setsid itself: bash is its child */
	fs_close(m);
	tm_printf((UB *)"lx: bash said [%s]\n", out);
	return n;
}

/*
 * Job control: a job in the background, listed and killed; one in the
 * foreground stopped with ^Z, continued in the background, brought back
 * and interrupted with ^C
 */
LOCAL void test_bash_jobs( void )
{
	static CONST TYPED t[] = {
		{ "echo start\r", 1500 },
		{ BUSYBOX " sleep 30 &\r", 1500 },
		{ "jobs\r", 1500 },
		{ "kill %1\r", 1500 },
		{ "jobs\r", 1500 },
		{ BUSYBOX " sleep 30\r", 1500 },
		{ "\032", 2000 },
		{ "bg\r", 1500 },
		{ "fg\r", 1500 },
		{ "\003", 2000 },
		{ "echo done $?\r", 1500 },
		{ "exit\r", 1500 },
	};
	static UB b[8192];
	INT	n;

	if ( !bash_ready() ) KT_SKIP("no " BASH " or its libraries (tools/lx/testroot.sh), or no /dev/ptmx");
	n = bash_talk(t, sizeof(t) / sizeof(t[0]), b, sizeof(b));
	KT_ASSERT(s_has(b, n, "start\r\n"));
	KT_ASSERT(!s_has(b, n, "no job control"));
	KT_ASSERT(s_has(b, n, "Running"));
	KT_ASSERT(s_has(b, n, "Terminated"));
	KT_ASSERT(s_has(b, n, "Stopped"));
	KT_ASSERT(s_has(b, n, "done 130\r\n"));
}

/* ---------------------------------------------------------------- keys of a full-screen program (design 5.10.6) */

/*
 * The words run by BusyBox's setsid -c on a new pty (the session leader
 * with it as its controlling terminal), as the console starts a Linux
 * program; its master in *p_m, its pid returned
 */
LOCAL ID tty_session( CONST char *const *w, INT nw, CONST char *const *env, INT ne, INT *p_m )
{
	UB	*a;
	T_SPAWN	sp;
	INT	fds[3], m = -1, sl, no;
	ID	pid;

	*p_m = -1;
	sl = pty_open(&m, &no);
	if ( sl < 0 ) return sl;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) {
		fs_close(sl);
		fs_close(m);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = fds[1] = fds[2] = sl;
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, w, nw, env, ne);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(BUSYBOX, &sp);
	Kfree(a);
	fs_close(sl);
	if ( pid <= 0 ) {
		fs_close(m);
		return pid;
	}
	*p_m = m;
	return pid;
}

/* What the master gives appended to b (*p_n so far) until it holds text or ms pass */
LOCAL BOOL tty_until( INT m, UB *b, INT *p_n, INT max, CONST char *text, INT ms )
{
	INT	i, r;

	for ( i = 0; i < ms / 200 && !s_has(b, *p_n, text); i++ ) {
		r = read_all(m, b + *p_n, max - *p_n, 200);
		if ( r > 0 ) *p_n += r;
	}
	return s_has(b, *p_n, text);
}

/* Keys typed to a session's master one by one, each to be read as want says it */
typedef struct {
	CONST char	*keys;
	CONST char	*want;
} KEYED;

/* What the master of the last tty_keys gave */
LOCAL UB	tk_said[8192];

/* The keys typed; what the master gave is left in tk_said, its length returned */
LOCAL INT tty_keys( CONST char *what, CONST char *const *w, INT nw, CONST char *const *env, INT ne,
		    CONST char *ready, CONST KEYED *k, INT nk, INT ms )
{
	UB	*b = tk_said;
	T_PSTS	ps;
	INT	m, n = 0, i;
	ID	pid;

	b[0] = 0;
	pid = tty_session(w, nw, env, ne, &m);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return 0;
	KT_ASSERT(tty_until(m, b, &n, sizeof(tk_said), ready, ms));
	for ( i = 0; i < nk; i++ ) {
		(void)fs_write(m, k[i].keys, s_len(k[i].keys));
		if ( !tty_until(m, b, &n, sizeof(tk_said), k[i].want, 5000) ) {
			tm_printf((UB *)"lx: %s: key %d not read as [%s]\n", what, i, k[i].want);
			KT_ASSERT(FALSE);
			break;
		}
	}
	tm_printf((UB *)"lx: %s said [%s]\n", what, b);
	if ( ts_wai_prc(pid, &ps, 5000) < E_OK ) {
		knl_lx_tell(pid);
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	fs_close(m);
	return n;
}

/*
 * Keys of a program that sets its terminal raw and reads them as Bun
 * does: the terminal opened again by its name without waiting, read
 * through epoll with EPOLLONESHOT (lxtest ttyin). Letters, and the text
 * of かな漢字変換 at once in UTF-8.
 */
LOCAL void test_tty_keys( void )
{
	static CONST char *const w[] = { "busybox", "setsid", "-c", LXTEST, "ttyin", "10" };
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=xterm-256color" };
	static CONST KEYED k[] = {
		{ "ab", "ttyin got 6162\r\n" },
		{ "\xE6\xBC\xA2\xE5\xAD\x97", "ttyin got e6bca2e5ad97\r\n" },
		{ "\r", "ttyin got 0d\r\n" },
		{ "\003", "ttyin got 03\r\n" },
		{ "q", "ttyin ok" },
	};

	INT	n;

	NEED_PROG();
	NEED_TTY();
	n = tty_keys("ttyin", w, 6, env, 3, "ttyin ready", k, 5, 5000);
	/* as on Linux: TIOCGPTN of a slave is ENOTTY, /proc/self/fd/0 names /dev/pts/N, which stat finds as fstat does */
	KT_ASSERT(s_has(tk_said, n, "ttyin ptn -25\r\n"));
	KT_ASSERT(s_has(tk_said, n, "ttyin name /dev/pts/"));
	KT_ASSERT(s_has(tk_said, n, "ttyin reopen "));
}

/*
 * The same of Bun itself: process.stdin raw, read on 'readable' as a
 * screen of Ink reads it, after the modes such a screen turns on. Then
 * the children a program of Bun starts as Claude Code's prompt does
 * (child_process and Bun.spawn: pipes, its own terminal handed on, a
 * group of its own, a login shell), each followed by a key, which must
 * still come to it; and raw mode turned off and on again.
 */
#define BK_JS \
	"const s = process.stdin, cp = require('child_process'), BB = '" BUSYBOX "';" \
	"const say = (t) => process.stdout.write(t + '\\n');" \
	"const kids = {" \
	"  1: () => Bun.spawnSync([BB, 'true']).exitCode," \
	"  2: () => cp.spawnSync(BB, ['sh', '-c', 'true'], { stdio: 'inherit' }).status," \
	"  3: () => new Promise(r => cp.spawn(BB, ['sh', '-c', 'echo x'], { stdio: ['ignore', 'pipe', 'pipe'] }).on('exit', r))," \
	"  4: () => new Promise(r => cp.spawn(BB, ['sh', '-c', 'true'], { detached: true, stdio: 'ignore' }).on('exit', r))," \
	"  5: () => Bun.spawn([BB, 'sh', '-l', '-c', 'true'], { stdin: 'inherit', stdout: 'pipe' }).exited," \
	"  6: () => new Promise(r => cp.exec(BB + ' sh -c \"' + BB + ' true\"', () => r(0)))," \
	"  7: () => { s.setRawMode(false); s.setRawMode(true); return 0; } };" \
	"s.setRawMode(true);" \
	"process.stdout.write('\\x1b[?2004h\\x1b[?1004h\\x1b[>1u');" \
	"s.on('readable', () => { let d; while ( ( d = s.read() ) !== null ) {" \
	"  const b = Buffer.from(d); say('key[' + b.toString('hex') + ']');" \
	"  if ( b.includes(113) ) { s.setRawMode(false); process.exit(0); }" \
	"  const f = kids[String.fromCharCode(b[0])];" \
	"  if ( f ) Promise.resolve(f()).then(c => say('kid ' + String.fromCharCode(b[0]) + ' ' + c)); } });" \
	"say('bun ready');"

LOCAL void test_bun_keys( void )
{
	static CONST char *const w[] = { "busybox", "setsid", "-c", BUN, "-e", BK_JS };
	static CONST char *const env[] = { "PATH=/bin", "HOME=/tmp", "TERM=xterm-256color" };
	static CONST KEYED k[] = {
		{ "ab", "key[6162]\r\n" },
		{ "\xE6\xBC\xA2\xE5\xAD\x97", "key[e6bca2e5ad97]\r\n" },
		{ "\r", "key[0d]\r\n" },
		{ "1", "kid 1 0\r\n" }, { "c", "key[63]\r\n" },
		{ "2", "kid 2 0\r\n" }, { "d", "key[64]\r\n" },
		{ "3", "kid 3 0\r\n" }, { "e", "key[65]\r\n" },
		{ "4", "kid 4 0\r\n" }, { "f", "key[66]\r\n" },
		{ "5", "kid 5 0\r\n" }, { "g", "key[67]\r\n" },
		{ "6", "kid 6 0\r\n" }, { "h", "key[68]\r\n" },
		{ "7", "kid 7 0\r\n" }, { "i", "key[69]\r\n" },
		{ "q", "key[71]\r\n" },
	};
	T_FSTAT	st;

	if ( fs_stat(BUN, &st) < EX_OK ) KT_SKIP("no " BUN " (tools/lx/testroot.sh)");
	NEED_TTY();
	NEED_LDSO();
	KT_ASSERT(copy_file("/boot/libstdc++.so.6", "/lib/libstdc++.so.6") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libgcc_s.so.1", "/lib/libgcc_s.so.1") >= EX_OK);
	tty_keys("bun keys", w, 6, env, 3, "bun ready", k, (INT)( sizeof(k) / sizeof(k[0]) ), 60000);
}

/* ---------------------------------------------------------------- Claude Code's screen, HTTPS, git and rg */

/*
 * What a screen program wrote, as text: the escape sequences (CSI,
 * OSC, the others of two bytes), blanks and line ends dropped, as such
 * a program moves the cursor instead of writing blanks. Appended to t
 * (*p_n bytes so far, max in all); when t is full its first half goes.
 */
LOCAL void scr_text( CONST UB *raw, INT n, UB *t, INT *p_n, INT max )
{
	INT	i = 0, k = *p_n;

	while ( i < n ) {
		UB	c = raw[i++];

		if ( c == 0x1B && i < n ) {
			c = raw[i++];
			if ( c == '[' ) {
				while ( i < n && ( raw[i] < 0x40 || raw[i] > 0x7E ) ) i++;
				i++;
			} else if ( c == ']' || c == 'P' || c == '_' ) {
				while ( i < n && raw[i] != 0x07 && !( raw[i] == 0x1B && i + 1 < n && raw[i + 1] == '\\' ) ) i++;
				i += ( i < n && raw[i] == 0x07 ) ? 1 : 2;
			}
			continue;
		}
		if ( c <= ' ' ) continue;
		if ( k >= max - 1 ) {
			knl_memcpy(t, t + max / 2, (SZ)( k - max / 2 ));
			k -= max / 2;
		}
		t[k++] = c;
	}
	t[k] = 0;
	*p_n = k;
}

/*
 * Claude Code's interactive screen on a pty of 100 x 30 with the
 * terminal xterm-256color, as the terminal of コード編集 is: the session
 * leader with the pty as its controlling terminal, a home of its own
 * with nothing in it. It is to come to its first screen of a first
 * start -- the choice of the text style, or the login method -- and is
 * then ended; nothing is typed, so it never signs in. A change of the
 * size (SIGWINCH) is to draw it again. On the user network only: it
 * looks for api.anthropic.com first.
 */
#define CC_HOME		"/tmp/cchome"

LOCAL void test_claude_tui( void )
{
	static CONST char *const w[] = { "busybox", "setsid", "-c", CLAUDE };
	static CONST char *const env[] = { "PATH=/bin", "HOME=" CC_HOME, "TERM=xterm-256color", "COLORTERM=truecolor",
					   "DISABLE_AUTOUPDATER=1", "DISABLE_TELEMETRY=1" };
	static UB raw[16384], txt[65536];
	T_FSWINSZ ws;
	T_SPAWN	sp;
	T_PSTS	ps;
	T_FSTAT	st;
	UB	*a;
	INT	fds[3], m = -1, sl, no, n, k = 0, i, k0;
	BOOL	first = FALSE;
	ID	pid;

	if ( fs_stat(CLAUDE, &st) < EX_OK ) KT_SKIP("no " CLAUDE " (put on the test disk by hand)");
	NEED_TTY();
	NEED_LDSO();
	NEED_NET();
	KT_ASSERT(copy_file(LDSO_BOOT, MUSL_LIBC) >= EX_OK);
	(void)fs_mkdir(CC_HOME);
	sl = pty_open(&m, &no);
	KT_ASSERT(sl >= 0);
	if ( sl < 0 ) return;
	ws.ws_row = 30;
	ws.ws_col = 100;
	ws.ws_xpixel = ws.ws_ypixel = 0;
	(void)fs_ioctl(m, FS_IOC_SWINSZ, &ws);
	a = (UB *)Kmalloc(4096);
	KT_ASSERT(a != NULL);
	if ( a == NULL ) {
		fs_close(sl);
		fs_close(m);
		return;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = fds[1] = fds[2] = sl;
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, w, 4, env, 6);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(BUSYBOX, &sp);
	Kfree(a);
	fs_close(sl);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) {
		fs_close(m);
		return;
	}

	/* its first screen, for up to 3 minutes */
	for ( i = 0; i < 90 && !first; i++ ) {
		n = read_all(m, raw, sizeof(raw), 2000);
		scr_text(raw, n, txt, &k, sizeof(txt));
		first = s_has(txt, k, "Choosethetextstyle") || s_has(txt, k, "Selectloginmethod")
		     || s_has(txt, k, "Unabletoconnect");
	}
	tm_printf((UB *)"lx: claude's screen [%s]\n", ( k > 1500 ) ? txt + k - 1500 : txt);
	KT_ASSERT(s_has(txt, k, "WelcometoClaudeCode"));
	KT_ASSERT(s_has(txt, k, "Choosethetextstyle") || s_has(txt, k, "Selectloginmethod"));

	/* a new size: drawn again */
	k0 = k;
	ws.ws_row = 40;
	ws.ws_col = 120;
	(void)fs_ioctl(m, FS_IOC_SWINSZ, &ws);
	for ( i = 0; i < 5 && k == k0; i++ ) {
		n = read_all(m, raw, sizeof(raw), 2000);
		scr_text(raw, n, txt, &k, sizeof(txt));
	}
	tm_printf((UB *)"lx: claude drew %d more after SIGWINCH\n", k - k0);
	KT_ASSERT(k > k0);

	(void)ts_ter_prc(pid, TS_ABORT_TERM);
	(void)ts_wai_prc(pid, &ps, 10000);
	fs_close(m);
}

/*
 * Bun's child processes, as Claude Code runs its tools: Bun.spawn with a
 * pipe (one end of a socketpair as the child's output) and its end
 * awaited through a pidfd and epoll, Bun.spawnSync.
 */
LOCAL void test_bun_spawn( void )
{
	static CONST char *const w[] = { "bun", "-e",
		"const p = Bun.spawn(['" BUSYBOX "', 'echo', 'child'], { stdout: 'pipe' });"
		"const t = await new Response(p.stdout).text(); console.log('spawn', t.trim(), await p.exited);"
		"const r = Bun.spawnSync(['" BUSYBOX "', 'sh', '-c', 'exit 3']); console.log('sync', r.exitCode);" };
	static UB b[1024];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(BUN, &st) < EX_OK ) KT_SKIP("no " BUN " (tools/lx/testroot.sh)");
	NEED_LDSO();
	NEED_BUSYBOX();
	KT_ASSERT(copy_file("/boot/libstdc++.so.6", "/lib/libstdc++.so.6") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libgcc_s.so.1", "/lib/libgcc_s.so.1") >= EX_OK);
	run_ms = 60000;
	n = run_prog(BUN, w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "spawn child 0\n"));
	KT_ASSERT(s_has(b, n, "sync 3\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * HTTPS as Claude Code makes it: Bun's TLS with the certificates it
 * carries, to api.anthropic.com, as far as the handshake (the
 * certificate checked); nothing is sent over it
 */
LOCAL void test_bun_tls( void )
{
	static CONST char *const w[] = { "bun", "-e",
		"const tls = require('tls');"
		"const s = tls.connect({ host: 'api.anthropic.com', port: 443, servername: 'api.anthropic.com' }, () => {"
		" console.log('tls', s.authorized, s.getProtocol()); s.destroy(); process.exit(0); });"
		"s.on('error', (e) => { console.log('tls error', e.message); process.exit(1); });" };
	static UB b[1024];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(BUN, &st) < EX_OK ) KT_SKIP("no " BUN " (tools/lx/testroot.sh)");
	NEED_LDSO();
	NEED_NET();
	KT_ASSERT(copy_file("/boot/libstdc++.so.6", "/lib/libstdc++.so.6") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libgcc_s.so.1", "/lib/libgcc_s.so.1") >= EX_OK);
	run_ms = 60000;
	n = run_prog(BUN, w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "tls true TLSv1.3\n") || s_has(b, n, "tls true TLSv1.2\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * git of Alpine, dynamic with musl (tools/lx/testroot.sh, on the test
 * disk only), and ripgrep, a static program (put on the test disk by
 * hand); never in an image: a repository made, a file committed and
 * changed, git status; rg finding a word in a tree. fork and exec, pipes,
 * mmap of files, rename over a name (the index and its lock), link
 * falling back to rename (objects), symlink refused (core.symlinks false).
 */
#define GIT		"/boot/git"
#define RG		"/boot/rg"

LOCAL void test_git( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"exec 2>&1; set -e; " BUSYBOX " rm -rf /tmp/gt; " BUSYBOX " mkdir /tmp/gt; cd /tmp/gt;"
		GIT " init -q; echo one > f.txt; " BUSYBOX " mkdir d; echo two > d/g.txt;"
		GIT " add f.txt d; " GIT " -c user.name=t -c user.email=t@example.com commit -q -m first;"
		"echo more >> f.txt; echo new > n.txt; " GIT " status --short; "
		GIT " log --oneline | " BUSYBOX " wc -l; " BUSYBOX " ln -s f.txt lnk; " GIT " add lnk;"
		GIT " ls-files -s lnk | " BUSYBOX " cut -c1-6; echo git done" };
	static UB b[2048];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(GIT, &st) < EX_OK ) KT_SKIP("no " GIT " (tools/lx/testroot.sh)");
	NEED_BUSYBOX();
	NEED_LDSO();
	/* git of Alpine and what it is linked with, where ld-musl looks for them */
	KT_ASSERT(copy_file(LDSO_BOOT, MUSL_LIBC) >= EX_OK);
	KT_ASSERT(copy_file("/boot/libpcre2-8.so.0", "/lib/libpcre2-8.so.0") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libz.so.1", "/lib/libz.so.1") >= EX_OK);
	run_ms = 60000;
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, " M f.txt\n"));
	KT_ASSERT(s_has(b, n, "?? n.txt\n"));
	KT_ASSERT(s_has(b, n, "1\n"));
	KT_ASSERT(s_has(b, n, "120000\ngit done\n"));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_rg( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"exec 2>&1; set -e; " BUSYBOX " rm -rf /tmp/rgt; " BUSYBOX " mkdir -p /tmp/rgt/sub; echo 'alpha beta' > /tmp/rgt/a.txt;"
		"echo 'gamma beta delta' > /tmp/rgt/sub/b.txt; echo none > /tmp/rgt/c.txt;"
		"cd /tmp/rgt; " RG " --no-config -n --sort path beta .; " RG " --no-config -c -j4 a .; echo rg done" };
	static UB b[2048];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(RG, &st) < EX_OK ) KT_SKIP("no " RG " (put on the test disk by hand)");
	NEED_BUSYBOX();
	run_ms = 30000;
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(s_has(b, n, "a.txt:1:alpha beta\n"));
	KT_ASSERT(s_has(b, n, "sub/b.txt:1:gamma beta delta\n"));
	KT_ASSERT(s_has(b, n, "rg done\n"));
	KT_ASSERT_EQ(code, 0);
}

/* ---------------------------------------------------------------- symbolic links (design 7.2) */

#define PSXTEST		"/boot/PSXTEST.ELF"

/* A TessronOS program at path run with the words (the POSIX layer's start-up), its 1 and 2 read into out */
LOCAL INT run_psx( CONST char *path, CONST char *const *words, INT nw, UB *out, INT max, INT *p_code )
{
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=dumb" };
	static CONST UW map[] = { 0, 1, 2 };
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	p[2], in[2], fds[3], n;
	ID	pid;

	*p_code = -9999;
	out[0] = 0;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) return -1;
	if ( fs_pipe(p) < EX_OK || fs_pipe(in) < EX_OK ) {
		Kfree(a);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = in[0];
	fds[1] = p[1];
	fds[2] = p[1];
	sp.argsz = psxarg_make(a, 4096, words, nw, env, 3, map, 3, "/tmp");
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(path, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	if ( pid <= 0 ) {
		fs_close(p[0]);
		tm_printf((UB *)"lx: spawn %s %d\n", path, (INT)pid);
		return (INT)pid;
	}
	n = read_all(p[0], out, max, run_ms);
	fs_close(p[0]);
	if ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) {
		*p_code = ps.exitcd;
	} else {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	tm_printf((UB *)"lx: %s %s %s said [%s] code %d\n", words[0], ( nw > 1 ) ? words[1] : "",
		  ( nw > 2 ) ? words[2] : "", out, *p_code);
	return n;
}

/* A small file of the text s at path */
LOCAL ER put_text( CONST char *path, CONST char *s )
{
	INT	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC), n = s_len(s);

	if ( fd < 0 ) return fd;
	if ( fs_write(fd, s, n) != n ) n = -1;
	fs_close(fd);
	return ( n < 0 ) ? EX_IO : EX_OK;
}

#define KLK	"/tmp/klk"

LOCAL void klk_clean( void )
{
	static CONST char *const gone[] = {
		KLK "/l", KLK "/abs", KLK "/loop1", KLK "/loop2", KLK "/dang", KLK "/dl", KLK "/d/g", KLK "/f"
	};
	INT	i;

	for ( i = 0; i < (INT)( sizeof(gone) / sizeof(gone[0]) ); i++ ) (void)fs_unlink(gone[i]);
	(void)fs_rmdir(KLK "/d");
	(void)fs_rmdir(KLK);
}

/* The file layer's own calls: a link made, read, followed, not followed, in a loop, leading nowhere, taken out */
LOCAL void test_lnk( void )
{
	T_FSTAT		st;
	T_FSXSTAT	x;
	char		b[128];
	INT		fd, n;

	klk_clean();
	KT_ASSERT(fs_mkdir(KLK) >= EX_OK);
	KT_ASSERT(fs_mkdir(KLK "/d") >= EX_OK);
	KT_ASSERT(put_text(KLK "/f", "hello\n") >= EX_OK);
	KT_ASSERT(fs_symlink("f", KLK "/l") >= EX_OK);
	KT_ASSERT_EQ(fs_symlink("f", KLK "/l"), EX_EXIST);		/* the name is taken */
	n = fs_readlink(KLK "/l", b, sizeof(b));
	KT_ASSERT_EQ(n, 1);
	KT_ASSERT(b[0] == 'f');
	knl_memset(&x, 0, sizeof(x));
	KT_ASSERT(fs_lxstat(KLK "/l", &x) >= EX_OK);
	KT_ASSERT_EQ((INT)( x.st.mode & FS_IFMT ), FS_IFLNK);
	KT_ASSERT(fs_stat(KLK "/l", &st) >= EX_OK);
	KT_ASSERT_EQ((INT)( st.mode & FS_IFMT ), FS_IFREG);
	KT_ASSERT_EQ((INT)st.size, 6);
	fd = fs_open(KLK "/l", O_RDONLY);
	KT_ASSERT(fd >= 0);
	n = fs_read(fd, b, sizeof(b));
	fs_close(fd);
	KT_ASSERT_EQ(n, 6);
	KT_ASSERT_EQ(fs_open(KLK "/l", O_RDONLY | FS_O_NOFOLLOW), EX_LOOP);
	KT_ASSERT_EQ(fs_readlink(KLK "/f", b, sizeof(b)), EX_INVAL);	/* not a link */
	/* from the root, and through a link to a box with a name after it */
	KT_ASSERT(fs_symlink(KLK "/f", KLK "/abs") >= EX_OK);
	KT_ASSERT(fs_stat(KLK "/abs", &st) >= EX_OK && st.size == 6);
	KT_ASSERT(fs_symlink("d", KLK "/dl") >= EX_OK);
	KT_ASSERT(put_text(KLK "/dl/g", "g\n") >= EX_OK);
	KT_ASSERT(fs_stat(KLK "/d/g", &st) >= EX_OK && st.size == 2);
	/* a loop: ELOOP; one leading nowhere: ENOENT */
	KT_ASSERT(fs_symlink("loop2", KLK "/loop1") >= EX_OK);
	KT_ASSERT(fs_symlink("loop1", KLK "/loop2") >= EX_OK);
	KT_ASSERT_EQ(fs_open(KLK "/loop1", O_RDONLY), EX_LOOP);
	KT_ASSERT_EQ(fs_stat(KLK "/loop1", &st), EX_LOOP);
	KT_ASSERT(fs_symlink("nothere", KLK "/dang") >= EX_OK);
	KT_ASSERT_EQ(fs_open(KLK "/dang", O_RDONLY), EX_NOENT);
	KT_ASSERT(fs_lxstat(KLK "/dang", &x) >= EX_OK);			/* the link itself is there */
	/* taken out: the link goes, what it led to stays */
	KT_ASSERT(fs_unlink(KLK "/l") >= EX_OK);
	KT_ASSERT_EQ(fs_lxstat(KLK "/l", &x), EX_NOENT);
	KT_ASSERT(fs_stat(KLK "/f", &st) >= EX_OK);
	KT_ASSERT(fs_unlink(KLK "/dl") >= EX_OK);
	KT_ASSERT(fs_stat(KLK "/d/g", &st) >= EX_OK);
	klk_clean();
	KT_ASSERT_EQ(fs_stat(KLK, &st), EX_NOENT);
}

/* The same from a Linux program (BusyBox: ln -s, readlink, ls -l, a loop) */
LOCAL void test_lnk_bb( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"exec 2>&1; B=" BUSYBOX "; $B rm -rf /tmp/blk; $B mkdir /tmp/blk; cd /tmp/blk; echo hi > f;"
		"$B ln -s f l; $B readlink l; $B ls -l l | $B sed 's/.* l -> /l -> /'; $B cat l;"
		"$B ln -s m n; $B ln -s n m; $B cat m || echo loop refused; $B rm l; [ -e f ] && echo kept;"
		"cd /; $B rm -rf /tmp/blk; echo lnk done" };
	static UB b[1024];
	INT	n, code;

	NEED_BUSYBOX();
	n = run_prog(BUSYBOX, w, 4, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "f\nl -> f\nhi\n"));
	KT_ASSERT(s_has(b, n, "loop refused\n"));
	KT_ASSERT(s_has(b, n, "kept\nlnk done\n"));
	KT_ASSERT_EQ(code, 0);
}

/* The same from a TessronOS program through lib/libposix (symlink, readlink, lstat, realpath) */
LOCAL void test_lnk_psx( void )
{
	static CONST char *const w[] = { "psxtest", "links" };
	static UB b[1024];
	T_FSTAT	st;
	INT	n, code;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	n = run_psx(PSXTEST, w, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "links make ok\nlinks readlink [f]\nlinks lstat link\nlinks stat file 6\n"));
	KT_ASSERT(s_has(b, n, "links read [hello\n]\nlinks nofollow ELOOP\nlinks through ok\n"));
	KT_ASSERT(s_has(b, n, "links loop ELOOP\nlinks dangling ENOENT\nlinks notlink EINVAL\n"));
	KT_ASSERT(s_has(b, n, "links realpath /tmp/plk/d/g\nlinks unlink ok\nlinks target kept\n"));
	KT_ASSERT_EQ(code, 0);
}

/* ---------------------------------------------------------------- lxpkg (design 5.10.14) */

/*
 * The command lxpkg built for the tests (/boot/LXPKG.ELF: -m names the
 * mirror), against the copy of Alpine's mirror the host's test server
 * gives (tools/lx/testmirror.sh): alpine as it is, alpine-badidx with
 * an index whose signature does not agree, alpine-badapk with a package
 * that is not the one the index names. No mirror outside is asked.
 */
#define LXPKG		"/boot/LXPKG.ELF"
#define LXM		"http://10.0.2.2:" HOST_HTTP "/alpine"

LOCAL INT lxpkg( CONST char *m, CONST char *c, CONST char *a1, CONST char *a2, UB *b, INT max, INT *p_code )
{
	CONST char	*w[6];
	INT		nw = 0;

	w[nw++] = "lxpkg";
	if ( m != NULL ) {
		w[nw++] = "-m";
		w[nw++] = m;
	}
	w[nw++] = c;
	if ( a1 != NULL ) w[nw++] = a1;
	if ( a2 != NULL ) w[nw++] = a2;
	return run_psx(LXPKG, w, nw, b, max, p_code);
}

/* Whether the file at path holds the text s */
LOCAL BOOL file_has( CONST char *path, CONST char *s )
{
	static UB	f[16384];
	INT		fd = fs_open(path, O_RDONLY), n;

	if ( fd < 0 ) return FALSE;
	n = fs_read(fd, f, sizeof(f) - 1);
	fs_close(fd);
	return ( n > 0 && s_has(f, n, s) );
}

/* What the other tests copy into /lib by hand: lxpkg puts in no file that no package put there */
LOCAL void lib_copies_gone( void )
{
	static CONST char *const gone[] = {
		LDSO, MUSL_LIBC, "/lib/libreadline.so.8", "/lib/libncursesw.so.6", "/lib/libpcre2-8.so.0",
		"/lib/libz.so.1", "/lib/libstdc++.so.6", "/lib/libgcc_s.so.1"
	};
	INT	i;

	for ( i = 0; i < (INT)( sizeof(gone) / sizeof(gone[0]) ); i++ ) (void)fs_unlink(gone[i]);
}

/* 1: lxpkg and the mirror are there and its indexes are taken, 0: one is not there, -1: the indexes refused */
LOCAL INT lxpkg_ready( void )
{
	static UB	b[4096];
	T_FSTAT		st;
	INT		n, code;

	if ( fs_stat(LXPKG, &st) < EX_OK ) return 0;
	n = lxpkg(LXM, "search", "zzz-none", NULL, b, sizeof(b), &code);
	if ( code == 0 ) return 1;
	return s_has(b, n, " answered 404 ") ? 0 : -1;
}

#define NEED_LXPKG()	do { INT r_; NEED_NET(); r_ = lxpkg_ready(); KT_ASSERT(r_ >= 0); \
		if ( r_ == 0 ) KT_SKIP("no " LXPKG " or no test mirror (tools/lx/testmirror.sh)"); } while ( 0 )

/* An index whose signature does not agree, a package not the one the index names: nothing put in */
LOCAL void test_lxpkg_bad( void )
{
	static UB	b[8192];
	T_FSXSTAT	x;
	INT		n, code;

	NEED_LXPKG();
	lib_copies_gone();
	run_ms = 120000;
	n = lxpkg(LXM "-badidx", "add", "git", NULL, b, sizeof(b), &code);
	KT_ASSERT(code != 0);
	KT_ASSERT(s_has(b, n, "is refused"));
	KT_ASSERT_EQ(fs_lxstat("/bin/git", &x), EX_NOENT);
	n = lxpkg(LXM "-badapk", "add", "git", "bash", b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT(code != 0);
	KT_ASSERT(s_has(b, n, "is refused"));
	KT_ASSERT_EQ(fs_lxstat("/bin/git", &x), EX_NOENT);
	KT_ASSERT_EQ(fs_lxstat("/bin/bash", &x), EX_NOENT);
	KT_ASSERT_EQ(fs_lxstat(LDSO, &x), EX_NOENT);
	KT_ASSERT_EQ(fs_lxstat("/lib/apk/db/installed", &x), EX_NOENT);
}

/* git and bash got with what they need, run, listed, and taken out again */
LOCAL void test_lxpkg( void )
{
	static CONST char *const wg[] = { "git", "--version" };
	static CONST char *const wb[] = { "bash", "-c",
		"git init -q /tmp/lpg && cd /tmp/lpg && echo x > a && git add a &&"
		" git -c user.name=t -c user.email=t@example.com commit -q -m m && echo count $(git rev-list --count HEAD)"
		" && echo bash $((6 * 7))" };
	static CONST char *const wt[] = { "tsh", "-c", "git --version; bash -c 'echo from bash'" };
	static UB	b[16384];
	char		t[64];
	T_FSTAT		st;
	T_FSXSTAT	x;
	INT		n, code;

	NEED_LXPKG();
	lib_copies_gone();
	run_ms = 300000;
	n = lxpkg(LXM, "add", "git", "bash", b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT_EQ(code, 0);
	/* the programs in bin, the libraries and the dynamic linker in lib, the record of each */
	KT_ASSERT(fs_stat("/bin/git", &st) >= EX_OK && ( st.mode & 0111 ) != 0);
	KT_ASSERT(fs_stat("/bin/bash", &st) >= EX_OK);
	KT_ASSERT(fs_stat(LDSO, &st) >= EX_OK);
	KT_ASSERT(file_has("/lib/apk/db/installed", "P:git\n"));
	KT_ASSERT(file_has("/lib/apk/db/installed", "P:musl\n"));
	KT_ASSERT(file_has("/lib/apk/db/installed", "R:/usr/bin/git\n"));	/* the path the package names */
	KT_ASSERT(file_has("/etc/apk/world", "git\n"));
	KT_ASSERT(file_has("/etc/apk/world", "bash\n"));
	n = fs_readlink("/usr/bin", t, sizeof(t));
	KT_ASSERT(n == 4 && t[0] == '/' && t[1] == 'b');
	KT_ASSERT(fs_lxstat("/usr/libexec/git-core/git-add", &x) >= EX_OK);
	KT_ASSERT_EQ((INT)( x.st.mode & FS_IFMT ), FS_IFLNK);	/* the package's symbolic links as link objects */
	/* they run */
	run_ms = 60000;
	n = run_prog("/bin/git", wg, 2, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "git version "));
	KT_ASSERT_EQ(code, 0);
	n = run_prog("/bin/bash", wb, 3, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "count 1\nbash 42\n"));
	KT_ASSERT_EQ(code, 0);
	/* from tsh, by the names PATH finds */
	if ( fs_stat("/bin/tsh", &st) >= EX_OK ) {
		n = run_psx("/bin/tsh", wt, 3, b, sizeof(b), &code);
		KT_ASSERT(s_has(b, n, "git version "));
		KT_ASSERT(s_has(b, n, "from bash\n"));
	} else {
		tm_printf((UB *)"lx: no /bin/tsh (make CMDS=1): lxpkg's programs not run from tsh\n");
	}
	run_ms = 5000;
	n = lxpkg(NULL, "list", NULL, NULL, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "git-"));
	KT_ASSERT(s_has(b, n, "musl-"));
	KT_ASSERT(s_has(b, n, " (needed)\n"));
	n = lxpkg(NULL, "info", "git", NULL, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "  /usr/bin/git\n"));
	/* taken out, with what only they needed */
	run_ms = 120000;
	n = lxpkg(NULL, "del", "git", "bash", b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT_EQ(code, 0);
	KT_ASSERT_EQ(fs_lxstat("/bin/git", &x), EX_NOENT);
	KT_ASSERT_EQ(fs_lxstat("/bin/bash", &x), EX_NOENT);
	KT_ASSERT_EQ(fs_lxstat("/usr/libexec/git-core/git-add", &x), EX_NOENT);
	KT_ASSERT_EQ(fs_lxstat(LDSO, &x), EX_NOENT);
	KT_ASSERT(!file_has("/lib/apk/db/installed", "P:"));
	n = lxpkg(NULL, "list", NULL, NULL, b, sizeof(b), &code);
	KT_ASSERT_EQ(n, 0);
}

/*
 * Alpine's python3 got by lxpkg: fcntl.lockf held by one process seen
 * by a forked child and let go, multiprocessing's Value and
 * Lock (a shared mapping of a file of /dev/shm and its semaphores) added
 * to by three processes, and a Pool's map; python3 taken out again
 */
LOCAL void test_py_lock( void )
{
	static CONST char *const w[] = { "python3", "-c",
		"import os,fcntl\n"
		"p='/tmp/lxpyl'\n"
		"f=open(p,'w')\n"
		"fcntl.lockf(f,fcntl.LOCK_EX)\n"
		"for k in (0,1):\n"
		" pid=os.fork()\n"
		" if pid==0:\n"
		"  g=open(p,'w')\n"
		"  try:\n"
		"   fcntl.lockf(g,fcntl.LOCK_EX|fcntl.LOCK_NB);os._exit(0)\n"
		"  except OSError:\n"
		"   os._exit(1)\n"
		" print('lockf',('got','busy')[os.waitstatus_to_exitcode(os.waitpid(pid,0)[1])],flush=True)\n"
		" fcntl.lockf(f,fcntl.LOCK_UN)\n"
		"import multiprocessing as mp\n"
		"def add(v,l):\n"
		" for i in range(100):\n"
		"  with l:\n"
		"   v.value+=1\n"
		"def sq(x):\n"
		" return x*x\n"
		"v=mp.Value('i',0);l=mp.Lock()\n"
		"ps=[mp.Process(target=add,args=(v,l)) for i in range(3)]\n"
		"[x.start() for x in ps];[x.join() for x in ps]\n"
		"print('value',v.value,flush=True)\n"
		"with mp.Pool(2) as po:\n"
		" print('pool',sum(po.map(sq,range(10))),flush=True)\n" };
	static UB	b[16384];
	INT		n, code;

	NEED_LXPKG();
	lib_copies_gone();
	(void)fs_unlink("/tmp/lxpyl");
	run_ms = 900000;
	n = lxpkg(LXM, "add", "python3", NULL, b, sizeof(b), &code);
	KT_ASSERT_EQ(code, 0);
	run_ms = 300000;
	n = run_prog("/bin/python3", w, 3, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "lockf busy\nlockf got\n"));
	KT_ASSERT(s_has(b, n, "value 300\npool 285\n"));
	KT_ASSERT_EQ(code, 0);
	run_ms = 600000;
	n = lxpkg(NULL, "del", "python3", NULL, b, sizeof(b), &code);
	run_ms = 5000;
	KT_ASSERT_EQ(code, 0);
	(void)fs_unlink("/tmp/lxpyl");
}

/* ---------------------------------------------------------------- /etc/passwd and /etc/group (design 8.7.10) */

/*
 * A Linux program run with the credentials crd, given after it started
 * and before it reads the byte the kernel then writes to its standard
 * input, as uid_run gives them: what it wrote into out, its code in
 * *p_code
 */
LOCAL INT cred_run( CONST T_OBCRD *crd, CONST char *prog, CONST char *const *w, INT nw, UB *out, INT max, INT *p_code )
{
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=dumb", "LANG=C.UTF-8" };
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	p[2], in[2], fds[3], n;
	ID	pid;

	*p_code = -9999;
	out[0] = 0;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) return -1;
	if ( fs_pipe(p) < EX_OK ) {
		Kfree(a);
		return -1;
	}
	if ( fs_pipe(in) < EX_OK ) {
		fs_close(p[0]);
		fs_close(p[1]);
		Kfree(a);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = in[0];
	fds[1] = p[1];
	fds[2] = p[1];
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, w, nw, env, 4);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(prog, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	if ( pid > 0 && knl_ob_set_crd(pid, crd) < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
	}
	(void)fs_write(in[1], (CONST UB *)"g\n", 2);
	fs_close(in[1]);
	if ( pid <= 0 ) {
		fs_close(p[0]);
		return -1;
	}
	n = read_all(p[0], out, max, run_ms);
	fs_close(p[0]);
	if ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) {
		*p_code = ps.exitcd;
	} else {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	tm_printf((UB *)"lx: %s %s as a person said [%s] code %d\n", w[0], ( nw > 1 ) ? w[1] : "", out, *p_code);
	return n;
}

/* "<head><n><tail>" into b (max bytes) */
LOCAL CONST char *pw_text( char *b, INT max, CONST char *head, UINT n, CONST char *tail )
{
	char	d[12];
	INT	k = 12, at = 0;

	do { d[--k] = (char)( '0' + n % 10 ); n /= 10; } while ( n != 0 );
	while ( *head != 0 && at < max - 1 ) b[at++] = *head++;
	while ( k < 12 && at < max - 1 ) b[at++] = d[k++];
	while ( *tail != 0 && at < max - 1 ) b[at++] = *tail++;
	b[at] = 0;
	return b;
}

/* The lines of /etc/passwd: how many, -1 when it cannot be read */
LOCAL INT pw_lines( void )
{
	static UB	f[16384];
	INT		fd = fs_open("/etc/passwd", O_RDONLY), n, i, k = 0;

	if ( fd < 0 ) return -1;
	n = fs_read(fd, f, sizeof(f) - 1);
	fs_close(fd);
	for ( i = 0; i < n; i++ ) {
		if ( f[i] == '\n' ) k++;
	}
	return ( n >= 0 ) ? k : -1;
}

/* Waits up to 10 seconds for path to have s (have) or not; whether it came to */
LOCAL BOOL pw_wait( CONST char *path, CONST char *s, BOOL have )
{
	INT	i;

	for ( i = 0; i < 100; i++ ) {
		if ( file_has(path, s) == have ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"lx: %s %s [%s] after 10 s\n", path, have ? "still lacks" : "still has", s);
	return FALSE;
}

/* The bracketed value of the line "<key> [...]" in b, into v (max bytes); whether there is one */
LOCAL BOOL pw_said( CONST UB *b, CONST char *key, char *v, INT max )
{
	CONST UB	*p;
	INT		kl = s_len(key), i, n = 0;

	for ( p = b; *p != 0; p++ ) {
		for ( i = 0; i < kl && p[i] == (UB)key[i]; i++ ) ;
		if ( i < kl || p[kl] != ' ' || p[kl + 1] != '[' ) continue;
		for ( p += kl + 2; *p != 0 && *p != ']' && n < max - 1; p++ ) v[n++] = (char)*p;
		v[n] = 0;
		return (BOOL)( *p == ']' );
	}
	return FALSE;
}

/* The accounts named name a run before left (the test's disk is kept) taken away, with what they own */
LOCAL void pw_drop_named( CONST char *name )
{
	TS_UUID	*list = NULL;
	UB	*un;
	SZ	len = 0;
	ER	er = E_OK;
	INT	n = knl_usres_users(&list), i;

	for ( i = 0; i < n; i++ ) {
		un = knl_ob_name(&list[i], &len, &er);
		if ( un != NULL && s_len((CONST char *)un) == s_len(name) && s_has(un, s_len(name), name) ) {
			(void)knl_ob_user_drop(&list[i]);
			(void)knl_usres_drop(&list[i], TRUE);
		}
		if ( un != NULL ) Kfree(un);
	}
	if ( list != NULL ) Kfree(list);
}

/*
 * Names of read-only files (design 7.2): a person who is not an
 * administrator renames and unlinks their 0444 files from a Linux
 * program where the box may be written, and gets EACCES where it may
 * not (lxtest ronames); the object itself stays read-only to them, so
 * a change of its name or attributes by the BTRON side, which asks the
 * object's own right (xf_rename, om_store_rename), is refused (E_OACV)
 */
LOCAL void test_ronames( void )
{
	static CONST char *const w[] = { "lxtest", "ronames", "/tmp" };
	static UB	b[1024];
	TS_UUID		u, own, k;
	T_OBCRD		*c;
	INT		n, code;

	NEED_PROG();
	pw_drop_named("試験 改名");
	if ( knl_ob_user_make((CONST UB *)"試験 改名", (CONST UB *)"ktest-rn1", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	if ( c == NULL ) return;
	KT_ASSERT_ER(knl_usres_ready(&u, &own), E_OK);
	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-rn1", c), E_OK);
	n = cred_run(c, LXTEST, w, 3, b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "ronames ok\n"));
	KT_ASSERT_EQ(code, 0);
	KT_ASSERT(knl_objfs_obj_of("/tmp/ro_kept", &k) >= EX_OK);
	KT_ASSERT(( knl_ob_permit_on(&k, c) & ( OB_OP_WRITE | OB_OP_ATRWR ) ) == 0);
	(void)fs_unlink("/tmp/ro_kept");
	Kfree(c);
	pw_drop_named("試験 改名");
}

/*
 * getpwuid(getuid()) of a person (design 8.7.10): an account whose name
 * has a space ("試験 花子") made and given its own object; /etc/passwd
 * comes to have its line, the login name with the space made '_', the
 * whole name as the comment, its own object in USERS as HOME. Linux
 * programs run with the person's credentials find the same: lxtest's
 * reading of the files as musl reads them, BusyBox's id and whoami and
 * ~name (musl's getpwuid, getgrgid and getpwnam), and bash's \u of a
 * prompt. The own object renamed, HOME follows; the account taken away,
 * its line goes.
 */
/* /boot is not the person's to run from: the applets run from a copy, named busybox as BusyBox picks the applet by that name */
#define PW_BB	"/tmp/busybox"

LOCAL void test_passwd( void )
{
	static CONST char *const wp[] = { "lxtest", "pw" };
	static CONST char *const wb[] = { "busybox", "sh", "-c", "read x; " PW_BB " id; " PW_BB " whoami; echo ~試験_花子" };
	static CONST char *const wh[] = { "bash", "--norc", "--noprofile", "-c",
					  "read x; PS1='\\u'; echo \"prompt [${PS1@P}]\"; echo tilde ~試験_花子" };
	static UB	b[2048];
	static char	t[256], dir[256], v[256];
	TS_UUID		u, own, at;
	T_OBCRD		*c;
	UINT		uid;
	INT		n, code;
	T_FSTAT		st;

	NEED_PROG();
	pw_drop_named("試験 花子");
	if ( knl_ob_user_make((CONST UB *)"試験 花子", (CONST UB *)"ktest-pw1", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	uid = knl_fs_uid_of(&u);
	if ( c != NULL ) {
		KT_ASSERT_ER(knl_usres_ready(&u, &own), E_OK);
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-pw1", c), E_OK);
		KT_ASSERT(pw_wait("/etc/passwd", pw_text(t, sizeof(t), "\n試験_花子:x:", uid, ":100:試験 花子:/USERS/"), TRUE));

		/* lxtest: the files as musl reads them */
		n = cred_run(c, LXTEST, wp, 2, b, sizeof(b), &code);
		KT_ASSERT_EQ(code, 0);
		KT_ASSERT(s_has(b, n, pw_text(t, sizeof(t), "pw uid ", uid, "\n")));
		KT_ASSERT(s_has(b, n, "pw name [試験_花子]\n"));
		KT_ASSERT(s_has(b, n, "pw gecos [試験 花子]\n"));
		KT_ASSERT(s_has(b, n, "pw group [users]\n"));
		KT_ASSERT(pw_said(b, "pw dir", dir, sizeof(dir)));
		KT_ASSERT(knl_objfs_obj_of(dir, &at) >= EX_OK && ts_uuid_cmp(&at, &own) == 0);
		KT_ASSERT(pw_said(b, "pw shell", v, sizeof(v)) && ( s_has((CONST UB *)v, s_len(v), "/bin/bash")
							       || s_has((CONST UB *)v, s_len(v), "/bin/sh") ));

		/* BusyBox, static with musl */
		if ( fs_stat(BUSYBOX, &st) >= EX_OK ) {
			KT_ASSERT(copy_file(BUSYBOX, PW_BB) >= EX_OK);
			KT_ASSERT(fs_chmod(PW_BB, 0755) >= EX_OK);
			n = cred_run(c, BUSYBOX, wb, 4, b, sizeof(b), &code);
			(void)fs_unlink(PW_BB);
			KT_ASSERT_EQ(code, 0);
			KT_ASSERT(s_has(b, n, pw_text(t, sizeof(t), "uid=", uid, "(試験_花子) gid=100(users)")));
			KT_ASSERT(s_has(b, n, "\n試験_花子\n"));
			KT_ASSERT(s_has(b, n, dir));
		} else {
			tm_printf((UB *)"lx: no " BUSYBOX ": musl's getpwuid not run\n");
		}

		/* bash: \u of a prompt, ~name */
		if ( bash_ready() ) {
			n = cred_run(c, BASH, wh, 5, b, sizeof(b), &code);
			KT_ASSERT_EQ(code, 0);
			KT_ASSERT(s_has(b, n, "prompt [試験_花子]\n"));
			KT_ASSERT(s_has(b, n, "tilde /USERS/"));
			KT_ASSERT(s_has(b, n, dir));
		} else {
			tm_printf((UB *)"lx: no " BASH " or its libraries: bash's \\u not run\n");
		}

		/* the own object renamed: HOME follows */
		KT_ASSERT_ER(om_store_rename(&own, (CONST UB *)"試験の家"), E_OK);
		KT_ASSERT(pw_wait("/etc/passwd", ":/USERS/試験の家:", TRUE));
	}
	if ( c != NULL ) Kfree(c);
	KT_ASSERT_ER(knl_ob_user_drop(&u), E_OK);
	(void)knl_usres_drop(&u, TRUE);
	KT_ASSERT(pw_wait("/etc/passwd", pw_text(t, sizeof(t), ":x:", uid, ":"), FALSE));
}

/*
 * A second person made: /etc/passwd has one line more, theirs, and the
 * users' line of /etc/group lists them; taken away, both are as before
 */
LOCAL void test_passwd_add( void )
{
	static char	t[128];
	TS_UUID		u;
	UINT		uid;
	INT		n0, i;

	for ( i = 0; i < 100 && pw_lines() < 0; i++ ) tk_dly_tsk(100);
	pw_drop_named("ktpw2");
	tk_dly_tsk(500);				/* the files written without it, when it was there */
	n0 = pw_lines();
	KT_ASSERT(n0 >= 3);				/* root, admin, user */
	KT_ASSERT(file_has("/etc/passwd", "root:x:0:0:"));
	KT_ASSERT(file_has("/etc/group", "wheel:x:0:"));
	KT_ASSERT(file_has("/etc/group", "users:x:100:"));
	if ( knl_ob_user_make((CONST UB *)"ktpw2", (CONST UB *)"ktest-pw2", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	uid = knl_fs_uid_of(&u);
	KT_ASSERT(pw_wait("/etc/passwd", pw_text(t, sizeof(t), "\nktpw2:x:", uid, ":100:ktpw2:/:"), TRUE));
	KT_ASSERT_EQ(pw_lines(), n0 + 1);
	KT_ASSERT(pw_wait("/etc/group", "ktpw2", TRUE));
	KT_ASSERT_ER(knl_ob_user_drop(&u), E_OK);
	(void)knl_usres_drop(&u, TRUE);
	KT_ASSERT(pw_wait("/etc/passwd", "\nktpw2:", FALSE));
	KT_ASSERT_EQ(pw_lines(), n0);
	KT_ASSERT(!file_has("/etc/group", "ktpw2"));
}

/* ---------------------------------------------------------------- everyday commands (design 5.10.15) */

#define CMDSH		"/tmp/lxcmd.sh"

/* What a script said, a line at a time on the console */
LOCAL void say_lines( CONST UB *b, INT n )
{
	static char	l[512];
	INT		i, k = 0;

	for ( i = 0; i <= n; i++ ) {
		if ( i == n || b[i] == '\n' || k == (INT)sizeof(l) - 1 ) {
			l[k] = 0;
			if ( i < n || k > 0 ) tm_printf((UB *)"LXCMD| %s\n", l);
			k = 0;
			continue;
		}
		l[k++] = (char)b[i];
	}
}

LOCAL CONST char cmd_survey[] =
	"exec 2>&1\n"
	"BB=" BUSYBOX "\n"
	"$BB rm -rf /tmp/bb; $BB mkdir -p /tmp/bb; $BB cp $BB /tmp/bb/busybox\n"
	"$BB mkdir -p /tmp/bb/xl; $BB ln -s /boot/busybox.static /tmp/bb/xl/echo; $BB stat -L -c '%s' /tmp/bb/xl/echo; /tmp/bb/xl/echo cross-mount link runs\n"
	"for a in ps top pgrep pkill kill killall pidof nice renice timeout nohup free uptime uname df du mount"
	" id whoami groups hostname date env printenv who w dmesg nproc stty tty ls stat find xargs cp mv ln"
	" chmod chown touch tar gzip gunzip zcat sort wc head tail diff cmp md5sum sha256sum which realpath readlink"
	" mktemp install ip ifconfig netstat ping wget nslookup less vi sleep cat echo rm mkdir grep sed awk"
	" tr cut seq basename dirname getconf iostat mpstat pstree fuser lsof pmap watch"
	" sysctl logname users last uniq sh; do $BB ln -s /tmp/bb/busybox /tmp/bb/$a; done\n"
	"PATH=/tmp/bb:/bin; export PATH\n"
	"t() { echo \"@@ $*\"; \"$@\"; echo \"@@= $?\"; }\n"
	"$BB sleep 60 </dev/null >/dev/null 2>&1 &\n"
	"SP=$!\n"
	"echo \"sleep $SP sh $$\"\n"
	"t ps\n"
	"t ps aux\n"
	"t ps -ef\n"
	"t ps -o pid,ppid,pgid,user,group,stat,rss,vsz,etime,time,nice,tty,comm,args\n"
	"t top -b -n 1\n"
	"t ls -l /proc/$SP/ /proc/$SP/fd\n"
	"t cat /proc/$$/environ\n"
	"t pgrep sleep\n"
	"t pgrep -l sleep\n"
	"t pidof sleep\n"
	"t pstree\n"
	"t pmap $SP\n"
	"t kill -0 $SP\n"
	"t nice\n"
	"t nice -n 5 cat /proc/self/stat\n"
	"t renice -n 3 -p $SP\n"
	"t cat /proc/$SP/stat\n"
	"t cat /proc/$SP/status\n"
	"t cat /proc/$SP/statm\n"
	"t cat /proc/$SP/comm\n"
	"t cat /proc/$SP/cmdline\n"
	"t ls -l /proc/$SP/\n"
	"t timeout 1 sleep 5\n"
	"t nohup echo hi\n"
	"t cat nohup.out\n"
	"t killall -0 sleep\n"
	"t pkill -0 sleep\n"
	"t kill $SP\n"
	"wait $SP; echo \"wait $?\"\n"
	"t sh -c 'sleep 3 & jobs; kill %1; wait; echo done'\n"
	"t sh -c 'sleep 3 & kill %1; wait; echo done'\n"
	"t ps -o pid,ppid,pgid,stat,etime,args\n"
	"t free\n"
	"t uptime\n"
	"t uname -a\n"
	"t df\n"
	"t df -h /tmp\n"
	"t du -s /tmp/bb\n"
	"t mount\n"
	"t id\n"
	"t whoami\n"
	"t groups\n"
	"t logname\n"
	"t hostname\n"
	"t date\n"
	"t date -R\n"
	"t env\n"
	"t printenv PATH\n"
	"t who\n"
	"t w\n"
	"t users\n"
	"t dmesg\n"
	"t nproc\n"
	"t getconf _NPROCESSORS_ONLN\n"
	"t stty -a\n"
	"t tty\n"
	"t iostat\n"
	"t mpstat\n"
	"t sysctl vm.overcommit_memory\n"
	"t ls /proc\n"
	"t ls -l /proc/self/\n"
	"t cat /proc/meminfo\n"
	"t cat /proc/uptime\n"
	"t cat /proc/loadavg\n"
	"t cat /proc/stat\n"
	"t cat /proc/version\n"
	"t cat /proc/cpuinfo\n"
	"t cat /proc/mounts\n"
	"t cat /proc/self/mounts\n"
	"t cat /proc/filesystems\n"
	"t cat /proc/self/comm\n"
	"t cat /proc/self/environ\n"
	"t readlink /proc/self/cwd\n"
	"t readlink /proc/self/exe\n"
	"t ls -l /proc/self/fd\n"
	"t cat /proc/self/maps\n"
	"t cat /proc/self/statm\n"
	"t cat /proc/net/dev\n"
	"t cat /proc/net/route\n"
	"t cat /proc/net/tcp\n"
	"t cat /proc/net/unix\n"
	"t cat /proc/sys/kernel/hostname\n"
	"t cat /proc/sys/kernel/osrelease\n"
	"t cat /proc/partitions\n"
	"t cat /proc/diskstats\n"
	"cd /tmp; rm -rf w; mkdir w; cd w\n"
	"t touch -d '2020-01-02 03:04:05' a\n"
	"echo hello > b; echo world > b2\n"
	"t chmod 640 b\n"
	"t chown 0:0 b\n"
	"t ln -s b c\n"
	"t ls -la\n"
	"t ls -li\n"
	"t ls -ln\n"
	"t ls -l --full-time a\n"
	"t stat a\n"
	"t stat -c '%a %U %G %s %Y %N' b c\n"
	"t stat -f .\n"
	"t readlink -f c\n"
	"t realpath c\n"
	"t cp -a b d\n"
	"t ls -l --full-time b d\n"
	"t mv d e\n"
	"t find . -type f\n"
	"t find . -type l\n"
	"t find . -mtime +1\n"
	"t find . -newer a\n"
	"t find . -perm 640\n"
	"t find . -name b -exec cat {} ';'\n"
	"t find . -name 'b*' -print0\n"
	"echo a b c | t xargs -n 1 echo X\n"
	"t tar cvf x.tar a b c\n"
	"t tar tvf x.tar\n"
	"mkdir u\n"
	"t tar xpf x.tar -C u\n"
	"t ls -l --full-time u\n"
	"t tar czf x.tgz a b\n"
	"t tar tzvf x.tgz\n"
	"t gzip -k b2\n"
	"t gzip -l b2.gz\n"
	"t zcat b2.gz\n"
	"printf '3\\n1\\n2\\n' > n\n"
	"t sort n\n"
	"t sort -rn n\n"
	"t wc n b\n"
	"t head -n 2 n\n"
	"t tail -n 1 n\n"
	"(sleep 1; echo more >> n) &\n"
	"t timeout 3 tail -f n\n"
	"t diff -u n b\n"
	"t cmp n b\n"
	"t md5sum b\n"
	"t sha256sum b\n"
	"t which sh ls\n"
	"t mktemp\n"
	"t mktemp -d\n"
	"t install -m 755 b inst\n"
	"t install -d -m 700 idir\n"
	"t ls -ld inst idir\n"
	"t fuser .\n"
	"t lsof\n"
	"t du -a .\n"
	"t df .\n"
	"t ip addr\n"
	"t ip route\n"
	"t ip link\n"
	"t ifconfig\n"
	"t ifconfig -a\n"
	"t netstat -an\n"
	"t netstat -rn\n"
	"t netstat -tln\n"
	"t ping -c 1 -W 3 10.0.2.2\n"
	"t wget -q -O - http://10.0.2.2:2180/hello\n"
	"t nslookup localhost\n"
	"t cat /etc/resolv.conf /etc/hosts /etc/hostname\n"
	"t sh -c 'cat <<EOF\nhere $((1+2))\nEOF'\n"
	"t sh -c '(cd /; pwd); pwd; x=$(echo sub); echo $x'\n"
	"t sh -c 'echo $PPID $$'\n"
	"G=/boot/git; cd /tmp; rm -rf gr; mkdir gr; cd gr\n"
	"t $G init -q\n"
	"echo one > f; t $G add f\n"
	"t $G -c user.name=t -c user.email=t@example.com commit -q -m first\n"
	"echo two >> f; t $G status\n"
	"t $G diff\n"
	"t $G log\n"
	"t $G commit -a -q -m second -c user.name=t\n"
	"t $G -c user.name=t -c user.email=t@example.com commit -a -q -m second\n"
	"t $G log --oneline\n"
	"echo @@ end\n";

/* Each command of the survey run under BusyBox's sh, what it said on the console */
LOCAL void test_cmd_survey( void )
{
	static CONST char *const w[] = { "busybox", "sh", CMDSH };
	static UB	b[131072];
	INT		n, code;

	NEED_BUSYBOX();
#ifdef KT_NET_USER
	(void)net_user();
#endif
	if ( ldso_ready() ) {
		(void)copy_file(LDSO_BOOT, MUSL_LIBC);
		(void)copy_file("/boot/libpcre2-8.so.0", "/lib/libpcre2-8.so.0");
		(void)copy_file("/boot/libz.so.1", "/lib/libz.so.1");
	}
	KT_ASSERT(put_text(CMDSH, cmd_survey) >= EX_OK);
	run_ms = 60000;
	run_quiet = TRUE;
	n = run_prog(BUSYBOX, w, 3, b, sizeof(b), &code);
	run_quiet = FALSE;
	run_ms = 5000;
	say_lines(b, n);
	tm_printf((UB *)"LXCMD code %d bytes %d\n", code, n);
}

/* The commands that want a terminal, each on a pty of its own with what is typed */
LOCAL void test_cmd_tty( void )
{
	static CONST char *const w1[] = { "busybox", "sh", "-c", "stty -a; tty; ps -o pid,tty,comm; echo end" };
	static CONST char *const w2[] = { "busybox", "vi", "/tmp/vi.txt" };
	static CONST char *const w3[] = { "busybox", "less", CMDSH };
	static CONST char *const w4[] = { "busybox", "top", "-n", "1" };
	static CONST char *const w5[] = { "busybox", "sh", "-i" };
	static UB	b[16384];
	INT		n, code;

	NEED_TTY();
	n = run_tty(w1, 4, NULL, b, sizeof(b), &code);
	n = run_tty(w2, 3, "ihello\033:wq\r", b, sizeof(b), &code);
	n = run_tty(w3, 3, "q", b, sizeof(b), &code);
	n = run_tty(w4, 4, NULL, b, sizeof(b), &code);
	n = run_tty(w5, 3, "busybox sleep 5 &\rjobs\rkill %1\rjobs\rbusybox sleep 3\r\032bg\rjobs\rfg\rexit\r", b, sizeof(b), &code);
	(void)n;
}

/* ---------------------------------------------------------------- what the everyday commands read (design 5.10.15) */

#define B	"/boot/busybox.static"

/* A script run by BusyBox's sh: each of said[] in what it said, its code 0 */
LOCAL void sh_says( CONST char *script, CONST char *const *said, INT ns )
{
	static CONST char *const w[] = { "busybox", "sh", CMDSH };
	static UB	b[8192];
	INT		n, code, i;

	NEED_BUSYBOX();
	KT_ASSERT(put_text(CMDSH, script) >= EX_OK);
	run_ms = 60000;
	n = run_prog(BUSYBOX, w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	for ( i = 0; i < ns; i++ ) {
		KT_ASSERT(s_has(b, n, said[i]));
	}
	KT_ASSERT(!s_has(b, n, "BAD"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * /proc/<pid>/ of another process as ps, pgrep and top read it: the
 * words it was started with, its name, environment and box, its state,
 * group and session, when it started and what of it is in memory
 */
LOCAL void test_ps_proc( void )
{
	static CONST char sc[] =
		"export XV=seven\n"
		"cd /tmp\n"
		B " sleep 30 &\n"
		"SP=$!\n"
		B " usleep 300000\n"
		"echo \"cmd [$(" B " tr '\\0' ' ' < /proc/$SP/cmdline)]\"\n"
		"echo \"comm [$(" B " cat /proc/$SP/comm)]\"\n"
		B " tr '\\0' '\\n' < /proc/$SP/environ | " B " grep '^XV='\n"
		"echo \"cwd [$(" B " readlink /proc/$SP/cwd)]\"\n"
		"set -- $(" B " cat /proc/$SP/stat)\n"
		"echo \"state $3\"\n"
		"[ \"$4\" = \"$$\" ] && echo ppid ok || echo BAD ppid $4\n"
		"[ \"$5\" -gt 0 ] && [ \"$6\" -gt 0 ] && echo ids ok || echo BAD ids $5 $6\n"
		"[ \"${22}\" -gt 0 ] && echo start ok || echo BAD start ${22}\n"
		"[ \"${24}\" -gt 0 ] && [ \"$((${24} * 4096))\" -lt \"${23}\" ] && echo rss ok || echo BAD rss ${23} ${24}\n"
		B " ps | " B " grep -q \"" B " sleep 30\" && echo ps ok\n"
		"[ \"$(" B " pgrep -f 'sleep 30')\" = \"$SP\" ] && echo pgrep ok\n"
		"kill $SP\n";
	static CONST char *const said[] = {
		"cmd [" B " sleep 30 ]", "comm [busybox.static]", "XV=seven\n", "cwd [/tmp]",
		"state S\n", "ppid ok", "ids ok", "start ok", "rss ok", "ps ok", "pgrep ok"
	};

	sh_says(sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
}

/*
 * A process's fd box seen by another process, as Linux's /proc/<pid>/fd:
 * every descriptor listed by its number, each a link whose readlink says
 * what the process's own readlink of /proc/self/fd/N says, stat and open
 * through it reaching the file (one of another volume by its path), a
 * pipe's a FIFO; the working directory a link too, on any volume
 */
LOCAL void test_fd_box( void )
{
	static CONST char sc[] =
		"exec 9< " B "\n"
		"cd /tmp\n"
		"L=\" $(" B " ls /proc/$$/fd | " B " tr '\\n' ' ')\"\n"
		"echo \"list [$L]\"\n"
		"for f in 0 1 2 9 10; do case \"$L\" in *\" $f \"*) ;; *) echo BAD missing $f;; esac; done\n"
		"for f in $L; do [ -n \"$(" B " readlink /proc/$$/fd/$f)\" ] || echo BAD empty $f; done\n"
		"o=$(" B " readlink /proc/$$/fd/9); s=$(" B " readlink /proc/self/fd/9)\n"
		"[ \"$o\" = \"$s\" ] && [ \"$o\" = " B " ] && echo fd9 ok || echo BAD fd9 \"$o\" \"$s\"\n"
		"o=$(" B " readlink /proc/$$/fd/0); s=$(" B " readlink /proc/self/fd/0)\n"
		"case \"$o\" in \"pipe:[\"*) [ \"$o\" = \"$s\" ] && echo fd0 ok || echo BAD fd0 \"$o\" \"$s\";; *) echo BAD fd0 \"$o\" \"$s\";; esac\n"
		"o=$(" B " readlink /proc/$$/cwd); s=$(" B " readlink /proc/self/cwd)\n"
		"[ \"$o\" = \"$s\" ] && [ \"$o\" = /tmp ] && echo cwd ok || echo BAD cwd \"$o\" \"$s\"\n"
		"cd /boot; [ \"$(" B " readlink /proc/$$/cwd)\" = /boot ] && echo bootcwd ok; cd /tmp\n"
		"[ \"$(" B " stat -c %F /proc/$$/fd/9)\" = \"symbolic link\" ] && echo lnk ok\n"
		"[ \"$(" B " stat -L -c %F /proc/$$/fd/0)\" = fifo ] && echo fifo ok\n"
		"[ \"$(" B " wc -c < /proc/$$/fd/9)\" = \"$(" B " stat -c %s " B ")\" ] && echo open ok\n"
		B " ls -l /proc/$$/fd | " B " grep -q \" 9 -> " B "\" && echo ls ok\n"
		"echo listed\n";
	static CONST char *const said[] = {
		"fd9 ok", "fd0 ok", "cwd ok", "bootcwd ok", "lnk ok", "fifo ok", "open ok", "ls ok", "listed"
	};

	sh_says(sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
}

/* A program that closes what /proc/self/fd lists leaves nothing open (lxtest fdclose) */
LOCAL void test_fdclose( void )
{
	NEED_PROG();
	lx_says("fdclose", "fdclose ok ");
}

/* free and uptime from sysinfo: the memory of the page frames, as /proc/meminfo says */
LOCAL void test_free( void )
{
	static CONST char sc[] =
		"set -- $(" B " free | " B " grep Mem:)\n"
		"M=$(" B " awk '/MemTotal/{print $2}' /proc/meminfo)\n"
		"[ \"$2\" = \"$M\" ] && [ \"$2\" -gt 0 ] && echo total ok || echo BAD total $2 $M\n"
		"[ \"$4\" -gt 0 ] && [ \"$4\" -le \"$2\" ] && echo free ok || echo BAD free $4\n"
		B " uptime | " B " grep -q 'load average' && echo uptime ok\n";
	static CONST char *const said[] = { "total ok", "free ok", "uptime ok" };

	sh_says(sc, said, 3);
}

/* /proc/mounts as df and mount read it */
LOCAL void test_mounts( void )
{
	static CONST char sc[] =
		B " grep -q ' / objfs ' /proc/mounts && echo root ok\n"
		B " grep -q ' /boot vfat ' /proc/mounts && echo boot ok\n"
		B " mount | " B " grep -q ' on /boot type vfat' && echo mount ok\n"
		B " df /boot | " B " grep -q ' /boot$' && echo df ok\n"
		"[ \"$(" B " cat /proc/self/mounts)\" = \"$(" B " cat /proc/mounts)\" ] && echo self ok\n";
	static CONST char *const said[] = { "root ok", "boot ok", "mount ok", "df ok", "self ok" };

	sh_says(sc, said, 5);
}

/* getdents with "." and ".." first, as ls -a shows them, and again after a rewind */
LOCAL void test_dots( void )
{
	static CONST char sc[] =
		"cd /tmp; " B " rm -rf dots; " B " mkdir dots; echo x > dots/f\n"
		"echo \"[$(" B " ls -a dots | " B " tr '\\n' ' ')]\"\n"
		"echo \"[$(" B " ls -a /boot | " B " head -2 | " B " tr '\\n' ' ')]\"\n"
		"set -- $(" B " ls -id dots/..); A=$1; set -- $(" B " ls -id /tmp)\n"
		"[ \"$A\" = \"$1\" ] && echo up ok || echo BAD up $A $1\n"
		B " find dots | " B " sort | " B " tr '\\n' ' '; echo\n"
		B " rm -rf dots\n";
	static CONST char *const said[] = { "[. .. f ]", "[. .. ]", "up ok", "dots dots/f \n" };

	sh_says(sc, said, 4);
}

/* timeout: its vfork'd child forks again (bb_daemonize) */
LOCAL void test_timeout( void )
{
	static CONST char sc[] =
		B " timeout 5 " B " echo tmo ok\n"
		B " timeout 1 " B " sleep 5; R=$?\n"
		"[ \"$R\" -ne 0 ] && echo killed ok || echo BAD rc $R\n";
	static CONST char *const said[] = { "tmo ok\n", "killed ok" };

	sh_says(sc, said, 2);
}

/*
 * Links onto another mount: an absolute target, ".." above the root,
 * a box on the way, a file made through one, and the links counted
 * over the whole lookup (ELOOP past 40)
 */
LOCAL void test_xlink_sh( void )
{
	static CONST char sc[] =
		"L=\"" B " ln -s\"\n"
		"cd /tmp; " B " rm -rf xl; " B " mkdir xl xl/a xl/r xl/d40 xl/d41; cd xl\n"
		"$L " B " a/echo; a/echo abs ok\n"
		"$L ../../../../boot/busybox.static r/echo; r/echo rel ok\n"
		"$L /boot bt; " B " ls bt/busybox.static && echo box ok\n"
		"[ \"$(" B " stat -L -c %s a/echo)\" = \"$(" B " stat -c %s " B ")\" ] && echo size ok\n"
		"[ \"$(" B " readlink a/echo)\" = " B " ] && echo readlink ok\n"
		"[ \"$(" B " readlink -f r/echo)\" = " B " ] && echo canon ok\n"
		"echo made > bt/xlnew.txt; [ \"$(" B " cat /boot/xlnew.txt)\" = made ] && echo create ok; " B " rm -f /boot/xlnew.txt\n"
		"$L /boot/xlnew.txt nw; (echo BAD made > nw) 2>/dev/null || echo dangling ok\n"
		"[ -e /boot/xlnew.txt ] && echo BAD dangling made\n"
		"i=0; $L " B " c0\n"
		"while [ $i -lt 39 ]; do j=$((i + 1)); $L c$i c$j; i=$j; done\n"
		"$L ../c38 d40/echo; $L ../c39 d41/echo\n"
		"d40/echo hops40 ok\n"
		"d41/echo BAD hops41 2>/dev/null || echo loop ok\n"
		"cd /tmp; " B " rm -rf xl\n";
	static CONST char *const said[] = {
		"abs ok\n", "rel ok\n", "box ok", "size ok", "readlink ok", "canon ok", "create ok", "dangling ok",
		"hops40 ok", "loop ok"
	};

	sh_says(sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
}

/*
 * The same links from the kernel's calls, and EX_XLINK kept inside the
 * file layer: objfs's own lookups, rename and link, readlink and lstat
 * of the link itself, a path on another file system
 */
#define XLK	"/tmp/xlk"

LOCAL void test_xlink_fs( void )
{
	T_FSTAT		st, sb;
	T_FSXSTAT	x;
	T_FSSTAT	vs;
	TS_UUID		u;
	char		p[FS_PATH_MAX];
	INT		fd;

	NEED_BUSYBOX();
	(void)fs_unlink(XLK "/f");
	(void)fs_unlink(XLK "/bt");
	(void)fs_unlink(XLK "/up");
	(void)fs_unlink(XLK "/hi");
	(void)fs_unlink(XLK "/dn");
	(void)fs_unlink("/boot/xlknew.txt");
	(void)fs_rmdir(XLK);
	KT_ASSERT(fs_mkdir(XLK) >= EX_OK);
	KT_ASSERT(fs_symlink(BUSYBOX, XLK "/f") >= EX_OK);
	KT_ASSERT(fs_symlink("/boot", XLK "/bt") >= EX_OK);
	KT_ASSERT(fs_symlink("../../boot", XLK "/up") >= EX_OK);
	KT_ASSERT(fs_symlink("../../../../boot", XLK "/hi") >= EX_OK);
	KT_ASSERT(fs_symlink("/boot/xlknew.txt", XLK "/dn") >= EX_OK);

	KT_ASSERT(fs_stat(BUSYBOX, &sb) >= EX_OK);
	KT_ASSERT(fs_stat(XLK "/f", &st) >= EX_OK);
	KT_ASSERT_EQ(st.size, sb.size);
	KT_ASSERT(fs_stat(XLK "/up/busybox.static", &st) >= EX_OK);
	KT_ASSERT_EQ(st.size, sb.size);
	KT_ASSERT(fs_stat(XLK "/hi/busybox.static", &st) >= EX_OK);
	KT_ASSERT_EQ(st.size, sb.size);
	KT_ASSERT(fs_xstat(XLK "/bt/busybox.static", &x) >= EX_OK);
	KT_ASSERT_EQ(x.st.size, sb.size);
	fd = fs_open(XLK "/bt/busybox.static", O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		KT_ASSERT(fs_fdpath(fd, p, (INT)sizeof(p)) >= EX_OK);
		KT_ASSERT(s_has((UB *)p, s_len(p), BUSYBOX));
		fs_close(fd);
	}
	KT_ASSERT_ER(fs_lxstat(XLK "/f", &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & FS_IFMT, FS_IFLNK);
	KT_ASSERT(fs_readlink(XLK "/f", p, (INT)sizeof(p)) > 0);
	KT_ASSERT_ER(fs_readlink(XLK "/bt/busybox.static", p, (INT)sizeof(p)), EX_INVAL);
	KT_ASSERT_ER(fs_stat(XLK "/bt/nothere", &st), EX_NOENT);
	KT_ASSERT_ER(fs_open(XLK "/dn", O_WRONLY | O_CREAT), EX_NOENT);	/* not made where a dangling link leads */
	fd = fs_open(XLK "/bt/xlknew.txt", O_WRONLY | O_CREAT);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) fs_close(fd);
	KT_ASSERT(fs_unlink("/boot/xlknew.txt") >= EX_OK);

	/* never EX_XLINK out of the layer */
	KT_ASSERT_ER(knl_objfs_lookup(XLK "/f", &u), EX_NOENT);
	KT_ASSERT_ER(knl_objfs_obj_of(XLK "/bt/busybox.static", &u), EX_NOENT);
	KT_ASSERT(fs_rename(XLK "/bt/nothere", XLK "/bt/n2") != EX_XLINK);
	KT_ASSERT(fs_link(XLK "/bt/busybox.static", XLK "/bt/n3") != EX_XLINK);
	KT_ASSERT(fs_statvfs(XLK "/bt", &vs) != EX_XLINK);

	KT_ASSERT(fs_unlink(XLK "/f") >= EX_OK);
	KT_ASSERT(fs_unlink(XLK "/bt") >= EX_OK);
	KT_ASSERT(fs_unlink(XLK "/up") >= EX_OK);
	KT_ASSERT(fs_unlink(XLK "/hi") >= EX_OK);
	KT_ASSERT(fs_unlink(XLK "/dn") >= EX_OK);
	KT_ASSERT(fs_rmdir(XLK) >= EX_OK);
}

/* ---------------------------------------------------------------- nice, dmesg, the zone, the names, /proc (design 5.10.15) */

IMPORT PRI knl_prc_nice_pri( INT nice );		/* sysman/proc.c */
IMPORT INT knl_prc_pri_nice( PRI pri );
IMPORT ER  knl_prc_nice( ID pid, INT *p_nice, PRI *p_base );
IMPORT ER  knl_prc_set_nice( ID pid, INT nice );
IMPORT INT knl_dt_posix_tz( char *buf, INT max );	/* sysman/datetime.c */
IMPORT ER  dt_getsystz( INT *p_minutes );

/* busybox started with the words, not waited for (its 0, 1 and 2 a pipe nobody writes): its number */
LOCAL ID spawn_bg( CONST char *const *w, INT nw )
{
	static CONST char *const env[] = { "PATH=/bin", "HOME=/", "TERM=dumb" };
	UB	*a = (UB *)Kmalloc(4096);
	T_SPAWN	sp;
	INT	in[2], fds[3];
	ID	pid;

	if ( a == NULL ) return E_NOMEM;
	if ( fs_pipe(in) < EX_OK ) {
		Kfree(a);
		return E_NOMEM;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = fds[1] = fds[2] = in[0];
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 4096, w, nw, env, 3);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(BUSYBOX, &sp);
	Kfree(a);
	fs_close(in[0]);
	fs_close(in[1]);
	return pid;
}

LOCAL void bg_end( ID pid )
{
	T_PSTS	ps;

	if ( pid <= 0 ) return;
	(void)ts_ter_prc(pid, TS_ABORT_TERM);
	(void)ts_wai_prc(pid, &ps, 5000);
}

/*
 * The nice value and the priority: the table's ends and its middle, a
 * value back from its priority, and a process given a value whose main
 * task follows it, the real-time band never reached
 */
LOCAL void test_nice_pri( void )
{
	static CONST char *const w[] = { "busybox", "sleep", "20" };
	T_RPRC	rp;
	T_RTSK	rt;
	INT	nice, i;
	PRI	base;
	ID	pid;

	KT_ASSERT_EQ(knl_prc_nice_pri(-20), 16);
	KT_ASSERT_EQ(knl_prc_nice_pri(-16), 16);
	KT_ASSERT_EQ(knl_prc_nice_pri(-15), 17);
	KT_ASSERT_EQ(knl_prc_nice_pri(-1), 19);
	KT_ASSERT_EQ(knl_prc_nice_pri(0), CNF_PRC_PRI);
	KT_ASSERT_EQ(knl_prc_nice_pri(1), 21);
	KT_ASSERT_EQ(knl_prc_nice_pri(10), 27);
	KT_ASSERT_EQ(knl_prc_nice_pri(19), CNF_MAX_TSKPRI);
	for ( i = -20; i <= 19; i++ ) {
		KT_ASSERT(knl_prc_nice_pri(i) > CNF_RT_PRI_LAST);
		KT_ASSERT_EQ(knl_prc_nice_pri(knl_prc_pri_nice(knl_prc_nice_pri(i))), knl_prc_nice_pri(i));
	}
	NEED_BUSYBOX();
	pid = spawn_bg(w, 3);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(knl_prc_nice(pid, &nice, &base), E_OK);
	KT_ASSERT_EQ(nice, 0);
	KT_ASSERT_EQ(base, CNF_PRC_PRI);
	KT_ASSERT_ER(knl_prc_set_nice(pid, 10), E_OK);
	KT_ASSERT(ts_ref_prc(pid, &rp) >= E_OK && tk_ref_tsk(rp.maintsk, &rt) >= E_OK);
	KT_ASSERT_EQ(rt.tskbpri, 27);
	KT_ASSERT_ER(knl_prc_set_nice(pid, -20), E_OK);
	KT_ASSERT(tk_ref_tsk(rp.maintsk, &rt) >= E_OK);
	KT_ASSERT_EQ(rt.tskbpri, 16);
	KT_ASSERT_ER(knl_prc_nice(pid, &nice, &base), E_OK);
	KT_ASSERT_EQ(nice, -20);
	KT_ASSERT_EQ(base, 16);
	bg_end(pid);
}

/* nice and renice as an administrator runs them: up and down, as stat and ps show it */
LOCAL void test_nice( void )
{
	static CONST char sc[] =
		"[ \"$(" B " nice)\" = 0 ] && echo n0 ok || echo BAD n0 $(" B " nice)\n"
		"[ \"$(" B " nice -n 5 " B " nice)\" = 5 ] && echo n5 ok || echo BAD n5\n"
		B " sleep 30 &\n"
		"SP=$!\n"
		B " renice -n 3 -p $SP >/dev/null\n"
		"set -- $(" B " cat /proc/$SP/stat)\n"
		"[ \"${19}\" = 3 ] && [ \"${18}\" = 23 ] && echo up ok || echo BAD up ${18} ${19}\n"
		B " renice -n -5 -p $SP >/dev/null\n"
		"set -- $(" B " cat /proc/$SP/stat)\n"
		"[ \"${19}\" = -2 ] && [ \"${18}\" = 18 ] && echo down ok || echo BAD down ${18} ${19}\n"
		B " ps -o pid,nice | " B " awk -v p=$SP '$1==p{print \"psnice\", $2}'\n"
		"kill $SP\n";
	static CONST char *const said[] = { "n0 ok", "n5 ok", "up ok", "down ok", "psnice -2\n" };

	sh_says(sc, said, 5);
}

/*
 * What an ordinary user may do (lxtest prio with a user's credentials):
 * its own nice raised but not lowered again (EACCES), another's process
 * not there for it, the kernel's log refused (EPERM)
 */
LOCAL void test_prio_user( void )
{
	static CONST char *const sl[] = { "busybox", "sleep", "20" };
	CONST char	*w[3];
	static UB	b[512];
	char		ps[16];
	TS_UUID		u;
	T_OBCRD		*c;
	INT		n, code;
	ID		other;

	NEED_PROG();
	NEED_BUSYBOX();
	if ( knl_ob_user_make((CONST UB *)"ktprio", (CONST UB *)"ktest-prio", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	other = spawn_bg(sl, 3);
	KT_ASSERT(c != NULL && other > 0);
	if ( c != NULL && other > 0 ) {
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-prio", c), E_OK);
		(void)knl_oj_put_num((UB *)ps, 0, sizeof(ps), other);
		w[0] = "lxtest";
		w[1] = "prio";
		w[2] = ps;
		code = crd_run(c, w, 3, b, sizeof(b), &n);
		KT_ASSERT(s_has(b, n, "prio ok\n"));
		KT_ASSERT_EQ(code, 0);
	}
	bg_end(other);
	if ( c != NULL ) Kfree(c);
	uid_drop(&u);
}

/* dmesg (klogctl): what the console said, a line said just before among it; cleared, no longer there */
LOCAL void test_klog( void )
{
	static CONST char sc[] =
		B " dmesg | " B " grep -q LXKLOG-MARK && echo seen ok\n"
		B " dmesg -c >/dev/null\n"
		B " dmesg | " B " grep -q LXKLOG-MARK && echo BAD kept || echo cleared ok\n"
		"[ \"$(" B " dmesg -s 100000 | " B " wc -c)\" -ge 0 ] && echo size ok\n";
	static CONST char *const said[] = { "seen ok", "cleared ok", "size ok" };

	tm_printf((UB *)"lx: LXKLOG-MARK\n");
	sh_says(sc, said, 3);
}

/*
 * The time zone: a program started as a TessronOS program starts it is
 * given TZ from the system's zone, date says the zone's name; given no
 * TZ, /etc/localtime says the same
 */
LOCAL void test_tz( void )
{
	static CONST char *const w[] = { "busybox", "sh", "-c",
		"echo \"tz [$TZ]\"; echo \"zone [$(" B " date +%Z)]\";"
		" " B " head -c 5 /etc/localtime; echo;"
		" echo \"bare [$(" B " env -u TZ " B " date +%Z)]\";"
		" echo \"off [$(" B " date +%z)]\"" };
	static CONST char *const env[] = { "PATH=/bin" };
	static CONST UW map[] = { 1, 0, 2 };
	char	tz[64], exp[96];
	UB	*a, b[512];
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	p[2], in[2], fds[3], n = 0, code = -9999, min = 0, k;
	ID	pid;

	NEED_BUSYBOX();
	(void)knl_dt_posix_tz(tz, sizeof(tz));
	(void)dt_getsystz(&min);
	a = (UB *)Kmalloc(4096);
	KT_ASSERT(a != NULL && fs_pipe(p) >= EX_OK && fs_pipe(in) >= EX_OK);
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = p[1];
	fds[1] = in[0];
	fds[2] = p[1];
	sp.argsz = psxarg_make(a, 4096, w, 4, env, 1, map, 3, "/tmp");
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(BUSYBOX, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) n = read_all(p[0], b, sizeof(b), 30000);
	fs_close(p[0]);
	b[( n >= 0 && n < (INT)sizeof(b) ) ? n : 0] = 0;
	if ( pid > 0 && ts_wai_prc(pid, &ps, 30000) >= E_OK ) code = ps.exitcd;
	tm_printf((UB *)"lx: tz said [%s] code %d\n", b, code);
	k = knl_oj_put((UB *)exp, 0, sizeof(exp), "tz [");
	k = knl_oj_put((UB *)exp, k, sizeof(exp), tz);
	(void)knl_oj_put((UB *)exp, k, sizeof(exp), "]");
	KT_ASSERT(s_has(b, n, exp));
	KT_ASSERT(s_has(b, n, "TZif2"));
	if ( min == 540 ) {
		KT_ASSERT(s_has(b, n, "zone [JST]"));
		KT_ASSERT(s_has(b, n, "bare [JST]"));
		KT_ASSERT(s_has(b, n, "off [+0900]"));
	}
	KT_ASSERT_EQ(code, 0);
}

/* The machine's name and its kernel's, as uname, /etc and /proc/sys/kernel say them */
LOCAL void test_hostname( void )
{
	static CONST char sc[] =
		"N=$(" B " uname -n)\n"
		"[ -n \"$N\" ] && [ \"$(" B " cat /proc/sys/kernel/hostname)\" = \"$N\" ] && echo host ok || echo BAD host $N\n"
		"[ \"$(" B " cat /etc/hostname)\" = \"$N\" ] && echo etc ok || echo BAD etc\n"
		"[ \"$(" B " hostname)\" = \"$N\" ] && echo cmd ok\n"
		"[ \"$(" B " cat /proc/sys/kernel/osrelease)\" = \"$(" B " uname -r)\" ] && echo rel ok\n"
		"[ \"$(" B " cat /proc/sys/kernel/ostype)\" = \"$(" B " uname -s)\" ] && echo type ok\n"
		"[ \"$(" B " cat /proc/sys/kernel/version)\" = \"$(" B " uname -v)\" ] && echo ver ok\n"
		B " grep -q \"^Linux version $(" B " uname -r) .*$(" B " uname -v)\\$\" /proc/version && echo version ok\n";
	static CONST char *const said[] = { "host ok", "etc ok", "cmd ok", "rel ok", "type ok", "ver ok", "version ok" };

	sh_says(sc, said, 7);
}

IMPORT CONST UB	knl_ob_claude_md[];		/* obclaude_data.S */
IMPORT CONST UB	knl_ob_claude_md_end[];

/*
 * /etc/claude-code/CLAUDE.md (design 5.10.16): there once the system
 * volume is, the kernel's text to the byte, cat reads it, r--r--r-- and
 * the system's in a box r-xr-xr-x; a person may not write it (lxtest
 * ftperm: utimensat to now is EACCES without the right to write)
 */
LOCAL void test_claude_md( void )
{
	static CONST char sc[] =
		B " cat /etc/claude-code/CLAUDE.md | " B " head -n 1\n"
		B " cat /etc/claude-code/CLAUDE.md | " B " grep -q '^## ファイルの形でない実身を書くときの決まり$' && echo text ok\n"
		"[ \"$(" B " stat -c %a /etc/claude-code/CLAUDE.md)\" = 444 ] && echo mode ok || echo BAD mode\n"
		"[ \"$(" B " stat -c %U /etc/claude-code/CLAUDE.md)\" = root ] && echo owner ok || echo BAD owner\n"
		"[ \"$(" B " stat -c %a /etc/claude-code)\" = 555 ] && echo box ok || echo BAD box\n"
		B " ls -l /etc/claude-code\n";
	static CONST char *const said[] = { "# TessronOS で作業するときの決まり\n", "text ok", "mode ok", "owner ok", "box ok" };
	INT	len = (INT)( knl_ob_claude_md_end - knl_ob_claude_md );
	TS_UUID	u;
	T_OBCRD	*c;
	T_FSTAT	st;
	INT	i;

	for ( i = 0; i < 100; i++ ) {
		if ( fs_stat("/etc/claude-code/CLAUDE.md", &st) >= EX_OK ) break;
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT_EQ((INT)st.size, len);
	KT_ASSERT(file_has("/etc/claude-code/CLAUDE.md", "`<link>` を壊さない"));
	sh_says(sc, said, 5);

	NEED_PROG();
	if ( knl_ob_user_make((CONST UB *)"ktccmd", (CONST UB *)"ktest-ccmd", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	if ( c != NULL ) {
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-ccmd", c), E_OK);
		KT_ASSERT(crd_says(c, "ftperm", "/etc/claude-code/CLAUDE.md", "0", "ftperm ok\n"));
		Kfree(c);
	}
	uid_drop(&u);
}

/* /proc/stat, /proc/diskstats, /proc/partitions, /proc/filesystems, /proc/cpuinfo as top, mpstat and iostat read them */
LOCAL void test_procstat( void )
{
	static CONST char sc[] =
		"C=$(" B " grep -c '^cpu[0-9]' /proc/stat)\n"
		"[ \"$C\" = \"$(" B " nproc)\" ] && echo cpus ok || echo BAD cpus $C\n"
		"set -- $(" B " grep '^cpu ' /proc/stat)\n"
		"[ \"$5\" -gt 0 ] && echo idle ok || echo BAD idle $5\n"
		B " grep -q '^ctxt [1-9]' /proc/stat && echo ctxt ok\n"
		B " grep -q '^processes [1-9]' /proc/stat && echo forks ok\n"
		B " grep -q '^btime [1-9]' /proc/stat && echo btime ok\n"
		"[ \"$(" B " grep -c '^processor' /proc/cpuinfo)\" = \"$C\" ] && echo cpuinfo ok\n"
		B " cat /proc/partitions\n"
		"D=$(" B " awk 'NR>2 && $2==0 {print $4; exit}' /proc/partitions)\n"
		"[ -n \"$D\" ] && echo parts ok || echo BAD parts\n"
		"[ \"$(" B " awk -v d=$D '$4==d{print $3}' /proc/partitions)\" -gt 0 ] && echo size ok\n"
		B " cat " B " >/dev/null\n"
		B " cat /proc/diskstats\n"
		"set -- $(" B " grep \" $D \" /proc/diskstats)\n"
		"[ \"$3\" = \"$D\" ] && [ \"$4\" -gt 0 ] && [ \"$6\" -gt 0 ] && echo reads ok || echo BAD reads $*\n"
		B " cat /proc/filesystems\n"
		B " grep -q vfat /proc/filesystems && echo fs ok\n"
		B " top -b -n 1 | " B " grep -q '^CPU:' && echo top ok\n"
		B " mpstat -P ALL | " B " grep -q ' all ' && echo mpstat ok\n"
		B " iostat -d | " B " grep -q \"^$D \" && echo iostat ok || echo BAD iostat\n";
	static CONST char *const said[] = {
		"cpus ok", "idle ok", "ctxt ok", "forks ok", "btime ok", "cpuinfo ok", "parts ok", "size ok",
		"reads ok", "fs ok", "top ok", "mpstat ok", "iostat ok"
	};

	sh_says(sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
}

/* A pipe's number: one for the pipe, as fstat's st_ino, alike in every process (lxtest pipeino) */
LOCAL void test_pipe_ino( void )
{
	NEED_PROG();
	lx_says("pipeino", "pipeino ok\n");
}

/* pmap: the stretches of another process with what of them is in memory (/proc/<pid>/smaps) */
LOCAL void test_pmap( void )
{
	static CONST char sc[] =
		B " sleep 30 &\n"
		"SP=$!\n"
		B " usleep 200000\n"
		B " pmap $SP > /tmp/pmap.txt; echo \"rc $?\"\n"
		B " cat /tmp/pmap.txt\n"
		B " grep -q '^mapped: [1-9]' /tmp/pmap.txt && echo mapped ok\n"
		B " pmap -x $SP | " B " grep -q '^total' && echo total ok\n"
		B " grep -q '^Rss:' /proc/$SP/smaps && echo smaps ok\n"
		"kill $SP\n";
	static CONST char *const said[] = { "rc 0\n", "mapped ok", "total ok", "smaps ok" };

	sh_says(sc, said, 4);
}

#undef B

/* ---------------------------------------------------------------- the network as Linux's commands see it (design 5.10.15) */

#define NET_SH		"/tmp/lxnet.sh"
#define B		"/boot/busybox.static"

/*
 * A script run by BusyBox's sh with the credentials crd (NULL: the
 * test's own, an administrator's): each of said[] in what it said
 */
LOCAL void net_says( CONST T_OBCRD *crd, CONST char *script, CONST char *const *said, INT ns )
{
	static CONST char *const w[] = { "busybox", "sh", NET_SH };
	static UB	b[16384];
	INT		n, code, i;

	KT_ASSERT(put_text(NET_SH, script) >= EX_OK);
	run_ms = 120000;
	n = ( crd != NULL ) ? cred_run(crd, BUSYBOX, w, 3, b, sizeof(b), &code)
			    : run_prog(BUSYBOX, w, 3, b, sizeof(b), &code);
	run_ms = 5000;
	if ( crd != NULL ) n = (INT)knl_strlen((CONST char *)b);
	say_lines(b, n);
	for ( i = 0; i < ns; i++ ) {
		if ( !s_has(b, n, said[i]) ) tm_printf((UB *)"lxnet: not said: %s\n", said[i]);
		KT_ASSERT(s_has(b, n, said[i]));
	}
}

/* A TCP connection to the host's test server held for 8 s, made by nc in the background */
#define NET_CONN(b)	"(" b " sleep 8 | " b " nc 10.0.2.2 " HOST_HTTP " > /dev/null 2>&1) &\n" b " sleep 2\n"

/*
 * ip, ifconfig, route, arp, netstat and ping of an administrator, on
 * QEMU's user network: the card is eth0 at 10.0.2.15/24, the host
 * 10.0.2.2 its gateway (52:55:0a:00:02:02), as the stack has them
 */
LOCAL void test_net_cmds( void )
{
	static CONST char sc[] =
		"P=$(" B " ping -c 1 -W 5 10.0.2.2 2>&1); echo \"$P\"\n"
		"echo \"$P\" | " B " grep -q '1 packets received' && echo ping ok\n"
		"P=$(" B " ping6 -c 1 -W 5 ::1 2>&1); echo \"$P\"\n"
		"echo \"$P\" | " B " grep -q '1 packets received' && echo ping6 ok\n"
		"A=$(" B " ip addr); echo \"$A\"\n"
		"echo \"$A\" | " B " grep -q 'inet 10.0.2.15/24 .*eth0' && echo addr ok\n"
		"echo \"$A\" | " B " grep -q 'inet 127.0.0.1/8 scope host lo' && echo addr lo ok\n"
		"echo \"$A\" | " B " grep -q 'inet6 ::1/128 scope host' && echo addr6 ok\n"
		"echo \"$A\" | " B " grep -q 'link/ether 52:54:00:' && echo ether ok\n"
		"L=$(" B " ip link); echo \"$L\"\n"
		"echo \"$L\" | " B " grep -q 'eth0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500' && echo link ok\n"
		"echo \"$L\" | " B " grep -q 'lo: <LOOPBACK,.*UP,LOWER_UP>' && echo link lo ok\n"
		"R=$(" B " ip route); echo \"$R\"\n"
		"echo \"$R\" | " B " grep -q '^default via 10.0.2.2 dev eth0' && echo route ok\n"
		"echo \"$R\" | " B " grep -q '^10.0.2.0/24 dev eth0 .*src 10.0.2.15' && echo route net ok\n"
		B " ip route get 10.0.2.2 | " B " grep -q '10.0.2.2 dev eth0' && echo route get ok\n"
		"N=$(" B " ip neigh); echo \"$N\"\n"
		"echo \"$N\" | " B " grep -q '^10.0.2.2 dev eth0 lladdr 52:55:0a:00:02:02' && echo neigh ok\n"
		"I=$(" B " ifconfig eth0); echo \"$I\"\n"
		"echo \"$I\" | " B " grep -q 'inet addr:10.0.2.15  Bcast:10.0.2.255  Mask:255.255.255.0' && echo ifconfig ok\n"
		"echo \"$I\" | " B " grep -q 'HWaddr 52:54:00:' && echo ifconfig hw ok\n"
		"echo \"$I\" | " B " grep -q 'RX packets:[1-9]' && echo ifconfig rx ok\n"
		B " ifconfig lo | " B " grep -q 'inet addr:127.0.0.1  Mask:255.0.0.0' && echo ifconfig lo ok\n"
		B " ifconfig -a | " B " grep -q '^eth0 ' && echo ifconfig all ok\n"
		"T=$(" B " netstat -rn); echo \"$T\"\n"
		"echo \"$T\" | " B " grep -q '^0.0.0.0 *10.0.2.2 *0.0.0.0 *UG .*eth0$' && echo netstat route ok\n"
		"T=$(" B " arp -n -a); echo \"$T\"\n"
		"echo \"$T\" | " B " grep -q '(10.0.2.2) at 52:55:0a:00:02:02 \\[ether\\] *on eth0' && echo arp ok\n"
		B " grep -q '^ *eth0:' /proc/net/dev && echo proc dev ok\n"
		NET_CONN(B)
		"T=$(" B " netstat -tn); echo \"$T\"\n"
		"echo \"$T\" | " B " grep -q '10.0.2.15:[0-9]* *10.0.2.2:" HOST_HTTP " *ESTABLISHED' && echo netstat tcp ok\n"
		B " netstat -xn | " B " grep -q 'Proto RefCnt' && echo netstat unix ok\n"
		"wait\n";
	static CONST char *const said[] = {
		"ping ok", "ping6 ok", "addr ok", "addr lo ok", "addr6 ok", "ether ok", "link ok", "link lo ok",
		"route ok", "route net ok", "route get ok", "neigh ok", "ifconfig ok", "ifconfig hw ok",
		"ifconfig rx ok", "ifconfig lo ok", "ifconfig all ok", "netstat route ok", "arp ok", "proc dev ok",
		"netstat tcp ok", "netstat unix ok",
	};

	NEED_BUSYBOX();
	NEED_NET();
	net_says(NULL, sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
}

/* ip of iproute2 and the libraries it needs, put where musl's loader finds them */
LOCAL BOOL ipr_ready( void )
{
	static CONST char *const lib[] = { "libcap.so.2", "libmnl.so.0", "libelf.so.1", "libzstd.so.1", "libz.so.1" };
	char	from[48], to[48];
	T_FSTAT	st;
	INT	i;

	if ( fs_stat("/boot/ip", &st) < EX_OK || !ldso_ready() ) return FALSE;
	if ( copy_file(LDSO_BOOT, MUSL_LIBC) < EX_OK ) return FALSE;
	for ( i = 0; i < (INT)( sizeof(lib) / sizeof(lib[0]) ); i++ ) {
		knl_strcpy(from, "/boot/");
		knl_strcat(from, lib[i]);
		knl_strcpy(to, "/lib/");
		knl_strcat(to, lib[i]);
		if ( copy_file(from, to) < EX_OK ) return FALSE;
	}
	return TRUE;
}

/* What the changes leave as it was, whatever of them went wrong */
#define NET_UNDO \
	"$IP addr del 10.0.2.99/24 dev eth0 2>/dev/null\n" \
	"$IP -6 addr del fd00::99/64 dev eth0 2>/dev/null\n" \
	"$IP route del 192.0.2.0/24 2>/dev/null; $IP route del 198.51.100.0/24 2>/dev/null\n" \
	"$IP route del 203.0.113.0/24 2>/dev/null; $IP -6 route del 2001:db8:99::/48 2>/dev/null\n" \
	"$IP link set eth0 up; $IP link set eth0 mtu 1500\n" \
	"$B ifconfig lo netmask 255.0.0.0\n" \
	"$IP route show | $B grep -q '^default' || $IP route add default via 10.0.2.2 dev eth0\n"

/*
 * The network changed by an administrator (design 5.10.15): ip of
 * iproute2 through rtnetlink, BusyBox's ip, ifconfig and route through
 * the ioctls, on QEMU's user network. An address added is reached from
 * the host (QEMU's hostfwd, on virt where the test asks QMP), a route
 * added is taken, a link taken down stops and brought up goes again,
 * and all is left as it was
 */
LOCAL void test_net_set( void )
{
	static CONST char sc[] =
		"B=/boot/busybox.static; IP=/boot/ip\n"
		/* an address of its own beside DHCP's: the stack's DAD of IPv4 awaited */
		"$IP addr add 10.0.2.99/24 dev eth0 && echo addr add ok\n"
		"$B sleep 4\n"
		"A=$($IP -4 addr show dev eth0); echo \"$A\"\n"
		"echo \"$A\" | $B grep -q 'inet 10.0.2.99/24' && echo addr shown\n"
		"echo \"$A\" | $B grep -q 'inet 10.0.2.15/24' && echo addr dhcp kept\n"
		"P=$($B ping -c 1 -W 5 -I 10.0.2.99 10.0.2.2 2>&1); echo \"$P\"\n"
		"echo \"$P\" | $B grep -q '1 packets received' && echo addr ping ok\n"
		"H=$(printf 'GET /hello HTTP/1.0\\r\\n\\r\\n' | $B nc -w 5 -s 10.0.2.99 10.0.2.2 " HOST_HTTP " 2>&1)\n"
		"echo \"$H\" | $B head -1\n"
		"echo \"$H\" | $B grep -q '^HTTP/1' && echo addr tcp ok\n"
		"if [ -n \"$FWD\" ]; then\n"
		"  (echo from-outside | $B nc -l -p 2197 -s 10.0.2.99 > /dev/null 2>&1) &\n"
		"  $B sleep 1\n"
		"  F=$($B nc -w 3 10.0.2.2 2197 < /dev/null 2>&1); echo \"fwd: $F\"\n"
		"  echo \"$F\" | $B grep -q from-outside && echo addr inbound ok\n"
		"  wait\n"
		"fi\n"
		"$IP addr add 10.0.2.99/24 dev eth0 2>&1 | $B grep -q 'File exists' && echo addr exists ok\n"
		"$IP addr del 10.0.2.99/24 dev eth0 && echo addr del ok\n"
		"$IP -4 addr show dev eth0 | $B grep -q 10.0.2.99 || echo addr gone\n"
		/* the default route taken away and a route of its own in its place */
		"$IP route del default && echo default del ok\n"
		"P=$($B ping -c 1 -W 2 192.0.2.1 2>&1); echo \"$P\"\n"
		"echo \"$P\" | $B grep -qi 'unreachable' && echo far unreachable\n"
		"$IP route add 192.0.2.0/24 via 10.0.2.2 dev eth0 && echo route add ok\n"
		"R=$($IP route show); echo \"$R\"\n"
		"echo \"$R\" | $B grep -q '^192.0.2.0/24 via 10.0.2.2 dev eth0' && echo route shown\n"
		"$IP route get 192.0.2.1 | $B grep -q 'via 10.0.2.2 dev eth0' && echo route used\n"
		"P=$($B ping -c 1 -W 2 192.0.2.1 2>&1); echo \"$P\"\n"
		"echo \"$P\" | $B grep -qi 'unreachable' || echo far sent\n"
		"$IP route replace 192.0.2.0/24 via 10.0.2.2 dev eth0 && echo route replace ok\n"
		"$IP route del 192.0.2.0/24 via 10.0.2.2 && echo route del ok\n"
		"$IP route add default via 10.0.2.2 dev eth0 && echo default add ok\n"
		"$B ping -c 1 -W 5 10.0.2.2 | $B grep -q '1 packets received' && echo default back\n"
		/* a route that refuses */
		"$IP route add unreachable 198.51.100.0/24 && echo unreach add ok\n"
		"$IP route show | $B grep -q '^unreachable 198.51.100.0/24' && echo unreach shown\n"
		"P=$($B ping -c 1 -W 2 198.51.100.1 2>&1); echo \"$P\"\n"
		"echo \"$P\" | $B grep -qiE 'unreachable|no route' && echo unreach used\n"
		"$IP route del unreachable 198.51.100.0/24 && echo unreach del ok\n"
		/* BusyBox: route and ifconfig through the ioctls, ip through rtnetlink */
		"$B route add -net 198.51.100.0 netmask 255.255.255.0 gw 10.0.2.2 && echo bb route add ok\n"
		"T=$($B route -n); echo \"$T\"\n"
		"echo \"$T\" | $B grep -q '^198.51.100.0 *10.0.2.2 *255.255.255.0 *UG' && echo bb route shown\n"
		"$B route del -net 198.51.100.0 netmask 255.255.255.0 && echo bb route del ok\n"
		"$B route -n | $B grep -q '^198.51.100.0' || echo bb route gone\n"
		"$B ip route add 203.0.113.0/24 dev eth0 && echo bb ip route add ok\n"
		"$IP route show | $B grep -q '^203.0.113.0/24 dev eth0' && echo bb ip route shown\n"
		"$B ip route del 203.0.113.0/24 dev eth0 && echo bb ip route del ok\n"
		"$B ifconfig lo netmask 255.255.0.0 && $IP -4 addr show dev lo | $B grep -q 'inet 127.0.0.1/16' && echo bb mask ok\n"
		"$B ifconfig lo netmask 255.0.0.0 && $IP -4 addr show dev lo | $B grep -q 'inet 127.0.0.1/8' && echo bb mask back\n"
		"$B ifconfig eth0 mtu 1400 && $IP link show eth0 | $B grep -q 'mtu 1400' && echo bb mtu ok\n"
		"$IP link set eth0 mtu 1500 && $B ip link show eth0 | $B grep -q 'mtu 1500' && echo ip mtu ok\n"
		/* IPv6 */
		"$IP -6 addr add fd00::99/64 dev eth0 nodad && echo addr6 add ok\n"
		"$B sleep 3\n"
		"$IP -6 addr show dev eth0 | $B grep -q 'inet6 fd00::99/64' && echo addr6 shown\n"
		"$B ping6 -c 1 -W 3 fd00::99 | $B grep -q '1 packets received' && echo addr6 ping ok\n"
		"$IP -6 route add 2001:db8:99::/48 via fe80::2 dev eth0 && echo route6 add ok\n"
		"$IP -6 route show | $B grep -q '^2001:db8:99::/48 via fe80::2 dev eth0' && echo route6 shown\n"
		"$IP -6 route get 2001:db8:99::1 | $B grep -q 'via fe80::2 dev eth0' && echo route6 used\n"
		"$IP -6 route del 2001:db8:99::/48 via fe80::2 dev eth0 && echo route6 del ok\n"
		"$IP -6 addr del fd00::99/64 dev eth0 && echo addr6 del ok\n"
		/* the link down and up again: BusyBox's ip by SIOCSIFFLAGS, iproute2's by RTM_NEWLINK */
		"$B ip link set eth0 down && echo link down ok\n"
		"$IP link show eth0 | $B grep -q '<BROADCAST,MULTICAST>' && echo link shown down\n"
		"P=$($B ping -c 1 -W 2 10.0.2.2 2>&1); echo \"$P\"\n"
		"echo \"$P\" | $B grep -q '1 packets received' || echo link down stops\n"
		"$IP link set eth0 up && echo link up ok\n"
		"$B sleep 4\n"
		"$IP route show | $B grep -q '^default' && echo 'default after up: kept' || echo 'default after up: gone'\n"
		NET_UNDO
		"P=$($B ping -c 3 -W 6 10.0.2.2 2>&1); echo \"$P\"\n"
		"echo \"$P\" | $B grep -q ' [1-3] packets received' && echo link up goes\n";
	static CONST char *const said[] = {
		"addr add ok", "addr shown", "addr dhcp kept", "addr ping ok", "addr tcp ok",
#ifdef _QEMU_VIRT_
		"addr inbound ok",
#endif
		"addr exists ok", "addr del ok", "addr gone",
		"default del ok", "far unreachable", "route add ok", "route shown", "route used", "far sent",
		"route replace ok", "route del ok", "default add ok", "default back",
		"unreach add ok", "unreach shown", "unreach used", "unreach del ok",
		"bb route add ok", "bb route shown", "bb route del ok", "bb route gone",
		"bb ip route add ok", "bb ip route shown", "bb ip route del ok",
		"bb mask ok", "bb mask back", "bb mtu ok", "ip mtu ok",
		"addr6 add ok", "addr6 shown", "addr6 ping ok", "route6 add ok", "route6 shown", "route6 used",
		"route6 del ok", "addr6 del ok",
		"link down ok", "link shown down", "link down stops", "link up ok", "link up goes",
	};
	static char	text[sizeof(sc) + 16];

	NEED_BUSYBOX();
	NEED_NET();
	if ( !ipr_ready() ) KT_SKIP("no /boot/ip (tools/lx/testroot.sh)");
	text[0] = 0;
#ifdef _QEMU_VIRT_
	/* the host's port 2197 led to the address the test adds; from the guest, 10.0.2.2:2197 */
	tm_printf((UB *)"KTEST QMP {\"execute\":\"human-monitor-command\",\"arguments\":{\"command-line\":"
		  "\"hostfwd_add n0 tcp:127.0.0.1:2197-10.0.2.99:2197\"}}\n");
	tk_dly_tsk(500);
	knl_strcpy(text, "FWD=1\n");
#endif
	knl_strcat(text, sc);
	net_says(NULL, text, said, (INT)( sizeof(said) / sizeof(said[0]) ));
#ifdef _QEMU_VIRT_
	tm_printf((UB *)"KTEST QMP {\"execute\":\"human-monitor-command\",\"arguments\":{\"command-line\":"
		  "\"hostfwd_remove n0 tcp:127.0.0.1:2197\"}}\n");
#endif
}

#define NET_BB	"/tmp/lxnet-bb/busybox"		/* BusyBox for one not an administrator */

/*
 * The same of one not an administrator: ping through an ICMP socket
 * (SOCK_DGRAM, as Linux lets every group by ping_group_range), the
 * addresses and routes read, a change refused with EPERM
 */
LOCAL void test_net_user( void )
{
	static CONST char sc[] =
		"P=$(" NET_BB " ping -c 2 -W 5 10.0.2.2 2>&1); echo \"$P\"\n"
		"echo \"$P\" | " NET_BB " grep -q '2 packets received' && echo uping ok\n"
		"P=$(" NET_BB " ping6 -c 1 -W 5 ::1 2>&1); echo \"$P\"\n"
		"echo \"$P\" | " NET_BB " grep -q '1 packets received' && echo uping6 ok\n"
		NET_BB " ip addr | " NET_BB " grep -q 'inet 10.0.2.15/24' && echo uaddr ok\n"
		NET_BB " ip route | " NET_BB " grep -q '^default via 10.0.2.2 dev eth0' && echo uroute ok\n"
		NET_CONN(NET_BB)
		NET_BB " netstat -tn | " NET_BB " grep -q '10.0.2.2:" HOST_HTTP " *ESTABLISHED' && echo unetstat ok\n"
		"wait\n"
		"F=0\n"
		"for c in 'ip addr add 10.0.2.99/24 dev eth0' 'ip route add 198.51.100.0/24 via 10.0.2.2'"
		" 'ip route del default' 'ip link set eth0 down' 'ip link set eth0 mtu 1400'"
		" 'ifconfig eth0 mtu 1400' 'ifconfig lo netmask 255.255.0.0'"
		" 'route add -net 198.51.100.0 netmask 255.255.255.0 gw 10.0.2.2'; do\n"
		"  E=$(" NET_BB " $c 2>&1); echo \"$c: $E\"\n"
		"  echo \"$E\" | " NET_BB " grep -q 'Operation not permitted' || { echo \"not refused: $c\"; F=1; }\n"
		"done\n"
		"[ $F = 0 ] && echo urefuse ok\n"
		NET_BB " ip route | " NET_BB " grep -q '^default via 10.0.2.2 dev eth0' && echo uroute kept\n"
		NET_BB " ip link | " NET_BB " grep -q 'eth0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500' && echo ulink kept\n";
	static CONST char *const said[] = {
		"uping ok", "uping6 ok", "uaddr ok", "uroute ok", "unetstat ok", "urefuse ok", "uroute kept", "ulink kept",
	};
	TS_UUID	u;
	T_OBCRD	*c;

	NEED_BUSYBOX();
	NEED_NET();
	if ( knl_ob_user_make((CONST UB *)"ktnet", (CONST UB *)"ktest-net", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	if ( c != NULL ) {
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-net", c), E_OK);
		KT_ASSERT(!knl_ob_is_admin(c));
		(void)fs_mkdir("/tmp/lxnet-bb");
		KT_ASSERT(copy_file(BUSYBOX, NET_BB) >= EX_OK);	/* /boot is the administrator's */
		KT_ASSERT(fs_chmod(NET_BB, 0755) >= EX_OK);
		net_says(c, sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
		(void)fs_unlink(NET_BB);
		(void)fs_rmdir("/tmp/lxnet-bb");
		Kfree(c);
	}
	uid_drop(&u);
}

/*
 * ss of iproute2 through NETLINK_SOCK_DIAG (inet_diag, unix_diag): a TCP
 * connection with the process holding it (-p, by /proc/<pid>/fd), a
 * listener with its backlog, a UDP socket, AF_UNIX sockets of lxtest
 * (a listener with one connection waiting, one accepted, a socketpair)
 * and the summary of -s
 */
LOCAL void test_net_ss( void )
{
	static CONST char sc[] =
		"B=/boot/busybox.static\n"
		"($B sleep 20 | $B nc 10.0.2.2 " HOST_HTTP " > /dev/null 2>&1) &\n"
		"$B nc -l -p 2196 > /dev/null 2>&1 &\n"
		"L=$!\n"
		"$B nc -u -l -p 2195 > /dev/null 2> /tmp/lxnet-udp.err &\n"
		"U=$!\n"
		LXTEST " uxhold lxnet-ss 20 &\n"
		"$B sleep 2\n"
		"S=$(/boot/ss -tanp 2>&1); echo \"$S\"\n"
		"echo \"$S\" | $B grep -q 'ESTAB .*10.0.2.15:[0-9]* *10.0.2.2:" HOST_HTTP " .*users:((\"busybox.static\",pid=[0-9]*,fd=[0-9]*))' && echo ss tcp ok\n"
		"S=$(/boot/ss -ltn 2>&1); echo \"$S\"\n"
		"echo \"$S\" | $B grep -q '^LISTEN *0 *1 *\\*:2196 ' && echo ss listen ok\n"
		"S=$(/boot/ss -uanp 2>&1); echo \"$S\"\n"
		"echo \"$S\" | $B grep -q '^UNCONN .*:2195 .*users:((\"busybox.static\"' && echo ss udp ok\n"
		"$B cat /tmp/lxnet-udp.err\n"
		"S=$(/boot/ss -xa 2>&1); echo \"$S\"\n"
		"echo \"$S\" | $B grep -q '^u_str *LISTEN *1 *5 *@lxnet-ss ' && echo ss unix listen ok\n"
		"echo \"$S\" | $B grep -q '^u_str *ESTAB .*@lxnet-ss ' && echo ss unix estab ok\n"
		"S=$(/boot/ss -s 2>&1); echo \"$S\"\n"
		"echo \"$S\" | $B grep -q '^TCP: *[0-9]* (estab [1-9]' && echo ss sum ok\n"
		"kill $L $U\n"
		"wait\n"
		"$B rm -f /tmp/lxnet-udp.err\n";
	static CONST char *const said[] = {
		"ss tcp ok", "ss listen ok", "ss udp ok", "ss unix listen ok", "ss unix estab ok", "ss sum ok",
	};
	T_FSTAT	st;

	NEED_BUSYBOX();
	NEED_NET();
	NEED_LDSO();
	NEED_PROG();
	if ( fs_stat("/boot/ss", &st) < EX_OK ) KT_SKIP("no /boot/ss (tools/lx/testroot.sh)");
	KT_ASSERT(copy_file(LDSO_BOOT, MUSL_LIBC) >= EX_OK);
	KT_ASSERT(copy_file("/boot/libcap.so.2", "/lib/libcap.so.2") >= EX_OK);
	KT_ASSERT(copy_file("/boot/libmnl.so.0", "/lib/libmnl.so.0") >= EX_OK);
	net_says(NULL, sc, said, (INT)( sizeof(said) / sizeof(said[0]) ));
}

#undef B

/* ---------------------------------------------------------------- documents as files (design 5.10.3, 7.2) */

#define DOC_A	"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ktdoc one</p></document></tad>"
#define DOC_B	"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ktdoc two, written by lx</p></document></tad>"
#define DOC_C	"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ktdoc three, by the object layer</p></document></tad>"
#define DOC_BAD	"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ktdoc broken"
#define FIG_A	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>"
#define DOC_ENV	{ "PATH=/bin", "HOME=/tmp", "TERM=dumb" }
/* /boot is the administrator's: what a person runs is copied where they can run it */
#define KD_DIR	"/tmp/kd_bin"
#define KD_BB	KD_DIR "/busybox"	/* by this name, as BusyBox picks its applet by argv[0] */
#define KD_LX	KD_DIR "/lxtest"
#define KD_BUN	KD_DIR "/bun"

LOCAL TS_UUID	dc_box;			/* /tmp */

/*
 * A program at prog started with the words w, with the credentials crd
 * (NULL: the system's), given after it started and before it reads its
 * 0: a byte is written to its 0 then, which is kept open when keep (the
 * caller writes more and closes it: *p_in), else closed. Its output to
 * be read from *p_out. The process, or <= 0.
 */
LOCAL ID dc_spawn( CONST T_OBCRD *crd, CONST char *prog, CONST char *const *w, INT nw, BOOL keep,
		   INT *p_out, INT *p_in )
{
	static CONST char *const env[] = DOC_ENV;
	UB	*a;
	T_SPAWN	sp;
	INT	p[2], in[2], fds[3];
	ID	pid;

	*p_out = -1;
	*p_in = -1;
	a = (UB *)Kmalloc(8192);
	if ( a == NULL ) return -1;
	if ( fs_pipe(p) < EX_OK ) {
		Kfree(a);
		return -1;
	}
	if ( fs_pipe(in) < EX_OK ) {
		fs_close(p[0]);
		fs_close(p[1]);
		Kfree(a);
		return -1;
	}
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = in[0];
	fds[1] = p[1];
	fds[2] = p[1];
	sp.flags = TS_SPN_LINUX;
	sp.argsz = lxarg_make(a, 8192, w, nw, env, 3);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(prog, &sp);
	Kfree(a);
	fs_close(p[1]);
	fs_close(in[0]);
	if ( pid > 0 && crd != NULL && knl_ob_set_crd(pid, crd) < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
	}
	(void)fs_write(in[1], (CONST UB *)"g", 1);
	if ( keep && pid > 0 ) {
		*p_in = in[1];
	} else {
		fs_close(in[1]);
	}
	if ( pid <= 0 ) {
		fs_close(p[0]);
		return pid;
	}
	*p_out = p[0];
	return pid;
}

/* What the process said until it ended (or run_ms), and its code; its 0 closed first */
LOCAL INT dc_end( ID pid, INT out, INT in, UB *b, INT bsz, CONST char *what )
{
	T_PSTS	ps;
	INT	n, code = -9999;

	if ( in >= 0 ) fs_close(in);
	n = read_all(out, b, bsz, run_ms);
	fs_close(out);
	if ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) {
		code = ps.exitcd;
	} else {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	tm_printf((UB *)"lx: %s said [%s] code %d\n", what, b, code);
	(void)n;
	return code;
}

/* lxtest w... run with crd: what it said into b */
LOCAL INT dc_run( CONST T_OBCRD *crd, CONST char *const *w, INT nw, UB *b, INT bsz )
{
	INT	out, in;
	ID	pid = dc_spawn(crd, LXTEST, w, nw, FALSE, &out, &in);

	b[0] = 0;
	if ( pid <= 0 ) return -1;
	return dc_end(pid, out, in, b, bsz, w[1]);
}

/* Until want is in what fd says, or ms: whether it came */
LOCAL BOOL dc_until( INT fd, UB *b, INT max, CONST char *want, INT ms )
{
	T_FSPOLL p;
	INT	n = 0, r;

	b[0] = 0;
	while ( n < max - 1 && !s_has(b, n, want) ) {
		p.fd = fd;
		p.events = FS_POLL_IN;
		p.revents = 0;
		if ( fs_poll(&p, 1, ms) <= 0 ) break;
		r = fs_read(fd, b + n, max - 1 - n);
		if ( r <= 0 ) break;
		n += r;
		b[n] = 0;
	}
	return s_has(b, n, want);
}

/*
 * An object of the store in /tmp named name, made with the protection
 * owner/mode, its record 0 of type rt holding text (none when NULL): a
 * document, as objfs shows it, when json names no file, program or box
 */
LOCAL ER dc_make( CONST char *name, CONST TS_UUID *owner, UINT mode, UINT rt, CONST char *text, TS_UUID *u )
{
	static UD	p_b[KT_PRT_UD];
	T_OBPRT		*prt = (T_OBPRT *)p_b;
	T_OBCRE		c;
	INT		rec = -1;
	SZ		asz = 0;
	ID		k;
	ER		er;

	knl_memset(p_b, 0, sizeof(p_b));
	prt->mode = mode;
	if ( owner != NULL ) prt->owner = *owner;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.name = (CONST UB *)name;
	c.near = dc_box;
	c.prt = prt;
	er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	if ( text != NULL ) {
		k = ob_opn_obj(u, OB_OP_ALL);
		if ( k <= 0 ) return E_NOEXS;
		er = ob_apd_rec(k, rt, 0, &rec);
		if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, text, s_len(text), &asz);
		ob_cls_obj(k);
		if ( er < E_OK ) return er;
	}
	er = om_obj_link_sys(&dc_box, u, TRUE);
	return ( er < E_OK ) ? er : E_OK;
}

/* An object made by dc_make taken away again */
LOCAL void dc_drop( CONST TS_UUID *u )
{
	(void)om_obj_link_sys(&dc_box, u, FALSE);
	uid_drop(u);
}

/* Whether record 0 of u holds text, whole */
LOCAL BOOL dc_rec_is( CONST TS_UUID *u, CONST char *text )
{
	static UB	b[512];
	SZ		asz = 0;
	INT		n = s_len(text);
	ID		k = ob_opn_obj(u, OB_OP_READ);
	ER		er;

	if ( k <= 0 ) return FALSE;
	er = ob_rea_rec(k, 0, 0, b, sizeof(b) - 1, &asz);
	ob_cls_obj(k);
	if ( er < E_OK || asz != n ) {
		b[( er >= E_OK && asz < (SZ)sizeof(b) ) ? asz : 0] = 0;
		tm_printf((UB *)"lx: record 0 is [%s] (%d bytes)\n", b, (INT)asz);
		return FALSE;
	}
	return s_has(b, n, text);
}

/* A file of /tmp holding text, made by the system (rw-r--r--) */
LOCAL void dc_file( CONST char *path, CONST char *text )
{
	INT	fd = fs_open(path, O_RDWR | O_CREAT | O_TRUNC);

	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	KT_ASSERT_EQ(fs_write(fd, (CONST UB *)text, s_len(text)), s_len(text));
	fs_close(fd);
}

/* How many links reach u, counted by its store or by the object layer */
LOCAL INT dc_refs( CONST TS_UUID *u )
{
	T_OBREF	r;

	if ( !om_store_counts(u) ) return om_store_refs(u);
	return ( ob_ref_obj(u, &r) >= E_OK ) ? (INT)r.refcnt : -1;
}

/* Whether the store's document of record 0 of u says text */
LOCAL BOOL dc_store_says( CONST TS_UUID *u, CONST char *text )
{
	static UB	b[1024];
	T_TAD		*doc = om_store_get(u, 0);
	SZ		n = 0;

	if ( doc == NULL || tad_write_mem(doc, b, sizeof(b) - 1, &n) < E_OK ) return FALSE;
	return s_has(b, (INT)n, text);
}

/* The time u was last updated, in ns */
LOCAL D dc_updated( CONST TS_UUID *u )
{
	T_OBTIM	t;

	knl_memset(&t, 0, sizeof(t));
	(void)ob_ref_tim(u, &t);
	return t.updated.sec * 1000000000LL + t.updated.nsec;
}

/* The bytes a .bpk file is taken in from */
typedef struct {
	CONST UB	*b;
	INT		n, at;
} DCMEM;

LOCAL INT dc_mem_read( void *ctx, void *buf, SZ n )
{
	DCMEM	*m = (DCMEM *)ctx;
	INT	k = m->n - m->at;

	if ( k > (INT)n ) k = (INT)n;
	knl_memcpy(buf, m->b + m->at, k);
	m->at += k;
	return k;
}

#define DC_BPK_SAMPLE	"01a0d8c4-52a8-7d42-8c6f-4a2e9b7d3fa1"	/* the archive of the test disk (ktest_unp) */

/*
 * An archive (書庫) taken in from a .bpk file into /tmp as ファイル変換
 * takes one in, owned by owner (rw-------): its bytes from record 1 of
 * the sample archive. FALSE when there is no sample.
 */
LOCAL BOOL dc_bpk( CONST TS_UUID *owner, TS_UUID *u )
{
	static UD	p_b[KT_PRT_UD];
	T_OBPRT		*prt = (T_OBPRT *)p_b;
	T_XFSRC		src;
	TS_UUID		sm;
	T_OBREC		r[8];
	DCMEM		m;
	UB		*raw = NULL;
	SZ		asz = 0;
	INT		cnt = 0, i, size = -1;
	ID		k;
	ER		er;

	if ( ts_str_to_uuid(DC_BPK_SAMPLE, &sm) < E_OK ) return FALSE;
	k = ob_opn_obj(&sm, OB_OP_R);
	if ( k <= 0 ) return FALSE;
	if ( ob_lst_rec(k, r, 8, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 8; i++ ) if ( r[i].recno == 1 ) size = (INT)r[i].size;
	}
	if ( size > 0 ) raw = (UB *)Kmalloc((SZ)size);
	if ( raw != NULL && ( ob_rea_rec(k, 1, 0, raw, size, &asz) < E_OK || asz != size ) ) {
		Kfree(raw);
		raw = NULL;
	}
	ob_cls_obj(k);
	if ( raw == NULL ) return FALSE;
	knl_memset(p_b, 0, sizeof(p_b));
	prt->mode = 0600;
	prt->owner = *owner;
	m.b = raw;
	m.n = size;
	m.at = 0;
	knl_memset(&src, 0, sizeof(src));
	src.filename = (CONST UB *)"ktbpk.bpk";
	src.source = "ktest";
	src.read = dc_mem_read;
	src.ctx = &m;
	src.prt = prt;
	er = xf_import(&src, &dc_box, u);
	Kfree(raw);
	tm_printf((UB *)"lx: ktbpk.bpk taken in (%d), %d bytes\n", (INT)er, size);
	return (BOOL)( er >= E_OK );
}

LOCAL BOOL	dc_has_bpk;
LOCAL TS_UUID	dc_bpku;
LOCAL TS_UUID	dc_u1, dc_u2;
LOCAL T_OBCRD	*dc_c1;
LOCAL TS_UUID	dc_own, dc_oth, dc_pub, dc_ro, dc_wo, dc_sys, dc_fig;

/* The accounts and the objects the tests of the group use; FALSE when they could not be made */
LOCAL BOOL dc_setup( void )
{
	ER	er;

	er = knl_objfs_obj_of("/tmp", &dc_box);
	if ( er < EX_OK ) {
		tm_printf((UB *)"lx: /tmp not found (%d)\n", er);
		return FALSE;
	}
	er = knl_ob_user_make((CONST UB *)"ktdoc1", (CONST UB *)"ktest-doc1", FALSE, &dc_u1);
	if ( er < E_OK ) {
		tm_printf((UB *)"lx: no account made (%d)\n", er);
		return FALSE;
	}
	er = knl_ob_user_make((CONST UB *)"ktdoc2", (CONST UB *)"ktest-doc2", FALSE, &dc_u2);
	if ( er < E_OK ) {
		tm_printf((UB *)"lx: no second account made (%d)\n", er);
		uid_drop(&dc_u1);
		return FALSE;
	}
	dc_c1 = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	er = ( dc_c1 != NULL ) ? knl_ob_login_check(&dc_u1, (CONST UB *)"ktest-doc1", dc_c1) : E_NOMEM;
	if ( er < E_OK ) {
		tm_printf((UB *)"lx: no login (%d)\n", er);
		uid_drop(&dc_u1);
		uid_drop(&dc_u2);
		return FALSE;
	}
	KT_ASSERT_ER(dc_make("kd_own", &dc_u1, 0600, OB_RT_TAD, DOC_A, &dc_own), E_OK);
	KT_ASSERT_ER(dc_make("kd_oth", &dc_u2, 0600, OB_RT_TAD, DOC_A, &dc_oth), E_OK);
	KT_ASSERT_ER(dc_make("kd_pub", NULL, 0644, OB_RT_TAD, DOC_A, &dc_pub), E_OK);
	KT_ASSERT_ER(dc_make("kd_ro", &dc_u1, 0400, OB_RT_TAD, DOC_A, &dc_ro), E_OK);
	KT_ASSERT_ER(dc_make("kd_wo", &dc_u1, 0200, OB_RT_TAD, DOC_A, &dc_wo), E_OK);
	KT_ASSERT_ER(dc_make("kd_sys", &dc_u1, 0600, OB_RT_SYSDATA, "plain bytes", &dc_sys), E_OK);
	KT_ASSERT_ER(dc_make("kd_fig", &dc_u1, 0644, OB_RT_TAD, FIG_A, &dc_fig), E_OK);
	dc_file("/tmp/kd_srcA", DOC_A);
	dc_file("/tmp/kd_srcB", DOC_B);
	dc_file("/tmp/kd_srcBad", DOC_BAD);
	dc_has_bpk = dc_bpk(&dc_u1, &dc_bpku);
	(void)fs_mkdir(KD_DIR);
	if ( copy_file(LXTEST, KD_LX) >= EX_OK ) (void)fs_chmod(KD_LX, 0755);
	if ( copy_file(BUSYBOX, KD_BB) >= EX_OK ) (void)fs_chmod(KD_BB, 0755);
	return TRUE;
}

LOCAL void dc_teardown( void )
{
	dc_drop(&dc_own);
	dc_drop(&dc_oth);
	dc_drop(&dc_pub);
	dc_drop(&dc_ro);
	dc_drop(&dc_wo);
	dc_drop(&dc_sys);
	dc_drop(&dc_fig);
	(void)fs_unlink("/tmp/kd_srcA");
	(void)fs_unlink("/tmp/kd_srcB");
	(void)fs_unlink("/tmp/kd_srcBad");
	(void)fs_unlink(KD_LX);
	(void)fs_unlink(KD_BB);
	(void)fs_unlink(KD_BUN);
	(void)fs_rmdir(KD_DIR);
	if ( dc_has_bpk ) dc_drop(&dc_bpku);
	dc_has_bpk = FALSE;
	if ( dc_c1 != NULL ) Kfree(dc_c1);
	dc_c1 = NULL;
	uid_drop(&dc_u1);
	uid_drop(&dc_u2);
}

/*
 * stat, access (with and without AT_EACCESS) and open agree for a
 * person and for the system, on documents of each kind of protection,
 * files, boxes, what "/" and /tmp hold and the FAT volume /boot
 * (lxtest acc: no MISMATCH line)
 */
LOCAL void test_doc_acc( void )
{
	static CONST char *const w[] = { "lxtest", "acc", "/tmp/kd_own", "/tmp/kd_oth", "/tmp/kd_pub",
		"/tmp/kd_ro", "/tmp/kd_wo", "/tmp/kd_sys", "/tmp/kd_fig", "/tmp/kd_srcA", "/tmp", "/",
		"/boot", LXTEST, "/tmp/ktbpk.bpk" };
	static CONST char *const sh[] = { "lxtest", "asrun", KD_BB, "sh", "-c",
		"for f in / /* /home/* /tmp/*; do " KD_LX " acc \"$f\" </dev/null | " KD_BB " grep -v 'acc done'; done; echo sh done" };
	static UB b[65536];
	INT	out, in;
	ID	pid;

	NEED_PROG();
	KT_ASSERT_EQ(dc_run(dc_c1, w, sizeof(w) / sizeof(w[0]), b, sizeof(b)), 0);
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "acc done 0"));
	KT_ASSERT_EQ(dc_run(NULL, w, sizeof(w) / sizeof(w[0]), b, sizeof(b)), 0);
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "acc done 0"));
	if ( fs_stat(KD_BB, (T_FSTAT *)b) < EX_OK || fs_stat(KD_LX, (T_FSTAT *)b) < EX_OK ) return;
	run_ms = 120000;
	pid = dc_spawn(dc_c1, LXTEST, sh, 6, FALSE, &out, &in);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		(void)dc_end(pid, out, in, b, sizeof(b), "acc of the tree");
		KT_ASSERT(s_has(b, s_len((CONST char *)b), "sh done"));
		KT_ASSERT(!s_has(b, s_len((CONST char *)b), "MISMATCH"));
	}
	run_ms = 5000;
}

/* A document read whole by lxtest (read, pread, lseek, mmap), cat, dd, hexdump and Bun, as each reads a file */
LOCAL void test_doc_read( void )
{
	static CONST char *const rd[] = { "lxtest", "docrd", "/tmp/kd_own" };
	static CONST char *const rf[] = { "lxtest", "docrd", "/tmp/kd_fig" };
	static CONST char *const ro[] = { "lxtest", "docrd", "/tmp/kd_oth" };
	static CONST char *const rb[] = { "lxtest", "docrd", "/tmp/ktbpk.bpk" };
	static CONST char *const bb[] = { "lxtest", "asrun", KD_BB, "sh", "-c",
		"B=" KD_BB "; $B cat /tmp/kd_own; echo; $B dd if=/tmp/kd_own bs=7 2>/dev/null | $B wc -c; "
		"$B hexdump -C /tmp/kd_own | $B head -2; echo bb done" };
	static CONST char *const bun[] = { "lxtest", "asrun", KD_BUN, "-e",
		"const fs=require('fs');const p='/tmp/kd_own';const a=fs.readFileSync(p,'utf8');"
		"const b=await fs.promises.readFile(p,'utf8');const c=await Bun.file(p).text();"
		"console.log('bun',a.length,a===b&&b===c,a.includes('ktdoc one'));"
		"try{fs.writeFileSync('/tmp/kd_pub','x');console.log('bun wrote')}catch(e){console.log('bun',e.code)}"
		"try{const k=fs.readFileSync('/tmp/ktbpk.bpk');const t=await Bun.file('/tmp/ktbpk.bpk').arrayBuffer();"
		"console.log('bun bpk',k.length,t.byteLength)}catch(e){console.log('bun bpk error',e.code,e.errno,e.message)}" };
	static UB b[8192];
	char	want[48];
	INT	out, in;
	ID	pid;

	NEED_PROG();
	KT_ASSERT_EQ(dc_run(dc_c1, rd, 3, b, sizeof(b)), 0);
	knl_memset(want, 0, sizeof(want));
	{
		INT	n = s_len(DOC_A), i = 0, k;
		char	d[12];

		for ( k = 0; n > 0 || k == 0; n /= 10 ) d[k++] = (char)( '0' + n % 10 );
		knl_memcpy(want, "docrd ok ", 9);
		i = 9;
		while ( k > 0 ) want[i++] = d[--k];
	}
	KT_ASSERT(s_has(b, s_len((CONST char *)b), want));
	KT_ASSERT_EQ(dc_run(dc_c1, rf, 3, b, sizeof(b)), 0);
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docrd ok"));
	(void)dc_run(dc_c1, ro, 3, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docrd open -13"));
	if ( dc_has_bpk ) {
		(void)dc_run(dc_c1, rb, 3, b, sizeof(b));
		KT_ASSERT(s_has(b, s_len((CONST char *)b), "docrd ok"));
	}
	if ( fs_stat(KD_BB, (T_FSTAT *)b) >= EX_OK ) {
		pid = dc_spawn(dc_c1, LXTEST, bb, 6, FALSE, &out, &in);
		KT_ASSERT(pid > 0);
		if ( pid > 0 ) {
			(void)dc_end(pid, out, in, b, sizeof(b), "busybox");
			KT_ASSERT(s_has(b, s_len((CONST char *)b), "ktdoc one"));
			KT_ASSERT(s_has(b, s_len((CONST char *)b), "3c 74 61 64"));	/* "<tad" */
			KT_ASSERT(s_has(b, s_len((CONST char *)b), "bb done"));
		}
	}
	if ( fs_stat(BUN, (T_FSTAT *)b) >= EX_OK && ldso_ready() ) {
		KT_ASSERT(copy_file("/boot/libstdc++.so.6", "/lib/libstdc++.so.6") >= EX_OK);
		KT_ASSERT(copy_file("/boot/libgcc_s.so.1", "/lib/libgcc_s.so.1") >= EX_OK);
		KT_ASSERT(copy_file(BUN, KD_BUN) >= EX_OK);
		KT_ASSERT(fs_chmod(KD_BUN, 0755) >= EX_OK);
		run_ms = 120000;
		pid = dc_spawn(dc_c1, LXTEST, bun, 5, FALSE, &out, &in);
		KT_ASSERT(pid > 0);
		if ( pid > 0 ) {
			(void)dc_end(pid, out, in, b, sizeof(b), "bun");
			KT_ASSERT(s_has(b, s_len((CONST char *)b), "true true"));
			KT_ASSERT(s_has(b, s_len((CONST char *)b), "bun EACCES"));
		}
		run_ms = 5000;
	}
}

/*
 * A document written: its text put back at the close when it is xmlTAD
 * (and the time it was updated moved only when the text changed); not
 * put back, the close EINVAL, when it is not (fsync too); EACCES for one
 * the protection or the kind of record 0 keeps from being written; EBUSY
 * at the open when a window shows it, and at the close when record 0 was
 * changed by another since the open; a process ended while writing
 * leaves it as it was
 */
LOCAL void test_doc_write( void )
{
	static CONST char *const wB[] = { "lxtest", "docwr", "/tmp/kd_own", "/tmp/kd_srcB" };
	static CONST char *const wBad[] = { "lxtest", "docwr", "/tmp/kd_own", "/tmp/kd_srcBad" };
	static CONST char *const wBads[] = { "lxtest", "docwr", "/tmp/kd_own", "/tmp/kd_srcBad", "s" };
	static CONST char *const wro[] = { "lxtest", "docwr", "/tmp/kd_ro", "/tmp/kd_srcB" };
	static CONST char *const wsys[] = { "lxtest", "docwr", "/tmp/kd_sys", "/tmp/kd_srcB" };
	static CONST char *const wpub[] = { "lxtest", "docwr", "/tmp/kd_pub", "/tmp/kd_srcB" };
	static CONST char *const wait[] = { "lxtest", "docwait", "/tmp/kd_own", "/tmp/kd_srcA" };
	static CONST char *const half[] = { "lxtest", "docwait", "/tmp/kd_own", "/tmp/kd_srcBad" };
	static UB b[4096];
	char	json[160], us[TS_UUID_STRLEN + 1];
	T_OBCRE	c;
	TS_UUID	win;
	T_TAD	*doc = NULL;
	D	t0;
	INT	out, in;
	ID	pid, k;

	NEED_PROG();
	KT_ASSERT(dc_store_says(&dc_own, "ktdoc one"));	/* the desktop has read it */
	t0 = dc_updated(&dc_own);
	(void)dc_run(dc_c1, wB, 4, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr close 0"));
	KT_ASSERT(dc_rec_is(&dc_own, DOC_B));
	KT_ASSERT(dc_updated(&dc_own) > t0);
	KT_ASSERT_ER(om_rea_doc(&dc_own, 0, NULL, &doc), E_OK);	/* read as an application reads it */
	if ( doc != NULL ) tad_free(doc);
	KT_ASSERT(dc_store_says(&dc_own, "written by lx"));	/* and the desktop reads it again */

	/* the same text again: nothing written, the time kept */
	t0 = dc_updated(&dc_own);
	(void)dc_run(dc_c1, wB, 4, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr close 0"));
	KT_ASSERT_EQ(dc_updated(&dc_own), t0);

	/* a link written in and taken out again: the count of what it names follows */
	{
		static CONST char *const wL[] = { "lxtest", "docwr", "/tmp/kd_own", "/tmp/kd_srcL" };
		static char	l[256];
		CONST char	*h = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ktdoc link "
				     "<link id=\"";
		CONST char	*t = "_0.xtad\" name=\"kd_fig\"/></p></document></tad>";
		INT		i = 0, j, r0 = dc_refs(&dc_fig);

		ts_uuid_text(&dc_fig, us);
		for ( j = 0; h[j] != 0; j++ ) l[i++] = h[j];
		for ( j = 0; us[j] != 0; j++ ) l[i++] = us[j];
		for ( j = 0; t[j] != 0; j++ ) l[i++] = t[j];
		l[i] = 0;
		dc_file("/tmp/kd_srcL", l);
		(void)dc_run(dc_c1, wL, 4, b, sizeof(b));
		KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr close 0"));
		KT_ASSERT_EQ(dc_refs(&dc_fig), r0 + 1);
		(void)dc_run(dc_c1, wB, 4, b, sizeof(b));
		KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr close 0"));
		KT_ASSERT_EQ(dc_refs(&dc_fig), r0);
		KT_ASSERT(dc_rec_is(&dc_own, DOC_B));
		(void)fs_unlink("/tmp/kd_srcL");
	}

	/* not xmlTAD: refused at the close and at fsync, the record as it was */
	(void)dc_run(dc_c1, wBad, 4, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr close -22"));
	KT_ASSERT(dc_rec_is(&dc_own, DOC_B));
	(void)dc_run(dc_c1, wBads, 5, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr sync -22"));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr close -22"));
	KT_ASSERT(dc_rec_is(&dc_own, DOC_B));

	/* kept from being written: read only, record 0 not xmlTAD, another's */
	(void)dc_run(dc_c1, wro, 4, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr open -13"));
	(void)dc_run(dc_c1, wsys, 4, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr open -13"));
	(void)dc_run(dc_c1, wpub, 4, b, sizeof(b));
	KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr open -13"));

	/* a window shows it: an application has it open */
	ts_uuid_text(&dc_own, us);
	knl_memset(json, 0, sizeof(json));
	{
		CONST char *h = "{\"rect\":[0,0,40,40],\"attr\":0,\"hidden\":1,\"shows\":\"";
		INT	i = 0, j;

		for ( j = 0; h[j] != 0; j++ ) json[i++] = h[j];
		for ( j = 0; us[j] != 0; j++ ) json[i++] = us[j];
		json[i++] = '"';
		json[i++] = '}';
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"kd window";
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	if ( ob_cre_obj(&c, &win) >= E_OK ) {
		(void)dc_run(dc_c1, wB, 4, b, sizeof(b));
		KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwr open -16"));
		(void)ob_del_obj(&win);

		/* and a window opened on it between the open and the close */
		pid = dc_spawn(dc_c1, LXTEST, wait, 4, TRUE, &out, &in);
		KT_ASSERT(pid > 0);
		if ( pid > 0 ) {
			KT_ASSERT(dc_until(out, b, sizeof(b), "docwait wrote", 5000));
			KT_ASSERT(ob_cre_obj(&c, &win) >= E_OK);
			(void)fs_write(in, (CONST UB *)"c", 1);
			(void)dc_end(pid, out, in, b, sizeof(b), "docwait");
			KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwait close -16"));
			KT_ASSERT(dc_rec_is(&dc_own, DOC_B));
			(void)ob_del_obj(&win);
		}
	} else {
		tm_printf((UB *)"lx: no window made: EBUSY of a window not tried\n");
	}

	/* changed by another between the open and the close */
	pid = dc_spawn(dc_c1, LXTEST, wait, 4, TRUE, &out, &in);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(dc_until(out, b, sizeof(b), "docwait wrote", 5000));
		k = ob_opn_obj(&dc_own, OB_OP_WRITE);
		KT_ASSERT(k > 0);
		if ( k > 0 ) {
			KT_ASSERT_ER(ob_rpl_rec(k, 0, DOC_C, s_len(DOC_C)), E_OK);
			ob_cls_obj(k);
		}
		(void)fs_write(in, (CONST UB *)"c", 1);
		(void)dc_end(pid, out, in, b, sizeof(b), "docwait");
		KT_ASSERT(s_has(b, s_len((CONST char *)b), "docwait close -16"));
		KT_ASSERT(dc_rec_is(&dc_own, DOC_C));
	}

	/* ended while writing: as it was */
	pid = dc_spawn(dc_c1, LXTEST, half, 4, TRUE, &out, &in);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(dc_until(out, b, sizeof(b), "docwait wrote", 5000));
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)dc_end(pid, out, in, b, sizeof(b), "docwait killed");
		KT_ASSERT(dc_rec_is(&dc_own, DOC_C));
	}
}

LOCAL BOOL	dc_ready;

/* The accounts, the documents and the files the other tests of lxdoc use */
LOCAL void test_doc_setup( void )
{
	NEED_PROG();
	dc_ready = dc_setup();
	if ( !dc_ready ) KT_SKIP("no store for the accounts and the objects");
}

LOCAL void test_doc_teardown( void )
{
	if ( !dc_ready ) KT_SKIP("nothing made");
	dc_teardown();
	dc_ready = FALSE;
}

/* The documents of the store as files (lxdoc) */
LOCAL void test_doc( void )
{
	KT_RUN(test_doc_setup);
	if ( dc_ready ) {
		KT_RUN(test_doc_acc);
		KT_RUN(test_doc_read);
		KT_RUN(test_doc_write);
	}
	KT_RUN(test_doc_teardown);
}

/* ---------------------------------------------------------------- block devices (design 5.10.18, 7.2.7) */

#define BLK_TEST_BYTES	( 4 * 1024 * 1024 )
#define BB_		BUSYBOX " "

/* An empty USB disk of the test machine (usb_disk2.img, usb_disk3.img: 4 MB, no partition), "/dev/<name>" */
LOCAL BOOL blk_find( char *path, INT max )
{
	T_LDEV		ld[32];
	T_BLKMEDIUM	m;
	UB		nm[L_DEVNM + 1];
	INT		n = tk_lst_dev(ld, 0, 32), i, k;

	for ( i = 0; i < n && i < 32; i++ ) {
		knl_memcpy(nm, ld[i].devnm, L_DEVNM);
		nm[L_DEVNM] = 0;
		if ( !knl_blk_is_disk(nm, "ud") || knl_blk_medium(nm, &m) < E_OK ) continue;
		if ( m.busy || m.nsub != 0 || m.nsect * 512 != BLK_TEST_BYTES ) continue;
		knl_memcpy(path, "/dev/", 5);
		for ( k = 0; nm[k] != 0 && 5 + k < max - 1; k++ ) path[5 + k] = (char)nm[k];
		path[5 + k] = 0;
		return TRUE;
	}
	return FALSE;
}

/* The words a, path and b one after another, as BusyBox's sh -c: run as the system or with crd */
LOCAL INT blk_sh( CONST T_OBCRD *crd, CONST char *a, CONST char *path, CONST char *b, UB *out, INT max,
		  INT *p_code )
{
	static char	cmd[2048];
	static CONST char *w[4];
	INT		n = 0, k;

	if ( crd != NULL ) {
		for ( k = 0; "read x; "[k] != 0; k++ ) cmd[n++] = "read x; "[k];
	}
	for ( k = 0; a[k] != 0 && n < (INT)sizeof(cmd) - 1; k++ ) cmd[n++] = a[k];
	for ( k = 0; path[k] != 0 && n < (INT)sizeof(cmd) - 1; k++ ) cmd[n++] = path[k];
	for ( k = 0; b[k] != 0 && n < (INT)sizeof(cmd) - 1; k++ ) cmd[n++] = b[k];
	cmd[n] = 0;
	w[0] = "busybox";
	w[1] = "sh";
	w[2] = "-c";
	w[3] = cmd;
	return ( crd != NULL ) ? cred_run(crd, BUSYBOX, w, 4, out, max, p_code)
			       : run_prog(BUSYBOX, w, 4, out, max, p_code);
}

/*
 * A medium put in as a block device file, through Linux's programs
 * (objfs.c, blkfile.c): stat says a block device of its bytes, and so
 * does the listing of /dev; the sizes asked by ioctl (BusyBox's
 * blockdev); bytes written from an offset and of a length that are no
 * whole sectors read back the same, the bytes around them kept; past its
 * end ENOSPC. Another opening the disk alone meanwhile makes the opening
 * to write EBUSY, reading still goes. A person not an administrator, and
 * the system's disk, are refused (EACCES). The disk is left as it was.
 */
LOCAL void test_blkdev( void )
{
	static UB	b[4096];
	static char	dev[24], sys[24];
	T_FSXSTAT	x;
	TS_UUID		u;
	T_OBCRD		*c;
	UB		d[16];
	ID		dd;
	INT		n, code, k;

	NEED_BUSYBOX();
	if ( !blk_find(dev, sizeof(dev)) ) KT_SKIP("no empty USB disk of 4 MB (usb_disk2.img)");
	tm_printf((UB *)"lx: blk: %s\n", dev);
	run_ms = 60000;

	/* stat by the kernel's call and by BusyBox, the ioctls */
	KT_ASSERT(fs_xstat(dev, &x) >= EX_OK);
	KT_ASSERT_EQ((INT)( x.st.mode & FS_IFMT ), FS_IFBLK);
	KT_ASSERT(x.st.size == BLK_TEST_BYTES);
	n = blk_sh(NULL, BB_ "stat -c 'blk stat %F %s' ", dev, "; " BB_ "ls -l /dev | " BB_ "grep -c '^b'",
		   b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "blk stat block special file 4194304\n"));
	n = blk_sh(NULL, "D=", dev, "; for o in --getsize64 --getss --getsz --flushbufs; do " BB_ "blockdev $o $D; done",
		   b, sizeof(b), &code);
	if ( s_has(b, n, "applet not found") ) {
		tm_printf((UB *)"lx: blk: no blockdev in BusyBox: the ioctls not run\n");
	} else {
		KT_ASSERT(s_has(b, n, "4194304\n512\n8192\n"));
		KT_ASSERT_EQ(code, 0);
	}

	/* 300000 bytes from byte 2331, the first 512 KB kept and put back after */
	n = blk_sh(NULL, "B=" BUSYBOX "; D=", dev,
		   "; $B dd if=$D of=/tmp/blk.orig bs=4096 count=128 2>/dev/null"
		   " && $B dd if=/dev/urandom of=/tmp/blk.r bs=1000 count=300 2>/dev/null"
		   " && $B dd if=/tmp/blk.r of=$D bs=777 seek=3 conv=notrunc,fsync 2>/dev/null && echo blk wrote"
		   " && $B dd if=$D of=/tmp/blk.b bs=777 skip=3 count=387 2>/dev/null"
		   " && a=$($B sha256sum < /tmp/blk.r) && c=$($B head -c 300000 /tmp/blk.b | $B sha256sum)"
		   " && [ \"$a\" = \"$c\" ] && echo blk same"
		   "; h1=$($B head -c 2331 /tmp/blk.orig | $B sha256sum); h2=$($B head -c 2331 $D | $B sha256sum)"
		   "; [ \"$h1\" = \"$h2\" ] && echo blk head kept"
		   "; t1=$($B dd if=/tmp/blk.orig bs=1 skip=302331 count=1000 2>/dev/null | $B sha256sum)"
		   "; t2=$($B dd if=$D bs=1 skip=302331 count=1000 2>/dev/null | $B sha256sum)"
		   "; [ \"$t1\" = \"$t2\" ] && echo blk tail kept"
		   "; $B dd if=/dev/zero of=$D bs=512 seek=8192 count=1 conv=notrunc 2>&1 | $B grep -o 'No space left on device'"
		   "; $B dd if=/tmp/blk.orig of=$D bs=4096 conv=notrunc,fsync 2>/dev/null"
		   "; o=$($B sha256sum < /tmp/blk.orig); p=$($B head -c 524288 $D | $B sha256sum)"
		   "; [ \"$o\" = \"$p\" ] && echo blk restored; $B rm -f /tmp/blk.*",
		   b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "blk wrote\n"));
	KT_ASSERT(s_has(b, n, "blk same\n"));
	KT_ASSERT(s_has(b, n, "blk head kept\n"));
	KT_ASSERT(s_has(b, n, "blk tail kept\n"));
	KT_ASSERT(s_has(b, n, "No space left on device\n"));
	KT_ASSERT(s_has(b, n, "blk restored\n"));

	/* another has the disk with its writing kept to itself: no opening to write, reading still */
	dd = tk_opn_dev((CONST UB *)dev + 5, TD_READ | TD_WEXCL);
	KT_ASSERT(dd > 0);
	n = blk_sh(NULL, BB_ "dd if=/dev/zero bs=512 count=1 conv=notrunc 2>&1 of=", dev, "", b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "Resource busy"));
	n = blk_sh(NULL, BB_ "dd of=/dev/null bs=512 count=1 2>/dev/null if=", dev, " && echo blk read", b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "blk read\n"));
	if ( dd > 0 ) tk_cls_dev(dd, 0);

	/* the system's disk: refused to an administrator all the same */
	knl_blk_disk_of(d, (INT)sizeof(d), (CONST UB *)CNF_OB_SYSVOL);
	knl_memcpy(sys, "/dev/", 5);
	for ( k = 0; d[k] != 0 && k < 15; k++ ) sys[5 + k] = (char)d[k];
	sys[5 + k] = 0;
	n = blk_sh(NULL, BB_ "dd of=/dev/null bs=512 count=1 2>&1 if=", sys, "", b, sizeof(b), &code);
	KT_ASSERT(s_has(b, n, "Permission denied"));
	KT_ASSERT(code != 0);

	/* a person not an administrator */
	pw_drop_named("selfblk");
	if ( knl_ob_user_make((CONST UB *)"selfblk", (CONST UB *)"ktest-sb1", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	if ( c != NULL ) {
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-sb1", c), E_OK);
		n = blk_sh(c, "exec 3< ", dev, " && echo blk opened", b, sizeof(b), &code);
		KT_ASSERT(s_has(b, n, "Permission denied"));
		KT_ASSERT(code != 0);
		Kfree(c);
	}
	(void)knl_ob_user_drop(&u);
	(void)knl_usres_drop(&u, TRUE);
	run_ms = 5000;
}

/* ---------------------------------------------------------------- the development on TessronOS (design 12.2.3) */

#define SELFDEV_GIT	"/boot/selfdev-git.sh"
#define SELFDEV_BUILD	"/boot/selfdev-build.sh"
#define SELFDEV_TC	"/boot/selfdev-tc.tpk"
#define SELFDEV_SDW	"/boot/selfdev-sdwrite.py"
#define SELFDEV_HOME	"/USERS/selfdev"
#define SELFDEV_DIR	"/tmp/selfdev-boot"
#define SELFDEV_SUMS	SELFDEV_HOME "/selfdev-sums.txt"

/* The lines of a file on the console, each after the prefix */
LOCAL void file_lines( CONST char *path, CONST char *prefix )
{
	static UB	f[4096];
	UB		line[256];
	INT		fd = fs_open(path, O_RDONLY), r, i, k = 0;

	if ( fd < 0 ) {
		tm_printf((UB *)"%s(no %s)\n", prefix, path);
		return;
	}
	while ( ( r = fs_read(fd, f, sizeof(f)) ) > 0 ) {
		for ( i = 0; i < r; i++ ) {
			if ( f[i] == '\n' || k == (INT)sizeof(line) - 1 ) {
				line[k] = 0;
				tm_printf((UB *)"%s%s\n", prefix, line);
				k = 0;
			} else {
				line[k++] = f[i];
			}
		}
	}
	fs_close(fd);
}

/*
 * What a person does to develop TessronOS on TessronOS (tools/lx/
 * selfdev_test.sh makes the files): the Linux programs of the build put in
 * by tools/lx/devsetup.sh as an administrator runs it (lxpkg from the
 * test mirror); then, as a person of their own whose own object is
 * SELFDEV_HOME, git there (selfdev-git.sh: clone of a bare repository,
 * status, commit, log, diff, CRLF kept with core.autocrlf=false, push);
 * the toolchain's package installed; the kernel of QEMU virt made there by
 * make (selfdev-build.sh), its objects summed and the sums said on the
 * console ("lx: lxdev sum ...") for selfdev_test.sh cmp to compare with
 * the build machine's. When the test machine has an empty USB disk
 * (USBQ=1), tools/sdwrite.py (make sd SD=/dev/...) writes an image to it
 * and reads it back, and refuses the system's disk.
 */
LOCAL void test_selfdev( void )
{
	static CONST char *const ws[] = { "busybox", "sh", "-c",
		"LXPKG=/boot/LXPKG.ELF " BUSYBOX " sh /boot/devsetup.sh -m " LXM };
	static CONST char *const wc[] = { "busybox", "sh", "-c",
		"B=" BUSYBOX "; $B mkdir -p " SELFDEV_DIR " && cd /boot && $B cp selfdev-git.sh selfdev-build.sh"
		" selfdev-bare.tar selfdev-src.tgz selfdev-rumpnet.o " SELFDEV_DIR " && $B chmod -R a+rX " SELFDEV_DIR };
	static CONST char *const wr[] = { "busybox", "rm", "-rf", SELFDEV_DIR };
	static CONST char *wg[] = { "bash", SELFDEV_DIR "/selfdev-git.sh", SELFDEV_HOME };
	static CONST char *wb[] = { "bash", SELFDEV_DIR "/selfdev-build.sh", SELFDEV_HOME, "4" };
	static UB	b[16384];
	T_FSTAT		st;
	TS_UUID		u, own, at, top;
	T_OBCRD		*c;
	SYSTIM		t0;
	BOOL		tc = FALSE;
	static char	dev[24], sys[24];
	UB		d[16];
	INT		n, code, k;

	if ( fs_stat(SELFDEV_GIT, &st) < EX_OK ) KT_SKIP("no " SELFDEV_GIT " (make SELFDEV_TEST=...)");
	NEED_BUSYBOX();
	NEED_LXPKG();
	lib_copies_gone();

	/* the programs of the build, by the script a person runs */
	run_ms = 1800000;
	(void)tk_get_otm(&t0);
	n = run_prog(BUSYBOX, ws, 4, b, sizeof(b), &code);
	tm_printf((UB *)"lx: lxdev: devsetup.sh took %d ms\n", ms_since(&t0));
	KT_ASSERT_EQ(code, 0);
	KT_ASSERT(fs_stat("/bin/make", &st) >= EX_OK);
	KT_ASSERT(fs_stat("/bin/bash", &st) >= EX_OK);
	KT_ASSERT(fs_stat("/bin/python3", &st) >= EX_OK);
	KT_ASSERT(fs_stat("/bin/flock", &st) >= EX_OK);
	KT_ASSERT(fs_stat("/bin/git", &st) >= EX_OK);
	/* with the system's commands (CMDS=1) the GNU ones of the same names go aside */
	if ( fs_stat("/bin/tsh", &st) >= EX_OK ) {
		KT_ASSERT(fs_stat("/lib/lxpkg/bin/tar", &st) >= EX_OK);
		KT_ASSERT(fs_stat("/lib/lxpkg/bin/grep", &st) >= EX_OK);
		KT_ASSERT(s_has(b, n, "/bin/tar is the system's command: it is kept, the package's goes to /lib/lxpkg/bin\n"));
	}

	/* the files of the test where a person reads them: /boot is the system's */
	(void)run_prog(BUSYBOX, wc, 4, b, sizeof(b), &code);
	KT_ASSERT_EQ(code, 0);

	/* a person and their own object */
	pw_drop_named("selfdev");
	if ( knl_ob_user_make((CONST UB *)"selfdev", (CONST UB *)"ktest-sd1", FALSE, &u) < E_OK ) {
		KT_SKIP("no store for an account");
	}
	c = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(c != NULL);
	if ( c == NULL ) goto out;
	KT_ASSERT_ER(knl_usres_ready(&u, &own), E_OK);
	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-sd1", c), E_OK);
	KT_ASSERT(knl_objfs_obj_of(SELFDEV_HOME, &at) >= EX_OK && ts_uuid_cmp(&at, &own) == 0);

	/* git there */
	run_ms = 600000;
	(void)tk_get_otm(&t0);
	n = cred_run(c, "/bin/bash", wg, 3, b, sizeof(b), &code);
	tm_printf((UB *)"lx: lxdev: git took %d ms\n", ms_since(&t0));
	KT_ASSERT_EQ(code, 0);
	KT_ASSERT(s_has(b, n, "selfdev: cloned 2 commits autocrlf false\n"));
	KT_ASSERT(s_has(b, n, "selfdev: status  M README\n"));
	KT_ASSERT(s_has(b, n, "selfdev: status ?? crlf.txt\n"));
	KT_ASSERT(s_has(b, n, "selfdev: log 3\n"));
	KT_ASSERT(s_has(b, n, "selfdev: last changed on TessronOS\n"));
	KT_ASSERT(s_has(b, n, "selfdev: diffstat 2 files changed, 3 insertions(+)\n"));
	KT_ASSERT(s_has(b, n, "selfdev: diffline +changed on TessronOS\n"));
	KT_ASSERT(s_has(b, n, "selfdev: crlf lineone\\r\\nlinetwo\\r\\n\n"));
	KT_ASSERT(s_has(b, n, "selfdev: status after 0\n"));
	KT_ASSERT(s_has(b, n, "selfdev: pushed 3\n"));
	KT_ASSERT(s_has(b, n, "selfdev: git done\n"));

	/* an image to a medium put in, as make sd SD=/dev/... does */
	if ( fs_stat(SELFDEV_SDW, &st) >= EX_OK && blk_find(dev, sizeof(dev)) ) {
		knl_blk_disk_of(d, (INT)sizeof(d), (CONST UB *)CNF_OB_SYSVOL);
		knl_memcpy(sys, "/dev/", 5);
		for ( k = 0; d[k] != 0 && k < 15; k++ ) sys[5 + k] = (char)d[k];
		sys[5 + k] = 0;
		run_ms = 300000;
		n = blk_sh(NULL, BB_ "dd if=/dev/urandom of=/tmp/sdw.img bs=4096 count=300 2>/dev/null"
			   "; D=", dev, "; " BB_ "dd if=$D of=/tmp/sdw.org bs=4096 count=1024 2>/dev/null"
			   "; python3 " SELFDEV_SDW " --yes /tmp/sdw.img $D 2>&1"
			   "; echo no | python3 " SELFDEV_SDW " /tmp/sdw.img $D 2>&1"
			   "; " BB_ "dd if=/tmp/sdw.org of=$D bs=4096 conv=notrunc,fsync 2>/dev/null"
			   "; " BB_ "rm -f /tmp/sdw.img /tmp/sdw.org",
			   b, sizeof(b), &code);
		if ( n >= 0 && n < (INT)sizeof(b) ) b[n] = 0;
		tm_printf((UB *)"lx: lxdev: sdwrite %s\n", b);
		KT_ASSERT(s_has(b, n, "sdwrite: written and read back the same, SHA-256 "));
		KT_ASSERT(s_has(b, n, " (4194304 bytes)\n"));
		KT_ASSERT(s_has(b, n, "sdwrite: not written"));
		n = blk_sh(NULL, "python3 " SELFDEV_SDW " --yes /dev/null ", sys, " 2>&1", b, sizeof(b), &code);
		if ( n >= 0 && n < (INT)sizeof(b) ) b[n] = 0;
		tm_printf((UB *)"lx: lxdev: sdwrite system %s\n", b);
		KT_ASSERT(s_has(b, n, "an administrator opens it") || s_has(b, n, "is mounted: not written"));
		KT_ASSERT(code != 0);
	} else {
		tm_printf((UB *)"lx: lxdev: no empty USB disk: sdwrite not run\n");
	}

	/* the kernel made there with the toolchain's package */
	if ( fs_stat(SELFDEV_TC, &st) < EX_OK || fs_stat(SELFDEV_BUILD, &st) < EX_OK ) {
		tm_printf((UB *)"lx: lxdev: no " SELFDEV_TC ": the build not run\n");
		goto out;
	}
	(void)dt_prog_start();
	tchain_install(SELFDEV_TC, &top);
	tc = TRUE;
	run_ms = 3 * 3600 * 1000;
	(void)tk_get_otm(&t0);
	n = cred_run(c, "/bin/bash", wb, 4, b, sizeof(b), &code);
	tm_printf((UB *)"lx: lxdev: the build took %d ms\n", ms_since(&t0));
	KT_ASSERT(s_has(b, n, "selfdev: build rc 0 "));
	KT_ASSERT(s_has(b, n, "selfdev: build done\n"));
	KT_ASSERT_EQ(code, 0);
	file_lines(SELFDEV_SUMS, "lx: lxdev sum ");
out:
	run_ms = 5000;
	if ( tc ) KT_ASSERT_ER(dt_pkg_remove(&top, 0), E_OK);
	(void)run_prog(BUSYBOX, wr, 4, b, sizeof(b), &code);
	if ( c != NULL ) Kfree(c);
	(void)knl_ob_user_drop(&u);
	(void)knl_usres_drop(&u, TRUE);
}

EXPORT void ktest_lx( void )
{
	if ( lx_part("lxblk") ) {
		KT_RUN(test_blkdev);
		return;
	}
	if ( lx_part("lxfork") ) {		/* fork's copied pages, the offsets of a pipe */
		KT_RUN(test_fork);
		KT_RUN(test_prw);
		KT_RUN(test_forkrd);
		KT_RUN(test_hlink);
		KT_RUN(test_ronames);
		return;
	}
	if ( lx_part("lxdev") ) {
		KT_RUN(test_blkdev);
		KT_RUN(test_selfdev);
		return;
	}
	if ( lx_part("lxdoc") ) {
		test_doc();
		return;
	}
	if ( lx_part("lxnet") ) {
		KT_RUN(test_net_cmds);
		KT_RUN(test_net_set);
		KT_RUN(test_net_user);
		KT_RUN(test_net_ss);
		return;
	}
	if ( lx_part("lxcc") ) {
		KT_RUN(test_claude_md);
		return;
	}
	if ( lx_part("lxcmd") ) {
		KT_RUN(test_cmd_survey);
		KT_RUN(test_cmd_tty);
		return;
	}
	if ( lx_part("lxps") ) {
		KT_RUN(test_ps_proc);
		KT_RUN(test_fd_box);
		KT_RUN(test_fdclose);
		KT_RUN(test_free);
		KT_RUN(test_mounts);
		KT_RUN(test_dots);
		KT_RUN(test_timeout);
		KT_RUN(test_xlink_sh);
		KT_RUN(test_xlink_fs);
		KT_RUN(test_nice_pri);
		KT_RUN(test_nice);
		KT_RUN(test_prio_user);
		KT_RUN(test_klog);
		KT_RUN(test_tz);
		KT_RUN(test_hostname);
		KT_RUN(test_claude_md);
		KT_RUN(test_procstat);
		KT_RUN(test_pipe_ino);
		KT_RUN(test_pmap);
		return;
	}
	if ( lx_part("lxuid") ) {
		KT_RUN(test_uid);
		KT_RUN(test_passwd);
		KT_RUN(test_passwd_add);
		return;
	}
	if ( lx_part("lxthr") ) {
		KT_RUN(test_thread);
		KT_RUN(test_thread_many);
		return;
	}
	if ( lx_part("lxtty") ) {
		KT_RUN(test_tty_read);
		KT_RUN(test_tty_names);
		KT_RUN(test_epfile);
		KT_RUN(test_tty_keys);
		KT_RUN(test_bun_keys);
		return;
	}
	if ( lx_part("lxtc") ) {
		KT_RUN(test_tchain);
		return;
	}
	if ( lx_part("lxspn") ) {
		KT_RUN(test_chldwait);
		KT_RUN(test_chldwait_late);
		KT_RUN(test_spawn_many);
		return;
	}
	if ( lx_part("lxpfd") ) {
		KT_RUN(test_procfd);
		return;
	}
	if ( lx_part("lxlock") ) {
		KT_RUN(test_lock);
		KT_RUN(test_lock_layer);
		KT_RUN(test_link_alias);
		KT_RUN(test_alias_gone);
		KT_RUN(test_alias_num);
		KT_RUN(test_alias_speed);
		KT_RUN(test_stat_parts);
		KT_RUN(test_fifo);
		KT_RUN(test_shm);
		KT_RUN(test_devshm);
		KT_RUN(test_bb_lock);
		KT_RUN(test_py_lock);
		return;
	}
	if ( lx_part("lxdir") || lx_part("lxgit") || lx_part("lxlnk") || lx_part("lxpkg") ) {	/* these may be asked together */
		if ( lx_part("lxdir") || lx_part("lxlnk") ) KT_RUN(test_files);
		if ( lx_part("lxdir") ) KT_RUN(test_procfd);
		if ( lx_part("lxdir") ) KT_RUN(test_ftime);
		if ( lx_part("lxdir") ) KT_RUN(test_ftperm);
		if ( lx_part("lxdir") ) KT_RUN(test_dir_race);
		if ( lx_part("lxdir") ) KT_RUN(test_rm_rf);
		if ( lx_part("lxdir") ) KT_RUN(test_unlink_gone);
		if ( lx_part("lxdir") ) KT_RUN(test_close_race);
		if ( lx_part("lxdir") ) KT_RUN(test_prw);
		if ( lx_part("lxgit") ) KT_RUN(test_git);
		if ( lx_part("lxlnk") ) {
			KT_RUN(test_lnk);
			KT_RUN(test_lnk_bb);
			KT_RUN(test_lnk_psx);
		}
		if ( lx_part("lxpkg") ) {
			KT_RUN(test_lxpkg_bad);
			KT_RUN(test_lxpkg);
		}
		return;
	}
	KT_RUN(test_hello);
	KT_RUN(test_args);
	KT_RUN(test_exit);
	KT_RUN(test_auxv);
	KT_RUN(test_mem);
	KT_RUN(test_minaddr);
	KT_RUN(test_imgcode);
	KT_RUN(test_time);
	KT_RUN(test_uname);
	KT_RUN(test_tls);
	KT_RUN(test_file);
	KT_RUN(test_dir);
	KT_RUN(test_fmap);
	KT_RUN(test_bb_echo);
	KT_RUN(test_bb_uname);
	KT_RUN(test_bb_ls);
	KT_RUN(test_bb_wc);
	KT_RUN(test_bb_sh);
	KT_RUN(test_imgkept);
	KT_RUN(test_dyn_echo);
	KT_RUN(test_dyn_sh);
	KT_RUN(test_spawn);
	KT_RUN(test_spawn_code);
	KT_RUN(test_spawn_fail);
	KT_RUN(test_spawn_script);
	KT_RUN(test_pipespawn);
	KT_RUN(test_chldwait);
	KT_RUN(test_chldwait_late);
	KT_RUN(test_spawn_many);
	KT_RUN(test_fork);
	KT_RUN(test_forkexec);
	KT_RUN(test_from_native);
	KT_RUN(test_to_native);
	KT_RUN(test_to_native_exec);
	KT_RUN(test_bb_pipe);
	KT_RUN(test_sig);
	KT_RUN(test_sig_restart);
	KT_RUN(test_sig_suspend);
	KT_RUN(test_sig_stop);
	KT_RUN(test_thread);
	KT_RUN(test_thread_many);
	KT_RUN(test_chld);
	KT_RUN(test_ev);
	KT_RUN(test_epfile);
	KT_RUN(test_sfd);
	KT_RUN(test_ino);
	KT_RUN(test_uid);
	KT_RUN(test_passwd);
	KT_RUN(test_passwd_add);
	KT_RUN(test_files);
	KT_RUN(test_procfd);
	KT_RUN(test_ftime);
	KT_RUN(test_ftperm);
	KT_RUN(test_dir_race);
	KT_RUN(test_rm_rf);
	KT_RUN(test_close_race);
	KT_RUN(test_prw);
	KT_RUN(test_forkrd);
	KT_RUN(test_hlink);
	KT_RUN(test_ronames);
	KT_RUN(test_lock);
	KT_RUN(test_lock_layer);
	KT_RUN(test_link_alias);
	KT_RUN(test_alias_gone);
	KT_RUN(test_alias_num);
	KT_RUN(test_fifo);
	KT_RUN(test_shm);
	KT_RUN(test_devshm);
	KT_RUN(test_bb_lock);
	KT_RUN(test_fdpath);
	test_doc();
	KT_RUN(test_bun);
	KT_RUN(test_sock);
	KT_RUN(test_unix);
	KT_RUN(test_sock_host);
	KT_RUN(test_resolv);
	KT_RUN(test_bb_wget);
	KT_RUN(test_bun_net);
	KT_RUN(test_claude);
	KT_RUN(test_tchain);
	KT_RUN(test_blkdev);
	KT_RUN(test_selfdev);
	KT_RUN(test_bun_spawn);
	KT_RUN(test_bun_tls);
	KT_RUN(test_git);
	KT_RUN(test_rg);
	KT_RUN(test_tty_stty);
	KT_RUN(test_tty_read);
	KT_RUN(test_tty_names);
	KT_RUN(test_tty_keys);
	KT_RUN(test_bun_keys);
	KT_RUN(test_bash_jobs);
	KT_RUN(test_claude_tui);
	KT_RUN(test_lnk);
	KT_RUN(test_lnk_bb);
	KT_RUN(test_lnk_psx);
	KT_RUN(test_lxpkg_bad);
	KT_RUN(test_lxpkg);
	KT_RUN(test_ps_proc);
	KT_RUN(test_fd_box);
	KT_RUN(test_fdclose);
	KT_RUN(test_free);
	KT_RUN(test_mounts);
	KT_RUN(test_dots);
	KT_RUN(test_timeout);
	KT_RUN(test_xlink_sh);
	KT_RUN(test_xlink_fs);
	KT_RUN(test_net_cmds);
	KT_RUN(test_net_set);
	KT_RUN(test_net_user);
	KT_RUN(test_net_ss);
}
