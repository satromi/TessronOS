/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lt_pty.c
 *	A program of the POSIX layer started on a pseudo terminal of its
 *	own, for a window that is its terminal (design 5.8.4, 16.5.19)
 *
 *	The master is opened from /dev/ptmx and kept by the caller; the
 *	slave, /dev/ptsN, is handed to the program as its descriptors 0, 1
 *	and 2 and made the terminal of the session it leads. The program is
 *	started with ts_spn_obj and the start-up argument of the POSIX layer
 *	(lib/libposix/psx_start.c): a magic, its numbers, the POSIX number
 *	of each descriptor handed over, then argv, the environment and the
 *	place it starts in. The size the window holds goes to the pty
 *	before it starts and whenever it changes (FS_IOC_SWINSZ, which tells
 *	the foreground group SIGWINCH). The caller is told at its channel
 *	when the program writes -- OB_E_CHANGE of record 1 of the slave's
 *	device object -- and when it ends -- OB_E_EXIT of its process object.
 */

#include "lterm.h"
#include <ts/proc.h>
#include <ts/fs.h>
#include <ts/psx.h>
#include <ts/umem.h>
#include <ts/uapp.h>

#define PSX_MAGIC	"\0TSPX1\0"	/* lib/libposix/psx_start.c: the spawn's form */
#define PSX_AF_SETCTTY	0x0002		/* the slave on descriptor 0 the session's terminal */
#define PTY_PAGE	4096

/* ---------------------------------------------------------------- notices */

EXPORT ID lt_watch( ID port, CONST TS_UUID *u, INT recno, UINT ev )
{
	T_OBNTF	req;
	ID	k;

	if ( port <= 0 ) return 0;
	k = ob_opn_obj(u, OB_OP_ATRRD);
	if ( k <= 0 ) return 0;
	memset(&req, 0, sizeof(req));
	req.events = ev;
	if ( ob_ntf_evt(k, recno, &req, port) <= 0 ) {
		ob_cls_obj(k);
		return 0;
	}
	return k;
}

EXPORT void lt_unwatch( ID *p_key )
{
	if ( *p_key > 0 ) ob_cls_obj(*p_key);
	*p_key = 0;
}

/* The object of the device of that name ("pts3"): found among the device objects */
LOCAL BOOL dev_named( CONST UB *name, TS_UUID *u )
{
	TS_UUID	ids[16], last;
	UB	nm[32];
	SZ	need;
	INT	cnt, i, k, all = 0;

	do {
		cnt = 0;
		if ( ob_lst_obj(OB_T_DEVICE, 0, ( all > 0 ) ? &last : NULL, ids, 16, &cnt) < E_OK ) break;
		for ( i = 0; i < cnt; i++ ) {
			need = 0;
			if ( ob_ref_nam(&ids[i], nm, sizeof(nm), &need) < E_OK || need > (SZ)sizeof(nm) ) continue;
			for ( k = 0; name[k] != 0 && nm[k] == name[k]; k++ ) ;
			if ( name[k] == 0 && nm[k] == 0 ) {
				*u = ids[i];
				return TRUE;
			}
		}
		if ( cnt > 0 ) last = ids[cnt - 1];
		all += cnt;
	} while ( cnt == 16 );
	return FALSE;
}

EXPORT ID lt_pid_of( CONST TS_UUID *pu )
{
	UB	b[16];
	SZ	asz = 0;
	ID	key, n = 0;
	INT	i;

	/* the number its metadata says (tessronos.process.pid), not its name */
	key = ob_opn_obj(pu, OB_OP_ATRRD);
	if ( key <= 0 ) return 0;
	if ( ob_get_atv(key, (CONST UB *)"tessronos.process.pid", b, sizeof(b) - 1, &asz) < E_OK ) asz = 0;
	ob_cls_obj(key);
	for ( i = 0; i < (INT)asz && b[i] >= '0' && b[i] <= '9'; i++ ) n = n * 10 + ( b[i] - '0' );
	return n;
}

