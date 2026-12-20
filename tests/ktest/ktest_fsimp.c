/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_fsimp.c
 *	The object world as files under load (design 7.2, 7.3): a box of
 *	many files made, looked up, missed, read, renamed and taken out, with
 *	the time of each step and how often the log waited for the medium; a
 *	rename over a name that is there; writers and readers of the same
 *	volume on all processors at once.
 */

#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/tsfs.h>
#include <ts/tsfsjrnl.h>
#include <ts/tsfsblk.h>
#include <ts/json.h>
#include "ktest.h"
#include "tstdlib.h"
#include "obj/obj.h"

#define BENCH_DIR	"/tmp/ktest fsimp"
#define BENCH_N		50
#define BENCH_LEN	100
#define BIG_LEN		( 256 * 1024 )
#define BIG_PIECE	512

LOCAL BOOL mem_same( CONST void *a, CONST void *b, INT n )
{
	CONST UB *x = (CONST UB *)a, *y = (CONST UB *)b;
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL UD ms_now( void )
{
	SYSTIM	t;

	tk_get_tim(&t);
	return ( (UD)t.hi << 32 ) | t.lo;
}

/* The log of the volume the file at path is on: 0 when it has none */
LOCAL ID log_of_path( CONST char *path )
{
	TS_UUID	u;
	ID	vol;

	if ( knl_objfs_obj_of(path, &u) < EX_OK ) return 0;
	vol = knl_obfile_vol_of(&u);
	if ( vol <= 0 ) return 0;
	vol = knl_tsfs_bvol_of(vol);
	return ( vol > 0 ) ? vol : 0;
}

LOCAL void log_ref( ID vol, T_TSFSJRNL *j )
{
	knl_memset(j, 0, sizeof(*j));
	if ( vol > 0 ) (void)ts_jrnl_ref(vol, j);
}

LOCAL void name_of( char *buf, CONST char *dir, CONST char *pre, INT i )
{
	tm_sprintf((UB *)buf, (UB *)"%s/%s%03d.txt", dir, pre, i);
}

/* Byte i of the file's contents as made: what its number and place give */
LOCAL UB fill_at( INT f, INT i )
{
	return (UB)( 'a' + ( f * 7 + i ) % 26 );
}

/*
 * A box of BENCH_N files: each made, written and closed; each looked up
 * by its name, and as many names that are not there; one larger file
 * read in small pieces, opened only to read; each renamed in the box;
 * each taken out. The time of each and how many times the log waited
 * for the medium are printed (the numbers the design compares), and what
 * the files hold is checked as it goes.
 */
LOCAL void test_bench( void )
{
	char	p[128], q[128];
	UB	b[BIG_PIECE], *big;
	T_FSXSTAT x;
	T_TSFSJRNL j0, j1;
	UD	t0, t_make, t_hit, t_miss, t_read, t_ren, t_del;
	INT	i, k, fd, bad = 0;
	UINT	w_make, w_ren, w_del;
	ID	lv;

	(void)fs_rmdir(BENCH_DIR);
	KT_ASSERT_ER(fs_mkdir(BENCH_DIR), EX_OK);
	lv = log_of_path(BENCH_DIR);
	KT_ASSERT(lv > 0);

	log_ref(lv, &j0);
	t0 = ms_now();
	for ( i = 0; i < BENCH_N; i++ ) {
		name_of(p, BENCH_DIR, "f", i);
		fd = fs_open(p, O_WRONLY | O_CREAT | O_EXCL);
		if ( fd < 0 ) {
			bad++;
			continue;
		}
		for ( k = 0; k < BENCH_LEN; k++ ) b[k] = fill_at(i, k);
		if ( fs_write(fd, b, BENCH_LEN) != BENCH_LEN ) bad++;
		if ( fs_close(fd) < EX_OK ) bad++;
	}
	t_make = ms_now() - t0;
	log_ref(lv, &j1);
	w_make = j1.waits - j0.waits;
	tm_printf((UB *)"  FSIMP make done: %d ms\n", (INT)t_make);
	KT_ASSERT_EQ(bad, 0);

	t0 = ms_now();
	for ( i = 0; i < BENCH_N; i++ ) {
		name_of(p, BENCH_DIR, "f", i);
		if ( fs_xstat(p, &x) < EX_OK || x.st.size != BENCH_LEN ) bad++;
	}
	t_hit = ms_now() - t0;
	tm_printf((UB *)"  FSIMP stat done: %d ms\n", (INT)t_hit);
	KT_ASSERT_EQ(bad, 0);

	t0 = ms_now();
	for ( i = 0; i < BENCH_N; i++ ) {
		name_of(p, BENCH_DIR, "m", i);
		if ( fs_xstat(p, &x) != EX_NOENT ) bad++;
	}
	t_miss = ms_now() - t0;
	KT_ASSERT_EQ(bad, 0);

	/* one file of BIG_LEN, read twice through in BIG_PIECE pieces */
	big = (UB *)Kmalloc(BIG_LEN);
	KT_ASSERT(big != NULL);
	t_read = 0;
	if ( big != NULL ) {
		tm_sprintf((UB *)p, (UB *)"%s/big.bin", BENCH_DIR);
		for ( k = 0; k < BIG_LEN; k++ ) big[k] = fill_at(BENCH_N, k);
		fd = fs_open(p, O_WRONLY | O_CREAT | O_TRUNC);
		KT_ASSERT(fd >= 0);
		if ( fd >= 0 ) {
			KT_ASSERT_EQ(fs_write(fd, big, BIG_LEN), BIG_LEN);
			KT_ASSERT_ER(fs_close(fd), EX_OK);
		}
		fd = fs_open(p, O_RDONLY);
		KT_ASSERT(fd >= 0);
		if ( fd >= 0 ) {
			t0 = ms_now();
			for ( i = 0; i < 2; i++ ) {
				KT_ASSERT_EQ(fs_lseek(fd, 0, SEEK_SET_), 0);
				for ( k = 0; k < BIG_LEN; k += BIG_PIECE ) {
					if ( fs_read(fd, b, BIG_PIECE) != BIG_PIECE ) bad++;
					if ( b[0] != fill_at(BENCH_N, k) || b[BIG_PIECE - 1] != fill_at(BENCH_N, k + BIG_PIECE - 1) ) bad++;
				}
			}
			t_read = ms_now() - t0;
			fs_close(fd);
		}
		(void)fs_unlink(p);
		Kfree(big);
	}
	KT_ASSERT_EQ(bad, 0);

	log_ref(lv, &j0);
	t0 = ms_now();
	for ( i = 0; i < BENCH_N; i++ ) {
		name_of(p, BENCH_DIR, "f", i);
		name_of(q, BENCH_DIR, "g", i);
		if ( fs_rename(p, q) < EX_OK ) bad++;
	}
	t_ren = ms_now() - t0;
	log_ref(lv, &j1);
	w_ren = j1.waits - j0.waits;
	tm_printf((UB *)"  FSIMP rename done: %d ms\n", (INT)t_ren);
	KT_ASSERT_EQ(bad, 0);

	/* what each holds, under its new name */
	for ( i = 0; i < BENCH_N; i += 17 ) {
		name_of(q, BENCH_DIR, "g", i);
		fd = fs_open(q, O_RDONLY);
		if ( fd < 0 || fs_read(fd, b, BENCH_LEN) != BENCH_LEN ) {
			bad++;
		} else {
			for ( k = 0; k < BENCH_LEN; k++ ) if ( b[k] != fill_at(i, k) ) bad++;
		}
		if ( fd >= 0 ) fs_close(fd);
		name_of(p, BENCH_DIR, "f", i);
		if ( fs_xstat(p, &x) != EX_NOENT ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);

	log_ref(lv, &j0);
	t0 = ms_now();
	for ( i = 0; i < BENCH_N; i++ ) {
		name_of(q, BENCH_DIR, "g", i);
		if ( fs_unlink(q) < EX_OK ) bad++;
	}
	t_del = ms_now() - t0;
	log_ref(lv, &j1);
	w_del = j1.waits - j0.waits;
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_ER(fs_rmdir(BENCH_DIR), EX_OK);

	tm_printf((UB *)"  FSIMP bench %d files: make %d ms (log waited %d), stat %d ms, miss %d ms,"
		  " read %d KB in %d-byte pieces %d ms, rename %d ms (waited %d), unlink %d ms (waited %d)\n",
		  BENCH_N, (INT)t_make, (INT)w_make, (INT)t_hit, (INT)t_miss,
		  2 * BIG_LEN / 1024, BIG_PIECE, (INT)t_read, (INT)t_ren, (INT)w_ren, (INT)t_del, (INT)w_del);
}

/* ---------------------------------------------------------------- rename over a name */

LOCAL BOOL file_put( CONST char *path, CONST char *s )
{
	INT	fd, n = (INT)knl_strlen(s);
	BOOL	ok;

	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) return FALSE;
	ok = ( fs_write(fd, s, n) == n );
	if ( fs_close(fd) < EX_OK ) ok = FALSE;
	return ok;
}

LOCAL BOOL file_is( CONST char *path, CONST char *s )
{
	UB	b[64];
	INT	fd, n = (INT)knl_strlen(s), r;

	fd = fs_open(path, O_RDONLY);
	if ( fd < 0 ) return FALSE;
	r = fs_read(fd, b, sizeof(b));
	fs_close(fd);
	return ( r == n && mem_same(b, s, n) );
}

/* How many names of the box at dir there are */
LOCAL INT names_in( CONST char *dir )
{
	T_DIRENT *d = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * 16);
	INT	fd, n, total = 0;

	if ( d == NULL ) return -1;
	fd = fs_open(dir, O_RDONLY | O_DIRECTORY);
	if ( fd < 0 ) {
		Kfree(d);
		return -1;
	}
	while ( ( n = fs_getdents(fd, d, 16) ) > 0 ) total += n;
	fs_close(fd);
	Kfree(d);
	return total;
}

