/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tsfsblk.c
 *	TSFS native volume, block layer (design 11.6).
 *
 *	Layout of a volume:
 *		block 0, 1		superblock A and B, written in turn
 *		2 ..			the journal area
 *		then			allocation groups 0, 1, 2 ...
 *
 *	An allocation group starts with its head, then (for groups 1, 3, 5,
 *	7, 9, 25, 27, 49 ...) a spare copy of the superblock, then its free
 *	map, one bit per block of the group, and then data. The map's own
 *	blocks carry no head; the group head holds a checksum for each of
 *	them. Every block the group itself uses is marked taken in its map
 *	when the volume is made, so the allocator never hands one out.
 *
 *	The superblock is written only when the volume is opened and closed,
 *	when an error is recorded, and when a transaction moves a root; each
 *	write goes to the copy the last one did not, so a write cut short
 *	leaves the other copy as it was.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/crc32c.h>
#include <ts/bytes.h>
#include <ts/tsfsblk.h>
#include <ts/tsfsjrnl.h>
#include <ts/tsfsobj.h>
#include <ts/dt.h>
#include <ts/blk.h>
#include "tsfsfmt.h"
#include "tkernel/tk_ext.h"
#include <ts/dlog.h>
#include <ts/sysnote.h>
#include "tstdlib.h"

/*
 * Map blocks a transaction may change before it becomes real are held
 * in a table that starts with room for this many and grows: a change
 * usually touches one, because the blocks it takes lie together, and
 * one that frees many runs touches as many as the journal's budget lets
 * it put in the transaction.
 */
#define TSFSBLK_HELD_MAP		16

#define AG_MAX_BLOCKS		( 1UL << 18 )	/* a gigabyte of 4KB blocks */
#define AG_MIN_BLOCKS		1024
#define AG_MIN_TAIL		64		/* a last group smaller than this is left out */
#define BITS_PER_MAP		( TSFSBLK_BLOCK_SIZE * 8 )
#define AG_MAX_MAP		( AG_MAX_BLOCKS / BITS_PER_MAP )

#define JRNL_MAX_BLOCKS		( 1UL << 18 )

/* ---------------------------------------------------------------- places in blocks */

/* the superblock */
#define SB_MAGIC	0
#define SB_VERSION	8
#define SB_BSIZE	12
#define SB_GEN		16
#define SB_VOLUUID	24
#define SB_LABEL	40
#define SB_TOTAL	112
#define SB_FREE		120
#define SB_AGBLOCKS	128
#define SB_AGCOUNT	136
#define SB_JSTART	144
#define SB_JBLOCKS	152
#define SB_JSEQ		160
#define SB_OBJROOT	176
#define SB_OBJNODES	184
#define SB_GCROOT	192
#define SB_GCNODES	200
#define SB_ORROOT	208
#define SB_ORNODES	216
#define SB_ROOTUUID	224
#define SB_SYSUUID	240
#define SB_DOMUUID	256
#define SB_COMPAT	272
#define SB_ROCOMPAT	280
#define SB_INCOMPAT	288
#define SB_STATE	296
#define SB_ERRKIND	300
#define SB_ERRFIRST	304
#define SB_ERRLAST	312
#define SB_ERRBLK	320
#define SB_MOUNTS	360
#define SB_MOUNTTIME	368
#define SB_FSCKTIME	376
#define SB_MKFSTIME	384
#define SB_XREFUUID	400
#define SB_GROWTO	416
#define SB_CSUMROOT	424		/* version 6: kept for later features, 0 while each is not set */
#define SB_CSUMNODES	432
#define SB_REFCROOT	440
#define SB_REFCNODES	448
#define SB_BACKROOT	456
#define SB_BACKNODES	464
#define SB_USAGEUUID	472
#define SB_RESVBLKS	488
#define SB_CRC		4092

/* the common head */
#define HD_MAGIC	0
#define HD_BLK		8
#define HD_VOLUUID	16
#define HD_OWNER	32
#define HD_GEN		40
#define HD_CRC		48

/* the group head, after the common head */
#define AG_NO		64
#define AG_FIRST	72
#define AG_LEN		80
#define AG_FREE		88
#define AG_MAPFIRST	96
#define AG_MAPBLOCKS	104
#define AG_SPARE	108
#define AG_MAPCRC	128

/*
 * Features beyond what version 4 is: a volume grown, one being grown,
 * one whose user agreed to its conversion, trees of two levels, and the
 * formats of versions 5 and 6. No read-only feature is known: a volume
 * with any opens read only.
 */
#define KNOWN_COMPAT	( TSFSBLK_COMPAT_GROWN | TSFSBLK_COMPAT_CONVREQ )
#define KNOWN_ROCOMPAT	0ULL
#define KNOWN_INCOMPAT	( TSFSBLK_INCOMPAT_GROWING | TSFSBLK_INCOMPAT_XT2 | TSFSBLK_INCOMPAT_FMT5 \
			| TSFSBLK_INCOMPAT_FMT6 )

#define EXT_API_MAX	767		/* bytes of an extension the API takes: FS_NAME_MAX less its NUL */

/* A map block held back by the open transaction */
typedef struct {
	UB	*buf;
	UD	blk;
	UD	ag;
	UW	k;
} HELD;

typedef struct {
	UD	first;			/* first block of the group */
	UD	len;			/* blocks of the group */
	UD	free;
	UD	map_first;
	UW	map_blocks;
	BOOL	spare;			/* holds a copy of the superblock */
	UW	crc[AG_MAX_MAP];	/* of each map block */
	BOOL	dirty;			/* the head on the medium is behind */
} TSFSAG;

/*
 * The requests an open volume's device has been given: what the
 * performance goals (design 11.12) are counted in. Each volume's entry
 * holds its own, so they go with the entry, which is never given back;
 * dd is the descriptor while the device is open, 0 otherwise. A device
 * no volume has open (one being formatted) is not counted.
 */
typedef struct {
	ID	dd;
	UD	rd, wr, fl;
	UD	run;		/* blocks asked for at once (TDN_IOMAX), 0 for the default */
} DEVIO;

/* A table of the groups a grow replaced, kept until the volume closes */
typedef struct agold {
	struct agold	*next;
	TSFSAG		*ag;
} AGOLD;

typedef struct {
	ID		dd;		/* the block device */
	ID		mtxid;
	T_TSFSBLK_SB	sb;
	TSFSAG		*ag;
	UD		ag_first;	/* first block of group 0 */
	UD		data_end;	/* one past the last block of the last group */
	UB		*cache;		/* one block of a free map */
	UD		cache_blk;	/* which block is in it, ~0 when none */
	UD		cache_ag;
	UW		cache_k;	/* which map block of its group */
	UD		hint;		/* where the next search starts */
	BOOL		cache_dirty;
	BOOL		jrnl_on;	/* a transaction is open on this volume */
	HELD		*held;		/* map blocks waiting for the record, room for held_max */
	INT		held_n, held_max;
	BOOL		sb_dirty;
	BOOL		rdonly;		/* an error was found, or a feature is not known */
	BOOL		nofua;		/* the device answered TDN_FUAWRITE with E_PAR */
	UW		err_kind;	/* an error of this run, kept across a discard */
	UD		err_first, err_last, err_blk;
	ID		bc_mtx;		/* the block cache, below every other lock */
	struct bcent	**bc_hash;
	struct bcent	*bc_head;	/* the most recently used */
	struct bcent	*bc_tail;	/* the least */
	UD		bc_n;
	UD		bc_hits, bc_misses;
	UD		bc_shrunk;	/* blocks given back when the heap asked (bc_shrink) */
	UD		bc_pass;	/* the bc_shrink that last went through it */
	UD		writes;		/* to the device, since ts_cut_blk last asked */
	UD		cut_after;	/* writes still to go before the pretended cut */
	BOOL		cut;		/* a cut is set */
	ID		no;		/* its number, where it sits in the table */
	BOOL		used;
	UB		devnm[L_DEVNM + 4];	/* the device it was opened on */
	UD		ag_n;		/* entries of ag */
	AGOLD		*ag_old;	/* read without the lock (in_group_meta): freed at close */
	struct busy	*busy;		/* runs freed by transactions not in the log yet (bc_mtx) */
	INT		nbusy, maxbusy;
	BOOL		lim_set;	/* ts_blk_lim_test: lim is answered */
	T_TSFSLIM	lim;
	UINT		cnv_fault;	/* ts_blk_convert_fault: where the next conversion stops */
	DEVIO		io;		/* the requests its device has been given */
	UD		trim_at, trim_n;	/* the run being told to the device as unused: not taken meanwhile (mtxid) */
	UB		*untrimmed;	/* a bit a group: a block freed in it since it was last told (mtxid) */
	UD		untrimmed_n;	/* groups the bits are of */
	UD		opened_ms;	/* when it was opened, and when it was last told of whole, 0 never */
	UD		trimmed_ms;
	BOOL		trim_stop;	/* closing: no pass begins, one going stops (tsfsblk_mtxid) */
	BOOL		trimming;	/* a pass is at work on it */
} TSFSBLKVOL;

/* Whether the volume is of version 5 (6 is too), and of 6 */
#define IS_FMT5(v)	( ( (v)->sb.incompat & TSFSBLK_INCOMPAT_FMT5 ) != 0 )
#define IS_FMT6(v)	( ( (v)->sb.incompat & TSFSBLK_INCOMPAT_FMT6 ) != 0 )

/*
 * A volume's entry is made the first time one more volume is opened
 * than there are entries, and is kept, free or in use, from then on: a
 * number looked up without the lock is never memory given back.
 * tsfsblk_nvol is how many have been made.
 */
LOCAL TSFSBLKVOL	*tsfsblk_vol[TSFSBLK_MAX_VOL];
LOCAL INT	tsfsblk_nvol = 0;
LOCAL ID	tsfsblk_mtxid = 0;

#define VOL_ID(v)	( (v)->no )

/* The entry of a volume's number, whether in use or not */
LOCAL TSFSBLKVOL *vol_slot( ID vol )
{
	if ( vol < 1 || vol > TSFSBLK_MAX_VOL ) {
		return NULL;
	}
	return __atomic_load_n(&tsfsblk_vol[vol - 1], __ATOMIC_ACQUIRE);
}

/* ---------------------------------------------------------------- bytes */

LOCAL void cpy16( UB *d, CONST UB *s )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) d[i] = s[i];
}

LOCAL TS_TIME now_time( void )
{
	TS_TIME	t = 0;

	return ( dt_gettime(&t) >= E_OK ) ? t : 0;
}

/* ---------------------------------------------------------------- superblock */

EXPORT SZ ts_label_whole( CONST UB *s, SZ len )
{
	SZ	k = len, need;
	UB	lead;

	while ( k > 0 && ( s[k - 1] & 0xC0 ) == 0x80 ) {
		k--;				/* back over what continues the last letter */
	}
	if ( k == 0 ) {
		return 0;			/* nothing but continuations */
	}
	lead = s[k - 1];
	need = ( lead < 0x80 ) ? 1 : ( ( lead & 0xE0 ) == 0xC0 ) ? 2 : ( ( lead & 0xF0 ) == 0xE0 ) ? 3
	     : ( ( lead & 0xF8 ) == 0xF0 ) ? 4 : 1;
	return ( k - 1 + need > len ) ? k - 1 : len;
}

/*
 * The label's copy the superblock keeps: its first bytes, cut at a whole
 * letter, nought filled. The label itself is the name of the volume's
 * top object (design 7.6); the copy is for a system before and for
 * what reads the superblock alone.
 */
LOCAL void label_put( UB *to, CONST UB *label )
{
	SZ	n = 0;

	knl_memset(to, 0, TSFSBLK_LABEL_MAX);
	if ( label == NULL ) {
		return;
	}
	while ( label[n] != 0 ) n++;
	n = knl_utf8_fit(label, n, TSFSBLK_LABEL_MAX - 1);
	knl_memcpy(to, label, n);
}

LOCAL void sb_pack( CONST T_TSFSBLK_SB *sb, UB *buf )
{
	INT	i;

	knl_memset(buf, 0, TSFSBLK_BLOCK_SIZE);
	for ( i = 0; i < 8; i++ ) buf[SB_MAGIC + i] = sb->magic[i];
	ts_put_le32(buf + SB_VERSION, sb->version);
	ts_put_le32(buf + SB_BSIZE, sb->block_size);
	ts_put_le64(buf + SB_GEN, sb->generation);
	cpy16(buf + SB_VOLUUID, sb->vol_uuid.b);
	for ( i = 0; i < TSFSBLK_LABEL_MAX; i++ ) buf[SB_LABEL + i] = sb->label[i];
	ts_put_le64(buf + SB_TOTAL, sb->total_blocks);
	ts_put_le64(buf + SB_FREE, sb->free_blocks);
	ts_put_le64(buf + SB_AGBLOCKS, sb->ag_blocks);
	ts_put_le64(buf + SB_AGCOUNT, sb->ag_count);
	ts_put_le64(buf + SB_JSTART, sb->journal_start);
	ts_put_le64(buf + SB_JBLOCKS, sb->journal_blocks);
	ts_put_le64(buf + SB_JSEQ, sb->journal_seq);
	ts_put_le64(buf + SB_OBJROOT, sb->objtbl_start);
	ts_put_le64(buf + SB_OBJNODES, sb->objtbl_blocks);
	ts_put_le64(buf + SB_GCROOT, sb->gclist_start);
	ts_put_le64(buf + SB_GCNODES, sb->gclist_blocks);
	ts_put_le64(buf + SB_ORROOT, sb->orphan_start);
	ts_put_le64(buf + SB_ORNODES, sb->orphan_blocks);
	cpy16(buf + SB_ROOTUUID, sb->root_uuid.b);
	cpy16(buf + SB_SYSUUID, sb->sysbox_uuid.b);
	cpy16(buf + SB_DOMUUID, sb->domain_uuid.b);
	ts_put_le64(buf + SB_COMPAT, sb->compat);
	ts_put_le64(buf + SB_ROCOMPAT, sb->ro_compat);
	ts_put_le64(buf + SB_INCOMPAT, sb->incompat);
	ts_put_le32(buf + SB_STATE, sb->state);
	ts_put_le32(buf + SB_ERRKIND, sb->err_kind);
	ts_put_le64(buf + SB_ERRFIRST, sb->err_first);
	ts_put_le64(buf + SB_ERRLAST, sb->err_last);
	ts_put_le64(buf + SB_ERRBLK, sb->err_blk);
	ts_put_le64(buf + SB_MOUNTS, sb->mount_count);
	ts_put_le64(buf + SB_MOUNTTIME, sb->mount_time);
	ts_put_le64(buf + SB_FSCKTIME, sb->fsck_time);
	ts_put_le64(buf + SB_MKFSTIME, sb->mkfs_time);
	cpy16(buf + SB_XREFUUID, sb->xref_uuid.b);
	ts_put_le64(buf + SB_GROWTO, sb->grow_to);
	ts_put_le64(buf + SB_CSUMROOT, sb->csum_root);
	ts_put_le64(buf + SB_CSUMNODES, sb->csum_nodes);
	ts_put_le64(buf + SB_REFCROOT, sb->refc_root);
	ts_put_le64(buf + SB_REFCNODES, sb->refc_nodes);
	ts_put_le64(buf + SB_BACKROOT, sb->back_root);
	ts_put_le64(buf + SB_BACKNODES, sb->back_nodes);
	cpy16(buf + SB_USAGEUUID, sb->usage_uuid.b);
	ts_put_le64(buf + SB_RESVBLKS, sb->resv_blocks);
	ts_put_le32(buf + SB_CRC, ts_crc32c(buf, SB_CRC));
}

LOCAL ER sb_unpack( CONST UB *buf, T_TSFSBLK_SB *sb )
{
	CONST char *m = TSFSBLK_MAGIC;
	INT	i;

	for ( i = 0; i < 8; i++ ) {
		if ( buf[SB_MAGIC + i] != (UB)m[i] ) return E_OBJ;
		sb->magic[i] = buf[SB_MAGIC + i];
	}
	if ( ts_get_le32(buf + SB_CRC) != ts_crc32c(buf, SB_CRC) ) {
		return E_OBJ;			/* this copy is damaged */
	}
	sb->version       = ts_get_le32(buf + SB_VERSION);
	sb->block_size    = ts_get_le32(buf + SB_BSIZE);
	sb->generation    = ts_get_le64(buf + SB_GEN);
	cpy16(sb->vol_uuid.b, buf + SB_VOLUUID);
	for ( i = 0; i < TSFSBLK_LABEL_MAX; i++ ) sb->label[i] = buf[SB_LABEL + i];
	{
		SZ	n, w;

		/* a copy a system before cut in the middle of a letter is read to the last whole one */
		for ( n = 0; n < TSFSBLK_LABEL_MAX - 1 && sb->label[n] != 0; n++ ) ;
		w = ts_label_whole(sb->label, n);
		knl_memset(sb->label + w, 0, (INT)( TSFSBLK_LABEL_MAX - w ));
	}
	sb->total_blocks  = ts_get_le64(buf + SB_TOTAL);
	sb->free_blocks   = ts_get_le64(buf + SB_FREE);
	sb->ag_blocks     = ts_get_le64(buf + SB_AGBLOCKS);
	sb->ag_count      = ts_get_le64(buf + SB_AGCOUNT);
	sb->journal_start = ts_get_le64(buf + SB_JSTART);
	sb->journal_blocks = ts_get_le64(buf + SB_JBLOCKS);
	sb->journal_seq   = ts_get_le64(buf + SB_JSEQ);
	sb->objtbl_start  = ts_get_le64(buf + SB_OBJROOT);
	sb->objtbl_blocks = ts_get_le64(buf + SB_OBJNODES);
	sb->gclist_start  = ts_get_le64(buf + SB_GCROOT);
	sb->gclist_blocks = (UW)ts_get_le64(buf + SB_GCNODES);
	sb->orphan_start  = ts_get_le64(buf + SB_ORROOT);
	sb->orphan_blocks = (UW)ts_get_le64(buf + SB_ORNODES);
	cpy16(sb->root_uuid.b, buf + SB_ROOTUUID);
	cpy16(sb->sysbox_uuid.b, buf + SB_SYSUUID);
	cpy16(sb->domain_uuid.b, buf + SB_DOMUUID);
	cpy16(sb->xref_uuid.b, buf + SB_XREFUUID);
	sb->compat        = ts_get_le64(buf + SB_COMPAT);
	sb->ro_compat     = ts_get_le64(buf + SB_ROCOMPAT);
	sb->incompat      = ts_get_le64(buf + SB_INCOMPAT);
	sb->state         = (UW)ts_get_le32(buf + SB_STATE);
	sb->err_kind      = (UW)ts_get_le32(buf + SB_ERRKIND);
	sb->err_first     = ts_get_le64(buf + SB_ERRFIRST);
	sb->err_last      = ts_get_le64(buf + SB_ERRLAST);
	sb->err_blk       = ts_get_le64(buf + SB_ERRBLK);
	sb->mount_count   = ts_get_le64(buf + SB_MOUNTS);
	sb->mount_time    = ts_get_le64(buf + SB_MOUNTTIME);
	sb->fsck_time     = ts_get_le64(buf + SB_FSCKTIME);
	sb->mkfs_time     = ts_get_le64(buf + SB_MKFSTIME);
	sb->grow_to       = ts_get_le64(buf + SB_GROWTO);
	sb->csum_root     = ts_get_le64(buf + SB_CSUMROOT);
	sb->csum_nodes    = ts_get_le64(buf + SB_CSUMNODES);
	sb->refc_root     = ts_get_le64(buf + SB_REFCROOT);
	sb->refc_nodes    = ts_get_le64(buf + SB_REFCNODES);
	sb->back_root     = ts_get_le64(buf + SB_BACKROOT);
	sb->back_nodes    = ts_get_le64(buf + SB_BACKNODES);
	cpy16(sb->usage_uuid.b, buf + SB_USAGEUUID);
	sb->resv_blocks   = ts_get_le64(buf + SB_RESVBLKS);

	/* version 4 without FMT5 and FMT6, version 5 with FMT5 alone, version 6 with both */
	if ( ( sb->version != TSFSBLK_VERSION && sb->version != TSFSBLK_VERSION5
	    && sb->version != TSFSBLK_VERSION6 )
	  || sb->block_size != TSFSBLK_BLOCK_SIZE ) {
		return E_NOSPT;
	}
	{
		BOOL	f5 = (BOOL)( ( sb->incompat & TSFSBLK_INCOMPAT_FMT5 ) != 0 );
		BOOL	f6 = (BOOL)( ( sb->incompat & TSFSBLK_INCOMPAT_FMT6 ) != 0 );

		if ( ( sb->version == TSFSBLK_VERSION && ( f5 || f6 ) )
		  || ( sb->version == TSFSBLK_VERSION5 && ( !f5 || f6 ) )
		  || ( sb->version == TSFSBLK_VERSION6 && ( !f5 || !f6 ) ) ) {
			return E_OBJ;		/* a copy whose version and features do not agree */
		}
	}
	if ( sb->ag_blocks == 0 || sb->ag_count == 0 || sb->total_blocks < TSFSBLK_MIN_BLOCKS ) {
		return E_OBJ;
	}
	/*
	 * The layout as format and grow make it: the journal behind the two
	 * superblocks, groups of AG_MIN_BLOCKS to AG_MAX_BLOCKS (so that a
	 * group's map fits the AG_MAX_MAP checksums of its head), and every
	 * group starting inside the volume. A superblock otherwise is not
	 * one, whatever its checksum says, and nothing is sized after it.
	 */
	if ( sb->ag_blocks < AG_MIN_BLOCKS || sb->ag_blocks > AG_MAX_BLOCKS
	  || sb->journal_start < 2 || sb->journal_blocks > JRNL_MAX_BLOCKS
	  || sb->journal_start >= sb->total_blocks
	  || sb->journal_blocks >= sb->total_blocks - sb->journal_start ) {
		return E_OBJ;
	}
	if ( sb->ag_count - 1 > ( sb->total_blocks - sb->journal_start - sb->journal_blocks - 1 )
				/ sb->ag_blocks
	  || sb->free_blocks > sb->total_blocks ) {
		return E_OBJ;
	}
	return E_OK;
}

