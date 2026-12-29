/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_gate.h
 *	The way in of a process's calls (svc_gate.c): as the entry of the
 *	processor core makes it, and what a layer that serves a class of
 *	calls uses of it
 */

#ifndef _SYSMAN_SVC_GATE_H_
#define _SYSMAN_SVC_GATE_H_

#include "sysdepend/cpu_task.h"
#include <ts/svc.h>
#include <ts/proc.h>
#include <ts/ob.h>

/* The call whose number and arguments are in the entry frame: its answer */
IMPORT UBINT	knl_svc_gateway( T_EXCFRAME *frame );

/*
 * The functions of a class served by the layer above, by their numbers:
 * TSN_DP_MAX + 1 of them for TSN_CLASS_DP, TSN_WM_MAX + 1 for
 * TSN_CLASS_WM, NULL for a number not in use. Given once for each class,
 * as that layer starts and before there are processes, and never taken
 * back; the table is read by every processor and does not change. Until
 * then, a call of the class is E_RSFN. E_PAR: another class.
 */
IMPORT ER	knl_svc_regist( UINT cls, const FP *tbl );

/* Whether the credentials let ops on the system's object of role (fixed by default) */
IMPORT BOOL	knl_svc_may_on( CONST char *role, CONST char *fixed, CONST T_OBCRD *crd, UINT ops );

/* Whether the calling process may use its memory at p..p+len for this */
Inline BOOL user_ok( CONST void *p, SZ len, BOOL write )
{
	return knl_prc_user_ok(ts_get_pid(), p, len, write);
}

#endif /* _SYSMAN_SVC_GATE_H_ */
