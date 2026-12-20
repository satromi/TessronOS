/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route_list.c
 *	お回し: the routes under way of a person, in a settings object of theirs
 *
 *	「お回しの一覧」 is owned by the person and read and written by them
 *	alone (rw-------, no access control list). The person's own object
 *	in USERS links to it as of the kind USRES_K_ROUTES (ob_fnd_usr). One
 *	made before R1.600 was linked from nowhere, kept by a hold
 *	(ob_lnk_obj), and is found among all the objects as the one whose
 *	owner is the person and whose metadata says tessronos.tacl.routes:
 *	it is put in the own object, and the hold let go. One whose mode
 *	lets others in is not used. Record 1 is { "routes": [ "uuid", ... ] },
 *	replaced whole.
 */

#include "route_int.h"
#include <ts/sysdef.h>

#define LIST_NAME	"お回しの一覧"
#define LIST_TEXT	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<p>" \
			"進行中のお回しの一覧です。お回しマネージャが読み書きします。持ち主だけが読み書きできます。" \
			"</p>\n</document>\n</tad>\n"

LOCAL TS_UUID	list_u;
LOCAL BOOL	list_known;

LOCAL BOOL marked( CONST TS_UUID *u )
{
	UB	b[16];
	SZ	asz = 0;
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);
	BOOL	yes = FALSE;

	if ( key <= 0 ) return FALSE;
	if ( ob_get_atv(key, (CONST UB *)"tessronos.tacl.routes", b, sizeof(b) - 1, &asz) >= E_OK ) {
		yes = (BOOL)( asz >= 4 && memcmp(b, "true", 4) == 0 );
	}
	ob_cls_obj(key);
	return yes;
}

LOCAL ER find_list( TS_UUID *p_u )
{
	T_OBCRD	me;
	UB	pbuf[OB_PRT_SIZE(16, 4)];
	T_OBPRT	*prt = (T_OBPRT *)pbuf;
	TS_UUID	*ids = NULL;
	SZ	asz = 0;
	INT	n, i;
	ER	er = E_NOEXS;

	if ( ob_get_crd(&me) < E_OK ) return E_SYS;
	n = ui_lst_obj(OB_T_STORAGE, OB_S_FILE, &ids);
	for ( i = 0; i < n && er == E_NOEXS; i++ ) {
		if ( ob_get_prt(&ids[i], prt, sizeof(pbuf), &asz) < E_OK
		  || memcmp(&prt->owner, &me.user, sizeof(TS_UUID)) != 0 || !marked(&ids[i]) ) {
			continue;
		}
		*p_u = ids[i];
		er = ( ( prt->mode & 0077 ) != 0 ) ? E_OACV : E_OK;
	}
	free(ids);
	return er;
}

LOCAL ER make_list( TS_UUID *p_u )
{
	static CONST char	meta[] =
		"{\"name\":\"" LIST_NAME "\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
		"\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},"
		"\"tessronos\":{\"tacl\":{\"routes\":true},"
		"\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}";
	static CONST char	empty[] = "{\"routes\":[]}\n";
	T_OBCRD	me;
	T_OBPRT	prt;
	T_OBCRE	cr;
	INT	recno = -1;
	SZ	asz = 0;
	ID	key;
	ER	er;

	if ( ob_get_crd(&me) < E_OK ) return E_SYS;
	memset(&prt, 0, sizeof(prt));
	prt.owner = me.user;
	if ( me.ngrp > 0 ) prt.group = me.grp[0];
	prt.mode = 0600;
	memset(&cr, 0, sizeof(cr));
	cr.type = OB_T_STORAGE;
	cr.sub = OB_S_FILE;
	cr.json = (CONST UB *)meta;
	cr.jsonsz = (SZ)strlen(meta);
	cr.prt = &prt;
	er = ob_cre_obj(&cr, p_u);
	if ( er < E_OK ) return er;
	/* filled before anyone may read it half made */
	key = ob_opn_obj(p_u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
	er = ( key > 0 ) ? E_OK : ( key < 0 ) ? (ER)key : E_SYS;
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, LIST_TEXT, (SZ)strlen(LIST_TEXT), &asz);
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_SYSDATA, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, empty, (SZ)strlen(empty), &asz);
	if ( key > 0 ) ob_cls_obj(key);
	if ( er >= E_OK ) er = ob_lnk_obj(p_u);
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/*
 * The list of before R1.600, or a new one, put in the person's own
 * object: its link keeps it from then on, and the hold is let go. With
 * no own object to put it in, the hold keeps it as before.
 */
