/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtfunc.c
 *	〈機能〉 on the desktop's side (docs/design/10-display.md 10.11.4,
 *	11-desktop.md 11.34.3): the functions the programs declare
 *	(tessronos.program.functions) read as the list of programs is read,
 *	the items of 〈機能〉 filled for the window a menu is opened on, the
 *	call made when one is chosen, and the program started for it from
 *	the desktop's loop (T_DTFUNC), or told at its channel (DT_HOW_FUNC)
 *	when it says "once" and runs already.
 *
 *	〈機能〉 is hidden in its definitions (hide="true" of SYSDEF_MENU_OBJECT
 *	and SYSDEF_MENU_TAIL), so a menu that nothing fills shows nothing of
 *	it. A menu a program keeps is opened many times: each time the item
 *	is shown or hidden anew, and its list filled anew.
 *
 *	The list is one list (func.item of SYSDEF_MENU_FUNC): the declared
 *	functions, a line between one program's and the next's, in the order
 *	of 機能の設定 (dtfuncset.c) and, for the programs it does not name,
 *	in the order of their names; a line and the items running processes
 *	put on the window (OB_WR_FUNC), in the order they were put; a line
 *	and 〈機能の設定...〉. What the person chose is looked up in what was
 *	filled for that window in that task, not worked out again.
 *
 *	The menu is filled and chosen from in the task of the process that
 *	opened it, while the desktop's task may read the programs again: the
 *	functions of every program are swapped and let go under fn_mtx, and
 *	the menu is filled holding it. The calls made are started from the
 *	desktop's own loop (dt_func_poll).
 *
 *	What a call works on is what the window's selection is when it is
 *	chosen (sel_read, T_OBWFCALL.target): letters, links among them or
 *	not, are the letters; links alone are the real objects they point
 *	at; nothing is the whole content. With links alone the items shown
 *	are those for what one of the objects holds (its record 0), and the
 *	call is made in the desktop's loop: the person is asked first when
 *	a function that changes is to change objects no window shows, and a
 *	key of each object -- the content and the queue of the window that
 *	shows it, or its record 0, kept from others while it is written --
 *	is handed to the process that takes the call (gives_poll).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/mn.h>
#include <ts/ob.h>
#include <ts/shc.h>
#include <ts/sbx.h>
#include <ts/proc.h>
#include <ts/json.h>
#include <ts/uuid.h>
#include <ts/dtreq.h>
#include <ts/sysdef.h>
#include <ts/tvfunc.h>
#include <ts/hid.h>
#include <ts/om.h>
#include <ts/tad.h>
#include <ts/conf.h>
#include "desktop.h"
#include "../tacl/tacl_ids.h"
#include <ts/dlog.h>

#define FN_SET_LABEL	"機能の設定..."
#define FN_KIND_READ	8192		/* bytes of an object's record 0 looked at for what it holds */
#define FN_SEND_MS	500		/* a message of keys waited for room in the process's queue */

LOCAL ID	fn_mtx = 0;

/* Made in the desktop's task as it first reads the programs, before any menu can be filled */
LOCAL void fn_lock( void )
{
	if ( fn_mtx <= 0 ) {
		T_CMTX	c;

		knl_memset(&c, 0, sizeof(c));
		c.mtxatr = TA_INHERIT;
		fn_mtx = tk_cre_mtx(&c);
	}
	if ( fn_mtx > 0 ) (void)tk_loc_mtx(fn_mtx, TMO_FEVR);
}

LOCAL void fn_unlock( void )
{
	if ( fn_mtx > 0 ) (void)tk_unl_mtx(fn_mtx);
}

