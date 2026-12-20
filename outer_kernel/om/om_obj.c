/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	om_obj.c
 *	What the store reads and writes of a real object, through the
 *	basic operations of the object layer (design 18.5)
 *
 *	The metadata, a record, a resource, each read whole or written
 *	whole. Each call opens the object with just what it needs, so the
 *	protection is asked every time and a key is never held between
 *	calls: the store keeps what it has read, not the objects open.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/om.h>
#include <ts/ob.h>
#include <ts/tad.h>
#include <ts/fn.h>
#include <ts/wm.h>
#include <ts/dlog.h>
#include <ts/proc.h>
#include "obj/obj.h"		/* the kernel's hold of a box (om_obj_link_sys) */

/* ---------------------------------------------------------------- the metadata */

EXPORT UB *om_obj_meta( CONST TS_UUID *id, SZ *p_size )
{
	UB	*buf = NULL, *fit;
	SZ	n;
	INT	len;
	ID	key;

	key = ob_opn_obj(id, OB_OP_ATRRD);
	if ( key < E_OK ) {
		return NULL;
	}
	/* the metadata whole, however long */
	len = knl_ob_atr_all(key, 0, &buf, NULL);
	ob_cls_obj(key);
	if ( len <= 0 ) {
		if ( buf != NULL ) Kfree(buf);
		return NULL;
	}
	n = (SZ)len;

	/* no more room kept than the text takes */
	fit = (UB *)Kmalloc(n + 1);
	if ( fit != NULL ) {
		knl_memcpy(fit, buf, (INT)n);
		Kfree(buf);
		buf = fit;
	}
	buf[n] = 0;
	if ( p_size != NULL ) {
		*p_size = n;
	}
	return buf;
}

/*
 * The links the applist keeps in its data are links of the object
 * (design 11.35.3): a store that does not count links itself has the
 * counts moved here, as a record written back has them moved.
 */
EXPORT ER om_obj_meta_put( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	UB	*was = NULL;
	SZ	was_len = 0;
	BOOL	counts = om_store_counts(id);
	ID	key;
	ER	er;

	if ( !counts ) {
		was = om_obj_meta(id, &was_len);
	}
	key = ob_opn_obj(id, OB_OP_ATRRD | OB_OP_ATRWR);
	if ( key < E_OK ) {
		if ( was != NULL ) Kfree(was);
		return (ER)key;
	}
	er = ob_set_atr(key, buf, size);
	ob_cls_obj(key);
	if ( er >= E_OK && !counts ) {
		om_store_meta_relink(id, was, was_len, buf, size);
	}
	if ( was != NULL ) Kfree(was);

	return er;
}

/*
 * om_obj_meta_put with the system's right: the object's own protection
 * not asked (the name of an object, changed by a change of the box it
 * is in: om_store_rename_sys). Opened by the kernel (knl_ob_opn_sys) and
 * written through a key of the caller's for the one call, so that the
 * write is told and followed as any other (ob_set_atr: the kernel's own
 * members kept, the boxes that show the name told)
 */
EXPORT ER om_obj_meta_put_sys( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	T_OBKHOLD h;
	UB	*was = NULL;
	SZ	was_len = 0;
	BOOL	counts = om_store_counts(id);
	ID	key, pid;
	ER	er;

	er = knl_ob_opn_sys(id, OB_OP_ATRRD | OB_OP_ATRWR, &h);
	if ( er < E_OK ) {
		return er;
	}
	pid = ts_get_pid();
	key = knl_ob_key_give(&h, ( pid > 0 ) ? pid : 0);
	if ( key <= 0 ) {
		return ( key < 0 ) ? (ER)key : E_SYS;
	}
	if ( !counts ) {
		was = om_obj_meta(id, &was_len);
	}
	er = ob_set_atr(key, buf, size);
	ob_cls_obj(key);
	if ( er >= E_OK && !counts ) {
		om_store_meta_relink(id, was, was_len, buf, size);
	}
	if ( was != NULL ) Kfree(was);

	return er;
}

/* ---------------------------------------------------------------- records */

EXPORT INT om_obj_records( CONST TS_UUID *id, T_OBREC *buf, INT max )
{
	INT	cnt = 0;
	ID	key;
	ER	er;

	key = ob_opn_obj(id, OB_OP_ATRRD);
	if ( key < E_OK ) {
		return (INT)key;
	}
	er = ob_lst_rec(key, buf, max, &cnt);
	ob_cls_obj(key);

	return ( er < E_OK ) ? (INT)er : cnt;
}

/*
 * Every record of an object open as key, however many: a list that came
 * back full is asked for again in twice the room. How many, the table
 * in *p_rec (Kfree it), or an error.
 */
EXPORT INT om_key_records_all( ID key, T_OBREC **p_rec )
{
	T_OBREC	*r;
	INT	room = OM_REC_MAX, cnt;
	ER	er;

	for ( ;; ) {
		r = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * (SZ)room);
		if ( r == NULL ) {
			*p_rec = NULL;
			return E_NOMEM;
		}
		cnt = 0;
		er = ob_lst_rec(key, r, room, &cnt);
		if ( er < E_OK || cnt < room ) break;
		Kfree(r);
		room *= 2;
	}
	if ( er < E_OK ) {
		Kfree(r);
		*p_rec = NULL;
		return (INT)er;
	}
	*p_rec = r;
	return cnt;
}

EXPORT INT om_obj_records_all( CONST TS_UUID *id, T_OBREC **p_rec )
{
	INT	n;
	ID	key;

	*p_rec = NULL;
	key = ob_opn_obj(id, OB_OP_ATRRD);
	if ( key < E_OK ) {
		return (INT)key;
	}
	n = om_key_records_all(key, p_rec);
	ob_cls_obj(key);
	return n;
}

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

