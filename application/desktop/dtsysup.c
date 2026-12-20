/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtsysup.c
 *	The system updated from its package (design 11.8)
 *
 *	The system's package (.tpk, made by tools/mktpk.py --system) is an
 *	application's package of another kind: package.json says "kind":
 *	"system", the version (TS_VERSION, R1.500), the machine and the
 *	processor it is for, and the objects it holds, each as the files of
 *	the TADjs form, and the files of the boot partition (/boot: the Pi's
 *	FAT partition, the PC's EFI system partition) as entries
 *	"boot/PATH". Taken in from outside (ファイル変換), it is an object
 *	whose record 1 is the file; it is read from there a piece at a time,
 *	never whole, as it holds every program of the system.
 *
 *	What the package says of each object decides what is done to it:
 *	  the system's own   its metadata, icon, records and resources made
 *	                     the package's; a record the same already is
 *	                     not written again
 *	  "keep"             the person's (the settings, the user
 *	                     dictionary, the browser's store, the home):
 *	                     made when the system does not have it, never
 *	                     written over
 *	  "links"            a box the person adds to: made when missing,
 *	                     else kept as it is, with a link added to each
 *	                     object of the package's box it does not link to
 *	Nothing is deleted: an object, a record or a resource the system has
 *	and the package does not is left as it is. Objects the package does
 *	not hold (the person's, the applications installed) are not touched.
 *	A new object that no link reaches is held once, as the image's are.
 *
 *	The update is a list of steps done in order: every object made or
 *	given its metadata, then every object's records, then the holds,
 *	then each boot file written beside the one there as PATH.new (the
 *	PATH.old of the update before deleted first, to make room), and
 *	last the boot files put in place. How depends on who reads the file:
 *	  the firmware, or     the one there copied to PATH.old and PATH.new
 *	  the kernel           renamed over PATH, which the FAT store does
 *	                       as one change (fatfs.c): PATH is there all
 *	                       the time, the old or the new
 *	  the PC's UEFI        PATH renamed to PATH.old, then PATH.new to
 *	  loader (the kernel,  PATH: no copy, so a 200 MB ESP shared with
 *	  cmdline.txt)         Windows has room for a large kernel. Between
 *	                       the two renames there is no PATH, and the
 *	                       loader reads PATH.new, else PATH.old
 *	                       (loader.c read_near)
 *	The ones the firmware reads go first, so that the loader that falls
 *	back to PATH.new is in place before a file it reads is renamed. A
 *	cut in the power leaves every record whole (the native store
 *	replaces a record in one change), and on the boot partition each
 *	file readable, the old or the new. Before the first step the
 *	system box is given a note of the update (a record of its own,
 *	SU_NOTE_SUB): the package's UUID and the SHA-256 of the package as
 *	it was agreed to; it is taken off after the last. A start that finds
 *	it does the steps again from the first (dt_sysup_resume). Every step
 *	can be done again: a record already the package's is passed over, a
 *	box gets only the links it lacks, a boot file already the new one is
 *	left, and one left between its two renames is finished.
 *
 *	What is put on is what the administrator agreed to. The package is
 *	held open keeping every writer out (OB_O_WEXCL) from before the
 *	administrator is asked until the last step, its hash is taken while
 *	it is held, and a package not the system's or an administrator's is
 *	made the system's then, as it is now part of what the system is
 *	made from. A start takes up an update only from a note in the system
 *	box -- which only the system and the administrators may write
 *	(sys_only) -- of a package that is the system's or an
 *	administrator's and whose hash is still the one noted; anything
 *	else is said, the note taken off, and nothing put on. The machine's
 *	settings, which any person may write, held the note before R1.600
 *	(SYSUP): a line left there is taken off and never acted on. A boot
 *	file's name is taken only in a plain form -- no empty part, no "."
 *	or "..", no backslash -- and EFI/ is told without regard to case, as
 *	the FAT store names it.
 *
 *	A boot file is put where the running system keeps it. The package
 *	names it as a medium made by tools/mksd.py has it (the loader in
 *	EFI/BOOT/, the kernel at the root); a PC the system was put on with
 *	システム登録 (EFI/TESSRON/INSTALL.TXT there) keeps the loader, the
 *	kernel and cmdline.txt in \EFI\TESSRON\ of an ESP that may be
 *	Windows's. So:
 *	  the loader           every one of EFI/TESSRON/ and the package's
 *	  (EFI/...)            place that holds TessronOS's loader (the
 *	                       text LOADER_MARK); one that is another's
 *	                       (Windows's \EFI\Boot\bootx64.efi) is never
 *	                       written. None there: the package's place, or
 *	                       EFI/TESSRON/ when installed
 *	  the kernel,          the first of EFI/TESSRON/ and the root that
 *	  cmdline.txt          has it, as the loader looks; none: the root,
 *	                       or EFI/TESSRON/ when installed
 *	  any other            the package's place; when installed only if
 *	                       the system has one there, as nothing else of
 *	                       a shared ESP is the system's
 *
 *	The boot files the package names under "bootkeep" (the start-up
 *	settings the person writes, cmdline.txt of the PC) are put only
 *	where there is none.
 *
 *	The system volume keeps what the package says of the objects --
 *	package.json, or for an image the same list tools/mktpk.py
 *	--manifest makes -- as record SU_MAN_REC of the system box; an update
 *	writes the package's there with the holds. That list lets the same
 *	steps be taken from the running system onto the system volume of
 *	another disk (dt_sysup_onto, システム登録's 上書き): the source is
 *	then the running volume's objects the list names, read through the
 *	native store, and the target the TSFS volume of the partition and the
 *	FAT volume of its ESP, both opened here and written through the
 *	store and the FAT file system as they are not attached (the target
 *	has the objects of the same UUIDs, its volume often the same UUID).
 *	What is made the source's, kept and added to is decided by the list,
 *	as an update decides it; nothing of the target is deleted. The steps
 *	are those of an update in the same order, done at once in the
 *	caller's task; SYSUP is not written, as only the running system can
 *	do them again: a cut leaves the target's objects partly new, each of
 *	them whole, its boot files the old ones, and the next 上書き does
 *	what is left.
 *
 *	An update is done by the system that runs before it, and a box is
 *	given a link only to an object that system has. An object the
 *	kernel keeps (proc, the list of the devices) is never on the
 *	volume: one the old kernel does not have yet is passed over, and
 *	so is every one on another disk (dt_sysup_onto). The list says, as
 *	"outer_links", the links of each box of "links" to objects the
 *	package does not hold; the first start of the version the list is
 *	of (dt_sysup_fill, after an update under way is ended) gives each
 *	such box those of them it lacks whose objects there are now, and
 *	notes the version in a record of the system box of its own
 *	(SU_FILL_SUB), so that a start after it does nothing: a link the
 *	person takes away later is not put back. Only the next update
 *	puts it back, as it does with every link of a box of "links". The
 *	note goes with neither an update nor 上書き: the system box is a
 *	box of "links", whose records the target has are kept, and those
 *	after the list are not taken onto another disk.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/fs.h>
#include <ts/tsfs.h>
#include <ts/tsfsobj.h>
#include <ts/tsfsck.h>
#include <ts/tad.h>
#include <ts/json.h>
#include <ts/uuid.h>
#include <ts/conf.h>
#include <ts/time.h>
#include <ts/wm.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/lockup.h>
#include "obj/obj.h"
#include "desktop.h"
#include <ts/dlog.h>

#define PKG_HEAD	16
#define PKG_ENTRY	64
#define PKG_NAME	48
#define PKG_FORMAT	1

#define SU_PKG_REC	1		/* the record of the package object that is the file */
#define SU_CHUNK	( 4 * 1024 * 1024 )	/* bytes read and compared at a time */
#define SU_WHOLE	( 16 * 1024 * 1024 )	/* a record up to this written in one change */
#define SU_STEP_NS	300000000ULL	/* how long one DT_SYSUP_STEP works */
/*
 * A path of the boot partition, and the root the boot files are below:
 * as long as the file layer takes a path (FS_PATH_MAX, which says
 * E_LIMIT past it). One longer is not cut: it is said and not used.
 */
#define SU_PATH_MAX	FS_PATH_MAX
#define SU_ROOT_MAX	FS_PATH_MAX
#define SU_KEY		"SYSUP"		/* the machine's settings: where the note was before R1.600, never acted on */
#define SU_NOTE_SUB	0x5355		/* the subtype of the system box's record that is the note of an update */
#define SU_NOTE_PKG	"PACKAGE"	/* the note's lines: the package's UUID */
#define SU_NOTE_HASH	"SHA256"	/* and the SHA-256 of its record 1, 64 hexadecimal digits */
#define SU_FILL_SUB	0x5346		/* the subtype of the system box's record that notes the links filled */
#define SU_FILL_VER	"FILLED"	/* its line: the version whose first start filled them */
#define SU_OUTER	"outer_links"	/* the list's links of its boxes to objects it does not hold */
#define SU_TS_DIR	"EFI/TESSRON/"	/* where システム登録 puts the PC's boot files */
#define SU_INSTALL	SU_TS_DIR "INSTALL.TXT"	/* its note: this ESP is a PC's own disk's */
#define LOADER_MARK	"TessronOS loader"	/* a text TessronOS's UEFI loader holds */
#define SU_MAN_REC	1		/* the record of the system box that lists the system's objects */
#define SU_ENAME	64		/* an entry's name: the package's, or a resource's of the volume */
#define SU_ROOM_SLACK	( 16ULL * 1024 * 1024 )	/* a record replaced in one change is written beside the old */
#define SU_OBJ_ROOM	8192		/* an object made: its head, metadata and index entry, at most */

#if defined(_RPI5_)
#define SU_MACHINE	"rpi5"
#elif defined(_RPI4_)
#define SU_MACHINE	"rpi4"
#elif defined(_X64_)
#define SU_MACHINE	"x64"
#else
#define SU_MACHINE	"qemu_virt"
#endif
#if defined(_X64_)
#define SU_ARCH		"x86_64"
#else
#define SU_ARCH		"aarch64"
#endif

/* What an entry of the package is */
#define E_META		(-1)		/* {uuid}.json */
#define E_ICON		(-2)		/* {uuid}.ico */
#define E_RES		(-3)		/* {uuid}_N_M.ext */
#define E_BOOT		(-4)		/* boot/PATH */
#define E_OTHER		(-5)		/* package.json, or what is not known */

/* How an object is updated */
#define U_SYSTEM	0
#define U_KEEP		1
#define U_LINKS		2

typedef struct {
	UB	name[SU_ENAME];
	UW	off, size, rt, sub;	/* off: in the package; for a boot file of the tree, its index in su.bsrc */
	TS_UUID	u;			/* the object, for E_META .. E_RES and records */
	INT	what;			/* E_* or the record's number */
	BOOL	keep;			/* E_BOOT: one of "bootkeep" */
	BOOL	put;			/* E_BOOT: one of "boot" or "bootkeep" */
} SUENT;

typedef struct {
	TS_UUID	u;
	INT	how;			/* U_* */
} SUOBJ;

/* A place a boot file is put */
typedef struct {
	INT	ent;			/* the package's entry */
	BOOL	near;			/* read by the UEFI loader: put in place by two renames */
	char	path[SU_PATH_MAX];	/* the file, below the boot partition's root */
} SUBOOT;

/* The update under way, between the steps */
LOCAL struct {
	BOOL	on;
	TS_UUID	pkg;
	ID	key;			/* the package, opened to read */
	ID	pid;			/* the process that began it */
	SUENT	*e;
	INT	n;
	SUOBJ	*obj;
	INT	nobj;
	INT	nboot;
	SUBOOT	*boot;			/* where each boot file goes, those the firmware reads first */
	INT	total, done;
	UB	ver[DT_VER_MAX];
	UINT	tsfs;			/* the version of the format of the system volume the package is made for, 0 not said */
	/* the source and the target: the package and the running system, or (dt_sysup_onto) volumes */
	ID	svol;			/* the native store's volume the objects are read from, 0 the package */
	ID	dvol;			/* the one they are put on, 0 the running system's objects */
	BOOL	onto;			/* the boot files below bvd, not su_root */
	INT	bvd;
	UB	*man;			/* the list of the system's objects written last, the session's */
	SZ	mansz;
	UB	sha[OB_SHA256_LEN];	/* the package's hash, taken as the update was agreed to */
	char	**bsrc;			/* the boot files of the tree, nbsrc of them, each whole (Kmalloc) */
	INT	nbsrc;
} su;

/* The device of the system volume */
LOCAL CONST char *sys_vol( void )
{
#ifdef CNF_OB_SYSVOL
	return (CONST char *)CNF_OB_SYSVOL;
#else
	return "";
#endif
}

/*
 * Whether the package is made for a format of the system volume newer
 * than the running one's: the update then asks for the volume to be
 * converted at the next start (CONVREQ), and the person is told so
 * before it begins. A package that says nothing of it is of the format
 * the volume has.
 */
LOCAL BOOL su_convert( void )
{
	INT	f = knl_ob_cnv_form(sys_vol(), NULL);

	return (BOOL)( su.tsfs > 0 && f > 0 && su.tsfs > (UINT)f );
}

/* The boot partition's root, and for the tests a cut in the power after so many renames */
LOCAL char	su_root[SU_ROOT_MAX] = "/boot";
LOCAL INT	su_cut = -1;

/* One session at a time: the desktop's requests, and dt_sysup_onto in another task */
LOCAL UW	su_flag = 0;

LOCAL BOOL su_try( void )
{
	return (BOOL)( __atomic_exchange_n(&su_flag, 1U, __ATOMIC_ACQUIRE) == 0 );
}

LOCAL void su_drop( void )
{
	__atomic_store_n(&su_flag, 0U, __ATOMIC_RELEASE);
}

/*
 * The files the PC's UEFI loader reads, looking in \EFI\TESSRON\ before
 * the root and falling back to NAME.new and NAME.old (loader.c
 * read_near). No other machine's package has these names.
 */
LOCAL CONST char * CONST su_near[] = { "tessronos.elf", "cmdline.txt", NULL };

LOCAL UW le32( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

LOCAL BOOL same_bytes( CONST UB *a, CONST UB *b, SZ n )
{
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL name_is( CONST UB *name, CONST char *s )
{
	INT	i;

	for ( i = 0; s[i] != 0; i++ ) {
		if ( name[i] != (UB)s[i] ) return FALSE;
	}
	return (BOOL)( name[i] == 0 );
}

/* A letter as the FAT store compares it: the ASCII letters without their case */
LOCAL UB fold( UB c )
{
	return ( c >= 'A' && c <= 'Z' ) ? (UB)( c - 'A' + 'a' ) : c;
}

/* Whether name begins with s (whole: and is no more), the letters compared as FAT does */
LOCAL BOOL fat_prefix( CONST char *name, CONST char *s, BOOL whole )
{
	INT	i;

	for ( i = 0; s[i] != 0; i++ ) {
		if ( fold((UB)name[i]) != fold((UB)s[i]) ) return FALSE;
	}
	return (BOOL)( !whole || name[i] == 0 );
}

/*
 * Whether the name of a boot file, below the boot partition's root, is
 * a plain one: parts that are not empty, ".", or "..", and no backslash,
 * which the FAT store and the UEFI firmware take for a slash. What it
 * names is then what it says, and whether it is below EFI/ is told by
 * its first part alone.
 */
LOCAL BOOL boot_rel_ok( CONST UB *rel )
{
	INT	i, part = 0;

	for ( i = 0; ; i++ ) {
		if ( rel[i] == '/' || rel[i] == 0 ) {
			if ( part == 0 ) return FALSE;
			if ( part == 1 && rel[i - 1] == '.' ) return FALSE;
			if ( part == 2 && rel[i - 1] == '.' && rel[i - 2] == '.' ) return FALSE;
			if ( rel[i] == 0 ) return TRUE;
			part = 0;
		} else if ( rel[i] == '\\' ) {
			return FALSE;
		} else {
			part++;
		}
	}
}

LOCAL void note_drop( void );

/* ---------------------------------------------------------------- reading the package */

/* size bytes of the package from off, all of them */
LOCAL ER pkg_read( ID key, D off, void *buf, SZ size )
{
	SZ	got = 0, asz;
	ER	er;

	knl_wdog_alive();		/* the desktop's loop is away, working: not stuck */
	while ( got < size ) {
		asz = 0;
		er = ob_rea_rec(key, SU_PKG_REC, off + (D)got, (UB *)buf + got, size - got, &asz);
		if ( er < E_OK ) return er;
		if ( asz <= 0 ) return E_OBJ;		/* the file is shorter than its table says */
		got += asz;
	}
	return E_OK;
}

/* A record of an object of a volume of the native store, size bytes from off, all of them */
LOCAL ER vrec_read( ID vol, CONST TS_UUID *u, INT recno, D off, void *buf, SZ size )
{
	SZ	got = 0, asz;
	ID	od;
	ER	er = E_OK;

	od = ts_opn_obj(vol, u, TFO_READ);
	if ( od <= 0 ) return ( od < 0 ) ? (ER)od : E_SYS;
	while ( er >= E_OK && got < size ) {
		asz = 0;
		er = ts_rea_rec(od, recno, off + (D)got, (UB *)buf + got, size - got, &asz);
		if ( er >= E_OK && asz <= 0 ) er = E_OBJ;
		got += asz;
	}
	ts_cls_obj(od);
	return er;
}

/* A resource of an object of a volume of the native store whole, the caller's to Kfree; NULL none */
LOCAL UB *vres_bytes( ID vol, CONST TS_UUID *u, CONST UB *name, SZ *p_size )
{
	UB	*buf = NULL, *nb;
	SZ	cap = 0, got = 0, n;

	for ( ;; ) {
		if ( got == cap ) {
			cap = ( cap == 0 ) ? 16384 : cap * 2;
			nb = (UB *)Kmalloc(cap + 1);
			if ( nb == NULL ) break;
			if ( buf != NULL ) {
				knl_memcpy(nb, buf, got);
				Kfree(buf);
			}
			buf = nb;
		}
		n = 0;
		if ( knl_tsfs_res_rea(vol, u, name, (D)got, buf + got, cap - got, &n) < E_OK || n <= 0 ) break;
		got += n;
	}
	if ( buf != NULL && got == 0 ) {
		Kfree(buf);
		buf = NULL;
	}
	if ( buf != NULL ) buf[got] = 0;
	*p_size = got;
	return buf;
}

/* An icon of an object of a volume of the native store whole, the caller's to Kfree; NULL none */
LOCAL UB *vicon_bytes( ID vol, CONST TS_UUID *u, SZ *p_size )
{
	UB	*buf;
	SZ	len = 0;

	*p_size = 0;
	if ( knl_tsfs_get_icon(vol, u, NULL, 0, &len) < E_OK || len <= 0 ) return NULL;
	buf = (UB *)Kmalloc(len);
	if ( buf != NULL && knl_tsfs_get_icon(vol, u, buf, len, &len) < E_OK ) {
		Kfree(buf);
		return NULL;
	}
	*p_size = len;
	return buf;
}

/* size bytes of an entry from at: of the package, or of the source volume and the tree */
LOCAL ER ent_read( CONST SUENT *e, UD at, void *buf, SZ size )
{
	UB	*all = NULL;
	SZ	n = 0;
	INT	fd, len, r;
	ER	er = E_OK;

	if ( su.svol <= 0 ) {
		return pkg_read(su.key, (D)e->off + (D)at, buf, size);
	}
	knl_wdog_alive();
	if ( size == 0 ) return E_OK;
	if ( at + size > (UD)e->size ) return E_OBJ;
	switch ( e->what ) {
	case E_BOOT:
		if ( e->off >= (UW)su.nbsrc || su.bsrc[e->off] == NULL ) return E_OBJ;
		fd = fs_open(su.bsrc[e->off], O_RDONLY);
		if ( fd < 0 ) return (ER)fd;
		if ( fs_lseek(fd, (D)at, SEEK_SET_) != (D)at ) er = E_IO;
		while ( er >= E_OK && n < size ) {
			r = fs_read(fd, (UB *)buf + n, size - n);
			if ( r <= 0 ) er = E_IO;
			else n += (SZ)r;
		}
		fs_close(fd);
		return er;
	case E_META:
		len = knl_tsfs_meta_all(su.svol, &e->u, 0, &all, NULL);
		n = ( len < 0 ) ? 0 : (SZ)len;
		break;
	case E_ICON:
		all = vicon_bytes(su.svol, &e->u, &n);
		break;
	case E_RES:
		all = vres_bytes(su.svol, &e->u, e->name + TS_UUID_STRLEN, &n);
		break;
	default:
		if ( e->what < 0 ) return E_OBJ;
		return vrec_read(su.svol, &e->u, e->what, (D)at, buf, size);
	}
	if ( all == NULL || n < (SZ)( at + size ) ) {
		er = E_OBJ;			/* it changed since the list of entries was made */
	} else {
		knl_memcpy(buf, all + at, size);
	}
	if ( all != NULL ) Kfree(all);
	return er;
}

/* An entry's bytes whole, the caller's to Kfree; NULL when they cannot be read */
LOCAL UB *ent_bytes( CONST SUENT *e )
{
	UB	*b = (UB *)Kmalloc((SZ)e->size + 1);

	if ( b == NULL ) return NULL;
	if ( ent_read(e, 0, b, (SZ)e->size) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	b[e->size] = 0;
	return b;
}

/* What an entry's name says: an object's file, a boot file, or neither */
LOCAL void ent_kind( SUENT *e )
{
	char	us[TS_UUID_STRLEN + 1];
	CONST UB *t = e->name + TS_UUID_STRLEN;
	INT	i, n = 0;

	e->what = E_OTHER;
	knl_memset(&e->u, 0, sizeof(e->u));
	if ( e->name[0] == 'b' && e->name[1] == 'o' && e->name[2] == 'o' && e->name[3] == 't'
	  && e->name[4] == '/' && e->name[5] != 0 ) {
		e->what = E_BOOT;
		return;
	}
	for ( i = 0; i < TS_UUID_STRLEN; i++ ) {
		if ( e->name[i] == 0 ) return;
		us[i] = (char)e->name[i];
	}
	us[i] = 0;
	if ( ts_str_to_uuid(us, &e->u) < E_OK ) return;
	if ( name_is(t, ".json") ) {
		e->what = E_META;
		return;
	}
	if ( name_is(t, ".ico") ) {
		e->what = E_ICON;
		return;
	}
	if ( t[0] != '_' || t[1] < '0' || t[1] > '9' ) return;
	for ( t++; *t >= '0' && *t <= '9'; t++ ) {
		n = n * 10 + ( *t - '0' );
		if ( n > 0xFFFF ) return;
	}
	if ( name_is(t, ".xtad") || name_is(t, ".bin") ) {
		e->what = n;
	} else if ( t[0] == '_' ) {
		e->what = E_RES;		/* the resource's name is what follows the UUID */
	}
}

/* ---------------------------------------------------------------- the version and the machine */

/* The system's version now (OB_SYS_INFO's VERSION) */
LOCAL void sys_version( UB *out, INT max )
{
	TS_UUID	u;
	UB	*t;
	SZ	size = 0;

	out[0] = 0;
	if ( ts_str_to_uuid(SYSDEF_SYSTEM, &u) < E_OK ) return;
	t = om_obj_record(&u, OB_SYS_INFO, &size);
	if ( t == NULL ) return;
	(void)cf_get(t, (INT)size, "VERSION", 0, (char *)out, max);
	Kfree(t);
}

/* ---------------------------------------------------------------- the session */

LOCAL void su_end( void )
{
	if ( su.key > 0 ) ob_cls_obj(su.key);
	if ( su.e != NULL ) Kfree(su.e);
	if ( su.obj != NULL ) Kfree(su.obj);
	if ( su.boot != NULL ) Kfree(su.boot);
	if ( su.man != NULL ) Kfree(su.man);
	if ( su.bsrc != NULL ) {
		INT	i;

		for ( i = 0; i < su.nbsrc; i++ ) {
			if ( su.bsrc[i] != NULL ) Kfree(su.bsrc[i]);
		}
		Kfree(su.bsrc);
	}
	knl_memset(&su, 0, sizeof(su));
}

LOCAL BOOL listed( CONST T_JSON *root, CONST char *list, CONST UB *what )
{
	T_JSON	l, it;
	UB	s[PKG_NAME + 1];

	if ( js_get(root, list, &l) < E_OK ) return FALSE;
	for ( it.s = NULL; js_next(&l, &it); ) {
		if ( js_str(&it, s, sizeof(s)) > 0 && name_is(what, (CONST char *)s) ) return TRUE;
	}
	return FALSE;
}

/*
 * The package opened and its table and package.json read: E_OK when it
 * is a newer system for this machine, E_LIMIT the same or older,
 * E_NOSPT another machine's, E_OBJ not a system package. text: the
 * package's version, a tab, the system's, a tab and 1 when the update
 * converts the system volume's format at the next start, else 0
 * (E_NOSPT: its machine and processor). The session is left open only for E_OK and E_LIMIT.
 * excl: the package held with every writer kept out (an update), E_BUSY
 * while one has it open to write.
 */
LOCAL ER su_open( CONST TS_UUID *pkg, UB *text, INT max, BOOL excl )
{
	UB	head[PKG_HEAD], *tab = NULL, *man = NULL, s[48], now[DT_VER_MAX];
	T_JSON	root, list, it;
	INT	i, k, room;
	ER	er;

	su_end();
	if ( text != NULL && max > 0 ) text[0] = 0;
	su.key = ob_opn_obj(pkg, OB_OP_READ | OB_OP_ATRRD | ( excl ? OB_O_WEXCL : 0 ));
	if ( su.key <= 0 ) {
		er = ( excl && su.key == E_BUSY ) ? E_BUSY : E_OBJ;
		su.key = 0;
		return er;
	}
	su.pkg = *pkg;
	if ( pkg_read(su.key, 0, head, PKG_HEAD) < E_OK
	  || head[0] != 'T' || head[1] != 'S' || head[2] != 'P' || head[3] != 'K'
	  || ( head[4] | ( head[5] << 8 ) ) != PKG_FORMAT ) {
		er = E_OBJ;
		goto bad;
	}
	su.n = head[6] | ( head[7] << 8 );
	tab = ( su.n > 0 ) ? (UB *)Kmalloc((SZ)su.n * PKG_ENTRY) : NULL;
	su.e = ( su.n > 0 ) ? (SUENT *)Kmalloc(sizeof(SUENT) * (SZ)su.n) : NULL;
	if ( tab == NULL || su.e == NULL ) {
		er = ( su.n > 0 ) ? E_NOMEM : E_OBJ;
		goto bad;
	}
	er = pkg_read(su.key, PKG_HEAD, tab, (SZ)su.n * PKG_ENTRY);
	if ( er < E_OK ) {
		er = E_OBJ;
		goto bad;
	}
	for ( i = 0; i < su.n; i++ ) {
		CONST UB	*d = tab + i * PKG_ENTRY;

		knl_memcpy(su.e[i].name, d, PKG_NAME);
		su.e[i].off = le32(d + PKG_NAME);
		su.e[i].size = le32(d + PKG_NAME + 4);
		su.e[i].rt = le32(d + PKG_NAME + 8);
		su.e[i].sub = le32(d + PKG_NAME + 12);
		su.e[i].keep = FALSE;
		su.e[i].put = FALSE;
		if ( su.e[i].name[PKG_NAME - 1] != 0 ) {
			er = E_OBJ;
			goto bad;
		}
		ent_kind(&su.e[i]);
		if ( su.e[i].what == E_BOOT && !boot_rel_ok(su.e[i].name + 5) ) {
			DLOG(APP, (UB *)"TessronOS desktop: system update: the boot file %s is not a plain name: not a package to put on\n",
				  su.e[i].name);
			er = E_OBJ;
			goto bad;
		}
	}
	Kfree(tab);
	tab = NULL;

	/* package.json: a system's, its version, machine and processor */
	for ( i = 0; i < su.n && !name_is(su.e[i].name, "package.json"); i++ ) ;
	man = ( i < su.n ) ? ent_bytes(&su.e[i]) : NULL;
	su.mansz = ( man != NULL ) ? (SZ)su.e[i].size : 0;
	if ( man == NULL || js_parse(man, (INT)su.e[i].size, &root) < E_OK
	  || js_get_str(&root, "kind", s, sizeof(s)) <= 0 || !name_is(s, "system")
	  || js_get_str(&root, "version", su.ver, sizeof(su.ver)) <= 0 || dt_ver_num(su.ver) < 0 ) {
		er = E_OBJ;
		goto bad;
	}
	er = E_OK;
	if ( js_get_str(&root, "machine", s, sizeof(s)) <= 0 || !name_is(s, SU_MACHINE) ) {
		er = E_NOSPT;
	} else if ( js_get_str(&root, "arch", s, sizeof(s)) <= 0 || !name_is(s, SU_ARCH) ) {
		er = E_NOSPT;
	}
	if ( er == E_NOSPT ) {
		if ( text != NULL ) {
			UB	a[24];

			a[0] = 0;
			(void)js_get_str(&root, "machine", s, sizeof(s));
			(void)js_get_str(&root, "arch", a, sizeof(a));
			tm_sprintf(text, (UB *)"%s\t%s", s, a);
		}
		goto bad;
	}

	/* the objects, and how each is updated */
	room = ( js_get(&root, "objects", &list) >= E_OK ) ? js_count(&list) : 0;
	su.obj = (SUOBJ *)Kmalloc(sizeof(SUOBJ) * (SZ)( room + 1 ));
	if ( su.obj == NULL ) {
		er = E_NOMEM;
		goto bad;
	}
	for ( it.s = NULL; room > 0 && su.nobj < room && js_next(&list, &it); ) {
		UB	us[TS_UUID_STRLEN + 1];
		TS_UUID	u;

		if ( js_str(&it, us, sizeof(us)) != TS_UUID_STRLEN
		  || ts_str_to_uuid((CONST char *)us, &u) < E_OK ) continue;
		for ( k = 0; k < su.nobj && ts_uuid_cmp(&su.obj[k].u, &u) != 0; k++ ) ;
		if ( k < su.nobj ) continue;
		su.obj[su.nobj].u = u;
		su.obj[su.nobj].how = listed(&root, "keep", us) ? U_KEEP
				    : listed(&root, "links", us) ? U_LINKS : U_SYSTEM;
		su.nobj++;
	}

	/* the boot files the package names; where each goes is found by su_place */
	for ( i = 0; i < su.n; i++ ) {
		if ( su.e[i].what != E_BOOT ) continue;
		su.e[i].keep = listed(&root, "bootkeep", su.e[i].name + 5);
		su.e[i].put = su.e[i].keep || listed(&root, "boot", su.e[i].name + 5);
	}
	su.done = 0;

	/* the format of the system volume the package is made for (tools/mktpk.py "tsfs_format") */
	su.tsfs = (UINT)js_get_num(&root, "tsfs_format", 0);

	sys_version(now, sizeof(now));
	if ( text != NULL ) tm_sprintf(text, (UB *)"%s\t%s\t%d", su.ver, now, su_convert() ? 1 : 0);
	er = ( dt_ver_num(su.ver) > dt_ver_num(now) ) ? E_OK : E_LIMIT;
	su.man = man;			/* the list the system box is given with the holds */
	return er;

bad:
	if ( tab != NULL ) Kfree(tab);
	if ( man != NULL ) Kfree(man);
	su_end();
	return er;
}

/* ---------------------------------------------------------------- the objects put on */

/*
 * What the objects are put on: the running system's, through the object
 * manager (su.dvol 0), or those of a volume of the native store that is
 * not attached (dt_sysup_onto), through the store itself.
 */

/* The records of an object of a volume of the native store: how many, the table in *p (Kfree it) */
LOCAL INT v_records( ID vol, CONST TS_UUID *u, T_RREC **p )
{
	INT	cnt = 0;
	ID	od;
	ER	er;

	*p = NULL;
	od = ts_opn_obj(vol, u, TFO_READ);
	if ( od <= 0 ) return ( od < 0 ) ? (INT)od : E_SYS;
	*p = (T_RREC *)Kmalloc(sizeof(T_RREC) * TSFS_MAX_REC);
	er = ( *p == NULL ) ? E_NOMEM : ts_lst_rec(od, *p, TSFS_MAX_REC, &cnt);
	ts_cls_obj(od);
	if ( er < E_OK ) {
		if ( *p != NULL ) Kfree(*p);
		*p = NULL;
		return (INT)er;
	}
	return cnt;
}

/* A record of an object of a volume of the native store whole, the caller's to Kfree */
LOCAL UB *v_record( ID vol, CONST TS_UUID *u, INT recno, SZ *p_size )
{
	T_RREC	*r;
	UB	*b = NULL;
	INT	n, i;

	*p_size = 0;
	n = v_records(vol, u, &r);
	for ( i = 0; i < n && r[i].recno != recno; i++ ) ;
	if ( i < n ) {
		b = (UB *)Kmalloc((SZ)r[i].size + 1);
		if ( b != NULL && vrec_read(vol, u, recno, 0, b, (SZ)r[i].size) < E_OK ) {
			Kfree(b);
			b = NULL;
		}
		if ( b != NULL ) {
			b[r[i].size] = 0;
			*p_size = (SZ)r[i].size;
		}
	}
	if ( r != NULL ) Kfree(r);
	return b;
}

/* Whether u is the system box (SYSDEF_SYSTEM_BOX) */
LOCAL BOOL sys_box( CONST TS_UUID *u )
{
	TS_UUID	box;

	return (BOOL)( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) >= E_OK && ts_uuid_cmp(u, &box) == 0 );
}

LOCAL BOOL d_has( CONST TS_UUID *u )
{
	T_OBREF	r;

	if ( su.dvol > 0 ) return (BOOL)( knl_tsfs_exists(su.dvol, u) >= E_OK );
	return (BOOL)( ob_ref_obj(u, &r) >= E_OK );
}

/* The records of an object put on: how many, the table in *p_rec (Kfree it) */
LOCAL INT d_records( CONST TS_UUID *u, T_OBREC **p_rec )
{
	T_RREC	*r;
	INT	n, i;

	if ( su.dvol <= 0 ) return om_obj_records_all(u, p_rec);
	*p_rec = NULL;
	n = v_records(su.dvol, u, &r);
	if ( n < 0 ) return n;
	*p_rec = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * (SZ)( n + 1 ));
	if ( *p_rec == NULL ) {
		Kfree(r);
		return E_NOMEM;
	}
	for ( i = 0; i < n; i++ ) {
		(*p_rec)[i].recno = r[i].recno;
		(*p_rec)[i].size = r[i].size;
		(*p_rec)[i].rt = r[i].rt;
		(*p_rec)[i].sub = r[i].sub;
	}
	Kfree(r);
	return n;
}

/*
 * A record written whole in one change: the one there replaced, or, when
 * it is the next number, added with the type given
 */
LOCAL ER d_rec_whole( CONST TS_UUID *u, INT recno, UINT rt, UINT sub, CONST UB *buf, SZ size )
{
	T_ROBJ	ro;
	ID	od;
	INT	got;
	ER	er;

	if ( su.dvol <= 0 ) return om_obj_record_put(u, recno, rt, sub, buf, size);
	od = ts_opn_obj(su.dvol, u, TFO_READ | TFO_WRITE | TFO_WEXCL);
	if ( od <= 0 ) return ( od < 0 ) ? (ER)od : E_SYS;
	er = ts_ref_obj(su.dvol, u, &ro);
	if ( er >= E_OK && recno == ro.nrec ) {
		er = ts_ins_rec(od, -1, rt, sub, &got);
	} else if ( er >= E_OK && ( recno < 0 || recno > ro.nrec ) ) {
		er = E_PAR;
	}
	if ( er >= E_OK ) er = ts_rpl_rec(od, recno, buf, size);
	ts_cls_obj(od);
	return er;
}

LOCAL UB *d_res( CONST TS_UUID *u, CONST UB *name, SZ *p_size )
{
	return ( su.dvol > 0 ) ? vres_bytes(su.dvol, u, name, p_size) : om_obj_res(u, name, p_size);
}

LOCAL ER d_res_put( CONST TS_UUID *u, CONST UB *name, CONST UB *buf, SZ size )
{
	return ( su.dvol > 0 ) ? knl_tsfs_res_wri(su.dvol, u, name, buf, size) : om_obj_res_put(u, name, buf, size);
}

/* The store's own flags of an object put on another volume made the source's (editable, deletable) */
LOCAL ER d_flags( CONST TS_UUID *u )
{
	T_ROBJ	ro;
	ER	er;

	if ( su.dvol <= 0 || su.svol <= 0 ) return E_OK;
	er = ts_ref_obj(su.svol, u, &ro);
	if ( er < E_OK ) return er;
	return knl_tsfs_set_flags(su.dvol, u, ro.flags & ( TSFSO_F_EDITABLE | TSFSO_F_DELETABLE ),
				  TSFSO_F_EDITABLE | TSFSO_F_DELETABLE);
}

/* Whether an object put on is linked to from nowhere, and held then */
LOCAL void d_hold( CONST TS_UUID *u )
{
	T_ROBJ	ro;

	if ( su.dvol > 0 ) {
		if ( ts_ref_obj(su.dvol, u, &ro) >= E_OK && ro.refcnt == 0 ) (void)ts_lnk_obj(su.dvol, u);
		return;
	}
	if ( om_store_refs(u) == 0 ) (void)ob_lnk_obj(u);
}

/* ---------------------------------------------------------------- an object's parts */

/* The entries of one object: the first of what */
LOCAL SUENT *ent_of( CONST TS_UUID *u, INT what )
{
	INT	i;

	for ( i = 0; i < su.n; i++ ) {
		if ( su.e[i].what == what && ts_uuid_cmp(&su.e[i].u, u) == 0 ) return &su.e[i];
	}
	return NULL;
}

/* The metadata written, the protection it says taken as well when 'prot' */
LOCAL ER meta_put( CONST TS_UUID *u, CONST UB *json, SZ size, BOOL prot )
{
	ID	key = prot ? ob_opn_obj(u, OB_OP_ATRRD | OB_OP_ATRWR | OB_OP_PROT) : 0;
	ER	er;

	if ( su.dvol > 0 ) {
		return knl_tsfs_set_meta(su.dvol, u, json, (INT)size);	/* the protection is the metadata's */
	}
	if ( key <= 0 ) {
		return om_obj_meta_put(u, json, size);
	}
	er = ob_set_atr(key, json, size);
	ob_cls_obj(key);
	return er;
}

/* Step 1 of an object: made when missing; the system's own given the package's metadata and icon */
LOCAL ER obj_meta( CONST SUOBJ *o )
{
	SUENT	*me = ent_of(&o->u, E_META), *ie = ent_of(&o->u, E_ICON);
	UB	*meta, *icon = NULL, *now;
	T_OBCRE	c;
	T_OBPRT	prt;
	TS_UUID	got;
	SZ	isz = 0;
	BOOL	has;
	ER	er = E_OK;

	if ( me == NULL ) {
		return E_OBJ;
	}
	has = d_has(&o->u);
	if ( has && o->how != U_SYSTEM ) {
		return E_OK;			/* the person's, or a box they add to: as it is */
	}
	meta = ent_bytes(me);
	icon = ( ie != NULL ) ? ent_bytes(ie) : NULL;
	if ( meta == NULL || ( ie != NULL && icon == NULL ) ) {
		er = E_NOMEM;
		goto out;
	}
	if ( has ) {
		er = meta_put(&o->u, meta, (SZ)me->size, FALSE);
		if ( er >= E_OK && icon != NULL ) {
			now = ( su.dvol > 0 ) ? vicon_bytes(su.dvol, &o->u, &isz) : om_obj_icon(&o->u, &isz);
			if ( now == NULL || isz != (SZ)ie->size || !same_bytes(now, icon, isz) ) {
				er = ( su.dvol > 0 ) ? knl_tsfs_set_icon(su.dvol, &o->u, icon, (SZ)ie->size)
						     : om_obj_icon_put(&o->u, icon, (SZ)ie->size);
			}
			if ( now != NULL ) Kfree(now);
		}
	} else if ( su.dvol > 0 ) {
		/* made with the source's metadata, its protection with it, and its icon in one transaction */
		er = ( icon != NULL ) ? knl_tsfs_cre_icon(su.dvol, &o->u, meta, (INT)me->size, icon, (SZ)ie->size, &got)
				      : knl_tsfs_cre_as(su.dvol, &o->u, meta, (INT)me->size);
	} else {
		dt_sys_prt(&prt);
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_STORAGE;
		c.sub = OB_S_FILE;
		c.json = meta;
		c.jsonsz = (SZ)me->size;
		c.prt = &prt;
		c.uuid = o->u;
		c.icon = icon;
		c.iconsz = ( icon != NULL ) ? (SZ)ie->size : 0;
		er = ob_cre_obj(&c, &got);
		if ( er >= E_OK ) {
			(void)meta_put(&o->u, meta, (SZ)me->size, TRUE);	/* and the protection it says */
		}
	}
	if ( er >= E_OK ) er = d_flags(&o->u);
out:
	if ( meta != NULL ) Kfree(meta);
	if ( icon != NULL ) Kfree(icon);
	return er;
}

/* Whether the record recno of an object is already the entry's bytes */
LOCAL BOOL rec_same( CONST TS_UUID *u, INT recno, UD size, CONST SUENT *e )
{
	UB	*a, *b;
	ID	k = 0;
	UD	at;
	SZ	n, asz;
	BOOL	same = TRUE, ok;

	if ( size != (UD)e->size ) return FALSE;
	if ( size == 0 ) return TRUE;
	a = (UB *)Kmalloc(SU_CHUNK);
	b = (UB *)Kmalloc(SU_CHUNK);
	if ( su.dvol <= 0 ) k = ob_opn_obj(u, OB_OP_READ);
	if ( a == NULL || b == NULL || ( su.dvol <= 0 && k <= 0 ) ) {
		same = FALSE;
	}
	for ( at = 0; same && at < size; at += (UD)n ) {
		n = ( size - at > SU_CHUNK ) ? SU_CHUNK : (SZ)( size - at );
		if ( su.dvol > 0 ) {
			ok = (BOOL)( vrec_read(su.dvol, u, recno, (D)at, a, n) >= E_OK );
		} else {
			asz = 0;
			ok = (BOOL)( ob_rea_rec(k, recno, (D)at, a, n, &asz) >= E_OK && asz == n );
		}
		if ( !ok || ent_read(e, at, b, n) < E_OK || !same_bytes(a, b, n) ) {
			same = FALSE;
		}
	}
	if ( k > 0 ) ob_cls_obj(k);
	if ( a != NULL ) Kfree(a);
	if ( b != NULL ) Kfree(b);
	return same;
}

/*
 * Record recno made the entry's bytes. Up to SU_WHOLE they are written
 * in one change; a larger one is written a piece at a time, the record
 * cut to nothing first, so that a cut in the power leaves it shorter
 * than it is to be and the next start writes it again.
 */
LOCAL ER rec_put( CONST TS_UUID *u, INT recno, INT nrec, CONST SUENT *e )
{
	UB	*b;
	ID	k;
	UD	at;
	SZ	n, asz;
	INT	got;
	ER	er;

	if ( e->size <= SU_WHOLE ) {
		b = ent_bytes(e);
		if ( b == NULL ) return E_NOMEM;
		er = d_rec_whole(u, recno, e->rt, e->sub, b, (SZ)e->size);
		Kfree(b);
		return er;
	}
	b = (UB *)Kmalloc(SU_CHUNK);
	if ( b == NULL ) return E_NOMEM;
	if ( su.dvol > 0 ) {
		k = ts_opn_obj(su.dvol, u, TFO_READ | TFO_WRITE | TFO_WEXCL);
		er = ( k > 0 ) ? E_OK : ( k < 0 ) ? (ER)k : E_SYS;
		if ( er >= E_OK && recno == nrec ) er = ts_ins_rec(k, -1, e->rt, e->sub, &got);
		if ( er >= E_OK ) er = ts_trn_rec(k, recno, 0);
	} else {
		k = ob_opn_obj(u, OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRRD | OB_O_WEXCL);
		er = ( k > 0 ) ? E_OK : (ER)k;
		if ( er >= E_OK && recno == nrec ) er = ob_apd_rec(k, e->rt, e->sub, &got);
		if ( er >= E_OK ) er = ob_trn_rec(k, recno, 0);
	}
	for ( at = 0; er >= E_OK && at < (UD)e->size; at += (UD)n ) {
		n = ( (UD)e->size - at > SU_CHUNK ) ? SU_CHUNK : (SZ)( (UD)e->size - at );
		er = ent_read(e, at, b, n);
		asz = 0;
		if ( er >= E_OK ) {
			er = ( su.dvol > 0 ) ? ts_wri_rec(k, recno, (D)at, b, n, &asz)
					     : ob_wri_rec(k, recno, (D)at, b, n, &asz);
		}
	}
	/* closing waits for what was written to be on the medium */
	if ( k > 0 ) {
		if ( su.dvol > 0 ) ts_cls_obj(k);
		else ob_cls_obj(k);
	}
	Kfree(b);
	return er;
}

/* A box given a link to each object the package's box links to and it does not */
LOCAL ER box_merge( CONST TS_UUID *box, CONST SUENT *e )
{
	UB	*rec, *cur, *out;
	TS_UUID	*ids, *has = NULL;
	T_TAD	*doc = NULL;
	SZ	csz = 0, osz = 0;
	INT	n, nh = 0, i, k, added = 0, a;
	ER	er = E_OK;

	rec = ent_bytes(e);
	if ( rec == NULL ) return E_NOMEM;
	n = om_store_links(rec, (SZ)e->size, NULL, 0);
	ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( n + 1 ));
	cur = ( su.dvol > 0 ) ? v_record(su.dvol, box, 0, &csz) : om_obj_record(box, 0, &csz);
	if ( cur != NULL ) {
		nh = om_store_links(cur, csz, NULL, 0);
		has = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( nh + 1 ));
		nh = ( has != NULL ) ? om_store_links(cur, csz, has, nh) : 0;
		if ( su.dvol > 0 && tad_parse(cur, csz, NULL, &doc) < E_OK ) doc = NULL;
		Kfree(cur);
	}
	if ( ids == NULL || ( cur != NULL && has == NULL ) || ( su.dvol > 0 && doc == NULL ) ) {
		er = ( su.dvol > 0 && doc == NULL && ids != NULL ) ? E_OBJ : E_NOMEM;
		n = 0;
	} else {
		n = om_store_links(rec, (SZ)e->size, ids, n);
	}
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		if ( ts_uuid_cmp(&ids[i], box) == 0 || !d_has(&ids[i]) ) continue;
		for ( k = 0; k < nh && ts_uuid_cmp(&has[k], &ids[i]) != 0; k++ ) ;
		if ( k < nh ) continue;			/* linked already */
		if ( su.dvol > 0 ) {
			a = om_tad_link_add(doc, &ids[i]);
			er = ( a < 0 ) ? (ER)a : E_OK;
			if ( a > 0 ) added++;
		} else {
			er = om_obj_link_add(box, &ids[i]);
			if ( er >= E_OK ) added++;
		}
	}
	if ( er >= E_OK && added > 0 && doc != NULL ) {
		/* the box of the other volume written once with every link added */
		(void)tad_write_mem(doc, NULL, 0, &osz);
		out = (UB *)Kmalloc(osz + 1);
		er = ( out != NULL ) ? tad_write_mem(doc, out, osz + 1, &osz) : E_NOMEM;
		if ( er >= E_OK ) er = d_rec_whole(box, 0, OB_RT_TAD, 0, out, osz);
		if ( out != NULL ) Kfree(out);
	}
	if ( doc != NULL ) tad_free(doc);
	if ( added > 0 ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: %d links added to a box\n", added);
	}
	if ( ids != NULL ) Kfree(ids);
	if ( has != NULL ) Kfree(has);
	Kfree(rec);
	return er;
}

/*
 * Step 2 of an object: its records and resources. The system's own are
 * made the package's; one kept, or a box, gets only the records it does
 * not have yet (all of them when it was just made), and a box the links
 * it lacks.
 */
LOCAL ER obj_records( CONST SUOBJ *o )
{
	T_OBREC	*rec = NULL;
	SUENT	*e;
	INT	nrec, i, last = -1;
	ER	er = E_OK;

	for ( i = 0; i < su.n; i++ ) {
		if ( su.e[i].what > last && ts_uuid_cmp(&su.e[i].u, &o->u) == 0 ) last = su.e[i].what;
	}
	nrec = d_records(&o->u, &rec);
	if ( nrec < 0 ) {
		return (ER)nrec;
	}
	for ( i = 0; i <= last && er >= E_OK; i++ ) {
		e = ent_of(&o->u, i);
		if ( e == NULL ) {
			er = E_OBJ;		/* the records are numbered from 0 without a gap */
			break;
		}
		if ( i < nrec && ( o->how != U_SYSTEM || rec_same(&o->u, i, rec[i].size, e) ) ) {
			continue;
		}
		er = rec_put(&o->u, i, ( i < nrec ) ? nrec : i, e);
	}
	if ( rec != NULL ) Kfree(rec);

	/* the resources: the system's own made the package's; another's only one it has not */
	for ( i = 0; i < su.n && er >= E_OK; i++ ) {
		UB	*want, *now;
		SZ	nsz = 0;

		e = &su.e[i];
		if ( e->what != E_RES || ts_uuid_cmp(&e->u, &o->u) != 0 ) continue;
		now = d_res(&o->u, e->name + TS_UUID_STRLEN, &nsz);
		if ( now != NULL && o->how != U_SYSTEM ) {
			Kfree(now);
			continue;
		}
		want = ent_bytes(e);
		if ( want == NULL ) {
			er = E_NOMEM;
		} else if ( now == NULL || nsz != (SZ)e->size || !same_bytes(now, want, nsz) ) {
			er = d_res_put(&o->u, e->name + TS_UUID_STRLEN, want, (SZ)e->size);
		}
		if ( want != NULL ) Kfree(want);
		if ( now != NULL ) Kfree(now);
	}

	if ( er >= E_OK && o->how == U_LINKS && ( e = ent_of(&o->u, 0) ) != NULL && e->rt == OB_RT_TAD ) {
		er = box_merge(&o->u, e);
	}
	return er;
}

/* ---------------------------------------------------------------- the boot files */

/*
 * The boot partition's files: paths of the tree below su_root, or, for
 * dt_sysup_onto, the same paths below the root of the FAT volume su.bvd
 */
LOCAL CONST char *b_rel( CONST char *path )
{
	return ( path[0] == '/' ) ? path + 1 : path;
}

LOCAL ER b_stat( CONST char *path, T_FSTAT *st )
{
	return su.onto ? fs_statat(su.bvd, b_rel(path), st) : fs_stat(path, st);
}

LOCAL INT b_open( CONST char *path, UINT oflags )
{
	return su.onto ? fs_openat(su.bvd, b_rel(path), oflags) : fs_open(path, oflags);
}

LOCAL ER b_unlink( CONST char *path )
{
	return su.onto ? fs_unlinkat(su.bvd, b_rel(path)) : fs_unlink(path);
}

LOCAL ER b_rename( CONST char *from, CONST char *to )
{
	return su.onto ? fs_renameat(su.bvd, b_rel(from), b_rel(to)) : fs_rename(from, to);
}

LOCAL ER b_mkdir( CONST char *path )
{
	return su.onto ? fs_mkdirat(su.bvd, b_rel(path)) : fs_mkdir(path);
}

/*
 * A path of the boot partition: the root, rel below it, and tail. One
 * longer than a path can be is said on the console and left empty, which
 * names no file, rather than cut into the name of another.
 */
LOCAL void bpath( char *out, CONST char *rel, CONST char *tail )
{
	CONST char	*root = su.onto ? "" : su_root;
	SZ		need = knl_strlen(root) + 1 + knl_strlen(rel) + knl_strlen(tail) + 1;

	if ( need + 4 > SU_PATH_MAX ) {		/* and room for .new or .old after it */
		DLOG(APP, (UB *)"TessronOS desktop: system update: the path of %s is longer than %d bytes: not used\n",
			  rel, SU_PATH_MAX - 5);
		out[0] = 0;
		return;
	}
	knl_strcpy(out, root);
	knl_strcat(out, "/");
	knl_strcat(out, rel);
	knl_strcat(out, tail);
}

/* Whether path is a file, its size in *p_size */
LOCAL BOOL f_size( CONST char *path, UD *p_size )
{
	T_FSTAT	st;

	if ( b_stat(path, &st) < E_OK || ( st.mode & FS_IFMT ) != FS_IFREG ) return FALSE;
	if ( p_size != NULL ) *p_size = st.size;
	return TRUE;
}

/* rel there in any of its forms: PATH, or PATH.new, PATH.old an update left */
LOCAL BOOL f_any( CONST char *rel )
{
	char	p[SU_PATH_MAX];

	bpath(p, rel, "");
	if ( f_size(p, NULL) ) return TRUE;
	bpath(p, rel, ".new");
	if ( f_size(p, NULL) ) return TRUE;
	bpath(p, rel, ".old");
	return f_size(p, NULL);
}

/* Whether the file at path holds the text s, read a piece at a time */
LOCAL BOOL f_has( CONST char *path, CONST char *s )
{
	SZ	m = knl_strlen(s), have = 0, k;
	UB	*b;
	INT	fd, n;
	BOOL	got = FALSE;

	b = (UB *)Kmalloc(SU_CHUNK + m);
	fd = ( b != NULL ) ? b_open(path, O_RDONLY) : -1;
	while ( fd >= 0 && !got && ( n = fs_read(fd, b + have, SU_CHUNK) ) > 0 ) {
		have += (SZ)n;
		for ( k = 0; k + m <= have && !got; k++ ) {
			got = same_bytes(b + k, (CONST UB *)s, m);
		}
		if ( have >= m ) {		/* the last m - 1 bytes kept: the text may go on into the next */
			for ( k = 0; k < m - 1; k++ ) b[k] = b[have - ( m - 1 ) + k];
			have = m - 1;
		}
	}
	if ( fd >= 0 ) fs_close(fd);
	if ( b != NULL ) Kfree(b);
	return got;
}

/* Whether the loader at rel is TessronOS's: PATH, or while an update has it, PATH.new */
LOCAL BOOL f_ours( CONST char *rel )
{
	char	p[SU_PATH_MAX];

	bpath(p, rel, "");
	if ( f_size(p, NULL) ) return f_has(p, LOADER_MARK);
	bpath(p, rel, ".new");
	if ( f_size(p, NULL) ) return f_has(p, LOADER_MARK);
	bpath(p, rel, ".old");
	return f_has(p, LOADER_MARK);
}

LOCAL void place( INT ent, CONST char *rel, BOOL near )
{
	SUBOOT	*b = &su.boot[su.nboot++];

	b->ent = ent;
	b->near = near;
	bpath(b->path, rel, "");
}

/*
 * Where each boot file of the package goes (the head of this file),
 * those the firmware or the kernel reads first, and then the steps
 * there are. The places are found the same way while an update is
 * under way, as a file between its two renames is still there as
 * PATH.new or PATH.old.
 */
LOCAL ER su_place( void )
{
	char	ts[SU_PATH_MAX], p[SU_PATH_MAX];
	BOOL	installed, near, any;
	INT	i, k, pass;

	if ( su.boot != NULL ) Kfree(su.boot);
	su.nboot = 0;
	su.boot = (SUBOOT *)Kmalloc(sizeof(SUBOOT) * (SZ)( 2 * su.n + 1 ));
	if ( su.boot == NULL ) {
		return E_NOMEM;
	}
	bpath(p, SU_INSTALL, "");
	installed = f_size(p, NULL);
	for ( pass = 0; pass < 2; pass++ ) {
		for ( i = 0; i < su.n; i++ ) {
			CONST char	*rel = (CONST char *)su.e[i].name + 5, *base = rel;

			if ( su.e[i].what != E_BOOT || !su.e[i].put ) continue;
			for ( k = 0; rel[k] != 0; k++ ) {
				if ( rel[k] == '/' ) base = rel + k + 1;
			}
			for ( k = 0; su_near[k] != NULL && !fat_prefix(rel, su_near[k], TRUE); k++ ) ;
			near = (BOOL)( su_near[k] != NULL );
			if ( near != (BOOL)( pass == 1 ) ) continue;
			knl_strcpy(ts, SU_TS_DIR);
			knl_strcat(ts, base);		/* a name of the table: shorter than PKG_NAME */

			if ( fat_prefix(rel, "EFI/", FALSE) ) {
				/* the loader: each place that has TessronOS's, never another's */
				any = FALSE;
				for ( k = 0; k < 2; k++ ) {
					CONST char	*at = ( k == 0 ) ? ts : rel;

					if ( k == 1 && fat_prefix(rel, ts, TRUE) ) break;
					if ( !f_any(at) ) continue;
					any = TRUE;
					if ( f_ours(at) ) {
						place(i, at, FALSE);
					} else {
						DLOG(APP, (UB *)"TessronOS desktop: system update: %s/%s is not TessronOS's: left as it is\n",
							  su_root, at);
					}
				}
				if ( !any ) place(i, installed ? ts : rel, FALSE);
			} else if ( near ) {
				/* where the loader reads it from */
				place(i, f_any(ts) ? ts : f_any(rel) ? rel : installed ? ts : rel, TRUE);
			} else if ( !installed || f_any(rel) ) {
				place(i, rel, FALSE);
			}
		}
	}
	su.total = 2 * su.nobj + 1 + su.nboot + 1;
	return E_OK;
}

/* n bytes as the clusters of the boot partition they take */
LOCAL UD clus( UD n, UD bsize )
{
	return ( bsize > 0 ) ? ( n + bsize - 1 ) / bsize * bsize : n;
}

/*
 * The bytes of /boot the boot files take more than now: for each, the
 * new one, and the copy of the one there when it is put in place by a
 * copy, less what is deleted first (the PATH.old of the update before,
 * a PATH.new left). Taken at no less than nothing for each file, as
 * what one frees comes only before its own is written.
 */
LOCAL UD su_need( UD bsize )
{
	char	p[SU_PATH_MAX], pn[SU_PATH_MAX], po[SU_PATH_MAX];
	UD	need = 0, add, freed, sz;
	INT	i;

	for ( i = 0; i < su.nboot; i++ ) {
		CONST SUBOOT	*b = &su.boot[i];
		CONST SUENT	*e = &su.e[b->ent];
		BOOL		has;

		knl_strcpy(p, b->path);
		knl_strcpy(pn, b->path);
		knl_strcat(pn, ".new");
		knl_strcpy(po, b->path);
		knl_strcat(po, ".old");
		has = f_size(p, &sz);
		if ( e->keep && has ) continue;
		add = clus((UD)e->size, bsize) + bsize;	/* and room for its directory entries */
		if ( has && !b->near ) add += clus(sz, bsize);
		freed = 0;
		if ( f_size(pn, &sz) ) freed += clus(sz, bsize);
		if ( has && f_size(po, &sz) ) freed += clus(sz, bsize);
		if ( add > freed ) need += add - freed;
	}
	return need;
}

/* Whether the file at path is already the entry's bytes */
LOCAL BOOL file_same( CONST char *path, CONST SUENT *e )
{
	T_FSTAT	st;
	UB	*a, *b;
	UD	at;
	SZ	n;
	INT	fd;
	BOOL	same = TRUE;

	if ( b_stat(path, &st) < E_OK || st.size != (UD)e->size ) return FALSE;
	a = (UB *)Kmalloc(SU_CHUNK);
	b = (UB *)Kmalloc(SU_CHUNK);
	fd = b_open(path, O_RDONLY);
	if ( a == NULL || b == NULL || fd < 0 ) same = FALSE;
	for ( at = 0; same && at < (UD)e->size; at += (UD)n ) {
		n = ( (UD)e->size - at > SU_CHUNK ) ? SU_CHUNK : (SZ)( (UD)e->size - at );
		if ( fs_read(fd, a, n) != (INT)n || ent_read(e, at, b, n) < E_OK
		  || !same_bytes(a, b, n) ) {
			same = FALSE;
		}
	}
	if ( fd >= 0 ) fs_close(fd);
	if ( a != NULL ) Kfree(a);
	if ( b != NULL ) Kfree(b);
	return same;
}

/* The directories a path of the boot partition is in, made when missing */
LOCAL void dirs_for( CONST char *path )
{
	char	d[SU_PATH_MAX];
	INT	i;

	for ( i = (INT)knl_strlen(su.onto ? "" : su_root) + 1; path[i] != 0; i++ ) {
		if ( path[i] == '/' ) {
			knl_memcpy(d, path, (SZ)i);
			d[i] = 0;
			(void)b_mkdir(d);
		}
	}
}

/* The bytes of a file written to path whole, made sure to be on the medium: an entry's, or those of from_fd */
LOCAL ER file_write( CONST char *path, CONST SUENT *e, INT from_fd, UD size )
{
	UB	*b = (UB *)Kmalloc(SU_CHUNK);
	UD	at;
	SZ	n;
	INT	fd;
	ER	er = E_OK;

	if ( b == NULL ) return E_NOMEM;
	dirs_for(path);
	fd = b_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) {
		Kfree(b);
		return (ER)fd;
	}
	for ( at = 0; er >= E_OK && at < size; at += (UD)n ) {
		n = ( size - at > SU_CHUNK ) ? SU_CHUNK : (SZ)( size - at );
		if ( from_fd >= 0 ) {
			er = ( fs_read(from_fd, b, n) == (INT)n ) ? E_OK : E_IO;
		} else {
			er = ent_read(e, at, b, n);
		}
		if ( er >= E_OK && fs_write(fd, b, n) != (INT)n ) er = E_IO;
	}
	if ( er >= E_OK ) er = fs_fsync(fd);
	fs_close(fd);
	Kfree(b);
	return er;
}

