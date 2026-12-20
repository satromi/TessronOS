/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obhash.c
 *	SHA-256 (FIPS 180-4), HMAC-SHA256 (RFC 2104) and PBKDF2 (RFC 8018)
 *	for the passwords of users (design 8.7.8) and their seals (8.7.5),
 *	and the hash of the system's package an update was agreed to (11.8)
 *
 *	These are the ones yescrypt is built on (lib/yescrypt/sha256.c), so
 *	the kernel has one SHA-256, the one tested with yescrypt's own
 *	known answers. PBKDF2 is kept for the hashes of passwords set
 *	before yescrypt (obpwh.c), which are made again at the next login.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/lockup.h>
#include "obj.h"
#include "../../lib/yescrypt/sha256.h"

EXPORT void knl_ob_sha256( CONST UB *data, SZ len, UB out[OB_SHA256_LEN] )
{
	SHA256_Buf(data, (size_t)len, out);
}

/* HMAC-SHA256 of one message: the seals of users (obuser.c) */
EXPORT void knl_ob_hmac256( CONST UB *key, SZ klen, CONST UB *msg, SZ len, UB out[OB_SHA256_LEN] )
{
	HMAC_SHA256_Buf(key, (size_t)klen, msg, (size_t)len, out);
}

/* PBKDF2-HMAC-SHA256, one block of output (32 bytes) */
EXPORT void knl_ob_pbkdf2( CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
			   INT iter, UB out[OB_SHA256_LEN] )
{
	PBKDF2_SHA256(pw, (size_t)pwlen, salt, (size_t)saltlen, (uint64_t)iter, out, OB_SHA256_LEN);
}

#define REC_HASH_PIECE	( 1024 * 1024 )		/* bytes of the record read at a time */

/*
 * A record of any length hashed as it is read: the system's package
 * holds every program of the system, hundreds of megabytes, and is
 * never read whole. Its length is taken from the list of the records
 * first, and exactly that many bytes are read; one that turns out
 * shorter meanwhile is an error (E_OBJ). The watchdog is told between
 * the pieces, as the desktop's loop that asked is away meanwhile.
 */
EXPORT ER knl_ob_rec_sha256( ID key, INT recno, UB out[OB_SHA256_LEN] )
{
	SHA256_CTX	ctx;
	T_OBREC		*rec;
	UB		*b;
	SZ		asz, want;
	UD		size = 0, off = 0;
	INT		cnt = 0, i;
	ER		er;

	if ( recno < 0 ) {
		return E_PAR;
	}
	rec = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * (SZ)( recno + 1 ));
	if ( rec == NULL ) {
		return E_NOMEM;
	}
	er = ob_lst_rec(key, rec, recno + 1, &cnt);
	for ( i = 0; er >= E_OK && i < cnt && i <= recno && rec[i].recno != recno; i++ ) ;
	if ( er >= E_OK && ( i >= cnt || i > recno ) ) {
		er = E_PAR;			/* no such record */
	}
	if ( er >= E_OK ) {
		size = rec[i].size;
	}
	Kfree(rec);
	if ( er < E_OK ) {
		return er;
	}
	b = (UB *)Kmalloc(REC_HASH_PIECE);
	if ( b == NULL ) {
		return E_NOMEM;
	}
	SHA256_Init(&ctx);
	while ( er >= E_OK && off < size ) {
		knl_wdog_alive();
		want = ( size - off > REC_HASH_PIECE ) ? REC_HASH_PIECE : (SZ)( size - off );
		asz = 0;
		er = ob_rea_rec(key, recno, (D)off, b, want, &asz);
		if ( er >= E_OK && asz <= 0 ) {
			er = E_OBJ;
		}
		if ( er >= E_OK ) {
			SHA256_Update(&ctx, b, (size_t)asz);
			off += (UD)asz;
		}
	}
	SHA256_Final(out, &ctx);
	knl_memset(&ctx, 0, sizeof(ctx));
	Kfree(b);
	return ( er < E_OK ) ? er : E_OK;
}
