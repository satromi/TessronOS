/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_discard.c
 *	Blocks the device may forget (TDN_DISCARD, include/ts/blk.h): what
 *	each disk says of it, the requests it refuses, and a discard of
 *	sectors nothing uses.
 *
 *	Every disk the drivers may register is looked for: the virtio
 *	disks, the NVMe and SATA disks and the SD card. One that cannot
 *	answers E_PAR to the read and to the write. One that can says how
 *	much a request takes (maxblk) and the run it forgets as one (gran,
 *	at least 1, no more than maxblk), refuses a range that does not
 *	fit the unit, and takes a range of sectors: the sectors around it
 *	keep what was written to them.
 *
 *	Under QEMU the sectors are those of the whole disk that no
 *	partition holds (past the last one when there is room, as
 *	ktest_blk writes there too), so a disk added for the test with no
 *	partition table is used from its start. On a board the whole disk
 *	is only read, and the sectors are the last of the scratch
 *	partition, which also tries the partition's offset. What the
 *	sectors held is written back after. A board's disk that begins
 *	with DSC_MARK in its first sector was made for this test alone (a
 *	disk image added to the QEMU machine): it is used whole past that
 *	sector, as under QEMU virt.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/blk.h>

#define DSC_RUN		64		/* sectors discarded */
/*
 * A request longer than maxblk, which the driver parts, is tried when
 * maxblk is below this. The SD card under QEMU (8192 sectors a request)
 * is left out: the emulator erases a card's sectors one by one with its
 * processors stopped, for long enough to be taken for a lockup.
 */
#define DSC_LONG_MAX	8192
#define DSC_MARK	"TESSRON-DISCARD-SCRATCH"	/* sector 0 of a disk made for this test */

LOCAL CONST char * CONST dsc_disks[] = {
	"vblka", "vblkb", "vblkc", "vblkd", "nvmea", "nvmeb", "sataa", "satab", "sda",
};

LOCAL ER dsc_readfn( void *exinf, UD start, UD nsect, void *buf )
{
	SZ	asz = 0;

	return tk_srea_dev_d(*(ID *)exinf, (D)start, buf, (SZ)( nsect * BLK_SECTOR_SIZE ), &asz);
}

/* A request to discard; the error it ends with */
LOCAL ER dsc_write( ID dd, D start, D count )
{
	T_DEVDSC	ds;
	SZ		asz = 0;
	ER		er;

	ds.start = start;
	ds.count = count;
	er = tk_swri_dev(dd, TDN_DISCARD, &ds, sizeof(ds), &asz);
	return ( er >= E_OK ) ? E_OK : er;
}

LOCAL void dsc_fill( UB *p, UD nsect, UB seed )
{
	UD	i;

	for ( i = 0; i < nsect * BLK_SECTOR_SIZE; i++ ) {
		p[i] = (UB)( seed + i * 7 + ( i >> 9 ) );
	}
}

