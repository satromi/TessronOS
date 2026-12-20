/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tsfs.c
 *	Real objects, stage one: TSFS-on-FAT (design 11.9).
 *
 *	The store is a directory of a mounted file system holding the same
 *	files the TADjs Desktop writes, so the card can be read by either.
 *	The files are the record of truth: how many records an object has
 *	and what type each one is, is decided by which files exist, not by
 *	a list inside the metadata. That keeps the two in step without
 *	rewriting the metadata on every change.
 *
 *	The metadata is kept verbatim. Only the two items the store itself
 *	needs, the name and the reference count, are read out of it and
 *	written back, with a scanner that looks at the keys of the outer
 *	object only.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/tsfs.h>
#include <ts/tsfsobj.h>
#include <ts/tsfsck.h>
#include <ts/tsfsjrnl.h>
#include <ts/tsfsblk.h>
#include <ts/json.h>
#include <ts/dt.h>
#include <ts/proc.h>
#include <tk/smem.h>
#include <ts/dlog.h>

#define TSFS_MAX_VOL	CNF_MAX_VOL	/* volumes at once: the disks times their partitions */
#define TSFS_MAX_OD	1024		/* objects open at once, on every volume together */
#define TSFS_PATH_MAX	256		/* the store's own paths: its root and a UUID's names */

/*
 * Each volume has a lock of its own, taken shared by what only reads a
 * native volume and whole by everything else (design 11.10). A writer
 * holds `wmtx`, a mutex with priority inheritance, from end to end: a
 * reader or a writer of a higher priority that waits for it lends the
 * holder its priority, so that the holder is not held up by the tasks
 * in between. A reader passes through `wmtx` -- none comes while a
 * writer holds it -- and counts itself in `readers` (under `mtxid`); a
 * writer that has taken `wmtx` waits on `rsem` for the readers already
 * in to go, the last of whom tells it. The lock is never handed from
 * one task to another, and each task's holding of it is counted as one
 * of the kernel's locks of the task (knl_klock_hold).
 *
 * A change to a native volume is closed into its log's queue while the
 * lock is held, and made real (written to the log on the medium) after
 * the lock is let go: the caller still returns only once its change is
 * on the medium, and the others do not wait for the device meanwhile
 * (docs/design 7.3).
 *
 * A write within what a record holds already puts its bytes into the
 * record's blocks after the lock is let go (wri_fly), and is noted in
 * `fly` meanwhile: a writer of the same object waits for it before it
 * takes the runs of its own write, a reader of bytes it covers waits
 * for it before reading, and a writer of the volume whole, who may
 * change how any object lies, waits for all of them once it holds
 * `wmtx` -- no new one begins then, as each begins under `wmtx`.
 *
 * A task may hold a transaction of its own that the changes of others do
 * not join (ts_own_trx, `trx_tid`): a writer of another task that takes
 * `wmtx` meanwhile lets it go again and waits on `flysem` until that
 * transaction ends, so that what it changes is neither made real with
 * the other's nor before its own return seen as real when it is not.
 */
#define TSFS_FLY_MAX	16		/* writes past the lock at once on a volume */

typedef struct {
	BOOL	used;
	TS_UUID	uuid;
	INT	recno;
	UD	lo, hi;			/* the bytes [lo, hi) of the record */
} TSFSFLY;

typedef struct {
	ID	mtxid;		/* guards `readers`, `wwait` and the writes past the lock */
	ID	wmtx;		/* the volume whole: held by a writer, passed through by a reader */
	ID	rsem;		/* the last reader to go tells a writer waiting for the readers */
	INT	readers;
	BOOL	wwait;		/* a writer waits on rsem */
	ID	bvol;		/* the native volume, 0 on the FAT store */
	UB	root[TSFS_PATH_MAX];	/* "/boot/TSFS" */
	INT	rootlen;
	UINT	flags;
	ID	no;		/* its number, where it sits in the table */
	TS_UUID	vuuid;		/* the FAT store's own UUID (TSFS_VOLID_FILE); the native one's is in its superblock */
	BOOL	used;
	UD	jmark;		/* the log's next number when the lock was taken whole */
	ID	gcmtx;		/* one collection for a full volume at a time (full_collect) */
	UD	gc_junk;	/* ts_obj_junk when the last such collection began */
	UD	gc_runs;	/* such collections made */
	ID	flysem;		/* the tasks waiting for writes past the lock or for trx_tid (flywait of them) are told */
	INT	flywait;
	ID	trx_tid;	/* the task whose transaction of its own is open, 0 none */
	INT	trx_depth;	/* its ts_beg_trx within, and itself */
	INT	nfly;
	TSFSFLY	fly[TSFS_FLY_MAX];
} TSFSVOL;

/*
 * The file a store on FAT keeps its own UUID in, beside its objects'
 * files: the UUID as text. Made when the store is first opened.
 */
#define TSFS_VOLID_FILE	"TSFSVOL.ID"

typedef struct {
	TSFSVOL	*vol;
	TS_UUID	uuid;
	UINT	omode;
	BOOL	used;
	UD	dseq;		/* the log is to be on the medium below this when it closes */
	ID	tid;		/* the task that opened it: told when another open is refused (DLOG) */
	BOOL	rd;		/* its records were read: the time it was read moves as the last closes */
} TSFSOBJ;

/*
 * A volume's entry is made the first time one more volume is opened
 * than there are entries, and is kept, free or in use, from then on: a
 * number given out stays a number of this table, and what is looked up
 * by it without the lock is never memory given back. tsfs_nvol is how
 * many have been made.
 */
LOCAL TSFSVOL	*tsfs_vol[TSFS_MAX_VOL];
LOCAL INT	tsfs_nvol = 0;
LOCAL TSFSOBJ	tsfs_od[TSFS_MAX_OD];
LOCAL ID	tsfs_mtxid = 0;		/* the two tables */

IMPORT void	knl_klock_hold( INT d );	/* peripheral_kernel/sysman/proc.c */

/* The readers already in gone, wmtx held */
LOCAL void readers_out( TSFSVOL *v )
{
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	while ( v->readers > 0 ) {
		v->wwait = TRUE;
		tk_unl_mtx(v->mtxid);
		tk_wai_sem(v->rsem, 1, TMO_FEVR);
		tk_loc_mtx(v->mtxid, TMO_FEVR);
	}
	v->wwait = FALSE;
	tk_unl_mtx(v->mtxid);
}

#if USE_KTEST
/*
 * A test's process kept inside a call with a volume locked whole: its
 * next vol_lock waits on the test's mutex once it holds the volume.
 */
LOCAL ID	tsfs_test_pid = 0;
LOCAL ID	tsfs_test_mtx = 0;
IMPORT ID	ts_get_pid( void );

EXPORT void knl_tsfs_test_take( ID pid, ID mtx )
{
	tsfs_test_mtx = mtx;
	tsfs_test_pid = pid;
}
#endif

/* Whether a write past the lock covers what is asked (under mtxid): any for uuid NULL, any of the object for recno < 0 */
LOCAL BOOL fly_meets( TSFSVOL *v, CONST TS_UUID *uuid, INT recno, UD lo, UD hi )
{
	INT	i;

	for ( i = 0; i < TSFS_FLY_MAX && v->nfly > 0; i++ ) {
		CONST TSFSFLY	*f = &v->fly[i];

		if ( !f->used ) continue;
		if ( uuid == NULL ) return TRUE;
		if ( ts_uuid_cmp(&f->uuid, uuid) != 0 ) continue;
		if ( recno < 0 ) return TRUE;
		if ( f->recno == recno && lo < f->hi && f->lo < hi ) return TRUE;
	}
	return FALSE;
}

/* Until no write past the lock covers what is asked (fly_meets) */
LOCAL void fly_wait( TSFSVOL *v, CONST TS_UUID *uuid, INT recno, UD lo, UD hi )
{
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	while ( fly_meets(v, uuid, recno, lo, hi) ) {
		v->flywait++;
		tk_unl_mtx(v->mtxid);
		tk_wai_sem(v->flysem, 1, TMO_FEVR);
		tk_loc_mtx(v->mtxid, TMO_FEVR);
	}
	tk_unl_mtx(v->mtxid);
}

/* A write past the lock noted: its slot, -1 when all are taken (wmtx held) */
LOCAL INT fly_add( TSFSVOL *v, CONST TS_UUID *uuid, INT recno, UD lo, UD hi )
{
	INT	i;

	tk_loc_mtx(v->mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_FLY_MAX && v->fly[i].used; i++ ) ;
	if ( i < TSFS_FLY_MAX ) {
		v->fly[i].used = TRUE;
		v->fly[i].uuid = *uuid;
		v->fly[i].recno = recno;
		v->fly[i].lo = lo;
		v->fly[i].hi = hi;
		v->nfly++;
	} else {
		i = -1;
	}
	tk_unl_mtx(v->mtxid);
	return i;
}

/* Whoever waits for a write past the lock or a task's transaction told (under mtxid) */
LOCAL void fly_tell( TSFSVOL *v )
{
	INT	n = v->flywait;

	v->flywait = 0;
	if ( n > 0 ) tk_sig_sem(v->flysem, n);
}

/* A write past the lock ended, and whoever waits for one told */
LOCAL void fly_end( TSFSVOL *v, INT i )
{
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->fly[i].used = FALSE;
	v->nfly--;
	fly_tell(v);
	tk_unl_mtx(v->mtxid);
}

/*
 * The volume taken whole. The writes past the lock still going on are
 * waited for -- all of them, or with `uuid` only those of that object,
 * for a write of it that changes nothing else -- and so is another
 * task's transaction of its own. Both are waited for with `wmtx` let go,
 * so that readers pass meanwhile, and looked at again once it is held:
 * none begins while it is.
 */
LOCAL void vol_lock_of( TSFSVOL *v, CONST TS_UUID *uuid )
{
	ID	me = tk_get_tid();
	BOOL	wait;

	for ( ;; ) {
		if ( v->nfly > 0 ) {
			fly_wait(v, uuid, -1, 0, 0);
		}
		tk_loc_mtx(v->wmtx, TMO_FEVR);
		tk_loc_mtx(v->mtxid, TMO_FEVR);
		wait = (BOOL)( ( v->trx_tid != 0 && v->trx_tid != me ) || fly_meets(v, uuid, -1, 0, 0) );
		if ( wait ) v->flywait++;
		tk_unl_mtx(v->mtxid);
		if ( !wait ) break;
		tk_unl_mtx(v->wmtx);
		tk_wai_sem(v->flysem, 1, TMO_FEVR);
	}
	knl_klock_hold(1);
	readers_out(v);
	if ( v->bvol > 0 ) {
		v->jmark = ts_jrnl_next(v->bvol);
	}
#if USE_KTEST
	if ( tsfs_test_pid > 0 && tsfs_test_pid == ts_get_pid() ) {
		ID	m = tsfs_test_mtx;

		tsfs_test_pid = 0;		/* once */
		if ( m > 0 && tk_loc_mtx(m, TMO_FEVR) >= E_OK ) {
			(void)tk_unl_mtx(m);
		}
	}
#endif
}

LOCAL void vol_lock( TSFSVOL *v )
{
	vol_lock_of(v, NULL);
}

LOCAL void vol_wunlock( TSFSVOL *v )
{
	knl_klock_hold(-1);
	tk_unl_mtx(v->wmtx);
}

/*
 * The whole lock let go. What the holder closed into the log meanwhile
 * goes to the medium now, outside the lock, and is waited for; the
 * error is the log's.
 */
LOCAL void gone_flush( void );

/*
 * The tasks whose changes are made sure of later (knl_tsfs_lazy_begin):
 * a few at a time, found by their task, with where each volume's log is
 * to be on the medium for what they changed. A task finds no slot when
 * all are taken, and waits for its changes as any other does.
 */
#define LZ_SLOTS	64

typedef struct {
	ID		tid;		/* 0: free */
	INT		depth;
	T_TSFSLZ	lz;
} TSFSLZT;

LOCAL TSFSLZT	tsfs_lz[LZ_SLOTS];
LOCAL INT	tsfs_lz_used = 0;	/* slots taken: none, nothing to look for */

/* (bvol, upto) put into lz; with no room, the one there longest waited for now to make it */
LOCAL void lz_put( T_TSFSLZ *lz, ID bvol, UD upto )
{
	INT	i;

	if ( bvol <= 0 || upto == 0 ) return;
	for ( i = 0; i < TSFS_LZ_VOLS; i++ ) {
		if ( lz->bvol[i] == bvol ) {
			if ( upto > lz->upto[i] ) lz->upto[i] = upto;
			return;
		}
	}
	for ( i = 0; i < TSFS_LZ_VOLS && lz->bvol[i] > 0; i++ ) ;
	if ( i == TSFS_LZ_VOLS ) {
		(void)ts_jrnl_durable(lz->bvol[0], lz->upto[0]);
		for ( i = 0; i < TSFS_LZ_VOLS - 1; i++ ) {
			lz->bvol[i] = lz->bvol[i + 1];
			lz->upto[i] = lz->upto[i + 1];
		}
	}
	lz->bvol[i] = bvol;
	lz->upto[i] = upto;
}

EXPORT void knl_tsfs_lazy_merge( T_TSFSLZ *to, CONST T_TSFSLZ *from )
{
	INT	i;

	for ( i = 0; i < TSFS_LZ_VOLS; i++ ) lz_put(to, from->bvol[i], from->upto[i]);
}

EXPORT ER knl_tsfs_lazy_wait( T_TSFSLZ *lz )
{
	INT	i;
	ER	er = E_OK, e;

	for ( i = 0; i < TSFS_LZ_VOLS; i++ ) {
		if ( lz->bvol[i] > 0 && lz->upto[i] > 0 ) {
			e = ts_jrnl_durable(lz->bvol[i], lz->upto[i]);
			if ( e < E_OK ) er = e;
		}
		lz->bvol[i] = 0;
		lz->upto[i] = 0;
	}
	return er;
}

/* The calling task's slot, under tsfs_mtxid; NULL when it has none */
LOCAL TSFSLZT *lz_slot( ID tid )
{
	INT	i;

	for ( i = 0; i < LZ_SLOTS; i++ ) {
		if ( tsfs_lz[i].tid == tid ) return &tsfs_lz[i];
	}
	return NULL;
}

EXPORT void knl_tsfs_lazy_begin( void )
{
	TSFSLZT	*z;
	ID	tid = tk_get_tid();

	if ( tsfs_mtxid <= 0 || tid <= 0 ) return;
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	z = lz_slot(tid);
	if ( z == NULL && ( z = lz_slot(0) ) != NULL ) {
		knl_memset(z, 0, sizeof(*z));
		z->tid = tid;
		__atomic_add_fetch(&tsfs_lz_used, 1, __ATOMIC_RELEASE);
	}
	if ( z != NULL ) z->depth++;
	tk_unl_mtx(tsfs_mtxid);
}

EXPORT void knl_tsfs_lazy_end( T_TSFSLZ *lz )
{
	TSFSLZT	*z;
	T_TSFSLZ got;

	knl_memset(&got, 0, sizeof(got));
	if ( tsfs_mtxid <= 0 ) return;
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	z = lz_slot(tk_get_tid());
	if ( z != NULL ) {
		got = z->lz;
		if ( --z->depth <= 0 ) {
			knl_memset(z, 0, sizeof(*z));
			__atomic_sub_fetch(&tsfs_lz_used, 1, __ATOMIC_RELEASE);
		}
	}
	tk_unl_mtx(tsfs_mtxid);
	if ( lz != NULL ) knl_tsfs_lazy_merge(lz, &got);
}

/*
 * What the caller changed on bvol, closed into its log below upto, on
 * the medium: waited for now, or noted for later when the task's
 * changes are made sure of later
 */
LOCAL ER lz_wait( ID bvol, UD upto )
{
	TSFSLZT	*z;
	ID	tid;
	BOOL	noted = FALSE;

	if ( bvol <= 0 || upto == 0 ) return E_OK;
	if ( __atomic_load_n(&tsfs_lz_used, __ATOMIC_ACQUIRE) > 0 && ( tid = tk_get_tid() ) > 0 ) {
		tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
		z = lz_slot(tid);
		if ( z != NULL && z->depth > 0 ) {
			INT	i;

			/* a third volume: noted in place of nothing, it is waited for below */
			for ( i = 0; i < TSFS_LZ_VOLS && z->lz.bvol[i] > 0 && z->lz.bvol[i] != bvol; i++ ) ;
			if ( i < TSFS_LZ_VOLS ) {
				z->lz.bvol[i] = bvol;
				if ( upto > z->lz.upto[i] ) z->lz.upto[i] = upto;
				noted = TRUE;
			}
		}
		tk_unl_mtx(tsfs_mtxid);
	}
	return noted ? E_OK : ts_jrnl_durable(bvol, upto);
}

LOCAL ER vol_unlock( TSFSVOL *v )
{
	ID	bvol = v->bvol;
	UD	upto = 0;

	if ( bvol > 0 ) {
		upto = ts_jrnl_next(bvol);
		if ( upto == v->jmark ) {
			upto = 0;			/* nothing was closed */
		}
	}
	vol_wunlock(v);
	gone_flush();

	return lz_wait(bvol, upto);
}

/* The lock let go after a change: the change's own error first, then the log's */
LOCAL ER vol_done( TSFSVOL *v, ER er )
{
	ER	e2 = vol_unlock(v);

	return ( er >= E_OK && e2 < E_OK ) ? e2 : er;
}

/*
 * The lock let go after a change of an open object's records that need
 * not be on the medium when the call returns (design 7.3): writing,
 * adding, cutting, taking out and moving records. What the holder
 * closed into the log is noted as the object's own, and goes to the
 * medium with the next batch of the log -- the checkpointer's, at most
 * CNF_TSFS_FLUSH_MS later, or anyone else's -- or when the object is
 * closed or made sure of (ts_syn_obj), which wait for it. Replacing a
 * record whole, the metadata, the icon and the resources are still
 * on the medium when the call returns (vol_done).
 */
#define WRI_PIECE	( (SZ)256 * 1024 )	/* bytes of a write between which the volume is let go */

LOCAL ER vol_lazy( TSFSOBJ *o, ER er )
{
	TSFSVOL	*v = o->vol;
	ID	bvol = v->bvol;
	UD	upto = 0;

	if ( bvol > 0 ) {
		upto = ts_jrnl_next(bvol);
		if ( upto == v->jmark ) {
			upto = 0;			/* nothing was closed */
		}
	}
	if ( upto > o->dseq ) {
		o->dseq = upto;
	}
	vol_wunlock(v);
	gone_flush();

	return er;
}

/* Shared on a native volume; the FAT store is taken whole even to read */
LOCAL void vol_rlock( TSFSVOL *v )
{
	if ( v->bvol <= 0 ) {
		vol_lock(v);
		return;
	}
	tk_loc_mtx(v->wmtx, TMO_FEVR);		/* no writer holds the volume */
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->readers++;
	tk_unl_mtx(v->mtxid);
	knl_klock_hold(1);
	tk_unl_mtx(v->wmtx);
}

