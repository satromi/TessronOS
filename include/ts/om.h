/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	om.h
 *	Real objects and virtual objects for a program (design 16.3, 16.4.1)
 *
 *	Protection level 3: a library the desktop and every editor links,
 *	not a manager in the kernel. Two things live here.
 *
 *	The register of virtual objects a program has on the screen. A
 *	program puts one in when it has drawn a <link> of its document and
 *	takes it out again when it stops drawing it. The register is not
 *	filled by reading a document: what is on the screen is what the
 *	program says is on the screen (design 16.3.1).
 *
 *	The round trip of the reference count. A <link> added to a document
 *	is a reference to another real object, so writing the document and
 *	raising the count of what it points at belong together; om_wri_doc
 *	does both in one transaction (design 16.3.4, 11.7).
 */

#ifndef __TS_OM_H__
#define __TS_OM_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/tad.h>
#include <ts/dp.h>

#define OM_MAX_VOBJ	256		/* virtual objects one program registers */

/* What the body of a new object is */
#define OM_BODY_DOC	0		/* <document>: text */
#define OM_BODY_FIG	1		/* <figure>: drawing, and a cabinet */

/*
 * Where a registered virtual object is and what belongs to it. The
 * rectangle is in the coordinates of the window it is drawn in. `image`
 * is the place a program keeps what it read out of the object itself,
 * which the format does not hold and the register does (design 16.3.2).
 */
typedef struct {
	INT	left, top, right, bottom;
	ID	wid;			/* the window, 0 while there is none */
	ID	gid;			/* the drawing environment, 0 while none */
	void	*image;			/* the program keeps this, the register does not */
	SZ	imagesz;
} T_OMREG;

typedef struct {
	TS_UUID	vobjid;			/* identity of the link */
	TS_UUID	target;			/* the real object it refers to */
	T_OMREG	reg;
	T_VOBJ	vobj;			/* how it is drawn, as the document holds it */
} T_OMVOBJ;

/*
 * The register. om_ini makes it and om_fin gives it back; the calls
 * between them answer E_OBJ until it is there.
 */
IMPORT ER om_ini( void );
IMPORT ER om_fin( void );
IMPORT ER om_reg_vob( CONST T_VOBJ *vobj, CONST T_OMREG *reg, ID *p_vid );
IMPORT ER om_del_vob( ID vid );
IMPORT ER om_set_vob( ID vid, CONST T_OMREG *reg );

/*
 * Say that what the link holds has changed: its colours, its name, what
 * it shows. The identity and what it points at cannot change this way,
 * because those make it the link it is.
 */
IMPORT ER om_upd_vob( ID vid, CONST T_VOBJ *vobj );
/*
 * The register keeps a copy of the link, its words with it (tad_vobj_copy).
 * om_ref_vob gives the caller a copy of its own in pk_vobj->vobj, which
 * is to be empty or hold a link (its old words are let go), and which
 * the caller clears (tad_vobj_clear) when done with it.
 */
IMPORT ER om_ref_vob( ID vid, T_OMVOBJ *pk_vobj );
IMPORT ER om_fnd_vob( CONST TS_UUID *vobjid, ID *p_vid );
IMPORT INT om_cnt_vob( void );

/*
 * Documents. om_rea_doc reads a record and parses it; om_wri_doc writes
 * it back and settles what the links added and removed since it was read
 * owe the reference counts, both inside one transaction, so that a power
 * cut cannot leave the count disagreeing with the text.
 *
 * The counts are changed before the record is written: a link to an
 * object that is not there has to stop the write, and the bytes of a
 * record are not taken back by an abort while the header is.
 *
 * On a store with no log (TSFS-on-FAT) the two are done one after the
 * other, which is all that store can do.
 */
/* ---------------------------------------------------------------- drawing */

/*
 * What a virtual object looks like. Every measurement of the frame is
 * here and nowhere else, so that the look can be changed in one place
 * (the same rule the work area of a window follows, design 16.4).
 */