LOCAL SZ s_len( CONST UB *s )
{
	SZ	n = 0;

	while ( s != NULL && s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL s_same( CONST UB *a, CONST char *b )
{
	return (BOOL)( a != NULL && knl_strcmp((CONST char *)a, b) == 0 );
}

LOCAL TS_UUID sys_def( CONST char *id )
{
	TS_UUID	u;

	if ( ts_str_to_uuid(id, &u) < E_OK ) {
		knl_memset(&u, 0, sizeof(u));
	}
	return u;
}

LOCAL BOOL uuid_zero( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < (INT)sizeof(*u); i++ ) {
		if ( ((CONST UB *)u)[i] != 0 ) return FALSE;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- the declarations */

LOCAL void funcs_free( DTFUNC *f, INT n )
{
	INT	i;

	for ( i = 0; f != NULL && i < n; i++ ) {
		if ( f[i].label != NULL ) Kfree(f[i].label);
		if ( f[i].programs != NULL ) Kfree(f[i].programs);
	}
	if ( f != NULL ) Kfree(f);
}

/* The content kinds "contents" names; FALSE when it names one, and none this system knows */
LOCAL BOOL read_contents( CONST T_JSON *fo, UINT *p_c )
{
	T_JSON	list, it;
	UB	s[16];
	BOOL	any = FALSE;

	*p_c = 0;
	if ( js_get(fo, "contents", &list) < E_OK || js_type(&list) != JS_ARRAY ) {
		return TRUE;			/* every content */
	}
	for ( it.s = NULL; js_next(&list, &it); ) {
		any = TRUE;
		if ( js_type(&it) != JS_STRING || js_str(&it, s, sizeof(s)) <= 0 ) continue;
		if ( s_same(s, "document") ) *p_c |= DT_FN_C(SHC_C_DOC);
		else if ( s_same(s, "figure") ) *p_c |= DT_FN_C(SHC_C_FIG);
		else if ( s_same(s, "sheet") ) *p_c |= DT_FN_C(SHC_C_CALC);
	}
	return (BOOL)( !any || *p_c != 0 );
}

/* "programs": the ids split by ',', whole (Kmalloc); NULL when there are none; FALSE no memory */
LOCAL BOOL read_programs( CONST T_JSON *fo, UB **p_ids )
{
	T_JSON	list, it;
	SZ	room = 1, at = 0;
	UB	*ids;

	*p_ids = NULL;
	if ( js_get(fo, "programs", &list) < E_OK || js_type(&list) != JS_ARRAY ) {
		return TRUE;
	}
	for ( it.s = NULL; js_next(&list, &it); ) {
		if ( js_type(&it) == JS_STRING ) room += (SZ)it.len + 1;
	}
	if ( room == 1 ) {
		return TRUE;
	}
	ids = (UB *)Kmalloc(room);
	if ( ids == NULL ) {
		return FALSE;
	}
	for ( it.s = NULL; js_next(&list, &it); ) {
		INT	n;

		if ( js_type(&it) != JS_STRING ) continue;
		n = js_str(&it, ids + at, (INT)( room - at ));
		if ( n <= 0 ) continue;
		at += (SZ)n;
		ids[at++] = ',';
	}
	if ( at == 0 ) {
		Kfree(ids);
		return TRUE;
	}
	ids[at - 1] = 0;
	*p_ids = ids;
	return TRUE;
}

/* Whether the list of ids split by ',' names id */
LOCAL BOOL ids_have( CONST UB *ids, CONST UB *id )
{
	SZ	n = s_len(id), i, k;

	while ( ids != NULL && *ids != 0 && n > 0 ) {
		for ( i = 0; ids[i] != 0 && ids[i] != ','; i++ ) ;
		for ( k = 0; i == n && k < n && ids[k] == id[k]; k++ ) ;
		if ( i == n && k == n ) return TRUE;
		ids += i;
		if ( *ids == ',' ) ids++;
	}
	return FALSE;
}

EXPORT ER dt_func_read( DTPROG *p, CONST T_JSON *prog )
{
	static CONST char *CONST sbx_names[] = TS_SBX_NAMES;
	T_JSON	list, it, v;
	DTFUNC	*f = NULL, *old;
	INT	room = 0, n = 0, i, oldn;
	UINT	sbx = 0;
	UB	s[16];
	ER	er = E_OK;

	if ( js_get(prog, "functions", &list) >= E_OK && js_type(&list) == JS_ARRAY ) {
		room = js_count(&list);
		if ( room > DT_FN_PER_PROG ) room = DT_FN_PER_PROG;
	}
	if ( room > 0 ) {
		f = (DTFUNC *)Kcalloc((SZ)room, sizeof(DTFUNC));
		if ( f == NULL ) {
			DLOG(APP, (UB *)"dtfunc: no memory for the functions of %s\n", p->id);
			room = 0;
			er = E_NOMEM;
		}
	}
	for ( it.s = NULL; room > 0 && js_next(&list, &it); ) {
		DTFUNC	*e;
		UB	*code;

		if ( js_type(&it) != JS_OBJECT ) continue;
		if ( n == room ) {
			DLOG(APP, (UB *)"dtfunc: %s declares more than %d functions: the rest are not read\n",
				  p->id, DT_FN_PER_PROG);
			break;
		}
		e = &f[n];
		code = dt_js_dup(&it, "code");
		if ( code == NULL || code[0] == 0 || s_len(code) >= OB_FN_CODE_MAX ) {
			DLOG(APP, (UB *)"dtfunc: a function of %s with no code, or one longer than %d bytes\n",
				  p->id, OB_FN_CODE_MAX - 1);
			if ( code != NULL ) Kfree(code);
			continue;
		}
		for ( i = 0; i < n && !s_same(f[i].code, (CONST char *)code); i++ ) ;
		if ( i < n ) {
			DLOG(APP, (UB *)"dtfunc: %s declares %s twice: the first is read\n", p->id, code);
			Kfree(code);
			continue;
		}
		knl_memcpy(e->code, code, (SZ)s_len(code) + 1);
		Kfree(code);
		e->label = dt_js_dup(&it, "label");
		if ( e->label == NULL || e->label[0] == 0 || !read_contents(&it, &e->contents) ) {
			DLOG(APP, (UB *)"dtfunc: %s's %s has no label, or no content it is for\n", p->id, e->code);
			if ( e->label != NULL ) Kfree(e->label);
			knl_memset(e, 0, sizeof(*e));
			continue;
		}
		if ( !read_programs(&it, &e->programs) ) {
			Kfree(e->label);
			knl_memset(e, 0, sizeof(*e));
			er = E_NOMEM;
			continue;
		}
		if ( js_get_bool(&it, "changes", FALSE) ) e->flags |= OB_FN_CHANGES;
		if ( js_get_bool(&it, "selection", FALSE) ) e->flags |= OB_FN_SELECTION;
		n++;
	}
	if ( n == 0 && f != NULL ) {
		Kfree(f);
		f = NULL;
	}
	/* "sandbox": the groups shut out of its process from its first instruction, as it is started for a function */
	if ( js_get(prog, "sandbox", &v) >= E_OK && js_type(&v) == JS_ARRAY ) {
		for ( it.s = NULL; js_next(&v, &it); ) {
			if ( js_type(&it) != JS_STRING || js_str(&it, s, sizeof(s)) <= 0 ) continue;
			for ( i = 0; i < TS_SBX_NNAMES && !s_same(s, sbx_names[i]); i++ ) ;
			if ( i < TS_SBX_NNAMES ) {
				sbx |= 1U << i;
			} else {
				DLOG(APP, (UB *)"dtfunc: %s's sandbox names no group \"%s\"\n", p->id, s);
			}
		}
	}
	fn_lock();
	old = p->func;
	oldn = p->nfunc;
	p->func = f;
	p->nfunc = n;
	p->sbx = sbx;
	fn_unlock();
	funcs_free(old, oldn);
	return er;
}

EXPORT void dt_func_clear( DTPROG *p )
{
	DTFUNC	*old;
	INT	oldn;

	if ( p == NULL ) {
		return;
	}
	fn_lock();
	old = p->func;
	oldn = p->nfunc;
	p->func = NULL;
	p->nfunc = 0;
	p->sbx = 0;
	fn_unlock();
	funcs_free(old, oldn);
}

/* ---------------------------------------------------------------- the scripts kept on 〈機能〉 */

/*
 * TACL scripts whose functions the person keeps on 〈機能〉: the links in
 * record 0 of their 機能の設定 (SYSDEF_CONF_FUNC, the person's own), each
 * to a script that declares tessronos.tacl.functions as a program
 * declares tessronos.program.functions. Each such script stands as a
 * program of its own -- its id "tacl:<the script's UUID>", its name the
 * script's with （TACL台本） after it -- so that 機能の設定 orders and
 * hides its functions as it does a program's. A call of one is made for
 * the program tacl under the function's own code, and tacl is started
 * with the script and the link that keeps it (T_DTFUNCS). Two scripts
 * whose functions have the same code are not called on one window at
 * the same time (knl_wmfunc_make answers E_BUSY, as for one program).
 *
 * The table is read again whenever the functions are listed (scr_get,
 * outside fn_mtx) and kept as long as what it was made from is the same:
 * record 0 and each script's functions. One replaced is let go in the
 * desktop's loop (scr_reap), where no list made of it is held: the
 * menus hold theirs under fn_mtx, and 機能の設定's panel runs from that
 * loop.
 */
#define FN_SCR_ID	"tacl:"
#define FN_SCR_SUFFIX	"（TACL台本）"

typedef struct fnscr {
	struct fnscr	*next;
	TS_UUID		conf;		/* whose 機能の設定 */
	UB		*sig;		/* what it was made from (Kmalloc) */
	SZ		ssz;
	INT		n;
	DTPROG		*p;		/* a program for each script (Kcalloc, n) */
	TS_UUID		*script;	/* the script, and the link of 機能の設定 that keeps it (Kmalloc, n each) */
	TS_UUID		*vobjid;
} FNSCR;

LOCAL FNSCR	*fn_scr = NULL;		/* the table of each person that listed the functions */
LOCAL FNSCR	*fn_scr_old = NULL;	/* those replaced, to be let go */

LOCAL void scr_free( FNSCR *s )
{
	INT	i;

	for ( i = 0; i < s->n; i++ ) {
		funcs_free(s->p[i].func, s->p[i].nfunc);
		if ( s->p[i].id != NULL ) Kfree(s->p[i].id);
		if ( s->p[i].name != NULL ) Kfree(s->p[i].name);
	}
	if ( s->p != NULL ) Kfree(s->p);
	if ( s->script != NULL ) Kfree(s->script);
	if ( s->vobjid != NULL ) Kfree(s->vobjid);
	if ( s->sig != NULL ) Kfree(s->sig);
	Kfree(s);
}

/* Bytes added to a growing buffer; FALSE for no memory (the buffer let go) */
LOCAL BOOL sig_add( UB **b, SZ *n, SZ *cap, CONST UB *s, SZ len )
{
	if ( *b == NULL && *cap < 0 ) return FALSE;
	if ( *n + len > *cap ) {
		SZ	c = ( *cap > 0 ) ? *cap * 2 : 1024;
		UB	*nb;

		while ( c < *n + len ) c *= 2;
		nb = (UB *)Kmalloc(c);
		if ( nb == NULL ) {
			if ( *b != NULL ) Kfree(*b);
			*b = NULL;
			*cap = -1;
			return FALSE;
		}
		if ( *b != NULL ) {
			knl_memcpy(nb, *b, *n);
			Kfree(*b);
		}
		*b = nb;
		*cap = c;
	}
	if ( len > 0 ) knl_memcpy(*b + *n, s, len);
	*n += len;
	return TRUE;
}

/* An object's name, whole (Kfree it); NULL none */
LOCAL UB *scr_name( CONST TS_UUID *u )
{
	SZ	n = 0;
	UB	*b;

	if ( ob_ref_nam(u, NULL, 0, &n) < E_OK || n <= 0 ) return NULL;
	b = (UB *)Kmalloc(n + 1);
	if ( b != NULL && ob_ref_nam(u, b, n + 1, &n) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	if ( b != NULL ) b[n] = 0;
	return b;
}

LOCAL BOOL bytes_same( CONST UB *a, CONST UB *b, SZ n )
{
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

/* The functions a script declares (tessronos.tacl of its metadata, in m), FALSE none */
LOCAL BOOL scr_decl( CONST UB *m, SZ msz, T_JSON *tacl, T_JSON *list )
{
	T_JSON	root, ts;

	return (BOOL)( js_parse(m, (INT)msz, &root) >= E_OK && js_get(&root, "tessronos", &ts) >= E_OK
		       && js_get(&ts, "tacl", tacl) >= E_OK && js_get(tacl, "functions", list) >= E_OK
		       && js_type(list) == JS_ARRAY && js_count(list) > 0 );
}

/* The table of the person's 機能の設定 conf as it is now, made anew (no lock held) */
LOCAL FNSCR *scr_build( CONST TS_UUID *conf )
{
	FNSCR	*s = (FNSCR *)Kcalloc(1, sizeof(FNSCR));
	T_TAD	*doc = NULL;
	UB	*rec;
	SZ	rsz = 0, cap = 0;
	INT	nl = 0, i;

	if ( s == NULL ) return NULL;
	s->conf = *conf;
	rec = om_obj_record(conf, 0, &rsz);
	if ( rec != NULL ) {
		(void)sig_add(&s->sig, &s->ssz, &cap, rec, rsz);
		if ( tad_parse(rec, rsz, NULL, &doc) >= E_OK ) nl = tad_lnk_count(doc);
		Kfree(rec);
	}
	if ( nl > 0 ) {
		s->p = (DTPROG *)Kcalloc((SZ)nl, sizeof(DTPROG));
		s->script = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)nl);
		s->vobjid = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)nl);
		if ( s->p == NULL || s->script == NULL || s->vobjid == NULL ) nl = 0;
	}
	for ( i = 0; i < nl; i++ ) {
		T_VOBJ	v = { .recno = 0 };
		T_JSON	tacl, list;
		DTPROG	*p = &s->p[s->n];
		char	us[TS_UUID_STRLEN + 1];
		UB	*nm;
		SZ	msz = 0;
		UB	*m;
		INT	k;

		tad_vobj_init(&v);
		if ( tad_lnk_get(doc, i, &v) < E_OK ) {
			tad_vobj_clear(&v);
			continue;
		}
		for ( k = 0; k < s->n && ts_uuid_cmp(&s->script[k], &v.target) != 0; k++ ) ;
		m = ( k == s->n ) ? om_obj_meta(&v.target, &msz) : NULL;	/* a script kept twice is read once */
		if ( m != NULL && scr_decl(m, msz, &tacl, &list) ) {
			(void)sig_add(&s->sig, &s->ssz, &cap, (CONST UB *)&v.target, sizeof(TS_UUID));
			(void)sig_add(&s->sig, &s->ssz, &cap, list.s, (SZ)list.len);
			ts_uuid_text(&v.target, us);
			nm = scr_name(&v.target);
			if ( nm != NULL ) (void)sig_add(&s->sig, &s->ssz, &cap, nm, s_len(nm) + 1);	/* renamed: made anew */
			p->id = dt_cat(FN_SCR_ID, us, NULL);
			p->name = dt_cat(( nm != NULL && nm[0] != 0 ) ? (CONST char *)nm : "TACL", FN_SCR_SUFFIX, NULL);
			if ( nm != NULL ) Kfree(nm);
			p->kind = DT_PK_ACCESSORY;
			p->uuid = sys_def(TACL_PROG_UUID);
			if ( p->id != NULL && p->name != NULL ) (void)dt_func_read(p, &tacl);
			if ( p->nfunc > 0 ) {
				s->script[s->n] = v.target;
				s->vobjid[s->n] = v.vobjid;
				s->n++;
			} else {
				funcs_free(p->func, p->nfunc);
				if ( p->id != NULL ) Kfree(p->id);
				if ( p->name != NULL ) Kfree(p->name);
				knl_memset(p, 0, sizeof(*p));
			}
		}
		if ( m != NULL ) Kfree(m);
		tad_vobj_clear(&v);
	}
	if ( doc != NULL ) tad_free(doc);
	return s;
}

/*
 * The table of the person who asks brought up to date: the one kept
 * when nothing it was made from changed, else one made anew in its
 * place. Called with no lock held; what it gives is looked at under
 * fn_mtx (scr_now).
 */
LOCAL void scr_get( void )
{
	TS_UUID	conf;
	FNSCR	*s, *t, **pp;
	BOOL	same = FALSE;

	if ( !knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &conf) ) return;
	s = scr_build(&conf);
	if ( s == NULL ) return;
	fn_lock();
	for ( pp = &fn_scr; ( t = *pp ) != NULL; pp = &t->next ) {
		if ( ts_uuid_cmp(&t->conf, &conf) == 0 ) break;
	}
	if ( t != NULL && t->ssz == s->ssz && ( s->ssz == 0 || bytes_same(t->sig, s->sig, s->ssz) ) ) {
		same = TRUE;
	} else {
		if ( t != NULL ) {
			*pp = t->next;
			t->next = fn_scr_old;
			fn_scr_old = t;
		}
		s->next = fn_scr;
		fn_scr = s;
	}
	fn_unlock();
	if ( same ) scr_free(s);
}

