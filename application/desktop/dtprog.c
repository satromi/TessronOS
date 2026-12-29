/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtprog.c
 *	The programs of the system as real objects: the program box, the
 *	原紙箱 and the 小物箱 (design 18.12)
 *
 *	A program is a real object whose metadata says what it is:
 *	  "tessronos": { "program": { "id": "basic-text-editor", "kind": "app",
 *		"name": "基本文章編集", "base": [ UUID ], "builtin": false } }
 *	The id is the one an applist names, so what a TADjs Desktop wrote
 *	opens with the program it names. "aliases" lists ids the program
 *	had before (書庫管理 took in 書庫解凍, unpack-file): an applist that
 *	still names one of them opens with it. "kind" is app (it has templates,
 *	原紙, and opens objects), accessory (小物: no data of its own),
 *	utility (a tool of the system) or command (no window of its own: run
 *	in a コンソール, which shows what it prints). A program the desktop carries in
 *	itself (the list 'carried') is "builtin" and has no executable; one
 *	that is a process has its executable in a record of type 9
 *	(tessronos.exec).
 *
 *	The program box is the list of programs: an object of the store
 *	whose record links to each program object. The system's programs
 *	come as objects in the store (etc/def), the clock with its
 *	executable as record 1; nothing here makes them. What the 実行 menu
 *	names is looked up in the box, the 原紙箱 shows the templates of its
 *	applications, and the 小物箱 its accessories.
 *
 *	The parts box (部品箱) is made the same way: definitions of the
 *	standard parts -- a button, a switch, a box of letters, a panel, a
 *	menu -- each an object whose metadata says what it is,
 *	  "tessronos": { "part": { "sub": "part", "kind": 6, "rect": [0,0,80,24] } }
 *	and a program has a part of its own by copying one (ob_cpy_obj)
 *	and placing the copy (ob_map_rec, design 18.13).
 *
 *	A TADjs plugin -- a directory with its plugin.json and the files of
 *	its template -- is installed as a program object and a template
 *	object (dt_plugin_install, design 18.12) from the object ファイル変換
 *	made of the directory, as a package is: the person drops it on the
 *	〈バージョン〉 sheet of システム環境設定. Its code is HTML for the
 *	browser and does not run here, so the program has no executable:
 *	what it brings is its name, its id for the applist, and its template.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/dp.h>
#include <ts/fn.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/om.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/fs.h>
#include <ts/json.h>
#include <ts/xf.h>
#include <ts/sysdef.h>
#include <ts/conf.h>
#include <ts/fquit.h>
#include <ts/sbx.h>
#include "desktop.h"
#include "../tacl/tacl_ids.h"
#include <ts/dlog.h>

/*
 * The programs of the program box, as many as it links to. Each entry
 * is allocated once and kept: what dt_prog_find and the others hand out
 * points at it, and stays good when the box is read again (an entry is
 * then filled anew, never moved or freed). The table of pointers grows
 * by a copy; the one before is kept as well, as a reader may still be
 * going through it. Past its last entry each table names the one before
 * and how many entries that had, so that all of them are found again
 * when the desktop lets go of what it holds (dt_prog_release).
 */
LOCAL DTPROG	**prog = NULL;
LOCAL INT	nprog = 0, prog_cap = 0;

/* Room for one more entry at nprog: FALSE for no memory */
LOCAL BOOL prog_room( void )
{
	DTPROG	**t;
	INT	cap, i;

	if ( nprog < prog_cap ) {
		return TRUE;
	}
	cap = ( prog_cap > 0 ) ? prog_cap * 2 : 64;
	t = (DTPROG **)Kcalloc((SZ)cap + 2, sizeof(DTPROG *));
	if ( t == NULL ) {
		return FALSE;
	}
	for ( i = 0; i < prog_cap; i++ ) t[i] = prog[i];
	for ( ; i < cap; i++ ) {
		t[i] = (DTPROG *)Kcalloc(1, sizeof(DTPROG));
		if ( t[i] == NULL ) break;
	}
	if ( i == prog_cap ) {
		Kfree(t);
		return FALSE;
	}
	t[i] = (DTPROG *)prog;			/* past the last entry: the table before */
	t[i + 1] = (DTPROG *)(UBINT)prog_cap;	/* and how many entries it had */
	prog = t;
	prog_cap = i;
	return TRUE;
}

/* Every entry and every table let go: the box is read again from nothing */
LOCAL INT prog_free_all( void )
{
	DTPROG	**t, **before;
	INT	i, n;

	for ( i = 0; i < prog_cap; i++ ) {
		dt_prog_clear(prog[i]);
		Kfree(prog[i]);
	}
	for ( t = prog, n = prog_cap; t != NULL; t = before ) {
		before = (DTPROG **)t[n];
		n = (INT)(UBINT)t[n + 1];
		Kfree(t);
	}
	prog = NULL;
	nprog = prog_cap = 0;
	return i;
}

LOCAL BOOL has_type( CONST UB *types, CONST UB *t );

/* ---------------------------------------------------------------- text */

LOCAL INT put( UB *b, INT at, INT max, CONST char *s )
{
	while ( *s != 0 && at + 1 < max ) {
		b[at++] = (UB)*s++;
	}
	b[at] = 0;
	return at;
}

/* Text inside a JSON string */
LOCAL INT put_json( UB *b, INT at, INT max, CONST UB *s )
{
	for ( ; *s != 0 && at + 2 < max; s++ ) {
		if ( *s == '"' || *s == '\\' ) b[at++] = '\\';
		if ( *s >= 0x20 ) b[at++] = *s;
	}
	b[at] = 0;
	return at;
}

LOCAL BOOL same( CONST UB *a, CONST char *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && b[i] != 0; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return (BOOL)( a[i] == 0 && b[i] == 0 );
}

/* A member's string, whole and unescaped, in memory of its own (Kfree it); NULL: none, or no memory */
LOCAL UB *js_val_dup( CONST T_JSON *v, CONST char *key )
{
	UB	*s;

	if ( js_type(v) != JS_STRING ) {
		return NULL;
	}
	s = (UB *)Kmalloc((size_t)v->len + 1);	/* unescaped it is never longer than written */
	if ( s == NULL ) {
		DLOG(APP, (UB *)"dtprog: no memory for \"%s\" of %d bytes\n", key, (INT)v->len);
		return NULL;
	}
	if ( js_str(v, s, (INT)v->len + 1) < 0 ) {
		Kfree(s);
		return NULL;
	}
	return s;
}

LOCAL UB *js_dup( CONST T_JSON *obj, CONST char *key )
{
	T_JSON	v;

	if ( js_get(obj, key, &v) < E_OK ) {
		return NULL;
	}
	return js_val_dup(&v, key);
}

/*
 * A string member that may be absent, as js_dup reads it: *p_s is NULL
 * when the member is not there or is not a string, and E_NOMEM answers
 * when it is there but could not be read for lack of memory.
 */
LOCAL ER js_dup_opt( CONST T_JSON *obj, CONST char *key, UB **p_s )
{
	T_JSON	v;

	*p_s = NULL;
	if ( js_get(obj, key, &v) < E_OK || js_type(&v) != JS_STRING ) {
		return E_OK;
	}
	*p_s = js_dup(obj, key);
	return ( *p_s != NULL ) ? E_OK : E_NOMEM;
}

/* ---------------------------------------------------------------- what a program says */

/*
 * The programs the desktop carries in itself, by their ids: only these
 * are "builtin". A program object of any other id that says it is is
 * started as a process all the same: the desktop has no code of its own
 * for it (基本図形編集, 基本文章編集, 仮身一覧, the 原紙箱, the 小物箱, the
 * トレー and the system's tools (屑実身操作, 実身/仮身検索, 仮身ネットワーク,
 * ウインドウ一覧) run only as processes).
 */
LOCAL CONST char	*CONST carried[] = {
	"force-quit",
	"help-contents",
};

LOCAL BOOL is_carried( CONST UB *id )
{
	INT	i;

	for ( i = 0; i < (INT)( sizeof(carried) / sizeof(carried[0]) ); i++ ) {
		if ( same(id, carried[i]) ) return TRUE;
	}
	return FALSE;
}

/* A word of a file type in lower case, added to a comma separated list that grows as it needs (Kfree it) */
LOCAL ER types_add( UB **p_t, INT *p_cap, UB *w )
{
	INT	q, len = (INT)knl_strlen((CONST char *)w), k;
	UB	*t;

	for ( q = 0; q < len; q++ ) if ( w[q] >= 'A' && w[q] <= 'Z' ) w[q] = (UB)( w[q] - 'A' + 'a' );
	if ( len <= 0 || ( *p_t != NULL && has_type(*p_t, w) ) ) {
		return E_OK;
	}
	k = ( *p_t != NULL ) ? (INT)knl_strlen((CONST char *)*p_t) : 0;
	if ( *p_t == NULL || k + len + 2 > *p_cap ) {
		INT	cap = ( *p_cap > 0 ) ? *p_cap : 32;

		while ( cap < k + len + 2 ) cap *= 2;
		t = (UB *)Krealloc(*p_t, (size_t)cap);
		if ( t == NULL ) {
			DLOG(APP, (UB *)"dtprog: no memory for the file types of %d bytes\n", k + len + 2);
			return E_NOMEM;
		}
		if ( *p_t == NULL ) t[0] = 0;
		*p_t = t;
		*p_cap = cap;
	}
	t = *p_t;
	if ( k > 0 ) t[k++] = ',';
	for ( q = 0; q < len; q++ ) t[k++] = w[q];
	t[k] = 0;
	return E_OK;
}

/* A string the entry holds, replaced by a new one (taken over); the one held stays when they read alike */
LOCAL void swap_str( UB **p_held, UB *nw )
{
	if ( *p_held != NULL && knl_strcmp((CONST char *)*p_held, (CONST char *)nw) == 0 ) {
		Kfree(nw);
		return;
	}
	if ( *p_held != NULL ) Kfree(*p_held);
	*p_held = nw;
}

LOCAL void aliases_free( UB **a, INT n )
{
	INT	k;

	if ( a == NULL ) {
		return;
	}
	for ( k = 0; k < n; k++ ) {
		if ( a[k] != NULL ) Kfree(a[k]);
	}
	Kfree(a);
}

/*
 * "aliases": every id the program had before, each whole, in a table as
 * long as the list, in place of what the entry held. FALSE when there
 * was not the memory: the entry then keeps what it held.
 */
LOCAL BOOL read_aliases( CONST T_JSON *g, DTPROG *p )
{
	T_JSON	list, it;
	UB	**a = NULL;
	INT	n = 0, room = 0;

	if ( js_get(g, "aliases", &list) >= E_OK ) {
		room = js_count(&list);
	}
	if ( room > 0 ) {
		a = (UB **)Kcalloc((SZ)room, sizeof(UB *));
		if ( a == NULL ) {
			DLOG(APP, (UB *)"dtprog: no memory for %d aliases of %s\n", room, p->id);
			return FALSE;
		}
		for ( it.s = NULL; n < room && js_next(&list, &it); ) {
			UB	*w;

			if ( js_type(&it) != JS_STRING ) continue;
			w = js_val_dup(&it, "aliases");
			if ( w == NULL ) {
				aliases_free(a, n);
				return FALSE;
			}
			if ( w[0] == 0 ) {
				Kfree(w);
				continue;
			}
			a[n++] = w;
		}
	}
	aliases_free(p->alias, p->nalias);
	if ( n == 0 && a != NULL ) {
		Kfree(a);
		a = NULL;
	}
	p->alias = a;
	p->nalias = n;
	return TRUE;
}