LOCAL UB *key_record( ID key, INT recno, SZ *p_size )
{
	T_OBREC	*rec;
	UB	*buf;
	SZ	size, cap, got, ask, n;
	INT	cnt, i, t;

	for ( t = 0; t < KR_TRIES; t++ ) {
		cnt = om_key_records_all(key, &rec);
		if ( cnt < 0 ) {
			return NULL;
		}
		for ( i = 0; i < cnt && rec[i].recno != recno; i++ ) ;
		if ( i == cnt ) {
			Kfree(rec);
			return NULL;
		}
		size = (SZ)rec[i].size;
		Kfree(rec);
		cap = size + size / 4 + 4096;
		buf = (UB *)Kmalloc(cap + 1);
		if ( buf == NULL ) {
			return NULL;
		}
		got = 0;
		while ( got < cap ) {
			ask = cap - got;
			n = 0;
			if ( ob_rea_rec(key, recno, got, buf + got, ask, &n) < E_OK || n <= 0 ) {
				break;
			}
			got += n;
			if ( n < ask && got >= size ) {
				break;		/* its end, in one call */
			}
		}
		if ( got < cap ) {
			buf[got] = 0;
			if ( p_size != NULL ) {
				*p_size = got;
			}
			return buf;
		}
		Kfree(buf);			/* grown past the room: listed again */
	}
	DLOG(OB, (UB *)"om: record %d kept growing while read\n", recno);
	return NULL;
}

/* A record read whole, with a nought after it; the caller owns it */
EXPORT UB *om_obj_record( CONST TS_UUID *id, INT recno, SZ *p_size )
{
	UB	*buf;
	ID	key;

	key = ob_opn_obj(id, OB_OP_READ | OB_OP_ATRRD);
	if ( key < E_OK ) {
		return NULL;
	}
	buf = key_record(key, recno, p_size);
	ob_cls_obj(key);
	return buf;
}

/*
 * A record written whole: the one there replaced, or, when it is the
 * next number, added with the type given. Under the object's lock
 * (om_obj_lock), so that it waits for a change of the object under way
 * -- a file's record 0 made again as it is closed, its mode changed --
 * instead of its key that keeps writers out being refused (E_BUSY).
 */
EXPORT ER om_obj_record_put( CONST TS_UUID *id, INT recno, UINT rt, UINT sub,
			     CONST UB *buf, SZ size )
{
	T_OBREC	*rec;
	INT	cnt = 0, n;
	ID	key;
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = om_obj_lock(id);
	if ( er < E_OK ) {
		return er;
	}
	/* the records counted, one added, the record replaced: no other writer between */
	key = ob_opn_obj(id, OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRRD | OB_O_WEXCL);
	if ( key < E_OK ) {
		om_obj_unlock(id);
		return (ER)key;
	}
	/* how many records there are, every one counted: the next number is added */
	cnt = om_key_records_all(key, &rec);
	er = ( cnt < 0 ) ? (ER)cnt : E_OK;
	if ( cnt >= 0 ) Kfree(rec);
	if ( er >= E_OK && recno == cnt ) {
		er = ob_apd_rec(key, rt, sub, &n);
	} else if ( er >= E_OK && ( recno < 0 || recno > cnt ) ) {
		er = E_PAR;
	}
	/* the bytes replaced in one change: after a cut in the power the
	   record is what it was or what it is now, not part of each */
	if ( er >= E_OK ) {
		er = ob_rpl_rec(key, recno, buf, size);
	}
	ob_cls_obj(key);
	om_obj_unlock(id);

	return er;
}

/* ---------------------------------------------------------------- resources */

/* "<uuid>_0_1.png": the object, and the resource's name after it */
EXPORT BOOL om_obj_href( CONST UB *href, TS_UUID *id, CONST UB **p_name )
{
	char	txt[TS_UUID_STRLEN + 1];
	INT	k;

	for ( k = 0; k < TS_UUID_STRLEN; k++ ) {
		if ( href[k] == 0 ) return FALSE;
		txt[k] = (char)href[k];
	}
	txt[k] = 0;
	if ( ts_str_to_uuid(txt, id) < E_OK
	  || ( href[k] != '_' && href[k] != '.' ) ) {
		return FALSE;
	}
	if ( p_name != NULL ) {
		*p_name = href + k;
	}
	return TRUE;
}

/* A resource read whole; the caller owns it */
EXPORT UB *om_obj_res( CONST TS_UUID *id, CONST UB *name, SZ *p_size )
{
	UB	*buf = NULL, *nb;
	SZ	cap = 0, got = 0;
	ID	key;

	key = ob_opn_obj(id, OB_OP_READ);
	if ( key < E_OK ) {
		return NULL;
	}
	for (;;) {
		SZ	n = 0;

		if ( got == cap ) {
			cap = ( cap == 0 ) ? 16384 : cap * 2;
			nb = (UB *)Kmalloc(cap + 1);
			if ( nb == NULL ) {
				break;
			}
			if ( buf != NULL ) {
				knl_memcpy(nb, buf, got);
				Kfree(buf);
			}
			buf = nb;
		}
		if ( ob_rea_res(key, name, got, buf + got, cap - got, &n) < E_OK || n <= 0 ) {
			break;
		}
		got += n;
	}
	ob_cls_obj(key);
	if ( buf == NULL || got == 0 ) {
		if ( buf != NULL ) Kfree(buf);
		return NULL;
	}
	buf[got] = 0;
	if ( p_size != NULL ) {
		*p_size = got;
	}
	return buf;
}

EXPORT ER om_obj_res_put( CONST TS_UUID *id, CONST UB *name, CONST UB *buf, SZ size )
{
	ID	key;
	ER	er;

	key = ob_opn_obj(id, OB_OP_WRITE);
	if ( key < E_OK ) {
		return (ER)key;
	}
	er = ob_wri_res(key, name, buf, size);
	ob_cls_obj(key);

	return er;
}

/* The icon read whole, the caller's to Kfree; NULL when it has none */
EXPORT UB *om_obj_icon( CONST TS_UUID *id, SZ *p_size )
{
	UB	*buf = NULL;
	SZ	len = 0;
	ID	key;

	key = ob_opn_obj(id, OB_OP_ATRRD);
	if ( key < E_OK ) {
		return NULL;
	}
	if ( ob_get_ico(key, NULL, 0, &len) >= E_OK && len > 0 ) {
		buf = (UB *)Kmalloc(len);
		if ( buf != NULL && ob_get_ico(key, buf, len, &len) < E_OK ) {
			Kfree(buf);
			buf = NULL;
		}
	}
	ob_cls_obj(key);
	if ( buf != NULL && p_size != NULL ) {
		*p_size = len;
	}
	return buf;
}

