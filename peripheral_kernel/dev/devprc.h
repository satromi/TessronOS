/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devprc.h
 *	What the part of the devices above the drivers gives the layers
 *	that start it
 */

#ifndef __DEVPRC_H__
#define __DEVPRC_H__

#include <tk/tkernel.h>

/* devreg.c: the tables the drivers call registered, before any device is started (sysinit.c) */
IMPORT void	knl_devhook_start( void );

/* uusb.c: what the USB manager calls for the devices the processes open */
IMPORT void	knl_uusb_regist( void );

/*
 * netadp.c, in a build that can choose a card: the Wi-Fi given to the
 * choice of the cards; the adapters' manager started, by the first ask for
 * a card's address; a card's link or a card changed
 */
IMPORT void	knl_netadp_regist( void ) __attribute__((weak));
IMPORT void	knl_netadp_start( void ) __attribute__((weak));
IMPORT void	knl_netadp_link( void ) __attribute__((weak));

/* bootlogfs.c, a PC's: the file layer given to the start's records (bootlog.c) */
IMPORT void	knl_bootlogfs_regist( void );

#endif /* __DEVPRC_H__ */
