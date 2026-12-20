/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fn_colr.c
 *	Colour glyphs of a COLR table made into pixels
 *
 *	FreeType reads the COLR table -- the layers of version 0 and the
 *	graph of paints of version 1 -- but has nothing that draws a graph
 *	of paints, and the layers it draws itself (FT_LOAD_COLOR) are each
 *	loaded afresh, so that an outline changed for italic or a turn
 *	before it is made into pixels comes out upright in colour. Both are
 *	drawn here instead, on a canvas of premultiplied 0xAARRGGBB pixels.
 *
 *	Everything is in integers: the kernel keeps off the registers of
 *	floating point. A place is a 16.16 number held in 64 bits; a matrix
 *	takes the glyph's font units to the canvas's pixels, y going up as
 *	it does in the font, and a gradient is worked out for each pixel at
 *	the place in font units the pixel's centre comes from.
 *
 *	Colours are mixed as they are stored (sRGB), premultiplied, which is
 *	how pictures with transparency are mixed everywhere else: a colour
 *	glyph is a picture, not a letter mixed in as light.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRIGONOMETRY_H
#include FT_COLOR_H

#include "fn_colr.h"

#define PAINT_DEPTH	48		/* paints inside paints at most */
#define PAINT_OPS	20000		/* paints drawn for one glyph at most */
#define CANVAS_MAX	( 2048 * 2048 )	/* pixels of one glyph at most */
#define STOPS_MAX	64		/* stops of a colour line kept */

/* x' = a x + c y + e, y' = b x + d y + f; all 16.16 */
typedef struct {
	D	a, b, c, d, e, f;
} MAT;

typedef struct {
	CONST COLRJOB	*j;
	INT		left, top, w, h;	/* the canvas: its left and top edges in pixels, y up */
	INT		ops;
	ER		err;
} CTX;

LOCAL D mulx( D p, D q )
{
	return ( p * q ) >> 16;
}

LOCAL UW div255( UW x )
{
	return ( x + 128 + ( ( x + 128 ) >> 8 ) ) >> 8;
}

/* s over d, both premultiplied */
LOCAL UW over( UW s, UW d )
{
	UW	a = s >> 24, k, r;

	if ( a == 255 || d == 0 ) return s;
	if ( a == 0 ) return d;
	k = 255 - a;
	r = ( ( s >> 24 ) + div255(( d >> 24 ) * k) ) << 24;
	r |= ( ( ( s >> 16 ) & 0xFF ) + div255(( ( d >> 16 ) & 0xFF ) * k) ) << 16;
	r |= ( ( ( s >> 8 ) & 0xFF ) + div255(( ( d >> 8 ) & 0xFF ) * k) ) << 8;
	r |= ( s & 0xFF ) + div255(( d & 0xFF ) * k);
	return r;
}

/* A premultiplied pixel taken in share cov of 255 */
LOCAL UW share( UW s, UW cov )
{
	if ( cov >= 255 ) return s;
	return ( div255(( s >> 24 ) * cov) << 24 ) | ( div255(( ( s >> 16 ) & 0xFF ) * cov) << 16 )
	       | ( div255(( ( s >> 8 ) & 0xFF ) * cov) << 8 ) | div255(( s & 0xFF ) * cov);
}

/* A colour of the palette, its alpha times 'alpha' (F2Dot14), premultiplied */
LOCAL UW colour_of( CONST CTX *x, FT_UInt16 index, FT_F2Dot14 alpha )
{
	UW	r = 0, g = 0, b = 0, a = 255;

	if ( index != 0xFFFF && x->j->pal != NULL && (INT)index < x->j->npal ) {
		CONST FT_Color	*c = &x->j->pal[index];

		r = c->red;
		g = c->green;
		b = c->blue;
		a = c->alpha;
	}
	if ( alpha < 0 ) alpha = 0;
	if ( alpha > 0x4000 ) alpha = 0x4000;
	a = ( a * (UW)alpha + 0x2000 ) >> 14;
	return ( a << 24 ) | ( div255(r * a) << 16 ) | ( div255(g * a) << 8 ) | div255(b * a);
}

/* ---------------------------------------------------------------- places */

/* The place in font units (16.16) the centre of pixel i comes from; FALSE when m has no inverse */
typedef struct {
	D	a, b, c, d, e, f;
} INV;

LOCAL BOOL invert( CONST MAT *m, INV *v )
{
	D	det = mulx(m->a, m->d) - mulx(m->b, m->c);

	if ( det == 0 ) {
		return FALSE;
	}
	v->a = ( m->d << 16 ) / det;
	v->b = -( m->b << 16 ) / det;
	v->c = -( m->c << 16 ) / det;
	v->d = ( m->a << 16 ) / det;
	v->e = -( mulx(v->a, m->e) + mulx(v->c, m->f) );
	v->f = -( mulx(v->b, m->e) + mulx(v->d, m->f) );
	return TRUE;
}

LOCAL void place_of( CONST CTX *x, CONST INV *v, INT i, D *px, D *py )
{
	D	X = ( (D)( x->left + i % x->w ) << 16 ) + 0x8000;
	D	Y = ( (D)( x->top - i / x->w ) << 16 ) - 0x8000;

	*px = mulx(v->a, X) + mulx(v->c, Y) + v->e;
	*py = mulx(v->b, X) + mulx(v->d, Y) + v->f;
}

