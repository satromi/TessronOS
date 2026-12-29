/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_users.c
 *	システム環境設定: 〈ユーザ管理〉: the persons' accounts, changed through the desktop
 */

#include "sysenv_int.h"

/* ---------------------------------------------------------------- 〈ユーザ管理〉 */

/*
 * The persons' accounts, as the desktop lists them (DT_RQ_ACCOUNT,
 * DT_ACC_LIST): whether the person here is an administrator, then each
 * account with whether it is of the administrators' group, whether it
 * has a session and whether it is the person's own. What is done to them
 * is asked of the desktop, which judges whether the asker may and asks
 * the person in panels of its own; the buttons here are off for one who
 * may not only to say so, not to keep them from it.
 */
typedef struct {
	TS_UUID	u;
	BOOL	admin, in, self;
	char	*name;
} UROW;

#define U_AGAIN_MS	1500		/* the list read again this long after a ログアウト asked */

LOCAL UROW	*urow = NULL;
LOCAL INT	nurow = 0;
LOCAL BOOL	u_admin = FALSE;
EXPORT UD	u_again = 0;		/* when the list is read again, ms; 0 not */

LOCAL void users_free( void )
{
	INT	i;

	for ( i = 0; i < nurow; i++ ) free(urow[i].name);
	free(urow);
	urow = NULL;
	nurow = 0;
}

EXPORT void users_buttons( void )
{
	INT	k = ui_value(&ui, P_USERS) - 1;
	BOOL	sel = (BOOL)( k >= 0 && k < nurow );

	ui_off(&ui, P_U_ADD, !u_admin);
	ui_set_value(&ui, P_U_ADMIN, sel && urow[k].admin);
	ui_off(&ui, P_U_ADMIN, !u_admin || !sel);
	ui_off(&ui, P_U_DEL, !u_admin || !sel || urow[k].self);
	ui_off(&ui, P_U_LOGOUT, !u_admin || !sel || urow[k].self || !urow[k].in);
}

/* One line of the list: "UUID<tab>A<tab>L<tab>S<tab>name"; FALSE when it is not one */
LOCAL BOOL users_line( CONST char *s, size_t len, UROW *r )
{
	char	us[TS_UUID_STRLEN + 1];

	if ( len < TS_UUID_STRLEN + 7 || s[TS_UUID_STRLEN] != '\t' ) return FALSE;
	memcpy(us, s, TS_UUID_STRLEN);
	us[TS_UUID_STRLEN] = 0;
	if ( ui_uuid(us, &r->u) < E_OK ) return FALSE;
	s += TS_UUID_STRLEN + 1;
	r->admin = (BOOL)( s[0] == '1' );
	r->in = (BOOL)( s[2] == '1' );
	r->self = (BOOL)( s[4] == '1' );
	len -= TS_UUID_STRLEN + 7;
	r->name = (char *)malloc(len + 1);
	if ( r->name == NULL ) return FALSE;
	memcpy(r->name, s + 6, len);
	r->name[len] = 0;
	return TRUE;
}

/* The list read again from the desktop and shown, the row chosen kept where it can be */
EXPORT void users_fill( void )
{
	T_DTANS		an;
	TS_UUID		nil;
	CONST char	*t, *e;
	char		**line = NULL, s[96];
	INT		keep = ui_value(&ui, P_USERS), cap = 0, i;
	ER		er;

	memset(&nil, 0, sizeof(nil));
	users_free();
	u_admin = FALSE;
	er = desk_req(DT_RQ_ACCOUNT, &nil, DT_ACC_LIST, 0, NULL, &an);
	t = ( er >= E_OK ) ? DESK_TEXT : "";
	for ( ; t[0] != 0; t = ( *e != 0 ) ? e + 1 : e ) {
		e = strchr(t, '\n');
		if ( e == NULL ) e = t + strlen(t);
		if ( strncmp(t, "admin\t", 6) == 0 ) {
			u_admin = (BOOL)( t[6] == '1' );
			continue;
		}
		if ( nurow >= cap ) {
			INT	nc = ( cap > 0 ) ? cap * 2 : 8;
			UROW	*nr = (UROW *)realloc(urow, sizeof(UROW) * (size_t)nc);

			if ( nr == NULL ) break;
			urow = nr;
			cap = nc;
		}
		if ( users_line(t, (size_t)( e - t ), &urow[nurow]) ) nurow++;
	}
	line = (char **)calloc((size_t)( nurow + 1 ), sizeof(char *));
	for ( i = 0; line != NULL && i < nurow; i++ ) {
		size_t	n = strlen(urow[i].name) + 64;

		line[i] = (char *)malloc(n);
		if ( line[i] != NULL ) {
			snprintf(line[i], n, "%s%s%s%s", urow[i].name, urow[i].admin ? "　（管理者）" : "",
				 urow[i].in ? "　（ログイン中）" : "", urow[i].self ? "　（自分）" : "");
		}
	}
	if ( line != NULL ) {
		(void)ui_names(&ui, P_USERS, (CONST char *const *)line, nurow);
		for ( i = 0; i < nurow; i++ ) free(line[i]);
		free(line);
	}
	ui_set_value(&ui, P_USERS, ( keep >= 1 && keep <= nurow ) ? keep : 0);
	ui_set_text(&ui, P_U_WHY, u_admin ? "" : "ユーザの管理は、管理者の権限のあるユーザだけが行えます。");
	users_buttons();
	snprintf(s, sizeof(s), "sysenv: users %d (administrator %d, %d)\n", (INT)nurow, (INT)u_admin, (INT)er);
	DLOG(APP, (CONST UB *)s);
}

/* A button of 〈ユーザ管理〉 pressed: asked of the desktop, and the list read again */
EXPORT void users_do( INT id )
{
	T_DTANS	an;
	TS_UUID	nil;
	INT	k = ui_value(&ui, P_USERS) - 1, op;
	UINT	flags = 0;
	char	s[80];
	ER	er;

	memset(&nil, 0, sizeof(nil));
	if ( id != P_U_ADD && ( k < 0 || k >= nurow ) ) return;
	switch ( id ) {
	case P_U_ADD:		op = DT_ACC_MAKE;	break;
	case P_U_ADMIN:		op = DT_ACC_ADMIN;
		if ( ui_value(&ui, P_U_ADMIN) == 0 ) flags = DT_F_ACC_OFF;
		break;
	case P_U_DEL:		op = DT_ACC_DROP;	break;
	default:		op = DT_ACC_LOGOUT;	break;
	}
	er = desk_req(DT_RQ_ACCOUNT, ( id == P_U_ADD ) ? &nil : &urow[k].u, op, flags, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: users: %d asked (%d)\n", (INT)op, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) tell("ユーザの管理は、管理者の権限のあるユーザだけが行えます。");
	users_fill();
	if ( op == DT_ACC_LOGOUT && er >= E_OK ) u_again = ui_now() + U_AGAIN_MS;	/* logged out by the desktop's loop */
}
