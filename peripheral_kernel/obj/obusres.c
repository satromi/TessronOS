/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obusres.c
 *	The users' own objects, kept in USERS (design 8.7.7)
 *
 *	USERS, linked from システム with SYSROLE_USRES, links to 標準 and to
 *	one object of each person's own. A person's own object is owned by
 *	the person and closed to everyone else, and its metadata names the
 *	person ("tessronos": { "usres": { "user": UUID } }); only the system
 *	writes USERS, so no one else can put one there for them. It links to
 *	the person's objects -- the dictionary, what the converter learnt,
 *	the keys -- each with the relationship of its kind, the kind also in
 *	the object's metadata ("usres": { "kind": ... }) to find it by when
 *	the link has lost its relationship.
 *
 *	A person's own object is made from 標準: every object 標準 links to
 *	is copied as the desktop copies one (ob_dup_obj), made the person's
 *	alone, and linked with the same relationship. A kind 標準 has and the
 *	person's object lacks is copied the same way when it is asked for.
 *	Nothing found here is used unless the person owns it and it gives
 *	the group and the others nothing: a key others may read is no key.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/sysdef.h>
#include <ts/conf.h>
#include <ts/obrec.h>
#include <ts/uuid.h>
#include <ts/bytes.h>
#include <ts/wm.h>
#include "obj.h"
#include <ts/dlog.h>
#include <ts/sysnote.h>

#define UR_META_ROOM	256
#define UR_TEXT_ROOM	1024
#define UR_ROW		27		/* a closed link's row in a figure, as the definitions lay them */
#define UR_KIND_MAX	64
#define UR_NAME		"USERS"		/* the name of the users' object: its path from "/" is /USERS */
#define UR_OLD_NAME	"USRES"		/* its name before R1.600, renamed at the start */

/* The lock of what is made here, made as the system volume comes (knl_usres_start) */
LOCAL ID	ur_mtx = 0;

LOCAL void ur_lock( void )
{
	if ( ur_mtx > 0 ) (void)tk_loc_mtx(ur_mtx, TMO_FEVR);
}

LOCAL void ur_unlock( void )
{
	if ( ur_mtx > 0 ) (void)tk_unl_mtx(ur_mtx);
}

/*
 * What was found last, by user and kind (NULL kind: the own object): the
 * settings are looked for by the kernel often (knl_usres_sys), and each
 * look reads USERS and the own object. An entry is used only while its
 * object is there and still the person's alone.
 */
#define UR_CACHE	16

typedef struct {
	TS_UUID	user;
	char	kind[UR_KIND_MAX + 1];		/* "" the own object */
	TS_UUID	u;
	BOOL	used;
} URCACHE;

LOCAL URCACHE	ur_cache[UR_CACHE];
LOCAL INT	ur_cache_next = 0;
LOCAL ID	ur_cmtx = 0;

LOCAL INT ur_slen( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* Whether kind may be a word of a link's relationship */
LOCAL BOOL ur_kind_ok( CONST char *kind )
{
	INT	i;

	if ( kind == NULL || kind[0] == 0 || ur_slen(kind) > UR_KIND_MAX ) return FALSE;
	for ( i = 0; kind[i] != 0; i++ ) {
		if ( (UB)kind[i] <= ' ' || (UB)kind[i] >= 0x7f || kind[i] == '"' || kind[i] == '<'
		  || kind[i] == '>' || kind[i] == '&' || kind[i] == 0x27 ) {
			return FALSE;
		}
	}
	return TRUE;
}

LOCAL BOOL ur_kind_same( CONST char *a, CONST char *b )
{
	INT	i;

	if ( b == NULL ) b = "";
	for ( i = 0; a[i] != 0 && a[i] == b[i]; i++ ) ;
	return (BOOL)( a[i] == b[i] );
}

LOCAL BOOL ur_alone( CONST TS_UUID *u, CONST TS_UUID *user );

LOCAL BOOL ur_cache_get( CONST TS_UUID *user, CONST char *kind, TS_UUID *p_u )
{
	T_OBREF	r;
	TS_UUID	u;
	INT	i;
	BOOL	hit = FALSE;

	if ( ur_cmtx <= 0 ) return FALSE;
	(void)tk_loc_mtx(ur_cmtx, TMO_FEVR);
	for ( i = 0; i < UR_CACHE && !hit; i++ ) {
		if ( ur_cache[i].used && ts_uuid_same(&ur_cache[i].user, user) && ur_kind_same(ur_cache[i].kind, kind) ) {
			u = ur_cache[i].u;
			hit = TRUE;
			if ( ob_ref_obj(&u, &r) < E_OK || ( kind != NULL && !ur_alone(&u, user) ) ) {
				ur_cache[i].used = FALSE;
				hit = FALSE;
			}
		}
	}
	(void)tk_unl_mtx(ur_cmtx);
	if ( hit ) *p_u = u;
	return hit;
}

LOCAL void ur_cache_put( CONST TS_UUID *user, CONST char *kind, CONST TS_UUID *u )
{
	INT	i, at = -1, k;

	if ( ur_cmtx <= 0 ) return;
	if ( kind == NULL ) kind = "";
	(void)tk_loc_mtx(ur_cmtx, TMO_FEVR);
	for ( i = 0; i < UR_CACHE && at < 0; i++ ) {
		if ( ur_cache[i].used && ts_uuid_same(&ur_cache[i].user, user) && ur_kind_same(ur_cache[i].kind, kind) ) {
			at = i;
		}
	}
	if ( at < 0 ) {
		at = ur_cache_next;
		ur_cache_next = ( ur_cache_next + 1 ) % UR_CACHE;
	}
	ur_cache[at].user = *user;
	for ( k = 0; kind[k] != 0 && k < UR_KIND_MAX; k++ ) ur_cache[at].kind[k] = kind[k];
	ur_cache[at].kind[k] = 0;
	ur_cache[at].u = *u;
	ur_cache[at].used = TRUE;
	(void)tk_unl_mtx(ur_cmtx);
}

/* ---------------------------------------------------------------- what an object is */

/* An object's protection, read without asking anyone's leave (Kfree it); NULL when there is none */
LOCAL T_OBPRT *ur_prt( CONST TS_UUID *u )
{
	CONST T_OBMGR	*m = knl_ob_mgr_of(u);
	T_OBPRT		*prt = NULL;

	if ( m == NULL || m->prot == NULL || m->prot(u, &prt) < E_OK ) {
		if ( prt != NULL ) Kfree(prt);
		return NULL;
	}
	return prt;
}

/* Whether user owns u and gives the group, the others and no list anything */
LOCAL BOOL ur_alone( CONST TS_UUID *u, CONST TS_UUID *user )
{
	T_OBPRT	*prt = ur_prt(u);
	BOOL	yes;

	if ( prt == NULL ) return FALSE;
	yes = (BOOL)( ts_uuid_same(&prt->owner, user) && ( prt->mode & 0077 ) == 0 && prt->nacl == 0 );
	Kfree(prt);
	return yes;
}

/* Whether member key of u's "tessronos.usres" is the string want */
LOCAL BOOL ur_meta_is( CONST TS_UUID *u, CONST char *key, CONST char *want )
{
	UB	*j = NULL, s[UR_KIND_MAX + 1];
	INT	len, o, n, k;
	BOOL	yes = FALSE;

	len = knl_ob_meta_all(u, 0, &j, NULL);
	if ( len < 0 ) return FALSE;
	o = knl_oj_path(j, len, "tessronos", "usres");
	if ( o >= 0 && j[o] == '{' ) {
		n = knl_oj_str(j, len, knl_oj_member(j, len, o, key), s, sizeof(s));
		if ( n == ur_slen(want) ) {
			for ( k = 0; k < n && s[k] == (UB)want[k]; k++ ) ;
			yes = (BOOL)( k == n );
		}
	}
	Kfree(j);
	return yes;
}

/*
 * The dictionary of user's own the converter made in 辞書箱 before
 * USERS (theirs alone, "tessronos.userdic" true), when there is one
 */
LOCAL BOOL ur_old_dict( CONST TS_UUID *user, TS_UUID *p_u )
{
	TS_UUID	box, *lk = NULL;
	UB	*j;
	INT	cnt = 0, got = 0, i, len, o;
	BOOL	yes = FALSE;

	if ( ts_str_to_uuid(SYSDEF_DICT_BOX, &box) < E_OK || ob_lst_lnk(&box, NULL, NULL, 0, &cnt) < E_OK
	  || cnt <= 0 ) return FALSE;
	lk = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)cnt);
	if ( lk == NULL ) return FALSE;
	if ( ob_lst_lnk(&box, NULL, lk, cnt, &got) >= E_OK ) {
		for ( i = 0; i < got && i < cnt && !yes; i++ ) {
			if ( !ur_alone(&lk[i], user) ) continue;
			j = NULL;
			len = knl_ob_meta_all(&lk[i], 0, &j, NULL);
			if ( len < 0 ) continue;
			o = knl_oj_path(j, len, "tessronos", "userdic");
			if ( o >= 0 && j[o] == 't' ) {
				*p_u = lk[i];
				yes = TRUE;
			}
			Kfree(j);
		}
	}
	Kfree(lk);
	return yes;
}