/*
 * The save of a file as programs make it: written to another name and
 * renamed over the one there, in the box and from another box. The name
 * reaches the new contents, the old name is gone, and the box holds one
 * name for it: the object replaced is not left in it.
 */
LOCAL void test_rename_over( void )
{
	CONST char *d = "/tmp/ktest fsimp ren";
	CONST char *d2 = "/tmp/ktest fsimp ren2";
	T_FSXSTAT x;

	(void)fs_unlink("/tmp/ktest fsimp ren/a.txt");
	(void)fs_unlink("/tmp/ktest fsimp ren/a.txt.tmp");
	(void)fs_unlink("/tmp/ktest fsimp ren2/b.tmp");
	(void)fs_rmdir(d);
	(void)fs_rmdir(d2);
	KT_ASSERT_ER(fs_mkdir(d), EX_OK);
	KT_ASSERT_ER(fs_mkdir(d2), EX_OK);
	KT_ASSERT(file_put("/tmp/ktest fsimp ren/a.txt", "old"));
	KT_ASSERT(file_put("/tmp/ktest fsimp ren/a.txt.tmp", "new one"));
	KT_ASSERT_ER(fs_rename("/tmp/ktest fsimp ren/a.txt.tmp", "/tmp/ktest fsimp ren/a.txt"), EX_OK);
	KT_ASSERT(file_is("/tmp/ktest fsimp ren/a.txt", "new one"));
	KT_ASSERT(fs_xstat("/tmp/ktest fsimp ren/a.txt.tmp", &x) == EX_NOENT);
	KT_ASSERT_EQ(names_in(d), 1);

	/* from another box over the name */
	KT_ASSERT(file_put("/tmp/ktest fsimp ren2/b.tmp", "third"));
	KT_ASSERT_ER(fs_rename("/tmp/ktest fsimp ren2/b.tmp", "/tmp/ktest fsimp ren/a.txt"), EX_OK);
	KT_ASSERT(file_is("/tmp/ktest fsimp ren/a.txt", "third"));
	KT_ASSERT(fs_xstat("/tmp/ktest fsimp ren2/b.tmp", &x) == EX_NOENT);
	KT_ASSERT_EQ(names_in(d), 1);
	KT_ASSERT_EQ(names_in(d2), 0);

	/* a box over an empty box; not over one that holds something */
	KT_ASSERT_ER(fs_mkdir("/tmp/ktest fsimp ren2/sub"), EX_OK);
	KT_ASSERT_ER(fs_mkdir("/tmp/ktest fsimp ren/sub"), EX_OK);
	KT_ASSERT(file_put("/tmp/ktest fsimp ren/sub/in.txt", "x"));
	KT_ASSERT(fs_rename("/tmp/ktest fsimp ren2/sub", "/tmp/ktest fsimp ren/sub") == EX_NOTEMPTY);
	KT_ASSERT_ER(fs_xstat("/tmp/ktest fsimp ren2/sub", &x), EX_OK);
	KT_ASSERT(file_is("/tmp/ktest fsimp ren/sub/in.txt", "x"));
	KT_ASSERT_ER(fs_unlink("/tmp/ktest fsimp ren/sub/in.txt"), EX_OK);
	KT_ASSERT_ER(fs_rename("/tmp/ktest fsimp ren2/sub", "/tmp/ktest fsimp ren/sub"), EX_OK);
	KT_ASSERT(fs_xstat("/tmp/ktest fsimp ren2/sub", &x) == EX_NOENT);
	KT_ASSERT_ER(fs_xstat("/tmp/ktest fsimp ren/sub", &x), EX_OK);
	KT_ASSERT_EQ(x.st.mode & FS_IFMT, FS_IFDIR);
	KT_ASSERT_EQ(names_in(d), 2);

	KT_ASSERT_ER(fs_rmdir("/tmp/ktest fsimp ren/sub"), EX_OK);
	KT_ASSERT_ER(fs_unlink("/tmp/ktest fsimp ren/a.txt"), EX_OK);
	KT_ASSERT_ER(fs_rmdir(d), EX_OK);
	KT_ASSERT_ER(fs_rmdir(d2), EX_OK);
}

