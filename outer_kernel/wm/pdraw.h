/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pdraw.h
 *	The parts of panels drawn, and found under the pointer (design 16.5.8)
 *
 *	What part.c asks of pdraw.c: one part drawn in a window's drawing
 *	environment, with what the panel knows about it at the moment, and
 *	where the pieces of a part are, so that a press lands on the piece
 *	that was drawn there.
 */

#ifndef __PDRAW_H__
#define __PDRAW_H__

#include <ts/part.h>
#include <ts/tsmozc.h>

#define PD_FH		16		/* the letters of parts: sixteen high, sixteen wide */
#define PD_GAP		1		/* between the letters in a box: a sixteenth of one */
#define PD_SS_BAR	20		/* the room a scrolling selector keeps for its bar */

/*
 * A conversion under way in a box, as the box shows it: as much as the
 * converter answers (T_KCOUT), its letters and its clauses
 */
#define PD_CONV_TEXT	TSMOZC_TEXT_MAX
#define PD_CONV_CL	TSMOZC_CL_MAX
#define PD_CAND_MAX	1024
#define PD_CAND_ROWS	9

typedef struct {
	UB		text[PD_CONV_TEXT];	/* the letters being converted */
	INT		cl[PD_CONV_CL + 1];	/* where each clause starts in them, and the end */
	INT		ncl;
	INT		clause;		/* the one being converted, -1 while it is still read */
	BOOL		list;		/* candidates listed for the box */
	UB		cand[PD_CAND_MAX];	/* those listed, each ending in a nought */
	INT		ncand;
	INT		chosen;		/* which of them (0 up), -1 none */
	INT		first, total;	/* where they start among all (from 1), and how many there are */
} T_PDCONV;

/*
 * A part's names (T_WMNAMES of part.h): the bytes, len of the size
 * allocated, the last one a nought. With them, what a list's columns
 * measure, worked out once for these names in face colfid and kept
 * until the names change (ncol nought: not yet): a list of thousands of
 * rows is not measured again each time a row of it is drawn.
 */
struct T_WMNAMES {
	INT		size;		/* bytes allocated for b */
	INT		len;		/* bytes of b used */
	INT		ncol;		/* columns the names make (a tab parts two), 0 not measured */
	ID		colfid;		/* the face they were measured in */
	INT		*nat;		/* the widest entry of each column, ncol of them (Kmalloc), or NULL */
	INT		natcap;		/* room in nat */
	UW		*off;		/* names that cannot be chosen: a bit each, from bit 0 of off[0]; NULL none */
	INT		noff;		/* the words of off */
	UB		b[];
};

/* A block for n bytes of names, empty; NULL when there is not the memory */
IMPORT T_WMNAMES *pd_names_new( INT n );
/* A copy of a block, of the bytes it uses; NULL for none or no memory (*p_er says which) */
IMPORT T_WMNAMES *pd_names_dup( CONST T_WMNAMES *nm, ER *p_er );
IMPORT void pd_names_free( T_WMNAMES *nm );
/* Whether name idx (1 up) of the part cannot be chosen */
IMPORT BOOL pd_name_off( CONST T_WMPART *pt, INT idx );
/* The names that cannot be chosen, nw words of bits for the part's names: E_NOMEM leaves them as they were */
IMPORT ER pd_names_set_off( T_WMPART *pt, CONST UW *w, INT nw );

/*
 * The name numbered i (0 up) of a part's names that start 'at' bytes in
 * (0 for a list, the pool of field f for a field of names), or NULL when there is
 * none; and the one after a name, NULL after the last.
 */
IMPORT CONST UB *pd_name_at( CONST T_WMPART *pt, INT at, INT i );
#define pd_name(pt, i)	pd_name_at((pt), 0, (i))
IMPORT CONST UB *pd_name_next( CONST T_WMPART *pt, CONST UB *nm );
/* Bytes the first count names take (each with its nought), at most what there is */
IMPORT INT pd_names_len( CONST T_WMPART *pt, INT count );

