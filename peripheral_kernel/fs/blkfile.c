/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	blkfile.c
 *	A medium put in as a block device file (design 5.10.18, 7.2.7)
 *
 *	The device object of a USB disk ("uda") or of an SD card that can be
 *	taken out ("sda"), or of one of their partitions ("uda0"), opened
 *	through /dev as a file (objfs.c hands the open here): what dd,
 *	cmp and a program that writes an image over a medium use, as Linux's
 *	/dev/sdX. The rule of which disks may be so used is the one
 *	イメージ書込み keeps to (knl_blk_medium, shared with
 *	application/mediawr/mediawr.c): never a disk inside the machine,
 *	never the disk the system runs from.
 *
 *	Only an administrator opens one: the blocks get round the protection
 *	of whatever volume is on them. Opened to read, the unit named is
 *	opened to read. Opened to write, the whole disk is opened alone
 *	(TD_EXCL), so that nothing else has it open meanwhile and no volume
 *	of it is mounted while the file is open; a medium a volume of which
 *	is attached or mounted is refused (EBUSY), as is one that will not
 *	be written (EROFS). A partition opened to write is reached through
 *	the whole disk, from its first sector as the partition table says.
 *
 *	Reads and writes go to the device in whole sectors at the file's
 *	offset: a piece that starts or ends within a sector has the sector
 *	read first and written back with the bytes changed. The bytes pass
 *	through a buffer of the kernel's, never the caller's memory itself,
 *	which the driver's task cannot reach. stat tells FS_IFBLK and the
 *	bytes of the unit; ioctl takes FS_IOC_BLKSIZE, FS_IOC_BLKSSZ and
 *	FS_IOC_BLKFLUSH; fsync empties the device's cache (TDN_FLUSH).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/blk.h>
#include <ts/tsfsblk.h>
#include <ts/dlog.h>
#include "../obj/obj.h"

#define BF_PIECE	( 64 * 1024 )		/* bytes through the kernel's buffer at once */
#define BF_NAME		( L_DEVNM + 4 )		/* a T-Kernel device's name and a subunit's number */

/* An open block device file (T_FILE.obj) */
typedef struct {
	ID	dd;			/* what is read and written: the unit, or the whole disk opened alone */
	D	start;			/* the unit's first sector on dd */
	UD	nsect;			/* its sectors */
	UW	ssz;			/* bytes of a sector */
	BOOL	wr;			/* opened to write */
	TS_UUID	u;			/* the device object it was opened by */
	UB	name[BF_NAME];		/* "uda", "uda0" */
} BLKF;

#define BF(f)		( (BLKF *)(f)->obj )

LOCAL BOOL same( CONST UB *a, CONST UB *b )
{
	while ( *a != 0 && *a == *b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == *b );
}

