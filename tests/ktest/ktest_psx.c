/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_psx.c
 *	The POSIX layer's foundation (design 5.8.6): pipes, descriptors
 *	handed to a child, the pseudo terminals and their line discipline,
 *	the object world as paths, signals, and a POSIX program
 *	(tests/uprog/psxtest.c, /boot/PSXTEST.ELF) started with all of them.
 *	Names as long as NAME_MAX (767 bytes) taken whole by a rename and
 *	one byte more refused, and an object whose name is longer than that
 *	shown shortened at a whole letter with "~N", opened by that name.
 */

#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/fs.h>
#include <ts/psx.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/sysdef.h>
#include <ts/tsfs.h>
#include <ts/tsfsjrnl.h>
#include "ktest.h"
#include "tstdlib.h"
#include "obj/obj.h"

#define PSXTEST		"/boot/PSXTEST.ELF"

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL s_eq( CONST UB *a, CONST char *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return ( b[n] == 0 );
}

/* Whether a contains b */
LOCAL BOOL s_has( CONST UB *a, INT n, CONST char *b )
{
	INT	i, k = s_len(b);

	for ( i = 0; i + k <= n; i++ ) {
		if ( s_eq(a + i, b, k) ) return TRUE;
	}
	return FALSE;
}

/* Everything readable from fd until its end or ms, into buf */
LOCAL INT read_all( INT fd, UB *buf, INT max, INT ms )
{
	T_FSPOLL p;
	INT	n = 0, r;

	while ( n < max - 1 ) {
		p.fd = fd;
		p.events = FS_POLL_IN;
		if ( fs_poll(&p, 1, ms) <= 0 ) break;
		r = fs_read(fd, buf + n, max - 1 - n);
		if ( r <= 0 ) break;
		n += r;
	}
	buf[n] = 0;
	return n;
}

/* ---------------------------------------------------------------- pipes */

LOCAL void test_pipe( void )
{
	INT	fd[2], n;
	UB	b[16];

	KT_ASSERT_ER(fs_pipe(fd), EX_OK);
	KT_ASSERT_EQ(fs_write(fd[1], "abc", 3), 3);
	n = fs_read(fd[0], b, sizeof(b));
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT(s_eq(b, "abc", 3));
	KT_ASSERT_ER(fs_close(fd[1]), EX_OK);
	KT_ASSERT_EQ(fs_read(fd[0], b, sizeof(b)), 0);	/* no end writes: the end of the file */
	KT_ASSERT_ER(fs_close(fd[0]), EX_OK);
}

/* A second descriptor shares the open file: the pipe ends only when both are closed */
LOCAL void test_dup( void )
{
	INT	fd[2], w2;
	UB	b[8];

	KT_ASSERT_ER(fs_pipe(fd), EX_OK);
	w2 = fs_dup(fd[1]);
	KT_ASSERT(w2 >= 0);
	KT_ASSERT_ER(fs_close(fd[1]), EX_OK);
	KT_ASSERT_EQ(fs_write(w2, "x", 1), 1);
	KT_ASSERT_EQ(fs_read(fd[0], b, sizeof(b)), 1);
	KT_ASSERT_ER(fs_close(w2), EX_OK);
	KT_ASSERT_EQ(fs_read(fd[0], b, sizeof(b)), 0);
	fs_close(fd[0]);
}

/* ---------------------------------------------------------------- the object world */

