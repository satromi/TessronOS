/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obrec.h
 *	A real object read and changed as a whole (design 7.3, 11.3, 18.5):
 *	its metadata, records and resources, the links of a box, the
 *	programs it opens with, its copy, its deletion and the count of the
 *	links to it
 *
 *	For the kernel and the programs linked with it, above the basic
 *	operations of the object layer (ts/ob.h). Nothing here is kept in
 *	memory, and nothing of it is shown: that is ts/om.h.
 */

#ifndef __TS_OBREC_H__
#define __TS_OBREC_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/tad.h>

/* ---------------------------------------------------------------- metadata, records, resources */

/*
 * One object read or written whole through the object layer (obrec.c):
 * the metadata, a record, a resource. What is read belongs to the caller
 * and ends in a nought. A record written whole replaces the one there,
 * or is added when it is the next number.
 */
#define OM_REC_MAX	64
IMPORT UB   *knl_obj_meta( CONST TS_UUID *id, SZ *p_size );
IMPORT ER    knl_obj_meta_put( CONST TS_UUID *id, CONST UB *buf, SZ size );
IMPORT ER    knl_obj_meta_put_sys( CONST TS_UUID *id, CONST UB *buf, SZ size );	/* the object's protection not asked */
IMPORT INT   knl_obj_records( CONST TS_UUID *id, T_OBREC *buf, INT max );
/* Every record of an object, however many, in a table of its own (Kfree it): how many, or an error */
IMPORT INT   knl_obj_records_all( CONST TS_UUID *id, T_OBREC **p_rec );
IMPORT INT   knl_obj_key_records_all( ID key, T_OBREC **p_rec );
IMPORT UB   *knl_obj_record( CONST TS_UUID *id, INT recno, SZ *p_size );
IMPORT ER    knl_obj_record_put( CONST TS_UUID *id, INT recno, UINT rt, UINT sub,
				 CONST UB *buf, SZ size );
IMPORT BOOL  knl_obj_href( CONST UB *href, TS_UUID *id, CONST UB **p_name );
IMPORT UB   *knl_obj_res( CONST TS_UUID *id, CONST UB *name, SZ *p_size );
IMPORT UB   *knl_obj_icon( CONST TS_UUID *id, SZ *p_size );	/* the icon, the caller's to Kfree */
IMPORT ER    knl_obj_icon_put( CONST TS_UUID *id, CONST UB *buf, SZ size );
IMPORT ER    knl_obj_res_put( CONST TS_UUID *id, CONST UB *name, CONST UB *buf, SZ size );
IMPORT INT   knl_obj_res_list( CONST TS_UUID *id, UB *buf, SZ size );

/* A link to an object added to a box (a figure of links), when it has none to it */
IMPORT ER    knl_obj_link_add( CONST TS_UUID *box, CONST TS_UUID *uuid );

/* The same in a box's record 0 parsed: 1 when the link was added, 0 when it has one, or an error */
IMPORT INT   knl_obj_tad_link_add( T_TAD *doc, CONST TS_UUID *uuid );

/* Every link of a box to an object taken out */
IMPORT ER    knl_obj_link_del( CONST TS_UUID *box, CONST TS_UUID *uuid );

/* The links of a box made to be one to each of these, in one write */
IMPORT ER    knl_obj_links_set( CONST TS_UUID *box, CONST TS_UUID *uuids, INT n );

/* A link added (add) or every link to an object taken out, by the kernel with the system's rights: 1 when written */
IMPORT ER    knl_obj_link_sys( CONST TS_UUID *box, CONST TS_UUID *uuid, BOOL add );

/* ---------------------------------------------------------------- the lock */