#define OM_FRAME_W	1		/* the line around it */
#define OM_TITLE_H	16		/* the band the name sits in */
#define OM_ICON_W	16		/* the picture at the left of the band */

/* What a colour that the document did not give falls back to */
#define OM_DEF_FRCOL	0x00000000U
#define OM_DEF_CHCOL	0x00000000U
#define OM_DEF_TBCOL	0x00E1F2F9U
#define OM_DEF_BGCOL	0x00FFFFFFU

/*
 * Draw a registered virtual object through a drawing environment, in the
 * rectangle the register holds for it. What is drawn is decided by the
 * link's own display flags: the frame, the band, the picture.
 *
 * The name is not drawn yet. There is no font layer (design 16.6, stage
 * 9c), and drawing something else in its place would put a mark on the
 * screen that no document asked for.
 */
IMPORT ER om_dsp_vob( INT gid, ID vid );

/*
 * The same, for a link that is not in the register: what shows a
 * document draws the links standing in it, and showing something is not
 * a reason to keep it.
 */
IMPORT ER om_draw_vob( INT gid, CONST T_DPRECT *rect, CONST T_VOBJ *vobj );

/*
 * The band along the top of one: where the picture sits, where the name
 * sits, and how tall it is. A virtual object big enough to show what it
 * points at -- an open one -- keeps the band and gives the rest to the
 * thing it points at, so whoever draws that needs to know where the
 * band ends.
 */
/* ----------------------------------------------------- the store of objects */

/*
 * The real objects a program shows and edits, read and written through
 * the basic operations of the object layer (ts/ob.h, design 18): the
 * metadata, the records, and the resources beside them. om_store_files
 * attaches the volume they are on and installs the store as what a link
 * is drawn from, with the name and the content of the object it points
 * at.
 *
 * What is read is kept until the store is emptied, because a link is
 * drawn again on every screen and reading it again each time is the
 * whole of what makes drawing slow.
 */
IMPORT ER    om_store_files( CONST char *dir );
IMPORT void  om_store_empty( void );

/* One record, and one name, by identity. What comes back is the store's */
IMPORT T_TAD *om_store_get( CONST TS_UUID *id, INT recno );

/*
 * The object a record being drawn belongs to: a picture it names as
 * "{realId}_0_1.png" (a record written by TADjs Desktop, 実時間制御TAD
 * 9.1.1) is that object's resource "_0_1.png". NULL: none.
 */
IMPORT void  om_store_self( CONST TS_UUID *id );
/*
 * What an object is called. om_store_name puts what fits of it in buf,
 * cut at a whole letter and 0 ended, and answers the length of the
 * whole name as snprintf does (more than max - 1 when it was cut); -1
 * when it has none. om_store_name_dup answers the whole name in memory
 * of its own (Kfree it), its length in *p_len; NULL when it has none or
 * there is no memory for it.
 */
IMPORT INT   om_store_name( CONST TS_UUID *id, UB *buf, INT max );
IMPORT UB   *om_store_name_dup( CONST TS_UUID *id, SZ *p_len );

/*
 * A string written as a JSON string, its quotes and all: '"', '\' and
 * every control letter (below 0x20) escaped, \uXXXX for those without a
 * short form. len < 0: s is 0 ended. Answers how many bytes that comes
 * to; they are put in out only when max holds them all (out NULL, or max
 * too small, only asks), and a 0 follows when there is room for it.
 * om_json_quote_dup answers it in memory of its own, 0 ended (Kfree it),
 * its length in *p_n; NULL when there is no memory.
 */
IMPORT SZ    om_json_quote( UB *out, SZ max, CONST UB *s, SZ len );
IMPORT UB   *om_json_quote_dup( CONST UB *s, SZ len, SZ *p_n );
/*
 * The JSON string whose opening quote is at b[at], looking no further
 * than b[to], its escapes undone (\uXXXX, surrogate pairs too, made
 * UTF-8; \u0000 and a lone surrogate become U+FFFD): in memory of its
 * own, 0 ended (Kfree it), its length in *p_len. NULL when b[at] is not
 * a quote or there is no memory.
 */