/*
 * Step of a boot file: PATH.new written, unless PATH is already the new
 * one (or one kept is there). The PATH.old of the update before is
 * deleted first while PATH is there. A file the loader reads, left
 * between its two renames (no PATH): when PATH.new is the package's the
 * commit finishes it; otherwise PATH.old, the one the loader then
 * reads, is put back first, so that PATH.new is never written while it
 * is what the loader would read.
 */
LOCAL ER boot_stage( CONST SUBOOT *bt )
{
	CONST SUENT	*e = &su.e[bt->ent];
	char		p[SU_PATH_MAX], pn[SU_PATH_MAX], po[SU_PATH_MAX];
	ER		er;

	knl_strcpy(p, bt->path);
	knl_strcpy(pn, bt->path);
	knl_strcat(pn, ".new");
	knl_strcpy(po, bt->path);
	knl_strcat(po, ".old");
	if ( bt->near && !f_size(p, NULL) ) {
		if ( file_same(pn, e) ) {
			return E_OK;
		}
		if ( f_size(po, NULL) ) {
			er = b_rename(po, p);
			if ( er < E_OK ) return er;
		}
	}
	if ( ( e->keep && f_size(p, NULL) ) || file_same(p, e) ) {
		(void)b_unlink(pn);
		return E_OK;
	}
	if ( f_size(p, NULL) ) (void)b_unlink(po);
	if ( file_same(pn, e) ) {
		return E_OK;
	}
	return file_write(pn, e, -1, (UD)e->size);
}

