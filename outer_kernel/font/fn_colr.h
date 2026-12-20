/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fn_colr.h
 *	Colour glyphs of a COLR table made into pixels (fn.c, fn_colr.c)
 */

#ifndef __FN_COLR_H__
#define __FN_COLR_H__

/*
 * What a colour glyph is drawn with: the face set to its size, the
 * palette, and where its outlines go after they are scaled to pixels --
 * a 2x2 matrix of 16.16 (italic and turn) and a move in 26.6, on pixels
 * with y going up and the pen at the origin.
 */
typedef struct {
	FT_Library	lib;
	FT_Face		face;
	CONST FT_Color	*pal;			/* the palette, NULL none */
	INT		npal;
	FT_Matrix	m;
	FT_Pos		dx, dy;
	BOOL		v1;			/* try the paints of COLR v1 first */
} COLRJOB;

/*
 * A colour glyph's pixels: w by h, premultiplied 0xAARRGGBB, from the
 * heap (Kfree); 'left' and 'top' place its corner against the pen as a
 * glyph slot's bitmap_left and bitmap_top do.
 */
typedef struct {
	INT	left, top, w, h;
	UW	*px;
} COLRBMP;

#define COLR_NONE	0		/* the face has no colour for the glyph */
#define COLR_V0		1		/* layers of COLR v0 */
#define COLR_V1		2		/* paints of COLR v1 */

/* Which colour form the face holds for a glyph */
IMPORT INT fn_colr_kind( FT_Face face, FT_UInt gi );

/*
 * The glyph drawn in colour: COLR v1 when the job allows it and the face
 * has it, the layers of v0 when v1 cannot be drawn (a mode or a depth it
 * does not take, no memory). E_NOEXS when neither is there, E_NOMEM or
 * E_NOSPT when it cannot be drawn; nothing is left to free then.
 */
IMPORT ER fn_colr_draw( CONST COLRJOB *j, FT_UInt gi, COLRBMP *out );

#endif /* __FN_COLR_H__ */
