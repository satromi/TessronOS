/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ser_16550.c
 *	The serial ports of the PC (design 10.5): the 16550 compatible ports
 *	at the ISA addresses COM1 to COM4 that answer, COM1 first, which is
 *	the console's when the monitor found it (tm_com.c). The port is
 *	reached through I/O ports, its interrupt through the IOAPIC input the
 *	ACPI tables give its ISA interrupt (COM1 and COM3 on 4, COM2 and COM4
 *	on 3).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/ser.h>
#include <ts/pm.h>
#include "../../../kernel/sysdepend/acpi/acpi.h"
#include "../../../lib/libtm/libtm.h"
#include "ns16550.h"

/* Whether a 16550 answers at the port: its scratch register keeps what is written */
LOCAL BOOL port_answers( UH port )
{
	out_port_b((UH)( port + UART_SCR ), 0x5a);
	if ( in_port_b((UH)( port + UART_SCR )) != 0x5a ) return FALSE;
	out_port_b((UH)( port + UART_SCR ), 0xa5);
	return in_port_b((UH)( port + UART_SCR )) == 0xa5;
}

LOCAL ER port_add( UH port, UB irq, CONST char *what )
{
	UH	flags = 0;
	UW	gsi = knl_acpi_isa_gsi(irq, &flags);

	return knl_ser_add(port, ( gsi < INTVEC_GSI_NUM ) ? INTVEC_GSI(gsi) : 0, SER_CLOCK,
			   (CONST UB *)what, (BOOL)( tm_uart_present && port == tm_uart_port ));
}

/*
 * After S3 each UART is as from reset: its form, speed and receive interrupt
 * set again. The speed is the one the ports start at; a speed a program set
 * is its to set again.
 */
LOCAL ER ser_pm_suspend( void *arg, INT how )
{
	return E_OK;
}

LOCAL void ser_pm_resume( void *arg, INT how )
{
	INT	i;

	if ( how != PM_S3 ) return;
	for ( i = 0; i < knl_ser_n; i++ ) {
		SERPORT	*p = knl_ser_tbl[i];

		ser_hw_setup(p, TRUE);
		if ( !p->info.polled ) ser_hw_int(p, TRUE);
	}
}

LOCAL CONST T_PMDEV	ser_pm = { "serial", PM_ORD_INPUT, ser_pm_suspend, ser_pm_resume, NULL };

/* Every port of the machine that answers, COM1 first so that the console's is "sera" */
EXPORT INT knl_ser_init( void )
{
	LOCAL CONST struct {
		UH	port;
		UB	irq;
		CONST char *name;
	} com[4] = {
		{ 0x3f8, 4, "COM1 0x3f8" },
		{ 0x2f8, 3, "COM2 0x2f8" },
		{ 0x3e8, 4, "COM3 0x3e8" },
		{ 0x2e8, 3, "COM4 0x2e8" },
	};
	INT	i;

	(void)ts_pm_register(&ser_pm);
	for ( i = 0; i < 4; i++ ) {
		if ( port_answers(com[i].port) ) {
			(void)port_add(com[i].port, com[i].irq, com[i].name);
		}
	}
	return knl_ser_n;
}