LOCAL BOOL starts( CONST UB *a, CONST char *b )
{
	while ( *b != 0 ) {
		if ( *a++ != (UB)*b++ ) return FALSE;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- the rule of the media */

EXPORT void knl_blk_disk_of( UB *out, INT max, CONST UB *dev )
{
	INT	n = 0;

	while ( dev != NULL && dev[n] != 0 && n < max - 1 ) {
		out[n] = dev[n];
		n++;
	}
	while ( n > 0 && out[n - 1] >= '0' && out[n - 1] <= '9' ) n--;
	out[n] = 0;
}

EXPORT BOOL knl_blk_is_disk( CONST UB *nm, CONST char *stem )
{
	INT	i = 0, k;

	while ( stem[i] != 0 ) {
		if ( nm[i] != (UB)stem[i] ) return FALSE;
		i++;
	}
	if ( nm[i] == 0 ) return FALSE;
	for ( k = i; k < L_DEVNM && nm[k] != 0; k++ ) {
		if ( nm[k] < 'a' || nm[k] > 'z' ) return FALSE;
	}
	return (BOOL)( k < L_DEVNM || nm[k] == 0 );
}

/* The partition's device of the disk: its name and the subunit's number less one */
LOCAL void part_name( UB *out, CONST UB *disk, INT unit )
{
	INT	n = 0, k = 0;
	char	t[8];

	while ( disk[n] != 0 && n < L_DEVNM ) {
		out[n] = disk[n];
		n++;
	}
	do {
		t[k++] = (char)( '0' + unit % 10 );
		unit /= 10;
	} while ( unit > 0 && k < 3 );
	while ( k > 0 ) out[n++] = (UB)t[--k];
	out[n] = 0;
}

/*
 * Whether a mount or a volume of objects is on the disk; in *p_sys
 * whether it is the system's: the system volume's disk, or a mount
 * outside FS_MEDIA_DIR (a disk the machine started from)
 */
LOCAL BOOL disk_used( CONST UB *disk, INT nsub, BOOL *p_sys )
{
	T_FSMNT	*mt;
	UB	d[BF_NAME], p[BF_NAME];
	INT	i, n;
	BOOL	used = FALSE;

	*p_sys = FALSE;
	knl_blk_disk_of(d, (INT)sizeof(d), (CONST UB *)CNF_OB_SYSVOL);
	if ( d[0] != 0 && same(d, disk) ) {
		*p_sys = TRUE;
		return TRUE;
	}
	n = fs_mounts(NULL, 0);
	if ( n > 0 ) {
		mt = (T_FSMNT *)Kmalloc(sizeof(T_FSMNT) * (SZ)( n + 4 ));
		if ( mt == NULL ) {
			*p_sys = TRUE;		/* not known: taken as the system's */
			return TRUE;
		}
		n = fs_mounts(mt, n + 4);
		for ( i = 0; i < n; i++ ) {
			if ( mt[i].dev[0] == 0 ) continue;
			knl_blk_disk_of(d, (INT)sizeof(d), mt[i].dev);
			if ( !same(d, disk) ) continue;
			used = TRUE;
			if ( !starts(mt[i].path, FS_MEDIA_DIR "/") ) *p_sys = TRUE;
		}
		Kfree(mt);
	}
	if ( ts_vol_blk_of((CONST char *)disk) > 0 ) used = TRUE;
	for ( i = 0; i < nsub && !used; i++ ) {
		part_name(p, disk, i);
		if ( ts_vol_blk_of((CONST char *)p) > 0 ) used = TRUE;
	}
	return used;
}

EXPORT ER knl_blk_medium( CONST UB *disk, T_BLKMEDIUM *m )
{
	DiskInfo	info;
	T_RDEV		rd;
	BOOL		sys;
	SZ		asz;
	ID		dd;

	knl_memset(m, 0, sizeof(*m));
	m->usb = knl_blk_is_disk(disk, "ud");
	if ( !m->usb && !knl_blk_is_disk(disk, "sd") ) {
		/* the disks inside are looked at no further, whatever they hold */
		disk_used(disk, 0, &sys);
		if ( sys ) {
			DLOG(FS, (UB *)"blk: %s: the system's disk\n", disk);
			return E_OACV;
		}
		DLOG(FS, (UB *)"blk: %s: not a medium put in\n", disk);
		return E_NOSPT;
	}
	if ( tk_ref_dev(disk, &rd) < E_OK ) {
		return E_NOEXS;
	}
	m->nsub = rd.nsub;
	m->busy = disk_used(disk, m->nsub, &sys);
	if ( sys ) {
		DLOG(FS, (UB *)"blk: %s: the system's disk\n", disk);
		return E_OACV;
	}
	dd = tk_opn_dev(disk, TD_READ);
	if ( dd < E_OK ) {
		return E_NOEXS;
	}
	if ( tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asz) < E_OK || info.blocksize != BLK_SECTOR_SIZE
	  || info.blockcont_d <= 0 ) {
		tk_cls_dev(dd, 0);
		DLOG(FS, (UB *)"blk: %s: no medium of 512 byte sectors\n", disk);
		return E_NOMDA;
	}
	if ( !m->usb && !info.removable ) {
		tk_cls_dev(dd, 0);
		DLOG(FS, (UB *)"blk: %s: not a medium put in\n", disk);
		return E_NOSPT;
	}
	m->nsect = (UD)info.blockcont_d;
	m->protect = (BOOL)( info.protect != 0 );
	if ( tk_srea_dev(dd, TDN_DISKNAME, m->product, sizeof(m->product), &asz) < E_OK ) m->product[0] = 0;
	m->product[sizeof(m->product) - 1] = 0;
	tk_cls_dev(dd, 0);
	return E_OK;
}

/* ---------------------------------------------------------------- opening */

/* The subunit a device's name names, 0 for the whole disk ("uda0" is subunit 1) */
LOCAL INT unit_of( CONST UB *name )
{
	INT	i = 0, v = 0;

	while ( name[i] != 0 && ( name[i] < '0' || name[i] > '9' ) ) i++;
	if ( name[i] == 0 ) return 0;
	while ( name[i] >= '0' && name[i] <= '9' ) v = v * 10 + ( name[i++] - '0' );
	return v + 1;
}

/* Sectors of the whole disk opened, for the partition table's reading */
LOCAL ER whole_read( void *exinf, UD start, UD nsect, void *buf )
{
	SZ	asz;
	ER	er = tk_srea_dev_d(*(ID *)exinf, (D)start, buf, (SZ)nsect * BLK_SECTOR_SIZE, &asz);

	return ( er < E_OK ) ? er : E_OK;
}

/* Where the partition at unit (from 1) lies on the whole disk dd of nsect sectors */
LOCAL ER part_range( ID dd, UD nsect, INT unit, D *p_start, UD *p_nsect )
{
	T_PARTTBL	*t = (T_PARTTBL *)Kmalloc(sizeof(T_PARTTBL));
	ER		er = EX_NOENT;

	if ( t == NULL ) return EX_NOMEM;
	knl_memset(t, 0, sizeof(*t));
	if ( knl_read_parttbl(whole_read, &dd, nsect, t) >= 0 && unit >= 1 && unit <= t->n
	  && t->part[unit - 1].valid && t->part[unit - 1].start + t->part[unit - 1].nsect <= nsect ) {
		*p_start = (D)t->part[unit - 1].start;
		*p_nsect = t->part[unit - 1].nsect;
		er = EX_OK;
	}
	Kfree(t);
	return er;
}

EXPORT ER knl_blkfile_open( CONST TS_UUID *u, UINT oflags, T_FILE *f )
{
	T_BLKMEDIUM	m;
	DiskInfo	info;
	BLKF		*b;
	UB		name[BF_NAME], disk[BF_NAME];
	BOOL		wr = (BOOL)( ( oflags & O_ACCMODE ) != O_RDONLY );
	SZ		asz;
	ID		dd;
	INT		unit;
	ER		er;

	if ( knl_obdev_disk_name(u, name, (INT)sizeof(name)) < E_OK ) {
		return EX_NOENT;
	}
	if ( !knl_ob_is_admin(knl_ob_crd_of(ts_get_pid())) ) {
		return EX_ACCES;
	}
	if ( ( oflags & O_DIRECTORY ) != 0 ) {
		return EX_NOTDIR;
	}
	knl_blk_disk_of(disk, (INT)sizeof(disk), name);
	er = knl_blk_medium(disk, &m);
	if ( er == E_OACV || er == E_NOSPT ) {
		DLOG(FS, (UB *)"blk: %s refused (%d)\n", name, (INT)er);
		return EX_ACCES;
	}
	if ( er < E_OK ) {
		return EX_NXIO;			/* no medium in it */
	}
	if ( wr && m.protect ) {
		return EX_ROFS;
	}
	if ( wr && m.busy ) {
		DLOG(FS, (UB *)"blk: %s in use\n", name);
		return EX_BUSY;
	}
	b = (BLKF *)Kcalloc(1, sizeof(BLKF));
	if ( b == NULL ) {
		return EX_NOMEM;
	}
	unit = unit_of(name);
	dd = tk_opn_dev(wr ? disk : name, wr ? ( TD_UPDATE | TD_EXCL ) : TD_READ);
	if ( dd < E_OK ) {
		Kfree(b);
		return ( dd == E_BUSY ) ? EX_BUSY : EX_NXIO;
	}
	if ( tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asz) < E_OK || info.blocksize <= 0
	  || info.blockcont_d <= 0 ) {
		tk_cls_dev(dd, 0);
		Kfree(b);
		return EX_NXIO;
	}
	b->dd = dd;
	b->ssz = (UW)info.blocksize;
	b->nsect = (UD)info.blockcont_d;
	b->start = 0;
	if ( wr && unit > 0 ) {
		er = part_range(dd, b->nsect, unit, &b->start, &b->nsect);
		if ( er < EX_OK ) {
			tk_cls_dev(dd, 0);
			Kfree(b);
			return ( er == EX_NOMEM ) ? er : EX_NXIO;
		}
	}
	b->wr = wr;
	b->u = *u;
	knl_memcpy(b->name, name, sizeof(b->name));
	f->obj = b;
	f->mode = FS_IFBLK;
	f->size = b->nsect * b->ssz;
	f->ino = 0x10000 + (UD)( unit & 0xFFFF );
	DLOG(FS, (UB *)"blk: %s opened to %s, %ld sectors from %ld\n", name, wr ? "write" : "read",
	     (D)b->nsect, (D)b->start);
	return EX_OK;
}

