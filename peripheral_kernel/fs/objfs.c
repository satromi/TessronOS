/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	objfs.c
 *	The world of real objects seen as a tree of files, at "/" (design
 *	5.8.1)
 *
 *	A POSIX program names files by paths; the objects are named by
 *	UUIDs and reached through the links of others. Here the paths start
 *	at one object, "/" (SYSDEF_ROOT), and go from an object to the
 *	objects its links point at, by their names: the file's name an
 *	object taken in from a file keeps ("tessronos.file.name"), otherwise
 *	the object's own name. A second object of the same name is "name~2"
 *	and so on; a '/' in a name is shown as U+FF0F. A name longer than
 *	NAME_MAX (FS_NAME_MAX - 1 bytes) is shortened at a whole letter and
 *	numbered "~1", "~2" ... the same way, so that every name shown is
 *	one a program can hold and give back: opening that name reaches the
 *	object, whose own name is never changed for it. Nothing is shown that
 *	is not an object: "/" links to bin (the commands), dev (the device
 *	objects, kept in step with the devices by devdir_task), home (the
 *	cabinet the desktop opens with), proc (the list of the processes the
 *	process manager keeps, proc_ent) and tmp (emptied at each start, by
 *	the object layer: the list of 機器の設定).
 *
 *	An object is a directory when one of its applications is 仮身一覧,
 *	the キャビネット or the 小物箱, as the objects of the tree are. A
 *	device object is a device of characters: those of devfs.c (null,
 *	tty, ptmx, ptsN ...) open as such; the disk of a medium put in, and
 *	its partitions, open as block devices (blkfile.c), for an
 *	administrator; the others not yet.
 *
 *	The bytes of a file are one record of its object: record 1 of an
 *	object of the file's form (include/ts/xf.h), read and written, and
 *	the executable record of a program, read. Any other stored object --
 *	a document, a figure, a setting -- is its record 0 (the xmlTAD text)
 *	as it was when the file was opened, copied then (doc_open). One
 *	opened to write is changed in that copy only; the copy replaces
 *	record 0 in one change when the file is closed or synced, and only
 *	when it is xmlTAD the object layer's parser takes, and record 0 is
 *	still what was copied (doc_commit): a program that takes a document
 *	for plain text cannot leave it broken or write over a change made
 *	meanwhile. Making a file makes an object of the file's form on the volume
 *	of the directory and links it there; making a directory makes a plain
 *	object of links that opens in 仮身一覧. Removing a name takes the link out of the box: the
 *	object becomes garbage once nothing links to it (TSFS counts them).
 *	Renaming in the same box renames the object; into another box moves
 *	the link. A second name (link) is a second link to the object.
 *
 *	A symbolic link is an object of the file's form whose metadata names
 *	where it leads ("tessronos.file.link", made by xf_symlink): its
 *	record 1 holds the same text, so that a person who opens it sees
 *	where it leads. A walk that meets one goes on from where it leads
 *	(relative to the link's box, or from "/"), with the rest of the
 *	path after it, at most LINK_HOPS times (EX_LOOP past them, ELOOP);
 *	the last name is not followed when the call is about the name
 *	itself (WK_NOFOLLOW: lstat, readlink, unlink, rename, link, making a
 *	name, open with FS_O_NOFOLLOW). ".." in where a link leads is taken
 *	by the letters, as the paths given to the file layer are. A link
 *	whose target lies on another mount (an absolute path there, or ".."
 *	above the root) ends the walk of a path the file layer armed with
 *	EX_XLINK: the file layer looks the path the walk would go on with up
 *	again from its root, the links followed so far counted on
 *	(knl_fs_xl_leave). Other walks keep to objfs and do not find it.
 *
 *	Every call is made with the caller's credentials -- the object layer
 *	judges them -- and no key is kept between calls: an open file may be
 *	shared by several processes, and a key belongs to the process that
 *	opened it. What a box holds is kept as long as neither the box nor
 *	any object it lists has changed (knl_ob_chg_serial, compared each
 *	time it is used) and no volume came or went (knl_obfile_serial), or
 *	until a call
 *	here changes it, so that listing and then looking at each name does
 *	not read every object's metadata again; the box's read right is
 *	asked each time it is used.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/xf.h>
#include <ts/dt.h>
#include <ts/time.h>
#include <ts/json.h>
#include <ts/sysdef.h>
#include <ts/psx.h>
#include <ts/psxid.h>
#include <ts/tsfs.h>
#include <ts/dlog.h>
#include <ts/wm.h>
#include <ts/crc32c.h>
#include "../obj/obj.h"
#include "objalias.h"

#define OBJ_SHOWN	( FS_NAME_MAX - 1 )	/* bytes of a name shown at most: NAME_MAX */
#define OBJ_NUM_ROOM	12		/* "~" and the digits of a number, kept free in a name shortened */
#define OBJ_CACHE_BYTES	( (SZ)8 * 1024 * 1024 )	/* memory the names of the boxes kept take at most */
#define OBJ_BOX_CHAINS	256		/* the boxes kept, found by a hash of their UUIDs; a power of two */
#define OBJ_KEEP_MS	2000

/* What an object is, as a file */
#define K_DIR		1		/* a box */
#define K_FILE		2		/* the file's form: record 1, read and written */
#define K_PROG		3		/* a program: its executable record */
#define K_DOC		4		/* any other stored object: its record 0 (xmlTAD) as text (doc_open) */
#define K_DEV		5		/* a device object: a device of characters */
#define K_LINK		6		/* a symbolic link: where it leads in its metadata */
#define K_ANON		7		/* a process's descriptor that no path names: a pipe, a socket */
#define K_NONE		8		/* a window, a channel: listed, never opened */
#define K_FIFO		9		/* a FIFO: the file's form marked "tessronos.fifo", opened as a pipe (pipefs.c) */
IMPORT ER knl_fifo_open( CONST TS_UUID *u, UINT oflags, T_FILE *f );

#define LINK_HOPS	40		/* links followed in one walk at most, as Linux */
#define WK_NOFOLLOW	0x0001		/* the last name is not followed when it is a link */
#define WK_XLINK	0x0002		/* a link onto another mount ends the walk with EX_XLINK */
#define WK_KEEP		0x0004		/* never EX_XLINK: a walk the file layer did not arm */
#define WK_HOPS_SHIFT	8		/* links followed before the walk began, above the flags */

/* A node a path reaches: always an object */
#define N_OBJ		4

typedef struct {
	UB	*name;			/* the name shown, at most OBJ_SHOWN bytes */
	UB	*base;			/* the name name_show made, before it was numbered: name itself when not */
	UB	*oname;			/* the object's own name, whole, also found by; NULL without */
	UB	*alias;			/* the link's name, whole, when it is not the object's own: shown and found by instead; NULL when it is */
	TS_UUID	u;
	UB	kind;
	BOOL	cut;			/* name shortened from a longer one: it is numbered */
	UW	ser;			/* knl_ob_chg_serial of the object before it was read */
	INT	rec;
	BOOL	exe;			/* K_FILE marked executable: "tessronos.exec" with "tessronos.file" */
	TS_TIME	mtime;
} OENT;

/*
 * What a box holds, as one reading made it: shared by the cache and by
 * the calls looking at it, and freed when the last lets it go
 * (box_put), so that nothing is copied for each name looked up. The
 * entries are found by the name shown, by the object's own name and by
 * the UUID through tables of their hashes (open addressing, entry + 1,
 * 0 for none), so that a name is looked up in a box of any size at once.
 */
typedef struct {
	INT	refs;			/* under ob_mtxid */
	INT	n;
	OENT	*e;
	INT	hcap;			/* slots of each table: a power of two, more than twice n */
	INT	*hn;			/* by the name shown */
	INT	*ho;			/* by the object's own name, entries with one */
	INT	*hu;			/* by the UUID */
	SZ	bytes;			/* the memory it takes, counted against OBJ_CACHE_BYTES */
} OLIST;

/*
 * A box kept: found by its UUID in a chain of ob_chain, and in the order
 * of its last use (ob_newest first), the oldest let go first when the
 * lists kept take more than OBJ_CACHE_BYTES
 */
typedef struct obox {
	struct obox	*next;		/* in its chain */
	struct obox	*newer, *older;
	TS_UUID	box;
	UW	ser;			/* knl_ob_chg_serial of the box before its links were read */
	UW	vser;			/* knl_obfile_serial then */
	OLIST	*l;
} OBOX;

typedef struct {
	UINT	node;			/* N_* */
	TS_UUID	u;
	BOOL	hasparent;
	TS_UUID	parent;
	UB	kind;
	INT	rec;
	BOOL	exe;			/* OENT.exe */
	TS_TIME	mtime;
	UB	name[FS_NAME_MAX];
} ONODE;

/*
 * The objects a walk went through, "/" first and the one it reached
 * last: what names an open file again by the names it has now
 * (of_name_of). u grows as the walk goes deeper; n -1 when there was no
 * memory for it.
 */
typedef struct {
	INT	n, max;
	TS_UUID	*u;
} OCHAIN;

/*
 * What an open file of objfs holds (T_FILE.obj). One open for writing
 * keeps its object open from the first write (or the cut of O_TRUNC)
 * until the last descriptor that names it is closed (h): the closing of
 * the object, which waits until what was written is on the medium
 * (design 7.3), comes once, at close(2), not at each write. The hold is
 * the kernel's, not a process's key, so the descriptors fs_dup makes and
 * those a child is handed share it, and the end of a process (which
 * closes its descriptors, knl_fs_prc_end) lets it go with the last. One
 * open only to read opens the object for each read, so that the objects
 * open at once stay within what TSFS keeps (TSFS_MAX_OD); one whose hold
 * cannot be had (no room) writes as that does too.
 */
typedef struct {
	ONODE	n;
	BOOL	wrote;
	UINT	ops;			/* OB_OP_READ, OB_OP_WRITE: as it was opened */
	T_OBKHOLD h;			/* the object kept open; h.hnd -1 none */
	OCHAIN	ch;			/* the objects it was reached through (Kmalloc'd u, its own) */
	OLIST	*dl;			/* a box: its names as read at offset 0, which getdents goes through */
	/* a document (K_DOC): its record 0 as copied at the open, and what was written to it */
	UB	*db;			/* the copy (Kmalloc'd); NULL when empty */
	UD	dlen, dcap;		/* its length, the room it has */
	UD	d0len;			/* record 0 as copied: its length and its CRC, to see a change */
	UW	d0crc;			/* made to it by another since (doc_commit) */
	BOOL	ddirty;			/* written since it was copied or last put back */
	BOOL	counted;		/* in of_opens (open_add) */
	T_TSFSLZ lz;			/* the logs its making and cutting are to be on the medium in (design 7.3) */
	BOOL	rdhold;			/* h is kept for reading, counted in rd_holds */
} OFILE;

LOCAL OBOX	*ob_chain[OBJ_BOX_CHAINS];
LOCAL OBOX	*ob_newest = NULL, *ob_oldest = NULL;
LOCAL SZ	ob_bytes = 0;		/* of the lists the cache holds */
LOCAL ID	ob_mtxid = 0;
LOCAL TS_TIME	ob_boot = 0;

/* ---------------------------------------------------------------- helpers */

LOCAL INT s_len( CONST UB *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL void s_cpy( UB *d, CONST UB *s, INT max )
{
	INT	i;

	for ( i = 0; i < max - 1 && s[i] != 0; i++ ) d[i] = s[i];
	d[i] = 0;
}

LOCAL BOOL s_same( CONST UB *a, CONST UB *b )
{
	while ( *a != 0 && *a == *b ) { a++; b++; }
	return ( *a == *b );
}

LOCAL UD now_ms( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return ns / 1000000ULL;
}

LOCAL ER fx( ER er )
{
	switch ( er ) {
	  case E_NOEXS:	return EX_NOENT;
	  case E_OACV:	return EX_ACCES;
	  case E_NOMEM:	return EX_NOMEM;
	  case E_LIMIT:	return EX_NOSPC;
	  case E_PAR:	return EX_INVAL;
	  case E_OBJ:	return EX_PERM;
	  case E_NOSPT:	return EX_NOTSUP;
	  case E_RONLY:	return EX_ROFS;
	  case E_BUSY:	return EX_BUSY;
	  case E_DISWAI:
	  case E_RLWAI:	return EX_INTR;
	  default:	return ( er < 0 ) ? EX_IO : er;
	}
}

/*
 * An object that could not be opened: E_LIMIT there is the table of
 * open objects being full, not the volume (EX_NOSPC is what fx gives a
 * write that found no free block)
 */
LOCAL ER fk( ID key )
{
	return ( key == E_LIMIT ) ? EX_MFILE : fx(key);
}

/* "2026-09-26T00:00:00Z" as seconds since 1985-01-01 UTC; 0 when it is not one */
LOCAL TS_TIME iso_time( CONST UB *s )
{
	INT	v[6], i, k = 0;
	D	y, m, d, era, yoe, doy, doe, days;

	for ( i = 0; i < 6; i++ ) {
		INT	n = 0, dig = 0;

		while ( s[k] >= '0' && s[k] <= '9' ) {
			n = n * 10 + ( s[k++] - '0' );
			dig++;
		}
		if ( dig == 0 ) return 0;
		v[i] = n;
		if ( i < 5 ) {
			if ( s[k] == 0 ) return 0;
			k++;
		}
	}
	y = v[0];
	m = v[1];
	d = v[2];
	if ( m <= 2 ) y--;
	era = ( y >= 0 ? y : y - 399 ) / 400;
	yoe = y - era * 400;
	doy = ( 153 * ( m + ( m > 2 ? -3 : 9 ) ) + 2 ) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	days = era * 146097 + doe - 719468;		/* since 1970-01-01 */
	return (TS_TIME)( days * 86400 + v[3] * 3600 + v[4] * 60 + v[5] ) - 473385600LL;
}

LOCAL UD ino_of( CONST TS_UUID *u )
{
	UD	h = 1469598103934665603ULL;
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		h = ( h ^ u->b[i] ) * 1099511628211ULL;
	}
	return h & 0x7FFFFFFFFFFFFFFFULL;
}

LOCAL BOOL uuid_of( CONST char *s, TS_UUID *u )
{
	return ( ts_str_to_uuid(s, u) >= E_OK );
}

/*
 * Whether the caller may do ops to the object: as ob_opn_obj lets it
 * open the object, and as access(2) answers (ob_acc_obj) -- what the
 * process was granted on the object counted with its credentials
 */
LOCAL BOOL may( CONST TS_UUID *u, UINT ops )
{
	return (BOOL)( ob_acc_obj(u, ops) >= E_OK );
}

/* ---------------------------------------------------------------- what an object is */

/* The name of the member whose value v is, in an object that starts at base */
LOCAL INT key_before( CONST UB *base, CONST T_JSON *v, CONST UB **p_key )
{
	CONST UB *p = v->s - 1, *q;

	*p_key = NULL;
	while ( p > base && ( *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ) ) p--;
	if ( p <= base || *p != ':' ) return 0;
	p--;
	while ( p > base && ( *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ) ) p--;
	if ( p <= base || *p != '"' ) return 0;
	for ( q = p - 1; q > base && *q != '"'; q-- ) ;
	if ( *q != '"' ) return 0;
	*p_key = q + 1;
	return (INT)( p - ( q + 1 ) );
}

/* Whether the n bytes at k are the whole of the 0 ended s */
LOCAL BOOL key_is_n( CONST UB *k, INT n, CONST char *s )
{
	INT	i;

	for ( i = 0; i < n && s[i] != 0 && k[i] == (UB)s[i]; i++ ) ;
	return (BOOL)( i == n && s[i] == 0 );
}

/* The names an entry holds let go */
LOCAL void ent_clear( OENT *e )
{
	if ( e->name != NULL && e->name != e->base ) Kfree(e->name);
	if ( e->base != NULL ) Kfree(e->base);
	if ( e->oname != NULL ) Kfree(e->oname);
	if ( e->alias != NULL ) Kfree(e->alias);
	e->name = NULL;
	e->base = NULL;
	e->oname = NULL;
	e->alias = NULL;
}

/* The whole name an entry is found by besides the name shown: the link's own, else the object's */
LOCAL CONST UB *ent_key( CONST OENT *e )
{
	return ( e->alias != NULL ) ? e->alias : e->oname;
}

/* Whether two names of links are the same, NULL (the object's own) only as NULL */
LOCAL BOOL alias_same( CONST UB *a, CONST UB *b )
{
	if ( a == NULL || b == NULL ) return ( a == b );
	return s_same(a, b);
}

LOCAL void ents_free( OENT *e, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) ent_clear(&e[i]);
	Kfree(e);
}

/*
 * The name shown for s, in memory of its own (e->name): a '/' as U+FF0F,
 * none, "." or ".." as "(名前なし)", and one longer than OBJ_SHOWN bytes
 * shortened at a whole letter with room left for its number (e->cut).
 */
LOCAL ER name_show( OENT *e, CONST UB *s )
{
	CONST UB *none = (CONST UB *)"(名前なし)";
	UB	*t;
	INT	i, n = 0, k = 0;

	for ( i = 0; s != NULL && s[i] != 0; i++ ) n += ( s[i] == '/' ) ? 3 : 1;
	n += s_len(none) + 1;
	t = (UB *)Kmalloc((SZ)n);
	if ( t == NULL ) {
		return EX_NOMEM;
	}
	for ( i = 0; s != NULL && s[i] != 0; i++ ) {
		if ( s[i] == '/' ) {
			t[k++] = 0xEF; t[k++] = 0xBC; t[k++] = 0x8F;
		} else {
			t[k++] = s[i];
		}
	}
	t[k] = 0;
	if ( k == 0 || ( k == 1 && t[0] == '.' ) || ( k == 2 && t[0] == '.' && t[1] == '.' ) ) {
		s_cpy(t, none, n);
		k = s_len(t);
	}
	e->cut = FALSE;
	if ( k > OBJ_SHOWN ) {
		k = (INT)knl_utf8_fit(t, k, OBJ_SHOWN - OBJ_NUM_ROOM);
		t[k] = 0;
		e->cut = TRUE;
	}
	e->name = t;
	return EX_OK;
}

/*
 * base and "~v", in memory of its own: base cut at a whole letter as far
 * as the whole must be at most OBJ_SHOWN bytes. NULL when it cannot be had.
 */
LOCAL UB *name_num( CONST UB *base, INT v )
{
	UB	num[12], *d;
	INT	nn = 0, bl = s_len(base);

	do {
		num[nn++] = (UB)( '0' + v % 10 );
		v /= 10;
	} while ( v > 0 && nn < (INT)sizeof(num) );
	bl = (INT)knl_utf8_fit(base, bl, OBJ_SHOWN - 1 - nn);
	d = (UB *)Kmalloc((SZ)( bl + nn + 2 ));
	if ( d == NULL ) {
		return NULL;
	}
	knl_memcpy(d, base, bl);
	d[bl++] = '~';
	while ( nn > 0 ) d[bl++] = num[--nn];
	d[bl] = 0;
	return d;
}

/* The other way: U+FF0F typed back to '/' as it is in the object's name */
LOCAL void name_raw( CONST UB *s, UB *d, INT max )
{
	INT	i, k = 0;

	for ( i = 0; s[i] != 0 && k < max - 1; i++ ) {
		if ( s[i] == 0xEF && s[i + 1] == 0xBC && s[i + 2] == 0x8F ) {
			d[k++] = '/';
			i += 2;
		} else {
			d[k++] = s[i];
		}
	}
	d[k] = 0;
}

LOCAL ER ent_of( CONST TS_UUID *u, OENT *e );

/*
 * An object of the process manager (obprc.c): proc, a process and its
 * descriptors are directories, the files of the system and of a process
 * files of record 1 (Linux's text). A descriptor (fd/N) and the working
 * directory (cwd) of a process of the Linux layer are links, as Linux
 * shows them (prc_link); another name (exe, a descriptor of another
 * process) is the object it stands for, shown by its own name.
 */
LOCAL ER proc_ent( CONST TS_UUID *u, CONST T_OBREF *r, OENT *e )
{
	TS_UUID	t;
	OENT	te;
	ER	er;

	switch ( r->sub ) {
	case OB_S_PRCFILE:
		e->kind = K_FILE;
		e->rec = OB_PRC_TEXT;
		break;
	case OB_S_PRCLINK:
		if ( knl_obprc_link_text(u, NULL, 0) >= E_OK ) {
			e->kind = K_LINK;	/* a descriptor or the working directory: a link, as Linux shows it */
			break;
		}
		if ( ob_fnd_lnk(u, NULL, &t) < E_OK || ts_uuid_cmp(&t, u) == 0 ) {
			break;			/* gone meanwhile: listed, not opened */
		}
		er = ent_of(&t, &te);
		if ( er < EX_OK ) {
			ent_clear(&te);
			return er;
		}
		e->u = t;
		e->kind = te.kind;
		e->rec = te.rec;
		e->mtime = te.mtime;
		ent_clear(&te);
		break;
	default:
		e->kind = K_DIR;		/* proc, a process, its descriptors */
		break;
	}
	return name_show(e, e->oname);
}

/*
 * The name, the kind and the time of an object, from its metadata. An
 * object whose metadata the caller may not read is a document named by
 * its object name. EX_NOMEM when the names cannot be held (what *e holds
 * then is let go by ent_clear).
 */
