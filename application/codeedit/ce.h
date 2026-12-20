/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce.h
 *	コード編集: what its parts share (design 11.36)
 *
 *	One window of the program's own drawing: the links of the place it
 *	works in down the left as a tree (ce_tree.c), the files opened from
 *	it on the right, one tag of a strip of tags each (ce_text.c), and a
 *	terminal under it, a subordinate window with a shell on a pseudo
 *	terminal (ce_term.c). Everything the windows are told comes to one
 *	channel, read in ce_main.c.
 */

#ifndef __CE_H__
#define __CE_H__

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <tk/typedef.h>
#include <ts/uapp.h>
#include <ts/ui.h>
#include <ts/wm.h>
#include <ts/dp.h>
#include <ts/sysdef.h>
#include <ts/hid.h>
#include <ts/txc.h>
#include "../lterm/lterm.h"

#define CE_PX		LT_PX		/* the letters' size, as the terminal's */
#define CE_LH		LT_LH		/* one line to the next */
#define CE_ROW		24		/* one row of the tree: a closed link and the gap under it */
#define CE_INDENT	16		/* a level of the tree further in */
#define CE_TREE_W	220		/* the tree's width at first */
#define CE_TERM_H	220		/* the terminal's height at first */
#define CE_TAB		8		/* columns a tab goes on to the next multiple of, at first */
#define CE_BIG		( 64 * 1024 * 1024 )	/* a file larger is opened to be read only, when the person says so */

#define CE_GROUND	0x00FFFFFFU
#define CE_INK		0x00000000U
#define CE_LINE		0x00A0A0A0U	/* the line between the tree and the text */
#define CE_GUTTER	0x00F0F0F0U	/* where the line numbers stand */
#define CE_NUMINK	0x00808080U
#define CE_BADINK	0x00C00000U	/* a byte that is no UTF-8, shown as its value */
#define CE_CARET	0x00000000U

#define CE_SELECT	0x00B4D2F0U	/* behind the selection */

/* The keys, as the HID usage codes say */
#define KEY_A		0x04
#define KEY_Z		0x1D
#define KEY_ENTER	0x28
#define KEY_ESC		0x29
#define KEY_BS		0x2A
#define KEY_TAB		0x2B
#define KEY_F1		0x3A
#define KEY_F12		0x45
#define KEY_INS		0x49
#define KEY_HOME	0x4A
#define KEY_PGUP	0x4B
#define KEY_DEL		0x4C
#define KEY_END		0x4D
#define KEY_PGDN	0x4E
#define KEY_RIGHT	0x4F
#define KEY_LEFT	0x50
#define KEY_DOWN	0x51
#define KEY_UP		0x52
#define KEY_KPENTER	0x58

#define CE_CTRL( m )	( ( (m)->mods & ( HID_MOD_LCTRL | HID_MOD_RCTRL ) ) != 0 )
#define CE_SHIFT( m )	( ( (m)->mods & ( HID_MOD_LSHIFT | HID_MOD_RSHIFT ) ) != 0 )
#define CE_ALT( m )	( ( (m)->mods & ( HID_MOD_LALT | HID_MOD_RALT ) ) != 0 )

/* The notices' ids: which window or watch a notice came through */
#define CE_ID_MAIN	10
#define CE_ID_TERM	11
#define CE_ID_FILE	12		/* a file's object changed (ce_sync.c) */
#define CE_ID_TOLD	13		/* the desktop told the channel of DT_RQ_TELL */
#define CE_ID_STRIP	1		/* as ui_strip asks */

/* ---------------------------------------------------------------- the main window */

typedef struct {
	TS_UUID	win, ch;
	ID	kw, port;
	INT	gid;
	INT	w, h;			/* its work area */
	T_OBWPOS pos;			/* where it was when last looked at */
} CEWIN;

IMPORT CEWIN	ce_win;
IMPORT UI	ce_strip;		/* the tags along the top of the text */
IMPORT BOOL	ce_has_strip;
IMPORT INT	ce_tree_w;		/* the tree's width; the text is right of it */
IMPORT BOOL	ce_lineno;		/* line numbers shown */
IMPORT TS_UUID	ce_place;		/* the object it works in */
IMPORT INT	ce_tab;			/* columns a tab goes on to the next multiple of: 2, 4 or 8 */
IMPORT BOOL	ce_tab_blanks;		/* Tab puts in blanks as far as the next stop, not a tab */

