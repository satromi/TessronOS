/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtpkg.c
 *	Applications installed from a package, updated and deleted
 *	(design 18.12)
 *
 *	A package (.tpk, made by tools/mktpk.py) holds the program object
 *	and the templates it brings, each as the files of the TADjs form
 *	({uuid}.json, {uuid}_N.xtad, {uuid}_N.bin, {uuid}.ico), and
 *	"package.json", which names the program, its id and its version.
 *	Taken in from outside (ファイル変換), a package is an object whose
 *	record 1 is the file; that object is what is installed.
 *
 *	Installing puts each object of the package on the system under its
 *	own UUID -- made when the system does not have it, and its metadata
 *	and records written anew when it does, the records past the last
 *	the package brings deleted -- and links the program from the program
 *	box. The program is reached through that link and what its record 0
 *	links to through it; the templates are named only in its metadata,
 *	so each object no link reaches is held once, which keeps it out of
 *	the 屑実身 and from being collected. A program the system already
 *	has by the same id is updated only by a newer version, unless the
 *	caller says to go ahead all the same (the person was asked); one that
 *	came under another UUID is taken out of the box and deleted. What the
 *	version it replaces brought and the new one does not (its templates
 *	and what its record 0 linked to) is deleted as well. A version is
 *	written R1.000: R, a number of any length, a point and three digits,
 *	and compares as the number times a thousand and the digits.
 *
 *	An object of the system is written over only when the package is
 *	the one that brought it: the program of the same id (or, taken out
 *	of the box, the program object of that id still there) and what
 *	that program brought (its templates, what its record 0 links to,
 *	its resources). Any other object the system has -- the kernel's own,
 *	the system box and what it links to, a person's account or what a
 *	person owns, a program the desktop carries in itself, something not
 *	a storage object -- refuses the install before the password is
 *	asked for, so that a package cannot take a UUID it never brought.
 *
 *	Deleting takes a program out of the box and gives up the holds on what
 *	it brought, so that what nothing refers to any more is a 屑実身:
 *	屑実身操作 deletes it for good or brings it back, and a link to the
 *	program brought back and dropped on the list registers it again. The
 *	programs the desktop carries in itself (builtin) are neither replaced
 *	nor deleted; every other one, the system's programs that run as
 *	processes among them, a package replaces and the person deletes.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/json.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/lockup.h>
#include <ts/time.h>
#include "desktop.h"
#include <ts/dlog.h>

#define PKG_HEAD	16
#define PKG_ENTRY	64
#define PKG_NAME	48
#define PKG_FORMAT	1

typedef struct {
	CONST UB	*name;		/* NUL filled to PKG_NAME */
	CONST UB	*data;
	UW		size;
	UW		rt;
} PKGENT;

LOCAL UW le32( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

LOCAL UH le16( CONST UB *p )
{
	return (UH)( p[0] | ( p[1] << 8 ) );
}

EXPORT D dt_ver_num( CONST UB *v )
{
	D	n = 0;
	INT	i = 1, k;

	if ( v == NULL || v[0] != 'R' || v[1] < '0' || v[1] > '9' ) {
		return -1;
	}
	for ( ; v[i] >= '0' && v[i] <= '9'; i++ ) {
		if ( n > 1000000000000LL ) return -1;
		n = n * 10 + ( v[i] - '0' );
	}
	if ( v[i] != '.' ) {
		return -1;
	}
	n *= 1000;
	for ( k = 0; k < 3; k++ ) {
		UB	c = v[i + 1 + k];

		if ( c < '0' || c > '9' ) return -1;
		n += ( c - '0' ) * ( k == 0 ? 100 : k == 1 ? 10 : 1 );
	}
	return ( v[i + 4] == 0 ) ? n : -1;
}

/* ---------------------------------------------------------------- reading a package */

/* The entries of a package, checked to lie within it: how many, or an error */
LOCAL INT pkg_entries( CONST UB *raw, SZ size, PKGENT *e, INT max )
{
	INT	n, i;

	if ( size < PKG_HEAD || raw[0] != 'T' || raw[1] != 'S' || raw[2] != 'P' || raw[3] != 'K'
	  || le16(raw + 4) != PKG_FORMAT ) {
		return E_OBJ;
	}
	n = le16(raw + 6);
	if ( n <= 0 || n > max || (SZ)PKG_HEAD + (SZ)n * PKG_ENTRY > size ) {
		return E_OBJ;
	}
	for ( i = 0; i < n; i++ ) {
		CONST UB	*d = raw + PKG_HEAD + i * PKG_ENTRY;
		UW		off = le32(d + PKG_NAME), sz = le32(d + PKG_NAME + 4);

		if ( d[PKG_NAME - 1] != 0 || (SZ)off > size || (SZ)sz > size - (SZ)off ) {
			return E_OBJ;
		}
		e[i].name = d;
		e[i].data = raw + off;
		e[i].size = sz;
		e[i].rt = le32(d + PKG_NAME + 8);
	}
	return n;
}

LOCAL BOOL name_is( CONST UB *name, CONST char *s )
{
	INT	i;

	for ( i = 0; s[i] != 0; i++ ) {
		if ( name[i] != (UB)s[i] ) return FALSE;
	}
	return (BOOL)( name[i] == 0 );
}

/*
 * What an entry's name says: the object (its UUID) and which of its
 * files it is -- the metadata (-1), the icon (-2), or record N.
 */
#define F_META	(-1)
#define F_ICON	(-2)
LOCAL BOOL entry_of( CONST UB *name, TS_UUID *u, INT *p_what )
{
	char	us[TS_UUID_STRLEN + 1];
	CONST UB *t = name + TS_UUID_STRLEN;
	INT	i, n = 0;

	for ( i = 0; i < TS_UUID_STRLEN; i++ ) {
		if ( name[i] == 0 ) return FALSE;
		us[i] = (char)name[i];
	}
	us[i] = 0;
	if ( ts_str_to_uuid(us, u) < E_OK ) {
		return FALSE;
	}
	if ( name_is(t, ".json") ) {
		*p_what = F_META;
		return TRUE;
	}
	if ( name_is(t, ".ico") ) {
		*p_what = F_ICON;
		return TRUE;
	}
	if ( t[0] != '_' || t[1] < '0' || t[1] > '9' ) {
		return FALSE;
	}
	for ( t++; *t >= '0' && *t <= '9'; t++ ) {
		n = n * 10 + ( *t - '0' );
		if ( n > 255 ) return FALSE;
	}
	if ( !name_is(t, ".xtad") && !name_is(t, ".bin") ) {
		return FALSE;
	}
	*p_what = n;
	return TRUE;
}

/* ---------------------------------------------------------------- one object put on */

/*
 * The records of an object the package wrote over that the package does
 * not bring: those past the last it brings, deleted from the last down
 * so that the numbers below stay as they are.
 */
LOCAL void drop_past( CONST TS_UUID *u, INT last );

LOCAL void drop_records( CONST TS_UUID *u, CONST PKGENT *e, INT n )
{
	TS_UUID	fu;
	INT	i, what, last = -1;

	for ( i = 0; i < n; i++ ) {
		if ( entry_of(e[i].name, &fu, &what) && what > last && ts_uuid_cmp(&fu, u) == 0 ) {
			last = what;
		}
	}
	drop_past(u, last);
}

/* The records of an object past last deleted, from the last down */
LOCAL void drop_past( CONST TS_UUID *u, INT last )
{
	T_OBREC	*rec;
	INT	nr, i;
	ID	key;

	/* every record the object has, however many */
	nr = om_obj_records_all(u, &rec);
	if ( nr < 0 ) {
		return;
	}
	key = 0;
	for ( i = nr - 1; i >= 0; i-- ) {
		if ( rec[i].recno <= last ) {
			continue;
		}
		if ( key <= 0 ) {
			key = ob_opn_obj(u, OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);	/* records taken out together */
			if ( key <= 0 ) {
				break;
			}
		}
		if ( ob_del_rec(key, rec[i].recno) >= E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: record %d the new version does not have, deleted\n",
				  rec[i].recno);
		}
	}
	if ( key > 0 ) {
		ob_cls_obj(key);
	}
	Kfree(rec);
}

LOCAL ER put_object( CONST TS_UUID *u, CONST PKGENT *e, INT n, CONST T_OBPRT *prt )
{
	CONST PKGENT	*meta = NULL, *icon = NULL;
	TS_UUID		fu, got;
	T_OBREF		r;
	T_OBCRE		c;
	INT		i, what;
	ER		er = E_OK;

	for ( i = 0; i < n; i++ ) {
		if ( entry_of(e[i].name, &fu, &what) && ts_uuid_cmp(&fu, u) == 0 ) {
			if ( what == F_META ) meta = &e[i];
			if ( what == F_ICON ) icon = &e[i];
		}
	}
	if ( meta == NULL ) {
		return E_OBJ;
	}
	if ( ob_ref_obj(u, &r) >= E_OK ) {
		/* one the system has: its metadata and records made the package's */
		er = om_obj_meta_put(u, meta->data, (SZ)meta->size);
		if ( er >= E_OK && icon != NULL ) {
			er = om_obj_icon_put(u, icon->data, (SZ)icon->size);
		}
	} else {
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_STORAGE;
		c.sub = OB_S_FILE;
		c.json = meta->data;
		c.jsonsz = (SZ)meta->size;
		c.prt = prt;
		c.uuid = *u;
		c.icon = ( icon != NULL ) ? icon->data : NULL;
		c.iconsz = ( icon != NULL ) ? (SZ)icon->size : 0;
		er = ob_cre_obj(&c, &got);
	}
	for ( i = 0; er >= E_OK && i < n; i++ ) {
		if ( entry_of(e[i].name, &fu, &what) && what >= 0 && ts_uuid_cmp(&fu, u) == 0 ) {
			er = om_obj_record_put(u, what, e[i].rt, 0, e[i].data, (SZ)e[i].size);
		}
	}
	if ( er >= E_OK ) {
		drop_records(u, e, n);
	}
	return er;
}