LOCAL ER ent_of( CONST TS_UUID *u, OENT *e )
{
	T_JSON	root, ts, f, ex, apps, it, fn;
	T_OBREF	r;
	UB	*meta, *fname = NULL, upd[40];	/* an ISO 8601 date: its form sets the length */
	SZ	size = 0;
	BOOL	has_file = FALSE, has_exec = FALSE, box_app = FALSE, is_link = FALSE, is_fifo = FALSE;
	ER	er = EX_OK, oer = E_OK;

	knl_memset(e, 0, sizeof(*e));
	e->u = *u;
	e->kind = K_DOC;
	e->rec = 0;
	if ( ob_ref_obj(u, &r) >= E_OK ) {
		/* the whole name: T_OBREF.name holds only its first bytes */
		e->oname = knl_ob_name(u, NULL, &oer);
		if ( e->oname == NULL && oer == E_NOMEM ) {
			return EX_NOMEM;
		}
		e->rec = ( r.nrec >= 2 ) ? 1 : 0;
		if ( r.type == OB_T_DEVICE ) {
			e->kind = K_DEV;
			e->rec = 1;
			return name_show(e, e->oname);
		}
		if ( r.type == OB_T_PROCESS ) {
			return proc_ent(u, &r, e);
		}
		if ( r.type != OB_T_STORAGE ) {
			e->kind = K_NONE;
			return name_show(e, e->oname);	/* a window, a channel: listed, not opened */
		}
	}
	meta = om_obj_meta(u, &size);
	if ( meta != NULL && js_parse(meta, (INT)size, &root) >= E_OK ) {
		if ( js_get_str(&root, "updateDate", upd, sizeof(upd)) > 0 ) {
			e->mtime = iso_time(upd);
		}
		if ( js_get(&root, "tessronos", &ts) >= E_OK ) {
			if ( js_get(&ts, "file", &f) >= E_OK ) {
				T_JSON	lk;

				has_file = TRUE;
				is_link = ( js_get(&f, "link", &lk) >= E_OK && js_type(&lk) == JS_STRING );
				/* the file's name, whole: unescaped it is never longer than its text */
				if ( js_get(&f, "name", &fn) >= E_OK && js_type(&fn) == JS_STRING ) {
					fname = (UB *)Kmalloc((SZ)fn.len + 1);
					if ( fname == NULL ) {
						er = EX_NOMEM;
					} else if ( js_str(&fn, fname, fn.len + 1) <= 0 ) {
						Kfree(fname);
						fname = NULL;
					}
				}
			}
			if ( js_get(&ts, "fifo", &ex) >= E_OK && js_type(&ex) == JS_TRUE ) {
				is_fifo = TRUE;
			}
			if ( js_get(&ts, "exec", &ex) >= E_OK ) {
				has_exec = TRUE;
				e->rec = (INT)js_get_num(&ex, "record", 1);
			}
		}
		/*
		 * A directory: an object that opens in 仮身一覧, the キャビネット
		 * or the 小物箱 -- one of its applications, not only the one it
		 * opens in by default -- a figure of links, as the objects of the
		 * tree are.
		 */
		box_app = FALSE;
		if ( js_get(&root, "applist", &apps) >= E_OK && js_type(&apps) == JS_OBJECT ) {
			CONST UB	*key;
			INT		kn;

			/* each program's identity compared whole, as long as it is */
			it.s = NULL;
			while ( js_next(&apps, &it) ) {
				kn = key_before(apps.s, &it, &key);
				if ( kn <= 0 ) continue;
				if ( key_is_n(key, kn, "virtual-object-list")
				  || key_is_n(key, kn, "base-file-manager")
				  || key_is_n(key, kn, "accessory-box") ) {
					box_app = TRUE;
				}
			}
		}
		/*
		 * A file that is a program as well -- an ELF taken in, or one
		 * chmod +x marked (xf_exec) -- stays a file, written as one;
		 * only its mode and the exec of it tell it is a program.
		 */
		if ( box_app && !has_exec && !has_file ) {
			e->kind = K_DIR;
		} else if ( is_link ) {
			e->kind = K_LINK;
			e->rec = 1;
		} else if ( is_fifo && has_file ) {
			e->kind = K_FIFO;
			e->rec = 1;
		} else if ( has_file ) {
			e->kind = K_FILE;
			e->rec = 1;
			e->exe = has_exec;
		} else if ( has_exec ) {
			e->kind = K_PROG;
		}
	}
	if ( e->kind == K_DOC ) {
		e->rec = 0;			/* a document is its xmlTAD text */
	}
	if ( meta != NULL ) Kfree(meta);
	if ( er >= EX_OK ) {
		er = name_show(e, ( fname != NULL ) ? fname : e->oname);
	}
	if ( fname != NULL ) Kfree(fname);
	return er;
}

/* ---------------------------------------------------------------- boxes */

LOCAL UW hash_str( CONST UB *s )
{
	UW	h = 2166136261U;

	while ( *s != 0 ) h = ( h ^ *s++ ) * 16777619U;
	return h;
}

LOCAL UW hash_uuid( CONST TS_UUID *u )
{
	UD	x = u->d.hi ^ u->d.lo;

	x ^= x >> 31;
	x *= 0x9E3779B97F4A7C15ULL;
	x ^= x >> 29;
	return (UW)x;
}

/* One holder of a list less, under ob_mtxid; the last frees it */
LOCAL void list_drop( OLIST *l )
{
	if ( l != NULL && --l->refs <= 0 ) {
		ents_free(l->e, l->n);
		if ( l->hn != NULL ) Kfree(l->hn);
		Kfree(l);
	}
}

/* A list box_get gave let go */
LOCAL void box_put( OLIST *l )
{
	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	list_drop(l);
	tk_unl_mtx(ob_mtxid);
}

/* The box kept for box, under ob_mtxid; NULL when none is */
LOCAL OBOX *box_kept( CONST TS_UUID *box )
{
	OBOX	*b;

	for ( b = ob_chain[hash_uuid(box) & ( OBJ_BOX_CHAINS - 1 )]; b != NULL; b = b->next ) {
		if ( ts_uuid_cmp(&b->box, box) == 0 ) break;
	}
	return b;
}

/* b taken out of the order of use, under ob_mtxid */
LOCAL void lru_out( OBOX *b )
{
	if ( b->newer != NULL ) b->newer->older = b->older; else ob_newest = b->older;
	if ( b->older != NULL ) b->older->newer = b->newer; else ob_oldest = b->newer;
	b->newer = b->older = NULL;
}

/* b made the one used last, under ob_mtxid */
LOCAL void lru_front( OBOX *b )
{
	if ( ob_newest == b ) return;
	if ( b->newer != NULL || b->older != NULL || ob_oldest == b ) lru_out(b);
	b->older = ob_newest;
	if ( ob_newest != NULL ) ob_newest->newer = b;
	ob_newest = b;
	if ( ob_oldest == NULL ) ob_oldest = b;
}

/* A box kept no longer, under ob_mtxid */
LOCAL void box_drop( OBOX *b )
{
	OBOX	**pp;

	for ( pp = &ob_chain[hash_uuid(&b->box) & ( OBJ_BOX_CHAINS - 1 )]; *pp != NULL && *pp != b;
	      pp = &(*pp)->next ) ;
	if ( *pp == b ) *pp = b->next;
	lru_out(b);
	if ( b->l != NULL ) {
		ob_bytes -= b->l->bytes;
		list_drop(b->l);
	}
	Kfree(b);
}

/*
 * What is kept of a box read again at its next look (box NULL: of every
 * box): its links listed again, the entries of the objects that did not
 * change taken over as they are. A change made here moves the serials
 * itself; this is for one that may not.
 */
LOCAL void box_forget( CONST TS_UUID *box )
{
	OBOX	*b;
	INT	i;

	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	if ( box == NULL ) {
		for ( i = 0; i < OBJ_BOX_CHAINS; i++ ) {
			for ( b = ob_chain[i]; b != NULL; b = b->next ) b->ser = ~b->ser;
		}
	} else if ( ( b = box_kept(box) ) != NULL ) {
		b->ser = ~b->ser;
	}
	tk_unl_mtx(ob_mtxid);
}

/*
 * The entry of the link to u named alias (NULL: by the object's own
 * name) in l, -1 when it has none. An object has as many entries as
 * names in the box, all in the UUID's table.
 */
LOCAL INT ent_by_link( CONST OLIST *l, CONST TS_UUID *u, CONST UB *alias )
{
	UW	i;
	INT	at;

	if ( l == NULL || l->hcap == 0 ) return -1;
	for ( i = hash_uuid(u) & (UW)( l->hcap - 1 ); ( at = l->hu[i] ) != 0; i = ( i + 1 ) & (UW)( l->hcap - 1 ) ) {
		if ( ts_uuid_cmp(&l->e[at - 1].u, u ) == 0 && alias_same(l->e[at - 1].alias, alias) ) return at - 1;
	}
	return -1;
}

/*
 * The entry of the object u in the box kept for box read again at the
 * next look: what the object is (its kind, its name) changed by a call
 * here that need not move its serial
 */
LOCAL void box_forget_ent( CONST TS_UUID *box, CONST TS_UUID *u )
{
	OBOX	*b;
	OLIST	*l;
	UW	i;
	INT	at;

	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	b = box_kept(box);
	l = ( b != NULL ) ? b->l : NULL;
	if ( l != NULL && l->hcap > 0 ) {
		/* every name of it in the box */
		for ( i = hash_uuid(u) & (UW)( l->hcap - 1 ); ( at = l->hu[i] ) != 0; i = ( i + 1 ) & (UW)( l->hcap - 1 ) ) {
			if ( ts_uuid_cmp(&l->e[at - 1].u, u) == 0 ) l->e[at - 1].ser = ~knl_ob_chg_serial(u);
		}
	}
	tk_unl_mtx(ob_mtxid);
}

/* The slot of a name shown in l->hn: where it is, or the free one it would take */
LOCAL UW name_slot( CONST OLIST *l, CONST UB *name, BOOL *p_found )
{
	UW	i;
	INT	at;

	for ( i = hash_str(name) & (UW)( l->hcap - 1 ); ( at = l->hn[i] ) != 0; i = ( i + 1 ) & (UW)( l->hcap - 1 ) ) {
		if ( s_same(l->e[at - 1].name, name) ) {
			*p_found = TRUE;
			return i;
		}
	}
	*p_found = FALSE;
	return i;
}

/*
 * The names shown made one no entry before has, in order: a name
 * shortened is numbered from "~1", a name met again from "~2"; and the
 * tables of l made, the room for them taken already (list_new). The
 * second names (alias) take theirs first: a program gave each its name
 * and finds it, renames it and takes it away by that name, which an
 * object of the same own name, linked earlier or renamed on the
 * desktop, must not take from it -- the object is numbered instead.
 */
LOCAL ER names_unique( OLIST *l )
{
	OENT	*e;
	UB	*nm;
	UW	slot;
	INT	k, v, pass;
	BOOL	found;

	for ( pass = 0; pass < 2; pass++ )
	for ( k = 0; k < l->n; k++ ) {
		e = &l->e[k];
		if ( ( e->alias != NULL ) != ( pass == 0 ) ) continue;
		v = e->cut ? 1 : 0;
		for ( ;; ) {
			nm = e->base;
			if ( v > 0 ) {
				nm = name_num(e->base, v);
				if ( nm == NULL ) return EX_NOMEM;
			}
			slot = name_slot(l, nm, &found);
			if ( !found ) break;
			if ( nm != e->base ) Kfree(nm);
			v = ( v == 0 ) ? 2 : v + 1;
		}
		e->name = nm;
		l->hn[slot] = k + 1;
		if ( ent_key(e) != NULL && ent_key(e)[0] != 0 ) {
			/* every entry of the name: a look finds the first in order it may take */
			for ( slot = hash_str(ent_key(e)) & (UW)( l->hcap - 1 ); l->ho[slot] != 0;
			      slot = ( slot + 1 ) & (UW)( l->hcap - 1 ) ) ;
			l->ho[slot] = k + 1;
		}
		for ( slot = hash_uuid(&e->u) & (UW)( l->hcap - 1 ); l->hu[slot] != 0;
		      slot = ( slot + 1 ) & (UW)( l->hcap - 1 ) ) ;
		l->hu[slot] = k + 1;
		l->bytes += sizeof(OENT) + (SZ)s_len(e->base) + 1
			  + ( ( e->name != e->base ) ? (SZ)s_len(e->name) + 1 : 0 )
			  + ( ( e->oname != NULL ) ? (SZ)s_len(e->oname) + 1 : 0 )
			  + ( ( e->alias != NULL ) ? (SZ)s_len(e->alias) + 1 : 0 );
	}
	return EX_OK;
}

/* A list of the n entries e (its own from here, also on failure), its names made unique */
LOCAL OLIST *list_new( OENT *e, INT n, ER *p_er )
{
	OLIST	*l;
	INT	cap = 8;
	ER	er;

	while ( cap < 2 * ( n + 1 ) ) cap *= 2;
	l = (OLIST *)Kcalloc(1, sizeof(OLIST));
	if ( l != NULL ) l->hn = (INT *)Kcalloc((SZ)cap * 3, sizeof(INT));
	if ( l == NULL || l->hn == NULL ) {
		if ( l != NULL ) Kfree(l);
		ents_free(e, n);
		*p_er = EX_NOMEM;
		return NULL;
	}
	l->refs = 1;
	l->n = n;
	l->e = e;
	l->hcap = cap;
	l->ho = l->hn + cap;
	l->hu = l->ho + cap;
	l->bytes = sizeof(OLIST) + (SZ)cap * 3 * sizeof(INT);
	er = names_unique(l);
	if ( er < EX_OK ) {
		list_drop(l);
		*p_er = er;
		return NULL;
	}
	*p_er = EX_OK;
	return l;
}

/* The entry of old copied into *e, the names its own: FALSE when there is no memory */
LOCAL BOOL ent_copy( OENT *e, CONST OENT *old )
{
	*e = *old;
	e->name = NULL;
	e->base = NULL;
	e->oname = NULL;
	e->alias = NULL;
	e->base = (UB *)Kmalloc((SZ)s_len(old->base) + 1);
	if ( e->base == NULL ) return FALSE;
	s_cpy(e->base, old->base, s_len(old->base) + 1);
	if ( old->oname != NULL ) {
		e->oname = (UB *)Kmalloc((SZ)s_len(old->oname) + 1);
		if ( e->oname == NULL ) {
			ent_clear(e);
			return FALSE;
		}
		s_cpy(e->oname, old->oname, s_len(old->oname) + 1);
	}
	if ( old->alias != NULL ) {
		e->alias = (UB *)Kmalloc((SZ)s_len(old->alias) + 1);
		if ( e->alias == NULL ) {
			ent_clear(e);
			return FALSE;
		}
		s_cpy(e->alias, old->alias, s_len(old->alias) + 1);
	}
	return TRUE;
}

/*
 * The links of a box with the names they are under, every one however
 * many (read again with more room if the box grew meanwhile): *p_ids and
 * *p_alias, cnt + 1 long and the caller's to free, as are the names in
 * *p_alias; a NULL there is a link under the object's own name.
 */
LOCAL ER box_links( CONST TS_UUID *box, TS_UUID **p_ids, UB ***p_alias, INT *p_cnt )
{
	TS_UUID	*ids;
	UB	**alias;
	INT	cnt = 0, i;
	ER	er;

	er = knl_ob_lnk_all_alias(box, NULL, NULL, 0, &cnt);
	if ( er < E_OK ) {
		return fx(er);
	}
	for ( ;; ) {
		ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( cnt + 1 ));
		alias = (UB **)Kcalloc((SZ)( cnt + 1 ), sizeof(UB *));
		if ( ids == NULL || alias == NULL ) {
			if ( ids != NULL ) Kfree(ids);
			if ( alias != NULL ) Kfree(alias);
			return EX_NOMEM;
		}
		i = 0;
		if ( cnt > 0 ) {
			er = knl_ob_lnk_all_alias(box, ids, alias, cnt, &i);
			if ( er < E_OK ) {
				Kfree(ids);
				Kfree(alias);
				return fx(er);
			}
		}
		if ( i <= cnt ) {
			break;
		}
		while ( cnt > 0 ) {
			cnt--;
			if ( alias[cnt] != NULL ) Kfree(alias[cnt]);	/* given before the box grew */
		}
		Kfree(ids);
		Kfree(alias);
		cnt = i;
	}
	*p_ids = ids;
	*p_alias = alias;
	*p_cnt = i;
	return EX_OK;
}

/*
 * Made from the box: every link's object, named; NULL with *p_er on
 * failure. The links are read with the kernel's rights (knl_ob_lnk_all):
 * box_get has judged the caller's, which for a name looked up is x and
 * not r. An object is listed once for each name it is linked under in
 * the box: its own, and each name of a link of its own (alias). The
 * entry of a link old has and whose object's serial has not moved since
 * is taken over from it, without its metadata read again; with relist
 * FALSE the links are old's, not listed again.
 */
LOCAL OLIST *box_read( CONST TS_UUID *box, CONST OLIST *old, BOOL relist, ER *p_er )
{
	TS_UUID	*ids;
	UB	**alias;
	OENT	*e;
	INT	cnt = 0, i, j, k, at, *seen = NULL, scap = 8;
	UW	s, slot;
	BOOL	owned = relist || old == NULL;
	ER	er;

	if ( !owned ) {
		/* old's names lent, not freed here */
		cnt = old->n;
		ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( cnt + 1 ));
		alias = (UB **)Kcalloc((SZ)( cnt + 1 ), sizeof(UB *));
		if ( ids == NULL || alias == NULL ) {
			if ( ids != NULL ) Kfree(ids);
			if ( alias != NULL ) Kfree(alias);
			*p_er = EX_NOMEM;
			return NULL;
		}
		for ( i = 0; i < cnt; i++ ) {
			ids[i] = old->e[i].u;
			alias[i] = old->e[i].alias;
		}
	} else {
		er = box_links(box, &ids, &alias, &cnt);
		if ( er < EX_OK ) {
			*p_er = er;
			return NULL;
		}
	}
	while ( scap < 2 * ( cnt + 1 ) ) scap *= 2;
	e = (OENT *)Kmalloc(sizeof(OENT) * (SZ)( cnt + 1 ));
	seen = (INT *)Kcalloc((SZ)scap, sizeof(INT));
	k = 0;
	er = ( e == NULL || seen == NULL ) ? EX_NOMEM : EX_OK;
	for ( i = 0; i < cnt && er >= EX_OK; i++ ) {
		/* the same object linked twice under one name is one entry */
		for ( slot = hash_uuid(&ids[i]) & (UW)( scap - 1 ); ( at = seen[slot] ) != 0
		      && !( ts_uuid_cmp(&ids[at - 1], &ids[i]) == 0 && alias_same(alias[at - 1], alias[i]) );
		      slot = ( slot + 1 ) & (UW)( scap - 1 ) ) ;
		if ( at != 0 ) continue;
		seen[slot] = i + 1;
		s = knl_ob_chg_serial(&ids[i]);		/* before: a change while it is read shows */
		j = ent_by_link(old, &ids[i], alias[i]);
		if ( j >= 0 && old->e[j].ser == s ) {
			if ( !ent_copy(&e[k], &old->e[j]) ) er = EX_NOMEM;
		} else {
			er = ent_of(&ids[i], &e[k]);
			if ( er >= EX_OK && alias[i] != NULL ) {
				/* shown by the link's name, not the object's */
				if ( e[k].name != NULL ) Kfree(e[k].name);
				e[k].name = NULL;
				e[k].cut = FALSE;
				er = name_show(&e[k], alias[i]);
				if ( owned ) {
					e[k].alias = alias[i];
					alias[i] = NULL;
				} else if ( er >= EX_OK ) {
					e[k].alias = (UB *)Kmalloc((SZ)s_len(alias[i]) + 1);
					if ( e[k].alias == NULL ) er = EX_NOMEM;
					else s_cpy(e[k].alias, alias[i], s_len(alias[i]) + 1);
				}
			}
			e[k].base = e[k].name;
			e[k].ser = s;
		}
		if ( er < EX_OK ) {
			ent_clear(&e[k]);
			break;
		}
		k++;
	}
	if ( owned ) {
		for ( i = 0; i < cnt; i++ ) if ( alias[i] != NULL ) Kfree(alias[i]);
	}
	if ( seen != NULL ) Kfree(seen);
	Kfree(alias);
	Kfree(ids);
	if ( er < EX_OK ) {
		if ( e != NULL ) ents_free(e, k);
		*p_er = er;
		return NULL;
	}
	return list_new(e, k, p_er);
}

/* Whether none of the objects a list was read from has changed since (under ob_mtxid) */
LOCAL BOOL list_same( CONST OLIST *l )
{
	INT	i;

	for ( i = 0; i < l->n; i++ ) {
		if ( knl_ob_chg_serial(&l->e[i].u) != l->e[i].ser ) return FALSE;
	}
	return TRUE;
}

/*
 * What a box holds, kept or read now, for the caller to look at until
 * it lets it go (box_put): NULL with *p_er when it cannot be had or the
 * caller may not do ops to the box -- OB_OP_READ to list it (box_list),
 * as r of a directory; 0 asks nothing of the box itself: the kernel's
 * own look whether it holds anything, and box_search, which has judged
 * x itself (knl_ob_may_search). What is kept is used only
 * while the box, every object it lists and the volumes attached are as
 * they were when it was read: a link added or taken out by anyone (the desktop, the
 * object layer's own calls), or an object of it renamed, is seen at the
 * next look. Only the serials are compared, no object is read for it;
 * of a list that changed, only the objects whose serials moved are read
 * again, and the box's links only when its own serial moved. The boxes
 * kept are as many as OBJ_CACHE_BYTES holds, those used longest ago let
 * go first.
 */
LOCAL OLIST *box_get( CONST TS_UUID *box, UINT ops, ER *p_er )
{
	OLIST	*l, *old = NULL;
	OBOX	*b;
	CONST T_OBMGR *bm;
	UW	bs, vs;
	BOOL	relist = TRUE;

	if ( ops != 0 && !may(box, ops) ) {
		*p_er = EX_ACCES;
		return NULL;
	}
	bm = knl_ob_mgr_of(box);		/* the kind is the manager's: nothing of the box read for it */
	if ( bm != NULL && bm->type == OB_T_PROCESS ) {
		/* made of the processes each time it is read, with no serial moved for it: never kept */
		return box_read(box, NULL, TRUE, p_er);
	}
	/* before reading: a change while the box is read makes the next look read it again */
	bs = knl_ob_chg_serial(box);
	vs = knl_obfile_serial();
	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	b = box_kept(box);
	if ( b != NULL && b->vser == vs ) {
		if ( b->ser == bs && list_same(b->l) ) {
			l = b->l;
			l->refs++;
			lru_front(b);
			tk_unl_mtx(ob_mtxid);
			*p_er = EX_OK;
			return l;
		}
		/* what did not change is taken over: the list held while it is read */
		old = b->l;
		old->refs++;
		relist = (BOOL)( b->ser != bs );
	}
	tk_unl_mtx(ob_mtxid);

	l = box_read(box, old, relist, p_er);
	if ( old != NULL ) box_put(old);
	if ( l == NULL ) {
		return NULL;
	}

	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	b = box_kept(box);
	if ( b == NULL ) {
		b = (OBOX *)Kcalloc(1, sizeof(OBOX));
		if ( b == NULL ) {
			tk_unl_mtx(ob_mtxid);
			*p_er = EX_OK;
			return l;		/* not kept: the caller's alone */
		}
		b->box = *box;
		b->next = ob_chain[hash_uuid(box) & ( OBJ_BOX_CHAINS - 1 )];
		ob_chain[hash_uuid(box) & ( OBJ_BOX_CHAINS - 1 )] = b;
	} else if ( b->l != NULL ) {
		ob_bytes -= b->l->bytes;
		list_drop(b->l);
	}
	l->refs++;			/* the cache's and the caller's */
	b->l = l;
	b->ser = bs;
	b->vser = vs;
	ob_bytes += l->bytes;
	lru_front(b);
	while ( ob_bytes > OBJ_CACHE_BYTES && ob_oldest != NULL && ob_oldest != b ) {
		box_drop(ob_oldest);
	}
	tk_unl_mtx(ob_mtxid);

	*p_er = EX_OK;
	return l;
}

/* What a box holds, to look a name up in: the box's x, judged as ob_sch_lnk judges it */
LOCAL OLIST *box_search( CONST TS_UUID *box, ER *p_er )
{
	if ( !knl_ob_may_search(box) ) {
		*p_er = EX_ACCES;
		return NULL;
	}
	return box_get(box, 0, p_er);
}

/* What a box holds, to list: the box's r */
LOCAL OLIST *box_list( CONST TS_UUID *box, ER *p_er )
{
	return box_get(box, OB_OP_READ, p_er);
}

/* ---------------------------------------------------------------- paths */

