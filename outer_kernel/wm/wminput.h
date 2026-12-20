/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wminput.h
 *	The input's task and the desktop's queue, inside the window layer
 *	(wminput.c, design 10.11.2).
 */

#ifndef _TS_WMINPUT_H_
#define _TS_WMINPUT_H_

#include <ts/wm.h>

/*
 * One input read from the devices (ts_hid_read) and addressed: the
 * system's keys taken, the place measured from its window's work area,
 * the panels' lists, the input modes, the parts, the menus and the
 * programs' notices worked (knl_wmobj_event). E_TMOUT when nothing came
 * in tmout, or when a menu's row or a caret was due. Only the input's
 * task calls it (wm.c).
 */
IMPORT ER   knl_wm_take_input( T_WMEV *ev, TMO tmout );
IMPORT BOOL knl_wm_ready( void );		/* wm.c: the window layer is up */

IMPORT ID   knl_wm_input_task( void );		/* wminput.c: the input's task, 0 before it starts */
IMPORT void knl_wm_input_hold( BOOL on );	/* the tests that read the devices themselves */
IMPORT void knl_wm_input_waiting( BOOL on );
IMPORT BOOL knl_wm_pane_key( CONST T_WMEV *ev );	/* Ctrl+Tab taken: the keys moved to the next window of the group */
IMPORT BOOL knl_pn_tab_enter( INT wid, INT d );		/* part.c: a panel on wid given its first (d 1) or last part */	/* the input's task waits for the devices (its watch) */

#endif /* _TS_WMINPUT_H_ */
