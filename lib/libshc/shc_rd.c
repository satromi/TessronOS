/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shc_rd.c
 *	Reading a content object from any process, and finding its
 *	elements by a point, a region, the selection or an ID (ts/shc.h,
 *	design 10.11.3)
 *
 *	The reader keeps a copy of the header, the slots and the R-tree as
 *	of one operation, and reads them again only when the serial moved
 *	(shc_snap). The writer writes SHC_R_BUSY first and the header last
 *	(shc_wr.c), so the copy is one operation's whole when, after the
 *	header and the others were read, BUSY still says the header's
 *	serial; otherwise the writer was in the middle of the next one,
 *	and they are read again. The xmlTAD is not copied: an element's is
 *	read when it is asked for, and kept only if BUSY has not moved
 *	since the copy was made.
 */

#include <ts/tvport.h>
#include <ts/ob.h>
#include <ts/shc.h>

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

#define TRIES		50		/* reads begun again before giving up (E_BUSY) */

struct t_shcrd {
	ID		key;
	BOOL		bywin;		/* opened by the window win */
	TS_UUID		win;
	BOOL		have;		/* head and the copies are of one operation */
	T_SHCHEAD	head;
	T_SHCELEM	*el;
	UW		elcap;		/* slots room is had for */
	T_SHCRNODE	*tn;
	UW		tncap;
};

/* ---------------------------------------------------------------- opening */

EXPORT ER shc_open_obj( CONST TS_UUID *content, T_SHCRD **p_rd )
{
	T_SHCRD	*rd;
	ID	k;

	if ( content == NULL || p_rd == NULL ) {
		return E_PAR;
	}
	*p_rd = NULL;
	k = ob_opn_obj(content, OB_OP_R);
	if ( k <= 0 ) {
		return ( k < 0 ) ? (ER)k : E_NOEXS;
	}
	rd = (T_SHCRD *)Kcalloc(1, sizeof(T_SHCRD));
	if ( rd == NULL ) {
		(void)ob_cls_obj(k);
		return E_NOMEM;
	}
	rd->key = k;
	*p_rd = rd;
	return E_OK;
}

EXPORT ER shc_open_key( ID key, T_SHCRD **p_rd )
{
	T_SHCRD	*rd;

	if ( key <= 0 || p_rd == NULL ) {
		return E_PAR;
	}
	*p_rd = NULL;
	rd = (T_SHCRD *)Kcalloc(1, sizeof(T_SHCRD));
	if ( rd == NULL ) {
		(void)ob_cls_obj(key);
		return E_NOMEM;
	}
	rd->key = key;
	*p_rd = rd;
	return E_OK;
}

EXPORT ER shc_open( CONST TS_UUID *win, T_SHCRD **p_rd )
{
	T_OBWCONT	c;
	SZ		got = 0;
	ID		k;
	ER		er;
	INT		i;

	if ( win == NULL || p_rd == NULL ) {
		return E_PAR;
	}
	*p_rd = NULL;
	k = ob_opn_obj(win, OB_OP_R);
	if ( k <= 0 ) {
		return ( k < 0 ) ? (ER)k : E_NOEXS;
	}
	knl_memset(&c, 0, sizeof(c));
	er = ob_rea_rec(k, OB_WR_CONTENT, 0, &c, sizeof(c), &got);
	(void)ob_cls_obj(k);
	if ( er < E_OK ) {
		return er;
	}
	for ( i = 0; i < (INT)sizeof(c.content); i++ ) {
		if ( ((UB *)&c.content)[i] != 0 ) break;
	}
	if ( got < (SZ)sizeof(c) || i == (INT)sizeof(c.content) ) {
		return E_NOEXS;			/* the window shows no content object */
	}
	er = shc_open_obj(&c.content, p_rd);
	if ( er >= E_OK ) {
		(*p_rd)->bywin = TRUE;
		(*p_rd)->win = *win;
	}
	return er;
}

/* The writer gone: it said so, or the window it wrote for is no more */
LOCAL BOOL writer_gone( T_SHCRD *rd )
{
	T_OBREF	ref;

	if ( rd->have && ( rd->head.what & SHC_W_END ) != 0 ) {
		return TRUE;
	}
	return (BOOL)( rd->bywin && ob_ref_obj(&rd->win, &ref) == E_NOEXS );
}

EXPORT void shc_close( T_SHCRD *rd )
{
	if ( rd == NULL ) {
		return;
	}
	(void)ob_cls_obj(rd->key);
	FREE(rd->el);
	FREE(rd->tn);
	FREE(rd);
}

EXPORT ID shc_key( CONST T_SHCRD *rd )
{
	return ( rd != NULL ) ? rd->key : 0;
}

