/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	psx_user.c
 *	Who the program acts for, and the machine (lib/libposix, design
 *	8.7)
 *
 *	A user and a group are objects (design 8.7); the numbers POSIX
 *	shows for them come from include/ts/psxid.h, as the kernel's stat
 *	gives them. Their names, HOMEs and shells are the lines the kernel
 *	writes into /etc/passwd and /etc/group (design 8.7.10), read here
 *	as a Linux program's C library reads them.
 */

#include "psx_int.h"
#include <ts/ob.h>
#include <ts/psxid.h>
#include <ts/sysdef.h>
#include <ts/time.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <pwd.h>
#include <grp.h>
#include <paths.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static T_OBCRD	crd;
static int	crd_ok;

static const T_OBCRD *me( void )
{
	if ( !crd_ok && ob_get_crd(&crd) >= E_OK ) {
		crd_ok = 1;
	}
	return crd_ok ? &crd : NULL;
}

uid_t getuid( void )
{
	const T_OBCRD *c = me();

	return ( c != NULL ) ? (uid_t)psx_id_of(&c->user) : 0;
}

uid_t geteuid( void )	{ return getuid(); }

gid_t getgid( void )
{
	const T_OBCRD *c = me();

	return ( c != NULL && c->ngrp > 0 ) ? (gid_t)psx_id_of(&c->grp[0]) : 0;
}

gid_t getegid( void )	{ return getgid(); }

int getgroups( int n, gid_t *list )
{
	const T_OBCRD *c = me();
	int	i, k;

	if ( c == NULL ) return 0;
	k = c->ngrp;
	if ( n == 0 ) return k;
	if ( n < k ) {
		errno = EINVAL;
		return -1;
	}
	for ( i = 0; i < k; i++ ) list[i] = (gid_t)psx_id_of(&c->grp[i]);
	return k;
}

int setuid( uid_t u )	{ if ( u == getuid() ) return 0; errno = EPERM; return -1; }
int seteuid( uid_t u )	{ return setuid(u); }
int setgid( gid_t g )	{ if ( g == getgid() ) return 0; errno = EPERM; return -1; }
int setegid( gid_t g )	{ return setgid(g); }
int setgroups( int n, const gid_t *g ) { (void)n; (void)g; errno = EPERM; return -1; }

int setreuid( uid_t r, uid_t e )
{
	if ( ( r == (uid_t)-1 || r == getuid() ) && ( e == (uid_t)-1 || e == getuid() ) ) return 0;
	errno = EPERM;
	return -1;
}

int setregid( gid_t r, gid_t e )
{
	if ( ( r == (gid_t)-1 || r == getgid() ) && ( e == (gid_t)-1 || e == getgid() ) ) return 0;
	errno = EPERM;
	return -1;
}
int issetugid( void )	{ return 0; }

/* ---------------------------------------------------------------- names */

/*
 * The accounts and the groups as the kernel writes them into /etc/passwd
 * and /etc/group (peripheral_kernel/obj/obpasswd.c, design 8.7.10): the
 * same lines a Linux program's C library reads, so that both are given
 * the same names, HOMEs and shells. The file is read again at each call,
 * as an account may come or go while the program runs. A system that has
 * not written them yet answers from the fixed accounts alone, as the
 * file would name them, with "/" for HOME.
 */
static const struct {
	unsigned int	id;
	const char	*name;
	const char	*gecos;
} users[] = {
	{ PSX_UID_SYSTEM,	"root",		"システム" },
	{ PSX_UID_ADMIN,	"admin",	"管理者" },
	{ PSX_UID_PERSON,	"user",		"利用者" },
}, groups[] = {
	{ PSX_GID_ADMIN,	"wheel",	"管理者" },
	{ PSX_GID_USERS,	"users",	"利用者" },
};

#define NUSERS		( sizeof(users) / sizeof(users[0]) )
#define NGROUPS_	( sizeof(groups) / sizeof(groups[0]) )
#define ETC_PASSWD	"/etc/passwd"
#define ETC_GROUP	"/etc/group"

static struct passwd	pw;
static char		*pw_line;		/* the line pw points into */
static struct group	gr;
static char		*gr_line;
static char		**gr_mem;
static size_t		gr_mem_cap;

