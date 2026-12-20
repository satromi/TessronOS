/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lxp_admin.c
 *	The administrator's rights asked of the desktop (ts_admin_ask).
 *
 *	Kept apart from lxp_main.c: <ts/uapp.h> brings in <ts/fs.h>, whose
 *	O_CREAT, O_EXCL, O_TRUNC and O_APPEND are the file layer's numbers,
 *	not the C library's. In a source that calls open() they would take
 *	the place of <fcntl.h>'s, and libposix would read O_CREAT as no
 *	flag at all: a file not yet there would not be made (ENOENT).
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uapp.h>
#include "lxpkg.h"

EXPORT ER lxp_admin_ask( CONST char *what )
{
	return ts_admin_ask(what, NULL);
}
