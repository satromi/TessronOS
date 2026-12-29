/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	objtest.c (Raspberry Pi 4)
 *	What the checks on the board (kernel/sysdepend/rpi/objtest.c) need to
 *	know of the Raspberry Pi 4 family, and the checks of the board as a
 *	whole that QEMU's raspi4b cannot show (docs/design/03-platform.md
 *	3.6.4): the processors that came up, the memory found, how the SD
 *	card moves its data, the PCIe link and what is on it, and the
 *	Ethernet link. The one card image is meant to answer as many
 *	questions about a board as it can in one start.
 */

#include <sys/machine.h>
#include <ts/dlog.h>

#ifdef RPI4

#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/net.h>
#include <ts/pcie.h>
#include <ts/board.h>
#include <ts/blk.h>
#include "tkernel/pfalloc.h"
#include "sysdepend.h"
#include "sysdepend/rpi/objtest.h"

#define LINK_MS		6000		/* an Ethernet link takes a few seconds to come up */

/* The four processors, and the memory the device tree gave */
LOCAL void check_board( void )
{
	char	s[160];
	UD	mb = 0, dma = knl_pf_total_count(ZONE_DMA32) >> 8;
	INT	i;

	for ( i = 0; i < knl_mem_range_n; i++ ) {
		mb += knl_mem_range[i].size >> 20;
	}
	tm_sprintf((UB *)s, (UB *)"%s, revision %06x, %d of %d processors, %d MB in %d ranges, %d MB for DMA",
		   knl_board.name, knl_board.rev, knl_num_prc, knl_num_cpu, (INT)mb, knl_mem_range_n, (INT)dma);
	knl_objtest_note("board", knl_board.kind != BOARD_UNKNOWN && knl_num_prc == 4 && mb >= 900, s);
}

/* The card the system came up from, and how its data moves */
LOCAL void check_sd( void )
{
	static CONST char *way[4] = { "the data port", "SDMA", "ADMA2 32 bit", "ADMA2 64 bit" };
	INT	m = knl_sd_dma_mode(-1);
	char	s[80];

	tm_sprintf((UB *)s, (UB *)"data moved by %s", ( m >= 0 && m < 4 ) ? way[m] : "?");
	knl_objtest_note("sd", m > 0, s);
}

/* The PCIe link and what is on it: the VL805 on the Pi 4 and 400 */
LOCAL void check_pcie( void )
{
	T_PCIDEV	d;
	char		s[120];
	INT		i, n = ts_pcie_count(), xhci = 0;

	for ( i = 0; i < n; i++ ) {
		if ( ts_pcie_get(i, &d) < E_OK ) continue;
		DLOG(OB, (UB *)"objtest:   pci %d:%d.%d %04x:%04x class %02x.%02x.%02x\n",
			  d.bus, d.dev, d.fn, d.vendor, d.device, d.class_code, d.subclass, d.prog_if);
		if ( d.class_code == 0x0c && d.subclass == 0x03 && d.prog_if == 0x30 ) xhci++;
	}
	tm_sprintf((UB *)s, (UB *)"%d functions, %d xHCI", n, xhci);
	if ( knl_board.kind == BOARD_CM4 ) {
		knl_objtest_note("pcie", TRUE, s);		/* the slot may well be empty */
	} else {
		knl_objtest_note("pcie", n >= 2 && xhci == 1, s);
	}
}

/* The Ethernet link, waited for a while */
LOCAL void check_ethernet( void )
{
	T_NETSTAT	st;
	UB		mac[6] = { 0, 0, 0, 0, 0, 0 };
	char		s[96];
	INT		waited;
	BOOL		up = FALSE, mac_ok = FALSE;

	if ( net_get_mac(mac) >= E_OK ) {
		mac_ok = ( ( mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5] ) != 0 && ( mac[0] & 1 ) == 0 );
	}
	for ( waited = 0; waited < LINK_MS; waited += 200 ) {
		if ( net_stat(&st) >= E_OK && st.up ) {
			up = TRUE;
			break;
		}
		tk_dly_tsk(200);
	}
	tm_sprintf((UB *)s, (UB *)"MAC %02x:%02x:%02x:%02x:%02x:%02x, link %s",
		   mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], up ? "up" : "down (no cable?)");
	knl_objtest_note("ethernet", mac_ok && up, s);
}

LOCAL void check_first( void )
{
	check_board();
	check_sd();
	check_pcie();
}

/* gpio-0, gpio-1 and gpio-2 */
LOCAL CONST INT	bank_pins[] = { 28, 18, 12 };

EXPORT CONST T_OBJTEST_BOARD	knl_objtest_board = {
	.pins		= bank_pins,
	.nbanks		= 3,
	.pull_bank	= 0,
	.led		= { 1, "42 ", "42 out 1", "42 out 0", "blinked three times through gpio-1" },
	.own		= { { 0, "14 out 1 -\n" }, { 1, "28 out 0 -\n" } },
	.own_told	= "console TXD %d, PHY MDIO %d",
	.rng200		= TRUE,
	.first		= check_first,
	.after_usb	= check_ethernet,
};

#endif /* RPI4 */
