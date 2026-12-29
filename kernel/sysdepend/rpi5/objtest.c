/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	objtest.c (Raspberry Pi 5)
 *	What the checks on the board (kernel/sysdepend/rpi/objtest.c) need to
 *	know of the Raspberry Pi 5 and the Compute Module 5
 */

#include <sys/machine.h>

#ifdef RPI5

#include "kernel.h"
#include "sysdepend/rpi/objtest.h"

/* gpio-aon0, gpio-aon1, gpio-rp1-0, gpio-rp1-1 and gpio-rp1-2 */
LOCAL CONST INT	bank_pins[] = { 17, 6, 28, 6, 20 };

EXPORT CONST T_OBJTEST_BOARD	knl_objtest_board = {
	.pins		= bank_pins,
	.nbanks		= 5,
	.pull_bank	= 2,
	.led		= { 0, "9 ", "9 out 0", "9 out 1", "blinked three times through gpio-aon0" },
	.own		= { { 0, "5 out 1 -\n" }, { 3, "32 out 0 -\n" } },
	.own_told	= "always-on pin 5 %d, PHY reset %d",
	.rng200		= FALSE,
	.first		= NULL,
	.after_usb	= NULL,
};

#endif /* RPI5 */
