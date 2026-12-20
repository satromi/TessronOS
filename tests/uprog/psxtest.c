/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	psxtest.c
 *	A POSIX program the tests start (tests/ktest/ktest_psx.c, design
 *	5.8.6): what it was given -- its words, its environment, its place,
 *	its descriptors -- and the calls of lib/libposix it makes, written
 *	to its standard output one line each, "ok ..." or "ng ...".
 *
 *	psxtest args A B C	the words, a line each
 *	psxtest cat		its standard input to its standard output
 *	psxtest exit N		ends with N
 *	psxtest pipe		a child of its own through a pipe, and waited for
 *	psxtest sig		a signal caught, held back and let through, an alarm
 *	psxtest kill		waits for a signal that ends it by default
 *	psxtest tty		reads a line from its terminal, as given
 *	psxtest names		NAME_MAX as pathconf, limits.h and struct dirent
 *				have it; a name that long made, one longer refused
 *	psxtest links		symbolic links (link objects, design 7.2): made,
 *				read, followed, a loop (ELOOP), one leading
 *				nowhere (ENOENT), realpath, taken out
 *	psxtest trav D...	once a line comes on its standard input (the
 *				test has given it its credentials by then):
 *				each D/f looked up (stat), each D listed
 *				(opendir, readdir), made the working directory
 *				(chdir, fchdir), "ok" or the errno's name
 *	psxtest prw D		pread and pwrite at offsets, the offset not moved;
 *				pread of a pipe ESPIPE; "ok prw"
 *	psxtest ftime D	a file's times to the nanosecond: two writes differ
 *				in st_mtim, futimens and utimensat set them,
 *				UTIME_OMIT leaves one; "ok ftime"
 *	psxtest prwc K FD I D	one of the processes sharing open file FD (K: w,
 *				r, a or v; test_prw_psx); answers 0 when content
 */

#include <sys/types.h>
#include <sys/wait.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <limits.h>
#include <sys/stat.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/uio.h>

extern char	**environ;

static volatile int	got_usr1, got_alrm;

static void on_usr1( int s )	{ (void)s; got_usr1++; }
static void on_alrm( int s )	{ (void)s; got_alrm++; }