/* "base": every template, in a table as long as the list; FALSE when there was not the memory */
LOCAL BOOL read_bases( CONST T_JSON *g, DTPROG *p )
{
	T_JSON	list, it;
	TS_UUID	*b = NULL;
	INT	n = 0, room = 0;

	if ( js_get(g, "base", &list) >= E_OK ) {
		room = js_count(&list);
	}
	if ( room > 0 ) {
		b = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
		if ( b == NULL ) {
			DLOG(APP, (UB *)"dtprog: no memory for %d templates of %s\n", room, p->id);
			return FALSE;
		}
		for ( it.s = NULL; n < room && js_next(&list, &it); ) {
			UB	us[TS_UUID_STRLEN + 1];

			/* a UUID is so many letters: anything else is no template */
			if ( js_str(&it, us, sizeof(us)) == TS_UUID_STRLEN
			  && ts_str_to_uuid((CONST char *)us, &b[n]) >= E_OK ) {
				n++;
			}
		}
	}
	if ( p->base != NULL ) Kfree(p->base);
	if ( n == 0 && b != NULL ) {
		Kfree(b);
		b = NULL;
	}
	p->base = b;
	p->nbase = n;
	return TRUE;
}

/* A program object's metadata read into an entry; FALSE when it is not a program */
LOCAL BOOL read_prog( CONST TS_UUID *uuid, DTPROG *p )
{
	T_JSON	root, tf, g, base, it;
	UB	*meta, *nm, *ver, *types = NULL, *id = NULL, s[32];
	SZ	size = 0;
	INT	tcap = 0;
	BOOL	ok;

	meta = knl_obj_meta(uuid, &size);
	if ( meta == NULL ) {
		return FALSE;
	}
	ok = (BOOL)( js_parse(meta, (INT)size, &root) >= E_OK
		  && js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "program", &g) >= E_OK
		  && ( id = js_dup(&g, "id") ) != NULL );
	if ( ok && id[0] == 0 ) {
		ok = FALSE;		/* an empty id names no program */
	}
	if ( !ok ) {
		if ( id != NULL ) Kfree(id);
		Kfree(meta);
		return FALSE;
	}
	swap_str(&p->id, id);
	if ( ok ) {
		p->uuid = *uuid;
		/* the program's name, whole; else the object's */
		nm = js_dup(&g, "name");
		if ( nm == NULL || nm[0] == 0 ) {
			if ( nm != NULL ) Kfree(nm);
			nm = js_dup(&root, "name");
		}
		if ( nm == NULL ) {
			nm = dt_cat("", NULL);
		}
		if ( nm == NULL ) {
			Kfree(meta);
			return FALSE;		/* said on the console */
		}
		if ( p->name != NULL && knl_strcmp((CONST char *)p->name, (CONST char *)nm) == 0 ) {
			Kfree(nm);		/* read again unchanged: the one held stays */
		} else {
			if ( p->name != NULL ) Kfree(p->name);
			p->name = nm;
		}
		p->kind = DT_PK_APP;
		if ( js_get_str(&g, "kind", s, sizeof(s)) > 0 ) {
			p->kind = same(s, "accessory") ? DT_PK_ACCESSORY
				: same(s, "utility") ? DT_PK_UTILITY
				: same(s, "command") ? DT_PK_COMMAND : DT_PK_APP;
		}
		/* the version as long as it is written; empty when there is none */
		ver = js_dup(&g, "version");
		if ( ver == NULL ) ver = dt_cat("", NULL);
		if ( ver == NULL ) {
			Kfree(meta);
			return FALSE;		/* said on the console */
		}
		swap_str(&p->version, ver);
		p->builtin = (BOOL)( js_get_bool(&g, "builtin", FALSE) && is_carried(p->id) );
		p->menu = js_get_bool(&g, "menu", FALSE);
		p->open_link = (BOOL)( js_get_str(&g, "openArg", s, sizeof(s)) > 0 && same(s, "link") );
		p->once = js_get_bool(&g, "once", FALSE);
		p->nowin = !js_get_bool(&g, "window", TRUE);

		/* the kinds of object it opens from 実行: "fileTypes": ["xtad", "tad"], every one of them */
		if ( js_get(&g, "fileTypes", &base) >= E_OK ) {
			for ( it.s = NULL; js_next(&base, &it); ) {
				UB	*w;
				ER	er;

				if ( js_type(&it) != JS_STRING ) continue;
				w = js_val_dup(&it, "fileTypes");
				if ( w == NULL ) {
					if ( types != NULL ) Kfree(types);
					Kfree(meta);
					return FALSE;	/* said on the console */
				}
				er = types_add(&types, &tcap, w);
				Kfree(w);
				if ( er < E_OK ) {
					if ( types != NULL ) Kfree(types);
					Kfree(meta);
					return FALSE;
				}
			}
		}
		if ( types == NULL ) types = dt_cat("", NULL);
		if ( types == NULL ) {
			Kfree(meta);
			return FALSE;
		}
		swap_str(&p->types, types);

		/* the ids it had before, every one, each whole */
		if ( !read_aliases(&g, p) || !read_bases(&g, p) ) {
			Kfree(meta);
			return FALSE;		/* said on the console */
		}
		/* its functions of 〈機能〉 and its sandbox: what could not be read is said on the console */
		(void)dt_func_read(p, &g);
	}
	Kfree(meta);
	return ok;
}

/* ---------------------------------------------------------------- the list */

/* The programs the box links to, read into the list */
LOCAL void read_box( void )
{
	TS_UUID	u, *lk;
	INT	n = 0, i;

	nprog = 0;
	if ( !knl_sys_find(SYSROLE_PROGS, SYSDEF_PROG_BOX, &u) ) {
		return;
	}
	/* every link of the box: asked how many, then taken */
	if ( ob_lst_lnk(&u, NULL, NULL, 0, &n) < E_OK || n <= 0 ) {
		return;
	}
	lk = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n);
	if ( lk != NULL ) {
		INT	all = 0;

		if ( ob_lst_lnk(&u, NULL, lk, n, &all) < E_OK ) all = 0;
		if ( all < n ) n = all;
		for ( i = 0; i < n; i++ ) {
			if ( !prog_room() ) {
				DLOG(APP, (UB *)"desktop: no memory for the programs past %d\n", nprog);
				break;
			}
			if ( read_prog(&lk[i], prog[nprog]) ) {
				DTPROG	*p = prog[nprog++];
				INT	k;

				/*
				 * A template nothing links to any more -- its last
				 * link taken out of a 原紙箱 -- held, so that it is
				 * not a 屑実身: 原紙集め still shows it.
				 */
				for ( k = 0; k < p->nbase; k++ ) {
					if ( knl_obj_refs(&p->base[k]) == 0 ) {
						(void)ob_lnk_obj(&p->base[k]);
					}
				}
			}
		}
		Kfree(lk);
	}
}

/* ---------------------------------------------------------------- TADjs plugins */

/*
 * A TADjs plugin is installed from the object ファイル変換 made of its
 * directory: a figure of links to what the directory held, plugin.json
 * among them as an object whose record 1 is the file, and the files of
 * its template already taken in as that TADjs object under its UUID
 * (design 18.20). Nothing is taken in by itself: the person installs
 * the plugin as a package is installed, by dropping the object on the
 * list of the 〈バージョン〉 sheet of システム環境設定 (dt_pkg_install,
 * design 18.12).
 */
/*
 * The program's metadata: what plugin.json says, as a program, and in
 * "tessronos.file" what it was installed from.
 */
LOCAL INT plugin_meta( UB *m, INT max, CONST UB *from, CONST UB *id, CONST UB *name,
		       CONST char *kind, CONST UB *ver, CONST TS_UUID *base, CONST UB *types )
{
	char	us[TS_UUID_STRLEN + 1];
	INT	n = 0;

	n = put(m, n, max, "{\"name\":\"");
	n = put_json(m, n, max, name);
	n = put(m, n, max, "\",\"relationship\":[],\"linktype\":false,"
			   "\"refCount\":1,\"recordCount\":0,\"editable\":false,"
			   "\"deletable\":false,\"readable\":true,\"maker\":\"TADjs plugin\","
			   "\"applist\":{},\"tessronos\":{\"program\":{\"id\":\"");
	n = put_json(m, n, max, id);
	n = put(m, n, max, "\",\"kind\":\"");
	n = put(m, n, max, kind);
	n = put(m, n, max, "\",\"name\":\"");
	n = put_json(m, n, max, name);
	n = put(m, n, max, "\",\"builtin\":false,\"base\":[");
	if ( base != NULL && ts_uuid_to_str(base, us, sizeof(us)) >= E_OK ) {
		n = put(m, n, max, "\"");
		n = put(m, n, max, us);
		n = put(m, n, max, "\"");
	}
	n = put(m, n, max, "]");
	if ( types != NULL && types[0] != 0 ) {
		/* what its right-button menu was offered for (contextMenu fileTypes), as 実行 offers it */
		INT	k;

		n = put(m, n, max, ",\"fileTypes\":[\"");
		for ( k = 0; types[k] != 0 && n < max - 4; k++ ) {
			if ( types[k] == ',' ) n = put(m, n, max, "\",\"");
			else m[n++] = types[k];
		}
		m[n] = 0;
		n = put(m, n, max, "\"]");
	}
	n = put(m, n, max, "},\"plugin\":{\"version\":\"");
	n = put_json(m, n, max, ver);
	n = put(m, n, max, "\"},\"file\":{\"name\":\"");
	n = put_json(m, n, max, from);
	n = put(m, n, max, "/plugin.json\",\"mediatype\":\"application/json\"}}}");
	return ( n < max - 1 ) ? n : -1;
}

/*
 * The plugin's template made the system's: a copy of the TADjs object
 * the directory brought, beside the program box and protected as the
 * system's objects are, so that what the person does with the object
 * they installed from does not touch it
 */
LOCAL ER plugin_base( CONST TS_UUID *brought, CONST T_OBPRT *prt, TS_UUID *p_base )
{
	T_OBCRE	c;
	TS_UUID	box;

	knl_memset(&c, 0, sizeof(c));
	c.prt = prt;
	if ( ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) >= E_OK ) {
		c.near = box;
	}
	return ob_cpy_obj(brought, &c, p_base);
}

LOCAL ER plugin_install( CONST TS_UUID *dir, BOOL force, ID pid, CONST TS_UUID *win,
			 TS_UUID *p_prog, UINT *p_how, UB **p_name );

/* The plugin's name, read whole, let go whatever way the install went */
EXPORT ER dt_plugin_install( CONST TS_UUID *dir, BOOL force, ID pid, CONST TS_UUID *win,
			     TS_UUID *p_prog, UINT *p_how )
{
	UB	*name = NULL;
	ER	er = plugin_install(dir, force, pid, win, p_prog, p_how, &name);

	if ( name != NULL ) Kfree(name);
	return er;
}