IMPORT UB   *om_json_unquote( CONST UB *b, SZ at, SZ to, SZ *p_len );

/*
 * A record written back to its file, as it now stands: what was changed,
 * and everything else exactly as it was read.
 */
IMPORT ER    om_store_save( CONST TS_UUID *id, INT recno );

/*
 * A record as text, and a record put back from text. Taking back a
 * change is putting back the record as it was before it; everything
 * drawn from the record is then drawn again from the one put back.
 */
/*
 * Where a window showing the object last stood, from its metadata, and
 * where it stands now, written back. Answers E_NOEXS when the metadata
 * says nothing of a window.
 */
IMPORT ER    om_store_window( CONST TS_UUID *id, T_DPRECT *r );
IMPORT ER    om_store_panelpos( CONST TS_UUID *id, INT *p_x, INT *p_y );	/* window.panelpos, as TADjs */
IMPORT ER    om_store_set_panelpos( CONST TS_UUID *id, INT x, INT y );
IMPORT ER    om_store_set_window( CONST TS_UUID *id, CONST T_DPRECT *r );

/* Whether the object's applist makes this program the one it opens with */
IMPORT BOOL  om_store_opens_with( CONST TS_UUID *id, CONST char *app );

/*
 * The metadata changed: the name (and the record's own name for itself),
 * what the object is written on, and its relationship tags, given and
 * read as "[tag] [tag]".
 */
IMPORT ER    om_store_rename( CONST TS_UUID *id, CONST UB *name );
/* the same with the system's right: the POSIX layer's name of an object, the box's right asked before */
IMPORT ER    om_store_rename_sys( CONST TS_UUID *id, CONST UB *name );
/* colour TAD_COL_NONE: no paper of its own any more (om_store_paper says E_NOEXS) */
IMPORT ER    om_store_set_paper( CONST TS_UUID *id, UW colour );
IMPORT INT   om_store_relationship( CONST TS_UUID *id, UB *buf, INT max );
IMPORT ER    om_store_set_relationship( CONST TS_UUID *id, CONST UB *tags );

/*
 * The programs the applist names, by the names they are shown under, in
 * its order: each whole, in memory of its own, in an array of its own;
 * *p_n how many (0 and NULL when it names none, E_NOMEM and NULL when
 * the memory runs out). An entry written with no name (what ファイル変換
 * writes) is there as well, its name empty, so that a place is the same
 * one om_store_app_id gives. om_apps_free lets the array and its names go.
 */
IMPORT UB  **om_store_apps( CONST TS_UUID *id, INT *p_n );
IMPORT void  om_apps_free( UB **names, INT n );

/*
 * The identity of the program at a place of the applist (the order of
 * om_store_apps), and of the one the object opens with. The whole
 * length, or -1 when there is none; buf holds what fits of it, cut at a
 * letter's end, so that a length of max or more is asked again with room
 * enough (an identity has no limit of its length).
 */
IMPORT INT   om_store_app_id( CONST TS_UUID *id, INT index, UB *buf, INT max );
IMPORT INT   om_store_default_app( CONST TS_UUID *id, UB *buf, INT max );

/*
 * The applist written anew: n programs by identity and shown name, the
 * one at 'dflt' (0 up, -1 none) the one the object opens with.
 */
#define OM_APP_ID	40		/* room to ask an identity in first: a longer one is answered by its length */
IMPORT ER    om_store_set_apps( CONST TS_UUID *id, CONST UB *CONST *ids,
				CONST UB *CONST *names, INT n, INT dflt );
/* The same with each entry's 固有データ (datas[i], NULL or empty none; datas NULL none) */
IMPORT ER    om_store_set_apps_data( CONST TS_UUID *id, CONST UB *CONST *ids, CONST UB *CONST *names,
				     CONST UB *CONST *datas, INT n, INT dflt );

/*
 * The program the object opens with made one the applist already names
 * (its identity): E_NOEXS when the list does not name it.
 */
IMPORT ER    om_store_set_default_app( CONST TS_UUID *id, CONST UB *app );

