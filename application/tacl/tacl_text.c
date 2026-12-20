/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_text.c
 *	TACL: text in the encodings a script reads and writes, to and from
 *	UTF-8 (docs/design/11-desktop.md 11.35.2) -- TextDecoder of
 *	utf-8, shift_jis, euc-jp and TRON code, and the encode of btron:text
 *
 *	The decoders follow the WHATWG Encoding Standard's algorithms: which
 *	bytes begin a sequence, which may follow, and what an error is -- a
 *	byte that cannot begin one, a sequence with no character, the input
 *	ending inside one. An error becomes U+FFFD, or ends the decoding when
 *	fatal is asked; an ASCII byte that broke a sequence is read again on
 *	its own, as the standard puts it back. The characters themselves are
 *	the system's: JIS X 0208 with the Windows code page's rows, and JIS X
 *	0212 when it is linked, from lib/libtxc, the same table the system
 *	reads Japanese files with; TRON code from lib/libbpk's table of the
 *	TRON planes.
 *
 *	With stream, an incomplete sequence at the end is left unread (*used
 *	short of n), for the caller to give again before the next bytes, and
 *	*state keeps what TRON code's plane switches left (0 at the start).
 */

#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/txc.h>
#include <ts/bpk.h>
#include "tacl_host.h"

#define REPL		0xFFFD

typedef struct {
	unsigned char	*b;
	long		n, cap;
	int		nomem;
} TXBUF;

static void tx_put( TXBUF *t, const void *s, long n )
{
	if ( t->nomem || n <= 0 ) return;
	if ( t->n + n + 1 > t->cap ) {
		long		cap = ( t->cap > 0 ) ? t->cap * 2 : 256;
		unsigned char	*nb;

		while ( cap < t->n + n + 1 ) cap *= 2;
		nb = (unsigned char *)realloc(t->b, (size_t)cap);
		if ( nb == NULL ) {
			t->nomem = 1;
			return;
		}
		t->b = nb;
		t->cap = cap;
	}
	memcpy(t->b + t->n, s, (size_t)n);
	t->n += n;
	t->b[t->n] = 0;
}

static void tx_cp( TXBUF *t, unsigned cp )
{
	UB	u[4];

	tx_put(t, u, txc_utf8_put((INT)cp, u));
}

/* The character of a whole multibyte sequence by the system's table: 0 none */
static unsigned tx_char( int enc, const unsigned char *s, int n )
{
	UB	out[16];
	INT	bad = 0, c = -1;
	SZ	m = txc_to_utf8(enc, s, n, out, sizeof(out), &bad);

	if ( bad != 0 || m <= 0 || m >= (SZ)sizeof(out) ) return 0;
	if ( txc_utf8_get(out, m, &c) != (INT)m || c <= 0 ) return 0;
	return (unsigned)c;
}

/* ---------------------------------------------------------------- the decoders */

/*
 * One step of a decoder at s (n bytes left): the bytes it takes, *cp the
 * character or -1 for an error; 0 when the bytes end inside a sequence
 * (an error at the end of the input, or bytes kept back with stream)
 */
typedef long (*TXSTEP)( const unsigned char *s, long n, long *cp );

static long dec_utf8( const unsigned char *s, long n, long *cp )
{
	unsigned	c = s[0], lo = 0x80, hi = 0xBF;
	long		need, i;

	if ( c < 0x80 ) {
		*cp = c;
		return 1;
	}
	if ( c >= 0xC2 && c <= 0xDF ) {
		need = 1;
		c &= 0x1F;
	} else if ( c >= 0xE0 && c <= 0xEF ) {
		if ( c == 0xE0 ) lo = 0xA0;
		if ( c == 0xED ) hi = 0x9F;
		need = 2;
		c &= 0x0F;
	} else if ( c >= 0xF0 && c <= 0xF4 ) {
		if ( c == 0xF0 ) lo = 0x90;
		if ( c == 0xF4 ) hi = 0x8F;
		need = 3;
		c &= 0x07;
	} else {
		*cp = -1;
		return 1;
	}
	for ( i = 1; i <= need; i++ ) {
		if ( i >= n ) return 0;
		if ( s[i] < lo || s[i] > hi ) {
			*cp = -1;		/* the byte that broke it is read again */
			return i;
		}
		lo = 0x80;
		hi = 0xBF;
		c = ( c << 6 ) | ( s[i] & 0x3F );
	}
	*cp = c;
	return need + 1;
}