IMPORT void ce_say( CONST char *s );	/* a line to the console, for the tests */
IMPORT void ce_bars( void );		/* the scroll bars written again */
IMPORT void ce_draw( void );		/* the work area drawn again */
IMPORT void ce_flush( void );
IMPORT UB  *ce_name( CONST TS_UUID *u );	/* an object's name (free it); never NULL */
IMPORT UB  *ce_file_name( CONST TS_UUID *u );	/* a file's own name (tessronos.file.name), else the object's (free it) */

/* ---------------------------------------------------------------- ce_tree.c */

typedef struct {
	TS_UUID	u;
	UB	*name;
	INT	depth;
	BOOL	box;			/* it has links of its own: it opens below */
	BOOL	open;
	BOOL	file;			/* a file taken in: opened in a tag */
} CEROW;

IMPORT CEROW	*ce_rows;
IMPORT INT	ce_nrows;
IMPORT INT	ce_tree_top;		/* the first row shown */
IMPORT INT	ce_tree_sel;		/* the row taken, -1 none */

IMPORT ER   ce_tree_load( void );	/* the rows made again from the place and the boxes open */
IMPORT void ce_tree_draw( void );
IMPORT INT  ce_tree_at( INT y );	/* the row under y, -1 none */
IMPORT void ce_tree_press( CONST T_OBNTM *m );
IMPORT void ce_tree_key( UINT code );
IMPORT INT  ce_tree_shown( void );	/* rows the window shows */
IMPORT void ce_tree_free( void );

/* ---------------------------------------------------------------- ce_text.c */

#define CE_EOL_NONE	0		/* the last line, with no end */
#define CE_EOL_LF	1
#define CE_EOL_CRLF	2
#define CE_EOL_CR	3

typedef struct {
	UB	*s;
	INT	len;
	INT	cap;			/* room of the bytes of its own; 0: s points into the bytes read */
	UB	eol;			/* CE_EOL_* */
} CELINE;

typedef struct CEUNDO CEUNDO;		/* a change that can be taken back (ce_edit.c) */

typedef struct {
	TS_UUID	u;
	UB	*name;
	UB	*bytes;			/* the file as it was read; lines not changed point into it */
	SZ	size;
	CELINE	*line;
	INT	n, lroom;		/* lines, and the room for them */
	BOOL	bom;			/* it began with the byte order mark (not in line 0) */
	UB	defeol;			/* the line end of most lines: Enter and pasting make it */
	INT	top, left;		/* the first line and column shown */
	INT	cy, cx;			/* the caret: line, and byte in it */
	INT	ay, ax;			/* the other end of the selection */
	BOOL	sel;			/* the selection runs from (ay, ax) to the caret */
	CEUNDO	*undo;
	INT	nundo, uroom;		/* the steps kept, and the room for them */
	INT	uat;			/* steps done; those after it can be done again */
	INT	usaved;			/* uat when it was read or saved, -1 not to be reached */
	SZ	ubytes;			/* bytes the steps take */
	BOOL	umerge;			/* a letter typed next joins the last step */
	BOOL	tagdirty;		/* its tag says it is changed */
	TS_UUID	parent;			/* the box its link is in */
	BOOL	has_parent;
	ID	wkey;			/* the key its object is watched with, 0 none */
	UW	sum;			/* ce_sum of the record as last read, saved, or let be */
	SZ	ssize;			/* and its size */
	BOOL	gone;			/* no link points at its object any more: 「(削除)」 on its tag */
	INT	enc;			/* the encoding of its record (TXC_*): the lines are UTF-8 whatever it is */
	BOOL	ro;			/* read only: too large to be changed (CE_BIG) */
	INT	widest;			/* columns of the widest line as far as known, -1 to be counted */
} CEFILE;

IMPORT CEFILE	*ce_files;
IMPORT INT	ce_nfiles;
IMPORT INT	ce_cur;			/* the file shown, -1 none */

