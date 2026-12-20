/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obuser.c
 *	Users, their passwords, and logging in (design 18.10)
 *
 *	A user is a file object whose metadata says so:
 *	  "tessronos": { "user": { "name": ..., "groups": [ UUID, ... ],
 *				"alg": "yescrypt", "n": N, "r": r, "t": t, "p": p,
 *				"salt": hex, "hash": hex } }
 *	The hash is that of the password with the salt by the method alg
 *	with its costs (obpwh.c); the password itself is kept nowhere. A
 *	user whose metadata has no alg has the hash of before, PBKDF2-
 *	HMAC-SHA256 with "iter" iterations: logging in with the right
 *	password makes it again with the current method, as it does a hash
 *	of lower costs than the current ones. Logging in checks the password
 *	and gives the calling process the user's credentials: the user and
 *	its groups, the first of them its own group.
 *
 *	The person changes their own password through the desktop, which
 *	asks for it in a panel of its own and checks the one set before
 *	(knl_ob_pwd_change): the program that asked never sees either.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/sysdef.h>
#include "obj.h"
#include <ts/dlog.h>
#include <ts/sysnote.h>

#define OBU_ITER	4096		/* the iterations of a PBKDF2 hash that says none */

LOCAL INT hex_of( UB c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

/* Hex text as bytes: how many, or -1 */
LOCAL INT unhex( CONST UB *s, UB *out, INT max )
{
	INT	n = 0, a, b;

	while ( s[0] != 0 && s[1] != 0 && n < max ) {
		a = hex_of(s[0]);
		b = hex_of(s[1]);
		if ( a < 0 || b < 0 ) return -1;
		out[n++] = (UB)( ( a << 4 ) | b );
		s += 2;
	}
	return ( s[0] == 0 ) ? n : -1;
}

LOCAL void tohex( CONST UB *in, INT n, UB *out )
{
	CONST char	*h = "0123456789abcdef";
	INT		i;

	for ( i = 0; i < n; i++ ) {
		out[2 * i] = (UB)h[in[i] >> 4];
		out[2 * i + 1] = (UB)h[in[i] & 15];
	}
	out[2 * n] = 0;
}

/* The same bytes, looked at all the way through so the time says nothing */
LOCAL BOOL same_bytes( CONST UB *a, CONST UB *b, INT n )
{
	UB	d = 0;
	INT	i;

	for ( i = 0; i < n; i++ ) {
		d |= (UB)( a[i] ^ b[i] );
	}
	return (BOOL)( d == 0 );
}

/*
 * Whether a process acts as an administrator: the system, or a user in
 * the administrators' group. The kernel (0) is.
 */
EXPORT BOOL knl_ob_pid_admin( ID pid )
{
	CONST T_OBCRD	*crd;
	INT		i;

	if ( pid <= 0 ) {
		return TRUE;
	}
	crd = knl_ob_crd_of(pid);
	if ( crd == NULL ) {
		return FALSE;
	}
	if ( ts_uuid_cmp(&crd->user, &ob_user_system) == 0 ) {
		return TRUE;
	}
	for ( i = 0; i < crd->ngrp && i < CNF_OB_MAX_GROUPS; i++ ) {
		if ( ts_uuid_cmp(&crd->grp[i], &ob_group_admin) == 0 ) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * Only a user the system made counts: one on this machine's system
 * volume, owned by the system or by itself, which only an administrator
 * can arrange. Anyone may write an object that says it is a user of the
 * administrators' group, and anyone may put in a medium of their own
 * with such an object on it, owned by the system as its metadata says
 * (the file manager makes such an owner nobody off the system volume as
 * well); logging in as that, or setting its password, must not work.
 */
LOCAL BOOL user_trusted( CONST TS_UUID *user )
{
	CONST T_OBMGR	*m = knl_ob_mgr_of(user);
	T_OBPRT		*prt = NULL;
	BOOL		trusted = FALSE;

	if ( !knl_obfile_on_sys(user) ) {
		return FALSE;
	}
	if ( m != NULL && m->prot != NULL && m->prot(user, &prt) >= E_OK && prt != NULL ) {
		trusted = (BOOL)( ts_uuid_cmp(&prt->owner, &ob_user_system) == 0
			       || ts_uuid_cmp(&prt->owner, user) == 0 );
	}
	if ( prt != NULL ) Kfree(prt);
	return trusted;
}

/* A user's hash as its object keeps it: the method and its costs, the salt and the hash */
typedef struct {
	T_OBPWH	a;
	UB	salt[OB_PWH_SALT_MAX];
	INT	nsalt;
	UB	hash[OB_PWH_LEN];
} OBU_PWREC;

/* A cost of the method: a whole number from 0 to UW's largest, or 'dflt' when there is none */
LOCAL BOOL pwd_cost( CONST UB *j, INT len, INT u, CONST char *key, UW dflt, UW *p_val )
{
	INT	m = knl_oj_member(j, len, u, key);
	D	v;

	if ( m < 0 ) {
		*p_val = dflt;
		return TRUE;
	}
	if ( !knl_oj_num(j, len, m, &v) || v < 0 || v > (D)0xffffffffU ) {
		return FALSE;
	}
	*p_val = (UW)v;
	return TRUE;
}

/*
 * The hash of the user whose metadata j has the object "user" at u, into
 * *r: E_OK, or E_OACV when it has none or not as it should be (nobody
 * then logs in as it). No alg: the PBKDF2 of before, of "iter" iterations.
 */
LOCAL ER pwd_read( CONST UB *j, INT len, INT u, OBU_PWREC *r )
{
	UB	s[2 * OB_PWH_SALT_MAX + 2];
	INT	n;
	BOOL	ok;

	knl_memset(r, 0, sizeof(*r));
	if ( knl_oj_str(j, len, knl_oj_member(j, len, u, "salt"), s, sizeof(s)) < 0
	  || ( r->nsalt = unhex(s, r->salt, sizeof(r->salt)) ) < OB_PWH_SALT_MIN
	  || knl_oj_str(j, len, knl_oj_member(j, len, u, "hash"), s, sizeof(s)) < 0
	  || unhex(s, r->hash, OB_PWH_LEN) != OB_PWH_LEN ) {
		return E_OACV;
	}
	n = knl_oj_str(j, len, knl_oj_member(j, len, u, "alg"), s, sizeof(s));
	if ( n < 0 ) {
		knl_strcpy(r->a.alg, OB_PWH_PBKDF2);
		r->a.p = 1;
		ok = pwd_cost(j, len, u, "iter", OBU_ITER, &r->a.t);
	} else if ( n == 0 || n >= OB_PWH_ALGLEN ) {
		return E_OACV;
	} else {
		knl_memcpy(r->a.alg, s, n + 1);
		ok = (BOOL)( pwd_cost(j, len, u, "n", 0, &r->a.n) && pwd_cost(j, len, u, "r", 0, &r->a.r)
			  && pwd_cost(j, len, u, "t", 0, &r->a.t) && pwd_cost(j, len, u, "p", 1, &r->a.p) );
	}
	return ok ? E_OK : E_OACV;
}

LOCAL ER pwd_write( CONST TS_UUID *user, CONST UB *password );

EXPORT ER knl_ob_login_check( CONST TS_UUID *user, CONST UB *password, T_OBCRD *crd )
{
	UB		*j, got[OB_PWH_LEN];
	OBU_PWREC	*r;
	INT		len = 0, cap = 0, u, arr, pos, e, pwlen = 0;
	BOOL		stale = FALSE;
	ER		er;

	if ( user == NULL || password == NULL || crd == NULL ) {
		return E_PAR;
	}
	r = (OBU_PWREC *)Kmalloc(sizeof(OBU_PWREC));
	if ( r == NULL ) {
		return E_NOMEM;
	}
	len = knl_ob_meta_all(user, 0, &j, &cap);
	if ( len < 0 ) {
		Kfree(r);
		return (ER)len;
	}
	er = E_OK;
	u = knl_oj_path(j, len, "tessronos", "user");
	if ( u < 0 || j[u] != '{' ) {
		er = E_OBJ;			/* not a user */
		goto out;
	}
	if ( !user_trusted(user) ) {
		er = E_OACV;
		goto out;
	}
	er = pwd_read(j, len, u, r);
	if ( er < E_OK ) {
		goto out;			/* no password set: nobody logs in as it */
	}
	while ( password[pwlen] != 0 ) pwlen++;
	er = knl_ob_pwh_make(&r->a, password, (SZ)pwlen, r->salt, (SZ)r->nsalt, got);
	if ( er < E_OK ) {
		/* the memory the hash costs not there now: told as it is, so that it is tried again */
		er = ( er == E_NOMEM ) ? E_NOMEM : E_OACV;
		goto out;
	}
	if ( !same_bytes(got, r->hash, OB_PWH_LEN) ) {
		er = E_OACV;
		goto out;
	}
	stale = knl_ob_pwh_stale(&r->a);

	knl_memset(crd, 0, sizeof(*crd));
	crd->user = *user;
	arr = knl_oj_member(j, len, u, "groups");
	pos = arr;
	while ( arr >= 0 && crd->ngrp < CNF_OB_MAX_GROUPS
	     && ( e = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
		UB	us[TS_UUID_STRLEN + 1];

		if ( knl_oj_str(j, len, e, us, sizeof(us)) == TS_UUID_STRLEN
		  && ts_str_to_uuid((CONST char *)us, &crd->grp[crd->ngrp]) >= E_OK ) {
			crd->ngrp++;
		}
	}
	er = E_OK;
    out:
	knl_ob_wipe(got, sizeof(got));
	knl_ob_wipe(r, sizeof(*r));
	Kfree(r);
	knl_ob_wipe(j, (SZ)( ( cap > len ) ? cap : len ));	/* the salt and the hash with the rest */
	Kfree(j);
	if ( er >= E_OK && stale ) {
		/* a hash of before, or of lower costs: made again now that the password is known */
		ER	w = pwd_write(user, password);

		DLOG(OB, (UB *)"obuser: the hash of a password made again with the current method (%d)\n", (INT)w);
	}
	return er;
}

LOCAL BOOL user_fixed( CONST TS_UUID *user );

LOCAL UW	login_refused = 0;		/* the logins of processes refused since the start */

/*
 * A process logs in as another user: it acts as that user from then on,
 * without the administrators' group even for a user of it. A program
 * that knows a password is not to be an administrator by it for as long
 * as it runs: the rights are asked of the person for a while
 * (DT_RQ_ADMIN, knl_ob_adm_give), as the desktop's own programs ask.
 * Nobody logs in as the accounts that are no person's (管理者, U-16).
 * A login refused is told on the console with the process that asked
 * and how many there have been, never the name or the password. It is
 * not made to wait (U-5); the hashes are made one at a time, and a
 * process's turn comes after the desktop's (knl_ob_pwh_make).
 */
EXPORT ER ob_login( CONST TS_UUID *user, CONST UB *password )
{
	T_OBCRD	*crd;
	ID	pid = ts_get_pid();
	INT	g, k;
	ER	er;

	if ( pid <= 0 ) {
		return E_OBJ;			/* the kernel acts as the system, always */
	}
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( crd == NULL ) {
		return E_NOMEM;
	}
	er = ( user != NULL && user_fixed(user) ) ? E_OACV : knl_ob_login_check(user, password, crd);
	if ( er >= E_OK ) {
		for ( g = 0, k = 0; g < crd->ngrp && g < CNF_OB_MAX_GROUPS; g++ ) {
			if ( ts_uuid_cmp(&crd->grp[g], &ob_group_admin) != 0 ) {
				crd->grp[k++] = crd->grp[g];
			}
		}
		crd->ngrp = k;
		er = knl_ob_set_crd(pid, crd);
	}
	knl_memset(crd, 0, sizeof(*crd));
	Kfree(crd);
	if ( er < E_OK && er != E_NOMEM && er != E_PAR ) {
		INT	refused = (INT)__atomic_add_fetch(&login_refused, 1, __ATOMIC_RELAXED);

		DLOG(OB, (UB *)"obuser: a login asked by process %d refused (%d), %d refused since the start\n",
			  (INT)pid, (INT)er, refused);
	}

	return er;
}

/* ---------------------------------------------------------------- the accounts the system makes */

/*
 * Whether a user has a password: 1 its metadata has the hash, 0 not,
 * E_OBJ when the object is no user, or the error reading it
 */
LOCAL INT pwd_state( CONST TS_UUID *user )
{
	UB	*j, s[80];
	INT	len = 0, u, st;

	len = knl_ob_meta_all(user, 0, &j, NULL);
	if ( len < 0 ) {
		return len;
	}
	if ( ( u = knl_oj_path(j, len, "tessronos", "user") ) >= 0 && j[u] == '{' ) {
		st = ( knl_oj_str(j, len, knl_oj_member(j, len, u, "hash"), s, sizeof(s)) > 0 ) ? 1 : 0;
	} else {
		st = E_OBJ;
	}
	Kfree(j);
	return st;
}

LOCAL BOOL has_password( CONST TS_UUID *user )
{
	return (BOOL)( pwd_state(user) > 0 );
}

/*
 * An account of a fixed UUID, made the first time it is asked for on the
 * volume of the system box: a user named name of group g1 (and g2 when
 * not NULL), with no password, owned by the system and closed to
 * everyone else -- its metadata keeps the hash of the password, and a
 * user object counts only when the system owns it (knl_ob_login_check).
 */
LOCAL ER account_ready( CONST TS_UUID *user, CONST char *name, CONST TS_UUID *g1, CONST TS_UUID *g2 )
{
	T_OBCRE	c;
	T_OBREF	r;
	T_OBPRT	*p;
	TS_UUID	box, got;
	UB	*j;
	INT	n, room;
	ER	er;

	if ( ob_ref_obj(user, &r) >= E_OK ) {
		return E_OK;
	}
	/* the name twice, each byte of it written out at most as \uXXXX */
	room = 512 + 12 * (INT)knl_strlen(name);
	j = (UB *)Kmalloc((SZ)room);
	p = (T_OBPRT *)Kmalloc(sizeof(T_OBPRT));
	if ( j == NULL || p == NULL ) {
		if ( j != NULL ) Kfree(j);
		if ( p != NULL ) Kfree(p);
		return E_NOMEM;
	}
	n = knl_oj_put(j, 0, room, "{\"name\":");
	n = knl_oj_put_str(j, n, room, (CONST UB *)name);
	n = knl_oj_put(j, n, room, ",\"refCount\":0,\"recordCount\":0,"
		       "\"editable\":true,\"deletable\":false,\"readable\":true,"
		       "\"tessronos\":{\"user\":{\"name\":");
	n = knl_oj_put_str(j, n, room, (CONST UB *)name);
	n = knl_oj_put(j, n, room, ",\"groups\":[");
	n = knl_oj_put_uuid(j, n, room, g1);
	if ( g2 != NULL ) {
		n = knl_oj_put(j, n, room, ",");
		n = knl_oj_put_uuid(j, n, room, g2);
	}
	n = knl_oj_put(j, n, room, "]}}}");
	knl_memset(p, 0, sizeof(*p));
	p->owner = ob_user_system;
	p->group = *g1;
	p->mode = 0600;
	p->attr = OB_A_PERM;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = j;
	c.jsonsz = ( n > 0 ) ? n : 0;
	c.prt = p;
	c.uuid = *user;
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) >= E_OK && ob_ref_obj(&box, &r) >= E_OK ) {
		c.near = box;
	}
	er = ( n > 0 ) ? ob_cre_obj(&c, &got) : E_LIMIT;
	Kfree(j);
	Kfree(p);
	return er;
}

/*
 * 管理者: of the administrators' and the ordinary users' groups. An
 * account of the system's own (design 8.7.8, U-16): nobody logs in as
 * it nor is made an administrator with its password; its metadata keeps
 * the users' seal keys (8.7.5).
 */
LOCAL ER admin_ready( void )
{
	return account_ready(&ob_user_admin, "管理者", &ob_group_admin, &ob_group_users);
}

/* The accounts that are no person's: the system, 管理者, 利用者 */
LOCAL BOOL user_fixed( CONST TS_UUID *user )
{
	return (BOOL)( ts_uuid_cmp(user, &ob_user_system) == 0 || ts_uuid_cmp(user, &ob_user_admin) == 0
		    || ts_uuid_cmp(user, &ob_user_person) == 0 );
}

/*
 * Whether user is a person's account (a named user): a user object the
 * system made, and none of the fixed accounts. *p_admin, when not NULL:
 * whether it is of the administrators' group.
 */
EXPORT BOOL knl_ob_is_user( CONST TS_UUID *user, BOOL *p_admin )
{
	UB	*j = NULL, us[TS_UUID_STRLEN + 1];
	INT	len, u, arr, pos, e;
	BOOL	yes = FALSE, admin = FALSE;
	TS_UUID	g;

	if ( p_admin != NULL ) *p_admin = FALSE;
	if ( user == NULL || user_fixed(user) || !user_trusted(user) ) {
		return FALSE;
	}
	len = knl_ob_meta_all(user, 0, &j, NULL);
	if ( len < 0 ) {
		return FALSE;
	}
	u = knl_oj_path(j, len, "tessronos", "user");
	if ( u >= 0 && j[u] == '{' ) {
		yes = TRUE;
		arr = knl_oj_member(j, len, u, "groups");
		pos = arr;
		while ( arr >= 0 && ( e = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
			if ( knl_oj_str(j, len, e, us, sizeof(us)) == TS_UUID_STRLEN
			  && ts_str_to_uuid((CONST char *)us, &g) >= E_OK && ts_uuid_cmp(&g, &ob_group_admin) == 0 ) {
				admin = TRUE;
			}
		}
	}
	Kfree(j);
	if ( p_admin != NULL ) *p_admin = admin;
	return yes;
}

/* An account just made taken away again: it is made permanent (OB_A_PERM), which binds even the system */
LOCAL void account_drop( CONST TS_UUID *user )
{
	UB	pb[OB_PRT_SIZE(16, 4)];
	T_OBPRT	*p = (T_OBPRT *)pb;
	SZ	asz = 0;

	if ( ob_get_prt(user, p, sizeof(pb), &asz) >= E_OK ) {
		p->attr &= ~OB_A_PERM;
		(void)ob_set_prt(user, p);
	}
	(void)ob_del_obj(user);
}

/*
 * A person's account made (design 8.7.8): a user object of a new UUID
 * named name, of the ordinary users' group and, with admin, of the
 * administrators' too, owned by the system as every account is, with
 * password set. Only a task of the kernel makes one (the desktop, for
 * the screen that makes the first user). The new user's UUID in *p_user.
 */
LOCAL ER acc_add( CONST TS_UUID *user );

EXPORT ER knl_ob_user_make( CONST UB *name, CONST UB *password, BOOL admin, TS_UUID *p_user )
{
	TS_UUID	u, *had = NULL;
	INT	n;
	ER	er;

	if ( name == NULL || name[0] == 0 || password == NULL || password[0] == 0 || p_user == NULL ) {
		return E_PAR;
	}
	if ( ts_get_pid() > 0 ) {
		return E_OACV;
	}
	/* the list of the accounts there, made from USERS first on a system before it (knl_usres_users) */
	n = knl_usres_users(&had);
	if ( had != NULL ) Kfree(had);
	if ( n < 0 && n != E_NOEXS ) {
		return n;
	}
	er = ts_gen_uuid(&u);
	if ( er < E_OK ) {
		return er;
	}
	er = account_ready(&u, (CONST char *)name, &ob_group_users, admin ? &ob_group_admin : NULL);
	if ( er >= E_OK ) {
		er = pwd_write(&u, password);
		if ( er >= E_OK ) {
			er = acc_add(&u);
		}
		if ( er < E_OK ) {
			account_drop(&u);
		}
	}
	if ( er >= E_OK ) {
		*p_user = u;
		knl_ob_passwd_kick();
		DLOG(OB, (UB *)"obuser: a user made%s\n", admin ? ", of the administrators" : "");
	}
	return er;
}

/*
 * Whether the person the session asked for belongs to is of the
 * administrators' group and has a password: the panel then asks that
 * one's own password alone (knl_ob_admin_check); else it asks the name
 * and the password of someone who is (knl_ob_admin_check_as).
 */
EXPORT BOOL knl_ob_admin_self( void )
{
	CONST T_OBCRD	*s = knl_ses_crd(knl_ses_of(ts_get_pid()));
	BOOL		admin = FALSE;

	return (BOOL)( s != NULL && knl_ob_is_user(&s->user, &admin) && admin && pwd_state(&s->user) > 0 );
}

/* Whether any person's account of the administrators' group has a password */
LOCAL BOOL admin_exists( void )
{
	TS_UUID	*users = NULL;
	INT	n, i;
	BOOL	admin = FALSE, any = FALSE;

	n = knl_usres_users(&users);
	for ( i = 0; i < n && !any; i++ ) {
		any = (BOOL)( knl_ob_is_user(&users[i], &admin) && admin && pwd_state(&users[i]) > 0 );
	}
	if ( users != NULL ) Kfree(users);
	return any;
}

/*
 * Whether password is the administrator's (8.7.2) for the person the
 * session asked for belongs to: that person's own password when of the
 * administrators' group (knl_ob_admin_self); E_OACV for anyone else, who
 * is asked for the name too (knl_ob_admin_check_as), so that a password
 * alone makes nobody an administrator. 管理者's password makes nobody an
 * administrator either (U-16). Without a password: E_OK when there is
 * someone to ask for the password, E_NOEXS when there is none.
 */
EXPORT ER knl_ob_admin_check( CONST UB *password )
{
	CONST T_OBCRD	*s = knl_ses_crd(knl_ses_of(ts_get_pid()));	/* the session asked for */
	T_OBCRD		*crd;
	ER		er = E_OACV;

	if ( password == NULL ) {
		return ( knl_ob_admin_self() || admin_exists() ) ? E_OK : E_NOEXS;
	}
	if ( !knl_ob_admin_self() ) {
		return admin_exists() ? E_OACV : E_NOEXS;
	}
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( crd == NULL ) {
		return E_NOMEM;
	}
	if ( knl_ob_login_check(&s->user, password, crd) >= E_OK && knl_ob_is_admin(crd) ) {
		er = E_OK;
	}
	knl_memset(crd, 0, sizeof(*crd));
	Kfree(crd);
	return er;
}

/* The name of a user whole (UTF-8, Kmalloc); NULL when it has none or no memory */
LOCAL UB *account_name( CONST TS_UUID *user )
{
	UB	*b;
	SZ	asz = 0;

	if ( ob_ref_nam(user, NULL, 0, &asz) < E_OK || asz <= 0 || asz >= 0x10000 ) {
		return NULL;
	}
	b = (UB *)Kmalloc(asz + 1);
	if ( b != NULL && ob_ref_nam(user, b, asz + 1, &asz) >= E_OK ) {
		b[asz] = 0;
		return b;
	}
	if ( b != NULL ) Kfree(b);
	return NULL;
}

/*
 * Whether name and password are a person's of the administrators' group
 * (8.7.2, U-16): E_OK when so. E_OACV when not, with no telling whether
 * the name or the password was wrong; 管理者, the system and 利用者 are
 * never a person's whatever is typed. E_NOEXS when there is no one with a
 * password to ask.
 */
EXPORT ER knl_ob_admin_check_as( CONST UB *name, CONST UB *password )
{
	T_OBCRD	*crd;
	TS_UUID	*users = NULL;
	UB	*nm;
	INT	n, i;
	BOOL	admin = FALSE, any = FALSE;
	ER	er = E_OACV;

	if ( name == NULL || password == NULL ) {
		return E_PAR;
	}
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( crd == NULL ) {
		return E_NOMEM;
	}
	n = knl_usres_users(&users);
	for ( i = 0; i < n; i++ ) {
		if ( !knl_ob_is_user(&users[i], &admin) || !admin || pwd_state(&users[i]) <= 0 ) {
			continue;
		}
		any = TRUE;
		nm = account_name(&users[i]);
		if ( nm != NULL && knl_strcmp((CONST char *)nm, (CONST char *)name) == 0
		  && knl_ob_login_check(&users[i], password, crd) >= E_OK && knl_ob_is_admin(crd) ) {
			er = E_OK;
		}
		if ( nm != NULL ) Kfree(nm);
		if ( er >= E_OK ) {
			break;
		}
	}
	knl_memset(crd, 0, sizeof(*crd));
	Kfree(crd);
	if ( users != NULL ) Kfree(users);
	return ( er < E_OK && !any ) ? E_NOEXS : er;
}

/*
 * Whether password is 管理者's: for the screen that makes the first user,
 * which takes over from a system where the person at the machine had
 * that password alone (8.7.6 before R1.600). E_NOEXS when it has none.
 */
EXPORT ER knl_ob_admin_old( CONST UB *password )
{
	T_OBCRD	*crd;
	ER	er = admin_ready();

	if ( er < E_OK ) {
		return er;
	}
	if ( !has_password(&ob_user_admin) ) {
		return E_NOEXS;
	}
	if ( password == NULL ) {
		return E_OK;
	}
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( crd == NULL ) {
		return E_NOMEM;
	}
	er = knl_ob_login_check(&ob_user_admin, password, crd);
	knl_memset(crd, 0, sizeof(*crd));
	Kfree(crd);
	return ( er < E_OK && er != E_NOMEM ) ? E_OACV : er;
}

/* A member of the user's object set to the JSON text q of n bytes: the new length, or -1 */
LOCAL INT user_set( UB *j, INT len, INT cap, CONST char *key, CONST UB *q, INT n )
{
	INT	u = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "user") : -1;

	return ( u >= 0 && n > 0 ) ? knl_oj_set(j, len, cap, u, key, q, n) : -1;
}

/*
 * A new password's hash written into the user's metadata: the current
 * method and its costs, a new salt and the hash; the count of PBKDF2 of
 * before taken out
 */
LOCAL ER pwd_write( CONST TS_UUID *user, CONST UB *password )
{
	T_OBPWH		a;
	UB		*j, salt[OB_PWH_SALT], hash[OB_PWH_LEN];
	UB		hs[2 * OB_PWH_LEN + 1], ss[2 * OB_PWH_SALT + 1], q[2 * OB_PWH_LEN + 8];
	INT		len = 0, u, pwlen = 0, cap;
	ER		er;

	er = ts_get_random(salt, sizeof(salt));
	if ( er < E_OK ) {
		return er;
	}
	while ( password[pwlen] != 0 ) pwlen++;
	knl_ob_pwh_current(&a);
	er = knl_ob_pwh_make(&a, password, (SZ)pwlen, salt, sizeof(salt), hash);
	if ( er < E_OK ) {
		return er;
	}

	/* the metadata whole, with room for the method, its costs, the salt and the hash */
	len = knl_ob_meta_all(user, 512, &j, &cap);
	if ( len < 0 ) {
		knl_ob_wipe(hash, sizeof(hash));
		return (ER)len;
	}
	u = knl_oj_path(j, len, "tessronos", "user");
	if ( u < 0 || j[u] != '{' ) {
		knl_ob_wipe(hash, sizeof(hash));
		Kfree(j);
		return E_OBJ;
	}
	tohex(salt, sizeof(salt), ss);
	tohex(hash, sizeof(hash), hs);

	len = user_set(j, len, cap, "alg", q, knl_oj_put_str(q, 0, sizeof(q), (CONST UB *)a.alg));
	len = user_set(j, len, cap, "n", q, knl_oj_put_num(q, 0, sizeof(q), (D)a.n));
	len = user_set(j, len, cap, "r", q, knl_oj_put_num(q, 0, sizeof(q), (D)a.r));
	len = user_set(j, len, cap, "t", q, knl_oj_put_num(q, 0, sizeof(q), (D)a.t));
	len = user_set(j, len, cap, "p", q, knl_oj_put_num(q, 0, sizeof(q), (D)a.p));
	len = user_set(j, len, cap, "salt", q, knl_oj_put_str(q, 0, sizeof(q), ss));
	len = user_set(j, len, cap, "hash", q, knl_oj_put_str(q, 0, sizeof(q), hs));
	u = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "user") : -1;
	len = ( u >= 0 ) ? knl_oj_drop(j, len, u, "iter") : -1;

	er = ( len > 0 ) ? knl_ob_meta_write(user, j, len) : E_LIMIT;
	knl_ob_wipe(j, (SZ)cap);		/* the new salt and hash, and the old ones */
	Kfree(j);
	knl_ob_wipe(hash, sizeof(hash));
	knl_ob_wipe(hs, sizeof(hs));
	knl_ob_wipe(q, sizeof(q));

	return er;
}

/* A new password: for the user itself, or an administrator */
EXPORT ER ob_set_pwd( CONST TS_UUID *user, CONST UB *password )
{
	CONST T_OBCRD	*me = knl_ob_crd_of(ts_get_pid());

	if ( user == NULL || password == NULL || password[0] == 0 ) {
		return E_PAR;			/* no empty password, as knl_ob_pwd_change */
	}
	if ( !knl_ob_is_admin(me) ) {
		if ( ts_uuid_cmp(&me->user, user) != 0 ) {
			return E_OACV;
		}
		/*
		 * Its own password, once set, is changed only with the old one
		 * typed (knl_ob_pwd_change, asked by the desktop): a program
		 * acting as the user must not put a password of its own over it.
		 */
		if ( pwd_state(user) > 0 ) {
			return E_OACV;
		}
	}
	return pwd_write(user, password);
}

/* ---------------------------------------------------------------- a user's own password */

EXPORT INT knl_ob_pwd_state( CONST TS_UUID *user )
{
	INT	st;

	if ( user == NULL || ts_uuid_cmp(user, &ob_user_system) == 0 ) {
		return E_PAR;			/* the system logs in with no password */
	}
	st = pwd_state(user);
	return ( st == E_NOEXS ) ? E_OBJ : st;
}

EXPORT ER knl_ob_pwd_change( CONST TS_UUID *user, CONST UB *old, CONST UB *password )
{
	CONST TS_UUID	*o;
	T_OBCRD		*crd;
	INT		st;
	ER		er;

	if ( password == NULL || password[0] == 0 ) {
		return E_PAR;
	}
	st = knl_ob_pwd_state(user);
	if ( st < 0 ) {
		return st;
	}
	o = user;
	if ( st > 0 ) {
		/* one set already is changed only by one who types it */
		if ( old == NULL ) {
			return E_OACV;
		}
		crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
		if ( crd == NULL ) {
			return E_NOMEM;
		}
		er = knl_ob_login_check(o, old, crd);
		knl_memset(crd, 0, sizeof(*crd));
		Kfree(crd);
		if ( er < E_OK ) {
			return ( er == E_NOMEM ) ? er : E_OACV;
		}
	}
	if ( !user_trusted(o) ) {
		return E_OBJ;			/* no account the system made */
	}
	return pwd_write(o, password);
}

/* ---------------------------------------------------------------- seals */

/*
 * A seal is HMAC-SHA256 of what a program gives, with a key of the
 * calling user's own (the TACL's stickies keep what was allowed under
 * one, design 11.35.3): only the same user of the same machine makes the
 * same seal, and a change to one byte of what was sealed makes another.
 * The key is made by the system when the user first seals, and never
 * leaves the kernel. The keys are kept in the metadata of 管理者, the
 * account the system makes and keeps closed to everyone but itself and
 * the administrators (rw-------):
 *	"tessronos": { "seal": { "<the user's UUID>": hex, ... } }
 * Making a user's key anew makes every seal made before it fail.
 */
#define OBU_SEAL_KEY	32

LOCAL ID	seal_mtx = 0;

/*
 * The lock of the keys, made as the object manager starts: a kernel
 * object made by a process's task in its call would be the process's,
 * refused to it or let go when it ends
 */
/*
 * The object 管理者 that keeps the keys, made by the kernel once the
 * system volume is there: one a process's call made would have to give
 * the system an object of a fixed UUID, which the process may not
 */
EXPORT ER knl_ob_seal_ready( void )
{
	ER	er = admin_ready();

	if ( er < E_OK ) {
		DLOG(OB, (UB *)"obuser: the object 管理者 cannot be made (%d)\n", (INT)er);
	}
	(void)knl_usres_start();		/* USERS, and the own objects of 利用者 and 管理者 (obusres.c) */
	(void)knl_ob_passwd_start();		/* /etc/passwd and /etc/group (obpasswd.c) */
	(void)knl_ob_claude_start();		/* /etc/claude-code/CLAUDE.md (obclaude.c) */
	return er;
}

EXPORT ER knl_ob_seal_init( void )
{
	T_CMTX	cm;
	ID	m, none = 0;

	if ( __atomic_load_n(&seal_mtx, __ATOMIC_ACQUIRE) > 0 ) {
		return E_OK;
	}
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	m = tk_cre_mtx(&cm);
	if ( m <= 0 ) {
		return ( m < E_OK ) ? (ER)m : E_SYS;
	}
	if ( !__atomic_compare_exchange_n(&seal_mtx, &none, m, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		tk_del_mtx(m);
	}
	return knl_ob_pwh_init();		/* the queue of the password hashes (obpwh.c) */
}

/* The keys are read, changed and written by one at a time */
LOCAL ER seal_lock( void )
{
	T_CMTX	cm;
	ID	m, none = 0;

	if ( __atomic_load_n(&seal_mtx, __ATOMIC_ACQUIRE) <= 0 ) {
		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		m = tk_cre_mtx(&cm);
		if ( m <= 0 ) {
			DLOG(OB, (UB *)"obuser: the lock of the seal keys cannot be made (%d, pid %d)\n", (INT)m,
				  (INT)ts_get_pid());
			return ( m < E_OK ) ? (ER)m : E_SYS;
		}
		if ( !__atomic_compare_exchange_n(&seal_mtx, &none, m, FALSE,
						  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
			tk_del_mtx(m);			/* another made it first */
		}
	}
	return tk_loc_mtx(seal_mtx, TMO_FEVR);
}

/*
 * The seal key of a user into key: the one kept, or with `make` one made
 * when there is none, or with `fresh` one made anew in place of it.
 * E_NOEXS when there is none and none is to be made.
 */
LOCAL ER seal_key_put( CONST TS_UUID *user, BOOL make, BOOL fresh, CONST UB *given, UB key[OBU_SEAL_KEY] );

LOCAL ER seal_key( CONST TS_UUID *user, BOOL make, BOOL fresh, UB key[OBU_SEAL_KEY] )
{
	return seal_key_put(user, make, fresh, NULL, key);
}

/* The same, given: the key put in place of one kept (fresh), not made at random */
LOCAL ER seal_key_put( CONST TS_UUID *user, BOOL make, BOOL fresh, CONST UB *given, UB key[OBU_SEAL_KEY] )
{
	UB	*j = NULL, hex[2 * OBU_SEAL_KEY + 3], q[2 * OBU_SEAL_KEY + 8];
	char	us[TS_UUID_STRLEN + 1];
	INT	len, cap = 0, s, m, n;
	ER	er;

	er = admin_ready();
	if ( er < E_OK ) {
		return er;
	}
	if ( ts_uuid_to_str(user, us, sizeof(us)) < E_OK ) {
		return E_PAR;
	}
	er = seal_lock();
	if ( er < E_OK ) {
		return er;
	}
	len = knl_ob_meta_all(&ob_user_admin, 512, &j, &cap);
	if ( len < 0 ) {
		er = (ER)len;
		goto out;
	}
	s = knl_oj_path(j, len, "tessronos", "seal");
	if ( !fresh && s >= 0 && j[s] == '{' ) {
		m = knl_oj_member(j, len, s, us);
		if ( m >= 0 && knl_oj_str(j, len, m, hex, sizeof(hex)) == 2 * OBU_SEAL_KEY
		  && unhex(hex, key, OBU_SEAL_KEY) == OBU_SEAL_KEY ) {
			er = E_OK;
			goto out;
		}
	}
	if ( !make && !fresh ) {
		er = E_NOEXS;
		goto out;
	}
	if ( given != NULL ) {
		knl_memcpy(key, given, OBU_SEAL_KEY);
	} else {
		er = ts_get_random(key, OBU_SEAL_KEY);
		if ( er < E_OK ) {
			goto out;
		}
	}
	if ( s < 0 || j[s] != '{' ) {
		len = knl_oj_set_path(j, len, cap, "tessronos", "seal", (CONST UB *)"{}", 2);
		s = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "seal") : -1;
	}
	tohex(key, OBU_SEAL_KEY, hex);
	n = knl_oj_put_str(q, 0, sizeof(q), hex);
	len = ( s >= 0 && n > 0 ) ? knl_oj_set(j, len, cap, s, us, q, n) : -1;
	er = ( len > 0 ) ? knl_ob_meta_write(&ob_user_admin, j, len) : E_LIMIT;
	if ( er < E_OK ) {
		DLOG(OB, (UB *)"obuser: the seal key of %s cannot be kept (%d, pid %d)\n", us, (INT)er, (INT)ts_get_pid());
	}

    out:
	knl_memset(hex, 0, sizeof(hex));
	knl_memset(q, 0, sizeof(q));
	if ( j != NULL ) {
		knl_memset(j, 0, ( cap > len ) ? cap : ( len > 0 ) ? len : 0);
		Kfree(j);
	}
	tk_unl_mtx(seal_mtx);
	return er;
}

/* The user a seal of the calling process is made for */
LOCAL CONST TS_UUID *seal_user( void )
{
	CONST T_OBCRD	*crd = knl_ob_crd_of(ts_get_pid());

	return ( crd != NULL ) ? &crd->user : &ob_user_system;
}

EXPORT ER knl_ob_seal_as( CONST TS_UUID *user, CONST void *data, SZ len, UB seal[OB_SEAL_LEN] )
{
	UB	key[OBU_SEAL_KEY];
	ER	er;

	if ( user == NULL || ( data == NULL && len != 0 ) || len < 0 || len > OB_SEAL_MAX || seal == NULL ) {
		return E_PAR;
	}
	er = seal_key(user, TRUE, FALSE, key);
	if ( er >= E_OK ) {
		knl_ob_hmac256(key, OBU_SEAL_KEY, (CONST UB *)data, len, seal);
	}
	knl_memset(key, 0, sizeof(key));
	return er;
}

EXPORT ER ob_seal( CONST void *data, SZ len, UB seal[OB_SEAL_LEN] )
{
	return knl_ob_seal_as(seal_user(), data, len, seal);
}

EXPORT ER ob_unseal( CONST void *data, SZ len, CONST UB seal[OB_SEAL_LEN] )
{
	return knl_ob_unseal_as(seal_user(), data, len, seal);
}

EXPORT ER knl_ob_unseal_as( CONST TS_UUID *user, CONST void *data, SZ len, CONST UB seal[OB_SEAL_LEN] )
{
	UB	key[OBU_SEAL_KEY], want[OB_SEAL_LEN];
	ER	er;

	if ( user == NULL || ( data == NULL && len != 0 ) || len < 0 || len > OB_SEAL_MAX || seal == NULL ) {
		return E_PAR;
	}
	/* a user who has never sealed has no key, and nothing of theirs matches */
	er = seal_key(user, FALSE, FALSE, key);
	if ( er == E_NOEXS ) {
		return E_OBJ;
	}
	if ( er >= E_OK ) {
		knl_ob_hmac256(key, OBU_SEAL_KEY, (CONST UB *)data, len, want);
		er = same_bytes(want, seal, OB_SEAL_LEN) ? E_OK : E_OBJ;
	}
	knl_memset(key, 0, sizeof(key));
	knl_memset(want, 0, sizeof(want));
	return er;
}

/* A user's key made anew (NULL: the calling user's): by the user, or an administrator */
EXPORT ER ob_seal_reset( CONST TS_UUID *user )
{
	CONST T_OBCRD	*me = knl_ob_crd_of(ts_get_pid());
	UB		key[OBU_SEAL_KEY];
	ER		er;

	if ( user == NULL ) {
		user = seal_user();
	} else if ( me != NULL && ts_uuid_cmp(&me->user, user) != 0 && !knl_ob_is_admin(me) ) {
		return E_OACV;
	}
	er = seal_key(user, TRUE, TRUE, key);
	knl_memset(key, 0, sizeof(key));
	return er;
}

/*
 * The seal key of 'from' kept as the key of 'to' as well, so that what
 * was sealed for the one opens for the other (the first user taking
 * over from 利用者, design 8.7.8). E_NOEXS when 'from' never sealed.
 */
EXPORT ER knl_ob_seal_move( CONST TS_UUID *from, CONST TS_UUID *to )
{
	UB	key[OBU_SEAL_KEY], got[OBU_SEAL_KEY];
	ER	er;

	if ( from == NULL || to == NULL ) {
		return E_PAR;
	}
	er = seal_key(from, FALSE, FALSE, key);
	if ( er >= E_OK ) {
		er = seal_key_put(to, TRUE, TRUE, key, got);
	}
	knl_memset(key, 0, sizeof(key));
	knl_memset(got, 0, sizeof(got));
	return er;
}

/* ---------------------------------------------------------------- the list of the accounts */

/*
 * The persons' accounts the system made are listed in the metadata of
 * 管理者, the system's own object, which nobody but the system and the
 * administrators opens and only the kernel writes this member of
 * (obname.c knl_only):
 *	"tessronos": { "accounts": [ UUID, ... ] }
 * The screen of the login, the screen that makes the first user and the
 * check of an administrator's name go by this list, not by anything a
 * person owns: a person's own object (USERS) is theirs, and nothing they
 * write is to make the machine look as though it had nobody, so that the
 * screen of the first user would come up for whoever is at it. A UUID
 * counts only while it is an account the system made (knl_ob_is_user):
 * one taken away is left out, and dropped from the list when the next
 * account is added. The list is read and written under the lock of
 * 管理者's metadata (seal_lock), which the seal keys are kept in too.
 */

/* The UUIDs of the array at a of j: how many, into *p_list (Kfree; NULL none), or E_NOMEM */
LOCAL INT acc_parse( CONST UB *j, INT len, INT a, TS_UUID **p_list )
{
	UB	us[TS_UUID_STRLEN + 1];
	INT	pos, e, n = 0, cnt = 0;
	TS_UUID	*t;

	*p_list = NULL;
	for ( pos = a; knl_oj_next(j, len, a, &pos) >= 0; ) cnt++;
	if ( cnt == 0 ) {
		return 0;
	}
	t = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)cnt);
	if ( t == NULL ) {
		return E_NOMEM;
	}
	for ( pos = a; n < cnt && ( e = knl_oj_next(j, len, a, &pos) ) >= 0; ) {
		if ( knl_oj_str(j, len, e, us, sizeof(us)) == TS_UUID_STRLEN
		  && ts_str_to_uuid((CONST char *)us, &t[n]) >= E_OK ) {
			n++;
		}
	}
	if ( n == 0 ) {
		Kfree(t);
		t = NULL;
	}
	*p_list = t;
	return n;
}

