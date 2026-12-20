/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_tsfsblk.c
 *	TSFS native volume, block layer: making a volume, mounting it,
 *	allocating and freeing blocks, that the state survives a remount,
 *	the two superblocks, the heads of the groups and the common head of
 *	a management block, and emptying the device's cache (design 11.6,
 *	11.14), and the caches giving blocks back when the kernel heap asks. The first partition of the test disk carries the TSFS type
 *	GUID and is used for this.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/crc32c.h>
#include <ts/tsfsblk.h>
#include <ts/tsfsjrnl.h>
#include <ts/blk.h>

#define TSFSDEV	kt_scratch()

LOCAL ID	vol = 0;
LOCAL UD	free_after_format = 0;

/* a volume is made and its superblock reads back */
LOCAL void test_format( void )
{
	T_TSFSBLK_SB	sb;

	if ( ts_format_blk(TSFSDEV, "TessronOS test") < E_OK ) {
		KT_SKIP("no block device for the native volume");
	}
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;

	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);	/* made as version 6 */
	KT_ASSERT(( sb.incompat & TSFSBLK_INCOMPAT_FMT5 ) != 0);
	KT_ASSERT(( sb.incompat & TSFSBLK_INCOMPAT_FMT6 ) != 0);
	KT_ASSERT_EQ(ts_blk_fmt(vol), TSFSBLK_VERSION6);
	KT_ASSERT_EQ(sb.block_size, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(sb.total_blocks > 0);
	KT_ASSERT(sb.ag_count >= 4);			/* even a small volume has four */
	KT_ASSERT_EQ(sb.journal_start, 2);
	KT_ASSERT(sb.journal_blocks >= TSFSJ_AREA_BLOCKS);
	KT_ASSERT(sb.free_blocks < sb.total_blocks);
	KT_ASSERT_EQ(sb.label[0], (UB)'T');
	KT_ASSERT_EQ(sb.mount_count, 1);
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_CLEAN, 0);	/* in use */
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
	free_after_format = sb.free_blocks;

	tm_printf((UB*)"  %s: %d blocks, journal %d, %d groups of %d, %d free\n",
		TSFSDEV, (INT)sb.total_blocks, (INT)sb.journal_blocks,
		(INT)sb.ag_count, (INT)sb.ag_blocks, (INT)sb.free_blocks);
}

/*
 * The checksum the whole format rests on. AArch64 computes it with
 * instructions of its own, so the answers are checked against values
 * that are known from elsewhere rather than against the code itself.
 */
LOCAL void test_crc32c( void )
{
	UB	*buf;
	INT	i;

	KT_ASSERT_EQ(ts_crc32c((CONST UB *)"123456789", 9), 0xE3069283U);
	KT_ASSERT_EQ(ts_crc32c((CONST UB *)"", 0), 0x00000000U);

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL);

	/* thirty two zero bytes, a value the storage standards quote */
	knl_memset(buf, 0, 32);
	KT_ASSERT_EQ(ts_crc32c(buf, 32), 0x8A9136AAU);

	/* a whole block, and a run that starts and ends off a boundary:
	   the instruction version handles those two differently */
	for ( i = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) {
		buf[i] = (UB)(i & 0xff);
	}
	KT_ASSERT_EQ(ts_crc32c(buf, TSFSBLK_BLOCK_SIZE), 0x9C71FE32U);
	KT_ASSERT_EQ(ts_crc32c(buf + 3, 1021), 0x426F53D8U);

	Kfree(buf);
}

/* blocks come out of the map and go back into it */
LOCAL void test_alloc( void )
{
	T_TSFSBLK_SB	sb;
	UD		blk[16];
	INT		i, k;

	if ( vol <= 0 ) KT_SKIP("no volume");

	for ( i = 0; i < 16; i++ ) {
		KT_ASSERT_ER(ts_alloc_blk(vol, &blk[i]), E_OK);
		/* never one of the blocks the volume itself uses */
		KT_ASSERT(blk[i] > 0);
		for ( k = 0; k < i; k++ ) {
			KT_ASSERT(blk[i] != blk[k]);	/* and never twice */
		}
	}
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format - 16);

	for ( i = 0; i < 16; i++ ) {
		KT_ASSERT_ER(ts_free_blk(vol, blk[i]), E_OK);
	}
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);

	/* freeing what is already free, or what the volume needs, is refused:
	   the two superblocks, the journal, a group's head and its map */
	KT_ASSERT_ER(ts_free_blk(vol, blk[0]), E_OBJ);
	KT_ASSERT_ER(ts_free_blk(vol, 0), E_PAR);
	KT_ASSERT_ER(ts_free_blk(vol, 1), E_PAR);
	KT_ASSERT_ER(ts_free_blk(vol, sb.journal_start), E_PAR);
	KT_ASSERT_ER(ts_free_blk(vol, sb.journal_start + sb.journal_blocks), E_PAR);
	KT_ASSERT_ER(ts_free_blk(vol, sb.journal_start + sb.journal_blocks + sb.ag_blocks + 1), E_PAR);
	KT_ASSERT_ER(ts_free_blk(vol, sb.total_blocks), E_PAR);
}

/* runs of blocks come out whole, and go back whole */
LOCAL void test_extent( void )
{
	T_TSFSBLK_SB	sb;
	UD		start, count, s2, c2, hole;
	INT		i;

	if ( vol <= 0 ) KT_SKIP("no volume");

	/* a run of eight is eight blocks in a row */
	KT_ASSERT_ER(ts_alloc_ext(vol, 8, &start, &count), E_OK);
	KT_ASSERT_EQ(count, 8);
	KT_ASSERT(start > 0);
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format - 8);

	/* the next run does not overlap it */
	KT_ASSERT_ER(ts_alloc_ext(vol, 4, &s2, &c2), E_OK);
	KT_ASSERT_EQ(c2, 4);
	KT_ASSERT(s2 >= start + count || s2 + c2 <= start);

	KT_ASSERT_ER(ts_free_ext(vol, start, count), E_OK);
	KT_ASSERT_ER(ts_free_ext(vol, s2, c2), E_OK);
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);

	/* a run that is already free, and one outside the volume */
	KT_ASSERT_ER(ts_free_ext(vol, start, count), E_OBJ);
	KT_ASSERT_ER(ts_free_ext(vol, 0, 1), E_PAR);
	KT_ASSERT_ER(ts_free_ext(vol, sb.journal_start, 1), E_PAR);
	KT_ASSERT_ER(ts_free_ext(vol, start, 0), E_PAR);
	KT_ASSERT_ER(ts_alloc_ext(vol, 0, &s2, &c2), E_PAR);

	/* A hole of three between blocks that are in use gives a run of
	   three, not the ten that were asked for. */
	KT_ASSERT_ER(ts_alloc_ext(vol, 16, &start, &count), E_OK);
	KT_ASSERT_EQ(count, 16);
	hole = start + 4;
	KT_ASSERT_ER(ts_free_ext(vol, hole, 3), E_OK);

	KT_ASSERT_ER(ts_alloc_ext(vol, 10, &s2, &c2), E_OK);
	KT_ASSERT_EQ(s2, hole);
	KT_ASSERT_EQ(c2, 3);

	KT_ASSERT_ER(ts_free_ext(vol, s2, c2), E_OK);
	KT_ASSERT_ER(ts_free_ext(vol, start, 4), E_OK);
	KT_ASSERT_ER(ts_free_ext(vol, start + 7, 9), E_OK);
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);

	/* single blocks still work, and are runs of one */
	for ( i = 0; i < 4; i++ ) {
		KT_ASSERT_ER(ts_alloc_blk(vol, &s2), E_OK);
		KT_ASSERT_ER(ts_free_blk(vol, s2), E_OK);
	}
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);
}

