/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wmobj.h
 *	Between the window layer and the window manager of the object
 *	layer (design 18.13): what the windows and panels tell it, and
 *	what it asks of them
 */

#ifndef __WMOBJ_H__
#define __WMOBJ_H__

#include <ts/wm.h>
#include <ts/part.h>
#include "wm_ext.h"

/*
 * Window numbers: there is no bound on how many windows are open at
 * once; a window's number is its place in a table that grows (wm.c), and
 * goes into its handle in 28 bits (wmobj.c).
 */
#define WM_WIN_LAST	0x0FFFFFFF

/* wm.c */
IMPORT ER   knl_wm_title( INT wid, char *buf, INT max );
/* The highest window number there is room for now: the windows are 1 to this */
IMPORT INT  knl_wm_nwin( void );
IMPORT BOOL knl_wmobj_shown_any( CONST TS_UUID *obj );	/* a window has obj open, whoever's session it is in */
/* Something is being carried, its outlines on the screen (wm_set_drag) */
IMPORT BOOL knl_wm_carrying( void );

/* part.c: a panel's parts, copied out */
IMPORT INT  knl_pn_count( INT pid, BOOL *p_menu );
/*
 * A key worked on panel pid as the person's key is (wm_panel_event), in
 * the input mode imode it was typed in rather than the mode now: a key
 * of a program's panel worked once the program has read up to it
 */
IMPORT ER   knl_pn_key_in( INT pid, CONST T_WMEV *ev, UINT imode, UINT *p_answer );
IMPORT ER   knl_pn_part( INT pid, INT i, T_WMPART *out );
/* A part's key (T_WMIDENT with no definition), n bytes of key; none: n 0. E_PAR a menu's row or no such part */
IMPORT ER   knl_pn_set_key( INT pid, INT i, CONST UB *key, INT n );
IMPORT INT  knl_pn_add( INT pid, CONST T_WMPART *pt );
IMPORT ER   knl_pn_del( INT pid, INT i );
IMPORT ER   knl_pn_set_rect( INT pid, INT i, CONST T_DPRECT *r );
/* A panel of tags' sheet moved within the panel, and a panel made another size where it stands */
IMPORT ER   knl_pn_set_inner( INT pid, INT i, CONST T_DPRECT *r );
IMPORT ER   knl_pn_set_size( INT pid, INT w, INT h );

/*
 * wmobj.c. Each is called with no lock of the window layer held: a
 * window that opens or closes, a panel that opens or closes, something
 * that happened in a window or to one part of a panel.
 */
IMPORT void knl_wmobj_open( INT wid );
IMPORT void knl_wmobj_close( INT wid );
IMPORT void knl_wmobj_gsurf_shown( INT wid, INT idx, UW serial );	/* OB_E_CHANGE on OB_WR_GSURF */
/* A panel whose tags' sheet the program draws in (P_VIEW) was drawn: the window told OB_E_REDRAW */
IMPORT void knl_wmobj_view_drawn( INT wid );
IMPORT void knl_wmobj_event( CONST T_WMEV *ev );
IMPORT BOOL knl_wmobj_quiet( void );		/* the programs told nothing now (wm_obj_quiet) */
/* The content object window wid says (OB_WR_CONTENT) in *c: FALSE none, or no such window */
IMPORT BOOL knl_wmobj_content_of( INT wid, T_OBWCONT *c );
/* The process that made window wid, 0 the system's or none (wmfunc.c) */
IMPORT ID   knl_wmobj_maker_of( INT wid );
/*
 * A window was given the keys (wm_focus): when a question of its
 * program's (a pop-up of the same process) is up without them, the
 * question takes them, and gives them back to this window when it goes
 */
IMPORT void knl_wmobj_focused( INT wid );
/*
 * Part i of panel pid was given the keys (pn_focus, under the panels'
 * lock): told to the screen as OB_E_FOCUS, as a window given them is
 */
IMPORT void knl_wmobj_part_focus( INT pid, INT i );
/*
 * A key from the keyboard as it came, before it is addressed to the
 * window with the keys: told to every window that never has the keys
 * (WM_ATTR_NOFOCUS) the input could reach (wm_key_heard), to a request
 * with OB_N_KEYSEEN
 */
IMPORT void knl_wmobj_key_seen( CONST T_WMEV *ev );
/*
 * A button or a key pressed, as the desktop reads it, wherever it goes:
 * OB_E_PRESSED told to every window that asked for it and the input
 * could reach (wm_key_heard), a key's without its key
 */
IMPORT void knl_wmobj_press_seen( CONST T_WMEV *ev );
/*
 * wm_key_heard (wm.c): whether window wid may be told of a press as it
 * is made -- shown, of the active session or the system's, of the
 * screens of the login and the lock while their gate is on, and with
 * secret of the program whose window has the keys alone. knl_pn_secret_at
 * (part.c): whether the letters typed on window wid go into a box whose
 * letters are hidden (WM_PT_SECRET).
 */
IMPORT BOOL wm_key_heard( INT wid, BOOL secret );
IMPORT BOOL knl_pn_secret_at( INT wid );
/* A panel opened, made an object with its parts: E_NOMEM when their UUIDs could not be kept */
IMPORT ER   knl_wmobj_panel( INT pid );
IMPORT void knl_wmobj_panel_close( INT pid );
IMPORT void knl_wmobj_part( INT pid, INT i, UINT event, CONST T_WMEV *ev );
/* Whether a program hears a tag of part i of panel pid pulled out (OB_E_PULL) */
IMPORT BOOL knl_wmobj_pulls( INT pid, INT i );
/* A panel of tags: the tags that can be seen (OB_WR_TAGS), at most max; 0 for a part of another kind */
IMPORT INT  knl_pn_tags( INT pid, INT i, T_OBTAG *out, INT max );

/*
 * The candidates of a conversion in window wid listed in a window of the
 * system's own (pop, 0 for a new one) under the composition's box: the
 * list's window, 0 for no names, or an error; how many names it shows
 * and its bar's place (wmobj.c)
 */
IMPORT INT  knl_wm_cand_show( INT wid, INT pop, CONST T_OBWCAND *c, INT *p_n, T_WMBAR *p_bar );

/* The process that made a window: 0 for one of the system's own */
IMPORT ID   knl_wmobj_maker( INT wid );

/*
 * A part about to be drawn, in the box r of the drawing environment
 * gid: TRUE when it has looks of its own and they were drawn, so the
 * standard drawing is left out. 'on' is whether it is pressed or set.
 */
IMPORT BOOL knl_wmobj_part_look( INT pid, INT i, INT gid, CONST T_DPRECT *r, BOOL on );

#endif /* __WMOBJ_H__ */