LOCAL void vol_runlock( TSFSVOL *v )
{
	if ( v->bvol <= 0 ) {
		vol_unlock(v);
		return;
	}
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	if ( --v->readers == 0 && v->wwait ) {
		v->wwait = FALSE;
		tk_sig_sem(v->rsem, 1);
	}
	tk_unl_mtx(v->mtxid);
	knl_klock_hold(-1);
}

LOCAL CONST char tsfs_default_json[] =
	"{\"name\":\"\",\"refCount\":0,\"recordCount\":0}";

/* ---------------------------------------------------------------- strings */

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;
	while ( s[n] != '\0' ) n++;
	return n;
}

LOCAL INT s_put( UB *dst, INT pos, INT max, CONST char *src )
{
	while ( *src != '\0' && pos < max - 1 ) {
		dst[pos++] = (UB)*src++;
	}
	dst[pos] = '\0';
	return pos;
}

LOCAL INT s_put_num( UB *dst, INT pos, INT max, INT v )
{
	char	tmp[12];
	INT	i = 0, neg = 0;

	if ( v < 0 ) { neg = 1; v = -v; }
	do { tmp[i++] = (char)('0' + (v % 10)); v /= 10; } while ( v > 0 );
	if ( neg && pos < max - 1 ) dst[pos++] = '-';
	while ( i > 0 && pos < max - 1 ) dst[pos++] = (UB)tmp[--i];
	dst[pos] = '\0';
	return pos;
}

/*
 * Path of one file of an object: <root>/<uuid><suffix>
 */
LOCAL ER obj_path( TSFSVOL *v, CONST TS_UUID *uuid, CONST char *suffix, UB *out, INT max )
{
	char	us[TS_UUID_STRLEN + 1];
	INT	n;
	ER	er;

	er = ts_uuid_to_str(uuid, us, sizeof(us));
	if ( er < E_OK ) {
		return EX_INVAL;
	}
	n = s_put(out, 0, max, (CONST char *)v->root);
	n = s_put(out, n, max, "/");
	n = s_put(out, n, max, us);
	n = s_put(out, n, max, suffix);

	return ( n < max - 1 ) ? EX_OK : EX_NAMETOOLONG;
}

/* "_3.xtad" and the like */
LOCAL ER rec_path( TSFSVOL *v, CONST TS_UUID *uuid, INT recno, UINT rectype, UB *out, INT max )
{
	char	us[TS_UUID_STRLEN + 1];
	INT	n;
	ER	er;

	er = ts_uuid_to_str(uuid, us, sizeof(us));
	if ( er < E_OK ) {
		return EX_INVAL;
	}
	n = s_put(out, 0, max, (CONST char *)v->root);
	n = s_put(out, n, max, "/");
	n = s_put(out, n, max, us);
	n = s_put(out, n, max, "_");
	n = s_put_num(out, n, max, recno);
	n = s_put(out, n, max, ( rectype == TSFS_REC_BIN ) ? ".bin" : ".xtad");

	return ( n < max - 1 ) ? EX_OK : EX_NAMETOOLONG;
}

/* ---------------------------------------------------------------- metadata */

/*
 * Find a key of the outer object. Returns the offset of its value, or -1.
 * Only the outer object's own members are looked at, so a key of the
 * same name inside a nested object is not taken by mistake.
 */
EXPORT INT knl_json_find( CONST UB *j, INT len, CONST char *key )
{
	T_JSON	root, v;
	INT	at = 0;

	while ( at < len && j[at] != '{' ) {
		at++;
	}
	if ( js_span(j, len, at, &root) < E_OK || js_get(&root, key, &v) < E_OK ) {
		return -1;
	}
	return (INT)( v.s - j );
}

/*
 * The value of a key that holds an object: its offset and length. The
 * range starts at the opening brace, so the same lookup can be run on
 * it to reach a key one level further in.
 */
LOCAL BOOL json_sub( CONST UB *j, INT len, CONST char *key, INT *p_off, INT *p_len )
{
	INT	p = knl_json_find(j, len, key);
	T_JSON	v;

	if ( p < 0 || j[p] != '{' || js_span(j, len, p, &v) < E_OK ) {
		return FALSE;
	}
	*p_off = p;
	*p_len = v.len;
	return TRUE;
}

EXPORT INT knl_json_get_num( CONST UB *j, INT len, CONST char *key, INT dflt )
{
	INT	p = knl_json_find(j, len, key);
	INT	v = 0, neg = 0;

	if ( p < 0 || p >= len ) {
		return dflt;
	}
	if ( j[p] == '-' ) { neg = 1; p++; }
	if ( p >= len || j[p] < '0' || j[p] > '9' ) {
		return dflt;
	}
	while ( p < len && j[p] >= '0' && j[p] <= '9' ) {
		v = v * 10 + (j[p] - '0');
		p++;
	}

	return neg ? -v : v;
}

/*
 * A string member, its escapes undone, whole: in memory to Kfree, its
 * length in *p_len; NULL when there is none (or no memory). What it
 * decodes to is never longer than how it is written.
 */
LOCAL UB *json_str_dup( CONST UB *j, INT len, CONST char *key, SZ *p_len )
{
	INT	p = knl_json_find(j, len, key), n;
	T_JSON	v;
	UB	*out;

	if ( p < 0 || j[p] != '"' || js_span(j, len, p, &v) < E_OK ) {
		return NULL;
	}
	out = (UB *)Kmalloc((SZ)v.len + 1);
	if ( out == NULL ) {
		return NULL;
	}
	n = js_str(&v, out, v.len + 1);
	if ( n < 0 ) {
		Kfree(out);
		return NULL;
	}
	if ( p_len != NULL ) {
		*p_len = n;
	}
	return out;
}

/* What fits of s in buf of size bytes, cut at a whole letter, and the size the whole takes */
LOCAL ER name_put( CONST UB *s, SZ len, UB *buf, SZ size, SZ *p_asize )
{
	SZ	n;

	if ( size < 0 || ( size > 0 && buf == NULL ) ) {
		return E_PAR;
	}
	if ( s == NULL ) {
		s = (CONST UB *)"";
		len = 0;
	}
	if ( p_asize != NULL ) {
		*p_asize = len + 1;
	}
	if ( size > 0 ) {
		n = knl_utf8_fit(s, len, size - 1);
		knl_memcpy(buf, s, n);
		buf[n] = 0;
	}
	return E_OK;
}

EXPORT void knl_json_get_str( CONST UB *j, INT len, CONST char *key, UB *out, INT max )
{
	UB	*w;
	SZ	n = 0;

	if ( max <= 0 ) {
		return;
	}
	out[0] = '\0';
	w = json_str_dup(j, len, key, &n);
	if ( w != NULL ) {
		(void)name_put(w, n, out, max, NULL);	/* what fits, cut at a whole letter */
		Kfree(w);
	}
}

/*
 * Replace the value of a key with a number, or add the key when it is
 * not there. Returns the new length, or a negative error.
 */
EXPORT INT knl_json_set_num( UB *j, INT len, INT max, CONST char *key, INT value )
{
	UB	num[16];
	INT	p = knl_json_find(j, len, key);
	INT	end, nlen, klen, i, shift;

	nlen = s_put_num(num, 0, sizeof(num), value);

	if ( p < 0 ) {
		/* add it just after the opening brace */
		klen = s_len(key);
		shift = klen + 3 + nlen + ( len > 2 ? 1 : 0 );	/* "key":n, */
		if ( len + shift >= max ) return EX_NOSPC;
		for ( i = len; i > 1; i-- ) j[i + shift - 1] = j[i - 1];
		p = 1;
		j[p++] = '"';
		for ( i = 0; i < klen; i++ ) j[p++] = (UB)key[i];
		j[p++] = '"';
		j[p++] = ':';
		for ( i = 0; i < nlen; i++ ) j[p++] = num[i];
		if ( len > 2 ) j[p++] = ',';
		return len + shift;
	}

	/* the old value runs to the next comma or closing brace */
	end = p;
	if ( end < len && j[end] == '-' ) end++;
	while ( end < len && j[end] >= '0' && j[end] <= '9' ) end++;
	if ( end == p ) {
		return EX_INVAL;		/* not a number */
	}
	shift = nlen - (end - p);
	if ( len + shift >= max ) return EX_NOSPC;
	if ( shift > 0 ) {
		for ( i = len; i > end; i-- ) j[i + shift - 1] = j[i - 1];
	} else if ( shift < 0 ) {
		for ( i = end; i < len; i++ ) j[i + shift] = j[i];
	}
	for ( i = 0; i < nlen; i++ ) j[p + i] = num[i];

	return len + shift;
}

/*
 * Replace the value of a string key.
 */
EXPORT INT knl_json_set_str( UB *j, INT len, INT max, CONST char *key, CONST UB *value )
{
	INT	p = knl_json_find(j, len, key);
	INT	end, vlen = 0, shift, i;

	while ( value[vlen] != '\0' ) vlen++;
	if ( p < 0 || p >= len || j[p] != '"' ) {
		return EX_INVAL;
	}
	end = p + 1;
	while ( end < len && j[end] != '"' ) {
		if ( j[end] == '\\' ) end++;
		end++;
	}
	if ( end >= len ) return EX_INVAL;
	end++;					/* past the closing quote */

	shift = (vlen + 2) - (end - p);
	if ( len + shift >= max ) return EX_NOSPC;
	if ( shift > 0 ) {
		for ( i = len; i > end; i-- ) j[i + shift - 1] = j[i - 1];
	} else if ( shift < 0 ) {
		for ( i = end; i < len; i++ ) j[i + shift] = j[i];
	}
	j[p] = '"';
	for ( i = 0; i < vlen; i++ ) j[p + 1 + i] = value[i];
	j[p + 1 + vlen] = '"';

	return len + shift;
}

/* ---------------------------------------------------------------- files */

/*
 * A file read for a caller whose buffer may be a process's memory. The
 * FAT driver hands a process's pages to the disk itself (knl_prc_dma),
 * in requests as large as for the kernel's own buffers, so the buffer
 * goes to fs_read and fs_write as it is. A process's read goes in
 * pieces of PRC_PIECE, and between them looks whether the process is
 * to end (knl_prc_ending): ended in the middle of reading a large
 * record, it is out of the store after one piece. A write goes whole,
 * so that no record is left half rewritten by a process that was ended.
 */
#define PRC_PIECE	( 256 * 1024 )

/* Whether the buffer is the kernel's own memory */
LOCAL BOOL kernel_buf( CONST void *buf )
{
	void	*pa = NULL;

	return ( ConvPhysicalAddress(buf, 1, &pa) > 0 );
}

LOCAL INT piece_read( INT fd, void *buf, SZ size )
{
	SZ	done = 0, want;
	INT	n;

	if ( size <= 0 || kernel_buf(buf) ) {
		return fs_read(fd, buf, size);
	}
	do {
		want = ( size - done > PRC_PIECE ) ? PRC_PIECE : size - done;
		n = fs_read(fd, (UB *)buf + done, want);
		if ( n <= 0 ) {
			return ( done > 0 ) ? (INT)done : n;
		}
		done += n;
	} while ( n == (INT)want && done < size && !knl_prc_ending() );

	return (INT)done;
}

LOCAL INT read_file( CONST UB *path, UB *buf, INT max )
{
	INT	fd, n;

	fd = fs_open((CONST char *)path, O_RDONLY);
	if ( fd < 0 ) {
		return fd;
	}
	n = piece_read(fd, buf, max);
	fs_close(fd);

	return n;
}

/* A write to the FAT store that did not go whole: short or EX_NOSPC is the
   volume full (E_LIMIT, as a native volume says it), anything else E_IO */
#define FAT_SHORT(n)	( ( (n) >= 0 || (n) == EX_NOSPC ) ? E_LIMIT : E_IO )

LOCAL ER write_file( CONST UB *path, CONST UB *buf, INT len )
{
	INT	fd, n;

	fd = fs_open((CONST char *)path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) {
		return (ER)fd;
	}
	n = fs_write(fd, buf, len);
	fs_close(fd);

	return ( n == len ) ? EX_OK : EX_IO;
}

/*
 * Read the metadata of an object into a buffer the caller owns.
 */
LOCAL INT read_meta( TSFSVOL *v, CONST TS_UUID *uuid, UB *buf, INT max )
{
	UB	path[TSFS_PATH_MAX];
	ER	er;

	er = obj_path(v, uuid, ".json", path, sizeof(path));
	if ( er < EX_OK ) return er;

	return read_file(path, buf, max);
}

/*
 * The metadata of an object read whole, however long the file is, into
 * a buffer of its own (Kfree it) with room bytes more after the text and
 * a nought after that: its length, the buffer in *p_buf and what it
 * holds in *p_cap (NULL: not wanted), or an error.
 */
LOCAL INT read_meta_all( TSFSVOL *v, CONST TS_UUID *uuid, INT room, UB **p_buf, INT *p_cap )
{
	UB	path[TSFS_PATH_MAX], *b;
	T_FSTAT	st;
	INT	n;
	ER	er;

	*p_buf = NULL;
	er = obj_path(v, uuid, ".json", path, sizeof(path));
	if ( er < EX_OK ) return er;
	if ( fs_stat((CONST char *)path, &st) < EX_OK ) return EX_NOENT;
	if ( st.size >= 0x3FFFFFFF ) return EX_NOMEM;
	b = (UB *)Kmalloc((SZ)st.size + room + 1);
	if ( b == NULL ) return EX_NOMEM;
	n = read_file(path, b, (INT)st.size);
	if ( n < 0 ) {
		Kfree(b);
		return n;
	}
	b[n] = 0;
	*p_buf = b;
	if ( p_cap != NULL ) *p_cap = n + room;
	return n;
}

LOCAL ER write_meta( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *buf, INT len )
{
	UB	path[TSFS_PATH_MAX];
	ER	er;

	er = obj_path(v, uuid, ".json", path, sizeof(path));
	if ( er < EX_OK ) return er;

	return write_file(path, buf, len);
}

/*
 * The members of the metadata the FAT store keeps itself (tsfs.h): the
 * count of links to the object. A text written whole is given them as
 * the file has them now, in the same hold of the volume's lock as the
 * write; a member the file does not have stays as the text gives it.
 * The text in a buffer of its own (*p_out, Kfree it; NULL: buf as it
 * is) and its length, or an error.
 */
LOCAL CONST char * CONST meta_own[] = { "refCount", NULL };

LOCAL INT meta_keep( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *buf, INT len, UB **p_out )
{
	UB	*cur = NULL, *j;
	INT	n, i, cap, num;

	*p_out = NULL;
	n = read_meta_all(v, uuid, 0, &cur, NULL);
	if ( n < 0 ) {
		return len;			/* no file yet: the text as it is */
	}
	cap = len + 16 * 2 + 32;		/* each member written again, its number at its longest */
	j = (UB *)Kmalloc((SZ)cap + 1);
	if ( j == NULL ) {
		Kfree(cur);
		return EX_NOMEM;
	}
	knl_memcpy(j, buf, len);
	j[len] = 0;
	for ( i = 0; meta_own[i] != NULL && len >= 0; i++ ) {
		if ( knl_json_find(cur, n, meta_own[i]) < 0 ) continue;
		num = knl_json_get_num(cur, n, meta_own[i], 0);
		if ( knl_json_find(j, len, meta_own[i]) >= 0 ) {
			if ( knl_json_get_num(j, len, meta_own[i], num) != num ) {
				DLOG(FS, (UB *)"tsfs: metadata written with %s %d: %d kept\n",
				     meta_own[i], knl_json_get_num(j, len, meta_own[i], 0), num);
			}
		} else if ( len < 2 || j[0] != '{' ) {
			continue;		/* not an object: nowhere to put it */
		}
		len = knl_json_set_num(j, len, cap, meta_own[i], num);
	}
	Kfree(cur);
	if ( len < 0 ) {
		Kfree(j);
		return len;
	}
	*p_out = j;
	return len;
}

/* A text written whole on the FAT store, with what the store keeps itself kept (meta_keep) */
LOCAL ER write_meta_kept( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *buf, INT len )
{
	UB	*k = NULL;
	ER	er;

	len = meta_keep(v, uuid, buf, len, &k);
	if ( len < 0 ) {
		return len;
	}
	er = write_meta(v, uuid, ( k != NULL ) ? k : buf, len);
	if ( k != NULL ) Kfree(k);
	return er;
}

/*
 * The icon on the FAT store: the file {uuid}.ico beside the metadata.
 * Its size in *p_asize, at most `size` bytes of it into buf.
 */
LOCAL ER read_icon( TSFSVOL *v, CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize )
{
	UB	path[TSFS_PATH_MAX];
	T_FSTAT	st;
	INT	n;

	if ( obj_path(v, uuid, ".ico", path, sizeof(path)) < EX_OK ) {
		return E_PAR;
	}
	if ( fs_stat((CONST char *)path, &st) < EX_OK ) {
		return E_NOEXS;
	}
	if ( p_asize != NULL ) *p_asize = (SZ)st.size;
	if ( size <= 0 ) {
		return E_OK;
	}
	n = read_file(path, buf, (INT)size);
	return ( n >= 0 ) ? E_OK : E_IO;
}

LOCAL ER write_icon( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *buf, SZ size )
{
	UB	path[TSFS_PATH_MAX];

	if ( obj_path(v, uuid, ".ico", path, sizeof(path)) < EX_OK ) {
		return E_PAR;
	}
	if ( size == 0 ) {
		(void)fs_unlink((CONST char *)path);
		return E_OK;
	}
	return ( write_file(path, buf, (INT)size) >= EX_OK ) ? E_OK : E_IO;
}

/*
 * The type of record 'recno', or a negative error when it is not there.
 */
LOCAL INT rec_type( TSFSVOL *v, CONST TS_UUID *uuid, INT recno, UD *p_size )
{
	UB	path[TSFS_PATH_MAX];
	T_FSTAT	st;
	UINT	t;

	for ( t = TSFS_REC_XTAD; t <= TSFS_REC_BIN; t++ ) {
		if ( rec_path(v, uuid, recno, t, path, sizeof(path)) < EX_OK ) continue;
		if ( fs_stat((CONST char *)path, &st) >= EX_OK ) {
			if ( p_size != NULL ) *p_size = st.size;
			return (INT)t;
		}
	}

	return EX_NOENT;
}

/* How many records an object has: the files decide */
LOCAL INT rec_count( TSFSVOL *v, CONST TS_UUID *uuid )
{
	INT	n = 0;

	while ( n < TSFS_MAX_REC && rec_type(v, uuid, n, NULL) >= 0 ) {
		n++;
	}
	return n;
}

/* ---------------------------------------------------------------- volumes */

LOCAL TSFSVOL *vol_of( ID vol )
{
	TSFSVOL	*v;

	if ( vol < 1 || vol > TSFS_MAX_VOL ) {
		return NULL;
	}
	v = __atomic_load_n(&tsfs_vol[vol - 1], __ATOMIC_ACQUIRE);
	return ( v != NULL && v->used ) ? v : NULL;
}

/* ---------------------------------------------------------------- the inode cache */