/* An object deleted, what kept it from deletion (削除不可) taken off first */
LOCAL ER del_object( CONST TS_UUID *u )
{
	T_OBPRT	*prt = knl_ob_prt_get(u);

	if ( prt != NULL && ( prt->attr & ( OB_A_PERM | OB_A_RONLY ) ) ) {
		prt->attr &= ~( OB_A_PERM | OB_A_RONLY );
		(void)ob_set_prt(u, prt);
	}
	if ( prt != NULL ) Kfree(prt);
	return ob_del_obj(u);
}

/* ---------------------------------------------------------------- installing */

/*
 * What a program brought beside itself, every one: its templates (the
 * metadata's base) and what its record 0 links to, in a table of their
 * own (*p_out, Kfree it). Answers how many.
 */
LOCAL INT brought( CONST TS_UUID *prog, CONST DTPROG *p, TS_UUID **p_out )
{
	UB	*rec;
	SZ	size = 0;
	INT	n = 0, i, nb = ( p != NULL ) ? p->nbase : 0, nl;
	TS_UUID	*out;

	rec = om_obj_record(prog, 0, &size);
	nl = ( rec != NULL ) ? om_store_links(rec, size, NULL, 0) : 0;
	out = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( nb + nl + 1 ));
	*p_out = out;
	if ( out == NULL ) {
		if ( rec != NULL ) Kfree(rec);
		return 0;
	}
	for ( i = 0; i < nb; i++ ) {
		out[n++] = p->base[i];
	}
	if ( rec != NULL ) {
		n += om_store_links(rec, size, out + n, nl);
		Kfree(rec);
	}
	return n;
}

/* The files a package holds, as its head says, or an error */
LOCAL INT pkg_count( CONST UB *raw, SZ size )
{
	if ( size < PKG_HEAD || raw[0] != 'T' || raw[1] != 'S' || raw[2] != 'P' || raw[3] != 'K'
	  || le16(raw + 4) != PKG_FORMAT ) {
		return E_OBJ;
	}
	return le16(raw + 6);
}

LOCAL BOOL among( CONST TS_UUID *u, CONST TS_UUID *set, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( ts_uuid_cmp(u, &set[i]) == 0 ) {
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL INT prog_res( CONST TS_UUID *prog, TS_UUID **p_out );

/* The objects the kernel makes under UUIDs of its own, and the accounts it has */
LOCAL BOOL kernel_fixed( CONST TS_UUID *u )
{
	static CONST TS_UUID	*CONST fixed[] = {
		&ob_user_system, &ob_group_admin, &ob_uuid_clock, &ob_uuid_devlist, &ob_uuid_system,
		&ob_uuid_devbox, &ob_uuid_domain, &ob_uuid_random, &ob_uuid_input, &ob_uuid_display,
		&ob_uuid_proc, &ob_user_person, &ob_group_users, &ob_user_admin
	};
	INT	i;

	for ( i = 0; i < (INT)( sizeof(fixed) / sizeof(fixed[0]) ); i++ ) {
		if ( ts_uuid_cmp(u, fixed[i]) == 0 ) return TRUE;
	}
	return knl_ob_is_user(u, NULL);
}

/* The system box and what its record 0 links to: what the system is made of */
LOCAL BOOL system_part( CONST TS_UUID *u )
{
	TS_UUID	box, *ln;
	UB	*rec;
	SZ	size = 0;
	INT	n;
	BOOL	in;

	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK ) {
		return TRUE;
	}
	if ( ts_uuid_cmp(u, &box) == 0 ) {
		return TRUE;
	}
	rec = om_obj_record(&box, 0, &size);
	if ( rec == NULL ) {
		return FALSE;
	}
	n = om_store_links(rec, size, NULL, 0);
	ln = ( n > 0 ) ? (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n) : NULL;
	n = ( ln != NULL ) ? om_store_links(rec, size, ln, n) : 0;
	in = among(u, ln, n);
	if ( ln != NULL ) Kfree(ln);
	Kfree(rec);
	return in;
}

/* The set *p_set of n UUIDs with na more: how many now */
LOCAL INT ours_add( TS_UUID **p_set, INT n, CONST TS_UUID *add, INT na )
{
	TS_UUID	*set;

	if ( na <= 0 ) {
		return n;
	}
	set = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( n + na ));
	if ( set == NULL ) {
		return n;		/* fewer allowed: the install is refused, not let through */
	}
	if ( n > 0 ) knl_memcpy(set, *p_set, sizeof(TS_UUID) * (SZ)n);
	knl_memcpy(set + n, add, sizeof(TS_UUID) * (SZ)na);
	if ( *p_set != NULL ) Kfree(*p_set);
	*p_set = set;
	return n + na;
}

/*
 * The objects an earlier install of the program id brought, in a table
 * of their own (*p_set, Kfree it): the program, its templates, what its
 * record 0 links to and its resources. Answers how many.
 */
LOCAL INT ours( CONST UB *id, CONST DTPROG *have, CONST TS_UUID *prog, TS_UUID **p_set )
{
	DTPROG		*q = NULL;
	CONST DTPROG	*p = have;
	TS_UUID		u, *more;
	T_OBREF		r;
	INT		n = 0, nm;

	*p_set = NULL;
	if ( p == NULL ) {
		/* taken out of the box: the program object of that id, still there, is the earlier one */
		if ( ob_ref_obj(prog, &r) < E_OK ) {
			return 0;
		}
		q = (DTPROG *)Kcalloc(1, sizeof(DTPROG));
		if ( q == NULL ) {
			return 0;
		}
		if ( !dt_prog_read(prog, q) || q->id == NULL || knl_strcmp((CONST char *)q->id, (CONST char *)id) != 0 ) {
			dt_prog_clear(q);
			Kfree(q);
			return 0;
		}
		p = q;
	}
	u = ( have != NULL ) ? have->uuid : *prog;
	n = ours_add(p_set, n, &u, 1);
	nm = brought(&u, p, &more);
	n = ours_add(p_set, n, more, nm);
	if ( more != NULL ) Kfree(more);
	nm = prog_res(&u, &more);
	n = ours_add(p_set, n, more, nm);
	if ( more != NULL ) Kfree(more);
	if ( q != NULL ) {
		dt_prog_clear(q);
		Kfree(q);
	}
	return n;
}

/*
 * Whether every object of the package may be put on: one the system has
 * only when an earlier install of the same id brought it, and never one
 * of the kernel's, of the system box, a person's, the desktop's own
 * program, or not a storage object. E_ILUSE, the UUID told on the
 * console, when not.
 */
LOCAL ER may_put( CONST UB *id, CONST DTPROG *have, CONST TS_UUID *obj, INT nobj )
{
	TS_UUID		*set;
	CONST DTPROG	*bp;
	T_OBREF		r;
	T_OBPRT		*prt;
	char		us[TS_UUID_STRLEN + 1];
	INT		nset, k;
	CONST char	*why = NULL;

	nset = ours(id, have, &obj[0], &set);
	for ( k = 0; why == NULL && k < nobj; k++ ) {
		bp = dt_prog_of(&obj[k]);
		if ( kernel_fixed(&obj[k]) ) {
			why = "the kernel's own or an account";
		} else if ( system_part(&obj[k]) ) {
			why = "a part of the system";
		} else if ( bp != NULL && bp->builtin ) {
			why = "a program the desktop carries in itself";
		} else if ( ob_ref_obj(&obj[k], &r) >= E_OK ) {
			if ( !among(&obj[k], set, nset) ) {
				why = "an object this package did not bring";
			} else if ( r.type != OB_T_STORAGE ) {
				why = "not a storage object";
			} else if ( ( prt = knl_ob_prt_get(&obj[k]) ) != NULL ) {
				if ( knl_ob_is_user(&prt->owner, NULL) ) why = "a person's";
				Kfree(prt);
			}
		}
	}
	if ( set != NULL ) Kfree(set);
	if ( why == NULL ) {
		return E_OK;
	}
	(void)ts_uuid_to_str(&obj[k - 1], us, sizeof(us));
	DLOG(APP, (UB *)"TessronOS desktop: %s: not installed: %s is %s\n", id, us, why);
	return E_ILUSE;
}

/*
 * Only an administrator adds a program. The password is asked for once the
 * version is known to go ahead, so that an install refused as not newer and
 * asked again with force asks only once.
 */
EXPORT ER dt_pkg_admin( ID pid, CONST TS_UUID *win )
{
	if ( knl_ob_pid_admin(pid) ) {
		return E_OK;
	}
	return dt_admin_ask(pid, (CONST UB *)"プログラムの追加", win);
}

LOCAL ER prog_adopt( CONST TS_UUID *u, CONST DTPROG *q, BOOL force, ID pid, CONST TS_UUID *win,
		     TS_UUID *p_prog, UINT *p_how );
LOCAL ER tree_begin( CONST TS_UUID *pkg, BOOL force, ID pid, CONST TS_UUID *win,
		     TS_UUID *p_prog, UINT *p_how, INT *p_left, BOOL *p_tree );
LOCAL ER pkg_install( CONST TS_UUID *pkg, BOOL force, ID pid, CONST TS_UUID *win,
		      TS_UUID *p_prog, UINT *p_how, INT *p_left );

/*
 * The install of a package, all of it: a package of a tree's steps done
 * one after another in the caller's task
 */
EXPORT ER dt_pkg_install( CONST TS_UUID *pkg, BOOL force, ID pid, CONST TS_UUID *win,
			  TS_UUID *p_prog, UINT *p_how )
{
	INT	left = 0, done = 0, total = 0;
	ER	er = pkg_install(pkg, force, pid, win, p_prog, p_how, &left);

	while ( er >= E_OK && left > 0 ) {
		er = dt_pkg_step(pid, &done, &total);
		left = total - done;
	}
	return er;
}

/*
 * The install begun: an application's package, or a program object, is
 * installed whole (*p_left 0); a package of a tree is checked, the
 * administrator asked, and its top made ready, and *p_left steps are
 * left for dt_pkg_step to do
 */
