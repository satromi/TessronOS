/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pwrbtn.c
 *	The power button of the Raspberry Pi 5, Pi 500 and CM5's carrier
 *	(docs/design/03-platform.md 3.5.1)
 *
 *	The board's device tree gives the button as a gpio-keys node,
 *	/pwr_button/pwr: its gpios a pin of the BCM2712's gio block
 *	(/soc@107c000000/gpio@7d508500, brcm,brcmstb-gpio), pin 20 of the
 *	first bank, low while pressed (GPIO_ACTIVE_LOW), the key KEY_POWER.
 *	The pin is read from the tree each start rather than fixed here, and
 *	a board whose tree has no such node, or gives another block, is left
 *	alone. Holding the button down long turns the machine off in the
 *	power management chip itself; this sees only the short press.
 *
 *	A press asks the desktop what to do, as the power button of the x64
 *	does (acpi_os.c): "ASK" written to the system object's power record,
 *	"OFF" when there is nobody to ask. The machine has no sleep, so
 *	there is no policy to look at first.
 *
 *	The pin is polled every PB_TICK_MS by a task of its own. The gio's
 *	interrupt reaches the processor only through a second-level
 *	controller (brcm,bcm7271-l2-intc at 0x107d508400, SPI 244) that the
 *	kernel does not drive, and its edge and mask registers are those of
 *	the whole bank, whose other pins the Wi-Fi's and Bluetooth's power
 *	use and write without a lock of theirs: reading the data register
 *	alone touches nothing of theirs. The tick is the tree's own
 *	debounce-interval (50ms), and a press is taken when the pin is seen
 *	low twice running, so a bounce shorter than a tick is not one.
 *	The press that turned the machine on is not taken: the button is
 *	armed only after the pin has been seen released for PB_ARM_MS, and
 *	after each press only once it is released again.
 */

#include <sys/machine.h>
#include <ts/dlog.h>

#ifdef RPI5

#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include "sysdepend.h"

IMPORT ER	knl_obsys_write( INT recno, CONST UB *buf, SZ size );	/* obsys.c */

#define PB_KEY_PATH	"/pwr_button/pwr"
#define PB_KEYS_PATH	"/pwr_button"
#define PB_GIO_PATH	"/soc@107c000000/gpio@7d508500"
#define PB_SOC_PATH	"/soc@107c000000"
#define PB_DATA		0x04		/* the first bank's data register */
#define PB_IODIR	0x08		/* 1: an input */

#define PB_TICK_MS	50		/* the tree's debounce-interval */
#define PB_ARM_MS	1000		/* released this long before the first press is taken */
#define PB_PRI		10
#define PB_STKSZ	4096

LOCAL struct {
	UBINT	gio;			/* the gio's registers */
	UW	bit;			/* the pin's bit in the first bank */
	BOOL	low_on;			/* pressed while low */
} pb;

LOCAL UW pb_be32( CONST UB *p )
{
	return ( (UW)p[0] << 24 ) | ( (UW)p[1] << 16 ) | ( (UW)p[2] << 8 ) | (UW)p[3];
}

/* Whether the button is held down now */
LOCAL BOOL pb_down( void )
{
	BOOL	high = (BOOL)( ( in_w(pb.gio + PB_DATA) & pb.bit ) != 0 );

	return pb.low_on ? !high : high;
}

/* A press: the desktop asks the person on the screen; without it, the machine turns off */
LOCAL void pb_pressed( void )
{
	ER	er;

	DLOG(SYS, (UB *)"pwrbtn: the power button: the desktop asks what to do\n");
	er = knl_obsys_write(OB_SYS_POWER, (CONST UB *)"ASK", 3);
	if ( er < E_OK ) {
		DLOG(SYS, (UB *)"pwrbtn: the power button: nobody to ask (%d): the session ends and the machine turns off\n",
		     (INT)er);
		er = knl_obsys_write(OB_SYS_POWER, (CONST UB *)"OFF", 3);
	}
	if ( er < E_OK ) {
		DLOG(SYS, (UB *)"pwrbtn: no desktop to end the session (%d)\n", (INT)er);
	}
}

