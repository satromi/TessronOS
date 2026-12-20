/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obpasswd.c
 *	/etc/passwd and /etc/group, for the C library of a POSIX or Linux
 *	program (getpwuid, getgrgid; design 8.7.10)
 *
 *	The users and the groups are objects named by their UUIDs, and the
 *	numbers a program sees for them are made from the UUIDs
 *	(include/ts/psxid.h). A C library looks a number up by reading
 *	/etc/passwd and /etc/group, so the kernel writes them: plain
 *	objects of the file's form in /etc, as resolv.conf and hosts are
 *	(peripheral_kernel/network/so_etc.c), owned by the system and read
 *	by everyone. Nothing in them is made up when they are read; a task
 *	of the kernel's writes them again at the start and whenever an
 *	account is made, taken away, made an administrator or not, or
 *	renamed, whenever a person's own object comes or is renamed
 *	(knl_ob_passwd_kick, knl_ob_passwd_renamed), and when a program has
 *	put programs into /bin (ob_syn_etc: lxpkg, so that the shell field
 *	names bash once it is there), and only when what they say changed.
 *
 *	A line of passwd is the account's name as a login name (pw_login),
 *	"x", its number, the number of its first group that is not the
 *	administrators', its whole name as the comment, its HOME -- the path
 *	of its own object in USERS as the file layer names it, as ts_home
 *	gives it to a program it starts, "/" when it has none -- and the
 *	shell, /bin/bash when there is one, /bin/sh otherwise. The system is
 *	root, 0, with "/" for HOME.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/fs.h>
#include <ts/conf.h>
#include <ts/psxid.h>
#include <ts/sysdef.h>
#include "obj.h"

#define PW_RETRY	1000		/* ms before trying again when /etc cannot be written */
#define PW_GRP_MAX	16		/* the groups of one account looked at */
#define PW_LOGIN_MAX	255		/* bytes of a login name at most (LOGIN_NAME_MAX less its nought) */
#define PW_DENTS	8

#define PW_DIR		"/etc"
#define PW_PASSWD	"/etc/passwd"
#define PW_GROUP	"/etc/group"

LOCAL ID	pw_flg = 0;
LOCAL ID	pw_wmtx = 0;		/* the lock of pw_watch */
LOCAL TS_UUID	*pw_watch = NULL;	/* the objects whose names the files say: accounts, own objects, USERS, groups */
LOCAL INT	pw_nwatch = 0;
LOCAL char	*pw_last_pw = NULL;	/* what passwd was last written with (NULL: not yet this start) */
LOCAL char	*pw_last_gr = NULL;

/* ---------------------------------------------------------------- text */

typedef struct {
	char	*b;
	INT	n, cap;
	BOOL	bad;		/* no memory: the text is not to be written */
} PWTXT;