/* m followed by t: the matrix that does t first */
LOCAL MAT then( CONST MAT *m, CONST MAT *t )
{
	MAT	r;

	r.a = mulx(m->a, t->a) + mulx(m->c, t->b);
	r.b = mulx(m->b, t->a) + mulx(m->d, t->b);
	r.c = mulx(m->a, t->c) + mulx(m->c, t->d);
	r.d = mulx(m->b, t->c) + mulx(m->d, t->d);
	r.e = mulx(m->a, t->e) + mulx(m->c, t->f) + m->e;
	r.f = mulx(m->b, t->e) + mulx(m->d, t->f) + m->f;
	return r;
}

/* A 2x2 matrix about a centre (cx, cy) */
LOCAL MAT about( D a, D b, D c, D d, D cx, D cy )
{
	MAT	t;

	t.a = a;
	t.b = b;
	t.c = c;
	t.d = d;
	t.e = cx - ( mulx(a, cx) + mulx(c, cy) );
	t.f = cy - ( mulx(b, cx) + mulx(d, cy) );
	return t;
}

/* ---------------------------------------------------------------- shapes */

/*
 * A glyph's outline as how much of each pixel of the canvas it covers,
 * into mask (cleared first): the outline in font units through m.
 */
LOCAL BOOL shape_of( CTX *x, FT_UInt gid, CONST MAT *m, UB *mask )
{
	FT_Face		face = x->j->face;
	FT_Outline	*o;
	FT_Matrix	k;
	FT_Bitmap	bm;

	knl_memset(mask, 0, (SZ)x->w * x->h);
	if ( FT_Load_Glyph(face, gid, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP
				     | FT_LOAD_IGNORE_TRANSFORM) != 0
	  || face->glyph->format != FT_GLYPH_FORMAT_OUTLINE ) {
		return FALSE;
	}
	o = &face->glyph->outline;
	if ( o->n_points == 0 ) {
		return TRUE;
	}
	k.xx = (FT_Fixed)( m->a * 64 );
	k.xy = (FT_Fixed)( m->c * 64 );
	k.yx = (FT_Fixed)( m->b * 64 );
	k.yy = (FT_Fixed)( m->d * 64 );
	FT_Outline_Transform(o, &k);
	FT_Outline_Translate(o, (FT_Pos)( ( m->e >> 10 ) - (D)x->left * 64 ),
			     (FT_Pos)( ( m->f >> 10 ) - (D)( x->top - x->h ) * 64 ));
	knl_memset(&bm, 0, sizeof(bm));
	bm.rows = (unsigned int)x->h;
	bm.width = (unsigned int)x->w;
	bm.pitch = x->w;
	bm.buffer = mask;
	bm.num_grays = 256;
	bm.pixel_mode = FT_PIXEL_MODE_GRAY;
	return (BOOL)( FT_Outline_Get_Bitmap(x->j->lib, o, &bm) == 0 );
}

/* ---------------------------------------------------------------- colour lines */

typedef struct {
	FT_PaintExtend	extend;
	D		s0, s1;			/* the first and the last stop, 16.16 */
	UW		lut[256];		/* the colours from s0 to s1 */
} CLINE;

LOCAL BOOL line_read( CTX *x, CONST FT_ColorLine *cl, CLINE *ln )
{
	FT_ColorStopIterator	it = cl->color_stop_iterator;
	FT_ColorStop		st;
	D			off[STOPS_MAX];
	UW			col[STOPS_MAX];
	INT			n = 0, i, k;

	while ( n < STOPS_MAX && FT_Get_Colorline_Stops(x->j->face, &st, &it) ) {
		D	o = (D)st.stop_offset;
		UW	c = colour_of(x, st.color.palette_index, st.color.alpha);

		/* in order of offset, a stop at the same offset after the ones before it */
		for ( k = n; k > 0 && off[k - 1] > o; k-- ) {
			off[k] = off[k - 1];
			col[k] = col[k - 1];
		}
		off[k] = o;
		col[k] = c;
		n++;
	}
	if ( n == 0 ) {
		return FALSE;
	}
	ln->extend = cl->extend;
	ln->s0 = off[0];
	ln->s1 = off[n - 1];
	for ( i = 0; i < 256; i++ ) {
		D	t = ln->s0 + ( ( ln->s1 - ln->s0 ) * i ) / 255;
		UW	a, b, r = 0;
		D	f;
		INT	sh;

		for ( k = 0; k + 1 < n && off[k + 1] < t; k++ ) ;
		if ( k + 1 >= n || off[k + 1] == off[k] || t <= off[k] ) {
			ln->lut[i] = col[( t <= off[0] ) ? 0 : k];
			if ( k + 1 < n && t >= off[k + 1] ) ln->lut[i] = col[k + 1];
			continue;
		}
		f = ( ( t - off[k] ) * 256 ) / ( off[k + 1] - off[k] );
		a = col[k];
		b = col[k + 1];
		for ( sh = 0; sh < 32; sh += 8 ) {
			INT	ca = (INT)( ( a >> sh ) & 0xFF ), cb = (INT)( ( b >> sh ) & 0xFF );

			r |= (UW)( ca + ( ( cb - ca ) * (INT)f ) / 256 ) << sh;
		}
		ln->lut[i] = r;
	}
	return TRUE;
}