/* ---------------------------------------------------------------- all processors at once */

#define PAR_TASKS	4
#define PAR_FILE	( 384 * 1024 )		/* more than one piece of a write (256KB) */
#define PAR_ROUNDS	6
#define PAR_DIR		"/tmp/ktest fsimp par"

LOCAL ID	par_sem;
LOCAL INT	par_bad[PAR_TASKS + 1];
LOCAL volatile BOOL par_stop;
LOCAL BOOL	par_keep;		/* the own files written over in place, not cut first */

LOCAL UB par_at( INT t, INT r, INT i )
{
	return (UB)( ( t * 31 + r * 7 + i ) & 0xff );
}

/*
 * One writer: its own file written whole in one call, read back whole,
 * in each round -- cut first, or with par_keep written over in place
 * after the first round; and its own quarter of the shared file written
 * in one call. What it reads is only ever what it wrote.
 */
LOCAL void par_writer( INT t, void *exinf )
{
	char	p[96];
	UB	*buf, *rd;
	INT	r, i, fd;

	(void)exinf;
	buf = (UB *)Kmalloc(PAR_FILE);
	rd = (UB *)Kmalloc(PAR_FILE);
	if ( buf == NULL || rd == NULL ) {
		par_bad[t]++;
		goto out;
	}
	tm_sprintf((UB *)p, (UB *)"%s/w%d.bin", PAR_DIR, t);
	for ( r = 0; r < PAR_ROUNDS; r++ ) {
		for ( i = 0; i < PAR_FILE; i++ ) buf[i] = par_at(t, r, i);
		fd = fs_open(p, par_keep ? ( O_RDWR | O_CREAT ) : ( O_RDWR | O_CREAT | O_TRUNC ));
		if ( fd < 0 ) {
			par_bad[t]++;
			continue;
		}
		if ( fs_write(fd, buf, PAR_FILE) != PAR_FILE ) par_bad[t]++;
		if ( fs_lseek(fd, 0, SEEK_SET_) != 0 ) par_bad[t]++;
		if ( fs_read(fd, rd, PAR_FILE) != PAR_FILE || !mem_same(rd, buf, PAR_FILE) ) par_bad[t]++;
		if ( fs_close(fd) < EX_OK ) par_bad[t]++;

		/* the quarter of the shared file that is this task's */
		fd = fs_open(PAR_DIR "/shared.bin", O_RDWR);
		if ( fd < 0 ) {
			par_bad[t]++;
			continue;
		}
		if ( fs_pwrite(fd, buf, PAR_FILE / PAR_TASKS, (UD)t * ( PAR_FILE / PAR_TASKS ))
		     != PAR_FILE / PAR_TASKS ) par_bad[t]++;
		if ( fs_close(fd) < EX_OK ) par_bad[t]++;
	}
out:
	if ( buf != NULL ) Kfree(buf);
	if ( rd != NULL ) Kfree(rd);
	tk_sig_sem(par_sem, 1);
	tk_exd_tsk();
}

