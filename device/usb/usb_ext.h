/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	usb_ext.h
 *	What the USB drivers give the layers above, besides ts/usb.h and
 *	ts/hid.h, and what the layers above give them
 */

#ifndef __USB_EXT_H__
#define __USB_EXT_H__

#include <ts/svc.h>
#include <ts/hid.h>

/*
 * usbman.c: the manager's lock, a mutex that passes its waiters'
 * priority on to its holder (TA_INHERIT)
 */
IMPORT void knl_usb_lock( void );
IMPORT void knl_usb_unlock( void );

/* hid.c: the name of an input device that is not on USB (i8042, HID over I2C, a touch controller) */
IMPORT BOOL knl_hid_ext_name( UINT id, UB *name, INT max );

/*
 * hid.c: an input device that is not on USB: made from its report
 * descriptor (_dg: a pen or a touch screen), taken away, its reports;
 * the longest an event waited for its reader since last asked, ms
 */
IMPORT INT	knl_hid_ext_attach( BOOL kbd, CONST UB *rd, INT rdlen, CONST UB *name );
IMPORT INT	knl_hid_ext_attach_dg( CONST UB *rd, INT rdlen, CONST UB *name, UB *mode, INT *p_mlen, INT *p_mrid );
IMPORT void	knl_hid_ext_detach( INT hd );
IMPORT void	knl_hid_ext_report( INT hd, CONST UB *r, INT len );
IMPORT UW	knl_hid_read_late( void );

/*
 * hid.c: a touch controller that tells its contacts itself: each
 * contact, then the end of a frame
 */
IMPORT INT	knl_hid_mt_attach( CONST UB *name, INT xmax, INT ymax );
IMPORT ER	knl_hid_mt_size( INT hd, INT diag10 );
IMPORT void	knl_hid_mt_contact( INT hd, INT id, INT x, INT y );
IMPORT void	knl_hid_mt_sync( INT hd );

/*
 * hid.c: what the window layer does for the input layer, registered once
 * as it starts, before the devices are read (knl_hid_hook). Every entry
 * is there. All are called from the tasks that read the devices or the
 * events, never from an interrupt handler; event and grabbing under the
 * ring's lock, so they take no lock that is held while the input is
 * waited for. Until it is registered no event is taken, no touch presses
 * at once, and the keys are what the keyboard says.
 *
 *	moved		the pointer moved: laid where it now is
 *	event		shown every event before the ring, the keys as the
 *			layout made them, inj for one put in by hand: TRUE
 *			when it was taken and goes no further
 *	grabbing	whether event takes every one
 *	press_now	whether a touch at x, y presses at once
 *	hold		the menu's shape shown, or no longer
 *	remap		a key's number as the keys given others make it
 *	mods_away	the modifiers of the keys given another number
 *	kana		the kana layout (KM_KANA_*)
 */
typedef struct {
	void	(*moved)( void );
	BOOL	(*event)( CONST T_HIDEV *ev, BOOL inj );
	BOOL	(*grabbing)( void );
	BOOL	(*press_now)( INT x, INT y );
	void	(*hold)( BOOL on );
	UINT	(*remap)( UINT code );
	UINT	(*mods_away)( void );
	INT	(*kana)( void );
} T_HIDHOOK;

IMPORT void	knl_hid_hook( CONST T_HIDHOOK *h );

/* uusb.c: us_ (class 12), USB devices of a program's own */
IMPORT const FP	knl_us_svc_tbl[TSN_US_MAX + 1];

#endif /* __USB_EXT_H__ */