/* ---------------------------------------------------------------- device */


/*
 * The counts of the volume whose device is open as dd, NULL when none.
 * Without the lock: an entry once made is never given back, and its dd
 * is put last when the device is opened and cleared before it is closed.
 */
LOCAL DEVIO *io_of( ID dd )
{
	INT	n, i;

	if ( dd <= 0 ) {
		return NULL;
	}
	n = __atomic_load_n(&tsfsblk_nvol, __ATOMIC_ACQUIRE);
	for ( i = 0; i < n; i++ ) {
		TSFSBLKVOL	*v = __atomic_load_n(&tsfsblk_vol[i], __ATOMIC_ACQUIRE);

		if ( v != NULL && __atomic_load_n(&v->io.dd, __ATOMIC_ACQUIRE) == dd ) {
			return &v->io;
		}
	}
	return NULL;
}

LOCAL void io_open( TSFSBLKVOL *v, ID dd )
{
	UW	max = 0;
	SZ	asize = 0;
	DEVIO	*d = &v->io;

	d->rd = d->wr = d->fl = 0;
	/* what the device takes best at once; a device that does not say keeps the default */
	d->run = ( tk_srea_dev(dd, TDN_IOMAX, &max, sizeof(max), &asize) >= E_OK
		   && asize == (SZ)sizeof(max) ) ? (UD)max / TSFSBLK_BLOCK_SIZE : 0;
	__atomic_store_n(&d->dd, dd, __ATOMIC_RELEASE);
}

LOCAL void io_close( TSFSBLKVOL *v )
{
	__atomic_store_n(&v->io.dd, 0, __ATOMIC_RELEASE);
}

LOCAL ER blks_read( ID dd, UD blk, UD n, void *buf )
{
	DEVIO	*d = io_of(dd);
	SZ	asize;

	if ( d != NULL ) __atomic_add_fetch(&d->rd, 1, __ATOMIC_RELAXED);
	return tk_srea_dev_d(dd, (D)( blk * TSFSBLK_SECT_PER_BLK ), buf,
			   (SZ)( n * TSFSBLK_BLOCK_SIZE ), &asize);
}

LOCAL ER blks_write( ID dd, UD blk, UD n, CONST void *buf )
{
	DEVIO	*d = io_of(dd);
	SZ	asize;

	if ( d != NULL ) __atomic_add_fetch(&d->wr, 1, __ATOMIC_RELAXED);
	return tk_swri_dev_d(dd, (D)( blk * TSFSBLK_SECT_PER_BLK ), buf,
			   (SZ)( n * TSFSBLK_BLOCK_SIZE ), &asize);
}

LOCAL ER blk_read( ID dd, UD blk, void *buf )
{
	return blks_read(dd, blk, 1, buf);
}

LOCAL ER blk_write( ID dd, UD blk, CONST void *buf )
{
	return blks_write(dd, blk, 1, buf);
}

/*
 * The device's cache emptied onto the medium. A device that does not
 * know the request answers E_NOSPT; the volume notes that it cannot be
 * sure of the order of its writes.
 */
LOCAL ER dev_flush( ID dd )
{
	DEVIO	*d = io_of(dd);

	if ( d != NULL ) __atomic_add_fetch(&d->fl, 1, __ATOMIC_RELAXED);
	SZ	asize;
	ER	er;

	er = tk_swri_dev(dd, TDN_FLUSH, NULL, 0, &asize);
	return ( er == E_PAR ) ? E_NOSPT : er;
}

/* ---------------------------------------------------------------- the block cache */

/*
 * Blocks of the volume kept in memory, least recently used given up
 * first. Every write to the device passes through here and puts the
 * same bytes in, so a block in the cache is always the block on the
 * medium. A read that has to go to the device puts a place for the
 * block in first, marked as being read; a write that comes meanwhile
 * marks it stale, and the bytes read are then not kept.
 *
 * The places are areas of the kernel heap, which everything in the
 * kernel shares and which is of a fixed size (CNF_IMALLOC_SIZE). What
 * the caches of every volume hold together is therefore measured
 * against the heap: no more than BC_HEAP_DIV of it, and no new place
 * while less than 1/BC_LOW_DIV of the heap is free -- the least
 * recently used block of the volume's own is taken instead. When the
 * heap has no room for a request even so, the heap asks the caches to
 * give blocks back (bc_shrink, a shrinker of knl_Imalloc), the volumes
 * that hold most first.
 */
#ifndef CNF_TSFS_CACHE
#define CNF_TSFS_CACHE	( 32 * 1024 * 1024 )	/* bytes a volume keeps at most */
#endif
#define BC_MAX		( CNF_TSFS_CACHE / TSFSBLK_BLOCK_SIZE )
#define BC_HEAP_DIV	2		/* the caches together: up to half the heap */
#define BC_LOW_DIV	8		/* no new place while less than an eighth of it is free */
#define BC_LEAST	256		/* blocks a volume keeps whatever the others hold */
#define BC_SHRINK_MIN	64		/* blocks given back at least when the heap asks */

LOCAL UD	bc_all = 0;		/* blocks every volume's cache holds together */
#define BC_BUCKETS	1024
#define BC_VALID	0
#define BC_LOADING	1
#define BC_STALE	2

typedef struct bcent {
	struct bcent	*hnext;		/* in its bucket */
	struct bcent	*prev, *next;	/* in the order of use */
	UD		blk;
	INT		state;
	UB		data[TSFSBLK_BLOCK_SIZE];
} BCENT;

LOCAL TSFSBLKVOL *bc_vol( ID vol )
{
	TSFSBLKVOL	*v;

	v = vol_slot(vol);
	return ( v != NULL && v->used && v->bc_hash != NULL ) ? v : NULL;
}

LOCAL SZ bc_shrink( SZ want );

/*
 * A volume's cache is made and taken away under the lock of the table
 * of volumes, which bc_shrink holds while it goes through them: it
 * never finds a cache half made, nor one being taken away.
 */
LOCAL ER bc_init( TSFSBLKVOL *v )
{
	T_CMTX	cmtx;
	BCENT	**h;
	ID	m;

	(void)knl_Ishrinker_regist(bc_shrink);
	h = (BCENT **)Kmalloc(sizeof(BCENT *) * BC_BUCKETS);
	if ( h == NULL ) {
		return E_NOMEM;
	}
	knl_memset(h, 0, sizeof(BCENT *) * BC_BUCKETS);
	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	m = tk_cre_mtx(&cmtx);
	if ( m <= 0 ) {
		Kfree(h);
		return (ER)m;
	}
	v->bc_head = v->bc_tail = NULL;
	v->bc_n = v->bc_hits = v->bc_misses = 0;
	tk_loc_mtx(tsfsblk_mtxid, TMO_FEVR);
	v->bc_mtx = m;
	__atomic_store_n(&v->bc_hash, h, __ATOMIC_RELEASE);	/* there for the others from now */
	tk_unl_mtx(tsfsblk_mtxid);
	return E_OK;
}

LOCAL void bc_fini( TSFSBLKVOL *v )
{
	BCENT	*e, *n;
	BCENT	**h;

	tk_loc_mtx(tsfsblk_mtxid, TMO_FEVR);
	h = v->bc_hash;
	__atomic_store_n(&v->bc_hash, (BCENT **)NULL, __ATOMIC_RELEASE);
	tk_unl_mtx(tsfsblk_mtxid);
	if ( h == NULL ) {
		return;
	}
	for ( e = v->bc_head; e != NULL; e = n ) {
		n = e->next;
		Kfree(e);
	}
	__atomic_sub_fetch(&bc_all, v->bc_n, __ATOMIC_RELAXED);
	v->bc_n = 0;
	v->bc_head = v->bc_tail = NULL;
	Kfree(h);
	tk_del_mtx(v->bc_mtx);
}

LOCAL BCENT **bc_bucket( TSFSBLKVOL *v, UD blk )
{
	return &v->bc_hash[( blk ^ ( blk >> 10 ) ) % BC_BUCKETS];
}

LOCAL BCENT *bc_find( TSFSBLKVOL *v, UD blk )
{
	BCENT	*e;

	for ( e = *bc_bucket(v, blk); e != NULL && e->blk != blk; e = e->hnext ) ;
	return e;
}

LOCAL void bc_unuse( TSFSBLKVOL *v, BCENT *e )
{
	if ( e->prev != NULL ) e->prev->next = e->next; else v->bc_head = e->next;
	if ( e->next != NULL ) e->next->prev = e->prev; else v->bc_tail = e->prev;
	e->prev = e->next = NULL;
}

LOCAL void bc_use( TSFSBLKVOL *v, BCENT *e )
{
	e->prev = NULL;
	e->next = v->bc_head;
	if ( v->bc_head != NULL ) v->bc_head->prev = e;
	v->bc_head = e;
	if ( v->bc_tail == NULL ) v->bc_tail = e;
}

LOCAL void bc_unhash( TSFSBLKVOL *v, BCENT *e )
{
	BCENT	**pp;

	for ( pp = bc_bucket(v, e->blk); *pp != NULL && *pp != e; pp = &(*pp)->hnext ) ;
	if ( *pp == e ) *pp = e->hnext;
}

LOCAL void bc_remove( TSFSBLKVOL *v, BCENT *e )
{
	bc_unhash(v, e);
	bc_unuse(v, e);
	Kfree(e);
	v->bc_n--;
	__atomic_sub_fetch(&bc_all, 1, __ATOMIC_RELAXED);
}

/*
 * Whether a volume takes the place of its own least recently used block
 * rather than a new one: it holds BC_MAX, or more than BC_LEAST while
 * the caches of every volume together hold their share of the heap or
 * the heap is short.
 */
LOCAL BOOL bc_full( TSFSBLKVOL *v )
{
	SZ	heap = knl_Iheap_bytes();

	if ( v->bc_n >= BC_MAX ) {
		return TRUE;
	}
	if ( v->bc_n < BC_LEAST ) {
		return FALSE;
	}
	return (BOOL)( __atomic_load_n(&bc_all, __ATOMIC_RELAXED) * sizeof(BCENT) >= (UD)( heap / BC_HEAP_DIV )
		       || knl_Ifree_bytes() < heap / BC_LOW_DIV );
}

/* A place for a block: a new one, or the least recently used given up */
LOCAL BCENT *bc_room( TSFSBLKVOL *v, UD blk )
{
	BCENT	*e = NULL;
	BOOL	full = bc_full(v);

	if ( full && v->bc_tail != NULL ) {
		for ( e = v->bc_tail; e != NULL && e->state == BC_LOADING; e = e->prev ) ;
		if ( e == NULL ) {
			return NULL;		/* all of it is being read */
		}
		bc_unhash(v, e);
		bc_unuse(v, e);
	} else {
		e = (BCENT *)Kmalloc(sizeof(BCENT));
		if ( e == NULL ) {
			return NULL;
		}
		v->bc_n++;
		__atomic_add_fetch(&bc_all, 1, __ATOMIC_RELAXED);
	}
	e->blk = blk;
	e->hnext = *bc_bucket(v, blk);
	*bc_bucket(v, blk) = e;
	bc_use(v, e);
	return e;
}

/*
 * The heap has no room for a request of `want` bytes (knl_Imalloc): the
 * least recently used blocks given back, from the volume that holds
 * most, then the next, until about as much as asked for is free, and
 * BC_SHRINK_MIN blocks at least, so that the next requests find room as
 * well. The one asking may hold the lock of the table of volumes or of
 * a cache (bc_room asks under its own), so they are taken without
 * waiting: a cache whose lock is not free is passed over, and nothing
 * is given back when the table's is not. Blocks being read are left.
 * The bytes given back are returned.
 */
LOCAL UD	bc_shrinks = 0;		/* bc_shrink's calls, under the table's lock */

LOCAL SZ bc_shrink( SZ want )
{
	UD	need = ( (UD)want + sizeof(BCENT) - 1 ) / sizeof(BCENT), got = 0, k, me;
	INT	i, n;

	if ( need < BC_SHRINK_MIN ) {
		need = BC_SHRINK_MIN;
	}
	if ( tsfsblk_mtxid <= 0 || tk_loc_mtx(tsfsblk_mtxid, TMO_POL) < E_OK ) {
		return 0;
	}
	n = tsfsblk_nvol;
	me = ++bc_shrinks;
	while ( got < need ) {
		TSFSBLKVOL	*v = NULL, *w;
		BCENT		*e, *p;

		for ( i = 0; i < n; i++ ) {
			w = tsfsblk_vol[i];
			if ( w != NULL && w->bc_pass != me && w->used && w->bc_hash != NULL && w->bc_n > 0
			  && ( v == NULL || w->bc_n > v->bc_n ) ) {
				v = w;
			}
		}
		if ( v == NULL ) {
			break;
		}
		v->bc_pass = me;
		if ( tk_loc_mtx(v->bc_mtx, TMO_POL) < E_OK ) {
			continue;		/* its own holder is the one asking, or another */
		}
		for ( k = 0, e = v->bc_tail; e != NULL && got + k < need; e = p ) {
			p = e->prev;
			if ( e->state != BC_LOADING ) {
				bc_remove(v, e);
				k++;
			}
		}
		got += k;
		v->bc_shrunk += k;
		tk_unl_mtx(v->bc_mtx);
	}
	tk_unl_mtx(tsfsblk_mtxid);
	return (SZ)( got * sizeof(BCENT) );
}

/*
 * A block from the cache. When it is not there, *p_e is the place its
 * bytes go once read (NULL when none could be made, or another is
 * reading it already).
 */
LOCAL BOOL bc_get( TSFSBLKVOL *v, UD blk, void *buf, BCENT **p_e )
{
	BCENT	*e;
	BOOL	hit = FALSE;

	*p_e = NULL;
	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	e = bc_find(v, blk);
	if ( e != NULL && e->state == BC_VALID ) {
		knl_memcpy(buf, e->data, TSFSBLK_BLOCK_SIZE);
		bc_unuse(v, e);
		bc_use(v, e);
		v->bc_hits++;
		hit = TRUE;
	} else {
		v->bc_misses++;
		if ( e == NULL ) {
			e = bc_room(v, blk);
			if ( e != NULL ) {
				e->state = BC_LOADING;
				*p_e = e;
			}
		}
	}
	tk_unl_mtx(v->bc_mtx);
	return hit;
}

/* The bytes read for a place bc_get made, kept unless a write came first */
LOCAL void bc_fill( TSFSBLKVOL *v, BCENT *e, CONST void *buf, BOOL ok )
{
	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	if ( ok && e->state == BC_LOADING ) {
		knl_memcpy(e->data, buf, TSFSBLK_BLOCK_SIZE);
		e->state = BC_VALID;
	} else {
		bc_remove(v, e);
	}
	tk_unl_mtx(v->bc_mtx);
}

/*
 * A block written to the device. `keep`: put it in the cache even when
 * it was not there (the volume's own blocks); else only a copy there is
 * brought up to date (the journal's writes in place). A failed write
 * leaves nothing behind.
 */
LOCAL void bc_write( TSFSBLKVOL *v, UD blk, CONST void *buf, BOOL ok, BOOL keep )
{
	BCENT	*e;

	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	e = bc_find(v, blk);
	if ( e != NULL && e->state == BC_LOADING ) {
		e->state = BC_STALE;
	} else if ( e != NULL && !ok ) {
		bc_remove(v, e);
	} else if ( ok ) {
		if ( e == NULL && keep ) {
			e = bc_room(v, blk);
		} else if ( e != NULL ) {
			bc_unuse(v, e);
			bc_use(v, e);
		}
		if ( e != NULL ) {
			knl_memcpy(e->data, buf, TSFSBLK_BLOCK_SIZE);
			e->state = BC_VALID;
		}
	}
	tk_unl_mtx(v->bc_mtx);
}

LOCAL ER cached_read( ID vol, ID dd, UD blk, void *buf )
{
	TSFSBLKVOL	*v = bc_vol(vol);
	BCENT		*e;
	ER		er;

	if ( v == NULL ) {
		return blk_read(dd, blk, buf);
	}
	if ( bc_get(v, blk, buf, &e) ) {
		return E_OK;
	}
	er = blk_read(dd, blk, buf);
	if ( e != NULL ) {
		bc_fill(v, e, buf, (BOOL)( er >= E_OK ));
	}
	return er;
}

/*
 * A run of the records' blocks read through the cache (ts_read_blks):
 * from it when every block is there, else from the device whole, the
 * blocks then kept as one read alone would be (a write meanwhile leaves
 * them out). A run longer than BC_RUN_MAX -- a program loaded, a large
 * file streamed -- goes past the cache, so that it does not push out
 * what is read again and again.
 */
#define BC_RUN_MAX	128		/* blocks: the read ahead of a record (512KB) */

LOCAL ER bc_run_read( TSFSBLKVOL *v, UD blk, UD n, void *buf )
{
	BCENT	*mine[BC_RUN_MAX], *e;
	UD	i, hit = 0;
	ER	er;

	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	for ( i = 0; i < n; i++ ) {
		mine[i] = NULL;
		e = bc_find(v, blk + i);
		if ( e != NULL && e->state == BC_VALID ) {
			knl_memcpy((UB *)buf + i * TSFSBLK_BLOCK_SIZE, e->data, TSFSBLK_BLOCK_SIZE);
			bc_unuse(v, e);
			bc_use(v, e);
			hit++;
		} else if ( e == NULL ) {
			e = bc_room(v, blk + i);
			if ( e != NULL ) {
				e->state = BC_LOADING;
				mine[i] = e;
			}
		}
	}
	if ( hit == n ) {
		v->bc_hits += n;
		tk_unl_mtx(v->bc_mtx);
		return E_OK;
	}
	v->bc_misses += n - hit;
	tk_unl_mtx(v->bc_mtx);

	er = blks_read(v->dd, blk, n, buf);

	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	for ( i = 0; i < n; i++ ) {
		e = mine[i];
		if ( e == NULL ) continue;
		if ( er >= E_OK && e->state == BC_LOADING ) {
			knl_memcpy(e->data, (UB *)buf + i * TSFSBLK_BLOCK_SIZE, TSFSBLK_BLOCK_SIZE);
			e->state = BC_VALID;
		} else {
			bc_remove(v, e);
		}
	}
	tk_unl_mtx(v->bc_mtx);
	return er;
}

/* ---------------------------------------------------------------- runs not to be taken yet */

/*
 * A run freed by a transaction is not handed out again until that
 * transaction is in the log. Until then the medium still says the run
 * belongs to what used it: data written into it by its next owner would
 * be found there after a cut in the power, under the old owner's name.
 * The runs are kept under the block cache's lock, the innermost one, so
 * that the journal can let them go from inside its own.
 */
typedef struct busy {
	UD	start, count;
	UD	seq;			/* the transaction that freed it */
} BUSY;

LOCAL void busy_add( TSFSBLKVOL *v, UD start, UD count, UD seq )
{
	BUSY	*b;
	INT	n;

	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	if ( v->nbusy >= v->maxbusy ) {
		n = ( v->maxbusy > 0 ) ? v->maxbusy * 2 : 16;
		b = (BUSY *)Krealloc(v->busy, sizeof(BUSY) * (SZ)n);
		if ( b != NULL ) {
			v->busy = b;
			v->maxbusy = n;
		}
	}
	if ( v->nbusy < v->maxbusy ) {
		b = &v->busy[v->nbusy++];
		b->start = start;
		b->count = count;
		b->seq = seq;
	} else if ( v->nbusy > 0 ) {
		/* no memory for one more: the last one grows over this one,
		   which holds back more than it must and nothing it must not */
		b = &v->busy[v->nbusy - 1];
		if ( start < b->start ) {
			b->count += b->start - start;
			b->start = start;
		}
		if ( start + count > b->start + b->count ) {
			b->count = start + count - b->start;
		}
		if ( seq > b->seq ) b->seq = seq;
	}
	tk_unl_mtx(v->bc_mtx);
}

/* Whether `blk` is in a run that may not be taken yet */
LOCAL BOOL busy_has( TSFSBLKVOL *v, UD blk )
{
	INT	i;
	BOOL	in = FALSE;

	if ( __atomic_load_n(&v->nbusy, __ATOMIC_RELAXED) == 0 ) {
		return FALSE;
	}
	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	for ( i = 0; i < v->nbusy && !in; i++ ) {
		in = (BOOL)( blk >= v->busy[i].start && blk < v->busy[i].start + v->busy[i].count );
	}
	tk_unl_mtx(v->bc_mtx);
	return in;
}