EXPORT CONST T_SHCHEAD *shc_head( CONST T_SHCRD *rd )
{
	return ( rd != NULL && rd->have ) ? &rd->head : NULL;
}

/* ---------------------------------------------------------------- the copy */

LOCAL ER read_all( ID key, INT recno, void *buf, SZ size )
{
	SZ	got = 0;
	ER	er;

	if ( size == 0 ) {
		return E_OK;
	}
	er = ob_rea_rec(key, recno, 0, buf, size, &got);
	if ( er < E_OK ) {
		return er;
	}
	return ( got == size ) ? E_OK : E_BUSY;	/* shorter: written anew under us */
}

LOCAL BOOL grow( void **p, UW *cap, UW want, SZ unit )
{
	void	*np;
	UW	ncap;

	if ( want <= *cap ) {
		return TRUE;
	}
	ncap = ( *cap < 64 ) ? 64 : *cap;
	while ( ncap < want ) ncap *= 2;
	np = Krealloc(*p, (size_t)( unit * (SZ)ncap ));
	if ( np == NULL ) {
		return FALSE;
	}
	*p = np;
	*cap = ncap;
	return TRUE;
}

LOCAL ER busy_is( ID key, UW serial )
{
	UW	b = 0;
	SZ	got = 0;
	ER	er;

	er = ob_rea_rec(key, SHC_R_BUSY, 0, &b, sizeof(b), &got);
	if ( er < E_OK ) {
		return er;
	}
	return ( got == sizeof(b) && b == serial ) ? E_OK : E_BUSY;
}

EXPORT ER shc_snap( T_SHCRD *rd )
{
	T_SHCHEAD	h;
	INT		t;
	ER		er = E_BUSY;

	if ( rd == NULL ) {
		return E_PAR;
	}
	for ( t = 0; t < TRIES; t++ ) {
		if ( t > 0 ) tk_dly_tsk(1);
		er = read_all(rd->key, SHC_R_HEAD, &h, sizeof(h));
		if ( er == E_BUSY ) continue;
		if ( er < E_OK ) return ( er == E_ID || er == E_NOEXS ) ? E_NOEXS : er;
		if ( h.magic != SHC_MAGIC || h.version != SHC_VERSION ) {
			return E_OBJ;
		}
		if ( rd->have && h.serial == rd->head.serial ) {
			return writer_gone(rd) ? E_NOEXS : E_OK;	/* nothing new */
		}
		if ( h.nslot > SHC_SLOTS_MAX ) {
			return E_OBJ;
		}
		if ( !grow((void **)&rd->el, &rd->elcap, h.nslot, sizeof(T_SHCELEM))
		  || !grow((void **)&rd->tn, &rd->tncap, h.tnode, sizeof(T_SHCRNODE)) ) {
			return E_NOMEM;
		}
		rd->have = FALSE;
		er = read_all(rd->key, SHC_R_ELEM, rd->el, (SZ)( sizeof(T_SHCELEM) * h.nslot ));
		if ( er >= E_OK ) er = read_all(rd->key, SHC_R_TREE, rd->tn, (SZ)( sizeof(T_SHCRNODE) * h.tnode ));
		if ( er >= E_OK ) er = busy_is(rd->key, h.serial);
		if ( er == E_BUSY ) continue;
		if ( er < E_OK ) return er;
		rd->head = h;
		rd->have = TRUE;
		return writer_gone(rd) ? E_NOEXS : E_OK;
	}
	return er;
}

/* ---------------------------------------------------------------- elements */

LOCAL CONST T_SHCELEM *elem_of( CONST T_SHCRD *rd, UW id )
{
	UW	s = SHC_ID_SLOT(id);

	if ( rd == NULL || !rd->have || id == 0 || s >= rd->head.nslot || rd->el[s].id != id ) {
		return NULL;
	}
	return &rd->el[s];
}

EXPORT CONST T_SHCELEM *shc_elem( CONST T_SHCRD *rd, UW id )
{
	return elem_of(rd, id);
}

/* What was found, gathered to be put in order */
typedef struct {
	CONST T_SHCRD	*rd;
	UW		*id;
	INT		n, cap;
	BOOL		oom;
} FOUND;

LOCAL BOOL found_add( FOUND *f, UW id )
{
	if ( f->n == f->cap ) {
		INT	ncap = ( f->cap < 64 ) ? 64 : f->cap * 2;
		UW	*ni = (UW *)Krealloc(f->id, sizeof(UW) * (SZ)ncap);

		if ( ni == NULL ) {
			f->oom = TRUE;
			return FALSE;
		}
		f->id = ni;
		f->cap = ncap;
	}
	f->id[f->n++] = id;
	return TRUE;
}

