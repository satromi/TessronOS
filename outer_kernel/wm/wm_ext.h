/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wm_ext.h
 *	What the window layer gives the desktop, beside the calls of
 *	ts/wm.h and ts/fquit.h. wmlayer.h and wmobj.h, which are between
 *	the parts of the window layer, read it, so each is declared once.
 */

#ifndef __WM_EXT_H__
#define __WM_EXT_H__

#include <tk/typedef.h>

/* wm_comp.c: the compositor's task */
IMPORT ID   knl_wm_compositor( void );

/* wmobj.c: a window moved or made another size: its program told. Called with no lock of the window layer held */
IMPORT void knl_wmobj_moved( INT wid, BOOL resized );

#if USE_UITEST
/* part.c: the panels drawn whole; wm_comp.c: the builds that read the windows while one was drawn */
IMPORT volatile UW	knl_pn_draws, knl_wm_torn;
#endif

#endif /* __WM_EXT_H__ */