LOCAL ER plugin_install( CONST TS_UUID *dir, BOOL force, ID pid, CONST TS_UUID *win,
			 TS_UUID *p_prog, UINT *p_how, UB **p_name )
{
	T_JSON		root, bf, cm, it, ft, t1;
	UB		*id = NULL, *name, *type = NULL, *ver = NULL, nul[1] = { 0 }, *jf;
	UB		*types = NULL;
	INT		tcap = 0;
	UB		*j, *m, *from;
	SZ		size = 0, fl = 0;
	INT		n, mmax;
	TS_UUID		base, brought, prog, box, pj, old;
	T_OBREF		r, dr;
	CONST DTPROG	*have;
	CONST char	*kind;
	BOOL		has_base = FALSE, had = FALSE;
	T_OBCRE		c;
	T_OBPRT		prt;
	ER		er = E_OK;

	if ( dir == NULL ) {
		return E_PAR;
	}
	/* plugin.json: a file the directory held */
	if ( ob_ref_obj(dir, &dr) < E_OK || ob_fnd_lnk(dir, (CONST UB *)"plugin.json", &pj) < E_OK ) {
		return E_OBJ;
	}
	j = knl_obj_record(&pj, 1, &size);
	if ( j == NULL || size <= 0 ) {
		if ( j != NULL ) Kfree(j);
		return E_OBJ;
	}
	if ( js_parse(j, (INT)size, &root) < E_OK
	  || ( id = js_dup(&root, "id") ) == NULL || id[0] == 0
	  || ( *p_name = name = js_dup(&root, "name") ) == NULL || name[0] == 0 ) {
		if ( id != NULL ) Kfree(id);
		Kfree(j);
		return E_OBJ;
	}
	/* type and version as long as they are written, let go at the end */
	er = js_dup_opt(&root, "type", &type);
	if ( er >= E_OK ) er = js_dup_opt(&root, "version", &ver);
	if ( er < E_OK ) {
		Kfree(j);
		goto done;
	}
	/* the kinds of file its menu entries are for, lower case, each once */
	if ( js_get(&root, "contextMenu", &cm) >= E_OK ) {
		for ( it.s = NULL; js_next(&cm, &it); ) {
			if ( js_get(&it, "fileTypes", &ft) < E_OK ) continue;
			for ( t1.s = NULL; js_next(&ft, &t1); ) {
				UB	*w;

				if ( js_type(&t1) != JS_STRING ) continue;
				w = js_val_dup(&t1, "fileTypes");
				if ( w == NULL ) {
					er = E_NOMEM;
					break;
				}
				er = types_add(&types, &tcap, w);
				Kfree(w);
			}
			if ( er < E_OK ) break;
		}
	}
	if ( er < E_OK ) {
		Kfree(j);
		goto done;
	}
	if ( type == NULL ) type = nul;		/* absent: empty; nul is not let go */
	if ( ver == NULL ) ver = nul;
	kind = same(type, "base") ? "app" : same(type, "accessory") ? "accessory" : "utility";

	/* its template: the TADjs object of the directory, named by its UUID */
	if ( js_get(&root, "basefile", &bf) >= E_OK && js_type(&bf) == JS_OBJECT ) {
		char	us[TS_UUID_STRLEN + 1];
		INT	k;

		/* the file's name starts with the UUID: read whole, however long the rest is */
		jf = js_dup(&bf, "json");
		er = ( jf != NULL && knl_strlen((CONST char *)jf) >= TS_UUID_STRLEN ) ? E_OK : E_OBJ;
		for ( k = 0; er >= E_OK && k < TS_UUID_STRLEN; k++ ) us[k] = (char)jf[k];
		us[TS_UUID_STRLEN] = 0;
		if ( jf != NULL ) Kfree(jf);
		if ( er >= E_OK && ( ts_str_to_uuid(us, &brought) < E_OK || ob_ref_obj(&brought, &r) < E_OK ) ) {
			er = E_OBJ;		/* the directory did not bring it */
		}
		has_base = (BOOL)( er >= E_OK );
	}
	Kfree(j);
	if ( er < E_OK ) {
		goto done;
	}

	/* a program the system has by that id: replaced only when asked to all the same */
	have = dt_prog_find(id);
	if ( have != NULL ) {
		if ( have->builtin ) {
			er = E_PAR;		/* the desktop's own is not replaced */
			goto done;
		}
		if ( !force ) {
			if ( p_prog != NULL ) *p_prog = have->uuid;
			er = E_LIMIT;
			goto done;
		}
		had = TRUE;
		old = have->uuid;
	}
	er = dt_pkg_admin(pid, win);
	if ( er < E_OK ) {
		goto done;
	}

	dt_sys_prt(&prt);
	if ( has_base ) {
		er = plugin_base(&brought, &prt, &base);
		if ( er < E_OK ) {
			goto done;
		}
	}
	/* the directory's whole name, and room for every text of the metadata escaped (6 bytes a byte at most) */
	from = knl_ob_name(dir, &fl, &er);
	m = NULL;
	mmax = 0;
	if ( from != NULL ) {
		mmax = 1024 + 6 * (INT)( fl + 2 * knl_strlen((CONST char *)name) + knl_strlen((CONST char *)id)
					 + knl_strlen((CONST char *)ver)
					 + ( types != NULL ? knl_strlen((CONST char *)types) : 0 ) ) + 16;
		m = (UB *)Kmalloc((size_t)mmax);
	}
	if ( m == NULL ) {
		if ( from != NULL || er >= E_OK ) er = E_NOMEM;
	} else {
		n = plugin_meta(m, mmax, from, id, name, kind, ver,
				has_base ? &base : NULL, types);
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_STORAGE;
		c.sub = OB_S_FILE;
		c.json = m;
		c.jsonsz = ( n > 0 ) ? n : 0;
		c.prt = &prt;
		if ( has_base ) {
			c.near = base;			/* beside its template */
		}
		er = ( n > 0 ) ? ob_cre_obj(&c, &prog) : E_LIMIT;
		Kfree(m);
	}
	if ( from != NULL ) {
		Kfree(from);
	}
	if ( er >= E_OK ) {
		er = ( ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) >= E_OK ) ? knl_obj_link_add(&box, &prog)
										     : E_SYS;
	}
	if ( er < E_OK ) {
		if ( has_base ) (void)ob_del_obj(&base);
		goto done;
	}
	if ( had ) {
		(void)dt_prog_drop(&old);		/* the version it replaces, and its template */
	}
	dt_prog_reread();				/* the registry sees it now */
	dt_base_box_put(&prog, TRUE);
	if ( p_prog != NULL ) *p_prog = prog;
	if ( p_how != NULL ) *p_how = had ? DT_HOW_UPDATED : DT_HOW_NEW;
	DLOG(APP, (UB *)"dtprog: the plugin %s installed\n", id);
	er = E_OK;
done:
	if ( id != NULL ) Kfree(id);
	if ( type != NULL && type != nul ) Kfree(type);
	if ( ver != NULL && ver != nul ) Kfree(ver);
	if ( types != NULL ) Kfree(types);
	return er;
}

/* The box read again: what shows the accessories shows them as they are now */
EXPORT void dt_prog_reread( void )
{
	read_box();
	dt_acc_boxes_tell();
}

EXPORT BOOL dt_prog_read( CONST TS_UUID *uuid, DTPROG *p )
{
	return read_prog(uuid, p);
}

EXPORT ER dt_prog_start( void )
{
	read_box();
	DLOG(APP, (UB *)"TessronOS desktop: %d programs\n", nprog);

	return ( nprog > 0 ) ? E_OK : E_NOEXS;
}

EXPORT CONST DTPROG *dt_prog_find( CONST UB *id )
{
	INT	i, k;

	for ( i = 0; id != NULL && i < nprog; i++ ) {
		if ( same(prog[i]->id, (CONST char *)id) ) {
			return prog[i];
		}
	}
	/* no program has it now: the one that had it before */
	for ( i = 0; id != NULL && i < nprog; i++ ) {
		for ( k = 0; k < prog[i]->nalias; k++ ) {
			if ( same(prog[i]->alias[k], (CONST char *)id) ) {
				return prog[i];
			}
		}
	}
	return NULL;
}

/* Whether s, ending in 0, is the len bytes of id */
LOCAL BOOL same_n( CONST UB *s, CONST UB *id, INT len )
{
	INT	k;

	for ( k = 0; k < len && s[k] != 0 && s[k] == id[k]; k++ ) ;
	return (BOOL)( k == len && s[k] == 0 );
}

EXPORT CONST DTPROG *dt_prog_find_n( CONST UB *id, INT len )
{
	INT	i, k;

	if ( id == NULL || len <= 0 ) {
		return NULL;
	}
	for ( i = 0; i < nprog; i++ ) {
		if ( same_n(prog[i]->id, id, len) ) return prog[i];
	}
	for ( i = 0; i < nprog; i++ ) {
		for ( k = 0; k < prog[i]->nalias; k++ ) {
			if ( same_n(prog[i]->alias[k], id, len) ) return prog[i];
		}
	}
	return NULL;
}

EXPORT UB *dt_js_dup( CONST T_JSON *obj, CONST char *key )
{
	return js_dup(obj, key);
}

EXPORT UB *dt_link_app( CONST T_VOBJ *v, INT index )
{
	UB	head[64], *s;
	INT	n, m;

	if ( v == NULL ) {
		return NULL;
	}
	/* the whole length is answered whatever fits: asked again in room enough */
	n = ( index < 0 ) ? knl_obj_link_default_app(v, head, sizeof(head)) : knl_obj_link_app_id(v, index, head, sizeof(head));
	if ( n <= 0 ) {
		return NULL;
	}
	s = (UB *)Kmalloc((SZ)n + 1);
	if ( s == NULL ) {
		DLOG(APP, (UB *)"dtprog: no memory for a program id of %d bytes\n", n);
		return NULL;
	}
	if ( n < (INT)sizeof(head) ) {
		knl_memcpy(s, head, (SZ)n + 1);
		return s;
	}
	m = ( index < 0 ) ? knl_obj_link_default_app(v, s, n + 1) : knl_obj_link_app_id(v, index, s, n + 1);
	if ( m != n ) {
		Kfree(s);		/* changed meanwhile */
		return NULL;
	}
	return s;
}

/* The i-th program the registry knows, NULL past the last */
EXPORT CONST DTPROG *dt_prog_at( INT i )
{
	return ( i >= 0 && i < nprog ) ? prog[i] : NULL;
}

EXPORT CONST DTPROG *dt_prog_of( CONST TS_UUID *uuid )
{
	INT	i;

	for ( i = 0; uuid != NULL && i < nprog; i++ ) {
		if ( ts_uuid_cmp(&prog[i]->uuid, uuid) == 0 ) {
			return prog[i];
		}
	}
	return NULL;
}

/* How many programs of a kind there are (0: of every kind) */
EXPORT INT dt_prog_count( UINT kind )
{
	INT	i, n = 0;

	for ( i = 0; i < nprog; i++ ) {
		if ( kind == 0 || prog[i]->kind == kind ) n++;
	}
	return n;
}

EXPORT INT dt_prog_list( UINT kind, CONST DTPROG **out, INT max )
{
	INT	i, n = 0;

	for ( i = 0; i < nprog && n < max; i++ ) {
		if ( kind == 0 || prog[i]->kind == kind ) {
			out[n++] = prog[i];
		}
	}
	return n;
}

/* The kind of object a link points at, as fileTypes names it: "xtad", or the extension of its file */
/*
 * The kind of a file taken in, by the name it had (tessronos.file.name),
 * lower case: what follows its last dot, or the whole name when it has
 * none (makefile). FALSE for an object that is no such file.
 */
LOCAL BOOL file_kind( CONST T_VOBJ *v, UB *t, INT max )
{
	T_JSON	root, tf, f;
	UB	*meta, *name = NULL;
	SZ	size = 0;
	INT	n, i, k = 0;

	t[0] = 0;
	meta = knl_obj_meta(&v->target, &size);
	if ( meta == NULL ) return FALSE;
	if ( js_parse(meta, (INT)size, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "file", &f) >= E_OK && ( name = js_dup(&f, "name") ) != NULL
	  && ( n = (INT)knl_strlen((CONST char *)name) ) > 0 ) {
		/* after the last dot (.gitignore is gitignore), or from the start */
		for ( i = n - 1; i >= 0 && name[i] != '.'; i-- ) ;
		for ( i++; i < n && k < max - 1; i++ ) {
			t[k++] = ( name[i] >= 'A' && name[i] <= 'Z' ) ? (UB)( name[i] - 'A' + 'a' ) : name[i];
		}
		t[k] = 0;
	}
	if ( name != NULL ) Kfree(name);
	Kfree(meta);
	return (BOOL)( k > 0 );
}