LOCAL void test_paths( void )
{
	T_FSXSTAT x;
	INT	fd, n;
	UB	b[32];

	KT_ASSERT_ER(fs_xstat("/", &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & FS_IFMT, FS_IFDIR);
	KT_ASSERT_ER(fs_xstat("/bin", &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & FS_IFMT, FS_IFDIR);
	KT_ASSERT_ER(fs_xstat("/home/BTRON", &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & FS_IFMT, FS_IFDIR);
	KT_ASSERT_ER(fs_xstat("/tmp", &x), EX_OK);
	KT_ASSERT(fs_xstat("/no such name", &x) == EX_NOENT);

	/* a file made in tmp, read back, renamed and removed */
	fd = fs_open("/tmp/ktest psx.txt", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	KT_ASSERT_EQ(fs_write(fd, "hello\n", 6), 6);
	KT_ASSERT_EQ(fs_lseek(fd, 0, SEEK_SET_), 0);
	n = fs_read(fd, b, sizeof(b));
	KT_ASSERT_EQ(n, 6);
	KT_ASSERT(s_eq(b, "hello\n", 6));
	fs_close(fd);
	KT_ASSERT_ER(fs_xstat("/tmp/ktest psx.txt", &x), EX_OK);
	KT_ASSERT_EQ(x.st.size, 6);
	KT_ASSERT_ER(fs_rename("/tmp/ktest psx.txt", "/tmp/改名した.txt"), EX_OK);
	KT_ASSERT_ER(fs_xstat("/tmp/改名した.txt", &x), EX_OK);
	KT_ASSERT_ER(fs_unlink("/tmp/改名した.txt"), EX_OK);
	KT_ASSERT(fs_xstat("/tmp/改名した.txt", &x) == EX_NOENT);
}

/* ---------------------------------------------------------------- an open file kept open */

#define KEPT_WRITES	200

/*
 * The log the object open as fd is written through: the block volume of
 * its native volume (knl_tsfs_bvol_of), 0 when it has none
 */
LOCAL ID log_of( INT fd )
{
	TS_UUID	u;
	ID	vol;

	if ( knl_objfs_fd_uuid(fd, &u) < EX_OK ) return 0;
	vol = knl_obfile_vol_of(&u);
	if ( vol <= 0 ) return 0;
	vol = knl_tsfs_bvol_of(vol);
	return ( vol > 0 ) ? vol : 0;
}

/* What the log of that volume is doing (zero when it cannot be had) */
LOCAL void log_ref( ID vol, T_TSFSJRNL *j )
{
	knl_memset(j, 0, sizeof(*j));
	(void)ts_jrnl_ref(vol, j);
}

/*
 * A file of tmp open for writing keeps its object open until its last
 * descriptor is closed (objfs.c): many small writes do not wait for
 * the log to reach the medium (ts_jrnl_durable, counted as the log's
 * waits), which an open and close for each would; how often the
 * checkpointer writes the ring meanwhile is not theirs to say. A
 * descriptor made by fs_dup goes on writing after the first is closed;
 * fsync answers; what was written reads back; and a file taken out of
 * its box while open is still written and read through the descriptor,
 * and is gone after it.
 */
LOCAL void test_kept_open( void )
{
	T_FSXSTAT x;
	UB	b[16];
	T_TSFSJRNL j0, j1;
	SYSTIM	t0, t1;
	INT	fd, fd2, i, n;
	ID	lv;
	BOOL	same = TRUE;

	fd = fs_open("/tmp/ktest kept.txt", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	lv = log_of(fd);
	KT_ASSERT(lv > 0);
	log_ref(lv, &j0);
	tk_get_tim(&t0);
	for ( i = 0; i < KEPT_WRITES; i++ ) {
		if ( fs_write(fd, "0123456789", 10) != 10 ) same = FALSE;
	}
	tk_get_tim(&t1);
	log_ref(lv, &j1);
	KT_ASSERT(same);
	tm_printf((UB *)"  PSX %d writes of 10 bytes to tmp: %d ms, %d transactions, the ring waited for %d times,"
		  " written %d times (ring %d of %d used before); the longest gate %d us\n",
		  KEPT_WRITES, (INT)( t1.lo - t0.lo ), (INT)( j1.closed - j0.closed ), (INT)( j1.waits - j0.waits ),
		  (INT)( j1.batches - j0.batches ), (INT)j0.used, (INT)j0.blocks, (INT)j1.gate_max);
	/* the writes do not wait for the ring: what the checkpointer writes meanwhile is not theirs */
	KT_ASSERT(j1.waits - j0.waits < KEPT_WRITES / 10);
	KT_ASSERT_ER(fs_fsync(fd), EX_OK);

	/* a second descriptor of the same open file outlives the first */
	fd2 = fs_dup(fd);
	KT_ASSERT(fd2 >= 0);
	KT_ASSERT_ER(fs_close(fd), EX_OK);
	if ( fd2 >= 0 ) {
		KT_ASSERT_EQ(fs_write(fd2, "END\n", 4), 4);
		KT_ASSERT_EQ(fs_lseek(fd2, 0, SEEK_SET_), 0);
		n = fs_read(fd2, b, 10);
		KT_ASSERT_EQ(n, 10);
		KT_ASSERT(s_eq(b, "0123456789", 10));
		KT_ASSERT_ER(fs_close(fd2), EX_OK);
	}
	KT_ASSERT_ER(fs_xstat("/tmp/ktest kept.txt", &x), EX_OK);
	KT_ASSERT_EQ(x.st.size, KEPT_WRITES * 10 + 4);

	/* taken out of tmp while open: still the descriptor's, gone after it */
	fd = fs_open("/tmp/ktest kept.txt", O_RDWR);
	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	KT_ASSERT_EQ(fs_write(fd, "ab", 2), 2);
	KT_ASSERT_ER(fs_unlink("/tmp/ktest kept.txt"), EX_OK);
	KT_ASSERT(fs_xstat("/tmp/ktest kept.txt", &x) == EX_NOENT);
	KT_ASSERT_EQ(fs_lseek(fd, 0, SEEK_SET_), 0);
	KT_ASSERT_EQ(fs_write(fd, "cd", 2), 2);
	KT_ASSERT_EQ(fs_lseek(fd, 0, SEEK_SET_), 0);
	n = fs_read(fd, b, 4);
	KT_ASSERT_EQ(n, 4);
	KT_ASSERT(s_eq(b, "cd23", 4));
	KT_ASSERT_ER(fs_close(fd), EX_OK);
	KT_ASSERT(fs_xstat("/tmp/ktest kept.txt", &x) == EX_NOENT);
}

/* ---------------------------------------------------------------- writers after the end at once */

#define APD_TASKS	2
#define APD_WRITES	300
#define APD_LEN		16		/* "T<task> <number 5>" and dots, then a new line */
#define APD_PATH	"/tmp/ktest append.txt"

LOCAL ID	apd_sem;
LOCAL CONST char *apd_path = APD_PATH;
LOCAL INT	apd_bad[APD_TASKS];

/* One writer: its own open file of the same file, O_APPEND, one line a write */
LOCAL void apd_task( INT stacd, void *exinf )
{
	UB	b[APD_LEN];
	INT	fd, i, k, v;

	(void)exinf;
	fd = fs_open(apd_path, O_WRONLY | O_APPEND);
	if ( fd < 0 ) {
		apd_bad[stacd] = APD_WRITES;
	} else {
		for ( i = 0; i < APD_WRITES; i++ ) {
			b[0] = (UB)'T';
			b[1] = (UB)( '0' + stacd );
			b[2] = (UB)' ';
			for ( k = 7, v = i; k >= 3; k--, v /= 10 ) b[k] = (UB)( '0' + v % 10 );
			for ( k = 8; k < APD_LEN - 1; k++ ) b[k] = (UB)'.';
			b[APD_LEN - 1] = (UB)'\n';
			if ( fs_write(fd, b, APD_LEN) != APD_LEN ) apd_bad[stacd]++;
			if ( ( i & 15 ) == 0 ) tk_dly_tsk(1);	/* the other writer comes between */
		}
		if ( fs_close(fd) != EX_OK ) apd_bad[stacd]++;
	}
	tk_sig_sem(apd_sem, 1);
	tk_exd_tsk();
}

/*
 * Two tasks write lines to the same file at once, each through an open
 * file of its own made with O_APPEND (objfs.c, design 7.3): the end is
 * taken with each write under the volume's lock, so the file holds
 * every line of both, whole, each task's in the order it wrote them.
 * The same on FAT (/boot), where each open file keeps the size the
 * other ones make (fatfs.c ofile_follow), and the end each one's
 * lseek(SEEK_END) and fstat see after is the file's.
 */
LOCAL void append_on( CONST char *path );

LOCAL void test_append_at_once( void )
{
	append_on(APD_PATH);
	append_on("/boot/KTAPD.TXT");
}

LOCAL void append_on( CONST char *path )
{
	T_CSEM	csem;
	T_CTSK	ctsk;
	T_FSXSTAT x;
	UB	*all;
	INT	fd, i, n, t, num, k;
	INT	next[APD_TASKS];
	BOOL	whole = TRUE;
	ID	id;

	apd_path = path;
	tm_printf((UB *)"psx: append on %s\n", path);
	fd = fs_open(path, O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	/* this one stays open while the others append: its size follows theirs */
	KT_ASSERT_EQ(fs_lseek(fd, 0, SEEK_END_), 0);
	csem.exinf = NULL;
	csem.sematr = TA_TFIFO;
	csem.isemcnt = 0;
	csem.maxsem = APD_TASKS;
	apd_sem = tk_cre_sem(&csem);
	KT_ASSERT(apd_sem > 0);
	if ( apd_sem <= 0 ) return;
	for ( i = 0; i < APD_TASKS; i++ ) {
		apd_bad[i] = 0;
		next[i] = 0;
		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = (FP)apd_task;
		ctsk.itskpri = KT_PRI_MAIN;
		ctsk.stksz   = 16384;
		ctsk.assprc  = 0;
		id = tk_cre_tsk(&ctsk);
		KT_ASSERT(id > 0);
		if ( id > 0 ) KT_ASSERT_ER(tk_sta_tsk(id, i), E_OK);
	}
	for ( i = 0; i < APD_TASKS; i++ ) {
		KT_ASSERT_ER(tk_wai_sem(apd_sem, 1, 60000), E_OK);
	}
	tk_del_sem(apd_sem);
	for ( i = 0; i < APD_TASKS; i++ ) KT_ASSERT_EQ(apd_bad[i], 0);

	KT_ASSERT_EQ(fs_lseek(fd, 0, SEEK_END_), APD_TASKS * APD_WRITES * APD_LEN);
	KT_ASSERT_ER(fs_fxstat(fd, &x), EX_OK);
	KT_ASSERT_EQ(x.st.size, APD_TASKS * APD_WRITES * APD_LEN);
	KT_ASSERT_ER(fs_close(fd), EX_OK);
	KT_ASSERT_ER(fs_xstat(path, &x), EX_OK);
	KT_ASSERT_EQ(x.st.size, APD_TASKS * APD_WRITES * APD_LEN);
	all = (UB *)Kmalloc(APD_TASKS * APD_WRITES * APD_LEN);
	KT_ASSERT(all != NULL);
	fd = fs_open(path, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( all != NULL && fd >= 0 ) {
		n = 0;
		while ( n < APD_TASKS * APD_WRITES * APD_LEN ) {
			k = fs_read(fd, all + n, APD_TASKS * APD_WRITES * APD_LEN - n);
			if ( k <= 0 ) break;
			n += k;
		}
		KT_ASSERT_EQ(n, APD_TASKS * APD_WRITES * APD_LEN);
		for ( i = 0; i + APD_LEN <= n; i += APD_LEN ) {
			UB *l = all + i;

			t = l[1] - '0';
			for ( num = 0, k = 3; k <= 7; k++ ) num = num * 10 + ( l[k] - '0' );
			if ( l[0] != 'T' || t < 0 || t >= APD_TASKS || l[APD_LEN - 1] != '\n'
			     || num != next[t] ) {
				whole = FALSE;
				break;
			}
			next[t]++;
		}
		KT_ASSERT(whole);
		for ( i = 0; i < APD_TASKS; i++ ) KT_ASSERT_EQ(next[i], APD_WRITES);
	}
	if ( fd >= 0 ) fs_close(fd);
	if ( all != NULL ) Kfree(all);
	KT_ASSERT_ER(fs_unlink(path), EX_OK);
}

/* ---------------------------------------------------------------- chmod +x */

/*
 * A program written to /tmp as Linux's programs place theirs: its bytes
 * written, then chmod +x (design 7.3). stat shows the x bits and the exec
 * of the path is let through; its metadata holds "tessronos.exec" with
 * the arch and abi of its bytes, written again when they are written
 * again; chmod -x takes them all away.
 */
#define EXE_PATH	"/tmp/ktest chmod exe"

#if defined(_X64_)
#define EXE_MACH	62
#define EXE_ARCH	"\"arch\":\"x86_64\""
#else
#define EXE_MACH	183
#define EXE_ARCH	"\"arch\":\"aarch64\""
#endif

/* A 64-bit ELF header, one PT_NOTE program header, and the brand note when brand */
LOCAL INT exe_image( UB *b, BOOL brand )
{
	INT	i;

	for ( i = 0; i < 160; i++ ) b[i] = 0;
	b[0] = 0x7f; b[1] = 'E'; b[2] = 'L'; b[3] = 'F';
	b[4] = 2; b[5] = 1; b[6] = 1;			/* ELFCLASS64, little endian, version */
	b[16] = 2;					/* ET_EXEC */
	b[18] = (UB)( EXE_MACH & 0xff );
	b[20] = 1;
	b[32] = 64;					/* e_phoff */
	b[52] = 64;					/* e_ehsize */
	b[54] = 56;					/* e_phentsize */
	b[56] = 1;					/* e_phnum */
	b[64] = 4;					/* p_type PT_NOTE */
	b[72] = 120;					/* p_offset */
	b[96] = 32;					/* p_filesz */
	if ( brand ) {
		b[120] = 10;				/* namesz */
		b[124] = 4;				/* descsz */
		b[128] = 1;				/* NT_TESSRONOS_ABI */
		for ( i = 0; i < 9; i++ ) b[132 + i] = (UB)"TessronOS"[i];
		b[144] = 1;
	}
	return 152;
}

/* Whether the object's metadata holds what */
LOCAL BOOL meta_has( CONST TS_UUID *u, CONST char *what )
{
	UB	*m;
	SZ	n = 0;
	BOOL	yes;

	m = om_obj_meta(u, &n);
	if ( m == NULL ) return FALSE;
	yes = s_has(m, (INT)n, what);
	Kfree(m);
	return yes;
}

LOCAL ER exe_write( BOOL brand )
{
	UB	b[160];
	INT	fd, n;

	fd = fs_open(EXE_PATH, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) return fd;
	n = exe_image(b, brand);
	if ( fs_write(fd, b, n) != n ) {
		fs_close(fd);
		return EX_IO;
	}
	return fs_close(fd);
}

LOCAL void test_chmod_exec( void )
{
	T_FSXSTAT x;
	TS_UUID	u;

	(void)fs_unlink(EXE_PATH);
	KT_ASSERT_ER(exe_write(TRUE), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0111, 0);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_NOEXEC);

	/* chmod +x: the x bits shown, the exec of it let through, its brand read */
	KT_ASSERT_ER(fs_chmod(EXE_PATH, 0755), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0777, 0755);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_OK);
	KT_ASSERT(meta_has(&u, "\"exec\":{\"record\":1,\"type\":\"application/x-elf\""));
	KT_ASSERT(meta_has(&u, EXE_ARCH));
	KT_ASSERT(meta_has(&u, "\"abi\":\"tessronos-1\""));

	/* written again, without the brand: still executable, now a Linux program */
	KT_ASSERT_ER(exe_write(FALSE), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0111, 0111);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_OK);
	KT_ASSERT(meta_has(&u, "\"abi\":\"linux\""));
	KT_ASSERT(!meta_has(&u, "tessronos-1"));

	/* chmod -x: the bits, the mark and the exec gone; the file still a file */
	KT_ASSERT_ER(fs_chmod(EXE_PATH, 0644), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0777, 0644);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_NOEXEC);
	KT_ASSERT(!meta_has(&u, "\"exec\""));
	KT_ASSERT(meta_has(&u, "\"file\""));
	KT_ASSERT_ER(fs_unlink(EXE_PATH), EX_OK);
}

/*
 * The mode open names when it makes the file (fs_open_mode, as Linux's
 * open(2) with O_CREAT and Node's writeFile with mode): 0755 is
 * executable with no chmod; with the umask 077 taken away, 0700. A file
 * already there keeps its own mode when opened with another.
 */
LOCAL ER exe_create( UINT mode )
{
	UB	b[160];
	INT	fd, n;

	fd = fs_open_mode(EXE_PATH, O_WRONLY | O_CREAT | O_TRUNC, mode);
	if ( fd < 0 ) return fd;
	n = exe_image(b, FALSE);
	if ( fs_write(fd, b, n) != n ) {
		fs_close(fd);
		return EX_IO;
	}
	return fs_close(fd);
}

LOCAL void test_create_mode( void )
{
	T_FSXSTAT x;
	TS_UUID	u;

	(void)fs_unlink(EXE_PATH);
	KT_ASSERT_ER(exe_create(0755), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0777, 0755);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_OK);
	KT_ASSERT(meta_has(&u, "\"type\":\"application/x-elf\""));
	KT_ASSERT(meta_has(&u, EXE_ARCH));
	KT_ASSERT(meta_has(&u, "\"abi\":\"linux\""));

	/* there already: opened with another mode, it keeps its own */
	KT_ASSERT_ER(exe_create(0600), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0777, 0755);
	KT_ASSERT_ER(fs_unlink(EXE_PATH), EX_OK);

	/* umask 077 */
	KT_ASSERT_ER(exe_create(0755 & ~077U), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0777, 0700);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_OK);
	KT_ASSERT_ER(fs_unlink(EXE_PATH), EX_OK);

	/* 0644: made a file that is no program */
	KT_ASSERT_ER(exe_create(0644), EX_OK);
	KT_ASSERT_ER(fs_xstat(EXE_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & 0777, 0644);
	KT_ASSERT_ER(knl_objfs_lookup(EXE_PATH, &u), EX_NOEXEC);
	KT_ASSERT_ER(fs_unlink(EXE_PATH), EX_OK);
}

/* ---------------------------------------------------------------- closing and changing at once */

#define CLS_TASKS	3
#define CLS_ROUNDS	40
#define CLS_LEN		16
#define CLS_PATH	"/tmp/ktest close.txt"

LOCAL ID	cls_sem;
LOCAL INT	cls_bad[CLS_TASKS + 1];

/*
 * One writer: the file opened, one line written after the end, closed,
 * again and again, so that its closing (the record 0 and metadata made
 * again, xf_refresh) comes while the others write and close.
 */
LOCAL void cls_task( INT stacd, void *exinf )
{
	UB	b[CLS_LEN];
	INT	fd, i, k, v;

	(void)exinf;
	for ( i = 0; i < CLS_ROUNDS; i++ ) {
		fd = fs_open(CLS_PATH, O_WRONLY | O_APPEND);
		if ( fd < 0 ) {
			cls_bad[stacd]++;
			continue;
		}
		b[0] = (UB)'C';
		b[1] = (UB)( '0' + stacd );
		b[2] = (UB)' ';
		for ( k = 7, v = i; k >= 3; k--, v /= 10 ) b[k] = (UB)( '0' + v % 10 );
		for ( k = 8; k < CLS_LEN - 1; k++ ) b[k] = (UB)'.';
		b[CLS_LEN - 1] = (UB)'\n';
		if ( fs_write(fd, b, CLS_LEN) != CLS_LEN ) cls_bad[stacd]++;
		if ( fs_close(fd) != EX_OK ) cls_bad[stacd]++;
	}
	tk_sig_sem(cls_sem, 1);
	tk_exd_tsk();
}

/* chmod while they write and close: the mode and the mark of the exec of it changed together */
LOCAL void cls_chmod_task( INT stacd, void *exinf )
{
	INT	i;

	(void)exinf;
	for ( i = 0; i < CLS_ROUNDS; i++ ) {
		if ( fs_chmod(CLS_PATH, ( i & 1 ) ? 0644 : 0755) != EX_OK ) cls_bad[stacd]++;
	}
	tk_sig_sem(cls_sem, 1);
	tk_exd_tsk();
}

/*
 * Tasks each open the same file, write a line after its end and close
 * it, many times at once, while another changes its mode (design 7.2):
 * every write, close and chmod done -- the closings, each making record
 * 0 and the metadata again, and the chmods wait for one another instead
 * of one being refused (E_BUSY) -- and afterwards the metadata says the
 * size the file has, and the mark of the exec of it goes with the mode.
 */
LOCAL void test_close_at_once( void )
{
	T_CSEM	csem;
	T_CTSK	ctsk;
	T_FSXSTAT x;
	TS_UUID	u;
	char	want[40];
	INT	fd, i, total;
	ID	id;

	fd = fs_open(CLS_PATH, O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	KT_ASSERT_ER(fs_close(fd), EX_OK);
	csem.exinf = NULL;
	csem.sematr = TA_TFIFO;
	csem.isemcnt = 0;
	csem.maxsem = CLS_TASKS + 1;
	cls_sem = tk_cre_sem(&csem);
	KT_ASSERT(cls_sem > 0);
	if ( cls_sem <= 0 ) return;
	for ( i = 0; i <= CLS_TASKS; i++ ) {
		cls_bad[i] = 0;
		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = ( i < CLS_TASKS ) ? (FP)cls_task : (FP)cls_chmod_task;
		ctsk.itskpri = KT_PRI_MAIN;
		ctsk.stksz   = 16384;
		ctsk.assprc  = 0;
		id = tk_cre_tsk(&ctsk);
		KT_ASSERT(id > 0);
		if ( id > 0 ) KT_ASSERT_ER(tk_sta_tsk(id, i), E_OK);
	}
	for ( i = 0; i <= CLS_TASKS; i++ ) {
		KT_ASSERT_ER(tk_wai_sem(cls_sem, 1, 120000), E_OK);
	}
	tk_del_sem(cls_sem);
	for ( i = 0; i <= CLS_TASKS; i++ ) KT_ASSERT_EQ(cls_bad[i], 0);

	total = CLS_TASKS * CLS_ROUNDS * CLS_LEN;
	KT_ASSERT_ER(fs_xstat(CLS_PATH, &x), EX_OK);
	KT_ASSERT_EQ(x.st.size, total);
	KT_ASSERT_ER(knl_objfs_obj_of(CLS_PATH, &u), EX_OK);
	(void)tm_sprintf((UB *)want, (UB *)"\"size\":%d,", total);
	KT_ASSERT(meta_has(&u, want));
	/* the last chmod was 0644 (CLS_ROUNDS even): no x, no mark */
	KT_ASSERT_EQ(x.st.mode & 0777, 0644);
	KT_ASSERT(!meta_has(&u, "\"exec\""));
	KT_ASSERT_ER(fs_unlink(CLS_PATH), EX_OK);
}

/* ---------------------------------------------------------------- the search of a box */

#define TRAV_TOP	"/tmp/ktrav"
#define TRAV_X		TRAV_TOP "/x"		/* rwx--x--x */
#define TRAV_R		TRAV_TOP "/r"		/* rwxr--r-- */

LOCAL ID start( CONST char *const *words, INT nw, INT in, INT out );

/* The mode a box's metadata is read with: rwx as parsed */
LOCAL INT trav_parsed( CONST char *json )
{
	T_OBPRT	*p = NULL;
	INT	mode = -1;

	if ( knl_ob_prt_parse((CONST UB *)json, s_len(json), &p) >= E_OK && p != NULL ) {
		mode = (INT)( p->mode & 0777 );
	}
	if ( p != NULL ) Kfree(p);
	return mode;
}

/* A box made with a file f in it, then given mode */
LOCAL BOOL trav_box( CONST char *dir, UINT mode )
{
	char	f[64];
	INT	fd, n = s_len(dir);

	knl_memcpy(f, dir, n);
	knl_memcpy(f + n, "/f", 3);
	if ( fs_mkdir(dir) < EX_OK ) return FALSE;
	fd = fs_open(f, O_WRONLY | O_CREAT);
	if ( fd < 0 ) return FALSE;
	(void)fs_write(fd, "f\n", 2);
	fs_close(fd);
	return ( fs_chmod(dir, mode) >= EX_OK );
}

LOCAL void trav_gone( void )
{
	(void)fs_unlink(TRAV_X "/f");
	(void)fs_unlink(TRAV_R "/f");
	(void)fs_rmdir(TRAV_X);
	(void)fs_rmdir(TRAV_R);
	(void)fs_rmdir(TRAV_TOP);
}

/*
 * x of a box is looking a name up in it, r listing it, as on a
 * directory (objfs.c, design 7.2): for another user, the system's box
 * rwx--x--x is gone through to its file but not listed, and rwxr--r--
 * listed but not gone through; chdir and fchdir ask x as well. A box
 * whose access text was written before x had that meaning (no
 * "search") has x where r is, one written since keeps what it says; an
 * object that is no box is read as it is.
 */
LOCAL void test_box_search( void )
{
	static CONST char *const w[] = { "psxtest", "trav", TRAV_X, TRAV_R };
	T_FSTAT	st;
	T_PSTS	ps;
	UB	b[1024];
	INT	p[2], in[2], n = 0;
	ID	pid;

	KT_ASSERT_EQ(trav_parsed("{\"name\":\"b\",\"applist\":{\"virtual-object-list\":{\"name\":\"v\"}},"
				 "\"tessronos\":{\"access\":{\"mode\":\"rw-r-----\"}}}"), 0750);
	KT_ASSERT_EQ(trav_parsed("{\"name\":\"b\",\"applist\":{\"virtual-object-list\":{\"name\":\"v\"}},"
				 "\"tessronos\":{\"access\":{\"mode\":\"rwxr--r--\",\"search\":true}}}"), 0744);
	KT_ASSERT_EQ(trav_parsed("{\"name\":\"d\",\"tessronos\":{\"access\":{\"mode\":\"rw-r--r--\"}}}"), 0644);
	KT_ASSERT_EQ(trav_parsed("{\"name\":\"b\",\"readable\":false,"
				 "\"applist\":{\"virtual-object-list\":{\"name\":\"v\"}}}"), 0222);

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	trav_gone();
	KT_ASSERT_ER(fs_mkdir(TRAV_TOP), EX_OK);
	KT_ASSERT(trav_box(TRAV_X, 0711));
	KT_ASSERT(trav_box(TRAV_R, 0744));
	KT_ASSERT_ER(fs_stat(TRAV_TOP, &st), EX_OK);
	KT_ASSERT_EQ(st.mode & 0777, 0755);		/* a box made: x where r is */
	KT_ASSERT_ER(fs_stat(TRAV_X, &st), EX_OK);
	KT_ASSERT_EQ(st.mode & 0777, 0711);

	if ( fs_pipe(p) < EX_OK || fs_pipe(in) < EX_OK ) {
		KT_ASSERT(FALSE);
		trav_gone();
		return;
	}
	pid = start(w, 4, in[0], p[1]);
	fs_close(p[1]);
	fs_close(in[0]);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		/* another user than the boxes' owner, in no group of theirs */
		KT_ASSERT_ER(knl_ob_set_crd(pid, &knl_ob_crd_users), E_OK);
		(void)fs_write(in[1], "go\n", 3);
	}
	fs_close(in[1]);
	if ( pid > 0 ) {
		n = read_all(p[0], b, sizeof(b), 5000);
		(void)ts_wai_prc(pid, &ps, 5000);
	}
	fs_close(p[0]);
	tm_printf((UB *)"psx: trav said [%s]\n", b);
	KT_ASSERT(s_has(b, n, "trav stat " TRAV_X " ok\n"));
	KT_ASSERT(s_has(b, n, "trav list " TRAV_X " EACCES\n"));
	KT_ASSERT(s_has(b, n, "trav stat " TRAV_R " EACCES\n"));
	KT_ASSERT(s_has(b, n, "trav list " TRAV_R " ok\n"));
	/* the working directory: a box gone through, not one only listed */
	KT_ASSERT(s_has(b, n, "trav cd " TRAV_X " ok\n"));
	KT_ASSERT(s_has(b, n, "trav fcd " TRAV_X " ok\n"));
	KT_ASSERT(s_has(b, n, "trav cd " TRAV_R " EACCES\n"));
	KT_ASSERT(s_has(b, n, "trav fcd " TRAV_R " EACCES\n"));
	trav_gone();
}

/* ---------------------------------------------------------------- long names */

#define KT_NAME_MAX	767		/* NAME_MAX: FS_NAME_MAX less its nought */

/* "/tmp/" and name into memory of its own; NULL when it cannot be had */
LOCAL char *tmp_path( CONST UB *name, INT n )
{
	char	*p = (char *)Kmalloc((SZ)n + 6);

	if ( p == NULL ) return NULL;
	knl_memcpy(p, "/tmp/", 5);
	knl_memcpy(p + 5, name, n);
	p[5 + n] = 0;
	return p;
}

/* n bytes of name: one ASCII letter, then 名 (three bytes) as many as fit, then ASCII */
LOCAL INT long_name( UB *b, INT n, UB first )
{
	CONST char *k = "名";
	INT	i = 0;

	b[i++] = first;
	while ( i + 3 <= n ) {
		b[i++] = (UB)k[0]; b[i++] = (UB)k[1]; b[i++] = (UB)k[2];
	}
	while ( i < n ) b[i++] = 'z';
	b[i] = 0;
	return i;
}

/* Whether the first n bytes of a and b are the same */
LOCAL BOOL same_n( CONST void *a, CONST void *b, INT n )
{
	CONST UB *x = (CONST UB *)a, *y = (CONST UB *)b;
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether the n bytes of s end on a whole letter of UTF-8 */
LOCAL BOOL whole_letters( CONST UB *s, INT n )
{
	INT	i = 0, w;

	while ( i < n ) {
		w = ( s[i] < 0x80 ) ? 1 : ( s[i] < 0xE0 ) ? 2 : ( s[i] < 0xF0 ) ? 3 : 4;
		i += w;
	}
	return ( i == n );
}

/*
 * A rename to a name of 300 bytes keeps it whole, as the file's and the
 * object's name; one of 768 bytes is refused (ENAMETOOLONG), as is a
 * file made by such a name.
 */
LOCAL void test_long_rename( void )
{
	T_FSXSTAT x;
	T_DIRENT *de;
	TS_UUID	u;
	UB	*nm, *own;
	CONST char *pshort = "/tmp/ktest long.txt";
	char	*p300, *p768;
	SZ	len = 0;
	INT	fd, n, i, found = 0;

	nm = (UB *)Kmalloc(800);
	de = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * 4);
	KT_ASSERT(nm != NULL && de != NULL);
	if ( nm == NULL || de == NULL ) {
		if ( nm != NULL ) Kfree(nm);
		if ( de != NULL ) Kfree(de);
		return;
	}
	n = long_name(nm, 296, 'a');
	knl_memcpy(nm + n, ".txt", 5);			/* 300 bytes */
	p300 = tmp_path(nm, 300);
	n = long_name(nm, 768, 'b');
	p768 = tmp_path(nm, n);
	KT_ASSERT(p300 != NULL && p768 != NULL);

	fd = fs_open(pshort, O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) fs_close(fd);
	if ( p300 != NULL && fd >= 0 ) {
		KT_ASSERT_ER(fs_rename(pshort, p300), EX_OK);
		KT_ASSERT_ER(fs_xstat(p300, &x), EX_OK);
		KT_ASSERT_EQ(x.st.mode & FS_IFMT, FS_IFREG);

		/* the object is named by the stem, every byte of it */
		(void)knl_objfs_lookup(p300, &u);
		own = knl_ob_name(&u, &len, NULL);
		KT_ASSERT(own != NULL && len == 296 && same_n(own, p300 + 5, 296) && own[296] == 0
			  && whole_letters(own, (INT)len));
		if ( own != NULL ) Kfree(own);

		/* listed whole */
		fd = fs_open("/tmp", O_RDONLY | O_DIRECTORY);
		KT_ASSERT(fd >= 0);
		while ( fd >= 0 && !found && ( n = fs_getdents(fd, de, 4) ) > 0 ) {
			for ( i = 0; i < n; i++ ) {
				if ( s_eq(de[i].name, p300 + 5, 300) ) found = 1;
			}
		}
		if ( fd >= 0 ) fs_close(fd);
		KT_ASSERT(found);

		/* one byte past NAME_MAX: refused, and the file keeps its name */
		if ( p768 != NULL ) {
			KT_ASSERT(fs_rename(p300, p768) == EX_NAMETOOLONG);
			KT_ASSERT(fs_open(p768, O_RDWR | O_CREAT) == EX_NAMETOOLONG);
			KT_ASSERT(fs_mkdir(p768) == EX_NAMETOOLONG);
			KT_ASSERT(fs_xstat(p768, &x) == EX_NAMETOOLONG);
			KT_ASSERT_ER(fs_xstat(p300, &x), EX_OK);
		}
		(void)fs_unlink(p300);
	}
	(void)fs_unlink(pshort);
	if ( p300 != NULL ) Kfree(p300);
	if ( p768 != NULL ) Kfree(p768);
	Kfree(nm);
	Kfree(de);
}

/* A box of tmp named name, with nothing in it; it opens as a directory */
LOCAL ER long_box( CONST TS_UUID *tmp, CONST UB *name, TS_UUID *p_uuid )
{
	CONST char *a = "{\"name\":\"";
	CONST char *b = "\",\"relationship\":[],\"linktype\":false,\"refCount\":0,\"recordCount\":1,"
			"\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\",\"defaultOpen\":true}}}";
	CONST char *r = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>";
	T_OBCRE	c;
	UB	*j;
	INT	n = 0, k;
	ER	er;

	j = (UB *)Kmalloc((SZ)( s_len(a) + s_len((CONST char *)name) + s_len(b) + 1 ));
	if ( j == NULL ) return E_NOMEM;
	for ( k = 0; a[k] != 0; k++ ) j[n++] = (UB)a[k];
	for ( k = 0; name[k] != 0; k++ ) j[n++] = name[k];	/* nothing in it to escape */
	for ( k = 0; b[k] != 0; k++ ) j[n++] = (UB)b[k];
	j[n] = 0;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = j;
	c.jsonsz = n;
	c.near = *tmp;
	er = ob_cre_obj(&c, p_uuid);
	Kfree(j);
	if ( er < E_OK ) return er;
	er = om_obj_record_put(p_uuid, 0, OB_RT_TAD, 0, (CONST UB *)r, s_len(r));
	if ( er >= E_OK ) er = om_obj_link_add(tmp, p_uuid);
	if ( er < E_OK ) (void)ob_del_obj(p_uuid);
	return er;
}

/*
 * Two objects of tmp whose names, 1000 bytes each, are the same in their
 * first 900: each is shown by a name of at most NAME_MAX bytes, ended at
 * a whole letter and numbered, the two not the same; each name opens its
 * own object, and the objects' names are as they were.
 */
LOCAL void test_long_object( void )
{
	T_DIRENT *de;
	TS_UUID	tmp, u1, u2, child, look;
	UB	*n1, *n2, *own, shown[2][FS_NAME_MAX];
	char	*p;
	SZ	len = 0;
	INT	fd, n, i, k, got = 0, first = 0, dirs = 0;
	ER	er;

	knl_memset(&child, 0, sizeof(child));
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_TMP, &tmp), E_OK);
	n1 = (UB *)Kmalloc(1001);
	n2 = (UB *)Kmalloc(1001);
	de = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * 4);
	KT_ASSERT(n1 != NULL && n2 != NULL && de != NULL);
	if ( n1 == NULL || n2 == NULL || de == NULL ) goto out;
	(void)long_name(n1, 1000, 'L');
	(void)long_name(n2, 1000, 'L');
	n2[999] = 'y';					/* the two differ at the end only */

	er = long_box(&tmp, n1, &u1);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) goto out;
	er = long_box(&tmp, n2, &u2);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)om_obj_link_del(&tmp, &u1);
		(void)ob_del_obj(&u1);
		goto out;
	}
	/* something in the first, to know it by when it is opened */
	KT_ASSERT_ER(long_box(&u1, (CONST UB *)"中身", &child), E_OK);

	/* listed: the two by names that start as theirs do, shortened and numbered */
	fd = fs_open("/tmp", O_RDONLY | O_DIRECTORY);
	KT_ASSERT(fd >= 0);
	while ( fd >= 0 && ( n = fs_getdents(fd, de, 4) ) > 0 ) {
		for ( i = 0; i < n; i++ ) {
			if ( !same_n(de[i].name, n1, 100) || got >= 2 ) continue;
			k = s_len((CONST char *)de[i].name);
			knl_memcpy(shown[got], de[i].name, k + 1);
			got++;
		}
	}
	if ( fd >= 0 ) fs_close(fd);
	KT_ASSERT_EQ(got, 2);
	for ( i = 0; i < got; i++ ) {
		k = s_len((CONST char *)shown[i]);
		while ( k > 0 && shown[i][k - 1] != '~' ) k--;
		tm_printf((UB *)"psx: long name shown as %d bytes, ending \"%s\"\n",
			  s_len((CONST char *)shown[i]), shown[i] + ( k > 4 ? k - 4 : 0 ));
		KT_ASSERT(s_len((CONST char *)shown[i]) <= KT_NAME_MAX);
		KT_ASSERT(k > 1 && shown[i][k] >= '1' && shown[i][k] <= '9');	/* "~N" */
		KT_ASSERT(whole_letters(shown[i], k - 1));
		KT_ASSERT(same_n(shown[i], n1, k - 1));
	}
	if ( got == 2 ) {
		KT_ASSERT(!s_eq(shown[0], (CONST char *)shown[1], s_len((CONST char *)shown[0])));
	}

	/* each opened by the name shown: the one with something in it is the first */
	for ( i = 0; i < got; i++ ) {
		BOOL	has = FALSE;

		p = tmp_path(shown[i], s_len((CONST char *)shown[i]));
		KT_ASSERT(p != NULL);
		if ( p == NULL ) continue;
		fd = fs_open(p, O_RDONLY | O_DIRECTORY);
		KT_ASSERT(fd >= 0);
		while ( fd >= 0 && ( n = fs_getdents(fd, de, 4) ) > 0 ) {
			for ( k = 0; k < n; k++ ) {
				if ( s_eq(de[k].name, "中身", s_len("中身")) ) has = TRUE;
			}
		}
		if ( fd >= 0 ) fs_close(fd);
		if ( knl_objfs_lookup(p, &look) == EX_ISDIR ) dirs++;
		Kfree(p);
		if ( has ) first++;
	}
	KT_ASSERT_EQ(dirs, 2);
	KT_ASSERT_EQ(first, 1);				/* the first, and only it */

	/* the objects keep their names, all 1000 bytes */
	own = knl_ob_name(&u1, &len, NULL);
	KT_ASSERT(own != NULL && len == 1000 && same_n(own, n1, 1000));
	if ( own != NULL ) Kfree(own);
	own = knl_ob_name(&u2, &len, NULL);
	KT_ASSERT(own != NULL && len == 1000 && same_n(own, n2, 1000));
	if ( own != NULL ) Kfree(own);

	(void)om_obj_link_del(&u1, &child);
	(void)ob_del_obj(&child);
	(void)om_obj_link_del(&tmp, &u1);
	(void)om_obj_link_del(&tmp, &u2);
	(void)ob_del_obj(&u1);
	(void)ob_del_obj(&u2);
    out:
	if ( n1 != NULL ) Kfree(n1);
	if ( n2 != NULL ) Kfree(n2);
	if ( de != NULL ) Kfree(de);
}