/* The node of an object, as its box listed it */
LOCAL void node_obj( ONODE *nd, CONST OENT *e, CONST TS_UUID *parent )
{
	nd->node = N_OBJ;
	nd->u = e->u;
	nd->kind = e->kind;
	nd->rec = e->rec;
	nd->exe = e->exe;
	nd->mtime = e->mtime;
	s_cpy(nd->name, ( e->name != NULL ) ? e->name : (CONST UB *)"", FS_NAME_MAX);
	nd->hasparent = ( parent != NULL );
	if ( parent != NULL ) nd->parent = *parent;
}

/* One name looked for in a box: the name shown, then the object's own name */
/*
 * Whether shown (its U+FF0F read as '/') is oname with an extension:
 * the object of a file taken in is named by its file's name without the
 * extension (xf_rename), and that is not a name of its own
 */
LOCAL BOOL name_is_stem( CONST UB *shown, CONST UB *oname )
{
	INT	i = 0, k = 0, j;
	UB	c;

	while ( oname[k] != 0 ) {
		if ( shown[i] == 0xEF && shown[i + 1] == 0xBC && shown[i + 2] == 0x8F ) {
			c = '/';
			i += 3;
		} else if ( shown[i] == 0 ) {
			return FALSE;
		} else {
			c = shown[i++];
		}
		if ( c != oname[k++] ) return FALSE;
	}
	if ( k == 0 || shown[i] != '.' ) return FALSE;
	for ( j = i + 1; shown[j] != 0; j++ ) {
		if ( shown[j] == '.' ) return FALSE;
	}
	return TRUE;
}

LOCAL ER find_in_box( CONST TS_UUID *box, CONST UB *name, INT len, ONODE *nd )
{
	OLIST	*l;
	UB	*want, *raw;
	INT	i;
	ER	er;

	if ( len >= FS_NAME_MAX ) {
		return EX_NAMETOOLONG;
	}
	want = (UB *)Kmalloc((SZ)len * 2 + 2);
	if ( want == NULL ) {
		return EX_NOMEM;
	}
	raw = want + len + 1;
	knl_memcpy(want, name, len);
	want[len] = 0;
	l = box_search(box, &er);
	if ( l == NULL ) {
		Kfree(want);
		return er;
	}
	i = l->n;
	if ( l->hcap > 0 ) {
		BOOL	found;
		UW	slot = name_slot(l, want, &found);

		if ( found ) i = l->hn[slot] - 1;
	}
	if ( i == l->n && l->hcap > 0 ) {
		UW	slot;
		INT	at;

		/* the first in order of those of the object's own name that it may be */
		name_raw(want, raw, len + 1);
		for ( slot = hash_str(raw) & (UW)( l->hcap - 1 ); ( at = l->ho[slot] ) != 0;
		      slot = ( slot + 1 ) & (UW)( l->hcap - 1 ) ) {
			CONST OENT *e = &l->e[at - 1];

			if ( at - 1 >= i || !s_same(ent_key(e), raw) ) continue;
			/* a file is found by its file's name alone: "c" is not "c.lock" */
			if ( ( e->kind == K_FILE || e->kind == K_LINK ) && !e->cut && e->name != NULL
			  && name_is_stem(e->name, ent_key(e)) ) continue;
			i = at - 1;
		}
	}
	if ( i < l->n ) {
		node_obj(nd, &l->e[i], box);
		er = EX_OK;
	} else {
		er = EX_NOENT;
	}
	box_put(l);
	Kfree(want);
	return er;
}

/*
 * The node of "/": the object システム links as the root of the paths
 * (SYSDEF_ROOT by default), looked for again no sooner than what a box
 * holds is read again (OBJ_KEEP_MS)
 */
LOCAL ER node_root( ONODE *nd )
{
	static TS_UUID	root;
	static UD	found = 0;
	static BOOL	known = FALSE;
	static ONODE	kept;
	static UW	kser;
	static BOOL	have = FALSE;
	TS_UUID	u;
	UW	ser;
	T_OBREF	r;
	OENT	e;
	UD	now = now_ms();
	BOOL	fresh;
	ER	er;

	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	u = root;
	fresh = (BOOL)( known && now - found < OBJ_KEEP_MS );
	if ( fresh && have && ts_uuid_cmp(&kept.u, &u) == 0 && knl_ob_chg_serial(&u) == kser ) {
		/* as the root dentry is kept: read again only when the root changed or is looked for again */
		*nd = kept;
		tk_unl_mtx(ob_mtxid);
		return EX_OK;
	}
	tk_unl_mtx(ob_mtxid);
	if ( !fresh ) {
		if ( ob_fnd_sys(SYSROLE_ROOT, SYSDEF_ROOT, &u) < E_OK ) {
			return EX_NOENT;
		}
		tk_loc_mtx(ob_mtxid, TMO_FEVR);
		root = u;
		found = now;
		known = TRUE;
		tk_unl_mtx(ob_mtxid);
	}
	ser = knl_ob_chg_serial(&u);		/* before: a change while it is read shows */
	if ( ob_ref_obj(&u, &r) < E_OK ) {
		return EX_NOENT;
	}
	er = ent_of(&u, &e);
	if ( er >= EX_OK ) {
		e.kind = K_DIR;
		node_obj(nd, &e, NULL);
		tk_loc_mtx(ob_mtxid, TMO_FEVR);
		kept = *nd;
		kser = ser;
		have = TRUE;
		tk_unl_mtx(ob_mtxid);
	}
	ent_clear(&e);
	return er;
}

/*
 * The node a path names. With p_last, the path's last name may be
 * missing: EX_NOENT then with *nd the directory it would be made in and
 * *p_last, *p_len that name. Without, EX_NOENT for any name not there.
 */
LOCAL ER walk_as( CONST char *path, ONODE *nd, CONST UB **p_last, INT *p_len, OCHAIN *ch, UINT how );

/*
 * The names a layer above shows that are not the objects' turned into
 * the objects' first (knl_objfs_name_hook); *p_last then points into the
 * path turned, which lives as long as the call of objfs (the node's
 * name is copied, the last name only read before it returns)
 */
LOCAL FP_OBJFS_NAME	name_hook = NULL;

EXPORT void knl_objfs_name_hook( FP_OBJFS_NAME fn )
{
	name_hook = fn;
}

LOCAL ER walk_c( CONST char *path, ONODE *nd, CONST UB **p_last, INT *p_len, OCHAIN *ch, UINT how )
{
	FP_OBJFS_NAME	fn = name_hook;
	char		*alt;
	INT		k, hops = 0;
	ER		er;

	if ( ( how & WK_KEEP ) == 0 && knl_fs_xl_armed(path, &hops) ) {
		how |= WK_XLINK | ( (UINT)hops << WK_HOPS_SHIFT );
	}
	if ( fn == NULL ) {
		return walk_as(path, nd, p_last, p_len, ch, how);
	}
	alt = (char *)Kmalloc(FS_PATH_MAX);
	if ( alt == NULL ) {
		return EX_NOMEM;
	}
	k = fn(path, alt, FS_PATH_MAX);
	if ( k <= 0 || k >= FS_PATH_MAX ) {
		Kfree(alt);
		return walk_as(path, nd, p_last, p_len, ch, how);
	}
	alt[k] = 0;
	er = walk_as(alt, nd, p_last, p_len, ch, how);
	if ( p_last != NULL && *p_last != NULL ) {
		/* the name to make, where the caller's path ends with it: one the hook changed is not made */
		INT	end = (INT)knl_strlen(path), n = *p_len, i = 0;

		while ( end > 0 && path[end - 1] == '/' ) end--;
		if ( end >= n ) {
			for ( i = 0; i < n && (UB)path[end - n + i] == (*p_last)[i]; i++ ) ;
		}
		*p_last = ( end >= n && i == n ) ? (CONST UB *)path + end - n : NULL;
	}
	Kfree(alt);
	return er;
}

LOCAL ER walk( CONST char *path, ONODE *nd, CONST UB **p_last, INT *p_len )
{
	return walk_c(path, nd, p_last, p_len, NULL, 0);
}

/* The same, a link as the last name not followed: the name itself */
LOCAL ER walk_nf( CONST char *path, ONODE *nd, CONST UB **p_last, INT *p_len )
{
	return walk_c(path, nd, p_last, p_len, NULL, WK_NOFOLLOW);
}

/* The node of a path for the kernel's own lookups: kept to objfs, never EX_XLINK */
LOCAL ER walk_k( CONST char *path, ONODE *nd )
{
	return walk_c(path, nd, NULL, NULL, NULL, WK_KEEP);
}

/* An object the walk went through put at the end of ch (none: nothing); n -1 once there is no memory */
LOCAL void chain_put( OCHAIN *ch, CONST TS_UUID *u )
{
	TS_UUID	*a;
	INT	i;

	if ( ch == NULL || ch->n < 0 ) return;
	if ( ch->n == ch->max ) {
		a = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( ch->max + 16 ));
		if ( a == NULL ) {
			ch->n = -1;
			return;
		}
		for ( i = 0; i < ch->n; i++ ) a[i] = ch->u[i];
		if ( ch->u != NULL ) Kfree(ch->u);
		ch->u = a;
		ch->max += 16;
	}
	ch->u[ch->n++] = *u;
}

/*
 * Where the link object u leads: its metadata's tessronos.file.link, in
 * memory of its own (Kfree it); NULL when it names nothing
 */
LOCAL UB *link_target( CONST TS_UUID *u )
{
	T_JSON	root, ts, f, lk;
	UB	*meta, *t = NULL;
	SZ	size = 0;
	INT	n;

	t = (UB *)Kmalloc(FS_PATH_MAX);
	if ( t == NULL ) {
		return NULL;
	}
	n = knl_obprc_link_text(u, (char *)t, FS_PATH_MAX);
	if ( n >= 0 ) {
		/* a process's descriptor or working directory: what its own readlink says */
		if ( n < FS_PATH_MAX ) return t;
		Kfree(t);
		return NULL;
	}
	Kfree(t);
	t = NULL;

	meta = om_obj_meta(u, &size);
	if ( meta == NULL ) return NULL;
	if ( js_parse(meta, (INT)size, &root) >= E_OK && js_get(&root, "tessronos", &ts) >= E_OK
	  && js_get(&ts, "file", &f) >= E_OK && js_get(&f, "link", &lk) >= E_OK
	  && js_type(&lk) == JS_STRING ) {
		t = (UB *)Kmalloc((SZ)lk.len + 1);
		if ( t != NULL && js_str(&lk, t, lk.len + 1) <= 0 ) {
			Kfree(t);
			t = NULL;
		}
	}
	Kfree(meta);
	return t;
}

/*
 * The path a walk goes on with once it meets a link: where the link leads
 * (from "/", or after base, the box the link is in, base[0..blen)), then
 * the rest of the path after the link; ".", ".." and empty names taken
 * out by the letters. In memory of its own (Kfree it), NULL with *p_er.
 */
LOCAL char *link_join( CONST UB *base, INT blen, CONST UB *target, CONST UB *rest, ER *p_er )
{
	char	*w, *o;
	INT	n = 0, k, tl = s_len(target), rl = s_len(rest), i, at;

	if ( blen + 1 + tl + 1 + rl + 1 > FS_PATH_MAX ) {
		*p_er = EX_NAMETOOLONG;
		return NULL;
	}
	w = (char *)Kmalloc((SZ)FS_PATH_MAX * 2);
	if ( w == NULL ) {
		*p_er = EX_NOMEM;
		return NULL;
	}
	o = w + FS_PATH_MAX;
	if ( target[0] != '/' ) {
		knl_memcpy(w, base, blen);
		n = blen;
	}
	w[n++] = '/';
	knl_memcpy(w + n, target, tl);
	n += tl;
	w[n++] = '/';
	knl_memcpy(w + n, rest, rl);
	n += rl;
	w[n] = 0;
	/* each name in turn: "." dropped, ".." the one before taken off */
	k = 0;
	o[k++] = '/';
	for ( i = 0; i < n; ) {
		while ( i < n && w[i] == '/' ) i++;
		if ( i >= n ) break;
		at = i;
		while ( i < n && w[i] != '/' ) i++;
		if ( i - at == 1 && w[at] == '.' ) continue;
		if ( i - at == 2 && w[at] == '.' && w[at + 1] == '.' ) {
			while ( k > 1 && o[k - 1] != '/' ) k--;
			if ( k > 1 ) k--;
			continue;
		}
		if ( k > 1 ) o[k++] = '/';
		knl_memcpy(o + k, w + at, i - at);
		k += i - at;
	}
	o[k] = 0;
	knl_memcpy(w, o, k + 1);		/* o is past w's first FS_PATH_MAX bytes */
	return w;
}

/*
 * A link of the process tree met on the way (a descriptor or the working
 * directory of a process, knl_obprc_link_text): its object when it
 * opens one, *nd made that object's node (EX_OK), as Linux goes to the
 * file itself whatever its path; 1 to go on by the path it says, as
 * with any link (a file of another volume, a terminal); EX_OK with *nd
 * of kind K_ANON for one no path names (a pipe, a socket), which can
 * only be the last name. 1 for any other link.
 */
LOCAL ER prc_link( ONODE *nd, BOOL last )
{
	TS_UUID	t;
	OENT	e;
	UB	*c;
	BOOL	path;
	ER	er;

	if ( knl_obprc_link_text(&nd->u, NULL, 0) < E_OK ) {
		return 1;
	}
	if ( ob_fnd_lnk(&nd->u, NULL, &t) >= E_OK && !knl_ob_uuid_zero(&t) && ts_uuid_cmp(&t, &nd->u) != 0 ) {
		er = ent_of(&t, &e);
		if ( er >= EX_OK ) {
			node_obj(nd, &e, NULL);
		}
		ent_clear(&e);
		return er;
	}
	c = link_target(&nd->u);
	if ( c == NULL ) {
		return EX_NOENT;
	}
	path = (BOOL)( c[0] == '/' );
	Kfree(c);
	if ( path ) {
		return 1;
	}
	if ( !last ) {
		return EX_NOTDIR;
	}
	nd->kind = K_ANON;
	return EX_OK;
}

LOCAL ER walk_as( CONST char *path, ONODE *nd, CONST UB **p_last, INT *p_len, OCHAIN *ch, UINT how )
{
	CONST UB *s, *start;
	ONODE	cur, nx;
	char	*buf = NULL;
	INT	len, hops = (INT)( how >> WK_HOPS_SHIFT );
	ER	er;

	if ( p_last != NULL ) *p_last = NULL;
	start = s = (CONST UB *)path;
  again:
	if ( ch != NULL && ch->n > 0 ) ch->n = 0;	/* a walk again: from "/" again */
	er = node_root(&cur);
	if ( er < EX_OK ) {
		goto out;
	}
	chain_put(ch, &cur.u);
	for ( ;; ) {
		CONST UB *t;

		while ( *s == '/' ) s++;
		if ( *s == 0 ) {
			*nd = cur;
			er = EX_OK;
			goto out;
		}
		for ( len = 0; s[len] != 0 && s[len] != '/'; len++ ) ;
		if ( cur.kind != K_DIR ) {
			er = EX_NOTDIR;
			goto out;
		}
		t = s + len;
		while ( *t == '/' ) t++;
		er = find_in_box(&cur.u, s, len, &nx);
		if ( er == EX_NOENT && p_last != NULL ) {
			if ( *t == 0 ) {
				*nd = cur;
				if ( buf == NULL ) {
					*p_last = s;
					*p_len = len;
				} else {
					/*
					 * after a link: the name is made when it is the caller's last
					 * name (a link on the way to its box), pointed at in the
					 * caller's path, as buf goes; the end of a link leading
					 * nowhere is not made
					 */
					INT	end = (INT)knl_strlen(path), i = 0;

					while ( end > 0 && path[end - 1] == '/' ) end--;
					if ( end >= len ) {
						for ( i = 0; i < len && (UB)path[end - len + i] == s[i]; i++ ) ;
					}
					if ( end >= len && i == len && ( end == len || path[end - len - 1] == '/' ) ) {
						*p_last = (CONST UB *)path + end - len;
						*p_len = len;
					}
				}
			}
			goto out;
		}
		if ( er < EX_OK ) {
			goto out;
		}
		if ( nx.kind == K_LINK && ( *t != 0 || ( how & WK_NOFOLLOW ) == 0 ) ) {
			UB	*target;
			char	*np;

			if ( ++hops > LINK_HOPS ) {
				er = EX_LOOP;
				goto out;
			}
			er = prc_link(&nx, (BOOL)( *t == 0 ));
			if ( er < EX_OK ) {
				goto out;
			}
			if ( er == EX_OK ) {
				goto step;		/* the object itself, or a descriptor with no path */
			}
			target = link_target(&nx.u);
			if ( target == NULL || target[0] == 0 ) {
				if ( target != NULL ) Kfree(target);
				er = EX_NOENT;
				goto out;
			}
			np = link_join(start, (INT)( s - start ), target, t, &er);
			Kfree(target);
			if ( np == NULL ) {
				goto out;
			}
			if ( ( how & WK_XLINK ) != 0 && knl_fs_xl_leave(np, hops, (BOOL)( *t == 0 && p_last != NULL )) ) {
				Kfree(np);
				er = EX_XLINK;		/* looked up again by the file layer, from its root */
				goto out;
			}
			if ( buf != NULL ) Kfree(buf);
			buf = np;
			start = s = (CONST UB *)buf;
			goto again;
		}
	  step:
		cur = nx;
		if ( ch != NULL && cur.node != N_OBJ ) {
			ch->n = -1;		/* a node of the processes' tree: in no box, named by nothing */
		}
		chain_put(ch, &cur.u);
		s += len;
	}
  out:
	if ( buf != NULL ) Kfree(buf);
	return er;
}

/* ---------------------------------------------------------------- the fimp */

LOCAL ER of_mount( T_MOUNT *m )
{
	T_CMTX	c;

	(void)m;
	if ( ob_mtxid <= 0 ) {
		c.exinf = NULL;
		c.mtxatr = TA_TFIFO;
		ob_mtxid = tk_cre_mtx(&c);
		if ( ob_mtxid <= 0 ) return EX_NOMEM;
	}
	(void)dt_gettime(&ob_boot);
	return EX_OK;
}

LOCAL ER of_unmount( T_MOUNT *m )
{
	(void)m;
	return EX_BUSY;
}

/*
 * The size and the type of record rec of u; FALSE when the records cannot
 * be listed (*p_size 0). *p_rt is ~0 when u has no such record.
 */
LOCAL BOOL rec_info( CONST TS_UUID *u, INT rec, UD *p_size, UINT *p_rt )
{
	T_OBREC	*r;
	INT	cnt = 0, i;
	BOOL	ok = FALSE;
	ID	key;

	*p_size = 0;
	if ( p_rt != NULL ) *p_rt = ~0U;
	/* a stored object's, without opening it: who may read its attributes, from what the volume keeps */
	if ( knl_obfile_vol_of(u) > 0 ) {
		if ( ob_acc_obj(u, OB_OP_ATRRD) < E_OK ) return FALSE;
		if ( knl_obfile_rec_info(u, rec, p_size, p_rt) >= E_OK ) return TRUE;
		*p_size = 0;
		if ( p_rt != NULL ) *p_rt = ~0U;
	}
	key = ob_opn_obj(u, OB_OP_ATRRD);
	if ( key < E_OK ) return FALSE;
	r = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * 256);
	if ( r != NULL && ob_lst_rec(key, r, 256, &cnt) >= E_OK ) {
		ok = TRUE;
		for ( i = 0; i < cnt && i < 256; i++ ) {
			if ( r[i].recno == rec ) {
				*p_size = r[i].size;
				if ( p_rt != NULL ) *p_rt = r[i].rt;
			}
		}
	}
	if ( r != NULL ) Kfree(r);
	ob_cls_obj(key);
	return ok;
}

/* The size of record rec of u; FALSE when it cannot be read (*p_size 0) */
LOCAL BOOL rec_size_of( CONST TS_UUID *u, INT rec, UD *p_size )
{
	return rec_info(u, rec, p_size, NULL);
}

LOCAL UD rec_size( CONST TS_UUID *u, INT rec )
{
	UD	size;

	(void)rec_size_of(u, rec, &size);
	return size;
}

/*
 * A document, a figure, a setting -- a stored object neither of the
 * file's form nor a program -- is its record 0, the xmlTAD text, as a
 * file (design 7.2). Opening it copies the record as it is then: a
 * read sees that copy however the object changes meanwhile, and a write
 * changes only the copy. doc_commit puts the copy back as record 0 when
 * the file is closed or synced.
 *
 * Who may open it is asked of the protection as for a file: to read,
 * the right to read; to write, the right to write, record 0 being
 * xmlTAD (OB_RT_TAD), and no window showing the object -- an
 * application that has it open saves what it holds over whatever was
 * put back meanwhile (EX_BUSY). The record is read to be compared at
 * the commit, so writing asks for the right to read as well; the mode
 * stat shows has w only where r is (node_st).
 */

/* Whether the n bytes at a and at b are the same */
LOCAL BOOL bytes_same( CONST UB *a, CONST UB *b, UD n )
{
	UD	i;

	for ( i = 0; i < n && a[i] == b[i]; i++ ) ;
	return (BOOL)( i == n );
}

/* Whether a window shows u: an application has it open, whoever's session it is in */
LOCAL BOOL doc_shown( CONST TS_UUID *u )
{
	TS_UUID	s;
	INT	n = knl_wm_nwin(), wid;

	for ( wid = 1; wid <= n; wid++ ) {
		if ( wm_obj_shown(wid, &s) && ts_uuid_cmp(&s, u) == 0 ) return TRUE;
	}
	return FALSE;
}

/*
 * The rwx bits stat shows of document u whose protection has mode:
 * w only where record 0 is xmlTAD, and only where r is as well
 * (doc_check); never x
 */
LOCAL UINT doc_bits( CONST TS_UUID *u, UINT mode )
{
	UD	sz;
	UINT	rt;

	/*
	 * One who may not read the object's attributes is shown its
	 * protection as it is: the kind of record 0 is not theirs to know,
	 * and the bits do not then change with who asks
	 */
	if ( rec_info(u, 0, &sz, &rt) && rt != OB_RT_TAD ) {
		mode &= ~0222U;
	}
	mode &= ~0222U | ( ( mode & 0444U ) >> 1 );
	return mode & ~0111U;
}

/*
 * Whether the caller may open document nd as oflags asks. Writing is
 * refused to everyone, the system too, where stat shows no w at all, as
 * access(2) answers for an object made read only.
 */
LOCAL ER doc_check( CONST ONODE *nd, UINT oflags )
{
	BOOL	wr = ( ( oflags & O_ACCMODE ) != O_RDONLY );
	T_OBPRT	*prt;
	UINT	mode = 0;

	if ( !may(&nd->u, OB_OP_READ) ) {
		return EX_ACCES;
	}
	if ( !wr ) {
		return EX_OK;
	}
	prt = knl_ob_prt_get(&nd->u);
	if ( prt != NULL ) {
		mode = ( ( prt->attr & OB_A_RONLY ) != 0 ) ? 0 : doc_bits(&nd->u, prt->mode & 0777U);
		Kfree(prt);
	}
	if ( ( mode & 0222U ) == 0 || !may(&nd->u, OB_OP_WRITE) ) {
		return EX_ACCES;
	}
	return doc_shown(&nd->u) ? EX_BUSY : EX_OK;
}

