/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obj.h
 *	Inside the object layer: what a manager gives the name manager,
 *	and the helpers the managers share (design 18.3)
 */

#ifndef __OBJ_H__
#define __OBJ_H__

#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/svc.h>
#include <ts/usb.h>
#include <ts/tad.h>
#include "../../lib/libjson/oj_put.h"
#include "ob_ext.h"

#define OB_MGR_MAX	16		/* managers */

/*
 * A watcher of an object for a poll set (obpoll.c), on a list the object
 * keeps. The lists are the poll sets' own, under their lock: an object
 * only holds the head.
 *
 * A watcher with tell is not a poll set's: at every change of the object,
 * and as the object goes (taken off the list first), tell is called with
 * the lock of the lists held. It only wakes whoever waits (it takes no
 * other lock, never waits, and calls no manager); once knl_obpoll_unlink
 * is back, it is not called again and the watcher may be let go.
 */
typedef struct OBPWAIT {
	struct OBPWAIT	*next, *prev;
	struct OBPLIST	*on;		/* the list it is on; NULL none */
	void		(*tell)( struct OBPWAIT *w );	/* NULL: a poll set's item */
} OBPWAIT;

typedef struct OBPLIST {
	OBPWAIT	*first;
} OBPLIST;

/*
 * A manager: the part of the peripheral kernel that serves one kind of
 * object. The handle is the manager's own number for an open object. A
 * call a manager has no use for is left NULL and answers E_NOSPT.
 *
 * Protection is the name manager's: a manager only keeps what it is
 * given and hands it back (prot/setprot), and never checks it.
 */
typedef struct {
	UINT	type;			/* OB_T_* */
	UINT	sub;			/* OB_S_*, 0 for any */
	CONST char *name;

	/* E_OK when the object is this manager's, E_NOEXS when it is not */
	ER	(*find)( CONST TS_UUID *uuid );
	ER	(*ref)( CONST TS_UUID *uuid, T_OBREF *pk_ref );
	/* the protection, in memory of its own (*p_prt, Kfree it) */
	ER	(*prot)( CONST TS_UUID *uuid, T_OBPRT **p_prt );
	ER	(*setprot)( CONST TS_UUID *uuid, CONST T_OBPRT *prt );
	ER	(*create)( CONST T_OBCRE *c, CONST T_OBPRT *prt, TS_UUID *p_uuid );
	ER	(*remove)( CONST TS_UUID *uuid );
	INT	(*open)( CONST TS_UUID *uuid, UINT ops );	/* a handle, above 0 */
	ER	(*close)( INT h );
	ER	(*rea)( INT h, INT recno, D off, void *buf, SZ size, SZ *p_asize,
			BOOL nowait );
	ER	(*wri)( INT h, INT recno, D off, CONST void *buf, SZ size,
			SZ *p_asize, BOOL nowait );
	ER	(*apd)( INT h, UINT rt, UINT sub, INT *p_recno );
	ER	(*trn)( INT h, INT recno, UD size );
	ER	(*drc)( INT h, INT recno );
	ER	(*lrc)( INT h, T_OBREC *buf, INT n, INT *p_cnt );
	ER	(*gat)( INT h, UB *json, SZ size, SZ *p_asize );
	ER	(*sat)( INT h, CONST UB *json, SZ size );
	ER	(*lnk)( CONST TS_UUID *uuid, INT delta );
	ER	(*lst)( CONST TS_UUID *from, TS_UUID *buf, INT n, INT *p_cnt );
	ER	(*fndnam)( CONST UB *name, TS_UUID *p_uuid );

	/* resources, by the name after the UUID */
	ER	(*rres)( INT h, CONST UB *name, D off, void *buf, SZ size, SZ *p_asize );
	ER	(*wres)( INT h, CONST UB *name, CONST void *buf, SZ size );
	ER	(*dres)( INT h, CONST UB *name );
	ER	(*lres)( INT h, UB *buf, SZ size, INT *p_cnt );

	/* one of its records onto another object of the same manager */
	/* target above 0: a handle of the same manager; below 0: -pid, a process's space */
	ER	(*map)( INT h, INT recno, INT target, T_OBMAP *m );
	ER	(*unm)( INT h, INT recno, INT target );

	/* the icon, beside the attributes: read (its size in *p_asize), replaced (0 bytes: none) */
	ER	(*gic)( INT h, UB *buf, SZ size, SZ *p_asize );
	ER	(*sic)( INT h, CONST UB *buf, SZ size );

	/* a record's bytes replaced whole in one change (ob_rpl_rec); NULL: written over and cut */
	ER	(*rpl)( INT h, INT recno, CONST void *buf, SZ size );

	/* what was changed through the handle on the medium (ob_syn_obj); NULL: nothing waits */
	ER	(*syn)( INT h );

	/*
	 * a record read, waited for up to tmo (ob_rea_tmo): whatever the key
	 * says of waiting, TMO_POL not at all, TMO_FEVR until there is
	 * something; NULL: the manager has nothing that comes in (E_NOSPT)
	 */
	ER	(*rtm)( INT h, INT recno, D off, void *buf, SZ size, SZ *p_asize, TMO tmo );

	/*
	 * What holds for handle h now, as a poll set asks (OB_PL_IN, OB_PL_OUT,
	 * OB_PL_HUP, OB_PL_RDHUP, OB_PL_ERR); with w, w is put on the object's
	 * watchers (knl_obpoll_link) in the same take of the manager's lock,
	 * so that no change after the look goes untold. A manager that has
	 * it never names another object by a handle once its object is gone
	 * (a generation in the handle), tells its watchers of every change
	 * that may make the object ready (knl_obpoll_tell), and lets them go
	 * when the object goes (knl_obpoll_gone), both under that lock.
	 * NULL: its objects cannot be watched (E_NOSPT).
	 */
	INT	(*pol)( INT h, OBPWAIT *w );

	/*
	 * the object's name, as ob_ref_nam puts it: at most size bytes in
	 * buf, cut at a whole letter, the whole size in *p_asize; NULL: the
	 * name ref gives is the whole name
	 */
	ER	(*refnam)( CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize );

	/*
	 * a record written after its end, the end taken in the same hold
	 * of the manager's lock as the write, so that writers at once never
	 * write over one another (O_APPEND); the end after the write in
	 * *p_end; NULL: no such write (E_NOSPT)
	 */
	ER	(*wre)( INT h, INT recno, CONST void *buf, SZ size, SZ *p_asize, UD *p_end );

	/*
	 * the attributes changed in place in one hold of the manager's lock:
	 * read whole into a buffer (*p_buf, len bytes, room for *p_cap and a
	 * nought), given to fn, which may make the buffer anew (Kfree the old,
	 * set *p_cap) and answers the new length or an error, and written back,
	 * so that no other change of them comes between (ob_set_atr). fn takes
	 * no lock and may be called again on what is read afresh. NULL, or
	 * E_NOSPT: ob_set_atr reads them (gat) and writes them whole (sat)
	 */
	ER	(*eat)( INT h, INT (*fn)( UB **p_buf, INT len, INT *p_cap, void *arg ), void *arg );

	/*
	 * a part of an xmlTAD record changed in place, the links with it
	 * (ob_pat_rec); NULL, or E_NOSPT: the record is to be written whole
	 */
	ER	(*pat)( INT h, INT recno, UD expect, UD off, CONST void *buf, SZ size, BOOL end );
} T_OBMGR;

