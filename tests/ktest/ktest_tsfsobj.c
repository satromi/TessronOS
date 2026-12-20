/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_tsfsobj.c
 *	Real objects on a native volume (design 11.6, 11.7).
 *
 *	Most of this works the store directly, because the reference count,
 *	the garbage list and the moment a transaction becomes real are
 *	below the object API. The last test goes through that API instead,
 *	to show that a volume opened with TSFS_STORE_BLK answers the same
 *	calls as the FAT backed one.
 *
 *	The test task has a small stack, so every buffer of any size is
 *	taken from the heap.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/tsfs.h>
#include <ts/tsfsblk.h>
#include <ts/tsfsjrnl.h>
#include <ts/tsfsobj.h>
#include <ts/tsfsck.h>
#include <ts/proc.h>
#include <ts/time.h>

/* An object's name on a volume of the native store, read from its metadata for a test */
LOCAL UB	rnam_meta[1024], rnam[64];

LOCAL CONST UB *blk_name( ID bvol, CONST TS_UUID *u )
{
	SZ	asz = 0;

	rnam[0] = 0;
	if ( ts_obj_get_meta(bvol, u, rnam_meta, sizeof(rnam_meta), &asz) >= E_OK && asz > 0 ) {
		knl_json_get_str(rnam_meta, (INT)( ( asz < (SZ)sizeof(rnam_meta) ) ? asz : (SZ)sizeof(rnam_meta) ),
				 "name", rnam, sizeof(rnam));
	}
	return rnam;
}
#include <ts/fs.h>
#include <ts/tsfsbtree.h>
#include <ts/crc32c.h>
#include "../../peripheral_kernel/fs/tsfsfmt.h"

LOCAL UD rd64_le( CONST UB *p )
{
	UD	v = 0;
	INT	i;

	for ( i = 7; i >= 0; i-- ) v = ( v << 8 ) | p[i];
	return v;
}

LOCAL UW rd16_le( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 );
}

#define ODEV		kt_scratch()
#define BIG_REC		10000		/* bytes: more than two blocks */
#define BIG_META	5000		/* bytes: more than fits in the header */
#define MANY_REC	60
#define SMALL_REC	100
#define LINK_MANY	150		/* more than one step of relinking */


LOCAL ID	bvol = 0;
LOCAL TS_UUID	first_uuid;
LOCAL BOOL	have_first = FALSE;

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != '\0' ) n++;

	return n;
}

/* Whether the text `t` of `n` bytes holds `w` */
LOCAL BOOL has( CONST UB *t, INT n, CONST char *w )
{
	INT	i, k, m = s_len(w);

	for ( i = 0; i + m <= n; i++ ) {
		for ( k = 0; k < m && t[i + k] == (UB)w[k]; k++ ) ;
		if ( k == m ) return TRUE;
	}
	return FALSE;
}

/* A byte that follows its position, so a copy out of place shows up */
LOCAL UB pat( INT i )
{
	return (UB)(i * 7 + (i >> 8));
}

LOCAL UD free_blocks( void )
{
	T_TSFSBLK_SB	sb;

	if ( ts_ref_vol_blk(bvol, &sb) < E_OK ) {
		return 0;
	}

	return sb.free_blocks;
}

/* ---------------------------------------------------------------- */

/*
 * A record in more runs than one leaf holds (design 7.3): two records
 * grown a block at a time in turn lie in a run per block each. Past
 * TSFSO_MAX_EXTENTS runs the record's runs go into a tree of two levels
 * and the volume says so; every byte reads back, after the volume is
 * opened again too; the check of the volume finds nothing; cut back the
 * record is one leaf again; and the volume stays marked.
 */
#define RUNS_N		( TSFSO_MAX_EXTENTS * 2 + 40 )

LOCAL void test_many_runs( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSCK	*ck;
	TS_UUID		a, b;
	UB		*w, *r;
	SZ		asize = 0;
	INT		i, k, pos = -1, bad = 0, was = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	w = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	r = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	ck = (T_TSFSCK *)Kmalloc(sizeof(T_TSFSCK));
	KT_ASSERT(w != NULL && r != NULL && ck != NULL);
	if ( w == NULL || r == NULL || ck == NULL ) goto out;
	knl_memset(ck, 0, sizeof(*ck));
	KT_ASSERT_ER(ts_obj_check(bvol, TSFSCK_FULL, ck, NULL, NULL), E_OK);
	was = ck->problems;

	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"runs a\"}", 17, &a), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"runs b\"}", 17, &b), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &a, -1, 5, 0, &pos), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &b, -1, 5, 0, &pos), E_OK);
	for ( i = 0; i < RUNS_N; i++ ) {
		for ( k = 0; k < TSFSBLK_BLOCK_SIZE; k++ ) w[k] = pat(i * 13 + k);
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &a, 0, (D)i * TSFSBLK_BLOCK_SIZE, w,
					    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
		w[0] ^= 0xFF;
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &b, 0, (D)i * TSFSBLK_BLOCK_SIZE, w,
					    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
	}
	KT_ASSERT_ER(ts_ref_vol_blk(bvol, &sb), E_OK);
	KT_ASSERT(( sb.incompat & TSFSBLK_INCOMPAT_XT2 ) != 0);

	for ( k = 0; k < 2; k++ ) {
		for ( i = 0, bad = 0; i < RUNS_N; i++ ) {
			INT	j;

			if ( ts_obj_rea_rec(bvol, &a, 0, (D)i * TSFSBLK_BLOCK_SIZE, r, TSFSBLK_BLOCK_SIZE,
					    &asize) < E_OK || asize != TSFSBLK_BLOCK_SIZE ) {
				bad++;
				continue;
			}
			for ( j = 0; j < TSFSBLK_BLOCK_SIZE && r[j] == pat(i * 13 + j); j++ ) ;
			if ( j < TSFSBLK_BLOCK_SIZE ) bad++;
		}
		KT_ASSERT_EQ(bad, 0);
		if ( k == 0 ) {
			/* and again after the volume is opened again */
			KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
			bvol = ts_obj_mount(ODEV);
			KT_ASSERT(bvol > 0);
			if ( bvol <= 0 ) goto out;
		}
	}
	knl_memset(ck, 0, sizeof(*ck));
	KT_ASSERT_ER(ts_obj_check(bvol, TSFSCK_FULL, ck, NULL, NULL), E_OK);
	KT_ASSERT_EQ(ck->problems, was);
	KT_ASSERT_EQ(ck->found[TSFSCK_K_DATA], 0);

	/* cut back to fewer runs than a leaf holds: one leaf again */
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &a, 0, 100 * TSFSBLK_BLOCK_SIZE), E_OK);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &a, 0, 99 * TSFSBLK_BLOCK_SIZE, r, TSFSBLK_BLOCK_SIZE, &asize), E_OK);
	KT_ASSERT(asize == TSFSBLK_BLOCK_SIZE && r[0] == pat(99 * 13) && r[4095] == pat(99 * 13 + 4095));
	KT_ASSERT_ER(ts_obj_delete(bvol, &b), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &a), E_OK);
	knl_memset(ck, 0, sizeof(*ck));
	KT_ASSERT_ER(ts_obj_check(bvol, TSFSCK_FULL, ck, NULL, NULL), E_OK);
	KT_ASSERT_EQ(ck->problems, was);
	KT_ASSERT_ER(ts_ref_vol_blk(bvol, &sb), E_OK);
	KT_ASSERT(( sb.incompat & TSFSBLK_INCOMPAT_XT2 ) != 0);	/* kept */
    out:
	if ( w != NULL ) Kfree(w);
	if ( r != NULL ) Kfree(r);
	if ( ck != NULL ) Kfree(ck);
}

/* ---------------------------------------------------------------- */

/* a native volume is made and opened, and holds no objects */
LOCAL void test_mount( void )
{
	T_RVOL	rvol;

	T_TSFSFMT	fmt;

	/* of the format's version 4: the tests up to test_v4_refuse try its limits */
	knl_memset(&fmt, 0, sizeof(fmt));
	fmt.version = TSFSBLK_VERSION;
	if ( ts_format_blk_opt(ODEV, "OBJECTS", &fmt) < E_OK ) {
		KT_SKIP("no block device to make a volume on");
	}
	bvol = ts_obj_mount(ODEV);
	if ( bvol <= 0 ) {
		KT_SKIP("the volume would not open");
	}

	KT_ASSERT_ER(ts_obj_ref_vol(bvol, &rvol), E_OK);
	KT_ASSERT_EQ(rvol.nobj, 0);
	KT_ASSERT_EQ(rvol.bsize, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(rvol.bfree > 0);
	KT_ASSERT(rvol.time_valid);		/* the clock came from the RTC */

	tm_printf((UB*)"  %s: %d blocks free of %d\n", ODEV,
		  (INT)rvol.bfree, (INT)rvol.blocks);
}

/* an object is made, read back whole and found again by UUID */
LOCAL void test_object( void )
{
	CONST char	*json = "{\"name\":\"first\",\"maker\":\"ktest\","
				"\"refCount\":0,\"recordCount\":0}";
	T_ROBJ		robj;
	TS_UUID		uuid, buf[4];
	UB		*out;
	SZ		asize = 0;
	INT		cnt = 0, len = s_len(json);

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)json, len, &uuid), E_OK);
	first_uuid = uuid;
	have_first = TRUE;

	/* the items the header keeps a copy of came out of the text */
	KT_ASSERT_ER(ts_obj_ref(bvol, &uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.refcnt, 0);
	KT_ASSERT_EQ(robj.nrec, 0);
	KT_ASSERT_EQ(robj.size, 0);
	KT_ASSERT_EQ(blk_name(bvol, &uuid)[0], (UB)'f');
	KT_ASSERT_EQ(rnam[4], (UB)'t');
	KT_ASSERT((robj.flags & TSFSO_F_DELETABLE) != 0);
	KT_ASSERT((robj.flags & TSFSO_F_GARBAGE) == 0);

	/* the text keeps what it was given; the members the object block
	   holds are put in from there as it is read (design 11.5) */
	out = (UB *)Kmalloc(512);
	KT_ASSERT(out != NULL);
	if ( out != NULL ) {
		KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, out, 512, &asize), E_OK);
		KT_ASSERT(has(out, (INT)asize, "\"name\":\"first\""));
		KT_ASSERT(has(out, (INT)asize, "\"maker\":\"ktest\""));
		KT_ASSERT(has(out, (INT)asize, "\"refCount\":0"));
		KT_ASSERT(has(out, (INT)asize, "\"recordCount\":0"));
		KT_ASSERT(has(out, (INT)asize, "\"makeDate\":\"20"));
		KT_ASSERT_EQ(out[0], (UB)'{');
		KT_ASSERT_EQ(out[asize - 1], (UB)'}');

		/* a count written into the text does not count */
		KT_ASSERT_ER(ts_obj_set_meta(bvol, &uuid,
			(CONST UB *)"{\"name\":\"first\",\"refCount\":9}", 29), E_OK);
		KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, out, 512, &asize), E_OK);
		KT_ASSERT(has(out, (INT)asize, "\"refCount\":0"));
		KT_ASSERT(!has(out, (INT)asize, "\"refCount\":9"));
		KT_ASSERT(!has(out, (INT)asize, "maker"));
		Kfree(out);
	}
	(void)len;

	/* and the index carries it */
	KT_ASSERT_ER(ts_obj_exists(bvol, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_list(bvol, NULL, buf, 4, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 1);
	KT_ASSERT_EQ(ts_uuid_cmp(&buf[0], &uuid), 0);

	/* the name can be set on its own */
	KT_ASSERT_ER(ts_obj_set_name(bvol, &uuid, (CONST UB *)"renamed"), E_OK);
	KT_ASSERT_ER(ts_obj_ref(bvol, &uuid, &robj), E_OK);
	KT_ASSERT_EQ(blk_name(bvol, &uuid)[0], (UB)'r');
}

/* a record is written and read back, over more than one block */
LOCAL void test_record( void )
{
	T_RREC	rrec[4];
	UB	*buf;
	SZ	asize = 0;
	INT	recno = -1, cnt = 0, i, bad;

	if ( bvol <= 0 || !have_first ) KT_SKIP("no object");

	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &first_uuid, TSFS_REC_XTAD, &recno), E_OK);
	KT_ASSERT_EQ(recno, 0);

	buf = (UB *)Kmalloc(BIG_REC);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;

	for ( i = 0; i < BIG_REC; i++ ) {
		buf[i] = pat(i);
	}
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &first_uuid, 0, 0, buf, BIG_REC,
				    &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, BIG_REC);

	knl_memset(buf, 0, BIG_REC);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &first_uuid, 0, 0, buf, BIG_REC,
				    &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, BIG_REC);
	for ( i = 0, bad = 0; i < BIG_REC; i++ ) {
		if ( buf[i] != pat(i) ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);

	/* a read that starts inside the record gives what is left of it */
	knl_memset(buf, 0, BIG_REC);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &first_uuid, 0, BIG_REC - 10, buf,
				    BIG_REC, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, 10);
	KT_ASSERT_EQ(buf[0], pat(BIG_REC - 10));

	/* a read past the end gives nothing rather than an error */
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &first_uuid, 0, BIG_REC, buf, 16,
				    &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, 0);

	/* a write in the middle leaves the rest of the block alone */
	buf[0] = 0x5A;
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &first_uuid, 0, 4100, buf, 1,
				    &asize), E_OK);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &first_uuid, 0, 4099, buf, 3,
				    &asize), E_OK);
	KT_ASSERT_EQ(buf[0], pat(4099));
	KT_ASSERT_EQ(buf[1], 0x5A);
	KT_ASSERT_EQ(buf[2], pat(4101));

	Kfree(buf);

	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &first_uuid, rrec, 4, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 1);
	KT_ASSERT_EQ(rrec[0].recno, 0);
	KT_ASSERT_EQ(rrec[0].rectype, TSFS_REC_XTAD);
	KT_ASSERT_EQ(rrec[0].size, BIG_REC);

	/* cutting it short gives the blocks past the end back */
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &first_uuid, 0, 100), E_OK);
	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &first_uuid, rrec, 4, &cnt), E_OK);
	KT_ASSERT_EQ(rrec[0].size, 100);
}

/*
 * More records than the header block holds, and a metadata text too big
 * for it: both move to a run of their own and read back the same.
 */
LOCAL void test_outgrow( void )
{
	T_RREC		*rrec;
	TS_UUID		uuid;
	UB		*buf;
	SZ		asize = 0;
	INT		i, recno = -1, cnt = 0, bad = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &uuid), E_OK);

	/* Many records with a few bytes each: the bytes fill the inline
	   area, and what does not fit there -- bytes and table alike --
	   goes into blocks of its own */
	for ( i = 0; i < MANY_REC; i++ ) {
		KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_BIN, &recno), E_OK);
		KT_ASSERT_EQ(recno, i);
	}
	/* every one of them keeps the type and the bytes it was given */
	buf = (UB *)Kmalloc(SMALL_REC);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	for ( i = 0; i < MANY_REC; i++ ) {
		knl_memset(buf, (UB)(0x40 + i), SMALL_REC);
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, i, 0, buf, SMALL_REC, &asize), E_OK);
	}
	for ( i = 0; i < MANY_REC; i++ ) {
		knl_memset(buf, 0, SMALL_REC);
		KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, i, 0, buf, SMALL_REC, &asize), E_OK);
		if ( asize != SMALL_REC || buf[0] != (UB)(0x40 + i)
		  || buf[SMALL_REC - 1] != (UB)(0x40 + i) ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	Kfree(buf);

	rrec = (T_RREC *)Kmalloc(sizeof(T_RREC) * (MANY_REC + 2));
	KT_ASSERT(rrec != NULL);
	if ( rrec != NULL ) {
		KT_ASSERT_ER(ts_obj_lst_rec(bvol, &uuid, rrec, MANY_REC + 2, &cnt), E_OK);
		KT_ASSERT_EQ(cnt, MANY_REC);
		KT_ASSERT_EQ(rrec[MANY_REC - 1].rectype, TSFS_REC_BIN);
		KT_ASSERT_EQ((INT)rrec[MANY_REC - 1].size, SMALL_REC);
		Kfree(rrec);
	}

	/* and a text of more than the inline area holds */
	buf = (UB *)Kmalloc(BIG_META + 1);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	for ( i = 0; i < BIG_META; i++ ) {
		buf[i] = (UB)('a' + (i % 26));
	}
	KT_ASSERT(BIG_META > TSFSO_INLINE_BYTES);
	KT_ASSERT_ER(ts_obj_set_meta(bvol, &uuid, buf, BIG_META), E_OK);

	knl_memset(buf, 0, BIG_META);
	KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, buf, BIG_META, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, BIG_META);
	for ( i = 0, bad = 0; i < BIG_META; i++ ) {
		if ( buf[i] != (UB)('a' + (i % 26)) ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);

	/* a short text goes back into the header block, with the order of
	   the records put back in */
	KT_ASSERT_ER(ts_obj_set_meta(bvol, &uuid, (CONST UB *)"{\"n\":1}", 7), E_OK);
	knl_memset(buf, 0, BIG_META);
	KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, buf, BIG_META, &asize), E_OK);
	KT_ASSERT(has(buf, (INT)asize, "\"n\":1"));
	KT_ASSERT(has(buf, (INT)asize, "\"recordCount\":60"));
	KT_ASSERT(has(buf, (INT)asize, "{\"rid\":60,\"rt\":15,\"sub\":0}]"));
	Kfree(buf);

	/* it is not wanted any further */
	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_exists(bvol, &uuid), E_NOEXS);
}

/* Whether the records read back hold the marks, in this order */
LOCAL INT order_is( CONST TS_UUID *uuid, CONST UB *marks, INT n )
{
	UB	b = 0;
	SZ	asize = 0;
	INT	i, bad = 0;

	for ( i = 0; i < n; i++ ) {
		if ( ts_obj_rea_rec(bvol, uuid, i, 0, &b, 1, &asize) < E_OK
		  || asize != 1 || b != marks[i] ) bad++;
	}
	return bad;
}