/* The list as it is kept: how many, into *p_list; E_NOEXS when 管理者 keeps none yet */
LOCAL INT acc_read( TS_UUID **p_list )
{
	UB	*j = NULL;
	INT	len, a, n;
	ER	er;

	*p_list = NULL;
	er = admin_ready();
	if ( er < E_OK ) {
		return ( er == E_NOEXS ) ? E_IO : er;	/* no 管理者 is not no list */
	}
	er = seal_lock();
	if ( er < E_OK ) {
		return er;
	}
	len = knl_ob_meta_all(&ob_user_admin, 0, &j, NULL);
	tk_unl_mtx(seal_mtx);
	if ( len < 0 ) {
		return len;
	}
	a = knl_oj_path(j, len, "tessronos", "accounts");
	n = ( a >= 0 && j[a] == '[' ) ? acc_parse(j, len, a, p_list) : E_NOEXS;
	knl_ob_wipe(j, (SZ)len);			/* the seal keys beside it */
	Kfree(j);
	return n;
}

EXPORT INT knl_ob_accounts( TS_UUID **p_list )
{
	TS_UUID	*t = NULL;
	INT	n, i, k = 0;

	if ( p_list == NULL ) {
		return E_PAR;
	}
	*p_list = NULL;
	n = acc_read(&t);
	if ( n < 0 ) {
		return n;
	}
	for ( i = 0; i < n; i++ ) {
		if ( knl_ob_is_user(&t[i], NULL) ) {
			t[k++] = t[i];
		}
	}
	if ( k == 0 && t != NULL ) {
		Kfree(t);
		t = NULL;
	}
	*p_list = t;
	return k;
}

