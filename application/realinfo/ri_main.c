/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ri_main.c
 *	管理情報: what the system keeps of a real object, and setting it,
 *	a program running as a process (design 18.15)
 *
 *	The desktop starts one for each object, on the link 管理情報 was
 *	chosen on (openArg "link": the object, the object whose record holds
 *	the link, its vobjid), and brings its window to the front when it is
 *	asked again for the same object (application/desktop/dtinfo.c). The
 *	window's work area is panel 1 of the data box (SYSDEF_BOX_INFO), with
 *	three tags over it.
 *
 *	実身情報 shows the object: its name and its UUID, its relationship,
 *	who made it and when, when it was changed and last looked at, how
 *	big it is, and how many links point at it and are in it. All of it
 *	is read here, from the object's metadata and records.
 *
 *	使用者管理 is the object's protection. Who owns it and its group,
 *	and what the owner, the group and everyone else may do -- read,
 *	write and run -- then whether it may be changed at all (編集不可) and
 *	deleted (削除不可); then users and groups given rights of their own
 *	beyond those three. It is read with ob_get_prt and set with
 *	ob_set_prt by this process, with the rights of the person it runs
 *	for: the owner or an administrator may change it, as before, and
 *	nothing is asked of the desktop for it.
 *
 *	付箋指定 is the list 実行 of the link's menu shows: the programs of
 *	the applist, the object's 機能付箋; for an object whose applist
 *	names none, those offered for its kind, marked so. The list comes
 *	from the desktop (DT_RQ_APPS with DT_F_INFO), which keeps the
 *	programs, and 適用 has the desktop write it (DT_RQ_INFO_APPS). The
 *	one it opens with is the one chosen in the list, its lamp lit;
 *	chosen among those of its kind, it joins the applist when 適用
 *	writes it. A program is added from those of the program box. A
 *	program's 付箋 is a link to the program object: コピー in the
 *	window's 編集 menu puts such a link in the tray, and 貼り付け takes
 *	the programs of the links in the tray into this list. Whether the
 *	link keeps to its program is set here, and only here (起動固定): the
 *	desktop gives the link the applist it is to have and tells the
 *	program whose window holds the link, which writes it into its
 *	record (DT_RQ_INFO_KEEP, DT_HOW_LINK_KEEP).
 *
 *	The buttons that change a list leave the window open, nothing is
 *	written until 適用, and 適用 and 取消 close it. What it does is said
 *	on the console for the tests ("info: ...").
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ts/ui.h>
#include <ts/uapp.h>
#include <ts/ob.h>
#include <ts/obatr.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/hid.h>
#include <ts/mn.h>
#include <ts/tad.h>
#include <ts/tray.h>
#include <ts/fn.h>
#include <ts/json.h>
#include <ts/dtreq.h>
#include <ts/sysdef.h>
#include <ts/uuid.h>
#include "../dtask.h"
#include "../tacl/tacl_ids.h"
#include "../tacl/tacl_seal.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define IF_TEXT		128		/* one line of a list */
#define IF_CHSZ		14		/* a 付箋's letters */
#define IF_LOG		256		/* a line said on the console: a long name is cut there, at a whole letter */

/* The panels of the data box */
#define PN_MAIN		1
#define PN_LIST		2
#define PN_TELL2	3
#define PN_TELL1	4

/* The part numbers of the main panel */
#define N_TAGS		100
#define N_ROW		200		/* eleven: what 実身情報 says */
#define N_OWNER		20
#define N_GROUP		21
#define N_MODE		30		/* nine: owner, group, others by read, write, run */
#define N_RONLY		40
#define N_PERM		41
#define N_ACL		42
#define N_ACL_R		43
#define N_ACL_W		44
#define N_ACL_X		45
#define N_APPS		50
#define N_DFLT		51
#define N_LOCK		52
#define N_B_OWNER	60
#define N_B_GROUP	61
#define N_B_ACL_ADD	62
#define N_B_ACL_DEL	63
#define N_B_APP_ADD	64
#define N_B_APP_DEL	65
#define N_NOPRT		66		/* the protection could not be read */
#define N_NEEDS		53		/* what the TACL 付箋 chosen lets its script do */
#define N_ON		54		/* what it works on: この実身, この仮身を含む文書 */
#define N_OWN		55		/* この仮身だけに付ける */
#define N_B_APP_UP	67
#define N_B_APP_DOWN	68

/* Where the list of 機能付箋 stands in the panel (the data box's rect), for what is dropped on it */
#define LIST_L		22
#define LIST_T		100
#define LIST_R		454
#define LIST_B		214
#define SHEET_APPS	3
#define N_CANCEL	90
#define N_OK		91

#define KEY_C		0x06
#define KEY_E		0x08
#define KEY_V		0x19

#define W_USER		OB_ACE_USER
#define W_GROUP		OB_ACE_GROUP
typedef struct {
	TS_UUID	u;
	UINT	kind;			/* W_USER, W_GROUP */
} WHO;

typedef struct {
	UB	*id;			/* whole, of its own; never NULL */
	UB	*name;			/* whole, of its own (it goes into the applist written back); never NULL */
	BOOL	listed;			/* in the applist; FALSE: offered for the object's kind */
	char	*data;			/* its 固有データ, of its own; NULL none */
	/* a TACL 付箋 (11.35.3): the script it runs, its leave, where it is */
	BOOL	tacl;
	TS_UUID	script;
	char	*needs;			/* tessronos.tacl.needs of the script, parted by commas; of its own */
	BOOL	own;			/* in the link's own applist (この仮身だけに付ける) */
	INT	on;			/* 1 the object, 2 the document holding the link ("on":"container") */
	BOOL	fresh;			/* to be sealed as 適用 writes it: dropped, pasted from a link, changed */
} APP;

/* A program of the program box, as 追加 offers it */
typedef struct {
	TS_UUID	uuid;
	UB	*id;			/* whole, of its own */
	UB	*name;			/* whole, of its own; NULL none */
	UB	kind[16];
	TS_UUID	*base;			/* its templates */
	INT	nbase;
} PROG;

static UI		ui;
static T_PRCOPEN	arg;
static TS_UUID		g_obj;
static BOOL		g_closing = FALSE;

static T_OBPRT		*g_prt, *g_prt0;	/* the protection as set here, and as it was read */
static BOOL		g_prt_ok;
static APP		*g_app;
static INT		g_napp, g_appcap, g_dflt = -1;
static BOOL		g_apps_changed;
static BOOL		g_lockable, g_lock_was;

/* The link 管理情報 was started on, and the applist it has of its own (JSON, its &quot; made '"') */
static BOOL		g_from_link;
static char		*g_link_apl;
static BOOL		g_link_tacl;		/* it had a TACL 付箋 of its own when the window opened */
static BOOL		g_obj_script;		/* the object is a TACL script */
static UB		*g_dflt0;		/* the id the object opened with when the window opened; NULL none */

static void show_sel( void );
static void link_read( void );

static CONST TS_UUID	nobody;
static CONST TS_UUID	u_system = OB_USER_SYSTEM_INIT;
static CONST TS_UUID	g_admin = OB_GROUP_ADMIN_INIT;
static CONST TS_UUID	u_person = OB_USER_PERSON_INIT;
static CONST TS_UUID	g_users = OB_GROUP_USERS_INIT;

static void say( CONST char *s )
{
	char	line[IF_LOG];
	INT	n;

	n = snprintf(line, sizeof(line) - 1, "info: %s", s);
	if ( n >= (INT)sizeof(line) - 1 ) {
		n = (INT)sizeof(line) - 2;
		while ( n > 0 && ( (UB)line[n] & 0xC0 ) == 0x80 ) n--;	/* never half a letter */
	}
	line[n++] = '\n';
	line[n] = 0;
	DLOG(APP, (CONST UB *)line);
}

static BOOL same_uuid( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( memcmp(a, b, sizeof(TS_UUID)) == 0 );
}

/* ---------------------------------------------------------------- words */

static INT put( UB *b, INT n, INT max, CONST char *s )
{
	INT	n0 = n;

	while ( s != NULL && *s != 0 && n < max - 1 ) {
		b[n++] = (UB)*s++;
	}
	/* cut short: never half a letter */
	while ( n > n0 && s != NULL && *s != 0 && ( (UB)*s & 0xC0 ) == 0x80 ) {
		n--;
		s--;
	}
	b[n] = 0;
	return n;
}

static INT put_num( UB *b, INT n, INT max, INT v )
{
	char	t[12];
	INT	k = 0;

	if ( v < 0 ) {
		v = 0;
	}
	do {
		t[k++] = (char)( '0' + v % 10 );
		v /= 10;
	} while ( v > 0 && k < 11 );
	while ( k > 0 && n < max - 1 ) {
		b[n++] = (UB)t[--k];
	}
	b[n] = 0;
	return n;
}

/* A time as the metadata writes it, "2026-09-29T06:00:00.000Z", shown as "2026-09-29 06:00:00" */
static void put_time( UB *b, INT max, CONST UB *iso )
{
	INT	n = 0, i;

	for ( i = 0; iso[i] != 0 && n < max - 1; i++ ) {
		if ( i >= 19 && ( iso[i] == '.' || iso[i] == 'Z' || iso[i] == '+' ) ) {
			break;
		}
		b[n++] = ( iso[i] == 'T' ) ? ' ' : iso[i];
	}
	b[n] = 0;
}

/* ---------------------------------------------------------------- objects */

/* An object's metadata, the caller's to free; NULL when it cannot be read */
static UB *meta_of( CONST TS_UUID *u, INT *p_n )
{
	UB	*m = NULL;
	INT	n;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);

	if ( k <= 0 ) return NULL;
	n = ob_atr_read(k, 0, &m);
	ob_cls_obj(k);
	if ( n <= 0 ) {
		free(m);
		return NULL;
	}
	*p_n = n;
	return m;
}

/*
 * An object's name; 0 bytes when it has none. Asked by ob_ref_nam, which
 * needs no right to the object: a user's account, whose metadata holds
 * the password and is the system's alone, is still named by it.
 */
static INT name_of( CONST TS_UUID *u, UB *b, INT max )
{
	SZ	need = 0;

	if ( max <= 0 ) return 0;
	b[0] = 0;
	if ( ob_ref_nam(u, b, (SZ)max, &need) < E_OK ) {
		b[0] = 0;
		return 0;
	}
	return (INT)strlen((CONST char *)b);
}