/* The name manager (obname.c) */
IMPORT INT  knl_ob_regist( CONST T_OBMGR *mgr );	/* the manager's number */
IMPORT CONST T_OBMGR *knl_ob_mgr_of( CONST TS_UUID *uuid );
/*
 * Every link of a box, as ob_lst_lnk lists them, read with the kernel's
 * rights: for the file layer, which judges the caller's itself (x of a
 * box to look a name up in it, r to list it)
 */
IMPORT ER   knl_ob_lnk_all( CONST TS_UUID *box, TS_UUID *buf, INT n, INT *p_cnt );
/* Whether the caller may look a name up in the box (its OB_OP_EXEC): objfs and ob_sch_lnk alike */
IMPORT BOOL knl_ob_may_search( CONST TS_UUID *box );

/*
 * A number that moves on whenever the object -- its records or its
 * metadata -- is changed through the name manager (a channel's sending
 * is not a change). One who keeps what it read of an object reads the
 * number before reading the object, and reads the object again once the
 * number differs. Objects may share a number: it moves on for any of
 * them, so it can differ without a change, never stay without one.
 */
IMPORT UW   knl_ob_chg_serial( CONST TS_UUID *uuid );

/*
 * The requests for notices process pid holds, read a few at a time:
 * from *p_at on (0 the first), up to max of them, each its number (as
 * ob_ntf_evt answered it), the object it watches and its events; *p_at
 * is moved on past them. How many were read. knl_ob_ntf_take takes
 * request nid off when it is still pid's and still watches uuid -- the
 * leave it was made with was taken back (knl_wmobj_peek_forget_prog).
 */
IMPORT INT  knl_ob_ntf_list( ID pid, INT *p_at, ID *nid, TS_UUID *uuid, UINT *events, INT max );
IMPORT BOOL knl_ob_ntf_take( ID nid, ID pid, CONST TS_UUID *uuid );

/*
 * A name of the manager's own put as ob_ref_nam puts one: at most size
 * bytes of s in buf, cut at a whole letter, with its nought; the whole
 * size in *p_asize. E_PAR for size below 0.
 */
IMPORT ER   knl_ob_name_put( CONST UB *s, SZ len, UB *buf, SZ size, SZ *p_asize );
IMPORT ER   knl_ob_meta_read( CONST TS_UUID *uuid, UB *buf, INT max, INT *p_len );
IMPORT ER   knl_ob_meta_write( CONST TS_UUID *uuid, CONST UB *buf, INT len );
IMPORT BOOL knl_ob_is_admin( CONST T_OBCRD *crd );
IMPORT ER   knl_ob_set_crd( ID pid, CONST T_OBCRD *crd );

/*
 * What a process may do to another (obprc.c, design 18.8): through the
 * protection of the other's process object, and as its parent or child
 * when 'kin' says so
 */
#define OBP_PARENT	0x0001		/* the caller is the other's parent */
#define OBP_CHILD	0x0002		/* the caller is the other's child */
IMPORT ER   knl_obprc_may( ID pid, UINT ops, UINT kin );