/*
 * Record 0 of the object key opened, whole, into memory of its own
 * (Kfree it): NULL and *p_len 0 when it has none or it is empty
 */
LOCAL ER doc_read0( ID key, UB **p_buf, UD *p_len )
{
	SZ	size = 0, asz = 0;
	UB	*b;
	ER	er;

	*p_buf = NULL;
	*p_len = 0;
	er = ob_rea_rec(key, 0, 0, NULL, 0, &size);
	if ( er == E_NOEXS ) {
		return E_OK;
	}
	if ( er < E_OK || size <= 0 ) {
		return er;
	}
	b = (UB *)Kmalloc(size);
	if ( b == NULL ) {
		return E_NOMEM;
	}
	er = ob_rea_rec(key, 0, 0, b, size, &asz);
	if ( er < E_OK ) {
		Kfree(b);
		return er;
	}
	*p_buf = b;
	*p_len = (UD)( ( asz < size ) ? asz : size );
	return E_OK;
}

/* The copy of record 0 an open document reads and writes, taken now */
LOCAL ER doc_load( OFILE *of, UINT oflags )
{
	ID	key;
	ER	er;

	key = ob_opn_obj(&of->n.u, OB_OP_READ);
	if ( key < E_OK ) {
		return fk(key);
	}
	er = doc_read0(key, &of->db, &of->dlen);
	ob_cls_obj(key);
	if ( er < E_OK ) {
		return fx(er);
	}
	of->dcap = of->dlen;
	of->d0len = of->dlen;
	of->d0crc = ( of->db != NULL ) ? ts_crc32c(of->db, (SZ)of->dlen) : 0;
	if ( ( oflags & O_ACCMODE ) != O_RDONLY && ( oflags & O_TRUNC ) != 0 && of->dlen > 0 ) {
		of->dlen = 0;
		of->ddirty = TRUE;
	}
	return EX_OK;
}

/* Room in the copy for len bytes, what is past its end zeros */
LOCAL ER doc_room( OFILE *of, UD len )
{
	UD	cap;
	UB	*nb;

	if ( len <= of->dcap ) {
		return EX_OK;
	}
	if ( len > (UD)0x7FFFFFFF ) {
		return EX_FBIG;
	}
	cap = ( of->dcap < 4096 ) ? 4096 : of->dcap;
	while ( cap < len ) cap += cap / 2;
	nb = (UB *)Kmalloc((SZ)cap);
	if ( nb == NULL ) {
		return EX_NOMEM;
	}
	if ( of->db != NULL ) {
		knl_memcpy(nb, of->db, (SZ)of->dlen);
		Kfree(of->db);
	}
	of->db = nb;
	of->dcap = cap;
	return EX_OK;
}

/* The copy made len bytes long: cut, or lengthened with zeros */
LOCAL ER doc_cut( OFILE *of, UD len )
{
	ER	er = doc_room(of, len);

	if ( er < EX_OK ) {
		return er;
	}
	if ( len > of->dlen ) {
		knl_memset(of->db + of->dlen, 0, (SZ)( len - of->dlen ));
	}
	if ( len != of->dlen ) {
		of->dlen = len;
		of->ddirty = TRUE;
	}
	return EX_OK;
}

/* len bytes written to the copy at off, or at its end when apd: how many, where it ended in *p_at */
LOCAL INT doc_write_at( OFILE *of, CONST void *buf, SZ len, UD off, BOOL apd, UD *p_at )
{
	ER	er;

	if ( apd ) {
		off = of->dlen;
	}
	if ( len <= 0 ) {
		*p_at = off;
		return 0;
	}
	er = doc_room(of, off + (UD)len);
	if ( er < EX_OK ) {
		return er;
	}
	if ( off > of->dlen ) {
		knl_memset(of->db + of->dlen, 0, (SZ)( off - of->dlen ));
	}
	knl_memcpy(of->db + off, buf, len);
	if ( off + (UD)len > of->dlen ) {
		of->dlen = off + (UD)len;
	}
	of->ddirty = TRUE;
	*p_at = off + (UD)len;
	return (INT)len;
}

/* len bytes of the copy read from off into buf: how many, 0 at or past its end */
LOCAL INT doc_read_at( OFILE *of, void *buf, SZ len, UD off )
{
	UD	n;

	if ( off >= of->dlen || len <= 0 ) {
		return 0;
	}
	n = of->dlen - off;
	if ( n > (UD)len ) n = (UD)len;
	knl_memcpy(buf, of->db + off, (SZ)n);
	return (INT)n;
}

/*
 * The copy written since it was taken put back as record 0, under the
 * object's lock and a key that keeps other writers out while record 0
 * is compared and replaced:
 *  - record 0 is no longer what was copied (another changed the object
 *    meanwhile): nothing is written, EX_BUSY;
 *  - the copy is not xmlTAD the parser takes (tad_parse): nothing is
 *    written, EX_INVAL;
 *  - the copy is what record 0 holds: nothing is written, and the time
 *    the object was updated stays;
 *  - else record 0 is replaced in one change (ob_rpl_rec: after a cut in
 *    the power the record is what it was or what it is now), and the
 *    counts of the objects its links name moved by what changed, as a
 *    record the desktop saves.
 * The copy is what record 0 is then, to be written again and put back
 * again by a later sync or the close.
 */
LOCAL ER doc_commit( OFILE *of )
{
	UB	*was = NULL, *now = NULL;
	UD	wlen = 0;
	SZ	nlen = 0;
	T_TAD	*doc = NULL;
	BOOL	put = FALSE;
	ID	key;
	ER	er, r = EX_OK;

	if ( !of->ddirty ) {
		return EX_OK;
	}
	/*
	 * What is put is the copy with its links saying on which volume
	 * their objects are (om_link_fix), as the desktop saves a record:
	 * a link written with the bare UUID of an object of another volume
	 * is given that volume's UUID
	 */
	if ( of->dlen > 0 ) {
		now = (UB *)Kmalloc((SZ)of->dlen);
		if ( now == NULL ) {
			return EX_NOMEM;
		}
		knl_memcpy(now, of->db, (SZ)of->dlen);
		nlen = (SZ)of->dlen;
		er = om_link_fix(&now, &nlen, &of->n.u);
		if ( er < E_OK ) {
			Kfree(now);
			return fx(er);
		}
	}
	er = om_obj_lock(&of->n.u);
	if ( er < E_OK ) {
		if ( now != NULL ) Kfree(now);
		return fx(er);
	}
	key = ob_opn_obj(&of->n.u, OB_OP_READ | OB_OP_WRITE | OB_OP_ATRRD | OB_O_WEXCL);
	if ( key < E_OK ) {
		om_obj_unlock(&of->n.u);
		if ( now != NULL ) Kfree(now);
		return fk(key);
	}
	er = doc_read0(key, &was, &wlen);
	if ( er < E_OK ) {
		r = fx(er);
	} else if ( wlen != of->d0len || ( was != NULL ? ts_crc32c(was, (SZ)wlen) : 0 ) != of->d0crc ) {
		r = EX_BUSY;
		DLOG(FS, (UB *)"objfs: document not put back: record 0 changed since it was opened\n");
	} else if ( doc_shown(&of->n.u) ) {
		r = EX_BUSY;			/* a window opened it since: it would save over this */
		DLOG(FS, (UB *)"objfs: document not put back: a window shows it\n");
	} else if ( wlen == (UD)nlen && bytes_same(was, now, wlen) ) {
		of->ddirty = FALSE;		/* the same text: nothing to write */
	} else {
		er = ( nlen > 0 ) ? tad_parse(now, nlen, NULL, &doc) : E_PAR;
		if ( doc != NULL ) tad_free(doc);
		if ( er < E_OK ) {
			r = EX_INVAL;
			DLOG(FS, (UB *)"objfs: document not put back: %d bytes not xmlTAD (%d)\n",
			     (INT)nlen, (INT)er);
		} else {
			er = ob_rpl_rec(key, 0, now, nlen);
			r = ( er < E_OK ) ? fx(er) : EX_OK;
			put = ( er >= E_OK );
		}
	}
	ob_cls_obj(key);
	if ( put ) {
		/* the objects its links name: counted by what changed, links added and links gone */
		if ( !om_store_counts(&of->n.u) ) {
			om_store_relink(&of->n.u, was, (SZ)wlen, now, nlen);
		}
	}
	om_obj_unlock(&of->n.u);
	if ( put ) {
		/* the desktop reads it again; out of the object's lock, which the store takes inside its own */
		om_store_outdated(&of->n.u, 0);
	}
	if ( was != NULL ) Kfree(was);
	if ( put ) {
		of->d0len = (UD)nlen;
		of->d0crc = ( nlen > 0 ) ? ts_crc32c(now, nlen) : 0;
		of->ddirty = FALSE;
	}
	if ( now != NULL ) Kfree(now);
	return r;
}

/*
 * An open file of a device of characters is devfs.c's, one of a block
 * device (a medium put in) blkfile.c's: its calls go there, and
 * T_FILE.dir_off (a FAT file's, not used here otherwise) says which.
 */
#define OF_TTY		1
#define OF_BLK		2
#define IS_TTY(f)	( (f)->dir_off == OF_TTY || (f)->dir_off == OF_BLK )
#define IS_BLK(f)	( (f)->dir_off == OF_BLK )
#define DEVF(f)		( IS_BLK(f) ? &knl_fimp_blkdev : &knl_fimp_ttydev )

/*
 * A device object other than the devices of characters of devfs.c: a
 * disk of a medium put in opens as a block device (blkfile.c); the
 * others (the sound, ...) are not opened as files yet.
 */
LOCAL ER dev_open( CONST ONODE *nd, UINT oflags, T_FILE *f )
{
	ER	er = knl_blkfile_open(&nd->u, oflags, f);

	if ( er == EX_NOENT ) {
		return EX_ACCES;
	}
	if ( er >= EX_OK ) {
		f->dir_off = OF_BLK;
	}
	return er;
}

/* What a device object is listed as: a disk a block device, the rest devices of characters */
LOCAL UINT dev_kind( CONST TS_UUID *u )
{
	UB	nm[32];

	return ( knl_obdev_disk_name(u, nm, (INT)sizeof(nm)) >= E_OK ) ? FS_IFBLK : FS_IFCHR;
}

LOCAL ER of_open_on( CONST char *path, UINT oflags, T_FILE *f, OCHAIN *ch );
LOCAL ER mode_put( CONST TS_UUID *u, UB kind, UINT mode );

/*
 * The objects that open files of objfs name, with how many name each,
 * under ob_mtxid: an object the POSIX layer made ("tessronos.posixMade",
 * xf_create_posix) whose last name is taken away while a file is open
 * on it is deleted when the last of them is closed (gone), as unlink(2)
 * leaves a file to those that have it open. A file opened by its UUID
 * (the loader's) is counted too.
 */
typedef struct oopen {
	struct oopen	*next;
	TS_UUID		u;
	INT		n;
	BOOL		gone;		/* its last name taken: deleted at the last close */
} OOPEN;

LOCAL OOPEN	*of_opens = NULL;

LOCAL OOPEN *open_find( CONST TS_UUID *u )
{
	OOPEN	*o;

	for ( o = of_opens; o != NULL && ts_uuid_cmp(&o->u, u) != 0; o = o->next ) ;
	return o;
}

/* One more open file on u; FALSE when there is no memory to count it */
LOCAL BOOL open_add( CONST TS_UUID *u )
{
	OOPEN	*o, *n = (OOPEN *)Kcalloc(1, sizeof(OOPEN));

	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	o = open_find(u);
	if ( o == NULL && n != NULL ) {
		n->u = *u;
		n->next = of_opens;
		of_opens = n;
		o = n;
		n = NULL;
	}
	if ( o != NULL ) o->n++;
	tk_unl_mtx(ob_mtxid);
	if ( n != NULL ) Kfree(n);
	return (BOOL)( o != NULL );
}

/* One open file on u fewer: TRUE when it was the last and the object is to go */
LOCAL BOOL open_drop( CONST TS_UUID *u )
{
	OOPEN	**pp, *o;
	BOOL	go = FALSE;

	tk_loc_mtx(ob_mtxid, TMO_FEVR);
	for ( pp = &of_opens; *pp != NULL && ts_uuid_cmp(&(*pp)->u, u) != 0; pp = &(*pp)->next ) ;
	o = *pp;
	if ( o != NULL && --o->n <= 0 ) {
		*pp = o->next;
		go = o->gone;
	} else {
		o = NULL;
	}
	tk_unl_mtx(ob_mtxid);
	if ( o != NULL ) Kfree(o);
	return go;
}

/* Whether the POSIX layer made the object (xf_create_posix, xf_symlink, of_mkdir) */
LOCAL BOOL posix_made( CONST TS_UUID *u )
{
	SZ	len = 0;
	UB	*j = om_obj_meta(u, &len);
	BOOL	made;

	if ( j == NULL ) return FALSE;
	made = (BOOL)( knl_oj_path(j, (INT)len, "tessronos", "posixMade") >= 0 );
	Kfree(j);
	return made;
}

/*
 * An object whose last name a POSIX program took away (unlink, rmdir,
 * the one a rename replaces), or the last open file on such an object
 * closed (at_close): deleted when the POSIX layer made it, nothing links
 * to it and no window of the desktop shows it, as unlink(2) deletes a
 * file -- now, or, while files are open on it, when the last is closed.
 * The deletion is the system's (om_store_delete_sys): taking the last
 * name was what the caller's rights had to allow, as with unlink(2).
 * Any other object stays a 屑実身, for 屑実身操作 to give back or delete
 * (design 7.2): a document the person made is never lost by a POSIX
 * program taking its name.
 */
LOCAL void posix_gone( CONST TS_UUID *u, BOOL at_close )
{
	OOPEN	*o;
	ER	er;

	if ( om_store_refs(u) != 0 || !posix_made(u) ) {
		return;
	}
	if ( !at_close ) {
		tk_loc_mtx(ob_mtxid, TMO_FEVR);
		o = open_find(u);
		if ( o != NULL ) o->gone = TRUE;
		tk_unl_mtx(ob_mtxid);
		if ( o != NULL ) return;	/* deleted at the last close */
	}
	if ( wm_obj_showing_main(u) > 0 ) {
		return;				/* the desktop shows it: a 屑実身, as it is */
	}
	er = om_store_delete_sys(u);
	if ( er < E_OK && DLOG_ON(FS) ) {
		char	us[TS_UUID_STRLEN + 1];

		ts_uuid_text(u, us);
		DLOG(FS, (UB *)"objfs: %s left a 屑実身: not deleted (%d)\n", us, (INT)er);
	}
}

/*
 * Files open only to read whose objects are kept open (of_hold): no
 * more than RD_HOLDS, so that the objects open at once stay well within
 * what TSFS keeps (TSFS_MAX_OD) for everyone else; past them a file is
 * read as before, its object opened for each read.
 */
#define RD_HOLDS	256		/* a quarter of TSFS_MAX_OD (tsfs.c) */

LOCAL INT	rd_holds = 0;

/*
 * The object of an open file kept open (OFILE.h), from the first call
 * that needs it on; FALSE when it is not (no room to open it, or too
 * many kept for reading), and the caller opens it for the one call. One
 * open for writing is kept not to keep out a WEXCL key that comes later;
 * one open only to read gives way to a key opened exclusively, its reads
 * refused while that is open (tsfs.c kept_may_read).
 */
LOCAL BOOL of_hold( OFILE *of )
{
	ID	key;
	ER	er;

	if ( of->h.hnd >= 0 ) {
		return TRUE;
	}
	if ( ( of->ops & OB_OP_WRITE ) == 0 ) {
		if ( __atomic_add_fetch(&rd_holds, 1, __ATOMIC_ACQ_REL) > RD_HOLDS ) {
			__atomic_sub_fetch(&rd_holds, 1, __ATOMIC_ACQ_REL);
			return FALSE;
		}
		of->rdhold = TRUE;
	}
	key = ob_opn_obj(&of->n.u, of->ops | OB_O_KEPT);
	er = ( key >= E_OK ) ? knl_ob_key_hold(key, &of->h, NULL) : (ER)key;
	if ( key >= E_OK ) ob_cls_obj(key);	/* the hold keeps the object open */
	if ( er < E_OK ) {
		of->h.hnd = -1;
		if ( of->rdhold ) {
			of->rdhold = FALSE;
			__atomic_sub_fetch(&rd_holds, 1, __ATOMIC_ACQ_REL);
		}
		return FALSE;
	}
	return TRUE;
}

LOCAL ER of_open( T_MOUNT *m, CONST char *path, UINT oflags, T_FILE *f )
{
	OCHAIN	ch = { 0, 0, NULL };
	ER	er;

	(void)m;
	er = of_open_on(path, oflags, f, &ch);
	if ( er < EX_OK || IS_TTY(f) || f->obj == NULL || f->mount != m ) {
		/* a FIFO is a pipe's open file now (knl_fifo_open) */
		/* a device of characters is devfs.c's open file: named by nothing of here */
		if ( ch.u != NULL ) Kfree(ch.u);
		return er;
	}
	((OFILE *)f->obj)->ch = ch;		/* the open file's from here */
	return er;
}

/* of_open, the objects walked through into *ch */
LOCAL ER of_open_on( CONST char *path, UINT oflags, T_FILE *f, OCHAIN *ch )
{
	OFILE	*of;
	ONODE	nd;
	CONST UB *last;
	INT	len;
	ER	er;
	BOOL	wr = ( ( oflags & O_ACCMODE ) != O_RDONLY );
	BOOL	late = FALSE;
	UINT	how = ( oflags & FS_O_NOFOLLOW ) ? WK_NOFOLLOW : 0;
	T_TSFSLZ lz;

	knl_memset(&lz, 0, sizeof(lz));
	er = walk_c(path, &nd, ( oflags & O_CREAT ) ? &last : NULL, &len, ch, how);
	while ( er == EX_NOENT && ( oflags & O_CREAT ) != 0 && last != NULL ) {
		UB	*name;
		TS_UUID	u, box;

		if ( nd.node != N_OBJ || nd.kind != K_DIR ) {
			return EX_ACCES;
		}
		if ( len >= FS_NAME_MAX ) return EX_NAMETOOLONG;
		if ( !may(&nd.u, OB_OP_WRITE) ) {
			return EX_ACCES;
		}
		/* the box locked and the name looked up again: one made meanwhile is opened, or EX_EXIST */
		box = nd.u;
		er = om_box_lock(&box);
		if ( er < E_OK ) return fx(er);
		er = walk_c(path, &nd, &last, &len, NULL, how);
		if ( er != EX_NOENT || last == NULL || nd.node != N_OBJ || ts_uuid_cmp(&nd.u, &box) != 0 ) {
			om_box_unlock(&box);
			if ( er == EX_NOENT && last != NULL ) continue;	/* the box moved: from where it is now */
			if ( er >= EX_OK ) er = walk_c(path, &nd, NULL, NULL, ch, how);
			break;
		}
		name = (UB *)Kmalloc((SZ)len + 1);
		if ( name == NULL ) {
			om_box_unlock(&box);
			return EX_NOMEM;
		}
		knl_memcpy(name, last, len);
		name[len] = 0;
		name_raw(name, name, len + 1);
		/* on the medium when the file is closed or synced, not before open returns */
		knl_tsfs_lazy_begin();
		er = xf_create_posix(name, &box, &u);
		Kfree(name);
		/*
		 * The mode the opener named, its umask taken away: as chmod gives
		 * it. One without the rights this open asks for (0444 for git's
		 * objects and tar's read only files) is put only once the file is
		 * held open below: the open that made the file has the access it
		 * asked for whatever the mode, as open(2) with O_CREAT
		 */
		if ( er >= E_OK && f->cmode != FS_CMODE_NONE ) {
			late = ( wr && ( f->cmode & 0200U ) == 0 )
			    || ( ( oflags & O_ACCMODE ) != O_WRONLY && ( f->cmode & 0400U ) == 0 );
			if ( !late ) er = mode_put(&u, K_FILE, f->cmode);
		}
		knl_tsfs_lazy_end(&lz);
		box_forget(&box);
		om_box_unlock(&box);
		if ( er < E_OK ) {
			return fx(er);
		}
		er = walk_c(path, &nd, NULL, NULL, ch, 0);
		oflags &= ~(UINT)( O_TRUNC | O_EXCL );
		break;
	}
	if ( er >= EX_OK && ( oflags & ( O_CREAT | O_EXCL ) ) == ( O_CREAT | O_EXCL ) ) {
		return EX_EXIST;
	}
	if ( er < EX_OK ) {
		return er;
	}
	if ( nd.kind == K_LINK ) {
		return EX_LOOP;			/* FS_O_NOFOLLOW and the last name a link, as Linux */
	}
	if ( nd.kind == K_ANON ) {
		return EX_NXIO;			/* a pipe or socket of another process: not opened by name here */
	}
	if ( nd.kind == K_NONE ) {
		return ( oflags & O_DIRECTORY ) ? EX_NOTDIR : EX_ACCES;	/* a window, a channel */
	}
	if ( nd.kind == K_FIFO ) {
		if ( ( oflags & O_DIRECTORY ) != 0 ) return EX_NOTDIR;
		if ( wr && !may(&nd.u, OB_OP_WRITE) ) return EX_ACCES;
		if ( ( oflags & O_ACCMODE ) != O_WRONLY && !may(&nd.u, OB_OP_READ) ) return EX_ACCES;
		return knl_fifo_open(&nd.u, oflags, f);
	}
	if ( nd.kind == K_DEV ) {
		if ( ( oflags & O_DIRECTORY ) != 0 ) return EX_NOTDIR;
		if ( !may(&nd.u, wr ? OB_OP_WRITE : OB_OP_READ) ) return EX_ACCES;
		er = knl_ttydev_open(&nd.u, oflags, f);
		if ( er == EX_NOENT ) {
			return dev_open(&nd, oflags, f);
		}
		if ( er >= EX_OK ) {
			f->dir_off = OF_TTY;
		}
		return er;
	}
	if ( nd.kind == K_DIR ) {
		if ( wr ) return EX_ISDIR;
		f->mode = FS_IFDIR;
	} else {
		if ( ( oflags & O_DIRECTORY ) != 0 ) return EX_NOTDIR;
		if ( nd.kind == K_DOC ) {
			er = doc_check(&nd, oflags);
			if ( er < EX_OK ) return er;
		} else if ( wr && nd.kind != K_FILE ) {
			return EX_ACCES;		/* a program: read only here */
		}
		if ( wr && !may(&nd.u, OB_OP_WRITE) ) {
			return EX_ACCES;
		}
		if ( !wr && !may(&nd.u, OB_OP_READ) ) {
			return EX_ACCES;
		}
		f->mode = FS_IFREG;
	}
	of = (OFILE *)Kcalloc(1, sizeof(OFILE));
	if ( of == NULL ) {
		return EX_NOMEM;
	}
	of->n = nd;
	of->h.hnd = -1;
	of->ops = ( wr ? OB_OP_WRITE : 0 ) | ( ( oflags & O_ACCMODE ) != O_WRONLY ? OB_OP_READ : 0 );
	if ( nd.kind == K_DOC ) {
		er = doc_load(of, oflags);
		if ( er < EX_OK ) {
			if ( of->db != NULL ) Kfree(of->db);
			Kfree(of);
			return er;
		}
		f->size = of->dlen;
	} else if ( f->mode == FS_IFREG ) {
		if ( wr && ( oflags & O_TRUNC ) != 0 && om_obj_lock(&nd.u) >= E_OK ) {
			/* under the file's lock, as a write (of_write); on the medium at the close */
			knl_tsfs_lazy_begin();
			if ( of_hold(of) ) {
				(void)knl_ob_hold_trn_rec(&of->h, nd.rec, 0);
				of->wrote = TRUE;
			} else {
				ID	key = ob_opn_obj(&nd.u, OB_OP_WRITE);

				if ( key >= E_OK ) {
					(void)ob_trn_rec(key, nd.rec, 0);
					ob_cls_obj(key);
					of->wrote = TRUE;
				}
			}
			knl_tsfs_lazy_end(&lz);
			om_obj_unlock(&nd.u);
		}
		f->size = rec_size(&nd.u, nd.rec);
	}
	if ( late && nd.kind == K_FILE ) {
		/* held with the rights asked for, then the mode named (above) */
		(void)of_hold(of);
		knl_tsfs_lazy_begin();
		(void)mode_put(&nd.u, K_FILE, f->cmode);
		knl_tsfs_lazy_end(&of->lz);
	}
	knl_tsfs_lazy_merge(&of->lz, &lz);
	of->counted = open_add(&nd.u);
	f->obj = of;
	f->ino = ( nd.node == N_OBJ ) ? ino_of(&nd.u) : (UD)nd.node;
	f->offset = 0;
	return EX_OK;
}

