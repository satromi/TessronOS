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
 *	Inside the gateway: the tables of the classes served beside it
 *	(svc_ts.c, svc_dt.c, svc_fs.c) and what those files share
 */

#ifndef _SYSMAN_SVC_INT_H_
#define _SYSMAN_SVC_INT_H_

#include <ts/svc.h>

IMPORT const FP	knl_ts_svc_tbl[TSN_TS_MAX + 1];
IMPORT const FP	knl_fs_svc_tbl[TSN_FS_MAX + 1];
IMPORT const FP	knl_dt_prc_tbl[TSN_DT_MAX + 1];	/* for a process */
IMPORT const FP	knl_dt_svc_tbl[TSN_DT_MAX + 1];	/* for a task of the system process */

/* A string of the process's taken into dst, max bytes with its terminator: EX_OK or an error of fs_ */
IMPORT ER	knl_svc_cstr( CONST char *src, char *dst, INT max );

#endif /* _SYSMAN_SVC_INT_H_ */