/*
 * Whether the calling process sees process pid (design 8.5): itself and
 * those that act for the same user; an administrator and the system's
 * tasks see every one. One it does not see is not there for it: proc
 * leaves it out, and asking for it by its number is E_NOEXS.
 */
IMPORT BOOL knl_obprc_sees( ID pid );

/*
 * A link of the process tree that Linux shows as a symbolic link -- a
 * process's descriptor (fd/N) or working directory (cwd) -- of a
 * process the caller sees: what readlink of it says into buf of max
 * bytes, ended by a nought, and its length; with buf NULL only whether
 * u is one (0). E_NOEXS for any other object.
 */
IMPORT INT  knl_obprc_link_text( CONST TS_UUID *u, char *buf, INT max );

/*
 * Whether the list of 強制終了 shows process pid (design 5.5.3): one
 * the owner of the active session sees (knl_ses_front), or one of the
 * system's. Another user's is not shown.
 */
IMPORT BOOL knl_obprc_at_machine( ID pid );

/*
 * The sessions' side of a process (obsess.c): knl_ses_join as it is
 * made, before the object layer's lock is taken (its session, and in
 * *p_crd what one the kernel starts acts as), knl_ses_leave once it is
 * gone. knl_ses_init makes the table at the start. knl_ob_crd_keep: the
 * kept set equal to crd (obname.c), never freed; NULL for no memory.
 */
IMPORT ID   knl_ses_join( ID pid, ID ppid, BOOL person, CONST T_OBCRD **p_crd );
IMPORT void knl_ses_leave( ID pid );
IMPORT ER   knl_ses_init( void );
/* knl_ses_shared: what the scripts of session sid share (SYSROLE_MS_SHARED); E_NOEXS for none */
IMPORT ER   knl_ses_shared( ID sid, TS_UUID *p_uuid );
IMPORT CONST T_OBCRD *knl_ob_crd_keep( CONST T_OBCRD *crd );

/*
 * knl_ob_post_as told only to the requests of processes that act for
 * user (and to administrators and the system's tasks): a notice that
 * names what not every watcher may know of
 */
IMPORT void knl_ob_post_for( CONST TS_UUID *watched, CONST TS_UUID *uuid, INT recno,
			     UINT event, CONST TS_UUID *user );

/*
 * A process made, and one whose end was told (proc.c, out of the
 * process table's lock): told to whoever watches proc, the list of the
 * processes (OB_E_CHANGE, OB_E_EXIT on record 0, naming the process)
 */
IMPORT void knl_obprc_born( ID pid );
IMPORT void knl_obprc_told( ID pid );

/* Users (obuser.c) */
IMPORT CONST T_OBCRD knl_ob_crd_system;

/* The managers, each registering itself */
IMPORT ER knl_obfile_init( void );
IMPORT ER knl_obmem_init( void );
IMPORT ER knl_obdev_init( void );
IMPORT ER knl_obprc_init( void );
IMPORT ER knl_obchan_init( void );
IMPORT ER knl_obsock_init( void );		/* obsock.c: the sockets of the network */
IMPORT ER knl_obstrm_init( void );		/* obstrm.c: the pairs of streams */
IMPORT ER knl_obpoll_init( void );		/* obpoll.c: the poll sets */
IMPORT ER knl_gpbo_init( void );		/* dev/gpu_obj.c: the BOs of the GPU as objects */
IMPORT ER knl_ob_seal_init( void );		/* obuser.c: the lock of the users' seal keys */
IMPORT ER knl_ob_seal_ready( void );		/* obuser.c: 管理者, which keeps them, made once the system volume is there */

/*
 * The persons' accounts the system made, as 管理者 keeps the list of them
 * (obuser.c): knl_ob_accounts gives those that are still accounts
 * (knl_ob_is_user) in memory of its own (Kfree *p_list; NULL when none),
 * how many, or E_NOEXS when no list has been kept yet; knl_ob_accounts_seed
 * keeps list as the first one, when there is none yet (USRES's, from a
 * system before the list).
 */
IMPORT INT knl_ob_accounts( TS_UUID **p_list );
IMPORT ER  knl_ob_accounts_seed( CONST TS_UUID *list, INT n );

/*
 * The holds of the calls on keys tasks tids were stopped in, given back
 * (obname.c): each task dormant and not yet deleted. 強制終了 calls it
 * for the desktop's tasks (knl_ob_tsk_end) and for a process's
 * (knl_prc_kill).
 */
IMPORT INT knl_ob_tsk_stopped( CONST ID *tids, INT ntid );

/*
 * The ends of streams and the BO objects a process made and never
 * opened go when it ends (knl_ob_prc_end, after its keys are closed)
 */
IMPORT void knl_obstrm_prc_end( ID pid );
IMPORT void knl_obpoll_prc_end( ID pid );
IMPORT void knl_gpbo_prc_end( ID pid );

/*
 * A key carried by a stream (obstrm.c): held, it keeps the object it
 * names open as the key did, with the key's operations, until it is
 * given to a process as a key of its own or let go. knl_ob_key_hold
 * takes the calling process's key (it stays the caller's); E_ID: not a
 * key, E_OACV: another's. knl_ob_key_give makes the new key, for pid
 * (0: the calling task of the kernel), and the hold is spent either
 * way; knl_ob_key_drop lets it go. Neither of the last two may be called
 * holding a lock a manager's close takes.
 */
