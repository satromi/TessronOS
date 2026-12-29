/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	cpu_ext.h
 *	What the part of the kernel for each processor core tells the
 *	peripheral kernel and the drivers
 */

#ifndef __CPU_EXT_H__
#define __CPU_EXT_H__

/* smp.c: the switches of tasks, every processor's together */
IMPORT UD   knl_ctxsw_total( void );

/*
 * cpuclk.c: the limit mhz of the machine's setting was taken (first: for
 * the first time). TRUE when the processor chooses its clock by itself
 * and has said so, and the limit is only kept.
 */
IMPORT BOOL knl_cpu_limit_kept( UW mhz, BOOL first );

#ifdef CPU_CORE_X86_64
/* smp.c */
IMPORT void knl_cpu_brand( char *b, INT max );
IMPORT INT  knl_cpu_cores( INT *p_pkgs );

/* syscall.c: the calling task's thread pointer (the FS base) */
IMPORT ER   knl_set_tls( UBINT tp );

/* mmu.c: requests of translations answered late */
IMPORT UW   knl_tlb_abandoned( INT *p_cpu );

/* cpuclk.c */
IMPORT ER   knl_cpu_x64_clock( UW *p_mean, UW *p_most );
IMPORT ER   knl_cpu_x64_rated( UW *p_base, UW *p_most );
IMPORT ER   knl_cpu_x64_temp( INT *p_deg );

/* apic.c: called when a message's address changes with its processor */
IMPORT ER   (*knl_msi_rewrite_hook)( UINT intno, UD addr );

/* lockup.c: the counter its checks read */
IMPORT UD   knl_lockup_now( void );
#endif

#endif /* __CPU_EXT_H__ */