LOCAL ER of_close( T_FILE *f )
{
	OFILE	*of = (OFILE *)f->obj;
	ER	r = EX_OK;
	BOOL	put = FALSE, wrote;

	if ( IS_TTY(f) ) return DEVF(f)->close(f);
	if ( of == NULL ) return EX_OK;
	/*
	 * What the close changes -- the object closed, record 0 and the
	 * metadata made again, a document put back -- closed into the log
	 * one after another and waited for once at the end, with what the
	 * file's making and cutting left (design 7.3)
	 */
	knl_tsfs_lazy_begin();
	if ( of->n.kind == K_DOC ) {
		/* a document written: its copy put back now, or the close says why not */
		if ( of->ddirty ) put = TRUE;
		if ( !f->mount->gone ) r = doc_commit(of);
		if ( of->db != NULL ) Kfree(of->db);
		of->db = NULL;
	}
	wrote = of->wrote;
	knl_ob_key_drop(&of->h);		/* closes the object: what was written goes to the medium */
	if ( of->rdhold ) {
		of->rdhold = FALSE;
		__atomic_sub_fetch(&rd_holds, 1, __ATOMIC_ACQ_REL);
	}
	if ( f->mount->gone ) {
		of->wrote = FALSE;		/* its volume is not there to make record 0 again on */
	}
	if ( of->wrote ) {
		ER	rf = xf_refresh(&of->n.u);

		if ( rf < E_OK && DLOG_ON(FS) ) {
			char	us[TS_UUID_STRLEN + 1];

			ts_uuid_text(&of->n.u, us);
			DLOG(FS, (UB *)"objfs: close %s by task %d: record 0 not made again (%d)\n",
			     us, (INT)tk_get_tid(), (INT)rf);
		}
		if ( of->n.hasparent ) box_forget_ent(&of->n.parent, &of->n.u);
	}
	if ( of->ch.u != NULL ) Kfree(of->ch.u);
	if ( of->dl != NULL ) box_put(of->dl);
	/* the last open file on an object whose last name went: the object goes now */
	if ( of->counted && open_drop(&of->n.u) && !f->mount->gone ) {
		posix_gone(&of->n.u, TRUE);
	}
	/* a file only read changed nothing that has to be waited for (the time it was read) */
	knl_tsfs_lazy_end(( put || wrote ) ? &of->lz : NULL);
	if ( knl_tsfs_lazy_wait(&of->lz) < E_OK && r >= EX_OK ) r = EX_IO;
	Kfree(of);
	f->obj = NULL;
	return r;
}

/*
 * len bytes of the record read from off into buf: how many, 0 at or past
 * the end. The open file's offset is not touched: of_read moves it on
 * under the common layer's offset lock, of_preadv leaves it.
 */
LOCAL INT of_read_at( T_FILE *f, void *buf, SZ len, UD off )
{
	OFILE	*of = (OFILE *)f->obj;
	SZ	asz = 0;
	INT	r;
	ID	key;
	ER	er;

	if ( of->n.kind == K_DOC ) {
		/* the copy taken at the open, under the lock its writers take */
		er = om_obj_lock(&of->n.u);
		if ( er < E_OK ) return fx(er);
		r = doc_read_at(of, buf, len, off);
		om_obj_unlock(&of->n.u);
		return r;
	}
	er = E_BUSY;
	if ( ( of->ops & OB_OP_READ ) != 0 && of_hold(of) ) {
		/* E_BUSY: a key that keeps readers out is open; the key of the read waits for it */
		er = knl_ob_hold_rea_rec(&of->h, of->n.rec, (D)off, buf, len, &asz);
	}
	if ( er == E_BUSY ) {
		key = ob_opn_obj(&of->n.u, OB_OP_READ);
		if ( key < E_OK ) {
			return fk(key);
		}
		er = ob_rea_rec(key, of->n.rec, (D)off, buf, len, &asz);
		ob_cls_obj(key);
	}
	if ( er == E_NOEXS || er == E_PAR ) {
		return 0;			/* at or past the end */
	}
	if ( er < E_OK ) {
		return fx(er);
	}
	return (INT)asz;
}

LOCAL INT of_read( T_FILE *f, void *buf, SZ len )
{
	INT	r;

	if ( IS_TTY(f) ) return DEVF(f)->read(f, buf, len);
	r = of_read_at(f, buf, len, f->offset);
	if ( r > 0 ) f->offset += (UD)r;
	return r;
}

LOCAL INT of_write_at( T_FILE *f, CONST void *buf, SZ len, UD off, BOOL apd, UD *p_at );

/*
 * A write under the file's lock (om_obj_lock): while another open file's
 * closing makes record 0 and the metadata again (xf_refresh) its key
 * keeps writers out, and a write that came then would be refused
 * (E_BUSY); it waits for the closing instead. The open file's offset is
 * the common layer's to keep (its offset lock): it is moved on here
 * from where the write ended.
 */
LOCAL INT of_write( T_FILE *f, CONST void *buf, SZ len )
{
	OFILE	*of = (OFILE *)f->obj;
	UD	at = 0;
	INT	r;
	ER	er;

	if ( IS_TTY(f) ) return DEVF(f)->write(f, buf, len);
	if ( of->n.kind != K_FILE && of->n.kind != K_DOC ) {
		return EX_ACCES;
	}
	er = om_obj_lock(&of->n.u);
	if ( er < E_OK ) {
		return fx(er);
	}
	r = ( of->n.kind == K_DOC )
	  ? doc_write_at(of, buf, len, f->offset, ( f->oflags & O_APPEND ) != 0, &at)
	  : of_write_at(f, buf, len, f->offset, ( f->oflags & O_APPEND ) != 0, &at);
	if ( r >= 0 && of->n.kind == K_DOC ) f->size = of->dlen;
	if ( r >= 0 ) f->offset = at;
	om_obj_unlock(&of->n.u);
	return r;
}

/*
 * The vector read from off, the open file's offset left as it is: one
 * piece after another, a short one ending it. A terminal has no offset.
 */
LOCAL INT of_preadv( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off )
{
	SZ	total = 0;
	INT	i, r = 0;

	if ( IS_TTY(f) ) {
		return ( DEVF(f)->preadv != NULL ) ? DEVF(f)->preadv(f, iov, cnt, off) : EX_SPIPE;
	}
	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len == 0 ) continue;
		r = of_read_at(f, iov[i].base, iov[i].len, off + (UD)total);
		if ( r < 0 ) break;
		total += r;
		if ( r < iov[i].len ) break;
	}
	return ( total > 0 || r >= 0 ) ? (INT)total : r;
}

/*
 * The vector written at off under the file's lock, so that no other
 * write of the file comes between its pieces; with O_APPEND each piece
 * goes to the end, as Linux's pwrite does. The open file's offset is
 * left as it is.
 */
LOCAL INT of_pwritev( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off )
{
	OFILE	*of = (OFILE *)f->obj;
	BOOL	apd = ( f->oflags & O_APPEND ) != 0;
	SZ	total = 0;
	UD	at = off;
	INT	i, r = 0;
	ER	er;

	if ( IS_TTY(f) ) {
		return ( DEVF(f)->pwritev != NULL ) ? DEVF(f)->pwritev(f, iov, cnt, off) : EX_SPIPE;
	}
	if ( of->n.kind != K_FILE && of->n.kind != K_DOC ) {
		return EX_ACCES;
	}
	er = om_obj_lock(&of->n.u);
	if ( er < E_OK ) {
		return fx(er);
	}
	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len == 0 ) continue;
		r = ( of->n.kind == K_DOC ) ? doc_write_at(of, iov[i].base, iov[i].len, at, apd, &at)
		  : of_write_at(f, iov[i].base, iov[i].len, at, apd, &at);
		if ( r < 0 ) break;
		total += r;
		if ( r < iov[i].len ) break;
	}
	if ( of->n.kind == K_DOC ) f->size = of->dlen;
	om_obj_unlock(&of->n.u);
	return ( total > 0 || r >= 0 ) ? (INT)total : r;
}

/*
 * The size of the record as the object has it now, taken when larger
 * than the open file's: another open file's writes may have lengthened
 * it. Only ever larger, so that a size not found never cuts the record.
 */
LOCAL void size_up( T_FILE *f, OFILE *of )
{
	UD	sz = rec_size(&of->n.u, of->n.rec);

	if ( sz > f->size ) f->size = sz;
}

/*
 * len bytes of buf written to the record at off, or at its end when apd,
 * under the file's lock: how many, where the write ended in *p_at.
 */
LOCAL INT of_write_at( T_FILE *f, CONST void *buf, SZ len, UD off, BOOL apd, UD *p_at )
{
	OFILE	*of = (OFILE *)f->obj;
	SZ	asz = 0;
	UD	end = 0;
	ID	key;
	ER	er;

	if ( apd ) {
		/*
		 * O_APPEND: the end is taken where the record is written, in
		 * the same hold of the volume as the write, so that writers
		 * after the end at once (another open file, another key)
		 * never write over one another
		 */
		if ( of_hold(of) ) {
			er = knl_ob_hold_wre_rec(&of->h, of->n.rec, buf, len, &asz, &end);
		} else {
			key = ob_opn_obj(&of->n.u, OB_OP_WRITE);
			if ( key < E_OK ) {
				return fk(key);
			}
			er = knl_ob_wre_rec(key, of->n.rec, buf, len, &asz, &end);
			ob_cls_obj(key);
		}
		if ( er < E_OK ) {
			return fx(er);
		}
		of->wrote = TRUE;
		*p_at = end;
		f->size = end;
		return (INT)asz;
	}
	if ( off > f->size ) {
		/* the size this open file knows may be behind another open file's writes */
		size_up(f, of);
	}
	if ( of_hold(of) ) {
		er = E_OK;
		if ( off > f->size ) {
			/* past the end: the record lengthened to there, which reads
			   as zeros, in one change */
			er = knl_ob_hold_trn_rec(&of->h, of->n.rec, off);
		}
		if ( er >= E_OK ) {
			er = knl_ob_hold_wri_rec(&of->h, of->n.rec, (D)off, buf, len, &asz);
		}
		if ( er < E_OK ) {
			return fx(er);
		}
	} else {
		key = ob_opn_obj(&of->n.u, OB_OP_WRITE);
		if ( key < E_OK ) {
			return fk(key);
		}
		if ( off > f->size ) {
			er = ob_trn_rec(key, of->n.rec, off);
			if ( er < E_OK ) {
				ob_cls_obj(key);
				return fx(er);
			}
		}
		er = ob_wri_rec(key, of->n.rec, (D)off, buf, len, &asz);
		ob_cls_obj(key);
		if ( er < E_OK ) {
			return fx(er);
		}
	}
	of->wrote = TRUE;
	*p_at = off + (UD)asz;
	if ( *p_at > f->size ) f->size = *p_at;
	return (INT)asz;
}

/*
 * The record cut to len, or lengthened with zeros (a byte written at
 * len - 1), under the file's lock as a write: the open file's offset
 * is not touched.
 */
LOCAL ER of_truncate( T_FILE *f, UD len )
{
	OFILE	*of = (OFILE *)f->obj;
	UD	at = 0;
	INT	r;
	ID	key;
	ER	er;

	if ( of->n.kind == K_DOC ) {
		er = om_obj_lock(&of->n.u);
		if ( er < E_OK ) {
			return fx(er);
		}
		er = doc_cut(of, len);
		if ( er >= EX_OK ) f->size = of->dlen;
		om_obj_unlock(&of->n.u);
		return er;
	}
	if ( of->n.kind != K_FILE ) {
		return EX_ACCES;
	}
	er = om_obj_lock(&of->n.u);
	if ( er < E_OK ) {
		return fx(er);
	}
	if ( len > f->size ) {
		size_up(f, of);
	}
	if ( len > f->size ) {
		r = of_write_at(f, (CONST UB *)"", 1, len - 1, FALSE, &at);
		om_obj_unlock(&of->n.u);
		return ( r < 0 ) ? r : EX_OK;
	}
	if ( of_hold(of) ) {
		er = knl_ob_hold_trn_rec(&of->h, of->n.rec, len);
	} else {
		key = ob_opn_obj(&of->n.u, OB_OP_WRITE);
		if ( key < E_OK ) {
			om_obj_unlock(&of->n.u);
			return fk(key);
		}
		er = ob_trn_rec(key, of->n.rec, len);
		ob_cls_obj(key);
	}
	om_obj_unlock(&of->n.u);
	if ( er < E_OK ) {
		return fx(er);
	}
	f->size = len;
	of->wrote = TRUE;
	return EX_OK;
}

/*
 * The stat of a process's descriptor no path names, as Linux's stat of
 * /proc/<pid>/fd/N tells the pipe, socket or anonymous inode itself: its
 * type by what readlink says (pipe:[N] a FIFO, socket:[N] a socket,
 * anon_inode:[N] none) and N as its number, owned by the process's user
 */
LOCAL ER anon_st( CONST ONODE *nd, T_FSXSTAT *st )
{
	UB	t[40];
	INT	i;
	UD	num = 0;
	T_OBPRT	*prt;

	t[0] = 0;
	if ( knl_obprc_link_text(&nd->u, (char *)t, (INT)sizeof(t)) < E_OK ) {
		return EX_NOENT;
	}
	t[sizeof(t) - 1] = 0;
	for ( i = 0; t[i] != 0 && t[i] != '['; i++ ) ;
	for ( i++; t[i] >= '0' && t[i] <= '9'; i++ ) num = num * 10 + (UD)( t[i] - '0' );
	st->st.mode = ( t[0] == 'p' ) ? ( FS_IFIFO | 0600 ) : ( t[0] == 's' ) ? ( 0140000 | 0777 ) : 0600;
	st->st.ino = num;
	st->st.size = 0;
	st->nlink = 1;
	prt = knl_ob_prt_get(&nd->u);
	if ( prt != NULL ) {
		st->uid = psx_id_of(&prt->owner);
		st->gid = psx_id_of(&prt->group);
		Kfree(prt);
	}
	return EX_OK;
}

/* The stat of a node */
LOCAL ER node_st( CONST ONODE *nd, T_FSXSTAT *st )
{
	T_OBPRT	*prt;
	T_OBREF	r;
	T_OBTIM	t;

	knl_memset(st, 0, sizeof(*st));
	st->st.ino = ino_of(&nd->u);
	st->st.mtime = (UD)( ( nd->mtime > 0 ) ? nd->mtime : ob_boot );
	if ( ob_ref_tim(&nd->u, &t) >= E_OK ) {
		/* the object's own times, read now: a file written since it was opened shows it */
		st->st.mtime = ( t.updated.sec > 0 ) ? (UD)t.updated.sec : 0;
		st->atime = ( t.read.sec > 0 ) ? (UD)t.read.sec : 0;
		st->ctime = ( t.changed.sec > 0 ) ? (UD)t.changed.sec : 0;
	}
	st->st.mode = ( nd->kind == K_DIR ) ? FS_IFDIR : ( nd->kind == K_DEV ) ? FS_IFCHR
		    : ( nd->kind == K_LINK ) ? FS_IFLNK : ( nd->kind == K_FIFO ) ? FS_IFIFO : FS_IFREG;
	if ( nd->kind == K_ANON ) {
		return anon_st(nd, st);
	}
	prt = knl_ob_prt_get(&nd->u);
	if ( prt != NULL ) {
		UINT	mode = prt->mode & 0777;

		if ( nd->kind == K_DOC ) mode = doc_bits(&nd->u, mode);
		if ( nd->kind == K_NONE ) mode &= ~0777U;	/* a window, a channel: never opened */
		if ( nd->kind == K_FILE && nd->exe ) {
			/* marked executable: an ELF taken in has no x of its own, so where it may be read */
			if ( ( mode & 0111U ) == 0 ) mode |= ( mode & 0444U ) >> 2;
		} else if ( nd->kind == K_FILE || nd->kind == K_DOC || nd->kind == K_FIFO ) {
			mode &= ~0111U;
		}
		if ( nd->kind == K_LINK ) mode = 0777;		/* as Linux shows a link's own */
		if ( ( prt->attr & OB_A_RONLY ) != 0 ) mode &= ~0222U;
		st->st.mode |= mode;
		st->uid = psx_id_of(&prt->owner);
		st->gid = psx_id_of(&prt->group);
	} else if ( nd->kind != K_NONE ) {
		st->st.mode |= ( nd->kind == K_DIR || nd->kind == K_PROG || nd->exe ) ? 0555 : 0444;
	}
	if ( prt != NULL ) Kfree(prt);
	if ( ob_ref_obj(&nd->u, &r) >= E_OK ) {
		/* the links to it and its second names, less the boxes that hold only these (objalias.c) */
		INT	nl = (INT)r.refcnt + ( ( nd->kind != K_DIR ) ? knl_objal_extra(&nd->u) : 0 );

		st->nlink = ( nl > 0 ) ? (UINT)nl : 1;
	}
	if ( nd->kind == K_DIR ) {
		st->st.size = 512;
	} else if ( nd->kind == K_FIFO ) {
		st->st.size = 0;		/* what is in its pipe is no size of the file */
	} else if ( nd->kind == K_LINK && knl_obprc_link_text(&nd->u, NULL, 0) >= E_OK ) {
		UB	*lt = link_target(&nd->u);	/* a process's link: the length of what it says */

		st->st.size = ( lt != NULL ) ? (UD)s_len(lt) : 0;
		if ( lt != NULL ) Kfree(lt);
	} else {
		st->st.size = rec_size(&nd->u, nd->rec);
	}
	if ( nd->kind == K_DEV ) {
		/* a device file of devfs, or a block device: what fstat of it tells too */
		if ( !knl_ttydev_st(&nd->u, st) ) (void)knl_blkfile_st(&nd->u, st);
	}
	return EX_OK;
}

LOCAL ER of_xstat( T_MOUNT *m, CONST char *path, T_FSXSTAT *st )
{
	ONODE	nd;
	ER	er;

	(void)m;
	er = walk(path, &nd, NULL, NULL);
	return ( er < EX_OK ) ? er : node_st(&nd, st);
}

/* The stat of the name itself: a link's own (its size the length of where it leads) */
LOCAL ER of_lxstat( T_MOUNT *m, CONST char *path, T_FSXSTAT *st )
{
	ONODE	nd;
	ER	er;

	(void)m;
	er = walk_nf(path, &nd, NULL, NULL);
	return ( er < EX_OK ) ? er : node_st(&nd, st);
}

/*
 * The size of an open file now: its record's, which a write through
 * another open of the same file may have changed since this one last
 * looked (lseek SEEK_END and fstat see it, as Linux's see the inode's).
 * f->size follows it. One whose record cannot be read keeps f->size.
 */
LOCAL UD of_cursize( T_FILE *f )
{
	OFILE	*of = (OFILE *)f->obj;
	UD	sz;

	if ( IS_TTY(f) || of == NULL || f->mode != FS_IFREG ) {
		return f->size;
	}
	if ( of->n.kind == K_DOC ) {
		return f->size = of->dlen;	/* the copy it reads and writes */
	}
	if ( rec_size_of(&of->n.u, of->n.rec, &sz) ) {
		f->size = sz;
	}
	return f->size;
}

LOCAL ER of_fxstat( T_FILE *f, T_FSXSTAT *st )
{
	OFILE	*of = (OFILE *)f->obj;
	ER	er;

	if ( IS_TTY(f) ) {
		ONODE	nd;

		/* the device file it was opened by, as stat of that path tells it (Linux's fstat of a tty) */
		knl_memset(&nd, 0, sizeof(nd));
		nd.node = N_OBJ;
		nd.kind = K_DEV;
		if ( !( IS_BLK(f) ? knl_blkfile_uuid(f, &nd.u) : knl_ttydev_uuid(f, &nd.u) ) ) return DEVF(f)->fxstat(f, st);
		return node_st(&nd, st);
	}
	er = node_st(&of->n, st);

	if ( er >= EX_OK && f->mode == FS_IFREG ) {
		st->st.size = of_cursize(f);
	}
	return er;
}

/*
 * The times to the nanosecond (design 7.2): a stored object's own four;
 * one that keeps none (a device, a process) the seconds node_st gives.
 */
LOCAL void stx_of( T_FSSTATX *s, CONST TS_UUID *u )
{
	T_OBTIM	t;

	if ( u != NULL && ob_ref_tim(u, &t) >= E_OK ) {
		s->atime.sec = t.read.sec;
		s->atime.nsec = t.read.nsec;
		s->mtime.sec = t.updated.sec;
		s->mtime.nsec = t.updated.nsec;
		s->ctime.sec = t.changed.sec;
		s->ctime.nsec = t.changed.nsec;
		s->btime.sec = t.made.sec;
		s->btime.nsec = t.made.nsec;
		s->mask = FS_STX_ATIME | FS_STX_MTIME | FS_STX_CTIME | FS_STX_BTIME;
		return;
	}
	s->mtime.sec = (D)s->x.st.mtime;
	s->atime.sec = (D)( ( s->x.atime != 0 ) ? s->x.atime : s->x.st.mtime );
	s->ctime.sec = (D)( ( s->x.ctime != 0 ) ? s->x.ctime : s->x.st.mtime );
	s->mask = FS_STX_ATIME | FS_STX_MTIME | FS_STX_CTIME;
}

LOCAL ER of_statx( T_MOUNT *m, CONST char *path, UINT flags, T_FSSTATX *st )
{
	ONODE	nd;
	ER	er;

	(void)m;
	er = ( ( flags & FS_AT_NOFOLLOW ) != 0 ) ? walk_nf(path, &nd, NULL, NULL) : walk(path, &nd, NULL, NULL);
	if ( er >= EX_OK ) er = node_st(&nd, &st->x);
	if ( er >= EX_OK ) stx_of(st, ( nd.kind == K_DEV ) ? NULL : &nd.u);
	return er;
}