EXPORT ER dt_pkg_install_begin( CONST TS_UUID *pkg, BOOL force, ID pid, CONST TS_UUID *win,
				TS_UUID *p_prog, UINT *p_how, INT *p_left )
{
	return pkg_install(pkg, force, pid, win, p_prog, p_how, p_left);
}

LOCAL ER pkg_install( CONST TS_UUID *pkg, BOOL force, ID pid, CONST TS_UUID *win,
		      TS_UUID *p_prog, UINT *p_how, INT *p_left )
{
	PKGENT		*e = NULL;
	UB		*raw, *id = NULL, ver[DT_VER_MAX], us[TS_UUID_STRLEN + 1];
	SZ		size = 0;
	INT		n, i, k, nobj = 0, room;
	TS_UUID		prog, *obj = NULL, box;
	T_JSON		root, list, it;
	T_OBPRT		prt;
	CONST DTPROG	*have;
	TS_UUID		old, *was = NULL;
	T_OBREF		wref;
	INT		nwas = 0, nwbase = 0;
	BOOL		had = FALSE, moved = FALSE;
	ER		er;

	*p_left = 0;
	if ( pkg == NULL ) {
		return E_PAR;
	}
	{
		/* a program object itself, as 屑実身操作 brought it back */
		DTPROG	*q = (DTPROG *)Kcalloc(1, sizeof(DTPROG));

		if ( q == NULL ) {
			return E_NOMEM;
		}
		if ( dt_prog_read(pkg, q) ) {
			er = prog_adopt(pkg, q, force, pid, win, p_prog, p_how);
			dt_prog_clear(q);
			Kfree(q);
			return er;
		}
		dt_prog_clear(q);
		Kfree(q);
	}
	{
		/* a package of a tree of files: read entry by entry, never whole */
		BOOL	tree = FALSE;

		er = tree_begin(pkg, force, pid, win, p_prog, p_how, p_left, &tree);
		if ( tree ) {
			return er;
		}
	}
	raw = om_obj_record(pkg, 1, &size);
	if ( raw == NULL ) {
		/* no file of its own: the directory of a TADjs plugin, as ファイル変換 made it */
		return dt_plugin_install(pkg, force, pid, win, p_prog, p_how);
	}
	/* every file the package holds, as many as its head says (16 bits of them) */
	n = pkg_count(raw, size);
	e = ( n > 0 ) ? (PKGENT *)Kmalloc(sizeof(PKGENT) * (SZ)n) : NULL;
	n = ( e != NULL ) ? pkg_entries(raw, size, e, n) : ( n > 0 ) ? E_NOMEM : E_OBJ;
	er = ( n > 0 ) ? E_OBJ : (ER)n;

	/* package.json: the program, its id and version, and the objects */
	for ( i = 0; n > 0 && i < n; i++ ) {
		if ( !name_is(e[i].name, "package.json") ) continue;
		if ( js_parse(e[i].data, (INT)e[i].size, &root) < E_OK
		  || ( id = dt_js_dup(&root, "id") ) == NULL || id[0] == 0
		  || js_get_str(&root, "version", ver, sizeof(ver)) <= 0 || dt_ver_num(ver) < 0
		  || js_get_str(&root, "program", us, sizeof(us)) != TS_UUID_STRLEN
		  || ts_str_to_uuid((CONST char *)us, &prog) < E_OK ) {
			break;
		}
		/* the program and every object it brings */
		room = 1;
		if ( js_get(&root, "objects", &list) >= E_OK ) {
			for ( it.s = NULL; js_next(&list, &it); ) room++;
		}
		obj = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
		if ( obj == NULL ) {
			er = E_NOMEM;
			break;
		}
		obj[nobj++] = prog;
		if ( js_get(&root, "objects", &list) >= E_OK ) {
			for ( it.s = NULL; nobj < room && js_next(&list, &it); ) {
				TS_UUID	u;

				if ( js_str(&it, us, sizeof(us)) != TS_UUID_STRLEN
				  || ts_str_to_uuid((CONST char *)us, &u) < E_OK ) continue;
				for ( k = 0; k < nobj && ts_uuid_cmp(&obj[k], &u) != 0; k++ ) ;
				if ( k == nobj ) obj[nobj++] = u;
			}
		}
		er = E_OK;
		break;
	}
	if ( er < E_OK ) {
		goto done;
	}

	/* the same program: only a newer version, unless asked to all the same */
	have = dt_prog_find(id);
	if ( have != NULL ) {
		had = TRUE;
		old = have->uuid;
		if ( have->builtin ) {
			er = E_PAR;		/* the desktop's own is not replaced */
			goto done;
		}
		if ( !force && dt_ver_num(ver) <= dt_ver_num(have->version) ) {
			er = E_LIMIT;
			goto done;
		}
		moved = (BOOL)( ts_uuid_cmp(&old, &prog) != 0 );
		nwas = brought(&old, have, &was);
		nwbase = have->nbase;
	}
	er = may_put(id, have, obj, nobj);
	if ( er < E_OK ) {
		goto done;
	}
	er = dt_pkg_admin(pid, win);
	if ( er < E_OK ) {
		goto done;
	}

	dt_sys_prt(&prt);
	prt.attr = 0;				/* what is installed can be deleted */
	for ( k = 0; er >= E_OK && k < nobj; k++ ) {
		er = put_object(&obj[k], e, n, &prt);
	}
	if ( er >= E_OK && ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) >= E_OK ) {
		if ( moved ) {
			(void)om_obj_link_del(&box, &old);
		}
		if ( !had || moved ) {
			er = om_obj_link_add(&box, &prog);
		}
	}
	/* what nothing links to, held, so that it is not taken for a 屑実身 */
	for ( k = 1; er >= E_OK && k < nobj; k++ ) {
		if ( om_store_refs(&obj[k]) == 0 ) {
			(void)ob_lnk_obj(&obj[k]);
		}
	}
	/*
	 * What the version replaced brought and this one does not: a template
	 * of its own that only the hold it was given keeps, or something its
	 * record 0 linked to that nothing links to any more. Something shared
	 * (a menu other programs link to too) stays.
	 */
	if ( er >= E_OK && had ) {
		for ( k = 0; k < nwas; k++ ) {
			if ( among(&was[k], obj, nobj) || ob_ref_obj(&was[k], &wref) < E_OK ) {
				continue;
			}
			if ( om_store_refs(&was[k]) <= ( ( k < nwbase ) ? 1 : 0 ) ) {
				if ( k < nwbase ) (void)ob_unl_obj(&was[k]);	/* the hold */
				(void)del_object(&was[k]);
			}
		}
		if ( moved ) {
			(void)del_object(&old);
		}
	}
	if ( er >= E_OK && had && dt_base_box(&box) ) {
		/* the templates of the version replaced that this one does not bring */
		for ( k = 0; k < nwbase && k < nwas; k++ ) {
			if ( !among(&was[k], obj, nobj) ) {
				(void)om_obj_link_del(&box, &was[k]);
			}
		}
	}
	dt_prog_reread();
	if ( er >= E_OK ) {
		dt_base_box_put(&prog, TRUE);	/* after the holds: the templates are not kept by these links */
		if ( p_prog != NULL ) *p_prog = prog;
		if ( p_how != NULL ) *p_how = had ? DT_PKG_UPDATED : DT_PKG_NEW;
		DLOG(APP, (UB *)"TessronOS desktop: %s %s %s\n", id, ver, had ? "updated" : "installed");
	}
done:
	if ( id != NULL ) Kfree(id);
	if ( e != NULL ) Kfree(e);
	if ( obj != NULL ) Kfree(obj);
	if ( was != NULL ) Kfree(was);
	Kfree(raw);
	return er;
}

/* ---------------------------------------------------------------- a package of a tree of files */

/*
 * A package of a tree ("kind": "tree", tools/mktpk.py --tree): files
 * that are not of the system's form -- a toolchain of the Linux programs
 * -- made into the objects the file layer makes of files (objfs): a box
 * of links for each directory, an object of the file's form for each
 * file and each symbolic link. Its top, a box, is linked from "/", so
 * that the programs reach it by a path. The package is read entry by
 * entry through a key, not whole: it is as large as the tree.
 *
 * The objects are named by UUIDs the package makes from its id and the
 * paths, so that an update writes over the same ones. package.json is
 * kept as record TREE_MAN_REC of the top: the next install of the same
 * id is let write over only the objects it lists, and deletes those it
 * lists and the new one does not. The top is made, or given the new
 * package.json as record TREE_RUN_REC, before anything else is put on,
 * so that an install stopped half way (the power cut) can be done again:
 * what either record lists is the package's to write over. An install
 * of the same version or an older one goes on only when asked to all
 * the same (force). Each
 * object's permission bits, carried in the subtype of its metadata's
 * entry, are made its protection's mode, owned by the system.
 *
 * The install is done in steps (dt_pkg_step), an object a step, so that
 * the desktop answers other requests between them while システム環境設定
 * shows how far it has come. 削除 of a tree on the バージョン sheet
 * deletes, in steps as well, the objects its package.json lists and
 * nothing else links to, and takes its top out of "/".
 */
#define TREE_CHUNK	( 4 * 1024 * 1024 )	/* bytes of a record read from the package and written at once */
#define TREE_MAN_REC	1			/* the top's record that keeps package.json */
#define TREE_RUN_REC	2			/* package.json of an install under way */

#if defined(_X64_)
#define TREE_ARCH	"x86_64"
#else
#define TREE_ARCH	"aarch64"
#endif

typedef struct {
	UB	name[PKG_NAME];
	UW	off, size, rt, sub;
} TENT;

/* size bytes of the package's record 1 from off, all of them */
LOCAL ER tree_read( ID key, D off, void *buf, SZ size )
{
	SZ	got = 0, asz;
	ER	er;

	knl_wdog_alive();		/* the desktop's loop is away, working: not stuck */
	while ( got < size ) {
		asz = 0;
		er = ob_rea_rec(key, 1, off + (D)got, (UB *)buf + got, size - got, &asz);
		if ( er < E_OK ) return er;
		if ( asz <= 0 ) return E_OBJ;		/* the file is shorter than its table says */
		got += asz;
	}
	return E_OK;
}