/* ---------------------------------------------------------------- terminals */

/* /dev comes once the task that keeps it has run */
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

/* The slave of a new pty, its master in *p_m */
LOCAL INT pty_open( INT *p_m )
{
	char	path[16] = "/dev/pts";
	INT	m, s, no = -1, k = 8;

	m = fs_open("/dev/ptmx", O_RDWR);
	if ( m < 0 ) {
		tm_printf((UB *)"psx: /dev/ptmx does not open (%d)\n", m);
		return m;
	}
	if ( fs_ioctl(m, FS_IOC_GPTN, &no) < EX_OK ) {
		fs_close(m);
		return EX_IO;
	}
	{
		char	dg[12];
		INT	nd = 0, v = no;

		do { dg[nd++] = (char)( '0' + v % 10 ); v /= 10; } while ( v > 0 );
		while ( nd > 0 ) path[k++] = dg[--nd];
	}
	path[k] = 0;
	s = fs_open(path, O_RDWR);
	if ( s < 0 ) {
		tm_printf((UB *)"psx: %s does not open (%d)\n", path, s);
		fs_close(m);
		return s;
	}
	*p_m = m;
	return s;
}

LOCAL void test_pty( void )
{
	INT		m = -1, s, n;
	UB		b[64];
	T_FSTERMIOS	t;

	if ( !dev_ready() ) KT_SKIP("no /dev/ptmx");
	s = pty_open(&m);
	KT_ASSERT(s >= 0);
	if ( s < 0 ) return;
	KT_ASSERT_ER(fs_ioctl(s, FS_IOC_ISTTY, NULL), EX_OK);

	/* a line edited: the 'b' taken back */
	KT_ASSERT_EQ(fs_write(m, "ab\177c\r", 5), 5);
	n = fs_read(s, b, sizeof(b));
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT(s_eq(b, "ac\n", 3));
	n = read_all(m, b, sizeof(b), 100);
	KT_ASSERT(s_has(b, n, "ab\b \bc\r\n"));		/* the echo */

	/* a newline written goes out as carriage return and newline */
	KT_ASSERT_EQ(fs_write(s, "x\n", 2), 2);
	n = read_all(m, b, sizeof(b), 100);
	KT_ASSERT(s_eq(b, "x\r\n", 3) && n == 3);

	/* raw: each byte as it comes, no echo */
	KT_ASSERT_ER(fs_ioctl(s, FS_IOC_TCGETS, &t), EX_OK);
	t.c_lflag &= ~( 0x100 | 0x8 );		/* ICANON, ECHO */
	KT_ASSERT_ER(fs_ioctl(s, FS_IOC_TCSETS, &t), EX_OK);
	KT_ASSERT_EQ(fs_write(m, "q", 1), 1);
	KT_ASSERT_EQ(fs_read(s, b, sizeof(b)), 1);
	KT_ASSERT_EQ(b[0], 'q');
	KT_ASSERT_EQ(read_all(m, b, sizeof(b), 50), 0);

	fs_close(s);
	fs_close(m);
}

