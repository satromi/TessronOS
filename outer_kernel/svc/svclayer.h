/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svclayer.h
 *	The outer kernel's calls of a process (drawing dp_, windows wm_):
 *	what they give the window layer as it starts, and take from the
 *	applications inside the kernel
 */

#ifndef __SVCLAYER_H__
#define __SVCLAYER_H__

#include <ts/dp.h>
#include <ts/uuid.h>
#include <ts/tad.h>
#include <ts/tadview.h>

/* The tables of the two classes given to the gateway (knl_svc_regist): once, as the windows start */
IMPORT void knl_svc_dp_regist( void );
IMPORT void knl_svc_wm_regist( void );

/* For T_OBWIN (obj/obj.h) */
IMPORT void knl_dp_prc_end( ID pid );
IMPORT BOOL knl_svc_wm_granted( CONST TS_UUID *uuid );

/*
 * The drawing of a figure (tv_fig_draw), which draws the documents inside
 * it with the application that shows documents: given once by the
 * applications as they start. Until then dp_draw_tad is E_NOSPT.
 */
typedef ER (*FP_FIGDRAW)( INT gid, CONST T_TVFIG *f, CONST T_DPRECT *r, INT scroll_x, INT scroll_y,
			  CONST T_TAD *src, UW paper );
IMPORT void knl_svc_figdraw_regist( FP_FIGDRAW fn );

#endif /* __SVCLAYER_H__ */
