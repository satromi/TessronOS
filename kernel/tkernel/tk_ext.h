/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tk_ext.h
 *	What the memory manager, the devices, the interrupts and the random
 *	source give the rest of the kernel, besides the T-Kernel calls
 */

#ifndef __TK_EXT_H__
#define __TK_EXT_H__

/* memory.c: the heap (Kmalloc) and those that give pages back when it wants them */
IMPORT SZ   knl_Ifree_bytes( void );
IMPORT SZ   knl_Iheap_bytes( void );
IMPORT ER   knl_Ishrinker_regist( SZ (*fn)( SZ want ) );
IMPORT BOOL knl_Ishrink( SZ want );
IMPORT SZ   knl_Iused( INT *p_areas );	/* the bytes in use, and in how many areas */

/* deviceio.c: what was read and written through the devices */
IMPORT BOOL knl_dev_io_get( ID devid, BOOL all, UD out[9] );
IMPORT void knl_dev_rd_get( UD out[2] );

/* inttarget.c: how many times an interrupt has arrived */
IMPORT BOOL knl_int_count_of( UINT intno, UW *p_n );

/*
 * inttarget.c: the count a driver keeps of its interrupt, for its
 * device's object to show; NULL: none kept
 */
IMPORT void	knl_int_count_at( UINT intno, volatile UW *cnt );

/* rng.c: an interrupt's moment mixed into the random numbers */
IMPORT void	knl_rng_irq( UINT intno );

#endif /* __TK_EXT_H__ */
