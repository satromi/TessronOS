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
 *	The Bluetooth protocol stack, as the start of the system starts it
 */

#ifndef __PERIPHERAL_BT_EXT_H__
#define __PERIPHERAL_BT_EXT_H__

/* bt.c: registers what the controllers' drivers and the sound device call; before either starts */
IMPORT void	knl_bt_init( void );

#endif /* __PERIPHERAL_BT_EXT_H__ */