/* The process object of the process numbered n: found among the process objects */
LOCAL BOOL proc_of( ID n, TS_UUID *u )
{
	TS_UUID	ids[16], last;
	INT	cnt, i, all = 0;

	do {
		cnt = 0;
		if ( ob_lst_obj(OB_T_PROCESS, 0, ( all > 0 ) ? &last : NULL, ids, 16, &cnt) < E_OK ) break;
		for ( i = 0; i < cnt; i++ ) {
			if ( lt_pid_of(&ids[i]) == n ) {
				*u = ids[i];
				return TRUE;
			}
		}
		if ( cnt > 0 ) last = ids[cnt - 1];
		all += cnt;
	} while ( cnt == 16 );
	return FALSE;
}

/* Whether the member at path of the metadata is the JSON text want, whole */
LOCAL BOOL atv_is( ID key, CONST char *path, CONST char *want )
{
	UB	b[16];
	SZ	asz = 0;
	INT	i, n = (INT)strlen(want);

	/* the one member asked for, whatever the length of the rest */
	if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b), &asz) < E_OK || asz != (SZ)n ) return FALSE;
	for ( i = 0; i < n && b[i] == (UB)want[i]; i++ ) ;
	return (BOOL)( i == n );
}

/*
 * A program of the POSIX layer says so in its metadata. A Linux program
 * is an executable file: the file layer writes tessronos.exec.abi from
 * the ELF's brand note when the file is made executable, "linux" for one
 * without it, as the kernel takes such a program for a Linux one and
 * puts the start-up of the POSIX layer in the Linux form for it. Both
 * read their standard input, output and error as a terminal: started
 * any other way, a Linux program has no descriptors at all, so that a
 * shell reads the end of its input at once and what it writes goes
 * nowhere.
 */
EXPORT BOOL lt_takes_pty( CONST TS_UUID *prog )
{
	ID	key;
	BOOL	yes;

	key = ob_opn_obj(prog, OB_OP_ATRRD);
	if ( key <= 0 ) return FALSE;
	yes = (BOOL)( atv_is(key, "tessronos.program.posix", "true")
		   || atv_is(key, "tessronos.exec.abi", "\"linux\"") );
	ob_cls_obj(key);
	return yes;
}

/* ---------------------------------------------------------------- the start-up argument */

typedef struct {
	UB	*b;
	INT	at, cap;
} BLOB;

LOCAL void put_str( BLOB *a, CONST UB *s, BOOL unescape )
{
	for ( ; *s != 0 && a->at < a->cap - 2; s++ ) {
		if ( unescape && *s == '\\' && s[1] != 0 ) s++;
		a->b[a->at++] = *s;
	}
	a->b[a->at++] = 0;
}

/* name=number, one string */
LOCAL void put_var( BLOB *a, CONST char *name, INT v )
{
	UB	num[16];

	(void)lt_num(num, v);
	put_str(a, (CONST UB *)name, FALSE);
	a->at--;
	put_str(a, num, FALSE);
}

/*
 * The HOME of the person starting it (ts_home: their own object), ""
 * when they have none; one program is started at a time by a caller,
 * and the callers that start them are one task each
 */
LOCAL char	pty_home[FS_PATH_MAX];

#define HOME_BIN	"/.local/bin:"		/* put before PATH: where a person's own programs go (XDG) */

LOCAL BOOL is_var( CONST char *e, CONST char *name )
{
	INT	i;

	for ( i = 0; name[i] != 0; i++ ) {
		if ( e[i] != name[i] ) return FALSE;
	}
	return TRUE;
}

/*
 * The size of the start-up argument of those words, that environment
 * and that place: E_LIMIT when it is larger than a process may be started
 * with
 */
