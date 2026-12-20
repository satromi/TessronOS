/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lxp_apk.c
 *	The files of Alpine Linux's packages as lxpkg reads them
 *
 *	An index (APKINDEX.tar.gz) and a package (.apk) are gzip members
 *	one after another, each a tar: the first holds the signature, the
 *	second the index or the package's control (.PKGINFO), and a
 *	package's third its files. What is signed and what is checked are
 *	the members as they are compressed, so each member's own end is
 *	found by unpacking it (ts_inflate_at tells how much of the input a
 *	stream took). The chain lxpkg trusts:
 *
 *	  - the index: the signature (.SIGN.RSA.<key> over SHA-1, or
 *	    .SIGN.RSA256.<key> over SHA-256) of its second member, by a key
 *	    of lxp_keys.c;
 *	  - a package: its control member's SHA-1 against the index's C:
 *	    line (and its own signature as well); its files' member's
 *	    SHA-256 against the control's datahash.
 */

#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/img.h>
#include "lxpkg.h"

#include "mbedtls/pk.h"
#include "mbedtls/sha1.h"
#include "mbedtls/sha256.h"
#include "mbedtls/base64.h"

#define GZ_MAX_OUT	( 512 * 1024 * 1024 )	/* a member unpacked to more is refused */

/* ---------------------------------------------------------------- bytes */

EXPORT INT lxb_add( LXBUF *b, CONST void *p, SZ n )
{
	if ( b->n + n + 1 > b->max ) {
		SZ	m = ( b->max == 0 ) ? 65536 : b->max;
		UB	*q;

		while ( m < b->n + n + 1 ) m *= 2;
		q = (UB *)realloc(b->p, (size_t)m);
		if ( q == NULL ) return E_NOMEM;
		b->p = q;
		b->max = m;
	}
	memcpy(b->p + b->n, p, (size_t)n);
	b->n += n;
	b->p[b->n] = 0;
	return E_OK;
}

EXPORT void lxb_free( LXBUF *b )
{
	free(b->p);
	b->p = NULL;
	b->n = b->max = 0;
}

/* ---------------------------------------------------------------- gzip */

EXPORT INT lxp_gz_member( CONST UB *in, SZ n, SZ *p_len, UB **p_out, SZ *p_outn )
{
	SZ	at = 10, used = 0, max;
	UB	flg, *out;
	INT	r;

	*p_out = NULL;
	if ( n < 18 || in[0] != 0x1F || in[1] != 0x8B || in[2] != 8 ) {
		return LXP_E_FORM;
	}
	flg = in[3];
	if ( ( flg & 0x04 ) != 0 ) {			/* FEXTRA */
		if ( at + 2 > n ) return LXP_E_FORM;
		at += 2 + ( (SZ)in[at] | ( (SZ)in[at + 1] << 8 ) );
	}
	if ( ( flg & 0x08 ) != 0 ) {			/* FNAME */
		while ( at < n && in[at] != 0 ) at++;
		at++;
	}
	if ( ( flg & 0x10 ) != 0 ) {			/* FCOMMENT */
		while ( at < n && in[at] != 0 ) at++;
		at++;
	}
	if ( ( flg & 0x02 ) != 0 ) at += 2;		/* FHCRC */
	if ( at + 8 > n ) return LXP_E_FORM;

	/* unpacked into a buffer that is made larger until the stream fits */
	max = ( n - at ) * 4 + 65536;
	for ( ;; ) {
		if ( max > GZ_MAX_OUT ) max = GZ_MAX_OUT;
		out = (UB *)malloc((size_t)max + 1);
		if ( out == NULL ) return E_NOMEM;
		r = ts_inflate_at(in + at, n - at, out, max, &used);
		if ( r != E_LIMIT ) break;
		free(out);
		if ( max == GZ_MAX_OUT ) return LXP_E_BIG;
		max *= 2;
	}
	if ( r < 0 ) {
		free(out);
		return LXP_E_FORM;
	}
	if ( at + used + 8 > n ) {
		free(out);
		return LXP_E_FORM;
	}
	out[r] = 0;
	*p_len = at + used + 8;
	*p_out = out;
	*p_outn = (SZ)r;
	return E_OK;
}