/* Bytes of record rec of key k, read until nothing more comes (E_TMOUT), at most max */
LOCAL INT rec_all( ID k, INT rec, UB *buf, INT max )
{
	SZ	asz;
	INT	n = 0, i;
	ER	er;

	for ( i = 0; i < 20 && n < max; i++ ) {
		asz = 0;
		er = ob_rea_rec(k, rec, 0, buf + n, max - n, &asz);
		if ( er == E_TMOUT ) break;
		if ( er < E_OK || asz == 0 ) break;
		n += (INT)asz;
	}
	return n;
}

/*
 * The terminal through its object ptsN (design 5.8.4): record 1 the
 * master's side, record 2 the slave's, neither waiting; the slave owned
 * by the opener of the master and closed to others; told on record 2
 * when the slave has something to read; and a key of a terminal gone
 * reaching nothing, the next terminal of that number included
 */
LOCAL void test_pty_obj( void )
{
	INT		m = -1, s, n, no = -1;
	UB		b[64], name[16];
	TS_UUID		u, w, cu;
	ID		k, k2 = 0, port = 0, ch = 0;
	SZ		asz;
	T_OBPRT		*prt;
	T_OBCRE		c;
	T_OBNTF		req;
	T_OBNTM		msg;

	if ( !dev_ready() ) KT_SKIP("no /dev/ptmx");
	s = pty_open(&m);
	KT_ASSERT(s >= 0);
	if ( s < 0 ) return;
	KT_ASSERT_ER(fs_ioctl(m, FS_IOC_GPTN, &no), EX_OK);
	(void)tm_sprintf(name, (CONST UB *)"pts%d", no);
	KT_ASSERT_ER(knl_obdev_uuid(name, &u), E_OK);

	/* owned by whoever opened the master (the system here), not open to the ordinary users */
	prt = (T_OBPRT *)Kmalloc(OB_PRT_SIZE(8, 8));
	KT_ASSERT(prt != NULL);
	if ( prt != NULL ) {
		asz = 0;
		KT_ASSERT_ER(ob_get_prt(&u, prt, OB_PRT_SIZE(8, 8), &asz), E_OK);
		KT_ASSERT_EQ(ts_uuid_cmp(&prt->owner, &ob_user_system), 0);
		KT_ASSERT_EQ(prt->mode & 0777, 0620);
		Kfree(prt);
	}
	KT_ASSERT_EQ(knl_ob_permit_on(&u, &knl_ob_crd_users) & ( OB_OP_READ | OB_OP_WRITE ), 0);
	KT_ASSERT_ER(fs_ioctl(m, FS_IOC_SPTLCK, &n), EX_OK);

	k = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE);	/* the attributes read: a notice may be asked */
	KT_ASSERT(k > 0);
	if ( k <= 0 ) goto out;

	/* told on record 2 once the slave has something to read */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &cu) >= E_OK ) port = ob_opn_obj(&cu, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	KT_ASSERT(port > 0);
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	if ( port > 0 ) ch = ob_ntf_evt(k, 2, &req, port);
	KT_ASSERT(ch > 0);
	asz = 0;
	KT_ASSERT_ER(ob_rea_rec(k, 2, 0, b, sizeof(b), &asz), E_TMOUT);	/* nothing yet: arms the notice */

	/* typed on the master's record, read on the slave's through the line discipline */
	KT_ASSERT_ER(ob_wri_rec(k, 1, 0, "hi\r", 3, &asz), E_OK);
	KT_ASSERT_EQ(asz, 3);
	n = rec_all(k, 2, b, sizeof(b));
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT(s_eq(b, "hi\n", 3));
	n = rec_all(k, 1, b, sizeof(b));
	KT_ASSERT(s_has(b, n, "hi\r\n"));			/* the echo, on the master's side */
	if ( port > 0 ) {
		INT	told = 0, i;

		for ( i = 0; i < 20 && told == 0; i++ ) {
			asz = 0;
			while ( ob_rea_rec(port, 0, 0, &msg, sizeof(msg), &asz) >= E_OK && asz == (SZ)sizeof(msg) ) {
				if ( ts_uuid_cmp(&msg.uuid, &u) == 0 && msg.recno == 2 && ( msg.event & OB_E_CHANGE ) != 0 ) told++;
				asz = 0;
			}
			if ( told == 0 ) tk_dly_tsk(10);
		}
		KT_ASSERT(told >= 1);
	}

	/* what a program puts out on the slave's record, read on the master's */
	KT_ASSERT_ER(ob_wri_rec(k, 2, 0, "x\n", 2, &asz), E_OK);
	n = rec_all(k, 1, b, sizeof(b));
	KT_ASSERT(n == 3 && s_eq(b, "x\r\n", 3));
	/* and the same through the files: the two ways are one terminal */
	KT_ASSERT_ER(ob_wri_rec(k, 1, 0, "y\r", 2, &asz), E_OK);
	n = fs_read(s, b, sizeof(b));
	KT_ASSERT(n == 2 && s_eq(b, "y\n", 2));
	(void)rec_all(k, 1, b, sizeof(b));
	KT_ASSERT_EQ(fs_write(s, "z\n", 2), 2);
	n = rec_all(k, 1, b, sizeof(b));
	KT_ASSERT(n == 3 && s_eq(b, "z\r\n", 3));

	/* both sides closed: the key reaches nothing, nor the next terminal of the number */
	fs_close(s);
	fs_close(m);
	s = m = -1;
	asz = 0;
	KT_ASSERT_ER(ob_rea_rec(k, 1, 0, b, sizeof(b), &asz), E_NOEXS);
	s = pty_open(&m);
	if ( s >= 0 && fs_ioctl(m, FS_IOC_GPTN, &n) >= EX_OK && n == no
	  && knl_obdev_uuid(name, &w) >= E_OK && ts_uuid_cmp(&u, &w) == 0 ) {
		KT_ASSERT_EQ(fs_write(m, "q\r", 2), 2);
		asz = 0;
		KT_ASSERT_ER(ob_rea_rec(k, 2, 0, b, sizeof(b), &asz), E_NOEXS);
		k2 = ob_opn_obj(&u, OB_OP_READ);
		KT_ASSERT(k2 > 0);
		if ( k2 > 0 ) KT_ASSERT_EQ(rec_all(k2, 2, b, sizeof(b)), 2);
	}
    out:
	if ( k2 > 0 ) ob_cls_obj(k2);
	if ( k > 0 ) ob_cls_obj(k);
	if ( port > 0 ) {
		ob_cls_obj(port);
		(void)ob_del_obj(&cu);
	}
	if ( s >= 0 ) fs_close(s);
	if ( m >= 0 ) fs_close(m);
}