/* The name a user or group is shown by */
static void who_name( CONST TS_UUID *u, UB *b, INT max )
{
	char	t[TS_UUID_STRLEN + 1];

	if ( same_uuid(u, &nobody) ) {
		(void)put(b, 0, max, "なし");
	} else if ( same_uuid(u, &u_system) ) {
		(void)put(b, 0, max, "システム");
	} else if ( same_uuid(u, &g_admin) ) {
		(void)put(b, 0, max, "管理者");
	} else if ( same_uuid(u, &u_person) || same_uuid(u, &g_users) ) {
		(void)put(b, 0, max, "利用者");
	} else if ( name_of(u, b, max) <= 0 ) {
		ts_uuid_text(u, t);
		(void)put(b, 0, max, t);
	}
}

/* ---------------------------------------------------------------- the desktop */

/* The words of the next request and the last answer, as long as they are (dtask.h) */
static DTASK	g_dq;

/* A request to the desktop, its panels over this window; the answer waited for */
static ER ask_desktop( T_DTREQ *rq, T_DTANS *an, INT wait_ms )
{
	return dq_ask(&g_dq, rq, an, ( ui.kw > 0 ) ? &ui.win : NULL, wait_ms);
}

static void req_init( T_DTREQ *rq, UINT req )
{
	memset(rq, 0, sizeof(*rq));
	rq->req = req;
	rq->target = g_obj;
	rq->recno = -1;
}

/* ---------------------------------------------------------------- panels that tell and ask */

static void tell( CONST char *l1, CONST char *l2 )
{
	CONST char	*lines[2];

	lines[0] = l1;
	lines[1] = l2;
	(void)ui_ask(&ui, ( l2 != NULL ) ? PN_TELL2 : PN_TELL1, lines, ( l2 != NULL ) ? 2 : 1);
}

/* One of the names chosen from a list headed title: its place, -1 none */
static INT list_form( CONST char *title, CONST char *CONST *names, INT n )
{
	UI	q;
	T_OBNTM	m;
	INT	num = 0, v = 0, ev, at = -1;
	BOOL	done = FALSE;

	if ( ui_dlg_open(&ui, PN_LIST, &q) < E_OK ) return -1;
	ui_set_text(&q, 1, title);
	ui_names(&q, 2, names, n);
	ui_set_value(&q, 2, 0);
	while ( !done && ui_wait(&ui, &m, TMO_FEVR) >= E_OK ) {
		ev = ui_dlg_take(&q, &m, &num);
		if ( ev == UI_EV_BUTTON ) {
			if ( num == N_OK ) {
				v = ui_value(&q, 2);
				at = ( v >= 1 && v <= n ) ? v - 1 : -1;
				done = TRUE;
			} else if ( num == N_CANCEL ) {
				done = TRUE;
			}
		} else if ( ev == UI_EV_CLOSE ) {
			done = TRUE;
		} else if ( ev == UI_EV_OTHER && ui_event(&ui, &m, &num) == UI_EV_CLOSE ) {
			g_closing = TRUE;
			done = TRUE;
		}
	}
	ui_dlg_close(&q);
	return at;
}

/* ---------------------------------------------------------------- the users and groups there are */

#define IF_WHO_ROOM	( 8 + g_prt->nacl + CNF_OB_MAX_GROUPS )

static INT who_add( WHO *w, INT n, CONST TS_UUID *u, UINT kind )
{
	INT	i;

	if ( same_uuid(u, &nobody) ) {
		return n;
	}
	for ( i = 0; i < n; i++ ) {
		if ( w[i].kind == kind && same_uuid(&w[i].u, u) ) {
			return n;
		}
	}
	w[n].u = *u;
	w[n].kind = kind;
	return n + 1;
}

/*
 * The users and groups this panel knows of: the system and the
 * administrators, the person at the machine (whom the process runs for)
 * and the ordinary users, its groups, and those the protection already
 * names. 'kind' 0 is both.
 */
static INT who_all( UINT kind, WHO *w )
{
	T_OBCRD	*crd = (T_OBCRD *)malloc(sizeof(T_OBCRD));
	INT	n = 0, i;

	if ( kind != W_GROUP ) n = who_add(w, n, &u_system, W_USER);
	if ( kind != W_USER )  n = who_add(w, n, &g_admin, W_GROUP);
	if ( crd != NULL && ob_get_crd(crd) >= E_OK ) {
		if ( kind != W_GROUP ) n = who_add(w, n, &crd->user, W_USER);
		if ( kind != W_USER )  n = who_add(w, n, &g_users, W_GROUP);
		for ( i = 0; i < crd->ngrp && kind != W_USER; i++ ) {
			n = who_add(w, n, &crd->grp[i], W_GROUP);
		}
	} else if ( kind != W_USER ) {
		n = who_add(w, n, &g_users, W_GROUP);
	}
	free(crd);
	if ( kind != W_GROUP ) n = who_add(w, n, &g_prt->owner, W_USER);
	if ( kind != W_USER )  n = who_add(w, n, &g_prt->group, W_GROUP);
	for ( i = 0; i < g_prt->nacl; i++ ) {
		if ( kind == 0 || kind == g_prt->acl[i].kind ) {
			n = who_add(w, n, &g_prt->acl[i].who, g_prt->acl[i].kind);
		}
	}
	return n;
}

/* One of them chosen from a list; 'none' offers なし first. FALSE when nothing was chosen */
static BOOL who_choose( CONST char *title, UINT kind, BOOL none, WHO *out )
{
	WHO		*w = (WHO *)malloc(sizeof(WHO) * (size_t)IF_WHO_ROOM);
	UB		(*txt)[IF_TEXT] = malloc(IF_TEXT * (size_t)( IF_WHO_ROOM + 1 ));
	CONST char	**names = malloc(sizeof(char *) * (size_t)( IF_WHO_ROOM + 1 ));
	INT		n = 0, m = 0, i, k, at;
	BOOL		ok = FALSE;

	if ( w == NULL || txt == NULL || names == NULL ) {
		goto done;
	}
	n = who_all(kind, w);
	if ( none ) {
		(void)put(txt[m], 0, IF_TEXT, "なし");
		names[m] = (CONST char *)txt[m];
		m++;
	}
	for ( i = 0; i < n; i++ ) {
		k = 0;
		if ( kind == 0 ) {
			k = put(txt[m], 0, IF_TEXT, ( w[i].kind == W_USER ) ? "利用者　" : "グループ　");
		}
		who_name(&w[i].u, txt[m] + k, IF_TEXT - k);
		names[m] = (CONST char *)txt[m];
		m++;
	}
	at = list_form(title, names, m);
	if ( at >= 0 ) {
		if ( none && at == 0 ) {
			out->u = nobody;
			out->kind = kind;
		} else {
			*out = w[at - ( none ? 1 : 0 )];
		}
		ok = TRUE;
	}
done:
	free(w);
	free(txt);
	free((void *)names);
	return ok;
}

/* ---------------------------------------------------------------- the protection */

static T_OBPRT *prt_new( INT nacl, INT nrmask )
{
	T_OBPRT	*p = (T_OBPRT *)calloc(1, OB_PRT_SIZE(nacl, nrmask));

	if ( p != NULL ) {
		p->nacl = nacl;
		p->nrmask = nrmask;
	}
	return p;
}

/* The protection with room for nacl entries, the records' limits kept after them */
static T_OBPRT *prt_room( T_OBPRT *p, INT nacl, INT nrmask )
{
	T_OBPRT	*n = prt_new(nacl, nrmask);
	INT	i;

	if ( n == NULL ) {
		return NULL;
	}
	if ( p != NULL ) {
		n->owner = p->owner;
		n->group = p->group;
		n->mode = p->mode;
		n->attr = p->attr;
		for ( i = 0; i < nacl && i < p->nacl; i++ ) n->acl[i] = p->acl[i];
		for ( i = 0; i < nrmask && i < p->nrmask; i++ ) OB_PRT_RMASK(n)[i] = OB_PRT_RMASK(p)[i];
		free(p);
	}
	return n;
}

static T_OBPRT *prt_read( CONST TS_UUID *u )
{
	T_OBPRT	*p;
	SZ	asz = 0;
	ER	er;

	er = ob_get_prt(u, NULL, 0, &asz);
	if ( ( er < E_OK && er != E_LIMIT ) || asz < (SZ)sizeof(T_OBPRT) ) {
		return NULL;
	}
	p = (T_OBPRT *)malloc((size_t)asz);
	if ( p == NULL ) return NULL;
	if ( ob_get_prt(u, p, asz, &asz) < E_OK ) {
		free(p);
		return NULL;
	}
	return p;
}

static T_OBPRT *prt_dup( CONST T_OBPRT *p )
{
	T_OBPRT	*n = (T_OBPRT *)malloc(OB_PRT_LEN(p));

	if ( n != NULL ) memcpy(n, p, OB_PRT_LEN(p));
	return n;
}

/* ---------------------------------------------------------------- the panel kept up to date */

static void show_owner( void )
{
	UB	b[IF_TEXT];

	who_name(&g_prt->owner, b, sizeof(b));
	ui_set_text(&ui, N_OWNER, (CONST char *)b);
	who_name(&g_prt->group, b, sizeof(b));
	ui_set_text(&ui, N_GROUP, (CONST char *)b);
}

/* A list's names, its value kept within them */
static void set_names( INT num, CONST char *CONST *names, INT n )
{
	ui_names(&ui, num, names, n);
	if ( ui_value(&ui, num) > n ) ui_set_value(&ui, num, n);
}