/* The icon replaced; size 0 takes it away */
EXPORT ER om_obj_icon_put( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	ID	key;
	ER	er;

	key = ob_opn_obj(id, OB_OP_ATRWR);
	if ( key < E_OK ) {
		return (ER)key;
	}
	er = ob_set_ico(key, buf, size);
	ob_cls_obj(key);

	return er;
}

/* The names of an object's resources, each ending in 0: how many */
EXPORT INT om_obj_res_list( CONST TS_UUID *id, UB *buf, SZ size )
{
	INT	cnt = 0;
	ID	key;
	ER	er;

	key = ob_opn_obj(id, OB_OP_ATRRD);
	if ( key < E_OK ) {
		return (INT)key;
	}
	er = ob_lst_res(key, buf, size, &cnt);
	ob_cls_obj(key);

	return ( er < E_OK ) ? 0 : cnt;
}

/* ---------------------------------------------------------------- a box */

/*
 * The links of a box (its record 0) are changed by one caller at a time:
 * a change reads the record, adds or takes out a link and writes it
 * back, and two at once would either keep each other out (the second
 * opening the box to write is refused, E_BUSY) or, one after the other,
 * write back what the other's reading did not have. A caller that
 * changes the links -- the calls below, and objfs, which also looks the
 * new name up again under it, so that a name made twice at once is made
 * once and the other is told it is there -- holds the box's lock for as
 * long, and one that comes meanwhile waits for it. The lock is the
 * kernel's own, over the box's UUID: it keeps out no key of the object
 * layer, so the box can be read, and opened by a window, as before.
 * A task holding it may take it again (objfs holds it around xf_create,
 * which adds the link itself). A caller that takes several boxes takes
 * them in the order of their UUIDs, so that two never wait for each other.
 *
 * The same lock, over any object's UUID (om_obj_lock), is held by the
 * other changes that read an object, change it and write it back: those
 * of a file of the POSIX programs (xf.c, objfs.c), and a rename
 * (om_store_rename), and a record written whole (om_obj_record_put). It
 * is taken after the boxes and before the store's lock, and no other is
 * taken while it is held. The store's saving (om_store_save) takes the
 * object's lock before its own, since om_obj_record_put is called under
 * the store's lock there and a change of a box's links takes the store's
 * lock holding the box's (the name of a new link, om_store_name_dup).
 */
#define BOX_LOCKS	32

typedef struct {
	TS_UUID	box;
	INT	depth;			/* times its holder has taken it */
	INT	refs;			/* the holder and those waiting: the slot is the box's while not 0 */
	ID	mtx;			/* made once, kept */
} T_BOXLK;

LOCAL T_BOXLK	box_lk[BOX_LOCKS];
LOCAL ID	box_lk_mtx = 0;		/* over box_lk */

LOCAL ID mtx_new( void )
{
	T_CMTX	c;

	c.exinf = NULL;
	c.mtxatr = TA_TFIFO | TA_INHERIT;
	c.ceilpri = 0;
	return tk_cre_mtx(&c);
}

/* Whether the calling task holds mtx */
LOCAL BOOL mtx_mine( ID mtx )
{
	T_RMTX	r;

	return (BOOL)( tk_ref_mtx(mtx, &r) >= E_OK && r.htsk == tk_get_tid() );
}

LOCAL T_BOXLK *lk_find( CONST TS_UUID *box )
{
	INT	i;

	for ( i = 0; i < BOX_LOCKS; i++ ) {
		if ( box_lk[i].refs > 0 && ts_uuid_cmp(&box_lk[i].box, box) == 0 ) return &box_lk[i];
	}
	return NULL;
}

EXPORT ER om_obj_lock( CONST TS_UUID *box )
{
	T_BOXLK	*s;
	INT	i;
	ID	id;
	ER	er;

	if ( box_lk_mtx <= 0 ) {
		id = mtx_new();
		if ( id <= 0 ) return (ER)id;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&box_lk_mtx, (UW)id, 0) != 0 ) tk_del_mtx(id);
	}
	for ( ;; ) {
		tk_loc_mtx(box_lk_mtx, TMO_FEVR);
		s = lk_find(box);
		if ( s != NULL && mtx_mine(s->mtx) ) {
			s->depth++;
			tk_unl_mtx(box_lk_mtx);
			return E_OK;
		}
		if ( s == NULL ) {
			for ( i = 0; i < BOX_LOCKS && box_lk[i].refs > 0; i++ ) ;
			if ( i < BOX_LOCKS ) {
				s = &box_lk[i];
				if ( s->mtx <= 0 ) s->mtx = mtx_new();
				if ( s->mtx <= 0 ) {
					er = (ER)s->mtx;
					s->mtx = 0;
					tk_unl_mtx(box_lk_mtx);
					return er;
				}
				s->box = *box;
				s->depth = 0;
			}
		}
		if ( s != NULL ) break;
		/* every slot is another box's, each held by a change under way: one ends soon */
		tk_unl_mtx(box_lk_mtx);
		tk_dly_tsk(1);
	}
	s->refs++;
	id = s->mtx;
	tk_unl_mtx(box_lk_mtx);

	er = tk_loc_mtx(id, TMO_FEVR);
	if ( er < E_OK ) {
		tk_loc_mtx(box_lk_mtx, TMO_FEVR);
		s->refs--;
		tk_unl_mtx(box_lk_mtx);
		return er;
	}
	s->depth = 1;
	return E_OK;
}

EXPORT void om_obj_unlock( CONST TS_UUID *box )
{
	T_BOXLK	*s;

	tk_loc_mtx(box_lk_mtx, TMO_FEVR);
	s = lk_find(box);
	if ( s != NULL && mtx_mine(s->mtx) ) {
		if ( --s->depth <= 0 ) {
			s->depth = 0;
			s->refs--;
			tk_unl_mtx(s->mtx);
		}
	}
	tk_unl_mtx(box_lk_mtx);
}

/*
 * A box taken to change its links: locked, opened keeping other writers
 * out for the whole of the reading and the writing back, and its record
 * 0 parsed; NULL with *p_er when it cannot be (nothing held then)
 */

