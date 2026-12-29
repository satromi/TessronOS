/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wifi_hw.h
 *	The Wi-Fi card as the network stack above it reaches it: the one on
 *	the PCI bus (wifi_pci.c) and the Raspberry Pi's on SDIO (wifi_sdio.c)
 */

#ifndef __WIFI_HW_H__
#define __WIFI_HW_H__

#include <ts/pcie.h>

/* The card on the PCI bus, FALSE for none (wifi_pci.c; with the simulator, wifi_user_sim.c) */
IMPORT BOOL	knl_wifi_pci_find( T_PCIDEV *out );

/* The state of the card's interrupt, for the record (the same) */
IMPORT void	knl_wifi_irq_say( CONST char *why );

/* wifi_pci.c: the firmware was read: that state recorded once, 3 s and 8 s from now */
IMPORT void	knl_wifi_irq_watch( void );

/* wifi_sdio.c */
IMPORT BOOL	knl_wifi5_host( UD *p_pa, UD *p_size, UINT *p_clk_khz, UINT *p_intr );
IMPORT BOOL	knl_wifi5_host_there( void );
IMPORT ER	knl_wifi5_intr_wait( void );
IMPORT CONST UB	*knl_wifi5_board_mac( void );

#endif /* __WIFI_HW_H__ */
