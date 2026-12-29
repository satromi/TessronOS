/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bytes.h
 *	Small operations on bytes that the kernel, the libraries and the
 *	programs share: integers of a fixed byte order at any address, a
 *	hexadecimal digit, a code point written in UTF-8, and UUIDs
 *	compared
 *
 *	Everything here is inline and calls nothing, so it is used in any
 *	context, before the system is up and in an interrupt handler too.
 */

#ifndef __TS_BYTES_H__
#define __TS_BYTES_H__

#include <ts/uuid.h>

/* Little endian, at any address */
static __inline__ UH ts_get_le16( CONST UB *p )
{
	return (UH)( p[0] | ( p[1] << 8 ) );
}

static __inline__ UW ts_get_le32( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

static __inline__ UD ts_get_le64( CONST UB *p )
{
	return (UD)ts_get_le32(p) | ( (UD)ts_get_le32(p + 4) << 32 );
}

static __inline__ void ts_put_le16( UB *p, UH v )
{
	p[0] = (UB)v;
	p[1] = (UB)( v >> 8 );
}

static __inline__ void ts_put_le32( UB *p, UW v )
{
	p[0] = (UB)v;
	p[1] = (UB)( v >> 8 );
	p[2] = (UB)( v >> 16 );
	p[3] = (UB)( v >> 24 );
}

static __inline__ void ts_put_le64( UB *p, UD v )
{
	ts_put_le32(p, (UW)v);
	ts_put_le32(p + 4, (UW)( v >> 32 ));
}

/* Big endian, at any address */
static __inline__ UH ts_get_be16( CONST UB *p )
{
	return (UH)( ( p[0] << 8 ) | p[1] );
}

static __inline__ UW ts_get_be32( CONST UB *p )
{
	return ( (UW)p[0] << 24 ) | ( (UW)p[1] << 16 ) | ( (UW)p[2] << 8 ) | (UW)p[3];
}

static __inline__ UD ts_get_be64( CONST UB *p )
{
	return ( (UD)ts_get_be32(p) << 32 ) | (UD)ts_get_be32(p + 4);
}

static __inline__ void ts_put_be16( UB *p, UH v )
{
	p[0] = (UB)( v >> 8 );
	p[1] = (UB)v;
}

static __inline__ void ts_put_be32( UB *p, UW v )
{
	p[0] = (UB)( v >> 24 );
	p[1] = (UB)( v >> 16 );
	p[2] = (UB)( v >> 8 );
	p[3] = (UB)v;
}

static __inline__ void ts_put_be64( UB *p, UD v )
{
	ts_put_be32(p, (UW)( v >> 32 ));
	ts_put_be32(p + 4, (UW)v);
}

/* The value of a hexadecimal digit of either case; -1 for any other character */
static __inline__ INT ts_hexval( INT c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

/*
 * A code point in UTF-8 into out, which has room for 4 bytes; answers
 * the bytes written, with no NUL after them. The code point is written
 * as it is: one that UTF-8 does not allow (a surrogate, one above
 * 0x10FFFF) is for the caller to replace first.
 */
static __inline__ INT ts_utf8_put( UB *out, UW c )
{
	if ( c < 0x80 ) {
		out[0] = (UB)c;
		return 1;
	}
	if ( c < 0x800 ) {
		out[0] = (UB)( 0xC0 | ( c >> 6 ) );
		out[1] = (UB)( 0x80 | ( c & 0x3F ) );
		return 2;
	}
	if ( c < 0x10000 ) {
		out[0] = (UB)( 0xE0 | ( c >> 12 ) );
		out[1] = (UB)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
		out[2] = (UB)( 0x80 | ( c & 0x3F ) );
		return 3;
	}
	out[0] = (UB)( 0xF0 | ( ( c >> 18 ) & 7 ) );
	out[1] = (UB)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
	out[2] = (UB)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
	out[3] = (UB)( 0x80 | ( c & 0x3F ) );
	return 4;
}

/* Two UUIDs the same; the order of two is ts_uuid_cmp */
static __inline__ BOOL ts_uuid_same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( a->d.hi == b->d.hi && a->d.lo == b->d.lo );
}

/* All bytes 0: no UUID */
static __inline__ BOOL ts_uuid_is_zero( CONST TS_UUID *u )
{
	return (BOOL)( u->d.hi == 0 && u->d.lo == 0 );
}

#endif /* __TS_BYTES_H__ */