/*
 * A reader of the same volume meanwhile: a file no one writes, read
 * through and compared, as long as the writers go on. It is never kept
 * waiting for a whole write of theirs.
 */
LOCAL UD	par_reads, par_read_max, par_read_sum;

LOCAL void par_reader( INT t, void *exinf )
{
	UB	b[2048];
	INT	fd, i, n;
	UD	t0, d;

	(void)exinf;
	while ( !par_stop ) {
		t0 = ms_now();
		fd = fs_open(PAR_DIR "/still.bin", O_RDONLY);
		if ( fd < 0 ) {
			par_bad[t]++;
			break;
		}
		n = fs_read(fd, b, sizeof(b));
		fs_close(fd);
		d = ms_now() - t0;
		if ( d > par_read_max ) par_read_max = d;
		par_read_sum += d;
		par_reads++;
		if ( n != sizeof(b) ) par_bad[t]++;
		for ( i = 0; i < n; i++ ) if ( b[i] != (UB)( i * 3 ) ) { par_bad[t]++; break; }
		tk_dly_tsk(1);
	}
	tk_sig_sem(par_sem, 1);
	tk_exd_tsk();
}

LOCAL void par_run( BOOL keep )
{
	T_CSEM	csem;
	T_CTSK	ctsk;
	UB	*all, b[2048];
	INT	i, t, fd, bad;
	UD	t0, took;
	ID	id;

	(void)fs_unlink(PAR_DIR "/shared.bin");
	(void)fs_unlink(PAR_DIR "/still.bin");
	for ( t = 0; t < PAR_TASKS; t++ ) {
		char	p[96];

		tm_sprintf((UB *)p, (UB *)"%s/w%d.bin", PAR_DIR, t);
		(void)fs_unlink(p);
	}
	(void)fs_rmdir(PAR_DIR);
	KT_ASSERT_ER(fs_mkdir(PAR_DIR), EX_OK);
	for ( i = 0; i < (INT)sizeof(b); i++ ) b[i] = (UB)( i * 3 );
	KT_ASSERT(file_put(PAR_DIR "/shared.bin", ""));
	fd = fs_open(PAR_DIR "/still.bin", O_WRONLY | O_CREAT | O_TRUNC);
	KT_ASSERT(fd >= 0);
	if ( fd < 0 ) return;
	KT_ASSERT_EQ(fs_write(fd, b, sizeof(b)), (INT)sizeof(b));
	KT_ASSERT_ER(fs_close(fd), EX_OK);

	csem.exinf = NULL;
	csem.sematr = TA_TFIFO;
	csem.isemcnt = 0;
	csem.maxsem = PAR_TASKS + 1;
	par_sem = tk_cre_sem(&csem);
	KT_ASSERT(par_sem > 0);
	if ( par_sem <= 0 ) return;
	par_stop = FALSE;
	par_keep = keep;
	par_reads = 0;
	par_read_max = 0;
	par_read_sum = 0;
	for ( i = 0; i <= PAR_TASKS; i++ ) par_bad[i] = 0;
	t0 = ms_now();
	for ( i = 0; i <= PAR_TASKS; i++ ) {
		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = ( i < PAR_TASKS ) ? (FP)par_writer : (FP)par_reader;
		ctsk.itskpri = KT_PRI_MAIN;
		ctsk.stksz   = 16384;
		ctsk.assprc  = 0;		/* any processor */
		id = tk_cre_tsk(&ctsk);
		KT_ASSERT(id > 0);
		if ( id > 0 ) KT_ASSERT_ER(tk_sta_tsk(id, i), E_OK);
	}
	for ( i = 0; i < PAR_TASKS; i++ ) {
		KT_ASSERT_ER(tk_wai_sem(par_sem, 1, 300000), E_OK);
	}
	took = ms_now() - t0;
	par_stop = TRUE;
	KT_ASSERT_ER(tk_wai_sem(par_sem, 1, 60000), E_OK);
	tk_del_sem(par_sem);
	for ( i = 0; i <= PAR_TASKS; i++ ) KT_ASSERT_EQ(par_bad[i], 0);
	tm_printf((UB *)"  FSIMP %d writers of %d KB x %d rounds%s: %d ms; %d reads meanwhile, the longest %d ms, %d ms in all\n",
		  PAR_TASKS, PAR_FILE / 1024, PAR_ROUNDS, keep ? " in place" : "", (INT)took,
		  (INT)par_reads, (INT)par_read_max, (INT)par_read_sum);

	/* the shared file: each quarter its writer's last round */
	all = (UB *)Kmalloc(PAR_FILE);
	KT_ASSERT(all != NULL);
	fd = fs_open(PAR_DIR "/shared.bin", O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( all != NULL && fd >= 0 ) {
		KT_ASSERT_EQ(fs_read(fd, all, PAR_FILE), PAR_FILE);
		bad = 0;
		for ( t = 0; t < PAR_TASKS; t++ ) {
			for ( i = 0; i < PAR_FILE / PAR_TASKS; i++ ) {
				if ( all[t * ( PAR_FILE / PAR_TASKS ) + i] != par_at(t, PAR_ROUNDS - 1, i) ) bad++;
			}
		}
		KT_ASSERT_EQ(bad, 0);
	}
	if ( fd >= 0 ) fs_close(fd);
	if ( all != NULL ) Kfree(all);

	(void)fs_unlink(PAR_DIR "/shared.bin");
	(void)fs_unlink(PAR_DIR "/still.bin");
	for ( t = 0; t < PAR_TASKS; t++ ) {
		char	p[96];

		tm_sprintf((UB *)p, (UB *)"%s/w%d.bin", PAR_DIR, t);
		KT_ASSERT_ER(fs_unlink(p), EX_OK);
	}
	KT_ASSERT_ER(fs_rmdir(PAR_DIR), EX_OK);
}

LOCAL void test_parallel( void )
{
	par_run(FALSE);
	par_run(TRUE);
}

/* ---------------------------------------------------------------- extended attributes */

#define XA_DIR		"/tmp/ktest fsimp xa"
#define XA_FILE		XA_DIR "/f.txt"

/* Whether the metadata of path is JSON still */
LOCAL BOOL meta_json( CONST char *path )
{
	TS_UUID	u;
	T_JSON	root;
	UB	*j = NULL;
	INT	n;
	BOOL	ok;

	if ( knl_objfs_obj_of(path, &u) < EX_OK ) return FALSE;
	n = knl_ob_meta_all(&u, 0, &j, NULL);
	ok = ( n > 0 && js_parse(j, n, &root) >= E_OK );
	if ( j != NULL ) Kfree(j);
	return ok;
}

/*
 * The extended attributes of the user's namespace, as setxattr and the
 * rest have them: set, read, listed, replaced, taken out; what is refused
 * refused with Linux's error; a value with any bytes in it, a name with
 * the characters JSON escapes; kept across chmod, which writes the
 * metadata too, and seen by a descriptor as by the path.
 */
LOCAL void test_xattr( void )
{
	UB	v[300], b[300];
	char	list[128];
	UB	*big;
	INT	i, fd;

	(void)fs_mkdir(XA_DIR);
	KT_ASSERT(file_put(XA_FILE, "body"));
	for ( i = 0; i < (INT)sizeof(v); i++ ) v[i] = (UB)( i * 7 );

	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_LIST, NULL, NULL, 0, 0), 0);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.a", b, sizeof(b), 0), EX_NODATA);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.a", v, 300, 0), EX_OK);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.q\"\\", v, 1, 0), EX_OK);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.empty", v, 0, 0), EX_OK);
	KT_ASSERT(meta_json(XA_FILE));

	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.a", NULL, 0, 0), 300);
	knl_memset(b, 0, sizeof(b));
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.a", b, sizeof(b), 0), 300);
	KT_ASSERT(mem_same(b, v, 300));
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.a", b, 299, 0), EX_RANGE);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.q\"\\", b, sizeof(b), 0), 1);
	KT_ASSERT_EQ(b[0], v[0]);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.empty", b, sizeof(b), 0), 0);

	/* "user.a", "user.q\"\\", "user.empty", each ended with 0 */
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_LIST, NULL, NULL, 0, 0), 7 + 9 + 11);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_LIST, NULL, list, 10, 0), EX_RANGE);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_LIST, NULL, list, sizeof(list), 0), 27);
	KT_ASSERT(mem_same(list, "user.a\0user.q\"\\\0user.empty\0", 27));

	/* replacing, and what each flag refuses */
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.a", v, 3, FS_XA_CREATE), EX_EXIST);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.none", v, 3, FS_XA_REPLACE), EX_NODATA);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.a", v + 10, 5, FS_XA_REPLACE), EX_OK);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.a", b, sizeof(b), 0), 5);
	KT_ASSERT(mem_same(b, v + 10, 5));

	/* other namespaces, names and values too long, an empty name */
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, "trusted.x", v, 3, 0), EX_NOTSUP);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "security.selinux", b, sizeof(b), 0), EX_NODATA);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.", v, 3, 0), EX_INVAL);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, "", v, 3, 0), EX_RANGE);
	big = (UB *)Kmalloc(FS_XA_SIZE_MAX + 1);
	KT_ASSERT(big != NULL);
	if ( big != NULL ) {
		knl_memset(big, 'n', FS_XA_SIZE_MAX + 1);
		big[FS_XA_NAME_MAX + 1] = 0;
		KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, (CONST char *)big, v, 3, 0), EX_RANGE);
		knl_memset(big, 0x5A, FS_XA_SIZE_MAX + 1);
		KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.big", big, FS_XA_SIZE_MAX + 1, 0), EX_2BIG);
		KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_SET, "user.big", big, FS_XA_SIZE_MAX, 0), EX_OK);
		knl_memset(big, 0, FS_XA_SIZE_MAX);
		KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.big", big, FS_XA_SIZE_MAX, 0), FS_XA_SIZE_MAX);
		KT_ASSERT_EQ(big[0], 0x5A);
		KT_ASSERT_EQ(big[FS_XA_SIZE_MAX - 1], 0x5A);
		Kfree(big);
		KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_REMOVE, "user.big", NULL, 0, 0), EX_OK);
	}

	/* chmod writes the metadata (the x bits): they stay; a descriptor sees the same */
	KT_ASSERT_ER(fs_chmod(XA_FILE, 0755), EX_OK);
	KT_ASSERT_ER(fs_chmod(XA_FILE, 0644), EX_OK);
	fd = fs_open(XA_FILE, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		KT_ASSERT_EQ(fs_fxattr(fd, FS_XA_GET, "user.a", b, sizeof(b), 0), 5);
		KT_ASSERT_ER(fs_fxattr(fd, FS_XA_SET, "user.byfd", v, 2, 0), EX_OK);
		KT_ASSERT_ER(fs_close(fd), EX_OK);
	}
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_GET, "user.byfd", b, sizeof(b), 0), 2);

	/* a box keeps them too */
	KT_ASSERT_ER(fs_xattr(XA_DIR, 0, FS_XA_SET, "user.box", v, 4, 0), EX_OK);
	KT_ASSERT_EQ(fs_xattr(XA_DIR, 0, FS_XA_GET, "user.box", b, sizeof(b), 0), 4);

	/* taken out one by one: the member goes with the last */
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_REMOVE, "user.none", NULL, 0, 0), EX_NODATA);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_REMOVE, "user.a", NULL, 0, 0), EX_OK);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_REMOVE, "user.q\"\\", NULL, 0, 0), EX_OK);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_REMOVE, "user.empty", NULL, 0, 0), EX_OK);
	KT_ASSERT_ER(fs_xattr(XA_FILE, 0, FS_XA_REMOVE, "user.byfd", NULL, 0, 0), EX_OK);
	KT_ASSERT_EQ(fs_xattr(XA_FILE, 0, FS_XA_LIST, NULL, NULL, 0, 0), 0);
	KT_ASSERT(meta_json(XA_FILE));
	KT_ASSERT(file_is(XA_FILE, "body"));

	KT_ASSERT_ER(fs_unlink(XA_FILE), EX_OK);
	KT_ASSERT_ER(fs_rmdir(XA_DIR), EX_OK);
}