LOCAL ER bf_close( T_FILE *f )
{
	BLKF	*b = BF(f);
	SZ	asz;

	if ( b == NULL ) return EX_OK;
	if ( b->wr ) {
		(void)tk_swri_dev(b->dd, TDN_FLUSH, NULL, 0, &asz);	/* what was written is on the medium once closed */
	}
	tk_cls_dev(b->dd, 0);
	f->obj = NULL;
	Kfree(b);
	return EX_OK;
}

/* ---------------------------------------------------------------- reading and writing */

LOCAL ER dev_io( BLKF *b, UD sect, UB *buf, UD bytes, BOOL wr )
{
	SZ	asz = 0;
	ER	er;

	er = wr ? tk_swri_dev_d(b->dd, b->start + (D)sect, buf, (SZ)bytes, &asz)
		: tk_srea_dev_d(b->dd, b->start + (D)sect, buf, (SZ)bytes, &asz);
	if ( er < E_OK ) {
		DLOG(FS, (UB *)"blk: %s %s at %ld: %d\n", b->name, wr ? "write" : "read", (D)sect, (INT)er);
		return EX_IO;
	}
	return EX_OK;
}

/*
 * len bytes at off read into buf or written from it, one piece of at most
 * BF_PIECE through tmp at a time: what was done, or an error when nothing was
 */