/*
 * The list written: list (n of them) when there is none yet (seed), else
 * the one kept with add (NULL: none) put in and those whose objects are
 * gone left out
 */
LOCAL ER acc_write( CONST TS_UUID *list, INT n, CONST TS_UUID *add, BOOL seed )
{
	UB	*j = NULL, *t = NULL;
	TS_UUID	*have = NULL;
	INT	len, a, cnt, i, at, room;
	BOOL	dup = FALSE;
	ER	er;

	er = admin_ready();
	if ( er < E_OK ) {
		return er;
	}
	er = seal_lock();
	if ( er < E_OK ) {
		return er;
	}
	len = knl_ob_meta_all(&ob_user_admin, 0, &j, NULL);
	if ( len < 0 ) {
		er = (ER)len;
		goto out;
	}
	a = knl_oj_path(j, len, "tessronos", "accounts");
	if ( a >= 0 && j[a] == '[' ) {
		if ( seed ) {
			er = E_OK;		/* kept already: what is kept is what counts */
			goto out;
		}
		cnt = acc_parse(j, len, a, &have);
		if ( cnt < 0 ) {
			er = (ER)cnt;
			goto out;
		}
	} else {
		cnt = 0;
	}
	if ( seed ) {
		have = NULL;
	} else {
		list = have;
		n = cnt;
	}
	/* "[" and each UUID quoted with its comma, add's too, and "]" */
	room = ( n + 1 ) * ( TS_UUID_STRLEN + 3 ) + 3;
	t = (UB *)Kmalloc((SZ)room);
	if ( t == NULL ) {
		er = E_NOMEM;
		goto out;
	}
	at = knl_oj_put(t, 0, room, "[");
	for ( i = 0; i < n && at > 0; i++ ) {
		if ( !seed && knl_ob_mgr_of(&list[i]) == NULL ) {
			continue;		/* taken away */
		}
		if ( add != NULL && ts_uuid_cmp(&list[i], add) == 0 ) {
			dup = TRUE;
		}
		if ( at > 1 ) at = knl_oj_put(t, at, room, ",");
		at = knl_oj_put_uuid(t, at, room, &list[i]);
	}
	if ( add != NULL && !dup && at > 0 ) {
		if ( at > 1 ) at = knl_oj_put(t, at, room, ",");
		at = knl_oj_put_uuid(t, at, room, add);
	}
	if ( at > 0 ) at = knl_oj_put(t, at, room, "]");
	if ( at <= 0 ) {
		er = E_LIMIT;
		goto out;
	}
	{
		UB	*w = (UB *)Kmalloc((SZ)( len + at + 64 ) + 1);
		INT	wl;

		if ( w == NULL ) {
			er = E_NOMEM;
			goto out;
		}
		knl_memcpy(w, j, len);
		w[len] = 0;
		wl = knl_oj_set_path(w, len, len + at + 64, "tessronos", "accounts", t, at);
		er = ( wl > 0 ) ? knl_ob_meta_write(&ob_user_admin, w, wl) : E_LIMIT;
		knl_ob_wipe(w, (SZ)( len + at + 64 ));
		Kfree(w);
	}
	if ( er < E_OK ) {
		DLOG(OB, (UB *)"obuser: the list of the accounts not written (%d)\n", (INT)er);
		{
			/* told to whoever asked for the change, when it is a person; else to everyone */
			ID		pid = ts_get_pid();
			CONST TS_UUID	*who = ( pid > 0 ) ? &knl_ob_crd_of(pid)->user : NULL;

			if ( who != NULL && ( knl_ob_uuid_zero(who)
			  || ts_uuid_cmp(who, &knl_ob_crd_system.user) == 0 ) ) {
				who = NULL;
			}
			knl_sys_note(SN_ERROR, "user.list", who, NULL, "ユーザの一覧を保存できませんでした",
				     "ユーザの作成や変更が、ユーザの一覧に書き込まれていません。\n"
				     "次の起動後に、その変更が失われる恐れがあります。\n"
				     "システムのボリュームの空きを確認して、もう一度操作してください。");
		}
	}

    out:
	tk_unl_mtx(seal_mtx);
	if ( j != NULL ) {
		knl_ob_wipe(j, (SZ)( ( len > 0 ) ? len : 0 ));
		Kfree(j);
	}
	if ( t != NULL ) Kfree(t);
	if ( have != NULL ) Kfree(have);
	return er;
}