/* ---------------------------------------------------------------- telling the device what is free */

#define TRIM_DIR	"/tmp/ktest fsimp trim"
#define TRIM_LEN	( 4 * 1024 * 1024 )

LOCAL BOOL big_put( CONST char *path, UB *b, INT len, INT seed )
{
	INT	fd, i;
	BOOL	ok;

	for ( i = 0; i < len; i++ ) b[i] = (UB)( i * 7 + seed );
	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) return FALSE;
	ok = ( fs_write(fd, b, len) == len );
	if ( fs_close(fd) < EX_OK ) ok = FALSE;
	return ok;
}

LOCAL BOOL big_is( CONST char *path, UB *b, INT len, INT seed )
{
	INT	fd, i, n;

	fd = fs_open(path, O_RDONLY);
	if ( fd < 0 ) return FALSE;
	n = fs_read(fd, b, len);
	fs_close(fd);
	if ( n != len ) return FALSE;
	for ( i = 0; i < len; i++ ) if ( b[i] != (UB)( i * 7 + seed ) ) return FALSE;
	return TRUE;
}

/*
 * A pass that tells the device what is free (ts_trim_vol): a file kept
 * and one taken out before it, the blocks of the second told of once the
 * log has them, the first read back whole after, and a file written
 * after it read back whole. A device that takes no such request skips.
 */