LOCAL BOOL on_box( void *arg, UW ref, CONST T_SHCRECT *box )
{
	FOUND	*f = (FOUND *)arg;

	(void)box;
	if ( elem_of(f->rd, ref) == NULL ) {
		return TRUE;			/* a tree half a step behind its slots cannot be: passed over */
	}
	return found_add(f, ref);
}

LOCAL UW ord_of( CONST T_SHCRD *rd, UW id )
{
	return rd->el[SHC_ID_SLOT(id)].ord;
}

/* Sorted by ord, from the back, by heapsort: no recursion and no memory */
LOCAL void sift( CONST T_SHCRD *rd, UW *a, INT i, INT n )
{
	for ( ;; ) {
		INT	c = 2 * i + 1;
		UW	t;

		if ( c >= n ) return;
		if ( c + 1 < n && ord_of(rd, a[c + 1]) > ord_of(rd, a[c]) ) c++;
		if ( ord_of(rd, a[c]) <= ord_of(rd, a[i]) ) return;
		t = a[c];
		a[c] = a[i];
		a[i] = t;
		i = c;
	}
}

LOCAL void sort_ord( CONST T_SHCRD *rd, UW *a, INT n )
{
	INT	i;

	for ( i = n / 2 - 1; i >= 0; i-- ) sift(rd, a, i, n);
	for ( i = n - 1; i > 0; i-- ) {
		UW	t = a[0];

		a[0] = a[i];
		a[i] = t;
		sift(rd, a, 0, i);
	}
}

/* A point of the work area taken to the content's coordinates */
LOCAL INT to_content( INT v, INT s, CONST T_SHCVIEW *vw )
{
	D	x = (D)( v + s ) * (D)vw->den;

	return (INT)( ( x >= 0 ) ? x / (D)vw->num : -( ( -x + (D)vw->num - 1 ) / (D)vw->num ) );
}

EXPORT INT shc_find( T_SHCRD *rd, UINT mode, CONST T_SHCKEY *key, UW *ids, INT max )
{
	FOUND		f;
	T_SHCRECT	r;
	UINT		cls = mode & SHC_A_CLASS;
	CONST T_SHCVIEW	*vw;
	INT		i, n;
	UW		s;

	if ( rd == NULL || !rd->have || ( key == NULL && cls != SHC_A_SELECT && cls != SHC_A_EVERY ) ) {
		return 0;
	}
	vw = &rd->head.view;
	f.rd = rd;
	f.id = NULL;
	f.n = f.cap = 0;
	f.oom = FALSE;

	switch ( cls ) {
	case SHC_A_POINT:
		r.left = key->pt.x;
		r.top = key->pt.y;
		if ( mode & SHC_A_VIEW ) {
			r.left = to_content(key->pt.x, vw->sx, vw);
			r.top = to_content(key->pt.y, vw->sy, vw);
		}
		r.right = r.left + 1;
		r.bottom = r.top + 1;
		(void)shc_rt_scan(rd->tn, rd->head.tnode, rd->head.troot, &r, SHC_A_CONTAINS, on_box, &f);
		break;
	case SHC_A_REGION:
		r = key->rect;
		if ( mode & SHC_A_VIEW ) {
			r.left = to_content(key->rect.left, vw->sx, vw);
			r.top = to_content(key->rect.top, vw->sy, vw);
			r.right = to_content(key->rect.right, vw->sx, vw);
			r.bottom = to_content(key->rect.bottom, vw->sy, vw);
		}
		(void)shc_rt_scan(rd->tn, rd->head.tnode, rd->head.troot, &r,
				  mode & ( SHC_A_INSIDE | SHC_A_CONTAINS ), on_box, &f);
		break;
	case SHC_A_SELECT:
	case SHC_A_EVERY:
		for ( s = 0; s < rd->head.nslot; s++ ) {
			CONST T_SHCELEM	*e = &rd->el[s];

			if ( e->id == 0 || e->kind == SHC_K_GLUE ) continue;
			if ( cls == SHC_A_SELECT && ( e->flags & SHC_E_SEL ) == 0 ) continue;
			if ( !found_add(&f, e->id) ) break;
		}
		break;
	case SHC_A_ID:
		if ( elem_of(rd, key->id) != NULL ) (void)found_add(&f, key->id);
		break;
	default:
		return 0;
	}

	if ( mode & ( SHC_A_BACK | SHC_A_FRONT ) ) {
		sort_ord(rd, f.id, f.n);
	}
	n = f.n;
	if ( ids != NULL ) {
		for ( i = 0; i < n && i < max; i++ ) {
			ids[i] = ( mode & SHC_A_FRONT ) ? f.id[n - 1 - i] : f.id[i];
		}
	}
	FREE(f.id);
	return ( f.oom ) ? (INT)E_NOMEM : n;
}