LOCAL INT pw_slen( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL pw_same( CONST char *a, CONST char *b )
{
	if ( a == NULL || b == NULL ) return FALSE;
	while ( *a != 0 && *a == *b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == *b );
}

LOCAL BOOL pw_same_id( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( ts_uuid_cmp(a, b) == 0 );
}

LOCAL void tx_putn( PWTXT *t, CONST char *s, INT len )
{
	char	*nb;
	INT	cap;

	if ( t->bad ) return;
	if ( t->n + len + 1 > t->cap ) {
		cap = ( t->cap > 0 ) ? t->cap : 512;
		while ( t->n + len + 1 > cap ) cap *= 2;
		nb = (char *)Kmalloc((SZ)cap);
		if ( nb == NULL ) {
			t->bad = TRUE;
			return;
		}
		if ( t->b != NULL ) {
			knl_memcpy(nb, t->b, t->n);
			Kfree(t->b);
		}
		t->b = nb;
		t->cap = cap;
	}
	knl_memcpy(t->b + t->n, s, len);
	t->n += len;
	t->b[t->n] = 0;
}

LOCAL void tx_put( PWTXT *t, CONST char *s )
{
	tx_putn(t, s, pw_slen(s));
}

LOCAL void tx_dec( PWTXT *t, UINT v )
{
	char	d[12];
	INT	k = 12;

	do { d[--k] = (char)( '0' + v % 10 ); v /= 10; } while ( v != 0 );
	tx_putn(t, d + k, 12 - k);
}

LOCAL char *pw_dup( CONST char *s )
{
	INT	n = pw_slen(s);
	char	*d = (char *)Kmalloc((SZ)( n + 1 ));

	if ( d != NULL ) knl_memcpy(d, s, n + 1);
	return d;
}

/*
 * A name as a login name a C library and a shell take: the letters a
 * line of passwd or group cannot hold (':' between the fields, ',' between
 * a group's members, a line end), the blanks -- a space and the
 * ideographic space U+3000 -- that would split the name where a program
 * or a script splits words, '/' and the other controls each made '_';
 * the letters of other scripts (UTF-8) kept as they are. One starting
 * with '-' or '+' (read as an option, or as a NIS entry) or made of
 * digits alone (read as a number by chown and id) is given a '_' before
 * it. At most PW_LOGIN_MAX bytes, cut between letters. dflt when nothing
 * is left. In memory of its own (Kfree); NULL for no memory.
 */
LOCAL char *pw_login( CONST UB *name, CONST char *dflt )
{
	char	*o;
	INT	i = 0, n = 0, len = ( name != NULL ) ? pw_slen((CONST char *)name) : 0, k;
	BOOL	digits = TRUE;

	o = (char *)Kmalloc((SZ)( PW_LOGIN_MAX + 2 ));
	if ( o == NULL ) return NULL;
	while ( i < len ) {
		UB	c = name[i];
		INT	w = ( c < 0x80 ) ? 1 : ( c >= 0xF0 ) ? 4 : ( c >= 0xE0 ) ? 3 : ( c >= 0xC0 ) ? 2 : 1;

		if ( i + w > len ) w = len - i;
		if ( n + w > PW_LOGIN_MAX ) break;
		if ( w == 3 && c == 0xE3 && name[i + 1] == 0x80 && name[i + 2] == 0x80 ) {
			o[n++] = '_';			/* U+3000 */
		} else if ( w > 1 ) {
			for ( k = 0; k < w; k++ ) o[n++] = (char)name[i + k];
		} else if ( c <= ' ' || c == 0x7F || c == ':' || c == ',' || c == '/' || c >= 0x80 ) {
			o[n++] = '_';
		} else {
			o[n++] = (char)c;
		}
		if ( !( c >= '0' && c <= '9' ) ) digits = FALSE;
		i += w;
	}
	o[n] = 0;
	if ( n == 0 ) {
		Kfree(o);
		return pw_dup(dflt);
	}
	if ( o[0] == '-' || o[0] == '+' || digits ) {
		if ( n + 1 > PW_LOGIN_MAX ) n--;	/* the last byte dropped: an ASCII one in these cases */
		for ( k = n; k > 0; k-- ) o[k] = o[k - 1];
		o[0] = '_';
		o[n + 1] = 0;
	}
	return o;
}

/* A name as the comment field (GECOS): ':', ',' and the controls each made a space */
LOCAL char *pw_gecos( CONST UB *name )
{
	INT	len = ( name != NULL ) ? pw_slen((CONST char *)name) : 0, i;
	char	*o = (char *)Kmalloc((SZ)( len + 1 ));

	if ( o == NULL ) return NULL;
	for ( i = 0; i < len; i++ ) {
		o[i] = ( name[i] < ' ' || name[i] == 0x7F || name[i] == ':' || name[i] == ',' ) ? ' ' : (char)name[i];
	}
	o[len] = 0;
	return o;
}

/* ---------------------------------------------------------------- the accounts */

typedef struct {
	TS_UUID	user;
	BOOL	fixed;			/* root, admin or user: named by the system */
	UINT	uid, gid;
	char	*login, *gecos;
	CONST char *home;		/* into the list of the homes, or "/" */
	TS_UUID	own;			/* the own object; zeroes for none */
	TS_UUID	grp[PW_GRP_MAX];
	INT	ngrp;
} PWACC;

typedef struct {
	TS_UUID	u;
	char	*path;			/* "/USERS/<name>" */
} PWHOME;

typedef struct {
	TS_UUID	g;
	UINT	gid;
	char	*name;
} PWGRP;

/* The groups user's account says it is of, in the order it keeps them: how many */
LOCAL INT pw_groups( CONST TS_UUID *user, TS_UUID *g, INT max )
{
	UB	*j = NULL, us[TS_UUID_STRLEN + 1];
	INT	len, u, arr, pos, e, n = 0;

	len = knl_ob_meta_all(user, 0, &j, NULL);
	if ( len < 0 ) return 0;
	u = knl_oj_path(j, len, "tessronos", "user");
	if ( u >= 0 && j[u] == '{' ) {
		arr = knl_oj_member(j, len, u, "groups");
		pos = arr;
		while ( arr >= 0 && n < max && ( e = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
			if ( knl_oj_str(j, len, e, us, sizeof(us)) == TS_UUID_STRLEN
			  && ts_str_to_uuid((CONST char *)us, &g[n]) >= E_OK ) {
				n++;
			}
		}
	}
	knl_ob_wipe(j, (SZ)len);		/* the hash of the password beside them */
	Kfree(j);
	return n;
}

/* The account a with its number, groups, names and own object */
LOCAL BOOL pw_acc( PWACC *a, CONST TS_UUID *user, BOOL fixed, CONST char *login, CONST char *gecos )
{
	UB	*name = NULL;
	SZ	nl = 0;
	ER	er = E_OK;
	INT	i;

	knl_memset(a, 0, sizeof(*a));
	a->user = *user;
	a->fixed = fixed;
	a->uid = psx_id_of(user);
	a->home = "/";
	if ( !pw_same_id(user, &ob_user_system) ) {
		a->ngrp = pw_groups(user, a->grp, PW_GRP_MAX);
		if ( a->ngrp == 0 ) {
			a->grp[0] = ob_group_users;	/* 利用者, whose account object a volume may lack */
			a->ngrp = 1;
		}
		if ( knl_usres_find(user, NULL, OB_USR_FIND, &a->own) < E_OK ) {
			knl_memset(&a->own, 0, sizeof(a->own));
		}
	} else {
		a->grp[0] = ob_group_admin;
		a->ngrp = 1;
	}
	/* the first group that is not the administrators' (what getgid answers at a login, design 8.7) */
	a->gid = ( pw_same_id(user, &ob_user_system) || pw_same_id(user, &ob_user_admin) ) ? PSX_GID_ADMIN : PSX_GID_USERS;
	if ( !fixed ) {
		for ( i = 0; i < a->ngrp; i++ ) {
			if ( !pw_same_id(&a->grp[i], &ob_group_admin) ) {
				a->gid = psx_id_of(&a->grp[i]);
				break;
			}
		}
		name = knl_ob_name(user, &nl, &er);
	}
	a->login = fixed ? pw_dup(login) : pw_login(name, "");
	a->gecos = fixed ? pw_dup(gecos) : pw_gecos(name);
	if ( name != NULL ) Kfree(name);
	if ( a->login != NULL && a->login[0] == 0 ) {
		/* a name with nothing left: by its number, as u<uid> */
		char	b[16];
		PWTXT	t = { b, 0, sizeof(b), FALSE };

		tx_put(&t, "u");
		tx_dec(&t, a->uid);
		Kfree(a->login);
		a->login = pw_dup(b);
	}
	return (BOOL)( a->login != NULL && a->gecos != NULL );
}

LOCAL void pw_acc_free( PWACC *a, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i].login != NULL ) Kfree(a[i].login);
		if ( a[i].gecos != NULL ) Kfree(a[i].gecos);
	}
	Kfree(a);
}

