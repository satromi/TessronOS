/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lxpkg.h
 *	The command lxpkg (design 5.10.14): what its files share
 */

#ifndef __LXPKG_H__
#define __LXPKG_H__

#include <tk/typedef.h>

#if defined(__x86_64__)
#define LXP_ARCH	"x86_64"
#elif defined(__aarch64__)
#define LXP_ARCH	"aarch64"
#else
#error "lxpkg: an architecture Alpine Linux has a repository of"
#endif

/* Where the packages come from: the one mirror and release this system takes them from */
#define LXP_MIRROR	"https://dl-cdn.alpinelinux.org/alpine"
#define LXP_RELEASE	"v3.21"

/* Errors of its own (below the system's) */
#define LXP_E_NET	(-1001)		/* no connection, a reply not understood */
#define LXP_E_NOTFOUND	(-1002)		/* the server has no such file (404) */
#define LXP_E_HTTP	(-1003)		/* another status */
#define LXP_E_FORM	(-1004)		/* not a package or an index as Alpine makes them */
#define LXP_E_SIGN	(-1005)		/* a signature or a checksum that does not agree */
#define LXP_E_BIG	(-1006)		/* larger than is taken */

/*
 * What the command ends with, so that the program that ran it (the
 * script that brings in Claude Code) tells the person what to look at:
 * 2 is a command not understood
 */
#define LXP_EXIT_FAIL	1		/* any other failure */
#define LXP_EXIT_NET	3		/* the mirror not reached: the connection, TLS, HTTP */
#define LXP_EXIT_RIGHTS	4		/* the administrator's rights not given, and so not written */

/* Bytes in memory that grow */
typedef struct {
	UB	*p;
	SZ	n, max;
} LXBUF;

IMPORT INT  lxb_add( LXBUF *b, CONST void *p, SZ n );
IMPORT void lxb_free( LXBUF *b );

/* lxp_net.c: the body of url (http:// or https://), redirects followed */
IMPORT INT  lxp_get( CONST char *url, LXBUF *out, char *why, INT whymax );

/* ---------------------------------------------------------------- lxp_apk.c */

/* One gzip member at in: its length (to the end of its trailer) and what it unpacks to (malloc'd) */
IMPORT INT  lxp_gz_member( CONST UB *in, SZ n, SZ *p_len, UB **p_out, SZ *p_outn );

/* The members of a tar, one by one: FALSE from fn stops */
typedef struct {
	CONST char *name;		/* PAX path when there is one */
	CONST char *link;		/* a link's target */
	UB	type;			/* '0' a file, '1' a hard link, '2' a symbolic link, '5' a directory */
	UINT	mode;
	CONST UB *data;
	SZ	size;
} LXTENT;
typedef BOOL (*LXTAR_FN)( CONST LXTENT *e, void *ctx );
IMPORT INT  lxp_tar_each( CONST UB *tar, SZ n, LXTAR_FN fn, void *ctx );

/*
 * A signed file of Alpine's (an index or a package): the signature in
 * the first member checked over the bytes of the second as they are
 * compressed. The second member starts at *p_off2 and is *p_len2 long;
 * *p_ctl is what it unpacks to (malloc'd), *p_ctln its length.
 */
IMPORT INT  lxp_sig_check( CONST UB *f, SZ n, SZ *p_off2, SZ *p_len2, UB **p_ctl, SZ *p_ctln,
			   char *why, INT whymax );

/* SHA-1 and SHA-256 of bytes */
IMPORT void lxp_sha1( CONST UB *p, SZ n, UB out[20] );
IMPORT void lxp_sha256( CONST UB *p, SZ n, UB out[32] );
IMPORT INT  lxp_b64( CONST char *s, UB *out, INT max );

/* Alpine's version order: <0, 0, >0 */
IMPORT INT  lxp_vercmp( CONST char *a, CONST char *b );

/* lxp_keys.c: the public key of that name (PEM), NULL for one not known */
IMPORT CONST char *lxp_key( CONST char *name );

/* lxp_admin.c: the administrator's rights asked of the desktop, as ts_admin_ask answers */
IMPORT ER   lxp_admin_ask( CONST char *what );

#endif /* __LXPKG_H__ */