/* Whether u is user's own object */
LOCAL BOOL ur_is_person( CONST TS_UUID *u, CONST TS_UUID *user )
{
	char	us[TS_UUID_STRLEN + 1];
	T_OBPRT	*prt;
	BOOL	yes;

	if ( ts_uuid_to_str(user, us, sizeof(us)) < E_OK ) return FALSE;
	prt = ur_prt(u);
	if ( prt == NULL ) return FALSE;
	yes = ts_uuid_same(&prt->owner, user);
	Kfree(prt);
	return (BOOL)( yes && ur_meta_is(u, "user", us) );
}

/* "tessronos.usres" of u set to {"kind": kind} */
LOCAL ER ur_meta_kind( CONST TS_UUID *u, CONST char *kind )
{
	UB	*j = NULL, v[UR_KIND_MAX + 16];
	INT	len, cap = 0, n;
	ER	er;

	n = knl_oj_put(v, 0, sizeof(v), "{\"kind\":");
	n = knl_oj_put_str(v, n, sizeof(v), (CONST UB *)kind);
	n = knl_oj_put(v, n, sizeof(v), "}");
	if ( n <= 0 ) return E_PAR;
	len = knl_ob_meta_all(u, UR_META_ROOM, &j, &cap);
	if ( len < 0 ) return (ER)len;
	len = knl_oj_set_path(j, len, cap, "tessronos", "usres", v, n);
	er = ( len > 0 ) ? knl_ob_meta_write(u, j, len) : E_LIMIT;
	Kfree(j);
	return er;
}

/* ---------------------------------------------------------------- record 0, a figure of links */

/* Record 0 of u read whole, room bytes more; the length, or an error */
LOCAL INT ur_rec0( CONST TS_UUID *u, INT room, UB **p_text, INT *p_cap )
{
	ID	key;
	INT	len;

	*p_text = NULL;
	key = ob_opn_obj(u, OB_OP_READ);
	if ( key < E_OK ) return (INT)key;
	len = knl_ob_rea_all(key, 0, room, p_text, p_cap);
	ob_cls_obj(key);
	if ( len < 0 && *p_text != NULL ) {
		Kfree(*p_text);
		*p_text = NULL;
	}
	return len;
}

/* Record 0 of u written whole, in one change: a reader sees the old record or the new one */
LOCAL ER ur_rec0_put( CONST TS_UUID *u, CONST UB *text, INT len )
{
	ID	key;
	ER	er;

	key = ob_opn_obj(u, OB_OP_READ | OB_OP_WRITE | OB_O_WEXCL);
	if ( key < E_OK ) return (ER)key;
	er = ob_rpl_rec(key, 0, text, (SZ)len);
	ob_cls_obj(key);
	return er;
}

/* Whether u's store counts the links of its records itself */
LOCAL BOOL ur_autoref( CONST TS_UUID *u )
{
	T_OBREF	r;

	return (BOOL)( ob_ref_obj(u, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) != 0 );
}

/*
 * The link element at or after text[from]: where it starts and ends, and
 * where in it the 36 letters of the object's identity and of the link's
 * own (vobjid, -1 none) are. FALSE when there is no more.
 */
LOCAL BOOL ur_link_at( CONST UB *t, INT len, INT from, INT *p_a, INT *p_e, INT *p_id, INT *p_vid )
{
	INT	i, j, k, v;

	for ( i = from; i + 5 < len; i++ ) {
		if ( t[i] != '<' || t[i + 1] != 'l' || t[i + 2] != 'i' || t[i + 3] != 'n' || t[i + 4] != 'k'
		  || !( t[i + 5] == ' ' || t[i + 5] == '\n' || t[i + 5] == '\t' ) ) continue;
		for ( j = i; j < len && t[j] != '>'; j++ ) ;
		if ( j >= len ) return FALSE;
		*p_id = -1;
		*p_vid = -1;
		for ( k = i; k + 4 < j; k++ ) {
			if ( t[k] == ' ' && t[k + 1] == 'i' && t[k + 2] == 'd' && t[k + 3] == '=' && t[k + 4] == '"' ) {
				INT	e = k + 5;

				for ( v = e; v < j && t[v] != '"'; v++ ) ;
				e += ts_lnk_split(t + e, v - e, NULL, NULL);
				if ( v - e >= TS_UUID_STRLEN ) *p_id = e;
			} else if ( k + 8 < j && t[k] == ' ' && t[k + 1] == 'v' && t[k + 2] == 'o' && t[k + 3] == 'b'
				 && t[k + 4] == 'j' && t[k + 5] == 'i' && t[k + 6] == 'd' && t[k + 7] == '='
				 && t[k + 8] == '"' && k + 9 + TS_UUID_STRLEN <= j ) {
				*p_vid = k + 9;
			}
		}
		*p_a = i;
		*p_e = j + 1;
		if ( *p_id < 0 ) continue;
		return TRUE;
	}
	return FALSE;
}

LOCAL BOOL ur_uuid_at( CONST UB *t, TS_UUID *p_u )
{
	char	s[TS_UUID_STRLEN + 1];
	INT	k;

	for ( k = 0; k < TS_UUID_STRLEN; k++ ) s[k] = (char)t[k];
	s[TS_UUID_STRLEN] = 0;
	return (BOOL)( ts_str_to_uuid(s, p_u) >= E_OK );
}

LOCAL void ur_uuid_put( UB *t, CONST TS_UUID *u )
{
	char	s[TS_UUID_STRLEN + 1];
	INT	k;

	if ( ts_uuid_to_str(u, s, sizeof(s)) < E_OK ) return;
	for ( k = 0; k < TS_UUID_STRLEN; k++ ) t[k] = (UB)s[k];
}

/* Whether the link element t[a..e) has role among the words of its relationship */
LOCAL BOOL ur_el_role( CONST UB *t, INT a, INT e, CONST char *role )
{
	static CONST char	attr[] = " relationship=\"";
	INT	i, k, v, w, rl = ur_slen(role);

	for ( i = a; i + (INT)sizeof(attr) - 1 < e; i++ ) {
		for ( k = 0; attr[k] != 0 && t[i + k] == (UB)attr[k]; k++ ) ;
		if ( attr[k] != 0 ) continue;
		v = i + k;
		while ( v < e && t[v] != '"' ) {
			while ( v < e && t[v] == ' ' ) v++;
			for ( w = v; w < e && t[w] != ' ' && t[w] != '"'; w++ ) ;
			if ( w - v == rl ) {
				for ( k = 0; k < rl && t[v + k] == (UB)role[k]; k++ ) ;
				if ( k == rl ) return TRUE;
			}
			v = w;
		}
		return FALSE;
	}
	return FALSE;
}

/*
 * A link to u with role put in a figure of links as a row of its own,
 * under the last (text holds max bytes): the new length, -1 for no room,
 * -2 when the record is no figure
 */
LOCAL INT ur_fig_add( UB *text, INT len, INT max, CONST char *role, CONST TS_UUID *u )
{
	static CONST char	tail[] = "</figure>";
	UB	el[512];
	TS_UUID	vobj;
	INT	at = -1, rows = 0, i, k, n, a, e, id, vid;

	for ( i = 0; i + (INT)sizeof(tail) - 1 <= len; i++ ) {
		for ( k = 0; tail[k] != 0 && text[i + k] == (UB)tail[k]; k++ ) ;
		if ( tail[k] == 0 ) at = i;
	}
	if ( at < 0 ) return -2;
	for ( e = 0; ur_link_at(text, len, e, &a, &e, &id, &vid); ) rows++;
	if ( ts_gen_uuid(&vobj) < E_OK ) return -1;
	n = knl_oj_put(el, 0, sizeof(el), "<link id=\"");
	n = knl_oj_put(el, n, sizeof(el), "000000000000000000000000000000000000_0.xtad\" relationship=\"");
	n = knl_oj_put(el, n, sizeof(el), role);
	n = knl_oj_put(el, n, sizeof(el), "\" vobjid=\"000000000000000000000000000000000000\" vobjleft=\"8\" vobjtop=\"");
	n = knl_oj_put_num(el, n, sizeof(el), (D)( 8 + UR_ROW * rows ));
	n = knl_oj_put(el, n, sizeof(el), "\" vobjright=\"169\" vobjbottom=\"");
	n = knl_oj_put_num(el, n, sizeof(el), (D)( 8 + UR_ROW * rows + 19 ));
	n = knl_oj_put(el, n, sizeof(el), "\" height=\"19\" chsz=\"14\" frcol=\"#000000\" chcol=\"#000000\""
		       " tbcol=\"#ffffff\" bgcol=\"#ffffff\" pictdisp=\"true\" namedisp=\"true\" framedisp=\"true\"/>\n");
	if ( n <= 0 ) return -1;
	ur_uuid_put(el + 10, u);
	for ( i = 0; i + 8 < n; i++ ) {
		if ( el[i] == 'v' && el[i + 1] == 'o' && el[i + 2] == 'b' && el[i + 3] == 'j'
		  && el[i + 4] == 'i' && el[i + 5] == 'd' && el[i + 6] == '=' ) {
			ur_uuid_put(el + i + 8, &vobj);
			break;
		}
	}
	if ( len + n > max ) return -1;
	for ( k = len - 1; k >= at; k-- ) text[k + n] = text[k];
	for ( k = 0; k < n; k++ ) text[at + k] = el[k];
	return len + n;
}

