/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	rpi_dev.h
 *	The devices of a Raspberry Pi board and the tests on the machine, as
 *	its devinit.c starts them
 */

#ifndef _SYSDEPEND_RPI_DEV_H_
#define _SYSDEPEND_RPI_DEV_H_

/* objtest.c: the board's devices tried from a task (OBJTEST=1) */
IMPORT void	knl_objtest_start( void );

/* rpi4/tpanel.c: a touch screen on the header's pins */
IMPORT INT	knl_tpanel_init( void );

/* rpi5/pwrbtn.c: the power button */
IMPORT ER	knl_pwrbtn_init( void );

/*
 * rpi5/sndtest.c, rpi5/hevctest.c: the sound and the H.265 decoder
 * tried (SNDTEST=1, HEVCTEST=1)
 */
IMPORT void	knl_sndtest_start( void );
IMPORT void	knl_hevctest_start( void );

#endif /* _SYSDEPEND_RPI_DEV_H_ */
