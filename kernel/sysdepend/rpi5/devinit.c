/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devinit.c (rpi5)
 *	The drivers of the board, in the places kernel/sysinit/startup.c has for them.
 */

#include <sys/machine.h>
#include <ts/dlog.h>

#ifdef RPI5

/* config.h before anything that defines the types (tk/typedef.h): UW is 32 bits */
#include "kernel.h"
#include <sys/sysdef.h>
#include <tm/tmonitor.h>
#include <tk/device.h>
#include <ts/gpio.h>
#include <ts/net.h>
#include <ts/usb.h>
#include <ts/disp.h>
#include <ts/hid.h>
#include <ts/snd.h>
#include <ts/cam.h>
#include <ts/ser.h>
#include <ts/gpu.h>
#include <ts/board.h>
#include <ts/hevc.h>
#include <ts/cpuclk.h>
#include "kernel.h"
#include "sysdepend.h"
#include "startup.h"
#include "sysdepend/rpi/rpi_dev.h"
#include "../../../device/bt/bt_ext.h"

/*
 * Each step of the start-up is named on the console before it runs, so
 * that a board that stops shows where (CNF_BOOT_TRACE).
 */
#if CNF_BOOT_TRACE
LOCAL void tell( CONST char *name )
{
	tm_printf((UB *)"TessronOS: > %s\n", name);
}
#define STEP(s)		tell(s)
#else
#define STEP(s)
#endif

/* Before the kernel starts (no kernel objects available yet) */
EXPORT ER knl_init_device( void )
{
	return E_OK;
}

/* The drivers up to the screen */
LOCAL void to_screen( void )
{
	UW	rev = 0;

	/*
	 * The board as its revision says, whichever device tree config.txt
	 * picked: the Raspberry Pi 5 or the Compute Module 5, with or
	 * without its eMMC (include/ts/board.h).
	 */
	if ( knl_fw_get(TAG_GET_BOARD_REVISION, &rev) >= E_OK ) {
		knl_board_set_rev(rev);
	}
	tm_printf((UB *)"TessronOS: board %s (revision %06x, device tree \"%s\")\n",
		  knl_board.name, rev, knl_dtb_model);
	knl_cpu_start();	/* the firmware starts the processors below their rated clock: up to the default limit */

	knl_gpio_init();	/* always-on GPIO, activity LED (design 7) */
	gpio_led_blink(2, 150);	/* the kernel is running: two blinks, before anything can be seen */
	STEP("pcie");
	knl_pcie_rc_init();	/* the x4 link the RP1 hangs on (design 4.7) */
	STEP("rp1 gpio");
	knl_rp1_gpio_init();	/* the 40 pin header, behind the RP1 */
	STEP("fan");
	(void)knl_fan_init();	/* the fan by the processor's temperature (fan.c) */
#if CNF_RP1_CONSOLE
	knl_board.console_rp1 = TRUE;
#endif
	/*
	 * Move the console to the header pins, when built so or when the
	 * command line asks (the Compute Module 5 as the card image sets it
	 * up: its carrier has no debug connector). The debug UART keeps
	 * everything printed up to here, and keeps the rest too when the
	 * RP1 window is not mapped.
	 */
	if ( knl_board.console_rp1 ) {
		DLOG(KNL, (UB *)"TessronOS: console to RP1 UART0 (header pins 8 and 10)\n");
		if ( rp1_uart_console(CNF_RP1_CONSOLE_BAUD) < E_OK ) {
			knl_board.console_rp1 = FALSE;
			DLOG(KNL, (UB *)"TessronOS: RP1 UART0 not there; the console stays here\n");
		}
	}
	STEP("serial");
	knl_ser_init();		/* the serial ports (design 10.5) */
	STEP("sd");
	knl_sd_init();	/* SD host controller (design 10.6) */
	/* the screen the firmware gives (design 16.5.1): three blinks found, six none */
	STEP("display");
	gpio_led_blink(( knl_disp_init() > 0 ) ? 3 : 6, 150);
}

/* And after the windows */
LOCAL void devices( void )
{
	STEP("hid");
	knl_hid_init();	/* keyboard and pointer (design 10.4) */
	STEP("sound");
	knl_snd_init();	/* the sound device (design 10.15) */
	knl_cam_init();	/* the camera device (design 10.16) */
	STEP("usb");
	knl_usb_init();	/* the USB sockets, behind the RP1 (design 10.14) */
	/* the board's own Bluetooth: its pins and power before the Wi-Fi's, which share their registers (bt_uart.c) */
	STEP("bluetooth");
	knl_btu_init();
	STEP("ethernet");
	knl_eth_rp1_init();	/* the RJ45 socket, behind the RP1 (design 10.4) */
	STEP("netdev");
	knl_netdev_init();	/* and the same card as the device "neta" */
}

LOCAL void before_proc( void )
{
	STEP("gpu");
	knl_v3d_init();		/* the V3D, only when built with V3D=1, 2 or 3 (13-gpu.md) */
}

LOCAL void after_obj( void )
{
	STEP("power button");
	(void)knl_pwrbtn_init();	/* a press asks the desktop through the system object (pwrbtn.c) */
	STEP("hevc");
	(void)knl_hevc_init();	/* the HEVC decoder as the device object (design 6.7) */
}

LOCAL void tests( void )
{
	knl_objtest_start();	/* the checks of the pins, the LED, the clocks, later (objtest.c) */
	knl_sndtest_start();	/* the checks of the sound's outputs, later, with SNDTEST=1 (sndtest.c) */
	knl_hevctest_start();	/* the check of the HEVC decoder, later, with HEVCTEST=1 (hevctest.c) */
}

EXPORT CONST T_STARTUP	knl_startup = {
#if CNF_BOOT_TRACE
	.tell		= tell,
	.name		= {
		[SU_DRAW]	= "drawing",
		[SU_WINDOW]	= "windows",
		[SU_NET]	= "network",
		[SU_FS]		= "file system",
		[SU_RNG]	= "rng",
		[SU_PROC]	= "process",
		[SU_OBJ]	= "objects",
		[SU_WINOBJ]	= "window objects",
		[SU_MOUNT]	= "init",
	},
#endif
	.to_screen	= to_screen,
	.devices	= devices,
	.before_proc	= before_proc,
	.after_obj	= after_obj,
	.tests		= tests,
	.boot_vol	= { "sda0", "sda1" },	/* the first FAT partition of the card is the one or the other */
	.cpu_conf	= TRUE,
	.off_wifi	= TRUE,
	.off_last	= knl_sd_finish,	/* a card at 1.8V powered off, so that the firmware finds it at 3.3V */
};

#endif /* RPI5 */
