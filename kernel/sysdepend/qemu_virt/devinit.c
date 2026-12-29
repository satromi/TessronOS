/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devinit.c (qemu_virt)
 *	The drivers of the machine, in the places kernel/sysinit/startup.c
 *	has for them.
 */

#include <sys/machine.h>

#ifdef QEMU_VIRT

#include <sys/sysdef.h>
#include <tm/tmonitor.h>
#include <tk/device.h>
#include <ts/net.h>
#include <ts/pcie.h>
#include <ts/usb.h>
#include <ts/disp.h>
#include <ts/hid.h>
#include <ts/snd.h>
#include <ts/cam.h>
#include <ts/ser.h>
#include "kernel.h"
#include "sysdepend.h"
#include "startup.h"

/* Before the kernel starts (no kernel objects available yet) */
EXPORT ER knl_init_device( void )
{
	return E_OK;
}

/* The drivers up to the screen */
LOCAL void to_screen( void )
{
	knl_pcie_init();	/* the PCI Express bus (design 10.4) */
	knl_ser_init();		/* the serial ports (design 10.5) */
	knl_vblk_init();	/* virtio-blk (design 10.4) */
	knl_sd_init();		/* an SD slot, when the machine has one (design 10.6) */
	knl_vnet_init();	/* virtio-net (design 10.4) */
	knl_netdev_init();	/* and the same card as the device "neta" */
	knl_disp_init();	/* the screen (design 16.5) */
}

/* And after the windows */
LOCAL void devices( void )
{
	knl_hid_init();	/* keyboard and pointer (design 10.4) */
	knl_snd_init();	/* the sound device (design 10.15) */
	knl_cam_init();	/* the camera device (design 10.16) */
	knl_usb_init();	/* and the USB devices behind them (design 10.14) */
}

EXPORT CONST T_STARTUP	knl_startup = {
	.to_screen	= to_screen,
	.devices	= devices,
	.boot_vol	= { "vblka1" },
};

#endif /* QEMU_VIRT */