LOCAL BOOL dsc_same( CONST UB *p, UD nsect, UB seed )
{
	UD	i;

	for ( i = 0; i < nsect * BLK_SECTOR_SIZE; i++ ) {
		if ( p[i] != (UB)( seed + i * 7 + ( i >> 9 ) ) ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL dsc_eq( CONST UB *a, CONST UB *b, UD n )
{
	UD	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

/*
 * The sectors no partition holds on the disk of nsect sectors: past the
 * last partition when there is room for `want`, else the largest run
 * between them. The table's own sectors (the first 34 and the last 33
 * of a GPT, the first of an MBR) are left out. FALSE when there is none.
 */
LOCAL BOOL dsc_gap( ID dd, UD nsect, UD want, UD *p_at, UD *p_len )
{
	T_PARTTBL	*tbl = (T_PARTTBL *)Kmalloc(sizeof(T_PARTTBL));
	UD		lo, hi, end = 0, best = 0, best_at = 0, s, e;
	INT		n, i, k;

	if ( tbl == NULL ) return FALSE;
	n = knl_read_parttbl(dsc_readfn, &dd, nsect, tbl);
	if ( n < 0 ) n = 0;
	lo = ( n > 0 && tbl->gpt ) ? 34 : ( n > 0 ) ? 1 : 0;
	hi = ( n > 0 && tbl->gpt ) ? nsect - 33 : nsect;
	for ( i = 0; i < n; i++ ) {
		if ( tbl->part[i].valid && tbl->part[i].start + tbl->part[i].nsect > end ) {
			end = tbl->part[i].start + tbl->part[i].nsect;
		}
	}
	if ( end < lo ) end = lo;
	if ( hi > end && hi - end >= want ) {
		*p_at = end;
		*p_len = hi - end;
		Kfree(tbl);
		return TRUE;
	}
	/* the runs between partitions: from each end (and lo) to the next start */
	for ( k = -1; k < n; k++ ) {
		if ( k >= 0 && !tbl->part[k].valid ) continue;
		s = ( k < 0 ) ? lo : tbl->part[k].start + tbl->part[k].nsect;
		e = hi;
		for ( i = 0; i < n; i++ ) {
			if ( tbl->part[i].valid && tbl->part[i].start >= s && tbl->part[i].start < e ) {
				e = tbl->part[i].start;
			}
		}
		for ( i = 0; i < n; i++ ) {
			if ( tbl->part[i].valid && s >= tbl->part[i].start
			  && s < tbl->part[i].start + tbl->part[i].nsect ) {
				e = s;		/* inside a partition */
			}
		}
		if ( e > s && e - s > best ) {
			best = e - s;
			best_at = s;
		}
	}
	Kfree(tbl);
	*p_at = best_at;
	*p_len = best;
	return ( best > 0 );
}

/* Ranges the unit does not hold are refused, and nothing is discarded for them */
LOCAL void dsc_bounds( ID dd, UD nsect )
{
	KT_ASSERT_ER(dsc_write(dd, -1, 1), E_PAR);
	KT_ASSERT_ER(dsc_write(dd, 0, 0), E_PAR);
	KT_ASSERT_ER(dsc_write(dd, 0, -1), E_PAR);
	KT_ASSERT_ER(dsc_write(dd, (D)nsect, 1), E_PAR);
	KT_ASSERT_ER(dsc_write(dd, (D)nsect - 1, 2), E_PAR);
	KT_ASSERT_ER(dsc_write(dd, 0, (D)nsect + 1), E_PAR);
	{
		T_DEVDSC	ds;
		SZ		asz = 0;

		/* a request smaller than T_DEVDSC */
		ds.start = 0;
		ds.count = 1;
		KT_ASSERT(tk_swri_dev(dd, TDN_DISCARD, &ds, sizeof(ds) - 1, &asz) < E_OK);
	}
}

/*
 * Sectors at..at + len - 1 of the unit discarded, with one sector
 * written either side of them that keeps what it holds; what all of
 * them held put back after. `restore` is FALSE where nothing else keeps
 * data (under QEMU, past the partitions).
 */
LOCAL void dsc_region( ID dd, CONST char *name, UD at, UD len, CONST T_DEVDSCINFO *di, BOOL restore )
{
	UD	n = len + 2;
	UB	*save = NULL, *buf = (UB *)Kmalloc((SZ)( n * BLK_SECTOR_SIZE ));
	SZ	asz = 0;
	UD	i;
	BOOL	zero;

	if ( buf == NULL ) {
		KT_ASSERT(buf != NULL);
		return;
	}
	if ( restore ) {
		save = (UB *)Kmalloc((SZ)( n * BLK_SECTOR_SIZE ));
		KT_ASSERT(save != NULL);
		if ( save == NULL ) {
			Kfree(buf);
			return;
		}
		KT_ASSERT_ER(tk_srea_dev_d(dd, (D)( at - 1 ), save, (SZ)( n * BLK_SECTOR_SIZE ), &asz), E_OK);
	}
	dsc_fill(buf, n, 0x5a);
	KT_ASSERT_ER(tk_swri_dev_d(dd, (D)( at - 1 ), buf, (SZ)( n * BLK_SECTOR_SIZE ), &asz), E_OK);

	KT_ASSERT_ER(dsc_write(dd, (D)at, (D)len), E_OK);

	knl_memset(buf, 0, (SZ)( n * BLK_SECTOR_SIZE ));
	KT_ASSERT_ER(tk_srea_dev_d(dd, (D)( at - 1 ), buf, (SZ)( n * BLK_SECTOR_SIZE ), &asz), E_OK);
	{
		UB	*ref = (UB *)Kmalloc((SZ)( n * BLK_SECTOR_SIZE ));

		if ( ref != NULL ) {
			dsc_fill(ref, n, 0x5a);
			/* the sector before and the one after are untouched */
			KT_ASSERT(dsc_eq(buf, ref, BLK_SECTOR_SIZE));
			KT_ASSERT(dsc_eq(buf + ( n - 1 ) * BLK_SECTOR_SIZE,
					 ref + ( n - 1 ) * BLK_SECTOR_SIZE, BLK_SECTOR_SIZE));
			Kfree(ref);
		}
	}
	zero = TRUE;
	for ( i = BLK_SECTOR_SIZE; i < ( n - 1 ) * BLK_SECTOR_SIZE; i++ ) {
		if ( buf[i] != 0 && buf[i] != 0xff ) {
			zero = FALSE;
			break;
		}
	}
	tm_printf((UB *)"  DISCARD %s: %ld sectors at %ld taken, %s afterwards\n", name, (D)len, (D)at,
		  zero ? "they read erased" : "they read as written (the device keeps them)");

	/* written again afterwards, the sectors read what was written */
	dsc_fill(buf, n, 0x33);
	KT_ASSERT_ER(tk_swri_dev_d(dd, (D)( at - 1 ), buf, (SZ)( n * BLK_SECTOR_SIZE ), &asz), E_OK);
	knl_memset(buf, 0, (SZ)( n * BLK_SECTOR_SIZE ));
	KT_ASSERT_ER(tk_srea_dev_d(dd, (D)( at - 1 ), buf, (SZ)( n * BLK_SECTOR_SIZE ), &asz), E_OK);
	KT_ASSERT(dsc_same(buf, n, 0x33));

	if ( restore ) {
		KT_ASSERT_ER(tk_swri_dev_d(dd, (D)( at - 1 ), save, (SZ)( n * BLK_SECTOR_SIZE ), &asz), E_OK);
		Kfree(save);
	}
	Kfree(buf);
	(void)di;
}

/*
 * One disk: what it says, and on a disk that can, the bounds and the
 * sectors discarded (whole disk under QEMU)
 */
LOCAL void dsc_disk( CONST char *name, INT *p_seen, INT *p_can )
{
	T_DEVDSCINFO	di;
	DiskInfo	info;
	SZ		asz = 0;
	UD		nsect, at = 0, len = 0, run;
	ID		dd;
	ER		er;
	BOOL		marked = FALSE;

	dd = tk_opn_dev((UB *)name, KT_BOARD ? TD_READ : TD_UPDATE);
	if ( dd < E_OK ) {
		return;
	}
	(*p_seen)++;
	if ( KT_BOARD ) {
		UB	s0[BLK_SECTOR_SIZE];
		INT	k;

		if ( tk_srea_dev_d(dd, 0, s0, BLK_SECTOR_SIZE, &asz) >= E_OK ) {
			for ( k = 0; DSC_MARK[k] != '\0' && s0[k] == (UB)DSC_MARK[k]; k++ ) ;
			marked = ( DSC_MARK[k] == '\0' );
		}
		if ( marked ) {
			tk_cls_dev(dd, 0);
			dd = tk_opn_dev((UB *)name, TD_UPDATE);
			if ( dd < E_OK ) {
				KT_ASSERT(dd > 0);
				return;
			}
			tm_printf((UB *)"  DISCARD %s: a disk made for the test\n", name);
		}
	}
	if ( tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asz) < E_OK ) {
		tk_cls_dev(dd, 0);
		return;
	}
	nsect = (UD)info.blockcont_d;

	knl_memset(&di, 0, sizeof(di));
	asz = 0;
	er = tk_srea_dev(dd, TDN_DISCARD, &di, sizeof(di), &asz);
	if ( er >= E_OK ) er = E_OK;
	if ( er != E_OK ) {
		tm_printf((UB *)"  DISCARD %s: not taken (%d)\n", name, er);
		KT_ASSERT_ER(er, E_PAR);
		if ( !KT_BOARD || marked ) {
			/* the write is refused too, wherever it asks */
			KT_ASSERT_ER(dsc_write(dd, (D)nsect, 1), E_PAR);
		}
		tk_cls_dev(dd, 0);
		return;
	}
	(*p_can)++;
	tm_printf((UB *)"  DISCARD %s: %ld sectors a request, %u as one\n", name, (D)di.maxblk, di.gran);
	KT_ASSERT_EQ(asz, sizeof(di));
	KT_ASSERT(di.maxblk > 0);
	KT_ASSERT(di.gran >= 1);
	KT_ASSERT((UD)di.gran <= di.maxblk);
	/* a buffer too small for the answer */
	KT_ASSERT(tk_srea_dev(dd, TDN_DISCARD, &di, sizeof(di) - 1, &asz) < E_OK);

	if ( ( KT_BOARD && !marked ) || info.blocksize != BLK_SECTOR_SIZE ) {
		tk_cls_dev(dd, 0);
		return;
	}
	dsc_bounds(dd, nsect);

	run = DSC_RUN;
	if ( di.maxblk < DSC_LONG_MAX && di.maxblk + di.gran + 2 > run ) {
		run = di.maxblk + di.gran + 2;	/* longer than one request: the driver parts it */
	}
	if ( marked ) {
		at = 1;
		len = nsect - 1;
	} else if ( !dsc_gap(dd, nsect, run + 2, &at, &len) ) {
		len = 0;
	}
	if ( len < 3 ) {
		tm_printf((UB *)"  DISCARD %s: no sectors outside the partitions\n", name);
		tk_cls_dev(dd, 0);
		return;
	}
	if ( len >= run + 2 ) {
		len = run;
	} else {
		len -= 2;
	}
	dsc_region(dd, name, at + 1, len, &di, FALSE);
	/* a short run that is not on the unit the device forgets as one */
	if ( len > 4 ) {
		dsc_region(dd, name, at + 2, 3, &di, FALSE);
	}
	tk_cls_dev(dd, 0);
}

/* Each disk there is */
LOCAL void test_disks( void )
{
	UINT	i;
	INT	seen = 0, can = 0;

	for ( i = 0; i < sizeof(dsc_disks) / sizeof(dsc_disks[0]); i++ ) {
		dsc_disk(dsc_disks[i], &seen, &can);
	}
	tm_printf((UB *)"  DISCARD %d disks, %d of them discard\n", seen, can);
	if ( seen == 0 ) KT_SKIP("no disk");
}

/*
 * On a board: the scratch partition, whose last sectors are discarded
 * through the partition (the driver adds its start), what they held put
 * back after
 */
LOCAL void test_scratch( void )
{
#if KT_BOARD
	CONST char	*name = kt_scratch();
	T_DEVDSCINFO	di;
	DiskInfo	info;
	SZ		asz = 0;
	UD		nsect;
	ID		dd;
	ER		er;

	if ( name == NULL ) KT_SKIP(KT_NO_SCRATCH);
	dd = tk_opn_dev((UB *)name, TD_UPDATE);
	KT_ASSERT(dd > 0);
	if ( dd <= 0 ) return;
	KT_ASSERT_ER(tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asz), E_OK);
	nsect = (UD)info.blockcont_d;
	er = tk_srea_dev(dd, TDN_DISCARD, &di, sizeof(di), &asz);
	if ( er < E_OK ) {
		KT_ASSERT_ER(er, E_PAR);
		KT_ASSERT_ER(dsc_write(dd, 0, 1), E_PAR);
		tk_cls_dev(dd, 0);
		KT_SKIP("the disk does not discard");
	}
	dsc_bounds(dd, nsect);
	if ( nsect > DSC_RUN + 8 && info.blocksize == BLK_SECTOR_SIZE ) {
		dsc_region(dd, name, nsect - DSC_RUN - 4, DSC_RUN, &di, TRUE);
	}
	tk_cls_dev(dd, 0);
#else
	KT_SKIP("QEMU virt: the whole disk is used (test_disks)");
#endif
}

EXPORT void ktest_discard( void )
{
	KT_RUN(test_disks);
	KT_RUN(test_scratch);
}