/* 100 terminals at once (64 were the most before), each with its slave opened */
LOCAL void test_pty_many( void )
{
	INT	m[100], s[100], i, n = 0, cnt = 0;
	UB	b[16];

	if ( !dev_ready() ) KT_SKIP("no /dev/ptmx");
	for ( i = 0; i < 100; i++ ) {
		s[i] = pty_open(&m[i]);
		if ( s[i] < 0 ) break;
		n++;
	}
	KT_ASSERT_EQ(n, 100);
	for ( i = 0; i < n; i++ ) {
		/* each pair is its own: what the master of one writes only its slave reads */
		b[0] = (UB)( 'a' + i % 26 );
		b[1] = '\n';
		if ( fs_write(m[i], b, 2) == 2 && fs_read(s[i], b, sizeof(b)) == 2 && b[0] == (UB)( 'a' + i % 26 ) ) cnt++;
	}
	KT_ASSERT_EQ(cnt, n);
	for ( i = 0; i < n; i++ ) {
		fs_close(s[i]);
		fs_close(m[i]);
	}
}

/* ---------------------------------------------------------------- a POSIX program */

/* The start-up argument of lib/libposix's spawn: words, no environment, fds 0..nfd-1 */
LOCAL INT arg_make( UB *a, INT max, CONST char *const *words, INT nw, INT nfd )
{
	UW	*h;
	INT	at, i, k;

	for ( i = 0; i < 8; i++ ) a[i] = (UB)"\0TSPX1\0"[i];
	h = (UW *)( a + 8 );
	at = 8 + 8 * 4;
	h[1] = (UW)nw;			/* argc */
	h[2] = 0;			/* envc */
	h[3] = (UW)nfd;
	h[4] = 022;
	h[5] = 0;
	h[6] = (UW)at;			/* the map */
	for ( i = 0; i < nfd; i++ ) ((UW *)( a + at ))[i] = (UW)i;
	at += 4 * nfd;
	h[7] = (UW)at;			/* the strings */
	for ( i = 0; i < nw; i++ ) {
		for ( k = 0; words[i][k] != 0 && at < max - 2; k++ ) a[at++] = (UB)words[i][k];
		a[at++] = 0;
	}
	for ( k = 0; "/tmp"[k] != 0; k++ ) a[at++] = (UB)"/tmp"[k];
	a[at++] = 0;
	h[0] = (UW)at;
	return at;
}

/* A program started with the words, its 0, 1 and 2 the descriptors given */
LOCAL ID start_prog( CONST char *path, CONST char *const *words, INT nw, INT in, INT out )
{
	UB	*a = (UB *)Kmalloc(4096);
	T_SPAWN	sp;
	INT	fds[3];
	ID	pid;

	if ( a == NULL ) return E_NOMEM;
	knl_memset(&sp, 0, sizeof(sp));
	fds[0] = in;
	fds[1] = out;
	fds[2] = out;
	sp.argsz = arg_make(a, 4096, words, nw, 3);
	sp.arg = a;
	sp.nfd = 3;
	sp.fds = fds;
	sp.pri = 20;
	pid = ts_spn_prc(path, &sp);
	Kfree(a);
	return pid;
}

LOCAL ID start( CONST char *const *words, INT nw, INT in, INT out )
{
	return start_prog(PSXTEST, words, nw, in, out);
}

/* How long run waits for the program's output and its end, ms */
LOCAL INT run_ms = 5000;

LOCAL INT run( CONST char *const *words, INT nw, UB *out, INT max, INT *p_code )
{
	T_PSTS	ps;
	INT	p[2], in[2], n;
	ID	pid;

	if ( fs_pipe(p) < EX_OK || fs_pipe(in) < EX_OK ) return -1;
	pid = start(words, nw, in[0], p[1]);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	if ( pid <= 0 ) {
		fs_close(p[0]);
		return (INT)pid;
	}
	n = read_all(p[0], out, max, run_ms);
	fs_close(p[0]);
	*p_code = ( ts_wai_prc(pid, &ps, run_ms) >= E_OK ) ? ps.exitcd : -9999;
	return n;
}