/*
 * The link of box with role set to point at target: in place of the one
 * there, or as a row of its own; counted in, and what it pointed at
 * before counted out, where the store does not count
 */
LOCAL ER ur_link_set( CONST TS_UUID *box, CONST char *role, CONST TS_UUID *target, BOOL list )
{
	UB	*text = NULL;
	INT	len, cap = 0, n;
	TS_UUID	old, vobj;
	BOOL	had = FALSE;
	ER	er;

	knl_memset(&old, 0, sizeof(old));
	len = ur_rec0(box, UR_TEXT_ROOM, &text, &cap);
	if ( len < 0 ) return (ER)len;
	if ( !list && cf_link_get(text, len, role, &old) ) {
		had = TRUE;
		if ( ts_gen_uuid(&vobj) < E_OK ) {
			Kfree(text);
			return E_SYS;
		}
		n = cf_link_put(text, len, cap, role, target, &vobj, "", &old);
	} else {
		n = ur_fig_add(text, len, cap, role, target);
	}
	er = ( n == -2 ) ? E_OBJ : ( n < 0 ) ? E_LIMIT : ur_rec0_put(box, text, n);
	Kfree(text);
	if ( er >= E_OK && !ur_autoref(box) && !( had && ts_uuid_same(&old, target) ) ) {
		(void)ob_lnk_obj(target);
		if ( had ) (void)ob_unl_obj(&old);
	}
	return er;
}

/* ---------------------------------------------------------------- USERS and 標準 */

LOCAL BOOL ur_root( TS_UUID *p_u )
{
	T_OBREF	r;

	return (BOOL)( knl_sys_find(SYSROLE_USRES, SYSDEF_USRES, p_u) && ob_ref_obj(p_u, &r) >= E_OK );
}

LOCAL BOOL ur_default( TS_UUID *p_u )
{
	UB	*text = NULL;
	INT	len;
	TS_UUID	root;
	T_OBREF	r;
	BOOL	hit = FALSE;

	if ( ur_root(&root) ) {
		len = ur_rec0(&root, 0, &text, NULL);
		hit = (BOOL)( len > 0 && cf_link_get(text, len, USRES_ROLE_DEFAULT, p_u) && ob_ref_obj(p_u, &r) >= E_OK );
		if ( text != NULL ) Kfree(text);
	}
	return (BOOL)( hit || ( ts_str_to_uuid(SYSDEF_USRES_DEFAULT, p_u) >= E_OK && ob_ref_obj(p_u, &r) >= E_OK ) );
}

/* user's own object, found among those USERS links to */
LOCAL ER ur_person( CONST TS_UUID *user, TS_UUID *p_u )
{
	UB	*text = NULL;
	INT	len, i;
	TS_UUID	root, u;
	ER	er = E_NOEXS;

	if ( !ur_root(&root) ) return E_NOEXS;
	len = ur_rec0(&root, 0, &text, NULL);
	for ( i = 0; len > 0 && er < E_OK && cf_link_nth(text, len, USRES_ROLE_PERSON, i, &u); i++ ) {
		if ( ur_is_person(&u, user) ) {
			*p_u = u;
			er = E_OK;
		}
	}
	if ( text != NULL ) Kfree(text);
	return er;
}

/* Whether USERS links to anyone's own object yet */
LOCAL BOOL ur_any_person( void )
{
	UB	*text = NULL;
	INT	len;
	TS_UUID	root, u;
	BOOL	any;

	if ( !ur_root(&root) ) return FALSE;
	len = ur_rec0(&root, 0, &text, NULL);
	any = (BOOL)( len > 0 && cf_link_get(text, len, USRES_ROLE_PERSON, &u) );
	if ( text != NULL ) Kfree(text);
	return any;
}

/* A box of links, of a fixed identity when uuid is not NULL, linked from where with role */
LOCAL ER ur_make_box( CONST char *uuid, CONST char *name, CONST char *usres, CONST TS_UUID *grp,
		      CONST TS_UUID *where, CONST char *role, TS_UUID *p_u )
{
	static CONST char	fig[] = "<tad version=\"1.0\" encoding=\"UTF-8\">\n<figure>\n</figure>\n</tad>\n";
	T_OBCRE	c;
	T_OBPRT	p;
	UB	j[512];
	INT	n, recno = -1;
	SZ	asz = 0;
	ID	key;
	ER	er;

	n = knl_oj_put(j, 0, sizeof(j), "{\"name\":");
	n = knl_oj_put_str(j, n, sizeof(j), (CONST UB *)name);
	n = knl_oj_put(j, n, sizeof(j), ",\"relationship\":[],\"linktype\":false,\"refCount\":0,\"recordCount\":1,"
		       "\"editable\":true,\"deletable\":false,\"readable\":true,"
		       "\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\",\"defaultOpen\":true}},"
		       "\"tessronos\":{\"update\":\"links\",\"usres\":");
	n = knl_oj_put(j, n, sizeof(j), usres);
	n = knl_oj_put(j, n, sizeof(j), "}}");
	if ( n <= 0 ) return E_LIMIT;
	knl_memset(&p, 0, sizeof(p));
	p.owner = ob_user_system;
	p.group = *grp;
	p.mode = 0755;
	p.attr = OB_A_PERM;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = j;
	c.jsonsz = n;
	c.prt = &p;
	c.near = *where;
	if ( uuid != NULL && ts_str_to_uuid(uuid, &c.uuid) < E_OK ) return E_SYS;
	er = ob_cre_obj(&c, p_u);
	if ( er < E_OK ) return er;
	key = ob_opn_obj(p_u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
	er = ( key > 0 ) ? E_OK : ( key < 0 ) ? (ER)key : E_SYS;
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, fig, (SZ)( sizeof(fig) - 1 ), &asz);
	if ( key > 0 ) ob_cls_obj(key);
	if ( er >= E_OK ) er = ur_link_set(where, role, p_u, FALSE);
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/* USERS and 標準, made when the volume has neither (one made before R1.600) */
LOCAL ER ur_roots( void )
{
	TS_UUID	sys, root, std;
	ER	er = E_OK;

	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &sys) < E_OK ) return E_SYS;
	if ( !ur_root(&root) ) {
		er = ur_make_box(SYSDEF_USRES, UR_NAME, "{\"root\":true}", &ob_group_users, &sys, SYSROLE_USRES, &root);
		DLOG(OB, (UB *)"usres: USERS made (%d)\n", (INT)er);
		if ( er < E_OK ) return er;
	}
	if ( !ur_default(&std) ) {
		er = ur_make_box(SYSDEF_USRES_DEFAULT, "標準", "{\"default\":true}", &ob_group_admin, &root,
				 USRES_ROLE_DEFAULT, &std);
		DLOG(OB, (UB *)"usres: 標準 made (%d)\n", (INT)er);
	}
	return er;
}

/*
 * "/" (the tree of paths, SYSDEF_ROOT) linked to USERS, once: through it a
 * POSIX or Linux program reaches its person's own object by a path, its
 * HOME (lib/libts/ts_home.c). USERS shows the others the names alone;
 * each own object is its person's (0700), the object layer judging.
 */
LOCAL ER ur_root_path( CONST TS_UUID *usres )
{
	UB	*text = NULL;
	INT	len;
	TS_UUID	top, u;
	BOOL	has;
	T_OBREF	r;

	if ( !knl_sys_find(SYSROLE_ROOT, SYSDEF_ROOT, &top) || ob_ref_obj(&top, &r) < E_OK ) return E_NOEXS;
	len = ur_rec0(&top, 0, &text, NULL);
	if ( len < 0 ) return (ER)len;
	has = (BOOL)( cf_link_get(text, len, SYSROLE_USRES, &u) && ts_uuid_same(&u, usres) );
	Kfree(text);
	if ( has ) return E_OK;
	return ur_link_set(&top, SYSROLE_USRES, usres, FALSE);
}

/* Whether the name of u is name, the ASCII letters without regard to case when fold */
LOCAL BOOL ur_named( CONST TS_UUID *u, CONST char *name, BOOL fold )
{
	UB	*n, a, b;
	SZ	len = 0;
	ER	er = E_OK;
	INT	i, nl = (INT)knl_strlen(name);
	BOOL	same;

	n = knl_ob_name(u, &len, &er);
	if ( n == NULL ) return FALSE;
	for ( i = 0; n[i] != 0; i++ ) ;
	same = (BOOL)( i == nl );
	for ( i = 0; same && i < nl; i++ ) {
		a = n[i];
		b = (UB)name[i];
		if ( fold && a >= 'a' && a <= 'z' ) a = (UB)( a - 'a' + 'A' );
		if ( fold && b >= 'a' && b <= 'z' ) b = (UB)( b - 'a' + 'A' );
		same = (BOOL)( a == b );
	}
	Kfree(n);
	return same;
}

