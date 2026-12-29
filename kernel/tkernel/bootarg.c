/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bootarg.c
 *	A value of the command line the kernel was started with, by its key
 *	(include/ts/board.h)
 */

#include <sys/machine.h>
#include "kernel.h"
#include <ts/board.h>

EXPORT BOOL knl_bootarg( CONST UB *args, CONST char *key, UB *val, INT max )
{
	CONST UB	*p = args;
	INT		i, n;

	while ( *p != '\0' ) {
		while ( *p == ' ' || *p == '\t' || *p == '\n' ) p++;
		for ( i = 0; key[i] != '\0' && p[i] == (UB)key[i]; i++ ) ;
		if ( key[i] == '\0' && p[i] == '=' ) {
			p += i + 1;
			for ( n = 0; p[n] != '\0' && p[n] != ' ' && p[n] != '\t' && p[n] != '\n'; n++ ) {
				if ( n < max - 1 ) val[n] = p[n];
			}
			if ( max > 0 ) val[( n < max - 1 ) ? n : max - 1] = '\0';
			return TRUE;
		}
		while ( *p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' ) p++;
	}
	return FALSE;
}