/*
 * The lock of an object's changes, over its UUID (oblink.c): the
 * kernel's own, keeping out no key of the object layer, so that two
 * changes of one object that each read it, change it and write it back
 * wait for each other instead of one being refused (E_BUSY, the second
 * key that keeps writers out) or written over. The changes of a box's
 * links (its record 0) hold its lock -- the calls above, and objfs,
 * which also looks a name up again under it before adding it -- and so
 * do the changes of a file of the POSIX programs: its record 0 and
 * metadata made again (xf_refresh, xf_refile), its mode and the mark of
 * its exec (xf_exec), its name (xf_rename, knl_obj_rename), and the
 * writes to it; and a record written whole (knl_obj_record_put), which
 * the store's saving (om_store_save) takes before the store's lock. A
 * task holding a lock may take it again. The order they are taken in:
 * the boxes, and the object a rename names, in the order of their
 * UUIDs; then the object changed itself; then the store's own lock
 * (om_store). None is taken while the store's lock is held, and no
 * other is taken while that of the object changed is held.
 */
IMPORT ER    knl_obj_lock( CONST TS_UUID *uuid );
IMPORT void  knl_obj_unlock( CONST TS_UUID *uuid );
#define knl_obj_box_lock	knl_obj_lock
#define knl_obj_box_unlock	knl_obj_unlock

/* ---------------------------------------------------------------- the metadata */

/* Whether the object's applist makes this program the one it opens with */
IMPORT BOOL  knl_obj_opens_with( CONST TS_UUID *id, CONST char *app );

/*
 * The metadata changed: the name (and the record's own name for itself),
 * what the object is written on, and its relationship tags, given and
 * read as "[tag] [tag]".
 */
IMPORT ER    knl_obj_rename( CONST TS_UUID *id, CONST UB *name );
/* the same with the system's right: the POSIX layer's name of an object, the box's right asked before */
IMPORT ER    knl_obj_rename_sys( CONST TS_UUID *id, CONST UB *name );
/* colour TAD_COL_NONE: no paper of its own any more (om_store_paper says E_NOEXS) */
IMPORT ER    knl_obj_set_paper( CONST TS_UUID *id, UW colour );
IMPORT INT   knl_obj_get_relationship( CONST TS_UUID *id, UB *buf, INT max );
IMPORT ER    knl_obj_set_relationship( CONST TS_UUID *id, CONST UB *tags );

/*
 * The programs the applist names, by the names they are shown under, in
 * its order: each whole, in memory of its own, in an array of its own;
 * *p_n how many (0 and NULL when it names none, E_NOMEM and NULL when
 * the memory runs out). An entry written with no name (what ファイル変換
 * writes) is there as well, its name empty, so that a place is the same
 * one knl_obj_app_id gives. knl_obj_apps_free lets the array and its names go.
 */
IMPORT UB  **knl_obj_apps( CONST TS_UUID *id, INT *p_n );
IMPORT void  knl_obj_apps_free( UB **names, INT n );

/*
 * The identity of the program at a place of the applist (the order of
 * knl_obj_apps), and of the one the object opens with. The whole
 * length, or -1 when there is none; buf holds what fits of it, cut at a
 * letter's end, so that a length of max or more is asked again with room
 * enough (an identity has no limit of its length).
 */
IMPORT INT   knl_obj_app_id( CONST TS_UUID *id, INT index, UB *buf, INT max );
IMPORT INT   knl_obj_default_app( CONST TS_UUID *id, UB *buf, INT max );

/*
 * The applist written anew: n programs by identity and shown name, the
 * one at 'dflt' (0 up, -1 none) the one the object opens with.
 */
#define OM_APP_ID	40		/* room to ask an identity in first: a longer one is answered by its length */
IMPORT ER    knl_obj_set_apps( CONST TS_UUID *id, CONST UB *CONST *ids,
			       CONST UB *CONST *names, INT n, INT dflt );
/* The same with each entry's 固有データ (datas[i], NULL or empty none; datas NULL none) */
IMPORT ER    knl_obj_set_apps_data( CONST TS_UUID *id, CONST UB *CONST *ids, CONST UB *CONST *names,
				    CONST UB *CONST *datas, INT n, INT dflt );

/*
 * The program the object opens with made one the applist already names
 * (its identity): E_NOEXS when the list does not name it.
 */
IMPORT ER    knl_obj_set_default_app( CONST TS_UUID *id, CONST UB *app );

/*
 * The icon of the template of a program the program box holds, by the
 * program's identity: what an object that opens in it is given when made.
 * NULL when there is none; the caller's to Kfree.
 */
