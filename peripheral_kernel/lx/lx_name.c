/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_name.c
 *	The names a Linux program expects that are not the objects' own
 *	(design 5.10.6), turned into the objects' names before objfs walks
 *	them (knl_objfs_name_hook):
 *
 *	  /proc/self[/...]		/proc/<pid>[/...]
 *	  /proc/thread-self[/...]	/proc/<pid>[/...]
 *	  /dev/pts/N			/dev/ptsN
 *
 *	Only the paths of a Linux process are turned; those of the other
 *	processes are walked as they are. /dev/fd/N and /dev/stdin, stdout
 *	and stderr name the process's own descriptors and are opened in
 *	lx_openat, not walked.
 */

#include "lx/lx.h"

LOCAL BOOL name_is( CONST char *s, CONST char *name, CONST char **p_rest )
{
	while ( *name != 0 ) {
		if ( *s++ != *name++ ) return FALSE;
	}
	if ( *s != 0 && *s != '/' ) return FALSE;
	*p_rest = s;
	return TRUE;
}

/* "<head><num><rest>" into out: its length, or 0 when it does not fit */
LOCAL INT put_num( char *out, INT max, CONST char *head, UINT num, CONST char *rest )
{
	char	d[12];
	INT	n = 0, k = 0;

	do { d[k++] = (char)( '0' + num % 10 ); num /= 10; } while ( num != 0 );
	while ( *head != 0 ) {
		if ( n >= max - 1 ) return 0;
		out[n++] = *head++;
	}
	while ( k > 0 ) {
		if ( n >= max - 1 ) return 0;
		out[n++] = d[--k];
	}
	while ( *rest != 0 ) {
		if ( n >= max - 1 ) return 0;
		out[n++] = *rest++;
	}
	out[n] = 0;
	return n;
}

LOCAL INT lx_name( CONST char *path, char *out, INT max )
{
	LXPRC	*lp = knl_lx_me();
	CONST char *s = path, *rest;
	UINT	n;

	if ( lp == NULL ) {
		return 0;
	}
	while ( *s == '/' ) s++;
	if ( name_is(s, "proc/self", &rest) || name_is(s, "proc/thread-self", &rest) ) {
		return put_num(out, max, "/proc/", (UINT)lp->pid, rest);
	}
	if ( name_is(s, "dev/pts", &rest) && rest[0] == '/' && rest[1] >= '0' && rest[1] <= '9' ) {
		for ( n = 0, rest++; *rest >= '0' && *rest <= '9'; rest++ ) {
			n = n * 10 + (UINT)( *rest - '0' );
			if ( n > 0xFFFFFF ) return 0;
		}
		return put_num(out, max, "/dev/pts", n, rest);
	}
	return 0;
}

/* From the first Linux process on: one hook, set once */
EXPORT void knl_lx_name_init( void )
{
	static BOOL done = FALSE;

	if ( !__atomic_exchange_n(&done, TRUE, __ATOMIC_ACQ_REL) ) {
		knl_objfs_name_hook(lx_name);
	}
}