/* The colour at t (16.16 in the line's own offsets) */
LOCAL UW line_at( CONST CLINE *ln, D t )
{
	D	span = ln->s1 - ln->s0, u;

	if ( span <= 0 ) {
		return ( t < ln->s0 ) ? ln->lut[0] : ln->lut[255];
	}
	u = ( ( t - ln->s0 ) << 16 ) / span;
	switch ( ln->extend ) {
	case FT_COLR_PAINT_EXTEND_REPEAT:
		u &= 0xFFFF;
		break;
	case FT_COLR_PAINT_EXTEND_REFLECT:
		u &= 0x1FFFF;
		if ( u > 0x10000 ) u = 0x20000 - u;
		break;
	default:
		if ( u < 0 ) u = 0;
		if ( u > 0x10000 ) u = 0x10000;
		break;
	}
	return ln->lut[( u * 255 + 0x8000 ) >> 16];
}

/* ---------------------------------------------------------------- filling */

#define FILL_SOLID	0
#define FILL_LINEAR	1
#define FILL_RADIAL	2
#define FILL_SWEEP	3

typedef struct {
	INT	kind;
	UW	colour;
	CLINE	ln;
	INV	inv;
	/* linear: p0 and v in font units with 4 bits of fraction, vv = v.v */
	D	p0x, p0y, vx, vy, vv;
	/* radial: centres and radii shifted right by sh */
	INT	sh;
	D	c0x, c0y, r0, cdx, cdy, dr, A;
	/* sweep: the centre (16.16) and the angles in 16.16 degrees */
	D	cx, cy, a0, a1;
} FILL;