LOCAL BOOL obj_type( CONST T_VOBJ *v, UB *t, INT max )
{
	T_JSON	root, tf, f;
	UB	*meta, *name = NULL;
	SZ	size = 0;
	INT	n, i, k = 0;
	T_OBREC	r[2];

	t[0] = 0;
	meta = knl_obj_meta(&v->target, &size);
	if ( meta != NULL ) {
		/* the file's name whole: its extension is what follows the last dot */
		if ( js_parse(meta, (INT)size, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
		  && js_get(&tf, "file", &f) >= E_OK && ( name = js_dup(&f, "name") ) != NULL
		  && ( n = (INT)knl_strlen((CONST char *)name) ) > 0 ) {
			for ( i = n - 1; i >= 0 && name[i] != '.'; i-- ) ;
			for ( i++; i > 0 && i < n && k < max - 1; i++ ) {
				t[k++] = ( name[i] >= 'A' && name[i] <= 'Z' ) ? (UB)( name[i] - 'A' + 'a' ) : name[i];
			}
			t[k] = 0;
		}
		if ( name != NULL ) Kfree(name);
		Kfree(meta);
		if ( k > 0 ) return TRUE;
	}
	/* an object whose record 0 is xmlTAD */
	n = knl_obj_records(&v->target, r, 2);
	if ( n > 0 && r[0].recno == 0 && r[0].rt == OB_RT_TAD ) {
		t[0] = 'x';
		t[1] = 't';
		t[2] = 'a';
		t[3] = 'd';
		t[4] = 0;
		return TRUE;
	}
	return FALSE;
}

LOCAL BOOL has_type( CONST UB *types, CONST UB *t )
{
	INT	i = 0, k;

	while ( types[i] != 0 ) {
		for ( k = 0; t[k] != 0 && types[i + k] == t[k]; k++ ) ;
		if ( t[k] == 0 && ( types[i + k] == ',' || types[i + k] == 0 ) ) return TRUE;
		while ( types[i] != 0 && types[i] != ',' ) i++;
		if ( types[i] == ',' ) i++;
	}
	return FALSE;
}

/* One entry more, unless the program is in the list already: its place, or -1 */
LOCAL INT app_put( DTAPP *out, INT max, INT *n, CONST UB *id, CONST UB *raw, CONST UB *name, BOOL listed )
{
	INT	i;

	for ( i = 0; i < *n; i++ ) {
		if ( same(out[i].id, (CONST char *)id) ) return i;
	}
	if ( *n >= max ) return -1;
	/* each whole */
	out[i].name = dt_cat(( name != NULL ) ? (CONST char *)name : "", NULL);
	out[i].id = dt_cat((CONST char *)id, NULL);
	out[i].raw = dt_cat(( raw != NULL ) ? (CONST char *)raw : "", NULL);
	if ( out[i].name == NULL || out[i].id == NULL || out[i].raw == NULL ) {
		if ( out[i].name != NULL ) Kfree(out[i].name);
		if ( out[i].id != NULL ) Kfree(out[i].id);
		if ( out[i].raw != NULL ) Kfree(out[i].raw);
		return -1;		/* said on the console */
	}
	out[i].listed = listed;
	out[i].own = FALSE;
	(*n)++;
	return i;
}

EXPORT void dt_app_free( DTAPP *a, INT n )
{
	INT	i;

	if ( a == NULL ) {
		return;
	}
	for ( i = 0; i < n; i++ ) {
		if ( a[i].name != NULL ) Kfree(a[i].name);
		if ( a[i].id != NULL ) Kfree(a[i].id);
		if ( a[i].raw != NULL ) Kfree(a[i].raw);
	}
	Kfree(a);
}

EXPORT void dt_prog_clear( DTPROG *p )
{
	if ( p != NULL && p->id != NULL ) {
		Kfree(p->id);
		p->id = NULL;
	}
	if ( p != NULL ) {
		aliases_free(p->alias, p->nalias);
		p->alias = NULL;
		p->nalias = 0;
		if ( p->base != NULL ) Kfree(p->base);
		p->base = NULL;
		p->nbase = 0;
	}
	if ( p != NULL && p->name != NULL ) {
		Kfree(p->name);
		p->name = NULL;
	}
	if ( p != NULL && p->version != NULL ) {
		Kfree(p->version);
		p->version = NULL;
	}
	if ( p != NULL && p->types != NULL ) {
		Kfree(p->types);
		p->types = NULL;
	}
	dt_func_clear(p);
}

/* Whether a 固有データ holds a link (a TACL 付箋 of a script, not only a seal) */
LOCAL BOOL link_has( CONST UB *d, SZ n )
{
	SZ	i;

	for ( i = 0; i + 5 <= n; i++ ) {
		if ( d[i] == '<' && d[i + 1] == 'l' && d[i + 2] == 'i' && d[i + 3] == 'n' && d[i + 4] == 'k' ) return TRUE;
	}
	return FALSE;
}

/* The name of the tacl entry of a link's own applist, whole (Kmalloc); NULL none */
LOCAL UB *link_apl_name( CONST T_VOBJ *v )
{
	UB	*j, *nm = NULL;
	SZ	i, k = 0, n = (SZ)v->vapplist_len;
	T_JSON	root, e;

	j = (UB *)Kmalloc(n + 1);
	if ( j == NULL ) return NULL;
	for ( i = 0; i < n; ) {
		if ( i + 5 < n && v->vapplist[i] == '&' && v->vapplist[i + 1] == 'q' && v->vapplist[i + 2] == 'u'
		  && v->vapplist[i + 3] == 'o' && v->vapplist[i + 4] == 't' && v->vapplist[i + 5] == ';' ) {
			j[k++] = '"';
			i += 6;
		} else {
			j[k++] = v->vapplist[i++];
		}
	}
	j[k] = 0;
	if ( js_parse(j, (INT)k, &root) >= E_OK && js_get(&root, TACL_APP_ID, &e) >= E_OK ) {
		nm = (UB *)Kmalloc(k + 1);
		if ( nm != NULL && js_get_str(&e, "name", nm, (INT)k + 1) <= 0 ) nm[0] = 0;
	}
	Kfree(j);
	return nm;
}

EXPORT INT dt_app_list( CONST T_VOBJ *v, DTAPP *out, INT max, INT *p_dflt )
{
	UB		**names = NULL, *id, *dflt, t[16];
	CONST DTPROG	*p;
	INT		na, i, n = 0;

	if ( p_dflt != NULL ) *p_dflt = -1;
	if ( v == NULL ) return 0;
	na = knl_obj_link_napps(v);
	if ( na < 0 ) na = 0;
	if ( out == NULL ) return na + nprog;

	/* the applist, each name as the system has the program */
	names = ( na > 0 ) ? knl_obj_link_apps(v, &na) : NULL;
	if ( names == NULL ) na = 0;
	for ( i = 0; i < na; i++ ) {
		id = dt_link_app(v, i);
		if ( id == NULL ) continue;
		p = dt_prog_find(id);
		/* an entry with no name of its own (a file taken in) is shown by the program's: none, when the system has no such program */
		if ( p == NULL && ( names[i] == NULL || names[i][0] == 0 ) ) {
			Kfree(id);
			continue;
		}
		/* a TACL 付箋 is listed by its own name (the script it runs), not as the program */
		if ( p != NULL && same(p->id, TACL_APP_ID) && names[i] != NULL && names[i][0] != 0 ) {
			(void)app_put(out, max, &n, p->id, id, names[i], TRUE);
		} else {
			(void)app_put(out, max, &n, ( p != NULL ) ? p->id : id, id, ( p != NULL ) ? p->name : names[i],
				      TRUE);
		}
		Kfree(id);
	}
	knl_obj_apps_free(names, na);

	/*
	 * A TACL 付箋 the link has of its own (付箋指定's この仮身だけに付ける):
	 * listed with the object's programs, by its name, when the object's
	 * applist has none
	 */
	if ( v->vapplist != NULL && v->vapplist_len > 0 && n < max ) {
		SZ	dl = 0;
		UB	*d = knl_obj_app_data(&v->target, v->vapplist, (CONST UB *)TACL_APP_ID, &dl);
		UB	*od = ( d != NULL ) ? knl_obj_app_data(&v->target, NULL, (CONST UB *)TACL_APP_ID, NULL) : NULL;
		BOOL	there = FALSE;

		for ( i = 0; i < n && !there; i++ ) there = same(out[i].id, TACL_APP_ID);
		if ( d != NULL && od == NULL && !there && ( p = dt_prog_find((CONST UB *)TACL_APP_ID) ) != NULL
		  && link_has(d, dl) ) {
			UB	*nm = link_apl_name(v);
			INT	at = app_put(out, max, &n, p->id, (CONST UB *)TACL_APP_ID,
					     ( nm != NULL && nm[0] != 0 ) ? nm : p->name, TRUE);

			if ( at >= 0 ) out[at].own = TRUE;
			if ( nm != NULL ) Kfree(nm);
		}
		if ( d != NULL ) Kfree(d);
		if ( od != NULL ) Kfree(od);
	}

	/*
	 * An object that names no program (a file taken in): what opens an
	 * object of its kind. One that names any keeps to what it names, so
	 * that 機能付箋 are what its template or the person chose.
	 */
	if ( n == 0 && obj_type(v, t, sizeof(t)) ) {
		for ( i = 0; i < nprog; i++ ) {
			if ( prog[i]->types[0] == 0 || !has_type(prog[i]->types, t) ) continue;
			(void)app_put(out, max, &n, prog[i]->id, (CONST UB *)"", prog[i]->name, FALSE);
		}
	} else if ( n > 0 && file_kind(v, t, sizeof(t)) ) {
		/*
		 * A file taken in whose applist names a program (a text file
		 * names 基本文章編集): the programs for its kind too, after
		 * those, so that a source file can be opened in コード編集.
		 * The applist's program stays the one a double click opens.
		 */
		for ( i = 0; i < nprog; i++ ) {
			if ( prog[i]->types[0] == 0 || !has_type(prog[i]->types, t) ) continue;
			(void)app_put(out, max, &n, prog[i]->id, (CONST UB *)"", prog[i]->name, FALSE);
		}
	}

	if ( p_dflt != NULL && ( dflt = dt_link_app(v, -1) ) != NULL ) {
		CONST UB	*want;

		p = dt_prog_find(dflt);
		want = ( p != NULL ) ? p->id : dflt;
		for ( i = 0; i < n && *p_dflt < 0; i++ ) {
			if ( same(out[i].id, (CONST char *)want) ) *p_dflt = i;
		}
		Kfree(dflt);
	}
	/* one that names none: the program of its kind a double click opens it with */
	if ( p_dflt != NULL && *p_dflt < 0 && n > 0 && !out[0].listed && ( p = dt_kind_prog(v) ) != NULL ) {
		for ( i = 0; i < n && *p_dflt < 0; i++ ) {
			if ( same(out[i].id, (CONST char *)p->id) ) *p_dflt = i;
		}
	}
	return n;
}

/*
 * What the system holds that no record links to: the システム箱, which
 * links to every box of the system, and the templates of the programs
 */
EXPORT INT dt_prog_roots( TS_UUID *ids, INT max )
{
	INT	i, k, n = 0;

	if ( n < max && ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &ids[n]) >= E_OK ) n++;
	for ( i = 0; i < nprog; i++ ) {
		for ( k = 0; k < prog[i]->nbase && n < max; k++ ) {
			ids[n++] = prog[i]->base[k];
		}
	}
	return n;
}