/* The whole of a file in memory of its own (free it), nought-ended; NULL when it cannot be read */
static char *etc_read( const char *path )
{
	FILE	*f = fopen(path, "r");
	char	*b = NULL, *t;
	size_t	cap = 0, n = 0, got;

	if ( f == NULL ) return NULL;
	for ( ;; ) {
		if ( n + 512 + 1 > cap ) {
			cap = ( cap == 0 ) ? 1024 : cap * 2;
			t = realloc(b, cap);
			if ( t == NULL ) {
				free(b);
				fclose(f);
				errno = ENOMEM;
				return NULL;
			}
			b = t;
		}
		got = fread(b + n, 1, 512, f);
		n += got;
		if ( got < 512 ) break;
	}
	fclose(f);
	b[n] = 0;
	return b;
}

/* Line s (up to its end or a line end) copied and cut at ':' into f[0..nf): how many fields, -1 for no memory */
static int etc_split( const char *s, char **p_copy, char **f, int nf )
{
	const char	*e = s;
	char		*c, *p;
	int		k = 0;

	while ( *e != 0 && *e != '\n' ) e++;
	c = malloc((size_t)( e - s ) + 1);
	if ( c == NULL ) {
		errno = ENOMEM;
		return -1;
	}
	memcpy(c, s, (size_t)( e - s ));
	c[e - s] = 0;
	f[k++] = c;
	for ( p = c; *p != 0; p++ ) {
		if ( *p == ':' ) {
			*p = 0;
			if ( k < nf ) f[k++] = p + 1;
			else k = nf + 1;		/* too many: not a line of this file */
		}
	}
	*p_copy = c;
	return k;
}

/* A field that is a number: whether it is, and its value */
static int etc_num( const char *s, unsigned int *v )
{
	char		*e;
	unsigned long	n;

	if ( *s < '0' || *s > '9' ) return 0;
	n = strtoul(s, &e, 10);
	if ( *e != 0 || n > 0xFFFFFFFFUL ) return 0;
	*v = (unsigned int)n;
	return 1;
}

/*
 * The account of the file that has uid (name NULL), or name, or is the
 * nth line (nth >= 0) made pw: 1 found, 0 not in the file, -1 the file
 * not there (or no memory, errno ENOMEM)
 */
static int pw_find( uid_t uid, const char *name, int nth )
{
	char		*b = etc_read(ETC_PASSWD), *s, *c, *f[7];
	unsigned int	u, g;
	int		k, at = 0, found = 0;

	if ( b == NULL ) return -1;
	for ( s = b; *s != 0 && !found; ) {
		k = etc_split(s, &c, f, 7);
		if ( k < 0 ) {
			free(b);
			return -1;
		}
		if ( k == 7 && etc_num(f[2], &u) && etc_num(f[3], &g) ) {
			if ( ( nth >= 0 ) ? at++ == nth : ( name != NULL ) ? strcmp(f[0], name) == 0 : u == (unsigned int)uid ) {
				free(pw_line);
				pw_line = c;
				memset(&pw, 0, sizeof(pw));
				pw.pw_name = f[0];
				pw.pw_passwd = f[1];
				pw.pw_uid = (uid_t)u;
				pw.pw_gid = (gid_t)g;
				pw.pw_gecos = f[4];
				pw.pw_dir = f[5];
				pw.pw_shell = f[6];
				found = 1;
				c = NULL;
			}
		}
		free(c);
		while ( *s != 0 && *s != '\n' ) s++;
		if ( *s == '\n' ) s++;
	}
	free(b);
	return found;
}

/* The fixed account i as the file names it, for a system that has no file yet */
static struct passwd *pw_fixed( size_t i )
{
	static char	pass[] = "x", home[] = "/", shell[] = "/bin/sh";

	memset(&pw, 0, sizeof(pw));
	pw.pw_name = (char *)users[i].name;
	pw.pw_passwd = pass;
	pw.pw_uid = users[i].id;
	pw.pw_gid = ( users[i].id == PSX_UID_PERSON ) ? PSX_GID_USERS : PSX_GID_ADMIN;
	pw.pw_gecos = (char *)users[i].gecos;
	pw.pw_dir = home;
	pw.pw_shell = shell;
	return &pw;
}