/*
 * Whether a free block may not be taken now: freed by a transaction not
 * in the log yet, or in the run being told to the device as unused
 * (ts_trim_vol). Under the volume's lock.
 */
LOCAL BOOL held_back( TSFSBLKVOL *v, UD blk )
{
	if ( v->trim_n > 0 && blk >= v->trim_at && blk < v->trim_at + v->trim_n ) {
		return TRUE;
	}
	return busy_has(v, blk);
}

/* The runs of transactions numbered from `lo` up to below `hi` let go */
LOCAL void busy_drop( TSFSBLKVOL *v, UD lo, UD hi )
{
	INT	i;

	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	for ( i = 0; i < v->nbusy; ) {
		if ( v->busy[i].seq >= lo && v->busy[i].seq < hi ) {
			v->busy[i] = v->busy[--v->nbusy];
		} else {
			i++;
		}
	}
	tk_unl_mtx(v->bc_mtx);
}

/* Every transaction numbered below `dseq` is in the log: what they freed may be taken */
EXPORT void knl_tsfsblk_unbusy( ID vol, UD dseq )
{
	TSFSBLKVOL	*v = bc_vol(vol);

	if ( v != NULL && v->nbusy > 0 ) {
		busy_drop(v, 0, dseq);
	}
}

/*
 * Whether a write goes to the device: after a pretended cut in the
 * power nothing does, and the caller is told it went.
 */
LOCAL BOOL cut_drops( TSFSBLKVOL *v )
{
	if ( v == NULL ) {
		return FALSE;
	}
	v->writes++;
	if ( !v->cut ) {
		return FALSE;
	}
	if ( v->cut_after > 0 ) {
		v->cut_after--;
		return FALSE;
	}
	return TRUE;
}

LOCAL ER cached_write( ID vol, ID dd, UD blk, CONST void *buf, BOOL keep )
{
	TSFSBLKVOL	*v = bc_vol(vol);
	ER		er;

	/* after a pretended cut the medium keeps what it had; the volume
	   goes on seeing what it wrote, as memory would until the power
	   took it */
	er = cut_drops(v) ? E_OK : blk_write(dd, blk, buf);

	if ( v != NULL ) {
		bc_write(v, blk, buf, (BOOL)( er >= E_OK ), keep);
	}
	return er;
}

/*
 * A management block of the volume read or written in its place. A
 * committed transaction may hold a newer copy the journal has not put
 * in place yet; a read takes that one, and a write in place tells the
 * journal first, so that the copy it holds does not come down on top
 * later.
 */
LOCAL ER meta_read( ID vol, ID dd, UD blk, void *buf )
{
	if ( vol > 0 && knl_jrnl_peek(vol, blk, buf) ) {
		return E_OK;
	}
	return cached_read(vol, dd, blk, buf);
}

LOCAL ER meta_write( ID vol, ID dd, UD blk, CONST void *buf )
{
	if ( vol > 0 ) {
		knl_jrnl_forget_blk(vol, blk);
	}
	return cached_write(vol, dd, blk, buf, TRUE);
}

/* ---------------------------------------------------------------- geometry */

/* Whether a group keeps a spare superblock: 1 and the powers of 3, 5, 7 */
LOCAL BOOL ag_is_spare( UD n )
{
	UD	b, p;

	if ( n == 1 ) {
		return TRUE;
	}
	for ( b = 3; b <= 7; b += 2 ) {
		for ( p = b; p <= n; p *= b ) {
			if ( p == n ) return TRUE;
		}
	}
	return FALSE;
}

/*
 * Where the journal and the groups go on a volume of `nblk` blocks.
 * The journal is a 256th of the volume, no less than one transaction's
 * room and no more than a gigabyte. A group is the largest power of two
 * up to a gigabyte that still makes four of them, and no smaller than
 * AG_MIN_BLOCKS.
 */
LOCAL ER layout( UD nblk, UD jwant, UD *p_jblocks, UD *p_ag_blocks, UD *p_ag_count )
{
	UD	j = nblk / 256, first, data, agb, n, tail;

	if ( j < TSFSJ_AREA_BLOCKS ) j = TSFSJ_AREA_BLOCKS;
	if ( j > JRNL_MAX_BLOCKS ) j = JRNL_MAX_BLOCKS;
	if ( jwant != 0 ) {
		if ( jwant < TSFSJ_AREA_BLOCKS || jwant > JRNL_MAX_BLOCKS ) {
			return E_PAR;
		}
		j = jwant;			/* asked for (ts_format_blk_opt) */
	}
	first = 2 + j;
	if ( nblk < TSFSBLK_MIN_BLOCKS || first + AG_MIN_TAIL >= nblk ) {
		return E_PAR;
	}
	data = nblk - first;
	for ( agb = AG_MAX_BLOCKS; agb > AG_MIN_BLOCKS && data / agb < 4; agb >>= 1 ) ;
	n = data / agb;
	tail = data % agb;
	if ( tail >= AG_MIN_TAIL ) n++;
	*p_jblocks = j;
	*p_ag_blocks = agb;
	*p_ag_count = n;
	return E_OK;
}

/* The shape of group `n` */
LOCAL void ag_shape( UD ag_first, UD agb, UD total, UD n, TSFSAG *a )
{
	UD	end;

	a->first = ag_first + n * agb;
	end = a->first + agb;
	if ( end > total ) end = total;
	a->len = end - a->first;
	a->spare = ag_is_spare(n);
	a->map_first = a->first + 1 + ( a->spare ? 1 : 0 );
	a->map_blocks = (UW)( ( a->len + BITS_PER_MAP - 1 ) / BITS_PER_MAP );
}

/* Blocks at the front of a group that the group uses itself */
LOCAL UD ag_meta( CONST TSFSAG *a )
{
	return ( a->map_first - a->first ) + a->map_blocks;
}

/* ---------------------------------------------------------------- the common head */

LOCAL void hd_seal( CONST TS_UUID *vol_uuid, UD gen, UB *buf, CONST char *magic, UD blk,
		    UD owner )
{
	INT	i;

	for ( i = 0; i < 4; i++ ) buf[HD_MAGIC + i] = (UB)magic[i];
	ts_put_le32(buf + HD_MAGIC + 4, 0);
	ts_put_le64(buf + HD_BLK, blk);
	cpy16(buf + HD_VOLUUID, vol_uuid->b);
	ts_put_le64(buf + HD_OWNER, owner);
	ts_put_le64(buf + HD_GEN, gen);
	ts_put_le32(buf + HD_CRC, 0);
	for ( i = HD_CRC + 4; i < TSFSBLK_HDR_SIZE; i++ ) buf[i] = 0;
	ts_put_le32(buf + HD_CRC, ts_crc32c(buf, TSFSBLK_BLOCK_SIZE));
}

LOCAL BOOL hd_good( CONST TS_UUID *vol_uuid, CONST UB *buf, CONST char *magic, UD blk )
{
	UB	*tmp;
	UW	crc;
	INT	i;
	BOOL	ok = TRUE;

	for ( i = 0; i < 4; i++ ) {
		if ( buf[HD_MAGIC + i] != (UB)magic[i] ) return FALSE;
	}
	if ( ts_get_le64(buf + HD_BLK) != blk ) return FALSE;		/* written somewhere else */
	for ( i = 0; i < 16; i++ ) {
		if ( buf[HD_VOLUUID + i] != vol_uuid->b[i] ) return FALSE;	/* another volume's */
	}
	tmp = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( tmp == NULL ) {
		return FALSE;
	}
	knl_memcpy(tmp, buf, TSFSBLK_BLOCK_SIZE);
	crc = ts_get_le32(tmp + HD_CRC);
	ts_put_le32(tmp + HD_CRC, 0);
	if ( ts_crc32c(tmp, TSFSBLK_BLOCK_SIZE) != crc ) ok = FALSE;
	Kfree(tmp);
	return ok;
}

/* ---------------------------------------------------------------- group heads */

LOCAL void ag_pack_as( CONST TS_UUID *vol_uuid, UD gen, UD n, CONST TSFSAG *a, UB *buf )
{
	INT	k;

	knl_memset(buf, 0, TSFSBLK_BLOCK_SIZE);
	ts_put_le64(buf + AG_NO, n);
	ts_put_le64(buf + AG_FIRST, a->first);
	ts_put_le64(buf + AG_LEN, a->len);
	ts_put_le64(buf + AG_FREE, a->free);
	ts_put_le64(buf + AG_MAPFIRST, a->map_first);
	ts_put_le32(buf + AG_MAPBLOCKS, a->map_blocks);
	ts_put_le32(buf + AG_SPARE, a->spare ? 1 : 0);
	for ( k = 0; k < (INT)a->map_blocks; k++ ) {
		ts_put_le32(buf + AG_MAPCRC + 4 * k, a->crc[k]);
	}
	hd_seal(vol_uuid, gen, buf, TSFSBLK_MAGIC_AGH, a->first, n);
}

LOCAL void ag_pack( CONST TSFSBLKVOL *v, UD n, UB *buf )
{
	ag_pack_as(&v->sb.vol_uuid, v->sb.journal_seq, n, &v->ag[n], buf);
}

LOCAL ER ag_unpack( TSFSBLKVOL *v, UD n, CONST UB *buf )
{
	TSFSAG	*a = &v->ag[n];
	TSFSAG	want;
	INT	k;

	ag_shape(v->ag_first, v->sb.ag_blocks, v->data_end, n, &want);
	if ( !hd_good(&v->sb.vol_uuid, buf, TSFSBLK_MAGIC_AGH, want.first)
	  || ts_get_le64(buf + AG_NO) != n || ts_get_le64(buf + AG_FIRST) != want.first
	  || ts_get_le64(buf + AG_LEN) != want.len || ts_get_le64(buf + AG_MAPFIRST) != want.map_first
	  || ts_get_le32(buf + AG_MAPBLOCKS) != want.map_blocks || ts_get_le64(buf + AG_FREE) > want.len ) {
		return E_OBJ;
	}
	*a = want;
	a->free = ts_get_le64(buf + AG_FREE);
	for ( k = 0; k < (INT)a->map_blocks; k++ ) {
		a->crc[k] = ts_get_le32(buf + AG_MAPCRC + 4 * k);
	}
	a->dirty = FALSE;
	return E_OK;
}

/* ---------------------------------------------------------------- errors */

/*
 * The person told of what became of a volume. The text is given from
 * "のボリューム..." on, with the device's name in brackets put before it.
 * The notice opens nothing: the device's object is the device manager's,
 * and asking for it here, under the volume's lock, could wait on this
 * same volume (the device box is kept on the system volume).
 */
LOCAL void vol_note( CONST UB *devnm, INT level, CONST char *key, CONST char *title, CONST char *text )
{
	char	buf[512];

	if ( knl_strlen((CONST char *)devnm) + knl_strlen(text) + 8 > (SZ)sizeof(buf) ) {
		knl_sys_note(level, key, NULL, NULL, title, text);
		return;
	}
	knl_strcpy(buf, "「");
	knl_strcat(buf, (CONST char *)devnm);
	knl_strcat(buf, "」");
	knl_strcat(buf, text);
	knl_sys_note(level, key, NULL, NULL, title, buf);
}

/*
 * Something on the medium is not as it should be. The volume stops
 * writing, so that the damage does not spread, and the superblock says
 * so; it opens read only until it has been checked. With a transaction
 * open the note waits: the transaction will not be made real, and the
 * superblock read back after throwing it away gets the note again.
 */
LOCAL void note_error( TSFSBLKVOL *v, UD blk, UW kind )
{
	TS_TIME	t = now_time();

	if ( v->err_kind == 0 ) {
		/* the first of the volume's errors, with where it was found (KERNEL.TXT) */
		tm_printf((UB *)"tsfs: %s: ERROR kind %d at block %ld (found from %p): the volume stops writing\n",
			  v->devnm, (INT)kind, (D)blk, __builtin_return_address(0));
		vol_note(v->devnm, SN_ERROR, "fs.damaged", "ボリュームへの書き込みを止めました",
			 ( kind == TSFSBLK_ERR_IO )
			 ? "のボリュームで、ディスクへの書き込みに失敗しました。\n"
			   "これ以上壊れないように、書き込みを止めて読み取り専用にしました。\n"
			   "ディスク修復でボリュームを検査してください。"
			 : "のボリュームで、内容の誤りが見つかりました。\n"
			   "これ以上壊れないように、書き込みを止めて読み取り専用にしました。\n"
			   "ディスク修復でボリュームを検査してください。");
	}
	v->rdonly = TRUE;
	v->err_kind = kind;
	v->err_blk = blk;
	if ( v->err_first == 0 ) v->err_first = (UD)t;
	v->err_last = (UD)t;
	v->sb_dirty = TRUE;
}

LOCAL void err_merge( TSFSBLKVOL *v )
{
	if ( v->err_kind == 0 ) {
		return;
	}
	v->sb.state |= TSFSBLK_ST_ERROR;
	v->sb.err_kind = v->err_kind;
	v->sb.err_blk = v->err_blk;
	if ( v->sb.err_first == 0 ) v->sb.err_first = v->err_first;
	v->sb.err_last = v->err_last;
}

/* The superblock, to the copy the last write did not touch */
LOCAL ER sb_write( TSFSBLKVOL *v )
{
	UB	*buf;
	ER	er;

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	err_merge(v);
	v->sb.generation++;
	sb_pack(&v->sb, buf);
	er = meta_write(VOL_ID(v), v->dd, v->sb.generation & 1, buf);
	Kfree(buf);
	if ( er < E_OK ) {
		return E_IO;
	}
	if ( dev_flush(v->dd) == E_NOSPT && ( v->sb.state & TSFSBLK_ST_NOFLUSH ) == 0 ) {
		v->sb.state |= TSFSBLK_ST_NOFLUSH;	/* written next time */
		return E_OK;
	}
	v->sb_dirty = FALSE;

	return E_OK;
}

/* The superblock as memory holds it, into every group's spare copy; then the device's cache emptied */
LOCAL ER sb_spares( TSFSBLKVOL *v )
{
	UB	*buf;
	UD	n;
	ER	er = E_OK;

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	err_merge(v);
	sb_pack(&v->sb, buf);
	for ( n = 1; n < v->sb.ag_count && er >= E_OK; n++ ) {
		if ( v->ag[n].spare && meta_write(VOL_ID(v), v->dd, v->ag[n].first + 1, buf) < E_OK ) {
			note_error(v, v->ag[n].first + 1, TSFSBLK_ERR_IO);
			er = E_IO;
		}
	}
	Kfree(buf);
	if ( er >= E_OK ) {
		(void)dev_flush(v->dd);
	}
	return er;
}

/*
 * Whether a spare of the superblock is of another version than the
 * superblock: a conversion the power cut short after its superblock and
 * before its spares. From version 4 the log's head says it as well
 * (knl_jrnl_conv_left); from version 5 only the spares do.
 */
LOCAL BOOL spares_behind( TSFSBLKVOL *v )
{
	T_TSFSBLK_SB	s;
	UB		*buf;
	UD		n;
	BOOL		behind = FALSE;

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) {
		return FALSE;
	}
	for ( n = 1; n < v->sb.ag_count && !behind; n++ ) {
		if ( v->ag[n].spare && blk_read(v->dd, v->ag[n].first + 1, buf) >= E_OK
		  && sb_unpack(buf, &s) >= E_OK && ts_uuid_cmp(&s.vol_uuid, &v->sb.vol_uuid) == 0
		  && s.version != v->sb.version ) {
			behind = TRUE;
		}
	}
	Kfree(buf);
	return behind;
}

/* ---------------------------------------------------------------- format */

EXPORT ER ts_format_blk( CONST char *devnm, CONST char *label )
{
	return ts_format_blk_opt(devnm, label, NULL);
}

EXPORT ER ts_format_blk_opt( CONST char *devnm, CONST char *label, CONST T_TSFSFMT *opt )
{
	T_TSFSBLK_SB	sb;
	TSFSAG		a;
	DiskInfo	info;
	UB		*buf, *sbbuf;
	UD		nblk, jblocks, agb, agn, n, k, bit, meta;
	UINT		ver = ( opt != NULL && opt->version != 0 ) ? opt->version : TSFSBLK_VERSION_CUR;
	SZ		asize;
	ID		dd;
	ER		er = E_OK;
	INT		i;

	if ( devnm == NULL || ( ver != TSFSBLK_VERSION && ver != TSFSBLK_VERSION5 && ver != TSFSBLK_VERSION6 ) ) {
		return E_PAR;
	}
	dd = tk_opn_dev((UB *)devnm, TD_UPDATE);
	if ( dd < E_OK ) {
		return E_NOEXS;
	}
	er = tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asize);
	if ( er < E_OK ) {
		tk_cls_dev(dd, 0);
		return E_IO;
	}
	nblk = (UD)info.blockcont_d / TSFSBLK_SECT_PER_BLK;
	if ( layout(nblk, ( opt != NULL ) ? opt->jblocks : 0, &jblocks, &agb, &agn) < E_OK ) {
		tk_cls_dev(dd, 0);
		return E_PAR;			/* too small to be a volume */
	}

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	sbbuf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL || sbbuf == NULL ) {
		er = E_NOMEM;
		goto exit;
	}

	knl_memset(&sb, 0, sizeof(sb));
	for ( i = 0; i < 8; i++ ) sb.magic[i] = (UB)TSFSBLK_MAGIC[i];
	sb.version        = (UW)ver;
	if ( ver == TSFSBLK_VERSION5 ) {
		sb.incompat = TSFSBLK_INCOMPAT_FMT5;
	} else if ( ver == TSFSBLK_VERSION6 ) {
		sb.incompat = TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6;
	}
	sb.block_size     = TSFSBLK_BLOCK_SIZE;
	sb.total_blocks   = nblk;
	sb.ag_blocks      = agb;
	sb.ag_count       = agn;
	sb.journal_start  = 2;
	sb.journal_blocks = jblocks;
	/* A ring left on these blocks by a volume made before must not be
	   taken for this one's: its numbers start somewhere else. */
	{
		UW	r = 0;

		(void)ts_get_random(&r, sizeof(r));
		sb.journal_seq = ( (UD)r << 8 ) + 1;
	}
	sb.state          = TSFSBLK_ST_CLEAN;
	sb.mkfs_time      = (UD)now_time();
	ts_gen_uuid(&sb.vol_uuid);		/* an unset clock only costs the UUID */
	label_put(sb.label, (CONST UB *)label);

	/* the journal holds no record */
	knl_memset(buf, 0, TSFSBLK_BLOCK_SIZE);
	if ( blk_write(dd, sb.journal_start, buf) < E_OK ) { er = E_IO; goto exit; }

	/* each group: its map, then its head; the spare superblock last */
	sb.free_blocks = 0;
	for ( n = 0; n < agn; n++ ) {
		ag_shape(2 + jblocks, agb, 2 + jblocks + agn * agb < nblk ? 2 + jblocks + agn * agb : nblk,
			 n, &a);
		meta = ag_meta(&a);
		for ( k = 0; k < a.map_blocks; k++ ) {
			knl_memset(buf, 0, TSFSBLK_BLOCK_SIZE);
			for ( bit = 0; bit < BITS_PER_MAP; bit++ ) {
				UD	off = k * BITS_PER_MAP + bit;

				if ( off < meta || off >= a.len ) {
					buf[bit / 8] |= (UB)( 1 << ( bit % 8 ) );
				}
			}
			a.crc[k] = ts_crc32c(buf, TSFSBLK_BLOCK_SIZE);
			if ( blk_write(dd, a.map_first + k, buf) < E_OK ) { er = E_IO; goto exit; }
		}
		a.free = a.len - meta;
		sb.free_blocks += a.free;

		ag_pack_as(&sb.vol_uuid, sb.journal_seq, n, &a, buf);
		if ( blk_write(dd, a.first, buf) < E_OK ) { er = E_IO; goto exit; }
	}

	/* both copies, the higher generation in A; spares as A */
	sb.generation = 1;
	sb_pack(&sb, sbbuf);
	if ( blk_write(dd, 1, sbbuf) < E_OK ) { er = E_IO; goto exit; }
	sb.generation = 2;
	sb_pack(&sb, sbbuf);
	if ( blk_write(dd, 0, sbbuf) < E_OK ) { er = E_IO; goto exit; }
	for ( n = 1; n < agn; n++ ) {
		if ( ag_is_spare(n) ) {
			if ( blk_write(dd, 2 + jblocks + n * agb + 1, sbbuf) < E_OK ) {
				er = E_IO;
				goto exit;
			}
		}
	}
	(void)dev_flush(dd);

    exit:
	if ( buf != NULL ) Kfree(buf);
	if ( sbbuf != NULL ) Kfree(sbbuf);
	tk_cls_dev(dd, 0);

	return er;
}

/* ---------------------------------------------------------------- volume */

LOCAL void trim_open( TSFSBLKVOL *v );
LOCAL void trim_close( TSFSBLKVOL *v );

LOCAL TSFSBLKVOL *vol_of( ID vol )
{
	TSFSBLKVOL	*v = vol_slot(vol);

	return ( v != NULL && v->used ) ? v : NULL;
}