/* The table of the person who asks, under fn_mtx: NULL none */
LOCAL FNSCR *scr_now( void )
{
	TS_UUID	conf;
	FNSCR	*t;

	if ( !knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &conf) ) return NULL;
	for ( t = fn_scr; t != NULL && ts_uuid_cmp(&t->conf, &conf) != 0; t = t->next ) ;
	return t;
}

/* The tables replaced, let go: in the desktop's loop, holding fn_mtx */
LOCAL void scr_reap( void )
{
	FNSCR	*t;

	fn_lock();
	while ( ( t = fn_scr_old ) != NULL ) {
		fn_scr_old = t->next;
		scr_free(t);
	}
	fn_unlock();
}

/* Whether a program of the list is a script's, and its place in the table */
LOCAL INT scr_index( CONST FNSCR *s, CONST DTPROG *p )
{
	return ( s != NULL && p >= s->p && p < s->p + s->n ) ? (INT)( p - s->p ) : -1;
}

/* ---------------------------------------------------------------- a script kept, or no more */

/* Whether the link's object is a script tacl opens that declares functions */
LOCAL BOOL keep_able( CONST T_VOBJ *v )
{
	UB	*id = dt_link_app(v, -1), *m;
	T_JSON	tacl, list;
	SZ	msz = 0;
	BOOL	ok;

	if ( id == NULL ) return FALSE;
	ok = s_same(id, TACL_APP_ID);
	Kfree(id);
	if ( !ok ) return FALSE;
	m = om_obj_meta(&v->target, &msz);
	ok = (BOOL)( m != NULL && scr_decl(m, msz, &tacl, &list) );
	if ( m != NULL ) Kfree(m);
	return ok;
}

/* Whether record 0 of 機能の設定 conf holds a link to obj */
LOCAL BOOL keep_has( CONST TS_UUID *conf, CONST TS_UUID *obj )
{
	T_TAD	*doc = NULL;
	T_VOBJ	v = { .recno = 0 };
	SZ	rsz = 0;
	UB	*rec = om_obj_record(conf, 0, &rsz);
	INT	i, n = 0;
	BOOL	has = FALSE;

	if ( rec == NULL ) return FALSE;
	if ( tad_parse(rec, rsz, NULL, &doc) >= E_OK ) n = tad_lnk_count(doc);
	Kfree(rec);
	tad_vobj_init(&v);
	for ( i = 0; i < n && !has; i++ ) {
		has = (BOOL)( tad_lnk_get(doc, i, &v) >= E_OK && ts_uuid_cmp(&v.target, obj) == 0 );
		tad_vobj_clear(&v);
	}
	if ( doc != NULL ) tad_free(doc);
	return has;
}

EXPORT INT dt_func_keep_state( CONST T_VOBJ *v )
{
	TS_UUID	conf;

	if ( v == NULL || !keep_able(v) || !knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &conf) ) return -1;
	return keep_has(&conf, &v->target) ? 1 : 0;
}

EXPORT CONST char *dt_func_keep_name( INT state )
{
	return ( state > 0 ) ? DT_FUNC_UNKEEP_NAME : DT_FUNC_KEEP_NAME;
}

EXPORT ER dt_func_keep_toggle( CONST T_VOBJ *v )
{
	TS_UUID	conf;
	INT	st = dt_func_keep_state(v);
	ER	er;

	if ( st < 0 || !knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, &conf) ) return E_PAR;
	er = ( st > 0 ) ? om_obj_link_del(&conf, &v->target) : om_obj_link_add(&conf, &v->target);
	if ( er < E_OK ) {
		(void)wm_msg_put("機能の設定に書き込めませんでした");
	} else {
		(void)wm_msg_put(( st > 0 ) ? "台本の機能を〈機能〉から外しました" : "台本の機能を〈機能〉に常設しました");
	}
#if USE_KTEST || defined(USE_UITEST)
	DLOG(APP, (UB *)"desktop: func keep %d (%d)\n", ( st > 0 ) ? 0 : 1, (INT)er);	/* for the tests */
#endif
	return er;
}

/* ---------------------------------------------------------------- the order */

typedef struct {
	CONST DTPROG	*p;
	INT		rank;		/* the place 機能の設定 gives it, -1 none */
} FNPROG;

/* a before b: by 機能の設定, then those it does not name by their names */
LOCAL BOOL prog_before( CONST FNPROG *a, CONST FNPROG *b )
{
	if ( a->rank >= 0 || b->rank >= 0 ) {
		if ( a->rank < 0 ) return FALSE;
		if ( b->rank < 0 ) return TRUE;
		return (BOOL)( a->rank < b->rank );
	}
	return (BOOL)( knl_strcmp((CONST char *)a->p->name, (CONST char *)b->p->name) < 0 );
}

/*
 * Every declared function in the order 〈機能〉 lists them, with whether
 * 機能の設定 shows it, in a table of its own (*p_r, Kfree it): how many.
 * Under fn_mtx, or in the desktop's task.
 */
LOCAL INT order_all( DTFNREF **p_r )
{
	FNPROG		*pg = NULL, t;
	DTFNREF		*r = NULL;
	CONST DTPROG	*p;
	FNSCR		*sc = scr_now();
	UB		*conf;
	SZ		csz = 0;
	INT		np = 0, nf = 0, i, k, n = 0, nsc = ( sc != NULL ) ? sc->n : 0;

	*p_r = NULL;
	for ( i = 0; ( p = dt_prog_at(i) ) != NULL; i++ ) {
		if ( p->nfunc > 0 ) {
			np++;
			nf += p->nfunc;
		}
	}
	/* and the scripts the person keeps, each as a program of its own */
	for ( i = 0; i < nsc; i++ ) {
		np++;
		nf += sc->p[i].nfunc;
	}
	if ( np == 0 ) {
		return 0;
	}
	pg = (FNPROG *)Kmalloc(sizeof(FNPROG) * (SZ)np);
	r = (DTFNREF *)Kmalloc(sizeof(DTFNREF) * (SZ)nf);
	if ( pg == NULL || r == NULL ) {
		if ( pg != NULL ) Kfree(pg);
		if ( r != NULL ) Kfree(r);
		return 0;
	}
	conf = dt_func_conf_text(&csz);
	for ( i = 0, k = 0; ( p = dt_prog_at(i) ) != NULL && k < np; i++ ) {
		if ( p->nfunc <= 0 ) continue;
		pg[k].p = p;
		pg[k].rank = dt_func_conf_rank(conf, csz, p->id);
		k++;
	}
	for ( i = 0; i < nsc && k < np; i++ ) {
		pg[k].p = &sc->p[i];
		pg[k].rank = dt_func_conf_rank(conf, csz, sc->p[i].id);
		k++;
	}
	np = k;
	/* a few programs: put in place one by one */
	for ( i = 1; i < np; i++ ) {
		t = pg[i];
		for ( k = i; k > 0 && prog_before(&t, &pg[k - 1]); k-- ) pg[k] = pg[k - 1];
		pg[k] = t;
	}
	for ( i = 0; i < np; i++ ) {
		for ( k = 0; k < pg[i].p->nfunc && n < nf; k++ ) {
			r[n].p = pg[i].p;
			r[n].fi = k;
			r[n].show = dt_func_conf_shown(conf, csz, pg[i].p->id, pg[i].p->func[k].code);
			n++;
		}
	}
	if ( conf != NULL ) Kfree(conf);
	Kfree(pg);
	*p_r = r;
	return n;
}

EXPORT INT dt_func_all( DTFNREF **p_r )
{
	INT	n;

	scr_get();
	fn_lock();
	n = order_all(p_r);
	fn_unlock();
	return n;
}

/* ---------------------------------------------------------------- the window */

/*
 * What the selection of a window makes a call work on (OB_FN_T_*), and,
 * when it is links alone, the real objects they point at and what each
 * holds
 */
typedef struct {
	UINT	target;
	INT	nobj;
	UINT	kinds;			/* DT_FN_C() of what the objects hold */
	TS_UUID	obj[DT_FN_OBJS_MAX];
	UINT	okind[DT_FN_OBJS_MAX];	/* SHC_C_*; 0 not known */
} FNSEL;

/* What 〈機能〉 looks at of the window a menu is opened on */
typedef struct {
	BOOL		content;	/* it shows a content object */
	UINT		kind;		/* SHC_C_* */
	BOOL		reqq;		/* it takes requests for changes */
	BOOL		sel;		/* something is selected in it */
	CONST DTPROG	*owner;		/* the program whose process made it; NULL not known */
	TS_UUID		cont;		/* its content object */
	FNSEL		*s;		/* what is selected (Kmalloc, win_done); NULL the whole */
} FNWIN;