typedef struct {
	INT	hnd;			/* the opened object held; -1 none */
	UINT	ops;
	BOOL	nowait;
	UINT	type, sub;		/* its manager's */
} T_OBKHOLD;

/* The kind of object a key of the caller's is to (OB_T_*, 0 no such key) and its UUID, nothing held */
IMPORT UINT knl_ob_key_type( ID key, TS_UUID *p_uuid );
IMPORT ER   knl_ob_key_hold( ID key, T_OBKHOLD *h, TS_UUID *p_uuid );
IMPORT ID   knl_ob_key_give( T_OBKHOLD *h, ID pid );
IMPORT void knl_ob_key_drop( T_OBKHOLD *h );

/*
 * What is held used as a key would be, by the kernel for whoever shares
 * it (a socket of a Linux process): its manager's rtm, wri and pol on the
 * opened object, with the operations the key had (E_OACV otherwise).
 */
IMPORT ER   knl_ob_hold_rtm( CONST T_OBKHOLD *h, INT recno, void *buf, SZ size, SZ *p_asize, TMO tmo );
IMPORT ER   knl_ob_hold_wri( CONST T_OBKHOLD *h, INT recno, CONST void *buf, SZ size, SZ *p_asize, BOOL nowait );
IMPORT INT  knl_ob_hold_pol( CONST T_OBKHOLD *h, OBPWAIT *w );

/*
 * A record of what is held read, written, cut and made sure of, as
 * ob_rea_rec, ob_wri_rec, ob_trn_rec and ob_syn_obj would through the
 * key: the limits of the record's protection apply, and a change is
 * told (OB_E_CHANGE). For an open file of the POSIX layer (objfs.c),
 * shared by the processes its descriptor is handed to.
 */
IMPORT ER   knl_ob_hold_rea_rec( CONST T_OBKHOLD *h, INT recno, D off, void *buf, SZ size, SZ *p_asize );
IMPORT ER   knl_ob_hold_wri_rec( CONST T_OBKHOLD *h, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize );
IMPORT ER   knl_ob_hold_trn_rec( CONST T_OBKHOLD *h, INT recno, UD size );
IMPORT ER   knl_ob_hold_syn( CONST T_OBKHOLD *h );
IMPORT ER   knl_ob_hold_wre_rec( CONST T_OBKHOLD *h, INT recno, CONST void *buf, SZ size,
				 SZ *p_asize, UD *p_end );
IMPORT ER   knl_ob_wre_rec( ID key, INT recno, CONST void *buf, SZ size, SZ *p_asize, UD *p_end );

/*
 * An object opened by the kernel for its own work with the system's
 * rights, whichever task asks, as a hold no process has (let go with
 * knl_ob_key_drop in the function that opened it); its records listed
 * and one replaced in one change through the hold
 */
IMPORT ER   knl_ob_opn_sys( CONST TS_UUID *uuid, UINT ops, T_OBKHOLD *h );

/*
 * An object deleted by the kernel with the system's rights, whichever
 * task asks: one the POSIX layer took the last name of, which the
 * caller's right to change the box allowed (objfs.c), whatever its own
 * protection says. Its attributes (OB_A_PERM) still keep it.
 */
IMPORT ER   knl_ob_del_sys( CONST TS_UUID *uuid );
IMPORT ER   knl_ob_hold_lst_rec( CONST T_OBKHOLD *h, T_OBREC *buf, INT n, INT *p_cnt );
IMPORT ER   knl_ob_hold_rpl_rec( CONST T_OBKHOLD *h, INT recno, CONST void *buf, SZ size );

/*
 * Poll sets (obpoll.c). knl_ob_key_watch takes a key of the caller's
 * that may read or write: the manager and handle of the object it opens
 * and what holds for it now (its manager's pol, w put on its watchers
 * unless NULL), or an error. The object's manager calls the other three
 * under its own lock.
 */
IMPORT INT  knl_ob_key_watch( ID key, OBPWAIT *w, CONST T_OBMGR **p_mgr, INT *p_h );
IMPORT void knl_obpoll_link( OBPLIST *l, OBPWAIT *w );
IMPORT void knl_obpoll_tell( OBPLIST *l );	/* the object changed: its watchers made ready */
IMPORT void knl_obpoll_gone( OBPLIST *l, BOOL tell );	/* the object goes: its watchers let go, told an error when keys to it are left */
IMPORT void knl_obpoll_unlink( OBPWAIT *w );	/* a watcher with tell taken off its list */

/* The objects of a manager's kind process pid holds keys to: their UUIDs, at most max; how many */
IMPORT INT  knl_ob_key_objs( ID pid, UINT type, UINT sub, TS_UUID *buf, INT max );
/* Whether process pid holds a key to uuid that may be used for every one of ops */
IMPORT BOOL knl_ob_key_held( ID pid, CONST TS_UUID *uuid, UINT ops );