/* The valid superblock of the higher generation */
LOCAL ER sb_load( ID vol, ID dd, T_TSFSBLK_SB *sb, UB *buf )
{
	T_TSFSBLK_SB	s[2];
	ER		er[2];
	INT		i;

	for ( i = 0; i < 2; i++ ) {
		er[i] = ( meta_read(vol, dd, (UD)i, buf) >= E_OK ) ? sb_unpack(buf, &s[i]) : E_IO;
	}
	if ( er[0] < E_OK && er[1] < E_OK ) {
		return ( er[0] == E_NOSPT || er[1] == E_NOSPT ) ? E_NOSPT : E_OBJ;
	}
	if ( er[1] < E_OK || ( er[0] >= E_OK && s[0].generation >= s[1].generation ) ) {
		*sb = s[0];
	} else {
		*sb = s[1];
	}
	return E_OK;
}

/* The heads of the groups, into the table */
LOCAL ER ag_load( TSFSBLKVOL *v, UD n, UB *buf )
{
	TSFSAG	a;

	ag_shape(v->ag_first, v->sb.ag_blocks, v->data_end, n, &a);
	if ( meta_read(VOL_ID(v), v->dd, a.first, buf) < E_OK ) {
		return E_IO;
	}
	return ag_unpack(v, n, buf);
}

/*
 * A new table of the groups in place of the one there was. The old one
 * may still be read by a reader that took the pointer without the lock
 * (in_group_meta), so it is kept until the volume closes, however many
 * grows there are. With no memory to note it the old one is kept for
 * good rather than freed under a reader.
 */
LOCAL void ag_retire( TSFSBLKVOL *v, TSFSAG *a, UD n )
{
	AGOLD	*o;

	if ( v->ag != NULL ) {
		o = (AGOLD *)Kmalloc(sizeof(AGOLD));
		if ( o != NULL ) {
			o->ag = v->ag;
			o->next = v->ag_old;
			v->ag_old = o;
		}
	}
	__atomic_store_n(&v->ag, a, __ATOMIC_RELEASE);
	v->ag_n = n;
}

/* The tables a grow replaced, given back when the volume closes */
LOCAL void ag_old_free( TSFSBLKVOL *v )
{
	AGOLD	*o;

	while ( v->ag_old != NULL ) {
		o = v->ag_old;
		v->ag_old = o->next;
		Kfree(o->ag);
		Kfree(o);
	}
}

/*
 * Read what the volume is: the superblock, then every group head.
 * A group head that fails its check is an error on the volume.
 */
LOCAL ER vol_load( TSFSBLKVOL *v )
{
	UB	*buf;
	UD	n, sum = 0;
	ER	er;

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	er = sb_load(VOL_ID(v), v->dd, &v->sb, buf);
	if ( er < E_OK ) {
		Kfree(buf);
		return er;
	}
	{
		DiskInfo	info;
		SZ		asize;

		/* a volume larger than its device is not opened: its blocks past the end are not there */
		if ( tk_srea_dev(v->dd, TDN_DISKINFO, &info, sizeof(info), &asize) >= E_OK
		  && v->sb.total_blocks > (UD)info.blockcont_d / TSFSBLK_SECT_PER_BLK ) {
			DLOG(FS, (UB *)"tsfs: %s: the volume says %ld blocks, the device has %ld: not opened\n",
				  v->devnm, (D)v->sb.total_blocks,
				  (D)( (UD)info.blockcont_d / TSFSBLK_SECT_PER_BLK ));
			vol_note(v->devnm, SN_ERROR, "fs.open", "ボリュームを開けませんでした",
				 "のボリュームは、ディスクの大きさより大きいため開けません。\n"
				 "ディスクの区画が変えられた恐れがあります。\n"
				 "ディスク修復でボリュームを検査してください。");
			Kfree(buf);
			return E_OBJ;
		}
	}
	v->ag_first = v->sb.journal_start + v->sb.journal_blocks;
	v->data_end = v->ag_first + v->sb.ag_count * v->sb.ag_blocks;
	if ( v->data_end > v->sb.total_blocks ) v->data_end = v->sb.total_blocks;
	if ( v->ag == NULL || v->ag_n < v->sb.ag_count ) {
		TSFSAG	*a;

		/* the size of the table is the medium's count: not let wrap round */
		if ( v->sb.ag_count > (UD)0x7FFFFFFF / sizeof(TSFSAG) ) {
			Kfree(buf);
			return E_OBJ;
		}
		a = (TSFSAG *)Kmalloc((SZ)( sizeof(TSFSAG) * v->sb.ag_count ));
		if ( a == NULL ) {
			Kfree(buf);
			return E_NOMEM;
		}
		ag_retire(v, a, v->sb.ag_count);
	}
	for ( n = 0; n < v->sb.ag_count; n++ ) {
		BOOL	growing = (BOOL)( ( v->sb.incompat & TSFSBLK_INCOMPAT_GROWING ) != 0
					  && n == v->sb.ag_count - 1 );

		/* a grow cut short may have written the last group's head and
		   map anew already: it is made again when the grow is finished */
		if ( growing || ag_load(v, n, buf) < E_OK ) {
			TSFSAG	a;

			ag_shape(v->ag_first, v->sb.ag_blocks, v->data_end, n, &a);
			if ( !growing ) note_error(v, a.first, TSFSBLK_ERR_CSUM);
			v->ag[n] = a;
			v->ag[n].free = 0;		/* nothing is taken from it */
			continue;
		}
		sum += v->ag[n].free;
	}
	v->sb.free_blocks = sum;
	Kfree(buf);
	return E_OK;
}

/* Which group a block is in, or -1 outside every group */
LOCAL INT ag_of( CONST TSFSBLKVOL *v, UD blk )
{
	UD	n;

	if ( blk < v->ag_first || blk >= v->data_end ) {
		return -1;
	}
	n = ( blk - v->ag_first ) / v->sb.ag_blocks;
	return ( n < v->sb.ag_count ) ? (INT)n : -1;
}

/* ---------------------------------------------------------------- the map cache */

/* A map block held back by the open transaction, or -1 */
LOCAL INT held_of( CONST TSFSBLKVOL *v, UD mapblk )
{
	INT	i;

	for ( i = 0; i < v->held_n; i++ ) {
		if ( v->held[i].blk == mapblk ) return i;
	}
	return -1;
}

/* The held map blocks given back, when the volume closes */
LOCAL void held_free( TSFSBLKVOL *v )
{
	INT	i;

	for ( i = 0; i < v->held_max; i++ ) {
		if ( v->held[i].buf != NULL ) Kfree(v->held[i].buf);
	}
	if ( v->held != NULL ) Kfree(v->held);
	v->held = NULL;
	v->held_n = v->held_max = 0;
}

/* One more entry of the held map blocks, with its buffer: -1 when there is no memory */
LOCAL INT held_add( TSFSBLKVOL *v )
{
	HELD	*n;
	INT	m, i = v->held_n;

	if ( i >= v->held_max ) {
		m = ( v->held_max == 0 ) ? TSFSBLK_HELD_MAP : v->held_max * 2;
		n = (HELD *)Kcalloc((SZ)m, sizeof(HELD));
		if ( n == NULL ) {
			return -1;
		}
		if ( v->held != NULL ) {
			knl_memcpy(n, v->held, sizeof(HELD) * (SZ)v->held_max);
			Kfree(v->held);
		}
		v->held = n;
		v->held_max = m;
	}
	if ( v->held[i].buf == NULL ) {
		v->held[i].buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
		if ( v->held[i].buf == NULL ) {
			return -1;
		}
	}
	v->held_n = i + 1;
	return i;
}

/*
 * Put the map block in the cache where it belongs. Its checksum goes
 * into its group head, which now has to be written too. While a
 * transaction is open it goes nowhere yet: it is held in memory until
 * the record that makes the transaction real is written, so that a
 * machine whose power goes first comes back with the map it had.
 * Holding it costs a buffer; with no memory for one the change is
 * refused (E_NOMEM) rather than let one out ahead of its record.
 */
LOCAL ER map_evict( TSFSBLKVOL *v )
{
	TSFSAG	*a;
	INT	i;

	if ( !v->cache_dirty || v->cache_blk == ~(UD)0 ) {
		return E_OK;
	}
	a = &v->ag[v->cache_ag];
	a->crc[v->cache_k] = ts_crc32c(v->cache, TSFSBLK_BLOCK_SIZE);
	a->dirty = TRUE;
	if ( v->jrnl_on ) {
		i = held_of(v, v->cache_blk);
		if ( i < 0 ) {
			i = held_add(v);
			if ( i < 0 ) return E_NOMEM;
		}
		knl_memcpy(v->held[i].buf, v->cache, TSFSBLK_BLOCK_SIZE);
		v->held[i].blk = v->cache_blk;
		v->held[i].ag = v->cache_ag;
		v->held[i].k = v->cache_k;
		v->cache_dirty = FALSE;
		return E_OK;
	}
	if ( meta_write(VOL_ID(v), v->dd, v->cache_blk, v->cache) < E_OK ) {
		note_error(v, v->cache_blk, TSFSBLK_ERR_IO);
		return E_IO;
	}
	v->cache_dirty = FALSE;

	/* the head right behind it, so the two never disagree for long */
	{
		UB	*buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);

		if ( buf == NULL ) {
			return E_NOMEM;
		}
		ag_pack(v, v->cache_ag, buf);
		if ( meta_write(VOL_ID(v), v->dd, a->first, buf) < E_OK ) {
			Kfree(buf);
			note_error(v, a->first, TSFSBLK_ERR_IO);
			return E_IO;
		}
		Kfree(buf);
		a->dirty = FALSE;
	}

	return E_OK;
}

/*
 * The map block `k` of group `n` in the cache. One held back by the
 * open transaction is taken from there, since the medium does not have
 * it yet; one read from the medium has to match the checksum its group
 * head keeps.
 */
LOCAL ER cache_load( TSFSBLKVOL *v, UD n, UW k )
{
	UD	mapblk = v->ag[n].map_first + k;
	INT	i;
	ER	er;

	if ( v->cache_blk == mapblk ) {
		return E_OK;
	}
	er = map_evict(v);
	if ( er < E_OK ) {
		return er;
	}
	i = held_of(v, mapblk);
	if ( i >= 0 ) {
		knl_memcpy(v->cache, v->held[i].buf, TSFSBLK_BLOCK_SIZE);
	} else {
		if ( meta_read(VOL_ID(v), v->dd, mapblk, v->cache) < E_OK ) {
			v->cache_blk = ~(UD)0;
			return E_IO;
		}
		if ( ts_crc32c(v->cache, TSFSBLK_BLOCK_SIZE) != v->ag[n].crc[k] ) {
			v->cache_blk = ~(UD)0;
			note_error(v, mapblk, TSFSBLK_ERR_CSUM);
			return E_IO;
		}
	}
	v->cache_blk = mapblk;
	v->cache_ag = n;
	v->cache_k = k;

	return E_OK;
}

/*
 * Everything owed to the medium, with no transaction open: the map
 * block, then the group heads whose checksums it moved, then the
 * superblock.
 */
LOCAL ER cache_flush( TSFSBLKVOL *v )
{
	UB	*buf;
	UD	n;
	ER	er;

	er = map_evict(v);
	if ( er < E_OK ) {
		return er;
	}
	if ( v->jrnl_on ) {
		return E_OK;
	}
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) return E_NOMEM;
	for ( n = 0; n < v->sb.ag_count && er >= E_OK; n++ ) {
		if ( !v->ag[n].dirty ) continue;
		ag_pack(v, n, buf);
		if ( meta_write(VOL_ID(v), v->dd, v->ag[n].first, buf) < E_OK ) {
			note_error(v, v->ag[n].first, TSFSBLK_ERR_IO);
			er = E_IO;
		} else {
			v->ag[n].dirty = FALSE;
		}
	}
	Kfree(buf);
	if ( er >= E_OK && v->sb_dirty ) {
		er = sb_write(v);
	}

	return er;
}

/* ---------------------------------------------------------------- growing */

/*
 * A volume grows in place (ts_grow_vol_blk). The journal and the size
 * of a group stay as they were made: the last group is made whole, or
 * as long as the new end allows, and groups are added after it. In
 * order:
 *
 *	1. the superblock, with GROWING and where it is going (grow_to);
 *	2. each group added: its map, then its head, all past the old end;
 *	3. the last group: its map made longer, then its head;
 *	4. every spare superblock, with the new size;
 *	5. the superblock with the new size and GROWN, without GROWING,
 *	   and again to the other copy.
 *
 * Until 5 reaches the medium the superblock read at opening is the one
 * of 1, and the opening does 2 to 5 again from what the medium holds
 * (grow_finish). The last group's map then comes from its blocks as
 * they are, without their checksums: whether a block is the one from
 * before or the one written, the bits of the blocks the group had are
 * the same in both, but for the map blocks the group grows into, which
 * were free before and are taken after.
 *
 * A write of 2 the device refuses gives the grow up: 2 writes only past
 * the old end, which nothing refers to, so the volume stays as it was
 * and goes on being written; the superblock loses GROWING. A write of
 * 3 to 5 refused is an error of the volume, which has been touched.
 */

/* Groups a volume of `total` blocks has with the journal and the group size it has */
LOCAL UD grown_count( UD ag_first, UD agb, UD total )
{
	UD	data = total - ag_first, n = data / agb;

	if ( data % agb >= AG_MIN_TAIL ) n++;
	return n;
}

/* Bits [from, to) of a map block set */
LOCAL void bits_set( UB *buf, UD from, UD to )
{
	UD	n;

	if ( to > BITS_PER_MAP ) to = BITS_PER_MAP;
	while ( from < to && ( from & 7 ) != 0 ) {
		buf[from >> 3] |= (UB)( 1 << ( from & 7 ) );
		from++;
	}
	if ( from < to && to - from >= 8 ) {
		n = ( to - from ) >> 3;
		knl_memset(buf + ( from >> 3 ), 0xFF, (SZ)n);
		from += n << 3;
	}
	while ( from < to ) {
		buf[from >> 3] |= (UB)( 1 << ( from & 7 ) );
		from++;
	}
}

/*
 * Map block `k` of group `a`: the blocks the group uses itself and those
 * past its end taken, the others free, except that below `keep` (in the
 * group) each bit is the one `old` has. Answers the free blocks it holds.
 */
LOCAL UD map_make( CONST TSFSAG *a, UD k, CONST UB *old, UD keep, UB *buf )
{
	UD	base = k * BITS_PER_MAP, meta = ag_meta(a), n, i, used = 0, lim;

	knl_memset(buf, 0, TSFSBLK_BLOCK_SIZE);
	if ( old != NULL && keep > base ) {
		n = keep - base;
		if ( n > BITS_PER_MAP ) n = BITS_PER_MAP;
		knl_memcpy(buf, old, (SZ)( n >> 3 ));
		for ( i = n & ~(UD)7; i < n; i++ ) {
			buf[i >> 3] |= (UB)( old[i >> 3] & ( 1 << ( i & 7 ) ) );
		}
	}
	if ( meta > base ) bits_set(buf, 0, meta - base);
	bits_set(buf, ( a->len > base ) ? a->len - base : 0, BITS_PER_MAP);

	lim = ( a->len > base ) ? a->len - base : 0;
	if ( lim > BITS_PER_MAP ) lim = BITS_PER_MAP;
	for ( i = 0; i + 8 <= lim; i += 8 ) used += (UD)__builtin_popcount(buf[i >> 3]);
	for ( ; i < lim; i++ ) used += ( buf[i >> 3] >> ( i & 7 ) ) & 1;
	return lim - used;
}

/*
 * The last group's map as the medium holds it, into `old` (AG_MAX_MAP
 * blocks). `check`: each block has to match the checksum its head keeps.
 */
LOCAL ER grow_old_map( TSFSBLKVOL *v, UB *old, BOOL check )
{
	TSFSAG	*l = &v->ag[v->sb.ag_count - 1];
	UW	k;

	for ( k = 0; k < l->map_blocks; k++ ) {
		UB	*b = old + k * TSFSBLK_BLOCK_SIZE;

		if ( meta_read(VOL_ID(v), v->dd, l->map_first + k, b) < E_OK ) {
			return E_IO;
		}
		if ( check && ts_crc32c(b, TSFSBLK_BLOCK_SIZE) != l->crc[k] ) {
			note_error(v, l->map_first + k, TSFSBLK_ERR_CSUM);
			return E_IO;
		}
	}
	return E_OK;
}

/* Whether the blocks the last group's map grows into, on its way to `total`, are free */
LOCAL BOOL grow_room( TSFSBLKVOL *v, UD total, CONST UB *old )
{
	TSFSAG	was, now;
	UD	n0 = v->sb.ag_count, end, off;

	end = v->ag_first + grown_count(v->ag_first, v->sb.ag_blocks, total) * v->sb.ag_blocks;
	if ( end > total ) end = total;
	ag_shape(v->ag_first, v->sb.ag_blocks, v->data_end, n0 - 1, &was);
	ag_shape(v->ag_first, v->sb.ag_blocks, end, n0 - 1, &now);
	for ( off = ag_meta(&was); off < ag_meta(&now); off++ ) {
		/* past the group's old end a block was in no group, and free */
		if ( off < was.len && ( ( old[off >> 3] >> ( off & 7 ) ) & 1 ) != 0 ) {
			return FALSE;
		}
	}
	return TRUE;
}

/* Steps 2 to 5, with the volume's lock held; `old` is the last group's map before */
/*
 * One block of a grow written in its place; a failure told with the
 * block and what the device answered, the block kept for the error the
 * grow records
 */
LOCAL ER grow_put( TSFSBLKVOL *v, UD blk, CONST void *buf, UD *p_bad )
{
	ER	er = meta_write(VOL_ID(v), v->dd, blk, buf);

	if ( er < E_OK ) {
		DLOG(FS, (UB *)"tsfs: %s: the grow could not write block %ld (%d)\n", v->devnm, (D)blk, (INT)er);
		*p_bad = blk;
		return E_IO;
	}
	return E_OK;
}

LOCAL ER grow_write( TSFSBLKVOL *v, UD total, CONST UB *old )
{
	T_TSFSBLK_SB	ns;
	TSFSAG		*na, was, a;
	UB		*buf;
	UD		agb = v->sb.ag_blocks, n0 = v->sb.ag_count, n1, end, n, k, sum = 0;
	UD		bad = v->ag_first;
	ER		er = E_OK;

	n1 = grown_count(v->ag_first, agb, total);
	end = v->ag_first + n1 * agb;
	if ( end > total ) end = total;
	ag_shape(v->ag_first, agb, v->data_end, n0 - 1, &was);
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	na = (TSFSAG *)Kmalloc(sizeof(TSFSAG) * n1);
	if ( buf == NULL || na == NULL ) {
		er = E_NOMEM;
		goto out;
	}
	for ( n = 0; n + 1 < n0; n++ ) {
		na[n] = v->ag[n];
		sum += na[n].free;
	}

	/* 2: the groups added, each whole before anything says it is there */
	for ( n = n0; n < n1 && er >= E_OK; n++ ) {
		ag_shape(v->ag_first, agb, end, n, &a);
		a.free = 0;
		for ( k = 0; k < a.map_blocks && er >= E_OK; k++ ) {
			a.free += map_make(&a, k, NULL, 0, buf);
			a.crc[k] = ts_crc32c(buf, TSFSBLK_BLOCK_SIZE);
			er = grow_put(v, a.map_first + k, buf, &bad);
		}
		a.dirty = FALSE;
		ag_pack_as(&v->sb.vol_uuid, v->sb.journal_seq, n, &a, buf);
		if ( er >= E_OK ) er = grow_put(v, a.first, buf, &bad);
		na[n] = a;
		sum += a.free;
	}
	if ( er < E_OK ) {
		/*
		 * Only blocks past the volume's end were written, which nothing
		 * of it refers to: the grow is given up and the volume stays as
		 * it was, still written to. The superblock no longer says
		 * GROWING, so that the next opening does not try again on its
		 * own; the next grow asked for starts afresh.
		 */
		v->sb.incompat &= ~TSFSBLK_INCOMPAT_GROWING;
		v->sb.grow_to = 0;
		v->sb_dirty = TRUE;
		if ( sb_write(v) < E_OK ) {
			note_error(v, 0, TSFSBLK_ERR_IO);
		} else {
			DLOG(FS, (UB *)"tsfs: %s: the grow given up at block %ld; the volume stays at %ld blocks\n",
				  v->devnm, (D)bad, (D)v->sb.total_blocks);
			vol_note(v->devnm, SN_WARN, "fs.grow", "ボリュームを拡張できませんでした",
				 "のボリュームの拡張を、途中でやめました。\n"
				 "ボリュームは元の大きさのまま使えます。\n"
				 "ディスク修復でボリュームを検査してから、もう一度拡張してください。");
		}
		goto out;
	}

	/* 3: the last group, longer; its map past what it had is free */
	ag_shape(v->ag_first, agb, end, n0 - 1, &a);
	a.free = 0;
	for ( k = 0; k < a.map_blocks && er >= E_OK; k++ ) {
		a.free += map_make(&a, k, ( k < was.map_blocks ) ? old + k * TSFSBLK_BLOCK_SIZE : NULL,
				   was.len, buf);
		a.crc[k] = ts_crc32c(buf, TSFSBLK_BLOCK_SIZE);
		er = grow_put(v, a.map_first + k, buf, &bad);
	}
	a.dirty = FALSE;
	ag_pack_as(&v->sb.vol_uuid, v->sb.journal_seq, n0 - 1, &a, buf);
	if ( er >= E_OK ) er = grow_put(v, a.first, buf, &bad);
	na[n0 - 1] = a;
	sum += a.free;
	if ( er >= E_OK ) (void)dev_flush(v->dd);

	/* 4: the spares, with the new size */
	ns = v->sb;
	ns.total_blocks = total;
	ns.ag_count = n1;
	ns.free_blocks = sum;
	ns.incompat &= ~TSFSBLK_INCOMPAT_GROWING;
	ns.compat |= TSFSBLK_COMPAT_GROWN;
	ns.grow_to = 0;
	sb_pack(&ns, buf);
	for ( n = 1; n < n1 && er >= E_OK; n++ ) {
		if ( na[n].spare ) er = grow_put(v, na[n].first + 1, buf, &bad);
	}
	if ( er < E_OK ) {
		note_error(v, bad, TSFSBLK_ERR_IO);
		goto out;
	}
	(void)dev_flush(v->dd);

	/* 5: what memory holds, then the superblock that makes it real */
	if ( v->cache_blk != ~(UD)0 ) {
		v->cache_blk = ~(UD)0;		/* the last group's map block may be in it */
		v->cache_dirty = FALSE;
	}
	ag_retire(v, na, n1);
	na = NULL;
	v->data_end = end;
	v->sb = ns;
	v->sb_dirty = TRUE;
	er = sb_write(v);
	if ( er >= E_OK ) {
		v->sb_dirty = TRUE;
		er = sb_write(v);		/* the copy that still said GROWING */
	}

    out:
	if ( buf != NULL ) Kfree(buf);
	if ( na != NULL ) Kfree(na);
	return er;
}