IMPORT ER   ce_text_open( CONST TS_UUID *u, CONST TS_UUID *parent );	/* opened in a tag of its own, or its tag shown;
									   parent the box its link is in, NULL not known */
IMPORT ER   ce_text_reload( INT i );	/* read again: the caret's line and the top kept in the lines there are */
IMPORT void ce_text_close( INT i );
IMPORT void ce_text_show( INT i );
IMPORT void ce_text_draw( void );
IMPORT void ce_text_key( CONST T_OBNTM *m );
IMPORT void ce_text_press( CONST T_OBNTM *m );
IMPORT void ce_text_scroll( INT bar, INT to );
IMPORT void ce_text_wheel( INT dz );
IMPORT INT  ce_text_rows( void );	/* lines the window shows */
IMPORT INT  ce_text_cols( void );	/* columns */
IMPORT INT  ce_text_widest( void );	/* columns of the widest line of the file shown */
IMPORT void ce_tags( void );		/* the strip's tags written again */
IMPORT void ce_text_free( void );
IMPORT void ce_text_drag( CONST T_OBNTM *m );	/* the pointer moved */
IMPORT void ce_text_release( void );
IMPORT void ce_text_pick( INT row );		/* a press on the list of candidates */
IMPORT void ce_text_commit( void );		/* what is being converted, put in */
IMPORT void ce_text_ime_end( void );
IMPORT INT  ce_text_step( CONST CELINE *l, INT at, BOOL on );	/* the byte after the letter at `at`, or before it */
IMPORT void ce_text_changed( CEFILE *f );	/* the view follows the caret, the tag and the window drawn */
IMPORT void ce_text_touched( CEFILE *f, INT y0, INT y1 );	/* lines y0 to y1 changed: the widest counted on */
IMPORT void ce_text_follow( CEFILE *f );	/* the view moved so that the caret is in it */
IMPORT INT  ce_text_recode( INT i, INT enc );	/* read again in another encoding: characters that became 〓, or an error */
IMPORT void ce_text_retab( void );		/* the tab's width changed: the widths counted again */

/* ---------------------------------------------------------------- ce_edit.c */

IMPORT void ce_edit_init( CEFILE *f );	/* after the lines are parted */
IMPORT void ce_edit_free( CEFILE *f );	/* the lines' own bytes and the steps */
IMPORT BOOL ce_edit_dirty( CONST CEFILE *f );
IMPORT void ce_edit_break( CEFILE *f );	/* the next letter typed starts a step of its own */
IMPORT BOOL ce_sel_range( CONST CEFILE *f, INT *y0, INT *x0, INT *y1, INT *x1 );
IMPORT void ce_edit_selall( CEFILE *f );
IMPORT void ce_edit_type( CEFILE *f, CONST UB *s, INT n );
IMPORT void ce_edit_enter( CEFILE *f );
IMPORT void ce_edit_erase( CEFILE *f, BOOL forward );
IMPORT BOOL ce_edit_undo( CEFILE *f, BOOL redo );
IMPORT ER   ce_edit_copy( CEFILE *f, BOOL cut );
IMPORT ER   ce_edit_paste( CEFILE *f, BOOL move );
IMPORT ER   ce_edit_save( CEFILE *f );
/* Bytes x0 to x1 of line y replaced by s (n bytes, no line end): one step, or one joined to the step before */
IMPORT void ce_edit_replace( CEFILE *f, INT y, INT x0, INT x1, CONST UB *s, INT n, BOOL join );
IMPORT void ce_edit_eols( CEFILE *f, UB eol );	/* every line's end made eol, as one step */
IMPORT UB   ce_edit_eol_all( CONST CEFILE *f );	/* the end every line has, CE_EOL_NONE when they differ */

/* ---------------------------------------------------------------- ce_sync.c */