/*
 * The icon of the template of a program the program box holds, by the
 * program's identity: what an object that opens in it is given when made.
 * NULL when there is none; the caller's to Kfree.
 */
IMPORT UB   *om_store_app_icon( CONST UB *app, SZ *p_size );

/*
 * What the metadata says of an object, for 管理情報, every text whole: in
 * memory of the structure's own, "" for what the metadata does not say;
 * om_store_info_free lets it go.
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
IMPORT ER    om_store_info_v( CONST TS_UUID *id, T_OMINFOV *info );
IMPORT void  om_store_info_free( T_OMINFOV *info );

/*
 * The programs a link opens with: those of the object's applist, or,
 * when the object has none, those of the applist the link carries.
 */
IMPORT UB  **om_link_apps( CONST T_VOBJ *v, INT *p_n );
/* How many programs om_link_apps gives */
IMPORT INT  om_link_napps( CONST T_VOBJ *v );
/* The same for a link, the whole length answered as om_store_app_id does */
IMPORT INT   om_link_app_id( CONST T_VOBJ *v, INT index, UB *buf, INT max );
IMPORT INT   om_link_default_app( CONST T_VOBJ *v, UB *buf, INT max );

/*
 * 起動アプリの固定 (design 11.3). A link keeps to the program it opens
 * with when the default entry of its own applist says
 * "defaultOpenLock": true; otherwise it opens with the one the object's
 * applist marks. om_link_ran is a program of the applist run from the
 * link (実行): written into the object's metadata as the one it opens
 * with, unless the link keeps to its own. om_link_lock gives the link
 * the applist its object has now (the link's own when the object has
 * none) with "defaultOpenLock" as 'keep' says: E_NOEXS when it names no
 * program, E_LIMIT when the link cannot hold it.
 */
IMPORT BOOL  om_link_locked( CONST T_VOBJ *v );
IMPORT ER    om_link_ran( CONST T_VOBJ *v, CONST UB *app );
IMPORT ER    om_link_lock( T_VOBJ *v, BOOL keep );

/*
 * 固有データ of an applist entry (design 11.3): the string "data" of the
 * entry keyed app, which the system does not read but gives the program
 * as it is started. The link's own applist comes first (lapp, as the
 * link holds it: T_VOBJ's vapplist; NULL none), then the object's;
 * whether the link is fixed to its program (defaultOpenLock) does not
 * matter. The data as long as it is, its \" and \ read, ending in 0, in
 * memory of its own (Kfree it), *p_len its length; NULL when neither
 * says any (or no memory). om_link_lock keeps the link's own data.
 */
IMPORT UB   *om_app_data( CONST TS_UUID *target, CONST UB *lapp, CONST UB *app, SZ *p_len );
IMPORT UB   *om_link_app_data( CONST T_VOBJ *v, CONST UB *app, SZ *p_len );

/*
 * What a link's band says, as the link asks (the name, " : " and the
 * relationship, " (" the program ")", the date), and the object's icon,
 * kept by the store.
 */
IMPORT INT   om_store_label( CONST T_VOBJ *v, UB *buf, INT max );
IMPORT ER    om_store_icon( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h );
IMPORT void  om_store_icon_done( CONST UW *px );

/*
 * Whether a link's object can be found, and whether it is on another
 * volume than host's (NULL: not asked), as TV_ST_* (ts/tadview.h): what
 * T_TVSRC's state says, for the window of a process (ob_ref_vob)
 */
IMPORT UINT  om_store_state_on( CONST T_VOBJ *v, CONST TS_UUID *host );
IMPORT void  om_store_picture_done( CONST UW *px );

/* The icon of an object replaced (an ICO or a PNG; 0 bytes: none), and shown afresh */
IMPORT ER    om_store_set_icon( CONST TS_UUID *id, CONST UB *buf, SZ size );

/* The maker of an object set to the user the caller acts for */
IMPORT ER    om_store_set_maker( CONST TS_UUID *id );

/*
 * One object read or written whole through the object layer (om_obj.c):
 * the metadata, a record, a resource. What is read belongs to the caller
 * and ends in a nought. A record written whole replaces the one there,
 * or is added when it is the next number.
 */