/*
 * What is read most of an object of a native volume, kept as Linux
 * keeps an inode: its metadata as ts_obj_get_meta makes it, its counts
 * (ts_obj_ref), its times, its records' list and that it is in the
 * index (ts_obj_exists). An entry is good while
 * the object's generation (ts_obj_igen: every block of it written, its
 * index entry come or gone, a transaction taken back) is the one taken
 * before it was read, under the volume's read lock, which no writer
 * holds meanwhile; then nothing is read of the volume for it. Entries
 * are found by the volume and the UUID, one object in each slot: one
 * read puts out the one before it. A metadata longer than IC_META_MAX,
 * or more records than IC_RECS, is not kept.
 */
#define IC_SLOTS	1024
#define IC_META_MAX	4096
#define IC_RECS		8

#define IC_META		0x01
#define IC_ROBJ		0x02
#define IC_TIM		0x04
#define IC_REC		0x08
#define IC_EXISTS	0x10		/* in the volume's index (ts_obj_exists) */

typedef struct {
	ID		bvol;
	TS_UUID		u;
	UD		gen;
	UINT		have;		/* IC_*: what is kept */
	UB		*meta;
	INT		mlen;
	T_ROBJ		ro;
	T_TSFSTIM	tim;
	INT		nrec;
	T_RREC		rec[IC_RECS];
} ICE;

LOCAL ICE	ic_tab[IC_SLOTS];
LOCAL T_SPLOCK	ic_lock;
LOCAL UW	ic_init = 0;

LOCAL void ic_ready( void )
{
	UW	was = 0;

	if ( __atomic_load_n(&ic_init, __ATOMIC_ACQUIRE) == 2 ) {
		return;
	}
	if ( __atomic_compare_exchange_n(&ic_init, &was, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		InitSpinLock(&ic_lock);
		__atomic_store_n(&ic_init, 2, __ATOMIC_RELEASE);
		return;
	}
	while ( __atomic_load_n(&ic_init, __ATOMIC_ACQUIRE) != 2 ) ;
}

LOCAL ICE *ic_slot( ID bvol, CONST TS_UUID *u )
{
	UW	h = 2166136261u ^ (UW)bvol;
	INT	i;

	for ( i = 0; i < 16; i++ ) h = ( h ^ u->b[i] ) * 16777619u;
	return &ic_tab[h % IC_SLOTS];
}

/* Whether e is u's of bvol and still good: under ic_lock */
LOCAL BOOL ic_good( CONST ICE *e, ID bvol, CONST TS_UUID *u, UINT what )
{
	return (BOOL)( e->bvol == bvol && ( e->have & what ) == what && ts_uuid_cmp(&e->u, u) == 0
		       && e->gen == ts_obj_igen(bvol, u) );
}

/*
 * What is kept of u copied out: the metadata into buf (at most max
 * bytes, *p_len those given), the counts, the times, the records (at
 * most n, *p_cnt how many there are). FALSE when what is asked is not kept.
 */
LOCAL BOOL ic_get( ID bvol, CONST TS_UUID *u, UINT what, UB *buf, INT max, INT *p_len,
		   T_ROBJ *ro, T_TSFSTIM *tim, T_RREC *rec, INT n, INT *p_cnt )
{
	ICE	*e = ic_slot(bvol, u);
	UINT	imask;
	BOOL	hit;
	INT	k;

	ic_ready();
	ISpinLock(&ic_lock, &imask);
	hit = ic_good(e, bvol, u, what);
	if ( hit ) {
		if ( ( what & IC_META ) != 0 ) {
			k = ( e->mlen < max ) ? e->mlen : max;
			if ( k > 0 ) knl_memcpy(buf, e->meta, k);
			*p_len = k;
		}
		if ( ( what & IC_ROBJ ) != 0 ) *ro = e->ro;
		if ( ( what & IC_TIM ) != 0 ) *tim = e->tim;
		if ( ( what & IC_REC ) != 0 ) {
			for ( k = 0; k < e->nrec && k < n; k++ ) rec[k] = e->rec[k];
			*p_cnt = e->nrec;
		}
	}
	ISpinUnlock(&ic_lock, &imask);
	return hit;
}

/*
 * What was read of u while its generation was gen kept: one item of
 * what (IC_*), from the argument that goes with it. An entry of another
 * object, or of another generation, is cleared first.
 */
LOCAL void ic_put( ID bvol, CONST TS_UUID *u, UD gen, UINT what, CONST UB *meta, INT mlen,
		   CONST T_ROBJ *ro, CONST T_TSFSTIM *tim, CONST T_RREC *rec, INT nrec )
{
	ICE	*e = ic_slot(bvol, u);
	UB	*cp = NULL, *old = NULL;
	UINT	imask;

	if ( ( what & IC_META ) != 0 ) {
		if ( mlen > IC_META_MAX ) return;
		cp = (UB *)Kmalloc((SZ)( mlen > 0 ? mlen : 1 ));
		if ( cp == NULL ) return;
		if ( mlen > 0 ) knl_memcpy(cp, meta, mlen);
	}
	if ( ( what & IC_REC ) != 0 && nrec > IC_RECS ) {
		return;
	}
	ic_ready();
	ISpinLock(&ic_lock, &imask);
	if ( e->bvol != bvol || e->gen != gen || ts_uuid_cmp(&e->u, u) != 0 ) {
		old = e->meta;
		e->meta = NULL;
		e->mlen = 0;
		e->have = 0;
		e->bvol = bvol;
		e->u = *u;
		e->gen = gen;
	}
	if ( ( what & IC_META ) != 0 ) {
		if ( e->meta != NULL ) {
			old = e->meta;
		}
		e->meta = cp;
		e->mlen = mlen;
		cp = NULL;
	}
	if ( ( what & IC_ROBJ ) != 0 ) e->ro = *ro;
	if ( ( what & IC_TIM ) != 0 ) e->tim = *tim;
	if ( ( what & IC_REC ) != 0 ) {
		INT	k;

		for ( k = 0; k < nrec; k++ ) e->rec[k] = rec[k];
		e->nrec = nrec;
	}
	e->have |= what;
	ISpinUnlock(&ic_lock, &imask);
	if ( old != NULL ) Kfree(old);
	if ( cp != NULL ) Kfree(cp);
}

/* ---------------------------------------------------------------- objects collected */

LOCAL void	(*tsfs_gone)( ID vol, CONST TS_UUID *uuid, INT what ) = NULL;

EXPORT void ts_set_gone( void (*fn)( ID vol, CONST TS_UUID *uuid, INT what ) )
{
	__atomic_store_n(&tsfs_gone, fn, __ATOMIC_RELEASE);
}

/* What happened to an object of a native volume, told with TSFS's number of the volume */
LOCAL void gone_tell( ID bvol, CONST TS_UUID *uuid, INT what )
{
	void	(*fn)( ID, CONST TS_UUID *, INT ) = __atomic_load_n(&tsfs_gone, __ATOMIC_ACQUIRE);
	INT	i, n = __atomic_load_n(&tsfs_nvol, __ATOMIC_ACQUIRE);

	for ( i = 0; i < n && fn != NULL; i++ ) {
		TSFSVOL	*v = __atomic_load_n(&tsfs_vol[i], __ATOMIC_ACQUIRE);

		if ( v != NULL && v->used && v->bvol == bvol ) {
			fn(i + 1, uuid, what);
			return;
		}
	}
}

/*
 * What happened told (objects collected, counts moved), after the
 * volume's lock is let go: each time the lock is let go after a change
 * (vol_unlock, vol_lazy). With no one to tell yet (the object layer not
 * started), it is dropped.
 */
LOCAL void gone_flush( void )
{
	ts_obj_gone_flush(( __atomic_load_n(&tsfs_gone, __ATOMIC_ACQUIRE) != NULL ) ? gone_tell : NULL);
}

LOCAL TSFSOBJ *od_of( ID od )
{
	if ( od < 1 || od > TSFS_MAX_OD || !tsfs_od[od - 1].used ) {
		return NULL;
	}
	return &tsfs_od[od - 1];
}

/* The volume of an open object, NULL for none */
LOCAL TSFSVOL *od_vol( ID od )
{
	TSFSOBJ	*o = od_of(od);

	return ( o != NULL ) ? o->vol : NULL;
}

/*
 * A change that found no free block (E_LIMIT): the objects on the
 * volume's list of garbage are collected and the change is made once
 * more (design 7.3). The collection takes the volume's lock itself, so
 * the caller holds none of it here; it is not made inside a transaction
 * of a caller's own either (ts_obj_trx_open), which it would become
 * part of. One task collects at a time: one that waited for another's
 * collection tries again on what that one gave back. While no object
 * went on the list since the last collection began, nothing is
 * collected, and the change fails as it did: E_LIMIT, ENOSPC for a
 * process. TRUE: try the change again.
 */
LOCAL BOOL full_collect( TSFSVOL *v, ER er )
{
	UD	runs, junk;
	INT	cnt = 0;
	ER	e;

	if ( er != E_LIMIT || v == NULL || v->bvol <= 0 || v->gcmtx <= 0
	  || ts_obj_trx_open(v->bvol) ) {
		return FALSE;
	}
	runs = __atomic_load_n(&v->gc_runs, __ATOMIC_ACQUIRE);
	if ( tk_loc_mtx(v->gcmtx, TMO_FEVR) < E_OK ) {
		return FALSE;
	}
	if ( v->gc_runs != runs ) {
		tk_unl_mtx(v->gcmtx);
		return TRUE;			/* another collected while this one waited */
	}
	junk = ts_obj_junk(v->bvol);
	if ( junk == v->gc_junk ) {
		tk_unl_mtx(v->gcmtx);
		return FALSE;			/* nothing new on the list since the last */
	}
	v->gc_junk = junk;
	vol_lock(v);
	e = ts_obj_gc_all(v->bvol, &cnt);
	e = vol_done(v, e);
	gone_flush();
	__atomic_add_fetch(&v->gc_runs, 1, __ATOMIC_RELEASE);
	tk_unl_mtx(v->gcmtx);
	DLOG(FS, (UB *)"tsfs: volume %d full: %d garbage objects collected (%d)\n", (INT)v->no, cnt, (INT)e);
	return (BOOL)( e >= E_OK && cnt > 0 );
}

/* A change made, and once more after a collection when the volume was full */
#define ONCE_MORE(v, call)	do { er = (call); if ( full_collect((v), er) ) er = (call); } while ( 0 )

/* The FAT store's own UUID, read from its file, or made and written there */
LOCAL void store_id( TSFSVOL *v )
{
	UB	p[TSFS_PATH_MAX], t[TS_UUID_STRLEN + 8];
	INT	n, k;
	TS_UUID	u;

	k = s_put(p, 0, TSFS_PATH_MAX, (CONST char *)v->root);
	k = s_put(p, k, TSFS_PATH_MAX, "/");
	(void)s_put(p, k, TSFS_PATH_MAX, TSFS_VOLID_FILE);
	n = read_file(p, t, sizeof(t) - 1);
	if ( n >= TS_UUID_STRLEN ) {
		t[TS_UUID_STRLEN] = 0;
		if ( ts_str_to_uuid((CONST char *)t, &u) >= E_OK ) {
			v->vuuid = u;
			return;
		}
	}
	if ( ts_gen_uuid(&u) < E_OK ) {
		/* no clock yet: a random one (version 4) */
		if ( ts_get_random(u.b, sizeof(u.b)) < E_OK ) return;
		u.b[6] = (UB)( 0x40 | ( u.b[6] & 0x0F ) );
		u.b[8] = (UB)( 0x80 | ( u.b[8] & 0x3F ) );
	}
	if ( ts_uuid_to_str(&u, (char *)t, sizeof(t)) >= E_OK
	  && write_file(p, t, TS_UUID_STRLEN) >= EX_OK ) {
		v->vuuid = u;
	}
}

EXPORT ID ts_opn_vol( CONST char *path, UINT flags )
{
	T_CMTX	cmtx;
	T_CSEM	csem;
	TSFSVOL	*v = NULL;
	T_FSTAT	st;
	ID	bvol = 0;
	INT	i, len;

	if ( path == NULL ) {
		return E_PAR;
	}
	len = s_len(path);
	if ( len >= TSFS_PATH_MAX - TS_UUID_STRLEN - 16 ) {
		return E_PAR;			/* no room for the file names */
	}
	if ( tsfs_mtxid <= 0 ) {
		cmtx.exinf = NULL;
		cmtx.mtxatr = TA_TFIFO;
		tsfs_mtxid = tk_cre_mtx(&cmtx);
		if ( tsfs_mtxid <= 0 ) return (ER)tsfs_mtxid;
	}

	if ( (flags & TSFS_STORE_BLK) != 0 ) {
		/* the path names a block device, not a directory */
		bvol = ts_obj_mount(path);
		if ( bvol <= 0 ) {
			return bvol;
		}
	} else {
		/* the directory must be there; it is made when it is not */
		if ( fs_stat(path, &st) < EX_OK ) {
			if ( fs_mkdir(path) < EX_OK ) return E_NOEXS;
		} else if ( (st.mode & FS_IFMT) != FS_IFDIR ) {
			return E_OBJ;
		}
	}

	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < tsfs_nvol; i++ ) {
		if ( !tsfs_vol[i]->used ) { v = tsfs_vol[i]; break; }
	}
	if ( v == NULL && tsfs_nvol < TSFS_MAX_VOL ) {
		/* every entry is in use: one more, kept from now on */
		v = (TSFSVOL *)Kcalloc(1, sizeof(TSFSVOL));
		if ( v != NULL ) {
			T_CMTX	gm;

			gm.exinf = NULL;
			gm.mtxatr = TA_TFIFO;
			v->gcmtx = tk_cre_mtx(&gm);	/* none: a full volume is not collected */
			v->no = tsfs_nvol + 1;
			__atomic_store_n(&tsfs_vol[tsfs_nvol], v, __ATOMIC_RELEASE);
			tsfs_nvol++;
		}
	}
	if ( v != NULL ) {
		cmtx.exinf = NULL;
		cmtx.mtxatr = TA_INHERIT;
		csem.exinf = NULL;
		csem.sematr = TA_TFIFO;
		csem.isemcnt = 0;
		csem.maxsem = 1;
		v->mtxid = tk_cre_mtx(&cmtx);
		v->wmtx = ( v->mtxid > 0 ) ? tk_cre_mtx(&cmtx) : E_NOMEM;
		v->rsem = ( v->wmtx > 0 ) ? tk_cre_sem(&csem) : E_NOMEM;
		csem.maxsem = 0x7fff;
		v->flysem = ( v->rsem > 0 ) ? tk_cre_sem(&csem) : E_NOMEM;
		if ( v->flysem <= 0 ) {
			if ( v->rsem > 0 ) tk_del_sem(v->rsem);
			if ( v->wmtx > 0 ) tk_del_mtx(v->wmtx);
			if ( v->mtxid > 0 ) tk_del_mtx(v->mtxid);
			v = NULL;
		}
	}
	if ( v == NULL ) {
		tk_unl_mtx(tsfs_mtxid);
		if ( bvol > 0 ) ts_obj_unmount(bvol);
		return E_LIMIT;
	}
	v->readers = 0;
	v->wwait = FALSE;
	v->flywait = 0;
	v->nfly = 0;
	v->trx_tid = 0;
	v->trx_depth = 0;
	knl_memset(v->fly, 0, sizeof(v->fly));
	s_put(v->root, 0, TSFS_PATH_MAX, path);
	v->rootlen = len;
	v->flags   = flags;
	v->bvol    = bvol;
	knl_memset(&v->vuuid, 0, sizeof(v->vuuid));
	v->gc_junk = ~(UD)0;			/* what is on the list from before is collected the first time */
	v->used    = TRUE;
	tk_unl_mtx(tsfs_mtxid);

	if ( bvol <= 0 ) {
		store_id(v);
	}
	return v->no;
}

EXPORT ER ts_cls_vol( ID vol )
{
	TSFSVOL	*v = vol_of(vol);
	ID	bvol;
	INT	i;

	if ( v == NULL ) {
		return E_ID;
	}
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD; i++ ) {
		if ( tsfs_od[i].used && tsfs_od[i].vol == v ) {
			tk_unl_mtx(tsfs_mtxid);
			return E_OBJ;		/* an object is still open */
		}
	}
	bvol = v->bvol;
	v->bvol = 0;
	v->used = FALSE;
	knl_elf_forget(vol, NULL);		/* the programs kept of it: another volume may take its number */
	tk_del_sem(v->flysem);
	tk_del_sem(v->rsem);
	tk_del_mtx(v->wmtx);
	tk_del_mtx(v->mtxid);
	tk_unl_mtx(tsfs_mtxid);

	return ( bvol > 0 ) ? ts_obj_unmount(bvol) : E_OK;
}

EXPORT INT knl_tsfs_vol_opened( ID vol, TS_UUID *out, INT max )
{
	TSFSVOL	*v = vol_of(vol);
	INT	i, k, n = 0;

	if ( v == NULL ) {
		return 0;
	}
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD; i++ ) {
		if ( !tsfs_od[i].used || tsfs_od[i].vol != v ) {
			continue;
		}
		for ( k = 0; k < n && k < max; k++ ) {
			if ( ts_uuid_cmp(&out[k], &tsfs_od[i].uuid) == 0 ) break;
		}
		if ( k < n && k < max ) {
			continue;		/* opened more than once */
		}
		if ( n < max ) {
			out[n] = tsfs_od[i].uuid;
		}
		n++;
	}
	tk_unl_mtx(tsfs_mtxid);
	return n;
}

EXPORT ID knl_tsfs_bvol_of( ID vol )
{
	TSFSVOL	*v = vol_of(vol);

	return ( v == NULL ) ? E_ID : ( v->bvol > 0 ) ? v->bvol : 0;
}

EXPORT ER knl_tsfs_vol_info( ID vol, T_TSFSVINF *pk )
{
	TSFSVOL		*v = vol_of(vol);
	T_TSFSBLK_SB	*sb;
	INT		i, k;
	ER		er = E_OK;

	if ( v == NULL || pk == NULL ) {
		return E_ID;
	}
	knl_memset(pk, 0, sizeof(*pk));
	if ( v->bvol > 0 ) {
		sb = (T_TSFSBLK_SB *)Kmalloc(sizeof(T_TSFSBLK_SB));
		if ( sb == NULL ) {
			return E_NOMEM;
		}
		er = ts_ref_vol_blk(v->bvol, sb);
		if ( er >= E_OK ) {
			pk->native = TRUE;
			pk->rdonly = (BOOL)( ( sb->state & TSFSBLK_ST_ERROR ) != 0 );
			pk->vuuid = sb->vol_uuid;
			pk->top = sb->root_uuid;
			for ( k = 0; k < TSFSBLK_LABEL_MAX && sb->label[k] != 0; k++ ) ;
			(void)name_put(sb->label, knl_utf8_fit(sb->label, k, TSFSBLK_LABEL_MAX - 1),
				       pk->label, sizeof(pk->label), NULL);
		}
		Kfree(sb);
		if ( er >= E_OK ) {
			/* the label is the top's name: its first bytes, cut at a whole letter */
			(void)knl_tsfs_vol_label(vol, pk->label, sizeof(pk->label), NULL);
		}
	} else {
		pk->vuuid = v->vuuid;
	}
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD; i++ ) {
		if ( tsfs_od[i].used && tsfs_od[i].vol == v ) pk->open++;
	}
	tk_unl_mtx(tsfs_mtxid);

	return er;
}

