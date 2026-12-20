/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	hw_setting.c (x64 PC)
 *	Board dependent start-up and shutdown: off through ACPI (\_S5),
 *	a reset through the FADT's reset register; through the ACPI
 *	interpreter when it is running (\_PTS run first, acpica_off.c),
 *	else by the tables alone (acpi.c). \_TTS and the PCI functions'
 *	wake are done earlier, while the system still runs (devinit.c,
 *	knl_finish_device).
 */

#include <sys/machine.h>
#include <ts/dlog.h>

#ifdef X64

#include "kernel.h"
#include <sys/sysdef.h>
#include <tm/tmonitor.h>
#include "sysdepend.h"

IMPORT BOOL	knl_acpi_os_alone;	/* acpi_os.c */
IMPORT INT	knl_stop_others( void );	/* smp.c */

EXPORT void knl_startup_hw( void )
{
	/* nothing to do: the firmware left the machine as the kernel takes it */
}

/*
 * The last steps run on this processor alone: the others halted with
 * their interrupts off, so that no task or interrupt of theirs runs AML,
 * touches the embedded controller or starts a transfer while \_PTS runs
 * and the sleep registers are written. A processor stops only where its
 * interrupts are on, never inside a spinlock, so what the interpreter
 * waits on afterwards is at most a semaphore a stopped task held, which
 * knl_acpi_os_alone takes as free. The stopped processors are counted
 * (knl_stop_others); one that does not take the stop is stopped by an
 * NMI, wherever it is, and one that does not stop even then is recorded.
 */
LOCAL void alone( void )
{
	disint();
	(void)knl_stop_others();
	knl_acpi_os_alone = TRUE;
}

#if USE_SHUTDOWN
EXPORT void knl_shutdown_hw( void )
{
	alone();
	DLOG(SYS, (UB*)"\n<< TessronOS: system off >>\n");
	(void)knl_acpica_poweroff();
	(void)knl_acpi_poweroff();
	tm_putstring((UB*)"TessronOS: the machine did not turn off (S5 refused or no \\_S5)\n");
	while (1) {
		Asm("hlt");
	}
}
#endif /* USE_SHUTDOWN */

EXPORT ER knl_restart_hw( W mode )
{
	switch ( mode ) {
	case -1:	/* reset and re-start */
		alone();
		(void)knl_acpica_reset();
		(void)knl_acpi_reset();
		while (1) {
			Asm("hlt");
		}
	default:
		return E_NOSPT;
	}
}

#endif /* X64 */