/* records are put in, moved and taken out anywhere; types go with them */
LOCAL void test_order( void )
{
	T_RREC	rrec[8];
	TS_UUID	uuid;
	UB	b, *t;
	SZ	asize = 0;
	INT	i, pos = -1, cnt = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"order\"}", 16, &uuid), E_OK);
	for ( i = 0; i < 3; i++ ) {
		b = (UB)( 'a' + i );
		KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_XTAD, &pos), E_OK);
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, pos, 0, &b, 1, &asize), E_OK);
	}
	KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"abc", 3), 0);

	/* put in at 1: the others move down, its type sets its kind */
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &uuid, 1, 5, 2, &pos), E_OK);
	KT_ASSERT_EQ(pos, 1);
	b = 'x';
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, 1, 0, &b, 1, &asize), E_OK);
	KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"axbc", 4), 0);
	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &uuid, rrec, 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 4);
	KT_ASSERT_EQ(rrec[1].rt, 5);
	KT_ASSERT_EQ(rrec[1].sub, 2);
	KT_ASSERT_EQ(rrec[1].rectype, TSFS_REC_BIN);
	KT_ASSERT_EQ(rrec[2].rt, 1);
	KT_ASSERT_EQ(rrec[2].rectype, TSFS_REC_XTAD);

	/* a resource belongs to its record, wherever that goes */
	b = 'R';
	KT_ASSERT_ER(ts_obj_wri_res(bvol, &uuid, 3, 0, (CONST UB *)"png", &b, 1), E_OK);

	/* moved from 3 to 0 and from 1 to 2 */
	KT_ASSERT_ER(ts_obj_mov_rec(bvol, &uuid, 3, 0), E_OK);
	KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"caxb", 4), 0);
	KT_ASSERT_ER(ts_obj_mov_rec(bvol, &uuid, 1, 2), E_OK);
	KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"cxab", 4), 0);
	b = 0;
	KT_ASSERT_ER(ts_obj_rea_res(bvol, &uuid, 0, 0, &b, 1, &asize, NULL), E_OK);
	KT_ASSERT_EQ(b, (UB)'R');
	KT_ASSERT_ER(ts_obj_mov_rec(bvol, &uuid, 0, 4), E_NOEXS);

	/* the type changed, the kind with it */
	KT_ASSERT_ER(ts_obj_set_rtp(bvol, &uuid, 1, 1, 0), E_OK);
	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &uuid, rrec, 8, &cnt), E_OK);
	KT_ASSERT_EQ(rrec[1].rectype, TSFS_REC_XTAD);
	KT_ASSERT_EQ(rrec[1].rt, 1);

	/* the order is in the text, and the text set again keeps it */
	t = (UB *)Kmalloc(512);
	KT_ASSERT(t != NULL);
	if ( t != NULL ) {
		KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, t, 512, &asize), E_OK);
		KT_ASSERT(has(t, (INT)asize, "\"records\":[{\"rid\":3,"));
		KT_ASSERT_ER(ts_obj_set_meta(bvol, &uuid,
			(CONST UB *)"{\"name\":\"o2\",\"records\":[]}", 26), E_OK);
		KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"cxab", 4), 0);
		Kfree(t);
	}

	/* taken out from the front: the resource goes with the record */
	KT_ASSERT_ER(ts_obj_del_rec(bvol, &uuid, 0), E_OK);
	KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"xab", 3), 0);
	KT_ASSERT_ER(ts_obj_rea_res(bvol, &uuid, 0, 0, &b, 1, &asize, NULL), E_NOEXS);

	/* and it all holds over a remount */
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) return;
	KT_ASSERT_EQ(order_is(&uuid, (CONST UB *)"xab", 3), 0);
	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
}

/*
 * As many records as an object may have (more than the inline area holds
 * the placement table of): each its own byte and type, the order in the
 * metadata, one more refused, all of it over a remount, and the check of
 * the volume finding nothing wrong
 */
LOCAL void test_many_records( void )
{
	T_RREC		*rr;
	T_TSFSCK	*ck;
	TS_UUID		uuid;
	UB		b, *t;
	SZ		asize = 0;
	INT		i, pos = -1, cnt = 0, bad, round, was = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	rr = (T_RREC *)Kmalloc(sizeof(T_RREC) * ( TSFS_MAX_REC + 8 ));
	ck = (T_TSFSCK *)Kmalloc(sizeof(T_TSFSCK));
	t = (UB *)Kmalloc(16384);
	KT_ASSERT(rr != NULL && ck != NULL && t != NULL);
	if ( rr == NULL || ck == NULL || t == NULL ) goto out;

	/* what the check finds before, left by the tests before this one */
	knl_memset(ck, 0, sizeof(*ck));
	KT_ASSERT_ER(ts_obj_check(bvol, TSFSCK_FULL, ck, NULL, NULL), E_OK);
	was = ck->problems;
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"many\"}", 15, &uuid), E_OK);
	for ( i = 0; i < TSFS_MAX_REC; i++ ) {
		b = pat(i);
		KT_ASSERT_ER(ts_obj_ins_rec(bvol, &uuid, -1, ( i % 3 == 0 ) ? 1 : 5, (UINT)i, &pos), E_OK);
		KT_ASSERT_EQ(pos, i);
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, i, 0, &b, 1, &asize), E_OK);
	}
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &uuid, -1, 5, 0, &pos), E_LIMIT);
	KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, t, 16384, &asize), E_OK);
	KT_ASSERT(asize < 16384);		/* read whole */
	KT_ASSERT(has(t, (INT)asize, "\"recordCount\":256"));

	for ( round = 0; round < 2; round++ ) {
		KT_ASSERT_ER(ts_obj_lst_rec(bvol, &uuid, rr, TSFS_MAX_REC + 8, &cnt), E_OK);
		KT_ASSERT_EQ(cnt, TSFS_MAX_REC);
		for ( i = 0, bad = 0; i < cnt; i++ ) {
			b = 0;
			if ( ts_obj_rea_rec(bvol, &uuid, i, 0, &b, 1, &asize) < E_OK || b != pat(i)
			  || rr[i].rt != (UINT)( ( i % 3 == 0 ) ? 1 : 5 ) || rr[i].sub != (UINT)i ) bad++;
		}
		KT_ASSERT_EQ(bad, 0);
		/* a record in the middle taken out: the rest close up */
		if ( round == 0 ) {
			KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
			bvol = ts_obj_mount(ODEV);
			KT_ASSERT(bvol > 0);
			if ( bvol <= 0 ) goto out;
		}
	}
	KT_ASSERT_ER(ts_obj_del_rec(bvol, &uuid, 100), E_OK);
	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &uuid, rr, TSFS_MAX_REC + 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, TSFS_MAX_REC - 1);
	b = 0;
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, 100, 0, &b, 1, &asize), E_OK);
	KT_ASSERT_EQ(b, pat(101));

	/* the check of the whole volume: nothing more than before, nothing of the object */
	knl_memset(ck, 0, sizeof(*ck));
	KT_ASSERT_ER(ts_obj_check(bvol, TSFSCK_FULL, ck, NULL, NULL), E_OK);
	KT_ASSERT_EQ(ck->problems, was);
	KT_ASSERT_EQ(ck->found[TSFSCK_K_HEAD] + ck->found[TSFSCK_K_PART] + ck->found[TSFSCK_K_TABLE]
		     + ck->found[TSFSCK_K_DATA] + ck->found[TSFSCK_K_META], 0);
	KT_ASSERT(ck->records >= (UD)( TSFS_MAX_REC - 1 ));
	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
    out:
	if ( rr != NULL ) Kfree(rr);
	if ( ck != NULL ) Kfree(ck);
	if ( t != NULL ) Kfree(t);
}

/* ---------------------------------------------------------------- links */

/* A text of links to the objects given, one each, after `head` */
LOCAL INT link_text( UB *out, CONST TS_UUID *to, INT n )
{
	char	u[40];
	TS_UUID	v;
	INT	k = 0, i, m;
	CONST char *p;

	for ( p = "<document><p>"; *p != '\0'; p++ ) out[k++] = (UB)*p;
	for ( i = 0; i < n; i++ ) {
		for ( p = "<link id=\""; *p != '\0'; p++ ) out[k++] = (UB)*p;
		ts_uuid_to_str(&to[i], u, sizeof(u));
		for ( m = 0; u[m] != '\0'; m++ ) out[k++] = (UB)u[m];
		for ( p = "_0.xtad\" vobjid=\""; *p != '\0'; p++ ) out[k++] = (UB)*p;
		ts_gen_uuid(&v);
		ts_uuid_to_str(&v, u, sizeof(u));
		for ( m = 0; u[m] != '\0'; m++ ) out[k++] = (UB)u[m];
		for ( p = "\" width=\"100\"/>"; *p != '\0'; p++ ) out[k++] = (UB)*p;
	}
	for ( p = "</p></document>"; *p != '\0'; p++ ) out[k++] = (UB)*p;
	return k;
}

LOCAL INT refs( CONST TS_UUID *u )
{
	T_ROBJ	robj;

	if ( ts_obj_ref(bvol, u, &robj) < E_OK ) return -1;
	return robj.refcnt;
}

LOCAL BOOL on_gc( CONST TS_UUID *u )
{
	T_ROBJ	robj;

	return (BOOL)( ts_obj_ref(bvol, u, &robj) >= E_OK
		    && ( robj.flags & TSFSO_F_GARBAGE ) != 0 );
}

/* A document with one xmlTAD record of links to the objects given */
LOCAL ER make_doc( TS_UUID *doc, CONST TS_UUID *to, INT n, UB *txt )
{
	SZ	asize = 0;
	INT	recno = -1, len;
	ER	er;

	er = ts_obj_create(bvol, NULL, 0, doc);
	if ( er >= E_OK ) er = ts_obj_apd_rec(bvol, doc, TSFS_REC_XTAD, &recno);
	len = link_text(txt, to, n);
	if ( er >= E_OK ) er = ts_obj_wri_rec(bvol, doc, recno, 0, txt, len, &asize);
	return er;
}

/* the store reads the links of a document and counts them itself */
LOCAL void test_links( void )
{
	T_RLNK	lk[8];
	TS_UUID	a, b, x, d, to[4];
	T_ROBJ	robj;
	UB	*txt;
	SZ	asize = 0;
	INT	cnt = 0, len, i, ext;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	txt = (UB *)Kmalloc(LINK_MANY * 160 + 64);
	KT_ASSERT(txt != NULL);
	if ( txt == NULL ) return;

	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &a), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &b), E_OK);
	ts_gen_uuid(&x);			/* on no volume */

	/* two links to a, one to b, one off the volume */
	to[0] = a; to[1] = b; to[2] = a; to[3] = x;
	KT_ASSERT_ER(make_doc(&d, to, 4, txt), E_OK);
	KT_ASSERT_EQ(refs(&a), 0);		/* nothing until it is relinked */
	KT_ASSERT_ER(ts_obj_ref(bvol, &d, &robj), E_OK);
	KT_ASSERT((robj.flags & TSFSO_F_RELINK) != 0);
	KT_ASSERT((robj.flags & TSFSO_F_AUTOREF) != 0);
	KT_ASSERT_ER(ts_obj_relink(bvol, &d), E_OK);
	KT_ASSERT_EQ(refs(&a), 2);
	KT_ASSERT_EQ(refs(&b), 1);
	KT_ASSERT_ER(ts_obj_ref(bvol, &d, &robj), E_OK);
	KT_ASSERT((robj.flags & TSFSO_F_RELINK) == 0);
	KT_ASSERT_ER(ts_obj_lst_lnk(bvol, &d, lk, 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 4);
	for ( i = 0, ext = 0; i < cnt; i++ ) {
		if ( ( lk[i].flags & TSFS_LNK_EXTERNAL ) != 0 ) ext++;
		KT_ASSERT_EQ(lk[i].recno, 0);
	}
	KT_ASSERT_EQ(ext, 1);

	/* rewritten with one link to a: b falls to zero and is garbage */
	len = link_text(txt, &a, 1);
	KT_ASSERT_ER(ts_obj_rpl_rec(bvol, &d, 0, txt, len), E_OK);
	KT_ASSERT_ER(ts_obj_relink(bvol, &d), E_OK);
	KT_ASSERT_EQ(refs(&a), 1);
	KT_ASSERT_EQ(refs(&b), 0);
	KT_ASSERT(on_gc(&b));

	/* holds are counted apart: letting go of one not held is refused */
	KT_ASSERT_ER(ts_obj_link(bvol, &a), E_OK);
	KT_ASSERT_EQ(refs(&a), 2);
	KT_ASSERT_ER(ts_obj_unlink(bvol, &a), E_OK);
	KT_ASSERT_ER(ts_obj_unlink(bvol, &a), E_OBJ);
	KT_ASSERT_EQ(refs(&a), 1);

	/* the document goes, and its link with it */
	KT_ASSERT_ER(ts_obj_delete(bvol, &d), E_OK);
	KT_ASSERT_EQ(refs(&a), 0);
	KT_ASSERT(on_gc(&a));

	/* the power goes after a write: the next mount counts the links */
	KT_ASSERT_ER(ts_obj_link(bvol, &b), E_OK);	/* off the list */
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &d), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &d, TSFS_REC_XTAD, &i), E_OK);
	len = link_text(txt, &b, 1);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_AFTER_COMMIT), E_OK);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &d, 0, 0, txt, len, &asize), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE), E_OK);
	ts_obj_unmount(bvol);			/* it cannot finish anything */
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(txt); return; }
	KT_ASSERT_EQ(refs(&b), 2);
	KT_ASSERT_ER(ts_obj_ref(bvol, &d, &robj), E_OK);
	KT_ASSERT((robj.flags & TSFSO_F_RELINK) == 0);

	/* deleted while open: gone from the index, still readable, then reaped */
	KT_ASSERT_ER(ts_obj_orphan(bvol, &d), E_OK);
	KT_ASSERT_ER(ts_obj_exists(bvol, &d), E_NOEXS);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &d, 0, 0, txt, 16, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, 16);
	KT_ASSERT_ER(ts_obj_delete(bvol, &d), E_NOEXS);
	KT_ASSERT_ER(ts_obj_reap(bvol, &d), E_OK);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &d, 0, 0, txt, 16, &asize), E_NOEXS);
	KT_ASSERT_EQ(refs(&b), 1);
	KT_ASSERT_ER(ts_obj_unlink(bvol, &b), E_OK);

	/* an orphan the power left behind goes at the next mount */
	{
		UD	before = free_blocks();

		KT_ASSERT_ER(make_doc(&d, &a, 1, txt), E_OK);
		KT_ASSERT_ER(ts_obj_relink(bvol, &d), E_OK);
		KT_ASSERT_EQ(refs(&a), 1);
		KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_AFTER_COMMIT), E_OK);
		KT_ASSERT_ER(ts_obj_orphan(bvol, &d), E_OK);
		KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE), E_OK);
		ts_obj_unmount(bvol);
		bvol = ts_obj_mount(ODEV);
		KT_ASSERT(bvol > 0);
		if ( bvol <= 0 ) { Kfree(txt); return; }
		KT_ASSERT_ER(ts_obj_rea_rec(bvol, &d, 0, 0, txt, 16, &asize), E_NOEXS);
		KT_ASSERT_EQ(refs(&a), 0);
		KT_ASSERT_EQ(free_blocks(), before);
	}
	Kfree(txt);
}