/*
 * A grow cut short, finished at opening: the superblock says GROWING
 * and where to. A device smaller than that (its partition was not made
 * larger after all) cannot hold it: an error, and the volume does not
 * write.
 */
LOCAL ER grow_finish( TSFSBLKVOL *v )
{
	DiskInfo	info;
	UB		*old;
	SZ		asize;
	UD		total = v->sb.grow_to;
	ER		er;

	if ( tk_srea_dev(v->dd, TDN_DISKINFO, &info, sizeof(info), &asize) < E_OK
	  || total <= v->sb.total_blocks || total > (UD)info.blockcont_d / TSFSBLK_SECT_PER_BLK ) {
		note_error(v, 0, TSFSBLK_ERR_IO);
		return E_OBJ;
	}
	old = (UB *)Kcalloc(AG_MAX_MAP, TSFSBLK_BLOCK_SIZE);
	if ( old == NULL ) {
		return E_NOMEM;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	er = grow_old_map(v, old, FALSE);
	if ( er >= E_OK ) er = grow_write(v, total, old);
	tk_unl_mtx(v->mtxid);
	Kfree(old);
	DLOG(FS, (UB *)"tsfs: %s: a grow cut short finished, %d blocks (%d)\n",
		  v->devnm, (INT)total, (INT)er);
	return er;
}

EXPORT ID ts_opn_vol_blk( CONST char *devnm )
{
	T_CMTX		cmtx;
	TSFSBLKVOL	*v = NULL;
	ID		dd, vol;
	INT		i;
	ER		er;

	if ( devnm == NULL ) {
		return E_PAR;
	}
	if ( tsfsblk_mtxid <= 0 ) {
		cmtx.exinf = NULL;
		cmtx.mtxatr = TA_TFIFO;
		tsfsblk_mtxid = tk_cre_mtx(&cmtx);
		if ( tsfsblk_mtxid <= 0 ) return (ER)tsfsblk_mtxid;
	}
	tk_loc_mtx(tsfsblk_mtxid, TMO_FEVR);
	for ( i = 0; i < tsfsblk_nvol; i++ ) {
		if ( !tsfsblk_vol[i]->used ) { v = tsfsblk_vol[i]; break; }
	}
	if ( v == NULL && tsfsblk_nvol < TSFSBLK_MAX_VOL ) {
		/* every entry is in use: one more, kept from now on */
		v = (TSFSBLKVOL *)Kcalloc(1, sizeof(TSFSBLKVOL));
		if ( v != NULL ) {
			v->no = tsfsblk_nvol + 1;
			__atomic_store_n(&tsfsblk_vol[tsfsblk_nvol], v, __ATOMIC_RELEASE);
			tsfsblk_nvol++;
		}
	}
	if ( v != NULL ) {
		ID	no = v->no;

		knl_memset(v, 0, sizeof(*v));
		v->no = no;
		v->used = TRUE;			/* claimed while it is being opened */
	}
	tk_unl_mtx(tsfsblk_mtxid);
	if ( v == NULL ) {
		return E_LIMIT;
	}

	dd = tk_opn_dev((UB *)devnm, TD_UPDATE);
	if ( dd < E_OK ) {
		v->used = FALSE;
		return E_NOEXS;
	}
	v->dd = dd;
	for ( i = 0; devnm[i] != '\0' && i < (INT)sizeof(v->devnm) - 1; i++ ) v->devnm[i] = (UB)devnm[i];
	v->devnm[i] = 0;
	io_open(v, dd);
	v->cache_blk = ~(UD)0;
	v->cache = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	v->mtxid = tk_cre_mtx(&cmtx);
	er = ( v->cache == NULL ) ? E_NOMEM : ( v->mtxid <= 0 ) ? (ER)v->mtxid : bc_init(v);
	if ( er >= E_OK ) er = vol_load(v);
	if ( er < E_OK ) {
		goto fail;
	}
	if ( ( v->sb.incompat & ~KNOWN_INCOMPAT ) != 0 ) {
		er = E_NOSPT;			/* a feature this code cannot read */
		goto fail;
	}
	vol = v->no;

	/* Whatever a cut in the power left behind goes back before
	   anything else reads the metadata, and the volume is read again
	   as the log left it. */
	if ( ( v->sb.state & TSFSBLK_ST_ERROR ) == 0 ) {
		ts_jrnl_replay(vol);
		er = vol_load(v);
		if ( er < E_OK ) {
			goto fail;
		}
	}
	if ( ( v->sb.state & TSFSBLK_ST_ERROR ) != 0
	  || ( v->sb.ro_compat & ~KNOWN_ROCOMPAT ) != 0 ) {
		v->rdonly = TRUE;		/* until it has been checked */
		DLOG(FS, (UB *)"tsfs: %s: %s (kind %d at block %ld, first %ld, last %ld): read only, its log not put back, "
			  "until it is checked\n", v->devnm, ( v->sb.state & TSFSBLK_ST_ERROR ) ? "an error is recorded"
			  : "a feature not known", (INT)v->sb.err_kind, (D)v->sb.err_blk, (D)v->sb.err_first,
			  (D)v->sb.err_last);
		if ( ( v->sb.state & TSFSBLK_ST_ERROR ) != 0 ) {
			vol_note(v->devnm, SN_ERROR, "fs.readonly", "ボリュームを読み取り専用で開きました",
				 "のボリュームには、以前に見つかった誤りが記録されています。\n"
				 "検査するまで、このボリュームには保存できません。\n"
				 "ディスク修復でボリュームを検査してください。");
		} else {
			vol_note(v->devnm, SN_WARN, "fs.readonly", "ボリュームを読み取り専用で開きました",
				 "のボリュームは、このバージョンのOSが知らない機能を使っています。\n"
				 "このボリュームには保存できません。\n"
				 "OSを新しいバージョンにすると、保存できるようになります。");
		}
	}
	/* a grow the power cut short: done again from where the medium is */
	if ( !v->rdonly && ( v->sb.incompat & TSFSBLK_INCOMPAT_GROWING ) != 0 ) {
		(void)grow_finish(v);
	}
	/* a conversion the power cut short after its superblock: the log's
	   head is of version 5 now (from version 4); the spares and the other
	   copy (written below) take the superblock's version too */
	if ( !v->rdonly && ( knl_jrnl_conv_left(vol) || spares_behind(v) ) ) {
		tk_loc_mtx(v->mtxid, TMO_FEVR);
		(void)sb_spares(v);
		tk_unl_mtx(v->mtxid);
		DLOG(FS, (UB *)"tsfs: %s: convert: finished at opening (version %d)\n", v->devnm, (INT)v->sb.version);
	}
	v->hint = v->ag_first;
	if ( !v->rdonly ) {
		DLOG(FS, (UB *)"tsfs: %s: %s\n", v->devnm, ( v->sb.state & TSFSBLK_ST_CLEAN ) != 0
			  ? "taken down properly the last time"
			  : "not taken down properly the last time: its log was put back");
		v->sb.mount_count++;
		v->sb.mount_time = (UD)now_time();
		v->sb.state &= (UW)~TSFSBLK_ST_CLEAN;	/* in use */
		v->sb_dirty = TRUE;
		cache_flush(v);
		trim_open(v);
	}
	return vol;

    fail:
	bc_fini(v);
	if ( v->mtxid > 0 ) tk_del_mtx(v->mtxid);
	if ( v->cache != NULL ) Kfree(v->cache);
	if ( v->ag != NULL ) Kfree(v->ag);
	ag_old_free(v);
	held_free(v);
	io_close(v);
	tk_cls_dev(dd, 0);
	v->used = FALSE;
	return er;
}

/*
 * The machine going off with the volume still open, as the system volume
 * is: objects of it stay open in the kernel, so it cannot be closed. What
 * the journal holds goes in place, no transaction begins from here on,
 * the superblock says the volume was taken down properly and it reaches
 * the medium through the device's cache. The volume stays readable and
 * refuses every change, so that nothing written late can undo the mark.
 */
EXPORT ER ts_finish_vol_blk( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->rdonly ) {
		return E_RONLY;
	}
	er = knl_jrnl_freeze(vol, TRUE);
	if ( er < E_OK ) {
		return er;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->jrnl_on ) {
		er = E_BUSY;
	} else {
		v->sb.state |= TSFSBLK_ST_CLEAN;
		v->sb_dirty = TRUE;
		er = cache_flush(v);
		if ( er >= E_OK ) {
			v->rdonly = TRUE;
		}
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_cls_vol_blk( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	trim_close(v);

	/* what the journal holds goes in place before the last superblock */
	(void)knl_jrnl_close(vol);

	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( !v->rdonly ) {
		v->sb.state |= TSFSBLK_ST_CLEAN;	/* taken down properly */
		v->sb_dirty = TRUE;
		er = cache_flush(v);
	} else if ( v->err_kind != 0 ) {
		er = sb_write(v);		/* the error is kept, nothing else */
	}
	tk_unl_mtx(v->mtxid);

	tk_del_mtx(v->mtxid);
	bc_fini(v);
	if ( v->busy != NULL ) Kfree(v->busy);
	v->busy = NULL;
	v->nbusy = v->maxbusy = 0;
	held_free(v);
	Kfree(v->cache);
	Kfree(v->ag);
	ag_old_free(v);
	io_close(v);
	tk_cls_dev(v->dd, 0);
	v->used = FALSE;

	return er;
}

EXPORT INT knl_tsfsblk_slots( INT *p_used, UD *p_cached )
{
	INT	i, n, used = 0;

	n = __atomic_load_n(&tsfsblk_nvol, __ATOMIC_ACQUIRE);
	for ( i = 0; i < n; i++ ) {
		TSFSBLKVOL	*v = vol_slot(i + 1);

		if ( v != NULL && v->used ) used++;
	}
	if ( p_used != NULL ) *p_used = used;
	if ( p_cached != NULL ) *p_cached = __atomic_load_n(&bc_all, __ATOMIC_RELAXED);
	return n;
}

/*
 * The limits of the volume, by its version. Version 4: the format
 * before; the metadata is what one transaction holds: each block of it
 * may change a block of a free map besides, and room is kept for the
 * object block and the part's own blocks. Version 5: no count and no
 * bound on the metadata, the extension the API takes, run trees of any
 * depth. The budget is the journal's either way.
 */
EXPORT ER ts_blk_lim( ID vol, T_TSFSLIM *pk_lim )
{
	TSFSBLKVOL	*v = vol_of(vol);
	INT		budget;
	BOOL		v5;

	if ( v == NULL || pk_lim == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->lim_set ) {
		*pk_lim = v->lim;
		tk_unl_mtx(v->mtxid);
		return E_OK;
	}
	v5 = IS_FMT5(v);
	tk_unl_mtx(v->mtxid);
	budget = ts_jrnl_budget(vol);
	if ( v5 ) {
		pk_lim->max_rec = 0;
		pk_lim->max_res = 0;
		pk_lim->max_link = 0;
		pk_lim->ext_max = EXT_API_MAX;
		pk_lim->meta_max = 0;
		pk_lim->xt_form = F_TREEN;
	} else {
		pk_lim->max_rec = TSFSO_MAX_REC;
		pk_lim->max_res = TSFSO_MAX_RES;
		pk_lim->max_link = TSFSO_MAX_LINK;
		pk_lim->ext_max = TSFSO_EXT_LEN - 1;
		pk_lim->meta_max = (UD)( ( TSFSJ_MAX_BLOCKS - 8 ) / 2 * TSFSBLK_BLOCK_SIZE );
		pk_lim->xt_form = F_TREE2;
	}
	pk_lim->txn_budget = ( budget > 0 ) ? (UINT)budget : (UINT)TSFSJ_MAX_BLOCKS;

	return E_OK;
}

EXPORT ER ts_blk_lim_test( ID vol, CONST T_TSFSLIM *lim )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->lim_set = (BOOL)( lim != NULL );
	if ( lim != NULL ) {
		v->lim = *lim;
	}
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT INT ts_blk_fmt( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	return IS_FMT6(v) ? TSFSBLK_VERSION6 : IS_FMT5(v) ? TSFSBLK_VERSION5 : TSFSBLK_VERSION;
}

/*
 * A stop of the conversion set by ts_blk_convert_fault, reached: the
 * power goes, as far as the medium is concerned. The caller holds the
 * volume's lock.
 */
LOCAL BOOL cnv_stop( TSFSBLKVOL *v, UINT where )
{
	if ( v->cnv_fault != where ) {
		return FALSE;
	}
	v->cnv_fault = TSFSBLK_CNV_NONE;
	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	v->cut = TRUE;
	v->cut_after = 0;
	tk_unl_mtx(v->bc_mtx);
	DLOG(FS, (UB *)"tsfs: %s: convert: stopped after step %d (a test)\n", v->devnm, (INT)where);
	return TRUE;
}

/*
 * Steps 4 to 6 of the conversion (7.3), from version 4 or 5 to 6. The
 * volume is frozen, which waits for the transactions running and puts
 * every committed one in place: the ring is empty (4). One copy of the
 * superblock is then written with FMT6 (and FMT5), without CONVREQ and
 * with version 6, and the device's cache emptied: that is the
 * conversion made (5); a cut in the power before it leaves the volume
 * of the version it was. The other copy and the spares follow. Last,
 * from version 4 only, the journal's head is written as version 5 (6);
 * a cut before that leaves a volume of version 6 with a head of version
 * 4 and an empty ring, which opening finishes. Nothing else is written:
 * the blocks of the objects stay where they are, each written as
 * version 6 the next time it changes (TSFSO_F_FMT6).
 */
EXPORT ER ts_blk_convert( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_TSFSBLK_SB	was;
	BOOL		stopped = FALSE, done, from4 = FALSE;
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	done = IS_FMT6(v);			/* of version 6 already: nothing to do */
	from4 = !IS_FMT5(v);
	if ( done ) {
		;
	} else if ( v->rdonly ) {
		er = E_RONLY;
	} else if ( v->err_kind != 0 || ( v->sb.state & TSFSBLK_ST_ERROR ) != 0
		 || ( v->sb.incompat & ~( TSFSBLK_INCOMPAT_XT2 | TSFSBLK_INCOMPAT_FMT5 ) ) != 0 ) {
		er = E_OBJ;
	}
	tk_unl_mtx(v->mtxid);
	if ( done || er < E_OK ) {
		return er;
	}
	DLOG(FS, (UB *)"tsfs: %s: convert: from version %d to 6\n", v->devnm, from4 ? 4 : 5);

	/* 4: no transaction runs, every committed one in place, the ring empty */
	er = knl_jrnl_freeze(vol, TRUE);
	if ( er < E_OK ) {
		return er;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->jrnl_on ) {
		er = E_BUSY;
	} else {
		er = cache_flush(v);
	}
	if ( er >= E_OK && dev_flush(v->dd) < E_OK && ( v->sb.state & TSFSBLK_ST_NOFLUSH ) == 0 ) {
		er = E_IO;
	}
	if ( er >= E_OK ) {
		stopped = cnv_stop(v, TSFSBLK_CNV_RING);
	}

	/* 5: one copy of the superblock makes it, then the other and the spares */
	if ( er >= E_OK && !stopped ) {
		was = v->sb;
		v->sb.incompat |= TSFSBLK_INCOMPAT_FMT5 | TSFSBLK_INCOMPAT_FMT6;
		v->sb.compat &= ~TSFSBLK_COMPAT_CONVREQ;
		v->sb.version = TSFSBLK_VERSION6;
		v->sb_dirty = TRUE;
		er = sb_write(v);
		if ( er < E_OK ) {
			/* whether the copy reached the medium is not known; memory stays as it was */
			v->sb.incompat = was.incompat;
			v->sb.compat = was.compat;
			v->sb.version = was.version;
			note_error(v, v->sb.generation & 1, TSFSBLK_ERR_IO);
		}
	}
	if ( er >= E_OK && !stopped ) {
		stopped = cnv_stop(v, TSFSBLK_CNV_SB);
	}
	if ( er >= E_OK && !stopped ) {
		v->sb_dirty = TRUE;
		er = sb_write(v);
		if ( er >= E_OK ) stopped = cnv_stop(v, TSFSBLK_CNV_PAIR);
	}
	if ( er >= E_OK && !stopped ) {
		er = sb_spares(v);
		if ( er >= E_OK ) stopped = cnv_stop(v, TSFSBLK_CNV_SPARE);
	}
	tk_unl_mtx(v->mtxid);

	/* 6: from version 4, the journal's head of version 5 */
	if ( er >= E_OK && !stopped && from4 ) {
		er = knl_jrnl_fmt5(vol);
	}
	(void)knl_jrnl_freeze(vol, FALSE);
	if ( !stopped ) {
		DLOG(FS, (UB *)"tsfs: %s: convert: %s (%d)\n", v->devnm,
			  ( er >= E_OK ) ? "version 6" : "failed", (INT)er);
	}
	return er;
}

EXPORT ER ts_blk_convert_fault( ID vol, UINT where )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	if ( where > TSFSBLK_CNV_SPARE ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->cnv_fault = where;
	tk_unl_mtx(v->mtxid);
	return E_OK;
}

/*
 * CONVREQ set or taken off, in the superblock: written at once, or with
 * the transaction when one is open, as the top object is
 */
EXPORT ER ts_blk_convreq( ID vol, BOOL on )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		was;
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	was = v->sb.compat;
	if ( on && IS_FMT6(v) ) {
		er = E_OBJ;			/* nothing to convert */
	} else if ( on ) {
		v->sb.compat |= TSFSBLK_COMPAT_CONVREQ;
	} else {
		v->sb.compat &= ~TSFSBLK_COMPAT_CONVREQ;
	}
	if ( er >= E_OK && v->sb.compat != was ) {
		if ( v->rdonly ) {
			v->sb.compat = was;
			er = E_RONLY;
		} else {
			v->sb_dirty = TRUE;
			er = cache_flush(v);
		}
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

/* The volume's top object: kept in the superblock, written with the next change of it */
EXPORT ER ts_blk_xt2( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		er = E_RONLY;
	} else if ( ( v->sb.incompat & TSFSBLK_INCOMPAT_XT2 ) == 0 ) {
		v->sb.incompat |= TSFSBLK_INCOMPAT_XT2;
		v->sb_dirty = TRUE;
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_set_label_blk( ID vol, CONST UB *label )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UB		cp[TSFSBLK_LABEL_MAX];
	INT		i;
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	label_put(cp, label);
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	for ( i = 0; i < TSFSBLK_LABEL_MAX && v->sb.label[i] == cp[i]; i++ ) ;
	if ( i == TSFSBLK_LABEL_MAX ) {
		;				/* the copy says it already */
	} else if ( v->rdonly ) {
		er = E_RONLY;
	} else {
		knl_memcpy(v->sb.label, cp, TSFSBLK_LABEL_MAX);
		v->sb_dirty = TRUE;
		er = cache_flush(v);
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_set_top_blk( ID vol, CONST TS_UUID *uuid )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		er = E_RONLY;
	} else {
		if ( uuid != NULL ) {
			v->sb.root_uuid = *uuid;
		} else {
			knl_memset(&v->sb.root_uuid, 0, sizeof(v->sb.root_uuid));
		}
		v->sb_dirty = TRUE;
		er = cache_flush(v);
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_set_xref_blk( ID vol, CONST TS_UUID *uuid )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		er = E_RONLY;
	} else {
		if ( uuid != NULL ) {
			v->sb.xref_uuid = *uuid;
		} else {
			knl_memset(&v->sb.xref_uuid, 0, sizeof(v->sb.xref_uuid));
		}
		v->sb_dirty = TRUE;
		er = cache_flush(v);
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_ref_vol_blk( ID vol, T_TSFSBLK_SB *pk_sb )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL || pk_sb == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	err_merge(v);
	*pk_sb = v->sb;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

/*
 * The blocks kept back for the system and the administrators (design
 * 7.3.10): CNF_TSFS_RESV_PCT of the volume's blocks, at most
 * CNF_TSFS_RESV_MAX_MB. Nothing on the medium says so; the store asks
 * when a record grows (tsfsobj.c).
 */
#ifndef CNF_TSFS_RESV_PCT
#define CNF_TSFS_RESV_PCT	5
#endif
#ifndef CNF_TSFS_RESV_MAX_MB
#define CNF_TSFS_RESV_MAX_MB	1024
#endif

EXPORT ER ts_resv_blk( ID vol, UD *p_free, UD *p_resv )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		resv, cap;

	if ( v == NULL || p_free == NULL || p_resv == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	*p_free = v->sb.free_blocks;
	resv = v->sb.total_blocks / 100 * CNF_TSFS_RESV_PCT
	     + v->sb.total_blocks % 100 * CNF_TSFS_RESV_PCT / 100;
	cap = (UD)CNF_TSFS_RESV_MAX_MB * 1024 * 1024 / ( ( v->sb.block_size > 0 ) ? v->sb.block_size : TSFSBLK_BLOCK_SIZE );
	*p_resv = ( resv < cap ) ? resv : cap;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT ID ts_vol_blk_of( CONST char *devnm )
{
	TSFSBLKVOL	*v;
	INT		i, k;

	if ( devnm == NULL ) {
		return E_PAR;
	}
	for ( i = 0; i < tsfsblk_nvol; i++ ) {
		v = vol_slot(i + 1);
		if ( v == NULL || !v->used ) continue;
		for ( k = 0; devnm[k] != '\0' && v->devnm[k] == (UB)devnm[k]; k++ ) ;
		if ( devnm[k] == '\0' && v->devnm[k] == 0 ) {
			return v->no;
		}
	}
	return E_NOEXS;
}

EXPORT ER ts_grow_vol_blk( ID vol, UD blocks, UD *p_from, UD *p_to )
{
	TSFSBLKVOL	*v = vol_of(vol);
	DiskInfo	info;
	UB		*old;
	SZ		asize;
	UD		from;
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( tk_srea_dev(v->dd, TDN_DISKINFO, &info, sizeof(info), &asize) < E_OK ) {
		return E_IO;
	}
	if ( blocks == 0 ) {
		blocks = (UD)info.blockcont_d / TSFSBLK_SECT_PER_BLK;
	}
	if ( blocks > (UD)info.blockcont_d / TSFSBLK_SECT_PER_BLK ) {
		return E_PAR;
	}
	old = (UB *)Kcalloc(AG_MAX_MAP, TSFSBLK_BLOCK_SIZE);
	if ( old == NULL ) {
		return E_NOMEM;
	}
	/* nothing in the log may put back a group head or a superblock from before */
	er = knl_jrnl_freeze(vol, TRUE);
	if ( er < E_OK ) {
		Kfree(old);
		return er;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	from = v->sb.total_blocks;
	if ( v->rdonly ) {
		er = E_RONLY;
	} else if ( v->jrnl_on ) {
		er = E_BUSY;
	} else if ( blocks <= from ) {
		er = E_OK;			/* as large already */
	} else {
		er = cache_flush(v);
		if ( er >= E_OK ) er = grow_old_map(v, old, TRUE);
		if ( er >= E_OK && !grow_room(v, blocks, old) ) er = E_LIMIT;
		if ( er >= E_OK ) {
			/* 1: the superblock says where it is going */
			v->sb.incompat |= TSFSBLK_INCOMPAT_GROWING;
			v->sb.grow_to = blocks;
			v->sb_dirty = TRUE;
			er = sb_write(v);
			if ( er < E_OK ) {
				v->sb.incompat &= ~TSFSBLK_INCOMPAT_GROWING;
				v->sb.grow_to = 0;
			}
		}
		if ( er >= E_OK ) er = grow_write(v, blocks, old);
	}
	if ( p_from != NULL ) *p_from = from;
	if ( p_to != NULL ) *p_to = v->sb.total_blocks;
	tk_unl_mtx(v->mtxid);
	(void)knl_jrnl_freeze(vol, FALSE);
	Kfree(old);
	if ( er >= E_OK && v->sb.total_blocks != from ) {
		DLOG(FS, (UB *)"tsfs: %s grown from %d to %d blocks\n", v->devnm, (INT)from,
			  (INT)v->sb.total_blocks);
	}
	return er;
}

/* ---------------------------------------------------------------- blocks */

LOCAL ER bit_get( TSFSBLKVOL *v, UD n, UD blk, BOOL *p_used )
{
	UD	off = blk - v->ag[n].first;
	UD	bit = off % BITS_PER_MAP;
	ER	er;

	er = cache_load(v, n, (UW)( off / BITS_PER_MAP ));
	if ( er < E_OK ) {
		return er;
	}
	*p_used = ( ( v->cache[bit / 8] & ( 1 << ( bit % 8 ) ) ) != 0 );

	return E_OK;
}

LOCAL ER bit_put( TSFSBLKVOL *v, UD n, UD blk, BOOL used )
{
	UD	off = blk - v->ag[n].first;
	UD	bit = off % BITS_PER_MAP;
	ER	er;

	er = cache_load(v, n, (UW)( off / BITS_PER_MAP ));
	if ( er < E_OK ) {
		return er;
	}
	if ( used ) {
		v->cache[bit / 8] |=  (UB)( 1 << ( bit % 8 ) );
	} else {
		v->cache[bit / 8] &= (UB)~( 1 << ( bit % 8 ) );
	}
	v->cache_dirty = TRUE;

	return E_OK;
}

/*
 * Look for a run of free blocks of group `n` in [from, to), taking the
 * first one found and stretching it up to `want` blocks.
 */
LOCAL ER run_find( TSFSBLKVOL *v, UD n, UD from, UD to, UD want,
		   UD *p_start, UD *p_count )
{
	UD	blk, k;
	BOOL	used;
	ER	er;

	for ( blk = from; blk < to; blk++ ) {
		er = bit_get(v, n, blk, &used);
		if ( er < E_OK ) {
			return er;
		}
		if ( used || held_back(v, blk) ) {
			continue;
		}
		for ( k = 1; k < want && blk + k < to; k++ ) {
			er = bit_get(v, n, blk + k, &used);
			if ( er < E_OK ) {
				return er;
			}
			if ( used || held_back(v, blk + k) ) {
				break;
			}
		}
		*p_start = blk;
		*p_count = k;
		return E_OK;
	}

	return E_LIMIT;
}

/*
 * Take a run of up to `want` blocks. Fewer are given when the volume is
 * broken up, so the caller has to look at what came back; a run of at
 * least one is always returned or the volume is full. A run lies in one
 * group.
 *
 * The search starts where the last one left off, which keeps a run of
 * writes together, goes through the groups in turn from there, and
 * wraps once so that blocks freed behind it are found.
 */
EXPORT ER ts_alloc_ext( ID vol, UD want, UD *p_start, UD *p_count )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		start = 0, count = 0, i, n, from, lo, hi;
	INT		h;
	BOOL		waited = FALSE;
	ER		er = E_LIMIT;

	if ( v == NULL || p_start == NULL || p_count == NULL ) {
		return E_ID;
	}
	if ( want == 0 ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		er = E_RONLY;
		goto exit;
	}
    again:
	h = ag_of(v, v->hint);
	if ( h < 0 ) {
		h = 0;
		v->hint = v->ag[0].first;
	}
	/* the hint's group from the hint on, the others whole, then the
	   hint's group before the hint */
	for ( i = 0; i <= v->sb.ag_count && er == E_LIMIT; i++ ) {
		n = ( (UD)h + i ) % v->sb.ag_count;
		lo = v->ag[n].first + ag_meta(&v->ag[n]);
		hi = v->ag[n].first + v->ag[n].len;
		if ( v->ag[n].free == 0 ) continue;
		if ( i == 0 ) {
			from = ( v->hint > lo ) ? v->hint : lo;
		} else if ( i == v->sb.ag_count ) {
			hi = ( v->hint > lo ) ? v->hint : lo;
			from = lo;
		} else {
			from = lo;
		}
		er = run_find(v, n, from, hi, want, &start, &count);
	}
	if ( er == E_LIMIT && v->nbusy > 0 && !waited ) {
		/* only runs freed by transactions not in the log yet: those
		   closed are written now, and the search goes again */
		waited = TRUE;
		tk_unl_mtx(v->mtxid);
		(void)ts_jrnl_durable(vol, ts_jrnl_next(vol));
		tk_loc_mtx(v->mtxid, TMO_FEVR);
		if ( !v->rdonly ) goto again;
		er = E_RONLY;
	}
	if ( er < E_OK ) {
		goto exit;
	}
	n = (UD)ag_of(v, start);
	for ( i = 0; i < count; i++ ) {
		er = bit_put(v, n, start + i, TRUE);
		if ( er < E_OK ) {
			/* put back what was taken, so the map stays true */
			while ( i > 0 ) {
				bit_put(v, n, start + --i, FALSE);
			}
			goto exit;
		}
	}
	v->ag[n].free -= count;
	v->ag[n].dirty = TRUE;
	v->sb.free_blocks -= count;
	v->hint = start + count;

	*p_start = start;
	*p_count = count;

    exit:
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_alloc_ext_at( ID vol, UD blk, UD want, UD *p_count )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		i, end;
	INT		n;
	BOOL		used;
	ER		er = E_OK;

	if ( v == NULL || p_count == NULL ) {
		return E_ID;
	}
	if ( want == 0 ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		er = E_RONLY;
		goto exit;
	}
	n = ag_of(v, blk);
	if ( n < 0 || blk < v->ag[n].first + ag_meta(&v->ag[n]) ) {
		er = E_LIMIT;
		goto exit;
	}
	end = v->ag[n].first + v->ag[n].len;
	if ( want > end - blk ) {
		want = end - blk;
	}
	for ( i = 0; i < want; i++ ) {
		er = bit_get(v, (UD)n, blk + i, &used);
		if ( er < E_OK ) goto exit;
		if ( used || held_back(v, blk + i) ) break;
	}
	if ( i == 0 ) {
		er = E_LIMIT;			/* the block is taken */
		goto exit;
	}
	want = i;
	for ( i = 0; i < want; i++ ) {
		er = bit_put(v, (UD)n, blk + i, TRUE);
		if ( er < E_OK ) {
			while ( i > 0 ) bit_put(v, (UD)n, blk + --i, FALSE);
			goto exit;
		}
	}
	v->ag[n].free -= want;
	v->ag[n].dirty = TRUE;
	v->sb.free_blocks -= want;
	*p_count = want;

    exit:
	tk_unl_mtx(v->mtxid);
	return er;
}

/*
 * Give a run back. Every block of it has to be a data block of one
 * group that was taken.
 */
EXPORT ER ts_free_ext( ID vol, UD start, UD count )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		i;
	INT		n;
	BOOL		used;
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( count == 0 ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		er = E_RONLY;
		goto exit;
	}
	/* what the volume uses itself is never given back */
	n = ag_of(v, start);
	if ( n < 0 || start < v->ag[n].first + ag_meta(&v->ag[n])
	  || count > v->ag[n].first + v->ag[n].len - start ) {
		er = E_PAR;
		goto exit;
	}
	for ( i = 0; i < count; i++ ) {
		er = bit_get(v, (UD)n, start + i, &used);
		if ( er < E_OK ) {
			goto exit;
		}
		if ( !used ) {
			er = E_OBJ;		/* part of it was already free */
			goto exit;
		}
	}
	for ( i = 0; i < count; i++ ) {
		er = bit_put(v, (UD)n, start + i, FALSE);
		if ( er < E_OK ) {
			goto exit;
		}
	}
	v->ag[n].free += count;
	v->ag[n].dirty = TRUE;
	v->sb.free_blocks += count;
	if ( v->untrimmed != NULL && (UD)n < v->untrimmed_n ) {
		v->untrimmed[n / 8] |= (UB)( 1 << ( n % 8 ) );
	}
	if ( v->jrnl_on ) {
		busy_add(v, start, count, knl_jrnl_running(vol));
	}
	knl_jrnl_revoke(vol, start, count);	/* a copy of what was here must not come back */
	if ( start < v->hint ) {
		v->hint = start;		/* fill the hole before going on */
	}

    exit:
	tk_unl_mtx(v->mtxid);

	return er;
}

/* ---------------------------------------------------------------- telling the device what is free */

/*
 * The free runs of a volume told to its device as unused (TDN_DISCARD,
 * design 7.3), a pass at a time rather than as each block is freed:
 * a request for every freed run would come between the writes, and on
 * an SD card one takes as long as an erase. A pass goes through the
 * groups where a block was freed since the last one; after the volume
 * is opened every group counts as such, since nothing on the medium says
 * what was told before. The run being told is held back from the
 * allocator meanwhile (held_back); a block freed by a transaction not in
 * the log yet is not free for the pass either, so a block the log may
 * still put back is never told of. The volume's lock is held only to
 * find a run, never across a request.
 */
#define TRIM_SCAN	4096		/* blocks looked at in one hold of the lock */
#define TRIM_RUN_MAX	( (UD)32768 )	/* blocks of one request at most: 128MB */

/* What the device takes: the most blocks of the volume a request, and the run it forgets whole */
LOCAL BOOL dsc_info( TSFSBLKVOL *v, UD *p_max, UD *p_gran )
{
	T_DEVDSCINFO	di;
	SZ		asz = 0;

	knl_memset(&di, 0, sizeof(di));
	if ( tk_srea_dev(v->dd, TDN_DISCARD, &di, sizeof(di), &asz) < E_OK || asz < (SZ)sizeof(di)
	  || di.maxblk < TSFSBLK_SECT_PER_BLK ) {
		return FALSE;
	}
	*p_max = di.maxblk / TSFSBLK_SECT_PER_BLK;
	if ( *p_max > TRIM_RUN_MAX ) *p_max = TRIM_RUN_MAX;
	*p_gran = ( di.gran > TSFSBLK_SECT_PER_BLK ) ? di.gran / TSFSBLK_SECT_PER_BLK : 1;
	return TRUE;
}

/* A pass may begin on v: not while it closes */
LOCAL BOOL trim_take( TSFSBLKVOL *v )
{
	BOOL	ok;

	tk_loc_mtx(tsfsblk_mtxid, TMO_FEVR);
	ok = (BOOL)( v->used && !v->trim_stop && !v->trimming );
	if ( ok ) v->trimming = TRUE;
	tk_unl_mtx(tsfsblk_mtxid);
	return ok;
}

LOCAL void trim_give( TSFSBLKVOL *v )
{
	__atomic_store_n(&v->trimming, FALSE, __ATOMIC_RELEASE);
}

/*
 * The next free run of group n from *p_at, of at least minblk blocks
 * after it is cut to whole runs of gran (the device's own), at most max:
 * *p_start and *p_count, 0 when the group has none from there. *p_at is
 * moved past what was looked at. Under the volume's lock.
 */
LOCAL ER trim_find( TSFSBLKVOL *v, UD n, UD *p_at, UD minblk, UD max, UD gran,
		    UD *p_start, UD *p_count )
{
	UD	at = *p_at, end = v->ag[n].first + v->ag[n].len, look = 0, s, k, a, e;
	BOOL	used;
	ER	er;

	*p_count = 0;
	while ( at < end && look < TRIM_SCAN ) {
		er = bit_get(v, n, at, &used);
		if ( er < E_OK ) return er;
		look++;
		if ( used || held_back(v, at) ) {
			at++;
			continue;
		}
		s = at;
		for ( k = 1; s + k < end && k < max; k++ ) {
			er = bit_get(v, n, s + k, &used);
			if ( er < E_OK ) return er;
			if ( used || held_back(v, s + k) ) break;
		}
		look += k;
		at = s + k;
		a = ( s + gran - 1 ) / gran * gran;
		e = ( s + k ) / gran * gran;
		if ( e > a && e - a >= minblk ) {
			*p_start = a;
			*p_count = e - a;
			break;
		}
	}
	*p_at = at;
	return E_OK;
}

EXPORT ER ts_trim_vol( ID vol, UD minblk, BOOL all, UD *p_blks )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_DEVDSC	r;
	UD		max = 0, gran = 1, n, at, start = 0, count = 0, told = 0;
	SZ		asz;
	BOOL		go;
	ER		er = E_OK;

	if ( p_blks != NULL ) *p_blks = 0;
	if ( v == NULL ) {
		return E_ID;
	}
	if ( !trim_take(v) ) {
		return E_BUSY;
	}
	if ( !dsc_info(v, &max, &gran) ) {
		trim_give(v);
		return E_NOSPT;
	}
	if ( minblk < 1 ) minblk = 1;

	/* the groups to go through: every one the first time */
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->untrimmed == NULL || v->untrimmed_n != v->sb.ag_count ) {
		if ( v->untrimmed != NULL ) Kfree(v->untrimmed);
		v->untrimmed_n = v->sb.ag_count;
		v->untrimmed = (UB *)Kmalloc((SZ)( v->untrimmed_n + 7 ) / 8);
		if ( v->untrimmed != NULL ) knl_memset(v->untrimmed, 0xFF, (INT)( ( v->untrimmed_n + 7 ) / 8 ));
	}
	er = ( v->rdonly ) ? E_RONLY : ( v->untrimmed == NULL ) ? E_NOMEM : E_OK;
	tk_unl_mtx(v->mtxid);

	for ( n = 0; er >= E_OK && n < v->untrimmed_n; n++ ) {
		tk_loc_mtx(v->mtxid, TMO_FEVR);
		go = (BOOL)( n < v->sb.ag_count && ( all || ( v->untrimmed[n / 8] & ( 1 << ( n % 8 ) ) ) != 0 ) );
		/* taken off before the walk: a block freed meanwhile marks the group again */
		if ( go ) v->untrimmed[n / 8] &= (UB)~( 1 << ( n % 8 ) );
		at = v->ag[n].first + ag_meta(&v->ag[n]);
		tk_unl_mtx(v->mtxid);

		while ( go && er >= E_OK ) {
			if ( __atomic_load_n(&v->trim_stop, __ATOMIC_ACQUIRE) ) {
				er = E_DISWAI;
				break;
			}
			tk_loc_mtx(v->mtxid, TMO_FEVR);
			go = (BOOL)( !v->rdonly && at < v->ag[n].first + v->ag[n].len );
			if ( go ) er = trim_find(v, n, &at, minblk, max, gran, &start, &count);
			if ( go && er >= E_OK && count > 0 ) {
				v->trim_at = start;
				v->trim_n = count;
			}
			tk_unl_mtx(v->mtxid);
			if ( !go || er < E_OK || count == 0 ) continue;

			r.start = (D)( start * TSFSBLK_SECT_PER_BLK );
			r.count = (D)( count * TSFSBLK_SECT_PER_BLK );
			asz = 0;
			er = tk_swri_dev(v->dd, TDN_DISCARD, &r, sizeof(r), &asz);
			if ( er >= E_OK ) told += count;

			tk_loc_mtx(v->mtxid, TMO_FEVR);
			v->trim_n = 0;
			tk_unl_mtx(v->mtxid);
			if ( er == E_PAR ) er = E_NOSPT;	/* the device stopped taking it */
		}
	}
	if ( er >= E_OK ) {
		SYSTIM	t;

		v->trimmed_ms = ( tk_get_otm(&t) >= E_OK ) ? ( (UD)(UW)t.hi << 32 | t.lo ) : 0;
		if ( v->trimmed_ms == 0 ) v->trimmed_ms = 1;
	}
	DLOG(FS, (UB *)"tsfs: vol %d, %d blocks told unused (%d)\n", (INT)vol, (INT)told, (INT)er);
	trim_give(v);
	if ( p_blks != NULL ) *p_blks = told;
	return er;
}

/*
 * When the passes are made (design 7.3): once CNF_TSFS_TRIM_FIRST_MS
 * after a volume is opened, which stands for the time it was off, then
 * every CNF_TSFS_TRIM_EVERY_MS, by one task for every volume, at the
 * lowest priority there is. The minimum run is a megabyte or the
 * device's own run, whichever is more: shorter ones cost a request each
 * and give the device little.
 */
#ifndef CNF_TSFS_TRIM_FIRST_MS
#define CNF_TSFS_TRIM_FIRST_MS	( (UD)10 * 60 * 1000 )
#endif
#ifndef CNF_TSFS_TRIM_EVERY_MS
#define CNF_TSFS_TRIM_EVERY_MS	( (UD)7 * 24 * 60 * 60 * 1000 )
#endif
#define TRIM_LOOK_MS		( 60 * 1000 )
#define TRIM_MIN_BLKS		( 1024 * 1024 / TSFSBLK_BLOCK_SIZE )

LOCAL ID	trim_tsk = 0;

LOCAL UD otm_ms( void )
{
	SYSTIM	t;

	return ( tk_get_otm(&t) >= E_OK ) ? ( (UD)(UW)t.hi << 32 | t.lo ) : 0;
}

LOCAL void trimmer( INT stacd, void *exinf )
{
	INT	i, n;
	UD	now, due;

	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		(void)tk_slp_tsk(TRIM_LOOK_MS);
		n = __atomic_load_n(&tsfsblk_nvol, __ATOMIC_ACQUIRE);
		for ( i = 0; i < n; i++ ) {
			TSFSBLKVOL	*v = vol_slot(i + 1);

			if ( v == NULL || !v->used || v->rdonly || v->opened_ms == 0 ) continue;
			now = otm_ms();
			due = ( v->trimmed_ms == 0 ) ? v->opened_ms + CNF_TSFS_TRIM_FIRST_MS
						     : v->trimmed_ms + CNF_TSFS_TRIM_EVERY_MS;
			if ( now < due ) continue;
			if ( ts_trim_vol(v->no, TRIM_MIN_BLKS, FALSE, NULL) == E_NOSPT ) {
				v->opened_ms = 0;	/* the device takes none: not asked again while it is open */
			}
		}
	}
}

/* The volume opened: its passes counted from now, and the task made once */
LOCAL void trim_open( TSFSBLKVOL *v )
{
	T_CTSK	ct;

	v->opened_ms = otm_ms();
	if ( v->opened_ms == 0 ) v->opened_ms = 1;
	if ( __atomic_load_n(&trim_tsk, __ATOMIC_ACQUIRE) > 0 ) {
		return;
	}
	tk_loc_mtx(tsfsblk_mtxid, TMO_FEVR);
	if ( trim_tsk <= 0 ) {
		ct.exinf = NULL;
		ct.tskatr = TA_HLNG | TA_RNG0;
		ct.task = (FP)trimmer;
		ct.itskpri = CNF_MAX_TSKPRI;
		ct.stksz = 4096;
		trim_tsk = tk_cre_tsk(&ct);
		if ( trim_tsk > 0 ) {
			tk_sta_tsk(trim_tsk, 0);
		} else {
			trim_tsk = 0;
		}
	}
	tk_unl_mtx(tsfsblk_mtxid);
}

/* The volume closing: no pass begins, and the one at work stops before the close goes on */
LOCAL void trim_close( TSFSBLKVOL *v )
{
	tk_loc_mtx(tsfsblk_mtxid, TMO_FEVR);
	v->trim_stop = TRUE;
	tk_unl_mtx(tsfsblk_mtxid);
	while ( __atomic_load_n(&v->trimming, __ATOMIC_ACQUIRE) ) {
		tk_dly_tsk(10);
	}
	if ( v->untrimmed != NULL ) Kfree(v->untrimmed);
	v->untrimmed = NULL;
	v->untrimmed_n = 0;
}

/* One block is a run of one */
EXPORT ER ts_alloc_blk( ID vol, UD *p_blk )
{
	UD	start = 0, count = 0;
	ER	er;

	if ( p_blk == NULL ) {
		return E_ID;
	}
	er = ts_alloc_ext(vol, 1, &start, &count);
	if ( er >= E_OK ) {
		*p_blk = start;
	}

	return er;
}

EXPORT ER ts_free_blk( ID vol, UD blk )
{
	return ts_free_ext(vol, blk, 1);
}

/* ---------------------------------------------------------------- the common head */

EXPORT ER ts_blk_seal( ID vol, UB *buf, CONST char *magic, UD blk, UD owner )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL || buf == NULL || magic == NULL ) {
		return E_PAR;
	}
	hd_seal(&v->sb.vol_uuid, v->sb.journal_seq, buf, magic, blk, owner);
	return E_OK;
}