/*
 * USERS named "USRES", its name before R1.600, renamed "USERS": the name
 * its path from "/" is shown by (HOME, /USERS/<名前>). It is found by its
 * relationship, never by its name, so its identity, its relationships and
 * its metadata's keys (system.usres, tessronos.usres.*) stay as they are,
 * for the volumes written before. Any other name is one the administrator
 * gave it and is kept. While "/" links to another object named USERS
 * (the file layer names links without regard to case), the old name is
 * kept too, since the path to it would then be shown with "~2". A
 * symbolic link holding "/USRES/..." is not rewritten: the system does not
 * change what a link says, as on Linux.
 */
LOCAL ER ur_rename( CONST TS_UUID *usres )
{
	static CONST char	names[] = "{\"ja\":\"" UR_NAME "\",\"en\":\"" UR_NAME "\"}";
	UB	*j = NULL, v[32];
	TS_UUID	top, other[4];
	INT	len, cap = 0, n, cnt = 0, i, root;
	ID	key;
	ER	er;

	if ( !ur_named(usres, UR_OLD_NAME, FALSE) ) return E_OK;
	if ( knl_sys_find(SYSROLE_ROOT, SYSDEF_ROOT, &top)
	  && ob_lst_lnk(&top, (CONST UB *)UR_NAME, other, 4, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 4; i++ ) {
			if ( !ts_uuid_same(&other[i], usres) ) {
				DLOG(OB, (UB *)"usres: \"/\" has " UR_NAME " already: " UR_OLD_NAME " kept\n");
				return E_OBJ;
			}
		}
	}
	len = knl_ob_meta_all(usres, UR_META_ROOM, &j, &cap);
	if ( len < 0 ) return (ER)len;
	root = knl_oj_root(j, len);
	n = knl_oj_put_str(v, 0, sizeof(v), (CONST UB *)UR_NAME);
	len = ( root >= 0 && n > 0 ) ? knl_oj_set(j, len, cap, root, "name", v, n) : -1;
	if ( len > 0 && knl_oj_path(j, len, "tessronos", "names") >= 0 ) {
		len = knl_oj_set_path(j, len, cap, "tessronos", "names", (CONST UB *)names, (INT)( sizeof(names) - 1 ));
	}
	/* through a key, so that the boxes listing it ("/", システム) and their watchers see the new name */
	key = ( len > 0 ) ? ob_opn_obj(usres, OB_OP_ATRRD | OB_OP_ATRWR) : (ID)E_LIMIT;
	er = ( key > 0 ) ? ob_set_atr(key, j, (SZ)len) : ( key < 0 ) ? (ER)key : E_SYS;
	if ( key > 0 ) (void)ob_cls_obj(key);
	Kfree(j);
	DLOG(OB, (UB *)"usres: " UR_OLD_NAME " renamed " UR_NAME " (%d)\n", (INT)er);
	return er;
}

/* ---------------------------------------------------------------- the person's objects */