/* links to more objects than one step moves */
LOCAL void test_many_links( void )
{
	TS_UUID	*to, d;
	UB	*txt;
	T_RLNK	*lk;
	INT	i, bad, cnt = 0, gone = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	to = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * LINK_MANY);
	txt = (UB *)Kmalloc(LINK_MANY * 160 + 64);
	lk = (T_RLNK *)Kmalloc(sizeof(T_RLNK) * ( LINK_MANY + 1 ));
	KT_ASSERT(to != NULL && txt != NULL && lk != NULL);
	if ( to == NULL || txt == NULL || lk == NULL ) return;

	for ( i = 0; i < LINK_MANY; i++ ) {
		KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &to[i]), E_OK);
	}
	KT_ASSERT_ER(make_doc(&d, to, LINK_MANY, txt), E_OK);
	KT_ASSERT_ER(ts_obj_relink(bvol, &d), E_OK);
	for ( i = 0, bad = 0; i < LINK_MANY; i++ ) {
		if ( refs(&to[i]) != 1 ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_ER(ts_obj_lst_lnk(bvol, &d, lk, LINK_MANY + 1, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, LINK_MANY);

	/* the document goes: every one of them is garbage, and collected */
	KT_ASSERT_ER(ts_obj_delete(bvol, &d), E_OK);
	for ( i = 0, bad = 0; i < LINK_MANY; i++ ) {
		if ( refs(&to[i]) != 0 || !on_gc(&to[i]) ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_ER(ts_obj_gc_all(bvol, &gone), E_OK);
	KT_ASSERT(gone >= LINK_MANY);
	KT_ASSERT_ER(ts_obj_exists(bvol, &to[0]), E_NOEXS);

	Kfree(to);
	Kfree(txt);
	Kfree(lk);
}

/* the count goes up and down, and zero puts the object on the list */
LOCAL void test_refcount( void )
{
	T_ROBJ	robj;
	TS_UUID	buf[4];
	INT	cnt = 0;

	if ( bvol <= 0 || !have_first ) KT_SKIP("no object");

	KT_ASSERT_ER(ts_obj_gc_list(bvol, NULL, buf, 4, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 0);			/* nothing is garbage yet */

	KT_ASSERT_ER(ts_obj_link(bvol, &first_uuid), E_OK);
	KT_ASSERT_ER(ts_obj_link(bvol, &first_uuid), E_OK);
	KT_ASSERT_ER(ts_obj_ref(bvol, &first_uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.refcnt, 2);

	/* an object that is referred to may not be deleted */
	KT_ASSERT_ER(ts_obj_delete(bvol, &first_uuid), E_OBJ);

	KT_ASSERT_ER(ts_obj_unlink(bvol, &first_uuid), E_OK);
	KT_ASSERT_ER(ts_obj_ref(bvol, &first_uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.refcnt, 1);
	KT_ASSERT((robj.flags & TSFSO_F_GARBAGE) == 0);

	/* the last reference puts it on the garbage list */
	KT_ASSERT_ER(ts_obj_unlink(bvol, &first_uuid), E_OK);
	KT_ASSERT_ER(ts_obj_ref(bvol, &first_uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.refcnt, 0);
	KT_ASSERT((robj.flags & TSFSO_F_GARBAGE) != 0);

	KT_ASSERT_ER(ts_obj_gc_list(bvol, NULL, buf, 4, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 1);
	KT_ASSERT_EQ(ts_uuid_cmp(&buf[0], &first_uuid), 0);

	/* below zero is refused */
	KT_ASSERT_ER(ts_obj_unlink(bvol, &first_uuid), E_OBJ);

	/* and a reference again takes it off the list */
	KT_ASSERT_ER(ts_obj_link(bvol, &first_uuid), E_OK);
	KT_ASSERT_ER(ts_obj_gc_list(bvol, NULL, buf, 4, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 0);
	KT_ASSERT_ER(ts_obj_ref(bvol, &first_uuid, &robj), E_OK);
	KT_ASSERT((robj.flags & TSFSO_F_GARBAGE) == 0);

	KT_ASSERT_ER(ts_obj_unlink(bvol, &first_uuid), E_OK);
}

/*
 * Collecting frees the blocks an object held, and an object that says it
 * may not be deleted stays on the list.
 */
LOCAL void test_collect( void )
{
	TS_UUID	uuid, buf[4];
	UB	*data;
	UD	before, after;
	SZ	asize = 0;
	INT	cnt = 0, recno = -1;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	before = free_blocks();
	KT_ASSERT(before > 0);

	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_XTAD, &recno), E_OK);

	data = (UB *)Kmalloc(BIG_REC);
	KT_ASSERT(data != NULL);
	if ( data == NULL ) return;
	knl_memset(data, 0x33, BIG_REC);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, 0, 0, data, BIG_REC, &asize), E_OK);
	KT_ASSERT_ER(ts_obj_wri_res(bvol, &uuid, TSFSO_ICON_REC, 0,
				    (CONST UB *)"ico", data, 300), E_OK);
	{
		/* the icon is its own part: read by its own call, listed once as ".ico" */
		T_TSFSRES	rl[4];
		SZ		isz = 0;
		UB		b4[4];

		KT_ASSERT_ER(ts_obj_get_icon(bvol, &uuid, NULL, 0, &isz), E_OK);
		KT_ASSERT_EQ(isz, 300);
		KT_ASSERT_ER(ts_obj_get_icon(bvol, &uuid, b4, 4, &isz), E_OK);
		KT_ASSERT_EQ(b4[0], 0x33);
		KT_ASSERT_ER(ts_obj_lst_res(bvol, &uuid, rl, 4, &cnt), E_OK);
		KT_ASSERT_EQ(cnt, 1);
		KT_ASSERT_EQ(rl[0].recno, TSFSO_ICON_REC);
		KT_ASSERT_EQ(rl[0].size, 300);
		cnt = 0;
	}
	Kfree(data);

	KT_ASSERT(free_blocks() < before);

	/* while it is referred to it is not on the list at all */
	KT_ASSERT_ER(ts_obj_link(bvol, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_gc_one(bvol, &uuid), E_OBJ);

	/* an object that may not be deleted goes on the list and stays */
	KT_ASSERT_ER(ts_obj_set_flags(bvol, &uuid, 0, TSFSO_F_DELETABLE), E_OK);
	KT_ASSERT_ER(ts_obj_unlink(bvol, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_gc_one(bvol, &uuid), E_RONLY);
	KT_ASSERT_ER(ts_obj_gc_list(bvol, NULL, buf, 4, &cnt), E_OK);
	KT_ASSERT(cnt >= 1);
	KT_ASSERT_ER(ts_obj_exists(bvol, &uuid), E_OK);

	/* once it may, collecting gives every block it held back */
	KT_ASSERT_ER(ts_obj_set_flags(bvol, &uuid, TSFSO_F_DELETABLE,
				      TSFSO_F_DELETABLE), E_OK);
	KT_ASSERT_ER(ts_obj_gc_one(bvol, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_exists(bvol, &uuid), E_NOEXS);

	after = free_blocks();
	tm_printf((UB*)"  free blocks: %d before, %d after\n",
		  (INT)before, (INT)after);
	KT_ASSERT_EQ(after, before);
}

/* collecting the whole volume takes the objects that may go */
LOCAL void test_collect_all( void )
{
	TS_UUID	keep, drop, buf[8];
	INT	cnt = 0, taken = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &keep), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &drop), E_OK);
	KT_ASSERT_ER(ts_obj_link(bvol, &keep), E_OK);
	KT_ASSERT_ER(ts_obj_unlink(bvol, &keep), E_OK);
	KT_ASSERT_ER(ts_obj_link(bvol, &drop), E_OK);
	KT_ASSERT_ER(ts_obj_unlink(bvol, &drop), E_OK);
	KT_ASSERT_ER(ts_obj_set_flags(bvol, &keep, 0, TSFSO_F_DELETABLE), E_OK);

	KT_ASSERT_ER(ts_obj_gc_all(bvol, &taken), E_OK);
	KT_ASSERT(taken >= 2);			/* drop and the earlier one */

	KT_ASSERT_ER(ts_obj_exists(bvol, &drop), E_NOEXS);
	KT_ASSERT_ER(ts_obj_exists(bvol, &keep), E_OK);

	/* the one that may not go is all that is left on the list */
	KT_ASSERT_ER(ts_obj_gc_list(bvol, NULL, buf, 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 1);
	KT_ASSERT_EQ(ts_uuid_cmp(&buf[0], &keep), 0);

	have_first = FALSE;			/* it was collected with the rest */

	/* let it go, so that the volume is left tidy */
	KT_ASSERT_ER(ts_obj_set_flags(bvol, &keep, TSFSO_F_DELETABLE,
				      TSFSO_F_DELETABLE), E_OK);
	KT_ASSERT_ER(ts_obj_gc_one(bvol, &keep), E_OK);
}

/*
 * The power goes at the moment the journal makes a change real. Before
 * the record there is nothing to put back and the object never existed;
 * after it the object comes back whole.
 */
LOCAL void test_crash( void )
{
	T_ROBJ		robj;
	CONST char	*json = "{\"name\":\"survivor\",\"refCount\":0}";
	TS_UUID		lost, kept;
	INT		len = s_len(json);

	if ( bvol <= 0 ) KT_SKIP("no volume");

	/* something has to be in the index, so that the root does not move
	   in a transaction that is then thrown away */
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &kept), E_OK);

	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_BEFORE_COMMIT), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)json, len, &lost), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE), E_OK);

	KT_ASSERT_ER(ts_sync_blk(bvol), E_OK);
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) return;

	/* no record was written, so the transaction never happened */
	KT_ASSERT_ER(ts_obj_exists(bvol, &lost), E_NOEXS);
	KT_ASSERT_ER(ts_obj_exists(bvol, &kept), E_OK);

	/* now the other side of the same moment */
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_AFTER_COMMIT), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)json, len, &kept), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE), E_OK);

	/* the blocks are not where they belong yet */
	KT_ASSERT(ts_obj_exists(bvol, &kept) < E_OK);

	KT_ASSERT_ER(ts_sync_blk(bvol), E_OK);
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) return;

	/* the record was written, so coming back puts the change in place */
	KT_ASSERT_ER(ts_obj_exists(bvol, &kept), E_OK);
	KT_ASSERT_ER(ts_obj_ref(bvol, &kept, &robj), E_OK);
	KT_ASSERT_EQ(blk_name(bvol, &kept)[0], (UB)'s');
	KT_ASSERT_EQ(robj.refcnt, 0);
}

/*
 * The same volume through the object API, which is what a program uses.
 * A volume opened with TSFS_STORE_BLK answers the calls the FAT backed
 * one answers.
 */
LOCAL void test_api( void )
{
	T_COBJ	cobj;
	T_ROBJ	robj;
	T_RVOL	rvol;
	TS_UUID	uuid, buf[8];
	UB	*data;
	SZ	asize = 0;
	ID	vol, od;
	INT	recno = -1, cnt = 0, taken = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_sync_blk(bvol), E_OK);
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = 0;

	vol = ts_opn_vol(ODEV, TSFS_STORE_BLK);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;

	KT_ASSERT_ER(ts_ref_vol(vol, &rvol), E_OK);
	KT_ASSERT_EQ(rvol.bsize, TSFSBLK_BLOCK_SIZE);

	cobj.json   = (CONST UB *)"{\"name\":\"through the api\",\"refCount\":0}";
	cobj.jsonsz = s_len("{\"name\":\"through the api\",\"refCount\":0}");
	KT_ASSERT_ER(ts_cre_obj(vol, &cobj, &uuid), E_OK);

	od = ts_opn_obj(vol, &uuid, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_XTAD, &recno), E_OK);
		KT_ASSERT_EQ(recno, 0);

		data = (UB *)Kmalloc(256);
		KT_ASSERT(data != NULL);
		if ( data != NULL ) {
			knl_memset(data, 0x77, 256);
			KT_ASSERT_ER(ts_wri_rec(od, 0, 0, data, 256, &asize), E_OK);
			knl_memset(data, 0, 256);
			KT_ASSERT_ER(ts_rea_rec(od, 0, 0, data, 256, &asize), E_OK);
			KT_ASSERT_EQ((INT)asize, 256);
			KT_ASSERT_EQ(data[255], 0x77);

			/* replaced whole through the same calls */
			knl_memset(data, 0x66, 256);
			KT_ASSERT_ER(ts_rpl_rec(od, 0, data, 100), E_OK);
			knl_memset(data, 0, 256);
			KT_ASSERT_ER(ts_rea_rec(od, 0, 0, data, 256, &asize), E_OK);
			KT_ASSERT_EQ((INT)asize, 100);
			KT_ASSERT_EQ(data[99], 0x66);
			knl_memset(data, 0x77, 256);
			KT_ASSERT_ER(ts_rpl_rec(od, 0, data, 256), E_OK);	/* as it was */

			/* a resource of the same object */
			KT_ASSERT_ER(ts_wri_res(od, 0, 0, (CONST UB *)"png",
						data, 200), E_OK);
			knl_memset(data, 0, 256);
			KT_ASSERT_ER(ts_rea_res(od, 0, 0, data, 256, &asize,
						NULL), E_OK);
			KT_ASSERT_EQ((INT)asize, 200);
			KT_ASSERT_EQ(data[199], 0x77);
			Kfree(data);
		}
		KT_ASSERT_ER(ts_set_nam(od, (CONST UB *)"by name"), E_OK);
		KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	}

	KT_ASSERT_ER(ts_ref_obj(vol, &uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.nrec, 1);
	KT_ASSERT_EQ(robj.size, 256);
	{
		UB	nb[8];

		KT_ASSERT_ER(ts_ref_nam(vol, &uuid, nb, sizeof(nb), NULL), E_OK);
		KT_ASSERT_EQ(nb[0], (UB)'b');
	}

	/* the reference count and the garbage list, through the API */
	KT_ASSERT_ER(ts_lnk_obj(vol, &uuid), E_OK);
	KT_ASSERT_ER(ts_lst_gc(vol, NULL, buf, 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 0);
	KT_ASSERT_ER(ts_unl_obj(vol, &uuid), E_OK);
	KT_ASSERT_ER(ts_lst_gc(vol, NULL, buf, 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 1);

	KT_ASSERT_ER(ts_gc_vol(vol, &taken), E_OK);
	KT_ASSERT(taken >= 1);
	KT_ASSERT_ER(ts_ref_obj(vol, &uuid, &robj), E_NOEXS);
	KT_ASSERT_ER(ts_lst_gc(vol, NULL, buf, 8, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, 0);		/* the list is empty, the volume is not:
					   objects that were never referred to
					   are not garbage */

	/* several changes as one transaction */
	KT_ASSERT_ER(ts_beg_trx(vol), E_OK);
	KT_ASSERT_ER(ts_cre_obj(vol, &cobj, &uuid), E_OK);
	KT_ASSERT_ER(ts_lnk_obj(vol, &uuid), E_OK);
	KT_ASSERT_ER(ts_end_trx(vol, TRUE), E_OK);
	KT_ASSERT_ER(ts_ref_obj(vol, &uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.refcnt, 1);

	/*
	 * Leave the volume with an object that has content, so that the
	 * host tools have something to read out of the image the run
	 * leaves behind.
	 */
	od = ts_opn_obj(vol, &uuid, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		data = (UB *)Kmalloc(600);
		KT_ASSERT(data != NULL);
		if ( data != NULL ) {
			for ( cnt = 0; cnt < 600; cnt++ ) {
				data[cnt] = (UB)('A' + (cnt % 26));
			}
			KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_XTAD, &recno), E_OK);
			KT_ASSERT_ER(ts_wri_rec(od, 0, 0, data, 600, &asize), E_OK);
			KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &recno), E_OK);
			KT_ASSERT_ER(ts_wri_rec(od, 1, 0, data, 64, &asize), E_OK);
			KT_ASSERT_ER(ts_wri_res(od, TSFS_ICON_REC, 0,
						(CONST UB *)"ico", data, 40), E_OK);
			Kfree(data);
		}
		KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	}

	KT_ASSERT_ER(ts_cls_vol(vol), E_OK);
}

/*
 * The times of an object (design 7.3): a write moves the time it was
 * updated by nanoseconds, the time of a change is that time on a
 * volume of version 5, the name and the flags do not move it, the
 * times are set and read back to the nanosecond, a time before 1985
 * is 0 and a nanosecond part of a second or more refused; the time it
 * was read moves as the last key that read the records closes, only
 * when it is not after the time it was updated.
 */
LOCAL UW rd32le( CONST UB *p );
LOCAL UD rd64le( CONST UB *p );

LOCAL BOOL ts_after( CONST T_TSFSTS *a, CONST T_TSFSTS *b )
{
	return (BOOL)( a->sec > b->sec || ( a->sec == b->sec && a->nsec > b->nsec ) );
}

LOCAL BOOL ts_same( CONST T_TSFSTS *a, CONST T_TSFSTS *b )
{
	return (BOOL)( a->sec == b->sec && a->nsec == b->nsec );
}

LOCAL void test_times( void )
{
	T_COBJ		cobj;
	T_TSFSTIM	t1, t2, t3, set;
	TS_UUID		uuid;
	UB		data[16];
	SZ		asize = 0;
	D		now = 0;
	ID		vol, od, od2;
	INT		recno = -1;

	vol = ts_opn_vol(ODEV, TSFS_STORE_BLK);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	cobj.json = NULL;
	cobj.jsonsz = 0;
	KT_ASSERT_ER(ts_cre_obj(vol, &cobj, &uuid), E_OK);
	knl_memset(data, 0x41, sizeof(data));

	od = ts_opn_obj(vol, &uuid, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od <= 0 ) { ts_cls_vol(vol); return; }
	KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &recno), E_OK);
	KT_ASSERT_ER(ts_wri_rec(od, recno, 0, data, 8, &asize), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t1), E_OK);
	/* two writes within the same second: the second is later by nanoseconds */
	KT_ASSERT_ER(ts_wri_rec(od, recno, 0, data, 8, &asize), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t2), E_OK);
	KT_ASSERT(ts_after(&t2.updated, &t1.updated));
	KT_ASSERT(ts_same(&t2.changed, &t2.updated));
	KT_ASSERT(!ts_after(&t2.made, &t2.updated));
	KT_ASSERT(t2.updated.nsec < 1000000000U);
	/* the same clock as the files: now is not before the time written */
	KT_ASSERT_ER(ts_get_real(&now), E_OK);
	KT_ASSERT(now / 1000000000LL > t2.updated.sec
		  || ( now / 1000000000LL == t2.updated.sec && (UW)( now % 1000000000LL ) >= t2.updated.nsec ));
	/* the name and the flags are not the contents */
	KT_ASSERT_ER(ts_set_nam(od, (CONST UB *)"timed"), E_OK);
	KT_ASSERT_ER(ts_set_flg_obj(od, 0, 0), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t3), E_OK);
	KT_ASSERT(ts_same(&t3.updated, &t2.updated));
	KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t3), E_OK);
	KT_ASSERT(ts_same(&t3.updated, &t2.updated));		/* a close is no change */

	/* read once: the time it was read passes the time it was updated, and then stays */
	od = ts_opn_obj(vol, &uuid, TFO_READ);
	KT_ASSERT(od > 0);
	KT_ASSERT_ER(ts_rea_rec(od, recno, 0, data, 8, &asize), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t1), E_OK);
	KT_ASSERT(ts_same(&t1.read, &t3.read));			/* not before the close */
	KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t1), E_OK);
	KT_ASSERT(ts_after(&t1.read, &t1.updated));
	od = ts_opn_obj(vol, &uuid, TFO_READ);
	KT_ASSERT_ER(ts_rea_rec(od, recno, 0, data, 8, &asize), E_OK);
	KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.read, &t1.read));			/* newer than the update: kept */

	/* written again, then read by two keys: the time moves as the last closes */
	od = ts_opn_obj(vol, &uuid, TFO_READ | TFO_WRITE);
	KT_ASSERT_ER(ts_wri_rec(od, recno, 0, data, 8, &asize), E_OK);
	KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	od = ts_opn_obj(vol, &uuid, TFO_READ);
	od2 = ts_opn_obj(vol, &uuid, TFO_READ);
	KT_ASSERT(od > 0 && od2 > 0);
	KT_ASSERT_ER(ts_rea_rec(od2, recno, 0, data, 8, &asize), E_OK);
	KT_ASSERT_ER(ts_cls_obj(od2), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t1), E_OK);
	KT_ASSERT(ts_same(&t1.read, &t2.read));
	KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t1), E_OK);
	KT_ASSERT(ts_after(&t1.read, &t1.updated));

	/* set and read back to the nanosecond; those not in the mask stay */
	set.made.sec     = 473385600LL + 100;	/* in 2000 */
	set.made.nsec    = 1;
	set.updated.sec  = 473385600LL + 200;
	set.updated.nsec = 123456789;
	set.read.sec     = 473385600LL + 300;
	set.read.nsec    = 999999999;
	KT_ASSERT_ER(knl_tsfs_set_tim(vol, &uuid, TSFS_TIM_UPDATED | TSFS_TIM_READ, &set), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.updated, &set.updated));
	KT_ASSERT(ts_same(&t2.read, &set.read));
	KT_ASSERT(ts_same(&t2.made, &t1.made));
	KT_ASSERT_ER(knl_tsfs_set_tim(vol, &uuid, TSFS_TIM_MADE, &set), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.made, &set.made));
	/* before 1985: 0; a nanosecond part of a second or more: refused */
	set.updated.sec  = -5;
	set.updated.nsec = 7;
	KT_ASSERT_ER(knl_tsfs_set_tim(vol, &uuid, TSFS_TIM_UPDATED, &set), E_OK);
	KT_ASSERT_ER(knl_tsfs_get_tim(vol, &uuid, &t2), E_OK);
	KT_ASSERT(t2.updated.sec == 0 && t2.updated.nsec == 0);
	set.updated.nsec = 1000000000U;
	KT_ASSERT_ER(knl_tsfs_set_tim(vol, &uuid, TSFS_TIM_UPDATED, &set), E_PAR);

	/* a volume of version 4: no table of times and no TSFSO_F_FMT6, the nanoseconds in the old fields */
	{
		UB	*b = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
		UD	blk = 0;
		ID	bv = ts_vol_blk_of(ODEV);
		INT	i, nz = 0;

		KT_ASSERT(b != NULL && bv > 0);
		if ( b != NULL && bv > 0 && ts_btree_lookup(bv, &uuid, &blk) >= E_OK
		  && ts_read_blk(bv, blk, b) >= E_OK ) {
			KT_ASSERT_EQ(rd32le(b + OB_FLAGS) & TSFSO_F_FMT6, 0);
			for ( i = OB_TIMES; i < TSFSO_HEAD_SIZE; i++ ) nz += ( b[i] != 0 );
			KT_ASSERT_EQ(nz, 0);
			KT_ASSERT(rd64le(b + OB_MADE) % 1000000000ULL == set.made.nsec);
		}
		if ( b != NULL ) Kfree(b);
	}

	KT_ASSERT_ER(ts_cls_vol(vol), E_OK);
}