LOCAL ER of_fstatx( T_FILE *f, T_FSSTATX *st )
{
	OFILE	*of = (OFILE *)f->obj;
	ER	er = of_fxstat(f, &st->x);

	if ( er >= EX_OK ) stx_of(st, ( IS_TTY(f) || of->n.kind == K_DEV ) ? NULL : &of->n.u);
	return er;
}

/*
 * The times set as utimensat sets them (design 7.3): now, by whoever may
 * write the object or is its owner; other times, by its owner alone
 * (EX_PERM for the others). A device, a process keeps none: nothing to
 * set.
 */
LOCAL ER node_utimens_do( CONST ONODE *nd, CONST T_FSTIME t[2] )
{
	T_OBTIM	ot;
	UINT	mask = 0;
	BOOL	now = TRUE;
	D	ns = 0;
	INT	i;
	ER	er;

	if ( nd->node != N_OBJ || nd->kind == K_DEV ) {
		return EX_OK;
	}
	knl_memset(&ot, 0, sizeof(ot));
	if ( ts_get_real(&ns) < E_OK || ns < 0 ) ns = 0;
	for ( i = 0; i < 2; i++ ) {
		T_OBTS	*o = ( i == 0 ) ? &ot.read : &ot.updated;

		if ( t != NULL && t[i].nsec == FS_UTIME_OMIT ) continue;
		mask |= ( i == 0 ) ? OB_TIM_READ : OB_TIM_UPDATED;
		if ( t == NULL || t[i].nsec == FS_UTIME_NOW ) {
			o->sec = ns / 1000000000LL;
			o->nsec = (UW)( ns % 1000000000LL );
		} else {
			o->sec = t[i].sec;
			o->nsec = t[i].nsec;
			now = FALSE;
		}
	}
	if ( mask == 0 ) {
		return EX_OK;
	}
	er = ob_set_tim(&nd->u, now ? ( mask | OB_TIM_NOW ) : mask, &ot);
	if ( er == E_OACV ) {
		return now ? EX_ACCES : EX_PERM;
	}
	if ( er == E_NOSPT ) {
		return EX_OK;			/* an object that keeps no times */
	}
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

/* node_utimens, what it changes made sure of later (design 7.3) */
LOCAL ER node_utimens( CONST ONODE *nd, CONST T_FSTIME t[2] )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = node_utimens_do(nd, t);
	knl_tsfs_lazy_end(NULL);
	return er;
}

LOCAL ER of_utimens( T_MOUNT *m, CONST char *path, CONST T_FSTIME t[2], UINT flags )
{
	ONODE	nd;
	ER	er;

	(void)m;
	er = ( ( flags & FS_AT_NOFOLLOW ) != 0 ) ? walk_nf(path, &nd, NULL, NULL) : walk(path, &nd, NULL, NULL);
	return ( er < EX_OK ) ? er : node_utimens(&nd, t);
}

LOCAL ER of_futimens( T_FILE *f, CONST T_FSTIME t[2] )
{
	OFILE	*of = (OFILE *)f->obj;

	if ( IS_TTY(f) ) {
		return EX_OK;			/* a terminal keeps no times */
	}
	return node_utimens(&of->n, t);
}

/* Whether the caller may look names up in the open box: its x, as box_search asks it */
LOCAL ER of_search( T_FILE *f )
{
	OFILE	*of = (OFILE *)f->obj;

	if ( IS_TTY(f) ) return EX_NOTDIR;
	return knl_ob_may_search(&of->n.u) ? EX_OK : EX_ACCES;
}

LOCAL void dent( T_DIRENT *d, CONST UB *name, UINT mode, UD ino )
{
	s_cpy(d->name, name, FS_NAME_MAX);
	d->mode = mode;
	d->size = 0;
	d->ino = ino;
}

/*
 * The names of the box from the offset on. The offset counts the names
 * of the list read when the listing began at offset 0 (the open, or a
 * seek back to 0 as rewinddir does), and that list is kept with the open
 * file until then: names taken out or added while the box is read
 * (rm -r takes each out as it reads it) do not move the names not yet
 * given, so none is skipped or given twice. As POSIX allows, a name
 * taken out after the listing began may still be given, and one added
 * after it is given only after a seek back to 0. Called under the
 * file's offset lock (fs_getdents), so of->dl is not changed by another
 * call meanwhile.
 */
LOCAL INT of_getdents( T_FILE *f, T_DIRENT *buf, INT nent )
{
	OFILE	*of = (OFILE *)f->obj;
	OLIST	*l;
	OENT	*e;
	INT	k = 0, i;
	ER	er = EX_OK;

	if ( f->offset == 0 || of->dl == NULL ) {
		l = box_list(&of->n.u, &er);
		if ( l == NULL ) {
			return er;
		}
		if ( of->dl != NULL ) box_put(of->dl);
		of->dl = l;
	}
	l = of->dl;
	e = l->e;
	for ( i = (INT)f->offset; i < l->n && k < nent; i++ ) {
		dent(&buf[k++], e[i].name, ( e[i].kind == K_DIR ) ? FS_IFDIR : ( e[i].kind == K_DEV ) ? dev_kind(&e[i].u)
				: ( e[i].kind == K_LINK ) ? FS_IFLNK : ( e[i].kind == K_FIFO ) ? FS_IFIFO : FS_IFREG,
				ino_of(&e[i].u));
		f->offset++;
	}
	return k;
}

/*
 * The boxes whose links a call changes locked (om_box_lock), in the
 * order of their UUIDs so that two calls never wait for each other; the
 * same box may be named twice. u is sorted in place.
 */
LOCAL ER boxes_lock( CONST TS_UUID **u, INT n )
{
	CONST TS_UUID *t;
	INT	i, j;
	ER	er;

	for ( i = 1; i < n; i++ ) {
		for ( j = i; j > 0 && ts_uuid_cmp(u[j - 1], u[j]) > 0; j-- ) {
			t = u[j - 1];
			u[j - 1] = u[j];
			u[j] = t;
		}
	}
	for ( i = 0; i < n; i++ ) {
		er = om_box_lock(u[i]);
		if ( er < E_OK ) {
			while ( --i >= 0 ) om_box_unlock(u[i]);
			return fx(er);
		}
	}
	return EX_OK;
}

LOCAL void boxes_unlock( CONST TS_UUID **u, INT n )
{
	while ( --n >= 0 ) om_box_unlock(u[n]);
}

/*
 * The box a new name would go into, and the name as the object will
 * have it, in memory of its own (*p_name, Kfree it)
 */
LOCAL ER name_free( CONST char *path, ONODE *dir, UB **p_name )
{
	CONST UB *last;
	UB	*name;
	INT	len;
	ER	er;

	*p_name = NULL;
	er = walk_nf(path, dir, &last, &len);
	if ( er >= EX_OK ) {
		return EX_EXIST;
	}
	if ( er != EX_NOENT || last == NULL ) {
		return er;
	}
	if ( dir->node != N_OBJ || dir->kind != K_DIR ) {
		return EX_ACCES;
	}
	if ( len >= FS_NAME_MAX ) {
		return EX_NAMETOOLONG;
	}
	name = (UB *)Kmalloc((SZ)len + 1);
	if ( name == NULL ) {
		return EX_NOMEM;
	}
	knl_memcpy(name, last, len);
	name[len] = 0;
	name_raw(name, name, len + 1);
	*p_name = name;
	return EX_OK;
}

/*
 * name_free with the box locked and the name looked up again under the
 * lock, as Linux looks the last name up again under the directory's
 * lock before it makes it: a name another caller made meanwhile is
 * EX_EXIST, not made twice. On EX_OK the box (dir->u) stays locked
 * until the caller has added the name and unlocks it. A box the path
 * leads to no longer (renamed meanwhile) is looked for again.
 */
LOCAL ER new_name( CONST char *path, ONODE *dir, UB **p_name )
{
	ONODE	now;
	CONST UB *last;
	INT	len;
	ER	er;

	for ( ;; ) {
		er = name_free(path, dir, p_name);
		if ( er < EX_OK ) {
			return er;
		}
		er = om_box_lock(&dir->u);
		if ( er < E_OK ) {
			Kfree(*p_name);
			*p_name = NULL;
			return fx(er);
		}
		er = walk_nf(path, &now, &last, &len);
		if ( er == EX_NOENT && last != NULL && now.node == N_OBJ
		  && ts_uuid_cmp(&now.u, &dir->u) == 0 ) {
			return EX_OK;
		}
		om_box_unlock(&dir->u);
		Kfree(*p_name);
		*p_name = NULL;
		if ( er >= EX_OK ) {
			return EX_EXIST;
		}
		if ( er != EX_NOENT || last == NULL ) {
			return er;
		}
	}
}

/* s as the text of a JSON string, every character the rules ask escaped; the bytes put */
LOCAL INT json_esc( UB *d, CONST UB *s )
{
	CONST char *hex = "0123456789abcdef";
	INT	i, k = 0;

	for ( i = 0; s[i] != 0; i++ ) {
		UB	c = s[i];

		if ( c == '"' || c == '\\' ) {
			d[k++] = '\\';
			d[k++] = c;
		} else if ( c < 0x20 ) {
			d[k++] = '\\'; d[k++] = 'u'; d[k++] = '0'; d[k++] = '0';
			d[k++] = (UB)hex[c >> 4];
			d[k++] = (UB)hex[c & 15];
		} else {
			d[k++] = c;
		}
	}
	return k;
}

LOCAL ER of_mkdir_do( T_MOUNT *m, CONST char *path )
{
	CONST char *a = "{\"name\":\"";
	CONST char *b = "\",\"relationship\":[],\"linktype\":false,\"refCount\":0,\"recordCount\":1,"
			"\"editable\":true,\"deletable\":true,\"readable\":true,"
			"\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\",\"defaultOpen\":true}},"
			"\"tessronos\":{\"posixMade\":true}}";
	CONST char *x = "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"";
	CONST char *y = "\">\n<figure>\n</figure>\n</tad>\n";
	ONODE	dir;
	UB	*name, *j, *t;
	T_OBCRE	c;
	TS_UUID	u;
	INT	jn, tn, nl, i;
	ER	er;

	(void)m;
	er = new_name(path, &dir, &name);
	if ( er < EX_OK ) {
		return er;
	}
	if ( !may(&dir.u, OB_OP_WRITE) ) {
		Kfree(name);
		om_box_unlock(&dir.u);
		return EX_ACCES;
	}
	/* an escaped byte takes at most six */
	nl = s_len(name);
	j = (UB *)Kmalloc((SZ)( s_len((CONST UB *)a) + 6 * nl + s_len((CONST UB *)b) + 1 ));
	t = (UB *)Kmalloc((SZ)( s_len((CONST UB *)x) + 6 * nl + s_len((CONST UB *)y) + 1 ));
	if ( j == NULL || t == NULL ) {
		if ( j != NULL ) Kfree(j);
		if ( t != NULL ) Kfree(t);
		Kfree(name);
		om_box_unlock(&dir.u);
		return EX_NOMEM;
	}
	jn = 0;
	for ( i = 0; a[i] != 0; i++ ) j[jn++] = (UB)a[i];
	jn += json_esc(j + jn, name);
	for ( i = 0; b[i] != 0; i++ ) j[jn++] = (UB)b[i];
	j[jn] = 0;

	tn = 0;
	for ( i = 0; x[i] != 0; i++ ) t[tn++] = (UB)x[i];
	for ( i = 0; name[i] != 0; i++ ) {
		switch ( name[i] ) {
		  case '&':	t[tn++] = '&'; t[tn++] = 'a'; t[tn++] = 'm'; t[tn++] = 'p'; t[tn++] = ';'; break;
		  case '<':	t[tn++] = '&'; t[tn++] = 'l'; t[tn++] = 't'; t[tn++] = ';'; break;
		  case '"':	t[tn++] = '&'; t[tn++] = 'q'; t[tn++] = 'u'; t[tn++] = 'o'; t[tn++] = 't'; t[tn++] = ';'; break;
		  default:	t[tn++] = name[i]; break;
		}
	}
	for ( i = 0; y[i] != 0; i++ ) t[tn++] = (UB)y[i];
	t[tn] = 0;
	Kfree(name);

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = j;
	c.jsonsz = jn;
	c.near = dir.u;
	er = ob_cre_obj(&c, &u);
	if ( er < E_OK ) {
		DLOG(FS, (UB *)"objfs: mkdir %s: ob_cre_obj %d\n", path, (INT)er);
	} else {
		er = om_obj_record_put(&u, 0, OB_RT_TAD, 0, t, tn);
		if ( er < E_OK ) {
			DLOG(FS, (UB *)"objfs: mkdir %s: record of the new object %d\n", path, (INT)er);
		} else {
			er = om_obj_link_add(&dir.u, &u);
			if ( er < E_OK ) DLOG(FS, (UB *)"objfs: mkdir %s: link into the box %d\n", path, (INT)er);
		}
		if ( er < E_OK ) (void)ob_del_obj(&u);
	}
	Kfree(j);
	Kfree(t);
	box_forget(&dir.u);
	om_box_unlock(&dir.u);
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

/* of_mkdir, what it changes made sure of later (design 7.3) */
LOCAL ER of_mkdir( T_MOUNT *m, CONST char *path )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = of_mkdir_do(m, path);
	knl_tsfs_lazy_end(NULL);
	return er;
}

/* Whether two walks reached the same object from the same box */
LOCAL BOOL node_same( CONST ONODE *a, CONST ONODE *b )
{
	return (BOOL)( a->node == N_OBJ && b->node == N_OBJ && ts_uuid_cmp(&a->u, &b->u) == 0
		       && a->hasparent == b->hasparent
		       && ( !a->hasparent || ts_uuid_cmp(&a->parent, &b->parent) == 0 ) );
}

/* Whether the box nd names holds nothing: EX_NOTEMPTY when it does, whatever the box lets the caller do */
LOCAL ER box_empty( CONST ONODE *nd )
{
	OLIST	*l;
	INT	n = 0;
	ER	er;

	l = box_get(&nd->u, 0, &er);
	if ( l == NULL ) {
		return er;
	}
	n = l->n;
	box_put(l);
	return ( n > 0 ) ? EX_NOTEMPTY : EX_OK;
}

/*
 * A name taken out of its box, the box locked (and the box named
 * itself, when it is one, so that nothing is made in it meanwhile) and
 * the name looked up again under the lock
 */
LOCAL ER unname( CONST char *path, BOOL isdir )
{
	ONODE	nd, now;
	CONST TS_UUID *lk[2];
	INT	nl;
	BOOL	gone;
	ER	er;

	for ( ;; ) {
		er = walk_nf(path, &nd, NULL, NULL);
		if ( er < EX_OK ) {
			return er;
		}
		if ( nd.node != N_OBJ || !nd.hasparent ) {
			return EX_BUSY;			/* a place of the root */
		}
		if ( isdir && nd.kind != K_DIR ) return EX_NOTDIR;
		if ( !isdir && nd.kind == K_DIR ) return EX_ISDIR;
		nl = 0;
		lk[nl++] = &nd.parent;
		lk[nl++] = &nd.u;		/* a box, or the object whose second names may change (objalias.c) */
		er = boxes_lock(lk, nl);
		if ( er < EX_OK ) return er;
		er = walk_nf(path, &now, NULL, NULL);
		if ( er >= EX_OK && node_same(&nd, &now) ) break;
		boxes_unlock(lk, nl);
		if ( er < EX_OK ) return er;
	}
	/* the box's right to be written, as a directory's w on Linux: the object's own is not asked */
	if ( !may(&nd.parent, OB_OP_WRITE) ) {
		boxes_unlock(lk, nl);
		return EX_ACCES;
	}
	if ( isdir ) {
		er = box_empty(&nd);
		if ( er < EX_OK ) {
			boxes_unlock(lk, nl);
			return er;
		}
	}
	if ( isdir ) {
		er = om_obj_link_del(&nd.parent, &nd.u);
		gone = (BOOL)( er >= E_OK );
	} else {
		/* the name taken: a second name, or the object's own (objalias.c) */
		UB	raw[FS_NAME_MAX];
		INT	r;

		name_raw(nd.name, raw, sizeof(raw));
		r = knl_objal_del(&nd.parent, &nd.u, knl_objal_find(&nd.parent, &nd.u, raw) ? raw : NULL,
				  (BOOL)( nd.kind == K_FILE || nd.kind == K_FIFO ));
		er = ( r < 0 ) ? (ER)r : E_OK;
		gone = (BOOL)( r == 1 );
		box_forget_ent(&nd.parent, &nd.u);
	}
	box_forget(&nd.parent);
	boxes_unlock(lk, nl);
	if ( er < E_OK ) {
		return fx(er);
	}
	if ( gone ) posix_gone(&nd.u, FALSE);
	return EX_OK;
}

/* A name taken out, what it changes made sure of later (design 7.3) */
LOCAL ER unname_lazy( CONST char *path, BOOL isdir )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = unname(path, isdir);
	knl_tsfs_lazy_end(NULL);
	return er;
}

LOCAL ER of_rmdir( T_MOUNT *m, CONST char *path )	{ (void)m; return unname_lazy(path, TRUE); }
LOCAL ER of_unlink( T_MOUNT *m, CONST char *path )	{ (void)m; return unname_lazy(path, FALSE); }

/* The last name of a path: where it starts, its length in *p_len */
LOCAL CONST UB *last_name( CONST char *path, INT *p_len )
{
	INT	end = (INT)knl_strlen(path), at;

	while ( end > 0 && path[end - 1] == '/' ) end--;
	for ( at = end; at > 0 && path[at - 1] != '/'; at-- ) ;
	*p_len = end - at;
	return (CONST UB *)path + at;
}

/*
 * from renamed to to. The box it leaves, the box it goes into and a box
 * it replaces are locked first, and both names looked up again under the
 * locks; when either has moved meanwhile, all is looked up anew.
 *
 * The steps go into one transaction of the task's own (ts_own_trx),
 * begun once the boxes are locked, so that a cut in the power leaves the
 * rename done whole or not at all; the changes of other tasks meanwhile
 * wait for it rather than go into it. They are still made in the order
 * that leaves the new name there whatever step a cut stops after, as
 * rename(2) asks, for a volume where no such transaction can be had (or
 * the objects on two volumes): the object is linked into the box it goes
 * to, then takes the name, and only then is the object that had the name
 * taken out, and the object's link out of the box it leaves. Stopped
 * between, the box shows both under the name (the second "~2") or the
 * object in both boxes: nothing is lost, and nothing named is left
 * without its object. A step that fails is undone by the steps before
 * it, as without the transaction, and what is left is made real.
 */
LOCAL ER of_rename_steps( ONODE *pa, ONODE *pb, BOOL had, CONST TS_UUID *dir, UB *name, INT len, BOOL *p_gone );


LOCAL ER of_rename_do( T_MOUNT *m, CONST char *from, CONST char *to )
{
	ONODE	a, b, now;
	TS_UUID	dir;
	UB	*name;
	CONST UB *last, *last2;
	CONST TS_UUID *lk[4];
	INT	len, len2, nl;
	BOOL	had, same, trx, gone = FALSE;
	ER	er;

	(void)m;
	for ( ;; ) {
		er = walk_nf(from, &a, NULL, NULL);
		if ( er < EX_OK ) return er;
		if ( a.node != N_OBJ || !a.hasparent ) return EX_BUSY;
		er = walk_nf(to, &b, &last, &len);
		had = (BOOL)( er >= EX_OK );
		if ( had ) {
			if ( ts_uuid_cmp(&a.u, &b.u) == 0 ) return EX_OK;
			if ( b.node != N_OBJ || !b.hasparent ) return EX_BUSY;
			if ( b.kind == K_DIR && a.kind != K_DIR ) return EX_ISDIR;
			if ( b.kind != K_DIR && a.kind == K_DIR ) return EX_NOTDIR;
			last = last_name(to, &len);
		} else if ( er != EX_NOENT || last == NULL ) {
			return er;
		} else if ( b.node != N_OBJ || b.kind != K_DIR ) {
			return EX_ACCES;
		}
		nl = 0;
		lk[nl++] = &a.parent;
		lk[nl++] = had ? &b.parent : &b.u;
		if ( had ) lk[nl++] = &b.u;	/* a box emptied, or a file whose name goes (objalias.c) */
		lk[nl++] = &a.u;		/* its name changed (om_store_rename, xf_rename take its lock) */
		er = boxes_lock(lk, nl);
		if ( er < EX_OK ) return er;
		/* what each name leads to now */
		er = walk_nf(from, &now, NULL, NULL);
		same = (BOOL)( er >= EX_OK && node_same(&a, &now) );
		if ( same ) {
			er = walk_nf(to, &now, &last2, &len2);
			same = had ? (BOOL)( er >= EX_OK && node_same(&b, &now) )
				   : (BOOL)( er == EX_NOENT && last2 != NULL && now.node == N_OBJ
					     && ts_uuid_cmp(&b.u, &now.u) == 0 );
			if ( !had ) {
				last = last2;
				len = len2;
			}
		}
		if ( same ) break;
		boxes_unlock(lk, nl);
	}
	dir = had ? b.parent : b.u;
	er = EX_OK;
	/* the right of both boxes to be written, as Linux asks of both directories: the object's own is not asked */
	if ( !may(&a.parent, OB_OP_WRITE) || !may(&dir, OB_OP_WRITE) ) {
		boxes_unlock(lk, nl);
		return EX_ACCES;
	}
	if ( len <= 0 ) {
		er = EX_INVAL;
	} else if ( len >= FS_NAME_MAX ) {
		er = EX_NAMETOOLONG;
	} else if ( had && b.kind == K_DIR ) {
		er = box_empty(&b);		/* a box is replaced only when it is empty */
	}
	name = ( er >= EX_OK ) ? (UB *)Kmalloc((SZ)len + 1 + FS_NAME_MAX) : NULL;	/* raw has FS_NAME_MAX */
	if ( er >= EX_OK && name == NULL ) er = EX_NOMEM;
	if ( er < EX_OK ) {
		boxes_unlock(lk, nl);
		return er;
	}
	knl_memcpy(name, last, len);
	name[len] = 0;
	trx = (BOOL)( knl_obfile_trx_own(&a.u, TRUE, FALSE) >= E_OK );
	er = of_rename_steps(&a, &b, had, &dir, name, len, &gone);
	if ( trx ) {
		ER	e2 = knl_obfile_trx_own(&a.u, FALSE, TRUE);

		if ( er >= E_OK && e2 < E_OK ) er = e2;
	}
	Kfree(name);
	boxes_unlock(lk, nl);
	if ( gone ) {
		posix_gone(&b.u, FALSE);
	}
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

/* The steps of a rename, the boxes locked (of_rename_do); name has room for raw after it */
LOCAL ER of_rename_steps( ONODE *pa, ONODE *pb, BOOL had, CONST TS_UUID *dir, UB *name, INT len, BOOL *p_gone )
{
	UB	*raw = name + len + 1;
	BOOL	moved;
	ER	er = E_OK;

	if ( pa->kind != K_DIR ) {
		/* a second name renamed: the object is not, its second name moves (objalias.c) */
		UB	*araw = (UB *)Kmalloc(FS_NAME_MAX * 2), *braw = araw + FS_NAME_MAX;
		BOOL	file = (BOOL)( pa->kind == K_FILE || pa->kind == K_FIFO );

		if ( araw == NULL ) {
			return E_NOMEM;
		}
		name_raw(pa->name, araw, FS_NAME_MAX);
		if ( knl_objal_find(&pa->parent, &pa->u, araw) ) {
			INT	r = 0;

			if ( had ) {
				name_raw(pb->name, braw, FS_NAME_MAX);
				r = knl_objal_del(&pb->parent, &pb->u, knl_objal_find(&pb->parent, &pb->u, braw) ? braw : NULL,
						  (BOOL)( pb->kind == K_FILE || pb->kind == K_FIFO ));
				er = ( r < 0 ) ? (ER)r : E_OK;
				*p_gone = (BOOL)( r == 1 );
				box_forget(&pb->parent);
			}
			if ( er >= E_OK ) {
				name_raw(name, raw, len + 1);
				er = knl_objal_add(dir, &pa->u, raw);
			}
			if ( er >= E_OK ) {
				r = knl_objal_del(&pa->parent, &pa->u, araw, file);
				er = ( r < 0 ) ? (ER)r : E_OK;
			}
			box_forget(dir);
			box_forget(&pa->parent);
			Kfree(araw);
			return er;
		}
		Kfree(araw);
	}

	moved = (BOOL)( ts_uuid_cmp(dir, &pa->parent) != 0 );
	er = E_OK;
	if ( moved ) {
		er = om_obj_link_add(dir, &pa->u);
		if ( er >= E_OK ) er = knl_objal_own(dir, &pa->u);
		box_forget(dir);
	}
	if ( er >= E_OK && !s_same(name, pa->name) ) {
		/* the object takes the name whole: a long one is never cut */
		name_raw(name, raw, len + 1);
		/* the name is in the object: changed with the system's right, the boxes' asked before (of_rename_do) */
		er = ( pa->kind == K_FILE || pa->kind == K_FIFO ) ? xf_rename_sys(&pa->u, raw) : om_store_rename_sys(&pa->u, raw);
		box_forget_ent(dir, &pa->u);
		box_forget_ent(&pa->parent, &pa->u);
		if ( er < E_OK && moved ) {
			(void)om_obj_link_del(dir, &pa->u);	/* as it was: in the box it was in alone */
		}
	}
	if ( er >= E_OK && had ) {
		if ( pb->kind == K_DIR ) {
			er = om_obj_link_del(&pb->parent, &pb->u);
			*p_gone = (BOOL)( er >= E_OK );
		} else {
			/* the name replaced, in raw: the new name is in the object now */
			INT	r;

			name_raw(pb->name, raw, FS_NAME_MAX);
			r = knl_objal_del(&pb->parent, &pb->u, knl_objal_find(&pb->parent, &pb->u, raw) ? raw : NULL,
					  (BOOL)( pb->kind == K_FILE || pb->kind == K_FIFO ));
			er = ( r < 0 ) ? (ER)r : E_OK;
			*p_gone = (BOOL)( r == 1 );
		}
		box_forget(&pb->parent);
	}
	if ( er >= E_OK && moved ) {
		if ( pa->kind == K_DIR ) {
			er = om_obj_link_del(&pa->parent, &pa->u);
		} else {
			INT	r = knl_objal_del(&pa->parent, &pa->u, NULL, (BOOL)( pa->kind == K_FILE || pa->kind == K_FIFO ));

			er = ( r < 0 ) ? (ER)r : E_OK;
		}
		box_forget(&pa->parent);
	}
	return er;
}

/* of_rename, what it changes made sure of later (design 7.3) */
LOCAL ER of_rename( T_MOUNT *m, CONST char *from, CONST char *to )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = of_rename_do(m, from, to);
	knl_tsfs_lazy_end(NULL);
	return er;
}

