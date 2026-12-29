/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	oj_put.h
 *	Text and JSON written into a buffer (oj_put.c): each call writes at
 *	pos, keeps a nought after the text and answers where the text ends,
 *	or -1 when it does not fit in max bytes -- and for a pos of -1, so
 *	that a line of calls is looked at once, at its end
 */

#ifndef __OJ_PUT_H__
#define __OJ_PUT_H__

#include <tk/tkernel.h>
#include <ts/uuid.h>

/* Building text */
IMPORT INT  knl_oj_put( UB *out, INT pos, INT max, CONST char *s );
IMPORT INT  knl_oj_put_str( UB *out, INT pos, INT max, CONST UB *s );	/* quoted */
IMPORT INT  knl_oj_put_num( UB *out, INT pos, INT max, D v );
IMPORT INT  knl_oj_put_uuid( UB *out, INT pos, INT max, CONST TS_UUID *u );
/* A line of a record: the key, a tab and the value */
IMPORT INT  knl_oj_put_line( UB *out, INT pos, INT max, CONST char *key, CONST char *val );
IMPORT INT  knl_oj_put_line_num( UB *out, INT pos, INT max, CONST char *key, D v );

/*
 * A text made as large as it needs (a record made when it is read, a
 * list of any length): fn writes into t of max bytes with the calls
 * above and answers the length, -1 when it did not fit -- it is then
 * called again with a buffer twice as large -- or another error. No
 * list is cut to fit a buffer.
 */
typedef INT (*OJ_MAKE)( void *ctx, UB *t, INT max );
IMPORT INT  knl_oj_make( OJ_MAKE fn, void *ctx, UB **p_buf );	/* the length; Kfree *p_buf */
IMPORT ER   knl_oj_make_rea( OJ_MAKE fn, void *ctx, D off, void *buf, SZ size, SZ *p_asize );
IMPORT UD   knl_oj_make_len( OJ_MAKE fn, void *ctx );

#endif /* __OJ_PUT_H__ */