/* user's name and first group, as their account says; 利用者's when it has none */
LOCAL void ur_account( CONST TS_UUID *user, UB *name, INT max, TS_UUID *grp )
{
	static CONST char	person[] = "利用者";
	UB	*j = NULL, us[TS_UUID_STRLEN + 1];
	INT	len, u, arr, pos, e, i;

	for ( i = 0; person[i] != 0 && i < max - 1; i++ ) name[i] = (UB)person[i];
	name[i] = 0;
	*grp = ob_group_users;
	len = knl_ob_meta_all(user, 0, &j, NULL);
	if ( len < 0 ) return;
	u = knl_oj_path(j, len, "tessronos", "user");
	if ( u >= 0 && j[u] == '{' ) {
		if ( knl_oj_str(j, len, knl_oj_member(j, len, u, "name"), name, max) <= 0 ) {
			for ( i = 0; person[i] != 0 && i < max - 1; i++ ) name[i] = (UB)person[i];
			name[i] = 0;
		}
		arr = knl_oj_member(j, len, u, "groups");
		pos = arr;
		while ( arr >= 0 && ( e = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
			if ( knl_oj_str(j, len, e, us, sizeof(us)) == TS_UUID_STRLEN
			  && ts_str_to_uuid((CONST char *)us, grp) >= E_OK
			  && !ts_uuid_same(grp, &ob_group_admin) ) {
				break;
			}
			*grp = ob_group_users;
		}
	}
	Kfree(j);
}

LOCAL ER ur_copy_one( CONST TS_UUID *src, CONST TS_UUID *user, CONST TS_UUID *grp, TS_UUID *p_u )
{
	T_OBPRT	*sp, p;
	ER	er;

	sp = ur_prt(src);
	knl_memset(&p, 0, sizeof(p));
	p.owner = *user;
	p.group = *grp;
	p.mode = ( sp != NULL ) ? ( sp->mode & 0700 ) : 0600;
	if ( sp != NULL ) Kfree(sp);
	er = ob_dup_obj(src, NULL, p_u);
	if ( er < E_OK ) return er;
	er = ob_set_prt(p_u, &p);
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/*
 * The browser's stores the machine's 学習箱 links to: the browser finds
 * them by their fixed identities, so a person's copy of the box does not
 * take them (they stay the machine's until the browser asks USERS)
 */
LOCAL CONST char *CONST ur_not_copied[] = {
	SYSDEF_BROWSER_COOKIE, SYSDEF_BROWSER_STORAGE, SYSDEF_BROWSER_CACHE,
	SYSDEF_BROWSER_EXT, SYSDEF_BROWSER_SAVE
};

LOCAL BOOL ur_left_out( CONST TS_UUID *u )
{
	TS_UUID	f;
	UINT	i;

	for ( i = 0; i < sizeof(ur_not_copied) / sizeof(ur_not_copied[0]); i++ ) {
		if ( ts_str_to_uuid(ur_not_copied[i], &f) >= E_OK && ts_uuid_same(&f, u) ) return TRUE;
	}
	return FALSE;
}

/*
 * src copied as the desktop copies one, made user's alone (group grp):
 * the owner's bits of src kept, nothing for anyone else. The objects it
 * links to with USRES_K_SAMPLE (the samples of the first window) are
 * copied the same way and its links made to point at the copies; its
 * other links (the system's 原紙箱, 操作説明) point at what they did.
 * deep: every object it links to is copied (a 学習箱, whose files the
 * person's conversion writes), but for those ur_left_out names, whose
 * links are taken out of the copy.
 */
LOCAL ER ur_copy( CONST TS_UUID *src, CONST TS_UUID *user, CONST TS_UUID *grp, BOOL deep, TS_UUID *p_u )
{
	UB	*text = NULL;
	INT	len, a, e = 0, id, vid, k;
	TS_UUID	s, c;
	BOOL	auto_ref, wrote = FALSE;
	ER	er;

	er = ur_copy_one(src, user, grp, p_u);
	if ( er < E_OK ) return er;
	len = ur_rec0(p_u, 0, &text, NULL);
	if ( len <= 0 ) return E_OK;
	auto_ref = ur_autoref(p_u);
	while ( ur_link_at(text, len, e, &a, &e, &id, &vid) ) {
		if ( !ur_uuid_at(text + id, &s) ) continue;
		if ( deep && ur_left_out(&s) ) {
			/* the element and the line end after it taken out */
			if ( e < len && text[e] == '\n' ) e++;
			for ( k = e; k < len; k++ ) text[a + k - e] = text[k];
			len -= e - a;
			e = a;
			wrote = TRUE;
			if ( !auto_ref ) (void)ob_unl_obj(&s);
			continue;
		}
		if ( !deep && !ur_el_role(text, a, e, USRES_K_SAMPLE) ) continue;
		if ( ur_copy_one(&s, user, grp, &c) < E_OK ) continue;	/* left pointing at the original */
		ur_uuid_put(text + id, &c);
		wrote = TRUE;
		if ( !auto_ref ) {
			(void)ob_lnk_obj(&c);
			(void)ob_unl_obj(&s);
		}
	}
	if ( wrote ) (void)ur_rec0_put(p_u, text, len);
	Kfree(text);
	return E_OK;
}

/* Whether objects of kind are copied with what they link to */
LOCAL BOOL ur_deep( CONST char *kind )
{
	return ur_kind_same(kind, USRES_K_LEARN);
}

/*
 * What the persons there are when USERS first comes (the first start of
 * R1.600) take over from the machine: the first window, ユーザ情報, 小物の
 * 設定 and 機能の設定 the machine has had, each copied in place of 標準's,
 * so that nothing they had arranged is lost. Persons made after that
 * start from 標準.
 */
LOCAL CONST struct {
	CONST char	*kind;
	CONST char	*role;		/* NULL: by the fixed identity alone */
	CONST char	*fixed;
} ur_takeover[] = {
	{ USRES_K_CABINET,	NULL,			SYSDEF_CABINET },
	{ USRES_K_CONF_USER,	SYSROLE_CONF_USER,	SYSDEF_CONF_USER },
	{ USRES_K_CONF_ACC,	SYSROLE_CONF_ACC,	SYSDEF_CONF_ACC },
	{ USRES_K_CONF_FUNC,	SYSROLE_CONF_FUNC,	SYSDEF_CONF_FUNC },
	{ USRES_K_USERDIC,	NULL,			SYSDEF_DICT_USER },	/* 利用者's words */
	{ USRES_K_LEARN,	SYSROLE_LEARN,		SYSDEF_LEARN_BOX },	/* the shared 学習箱 */
};

LOCAL BOOL	ur_taking_over = FALSE;		/* the persons now made take over the machine's */

/*
 * The colour scheme and the wallpaper were the machine's before they were
 * each person's (usres.conf.look, design 8.7.8): at the first start that
 * has them so (no CF_LOOK_TAKEN line in the machine's settings), every
 * look made -- for the persons USERS has, and for those made then --
 * takes the machine's lines and link in place of 標準's, so that nobody
 * loses the look they had. Persons made after that start from 標準. The
 * machine's lines are left, as the login screen's and for a system before.
 */
LOCAL BOOL	ur_look_taking = FALSE;

LOCAL void ur_look_take( CONST TS_UUID *look )
{
	ER	er = knl_look_take_machine(look);

	DLOG(OB, (UB *)"usres: the machine's colour scheme and wallpaper taken into a look (%d)\n", (INT)er);
}

/*
 * The machine's object a link of 標準 is to be taken over from, when one
 * is. *p_own: it is user's own already (their dictionary in 辞書箱), to
 * be linked as it is rather than copied; that is so whenever they have
 * one, whether the machine's are taken over or not.
 */
LOCAL BOOL ur_machine_of( CONST UB *t, INT a, INT e, CONST TS_UUID *user, TS_UUID *p_u, BOOL *p_own )
{
	T_OBREF	r;
	UINT	i;

	*p_own = FALSE;
	if ( ur_el_role(t, a, e, USRES_K_USERDIC) && ur_old_dict(user, p_u) ) {
		*p_own = TRUE;
		return TRUE;
	}
	if ( !ur_taking_over ) return FALSE;
	for ( i = 0; i < sizeof(ur_takeover) / sizeof(ur_takeover[0]); i++ ) {
		if ( !ur_el_role(t, a, e, ur_takeover[i].kind) ) continue;
		/* the machine's, by the root's link: knl_sys_find answers the person's for these */
		if ( ur_takeover[i].role != NULL && knl_conf_link_get(SYSDEF_SYSTEM_BOX, ur_takeover[i].role, p_u)
		  && ob_ref_obj(p_u, &r) >= E_OK ) {
			return TRUE;
		}
		return (BOOL)( ts_str_to_uuid(ur_takeover[i].fixed, p_u) >= E_OK && ob_ref_obj(p_u, &r) >= E_OK );
	}
	return FALSE;
}

/*
 * The figure of user's own object made from 標準's: each link with the
 * object it points at copied, the person's alone; a link whose object
 * cannot be copied is left out. The copies made, in made[] (nmade);
 * *p_own, the place in made[] of an object of the person's own linked
 * as it is (-1 none), which is not to be deleted should the rest fail.
 */
LOCAL INT ur_fill( CONST UB *std, INT slen, CONST UB *name, CONST TS_UUID *user, CONST TS_UUID *grp,
		   UB *out, INT max, TS_UUID *made, INT room, INT *p_nmade, INT *p_own )
{
	static CONST char	head1[] = "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"";
	static CONST char	head2[] = "\">\n<figure>\n";
	static CONST char	tail[] = "</figure>\n</tad>\n";
	INT	n = 0, a, e = 0, id, vid, k, nm;
	TS_UUID	src, dst, vobj, mach;
	BOOL	own;

	*p_nmade = 0;
	*p_own = -1;
	n = knl_oj_put(out, n, max, head1);
	for ( k = 0; name[k] != 0 && n > 0 && n < max; k++ ) {
		/* a name with letters of XML's own does not go in the attribute */
		out[n++] = ( name[k] == '"' || name[k] == '<' || name[k] == '>' || name[k] == '&' ) ? '_' : name[k];
	}
	n = knl_oj_put(out, n, max, head2);
	while ( n > 0 && std != NULL && ur_link_at(std, slen, e, &a, &e, &id, &vid) ) {
		if ( !ur_uuid_at(std + id, &src) || *p_nmade >= room ) continue;
		if ( ur_machine_of(std, a, e, user, &mach, &own) ) {
			UINT	q;
			BOOL	deep = FALSE;

			for ( q = 0; q < sizeof(ur_takeover) / sizeof(ur_takeover[0]); q++ ) {
				if ( ur_el_role(std, a, e, ur_takeover[q].kind) ) deep = ur_deep(ur_takeover[q].kind);
			}
			if ( own ) {
				dst = mach;
				*p_own = *p_nmade;
			}
			if ( own || ur_copy(&mach, user, grp, deep, &dst) >= E_OK ) {
				for ( q = 0; q < sizeof(ur_takeover) / sizeof(ur_takeover[0]); q++ ) {
					if ( ur_el_role(std, a, e, ur_takeover[q].kind) ) {
						(void)ur_meta_kind(&dst, ur_takeover[q].kind);
					}
				}
				DLOG(OB, (UB *)( own ? "usres: the person's own dictionary taken in\n"
						      : "usres: the machine's taken over\n" ));
				goto made;
			}
		}
		if ( ur_copy(&src, user, grp, FALSE, &dst) < E_OK ) {
			DLOG(OB, (UB *)"usres: an object of 標準 not copied\n");
			continue;
		}
		if ( ur_look_taking && ur_el_role(std, a, e, USRES_K_CONF_LOOK) ) {
			ur_look_take(&dst);
		}
	    made:
		made[(*p_nmade)++] = dst;
		nm = e - a;
		if ( n + nm + 1 > max ) {
			n = -1;
			break;
		}
		for ( k = 0; k < nm; k++ ) out[n + k] = std[a + k];
		ur_uuid_put(out + n + ( id - a ), &dst);
		if ( vid >= 0 && ts_gen_uuid(&vobj) >= E_OK ) ur_uuid_put(out + n + ( vid - a ), &vobj);
		n += nm;
		out[n++] = '\n';
	}
	return ( n > 0 ) ? knl_oj_put(out, n, max, tail) : -1;
}

/* user's own object made from 標準 and linked from USERS (the lock held, a task of the kernel) */
LOCAL ER ur_make_person( CONST TS_UUID *user, TS_UUID *p_u )
{
	TS_UUID	root, std, grp, *made = NULL;
	T_OBCRE	c;
	T_OBPRT	p;
	UB	*j = NULL, *stext = NULL, *out = NULL, name[128];
	char	us[TS_UUID_STRLEN + 1];
	INT	n, slen = 0, olen, nmade = 0, room, i, recno = -1, own = -1;
	SZ	asz = 0;
	ID	key;
	ER	er;

	if ( !ur_root(&root) || ts_uuid_to_str(user, us, sizeof(us)) < E_OK ) return E_NOEXS;
	ur_account(user, name, sizeof(name), &grp);
	if ( ur_default(&std) ) {
		slen = ur_rec0(&std, 0, &stext, NULL);
		if ( slen < 0 ) slen = 0;
	}
	room = 4;
	for ( i = 0; i + 5 < slen; i++ ) {
		if ( stext[i] == '<' && stext[i + 1] == 'l' ) room++;
	}
	j = (UB *)Kmalloc(768);
	made = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)room);
	out = (UB *)Kmalloc((SZ)( slen + 512 ));
	if ( j == NULL || made == NULL || out == NULL ) {
		er = E_NOMEM;
		goto out;
	}
	n = knl_oj_put(j, 0, 768, "{\"name\":");
	n = knl_oj_put_str(j, n, 768, name);
	n = knl_oj_put(j, n, 768, ",\"relationship\":[],\"linktype\":false,\"refCount\":0,\"recordCount\":1,"
		       "\"editable\":true,\"deletable\":false,\"readable\":true,"
		       "\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\",\"defaultOpen\":true}},"
		       "\"tessronos\":{\"usres\":{\"user\":\"");
	n = knl_oj_put(j, n, 768, us);
	n = knl_oj_put(j, n, 768, "\"}}}");
	if ( n <= 0 ) {
		er = E_LIMIT;
		goto out;
	}
	knl_memset(&p, 0, sizeof(p));
	p.owner = *user;
	p.group = grp;
	p.mode = 0700;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = j;
	c.jsonsz = n;
	c.prt = &p;
	c.near = root;
	er = ob_cre_obj(&c, p_u);
	if ( er < E_OK ) goto out;

	olen = ur_fill(stext, slen, name, user, &grp, out, slen + 512, made, room, &nmade, &own);
	key = ob_opn_obj(p_u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
	er = ( olen < 0 ) ? E_LIMIT : ( key > 0 ) ? E_OK : ( key < 0 ) ? (ER)key : E_SYS;
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, out, (SZ)olen, &asz);
	if ( key > 0 ) ob_cls_obj(key);
	if ( er >= E_OK && !ur_autoref(p_u) ) {
		for ( i = 0; i < nmade; i++ ) (void)ob_lnk_obj(&made[i]);
	}
	if ( er >= E_OK ) er = ur_link_set(&root, USRES_ROLE_PERSON, p_u, TRUE);
	if ( er < E_OK ) {
		for ( i = 0; i < nmade; i++ ) {
			if ( i != own ) (void)ob_del_obj(&made[i]);
		}
		(void)ob_del_obj(p_u);
	} else if ( own >= 0 && ts_str_to_uuid(SYSDEF_DICT_BOX, &std) >= E_OK ) {
		/* the person's dictionary is theirs now by USERS alone */
		(void)knl_obj_link_del(&std, &made[own]);
	}
	DLOG(OB, (UB *)"usres: the own object of %s made from 標準, %d objects (%d)\n", us, nmade, (INT)er);
    out:
	if ( j != NULL ) Kfree(j);
	if ( made != NULL ) Kfree(made);
	if ( out != NULL ) Kfree(out);
	if ( stext != NULL ) Kfree(stext);
	return er;
}