LOCAL INT bf_rw( T_FILE *f, UB *buf, SZ len, UD off, BOOL wr )
{
	BLKF	*b = BF(f);
	UD	size, done = 0, s0, s1, head, n, bytes;
	UB	*tmp;
	ER	er = EX_OK;

	if ( b == NULL ) return EX_BADF;
	size = b->nsect * b->ssz;
	if ( off >= size ) {
		return ( wr && len > 0 ) ? EX_NOSPC : 0;
	}
	if ( (UD)len > size - off ) len = (SZ)( size - off );
	if ( len <= 0 ) return 0;
	tmp = (UB *)Kmalloc(BF_PIECE);
	if ( tmp == NULL ) return EX_NOMEM;
	while ( done < (UD)len ) {
		UD	at = off + done;

		s0 = at / b->ssz;
		head = at % b->ssz;
		n = (UD)len - done;
		if ( head + n > BF_PIECE ) n = BF_PIECE - head;
		s1 = ( at + n + b->ssz - 1 ) / b->ssz;
		bytes = ( s1 - s0 ) * b->ssz;
		if ( !wr ) {
			er = dev_io(b, s0, tmp, bytes, FALSE);
			if ( er < EX_OK ) break;
			knl_memcpy(buf + done, tmp + head, (SZ)n);
		} else {
			/* the sectors it starts and ends within read first, the rest of them kept */
			if ( head != 0 ) {
				er = dev_io(b, s0, tmp, b->ssz, FALSE);
				if ( er < EX_OK ) break;
			}
			if ( ( at + n ) % b->ssz != 0 && ( s1 - 1 > s0 || head == 0 ) ) {
				er = dev_io(b, s1 - 1, tmp + bytes - b->ssz, b->ssz, FALSE);
				if ( er < EX_OK ) break;
			}
			knl_memcpy(tmp + head, buf + done, (SZ)n);
			er = dev_io(b, s0, tmp, bytes, TRUE);
			if ( er < EX_OK ) break;
		}
		done += n;
	}
	Kfree(tmp);
	return ( done > 0 ) ? (INT)done : ( er < EX_OK ) ? er : 0;
}

LOCAL INT bf_read( T_FILE *f, void *buf, SZ len )
{
	INT	r = bf_rw(f, (UB *)buf, len, f->offset, FALSE);

	if ( r > 0 ) f->offset += (UD)r;
	return r;
}

LOCAL INT bf_write( T_FILE *f, CONST void *buf, SZ len )
{
	INT	r = bf_rw(f, (UB *)buf, len, f->offset, TRUE);

	if ( r > 0 ) f->offset += (UD)r;
	return r;
}

LOCAL INT bf_prwv( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off, BOOL wr )
{
	SZ	total = 0;
	INT	i, r = 0;

	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len == 0 ) continue;
		r = bf_rw(f, (UB *)iov[i].base, iov[i].len, off + (UD)total, wr);
		if ( r < 0 ) break;
		total += r;
		if ( r < iov[i].len ) break;
	}
	return ( total > 0 || r >= 0 ) ? (INT)total : r;
}

LOCAL INT bf_preadv( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off )	{ return bf_prwv(f, iov, cnt, off, FALSE); }
LOCAL INT bf_pwritev( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off )	{ return bf_prwv(f, iov, cnt, off, TRUE); }

LOCAL ER bf_flush( BLKF *b )
{
	SZ	asz;
	ER	er;

	if ( !b->wr ) return EX_OK;		/* nothing of this open file waits in the cache */
	er = tk_swri_dev(b->dd, TDN_FLUSH, NULL, 0, &asz);
	return ( er >= E_OK || er == E_PAR ) ? EX_OK : EX_IO;	/* E_PAR: a device that keeps no cache */
}