struct passwd *getpwuid( uid_t uid )
{
	size_t	i;
	int	r = pw_find(uid, NULL, -1);

	if ( r > 0 ) return &pw;
	if ( r < 0 && errno != ENOMEM ) {
		for ( i = 0; i < NUSERS; i++ ) {
			if ( users[i].id == uid ) return pw_fixed(i);
		}
	}
	return NULL;
}

struct passwd *getpwnam( const char *name )
{
	size_t	i;
	int	r = pw_find(0, name, -1);

	if ( r > 0 ) return &pw;
	if ( r < 0 && errno != ENOMEM ) {
		for ( i = 0; i < NUSERS; i++ ) {
			if ( strcmp(users[i].name, name) == 0 ) return pw_fixed(i);
		}
	}
	return NULL;
}

/* A struct passwd copied into buf, its strings with it, as the _r forms are to give it */
static int pw_copy( const struct passwd *r, struct passwd *p, char *buf, size_t len, struct passwd **res )
{
	const char	*s[5] = { r->pw_name, r->pw_passwd, r->pw_gecos, r->pw_dir, r->pw_shell };
	char		**d[5] = { &p->pw_name, &p->pw_passwd, &p->pw_gecos, &p->pw_dir, &p->pw_shell };
	size_t		at = 0, n;
	int		i;

	*p = *r;
	for ( i = 0; i < 5; i++ ) {
		n = strlen(s[i]) + 1;
		if ( at + n > len ) {
			*res = NULL;
			return ERANGE;
		}
		memcpy(buf + at, s[i], n);
		*d[i] = buf + at;
		at += n;
	}
	*res = p;
	return 0;
}

int getpwuid_r( uid_t uid, struct passwd *p, char *buf, size_t len, struct passwd **res )
{
	struct passwd *r;

	errno = 0;
	r = getpwuid(uid);
	*res = NULL;
	if ( r == NULL ) return ( errno == ENOMEM ) ? ENOMEM : 0;	/* none of that number, or no room */
	return pw_copy(r, p, buf, len, res);
}

int getpwnam_r( const char *name, struct passwd *p, char *buf, size_t len, struct passwd **res )
{
	struct passwd *r;

	errno = 0;
	r = getpwnam(name);
	*res = NULL;
	if ( r == NULL ) return ( errno == ENOMEM ) ? ENOMEM : 0;	/* none of that name, or no room */
	return pw_copy(r, p, buf, len, res);
}

static int pw_at;
void setpwent( void )		{ pw_at = 0; }
void endpwent( void )		{ pw_at = 0; }
struct passwd *getpwent( void )
{
	int	r = pw_find(0, NULL, pw_at);

	if ( r > 0 ) {
		pw_at++;
		return &pw;
	}
	if ( r < 0 && errno != ENOMEM && pw_at < (int)NUSERS ) return pw_fixed((size_t)pw_at++);
	return NULL;
}

/*
 * The group of the file that has gid (name NULL), or name, or is the nth
 * line, made gr: as pw_find
 */
static int gr_find( gid_t gid, const char *name, int nth )
{
	char		*b = etc_read(ETC_GROUP), *s, *c, *f[4], *p, **t;
	unsigned int	g;
	size_t		m, need;
	int		k, at = 0, found = 0;

	if ( b == NULL ) return -1;
	for ( s = b; *s != 0 && !found; ) {
		k = etc_split(s, &c, f, 4);
		if ( k < 0 ) {
			free(b);
			return -1;
		}
		if ( k == 4 && etc_num(f[2], &g)
		  && ( ( nth >= 0 ) ? at++ == nth : ( name != NULL ) ? strcmp(f[0], name) == 0 : g == (unsigned int)gid ) ) {
			for ( need = 2, p = f[3]; *p != 0; p++ ) {
				if ( *p == ',' ) need++;
			}
			if ( need > gr_mem_cap ) {
				t = realloc(gr_mem, need * sizeof(char *));
				if ( t == NULL ) {
					free(c);
					free(b);
					errno = ENOMEM;
					return -1;
				}
				gr_mem = t;
				gr_mem_cap = need;
			}
			m = 0;
			for ( p = f[3]; *p != 0; ) {
				gr_mem[m++] = p;
				while ( *p != 0 && *p != ',' ) p++;
				if ( *p == ',' ) *p++ = 0;
			}
			gr_mem[m] = NULL;
			free(gr_line);
			gr_line = c;
			memset(&gr, 0, sizeof(gr));
			gr.gr_name = f[0];
			gr.gr_passwd = f[1];
			gr.gr_gid = (gid_t)g;
			gr.gr_mem = gr_mem;
			found = 1;
			c = NULL;
		}
		free(c);
		while ( *s != 0 && *s != '\n' ) s++;
		if ( *s == '\n' ) s++;
	}
	free(b);
	return found;
}