/* An entry's bytes, whole, with a nought after them (Kfree them); NULL when they cannot be had */
LOCAL UB *tree_bytes( ID key, CONST TENT *t )
{
	UB	*b = (UB *)Kmalloc((SZ)t->size + 1);

	if ( b == NULL ) return NULL;
	if ( tree_read(key, (D)t->off, b, (SZ)t->size) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	b[t->size] = 0;
	return b;
}

/* A version of a tree: numbers parted by points and hyphens ("15.2.0-1") */
LOCAL BOOL tree_ver_ok( CONST UB *v )
{
	INT	i;

	if ( v[0] < '0' || v[0] > '9' ) return FALSE;
	for ( i = 0; v[i] != 0; i++ ) {
		if ( ( v[i] < '0' || v[i] > '9' ) && v[i] != '.' && v[i] != '-' ) return FALSE;
		if ( ( v[i] == '.' || v[i] == '-' ) && ( v[i + 1] < '0' || v[i + 1] > '9' ) ) return FALSE;
	}
	return TRUE;
}

/* Two versions compared number by number, one that ends first the older: <0, 0, >0 */
LOCAL INT tree_vercmp( CONST UB *a, CONST UB *b )
{
	for ( ;; ) {
		D	x = 0, y = 0;

		for ( ; *a >= '0' && *a <= '9'; a++ ) {
			if ( x < 100000000000000LL ) x = x * 10 + ( *a - '0' );
		}
		for ( ; *b >= '0' && *b <= '9'; b++ ) {
			if ( y < 100000000000000LL ) y = y * 10 + ( *b - '0' );
		}
		if ( x != y ) return ( x < y ) ? -1 : 1;
		if ( *a == 0 || *b == 0 ) return ( *a == *b ) ? 0 : ( *a == 0 ) ? -1 : 1;
		a++;
		b++;
	}
}

/* Where u is in set, -1 when it is not */
LOCAL INT index_of( CONST TS_UUID *u, CONST TS_UUID *set, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( ts_uuid_cmp(u, &set[i]) == 0 ) return i;
	}
	return -1;
}

/*
 * What a package.json says of a tree: its id (Kfree it), version, top and
 * objects (*p_obj, Kfree it), as many as it answers; E_OBJ when it is not
 * one.
 */
LOCAL INT tree_man( CONST UB *man, SZ size, UB **p_id, UB *ver, TS_UUID *top, TS_UUID **p_obj )
{
	T_JSON	root, list, it;
	UB	s[48], us[TS_UUID_STRLEN + 1];
	INT	room = 0, n = 0;
	TS_UUID	*obj;

	*p_id = NULL;
	*p_obj = NULL;
	if ( man == NULL || js_parse(man, (INT)size, &root) < E_OK
	  || js_get_str(&root, "kind", s, sizeof(s)) <= 0 || !name_is(s, "tree")
	  || ( *p_id = dt_js_dup(&root, "id") ) == NULL || (*p_id)[0] == 0
	  || js_get_str(&root, "version", ver, DT_VER_MAX) <= 0 || !tree_ver_ok(ver)
	  || js_get_str(&root, "top", us, sizeof(us)) != TS_UUID_STRLEN
	  || ts_str_to_uuid((CONST char *)us, top) < E_OK
	  || js_get(&root, "objects", &list) < E_OK ) {
		return E_OBJ;
	}
	for ( it.s = NULL; js_next(&list, &it); ) room++;
	obj = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( room + 1 ));
	if ( obj == NULL ) {
		return E_NOMEM;
	}
	for ( it.s = NULL; n < room && js_next(&list, &it); ) {
		if ( js_str(&it, us, sizeof(us)) != TS_UUID_STRLEN
		  || ts_str_to_uuid((CONST char *)us, &obj[n]) < E_OK ) {
			Kfree(obj);
			return E_OBJ;
		}
		n++;
	}
	*p_obj = obj;
	return n;
}

/* What the system box links to, in a table of its own (*p_set, Kfree it): how many */
LOCAL INT system_links( TS_UUID **p_set )
{
	TS_UUID	box;
	UB	*rec;
	SZ	size = 0;
	INT	n;

	*p_set = NULL;
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK ) {
		return 0;
	}
	rec = om_obj_record(&box, 0, &size);
	if ( rec == NULL ) {
		return 0;
	}
	n = om_store_links(rec, size, NULL, 0);
	*p_set = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( n + 1 ));
	n = ( *p_set != NULL ) ? om_store_links(rec, size, *p_set, n) : 0;
	Kfree(rec);
	return n;
}

/*
 * Whether every object of the tree may be put on: one the system has
 * only when the earlier install of the same id brought it (was), and
 * never one of the kernel's, the system box or what it links to, a
 * program, a person's, or not a storage object. E_ILUSE when not.
 */
LOCAL ER tree_may_put( CONST UB *id, CONST TS_UUID *obj, INT nobj, CONST TS_UUID *was, INT nwas )
{
	TS_UUID		*sys, sbox;
	T_OBREF		r;
	T_OBPRT		*prt;
	char		us[TS_UUID_STRLEN + 1];
	INT		nsys, k;
	CONST char	*why = NULL;

	nsys = system_links(&sys);
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &sbox) < E_OK ) {
		why = "not to be checked";
	}
	for ( k = 0; why == NULL && k < nobj; k++ ) {
		if ( kernel_fixed(&obj[k]) ) {
			why = "the kernel's own or an account";
		} else if ( ts_uuid_cmp(&obj[k], &sbox) == 0 || among(&obj[k], sys, nsys) ) {
			why = "a part of the system";
		} else if ( dt_prog_of(&obj[k]) != NULL ) {
			why = "a program";
		} else if ( ob_ref_obj(&obj[k], &r) >= E_OK ) {
			if ( !among(&obj[k], was, nwas) ) {
				why = "an object this package did not bring";
			} else if ( r.type != OB_T_STORAGE ) {
				why = "not a storage object";
			} else if ( ( prt = knl_ob_prt_get(&obj[k]) ) != NULL ) {
				if ( knl_ob_is_user(&prt->owner, NULL) ) why = "a person's";
				Kfree(prt);
			}
		}
	}
	if ( sys != NULL ) Kfree(sys);
	if ( why == NULL ) {
		return E_OK;
	}
	(void)ts_uuid_to_str(&obj[( k > 0 ) ? k - 1 : 0], us, sizeof(us));
	DLOG(APP, (UB *)"TessronOS desktop: %s: not installed: %s is %s\n", id, us, why);
	return E_ILUSE;
}

/*
 * Bytes of a record of the package, t, from at, written to record recno of
 * u through buf: TREE_CHUNK of them at most, *p_n. The first chunk
 * replaces the record, the rest are written after it as a file taken in is.
 */
LOCAL ER tree_chunk( ID key, CONST TS_UUID *u, INT recno, CONST TENT *t, SZ at, UB *buf, SZ *p_n )
{
	SZ	n = ( (SZ)t->size - at < TREE_CHUNK ) ? (SZ)t->size - at : TREE_CHUNK, asz = 0;
	ID	w;
	ER	er;

	*p_n = n;
	er = tree_read(key, (D)t->off + (D)at, buf, n);
	if ( er < E_OK || at == 0 ) {
		return ( er < E_OK ) ? er : om_obj_record_put(u, recno, t->rt, 0, buf, n);
	}
	w = ob_opn_obj(u, OB_OP_WRITE | OB_OP_RECORD | OB_O_WEXCL);
	if ( w <= 0 ) {
		return ( w < 0 ) ? (ER)w : E_SYS;
	}
	er = ob_wri_rec(w, recno, (D)at, buf, n, &asz);
	ob_cls_obj(w);
	return er;
}

/* Whether metadata names the text editor among its programs: a file of text, given its icon */
LOCAL BOOL tree_text( CONST UB *meta, SZ size )
{
	T_JSON	root, apps, ed;

	return (BOOL)( js_parse(meta, (INT)size, &root) >= E_OK && js_get(&root, "applist", &apps) >= E_OK
		    && js_get(&apps, "basic-text-editor", &ed) >= E_OK );
}

/*
 * One object of the tree put on from its entries t (n of them): made, or
 * its metadata, icon and mode made the package's when the system has it.
 * A new object of text without an icon of its own is given the text
 * editor's (tico), as a file taken in is. *p_last is the last record the
 * package brings (keep at least): those past it are deleted once its
 * records are written (tj_install_step).
 */
LOCAL ER tree_head( ID key, CONST TS_UUID *u, CONST TENT *t, INT n, INT keep, CONST UB *tico, SZ tisz,
		    INT *p_last )
{
	CONST TENT	*meta = NULL, *icon = NULL;
	UB		*mb = NULL, *ib = NULL;
	T_OBREF		r;
	T_OBCRE		c;
	T_OBPRT		prt, *op;
	TS_UUID		fu, got;
	INT		i, what, last = keep;
	ER		er = E_OK;

	for ( i = 0; i < n; i++ ) {
		if ( !entry_of(t[i].name, &fu, &what) ) continue;
		if ( what == F_META ) meta = &t[i];
		if ( what == F_ICON ) icon = &t[i];
		if ( what > last ) last = what;
	}
	*p_last = last;
	if ( meta == NULL ) {
		return E_OBJ;
	}
	mb = tree_bytes(key, meta);
	ib = ( icon != NULL ) ? tree_bytes(key, icon) : NULL;
	if ( mb == NULL || ( icon != NULL && ib == NULL ) ) {
		er = E_NOMEM;
		goto done;
	}
	dt_sys_prt(&prt);
	prt.attr = 0;				/* what is installed can be deleted */
	prt.mode = meta->sub & 0777;
	if ( ob_ref_obj(u, &r) >= E_OK ) {
		er = om_obj_meta_put(u, mb, (SZ)meta->size);
		if ( er >= E_OK && ib != NULL ) {
			er = om_obj_icon_put(u, ib, (SZ)icon->size);
		}
		op = ( er >= E_OK ) ? knl_ob_prt_get(u) : NULL;
		if ( op != NULL ) {
			if ( ( op->mode & 0777 ) != prt.mode ) {
				op->mode = ( op->mode & ~0777U ) | prt.mode;
				er = ob_set_prt(u, op);
			}
			Kfree(op);
		}
	} else {
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_STORAGE;
		c.sub = OB_S_FILE;
		c.json = mb;
		c.jsonsz = (SZ)meta->size;
		c.prt = &prt;
		c.uuid = *u;
		if ( ib != NULL ) {
			c.icon = ib;
			c.iconsz = (SZ)icon->size;
		} else if ( tico != NULL && tree_text(mb, (SZ)meta->size) ) {
			c.icon = tico;
			c.iconsz = tisz;
		}
		er = ob_cre_obj(&c, &got);
	}
done:
	if ( mb != NULL ) Kfree(mb);
	if ( ib != NULL ) Kfree(ib);
	return er;
}