/* ---------------------------------------------------------------- the times of version 6 */

LOCAL UW rd32le( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

LOCAL UD rd64le( CONST UB *p )
{
	return (UD)rd32le(p) | ( (UD)rd32le(p + 4) << 32 );
}

/* a small record is kept in the object block and takes no block of its own */
LOCAL void test_inline( void )
{
	TS_UUID	uuid;
	UB	buf[200];
	UD	before;
	SZ	asize = 0;
	INT	recno = -1, i;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_XTAD, &recno), E_OK);
	before = free_blocks();
	for ( i = 0; i < 200; i++ ) buf[i] = pat(i);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, recno, 0, buf, 200, &asize), E_OK);
	KT_ASSERT_EQ(free_blocks(), before);			/* no block taken */
	knl_memset(buf, 0, sizeof(buf));
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, recno, 0, buf, 200, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, 200);
	KT_ASSERT_EQ(buf[199], pat(199));

	/* grown past what may stay inline, it goes into a block */
	{
		UB	*big = (UB *)Kmalloc(BIG_REC);

		KT_ASSERT(big != NULL);
		if ( big != NULL ) {
			for ( i = 0; i < BIG_REC; i++ ) big[i] = pat(i + 1);
			KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, recno, 0, big, BIG_REC, &asize), E_OK);
			KT_ASSERT(free_blocks() < before);
			knl_memset(big, 0, BIG_REC);
			KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, recno, 0, big, BIG_REC, &asize), E_OK);
			KT_ASSERT_EQ((INT)asize, BIG_REC);
			KT_ASSERT_EQ(big[0], pat(1));
			KT_ASSERT_EQ(big[BIG_REC - 1], pat(BIG_REC));
			Kfree(big);
		}
	}
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &uuid, recno, 0), E_OK);
	KT_ASSERT_EQ(free_blocks(), before);			/* all given back */
	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
}

/* A place of an object block set and the block sealed and written back */
LOCAL ER bad_put( UD blk, UB *hdr, UB *pl, UB form, UD bytes, UD a )
{
	INT	i;

	pl[PL_FORM] = form;
	for ( i = 0; i < 8; i++ ) {
		pl[PL_BYTES + i] = (UB)( bytes >> ( 8 * i ) );
		pl[PL_A + i] = (UB)( a >> ( 8 * i ) );
	}
	(void)ts_blk_seal(bvol, hdr, TSFSBLK_MAGIC_OBJ, blk, rd64_le(hdr + OB_UUID + 8));
	return ts_write_blk(bvol, blk, hdr);
}

/*
 * Places of an object block that the medium may hold but the code may
 * not follow, each refused with an error instead of read or written
 * through: an inline place past the inline area, one whose bytes are
 * more than its units, a run of more bytes than memory holds for the
 * metadata, and the icon. A record's inline place past the area is
 * neither read nor written. The block put back as it was, the object
 * reads again and goes.
 */
LOCAL void test_bad_place( void )
{
	TS_UUID	uuid;
	UB	*hdr, *keep, buf[300], *pl;
	UD	blk = 0;
	SZ	asize = 0;
	INT	recno = -1, i, toff;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_XTAD, &recno), E_OK);
	for ( i = 0; i < 200; i++ ) buf[i] = pat(i);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, recno, 0, buf, 200, &asize), E_OK);
	KT_ASSERT_ER(ts_btree_lookup(bvol, &uuid, &blk), E_OK);
	hdr = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	keep = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(hdr != NULL && keep != NULL);
	if ( hdr == NULL || keep == NULL || blk == 0 ) {
		Kfree(hdr);
		Kfree(keep);
		return;
	}
	KT_ASSERT_ER(ts_read_blk(bvol, blk, keep), E_OK);
	KT_ASSERT_EQ(keep[OB_META + PL_FORM], F_INLINE);
	KT_ASSERT_EQ(keep[OB_PLACE + PL_FORM], F_INLINE);

	/* the metadata: inline past the area, more bytes than its units, a run of 2^62 bytes */
	knl_memcpy(hdr, keep, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(bad_put(blk, hdr, hdr + OB_META, F_INLINE, 3000, 4032 | ( (UD)56 << 16 )), E_OK);
	KT_ASSERT(ts_obj_get_meta(bvol, &uuid, buf, sizeof(buf), &asize) < E_OK);
	knl_memcpy(hdr, keep, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(bad_put(blk, hdr, hdr + OB_META, F_INLINE, 3000,
			     rd16_le(keep + OB_META + PL_A) | ( (UD)1 << 16 )), E_OK);
	KT_ASSERT(ts_obj_get_meta(bvol, &uuid, buf, sizeof(buf), &asize) < E_OK);
	knl_memcpy(hdr, keep, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(bad_put(blk, hdr, hdr + OB_META, F_RUN, (UD)1 << 62, blk), E_OK);
	KT_ASSERT(ts_obj_get_meta(bvol, &uuid, buf, sizeof(buf), &asize) < E_OK);

	/* the icon: a run of more bytes than the volume */
	knl_memcpy(hdr, keep, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(bad_put(blk, hdr, hdr + OB_ICON, F_RUN, (UD)1 << 40, blk), E_OK);
	KT_ASSERT(ts_obj_get_icon_at(bvol, &uuid, 0, buf, sizeof(buf), &asize) < E_OK);

	/* the record's place, in the placement table inline in the block */
	knl_memcpy(hdr, keep, TSFSBLK_BLOCK_SIZE);
	toff = (INT)rd16_le(keep + OB_PLACE + PL_A);
	KT_ASSERT(toff >= OB_INLINE && toff < TSFSBLK_BLOCK_SIZE - PE_SIZE);
	pl = hdr + toff + PE_PLACE;
	KT_ASSERT_EQ(pl[PL_FORM], F_INLINE);
	KT_ASSERT_ER(bad_put(blk, hdr, pl, F_INLINE, 3000, 4032 | ( (UD)56 << 16 )), E_OK);
	KT_ASSERT(ts_obj_rea_rec(bvol, &uuid, recno, 0, buf, 200, &asize) < E_OK);
	KT_ASSERT(ts_obj_wri_rec(bvol, &uuid, recno, 100, buf, 100, &asize) < E_OK);

	/* as it was */
	KT_ASSERT_ER(ts_write_blk(bvol, blk, keep), E_OK);
	knl_memset(buf, 0, sizeof(buf));
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, recno, 0, buf, 200, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, 200);
	KT_ASSERT_EQ(buf[199], pat(199));
	KT_ASSERT_ER(ts_obj_get_meta(bvol, &uuid, buf, sizeof(buf), &asize), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
	Kfree(hdr);
	Kfree(keep);
}

/*
 * Two records grown in turn cannot stay one run each: their bytes go
 * into several runs, which an extent tree lists. What was written reads
 * back, and cutting them gives every block back.
 */
LOCAL void test_extents( void )
{
	TS_UUID	uuid;
	UB	*blk;
	UD	before;
	SZ	asize = 0;
	INT	a = -1, b = -1, i, k, bad = 0;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	blk = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(blk != NULL);
	if ( blk == NULL ) return;
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_BIN, &a), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_BIN, &b), E_OK);
	/* what earlier tests left to be relinked is finished first: the
	   remount below would do it, and give back the orphan tree */
	KT_ASSERT_ER(ts_obj_tidy(bvol, NULL), E_OK);
	before = free_blocks();

	/* a block of each in turn: neither can grow in place */
	for ( i = 0; i < 12; i++ ) {
		for ( k = 0; k < TSFSBLK_BLOCK_SIZE; k++ ) blk[k] = (UB)( i * 3 + k );
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, a, (D)i * TSFSBLK_BLOCK_SIZE, blk,
					    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
		for ( k = 0; k < TSFSBLK_BLOCK_SIZE; k++ ) blk[k] = (UB)( i * 5 + k );
		KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, b, (D)i * TSFSBLK_BLOCK_SIZE, blk,
					    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
	}
	for ( i = 0; i < 12; i++ ) {
		KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, a, (D)i * TSFSBLK_BLOCK_SIZE, blk,
					    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
		if ( blk[7] != (UB)( i * 3 + 7 ) ) bad++;
		KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, b, (D)i * TSFSBLK_BLOCK_SIZE, blk,
					    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
		if ( blk[9] != (UB)( i * 5 + 9 ) ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);

	/* the same after the volume is opened again */
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(blk); return; }
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, a, 11 * TSFSBLK_BLOCK_SIZE, blk,
				    TSFSBLK_BLOCK_SIZE, &asize), E_OK);
	KT_ASSERT_EQ(blk[1], (UB)( 11 * 3 + 1 ));

	/* cut to half a block, then to nothing: every block comes back */
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &uuid, a, 100), E_OK);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, a, 0, blk, TSFSBLK_BLOCK_SIZE, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, 100);
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &uuid, a, 0), E_OK);
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &uuid, b, 0), E_OK);
	KT_ASSERT_EQ(free_blocks(), before);
	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
	Kfree(blk);
}

/*
 * A record replaced whole comes back either all old or all new after a
 * cut in the power, and a replacement that becomes real gives the old
 * blocks back.
 */
LOCAL void test_replace( void )
{
	TS_UUID	uuid;
	UB	*buf;
	UD	before;
	SZ	asize = 0;
	INT	recno = -1, i, bad;

	if ( bvol <= 0 ) KT_SKIP("no volume");

	buf = (UB *)Kmalloc(BIG_REC);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	/*
	 * What the tests before freed is not handed out until it is on the
	 * medium; a record written while some of it waits may come in two
	 * runs and a block of its tree, and the count below would differ by
	 * that block. Everything made real first: the record is one run.
	 */
	KT_ASSERT_ER(ts_jrnl_checkpoint(bvol), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &uuid), E_OK);
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &uuid, TSFS_REC_XTAD, &recno), E_OK);
	for ( i = 0; i < BIG_REC; i++ ) buf[i] = 'A';
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &uuid, recno, 0, buf, BIG_REC, &asize), E_OK);
	before = free_blocks();

	/* replaced: the new bytes, and the old blocks back once it is real */
	for ( i = 0; i < BIG_REC - 1000; i++ ) buf[i] = 'B';
	KT_ASSERT_ER(ts_obj_rpl_rec(bvol, &uuid, recno, buf, BIG_REC - 1000), E_OK);
	knl_memset(buf, 0, BIG_REC);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, recno, 0, buf, BIG_REC, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, BIG_REC - 1000);
	for ( i = 0, bad = 0; i < BIG_REC - 1000; i++ ) if ( buf[i] != 'B' ) bad++;
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_EQ(free_blocks(), before);			/* three blocks for three */

	/* the power goes before the commit: all of the old is there */
	for ( i = 0; i < BIG_REC; i++ ) buf[i] = 'C';
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_BEFORE_COMMIT), E_OK);
	KT_ASSERT_ER(ts_obj_rpl_rec(bvol, &uuid, recno, buf, BIG_REC), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE), E_OK);
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(buf); return; }
	knl_memset(buf, 0, BIG_REC);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, recno, 0, buf, BIG_REC, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, BIG_REC - 1000);
	for ( i = 0, bad = 0; i < BIG_REC - 1000; i++ ) if ( buf[i] != 'B' ) bad++;
	KT_ASSERT_EQ(bad, 0);

	/* the power goes after it: all of the new is there */
	for ( i = 0; i < BIG_REC; i++ ) buf[i] = 'D';
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_AFTER_COMMIT), E_OK);
	KT_ASSERT_ER(ts_obj_rpl_rec(bvol, &uuid, recno, buf, BIG_REC), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE), E_OK);
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(buf); return; }
	knl_memset(buf, 0, BIG_REC);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &uuid, recno, 0, buf, BIG_REC, &asize), E_OK);
	KT_ASSERT_EQ((INT)asize, BIG_REC);
	for ( i = 0, bad = 0; i < BIG_REC; i++ ) if ( buf[i] != 'D' ) bad++;
	KT_ASSERT_EQ(bad, 0);

	KT_ASSERT_ER(ts_obj_delete(bvol, &uuid), E_OK);
	Kfree(buf);
}

#define RD_TASKS	3
#define RD_ROUNDS	30
#define RD_BYTES	6000		/* two blocks: from the cache and the device */

LOCAL ID		rd_vol;
LOCAL TS_UUID		rd_uuid;
LOCAL volatile INT	rd_bad;
LOCAL ID		rd_sem;

/* One reader: the object opened and its record read whole, over and over */
LOCAL void rd_task( INT stacd, void *exinf )
{
	UB	*buf = (UB *)Kmalloc(RD_BYTES);
	SZ	asize;
	ID	od;
	INT	n, i, bad = 0;

	for ( n = 0; buf != NULL && n < RD_ROUNDS; n++ ) {
		od = ts_opn_obj(rd_vol, &rd_uuid, TFO_READ);
		if ( od <= 0 ) { bad++; continue; }
		if ( ts_rea_rec(od, 0, 0, buf, RD_BYTES, &asize) < E_OK || asize != RD_BYTES ) {
			bad++;
		} else {
			for ( i = 0; i < RD_BYTES; i++ ) {
				if ( buf[i] != pat(i) ) { bad++; break; }
			}
		}
		ts_cls_obj(od);
	}
	if ( buf == NULL ) bad++; else Kfree(buf);
	rd_bad += bad;
	tk_sig_sem(rd_sem, 1);
	tk_exd_tsk();
}

/*
 * Readers of one volume go together while a writer changes another
 * object of it: what they read is always whole.
 */
LOCAL void test_readers( void )
{
	T_COBJ	cobj;
	T_CSEM	csem;
	T_CTSK	ctsk;
	TS_UUID	other;
	UB	*data;
	SZ	asize;
	ID	od, id;
	INT	i, n;

	rd_vol = ts_opn_vol(ODEV, TSFS_STORE_BLK);
	KT_ASSERT(rd_vol > 0);
	if ( rd_vol <= 0 ) return;
	data = (UB *)Kmalloc(RD_BYTES);
	KT_ASSERT(data != NULL);
	if ( data == NULL ) { ts_cls_vol(rd_vol); return; }
	for ( i = 0; i < RD_BYTES; i++ ) data[i] = pat(i);

	cobj.json = NULL;
	cobj.jsonsz = 0;
	KT_ASSERT_ER(ts_cre_obj(rd_vol, &cobj, &rd_uuid), E_OK);
	KT_ASSERT_ER(ts_cre_obj(rd_vol, &cobj, &other), E_OK);
	od = ts_opn_obj(rd_vol, &rd_uuid, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &n), E_OK);
		KT_ASSERT_ER(ts_wri_rec(od, 0, 0, data, RD_BYTES, &asize), E_OK);
		ts_cls_obj(od);
	}

	csem.exinf = NULL;
	csem.sematr = TA_TFIFO;
	csem.isemcnt = 0;
	csem.maxsem = RD_TASKS;
	rd_sem = tk_cre_sem(&csem);
	rd_bad = 0;
	for ( i = 0; i < RD_TASKS; i++ ) {
		ctsk.exinf   = NULL;
		ctsk.tskatr  = TA_HLNG | TA_RNG0;
		ctsk.task    = (FP)rd_task;
		ctsk.itskpri = KT_PRI_MAIN;
		ctsk.stksz   = 16384;
		ctsk.assprc  = 0;
		id = tk_cre_tsk(&ctsk);
		KT_ASSERT(id > 0);
		if ( id > 0 ) KT_ASSERT_ER(tk_sta_tsk(id, i), E_OK);
	}
	/* the writer, meanwhile */
	od = ts_opn_obj(rd_vol, &other, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &n), E_OK);
		for ( i = 0; i < RD_ROUNDS; i++ ) {
			data[0] = (UB)i;
			KT_ASSERT_ER(ts_wri_rec(od, 0, 0, data, RD_BYTES, &asize), E_OK);
		}
		ts_cls_obj(od);
	}
	for ( i = 0; i < RD_TASKS; i++ ) {
		KT_ASSERT_ER(tk_wai_sem(rd_sem, 1, 60000), E_OK);
	}
	KT_ASSERT_EQ(rd_bad, 0);
	tk_del_sem(rd_sem);

	KT_ASSERT_ER(ts_del_obj(rd_vol, &rd_uuid), E_OK);
	KT_ASSERT_ER(ts_del_obj(rd_vol, &other), E_OK);
	KT_ASSERT_ER(ts_cls_vol(rd_vol), E_OK);
	Kfree(data);
}