/* ---------------------------------------------------------------- tar */

LOCAL UD octal( CONST UB *p, INT n )
{
	UD	v = 0;
	INT	i;

	if ( ( p[0] & 0x80 ) != 0 ) {			/* base 256 */
		for ( i = 1; i < n; i++ ) v = ( v << 8 ) | p[i];
		return v;
	}
	for ( i = 0; i < n && p[i] == ' '; i++ ) ;
	for ( ; i < n && p[i] >= '0' && p[i] <= '7'; i++ ) v = v * 8 + (UD)( p[i] - '0' );
	return v;
}

/* One record of a PAX header ("len key=value\n") */
LOCAL void pax_take( CONST UB *d, SZ n, char *path, char *link, SZ *p_size )
{
	SZ	at = 0;

	while ( at < n ) {
		SZ	len = 0, k, e;

		for ( k = at; k < n && d[k] >= '0' && d[k] <= '9'; k++ ) len = len * 10 + (SZ)( d[k] - '0' );
		if ( len == 0 || at + len > n || k >= n || d[k] != ' ' ) return;
		k++;
		for ( e = k; e < at + len && d[e] != '='; e++ ) ;
		if ( e < at + len ) {
			SZ	vl = at + len - 1 - ( e + 1 );	/* without the '\n' */
			char	*to = NULL;

			if ( e - k == 4 && memcmp(d + k, "path", 4) == 0 ) to = path;
			if ( e - k == 8 && memcmp(d + k, "linkpath", 8) == 0 ) to = link;
			if ( to != NULL && vl < 1024 ) {
				memcpy(to, d + e + 1, (size_t)vl);
				to[vl] = 0;
			}
			if ( e - k == 4 && memcmp(d + k, "size", 4) == 0 ) {
				SZ	s = 0, i;

				for ( i = e + 1; i < at + len - 1; i++ ) s = s * 10 + (SZ)( d[i] - '0' );
				*p_size = s;
			}
		}
		at += len;
	}
}

EXPORT INT lxp_tar_each( CONST UB *tar, SZ n, LXTAR_FN fn, void *ctx )
{
	static char	path[1024], link[1024], ppath[1024], plink[1024];
	SZ		at = 0, size, psize = -1;
	LXTENT		e;

	ppath[0] = plink[0] = 0;
	while ( at + 512 <= n ) {
		CONST UB *h = tar + at;
		UB	type;

		if ( h[0] == 0 ) break;			/* the end of the archive */
		size = (SZ)octal(h + 124, 12);
		type = h[156];
		if ( at + 512 + size > n ) return LXP_E_FORM;
		if ( type == 'x' ) {
			pax_take(h + 512, size, ppath, plink, &psize);
		} else if ( type == 'L' ) {
			SZ	l = ( size < 1023 ) ? size : 1023;

			memcpy(ppath, h + 512, (size_t)l);
			ppath[l] = 0;
		} else if ( type != 'g' ) {
			if ( ppath[0] != 0 ) {
				strcpy(path, ppath);
			} else {
				INT	k = 0;

				if ( memcmp(h + 257, "ustar", 5) == 0 && h[345] != 0 ) {
					memcpy(path, h + 345, 155);
					path[155] = 0;
					k = (INT)strlen(path);
					path[k++] = '/';
				}
				memcpy(path + k, h, 100);
				path[k + 100] = 0;
			}
			if ( plink[0] != 0 ) {
				strcpy(link, plink);
			} else {
				memcpy(link, h + 157, 100);
				link[100] = 0;
			}
			if ( psize >= 0 ) size = psize;
			if ( at + 512 + size > n ) return LXP_E_FORM;
			e.name = path;
			e.link = link;
			e.type = ( type == 0 ) ? '0' : type;
			e.mode = (UINT)octal(h + 100, 8) & 07777;
			e.data = h + 512;
			e.size = size;
			if ( !fn(&e, ctx) ) return E_OK;
			ppath[0] = plink[0] = 0;
			psize = -1;
		}
		at += 512 + ( ( size + 511 ) & ~(SZ)511 );
	}
	return E_OK;
}