LOCAL T_TAD *box_take( CONST TS_UUID *box, ID *p_key, ER *p_er )
{
	T_TAD	*doc = NULL;
	UB	*rec;
	SZ	size = 0;
	ID	key;
	ER	er;

	er = om_box_lock(box);
	if ( er < E_OK ) {
		*p_er = er;
		return NULL;
	}
	key = ob_opn_obj(box, OB_OP_READ | OB_OP_WRITE | OB_OP_ATRRD | OB_O_WEXCL);
	if ( key < E_OK ) {
		om_box_unlock(box);
		*p_er = (ER)key;
		return NULL;
	}
	rec = key_record(key, 0, &size);
	if ( rec == NULL ) {
		er = E_NOEXS;
	} else {
		er = tad_parse(rec, size, NULL, &doc);
		Kfree(rec);
	}
	if ( er < E_OK || doc == NULL ) {
		ob_cls_obj(key);
		om_box_unlock(box);
		*p_er = ( er < E_OK ) ? er : E_SYS;
		return NULL;
	}
	*p_key = key;
	*p_er = E_OK;
	return doc;
}

/* A box box_take gave let go: its record 0 written back from doc first when changed; doc freed */
LOCAL ER box_give( CONST TS_UUID *box, ID key, T_TAD *doc, BOOL changed )
{
	UB	*out = NULL;
	SZ	size = 0;
	ER	er = E_OK;

	if ( changed ) {
		(void)tad_write_mem(doc, NULL, 0, &size);
		out = (UB *)Kmalloc(size + 1);
		er = ( out != NULL ) ? tad_write_mem(doc, out, size + 1, &size) : E_NOMEM;
		/* the bytes replaced in one change: a reader sees the old links or the new */
		if ( er >= E_OK ) er = ob_rpl_rec(key, 0, out, size);
		if ( out != NULL ) Kfree(out);
	}
	tad_free(doc);
	ob_cls_obj(key);
	om_box_unlock(box);
	return er;
}

/* How a link a box is given is laid out: its letters, and its place */
#define LINK_CHSZ	14
#define LINK_DISP	( TAD_D_PICT | TAD_D_NAME | TAD_D_FRAME )
#define LINK_PAD	8		/* from the box's left and top */
#define LINK_GAP	8		/* below the link before it */

/*
 * How wide a new closed link to the object is made: its name measured
 * with the system's face at the link's letters (tad_closed_w). The
 * face is left as it was set. With no face yet, or no name, the name
 * is taken to be six letters wide.
 */
LOCAL INT link_w( CONST TS_UUID *uuid, INT room )
{
	UB		*nm;
	T_FNSTATE	st;
	ID		fid;
	INT		w = LINK_CHSZ * 6;

	nm = om_store_name_dup(uuid, NULL);
	if ( nm != NULL ) {
		fn_hold();
		fid = fn_system();
		if ( fid > 0 && fn_state_get(fid, &st) >= E_OK ) {
			if ( fn_set_size(fid, LINK_CHSZ) >= E_OK ) {
				INT	m = fn_width(fid, nm);

				if ( m >= 0 ) w = m;
			}
			(void)fn_state_set(fid, &st);
		}
		fn_release();
		Kfree(nm);
	}

	w = tad_closed_w(LINK_CHSZ, LINK_DISP, w);
	/*
	 * No wider than the window it is put in shows, LINK_PAD from either
	 * edge: a long name is not cut, only drawn shortened in the band
	 * (om_vdraw.c), and the link can be stretched to show more of it
	 */
	if ( room > 0 && w > room - 2 * LINK_PAD ) {
		w = room - 2 * LINK_PAD;
	}
	if ( w < tad_least_w(LINK_CHSZ, LINK_DISP) ) {
		w = tad_least_w(LINK_CHSZ, LINK_DISP);
	}
	return w;
}

/*
 * How wide the window of a box shows: the width kept in its metadata
 * (om_store_window), the main screen's when it keeps none (box NULL too)
 */
LOCAL INT box_room( CONST TS_UUID *box )
{
	T_DPRECT	r;
	INT		w = 0, h = 0;

	if ( box != NULL && om_store_window(box, &r) >= E_OK && r.right > r.left ) {
		return r.right - r.left;
	}
	wm_screen_main(&w, &h);
	return w;
}

/* A new closed link to the object, its top at top, in a window room wide */
LOCAL void link_new( T_VOBJ *v, CONST TS_UUID *uuid, INT top, INT room )
{
	tad_vobj_clear(v);
	v->target = *uuid;
	v->left = LINK_PAD;
	v->top = top;
	v->right = v->left + link_w(uuid, room);
	v->chsz = LINK_CHSZ;
	v->disp = LINK_DISP;
	v->bottom = v->top + tad_lnk_closed_h(v);
	v->frcol = 0x000000;
	v->chcol = 0x000000;
	v->tbcol = 0xffffff;
	v->bgcol = 0xffffff;
	v->height = v->bottom - v->top;
	v->zoom = 100;
}

/*
 * A link to an object added to a box, a figure of links: closed and as
 * wide as the object's name, LINK_GAP below the lowest link there (at
 * LINK_PAD in an empty box). A box that links to it already is left as
 * it is.
 */
LOCAL INT tad_link_add_in( T_TAD *doc, CONST TS_UUID *uuid, INT room )
{
	T_VOBJ	v = { .recno = 0 };
	TS_UUID	id;
	INT	i, n, low = 0;
	ER	er;

	tad_vobj_init(&v);
	n = tad_lnk_count(doc);
	for ( i = 0; i < n; i++ ) {
		if ( tad_lnk_get(doc, i, &v) < E_OK ) continue;
		if ( ts_uuid_cmp(&v.target, uuid) == 0 ) {
			tad_vobj_clear(&v);
			return 0;
		}
		if ( v.bottom > low ) low = v.bottom;
	}
	link_new(&v, uuid, low + LINK_GAP, room);	/* LINK_PAD in an empty box */
	er = tad_lnk_add(doc, &v, &id);
	tad_vobj_clear(&v);
	return ( er < E_OK ) ? (INT)er : 1;
}

EXPORT INT om_tad_link_add( T_TAD *doc, CONST TS_UUID *uuid )
{
	return tad_link_add_in(doc, uuid, box_room(NULL));
}