IMPORT UW   ce_sum( CONST UB *b, SZ n );
IMPORT void ce_sync_start( void );	/* told by the desktop (DT_RQ_TELL) */
IMPORT void ce_sync_told( void );	/* what it told, done */
IMPORT void ce_sync_end( void );
IMPORT void ce_sync_also( void );	/* the files open written as the other objects the window shows */
IMPORT void ce_sync_watch( CEFILE *f );
IMPORT void ce_sync_unwatch( CEFILE *f );
IMPORT void ce_sync_event( CONST T_OBNTM *m );	/* a file's object changed */
IMPORT BOOL ce_sync_outside( CEFILE *f, UW *p_sum, SZ *p_size );	/* its record is not what was last read or saved */
IMPORT BOOL ce_sync_gone( CEFILE *f );	/* no link points at its object any more: its tag says so */
IMPORT BOOL ce_sync_can_new( CONST CEFILE *f );
IMPORT ER   ce_sync_save_new( CEFILE *f );	/* 新たな実身に保存 */
IMPORT ER   ce_sync_remake( CEFILE *f );	/* a gone file's object made anew in its box */

/* ---------------------------------------------------------------- ce_find.c */

IMPORT void ce_find_open( void );		/* 検索/置換: its panel shown, or taken away */
IMPORT BOOL ce_find_shown( void );
IMPORT BOOL ce_find_mine( CONST T_OBNTM *m );
IMPORT void ce_find_event( CONST T_OBNTM *m );
IMPORT void ce_find_close( void );
IMPORT void ce_goto_line( void );		/* 行へ移動 */

/* ---------------------------------------------------------------- ce_term.c */

IMPORT BOOL ce_term_open( void );	/* the window made and the shell started */
IMPORT void ce_term_place( void );	/* put under the main window, as wide */
IMPORT void ce_term_show( BOOL shown );
IMPORT BOOL ce_term_shown( void );
IMPORT BOOL ce_term_mine( CONST T_OBNTM *m );
IMPORT void ce_term_event( CONST T_OBNTM *m, BOOL *p_done );
IMPORT BOOL ce_term_pump( void );	/* what the shell wrote, put on the screen; TRUE when it wrote */
IMPORT BOOL ce_term_more( void );	/* more is waiting to be read */
IMPORT void ce_term_poll( void );	/* the shell's end looked for */
IMPORT void ce_term_draw( BOOL all );
IMPORT void ce_term_close( void );
/*
 * The menu opened on the terminal (ce_menu): its 〈編集〉 copies the
 * terminal's selection to the tray and pastes the tray's text to the
 * shell, and 〈開く〉 opens the address where the menu was opened
 */
IMPORT BOOL ce_term_menu;
IMPORT BOOL ce_term_can_copy( void );
IMPORT BOOL ce_term_can_paste( void );
IMPORT BOOL ce_term_can_open( void );
IMPORT void ce_term_copy( void );
IMPORT void ce_term_paste( void );
IMPORT void ce_term_open_link( void );

/* ---------------------------------------------------------------- ce_main.c */

IMPORT BOOL ce_twice( CONST T_OBNTM *m );	/* the second press of a double press */

IMPORT void ce_menu( CONST T_OBNTM *m, ID kw, BOOL *p_done );
IMPORT void ce_open_with_desktop( CONST TS_UUID *u );

/* The panels of the data box that ask (ce_ask), and what their buttons answer */
#define CE_PN_CHANGED	4		/* changed by another while edited here */
#define CE_PN_OVER	5		/* written by another since it was read: save over it? */
#define CE_PN_GONE	6		/* its object is gone: make it anew? */
#define CE_CP_KEEP	104
#define CE_CP_RELOAD	105
#define CE_CP_OVER	106
#define CE_CP_MAKE	107
IMPORT INT  ce_ask( INT panel, CONST char **lines, INT n );
IMPORT UI  *ce_asker( void );		/* the window panels are asked over, as ui_ask takes it */
IMPORT void ce_warn( CONST char *a, CONST char *b );	/* panel 3: what could not be done */
#define CE_PN_FIND	7		/* 検索/置換, a window under the main one */
#define CE_PN_GOTO	8		/* 行へ移動 */
#define CE_PN_BIG	9		/* a file too large to be changed: open it to be read only? */
#define CE_PN_WORK	10		/* reading a large file: how far, 中止 */
#define CE_CP_READONLY	108

#endif /* __CE_H__ */
