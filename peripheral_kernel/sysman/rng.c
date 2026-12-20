/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	rng.c
 *	Random source and UUID version 7 (design 11.4).
 *
 *	A generator fit for keys, salts, IDs and ports an attacker must not
 *	guess: ChaCha20 (RFC 8439) with fast key erasure. Each request takes one block of the
 *	key: its first half becomes the key at once, so that what was given
 *	out before cannot be worked back from the state, and its second half
 *	is the key of that request's own stream, made with the lock let go.
 *
 *	The key comes of an entropy pool, a SHA-256 context everything
 *	unpredictable is hashed into: at the start, the timer counter, the
 *	device tree, the hardware generator's words where the machine has
 *	one, and the jitter of the timer read in a loop; after it, the time
 *	and number of every interrupt, folded into a small pool of each
 *	processor without a lock (knl_rng_irq), and what is written to the
 *	random source object (knl_rng_stir). The key is made anew from the
 *	pool, with the hardware generator's words again, every RNG_RESEED_MS
 *	and whenever bytes are stirred in.
 *
 *	The state is held under a spin lock with interrupts off, for no
 *	more than a block of ChaCha20 or a hash of a few hundred bytes, so
 *	that a request from any context -- a task, the dispatcher held, an
 *	interrupt -- gets bytes of its own; the hardware generator is read,
 *	and what is stirred in hashed, before the lock is taken.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/uuid.h>
#include "sysdepend/sysdepend.h"
#include "../../lib/yescrypt/sha256.h"

#define RNG_RESEED_MS	60000		/* the key made anew from the pool this often */
#define RNG_HW_WORDS	8		/* the hardware generator's words in each reseed */
#define RNG_INIT_HW	32		/* and at the start */
#define RNG_JITTER	256		/* reads of the timer timed at the start */

LOCAL UB		rng_key[32];
LOCAL UD		rng_calls = 0;		/* the nonce of each request's block */
LOCAL SHA256_CTX	rng_pool;
LOCAL UD		rng_last = 0;		/* the timer counter at the last reseed */
LOCAL UD		rng_period = 0;		/* RNG_RESEED_MS in counts of it, 0 none known */
LOCAL BOOL		rng_ready = FALSE;
LOCAL T_SPLOCK		rng_lock;		/* the key, the pool and the UUIDs' counter: held a few microseconds */

/*
 * What interrupts stir in, a pool for each processor: only its own
 * processor writes it, with interrupts off, and the reseed reads them
 * all as they are -- a word torn by a write is entropy all the same.
 */
typedef struct {
	UW	w[4];
	UW	count;
} RNG_FAST;
LOCAL RNG_FAST		rng_fast[CNF_MAX_PRCID];

/* the millisecond and counter that keep UUIDs of one millisecond in order */
LOCAL UD	uuid_last_ms = 0;
LOCAL UW	uuid_seq = 0;

/* ---------------------------------------------------------------- ChaCha20 */

LOCAL UW rotl32( UW x, INT k )
{
	return ( x << k ) | ( x >> ( 32 - k ) );
}

#define QR(a, b, c, d) \
	( a += b, d ^= a, d = rotl32(d, 16), c += d, b ^= c, b = rotl32(b, 12), \
	  a += b, d ^= a, d = rotl32(d, 8), c += d, b ^= c, b = rotl32(b, 7) )