/*
 * The label is the name of the volume's top object, as BTRON2 names
 * everything by an object; the superblock keeps a copy cut at a whole
 * letter for a system before and for a volume that has no top yet. A
 * top without a name, or none, leaves the copy as the label.
 */
EXPORT ER knl_tsfs_vol_label( ID vol, UB *buf, SZ size, SZ *p_asize )
{
	TSFSVOL		*v = vol_of(vol);
	T_TSFSBLK_SB	*sb;
	TS_UUID		top;
	UB		*json = NULL, *nm = NULL, cp[TSFSBLK_LABEL_MAX];
	SZ		nl = 0;
	INT		len, k;
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return name_put(NULL, 0, buf, size, p_asize);	/* the FAT store has none */
	}
	sb = (T_TSFSBLK_SB *)Kmalloc(sizeof(T_TSFSBLK_SB));
	if ( sb == NULL ) {
		return E_NOMEM;
	}
	er = ts_ref_vol_blk(v->bvol, sb);
	top = sb->root_uuid;
	knl_memcpy(cp, sb->label, TSFSBLK_LABEL_MAX);
	Kfree(sb);
	if ( er < E_OK ) {
		return er;
	}
	if ( top.d.hi != 0 || top.d.lo != 0 ) {
		len = knl_tsfs_meta_all(vol, &top, 0, &json, NULL);
		if ( len > 0 ) {
			nm = json_str_dup(json, len, "name", &nl);
		}
		if ( json != NULL ) Kfree(json);
	}
	if ( nm != NULL && nl > 0 ) {
		er = name_put(nm, nl, buf, size, p_asize);
	} else {
		for ( k = 0; k < TSFSBLK_LABEL_MAX && cp[k] != 0; k++ ) ;
		er = name_put(cp, knl_utf8_fit(cp, k, TSFSBLK_LABEL_MAX - 1), buf, size, p_asize);
	}
	if ( nm != NULL ) Kfree(nm);
	return er;
}

EXPORT ER knl_tsfs_label_copy( ID vol, CONST UB *name )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || name == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);
	er = ts_set_label_blk(v->bvol, name);
	er = vol_done(v, er);

	return er;
}

LOCAL ER knl_tsfs_set_top_once( ID vol, CONST TS_UUID *uuid )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);
	er = ts_set_top_blk(v->bvol, uuid);
	er = vol_done(v, er);

	return er;
}

EXPORT ER knl_tsfs_set_top( ID vol, CONST TS_UUID *uuid )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_set_top_once(vol, uuid));
	return er;
}

EXPORT ER knl_tsfs_xref_obj( ID vol, TS_UUID *p_uuid )
{
	TSFSVOL		*v = vol_of(vol);
	T_TSFSBLK_SB	*sb;
	ER		er;

	if ( v == NULL || p_uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	sb = (T_TSFSBLK_SB *)Kmalloc(sizeof(T_TSFSBLK_SB));
	if ( sb == NULL ) {
		return E_NOMEM;
	}
	er = ts_ref_vol_blk(v->bvol, sb);
	if ( er >= E_OK ) {
		*p_uuid = sb->xref_uuid;
	}
	Kfree(sb);
	return er;
}

LOCAL ER knl_tsfs_set_xref_once( ID vol, CONST TS_UUID *uuid )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);
	er = ts_set_xref_blk(v->bvol, uuid);
	er = vol_done(v, er);

	return er;
}

EXPORT ER knl_tsfs_set_xref( ID vol, CONST TS_UUID *uuid )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_set_xref_once(vol, uuid));
	return er;
}

EXPORT ER knl_tsfs_lst_lnk( ID vol, CONST TS_UUID *uuid, T_RLNK *buf, INT n, INT *p_cnt )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;			/* FAT keeps no link table */
	}
	vol_rlock(v);
	er = ts_obj_lst_lnk(v->bvol, uuid, buf, n, p_cnt);
	vol_runlock(v);
	return er;
}

/* The links one object of the volume may have, 0 for no limit (the FAT store keeps none) */
EXPORT UINT knl_tsfs_max_link( ID vol )
{
	TSFSVOL		*v = vol_of(vol);
	T_TSFSLIM	lim;

	if ( v == NULL || v->bvol <= 0 || ts_blk_lim(v->bvol, &lim) < E_OK ) {
		return TSFSO_MAX_LINK;
	}
	return lim.max_link;
}

EXPORT INT knl_tsfs_slots( INT *p_used )
{
	INT	i, n, used = 0;

	n = __atomic_load_n(&tsfs_nvol, __ATOMIC_ACQUIRE);
	for ( i = 0; i < n; i++ ) {
		TSFSVOL	*v = __atomic_load_n(&tsfs_vol[i], __ATOMIC_ACQUIRE);

		if ( v != NULL && v->used ) used++;
	}
	if ( p_used != NULL ) *p_used = used;
	return n;
}

EXPORT ER ts_ref_vol( ID vol, T_RVOL *pk_rvol )
{
	TSFSVOL		*v = vol_of(vol);
	T_FSSTAT	vfs;
	TS_UUID		uuid;
	SYSTIM		tim;
	INT		cnt = 0, total = 0;
	ER		er;

	if ( v == NULL || pk_rvol == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		return ts_obj_ref_vol(v->bvol, pk_rvol);
	}
	er = fs_statvfs((CONST char *)v->root, &vfs);
	if ( er < EX_OK ) {
		return E_IO;
	}
	/* count the objects */
	for (;;) {
		TS_UUID	buf[8];
		INT	got = 0;

		er = ts_lst_obj(vol, ( total == 0 ) ? NULL : &uuid, buf, 8, &got);
		if ( er < E_OK || got == 0 ) break;
		uuid = buf[got - 1];
		total += got;
		cnt = got;
		if ( cnt < 8 ) break;
	}

	pk_rvol->nobj   = total;
	pk_rvol->blocks = vfs.blocks;
	pk_rvol->bfree  = vfs.bfree;
	pk_rvol->bsize  = vfs.bsize;
	pk_rvol->time_valid = ( tk_get_tim(&tim) >= E_OK
			     && ((((UD)(UW)tim.hi << 32) | tim.lo) > 1000000000000ULL) );

	return E_OK;
}

/* ---------------------------------------------------------------- objects */

LOCAL ER ts_cre_obj_once( ID vol, CONST T_COBJ *pk_cobj, TS_UUID *p_uuid )
{
	TSFSVOL	*v = vol_of(vol);
	TS_UUID	uuid;
	UB	*json;
	INT	len;
	ER	er;

	if ( v == NULL || p_uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		CONST UB *j  = ( pk_cobj != NULL ) ? pk_cobj->json : NULL;
		INT	 jlen = ( pk_cobj != NULL ) ? (INT)pk_cobj->jsonsz : 0;

		vol_lock(v);
		er = ts_obj_create(v->bvol, j, jlen, p_uuid);
		er = vol_done(v, er);
		return er;
	}
	er = ts_gen_uuid(&uuid);
	if ( er < E_OK ) {
		return er;			/* the clock has not been set */
	}

	/* the metadata given, however long */
	len = ( pk_cobj != NULL && pk_cobj->json != NULL && pk_cobj->jsonsz > 0 ) ? (INT)pk_cobj->jsonsz : 0;
	if ( pk_cobj != NULL && pk_cobj->jsonsz >= 0x3FFFFFFF ) {
		return E_PAR;
	}
	json = (UB *)Kmalloc((SZ)( ( len > 0 ) ? len : s_len(tsfs_default_json) ) + 1);
	if ( json == NULL ) {
		return E_NOMEM;
	}
	if ( len > 0 ) {
		knl_memcpy(json, pk_cobj->json, len);
	} else {
		len = s_put(json, 0, s_len(tsfs_default_json) + 1, tsfs_default_json);
	}

	vol_lock(v);
	er = write_meta(v, &uuid, json, len);
	er = vol_done(v, er);

	Kfree(json);
	if ( er < EX_OK ) {
		return E_IO;
	}
	*p_uuid = uuid;

	return E_OK;
}

EXPORT ER ts_cre_obj( ID vol, CONST T_COBJ *pk_cobj, TS_UUID *p_uuid )
{
	ER	er;

	ONCE_MORE(vol_of(vol), ts_cre_obj_once(vol, pk_cobj, p_uuid));
	return er;
}

/* How many have the object open (the volume's lock, then the tables') */
LOCAL INT open_count_as( TSFSVOL *v, CONST TS_UUID *uuid, BOOL records )
{
	INT	i, n = 0;

	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD; i++ ) {
		if ( tsfs_od[i].used && tsfs_od[i].vol == v
		  && ts_uuid_cmp(&tsfs_od[i].uuid, uuid) == 0
		  && ( !records || ( tsfs_od[i].omode & TFO_SHARE ) == 0 ) ) {
			n++;
		}
	}
	tk_unl_mtx(tsfs_mtxid);
	return n;
}

LOCAL INT open_count( TSFSVOL *v, CONST TS_UUID *uuid )
{
	return open_count_as(v, uuid, FALSE);
}

EXPORT ER ts_del_obj( ID vol, CONST TS_UUID *uuid )
{
	TSFSVOL	*v = vol_of(vol);
	UB	path[TSFS_PATH_MAX];
	UB	*json;
	INT	i, len, refcnt;
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		/* one that is open goes when the last one closes it */
		vol_lock(v);
		er = ( open_count(v, uuid) > 0 ) ? ts_obj_orphan(v->bvol, uuid)
						  : ts_obj_delete(v->bvol, uuid);
		er = vol_done(v, er);
		gone_flush();			/* what only it reached went with it */
		return er;
	}
	vol_lock(v);

	len = read_meta_all(v, uuid, 0, &json, NULL);
	if ( len < 0 ) { er = ( len == EX_NOMEM ) ? E_NOMEM : E_NOEXS; goto exit; }
	refcnt = knl_json_get_num(json, len, "refCount", 0);
	if ( refcnt > 0 ) { er = E_OBJ; goto exit; }	/* still referred to */

	/* every record first, then the metadata */
	for ( i = 0; i < TSFS_MAX_REC; i++ ) {
		INT t = rec_type(v, uuid, i, NULL);
		if ( t < 0 ) break;
		if ( rec_path(v, uuid, i, (UINT)t, path, sizeof(path)) >= EX_OK ) {
			fs_unlink((CONST char *)path);
		}
	}
	if ( obj_path(v, uuid, ".ico", path, sizeof(path)) >= EX_OK ) {
		fs_unlink((CONST char *)path);
	}
	/* and the pictures and the rest beside the records */
	{
		INT	cnt = 0, k, at = 0;
		UB	*names = NULL;

		/* every one of them: how many first, then their names */
		if ( knl_tsfs_res_lst(vol, uuid, NULL, 0, &cnt) >= E_OK && cnt > 0 ) {
			names = (UB *)Kmalloc((SZ)cnt * FS_NAME_MAX + 1);
		}
		if ( names != NULL && knl_tsfs_res_lst(vol, uuid, names, (SZ)cnt * FS_NAME_MAX, &cnt) >= E_OK ) {
			for ( k = 0; k < cnt; k++ ) {
				INT	l = 0;

				while ( names[at + l] != 0 ) l++;
				if ( obj_path(v, uuid, (CONST char *)names + at, path, sizeof(path)) >= EX_OK ) {
					fs_unlink((CONST char *)path);
				}
				at += l + 1;
			}
		}
		if ( names != NULL ) Kfree(names);
	}
	if ( obj_path(v, uuid, ".json", path, sizeof(path)) >= EX_OK ) {
		er = ( fs_unlink((CONST char *)path) >= EX_OK ) ? E_OK : E_IO;
	} else {
		er = E_IO;
	}

    exit:
	if ( json != NULL ) Kfree(json);
	vol_unlock(v);

	return er;
}

/*
 * Whether a key of mode a may open an object a key of mode b has open
 * (TFO_*): a key of the attributes alone (TFO_SHARE) is kept out by
 * nobody and keeps out nobody; TFO_EXCL keeps out every other key;
 * TFO_WEXCL every other writer, and is kept out by a writer -- but not
 * by a writer kept open (TFO_KEPT, an open file of the POSIX layer)
 * when the TFO_WEXCL comes after it; with none of them (TFO_NOEXCL, the
 * default) a key keeps out nobody.
 */
LOCAL BOOL od_clash( UINT a, UINT b )
{
	if ( ( ( a | b ) & TFO_SHARE ) != 0 ) {
		return FALSE;
	}
	/* a POSIX open file's reader, kept open: it gives way, its reads are refused meanwhile (kept_may_read) */
	if ( ( a & ( TFO_KEPT | TFO_WRITE ) ) == TFO_KEPT || ( b & ( TFO_KEPT | TFO_WRITE ) ) == TFO_KEPT ) {
		return FALSE;
	}
	if ( ( ( a | b ) & TFO_EXCL ) != 0 ) {
		return TRUE;
	}
	if ( ( ( a & TFO_WEXCL ) != 0 && ( b & TFO_WRITE ) != 0 && ( b & TFO_KEPT ) == 0 )
	  || ( ( b & TFO_WEXCL ) != 0 && ( a & TFO_WRITE ) != 0 ) ) {
		return TRUE;
	}
	return FALSE;
}

/*
 * Keys open now with TFO_EXCL (TFO_SHARE not with it), on every volume:
 * none, and a reader kept open has nothing to look for (kept_may_read)
 */
LOCAL INT	tsfs_nexcl = 0;

LOCAL BOOL od_excl( UINT omode )
{
	return (BOOL)( ( omode & ( TFO_EXCL | TFO_SHARE ) ) == TFO_EXCL );
}

/*
 * Whether a POSIX open file's reader kept open (TFO_KEPT, not
 * TFO_WRITE) may read the records now: not while another opened the
 * object exclusively (TFO_EXCL) -- the reader gave way to it when it
 * opened, and would read what it is making half made. E_BUSY then, as
 * opening it for each read was refused.
 */
LOCAL ER kept_may_read( CONST TSFSOBJ *o )
{
	INT	i;
	ER	er = E_OK;

	if ( ( o->omode & ( TFO_KEPT | TFO_WRITE ) ) != TFO_KEPT
	  || __atomic_load_n(&tsfs_nexcl, __ATOMIC_ACQUIRE) == 0 ) {
		return E_OK;
	}
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD && er >= E_OK; i++ ) {
		CONST TSFSOBJ	*t = &tsfs_od[i];

		if ( !t->used || t == o || t->vol != o->vol || ts_uuid_cmp(&t->uuid, &o->uuid) != 0 ) continue;
		if ( od_excl(t->omode) ) er = E_BUSY;
	}
	tk_unl_mtx(tsfs_mtxid);
	return er;
}

/*
 * A writer kept open (TFO_KEPT, an open file of the POSIX layer) about
 * to write: E_BUSY while another key keeps writers out (TFO_WEXCL, or
 * TFO_EXCL) that is not kept open itself, as the opening for that one
 * write would have been refused when the POSIX layer opened the object
 * for each write. E_OK for any other key.
 */
LOCAL ER kept_may_write( CONST TSFSOBJ *o )
{
	INT	i;
	ER	er = E_OK;

	if ( ( o->omode & TFO_KEPT ) == 0 ) {
		return E_OK;
	}
	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD && er >= E_OK; i++ ) {
		CONST TSFSOBJ	*t = &tsfs_od[i];

		if ( !t->used || t == o || t->vol != o->vol || ts_uuid_cmp(&t->uuid, &o->uuid) != 0 ) continue;
		if ( ( t->omode & ( TFO_SHARE | TFO_KEPT ) ) != 0 ) continue;
		if ( ( t->omode & ( TFO_WEXCL | TFO_EXCL ) ) != 0 ) er = E_BUSY;
	}
	tk_unl_mtx(tsfs_mtxid);
	return er;
}

EXPORT ID ts_opn_obj( ID vol, CONST TS_UUID *uuid, UINT omode )
{
	TSFSVOL	*v = vol_of(vol);
	TSFSOBJ	*o = NULL;
	UB	path[TSFS_PATH_MAX];
	T_FSTAT	st;
	INT	i;
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( ( omode & ( TFO_WRITE | TFO_EXCL ) ) != 0 ) {
		knl_elf_forget(vol, uuid);	/* a program kept of it is read again after it is written */
	}
	if ( v->bvol > 0 ) {
		if ( ts_obj_exists(v->bvol, uuid) < E_OK ) {
			return E_NOEXS;
		}
	} else {
		er = obj_path(v, uuid, ".json", path, sizeof(path));
		if ( er < EX_OK ) return E_PAR;
		if ( fs_stat((CONST char *)path, &st) < EX_OK ) {
			return E_NOEXS;
		}
	}

	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD; i++ ) {
		TSFSOBJ *t = &tsfs_od[i];

		if ( !t->used ) { if ( o == NULL ) o = t; continue; }
		if ( t->vol != v || ts_uuid_cmp(&t->uuid, uuid) != 0 ) continue;
		if ( od_clash(omode, t->omode) ) {
			UINT	other = t->omode;
			ID	otid = t->tid;

			tk_unl_mtx(tsfs_mtxid);
			if ( DLOG_ON(FS) ) {
				char	us[TS_UUID_STRLEN + 1];

				ts_uuid_text(uuid, us);
				DLOG(FS, (UB *)"tsfs: open %s mode 0x%x by task %d busy: open 0x%x by task %d\n",
				     us, omode, (INT)tk_get_tid(), other, (INT)otid);
			}
			return E_BUSY;
		}
	}
	if ( o == NULL ) {
		tk_unl_mtx(tsfs_mtxid);
		return E_LIMIT;
	}
	o->vol   = v;
	o->uuid  = *uuid;
	o->omode = omode;
	o->tid   = tk_get_tid();
	o->dseq = 0;
	o->rd    = FALSE;
	o->used  = TRUE;
	if ( od_excl(omode) ) __atomic_add_fetch(&tsfs_nexcl, 1, __ATOMIC_RELEASE);
	tk_unl_mtx(tsfs_mtxid);

	return (ID)(o - tsfs_od) + 1;
}

EXPORT ER ts_od_uuid( ID od, TS_UUID *p_uuid )
{
	TSFSOBJ	*o = od_of(od);

	if ( o == NULL || p_uuid == NULL ) {
		return E_ID;
	}
	*p_uuid = o->uuid;

	return E_OK;
}

/*
 * On the native store the last to close an object finishes it: one that
 * was written has its link table made again, one deleted while open
 * goes (design 11.7). A key of the attributes alone does not count for
 * the link table: the last writer to close makes it again.
 */
/*
 * A key that read the records closing while another key of the object
 * that may read them is still open: that one takes the mark, so that
 * the time it was read moves once, as the last of them closes.
 */