/* The fixed group i as the file names it, for a system that has no file yet */
static struct group *gr_fixed( size_t i )
{
	static char	pass[] = "x";
	static char	*none[1] = { NULL };

	memset(&gr, 0, sizeof(gr));
	gr.gr_name = (char *)groups[i].name;
	gr.gr_passwd = pass;
	gr.gr_gid = groups[i].id;
	gr.gr_mem = none;
	return &gr;
}

struct group *getgrgid( gid_t gid )
{
	size_t	i;
	int	r = gr_find(gid, NULL, -1);

	if ( r > 0 ) return &gr;
	if ( r < 0 && errno != ENOMEM ) {
		for ( i = 0; i < NGROUPS_; i++ ) {
			if ( groups[i].id == gid ) return gr_fixed(i);
		}
	}
	return NULL;
}

struct group *getgrnam( const char *name )
{
	size_t	i;
	int	r = gr_find(0, name, -1);

	if ( r > 0 ) return &gr;
	if ( r < 0 && errno != ENOMEM ) {
		for ( i = 0; i < NGROUPS_; i++ ) {
			if ( strcmp(groups[i].name, name) == 0 ) return gr_fixed(i);
		}
	}
	return NULL;
}

/* A struct group copied into buf, its strings and its members with it */
static int gr_copy( const struct group *r, struct group *g, char *buf, size_t len, struct group **res )
{
	size_t	n, at, i, k = 0, sz;
	char	**mem;

	*res = NULL;
	while ( r->gr_mem[k] != NULL ) k++;
	at = ( ( (uintptr_t)buf + sizeof(char *) - 1 ) & ~( sizeof(char *) - 1 ) ) - (uintptr_t)buf;
	sz = ( k + 1 ) * sizeof(char *);
	if ( at + sz > len ) return ERANGE;
	mem = (char **)( buf + at );
	at += sz;
	*g = *r;
	for ( i = 0; i <= k + 1; i++ ) {
		const char *s = ( i == 0 ) ? r->gr_name : ( i == 1 ) ? r->gr_passwd : r->gr_mem[i - 2];
		char	*d;

		n = strlen(s) + 1;
		if ( at + n > len ) return ERANGE;
		d = buf + at;
		memcpy(d, s, n);
		at += n;
		if ( i == 0 ) g->gr_name = d;
		else if ( i == 1 ) g->gr_passwd = d;
		else mem[i - 2] = d;
	}
	mem[k] = NULL;
	g->gr_mem = mem;
	*res = g;
	return 0;
}

int getgrgid_r( gid_t gid, struct group *g, char *buf, size_t len, struct group **res )
{
	struct group *r;

	errno = 0;
	r = getgrgid(gid);
	*res = NULL;
	if ( r == NULL ) return ( errno == ENOMEM ) ? ENOMEM : 0;
	return gr_copy(r, g, buf, len, res);
}

int getgrnam_r( const char *name, struct group *g, char *buf, size_t len, struct group **res )
{
	struct group *r;

	errno = 0;
	r = getgrnam(name);
	*res = NULL;
	if ( r == NULL ) return ( errno == ENOMEM ) ? ENOMEM : 0;	/* none of that name, or no room */
	return gr_copy(r, g, buf, len, res);
}

static int gr_at;
void setgrent( void )		{ gr_at = 0; }
void endgrent( void )		{ gr_at = 0; }
struct group *getgrent( void )
{
	int	r = gr_find(0, NULL, gr_at);

	if ( r > 0 ) {
		gr_at++;
		return &gr;
	}
	if ( r < 0 && errno != ENOMEM && gr_at < (int)NGROUPS_ ) return gr_fixed((size_t)gr_at++);
	return NULL;
}

