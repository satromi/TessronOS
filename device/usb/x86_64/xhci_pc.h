/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	xhci_pc.h
 *	The xHCI of a PC's chipset: what xhci.c, usbman.c and the records
 *	take of xhci_pc.c, and what it takes of xhci.c
 */

#ifndef __XHCI_PC_H__
#define __XHCI_PC_H__

#include <ts/pcie.h>
#include "../usbdev.h"

/*
 * xhci_pc.c: before the controller is taken and after it runs; the
 * role of a port that is host and device; the ports and registers, for
 * the record
 */
IMPORT void	knl_xhci_pc_before( CONST T_PCIDEV *d );
IMPORT void	knl_xhci_pc_after( USBHC *hc );
IMPORT BOOL	knl_xhci_pc_role( USBHC *hc, UW *cfg0, UW *cfg1, UW *cfg0_was, UW *cfg1_was, BOOL *host );
IMPORT INT	knl_xhci_pc_ports( INT hcidx, UW *portsc, UB *major, INT max, UH *version );
IMPORT INT	knl_xhci_pc_regs( INT hcidx, UW *w, INT max );

/*
 * xhci.c: every isochronous TD made to interrupt; the address of an
 * extended capability, 0 none
 */
IMPORT void	knl_xhci_pc_no_bei( USBHC *hc );
IMPORT UBINT	knl_xhci_pc_xcap( USBHC *hc, INT id );

#endif /* __XHCI_PC_H__ */