LOCAL BOOL read_pass( CONST TSFSOBJ *o )
{
	INT	i;
	BOOL	passed = FALSE;

	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	for ( i = 0; i < TSFS_MAX_OD && !passed; i++ ) {
		TSFSOBJ	*t = &tsfs_od[i];

		if ( t->used && t != o && t->vol == o->vol && ts_uuid_cmp(&t->uuid, &o->uuid) == 0
		  && ( t->omode & TFO_SHARE ) == 0 ) {
			t->rd = TRUE;
			passed = TRUE;
		}
	}
	tk_unl_mtx(tsfs_mtxid);
	return passed;
}

EXPORT ER ts_cls_obj( ID od )
{
	TSFSOBJ	*o = od_of(od);
	TSFSVOL	*v;
	TS_UUID	uuid;
	BOOL	wrote, rd;
	UD	dseq;
	ER	er = E_OK;

	if ( o == NULL ) {
		return E_ID;
	}
	v = o->vol;
	uuid = o->uuid;
	wrote = (BOOL)( ( o->omode & TFO_WRITE ) != 0 );
	dseq = o->dseq;
	o->dseq = 0;
	if ( od_excl(o->omode) ) __atomic_sub_fetch(&tsfs_nexcl, 1, __ATOMIC_RELEASE);
	o->used = FALSE;
	rd = (BOOL)( o->rd && !read_pass(o) );
	o->rd = FALSE;

	if ( v->bvol > 0 ) {
		BOOL	still;

		/* closed with nothing to change (no orphan to take away, no link table to make again, no time of reading due): the volume not taken whole */
		vol_rlock(v);
		still = ts_obj_close_still(v->bvol, &uuid, rd);
		vol_runlock(v);
		if ( still ) {
			return ( dseq > 0 ) ? lz_wait(v->bvol, dseq) : E_OK;
		}
	}
	if ( v->bvol > 0 ) {
		vol_lock(v);
		/* the last key that read its records: the time it was read (design 7.3) */
		if ( rd ) (void)ts_obj_atime(v->bvol, &uuid);
		if ( open_count(v, &uuid) == 0 ) {
			if ( ts_obj_reap(v->bvol, &uuid) < E_OK && wrote ) {
				(void)ts_obj_relink(v->bvol, &uuid);
			}
		} else if ( wrote && open_count_as(v, &uuid, TRUE) == 0 ) {
			/*
			 * the last that read or wrote its records: those open for
			 * the attributes alone (TFO_SHARE, a window watching it)
			 * do not keep its link table from being made again
			 */
			(void)ts_obj_relink(v->bvol, &uuid);
		}
		er = vol_unlock(v);
		/* what this opening changed is on the medium before it is closed (or noted, lz_wait) */
		if ( er >= E_OK && dseq > 0 ) {
			er = lz_wait(v->bvol, dseq);
		}
	}

	return er;
}

/*
 * What has been changed through this opening of the object, made sure
 * to be on the medium (design 7.3): fsync and fdatasync of the POSIX
 * layer, and a program that wants to know its writes are kept.
 */
EXPORT ER ts_syn_all( void )
{
	INT	i, n;
	ID	bvol;
	ER	er = E_OK, e;

	tk_loc_mtx(tsfs_mtxid, TMO_FEVR);
	n = tsfs_nvol;
	tk_unl_mtx(tsfs_mtxid);
	for ( i = 0; i < n; i++ ) {
		TSFSVOL	*v = tsfs_vol[i];

		bvol = ( v != NULL && v->used ) ? v->bvol : 0;
		if ( bvol > 0 ) {
			e = ts_jrnl_durable(bvol, ts_jrnl_next(bvol));
			if ( e < E_OK ) er = e;
		}
	}
	return er;
}

/* What has been committed on one volume, on the medium. A volume kept as files has nothing of its own */
EXPORT ER ts_syn_vol( ID vol )
{
	TSFSVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	return ( v->bvol > 0 ) ? ts_jrnl_durable(v->bvol, ts_jrnl_next(v->bvol)) : E_OK;
}

/* The machine going off: the volume left clean and read only (ts_finish_vol_blk) */
EXPORT ER ts_finish_vol( ID vol )
{
	TSFSVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	return ( v->bvol > 0 ) ? ts_finish_vol_blk(v->bvol) : E_OK;
}

EXPORT ER ts_syn_obj( ID od )
{
	TSFSOBJ	*o = od_of(od);
	UD	dseq;

	if ( o == NULL ) {
		return E_ID;
	}
	dseq = o->dseq;
	if ( o->vol->bvol <= 0 || dseq == 0 ) {
		return E_OK;
	}
	return ts_jrnl_durable(o->vol->bvol, dseq);
}

EXPORT ER ts_ref_obj( ID vol, CONST TS_UUID *uuid, T_ROBJ *pk_robj )
{
	TSFSVOL	*v = vol_of(vol);
	UB	*json = NULL;
	INT	len, i;
	UD	size;
	ER	er = E_OK;

	if ( v == NULL || uuid == NULL || pk_robj == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		UD	gen;

		if ( ic_get(v->bvol, uuid, IC_ROBJ, NULL, 0, NULL, pk_robj, NULL, NULL, 0, NULL) ) {
			return E_OK;
		}
		vol_rlock(v);
		gen = ts_obj_igen(v->bvol, uuid);
		er = ts_obj_ref(v->bvol, uuid, pk_robj);
		if ( er >= E_OK ) ic_put(v->bvol, uuid, gen, IC_ROBJ, NULL, 0, pk_robj, NULL, NULL, 0);
		vol_runlock(v);
		return er;
	}
	vol_lock(v);

	len = read_meta_all(v, uuid, 0, &json, NULL);
	if ( len < 0 ) {
		er = E_NOEXS;
	} else {
		pk_robj->uuid   = *uuid;
		pk_robj->refcnt = knl_json_get_num(json, len, "refCount", 0);
		pk_robj->flags  = 0;		/* the FAT store holds none */
		pk_robj->nrec = 0;
		pk_robj->size = 0;
		for ( i = 0; i < TSFS_MAX_REC; i++ ) {
			if ( rec_type(v, uuid, i, &size) < 0 ) break;
			pk_robj->nrec++;
			pk_robj->size += size;
		}
	}

	vol_unlock(v);
	if ( json != NULL ) Kfree(json);

	return er;
}

EXPORT ER ts_ref_nam( ID vol, CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize )
{
	UB	*json = NULL, *nm;
	INT	len;
	SZ	nl = 0;
	ER	er;

	if ( vol_of(vol) == NULL || uuid == NULL ) {
		return E_ID;
	}
	len = knl_tsfs_meta_all(vol, uuid, 0, &json, NULL);
	if ( len < 0 ) {
		return ( len == E_NOMEM ) ? E_NOMEM : E_NOEXS;
	}
	nm = json_str_dup(json, len, "name", &nl);
	er = ( nm == NULL && knl_json_find(json, len, "name") >= 0 && json[knl_json_find(json, len, "name")] == '"' )
	   ? E_NOMEM : name_put(nm, nl, buf, size, p_asize);
	if ( nm != NULL ) Kfree(nm);
	if ( json != NULL ) Kfree(json);
	return er;
}

/*
 * Objects in UUID order, which is creation order. 'from' continues a
 * listing after that UUID; NULL starts at the beginning.
 */
EXPORT ER ts_lst_obj( ID vol, CONST TS_UUID *from, TS_UUID *buf, INT n, INT *p_cnt )
{
	TSFSVOL		*v = vol_of(vol);
	T_DIRENT	*de;
	TS_UUID		u;
	INT		fd, got = 0, k, cnt;
	ER		er = E_OK;

	if ( v == NULL || buf == NULL || n <= 0 || p_cnt == NULL ) {
		return E_PAR;
	}
	if ( v->bvol > 0 ) {
		vol_rlock(v);
		er = ts_obj_list(v->bvol, from, buf, n, p_cnt);
		vol_runlock(v);
		return er;
	}
	de = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * 8);
	if ( de == NULL ) {
		return E_NOMEM;
	}
	vol_lock(v);

	fd = fs_open((CONST char *)v->root, O_RDONLY | O_DIRECTORY);
	if ( fd < 0 ) { er = E_NOEXS; goto exit; }

	while ( (cnt = fs_getdents(fd, de, 8)) > 0 ) {
		for ( k = 0; k < cnt; k++ ) {
			INT	l = 0;

			while ( de[k].name[l] != '\0' ) l++;
			/* only "{uuid}.json" names an object */
			if ( l != TS_UUID_STRLEN + 5 ) continue;
			if ( de[k].name[TS_UUID_STRLEN] != '.' ) continue;
			if ( ts_str_to_uuid((CONST char *)de[k].name, &u) < E_OK ) continue;
			if ( from != NULL && ts_uuid_cmp(&u, from) <= 0 ) continue;

			/* keep the list sorted while it is built */
			if ( got < n ) {
				buf[got++] = u;
			} else if ( ts_uuid_cmp(&u, &buf[got - 1]) >= 0 ) {
				continue;
			} else {
				buf[got - 1] = u;
			}
			for ( l = got - 1; l > 0 && ts_uuid_cmp(&buf[l - 1], &buf[l]) > 0; l-- ) {
				TS_UUID t = buf[l - 1];
				buf[l - 1] = buf[l];
				buf[l] = t;
			}
		}
	}
	fs_close(fd);
	*p_cnt = got;

    exit:
	vol_unlock(v);
	Kfree(de);

	return er;
}

/*
 * The count of links to an object moved by n, or set to n (to), read and
 * written in one hold of the volume's lock: on the FAT store the member
 * "refCount" of the metadata, which a text written whole cannot change
 * (meta_keep), so that nothing comes between the reading and the
 * writing. On the native store a hold (ts_obj_link, ts_obj_unlink) or
 * the count itself (ts_obj_set_ref).
 */
LOCAL ER count_once( ID vol, CONST TS_UUID *uuid, INT n, BOOL to )
{
	TSFSVOL	*v = vol_of(vol);
	UB	*json;
	INT	len, cur, cap = 0;
	ER	er = E_OK;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		vol_lock(v);
		er = to ? ts_obj_set_ref(v->bvol, uuid, n)
		   : ( n > 0 ) ? ts_obj_link(v->bvol, uuid) : ts_obj_unlink(v->bvol, uuid);
		er = vol_done(v, er);
		return er;
	}
	json = NULL;
	vol_lock(v);

	/* the metadata whole, with room for the count written longer */
	len = read_meta_all(v, uuid, 32, &json, &cap);
	if ( len < 0 ) { er = E_NOEXS; goto exit; }

	cur = to ? n : knl_json_get_num(json, len, "refCount", 0) + n;
	if ( cur < 0 ) { er = to ? E_PAR : E_OBJ; goto exit; }

	len = knl_json_set_num(json, len, cap, "refCount", cur);
	if ( len < 0 ) { er = E_SYS; goto exit; }

	er = ( write_meta(v, uuid, json, len) >= EX_OK ) ? E_OK : E_IO;

    exit:
	er = vol_done(v, er);
	if ( json != NULL ) Kfree(json);

	return er;
}

LOCAL ER count_put( ID vol, CONST TS_UUID *uuid, INT n, BOOL to )
{
	ER	er;

	ONCE_MORE(vol_of(vol), count_once(vol, uuid, n, to));
	return er;
}

EXPORT ER ts_lnk_obj( ID vol, CONST TS_UUID *uuid )
{
	return count_put(vol, uuid, 1, FALSE);
}

EXPORT ER ts_unl_obj( ID vol, CONST TS_UUID *uuid )
{
	return count_put(vol, uuid, -1, FALSE);
}

EXPORT ER knl_tsfs_set_ref( ID vol, CONST TS_UUID *uuid, INT cnt )
{
	return count_put(vol, uuid, cnt, TRUE);
}

/* ---------------------------------------------------------------- garbage */

/*
 * The garbage list and the collecting of it belong to the native store:
 * the FAT store has no list of its own, and would have to walk every
 * object to build one (design 11.9).
 */
EXPORT ER ts_lst_gc( ID vol, CONST TS_UUID *from, TS_UUID *buf, INT n, INT *p_cnt )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_rlock(v);
	er = ts_obj_gc_list(v->bvol, from, buf, n, p_cnt);
	vol_runlock(v);

	return er;
}

EXPORT ER ts_gc_obj( ID vol, CONST TS_UUID *uuid )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);
	er = ts_obj_gc_one(v->bvol, uuid);
	er = vol_done(v, er);
	gone_flush();

	return er;
}

EXPORT ER ts_gc_vol( ID vol, INT *p_cnt )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);
	er = ts_obj_gc_all(v->bvol, p_cnt);
	er = vol_done(v, er);
	gone_flush();

	return er;
}

/* ---------------------------------------------------------------- transactions */

/*
 * Within a transaction of the task's own (ts_own_trx) one more begins
 * nothing and its end ends nothing: its changes go into the outer one,
 * and are thrown away only with it.
 */
EXPORT ER ts_beg_trx( ID vol )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;			/* the FAT store has no log */
	}
	vol_lock(v);				/* another's transaction of its own ended first */
	if ( v->trx_tid == tk_get_tid() ) {
		v->trx_depth++;
		er = E_OK;
	} else {
		er = ts_obj_begin(v->bvol);
	}
	vol_wunlock(v);
	return er;
}

EXPORT ER ts_end_trx( ID vol, BOOL commit )
{
	TSFSVOL	*v = vol_of(vol);

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	if ( v->trx_tid == tk_get_tid() ) {
		if ( v->trx_depth <= 1 ) return E_OBJ;	/* its own is ended by ts_own_trx */
		v->trx_depth--;
		return E_OK;
	}

	return ts_obj_end(v->bvol, commit);
}

/*
 * A transaction of the calling task's own, begun or ended. Begun once
 * the volume's lock is taken whole -- after the transaction of another's
 * own and the writes past the lock -- and noted as the task's; the other
 * tasks' changes then wait for its end (vol_lock_of). Ended, it is
 * closed into the log's queue under the lock and made real as the task's
 * changes are, now or with knl_tsfs_lazy_begin later; those who wait are
 * told. E_BUSY when a transaction of a caller is open already.
 */
EXPORT ER ts_own_trx( ID vol, BOOL begin, BOOL commit )
{
	TSFSVOL	*v = vol_of(vol);
	ID	me = tk_get_tid();
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);
	if ( begin ) {
		er = ( v->trx_tid == me ) ? E_BUSY : ts_obj_begin(v->bvol);
		if ( er >= E_OK ) {
			tk_loc_mtx(v->mtxid, TMO_FEVR);
			v->trx_tid = me;
			v->trx_depth = 1;
			tk_unl_mtx(v->mtxid);
		}
		vol_wunlock(v);
		return er;
	}
	if ( v->trx_tid != me ) {
		vol_wunlock(v);
		return E_OBJ;			/* none of its own is open */
	}
	er = ts_obj_end_queued(v->bvol, commit);
	tk_loc_mtx(v->mtxid, TMO_FEVR);
	v->trx_tid = 0;
	v->trx_depth = 0;
	fly_tell(v);
	tk_unl_mtx(v->mtxid);
	return vol_done(v, er);
}

/* ---------------------------------------------------------------- metadata */

EXPORT ER ts_get_met( ID od, UB *json, SZ size, SZ *p_asize )
{
	TSFSOBJ	*o = od_of(od);
	INT	n;

	if ( o == NULL || json == NULL ) {
		return E_ID;
	}
	if ( o->vol->bvol > 0 ) {
		ER er;

		vol_rlock(o->vol);
		er = ts_obj_get_meta(o->vol->bvol, &o->uuid, json, size, p_asize);
		vol_runlock(o->vol);
		return er;
	}
	vol_lock(o->vol);
	n = read_meta(o->vol, &o->uuid, json, (INT)size);
	vol_unlock(o->vol);

	if ( n < 0 ) {
		return E_IO;
	}
	if ( p_asize != NULL ) *p_asize = n;

	return E_OK;
}

LOCAL INT native_meta_all( TSFSVOL *v, CONST TS_UUID *uuid, UB **p_buf, INT *p_cap );

LOCAL ER ts_set_met_once( ID od, CONST UB *json, SZ size )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL || json == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol > 0 ) {
		vol_lock(o->vol);
		er = ts_obj_set_meta(o->vol->bvol, &o->uuid, json, size);
		er = vol_done(o->vol, er);
		return er;
	}
	vol_lock(o->vol);
	er = write_meta_kept(o->vol, &o->uuid, json, (INT)size);
	er = vol_done(o->vol, er);

	return ( er >= EX_OK ) ? E_OK : E_IO;
}

EXPORT ER ts_set_met( ID od, CONST UB *json, SZ size )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_set_met_once(od, json, size));
	return er;
}

/*
 * The metadata of the object open as od changed in place in one hold of
 * the volume's lock (knl_tsfs_edit_meta, through a handle open to write):
 * read whole, given to fn, and what fn makes of it written back, so that
 * no change of the metadata comes between the reading and the writing.
 */
LOCAL ER ts_edit_met_once( ID od, TSFS_MEDIT fn, void *arg )
{
	TSFSOBJ	*o = od_of(od);
	UB	*j = NULL;
	INT	len, cap = 0;
	ER	er;

	if ( o == NULL || fn == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	vol_lock(o->vol);
	if ( o->vol->bvol > 0 ) {
		len = native_meta_all(o->vol, &o->uuid, &j, &cap);
	} else {
		len = read_meta_all(o->vol, &o->uuid, 0, &j, &cap);
		if ( len < 0 ) len = ( len == EX_NOMEM ) ? E_NOMEM : E_NOEXS;
	}
	if ( len >= 0 ) {
		len = fn(&j, len, &cap, arg);
	}
	if ( len < 0 ) {
		er = (ER)len;
	} else if ( o->vol->bvol > 0 ) {
		er = ts_obj_set_meta(o->vol->bvol, &o->uuid, j, (SZ)len);
	} else {
		er = ( write_meta_kept(o->vol, &o->uuid, j, len) >= EX_OK ) ? E_OK : E_IO;
	}
	er = vol_done(o->vol, er);
	if ( j != NULL ) Kfree(j);

	return er;
}

EXPORT ER ts_edit_met( ID od, TSFS_MEDIT fn, void *arg )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_edit_met_once(od, fn, arg));
	return er;
}

/* ---------------------------------------------------------------- the icon */

EXPORT ER ts_get_ico( ID od, UB *buf, SZ size, SZ *p_asize )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( size < 0 || ( size > 0 && buf == NULL ) ) {
		return E_PAR;
	}
	if ( o->vol->bvol > 0 ) {
		vol_rlock(o->vol);
		er = ts_obj_get_icon(o->vol->bvol, &o->uuid, buf, size, p_asize);
		vol_runlock(o->vol);
		return er;
	}
	vol_lock(o->vol);
	er = read_icon(o->vol, &o->uuid, buf, size, p_asize);
	er = vol_done(o->vol, er);
	return er;
}

LOCAL ER ts_set_ico_once( ID od, CONST UB *buf, SZ size )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( size < 0 || size > TSFS_ICON_MAX || ( size > 0 && buf == NULL ) ) {
		return E_PAR;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	vol_lock(o->vol);
	er = ( o->vol->bvol > 0 ) ? ts_obj_set_icon(o->vol->bvol, &o->uuid, buf, size)
				 : write_icon(o->vol, &o->uuid, buf, size);
	er = vol_done(o->vol, er);
	return er;
}