/* what is written to a block is there when it is read back */
LOCAL void test_read_write( void )
{
	UB	*wbuf, *rbuf;
	UD	blk;
	INT	i;

	if ( vol <= 0 ) KT_SKIP("no volume");

	wbuf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	rbuf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(wbuf != NULL && rbuf != NULL);
	if ( wbuf == NULL || rbuf == NULL ) return;

	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_OK);
	for ( i = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) {
		wbuf[i] = (UB)(i * 13 + 5);
		rbuf[i] = 0;
	}
	KT_ASSERT_ER(ts_write_blk(vol, blk, wbuf), E_OK);
	KT_ASSERT_ER(ts_read_blk(vol, blk, rbuf), E_OK);
	for ( i = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) {
		if ( rbuf[i] != wbuf[i] ) {
			KT_ASSERT_EQ(rbuf[i], wbuf[i]);
			break;
		}
	}
	KT_ASSERT_ER(ts_free_blk(vol, blk), E_OK);

	Kfree(wbuf);
	Kfree(rbuf);
}

/* a block read twice comes from the cache the second time, and a write
   puts the new bytes there */
LOCAL void test_cache( void )
{
	T_TSFSBLK_CACHE	c0, c1;
	UB		*a, *b;
	UD		blk;
	INT		i, bad = 0;

	if ( vol <= 0 ) KT_SKIP("no volume");

	a = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	b = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(a != NULL && b != NULL);
	if ( a == NULL || b == NULL ) return;

	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_OK);
	for ( i = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) a[i] = (UB)( i * 3 + 1 );
	KT_ASSERT_ER(ts_write_blk(vol, blk, a), E_OK);
	KT_ASSERT_ER(ts_cache_blk(vol, &c0), E_OK);
	KT_ASSERT_ER(ts_read_blk(vol, blk, b), E_OK);
	KT_ASSERT_ER(ts_read_blk(vol, blk, b), E_OK);
	KT_ASSERT_ER(ts_cache_blk(vol, &c1), E_OK);
	KT_ASSERT_EQ(c1.hits - c0.hits, 2);		/* the write left it there */
	KT_ASSERT(c1.blocks >= 1 && c1.blocks <= c1.max);
	for ( i = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) if ( b[i] != a[i] ) bad++;
	KT_ASSERT_EQ(bad, 0);

	/* written again: the next read has the new bytes */
	for ( i = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) a[i] = (UB)( i * 5 + 2 );
	KT_ASSERT_ER(ts_write_blk(vol, blk, a), E_OK);
	KT_ASSERT_ER(ts_read_blk(vol, blk, b), E_OK);
	for ( i = 0, bad = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) if ( b[i] != a[i] ) bad++;
	KT_ASSERT_EQ(bad, 0);

	/* and a remount starts the cache again with what the medium holds */
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol > 0 ) {
		KT_ASSERT_ER(ts_read_blk(vol, blk, b), E_OK);
		for ( i = 0, bad = 0; i < TSFSBLK_BLOCK_SIZE; i++ ) if ( b[i] != a[i] ) bad++;
		KT_ASSERT_EQ(bad, 0);
		KT_ASSERT_ER(ts_free_blk(vol, blk), E_OK);
	}
	Kfree(a);
	Kfree(b);
}

/*
 * Requests of the kernel heap failing on four processors at once. The
 * heap is not used up: knl_Imalloc_fault (KTEST only) makes the first
 * try of each request of the four tasks fail as if the heap had no
 * room, so that the heap asks the shrinkers and tries again, as it does
 * when it is short; the requests of every other task go on as before.
 * The four wait for each other spinning, so that their requests come at
 * the same time on as many processors as there are. Every request gets
 * its memory, every task comes back, the cache gave blocks back, and it
 * works as before afterwards.
 */
#define SHR_TASKS	4
#define SHR_EACH	8		/* requests of each task */
#define SHR_PIECE	( 16 * 1024 )	/* below the size given whole pages */

IMPORT BOOL	(*knl_Imalloc_fault)( SZ size );

LOCAL volatile ID	shr_tid[SHR_TASKS];
LOCAL volatile UW	shr_ready, shr_hits, shr_got, shr_done;