EXPORT ER knl_usres_ready( CONST TS_UUID *user, TS_UUID *p_uuid )
{
	TS_UUID	u;
	ER	er;

	if ( user == NULL || ts_uuid_same(user, &ob_user_system) ) return E_PAR;
	if ( ur_person(user, &u) >= E_OK ) {
		if ( p_uuid != NULL ) *p_uuid = u;
		return E_OK;
	}
	if ( ts_get_pid() > 0 ) return E_NOEXS;		/* made only with the system's rights */
	ur_lock();
	er = ur_person(user, &u);			/* another made it meanwhile */
	if ( er < E_OK ) {
		er = ur_make_person(user, &u);
		if ( er >= E_OK ) knl_ob_passwd_kick();	/* a HOME now */
	}
	ur_unlock();
	if ( er >= E_OK && p_uuid != NULL ) *p_uuid = u;
	return er;
}

/*
 * The object of kind the person's own object links to: by the link's
 * relationship, or else by what the objects it links to say they are,
 * the link then given the relationship again
 */
LOCAL ER ur_kind( CONST TS_UUID *person, CONST TS_UUID *user, CONST char *kind, TS_UUID *p_u )
{
	UB	*text = NULL;
	INT	len, cap = 0, a, e = 0, id, vid, n;
	TS_UUID	u;
	T_OBREF	r;
	ER	er = E_NOEXS;

	len = ur_rec0(person, UR_TEXT_ROOM, &text, &cap);
	if ( len < 0 ) return (ER)len;
	if ( cf_link_get(text, len, kind, &u) && ob_ref_obj(&u, &r) >= E_OK ) {
		er = ur_alone(&u, user) ? E_OK : E_OACV;
	} else {
		while ( er < E_OK && ur_link_at(text, len, e, &a, &e, &id, &vid) ) {
			if ( ur_uuid_at(text + id, &u) && ur_alone(&u, user) && ur_meta_is(&u, "kind", kind) ) {
				er = E_OK;
				n = cf_link_tag(text, len, cap, &u, kind);
				if ( n > 0 && n != len ) (void)ur_rec0_put(person, text, n);
			}
		}
	}
	if ( er >= E_OK ) *p_u = u;
	Kfree(text);
	return er;
}

EXPORT ER knl_usres_find( CONST TS_UUID *user, CONST char *kind, UINT mode, TS_UUID *p_uuid )
{
	TS_UUID	person, std, src, grp, u;
	UB	*text = NULL, name[8];
	INT	len;
	ER	er;

	if ( user == NULL || p_uuid == NULL || ts_uuid_same(user, &ob_user_system) ) return E_PAR;
	if ( kind != NULL && !ur_kind_ok(kind) ) return E_PAR;
	if ( ur_cache_get(user, kind, p_uuid) ) return E_OK;
	er = ( mode & OB_USR_MAKE ) ? knl_usres_ready(user, &person) : ur_person(user, &person);
	if ( er < E_OK ) return er;
	if ( kind == NULL ) {
		ur_cache_put(user, NULL, &person);
		*p_uuid = person;
		return E_OK;
	}
	er = ur_kind(&person, user, kind, &u);
	if ( er != E_NOEXS || ( mode & OB_USR_MAKE ) == 0 ) {
		if ( er >= E_OK ) {
			ur_cache_put(user, kind, &u);
			*p_uuid = u;
		}
		return er;
	}

	/* none yet: 標準's of that kind copied, the person's alone */
	ur_lock();
	er = ur_kind(&person, user, kind, &u);
	if ( er == E_NOEXS ) {
		er = E_NOEXS;
		if ( ur_default(&std) && ( len = ur_rec0(&std, 0, &text, NULL) ) > 0
		  && cf_link_get(text, len, kind, &src) ) {
			ur_account(user, name, sizeof(name), &grp);
			er = ur_copy(&src, user, &grp, ur_deep(kind), &u);
			if ( er >= E_OK ) er = ur_meta_kind(&u, kind);
			if ( er >= E_OK ) er = ur_link_set(&person, kind, &u, FALSE);
			DLOG(OB, (UB *)"usres: %s copied from 標準 (%d)\n", kind, (INT)er);
			if ( er >= E_OK && ur_look_taking && ur_kind_same(kind, USRES_K_CONF_LOOK) ) {
				ur_look_take(&u);
			}
		}
		if ( text != NULL ) Kfree(text);
	}
	ur_unlock();
	if ( er >= E_OK ) {
		ur_cache_put(user, kind, &u);
		*p_uuid = u;
	}
	return er;
}

EXPORT ER knl_usres_put( CONST TS_UUID *user, CONST char *kind, CONST TS_UUID *uuid )
{
	TS_UUID	person;
	ER	er;

	if ( user == NULL || uuid == NULL || ts_uuid_same(user, &ob_user_system) || !ur_kind_ok(kind) ) {
		return E_PAR;
	}
	er = ur_person(user, &person);
	if ( er < E_OK ) return er;
	if ( !ur_alone(uuid, user) ) return E_OACV;
	ur_lock();
	er = ur_meta_kind(uuid, kind);
	if ( er >= E_OK ) er = ur_link_set(&person, kind, uuid, FALSE);
	ur_unlock();
	if ( er >= E_OK ) ur_cache_put(user, kind, uuid);
	return er;
}

/* ---------------------------------------------------------------- for a process */

/* The user the calling process acts for; NULL for the system's */
LOCAL CONST TS_UUID *ur_caller( void )
{
	CONST T_OBCRD	*crd = knl_ob_crd_of(ts_get_pid());

	if ( crd == NULL || ts_uuid_same(&crd->user, &ob_user_system) ) return NULL;
	return &crd->user;
}

EXPORT ER ob_fnd_usr( CONST char *kind, UINT mode, TS_UUID *p_uuid )
{
	CONST TS_UUID	*user = ur_caller();

	if ( user == NULL || ( mode & ~(UINT)OB_USR_MAKE ) != 0 ) return E_PAR;
	return knl_usres_find(user, kind, mode, p_uuid);
}

EXPORT ER ob_put_usr( CONST char *kind, CONST TS_UUID *uuid )
{
	CONST TS_UUID	*user = ur_caller();

	if ( user == NULL ) return E_PAR;
	return knl_usres_put(user, kind, uuid);
}

/* ---------------------------------------------------------------- at start */

/* The user whose own object person is, by its metadata and its owner */
LOCAL BOOL ur_user_of( CONST TS_UUID *person, TS_UUID *p_user )
{
	UB	*j = NULL, s[TS_UUID_STRLEN + 1];
	INT	len, o;
	BOOL	yes = FALSE;

	len = knl_ob_meta_all(person, 0, &j, NULL);
	if ( len < 0 ) return FALSE;
	o = knl_oj_path(j, len, "tessronos", "usres");
	if ( o >= 0 && j[o] == '{'
	  && knl_oj_str(j, len, knl_oj_member(j, len, o, "user"), s, sizeof(s)) == TS_UUID_STRLEN
	  && ts_str_to_uuid((CONST char *)s, p_user) >= E_OK ) {
		yes = ur_is_person(person, p_user);
	}
	Kfree(j);
	return yes;
}

/*
 * Every person USERS has given a look: those who have none yet (made
 * before looks were each person's) a copy of 標準's taking the machine's
 * (ur_look_taking); those who have one keep it
 */