/* Whether b begins with w (b has room for w) */
LOCAL BOOL starts( CONST UB *b, CONST char *w )
{
	INT	i;

	for ( i = 0; w[i] != 0; i++ ) {
		if ( b[i] != (UB)w[i] ) return FALSE;
	}
	return TRUE;
}

/* What the real object u holds, by its record 0: SHC_C_*, 0 not known (not to be read) */
LOCAL UINT obj_kind( CONST TS_UUID *u )
{
	UB	*b;
	SZ	got = 0;
	ID	k;
	UINT	kind = 0;
	INT	i, doc = -1, fig = -1, calc = -1;

	k = ob_opn_obj(u, OB_OP_READ);
	if ( k <= 0 ) {
		return 0;
	}
	b = (UB *)Kmalloc(FN_KIND_READ);
	if ( b != NULL && ob_rea_rec(k, 0, 0, b, FN_KIND_READ, &got) >= E_OK ) {
		if ( got > FN_KIND_READ ) got = FN_KIND_READ;
		/* the first body; a document of cells (<calcPos>, <calcCell>...) is a sheet's */
		for ( i = 0; i + 9 <= (INT)got; i++ ) {
			if ( b[i] != '<' ) continue;
			if ( doc < 0 && starts(b + i, "<document") ) doc = i;
			else if ( fig < 0 && starts(b + i, "<figure") ) fig = i;
			else if ( calc < 0 && starts(b + i, "<calc") ) calc = i;
		}
		if ( doc >= 0 && ( fig < 0 || doc < fig ) ) kind = ( calc > doc ) ? SHC_C_CALC : SHC_C_DOC;
		else if ( fig >= 0 ) kind = SHC_C_FIG;
	}
	if ( b != NULL ) Kfree(b);
	(void)ob_cls_obj(k);
	return kind;
}

LOCAL void sel_link( void *arg, CONST UB *link, SZ len )
{
	FNSEL	*s = (FNSEL *)arg;
	TS_UUID	u;
	INT	i;

	if ( !tf_link_obj(link, len, &u) ) {
		return;
	}
	for ( i = 0; i < s->nobj && ts_uuid_cmp(&s->obj[i], &u) != 0; i++ ) ;
	if ( i < s->nobj ) {
		return;				/* two links to one object: the object once */
	}
	if ( s->nobj >= DT_FN_OBJS_MAX ) {
		s->kinds |= 0x80000000U;	/* more than are taken: said when the call is made */
		return;
	}
	s->obj[s->nobj++] = u;
}

/*
 * What is selected in the content object c (of kind): nothing (the
 * whole), letters (and links among them), or links alone (the objects
 * they point at, with what each holds)
 */
LOCAL void sel_read( CONST TS_UUID *c, UINT kind, FNSEL *s )
{
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e;
	T_SHCRD		*rd = NULL;
	UW		*ids = NULL;
	UB		*t = NULL;
	SZ		tcap = 0, need, got;
	INT		n = 0, i, other = 0, room = 16;
	ER		er;

	knl_memset(s, 0, sizeof(*s));
	s->target = OB_FN_T_WHOLE;
	if ( shc_open_obj(c, &rd) < E_OK ) {
		return;
	}
	er = shc_snap(rd);
	h = shc_head(rd);
	if ( ( er < E_OK && er != E_NOEXS ) || h == NULL || h->nsel == 0 ) {
		goto out;
	}
	s->target = OB_FN_T_RANGE;
	if ( kind != SHC_C_DOC && kind != SHC_C_FIG ) {
		goto out;			/* a sheet's cells: their letters */
	}
	for ( ;; ) {
		UW	*ni = (UW *)Kmalloc(sizeof(UW) * (SZ)room);

		if ( ni == NULL ) goto out;
		if ( ids != NULL ) Kfree(ids);
		ids = ni;
		n = shc_find(rd, SHC_A_SELECT | SHC_A_BACK, NULL, ids, room);
		if ( n <= room ) break;
		room = n;
	}
	for ( i = 0; i < n && other == 0; i++ ) {
		e = shc_elem(rd, ids[i]);
		if ( e == NULL ) continue;
		if ( kind == SHC_C_FIG && e->kind != SHC_K_LINK ) {
			other = 1;		/* a shape, a piece of text: not links alone */
			break;
		}
		need = 0;
		if ( shc_text(rd, ids[i], NULL, 0, &need) < E_OK ) continue;
		if ( need + 1 > tcap ) {
			if ( t != NULL ) Kfree(t);
			tcap = need + 1;
			t = (UB *)Kmalloc(tcap);
			if ( t == NULL ) { tcap = 0; other = 1; break; }
		}
		got = 0;
		if ( shc_text(rd, ids[i], t, tcap, &got) < E_OK ) continue;
		if ( got > tcap ) got = tcap;
		if ( kind == SHC_C_DOC ) {
			other += tf_links(t, got, ( i == 0 ) ? h->selfrom : 0, ( i == n - 1 ) ? h->selto : 0, sel_link, s);
		} else {
			other += tf_links(t, got, 0, 0, sel_link, s);
		}
	}
	if ( other == 0 && s->nobj > 0 ) {
		s->target = OB_FN_T_OBJS;
		for ( i = 0; i < s->nobj; i++ ) {
			s->okind[i] = obj_kind(&s->obj[i]);
			if ( s->okind[i] != 0 ) s->kinds |= DT_FN_C(s->okind[i]);
		}
	} else {
		s->nobj = 0;
		s->kinds = 0;
	}
out:
	if ( t != NULL ) Kfree(t);
	if ( ids != NULL ) Kfree(ids);
	shc_close(rd);
}

LOCAL void win_done( FNWIN *w )
{
	if ( w->s != NULL ) Kfree(w->s);
	w->s = NULL;
}

/* What the selection makes the target, OB_FN_T_* */
LOCAL UINT win_target( CONST FNWIN *w )
{
	return ( w->s != NULL ) ? w->s->target : ( w->sel ? OB_FN_T_RANGE : OB_FN_T_WHOLE );
}

/* The kinds of content a function is matched against: the objects' with links alone selected */
LOCAL UINT win_kinds( CONST FNWIN *w )
{
	if ( w->s != NULL && w->s->target == OB_FN_T_OBJS ) return w->s->kinds & ~0x80000000U;
	return ( w->kind < 32 ) ? DT_FN_C(w->kind) : 0;
}

/* win_read with the selection read as well */
LOCAL void win_read( INT wid, FNWIN *w );

LOCAL void win_read_sel( INT wid, FNWIN *w )
{
	win_read(wid, w);
	if ( !w->content || !w->sel ) {
		return;
	}
	w->s = (FNSEL *)Kmalloc(sizeof(FNSEL));
	if ( w->s != NULL ) sel_read(&w->cont, w->kind, w->s);
}

LOCAL void win_read( INT wid, FNWIN *w )
{
	TS_UUID		wu, prog, pu;
	T_OBWCONT	c;
	T_SHCHEAD	h;
	SZ		got = 0;
	ID		k, maker;

	knl_memset(w, 0, sizeof(*w));
	maker = wm_obj_maker(wid);
	if ( maker > 0 && knl_prc_uuid(maker, &pu, &prog) >= E_OK ) {
		w->owner = dt_prog_of(&prog);
	}
	if ( wm_obj_uuid(wid, &wu) < E_OK ) {
		return;
	}
	k = ob_opn_obj(&wu, OB_OP_R);
	if ( k <= 0 ) {
		return;
	}
	knl_memset(&c, 0, sizeof(c));
	if ( ob_rea_rec(k, OB_WR_CONTENT, 0, &c, sizeof(c), &got) < E_OK || got < (SZ)sizeof(c) ) {
		got = 0;
	}
	(void)ob_cls_obj(k);
	if ( got == 0 || uuid_zero(&c.content) ) {
		return;
	}
	w->content = TRUE;
	w->kind = c.kind;
	w->cont = c.content;
	w->reqq = (BOOL)!uuid_zero(&c.reqq);
	/* the selection as the header says it now: a menu's grey, not an answer to rely on */
	k = ob_opn_obj(&c.content, OB_OP_R);
	if ( k > 0 ) {
		knl_memset(&h, 0, sizeof(h));
		got = 0;
		if ( ob_rea_rec(k, SHC_R_HEAD, 0, &h, sizeof(h), &got) >= E_OK && got >= (SZ)sizeof(h)
		  && h.magic == SHC_MAGIC ) {
			w->sel = (BOOL)( h.nsel > 0 );
		}
		(void)ob_cls_obj(k);
	}
}

/*
 * Whether a declared function is for the window: by what its content
 * holds, or, with links alone selected, by what one of the objects they
 * point at holds
 */