EXPORT INT shc_changed( CONST T_SHCRD *rd, UW since, UW *ids, INT max )
{
	INT	n = 0;
	UW	s;

	if ( rd == NULL || !rd->have ) {
		return 0;
	}
	for ( s = 0; s < rd->head.nslot; s++ ) {
		CONST T_SHCELEM	*e = &rd->el[s];

		if ( e->id == 0 || e->ser <= since ) continue;
		if ( ids != NULL && n < max ) ids[n] = e->id;
		n++;
	}
	return n;
}

/* ---------------------------------------------------------------- the xmlTAD */

/*
 * The bytes of SHC_R_TEXT from off for len, as of the copy: read, and
 * then BUSY read to be sure no operation began since the copy was made
 * (one that did may have made the record compact under them)
 */
LOCAL ER text_at( T_SHCRD *rd, UD off, UB *buf, SZ len )
{
	SZ	got = 0;
	ER	er;

	if ( len == 0 ) {
		return busy_is(rd->key, rd->head.serial);
	}
	er = ob_rea_rec(rd->key, SHC_R_TEXT, (D)off, buf, len, &got);
	if ( er < E_OK ) {
		return er;
	}
	if ( got != len ) {
		return E_BUSY;
	}
	return busy_is(rd->key, rd->head.serial);
}

/* The whole document: every element's bytes in order, from one read of the record */
LOCAL ER text_whole( T_SHCRD *rd, UB *buf, SZ size, SZ *p_asize )
{
	UW	*ord = NULL;
	UB	*all = NULL;
	SZ	need = 0;
	INT	n = 0, i;
	UW	s;
	ER	er;

	for ( s = 0; s < rd->head.nslot; s++ ) {
		if ( rd->el[s].id != 0 ) {
			need += (SZ)rd->el[s].len;
			n++;
		}
	}
	*p_asize = need;
	if ( buf == NULL || size < need ) {
		return ( buf == NULL ) ? E_OK : E_NOMEM;
	}
	ord = (UW *)Kmalloc(sizeof(UW) * (SZ)( n > 0 ? n : 1 ));
	all = (UB *)Kmalloc((size_t)( rd->head.textlen > 0 ? rd->head.textlen : 1 ));
	if ( ord == NULL || all == NULL ) {
		FREE(ord);
		FREE(all);
		return E_NOMEM;
	}
	for ( s = 0, i = 0; s < rd->head.nslot; s++ ) {
		if ( rd->el[s].id != 0 ) ord[i++] = rd->el[s].id;
	}
	sort_ord(rd, ord, n);
	er = text_at(rd, 0, all, (SZ)rd->head.textlen);
	if ( er >= E_OK ) {
		SZ	at = 0;

		for ( i = 0; i < n; i++ ) {
			CONST T_SHCELEM	*e = &rd->el[SHC_ID_SLOT(ord[i])];

			if ( e->off + e->len > rd->head.textlen ) {
				er = E_OBJ;
				break;
			}
			knl_memcpy(buf + at, all + e->off, (INT)e->len);
			at += (SZ)e->len;
		}
	}
	FREE(ord);
	FREE(all);
	return er;
}

EXPORT ER shc_text( T_SHCRD *rd, UW id, UB *buf, SZ size, SZ *p_asize )
{
	INT	t;
	ER	er = E_BUSY;

	if ( rd == NULL || p_asize == NULL ) {
		return E_PAR;
	}
	for ( t = 0; t < TRIES; t++ ) {
		CONST T_SHCELEM	*e;

		if ( !rd->have || t > 0 ) {
			if ( t > 0 ) tk_dly_tsk(1);
			er = shc_snap(rd);
			if ( er < E_OK && !( er == E_NOEXS && rd->have ) ) return er;	/* gone: the last copy is read */
		}
		if ( id == 0 ) {
			er = text_whole(rd, buf, size, p_asize);
		} else {
			e = elem_of(rd, id);
			if ( e == NULL ) return E_NOEXS;
			*p_asize = (SZ)e->len;
			if ( buf == NULL ) return E_OK;
			if ( size < (SZ)e->len ) return E_NOMEM;
			er = text_at(rd, e->off, buf, (SZ)e->len);
		}
		if ( er != E_BUSY ) return er;
		rd->have = FALSE;		/* an operation began: the copy is read again */
	}
	return er;
}
