/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	vtd.h
 *	The IOMMU of a PC (vtd.c)
 */

#ifndef __VTD_H__
#define __VTD_H__

/* What the IOMMU stopped, on the console */
IMPORT void knl_vtd_faults( CONST char *why );

/* The IOMMUs found and set as decided, and again after a sleep of the machine */
IMPORT void	knl_vtd_init( BOOL keep );
IMPORT void	knl_vtd_again( void );

#endif /* __VTD_H__ */