EXPORT ER ts_blk_check( ID vol, CONST UB *buf, CONST char *magic, UD blk )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL || buf == NULL || magic == NULL ) {
		return E_PAR;
	}
	if ( hd_good(&v->sb.vol_uuid, buf, magic, blk) ) {
		return E_OK;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	note_error(v, blk, TSFSBLK_ERR_CSUM);
	if ( !v->jrnl_on ) {
		(void)sb_write(v);
	}
	tk_unl_mtx(v->mtxid);
	return E_OBJ;
}

EXPORT void ts_blk_error( ID vol, UD blk, UW kind )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	note_error(v, blk, kind);
	if ( !v->jrnl_on ) {
		(void)sb_write(v);
	}
	tk_unl_mtx(v->mtxid);
}

/* ---------------------------------------------------------------- roots */

/*
 * Where the object index has its root, and how many blocks it takes.
 * The index itself lives in tsfsbtree.c; the superblock only holds the
 * two numbers, so that a volume can be opened without walking the tree.
 */
EXPORT ER ts_get_root_blk( ID vol, UD *p_root, UD *p_nodes )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( p_root != NULL ) *p_root = v->sb.objtbl_start;
	if ( p_nodes != NULL ) *p_nodes = v->sb.objtbl_blocks;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT ER ts_set_root_blk( ID vol, UD root, UD nodes )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	if ( root != 0 && root >= v->sb.total_blocks ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	/* Marking the superblock dirty costs a write, so it is only done
	   when something moved. The index says where its root is after
	   every insert, and almost every one leaves it where it was. */
	if ( v->sb.objtbl_start != root || v->sb.objtbl_blocks != nodes ) {
		v->sb.objtbl_start  = root;
		v->sb.objtbl_blocks = nodes;
		v->sb_dirty = TRUE;
	}
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT ER ts_get_gc_root_blk( ID vol, UD *p_root, UD *p_nodes )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( p_root != NULL ) *p_root = v->sb.gclist_start;
	if ( p_nodes != NULL ) *p_nodes = v->sb.gclist_blocks;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT ER ts_set_gc_root_blk( ID vol, UD root, UD nodes )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	if ( root != 0 && root >= v->sb.total_blocks ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->sb.gclist_start != root || v->sb.gclist_blocks != (UW)nodes ) {
		v->sb.gclist_start  = root;
		v->sb.gclist_blocks = (UW)nodes;
		v->sb_dirty = TRUE;
	}
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT ER ts_get_orphan_root_blk( ID vol, UD *p_root, UD *p_nodes )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( p_root != NULL ) *p_root = v->sb.orphan_start;
	if ( p_nodes != NULL ) *p_nodes = v->sb.orphan_blocks;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

EXPORT ER ts_set_orphan_root_blk( ID vol, UD root, UD nodes )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	if ( root != 0 && root >= v->sb.total_blocks ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->sb.orphan_start != root || v->sb.orphan_blocks != (UW)nodes ) {
		v->sb.orphan_start  = root;
		v->sb.orphan_blocks = (UW)nodes;
		v->sb_dirty = TRUE;
	}
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

/* ---------------------------------------------------------------- transactions */

/*
 * While this is on, the free maps, the group heads and the superblock
 * are not written where they belong: they wait for the record that
 * makes the open transaction real, and go into the log with everything
 * else.
 */
EXPORT ER ts_blk_jrnl( ID vol, BOOL on )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( on && !v->jrnl_on ) {
		/* Anything owed from before goes to the medium first. What
		   is held back after this belongs to the transaction alone,
		   so throwing it away throws away nothing else. */
		cache_flush(v);
	}
	v->jrnl_on = on;
	if ( !on ) {
		v->held_n = 0;
	}
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

/*
 * Throw the open transaction's changes away. What was held back goes,
 * the cache goes with it, and the superblock and the group heads are read
 * again from the medium: their counts followed the maps into a change
 * that is not happening.
 */
EXPORT ER ts_blk_jrnl_discard( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_TSFSBLK_SB	sb;
	UB		*buf;
	UD		n, sum = 0;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);

	v->jrnl_on = FALSE;
	v->held_n = 0;
	v->cache_dirty = FALSE;
	v->cache_blk = ~(UD)0;
	if ( v->nbusy > 0 ) {
		/* the runs the thrown away transaction freed are taken again */
		busy_drop(v, knl_jrnl_running(vol), ~(UD)0);
	}

	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf != NULL ) {
		if ( sb_load(VOL_ID(v), v->dd, &sb, buf) >= E_OK ) {
			/* what this run of the system knows stays */
			sb.mount_count = v->sb.mount_count;
			sb.mount_time = v->sb.mount_time;
			sb.state = v->sb.state;
			sb.generation = v->sb.generation;
			v->sb = sb;
			v->sb_dirty = FALSE;
		}
		for ( n = 0; n < v->sb.ag_count; n++ ) {
			if ( ag_load(v, n, buf) < E_OK ) {
				note_error(v, v->ag[n].first, TSFSBLK_ERR_CSUM);
			}
			sum += v->ag[n].free;
		}
		v->sb.free_blocks = sum;
		Kfree(buf);
	}
	v->hint = v->ag_first;
	if ( v->err_kind != 0 ) {
		(void)sb_write(v);
	}

	tk_unl_mtx(v->mtxid);

	return E_OK;
}

