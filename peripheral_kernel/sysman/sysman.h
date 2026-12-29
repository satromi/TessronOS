/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sysman.h
 *	Inside the kernel: what the process manager, the system call
 *	gateway and the clock give one another and the other parts of the
 *	kernel, beside the calls of ts/proc.h and ts/dt.h. The files that
 *	define these read this header too, so that a declaration that
 *	differs from its definition does not compile.
 */

#ifndef _SYSMAN_SYSMAN_H_
#define _SYSMAN_SYSMAN_H_

#include <tk/tkernel.h>
#include <ts/svc.h>

/* proc.c */
IMPORT BOOL	knl_tsk_holds_mtx( ID tid );
IMPORT UW	knl_prc_stuck_wait( ID pid, ID *p_wid );
IMPORT BOOL	knl_prc_ufault( UBINT va, UD esr );
IMPORT ER	knl_prc_faults( ID pid, UD out[3] );
IMPORT ER	knl_prc_mem_wx( ID pid, UD out[6] );
IMPORT ER	knl_prc_mem_prot( void *adr, SZ size, UINT *p_prot );
IMPORT INT	knl_prc_pri_nice( PRI pri );	/* the nice value of a priority */
IMPORT ER	knl_prc_nice( ID pid, INT *p_nice, PRI *p_base );
IMPORT ER	knl_prc_set_nice( ID pid, INT nice );
IMPORT UD	knl_prc_made( void );
IMPORT UW	knl_prc_ter_inside;		/* ts_ter_prc that found the process inside a call */
IMPORT ID	knl_prc_tk_cre( INT kind, CONST void *pk );
IMPORT ID	knl_prc_cre_tsk( CONST T_CTSK *pk );	/* a task of the calling process, in its space */

/* svc_tk.c: the T-Kernel calls of a process, by their numbers */
IMPORT const FP	knl_tk_prc_tbl[TSN_TK_MAX + 1];

/* datetime.c: the time zone as the TZ variable and as a TZif file */
IMPORT INT	knl_dt_posix_tz( char *buf, INT max );
IMPORT INT	knl_dt_tzif( UB *buf, INT max );

#endif /* _SYSMAN_SYSMAN_H_ */