/* Whether login is taken by one of the first n accounts */
LOCAL BOOL pw_taken( CONST PWACC *a, INT n, CONST char *login )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( pw_same(a[i].login, login) ) return TRUE;
	}
	return FALSE;
}

/* a[k]'s login made one no account before it has: "_<uid>" after it when it is taken */
LOCAL BOOL pw_unique( PWACC *a, INT k )
{
	PWTXT	t = { NULL, 0, 0, FALSE };

	if ( !pw_taken(a, k, a[k].login) ) return TRUE;
	tx_put(&t, a[k].login);
	tx_put(&t, "_");
	tx_dec(&t, a[k].uid);
	if ( t.bad ) {
		if ( t.b != NULL ) Kfree(t.b);
		return FALSE;
	}
	Kfree(a[k].login);
	a[k].login = t.b;
	return TRUE;
}

/* ---------------------------------------------------------------- the homes */

/*
 * The boxes in directory dir (a path ending in '/') with the objects
 * they are, each as dir and its name: added to *p_list (*p_n of them).
 * want, when not NULL, is the one object looked for: the walk stops at
 * it. Whether want was found (TRUE when want is NULL and dir was read).
 */
LOCAL BOOL pw_scan( CONST char *dir, CONST TS_UUID *want, PWHOME **p_list, INT *p_n )
{
	T_DIRENT	*d;
	char		*path;
	TS_UUID		u;
	PWHOME		*nl;
	INT		fd, cnt, i, k, dl = pw_slen(dir), nl_len;
	BOOL		found = FALSE;

	d = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * PW_DENTS);
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( d == NULL || path == NULL || dl + 2 > FS_PATH_MAX ) goto out;
	fd = fs_open(dir, O_RDONLY);
	if ( fd < 0 ) goto out;
	knl_memcpy(path, dir, dl);
	while ( !found && ( cnt = fs_getdents(fd, d, PW_DENTS) ) > 0 ) {
		for ( i = 0; i < cnt && !found; i++ ) {
			if ( ( d[i].mode & FS_IFMT ) != FS_IFDIR ) continue;
			nl_len = pw_slen((CONST char *)d[i].name);
			if ( nl_len == 0 || dl + nl_len + 1 > FS_PATH_MAX ) continue;
			for ( k = 0; k < nl_len; k++ ) path[dl + k] = (char)d[i].name[k];
			path[dl + nl_len] = 0;
			if ( knl_objfs_obj_of(path, &u) < EX_OK ) continue;
			if ( want != NULL && !pw_same_id(&u, want) ) continue;
			nl = (PWHOME *)Kmalloc(sizeof(PWHOME) * (SZ)( *p_n + 1 ));
			if ( nl == NULL ) continue;
			if ( *p_list != NULL ) {
				knl_memcpy(nl, *p_list, (INT)( sizeof(PWHOME) * (SZ)*p_n ));
				Kfree(*p_list);
			}
			*p_list = nl;
			nl[*p_n].u = u;
			nl[*p_n].path = pw_dup(path);
			if ( nl[*p_n].path == NULL ) continue;
			(*p_n)++;
			if ( want != NULL ) found = TRUE;
		}
	}
	(void)fs_close(fd);
	if ( want == NULL ) found = TRUE;
    out:
	if ( d != NULL ) Kfree(d);
	if ( path != NULL ) Kfree(path);
	return found;
}