/* ---------------------------------------------------------------- the log written past the lock */

LOCAL ID	ul_vol;
LOCAL TS_UUID	ul_uuid, ul_other;
LOCAL ID	ul_sem;
LOCAL ER	ul_er;

LOCAL void ul_task( INT stacd, void *exinf )
{
	SZ	asize;
	ID	od;

	(void)stacd;
	(void)exinf;
	od = ts_opn_obj(ul_vol, &ul_uuid, TFO_READ | TFO_WRITE);
	ul_er = ( od > 0 ) ? ts_wri_rec(od, 0, 0, "after", 5, &asize) : (ER)od;
	if ( od > 0 ) ts_cls_obj(od);
	tk_sig_sem(ul_sem, 1);
	tk_exd_tsk();
}

/*
 * A change closes its transaction while it holds the volume, and the
 * transaction goes into the log after the volume is let go. With the
 * log's writer held back, a change waits in its caller (closing the
 * object it wrote waits for what it changed, design 7.3), and meanwhile
 * another task opens, reads and closes another object of the same
 * volume without waiting for it, and sees the changed one's new size.
 * The change returns once the writer goes on.
 */
LOCAL void test_unlocked( void )
{
	T_COBJ		cobj;
	T_CSEM		csem;
	T_CTSK		ctsk;
	T_TSFSJRNL	j0, j1;
	T_ROBJ		robj;
	UB		got[8];
	SZ		asize;
	SYSTIM		t0, t1;
	ID		bv, od, id;
	INT		n, i;

	ul_vol = ts_opn_vol(ODEV, TSFS_STORE_BLK);
	KT_ASSERT(ul_vol > 0);
	if ( ul_vol <= 0 ) return;
	bv = ts_vol_blk_of(ODEV);
	KT_ASSERT(bv > 0);
	cobj.json = NULL;
	cobj.jsonsz = 0;
	KT_ASSERT_ER(ts_cre_obj(ul_vol, &cobj, &ul_uuid), E_OK);
	KT_ASSERT_ER(ts_cre_obj(ul_vol, &cobj, &ul_other), E_OK);
	od = ts_opn_obj(ul_vol, &ul_uuid, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &n), E_OK);
		KT_ASSERT_ER(ts_wri_rec(od, 0, 0, "st", 2, &asize), E_OK);
		ts_cls_obj(od);
	}
	od = ts_opn_obj(ul_vol, &ul_other, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &n), E_OK);
		KT_ASSERT_ER(ts_wri_rec(od, 0, 0, "other", 5, &asize), E_OK);
		ts_cls_obj(od);
	}
	csem.exinf = NULL;
	csem.sematr = TA_TFIFO;
	csem.isemcnt = 0;
	csem.maxsem = 1;
	ul_sem = tk_cre_sem(&csem);
	KT_ASSERT(ul_sem > 0);

	KT_ASSERT_ER(ts_jrnl_fault(bv, TSFSJ_FAULT_HOLD), E_OK);
	KT_ASSERT_ER(ts_jrnl_ref(bv, &j0), E_OK);
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)ul_task;
	ctsk.itskpri = KT_PRI_MAIN;
	ctsk.stksz   = 16384;
	ctsk.assprc  = 0;
	id = tk_cre_tsk(&ctsk);
	KT_ASSERT(id > 0);
	if ( id > 0 ) KT_ASSERT_ER(tk_sta_tsk(id, 0), E_OK);

	/* the change is closed and waits for the log */
	for ( i = 0; i < 500; i++ ) {
		KT_ASSERT_ER(ts_jrnl_ref(bv, &j1), E_OK);
		if ( j1.closed > j0.closed ) break;
		tk_dly_tsk(10);
	}
	KT_ASSERT(j1.closed > j0.closed);
	KT_ASSERT(j1.durable < j1.seq);
	KT_ASSERT_ER(tk_wai_sem(ul_sem, 1, 200), E_TMOUT);

	/* the volume is free meanwhile */
	tk_get_otm(&t0);
	od = ts_opn_obj(ul_vol, &ul_other, TFO_READ);
	KT_ASSERT(od > 0);
	if ( od > 0 ) {
		knl_memset(got, 0, sizeof(got));
		KT_ASSERT_ER(ts_rea_rec(od, 0, 0, got, 5, &asize), E_OK);
		KT_ASSERT(got[0] == 'o' && got[4] == 'r');
		KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	}
	KT_ASSERT_ER(ts_ref_obj(ul_vol, &ul_uuid, &robj), E_OK);
	KT_ASSERT_EQ(robj.size, 5);				/* "after", closed and not yet in the log */
	tk_get_otm(&t1);
	tm_printf((UB *)"  read and closed in %d ms while the change waited for the log\n",
		  (INT)( t1.lo - t0.lo ));
	KT_ASSERT(t1.lo - t0.lo < 1000);
	KT_ASSERT_ER(tk_wai_sem(ul_sem, 1, 0), E_TMOUT);	/* still waiting */

	KT_ASSERT_ER(ts_jrnl_fault(bv, TSFSJ_FAULT_NONE), E_OK);
	KT_ASSERT_ER(tk_wai_sem(ul_sem, 1, 10000), E_OK);
	KT_ASSERT_ER(ul_er, E_OK);
	KT_ASSERT_ER(ts_jrnl_ref(bv, &j1), E_OK);
	KT_ASSERT(j1.durable >= j0.seq + 1);

	tk_del_sem(ul_sem);
	KT_ASSERT_ER(ts_del_obj(ul_vol, &ul_uuid), E_OK);
	KT_ASSERT_ER(ts_del_obj(ul_vol, &ul_other), E_OK);
	KT_ASSERT_ER(ts_cls_vol(ul_vol), E_OK);
}

/* ---------------------------------------------------------------- the performance goals */

#define PF_OBJS		400		/* enough for the index to have two levels */
#define PF_SEQ		( 2 * 1024 * 1024 )	/* bytes written and read in a row */
#define PF_PASS		3		/* passes; the fastest is taken */
#define PF_CHUNK	( 64 * 1024 )	/* bytes a call */

LOCAL UD pf_us( void )
{
	SYSTIM_U	t;
	UW		ofs;

	(void)tk_get_otm_u(&t, &ofs);
	return (UD)t;
}

LOCAL void pf_io( T_TSFSBLK_CACHE *c )
{
	knl_memset(c, 0, sizeof(*c));
	(void)ts_cache_blk(bvol, c);
}

/*
 * Raw speed of the device: the same bytes in requests of the same size,
 * in the second quarter of the partition. Writing there destroys the
 * volume; reading does not.
 */
LOCAL UD pf_raw( UB *buf, BOOL wr )
{
	SZ	asz;
	UD	t0;
	INT	i;
	ID	dd = tk_opn_dev((UB *)ODEV, wr ? TD_UPDATE : TD_READ);

	if ( dd <= 0 ) return 0;
	t0 = pf_us();
	for ( i = 0; i < PF_SEQ / PF_CHUNK; i++ ) {
		if ( wr ) {
			(void)tk_swri_dev(dd, (W)( 8192 + i * ( PF_CHUNK / 512 ) ), buf, PF_CHUNK, &asz);
		} else {
			(void)tk_srea_dev(dd, (W)( 8192 + i * ( PF_CHUNK / 512 ) ), buf, PF_CHUNK, &asz);
		}
	}
	if ( wr ) (void)tk_swri_dev(dd, TDN_FLUSH, NULL, 0, &asz);
	t0 = pf_us() - t0;
	tk_cls_dev(dd, 0);
	return t0;
}

/* The least of two times, one of them not yet taken (0) */
LOCAL UD pf_min( UD a, UD b )
{
	return ( a == 0 || b < a ) ? b : a;
}

/*
 * The goals of design 11.12, on a volume made for them: what can be
 * counted is held to its goal; the times are shown, and held to theirs
 * where the machine's own speed does not decide them.
 */
LOCAL void test_perf( void )
{
	T_TSFSBLK_CACHE	a, b;
	T_TSFSJRNL	j0, j1;
	TS_UUID		*ids, target, big[PF_PASS];
	UB		*buf;
	SZ		asize;
	UD		t0, raw_w = 0, raw_r = 0, fs_w = 0, fs_r = 0, mount_us, commit_us;
	INT		i, k, recno = -1;
	CONST char	*doc = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>a small document</p></document></tad>";

	ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * PF_OBJS);
	buf = (UB *)Kmalloc(PF_CHUNK);
	KT_ASSERT(ids != NULL && buf != NULL);
	if ( ids == NULL || buf == NULL ) return;
	for ( i = 0; i < PF_CHUNK; i++ ) buf[i] = pat(i);

	if ( bvol > 0 ) ts_obj_unmount(bvol);
	bvol = 0;
	for ( k = 0; k < PF_PASS; k++ ) raw_w = pf_min(raw_w, pf_raw(buf, TRUE));
	KT_ASSERT(ts_format_blk(ODEV, "TessronOS perf") >= E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(ids); Kfree(buf); return; }

	/* making an object: one transaction */
	KT_ASSERT_ER(ts_jrnl_ref(bvol, &j0), E_OK);
	for ( i = 0; i < PF_OBJS; i++ ) {
		KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &ids[i]), E_OK);
	}
	KT_ASSERT_ER(ts_jrnl_ref(bvol, &j1), E_OK);
	tm_printf((UB *)"  PERF create: %d transactions for %d objects\n",
		  (INT)( j1.seq - j0.seq ), PF_OBJS);
	KT_ASSERT_EQ((INT)( j1.seq - j0.seq ), PF_OBJS);

	/* a small document in the last one */
	target = ids[PF_OBJS - 1];
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &target, TSFS_REC_XTAD, &recno), E_OK);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &target, recno, 0, doc, s_len(doc), &asize), E_OK);

	/* the commit: what it writes, and how long it takes */
	KT_ASSERT_ER(ts_sync_blk(bvol), E_OK);
	KT_ASSERT_ER(ts_obj_begin(bvol), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &big[0]), E_OK);
	pf_io(&a);
	t0 = pf_us();
	KT_ASSERT_ER(ts_obj_end(bvol, TRUE), E_OK);
	commit_us = pf_us() - t0;
	pf_io(&b);
	tm_printf((UB *)"  PERF commit: %d writes, %d flushes, %d us\n",
		  (INT)( b.writes - a.writes ), (INT)( b.flushes - a.flushes ), (INT)commit_us);

	/* mounting with the journal empty */
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	t0 = pf_us();
	bvol = ts_obj_mount(ODEV);
	mount_us = pf_us() - t0;
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(ids); Kfree(buf); return; }
	tm_printf((UB *)"  PERF mount: %d us\n", (INT)mount_us);
	KT_ASSERT(mount_us < 100000);

	/* opening by UUID with the top of the tree in memory: the leaf and the object block */
	KT_ASSERT_ER(ts_obj_exists(bvol, &ids[0]), E_OK);	/* the root in the cache */
	pf_io(&a);
	{
		T_ROBJ	r;

		KT_ASSERT_ER(ts_obj_ref(bvol, &target, &r), E_OK);
	}
	pf_io(&b);
	tm_printf((UB *)"  PERF open: %d reads\n", (INT)( b.reads - a.reads ));
	KT_ASSERT((INT)( b.reads - a.reads ) <= 2);

	/* and its small document, with nothing more read */
	pf_io(&a);
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &target, recno, 0, buf, PF_CHUNK, &asize), E_OK);
	pf_io(&b);
	tm_printf((UB *)"  PERF small document: %d reads\n", (INT)( b.reads - a.reads ));
	KT_ASSERT_EQ((INT)( b.reads - a.reads ), 0);
	for ( i = 0; i < PF_CHUNK; i++ ) buf[i] = pat(i);

	/* in a row, against the device itself: the writes made one change,
	   as a program saving a large record does; each pass a new record */
	for ( k = 0; k < PF_PASS; k++ ) {
		if ( k > 0 ) KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &big[k]), E_OK);
		KT_ASSERT_ER(ts_obj_apd_rec(bvol, &big[k], TSFS_REC_BIN, &recno), E_OK);
		pf_io(&a);
		t0 = pf_us();
		KT_ASSERT_ER(ts_obj_begin(bvol), E_OK);
		for ( i = 0; i < PF_SEQ / PF_CHUNK; i++ ) {
			KT_ASSERT_ER(ts_obj_wri_rec(bvol, &big[k], recno, (D)i * PF_CHUNK, buf, PF_CHUNK, &asize), E_OK);
		}
		KT_ASSERT_ER(ts_obj_end(bvol, TRUE), E_OK);
		fs_w = pf_min(fs_w, pf_us() - t0);
		pf_io(&b);
		if ( k == 0 ) {
			tm_printf((UB *)"  PERF %d bytes written: %d writes, %d flushes\n", PF_SEQ,
				  (INT)( b.writes - a.writes ), (INT)( b.flushes - a.flushes ));
		}
	}
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);		/* nothing of it in the cache */
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) { Kfree(ids); Kfree(buf); return; }
	for ( k = 0; k < PF_PASS; k++ ) {
		t0 = pf_us();
		for ( i = 0; i < PF_SEQ / PF_CHUNK; i++ ) {
			KT_ASSERT_ER(ts_obj_rea_rec(bvol, &big[k], recno, (D)i * PF_CHUNK, buf, PF_CHUNK, &asize), E_OK);
		}
		fs_r = pf_min(fs_r, pf_us() - t0);
		for ( i = 0; i < PF_CHUNK; i++ ) {
			if ( buf[i] != pat(i) ) break;
		}
		KT_ASSERT_EQ(i, PF_CHUNK);	/* the last piece read back is what was written */
		raw_r = pf_min(raw_r, pf_raw(buf, FALSE));
		for ( i = 0; i < PF_CHUNK; i++ ) buf[i] = pat(i);
	}
	tm_printf((UB *)"  PERF sequential: write %d%% of the device (%d / %d us), "
		  "read %d%% (%d / %d us)\n",
		  (INT)( fs_w > 0 ? raw_w * 100 / fs_w : 0 ), (INT)fs_w, (INT)raw_w,
		  (INT)( fs_r > 0 ? raw_r * 100 / fs_r : 0 ), (INT)fs_r, (INT)raw_r);
	/* one pass on QEMU differs from the next by half again, so the goal
	   of 80% is judged on the machine itself (design 14.8); here what a
	   request per block (5% and 17%) would fall under. The bound is 25%:
	   a virtual NVMe disk under a hypervisor, 2MB taking 10 to 20 ms,
	   gives 37% to 51% from one run to the next */
	KT_ASSERT(fs_r * 25 <= raw_r * 100);
	KT_ASSERT(fs_w * 25 <= raw_w * 100);

	if ( bvol > 0 ) ts_obj_unmount(bvol);
	bvol = 0;
	KT_ASSERT(ts_format_blk(ODEV, "TessronOS test") >= E_OK);
	bvol = ts_obj_mount(ODEV);
	Kfree(ids);
	Kfree(buf);
}

/* ---------------------------------------------------------------- cuts and the patrol */

#define CUT_OLD		9000		/* bytes of the record before */
#define CUT_NEW		12000		/* and after it is replaced */
#define CUT_POINTS	60		/* cut points tried at most */

/* A record of links to `a` (n of them) filled out to `size` with `fill` */
LOCAL INT cut_text( UB *out, CONST TS_UUID *a, INT n, INT size, UB fill )
{
	TS_UUID	to[2];
	INT	k;

	to[0] = *a;
	to[1] = *a;
	k = link_text(out, to, n);
	while ( k < size ) out[k++] = fill;
	return k;
}

/* How many links to `a` the record 0 of `d` holds now, or -1 */
LOCAL INT links_to( CONST TS_UUID *d, CONST TS_UUID *a, UB *buf, INT max, SZ *p_len )
{
	char	u[40];
	SZ	len = 0;
	INT	i, k, n = 0, m;

	*p_len = 0;
	if ( ts_obj_rea_rec(bvol, d, 0, 0, buf, max, &len) < E_OK ) {
		return ( ts_obj_exists(bvol, d) >= E_OK ) ? 0 : -1;
	}
	*p_len = len;
	ts_uuid_to_str(a, u, sizeof(u));
	m = s_len(u);
	for ( i = 0; i + m <= (INT)len; i++ ) {
		for ( k = 0; k < m && buf[i + k] == (UB)u[k]; k++ ) ;
		if ( k == m ) n++;
	}
	return n;
}

/*
 * One run of the work a cut is tried on: a record replaced whole, the
 * links counted again, a new document made, an object deleted.
 */