IMPORT UB   *knl_obj_app_icon( CONST UB *app, SZ *p_size );

/*
 * What the metadata says of an object, for 管理情報, every text whole: in
 * memory of the structure's own, "" for what the metadata does not say;
 * knl_obj_info_free lets it go.
 */
typedef struct {
	UB	*name;
	UB	*maker;
	UB	*made;
	UB	*updated;
	UB	*accessed;
	INT	refs;
	INT	records;
	INT	bytes;			/* of record 0 */
} T_OMINFOV;
IMPORT ER    knl_obj_info_v( CONST TS_UUID *id, T_OMINFOV *info );
IMPORT void  knl_obj_info_free( T_OMINFOV *info );

/* The icon of an object replaced (an ICO or a PNG; 0 bytes: none), and shown afresh */
IMPORT ER    knl_obj_set_icon( CONST TS_UUID *id, CONST UB *buf, SZ size );

/* The maker of an object set to the user the caller acts for */
IMPORT ER    knl_obj_set_maker( CONST TS_UUID *id );

/*
 * A string written as a JSON string, its quotes and all: '"', '\' and
 * every control letter (below 0x20) escaped, \uXXXX for those without a
 * short form. len < 0: s is 0 ended. Answers how many bytes that comes
 * to; they are put in out only when max holds them all (out NULL, or max
 * too small, only asks), and a 0 follows when there is room for it.
 * knl_obj_json_quote_dup answers it in memory of its own, 0 ended (Kfree it),
 * its length in *p_n; NULL when there is no memory.
 */
IMPORT SZ    knl_obj_json_quote( UB *out, SZ max, CONST UB *s, SZ len );
IMPORT UB   *knl_obj_json_quote_dup( CONST UB *s, SZ len, SZ *p_n );
/*
 * The JSON string whose opening quote is at b[at], looking no further
 * than b[to], its escapes undone (\uXXXX, surrogate pairs too, made
 * UTF-8; \u0000 and a lone surrogate become U+FFFD): in memory of its
 * own, 0 ended (Kfree it), its length in *p_len. NULL when b[at] is not
 * a quote or there is no memory.
 */
IMPORT UB   *knl_obj_json_unquote( CONST UB *b, SZ at, SZ to, SZ *p_len );

/* ---------------------------------------------------------------- the programs of a link */

/*
 * The programs a link opens with: those of the object's applist, or,
 * when the object has none, those of the applist the link carries.
 */
IMPORT UB  **knl_obj_link_apps( CONST T_VOBJ *v, INT *p_n );
/* How many programs knl_obj_link_apps gives */
IMPORT INT  knl_obj_link_napps( CONST T_VOBJ *v );
/* The same for a link, the whole length answered as knl_obj_app_id does */
IMPORT INT   knl_obj_link_app_id( CONST T_VOBJ *v, INT index, UB *buf, INT max );
IMPORT INT   knl_obj_link_default_app( CONST T_VOBJ *v, UB *buf, INT max );

/*
 * 起動アプリの固定 (design 11.3). A link keeps to the program it opens
 * with when the default entry of its own applist says
 * "defaultOpenLock": true; otherwise it opens with the one the object's
 * applist marks. knl_obj_link_ran is a program of the applist run from the
 * link (実行): written into the object's metadata as the one it opens
 * with, unless the link keeps to its own. knl_obj_link_lock gives the link
 * the applist its object has now (the link's own when the object has
 * none) with "defaultOpenLock" as 'keep' says: E_NOEXS when it names no
 * program, E_LIMIT when the link cannot hold it.
 */
IMPORT BOOL  knl_obj_link_locked( CONST T_VOBJ *v );
IMPORT ER    knl_obj_link_ran( CONST T_VOBJ *v, CONST UB *app );
IMPORT ER    knl_obj_link_lock( T_VOBJ *v, BOOL keep );

