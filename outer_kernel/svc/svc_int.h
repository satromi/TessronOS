/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_int.h
 *	Shared by the drawing calls (svc_dp.c) and the window calls
 *	(svc_wm.c) of a process
 */

#ifndef __OUTER_SVC_INT_H__
#define __OUTER_SVC_INT_H__

#include <ts/dp.h>
#include "sysman/svc_gate.h"

/* svc_dp.c: whether the calling process may draw in environment gid */
IMPORT BOOL knl_svc_dp_mine( INT gid );
/* svc_dp.c: the drawing environment of a window, from a key that may write it (TSN_WM_OBJ_GID) */
IMPORT INT  knl_svc_wm_obj_gid( ID key );

/* A rectangle of the process's, copied in: E_MACV when it cannot be read */
Inline ER user_rect( CONST T_DPRECT *r, T_DPRECT *out )
{
	if ( !user_ok(r, sizeof(*r), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(out, r, sizeof(*out));
	return E_OK;
}

#endif /* __OUTER_SVC_INT_H__ */