LOCAL BOOL func_for( CONST DTPROG *p, CONST DTFUNC *f, CONST FNWIN *w )
{
	if ( !w->content || p == w->owner ) {
		return FALSE;
	}
	if ( f->contents != 0 && ( f->contents & win_kinds(w) ) == 0 ) {
		return FALSE;
	}
	if ( f->programs != NULL && ( w->owner == NULL || !ids_have(f->programs, w->owner->id) ) ) {
		return FALSE;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- what was filled */

#define FE_DECL		1		/* a declared function */
#define FE_ITEM		2		/* an item a process put on the window */
#define FE_LINE		3
#define FE_SET		4		/* 機能の設定... */

typedef struct {
	UB	kind;			/* FE_* */
	BOOL	grey;
	TS_UUID	prog;			/* FE_DECL: the program object */
	ID	pid;			/* FE_ITEM: the process that put it */
	UB	code[OB_FN_CODE_MAX];
	UINT	flags;			/* OB_FN_CHANGES, OB_FN_SELECTION */
	UINT	contents;		/* FE_DECL: DT_FN_C() of the kinds it is for, 0 any */
	UB	*label;			/* (Kmalloc); NULL a line */
	BOOL	scr;			/* FE_DECL: a script's the person keeps (T_DTFUNCS) */
	TS_UUID	script, holder, vobjid;	/* the script, and the link of 機能の設定 that keeps it */
} FNENT;

/*
 * The list as filled for a window, one for each window and task a menu
 * was last filled in: a choice is that of the menu the task opened
 */
typedef struct fnfill {
	struct fnfill	*next;
	INT		wid;
	ID		tid;
	INT		n;
	FNENT		*e;		/* (Kmalloc) */
} FNFILL;

LOCAL FNFILL	*fn_fills = NULL;

LOCAL void ents_free( FNENT *e, INT n )
{
	INT	i;

	for ( i = 0; e != NULL && i < n; i++ ) {
		if ( e[i].label != NULL ) Kfree(e[i].label);
	}
	if ( e != NULL ) Kfree(e);
}

/* The fill kept for (wid, the calling task) put in place of the one before; e NULL forgets it. Under fn_mtx. */
LOCAL void fill_keep( INT wid, FNENT *e, INT n )
{
	FNFILL	**pp, *f;
	ID	tid = tk_get_tid();

	for ( pp = &fn_fills; ( f = *pp ) != NULL; pp = &f->next ) {
		if ( f->tid == tid ) break;	/* one menu open in a task at a time */
	}
	if ( f != NULL ) {
		ents_free(f->e, f->n);
		if ( e == NULL ) {
			*pp = f->next;
			Kfree(f);
			return;
		}
	} else {
		if ( e == NULL ) return;
		f = (FNFILL *)Kcalloc(1, sizeof(FNFILL));
		if ( f == NULL ) {
			ents_free(e, n);
			return;
		}
		f->next = fn_fills;
		fn_fills = f;
	}
	f->wid = wid;
	f->tid = tid;
	f->e = e;
	f->n = n;
}

/* The entry at index of what was filled for wid in the calling task, copied; FALSE none. Under fn_mtx. */
LOCAL BOOL fill_find( INT wid, INT index, FNENT *out )
{
	FNFILL	*f;
	ID	tid = tk_get_tid();

	for ( f = fn_fills; f != NULL; f = f->next ) {
		if ( f->tid == tid && f->wid == wid && index >= 0 && index < f->n ) {
			*out = f->e[index];
			out->label = NULL;
			return TRUE;
		}
	}
	return FALSE;
}

/* ---------------------------------------------------------------- filling */

typedef struct {
	FNENT	*e;
	INT	n, room;
} FNLIST;

LOCAL FNENT *ent_add( FNLIST *l, UB kind )
{
	if ( l->n == l->room ) {
		INT	room = ( l->room > 0 ) ? l->room * 2 : 16;
		FNENT	*e = (FNENT *)Kcalloc((SZ)room, sizeof(FNENT));

		if ( e == NULL ) {
			return NULL;
		}
		if ( l->e != NULL ) {
			knl_memcpy(e, l->e, sizeof(FNENT) * (SZ)l->n);
			Kfree(l->e);
		}
		l->e = e;
		l->room = room;
	}
	knl_memset(&l->e[l->n], 0, sizeof(FNENT));
	l->e[l->n].kind = kind;
	return &l->e[l->n++];
}

/* A line, unless it would stand first or after another */
LOCAL BOOL line_add( FNLIST *l )
{
	if ( l->n == 0 || l->e[l->n - 1].kind == FE_LINE ) {
		return TRUE;
	}
	return (BOOL)( ent_add(l, FE_LINE) != NULL );
}

/* The words: the label, with "(the program's name)" after it when another program's item has the same */
LOCAL UB *label_of( CONST UB *label, CONST UB *pname, BOOL clash )
{
	return clash ? dt_cat((CONST char *)label, "(", (CONST char *)pname, ")", NULL)
		     : dt_cat((CONST char *)label, NULL);
}

/*
 * The items 〈機能〉 has for window wid, in their order, with what is
 * grey: FALSE for no memory. No function at all leaves l->n 0.
 */
LOCAL BOOL fill_list( INT wid, FNLIST *l )
{
	FNWIN		w;
	DTFNREF		*r = NULL;
	FNSCR		*sc;
	T_OBWFITEM	it;
	INT		nr, i, k, nfn = 0;
	CONST DTPROG	*last = NULL;
	BOOL		ok = TRUE, objs, reqq;

	knl_memset(l, 0, sizeof(*l));
	scr_get();
	win_read_sel(wid, &w);
	/*
	 * With links alone selected the objects are worked on: one no window
	 * shows is written through its key, and one a window shows through
	 * that window's queue, so this window's queue is not asked for
	 */
	objs = (BOOL)( win_target(&w) == OB_FN_T_OBJS );
	reqq = (BOOL)( w.reqq || objs );
	fn_lock();
	nr = order_all(&r);
	sc = scr_now();
	for ( i = 0; ok && i < nr; i++ ) {
		CONST DTPROG	*p = r[i].p;
		CONST DTFUNC	*f = &p->func[r[i].fi];
		BOOL		clash = FALSE;
		FNENT		*e;
		INT		si = scr_index(sc, p);

		if ( !r[i].show || !func_for(p, f, &w) ) {
			continue;
		}
		/* the same words as another program's item shown here */
		for ( k = 0; k < nr && !clash; k++ ) {
			CONST DTFUNC *g = &r[k].p->func[r[k].fi];

			clash = (BOOL)( r[k].p != p && r[k].show && func_for(r[k].p, g, &w)
					&& knl_strcmp((CONST char *)g->label, (CONST char *)f->label) == 0 );
		}
		if ( p != last && !line_add(l) ) {
			ok = FALSE;
			break;
		}
		last = p;
		if ( ( e = ent_add(l, FE_DECL) ) == NULL
		  || ( e->label = label_of(f->label, p->name, clash) ) == NULL ) {
			ok = FALSE;
			break;
		}
		e->prog = p->uuid;
		knl_memcpy(e->code, f->code, sizeof(e->code));
		e->flags = f->flags;
		e->contents = f->contents;
		if ( si >= 0 ) {
			e->scr = TRUE;
			e->script = sc->script[si];
			e->holder = sc->conf;
			e->vobjid = sc->vobjid[si];
		}
		e->grey = (BOOL)( ( ( f->flags & OB_FN_CHANGES ) != 0 && !reqq )
				  || ( ( f->flags & OB_FN_SELECTION ) != 0 && !w.sel )
				  || knl_wmfunc_busy(wid, &p->uuid, f->code, 0) );
		nfn++;
	}
	fn_unlock();
	if ( r != NULL ) Kfree(r);
	win_done(&w);

	/* what the running processes put on the window, as they put it */
	for ( i = 0; ok && knl_wmfunc_item(wid, i, &it) >= E_OK; i++ ) {
		FNENT	*e;

		it.code[OB_FN_CODE_MAX - 1] = 0;
		it.name[OB_FN_NAME_MAX - 1] = 0;
		if ( i == 0 && !line_add(l) ) {
			ok = FALSE;
			break;
		}
		if ( ( e = ent_add(l, FE_ITEM) ) == NULL || ( e->label = dt_cat((CONST char *)it.name, NULL) ) == NULL ) {
			ok = FALSE;
			break;
		}
		e->pid = it.pid;
		knl_memcpy(e->code, it.code, sizeof(e->code));
		e->flags = it.flags;
		/* an item is given no keys of objects: it works on this window's content */
		e->grey = (BOOL)( ( ( it.flags & OB_FN_CHANGES ) != 0 && !w.reqq )
				  || ( ( it.flags & OB_FN_SELECTION ) != 0 && !w.sel )
				  || knl_wmfunc_busy(wid, NULL, it.code, it.pid) );
		nfn++;
	}
	if ( ok && nfn > 0 ) {
		FNENT	*e;

		ok = (BOOL)( line_add(l) && ( e = ent_add(l, FE_SET) ) != NULL
			     && ( e->label = dt_cat(FN_SET_LABEL, NULL) ) != NULL );
	}
	if ( !ok || nfn == 0 ) {
		ents_free(l->e, l->n);
		knl_memset(l, 0, sizeof(*l));
	}
	return ok;
}

LOCAL void func_shown( ID mid, BOOL shown )
{
	TS_UUID	od = sys_def(SYSDEF_MENU_OBJECT), td = sys_def(SYSDEF_MENU_TAIL);
	UINT	atr = shown ? 0 : MN_HIDE;

	(void)mn_chg_atr(mid, &od, "func", atr);
	(void)mn_chg_atr(mid, &td, "func", atr);
}

EXPORT void dt_func_fill( ID mid, INT wid )
{
	TS_UUID	fd = sys_def(SYSDEF_MENU_FUNC);
	FNLIST	l;
	UB	*labels = NULL, *at;
	SZ	total = 1;
	INT	i;
	BOOL	shown = FALSE;

	knl_memset(&l, 0, sizeof(l));
	if ( wid > 0 && fill_list(wid, &l) && l.n > 0 ) {
		/* the words one after another, each whole (stride 0), a line an empty one */
		for ( i = 0; i < l.n; i++ ) total += s_len(l.e[i].label) + 1;
		labels = (UB *)Kmalloc(total);
	}
	if ( labels != NULL ) {
		at = labels;
		for ( i = 0; i < l.n; i++ ) {
			SZ	n = s_len(l.e[i].label);

			if ( n > 0 ) knl_memcpy(at, l.e[i].label, n);
			at[n] = 0;
			at += n + 1;
		}
		if ( mn_set_lst(mid, &fd, "func.item", labels, 0, l.n) >= E_OK ) {
			for ( i = 0; i < l.n; i++ ) {
				if ( l.e[i].grey ) (void)mn_chg_idx(mid, &fd, "func.item", i, MN_GREY);
#ifdef USE_UITEST
				DLOG(APP, (UB *)"desktop: func item %d %s%s\n", i, l.e[i].grey ? "*" : "",
					  ( l.e[i].kind == FE_LINE ) ? (CONST UB *)"-" : l.e[i].label);	/* for the tests */
#endif
			}
			shown = TRUE;
		}
		Kfree(labels);
	}
	func_shown(mid, shown);
	fn_lock();
	if ( shown ) {
		fill_keep(wid, l.e, l.n);
	} else {
		fill_keep(wid, NULL, 0);
		ents_free(l.e, l.n);
	}
	fn_unlock();
#if USE_KTEST || defined(USE_UITEST)
	DLOG(APP, (UB *)"desktop: func menu %d\n", shown ? l.n : 0);	/* for the tests */
#endif
}

/* ---------------------------------------------------------------- choosing */

/*
 * A call made, to be started from the desktop's loop; or, for the
 * objects links alone selected point at, one to be made there (call 0,
 * objs), after the person is asked when objects no window shows are to
 * be changed
 */
typedef struct fncall {
	struct fncall	*next;
	INT		wid;
	INT		call;		/* 0 and no objs: 機能の設定... */
	TS_UUID		prog;
	UB		code[OB_FN_CODE_MAX];
	UINT		target;		/* OB_FN_T_* */
	UINT		flags;		/* OB_FN_CHANGES ... */
	ID		by;		/* who chose it, for the call made in the loop */
	UINT		how;
	INT		nobj;
	FNSEL		*objs;		/* (Kmalloc) the objects; NULL none */
	BOOL		scr;		/* a script's the person keeps: started with T_DTFUNCS */
	TS_UUID		script, holder, vobjid;
} FNCALL;

LOCAL void call_free( FNCALL *c )
{
	if ( c->objs != NULL ) Kfree(c->objs);
	Kfree(c);
}

LOCAL FNCALL	*fn_calls = NULL, **fn_calls_tail = &fn_calls;

LOCAL void call_put( FNCALL *c )
{
	fn_lock();
	c->next = NULL;
	*fn_calls_tail = c;
	fn_calls_tail = &c->next;
	fn_unlock();
}

LOCAL FNCALL *call_take( void )
{
	FNCALL	*c;

	fn_lock();
	c = fn_calls;
	if ( c != NULL ) {
		fn_calls = c->next;
		if ( fn_calls == NULL ) fn_calls_tail = &fn_calls;
	}
	fn_unlock();
	return c;
}

/*
 * The objects kept that the function is for (contents, by what each
 * holds) and that whoever chose it may read, and write when it changes
 * them: asked in that process's task, with its rights, so that the keys
 * the desktop opens later give the function nothing the person could
 * not do
 */
LOCAL void objs_keep( FNSEL *s, UINT contents, BOOL changes )
{
	UINT	ops = changes ? ( OB_OP_READ | OB_OP_WRITE ) : OB_OP_READ;
	INT	i, n = 0;

	s->kinds = 0;
	for ( i = 0; i < s->nobj; i++ ) {
		if ( s->okind[i] == 0 || s->okind[i] >= 32 ) continue;
		if ( contents != 0 && ( contents & DT_FN_C(s->okind[i]) ) == 0 ) continue;
		if ( ob_acc_obj(&s->obj[i], ops) < E_OK ) continue;
		s->obj[n] = s->obj[i];
		s->okind[n] = s->okind[i];
		s->kinds |= DT_FN_C(s->okind[n]);
		n++;
	}
	s->nobj = n;
}

LOCAL BOOL ent_do( CONST FNENT *ep, INT wid );

/* The script of entry e, for its call */
LOCAL void call_scr( FNCALL *c, CONST FNENT *e )
{
	c->scr = e->scr;
	c->script = e->script;
	c->holder = e->holder;
	c->vobjid = e->vobjid;
}

EXPORT BOOL dt_func_do( CONST T_MNSEL *sel, INT wid )
{
	TS_UUID	fd = sys_def(SYSDEF_MENU_FUNC);
	FNENT	e;
	FNCALL	*c;
	BOOL	found;

	if ( sel == NULL || ts_uuid_cmp(&sel->def, &fd) != 0 || !mn_is(sel, "func.item") ) {
		return FALSE;
	}
	fn_lock();
	found = fill_find(wid, sel->index, &e);
	fn_unlock();
	if ( !found || e.kind == FE_LINE ) {
		return TRUE;			/* nothing of it is the program's */
	}
	if ( e.kind == FE_SET ) {
		c = (FNCALL *)Kcalloc(1, sizeof(FNCALL));
		if ( c != NULL ) {
			c->wid = wid;
			call_put(c);
		}
		return TRUE;
	}
	return ent_do(&e, wid);
}

/* The function of entry e chosen on window wid: its call made, or put to be made in the loop */
LOCAL BOOL ent_do( CONST FNENT *ep, INT wid )
{
	FNENT	e = *ep;
	FNCALL	*c;
	FNWIN	w;
	UINT	how = OB_BY_PERSON, target;
	ID	by;
	INT	call = 0;
	ER	er;

	by = knl_wmobj_menu_by(&how);
	/* what it works on is what is selected now, as it was chosen */
	win_read_sel(wid, &w);
	target = win_target(&w);
	if ( e.kind == FE_DECL && target == OB_FN_T_OBJS ) {
		BOOL	more = (BOOL)( ( w.s->kinds & 0x80000000U ) != 0 );

		c = (FNCALL *)Kcalloc(1, sizeof(FNCALL));
		if ( c == NULL ) {
			win_done(&w);
			return TRUE;
		}
		c->objs = w.s;
		w.s = NULL;
		objs_keep(c->objs, e.contents, ( e.flags & OB_FN_CHANGES ) != 0);
		if ( c->objs->nobj == 0 ) {
			(void)wm_msg_put("選んだ仮身の実身には、この機能を使えません");
			call_free(c);
			return TRUE;
		}
		if ( more ) {
			(void)wm_msg_put("一度に対象にできる実身は32個までです");
		}
		c->wid = wid;
		c->prog = e.prog;
		knl_memcpy(c->code, e.code, sizeof(c->code));
		c->target = target;
		c->flags = e.flags;
		c->by = by;
		c->how = how;
		c->nobj = c->objs->nobj;
		call_scr(c, &e);
		call_put(c);			/* made in the desktop's loop, where the person may be asked */
		return TRUE;
	}
	win_done(&w);
	er = knl_wmfunc_make(wid, e.code, ( e.kind == FE_DECL ) ? &e.prog : NULL, by, how, target, &call);
	if ( er == E_LIMIT ) {
		(void)wm_msg_put("機能をこれ以上同時に実行できません");
		return TRUE;
	}
	if ( er < E_OK ) {
		DLOG(APP, (UB *)"dtfunc: %s not called (%d)\n", e.code, (INT)er);
		return TRUE;
	}
	if ( e.kind == FE_ITEM ) {
		return TRUE;			/* the process that put it is told by the window manager */
	}
	c = (FNCALL *)Kcalloc(1, sizeof(FNCALL));
	if ( c == NULL ) {
		knl_wmfunc_drop(wid, call, E_NOMEM);
		return TRUE;
	}
	c->wid = wid;
	c->call = call;
	c->prog = e.prog;
	knl_memcpy(c->code, e.code, sizeof(c->code));
	c->target = target;
	c->flags = e.flags;
	call_scr(c, &e);
	call_put(c);
	return TRUE;
}

/* ---------------------------------------------------------------- starting */

/*
 * The program of a call started, or told: a program that says "once"
 * and has a channel named with DT_RQ_TELL is told DT_HOW_FUNC there --
 * the window's UUID, the call and the code split by tabs. Otherwise it
 * is started with T_DTFUNC, its sandbox shut before its first
 * instruction. A start that fails takes the call away (dtprog.c).
 */
LOCAL void call_start( CONST FNCALL *c )
{
	CONST DTPROG	*p = c->scr ? dt_prog_find((CONST UB *)TACL_APP_ID) : dt_prog_of(&c->prog);
	T_DTFUNCS	sa;
	T_DTFUNC	a;
	ER		er;

	knl_memset(&a, 0, sizeof(a));
	if ( p == NULL || p->builtin || p->kind == DT_PK_COMMAND || wm_obj_uuid(c->wid, &a.win) < E_OK ) {
		knl_wmfunc_drop(c->wid, c->call, E_NOEXS);
		return;
	}
	if ( c->scr ) {
		/* a script's: tacl started anew for it, with the script and the link that keeps it */
		knl_memset(&sa, 0, sizeof(sa));
		knl_memcpy(sa.f.magic, DT_FUNC_MAGIC, sizeof(sa.f.magic));
		sa.f.win = a.win;
		sa.f.call = c->call;
		knl_memcpy(sa.f.code, c->code, sizeof(sa.f.code));
		sa.f.code[DT_FUNC_CODE_MAX - 1] = 0;
		sa.f.target = c->target;
		sa.f.nobj = c->nobj;
		knl_memcpy(sa.magic, DT_FUNC_SCRIPT, sizeof(sa.magic));
		sa.script = c->script;
		sa.holder = c->holder;
		sa.vobjid = c->vobjid;
		er = dt_prog_run_func(p, &sa, (SZ)sizeof(sa), c->wid, c->call);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"dtfunc: tacl for %s not started (%d)\n", c->code, (INT)er);
		}
#if USE_KTEST || defined(USE_UITEST)
		DLOG(APP, (UB *)"desktop: func script %s (%d)\n", c->code, (INT)er);	/* for the tests */
#endif
		return;
	}
	if ( p->once ) {
		char	us[TS_UUID_STRLEN + 1];
		UB	*text, num[16], tail[32];

		ts_uuid_text(&a.win, us);
		(void)tm_sprintf(num, (CONST UB *)"%d", c->call);
		(void)tm_sprintf(tail, (CONST UB *)"%u\t%d", c->target, c->nobj);
		text = dt_cat(us, "\t", (CONST char *)num, "\t", (CONST char *)c->code, "\t", (CONST char *)tail, NULL);
		if ( text != NULL ) {
			BOOL	heard = dt_prog_tell_text((CONST char *)p->id, DT_HOW_FUNC, NULL, text);

			Kfree(text);
			if ( heard ) {
#if USE_KTEST || defined(USE_UITEST)
				DLOG(APP, (UB *)"desktop: func told %s\n", p->id);	/* for the tests */
#endif
				return;
			}
		}
	}
	knl_memcpy(a.magic, DT_FUNC_MAGIC, sizeof(a.magic));
	a.call = c->call;
	knl_memcpy(a.code, c->code, sizeof(a.code));
	a.code[DT_FUNC_CODE_MAX - 1] = 0;
	a.target = c->target;
	a.nobj = c->nobj;
	er = dt_prog_run_func(p, &a, (SZ)sizeof(a), c->wid, c->call);
	if ( er < E_OK ) {
		DLOG(APP, (UB *)"dtfunc: %s for %s not started (%d)\n", p->id, c->code, (INT)er);
	}
}