#define OM_REC_MAX	64
IMPORT UB   *om_obj_meta( CONST TS_UUID *id, SZ *p_size );
IMPORT ER    om_obj_meta_put( CONST TS_UUID *id, CONST UB *buf, SZ size );
IMPORT ER    om_obj_meta_put_sys( CONST TS_UUID *id, CONST UB *buf, SZ size );	/* the object's protection not asked */
IMPORT INT   om_obj_records( CONST TS_UUID *id, T_OBREC *buf, INT max );
/* Every record of an object, however many, in a table of its own (Kfree it): how many, or an error */
IMPORT INT   om_obj_records_all( CONST TS_UUID *id, T_OBREC **p_rec );
IMPORT INT   om_key_records_all( ID key, T_OBREC **p_rec );
IMPORT UB   *om_obj_record( CONST TS_UUID *id, INT recno, SZ *p_size );
IMPORT ER    om_obj_record_put( CONST TS_UUID *id, INT recno, UINT rt, UINT sub,
				CONST UB *buf, SZ size );
IMPORT BOOL  om_obj_href( CONST UB *href, TS_UUID *id, CONST UB **p_name );
IMPORT UB   *om_obj_res( CONST TS_UUID *id, CONST UB *name, SZ *p_size );
IMPORT UB   *om_obj_icon( CONST TS_UUID *id, SZ *p_size );	/* the icon, the caller's to Kfree */
IMPORT ER    om_obj_icon_put( CONST TS_UUID *id, CONST UB *buf, SZ size );
IMPORT ER    om_obj_res_put( CONST TS_UUID *id, CONST UB *name, CONST UB *buf, SZ size );
IMPORT INT   om_obj_res_list( CONST TS_UUID *id, UB *buf, SZ size );

/* A link to an object added to a box (a figure of links), when it has none to it */
IMPORT ER    om_obj_link_add( CONST TS_UUID *box, CONST TS_UUID *uuid );

/* The same in a box's record 0 parsed: 1 when the link was added, 0 when it has one, or an error */
IMPORT INT   om_tad_link_add( T_TAD *doc, CONST TS_UUID *uuid );

/* Every link of a box to an object taken out */
IMPORT ER    om_obj_link_del( CONST TS_UUID *box, CONST TS_UUID *uuid );

/* The links of a box made to be one to each of these, in one write */
IMPORT ER    om_obj_links_set( CONST TS_UUID *box, CONST TS_UUID *uuids, INT n );

/* A link added (add) or every link to an object taken out, by the kernel with the system's rights: 1 when written */
IMPORT ER    om_obj_link_sys( CONST TS_UUID *box, CONST TS_UUID *uuid, BOOL add );

/*
 * The lock of an object's changes, over its UUID (om_obj.c): the
 * kernel's own, keeping out no key of the object layer, so that two
 * changes of one object that each read it, change it and write it back
 * wait for each other instead of one being refused (E_BUSY, the second
 * key that keeps writers out) or written over. The changes of a box's
 * links (its record 0) hold its lock -- the calls above, and objfs,
 * which also looks a name up again under it before adding it -- and so
 * do the changes of a file of the POSIX programs: its record 0 and
 * metadata made again (xf_refresh, xf_refile), its mode and the mark of
 * its exec (xf_exec), its name (xf_rename, om_store_rename), and the
 * writes to it; and a record written whole (om_obj_record_put), which
 * the store's saving (om_store_save) takes before the store's lock. A
 * task holding a lock may take it again. The order they are taken in:
 * the boxes, and the object a rename names, in the order of their
 * UUIDs; then the object changed itself; then the store's own lock
 * (om_store). None is taken while the store's lock is held, and no
 * other is taken while that of the object changed is held.
 */
IMPORT ER    om_obj_lock( CONST TS_UUID *uuid );
IMPORT void  om_obj_unlock( CONST TS_UUID *uuid );
#define om_box_lock	om_obj_lock
#define om_box_unlock	om_obj_unlock