/* The first try of a request of one of the four fails */
LOCAL BOOL shr_fault( SZ size )
{
	ID	me = tk_get_tid();
	INT	i;

	(void)size;
	for ( i = 0; i < SHR_TASKS; i++ ) {
		if ( shr_tid[i] == me ) {
			__atomic_add_fetch(&shr_hits, 1, __ATOMIC_RELAXED);
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL void shr_task( INT k, void *exinf )
{
	void	*p[SHR_EACH];
	INT	i;

	(void)exinf;
	shr_tid[k] = tk_get_tid();
	__atomic_add_fetch(&shr_ready, 1, __ATOMIC_ACQ_REL);
	/* all four at once; a moment given up now and then for fewer processors than four */
	for ( i = 0; __atomic_load_n(&shr_ready, __ATOMIC_ACQUIRE) < SHR_TASKS; i++ ) {
		if ( i >= 1000000 ) {
			tk_dly_tsk(1);
			i = 0;
		}
	}
	for ( i = 0; i < SHR_EACH; i++ ) {
		p[i] = Kmalloc(SHR_PIECE);
		if ( p[i] != NULL ) __atomic_add_fetch(&shr_got, 1, __ATOMIC_RELAXED);
	}
	shr_tid[k] = 0;			/* what it gives back is not failed */
	for ( i = 0; i < SHR_EACH; i++ ) {
		if ( p[i] != NULL ) Kfree(p[i]);
	}
	__atomic_add_fetch(&shr_done, 1, __ATOMIC_RELEASE);
	tk_ext_tsk();
}

LOCAL void test_shrink( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSBLK_CACHE	c0, c1;
	T_RTSK		r;
	ID		id[SHR_TASKS];
	UB		*b;
	UD		blk, last;
	INT		i, k;

	if ( vol <= 0 ) KT_SKIP("no volume");
	b = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(b != NULL);
	if ( b == NULL ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);

	/* blocks read into the cache, more than the four make it give back */
	last = ( sb.total_blocks < 4096 ) ? sb.total_blocks : 4096;
	for ( blk = 0; blk < last; blk++ ) (void)ts_read_blk(vol, blk, b);
	KT_ASSERT_ER(ts_cache_blk(vol, &c0), E_OK);
	KT_ASSERT(c0.blocks >= 256);

	shr_ready = shr_hits = shr_got = shr_done = 0;
	for ( i = 0; i < SHR_TASKS; i++ ) shr_tid[i] = 0;
	knl_Imalloc_fault = shr_fault;
	for ( i = 0; i < SHR_TASKS; i++ ) {
		id[i] = kt_cre_tsk_any((FP)shr_task, KT_PRI_LOW, NULL);
		KT_ASSERT(id[i] > 0);
		if ( id[i] > 0 ) KT_ASSERT_ER(tk_sta_tsk(id[i], i), E_OK);
	}
	for ( k = 0; k < 10000 && shr_done < SHR_TASKS; k++ ) tk_dly_tsk(1);
	knl_Imalloc_fault = NULL;
	KT_ASSERT_EQ(shr_done, SHR_TASKS);		/* none stuck in the heap or a cache */
	KT_ASSERT_ER(ts_cache_blk(vol, &c1), E_OK);
	for ( i = 0; i < SHR_TASKS; i++ ) {
		if ( id[i] <= 0 ) continue;
		for ( k = 0; k < 2000; k++ ) {
			if ( tk_ref_tsk(id[i], &r) != E_OK || r.tskstat == TTS_DMT ) break;
			tk_dly_tsk(1);
		}
		KT_ASSERT_ER(tk_del_tsk(id[i]), E_OK);
	}
	tm_printf((UB *)"  %d requests failed at once by %d tasks: %d got memory, cache %d -> %d blocks, %d given back\n",
		  (INT)shr_hits, SHR_TASKS, (INT)shr_got, (INT)c0.blocks, (INT)c1.blocks,
		  (INT)( c1.shrunk - c0.shrunk ));
	KT_ASSERT_EQ(shr_got, SHR_TASKS * SHR_EACH);	/* each tried again and got it */
	KT_ASSERT(shr_hits >= SHR_TASKS * SHR_EACH);
	KT_ASSERT(c1.shrunk > c0.shrunk);		/* the heap asked, the cache gave */
	KT_ASSERT(c1.blocks < c0.blocks);

	/* and the cache is used again as before */
	KT_ASSERT_ER(ts_read_blk(vol, 0, b), E_OK);
	KT_ASSERT_ER(ts_read_blk(vol, 0, b), E_OK);
	KT_ASSERT_ER(ts_cache_blk(vol, &c0), E_OK);
	KT_ASSERT(c0.blocks >= 1);
	Kfree(b);
}

/* the map and the counters survive a remount */
LOCAL void test_remount( void )
{
	T_TSFSBLK_SB	sb;
	UD		blk[4];
	INT		i;

	if ( vol <= 0 ) KT_SKIP("no volume");

	for ( i = 0; i < 4; i++ ) {
		KT_ASSERT_ER(ts_alloc_blk(vol, &blk[i]), E_OK);
	}
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);

	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;

	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format - 4);
	KT_ASSERT_EQ(sb.mount_count, 2);

	/* the same blocks are still taken, so new ones differ */
	{
		UD	again;

		KT_ASSERT_ER(ts_alloc_blk(vol, &again), E_OK);
		for ( i = 0; i < 4; i++ ) {
			KT_ASSERT(again != blk[i]);
		}
		KT_ASSERT_ER(ts_free_blk(vol, again), E_OK);
	}
	for ( i = 0; i < 4; i++ ) {
		KT_ASSERT_ER(ts_free_blk(vol, blk[i]), E_OK);
	}
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);
}

/* a device that holds no volume is not taken for one */
LOCAL void test_not_a_volume( void )
{
	if ( vol <= 0 ) KT_SKIP("no volume");

	/* the FAT partition is not a native volume */
	KT_ASSERT(ts_opn_vol_blk(KT_BOOTDEV) < E_OK);
	KT_ASSERT_ER(ts_opn_vol_blk("nosuch"), E_NOEXS);
}

/* a run never crosses from one group into the next */
LOCAL void test_groups( void )
{
	T_TSFSBLK_SB	sb;
	UD		start, count, first, i;

	if ( vol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	first = sb.journal_start + sb.journal_blocks;
	for ( i = 0; i < 4; i++ ) {
		KT_ASSERT_ER(ts_alloc_ext(vol, sb.ag_blocks, &start, &count), E_OK);
		KT_ASSERT(count < sb.ag_blocks);		/* the next group's head is in the way */
		KT_ASSERT_EQ(( start - first ) / sb.ag_blocks,
			     ( start + count - 1 - first ) / sb.ag_blocks);
		KT_ASSERT_ER(ts_free_ext(vol, start, count), E_OK);
	}
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);
}

/* the device empties its cache when asked, directly and through the volume */
LOCAL void test_flush( void )
{
	SZ	asize;
	ID	dd;

	if ( vol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_flush_blk(vol), E_OK);
	dd = tk_opn_dev((UB *)KT_DISK, TD_UPDATE);
	KT_ASSERT(dd > 0);
	if ( dd > 0 ) {
		KT_ASSERT_ER(tk_swri_dev(dd, TDN_FLUSH, NULL, 0, &asize), E_OK);
		tk_cls_dev(dd, 0);
	}

	/* USB mass storage, when there is one: SYNCHRONIZE CACHE */
	dd = tk_opn_dev((UB *)"uda", TD_UPDATE);
	if ( dd > 0 ) {
		KT_ASSERT_ER(tk_swri_dev(dd, TDN_FLUSH, NULL, 0, &asize), E_OK);
		tk_cls_dev(dd, 0);
	}
}

/* Write one block of the device behind the volume's back */
LOCAL ER spoil( UD blk )
{
	UB	*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	SZ	asize;
	ID	dd;
	ER	er;

	if ( buf == NULL ) return E_NOMEM;
	knl_memset(buf, 0xA5, TSFSBLK_BLOCK_SIZE);
	dd = tk_opn_dev((UB *)TSFSDEV, TD_UPDATE);
	er = ( dd > 0 ) ? tk_swri_dev(dd, (W)( blk * TSFSBLK_SECT_PER_BLK ), buf,
				       TSFSBLK_BLOCK_SIZE, &asize) : (ER)dd;
	if ( dd > 0 ) tk_cls_dev(dd, 0);
	Kfree(buf);
	return er;
}

/*
 * The two superblocks: each write goes to the other copy with the
 * generation one higher, and a volume whose newer copy is ruined opens
 * from the older one.
 */
LOCAL void test_two_superblocks( void )
{
	T_TSFSBLK_SB	sb;
	UD		gen;

	if ( vol <= 0 ) KT_SKIP("no volume");

	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);	/* written on closing */
	vol = ts_opn_vol_blk(TSFSDEV);			/* and on opening */
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	gen = sb.generation;
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);	/* generation gen + 1, in copy (gen + 1) & 1 */

	KT_ASSERT_ER(spoil(( gen + 1 ) & 1), E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.generation, gen + 1);		/* the older copy, then this opening */
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
	KT_ASSERT_EQ(sb.free_blocks, free_after_format);
}

