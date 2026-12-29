/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_tray.c
 *	The tray as a program's menu lists it (ts/tvwin.h)
 */

#include <ts/tvwin.h>
#include <ts/ui.h>
#include <ts/mn.h>
#include <ts/sysdef.h>
#include <stdio.h>
#include <stdlib.h>

EXPORT T_TRSTSV *tv_tray_stsv( void )
{
	T_TRSTSV	*s;
	ER		n = tr_get_stsv(NULL, 0), got;

	while ( n > 0 ) {
		s = malloc((size_t)n);
		if ( s == NULL ) return NULL;
		got = tr_get_stsv(s, n);
		if ( got >= E_OK && got <= n ) return s;
		free(s);
		n = got;
	}
	return NULL;
}

EXPORT void tv_tray_menu( ID mid )
{
	TS_UUID		td;
	T_TRSTSV	*s = tv_tray_stsv();
	UB		*rows;
	INT		i, at = 0, room = 0;

	if ( s == NULL ) return;
	if ( ui_uuid(SYSDEF_MENU_TRAY, &td) >= E_OK ) {
		/* the rows one after another, each with its terminator: the list whole (stride 0) */
		for ( i = 1; i <= s->nlevel; i++ ) room += 12 + s->set[i].namelen + 1;
		rows = malloc((size_t)room + 1);
		if ( rows != NULL ) {
			for ( i = 1; i <= s->nlevel; i++ ) {
				at += snprintf((char *)rows + at, (size_t)( room + 1 - at ), "%d %s", i,
					       (CONST char *)TR_STSV_NAME(s, i)) + 1;
			}
			(void)mn_set_lst(mid, &td, "tray.level", rows, 0, s->nlevel);
			free(rows);
		}
		if ( s->hand > 0 ) (void)mn_chg_idx(mid, &td, "tray.level", s->hand - 1, MN_TICK);
		(void)mn_chg_atr(mid, &td, "tray.clear", ( s->nlevel == 0 ) ? MN_GREY : 0);
	}
	free(s);
}