EXPORT ER ts_set_ico( ID od, CONST UB *buf, SZ size )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_set_ico_once(od, buf, size));
	return er;
}

/*
 * The flags of an object (design 11.5): editable, deletable, readable.
 * Only the native store holds them.
 */
EXPORT ER ts_set_flg_obj( ID od, UINT flags, UINT mask )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(o->vol);
	er = ts_obj_set_flags(o->vol->bvol, &o->uuid, flags, mask);
	er = vol_done(o->vol, er);

	return er;
}

LOCAL ER ts_set_nam_once( ID od, CONST UB *name )
{
	TSFSOBJ	*o = od_of(od);
	UB	*json;
	INT	len, cap = 0;
	ER	er = E_OK;

	if ( o == NULL || name == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol > 0 ) {
		vol_lock(o->vol);
		er = ts_obj_set_name(o->vol->bvol, &o->uuid, name);
		er = vol_done(o->vol, er);
		return er;
	}
	json = NULL;
	vol_lock(o->vol);

	/* the metadata whole, with room for the name written into it */
	len = read_meta_all(o->vol, &o->uuid, s_len((CONST char *)name) * 2 + 16, &json, &cap);
	if ( len < 0 ) { er = E_NOEXS; goto exit; }

	len = knl_json_set_str(json, len, cap, "name", name);
	if ( len < 0 ) { er = E_PAR; goto exit; }

	er = ( write_meta(o->vol, &o->uuid, json, len) >= EX_OK ) ? E_OK : E_IO;

    exit:
	er = vol_done(o->vol, er);
	if ( json != NULL ) Kfree(json);

	return er;
}

EXPORT ER ts_set_nam( ID od, CONST UB *name )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_set_nam_once(od, name));
	return er;
}

/* ---------------------------------------------------------------- records */

EXPORT ER ts_rea_rec( ID od, INT recno, D off, void *buf, SZ size, SZ *p_asize )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	t, fd, n;
	ER	er = E_OK;

	if ( o == NULL || buf == NULL || off < 0 ) {
		return E_ID;
	}
	er = kept_may_read(o);
	if ( er < E_OK ) {
		return er;
	}
	if ( o->vol->bvol > 0 ) {
		UD	lo = (UD)off, hi = ( size > 0 && lo + (UD)size > lo ) ? lo + (UD)size : ~(UD)0;

		/* bytes a write past the lock is putting down are read once it is done */
		for ( ;; ) {
			BOOL	busy;

			vol_rlock(o->vol);
			tk_loc_mtx(o->vol->mtxid, TMO_FEVR);
			busy = fly_meets(o->vol, &o->uuid, recno, lo, hi);
			tk_unl_mtx(o->vol->mtxid);
			if ( !busy ) break;
			vol_runlock(o->vol);
			fly_wait(o->vol, &o->uuid, recno, lo, hi);
		}
		er = ts_obj_rea_rec(o->vol->bvol, &o->uuid, recno, off,
				     buf, size, p_asize);
		vol_runlock(o->vol);
		if ( er >= E_OK && size > 0 ) o->rd = TRUE;
		return er;
	}
	vol_lock(o->vol);

	t = rec_type(o->vol, &o->uuid, recno, NULL);
	if ( t < 0 ) { er = E_NOEXS; goto exit; }
	if ( rec_path(o->vol, &o->uuid, recno, (UINT)t, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	fd = fs_open((CONST char *)path, O_RDONLY);
	if ( fd < 0 ) { er = E_IO; goto exit; }
	if ( fs_lseek(fd, off, SEEK_SET_) != off ) {
		fs_close(fd);
		er = E_PAR;
		goto exit;
	}
	n = piece_read(fd, buf, size);
	fs_close(fd);
	if ( n < 0 ) { er = E_IO; goto exit; }
	if ( p_asize != NULL ) *p_asize = n;

    exit:
	er = vol_done(o->vol, er);

	return er;
}

/* The size of a record on the native store, the volume locked */
LOCAL ER bvol_rec_size( CONST TSFSOBJ *o, INT recno, UD *p_size )
{
	T_RREC	*b;
	INT	cnt = 0;
	ER	er;

	if ( recno < 0 || recno >= TSFS_MAX_REC ) return E_PAR;
	b = (T_RREC *)Kmalloc(sizeof(T_RREC) * (SZ)( recno + 1 ));
	if ( b == NULL ) return E_NOMEM;
	er = ts_obj_lst_rec(o->vol->bvol, &o->uuid, b, recno + 1, &cnt);
	if ( er >= E_OK ) {
		if ( cnt > recno ) {
			*p_size = b[recno].size;
		} else {
			er = E_NOEXS;
		}
	}
	Kfree(b);
	return er;
}

/*
 * A write on the native store. A large write goes a piece at a time,
 * the volume let go between them, so that a reader of the same volume
 * waits for one piece's blocks to reach the device and not for the
 * whole write (an SD card writes 256KB in about 85ms, design 7.3). Each
 * piece is a change of its own; what the pieces changed goes to the
 * medium with the next batch of the log, or when the object is closed
 * or made sure of.
 *
 * With p_end, the write is after the record's end: the end is taken
 * under the lock of the first piece, and a write of more than one piece
 * lengthens the record to its whole size in that same hold, so that
 * another writer after the end, coming between the pieces, writes after
 * all of it. The end after the write in *p_end.
 */
LOCAL ER wri_pieces( TSFSOBJ *o, INT recno, D off, CONST void *buf, SZ size,
		     SZ *p_asize, UD *p_end )
{
	SZ	done = 0, n, got = 0;
	BOOL	again = FALSE, placed = ( p_end == NULL );
	ER	er = E_OK;

	do {
		void	*runs = NULL;
		INT	slot = -1;

		n = ( size - done > WRI_PIECE && !ts_obj_trx_open(o->vol->bvol) ) ? WRI_PIECE : size - done;
		vol_lock_of(o->vol, &o->uuid);
		er = E_OK;
		if ( !placed ) {
			UD	end = 0;

			er = bvol_rec_size(o, recno, &end);
			if ( er >= E_OK && n < size ) {
				er = ts_obj_trn_rec(o->vol->bvol, &o->uuid, recno, end + (UD)size);
			}
			if ( er >= E_OK ) {
				off = (D)end;
				placed = TRUE;
			}
		}
		if ( er >= E_OK ) {
			/* within what the record holds: the bytes after the lock is let go */
			er = ts_obj_wri_map(o->vol->bvol, &o->uuid, recno, (UD)( off + done ), n, &runs);
			if ( er >= E_OK ) {
				slot = fly_add(o->vol, &o->uuid, recno, (UD)( off + done ), (UD)( off + done ) + (UD)n);
				if ( slot < 0 ) {
					er = ts_obj_wri_runs(o->vol->bvol, runs, (UD)( off + done ),
							     (CONST UB *)buf + done, n);
					runs = NULL;
				}
			} else if ( er == E_NOSPT ) {
				er = ts_obj_wri_rec(o->vol->bvol, &o->uuid, recno, off + done,
						     (CONST UB *)buf + done, n, &got);
			}
		}
		er = vol_lazy(o, er);
		if ( runs != NULL ) {
			ER	e2;

			knl_klock_hold(1);		/* the slot is held as a lock is */
			e2 = ts_obj_wri_runs(o->vol->bvol, runs, (UD)( off + done ),
					     (CONST UB *)buf + done, n);
			fly_end(o->vol, slot);
			knl_klock_hold(-1);
			if ( er >= E_OK ) er = e2;
		}
		if ( !again && full_collect(o->vol, er) ) {
			again = TRUE;		/* the same piece, once, after the collection */
			er = E_OK;
			continue;
		}
		if ( er >= E_OK ) done += n;
	} while ( er >= E_OK && done < size );
	if ( er >= E_OK ) {
		if ( p_asize != NULL ) *p_asize = done;
		if ( p_end != NULL ) *p_end = (UD)off + (UD)done;
	}
	return er;
}

EXPORT ER ts_wri_rec( ID od, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	t, fd, n;
	ER	er = E_OK;

	if ( o == NULL || buf == NULL || off < 0 ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	er = kept_may_write(o);
	if ( er < E_OK ) {
		return er;
	}
	if ( o->vol->bvol > 0 ) {
		return wri_pieces(o, recno, off, buf, size, p_asize, NULL);
	}
	vol_lock(o->vol);

	t = rec_type(o->vol, &o->uuid, recno, NULL);
	if ( t < 0 ) { er = E_NOEXS; goto exit; }
	if ( rec_path(o->vol, &o->uuid, recno, (UINT)t, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	fd = fs_open((CONST char *)path, O_RDWR);
	if ( fd < 0 ) { er = E_IO; goto exit; }
	if ( fs_lseek(fd, off, SEEK_SET_) != off ) {
		fs_close(fd);
		er = E_PAR;
		goto exit;
	}
	n = fs_write(fd, buf, size);
	fs_close(fd);
	if ( n != (INT)size ) { er = FAT_SHORT(n); goto exit; }
	if ( p_asize != NULL ) *p_asize = n;

    exit:
	er = vol_done(o->vol, er);

	return er;
}

EXPORT ER ts_wre_rec( ID od, INT recno, CONST void *buf, SZ size, SZ *p_asize, UD *p_end )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	t, fd, n;
	UD	end = 0;
	ER	er = E_OK;

	if ( o == NULL || buf == NULL || size < 0 || p_end == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	er = kept_may_write(o);
	if ( er < E_OK ) {
		return er;
	}
	if ( o->vol->bvol > 0 ) {
		return wri_pieces(o, recno, 0, buf, size, p_asize, p_end);
	}
	vol_lock(o->vol);

	/* the FAT store: the end and the write in one hold of the volume */
	t = rec_type(o->vol, &o->uuid, recno, &end);
	if ( t < 0 ) { er = E_NOEXS; goto exit; }
	if ( rec_path(o->vol, &o->uuid, recno, (UINT)t, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	fd = fs_open((CONST char *)path, O_RDWR);
	if ( fd < 0 ) { er = E_IO; goto exit; }
	if ( fs_lseek(fd, (D)end, SEEK_SET_) != (D)end ) {
		fs_close(fd);
		er = E_PAR;
		goto exit;
	}
	n = fs_write(fd, buf, size);
	fs_close(fd);
	if ( n != (INT)size ) { er = FAT_SHORT(n); goto exit; }
	if ( p_asize != NULL ) *p_asize = n;
	*p_end = end + (UD)n;

    exit:
	er = vol_done(o->vol, er);

	return er;
}

LOCAL ER ts_rpl_rec_once( ID od, INT recno, CONST void *buf, SZ size )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	t, fd, n;
	ER	er;

	if ( o == NULL || ( buf == NULL && size > 0 ) || size < 0 ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol > 0 ) {
		vol_lock(o->vol);
		er = ts_obj_rpl_rec(o->vol->bvol, &o->uuid, recno, buf, size);
		er = vol_done(o->vol, er);
		return er;
	}
	er = kept_may_write(o);
	if ( er < E_OK ) {
		return er;
	}
	/*
	 * The FAT store: the bytes written and the file cut to them in one
	 * hold of the volume's lock, so that a reader never finds the new
	 * record's start followed by the old one's end.
	 */
	vol_lock(o->vol);
	t = rec_type(o->vol, &o->uuid, recno, NULL);
	if ( t < 0 ) { er = E_NOEXS; goto exit; }
	if ( rec_path(o->vol, &o->uuid, recno, (UINT)t, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	fd = fs_open((CONST char *)path, O_RDWR);
	if ( fd < 0 ) { er = E_IO; goto exit; }
	if ( size > 0 ) {
		n = fs_write(fd, buf, size);
		if ( n != (INT)size ) er = FAT_SHORT(n);
	}
	if ( er >= E_OK && fs_ftruncate(fd, (UD)size) < EX_OK ) er = E_IO;
	fs_close(fd);

    exit:
	return vol_done(o->vol, er);
}

EXPORT ER ts_rpl_rec( ID od, INT recno, CONST void *buf, SZ size )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_rpl_rec_once(od, recno, buf, size));
	return er;
}

/*
 * A part of an xmlTAD record changed in place, the link table with it
 * (ts_obj_pat_rec, design 7.3); on the medium when the call returns, as
 * a replacement is. E_NOSPT on the FAT store and wherever the native
 * store cannot: the caller writes the record whole.
 */
LOCAL ER ts_pat_rec_once( ID od, INT recno, UD expect, UD off, CONST void *buf, SZ size, BOOL end )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL || buf == NULL || size <= 0 ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(o->vol);
	er = ts_obj_pat_rec(o->vol->bvol, &o->uuid, recno, expect, off, buf, size, end);
	return vol_done(o->vol, er);
}

EXPORT ER ts_pat_rec( ID od, INT recno, UD expect, UD off, CONST void *buf, SZ size, BOOL end )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_pat_rec_once(od, recno, expect, off, buf, size, end));
	return er;
}

LOCAL ER ts_apd_rec_once( ID od, UINT rectype, INT *p_recno )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	n, fd;
	ER	er = E_OK;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( rectype > TSFS_REC_BIN ) {
		return E_PAR;
	}
	if ( o->vol->bvol > 0 ) {
		vol_lock(o->vol);
		er = ts_obj_apd_rec(o->vol->bvol, &o->uuid, rectype, p_recno);
		return vol_lazy(o, er);
	}
	vol_lock(o->vol);

	n = rec_count(o->vol, &o->uuid);
	if ( n >= TSFS_MAX_REC ) { er = E_LIMIT; goto exit; }

	if ( rec_path(o->vol, &o->uuid, n, rectype, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	fd = fs_open((CONST char *)path, O_WRONLY | O_CREAT | O_EXCL);
	if ( fd < 0 ) { er = E_IO; goto exit; }
	fs_close(fd);
	if ( p_recno != NULL ) *p_recno = n;

    exit:
	vol_unlock(o->vol);

	return er;
}

EXPORT ER ts_apd_rec( ID od, UINT rectype, INT *p_recno )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_apd_rec_once(od, rectype, p_recno));
	return er;
}

LOCAL ER ts_trn_rec_once( ID od, INT recno, UD newsize )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	t, fd;
	ER	er = E_OK;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	er = kept_may_write(o);
	if ( er < E_OK ) {
		return er;
	}
	if ( o->vol->bvol > 0 ) {
		vol_lock(o->vol);
		er = ts_obj_trn_rec(o->vol->bvol, &o->uuid, recno, newsize);
		return vol_lazy(o, er);
	}
	vol_lock(o->vol);

	t = rec_type(o->vol, &o->uuid, recno, NULL);
	if ( t < 0 ) { er = E_NOEXS; goto exit; }
	if ( rec_path(o->vol, &o->uuid, recno, (UINT)t, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	fd = fs_open((CONST char *)path, O_RDWR);
	if ( fd < 0 ) { er = E_IO; goto exit; }
	er = ( fs_ftruncate(fd, newsize) >= EX_OK ) ? E_OK : E_IO;
	fs_close(fd);

    exit:
	er = vol_done(o->vol, er);

	return er;
}

EXPORT ER ts_trn_rec( ID od, INT recno, UD newsize )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_trn_rec_once(od, recno, newsize));
	return er;
}

EXPORT ER ts_del_rec( ID od, INT recno )
{
	TSFSOBJ	*o = od_of(od);
	UB	path[TSFS_PATH_MAX];
	INT	t, n;
	ER	er = E_OK;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol > 0 ) {
		vol_lock(o->vol);
		er = ts_obj_del_rec(o->vol->bvol, &o->uuid, recno);
		return vol_lazy(o, er);
	}
	vol_lock(o->vol);

	n = rec_count(o->vol, &o->uuid);
	if ( recno != n - 1 ) {
		er = E_PAR;		/* only the last record may go */
		goto exit;
	}
	t = rec_type(o->vol, &o->uuid, recno, NULL);
	if ( t < 0 ) { er = E_NOEXS; goto exit; }
	if ( rec_path(o->vol, &o->uuid, recno, (UINT)t, path, sizeof(path)) < EX_OK ) {
		er = E_PAR;
		goto exit;
	}
	er = ( fs_unlink((CONST char *)path) >= EX_OK ) ? E_OK : E_IO;

    exit:
	er = vol_done(o->vol, er);

	return er;
}

EXPORT ER ts_lst_lnk( ID od, T_RLNK *buf, INT n, INT *p_cnt )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( o->vol->bvol <= 0 ) {
		return E_NOSPT;			/* FAT keeps no link table */
	}
	vol_rlock(o->vol);
	er = ts_obj_lst_lnk(o->vol->bvol, &o->uuid, buf, n, p_cnt);
	vol_runlock(o->vol);
	return er;
}

EXPORT ER ts_scr_vol( ID vol, BOOL data, UD *p_checked, UD *p_bad )
{
	TSFSVOL		*v = vol_of(vol);
	T_TSFSSCRUB	sc;
	ER		er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(v);			/* what is on the medium stays still meanwhile */
	er = ts_obj_scrub(v->bvol, data, &sc);
	er = vol_done(v, er);
	if ( er >= E_OK ) {
		if ( p_checked != NULL ) *p_checked = sc.checked;
		if ( p_bad != NULL ) *p_bad = sc.bad;
	}
	return er;
}

/*
 * The check of a native volume (ts/tsfsck.h): every writer kept away,
 * as for the patrol. A transaction a caller holds open across its calls
 * is waited for, since the check would see it half done and the repair
 * would join it.
 */
#define CHK_WAIT_MS	50
#define CHK_WAIT_TRIES	200

EXPORT ER ts_chk_vol( ID vol, UINT mode, T_TSFSCK *res, FP_TSFSCK fn, void *ctx )
{
	TSFSVOL	*v = vol_of(vol);
	INT	i;
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	for ( i = 0; ; i++ ) {
		vol_lock(v);
		if ( !ts_obj_trx_open(v->bvol) ) {
			break;
		}
		vol_unlock(v);
		if ( i >= CHK_WAIT_TRIES ) {
			return E_BUSY;
		}
		tk_dly_tsk(CHK_WAIT_MS);
	}
	er = ts_obj_check(v->bvol, mode, res, fn, ctx);
	er = vol_done(v, er);
	return er;
}

/* The calls on the order of the records, for the native store */
LOCAL TSFSOBJ *order_obj( ID od, ER *p_er )
{
	TSFSOBJ	*o = od_of(od);

	*p_er = E_OK;
	if ( o == NULL ) {
		*p_er = E_ID;
	} else if ( (o->omode & TFO_WRITE) == 0 ) {
		*p_er = E_OACV;
	} else if ( o->vol->bvol <= 0 ) {
		*p_er = E_NOSPT;
	}
	return ( *p_er < E_OK ) ? NULL : o;
}

LOCAL ER ts_ins_rec_once( ID od, INT pos, UINT rt, UINT sub, INT *p_pos )
{
	TSFSOBJ	*o;
	ER	er;

	o = order_obj(od, &er);
	if ( o != NULL ) {
		vol_lock(o->vol);
		er = ts_obj_ins_rec(o->vol->bvol, &o->uuid, pos, rt, sub, p_pos);
		er = vol_lazy(o, er);
	}
	return er;
}