/* base, and every group of /etc/group that lists name among its members */
int getgrouplist( const char *name, gid_t base, gid_t *list, int *n )
{
	struct group	*g;
	int		k = 0, i, at, room = *n;
	char		**m;

	if ( room > 0 ) list[0] = base;
	k = 1;
	for ( at = 0; gr_find(0, NULL, at) > 0; at++ ) {
		g = &gr;
		if ( g->gr_gid == base ) continue;
		for ( m = g->gr_mem; *m != NULL && strcmp(*m, name) != 0; m++ ) ;
		if ( *m == NULL ) continue;
		for ( i = 0; i < k && i < room && list[i] != g->gr_gid; i++ ) ;
		if ( i < k && i < room ) continue;
		if ( k < room ) list[k] = g->gr_gid;
		k++;
	}
	*n = k;
	return ( k > room ) ? -1 : 0;
}

int initgroups( const char *name, gid_t base )
{
	(void)name;
	(void)base;
	return 0;
}

/*
 * Where a name handed out is kept until the next call: a name has no
 * bound, so the room grows to the longest name met (and is used again,
 * never made smaller). NULL with errno ENOMEM when it cannot.
 */
typedef struct {
	char	*s;
	size_t	cap;
} NAMEBUF;

static char *nb_put( NAMEBUF *b, const char *s )
{
	size_t	n = strlen(s) + 1;

	if ( n > b->cap ) {
		char	*t = realloc(b->s, n);

		if ( t == NULL ) {
			errno = ENOMEM;
			return NULL;
		}
		b->s = t;
		b->cap = n;
	}
	memmove(b->s, s, n);
	return b->s;
}

const char *user_from_uid( uid_t uid, int nouser )
{
	static NAMEBUF	b;
	char		n[24];
	struct passwd	*p = getpwuid(uid);

	if ( p == NULL || nouser ) {
		snprintf(n, sizeof(n), "%u", (unsigned int)uid);
		return ( p == NULL && nouser ) ? NULL : nb_put(&b, n);
	}
	return nb_put(&b, p->pw_name);
}

const char *group_from_gid( gid_t gid, int nogroup )
{
	static NAMEBUF	b;
	char		n[24];
	struct group	*g = getgrgid(gid);

	if ( g == NULL ) {
		if ( nogroup ) return NULL;
		snprintf(n, sizeof(n), "%u", (unsigned int)gid);
		return nb_put(&b, n);
	}
	return nb_put(&b, g->gr_name);
}

int uid_from_user( const char *name, uid_t *uid )
{
	struct passwd *p = getpwnam(name);

	if ( p == NULL ) return -1;
	*uid = p->pw_uid;
	return 0;
}

int gid_from_group( const char *name, gid_t *gid )
{
	struct group *g = getgrnam(name);

	if ( g == NULL ) return -1;
	*gid = g->gr_gid;
	return 0;
}

char *getlogin( void )
{
	struct passwd *p = getpwuid(getuid());

	return ( p != NULL ) ? p->pw_name : NULL;
}

int getlogin_r( char *buf, size_t len )
{
	char	*n = getlogin();

	if ( n == NULL ) return ENOENT;
	if ( strlen(n) >= len ) return ERANGE;
	strcpy(buf, n);
	return 0;
}

int setlogin( const char *name )
{
	(void)name;
	errno = EPERM;
	return -1;
}

static int shell_at;
char *getusershell( void )
{
	static const char *const sh[] = { "/bin/tsh", "/bin/sh", "/bin/bash", NULL };

	return ( sh[shell_at] != NULL ) ? (char *)sh[shell_at++] : NULL;
}
void setusershell( void )	{ shell_at = 0; }
void endusershell( void )	{ shell_at = 0; }

/* ---------------------------------------------------------------- the machine */

/*
 * What the machine is, as the system object (SYSDEF_SYSTEM) says it:
 * its records are lines of a key, a tab and the value. The value of key
 * in record recno into out; -1 when the object cannot be read or has no
 * such line.
 */
