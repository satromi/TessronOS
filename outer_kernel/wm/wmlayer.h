/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wmlayer.h
 *	Inside the kernel: what the parts of the window layer -- the
 *	message line, the pointer, the look, the tray, the menus, the
 *	panels, the sounds and the compositor -- give one another, beside
 *	the calls of ts/wm.h, ts/look.h, ts/tray.h and ts/mn.h. The files
 *	that define these read this header too, so that a declaration that
 *	differs from its definition does not compile.
 */

#ifndef __WMLAYER_H__
#define __WMLAYER_H__

#include <ts/dp.h>
#include "wm_ext.h"

/* look.c: the table of the look's numbers, which knows nothing of windows */
IMPORT INT  knl_look_init( void );
IMPORT ER   knl_look_scheme( UINT n );

/* msgline.c: the message line */
IMPORT INT  knl_msg_top( void );
IMPORT BOOL knl_msg_band( T_DPRECT *r );
IMPORT void knl_msg_lay( UB *back, UINT pitch, CONST T_DPRECT *box );
IMPORT void knl_msg_press( INT x, INT y );
IMPORT void knl_msg_tick( void );
IMPORT BOOL knl_msg_mode_key( UINT key, UINT mods );
IMPORT void knl_msg_restyle( void );
IMPORT void knl_msg_ses_switched( ID before, ID after );
IMPORT void knl_msg_ses_gone( ID sid );
IMPORT void knl_msg_screen_changed( void );
IMPORT void knl_msg_note( CONST char *utf8 );

/* pointer.c: the pointer, kept in the back buffer with what it covers */
IMPORT void knl_pt_scale( UINT scale );
IMPORT BOOL knl_pt_want( T_DPRECT *r );
IMPORT BOOL knl_pt_on( T_DPRECT *r );
IMPORT BOOL knl_pt_fresh( CONST T_DPRECT *want );
IMPORT void knl_pt_lift( UB *back, UINT pitch, INT sw, INT sh );
IMPORT void knl_pt_lay( UB *back, UINT pitch, INT sw, INT sh, CONST T_DPRECT *at );
IMPORT void knl_pt_forget( void );
IMPORT void knl_pt_under( UW *dst, INT pitch, CONST T_DPRECT *at );
IMPORT BOOL knl_pt_under_px( INT X, INT Y, UW *c );
IMPORT void knl_pt_hold( BOOL on );

/* beep.c: a volume key taken before any window */
IMPORT INT  knl_wm_volume_key( UINT code );

/* uconf.c: what the system object asks of the look and the sounds, given to the object layer */
IMPORT void knl_uconf_regist( void );

/* tray.c */
IMPORT void knl_tray_levels( INT n );

/* mn.c: whose a menu a process made is */
IMPORT ID   knl_mn_owner( ID mid );
IMPORT void knl_mn_set_owner( ID mid, ID pid );
IMPORT void knl_mn_reap( BOOL (*gone)( ID pid ) );

#if USE_UITEST
/* part.c: a panel being drawn now */
IMPORT volatile UW	knl_pn_drawing;
#endif

/* wm_comp.c: the compositor woken for the pointer */
IMPORT void knl_wm_pointer_hint( void );

/* fquit.c: whether 強制終了's window takes every event, the desktop reading none */
IMPORT BOOL knl_fq_grabbing( void );

/* wm_screen.c: the screen's size, scale or outputs change (T_DISPHOOK of the screen driver) */
IMPORT void knl_wm_screen_changing( void );
IMPORT void knl_wm_screen_kept( void );
IMPORT void knl_wm_screen_changed( void );

#endif /* __WMLAYER_H__ */