LOCAL void test_spawn( void )
{
	static CONST char *const w[] = { "psxtest", "args", "hello", "日本語の 語" };
	UB	b[256];
	INT	n, code = -1;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	n = run(w, 4, b, sizeof(b), &code);
	tm_printf((UB *)"psx: spawn said [%s] code %d\n", b, code);
	KT_ASSERT(n > 0);
	KT_ASSERT(s_has(b, n, "arg hello\narg 日本語の 語\n"));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_exit_code( void )
{
	static CONST char *const w[] = { "psxtest", "exit", "42" };
	UB	b[64];
	INT	code = -1;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	(void)run(w, 3, b, sizeof(b), &code);
	KT_ASSERT_EQ(code, 42);
}

/*
 * The native POSIX layer's names of the accounts (design 8.7.10): the
 * lines of /etc/passwd and /etc/group the kernel writes, the same a
 * Linux program's musl reads. psxtest runs with the system's
 * credentials: root, 0, with "/" for HOME, and the shell the file names.
 */
LOCAL void test_pw( void )
{
	static CONST char *const w[] = { "psxtest", "pw" };
	UB	b[512];
	INT	n, code = -1, i;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	for ( i = 0; i < 100 && fs_stat("/etc/passwd", &st) < EX_OK; i++ ) tk_dly_tsk(100);
	n = run(w, 2, b, sizeof(b), &code);
	tm_printf((UB *)"psx: pw said [%s] code %d\n", b, code);
	KT_ASSERT_EQ(code, 0);
	KT_ASSERT(s_has(b, n, "pw self 0 root / /bin/"));
	KT_ASSERT(s_has(b, n, "pw nam 1\n"));
	KT_ASSERT(s_has(b, n, "pw root root /\n"));
	KT_ASSERT(s_has(b, n, "gr users users\n"));
	KT_ASSERT(s_has(b, n, "gr wheel wheel root\n"));
}

/* ---------------------------------------------------------------- at an offset, by tasks sharing a descriptor (design 7.2) */

#define KPR_TASKS	4
#define KPR_BLK		256
#define KPR_NBLK	32
#define KPR_ROUNDS	300
#define KPR_NREC	2048
#define KPR_RREC	8

LOCAL ID	kpr_sem;
LOCAL INT	kpr_fd;
LOCAL INT	kpr_bad[KPR_TASKS];
LOCAL UB	kpr_seen[KPR_NREC];

/* One task: its own blocks written at their offsets and read back (fs_pwrite, fs_pread, or the vector forms) */
LOCAL void kpr_task( INT stacd, void *exinf )
{
	UB	w[KPR_BLK], g[KPR_BLK];
	T_FSIOV	v[2];
	INT	r, k, b;
	D	off;

	(void)exinf;
	for ( r = 0; r < KPR_ROUNDS && kpr_bad[stacd] == 0; r++ ) {
		b = stacd + KPR_TASKS * ( r % ( KPR_NBLK / KPR_TASKS ) );
		off = (D)b * KPR_BLK;
		for ( k = 0; k < KPR_BLK; k++ ) w[k] = (UB)( stacd * 61 + r * 7 + k );
		if ( ( r & 1 ) == 0 ) {
			if ( fs_pwrite(kpr_fd, w, KPR_BLK, off) != KPR_BLK ) kpr_bad[stacd] = 1;
			else if ( fs_pread(kpr_fd, g, KPR_BLK, off) != KPR_BLK ) kpr_bad[stacd] = 2;
		} else {
			v[0].base = w;
			v[0].len = 100;
			v[1].base = w + 100;
			v[1].len = KPR_BLK - 100;
			if ( fs_pwritev(kpr_fd, v, 2, off) != KPR_BLK ) kpr_bad[stacd] = 3;
			v[0].base = g;
			v[1].base = g + 100;
			if ( kpr_bad[stacd] == 0 && fs_preadv(kpr_fd, v, 2, off) != KPR_BLK ) kpr_bad[stacd] = 4;
		}
		for ( k = 0; k < KPR_BLK && kpr_bad[stacd] == 0; k++ ) {
			if ( g[k] != w[k] ) kpr_bad[stacd] = 5;
		}
	}
	tk_sig_sem(kpr_sem, 1);
	tk_exd_tsk();
}

/* One task: the shared descriptor read on to its end, each record's number marked as seen */
LOCAL void kpr_read_task( INT stacd, void *exinf )
{
	UW	rec[KPR_RREC];
	INT	n, k;

	(void)exinf;
	while ( kpr_bad[stacd] == 0 && ( n = fs_read(kpr_fd, rec, sizeof(rec)) ) > 0 ) {
		if ( n % (INT)sizeof(UW) != 0 ) kpr_bad[stacd] = 1;
		for ( k = 0; k < n / (INT)sizeof(UW) && kpr_bad[stacd] == 0; k++ ) {
			if ( rec[k] >= KPR_NREC || ( k > 0 && rec[k] != rec[k - 1] + 1 ) ) kpr_bad[stacd] = 2;
			else __atomic_fetch_add(&kpr_seen[rec[k]], 1, __ATOMIC_RELAXED);
		}
		if ( ( rec[0] & 63 ) == 0 ) tk_dly_tsk(1);	/* the others come between */
	}
	tk_sig_sem(kpr_sem, 1);
	tk_exd_tsk();
}

/* KPR_TASKS tasks of entry started and waited for: TRUE when each was content */
LOCAL BOOL kpr_run( FP entry )
{
	T_CSEM	csem;
	T_CTSK	ctsk;
	BOOL	ok = TRUE;
	INT	i;
	ID	id;

	csem.exinf = NULL;
	csem.sematr = TA_TFIFO;
	csem.isemcnt = 0;
	csem.maxsem = KPR_TASKS;
	kpr_sem = tk_cre_sem(&csem);
	if ( kpr_sem <= 0 ) return FALSE;
	for ( i = 0; i < KPR_TASKS; i++ ) {
		kpr_bad[i] = 0;
		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = entry;
		ctsk.itskpri = KT_PRI_MAIN;
		ctsk.stksz   = 16384;
		ctsk.assprc  = 0;
		id = tk_cre_tsk(&ctsk);
		if ( id <= 0 || tk_sta_tsk(id, i) != E_OK ) {
			kpr_bad[i] = 99;
			(void)tk_sig_sem(kpr_sem, 1);
		}
	}
	for ( i = 0; i < KPR_TASKS; i++ ) {
		if ( tk_wai_sem(kpr_sem, 1, 120000) != E_OK ) ok = FALSE;
	}
	tk_del_sem(kpr_sem);
	for ( i = 0; i < KPR_TASKS; i++ ) {
		if ( kpr_bad[i] != 0 ) {
			tm_printf((UB *)"psx: prw task %d answered %d\n", i, kpr_bad[i]);
			ok = FALSE;
		}
	}
	return ok;
}

/* The tasks on one descriptor of path: at offsets, the shared offset left where it was; then the shared read */
LOCAL void kpr_on( CONST char *path )
{
	UW	*rec;
	INT	i;
	UB	c;

	kpr_fd = fs_open(path, O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(kpr_fd >= 0);
	if ( kpr_fd < 0 ) return;
	KT_ASSERT_EQ(fs_pwrite(kpr_fd, "x", 1, KPR_NBLK * KPR_BLK - 1), 1);
	KT_ASSERT_EQ(fs_lseek(kpr_fd, 7, SEEK_SET_), 7);
	KT_ASSERT(kpr_run((FP)kpr_task));
	KT_ASSERT_EQ(fs_lseek(kpr_fd, 0, SEEK_CUR_), 7);
	KT_ASSERT_EQ(fs_pread(kpr_fd, &c, 1, -1), EX_INVAL);
	KT_ASSERT_ER(fs_close(kpr_fd), EX_OK);

	kpr_fd = fs_open(path, O_RDWR | O_TRUNC);
	KT_ASSERT(kpr_fd >= 0);
	rec = (UW *)Kmalloc(KPR_NREC * sizeof(UW));
	KT_ASSERT(rec != NULL);
	if ( kpr_fd < 0 || rec == NULL ) {
		if ( rec != NULL ) Kfree(rec);
		return;
	}
	for ( i = 0; i < KPR_NREC; i++ ) {
		rec[i] = (UW)i;
		kpr_seen[i] = 0;
	}
	KT_ASSERT_EQ(fs_write(kpr_fd, rec, KPR_NREC * sizeof(UW)), (INT)( KPR_NREC * sizeof(UW) ));
	Kfree(rec);
	KT_ASSERT_EQ(fs_lseek(kpr_fd, 0, SEEK_SET_), 0);
	KT_ASSERT(kpr_run((FP)kpr_read_task));
	for ( i = 0; i < KPR_NREC; i++ ) {
		if ( kpr_seen[i] != 1 ) {
			tm_printf((UB *)"psx: prw record %d seen %d\n", i, kpr_seen[i]);
			KT_ASSERT(kpr_seen[i] == 1);
			break;
		}
	}
	KT_ASSERT_ER(fs_close(kpr_fd), EX_OK);
	(void)fs_unlink(path);
}

/*
 * pread and pwrite of the file layer (fs_pread, fs_pwrite, fs_preadv,
 * fs_pwritev) by tasks sharing one descriptor at once: each reads back
 * what it wrote, the descriptor's offset is not moved; read of the
 * shared descriptor takes the offset in turn (no record read twice or
 * left out). On the object world (the fimp's own) and on FAT (the
 * common layer's, under the offset lock). A pipe has no offset.
 */
LOCAL void test_prw_at_once( void )
{
	INT	p[2];
	UB	c;

	kpr_on("/tmp/ktest prw.bin");
	kpr_on("/boot/KTPRW.BIN");
	KT_ASSERT_ER(fs_pipe(p), EX_OK);
	KT_ASSERT_EQ(fs_pread(p[0], &c, 1, 0), EX_SPIPE);
	KT_ASSERT_EQ(fs_pwrite(p[1], "y", 1, 0), EX_SPIPE);
	fs_close(p[0]);
	fs_close(p[1]);
}

/*
 * The same through the POSIX layer (psxtest prwc): PSXPR_N processes
 * handed one open file as their descriptor 3 at once, as children
 * share an open file on POSIX. Each answers 0 when content.
 */
#define PSXPR_N		4
#define PSXPR_NREC	4096
#define PSXPA_ROUNDS	200
#define PSXPA_LEN	32

LOCAL BOOL psxpr_kids( CONST char *what, INT h )
{
	CONST char *w[6];
	char	num[PSXPR_N][4];
	UB	*a;
	T_SPAWN	sp;
	T_PSTS	ps;
	INT	fds[4], io[2], i;
	ID	pid[PSXPR_N];
	BOOL	ok = TRUE;

	/* their standard descriptors a pipe of their own, unused */
	if ( fs_pipe(io) < EX_OK ) return FALSE;
	a = (UB *)Kmalloc(4096);
	if ( a == NULL ) {
		fs_close(io[0]);
		fs_close(io[1]);
		return FALSE;
	}
	for ( i = 0; i < PSXPR_N; i++ ) {
		num[i][0] = (char)( '0' + i );
		num[i][1] = 0;
		w[0] = "psxtest";
		w[1] = "prwc";
		w[2] = what;
		w[3] = "3";
		w[4] = num[i];
		w[5] = "/tmp";
		knl_memset(&sp, 0, sizeof(sp));
		fds[0] = io[0];
		fds[1] = io[1];
		fds[2] = io[1];
		fds[3] = h;
		sp.argsz = arg_make(a, 4096, w, 6, 4);
		sp.arg = a;
		sp.nfd = 4;
		sp.fds = fds;
		sp.pri = 20;
		pid[i] = ts_spn_prc(PSXTEST, &sp);
		if ( pid[i] <= 0 ) {
			tm_printf((UB *)"psx: prwc %s %d not started (%d)\n", what, i, (INT)pid[i]);
			ok = FALSE;
		}
	}
	Kfree(a);
	fs_close(io[0]);
	fs_close(io[1]);
	for ( i = 0; i < PSXPR_N; i++ ) {
		if ( pid[i] <= 0 ) continue;
		if ( ts_wai_prc(pid[i], &ps, 120000) < E_OK ) {
			tm_printf((UB *)"psx: prwc %s %d did not end\n", what, i);
			(void)ts_ter_prc(pid[i], TS_ABORT_TERM);
			(void)ts_wai_prc(pid[i], &ps, 5000);
			ok = FALSE;
		} else if ( ps.exitcd != 0 ) {
			tm_printf((UB *)"psx: prwc %s %d answered %d\n", what, i, ps.exitcd);
			ok = FALSE;
		}
	}
	return ok;
}

/* The chunks of the children's writes, each whole, each child's in the order it wrote them */
LOCAL BOOL psxpr_chunks( CONST UB *all, INT n )
{
	INT	cnt[PSXPR_N], i, k;

	for ( i = 0; i < PSXPR_N; i++ ) cnt[i] = 0;
	for ( i = 0; i + PSXPA_LEN <= n; i += PSXPA_LEN ) {
		CONST UB *q = all + i;
		UB	t = (UB)( q[0] >> 6 );

		for ( k = 1; k < PSXPA_LEN && q[k] == q[0]; k++ ) ;
		if ( k < PSXPA_LEN || t >= PSXPR_N || ( q[0] & 63 ) != ( cnt[t] & 63 ) ) {
			tm_printf((UB *)"psx: prw chunk at %d torn or out of order\n", i);
			return FALSE;
		}
		cnt[t]++;
	}
	for ( i = 0; i < PSXPR_N; i++ ) {
		if ( cnt[i] != PSXPA_ROUNDS ) return FALSE;
	}
	return TRUE;
}

/* stat's st_mtim to the nanosecond, futimens and utimensat (psxtest ftime, design 7.3) */
LOCAL void test_ftime_psx( void )
{
	static CONST char *const w[] = { "psxtest", "ftime", "/tmp" };
	UB	b[256];
	INT	n, code = -1;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	n = run(w, 3, b, sizeof(b), &code);
	tm_printf((UB *)"psx: ftime said [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "ok ftime\n"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * pread and pwrite of the POSIX layer by processes sharing one open
 * file: at offsets of their own, each reading back what it wrote, the
 * shared offset not moved; read of it shared, no record read twice or
 * left out; O_APPEND writes (two through the shared one, two through
 * open files of their own), no chunk over another; writev of two pieces
 * at the shared offset, each pair one write; and in one process pread
 * of a pipe ESPIPE (psxtest prw)
 */
LOCAL void test_prw_psx( void )
{
	static CONST char *const w[] = { "psxtest", "prw", "/tmp" };
	UB	b[512], *all;
	UW	*rec;
	INT	n, code = -1, h, i, k;
	char	path[32];
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	n = run(w, 3, b, sizeof(b), &code);
	tm_printf((UB *)"psx: prw said [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "ok prw\n"));
	KT_ASSERT_EQ(code, 0);

	/* at offsets */
	h = fs_open("/tmp/psxprw.bin", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	if ( h < 0 ) return;
	KT_ASSERT_EQ(fs_pwrite(h, "x", 1, 64 * 256 - 1), 1);
	KT_ASSERT_EQ(fs_lseek(h, 7, SEEK_SET_), 7);
	KT_ASSERT(psxpr_kids("w", h));
	KT_ASSERT_EQ(fs_lseek(h, 0, SEEK_CUR_), 7);
	fs_close(h);
	(void)fs_unlink("/tmp/psxprw.bin");

	/* read of the shared open file: each child's records in /tmp/psxprs.N */
	rec = (UW *)Kmalloc(PSXPR_NREC * 8);
	all = (UB *)Kmalloc(PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN);
	KT_ASSERT(rec != NULL && all != NULL);
	if ( rec == NULL || all == NULL ) goto out;
	h = fs_open("/tmp/psxprd.bin", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	if ( h < 0 ) goto out;
	for ( i = 0; i < PSXPR_NREC; i++ ) {
		rec[i * 2] = (UW)i;		/* the records are the program's unsigned long */
		rec[i * 2 + 1] = 0;
	}
	KT_ASSERT_EQ(fs_write(h, rec, PSXPR_NREC * 8), PSXPR_NREC * 8);
	KT_ASSERT_EQ(fs_lseek(h, 0, SEEK_SET_), 0);
	KT_ASSERT(psxpr_kids("r", h));
	fs_close(h);
	(void)fs_unlink("/tmp/psxprd.bin");
	knl_memset(all, 0, PSXPR_NREC);
	for ( i = 0; i < PSXPR_N; i++ ) {
		knl_strcpy(path, "/tmp/psxprs.0");
		path[12] = (char)( '0' + i );
		h = fs_open(path, O_RDONLY);
		KT_ASSERT(h >= 0);
		if ( h < 0 ) continue;
		while ( ( n = fs_read(h, rec, PSXPR_NREC * 8) ) > 0 ) {
			for ( k = 0; k < n / 8; k++ ) {
				if ( rec[k * 2] < PSXPR_NREC && all[rec[k * 2]] < 255 ) all[rec[k * 2]]++;
			}
		}
		fs_close(h);
		(void)fs_unlink(path);
	}
	for ( i = 0; i < PSXPR_NREC; i++ ) {
		if ( all[i] != 1 ) {
			tm_printf((UB *)"psx: prw record %d seen %d\n", i, all[i]);
			KT_ASSERT(all[i] == 1);
			break;
		}
	}

	/* O_APPEND */
	h = fs_open("/tmp/psxpapd.bin", O_WRONLY | O_CREAT | O_TRUNC | O_APPEND);
	KT_ASSERT(h >= 0);
	if ( h < 0 ) goto out;
	KT_ASSERT(psxpr_kids("a", h));
	fs_close(h);
	h = fs_open("/tmp/psxpapd.bin", O_RDONLY);
	KT_ASSERT(h >= 0);
	if ( h < 0 ) goto out;
	n = 0;
	while ( n < PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN ) {
		k = fs_read(h, all + n, PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN - n);
		if ( k <= 0 ) break;
		n += k;
	}
	KT_ASSERT_EQ(n, PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN);
	KT_ASSERT_EQ(fs_read(h, b, 1), 0);
	fs_close(h);
	(void)fs_unlink("/tmp/psxpapd.bin");
	KT_ASSERT(psxpr_chunks(all, n));

	/* writev of two pieces at the shared offset: each pair one write, none between */
	h = fs_open("/tmp/psxpwv.bin", O_RDWR | O_CREAT | O_TRUNC);
	KT_ASSERT(h >= 0);
	if ( h < 0 ) goto out;
	KT_ASSERT(psxpr_kids("v", h));
	KT_ASSERT_EQ(fs_lseek(h, 0, SEEK_CUR_), PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN);
	KT_ASSERT_EQ(fs_lseek(h, 0, SEEK_SET_), 0);
	n = 0;
	while ( n < PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN ) {
		k = fs_read(h, all + n, PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN - n);
		if ( k <= 0 ) break;
		n += k;
	}
	KT_ASSERT_EQ(n, PSXPR_N * PSXPA_ROUNDS * PSXPA_LEN);
	fs_close(h);
	(void)fs_unlink("/tmp/psxpwv.bin");
	KT_ASSERT(psxpr_chunks(all, n));
  out:
	if ( rec != NULL ) Kfree(rec);
	if ( all != NULL ) Kfree(all);
}

/*
 * A program's view of names: pathconf's _PC_NAME_MAX, NAME_MAX and the
 * room of struct dirent's d_name agree; a file of a name of NAME_MAX
 * bytes is made and listed whole, and one byte more is ENAMETOOLONG.
 */
LOCAL void test_name_max( void )
{
	static CONST char *const w[] = { "psxtest", "names" };
	UB	b[256];
	INT	n, code = -1;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	n = run(w, 2, b, sizeof(b), &code);
	tm_printf((UB *)"psx: names said [%s] code %d\n", b, code);
	KT_ASSERT(n > 0);
	KT_ASSERT(s_has(b, n, "names pc 767 max 767 dname 768\n"));
	KT_ASSERT(s_has(b, n, "names make ok\n"));
	KT_ASSERT(s_has(b, n, "names listed 1\n"));
	KT_ASSERT(s_has(b, n, "names long refused\n"));
	KT_ASSERT_EQ(code, 0);
}

LOCAL void test_signals( void )
{
	static CONST char *const w[] = { "psxtest", "sig" };
	UB	b[256];
	INT	n, code = -1;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	n = run(w, 2, b, sizeof(b), &code);
	tm_printf((UB *)"psx: sig said [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "ok sig"));
	KT_ASSERT_EQ(code, 0);
}

/* A signal it does not catch ends it, and its parent hears which */
LOCAL void test_kill( void )
{
	static CONST char *const w[] = { "psxtest", "kill" };
	T_PSTS	ps;
	UB	b[64];
	INT	p[2], in[2], n;
	ID	pid;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	KT_ASSERT_ER(fs_pipe(p), EX_OK);
	KT_ASSERT_ER(fs_pipe(in), EX_OK);
	pid = start(w, 2, in[0], p[1]);
	fs_close(p[1]);
	fs_close(in[0]);
	KT_ASSERT(pid > 0);
	n = read_all(p[0], b, sizeof(b), 300);
	KT_ASSERT(s_has(b, n, "ready"));
	KT_ASSERT_ER(knl_psx_kill(pid, TS_SIGTERM), E_OK);
	KT_ASSERT_ER(ts_wai_prc(pid, &ps, 5000), E_OK);
	KT_ASSERT_EQ(ps.exitcd, TS_ABORT_SIG(TS_SIGTERM));
	fs_close(p[0]);
	fs_close(in[1]);
}

/* A line typed at a terminal reaches the program reading it */
LOCAL void test_tty_program( void )
{
	static CONST char *const w[] = { "psxtest", "tty" };
	T_PSTS	ps;
	UB	b[256];
	INT	m = -1, s, n;
	ID	pid;
	T_FSTAT	st;

	if ( fs_stat(PSXTEST, &st) < EX_OK ) KT_SKIP("no " PSXTEST);
	if ( !dev_ready() ) KT_SKIP("no /dev/ptmx");
	s = pty_open(&m);
	KT_ASSERT(s >= 0);
	if ( s < 0 ) return;
	pid = start(w, 2, s, s);
	fs_close(s);
	KT_ASSERT(pid > 0);
	n = read_all(m, b, sizeof(b), 300);
	KT_ASSERT(s_has(b, n, "tty 1"));
	KT_ASSERT_EQ(fs_write(m, "かな漢字\r", 13), 13);
	n = read_all(m, b, sizeof(b), 1000);
	tm_printf((UB *)"psx: tty said [%s]\n", b);
	KT_ASSERT(s_has(b, n, "line [かな漢字\r\n]"));	/* its newline written out as CR LF */
	KT_ASSERT_ER(ts_wai_prc(pid, &ps, 5000), E_OK);
	KT_ASSERT_EQ(ps.exitcd, 0);
	fs_close(m);
}

/* ---------------------------------------------------------------- the commands (make CMDS=1) */

/*
 * ls /tmp | grep 日本語 | wc -l: three commands of bin, joined by pipes,
 * find the one object of /tmp with a Japanese name
 */
LOCAL void test_cmd_pipeline( void )
{
	static CONST char *const w_ls[] = { "ls", "/tmp" };
	static CONST char *const w_grep[] = { "grep", "日本語" };
	static CONST char *const w_wc[] = { "wc", "-l" };
	T_FSTAT	st;
	T_PSTS	ps;
	UB	b[256];
	INT	a[2], c[2], d[2], f, n, i;
	ID	pid[3];

	if ( fs_stat("/bin/ls", &st) < EX_OK ) KT_SKIP("no /bin/ls (make CMDS=1)");
	f = fs_open("/tmp/日本語の名前", 0x0001 | 0x0100 | 0x0400);
	KT_ASSERT(f >= 0);
	if ( f < 0 ) return;
	(void)fs_write(f, "x\n", 2);
	fs_close(f);

	KT_ASSERT_ER(fs_pipe(a), EX_OK);
	KT_ASSERT_ER(fs_pipe(c), EX_OK);
	KT_ASSERT_ER(fs_pipe(d), EX_OK);
	pid[0] = start_prog("/bin/ls", w_ls, 2, d[0], a[1]);
	fs_close(a[1]);
	fs_close(d[0]);
	pid[1] = start_prog("/bin/grep", w_grep, 2, a[0], c[1]);
	fs_close(a[0]);
	fs_close(c[1]);
	KT_ASSERT_ER(fs_pipe(a), EX_OK);
	pid[2] = start_prog("/bin/wc", w_wc, 2, c[0], a[1]);
	fs_close(c[0]);
	fs_close(a[1]);
	fs_close(d[1]);
	n = read_all(a[0], b, sizeof(b), 10000);
	fs_close(a[0]);
	tm_printf((UB *)"psx: ls | grep | wc said [%s]\n", b);
	for ( i = 0; i < 3; i++ ) {
		KT_ASSERT(pid[i] > 0);
		if ( pid[i] > 0 ) {
			KT_ASSERT_ER(ts_wai_prc(pid[i], &ps, 10000), E_OK);
			KT_ASSERT_EQ(ps.exitcd, 0);
		}
	}
	for ( i = 0; i < n && ( b[i] == ' ' || b[i] == '\t' ); i++ ) ;
	KT_ASSERT(i < n && b[i] == '1' && ( i + 1 == n || b[i + 1] == '\n' ));
	(void)fs_unlink("/tmp/日本語の名前");
}

/* ps lists the processes, itself among them, with what the kernel tells of them */
LOCAL void test_cmd_ps( void )
{
	static CONST char *const w[] = { "ps", "ax" };
	T_FSTAT	st;
	UB	b[2048];
	INT	n, code = -1;

	if ( fs_stat("/bin/ps", &st) < EX_OK ) KT_SKIP("no /bin/ps (make CMDS=1)");
	{
		T_PSTS	ps;
		INT	p[2], in[2];
		ID	pid;

		KT_ASSERT_ER(fs_pipe(p), EX_OK);
		KT_ASSERT_ER(fs_pipe(in), EX_OK);
		pid = start_prog("/bin/ps", w, 2, in[0], p[1]);
		fs_close(p[1]);
		fs_close(in[0]);
		fs_close(in[1]);
		KT_ASSERT(pid > 0);
		n = read_all(p[0], b, sizeof(b), 10000);
		fs_close(p[0]);
		if ( pid > 0 && ts_wai_prc(pid, &ps, 10000) >= E_OK ) code = ps.exitcd;
	}
	tm_printf((UB *)"psx: ps said [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "PID"));
	KT_ASSERT(s_has(b, n, " ps"));
	KT_ASSERT_EQ(code, 0);
}

/*
 * tsh with a script: subshells, $( ), a function in a pipeline, all of
 * them processes started without fork, and a pipeline of programs
 * finding a Japanese name
 */
LOCAL void test_tsh_script( void )
{
	static CONST char *const w[] = { "tsh", "-c",
		"x=1; f() { echo \"f:$1:$x\"; }; "
		"echo \"a:$(echo sub)\"; "
		"( x=2; echo \"paren:$x\" ); echo \"after:$x\"; "
		"f arg | cat; "
		"for i in 1 2 3; do echo $i; done | tr -d '\\n'; echo; "
		"echo \"n=$(ls /tmp | grep 日本語 | wc -l | tr -d ' ')\"; "
		"y=$(f z); echo \"y=$y\"; "
		"false || echo or-ok; "
		"case abc in a*) echo case-ok;; esac; "
		"echo \"m=$((3*4))\"; "
		"cd /tmp && echo \"pwd=$(pwd)\"; "
		"ls | cat; "
		"echo \"c=$(ls | wc -l | tr -d ' ')\"; "
		"( echo a ); "
		"exit 7" };
	T_FSTAT	st;
	T_PSTS	ps;
	UB	b[1024];
	INT	p[2], in[2], f, n, code = -1;
	ID	pid;

	if ( fs_stat("/bin/tsh", &st) < EX_OK ) KT_SKIP("no /bin/tsh (make CMDS=1)");
	f = fs_open("/tmp/日本語の名前", 0x0001 | 0x0100 | 0x0400);
	if ( f >= 0 ) fs_close(f);
	KT_ASSERT_ER(fs_pipe(p), EX_OK);
	KT_ASSERT_ER(fs_pipe(in), EX_OK);
	pid = start_prog("/bin/tsh", w, 3, in[0], p[1]);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	KT_ASSERT(pid > 0);
	n = read_all(p[0], b, sizeof(b), 20000);
	fs_close(p[0]);
	if ( pid > 0 && ts_wai_prc(pid, &ps, 20000) >= E_OK ) code = ps.exitcd;
	tm_printf((UB *)"psx: tsh said [%s] code %d\n", b, code);
	KT_ASSERT(s_has(b, n, "a:sub\n"));
	KT_ASSERT(s_has(b, n, "paren:2\nafter:1\n"));
	KT_ASSERT(s_has(b, n, "f:arg:1\n"));
	KT_ASSERT(s_has(b, n, "123\n"));
	KT_ASSERT(s_has(b, n, "n=1\n"));
	KT_ASSERT(s_has(b, n, "y=f:z:1\n"));
	KT_ASSERT(s_has(b, n, "or-ok\ncase-ok\nm=12\n"));
	KT_ASSERT(s_has(b, n, "pwd=/tmp\n"));
	KT_ASSERT(s_has(b, n, "日本語の名前\n"));
	KT_ASSERT(s_has(b, n, "c="));
	KT_ASSERT(!s_has(b, n, "c=0\n"));
	KT_ASSERT(s_has(b, n, "\na\n"));
	KT_ASSERT_EQ(code, 7);
	(void)fs_unlink("/tmp/日本語の名前");
}

IMPORT void knl_so_prc_first( INT *p_cur, INT *p_max );	/* so_prc.c: the first limits on a process's sockets */

/*
 * RLIMIT_NOFILE of lib/libposix is the kernel's limit on the process's
 * sockets (design 9.2.2), read and set through the shell's ulimit: the
 * first limits are the system's, the soft one is lowered and raised
 * again up to the hard one, the hard one is lowered; a soft limit past
 * the hard one is refused (EINVAL), and so is an unlimited hard one
 * (EPERM). Each refusal is in a subshell, so that its error does not end
 * the script.
 */
LOCAL void test_tsh_ulimit( void )
{
	static CONST char *const w[] = { "tsh", "-c",
		"echo \"a=$(ulimit -n) h=$(ulimit -Hn)\"; "
		"ulimit -Sn 100; echo \"s=$(ulimit -n)\"; "
		"ulimit -Sn 200; echo \"r=$(ulimit -Sn)\"; "
		"( ulimit -Sn 99999 ) || echo big-refused; "
		"( ulimit -Hn unlimited ) || echo inf-refused; "
		"ulimit -Hn 300; echo \"h2=$(ulimit -Hn)\"; "
		"( ulimit -Sn 301 ) || echo over-refused; "
		"echo \"s2=$(ulimit -Sn) h3=$(ulimit -Hn)\"; "
		"exit 3" };
	T_FSTAT	st;
	T_PSTS	ps;
	UB	b[1024];
	char	want[64];
	INT	p[2], in[2], n, code = -1, cur, max;
	ID	pid;

	if ( fs_stat("/bin/tsh", &st) < EX_OK ) KT_SKIP("no /bin/tsh (make CMDS=1)");
	knl_so_prc_first(&cur, &max);
	KT_ASSERT_ER(fs_pipe(p), EX_OK);
	KT_ASSERT_ER(fs_pipe(in), EX_OK);
	pid = start_prog("/bin/tsh", w, 3, in[0], p[1]);
	fs_close(p[1]);
	fs_close(in[0]);
	fs_close(in[1]);
	KT_ASSERT(pid > 0);
	n = read_all(p[0], b, sizeof(b), 20000);
	fs_close(p[0]);
	if ( pid > 0 && ts_wai_prc(pid, &ps, 20000) >= E_OK ) code = ps.exitcd;
	tm_printf((UB *)"psx: ulimit said [%s] code %d\n", b, code);
	tm_sprintf((UB *)want, (UB *)"a=%d h=%d\n", cur, max);
	KT_ASSERT(s_has(b, n, want));
	KT_ASSERT(s_has(b, n, "s=100\n"));
	KT_ASSERT(s_has(b, n, "r=200\n"));
	KT_ASSERT(s_has(b, n, "big-refused\n"));
	KT_ASSERT(s_has(b, n, "inf-refused\n"));
	KT_ASSERT(s_has(b, n, "h2=300\n"));
	KT_ASSERT(s_has(b, n, "over-refused\n"));
	KT_ASSERT(s_has(b, n, "s2=200 h3=300\n"));
	KT_ASSERT_EQ(code, 3);
}

#ifdef KT_SSH_PORT
IMPORT ER  so_dhcp_start( void );
IMPORT ER  so_getifaddr( UW *p_addr, UW *p_mask, UW *p_gw );

/* What the terminal's master gives, until the text has come or the time is out */
LOCAL BOOL pty_until( INT m, CONST char *text, UB *b, INT max, INT ms )
{
	INT	have = 0, waited = 0;

	while ( waited < ms ) {
		T_FSPOLL	p;

		p.fd = m;
		p.events = FS_POLL_IN;
		p.revents = 0;
		if ( fs_poll(&p, 1, 200) > 0 && ( p.revents & FS_POLL_IN ) != 0 ) {
			INT	n = fs_read(m, b + have, max - have - 1);

			/* the program gone: its terminal stays readable with nothing to read */
			if ( n <= 0 ) break;
			if ( n > 0 ) {
				have += n;
				if ( s_has(b, have, text) ) {
					b[have] = 0;
					return TRUE;
				}
				if ( have > max / 2 ) {
					knl_memcpy(b, b + have - 64, 64);
					have = 64;
				}
			}
		} else {
			waited += 200;
		}
	}
	b[have] = 0;
	tm_printf((UB *)"psx: ssh: waited in vain for [%s]; it said [%s]\n", text, b);
	return FALSE;
}

LOCAL void pty_say( INT m, CONST char *text )
{
	(void)fs_write(m, text, knl_strlen(text));
}

/*
 * make SSH=1 CMDS=1 NET=user: the command ssh, on a terminal, to the sshd
 * on the host (tools/ssh/sshd_host.sh). The key is asked about; a shell
 * there answers what is typed; it ends with the shell. Then one command,
 * and a wrong password that lets nothing in. Last the person's key: made
 * and kept in the objects, not known to the server so the password is
 * still asked (which puts its public line in authorized_keys), then let
 * in with no password.
 */
LOCAL void test_ssh( void )
{
	CONST char *const w[] = { "ssh", "-p", "2222", "kts@10.0.2.2" };
	CONST char *const w2[] = { "ssh", "-p", "2222", "kts@10.0.2.2", "echo", "from-the-server" };
	static UB	b[4096];
	T_FSTAT		st;
	T_PSTS		ps;
	UW		addr = 0;
	INT		m = -1, s, t, code = -1;
	ID		pid;

	if ( fs_stat("/bin/ssh", &st) < EX_OK ) KT_SKIP("no /bin/ssh (make SSH=1 CMDS=1)");
	(void)so_dhcp_start();
	for ( t = 0; t < 150 && ( so_getifaddr(&addr, NULL, NULL) < E_OK || addr == 0 ); t++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(addr != 0);

	s = pty_open(&m);
	KT_ASSERT(s >= 0);
	if ( s < 0 ) return;
	pid = start_prog("/bin/ssh", w, 4, s, s);
	fs_close(s);
	KT_ASSERT(pid > 0);
	KT_ASSERT(pty_until(m, "Type yes", b, sizeof(b), 60000));
	pty_say(m, "yes\n");
	KT_ASSERT(pty_until(m, "Password:", b, sizeof(b), 30000));
	pty_say(m, "ktpass\n");
	tk_dly_tsk(2000);
	pty_say(m, "echo marker$((40+2))\n");
	KT_ASSERT(pty_until(m, "marker42", b, sizeof(b), 30000));
	pty_say(m, "exit\n");
	if ( pid > 0 && ts_wai_prc(pid, &ps, 30000) >= E_OK ) code = ps.exitcd;
	KT_ASSERT_EQ(code, 0);
	fs_close(m);

	/* the key known by now; a command, its output, and the wrong password first */
	m = -1;
	code = -1;
	s = pty_open(&m);
	KT_ASSERT(s >= 0);
	if ( s < 0 ) return;
	pid = start_prog("/bin/ssh", w2, 6, s, s);
	fs_close(s);
	KT_ASSERT(pty_until(m, "Password:", b, sizeof(b), 60000));
	KT_ASSERT(!s_has(b, knl_strlen((char *)b), "Type yes"));
	pty_say(m, "wrongpass\n");
	KT_ASSERT(pty_until(m, "Not right. Password:", b, sizeof(b), 30000));
	pty_say(m, "ktpass\n");
	KT_ASSERT(pty_until(m, "from-the-server", b, sizeof(b), 30000));
	if ( pid > 0 && ts_wai_prc(pid, &ps, 30000) >= E_OK ) code = ps.exitcd;
	KT_ASSERT_EQ(code, 0);
	fs_close(m);

	{
		CONST char *const kw[] = { "ssh", "-K", "-b", "2048", "-f" };
		CONST char *const yw[] = { "ssh", "-Y" };
		static char	inst[1800];
		CONST char	*w3[] = { "ssh", "-p", "2222", "kts@10.0.2.2", inst };
		CONST char *const w4[] = { "ssh", "-p", "2222", "kts@10.0.2.2", "echo", "by-the-key" };
		char		*l, *e;

		m = -1;
		code = -1;
		s = pty_open(&m);
		KT_ASSERT(s >= 0);
		if ( s < 0 ) return;
		pid = start_prog("/bin/ssh", kw, 5, s, s);
		fs_close(s);
		KT_ASSERT(pty_until(m, "The key is kept", b, sizeof(b), 300000));
		tm_printf((UB *)"psx: ssh: the key made and kept\n");
		if ( pid > 0 && ts_wai_prc(pid, &ps, 30000) >= E_OK ) code = ps.exitcd;
		KT_ASSERT_EQ(code, 0);
		fs_close(m);

		/* the line as -Y gives it from the objects, which proves them read back */
		m = -1;
		code = -1;
		s = pty_open(&m);
		KT_ASSERT(s >= 0);
		if ( s < 0 ) return;
		pid = start_prog("/bin/ssh", yw, 2, s, s);
		fs_close(s);
		b[0] = 0;
		if ( pid > 0 && ts_wai_prc(pid, &ps, 60000) >= E_OK ) code = ps.exitcd;
		KT_ASSERT_EQ(code, 0);
		KT_ASSERT(pty_until(m, "ssh-rsa ", b, sizeof(b), 10000));
		{
			INT		have = (INT)knl_strlen((char *)b);
			T_FSPOLL	p;

			/* the rest of the line, if any: the program has ended, and nothing more comes */
			p.fd = m;
			p.events = FS_POLL_IN;
			p.revents = 0;
			if ( fs_poll(&p, 1, 500) > 0 && ( p.revents & FS_POLL_IN ) != 0 ) {
				INT	g = fs_read(m, b + have, sizeof(b) - have - 1);

				if ( g > 0 ) b[have + g] = 0;
			}
		}
		fs_close(m);
		for ( l = (char *)b; *l != 0 && ( l[0] != 's' || l[3] != '-' || l[7] != ' ' ); l++ ) {
		}
		for ( e = l; *e != 0 && *e != '\r' && *e != '\n'; e++ ) {
		}
		KT_ASSERT(e > l + 200);
		*e = 0;
		tm_printf((UB *)"psx: ssh: the key read back: %s\n", l);
		tm_sprintf((UB *)inst, (UB *)"mkdir -p .ssh; echo '%s' >> .ssh/authorized_keys; echo stored-it", l);

		m = -1;
		code = -1;
		s = pty_open(&m);
		KT_ASSERT(s >= 0);
		if ( s < 0 ) return;
		pid = start_prog("/bin/ssh", w3, 5, s, s);
		fs_close(s);
		KT_ASSERT(pty_until(m, "Password:", b, sizeof(b), 60000));
		pty_say(m, "ktpass\n");
		KT_ASSERT(pty_until(m, "stored-it", b, sizeof(b), 30000));
		if ( pid > 0 && ts_wai_prc(pid, &ps, 30000) >= E_OK ) code = ps.exitcd;
		KT_ASSERT_EQ(code, 0);
		fs_close(m);

		m = -1;
		code = -1;
		s = pty_open(&m);
		KT_ASSERT(s >= 0);
		if ( s < 0 ) return;
		pid = start_prog("/bin/ssh", w4, 6, s, s);
		fs_close(s);
		KT_ASSERT(pty_until(m, "by-the-key", b, sizeof(b), 60000));
		KT_ASSERT(!s_has(b, knl_strlen((char *)b), "Password:"));
		if ( pid > 0 && ts_wai_prc(pid, &ps, 30000) >= E_OK ) code = ps.exitcd;
		KT_ASSERT_EQ(code, 0);
		fs_close(m);
	}
}
#endif

EXPORT void ktest_psx( void )
{
	KT_RUN(test_pipe);
	KT_RUN(test_dup);
	KT_RUN(test_paths);
	KT_RUN(test_kept_open);
	KT_RUN(test_append_at_once);
	KT_RUN(test_chmod_exec);
	KT_RUN(test_create_mode);
	KT_RUN(test_close_at_once);
	KT_RUN(test_box_search);
	KT_RUN(test_long_rename);
	KT_RUN(test_long_object);
	KT_RUN(test_pty);
	KT_RUN(test_pty_obj);
	KT_RUN(test_pty_many);
	KT_RUN(test_spawn);
	KT_RUN(test_exit_code);
	KT_RUN(test_pw);
	KT_RUN(test_name_max);
	KT_RUN(test_prw_at_once);
	KT_RUN(test_prw_psx);
	KT_RUN(test_ftime_psx);
	KT_RUN(test_signals);
	KT_RUN(test_kill);
	KT_RUN(test_tty_program);
	KT_RUN(test_cmd_pipeline);
	KT_RUN(test_cmd_ps);
	KT_RUN(test_tsh_script);
	KT_RUN(test_tsh_ulimit);
#ifdef KT_SSH_PORT
	KT_RUN(test_ssh);
#endif
}