LOCAL void cut_work( CONST TS_UUID *d0, CONST TS_UUID *a, CONST TS_UUID *x, UB *txt )
{
	TS_UUID	d1;
	INT	len;

	len = cut_text(txt, a, 2, CUT_NEW, 'N');
	(void)ts_obj_rpl_rec(bvol, d0, 0, txt, len);
	(void)ts_obj_relink(bvol, d0);
	if ( make_doc(&d1, a, 1, txt) >= E_OK ) {
		(void)ts_obj_relink(bvol, &d1);
	}
	(void)ts_obj_delete(bvol, x);
}

/* A fresh volume with the objects the work starts from */
LOCAL ER cut_setup( TS_UUID *d0, TS_UUID *a, TS_UUID *x, UB *txt )
{
	INT	recno = -1, len;
	SZ	asize = 0;
	ER	er;

	if ( bvol > 0 ) ts_obj_unmount(bvol);
	bvol = 0;
	er = ts_format_blk(ODEV, "TessronOS cut");
	if ( er < E_OK ) return er;
	bvol = ts_obj_mount(ODEV);
	if ( bvol <= 0 ) return (ER)bvol;
	er = ts_obj_create(bvol, NULL, 0, a);
	if ( er >= E_OK ) er = ts_obj_create(bvol, NULL, 0, x);
	if ( er >= E_OK ) er = ts_obj_create(bvol, NULL, 0, d0);
	if ( er >= E_OK ) er = ts_obj_apd_rec(bvol, d0, TSFS_REC_XTAD, &recno);
	len = cut_text(txt, a, 1, CUT_OLD, 'O');
	if ( er >= E_OK ) er = ts_obj_wri_rec(bvol, d0, 0, 0, txt, len, &asize);
	if ( er >= E_OK ) er = ts_obj_relink(bvol, d0);
	if ( er >= E_OK ) er = ts_sync_blk(bvol);
	return er;
}

/*
 * The power cut after each write of the work in turn. Whatever the
 * point, the volume opens writable, the record is all old or all new,
 * the count of `a` is the links the documents on the volume hold, and
 * the patrol finds nothing damaged.
 */
LOCAL void test_cut_sweep( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSSCRUB	sc;
	TS_UUID		d0, a, x;
	TS_UUID		list[8];
	UB		*txt, *buf;
	UD		w = 0, k, step;
	SZ		len;
	INT		bad = 0, tries = 0, n, i, cnt, links;

	txt = (UB *)Kmalloc(CUT_NEW + 64);
	buf = (UB *)Kmalloc(CUT_NEW + 64);
	KT_ASSERT(txt != NULL && buf != NULL);
	if ( txt == NULL || buf == NULL ) return;

	/* how many writes the work makes */
	KT_ASSERT_ER(cut_setup(&d0, &a, &x, txt), E_OK);
	KT_ASSERT_ER(ts_cut_blk(bvol, 0, NULL), E_OK);
	cut_work(&d0, &a, &x, txt);
	KT_ASSERT_ER(ts_sync_blk(bvol), E_OK);
	KT_ASSERT_ER(ts_cut_blk(bvol, 0, &w), E_OK);
	KT_ASSERT(w > 10);
	step = ( w + CUT_POINTS - 1 ) / CUT_POINTS;
	tm_printf((UB *)"  the work makes %d writes; a cut every %d\n", (INT)w, (INT)step);

	for ( k = 1; k <= w; k += step ) {
		if ( cut_setup(&d0, &a, &x, txt) < E_OK ) { bad++; break; }
		ts_cut_blk(bvol, k, NULL);
		cut_work(&d0, &a, &x, txt);
		ts_obj_unmount(bvol);		/* nothing more reaches the medium */
		bvol = ts_obj_mount(ODEV);
		if ( bvol <= 0 ) { bad++; tm_printf((UB *)"  cut %d: no mount\n", (INT)k); break; }
		tries++;

		ts_ref_vol_blk(bvol, &sb);
		if ( ( sb.state & TSFSBLK_ST_ERROR ) != 0 ) {
			bad++;
			tm_printf((UB *)"  cut %d: the volume says it is damaged\n", (INT)k);
			continue;
		}
		/* the record: all old or all new */
		n = links_to(&d0, &a, buf, CUT_NEW + 64, &len);
		if ( !( ( n == 1 && len == CUT_OLD && buf[CUT_OLD - 1] == 'O' )
		     || ( n == 2 && len == CUT_NEW && buf[CUT_NEW - 1] == 'N' ) ) ) {
			bad++;
			tm_printf((UB *)"  cut %d: record of %d bytes, %d links\n", (INT)k, (INT)len, n);
			continue;
		}
		/* the count: every document's links, the new one's too if it is there */
		links = n;
		if ( ts_obj_list(bvol, NULL, list, 8, &cnt) >= E_OK ) {
			for ( i = 0; i < cnt; i++ ) {
				if ( ts_uuid_cmp(&list[i], &d0) == 0 || ts_uuid_cmp(&list[i], &a) == 0
				  || ts_uuid_cmp(&list[i], &x) == 0 ) continue;
				n = links_to(&list[i], &a, buf, CUT_NEW + 64, &len);
				if ( n > 0 ) links += n;
			}
		}
		if ( refs(&a) != links ) {
			bad++;
			tm_printf((UB *)"  cut %d: count %d, links %d\n", (INT)k, refs(&a), links);
			continue;
		}
		if ( ts_obj_scrub(bvol, TRUE, &sc) < E_OK || sc.bad != 0 ) {
			bad++;
			tm_printf((UB *)"  cut %d: the patrol found %d\n", (INT)k, (INT)sc.bad);
		}
	}
	tm_printf((UB *)"  %d cuts tried\n", tries);
	KT_ASSERT(tries > 0);
	KT_ASSERT_EQ(bad, 0);
	Kfree(txt);
	Kfree(buf);
}

/* Write one block of the device behind the volume's back */
LOCAL ER spoil_blk( UD blk )
{
	UB	*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	SZ	asize;
	ID	dd;
	ER	er;

	if ( buf == NULL ) return E_NOMEM;
	knl_memset(buf, 0xA5, TSFSBLK_BLOCK_SIZE);
	dd = tk_opn_dev((UB *)ODEV, TD_UPDATE);
	er = ( dd > 0 ) ? tk_swri_dev(dd, (W)( blk * TSFSBLK_SECT_PER_BLK ), buf,
				       TSFSBLK_BLOCK_SIZE, &asize) : (ER)dd;
	if ( dd > 0 ) tk_cls_dev(dd, 0);
	Kfree(buf);
	return er;
}

/*
 * The patrol reads what the medium holds, past the cache: a superblock
 * and a group head spoilt there are written again from the good copies,
 * a node of the index spoilt is found and stops the volume writing.
 */
LOCAL void test_scrub( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSSCRUB	sc;
	TS_UUID		d0, a, x;
	UB		*txt;
	UD		root = 0, nodes = 0;

	txt = (UB *)Kmalloc(CUT_NEW + 64);
	KT_ASSERT(txt != NULL);
	if ( txt == NULL ) return;
	KT_ASSERT_ER(cut_setup(&d0, &a, &x, txt), E_OK);
	Kfree(txt);
	if ( bvol <= 0 ) return;

	KT_ASSERT_ER(ts_obj_scrub(bvol, TRUE, &sc), E_OK);
	KT_ASSERT_EQ(sc.bad, 0);
	KT_ASSERT(sc.checked > 10);
	tm_printf((UB *)"  %d blocks checked\n", (INT)sc.checked);

	/* the older superblock and the head of group 1 */
	KT_ASSERT_ER(ts_ref_vol_blk(bvol, &sb), E_OK);
	KT_ASSERT_ER(spoil_blk(( sb.generation + 1 ) & 1), E_OK);
	KT_ASSERT_ER(spoil_blk(sb.journal_start + sb.journal_blocks + sb.ag_blocks), E_OK);
	KT_ASSERT_ER(ts_obj_scrub(bvol, FALSE, &sc), E_OK);
	KT_ASSERT_EQ(sc.bad, 2);
	KT_ASSERT_EQ(sc.repaired, 2);
	KT_ASSERT_ER(ts_obj_scrub(bvol, FALSE, &sc), E_OK);
	KT_ASSERT_EQ(sc.bad, 0);			/* put right */
	KT_ASSERT_ER(ts_ref_vol_blk(bvol, &sb), E_OK);
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);

	/* a node of the index: no second copy of it */
	KT_ASSERT_ER(ts_get_root_blk(bvol, &root, &nodes), E_OK);
	KT_ASSERT(root != 0);
	KT_ASSERT_ER(spoil_blk(root), E_OK);
	KT_ASSERT_ER(ts_obj_scrub(bvol, FALSE, &sc), E_OK);
	KT_ASSERT(sc.bad >= 1);
	KT_ASSERT_EQ(sc.first_bad, root);
	KT_ASSERT_ER(ts_ref_vol_blk(bvol, &sb), E_OK);
	KT_ASSERT(( sb.state & TSFSBLK_ST_ERROR ) != 0);
	KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &x), E_RONLY);

	/* made again, for the suites after this one */
	ts_obj_unmount(bvol);
	bvol = 0;
	KT_ASSERT(ts_format_blk(ODEV, "TessronOS test") >= E_OK);
}

/*
 * A program started from a record shares its image (design 5.1): while
 * one process of it waits for a message, another started from the same
 * record maps the waiting one's pages (a load counted as a hit), and
 * after ten such pairs have ended, and the program started alone ten
 * times more, every page is back. The object written again is read
 * again, not taken from an image kept of it.
 */
IMPORT UD knl_pf_free_count( INT zone );
IMPORT BOOL knl_pt_reclaim( void );
#if TS_NETSTACK_NETBSD
IMPORT UD knl_rump_pages( void );
#endif

LOCAL UD sh_free( void )
{
#if TS_NETSTACK_NETBSD
	UD	r, f;

	do {
		r = knl_rump_pages();
		f = knl_pf_free_count(-1);
	} while ( knl_rump_pages() != r );
	return f + r;
#else
	return knl_pf_free_count(-1);
#endif
}

/* The program in the record started with the argument: its process, or an error */
LOCAL ID sh_start( ID vol, CONST TS_UUID *u, UW code, UW wait )
{
	T_CPRC	cprc;
	UW	arg[2];

	arg[0] = code;
	arg[1] = wait;
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = arg;
	cprc.argsz  = sizeof(arg);
	return ts_cre_prc_obj(vol, u, &cprc);
}

LOCAL INT sh_wait( ID pid )
{
	T_PSTS	psts;

	psts.exitcd = -1;
	if ( ts_wai_prc(pid, &psts, 5000) < E_OK ) return -1;
	return psts.exitcd;
}

LOCAL void test_shared_program( void )
{
	CONST char *meta =
		"{\"name\":\"hello\",\"refCount\":0,"
		"\"tessronos\":{\"exec\":{\"record\":0,\"arch\":\"aarch64\"}}}";
	T_COBJ	cobj;
	T_TSMSG	msg;
	TS_UUID	u;
	UB	*buf;
	SZ	asize;
	UW	hits0, hits1, reads0, reads1;
	UD	before, now = 0;
	INT	fd, n, recno = -1, total = 0, i, t;
	ID	vol, od, a, b;

	fd = fs_open("/boot/HELLO.ELF", O_RDONLY);
	if ( fd < 0 ) KT_SKIP("no program to store");
	vol = ts_opn_vol(ODEV, TSFS_STORE_BLK);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) {
		fs_close(fd);
		return;
	}
	cobj.json = (CONST UB *)meta;
	cobj.jsonsz = s_len(meta);
	KT_ASSERT_ER(ts_cre_obj(vol, &cobj, &u), E_OK);
	od = ts_opn_obj(vol, &u, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	buf = (UB *)Kmalloc(4096);
	KT_ASSERT(buf != NULL);
	if ( od > 0 && buf != NULL ) {
		KT_ASSERT_ER(ts_apd_rec(od, TSFS_REC_BIN, &recno), E_OK);
		while ( ( n = fs_read(fd, buf, 4096) ) > 0 ) {
			KT_ASSERT_ER(ts_wri_rec(od, 0, total, buf, n, &asize), E_OK);
			total += n;
		}
	}
	fs_close(fd);
	if ( buf != NULL ) Kfree(buf);
	if ( od > 0 ) KT_ASSERT_ER(ts_cls_obj(od), E_OK);

	/* once, so that what the first start makes for good is there before counting */
	KT_ASSERT_EQ(sh_wait(sh_start(vol, &u, 5, 0)), 5);
	tk_dly_tsk(500);
	(void)knl_pt_reclaim();
	before = sh_free();
	knl_elf_counts(&hits0, &reads0);

	msg.type = 0x1234;
	msg.from = 0;
	msg.size = 4;
	msg.body[1] = msg.body[2] = msg.body[3] = 0;
	for ( i = 0; i < 10; i++ ) {
		a = sh_start(vol, &u, 0, 1);		/* waits for a message */
		KT_ASSERT(a > 0);
		if ( a <= 0 ) break;
		b = sh_start(vol, &u, (UW)( 20 + i ), 0);
		KT_ASSERT(b > 0);
		KT_ASSERT_EQ(sh_wait(b), 20 + i);
		tk_dly_tsk(50);
		msg.body[0] = (UB)( 40 + i );
		KT_ASSERT_ER(ts_snd_msg(a, &msg, 1000), E_OK);
		KT_ASSERT_EQ(sh_wait(a), 40 + i);
	}
	for ( i = 0; i < 10; i++ ) {
		KT_ASSERT_EQ(sh_wait(sh_start(vol, &u, (UW)i, 0)), i);
	}
	knl_elf_counts(&hits1, &reads1);
	tm_printf((UB *)"  %d loads shared, %d read\n", (INT)( hits1 - hits0 ), (INT)( reads1 - reads0 ));
	KT_ASSERT(hits1 - hits0 >= 10);

	/* every page back, once the reaper and the page tables' reclaim have gone by */
	for ( t = 0; t < 50; t++ ) {
		(void)knl_pt_reclaim();
		now = sh_free();
		if ( now == before ) break;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  free pages %d -> %d, after %d ms\n", (INT)before, (INT)now, t * 100);
	KT_ASSERT_EQ(now, before);

	/* written again: read again, and the new bytes run */
	a = sh_start(vol, &u, 0, 1);			/* holds the image */
	KT_ASSERT(a > 0);
	od = ts_opn_obj(vol, &u, TFO_READ | TFO_WRITE);
	KT_ASSERT(od > 0);
	if ( od > 0 ) KT_ASSERT_ER(ts_cls_obj(od), E_OK);
	knl_elf_counts(&hits0, &reads0);
	b = sh_start(vol, &u, 9, 0);
	KT_ASSERT_EQ(sh_wait(b), 9);
	knl_elf_counts(&hits1, &reads1);
	KT_ASSERT_EQ(hits1 - hits0, 0);			/* not the image of before the write */
	KT_ASSERT_EQ(reads1 - reads0, 1);
	msg.body[0] = 3;
	KT_ASSERT_ER(ts_snd_msg(a, &msg, 1000), E_OK);
	KT_ASSERT_EQ(sh_wait(a), 3);

	KT_ASSERT_ER(ts_del_obj(vol, &u), E_OK);
	KT_ASSERT_ER(ts_cls_vol(vol), E_OK);
}

/* ---------------------------------------------------------------- the format's version 5 (design 7.3) */

/*
 * The tests above run on a volume of version 4 (test_mount). Those below
 * make the scratch volume again, of version 5, and try what that version
 * allows: more records, resources and links than before, long
 * extensions, large metadata, run trees of many levels, and changes made
 * of several transactions through the spare place.
 */

/* What a step left behind: the object is not marked for its spare place */
LOCAL BOOL no_spare( CONST TS_UUID *u )
{
	T_ROBJ	robj;

	return (BOOL)( ts_obj_ref(bvol, u, &robj) >= E_OK && ( robj.flags & TSFSO_F_SPARE ) == 0 );
}

LOCAL BOOL is_v5( void )
{
	T_TSFSLIM	l;

	return (BOOL)( ts_blk_lim(bvol, &l) >= E_OK && l.xt_form >= 5 && l.max_rec == 0 );
}

/* The volume made again, of version 6, which may hold every form of version 5 */
LOCAL void test_v5_mount( void )
{
	if ( bvol > 0 ) {
		(void)ts_obj_unmount(bvol);
		bvol = 0;
	}
	KT_ASSERT_ER(ts_format_blk(ODEV, "OBJECTS5"), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol > 0 ) KT_ASSERT(is_v5());
}

/* Version 4 refuses what it always did: the 257th record, the 65th resource, 16 bytes of extension, 493KB of metadata */
LOCAL void test_v4_refuse( void )
{
	TS_UUID	u;
	UB	*j, b = 1;
	SZ	asize = 0;
	INT	i, pos;
	char	ext[20];

	if ( bvol <= 0 ) KT_SKIP("no volume");
	if ( is_v5() ) KT_SKIP("the volume is of version 5");
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"v4\"}", 13, &u), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &u, -1, 5, 0, &pos), E_OK);
	for ( i = 0; i < TSFSO_MAX_RES; i++ ) {
		KT_ASSERT_ER(ts_obj_wri_res(bvol, &u, 0, i, (CONST UB *)"png", &b, 1), E_OK);
	}
	KT_ASSERT_ER(ts_obj_wri_res(bvol, &u, 0, TSFSO_MAX_RES, (CONST UB *)"png", &b, 1), E_LIMIT);
	knl_memcpy(ext, "abcdefghijklmnop", 17);		/* 16 bytes */
	KT_ASSERT_ER(ts_obj_wri_res(bvol, &u, 0, 0, (CONST UB *)ext, &b, 1), E_PAR);
	ext[15] = 0;					/* 15 */
	KT_ASSERT_ER(ts_obj_wri_res(bvol, &u, 0, 0, (CONST UB *)ext, &b, 1), E_OK);
	j = (UB *)Kmalloc(493 * 1024);
	KT_ASSERT(j != NULL);
	if ( j != NULL ) {
		knl_memset(j, ' ', 493 * 1024);
		j[0] = '{';
		j[493 * 1024 - 1] = '}';
		KT_ASSERT_ER(ts_obj_set_meta(bvol, &u, j, 493 * 1024), E_PAR);
		Kfree(j);
	}
	(void)asize;
	KT_ASSERT_ER(ts_obj_delete(bvol, &u), E_OK);
}

