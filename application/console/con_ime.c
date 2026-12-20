/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	con_ime.c
 *	コンソール: かな漢字変換 on the line typed (design 16.5.19)
 *
 *	The converter is the window's of lterm (lt_ime.c): what it commits
 *	goes into the line, what it is still working on is drawn where the
 *	line ends. The line is read with the full-width forms of 英語 taken
 *	as ASCII (con_fold), so a command typed either way is the same.
 */

#include "console.h"

LOCAL LTIME	ime;
LOCAL BOOL	ime_ready = FALSE;

LOCAL void ime_put( void *arg, CONST UB *s, INT n )
{
	(void)arg;
	con_insert(s, n);
}

LOCAL LTIME *the_ime( void )
{
	if ( !ime_ready ) {
		lt_ime_init(&ime, ime_put, NULL);
		ime_ready = TRUE;
	}
	return &ime;
}

EXPORT BOOL ime_busy( void )
{
	return lt_ime_busy(the_ime());
}

EXPORT BOOL ime_key( UINT key, UINT mods, UINT mode )
{
	return lt_ime_key(the_ime(), key, mods, mode);
}

EXPORT void ime_commit( void )
{
	lt_ime_commit(the_ime());
}

EXPORT void ime_press( void )
{
	lt_ime_commit(the_ime());
}

EXPORT void ime_pick( INT row )
{
	lt_ime_pick(the_ime(), row);
}

EXPORT void ime_end( void )
{
	lt_ime_end(the_ime());
}

EXPORT void ime_draw( LTWIN *w, INT x, INT y )
{
	lt_ime_draw(the_ime(), w, x, y);
}
