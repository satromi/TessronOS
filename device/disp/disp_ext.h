/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	disp_ext.h
 *	What the screen drivers give the layers above, besides ts/disp.h,
 *	and what the layers above give them
 */

#ifndef __DISP_EXT_H__
#define __DISP_EXT_H__

/* disp_gop.c, a PC's: its name, the sizes it offers, and how a size of another shape is laid on the panel */
IMPORT CONST char *knl_disp_hw_driver( void );
IMPORT INT  knl_disp_hw_modes( UH (*m)[2], INT max );
IMPORT INT  knl_disp_hw_fit( INT fit, BOOL now );

/*
 * disp.c: whoever keeps the size of the screen, told of a change of its
 * size, its scale or its outputs, in the task that changes it and without
 * the driver's lock. changing before the back buffer is replaced, after
 * which nothing is to build the screen in it; then changed once the new
 * one is there, or kept when the change could not be made. Every entry
 * is there. Registered once, by the window layer as it starts; a change
 * before that is told to no one.
 */
typedef struct {
	void	(*changing)( void );
	void	(*kept)( void );
	void	(*changed)( void );
} T_DISPHOOK;

IMPORT void	knl_disp_hook( CONST T_DISPHOOK *h );

#endif /* __DISP_EXT_H__ */
