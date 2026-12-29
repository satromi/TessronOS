/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devinit.c (rpi4)
 *	The drivers of the board, in the places kernel/sysinit/startup.c has for them
 *	(Raspberry Pi 4, Raspberry Pi 400, Compute Module 4).
 */

#include <sys/machine.h>

#ifdef RPI4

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
#include <ts/board.h>
#include <ts/cpuclk.h>
#include "kernel.h"
#include "sysdepend.h"
#include "startup.h"
#include "sysdepend/rpi/rpi_dev.h"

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
	 * picked: the Raspberry Pi 4 Model B, the Raspberry Pi 400 or the
	 * Compute Module 4 (include/ts/board.h).
	 */
	if ( knl_fw_get(TAG_GET_BOARD_REVISION, &rev) >= E_OK ) {
		knl_board_set_rev(rev);
	}
	tm_printf((UB *)"TessronOS: board %s (revision %06x, device tree \"%s\")\n",
		  knl_board.name, rev, knl_dtb_model);
	knl_cpu_start();	/* the firmware starts the processors below their rated clock: up to the default limit */

	knl_gpio_init();	/* the SoC's pins, the activity LED (design 7) */
	gpio_led_blink(2, 150);	/* the kernel is running: two blinks, before anything can be seen */
	STEP("serial");
	knl_ser_init();		/* the serial ports (design 10.5) */
	STEP("sd");
	knl_sd_init();		/* EMMC2: the card slot, or the CM4's eMMC (design 10.6) */
	/* the screen the firmware gives (design 16.5.1): three blinks found, six none */
	STEP("display");
	gpio_led_blink(( knl_disp_init() > 0 ) ? 3 : 6, 150);
}

/* And after the windows */
LOCAL void devices( void )
{
	STEP("hid");
	knl_hid_init();		/* keyboard and pointer (design 10.4) */
	STEP("sound");
	knl_snd_init();		/* the sound device: USB audio (design 10.15) */
	knl_cam_init();	/* the camera device (design 10.16) */
	STEP("pcie");
	knl_pcie_rc_init();	/* the lane to the VL805, or to the CM4 carrier's slot (design 10.7) */
	STEP("usb");
	knl_usb_init();		/* the USB sockets, behind the PCIe (design 10.14) */
	STEP("touch screen");
	knl_tpanel_init();	/* a GT911 on the header's pins (design 6.4.2) */
	STEP("ethernet");
	knl_genet_init();	/* the RJ45 socket: GENET and its PHY */
	STEP("netdev");
	knl_netdev_init();	/* and the same card as the device "neta" */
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
	.tests		= knl_objtest_start,	/* the checks of the pins, the LED, the clocks, later (objtest.c) */
	.boot_vol	= { "sda0", "sda1" },	/* the first FAT partition of the card is the one or the other */
	.cpu_conf	= TRUE,
	.off_wifi	= TRUE,
};

#endif /* RPI4 */