LOCAL INT blob_size( CONST UB *name, INT argc, UB **argv, CONST char *const *env, CONST UB *place )
{
	SZ	n = 8 + 8 * 4 + 3 * 4 + 2 * 24 + 16;	/* the head, the descriptors, LINES= and COLUMNS= */
	SZ	hl = (SZ)strlen(pty_home);
	INT	i;

	n += (SZ)strlen((CONST char *)name) + 1;
	for ( i = 1; i < argc; i++ ) n += (SZ)strlen((CONST char *)argv[i]) + 1;
	for ( i = 0; env != NULL && env[i] != NULL; i++ ) n += (SZ)strlen(env[i]) + 1;
	if ( hl > 0 ) n += 5 + hl + 1 + hl + sizeof(HOME_BIN);	/* HOME=, and PATH's head */
	n += (SZ)strlen(( place != NULL ) ? (CONST char *)place : ( hl > 0 ) ? pty_home : "/") + 1;
	if ( n > TS_SPN_ARG_MAX ) return E_LIMIT;
	return (INT)n;
}

LOCAL INT make_blob( BLOB *a, CONST UB *name, INT argc, UB **argv, CONST char *const *env,
		     CONST UB *place, INT rows, INT cols, BOOL unescape )
{
	UW	*h = (UW *)( a->b + 8 );
	INT	i, envc = 0;

	for ( i = 0; i < 8; i++ ) a->b[i] = (UB)PSX_MAGIC[i];
	a->at = 8 + 8 * 4;
	h[1] = (UW)argc;
	h[3] = 3;
	h[4] = 022;
	h[5] = PSX_AF_SETCTTY;
	h[6] = (UW)a->at;
	for ( i = 0; i < 3; i++ ) ((UW *)( a->b + a->at ))[i] = (UW)i;
	a->at += 3 * 4;
	h[7] = (UW)a->at;
	put_str(a, name, FALSE);
	for ( i = 1; i < argc; i++ ) put_str(a, argv[i], unescape);
	for ( i = 0; env != NULL && env[i] != NULL; i++ ) {
		if ( pty_home[0] != 0 && is_var(env[i], "HOME=") ) continue;
		if ( pty_home[0] != 0 && is_var(env[i], "PATH=") ) {
			/* PATH=<HOME>/.local/bin:<the caller's> */
			put_str(a, (CONST UB *)"PATH=", FALSE);
			a->at--;
			put_str(a, (CONST UB *)pty_home, FALSE);
			a->at--;
			put_str(a, (CONST UB *)HOME_BIN, FALSE);
			a->at--;
			put_str(a, (CONST UB *)env[i] + 5, FALSE);
		} else {
			put_str(a, (CONST UB *)env[i], FALSE);
		}
		envc++;
	}
	if ( pty_home[0] != 0 ) {
		put_str(a, (CONST UB *)"HOME=", FALSE);
		a->at--;
		put_str(a, (CONST UB *)pty_home, FALSE);
		envc++;
	}
	put_var(a, "LINES=", rows);
	put_var(a, "COLUMNS=", cols);
	envc += 2;
	put_str(a, ( place != NULL ) ? place : ( pty_home[0] != 0 ) ? (CONST UB *)pty_home : (CONST UB *)"/", FALSE);
	h[2] = (UW)envc;
	h[0] = (UW)a->at;
	return a->at;
}

/* ---------------------------------------------------------------- the pty */

LOCAL void set_size( INT fd, INT rows, INT cols )
{
	T_FSWINSZ	ws;

	ws.ws_row = (UH)rows;
	ws.ws_col = (UH)cols;
	ws.ws_xpixel = 0;
	ws.ws_ypixel = 0;
	(void)fs_ioctl(fd, FS_IOC_SWINSZ, &ws);
}

/* "pts" and the number */
LOCAL void pts_name( INT no, UB *out )
{
	INT	j = 3, nd = 0;
	UB	dg[12];

	out[0] = 'p';
	out[1] = 't';
	out[2] = 's';
	do {
		dg[nd++] = (UB)( '0' + no % 10 );
		no /= 10;
	} while ( no > 0 );
	while ( nd > 0 ) out[j++] = dg[--nd];
	out[j] = 0;
}