static int t_pipe( const char *self )
{
	posix_spawn_file_actions_t fa;
	char	*argv[] = { (char *)self, (char *)"args", (char *)"hello", (char *)"world", NULL };
	char	buf[256];
	int	fds[2], st = 0, n, got = 0;
	pid_t	pid;

	if ( pipe(fds) < 0 ) {
		printf("ng pipe %d\n", errno);
		return 1;
	}
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
	posix_spawn_file_actions_addclose(&fa, fds[0]);
	posix_spawn_file_actions_addclose(&fa, fds[1]);
	n = posix_spawn(&pid, self, &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(fds[1]);
	if ( n != 0 ) {
		printf("ng spawn %d\n", n);
		return 1;
	}
	while ( ( n = (int)read(fds[0], buf + got, sizeof(buf) - 1 - (size_t)got) ) > 0 ) got += n;
	buf[got] = 0;
	close(fds[0]);
	if ( waitpid(pid, &st, 0) != pid ) {
		printf("ng waitpid %d\n", errno);
		return 1;
	}
	if ( strcmp(buf, "arg hello\narg world\n") != 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0 ) {
		printf("ng child said [%s] status %x\n", buf, st);
		return 1;
	}
	printf("ok pipe\n");
	return 0;
}

static int t_sig( void )
{
	struct sigaction sa;
	sigset_t	m;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_usr1;
	sigaction(SIGUSR1, &sa, NULL);
	kill(getpid(), SIGUSR1);
	if ( got_usr1 != 1 ) {
		printf("ng caught %d\n", got_usr1);
		return 1;
	}
	sigemptyset(&m);
	sigaddset(&m, SIGUSR1);
	sigprocmask(SIG_BLOCK, &m, NULL);
	kill(getpid(), SIGUSR1);
	if ( got_usr1 != 1 ) {
		printf("ng held %d\n", got_usr1);
		return 1;
	}
	sigprocmask(SIG_UNBLOCK, &m, NULL);
	getpid();
	if ( got_usr1 != 2 ) {
		printf("ng let through %d\n", got_usr1);
		return 1;
	}
	sa.sa_handler = on_alrm;
	sigaction(SIGALRM, &sa, NULL);
	alarm(1);
	if ( sleep(5) == 0 || got_alrm != 1 ) {
		printf("ng alarm %d\n", got_alrm);
		return 1;
	}
	printf("ok sig\n");
	return 0;
}

static int t_names( void )
{
	static char	path[NAME_MAX + 8];
	struct dirent	*e;
	DIR		*d;
	long		pc = pathconf("/tmp", _PC_NAME_MAX);
	int		fd, found = 0, i;

	printf("names pc %ld max %d dname %d\n", pc, (int)NAME_MAX, (int)sizeof(e->d_name));
	strcpy(path, "/tmp/");
	for ( i = 0; i < NAME_MAX; i++ ) path[5 + i] = (char)( 'a' + i % 26 );
	path[5 + NAME_MAX] = 0;
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	printf("names make %s\n", ( fd >= 0 ) ? "ok" : strerror(errno));
	if ( fd >= 0 ) close(fd);
	d = opendir("/tmp");
	while ( d != NULL && ( e = readdir(d) ) != NULL ) {
		if ( strcmp(e->d_name, path + 5) == 0 ) found = 1;
	}
	if ( d != NULL ) closedir(d);
	printf("names listed %d\n", found);
	(void)unlink(path);

	path[5 + NAME_MAX] = 'z';			/* one byte more */
	path[6 + NAME_MAX] = 0;
	fd = open(path, O_WRONLY | O_CREAT, 0644);
	printf("names long %s\n", ( fd < 0 && errno == ENAMETOOLONG ) ? "refused" : "taken");
	if ( fd >= 0 ) {
		close(fd);
		(void)unlink(path);
	}
	return 0;
}

static int t_links( void )
{
	static const char *const gone[] = {
		"/tmp/plk/l", "/tmp/plk/loop1", "/tmp/plk/loop2", "/tmp/plk/dang", "/tmp/plk/dl", "/tmp/plk/d/g",
		"/tmp/plk/f"
	};
	char		b[256], *rp;
	struct stat	st;
	ssize_t		n;
	int		fd;
	unsigned	i;

	for ( i = 0; i < sizeof(gone) / sizeof(gone[0]); i++ ) (void)unlink(gone[i]);
	(void)rmdir("/tmp/plk/d");
	(void)mkdir("/tmp/plk", 0755);
	(void)mkdir("/tmp/plk/d", 0755);
	fd = open("/tmp/plk/f", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if ( fd < 0 || write(fd, "hello\n", 6) != 6 ) {
		printf("ng links file %s\n", strerror(errno));
		return 1;
	}
	close(fd);
	printf("links make %s\n", ( symlink("f", "/tmp/plk/l") == 0 ) ? "ok" : strerror(errno));
	n = readlink("/tmp/plk/l", b, sizeof(b));
	printf("links readlink [%.*s]\n", ( n < 0 ) ? 0 : (int)n, b);
	printf("links lstat %s\n", ( lstat("/tmp/plk/l", &st) == 0 && S_ISLNK(st.st_mode) ) ? "link" : "not a link");
	n = stat("/tmp/plk/l", &st);		/* before the size is read: the order of a call's arguments is not fixed */
	printf("links stat %s %ld\n", ( n == 0 && S_ISREG(st.st_mode) ) ? "file" : "not a file", (long)st.st_size);
	fd = open("/tmp/plk/l", O_RDONLY);
	n = ( fd >= 0 ) ? read(fd, b, sizeof(b) - 1) : -1;
	if ( fd >= 0 ) close(fd);
	if ( n < 0 ) n = 0;
	b[n] = 0;
	printf("links read [%s]\n", b);
	fd = open("/tmp/plk/l", O_RDONLY | O_NOFOLLOW);
	printf("links nofollow %s\n", ( fd < 0 && errno == ELOOP ) ? "ELOOP" : "opened");
	if ( fd >= 0 ) close(fd);
	/* a link to a directory, a name after it */
	(void)symlink("d", "/tmp/plk/dl");
	fd = open("/tmp/plk/dl/g", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if ( fd >= 0 ) close(fd);
	printf("links through %s\n", ( stat("/tmp/plk/d/g", &st) == 0 ) ? "ok" : strerror(errno));
	(void)symlink("loop2", "/tmp/plk/loop1");
	(void)symlink("loop1", "/tmp/plk/loop2");
	fd = open("/tmp/plk/loop1", O_RDONLY);
	printf("links loop %s\n", ( fd < 0 && errno == ELOOP ) ? "ELOOP" : strerror(errno));
	if ( fd >= 0 ) close(fd);
	(void)symlink("nothere", "/tmp/plk/dang");
	fd = open("/tmp/plk/dang", O_RDONLY);
	printf("links dangling %s\n", ( fd < 0 && errno == ENOENT ) ? "ENOENT" : strerror(errno));
	if ( fd >= 0 ) close(fd);
	printf("links notlink %s\n", ( readlink("/tmp/plk/f", b, sizeof(b)) < 0 && errno == EINVAL ) ? "EINVAL" : "read");
	rp = realpath("/tmp/plk/dl/g", NULL);
	printf("links realpath %s\n", ( rp != NULL ) ? rp : strerror(errno));
	free(rp);
	printf("links unlink %s\n", ( unlink("/tmp/plk/l") == 0 && lstat("/tmp/plk/l", &st) < 0 ) ? "ok" : "left");
	printf("links target %s\n", ( stat("/tmp/plk/f", &st) == 0 ) ? "kept" : "gone");
	for ( i = 0; i < sizeof(gone) / sizeof(gone[0]); i++ ) (void)unlink(gone[i]);
	(void)rmdir("/tmp/plk/d");
	(void)rmdir("/tmp/plk");
	return 0;
}

static const char *err_name( int e )
{
	return ( e == EACCES ) ? "EACCES" : ( e == ENOENT ) ? "ENOENT" : ( e == ENOTDIR ) ? "ENOTDIR"
	     : strerror(e);
}

static int t_trav( int argc, char **argv )
{
	char		b[512], home[PATH_MAX];
	struct stat	st;
	struct dirent	*de;
	DIR		*d;
	int		i, n, e, fd;

	(void)read(0, b, sizeof(b));
	if ( getcwd(home, sizeof(home)) == NULL ) strcpy(home, "/");
	for ( i = 2; i < argc; i++ ) {
		e = ( chdir(argv[i]) == 0 ) ? 0 : errno;
		printf("trav cd %s %s\n", argv[i], ( e == 0 ) ? "ok" : err_name(e));
		(void)chdir(home);
		fd = open(argv[i], O_RDONLY | O_DIRECTORY);
		e = ( fd < 0 ) ? errno : ( fchdir(fd) == 0 ) ? 0 : errno;
		printf("trav fcd %s %s\n", argv[i], ( e == 0 ) ? "ok" : err_name(e));
		if ( fd >= 0 ) close(fd);
		(void)chdir(home);
		snprintf(b, sizeof(b), "%s/f", argv[i]);
		e = ( stat(b, &st) == 0 ) ? 0 : errno;
		printf("trav stat %s %s\n", argv[i], ( e == 0 ) ? "ok" : err_name(e));
		d = opendir(argv[i]);
		if ( d == NULL ) {
			printf("trav list %s %s\n", argv[i], err_name(errno));
			continue;
		}
		n = 0;
		errno = 0;
		while ( ( de = readdir(d) ) != NULL ) n++;
		e = errno;
		closedir(d);
		printf("trav list %s %s\n", argv[i], ( e == 0 && n > 0 ) ? "ok" : ( e == 0 ) ? "empty" : err_name(e));
	}
	return 0;
}

/* getpwuid, getpwnam and getgrgid as /etc/passwd and /etc/group say (design 8.7.10) */
static int t_pw( void )
{
	struct passwd	*p;
	struct group	*g;
	char		name[256], dir[512];

	p = getpwuid(getuid());
	if ( p == NULL ) {
		printf("pw self none\n");
		return 1;
	}
	snprintf(name, sizeof(name), "%s", p->pw_name);
	snprintf(dir, sizeof(dir), "%s", p->pw_dir);
	printf("pw self %u %s %s %s\n", (unsigned int)p->pw_uid, name, dir, p->pw_shell);
	p = getpwnam(name);
	printf("pw nam %d\n", p != NULL && p->pw_uid == getuid() && strcmp(p->pw_dir, dir) == 0);
	p = getpwuid(0);
	printf("pw root %s %s\n", p ? p->pw_name : "-", p ? p->pw_dir : "-");
	g = getgrgid(100);
	printf("gr users %s\n", g ? g->gr_name : "-");
	g = getgrgid(0);
	printf("gr wheel %s %s\n", g ? g->gr_name : "-", ( g && g->gr_mem[0] ) ? g->gr_mem[0] : "-");
	return 0;
}

/*
 * prwc: one of the processes the test starts at once, all handed one
 * open file as descriptor FD. w: pread and pwrite at offsets of its
 * own, each reading back what it wrote; r: read of the shared
 * descriptor, each read's records in a row, what it got written to
 * DIR/psxprs.IDX; a: O_APPEND writes (IDX 0 and 1 through the shared
 * open file, the rest through one of their own); v: writev of two pieces
 * at the shared offset
 */
#define PR_N		4		/* processes */
#define PR_BLK		256
#define PR_NBLK		64
#define PR_ROUNDS	500
#define PR_RREC		8
#define PA_ROUNDS	200
#define PA_LEN		32

static void pr_path( char *out, size_t max, const char *dir, const char *name, int idx )
{
	if ( idx < 0 ) snprintf(out, max, "%s/%s", dir, name);
	else snprintf(out, max, "%s/%s.%d", dir, name, idx);
}

/* One child: w (at offsets), r (the shared read, what it got to DIR/psxprs.IDX), a (appends) */
static int t_prwc( char **argv )
{
	int	fd = atoi(argv[3]), me = atoi(argv[4]), r, k, b;
	const char *dir = argv[5];
	char	path[256];

	if ( strcmp(argv[2], "w") == 0 ) {
		unsigned char w[PR_BLK], g[PR_BLK];

		for ( r = 0; r < PR_ROUNDS; r++ ) {
			b = me + PR_N * ( r % ( PR_NBLK / PR_N ) );
			for ( k = 0; k < PR_BLK; k++ ) w[k] = (unsigned char)( me * 61 + r * 7 + k );
			if ( pwrite(fd, w, PR_BLK, (off_t)b * PR_BLK) != PR_BLK ) return 10;
			if ( pread(fd, g, PR_BLK, (off_t)b * PR_BLK) != PR_BLK ) return 11;
			if ( memcmp(w, g, PR_BLK) != 0 ) return 12;
		}
		return 0;
	}
	if ( strcmp(argv[2], "r") == 0 ) {
		unsigned long rec[PR_RREC];
		ssize_t	n;
		int	out;

		pr_path(path, sizeof(path), dir, "psxprs", me);
		out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if ( out < 0 ) return 20;
		while ( ( n = read(fd, rec, sizeof(rec)) ) > 0 ) {
			if ( n % (ssize_t)sizeof(rec[0]) != 0 ) return 21;
			for ( k = 1; k < (int)( n / (ssize_t)sizeof(rec[0]) ); k++ ) {
				if ( rec[k] != rec[k - 1] + 1 ) return 22;	/* another read came between */
			}
			if ( write(out, rec, (size_t)n) != n ) return 23;
		}
		close(out);
		return ( n < 0 ) ? 24 : 0;
	}
	if ( strcmp(argv[2], "v") == 0 ) {
		unsigned char c[PA_LEN];
		struct iovec v[2];

		/* writev in two pieces at the shared offset: the pair is one write */
		for ( r = 0; r < PA_ROUNDS; r++ ) {
			memset(c, ( me << 6 ) | ( r & 63 ), sizeof(c));
			v[0].iov_base = c;
			v[0].iov_len = 8;
			v[1].iov_base = c + 8;
			v[1].iov_len = PA_LEN - 8;
			if ( writev(fd, v, 2) != PA_LEN ) return 40;
		}
		return 0;
	}
	if ( strcmp(argv[2], "a") == 0 ) {
		unsigned char c[PA_LEN];

		if ( me >= 2 ) {
			pr_path(path, sizeof(path), dir, "psxpapd.bin", -1);
			fd = open(path, O_WRONLY | O_APPEND);
			if ( fd < 0 ) return 30;
		}
		for ( r = 0; r < PA_ROUNDS; r++ ) {
			memset(c, ( me << 6 ) | ( r & 63 ), sizeof(c));
			if ( write(fd, c, PA_LEN) != PA_LEN ) return 31;
		}
		return 0;
	}
	return 9;
}

/*
 * prw in one process: pread and pwrite at offsets, the descriptor's
 * offset not moved, a negative offset EINVAL; pread and pwrite of a
 * pipe ESPIPE. The processes sharing one open file are prwc, started
 * by the test (tests/ktest/ktest_psx.c test_prw_psx).
 */
static int t_prw( const char *dir )
{
	char	path[256], b[8], c;
	int	fd, p[2];

	pr_path(path, sizeof(path), dir, "psxprw1.bin", -1);
	fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if ( fd < 0 || write(fd, "0123456789", 10) != 10 || lseek(fd, 3, SEEK_SET) != 3 ) {
		printf("ng prw make %d\n", errno);
		return 1;
	}
	if ( pwrite(fd, "ab", 2, 6) != 2 || pread(fd, b, 4, 5) != 4 || memcmp(b, "5ab8", 4) != 0
	     || pread(fd, b, 4, 9) != 1 || pread(fd, b, 4, 20) != 0 ) {
		printf("ng prw at offsets %d\n", errno);
		return 1;
	}
	if ( lseek(fd, 0, SEEK_CUR) != 3 || read(fd, b, 1) != 1 || b[0] != '3' ) {
		printf("ng prw offset moved\n");
		return 1;
	}
	errno = 0;
	if ( pread(fd, b, 1, -1) != -1 || errno != EINVAL ) {
		printf("ng prw negative %d\n", errno);
		return 1;
	}
	close(fd);
	unlink(path);
	if ( pipe(p) < 0 ) return 1;
	errno = 0;
	if ( pread(p[0], &c, 1, 0) != -1 || errno != ESPIPE ) {
		printf("ng prw pipe pread %d\n", errno);
		return 1;
	}
	errno = 0;
	if ( pwrite(p[1], "y", 1, 0) != -1 || errno != ESPIPE ) {
		printf("ng prw pipe pwrite %d\n", errno);
		return 1;
	}
	close(p[0]);
	close(p[1]);
	printf("ok prw\n");
	return 0;
}

/* the times of a file in D to the nanosecond (design 7.3) */
static int t_ftime( const char *dir )
{
	char		path[256];
	struct stat	a, b;
	struct timespec	t[2];
	int		fd;

	pr_path(path, sizeof(path), dir, "psxftime.bin", -1);
	fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if ( fd < 0 || write(fd, "x", 1) != 1 || fstat(fd, &a) != 0 || write(fd, "y", 1) != 1 || fstat(fd, &b) != 0 ) {
		printf("ng ftime make %d\n", errno);
		return 1;
	}
	if ( !( b.st_mtim.tv_sec > a.st_mtim.tv_sec
	     || ( b.st_mtim.tv_sec == a.st_mtim.tv_sec && b.st_mtim.tv_nsec > a.st_mtim.tv_nsec ) ) ) {
		printf("ng ftime same %ld.%09ld\n", (long)b.st_mtim.tv_sec, (long)b.st_mtim.tv_nsec);
		return 1;
	}
	t[0].tv_sec = 1000000000;
	t[0].tv_nsec = 5;
	t[1].tv_sec = 1100000000;
	t[1].tv_nsec = 123456789;
	if ( futimens(fd, t) != 0 || stat(path, &a) != 0
	     || a.st_mtim.tv_sec != 1100000000 || a.st_mtim.tv_nsec != 123456789
	     || a.st_atim.tv_sec != 1000000000 || a.st_atim.tv_nsec != 5 ) {
		printf("ng ftime futimens %d\n", errno);
		return 1;
	}
	t[0].tv_nsec = UTIME_OMIT;
	t[1].tv_sec = 1200000000;
	t[1].tv_nsec = 7;
	if ( utimensat(AT_FDCWD, path, t, 0) != 0 || fstat(fd, &a) != 0
	     || a.st_mtim.tv_sec != 1200000000 || a.st_mtim.tv_nsec != 7 || a.st_atim.tv_nsec != 5 ) {
		printf("ng ftime utimensat %d\n", errno);
		return 1;
	}
	close(fd);
	unlink(path);
	printf("ok ftime\n");
	return 0;
}

int main( int argc, char **argv )
{
	int	i;

	if ( argc < 2 ) {
		printf("ng no words\n");
		return 2;
	}
	if ( strcmp(argv[1], "args") == 0 ) {
		for ( i = 2; i < argc; i++ ) printf("arg %s\n", argv[i]);
		return 0;
	}
	if ( strcmp(argv[1], "env") == 0 ) {
		char	cwd[256];

		printf("env HOME=%s cwd=%s\n", getenv("HOME") ? getenv("HOME") : "-",
		       getcwd(cwd, sizeof(cwd)) ? cwd : "-");
		return 0;
	}
	if ( strcmp(argv[1], "cat") == 0 ) {
		char	b[512];
		ssize_t	n;

		while ( ( n = read(0, b, sizeof(b)) ) > 0 ) write(1, b, (size_t)n);
		return 0;
	}
	if ( strcmp(argv[1], "exit") == 0 ) {
		return ( argc > 2 ) ? atoi(argv[2]) : 0;
	}
	if ( strcmp(argv[1], "pipe") == 0 ) {
		return t_pipe(argv[0]);
	}
	if ( strcmp(argv[1], "sig") == 0 ) {
		return t_sig();
	}
	if ( strcmp(argv[1], "kill") == 0 ) {
		printf("ready\n");
		fflush(stdout);
		for ( ;; ) pause();
	}
	if ( strcmp(argv[1], "tty") == 0 ) {
		char	b[128];
		ssize_t	n;

		printf("tty %d\n", isatty(0));
		fflush(stdout);
		n = read(0, b, sizeof(b) - 1);
		if ( n < 0 ) n = 0;
		b[n] = 0;
		printf("line [%s]\n", b);
		return 0;
	}
	if ( strcmp(argv[1], "names") == 0 ) {
		return t_names();
	}
	if ( strcmp(argv[1], "links") == 0 ) {
		return t_links();
	}
	if ( strcmp(argv[1], "trav") == 0 ) {
		return t_trav(argc, argv);
	}
	if ( strcmp(argv[1], "pw") == 0 ) {
		return t_pw();
	}
	if ( strcmp(argv[1], "prw") == 0 && argc > 2 ) {
		return t_prw(argv[2]);
	}
	if ( strcmp(argv[1], "ftime") == 0 && argc > 2 ) {
		return t_ftime(argv[2]);
	}
	if ( strcmp(argv[1], "prwc") == 0 && argc > 5 ) {
		return t_prwc(argv);
	}
	printf("ng what is %s\n", argv[1]);
	return 2;
}