/* ---------------------------------------------------------------- the objects of links alone */

#define FN_KEY_ENTER	0x28
#define FN_KEY_ESC	0x29

/*
 * 「N個の実身を変更します」 over window wid, in a warning panel of the
 * desktop's: TRUE for 〈実行〉 (Enter), FALSE for 〈取消〉 (Esc), the
 * window gone or the session ending. A change of objects no window
 * shows is not taken back by 取消, so it is asked first.
 */
LOCAL BOOL ask_change( INT wid, INT n )
{
	T_WMPANEL	*def;
	T_WMPART	*pt;
	T_WMWIN		ww;
	T_WMEV		ev;
	char		l1[64];
	INT		pid, pwid, pw, ph = 100;
	UINT		ans = WM_ANS_NONE, taken;

	(void)tm_sprintf((UB *)l1, (CONST UB *)"%d個の実身を変更します", n);
	pw = dt_pn_fit_width(l1, "変更は取消で元に戻せません", 360);
	def = dt_pn_new(DT_PNL_CHANGE, pw, ph);
	if ( def == NULL ) {
		return FALSE;
	}
	def->kind = WM_PNL_WARN;
	dt_pn_add(def, WM_PT_LABEL, 0, 14, 10, pw - 28, 22, l1);
	dt_pn_add(def, WM_PT_LABEL, 0, 14, 34, pw - 28, 22, "変更は取消で元に戻せません");
	pt = dt_pn_add(def, WM_PT_BUTTON, DT_PN_CANCEL, pw - 212, ph - 36, 94, 26, "取消");
	if ( pt != NULL ) pt->answer = WM_ANS_CANCEL;
	pt = dt_pn_add(def, WM_PT_BUTTON | P_EMPHAS, DT_PN_OK, pw - 108, ph - 36, 94, 26, "実行");
	if ( pt != NULL ) pt->answer = WM_ANS_OK;
	{
		INT	w = def->r.right - def->r.left, h = def->r.bottom - def->r.top;

		pid = ( wm_ref(wid, &ww) >= E_OK )
		    ? wm_panel_open_at(wid, def, ( ww.work.left + ww.work.right ) / 2 - w / 2,
				       ( ww.work.top + ww.work.bottom ) / 2 - h / 2)
		    : wm_panel_open_centre(wid, def);
	}
	wm_panel_free(def);
	if ( pid < 0 ) {
		return FALSE;
	}
	/* the keys the panel's, not the window's: a window that has them is told them too, and Enter would break its line */
	pwid = wm_panel_wid(pid);
	(void)wm_focus( ( pwid > 0 ) ? pwid : wid );
	wm_panel_draw(pid);
	wm_update();
#ifdef USE_UITEST
	{
		T_DPRECT	pr;

		DLOG(APP, (UB *)"desktop: func ask %d\n", n);	/* for the tests */
		if ( wm_panel_part_screen(pid, DT_PN_CANCEL, &pr) >= E_OK ) {
			DLOG(APP, (UB *)"desktop: func ask part cancel %d %d %d %d\n", (INT)pr.left, (INT)pr.top,
				  (INT)pr.right, (INT)pr.bottom);
		}
		if ( wm_panel_part_screen(pid, DT_PN_OK, &pr) >= E_OK ) {
			DLOG(APP, (UB *)"desktop: func ask part ok %d %d %d %d\n", (INT)pr.left, (INT)pr.top,
				  (INT)pr.right, (INT)pr.bottom);
		}
	}
#endif
	/* every input seen here while it is up, as the desktop's other panels take it */
	taken = wm_input_grab(WM_GRAB_SEE | WM_GRAB_KEYS);
	while ( ans != WM_ANS_OK && ans != WM_ANS_CANCEL ) {
		if ( dt_stopping() || wm_panel_wid(pid) <= 0 ) {
			ans = WM_ANS_CANCEL;
			break;
		}
		dt_requests_short();
		if ( wm_read_event(&ev, 2000) < E_OK ) {
			continue;
		}
		if ( ( ev.type == HID_EV_KEY_DOWN || ev.type == HID_EV_KEY_UP ) && ev.wid != wid && ev.wid != pwid ) {
			continue;		/* typed into another window: that window's */
		}
		if ( ev.type == HID_EV_KEY_DOWN && ( ev.code == FN_KEY_ENTER || ev.code == FN_KEY_ESC ) ) {
			UINT	code = ev.code;
			INT	k;

			ans = ( code == FN_KEY_ENTER ) ? WM_ANS_OK : WM_ANS_CANCEL;
			/* its release taken here as well, before the window has the keys again */
			for ( k = 0; k < 10 && wm_read_event(&ev, 100) >= E_OK; k++ ) {
				if ( ev.type == HID_EV_KEY_UP && ev.code == code ) break;
			}
			break;
		}
		if ( wm_panel_event(pid, &ev, &ans) < E_OK ) {
			ans = WM_ANS_CANCEL;
			break;
		}
		wm_update();
	}
	(void)wm_input_grab(taken);
	if ( wm_panel_wid(pid) > 0 ) (void)wm_panel_close(pid);
	(void)wm_focus(wid);			/* the window has the keys back */
	wm_update();
#if USE_KTEST || defined(USE_UITEST)
	DLOG(APP, (UB *)"desktop: func asked %s\n", ( ans == WM_ANS_OK ) ? "yes" : "no");	/* for the tests */
#endif
	return (BOOL)( ans == WM_ANS_OK );
}