/*
 * Hand everything the open transaction changed about the maps, the
 * group heads and the superblock to the log. Called with no lock of this
 * volume held, because writing into the log goes back through the block
 * calls. The superblock goes to the copy the last write did not touch.
 */
EXPORT ER ts_blk_jrnl_flush( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	HELD		*held = NULL;
	UB		*agbuf = NULL, *sbbuf = NULL;
	UD		sbwhere = 0, n;
	INT		nb = 0, i;
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);

	/* whatever is still in the cache joins what was held back */
	er = map_evict(v);
	if ( er < E_OK ) {
		tk_unl_mtx(v->mtxid);
		return er;
	}
	/* the buffers stay the volume's; the table is copied, since it may grow meanwhile */
	if ( v->held_n > 0 ) {
		held = (HELD *)Kmalloc(sizeof(HELD) * (SZ)v->held_n);
		if ( held == NULL ) {
			tk_unl_mtx(v->mtxid);
			return E_NOMEM;
		}
	}
	for ( i = 0; i < v->held_n; i++ ) {
		v->ag[v->held[i].ag].crc[v->held[i].k] = ts_crc32c(v->held[i].buf, TSFSBLK_BLOCK_SIZE);
		held[nb++] = v->held[i];
	}
	v->held_n = 0;
	tk_unl_mtx(v->mtxid);

	for ( i = 0; i < nb && er >= E_OK; i++ ) {
		er = ts_jrnl_write(vol, held[i].blk, held[i].buf);
	}
	if ( held != NULL ) {
		Kfree(held);
	}

	/* the heads of the groups the maps belong to */
	agbuf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( agbuf == NULL ) {
		return E_NOMEM;
	}
	for ( n = 0; n < v->sb.ag_count && er >= E_OK; n++ ) {
		if ( !v->ag[n].dirty ) continue;
		tk_loc_mtx(v->mtxid, TMO_FEVR);
		ag_pack(v, n, agbuf);
		v->ag[n].dirty = FALSE;
		tk_unl_mtx(v->mtxid);
		er = ts_jrnl_write(vol, v->ag[n].first, agbuf);
	}
	Kfree(agbuf);

	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->sb_dirty ) {
		sbbuf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
		if ( sbbuf != NULL ) {
			err_merge(v);
			v->sb.generation++;
			sb_pack(&v->sb, sbbuf);
			sbwhere = v->sb.generation & 1;
			v->sb_dirty = FALSE;
		}
	}
	tk_unl_mtx(v->mtxid);
	if ( er >= E_OK && sbbuf != NULL ) {
		er = ts_jrnl_write(vol, sbwhere, sbbuf);
	}
	if ( sbbuf != NULL ) {
		Kfree(sbbuf);
	}

	return er;
}

EXPORT ER ts_get_jrnl_blk( ID vol, UD *p_start, UD *p_blocks, UD *p_seq )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( p_start != NULL )  *p_start  = v->sb.journal_start;
	if ( p_blocks != NULL ) *p_blocks = v->sb.journal_blocks;
	if ( p_seq != NULL )    *p_seq    = v->sb.journal_seq;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

/*
 * The journal area is fixed when the volume is made; what moves is the
 * number the next transaction takes. That number lives in the superblock
 * but is not worth a write of its own: it goes out with the next
 * superblock write, and the log's own records carry it meanwhile.
 */
EXPORT ER ts_set_jrnl_blk( ID vol, UD start, UD blocks, UD seq )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	if ( start != v->sb.journal_start || blocks != v->sb.journal_blocks ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->sb.journal_seq = seq;
	tk_unl_mtx(v->mtxid);

	return E_OK;
}

/* ---------------------------------------------------------------- data */

/* Whether a block is a group's head, spare superblock or free map */
LOCAL BOOL in_group_meta( TSFSBLKVOL *v, UD blk )
{
	INT	n = ag_of(v, blk);

	return (BOOL)( n >= 0 && blk < v->ag[n].first + ag_meta(&v->ag[n]) );
}

EXPORT ER ts_read_blk( ID vol, UD blk, void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( blk >= v->sb.total_blocks ) {
		return E_PAR;
	}
	/* A block of the volume's own bookkeeping may be newer in memory
	   than on the medium, and goes down first. Any other block is read
	   outside the volume's lock, so that readers do not wait on each
	   other; the journal and the cache keep their own. */
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	er = E_OK;
	if ( blk < 2 || blk < v->ag_first || in_group_meta(v, blk) ) {
		er = cache_flush(v);
	}
	tk_unl_mtx(v->mtxid);
	if ( er >= E_OK || v->rdonly ) {
		er = ( meta_read(vol, v->dd, blk, buf) >= E_OK ) ? E_OK : E_IO;
	}

	return er;
}

EXPORT ER ts_write_blk( ID vol, UD blk, CONST void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( blk >= v->sb.total_blocks ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		tk_unl_mtx(v->mtxid);
		return E_RONLY;
	}
	if ( v->cache_blk == blk ) {
		v->cache_blk = ~(UD)0;		/* the cached copy is stale now */
		v->cache_dirty = FALSE;
	}
	er = cache_flush(v);
	if ( er >= E_OK ) {
		if ( meta_write(vol, v->dd, blk, buf) < E_OK ) {
			note_error(v, blk, TSFSBLK_ERR_IO);
			er = E_IO;
		}
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

/* Whether any block of [blk, blk + n) is the volume's own bookkeeping */
LOCAL BOOL run_has_meta( TSFSBLKVOL *v, UD blk, UD n )
{
	UD	i;

	if ( blk < 2 || blk < v->ag_first ) {
		return TRUE;
	}
	for ( i = 0; i < n; i++ ) {
		if ( in_group_meta(v, blk + i) ) return TRUE;
	}
	return FALSE;
}

/* The blocks of a run read or written in one request of the volume's device: 0 when it did not say */
EXPORT UD ts_run_blocks( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	DEVIO		*d = ( v != NULL ) ? io_of(v->dd) : NULL;

	return ( d != NULL ) ? d->run : 0;
}

EXPORT ER ts_read_blks( ID vol, UD blk, UD n, void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		i;
	ER		er;

	if ( v == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( n == 0 || blk >= v->sb.total_blocks || n > v->sb.total_blocks - blk ) {
		return E_PAR;
	}
	if ( n == 1 || run_has_meta(v, blk, n) ) {
		for ( i = 0, er = E_OK; i < n && er >= E_OK; i++ ) {
			er = ts_read_blk(vol, blk + i, (UB *)buf + i * TSFSBLK_BLOCK_SIZE);
		}
		return er;
	}
	/* the cache holds only what the medium has, so the medium is read
	   whole when any block is not there; a committed copy the journal has
	   not put in place yet is newer, and is taken over what was read */
	if ( n <= BC_RUN_MAX && bc_vol(vol) != NULL ) {
		er = bc_run_read(v, blk, n, buf);
	} else {
		er = blks_read(v->dd, blk, n, buf);
	}
	if ( er < E_OK ) {
		return E_IO;
	}
	for ( i = 0; i < n; i++ ) {
		(void)knl_jrnl_peek(vol, blk + i, (UB *)buf + i * TSFSBLK_BLOCK_SIZE);
	}
	return E_OK;
}

EXPORT ER ts_write_blks( ID vol, UD blk, UD n, CONST void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UD		i;
	ER		er;

	if ( v == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( n == 0 || blk >= v->sb.total_blocks || n > v->sb.total_blocks - blk ) {
		return E_PAR;
	}
	if ( n == 1 || run_has_meta(v, blk, n) || v->cut ) {
		/* block by block: a pretended cut counts its writes one at a time */
		for ( i = 0, er = E_OK; i < n && er >= E_OK; i++ ) {
			er = ts_write_blk(vol, blk + i, (CONST UB *)buf + i * TSFSBLK_BLOCK_SIZE);
		}
		return er;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly ) {
		tk_unl_mtx(v->mtxid);
		return E_RONLY;
	}
	if ( v->cache_blk >= blk && v->cache_blk < blk + n ) {
		v->cache_blk = ~(UD)0;
		v->cache_dirty = FALSE;
	}
	er = cache_flush(v);
	if ( er >= E_OK ) {
		for ( i = 0; i < n; i++ ) {
			knl_jrnl_forget_blk(vol, blk + i);
		}
		v->writes += n;
		er = ( blks_write(v->dd, blk, n, buf) >= E_OK ) ? E_OK : E_IO;
		/* copies in the cache follow; the run itself is not kept there */
		for ( i = 0; i < n; i++ ) {
			bc_write(v, blk + i, (CONST UB *)buf + i * TSFSBLK_BLOCK_SIZE,
				 (BOOL)( er >= E_OK ), FALSE);
		}
		if ( er < E_OK ) note_error(v, blk, TSFSBLK_ERR_IO);
	}
	tk_unl_mtx(v->mtxid);
	return er;
}

EXPORT ER ts_sync_blk( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	(void)ts_jrnl_checkpoint(vol);		/* committed blocks in place */
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	er = cache_flush(v);
	if ( er >= E_OK ) {
		(void)dev_flush(v->dd);
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

EXPORT ER ts_flush_blk( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	er = dev_flush(v->dd);
	if ( er == E_NOSPT ) {
		if ( ( v->sb.state & TSFSBLK_ST_NOFLUSH ) == 0 ) {
			v->sb.state |= TSFSBLK_ST_NOFLUSH;
			v->sb_dirty = TRUE;
		}
		er = E_OK;			/* nothing more can be done */
	}
	tk_unl_mtx(v->mtxid);

	return er;
}

/* ---------------------------------------------------------------- for the journal */

EXPORT ER knl_tsfsblk_raw_read( ID vol, UD blk, void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL || buf == NULL || blk >= v->sb.total_blocks ) {
		return E_PAR;
	}
	return ( blk_read(v->dd, blk, buf) >= E_OK ) ? E_OK : E_IO;
}

EXPORT ER knl_tsfsblk_raw_write( ID vol, UD blk, CONST void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL || buf == NULL || blk >= v->sb.total_blocks ) {
		return E_PAR;
	}
	if ( v->rdonly ) {
		return E_RONLY;
	}
	return ( cached_write(vol, v->dd, blk, buf, FALSE) >= E_OK ) ? E_OK : E_IO;
}

EXPORT ER knl_tsfsblk_raw_writes_fua( ID vol, UD blk, UD n, CONST void *buf, BOOL *p_fua )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_DEVFUA	fw;
	SZ		asz;
	UD		i;
	ER		er;

	*p_fua = FALSE;
	if ( v == NULL || buf == NULL || n == 0 || blk >= v->sb.total_blocks
	  || n > v->sb.total_blocks - blk ) {
		return E_PAR;
	}
	if ( v->rdonly ) {
		return E_RONLY;
	}
	if ( v->cut || v->nofua ) {
		return knl_tsfsblk_raw_writes(vol, blk, n, buf);	/* a pretended cut counts each write */
	}
	fw.start = (D)( blk * TSFSBLK_SECT_PER_BLK );
	fw.buf = buf;
	fw.size = (SZ)( n * TSFSBLK_BLOCK_SIZE );
	v->writes += n;
	er = tk_swri_dev(v->dd, TDN_FUAWRITE, &fw, sizeof(fw), &asz);
	if ( er == E_PAR || er == E_NOSPT ) {
		v->nofua = TRUE;		/* the device cannot: written and flushed from now on */
		v->writes -= n;
		return knl_tsfsblk_raw_writes(vol, blk, n, buf);
	}
	er = ( er >= E_OK ) ? E_OK : E_IO;
	for ( i = 0; i < n; i++ ) {
		bc_write(v, blk + i, (CONST UB *)buf + i * TSFSBLK_BLOCK_SIZE, (BOOL)( er >= E_OK ), FALSE);
	}
	if ( er < E_OK ) {
		note_error(v, blk, TSFSBLK_ERR_IO);
	} else {
		*p_fua = TRUE;
	}
	return er;
}

/*
 * Blocks laid out one after another, written in one request. After a
 * pretended cut in the power the writes are counted one at a time, as
 * the cut counts them.
 */
EXPORT ER knl_tsfsblk_raw_writes( ID vol, UD blk, UD n, CONST void *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	CONST UB	*b = (CONST UB *)buf;
	UD		i;
	ER		er = E_OK;

	if ( v == NULL || buf == NULL || n == 0 || blk >= v->sb.total_blocks
	  || n > v->sb.total_blocks - blk ) {
		return E_PAR;
	}
	if ( v->rdonly ) {
		return E_RONLY;
	}
	if ( n == 1 || v->cut ) {
		for ( i = 0; i < n && er >= E_OK; i++ ) {
			er = ( cached_write(vol, v->dd, blk + i, b + i * TSFSBLK_BLOCK_SIZE, FALSE) >= E_OK )
				? E_OK : E_IO;
		}
		return er;
	}
	v->writes += n;
	er = ( blks_write(v->dd, blk, n, buf) >= E_OK ) ? E_OK : E_IO;
	for ( i = 0; i < n; i++ ) {
		bc_write(v, blk + i, b + i * TSFSBLK_BLOCK_SIZE, (BOOL)( er >= E_OK ), FALSE);
	}
	return er;
}

/*
 * The log could not be written: the volume stops writing. Called from
 * inside the log's locks, where the volume's lock may be held by the
 * caller or by another task waiting on the log; the error is noted, and
 * the superblock written with it when the volume closes.
 */
EXPORT void knl_tsfsblk_stop( ID vol, UD blk )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return;
	}
	if ( tk_loc_mtx(v->mtxid, TMO_POL) == E_OK ) {
		note_error(v, blk, TSFSBLK_ERR_IO);
		tk_unl_mtx(v->mtxid);
	} else {
		note_error(v, blk, TSFSBLK_ERR_IO);
	}
}

EXPORT ER ts_cut_blk( ID vol, UD after, UD *p_writes )
{
	TSFSBLKVOL	*v = bc_vol(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	if ( p_writes != NULL ) {
		*p_writes = v->writes;
	}
	v->writes = 0;
	v->cut = (BOOL)( after > 0 );
	v->cut_after = after;
	tk_unl_mtx(v->bc_mtx);
	return E_OK;
}

/* ---------------------------------------------------------------- the patrol */

LOCAL void scrub_bad( T_TSFSSCRUB *pk, UD blk )
{
	pk->bad++;
	if ( pk->first_bad == 0 ) {
		pk->first_bad = blk;
	}
}

EXPORT ER ts_scrub_one_blk( ID vol, UD blk, CONST char *magic, T_TSFSSCRUB *pk )
{
	TSFSBLKVOL	*v = vol_of(vol);
	UB		*buf;
	ER		er;

	if ( v == NULL || pk == NULL || magic == NULL ) {
		return E_ID;
	}
	if ( blk >= v->sb.total_blocks ) {
		return E_PAR;
	}
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	pk->checked++;
	er = blk_read(v->dd, blk, buf);		/* the medium, past every cache */
	if ( er < E_OK ) {
		ts_blk_error(vol, blk, TSFSBLK_ERR_IO);
		scrub_bad(pk, blk);
	} else if ( ts_blk_check(vol, buf, magic, blk) < E_OK ) {
		scrub_bad(pk, blk);		/* the check has stopped the volume */
	}
	Kfree(buf);
	return E_OK;
}

/*
 * The block layer's own blocks. The journal is put in place and every
 * map and head written first, so that what is on the medium is what the
 * volume holds; the caller keeps writers away meanwhile.
 */
EXPORT ER ts_scrub_blk( ID vol, T_TSFSSCRUB *pk )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_TSFSBLK_SB	s;
	UB		*buf, *good;
	UD		n, k, blk;
	INT		c;
	ER		er;

	if ( v == NULL || pk == NULL ) {
		return E_ID;
	}
	er = ts_sync_blk(vol);
	if ( er < E_OK && !v->rdonly ) {
		return er;
	}
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	good = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL || good == NULL ) {
		if ( buf != NULL ) Kfree(buf);
		if ( good != NULL ) Kfree(good);
		return E_NOMEM;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);

	/* the two superblocks: one gone bad is written again from memory */
	for ( c = 0; c < 2; c++ ) {
		pk->checked++;
		if ( blk_read(v->dd, (UD)c, buf) >= E_OK && sb_unpack(buf, &s) >= E_OK ) {
			continue;
		}
		scrub_bad(pk, (UD)c);
		if ( !v->rdonly ) {
			/* each write goes to the copy the last did not touch */
			if ( sb_write(v) >= E_OK && ( v->sb.generation & 1 ) != (UD)c ) {
				(void)sb_write(v);
			}
			pk->repaired++;
		}
	}
	sb_pack(&v->sb, good);

	for ( n = 0; n < v->sb.ag_count; n++ ) {
		TSFSAG	*a = &v->ag[n];

		/* the spare superblock */
		if ( a->spare ) {
			blk = a->first + 1;
			pk->checked++;
			if ( blk_read(v->dd, blk, buf) < E_OK || sb_unpack(buf, &s) < E_OK ) {
				scrub_bad(pk, blk);
				if ( !v->rdonly && blk_write(v->dd, blk, good) >= E_OK ) {
					pk->repaired++;
				}
			}
		}
		/* the head, against the one in memory */
		pk->checked++;
		if ( blk_read(v->dd, a->first, buf) < E_OK
		  || !hd_good(&v->sb.vol_uuid, buf, TSFSBLK_MAGIC_AGH, a->first)
		  || ts_get_le64(buf + AG_NO) != n || ts_get_le64(buf + AG_FIRST) != a->first ) {
			scrub_bad(pk, a->first);
			if ( !v->rdonly ) {
				ag_pack(v, n, buf);
				if ( meta_write(vol, v->dd, a->first, buf) >= E_OK ) {
					pk->repaired++;
				}
			}
		}
		/* the maps, against the checksums the head keeps */
		for ( k = 0; k < a->map_blocks; k++ ) {
			blk = a->map_first + k;
			pk->checked++;
			if ( blk_read(v->dd, blk, buf) < E_OK
			  || ts_crc32c(buf, TSFSBLK_BLOCK_SIZE) != a->crc[k] ) {
				scrub_bad(pk, blk);
				note_error(v, blk, TSFSBLK_ERR_CSUM);
			}
		}
	}
	if ( v->sb_dirty && !v->rdonly ) {
		(void)cache_flush(v);
	}
	tk_unl_mtx(v->mtxid);
	Kfree(buf);
	Kfree(good);
	return E_OK;
}

