/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wifi_ext.h
 *	What takes the frames a Wi-Fi card received, and what the adapters'
 *	manager (netadp.c) asks of the Wi-Fi
 */

#ifndef __WIFI_EXT_H__
#define __WIFI_EXT_H__

#include <ts/ob.h>
#include <ts/net.h>

/* wifi.c: the Wi-Fi manager */
IMPORT void knl_wifi_rx( CONST UB *frame, INT len );

/* wifi.c: the manager, started by the adapters' manager once the object layer is up */
IMPORT void	knl_wifi_start( void );
IMPORT BOOL	knl_wifi_connected( void );
IMPORT BOOL	knl_wifi_mac_known( void );	/* the card's own address read: the card started */
/* The adapters' list's lines of it; without measured, its signal and rate left out (what is told of) */
IMPORT INT	knl_wifi_line( UB *t, INT n, INT max, BOOL measured );
IMPORT INT	knl_wifi_name( UB *t, INT n, INT max );	/* its name as the adapters are shown */

/* wifi.c: the card, as the stack uses it; link_gen: one more each time a network is joined */
IMPORT BOOL	knl_wifi_present( void );
IMPORT ER	knl_wifi_get_mac( UB *mac );
IMPORT ER	knl_wifi_send( CONST void *frame, SZ len );
IMPORT INT	knl_wifi_recv( void *frame, SZ size, TMO tmout );
IMPORT ER	knl_wifi_stat( T_NETSTAT *nst );
IMPORT UW	knl_wifi_link_gen( void );

/* wifi.c: a line asked of it, and what it shows, as crd may see it (Kfree) */
IMPORT ER   knl_wifi_request( CONST T_OBCRD *crd, CONST char *line );
IMPORT INT  knl_wifi_state_text( CONST T_OBCRD *crd, UB **p_text );

/* wifi.c: the networks kept for everyone made those of a user */
IMPORT void knl_wifi_adopt( CONST TS_UUID *to );

/* wifi.c: the task that serves the tests, where no card started it */
IMPORT void knl_wifi_test_card( void );

#if WIFI_SIM
/* sim/wifisim_ap.c: the simulated access point */
IMPORT void knl_wifisim_ap_rx( CONST UB *frame, INT len );
#endif

#endif /* __WIFI_EXT_H__ */