/*
 * The objects an install of the same id that did not end listed (record
 * TREE_RUN_REC of the top) added to *p_was, n of them: how many now
 */
LOCAL INT tree_run_add( CONST TS_UUID *top, CONST UB *id, TS_UUID **p_was, INT n )
{
	UB	*run, *rid = NULL, rver[DT_VER_MAX];
	TS_UUID	rtop, *more = NULL, *set;
	SZ	size = 0;
	INT	m;

	run = om_obj_record(top, TREE_RUN_REC, &size);
	m = ( run != NULL ) ? tree_man(run, size, &rid, rver, &rtop, &more) : 0;
	if ( m > 0 && knl_strcmp((CONST char *)rid, (CONST char *)id) == 0 && ts_uuid_cmp(&rtop, top) == 0
	  && ( set = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( n + m )) ) != NULL ) {
		knl_memcpy(set, *p_was, sizeof(TS_UUID) * (SZ)n);
		knl_memcpy(set + n, more, sizeof(TS_UUID) * (SZ)m);
		Kfree(*p_was);
		*p_was = set;
		n += m;
	}
	if ( run != NULL ) Kfree(run);
	if ( rid != NULL ) Kfree(rid);
	if ( more != NULL ) Kfree(more);
	return n;
}

/*
 * The top of a tree made before anything else of it is: its metadata
 * (meta), a record 0 that links to nothing yet, and what the install
 * brings as record 1
 */
LOCAL ER tree_top_new( ID key, CONST TS_UUID *top, CONST TENT *meta, CONST UB *man, SZ msize )
{
	static CONST char	fig[] = "<tad version=\"1.0\" encoding=\"UTF-8\">\n<figure>\n</figure>\n</tad>\n";
	T_OBCRE	c;
	T_OBPRT	prt;
	TS_UUID	got;
	UB	*mb;
	ER	er;

	mb = ( meta != NULL ) ? tree_bytes(key, meta) : NULL;
	if ( mb == NULL ) {
		return ( meta != NULL ) ? E_NOMEM : E_OBJ;
	}
	dt_sys_prt(&prt);
	prt.attr = 0;
	prt.mode = meta->sub & 0777;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = mb;
	c.jsonsz = (SZ)meta->size;
	c.prt = &prt;
	c.uuid = *top;
	er = ob_cre_obj(&c, &got);
	if ( er >= E_OK ) er = om_obj_record_put(top, 0, OB_RT_TAD, 0, (CONST UB *)fig, (SZ)( sizeof(fig) - 1 ));
	if ( er >= E_OK ) er = om_obj_record_put(top, TREE_MAN_REC, OB_RT_SYSDATA, 0, man, msize);
	Kfree(mb);
	return er;
}

/*
 * The install or the delete of a tree under way, between its steps. Only
 * one at a time: the desktop answers other requests between the steps,
 * and the person can drop another package meanwhile. A job the process
 * that began it no longer steps (it ended, or it began another one) is
 * given up: an install given up is done again from where it was by the
 * next install of the same package (record TREE_RUN_REC), a delete given
 * up by the next delete of the same tree.
 */
#define TJ_STEP_NS	300000000ULL		/* how long one dt_pkg_step works */
#define TJ_IDLE_NS	60000000000ULL		/* a job not stepped for this long is given up */
#define TJ_INSTALL	1
#define TJ_REMOVE	2
#define TJ_SAID_MAX	( DT_VER_MAX * 3 + 64 + 16 )	/* name, version, the version there and arch */

LOCAL struct {
	INT	what;			/* 0 none, TJ_INSTALL, TJ_REMOVE */
	ID	pid;			/* the process that began it */
	UD	last;			/* when it was begun or stepped last, ns */
	ID	key;			/* TJ_INSTALL: the package, opened to read */
	TENT	*t;			/* TJ_INSTALL: the package's entries, n of them */
	INT	n, mi, at;		/* package.json's entry, the next entry to put on */
	BOOL	in;			/* an object begun: its head put on, its records being written */
	TS_UUID	cur;			/* that object, */
	INT	g, ri, rlast;		/* the end of its entries, the entry being written, its last record */
	SZ	roff;			/* and how far that entry is written */
	UB	*man;			/* package.json, msize bytes */
	SZ	msize;
	UB	*id;
	UB	ver[DT_VER_MAX];
	TS_UUID	top;
	TS_UUID	*obj;			/* the objects of the tree, the top last */
	INT	nobj;
	TS_UUID	*was;			/* TJ_INSTALL: what the version replaced brought */
	INT	nwas;
	TS_UUID	*sys;			/* TJ_REMOVE: what the system box links to, never deleted */
	INT	nsys;
	BOOL	had;
	UB	*buf, *tico;
	SZ	tisz;
	INT	total, done, kept;
} tj;

/* What the last install begun said of its package, when it was a tree's ("" not) */
LOCAL UB	tj_said[TJ_SAID_MAX];

LOCAL void tj_end( void )
{
	if ( tj.key > 0 ) ob_cls_obj(tj.key);
	if ( tj.t != NULL ) Kfree(tj.t);
	if ( tj.man != NULL ) Kfree(tj.man);
	if ( tj.id != NULL ) Kfree(tj.id);
	if ( tj.obj != NULL ) Kfree(tj.obj);
	if ( tj.was != NULL ) Kfree(tj.was);
	if ( tj.sys != NULL ) Kfree(tj.sys);
	if ( tj.buf != NULL ) Kfree(tj.buf);
	if ( tj.tico != NULL ) Kfree(tj.tico);
	knl_memset(&tj, 0, sizeof(tj));
}

LOCAL UD tj_now( void )
{
	UD	t = 0;

	(void)ts_get_mono(&t);
	return t;
}

/*
 * Whether a new job may begin for process pid: none is under way, or the
 * one under way is given up (its process begins another, or it has not
 * been stepped for TJ_IDLE_NS)
 */
LOCAL BOOL tj_free( ID pid )
{
	if ( tj.what == 0 ) {
		return TRUE;
	}
	if ( tj.pid != pid && tj_now() - tj.last < TJ_IDLE_NS ) {
		return FALSE;
	}
	DLOG(APP, (UB *)"TessronOS desktop: %s: the %s under way given up at step %d of %d\n",
		  ( tj.id != NULL ) ? tj.id : (UB *)"", ( tj.what == TJ_INSTALL ) ? "install" : "delete",
		  tj.done, tj.total);
	tj_end();
	return TRUE;
}

/* A text of the package said for the answer, the fields parted by tabs */
LOCAL void tj_say( CONST UB *name, CONST UB *ver, CONST UB *over, CONST UB *arch )
{
	CONST UB	*f[4];
	INT		i, k, at = 0;

	f[0] = name;
	f[1] = ver;
	f[2] = over;
	f[3] = arch;
	for ( i = 0; i < 4; i++ ) {
		for ( k = 0; f[i] != NULL && f[i][k] != 0 && at < TJ_SAID_MAX - 2; k++ ) {
			tj_said[at++] = ( f[i][k] == '\t' || f[i][k] == '\n' ) ? ' ' : f[i][k];
		}
		if ( i < 3 ) tj_said[at++] = '\t';
	}
	tj_said[at] = 0;
}

/*
 * What the last install begun said of its package, when it was a tree's:
 * "NAME<tab>VERSION<tab>VERSION THERE<tab>ARCH" (the version there empty
 * for a new one), copied to t; FALSE when it was not a tree's
 */
EXPORT BOOL dt_pkg_said( UB *t, INT max )
{
	INT	i;

	if ( tj_said[0] == 0 || max <= 0 ) {
		return FALSE;
	}
	for ( i = 0; i < max - 1 && tj_said[i] != 0; i++ ) t[i] = tj_said[i];
	t[i] = 0;
	return TRUE;
}

/*
 * Whether top is what a first install cut short left: an object of a
 * tree's UUID (its first 48 bits 01a0d8c4-5d70) with no record past 0,
 * so no package.json, that nothing links to
 */
LOCAL BOOL tree_top_cut( CONST TS_UUID *top )
{
	static CONST UB	pre[6] = { 0x01, 0xa0, 0xd8, 0xc4, 0x5d, 0x70 };
	T_OBREF		r;
	T_OBREC		*rec;
	INT		nr, i;
	BOOL		more = FALSE;

	for ( i = 0; i < (INT)sizeof(pre); i++ ) {
		if ( top->b[i] != pre[i] ) return FALSE;
	}
	if ( ob_ref_obj(top, &r) < E_OK
	  || r.type != OB_T_STORAGE || om_store_refs(top) != 0 ) {
		return FALSE;
	}
	nr = om_obj_records_all(top, &rec);
	if ( nr < 0 ) {
		return FALSE;
	}
	for ( i = 0; i < nr; i++ ) {
		if ( rec[i].recno > 0 ) more = TRUE;
	}
	Kfree(rec);
	return (BOOL)!more;
}

/*
 * The install of a package of a tree begun. *p_tree FALSE, and nothing
 * done, when the package is not one: dt_pkg_install goes on with it as
 * an application's. Begun, the top is made or given what this install
 * brings (TREE_RUN_REC) and *p_left steps are left to dt_pkg_step.
 */