LOCAL void ur_look_all( void )
{
	UB	*text = NULL;
	INT	len, i;
	TS_UUID	root, p, user, look;

	if ( !ur_root(&root) ) return;
	len = ur_rec0(&root, 0, &text, NULL);
	for ( i = 0; len > 0 && cf_link_nth(text, len, USRES_ROLE_PERSON, i, &p); i++ ) {
		if ( ur_user_of(&p, &user) ) {
			(void)knl_usres_find(&user, USRES_K_CONF_LOOK, OB_USR_MAKE, &look);
		}
	}
	if ( text != NULL ) Kfree(text);
}

EXPORT ER knl_usres_start( void )
{
	T_CMTX	cm;
	ER	er;

	if ( ur_mtx <= 0 ) {
		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		ur_mtx = tk_cre_mtx(&cm);
		if ( ur_mtx < E_OK ) ur_mtx = 0;
	}
	if ( ur_cmtx <= 0 ) {
		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		ur_cmtx = tk_cre_mtx(&cm);
		if ( ur_cmtx < E_OK ) ur_cmtx = 0;
	}
	er = ur_roots();
	if ( er < E_OK ) {
		DLOG(OB, (UB *)"usres: USERS not ready (%d)\n", (INT)er);
		knl_sys_note(SN_ERROR, "user.usres", NULL, NULL, "ユーザごとの資源を準備できませんでした",
			     "ユーザごとの設定や実身の置き場所を、使える状態にできませんでした。\n"
			     "設定が保存されなかったり、読み込まれなかったりすることがあります。\n"
			     "ディスク修復でシステムのボリュームを検査してください。");
		return er;
	}
	{
		TS_UUID	usres;
		ER	pe = ur_root(&usres) ? ur_root_path(&usres) : E_NOEXS;

		if ( pe < E_OK ) DLOG(OB, (UB *)"usres: \"/\" not linked to USERS (%d)\n", (INT)pe);
		if ( pe >= E_OK ) (void)ur_rename(&usres);
	}
	{
		char	v[CF_VAL_MAX];

		ur_look_taking = (BOOL)( !wm_dev_conf_get(CF_LOOK_TAKEN, v, sizeof(v)) );
	}
	/*
	 * 利用者's own object is made only on a volume with nobody's yet (a
	 * system before R1.600, an image made fresh): the machine's are
	 * taken over into it, and the first user takes it over from 利用者
	 * (knl_usres_adopt). Nobody acts as 利用者 or 管理者, so neither has
	 * one made otherwise (design 8.7.8).
	 */
	ur_taking_over = (BOOL)( !ur_any_person() );
	if ( ur_taking_over ) {
		(void)knl_usres_ready(&ob_user_person, NULL);
	}
	ur_taking_over = FALSE;
	if ( ur_look_taking ) {
		ur_look_all();
		(void)wm_dev_conf_put(CF_LOOK_TAKEN, "1");
		ur_look_taking = FALSE;
	}
	return E_OK;
}

/*
 * The settings of the system's that are the person's (design 8.7.7):
 * the role of システム's link they were found by before, and the kind of
 * the own object they are now
 */
LOCAL CONST struct {
	CONST char	*role;
	CONST char	*kind;
} ur_sys_kinds[] = {
	{ SYSROLE_CONF_USER,	USRES_K_CONF_USER },
	{ SYSROLE_CONF_ACC,	USRES_K_CONF_ACC },
	{ SYSROLE_CONF_FUNC,	USRES_K_CONF_FUNC },
	{ SYSROLE_LEARN,	USRES_K_LEARN },
	{ SYSROLE_CONF_LOOK,	USRES_K_CONF_LOOK },	/* システム has none: the person's only */
};

/*
 * For knl_sys_find: when role is one of those, the object of the person
 * it is asked for -- a process's own user, or for a task of the kernel
 * the owner of the session it works for (knl_ses_of) -- copied from
 * 標準's when they have none
 */
EXPORT BOOL knl_usres_sys( CONST char *role, TS_UUID *p_u )
{
	CONST T_OBCRD	*crd;
	ID		pid;
	UINT		i;
	INT		k;

	if ( role == NULL || p_u == NULL ) return FALSE;
	for ( i = 0; i < sizeof(ur_sys_kinds) / sizeof(ur_sys_kinds[0]); i++ ) {
		for ( k = 0; role[k] != 0 && role[k] == ur_sys_kinds[i].role[k]; k++ ) ;
		if ( role[k] != ur_sys_kinds[i].role[k] ) continue;
		pid = ts_get_pid();
		crd = ( pid > 0 ) ? knl_ob_crd_of(pid) : knl_ses_crd(knl_ses_of(0));
		if ( crd == NULL || ts_uuid_same(&crd->user, &ob_user_system) ) return FALSE;
		return (BOOL)( knl_usres_find(&crd->user, ur_sys_kinds[i].kind, OB_USR_MAKE, p_u) >= E_OK );
	}
	return FALSE;
}

/*
 * The first window of the owner of session sid: the cabinet in their own
 * object, copied from 標準's when they have none; the machine's
 * (SYSDEF_CABINET) for the system's session, and when USERS cannot give
 * one
 */
EXPORT BOOL knl_usres_cabinet( ID sid, TS_UUID *p_uuid )
{
	CONST T_OBCRD	*crd = ( sid != OB_SES_SYSTEM ) ? knl_ses_crd(sid) : NULL;

	if ( p_uuid == NULL ) return FALSE;
	if ( crd != NULL && knl_usres_find(&crd->user, USRES_K_CABINET, OB_USR_MAKE, p_uuid) >= E_OK ) {
		return TRUE;
	}
	return (BOOL)( ts_str_to_uuid(SYSDEF_CABINET, p_uuid) >= E_OK );
}

/* ---------------------------------------------------------------- the persons, and the first of them */

/*
 * The persons as USERS has them, by what each own object says it is
 * whose: how a system before the list of the accounts (obuser.c) found
 * them, read once to make that list. An own object is its person's to
 * write, so this is not looked at again once the list is there.
 */
LOCAL INT ur_users_before( TS_UUID **p_list )
{
	UB	*text = NULL;
	INT	len, i, n = 0, cap = 0;
	TS_UUID	root, p, user, *t = NULL, *nt;

	*p_list = NULL;
	if ( !ur_root(&root) ) return 0;
	len = ur_rec0(&root, 0, &text, NULL);
	for ( i = 0; len > 0 && cf_link_nth(text, len, USRES_ROLE_PERSON, i, &p); i++ ) {
		if ( !ur_user_of(&p, &user) || !knl_ob_is_user(&user, NULL) ) continue;
		if ( n >= cap ) {
			cap = ( cap == 0 ) ? 8 : cap * 2;
			nt = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)cap);
			if ( nt == NULL ) break;
			if ( t != NULL ) {
				knl_memcpy(nt, t, (INT)( sizeof(TS_UUID) * (SZ)n ));
				Kfree(t);
			}
			t = nt;
		}
		t[n++] = user;
	}
	if ( text != NULL ) Kfree(text);
	if ( n == 0 && t != NULL ) {
		Kfree(t);
		t = NULL;
	}
	*p_list = t;
	return n;
}

/*
 * The persons' accounts, from the list the system keeps of those it
 * made (knl_ob_accounts), never from what a person can write: the
 * screen of the login lists them, and none at all puts up the screen
 * that makes the first user, an administrator. A system before the
 * list has it made once from USERS.
 */
EXPORT INT knl_usres_users( TS_UUID **p_list )
{
	INT	n;

	if ( p_list == NULL ) return E_PAR;
	n = knl_ob_accounts(p_list);
	if ( n != E_NOEXS ) return n;
	n = ur_users_before(p_list);
	if ( n >= 0 && ts_get_pid() <= 0 ) {
		ER	er = knl_ob_accounts_seed(*p_list, n);

		DLOG(OB, (UB *)"usres: the list of the accounts made from USERS: %d (%d)\n", n, (INT)er);
	}
	return n;
}

/* The cached finds of 利用者 forgotten: what was theirs is someone else's now */
LOCAL void ur_cache_drop( CONST TS_UUID *user )
{
	INT	i;

	if ( ur_cmtx <= 0 ) return;
	(void)tk_loc_mtx(ur_cmtx, TMO_FEVR);
	for ( i = 0; i < UR_CACHE; i++ ) {
		if ( ur_cache[i].used && ts_uuid_same(&ur_cache[i].user, user) ) ur_cache[i].used = FALSE;
	}
	(void)tk_unl_mtx(ur_cmtx);
}

/* u made user's when 利用者 owns it, its mode, group and list kept: whether it was */
LOCAL BOOL ur_take_one( CONST TS_UUID *u, CONST TS_UUID *user )
{
	T_OBPRT	*prt = ur_prt(u);
	BOOL	took = FALSE;

	if ( prt != NULL && ts_uuid_same(&prt->owner, &ob_user_person) ) {
		prt->owner = *user;
		took = (BOOL)( ob_set_prt(u, prt) >= E_OK );
	}
	if ( prt != NULL ) Kfree(prt);
	return took;
}

