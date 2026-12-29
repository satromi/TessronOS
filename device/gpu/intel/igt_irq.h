/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	igt_irq.h
 *	The interrupt of the graphics device, shared with the display
 *	(igt.c)
 */

#ifndef _DEVICE_GPU_INTEL_IGT_IRQ_H_
#define _DEVICE_GPU_INTEL_IGT_IRQ_H_

/* fn is called in the handler with the master interrupt register, for the display's part */
IMPORT void	knl_igt_irq_display( void (*fn)( UW master ) );

#endif /* _DEVICE_GPU_INTEL_IGT_IRQ_H_ */