static long dec_sjis( const unsigned char *s, long n, long *cp )
{
	unsigned	b = s[0], t, lo, off;
	long		p;

	if ( b <= 0x80 ) {
		*cp = b;
		return 1;
	}
	if ( b >= 0xA1 && b <= 0xDF ) {
		*cp = 0xFF61 - 0xA1 + b;
		return 1;
	}
	if ( !( ( b >= 0x81 && b <= 0x9F ) || ( b >= 0xE0 && b <= 0xFC ) ) ) {
		*cp = -1;
		return 1;
	}
	if ( n < 2 ) return 0;
	t = s[1];
	off = ( t < 0x7F ) ? 0x40 : 0x41;
	lo = ( b < 0xA0 ) ? 0x81 : 0xC1;
	if ( ( t >= 0x40 && t <= 0x7E ) || ( t >= 0x80 && t <= 0xFC ) ) {
		p = (long)( b - lo ) * 188 + (long)( t - off );
		if ( p >= 8836 && p <= 10715 ) {
			*cp = 0xE000 - 8836 + p;	/* the private use area */
			return 2;
		}
		if ( ( *cp = (long)tx_char(TXC_SJIS, s, 2) ) > 0 ) return 2;
	}
	*cp = -1;
	return ( t < 0x80 ) ? 1 : 2;		/* an ASCII byte is read again */
}

static long dec_eucjp( const unsigned char *s, long n, long *cp )
{
	unsigned	b = s[0];

	if ( b < 0x80 ) {
		*cp = b;
		return 1;
	}
	if ( b == 0x8E ) {
		if ( n < 2 ) return 0;
		if ( s[1] >= 0xA1 && s[1] <= 0xDF ) {
			*cp = 0xFF61 - 0xA1 + s[1];
			return 2;
		}
		*cp = -1;
		return ( s[1] < 0x80 ) ? 1 : 2;
	}
	if ( b == 0x8F ) {
		if ( n < 2 ) return 0;
		if ( !( s[1] >= 0xA1 && s[1] <= 0xFE ) ) {
			*cp = -1;
			return ( s[1] < 0x80 ) ? 1 : 2;
		}
		if ( n < 3 ) return 0;
		if ( s[2] >= 0xA1 && s[2] <= 0xFE && ( *cp = (long)tx_char(TXC_EUCJP, s, 3) ) > 0 ) return 3;
		*cp = -1;
		return ( s[2] < 0x80 ) ? 2 : 3;
	}
	if ( b >= 0xA1 && b <= 0xFE ) {
		if ( n < 2 ) return 0;
		if ( s[1] >= 0xA1 && s[1] <= 0xFE && ( *cp = (long)tx_char(TXC_EUCJP, s, 2) ) > 0 ) return 2;
		*cp = -1;
		return ( s[1] < 0x80 ) ? 1 : 2;
	}
	*cp = -1;
	return 1;
}

/*
 * TRON code: characters of 16 bits; a plane switch changes the plane
 * the next are read in and gives nothing. A code with no character, or
 * whose character has no Unicode, is an error; a character of two
 * Unicode characters (a letter and its mark) gives both.
 */
static int	tron_plane;
static int	tron_be;
static unsigned	tron_second;

static long dec_tron( const unsigned char *s, long n, long *cp )
{
	UINT	ch, u[2];
	INT	m, was = tron_plane;

	if ( n < 2 ) return 0;
	ch = tron_be ? ( ( (UINT)s[0] << 8 ) | s[1] ) : ( (UINT)s[0] | ( (UINT)s[1] << 8 ) );
	tron_second = 0;
	m = bpk_tron_chars(ch, &tron_plane, u);
	if ( m == 0 ) {
		*cp = ( tron_plane != was || ( ch & 0xFF00 ) == TC_LANG ) ? -2 : -1;	/* -2: a plane switch, nothing to give */
		return 2;
	}
	if ( m < 0 ) {
		*cp = -1;
		return 2;
	}
	*cp = (long)u[0];
	if ( m > 1 ) tron_second = u[1];
	return 2;
}

int th_text_decode( int enc, const unsigned char *b, long n, int fatal, int stream, int *state, char **out, long *olen,
		    long *used )
{
	TXSTEP	step;
	TXBUF	t;
	long	at = 0;

	*out = NULL;
	*olen = 0;
	*used = 0;
	switch ( enc ) {
	case TH_ENC_UTF8:	step = dec_utf8; break;
	case TH_ENC_SJIS:	step = dec_sjis; break;
	case TH_ENC_EUCJP:	step = dec_eucjp; break;
	case TH_ENC_TRON:
	case TH_ENC_TRON_BE:
		step = dec_tron;
		tron_plane = ( *state > 0 ) ? *state : 1;	/* the plane a stream's bytes before left it in */
		tron_be = ( enc == TH_ENC_TRON_BE );
		break;
	default:		return E_PAR;
	}
	memset(&t, 0, sizeof(t));
	tx_put(&t, "", 0);
	while ( at < n ) {
		long	cp = 0, k = step(b + at, n - at, &cp);

		if ( k == 0 ) {
			if ( stream ) break;		/* kept back for the bytes that come next */
			cp = -1;
			k = n - at;			/* the input ended inside a sequence */
		}
		if ( cp == -1 ) {
			if ( fatal ) {
				free(t.b);
				*used = at;
				return E_PAR;
			}
			cp = REPL;
		}
		if ( cp >= 0 ) tx_cp(&t, (unsigned)cp);
		if ( step == dec_tron && tron_second != 0 ) tx_cp(&t, tron_second);
		at += k;
	}
	if ( t.nomem ) {
		free(t.b);
		return E_NOMEM;
	}
	if ( t.b == NULL ) {
		t.b = (unsigned char *)calloc(1, 1);
		if ( t.b == NULL ) return E_NOMEM;
	}
	*out = (char *)t.b;
	*olen = t.n;
	*used = at;
	if ( step == dec_tron ) *state = tron_plane;
	return E_OK;
}