EXPORT ER knl_ob_accounts_seed( CONST TS_UUID *list, INT n )
{
	if ( n < 0 || ( n > 0 && list == NULL ) ) {
		return E_PAR;
	}
	if ( ts_get_pid() > 0 ) {
		return E_OACV;
	}
	return acc_write(list, n, NULL, TRUE);
}

/* An account the system has just made, put in the list */
LOCAL ER acc_add( CONST TS_UUID *user )
{
	return acc_write(NULL, 0, user, FALSE);
}

/* ---------------------------------------------------------------- the accounts changed by an administrator */

/*
 * Whether user has a session, logged in, locked or ending: taken to have
 * one when the sessions cannot be read, so that nothing is done to it
 */
LOCAL BOOL user_in_session( CONST TS_UUID *user )
{
	CONST T_OBCRD	*c;
	ID		*ids;
	INT		n, i;
	BOOL		in = FALSE;

	n = knl_ses_list(NULL, 0);
	if ( n <= 0 ) {
		return FALSE;
	}
	ids = (ID *)Kmalloc(sizeof(ID) * (SZ)n);
	if ( ids == NULL ) {
		return TRUE;
	}
	n = knl_ses_list(ids, n);
	for ( i = 0; i < n && !in; i++ ) {
		if ( ids[i] == OB_SES_SYSTEM ) continue;
		c = knl_ses_crd(ids[i]);
		in = (BOOL)( c != NULL && ts_uuid_cmp(&c->user, user) == 0 );
	}
	Kfree(ids);
	return in;
}