/* a sealed block checks; one changed afterwards does not */
LOCAL void test_seal( void )
{
	UB	*buf;
	UD	blk;

	if ( vol <= 0 ) KT_SKIP("no volume");

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_OK);
	knl_memset(buf, 0x3C, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(ts_blk_seal(vol, buf, TSFSBLK_MAGIC_NODE, blk, 7), E_OK);
	KT_ASSERT_ER(ts_write_blk(vol, blk, buf), E_OK);
	knl_memset(buf, 0, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(ts_read_blk(vol, blk, buf), E_OK);
	KT_ASSERT_ER(ts_blk_check(vol, buf, TSFSBLK_MAGIC_NODE, blk), E_OK);
	KT_ASSERT_ER(ts_free_blk(vol, blk), E_OK);
	Kfree(buf);
}

/*
 * What does not pass its check stops the volume writing, and says so
 * in the superblock; the volume opens read only after that. Last, since
 * it leaves the volume that way.
 */
LOCAL void test_damage( void )
{
	T_TSFSBLK_SB	sb;
	UB		*buf;
	UD		blk, first;

	if ( vol <= 0 ) KT_SKIP("no volume");

	/* a block that claims to be somewhere else */
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_OK);
	knl_memset(buf, 0x3C, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(ts_blk_seal(vol, buf, TSFSBLK_MAGIC_NODE, blk + 1, 7), E_OK);
	KT_ASSERT_ER(ts_blk_check(vol, buf, TSFSBLK_MAGIC_NODE, blk), E_OBJ);
	Kfree(buf);

	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT(( sb.state & TSFSBLK_ST_ERROR ) != 0);
	KT_ASSERT_EQ(sb.err_blk, blk);
	KT_ASSERT_EQ(sb.err_kind, TSFSBLK_ERR_CSUM);
	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_RONLY);	/* no more writing */
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);

	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_RONLY);	/* still, until it is checked */
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);

	/* a group head ruined on the medium is found when the volume opens */
	KT_ASSERT(ts_format_blk(TSFSDEV, "TessronOS test") >= E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	first = sb.journal_start + sb.journal_blocks + sb.ag_blocks;	/* group 1 */
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	KT_ASSERT_ER(spoil(first), E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT(( sb.state & TSFSBLK_ST_ERROR ) != 0);
	KT_ASSERT_EQ(sb.err_blk, first);
	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_RONLY);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);

	/* made again, for the suites after this one */
	KT_ASSERT(ts_format_blk(TSFSDEV, "TessronOS test") >= E_OK);
	vol = 0;
}

/* ---------------------------------------------------------------- version 5 and the conversion */

#define SBV(b)		( (UW)(b)[8] | ( (UW)(b)[9] << 8 ) )		/* a superblock's version */
#define JHV(b)		( (UW)(b)[4] | ( (UW)(b)[5] << 8 ) )		/* the journal head's version */
#define CNV_PAT		0xC5

LOCAL UD	cnv_blk = 0;		/* a block a transaction wrote before the conversion */

/* Read one block of the device past the volume */
LOCAL ER raw_get( UD blk, UB *buf )
{
	SZ	asize;
	ID	dd;
	ER	er;

	dd = tk_opn_dev((UB *)TSFSDEV, TD_READ);
	if ( dd < E_OK ) return (ER)dd;
	er = tk_srea_dev(dd, (W)( blk * TSFSBLK_SECT_PER_BLK ), buf, TSFSBLK_BLOCK_SIZE, &asize);
	tk_cls_dev(dd, 0);
	return ( er >= E_OK ) ? E_OK : er;
}

LOCAL ER raw_put( UD blk, CONST UB *buf )
{
	SZ	asize;
	ID	dd;
	ER	er;

	dd = tk_opn_dev((UB *)TSFSDEV, TD_UPDATE);
	if ( dd < E_OK ) return (ER)dd;
	er = tk_swri_dev(dd, (W)( blk * TSFSBLK_SECT_PER_BLK ), buf, TSFSBLK_BLOCK_SIZE, &asize);
	tk_cls_dev(dd, 0);
	return ( er >= E_OK ) ? E_OK : er;
}

/* The superblock copies, the first spare and the journal's head, as their versions on the medium */
LOCAL void versions( UW *p_a, UW *p_b, UW *p_spare, UW *p_head )
{
	T_TSFSBLK_SB	sb;
	UB		*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);

	*p_a = *p_b = *p_spare = *p_head = 0;
	if ( buf == NULL || ts_ref_vol_blk(vol, &sb) < E_OK ) {
		if ( buf != NULL ) Kfree(buf);
		return;
	}
	if ( raw_get(0, buf) >= E_OK ) *p_a = SBV(buf);
	if ( raw_get(1, buf) >= E_OK ) *p_b = SBV(buf);
	if ( raw_get(sb.journal_start + sb.journal_blocks + sb.ag_blocks + 1, buf) >= E_OK ) *p_spare = SBV(buf);
	if ( raw_get(sb.journal_start, buf) >= E_OK ) *p_head = JHV(buf);
	Kfree(buf);
}

/* A volume of version 4 with CONVREQ and a block written by a transaction, still in the ring */
LOCAL BOOL make_v4( void )
{
	T_TSFSFMT	fmt = { TSFSBLK_VERSION, 0 };
	T_TSFSBLK_SB	sb;
	UB		*buf;
	UD		count = 0;
	ER		er;

	if ( vol > 0 ) {
		(void)ts_cls_vol_blk(vol);
		vol = 0;
	}
	if ( ts_format_blk_opt(TSFSDEV, "OLD FORMAT", &fmt) < E_OK ) return FALSE;
	vol = ts_opn_vol_blk(TSFSDEV);
	if ( vol <= 0 ) return FALSE;
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) return FALSE;
	knl_memset(buf, CNV_PAT, TSFSBLK_BLOCK_SIZE);
	er = ts_jrnl_begin(vol);
	if ( er >= E_OK ) er = ts_alloc_ext(vol, 1, &cnv_blk, &count);
	if ( er >= E_OK ) er = ts_jrnl_write(vol, cnv_blk, buf);
	if ( er >= E_OK ) er = ts_jrnl_commit(vol);
	if ( er >= E_OK ) er = ts_blk_convreq(vol, TRUE);
	Kfree(buf);
	if ( er < E_OK || ts_ref_vol_blk(vol, &sb) < E_OK ) return FALSE;
	return (BOOL)( sb.version == TSFSBLK_VERSION && ( sb.compat & TSFSBLK_COMPAT_CONVREQ ) != 0 );
}

LOCAL BOOL cnv_data( void )
{
	UB	*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	BOOL	ok;
	INT	i;

	if ( buf == NULL ) return FALSE;
	ok = (BOOL)( ts_read_blk(vol, cnv_blk, buf) >= E_OK );
	for ( i = 0; ok && i < TSFSBLK_BLOCK_SIZE; i++ ) {
		if ( buf[i] != CNV_PAT ) ok = FALSE;
	}
	Kfree(buf);
	return ok;
}

