/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pcie_int.h
 *	Inside device/pci/: the table of the functions, and what each machine
 *	gives the PCI Express code
 */

#ifndef _PCIE_INT_H_
#define _PCIE_INT_H_

#include <ts/pcie.h>

/*
 * The machine's part, beside knl_pcie_cfg_in and knl_pcie_cfg_out
 * (ts/pcie.h). A member that is NULL is something the machine does not
 * have.
 */
typedef struct {
	/* the firmware numbered the buses and gave every window its address: both are kept */
	BOOL	fw_placed;

	/* the number pin A of slot 0 raises, the four pins rotating with the slot; 0 with none */
	UINT	inta;

	/* what is added to a window's address on the bus for the processor's */
	CONST __UINT64_TYPE__	*cpu_offset;

	/* the line of a function, when it is not the one above; 0 with none, and why in how */
	UINT	(*intx)( CONST T_PCIDEV *d, char *how, INT max );

	/* messages: knl_pci_msix_put, NULL when the machine has nowhere to send them */
	ER	(*msix)( CONST T_PCIDEV *dev, UINT index, UINT *p_intno, BOOL own );

	/*
	 * A number for a function's message, and the address and data it
	 * writes; *p_routed TRUE when these never change after this. NULL:
	 * knl_pcie_msg_direct
	 */
	ER	(*msg)( CONST T_PCIDEV *dev, UINT *p_intno, UD *p_addr, UW *p_data, BOOL *p_routed );

	/* an MSI-X entry was written at entry, not routed */
	void	(*msg_note)( UINT intno, CONST T_PCIDEV *dev, UINT cap, UBINT entry );

	/* plain messages (MSI), tried when a function has no MSI-X */
	ER	(*msi_plain)( CONST T_PCIDEV *dev, UINT *p_intno );

	/* a message was enabled, before the driver defines its handler */
	void	(*msg_made)( UINT intno );
} T_PCIHOST;

IMPORT CONST T_PCIHOST	knl_pcihost;

/* pcie.c: the table, moved when it grows, and one more function's place in it */
IMPORT T_PCIDEV	*knl_pci_dev;
IMPORT INT	knl_pci_ndev;
IMPORT BOOL	knl_pci_room( void );
IMPORT void	knl_pci_bar_size( T_PCIDEV *d, INT i, INT *p_next );
IMPORT BOOL	knl_pci_line_taken( UINT intno );

/* What a table entry of the message capability (MSI-X) holds */
#define MSIX_ENT_ADDR_LO	0x0
#define MSIX_ENT_ADDR_HI	0x4
#define MSIX_ENT_DATA		0x8
#define MSIX_ENT_CTRL		0xc
#define MSIX_CTRL_MASK		0x00000001

/* pcie_msi.c */
IMPORT ER	knl_pci_msi_range( void );
IMPORT ER	knl_pci_msix_put( CONST T_PCIDEV *dev, UINT index, UINT *p_intno, BOOL own );
IMPORT ER	knl_pcie_msg_direct( UINT *p_intno, UD *p_addr, UW *p_data );

#endif /* _PCIE_INT_H_ */