/*
 * Where a USB device is plugged in, as its objects are named (obusb.c
 * knl_obusb_path, "0-4.3"), with its nought: the controller (UINT, 10
 * digits), the root port (xHCI MaxPorts is 8 bits, 3 digits) and a port
 * of 4 bits (the xHCI route string) for each of the 5 hubs there may be
 * (USB 2.0 4.1.1). The names made of it: "usb" and it; "hid", it and
 * ".i" with the interface number (8 bits).
 */
#define OB_USB_PATH_MAX		( 10 + 1 + 3 + 5 * 3 + 1 )
#define OB_USB_NAME_MAX		( 3 + OB_USB_PATH_MAX )
/* A device's product string, UTF-8, whole: as long as a string descriptor can be (USB_STR_MAX, usbdev.h) */
#define OB_USB_PRODUCT_MAX	( 126 * 3 + 1 )
IMPORT INT  knl_usb_dev_product( INT dev, UB *buf, INT max );	/* device/usb/usbman.c */
#define OB_HID_NAME_MAX		( 3 + OB_USB_PATH_MAX - 1 + 2 + 3 + 1 )
IMPORT INT  knl_obusb_path( CONST T_USBDEV *d, UB *out, INT max );	/* obusb.c: "0-4.3" */

/* Volumes of the file manager */
IMPORT ER   knl_obfile_attach( CONST char *path, UINT flags );
IMPORT ER   knl_obfile_detach( CONST char *path );
IMPORT ER   knl_obfile_trx( CONST TS_UUID *on, BOOL begin, BOOL commit );
IMPORT ER   knl_obfile_trx_own( CONST TS_UUID *on, BOOL begin, BOOL commit );	/* ts_own_trx */
IMPORT INT  knl_obfile_revoke( CONST UB *devnm );	/* a device's medium went: its volumes are gone */
IMPORT void knl_ob_watch_keys_drop_of( CONST TS_UUID *uuids, INT n );	/* their keys only for notices closed */
IMPORT INT  knl_obfile_shut( BOOL finish );		/* the machine going off */

/* Protection domains (18.9): the one an object is under, E_NOEXS when none */
IMPORT T_OBPRT *knl_obfile_domain( CONST TS_UUID *uuid );	/* Kfree it; NULL none */
IMPORT T_OBPRT *knl_obfile_get_dom( CONST char *path );
IMPORT ER   knl_obfile_set_dom( CONST char *path, CONST T_OBPRT *prt );

/* What one manager asks of another */
IMPORT ID   knl_obfile_vol_of( CONST TS_UUID *uuid );	/* the TSFS volume, or an error */
IMPORT ER   knl_obfile_rec_info( CONST TS_UUID *uuid, INT rec, UD *p_size, UINT *p_rt );	/* not opened: stat */
IMPORT ID   knl_obfile_first_vol( void );
IMPORT ID   knl_obfile_vol_path( CONST char *path );	/* the TSFS volume attached with a path */
IMPORT void knl_obdev_volume_up( void );	/* a volume came: the device box can be kept */
IMPORT INT  knl_ob_hnd_made( SZ *p_each );	/* the entries of opened objects made, and the bytes of one */
IMPORT BOOL knl_obmem_name_taken( CONST UB *name );
IMPORT void knl_obmem_prc_end( ID pid );	/* the shared memory mapped into a process that ends */
IMPORT INT  knl_obmem_stat( UD *p_pages, UD *p_mapped, ID pid, UD *p_pid_pages );
IMPORT BOOL knl_obchan_name_taken( CONST UB *name );
IMPORT BOOL knl_obchan_merge_move( CONST TS_UUID *port, CONST T_OBNTM *msg );	/* a waiting move brought up to date */
IMPORT void knl_obchan_edge_on( CONST TS_UUID *uuid );	/* a queue watched: the first message after an empty read told */
IMPORT ER   knl_obchan_wri_mark( INT h, CONST void *buf, SZ size, UW mark );	/* put on marked, not waited for (knl_ob_post_mark) */

/* Shared memory the kernel holds itself, mapped into processes (obmem.c; lx_shm.c) */
IMPORT INT  knl_obmem_kref_new( UD size );
IMPORT void knl_obmem_kref_drop( INT h );
IMPORT ER   knl_obmem_kref_map( INT h, ID pid, BOOL write, UBINT *p_va );
IMPORT ER   knl_obmem_kref_unmap( INT h, ID pid );
IMPORT ER   knl_obmem_kref_rw( INT h, UD off, void *buf, SZ n, BOOL in );

/* The load averages and the processes there are (obprc.c) */
IMPORT void knl_obprc_load( UD la[3], INT *p_nprc );

/* The object calls of a process, by their numbers (obsvc.c) */
IMPORT const FP	knl_ob_svc_tbl[TSN_OB_MAX + 1];

/* The devices outside the device management, each serving its own (obdev.c knl_obdev_start) */
IMPORT void knl_obrand_start( void );		/* obrand.c */
IMPORT void knl_obdisp_start( void );		/* obdisp.c */
IMPORT void knl_obinput_start( void );		/* obinput.c */
IMPORT ER	knl_obgpio_led( UINT pin, BOOL on );
IMPORT ER	knl_obgpio_uuid( INT k, TS_UUID *p_uuid );
IMPORT void knl_obgpio_start( void );		/* obgpio.c */
IMPORT void knl_gpu_obj_start( void );		/* dev/gpu_obj.c: the GPU's device object */
IMPORT void knl_obusb_start( void );		/* obusb.c, and the keyboards and pointers */
IMPORT void knl_obinput_sync( void );		/* the keyboards and pointers there are now */