/*
 * The keys of a call's objects, held by the desktop until the process
 * that is to take the call has: then each handed to it (ob_dup_key) and
 * told in its messages (T_DTFNKEYS), and the desktop's own let go
 */
typedef struct fngive {
	struct fngive	*next;
	INT		wid;
	INT		call;
	BOOL		changes;
	INT		n;
	T_DTFNOBJ	o[DT_FN_OBJS_MAX];
} FNGIVE;

LOCAL FNGIVE	*fn_gives = NULL;		/* the desktop's task's alone */

/* The content object and the queue window wid says (OB_WR_CONTENT): FALSE none */
LOCAL BOOL win_content( INT wid, T_OBWCONT *c )
{
	TS_UUID	wu;
	SZ	got = 0;
	ID	k;
	ER	er;

	knl_memset(c, 0, sizeof(*c));
	if ( wm_obj_uuid(wid, &wu) < E_OK || ( k = ob_opn_obj(&wu, OB_OP_R) ) <= 0 ) {
		return FALSE;
	}
	er = ob_rea_rec(k, OB_WR_CONTENT, 0, c, sizeof(*c), &got);
	(void)ob_cls_obj(k);
	return (BOOL)( er >= E_OK && got >= (SZ)sizeof(*c) && !uuid_zero(&c->content) );
}

#if USE_KTEST
LOCAL BOOL	fn_test_ask = FALSE;		/* the tests answer the question: as fn_test_yes says */
LOCAL BOOL	fn_test_yes = FALSE;
#endif

LOCAL void give_close( FNGIVE *g )
{
	INT	i;

	for ( i = 0; i < g->n; i++ ) {
		if ( g->o[i].key > 0 ) (void)ob_cls_obj(g->o[i].key);
		if ( g->o[i].ckey > 0 ) (void)ob_cls_obj(g->o[i].ckey);
		if ( g->o[i].qkey > 0 ) (void)ob_cls_obj(g->o[i].qkey);
	}
	g->n = 0;
}

/* A key of the desktop's handed to process pid with ops, 0 none */
LOCAL ID key_give( ID key, UINT ops, ID pid )
{
	ID	k;

	if ( key <= 0 ) {
		return 0;
	}
	k = ob_dup_key(key, ops, pid);
	return ( k > 0 ) ? k : 0;
}

/* The keys of g handed to process pid, DT_FN_MSG_OBJS a message */
LOCAL void give_to( FNGIVE *g, ID pid )
{
	T_TSMSG		m;
	T_DTFNKEYS	k;
	INT		i, j;
	ER		er;

	for ( i = 0; i < g->n; i += DT_FN_MSG_OBJS ) {
		knl_memset(&k, 0, sizeof(k));
		k.call = g->call;
		k.first = i;
		for ( j = 0; j < DT_FN_MSG_OBJS && i + j < g->n; j++ ) {
			CONST T_DTFNOBJ	*o = &g->o[i + j];

			k.obj[j].obj = o->obj;
			k.obj[j].kind = o->kind;
			k.obj[j].key = key_give(o->key, g->changes ? ( OB_OP_R | OB_OP_WRITE ) : OB_OP_R, pid);
			k.obj[j].ckey = key_give(o->ckey, OB_OP_R, pid);
			k.obj[j].qkey = key_give(o->qkey, OB_OP_WRITE, pid);
		}
		k.n = j;
		knl_memset(&m, 0, sizeof(m));
		m.type = DT_FN_MSG;
		m.size = (SZ)sizeof(k);
		knl_memcpy(m.body, &k, sizeof(k));
		er = ts_snd_msg(pid, &m, FN_SEND_MS);
		if ( er < E_OK ) {
			/* not told: the keys stay the process's until it ends */
			DLOG(APP, (UB *)"dtfunc: the keys of call %d not told to %d (%d)\n", g->call, (INT)pid, (INT)er);
		}
	}
#if USE_KTEST || defined(USE_UITEST)
	DLOG(APP, (UB *)"desktop: func keys %d to %d\n", g->n, (INT)pid);	/* for the tests */
#endif
}

