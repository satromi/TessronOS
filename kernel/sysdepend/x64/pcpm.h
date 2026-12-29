/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pcpm.h
 *	The power management of a PC, among the parts of the kernel for it:
 *	the sleep of the machine (pm.c), the idle states (cpuidle.c), the
 *	processors' clocks (hwp.c) and the package's mailbox (igt_pcode.c)
 */

#ifndef _SYSDEPEND_X64_PCPM_H_
#define _SYSDEPEND_X64_PCPM_H_

/*
 * pm.c: the power button and the lid; the other processors parked for
 * a sleep, and counted as they come back
 */
IMPORT void	knl_pm_init( void );
IMPORT BOOL	knl_pm_button( void );
IMPORT void	knl_pm_lid( BOOL open );
IMPORT BOOL	knl_pm_nmi( void );
IMPORT void	knl_pm_park_here( void );
IMPORT void	*knl_pm_wake_stack( INT i );
IMPORT UW	knl_pm_back_count( void );
IMPORT void	knl_pm_cpu_lost( void );

/*
 * cpuidle.c: the states taken, the first time and on a processor
 * started again; what they did, for the record
 */
IMPORT void	knl_cpu_pm_start( void );
IMPORT void	knl_cpu_pm_again( T_PCPU *p );
IMPORT INT	knl_cpuidle_text( char *t );
IMPORT INT	knl_cpuidle_wake_text( char *t );

/*
 * hwp.c: whether HWP is to be turned on, decided once; this
 * processor's settings applied; the state, for the record
 */
IMPORT BOOL	knl_hwp_init( void );
IMPORT void	knl_hwp_cpu_apply( void );
IMPORT INT	knl_hwp_text( char *t );

/* igt_pcode.c: a command to the package's mailbox and its answer */
IMPORT ER	knl_igt_pcode_rw( UW cmd, UW in, UW *out );

#endif /* _SYSDEPEND_X64_PCPM_H_ */