EXPORT ER ts_ins_rec( ID od, INT pos, UINT rt, UINT sub, INT *p_pos )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_ins_rec_once(od, pos, rt, sub, p_pos));
	return er;
}

EXPORT ER ts_mov_rec( ID od, INT from, INT to )
{
	TSFSOBJ	*o;
	ER	er;

	o = order_obj(od, &er);
	if ( o != NULL ) {
		vol_lock(o->vol);
		er = ts_obj_mov_rec(o->vol->bvol, &o->uuid, from, to);
		er = vol_lazy(o, er);
	}
	return er;
}

EXPORT ER ts_set_rtp( ID od, INT recno, UINT rt, UINT sub )
{
	TSFSOBJ	*o;
	ER	er;

	o = order_obj(od, &er);
	if ( o != NULL ) {
		vol_lock(o->vol);
		er = ts_obj_set_rtp(o->vol->bvol, &o->uuid, recno, rt, sub);
		er = vol_lazy(o, er);
	}
	return er;
}

EXPORT ER ts_lst_rec( ID od, T_RREC *buf, INT n, INT *p_cnt )
{
	TSFSOBJ	*o = od_of(od);
	INT	i, got = 0;
	UD	size;

	if ( o == NULL || p_cnt == NULL || n < 0 || ( buf == NULL ) != ( n == 0 ) ) {
		return E_PAR;
	}
	if ( o->vol->bvol > 0 ) {
		ER er;

		/* with buf NULL and n 0, how many there are */
		vol_rlock(o->vol);
		er = ts_obj_lst_rec(o->vol->bvol, &o->uuid, buf, n, p_cnt);
		vol_runlock(o->vol);
		return er;
	}
	vol_lock(o->vol);
	if ( buf == NULL ) {
		*p_cnt = rec_count(o->vol, &o->uuid);
		vol_unlock(o->vol);
		return E_OK;
	}

	for ( i = 0; i < TSFS_MAX_REC && got < n; i++ ) {
		INT t = rec_type(o->vol, &o->uuid, i, &size);

		if ( t < 0 ) break;
		buf[got].recno   = i;
		buf[got].rectype = (UINT)t;
		buf[got].size    = size;
		buf[got].rt      = ( t == TSFS_REC_XTAD ) ? 1 : 15;
		buf[got].sub     = 0;
		got++;
	}
	*p_cnt = got;

	vol_unlock(o->vol);

	return E_OK;
}

/* ---------------------------------------------------------------- resources */

/*
 * Resources by an open object: the native store only. On the FAT store
 * they are the files "{uuid}_N_M.{ext}", reached by name through the
 * calls for the object layer (knl_tsfs_res_*); the icon through
 * ts_get_ico/ts_set_ico on either.
 */
EXPORT ER ts_rea_res( ID od, INT recno, INT resno, void *buf, SZ size,
		      SZ *p_asize, UB *ext )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( o->vol->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_rlock(o->vol);
	er = ts_obj_rea_res(o->vol->bvol, &o->uuid, recno, resno, buf, size,
			    p_asize, ext);
	vol_runlock(o->vol);

	return er;
}

LOCAL ER ts_wri_res_once( ID od, INT recno, INT resno, CONST UB *ext,
		      CONST void *buf, SZ size )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(o->vol);
	er = ts_obj_wri_res(o->vol->bvol, &o->uuid, recno, resno, ext, buf, size);
	er = vol_done(o->vol, er);

	return er;
}

EXPORT ER ts_wri_res( ID od, INT recno, INT resno, CONST UB *ext, CONST void *buf, SZ size )
{
	ER	er;

	ONCE_MORE(od_vol(od), ts_wri_res_once(od, recno, resno, ext, buf, size));
	return er;
}

EXPORT ER ts_del_res( ID od, INT recno, INT resno )
{
	TSFSOBJ	*o = od_of(od);
	ER	er;

	if ( o == NULL ) {
		return E_ID;
	}
	if ( (o->omode & TFO_WRITE) == 0 ) {
		return E_OACV;
	}
	if ( o->vol->bvol <= 0 ) {
		return E_NOSPT;
	}
	vol_lock(o->vol);
	er = ts_obj_del_res(o->vol->bvol, &o->uuid, recno, resno);
	er = vol_done(o->vol, er);

	return er;
}

/* ---------------------------------------------------------------- for the object layer */

/*
 * Whether an object is on the volume, and its metadata read or written
 * without an open object: the file manager of the object layer
 * (design 18.6) asks for these to find which volume an object is on
 * and what protection it has, before anything is opened.
 */
/*
 * Resources on the FAT store: files beside the records, named by the
 * UUID and what follows it ("_0_1.png", ".ico"), as a TADjs Desktop
 * names them. The name has been checked by the caller not to be a
 * record or the metadata.
 */
/* ---------------------------------------------------------------- resources on a native volume */

/*
 * A resource's name as the native store keys it: a record number, a
 * number and the extension. "_2_1.png" is (2, 1, "png"); ".ico" is the
 * icon's, (TSFSO_ICON_REC, 0, "ico"); a name whose second part is not a
 * number, "_0_bgm.mp3", keeps that part whole as its extension under a
 * number made from it, below 0 so it meets no numbered one.
 */
LOCAL ER res_key( CONST UB *name, INT *p_rec, INT *p_res, CONST UB **p_ext )
{
	CONST UB *rest;
	INT	i, k, rec = 0, res = 0;

	if ( name[0] == '.' ) {
		/* the icon, and nothing else is named so */
		if ( !( name[1] == 'i' && name[2] == 'c' && name[3] == 'o' && name[4] == 0 ) ) {
			return E_PAR;
		}
		rest = name + 1;
		rec = TSFSO_ICON_REC;
	} else if ( name[0] == '_' ) {
		for ( i = 1; name[i] >= '0' && name[i] <= '9'; i++ ) {
			rec = rec * 10 + ( name[i] - '0' );
		}
		if ( i == 1 || name[i] != '_' ) {
			return E_PAR;
		}
		i++;
		for ( k = i; name[k] >= '0' && name[k] <= '9'; k++ ) {
			res = res * 10 + ( name[k] - '0' );
		}
		if ( k > i && name[k] == '.' ) {
			rest = name + k + 1;
		} else {
			UW	h = 2166136261U;

			for ( k = i; name[k] != 0; k++ ) {
				h = ( h ^ name[k] ) * 16777619U;
			}
			res = -2 - (INT)( h & 0x3FFFFFFF );
			rest = name + i;
		}
	} else {
		return E_PAR;
	}
	for ( k = 0; rest[k] != 0; k++ ) {
		if ( k >= TSFSO_EXT_MAX ) {
			return E_PAR;			/* longer than any volume keeps */
		}
	}
	*p_rec = rec;
	*p_res = res;
	*p_ext = rest;				/* what the volume takes, the store decides */
	return E_OK;
}

/* And back: the name a native resource is listed by, its extension `ext` */
LOCAL INT res_name( CONST T_TSFSRES *r, CONST UB *ext, UB *out, INT max )
{
	INT	n;

	if ( r->recno == TSFSO_ICON_REC ) {
		n = s_put(out, 0, max, ".");
	} else {
		n = s_put(out, 0, max, "_");
		n = s_put_num(out, n, max, r->recno);
		n = s_put(out, n, max, "_");
		if ( r->resno >= 0 ) {
			n = s_put_num(out, n, max, r->resno);
			n = s_put(out, n, max, ".");
		}
	}
	return s_put(out, n, max, (CONST char *)ext);
}

LOCAL ER nres_rea( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *name, D off,
		   void *buf, SZ size, SZ *p_asize )
{
	CONST UB *ext;
	INT	rec, res;
	ER	er = res_key(name, &rec, &res, &ext);

	if ( er < E_OK ) return er;
	vol_rlock(v);
	er = ts_obj_rea_res_at(v->bvol, uuid, rec, res, off, buf, size, p_asize, NULL);
	vol_runlock(v);
	return er;
}

LOCAL ER nres_wri( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *name, CONST void *buf, SZ size )
{
	CONST UB *ext;
	INT	rec, res;
	ER	er = res_key(name, &rec, &res, &ext);

	if ( er < E_OK ) return er;
	vol_lock(v);
	er = ts_obj_wri_res(v->bvol, uuid, rec, res, ext, buf, size);
	er = vol_done(v, er);
	return er;
}

LOCAL ER nres_del( TSFSVOL *v, CONST TS_UUID *uuid, CONST UB *name )
{
	CONST UB *ext;
	INT	rec, res;
	ER	er = res_key(name, &rec, &res, &ext);

	if ( er < E_OK ) return er;
	vol_lock(v);
	er = ts_obj_del_res(v->bvol, uuid, rec, res);
	er = vol_done(v, er);
	return er;
}

/*
 * The names of a native object's resources, one after another, each
 * ending in 0, as many as fit; with buf NULL, how many there are, and
 * the answer is the bytes all of them take.
 */
LOCAL ER nres_lst( TSFSVOL *v, CONST TS_UUID *uuid, UB *buf, SZ size, INT *p_cnt )
{
	T_TSFSRES	*r = NULL;
	UB		*nm, *ext = NULL;
	INT		n = 0, i, got = 0, k;
	SZ		at = 0, all = 0, xl;
	ER		er;

	nm = (UB *)Kmalloc(TSFSO_EXT_MAX + 64);
	ext = (UB *)Kmalloc(TSFSO_EXT_MAX + 1);
	if ( nm == NULL || ext == NULL ) {
		er = E_NOMEM;
		goto exit;
	}
	vol_rlock(v);
	er = ts_obj_lst_res(v->bvol, uuid, NULL, 0, &n);
	if ( er >= E_OK && n > 0 ) {
		r = (T_TSFSRES *)Kmalloc(sizeof(T_TSFSRES) * (SZ)n);
		er = ( r == NULL ) ? E_NOMEM : ts_obj_lst_res(v->bvol, uuid, r, n, &n);
	}
	for ( i = 0; er >= E_OK && i < n; i++ ) {
		if ( r[i].extlen < TSFSO_EXT_LEN ) {
			knl_memcpy(ext, r[i].ext, TSFSO_EXT_LEN);
		} else if ( ts_obj_res_ext(v->bvol, uuid, r[i].recno, r[i].resno, ext,
					   TSFSO_EXT_MAX + 1, &xl) < E_OK ) {
			continue;		/* gone meanwhile */
		}
		k = res_name(&r[i], ext, nm, TSFSO_EXT_MAX + 64);
		all += k + 1;
		if ( buf == NULL ) {
			got++;			/* only how many there are */
		} else if ( at + k + 1 <= size ) {
			knl_memcpy(buf + at, nm, k + 1);
			at += k + 1;
			got++;
		}
	}
	vol_runlock(v);
	if ( er >= E_OK && p_cnt != NULL ) {
		*p_cnt = got;
	}
	if ( er >= E_OK && buf == NULL ) er = (ER)all;

    exit:
	if ( r != NULL ) Kfree(r);
	if ( nm != NULL ) Kfree(nm);
	if ( ext != NULL ) Kfree(ext);
	return er;
}

EXPORT ER knl_tsfs_res_rea( ID vol, CONST TS_UUID *uuid, CONST UB *name, D off,
			   void *buf, SZ size, SZ *p_asize )
{
	TSFSVOL	*v = vol_of(vol);
	UB	path[TSFS_PATH_MAX];
	INT	fd, n;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		return nres_rea(v, uuid, name, off, buf, size, p_asize);
	}
	if ( obj_path(v, uuid, (CONST char *)name, path, sizeof(path)) < EX_OK ) {
		return E_PAR;
	}
	fd = fs_open((CONST char *)path, O_RDONLY);
	if ( fd < 0 ) {
		return E_NOEXS;
	}
	if ( fs_lseek(fd, off, SEEK_SET_) != off ) {
		fs_close(fd);
		return E_PAR;
	}
	n = piece_read(fd, buf, size);
	fs_close(fd);
	if ( n < 0 ) {
		return E_IO;
	}
	if ( p_asize != NULL ) *p_asize = n;

	return E_OK;
}

LOCAL ER knl_tsfs_res_wri_once( ID vol, CONST TS_UUID *uuid, CONST UB *name,
			   CONST void *buf, SZ size )
{
	TSFSVOL	*v = vol_of(vol);
	UB	path[TSFS_PATH_MAX];
	INT	fd, n;
	SZ	done = 0;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		return nres_wri(v, uuid, name, buf, size);
	}
	if ( obj_path(v, uuid, (CONST char *)name, path, sizeof(path)) < EX_OK ) {
		return E_PAR;
	}
	fd = fs_open((CONST char *)path, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) {
		return E_IO;
	}
	n = fs_write(fd, buf, size);
	fs_close(fd);
	done = ( n > 0 ) ? n : 0;

	return ( done == size ) ? E_OK : FAT_SHORT(n);
}

EXPORT ER knl_tsfs_res_wri( ID vol, CONST TS_UUID *uuid, CONST UB *name, CONST void *buf, SZ size )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_res_wri_once(vol, uuid, name, buf, size));
	return er;
}

EXPORT ER knl_tsfs_res_del( ID vol, CONST TS_UUID *uuid, CONST UB *name )
{
	TSFSVOL	*v = vol_of(vol);
	UB	path[TSFS_PATH_MAX];

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		return nres_del(v, uuid, name);
	}
	if ( obj_path(v, uuid, (CONST char *)name, path, sizeof(path)) < EX_OK ) {
		return E_PAR;
	}
	return ( fs_unlink((CONST char *)path) >= EX_OK ) ? E_OK : E_NOEXS;
}

/* Whether a file of the directory is one of the object's resources */
LOCAL BOOL res_file( CONST UB *nm, CONST char *us, CONST UB **p_rest )
{
	INT	k;
	CONST UB *r;

	for ( k = 0; k < TS_UUID_STRLEN; k++ ) {
		UB	a = nm[k], b = (UB)us[k];

		if ( a >= 'A' && a <= 'Z' ) a = (UB)( a - 'A' + 'a' );	/* the names do not keep case */
		if ( a != b ) return FALSE;
	}
	r = nm + TS_UUID_STRLEN;
	if ( r[0] != '_' && r[0] != '.' ) return FALSE;
	if ( r[0] == '.' && r[1] == 'j' && r[2] == 's' && r[3] == 'o' && r[4] == 'n' && r[5] == 0 ) {
		return FALSE;
	}
	if ( r[0] == '_' ) {
		for ( k = 1; r[k] >= '0' && r[k] <= '9'; k++ ) ;
		if ( k > 1 && r[k] == '.'
		  && ( ( r[k + 1] == 'x' && r[k + 2] == 't' && r[k + 3] == 'a' && r[k + 4] == 'd' && r[k + 5] == 0 )
		    || ( r[k + 1] == 'b' && r[k + 2] == 'i' && r[k + 3] == 'n' && r[k + 4] == 0 ) ) ) {
			return FALSE;		/* a record */
		}
	}
	*p_rest = r;
	return TRUE;
}

/* The object's resources, their names one after another, each ending in 0 */
EXPORT ER knl_tsfs_res_lst( ID vol, CONST TS_UUID *uuid, UB *buf, SZ size, INT *p_cnt )
{
	TSFSVOL		*v = vol_of(vol);
	T_DIRENT	*de;
	char		us[TS_UUID_STRLEN + 1];
	INT		fd, cnt, i, got = 0;
	SZ		at = 0, all = 0;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		return nres_lst(v, uuid, buf, size, p_cnt);
	}
	if ( ts_uuid_to_str(uuid, us, sizeof(us)) < E_OK ) {
		return E_PAR;
	}
	de = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) * 8);
	if ( de == NULL ) {
		return E_NOMEM;
	}
	fd = fs_open((CONST char *)v->root, O_RDONLY | O_DIRECTORY);
	if ( fd < 0 ) {
		Kfree(de);
		return E_IO;
	}
	while ( ( cnt = fs_getdents(fd, de, 8) ) > 0 ) {
		for ( i = 0; i < cnt; i++ ) {
			CONST UB	*rest;
			INT		k;

			if ( !res_file(de[i].name, us, &rest) ) continue;
			for ( k = 0; rest[k] != 0; k++ ) ;
			all += k + 1;
			if ( buf == NULL ) {
				got++;		/* only how many there are */
			} else if ( at + k + 1 <= size ) {
				knl_memcpy(buf + at, rest, k + 1);
				at += k + 1;
				got++;
			}
		}
	}
	fs_close(fd);
	Kfree(de);
	if ( p_cnt != NULL ) *p_cnt = got;

	return ( buf == NULL ) ? (ER)all : E_OK;
}

/*
 * An object made with an identity given rather than a new one: an
 * object the system knows by a fixed UUID.
 */
LOCAL ER knl_tsfs_cre_as_once( ID vol, CONST TS_UUID *uuid, CONST UB *json, INT len )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL || json == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		vol_lock(v);
		er = ts_obj_create_as(v->bvol, uuid, json, len);
		er = vol_done(v, er);
		return er;
	}
	if ( knl_tsfs_exists(vol, uuid) >= E_OK ) {
		return E_OBJ;
	}
	vol_lock(v);
	er = ( write_meta(v, uuid, json, len) >= EX_OK ) ? E_OK : E_IO;
	er = vol_done(v, er);

	return er;
}

EXPORT ER knl_tsfs_cre_as( ID vol, CONST TS_UUID *uuid, CONST UB *json, INT len )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_cre_as_once(vol, uuid, json, len));
	return er;
}

EXPORT ER knl_tsfs_exists( ID vol, CONST TS_UUID *uuid )
{
	TSFSVOL	*v = vol_of(vol);
	UB	path[TSFS_PATH_MAX];
	T_FSTAT	st;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		UD	gen;

		if ( ic_get(v->bvol, uuid, IC_EXISTS, NULL, 0, NULL, NULL, NULL, NULL, 0, NULL) ) return E_OK;
		gen = ts_obj_igen(v->bvol, uuid);	/* before: its index entry gone meanwhile moves it on */
		if ( ts_obj_exists(v->bvol, uuid) < E_OK ) return E_NOEXS;
		ic_put(v->bvol, uuid, gen, IC_EXISTS, NULL, 0, NULL, NULL, NULL, 0);
		return E_OK;
	}
	if ( obj_path(v, uuid, ".json", path, sizeof(path)) < EX_OK ) {
		return E_PAR;
	}
	return ( fs_stat((CONST char *)path, &st) >= EX_OK ) ? E_OK : E_NOEXS;
}