/* ---------------------------------------------------------------- the encoders */

/*
 * One character in an encoding: its bytes in o, how many; 0 when it has
 * none there. As the standard's encoders do, U+00A5 and U+203E go to the
 * ASCII places of ¥ and ‾ in Shift_JIS and EUC-JP, U+2212 to the place
 * of U+FF0D, and the half-width katakana to their single bytes.
 */
static int enc_one( int enc, unsigned c, unsigned char *o, int *plane )
{
	UB	u[4], x[8];
	INT	bad = 0, ul;
	SZ	m;

	if ( enc == TH_ENC_TRON || enc == TH_ENC_TRON_BE ) {
		UH	w[4];
		INT	was = *plane, k = bpk_ucs_tron(c, w, 4, plane), i;

		for ( i = 0; i < k; i++ ) {
			if ( w[i] == TC_GETA && c != TXC_GETA ) {
				*plane = was;		/* nothing written: the plane stays as the bytes have it */
				return 0;
			}
		}
		for ( i = 0; i < k; i++ ) {
			if ( enc == TH_ENC_TRON_BE ) {
				o[2 * i] = (unsigned char)( w[i] >> 8 );
				o[2 * i + 1] = (unsigned char)w[i];
			} else {
				o[2 * i] = (unsigned char)w[i];
				o[2 * i + 1] = (unsigned char)( w[i] >> 8 );
			}
		}
		return 2 * k;
	}
	if ( c < 0x80 || ( enc == TH_ENC_SJIS && c == 0x80 ) ) {
		o[0] = (unsigned char)c;
		return 1;
	}
	if ( c == 0xA5 ) { o[0] = 0x5C; return 1; }
	if ( c == 0x203E ) { o[0] = 0x7E; return 1; }
	if ( c >= 0xFF61 && c <= 0xFF9F ) {
		if ( enc == TH_ENC_SJIS ) {
			o[0] = (unsigned char)( c - 0xFF61 + 0xA1 );
			return 1;
		}
		o[0] = 0x8E;
		o[1] = (unsigned char)( c - 0xFF61 + 0xA1 );
		return 2;
	}
	if ( c == 0x2212 ) c = 0xFF0D;
	if ( c >= 0xE000 && c <= 0xF8FF ) return 0;	/* the private use area is not written */
	ul = txc_utf8_put((INT)c, u);
	m = txc_from_utf8(( enc == TH_ENC_SJIS ) ? TXC_SJIS : TXC_EUCJP, u, ul, x, sizeof(x), &bad);
	if ( bad != 0 || m <= 0 || m > 3 ) return 0;
	if ( enc == TH_ENC_EUCJP && m == 3 ) return 0;	/* JIS X 0212 is read, not written, as the standard has it */
	memcpy(o, x, (size_t)m);
	return (int)m;
}

int th_text_encode( int enc, const char *s, long n, int fatal, unsigned char **out, long *olen )
{
	const UB	*p = (const UB *)s;
	TXBUF		t;
	long		at = 0;
	int		plane = 1;

	*out = NULL;
	*olen = 0;
	if ( enc != TH_ENC_UTF8 && enc != TH_ENC_SJIS && enc != TH_ENC_EUCJP && enc != TH_ENC_TRON
	  && enc != TH_ENC_TRON_BE ) return E_PAR;
	memset(&t, 0, sizeof(t));
	tx_put(&t, "", 0);
	while ( at < n ) {
		INT		c = 0, k = txc_utf8_get(p + at, n - at, &c);
		unsigned char	o[16];
		int		m;

		if ( k <= 0 ) break;
		if ( enc == TH_ENC_UTF8 ) {
			if ( c < 0 ) c = REPL;
			tx_cp(&t, (unsigned)c);
			at += k;
			continue;
		}
		m = ( c < 0 ) ? 0 : enc_one(enc, (unsigned)c, o, &plane);
		if ( m == 0 ) {
			if ( fatal ) {
				free(t.b);
				*olen = at;
				return E_PAR;
			}
			m = enc_one(enc, TXC_GETA, o, &plane);	/* 〓, as the system writes a character with no place */
		}
		tx_put(&t, o, m);
		at += k;
	}
	if ( t.nomem ) {
		free(t.b);
		return E_NOMEM;
	}
	*out = t.b;
	*olen = t.n;
	return E_OK;
}