/* ---------------------------------------------------------------- the system object (obsys.c) */

IMPORT INT  knl_obsys_text( INT recno, UB *t, INT max );
/* システムの知らせ (obnote.c): record OB_SYS_NOTE as the caller sees it; the task that tells its changes */
IMPORT INT  knl_sysnote_text( UB *t, INT max );
IMPORT ER   knl_sysnote_init( void );
IMPORT ER   knl_obsys_write( INT recno, CONST UB *buf, SZ size );
IMPORT void knl_obsys_wall( CONST TS_UUID *u, INT mode );
IMPORT void knl_obsys_changed( INT recno );

/* ---------------------------------------------------------------- JSON (objson.c) */

/*
 * A small reader and writer of JSON text in a buffer, enough for the
 * metadata: finding a member of an object, walking an array, reading a
 * string or a number, and replacing or adding a member in place. The
 * rest of the text is kept byte for byte.
 */
IMPORT INT  knl_oj_ws( CONST UB *j, INT len, INT p );
IMPORT INT  knl_oj_skip( CONST UB *j, INT len, INT p );		/* past one value */
IMPORT INT  knl_oj_root( CONST UB *j, INT len );		/* the '{' of the text */
IMPORT INT  knl_oj_member( CONST UB *j, INT len, INT obj, CONST char *key );
IMPORT INT  knl_oj_next( CONST UB *j, INT len, INT arr, INT *p_pos );
IMPORT INT  knl_oj_str( CONST UB *j, INT len, INT p, UB *out, INT max );
IMPORT BOOL knl_oj_num( CONST UB *j, INT len, INT p, D *p_val );
IMPORT BOOL knl_oj_bool( CONST UB *j, INT len, INT p, BOOL *p_val );

/* Two names the same, whole */
Inline BOOL knl_ob_same_name( CONST UB *a, CONST UB *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && b[i] != 0; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return (BOOL)( a[i] == b[i] );
}

/* The time since the start in milliseconds, for the end of a wait */
Inline UD knl_ob_now_ms( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return ( (UD)(UW)t.hi << 32 ) | (UD)(UW)t.lo;
}

/*
 * A record read whole, however long, into a buffer with room bytes
 * more and a nought after the text: the length, the buffer in *p_buf
 * (Kfree it) and the bytes it holds in *p_cap, or an error (obname.c)
 */
IMPORT INT  knl_ob_rea_all( ID key, INT recno, INT room, UB **p_buf, INT *p_cap );

/*
 * Metadata read whole, however long (objson.c): get copies at most size
 * bytes from the start and says how many; the length, the buffer in
 * *p_buf (Kfree it, room bytes more and a nought after the text) and the
 * bytes it holds in *p_cap, or an error.
 */
typedef ER (*FP_META_GET)( void *ctx, UB *buf, SZ size, SZ *p_asize );
IMPORT INT  knl_meta_all( FP_META_GET get, void *ctx, INT room, UB **p_buf, INT *p_cap );
/* the same of a volume's object: knl_tsfs_meta_all (ts/tsfs.h) */

/* ---------------------------------------------------------------- protection (obprot.c) */

IMPORT void knl_ob_prt_legacy( T_OBPRT *prt, BOOL readable, BOOL editable,
			       BOOL deletable );
IMPORT void knl_ob_prt_default( T_OBPRT *prt, CONST T_OBCRD *crd );
/*
 * Whether metadata is a box's (an object opening in a box program, not
 * a file or a program): on a box x is looking names up, r listing them
 */
IMPORT BOOL knl_ob_json_box( CONST UB *json, INT len );
/* x given where r is, as a box made with the default protection has it */
IMPORT void knl_ob_prt_box( T_OBPRT *prt );
/* the protection the metadata keeps, in memory of its own (*p_prt, Kfree it) */
IMPORT ER   knl_ob_prt_parse( CONST UB *json, INT len, T_OBPRT **p_prt );
/*
 * The protection written into the metadata *p_json of len bytes, which
 * holds *p_cap: made larger (a new buffer in *p_json and *p_cap, the old
 * one freed) when the text does not fit. The new length, or -1.
 */
IMPORT INT  knl_ob_prt_store( UB **p_json, INT len, INT *p_cap, CONST T_OBPRT *prt );
IMPORT INT  knl_ob_ops_text( UB *out, INT pos, INT max, UINT ops );

/* ---------------------------------------------------------------- hashing (obhash.c) */

IMPORT void knl_ob_sha256( CONST UB *data, SZ len, UB out[OB_SHA256_LEN] );
IMPORT void knl_ob_pbkdf2( CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
			   INT iter, UB out[OB_SHA256_LEN] );
IMPORT void knl_ob_hmac256( CONST UB *key, SZ klen, CONST UB *msg, SZ len, UB out[OB_SHA256_LEN] );


/* ---------------------------------------------------------------- the hash of a password (obpwh.c) */

