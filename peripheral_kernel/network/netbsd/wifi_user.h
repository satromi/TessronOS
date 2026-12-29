/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wifi_user.h
 *	What the Wi-Fi manager asks of the card and of its bus
 */

#ifndef _NETWORK_NETBSD_WIFI_USER_H_
#define _NETWORK_NETBSD_WIFI_USER_H_

#include "../../../device/net/wifi/wifi_hw.h"

/* wifi_user_sim.c: the simulator's station (WIFI_SIM=1) */
IMPORT BOOL	knl_wifisim_present( void );

/* wifi_user_rpi5.c: the Raspberry Pi 5's own card, and that it has no firmware to run */
IMPORT BOOL	knl_wifi5_present( void );
IMPORT BOOL	knl_wifi5_no_firmware( void );

#endif /* _NETWORK_NETBSD_WIFI_USER_H_ */