LOCAL void pw_home_free( PWHOME *h, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( h[i].path != NULL ) Kfree(h[i].path);
	}
	if ( h != NULL ) Kfree(h);
}

/* Whether a path can be a field of passwd */
LOCAL BOOL pw_field_ok( CONST char *s )
{
	for ( ; *s != 0; s++ ) {
		if ( *s == ':' || *s == '\n' ) return FALSE;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- the files */

/* Whether path holds text, byte for byte */
LOCAL BOOL pw_file_is( CONST char *path, CONST char *text )
{
	char	b[256];
	INT	fd, n, at = 0, len = pw_slen(text), i;
	BOOL	same = TRUE;

	fd = fs_open(path, O_RDONLY);
	if ( fd < 0 ) return FALSE;
	while ( same && ( n = fs_read(fd, b, sizeof(b)) ) > 0 ) {
		for ( i = 0; i < n && same; i++ ) {
			same = (BOOL)( at + i < len && b[i] == text[at + i] );
		}
		at += n;
	}
	(void)fs_close(fd);
	return (BOOL)( same && at == len );
}

/* The whole of text into path, made when it is not there: the system's, read by everyone */
LOCAL ER pw_put_file( CONST char *path, CONST char *text )
{
	INT	fd, len = pw_slen(text), w;
	ER	er = E_OK;

	fd = fs_open_mode(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if ( fd < 0 ) return (ER)fd;
	w = fs_write(fd, text, (SZ)len);
	if ( w < 0 ) {
		er = (ER)w;
	} else if ( w != len ) {
		er = EX_IO;
	}
	(void)fs_close(fd);
	return er;
}

/* text written to path unless it says so already (last: what was written before, this start) */
LOCAL ER pw_update( CONST char *path, char *text, char **p_last )
{
	ER	er = E_OK;

	if ( pw_same(text, *p_last) ) {
		Kfree(text);
		return E_OK;
	}
	if ( *p_last != NULL || !pw_file_is(path, text) ) {
		er = pw_put_file(path, text);
	}
	if ( er < EX_OK ) {
		Kfree(text);
		return er;
	}
	if ( *p_last != NULL ) Kfree(*p_last);
	*p_last = text;
	return E_OK;
}

/* The group g among the n of list: its place, or -1 */
LOCAL INT pw_grp_at( CONST PWGRP *list, INT n, CONST TS_UUID *g )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( pw_same_id(&list[i].g, g) ) return i;
	}
	return -1;
}

/* Whether account a is of group g */
LOCAL BOOL pw_member( CONST PWACC *a, CONST TS_UUID *g )
{
	INT	i;

	for ( i = 0; i < a->ngrp; i++ ) {
		if ( pw_same_id(&a->grp[i], g) ) return TRUE;
	}
	return FALSE;
}

/* The watch list made the objects the files now name (the old one Kfree'd) */
LOCAL void pw_watch_set( TS_UUID *w, INT n )
{
	TS_UUID	*old;

	if ( pw_wmtx > 0 ) (void)tk_loc_mtx(pw_wmtx, TMO_FEVR);
	old = pw_watch;
	pw_watch = w;
	pw_nwatch = n;
	if ( pw_wmtx > 0 ) (void)tk_unl_mtx(pw_wmtx);
	if ( old != NULL ) Kfree(old);
}

/* passwd and group as the accounts are now: E_OK, or an error to try again for */
LOCAL ER pw_write( void )
{
	static CONST char	*fixed_login[] = { "root", "admin", "user" };
	static CONST char	*fixed_gecos[] = { "システム", "管理者", "利用者" };
	CONST TS_UUID	*fixed[3];
	TS_UUID		*persons = NULL, usres, *w = NULL;
	PWACC		*a = NULL;
	PWHOME		*top = NULL, *homes = NULL;
	PWGRP		*g = NULL;
	PWTXT		pw = { NULL, 0, 0, FALSE }, gr = { NULL, 0, 0, FALSE };
	CONST char	*shell;
	T_FSTAT		st;
	INT		np, na = 0, ntop = 0, nh = 0, ng = 0, nw = 0, i, k, m;
	BOOL		first;
	ER		er;

	er = fs_mkdir(PW_DIR);
	if ( er < EX_OK && er != EX_EXIST ) return er;
	fixed[0] = &ob_user_system;
	fixed[1] = &ob_user_admin;
	fixed[2] = &ob_user_person;
	np = knl_usres_users(&persons);
	if ( np < 0 ) return (ER)np;
	a = (PWACC *)Kmalloc(sizeof(PWACC) * (SZ)( np + 3 ));
	g = (PWGRP *)Kmalloc(sizeof(PWGRP) * (SZ)( 2 + ( np + 3 ) * PW_GRP_MAX ));
	w = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( 1 + 2 * ( np + 3 ) + 2 + ( np + 3 ) * PW_GRP_MAX ));
	if ( a == NULL || g == NULL || w == NULL ) {
		er = E_NOMEM;
		goto out;
	}

	/* the accounts: the fixed ones, then the persons, each login once */
	for ( i = 0; i < 3 + np; i++ ) {
		BOOL	ok = ( i < 3 ) ? pw_acc(&a[na], fixed[i], TRUE, fixed_login[i], fixed_gecos[i])
				       : pw_acc(&a[na], &persons[i - 3], FALSE, NULL, NULL);

		na++;
		if ( !ok || !pw_unique(a, na - 1) ) {
			er = E_NOMEM;
			goto out;
		}
	}

	/* the homes: the own objects as the boxes of USERS, reached from "/" */
	if ( knl_sys_find(SYSROLE_USRES, SYSDEF_USRES, &usres) ) {
		w[nw++] = usres;
		if ( pw_scan("/", &usres, &top, &ntop) && ntop > 0 ) {
			char	*dir = (char *)Kmalloc((SZ)( pw_slen(top[0].path) + 2 ));

			if ( dir != NULL ) {
				knl_memcpy(dir, top[0].path, pw_slen(top[0].path));
				dir[pw_slen(top[0].path)] = '/';
				dir[pw_slen(top[0].path) + 1] = 0;
				(void)pw_scan(dir, NULL, &homes, &nh);
				Kfree(dir);
			}
		}
	}
	for ( i = 0; i < na; i++ ) {
		w[nw++] = a[i].user;
		if ( knl_ob_uuid_zero(&a[i].own) ) continue;
		w[nw++] = a[i].own;
		for ( k = 0; k < nh; k++ ) {
			if ( pw_same_id(&homes[k].u, &a[i].own) && pw_field_ok(homes[k].path) ) {
				a[i].home = homes[k].path;
				break;
			}
		}
	}

	/* the groups: the administrators', the users', then the others the accounts are of */
	g[0].g = ob_group_admin;
	g[0].gid = PSX_GID_ADMIN;
	g[0].name = pw_dup("wheel");
	g[1].g = ob_group_users;
	g[1].gid = PSX_GID_USERS;
	g[1].name = pw_dup("users");
	ng = 2;
	w[nw++] = ob_group_admin;
	w[nw++] = ob_group_users;
	for ( i = 0; i < na; i++ ) {
		for ( k = 0; k < a[i].ngrp; k++ ) {
			UB	*name;
			SZ	nl = 0;
			ER	ne = E_OK;

			if ( pw_grp_at(g, ng, &a[i].grp[k]) >= 0 ) continue;
			g[ng].g = a[i].grp[k];
			g[ng].gid = psx_id_of(&a[i].grp[k]);
			name = knl_ob_name(&a[i].grp[k], &nl, &ne);
			g[ng].name = pw_login(name, "");
			if ( name != NULL ) Kfree(name);
			if ( g[ng].name != NULL && g[ng].name[0] == 0 ) {
				char	b[16];
				PWTXT	t = { b, 0, sizeof(b), FALSE };

				tx_put(&t, "g");
				tx_dec(&t, g[ng].gid);
				Kfree(g[ng].name);
				g[ng].name = pw_dup(b);
			}
			for ( m = 0; g[ng].name != NULL && m < ng; m++ ) {
				if ( pw_same(g[m].name, g[ng].name) ) {
					PWTXT	t = { NULL, 0, 0, FALSE };

					tx_put(&t, g[ng].name);
					tx_put(&t, "_");
					tx_dec(&t, g[ng].gid);
					Kfree(g[ng].name);
					g[ng].name = t.b;	/* NULL for no memory */
					break;
				}
			}
			w[nw++] = a[i].grp[k];
			ng++;
			if ( g[ng - 1].name == NULL ) {
				er = E_NOMEM;
				goto out;
			}
		}
	}
	if ( g[0].name == NULL || g[1].name == NULL ) {
		er = E_NOMEM;
		goto out;
	}

	shell = ( fs_stat("/bin/bash", &st) >= EX_OK ) ? "/bin/bash" : "/bin/sh";
	for ( i = 0; i < na; i++ ) {
		tx_put(&pw, a[i].login);
		tx_put(&pw, ":x:");
		tx_dec(&pw, a[i].uid);
		tx_put(&pw, ":");
		tx_dec(&pw, a[i].gid);
		tx_put(&pw, ":");
		tx_put(&pw, a[i].gecos);
		tx_put(&pw, ":");
		tx_put(&pw, a[i].home);
		tx_put(&pw, ":");
		tx_put(&pw, shell);
		tx_put(&pw, "\n");
	}
	for ( k = 0; k < ng; k++ ) {
		tx_put(&gr, g[k].name);
		tx_put(&gr, ":x:");
		tx_dec(&gr, g[k].gid);
		tx_put(&gr, ":");
		first = TRUE;
		for ( i = 0; i < na; i++ ) {
			if ( !pw_member(&a[i], &g[k].g) ) continue;
			if ( !first ) tx_put(&gr, ",");
			tx_put(&gr, a[i].login);
			first = FALSE;
		}
		tx_put(&gr, "\n");
	}
	if ( pw.bad || gr.bad || pw.b == NULL || gr.b == NULL ) {
		er = E_NOMEM;
		goto out;
	}
	er = pw_update(PW_PASSWD, pw.b, &pw_last_pw);
	pw.b = NULL;
	if ( er >= E_OK ) er = pw_update(PW_GROUP, gr.b, &pw_last_gr);
	gr.b = NULL;
	if ( er >= E_OK ) {
		pw_watch_set(w, nw);
		w = NULL;
	}

    out:
	if ( pw.b != NULL ) Kfree(pw.b);
	if ( gr.b != NULL ) Kfree(gr.b);
	if ( a != NULL ) pw_acc_free(a, na);
	if ( g != NULL ) {
		for ( k = 0; k < ng; k++ ) {
			if ( g[k].name != NULL ) Kfree(g[k].name);
		}
		Kfree(g);
	}
	if ( w != NULL ) Kfree(w);
	if ( persons != NULL ) Kfree(persons);
	pw_home_free(top, ntop);
	pw_home_free(homes, nh);
	return er;
}