/* The calls whose keys wait for their takers: handed on, or let go with a call that went */
LOCAL void gives_poll( void )
{
	FNGIVE	**pp = &fn_gives, *g;
	ID	pid;

	while ( ( g = *pp ) != NULL ) {
		pid = knl_wmfunc_taker(g->wid, g->call);
		if ( pid == 0 ) {
			pp = &g->next;		/* not taken yet: the call is taken away in time if it never is */
			continue;
		}
		if ( pid > 0 ) give_to(g, pid);
		give_close(g);
		*pp = g->next;
		Kfree(g);
	}
}

/*
 * The call of the objects links alone selected point at, made in the
 * desktop's loop: the person asked when objects no window shows are to
 * be changed; the call made; a key of each object opened -- of the
 * content and the queue of the window that shows it, or of its record 0,
 * kept from others' opening while it is changed -- and the program
 * started, the keys handed on once it has taken the call (gives_poll)
 */
LOCAL void objs_start( FNCALL *c )
{
	FNSEL		*s = c->objs;
	FNGIVE		*g;
	T_OBWCONT	ct;
	BOOL		changes = (BOOL)( ( c->flags & OB_FN_CHANGES ) != 0 );
	INT		i, ow, unseen = 0;
	ER		er;

	for ( i = 0; i < s->nobj; i++ ) {
		ow = wm_obj_showing_main(&s->obj[i]);
		if ( ow <= 0 ) unseen++;
	}
	if ( changes && unseen > 0 ) {
		BOOL	yes;

#if USE_KTEST
		if ( fn_test_ask ) {
			DLOG(APP, (UB *)"desktop: func ask %d\n", unseen);	/* for the tests */
			yes = fn_test_yes;
		} else
#endif
		yes = ask_change(c->wid, unseen);
		if ( !yes ) {
			return;
		}
	}
	er = knl_wmfunc_make(c->wid, c->code, &c->prog, c->by, c->how, OB_FN_T_OBJS, &c->call);
	if ( er == E_LIMIT ) {
		(void)wm_msg_put("機能をこれ以上同時に実行できません");
		return;
	}
	if ( er < E_OK ) {
		DLOG(APP, (UB *)"dtfunc: %s not called (%d)\n", c->code, (INT)er);
		return;
	}
	g = (FNGIVE *)Kcalloc(1, sizeof(FNGIVE));
	if ( g == NULL ) {
		knl_wmfunc_drop(c->wid, c->call, E_NOMEM);
		return;
	}
	g->wid = c->wid;
	g->call = c->call;
	g->changes = changes;
	for ( i = 0; i < s->nobj && g->n < DT_FN_OBJS_MAX; i++ ) {
		T_DTFNOBJ	*o = &g->o[g->n];
		ID		k;

		knl_memset(o, 0, sizeof(*o));
		o->obj = s->obj[i];
		o->kind = s->okind[i];
		ow = wm_obj_showing_main(&s->obj[i]);
		if ( ow > 0 ) {
			/* a window shows it: its program changes it, through its queue */
			if ( !win_content(ow, &ct) ) {
				DLOG(APP, (UB *)"dtfunc: an object of call %d is shown without its content\n", c->call);
				continue;
			}
			o->ckey = ob_opn_obj(&ct.content, OB_OP_R);
			if ( o->ckey <= 0 ) {
				o->ckey = 0;
				continue;
			}
			if ( changes && !uuid_zero(&ct.reqq) ) {
				o->qkey = ob_opn_obj(&ct.reqq, OB_OP_WRITE | OB_O_NOWAIT);
				if ( o->qkey <= 0 ) o->qkey = 0;
			}
			/* granted with the call, so that the taker may watch the content for its answers */
			(void)knl_wmfunc_grant_more(c->wid, c->call, &ct.content, ( o->qkey > 0 ) ? &ct.reqq : NULL);
		} else {
			k = ob_opn_obj(&s->obj[i], changes ? ( OB_OP_R | OB_OP_WRITE | OB_O_EXCL ) : OB_OP_R);
			if ( k <= 0 ) {
				DLOG(APP, (UB *)"dtfunc: an object of call %d not opened (%d)\n", c->call, (INT)k);
				continue;
			}
			o->key = k;
		}
		g->n++;
	}
	if ( g->n == 0 ) {
		knl_wmfunc_drop(c->wid, c->call, E_OBJ);
		Kfree(g);
		(void)wm_msg_put("選んだ仮身の実身を開けませんでした");
		return;
	}
	c->nobj = g->n;
	g->next = fn_gives;
	fn_gives = g;
#if USE_KTEST || defined(USE_UITEST)
	DLOG(APP, (UB *)"desktop: func objects %d of call %d (%d unseen)\n", g->n, c->call, unseen);	/* for the tests */
#endif
	call_start(c);
}

EXPORT void dt_func_poll( void )
{
	FNCALL	*c;

	scr_reap();
	while ( ( c = call_take() ) != NULL ) {
		if ( c->objs != NULL ) {
			objs_start(c);
		} else if ( c->call == 0 ) {
			dt_func_set_open(c->wid);
		} else {
			call_start(c);
		}
		call_free(c);
	}
	gives_poll();
	dt_func_only_poll();		/* a program of functions alone opened without a call: told */
}

#if USE_KTEST
/*
 * What a test looks at: the items 〈機能〉 has for window wid, one line
 * each ("-" a line, "*" before a grey one), in buf; how many
 */
EXPORT INT dt_func_test_list( INT wid, UB *buf, INT max )
{
	FNLIST	l;
	INT	i, at = 0;

	if ( max > 0 ) buf[0] = 0;
	if ( !fill_list(wid, &l) ) {
		return E_NOMEM;
	}
	for ( i = 0; i < l.n; i++ ) {
		CONST UB *s = ( l.e[i].kind == FE_LINE ) ? (CONST UB *)"-" : l.e[i].label;
		SZ	n = s_len(s);

		if ( at + (INT)n + 3 > max ) break;
		if ( l.e[i].grey ) buf[at++] = '*';
		knl_memcpy(buf + at, s, n);
		at += (INT)n;
		buf[at++] = '\n';
		buf[at] = 0;
	}
	i = l.n;
	ents_free(l.e, l.n);
	return i;
}

EXPORT INT dt_func_test_target( INT wid, UINT *p_target, TS_UUID *objs, UINT *kinds, INT max )
{
	FNWIN	w;
	INT	i, n = 0;

	win_read_sel(wid, &w);
	*p_target = win_target(&w);
	if ( w.s != NULL && w.s->target == OB_FN_T_OBJS ) {
		for ( i = 0; i < w.s->nobj && i < max; i++ ) {
			objs[i] = w.s->obj[i];
			if ( kinds != NULL ) kinds[i] = w.s->okind[i];
		}
		n = w.s->nobj;
	}
	win_done(&w);
	return n;
}

EXPORT void dt_func_test_ask( BOOL on, BOOL yes )
{
	fn_test_ask = on;
	fn_test_yes = yes;
}

EXPORT ER dt_func_test_choose( INT wid, CONST UB *id, CONST UB *code )
{
	FNLIST	l;
	INT	i;
	ER	er = E_NOEXS;

	if ( !fill_list(wid, &l) ) {
		return E_NOMEM;
	}
	for ( i = 0; i < l.n; i++ ) {
		CONST DTPROG	*p;

		if ( l.e[i].kind != FE_DECL || !s_same(l.e[i].code, (CONST char *)code) ) continue;
		fn_lock();
		p = dt_prog_of(&l.e[i].prog);
		fn_unlock();
		if ( p == NULL || !s_same(p->id, (CONST char *)id) ) continue;
		er = l.e[i].grey ? E_OBJ : ( ent_do(&l.e[i], wid) ? E_OK : E_SYS );
		break;
	}
	ents_free(l.e, l.n);
	return er;
}
#endif

/*
 * What this file's variables alone point at, let go as 強制終了 starts
 * the desktop again (desktop.h): the lists filled for the menus, the
 * calls chosen and not yet made, the objects being handed over, and the
 * mutex over them. A process's task may be in the menus' code with the
 * mutex held, so it is waited for a while first; one that does not let
 * go keeps all of it, rather than having it taken away under it.
 */
#define FN_RELEASE_MS	1000

EXPORT void dt_func_release( void )
{
	FNFILL	*f, *fn;
	FNCALL	*c, *cn;
	FNGIVE	*g, *gn;

	if ( fn_mtx > 0 && tk_loc_mtx(fn_mtx, FN_RELEASE_MS) < E_OK ) {
		DLOG(APP, (UB *)"TessronOS desktop: the menus' lists are held by another task: kept\n");
		return;
	}
	for ( f = fn_fills; f != NULL; f = fn ) {
		fn = f->next;
		ents_free(f->e, f->n);
		Kfree(f);
	}
	fn_fills = NULL;
	for ( c = fn_calls; c != NULL; c = cn ) {
		cn = c->next;
		call_free(c);
	}
	fn_calls = NULL;
	fn_calls_tail = &fn_calls;
	for ( g = fn_gives; g != NULL; g = gn ) {
		gn = g->next;
		Kfree(g);
	}
	fn_gives = NULL;
	while ( fn_scr != NULL ) {
		FNSCR	*t = fn_scr;

		fn_scr = t->next;
		scr_free(t);
	}
	while ( fn_scr_old != NULL ) {
		FNSCR	*t = fn_scr_old;

		fn_scr_old = t->next;
		scr_free(t);
	}
	if ( fn_mtx > 0 ) {
		(void)tk_unl_mtx(fn_mtx);
		(void)tk_del_mtx(fn_mtx);
		fn_mtx = 0;
	}
}
