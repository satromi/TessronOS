/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ahci.h
 *	The SATA disks of a PC (ahci.c)
 */

#ifndef __DEVICE_AHCI_H__
#define __DEVICE_AHCI_H__

/* The controllers looked for: how many disks */
IMPORT INT	knl_ahci_init( void );

#endif /* __DEVICE_AHCI_H__ */