/* What a volume of either version is allowed */
LOCAL void test_lim( void )
{
	T_TSFSLIM	lim;

	if ( !make_v4() ) KT_SKIP("no block device for the native volume");
	KT_ASSERT_ER(ts_blk_lim(vol, &lim), E_OK);
	KT_ASSERT_EQ(lim.max_rec, 256);
	KT_ASSERT_EQ(lim.max_res, 64);
	KT_ASSERT_EQ(lim.max_link, 1024);
	KT_ASSERT_EQ(lim.ext_max, 15);
	KT_ASSERT(lim.meta_max > 0);
	KT_ASSERT_EQ(lim.xt_form, 4);
	KT_ASSERT_EQ(lim.txn_budget, (UINT)TSFSJ_MAX_BLOCKS);
	KT_ASSERT_EQ(ts_blk_fmt(vol), TSFSBLK_VERSION);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);

	/* version 5 has the limits version 6 has */
	{
		T_TSFSFMT	f5 = { TSFSBLK_VERSION5, 0 };

		KT_ASSERT(ts_format_blk_opt(TSFSDEV, "FORMAT 5", &f5) >= E_OK);
		vol = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(vol > 0);
		if ( vol <= 0 ) return;
		KT_ASSERT_EQ(ts_blk_fmt(vol), TSFSBLK_VERSION5);
		KT_ASSERT_ER(ts_blk_lim(vol, &lim), E_OK);
		KT_ASSERT_EQ(lim.max_rec, 0);
		KT_ASSERT_EQ(lim.ext_max, 767);
		KT_ASSERT_EQ(lim.xt_form, 5);
		KT_ASSERT_ER(ts_blk_convreq(vol, TRUE), E_OK);	/* 5 converts to 6 */
		KT_ASSERT_ER(ts_blk_convreq(vol, FALSE), E_OK);
		KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	}

	KT_ASSERT(ts_format_blk(TSFSDEV, "NEW FORMAT") >= E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_blk_lim(vol, &lim), E_OK);
	KT_ASSERT_EQ(lim.max_rec, 0);
	KT_ASSERT_EQ(lim.max_res, 0);
	KT_ASSERT_EQ(lim.max_link, 0);
	KT_ASSERT_EQ(lim.ext_max, 767);
	KT_ASSERT_EQ(lim.meta_max, 0);
	KT_ASSERT_EQ(lim.xt_form, 5);
	KT_ASSERT_EQ(lim.txn_budget, (UINT)ts_jrnl_budget(vol));
	KT_ASSERT_EQ(ts_blk_fmt(vol), TSFSBLK_VERSION6);
	KT_ASSERT_ER(ts_blk_convreq(vol, TRUE), E_OBJ);		/* nothing to convert */
	KT_ASSERT_ER(ts_blk_convert(vol), E_OK);		/* nothing done */
}

/*
 * The conversion of a volume of version 4: the superblock copies and
 * the spares say version 6, the journal's head version 5, CONVREQ is
 * gone, what was in the ring is in place, and the volume opens again as
 * version 6 with a journal of version 5 that comes back from a cut in
 * the power.
 */
LOCAL void test_convert( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSJRNL	j;
	UW		a, b, sp, hd;

	if ( !make_v4() ) KT_SKIP("no block device for the native volume");
	versions(&a, &b, &sp, &hd);
	KT_ASSERT_EQ(a, TSFSBLK_VERSION);
	KT_ASSERT_EQ(hd, TSFSJ_VERSION);
	KT_ASSERT_ER(ts_blk_convreq(vol, FALSE), E_OK);		/* off and on again */
	KT_ASSERT_ER(ts_blk_convreq(vol, TRUE), E_OK);

	KT_ASSERT_ER(ts_blk_convert(vol), E_OK);
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);
	KT_ASSERT(( sb.incompat & TSFSBLK_INCOMPAT_FMT5 ) != 0);
	KT_ASSERT(( sb.incompat & TSFSBLK_INCOMPAT_FMT6 ) != 0);
	KT_ASSERT_EQ(sb.compat & TSFSBLK_COMPAT_CONVREQ, 0);
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
	KT_ASSERT_ER(ts_jrnl_ref(vol, &j), E_OK);
	KT_ASSERT(j.v5);
	KT_ASSERT_EQ(j.used, 0);
	versions(&a, &b, &sp, &hd);
	KT_ASSERT_EQ(a, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(b, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(sp, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(hd, TSFSJ_VERSION5);
	KT_ASSERT(cnv_data());

	/* a transaction of version 5, cut after its commit */
	KT_ASSERT_ER(ts_jrnl_fault(vol, TSFSJ_FAULT_AFTER_COMMIT), E_OK);
	KT_ASSERT_ER(ts_jrnl_begin(vol), E_OK);
	{
		UB	*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);

		KT_ASSERT(buf != NULL);
		if ( buf != NULL ) {
			knl_memset(buf, CNV_PAT ^ 0xFF, TSFSBLK_BLOCK_SIZE);
			KT_ASSERT_ER(ts_jrnl_write(vol, cnv_blk, buf), E_OK);
			Kfree(buf);
		}
	}
	KT_ASSERT_ER(ts_jrnl_commit(vol), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(vol, TSFSJ_FAULT_NONE), E_OK);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT(!knl_jrnl_conv_left(vol));
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
	{
		UB	*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);

		KT_ASSERT(buf != NULL);
		if ( buf != NULL ) {
			KT_ASSERT_ER(ts_read_blk(vol, cnv_blk, buf), E_OK);
			KT_ASSERT_EQ(buf[0], (UB)( CNV_PAT ^ 0xFF ));
			Kfree(buf);
		}
	}
	KT_ASSERT_ER(ts_blk_convert(vol), E_OK);			/* once is enough */
}

/*
 * The conversion stopped as the power would stop it after each of its
 * writes. Before the superblock: version 4 and CONVREQ, and converting
 * again finishes it. After the first copy of the superblock: version 6,
 * and opening writes the head of version 5, the other copy and the
 * spares.
 */
LOCAL void test_convert_cut( void )
{
	static CONST UINT	where[] = { TSFSBLK_CNV_RING, TSFSBLK_CNV_SB, TSFSBLK_CNV_PAIR, TSFSBLK_CNV_SPARE };
	T_TSFSBLK_SB	sb;
	T_TSFSJRNL	j;
	UW		a, b, sp, hd;
	INT		w;

	for ( w = 0; w < (INT)( sizeof(where) / sizeof(where[0]) ); w++ ) {
		if ( !make_v4() ) KT_SKIP("no block device for the native volume");
		KT_ASSERT_ER(ts_blk_convert_fault(vol, where[w]), E_OK);
		KT_ASSERT_ER(ts_blk_convert(vol), E_OK);
		KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
		vol = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(vol > 0);
		if ( vol <= 0 ) return;
		KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
		KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
		KT_ASSERT_ER(ts_jrnl_ref(vol, &j), E_OK);
		KT_ASSERT(cnv_data());
		versions(&a, &b, &sp, &hd);
		if ( where[w] == TSFSBLK_CNV_RING ) {
			KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION);
			KT_ASSERT(( sb.compat & TSFSBLK_COMPAT_CONVREQ ) != 0);
			KT_ASSERT(!j.v5);
			KT_ASSERT(!knl_jrnl_conv_left(vol));
			KT_ASSERT_EQ(hd, TSFSJ_VERSION);
			KT_ASSERT_ER(ts_blk_convert(vol), E_OK);	/* again, to the end */
			KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
			KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);
			versions(&a, &b, &sp, &hd);
		} else {
			KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);
			KT_ASSERT_EQ(sb.compat & TSFSBLK_COMPAT_CONVREQ, 0);
			KT_ASSERT(j.v5);
			KT_ASSERT(knl_jrnl_conv_left(vol));
		}
		KT_ASSERT_EQ(a, TSFSBLK_VERSION6);
		KT_ASSERT_EQ(b, TSFSBLK_VERSION6);
		KT_ASSERT_EQ(sp, TSFSBLK_VERSION6);
		KT_ASSERT_EQ(hd, TSFSJ_VERSION5);

		/* and the next opening finds nothing left */
		KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
		vol = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(vol > 0);
		if ( vol <= 0 ) return;
		KT_ASSERT(!knl_jrnl_conv_left(vol));
		KT_ASSERT(cnv_data());
		tm_printf((UB *)"  stopped after %d: opened again as version 6\n", (INT)where[w]);
	}
}