LOCAL ER of_link_do( T_MOUNT *m, CONST char *from, CONST char *to )
{
	ONODE	a, dir;
	UB	*name;
	BOOL	same;
	ER	er;

	(void)m;
	er = walk_nf(from, &a, NULL, NULL);
	if ( er < EX_OK ) return er;
	if ( a.node != N_OBJ ) return EX_PERM;
	er = new_name(to, &dir, &name);
	if ( er < EX_OK ) return er;
	/*
	 * the same name as the object's own: the name a reached it by, when
	 * that is not a second name (shown in place of its own, objalias.c)
	 */
	same = s_same(name, a.name);
	if ( same && a.hasparent ) {
		UB	raw[FS_NAME_MAX];

		name_raw(a.name, raw, sizeof(raw));
		if ( knl_objal_find(&a.parent, &a.u, raw) ) same = FALSE;
	}
	if ( same ) {
		er = om_obj_link_add(&dir.u, &a.u);
		if ( er >= E_OK ) er = knl_objal_own(&dir.u, &a.u);	/* shown by its own name there again */
	} else if ( a.kind == K_DIR ) {
		Kfree(name);
		om_box_unlock(&dir.u);
		return EX_PERM;			/* a box has one name, as a directory does */
	} else {
		/* a second name: the object stays one, the name kept with it (objalias.c) */
		INT	len = (INT)knl_strlen((CONST char *)name);
		UB	*raw = (UB *)Kmalloc((SZ)len + 1);

		if ( raw == NULL ) {
			er = E_NOMEM;
		} else {
			name_raw(name, raw, len + 1);
			er = knl_objal_add(&dir.u, &a.u, raw);
			Kfree(raw);
		}
		if ( a.hasparent ) box_forget_ent(&a.parent, &a.u);
	}
	Kfree(name);
	box_forget(&dir.u);
	om_box_unlock(&dir.u);
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

/* of_link, what it changes made sure of later (design 7.3) */
LOCAL ER of_link( T_MOUNT *m, CONST char *from, CONST char *to )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = of_link_do(m, from, to);
	knl_tsfs_lazy_end(NULL);
	return er;
}

/* A link object made at path that leads to target (xf_symlink) */
LOCAL ER of_symlink_do( T_MOUNT *m, CONST char *target, CONST char *path )
{
	ONODE	dir;
	UB	*name;
	TS_UUID	u;
	ER	er;

	(void)m;
	er = new_name(path, &dir, &name);
	if ( er < EX_OK ) {
		return er;
	}
	if ( !may(&dir.u, OB_OP_WRITE) ) {
		Kfree(name);
		om_box_unlock(&dir.u);
		return EX_ACCES;
	}
	er = xf_symlink(name, (CONST UB *)target, &dir.u, &u);
	Kfree(name);
	box_forget(&dir.u);
	om_box_unlock(&dir.u);
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

/* of_symlink, what it changes made sure of later (design 7.3) */
LOCAL ER of_symlink( T_MOUNT *m, CONST char *target, CONST char *path )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = of_symlink_do(m, target, path);
	knl_tsfs_lazy_end(NULL);
	return er;
}

/* A FIFO (mkfifo): an object of the file's form marked as one, made in the box as a file is */
LOCAL ER of_mkfifo( T_MOUNT *m, CONST char *path, UINT mode )
{
	ONODE	dir;
	UB	*name;
	TS_UUID	u;
	ER	er;

	(void)m;
	er = new_name(path, &dir, &name);
	if ( er < EX_OK ) {
		return er;
	}
	if ( !may(&dir.u, OB_OP_WRITE) ) {
		Kfree(name);
		om_box_unlock(&dir.u);
		return EX_ACCES;
	}
	er = xf_mkfifo(name, &dir.u, &u);
	if ( er >= E_OK ) er = mode_put(&u, K_FIFO, mode);
	Kfree(name);
	box_forget(&dir.u);
	om_box_unlock(&dir.u);
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

LOCAL INT of_readlink( T_MOUNT *m, CONST char *path, char *buf, INT max )
{
	ONODE	nd;
	UB	*t;
	INT	n;
	ER	er;

	(void)m;
	er = walk_nf(path, &nd, NULL, NULL);
	if ( er < EX_OK ) return er;
	if ( nd.kind != K_LINK ) return EX_INVAL;
	if ( !may(&nd.u, OB_OP_READ) ) return EX_ACCES;
	t = link_target(&nd.u);
	if ( t == NULL ) return EX_IO;
	n = s_len(t);
	if ( n > max ) n = max;			/* cut, not ended with 0, as readlink(2) */
	knl_memcpy(buf, t, n);
	Kfree(t);
	return n;
}

/*
 * The permission bits of an object (chmod, and a file made by open with
 * its mode): into its protection, and a file's x bits into its metadata
 * as well, as the exec of it reads them -- "tessronos.exec" written when
 * one is set, taken out when none is (design 7.2). A program object's
 * own stays as it is. Both under the object's lock (om_obj_lock), the
 * protection read and written back and the mark set as the metadata has
 * it then (xf_exec writes nothing, and opens no key that keeps writers
 * out, when it is so already), so that two chmods at once leave the
 * mode and the mark of the same one, and a closing (xf_refresh) waits
 * for it.
 */
LOCAL ER mode_put( CONST TS_UUID *u, UB kind, UINT mode )
{
	T_OBPRT	*prt;
	ER	er;

	er = om_obj_lock(u);
	if ( er < E_OK ) return er;
	prt = knl_ob_prt_get(u);
	if ( prt == NULL ) {
		om_obj_unlock(u);
		return E_NOMEM;
	}
	prt->mode = ( prt->mode & ~0777U ) | ( mode & 0777 );
	er = ob_set_prt(u, prt);
	Kfree(prt);
	if ( er >= E_OK && kind == K_FILE ) {
		er = xf_exec(u, ( mode & 0111 ) != 0);
	}
	om_obj_unlock(u);
	return er;
}

LOCAL ER of_chmod_do( T_MOUNT *m, CONST char *path, UINT mode )
{
	ONODE	nd;
	ER	er;

	(void)m;
	er = walk(path, &nd, NULL, NULL);
	if ( er < EX_OK ) return er;
	if ( nd.node != N_OBJ ) return EX_PERM;
	er = mode_put(&nd.u, nd.kind, mode);
	if ( nd.kind == K_FILE && nd.hasparent ) box_forget_ent(&nd.parent, &nd.u);
	return ( er < E_OK ) ? fx(er) : EX_OK;
}

/* of_chmod, what it changes made sure of later (design 7.3) */
LOCAL ER of_chmod( T_MOUNT *m, CONST char *path, UINT mode )
{
	ER	er;

	knl_tsfs_lazy_begin();
	er = of_chmod_do(m, path, mode);
	knl_tsfs_lazy_end(NULL);
	return er;
}

/* The time of the last write, to the second (fs_utime): the owner's to set, as utime(2) with a time */
LOCAL ER of_utime( T_MOUNT *m, CONST char *path, UD mtime )
{
	T_FSTIME	t[2];

	t[0].sec = 0;
	t[0].nsec = FS_UTIME_OMIT;
	t[0].resv = 0;
	t[1].sec = (D)mtime;
	t[1].nsec = 0;
	t[1].resv = 0;
	return of_utimens(m, path, t, 0);
}

LOCAL ER of_statvfs( T_MOUNT *m, T_FSSTAT *st )
{
	T_OBVOL	v;
	ER	er;

	(void)m;
	er = ob_ref_vol(NULL, &v);
	if ( er < E_OK ) {
		return fx(er);
	}
	st->blocks = v.blocks;
	st->bfree = v.bfree;
	st->bsize = v.bsize;
	return EX_OK;
}

LOCAL ER of_ioctl( T_FILE *f, UINT cmd, void *arg )
{
	if ( IS_TTY(f) ) return DEVF(f)->ioctl(f, cmd, arg);
	return EX_NOTTY;
}

LOCAL UINT of_poll( T_FILE *f, UINT events )
{
	if ( IS_TTY(f) ) return DEVF(f)->poll(f, events);
	return events & ( FS_POLL_IN | FS_POLL_OUT );
}

/* A terminal opened through its object waits as /dev's does; an object never waits */
LOCAL void of_pollwait( T_FILE *f, UINT events, struct fs_waiter *w )
{
	if ( IS_TTY(f) && DEVF(f)->pollwait != NULL ) DEVF(f)->pollwait(f, events, w);
}

/* fs_sync, and with it sync and syncfs of the POSIX layer: every native volume's log on the medium */
LOCAL ER of_sync( T_MOUNT *m )
{
	(void)m;
	return ( ts_syn_all() >= E_OK ) ? EX_OK : EX_IO;
}

/*
 * fsync and fdatasync of one file: what was written through the object
 * kept open, on the medium (ts_syn_obj). A write made without it opened
 * and closed the object, and the closing waited (design 7.3), so there
 * is nothing left to wait for then.
 */
LOCAL ER of_fsync( T_FILE *f )
{
	OFILE	*of = (OFILE *)f->obj;
	ER	er;

	if ( IS_BLK(f) ) {
		return knl_fimp_blkdev.fsync(f);	/* the device's cache onto the medium */
	}
	if ( IS_TTY(f) || of == NULL ) {
		return EX_OK;
	}
	if ( of->n.kind == K_DOC ) {
		/* a document: its copy put back now, as the close would */
		er = om_obj_lock(&of->n.u);
		if ( er < E_OK ) return fx(er);
		er = doc_commit(of);
		om_obj_unlock(&of->n.u);
		if ( er < EX_OK ) return er;
	}
	if ( of->n.kind == K_DIR ) {
		/* a box: the names made and taken out in it, on the medium (its volume's log) */
		ID	vol = knl_obfile_vol_of(&of->n.u);

		return ( vol <= 0 || ts_syn_vol(vol) >= E_OK ) ? EX_OK : EX_IO;
	}
	/* the making of the file and its cutting, then what was written through its object */
	if ( knl_tsfs_lazy_wait(&of->lz) < E_OK ) return EX_IO;
	if ( of->h.hnd < 0 ) {
		return EX_OK;
	}
	return ( knl_ob_hold_syn(&of->h) >= E_OK ) ? EX_OK : EX_IO;
}

/*
 * The path that names an open file now: the objects it was reached
 * through, each looked for again in the box before it and named by the
 * name that box shows for it now. A box or the file renamed since is
 * named by its new name; one whose link is gone from the box before it
 * (moved to another box, or taken out) EX_NOENT, as is a "/" that is
 * another object now.
 */
LOCAL ER of_name_of( T_FILE *f, char *path, INT max )
{
	OFILE	*of = (OFILE *)f->obj;
	ONODE	root;
	OLIST	*l;
	INT	i, j, k, n = 0;
	ER	er;

	if ( IS_TTY(f) ) {
		/* the device file it was opened by */
		return IS_BLK(f) ? knl_blkfile_name_of(f, path, max) : knl_ttydev_name_of(f, path, max);
	}
	if ( of == NULL || of->ch.n <= 0 ) {
		return EX_NOTSUP;
	}
	if ( max < 2 ) return EX_NAMETOOLONG;
	er = node_root(&root);
	if ( er < EX_OK ) return er;
	if ( ts_uuid_cmp(&root.u, &of->ch.u[0]) != 0 ) return EX_NOENT;
	path[n++] = '/';
	for ( i = 1; i < of->ch.n; i++ ) {
		l = box_search(&of->ch.u[i - 1], &er);	/* each name looked up again, as the walk did */
		if ( l == NULL ) return er;
		for ( j = 0; j < l->n && ts_uuid_cmp(&l->e[j].u, &of->ch.u[i]) != 0; j++ ) ;
		if ( j == l->n ) {
			box_put(l);
			return EX_NOENT;
		}
		k = s_len(l->e[j].name);
		if ( n + ( i > 1 ? 1 : 0 ) + k >= max ) {
			box_put(l);
			return EX_NAMETOOLONG;
		}
		if ( i > 1 ) path[n++] = '/';
		knl_memcpy(path + n, l->e[j].name, k);
		n += k;
		box_put(l);
	}
	path[n] = '\0';
	return EX_OK;
}

/* ---------------------------------------------------------------- extended attributes */

/*
 * The extended attributes (design 7.2): those of the "user." namespace
 * alone, kept in the object's metadata as "tessronos": { "xattr": { name:
 * the value in base64, ... } }, so that a copy, a backup and the move to
 * another volume carry them with the rest of the metadata. The member
 * goes when its last name does. They are read and written through a key
 * of the attributes alone (OB_OP_ATRRD, OB_OP_ATRWR), so the object's
 * rights decide who may, and a change is read, made and written back
 * under the object's lock (om_obj_lock), as chmod's is. Another
 * namespace has no place here: setting a name of it is EX_NOTSUP, reading
 * or taking one out EX_NODATA, as Linux's file systems without it answer.
 */
#define XA_NS		"user."
#define XA_NS_LEN	5

LOCAL CONST char xa_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

LOCAL INT b64_len( INT n )
{
	return ( ( n + 2 ) / 3 ) * 4;
}

/* n bytes at s in base64 into out (b64_len(n) bytes): how many written */
LOCAL INT b64_put( CONST UB *s, INT n, UB *out )
{
	INT	i, o = 0;
	UW	v;

	for ( i = 0; i + 2 < n; i += 3 ) {
		v = ( (UW)s[i] << 16 ) | ( (UW)s[i + 1] << 8 ) | (UW)s[i + 2];
		out[o++] = (UB)xa_b64[( v >> 18 ) & 63];
		out[o++] = (UB)xa_b64[( v >> 12 ) & 63];
		out[o++] = (UB)xa_b64[( v >> 6 ) & 63];
		out[o++] = (UB)xa_b64[v & 63];
	}
	if ( n - i == 1 ) {
		v = (UW)s[i] << 16;
		out[o++] = (UB)xa_b64[( v >> 18 ) & 63];
		out[o++] = (UB)xa_b64[( v >> 12 ) & 63];
		out[o++] = '=';
		out[o++] = '=';
	} else if ( n - i == 2 ) {
		v = ( (UW)s[i] << 16 ) | ( (UW)s[i + 1] << 8 );
		out[o++] = (UB)xa_b64[( v >> 18 ) & 63];
		out[o++] = (UB)xa_b64[( v >> 12 ) & 63];
		out[o++] = (UB)xa_b64[( v >> 6 ) & 63];
		out[o++] = '=';
	}
	return o;
}

LOCAL INT b64_val( UB c )
{
	if ( c >= 'A' && c <= 'Z' ) return c - 'A';
	if ( c >= 'a' && c <= 'z' ) return c - 'a' + 26;
	if ( c >= '0' && c <= '9' ) return c - '0' + 52;
	if ( c == '+' ) return 62;
	if ( c == '/' ) return 63;
	return -1;
}

/* The bytes len bytes of base64 at s stand for, into out (NULL: only counted): how many, or -1 when it is not base64 */
LOCAL INT b64_get( CONST UB *s, INT len, UB *out )
{
	INT	i, k, d, pad, o = 0;
	UW	v;

	if ( len < 0 || len % 4 != 0 ) return -1;
	for ( i = 0; i < len; i += 4 ) {
		pad = 0;
		v = 0;
		for ( k = 0; k < 4; k++ ) {
			if ( s[i + k] == '=' && i + 4 == len && k >= 2 ) {
				pad++;
				d = 0;
			} else {
				d = ( pad > 0 ) ? -1 : b64_val(s[i + k]);
				if ( d < 0 ) return -1;
			}
			v = ( v << 6 ) | (UW)d;
		}
		if ( out != NULL ) {
			out[o] = (UB)( v >> 16 );
			if ( pad < 2 ) out[o + 1] = (UB)( v >> 8 );
			if ( pad < 1 ) out[o + 2] = (UB)v;
		}
		o += 3 - pad;
	}
	return o;
}

/* Whether name is of the namespace kept here, has something after its prefix, and is UTF-8 throughout */
LOCAL ER xa_name_ok( CONST char *name )
{
	CONST UB	*s = (CONST UB *)name;
	INT		i, k;
	UB		c;

	for ( i = 0; i < XA_NS_LEN; i++ ) {
		if ( s[i] != (UB)XA_NS[i] ) return EX_NOTSUP;
	}
	if ( s[i] == 0 ) return EX_INVAL;
	while ( s[i] != 0 ) {
		c = s[i++];
		k = ( c < 0x80 ) ? 0
		  : ( c >= 0xC2 && c <= 0xDF ) ? 1
		  : ( ( c & 0xF0 ) == 0xE0 ) ? 2
		  : ( c >= 0xF0 && c <= 0xF4 ) ? 3 : -1;
		if ( k < 0 ) return EX_INVAL;
		for ( ; k > 0; k--, i++ ) {
			if ( ( s[i] & 0xC0 ) != 0x80 ) return EX_INVAL;
		}
	}
	return EX_OK;
}

/*
 * The members of the object of names at *p one at a time: *p starts at
 * its '{' and is moved on. The name unescaped into key (kmax bytes; ""
 * when it is longer, which no name kept is), where the member starts in
 * *p_ks, and its value; FALSE after the last.
 */
LOCAL BOOL xa_next( CONST UB *j, INT len, INT *p, UB *key, INT kmax, INT *p_ks, T_JSON *val )
{
	T_JSON	k;
	INT	i = *p;

	if ( i < 0 || i >= len || ( j[i] != '{' && j[i] != ',' ) ) return FALSE;
	i = knl_oj_ws(j, len, i + 1);
	if ( i >= len || j[i] != '"' || js_span(j, len, i, &k) < E_OK ) return FALSE;
	*p_ks = i;
	if ( js_str(&k, key, kmax) < 0 ) key[0] = 0;
	i = knl_oj_ws(j, len, (INT)( k.s - j ) + k.len);
	if ( i >= len || j[i] != ':' || js_span(j, len, i + 1, val) < E_OK ) return FALSE;
	*p = knl_oj_ws(j, len, (INT)( val->s - j ) + val->len);
	return TRUE;
}

/* Where the object of names is in the metadata j, -1 none */
LOCAL INT xa_at( CONST UB *j, INT len )
{
	INT	x = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "xattr") : -1;

	return ( x >= 0 && j[x] == '{' ) ? x : -1;
}

/* FS_XA_GET, FS_XA_LIST of the object u */
LOCAL INT xa_get( CONST TS_UUID *u, INT op, CONST char *name, UB *buf, INT size )
{
	UB	key[FS_XA_NAME_MAX + 1];
	UB	*j = NULL;
	T_JSON	v;
	INT	len, p, ks, n, total = 0, r;
	ID	kid;

	kid = ob_opn_obj(u, OB_OP_ATRRD);
	if ( kid < E_OK ) return fk(kid);
	len = knl_ob_atr_all(kid, 0, &j, NULL);
	ob_cls_obj(kid);
	if ( len < 0 ) return fx(len);
	r = ( op == FS_XA_LIST ) ? 0 : EX_NODATA;
	p = xa_at(j, len);
	while ( p >= 0 && xa_next(j, len, &p, key, (INT)sizeof(key), &ks, &v) ) {
		if ( op == FS_XA_LIST ) {
			n = s_len(key) + 1;
			if ( n == 1 ) continue;
			if ( size > 0 ) {
				if ( total + n > size ) {
					r = EX_RANGE;
					break;
				}
				knl_memcpy(buf + total, key, n);
			}
			total += n;
			r = total;
			continue;
		}
		if ( !s_same(key, (CONST UB *)name) ) continue;
		n = ( js_type(&v) == JS_STRING ) ? b64_get(v.s + 1, v.len - 2, NULL) : -1;
		if ( n < 0 ) {
			r = EX_IO;			/* not as this layer writes it */
		} else if ( size == 0 ) {
			r = n;
		} else if ( n > size ) {
			r = EX_RANGE;
		} else {
			r = b64_get(v.s + 1, v.len - 2, buf);
		}
		break;
	}
	if ( j != NULL ) Kfree(j);
	return r;
}