/*
 * 固有データ of an applist entry (design 11.3): the string "data" of the
 * entry keyed app, which the system does not read but gives the program
 * as it is started. The link's own applist comes first (lapp, as the
 * link holds it: T_VOBJ's vapplist; NULL none), then the object's;
 * whether the link is fixed to its program (defaultOpenLock) does not
 * matter. The data as long as it is, its \" and \ read, ending in 0, in
 * memory of its own (Kfree it), *p_len its length; NULL when neither
 * says any (or no memory). knl_obj_link_lock keeps the link's own data.
 */
IMPORT UB   *knl_obj_app_data( CONST TS_UUID *target, CONST UB *lapp, CONST UB *app, SZ *p_len );
IMPORT UB   *knl_obj_link_app_data( CONST T_VOBJ *v, CONST UB *app, SZ *p_len );

/* ---------------------------------------------------------------- copies and counts */

/*
 * A real object copied under a new identity and given a name. 'deep'
 * copies what it links to as well; otherwise the copy's links point at
 * the same objects as the original's, and those objects are counted as
 * linked to once more. Answers the copy's
 * identity. The copy is written to the store's directory; nothing of it
 * is read until something opens it.
 */
IMPORT ER    knl_obj_copy( CONST TS_UUID *src, CONST UB *name,
			   BOOL deep, TS_UUID *p_new );

/*
 * How many links point at each object, kept in its metadata. Saving a
 * record moves the counts of what it links to by what changed; an
 * object no link reaches is a 屑実身.
 *
 *   knl_obj_bump	one object's count moved (never below nought)
 *   knl_obj_refs	one object's count; -1 when the metadata has none
 *   knl_obj_links	what the links of a record's text point at, those
 *			the applists of its links keep in their data too
 *			(design 11.35.3)
 *   knl_obj_relink	counts moved from one text of a record of 'host' to
 *			another: only those of objects on host's volume
 *			(design 8.3); a NULL host counts every one
 *   knl_obj_meta_relink the same for two texts of host's metadata: the
 *			links its applist keeps in its data (knl_obj_meta_put
 *			calls it)
 *   knl_obj_objects	every object in the store
 *   knl_obj_delete	an object nothing links to thrown away for good, with its
 *			files: what it linked to loses those links; when it does
 *			not go, every count is as it was (E_OBJ: something
 *			links to it)
 *   knl_obj_delete_sys the same with the system's right to delete it
 *			(knl_ob_del_sys): the POSIX layer's, for an object it
 *			made and took the last name of (objfs.c)
 *   knl_obj_recount	every count made again from the records, with
 *			'roots' -- what the system itself holds -- once each
 *   knl_obj_counts	whether the store of an object counts the links of
 *			its records itself (the native store, design 11.7):
 *			then none of the above moves counts for its links
 */
IMPORT BOOL  knl_obj_counts( CONST TS_UUID *id );
IMPORT void  knl_obj_bump( CONST TS_UUID *id, INT more );
IMPORT INT   knl_obj_refs( CONST TS_UUID *id );
IMPORT INT   knl_obj_links( CONST UB *buf, SZ len, TS_UUID *ids, INT max );
IMPORT void  knl_obj_relink( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
			     SZ now_len );
IMPORT void  knl_obj_meta_relink( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
				  SZ now_len );
IMPORT INT   knl_obj_objects( TS_UUID *ids, INT max );
IMPORT ER    knl_obj_delete( CONST TS_UUID *id );
IMPORT ER    knl_obj_delete_sys( CONST TS_UUID *id );
IMPORT ER    knl_obj_recount( CONST TS_UUID *roots, INT nroot,
			      INT *p_total, INT *p_changed );

/*
 * The ids of the links of an xmlTAD text of the object 'host' made to
 * say where their objects are (design 8.3): bare for an object of the
 * same volume, the volume's UUID before it for one of another. *p_buf
 * is replaced when the text changes. How many changed.
 */
IMPORT INT   knl_obj_link_fix( UB **p_buf, SZ *p_len, CONST TS_UUID *host );

/* A record as last written, whole; the caller frees it */
IMPORT UB   *knl_obj_read( CONST TS_UUID *id, INT recno, SZ *p_len );

#ifdef __cplusplus
}
#endif

#endif /* __TS_OBREC_H__ */
