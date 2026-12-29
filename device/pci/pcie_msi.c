/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pcie_msi.c
 *	Message interrupts of the PCI Express functions (MSI-X), for a
 *	machine that has somewhere to send them (cpu_msi.h): the numbers a
 *	message may raise handed out, and the functions' tables written.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/pcie.h>
#include "sysdepend.h"
#include "cpu_msi.h"
#include "sysdepend/cpu/cpu_ext.h"
#include "pcie_int.h"

/* the capability itself */
#define MSIX_CAP_CTRL		0x02	/* count, and the two switches */
#define MSIX_CAP_TABLE		0x04	/* which window, and where in it */
#define MSIX_CTRL_ENABLE	0x8000
#define MSIX_CTRL_FUNCMASK	0x4000
#define MSIX_CTRL_SIZE		0x07ff	/* entries of the table, less one */
#define MSIX_ENT_SIZE		16
#define MSIX_TABLE_BIR(v)	((v) & 0x7)
#define MSIX_TABLE_OFF(v)	((v) & ~0x7U)

LOCAL UINT msi_next = 0;		/* the next number to hand out */
LOCAL UINT msi_end = 0;

/* The numbers there are, looked up once; E_NOEXS when there are none */
EXPORT ER knl_pci_msi_range( void )
{
	UINT	first, num;

	if ( msi_end != 0 ) {
		return E_OK;
	}
	knl_msi_span(&first, &num);
	msi_next = first;
	msi_end  = first + num;
	if ( msi_next == 0 || msi_end <= msi_next || msi_end > N_INTVEC ) {
		msi_end = 0;
		return E_NOEXS;			/* the frame says nothing usable */
	}

	return E_OK;
}

/* The next free number made ready for a message, and the address and data that raise it */
EXPORT ER knl_pcie_msg_direct( UINT *p_intno, UD *p_addr, UW *p_data )
{
	UINT	intno;

	if ( knl_pci_msi_range() < E_OK ) {
		return E_NOEXS;
	}
	if ( msi_next >= msi_end ) {
		return E_LIMIT;			/* the frame has none left */
	}
	intno = msi_next++;
	knl_msi_prepare(intno);			/* the interrupt readied for messages (cpu_msi.h) */
	*p_intno = intno;
	*p_addr = knl_msi_addr(intno);
	*p_data = knl_msi_data(intno);
	return E_OK;
}

/*
 * Give a function one message interrupt and answer the number it will
 * raise. The capability is turned on first with the whole function
 * masked (MSI-X Enable and Function Mask together), as some functions
 * do not answer their table until MSI-X is on; the first time, every
 * entry is masked then, so that none left by the firmware fires. The
 * entry is written while it is masked, as the standard requires, and
 * unmasked once it is whole; the function is unmasked last.
 * With own the number is the function's own even where the machine has
 * its messages taken in by another function (knl_pcihost.msg).
 */
EXPORT ER knl_pci_msix_put( CONST T_PCIDEV *dev, UINT index, UINT *p_intno, BOOL own )
{
	UBINT	table, ent;
	UINT	cap, bir, n, i;
	UW	ctrl, off, data;
	UINT	intno;
	UD	addr;
	BOOL	routed = FALSE;
	ER	er;

	if ( knl_pci_msi_range() < E_OK ) {
		return E_NOEXS;
	}
	cap = ts_pcie_cap_find(dev, PCI_CAP_MSIX);
	if ( cap == 0 ) {
		return E_NOSPT;			/* it has no messages to give */
	}
	ctrl = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, cap + MSIX_CAP_CTRL, 2);
	n = ( ctrl & MSIX_CTRL_SIZE ) + 1;
	if ( index >= n ) {
		return E_PAR;
	}
	off = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, cap + MSIX_CAP_TABLE, 4);
	bir = MSIX_TABLE_BIR(off);
	table = ts_pcie_bar_base(dev, (INT)bir);
	if ( table == 0 ) {
		return E_NOEXS;			/* the window it names is not there */
	}
	table += MSIX_TABLE_OFF(off);
	ent = table + index * MSIX_ENT_SIZE;

	er = ( own || knl_pcihost.msg == NULL ) ? knl_pcie_msg_direct(&intno, &addr, &data)
						: knl_pcihost.msg(dev, &intno, &addr, &data, &routed);
	if ( er < E_OK ) {
		return er;
	}

	/* the capability on, the function masked as a whole */
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + MSIX_CAP_CTRL,
			  ctrl | MSIX_CTRL_ENABLE | MSIX_CTRL_FUNCMASK, 2);
	if ( ( ctrl & MSIX_CTRL_ENABLE ) == 0 ) {
		for ( i = 0; i < n; i++ ) {
			if ( i != index ) {
				*(volatile UW *)(table + i * MSIX_ENT_SIZE + MSIX_ENT_CTRL) = MSIX_CTRL_MASK;
			}
		}
	}

	/* the entry masked while it is written, as the standard asks */
	*(volatile UW *)(ent + MSIX_ENT_CTRL) = MSIX_CTRL_MASK;
	DeviceBarrier();
	*(volatile UW *)(ent + MSIX_ENT_ADDR_LO) = (UW)addr;
	*(volatile UW *)(ent + MSIX_ENT_ADDR_HI) = (UW)( addr >> 32 );
	*(volatile UW *)(ent + MSIX_ENT_DATA) = data;
	DeviceBarrier();
	*(volatile UW *)(ent + MSIX_ENT_CTRL) = 0;
	DeviceBarrier();
	if ( !routed && knl_pcihost.msg_note != NULL ) {
		knl_pcihost.msg_note(intno, dev, cap, ent);
	}

	/* and the function unmasked, with nothing held back */
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + MSIX_CAP_CTRL,
			  ( ctrl | MSIX_CTRL_ENABLE ) & ~MSIX_CTRL_FUNCMASK, 2);

	/* the line is no use once messages are on */
	ctrl = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_COMMAND, 2);
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, PCI_COMMAND,
			  ctrl | PCI_CMD_INTX_OFF, 2);

	*p_intno = intno;

	return E_OK;
}