LOCAL void test_trim( void )
{
	UB	*b;
	UD	n = 0, n2 = 0;
	ID	lv;
	ER	er;

	(void)fs_mkdir(TRIM_DIR);
	lv = log_of_path(TRIM_DIR);
	KT_ASSERT(lv > 0);
	b = (UB *)Kmalloc(TRIM_LEN);
	KT_ASSERT(b != NULL);
	if ( lv <= 0 || b == NULL ) {
		if ( b != NULL ) Kfree(b);
		return;
	}
	KT_ASSERT(big_put(TRIM_DIR "/keep.bin", b, TRIM_LEN, 1));
	KT_ASSERT(big_put(TRIM_DIR "/gone.bin", b, TRIM_LEN, 2));
	KT_ASSERT_ER(fs_unlink(TRIM_DIR "/gone.bin"), EX_OK);
	(void)ts_jrnl_durable(lv, ts_jrnl_next(lv));

	er = ts_trim_vol(lv, 1, TRUE, &n);
	if ( er == E_NOSPT ) {
		tm_printf((UB *)"  FSIMP trim: the device takes no discard\n");
	} else {
		KT_ASSERT_ER(er, E_OK);
		KT_ASSERT(n >= TRIM_LEN / TSFSBLK_BLOCK_SIZE);
		/* only the groups where a block was freed since: fewer, or none */
		KT_ASSERT_ER(ts_trim_vol(lv, 1, FALSE, &n2), E_OK);
		KT_ASSERT(n2 <= n);
		tm_printf((UB *)"  FSIMP trim: %d blocks told unused, then %d\n", (INT)n, (INT)n2);
	}
	KT_ASSERT(big_is(TRIM_DIR "/keep.bin", b, TRIM_LEN, 1));
	KT_ASSERT(big_put(TRIM_DIR "/after.bin", b, TRIM_LEN, 3));
	KT_ASSERT(big_is(TRIM_DIR "/after.bin", b, TRIM_LEN, 3));
	KT_ASSERT_ER(fs_unlink(TRIM_DIR "/after.bin"), EX_OK);
	KT_ASSERT_ER(fs_unlink(TRIM_DIR "/keep.bin"), EX_OK);
	KT_ASSERT_ER(fs_rmdir(TRIM_DIR), EX_OK);
	Kfree(b);
}