/* How many persons' accounts are of the administrators' group, 'but' left out: or an error */
LOCAL INT admins_but( CONST TS_UUID *but )
{
	TS_UUID	*users = NULL;
	INT	n, i, k = 0;
	BOOL	admin;

	n = knl_usres_users(&users);
	for ( i = 0; i < n; i++ ) {
		admin = FALSE;
		if ( ts_uuid_cmp(&users[i], but) != 0 && knl_ob_is_user(&users[i], &admin) && admin ) k++;
	}
	if ( users != NULL ) Kfree(users);
	return ( n < 0 ) ? n : k;
}

/*
 * A person's account made of the administrators' group, or taken out of
 * it (design 8.7.8): the groups its metadata keeps written again, the
 * ordinary users' always first. Only a task of the kernel changes it
 * (the desktop, for an administrator). E_LIMIT when it is the last
 * person of the administrators' group and is to be taken out. The
 * person's sessions keep the rights they logged in with; the next login
 * takes the new ones.
 */
EXPORT ER knl_ob_user_admin( CONST TS_UUID *user, BOOL admin )
{
	UB	q[2 * ( TS_UUID_STRLEN + 3 ) + 8], *j = NULL;
	INT	len, cap = 0, n, k;
	BOOL	was = FALSE;
	ER	er;

	if ( user == NULL ) {
		return E_PAR;
	}
	if ( ts_get_pid() > 0 ) {
		return E_OACV;
	}
	if ( !knl_ob_is_user(user, &was) ) {
		return E_PAR;
	}
	if ( was == admin ) {
		return E_OK;
	}
	if ( !admin ) {
		k = admins_but(user);
		if ( k < 0 ) return (ER)k;
		if ( k == 0 ) return E_LIMIT;
	}
	n = knl_oj_put(q, 0, sizeof(q), "[");
	n = knl_oj_put_uuid(q, n, sizeof(q), &ob_group_users);
	if ( admin ) {
		n = knl_oj_put(q, n, sizeof(q), ",");
		n = knl_oj_put_uuid(q, n, sizeof(q), &ob_group_admin);
	}
	n = knl_oj_put(q, n, sizeof(q), "]");
	if ( n <= 0 ) {
		return E_LIMIT;
	}
	len = knl_ob_meta_all(user, n + 64, &j, &cap);
	if ( len < 0 ) {
		return (ER)len;
	}
	len = user_set(j, len, cap, "groups", q, n);
	er = ( len > 0 ) ? knl_ob_meta_write(user, j, len) : E_LIMIT;
	knl_ob_wipe(j, (SZ)cap);		/* the hash of the password beside it */
	Kfree(j);
	if ( er >= E_OK ) knl_ob_passwd_kick();
	DLOG(OB, (UB *)"obuser: a user %s the administrators (%d)\n", admin ? "made one of" : "taken out of", (INT)er);
	return er;
}

