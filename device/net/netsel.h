/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	netsel.h (x64 PC)
 *	The network cards of a PC and the one the stack uses (netsel.c), and
 *	the adapters' manager that chooses it (netadp.c).
 */

#ifndef __NETSEL_H__
#define __NETSEL_H__

#include <ts/net.h>

/* The cards, as netsel.c and the machine's setting NET_ADAPTER name them */
#define NETSEL_VNET	0		/* virtio-net (QEMU), "vnet" */
#define NETSEL_E1K	1		/* Intel's e1000e family (the I219), "e1k" */
#define NETSEL_CDC	2		/* a USB adapter of the communications class, "cdcnet" */
#define NETSEL_WIFI	3		/* the Wi-Fi, "wifi" */
#define NETSEL_RE	4		/* Realtek's RTL8111/8168, "re" */
#define NETSEL_RGE	5		/* Realtek's RTL8125, "rge" */
#define NETSEL_IGC	6		/* Intel's I225/I226, "igc" */
#define NETSEL_USBV	7		/* a USB adapter by its maker's protocol (RTL8152/8153, AX88179), "usblan" */
#define NETSEL_N	8

/*
 * A card that registers itself (knl_netsel_add): the machine's other cards
 * stay as they are, and a build or a machine without it knows nothing of it.
 * label: what it is, for the adapters' list; its length.
 */
typedef struct {
	ER	(*get_mac)( void *ctx, UB *mac );
	ER	(*send)( void *ctx, CONST void *frame, SZ len );
	INT	(*recv)( void *ctx, void *frame, SZ size, TMO tmout );
	ER	(*stat)( void *ctx, T_NETSTAT *st );
	BOOL	(*told)( void *ctx );		/* something says when its link changes */
	INT	(*speed)( void *ctx );		/* in Mb/s, 0 while its link is down */
	INT	(*label)( void *ctx, UB *t, INT max );
	void	*ctx;
} T_NETDRV;

IMPORT void	knl_netsel_add( INT c, CONST T_NETDRV *d );
IMPORT CONST T_NETDRV *knl_netsel_drv( INT c );	/* NULL when card c registered nothing */

/*
 * The Wi-Fi (NETSEL_WIFI), reached through get_mac, send, recv and stat of
 * w: registered once, before the first ask for a card's address (netadp.c).
 * In a build without the Wi-Fi nobody does.
 */
IMPORT void	knl_netsel_wifi( CONST T_NETDRV *w );

IMPORT INT	knl_netsel_first( void );		/* the first card there is */
IMPORT INT	knl_netsel_card( void );		/* the card in use */
IMPORT void	knl_netsel_set( INT c );		/* the card chosen */
IMPORT ER	knl_netsel_mac( INT c, UB *mac );
IMPORT ER	knl_netsel_stat( INT c, T_NETSTAT *st );

/*
 * Whether there is a card whose link nothing tells of (knl_netadp_link):
 * the board's Ethernet, whose PHY has no interrupt, and the Intel
 * Ethernet without its interrupt. The adapters' manager looks at such a
 * card every second.
 */
IMPORT BOOL	knl_netsel_silent( void );

/*
 * The first card: ts/net.h's calls of its driver, built with these names
 * (build_make/x64.mk, wifi_arm.mk): virtio-net on a PC, the board's
 * Ethernet on the others
 */
#ifdef X64
IMPORT ER	knl_vnet_get_mac( UB *mac );
IMPORT ER	knl_vnet_send( CONST void *frame, SZ len );
IMPORT INT	knl_vnet_recv( void *frame, SZ size, TMO tmout );
IMPORT ER	knl_vnet_stat( T_NETSTAT *st );
#else
IMPORT ER	knl_eth_get_mac( UB *mac );
IMPORT ER	knl_eth_send( CONST void *frame, SZ len );
IMPORT INT	knl_eth_recv( void *frame, SZ size, TMO tmout );
IMPORT ER	knl_eth_stat( T_NETSTAT *st );
#endif

/*
 * x86_64/e1k.c; told: a change of the link is told by its interrupt;
 * speed: Mb/s, 0 while it is down, and the card's device number
 */
IMPORT ER	knl_e1k_get_mac( UB *m );
IMPORT ER	knl_e1k_send( CONST void *frame, SZ len );
IMPORT INT	knl_e1k_recv( void *frame, SZ size, TMO tmout );
IMPORT ER	knl_e1k_stat( T_NETSTAT *st );
IMPORT BOOL	knl_e1k_told( void );
IMPORT INT	knl_e1k_speed( UH *p_device );

/* ../usb/x86_64/cdcnet.c: a card on USB */
IMPORT BOOL	knl_cdcnet_present( void );
IMPORT ER	knl_cdcnet_get_mac( UB *mac );
IMPORT ER	knl_cdcnet_send( CONST void *frame, SZ len );
IMPORT INT	knl_cdcnet_recv( void *frame, SZ size, TMO tmout );
IMPORT ER	knl_cdcnet_stat( T_NETSTAT *st );

#endif /* __NETSEL_H__ */