/* The name a template is shown by: its program's; NULL for what is not one */
EXPORT CONST char *dt_prog_base_name( CONST TS_UUID *target )
{
	INT	i, k;

	for ( i = 0; i < nprog; i++ ) {
		for ( k = 0; k < prog[i]->nbase; k++ ) {
			if ( ts_uuid_cmp(&prog[i]->base[k], target) == 0 ) {
				return (CONST char *)prog[i]->name;
			}
		}
	}
	return NULL;
}

/* Whether target is a template of a program that names two or more (tacl's TACL台本 and お回し) */
EXPORT BOOL dt_prog_base_many( CONST TS_UUID *target )
{
	INT	i, k;

	for ( i = 0; i < nprog; i++ ) {
		for ( k = 0; k < prog[i]->nbase; k++ ) {
			if ( ts_uuid_cmp(&prog[i]->base[k], target) == 0 ) {
				return (BOOL)( prog[i]->nbase >= 2 );
			}
		}
	}
	return FALSE;
}

/* ---------------------------------------------------------------- the system's 原紙箱 */

/* The 原紙箱 システム links to as the system's (SYSROLE_BASES): FALSE when there is none */
EXPORT BOOL dt_base_box( TS_UUID *p_box )
{
	return knl_sys_find(SYSROLE_BASES, NULL, p_box);
}

/*
 * A program's templates linked from the system's 原紙箱 (add), as
 * installing it puts them there, or the links to them taken out of it
 * (as it is deleted). Links to them in other boxes are the person's and
 * stay. The templates are held by the hold installing gave them, not by
 * these links: taking a link out of a 原紙箱 leaves the template, for
 * 原紙集め to show.
 */
EXPORT void dt_base_box_put( CONST TS_UUID *prog, BOOL add )
{
	DTPROG	*p;
	TS_UUID	box;
	INT	k;
	ER	er;

	if ( prog == NULL || !dt_base_box(&box) ) {
		return;
	}
	p = (DTPROG *)Kcalloc(1, sizeof(DTPROG));
	if ( p == NULL ) {
		return;
	}
	if ( read_prog(prog, p) && p->kind == DT_PK_APP ) {
		for ( k = 0; k < p->nbase; k++ ) {
			er = add ? knl_obj_link_add(&box, &p->base[k]) : knl_obj_link_del(&box, &p->base[k]);
			DLOG(APP, (UB *)"dtprog: template %d of %s %s the 原紙箱 (%d)\n",
				  k, p->id, add ? "linked from" : "taken out of", (INT)er);
		}
	}
	dt_prog_clear(p);
	Kfree(p);
}

/*
 * An object made by the person from a template (tmpl): made the
 * person's, and, when the template is the 原紙箱 program's own, the new
 * 原紙箱 given links to the templates the system's 原紙箱 links to now,
 * in its order and laid out as knl_obj_links_set lays a box (closed,
 * as wide as the name, LINK_GAP below the one before). A box of the
 * person's starts with what the system has, an application installed
 * later included; a ユーザ原紙 that is a 原紙箱 is copied as it is.
 */
/*
 * The place an object made from a template keeps is the template's, as
 * every other thing of its metadata is. Where a window stands at that
 * very corner now -- the system's 原紙箱, beside which a 原紙箱 made from
 * its template is opened, keeps the template's place -- the new object
 * keeps a place a step down and across, so that its window does not
 * hide the other when it is opened.
 */
#define MADE_STEP	28
#define MADE_STEPS	8

LOCAL void made_place( CONST TS_UUID *made )
{
	T_DPRECT	r;
	T_WMWIN		w;
	INT		*wids, n, i, k;
	BOOL		over = TRUE, moved = FALSE;

	if ( om_store_window(made, &r) < E_OK ) {
		return;				/* no place of its own: it opens where a new window opens */
	}
	n = dt_wins(&wids);			/* every window, however many are open */
	for ( k = 0; k < MADE_STEPS && over; k++ ) {
		over = FALSE;
		for ( i = 0; i < n && !over; i++ ) {
			over = (BOOL)( wm_ref(wids[i], &w) >= E_OK && ( w.attr & WM_ATTR_POPUP ) == 0
				       && w.outer.left == r.left && w.outer.top == r.top );
		}
		if ( over ) {
			r.left += MADE_STEP;
			r.right += MADE_STEP;
			r.top += MADE_STEP;
			r.bottom += MADE_STEP;
			moved = TRUE;
		}
	}
	if ( wids != NULL ) Kfree(wids);
	if ( moved ) {
		(void)om_store_set_window(made, &r);
		DLOG(APP, (UB *)"dtprog: made from a template, kept at %d,%d beside the window there\n",
			  (INT)r.left, (INT)r.top);
	}
}

EXPORT void dt_template_made( CONST TS_UUID *tmpl, CONST TS_UUID *made )
{
	CONST DTPROG	*bb;
	TS_UUID		box, *ids = NULL;
	T_TAD		*doc = NULL;
	T_VOBJ		v = { .recno = 0 };
	UB		*rec;
	SZ		size = 0;
	INT		i, k, n = 0, all;
	ER		er;

	(void)knl_obj_set_maker(made);
	made_place(made);
	if ( ts_str_to_uuid(SYSDEF_PROG_BASEBOX, &box) < E_OK
	  || ( bb = dt_prog_of(&box) ) == NULL ) {
		return;
	}
	for ( k = 0; k < bb->nbase && ts_uuid_cmp(&bb->base[k], tmpl) != 0; k++ ) ;
	if ( k == bb->nbase || !dt_base_box(&box) || ts_uuid_cmp(&box, made) == 0 ) {
		return;
	}
	rec = knl_obj_record(&box, 0, &size);
	if ( rec == NULL ) {
		return;
	}
	er = tad_parse(rec, size, NULL, &doc);
	Kfree(rec);
	if ( er < E_OK || doc == NULL ) {
		return;
	}
	tad_vobj_init(&v);
	all = tad_lnk_count(doc);
	ids = ( all > 0 ) ? (TS_UUID *)Kcalloc((size_t)all, sizeof(TS_UUID)) : NULL;
	for ( i = 0; ids != NULL && i < all; i++ ) {
		if ( tad_lnk_get(doc, i, &v) >= E_OK ) {
			ids[n++] = v.target;
		}
	}
	tad_vobj_clear(&v);
	tad_free(doc);
	er = ( n > 0 ) ? knl_obj_links_set(made, ids, n) : E_OK;
	if ( ids != NULL ) Kfree(ids);
	DLOG(APP, (UB *)"dtprog: new 原紙箱 given the system's %d templates (%d)\n", n, (INT)er);
}

/* ---------------------------------------------------------------- running one */

/*
 * A process is started by a task of its own, not by the desktop's.
 * Making it reads the whole program into the new space, and a large
 * program (the browser is over 100MB) takes seconds to read from an SD
 * card; the desktop's task is the one that follows the pointer and
 * moves the windows, and would stand still for all that time. The
 * desktop hands the start over and goes on; the starter makes the
 * process object, answers the process that asked for it when one did,
 * and says on the message line when the program could not be started.
 * One starter takes the starts in the order they were asked for.
 */
#define START_QLEN	8		/* starts waiting for the starter */
#define START_PRI	21		/* just below the desktop, which has input to follow */
#define START_STKSZ	(32 * 1024)

typedef struct {
	TS_UUID	prog;			/* the program object */
	T_PRCOPEN arg;			/* the object to open, when has_arg, and the link it was opened from */
	BOOL	has_arg;
	BOOL	link_arg;		/* the program is given all of arg (openArg "link"), not the object alone */
	TS_UUID	reply;			/* where to answer; 0 for nobody */
	UINT	seq;
	SZ	anssz;			/* how much of a T_DTANS the asker reads */
	BOOL	with_er;		/* the answer says whether the start failed */
	UINT	ticket;			/* of the person's act that asked for it, 0 none */
	UINT	rgroup, rank;		/* of a group opened together (dt_prog_rank), 0 none */
	struct watchent	*watch;		/* its place in the watched starts; NULL not watched */
	struct openent	*opening;	/* its place in the objects being opened; NULL none */
	INT	info;			/* a 管理情報 started: its place in dtinfo.c's table, from 1; 0 none */
	UB	*name;			/* the program, for the message line, whole (Kmalloc); NULL none */
	SZ	rawsz;			/* a start-up argument of the program's own (dt_prog_run_arg), 0 none */
	UB	*raw;			/* (Kmalloc) */
	UB	*data;			/* the 固有データ given after arg (Kmalloc); NULL none */
	SZ	datalen;
	UINT	sbx;			/* the groups shut out of the process before its first instruction (TS_SBX_*), 0 none */
	INT	fn_wid, fn_call;	/* started for the call fn_call of 〈機能〉 on window fn_wid, 0 not */
} DTSTART;

/* What a start holds let go, once it is over: whoever has the DTSTART then */
LOCAL void start_free( DTSTART *s )
{
	if ( s->raw != NULL ) Kfree(s->raw);
	if ( s->data != NULL ) Kfree(s->data);
	if ( s->name != NULL ) Kfree(s->name);
	s->raw = s->data = s->name = NULL;
	s->rawsz = s->datalen = 0;
}

LOCAL ID	start_mbf = 0;
LOCAL ID	start_tsk = 0;

/*
 * What the desktop opened by itself as it started (auto_open), watched
 * until each process has shown its first picture or has ended: the
 * start is over then (dt_prog_settled). Each start has its own place,
 * given as it is asked; the task that starts it fills it in.
 */
typedef struct watchent {
	struct watchent	*next;
	TS_UUID		proc;		/* the process; 0 for a start that failed */
	UINT		done;		/* proc is filled in */
} WATCHENT;

LOCAL BOOL	watch_on = FALSE;		/* the starts asked now are watched */
LOCAL INT	watch_asked = 0;		/* of the desktop's task */
LOCAL WATCHENT	*watch_head, *watch_tail;	/* in the order asked: only the desktop's task adds, a start's place is filled by the starter */

EXPORT void dt_prog_watch( BOOL on )
{
	watch_on = on;
}

/*
 * The starts asked now are of a group of windows opened together, at
 * this place in it (auto_open): the window each process puts up first
 * takes that place among the group's (wm_set_rank). 0 ends it.
 */
LOCAL UINT	rank_group = 0, rank_place = 0;

EXPORT void dt_prog_rank( UINT group, UINT rank )
{
	rank_group = group;
	rank_place = rank;
}

/*
 * Objects being opened in a process's window. A program started on an
 * object takes a while to put its window up (the start is the
 * starter's, and a large program is read in for seconds), and until it
 * has, no window says it shows the object (wm_obj_showing). An open
 * asked for in that time -- a double click done twice quickly, 実行
 * chosen while the first is still starting -- finds the object here and
 * starts nothing: one object is open in one window of each session (an
 * entry is the session's it was opened for, as wm_obj_showing looks
 * among the windows of the session the desktop works for). An entry is
 * forgotten when the start failed, when the process has ended, and once
 * the process has shown a window, which says what it shows from then on.
 *
 * The desktop's task takes a free place and asks the start; the starter
 * says how the start went (OP_STARTED with the process, or OP_FAILED);
 * the desktop's task alone frees the place again. The state is read and
 * written with __atomic, the process written before OP_STARTED is.
 */
#define OP_FREE		0
#define OP_STARTING	1		/* handed to the starter */
#define OP_STARTED	2		/* the process is there */
#define OP_FAILED	3

typedef struct openent {
	struct openent	*next;
	UINT		state;
	TS_UUID		obj;
	TS_UUID		proc;
	UINT		keys;		/* asked again: the ticket of that act (wm_act_ticket), 0 none */
	ID		ses;		/* the session it is opened for: one object is open in one window of each */
} OPENENT;