/* A rename of the commit; the tests stop after so many, as a cut in the power would */
LOCAL ER commit_rename( CONST char *from, CONST char *to, INT *p_n )
{
	if ( su_cut >= 0 && *p_n >= su_cut ) {
		return E_IO;
	}
	(*p_n)++;
	return b_rename(from, to);
}

/*
 * The last step: each PATH.new put in place. One the firmware or the
 * kernel reads: the one there copied to PATH.old, and PATH.new renamed
 * over PATH. One the UEFI loader reads: PATH renamed to PATH.old, then
 * PATH.new to PATH. They go in the order of su.boot, the first kind
 * first.
 */
LOCAL ER boot_commit( void )
{
	char	p[SU_PATH_MAX], pn[SU_PATH_MAX], po[SU_PATH_MAX];
	T_FSTAT	sn;
	UD	sz;
	INT	i, fd, moved = 0, renames = 0;
	ER	er = E_OK;

	(void)fs_sync();			/* everything before, on the medium first */
	for ( i = 0; i < su.nboot && er >= E_OK; i++ ) {
		CONST SUBOOT	*bt = &su.boot[i];
		CONST SUENT	*e = &su.e[bt->ent];

		knl_strcpy(p, bt->path);
		knl_strcpy(pn, bt->path);
		knl_strcat(pn, ".new");
		knl_strcpy(po, bt->path);
		knl_strcat(po, ".old");
		if ( b_stat(pn, &sn) < E_OK ) continue;
		if ( sn.size != (UD)e->size ) {
			er = E_IO;		/* written short: the next start writes it again */
			break;
		}
		if ( f_size(p, &sz) ) {
			(void)b_unlink(po);
			if ( bt->near ) {
				er = commit_rename(p, po, &renames);
			} else {
				fd = b_open(p, O_RDONLY);
				er = ( fd >= 0 ) ? file_write(po, NULL, fd, sz) : (ER)fd;
				if ( fd >= 0 ) fs_close(fd);
			}
		}
		if ( er >= E_OK ) er = commit_rename(pn, p, &renames);
		if ( er >= E_OK ) moved++;
	}
	(void)fs_sync();
	DLOG(APP, (UB *)"TessronOS desktop: system update: %d boot files put in place (%d)\n", moved, (INT)er);
	return er;
}