/*
 * Every object 利用者 owns on the native volumes attached now made
 * user's: those of this machine. A volume attached later keeps what is
 * 利用者's as it is, for an administrator to give away; 利用者's UUID is
 * the same on every machine, so what came from another is not taken.
 * How many were taken.
 */
LOCAL INT ur_take_vols( CONST TS_UUID *user )
{
	ID	*vols = NULL;
	TS_UUID	*page = NULL, from;
	INT	nv, v, got, i, taken = 0;
	BOOL	first;

	nv = knl_obfile_natives(NULL, NULL, 0x7FFFFFFF);
	if ( nv <= 0 ) return 0;
	vols = (ID *)Kmalloc(sizeof(ID) * (SZ)nv);
	page = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * 64);
	if ( vols == NULL || page == NULL ) goto out;
	nv = knl_obfile_natives(vols, NULL, nv);
	for ( v = 0; v < nv; v++ ) {
		first = TRUE;
		knl_memset(&from, 0, sizeof(from));
		for ( ;; ) {
			got = 0;
			if ( ts_lst_obj(vols[v], first ? NULL : &from, page, 64, &got) < E_OK || got <= 0 ) break;
			for ( i = 0; i < got; i++ ) {
				/* by the identity the object layer knows it by on that volume */
				if ( knl_obfile_vol_of(&page[i]) == vols[v] && ur_take_one(&page[i], user) ) taken++;
			}
			from = page[got - 1];
			first = FALSE;
		}
	}
    out:
	if ( vols != NULL ) Kfree(vols);
	if ( page != NULL ) Kfree(page);
	return taken;
}

/* person's metadata naming user as its own, adopted from 利用者, and named name */
LOCAL ER ur_meta_adopt( CONST TS_UUID *person, CONST TS_UUID *user, CONST UB *name )
{
	UB	*j = NULL, *v = NULL;
	char	us[TS_UUID_STRLEN + 1], ps[TS_UUID_STRLEN + 1];
	INT	len, cap = 0, n, room, top;
	ER	er;

	if ( ts_uuid_to_str(user, us, sizeof(us)) < E_OK || ts_uuid_to_str(&ob_user_person, ps, sizeof(ps)) < E_OK ) {
		return E_PAR;
	}
	room = 128 + 12 * ( ( name != NULL ) ? (INT)knl_strlen((CONST char *)name) : 0 );
	v = (UB *)Kmalloc((SZ)room);
	if ( v == NULL ) return E_NOMEM;
	n = knl_oj_put(v, 0, room, "{\"user\":\"");
	n = knl_oj_put(v, n, room, us);
	n = knl_oj_put(v, n, room, "\",\"adopted\":\"");
	n = knl_oj_put(v, n, room, ps);
	n = knl_oj_put(v, n, room, "\"}");
	len = ( n > 0 ) ? knl_ob_meta_all(person, room + UR_META_ROOM, &j, &cap) : E_LIMIT;
	if ( len < 0 ) {
		Kfree(v);
		return (ER)len;
	}
	len = knl_oj_set_path(j, len, cap, "tessronos", "usres", v, n);
	if ( len > 0 && name != NULL && name[0] != 0 ) {
		for ( top = 0; top < len && j[top] != '{'; top++ ) ;
		n = knl_oj_put_str(v, 0, room, name);
		len = ( top < len && n > 0 ) ? knl_oj_set(j, len, cap, top, "name", v, n) : -1;
	}
	er = ( len > 0 ) ? knl_ob_meta_write(person, j, len) : E_LIMIT;
	Kfree(j);
	Kfree(v);
	return er;
}

EXPORT ER knl_usres_adopt( CONST TS_UUID *user )
{
	TS_UUID	person;
	UB	*name = NULL;
	SZ	asz = 0;
	INT	taken;
	ER	er;

	if ( user == NULL || !knl_ob_is_user(user, NULL) ) return E_PAR;
	if ( ts_get_pid() > 0 ) return E_OACV;
	ur_lock();
	er = ur_person(&ob_user_person, &person);
	if ( er < E_OK ) {
		/* adopted already (it names the user now), or never made: nothing to take */
		ur_unlock();
		return E_NOEXS;
	}
	if ( ob_ref_nam(user, NULL, 0, &asz) >= E_OK && asz > 0 && asz < 0x10000 ) {
		name = (UB *)Kmalloc(asz + 1);
		if ( name != NULL && ob_ref_nam(user, name, asz + 1, &asz) >= E_OK ) {
			name[asz] = 0;
		} else if ( name != NULL ) {
			Kfree(name);
			name = NULL;
		}
	}
	/* the objects first, the own object with them; its metadata last, which says it is done */
	taken = ur_take_vols(user);
	(void)ur_take_one(&person, user);
	er = ur_meta_adopt(&person, user, name);
	ur_unlock();
	ur_cache_drop(&ob_user_person);
	ur_cache_drop(user);
	knl_ob_passwd_kick();			/* the own object is user's HOME now */
	{
		ER	se = knl_ob_seal_move(&ob_user_person, user);

		DLOG(OB, (UB *)"usres: 利用者's taken over by the first user: %d objects, the own object (%d), the seal key (%d)\n",
			  taken, (INT)er, (INT)se);
	}
	if ( name != NULL ) Kfree(name);
	return er;
}

/*
 * The objects user owns on the native volumes attached, gathered first
 * and deleted after, as deleting while a volume is listed would move the
 * list under the walk. A permanent one (OB_A_PERM) is made deletable
 * first, as it binds even the system. How many were deleted.
 */
LOCAL INT ur_drop_vols( CONST TS_UUID *user )
{
	ID	*vols = NULL;
	TS_UUID	*page = NULL, *gone = NULL, from;
	T_OBPRT	*prt;
	INT	nv, v, got, i, n = 0, cap = 0, dropped = 0;
	BOOL	first;

	nv = knl_obfile_natives(NULL, NULL, 0x7FFFFFFF);
	if ( nv <= 0 ) return 0;
	vols = (ID *)Kmalloc(sizeof(ID) * (SZ)nv);
	page = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * 64);
	if ( vols == NULL || page == NULL ) goto out;
	nv = knl_obfile_natives(vols, NULL, nv);
	for ( v = 0; v < nv; v++ ) {
		first = TRUE;
		knl_memset(&from, 0, sizeof(from));
		for ( ;; ) {
			got = 0;
			if ( ts_lst_obj(vols[v], first ? NULL : &from, page, 64, &got) < E_OK || got <= 0 ) break;
			for ( i = 0; i < got; i++ ) {
				if ( knl_obfile_vol_of(&page[i]) != vols[v] || ( prt = ur_prt(&page[i]) ) == NULL ) continue;
				if ( ts_uuid_same(&prt->owner, user) ) {
					if ( n >= cap ) {
						INT	nc = ( cap > 0 ) ? cap * 2 : 64;
						TS_UUID	*t = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)nc);

						if ( t == NULL ) {
							Kfree(prt);
							goto del;
						}
						if ( gone != NULL ) {
							knl_memcpy(t, gone, (INT)( sizeof(TS_UUID) * (SZ)n ));
							Kfree(gone);
						}
						gone = t;
						cap = nc;
					}
					gone[n++] = page[i];
				}
				Kfree(prt);
			}
			from = page[got - 1];
			first = FALSE;
		}
	}
    del:
	for ( i = 0; i < n; i++ ) {
		prt = ur_prt(&gone[i]);
		if ( prt != NULL && ( prt->attr & OB_A_PERM ) != 0 ) {
			prt->attr &= ~OB_A_PERM;
			(void)ob_set_prt(&gone[i], prt);
		}
		if ( prt != NULL ) Kfree(prt);
		if ( ob_del_obj(&gone[i]) >= E_OK ) dropped++;
	}
    out:
	if ( vols != NULL ) Kfree(vols);
	if ( page != NULL ) Kfree(page);
	if ( gone != NULL ) Kfree(gone);
	return dropped;
}

/*
 * A person's account taken away (knl_ob_user_drop, a task of the kernel
 * only): what USERS remembers of them forgotten and, with objs, every
 * object they own on the native volumes attached deleted, their own
 * object and what it links to among them. Without objs what they own
 * stays as it is, for an administrator to give away. E_BUSY while the
 * account is still there; how many objects were deleted otherwise.
 */
EXPORT INT knl_usres_drop( CONST TS_UUID *user, BOOL objs )
{
	INT	n = 0;

	if ( user == NULL || ts_uuid_same(user, &ob_user_person) || ts_uuid_same(user, &ob_user_admin)
	  || ts_uuid_same(user, &ob_user_system) ) {
		return E_PAR;
	}
	if ( ts_get_pid() > 0 ) return E_OACV;
	if ( knl_ob_mgr_of(user) != NULL ) return E_BUSY;
	if ( objs ) {
		ur_lock();
		n = ur_drop_vols(user);
		ur_unlock();
	}
	ur_cache_drop(user);
	knl_ob_passwd_kick();
	DLOG(OB, (UB *)"usres: a person taken away: %d objects of theirs deleted\n", n);
	return n;
}
