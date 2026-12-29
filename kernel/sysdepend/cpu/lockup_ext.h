/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lockup_ext.h
 *	What the watch for a stop (kernel/tkernel/lockup.c) offers
 *	the rest of the system, beside the calls of ts/lockup.h
 */

#ifndef __LOCKUP_EXT_H__
#define __LOCKUP_EXT_H__

/* Where a task waits, written to the console, with why it is asked */
IMPORT void knl_lockup_tell_task( ID tskid, CONST char *why );

#endif /* __LOCKUP_EXT_H__ */
