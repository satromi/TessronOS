/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obrec.c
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
#include <ts/obrec.h>
#include <ts/ob.h>
#include <ts/dlog.h>
#include <ts/proc.h>
#include "obj.h"

/* ---------------------------------------------------------------- the metadata */

EXPORT UB *knl_obj_meta( CONST TS_UUID *id, SZ *p_size )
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
EXPORT ER knl_obj_meta_put( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	UB	*was = NULL;
	SZ	was_len = 0;
	BOOL	counts = knl_obj_counts(id);
	ID	key;
	ER	er;

	if ( !counts ) {
		was = knl_obj_meta(id, &was_len);
	}
	key = ob_opn_obj(id, OB_OP_ATRRD | OB_OP_ATRWR);
	if ( key < E_OK ) {
		if ( was != NULL ) Kfree(was);
		return (ER)key;
	}
	er = ob_set_atr(key, buf, size);
	ob_cls_obj(key);
	if ( er >= E_OK && !counts ) {
		knl_obj_meta_relink(id, was, was_len, buf, size);
	}
	if ( was != NULL ) Kfree(was);

	return er;
}

/*
 * knl_obj_meta_put with the system's right: the object's own protection
 * not asked (the name of an object, changed by a change of the box it
 * is in: knl_obj_rename_sys). Opened by the kernel (knl_ob_opn_sys) and
 * written through a key of the caller's for the one call, so that the
 * write is told and followed as any other (ob_set_atr: the kernel's own
 * members kept, the boxes that show the name told)
 */
EXPORT ER knl_obj_meta_put_sys( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	T_OBKHOLD h;
	UB	*was = NULL;
	SZ	was_len = 0;
	BOOL	counts = knl_obj_counts(id);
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
		was = knl_obj_meta(id, &was_len);
	}
	er = ob_set_atr(key, buf, size);
	ob_cls_obj(key);
	if ( er >= E_OK && !counts ) {
		knl_obj_meta_relink(id, was, was_len, buf, size);
	}
	if ( was != NULL ) Kfree(was);

	return er;
}

/* ---------------------------------------------------------------- records */

EXPORT INT knl_obj_records( CONST TS_UUID *id, T_OBREC *buf, INT max )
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
EXPORT INT knl_obj_key_records_all( ID key, T_OBREC **p_rec )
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

EXPORT INT knl_obj_records_all( CONST TS_UUID *id, T_OBREC **p_rec )
{
	INT	n;
	ID	key;

	*p_rec = NULL;
	key = ob_opn_obj(id, OB_OP_ATRRD);
	if ( key < E_OK ) {
		return (INT)key;
	}
	n = knl_obj_key_records_all(key, p_rec);
	ob_cls_obj(key);
	return n;
}

EXPORT UB *knl_obj_key_record( ID key, INT recno, SZ *p_size )
{
	T_OBREC	*rec;
	UB	*buf;
	SZ	size, cap, got, ask, n;
	INT	cnt, i, t;

	for ( t = 0; t < KR_TRIES; t++ ) {
		cnt = knl_obj_key_records_all(key, &rec);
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
EXPORT UB *knl_obj_record( CONST TS_UUID *id, INT recno, SZ *p_size )
{
	UB	*buf;
	ID	key;

	key = ob_opn_obj(id, OB_OP_READ | OB_OP_ATRRD);
	if ( key < E_OK ) {
		return NULL;
	}
	buf = knl_obj_key_record(key, recno, p_size);
	ob_cls_obj(key);
	return buf;
}

/*
 * A record written whole: the one there replaced, or, when it is the
 * next number, added with the type given. Under the object's lock
 * (knl_obj_lock), so that it waits for a change of the object under way
 * -- a file's record 0 made again as it is closed, its mode changed --
 * instead of its key that keeps writers out being refused (E_BUSY).
 */
EXPORT ER knl_obj_record_put( CONST TS_UUID *id, INT recno, UINT rt, UINT sub,
			      CONST UB *buf, SZ size )
{
	T_OBREC	*rec;
	INT	cnt = 0, n;
	ID	key;
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er < E_OK ) {
		return er;
	}
	/* the records counted, one added, the record replaced: no other writer between */
	key = ob_opn_obj(id, OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRRD | OB_O_WEXCL);
	if ( key < E_OK ) {
		knl_obj_unlock(id);
		return (ER)key;
	}
	/* how many records there are, every one counted: the next number is added */
	cnt = knl_obj_key_records_all(key, &rec);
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
	knl_obj_unlock(id);

	return er;
}

/* ---------------------------------------------------------------- resources */

/* "<uuid>_0_1.png": the object, and the resource's name after it */
EXPORT BOOL knl_obj_href( CONST UB *href, TS_UUID *id, CONST UB **p_name )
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
EXPORT UB *knl_obj_res( CONST TS_UUID *id, CONST UB *name, SZ *p_size )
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

EXPORT ER knl_obj_res_put( CONST TS_UUID *id, CONST UB *name, CONST UB *buf, SZ size )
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
EXPORT UB *knl_obj_icon( CONST TS_UUID *id, SZ *p_size )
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
EXPORT ER knl_obj_icon_put( CONST TS_UUID *id, CONST UB *buf, SZ size )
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
EXPORT INT knl_obj_res_list( CONST TS_UUID *id, UB *buf, SZ size )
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
