/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ser_pl011.c
 *	The serial ports of an AArch64 machine (design 10.5)
 *
 *	Every port here is a PL011. Which there are comes from the device
 *	tree on QEMU virt (each /pl011@ node, the console's first) and from
 *	the board's own table on the Raspberry Pi 5: the three pin debug
 *	UART and UART0 of the RP1 on the 40 pin header, which is polled, its
 *	interrupts coming through the RP1's own controller. The Raspberry
 *	Pi 4 has UART0 of the BCM2711 on the header (pins 8 and 10, given
 *	back by the Bluetooth with dtoverlay=disable-bt), which is its
 *	console.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ser.h>
#include <ts/dlog.h>
#include "../../lib/libtm/libtm.h"
#include <ts/gpio.h>
#include "serport.h"
#ifdef RPI4
#include "sysdepend/sysdepend.h"
#endif

#ifdef QEMU_VIRT
#define QEMU_PL011_CLOCK	24000000	/* apb_pclk of the machine's UARTs */
#endif

#ifdef RPI5
#define RP1_UART_CLOCK		50000000
#endif

/* What the port is called: what it is and its address */
LOCAL void make_label( UB *out, CONST char *what, UD pa )
{
	CONST char	*hex = "0123456789abcdef";
	INT		n = 0, k;

	while ( what[n] != 0 && n < SER_LABEL_MAX - 14 ) {
		out[n] = (UB)what[n];
		n++;
	}
	out[n++] = ' ';
	out[n++] = '0';
	out[n++] = 'x';
	for ( k = 36; k >= 0; k -= 4 ) {
		if ( ( pa >> k ) != 0 || k == 0 ) {
			out[n++] = (UB)hex[( pa >> k ) & 0xF];
		}
	}
	out[n] = 0;
}

LOCAL ER port_add( UD pa, UINT intno, UW clock, CONST char *what, BOOL polled )
{
	UBINT	base = DEV_BASE(pa);
	UB	label[SER_LABEL_MAX];

	make_label(label, what, pa);
	return knl_ser_add(base, polled ? 0 : intno, clock, label, (BOOL)( base == tm_uart_base ));
}

/*
 * Every port of the machine, the console's first so that it is "sera".
 */
EXPORT INT knl_ser_init( void )
{
#ifdef QEMU_VIRT
	INT	i;

	if ( knl_pl011_n == 0 ) {
		(void)port_add(PL011_UART0_PA, PL011_UART0_INTNO, QEMU_PL011_CLOCK,
			       "PL011", FALSE);
	}
	for ( i = 0; i < knl_pl011_n; i++ ) {
		if ( knl_pl011_pa[i] == DBG_UART_PA ) {
			(void)port_add(knl_pl011_pa[i], knl_pl011_int[i], QEMU_PL011_CLOCK,
				       "PL011", FALSE);
		}
	}
	for ( i = 0; i < knl_pl011_n; i++ ) {
		if ( knl_pl011_pa[i] != DBG_UART_PA && knl_pl011_pa[i] != 0 ) {
			(void)port_add(knl_pl011_pa[i], knl_pl011_int[i], QEMU_PL011_CLOCK,
				       "PL011", ( knl_pl011_int[i] == 0 ));
		}
	}
#endif
#ifdef RPI5
	BOOL	rp1_console = (BOOL)( tm_uart_base == RP1_UART0_BASE );

	if ( rp1_console ) {
		(void)port_add(RP1_UART0_PA, 0, RP1_UART_CLOCK, "RP1 UART0", TRUE);
	}
	(void)port_add(PL011_UART10_PA, PL011_UART10_INTNO, PL011_UART10_CLOCK,
		       "debug UART", FALSE);
	if ( !rp1_console && CNF_RP1_UART0 ) {
		ER	er;

#if CNF_BOOT_TRACE
		tm_printf((UB *)"TessronOS: > rp1 uart0\n");
#endif
		er = rp1_uart_init(115200);
		if ( er >= E_OK ) {
			(void)port_add(RP1_UART0_PA, 0, RP1_UART_CLOCK, "RP1 UART0", TRUE);
		} else {
			DLOG(SYS, (UB *)"TessronOS: RP1 UART0 not set up (%d)\n", (INT)er);
		}
	}
#endif
#ifdef RPI4
	{
		/* the UART's clock as the firmware set it (init_uart_clock), 48MHz unless told */
		UW	clk = 0;

		if ( knl_fw_value(TAG_GET_CLOCK_RATE, FW_CLOCK_UART, &clk) < E_OK
		  || clk < 1000000 || clk > 200000000 ) {
			clk = PL011_UART0_CLOCK;
		}
		(void)port_add(PL011_UART0_PA, PL011_UART0_INTNO, clk, "UART0", FALSE);
	}
#endif
	return knl_ser_n;
}