static int hex_of( char c )
{
	return ( c >= '0' && c <= '9' ) ? c - '0'
	     : ( c >= 'a' && c <= 'f' ) ? c - 'a' + 10
	     : ( c >= 'A' && c <= 'F' ) ? c - 'A' + 10 : -1;
}

static int sys_uuid( TS_UUID *u )
{
	const char	*s = SYSDEF_SYSTEM;
	int		i = 0, h, l;

	while ( *s != 0 && i < 16 ) {
		if ( *s == '-' ) {
			s++;
			continue;
		}
		h = hex_of(s[0]);
		l = ( h >= 0 ) ? hex_of(s[1]) : -1;
		if ( l < 0 ) return -1;
		u->b[i++] = (UB)( h * 16 + l );
		s += 2;
	}
	return ( i == 16 ) ? 0 : -1;
}

static int sys_line( int recno, const char *key, char *out, size_t max )
{
	TS_UUID	u;
	ID	k;
	char	*b = NULL, *nb, *p, *e;
	SZ	room = 1024, got = 0;
	size_t	kl = strlen(key), n;
	int	found = -1;

	if ( max == 0 || sys_uuid(&u) < 0 || ( k = ob_opn_obj(&u, OB_OP_READ) ) <= 0 ) return -1;
	for ( ;; ) {
		nb = (char *)realloc(b, (size_t)room + 1);
		if ( nb == NULL ) break;
		b = nb;
		got = 0;
		if ( ob_rea_rec(k, recno, 0, b, room, &got) < E_OK ) {
			got = -1;
			break;
		}
		if ( got < room ) break;
		room *= 2;			/* the whole record, however long */
	}
	ob_cls_obj(k);
	if ( b != NULL && got >= 0 && got <= room ) {
		b[got] = 0;
		for ( p = b; *p != 0 && found < 0; p = ( *e != 0 ) ? e + 1 : e ) {
			for ( e = p; *e != 0 && *e != '\n'; e++ ) ;
			if ( (size_t)( e - p ) > kl && strncmp(p, key, kl) == 0 && p[kl] == '\t' ) {
				n = (size_t)( e - ( p + kl + 1 ) );
				if ( n >= max ) n = max - 1;
				memcpy(out, p + kl + 1, n);
				out[n] = 0;
				found = 0;
			}
		}
	}
	free(b);
	return found;
}

/* The network's name for the machine; the stack's own default when the system object says none */
int gethostname( char *name, size_t len )
{
	if ( sys_line(OB_SYS_NET, "HOSTNAME", name, len) < 0 || name[0] == 0 ) {
		strlcpy(name, "tessronos", len);
	}
	return 0;
}

int sethostname( const char *name, size_t len )
{
	(void)name;
	(void)len;
	errno = EPERM;
	return -1;
}

int uname( struct utsname *u )
{
	memset(u, 0, sizeof(*u));
	strcpy(u->sysname, "TessronOS");
	(void)gethostname(u->nodename, sizeof(u->nodename));
	{
		char	ver[sizeof(u->release)], knl[sizeof(u->version) / 2];

		if ( sys_line(OB_SYS_INFO, "VERSION", ver, sizeof(ver)) < 0 ) strcpy(ver, "unknown");
		if ( sys_line(OB_SYS_INFO, "KERNEL", knl, sizeof(knl)) < 0 ) strcpy(knl, "microT-Kernel");
		strlcpy(u->release, ver, sizeof(u->release));
		snprintf(u->version, sizeof(u->version), "TessronOS %s (%s, NetBSD 11.0 commands)", ver, knl);
	}
#if defined(__x86_64__)
	strcpy(u->machine, "x86_64");
#else
	strcpy(u->machine, "aarch64");
#endif
	return 0;
}