/* ---------------------------------------------------------------- the steps */

/* One step, the k-th of su.total */
LOCAL ER su_do( INT k )
{
	ER	er;
	INT	i;

	if ( k < su.nobj ) {
		return obj_meta(&su.obj[k]);
	}
	k -= su.nobj;
	if ( k < su.nobj ) {
		return obj_records(&su.obj[k]);
	}
	k -= su.nobj;
	if ( k == 0 ) {
		TS_UUID	box;

		/* what nothing links to, held, so that it is not taken for a 屑実身 */
		for ( i = 0; i < su.nobj; i++ ) {
			d_hold(&su.obj[i].u);
		}
		/* and the list of the system's objects, what システム登録 puts on another disk from */
		if ( su.man == NULL || su.mansz <= 0 ) {
			return E_OK;
		}
		er = ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box);
		if ( er >= E_OK ) er = d_rec_whole(&box, SU_MAN_REC, OB_RT_SYSDATA, 0, su.man, su.mansz);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: system update: the list of the system's objects not written (%d)\n",
				  (INT)er);
		}
		return er;
	}
	k -= 1;
	if ( k < su.nboot ) {
		return boot_stage(&su.boot[k]);
	}
	er = boot_commit();
	if ( er >= E_OK && !su.onto && su_convert() ) {
		/* the system volume converted at the next start, which the new kernel does before it attaches it */
		ER	ec = ob_cnv_request(sys_vol(), TRUE);

		DLOG(APP, (UB *)"TessronOS desktop: system update: the system volume to be converted to version %d (%d)\n",
			  (INT)su.tsfs, (INT)ec);
	}
	if ( er >= E_OK && !su.onto ) {
		note_drop();
		dt_prog_reread();
		DLOG(APP, (UB *)"TessronOS desktop: system update to %s done\n", su.ver);
	}
	return er;
}

