/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pcie_rc.c (qemu_virt)
 *	The generic host bridge of the machine: configuration space is one
 *	flat window, no firmware placed the cards, and their lines are SPI 3
 *	to 6.
 */

#include <sys/machine.h>

#ifdef QEMU_VIRT

#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/pcie.h>
#include "sysdepend.h"
#include "../../../device/pci/ecam.h"
#include "../../../device/pci/pcie_int.h"

EXPORT UW knl_pcie_cfg_in( UINT bus, UINT dev, UINT fn, UINT off, INT width )
{
	return knl_ecam_rd(bus, dev, fn, off, width);
}

EXPORT void knl_pcie_cfg_out( UINT bus, UINT dev, UINT fn, UINT off, UW val, INT width )
{
	knl_ecam_wr(bus, dev, fn, off, val, width);
}

EXPORT CONST T_PCIHOST	knl_pcihost = {
	.inta	= 32 + PCIE_INTA_SPI,
	.msix	= knl_pci_msix_put,
};

EXPORT INT knl_pcie_init( void )
{
	return knl_pcie_scan(PCIE_MMIO_PA, PCIE_MMIO_SIZE);
}

#endif /* QEMU_VIRT */