/*
 * Records, resources, links and metadata past the limits of version 4,
 * read again after the volume is opened again.
 */
#define V5_RECS		300
#define V5_RES		200
#define V5_LINKS	2000

LOCAL void test_v5_tables( void )
{
	T_TSFSRES	*rl = NULL;
	T_RREC		*rr = NULL;
	TS_UUID		a, b, d, tgt[4], *to = NULL;
	UB		*j = NULL, *t = NULL, *ext = NULL, by;
	SZ		asize = 0, ml;
	UD		free0;
	INT		i, k, pos, cnt = 0, bad;
	ER		er;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	if ( !is_v5() ) KT_SKIP("the volume is not of version 5");
	free0 = free_blocks();
	rr = (T_RREC *)Kmalloc(sizeof(T_RREC) * V5_RECS);
	rl = (T_TSFSRES *)Kmalloc(sizeof(T_TSFSRES) * ( V5_RES + 1 ));
	ext = (UB *)Kmalloc(TSFSO_EXT_MAX + 1);
	to = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * V5_LINKS);
	t = (UB *)Kmalloc(V5_LINKS * 128 + 64);
	KT_ASSERT(rr != NULL && rl != NULL && ext != NULL && to != NULL && t != NULL);
	if ( rr == NULL || rl == NULL || ext == NULL || to == NULL || t == NULL ) goto out;

	/* 300 records */
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"recs\"}", 15, &a), E_OK);
	for ( i = 0, bad = 0; i < V5_RECS; i++ ) {
		by = pat(i);
		if ( ts_obj_ins_rec(bvol, &a, -1, 5, (UINT)i, &pos) < E_OK || pos != i
		  || ts_obj_wri_rec(bvol, &a, i, 0, &by, 1, &asize) < E_OK ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &a, NULL, 0, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, V5_RECS);

	/* 200 resources, extensions of 15, 200 and 767 bytes */
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"res\"}", 14, &b), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &b, -1, 5, 0, &pos), E_OK);
	for ( i = 0, bad = 0; i < V5_RES; i++ ) {
		INT	n = ( i == 1 ) ? 15 : ( i == 2 ) ? 200 : ( i == 3 ) ? TSFSO_EXT_MAX : 3;

		for ( k = 0; k < n; k++ ) ext[k] = (UB)( 'a' + ( k + i ) % 26 );
		ext[n] = 0;
		by = pat(i);
		if ( ts_obj_wri_res(bvol, &b, 0, i, ext, &by, 1) < E_OK ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	knl_memset(ext, 'x', TSFSO_EXT_MAX + 1);
	ext[TSFSO_EXT_MAX] = 'y';
	KT_ASSERT_ER(ts_obj_wri_res(bvol, &b, 0, 999, ext, &by, 1), E_PAR);	/* 768 bytes */

	/* 2000 links to four objects */
	for ( i = 0; i < 4; i++ ) KT_ASSERT_ER(ts_obj_create(bvol, NULL, 0, &tgt[i]), E_OK);
	for ( i = 0; i < V5_LINKS; i++ ) to[i] = tgt[i % 4];
	KT_ASSERT_ER(make_doc(&d, to, V5_LINKS, t), E_OK);
	KT_ASSERT_ER(ts_obj_relink(bvol, &d), E_OK);
	KT_ASSERT_EQ(refs(&tgt[0]), V5_LINKS / 4);
	KT_ASSERT_ER(ts_obj_lst_lnk(bvol, &d, NULL, 0, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, V5_LINKS);

	/* metadata of 1MB */
	ml = 1024 * 1024;
	j = (UB *)Kmalloc(ml + 64);
	KT_ASSERT(j != NULL);
	if ( j != NULL ) {
		knl_memset(j, 'm', ml);
		knl_memcpy(j, "{\"name\":\"big\",\"pad\":\"", 21);
		j[ml - 2] = '"';
		j[ml - 1] = '}';
		KT_ASSERT_ER(ts_obj_set_meta(bvol, &a, j, ml), E_OK);
	}

	/* all of it again from the medium */
	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) goto out;
	KT_ASSERT_ER(ts_obj_lst_rec(bvol, &a, rr, V5_RECS, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, V5_RECS);
	for ( i = 0, bad = 0; i < V5_RECS; i++ ) {
		by = 0;
		if ( ts_obj_rea_rec(bvol, &a, i, 0, &by, 1, &asize) < E_OK || by != pat(i) || rr[i].sub != (UINT)i ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_ER(ts_obj_lst_res(bvol, &b, NULL, 0, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, V5_RES);
	KT_ASSERT_ER(ts_obj_lst_res(bvol, &b, rl, V5_RES + 1, &cnt), E_OK);
	KT_ASSERT_EQ(cnt, V5_RES);
	for ( i = 0, bad = 0; i < cnt; i++ ) {
		INT	r = rl[i].resno;
		INT	n = ( r == 1 ) ? 15 : ( r == 2 ) ? 200 : ( r == 3 ) ? TSFSO_EXT_MAX : 3;

		asize = 0;
		er = ts_obj_res_ext(bvol, &b, 0, r, ext, TSFSO_EXT_MAX + 1, &asize);
		if ( er < E_OK || asize != n || rl[i].extlen != (UINT)n ) bad++;
		for ( k = 0; er >= E_OK && k < n; k++ ) {
			if ( ext[k] != (UB)( 'a' + ( k + r ) % 26 ) ) { bad++; break; }
		}
		by = 0;
		if ( ts_obj_rea_res(bvol, &b, 0, r, &by, 1, &asize, NULL) < E_OK || by != pat(r) ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_EQ(refs(&tgt[1]), V5_LINKS / 4);
	if ( j != NULL ) {
		UB	*g = (UB *)Kmalloc(ml + 1024);

		KT_ASSERT(g != NULL);
		if ( g != NULL ) {
			KT_ASSERT_ER(ts_obj_get_meta(bvol, &a, g, ml + 1024, &asize), E_OK);
			KT_ASSERT(asize >= ml && has(g, (INT)asize, "\"pad\":\"mmmm"));
			Kfree(g);
		}
	}

	/* and given back */
	KT_ASSERT_ER(ts_obj_delete(bvol, &a), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &b), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &d), E_OK);
	for ( i = 0; i < 4; i++ ) KT_ASSERT_ER(ts_obj_delete(bvol, &tgt[i]), E_OK);
	KT_ASSERT_EQ(free_blocks(), free0);
    out:
	if ( rr != NULL ) Kfree(rr);
	if ( rl != NULL ) Kfree(rl);
	if ( ext != NULL ) Kfree(ext);
	if ( to != NULL ) Kfree(to);
	if ( t != NULL ) Kfree(t);
	if ( j != NULL ) Kfree(j);
}

/* Every block of record 0 of `u` holds what write_runs put there: block i starts with i and `mark` */
LOCAL INT runs_bad( CONST TS_UUID *u, INT n, UB mark, UB *r )
{
	SZ	asize = 0;
	INT	i, bad = 0;

	for ( i = 0; i < n; i++ ) {
		if ( ts_obj_rea_rec(bvol, u, 0, (D)i * TSFSBLK_BLOCK_SIZE, r, TSFSBLK_BLOCK_SIZE, &asize) < E_OK
		  || asize != TSFSBLK_BLOCK_SIZE || r[0] != (UB)i || r[1] != (UB)( i >> 8 ) || r[2] != mark
		  || r[TSFSBLK_BLOCK_SIZE - 1] != pat(i) ) {
			bad++;
		}
	}
	return bad;
}

/* Two records grown a block at a time in turn, from block `from` to `to`: a run per block each */
LOCAL INT write_runs( CONST TS_UUID *a, CONST TS_UUID *b, INT from, INT to, UB *w )
{
	SZ	asize = 0;
	INT	i, bad = 0;

	for ( i = from; i < to; i++ ) {
		knl_memset(w, 0, TSFSBLK_BLOCK_SIZE);
		w[0] = (UB)i;
		w[1] = (UB)( i >> 8 );
		w[TSFSBLK_BLOCK_SIZE - 1] = pat(i);
		w[2] = 'A';
		if ( ts_obj_wri_rec(bvol, a, 0, (D)i * TSFSBLK_BLOCK_SIZE, w, TSFSBLK_BLOCK_SIZE, &asize) < E_OK ) bad++;
		w[2] = 'B';
		if ( b != NULL && ts_obj_wri_rec(bvol, b, 0, (D)i * TSFSBLK_BLOCK_SIZE, w, TSFSBLK_BLOCK_SIZE, &asize) < E_OK ) bad++;
	}
	return bad;
}

/*
 * Run trees of three and four levels (nodes of four entries), read,
 * grown, cut short and read again after the volume is opened again; and
 * a tree of two levels of version 4 written again as a run tree.
 */
#define TREE_RUNS	300		/* 75 leaves of 4: four levels above the leaves */

LOCAL void test_run_tree( void )
{
	TS_UUID	a, b;
	UB	*w, *r;
	UD	free0;
	INT	pos;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	if ( !is_v5() ) KT_SKIP("the volume is not of version 5");
	w = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	r = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(w != NULL && r != NULL);
	if ( w == NULL || r == NULL ) goto out;
	free0 = free_blocks();
	KT_ASSERT_ER(ts_obj_fan(bvol, 4), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"tree a\"}", 17, &a), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"tree b\"}", 17, &b), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &a, -1, 5, 0, &pos), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &b, -1, 5, 0, &pos), E_OK);

	/* three levels at 40 runs, four at 300 */
	KT_ASSERT_EQ(write_runs(&a, &b, 0, 40, w), 0);
	KT_ASSERT_EQ(runs_bad(&a, 40, 'A', r), 0);
	KT_ASSERT_EQ(write_runs(&a, &b, 40, TREE_RUNS, w), 0);
	KT_ASSERT_EQ(runs_bad(&a, TREE_RUNS, 'A', r), 0);
	KT_ASSERT_EQ(runs_bad(&b, TREE_RUNS, 'B', r), 0);

	/* cut short, into the middle of a leaf, and grown again */
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &a, 0, (UD)123 * TSFSBLK_BLOCK_SIZE), E_OK);
	KT_ASSERT_EQ(runs_bad(&a, 123, 'A', r), 0);
	KT_ASSERT(no_spare(&a));
	KT_ASSERT_EQ(write_runs(&a, &b, 123, 200, w), 0);
	KT_ASSERT_EQ(runs_bad(&a, 200, 'A', r), 0);

	KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
	bvol = ts_obj_mount(ODEV);
	KT_ASSERT(bvol > 0);
	if ( bvol <= 0 ) goto out;
	KT_ASSERT_EQ(runs_bad(&a, 200, 'A', r), 0);
	KT_ASSERT_EQ(runs_bad(&b, 200, 'B', r), 0);
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &b, 0, 1), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &a), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &b), E_OK);
	KT_ASSERT_EQ(free_blocks(), free0);
    out:
	if ( w != NULL ) Kfree(w);
	if ( r != NULL ) Kfree(r);
}

/* A tree of two levels a volume of version 4 made, written again as a run tree once the volume takes version 5's forms */
LOCAL void test_tree2_to_n( void )
{
	T_TSFSLIM	v4, v5;
	TS_UUID		a, b;
	UB		*w, *r;
	UD		free0;
	INT		pos, n = TSFSO_MAX_EXTENTS + 30;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	if ( !is_v5() ) KT_SKIP("the volume is not of version 5");
	w = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	r = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(w != NULL && r != NULL);
	if ( w == NULL || r == NULL ) goto out;
	free0 = free_blocks();
	KT_ASSERT_ER(ts_blk_lim(bvol, &v5), E_OK);
	v4 = v5;
	v4.max_rec = TSFSO_MAX_REC;
	v4.max_res = TSFSO_MAX_RES;
	v4.max_link = TSFSO_MAX_LINK;
	v4.ext_max = TSFSO_EXT_LEN - 1;
	v4.xt_form = 4;
	KT_ASSERT_ER(ts_blk_lim_test(bvol, &v4), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"t2 a\"}", 15, &a), E_OK);
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"t2 b\"}", 15, &b), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &a, -1, 5, 0, &pos), E_OK);
	KT_ASSERT_ER(ts_obj_ins_rec(bvol, &b, -1, 5, 0, &pos), E_OK);
	KT_ASSERT_EQ(write_runs(&a, &b, 0, n, w), 0);		/* a tree of two levels */
	KT_ASSERT_ER(ts_blk_lim_test(bvol, NULL), E_OK);
	KT_ASSERT_ER(ts_obj_fan(bvol, 4), E_OK);
	KT_ASSERT_EQ(runs_bad(&a, n, 'A', r), 0);
	KT_ASSERT_EQ(write_runs(&a, NULL, n, n + 1, w), 0);	/* written again as a run tree */
	KT_ASSERT_EQ(runs_bad(&a, n + 1, 'A', r), 0);
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &a, 0, (UD)50 * TSFSBLK_BLOCK_SIZE), E_OK);
	KT_ASSERT_EQ(runs_bad(&a, 50, 'A', r), 0);
	KT_ASSERT_ER(ts_obj_fan(bvol, 0), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &a), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &b), E_OK);
	KT_ASSERT_EQ(free_blocks(), free0);
    out:
	if ( w != NULL ) Kfree(w);
	if ( r != NULL ) Kfree(r);
}

/*
 * Changes in several transactions through the spare place, on a budget
 * of 16 copies: a record replaced, cut short and taken out, and large
 * metadata written, each in more than one transaction; and the power
 * cut after each of the first transactions of each, where the volume
 * opened again has the old bytes or the new, an empty spare place, and
 * as many free blocks as either of them leaves.
 */
#define SP_BLOCKS	40		/* the record in runs of a block, a tree */
#define SP_NEW		( 30 * TSFSBLK_BLOCK_SIZE + 100 )
#define BLKS_OF(n)	( ( (UD)(n) + TSFSBLK_BLOCK_SIZE - 1 ) / TSFSBLK_BLOCK_SIZE )

LOCAL ER sp_remount( void )
{
	(void)ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE);
	(void)ts_obj_cut(bvol, 0);
	(void)ts_sync_blk(bvol);
	(void)ts_obj_unmount(bvol);
	bvol = ts_obj_mount(ODEV);
	if ( bvol <= 0 ) {
		return E_IO;
	}
	return ts_jrnl_fault(bvol, TSFSJ_FAULT_BUDGET | 16);
}

/* A record of SP_BLOCKS runs of a block, with a second object taking every other block */
LOCAL ER sp_make( TS_UUID *a, TS_UUID *b, UB *w )
{
	INT	pos;
	ER	er;

	er = ts_obj_create(bvol, (CONST UB *)"{\"name\":\"spare a\"}", 18, a);
	if ( er >= E_OK ) er = ts_obj_create(bvol, (CONST UB *)"{\"name\":\"spare b\"}", 18, b);
	if ( er >= E_OK ) er = ts_obj_ins_rec(bvol, a, -1, 5, 0, &pos);
	if ( er >= E_OK ) er = ts_obj_ins_rec(bvol, b, -1, 5, 0, &pos);
	if ( er >= E_OK && write_runs(a, b, 0, SP_BLOCKS, w) != 0 ) er = E_IO;
	return er;
}

LOCAL UD rec_bytes( CONST TS_UUID *u )
{
	T_RREC	rr;
	INT	cnt = 0;

	return ( ts_obj_lst_rec(bvol, u, &rr, 1, &cnt) >= E_OK && cnt == 1 ) ? rr.size : ~(UD)0;
}