EXPORT ER dt_sysup_check( CONST TS_UUID *pkg, UB *text, INT max )
{
	ER	er;

	if ( su.on || !su_try() ) {
		return E_BUSY;
	}
	er = su_open(pkg, text, max, FALSE);
	su_end();
	su_drop();
	return er;
}

/* The package opened (excl: for the update, writers kept out) and the places of its boot files found; *p_need, *p_free the room of /boot */
LOCAL ER su_ready( CONST TS_UUID *pkg, BOOL force, BOOL excl, UD *p_need, UD *p_free )
{
	T_FSSTAT vs;
	ER	er;

	*p_need = 0;
	*p_free = ~(UD)0;
	er = su_open(pkg, NULL, 0, excl);
	if ( er == E_LIMIT && force ) er = E_OK;
	if ( er >= E_OK ) er = su_place();
	if ( er < E_OK ) {
		su_end();
		return er;
	}
	if ( su.nboot > 0 && fs_statvfs(su_root, &vs) >= E_OK ) {
		*p_need = su_need(vs.bsize);
		*p_free = vs.bfree * vs.bsize;
	}
	return E_OK;
}

EXPORT ER dt_sysup_need( CONST TS_UUID *pkg, UD *p_need, UD *p_free )
{
	ER	er;

	if ( su.on || !su_try() ) {
		return E_BUSY;
	}
	er = su_ready(pkg, TRUE, FALSE, p_need, p_free);
	su_end();
	su_drop();
	return er;
}

