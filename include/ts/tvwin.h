/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tvwin.h
 *	Small parts that the programs with a window of their own share
 *	(lib/libtv/tv_win.c, tv_tray.c and tv_rec.c)
 *
 *	Unlike ts/tvapp.h, nothing here holds a state of its own: a program
 *	passes what it keeps, so that one not built on lib/libtv/tv_app.c
 *	links these files alone.
 */

#ifndef __TS_TVWIN_H__
#define __TS_TVWIN_H__

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/dtreq.h>
#include <ts/kconv.h>
#include <ts/tray.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- tv_win.c */

/* The size of the work area of the window kw; left as it was when it cannot be read */
IMPORT void tv_work_size( ID kw, INT *p_w, INT *p_h );

/* How the program asks the desktop */
typedef ER	(*TV_ASKFN)( T_DTREQ *rq, T_DTANS *an, INT wait_ms );

/*
 * 全画面表示: the window kw made as large as the desktop makes it, or put
 * back. The desktop keeps where it stood, as for a double press on the
 * window's corner; *p_restore, the place it had, is only for saving where
 * the window stands, and *p_full says whether it is to be used. 1 full,
 * 0 put back, or the error of the request.
 */
IMPORT INT  tv_fullscreen( TV_ASKFN ask, ID kw, BOOL *p_full, T_OBWPOS *p_restore );

/*
 * Whether the window is the screen's size by 全画面表示 now, for the tick
 * in the menu: the desktop is asked, for a double press on the window's
 * corner changes it without the program. Put back so, *p_full is cleared:
 * the place kept is no longer one to save.
 */
IMPORT BOOL tv_full_shown( TV_ASKFN ask, BOOL *p_full );

/*
 * The metadata of an object into *p_meta, in memory of its own: its
 * length, 0 when it cannot be read. What *p_meta held before is let go;
 * none is an empty string of the program's, which *p_meta points at when
 * there is no metadata.
 */
IMPORT INT  tv_meta_read( CONST TS_UUID *u, char **p_meta, char *none );

/*
 * The bar of the system's list of candidates worked (code, OB_CAND_PREV
 * and above): the converter's list turned that many pages with the page
 * keys. The converter's last answer; KC_NOTMINE or an error when nothing
 * was turned.
 */
IMPORT INT  tv_cand_turn( INT kid, UINT code, INT first, INT total, UINT mode, T_KCOUT *out );

/* The place one letter of UTF-8 before (d below 0) or after at, in the len bytes at buf */
IMPORT INT  tv_utf8_step( CONST UB *buf, INT len, INT at, INT d );

/* ---------------------------------------------------------------- tv_tray.c */

/*
 * The tray whole (tr_get_stsv), malloc'd: asked with room for what it
 * said it takes, again while a set put in meanwhile makes it more
 */
IMPORT T_TRSTSV	*tv_tray_stsv( void );

/* The トレー row of the menu mid: a row for each level, the one in hand ticked */
IMPORT void tv_tray_menu( ID mid );

/* ---------------------------------------------------------------- tv_rec.c */

/*
 * Record 0 of an object written whole, its links first made to say on
 * which volume their objects are, as seen from the object's (design 8.3),
 * as the desktop does when it saves
 */
IMPORT ER   tv_rec_write( CONST TS_UUID *u, CONST UB *data, INT len );

#ifdef __cplusplus
}
#endif

#endif /* __TS_TVWIN_H__ */