/*
 * A method and its costs, as a user's object keeps them (obuser.c): alg
 * the method's name; for yescrypt n the count of blocks (N, a power of
 * two) and r their size in 128 bytes, so that the memory is 128 * r * n
 * bytes, t the time and p the parallelism; for PBKDF2 t the iterations
 * and the rest 0. knl_ob_pwh_make: the hash of pw with salt, one at a
 * time (a caller waits for its turn); knl_ob_pwh_current: what a new
 * password is hashed with; knl_ob_pwh_stale: whether a hash made with a
 * is to be made again at the next login. knl_ob_wipe: bytes set to 0 so
 * that the stores are not left out.
 */
#define OB_PWH_LEN	32		/* the hash */
#define OB_PWH_SALT	16		/* the salt of a new password */
#define OB_PWH_SALT_MIN	16
#define OB_PWH_SALT_MAX	64
#define OB_PWH_ALGLEN	16
#define OB_PWH_YESCRYPT	"yescrypt"
#define OB_PWH_PBKDF2	"pbkdf2-sha256"

typedef struct {
	char	alg[OB_PWH_ALGLEN];
	UW	n;
	UW	r;
	UW	t;
	UW	p;
} T_OBPWH;

IMPORT ER   knl_ob_pwh_init( void );
IMPORT ER   knl_ob_pwh_make( CONST T_OBPWH *a, CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
			     UB out[OB_PWH_LEN] );
IMPORT void knl_ob_pwh_current( T_OBPWH *a );
IMPORT BOOL knl_ob_pwh_stale( CONST T_OBPWH *a );
IMPORT void knl_ob_wipe( void *p, SZ n );

/* ---------------------------------------------------------------- /etc/passwd and /etc/group (obpasswd.c) */

/*
 * The files a C library reads the accounts from (design 8.7.10), kept by
 * a task of the kernel. knl_ob_passwd_start: the task started once the
 * system volume is there (again: the files written again);
 * knl_ob_passwd_kick: an account, an own object or the programs in /bin
 * changed, the files to be written again (never waits);
 * knl_ob_passwd_renamed: the name of u changed, the files written again
 * when they name it.
 */
IMPORT ER   knl_ob_passwd_start( void );
IMPORT void knl_ob_passwd_kick( void );
IMPORT void knl_ob_passwd_renamed( CONST TS_UUID *u );

/* ---------------------------------------------------------------- /etc/claude-code/CLAUDE.md (obclaude.c) */

/*
 * The instructions Claude Code reads on Linux (design 5.10.16), put by a
 * task of the kernel once the system volume is there
 */
IMPORT ER   knl_ob_claude_start( void );

/* ---------------------------------------------------------------- an object's metadata and records (obrec.c, obmeta.c) */

/*
 * A record of the object open as key (OB_OP_READ | OB_OP_ATRRD) read
 * whole, with a nought after it; the caller owns it. The record may be
 * replaced meanwhile (a file's record 0 made again as it is closed, the
 * store saving it): the size listed is only a guess of the room, and
 * the bytes are read in one call with room to spare, which the store
 * answers in one hold of the volume's lock, so that what comes back is
 * the record as it was at one moment and not the start of one and the
 * end of another. A record grown past the room is read again.
 */
#define KR_TRIES	4
IMPORT UB  *knl_obj_key_record( ID key, INT recno, SZ *p_size );

/*
 * The metadata read by hand: whether the text at p (left bytes) is that
 * key with its closing quote; where the value of a key starts between
 * from and to, or -1; where the object or list at at ends; a whole
 * number, FALSE when there is none; and where the value of a key of the
 * "window" object stands (of the object sub in it, or its own when sub is
 * NULL), or -1, the end of what it is in in *p_end.
 */
IMPORT BOOL knl_obj_json_is( CONST UB *p, INT left, CONST char *key );
IMPORT INT  knl_obj_json_key( CONST UB *b, INT from, INT to, CONST char *key );
IMPORT INT  knl_obj_json_close( CONST UB *b, INT at, INT to );
IMPORT BOOL knl_obj_json_int( CONST UB *b, INT at, INT to, INT *p_v );
IMPORT INT  knl_obj_json_win( CONST UB *b, INT size, CONST char *key, CONST char *sub, INT *p_end );

/*
 * Each in memory of its own (Kfree it), NULL for none: the name; the
 * relationship as "[tag] [tag]"; the shown name of the program an applist
 * opens with, of metadata or of the list a link carries.
 */
IMPORT UB  *knl_obj_name_dup( CONST TS_UUID *id );
IMPORT UB  *knl_obj_relationship( CONST TS_UUID *id );
IMPORT UB  *knl_obj_meta_app( CONST UB *j, INT size );
IMPORT UB  *knl_obj_link_app( CONST T_VOBJ *v );

/* A document written as a record: its links say on which volume their objects are, and are counted */
IMPORT ER   knl_obj_doc_put( CONST TS_UUID *id, INT recno, T_TAD *doc );

/* ---------------------------------------------------------------- what the layer above gives */

/*
 * The object layer is below the windows and the trays, and calls them
 * through the functions they give here, a table for each group of them.
 * Each table is given once, as the windows start (knl_wm_init), before
 * there are processes and objects, and is never taken back. The calls
 * that answer it are NULL while none was given: whoever asks then does
 * without. Every function is called in a task, with neither the name
 * manager's lock nor the sessions' held.
 */

