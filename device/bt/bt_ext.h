/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bt_ext.h
 *	The Bluetooth controller of the board, as its devinit.c starts it
 */

#ifndef __BT_EXT_H__
#define __BT_EXT_H__

/* bt_uart.c: the one on a UART */
IMPORT void	knl_btu_init( void );

#endif /* __BT_EXT_H__ */
