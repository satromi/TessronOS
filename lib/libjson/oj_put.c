/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	oj_put.c
 *	Text and JSON written into a buffer: the records that are made when
 *	they are read, of the object layer, the managers and the drivers
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/uuid.h>
#include "oj_put.h"

EXPORT INT knl_oj_put( UB *out, INT pos, INT max, CONST char *s )
{
	if ( pos < 0 ) {
		return -1;
	}
	while ( *s != 0 ) {
		if ( pos + 1 >= max ) {
			return -1;
		}
		out[pos++] = (UB)*s++;
	}
	out[pos] = 0;
	return pos;
}

EXPORT INT knl_oj_put_str( UB *out, INT pos, INT max, CONST UB *s )
{
	CONST char	*hex = "0123456789abcdef";

	pos = knl_oj_put(out, pos, max, "\"");
	for ( ; pos >= 0 && *s != 0; s++ ) {
		UB	c = *s;

		if ( c == '"' || c == '\\' ) {
			if ( pos + 2 >= max ) return -1;
			out[pos++] = '\\';
			out[pos++] = c;
		} else if ( c < 0x20 ) {
			if ( pos + 6 >= max ) return -1;
			out[pos++] = '\\';  out[pos++] = 'u';
			out[pos++] = '0';   out[pos++] = '0';
			out[pos++] = (UB)hex[c >> 4];
			out[pos++] = (UB)hex[c & 15];
		} else {
			if ( pos + 1 >= max ) return -1;
			out[pos++] = c;
		}
	}
	return knl_oj_put(out, pos, max, "\"");
}

EXPORT INT knl_oj_put_num( UB *out, INT pos, INT max, D v )
{
	char	t[24];
	INT	n = 0;
	BOOL	neg = (BOOL)( v < 0 );
	UD	u = neg ? (UD)-v : (UD)v;

	do {
		t[n++] = (char)( '0' + u % 10 );
		u /= 10;
	} while ( u > 0 );
	if ( neg ) {
		t[n++] = '-';
	}
	while ( n > 0 && pos >= 0 ) {
		char	one[2] = { t[--n], 0 };

		pos = knl_oj_put(out, pos, max, one);
	}
	return pos;
}

EXPORT INT knl_oj_put_uuid( UB *out, INT pos, INT max, CONST TS_UUID *u )
{
	char	s[TS_UUID_STRLEN + 1];

	if ( ts_uuid_to_str(u, s, sizeof(s)) < E_OK ) {
		return -1;
	}
	return knl_oj_put_str(out, pos, max, (CONST UB *)s);
}

EXPORT INT knl_oj_put_line( UB *out, INT pos, INT max, CONST char *key, CONST char *val )
{
	pos = knl_oj_put(out, pos, max, key);
	pos = knl_oj_put(out, pos, max, "\t");
	pos = knl_oj_put(out, pos, max, val);
	return knl_oj_put(out, pos, max, "\n");
}

EXPORT INT knl_oj_put_line_num( UB *out, INT pos, INT max, CONST char *key, D v )
{
	pos = knl_oj_put(out, pos, max, key);
	pos = knl_oj_put(out, pos, max, "\t");
	pos = knl_oj_put_num(out, pos, max, v);
	return knl_oj_put(out, pos, max, "\n");
}

/* ---------------------------------------------------------------- a text made as large as it needs */

/*
 * The text fn makes, in a buffer as large as it needs: fn is called with
 * OJ_MAKE_FIRST bytes, and again with twice as many each time it answers
 * -1 (the knl_oj_put of a buffer too small), up to OJ_MAKE_LIMIT. Another
 * negative answer is an error and is passed on. Answers the length, with
 * the buffer in *p_buf (the caller Kfrees it), or an error.
 */
#define OJ_MAKE_FIRST	4096
#define OJ_MAKE_LIMIT	( 16 * 1024 * 1024 )

EXPORT INT knl_oj_make( OJ_MAKE fn, void *ctx, UB **p_buf )
{
	INT	max = OJ_MAKE_FIRST, n;
	UB	*t;

	*p_buf = NULL;
	for ( ;; ) {
		t = (UB *)Kmalloc((SZ)max);
		if ( t == NULL ) {
			return E_NOMEM;
		}
		n = fn(ctx, t, max);
		if ( n != -1 ) {
			break;
		}
		Kfree(t);
		if ( max >= OJ_MAKE_LIMIT ) {
			return E_LIMIT;
		}
		max *= 2;
	}
	if ( n < 0 ) {
		Kfree(t);
		return n;
	}
	*p_buf = t;
	return n;
}

/* Bytes off.. of the text fn makes, as a record is read: E_OK, or the error it made */
EXPORT ER knl_oj_make_rea( OJ_MAKE fn, void *ctx, D off, void *buf, SZ size, SZ *p_asize )
{
	UB	*t;
	INT	len;
	SZ	n = 0;

	if ( off < 0 || size < 0 ) {
		return E_PAR;
	}
	len = knl_oj_make(fn, ctx, &t);
	if ( len < 0 ) {
		return (ER)len;
	}
	if ( off < len ) {
		n = (SZ)( len - off );
		if ( n > size ) n = size;
		knl_memcpy(buf, t + off, (INT)n);
	}
	Kfree(t);
	if ( p_asize != NULL ) *p_asize = n;
	return E_OK;
}

/* The length of the text fn makes, 0 when it cannot be made */
EXPORT UD knl_oj_make_len( OJ_MAKE fn, void *ctx )
{
	UB	*t;
	INT	len = knl_oj_make(fn, ctx, &t);

	if ( len < 0 ) {
		return 0;
	}
	Kfree(t);
	return (UD)len;
}