EXPORT void dt_sysup_test( CONST char *root, INT cut )
{
	CONST char	*r = ( root != NULL && root[0] != 0 ) ? root : "/boot";

	/* a root for the tests: one longer than the paths built below it allow for is not taken */
	if ( knl_strlen(r) >= SU_ROOT_MAX ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: the root %s is longer than %d bytes: not taken\n",
			  r, SU_ROOT_MAX - 1);
		r = "/boot";
	}
	knl_strcpy(su_root, r);
	su_cut = cut;
}

/* ---------------------------------------------------------------- whose things are trusted, and the note of an update */

/* Whether user is the system or a person of the administrators' group */
LOCAL BOOL who_trusted( CONST TS_UUID *user )
{
	BOOL	admin = FALSE;

	if ( ts_uuid_cmp(user, &ob_user_system) == 0 ) {
		return TRUE;
	}
	return (BOOL)( knl_ob_is_user(user, &admin) && admin );
}

#define SU_CHANGE	( OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRWR | OB_OP_PROT | OB_OP_DELETE )

/*
 * Whether only the system and the administrators may change an object:
 * its owner one of them, its group's writing given only when the group
 * is the administrators', none given to the others, and no entry of its
 * list giving a change to anyone else. One without the protection (no
 * owner, as the TADjs Desktop writes them) is everyone's.
 */
LOCAL BOOL sys_only( CONST TS_UUID *u )
{
	T_OBPRT	*prt = knl_ob_prt_get(u);
	BOOL	ok;
	INT	i;

	if ( prt == NULL ) {
		return FALSE;
	}
	ok = (BOOL)( !knl_ob_uuid_zero(&prt->owner) && who_trusted(&prt->owner)
		     && ( prt->mode & 0002 ) == 0
		     && ( ( prt->mode & 0020 ) == 0 || ts_uuid_cmp(&prt->group, &ob_group_admin) == 0 ) );
	for ( i = 0; ok && i < prt->nacl; i++ ) {
		CONST T_OBACE	*a = &prt->acl[i];

		if ( ( a->ops & SU_CHANGE ) == 0 ) continue;
		ok = (BOOL)( ( a->kind == OB_ACE_GROUP && ts_uuid_cmp(&a->who, &ob_group_admin) == 0 )
			     || ( a->kind == OB_ACE_USER && who_trusted(&a->who) ) );
	}
	Kfree(prt);
	return ok;
}

/* Whether the package's owner is the system or an administrator */
LOCAL BOOL pkg_trusted( CONST TS_UUID *pkg )
{
	T_OBPRT	*prt = knl_ob_prt_get(pkg);
	BOOL	ok = (BOOL)( prt != NULL && !knl_ob_uuid_zero(&prt->owner) && who_trusted(&prt->owner) );

	if ( prt != NULL ) Kfree(prt);
	return ok;
}

/*
 * The package agreed to made the system's, when it is a person's: the
 * system is made from it now, so the person who brought it no longer
 * changes it, and the next start may take the update up from it. Read
 * by everyone, as the system's objects are; its list and its records'
 * limits go with the rest of what the person gave it.
 */
LOCAL void pkg_take( CONST TS_UUID *pkg )
{
	T_OBPRT	*prt, *np;
	ER	er = E_NOMEM;

	if ( pkg_trusted(pkg) ) {
		return;
	}
	prt = knl_ob_prt_get(pkg);
	np = knl_ob_prt_new(0, 0);
	if ( np != NULL ) {
		np->owner = ob_user_system;
		np->group = ob_group_admin;
		np->mode = 0644;
		np->attr = ( prt != NULL ) ? prt->attr : 0;
		er = ob_set_prt(pkg, np);
		Kfree(np);
	}
	if ( prt != NULL ) Kfree(prt);
	DLOG(APP, (UB *)"TessronOS desktop: system update: the package made the system's (%d)\n", (INT)er);
}

LOCAL CONST char	su_hex[] = "0123456789abcdef";

/* The record of the system box of the subtype sub, -1 none; *p_n how many records the box has */
LOCAL INT sys_rec( CONST TS_UUID *box, UINT sub, INT *p_n )
{
	T_OBREC	*rec = NULL;
	INT	n = om_obj_records_all(box, &rec), i, at = -1;

	for ( i = 0; i < n; i++ ) {
		if ( rec[i].rt == OB_RT_SYSDATA && rec[i].sub == sub && rec[i].recno > SU_MAN_REC ) {
			at = rec[i].recno;
			break;
		}
	}
	if ( rec != NULL ) Kfree(rec);
	if ( p_n != NULL ) *p_n = ( n > 0 ) ? n : 0;
	return at;
}

/* The record of the system box that is the note, -1 none; *p_n how many records the box has */
LOCAL INT note_rec( CONST TS_UUID *box, INT *p_n )
{
	return sys_rec(box, SU_NOTE_SUB, p_n);
}

/*
 * The note of an update written: the package and its hash. It comes
 * after the list of the system's objects (SU_MAN_REC), which an update
 * writes in its own place, so a box without the list is given an empty
 * one first.
 */
LOCAL ER note_put( CONST TS_UUID *pkg, CONST UB *sha )
{
	char	t[sizeof(SU_NOTE_PKG) + TS_UUID_STRLEN + sizeof(SU_NOTE_HASH) + 2 * OB_SHA256_LEN + 8];
	TS_UUID	box;
	INT	at, n = 0, k, i;
	ER	er;

	er = ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box);
	if ( er < E_OK ) return er;
	knl_strcpy(t, SU_NOTE_PKG "\t");
	k = (INT)knl_strlen(t);
	er = ts_uuid_to_str(pkg, t + k, TS_UUID_STRLEN + 1);
	if ( er < E_OK ) return er;
	knl_strcat(t, "\n" SU_NOTE_HASH "\t");
	k = (INT)knl_strlen(t);
	for ( i = 0; i < OB_SHA256_LEN; i++ ) {
		t[k++] = su_hex[sha[i] >> 4];
		t[k++] = su_hex[sha[i] & 15];
	}
	t[k++] = '\n';
	t[k] = 0;
	at = note_rec(&box, &n);
	if ( at < 0 ) {
		for ( er = E_OK; er >= E_OK && n <= SU_MAN_REC; n++ ) {
			er = om_obj_record_put(&box, n, OB_RT_SYSDATA, 0, (CONST UB *)"", 0);
		}
		if ( er < E_OK ) return er;
		at = n;
	}
	return om_obj_record_put(&box, at, OB_RT_SYSDATA, SU_NOTE_SUB, (CONST UB *)t, (SZ)k);
}

/* The note taken off: the update is done, or not to be taken up */
LOCAL void note_drop( void )
{
	TS_UUID	box;
	INT	at;
	ID	key;

	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK || ( at = note_rec(&box, NULL) ) < 0 ) {
		return;
	}
	key = ob_opn_obj(&box, OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
	if ( key > 0 ) {
		(void)ob_del_rec(key, at);
		ob_cls_obj(key);
	}
}

/* A digit of a hash, -1 when it is none */
LOCAL INT hexval( char c )
{
	return ( c >= '0' && c <= '9' ) ? c - '0' : ( c >= 'a' && c <= 'f' ) ? c - 'a' + 10
	     : ( c >= 'A' && c <= 'F' ) ? c - 'A' + 10 : -1;
}

/*
 * The note read: TRUE with the package and its hash. *p_any: whether
 * the box has a note at all, one that does not read among them.
 */
LOCAL BOOL note_get( TS_UUID *pkg, UB *sha, BOOL *p_any )
{
	char	v[2 * OB_SHA256_LEN + 8];
	TS_UUID	box;
	UB	*t;
	SZ	size = 0;
	INT	at, i, hi, lo;
	BOOL	ok;

	*p_any = FALSE;
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK || ( at = note_rec(&box, NULL) ) < 0 ) {
		return FALSE;
	}
	*p_any = TRUE;
	t = om_obj_record(&box, at, &size);
	if ( t == NULL ) return FALSE;
	ok = (BOOL)( cf_get(t, (INT)size, SU_NOTE_PKG, 0, v, sizeof(v)) && ts_str_to_uuid(v, pkg) >= E_OK
		     && cf_get(t, (INT)size, SU_NOTE_HASH, 0, v, sizeof(v))
		     && knl_strlen(v) == 2 * OB_SHA256_LEN );
	for ( i = 0; ok && i < OB_SHA256_LEN; i++ ) {
		hi = hexval(v[2 * i]);
		lo = hexval(v[2 * i + 1]);
		ok = (BOOL)( hi >= 0 && lo >= 0 );
		if ( ok ) sha[i] = (UB)( ( hi << 4 ) | lo );
	}
	Kfree(t);
	return ok;
}

EXPORT BOOL dt_sysup_noted( TS_UUID *p_pkg )
{
	UB	sha[OB_SHA256_LEN];
	TS_UUID	pkg;
	BOOL	any;

	if ( !note_get(&pkg, sha, &any) ) {
		return any;
	}
	if ( p_pkg != NULL ) *p_pkg = pkg;
	return TRUE;
}

/*
 * agreed: NULL to begin an update, the hash of the note to take one up
 * again (E_ILUSE when the package is not what it was)
 */
LOCAL ER su_begin( CONST TS_UUID *pkg, BOOL force, ID pid, INT *p_total, CONST UB *agreed )
{
	UD	need, room;
	ER	er;

	if ( su.on ) {
		return E_BUSY;
	}
	er = su_ready(pkg, force, TRUE, &need, &room);
	if ( er < E_OK ) {
		return er;
	}
	if ( room < need ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: %s has %d KB free, %d KB needed\n",
			  su_root, (INT)( room / 1024 ), (INT)( need / 1024 ));
		su_end();
		return E_NOMEM;
	}
	/* what is put on, held with the writers kept out from here to the last step */
	er = knl_ob_rec_sha256(su.key, SU_PKG_REC, su.sha);
	if ( er >= E_OK && agreed != NULL && !same_bytes(agreed, su.sha, OB_SHA256_LEN) ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: the package is not the one agreed to: not taken up\n");
		er = E_ILUSE;
	}
	if ( er >= E_OK && agreed == NULL ) {
		pkg_take(pkg);
		er = note_put(pkg, su.sha);
	}
	if ( er < E_OK ) {
		su_end();
		return er;
	}
	su.on = TRUE;
	su.pid = pid;
	DLOG(APP, (UB *)"TessronOS desktop: system update to %s begun, %d objects, %d boot files\n",
		  su.ver, su.nobj, su.nboot);
	if ( p_total != NULL ) *p_total = su.total;
	return E_OK;
}

LOCAL ER su_step( ID pid, INT *p_done, INT *p_total )
{
	UD	t0 = 0, t = 0;
	ER	er = E_OK;

	if ( !su.on ) {
		return E_NOEXS;
	}
	if ( pid != su.pid ) {
		return E_OACV;
	}
	(void)ts_get_mono(&t0);
	do {
		er = su_do(su.done);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: system update: step %d of %d failed (%d)\n",
				  su.done, su.total, (INT)er);
			break;
		}
		su.done++;
		(void)ts_get_mono(&t);
	} while ( su.done < su.total && t - t0 < SU_STEP_NS );
	if ( p_done != NULL ) *p_done = su.done;
	if ( p_total != NULL ) *p_total = su.total;
	if ( er < E_OK || su.done >= su.total ) {
		su_end();			/* failed: the note stays, and the next start does it again */
	}
	return er;
}

LOCAL ER sysup_begin( CONST TS_UUID *pkg, BOOL force, ID pid, INT *p_total, CONST UB *agreed )
{
	ER	er;

	if ( !su_try() ) {
		return E_BUSY;			/* dt_sysup_onto is under way */
	}
	er = su_begin(pkg, force, pid, p_total, agreed);
	su_drop();
	return er;
}

EXPORT ER dt_sysup_begin( CONST TS_UUID *pkg, BOOL force, ID pid, INT *p_total )
{
	return sysup_begin(pkg, force, pid, p_total, NULL);
}

EXPORT ER dt_sysup_step( ID pid, INT *p_done, INT *p_total )
{
	ER	er;

	if ( !su_try() ) {
		return E_BUSY;
	}
	er = su_step(pid, p_done, p_total);
	su_drop();
	return er;
}