/*
 * A volume of version 5 whose journal's head is of version 4 with a
 * transaction in the ring after it is not one a conversion left: it is
 * marked damaged and the ring is not put back. Made by hand: a volume of
 * version 4 cut after a commit, its superblock then said to be version 5.
 */
LOCAL void test_convert_wrong( void )
{
	T_TSFSBLK_SB	sb;
	UB		*buf;
	UD		gen, g;
	INT		c, i;

	if ( !make_v4() ) KT_SKIP("no block device for the native volume");
	KT_ASSERT_ER(ts_jrnl_checkpoint(vol), E_OK);		/* the pattern in place */
	KT_ASSERT_ER(ts_jrnl_fault(vol, TSFSJ_FAULT_AFTER_COMMIT), E_OK);
	KT_ASSERT_ER(ts_jrnl_begin(vol), E_OK);
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	knl_memset(buf, 0x3D, TSFSBLK_BLOCK_SIZE);
	KT_ASSERT_ER(ts_jrnl_write(vol, cnv_blk, buf), E_OK);
	KT_ASSERT_ER(ts_jrnl_commit(vol), E_OK);
	KT_ASSERT_ER(ts_jrnl_fault(vol, TSFSJ_FAULT_NONE), E_OK);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = 0;

	/* the newer copy of the superblock, made version 5 with FMT5 */
	gen = 0;
	c = 0;
	for ( i = 0; i < 2; i++ ) {
		KT_ASSERT_ER(raw_get((UD)i, buf), E_OK);
		g = (UD)buf[16] | ( (UD)buf[17] << 8 ) | ( (UD)buf[18] << 16 ) | ( (UD)buf[19] << 24 );
		if ( g >= gen ) { gen = g; c = i; }
	}
	KT_ASSERT_ER(raw_get((UD)c, buf), E_OK);
	buf[8] = (UB)TSFSBLK_VERSION5;
	buf[288] |= (UB)TSFSBLK_INCOMPAT_FMT5;
	{
		UW	crc = ts_crc32c(buf, 4092);

		buf[4092] = (UB)crc; buf[4093] = (UB)( crc >> 8 );
		buf[4094] = (UB)( crc >> 16 ); buf[4095] = (UB)( crc >> 24 );
	}
	KT_ASSERT_ER(raw_put((UD)c, buf), E_OK);
	Kfree(buf);

	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION5);
	KT_ASSERT(( sb.state & TSFSBLK_ST_ERROR ) != 0);
	KT_ASSERT(!knl_jrnl_ready(vol));
	KT_ASSERT(cnv_data());					/* the ring was not put back */
	KT_ASSERT_ER(ts_jrnl_begin(vol), E_RONLY);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = 0;
}

/* A 64-bit field of a superblock copy set, and the copy sealed again */
LOCAL void sb_set( UB *buf, INT at, UD val )
{
	UW	crc;
	INT	i;

	for ( i = 0; i < 8; i++ ) buf[at + i] = (UB)( val >> ( 8 * i ) );
	crc = ts_crc32c(buf, 4092);
	buf[4092] = (UB)crc; buf[4093] = (UB)( crc >> 8 );
	buf[4094] = (UB)( crc >> 16 ); buf[4095] = (UB)( crc >> 24 );
}

/*
 * A superblock whose checksum holds but whose layout cannot be refused
 * to open: groups larger than a head's map checksums cover (AG_BLOCKS,
 * at byte 128), more groups than the volume holds (AG_COUNT, 136), and a
 * volume larger than its device (TOTAL, 112). Each is written into both
 * copies; the volume made anew opens again.
 */
LOCAL void test_bad_superblock( void )
{
	static CONST struct { INT at; UD val; } bad[] = {
		{ 128, (UD)1 << 40 },		/* ag_blocks */
		{ 128, 1 },
		{ 136, (UD)1 << 60 },		/* ag_count */
		{ 112, (UD)1 << 50 },		/* total_blocks */
	};
	UB	*buf, *keep;
	ID	v;
	INT	i, c;

	if ( vol > 0 ) {
		(void)ts_cls_vol_blk(vol);
		vol = 0;
	}
	if ( ts_format_blk(TSFSDEV, "TessronOS test") < E_OK ) {
		KT_SKIP("no block device for the native volume");
	}
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	keep = (UB *)Kmalloc(2 * TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL && keep != NULL);
	if ( buf == NULL || keep == NULL ) {
		Kfree(buf);
		Kfree(keep);
		return;
	}
	for ( c = 0; c < 2; c++ ) KT_ASSERT_ER(raw_get((UD)c, keep + c * TSFSBLK_BLOCK_SIZE), E_OK);
	for ( i = 0; i < (INT)( sizeof(bad) / sizeof(bad[0]) ); i++ ) {
		for ( c = 0; c < 2; c++ ) {
			knl_memcpy(buf, keep + c * TSFSBLK_BLOCK_SIZE, TSFSBLK_BLOCK_SIZE);
			sb_set(buf, bad[i].at, bad[i].val);
			KT_ASSERT_ER(raw_put((UD)c, buf), E_OK);
		}
		v = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(v < E_OK);
		if ( v > 0 ) (void)ts_cls_vol_blk(v);
	}
	for ( c = 0; c < 2; c++ ) KT_ASSERT_ER(raw_put((UD)c, keep + c * TSFSBLK_BLOCK_SIZE), E_OK);
	Kfree(buf);
	Kfree(keep);
	v = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(v > 0);				/* the good copies open again */
	if ( v > 0 ) (void)ts_cls_vol_blk(v);
}

/* ---------------------------------------------------------------- version 6 */

