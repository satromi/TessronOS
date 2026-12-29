/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	gpio_ext.h
 *	The pins of the BCM2711 (gpio_bcm2711.c), besides ts/gpio.h
 */

#ifndef __GPIO_EXT_H__
#define __GPIO_EXT_H__

/* What a pin is used for */
IMPORT void knl_gpio_func( UINT pin, UW fsel );

#endif /* __GPIO_EXT_H__ */