/* ---------------------------------------------------------------- a box changed in place */

/*
 * A link added to a box or taken out of it without the box's record 0
 * being read into a tree and written whole (design 7.3): the text is
 * looked through as words, the way the store finds the links in it, and
 * only the bytes that change are written (ob_pat_rec). A link is put in
 * before the end tag of the box's body, as tad_lnk_add puts it last
 * there; a link taken out becomes a comment of spaces as long as it was,
 * which the parser keeps and nothing shows. When such comments come to
 * be more than half of a record of more than PAT_PACK bytes, the record
 * is written whole without them. Whatever the words do not settle -- a
 * body that cannot be found, a link's identity written twice, a store
 * that cannot change a record in place -- is left to the tree.
 */
#define PAT_PACK	4096
#define PAT_DEL_MAX	8		/* links to one object taken out in place at once */

/* Whether the bytes at t[i] are the word w */
LOCAL BOOL t_is( CONST UB *t, SZ n, SZ i, CONST char *w )
{
	SZ	k;

	for ( k = 0; w[k] != 0; k++ ) {
		if ( i + k >= n || t[i + k] != (UB)w[k] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL t_blank( UB c )
{
	return (BOOL)( c == ' ' || c == '\t' || c == '\n' || c == '\r' );
}

/* Past the comment at i ("<!--"): after its "-->", n when it has none */
LOCAL SZ t_past_comment( CONST UB *t, SZ n, SZ i )
{
	for ( i += 4; i + 2 < n; i++ ) {
		if ( t[i] == '-' && t[i + 1] == '-' && t[i + 2] == '>' ) return i + 3;
	}
	return n;
}

/* Whether the comment [s, e) is one of spaces this file put for a link taken out */
LOCAL BOOL t_spaces( CONST UB *t, SZ s, SZ e )
{
	SZ	i;

	if ( e - s < 7 ) return FALSE;
	for ( i = s + 4; i < e - 3; i++ ) {
		if ( t[i] != ' ' ) return FALSE;
	}
	return TRUE;
}

/* The '>' of the tag starting at i, its quoted values passed over; n when it has none */
LOCAL SZ t_tag_end( CONST UB *t, SZ n, SZ i )
{
	UB	q = 0;

	for ( ; i < n; i++ ) {
		if ( q != 0 ) {
			if ( t[i] == q ) q = 0;
		} else if ( t[i] == '"' || t[i] == '\'' ) {
			q = t[i];
		} else if ( t[i] == '>' ) {
			return i;
		}
	}
	return n;
}

/* Where the value of attribute name starts in the tag [a, b), its length in *p_len; -1 when it has none */
LOCAL SZ t_attr( CONST UB *t, SZ a, SZ b, CONST char *name, SZ *p_len )
{
	SZ	i, k, m;

	for ( m = 0; name[m] != 0; m++ ) ;

	for ( i = a; i + m + 2 < b; i++ ) {
		if ( !t_blank(t[i]) ) continue;
		for ( k = 0; k < m && t[i + 1 + k] == (UB)name[k]; k++ ) ;
		if ( k == m && t[i + 1 + m] == '=' && t[i + 2 + m] == '"' ) {
			for ( k = i + 3 + m; k < b && t[k] != '"'; k++ ) ;
			*p_len = k - ( i + 3 + m );
			return i + 3 + m;
		}
	}
	return -1;
}

/* One <link> element of a box's text: where it starts and ends, its tag, what it points at */
typedef struct {
	SZ	s, e;			/* the element, [s, e) */
	SZ	te;			/* its start tag's '>' */
	TS_UUID	target;
	BOOL	has_target;
	INT	bottom;
} TLINK;

/* The next link at or after *p_at, comments passed over: FALSE when there is none */
LOCAL BOOL t_next_link( CONST UB *t, SZ n, SZ *p_at, TLINK *l )
{
	SZ	i = *p_at, j, v, vl = 0, k;
	char	us[TS_UUID_STRLEN + 1];

	while ( i < n ) {
		if ( t[i] != '<' ) {
			i++;
			continue;
		}
		if ( t_is(t, n, i, "<!--") ) {
			i = t_past_comment(t, n, i);
			continue;
		}
		if ( !t_is(t, n, i, "<link") || i + 5 >= n || !( t_blank(t[i + 5]) || t[i + 5] == '/' || t[i + 5] == '>' ) ) {
			i++;
			continue;
		}
		j = t_tag_end(t, n, i);
		if ( j >= n ) return FALSE;
		l->s = i;
		l->te = j;
		if ( t[j - 1] == '/' ) {
			l->e = j + 1;
		} else {
			for ( k = j + 1; k < n && !t_is(t, n, k, "</link>"); k++ ) ;
			if ( k >= n ) return FALSE;
			l->e = k + 7;
		}
		l->has_target = FALSE;
		v = t_attr(t, i, j, "id", &vl);
		if ( v >= 0 ) {
			/* [machine/][volume/]target_record.xtad: the UUID after the last '/' */
			for ( k = v + vl; k > v && t[k - 1] != '/'; k-- ) ;
			if ( v + vl - k >= TS_UUID_STRLEN ) {
				knl_memcpy(us, t + k, TS_UUID_STRLEN);
				us[TS_UUID_STRLEN] = 0;
				l->has_target = (BOOL)( ts_str_to_uuid(us, &l->target) >= E_OK );
			}
		}
		l->bottom = 0;
		v = t_attr(t, i, j, "vobjbottom", &vl);
		if ( v >= 0 ) {
			BOOL	neg = ( vl > 0 && t[v] == '-' );
			INT	b = 0;

			for ( k = v + ( neg ? 1 : 0 ); k < v + vl && t[k] >= '0' && t[k] <= '9'; k++ ) {
				b = b * 10 + ( t[k] - '0' );
			}
			l->bottom = neg ? -b : b;
		}
		*p_at = l->e;
		return TRUE;
	}
	return FALSE;
}

/* How many times the bytes [s, s + len) of t are in t */
LOCAL INT t_count( CONST UB *t, SZ n, CONST UB *w, SZ len )
{
	SZ	i, k;
	INT	c = 0;

	for ( i = 0; i + len <= n; i++ ) {
		for ( k = 0; k < len && t[i + k] == w[k]; k++ ) ;
		if ( k == len ) c++;
	}
	return c;
}

/*
 * The body's end tag: where it starts, the body's name in name (room
 * for 16); -1 when the text has no body to add to
 */
LOCAL SZ t_body_end( CONST UB *t, SZ n, char *name )
{
	SZ	i = 0, j, k, m;
	BOOL	in_tad = FALSE;

	while ( i < n ) {
		if ( t[i] != '<' ) {
			i++;
			continue;
		}
		if ( t_is(t, n, i, "<!--") ) {
			i = t_past_comment(t, n, i);
			continue;
		}
		if ( t_is(t, n, i, "<?") ) {
			i = t_tag_end(t, n, i) + 1;
			continue;
		}
		j = t_tag_end(t, n, i);
		if ( j >= n || t[i + 1] == '/' ) return -1;
		for ( m = 0; i + 1 + m < j && !t_blank(t[i + 1 + m]) && t[i + 1 + m] != '/' && t[i + 1 + m] != '>'; m++ ) ;
		if ( !in_tad ) {
			if ( m != 3 || !t_is(t, n, i, "<tad") ) return -1;
			in_tad = TRUE;
			i = j + 1;
			continue;
		}
		if ( ( m == 5 && t_is(t, n, i, "<paper") ) || ( m == 9 && t_is(t, n, i, "<docmargin") ) ) {
			/* given ahead of the body: passed over whole */
			if ( t[j - 1] == '/' ) {
				i = j + 1;
				continue;
			}
			for ( k = j + 1; k + m + 3 <= n && !( t[k] == '<' && t[k + 1] == '/' && t_is(t, n, k + 2, m == 5 ? "paper>" : "docmargin>") ); k++ ) ;
			i = k + m + 3;
			continue;
		}
		if ( t[j - 1] == '/' || m > 15 ) return -1;	/* an empty body: the tree adds to it */
		knl_memcpy(name, t + i + 1, m);
		name[m] = 0;
		/* its end tag: the last of its name */
		for ( k = n - ( m + 3 ); k > j; k-- ) {
			if ( t[k] == '<' && t[k + 1] == '/' && t_is(t, n, k + 2, name) && t[k + 2 + m] == '>' ) {
				return k;
			}
		}
		return -1;
	}
	return -1;
}

#define TAD_MINI_HEAD	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<"

/* The text of a new link to uuid with its top at top, a newline after it, in a body of that name */
LOCAL UB *link_text( CONST TS_UUID *uuid, INT top, INT room, CONST char *bname, SZ *p_len )
{
	UB	mini[128];
	T_TAD	*doc = NULL;
	T_TADNODE *nd;
	T_VOBJ	v = { .recno = 0 };
	TS_UUID	id;
	UB	*out = NULL;
	SZ	n = 0, k = 0, i;
	ER	er;

	k = 0;
	/* a document of the body alone, as tad_parse takes one */
	for ( i = 0; TAD_MINI_HEAD[i] != 0; i++ ) mini[k++] = (UB)TAD_MINI_HEAD[i];
	for ( i = 0; bname[i] != 0; i++ ) mini[k++] = (UB)bname[i];
	for ( i = 0; ">\n</"[i] != 0; i++ ) mini[k++] = (UB)">\n</"[i];
	for ( i = 0; bname[i] != 0; i++ ) mini[k++] = (UB)bname[i];
	for ( i = 0; ">\n</tad>\n"[i] != 0; i++ ) mini[k++] = (UB)">\n</tad>\n"[i];
	mini[k] = 0;
	er = tad_parse(mini, k, NULL, &doc);
	if ( er < E_OK || doc == NULL ) {
		return NULL;
	}
	tad_vobj_init(&v);
	link_new(&v, uuid, top, room);
	er = tad_lnk_add(doc, &v, &id);
	tad_vobj_clear(&v);
	nd = NULL;
	if ( er >= E_OK && tad_body(doc) != NULL ) {
		for ( nd = tad_body(doc)->first; nd != NULL; nd = nd->next ) {
			if ( nd->kind == TAD_ND_ELEM && nd->name != NULL && t_is(nd->name, 5, 0, "link") && nd->name[4] == 0 ) break;
		}
	}
	if ( nd != NULL ) {
		(void)tad_write_node(nd, NULL, 0, &n);
		out = ( n > 0 ) ? (UB *)Kmalloc(n + 2) : NULL;
		if ( out != NULL && tad_write_node(nd, out, n + 1, &n) >= E_OK ) {
			out[n++] = '\n';
			*p_len = n;
		} else if ( out != NULL ) {
			Kfree(out);
			out = NULL;
		}
	}
	tad_free(doc);
	return out;
}

/* A box locked and opened keeping other writers out, as box_take opens it */
LOCAL ID box_key( CONST TS_UUID *box, ER *p_er )
{
	ID	key;

	*p_er = om_box_lock(box);
	if ( *p_er < E_OK ) {
		return 0;
	}
	key = ob_opn_obj(box, OB_OP_READ | OB_OP_WRITE | OB_OP_ATRRD | OB_O_WEXCL);
	if ( key < E_OK ) {
		om_box_unlock(box);
		*p_er = (ER)key;
		return 0;
	}
	return key;
}

LOCAL void box_unkey( CONST TS_UUID *box, ID key )
{
	ob_cls_obj(key);
	om_box_unlock(box);
}

/* A link to uuid added in place: 1 added, 0 there already, E_NOSPT when the tree is to do it */
LOCAL ER pat_link_add( CONST TS_UUID *box, ID key, CONST TS_UUID *uuid )
{
	UB	*t, *lt, *buf;
	SZ	n = 0, at = 0, pos, ln = 0;
	TLINK	l;
	INT	low = 0;
	char	bname[16];
	ER	er;

	t = key_record(key, 0, &n);
	if ( t == NULL ) {
		return E_NOSPT;
	}
	while ( t_next_link(t, n, &at, &l) ) {
		if ( l.has_target && ts_uuid_cmp(&l.target, uuid) == 0 ) {
			Kfree(t);
			return 0;
		}
		if ( l.bottom > low ) low = l.bottom;
	}
	pos = t_body_end(t, n, bname);
	lt = ( pos >= 0 ) ? link_text(uuid, low + LINK_GAP, box_room(box), bname, &ln) : NULL;
	if ( lt == NULL ) {
		Kfree(t);
		return E_NOSPT;
	}
	/* the link, and after it what followed the body's last child */
	buf = (UB *)Kmalloc(ln + ( n - pos ) + 1);
	if ( buf == NULL ) {
		er = E_NOMEM;
	} else {
		knl_memcpy(buf, lt, ln);
		knl_memcpy(buf + ln, t + pos, n - pos);
		er = ob_pat_rec(key, 0, (UD)n, (UD)pos, buf, ln + ( n - pos ), TRUE);
		Kfree(buf);
	}
	Kfree(lt);
	Kfree(t);
	return ( er >= E_OK ) ? 1 : er;
}

/*
 * Every link to uuid taken out in place: how many went, E_NOSPT when the
 * tree is to do it. The whitespace after a link goes with it, as
 * tad_lnk_del takes it.
 */
LOCAL ER pat_link_del( ID key, CONST TS_UUID *uuid )
{
	UB	*t, *c;
	SZ	n = 0, at = 0, blanks = 0, i, k, vl = 0, v;
	SZ	s[PAT_DEL_MAX], e[PAT_DEL_MAX];
	TLINK	l;
	INT	cnt = 0, j;
	ER	er = E_OK;

	t = key_record(key, 0, &n);
	if ( t == NULL ) {
		return E_NOSPT;
	}
	while ( t_next_link(t, n, &at, &l) ) {
		if ( !l.has_target || ts_uuid_cmp(&l.target, uuid) != 0 ) continue;
		v = t_attr(t, l.s, l.te, "vobjid", &vl);
		if ( cnt == PAT_DEL_MAX || ( v >= 0 && t_count(t, n, t + v, vl) != 1 ) ) {
			Kfree(t);
			return E_NOSPT;		/* an identity written twice: the store's table is made again */
		}
		for ( k = l.e; k < n && t_blank(t[k]); k++ ) ;
		s[cnt] = l.s;
		e[cnt] = ( k >= n || t[k] == '<' ) ? k : l.e;
		cnt++;
	}
	if ( cnt == 0 ) {
		Kfree(t);
		return 0;
	}
	for ( i = 0; i < n; ) {
		if ( t_is(t, n, i, "<!--") ) {
			k = t_past_comment(t, n, i);
			if ( t_spaces(t, i, k) ) blanks += k - i;
			i = k;
		} else {
			i++;
		}
	}
	for ( j = 0; j < cnt; j++ ) blanks += e[j] - s[j];
	if ( n > PAT_PACK && blanks * 2 > n ) {
		/* packed: the record written whole without the links that go and the spaces */
		c = (UB *)Kmalloc(n + 1);
		if ( c == NULL ) {
			Kfree(t);
			return E_NOMEM;
		}
		for ( i = 0, k = 0, j = 0; i < n; ) {
			if ( j < cnt && i == s[j] ) {
				i = e[j++];
			} else if ( t_is(t, n, i, "<!--") && t_spaces(t, i, t_past_comment(t, n, i)) ) {
				i = t_past_comment(t, n, i);
			} else {
				c[k++] = t[i++];
			}
		}
		er = ob_rpl_rec(key, 0, c, k);
		Kfree(c);
	} else {
		/* each a comment of spaces, the last first so that the places before stay */
		for ( j = cnt - 1; j >= 0 && er >= E_OK; j-- ) {
			SZ	len = e[j] - s[j];

			c = (UB *)Kmalloc(len);
			if ( c == NULL ) {
				er = E_NOMEM;
				break;
			}
			knl_memset(c, ' ', len);
			c[0] = '<'; c[1] = '!'; c[2] = '-'; c[3] = '-';
			c[len - 3] = '-'; c[len - 2] = '-'; c[len - 1] = '>';
			er = ob_pat_rec(key, 0, (UD)n, (UD)s[j], c, len, FALSE);
			Kfree(c);
		}
	}
	Kfree(t);
	return ( er >= E_OK ) ? cnt : er;
}

EXPORT ER om_obj_link_add( CONST TS_UUID *box, CONST TS_UUID *uuid )
{
	T_TAD	*doc;
	INT	added;
	ID	key = 0;
	ER	er;

	/* in place first; the tree when that cannot */
	key = box_key(box, &er);
	if ( key <= 0 ) {
		return er;
	}
	er = pat_link_add(box, key, uuid);
	box_unkey(box, key);
	if ( er != E_NOSPT ) {
		return ( er < E_OK ) ? er : E_OK;
	}
	key = 0;

	doc = box_take(box, &key, &er);
	if ( doc == NULL ) {
		return er;
	}
	added = tad_link_add_in(doc, uuid, box_room(box));
	er = box_give(box, key, doc, added > 0);
	return ( added < 0 ) ? (ER)added : er;
}

/* Every link of a box to an object taken out */
EXPORT ER om_obj_link_del( CONST TS_UUID *box, CONST TS_UUID *uuid )
{
	T_TAD	*doc;
	T_VOBJ	v = { .recno = 0 };
	INT	i, gone = 0;
	ID	key = 0;
	ER	er;

	key = box_key(box, &er);
	if ( key <= 0 ) {
		return er;
	}
	er = pat_link_del(key, uuid);
	box_unkey(box, key);
	if ( er != E_NOSPT ) {
		return ( er < E_OK ) ? er : E_OK;
	}
	key = 0;

	doc = box_take(box, &key, &er);
	if ( doc == NULL ) {
		return er;
	}
	tad_vobj_init(&v);
	for ( i = tad_lnk_count(doc) - 1; i >= 0; i-- ) {
		if ( tad_lnk_get(doc, i, &v) >= E_OK && ts_uuid_cmp(&v.target, uuid) == 0
		  && tad_lnk_del(doc, &v.vobjid) >= E_OK ) {
			gone++;
		}
	}
	tad_vobj_clear(&v);
	er = box_give(box, key, doc, gone > 0);
	return er;
}

/*
 * Record 0 of a box held by the kernel (knl_ob_opn_sys) read whole, with
 * a nought after it, as key_record reads it through a key; the caller
 * owns it
 */
LOCAL UB *hold_record( CONST T_OBKHOLD *h, SZ *p_size )
{
	T_OBREC	rec[8];
	UB	*buf;
	SZ	size, cap, got, ask, n;
	INT	cnt, i, t;

	for ( t = 0; t < KR_TRIES; t++ ) {
		cnt = 0;
		if ( knl_ob_hold_lst_rec(h, rec, 8, &cnt) < E_OK ) {
			return NULL;
		}
		for ( i = 0; i < cnt && i < 8 && rec[i].recno != 0; i++ ) ;
		if ( i == cnt || i == 8 ) {
			return NULL;
		}
		size = (SZ)rec[i].size;
		cap = size + size / 4 + 4096;
		buf = (UB *)Kmalloc(cap + 1);
		if ( buf == NULL ) {
			return NULL;
		}
		got = 0;
		while ( got < cap ) {
			ask = cap - got;
			n = 0;
			if ( knl_ob_hold_rea_rec(h, 0, got, buf + got, ask, &n) < E_OK || n <= 0 ) {
				break;
			}
			got += n;
			if ( n < ask && got >= size ) {
				break;		/* its end, in one call */
			}
		}
		if ( got < cap ) {
			buf[got] = 0;
			*p_size = got;
			return buf;
		}
		Kfree(buf);			/* grown past the room: listed again */
	}
	return NULL;
}

/*
 * A link to an object added to a box (add), or every link to it taken
 * out, by the kernel with the system's rights whichever task asks: a box
 * the system keeps (dev) changed for what a program did (a pseudo
 * terminal opened or closed). The box is held, not opened as a key of
 * the caller's process, and let go before this returns. Under the box's
 * lock, as om_obj_link_add and om_obj_links_set change it, so that it
 * comes out the same whichever of them changes it last: adding a link
 * there is and taking out one there is not change nothing. 1 when the
 * box's record was written, E_OK when it already was as asked.
 */
EXPORT ER om_obj_link_sys( CONST TS_UUID *box, CONST TS_UUID *uuid, BOOL add )
{
	T_OBKHOLD	h;
	T_TAD		*doc = NULL;
	T_VOBJ		v = { .recno = 0 };
	UB		*rec, *out;
	SZ		size = 0;
	INT		i, changed = 0;
	ER		er;

	if ( box == NULL || uuid == NULL ) {
		return E_PAR;
	}
	er = om_box_lock(box);
	if ( er < E_OK ) {
		return er;
	}
	er = knl_ob_opn_sys(box, OB_OP_READ | OB_OP_WRITE | OB_OP_ATRRD | OB_O_WEXCL, &h);
	if ( er < E_OK ) {
		om_box_unlock(box);
		return er;
	}
	rec = hold_record(&h, &size);
	if ( rec == NULL ) {
		er = E_NOEXS;
	} else {
		er = tad_parse(rec, size, NULL, &doc);
		Kfree(rec);
	}
	if ( er >= E_OK && doc != NULL ) {
		if ( add ) {
			changed = tad_link_add_in(doc, uuid, box_room(box));
			if ( changed < 0 ) er = (ER)changed;
		} else {
			tad_vobj_init(&v);
			for ( i = tad_lnk_count(doc) - 1; i >= 0; i-- ) {
				if ( tad_lnk_get(doc, i, &v) >= E_OK && ts_uuid_cmp(&v.target, uuid) == 0
				  && tad_lnk_del(doc, &v.vobjid) >= E_OK ) {
					changed++;
				}
			}
			tad_vobj_clear(&v);
		}
		if ( er >= E_OK && changed > 0 ) {
			(void)tad_write_mem(doc, NULL, 0, &size);
			out = (UB *)Kmalloc(size + 1);
			er = ( out != NULL ) ? tad_write_mem(doc, out, size + 1, &size) : E_NOMEM;
			/* the bytes replaced in one change: a reader sees the old links or the new */
			if ( er >= E_OK ) er = knl_ob_hold_rpl_rec(&h, 0, out, size);
			if ( out != NULL ) Kfree(out);
		}
	} else if ( er >= E_OK ) {
		er = E_SYS;
	}
	if ( doc != NULL ) tad_free(doc);
	knl_ob_key_drop(&h);
	om_box_unlock(box);
	if ( er < E_OK ) {
		return er;
	}
	return ( changed > 0 ) ? 1 : E_OK;
}

/*
 * The links of a box made to be one to each of the objects given, in one
 * write: links to others taken out, those it has kept where they are,
 * the missing ones added below the lowest. E_OK at once when it has
 * them all already.
 */
EXPORT ER om_obj_links_set( CONST TS_UUID *box, CONST TS_UUID *uuids, INT n )
{
	T_TAD	*doc;
	T_VOBJ	v = { .recno = 0 };
	TS_UUID	id;
	BOOL	*have;
	INT	i, j, low = 0, changed = 0, room;
	ID	key = 0;
	ER	er;

	doc = box_take(box, &key, &er);
	if ( doc == NULL ) {
		return er;
	}
	room = box_room(box);
	have = (BOOL *)Kcalloc((size_t)( n + 1 ), sizeof(BOOL));
	if ( have == NULL ) {
		(void)box_give(box, key, doc, FALSE);
		return E_NOMEM;
	}
	tad_vobj_init(&v);
	for ( i = tad_lnk_count(doc) - 1; i >= 0; i-- ) {
		if ( tad_lnk_get(doc, i, &v) < E_OK ) continue;
		for ( j = 0; j < n && ts_uuid_cmp(&v.target, &uuids[j]) != 0; j++ ) ;
		if ( j == n || have[j] ) {
			if ( tad_lnk_del(doc, &v.vobjid) >= E_OK ) changed++;
		} else {
			have[j] = TRUE;
			if ( v.bottom > low ) low = v.bottom;
		}
	}
	for ( j = 0; j < n; j++ ) {
		if ( have[j] ) continue;
		link_new(&v, &uuids[j], low + LINK_GAP, room);
		low = v.bottom;
		if ( tad_lnk_add(doc, &v, &id) >= E_OK ) changed++;
	}
	tad_vobj_clear(&v);
	Kfree(have);
	return box_give(box, key, doc, changed > 0);
}