/* A place is kept once made and used again when it is free, so the table is as long as the most opened at once */
LOCAL OPENENT	*opening_head;

/* A place taken for an object about to be opened: NULL for no memory */
LOCAL OPENENT *opening_take( CONST TS_UUID *obj )
{
	OPENENT	*e;

	for ( e = opening_head; e != NULL; e = e->next ) {
		if ( __atomic_load_n(&e->state, __ATOMIC_ACQUIRE) == OP_FREE ) {
			break;
		}
	}
	if ( e == NULL ) {
		e = (OPENENT *)Kcalloc(1, sizeof(OPENENT));
		if ( e == NULL ) {
			DLOG(APP, (UB *)"TessronOS desktop: no memory to watch an object being opened\n");
			return NULL;
		}
		e->next = opening_head;
		opening_head = e;
	}
	e->obj = *obj;
	e->keys = 0;
	e->ses = knl_ses_of(0);
	__atomic_store_n(&e->state, OP_STARTING, __ATOMIC_RELEASE);
	return e;
}

/* Whether a place still stands for an object being opened; freed when not */
LOCAL BOOL opening_stands( OPENENT *e )
{
	UINT	st = __atomic_load_n(&e->state, __ATOMIC_ACQUIRE);
	ID	pid;

	if ( st == OP_FREE || st == OP_STARTING ) {
		return (BOOL)( st == OP_STARTING );
	}
	if ( st == OP_STARTED ) {
		pid = knl_prc_of_uuid(&e->proc);
		if ( pid > 0 && !wm_prc_drawn(pid) ) {
			return TRUE;
		}
		/*
		 * Asked to be opened again while it was being started: the
		 * press of that ask came after the one the start carried, so
		 * the window is given the keys here, unless the person has
		 * gone on to something else since
		 */
		if ( pid > 0 && e->keys != 0 && wm_act_good(e->keys) ) {
			ID	was = knl_ses_work(e->ses);	/* the window among that session's */
			INT	wid = wm_obj_showing(&e->obj);

			(void)knl_ses_work(was);
			if ( wid > 0 ) {
				wm_raise(wid);
				(void)wm_focus(wid);
				wm_update();
			}
		}
	}
	__atomic_store_n(&e->state, OP_FREE, __ATOMIC_RELEASE);
	return FALSE;
}

EXPORT BOOL dt_prog_opening( CONST TS_UUID *obj )
{
	OPENENT	*e;
	BOOL	is = FALSE;
	ID	sid = knl_ses_of(0);

	/* in the session the desktop works for: another person's open does not keep this one from opening it */
	for ( e = opening_head; e != NULL; e = e->next ) {
		if ( opening_stands(e) && e->ses == sid && ts_uuid_cmp(&e->obj, obj) == 0 ) {
			is = TRUE;
		}
	}
	return is;
}

EXPORT void dt_prog_opening_keys( CONST TS_UUID *obj )
{
	OPENENT	*e;
	ID	sid = knl_ses_of(0);

	for ( e = opening_head; e != NULL; e = e->next ) {
		if ( opening_stands(e) && e->ses == sid && ts_uuid_cmp(&e->obj, obj) == 0 ) {
			e->keys = ( dt_opens_quiet > 0 ) ? 0 : wm_act_ticket();
		}
	}
}

EXPORT void dt_prog_opening_poll( void )
{
	OPENENT	*e;

	for ( e = opening_head; e != NULL; e = e->next ) {
		(void)opening_stands(e);
	}
}

/*
 * TRUE once every start watched is done and its process has shown what
 * it drew in a window of its own (wm_prc_drawn) or is gone; *p_drawn
 * and *p_gone say how many of each, *p_all how many were watched
 */
EXPORT BOOL dt_prog_settled( INT *p_drawn, INT *p_gone, INT *p_all )
{
	TS_UUID		none;
	INT		n = 0, drawn = 0, gone = 0;
	ID		pid;
	WATCHENT	*e;

	knl_memset(&none, 0, sizeof(none));
	for ( e = watch_head; e != NULL; e = e->next ) {
		if ( __atomic_load_n(&e->done, __ATOMIC_ACQUIRE) == 0 ) {
			break;
		}
		pid = ( ts_uuid_cmp(&e->proc, &none) != 0 ) ? knl_prc_of_uuid(&e->proc) : 0;
		if ( pid <= 0 ) {
			gone++;
		} else if ( wm_prc_drawn(pid) ) {
			drawn++;
		} else {
			break;
		}
		n++;
	}
	*p_drawn = drawn;
	*p_gone = gone;
	*p_all = watch_asked;
	/* over once every start watched is up, and none is to be asked any more */
	return (BOOL)( n == watch_asked && !watch_on );
}

/*
 * The watch let go of as the session ends: the next start counts what
 * it opens from nothing. A place a starter has not filled in yet stays,
 * since the starter still writes into it; the rest are freed.
 */
EXPORT void dt_prog_watch_reset( void )
{
	WATCHENT	*e, *next, *head = NULL, *tail = NULL;
	INT		left = 0;

	watch_on = FALSE;
	for ( e = watch_head; e != NULL; e = next ) {
		next = e->next;
		if ( __atomic_load_n(&e->done, __ATOMIC_ACQUIRE) == 0 ) {
			e->next = NULL;
			if ( tail != NULL ) tail->next = e;
			else head = e;
			tail = e;
			left++;
		} else {
			Kfree(e);
		}
	}
	watch_head = head;
	watch_tail = tail;
	watch_asked = left;
}

/* The answer the next start takes over (dt_prog_reply) */
LOCAL struct {
	BOOL	on;
	BOOL	taken;
	TS_UUID	reply;
	UINT	seq;
	SZ	size;
	BOOL	with_er;
} start_reply;

EXPORT void dt_prog_reply( CONST TS_UUID *reply, UINT seq, SZ size, BOOL with_er )
{
	knl_memset(&start_reply, 0, sizeof(start_reply));
	if ( reply != NULL ) {
		start_reply.on = TRUE;
		start_reply.reply = *reply;
		start_reply.seq = seq;
		start_reply.size = size;
		start_reply.with_er = with_er;
	}
}

EXPORT BOOL dt_prog_reply_taken( void )
{
	return start_reply.taken;
}

/*
 * The process object made from the program, given the object to open:
 * its UUID as the start-up argument, or, for a program that asks for it,
 * the link it was opened from after it (T_PRCOPEN)
 */
LOCAL ER start_now( CONST DTSTART *s, TS_UUID *pu )
{
	T_OBCRE	c;
	UB	*arg = NULL;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = s->prog;
	if ( s->rawsz > 0 ) {
		c.arg = s->raw;
		c.argsz = s->rawsz;
	} else if ( s->has_arg && s->link_arg && s->data != NULL && s->datalen > 0 ) {
		/* the link, and after it the 固有データ as long as it is, ending in 0 (dt_prcopen_data) */
		SZ	size = (SZ)sizeof(T_PRCOPEN) + s->datalen + 1;

		arg = (UB *)Kmalloc((size_t)size);
		if ( arg == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(arg, &s->arg, sizeof(T_PRCOPEN));
		knl_memcpy(arg + sizeof(T_PRCOPEN), s->data, s->datalen);
		arg[size - 1] = 0;
		c.arg = arg;
		c.argsz = size;
	} else if ( s->has_arg ) {
		c.arg = &s->arg;
		c.argsz = s->link_arg ? sizeof(s->arg) : sizeof(s->arg.target);
	}
	knl_ob_act_arm(s->ticket);
	knl_ob_rank_arm(s->rgroup, s->rank);
	if ( s->sbx != 0 ) knl_prc_sbx_arm(s->sbx);
	er = ob_cre_obj(&c, pu);
	if ( s->sbx != 0 ) knl_prc_sbx_arm(0);
	knl_ob_rank_arm(0, 0);
	knl_ob_act_arm(0);
	if ( arg != NULL ) Kfree(arg);
	return er;
}

/*
 * A start done: the asker answered with the process, and a start that
 * failed told on the message line and the console, unless the answer
 * already says so to the one who asked.
 */
LOCAL void start_done( CONST DTSTART *s, ER er, CONST TS_UUID *pu )
{
	T_DTANS	an;
	TS_UUID	none;
	BOOL	asked;

	knl_memset(&none, 0, sizeof(none));
	asked = (BOOL)( ts_uuid_cmp(&s->reply, &none) != 0 );
	if ( asked ) {
		knl_memset(&an, 0, sizeof(an));
		an.seq = s->seq;
		an.er = s->with_er ? er : E_OK;
		if ( er >= E_OK && pu != NULL ) {
			an.proc = *pu;
		}
		dt_answer(&s->reply, &an, s->anssz);
	}
	if ( er < E_OK && !( asked && s->with_er ) ) {
		CONST char	*pn = ( s->name != NULL ) ? (CONST char *)s->name : "プログラム";
		UB		*msg = dt_cat(pn, "を起動できませんでした", NULL);	/* the line shows what fits */

		(void)wm_msg_put(( msg != NULL ) ? (CONST char *)msg : "プログラムを起動できませんでした");
		if ( msg != NULL ) Kfree(msg);
		DLOG(APP, (UB *)"TessronOS desktop: %s not started (%d)\n", pn, (INT)er);
	}
	if ( s->watch != NULL ) {
		if ( er >= E_OK && pu != NULL ) {
			s->watch->proc = *pu;
		}
		__atomic_store_n(&s->watch->done, 1, __ATOMIC_RELEASE);
	}
	if ( s->info > 0 ) {
		dt_info_started(s->info, er, pu);
	}
	if ( s->fn_call > 0 && er < E_OK ) {
		knl_wmfunc_drop(s->fn_wid, s->fn_call, er);	/* said on the message line above */
	}
	if ( s->opening != NULL ) {
		if ( er >= E_OK && pu != NULL ) {
			s->opening->proc = *pu;
			__atomic_store_n(&s->opening->state, OP_STARTED, __ATOMIC_RELEASE);
		} else {
			__atomic_store_n(&s->opening->state, OP_FAILED, __ATOMIC_RELEASE);
		}
	}
}

LOCAL void start_task( INT stacd, void *exinf )
{
	DTSTART	s;
	TS_UUID	pu;
	ER	er;

	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		if ( tk_rcv_mbf(start_mbf, &s, TMO_FEVR) != (INT)sizeof(s) ) {
			continue;
		}
		knl_memset(&pu, 0, sizeof(pu));
		er = start_now(&s, &pu);
		start_done(&s, er, &pu);
		start_free(&s);
	}
}

/* The starter, made the first time it is wanted; FALSE when it cannot be */
LOCAL BOOL starter( void )
{
	T_CMBF	cmbf;
	T_CTSK	ctsk;
	ID	id;

	if ( start_tsk > 0 ) {
		return TRUE;
	}
	if ( start_mbf <= 0 ) {
		knl_memset(&cmbf, 0, sizeof(cmbf));
		cmbf.mbfatr = TA_TFIFO;
		cmbf.bufsz = (SZ)( START_QLEN * ( sizeof(DTSTART) + sizeof(W) ) );
		cmbf.maxmsz = (INT)sizeof(DTSTART);
		id = tk_cre_mbf(&cmbf);
		if ( id <= 0 ) {
			return FALSE;
		}
		start_mbf = id;
	}
	knl_memset(&ctsk, 0, sizeof(ctsk));
	ctsk.tskatr = TA_HLNG | TA_RNG0;
	ctsk.task = (FP)start_task;
	ctsk.itskpri = START_PRI;
	ctsk.stksz = START_STKSZ;
	id = tk_cre_tsk(&ctsk);
	if ( id <= 0 ) {
		return FALSE;
	}
	if ( tk_sta_tsk(id, 0) < E_OK ) {
		tk_del_tsk(id);
		return FALSE;
	}
	start_tsk = id;
	return TRUE;
}