static void show_acl( void )
{
	UB		(*txt)[IF_TEXT] = malloc(IF_TEXT * (size_t)( g_prt->nacl + 1 ));
	CONST char	**names = malloc(sizeof(char *) * (size_t)( g_prt->nacl + 1 ));
	INT		i, k;

	if ( txt == NULL || names == NULL ) goto done;
	for ( i = 0; i < g_prt->nacl; i++ ) {
		CONST T_OBACE	*a = &g_prt->acl[i];
		UB		*b = txt[i];
		BOOL		any = FALSE;

		k = put(b, 0, IF_TEXT, ( a->kind == OB_ACE_GROUP ) ? "グループ　" : "利用者　");
		who_name(&a->who, b + k, IF_TEXT - 40 - k);
		while ( b[k] != 0 ) k++;
		k = put(b, k, IF_TEXT, "：");
		if ( a->ops & OB_OP_READ )  { k = put(b, k, IF_TEXT, "読出し"); any = TRUE; }
		if ( a->ops & OB_OP_WRITE ) { k = put(b, k, IF_TEXT, any ? "・書込み" : "書込み"); any = TRUE; }
		if ( a->ops & OB_OP_EXEC )  { k = put(b, k, IF_TEXT, any ? "・実行" : "実行"); any = TRUE; }
		if ( !any ) (void)put(b, k, IF_TEXT, "なし");
		names[i] = (CONST char *)b;
	}
	set_names(N_ACL, names, g_prt->nacl);
done:
	free(txt);
	free((void *)names);
}

static void show_apps( void )
{
	UB		(*txt)[IF_TEXT] = malloc(IF_TEXT * (size_t)( g_napp + 1 ));
	CONST char	**names = malloc(sizeof(char *) * (size_t)( g_napp + 1 ));
	UB		b[IF_TEXT];
	INT		i, k;

	if ( txt == NULL || names == NULL ) goto done;
	for ( i = 0; i < g_napp; i++ ) {
		k = put(txt[i], 0, IF_TEXT - 44, (CONST char *)g_app[i].name);
		k = put(txt[i], k, IF_TEXT, "（");
		if ( g_app[i].tacl ) {
			/* a TACL 付箋: its name, the script's */
			k = put(txt[i], k, IF_TEXT - 24, "TACL台本");
			if ( g_app[i].own ) k = put(txt[i], k, IF_TEXT - 4, "、この仮身だけ");
		} else {
			k = put(txt[i], k, IF_TEXT - 40, (CONST char *)g_app[i].id);
		}
		if ( !g_app[i].listed ) k = put(txt[i], k, IF_TEXT - 4, "、実身の種類から");
		(void)put(txt[i], k, IF_TEXT, "）");
		names[i] = (CONST char *)txt[i];
	}
	set_names(N_APPS, names, g_napp);
	/* the one it opens with is the one chosen in the list, its lamp lit */
	ui_set_now(&ui, N_APPS, ui_value(&ui, N_APPS), ( g_dflt >= 0 && g_dflt < g_napp ) ? g_dflt + 1 : 0);
	(void)put(b, 0, sizeof(b), ( g_dflt >= 0 && g_dflt < g_napp ) ? (CONST char *)g_app[g_dflt].name : "なし");
	ui_set_text(&ui, N_DFLT, (CONST char *)b);
done:
	free(txt);
	free((void *)names);
	show_sel();
}

/* A program chosen in the list: the object opens with it from now */
static void apps_follow( void )
{
	INT	v = ui_value(&ui, N_APPS) - 1;

	if ( v >= 0 && v < g_napp && v != g_dflt ) {
		g_dflt = v;
		g_apps_changed = TRUE;
		ui_set_now(&ui, N_APPS, v + 1, v + 1);
		ui_set_text(&ui, N_DFLT, (CONST char *)g_app[v].name);
	}
	show_sel();
}

/* ---------------------------------------------------------------- the programs */

static BOOL app_room( INT want )
{
	INT	cap = ( g_appcap > 0 ) ? g_appcap : 8;
	APP	*a;

	if ( want <= g_appcap ) return TRUE;
	while ( cap < want ) cap *= 2;
	a = (APP *)realloc(g_app, sizeof(APP) * (size_t)cap);
	if ( a == NULL ) return FALSE;
	g_app = a;
	g_appcap = cap;
	return TRUE;
}

static void app_add( CONST UB *id, CONST UB *name )
{
	INT	i;

	for ( i = 0; i < g_napp; i++ ) {
		if ( strcmp((CONST char *)g_app[i].id, (CONST char *)id) == 0 ) {
			if ( !g_app[i].listed ) {
				g_app[i].listed = TRUE;	/* one of its kind, now in the applist */
				g_apps_changed = TRUE;
			}
			return;			/* already in it */
		}
	}
	if ( !app_room(g_napp + 1) ) return;
	g_app[g_napp].name = (UB *)strdup((CONST char *)name);
	g_app[g_napp].id = (UB *)strdup((CONST char *)id);
	if ( g_app[g_napp].name == NULL || g_app[g_napp].id == NULL ) {
		free(g_app[g_napp].name);
		free(g_app[g_napp].id);
		return;
	}
	g_app[g_napp].listed = TRUE;
	g_app[g_napp].data = NULL;
	g_app[g_napp].tacl = FALSE;
	g_app[g_napp].needs = NULL;
	g_app[g_napp].own = FALSE;
	g_app[g_napp].on = 1;
	g_app[g_napp].fresh = FALSE;
	if ( g_dflt < 0 ) g_dflt = g_napp;
	g_napp++;
	g_apps_changed = TRUE;
}

static void app_clear( APP *a )
{
	free(a->name);
	free(a->id);
	free(a->data);
	free(a->needs);
	a->name = a->id = NULL;
	a->data = a->needs = NULL;
}

/* ---------------------------------------------------------------- TACL 付箋 */

/* The data of the entry "tacl" of an applist (JSON), unescaped, of its own; NULL none */
static char *apl_tacl( CONST char *apl )
{
	T_JSON	root, e, d;
	UB	*o;

	if ( apl == NULL || apl[0] == 0 || js_parse((CONST UB *)apl, (INT)strlen(apl), &root) < E_OK
	  || js_get(&root, TACL_APP_ID, &e) < E_OK || js_get(&e, "data", &d) < E_OK || js_type(&d) != JS_STRING ) {
		return NULL;
	}
	o = (UB *)malloc((size_t)d.len + 1);
	if ( o != NULL && js_str(&d, o, d.len + 1) < 0 ) {
		free(o);
		o = NULL;
	}
	return (char *)o;
}

/* The names of tessronos.tacl.needs of a script, parted by commas, of its own ("" none) */
static char *needs_of( CONST TS_UUID *u )
{
	T_JSON	root, t, a, n, it;
	UB	*m, w[32];
	INT	len = 0;
	char	*out = (char *)calloc(1, 256);

	if ( out == NULL || ( m = meta_of(u, &len) ) == NULL ) return out;
	if ( js_parse(m, len, &root) >= E_OK && js_get(&root, "tessronos", &t) >= E_OK && js_get(&t, "tacl", &a) >= E_OK
	  && js_get(&a, "needs", &n) >= E_OK ) {
		for ( it.s = NULL; js_next(&n, &it); ) {
			if ( js_str(&it, w, sizeof(w)) <= 0 || strlen(out) + strlen((CONST char *)w) + 2 >= 256 ) continue;
			if ( out[0] != 0 ) strcat(out, ",");
			strcat(out, (CONST char *)w);
		}
	}
	free(m);
	return out;
}

/*
 * Whether an object is a TACL script: the program it opens with is tacl,
 * and that entry is no 付箋 of another script (its data has no link)
 */
static BOOL is_script( CONST TS_UUID *u )
{
	T_JSON	root, apl, it, d;
	UB	*m;
	INT	len = 0, at = 1;
	BOOL	yes = FALSE;

	if ( ( m = meta_of(u, &len) ) == NULL ) return FALSE;
	if ( js_parse(m, len, &root) >= E_OK && js_get(&root, "applist", &apl) >= E_OK && js_type(&apl) == JS_OBJECT ) {
		for ( it.s = NULL; js_next(&apl, &it); ) {
			if ( js_type(&it) != JS_OBJECT || !js_get_bool(&it, "defaultOpen", FALSE) ) continue;
			/* the key of this entry: the string just before its ':' */
			{
				CONST UB	*k = it.s - 1;

				while ( k > apl.s && *k != '"' ) k--;
				at = (INT)( k - apl.s );
				while ( at > 0 && apl.s[at - 1] != '"' ) at--;
				yes = (BOOL)( (INT)( k - apl.s ) - at == (INT)strlen(TACL_APP_ID)
					      && strncmp((CONST char *)apl.s + at, TACL_APP_ID, strlen(TACL_APP_ID)) == 0 );
			}
			if ( yes && js_get(&it, "data", &d) >= E_OK ) {
				UB	*s = (UB *)malloc((size_t)d.len + 1);

				if ( s != NULL && js_str(&d, s, d.len + 1) >= 0 && strstr((CONST char *)s, "<link") != NULL ) yes = FALSE;
				free(s);
			}
			break;
		}
	}
	free(m);
	return yes;
}

/* The words of a leave for the panel: 読む・操作 ...; "宣言なし" none */
static void needs_words( CONST char *needs, UB *b, INT max )
{
	static CONST struct { CONST char *n, *w; } all[] = {
		{ "read", "読む" }, { "operate", "操作" }, { "object", "実身" }, { "network", "ネットワーク" },
		{ "person", "人に回す" }, { "device", "デバイス" }, { "objread", "ほかの実身を読む" },
		{ "edit", "中身の書換え" }, { "network:local", "家庭・会社のネットワーク" },
	};
	CONST char	*p;
	INT		i, k = 0;

	b[0] = 0;
	for ( i = 0; i < (INT)( sizeof(all) / sizeof(all[0]) ); i++ ) {
		if ( needs == NULL || !tsl_scope_has(needs, all[i].n) ) continue;
		if ( k > 0 ) k = put(b, k, max, "・");
		k = put(b, k, max, all[i].w);
	}
	/* network:<host>: the host itself, as the panel that asks names it */
	for ( p = needs; p != NULL && *p != 0; ) {
		CONST char	*e = strchr(p, ',');
		size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);

		if ( l > 8 && strncmp(p, "network:", 8) == 0 && !( l == 13 && strncmp(p, "network:local", 13) == 0 ) ) {
			char	*one = (char *)malloc(l - 8 + 1);

			if ( one != NULL ) {
				memcpy(one, p + 8, l - 8);
				one[l - 8] = 0;
				if ( k > 0 ) k = put(b, k, max, "・");
				k = put(b, k, max, one);
				free(one);
			}
		}
		p = ( e != NULL ) ? e + 1 : NULL;
	}
	if ( k == 0 ) (void)put(b, 0, max, "宣言なし（尋ねずに動きます）");
}