/* ---------------------------------------------------------------- hashes */

EXPORT void lxp_sha1( CONST UB *p, SZ n, UB out[20] )
{
	(void)mbedtls_sha1(p, (size_t)n, out);
}

EXPORT void lxp_sha256( CONST UB *p, SZ n, UB out[32] )
{
	(void)mbedtls_sha256(p, (size_t)n, out, 0);
}

EXPORT INT lxp_b64( CONST char *s, UB *out, INT max )
{
	size_t	olen = 0;

	if ( mbedtls_base64_decode(out, (size_t)max, &olen, (CONST UB *)s, strlen(s)) != 0 ) return -1;
	return (INT)olen;
}

/* ---------------------------------------------------------------- the signature */

typedef struct {
	char		key[256];
	BOOL		sha256;
	CONST UB	*sig;
	SZ		sign;
} SIGFIND;

LOCAL BOOL sig_find( CONST LXTENT *e, void *ctx )
{
	SIGFIND	*s = (SIGFIND *)ctx;
	CONST char *k = NULL;

	if ( strncmp(e->name, ".SIGN.RSA256.", 13) == 0 ) {
		k = e->name + 13;
		s->sha256 = TRUE;
	} else if ( strncmp(e->name, ".SIGN.RSA.", 10) == 0 ) {
		k = e->name + 10;
		s->sha256 = FALSE;
	}
	if ( k == NULL || strlen(k) >= sizeof(s->key) ) return TRUE;
	strcpy(s->key, k);
	s->sig = e->data;
	s->sign = e->size;
	return FALSE;
}

LOCAL void why_put( char *why, INT max, CONST char *a, CONST char *b )
{
	if ( why == NULL || max <= 0 ) return;
	why[0] = 0;
	strncat(why, a, (size_t)max - 1);
	if ( b != NULL ) strncat(why, b, (size_t)max - 1 - strlen(why));
}

EXPORT INT lxp_sig_check( CONST UB *f, SZ n, SZ *p_off2, SZ *p_len2, UB **p_ctl, SZ *p_ctln, char *why, INT whymax )
{
	SIGFIND			s;
	SZ			len1, len2, tn;
	UB			*tar = NULL, hash[32];
	CONST char		*pem;
	mbedtls_pk_context	pk;
	INT			r;

	*p_ctl = NULL;
	memset(&s, 0, sizeof(s));
	r = lxp_gz_member(f, n, &len1, &tar, &tn);
	if ( r < E_OK ) {
		why_put(why, whymax, "the signature cannot be read", NULL);
		return r;
	}
	(void)lxp_tar_each(tar, tn, sig_find, &s);
	if ( s.sig == NULL ) {
		free(tar);
		why_put(why, whymax, "it is not signed", NULL);
		return LXP_E_SIGN;
	}
	pem = lxp_key(s.key);
	if ( pem == NULL ) {
		why_put(why, whymax, "signed by a key not known: ", s.key);
		free(tar);
		return LXP_E_SIGN;
	}
	r = lxp_gz_member(f + len1, n - len1, &len2, p_ctl, p_ctln);
	if ( r < E_OK ) {
		free(tar);
		why_put(why, whymax, "the signed part cannot be read", NULL);
		return r;
	}
	if ( s.sha256 ) {
		lxp_sha256(f + len1, len2, hash);
	} else {
		lxp_sha1(f + len1, len2, hash);
	}
	mbedtls_pk_init(&pk);
	r = mbedtls_pk_parse_public_key(&pk, (CONST UB *)pem, strlen(pem) + 1);
	if ( r == 0 ) {
		r = mbedtls_pk_verify(&pk, s.sha256 ? MBEDTLS_MD_SHA256 : MBEDTLS_MD_SHA1,
				      hash, s.sha256 ? 32 : 20, s.sig, (size_t)s.sign);
	}
	mbedtls_pk_free(&pk);
	free(tar);
	if ( r != 0 ) {
		free(*p_ctl);
		*p_ctl = NULL;
		why_put(why, whymax, "the signature does not agree (key ", s.key);
		if ( why != NULL ) strncat(why, ")", (size_t)whymax - 1 - strlen(why));
		return LXP_E_SIGN;
	}
	*p_off2 = len1;
	*p_len2 = len2;
	return E_OK;
}