EXPORT ER ts_cache_blk( ID vol, T_TSFSBLK_CACHE *pk_cache )
{
	TSFSBLKVOL	*v = bc_vol(vol);

	if ( v == NULL || pk_cache == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->bc_mtx, TMO_FEVR);
	pk_cache->blocks = v->bc_n;
	pk_cache->max = BC_MAX;
	pk_cache->hits = v->bc_hits;
	pk_cache->misses = v->bc_misses;
	pk_cache->shrunk = v->bc_shrunk;
	{
		DEVIO	*d = io_of(v->dd);

		pk_cache->reads = ( d != NULL ) ? d->rd : 0;
		pk_cache->writes = ( d != NULL ) ? d->wr : 0;
		pk_cache->flushes = ( d != NULL ) ? d->fl : 0;
	}
	tk_unl_mtx(v->bc_mtx);
	return E_OK;
}

EXPORT ER knl_tsfsblk_raw_flush( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL ) {
		return E_PAR;
	}
	er = dev_flush(v->dd);
	return ( er == E_NOSPT ) ? E_OK : er;
}

/* ---------------------------------------------------------------- the check of a whole volume */

/*
 * The common head looked at as ts_blk_check looks at it, but nothing is
 * recorded: the check of a volume finds damage to report it, and only
 * the repair decides what becomes of the volume.
 */
EXPORT ER ts_blk_good( ID vol, CONST UB *buf, CONST char *magic, UD blk )
{
	TSFSBLKVOL	*v = vol_of(vol);

	if ( v == NULL || buf == NULL || magic == NULL ) {
		return E_PAR;
	}
	return hd_good(&v->sb.vol_uuid, buf, magic, blk) ? E_OK : E_OBJ;
}

EXPORT ER ts_blk_group( ID vol, UD n, T_TSFSAGREF *pk )
{
	TSFSBLKVOL	*v = vol_of(vol);
	TSFSAG		*a;

	if ( v == NULL || pk == NULL ) {
		return E_ID;
	}
	if ( n >= v->sb.ag_count ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	a = &v->ag[n];
	pk->first = a->first;
	pk->len = a->len;
	pk->meta = ag_meta(a);
	pk->free = a->free;
	pk->map_first = a->map_first;
	pk->map_blocks = a->map_blocks;
	pk->spare = a->spare;
	tk_unl_mtx(v->mtxid);
	return E_OK;
}

/* Map block `k` of group `n` as the volume holds it now, or E_OBJ when its checksum is not the head's */
LOCAL ER map_copy( TSFSBLKVOL *v, UD n, UW k, UB *buf )
{
	UD	mapblk = v->ag[n].map_first + k;
	INT	i;

	if ( v->cache_blk == mapblk ) {
		knl_memcpy(buf, v->cache, TSFSBLK_BLOCK_SIZE);
		return E_OK;
	}
	i = held_of(v, mapblk);
	if ( i >= 0 ) {
		knl_memcpy(buf, v->held[i].buf, TSFSBLK_BLOCK_SIZE);
		return E_OK;
	}
	if ( meta_read(VOL_ID(v), v->dd, mapblk, buf) < E_OK ) {
		return E_IO;
	}
	return ( ts_crc32c(buf, TSFSBLK_BLOCK_SIZE) == v->ag[n].crc[k] ) ? E_OK : E_OBJ;
}

EXPORT ER ts_blk_map( ID vol, UD n, UW k, UB *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( n >= v->sb.ag_count || k >= v->ag[n].map_blocks ) {
		return E_PAR;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	er = map_copy(v, n, k, buf);
	tk_unl_mtx(v->mtxid);
	return er;
}

/* The free blocks of group `n` its map shows, or -1 when a map block of it cannot be used */
LOCAL D map_free( TSFSBLKVOL *v, UD n, UB *buf )
{
	TSFSAG	*a = &v->ag[n];
	UD	off, lo = ag_meta(a), cnt = 0;
	UW	k;

	for ( k = 0; k < a->map_blocks; k++ ) {
		if ( map_copy(v, n, k, buf) < E_OK ) {
			return -1;
		}
		for ( off = (UD)k * BITS_PER_MAP; off < (UD)( k + 1 ) * BITS_PER_MAP && off < a->len; off++ ) {
			if ( off >= lo && ( buf[( off % BITS_PER_MAP ) / 8] & ( 1 << ( off % 8 ) ) ) == 0 ) {
				cnt++;
			}
		}
	}
	return (D)cnt;
}

/*
 * A map block put back whole, made by the check of the volume from the
 * blocks it found in use: it goes where any changed map block goes (into
 * the open transaction, or to its place with its group head), and its
 * checksum and the group's count of free blocks follow it.
 */
EXPORT ER ts_blk_map_put( ID vol, UD n, UW k, CONST UB *buf )
{
	TSFSBLKVOL	*v = vol_of(vol);
	TSFSAG		*a;
	UB		*tmp;
	D		f;
	ER		er;

	if ( v == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( n >= v->sb.ag_count || k >= v->ag[n].map_blocks ) {
		return E_PAR;
	}
	tmp = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( tmp == NULL ) {
		return E_NOMEM;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	a = &v->ag[n];
	if ( v->rdonly ) {
		er = E_RONLY;
	} else {
		/* what the cache holds of another block goes first; the bad one is not read */
		er = ( v->cache_blk == a->map_first + k ) ? E_OK : map_evict(v);
	}
	if ( er >= E_OK ) {
		knl_memcpy(v->cache, buf, TSFSBLK_BLOCK_SIZE);
		v->cache_blk = a->map_first + k;
		v->cache_ag = n;
		v->cache_k = k;
		v->cache_dirty = TRUE;
		er = map_evict(v);		/* the checksum into the head */
	}
	if ( er >= E_OK ) {
		f = map_free(v, n, tmp);
		if ( f >= 0 ) {
			v->sb.free_blocks = v->sb.free_blocks - a->free + (UD)f;
			a->free = (UD)f;
		}
		a->dirty = TRUE;
		v->sb_dirty = TRUE;
		if ( !v->jrnl_on ) er = cache_flush(v);
	}
	tk_unl_mtx(v->mtxid);
	Kfree(tmp);
	return er;
}

/*
 * What the block layer keeps of itself, read from the medium and looked
 * at without writing: both superblocks and the spares, each group head
 * against the one in memory, each map against the checksum its head
 * keeps, and each group's count of free blocks against its map. The
 * journal is put in place first, so that the medium holds what the
 * volume does.
 */
/*
 * The fields of the superblock kept for later features that are not 0:
 * none of those features is known, so each has to be (version 6)
 */
LOCAL UD rsv_count( CONST T_TSFSBLK_SB *sb )
{
	TS_UUID	nil;
	UD	n = 0;

	knl_memset(&nil, 0, sizeof(nil));
	n += ( sb->csum_root != 0 ) + ( sb->csum_nodes != 0 ) + ( sb->refc_root != 0 )
	   + ( sb->refc_nodes != 0 ) + ( sb->back_root != 0 ) + ( sb->back_nodes != 0 )
	   + ( ts_uuid_cmp(&sb->usage_uuid, &nil) != 0 ) + ( sb->resv_blocks != 0 );
	return n;
}

LOCAL void rsv_clear( T_TSFSBLK_SB *sb )
{
	sb->csum_root = sb->csum_nodes = 0;
	sb->refc_root = sb->refc_nodes = 0;
	sb->back_root = sb->back_nodes = 0;
	knl_memset(&sb->usage_uuid, 0, sizeof(sb->usage_uuid));
	sb->resv_blocks = 0;
}

EXPORT ER ts_blk_inspect( ID vol, T_TSFSBLKINSP *pk )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_TSFSBLK_SB	s;
	UB		*buf;
	UD		n, k, blk;
	D		f;
	INT		c;

	if ( v == NULL || pk == NULL ) {
		return E_ID;
	}
	knl_memset(pk, 0, sizeof(*pk));
	(void)ts_sync_blk(vol);
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	for ( c = 0; c < 2; c++ ) {
		if ( blk_read(v->dd, (UD)c, buf) < E_OK || sb_unpack(buf, &s) < E_OK
		  || ts_uuid_cmp(&s.vol_uuid, &v->sb.vol_uuid) != 0 ) {
			if ( pk->sb_bad++ == 0 ) pk->sb_first = (UD)c;
		}
	}
	for ( n = 0; n < v->sb.ag_count; n++ ) {
		TSFSAG	*a = &v->ag[n];

		if ( a->spare ) {
			blk = a->first + 1;
			if ( blk_read(v->dd, blk, buf) < E_OK || sb_unpack(buf, &s) < E_OK
			  || ts_uuid_cmp(&s.vol_uuid, &v->sb.vol_uuid) != 0 ) {
				if ( pk->sb_bad++ == 0 ) pk->sb_first = blk;
			}
		}
		if ( blk_read(v->dd, a->first, buf) < E_OK
		  || !hd_good(&v->sb.vol_uuid, buf, TSFSBLK_MAGIC_AGH, a->first)
		  || ts_get_le64(buf + AG_NO) != n || ts_get_le64(buf + AG_FIRST) != a->first
		  || ts_get_le64(buf + AG_LEN) != a->len || ts_get_le64(buf + AG_MAPFIRST) != a->map_first ) {
			if ( pk->head_bad++ == 0 ) pk->head_first = a->first;
		}
		for ( k = 0; k < a->map_blocks; k++ ) {
			blk = a->map_first + k;
			if ( blk_read(v->dd, blk, buf) < E_OK || ts_crc32c(buf, TSFSBLK_BLOCK_SIZE) != a->crc[k] ) {
				if ( pk->map_bad++ == 0 ) pk->map_first = blk;
			}
		}
		f = map_free(v, n, buf);
		if ( f >= 0 && (UD)f != a->free ) {
			if ( pk->count_bad++ == 0 ) pk->count_first = n;
		}
	}
	pk->error = (BOOL)( ( v->sb.state & TSFSBLK_ST_ERROR ) != 0 || v->err_kind != 0 );
	pk->rdonly = v->rdonly;
	pk->rsv_bad = rsv_count(&v->sb);
	tk_unl_mtx(v->mtxid);
	Kfree(buf);
	return E_OK;
}

/*
 * What ts_blk_inspect finds that the volume can put right from what it
 * holds in memory: a superblock copy or a spare written again, a group
 * head written again, and each group's count of free blocks taken from
 * its map. A map that does not match its head is left alone. Answers
 * how many were put right.
 */
EXPORT ER ts_blk_mend( ID vol, UD *p_mended )
{
	TSFSBLKVOL	*v = vol_of(vol);
	T_TSFSBLK_SB	s;
	UB		*buf, *good;
	UD		n, blk, sum = 0, mended = 0;
	D		f;
	INT		c;
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	(void)ts_sync_blk(vol);
	buf = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	good = (UB *)Kmalloc(TSFSBLK_BLOCK_SIZE);
	if ( buf == NULL || good == NULL ) {
		if ( buf != NULL ) Kfree(buf);
		if ( good != NULL ) Kfree(good);
		return E_NOMEM;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( v->rdonly || v->jrnl_on ) {
		er = v->rdonly ? E_RONLY : E_BUSY;
		goto exit;
	}
	for ( n = 0; n < v->sb.ag_count; n++ ) {
		TSFSAG	*a = &v->ag[n];

		f = map_free(v, n, buf);
		if ( f >= 0 && (UD)f != a->free ) {
			a->free = (UD)f;
			a->dirty = TRUE;
			mended++;
		}
		sum += a->free;
		if ( blk_read(v->dd, a->first, buf) < E_OK
		  || !hd_good(&v->sb.vol_uuid, buf, TSFSBLK_MAGIC_AGH, a->first)
		  || ts_get_le64(buf + AG_NO) != n || ts_get_le64(buf + AG_FIRST) != a->first ) {
			a->dirty = TRUE;
			mended++;
		}
	}
	if ( v->sb.free_blocks != sum ) {
		v->sb.free_blocks = sum;
		v->sb_dirty = TRUE;
	}
	if ( rsv_count(&v->sb) > 0 ) {
		rsv_clear(&v->sb);		/* no feature that uses them is known */
		v->sb_dirty = TRUE;
		mended++;
	}
	er = cache_flush(v);

	/* the superblocks after the heads, each from memory */
	for ( c = 0; c < 2 && er >= E_OK; c++ ) {
		if ( blk_read(v->dd, (UD)c, buf) >= E_OK && sb_unpack(buf, &s) >= E_OK
		  && ts_uuid_cmp(&s.vol_uuid, &v->sb.vol_uuid) == 0 ) {
			continue;
		}
		if ( sb_write(v) >= E_OK && ( v->sb.generation & 1 ) != (UD)c ) {
			(void)sb_write(v);
		}
		mended++;
	}
	sb_pack(&v->sb, good);
	for ( n = 0; n < v->sb.ag_count && er >= E_OK; n++ ) {
		if ( !v->ag[n].spare ) continue;
		blk = v->ag[n].first + 1;
		if ( blk_read(v->dd, blk, buf) >= E_OK && sb_unpack(buf, &s) >= E_OK
		  && ts_uuid_cmp(&s.vol_uuid, &v->sb.vol_uuid) == 0 ) {
			continue;
		}
		if ( blk_write(v->dd, blk, good) >= E_OK ) {
			mended++;
		}
	}

    exit:
	tk_unl_mtx(v->mtxid);
	Kfree(buf);
	Kfree(good);
	if ( p_mended != NULL ) {
		*p_mended = mended;
	}
	return er;
}

LOCAL BOOL held_read_only( TSFSBLKVOL *v );

/*
 * A volume opened with an error recorded was not replayed: what its log
 * holds is put back now and the volume read again as it leaves it, so
 * that a check sees what a mount without the error would. Only for a
 * volume nothing else has open.
 */
EXPORT ER ts_blk_replay( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( knl_jrnl_ready(vol) ) {
		return E_OK;
	}
	/* the log is put in place past the read-only state the error set */
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->rdonly = FALSE;
	tk_unl_mtx(v->mtxid);
	er = ts_jrnl_replay(vol);
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( er >= E_OK ) {
		v->cache_blk = ~(UD)0;		/* the map block held is from before */
		v->cache_dirty = FALSE;
		er = vol_load(v);
	}
	v->rdonly = held_read_only(v);
	tk_unl_mtx(v->mtxid);
	return er;
}

/* Whether the volume's error, or a feature it does not know, keeps it from writing */
LOCAL BOOL held_read_only( TSFSBLKVOL *v )
{
	return (BOOL)( ( v->sb.state & TSFSBLK_ST_ERROR ) != 0 || v->err_kind != 0
		    || ( v->sb.ro_compat & ~KNOWN_ROCOMPAT ) != 0 );
}

/*
 * A volume an error stopped writing, let write again while it is
 * repaired (on), and stopped again afterwards if the error is still
 * there (off). A feature this code does not know keeps it read only.
 */
EXPORT ER ts_blk_writable( ID vol, BOOL on )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( ( v->sb.ro_compat & ~KNOWN_ROCOMPAT ) != 0 ) {
		er = E_NOSPT;
	} else if ( on ) {
		v->rdonly = FALSE;
	} else {
		v->rdonly = held_read_only(v);
	}
	tk_unl_mtx(v->mtxid);
	return er;
}

/*
 * The volume found whole by a check: the error it recorded is cleared,
 * the time of the check kept, and it writes again.
 */
EXPORT ER ts_blk_checked( ID vol )
{
	TSFSBLKVOL	*v = vol_of(vol);
	ER		er = E_OK;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->err_kind = 0;
	v->err_first = v->err_last = v->err_blk = 0;
	v->sb.state &= (UW)~TSFSBLK_ST_ERROR;
	v->sb.err_kind = 0;
	v->sb.err_first = v->sb.err_last = v->sb.err_blk = 0;
	v->sb.fsck_time = (UD)now_time();
	v->rdonly = held_read_only(v);
	v->sb_dirty = TRUE;
	if ( !v->jrnl_on && !v->rdonly ) {
		er = sb_write(v);
	}
	tk_unl_mtx(v->mtxid);
	return er;
}