/* What the panel knows about a part as it is drawn */
typedef struct {
	INT		gid;
	BOOL		focus;		/* the part has the keys */
	INT		held;		/* held down: 1; a field's half: -1 its up, -2 its down; 0 not */
	INT		held_at;	/* a selector's name or a tag held (1 up), 0 none */
	BOOL		caret;		/* the caret in the lit half of its blink */
	BOOL		first;		/* a choice of a group: the first, which draws the group's box */
	T_DPRECT	group;		/* the rectangle round the group's choices */
	T_PDCONV	*conv;		/* a conversion under way in this box, or NULL */
} T_PDCTX;

IMPORT void pd_part( T_WMPART *pt, CONST T_DPRECT *r, T_PDCTX *c );

/*
 * The underline of a name in use now (P_NOW, a menu's MN_NOW): two deep
 * from the base line y, w wide from x, in half-tone when it cannot be
 * worked (off)
 */
IMPORT void pd_now_line( INT gid, INT x, INT y, INT w, BOOL off );

/* A selector of one part: the name (0 up) whose cell holds the point, or -1 */
IMPORT INT pd_ws_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y );

/*
 * A scrolling selector: how many rows it shows, and where a point is --
 * the row's name (1 up), or on the bar: -1 above the knob, -2 on it,
 * -3 below it; 0 nowhere.
 */
IMPORT INT pd_ss_rows( CONST T_WMPART *pt, CONST T_DPRECT *r );
IMPORT INT pd_ss_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y );
IMPORT INT pd_ss_top_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT y );	/* the knob dragged to y */

/*
 * Fields along a line: the field whose place holds x (0 up), or -1; in
 * *p_half, when the point is on the marks under the field being worked,
 * -2 for the one that steps down and -1 for the one that steps up.
 */
IMPORT INT pd_sb_at( T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y, INT *p_half );

/* A volume: the value at a point */
IMPORT INT pd_vl_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x, INT y );

/* A box: the place between its letters nearest x, in bytes */
IMPORT INT pd_tb_at( CONST T_WMPART *pt, CONST T_DPRECT *r, INT x );

/*
 * A panel of tags: the tag under a point, 0 none, and its rectangle; a
 * tag chosen as the panel's own presses choose one (the one it stands for
 * when it is an upper tag with a lower row). pd_tag_show answers the tag
 * now shown, or 0 when it was already.
 */
IMPORT INT pd_tag_at( T_WMPART *pt, INT x, INT y, T_DPRECT *p_tab );
IMPORT INT pd_tag_show( T_WMPART *pt, INT num );
/* The tags that can be seen, at most max: their numbers, rectangles, frames as drawn and whether they cannot be chosen */
IMPORT INT pd_tag_list( T_WMPART *pt, INT *num, T_DPRECT *r, T_DPRECT *frame, BOOL *off, INT max );
IMPORT void pd_tag_turn( INT gid, CONST T_DPRECT *tab );	/* a tag held: turned over */
/* The sheet the parts of the tag shown stand on, in the panel's coordinates */
IMPORT void pd_tag_sheet( T_WMPART *pt, T_DPRECT *out );

/* What a place on a list of candidates (pd_cand_row) is on, besides a name (0 up) */
#define PD_CAND_NONE	(-1)
#define PD_CAND_PREV	(-2)
#define PD_CAND_NEXT	(-3)

/*
 * A list of candidates in a window of its own (OB_WR_CAND): the size of
 * the work area for n names (each ending in a nought) of total, the
 * names drawn filling the work area over a foot with the page marks and
 * "chosen / all", and what a place in a work area w by h is on: a name
 * (0 up), a page mark (PD_CAND_PREV, PD_CAND_NEXT) or PD_CAND_NONE.
 * The window's frame and bar are the window manager's.
 */
IMPORT void pd_cand_size( CONST UB *names, INT n, INT total, INT *p_w, INT *p_h );
IMPORT void pd_cand_draw( INT gid, INT w, INT h, CONST UB *names, INT n, INT chosen, INT first, INT total );
IMPORT INT  pd_cand_row( INT x, INT y, INT w, INT h, INT n );

#endif /* __PDRAW_H__ */
