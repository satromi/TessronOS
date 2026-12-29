/*
 *----------------------------------------------------------------------
 *    micro T-Kernel 3.00.04
 *
 *    Copyright (C) 2006-2021 by Ken Sakamura.
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 *
 *    Released by TRON Forum(http://www.tron.org) at 2021/05/17.
 *
 *----------------------------------------------------------------------
 */

/*
 *    libtm.h
 *    T-Monitor compatible calls library
 */

#include <config_tm.h>

#define	CHR_CR		(0x0D)		/* Carriage Return */
#define	CHR_ETX		(0x03)		/* End of TeXt */
#define	CHR_LF		(0x0A)		/* Line Feed */

IMPORT void tm_com_init(void);

/* The console taken by one processor at a time, interrupts disabled */
IMPORT UINT tm_out_lock( void );
IMPORT void tm_out_unlock( UINT intsts );

IMPORT void tm_snd_dat( const UB* buf, INT size );
IMPORT void tm_rcv_dat( UB* buf, INT size );

/* libtm.c: the keys read through the serial driver once it has the port, NULL before */
IMPORT INT	(*tm_getc_hook)( void );

/*
 * sysdepend/ns16550/tm_com.c: what is written handed on as well, NULL
 * for no one; the port, and whether there is one
 */
IMPORT void	(*tm_mirror)( const UB *buf, INT size );
IMPORT UH	tm_uart_port;
IMPORT BOOL	tm_uart_present;

/* sysdepend/pl011/tm_com.c: the registers of the console's UART */
IMPORT UBINT	tm_uart_base;