/*
 * A TACL 付箋 put in the list: of the script given, its 固有データ as
 * copied (NULL: one made at 適用, sealed then); in the link's own
 * applist with own. One there already in the same applist gives way to
 * it, as an applist holds one entry of tacl.
 */
static INT tacl_add( CONST TS_UUID *script, CONST char *data, BOOL own )
{
	UB	nm[IF_TEXT];
	INT	i, at = -1;

	if ( name_of(script, nm, sizeof(nm)) <= 0 ) (void)put(nm, 0, sizeof(nm), "TACL");
	for ( i = 0; i < g_napp; i++ ) {
		if ( g_app[i].tacl && g_app[i].own == own ) at = i;
	}
	if ( at < 0 ) {
		if ( !app_room(g_napp + 1) ) return -1;
		at = g_napp++;
		memset(&g_app[at], 0, sizeof(g_app[at]));
	} else {
		app_clear(&g_app[at]);
	}
	g_app[at].id = (UB *)strdup(TACL_APP_ID);
	g_app[at].name = (UB *)strdup((CONST char *)nm);
	g_app[at].data = ( data != NULL ) ? strdup(data) : NULL;
	g_app[at].needs = needs_of(script);
	g_app[at].listed = TRUE;
	g_app[at].tacl = TRUE;
	g_app[at].script = *script;
	g_app[at].own = own;
	g_app[at].on = ( data != NULL && strstr(data, "\"on\":\"container\"") != NULL ) ? 2 : 1;
	g_app[at].fresh = (BOOL)( data == NULL );
	if ( g_dflt < 0 ) g_dflt = at;
	g_apps_changed = TRUE;
	say("tacl added");
	return at;
}

/* The parts under the list as the entry chosen says: its leave, what it works on, whose it is */
static void show_sel( void )
{
	INT	s = ui_value(&ui, N_APPS) - 1;
	BOOL	t = (BOOL)( s >= 0 && s < g_napp && g_app[s].tacl );
	UB	b[IF_TEXT];

	if ( t ) {
		needs_words(g_app[s].needs, b, sizeof(b));
	} else {
		b[0] = 0;
	}
	ui_set_text(&ui, N_NEEDS, (CONST char *)b);
	ui_set_value(&ui, N_ON, t ? g_app[s].on : 1);
	ui_set_value(&ui, N_OWN, ( t && g_app[s].own ) ? 1 : 0);
	/* the document holding the link: for a script's own 付箋 on its link in a document */
	ui_off(&ui, N_ON, (BOOL)!( t && g_from_link && g_obj_script ));
	ui_off(&ui, N_OWN, (BOOL)!( t && g_from_link && g_app[s].on != 2 ));
	ui_show(&ui, N_OWN, g_from_link);
}

/* What is worked on, or whose it is, changed for the TACL 付箋 chosen */
static void sel_change( INT num )
{
	INT	s = ui_value(&ui, N_APPS) - 1, i;

	if ( s < 0 || s >= g_napp || !g_app[s].tacl ) return;
	if ( num == N_ON ) {
		g_app[s].on = ( ui_value(&ui, N_ON) == 2 ) ? 2 : 1;
		if ( g_app[s].on == 2 ) g_app[s].own = TRUE;	/* only a link has a document holding it */
	} else if ( num == N_OWN ) {
		BOOL	own = (BOOL)( ui_value(&ui, N_OWN) != 0 );

		/* the other applist's TACL 付箋, if any, gives way */
		for ( i = 0; i < g_napp; i++ ) {
			if ( i != s && g_app[i].tacl && g_app[i].own == own ) break;
		}
		if ( i < g_napp ) {
			INT	r = i;

			app_clear(&g_app[r]);
			for ( ; i < g_napp - 1; i++ ) g_app[i] = g_app[i + 1];
			g_napp--;
			if ( g_dflt == r ) g_dflt = ( s > r ) ? s - 1 : s;
			else if ( g_dflt > r ) g_dflt--;
			if ( s > r ) s--;
		}
		g_app[s].own = own;
	}
	g_app[s].fresh = TRUE;
	g_apps_changed = TRUE;
	show_apps();
	ui_set_value(&ui, N_APPS, s + 1);
	show_sel();
}

/* The programs of the program box, with their kinds and templates: how many, *p_all to free with progs_free */
static INT progs_read( PROG **p_all )
{
	TS_UUID	box, *lk = NULL;
	PROG	*all;
	INT	n, i, k = 0;

	*p_all = NULL;
	if ( ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) < E_OK || ( n = ui_lst_lnk(&box, &lk) ) <= 0 ) {
		free(lk);
		return 0;
	}
	all = (PROG *)calloc((size_t)n, sizeof(PROG));
	if ( all == NULL ) {
		free(lk);
		return 0;
	}
	for ( i = 0; i < n; i++ ) {
		T_JSON	root, tf, g, base, it;
		UB	*m, us[TS_UUID_STRLEN + 1];
		INT	len = 0, b;

		if ( ( m = meta_of(&lk[i], &len) ) == NULL ) continue;
		/* the id whole: never longer than the metadata it is in */
		all[k].id = (UB *)malloc((size_t)len + 1);
		if ( all[k].id != NULL && js_parse(m, len, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
		  && js_get(&tf, "program", &g) >= E_OK && js_get_str(&g, "id", all[k].id, len + 1) > 0 ) {
			all[k].uuid = lk[i];
			/* the name whole: never longer than the metadata it is in */
			all[k].name = (UB *)malloc((size_t)len + 1);
			if ( all[k].name != NULL ) {
				all[k].name[0] = 0;
				if ( js_get_str(&g, "name", all[k].name, len + 1) <= 0
				  && js_get_str(&root, "name", all[k].name, len + 1) <= 0 ) {
					all[k].name[0] = 0;
				}
			}
			if ( js_get_str(&g, "kind", all[k].kind, sizeof(all[k].kind)) <= 0 ) {
				(void)put(all[k].kind, 0, sizeof(all[k].kind), "app");
			}
			if ( js_get(&g, "base", &base) >= E_OK ) {
				for ( b = 0, it.s = NULL; js_next(&base, &it); ) b++;
				all[k].base = ( b > 0 ) ? (TS_UUID *)calloc((size_t)b, sizeof(TS_UUID)) : NULL;
				for ( it.s = NULL; all[k].base != NULL && js_next(&base, &it); ) {
					if ( js_str(&it, us, sizeof(us)) == TS_UUID_STRLEN
					  && ts_str_to_uuid((CONST char *)us, &all[k].base[all[k].nbase]) >= E_OK ) {
						all[k].nbase++;
					}
				}
			}
			k++;
		} else {
			free(all[k].id);
			all[k].id = NULL;
		}
		free(m);
	}
	free(lk);
	*p_all = all;
	return k;
}

static void progs_free( PROG *all, INT n )
{
	INT	i;

	for ( i = 0; all != NULL && i < n; i++ ) {
		free(all[i].base);
		free(all[i].name);
		free(all[i].id);
	}
	free(all);
}

static void choose_app( void )
{
	PROG		*all = NULL;
	INT		n = progs_read(&all), i, k, at;
	UB		(*txt)[IF_TEXT] = malloc(IF_TEXT * (size_t)( n + 1 ));
	CONST char	**names = malloc(sizeof(char *) * (size_t)( n + 1 ));
	INT		*of = malloc(sizeof(INT) * (size_t)( n + 1 ));

	if ( txt == NULL || names == NULL || of == NULL ) goto done;
	/* a command opens no object: it is not one to add */
	for ( i = k = 0; i < n; i++ ) {
		CONST char	*kd = (CONST char *)all[i].kind;
		INT		j;

		if ( strcmp(kd, "command") == 0 ) continue;
		j = put(txt[k], 0, IF_TEXT - 44, (CONST char *)all[i].name);
		(void)put(txt[k], j, IF_TEXT, ( strcmp(kd, "accessory") == 0 ) ? "　（小物）"
					   : ( strcmp(kd, "utility") == 0 ) ? "　（道具）" : "　（アプリケーション）");
		names[k] = (CONST char *)txt[k];
		of[k++] = i;
	}
	at = list_form("機能付箋に加えるプログラム", names, k);
	if ( at >= 0 && at < k ) {
		app_add(all[of[at]].id, all[of[at]].name);
	}
done:
	free(txt);
	free((void *)names);
	free(of);
	progs_free(all, n);
}

/* The 付箋 of the program chosen put in the tray: a link to the program object */
static void copy_tag( INT sel )
{
	PROG	*all = NULL;
	INT	n, i, w;
	T_TAD	*frag = NULL;
	T_VOBJ	*lv;
	TS_UUID	id;
	CONST char *head = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>";

	if ( sel < 0 || sel >= g_napp ) {
		tell("複写する機能付箋を選んでください", NULL);
		return;
	}
	n = progs_read(&all);
	if ( g_app[sel].tacl ) {
		/* a TACL 付箋: the link to its script, carrying the 付箋 (its leave as sealed here) */
		i = n;
	} else {
		for ( i = 0; i < n && strcmp((CONST char *)all[i].id, (CONST char *)g_app[sel].id) != 0; i++ ) ;
		if ( i == n ) {
			progs_free(all, n);
			tell("このプログラムはシステムにありません", (CONST char *)g_app[sel].id);
			return;
		}
	}
	lv = (T_VOBJ *)calloc(1, sizeof(T_VOBJ));
	if ( lv != NULL && tad_parse((CONST UB *)head, (SZ)strlen(head), NULL, &frag) >= E_OK && frag != NULL ) {
		ID	fid = fn_system();
		INT	band = tad_closed_h(IF_CHSZ, TAD_D_DEFAULT);
		UB	*buf = NULL;
		SZ	size = 0;
		CONST UB *lname = ( i < n ) ? all[i].name : g_app[sel].name;

		lv->target = ( i < n ) ? all[i].uuid : g_app[sel].script;
		lv->recno = 0;
		if ( i == n && g_app[sel].data != NULL ) {
			INT	al = js_apl_put(NULL, 0, TACL_APP_ID, g_app[sel].name, (CONST UB *)g_app[sel].data, 0, NULL, 0);
			UB	*apl = ( al > 0 ) ? (UB *)malloc((size_t)al + 1) : NULL;

			if ( apl != NULL && js_apl_put(NULL, 0, TACL_APP_ID, g_app[sel].name, (CONST UB *)g_app[sel].data, 0,
						       apl, al + 1) > 0 ) {
				(void)tad_vobj_set(lv, TAD_W_APPLIST, apl, al);
			}
			free(apl);
		}
		if ( tad_vobj_set(lv, TAD_W_NAME, lname, -1) < E_OK ) {
			tell("メモリが足りないため、複写できませんでした", NULL);
			tad_free(frag);
			free(lv);
			progs_free(all, n);
			return;
		}
		if ( fid > 0 ) (void)fn_set_size(fid, IF_CHSZ);
		w = ( fid > 0 ) ? fn_width(fid, TAD_VS(lv->vname)) : IF_CHSZ * 6;
		lv->right = tad_closed_w(IF_CHSZ, TAD_D_DEFAULT, w);
		lv->bottom = band;
		lv->height = band;
		lv->frcol = 0x000000;
		lv->chcol = 0x000000;
		lv->tbcol = 0xFFFFFF;
		lv->bgcol = 0xFFFFFF;
		lv->chsz = IF_CHSZ;
		lv->disp = TAD_D_DEFAULT;
		if ( tad_lnk_add(frag, lv, &id) >= E_OK ) {
			(void)tad_write_mem(frag, NULL, 0, &size);
			buf = (UB *)malloc((size_t)size + 1);
			if ( buf != NULL && tad_write_mem(frag, buf, size + 1, &size) >= E_OK ) {
				T_TRREC	r;

				memset(&r, 0, sizeof(r));
				r.kind = TR_TAD;
				r.data = buf;
				r.size = size;
				if ( tr_psh_dat(&r, 1, (CONST UB *)"機能付箋") >= E_OK ) say("copied");
			}
			free(buf);
		}
	}
	if ( frag != NULL ) tad_free(frag);
	if ( lv != NULL ) tad_vobj_clear(lv);
	free(lv);
	progs_free(all, n);
}