LOCAL ER bf_fsync( T_FILE *f )
{
	return ( BF(f) != NULL ) ? bf_flush(BF(f)) : EX_OK;
}

LOCAL ER bf_ioctl( T_FILE *f, UINT cmd, void *arg )
{
	BLKF	*b = BF(f);

	if ( b == NULL ) return EX_BADF;
	switch ( cmd ) {
	  case FS_IOC_BLKSIZE:
		*(UD *)arg = b->nsect * b->ssz;
		return EX_OK;
	  case FS_IOC_BLKSSZ:
		*(INT *)arg = (INT)b->ssz;
		return EX_OK;
	  case FS_IOC_BLKFLUSH:
		return bf_flush(b);
	  default:
		return EX_NOTTY;
	}
}

LOCAL UINT bf_poll( T_FILE *f, UINT events )
{
	(void)f;
	return events & ( FS_POLL_IN | FS_POLL_OUT );
}

/* ---------------------------------------------------------------- stat */

/*
 * The device's number as Linux's old makedev gives it: a USB disk as a
 * SCSI disk (8, sixteen minors to a disk), an SD card as an MMC one
 * (179, eight to a card); the disk by its letter, the partition by its
 * subunit
 */
LOCAL UINT rdev_of( CONST UB *name )
{
	INT	i = 0, unit = unit_of(name), letter = 0;
	BOOL	usb = (BOOL)( name[0] == 'u' );

	while ( name[i] != 0 && ( name[i] < '0' || name[i] > '9' ) ) i++;
	if ( i > 0 && name[i - 1] >= 'a' && name[i - 1] <= 'z' ) letter = name[i - 1] - 'a';
	return usb ? ( ( 8U << 8 ) | (UINT)( ( letter * 16 + ( unit & 15 ) ) & 0xFF ) )
		   : ( ( 179U << 8 ) | (UINT)( ( letter * 8 + ( unit & 7 ) ) & 0xFF ) );
}

EXPORT BOOL knl_blkfile_st( CONST TS_UUID *u, T_FSXSTAT *st )
{
	UB		name[BF_NAME];
	DiskInfo	info;
	SZ		asz;
	ID		dd;

	if ( knl_obdev_disk_name(u, name, (INT)sizeof(name)) < E_OK ) {
		return FALSE;
	}
	st->st.mode = ( st->st.mode & ~FS_IFMT ) | FS_IFBLK;
	st->st.size = 0;
	st->rdev = rdev_of(name);
	st->blksize = BLK_SECTOR_SIZE;
	/* the bytes of the unit when it can be asked now: not while another has the disk alone */
	dd = tk_opn_dev(name, TD_READ);
	if ( dd >= E_OK ) {
		if ( tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asz) >= E_OK && info.blocksize > 0
		  && info.blockcont_d > 0 ) {
			st->st.size = (UD)info.blockcont_d * (UD)info.blocksize;
		}
		tk_cls_dev(dd, 0);
	}
	return TRUE;
}

EXPORT BOOL knl_blkfile_uuid( T_FILE *f, TS_UUID *u )
{
	if ( BF(f) == NULL ) return FALSE;
	*u = BF(f)->u;
	return TRUE;
}

EXPORT ER knl_blkfile_name_of( T_FILE *f, char *path, INT max )
{
	BLKF	*b = BF(f);
	INT	k, n;

	if ( b == NULL ) return EX_NOTSUP;
	for ( k = 0; b->name[k] != 0; k++ ) ;
	if ( 5 + k >= max ) return EX_NAMETOOLONG;
	knl_memcpy(path, "/dev/", 5);
	for ( n = 0; n <= k; n++ ) path[5 + n] = (char)b->name[n];
	return EX_OK;
}

LOCAL ER bf_fxstat( T_FILE *f, T_FSXSTAT *st )
{
	BLKF	*b = BF(f);

	if ( b == NULL ) return EX_BADF;
	st->st.mode = FS_IFBLK | 0600;
	st->st.size = b->nsect * b->ssz;
	st->rdev = rdev_of(b->name);
	st->blksize = b->ssz;
	return EX_OK;
}

EXPORT CONST T_FIMP knl_fimp_blkdev = {
	.name     = "blkdev",
	.close    = bf_close,
	.read     = bf_read,
	.write    = bf_write,
	.preadv   = bf_preadv,
	.pwritev  = bf_pwritev,
	.fxstat   = bf_fxstat,
	.ioctl    = bf_ioctl,
	.poll     = bf_poll,
	.fsync    = bf_fsync,
};