LOCAL UW le32( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

/*
 * One block of ChaCha20 (RFC 8439 2.3): the key (32 bytes), the block
 * counter and the nonce (12 bytes) to 64 bytes. For the tests as well.
 */
EXPORT void knl_rng_chacha_block( CONST UB *key, UW counter, CONST UB *nonce, UB *out )
{
	UW	s[16], x[16];
	INT	i;

	s[0] = 0x61707865;
	s[1] = 0x3320646e;
	s[2] = 0x79622d32;
	s[3] = 0x6b206574;
	for ( i = 0; i < 8; i++ ) s[4 + i] = le32(key + 4 * i);
	s[12] = counter;
	for ( i = 0; i < 3; i++ ) s[13 + i] = le32(nonce + 4 * i);
	for ( i = 0; i < 16; i++ ) x[i] = s[i];
	for ( i = 0; i < 10; i++ ) {
		QR(x[0], x[4], x[8], x[12]);
		QR(x[1], x[5], x[9], x[13]);
		QR(x[2], x[6], x[10], x[14]);
		QR(x[3], x[7], x[11], x[15]);
		QR(x[0], x[5], x[10], x[15]);
		QR(x[1], x[6], x[11], x[12]);
		QR(x[2], x[7], x[8], x[13]);
		QR(x[3], x[4], x[9], x[14]);
	}
	for ( i = 0; i < 16; i++ ) {
		UW	v = x[i] + s[i];

		out[4 * i] = (UB)v;
		out[4 * i + 1] = (UB)( v >> 8 );
		out[4 * i + 2] = (UB)( v >> 16 );
		out[4 * i + 3] = (UB)( v >> 24 );
	}
	for ( i = 0; i < 16; i++ ) x[i] = 0;
}

/* Memory cleared in a way the compiler keeps */
LOCAL void wipe( void *p, SZ n )
{
	volatile UB	*v = (volatile UB *)p;

	while ( n-- > 0 ) *v++ = 0;
}

/* ---------------------------------------------------------------- the pool */

/* Words of the hardware generator, as many as it gives up to n; how many */
LOCAL INT read_hw( UW *hw, INT n )
{
	INT	i;

	for ( i = 0; i < n && knl_hwrng_read(&hw[i]) == E_OK; i++ ) ;
	return i;
}

/*
 * The key made anew from the pool: the pool's hash, with the key before,
 * hashed into the new key; the pool goes on from its hash. hw are words
 * of the hardware generator read before. With the lock held (or before
 * there is any other processor).
 */
LOCAL void reseed( CONST UW *hw, INT nhw )
{
	SHA256_CTX	h;
	UB		seed[32];
	UD		now = ReadSysCounter();

	SHA256_Update(&rng_pool, rng_fast, sizeof(rng_fast));
	SHA256_Update(&rng_pool, &now, sizeof(now));
	if ( nhw > 0 ) SHA256_Update(&rng_pool, hw, sizeof(UW) * (size_t)nhw);
	SHA256_Final(seed, &rng_pool);
	SHA256_Init(&h);
	SHA256_Update(&h, rng_key, sizeof(rng_key));
	SHA256_Update(&h, seed, sizeof(seed));
	SHA256_Final(rng_key, &h);
	SHA256_Init(&rng_pool);
	SHA256_Update(&rng_pool, seed, sizeof(seed));
	wipe(seed, sizeof(seed));
	wipe(&h, sizeof(h));
	rng_last = now;
}

/*
 * The pool's first entropy: the timer counter, the device tree, the
 * hardware generator, and the jitter of reading the timer around a
 * little work (how long each read takes moves with caches, buses and
 * other processors), then the first key.
 */
EXPORT void knl_rng_init( void )
{
	UW	hw[RNG_INIT_HW];
	UD	t, prev, freq;
	volatile UW sink = 0;
	INT	i, k, nhw;

	if ( rng_ready ) {
		return;
	}
	SHA256_Init(&rng_pool);
	t = ReadSysCounter();
	SHA256_Update(&rng_pool, &t, sizeof(t));
	SHA256_Update(&rng_pool, &knl_dtb_addr, sizeof(knl_dtb_addr));
	SHA256_Update(&rng_pool, &knl_dtb_size, sizeof(knl_dtb_size));
	if ( knl_dtb_addr != 0 ) {
		CONST UB *p = (CONST UB *)PA2VA(knl_dtb_addr);
		UD	n = ( knl_dtb_size < 4096 ) ? knl_dtb_size : 4096;

		SHA256_Update(&rng_pool, p, (size_t)n);
	}
	nhw = read_hw(hw, RNG_INIT_HW);
	prev = ReadSysCounter();
	for ( i = 0; i < RNG_JITTER; i++ ) {
		for ( k = 0; k < ( i & 15 ) + 1; k++ ) sink += (UW)( prev >> k ) * 2654435761U;
		t = ReadSysCounter();
		prev = t - prev;
		SHA256_Update(&rng_pool, &prev, sizeof(prev));
		prev = t;
	}
	freq = SysCounterFreq();
	rng_period = ( freq != 0 ) ? freq / 1000 * RNG_RESEED_MS : 0;
	reseed(hw, nhw);
	wipe(hw, sizeof(hw));
	rng_ready = TRUE;
}

/*
 * An interrupt's time and number folded into its processor's pool:
 * from the interrupt entry, with interrupts off, so cheap that every
 * interrupt can afford it (a round of ARX over four words).
 */
EXPORT void knl_rng_irq( UINT intno )
{
	RNG_FAST	*f;
	UD		c = ReadSysCounter();
	ID		prc = knl_pcpu()->prcid;
	UW		a, b, d, e;

	if ( prc < 1 || prc > CNF_MAX_PRCID ) {
		return;
	}
	f = &rng_fast[prc - 1];
	a = f->w[0] ^ (UW)c;
	b = f->w[1] ^ (UW)( c >> 32 );
	d = f->w[2] ^ intno;
	e = f->w[3] ^ f->count;
	a += b; b = rotl32(b, 6) ^ a; a = rotl32(a, 16);
	d += e; e = rotl32(e, 27) ^ d;
	a += e; e = rotl32(e, 16) ^ a;
	d += b; b = rotl32(b, 11) ^ d; d = rotl32(d, 16);
	f->w[0] = a;
	f->w[1] = b;
	f->w[2] = d;
	f->w[3] = e;
	f->count++;
}

/* ---------------------------------------------------------------- requests */

EXPORT ER ts_get_random( void *buf, SZ len )
{
	UB	*p = (UB *)buf;
	UB	blk[64], nonce[12];
	UW	hw[RNG_HW_WORDS], ctr;
	UINT	imask;
	SZ	i, k;
	INT	nhw = -1;

	if ( buf == NULL ) {
		return E_PAR;
	}
	if ( len <= 0 ) {
		return ( len == 0 ) ? E_OK : E_PAR;
	}
	if ( !rng_ready ) {
		knl_rng_init();
	}
	if ( rng_period != 0 && ReadSysCounter() - rng_last >= rng_period ) {
		nhw = read_hw(hw, RNG_HW_WORDS);	/* a reseed due: its words read before the lock */
	}
	ISpinLock(&rng_lock, &imask);
	if ( nhw >= 0 && ReadSysCounter() - rng_last >= rng_period ) {
		reseed(hw, nhw);
	}
	knl_memset(nonce, 0, sizeof(nonce));
	for ( k = 0; k < 8; k++ ) nonce[k] = (UB)( rng_calls >> ( 8 * k ) );
	rng_calls++;
	knl_rng_chacha_block(rng_key, 0, nonce, blk);
	knl_memcpy(rng_key, blk, 32);		/* the key for the next request; this one gone */
	ISpinUnlock(&rng_lock, &imask);
	if ( nhw > 0 ) wipe(hw, sizeof(hw));

	/* this request's stream, from the second half of the block */
	knl_memset(nonce, 0, sizeof(nonce));
	for ( i = 0, ctr = 0; i < len; ctr++ ) {
		UB	out[64];

		knl_rng_chacha_block(blk + 32, ctr, nonce, out);
		for ( k = 0; k < 64 && i < len; k++ ) p[i++] = out[k];
		wipe(out, sizeof(out));
	}
	wipe(blk, sizeof(blk));
	return E_OK;
}

/*
 * Bytes stirred into the pool (the random source object written), and
 * the key made anew from it at once, so that what was written counts
 * from the next request on.
 */
EXPORT void knl_rng_stir( CONST void *buf, SZ len )
{
	UB	d[32];
	UW	hw[RNG_HW_WORDS];
	UINT	imask;
	INT	nhw;

	if ( buf == NULL || len <= 0 ) {
		return;
	}
	if ( !rng_ready ) {
		knl_rng_init();
	}
	SHA256_Buf(buf, (size_t)len, d);	/* however long, hashed before the lock */
	nhw = read_hw(hw, RNG_HW_WORDS);
	ISpinLock(&rng_lock, &imask);
	SHA256_Update(&rng_pool, d, sizeof(d));
	reseed(hw, nhw);
	ISpinUnlock(&rng_lock, &imask);
	wipe(d, sizeof(d));
	wipe(hw, sizeof(hw));
}

/* ---------------------------------------------------------------- UUID v7 */

EXPORT ER ts_gen_uuid( TS_UUID *p_uuid )
{
	SYSTIM	tim;
	UD	ms;
	UB	rnd[10];
	UW	seq;
	UINT	imask;
	ER	er;

	if ( p_uuid == NULL ) {
		return E_PAR;
	}
	er = tk_get_tim(&tim);
	if ( er < E_OK ) {
		return er;
	}
	/* TRON time (ms since 1985-01-01) to Unix time (ms since 1970-01-01) */
	ms = (((UD)(UW)tim.hi << 32) | tim.lo) + 473385600000ULL;
	if ( ms < 1000000000000ULL ) {
		/*
		 * The clock has not been set (a board without a battery for
		 * its clock, before SNTP): a UUID that says no time, random in
		 * all its 122 bits (version 4), rather than one dated 1985 that
		 * would sort before everything made since.
		 */
		er = ts_get_random(p_uuid->b, sizeof(p_uuid->b));
		if ( er < E_OK ) {
			return er;
		}
		p_uuid->b[6] = (UB)( 0x40 | ( p_uuid->b[6] & 0x0F ) );	/* version 4 */
		p_uuid->b[8] = (UB)( 0x80 | ( p_uuid->b[8] & 0x3F ) );	/* variant 10 */
		return E_OK;
	}

	er = ts_get_random(rnd, sizeof(rnd));
	if ( er < E_OK ) {
		return er;
	}

	/*
	 * RFC 9562 6.2 (method 1): within one millisecond, and when the
	 * clock reads earlier than the last UUID (the counter ran over into
	 * the next millisecond, or the clock was set back), the last time is
	 * kept and the 12-bit counter counts on, so that UUIDs made here keep
	 * the order they were made in. A new millisecond starts the counter
	 * at random with its top bit clear, leaving room to count.
	 */
	ISpinLock(&rng_lock, &imask);
	if ( ms <= uuid_last_ms ) {
		ms = uuid_last_ms;
		uuid_seq++;
		if ( uuid_seq > 0x0FFF ) {
			ms++;			/* the counter is full: move on */
			uuid_last_ms = ms;
			uuid_seq = 0;
		}
	} else {
		uuid_last_ms = ms;
		uuid_seq = ((UW)rnd[0] << 8 | rnd[1]) & 0x07FF;
	}
	seq = uuid_seq;
	ISpinUnlock(&rng_lock, &imask);

	p_uuid->b[0] = (UB)(ms >> 40);
	p_uuid->b[1] = (UB)(ms >> 32);
	p_uuid->b[2] = (UB)(ms >> 24);
	p_uuid->b[3] = (UB)(ms >> 16);
	p_uuid->b[4] = (UB)(ms >> 8);
	p_uuid->b[5] = (UB)ms;
	p_uuid->b[6] = (UB)(0x70 | ((seq >> 8) & 0x0F));	/* version 7 */
	p_uuid->b[7] = (UB)seq;
	p_uuid->b[8] = (UB)(0x80 | (rnd[2] & 0x3F));		/* variant 10 */
	p_uuid->b[9]  = rnd[3];
	p_uuid->b[10] = rnd[4];
	p_uuid->b[11] = rnd[5];
	p_uuid->b[12] = rnd[6];
	p_uuid->b[13] = rnd[7];
	p_uuid->b[14] = rnd[8];
	p_uuid->b[15] = rnd[9];

	return E_OK;
}

/* A UUID as text and back, and two compared (ts_uuid_to_str and the rest), are in uuidtext.c */