/* A volume of version 5 with CONVREQ and a block written by a transaction, still in the ring */
LOCAL BOOL make_v5( void )
{
	T_TSFSFMT	fmt = { TSFSBLK_VERSION5, 0 };
	T_TSFSBLK_SB	sb;
	UB		*buf;
	UD		count = 0;
	ER		er;

	if ( vol > 0 ) {
		(void)ts_cls_vol_blk(vol);
		vol = 0;
	}
	if ( ts_format_blk_opt(TSFSDEV, "FORMAT 5", &fmt) < E_OK ) return FALSE;
	vol = ts_opn_vol_blk(TSFSDEV);
	if ( vol <= 0 ) return FALSE;
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) return FALSE;
	knl_memset(buf, CNV_PAT, TSFSBLK_BLOCK_SIZE);
	er = ts_jrnl_begin(vol);
	if ( er >= E_OK ) er = ts_alloc_ext(vol, 1, &cnv_blk, &count);
	if ( er >= E_OK ) er = ts_jrnl_write(vol, cnv_blk, buf);
	if ( er >= E_OK ) er = ts_jrnl_commit(vol);
	if ( er >= E_OK ) er = ts_blk_convreq(vol, TRUE);
	Kfree(buf);
	if ( er < E_OK || ts_ref_vol_blk(vol, &sb) < E_OK ) return FALSE;
	return (BOOL)( sb.version == TSFSBLK_VERSION5 && ( sb.compat & TSFSBLK_COMPAT_CONVREQ ) != 0 );
}

/*
 * The conversion of a volume of version 5: the superblock copies and the
 * spares say version 6 with FMT5 and FMT6, the journal keeps its head of
 * version 5 (it is not written again), CONVREQ is gone, and the volume
 * opens again as version 6.
 */
LOCAL void test_convert5( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSJRNL	j;
	UW		a, b, sp, hd;

	if ( !make_v5() ) KT_SKIP("no block device for the native volume");
	versions(&a, &b, &sp, &hd);
	KT_ASSERT_EQ(a, TSFSBLK_VERSION5);
	KT_ASSERT_EQ(hd, TSFSJ_VERSION5);
	KT_ASSERT_ER(ts_blk_convert(vol), E_OK);
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);
	KT_ASSERT(( sb.incompat & ( TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6 ) )
		  == ( TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6 ));
	KT_ASSERT_EQ(sb.compat & TSFSBLK_COMPAT_CONVREQ, 0);
	KT_ASSERT_EQ(ts_blk_fmt(vol), TSFSBLK_VERSION6);
	KT_ASSERT_ER(ts_jrnl_ref(vol, &j), E_OK);
	KT_ASSERT(j.v5);
	versions(&a, &b, &sp, &hd);
	KT_ASSERT_EQ(a, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(b, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(sp, TSFSBLK_VERSION6);
	KT_ASSERT_EQ(hd, TSFSJ_VERSION5);
	KT_ASSERT(cnv_data());
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT(!knl_jrnl_conv_left(vol));
	KT_ASSERT_EQ(ts_blk_fmt(vol), TSFSBLK_VERSION6);
	KT_ASSERT(cnv_data());
	KT_ASSERT_ER(ts_blk_convert(vol), E_OK);			/* nothing more to do */
}

/* The conversion from version 5 stopped after each of its writes: version 5 or 6, nothing between */
LOCAL void test_convert5_cut( void )
{
	static CONST UINT	where[] = { TSFSBLK_CNV_RING, TSFSBLK_CNV_SB, TSFSBLK_CNV_PAIR, TSFSBLK_CNV_SPARE };
	T_TSFSBLK_SB	sb;
	UW		a, b, sp, hd;
	INT		w;

	for ( w = 0; w < (INT)( sizeof(where) / sizeof(where[0]) ); w++ ) {
		if ( !make_v5() ) KT_SKIP("no block device for the native volume");
		KT_ASSERT_ER(ts_blk_convert_fault(vol, where[w]), E_OK);
		KT_ASSERT_ER(ts_blk_convert(vol), E_OK);
		KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
		vol = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(vol > 0);
		if ( vol <= 0 ) return;
		KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
		KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
		KT_ASSERT(cnv_data());
		if ( where[w] == TSFSBLK_CNV_RING ) {
			KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION5);
			KT_ASSERT(( sb.compat & TSFSBLK_COMPAT_CONVREQ ) != 0);
			KT_ASSERT_ER(ts_blk_convert(vol), E_OK);	/* again, to the end */
			KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
		}
		KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);
		KT_ASSERT_EQ(sb.compat & TSFSBLK_COMPAT_CONVREQ, 0);
		versions(&a, &b, &sp, &hd);
		KT_ASSERT_EQ(hd, TSFSJ_VERSION5);
		KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
		vol = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(vol > 0);
		if ( vol <= 0 ) return;
		versions(&a, &b, &sp, &hd);
		KT_ASSERT_EQ(a, TSFSBLK_VERSION6);
		KT_ASSERT_EQ(b, TSFSBLK_VERSION6);
		KT_ASSERT_EQ(sp, TSFSBLK_VERSION6);
		tm_printf((UB *)"  version 5 stopped after %d: opened again as version 6\n", (INT)where[w]);
	}
}

/* The generation of a superblock copy on the medium */
LOCAL UD sb_gen( CONST UB *buf )
{
	UD	g = 0;
	INT	i;

	for ( i = 0; i < 8; i++ ) g |= (UD)buf[16 + i] << ( 8 * i );
	return g;
}

/*
 * A copy of the superblock whose version and features do not agree is
 * not read: version 6 without FMT6, version 5 with FMT6, FMT6 without
 * FMT5, version 4 with FMT6. Each is written into the newer copy, and
 * the volume opens from the older one; with both copies so it does not
 * open.
 */
LOCAL void test_fmt6_copies( void )
{
	static CONST struct { UW ver; UB inc; } bad[] = {
		{ TSFSBLK_VERSION6, (UB)TSFSBLK_INCOMPAT_FMT5 },
		{ TSFSBLK_VERSION5, (UB)( TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6 ) },
		{ TSFSBLK_VERSION6, (UB)TSFSBLK_INCOMPAT_FMT6 },
		{ TSFSBLK_VERSION, (UB)TSFSBLK_INCOMPAT_FMT6 },
	};
	T_TSFSBLK_SB	sb;
	UB		*buf, *keep;
	UD		g[2];
	INT		i, c, newer;
	ID		v;

	if ( vol > 0 ) {
		(void)ts_cls_vol_blk(vol);
		vol = 0;
	}
	if ( ts_format_blk(TSFSDEV, "FORMAT 6") < E_OK ) KT_SKIP("no block device for the native volume");
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	keep = (UB *)Kmalloc(2 * TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL && keep != NULL);
	if ( buf == NULL || keep == NULL ) {
		Kfree(buf);
		Kfree(keep);
		return;
	}
	for ( i = 0; i < (INT)( sizeof(bad) / sizeof(bad[0]) ); i++ ) {
		for ( c = 0; c < 2; c++ ) {
			KT_ASSERT_ER(raw_get((UD)c, keep + c * TSFSBLK_BLOCK_SIZE), E_OK);
			g[c] = sb_gen(keep + c * TSFSBLK_BLOCK_SIZE);
		}
		newer = ( g[0] >= g[1] ) ? 0 : 1;
		knl_memcpy(buf, keep + newer * TSFSBLK_BLOCK_SIZE, TSFSBLK_BLOCK_SIZE);
		buf[8] = (UB)bad[i].ver;
		buf[9] = 0;
		buf[288] = (UB)( ( buf[288] & ~(UB)( TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6 ) ) | bad[i].inc );
		sb_set(buf, 16, g[newer] + 10);			/* newer still, by far */
		KT_ASSERT_ER(raw_put((UD)newer, buf), E_OK);
		v = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(v > 0);
		if ( v <= 0 ) break;
		KT_ASSERT_ER(ts_ref_vol_blk(v, &sb), E_OK);
		KT_ASSERT_EQ(sb.version, TSFSBLK_VERSION6);	/* from the older copy */
		KT_ASSERT(sb.generation < g[newer] + 10);
		KT_ASSERT_ER(ts_cls_vol_blk(v), E_OK);

		/* both copies so: no volume */
		for ( c = 0; c < 2; c++ ) {
			KT_ASSERT_ER(raw_get((UD)c, buf), E_OK);
			buf[8] = (UB)bad[i].ver;
			buf[9] = 0;
			buf[288] = (UB)( ( buf[288] & ~(UB)( TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6 ) )
				       | bad[i].inc );
			sb_set(buf, 16, sb_gen(buf));
			KT_ASSERT_ER(raw_put((UD)c, buf), E_OK);
		}
		v = ts_opn_vol_blk(TSFSDEV);
		KT_ASSERT(v < E_OK);
		if ( v > 0 ) (void)ts_cls_vol_blk(v);
		for ( c = 0; c < 2; c++ ) KT_ASSERT_ER(raw_put((UD)c, keep + c * TSFSBLK_BLOCK_SIZE), E_OK);
	}
	Kfree(buf);
	Kfree(keep);
	v = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(v > 0);
	if ( v > 0 ) (void)ts_cls_vol_blk(v);
}