LOCAL void test_spare( void )
{
	TS_UUID	a, b;
	UB	*w, *r, *nb, *j;
	UD	seq, fb;
	SZ	asize;
	INT	cut, i, bad;

	if ( bvol <= 0 ) KT_SKIP("no volume");
	if ( !is_v5() ) KT_SKIP("the volume is not of version 5");
	w = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	r = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	nb = (UB *)Kmalloc(SP_NEW);
	j = (UB *)Kmalloc(64 * 1024);
	KT_ASSERT(w != NULL && r != NULL && nb != NULL && j != NULL);
	if ( w == NULL || r == NULL || nb == NULL || j == NULL ) goto out;
	for ( i = 0; i < SP_NEW; i++ ) nb[i] = pat(i * 3);
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_BUDGET | 16), E_OK);
	fb = free_blocks();

	/* replaced: more than one transaction, the old runs given back */
	KT_ASSERT_ER(sp_make(&a, &b, w), E_OK);
	seq = ts_jrnl_next(bvol);
	KT_ASSERT_ER(ts_obj_rpl_rec(bvol, &a, 0, nb, SP_NEW), E_OK);
	KT_ASSERT(ts_jrnl_next(bvol) >= seq + 3);
	KT_ASSERT(no_spare(&a));
	KT_ASSERT_ER(ts_obj_rea_rec(bvol, &a, 0, SP_NEW - 100, r, 200, &asize), E_OK);
	KT_ASSERT_EQ(asize, 100);
	KT_ASSERT_EQ(r[99], nb[SP_NEW - 1]);

	/* cut short: the size at once, the runs a step at a time */
	seq = ts_jrnl_next(bvol);
	KT_ASSERT_ER(ts_obj_trn_rec(bvol, &b, 0, (UD)5 * TSFSBLK_BLOCK_SIZE), E_OK);
	KT_ASSERT(ts_jrnl_next(bvol) >= seq + 2);
	KT_ASSERT(no_spare(&b));
	KT_ASSERT_EQ(rec_bytes(&b), (UD)5 * TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_EQ(runs_bad(&b, 5, 'B', r), 0);

	/* metadata larger than a transaction of 16 holds */
	knl_memset(j, 'q', 64 * 1024);
	knl_memcpy(j, "{\"name\":\"q\",\"pad\":\"", 19);
	j[64 * 1024 - 2] = '"';
	j[64 * 1024 - 1] = '}';
	KT_ASSERT_ER(ts_obj_set_meta(bvol, &a, j, 64 * 1024), E_OK);
	KT_ASSERT_ER(ts_obj_set_meta(bvol, &a, j, 60 * 1024), E_OK);	/* and again, the old part given back */

	/* taken out: its runs a step at a time */
	KT_ASSERT_ER(ts_obj_del_rec(bvol, &a, 0), E_OK);
	KT_ASSERT(no_spare(&a));
	KT_ASSERT_ER(ts_obj_delete(bvol, &a), E_OK);
	KT_ASSERT_ER(ts_obj_delete(bvol, &b), E_OK);
	KT_ASSERT_EQ(free_blocks(), fb);

	/* the power cut after each of the first transactions of a replacement */
	for ( cut = 1; cut <= 3; cut++ ) {
		KT_ASSERT_ER(sp_make(&a, &b, w), E_OK);
		KT_ASSERT_ER(ts_obj_cut(bvol, cut), E_OK);
		(void)ts_obj_rpl_rec(bvol, &a, 0, nb, SP_NEW);
		KT_ASSERT_ER(sp_remount(), E_OK);
		if ( bvol <= 0 ) goto out;
		KT_ASSERT(no_spare(&a));
		if ( rec_bytes(&a) == (UD)SP_NEW ) {
			KT_ASSERT_ER(ts_obj_rea_rec(bvol, &a, 0, 0, r, TSFSBLK_BLOCK_SIZE, &asize), E_OK);
			KT_ASSERT_EQ(r[5], nb[5]);
		} else {
			KT_ASSERT_EQ(rec_bytes(&a), (UD)SP_BLOCKS * TSFSBLK_BLOCK_SIZE);
			KT_ASSERT_EQ(runs_bad(&a, SP_BLOCKS, 'A', r), 0);
		}
		/* and the same of a cut short */
		KT_ASSERT_ER(ts_obj_cut(bvol, cut), E_OK);
		(void)ts_obj_trn_rec(bvol, &b, 0, (UD)7 * TSFSBLK_BLOCK_SIZE);
		KT_ASSERT_ER(sp_remount(), E_OK);
		if ( bvol <= 0 ) goto out;
		KT_ASSERT(no_spare(&b));
		bad = ( rec_bytes(&b) == (UD)7 * TSFSBLK_BLOCK_SIZE || rec_bytes(&b) == (UD)SP_BLOCKS * TSFSBLK_BLOCK_SIZE ) ? 0 : 1;
		KT_ASSERT_EQ(bad, 0);
		KT_ASSERT_EQ(runs_bad(&b, 7, 'B', r), 0);
		KT_ASSERT_ER(ts_obj_delete(bvol, &a), E_OK);
		KT_ASSERT_ER(ts_obj_delete(bvol, &b), E_OK);
		KT_ASSERT_EQ(free_blocks(), fb);	/* nothing left taken, whichever it was */
	}
	KT_ASSERT_ER(ts_jrnl_fault(bvol, TSFSJ_FAULT_BUDGET | 0), E_OK);
    out:
	if ( w != NULL ) Kfree(w);
	if ( r != NULL ) Kfree(r);
	if ( nb != NULL ) Kfree(nb);
	if ( j != NULL ) Kfree(j);
}

/*
 * The volume of version 5 taken off and the scratch partition made again,
 * for the suites after this one: one still attached would write its own
 * group heads and maps over the volume they make there.
 */
LOCAL void test_v5_done( void )
{
	if ( bvol > 0 ) {
		(void)ts_jrnl_fault(bvol, TSFSJ_FAULT_NONE);
		(void)ts_obj_cut(bvol, 0);
		KT_ASSERT_ER(ts_obj_unmount(bvol), E_OK);
		bvol = 0;
	}
	KT_ASSERT(ts_format_blk(ODEV, "TessronOS test") >= E_OK);
}

/*
 * Every object of the system volume, as earlier runs and earlier builds
 * left it on the disk, read whole: its metadata, its icon and each of
 * its records. The checks of the places and lengths taken from the
 * medium must take every object a build has written; none answers
 * E_OBJ. Run on a disk used before, it reads what those runs made.
 */
LOCAL void test_sysvol_places( void )
{
	static UB	buf[TSFSBLK_BLOCK_SIZE];
	TS_UUID		key, cur;
	T_ROBJ		ro;
	UD		value = 0;
	SZ		asz;
	D		off;
	ID		vol;
	INT		nobj = 0, nbad = 0, r;
	ER		er;

	vol = ts_vol_blk_of(CNF_OB_SYSVOL);
	if ( vol <= 0 ) KT_SKIP("no native system volume");
	for ( er = ts_btree_first(vol, &key, &value); er >= E_OK; er = ts_btree_next(vol, &cur, &key, &value) ) {
		cur = key;
		nobj++;
		if ( ts_obj_ref(vol, &cur, &ro) < E_OK ) continue;	/* gone meanwhile */
		asz = 0;
		er = ts_obj_get_meta(vol, &cur, buf, sizeof(buf), &asz);
		if ( er == E_OBJ ) nbad++;
		asz = 0;
		er = ts_obj_get_icon(vol, &cur, buf, sizeof(buf), &asz);
		if ( er == E_OBJ ) nbad++;
		for ( r = 0; r < ro.nrec; r++ ) {
			for ( off = 0; ; off += asz ) {
				asz = 0;
				er = ts_obj_rea_rec(vol, &cur, r, off, buf, sizeof(buf), &asz);
				if ( er == E_OBJ ) nbad++;
				if ( er < E_OK || asz <= 0 ) break;
			}
		}
		if ( nbad > 0 ) {
			tm_printf((UB *)"  object %d of the system volume refused (E_OBJ)\n", nobj);
			break;
		}
	}
	tm_printf((UB *)"  %d objects of the system volume read\n", nobj);
	KT_ASSERT(nobj > 0);
	KT_ASSERT_EQ(nbad, 0);
}

/* The object block of an object as the volume holds it */
LOCAL BOOL ob_raw( CONST TS_UUID *u, UB *b, UD *p_blk )
{
	UD	blk = 0;

	if ( ts_btree_lookup(bvol, u, &blk) < E_OK || ts_read_blk(bvol, blk, b) < E_OK ) {
		return FALSE;
	}
	if ( p_blk != NULL ) *p_blk = blk;
	return TRUE;
}

/* The time of the change of the attributes, read again until the reader's close may move the time it was read */
LOCAL ER atime_now( CONST TS_UUID *u, T_TSFSTIM *t )
{
	T_TSFSTIM	was;
	T_TSFSJRNL	j;
	INT		i;
	ER		er = E_OK;

	(void)ts_obj_get_tim(bvol, u, &was);
	for ( i = 0; i < 50; i++ ) {
		er = ts_obj_atime(bvol, u);
		if ( er < E_OK ) return er;
		(void)ts_obj_get_tim(bvol, u, t);
		if ( !ts_same(&t->read, &was.read) ) break;
		/* the transaction before is not in the ring yet: wait for it */
		if ( ts_jrnl_ref(bvol, &j) >= E_OK && j.durable < j.seq ) {
			(void)ts_jrnl_durable(bvol, j.seq);
		} else {
			tk_dly_tsk(10);
		}
	}
	return er;
}

/* A field of an object block set below the volume, which is closed for it and opened again */
LOCAL BOOL ob_poke( CONST TS_UUID *u, INT at, UW val )
{
	UB	*b = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	UD	blk = 0;
	UW	crc;
	SZ	asz = 0;
	ID	dd;
	INT	i;
	BOOL	ok;

	if ( b == NULL ) return FALSE;
	ok = ob_raw(u, b, &blk);
	(void)ts_obj_unmount(bvol);
	bvol = 0;
	dd = ok ? tk_opn_dev((UB *)ODEV, TD_UPDATE) : E_SYS;
	if ( dd > 0 ) {
		for ( i = 0; i < 4; i++ ) b[at + i] = (UB)( val >> ( 8 * i ) );
		for ( i = 48; i < 52; i++ ) b[i] = 0;
		crc = ts_crc32c(b, TSFSBLK_BLOCK_SIZE);
		for ( i = 0; i < 4; i++ ) b[48 + i] = (UB)( crc >> ( 8 * i ) );
		ok = (BOOL)( tk_swri_dev_d(dd, (D)( blk * TSFSBLK_SECT_PER_BLK ), b, TSFSBLK_BLOCK_SIZE, &asz) >= E_OK );
		tk_cls_dev(dd, 0);
	} else {
		ok = FALSE;
	}
	Kfree(b);
	bvol = ts_obj_mount(ODEV);
	return (BOOL)( ok && bvol > 0 );
}

/*
 * The times of a volume of version 6 (design 7.3): an object made has
 * TSFSO_F_FMT6 and the table of times, the fields of version 5 0 and a
 * generation that moves with each write; two writes a millisecond apart
 * move the update; the metadata, the name, the flags and the icon move
 * the time of the change only; the time it was read moves as relatime
 * moves it, the change counted, and does not move the change; times set
 * from 1970 to 9999 read back to the nanosecond after the volume is
 * opened again, those past the range kept at its ends; and a feature
 * of an object's own that is not known keeps it from being opened or
 * written.
 */
LOCAL void test_v6_times( void )
{
	static CONST struct { D sec; UW nsec; D want_sec; UW want_nsec; } at[] = {
		{ -473385600LL, 0, -473385600LL, 0 },			/* 1970-01-01 */
		{ -1, 5, -1, 5 },					/* 1984-12-31 23:59:59 */
		{ 0, 1, 0, 1 },						/* 1985-01-01 */
		{ 16251840000LL, 123456789, 16251840000LL, 123456789 },	/* 2500-01-01 */
		{ OB_T_MAX_SEC, 999999999, OB_T_MAX_SEC, 999999999 },	/* 9999-12-31 23:59:59.999999999 */
		{ OB_T_MAX_SEC + 100, 5, OB_T_MAX_SEC, 999999999 },	/* past the end */
		{ OB_T_MIN_SEC - 100, 5, OB_T_MIN_SEC, 0 },		/* before 0001 */
	};
	T_TSFSTIM	t1, t2, set;
	TS_UUID		u;
	UB		*b, icon[16];
	UD		gen;
	SZ		asz = 0;
	INT		recno = -1, i, nz;

	if ( bvol <= 0 || ts_blk_fmt(bvol) != TSFSBLK_VERSION6 ) KT_SKIP("no volume of version 6");
	b = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(b != NULL);
	if ( b == NULL ) return;
	KT_ASSERT_ER(ts_obj_create(bvol, (CONST UB *)"{\"name\":\"six\"}", 14, &u), E_OK);
	KT_ASSERT(ob_raw(&u, b, NULL));
	KT_ASSERT(( rd32le(b + OB_FLAGS) & TSFSO_F_FMT6 ) != 0);
	for ( nz = 0, i = OB_MADE; i < OB_META; i++ ) nz += ( b[i] != 0 );
	KT_ASSERT_EQ(nz, 0);
	gen = rd64le(b + OB_GEN);

	/* the contents: the update and the change; a millisecond apart, later */
	KT_ASSERT_ER(ts_obj_apd_rec(bvol, &u, TSFS_REC_BIN, &recno), E_OK);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &u, recno, 0, (CONST UB *)"six", 3, &asz), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t1), E_OK);
	tk_dly_tsk(1);
	KT_ASSERT_ER(ts_obj_wri_rec(bvol, &u, recno, 0, (CONST UB *)"SIX", 3, &asz), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ts_after(&t2.updated, &t1.updated));
	KT_ASSERT(ts_same(&t2.changed, &t2.updated));
	KT_ASSERT(ob_raw(&u, b, NULL));
	KT_ASSERT(rd64le(b + OB_GEN) > gen);

	/* the metadata, the name, the flags, the icon: the change alone */
	t1 = t2;
	tk_dly_tsk(1);
	KT_ASSERT_ER(ts_obj_set_meta(bvol, &u, (CONST UB *)"{\"name\":\"six\",\"n\":1}", 20), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.updated, &t1.updated));
	KT_ASSERT(ts_after(&t2.changed, &t1.changed));
	t1 = t2;
	tk_dly_tsk(1);
	KT_ASSERT_ER(ts_obj_set_name(bvol, &u, (CONST UB *)"six 2"), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.updated, &t1.updated));
	KT_ASSERT(ts_after(&t2.changed, &t1.changed));
	t1 = t2;
	tk_dly_tsk(1);
	KT_ASSERT_ER(ts_obj_set_flags(bvol, &u, 0, TSFSO_F_EDITABLE), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.updated, &t1.updated));
	KT_ASSERT(ts_after(&t2.changed, &t1.changed));
	t1 = t2;
	tk_dly_tsk(1);
	knl_memset(icon, 0x5A, sizeof(icon));
	KT_ASSERT_ER(ts_obj_set_icon(bvol, &u, icon, sizeof(icon)), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.updated, &t1.updated));
	KT_ASSERT(ts_after(&t2.changed, &t1.changed));

	/* relatime: moved while not after the change, then kept; the change does not move with it */
	t1 = t2;
	KT_ASSERT_ER(atime_now(&u, &t2), E_OK);
	KT_ASSERT(ts_after(&t2.read, &t1.changed));
	KT_ASSERT(ts_same(&t2.changed, &t1.changed));
	t1 = t2;
	KT_ASSERT_ER(ts_obj_atime(bvol, &u), E_OK);
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ts_same(&t2.read, &t1.read));
	tk_dly_tsk(1);
	KT_ASSERT_ER(ts_obj_set_name(bvol, &u, (CONST UB *)"six 3"), E_OK);	/* the change only */
	KT_ASSERT_ER(atime_now(&u, &t2), E_OK);
	KT_ASSERT(ts_after(&t2.read, &t2.changed));

	/* set and read back after the volume is opened again; past the range at its ends */
	for ( i = 0; i < (INT)( sizeof(at) / sizeof(at[0]) ); i++ ) {
		knl_memset(&set, 0, sizeof(set));
		set.made.sec = at[i].sec;
		set.made.nsec = at[i].nsec;
		set.updated = set.made;
		set.read = set.made;
		KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t1), E_OK);
		KT_ASSERT_ER(ts_obj_set_tim(bvol, &u, TSFS_TIM_MADE | TSFS_TIM_UPDATED | TSFS_TIM_READ, &set), E_OK);
		(void)ts_obj_unmount(bvol);
		bvol = ts_obj_mount(ODEV);
		KT_ASSERT(bvol > 0);
		if ( bvol <= 0 ) {
			Kfree(b);
			return;
		}
		KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
		KT_ASSERT(t2.made.sec == at[i].want_sec && t2.made.nsec == at[i].want_nsec);
		KT_ASSERT(t2.updated.sec == at[i].want_sec && t2.updated.nsec == at[i].want_nsec);
		KT_ASSERT(t2.read.sec == at[i].want_sec && t2.read.nsec == at[i].want_nsec);
		KT_ASSERT(!ts_after(&t1.changed, &t2.changed));		/* setting is a change: now */
		tm_printf((UB *)"  set %ld.%09d: read %ld.%09d\n", (D)at[i].sec, (INT)at[i].nsec,
			  (D)t2.updated.sec, (INT)t2.updated.nsec);
	}
	set.updated.nsec = 1000000000U;
	KT_ASSERT_ER(ts_obj_set_tim(bvol, &u, TSFS_TIM_UPDATED, &set), E_PAR);

	/* a feature of its own not known: not opened; a read-only one: not written */
	KT_ASSERT(ob_poke(&u, OB_INCOMPAT, 0x80000000U));
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_NOSPT);
	KT_ASSERT(ob_poke(&u, OB_INCOMPAT, 0));
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT(ob_poke(&u, OB_ROCOMPAT, 0x80000000U));
	KT_ASSERT_ER(ts_obj_get_tim(bvol, &u, &t2), E_OK);
	KT_ASSERT_ER(ts_obj_set_name(bvol, &u, (CONST UB *)"six 4"), E_RONLY);
	KT_ASSERT(ob_poke(&u, OB_ROCOMPAT, 0));
	KT_ASSERT_ER(ts_obj_set_name(bvol, &u, (CONST UB *)"six 4"), E_OK);
	Kfree(b);
}

EXPORT void ktest_tsfsobj( void )
{
	KT_RUN(test_sysvol_places);
	KT_RUN(test_mount);
	KT_RUN(test_object);
	KT_RUN(test_record);
	KT_RUN(test_outgrow);
	KT_RUN(test_inline);
	KT_RUN(test_bad_place);
	KT_RUN(test_extents);
	KT_RUN(test_replace);
	KT_RUN(test_order);
	KT_RUN(test_many_records);
	KT_RUN(test_v4_refuse);
	KT_RUN(test_many_runs);
	KT_RUN(test_refcount);
	KT_RUN(test_collect);
	KT_RUN(test_collect_all);
	KT_RUN(test_links);
	KT_RUN(test_many_links);
	KT_RUN(test_crash);
	KT_RUN(test_api);
	KT_RUN(test_times);
	KT_RUN(test_readers);
	KT_RUN(test_unlocked);
	KT_RUN(test_perf);
	KT_RUN(test_cut_sweep);
	KT_RUN(test_scrub);
	KT_RUN(test_shared_program);
	KT_RUN(test_v5_mount);
	KT_RUN(test_v6_times);
	KT_RUN(test_v5_tables);
	KT_RUN(test_run_tree);
	KT_RUN(test_tree2_to_n);
	KT_RUN(test_spare);
	KT_RUN(test_v5_done);
}