LOCAL ER tree_begin( CONST TS_UUID *pkg, BOOL force, ID pid, CONST TS_UUID *win,
		     TS_UUID *p_prog, UINT *p_how, INT *p_left, BOOL *p_tree )
{
	UB		head[PKG_HEAD], *tab = NULL, *man = NULL, *old = NULL, *id = NULL, *oid = NULL;
	UB		ver[DT_VER_MAX], over[DT_VER_MAX], s[32] = "", arch[32] = "", *seen = NULL, *name = NULL;
	TENT		*t = NULL;
	TS_UUID		top, otop, u, fu, *obj = NULL, *was = NULL;
	T_JSON		jr;
	T_OBREF		r;
	SZ		osize = 0;
	INT		n = 0, i, g, k, what, mi = -1, nobj = 0, nwas = 0;
	BOOL		had = FALSE, cut = FALSE;
	ID		key;
	ER		er = E_OK;

	*p_tree = FALSE;
	tj_said[0] = 0;
	key = ob_opn_obj(pkg, OB_OP_READ | OB_OP_ATRRD);
	if ( key <= 0 ) {
		return E_OK;			/* the application's install tells what it is */
	}
	if ( tree_read(key, 0, head, PKG_HEAD) < E_OK
	  || head[0] != 'T' || head[1] != 'S' || head[2] != 'P' || head[3] != 'K'
	  || le16(head + 4) != PKG_FORMAT || ( n = le16(head + 6) ) <= 0 ) {
		goto out;
	}
	tab = (UB *)Kmalloc((SZ)n * PKG_ENTRY);
	t = (TENT *)Kmalloc(sizeof(TENT) * (SZ)n);
	if ( tab == NULL || t == NULL || tree_read(key, PKG_HEAD, tab, (SZ)n * PKG_ENTRY) < E_OK ) {
		goto out;
	}
	for ( i = 0; i < n; i++ ) {
		CONST UB	*d = tab + i * PKG_ENTRY;

		knl_memcpy(t[i].name, d, PKG_NAME);
		t[i].off = le32(d + PKG_NAME);
		t[i].size = le32(d + PKG_NAME + 4);
		t[i].rt = le32(d + PKG_NAME + 8);
		t[i].sub = le32(d + PKG_NAME + 12);
		if ( t[i].name[PKG_NAME - 1] != 0 ) goto out;
		if ( name_is(t[i].name, "package.json") ) mi = i;
	}
	if ( mi < 0 || ( man = tree_bytes(key, &t[mi]) ) == NULL
	  || js_parse(man, (INT)t[mi].size, &jr) < E_OK
	  || js_get_str(&jr, "kind", s, sizeof(s)) <= 0 || !name_is(s, "tree") ) {
		goto out;
	}

	/* a tree's: what it says, and every entry an object's it lists, each object's together */
	*p_tree = TRUE;
	er = E_OBJ;
	nobj = tree_man(man, (SZ)t[mi].size, &id, ver, &top, &obj);
	if ( nobj <= 0 ) {
		er = ( nobj == E_NOMEM ) ? E_NOMEM : E_OBJ;
		goto out;
	}
	name = dt_js_dup(&jr, "name");
	(void)js_get_str(&jr, "arch", arch, sizeof(arch));
	tj_say(( name != NULL && name[0] != 0 ) ? name : id, ver, (CONST UB *)"", arch);
	if ( !name_is(arch, TREE_ARCH) ) {
		DLOG(APP, (UB *)"TessronOS desktop: %s: for %s, not for " TREE_ARCH "\n", id, arch);
		er = E_NOSPT;
		goto out;
	}
	if ( index_of(&top, obj, nobj) < 0 ) {
		goto out;
	}
	seen = (UB *)Kcalloc((SZ)nobj, 1);
	if ( seen == NULL ) {
		er = E_NOMEM;
		goto out;
	}
	for ( i = 0; i < n; i = g ) {
		if ( i == mi ) {
			g = i + 1;
			continue;
		}
		if ( !entry_of(t[i].name, &u, &what) || ( k = index_of(&u, obj, nobj) ) < 0 || seen[k] ) {
			goto out;
		}
		seen[k] = 1;
		for ( g = i + 1; g < n && g != mi && entry_of(t[g].name, &fu, &what)
				 && ts_uuid_cmp(&fu, &u) == 0; g++ ) ;
	}
	for ( k = 0; k < nobj; k++ ) {
		if ( !seen[k] ) goto out;	/* an object the package lists and does not hold */
	}

	/*
	 * The earlier install of the same id: what it brought, and its
	 * version; and what an install that did not end brought too
	 */
	if ( ob_ref_obj(&top, &r) >= E_OK ) {
		old = om_obj_record(&top, TREE_MAN_REC, &osize);
		nwas = ( old != NULL ) ? tree_man(old, osize, &oid, over, &otop, &was) : E_OBJ;
	}
	if ( old == NULL && nwas == E_OBJ && tree_top_cut(&top) ) {
		/*
		 * the top of a first install cut before its package.json was
		 * written (tree_top_new): made again, as nothing of it is there
		 */
		DLOG(APP, (UB *)"TessronOS desktop: %s: a top left without its package.json, made again\n", id);
		if ( was != NULL ) Kfree(was);
		was = (TS_UUID *)Kmalloc(sizeof(TS_UUID));
		if ( was == NULL ) {
			er = E_NOMEM;
			goto out;
		}
		was[0] = top;			/* the top may be put on again */
		nwas = 1;
		cut = TRUE;
	} else if ( nwas != 0 ) {
		if ( nwas <= 0 || knl_strcmp((CONST char *)oid, (CONST char *)id) != 0
		  || ts_uuid_cmp(&otop, &top) != 0 ) {
			DLOG(APP, (UB *)"TessronOS desktop: %s: its top is there, not of an install of it\n", id);
			er = ( nwas == E_NOMEM ) ? E_NOMEM : E_ILUSE;
			goto out;
		}
		had = TRUE;
		tj_say(( name != NULL && name[0] != 0 ) ? name : id, ver, over, arch);
		nwas = tree_run_add(&top, id, &was, nwas);
		if ( !force && tree_vercmp(ver, over) <= 0 ) {
			er = E_LIMIT;
			goto out;
		}
	}
	er = tree_may_put(id, obj, nobj, was, ( nwas > 0 ) ? nwas : 0);
	if ( er < E_OK ) {
		goto out;
	}
	if ( !tj_free(pid) ) {
		er = E_BUSY;			/* another install or delete is under way */
		goto out;
	}
	er = knl_ob_pid_admin(pid) ? E_OK : dt_admin_ask(pid, (CONST UB *)"パッケージのインストール", win);
	if ( er < E_OK ) {
		goto out;
	}
	if ( !tj_free(pid) ) {
		er = E_BUSY;			/* one begun while the password was asked for */
		goto out;
	}

	/*
	 * What this install brings, kept by the top before anything is put on,
	 * so that the install can be done again from where it was stopped:
	 * an install that ends makes it record TREE_MAN_REC and deletes
	 * record TREE_RUN_REC
	 */
	for ( k = 0; k < n && !( entry_of(t[k].name, &u, &what) && what == F_META
				 && ts_uuid_cmp(&u, &top) == 0 ); k++ ) ;
	if ( cut ) {
		er = del_object(&top);
		if ( er < E_OK ) goto out;
	}
	er = had ? om_obj_record_put(&top, TREE_RUN_REC, OB_RT_SYSDATA, 0, man, (SZ)t[mi].size)
		 : tree_top_new(key, &top, ( k < n ) ? &t[k] : NULL, man, (SZ)t[mi].size);
	if ( er < E_OK ) {
		goto out;
	}

	/* the steps: each object as its entries come, those below a box before it; then the end */
	tj.buf = (UB *)Kmalloc(TREE_CHUNK);
	if ( tj.buf == NULL ) {
		er = E_NOMEM;
		goto out;
	}
	tj.tico = om_store_app_icon((CONST UB *)"basic-text-editor", &tj.tisz);
	tj.what = TJ_INSTALL;
	tj.pid = pid;
	tj.last = tj_now();
	tj.key = key;
	tj.t = t;
	tj.n = n;
	tj.mi = mi;
	tj.at = 0;
	tj.man = man;
	tj.msize = (SZ)t[mi].size;
	tj.id = id;
	knl_strcpy((char *)tj.ver, (CONST char *)ver);
	tj.top = top;
	tj.obj = obj;
	tj.nobj = nobj;
	tj.was = was;
	tj.nwas = ( had && nwas > 0 ) ? nwas : 0;
	tj.had = had;
	tj.total = nobj + 1 + tj.nwas;
	tj.done = 0;
	key = 0;
	t = NULL;
	man = NULL;
	id = NULL;
	obj = NULL;
	was = NULL;
	*p_left = tj.total;
	if ( p_prog != NULL ) *p_prog = top;
	if ( p_how != NULL ) *p_how = had ? DT_PKG_UPDATED : DT_PKG_NEW;
	DLOG(APP, (UB *)"TessronOS desktop: %s %s: %s begun, %d steps\n", tj.id, tj.ver,
		  had ? "update" : "install", tj.total);
out:
	if ( key > 0 ) ob_cls_obj(key);
	if ( tab != NULL ) Kfree(tab);
	if ( t != NULL ) Kfree(t);
	if ( man != NULL ) Kfree(man);
	if ( old != NULL ) Kfree(old);
	if ( id != NULL ) Kfree(id);
	if ( oid != NULL ) Kfree(oid);
	if ( name != NULL ) Kfree(name);
	if ( obj != NULL ) Kfree(obj);
	if ( was != NULL ) Kfree(was);
	if ( seen != NULL ) Kfree(seen);
	return er;
}

/*
 * What the version replaced brought and this one does not, once no box
 * links to it: was[k]. A box goes before what it held (the reverse of the
 * order of the list), which then has nothing linking to it either.
 */
