/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	so_int.h
 *	Inside the network: what the sockets' calls (so_prc.c), the stack
 *	and its parts give one another, beside the calls of ts/so.h
 */

#ifndef _NETWORK_SO_INT_H_
#define _NETWORK_SO_INT_H_

#include <tk/tkernel.h>
#include <ts/svc.h>

/* so_prc.c: the socket calls of a process, and the programs told that the network's configuration changed (so_netwait) */
IMPORT const FP	knl_so_svc_tbl[TSN_SO_MAX + 1];
IMPORT void	knl_so_netchg( void );

/* netbsd/neta_user.c: a frame past the stack to the card in use; 0 when it went into the ring */
IMPORT int	knl_neta_send_frame( CONST void *frame, UD len );

/* netbsd/wifi_nvram.c: the board's settings read out of their document */
IMPORT INT	knl_wifi_nvram( CONST UB *xml, SZ len, UB *out, SZ max, INT *p_drop );

/* netbsd/so_wg.c */
IMPORT void	knl_wg_start( void );

#endif /* _NETWORK_SO_INT_H_ */