/* The set in hand in the tray, as a fragment; NULL none */
static T_TAD *tray_frag( void )
{
	T_TRINF	inf;
	T_TAD	*doc = NULL;
	UB	*b;
	SZ	asz = 0;
	INT	i;

	for ( i = 0; ; i++ ) {
		if ( tr_ref_rec(TR_HAND, i, &inf) < E_OK ) break;	/* past the last record of the set */
		if ( inf.kind != TR_TAD || inf.size <= 0 ) continue;
		b = (UB *)malloc((size_t)inf.size + 1);
		if ( b == NULL ) break;
		if ( tr_rea_rec(TR_HAND, i, b, inf.size, &asz) >= E_OK && tad_parse(b, asz, NULL, &doc) >= E_OK ) {
			free(b);
			return doc;
		}
		free(b);
	}
	return NULL;
}

/*
 * The tray whole (tr_get_stsv), malloc'd: asked with room for what it
 * said it takes, again while a set put in meanwhile makes it more
 */
static T_TRSTSV *tray_stsv( void )
{
	T_TRSTSV	*s;
	ER		n = tr_get_stsv(NULL, 0), got;

	while ( n > 0 ) {
		s = (T_TRSTSV *)malloc((size_t)n);
		if ( s == NULL ) return NULL;
		got = tr_get_stsv(s, n);
		if ( got >= E_OK && got <= n ) return s;
		free(s);
		n = got;
	}
	return NULL;
}

static BOOL tray_has( void )
{
	T_TRSTSV *s = tray_stsv();
	BOOL	has = FALSE;

	if ( s != NULL && s->hand > 0 && s->hand <= s->nlevel
	  && s->set[s->hand].nrec > 0 ) {
		has = TRUE;
	}
	free(s);
	return has;
}

/* The programs of the links in the tray taken into the list: the program object, or one of its templates */
static void paste_tags( void )
{
	T_TAD	*frag = tray_frag();
	T_VOBJ	*lv = (T_VOBJ *)calloc(1, sizeof(T_VOBJ));	/* zeroed: empty */
	PROG	*all = NULL;
	INT	n, np, i, k, b, got = 0;

	np = progs_read(&all);
	if ( frag != NULL && lv != NULL ) {
		n = tad_lnk_count(frag);
		for ( i = 0; i < n; i++ ) {
			if ( tad_lnk_get(frag, i, lv) < E_OK ) continue;
			for ( k = 0; k < np; k++ ) {
				BOOL	is = same_uuid(&all[k].uuid, &lv->target);

				for ( b = 0; !is && b < all[k].nbase; b++ ) is = same_uuid(&all[k].base[b], &lv->target);
				if ( is ) {
					app_add(all[k].id, all[k].name);
					got++;
					break;
				}
			}
			if ( k < np ) continue;
			/* a TACL 付箋 copied (a link carrying one), or a script's link: as when it is dropped */
			{
				char	*apl = NULL, *d = NULL;
				TS_UUID	scr;

				if ( lv->vapplist != NULL && lv->vapplist_len > 0 ) {
					apl = (char *)malloc((size_t)lv->vapplist_len + 1);
					if ( apl != NULL ) {
						memcpy(apl, lv->vapplist, (size_t)lv->vapplist_len);
						apl[lv->vapplist_len] = 0;
						d = apl_tacl(apl);
					}
				}
				if ( d != NULL && tsl_data_script(d, &scr) ) {
					if ( tacl_add(&scr, d, FALSE) >= 0 ) got++;
				} else if ( is_script(&lv->target) ) {
					if ( tacl_add(&lv->target, NULL, FALSE) >= 0 ) got++;
				}
				free(d);
				free(apl);
			}
		}
	}
	if ( frag != NULL ) tad_free(frag);
	if ( lv != NULL ) tad_vobj_clear(lv);
	free(lv);
	progs_free(all, np);
	if ( got == 0 ) {
		tell("トレーに台本かプログラムの付箋がありません", NULL);
	}
}

/*
 * Links dropped on the window: on the list of 機能付箋 (付箋指定 shown),
 * a script's link adds a TACL 付箋 and a program's link its 機能付箋;
 * any other link is refused with a word on the message line. Let go
 * elsewhere, nothing is taken.
 */
static void drop_in( void )
{
	T_OBDROP	*d = ui_drop(&ui);
	PROG		*all = NULL;
	INT		np, i, k, b, got = 0, bad = 0, at = -1;

	if ( d == NULL ) return;
	if ( ui_sheet(&ui) != SHEET_APPS || d->n <= 0 || d->x < LIST_L || d->x >= LIST_R || d->y < LIST_T || d->y >= LIST_B ) {
		ui_drop_answer(&ui, d, OB_DR_REFUSE, "");
		say("drop refused: not on the list");
		return;
	}
	np = progs_read(&all);
	for ( i = 0; i < d->n; i++ ) {
		for ( k = 0; k < np; k++ ) {
			BOOL	is = same_uuid(&all[k].uuid, &d->v[i].target);

			for ( b = 0; !is && b < all[k].nbase; b++ ) is = same_uuid(&all[k].base[b], &d->v[i].target);
			if ( is ) break;
		}
		if ( k < np ) {
			app_add(all[k].id, all[k].name);
			for ( at = 0; at < g_napp && strcmp((CONST char *)g_app[at].id, (CONST char *)all[k].id) != 0; at++ ) ;
			got++;
		} else if ( is_script(&d->v[i].target) ) {
			at = tacl_add(&d->v[i].target, NULL, FALSE);
			if ( at >= 0 ) got++;
		} else {
			bad++;
		}
	}
	progs_free(all, np);
	if ( got == 0 ) {
		ui_drop_answer(&ui, d, OB_DR_REFUSE, "台本かプログラムの仮身をドロップしてください");
		say("drop refused: no script or program");
		return;
	}
	ui_drop_answer(&ui, d, OB_DR_ACCEPT, bad > 0 ? "台本かプログラムの仮身だけを加えました" : "機能付箋を加えました");
	show_apps();
	if ( at >= 0 && at < g_napp ) ui_set_value(&ui, N_APPS, at + 1);
	show_sel();
	if ( at >= 0 && at < g_napp && g_app[at].tacl ) {
		char	line[IF_LOG];

		snprintf(line, sizeof(line), "dropped tacl needs %s", ( g_app[at].needs != NULL && g_app[at].needs[0] != 0 )
			 ? g_app[at].needs : "-");
		say(line);
	} else {
		say("dropped program");
	}
}

/* ---------------------------------------------------------------- the buttons */

static void button( INT num )
{
	INT	sel = ui_value(&ui, N_APPS) - 1, i;
	WHO	w;

	switch ( num ) {
	case N_B_OWNER:
		if ( who_choose("所有者", W_USER, TRUE, &w) ) {
			g_prt->owner = w.u;
			show_owner();
		}
		break;
	case N_B_GROUP:
		if ( who_choose("グループ", W_GROUP, TRUE, &w) ) {
			g_prt->group = w.u;
			show_owner();
		}
		break;
	case N_B_ACL_ADD: {
		UINT	ops = 0;

		if ( ui_value(&ui, N_ACL_R) != 0 ) ops |= OB_OP_R;
		if ( ui_value(&ui, N_ACL_W) != 0 ) ops |= OB_OP_W;
		if ( ui_value(&ui, N_ACL_X) != 0 ) ops |= OB_OP_EXEC;
		if ( !who_choose("個別の利用権を与える相手", 0, FALSE, &w) ) {
			break;
		}
		/* one entry for each: given again, it is the rights that change */
		for ( i = 0; i < g_prt->nacl; i++ ) {
			if ( g_prt->acl[i].kind == w.kind && same_uuid(&g_prt->acl[i].who, &w.u) ) break;
		}
		if ( i == g_prt->nacl ) {
			T_OBPRT	*np = prt_room(g_prt, g_prt->nacl + 1, g_prt->nrmask);

			if ( np == NULL ) break;
			g_prt = np;
		}
		g_prt->acl[i].kind = w.kind;
		g_prt->acl[i].who = w.u;
		g_prt->acl[i].ops = ops;
		show_acl();
		break;
	}
	case N_B_ACL_DEL:
		i = ui_value(&ui, N_ACL) - 1;
		if ( i >= 0 && i < g_prt->nacl ) {
			T_OBPRT	*np;

			for ( ; i < g_prt->nacl - 1; i++ ) g_prt->acl[i] = g_prt->acl[i + 1];
			/* one entry fewer: the limits move up after the entries left */
			np = prt_room(g_prt, g_prt->nacl - 1, g_prt->nrmask);
			if ( np != NULL ) g_prt = np;
			show_acl();
		}
		break;
	case N_B_APP_ADD:
		choose_app();
		show_apps();
		break;
	case N_B_APP_DEL:
		if ( sel >= 0 && sel < g_napp && !g_app[sel].listed ) {
			tell("実身の種類で選べるプログラムは削除できません", (CONST char *)g_app[sel].name);
		} else if ( sel >= 0 && sel < g_napp ) {
			app_clear(&g_app[sel]);
			for ( i = sel; i < g_napp - 1; i++ ) g_app[i] = g_app[i + 1];
			g_napp--;
			if ( g_dflt == sel ) g_dflt = ( g_napp > 0 ) ? 0 : -1;
			else if ( g_dflt > sel ) g_dflt--;
			g_apps_changed = TRUE;
			show_apps();
		}
		break;
	case N_B_APP_UP:
	case N_B_APP_DOWN: {
		/* the 機能付箋 chosen moved a place up or down the list */
		INT	to = ( num == N_B_APP_UP ) ? sel - 1 : sel + 1;
		APP	t;

		if ( sel < 0 || sel >= g_napp || to < 0 || to >= g_napp ) break;
		t = g_app[sel];
		g_app[sel] = g_app[to];
		g_app[to] = t;
		if ( g_dflt == sel ) g_dflt = to;
		else if ( g_dflt == to ) g_dflt = sel;
		g_apps_changed = TRUE;
		show_apps();
		ui_set_value(&ui, N_APPS, to + 1);
		show_sel();
		say(( num == N_B_APP_UP ) ? "moved up" : "moved down");
		break;
	}
	default:
		break;
	}
}