/*
 * The blocks kept back (ts_resv_blk): a twentieth of the volume, at most
 * a gigabyte; what statvfs says is free to the test (the system's) is
 * all that is free.
 */
LOCAL void test_resv( void )
{
	T_FSSTAT	st;
	T_TSFSBLK_SB	sb;
	UD		free = 0, resv = 0, cap;
	ID		lv;

	(void)fs_mkdir(TRIM_DIR);
	lv = log_of_path(TRIM_DIR);
	KT_ASSERT(lv > 0);
	if ( lv <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(lv, &sb), E_OK);
	KT_ASSERT_ER(ts_resv_blk(lv, &free, &resv), E_OK);
	cap = (UD)1024 * 1024 * 1024 / TSFSBLK_BLOCK_SIZE;
	KT_ASSERT(resv <= cap);
	KT_ASSERT(resv == cap || resv + 1 >= sb.total_blocks / 20);
	KT_ASSERT(resv <= sb.total_blocks / 20 + 1);
	KT_ASSERT_ER(fs_statvfs(TRIM_DIR, &st), EX_OK);
	tm_printf((UB *)"  FSIMP reserve %d of %d blocks, %d free, statvfs %d free\n",
		  (INT)resv, (INT)sb.total_blocks, (INT)free, (INT)st.bfree);
	KT_ASSERT_ER(fs_rmdir(TRIM_DIR), EX_OK);
}

EXPORT void ktest_fsimp( void )
{
	KT_RUN(test_trim);
	KT_RUN(test_resv);
	KT_RUN(test_bench);
	KT_RUN(test_rename_over);
	KT_RUN(test_parallel);
	KT_RUN(test_xattr);
}