LOCAL void pb_task( INT stacd, void *exinf )
{
	INT	up_ms = 0, lows = 0;
	BOOL	armed = FALSE, held = FALSE;

	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		tk_dly_tsk(PB_TICK_MS);
		if ( !pb_down() ) {
			lows = 0;
			if ( held ) {
				held = FALSE;
				DLOG(SYS, (UB *)"pwrbtn: released\n");
			}
			if ( !armed && ( up_ms += PB_TICK_MS ) >= PB_ARM_MS ) {
				armed = TRUE;
				DLOG(SYS, (UB *)"pwrbtn: armed\n");
			}
			continue;
		}
		up_ms = 0;
		if ( held || ++lows < 2 ) {
			continue;		/* still the same press, or not yet twice */
		}
		held = TRUE;
		if ( !armed ) {
			DLOG(SYS, (UB *)"pwrbtn: held down from the start: not taken\n");
			continue;
		}
		pb_pressed();
	}
}

/* The button's pin from the device tree, and its task started; E_NOEXS on a board without one */
EXPORT ER knl_pwrbtn_init( void )
{
	CONST UB	*v;
	INT		len;
	UW		pin;
	UD		child, parent, size;
	T_CTSK		ctsk;
	ID		tskid;

	if ( !knl_dtb_okay(PB_KEYS_PATH) || ( v = knl_dtb_prop(PB_KEY_PATH, "gpios", &len) ) == NULL || len < 12 ) {
		DLOG(SYS, (UB *)"pwrbtn: no %s in the device tree\n", PB_KEY_PATH);
		return E_NOEXS;
	}
	pin = pb_be32(v + 4);
	if ( pb_be32(v) != knl_dtb_u32(PB_GIO_PATH, "phandle", 0) || pin >= 32 ) {
		DLOG(SYS, (UB *)"pwrbtn: the button is not a pin of the first bank of %s\n", PB_GIO_PATH);
		return E_NOEXS;
	}
	pb.low_on = (BOOL)( ( pb_be32(v + 8) & 1 ) != 0 );
	pb.bit = 1U << pin;

	v = knl_dtb_prop(PB_GIO_PATH, "reg", &len);
	if ( v == NULL || len < 8 || knl_dtb_ranges(PB_SOC_PATH, "ranges", 0, &child, &parent, &size) < E_OK
	  || pb_be32(v) < child || pb_be32(v) - child >= size ) {
		DLOG(SYS, (UB *)"pwrbtn: no address for %s\n", PB_GIO_PATH);
		return E_NOEXS;
	}
	pb.gio = DEV_BASE(parent + ( pb_be32(v) - child ));
	if ( ( in_w(pb.gio + PB_IODIR) & pb.bit ) == 0 ) {
		DLOG(SYS, (UB *)"pwrbtn: GPIO %d is an output: left alone\n", (INT)pin);
		return E_NOEXS;
	}
	DLOG(SYS, (UB *)"pwrbtn: GPIO %d of the gio, pressed while %s, now %s\n", (INT)pin,
	     pb.low_on ? "low" : "high", pb_down() ? "down" : "up");

	knl_memset(&ctsk, 0, sizeof(ctsk));
	ctsk.exinf = NULL;
	ctsk.tskatr = TA_HLNG | TA_RNG0;
	ctsk.task = (FP)pb_task;
	ctsk.itskpri = PB_PRI;
	ctsk.stksz = PB_STKSZ;
	tskid = tk_cre_tsk(&ctsk);
	if ( tskid < E_OK ) {
		return tskid;
	}
	return tk_sta_tsk(tskid, 0);
}

#endif /* RPI5 */