/* ---------------------------------------------------------------- reading and writing */

/* What 実身情報 says, read from the object itself */
static void show_info( void )
{
	T_JSON	root;
	T_OBREC	rec[64];
	UB	*m, b[IF_TEXT], t[IF_TEXT];
	char	us[TS_UUID_STRLEN + 1];
	INT	n = 0, i, cnt = 0, bytes = 0, links = 0;
	D	d;
	ID	k;

	m = meta_of(&g_obj, &n);
	if ( m == NULL || js_parse(m, n, &root) < E_OK ) {
		free(m);
		m = NULL;
	}
	b[0] = 0;
	if ( m != NULL ) (void)js_get_str(&root, "name", b, sizeof(b));
	ui_set_text(&ui, N_ROW + 0, (CONST char *)b);
	ts_uuid_text(&g_obj, us);
	ui_set_text(&ui, N_ROW + 1, us);
	/* the relationship, each in brackets with a space between */
	b[0] = 0;
	if ( m != NULL ) {
		T_JSON	rel, it;
		INT	k2 = 0;

		if ( js_get(&root, "relationship", &rel) >= E_OK ) {
			for ( it.s = NULL; js_next(&rel, &it); ) {
				if ( js_str(&it, t, sizeof(t)) < 0 ) continue;
				if ( k2 > 0 ) k2 = put(b, k2, sizeof(b), " ");
				k2 = put(b, k2, sizeof(b), "[");
				k2 = put(b, k2, sizeof(b), (CONST char *)t);
				k2 = put(b, k2, sizeof(b), "]");
			}
		}
	}
	ui_set_text(&ui, N_ROW + 2, (CONST char *)b);
	b[0] = 0;
	if ( m != NULL ) (void)js_get_str(&root, "maker", b, sizeof(b));
	ui_set_text(&ui, N_ROW + 3, (CONST char *)b);
	{
		CONST char	*keys[3] = { "makeDate", "updateDate", "accessDate" };

		for ( i = 0; i < 3; i++ ) {
			t[0] = 0;
			if ( m != NULL ) (void)js_get_str(&root, keys[i], t, sizeof(t));
			put_time(b, sizeof(b), t);
			ui_set_text(&ui, N_ROW + 4 + i, (CONST char *)b);
		}
	}
	k = ob_opn_obj(&g_obj, OB_OP_ATRRD);
	if ( k > 0 && ob_lst_rec(k, rec, 64, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 64; i++ ) {
			if ( rec[i].recno == 0 ) bytes = (INT)rec[i].size;
		}
	}
	if ( k > 0 ) ob_cls_obj(k);
	n = put_num(b, 0, sizeof(b), bytes);
	(void)put(b, n, sizeof(b), " バイト");
	ui_set_text(&ui, N_ROW + 7, (CONST char *)b);
	d = 0;
	if ( m != NULL ) d = js_get_num(&root, "recordCount", 0);
	(void)put_num(b, 0, sizeof(b), (INT)d);
	ui_set_text(&ui, N_ROW + 8, (CONST char *)b);
	d = 0;
	if ( m != NULL ) d = js_get_num(&root, "refCount", 0);
	(void)put_num(b, 0, sizeof(b), (INT)d);
	ui_set_text(&ui, N_ROW + 9, (CONST char *)b);
	{
		UB	*r = NULL;
		T_TAD	*doc = NULL;
		INT	len = ui_rec_all(&g_obj, 0, 0, &r);

		if ( len > 0 && tad_parse(r, len, NULL, &doc) >= E_OK && doc != NULL ) {
			links = tad_lnk_count(doc);
			tad_free(doc);
		}
		free(r);
	}
	(void)put_num(b, 0, sizeof(b), links);
	ui_set_text(&ui, N_ROW + 10, (CONST char *)b);
	free(m);
}

/* The protection, the list 実行 shows and 起動固定, as they are now */
static void load( void )
{
	T_DTREQ	rq;
	T_DTANS	an;
	INT	i, n = 1, k;

	g_prt = prt_read(&g_obj);
	g_prt_ok = (BOOL)( g_prt != NULL );
	if ( !g_prt_ok ) g_prt = prt_new(0, 0);
	g_prt0 = ( g_prt != NULL ) ? prt_dup(g_prt) : NULL;
	if ( g_prt == NULL || g_prt0 == NULL ) g_prt_ok = FALSE;

	while ( g_napp > 0 ) {
		g_napp--;
		app_clear(&g_app[g_napp]);
	}
	g_dflt = -1;
	link_read();
	for ( i = 0; i < n; i++ ) {
		req_init(&rq, DT_RQ_APPS);
		rq.recno = i;
		rq.flags = DT_F_INFO;
		memset(&an, 0, sizeof(an));
		if ( ask_desktop(&rq, &an, 5000) < E_OK || !app_room(g_napp + 1) ) break;
		n = (INT)an.how;
		{
			CONST UB	*t = dq_ans_text(&g_dq, DT_TAIL_TEXT);

			for ( k = 0; t[k] != 0 && t[k] != '\t'; k++ ) ;
			if ( t[k] != '\t' ) continue;	/* no program's id */
			/* the id and the name, each whole */
			g_app[g_napp].id = (UB *)malloc((size_t)k + 1);
			g_app[g_napp].name = (UB *)strdup((CONST char *)t + k + 1);
			if ( g_app[g_napp].name == NULL || g_app[g_napp].id == NULL ) {
				free(g_app[g_napp].name);
				free(g_app[g_napp].id);
				break;
			}
			memcpy(g_app[g_napp].id, t, (size_t)k);
			g_app[g_napp].id[k] = 0;
		}
		{
			/* its 固有データ: the object's applist's, or the link's own for the link's TACL 付箋 */
			APP		*a = &g_app[g_napp];
			SZ		dl = 0;
			CONST UB	*d = dq_ans_part(&g_dq, DT_TAIL_DATA, &dl);

			a->data = NULL;
			a->needs = NULL;
			a->tacl = FALSE;
			a->own = (BOOL)( ( an.flags & DT_F_LINK ) != 0 );
			a->on = 1;
			a->fresh = FALSE;
			if ( a->own ) {
				a->data = apl_tacl(g_link_apl);
			} else if ( d != NULL && dl > 0 ) {
				a->data = (char *)malloc((size_t)dl + 1);
				if ( a->data != NULL ) {
					memcpy(a->data, d, (size_t)dl);
					a->data[dl] = 0;
				}
			}
			if ( strcmp((CONST char *)a->id, TACL_APP_ID) == 0 && a->data != NULL
			  && tsl_data_script(a->data, &a->script) ) {
				a->tacl = TRUE;
				a->needs = needs_of(&a->script);
				a->on = ( strstr(a->data, "\"on\":\"container\"") != NULL ) ? 2 : 1;
			}
		}
		g_app[g_napp].listed = (BOOL)( ( an.flags & DT_F_KIND ) == 0 );
		if ( ( an.flags & DT_F_DEFAULT ) != 0 ) g_dflt = g_napp;
		g_napp++;
	}
	/* the link's own TACL 付箋 when the object's applist has one too: listed after the object's */
	if ( g_link_tacl ) {
		char	*d = apl_tacl(g_link_apl);
		TS_UUID	scr;
		BOOL	there = FALSE;

		for ( i = 0; i < g_napp; i++ ) there = there || ( g_app[i].tacl && g_app[i].own );
		if ( !there && d != NULL && tsl_data_script(d, &scr) ) {
			INT	at = tacl_add(&scr, d, TRUE);

			if ( at >= 0 ) {
				T_JSON	root, e;
				UB	nm[IF_TEXT];

				/* its name as the link's applist says it */
				if ( js_parse((CONST UB *)g_link_apl, (INT)strlen(g_link_apl), &root) >= E_OK
				  && js_get(&root, TACL_APP_ID, &e) >= E_OK && js_get_str(&e, "name", nm, sizeof(nm)) > 0 ) {
					free(g_app[at].name);
					g_app[at].name = (UB *)strdup((CONST char *)nm);
				}
			}
		}
		free(d);
	}
	g_dflt0 = ( g_dflt >= 0 && g_dflt < g_napp && !g_app[g_dflt].own ) ? (UB *)strdup((CONST char *)g_app[g_dflt].id) : NULL;
	g_apps_changed = FALSE;
}