/* FS_XA_SET, FS_XA_REMOVE of the object u */
LOCAL INT xa_put( CONST TS_UUID *u, INT op, CONST char *name, CONST UB *buf, INT size, UINT xflags )
{
	UB	key[FS_XA_NAME_MAX + 1];
	UB	*j = NULL, *obj = NULL, *nw = NULL;
	T_JSON	v;
	INT	len, x, p, ks, ve, at, cap, ocap, t, n;
	BOOL	had = FALSE, none = TRUE;
	ID	kid;
	ER	er;

	er = om_obj_lock(u);
	if ( er < E_OK ) return fx(er);
	kid = ob_opn_obj(u, OB_OP_ATRRD | OB_OP_ATRWR);
	if ( kid < E_OK ) {
		om_obj_unlock(u);
		return fk(kid);
	}
	len = knl_ob_atr_all(kid, 0, &j, NULL);
	if ( len < 0 ) {
		er = fx(len);
		goto out;
	}

	/* the object of names made again: the others as they were, then this one */
	x = xa_at(j, len);
	ocap = ( ( x >= 0 ) ? knl_oj_skip(j, len, x) - x : 2 ) + 6 * FS_XA_NAME_MAX + b64_len(size) + 16;
	obj = (UB *)Kmalloc((SZ)ocap);
	if ( obj == NULL ) {
		er = EX_NOMEM;
		goto out;
	}
	at = 0;
	obj[at++] = '{';
	p = x;
	while ( p >= 0 && xa_next(j, len, &p, key, (INT)sizeof(key), &ks, &v) ) {
		if ( s_same(key, (CONST UB *)name) ) {
			had = TRUE;
			continue;
		}
		ve = (INT)( v.s - j ) + v.len;
		if ( !none ) obj[at++] = ',';
		knl_memcpy(obj + at, j + ks, ve - ks);
		at += ve - ks;
		none = FALSE;
	}
	if ( ( op == FS_XA_REMOVE || ( xflags & FS_XA_REPLACE ) != 0 ) && !had ) {
		er = EX_NODATA;
		goto out;
	}
	if ( op == FS_XA_SET && ( xflags & FS_XA_CREATE ) != 0 && had ) {
		er = EX_EXIST;
		goto out;
	}
	if ( op == FS_XA_SET ) {
		if ( !none ) obj[at++] = ',';
		at = knl_oj_put_str(obj, at, ocap, (CONST UB *)name);
		at = knl_oj_put(obj, at, ocap, ":\"");
		if ( at >= 0 ) at += b64_put(buf, size, obj + at);
		if ( at >= 0 ) at = knl_oj_put(obj, at, ocap, "\"");
		none = FALSE;
	}
	if ( at >= 0 ) at = knl_oj_put(obj, at, ocap, "}");
	if ( at < 0 ) {
		er = EX_IO;
		goto out;
	}

	/* the metadata with it put in, or with the member taken out when no name is left */
	if ( (D)len + at + 64 > OB_META_LIMIT ) {
		er = EX_NOSPC;
		goto out;
	}
	cap = len + at + 64;
	nw = (UB *)Kmalloc((SZ)cap + 1);
	if ( nw == NULL ) {
		er = EX_NOMEM;
		goto out;
	}
	if ( len > 0 ) knl_memcpy(nw, j, len);
	nw[len] = 0;
	if ( none ) {
		t = knl_oj_path(nw, len, "tessronos", NULL);
		n = ( t >= 0 && nw[t] == '{' ) ? knl_oj_drop(nw, len, t, "xattr") : len;
	} else {
		n = knl_oj_set_path(nw, len, cap, "tessronos", "xattr", obj, at);
	}
	if ( n < 0 ) {
		er = EX_IO;
	} else {
		er = ob_set_atr(kid, nw, (SZ)n);
		/* E_PAR: longer than the volume keeps metadata (a volume of version 4) */
		er = ( er == E_PAR ) ? EX_NOSPC : ( er < E_OK ) ? fx(er) : EX_OK;
	}
    out:
	ob_cls_obj(kid);
	om_obj_unlock(u);
	if ( j != NULL ) Kfree(j);
	if ( obj != NULL ) Kfree(obj);
	if ( nw != NULL ) Kfree(nw);
	return er;
}

LOCAL INT xa_node( CONST ONODE *nd, INT op, CONST char *name, void *buf, INT size, UINT xflags )
{
	ER	er;

	if ( nd->node != N_OBJ ) {
		return ( op == FS_XA_LIST ) ? 0 : EX_NOTSUP;
	}
	if ( op != FS_XA_LIST ) {
		er = xa_name_ok(name);
		if ( er == EX_NOTSUP && op != FS_XA_SET ) return EX_NODATA;
		if ( er < EX_OK ) return er;
	}
	if ( op == FS_XA_GET || op == FS_XA_LIST ) {
		return xa_get(&nd->u, op, name, (UB *)buf, size);
	}
	/* as Linux has the namespace: of regular files and directories alone */
	switch ( nd->kind ) {
	  case K_DIR:
	  case K_FILE:
	  case K_PROG:
	  case K_DOC:
		return xa_put(&nd->u, op, name, (CONST UB *)buf, size, xflags);
	  default:
		return EX_PERM;
	}
}

/* Of a path; what it changes made sure of later, as chmod's (design 7.3) */
LOCAL INT of_xattr( T_MOUNT *m, CONST char *path, UINT flags, INT op, CONST char *name,
		    void *buf, INT size, UINT xflags )
{
	ONODE	nd;
	INT	r;

	(void)m;
	knl_tsfs_lazy_begin();
	r = ( ( flags & FS_AT_NOFOLLOW ) != 0 ) ? walk_nf(path, &nd, NULL, NULL) : walk(path, &nd, NULL, NULL);
	if ( r >= EX_OK ) r = xa_node(&nd, op, name, buf, size, xflags);
	knl_tsfs_lazy_end(NULL);
	return r;
}

/* Of an open file: on the medium when it answers, as fsetxattr is followed by no fsync of its own */
LOCAL INT of_fxattr( T_FILE *f, INT op, CONST char *name, void *buf, INT size, UINT xflags )
{
	OFILE	*of = (OFILE *)f->obj;

	if ( IS_TTY(f) ) {
		return ( op == FS_XA_LIST ) ? 0 : EX_NOTSUP;
	}
	return xa_node(&of->n, op, name, buf, size, xflags);
}

EXPORT CONST T_FIMP knl_fimp_obj = {
	.name     = "objfs",
	.mount    = of_mount,
	.unmount  = of_unmount,
	.open     = of_open,
	.close    = of_close,
	.read     = of_read,
	.write    = of_write,
	.preadv   = of_preadv,
	.pwritev  = of_pwritev,
	.truncate = of_truncate,
	.getdents = of_getdents,
	.mkdir    = of_mkdir,
	.rmdir    = of_rmdir,
	.unlink   = of_unlink,
	.rename   = of_rename,
	.statvfs  = of_statvfs,
	.utime    = of_utime,
	.xstat    = of_xstat,
	.fxstat   = of_fxstat,
	.link     = of_link,
	.chmod    = of_chmod,
	.ioctl    = of_ioctl,
	.poll     = of_poll,
	.pollwait = of_pollwait,
	.sync     = of_sync,
	.fsync    = of_fsync,
	.name_of  = of_name_of,
	.symlink  = of_symlink,
	.mkfifo   = of_mkfifo,
	.readlink = of_readlink,
	.lxstat   = of_lxstat,
	.search   = of_search,
	.statx    = of_statx,
	.fstatx   = of_fstatx,
	.utimens  = of_utimens,
	.futimens = of_futimens,
	.cursize  = of_cursize,
	.xattr    = of_xattr,
	.fxattr   = of_fxattr,
};

/* ---------------------------------------------------------------- for the kernel */

EXPORT ER knl_objfs_lookup( CONST char *path, TS_UUID *p_uuid )
{
	ONODE	nd;
	ER	er;

	if ( path == NULL || path[0] != '/' || ob_mtxid <= 0 ) {
		return EX_NOENT;
	}
	er = walk_k(path, &nd);
	if ( er < EX_OK ) {
		return er;
	}
	if ( nd.kind == K_DIR ) {
		return EX_ISDIR;
	}
	*p_uuid = nd.u;
	return ( nd.kind == K_PROG || ( nd.kind == K_FILE && nd.exe ) ) ? EX_OK : EX_NOEXEC;
}

EXPORT ER knl_objfs_obj_of( CONST char *path, TS_UUID *p_uuid )
{
	ONODE	nd;
	ER	er;

	if ( path == NULL || path[0] != '/' || ob_mtxid <= 0 ) {
		return EX_NOENT;
	}
	er = walk_k(path, &nd);
	if ( er < EX_OK ) {
		return er;
	}
	if ( nd.node != N_OBJ ) {
		return EX_NOENT;
	}
	*p_uuid = nd.u;
	return EX_OK;
}

/*
 * A file or program object opened by its UUID (knl_objfs_open_uuid), as
 * of_open_on opens one a path names: read only, the caller's right to
 * read it asked. It was reached through no box: it has no names to be
 * named by again (of_name_of says EX_NOTSUP).
 */
LOCAL ER of_open_uuid( T_MOUNT *m, CONST void *arg, UINT oflags, T_FILE *f )
{
	OENT	e;
	ONODE	nd;
	OFILE	*of;
	ER	er;

	(void)m;
	if ( ( oflags & O_ACCMODE ) != O_RDONLY || ( oflags & O_DIRECTORY ) != 0 ) {
		return EX_ACCES;
	}
	er = ent_of((CONST TS_UUID *)arg, &e);
	if ( er < EX_OK ) {
		ent_clear(&e);
		return er;
	}
	knl_memset(&nd, 0, sizeof(nd));
	node_obj(&nd, &e, NULL);
	ent_clear(&e);
	if ( nd.kind != K_FILE && nd.kind != K_PROG ) {
		return ( nd.kind == K_DIR ) ? EX_ISDIR : EX_ACCES;
	}
	if ( !may(&nd.u, OB_OP_READ) ) {
		return EX_ACCES;
	}
	of = (OFILE *)Kcalloc(1, sizeof(OFILE));
	if ( of == NULL ) {
		return EX_NOMEM;
	}
	of->n = nd;
	of->h.hnd = -1;
	of->ops = OB_OP_READ;
	f->mode = FS_IFREG;
	f->size = rec_size(&nd.u, nd.rec);
	of->counted = open_add(&nd.u);
	f->obj = of;
	f->ino = ino_of(&nd.u);
	f->offset = 0;
	return EX_OK;
}

EXPORT INT knl_objfs_open_uuid( CONST TS_UUID *u, UINT oflags, ID owner )
{
	if ( u == NULL || ob_mtxid <= 0 ) {
		return EX_NOENT;
	}
	return knl_fs_open_fimp(&knl_fimp_obj, of_open_uuid, u, oflags, owner);
}

LOCAL ER fd_uuid( T_FILE *f, void *arg )
{
	OFILE	*of = (OFILE *)f->obj;

	if ( f->mount == NULL || f->mount->fimp != &knl_fimp_obj || IS_TTY(f) || of == NULL ) {
		return EX_BADF;
	}
	*(TS_UUID *)arg = of->n.u;
	return EX_OK;
}

EXPORT ER knl_objfs_fd_uuid( INT fd, TS_UUID *p_uuid )
{
	return knl_fs_fd_with(fd, fd_uuid, p_uuid);
}

/*
 * The object a path of the tree names, a box as well (*p_dir TRUE), and
 * which of its records is the file's bytes (*p_rec, -1 for none): for
 * what watches it by its notices (Linux's inotify, lx_ino.c)
 */
EXPORT ER knl_objfs_uuid_of( CONST char *path, TS_UUID *p_uuid, BOOL *p_dir, INT *p_rec )
{
	ONODE	nd;
	ER	er;

	if ( path == NULL || path[0] != '/' || ob_mtxid <= 0 ) {
		return EX_NOENT;
	}
	er = walk_k(path, &nd);
	if ( er < EX_OK ) {
		return er;
	}
	*p_uuid = nd.u;
	*p_dir = (BOOL)( nd.kind == K_DIR );
	*p_rec = ( nd.kind == K_FILE || nd.kind == K_PROG ) ? nd.rec : -1;
	return EX_OK;
}

EXPORT UINT knl_fs_uid_of( CONST TS_UUID *who )
{
	return psx_id_of(who);
}

/*
 * The object of the tree the kernel keeps: dev, whose links are made to
 * be the device objects there are, again whenever a device comes or
 * goes. Done by a task of the kernel's, as the system, which owns it. The
 * device objects wake it with a bit of an event flag as one comes or goes
 * (knl_objfs_dev_kick, from obdev.c): the bit is taken as the task wakes,
 * and one set while a round runs makes the next round, so that a coming
 * or going is never missed and nothing is allocated to tell it. Until
 * dev's volume is there it looks again each DEVDIR_RETRY ms. A device a
 * program opens at once (the slave of a pseudo terminal) is linked by the
 * one that adds it (knl_objfs_dev_link), which does not wait for the task.
 * tmp is emptied by the object layer as its volume is attached, being in
 * the list of 機器の設定 (include/ts/conf.h).
 */
#define DEVDIR_RETRY	1000
#define DEVDIR_PAGE	256		/* devices asked for at a time */
#define DEVDIR_KICK	1		/* the bit of devdir_flg: a device came or went */
#define DEVDIR_WRITE	2		/* how far one write of a record moves its change serial */

LOCAL ID	devdir_tid = 0;
LOCAL ID	devdir_flg = 0;

/*
 * The devices dev was last made to link, by a round or by
 * knl_objfs_dev_link, and dev's change serial (knl_ob_chg_serial) just
 * after: kept under dev's lock, the one both change dev under. A round
 * whose list is the same while the serial has not moved has nothing to
 * change, and leaves dev's record unread: the round a device linked by
 * its adder wakes. Only a serial moved by exactly the writes made under
 * the lock is taken as known; one moved by anything else that writes dev,
 * or by an object sharing the serial's slot, makes the next round set all
 * the links again from dev's record.
 */
LOCAL TS_UUID	*devdir_have = NULL;
LOCAL INT	devdir_nhave = 0;
LOCAL INT	devdir_room = 0;
LOCAL UW	devdir_ser = 0;
LOCAL BOOL	devdir_known = FALSE;

/* Every device there is, a page at a time from the last one given, and shm: FALSE with no memory */
LOCAL BOOL devdir_list( TS_UUID **p_want, INT *p_n, INT *p_room )
{
	TS_UUID	*want = NULL, *nw_, shm;
	T_OBREF	r;
	INT	nw = 0, got, room = 0;

	for ( ;; ) {
		nw_ = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( room + DEVDIR_PAGE ));
		if ( nw_ == NULL ) {
			if ( want != NULL ) Kfree(want);
			return FALSE;
		}
		if ( want != NULL ) {
			knl_memcpy(nw_, want, (INT)( sizeof(TS_UUID) * (SZ)nw ));
			Kfree(want);
		}
		want = nw_;
		room += DEVDIR_PAGE;
		got = 0;
		if ( ob_lst_obj(OB_T_DEVICE, 0, ( nw > 0 ) ? &want[nw - 1] : NULL, want + nw, DEVDIR_PAGE, &got) < E_OK ) {
			break;
		}
		nw += got;
		if ( got < DEVDIR_PAGE ) break;
	}

	/* shm (/dev/shm), linked from dev beside the devices */
	if ( uuid_of(SYSDEF_DEVSHM, &shm) && ob_ref_obj(&shm, &r) >= E_OK ) {
		if ( nw == room ) {
			nw_ = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( room + 1 ));
			if ( nw_ == NULL ) {
				Kfree(want);
				return FALSE;
			}
			knl_memcpy(nw_, want, (INT)( sizeof(TS_UUID) * (SZ)nw ));
			Kfree(want);
			want = nw_;
			room++;
		}
		want[nw++] = shm;
	}
	*p_want = want;
	*p_n = nw;
	*p_room = room;
	return TRUE;
}

LOCAL INT devdir_find( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < devdir_nhave && ts_uuid_cmp(&devdir_have[i], u) != 0; i++ ) ;
	return ( i < devdir_nhave ) ? i : -1;
}

/* The list is what dev was last made to link: each lists a device once */
LOCAL BOOL devdir_same( CONST TS_UUID *want, INT nw )
{
	INT	i;

	if ( nw != devdir_nhave ) {
		return FALSE;
	}
	for ( i = 0; i < nw; i++ ) {
		if ( devdir_find(&want[i]) < 0 ) return FALSE;
	}
	return TRUE;
}

/*
 * dev's links made the devices there are. The devices are listed under
 * dev's lock (om_box_lock), the one knl_objfs_dev_link changes dev under,
 * so that a list made before a device came is never set after the link
 * to it was added. The list comes from the device objects' table in
 * memory and is made in a moment; what takes long is reading, changing
 * and writing dev's record 0, which a round does only when the list is
 * not what dev was last made to link or dev was written otherwise.
 * Listing first outside the lock would not shorten the hold: the record
 * has to be read under it all the same.
 */
LOCAL void devdir_sync( CONST TS_UUID *dev )
{
	TS_UUID	*want = NULL;
	INT	nw = 0, room = 0;
	UW	s0, s1;
	BOOL	wrote;
	ER	er;

	if ( om_box_lock(dev) < E_OK ) {
		return;
	}
	if ( devdir_list(&want, &nw, &room) ) {
		s0 = knl_ob_chg_serial(dev);
		if ( !devdir_known || s0 != devdir_ser || !devdir_same(want, nw) ) {
			/* known and in step but for the list: dev's record has to be written */
			wrote = ( devdir_known && s0 == devdir_ser );
			er = om_obj_links_set(dev, want, nw);
			s1 = knl_ob_chg_serial(dev);
			devdir_known = ( er >= E_OK && s1 == s0 + ( wrote ? DEVDIR_WRITE : 0 ) );
			if ( devdir_known ) {
				if ( devdir_have != NULL ) Kfree(devdir_have);
				devdir_have = want;
				devdir_nhave = nw;
				devdir_room = room;
				devdir_ser = s1;
				want = NULL;
			}
			box_forget(dev);
		}
	}
	om_box_unlock(dev);
	if ( want != NULL ) Kfree(want);
}

LOCAL void devdir_task( INT stacd, void *exinf )
{
	TS_UUID	dev;
	T_OBREF	r;
	UINT	ptn;
	BOOL	there;

	(void)stacd;
	(void)exinf;
	if ( !uuid_of(SYSDEF_DEV, &dev) ) {
		tk_ext_tsk();
	}
	for ( ;; ) {
		there = (BOOL)( ob_ref_obj(&dev, &r) >= E_OK );
		if ( there ) {
			devdir_sync(&dev);
		}
		/* the bit taken as it wakes: one set meanwhile is the next round */
		(void)tk_wai_flg(devdir_flg, DEVDIR_KICK, TWF_ORW | TWF_BITCLR, &ptn,
				 there ? TMO_FEVR : DEVDIR_RETRY);
	}
}

/* A device came or went (obdev.c): the task makes dev again. Never waits, allocates nothing. */
EXPORT void knl_objfs_dev_kick( void )
{
	if ( devdir_flg > 0 ) {
		(void)tk_set_flg(devdir_flg, DEVDIR_KICK);
	}
}

/* What dev was last made to link, changed as u was linked (in) or taken out: FALSE with no room */
LOCAL BOOL devdir_have_put( CONST TS_UUID *u, BOOL in )
{
	TS_UUID	*nh;
	INT	i = devdir_find(u);

	if ( !in ) {
		if ( i >= 0 ) devdir_have[i] = devdir_have[--devdir_nhave];
		return TRUE;
	}
	if ( i >= 0 ) {
		return TRUE;
	}
	if ( devdir_nhave == devdir_room ) {
		nh = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( devdir_room + DEVDIR_PAGE ));
		if ( nh == NULL ) {
			return FALSE;
		}
		if ( devdir_have != NULL ) {
			knl_memcpy(nh, devdir_have, (INT)( sizeof(TS_UUID) * (SZ)devdir_nhave ));
			Kfree(devdir_have);
		}
		devdir_have = nh;
		devdir_room += DEVDIR_PAGE;
	}
	devdir_have[devdir_nhave++] = *u;
	return TRUE;
}

/*
 * The device object u linked in dev (in) or its link taken out, at once
 * and by the caller itself, as the kernel with the system's rights
 * (om_obj_link_sys): the slave of a pseudo terminal is in dev when the
 * opening of the master returns, as Linux's devpts makes the node as the
 * master is opened, and leaves it as the terminal goes. devdir_task's
 * rounds come to the same links, so that whichever is last changes
 * nothing; what dev was last made to link is changed with it, so that
 * the round its coming or going wakes finds nothing to do.
 */
EXPORT ER knl_objfs_dev_link( CONST TS_UUID *u, BOOL in )
{
	TS_UUID	dev;
	UW	s0, s1;
	BOOL	step;
	ER	er;

	if ( u == NULL ) {
		return E_PAR;
	}
	if ( !uuid_of(SYSDEF_DEV, &dev) ) {
		return E_NOEXS;
	}
	er = om_box_lock(&dev);
	if ( er < E_OK ) {
		return er;
	}
	s0 = knl_ob_chg_serial(&dev);
	step = ( devdir_known && s0 == devdir_ser );
	er = om_obj_link_sys(&dev, u, in);
	s1 = knl_ob_chg_serial(&dev);
	if ( step && er >= E_OK && s1 == s0 + ( ( er > E_OK ) ? DEVDIR_WRITE : 0 ) && devdir_have_put(u, in) ) {
		devdir_ser = s1;
	} else {
		devdir_known = FALSE;
	}
	om_box_unlock(&dev);
	if ( er > E_OK ) {
		box_forget(&dev);
	}
	return ( er < E_OK ) ? er : E_OK;
}

/* "/" and the devices of the POSIX programs, once the file layer and the objects are up */
EXPORT void knl_fs_posix_mounts( void )
{
	T_CTSK	ctsk;
	ID	tid;

	(void)fs_regist(&knl_fimp_obj);
	(void)fs_attach("objfs", NULL, "/", 0);
	knl_ttydev_start();
	knl_objal_start();		/* second names of links that go taken out (objalias.c) */

	{
		T_CFLG	cflg;

		cflg.exinf = NULL;
		cflg.flgatr = TA_TFIFO | TA_WMUL;
		cflg.iflgptn = 0;
		devdir_flg = tk_cre_flg(&cflg);
	}
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)devdir_task;
	ctsk.itskpri = 20;
	ctsk.stksz   = 8 * 1024;
	tid = tk_cre_tsk(&ctsk);
	if ( tid > 0 && tk_sta_tsk(tid, 0) >= E_OK ) devdir_tid = tid;
}