/*
 * A process started from the program: handed to the starter, or started
 * here when there is none. from and v, when given, are the window of the
 * desktop's and the link in it the object was opened from. opens: the
 * process is to show the object arg in its window, which is kept in
 * opening until it does.
 */
LOCAL UB	*raw_next = NULL;		/* the argument dt_prog_run_arg gives the next start (Kmalloc) */
LOCAL SZ	raw_next_sz = 0;

LOCAL INT	start_info = 0;		/* the place of the 管理情報 dt_prog_start_info starts */
LOCAL UINT	sbx_next = 0;		/* what dt_prog_run_func gives the next start */
LOCAL INT	fn_wid_next = 0, fn_call_next = 0;

/*
 * 固有データ (design 11.3). The system does not read it: it is the
 * string "data" of the applist entry of the program started, given to
 * the program as it is, as long as it is (after T_PRCOPEN). A link's own
 * entry comes before the object's, as a link fixed to its program does;
 * whether it is fixed does not matter.
 */
LOCAL UB	*data_next = NULL;		/* dt_prog_data_next's, for the next start (Kmalloc) */
LOCAL SZ	data_next_len = 0;
LOCAL BOOL	data_next_on = FALSE;

EXPORT UB *dt_prog_data( CONST DTPROG *p, CONST TS_UUID *target, CONST UB *link_applist, SZ *p_len )
{
	UB	*d;
	INT	i;

	*p_len = 0;
	if ( p == NULL ) {
		return NULL;
	}
	d = knl_obj_app_data(target, link_applist, p->id, p_len);
	for ( i = 0; d == NULL && i < p->nalias; i++ ) {
		d = knl_obj_app_data(target, link_applist, p->alias[i], p_len);
	}
	if ( d == NULL ) {
		*p_len = 0;
	}
	return d;
}

EXPORT ER dt_prog_data_next( BOOL on, CONST UB *data, SZ len )
{
	if ( data_next != NULL ) {
		Kfree(data_next);
		data_next = NULL;
	}
	data_next_len = 0;
	data_next_on = on;
	if ( on && data != NULL ) {
		data_next = (UB *)Kmalloc((size_t)( len + 1 ));
		if ( data_next == NULL ) {
			data_next_on = FALSE;
			return E_NOMEM;
		}
		knl_memcpy(data_next, data, len);
		data_next[len] = 0;
		data_next_len = len;
	}
	return E_OK;
}

/* The data dt_prog_data_next gave, taken: FALSE when none was given */
EXPORT BOOL dt_prog_data_take( UB **p_data, SZ *p_len )
{
	if ( !data_next_on ) {
		*p_data = NULL;
		*p_len = 0;
		return FALSE;
	}
	*p_data = data_next;
	*p_len = data_next_len;
	data_next = NULL;
	data_next_len = 0;
	data_next_on = FALSE;
	return TRUE;
}

/*
 * What this file's variables alone point at, let go as 強制終了 starts
 * the desktop again (desktop.h). The desktop's task and the starter are
 * dormant or deleted by now, so nobody adds to the lists, fills in a
 * place or reads the queue any more, and every entry goes, a start's
 * place not filled in yet among them. The starts still waiting in the
 * starter's queue hold memory of their own, freed as the starter would
 * have; the queue itself was made by the desktop's task, which owns no
 * kernel object (the core deletes nothing with it), so it is deleted
 * here. Only a start the starter had taken out when it was stopped is
 * lost with its stack.
 */
EXPORT void dt_prog_release( void )
{
	WATCHENT	*w, *wn;
	OPENENT		*o, *on;
	DTSTART		s;
	INT		nw = 0, no = 0, ns = 0, np;

	if ( start_mbf > 0 ) {
		while ( tk_rcv_mbf(start_mbf, &s, TMO_POL) == (INT)sizeof(s) ) {
			start_free(&s);
			ns++;
		}
		(void)tk_del_mbf(start_mbf);
		start_mbf = 0;
	}
	start_tsk = 0;
	for ( w = watch_head; w != NULL; w = wn ) {
		wn = w->next;
		Kfree(w);
		nw++;
	}
	watch_head = watch_tail = NULL;
	watch_asked = 0;
	watch_on = FALSE;
	for ( o = opening_head; o != NULL; o = on ) {
		on = o->next;
		Kfree(o);
		no++;
	}
	opening_head = NULL;
	if ( raw_next != NULL ) Kfree(raw_next);
	raw_next = NULL;
	raw_next_sz = 0;
	(void)dt_prog_data_next(FALSE, NULL, 0);
	np = prog_free_all();
	DLOG(APP, (UB *)"TessronOS desktop: let go of %d program(s), %d watched start(s), %d object(s) being opened, %d start(s) queued\n",
		  np, nw, no, ns);
}

LOCAL CONST TS_UUID	tacl_none;