LOCAL D isqrt( D v )
{
	D	r = 0, bit = (D)1 << 62;

	if ( v <= 0 ) return 0;
	while ( bit > v ) bit >>= 2;
	while ( bit != 0 ) {
		if ( v >= r + bit ) {
			v -= r + bit;
			r = ( r >> 1 ) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

/* The colour of pixel i; 0 (clear) where the fill has none */
LOCAL UW fill_at( CONST CTX *x, CONST FILL *fl, INT i )
{
	D	px, py;

	if ( fl->kind == FILL_SOLID ) {
		return fl->colour;
	}
	place_of(x, &fl->inv, i, &px, &py);
	if ( fl->kind == FILL_LINEAR ) {
		D	dx = ( px >> 12 ) - fl->p0x, dy = ( py >> 12 ) - fl->p0y;

		return line_at(&fl->ln, ( ( dx * fl->vx + dy * fl->vy ) << 16 ) / fl->vv);
	}
	if ( fl->kind == FILL_RADIAL ) {
		D	pdx = ( px >> fl->sh ) - fl->c0x, pdy = ( py >> fl->sh ) - fl->c0y;
		D	B = pdx * fl->cdx + pdy * fl->cdy + fl->r0 * fl->dr;
		D	C = pdx * pdx + pdy * pdy - fl->r0 * fl->r0;
		D	t;

		if ( fl->A == 0 ) {
			if ( B == 0 ) return 0;
			t = ( C << 16 ) / ( 2 * B );
			if ( ( fl->r0 << 16 ) + t * fl->dr < 0 ) return 0;
		} else {
			D	disc = B * B - fl->A * C, sq, t1, t2;

			if ( disc < 0 ) return 0;
			sq = isqrt(disc);
			t1 = ( ( B + sq ) << 16 ) / fl->A;
			t2 = ( ( B - sq ) << 16 ) / fl->A;
			if ( t2 > t1 ) {
				t = t1;
				t1 = t2;
				t2 = t;
			}
			if ( ( fl->r0 << 16 ) + t1 * fl->dr >= 0 ) {
				t = t1;
			} else if ( ( fl->r0 << 16 ) + t2 * fl->dr >= 0 ) {
				t = t2;
			} else {
				return 0;
			}
		}
		return line_at(&fl->ln, t);
	}
	{
		D	ang = (D)FT_Atan2((FT_Fixed)( px - fl->cx ), (FT_Fixed)( py - fl->cy ));

		if ( ang < 0 ) ang += (D)360 << 16;
		return line_at(&fl->ln, ( ( ang - fl->a0 ) << 16 ) / ( fl->a1 - fl->a0 ));
	}
}

LOCAL void fill( CTX *x, CONST FILL *fl, CONST UB *clip, UW *dst )
{
	INT	i, n = x->w * x->h;

	for ( i = 0; i < n; i++ ) {
		UW	cov = ( clip != NULL ) ? clip[i] : 255, c;

		if ( cov == 0 ) continue;
		c = fill_at(x, fl, i);
		if ( c == 0 ) continue;
		dst[i] = over(share(c, cov), dst[i]);
	}
}

/* The biggest of the magnitudes of a few numbers */
LOCAL D biggest( CONST D *v, INT n )
{
	D	m = 0;
	INT	i;

	for ( i = 0; i < n; i++ ) {
		D	a = ( v[i] < 0 ) ? -v[i] : v[i];

		if ( a > m ) m = a;
	}
	return m;
}

/* A gradient's fill set up for the canvas through m; FALSE when nothing is to be drawn */
LOCAL BOOL gradient( CTX *x, CONST FT_COLR_Paint *p, CONST MAT *m, FILL *fl )
{
	CONST FT_ColorLine	*cl;

	if ( !invert(m, &fl->inv) ) {
		return FALSE;
	}
	if ( p->format == FT_COLR_PAINTFORMAT_LINEAR_GRADIENT ) {
		CONST FT_PaintLinearGradient	*g = &p->u.linear_gradient;
		D	p0x = g->p0.x >> 12, p0y = g->p0.y >> 12;
		D	wx = ( g->p1.x >> 12 ) - p0x, wy = ( g->p1.y >> 12 ) - p0y;
		D	nx = ( g->p2.y >> 12 ) - p0y, ny = -( ( g->p2.x >> 12 ) - p0x);
		D	nn = nx * nx + ny * ny;

		cl = &g->colorline;
		fl->kind = FILL_LINEAR;
		fl->p0x = p0x;
		fl->p0y = p0y;
		if ( nn == 0 ) {
			fl->vx = wx;
			fl->vy = wy;
		} else {
			/* p1 moved along the line through p0 at right angles to p0p2 */
			D	k = wx * nx + wy * ny;

			fl->vx = ( nx * k ) / nn;
			fl->vy = ( ny * k ) / nn;
		}
		fl->vv = fl->vx * fl->vx + fl->vy * fl->vy;
		if ( fl->vv == 0 ) {
			return FALSE;
		}
	} else if ( p->format == FT_COLR_PAINTFORMAT_RADIAL_GRADIENT ) {
		CONST FT_PaintRadialGradient	*g = &p->u.radial_gradient;
		D	v[8];
		D	cx, cy;
		INT	sh = 0;

		cl = &g->colorline;
		if ( g->r0 == FT_INT_MAX || g->r1 == FT_INT_MAX ) {
			return FALSE;
		}
		/* the font places the canvas's corners come from bound the numbers too */
		place_of(x, &fl->inv, 0, &cx, &cy);
		v[0] = g->c0.x;  v[1] = g->c0.y;  v[2] = g->c1.x;  v[3] = g->c1.y;
		v[4] = g->r0;    v[5] = g->r1;    v[6] = cx;       v[7] = cy;
		{
			D	m1 = biggest(v, 8), cx2, cy2;

			place_of(x, &fl->inv, x->w * x->h - 1, &cx2, &cy2);
			v[0] = cx2;
			v[1] = cy2;
			if ( biggest(v, 2) > m1 ) m1 = biggest(v, 2);
			while ( ( m1 >> sh ) > 4095 ) sh++;
		}
		fl->kind = FILL_RADIAL;
		fl->sh = sh;
		fl->c0x = g->c0.x >> sh;
		fl->c0y = g->c0.y >> sh;
		fl->r0 = g->r0 >> sh;
		fl->cdx = ( g->c1.x >> sh ) - fl->c0x;
		fl->cdy = ( g->c1.y >> sh ) - fl->c0y;
		fl->dr = ( g->r1 >> sh ) - fl->r0;
		fl->A = fl->cdx * fl->cdx + fl->cdy * fl->cdy - fl->dr * fl->dr;
	} else {
		CONST FT_PaintSweepGradient	*g = &p->u.sweep_gradient;

		cl = &g->colorline;
		fl->kind = FILL_SWEEP;
		fl->cx = g->center.x;
		fl->cy = g->center.y;
		fl->a0 = (D)g->start_angle * 180;
		fl->a1 = (D)g->end_angle * 180;
		if ( fl->a1 == fl->a0 ) {
			return FALSE;
		}
	}
	return line_read(x, cl, &fl->ln);
}

/* ---------------------------------------------------------------- composing */

LOCAL INT cmin( INT a, INT b ) { return ( a < b ) ? a : b; }
LOCAL INT cmax( INT a, INT b ) { return ( a > b ) ? a : b; }
LOCAL INT clamp255( INT v ) { return ( v < 0 ) ? 0 : ( v > 255 ) ? 255 : v; }

/*
 * Soft light of one channel, on colours taken out of their alpha
 * (16.16, 0 to 1): the backdrop darkened or lightened by the source,
 * as the W3C's compositing defines it.
 */
LOCAL D soft1( D cs, D cb )
{
	D	dd;

	if ( cs <= 0x8000 ) {
		return cb - mulx(mulx(0x10000 - 2 * cs, cb), 0x10000 - cb);
	}
	if ( cb <= 0x4000 ) {
		dd = mulx(mulx(mulx(16 * cb - 12 * 0x10000, cb) + 4 * 0x10000, cb), 0x10000);
	} else {
		dd = isqrt(cb << 16);
	}
	return cb + mulx(2 * cs - 0x10000, dd - cb);
}

/* One channel of a separable blend, premultiplied, times 255 */
LOCAL INT blend1( INT mode, INT s, INT d, INT sa, INT da )
{
	INT	both;

	switch ( mode ) {
	case FT_COLR_COMPOSITE_SOFT_LIGHT:
		if ( sa == 0 || da == 0 ) {
			both = 0;
		} else {
			D	cs = ( (D)s << 16 ) / sa, cb = ( (D)d << 16 ) / da;

			if ( cs > 0x10000 ) cs = 0x10000;
			if ( cb > 0x10000 ) cb = 0x10000;
			both = (INT)( ( (D)sa * da * soft1(cs, cb) ) >> 16 );
		}
		break;
	case FT_COLR_COMPOSITE_MULTIPLY:
		both = s * d;
		break;
	case FT_COLR_COMPOSITE_SCREEN:
		both = ( s * da + d * sa - s * d );
		break;
	case FT_COLR_COMPOSITE_OVERLAY:
		both = ( 2 * d <= da ) ? 2 * s * d : sa * da - 2 * ( da - d ) * ( sa - s );
		break;
	case FT_COLR_COMPOSITE_HARD_LIGHT:
		both = ( 2 * s <= sa ) ? 2 * s * d : sa * da - 2 * ( da - d ) * ( sa - s );
		break;
	case FT_COLR_COMPOSITE_DARKEN:
		both = cmin(s * da, d * sa);
		break;
	case FT_COLR_COMPOSITE_LIGHTEN:
		both = cmax(s * da, d * sa);
		break;
	case FT_COLR_COMPOSITE_DIFFERENCE:
		both = s * da + d * sa - 2 * cmin(s * da, d * sa);
		break;
	case FT_COLR_COMPOSITE_EXCLUSION:
		both = s * da + d * sa - 2 * s * d;
		break;
	case FT_COLR_COMPOSITE_COLOR_DODGE:
		if ( d == 0 ) both = 0;
		else if ( s >= sa ) both = sa * da;
		else both = sa * cmin(da, ( d * sa ) / ( sa - s ));
		break;
	case FT_COLR_COMPOSITE_COLOR_BURN:
		if ( d >= da ) both = sa * da;
		else if ( s == 0 ) both = 0;
		else both = sa * ( da - cmin(da, ( ( da - d ) * sa ) / s) );
		break;
	default:
		both = s * d;
		break;
	}
	return both + s * ( 255 - da ) + d * ( 255 - sa );
}

/* s put onto d by a mode; FALSE for a mode that is not drawn here */
LOCAL BOOL compose( INT mode, UW *d, CONST UW *s, INT n )
{
	INT	i;

	if ( mode >= FT_COLR_COMPOSITE_HSL_HUE ) {
		return FALSE;
	}
	for ( i = 0; i < n; i++ ) {
		INT	sa = (INT)( s[i] >> 24 ), da = (INT)( d[i] >> 24 ), fs, fd, sh;
		UW	r = 0;

		switch ( mode ) {
		case FT_COLR_COMPOSITE_CLEAR:		fs = 0;		fd = 0;		break;
		case FT_COLR_COMPOSITE_SRC:		fs = 255;	fd = 0;		break;
		case FT_COLR_COMPOSITE_DEST:		fs = 0;		fd = 255;	break;
		case FT_COLR_COMPOSITE_SRC_OVER:	fs = 255;	fd = 255 - sa;	break;
		case FT_COLR_COMPOSITE_DEST_OVER:	fs = 255 - da;	fd = 255;	break;
		case FT_COLR_COMPOSITE_SRC_IN:		fs = da;	fd = 0;		break;
		case FT_COLR_COMPOSITE_DEST_IN:		fs = 0;		fd = sa;	break;
		case FT_COLR_COMPOSITE_SRC_OUT:		fs = 255 - da;	fd = 0;		break;
		case FT_COLR_COMPOSITE_DEST_OUT:	fs = 0;		fd = 255 - sa;	break;
		case FT_COLR_COMPOSITE_SRC_ATOP:	fs = da;	fd = 255 - sa;	break;
		case FT_COLR_COMPOSITE_DEST_ATOP:	fs = 255 - da;	fd = sa;	break;
		case FT_COLR_COMPOSITE_XOR:		fs = 255 - da;	fd = 255 - sa;	break;
		case FT_COLR_COMPOSITE_PLUS:		fs = 255;	fd = 255;	break;
		default:				fs = -1;	fd = -1;	break;
		}
		if ( fs >= 0 ) {
			for ( sh = 0; sh < 32; sh += 8 ) {
				INT	v = (INT)( ( ( ( s[i] >> sh ) & 0xFF ) * (UW)fs + ( ( d[i] >> sh ) & 0xFF ) * (UW)fd
						  + 127 ) / 255 );

				r |= (UW)clamp255(v) << sh;
			}
		} else {
			INT	ra = sa + da - ( sa * da + 127 ) / 255;

			r = (UW)clamp255(ra) << 24;
			for ( sh = 0; sh < 24; sh += 8 ) {
				INT	sc = (INT)( ( s[i] >> sh ) & 0xFF ), dc = (INT)( ( d[i] >> sh ) & 0xFF );

				r |= (UW)clamp255(cmin(( blend1(mode, sc, dc, sa, da) + 127 ) / 255, ra)) << sh;
			}
		}
		d[i] = r;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- the paints */

LOCAL void paint( CTX *x, FT_OpaquePaint op, CONST MAT *m, CONST UB *clip, UW *dst, INT depth );

LOCAL UB *clip_and( CTX *x, CONST UB *clip, UB *mask )
{
	INT	i, n = x->w * x->h;

	if ( clip != NULL ) {
		for ( i = 0; i < n; i++ ) {
			mask[i] = (UB)div255((UW)mask[i] * clip[i]);
		}
	}
	return mask;
}

LOCAL void paint_child( CTX *x, FT_OpaquePaint op, CONST MAT *m, CONST MAT *t,
			CONST UB *clip, UW *dst, INT depth )
{
	MAT	c = then(m, t);

	paint(x, op, &c, clip, dst, depth + 1);
}

LOCAL void paint( CTX *x, FT_OpaquePaint op, CONST MAT *m, CONST UB *clip, UW *dst, INT depth )
{
	FT_Face		face = x->j->face;
	FT_COLR_Paint	p;
	MAT		t;
	SZ		n = (SZ)x->w * x->h;

	if ( x->err != E_OK ) {
		return;
	}
	if ( depth > PAINT_DEPTH || ++x->ops > PAINT_OPS ) {
		x->err = E_NOSPT;
		return;
	}
	if ( !FT_Get_Paint(face, op, &p) ) {
		x->err = E_NOSPT;
		return;
	}
	switch ( p.format ) {
	case FT_COLR_PAINTFORMAT_COLR_LAYERS: {
		FT_LayerIterator	it = p.u.colr_layers.layer_iterator;
		FT_OpaquePaint		lp;

		while ( x->err == E_OK && FT_Get_Paint_Layers(face, &it, &lp) ) {
			paint(x, lp, m, clip, dst, depth + 1);
		}
		break;
	}
	case FT_COLR_PAINTFORMAT_SOLID: {
		FILL	fl;

		fl.kind = FILL_SOLID;
		fl.colour = colour_of(x, p.u.solid.color.palette_index, p.u.solid.color.alpha);
		if ( fl.colour != 0 ) fill(x, &fl, clip, dst);
		break;
	}
	case FT_COLR_PAINTFORMAT_LINEAR_GRADIENT:
	case FT_COLR_PAINTFORMAT_RADIAL_GRADIENT:
	case FT_COLR_PAINTFORMAT_SWEEP_GRADIENT: {
		FILL	*fl = (FILL *)Kmalloc(sizeof(FILL));

		if ( fl == NULL ) {
			x->err = E_NOMEM;
			break;
		}
		if ( gradient(x, &p, m, fl) ) fill(x, fl, clip, dst);
		Kfree(fl);
		break;
	}
	case FT_COLR_PAINTFORMAT_GLYPH: {
		UB	*mask = (UB *)Kmalloc(n);

		if ( mask == NULL ) {
			x->err = E_NOMEM;
			break;
		}
		if ( shape_of(x, p.u.glyph.glyphID, m, mask) ) {
			paint(x, p.u.glyph.paint, m, clip_and(x, clip, mask), dst, depth + 1);
		}
		Kfree(mask);
		break;
	}
	case FT_COLR_PAINTFORMAT_COLR_GLYPH: {
		FT_OpaquePaint	gp;

		gp.p = NULL;
		gp.insert_root_transform = 0;
		if ( FT_Get_Color_Glyph_Paint(face, p.u.colr_glyph.glyphID, FT_COLOR_NO_ROOT_TRANSFORM, &gp) ) {
			paint(x, gp, m, clip, dst, depth + 1);
		}
		break;
	}
	case FT_COLR_PAINTFORMAT_TRANSFORM:
		t.a = p.u.transform.affine.xx;
		t.c = p.u.transform.affine.xy;
		t.e = p.u.transform.affine.dx;
		t.b = p.u.transform.affine.yx;
		t.d = p.u.transform.affine.yy;
		t.f = p.u.transform.affine.dy;
		paint_child(x, p.u.transform.paint, m, &t, clip, dst, depth);
		break;
	case FT_COLR_PAINTFORMAT_TRANSLATE:
		t = about(0x10000, 0, 0, 0x10000, 0, 0);
		t.e = p.u.translate.dx;
		t.f = p.u.translate.dy;
		paint_child(x, p.u.translate.paint, m, &t, clip, dst, depth);
		break;
	case FT_COLR_PAINTFORMAT_SCALE:
		t = about(p.u.scale.scale_x, 0, 0, p.u.scale.scale_y, p.u.scale.center_x, p.u.scale.center_y);
		paint_child(x, p.u.scale.paint, m, &t, clip, dst, depth);
		break;
	case FT_COLR_PAINTFORMAT_ROTATE: {
		FT_Angle	a = (FT_Angle)( p.u.rotate.angle * 180 );
		D		c = FT_Cos(a), s = FT_Sin(a);

		t = about(c, s, -s, c, p.u.rotate.center_x, p.u.rotate.center_y);
		paint_child(x, p.u.rotate.paint, m, &t, clip, dst, depth);
		break;
	}
	case FT_COLR_PAINTFORMAT_SKEW: {
		D	tx = FT_Tan((FT_Angle)( p.u.skew.x_skew_angle * 180 ));
		D	ty = FT_Tan((FT_Angle)( p.u.skew.y_skew_angle * 180 ));

		t = about(0x10000, ty, -tx, 0x10000, p.u.skew.center_x, p.u.skew.center_y);
		paint_child(x, p.u.skew.paint, m, &t, clip, dst, depth);
		break;
	}
	case FT_COLR_PAINTFORMAT_COMPOSITE: {
		UW	*bd = (UW *)Kmalloc(n * sizeof(UW));
		UW	*sr = (UW *)Kmalloc(n * sizeof(UW));
		SZ	i;

		if ( bd == NULL || sr == NULL ) {
			x->err = E_NOMEM;
		} else {
			knl_memset(bd, 0, n * sizeof(UW));
			knl_memset(sr, 0, n * sizeof(UW));
			paint(x, p.u.composite.backdrop_paint, m, clip, bd, depth + 1);
			paint(x, p.u.composite.source_paint, m, clip, sr, depth + 1);
			if ( x->err == E_OK && !compose((INT)p.u.composite.composite_mode, bd, sr, (INT)n) ) {
				x->err = E_NOSPT;
			}
			if ( x->err == E_OK ) {
				for ( i = 0; i < n; i++ ) {
					if ( bd[i] != 0 ) dst[i] = over(bd[i], dst[i]);
				}
			}
		}
		if ( bd != NULL ) Kfree(bd);
		if ( sr != NULL ) Kfree(sr);
		break;
	}
	default:
		x->err = E_NOSPT;
		break;
	}
}

/* ---------------------------------------------------------------- a glyph */

/* The matrix from the glyph's font units to pixels at the face's size, through the job */
LOCAL MAT root_of( CONST COLRJOB *j )
{
	D	sx = (D)j->face->size->metrics.x_scale >> 6;
	D	sy = (D)j->face->size->metrics.y_scale >> 6;
	MAT	m;

	m.a = mulx(j->m.xx, sx);
	m.c = mulx(j->m.xy, sy);
	m.b = mulx(j->m.yx, sx);
	m.d = mulx(j->m.yy, sy);
	m.e = (D)j->dx << 10;
	m.f = (D)j->dy << 10;
	return m;
}

/* A box in font units through m, as whole pixels: x0, y0 (bottom) to x1, y1 (top) */
LOCAL void box_px( CONST MAT *m, D xa, D ya, D xb, D yb, INT *b )
{
	D	xs[4] = { xa, xb, xa, xb }, ys[4] = { ya, ya, yb, yb };
	D	lo_x = 0, hi_x = 0, lo_y = 0, hi_y = 0;
	INT	i;

	for ( i = 0; i < 4; i++ ) {
		D	X = m->a * xs[i] + m->c * ys[i] + m->e;		/* 16.16: font units are whole */
		D	Y = m->b * xs[i] + m->d * ys[i] + m->f;

		if ( i == 0 || X < lo_x ) lo_x = X;
		if ( i == 0 || X > hi_x ) hi_x = X;
		if ( i == 0 || Y < lo_y ) lo_y = Y;
		if ( i == 0 || Y > hi_y ) hi_y = Y;
	}
	b[0] = (INT)( lo_x >> 16 );
	b[1] = (INT)( lo_y >> 16 );
	b[2] = (INT)( ( hi_x + 0xFFFF ) >> 16 );
	b[3] = (INT)( ( hi_y + 0xFFFF ) >> 16 );
}

/* The canvas made w by h around the box b (x0, y0, x1, y1) */
LOCAL ER canvas( CTX *x, CONST INT *b, COLRBMP *out )
{
	x->left = b[0] - 1;
	x->top = b[3] + 1;
	x->w = b[2] - b[0] + 2;
	x->h = b[3] - b[1] + 2;
	if ( x->w <= 0 || x->h <= 0 || (D)x->w * x->h > CANVAS_MAX ) {
		return E_NOSPT;
	}
	out->px = (UW *)Kmalloc((SZ)x->w * x->h * sizeof(UW));
	if ( out->px == NULL ) {
		return E_NOMEM;
	}
	knl_memset(out->px, 0, (SZ)x->w * x->h * sizeof(UW));
	out->left = x->left;
	out->top = x->top;
	out->w = x->w;
	out->h = x->h;
	return E_OK;
}

LOCAL ER draw_v1( CONST COLRJOB *j, FT_UInt gi, COLRBMP *out )
{
	CTX		x;
	MAT		m = root_of(j);
	FT_OpaquePaint	op;
	FT_ClipBox	cb;
	INT		b[4];
	ER		er;

	op.p = NULL;
	op.insert_root_transform = 0;
	if ( !FT_Get_Color_Glyph_Paint(j->face, gi, FT_COLOR_NO_ROOT_TRANSFORM, &op) ) {
		return E_NOEXS;
	}
	knl_memset(&x, 0, sizeof(x));
	x.j = j;
	if ( FT_Get_Color_Glyph_ClipBox(j->face, gi, &cb) ) {
		/* the clip box is at the face's size, in 26.6: through the job's own matrix */
		D	xs[4] = { cb.bottom_left.x, cb.top_left.x, cb.top_right.x, cb.bottom_right.x };
		D	ys[4] = { cb.bottom_left.y, cb.top_left.y, cb.top_right.y, cb.bottom_right.y };
		INT	i;

		for ( i = 0; i < 4; i++ ) {
			D	X = ( ( j->m.xx * xs[i] + j->m.xy * ys[i] ) >> 16 ) + j->dx;
			D	Y = ( ( j->m.yx * xs[i] + j->m.yy * ys[i] ) >> 16 ) + j->dy;
			INT	x0 = (INT)( X >> 6 ), y0 = (INT)( Y >> 6 );
			INT	x1 = (INT)( ( X + 63 ) >> 6 ), y1 = (INT)( ( Y + 63 ) >> 6 );

			if ( i == 0 || x0 < b[0] ) b[0] = x0;
			if ( i == 0 || y0 < b[1] ) b[1] = y0;
			if ( i == 0 || x1 > b[2] ) b[2] = x1;
			if ( i == 0 || y1 > b[3] ) b[3] = y1;
		}
	} else {
		box_px(&m, j->face->bbox.xMin, j->face->bbox.yMin, j->face->bbox.xMax, j->face->bbox.yMax, b);
	}
	er = canvas(&x, b, out);
	if ( er < E_OK ) {
		return er;
	}
	paint(&x, op, &m, NULL, out->px, 0);
	if ( x.err != E_OK ) {
		Kfree(out->px);
		out->px = NULL;
		return x.err;
	}
	return E_OK;
}

LOCAL ER draw_v0( CONST COLRJOB *j, FT_UInt gi, COLRBMP *out )
{
	CTX			x;
	MAT			m = root_of(j);
	FT_LayerIterator	it;
	FT_UInt			lg, ci;
	INT			b[4], n = 0;
	UB			*mask;
	ER			er;

	knl_memset(&x, 0, sizeof(x));
	x.j = j;
	/* the box of every layer's outline */
	it.p = NULL;
	while ( FT_Get_Color_Glyph_Layer(j->face, gi, &lg, &ci, &it) ) {
		FT_BBox	cb;
		INT	lb[4];

		if ( FT_Load_Glyph(j->face, lg, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0
		  || j->face->glyph->format != FT_GLYPH_FORMAT_OUTLINE
		  || j->face->glyph->outline.n_points == 0 ) {
			continue;
		}
		FT_Outline_Get_CBox(&j->face->glyph->outline, &cb);
		box_px(&m, cb.xMin, cb.yMin, cb.xMax, cb.yMax, lb);
		if ( n == 0 || lb[0] < b[0] ) b[0] = lb[0];
		if ( n == 0 || lb[1] < b[1] ) b[1] = lb[1];
		if ( n == 0 || lb[2] > b[2] ) b[2] = lb[2];
		if ( n == 0 || lb[3] > b[3] ) b[3] = lb[3];
		n++;
	}
	if ( n == 0 ) {
		return E_NOEXS;
	}
	er = canvas(&x, b, out);
	if ( er < E_OK ) {
		return er;
	}
	mask = (UB *)Kmalloc((SZ)x.w * x.h);
	if ( mask == NULL ) {
		Kfree(out->px);
		out->px = NULL;
		return E_NOMEM;
	}
	it.p = NULL;
	while ( FT_Get_Color_Glyph_Layer(j->face, gi, &lg, &ci, &it) ) {
		FILL	fl;

		fl.kind = FILL_SOLID;
		fl.colour = colour_of(&x, (FT_UInt16)ci, 0x4000);
		if ( fl.colour != 0 && shape_of(&x, lg, &m, mask) ) {
			fill(&x, &fl, mask, out->px);
		}
	}
	Kfree(mask);
	return E_OK;
}

EXPORT INT fn_colr_kind( FT_Face face, FT_UInt gi )
{
	FT_OpaquePaint		op;
	FT_LayerIterator	it;
	FT_UInt			lg, ci;

	if ( !FT_HAS_COLOR(face) ) {
		return COLR_NONE;
	}
	op.p = NULL;
	op.insert_root_transform = 0;
	if ( FT_Get_Color_Glyph_Paint(face, gi, FT_COLOR_NO_ROOT_TRANSFORM, &op) ) {
		return COLR_V1;
	}
	it.p = NULL;
	if ( FT_Get_Color_Glyph_Layer(face, gi, &lg, &ci, &it) ) {
		return COLR_V0;
	}
	return COLR_NONE;
}

EXPORT ER fn_colr_draw( CONST COLRJOB *j, FT_UInt gi, COLRBMP *out )
{
	ER	er = E_NOEXS;

	out->px = NULL;
	if ( j->v1 ) {
		er = draw_v1(j, gi, out);
		if ( er >= E_OK ) {
			return er;
		}
	}
	return draw_v0(j, gi, out);
}