LOCAL BOOL tj_unused( CONST TS_UUID *u )
{
	T_OBREF	r;

	return (BOOL)( !among(u, tj.obj, tj.nobj) && ob_ref_obj(u, &r) >= E_OK && om_store_refs(u) == 0 );
}

/*
 * Step s of an install, or a part of it: *p_more TRUE when the step goes
 * on (an object's head put on, or a chunk of its records written)
 */
LOCAL ER tj_install_step( INT s, BOOL *p_more )
{
	TS_UUID	u, fu, root;
	INT	g, what, k, gone;
	ER	er = E_OK;

	if ( s < tj.nobj && !tj.in ) {
		/* the next object, its entries one after another: its head first */
		if ( tj.at == tj.mi ) tj.at++;
		if ( tj.at >= tj.n || !entry_of(tj.t[tj.at].name, &u, &what) ) {
			return E_OBJ;
		}
		for ( g = tj.at + 1; g < tj.n && g != tj.mi && entry_of(tj.t[g].name, &fu, &what)
				    && ts_uuid_cmp(&fu, &u) == 0; g++ ) ;
		er = tree_head(tj.key, &u, tj.t + tj.at, g - tj.at,
			       ( ts_uuid_cmp(&u, &tj.top) == 0 ) ? TREE_RUN_REC : -1, tj.tico, tj.tisz, &tj.rlast);
		tj.cur = u;
		tj.g = g;
		tj.ri = tj.at;
		tj.roff = 0;
		tj.in = TRUE;
		*p_more = TRUE;
		return er;
	}
	if ( s < tj.nobj ) {
		/* then its records, TREE_CHUNK bytes at a time, so that no call takes long */
		SZ	n = 0;

		while ( tj.ri < tj.g && !( entry_of(tj.t[tj.ri].name, &fu, &what) && what >= 0 ) ) tj.ri++;
		if ( tj.ri >= tj.g ) {
			drop_past(&tj.cur, tj.rlast);
			tj.at = tj.g;
			tj.in = FALSE;
			return E_OK;
		}
		er = tree_chunk(tj.key, &tj.cur, what, &tj.t[tj.ri], tj.roff, tj.buf, &n);
		tj.roff += n;
		if ( tj.roff >= (SZ)tj.t[tj.ri].size ) {
			tj.ri++;
			tj.roff = 0;
		}
		*p_more = TRUE;
		return er;
	}
	if ( s == tj.nobj ) {
		/* what it brought, kept by the top for the next install, and the top linked from "/" */
		er = om_obj_record_put(&tj.top, TREE_MAN_REC, OB_RT_SYSDATA, 0, tj.man, tj.msize);
		if ( er >= E_OK ) {
			drop_past(&tj.top, TREE_MAN_REC);
		}
		if ( er >= E_OK && ob_fnd_sys(SYSROLE_ROOT, SYSDEF_ROOT, &root) >= E_OK ) {
			er = om_obj_link_add(&root, &tj.top);
		}
		return er;
	}
	k = tj.nwas - 1 - ( s - tj.nobj - 1 );
	if ( k >= 0 && tj_unused(&tj.was[k]) ) {
		(void)del_object(&tj.was[k]);
	}
	if ( s == tj.total - 1 ) {
		/* the last: what is still left after the boxes that held it went */
		do {
			gone = 0;
			for ( k = 0; k < tj.nwas; k++ ) {
				if ( tj_unused(&tj.was[k]) && del_object(&tj.was[k]) >= E_OK ) gone++;
			}
		} while ( gone > 0 );
	}
	return er;
}

/*
 * Whether an object a tree's package.json lists may be deleted: never one
 * of the kernel's, the system box or what it links to, a program, a
 * person's, or not a storage object
 */
LOCAL BOOL tj_ours( CONST TS_UUID *u )
{
	T_OBREF	r;
	T_OBPRT	*prt;
	BOOL	ok;

	if ( kernel_fixed(u) || among(u, tj.sys, tj.nsys) || dt_prog_of(u) != NULL
	  || ob_ref_obj(u, &r) < E_OK || r.type != OB_T_STORAGE ) {
		return FALSE;
	}
	prt = knl_ob_prt_get(u);
	ok = (BOOL)( prt == NULL || !knl_ob_is_user(&prt->owner, NULL) );
	if ( prt != NULL ) Kfree(prt);
	return ok;
}

/* An object of the tree deleted when nothing links to it any more: TRUE when it went */
LOCAL BOOL tj_drop( CONST TS_UUID *u )
{
	T_OBREF	r;

	if ( ob_ref_obj(u, &r) < E_OK || om_store_refs(u) != 0 || !tj_ours(u) ) {
		return FALSE;
	}
	return (BOOL)( del_object(u) >= E_OK );
}

/*
 * Step s of a delete. The first takes the links out of the top's record
 * 0, so that what it held has nothing linking to it; then each object,
 * from the end of the list (a box before what it held); the last takes the
 * top out of "/" and deletes it with its package.json. Until then the top
 * is linked from "/" with its package.json, so that a delete stopped half
 * way is done again by the next.
 */
LOCAL ER tj_remove_step( INT s )
{
	static CONST char	fig[] = "<tad version=\"1.0\" encoding=\"UTF-8\">\n<figure>\n</figure>\n</tad>\n";
	TS_UUID	root;
	INT	k, gone;
	ER	er = E_OK;

	if ( s == 0 ) {
		return om_obj_record_put(&tj.top, 0, OB_RT_TAD, 0, (CONST UB *)fig, (SZ)( sizeof(fig) - 1 ));
	}
	if ( s <= tj.nobj ) {
		k = tj.nobj - s;
		if ( ts_uuid_cmp(&tj.obj[k], &tj.top) != 0 ) {
			(void)tj_drop(&tj.obj[k]);
		}
		return E_OK;
	}
	/* the last: what is still left after the boxes that held it went, then the top */
	do {
		gone = 0;
		for ( k = 0; k < tj.nobj; k++ ) {
			if ( ts_uuid_cmp(&tj.obj[k], &tj.top) != 0 && tj_drop(&tj.obj[k]) ) gone++;
		}
	} while ( gone > 0 );
	for ( k = 0; k < tj.nobj; k++ ) {
		T_OBREF	r;

		if ( ts_uuid_cmp(&tj.obj[k], &tj.top) != 0 && ob_ref_obj(&tj.obj[k], &r) >= E_OK ) {
			tj.kept++;		/* something else links to it, or it is not the tree's to delete */
		}
	}
	if ( ob_fnd_sys(SYSROLE_ROOT, SYSDEF_ROOT, &root) >= E_OK ) {
		(void)om_obj_link_del(&root, &tj.top);
	}
	if ( om_store_refs(&tj.top) > 0 ) {
		/* linked from elsewhere too: kept, without what made it a tree's top */
		drop_past(&tj.top, 0);
		tj.kept++;
	} else {
		er = del_object(&tj.top);
	}
	return er;
}

/*
 * The next steps of the install or delete process pid began, as many as
 * take a moment (TJ_STEP_NS), a large record of the package written over
 * several calls a chunk at a time: *p_done of *p_total done. The job is over
 * when they are all done, or a step fails; E_NOEXS when none is under
 * way, E_OACV when another process began it.
 */
EXPORT ER dt_pkg_step( ID pid, INT *p_done, INT *p_total )
{
	UD	t0, t;
	ER	er = E_OK;

	*p_done = *p_total = 0;
	if ( tj.what == 0 ) {
		return E_NOEXS;
	}
	if ( pid != tj.pid ) {
		return E_OACV;
	}
	t0 = tj_now();
	do {
		BOOL	more = FALSE;

		er = ( tj.what == TJ_INSTALL ) ? tj_install_step(tj.done, &more) : tj_remove_step(tj.done);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: %s: %s step %d of %d failed (%d)\n", tj.id,
				  ( tj.what == TJ_INSTALL ) ? "install" : "delete", tj.done, tj.total, (INT)er);
			break;
		}
		if ( !more ) tj.done++;
		t = tj_now();
	} while ( tj.done < tj.total && t - t0 < TJ_STEP_NS );
	tj.last = tj_now();
	*p_done = tj.done;
	*p_total = tj.total;
	if ( er >= E_OK && tj.done >= tj.total ) {
		if ( tj.what == TJ_INSTALL ) {
			DLOG(APP, (UB *)"TessronOS desktop: %s %s %s (%d objects)\n", tj.id, tj.ver,
				  tj.had ? "updated" : "installed", tj.nobj);
		} else {
			DLOG(APP, (UB *)"TessronOS desktop: %s %s deleted (%d objects, %d kept)\n", tj.id, tj.ver,
				  tj.nobj, tj.kept);
		}
	}
	if ( er < E_OK || tj.done >= tj.total ) {
		tj_end();
	}
	return er;
}

/*
 * The delete of a tree an install linked from "/" begun: top is its top,
 * which keeps its package.json (TREE_MAN_REC, and TREE_RUN_REC of an
 * install that did not end). *p_left steps are left to dt_pkg_step.
 * E_OBJ when top is not a tree's top.
 */
LOCAL ER tree_remove_begin( CONST TS_UUID *top, ID pid, INT *p_left )
{
	UB	*man, *id = NULL, ver[DT_VER_MAX];
	TS_UUID	mtop, *obj = NULL;
	SZ	size = 0;
	INT	n;

	*p_left = 0;
	man = om_obj_record(top, TREE_MAN_REC, &size);
	n = ( man != NULL ) ? tree_man(man, size, &id, ver, &mtop, &obj) : E_OBJ;
	if ( man != NULL ) Kfree(man);
	if ( n <= 0 || ts_uuid_cmp(&mtop, top) != 0 ) {
		if ( id != NULL ) Kfree(id);
		if ( obj != NULL ) Kfree(obj);
		return ( n == E_NOMEM ) ? E_NOMEM : E_OBJ;
	}
	n = tree_run_add(top, id, &obj, n);
	if ( !tj_free(pid) ) {
		Kfree(id);
		Kfree(obj);
		return E_BUSY;
	}
	tj.what = TJ_REMOVE;
	tj.pid = pid;
	tj.last = tj_now();
	tj.id = id;
	knl_strcpy((char *)tj.ver, (CONST char *)ver);
	tj.top = *top;
	tj.obj = obj;
	tj.nobj = n;
	tj.nsys = system_links(&tj.sys);
	tj.total = n + 2;
	tj.done = 0;
	*p_left = tj.total;
	DLOG(APP, (UB *)"TessronOS desktop: %s %s: delete begun, %d steps\n", id, ver, tj.total);
	return E_OK;
}