/* ---------------------------------------------------------------- /etc/localtime */

#define PW_LOCALTIME	"/etc/localtime"
#define LT_MAX		512

IMPORT INT knl_dt_tzif( UB *buf, INT max );	/* sysman/datetime.c */

LOCAL UB	*lt_last = NULL;	/* what /etc/localtime was last written with (NULL: not yet this start) */
LOCAL INT	lt_nlast = 0;

LOCAL BOOL lt_same( CONST UB *a, INT na, CONST UB *b, INT nb )
{
	INT	i;

	if ( a == NULL || b == NULL || na != nb ) return FALSE;
	for ( i = 0; i < na; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether path holds the len bytes of t */
LOCAL BOOL lt_file_is( CONST char *path, CONST UB *t, INT len )
{
	UB	b[LT_MAX + 1];
	INT	fd, n;

	fd = fs_open(path, O_RDONLY);
	if ( fd < 0 ) return FALSE;
	n = fs_read(fd, b, sizeof(b));
	(void)fs_close(fd);
	return lt_same(b, n, t, len);
}

/*
 * /etc/localtime as the system's zone is (design 5.10.15), for the
 * C libraries of Linux programs given no TZ: written when the zone
 * changes (datetime.c kicks the task), binary, as Linux's is
 */
LOCAL ER lt_write( void )
{
	UB	*b;
	INT	n, fd, w;
	ER	er = E_OK;

	b = (UB *)Kmalloc(LT_MAX);
	if ( b == NULL ) return E_NOMEM;
	n = knl_dt_tzif(b, LT_MAX);
	if ( n < 0 || lt_same(b, n, lt_last, lt_nlast) ) {
		Kfree(b);
		return ( n < 0 ) ? (ER)n : E_OK;
	}
	if ( lt_last != NULL || !lt_file_is(PW_LOCALTIME, b, n) ) {
		fd = fs_open_mode(PW_LOCALTIME, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if ( fd < 0 ) {
			er = (ER)fd;
		} else {
			w = fs_write(fd, b, (SZ)n);
			if ( w < 0 ) {
				er = (ER)w;
			} else if ( w != n ) {
				er = EX_IO;
			}
			(void)fs_close(fd);
		}
	}
	if ( er < E_OK ) {
		Kfree(b);
		return er;
	}
	if ( lt_last != NULL ) Kfree(lt_last);
	lt_last = b;
	lt_nlast = n;
	return E_OK;
}

/* ---------------------------------------------------------------- the task */

LOCAL void pw_task( INT stacd, void *exinf )
{
	UINT	ptn;
	ER	er, er2, said = 1;		/* no answer yet */

	for ( ;; ) {
		(void)tk_clr_flg(pw_flg, 0);
		er = pw_write();
		er2 = lt_write();
		if ( er >= E_OK && er2 < E_OK ) er = er2;
		if ( er != said ) {		/* each new answer once */
			if ( er < E_OK ) {
				DLOG(OB, (UB *)"passwd: /etc/passwd not written yet (%d), trying again\n", (INT)er);
			} else {
				DLOG(OB, (UB *)"passwd: /etc/passwd and /etc/group as the accounts are\n");
			}
			said = er;
		}
		(void)tk_wai_flg(pw_flg, 1, TWF_ORW, &ptn, ( er < E_OK ) ? PW_RETRY : TMO_FEVR);
	}
}

LOCAL ER pw_start( void )
{
	T_CFLG	cf;
	T_CMTX	cm;
	T_CTSK	ct;
	ID	flg, mtx, tid;

	if ( pw_flg > 0 ) return E_OK;
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	mtx = tk_cre_mtx(&cm);
	if ( mtx <= 0 ) return (ER)mtx;
	knl_memset(&cf, 0, sizeof(cf));
	cf.flgatr = TA_TFIFO | TA_WSGL;
	flg = tk_cre_flg(&cf);
	if ( flg <= 0 ) {
		(void)tk_del_mtx(mtx);
		return (ER)flg;
	}
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)pw_task;
	ct.itskpri = 30;		/* low: the files are never urgent */
	ct.stksz = 16 * 1024;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 ) {
		(void)tk_del_flg(flg);
		(void)tk_del_mtx(mtx);
		return (ER)tid;
	}
	pw_wmtx = mtx;
	pw_flg = flg;
	return tk_sta_tsk(tid, 0);
}

/* The task that keeps /etc/passwd and /etc/group, started once the system volume is there; again: they are written again */
EXPORT ER knl_ob_passwd_start( void )
{
	ER	er = pw_start();

	if ( er < E_OK ) DLOG(OB, (UB *)"passwd: the task of /etc/passwd did not start (%d)\n", (INT)er);
	knl_ob_passwd_kick();
	return er;
}

/* An account or an own object changed: the files are to say so (never waits) */
EXPORT void knl_ob_passwd_kick( void )
{
	if ( pw_flg > 0 ) (void)tk_set_flg(pw_flg, 1);
}

/* The name of object u changed (ob_set_atr): the files written again when they name it */
EXPORT void knl_ob_passwd_renamed( CONST TS_UUID *u )
{
	INT	i;
	BOOL	hit = FALSE;

	if ( pw_flg <= 0 || pw_wmtx <= 0 || u == NULL ) return;
	(void)tk_loc_mtx(pw_wmtx, TMO_FEVR);
	for ( i = 0; i < pw_nwatch && !hit; i++ ) {
		hit = pw_same_id(&pw_watch[i], u);
	}
	(void)tk_unl_mtx(pw_wmtx);
	if ( hit ) knl_ob_passwd_kick();
}

/* A process's asking for the files to be written again (lxpkg, once it has put programs in): never waits */
EXPORT ER ob_syn_etc( void )
{
	knl_ob_passwd_kick();
	return E_OK;
}