/* The windows' and their calls' leave, and their end with a process (obname.c) */
typedef struct {
	ER	(*peek)( CONST TS_UUID *uuid, INT recno );	/* another program's window looked at: E_OK or an error */
	ER	(*peek_self)( void );				/* whether the caller has that leave at all */
	ER	(*content_peek)( CONST TS_UUID *uuid );		/* a window's content object */
	ER	(*reqq_peek)( CONST TS_UUID *uuid, UINT ops );	/* the queue of requests of one */
	BOOL	(*granted)( CONST TS_UUID *uuid, UINT what );	/* lent to the caller by a call of 〈機能〉 (WM_FN_GRANT_*) */
	void	(*func_end)( ID pid );				/* a process ends: its items and calls of 〈機能〉 */
	void	(*prc_end)( ID pid );				/* a process ends: the windows it made */
	BOOL	(*shown)( CONST TS_UUID *uuid );		/* a window has it open, whoever's session it is in */
	INT	(*showing_main)( CONST TS_UUID *uuid );		/* the windows whose main object it is (wm_obj_showing_main) */
	BOOL	(*sbx_granted)( CONST TS_UUID *uuid );		/* what a call grants a restricted caller (knl_sbx_granted) */
	void	(*draw_end)( ID pid );				/* a process ends: its environments of memory to draw in */
} T_OBWIN;
IMPORT void knl_obwin_regist( CONST T_OBWIN *t );
IMPORT CONST T_OBWIN *knl_obwin( void );

/*
 * How an object is shown (obname.c): asked for the width of a new link
 * and for what a link's band says to a process. The functions may be
 * called with the lock of an object held (knl_obj_lock) and take none.
 */
typedef struct {
	INT	(*name_w)( CONST TS_UUID *uuid, INT chsz );	/* its name's width in letters of chsz; below 0: cannot be told */
	INT	(*box_w)( CONST TS_UUID *box );			/* how wide the window of a box shows; NULL: a box with none kept */
	UB	*(*name)( CONST TS_UUID *uuid, SZ *p_len );	/* whole, to Kfree; NULL: none */
	INT	(*label)( CONST T_VOBJ *v, UB *buf, INT max );	/* the words of the link's band */
	ER	(*paper)( CONST TS_UUID *uuid, UW *p_colour );
	UINT	(*state)( CONST T_VOBJ *v, CONST TS_UUID *host );	/* TV_ST_*; host NULL: not asked */
	ER	(*icon)( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h );	/* held until icon_done */
	void	(*icon_done)( CONST UW *px );
} T_OBVIEW;
IMPORT void knl_obview_regist( CONST T_OBVIEW *t );
IMPORT CONST T_OBVIEW *knl_obview( void );

/*
 * An object changed (obname.c), told so that what is kept of it in memory
 * follows. Told after the change is written, but for gone, before the
 * object is deleted. The caller may hold the object's lock (knl_obj_lock),
 * and holds it for renamed: the functions may take that object's lock
 * again and their own after it, but never the lock of another object.
 *
 * renamed answers 1 when a document of record 0 is open, which then has
 * the new name and is written, 0 when none is, or the error of writing it.
 */
typedef struct {
	void	(*meta)( CONST TS_UUID *uuid );			/* its metadata, its icon or its dates */
	INT	(*renamed)( CONST TS_UUID *uuid, CONST UB *name );	/* the name in its metadata */
	void	(*gone)( CONST TS_UUID *uuid );
	void	(*record)( CONST TS_UUID *uuid, INT recno );	/* a record replaced: what was read of it is old */
} T_OBCHG;
IMPORT void knl_obchg_regist( CONST T_OBCHG *t );
IMPORT CONST T_OBCHG *knl_obchg( void );

/*
 * What is kept for each session above (obsess.c). It is not a hook of
 * the sessions (knl_ses_hook): the windows follow a change of the
 * session before any hook is called.
 */
typedef struct {
	void	(*switched)( ID before, ID after );	/* another made the active one: which windows are shown */
	void	(*gone)( ID sid );			/* a session gone: what the windows keep for it */
	ER	(*tray_made)( ID sid );			/* a session made: its tray */
	void	(*tray_gone)( ID sid );
	ER	(*tray_uuid)( ID sid, TS_UUID *p_uuid );	/* E_NOEXS while there is none */
} T_SESWIN;
IMPORT void knl_seswin_regist( CONST T_SESWIN *t );
IMPORT CONST T_SESWIN *knl_seswin( void );

/* What the system object shows and sets of the look and the sounds (obsys.c) */
typedef struct {
	UINT	(*scheme)( void );
	CONST char *(*scheme_name)( UINT n );		/* NULL for a number not used */
	ER	(*set_scheme)( UINT n );
	ER	(*lay_wall)( CONST TS_UUID *u, INT mode );	/* the picture of u laid */
	void	(*wall_laid)( CONST TS_UUID *u, INT mode );	/* the one laid remembered, not to be laid again */
	ER	(*beep)( UINT what );			/* WM_BEEP_*: whether it sounds */
} T_SYSLOOK;
IMPORT void knl_obsys_look_regist( CONST T_SYSLOOK *t );
IMPORT CONST T_SYSLOOK *knl_obsys_look( void );

#endif /* __OBJ_H__ */