EXPORT ER knl_tsfs_get_meta( ID vol, CONST TS_UUID *uuid, UB *buf, INT max, INT *p_len )
{
	TSFSVOL	*v = vol_of(vol);
	INT	n;
	ER	er = E_OK;

	if ( v == NULL || uuid == NULL || buf == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 && ic_get(v->bvol, uuid, IC_META, buf, max, &n, NULL, NULL, NULL, 0, NULL) ) {
		if ( p_len != NULL ) *p_len = n;
		return E_OK;
	}
	vol_rlock(v);
	if ( v->bvol > 0 ) {
		SZ	asize = 0;
		UD	gen = ts_obj_igen(v->bvol, uuid);

		er = ts_obj_get_meta(v->bvol, uuid, buf, (SZ)max, &asize);
		n = (INT)asize;
		/* kept only when it is whole: what fills buf may go on past it */
		if ( er >= E_OK && n < max ) ic_put(v->bvol, uuid, gen, IC_META, buf, n, NULL, NULL, NULL, 0);
	} else {
		n = read_meta(v, uuid, buf, max);
		if ( n < 0 ) er = E_NOEXS;
	}
	vol_runlock(v);
	if ( er >= E_OK && p_len != NULL ) {
		*p_len = n;
	}
	return er;
}

EXPORT ER knl_tsfs_get_icon( ID vol, CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( size < 0 || ( size > 0 && buf == NULL ) ) {
		return E_PAR;
	}
	vol_rlock(v);
	er = ( v->bvol > 0 ) ? ts_obj_get_icon(v->bvol, uuid, buf, size, p_asize)
			     : read_icon(v, uuid, buf, size, p_asize);
	vol_runlock(v);
	return er;
}

LOCAL ER knl_tsfs_set_icon_once( ID vol, CONST TS_UUID *uuid, CONST UB *buf, SZ size )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( size < 0 || size > TSFS_ICON_MAX || ( size > 0 && buf == NULL ) ) {
		return E_PAR;
	}
	vol_lock(v);
	er = ( v->bvol > 0 ) ? ts_obj_set_icon(v->bvol, uuid, buf, size)
			     : write_icon(v, uuid, buf, size);
	er = vol_done(v, er);
	return er;
}

EXPORT ER knl_tsfs_set_icon( ID vol, CONST TS_UUID *uuid, CONST UB *buf, SZ size )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_set_icon_once(vol, uuid, buf, size));
	return er;
}

/*
 * An object made with its metadata and its icon: under the identity
 * given, or a new one when `as` is NULL. On the native store both go in
 * the one transaction.
 */
LOCAL ER knl_tsfs_cre_icon_once( ID vol, CONST TS_UUID *as, CONST UB *json, INT len,
			    CONST UB *icon, SZ iconlen, TS_UUID *p_uuid )
{
	TSFSVOL	*v = vol_of(vol);
	TS_UUID	uuid;
	ER	er;

	if ( v == NULL ) {
		return E_ID;
	}
	if ( iconlen < 0 || iconlen > TSFS_ICON_MAX || ( iconlen > 0 && icon == NULL ) ) {
		return E_PAR;
	}
	if ( v->bvol > 0 ) {
		vol_lock(v);
		er = ts_obj_create_icon(v->bvol, as, json, len, icon, iconlen, p_uuid);
		er = vol_done(v, er);
		return er;
	}
	if ( as != NULL ) {
		uuid = *as;
		er = knl_tsfs_cre_as(vol, &uuid, json, len);
	} else {
		T_COBJ	c;

		knl_memset(&c, 0, sizeof(c));
		c.json = json;
		c.jsonsz = len;
		er = ts_cre_obj(vol, &c, &uuid);
	}
	if ( er >= E_OK && iconlen > 0 ) {
		vol_lock(v);
		er = write_icon(v, &uuid, icon, iconlen);
		er = vol_done(v, er);
	}
	if ( er >= E_OK && p_uuid != NULL ) {
		*p_uuid = uuid;
	}
	return er;
}

EXPORT ER knl_tsfs_cre_icon( ID vol, CONST TS_UUID *as, CONST UB *json, INT len, CONST UB *icon, SZ iconlen, TS_UUID *p_uuid )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_cre_icon_once(vol, as, json, len, icon, iconlen, p_uuid));
	return er;
}

LOCAL ER knl_tsfs_set_meta_once( ID vol, CONST TS_UUID *uuid, CONST UB *buf, INT len )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL || buf == NULL ) {
		return E_ID;
	}
	vol_lock(v);
	if ( v->bvol > 0 ) {
		er = ts_obj_set_meta(v->bvol, uuid, buf, (SZ)len);
		/* no key closes after it: links in its applist's data are counted now (design 11.35.3) */
		if ( er >= E_OK ) (void)ts_obj_relink(v->bvol, uuid);
	} else {
		er = ( write_meta_kept(v, uuid, buf, len) >= EX_OK ) ? E_OK : E_IO;
	}
	er = vol_done(v, er);

	return er;
}

EXPORT ER knl_tsfs_set_meta( ID vol, CONST TS_UUID *uuid, CONST UB *buf, INT len )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_set_meta_once(vol, uuid, buf, len));
	return er;
}

/*
 * The native store's metadata read whole under the volume's lock, into a
 * buffer of its own with a nought after the text: read again in twice the
 * room while it fills the room. Its length, or an error.
 */
LOCAL INT native_meta_all( TSFSVOL *v, CONST TS_UUID *uuid, UB **p_buf, INT *p_cap )
{
	UB	*b;
	SZ	asz;
	INT	room = 4096;
	ER	er;

	for ( ;; ) {
		b = (UB *)Kmalloc((SZ)room + 1);
		if ( b == NULL ) return E_NOMEM;
		asz = 0;
		er = ts_obj_get_meta(v->bvol, uuid, b, (SZ)room, &asz);
		if ( er < E_OK ) {
			Kfree(b);
			return er;
		}
		if ( asz < (SZ)room ) break;
		Kfree(b);
		if ( room >= 0x3FFFFFFF / 2 ) return E_NOMEM;
		room *= 2;
	}
	b[asz] = 0;
	*p_buf = b;
	*p_cap = room;
	return (INT)asz;
}

LOCAL ER knl_tsfs_edit_meta_once( ID vol, CONST TS_UUID *uuid, TSFS_MEDIT fn, void *arg )
{
	TSFSVOL	*v = vol_of(vol);
	UB	*j = NULL;
	INT	len, cap = 0;
	ER	er = E_OK;

	if ( v == NULL || uuid == NULL || fn == NULL ) {
		return E_ID;
	}
	vol_lock(v);
	if ( v->bvol > 0 ) {
		len = native_meta_all(v, uuid, &j, &cap);
	} else {
		len = read_meta_all(v, uuid, 0, &j, &cap);
		if ( len < 0 ) len = ( len == EX_NOMEM ) ? E_NOMEM : E_NOEXS;
	}
	if ( len >= 0 ) {
		len = fn(&j, len, &cap, arg);
	}
	if ( len < 0 ) {
		er = (ER)len;
	} else if ( v->bvol > 0 ) {
		/* the store leaves out the members it keeps in the object block */
		er = ts_obj_set_meta(v->bvol, uuid, j, (SZ)len);
		if ( er >= E_OK ) (void)ts_obj_relink(v->bvol, uuid);
	} else {
		er = ( write_meta_kept(v, uuid, j, len) >= EX_OK ) ? E_OK : E_IO;
	}
	er = vol_done(v, er);
	if ( j != NULL ) Kfree(j);

	return er;
}

EXPORT ER knl_tsfs_edit_meta( ID vol, CONST TS_UUID *uuid, TSFS_MEDIT fn, void *arg )
{
	ER	er;

	ONCE_MORE(vol_of(vol), knl_tsfs_edit_meta_once(vol, uuid, fn, arg));
	return er;
}

EXPORT ER knl_tsfs_set_flags( ID vol, CONST TS_UUID *uuid, UINT flags, UINT mask )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er = E_OK;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	vol_lock(v);
	if ( v->bvol > 0 ) {
		er = ts_obj_set_flags(v->bvol, uuid, flags, mask);
	}
	er = vol_done(v, er);

	return er;
}

/* ---------------------------------------------------------------- times */

/*
 * "2026-09-26T00:00:00Z", a fraction of the second allowed, as seconds
 * since 1985-01-01 UTC and the nanoseconds: FALSE when it is not one
 */
LOCAL BOOL iso_ts( CONST UB *s, T_TSFSTS *t )
{
	D	v[6], y, m, d, era, yoe, doy, doe, days;
	UW	ns = 0, scale = 100000000;
	INT	i, k = 0;

	for ( i = 0; i < 6; i++ ) {
		INT	dig = 0;

		v[i] = 0;
		while ( s[k] >= '0' && s[k] <= '9' ) {
			v[i] = v[i] * 10 + ( s[k++] - '0' );
			dig++;
		}
		if ( dig == 0 || ( i < 5 && s[k++] == 0 ) ) return FALSE;
	}
	if ( s[k] == '.' ) {
		for ( k++; s[k] >= '0' && s[k] <= '9'; k++ ) {
			ns += (UW)( s[k] - '0' ) * scale;
			scale /= 10;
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
	t->sec = days * 86400 + v[3] * 3600 + v[4] * 60 + v[5] - 473385600LL;
	t->nsec = ns;
	t->resv = 0;
	return TRUE;
}

/* The FAT store's: the dates of the metadata, its file's time as the change */
LOCAL ER fat_get_tim( TSFSVOL *v, ID vol, CONST TS_UUID *uuid, T_TSFSTIM *pk )
{
	UB	*meta = NULL, d[48], path[TSFS_PATH_MAX];
	T_JSON	root;
	T_FSTAT	st;
	INT	len;

	knl_memset(pk, 0, sizeof(*pk));
	len = knl_tsfs_meta_all(vol, uuid, 0, &meta, NULL);
	if ( len < 0 ) {
		return (ER)len;
	}
	if ( js_parse(meta, len, &root) >= E_OK ) {
		if ( js_get_str(&root, "makeDate", d, sizeof(d)) > 0 ) (void)iso_ts(d, &pk->made);
		if ( js_get_str(&root, "updateDate", d, sizeof(d)) > 0 ) (void)iso_ts(d, &pk->updated);
		if ( js_get_str(&root, "accessDate", d, sizeof(d)) > 0 ) (void)iso_ts(d, &pk->read);
	}
	Kfree(meta);
	pk->changed = pk->updated;
	if ( obj_path(v, uuid, ".json", path, sizeof(path)) >= EX_OK
	  && fs_stat((CONST char *)path, &st) >= EX_OK ) {
		pk->changed.sec = (D)st.mtime;
		pk->changed.nsec = 0;
	}
	return E_OK;
}

EXPORT ER knl_tsfs_get_tim( ID vol, CONST TS_UUID *uuid, T_TSFSTIM *pk )
{
	TSFSVOL	*v = vol_of(vol);
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( pk == NULL ) {
		return E_PAR;
	}
	if ( v->bvol <= 0 ) {
		return fat_get_tim(v, vol, uuid, pk);
	}
	if ( ic_get(v->bvol, uuid, IC_TIM, NULL, 0, NULL, NULL, pk, NULL, 0, NULL) ) {
		return E_OK;
	}
	vol_rlock(v);
	{
		UD	gen = ts_obj_igen(v->bvol, uuid);

		er = ts_obj_get_tim(v->bvol, uuid, pk);
		if ( er >= E_OK ) ic_put(v->bvol, uuid, gen, IC_TIM, NULL, 0, NULL, pk, NULL, 0);
	}
	vol_runlock(v);
	return er;
}

/*
 * The records of an object by its UUID, as ts_lst_rec lists those of an
 * open one, without opening it: at most n into buf, *p_cnt how many
 * there are. A native volume's are kept (the inode cache).
 */
EXPORT ER knl_tsfs_lst_rec_of( ID vol, CONST TS_UUID *uuid, T_RREC *buf, INT n, INT *p_cnt )
{
	TSFSVOL	*v = vol_of(vol);
	T_RREC	r[IC_RECS + 1];		/* one more: a list that fills it is not whole */
	INT	got = 0, k;
	UD	gen;
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( p_cnt == NULL || n < 0 || ( buf == NULL ) != ( n == 0 ) ) {
		return E_PAR;
	}
	if ( v->bvol <= 0 ) {
		return E_NOSPT;
	}
	if ( ic_get(v->bvol, uuid, IC_REC, NULL, 0, NULL, NULL, NULL, buf, n, p_cnt) ) {
		return E_OK;
	}
	vol_rlock(v);
	gen = ts_obj_igen(v->bvol, uuid);
	er = ts_obj_lst_rec(v->bvol, uuid, r, IC_RECS + 1, &got);
	if ( er >= E_OK && got <= IC_RECS ) {
		ic_put(v->bvol, uuid, gen, IC_REC, NULL, 0, NULL, NULL, r, got);
		for ( k = 0; k < got && k < n; k++ ) buf[k] = r[k];
		*p_cnt = got;
	} else if ( er >= E_OK ) {
		er = ts_obj_lst_rec(v->bvol, uuid, buf, n, p_cnt);
	}
	vol_runlock(v);
	return er;
}

typedef struct {
	UINT		mask;
	CONST T_TSFSTIM	*pk;
} TIMEDIT;

/* One date of the metadata set to a time, to the second */
LOCAL INT date_put( UB **p_buf, INT len, INT *p_cap, CONST char *key, CONST T_TSFSTS *t )
{
	TS_TIME	sec = ( t->sec < 0 ) ? 0 : (TS_TIME)t->sec;
	TS_TM	tm;
	char	d[40];
	T_JSON	root;
	UB	*out;
	INT	n, cap;

	if ( dt_gmtime(&sec, &tm) < E_OK || dt_strftime(d, sizeof(d), "%Y-%m-%dT%H:%M:%SZ", &tm) <= 0 ) {
		return E_PAR;
	}
	if ( js_parse(*p_buf, len, &root) < E_OK ) {
		return E_PAR;
	}
	cap = len + (INT)sizeof(d) + 32;		/* the key, its quotes and a comma */
	out = (UB *)Kmalloc((SZ)cap + 1);
	if ( out == NULL ) {
		return E_NOMEM;
	}
	n = js_set_str(*p_buf, len, &root, key, d, out, cap + 1);
	if ( n < 0 ) {
		Kfree(out);
		return n;
	}
	Kfree(*p_buf);
	*p_buf = out;
	*p_cap = cap;
	return n;
}

LOCAL INT tim_edit( UB **p_buf, INT len, INT *p_cap, void *arg )
{
	CONST TIMEDIT	*e = (CONST TIMEDIT *)arg;

	if ( len >= 0 && ( e->mask & TSFS_TIM_MADE ) != 0 ) len = date_put(p_buf, len, p_cap, "makeDate", &e->pk->made);
	if ( len >= 0 && ( e->mask & TSFS_TIM_UPDATED ) != 0 ) len = date_put(p_buf, len, p_cap, "updateDate", &e->pk->updated);
	if ( len >= 0 && ( e->mask & TSFS_TIM_READ ) != 0 ) len = date_put(p_buf, len, p_cap, "accessDate", &e->pk->read);
	return len;
}

EXPORT ER knl_tsfs_set_tim( ID vol, CONST TS_UUID *uuid, UINT mask, CONST T_TSFSTIM *pk )
{
	TSFSVOL	*v = vol_of(vol);
	TIMEDIT	e;
	ER	er;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	if ( pk == NULL ) {
		return E_PAR;
	}
	if ( v->bvol <= 0 ) {
		e.mask = mask;
		e.pk = pk;
		return knl_tsfs_edit_meta(vol, uuid, tim_edit, &e);
	}
	vol_lock(v);
	er = ts_obj_set_tim(v->bvol, uuid, mask, pk);
	er = vol_done(v, er);
	return er;
}

/* ---------------------------------------------------------------- loader */

/*
 * The path of one record, on the FAT store. The native store has no
 * paths: E_NOSPT, and the loader reads the record through ts_rea_rec.
 */
EXPORT ER knl_tsfs_rec_path( ID vol, CONST TS_UUID *uuid, INT recno, UB *out, INT max )
{
	TSFSVOL	*v = vol_of(vol);
	INT	t;

	if ( v == NULL || uuid == NULL || out == NULL ) {
		return E_ID;
	}
	if ( v->bvol > 0 ) {
		return E_NOSPT;			/* the native store has no paths */
	}
	t = rec_type(v, uuid, recno, NULL);
	if ( t < 0 ) {
		return E_NOEXS;
	}
	return ( rec_path(v, uuid, recno, (UINT)t, out, max) >= EX_OK ) ? E_OK : E_PAR;
}

/*
 * The record holding the program, from "tessronos": { "exec": { "record": N } }
 * of the metadata (design 9.6). E_NOEXS when the object is not a program.
 */
EXPORT INT knl_tsfs_exec_rec( ID vol, CONST TS_UUID *uuid )
{
	TSFSVOL	*v = vol_of(vol);
	UB	*json;
	INT	len, off, sublen, off2, sublen2, rec = E_NOEXS;

	if ( v == NULL || uuid == NULL ) {
		return E_ID;
	}
	json = NULL;
	len = knl_tsfs_meta_all(vol, uuid, 0, &json, NULL);	/* whole: the member may be anywhere */
	if ( len > 0
	  && json_sub(json, len, "tessronos", &off, &sublen)
	  && json_sub(json + off, sublen, "exec", &off2, &sublen2) ) {
		rec = knl_json_get_num(json + off + off2, sublen2, "record", -1);
		if ( rec < 0 ) rec = E_NOEXS;
	}
	if ( json != NULL ) Kfree(json);

	return rec;
}

/* ---------------------------------------------------------------- the store's directory */

LOCAL UB lower( UB c )
{
	return ( c >= 'A' && c <= 'Z' ) ? (UB)( c - 'A' + 'a' ) : c;
}

/* Whether a name begins with a UUID in its text form, as every file of an object does */
LOCAL BOOL uuid_named( CONST char *s )
{
	INT	i;

	for ( i = 0; i < TS_UUID_STRLEN; i++ ) {
		UB	c = lower((UB)s[i]);

		if ( i == 8 || i == 13 || i == 18 || i == 23 ) {
			if ( c != '-' ) return FALSE;
		} else if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) ) ) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * A store keeps its objects' files straight in its directory, beside
 * whatever else is there (the programs and faces in /boot), so what is
 * closed is exactly those files: a name in that directory that begins
 * with a UUID. The letters are compared without case, as FAT names
 * them.
 */
EXPORT BOOL knl_tsfs_guards( CONST char *path )
{
	INT	i, k;

	if ( path == NULL ) {
		return FALSE;
	}
	for ( i = 0; i < __atomic_load_n(&tsfs_nvol, __ATOMIC_ACQUIRE); i++ ) {
		TSFSVOL	*v = __atomic_load_n(&tsfs_vol[i], __ATOMIC_ACQUIRE);
		INT	n = ( v != NULL ) ? v->rootlen : 0;

		if ( v == NULL || !v->used || v->bvol != 0 || n <= 0 ) {
			continue;
		}
		if ( n == 1 && v->root[0] == '/' ) {
			n = 0;				/* the root of everything */
		}
		for ( k = 0; k < n && path[k] != 0
			     && lower((UB)path[k]) == lower(v->root[k]); k++ ) ;
		if ( k != n || path[k] != '/' ) {
			continue;
		}
		for ( k = n + 1; path[k] != 0 && path[k] != '/'; k++ ) ;
		if ( path[k] == 0 && uuid_named(path + n + 1) ) {
			return TRUE;			/* one of its files */
		}
	}
	return FALSE;
}
