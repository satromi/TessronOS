/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	figgeom.c
 *	The geometry of a figure's shapes (design 17.13)
 *
 *	Every shape comes down to an outline: a run of points, open or
 *	closed. Filling is filling the outline and a line is the outline
 *	drawn, whatever the shape was -- a rectangle with rounded corners,
 *	a sector, a chord, a piece of an ellipse, a curve through points,
 *	and any of them turned round. One way of drawing means one way of
 *	being right.
 *
 *	There is no floating point here. An angle is in 4096ths of a turn,
 *	a sine is in 16384ths (tad_trig.c).
 */

#include <ts/tvport.h>
#include <ts/dp.h>
#include <ts/tad.h>
#include <ts/tadview.h>

/* ---------------------------------------------------------------- numbers */

EXPORT D tv_isqrt( D v )
{
	D	r = 0, b = (D)1 << 60;

	if ( v <= 0 ) {
		return 0;
	}
	while ( b > v ) {
		b >>= 2;
	}
	while ( b != 0 ) {
		if ( v >= r + b ) {
			v -= r + b;
			r = ( r >> 1 ) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}

	return r;
}

/* ---------------------------------------------------------------- outlines */

/*
 * A point of an ellipse centred at (cx, cy) -- in 16ths of a pixel --
 * with radii rx, ry, at parameter a, the whole turned by rot (4096ths),
 * in whole pixels.
 */
LOCAL void ell_pt( D cx, D cy, D rx, D ry, INT a, INT rot, T_DPPOINT *p )
{
	D	x = rx * tv_cos(a) / 16384, y = ry * tv_sin(a) / 16384;
	D	c = tv_cos(rot), s = tv_sin(rot);
	D	X = cx + ( x * c - y * s ) / 16384;
	D	Y = cy + ( x * s + y * c ) / 16384;

	p->x = (INT)( ( X + 8 ) >> 4 );
	p->y = (INT)( ( Y + 8 ) >> 4 );
}

/* How many points a piece of an ellipse of these radii needs, per turn */
LOCAL INT ell_steps( D rx, D ry )
{
	D	r = ( rx > ry ) ? rx : ry;
	INT	n = (INT)( r / 16 );		/* about one point every six pixels */

	if ( n < 16 )  n = 16;
	if ( n > 256 ) n = 256;

	return n;
}

EXPORT INT tv_arc_points( T_DPPOINT *out, INT max, D cx, D cy, D rx, D ry,
			  INT a0, INT a1, INT rot )
{
	INT	n, i, span, steps;

	span = ( a1 - a0 ) & 4095;
	if ( a1 != a0 && span == 0 ) {
		span = 4096;
	}
	if ( a0 == 0 && a1 == 4096 ) {
		span = 4096;
	}
	steps = ell_steps(rx, ry) * span / 4096;
	if ( steps < 2 ) steps = 2;
	if ( steps > max - 1 ) steps = max - 1;
	n = 0;
	for ( i = 0; i <= steps && n < max; i++ ) {
		ell_pt(cx, cy, rx, ry, a0 + span * i / steps, rot, &out[n++]);
	}

	return n;
}

/* The points turned by rot (4096ths) about (cx, cy), in 16ths of a pixel */
EXPORT void tv_turn_points( T_DPPOINT *p, INT n, D cx, D cy, INT rot )
{
	D	c = tv_cos(rot), s = tv_sin(rot);
	INT	i;

	if ( ( rot & 4095 ) == 0 ) {
		return;
	}
	for ( i = 0; i < n; i++ ) {
		D	x = (D)p[i].x * 16 - cx, y = (D)p[i].y * 16 - cy;
		D	X = cx + ( x * c - y * s ) / 16384;
		D	Y = cy + ( x * s + y * c ) / 16384;

		p[i].x = (INT)( ( X + 8 ) >> 4 );
		p[i].y = (INT)( ( Y + 8 ) >> 4 );
	}
}

/* A rectangle with corners of radius rh across and rv down */
LOCAL INT round_rect( T_DPPOINT *out, INT max, CONST T_DPRECT *r, INT rh, INT rv )
{
	D	l = (D)r->left * 16, t = (D)r->top * 16;
	D	R = (D)r->right * 16, B = (D)r->bottom * 16;
	D	h = (D)rh * 16, v = (D)rv * 16;
	INT	n = 0, q = max / 4;

	if ( h > ( R - l ) / 2 ) h = ( R - l ) / 2;
	if ( v > ( B - t ) / 2 ) v = ( B - t ) / 2;
	if ( h <= 0 || v <= 0 ) {
		if ( max < 4 ) {
			return 0;
		}
		out[0].x = r->left;   out[0].y = r->top;
		out[1].x = r->right;  out[1].y = r->top;
		out[2].x = r->right;  out[2].y = r->bottom;
		out[3].x = r->left;   out[3].y = r->bottom;
		return 4;
	}
	n += tv_arc_points(out + n, q, R - h, t + v, h, v, 3072, 4096, 0);
	n += tv_arc_points(out + n, q, R - h, B - v, h, v, 0, 1024, 0);
	n += tv_arc_points(out + n, q, l + h, B - v, h, v, 1024, 2048, 0);
	n += tv_arc_points(out + n, q, l + h, t + v, h, v, 2048, 3072, 0);

	return n;
}

/*
 * A curve through points, the way it is drawn by hand: a quadratic
 * piece from the middle of each segment to the middle of the next,
 * bending at the point between.
 */
LOCAL INT quad_to( T_DPPOINT *out, INT n, INT max, D x0, D y0, D cx, D cy,
		   D x1, D y1 )
{
	INT	i;

	for ( i = 1; i <= 8 && n < max; i++ ) {
		D	t = i, u = 8 - i;
		D	x = ( u * u * x0 + 2 * u * t * cx + t * t * x1 ) / 64;
		D	y = ( u * u * y0 + 2 * u * t * cy + t * t * y1 ) / 64;

		out[n].x = (INT)x;
		out[n].y = (INT)y;
		n++;
	}

	return n;
}

EXPORT INT tv_curve_points( T_DPPOINT *out, INT max, CONST T_DPPOINT *p, INT np )
{
	INT	i, n = 0;

	if ( np <= 0 || max <= 0 ) {
		return 0;
	}
	out[n++] = p[0];
	if ( np <= 2 ) {
		if ( np == 2 && n < max ) {
			out[n++] = p[1];
		}
		return n;
	}
	{
		D	x = p[0].x, y = p[0].y;

		for ( i = 1; i < np - 2; i++ ) {
			D	xc = ( (D)p[i].x + p[i + 1].x ) / 2;
			D	yc = ( (D)p[i].y + p[i + 1].y ) / 2;

			n = quad_to(out, n, max, x, y, p[i].x, p[i].y, xc, yc);
			x = xc;
			y = yc;
		}
		n = quad_to(out, n, max, x, y, p[np - 2].x, p[np - 2].y,
			    p[np - 1].x, p[np - 1].y);
	}

	return n;
}

/* A cubic from (x0, y0) to (x3, y3) pulled by two points between */
EXPORT INT tv_bezier_points( T_DPPOINT *out, INT max, D x0, D y0, D x1, D y1,
			     D x2, D y2, D x3, D y3 )
{
	INT	i, n = 0, steps = 24;

	for ( i = 0; i <= steps && n < max; i++ ) {
		D	t = i, u = steps - i, s3 = (D)steps * steps * steps;

		out[n].x = (INT)( ( u * u * u * x0 + 3 * u * u * t * x1
				  + 3 * u * t * t * x2 + t * t * t * x3 ) / s3 );
		out[n].y = (INT)( ( u * u * u * y0 + 3 * u * u * t * y1
				  + 3 * u * t * t * y2 + t * t * t * y3 ) / s3 );
		n++;
	}

	return n;
}

/*
 * The outline of a shape, in the figure's pixels: the points, and
 * whether the last joins back to the first. 0 points for a shape that
 * is not drawn as an outline (a virtual object, a picture, a text).
 */
EXPORT INT tv_shape_outline( CONST T_TVSHAPE *s, T_DPPOINT *out, INT max,
			     BOOL *p_closed )
{
	INT	n = 0;
	D	cx, cy, rx, ry;

	*p_closed = TRUE;
	switch ( s->kind ) {
	case TV_SH_RECT:
		n = round_rect(out, max, &s->r, s->rad_h, s->rad_v);
		break;
	case TV_SH_ELLIPSE:
	case TV_SH_ARC:
	case TV_SH_CHORD:
	case TV_SH_EARC:
		cx = ( (D)s->r.left + s->r.right ) * 8;
		cy = ( (D)s->r.top + s->r.bottom ) * 8;
		rx = ( (D)s->r.right - s->r.left ) * 8;
		ry = ( (D)s->r.bottom - s->r.top ) * 8;
		if ( s->kind == TV_SH_ELLIPSE ) {
			n = tv_arc_points(out, max, cx, cy, rx, ry, 0, 4096,
					  s->angle);
			if ( n > 1 ) n--;	/* the last is the first again */
			break;
		}
		if ( s->kind == TV_SH_ARC && max > 2 ) {
			/* a sector: the middle, then round the arc */
			T_DPPOINT	c;

			c.x = (INT)( ( cx + 8 ) >> 4 );
			c.y = (INT)( ( cy + 8 ) >> 4 );
			out[0] = c;
			n = 1 + tv_arc_points(out + 1, max - 1, cx, cy, rx, ry,
					      s->a0, s->a1, s->angle);
			break;
		}
		n = tv_arc_points(out, max, cx, cy, rx, ry, s->a0, s->a1, s->angle);
		*p_closed = (BOOL)( s->kind == TV_SH_CHORD );
		break;
	case TV_SH_POLY:
	case TV_SH_LINE:
	case TV_SH_CURVE:
		if ( s->kind == TV_SH_CURVE ) {
			n = tv_curve_points(out, max, s->pt, s->npt);
			*p_closed = s->closed;
		} else {
			for ( n = 0; n < s->npt && n < max; n++ ) {
				out[n] = s->pt[n];
			}
			*p_closed = (BOOL)( s->kind == TV_SH_POLY );
		}
		break;
	default:
		return 0;
	}
	if ( s->rot != 0 && s->kind != TV_SH_ELLIPSE && s->kind != TV_SH_ARC
	  && s->kind != TV_SH_CHORD && s->kind != TV_SH_EARC ) {
		/* turned about the middle of its box */
		tv_turn_points(out, n, ( (D)s->r.left + s->r.right ) * 8,
			       ( (D)s->r.top + s->r.bottom ) * 8, s->rot * 4096 / 360);
	}

	return n;
}

/* ---------------------------------------------------------------- stroking */

/* The dashes of each kind of line: lengths on, off, on, off ... ; 0 ends */
LOCAL CONST UB	dash_of[6][8] = {
	{ 0 },				/* 実線 */
	{ 6, 3, 0 },			/* 破線 */
	{ 2, 2, 0 },			/* 点線 */
	{ 8, 3, 2, 3, 0 },		/* 一点鎖線 */
	{ 8, 3, 2, 3, 2, 3, 0 },	/* 二点鎖線 */
	{ 12, 4, 0 }			/* 長破線 */
};

/*
 * An outline drawn as a line 'w' wide of kind 'type', the dashes
 * carried on from one segment to the next so that a curve made of many
 * short pieces is dashed as a whole. The lengths of the dashes grow
 * with the width, as a thicker pen's do.
 */
EXPORT void tv_stroke( INT gid, CONST T_DPPOINT *p, INT n, BOOL closed, INT w,
		       UINT type, CONST T_DPPAT *pat )
{
	tv_stroke_dash(gid, p, n, closed, w, dash_of[( type < 6 ) ? type : 0], pat);
}

EXPORT void tv_stroke_dash( INT gid, CONST T_DPPOINT *p, INT n, BOOL closed, INT w,
			    CONST UB *dash, CONST T_DPPAT *pat )
{
	INT		i, seg = 0, left, scale = ( w > 1 ) ? w : 1;
	BOOL		on = TRUE;

	if ( n < 2 || w <= 0 ) {
		return;
	}
	if ( dash[0] == 0 ) {
		dp_draw_poly(gid, p, n, closed, w, DP_LINE_SOLID, pat);
		return;
	}
	left = dash[0] * scale * 16;
	for ( i = 0; i < n - 1 + ( closed ? 1 : 0 ); i++ ) {
		CONST T_DPPOINT	*a = &p[i], *b = &p[( i + 1 ) % n];
		D		dx = (D)( b->x - a->x ) * 16, dy = (D)( b->y - a->y ) * 16;
		D		len = tv_isqrt(dx * dx + dy * dy), done = 0;

		while ( done < len ) {
			D	step = len - done;

			if ( step > left ) {
				step = left;
			}
			if ( on ) {
				INT	x0 = a->x + (INT)( dx * done / len / 16 );
				INT	y0 = a->y + (INT)( dy * done / len / 16 );
				INT	x1 = a->x + (INT)( dx * ( done + step ) / len / 16 );
				INT	y1 = a->y + (INT)( dy * ( done + step ) / len / 16 );

				dp_line_wide(gid, x0, y0, x1, y1, w, DP_LINE_SOLID, pat);
			}
			done += step;
			left -= (INT)step;
			if ( left <= 0 ) {
				seg++;
				if ( dash[seg] == 0 ) {
					seg = 0;
				}
				on = (BOOL)( ( seg & 1 ) == 0 );
				left = dash[seg] * scale * 16;
			}
		}
	}
}

/* ---------------------------------------------------------------- joined lines */

/* The shape at a place among the figure's elements, or NULL */
EXPORT CONST T_TVSHAPE *tv_fig_place( CONST T_TVFIG *f, INT place )
{
	INT	i;

	for ( i = 0; place >= 0 && i < f->nsh; i++ ) {
		if ( f->sh[i].place == place && f->sh[i].kind != TV_SH_GROUP ) {
			return &f->sh[i];
		}
	}

	return NULL;
}

/*
 * One of the points a line may be joined to on a shape, and which way
 * the shape faces there (in 16384ths). A box has eight: the middle of
 * the top, then round the way a clock goes, corners and middles in
 * turn; an ellipse eight, every eighth of a turn from the right; a
 * polygon its corners, then the middles of its sides.
 */
EXPORT BOOL tv_connector( CONST T_TVSHAPE *s, INT k, T_DPPOINT *p,
			  T_DPPOINT *dir )
{
	LOCAL CONST INT	bx[8] = { 1, 2, 2, 2, 1, 0, 0, 0 };
	LOCAL CONST INT	by[8] = { 0, 0, 1, 2, 2, 2, 1, 0 };
	INT		l = s->r.left, t = s->r.top, r = s->r.right, b = s->r.bottom;

	switch ( s->kind ) {
	case TV_SH_ELLIPSE: {
		D	cx = ( (D)l + r ) * 8, cy = ( (D)t + b ) * 8;
		D	rx = ( (D)r - l ) * 8, ry = ( (D)b - t ) * 8;
		T_DPPOINT	q[2];

		if ( k < 0 || k > 7 ) {
			return FALSE;
		}
		(void)tv_arc_points(q, 2, cx, cy, rx, ry, k * 512, k * 512, s->angle);
		*p = q[0];
		dir->x = tv_cos(k * 512);
		dir->y = tv_sin(k * 512);
		return TRUE;
	}
	case TV_SH_POLY: {
		INT	n = s->npt;

		if ( n < 2 || k < 0 || k >= 2 * n ) {
			return FALSE;
		}
		if ( k < n ) {
			*p = s->pt[k];
		} else {
			p->x = ( s->pt[k - n].x + s->pt[( k - n + 1 ) % n].x ) / 2;
			p->y = ( s->pt[k - n].y + s->pt[( k - n + 1 ) % n].y ) / 2;
		}
		/* facing out from the middle of the box */
		dir->x = p->x - ( l + r ) / 2;
		dir->y = p->y - ( t + b ) / 2;
		return TRUE;
	}
	default:
		if ( k < 0 || k > 7 ) {
			return FALSE;
		}
		p->x = ( bx[k] == 0 ) ? l : ( bx[k] == 2 ) ? r : ( l + r ) / 2;
		p->y = ( by[k] == 0 ) ? t : ( by[k] == 2 ) ? b : ( t + b ) / 2;
		dir->x = ( bx[k] - 1 ) * 16384;
		dir->y = ( by[k] - 1 ) * 16384;
		return TRUE;
	}
}

/*
 * The path of a line: its points, with each end joined to a shape put
 * where that shape's point now is; and with both ends joined, bent at
 * right angles or curved away from each shape, as the line says.
 */
EXPORT INT tv_line_path( CONST T_TVFIG *f, CONST T_TVSHAPE *s, T_DPPOINT *out,
			 INT max )
{
	CONST T_TVSHAPE	*a = NULL, *b = NULL;
	T_DPPOINT	pa, pb, da, db;
	INT		n, k;
	BOOL		ja = FALSE, jb = FALSE;

	if ( s->npt < 2 || max < 2 ) {
		return 0;
	}
	for ( n = 0; n < s->npt && n < max; n++ ) {
		out[n] = s->pt[n];
	}
	if ( s->kind != TV_SH_LINE ) {
		return n;
	}
	if ( s->c0_shape >= 0 ) {
		a = tv_fig_place(f, s->c0_shape);
		ja = (BOOL)( a != NULL && a != s
			  && tv_connector(a, s->c0_point, &pa, &da) );
	}
	if ( s->c1_shape >= 0 ) {
		b = tv_fig_place(f, s->c1_shape);
		jb = (BOOL)( b != NULL && b != s
			  && tv_connector(b, s->c1_point, &pb, &db) );
	}
	if ( ja ) out[0] = pa;
	if ( jb ) out[n - 1] = pb;
	if ( !ja || !jb || s->conn == TV_CONN_STRAIGHT || n != 2 ) {
		return n;
	}
	if ( s->conn == TV_CONN_ELBOW ) {
		/* out along the first shape's side, across, and in */
		INT	mx = ( pa.x + pb.x ) / 2, my = ( pa.y + pb.y ) / 2;
		BOOL	up = (BOOL)( ( da.y < 0 ? -da.y : da.y ) > ( da.x < 0 ? -da.x : da.x ) );

		if ( max < 4 ) {
			return n;
		}
		out[0] = pa;
		if ( up ) {
			out[1].x = pa.x;  out[1].y = my;
			out[2].x = pb.x;  out[2].y = my;
		} else {
			out[1].x = mx;  out[1].y = pa.y;
			out[2].x = mx;  out[2].y = pb.y;
		}
		out[3] = pb;
		return 4;
	}
	/* curved: pulled out from each shape a quarter of the way along */
	{
		D	dx = (D)pb.x - pa.x, dy = (D)pb.y - pa.y;
		D	dist = tv_isqrt(dx * dx + dy * dy) / 4;
		D	la = tv_isqrt((D)da.x * da.x + (D)da.y * da.y);
		D	lb = tv_isqrt((D)db.x * db.x + (D)db.y * db.y);
		D	c1x = pa.x, c1y = pa.y, c2x = pb.x, c2y = pb.y;

		if ( la > 0 ) {
			c1x += da.x * dist / la;
			c1y += da.y * dist / la;
		}
		if ( lb > 0 ) {
			c2x += db.x * dist / lb;
			c2y += db.y * dist / lb;
		}
		k = tv_bezier_points(out, max, pa.x, pa.y, c1x, c1y, c2x, c2y,
				     pb.x, pb.y);
	}

	return k;
}