/*
 * A real object copied under a new identity and given a name. 'deep'
 * copies what it links to as well; otherwise the copy's links point at
 * the same objects as the original's, and those objects are counted as
 * linked to once more. Answers the copy's
 * identity. The copy is written to the store's directory; nothing of it
 * is read until something opens it.
 */
IMPORT ER    om_store_copy( CONST TS_UUID *src, CONST UB *name,
			    BOOL deep, TS_UUID *p_new );

IMPORT ER    om_store_snapshot( CONST TS_UUID *id, INT recno, UB **p_xml,
				SZ *p_size );
IMPORT T_TAD *om_store_restore( CONST TS_UUID *id, INT recno,
				CONST UB *xml, SZ size );

/*
 * How many links point at each object, kept in its metadata. Saving a
 * record moves the counts of what it links to by what changed; an
 * object no link reaches is a 屑実身.
 *
 *   om_store_bump	one object's count moved (never below nought)
 *   om_store_refs	one object's count; -1 when the metadata has none
 *   om_store_links	what the links of a record's text point at, those
 *			the applists of its links keep in their data too
 *			(design 11.35.3)
 *   om_store_relink	counts moved from one text of a record of 'host' to
 *			another: only those of objects on host's volume
 *			(design 8.3); a NULL host counts every one
 *   om_store_meta_relink the same for two texts of host's metadata: the
 *			links its applist keeps in its data (om_obj_meta_put
 *			calls it)
 *   om_store_objects	every object in the store
 *   om_store_delete	an object nothing links to thrown away for good, with its
 *			files: what it linked to loses those links; when it does
 *			not go, every count is as it was (E_OBJ: something
 *			links to it)
 *   om_store_delete_sys the same with the system's right to delete it
 *			(knl_ob_del_sys): the POSIX layer's, for an object it
 *			made and took the last name of (objfs.c)
 *   om_store_recount	every count made again from the records, with
 *			'roots' -- what the system itself holds -- once each
 *   om_store_forget	what is held of an object in memory, let go
 *   om_store_counts	whether the store of an object counts the links of
 *			its records itself (the native store, design 11.7):
 *			then none of the above moves counts for its links
 */
IMPORT BOOL  om_store_counts( CONST TS_UUID *id );
IMPORT void  om_store_bump( CONST TS_UUID *id, INT more );
IMPORT INT   om_store_refs( CONST TS_UUID *id );
IMPORT INT   om_store_links( CONST UB *buf, SZ len, TS_UUID *ids, INT max );
IMPORT void  om_store_relink( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
			      SZ now_len );
IMPORT void  om_store_meta_relink( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
				   SZ now_len );
IMPORT INT   om_store_objects( TS_UUID *ids, INT max );
IMPORT ER    om_store_delete( CONST TS_UUID *id );
IMPORT ER    om_store_delete_sys( CONST TS_UUID *id );
IMPORT ER    om_store_recount( CONST TS_UUID *roots, INT nroot,
			       INT *p_total, INT *p_changed );
IMPORT void  om_store_forget( CONST TS_UUID *id );

/*
 * A record of the object replaced by another than the store (a program
 * writing it as a file): what the store read of it is read again when
 * next asked for. Any task may call it; nothing in use is freed.
 */
IMPORT void  om_store_outdated( CONST TS_UUID *id, INT recno );

/*
 * The ids of the links of an xmlTAD text of the object 'host' made to
 * say where their objects are (design 8.3): bare for an object of the
 * same volume, the volume's UUID before it for one of another. *p_buf
 * is replaced when the text changes. How many changed.
 */
IMPORT INT   om_link_fix( UB **p_buf, SZ *p_len, CONST TS_UUID *host );

/*
 * The volumes attached changed (design 7.6): what is held of objects
 * that cannot be found now is let go, and so is the memory of those
 * that could not be found before. The windows of what went are to be
 * closed first: a record a window shows is the store's.
 */
IMPORT void  om_store_recheck( void );