/* The link 管理情報 was started on: the applist it has of its own, read from its record */
static void link_read( void )
{
	UB	*r = NULL;
	T_TAD	*doc = NULL;
	T_VOBJ	*lv;
	INT	len;

	free(g_link_apl);
	g_link_apl = NULL;
	g_link_tacl = FALSE;
	g_from_link = (BOOL)( !same_uuid(&arg.parent, &nobody) && !same_uuid(&arg.vobjid, &nobody) );
	g_obj_script = is_script(&g_obj);
	if ( !g_from_link ) return;
	lv = (T_VOBJ *)calloc(1, sizeof(T_VOBJ));
	len = ui_rec_all(&arg.parent, 0, 0, &r);
	if ( lv != NULL && len > 0 && tad_parse(r, len, NULL, &doc) >= E_OK && doc != NULL
	  && tad_lnk_find(doc, &arg.vobjid, lv) >= E_OK && lv->vapplist != NULL && lv->vapplist_len > 0 ) {
		SZ	i, k = 0, n = (SZ)lv->vapplist_len;

		g_link_apl = (char *)malloc((size_t)n + 1);
		for ( i = 0; g_link_apl != NULL && i < n; ) {
			if ( i + 5 < n && memcmp(lv->vapplist + i, "&quot;", 6) == 0 ) {
				g_link_apl[k++] = '"';
				i += 6;
			} else {
				g_link_apl[k++] = (char)lv->vapplist[i++];
			}
		}
		if ( g_link_apl != NULL ) g_link_apl[k] = 0;
		{
			char	*d = apl_tacl(g_link_apl);
			TS_UUID	s;

			g_link_tacl = (BOOL)( d != NULL && tsl_data_script(d, &s) );
			free(d);
		}
	}
	if ( doc != NULL ) tad_free(doc);
	if ( lv != NULL ) {
		tad_vobj_clear(lv);
		free(lv);
	}
	free(r);
}

/* What the desktop says of 起動固定, and where the window the link was chosen in stands */
static void lock_state( INT *p_x, INT *p_y )
{
	T_DTREQ	rq;
	T_DTANS	an;

	req_init(&rq, DT_RQ_INFO_KEEP);
	rq.flags = DT_F_ASK;
	memset(&an, 0, sizeof(an));
	an.look.w = an.look.h = -1;
	g_lockable = g_lock_was = FALSE;
	if ( ask_desktop(&rq, &an, 5000) >= E_OK ) {
		g_lockable = (BOOL)( ( an.flags & DT_F_LOCKABLE ) != 0 );
		g_lock_was = (BOOL)( ( an.flags & DT_F_KEEP ) != 0 );
	}
	say(!g_lockable ? "keep cannot be set" : g_lock_was ? "keep on" : "keep off");
	*p_x = ( an.look.w >= 0 ) ? an.look.w + 40 : 80;
	*p_y = ( an.look.h >= 0 ) ? an.look.h + 40 : 80;
}

/* The arguments of a TACL 付箋 as they are written, with "on":"container" put in or taken out */
static char *args_on( CONST char *data, INT on )
{
	CONST char	*a = NULL;
	size_t		al = 0;
	char		*o, *p;
	CONST char	*key = "\"on\":\"container\"";

	(void)tsl_part(data, "args", &a, &al);
	o = (char *)malloc(al + 32);
	if ( o == NULL ) return NULL;
	memcpy(o, ( a != NULL ) ? a : "", al);
	o[al] = 0;
	p = strstr(o, key);
	if ( on == 2 && p == NULL ) {
		if ( al == 0 || strcmp(o, "{}") == 0 ) {
			strcpy(o, "{\"on\":\"container\"}");
		} else if ( o[0] == '{' ) {
			memmove(o + 1 + strlen(key) + 1, o + 1, strlen(o + 1) + 1);
			memcpy(o + 1, key, strlen(key));
			o[1 + strlen(key)] = ',';
		}
	} else if ( on != 2 && p != NULL ) {
		size_t	kl = strlen(key);

		if ( p[kl] == ',' ) kl++;
		else if ( p > o && p[-1] == ',' ) {
			p--;
			kl++;
		}
		memmove(p, p + kl, strlen(p + kl) + 1);
		if ( strcmp(o, "{}") == 0 ) o[0] = 0;
	}
	return o;
}

/*
 * A TACL 付箋 sealed for the leave its script declares, by the person who
 * gives it with 適用 (11.35.3): its 固有データ made anew with the
 * script's link, its arguments and the seal of where it is kept (the
 * object's applist, or the link's own)
 */
static BOOL tacl_seal( APP *a )
{
	T_OBCRD		*crd = (T_OBCRD *)malloc(sizeof(T_OBCRD));
	char		scope[TSL_SCOPE_MAX], hash[TSL_HASH_HEX], *seal = (char *)malloc(TSL_SEAL_TEXT);
	char		*args = args_on(a->data, a->on), *d0, *d1 = NULL;
	TS_UUID		user = nobody;
	CONST TS_UUID	*holder = a->own ? &arg.parent : &g_obj;
	CONST TS_UUID	*vobjid = a->own ? &arg.vobjid : &nobody;
	ER		er = E_NOMEM;

	if ( crd != NULL && ob_get_crd(crd) >= E_OK ) user = crd->user;
	free(crd);
	/* the script with every module it imports, as the run hashes them (tacl_host.c seal_now) */
	er = tsl_digest(&a->script, tsl_read_rec0, NULL, hash);
	if ( er >= E_OK && tsl_scope_of(( a->needs != NULL ) ? a->needs : "", scope, sizeof(scope)) < 0 ) er = E_LIMIT;
	d0 = ( er >= E_OK ) ? tsl_data_make(&a->script, (CONST char *)a->name, args, NULL) : NULL;
	if ( er >= E_OK ) er = E_NOMEM;
	if ( d0 != NULL && seal != NULL ) {
		er = tsl_seal_make(seal, scope, &user, hash, &a->script, d0, holder, vobjid);
		if ( er >= E_OK ) {
			d1 = tsl_data_sealed(d0, seal);
			if ( d1 == NULL ) er = E_NOMEM;
		}
	}
	if ( er >= E_OK ) {
		free(a->data);
		a->data = d1;
		a->fresh = FALSE;
	}
	{
		char	line[80];

		snprintf(line, sizeof(line), "tacl sealed %s (%d)", a->own ? "for the link" : "for the object", (INT)er);
		say(line);
	}
	free(d0);
	free(args);
	free(seal);
	return (BOOL)( er >= E_OK );
}

/*
 * The applist of the link 管理情報 was started on, its TACL 付箋 as the
 * list says now: put (the one it opens with, and fixed to it, when it is
 * the one chosen), or taken off; the desktop has it written
 * (DT_RQ_INFO_LINK). Nothing is asked when the link had none and has none.
 */
static BOOL link_write( BOOL own_dflt )
{
	T_DTREQ	rq;
	T_DTANS	an;
	APP	*o = NULL;
	INT	i, n, n2;
	UB	*apl, *apl2 = NULL;
	CONST UB *src = (CONST UB *)( g_link_apl != NULL ? g_link_apl : "" );
	ER	er;

	for ( i = 0; i < g_napp; i++ ) {
		if ( g_app[i].tacl && g_app[i].own ) o = &g_app[i];
	}
	if ( o == NULL && !g_link_tacl ) return TRUE;
	/* taken off first, so that one put again does not keep being the one it opens with */
	n = js_apl_put(src, (INT)strlen((CONST char *)src), TACL_APP_ID, NULL, NULL, JS_APL_DEL, NULL, 0);
	apl = ( n >= 0 ) ? (UB *)malloc((size_t)n + 1) : NULL;
	if ( apl == NULL || js_apl_put(src, (INT)strlen((CONST char *)src), TACL_APP_ID, NULL, NULL, JS_APL_DEL, apl, n + 1) < 0 ) {
		free(apl);
		return FALSE;
	}
	if ( o != NULL ) {
		UINT	f = own_dflt ? ( JS_APL_DFLT | JS_APL_LOCK ) : 0;

		n2 = js_apl_put(apl, n, TACL_APP_ID, o->name, (CONST UB *)( o->data != NULL ? o->data : "" ), f, NULL, 0);
		apl2 = ( n2 > 0 ) ? (UB *)malloc((size_t)n2 + 1) : NULL;
		if ( apl2 == NULL || js_apl_put(apl, n, TACL_APP_ID, o->name, (CONST UB *)( o->data != NULL ? o->data : "" ), f,
						apl2, n2 + 1) < 0 ) {
			free(apl);
			free(apl2);
			return FALSE;
		}
		free(apl);
		apl = apl2;
		n = n2;
	}
	req_init(&rq, DT_RQ_INFO_LINK);
	/* an applist with nothing in it: the link has none */
	(void)dq_part(&g_dq, DT_TAIL_DATA, apl, ( n == 2 && apl[0] == '{' && apl[1] == '}' ) ? 0 : n);
	er = ask_desktop(&rq, &an, 5000);
	{
		char	line[80];

		snprintf(line, sizeof(line), "link tacl %s (%d)", ( o != NULL ) ? "set" : "taken off", (INT)er);
		say(line);
	}
	if ( er >= E_OK ) {
		free(g_link_apl);
		g_link_apl = (char *)apl;
		g_link_tacl = (BOOL)( o != NULL );
		return TRUE;
	}
	free(apl);
	return FALSE;
}