EXPORT ER lt_pty_start( LTPTY *p, ID port, CONST TS_UUID *prog, CONST UB *name, INT argc, UB **argv,
			CONST char *const *env, CONST UB *place, INT rows, INT cols, UINT flags )
{
	char	path[24] = "/dev/";
	UB	pts[16];
	T_SPAWN	sp;
	BLOB	a;
	TS_UUID	u;
	INT	m, s, no = -1, fds[3], i;
	SZ	size;
	void	*mem = NULL;
	ID	id;

	memset(p, 0, sizeof(*p));
	p->ptm = -1;
	p->port = port;
	if ( ts_home(pty_home, sizeof(pty_home)) < E_OK ) pty_home[0] = 0;
	a.cap = blob_size(name, argc, argv, env, place);
	if ( a.cap < E_OK ) return (ER)a.cap;
	size = ( (SZ)a.cap + PTY_PAGE - 1 ) & ~(SZ)( PTY_PAGE - 1 );
	if ( ts_map_mem(&mem, size, 0, TS_MEM_RW) < E_OK || mem == NULL ) return E_NOMEM;
	a.b = (UB *)mem;

	m = fs_open("/dev/ptmx", 0x0002 | FS_O_NONBLOCK | FS_O_NOCTTY);
	if ( m < 0 ) {
		(void)ts_unm_mem(mem, size);
		return E_NOEXS;
	}
	if ( fs_ioctl(m, FS_IOC_GPTN, &no) < EX_OK || no < 0 ) {
		fs_close(m);
		(void)ts_unm_mem(mem, size);
		return E_NOEXS;
	}
	pts_name(no, pts);
	for ( i = 0; pts[i] != 0; i++ ) path[5 + i] = (char)pts[i];
	path[5 + i] = 0;
	s = fs_open(path, 0x0002 | FS_O_NOCTTY);
	if ( s < 0 ) {
		fs_close(m);
		(void)ts_unm_mem(mem, size);
		return E_NOEXS;
	}
	set_size(m, rows, cols);

	memset(&sp, 0, sizeof(sp));
	sp.arg = a.b;
	sp.argsz = make_blob(&a, name, argc, argv, env, place, rows, cols,
			     (BOOL)( ( flags & LT_PTY_UNESCAPE ) != 0 ));
	fds[0] = fds[1] = fds[2] = s;
	sp.nfd = 3;
	sp.fds = fds;
	sp.flags = TS_SPN_SETSID;
	/* the program the link found, wherever it was found and whatever names stand on the way */
	id = ts_spn_obj(prog, &sp);
	fs_close(s);
	(void)ts_unm_mem(mem, size);
	if ( id <= 0 ) {
		fs_close(m);
		return ( id < 0 ) ? (ER)id : E_SYS;
	}
	p->pid = id;
	p->ptm = m;
	/* told when the program writes and when it ends; whatever came before is read as the loop comes round */
	if ( dev_named(pts, &u) ) p->kpts = lt_watch(port, &u, 1, OB_E_CHANGE);
	if ( proc_of(id, &p->proc) ) p->kexit = lt_watch(port, &p->proc, -1, OB_E_EXIT);
	return E_OK;
}

EXPORT INT lt_pty_read( LTPTY *p, UB *buf, INT max )
{
	INT	n;

	if ( p->ptm < 0 ) return 0;
	n = fs_read(p->ptm, buf, max);
	return ( n > 0 ) ? n : 0;
}

EXPORT void lt_pty_write( LTPTY *p, CONST UB *s, INT n )
{
	INT	k;

	while ( p->ptm >= 0 && n > 0 ) {
		k = fs_write(p->ptm, s, n);
		if ( k == EX_AGAIN ) {
			tk_dly_tsk(10);
			continue;
		}
		if ( k <= 0 ) break;
		s += k;
		n -= k;
	}
}

EXPORT void lt_pty_size( LTPTY *p, INT rows, INT cols )
{
	if ( p->ptm >= 0 ) set_size(p->ptm, rows, cols);
}

EXPORT void lt_pty_close( LTPTY *p )
{
	lt_unwatch(&p->kpts);
	if ( p->ptm >= 0 ) {
		fs_close(p->ptm);
		p->ptm = -1;
	}
}

EXPORT void lt_pty_ended( LTPTY *p )
{
	lt_unwatch(&p->kexit);
	p->pid = 0;
}