LOCAL ER adopt_list( TS_UUID *p_u )
{
	ER	er = find_list(p_u);

	if ( er == E_NOEXS ) er = make_list(p_u);
	if ( er < E_OK ) return er;
	if ( ob_put_usr(USRES_K_ROUTES, p_u) >= E_OK ) (void)ob_unl_obj(p_u);
	return E_OK;
}

EXPORT BOOL rl_object( TS_UUID *p_u )
{
	ER	er;

	if ( !list_known ) {
		er = ob_fnd_usr(USRES_K_ROUTES, OB_USR_FIND, &list_u);
		if ( er == E_NOEXS || er == E_PAR ) er = adopt_list(&list_u);	/* E_PAR: the system, with no own object */
		if ( er < E_OK ) return FALSE;
		list_known = TRUE;
	}
	*p_u = list_u;
	return TRUE;
}

/* The routes of record 1 read through key */
LOCAL INT read_ids( ID key, TS_UUID **p_ids )
{
	T_JSON	root, arr, it;
	UB	*b = NULL;
	INT	cap = 0, len, n = 0;
	TS_UUID	*ids;
	char	t[40];

	*p_ids = NULL;
	len = ui_key_all(key, 1, 0, &b, &cap);
	if ( len <= 0 || js_parse(b, len, &root) < E_OK || js_get(&root, "routes", &arr) < E_OK
	  || js_type(&arr) != JS_ARRAY ) {
		free(b);
		return 0;
	}
	ids = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)( js_count(&arr) + 1 ));
	if ( ids == NULL ) {
		free(b);
		return E_NOMEM;
	}
	it.s = NULL;
	while ( js_next(&arr, &it) ) {
		if ( js_str(&it, (UB *)t, sizeof(t)) == 36 && ts_str_to_uuid(t, &ids[n]) >= E_OK ) n++;
	}
	free(b);
	*p_ids = ids;
	return n;
}

LOCAL ER write_ids( ID key, CONST TS_UUID *ids, INT n )
{
	RTBUF	b;
	char	t[40];
	INT	i;
	ER	er;

	memset(&b, 0, sizeof(b));
	rt_buf_str(&b, "{\"routes\":[");
	for ( i = 0; i < n; i++ ) {
		rt_uuid_text(&ids[i], t);
		if ( i > 0 ) rt_buf_str(&b, ",");
		rt_buf_json(&b, t);
	}
	rt_buf_str(&b, "]}\n");
	er = b.bad ? E_NOMEM : ob_rpl_rec(key, 1, b.s, (SZ)b.n);
	rt_buf_free(&b);
	return er;
}

EXPORT INT rl_list( TS_UUID **p_ids )
{
	TS_UUID	u;
	ID	key;
	INT	n;

	*p_ids = NULL;
	if ( !rl_object(&u) ) return E_NOEXS;
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_SYS;
	n = read_ids(key, p_ids);
	ob_cls_obj(key);
	return n;
}

/* The list read, changed (route added when add, else taken out) and written back */
LOCAL ER change( CONST TS_UUID *route, BOOL add )
{
	TS_UUID	u, *ids = NULL, *more;
	ID	key;
	INT	n, i, w = 0;
	BOOL	there = FALSE;
	ER	er = E_OK;

	if ( !rl_object(&u) ) return E_NOEXS;
	key = ui_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_SYS;
	n = read_ids(key, &ids);
	if ( n < 0 ) {
		ob_cls_obj(key);
		return n;
	}
	for ( i = 0; i < n; i++ ) {
		if ( memcmp(&ids[i], route, sizeof(TS_UUID)) == 0 ) {
			there = TRUE;
			if ( !add ) continue;
		}
		ids[w++] = ids[i];
	}
	if ( add && !there ) {
		more = (TS_UUID *)realloc(ids, sizeof(TS_UUID) * (size_t)( w + 1 ));
		if ( more == NULL ) {
			er = E_NOMEM;
		} else {
			ids = more;
			ids[w++] = *route;
		}
	}
	if ( er >= E_OK && ( add != there ) ) er = write_ids(key, ids, w);
	free(ids);
	ob_cls_obj(key);
	return er;
}

EXPORT ER rl_add( CONST TS_UUID *route )
{
	return change(route, TRUE);
}

EXPORT ER rl_del( CONST TS_UUID *route )
{
	return change(route, FALSE);
}