/* ---------------------------------------------------------------- versions */

/*
 * Alpine's order of versions: the numbers between the dots one by one
 * (a missing one is less), a letter after the last, the suffixes in
 * the order _alpha _beta _pre _rc (none) _cvs _svn _git _hg _p, each
 * with its number, then the package's release -rN.
 */
typedef struct {
	long	num[16];
	INT	nnum;
	INT	letter;
	INT	sfx[8];
	long	sfxn[8];
	INT	nsfx;
	long	rel;
} VER;

LOCAL INT sfx_rank( CONST char *s, INT *p_len )
{
	static CONST char *pre[] = { "alpha", "beta", "pre", "rc" };
	static CONST char *post[] = { "cvs", "svn", "git", "hg", "p" };
	INT	i, l;

	for ( i = 0; i < 4; i++ ) {
		l = (INT)strlen(pre[i]);
		if ( strncmp(s, pre[i], (size_t)l) == 0 ) { *p_len = l; return i - 4; }
	}
	for ( i = 0; i < 5; i++ ) {
		l = (INT)strlen(post[i]);
		if ( strncmp(s, post[i], (size_t)l) == 0 ) { *p_len = l; return i + 1; }
	}
	*p_len = 0;
	return 0;
}

LOCAL void ver_parse( CONST char *s, VER *v )
{
	memset(v, 0, sizeof(*v));
	while ( *s >= '0' && *s <= '9' && v->nnum < 16 ) {
		v->num[v->nnum++] = strtol(s, (char **)&s, 10);
		if ( *s != '.' ) break;
		s++;
	}
	if ( *s >= 'a' && *s <= 'z' ) v->letter = *s++;
	while ( *s == '_' && v->nsfx < 8 ) {
		INT	l;

		s++;
		v->sfx[v->nsfx] = sfx_rank(s, &l);
		s += l;
		v->sfxn[v->nsfx++] = strtol(s, (char **)&s, 10);
	}
	while ( *s != 0 && *s != '-' ) s++;
	if ( s[0] == '-' && s[1] == 'r' ) v->rel = strtol(s + 2, NULL, 10);
}

#define CMP(a, b)	do { if ( (a) != (b) ) return ( (a) < (b) ) ? -1 : 1; } while ( 0 )

EXPORT INT lxp_vercmp( CONST char *a, CONST char *b )
{
	VER	x, y;
	INT	i, n;

	ver_parse(a, &x);
	ver_parse(b, &y);
	n = ( x.nnum > y.nnum ) ? x.nnum : y.nnum;
	for ( i = 0; i < n; i++ ) {
		CMP(( i < x.nnum ) ? x.num[i] : -1, ( i < y.nnum ) ? y.num[i] : -1);
	}
	CMP(x.letter, y.letter);
	n = ( x.nsfx > y.nsfx ) ? x.nsfx : y.nsfx;
	for ( i = 0; i < n; i++ ) {
		CMP(( i < x.nsfx ) ? x.sfx[i] : 0, ( i < y.nsfx ) ? y.sfx[i] : 0);
		CMP(( i < x.nsfx ) ? x.sfxn[i] : 0, ( i < y.nsfx ) ? y.sfxn[i] : 0);
	}
	CMP(x.rel, y.rel);
	return 0;
}