/*
 * 削除 of what the バージョン sheet lists begun: a program is taken out of
 * the program box at once (dt_prog_remove, *p_left 0); a tree's top has
 * its delete begun, *p_left steps left to dt_pkg_step.
 */
EXPORT ER dt_pkg_remove_begin( CONST TS_UUID *u, ID pid, INT *p_left )
{
	*p_left = 0;
	if ( u == NULL ) {
		return E_PAR;
	}
	if ( dt_prog_of(u) != NULL ) {
		return dt_prog_remove(u);
	}
	return tree_remove_begin(u, pid, p_left);
}

/* The same, all of it in the caller's task */
EXPORT ER dt_pkg_remove( CONST TS_UUID *u, ID pid )
{
	INT	left = 0, done = 0, total = 0;
	ER	er = dt_pkg_remove_begin(u, pid, &left);

	while ( er >= E_OK && left > 0 ) {
		er = dt_pkg_step(pid, &done, &total);
		left = total - done;
	}
	return er;
}

/* ---------------------------------------------------------------- deleting */

/* What the program's metadata calls its own resources ("res"), in a table of their own: how many */
LOCAL INT prog_res( CONST TS_UUID *prog, TS_UUID **p_out )
{
	T_JSON	root, tf, g, list, it;
	UB	*meta, us[TS_UUID_STRLEN + 1];
	SZ	size = 0;
	INT	n = 0, room = 0;
	TS_UUID	*out = NULL;

	*p_out = NULL;
	meta = om_obj_meta(prog, &size);
	if ( meta == NULL ) {
		return 0;
	}
	if ( js_parse(meta, (INT)size, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "program", &g) >= E_OK && js_get(&g, "res", &list) >= E_OK ) {
		for ( it.s = NULL; js_next(&list, &it); ) room++;
		out = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( room + 1 ));
		for ( it.s = NULL; out != NULL && n < room && js_next(&list, &it); ) {
			if ( js_str(&it, us, sizeof(us)) == TS_UUID_STRLEN
			  && ts_str_to_uuid((CONST char *)us, &out[n]) >= E_OK ) {
				n++;
			}
		}
	}
	Kfree(meta);
	*p_out = out;
	return n;
}

/* Whether a program of the box other than this one names the object as its template or resource */
LOCAL BOOL used_by_other( CONST TS_UUID *u, CONST TS_UUID *self )
{
	CONST DTPROG	*o;
	TS_UUID		*res;
	INT		i, n;
	BOOL		used = FALSE;

	for ( i = 0; !used && ( o = dt_prog_at(i) ) != NULL; i++ ) {
		if ( o->builtin || ts_uuid_cmp(&o->uuid, self) == 0 ) continue;
		used = among(u, o->base, o->nbase);
		n = prog_res(&o->uuid, &res);
		used = (BOOL)( used || among(u, res, n) );
		if ( res != NULL ) Kfree(res);
	}
	return used;
}

/* What keeps an object from being deleted taken off, so that 屑実身操作 can */
LOCAL void perm_off( CONST TS_UUID *u )
{
	T_OBPRT	*prt = knl_ob_prt_get(u);

	if ( prt != NULL && ( prt->attr & OB_A_PERM ) != 0 ) {
		prt->attr &= ~OB_A_PERM;
		(void)ob_set_prt(u, prt);
	}
	if ( prt != NULL ) Kfree(prt);
}

/*
 * The holds on what the program brought, given up or taken again. Its
 * templates and resources are held because nothing links to them; what
 * its record 0 links to is kept by that link, and goes when the program
 * is deleted for good.
 */
LOCAL void release_brought( CONST TS_UUID *prog, CONST DTPROG *p, BOOL release )
{
	TS_UUID	*was, *res;
	INT	nwas = brought(prog, p, &was), nres = prog_res(prog, &res), i;
	INT	nb = p->nbase;

	for ( i = 0; i < nwas + nres; i++ ) {
		CONST TS_UUID	*u = ( i < nwas ) ? &was[i] : &res[i - nwas];
		INT		refs;
		BOOL		linked = (BOOL)( i >= nb && i < nwas );

		if ( !linked && i >= nwas && among(u, was, nwas) ) {
			continue;		/* a resource already seen as a template or a link */
		}
		refs = om_store_refs(u);
		if ( refs < 0 ) {
			continue;
		}
		if ( !release ) {
			if ( refs == 0 && !linked ) (void)ob_lnk_obj(u);
			continue;
		}
		if ( used_by_other(u, prog) ) {
			continue;
		}
		if ( !linked && refs == 1 ) {
			(void)ob_unl_obj(u);
			refs = 0;
		}
		if ( refs <= 1 ) {
			perm_off(u);
		}
	}
	if ( was != NULL ) Kfree(was);
	if ( res != NULL ) Kfree(res);
}

/*
 * Whether the program is one the system's boxes need (SYSDEF_PROGS_KEPT:
 * the programs of the system's 原紙箱 and 小物箱), which is not deleted
 */
LOCAL BOOL prog_kept( CONST TS_UUID *prog )
{
	static CONST char	*CONST kept[] = SYSDEF_PROGS_KEPT;
	TS_UUID			u;
	INT			i;

	for ( i = 0; i < (INT)( sizeof(kept) / sizeof(kept[0]) ); i++ ) {
		if ( ts_str_to_uuid(kept[i], &u) >= E_OK && ts_uuid_cmp(&u, prog) == 0 ) return TRUE;
	}
	return FALSE;
}

/*
 * The person's 削除: out of the box, and what it comes to is a 屑実身.
 * Nothing is deleted here. An accessory's line leaves 小物の設定. The
 * desktop's own and the programs the system's boxes need are refused.
 */
EXPORT ER dt_prog_remove( CONST TS_UUID *prog )
{
	CONST DTPROG	*p = dt_prog_of(prog);
	TS_UUID		box;
	ER		er;

	if ( p == NULL ) {
		return E_NOEXS;
	}
	if ( p->builtin || prog_kept(prog) ) {
		return E_PAR;
	}
	perm_off(prog);
	er = ( ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) >= E_OK ) ? om_obj_link_del(&box, prog) : E_SYS;
	if ( er >= E_OK ) {
		dt_base_box_put(prog, FALSE);	/* before the holds are counted */
		release_brought(prog, p, TRUE);
	}
	dt_prog_reread();
	dt_acc_sync();
	dt_trash_tell();
	return er;
}

/*
 * A version replaced by another under a new UUID: it is not the person's
 * to bring back, so it goes for good with its templates and what only
 * its record 0 linked to.
 */
EXPORT ER dt_prog_drop( CONST TS_UUID *prog )
{
	CONST DTPROG	*p = dt_prog_of(prog);
	TS_UUID		box, *was;
	INT		nbase, nwas, i;
	ER		er;

	if ( p == NULL ) {
		return E_NOEXS;
	}
	if ( p->builtin ) {
		return E_PAR;
	}
	nbase = p->nbase;
	nwas = brought(prog, p, &was);
	dt_base_box_put(prog, FALSE);
	er = ( ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) >= E_OK ) ? om_obj_link_del(&box, prog) : E_SYS;
	if ( er >= E_OK ) {
		er = del_object(prog);
		/*
		 * Its templates, with the hold reading the registry gave one
		 * nothing linked to (dt_prog_reread) let go first: a template a
		 * box of the person's still links to stays for that link. What
		 * its record 0 linked to goes once nothing else does.
		 */
		for ( i = 0; i < nwas; i++ ) {
			if ( i < nbase ) {
				(void)ob_unl_obj(&was[i]);
			}
			if ( i < nbase || om_store_refs(&was[i]) <= 0 ) {
				ER	de = del_object(&was[i]);

				if ( i < nbase ) {
					DLOG(APP, (UB *)"dtprog: template %d of %s deleted (%d)\n", i, p->id, (INT)de);
				}
			}
		}
	}
	if ( was != NULL ) Kfree(was);
	dt_prog_reread();
	return er;
}

/*
 * A program object dropped on the list, as 屑実身操作 brought it back:
 * registered again as it is. By the same object, it is there already
 * (E_LIMIT, nothing to do when asked to go ahead); a different program
 * has its id: refused, as it holds a version of its own.
 */
LOCAL ER prog_adopt( CONST TS_UUID *u, CONST DTPROG *q, BOOL force, ID pid, CONST TS_UUID *win,
		     TS_UUID *p_prog, UINT *p_how )
{
	CONST DTPROG	*have = dt_prog_find(q->id);
	TS_UUID		box;
	ER		er;

	if ( q->builtin ) {
		return E_PAR;
	}
	if ( have != NULL ) {
		if ( p_prog != NULL ) *p_prog = have->uuid;
		if ( have->builtin ) return E_PAR;
		if ( !force ) return E_LIMIT;
		if ( ts_uuid_cmp(&have->uuid, u) != 0 ) return E_OBJ;
		if ( p_how != NULL ) *p_how = DT_PKG_UPDATED;
		return E_OK;
	}
	er = dt_pkg_admin(pid, win);
	if ( er < E_OK ) {
		return er;
	}
	er = ( ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) >= E_OK ) ? om_obj_link_add(&box, u) : E_SYS;
	if ( er < E_OK ) {
		return er;
	}
	release_brought(u, q, FALSE);
	dt_base_box_put(u, TRUE);
	dt_prog_reread();
	dt_trash_tell();
	if ( p_prog != NULL ) *p_prog = *u;
	if ( p_how != NULL ) *p_how = DT_PKG_NEW;
	DLOG(APP, (UB *)"TessronOS desktop: %s registered again\n", q->id);
	return E_OK;
}