LOCAL BOOL bytes_are( CONST UB *d, CONST char *s, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( d[i] != (UB)s[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether a TACL 付箋's data says, in its <args>, "on":"container" (blanks around the colon let pass) */
LOCAL BOOL on_container( CONST UB *d, SZ len )
{
	SZ	i, k;

	for ( i = 0; i + 4 < len; i++ ) {
		if ( !bytes_are(d + i, "\"on\"", 4) ) continue;
		k = i + 4;
		while ( k < len && ( d[k] == ' ' || d[k] == '\t' ) ) k++;
		if ( k >= len || d[k] != ':' ) continue;
		k++;
		while ( k < len && ( d[k] == ' ' || d[k] == '\t' ) ) k++;
		if ( k + 11 <= len && bytes_are(d + k, "\"container\"", 11) ) return TRUE;
	}
	return FALSE;
}

LOCAL ER start_process( CONST DTPROG *p, CONST TS_UUID *arg, CONST DTWIN *from, CONST T_VOBJ *v, BOOL opens )
{
	DTSTART	s;
	TS_UUID	pu;
	ER	er;

	/*
	 * A program of functions alone ("window": false) opened without a
	 * call, from whatever way it is opened: it would find no call and
	 * end showing nothing, so it is not started and a panel says how
	 * it is used. A call of 〈機能〉 (dt_prog_run_func) starts it.
	 */
	if ( p->nowin && p->nfunc > 0 && fn_call_next == 0 && raw_next_sz == 0 ) {
		UB	*d = NULL;
		SZ	dl = 0;

		if ( dt_prog_data_take(&d, &dl) && d != NULL ) Kfree(d);
		sbx_next = 0;
		dt_func_only_tell(p, ( from != NULL && from->used ) ? from->wid : 0);
		return E_OK;
	}
	knl_memset(&s, 0, sizeof(s));
	s.info = start_info;
	s.sbx = sbx_next;
	s.fn_wid = fn_wid_next;
	s.fn_call = fn_call_next;
	sbx_next = 0;
	fn_wid_next = fn_call_next = 0;
	if ( raw_next_sz > 0 ) {
		s.raw = raw_next;		/* the start's now */
		s.rawsz = raw_next_sz;
		raw_next = NULL;
		raw_next_sz = 0;
	}
	s.prog = p->uuid;
	s.ticket = ( dt_opens_quiet > 0 ) ? 0 : wm_act_ticket();
	s.rgroup = rank_group;
	s.rank = rank_place;
	if ( watch_on ) {
		WATCHENT	*we = (WATCHENT *)Kcalloc(1, sizeof(WATCHENT));

		if ( we != NULL ) {
			if ( watch_tail != NULL ) watch_tail->next = we;
			else watch_head = we;
			watch_tail = we;
			watch_asked++;
			s.watch = we;
		} else {
			DLOG(APP, (UB *)"TessronOS desktop: no memory to watch a start\n");
		}
	}
	s.arg.recno = -1;
	if ( arg != NULL ) {
		s.arg.target = *arg;
		s.has_arg = TRUE;
		s.link_arg = p->open_link;
		if ( opens ) {
			s.opening = opening_take(arg);
		}
	}
	if ( v != NULL ) {
		s.arg.recno = v->recno;
		s.arg.fromlink = TRUE;
		s.arg.bgcol = (UINT)v->bgcol;
		s.arg.wordwrap = v->wordwrap;
		/* a viewMode longer than the field is no keyword a window knows: given as one (dtreq.h) */
		if ( v->vview_len > 0 && v->vview_len < DT_VIEW_MAX ) {
			knl_memcpy(s.arg.viewmode, v->vview, v->vview_len);
			s.arg.viewmode[v->vview_len] = 0;
		} else if ( v->vview_len >= DT_VIEW_MAX ) {
			knl_strcpy((char *)s.arg.viewmode, DT_VIEW_UNKNOWN);
		}
		if ( from != NULL && from->used ) {
			s.arg.parent = from->id;
			s.arg.vobjid = v->vobjid;
		} else if ( dt_plink_opening(v, &s.arg.parent) ) {
			s.arg.vobjid = v->vobjid;	/* a link of a program's window, written through it */
		}
	}
	/* the applist's data for the program: given with the link (openArg "link") */
	if ( !dt_prog_data_take(&s.data, &s.datalen) ) {
		s.data = dt_prog_data(p, ( v != NULL ) ? &v->target : arg, ( v != NULL ) ? v->vapplist : NULL,
				      &s.datalen);
	}
	/*
	 * A TACL 付箋 on a link in a document that says "on":"container" in
	 * its <args>: the script works on the document the link is in, so
	 * that document is the object it is started on
	 */
	if ( s.data != NULL && s.has_arg && same(p->id, TACL_APP_ID) && on_container(s.data, s.datalen)
	  && ts_uuid_cmp(&s.arg.parent, &tacl_none) != 0 ) {
		s.arg.target = s.arg.parent;
	}
	if ( s.data != NULL && s.datalen > 0 && p->open_link && !s.has_arg && s.rawsz == 0 ) {
		/* no object: target 0, the data alone */
		s.has_arg = TRUE;
		s.link_arg = TRUE;
	}
	s.name = dt_cat(( p->name != NULL ) ? (CONST char *)p->name : "", NULL);	/* NULL: said as プログラム */
	if ( start_reply.on && !start_reply.taken ) {
		s.reply = start_reply.reply;
		s.seq = start_reply.seq;
		s.anssz = start_reply.size;
		s.with_er = start_reply.with_er;
		start_reply.taken = TRUE;
	}
	if ( starter() ) {
		er = tk_snd_mbf(start_mbf, &s, (INT)sizeof(s), TMO_POL);
		if ( er >= E_OK ) {
			return E_OK;		/* what it holds is the starter's to let go */
		}
		if ( er != E_TMOUT ) {
			start_done(&s, er, NULL);
			start_free(&s);
			return er;
		}
	}
	/* no starter, or it has more than it can hold: started here */
	knl_memset(&pu, 0, sizeof(pu));
	er = start_now(&s, &pu);
	start_done(&s, er, &pu);
	start_free(&s);
	return er;
}

/*
 * A command opened, wherever it is linked from: it has no window of its
 * own and what it prints is the console's, so a コンソール is started
 * for it, given the command's object, and runs it. E_NOEXS when the
 * object is no command.
 */
EXPORT ER dt_command_run( CONST TS_UUID *target )
{
	DTPROG		*p = (DTPROG *)Kcalloc(1, sizeof(DTPROG));
	CONST DTPROG	*con;
	TS_UUID		cu;
	BOOL		is;

	if ( p == NULL ) {
		return E_NOMEM;
	}
	is = (BOOL)( read_prog(target, p) && p->kind == DT_PK_COMMAND && !p->builtin );
	dt_prog_clear(p);
	Kfree(p);
	if ( !is || ts_str_to_uuid(SYSDEF_PROG_CONSOLE, &cu) < E_OK || ( con = dt_prog_of(&cu) ) == NULL ) {
		return E_NOEXS;
	}
	return start_process(con, target, NULL, NULL, FALSE);
}

/*
 * 管理情報 started on the link v of the window from (the link its
 * start-up argument): what process it is, or that it failed, is told
 * to dtinfo.c's place slot once the starter has made it (dt_info_started)
 */
EXPORT ER dt_prog_start_info( DTWIN *from, CONST DTPROG *p, CONST T_VOBJ *v, INT slot )
{
	ER	er;

	start_info = slot;
	er = start_process(p, &v->target, from, v, FALSE);
	start_info = 0;
	return er;
}

/*
 * The object v points at opened in the window of a program that is a
 * process. Until the window is up the object counts as open
 * (dt_prog_opening). One of the desktop's own, or a command, is run as
 * dt_prog_run runs it.
 */
EXPORT ER dt_prog_open( DTWIN *from, CONST DTPROG *p, CONST T_VOBJ *v )
{
	if ( p == NULL || v == NULL ) {
		return E_PAR;
	}
	if ( p->builtin || p->kind == DT_PK_COMMAND ) {
		return dt_prog_run(from, p, v);
	}
	/* a program of one window, up already: that window told, with the object and its data */
	if ( p->once ) {
		ER	er;

		if ( dt_prog_again(p, v, &er) ) {
			return er;
		}
	}
	return start_process(p, &v->target, from, v, TRUE);
}

/*
 * A program started with a start-up argument of its own, as a process,
 * unless a window of it is up already
 */
EXPORT ER dt_prog_run_arg( DTWIN *from, CONST DTPROG *p, CONST void *arg, SZ size )
{
	INT	wid;

	if ( p == NULL || p->builtin || size <= 0 ) {
		return E_PAR;
	}
	/* a window of it standing for its program object ("shows"): brought to the front, as dt_prog_run does */
	if ( ( wid = wm_obj_showing(&p->uuid) ) > 0 ) {
		wm_raise(wid);
		(void)wm_focus(wid);
		wm_update();
		return E_OK;
	}
	if ( raw_next != NULL ) Kfree(raw_next);
	raw_next = (UB *)Kmalloc((size_t)size);
	if ( raw_next == NULL ) {
		raw_next_sz = 0;
		return E_NOMEM;
	}
	knl_memcpy(raw_next, arg, size);
	raw_next_sz = size;
	return start_process(p, NULL, from, NULL, FALSE);
}

/*
 * お回しマネージャ (docs/design/11-desktop.md 11.35.5): tacl started
 * with "--manager" in each person's session once it is entered, acting
 * for the session's owner as every program the desktop starts for it
 * does (the start made in that session, knl_ses_work). Each person's
 * routes and the steps put to them are theirs: the one of a session runs
 * while the session is there, locked or not, and is ended when it ends
 * (design 8.7.8). Looked at each turn of the loop once the start is
 * over; a system without tacl has none. The kernel tests start their
 * own.
 */
#if !USE_KTEST
typedef struct {
	ID	sid;		/* the session it works for, 0 a free entry */
	TS_UUID	ses;		/* that session's object, told apart from one given its number later */
	TS_UUID	proc;		/* its process object */
} TACLMGR;

LOCAL TACLMGR	*tacl_mgr = NULL;	/* tacl_nmgr entries, a table that grows */
LOCAL INT	tacl_nmgr = 0;

/* The entry of session sid whose object is u, or a free one (sid 0) when there is none and room */
LOCAL TACLMGR *tacl_of( ID sid, CONST TS_UUID *u, BOOL make )
{
	TACLMGR	*nt;
	INT	i, n;

	for ( i = 0; i < tacl_nmgr; i++ ) {
		if ( tacl_mgr[i].sid == sid && ts_uuid_cmp(&tacl_mgr[i].ses, u) == 0 ) {
			return &tacl_mgr[i];
		}
	}
	if ( !make ) {
		return NULL;
	}
	for ( i = 0; i < tacl_nmgr; i++ ) {
		if ( tacl_mgr[i].sid == 0 ) {
			return &tacl_mgr[i];
		}
	}
	n = ( tacl_nmgr > 0 ) ? tacl_nmgr * 2 : 4;
	nt = (TACLMGR *)Kmalloc(sizeof(TACLMGR) * (SZ)n);
	if ( nt == NULL ) {
		return NULL;
	}
	knl_memset(nt, 0, sizeof(TACLMGR) * (SZ)n);
	if ( tacl_mgr != NULL ) {
		knl_memcpy(nt, tacl_mgr, (INT)( sizeof(TACLMGR) * (SZ)tacl_nmgr ));
		Kfree(tacl_mgr);
	}
	i = tacl_nmgr;
	tacl_mgr = nt;
	tacl_nmgr = n;
	return &tacl_mgr[i];
}
#endif

EXPORT void dt_tacl_start( void )
{
#if !USE_KTEST
	ID		sid = knl_ses_front(), was;
	CONST DTPROG	*p;
	TACLMGR		*m;
	T_SESINFO	si;
	TS_UUID		u;
	T_OBCRE		c;
	INT		i;
	ER		er;

	/* the managers of the sessions that ended, or went, end with them */
	for ( i = 0; i < tacl_nmgr; i++ ) {
		m = &tacl_mgr[i];
		if ( m->sid == 0 ) continue;
		if ( knl_ses_info(m->sid, &si) >= E_OK ) {
			BOOL	live = (BOOL)( si.state != OB_SES_ENDING && ts_uuid_cmp(&si.uuid, &m->ses) == 0 );

			if ( si.name != NULL ) Kfree(si.name);
			if ( live ) continue;
		}
		(void)ob_del_obj(&m->proc);
		DLOG(APP, (UB *)"desktop: route manager of session %d ended\n", (INT)m->sid);
		knl_memset(m, 0, sizeof(*m));
	}
	if ( sid == OB_SES_SYSTEM || knl_ses_uuid(sid, &u) < E_OK || tacl_of(sid, &u, FALSE) != NULL ) {
		return;				/* the screens of the login and the lock, or one running already */
	}
	m = tacl_of(sid, &u, TRUE);
	p = dt_prog_find((CONST UB *)TACL_APP_ID);
	if ( m == NULL || p == NULL || p->builtin ) {
		return;
	}
	m->sid = sid;
	m->ses = u;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = p->uuid;
	c.arg = "--manager";
	c.argsz = 10;
	was = knl_ses_work(sid);
	er = ob_cre_obj(&c, &m->proc);
	(void)knl_ses_work(was);
	DLOG(APP, (UB *)"desktop: route manager of session %d started: %d\n", (INT)sid, (INT)er);
	/* one that did not start is not tried again in this session: the entry stays without a process */
	if ( er < E_OK ) knl_memset(&m->proc, 0, sizeof(m->proc));
#endif
}

/*
 * A program started as a process for the call call of 〈機能〉 on window
 * wid (dtfunc.c), arg its T_DTFUNC: started whether a window of it is
 * up or not, its sandbox ("sandbox") shut before its first instruction.
 * A start that fails takes the call away (knl_wmfunc_drop).
 */
EXPORT ER dt_prog_run_func( CONST DTPROG *p, CONST void *arg, SZ size, INT wid, INT call )
{
	if ( p == NULL || p->builtin || p->kind == DT_PK_COMMAND || size <= 0 ) {
		return E_PAR;
	}
	if ( raw_next != NULL ) Kfree(raw_next);
	raw_next = (UB *)Kmalloc((size_t)size);
	if ( raw_next == NULL ) {
		raw_next_sz = 0;
		knl_wmfunc_drop(wid, call, E_NOMEM);
		return E_NOMEM;
	}
	knl_memcpy(raw_next, arg, size);
	raw_next_sz = size;
	sbx_next = p->sbx;
	fn_wid_next = wid;
	fn_call_next = call;
	return start_process(p, NULL, NULL, NULL, FALSE);
}

/*
 * The accessory 操作説明 (help-contents): the table of contents
 * SYSDEF_HELP, from wherever it is chosen. A window showing it is brought
 * to the front; else it is opened as a double press on a link to it
 * opens it, and dt_open_vobj brings forward a window still opening it,
 * so it is never opened twice.
 */
LOCAL ER help_contents( void )
{
	T_VOBJ	v = { .recno = 0 };
	TS_UUID	u;
	INT	wid;

	if ( ts_str_to_uuid(SYSDEF_HELP, &u) < E_OK || knl_obj_refs(&u) < 0 ) {
		(void)wm_msg_put("操作説明の実身が見つかりません");
		return E_NOEXS;
	}
	DLOG(APP, (UB *)"desktop: help: open\n");		/* for the tests */
	if ( ( wid = wm_obj_showing(&u) ) > 0 ) {
		wm_raise(wid);
		(void)wm_focus(wid);
		wm_update();
		return E_OK;
	}
	tad_vobj_init(&v);
	v.target = u;
	v.recno = -1;
	v.frcol = v.chcol = v.tbcol = v.bgcol = TAD_COL_NONE;
	dt_open_vobj(NULL, &v);
	tad_vobj_clear(&v);
	return E_OK;
}

/*
 * A program run: one of the desktop's own by what it is, any other as a
 * process object made from it, given the object to open (its UUID as
 * the start-up argument) when there is one.
 */
EXPORT ER dt_prog_run( DTWIN *from, CONST DTPROG *p, CONST T_VOBJ *v )
{
	if ( p == NULL ) {
		return E_PAR;
	}
	if ( p->kind == DT_PK_COMMAND && !p->builtin ) {
		return dt_command_run(&p->uuid);
	}
	if ( same(p->id, "base-file-manager") || same(p->id, "accessory-box") ) {
		/*
		 * The 原紙箱's or the 小物箱's program run by itself, or on its
		 * own program object: the system's 原紙箱 or 小物箱 opened with
		 * it, in one window, as a double click on its link opens it
		 */
		T_VOBJ	bv = { .recno = 0 };
		BOOL	bb = same(p->id, "base-file-manager");
		ER	er;

		tad_vobj_init(&bv);
		if ( v != NULL && ts_uuid_cmp(&v->target, &p->uuid) != 0 ) {
			if ( ( er = tad_vobj_copy(&bv, v) ) < E_OK ) {
				return er;
			}
		} else if ( bb ? !dt_base_box(&bv.target) : !knl_sys_find(SYSROLE_ACCS, SYSDEF_ACC_BOX, &bv.target) ) {
			(void)wm_msg_put(bb ? "システムの原紙箱がありません" : "システムの小物箱がありません");
			return E_NOEXS;
		}
		er = dt_open_as(from, &bv, p->id);
		tad_vobj_clear(&bv);
		return er;
	}
	if ( !p->builtin ) {
		/*
		 * Run by itself while a window of it stands for its program
		 * object (an accessory's, a tool's, "shows"): that window
		 * brought to the front and the program told it was run again,
		 * one window for the program as for any object
		 */
		ER	er;

		if ( dt_prog_again(p, v, &er) ) {
			return er;
		}
		return start_process(p, ( v != NULL ) ? &v->target : NULL, from, v, FALSE);
	}
	if ( same(p->id, "force-quit") ) {
		knl_fq_open();			/* 強制終了's own window (outer_kernel/wm/fquit.c) */
		return E_OK;
	}
	if ( same(p->id, "help-contents") ) {
		return help_contents();		/* 操作説明: the table of contents */
	}
	/* an editor: the object opened in a window of that kind */
	if ( v == NULL ) {
		return E_PAR;
	}
	return dt_open_as(from, v, p->id);
}