/*
 * A read-only feature this code does not know: the volume opens, read
 * only, and nothing is allocated on it
 */
LOCAL void test_rocompat( void )
{
	T_TSFSBLK_SB	sb;
	UB		*buf;
	UD		blk;
	INT		c;

	if ( vol > 0 ) {
		(void)ts_cls_vol_blk(vol);
		vol = 0;
	}
	if ( ts_format_blk(TSFSDEV, "RO COMPAT") < E_OK ) KT_SKIP("no block device for the native volume");
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	for ( c = 0; c < 2; c++ ) {
		KT_ASSERT_ER(raw_get((UD)c, buf), E_OK);
		sb_set(buf, 280, 0x8000000000000000ULL);	/* ro_compat */
		KT_ASSERT_ER(raw_put((UD)c, buf), E_OK);
	}
	Kfree(buf);
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) return;
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.ro_compat, 0x8000000000000000ULL);
	KT_ASSERT_EQ(sb.state & TSFSBLK_ST_ERROR, 0);
	KT_ASSERT_ER(ts_alloc_blk(vol, &blk), E_RONLY);
	KT_ASSERT_ER(ts_blk_convreq(vol, FALSE), E_OK);		/* nothing to write */
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = 0;
	KT_ASSERT(ts_format_blk(TSFSDEV, "TessronOS test") >= E_OK);
}

/*
 * The fields of the superblock kept for later features: kept as read
 * when the superblock is written, counted by the inspection when not 0,
 * and made 0 by the mend
 */
LOCAL void test_sb_kept( void )
{
	T_TSFSBLK_SB	sb;
	T_TSFSBLKINSP	in;
	UB		*buf;
	UD		mended = 0;
	INT		c;

	if ( vol > 0 ) {
		(void)ts_cls_vol_blk(vol);
		vol = 0;
	}
	if ( ts_format_blk(TSFSDEV, "KEPT") < E_OK ) KT_SKIP("no block device for the native volume");
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	KT_ASSERT(buf != NULL);
	if ( buf == NULL ) return;
	for ( c = 0; c < 2; c++ ) {
		KT_ASSERT_ER(raw_get((UD)c, buf), E_OK);
		sb_set(buf, 424, 77);				/* the root of the tree of checksums */
		KT_ASSERT_ER(raw_put((UD)c, buf), E_OK);
	}
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) {
		Kfree(buf);
		return;
	}
	KT_ASSERT_ER(ts_ref_vol_blk(vol, &sb), E_OK);
	KT_ASSERT_EQ(sb.csum_root, 77);
	KT_ASSERT_ER(ts_set_label_blk(vol, (CONST UB *)"KEPT 2"), E_OK);
	KT_ASSERT_ER(ts_sync_blk(vol), E_OK);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	for ( c = 0; c < 2; c++ ) {
		KT_ASSERT_ER(raw_get((UD)c, buf), E_OK);
		KT_ASSERT_EQ(buf[424], 77);			/* written back as read */
	}
	vol = ts_opn_vol_blk(TSFSDEV);
	KT_ASSERT(vol > 0);
	if ( vol <= 0 ) {
		Kfree(buf);
		return;
	}
	KT_ASSERT_ER(ts_blk_inspect(vol, &in), E_OK);
	KT_ASSERT_EQ(in.rsv_bad, 1);
	KT_ASSERT_ER(ts_blk_mend(vol, &mended), E_OK);
	KT_ASSERT(mended >= 1);
	KT_ASSERT_ER(ts_blk_inspect(vol, &in), E_OK);
	KT_ASSERT_EQ(in.rsv_bad, 0);
	KT_ASSERT_ER(ts_set_label_blk(vol, (CONST UB *)"KEPT 3"), E_OK);	/* the other copy written too */
	KT_ASSERT_ER(ts_sync_blk(vol), E_OK);
	KT_ASSERT_ER(ts_cls_vol_blk(vol), E_OK);
	vol = 0;
	for ( c = 0; c < 2; c++ ) {
		KT_ASSERT_ER(raw_get((UD)c, buf), E_OK);
		KT_ASSERT_EQ(buf[424], 0);
	}
	Kfree(buf);
	KT_ASSERT(ts_format_blk(TSFSDEV, "TessronOS test") >= E_OK);
}

EXPORT void ktest_tsfsblk( void )
{
	KT_RUN(test_crc32c);
	KT_RUN(test_format);
	KT_RUN(test_alloc);
	KT_RUN(test_extent);
	KT_RUN(test_read_write);
	KT_RUN(test_remount);
	KT_RUN(test_cache);
	KT_RUN(test_shrink);
	KT_RUN(test_groups);
	KT_RUN(test_flush);
	KT_RUN(test_not_a_volume);
	KT_RUN(test_two_superblocks);
	KT_RUN(test_seal);
	KT_RUN(test_damage);
	KT_RUN(test_lim);
	KT_RUN(test_convert);
	KT_RUN(test_convert_cut);
	KT_RUN(test_convert_wrong);
	KT_RUN(test_bad_superblock);
	KT_RUN(test_convert5);
	KT_RUN(test_convert5_cut);
	KT_RUN(test_fmt6_copies);
	KT_RUN(test_rocompat);
	KT_RUN(test_sb_kept);

	if ( vol > 0 ) {
		ts_cls_vol_blk(vol);
		vol = 0;
	}
	/* made again, for the suites after this one */
	(void)ts_format_blk(TSFSDEV, "TessronOS test");
}