/*
 * A person's account taken away (design 8.7.8): its user object deleted
 * and the list of the accounts written without it. Only a task of the
 * kernel takes one away (the desktop, for an administrator). E_BUSY
 * while the person has a session -- they are logged out first --,
 * E_LIMIT when it is the last person of the administrators' group,
 * E_PAR for none of the persons' accounts. What the person owns stays
 * as it is; knl_usres_drop deletes it when that is asked.
 */
EXPORT ER knl_ob_user_drop( CONST TS_UUID *user )
{
	BOOL	admin = FALSE;
	INT	k;
	ER	er;

	if ( user == NULL ) {
		return E_PAR;
	}
	if ( ts_get_pid() > 0 ) {
		return E_OACV;
	}
	if ( !knl_ob_is_user(user, &admin) ) {
		return E_PAR;
	}
	if ( user_in_session(user) ) {
		return E_BUSY;
	}
	if ( admin ) {
		k = admins_but(user);
		if ( k < 0 ) return (ER)k;
		if ( k == 0 ) return E_LIMIT;
	}
	account_drop(user);
	if ( knl_ob_mgr_of(user) != NULL ) {
		DLOG(OB, (UB *)"obuser: a user not taken away\n");
		return E_IO;
	}
	er = acc_write(NULL, 0, NULL, FALSE);		/* the list without it */
	knl_ob_passwd_kick();
	DLOG(OB, (UB *)"obuser: a user taken away (the list: %d)\n", (INT)er);
	return E_OK;
}