EXPORT ER dt_sysup_run( CONST TS_UUID *pkg, BOOL force )
{
	INT	done = 0, total = 0;
	ER	er = dt_sysup_begin(pkg, force, 0, &total);

	while ( er >= E_OK && done < total ) {
		er = dt_sysup_step(0, &done, &total);
	}
	return er;
}

/*
 * The system is updated with nobody else logged in (design 8.7.8): the
 * persons logged in beside the asking process's are named, the person
 * told that what they have not saved is lost, and once agreed their
 * sessions are logged out of, as ほかの利用者をログアウト does it, before
 * anything is put on. The request waits for its session to be the one on
 * the screen, so the question is over its first window. E_ABORT when it
 * is not agreed to.
 */
LOCAL ER su_others( ID pid )
{
	ID	sid = knl_ses_of(( pid > 0 ) ? pid : 0);
	DTWIN	*host = dt_first_win();
	UB	*names, *l1;
	INT	n;
	BOOL	yes;

	names = dt_ses_others_names(sid, &n);
	if ( n == 0 ) {
		return E_OK;
	}
	if ( names == NULL || host == NULL ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: %d others logged in, no %s to ask with\n",
			  n, ( names == NULL ) ? "memory" : "window");
		if ( names != NULL ) Kfree(names);
		return ( names == NULL ) ? E_NOMEM : E_OBJ;
	}
	l1 = dt_cat("ほかに", (CONST char *)names, "がログインしています。", NULL);
	Kfree(names);
	yes = dt_confirm(host, ( l1 != NULL ) ? (CONST char *)l1 : "ほかの利用者がログインしています。",
			 "更新の前にログアウトさせます。保存していないデータは失われます。", "取消", "ログアウト");
	if ( l1 != NULL ) Kfree(l1);
	if ( !yes ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: the others logged in stay: not begun\n");
		return E_ABORT;
	}
	dt_ses_others_end(sid);
	return E_OK;
}

EXPORT ER dt_sysup_req( CONST T_DTREQ *rq, T_DTANS *an, ID pid )
{
	INT	done = 0, total = 0;
	ER	er;

	switch ( rq->recno ) {
	case DT_SYSUP_CHECK: {
		/* two versions (DT_VER_MAX each at most) and the convert flag, tab-separated */
		UB	t[DT_VER_MAX * 2 + 4];

		t[0] = 0;
		er = dt_sysup_check(&rq->target, t, sizeof(t));
		if ( t[0] != 0 ) (void)dt_ans_cat(an, t, -1);
		return er;
	}
	case DT_SYSUP_BEGIN: {
		ID	guard;

		if ( su.on ) {
			return E_BUSY;
		}
		/* the package as it is when the administrator agrees: no writer comes in from here */
		guard = ob_opn_obj(&rq->target, OB_OP_READ | OB_O_WEXCL);
		if ( guard <= 0 ) {
			return ( guard == E_BUSY ) ? E_BUSY : E_OBJ;
		}
		er = E_OK;
		if ( !knl_ob_pid_admin(pid) ) {
			er = dt_admin_ask(pid, (CONST UB *)"システムの更新", &rq->win);
		}
		if ( er >= E_OK ) er = su_others(pid);
		if ( er >= E_OK ) er = dt_sysup_begin(&rq->target, (BOOL)( rq->flags & 1 ), pid, &total);
		ob_cls_obj(guard);
		an->how = (UINT)total;
		return er;
	}
	case DT_SYSUP_STEP:
		er = dt_sysup_step(pid, &done, &total);
		an->how = (UINT)done;
		an->flags = (UINT)total;
		return er;
	default:
		return E_PAR;
	}
}

/* The update not taken up at the start: the note off, said, and the person told why */
LOCAL void resume_refused( DTWIN *d, CONST char *why, CONST char *line1 )
{
	note_drop();
	DLOG(APP, (UB *)"TessronOS desktop: system update: not taken up: %s\n", why);
	if ( d != NULL ) {
		dt_tell(d, line1, "システムのパッケージを〈バージョン〉にもう一度ドロップしてください。");
	}
}

/*
 * At the start: an update the system box's note says was begun and not
 * ended (the power went, or the system stopped) is done again from its
 * first step, and the person is told to start the system again. Only
 * what the administrator agreed to is taken up: the note where only the
 * system and the administrators write, the package theirs, and its hash
 * the one noted. A SYSUP line of the machine's settings, which any
 * person may write, is taken off and not acted on.
 */
EXPORT void dt_sysup_resume( DTWIN *d )
{
	char	v[TS_UUID_STRLEN + 8];
	UB	sha[OB_SHA256_LEN];
	TS_UUID	pkg, box;
	T_OBREF	r;
	INT	done = 0, total = 0;
	BOOL	any;
	ER	er;

	if ( wm_dev_conf_get(SU_KEY, v, sizeof(v)) && v[0] != 0 ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: SYSUP %s of the machine's settings not taken: any person may write there\n",
			  v);
		(void)wm_dev_conf_put(SU_KEY, "");
		if ( d != NULL ) {
			dt_tell(d, "システムの更新の記録がだれでも書ける所にあったので、更新を続けませんでした。",
				"更新が途中だったときは、システムのパッケージを〈バージョン〉にもう一度ドロップしてください。");
		}
	}
	if ( !note_get(&pkg, sha, &any) ) {
		if ( any ) {
			resume_refused(d, "the note does not read", "システムの更新が途中で止まっていますが、更新の記録を読めません。");
			return;
		}
		(void)dt_sysup_fill();		/* the first start of a version: the links its update could not give */
		return;
	}
	(void)ts_uuid_to_str(&pkg, v, sizeof(v));
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK || !sys_only(&box) ) {
		resume_refused(d, "the system box may be written by others than the administrators",
			       "システムの更新の記録を、管理者でない人も書き換えられるので、更新を続けませんでした。");
		return;
	}
	if ( ob_ref_obj(&pkg, &r) < E_OK ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update: the package %s is gone\n", v);
		resume_refused(d, "no package", "システムの更新が途中で止まっていますが、パッケージが見つかりません。");
		return;
	}
	if ( !pkg_trusted(&pkg) ) {
		resume_refused(d, "the package is neither the system's nor an administrator's",
			       "システムのパッケージの持ち主がシステムでも管理者でもないので、更新を続けませんでした。");
		return;
	}
	DLOG(APP, (UB *)"TessronOS desktop: system update: resumed\n");
	er = sysup_begin(&pkg, TRUE, 0, &total, sha);
	if ( er == E_ILUSE ) {
		resume_refused(d, "the package changed since it was agreed to",
			       "システムのパッケージが更新を承認したときと変わっているので、更新を続けませんでした。");
		return;
	}
	if ( er == E_OBJ || er == E_NOSPT ) {
		/* not a package to be put on here (broken, or another machine's): no start does better */
		DLOG(APP, (UB *)"TessronOS desktop: system update: the package %s cannot be put on (%d)\n", v, (INT)er);
		resume_refused(d, "the package cannot be put on", "システムの更新が途中で止まっていますが、パッケージを読めません。");
		return;
	}
	while ( er >= E_OK && done < total ) {
		er = dt_sysup_step(0, &done, &total);
	}
	if ( d == NULL ) {
		return;
	}
	if ( er >= E_OK ) {
		dt_tell(d, "途中で止まっていたシステムの更新を終えました。",
			"システムを再起動すると新しいバージョンになります。");
	} else {
		dt_tell(d, "途中で止まっていたシステムの更新を続けられませんでした。",
			"次に起動したときにもう一度続けます。");
	}
}

/* ---------------------------------------------------------------- onto the system volume of another disk */

/* The list of the system's objects a volume of the native store keeps, the caller's to Kfree; NULL none */
LOCAL UB *man_of( ID vol, SZ *p_size )
{
	TS_UUID	box;

	*p_size = 0;
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK ) return NULL;
	return v_record(vol, &box, SU_MAN_REC, p_size);
}

/* What a list says: a system's, and of this machine and processor; its version in ver */
LOCAL BOOL man_parse( CONST UB *man, SZ size, T_JSON *root, UB *ver, INT max )
{
	UB	s[48];

	ver[0] = 0;
	return (BOOL)( man != NULL && js_parse(man, (INT)size, root) >= E_OK
		    && js_get_str(root, "kind", s, sizeof(s)) > 0 && name_is(s, "system")
		    && js_get_str(root, "version", ver, max) > 0 && dt_ver_num(ver) >= 0
		    && js_get_str(root, "machine", s, sizeof(s)) > 0 && name_is(s, SU_MACHINE)
		    && js_get_str(root, "arch", s, sizeof(s)) > 0 && name_is(s, SU_ARCH) );
}

/* ---------------------------------------------------------------- the links an update could not give */

/* The version the note of the links filled says, in ver (max bytes): FALSE when there is none */
LOCAL BOOL fill_get( CONST TS_UUID *box, UB *ver, INT max )
{
	UB	*t;
	SZ	size = 0;
	INT	at = sys_rec(box, SU_FILL_SUB, NULL);
	BOOL	ok;

	ver[0] = 0;
	if ( at < 0 ) return FALSE;
	t = om_obj_record(box, at, &size);
	if ( t == NULL ) return FALSE;
	ok = cf_get(t, (INT)size, SU_FILL_VER, 0, (char *)ver, max);
	Kfree(t);
	return ok;
}

/* The note of the links filled made to say ver, written over the one there or put after the others */
LOCAL ER fill_put( CONST TS_UUID *box, CONST UB *ver )
{
	char	t[sizeof(SU_FILL_VER) + DT_VER_MAX + 4];
	INT	at, n = 0, k, i;

	knl_strcpy(t, SU_FILL_VER "\t");
	k = (INT)knl_strlen(t);
	for ( i = 0; i < DT_VER_MAX - 1 && ver[i] != 0; i++ ) t[k++] = (char)ver[i];
	t[k++] = '\n';
	t[k] = 0;
	at = sys_rec(box, SU_FILL_SUB, &n);
	if ( at < 0 ) {
		if ( n <= SU_MAN_REC ) return E_OBJ;	/* no list: nothing was filled from it */
		at = n;
	}
	return om_obj_record_put(box, at, OB_RT_SYSDATA, SU_FILL_SUB, (CONST UB *)t, (SZ)knl_strlen(t));
}

/* The links of box to the objects of arr (the list's "outer_links" of it) it lacks and whose objects there are: how many were added */
LOCAL INT fill_box( CONST TS_UUID *box, CONST T_JSON *arr )
{
	UB	*cur, us[TS_UUID_STRLEN + 1];
	TS_UUID	*has = NULL, t;
	T_JSON	it;
	T_OBREF	r;
	SZ	csz = 0;
	INT	nh = 0, k, added = 0;
	ER	er;

	if ( ob_ref_obj(box, &r) < E_OK ) return 0;	/* a box the person deleted: not made again here */
	cur = om_obj_record(box, 0, &csz);
	if ( cur != NULL ) {
		nh = om_store_links(cur, csz, NULL, 0);
		has = ( nh > 0 ) ? (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)nh) : NULL;
		nh = ( has != NULL ) ? om_store_links(cur, csz, has, nh) : 0;
		Kfree(cur);
	}
	for ( it.s = NULL; js_next(arr, &it); ) {
		if ( js_str(&it, us, sizeof(us)) != TS_UUID_STRLEN || ts_str_to_uuid((CONST char *)us, &t) < E_OK
		  || ts_uuid_cmp(&t, box) == 0 || ob_ref_obj(&t, &r) < E_OK ) {
			continue;			/* an object there is not, now either */
		}
		for ( k = 0; k < nh && ts_uuid_cmp(&has[k], &t) != 0; k++ ) ;
		if ( k < nh ) continue;			/* linked already */
		er = om_obj_link_add(box, &t);
		if ( er >= E_OK ) {
			added++;
		} else {
			DLOG(APP, (UB *)"TessronOS desktop: system update: a link to %s not given (%d)\n", us, (INT)er);
		}
	}
	if ( has != NULL ) Kfree(has);
	return added;
}

EXPORT INT dt_sysup_fill( void )
{
	UB	*man, ver[DT_VER_MAX], now[DT_VER_MAX], done[DT_VER_MAX], us[TS_UUID_STRLEN + 1];
	TS_UUID	box, b;
	T_JSON	root, links, outer, it, arr;
	SZ	msz = 0;
	INT	added = 0, nbox = 0, k;
	ER	er;

	if ( su.on || ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK || note_rec(&box, NULL) >= 0 ) {
		return 0;				/* an update under way: its end first */
	}
	man = om_obj_record(&box, SU_MAN_REC, &msz);
	if ( man == NULL ) return 0;
	sys_version(now, sizeof(now));
	if ( !man_parse(man, msz, &root, ver, sizeof(ver)) || now[0] == 0 || !name_is(ver, (CONST char *)now)
	  || ( fill_get(&box, done, sizeof(done)) && name_is(done, (CONST char *)now) ) ) {
		Kfree(man);
		return 0;				/* the list of another version, or filled once */
	}
	if ( js_get(&root, SU_OUTER, &outer) >= E_OK && js_get(&root, "links", &links) >= E_OK ) {
		for ( it.s = NULL; js_next(&links, &it); ) {
			if ( js_str(&it, us, sizeof(us)) != TS_UUID_STRLEN || ts_str_to_uuid((CONST char *)us, &b) < E_OK
			  || js_get(&outer, (CONST char *)us, &arr) < E_OK ) {
				continue;
			}
			k = fill_box(&b, &arr);
			if ( k > 0 ) nbox++;
			added += k;
		}
	}
	Kfree(man);
	er = fill_put(&box, now);
	DLOG(APP, (UB *)"TessronOS desktop: system update: %s's first start: %d links given to %d boxes (%d)\n",
		  now, added, nbox, (INT)er);
	return ( er < E_OK ) ? (INT)er : added;
}

