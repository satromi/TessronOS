/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts_home.c
 *	The path of the caller's own object, the HOME a POSIX or Linux
 *	program it starts is given (docs/design/05-process.md 5.8.1,
 *	08-object.md 8.7.7)
 *
 *	A person's own object in USERS is theirs alone (owner the person,
 *	mode 0700), so what a program keeps in HOME -- the sign-in of a
 *	program, its keys -- is not read by another person logged in at the
 *	same time. "/" links to USERS (knl_usres_start), and USERS to the
 *	own objects: the path is "/" USERS's name "/" the own object's name,
 *	as the file layer names them. The names are not worked out here but
 *	read from the directories themselves, each one found by the object
 *	its path reaches (ts_lkp_obj), so that a name shown with "~2" or
 *	shortened is taken as the file layer gives it.
 *
 *	It uses the calls on objects and files only and links the POSIX
 *	layer's ts_lkp_obj (lib/libposix psx_stub.S), so a program links it
 *	together with that.
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/sysdef.h>
#include <ts/uapp.h>

IMPORT ER  ts_lkp_obj( CONST char *path, TS_UUID *p_uuid );

#define HM_ENTS		16

LOCAL INT hm_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL hm_same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	CONST UB	*x = (CONST UB *)a, *y = (CONST UB *)b;
	INT		i;

	for ( i = 0; i < (INT)sizeof(TS_UUID); i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

/*
 * In directory dir (a path ending in '/'), the name whose path reaches
 * want, put after dir in out (max bytes, dir already there): its length
 * in all, or E_NOEXS
 */
LOCAL INT hm_find( char *out, INT max, CONST TS_UUID *want )
{
	T_DIRENT	ents[HM_ENTS];
	TS_UUID		u;
	INT		fd, n, i, k, dl = hm_len(out), nl;
	ER		er = E_NOEXS;

	fd = fs_open(out, O_RDONLY);
	if ( fd < 0 ) return E_NOEXS;
	while ( er < E_OK && ( n = fs_getdents(fd, ents, HM_ENTS) ) > 0 ) {
		for ( i = 0; i < n && er < E_OK; i++ ) {
			if ( ( ents[i].mode & FS_IFMT ) != FS_IFDIR ) continue;
			nl = hm_len((CONST char *)ents[i].name);
			if ( nl == 0 || dl + nl + 2 > max ) continue;
			for ( k = 0; k < nl; k++ ) out[dl + k] = (char)ents[i].name[k];
			out[dl + nl] = 0;
			if ( ts_lkp_obj(out, &u) >= E_OK && hm_same(&u, want) ) {
				er = dl + nl;
			} else {
				out[dl] = 0;
			}
		}
	}
	(void)fs_close(fd);
	return er;
}

ER ts_home( char *out, INT max )
{
	TS_UUID	own, usres;
	INT	n;

	if ( out == NULL || max < 4 ) return E_PAR;
	out[0] = 0;
	if ( ob_fnd_usr(NULL, OB_USR_FIND, &own) < E_OK ) return E_NOEXS;
	if ( ob_fnd_sys(SYSROLE_USRES, SYSDEF_USRES, &usres) < E_OK ) return E_NOEXS;
	out[0] = '/';
	out[1] = 0;
	n = hm_find(out, max, &usres);
	if ( n < 0 ) {
		out[0] = 0;
		return E_NOEXS;
	}
	out[n] = '/';
	out[n + 1] = 0;
	n = hm_find(out, max, &own);
	if ( n < 0 ) {
		out[0] = 0;
		return E_NOEXS;
	}
	return E_OK;
}
