/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	httpchunk.h
 *	A chunked HTTP body put together (RFC 9112 7.1), for the programs
 *	that speak HTTP over their own sockets and for the kernel's tests.
 *	It is a header so that each takes it without a library of its own;
 *	it uses nothing but the C language.
 */

#ifndef __TS_HTTPCHUNK_H__
#define __TS_HTTPCHUNK_H__

static inline int ts_http_hexval( unsigned char c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

/*
 * The n bytes of a chunked body at b put together in place: each chunk
 * a size of hex digits, extensions up to CR LF, the bytes and CR LF, to
 * a chunk of size 0 (what trails it is not looked at). Answers the
 * length of the body, or -1 when it is not a whole one: a size with no
 * digits, a line without its CR LF, a chunk past the end or without its
 * CR LF, or no last chunk. A size is read unsigned and is never let
 * grow past what is left of the body, so it cannot wrap round however
 * many digits it has.
 */
static inline long ts_http_unchunk( unsigned char *b, long n )
{
	long	in = 0, out = 0, i;

	if ( b == 0 || n < 0 ) return -1;
	for ( ;; ) {
		unsigned long	size = 0;
		int		d, digits = 0;

		while ( in < n && ( d = ts_http_hexval(b[in]) ) >= 0 ) {
			if ( size > ( (unsigned long)n >> 4 ) ) return -1;	/* more than the body holds */
			size = size * 16 + (unsigned long)d;
			in++;
			digits++;
		}
		if ( digits == 0 ) return -1;
		while ( in < n && b[in] != '\n' ) in++;			/* the extensions */
		if ( in >= n || b[in - 1] != '\r' ) return -1;
		in++;
		if ( size == 0 ) break;
		if ( n - in < 2 || size > (unsigned long)( n - in - 2 ) ) return -1;
		for ( i = 0; i < (long)size; i++ ) b[out + i] = b[in + i];	/* out <= in */
		out += (long)size;
		in += (long)size;
		if ( b[in] != '\r' || b[in + 1] != '\n' ) return -1;
		in += 2;
	}
	return out;
}

#endif /* __TS_HTTPCHUNK_H__ */