/* What was set, written: FALSE when the protection could not be */
static BOOL apply( void )
{
	T_DTREQ	rq;
	T_DTANS	an;
	BOOL	ok = TRUE, lock, own_dflt;
	INT	r, c, i, n, at;

	if ( g_prt_ok ) {
		g_prt->mode &= ~0777U;
		for ( r = 0; r < 3; r++ ) {
			for ( c = 0; c < 3; c++ ) {
				if ( ui_value(&ui, N_MODE + r * 3 + c) != 0 ) g_prt->mode |= 0400U >> ( r * 3 + c );
			}
		}
		g_prt->attr &= ~( OB_A_RONLY | OB_A_PERM );
		if ( ui_value(&ui, N_RONLY) != 0 ) g_prt->attr |= OB_A_RONLY;
		if ( ui_value(&ui, N_PERM) != 0 )  g_prt->attr |= OB_A_PERM;
		if ( !( OB_PRT_LEN(g_prt) == OB_PRT_LEN(g_prt0) && memcmp(g_prt, g_prt0, OB_PRT_LEN(g_prt)) == 0 )
		  && ob_set_prt(&g_obj, g_prt) < E_OK ) {
			ok = FALSE;
		}
	}
	/* the TACL 付箋 put or changed here sealed as the person gives its leave by 適用 */
	for ( i = 0; i < g_napp && g_apps_changed; i++ ) {
		if ( g_app[i].tacl && g_app[i].fresh && !tacl_seal(&g_app[i]) ) ok = FALSE;
	}
	own_dflt = (BOOL)( g_dflt >= 0 && g_dflt < g_napp && g_app[g_dflt].own );
	if ( g_apps_changed ) {
		/* the applist's own, and the one it opens with when it is one of its kind */
		INT	odflt = g_dflt;

		if ( own_dflt ) {
			/* the link's own 付箋 opens it, from the link only: the object keeps the one it had */
			for ( odflt = -1, i = 0; g_dflt0 != NULL && i < g_napp; i++ ) {
				if ( !g_app[i].own && strcmp((CONST char *)g_app[i].id, (CONST char *)g_dflt0) == 0 ) odflt = i;
			}
		}
		req_init(&rq, DT_RQ_INFO_APPS);
		for ( i = n = 0, at = -1; i < g_napp; i++ ) {
			if ( g_app[i].own || ( !g_app[i].listed && i != odflt ) ) continue;
			if ( i == odflt ) at = n;
			n++;
		}
		{
			/* the text as long as the list is: the default's place, then a line for each */
			SZ	cap = 16, at_c;
			char	*t;

			for ( i = 0; i < g_napp; i++ ) {
				cap += (SZ)strlen((CONST char *)g_app[i].id) + (SZ)strlen((CONST char *)g_app[i].name) + 3
				     + ( g_app[i].data != NULL ? (SZ)strlen(g_app[i].data) : 0 );
			}
			t = (char *)malloc((size_t)cap);
			if ( t == NULL ) {
				ok = FALSE;
			} else {
				at_c = snprintf(t, (size_t)cap, "%d", at);
				for ( i = 0; i < g_napp; i++ ) {
					if ( g_app[i].own || ( !g_app[i].listed && i != odflt ) ) continue;
					at_c += snprintf(t + at_c, (size_t)( cap - at_c ), "\n%s\t%s",
							 (CONST char *)g_app[i].id, (CONST char *)g_app[i].name);
					/* its 固有データ, with no tab or line feed in it */
					if ( g_app[i].data != NULL && g_app[i].data[0] != 0 && strchr(g_app[i].data, '\t') == NULL
					  && strchr(g_app[i].data, '\n') == NULL ) {
						at_c += snprintf(t + at_c, (size_t)( cap - at_c ), "\t%s", g_app[i].data);
					}
				}
				(void)dq_part(&g_dq, DT_TAIL_TEXT, (CONST UB *)t, at_c);
				free(t);
				if ( ask_desktop(&rq, &an, 5000) < E_OK ) ok = FALSE;
			}
		}
		/* the link's own applist: its TACL 付箋 put, changed or taken off */
		if ( g_from_link && !link_write(own_dflt) ) ok = FALSE;
	}
	/* fixed or let go; still fixed with another default chosen, fixed to that one */
	lock = (BOOL)( ui_value(&ui, N_LOCK) != 0 );
	if ( own_dflt ) {
		/* the link opens with its own 付箋, which link_write fixed it to */
	} else if ( g_lockable && ( lock != g_lock_was || ( lock && g_apps_changed ) ) ) {
		req_init(&rq, DT_RQ_INFO_KEEP);
		rq.flags = lock ? DT_F_KEEP : 0;
		if ( ask_desktop(&rq, &an, 5000) < E_OK ) {
			ok = FALSE;
		} else {
			say(lock ? "keep set on" : "keep set off");
		}
	}
	return ok;
}

/* ---------------------------------------------------------------- the window */

static BOOL is_code( CONST T_MNSEL *sel, CONST char *code )
{
	return (BOOL)( strcmp((CONST char *)sel->code, code) == 0 );
}

static void edit( BOOL copy )
{
	if ( copy ) {
		copy_tag(ui_value(&ui, N_APPS) - 1);
	} else {
		paste_tags();
		show_apps();
	}
}

/* 閉じる, 編集's コピー and 貼り付け (on the 機能付箋 chosen on 付箋指定), and the tail */
static void menu( CONST T_OBNTM *m )
{
	TS_UUID	def;
	T_MNSEL	sel;
	ID	mid;
	INT	s = ui_value(&ui, N_APPS) - 1;
	BOOL	chosen;
	char	line[80];

	if ( ui_uuid(SYSDEF_MENU_INFO, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	(void)mn_chg_atr(mid, NULL, "info.copy", ( s >= 0 && s < g_napp ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "info.paste", tray_has() ? 0 : MN_GREY);
	chosen = (BOOL)( mn_pop_men(mid, ui.kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( !chosen ) return;
	snprintf(line, sizeof(line), "chosen %s", (CONST char *)sel.code);
	say(line);
	if ( is_code(&sel, "close") ) {
		g_closing = TRUE;
	} else if ( is_code(&sel, "info.copy") ) {
		edit(TRUE);
	} else if ( is_code(&sel, "info.paste") ) {
		edit(FALSE);
	}
}

static void event( CONST T_OBNTM *m )
{
	INT	num = 0;

	switch ( ui_event(&ui, m, &num) ) {
	case UI_EV_CLOSE:
		g_closing = TRUE;
		break;
	case UI_EV_MENU:
		menu(m);
		break;
	case UI_EV_KEY:
		if ( ( m->mods & OB_KEY_UP ) == 0 && ( m->mods & ( HID_MOD_LCTRL | HID_MOD_RCTRL ) ) != 0 ) {
			UINT	c = wm_key_cmd(m->code);

			if ( c == KEY_E ) g_closing = TRUE;
			else if ( c == KEY_C ) edit(TRUE);
			else if ( c == KEY_V && tray_has() ) edit(FALSE);
		}
		break;
	case UI_EV_CHANGE:
		if ( num == N_APPS ) apps_follow();
		else if ( num == N_ON || num == N_OWN ) sel_change(num);
		break;
	case UI_EV_DROP:
		drop_in();
		break;
	case UI_EV_BUTTON:
		if ( num == N_OK ) {
			if ( !apply() ) {
				tell("使用者管理を変更できませんでした", "所有者か管理者だけが変更できます");
				break;
			}
			say("applied");
			g_closing = TRUE;
		} else if ( num == N_CANCEL ) {
			g_closing = TRUE;
		} else {
			button(num);
		}
		break;
	default:
		break;
	}
}

/*
 * The window's name: the object's, whole, with の管理情報 after it,
 * written as JSON says a string; in memory to free
 */
static char *title_set( void )
{
	UB	*nm = ui_obj_name(&g_obj);
	char	*t, *json;
	size_t	tl;
	INT	i, k;

	tl = ( ( nm != NULL ) ? strlen((CONST char *)nm) : 0 ) + sizeof("の管理情報");
	t = (char *)malloc(tl);
	json = (char *)malloc(tl * 2 + 16);
	if ( t == NULL || json == NULL ) {
		free(nm);
		free(t);
		free(json);
		return NULL;
	}
	snprintf(t, tl, "%sの管理情報", ( nm != NULL ) ? (CONST char *)nm : "");
	free(nm);
	k = snprintf(json, tl * 2 + 16, "{\"name\":\"");
	for ( i = 0; t[i] != 0; i++ ) {
		if ( t[i] == '"' || t[i] == '\\' ) json[k++] = '\\';
		json[k++] = t[i];
	}
	json[k++] = '"';
	json[k++] = '}';
	json[k] = 0;
	(void)ob_set_atr(ui.kw, (CONST UB *)json, (SZ)k);
	free(json);
	return t;
}

int main( void )
{
	T_OBNTM	m;
	char	*title, line[IF_LOG];
	SZ	n;
	INT	x, y, r, c;

	memset(&arg, 0, sizeof(arg));
	n = ts_get_arg(&arg, sizeof(arg));
	if ( n < (SZ)sizeof(TS_UUID) ) {
		say("no object");
		return 1;
	}
	g_obj = arg.target;
	load();
	lock_state(&x, &y);
	ui_icon(SYSDEF_PROG_INFO);
	ui_attr(WM_ATTR_RESIZE | UI_ATTR_HIDDEN);
	if ( ui_open(&ui, SYSDEF_BOX_INFO, PN_MAIN, x, y) < E_OK ) {
		say("no window");
		return 1;
	}
	title = title_set();
	show_info();
	/* 使用者管理 as the protection reads, every part of it off when it cannot be read */
	for ( r = 0; r < 3; r++ ) {
		for ( c = 0; c < 3; c++ ) {
			ui_set_value(&ui, N_MODE + r * 3 + c, ( g_prt->mode & ( 0400U >> ( r * 3 + c ) ) ) ? 1 : 0);
		}
	}
	ui_set_value(&ui, N_RONLY, ( g_prt->attr & OB_A_RONLY ) ? 1 : 0);
	ui_set_value(&ui, N_PERM, ( g_prt->attr & OB_A_PERM ) ? 1 : 0);
	ui_show(&ui, N_NOPRT, (BOOL)!g_prt_ok);
	if ( !g_prt_ok ) {
		CONST INT	off[] = { N_B_OWNER, N_B_GROUP, N_RONLY, N_PERM, N_ACL, N_ACL_R, N_ACL_W, N_ACL_X,
					  N_B_ACL_ADD, N_B_ACL_DEL };

		for ( r = 0; r < 9; r++ ) ui_off(&ui, N_MODE + r, TRUE);
		for ( r = 0; r < (INT)( sizeof(off) / sizeof(off[0]) ); r++ ) ui_off(&ui, off[r], TRUE);
	}
	ui_set_value(&ui, N_LOCK, g_lock_was ? 1 : 0);
	ui_off(&ui, N_LOCK, (BOOL)!g_lockable);
	show_owner();
	show_acl();
	show_apps();
	ui_reveal(&ui);
	snprintf(line, sizeof(line), "opened %s", ( title != NULL ) ? title : "");
	say(line);
	free(title);

	while ( !g_closing && ui_wait(&ui, &m, TMO_FEVR) >= E_OK ) {
		event(&m);
	}
	ui_close(&ui);
	free(g_prt);
	free(g_prt0);
	while ( g_napp > 0 ) {
		g_napp--;
		app_clear(&g_app[g_napp]);
	}
	free(g_app);
	free(g_link_apl);
	free(g_dflt0);
	say("closed");
	return 0;
}