/*
 * om_store_lost says whether om_store_recheck lets go of what is held
 * of an object (it cannot be found now). om_store_take takes a record
 * out of the store, the caller's to free with tad_free from then on:
 * for a window that stays open on an object whose disk went. NULL when
 * the store holds no document of it.
 */
IMPORT BOOL   om_store_lost( CONST TS_UUID *id );
IMPORT T_TAD *om_store_take( CONST TS_UUID *id, INT recno );

/* A record as last written, whole; the caller frees it */
IMPORT UB   *om_store_read( CONST TS_UUID *id, INT recno, SZ *p_len );

/* What an object is written on, out of its metadata */
IMPORT ER    om_store_paper( CONST TS_UUID *id, UW *p_colour );

/*
 * A picture beside the records, by the name a record gives it: its
 * pixels as they are kept (not to be freed), and the same written back
 * as a PNG.
 */
IMPORT ER    om_store_picture( CONST UB *href, CONST UW **p_px, INT *p_w,
			       INT *p_h );
IMPORT ER    om_store_put_picture( CONST UB *href, CONST UW *px, INT w, INT h );

/*
 * The band along the top of a virtual object: the height of the object
 * closed (tad_lnk_closed_h), and the least any box of it may be.
 */
IMPORT INT om_band_h( CONST T_VOBJ *vobj );

/*
 * How much taller than its band a virtual object's box has to be before
 * it counts as opened. A closed one is a pixel or two taller than its
 * band from the rounding of whatever laid it out; this is the slack
 * that allows for that and nothing more.
 */
#define OM_OPEN_SLACK	TAD_OPEN_SLACK

/*
 * Draw one that is open: the same band, and the rectangle under it left
 * empty for the caller to draw the real object into. Answers that inner
 * rectangle.
 */
IMPORT ER om_draw_open( INT gid, CONST T_DPRECT *rect, CONST T_VOBJ *vobj,
			T_DPRECT *p_inner );

/*
 * What the caller made of a link to draw it with: the words of its band
 * (the name, then " : " and the relationship, " (" the kind ")" and the
 * date, as the link asks) and the object's own icon, 0x00rrggbb with
 * IMG_CLEAR where it is clear. NULL for either draws the link's own
 * name, or the turned leaf.
 */
typedef struct {
	CONST UB	*text;
	CONST UW	*icon;
	INT		icon_w, icon_h;
	UINT		state;		/* OM_LOOK_*: a 虚身, or on another volume */
} T_OMLOOK;

/* The same bits as TV_ST_GONE and TV_ST_OTHER (ts/tadview.h) */
#define OM_LOOK_GONE	0x0001		/* pale, and nothing inside an opened one */
#define OM_LOOK_OTHER	0x0002		/* its top left corner filled */

/*
 * The room an opened object keeps from its edge when it has no frame,
 * and the same drawing with the caller's words and icon; 'open' says
 * whether it is an opened one.
 */
#define OM_OPEN_MARGIN	10
IMPORT ER om_draw_vob_as( INT gid, CONST T_DPRECT *rect, CONST T_VOBJ *vobj,
			  CONST T_OMLOOK *look, BOOL open, T_DPRECT *p_inner );

/*
 * Show or take back the mark that says a virtual object is picked. It is
 * drawn by inverting, so the same call twice leaves the screen as it
 * was, and nothing needs to be remembered to undo it.
 */
IMPORT ER om_sel_vob( INT gid, ID vid, BOOL on );

/*
 * A document object made (on the volume attached with 'vol', NULL for
 * the first), a record of one read as a document the caller frees, and
 * a document written back with the counts its links owe settled.
 */
IMPORT ER om_cre_obj( CONST char *vol, CONST UB *name, UINT body, TS_UUID *p_uuid );
IMPORT ER om_rea_doc( CONST TS_UUID *uuid, INT recno, CONST T_TADLIM *lim,
		      T_TAD **p_doc );
IMPORT ER om_wri_doc( CONST TS_UUID *uuid, INT recno, T_TAD *doc );

#ifdef __cplusplus
}
#endif

#endif /* __TS_OM_H__ */