long sysconf( int name )
{
	switch ( name ) {
	  case _SC_ARG_MAX:		return TS_SPN_ARG_MAX;
	  case _SC_CHILD_MAX:		return 1000;
	  case _SC_CLK_TCK:		return 100;
	  case _SC_NGROUPS_MAX:		return 64;
	  case _SC_OPEN_MAX:		return PSX_FD_MAX;
	  case _SC_PAGESIZE:		return 4096;
	  case _SC_LINE_MAX:		return 2048;
	  case _SC_TTY_NAME_MAX:	return 32;
	  case _SC_HOST_NAME_MAX:	return 255;
	  case _SC_LOGIN_NAME_MAX:	return 64;
	  case _SC_SYMLOOP_MAX:		return 32;
	  case _SC_NPROCESSORS_CONF:
	  case _SC_NPROCESSORS_ONLN: {
		T_TSCPU	c;

		return ( ts_ref_cpu(&c, (SZ)sizeof(c)) > 0 && c.ncpu > 0 ) ? c.ncpu : 1;	/* the number alone */
	  }
	  case _SC_PHYS_PAGES:		return 256 * 1024;
	  case _SC_JOB_CONTROL:		return 1;
	  case _SC_SAVED_IDS:		return 0;
	  case _SC_VERSION:		return 200809L;
	  default:
		errno = EINVAL;
		return -1;
	}
}

long pathconf( const char *path, int name )
{
	(void)path;
	switch ( name ) {
	  case _PC_LINK_MAX:		return 32767;
	  case _PC_NAME_MAX:		return NAME_MAX;	/* 767: FS_NAME_MAX less its nought */
	  case _PC_PATH_MAX:		return PATH_MAX;
	  case _PC_PIPE_BUF:		return 512;
	  case _PC_MAX_CANON:		return 1023;
	  case _PC_MAX_INPUT:		return 4096;
	  case _PC_NO_TRUNC:		return 1;
	  case _PC_CHOWN_RESTRICTED:	return 1;
	  case _PC_VDISABLE:		return 0xff;
	  default:
		errno = EINVAL;
		return -1;
	}
}

long fpathconf( int fd, int name )
{
	(void)fd;
	return pathconf("/", name);
}

/*
 * The limits of the process. RLIMIT_NOFILE is the kernel's limit on the
 * process's sockets (so_getlimit, so_setlimit, include/ts/soapp.h; design
 * 9.2.2): the soft limit, which is the one that holds, and the hard one it
 * may be raised to. The files have a table of their own here (PSX_FD_MAX)
 * and the file layer's limit (FS_PRC_FILE). setrlimit refuses a soft
 * limit above the hard one (EINVAL), and a hard limit above what there is
 * that only an administrator may raise it to, or past what the system
 * holds at all, which RLIM_INFINITY is (EPERM); the kernel's E_PAR for a
 * hard limit past the system's is EINVAL. Every other resource is not
 * limited, and setting one changes nothing.
 */
extern ER	so_getlimit( INT *p_cur, INT *p_max );
extern ER	so_setlimit( INT cur, INT max );

int getrlimit( int res, struct rlimit *r )
{
	INT	cur, max;

	if ( r == NULL ) {
		errno = EFAULT;
		return -1;
	}
	r->rlim_cur = r->rlim_max = RLIM_INFINITY;
	if ( res == RLIMIT_NOFILE && so_getlimit(&cur, &max) >= E_OK ) {
		r->rlim_cur = (rlim_t)cur;
		r->rlim_max = (rlim_t)max;
	}
	if ( res == RLIMIT_STACK ) r->rlim_cur = r->rlim_max = 1024 * 1024;
	return 0;
}

int setrlimit( int res, const struct rlimit *r )
{
	ER	er;

	if ( r == NULL ) {
		errno = EFAULT;
		return -1;
	}
	if ( res != RLIMIT_NOFILE ) {
		return 0;
	}
	if ( r->rlim_cur > r->rlim_max ) {
		errno = EINVAL;
		return -1;
	}
	if ( r->rlim_max > 0x7fffffffULL ) {	/* more than any count the system holds */
		errno = EPERM;
		return -1;
	}
	er = so_setlimit((INT)r->rlim_cur, (INT)r->rlim_max);
	if ( er >= E_OK ) {
		return 0;
	}
	errno = ( er == E_OACV ) ? EPERM : EINVAL;
	return -1;
}

int getrusage( int who, struct rusage *ru )
{
	(void)who;
	memset(ru, 0, sizeof(*ru));
	return 0;
}

int getpriority( int which, id_t who )
{
	(void)which;
	(void)who;
	errno = 0;
	return 0;
}

int setpriority( int which, id_t who, int prio )
{
	(void)which;
	(void)who;
	(void)prio;
	return 0;
}

int nice( int incr )
{
	(void)incr;
	return 0;
}