LOCAL INT	su_ecap = 0;		/* room of su.e while it is made from a volume */

/* One entry more of the table made from a volume, its name the UUID's and rest */
LOCAL SUENT *ent_new( CONST TS_UUID *u, CONST char *rest, INT what, UD size )
{
	SUENT	*n;
	char	us[TS_UUID_STRLEN + 1];
	INT	k;

	if ( size > 0xFFFFFFFFULL ) {
		return NULL;			/* more than a package's entry holds: not a system's */
	}
	if ( su.n >= su_ecap ) {
		INT	cap = ( su_ecap == 0 ) ? 1024 : su_ecap * 2;

		n = (SUENT *)Kmalloc(sizeof(SUENT) * (SZ)cap);
		if ( n == NULL ) return NULL;
		if ( su.e != NULL ) {
			knl_memcpy(n, su.e, sizeof(SUENT) * (SZ)su.n);
			Kfree(su.e);
		}
		su.e = n;
		su_ecap = cap;
	}
	n = &su.e[su.n];
	knl_memset(n, 0, sizeof(*n));
	k = 0;
	if ( u != NULL ) {
		(void)ts_uuid_to_str(u, us, sizeof(us));
		for ( ; us[k] != 0; k++ ) n->name[k] = (UB)us[k];
		n->u = *u;
	}
	for ( ; *rest != 0 && k < SU_ENAME - 1; rest++ ) n->name[k++] = (UB)*rest;
	if ( *rest != 0 ) {
		return NULL;			/* a name longer than an entry's */
	}
	n->name[k] = 0;
	n->what = what;
	n->size = (UW)size;
	su.n++;
	return n;
}

/* The entries of one object of the source volume: its metadata, icon, records and resources */
LOCAL ER ents_of( CONST TS_UUID *u )
{
	T_RREC	*r = NULL;
	UB	*b, *names;
	char	rn[16];
	SZ	sz = 0, at;
	INT	n, i, cnt = 0, len;
	SUENT	*e;
	ER	er = E_OK;

	knl_wdog_alive();		/* looked at from the desktop's loop too (DT_SI_KEEPQ) */
	b = NULL;
	len = knl_tsfs_meta_all(su.svol, u, 0, &b, NULL);
	if ( b != NULL ) Kfree(b);
	if ( len < 0 || ent_new(u, ".json", E_META, (UD)len) == NULL ) return ( len < 0 ) ? (ER)len : E_NOMEM;
	b = vicon_bytes(su.svol, u, &sz);
	if ( b != NULL ) {
		Kfree(b);
		if ( ent_new(u, ".ico", E_ICON, (UD)sz) == NULL ) return E_NOMEM;
	}
	n = v_records(su.svol, u, &r);
	for ( i = 0; i < n; i++ ) {
		if ( r[i].recno > SU_MAN_REC && ( r[i].sub == SU_NOTE_SUB || r[i].sub == SU_FILL_SUB ) && sys_box(u) ) {
			continue;		/* the running system's notes, not the system's objects */
		}
		(void)tm_sprintf((UB *)rn, (UB *)"_%d.bin", r[i].recno);
		e = ent_new(u, rn, r[i].recno, r[i].size);
		if ( e == NULL ) {
			er = E_NOMEM;
			break;
		}
		e->rt = r[i].rt;
		e->sub = r[i].sub;
	}
	if ( r != NULL ) Kfree(r);
	if ( n < 0 ) return (ER)n;
	if ( er < E_OK ) return er;

	names = (UB *)Kmalloc(16384);
	if ( names == NULL ) return E_NOMEM;
	if ( knl_tsfs_res_lst(su.svol, u, names, 16384, &cnt) < E_OK ) cnt = 0;
	for ( at = 0, i = 0; i < cnt && er >= E_OK; i++ ) {
		CONST UB	*nm = names + at;

		at += knl_strlen((CONST char *)nm) + 1;
		b = vres_bytes(su.svol, u, nm, &sz);
		if ( b == NULL ) continue;
		Kfree(b);
		if ( ent_new(u, (CONST char *)nm, E_RES, (UD)sz) == NULL ) er = E_NOMEM;
	}
	Kfree(names);
	return er;
}

/*
 * The session made from the running volume: the objects its list names,
 * as an update takes a package's, and the boot files of the tree
 */
LOCAL ER su_open_vol( CONST T_SUBOOTF *bf, INT nbf, T_SUONTO *res )
{
	T_JSON	root, list, it;
	T_FSTAT	st;
	SUENT	*e;
	INT	room, i, k;
	ER	er;

	su.man = man_of(su.svol, &su.mansz);
	if ( !man_parse(su.man, su.mansz, &root, su.ver, sizeof(su.ver)) ) {
		res->why = DT_SU_R_NOLIST;
		return E_NOEXS;
	}
	knl_strcpy((char *)res->ver, (CONST char *)su.ver);
	room = ( js_get(&root, "objects", &list) >= E_OK ) ? js_count(&list) : 0;
	su.obj = (SUOBJ *)Kmalloc(sizeof(SUOBJ) * (SZ)( room + 1 ));
	if ( su.obj == NULL ) {
		return E_NOMEM;
	}
	for ( it.s = NULL; room > 0 && su.nobj < room && js_next(&list, &it); ) {
		UB	us[TS_UUID_STRLEN + 1];
		TS_UUID	u;

		if ( js_str(&it, us, sizeof(us)) != TS_UUID_STRLEN
		  || ts_str_to_uuid((CONST char *)us, &u) < E_OK ) continue;
		for ( k = 0; k < su.nobj && ts_uuid_cmp(&su.obj[k].u, &u) != 0; k++ ) ;
		if ( k < su.nobj ) continue;
		if ( knl_tsfs_exists(su.svol, &u) < E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: system update: %s of the list is not on the system volume\n", us);
			continue;
		}
		er = ents_of(&u);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: system update: %s cannot be read (%d)\n", us, (INT)er);
			return er;
		}
		su.obj[su.nobj].u = u;
		su.obj[su.nobj].how = listed(&root, "keep", us) ? U_KEEP
				    : listed(&root, "links", us) ? U_LINKS : U_SYSTEM;
		su.nobj++;
	}
	/* every boot file the caller names, its source path whole */
	if ( nbf > 0 ) {
		su.bsrc = (char **)Kcalloc((SZ)nbf, sizeof(char *));
		if ( su.bsrc == NULL ) return E_NOMEM;
		su.nbsrc = nbf;
	}
	for ( i = 0; i < nbf; i++ ) {
		char	nm[PKG_NAME];
		INT	sl = (INT)knl_strlen(bf[i].name);

		if ( fs_stat(bf[i].src, &st) < E_OK || ( st.mode & FS_IFMT ) != FS_IFREG ) continue;
		if ( sl > PKG_NAME - 6 ) {
			/* the name an entry of the package's table holds (PKG_NAME): said, not cut */
			DLOG(APP, (UB *)"TessronOS desktop: system update: the boot file %s has a name longer than %d bytes\n",
				  bf[i].name, PKG_NAME - 6);
			return E_PAR;
		}
		knl_strcpy(nm, "boot/");
		knl_strcpy(nm + 5, bf[i].name);
		e = ent_new(NULL, nm, E_BOOT, st.size);
		if ( e == NULL ) return E_NOMEM;
		su.bsrc[i] = (char *)Kmalloc(knl_strlen(bf[i].src) + 1);
		if ( su.bsrc[i] == NULL ) return E_NOMEM;
		knl_strcpy(su.bsrc[i], bf[i].src);
		e->off = (UW)i;
		e->keep = bf[i].keep;
		e->put = TRUE;
	}
	return E_OK;
}

/*
 * The bytes of the target volume the objects take more than now: each
 * object made, whole with its head; each of the system's own there, what
 * its records grow by; one kept or a box, nothing. And room for a record
 * written beside the one it replaces.
 */
LOCAL UD onto_need( void )
{
	T_ROBJ	ro;
	UD	need = SU_ROOM_SLACK, src;
	INT	k, i;

	for ( k = 0; k < su.nobj; k++ ) {
		CONST SUOBJ	*o = &su.obj[k];
		BOOL		has = (BOOL)( ts_ref_obj(su.dvol, &o->u, &ro) >= E_OK );

		if ( has && o->how != U_SYSTEM ) continue;
		for ( src = 0, i = 0; i < su.n; i++ ) {
			if ( su.e[i].what != E_BOOT && ts_uuid_cmp(&su.e[i].u, &o->u) == 0
			  && ( !has || su.e[i].what >= 0 ) ) {
				src += su.e[i].size;
			}
		}
		if ( !has ) {
			need += src + SU_OBJ_ROOM;
		} else if ( src > ro.size ) {
			need += src - ro.size;
		}
	}
	return need;
}

EXPORT ER dt_sysup_onto( CONST char *tsdev, CONST char *espdev, CONST T_SUBOOTF *bf, INT nbf,
			 BOOL run, DT_SUPROG cb, void *ctx, T_SUONTO *res )
{
	T_FSSTAT fst;
	T_RVOL	rv;
	T_JSON	troot;
	TS_UUID	box;
	UB	*tman;
	SZ	tsz = 0;
	ER	er = E_OK;

	knl_memset(res, 0, sizeof(*res));
	if ( su.on || !su_try() ) {
		res->why = DT_SU_R_BUSY;
		return E_OK;
	}
	su_end();
	su_ecap = 0;
	su.onto = TRUE;
	su.bvd = -1;
	(void)ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box);
	su.svol = knl_obfile_vol_of(&box);
	if ( su.svol <= 0 ) {
		res->why = DT_SU_R_NOLIST;
		goto out;
	}
	er = su_open_vol(bf, nbf, res);
	if ( er < E_OK ) {
		if ( res->why != DT_SU_R_OK ) er = E_OK;
		goto out;
	}

	/* the target: a system volume, of a system not newer than this one, of this machine */
	su.dvol = ts_opn_vol(tsdev, TSFS_STORE_BLK);
	if ( su.dvol <= 0 ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update onto %s: the volume cannot be opened (%d)\n",
			  tsdev, (INT)su.dvol);
		su.dvol = 0;
		res->why = DT_SU_R_NOVOL;
		goto out;
	}
	if ( knl_tsfs_exists(su.dvol, &box) < E_OK ) {
		res->why = DT_SU_R_NOSYS;
		goto out;
	}
	tman = man_of(su.dvol, &tsz);
	if ( tman != NULL ) {
		if ( !man_parse(tman, tsz, &troot, res->tver, sizeof(res->tver)) ) {
			res->why = DT_SU_R_FORM;
		} else if ( dt_ver_num(res->tver) > dt_ver_num(su.ver) ) {
			res->why = DT_SU_R_NEWER;
		}
		Kfree(tman);
		if ( res->why != DT_SU_R_OK ) goto out;
	}

	/* its ESP: where each boot file goes, and the room there */
	su.bvd = knl_fs_open_vol("fatfs", espdev, run ? 0 : FS_MNT_RDONLY, 0);
	if ( su.bvd < 0 ) {
		res->why = DT_SU_R_NOESP;
		goto out;
	}
	er = su_place();
	if ( er < E_OK ) goto out;
	if ( fs_fstatvfs(su.bvd, &fst) >= E_OK ) {
		res->esp_need = su_need(fst.bsize);
		res->esp_free = fst.bfree * fst.bsize;
	}
	if ( res->esp_need > res->esp_free ) {
		res->why = DT_SU_R_ESPFULL;
		goto out;
	}
	res->vol_need = onto_need();
	if ( ts_ref_vol(su.dvol, &rv) >= E_OK ) res->vol_free = rv.bfree * rv.bsize;
	if ( res->vol_need > res->vol_free ) {
		res->why = DT_SU_R_VOLFULL;
		goto out;
	}
	res->nobj = su.nobj;
	res->total = su.total;
	DLOG(APP, (UB *)"TessronOS desktop: system update onto %s and %s: %s over %s, %d objects, %d boot files,"
		  " %ld KB of %ld KB, ESP %ld KB of %ld KB\n", tsdev, espdev, su.ver,
		  ( res->tver[0] != 0 ) ? (CONST char *)res->tver : "(no list)", su.nobj, su.nboot,
		  (D)( res->vol_need >> 10 ), (D)( res->vol_free >> 10 ), (D)( res->esp_need >> 10 ),
		  (D)( res->esp_free >> 10 ));
	if ( !run ) goto out;

	/* the steps of an update, in its order: the objects, the holds and the list, then the boot files */
	for ( su.done = 0; su.done < su.total; su.done++ ) {
		er = su_do(su.done);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"TessronOS desktop: system update onto %s: step %d of %d failed (%d)\n",
				  tsdev, su.done, su.total, (INT)er);
			break;
		}
		if ( cb != NULL ) cb(ctx, su.done + 1, su.total);
	}
	if ( er >= E_OK ) er = ts_syn_vol(su.dvol);
	if ( er >= E_OK ) {
		DLOG(APP, (UB *)"TessronOS desktop: system update onto %s to %s done\n", tsdev, su.ver);
	}
out:
	if ( su.bvd >= 0 ) fs_close(su.bvd);
	if ( su.dvol > 0 ) ts_cls_vol(su.dvol);
	su_end();
	su_ecap = 0;
	su_drop();
	if ( run && er >= E_OK && res->why != DT_SU_R_OK ) er = E_OBJ;
	return er;
}
