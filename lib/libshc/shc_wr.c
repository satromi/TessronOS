/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shc_wr.c
 *	The writer of a content object: the program that edits (ts/shc.h,
 *	design 10.11.3)
 *
 *	Everything the object holds the writer also holds in its own
 *	memory -- the elements, each one's xmlTAD, their order, the R-tree
 *	-- and changes there as it is told. Nothing is written until
 *	shc_end; then what the operation changed is written, the smallest
 *	runs that hold it, in this order:
 *
 *	  SHC_R_BUSY	the serial now being written
 *	  SHC_R_TEXT	the xmlTAD of the elements added or changed, put
 *			after what is there in one write
 *	  SHC_R_ELEM	the slots changed
 *	  SHC_R_TREE	the nodes changed
 *	  SHC_R_HEAD	the header, with the new serial: the one notice
 *
 *	so a reader that finds BUSY as the header it read says has read
 *	one operation's state whole (shc_rd.c). Bytes of SHC_R_TEXT that no
 *	element names any more are left where they are until they are more
 *	than half of it; then the record is written anew, the elements'
 *	bytes one after another from its start (SHC_W_TEXT).
 *
 *	The writer is the program's UI task alone, or whichever task holds
 *	the program's model at the time: a T_SHCW has no lock of its own.
 */

#include <ts/tvport.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/shc.h>

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

#define NONE		0xFFFFFFFFU
#define ORD_GAP		1024U		/* after the last, for one put at the end */
#define TEXT_MIN	4096		/* SHC_R_TEXT is made compact only past this */

typedef struct {
	UB	*tad;			/* the element's xmlTAD, the writer's own copy */
	UW	prev, next;		/* in order, slots; NONE at either end */
	UB	gen;			/* how many times the slot was used, 1..255 */
	UB	dirty;			/* its slot to be written */
} WSLOT;

struct t_shcw {
	ID		key;
	TS_UUID		uuid;
	ID		winkey;		/* the window told, 0 none */
	T_SHCHEAD	head;

	T_SHCELEM	*el;		/* the slots, as SHC_R_ELEM has them */
	WSLOT		*ws;
	UW		nslot, cap;
	UW		freeslot;	/* the free slots, chained by prev */
	UW		first, last;	/* the order */

	T_SHCRT		rt;
	BOOL		rt_bad;		/* the R-tree to be built again whole */

	UB		*pend;		/* bytes to be put after SHC_R_TEXT's end */
	SZ		npend, pcap;
	UD		textlen;	/* what SHC_R_TEXT holds, written and pending */
	UD		textlive;	/* of it, bytes some element names */

	BOOL		in_op;
	BOOL		all;		/* every slot to be written */
	UW		what;
	T_SHCRECT	changed;
	BOOL		has_changed;
	UW		slots_written;	/* slots SHC_R_ELEM holds */
	T_SHCANSR	ans;		/* what SHC_R_ANS holds */
};

/* ---------------------------------------------------------------- small things */

LOCAL void box_add( T_SHCRECT *a, CONST T_SHCRECT *b )
{
	if ( b->left < a->left ) a->left = b->left;
	if ( b->top < a->top ) a->top = b->top;
	if ( b->right > a->right ) a->right = b->right;
	if ( b->bottom > a->bottom ) a->bottom = b->bottom;
}

/* A box with no room is made one unit, so a point or a region can meet it */
LOCAL void box_fix( T_SHCRECT *r )
{
	if ( r->right <= r->left ) r->right = r->left + 1;
	if ( r->bottom <= r->top ) r->bottom = r->top + 1;
}

LOCAL void touch_box( T_SHCW *w, CONST T_SHCRECT *r )
{
	if ( !w->has_changed ) {
		w->changed = *r;
		w->has_changed = TRUE;
	} else {
		box_add(&w->changed, r);
	}
}

LOCAL BOOL same_mem( CONST void *a, CONST void *b, SZ n )
{
	CONST UB	*p = (CONST UB *)a, *q = (CONST UB *)b;

	while ( n-- > 0 ) {
		if ( *p++ != *q++ ) return FALSE;
	}
	return TRUE;
}

LOCAL T_SHCELEM *elem_of( CONST T_SHCW *w, UW id )
{
	UW	s = SHC_ID_SLOT(id);

	if ( w == NULL || id == 0 || s >= w->nslot || w->el[s].id != id ) {
		return NULL;
	}
	return &w->el[s];
}

LOCAL void dirty( T_SHCW *w, UW s )
{
	w->ws[s].dirty = 1;
}

/* An operation begun if none is: a change made outside shc_begin..shc_end is one of its own */
LOCAL void op( T_SHCW *w )
{
	if ( !w->in_op ) shc_begin(w);
}

/* ---------------------------------------------------------------- making it */

EXPORT ER shc_make( UINT kind, CONST TS_UUID *obj, INT recno, T_SHCW **p_w )
{
	T_OBCRE	c;
	T_SHCW	*w;
	INT	i, rn;
	UW	zero = 0;
	ER	er;

	if ( p_w == NULL ) {
		return E_PAR;
	}
	*p_w = NULL;
	w = (T_SHCW *)Kcalloc(1, sizeof(T_SHCW));
	if ( w == NULL ) {
		return E_NOMEM;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.flags = OB_F_TRANSIENT;
	er = ob_cre_key(&c, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD, &w->key, &w->uuid);
	if ( er < E_OK || w->key <= 0 ) {
		FREE(w);
		return ( er < E_OK ) ? er : E_SYS;
	}
	for ( i = 0; i < SHC_NREC && er >= E_OK; i++ ) {
		er = ob_apd_rec(w->key, OB_RT_SYSDATA, 0, &rn);
		if ( er >= E_OK && rn != i ) er = E_SYS;
	}
	shc_rt_init(&w->rt);
	w->freeslot = NONE;
	w->first = w->last = NONE;
	w->head.magic = SHC_MAGIC;
	w->head.version = SHC_VERSION;
	w->head.kind = (UH)kind;
	w->head.pid = ts_get_pid();
	if ( obj != NULL ) w->head.obj = *obj;
	w->head.recno = recno;
	w->head.troot = SHC_RT_NONE;
	w->head.view.num = w->head.view.den = 1;
	if ( er >= E_OK ) er = ob_wri_rec(w->key, SHC_R_BUSY, 0, &zero, sizeof(zero), NULL);
	if ( er >= E_OK ) er = ob_wri_rec(w->key, SHC_R_HEAD, 0, &w->head, sizeof(w->head), NULL);
	if ( er < E_OK ) {
		(void)ob_cls_obj(w->key);
		FREE(w);
		return er;
	}
	*p_w = w;
	return E_OK;
}

EXPORT ER shc_show( T_SHCW *w, ID winkey )
{
	T_OBWCONT	c;
	ER		er;

	if ( w == NULL || winkey <= 0 ) {
		return E_PAR;
	}
	knl_memset(&c, 0, sizeof(c));
	c.content = w->uuid;
	c.kind = w->head.kind;
	c.reqq = w->head.reqq;
	er = ob_wri_rec(winkey, OB_WR_CONTENT, 0, &c, sizeof(c), NULL);
	if ( er >= E_OK ) w->winkey = winkey;
	return er;
}

EXPORT void shc_drop( T_SHCW *w )
{
	UW	s;

	if ( w == NULL ) {
		return;
	}
	if ( w->winkey > 0 ) {
		T_OBWCONT	c;

		knl_memset(&c, 0, sizeof(c));
		(void)ob_wri_rec(w->winkey, OB_WR_CONTENT, 0, &c, sizeof(c), NULL);
	}
	/* the last operation: nothing more comes, told to whoever watches */
	if ( w->in_op ) (void)shc_end(w, 0);
	shc_begin(w);
	w->what |= SHC_W_END;
	(void)shc_end(w, 0);
	(void)ob_cls_obj(w->key);
	for ( s = 0; s < w->nslot; s++ ) FREE(w->ws[s].tad);
	FREE(w->el);
	FREE(w->ws);
	FREE(w->pend);
	shc_rt_free(&w->rt);
	FREE(w);
}

EXPORT ID shc_wkey( CONST T_SHCW *w )
{
	return ( w != NULL ) ? w->key : 0;
}

EXPORT CONST TS_UUID *shc_uuid( CONST T_SHCW *w )
{
	return ( w != NULL ) ? &w->uuid : NULL;
}

/* ---------------------------------------------------------------- the text */

/* Bytes put after SHC_R_TEXT's end, to be written at shc_end: where they go */
LOCAL ER text_put( T_SHCW *w, CONST UB *tad, SZ len, UD *p_off )
{
	if ( w->npend + len > w->pcap ) {
		SZ	ncap = ( w->pcap < 4096 ) ? 4096 : w->pcap;
		UB	*np;

		while ( ncap < w->npend + len ) ncap *= 2;
		np = (UB *)Krealloc(w->pend, (size_t)ncap);
		if ( np == NULL ) return E_NOMEM;
		w->pend = np;
		w->pcap = ncap;
	}
	if ( len > 0 ) knl_memcpy(w->pend + w->npend, tad, (INT)len);
	*p_off = w->textlen;
	w->npend += len;
	w->textlen += (UD)len;
	w->textlive += (UD)len;
	return E_OK;
}

LOCAL ER text_set( T_SHCW *w, UW s, CONST UB *tad, SZ len )
{
	UB	*copy = NULL;
	UD	off = 0;
	ER	er;

	if ( len < 0 || len > 0x7FFFFFFF ) {
		return E_PAR;
	}
	if ( len > 0 ) {
		copy = (UB *)Kmalloc((size_t)len);
		if ( copy == NULL ) return E_NOMEM;
		knl_memcpy(copy, tad, (INT)len);
	}
	er = text_put(w, tad, len, &off);
	if ( er < E_OK ) {
		FREE(copy);
		return er;
	}
	w->textlive -= w->el[s].len;
	FREE(w->ws[s].tad);
	w->ws[s].tad = copy;
	w->el[s].off = off;
	w->el[s].len = (UW)len;
	return E_OK;
}

/*
 * SHC_R_TEXT written anew: every element's bytes one after another from
 * the start, in the order of slots. What was pending is in it.
 */
LOCAL ER text_compact( T_SHCW *w )
{
	UB	*buf;
	UD	at = 0;
	UW	s;
	ER	er;

	buf = (UB *)Kmalloc((size_t)( w->textlive > 0 ? w->textlive : 1 ));
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	for ( s = 0; s < w->nslot; s++ ) {
		if ( w->el[s].id == 0 ) continue;
		w->el[s].off = at;
		if ( w->el[s].len > 0 ) knl_memcpy(buf + at, w->ws[s].tad, (INT)w->el[s].len);
		at += w->el[s].len;
	}
	er = ob_wri_rec(w->key, SHC_R_TEXT, 0, buf, (SZ)at, NULL);
	if ( er >= E_OK ) er = ob_trn_rec(w->key, SHC_R_TEXT, at);
	FREE(buf);
	if ( er >= E_OK ) {
		w->textlen = w->textlive = at;
		w->npend = 0;
		w->all = TRUE;
		w->what |= SHC_W_TEXT;
	}
	return er;
}

/* ---------------------------------------------------------------- slots and order */

LOCAL UW slot_new( T_SHCW *w )
{
	UW	s;

	if ( w->freeslot != NONE ) {
		s = w->freeslot;
		w->freeslot = w->ws[s].prev;
	} else {
		if ( w->nslot == w->cap ) {
			UW		ncap = ( w->cap < 64 ) ? 64 : w->cap * 2;
			T_SHCELEM	*ne;
			WSLOT		*nw;

			if ( w->cap >= SHC_SLOTS_MAX ) return NONE;
			if ( ncap > SHC_SLOTS_MAX ) ncap = SHC_SLOTS_MAX;
			ne = (T_SHCELEM *)Krealloc(w->el, sizeof(T_SHCELEM) * ncap);
			if ( ne == NULL ) return NONE;
			w->el = ne;
			nw = (WSLOT *)Krealloc(w->ws, sizeof(WSLOT) * ncap);
			if ( nw == NULL ) return NONE;
			w->ws = nw;
			w->cap = ncap;
		}
		s = w->nslot++;
		knl_memset(&w->el[s], 0, sizeof(T_SHCELEM));
		knl_memset(&w->ws[s], 0, sizeof(WSLOT));
	}
	w->ws[s].gen = (UB)( ( w->ws[s].gen >= 255 ) ? 1 : w->ws[s].gen + 1 );
	w->ws[s].prev = w->ws[s].next = NONE;
	return s;
}

/*
 * The order numbered anew around slot s, which has no room between its
 * neighbours: the run of slots about it is widened, twice as long each
 * time, until the numbers between the ones just outside it leave
 * ORD_ROOM for each, and only that run is numbered evenly (the order
 * maintenance of a list by relabelling the smallest range dense enough).
 * Slots put again and again at one place make the run there longer
 * only as often as it fills, so each costs a few slots written on
 * the average; past the last slot the room runs to the top of a UW.
 */
#define ORD_ROOM	64U

LOCAL void renumber( T_SHCW *w, UW s )
{
	UW	lo = s, hi = s, n = 1, k, i, at;
	UD	L, H, step;

	for ( ;; ) {
		UW	pl = w->ws[lo].prev, nh = w->ws[hi].next;

		L = ( pl == NONE ) ? 0 : (UD)w->el[pl].ord;
		H = ( nh == NONE ) ? 0x100000000ULL : (UD)w->el[nh].ord;
		if ( H - L >= (UD)( n + 1 ) * ORD_ROOM || ( pl == NONE && nh == NONE ) ) {
			break;
		}
		/* twice as long: half again on each side, as far as there are slots */
		for ( k = n / 2 + 1; k > 0 && w->ws[lo].prev != NONE; k-- ) {
			lo = w->ws[lo].prev;
			n++;
		}
		for ( k = n / 2 + 1; k > 0 && w->ws[hi].next != NONE; k-- ) {
			hi = w->ws[hi].next;
			n++;
		}
	}
	/*
	 * Evenly, but no wider apart than ORD_GAP: past the last slot the
	 * room is all the numbers left, and spread over a few slots it
	 * would leave each gap as wide as the next run of insertions
	 * there could use only by halving it
	 */
	step = ( H - L ) / ( n + 1 );
	if ( step > ORD_GAP ) step = ORD_GAP;
	if ( step == 0 ) step = 1;		/* more slots than a UW numbers: cannot be (SHC_SLOTS_MAX) */
	for ( at = lo, i = 1; ; at = w->ws[at].next, i++ ) {
		w->el[at].ord = (UW)( L + step * i );
		dirty(w, at);
		if ( at == hi ) break;
	}
	w->what |= SHC_W_ORDER;
}

LOCAL void unlink_slot( T_SHCW *w, UW s )
{
	UW	p = w->ws[s].prev, n = w->ws[s].next;

	if ( p != NONE ) w->ws[p].next = n; else w->first = n;
	if ( n != NONE ) w->ws[n].prev = p; else w->last = p;
	w->ws[s].prev = w->ws[s].next = NONE;
}

/* Slot s put before slot b (NONE: at the front), its ord between its neighbours' */
LOCAL void link_slot( T_SHCW *w, UW s, UW b )
{
	UW	p = ( b == NONE ) ? w->last : w->ws[b].prev;
	UW	lo = ( p == NONE ) ? 0 : w->el[p].ord;

	w->ws[s].prev = p;
	w->ws[s].next = b;
	if ( p != NONE ) w->ws[p].next = s; else w->first = s;
	if ( b != NONE ) w->ws[b].prev = s; else w->last = s;
	if ( b == NONE && lo <= 0xFFFFFFFFU - ORD_GAP ) {
		w->el[s].ord = lo + ORD_GAP;
	} else if ( b != NONE && w->el[b].ord - lo >= 2 ) {
		w->el[s].ord = lo + ( w->el[b].ord - lo ) / 2;
	} else {
		renumber(w, s);
	}
	dirty(w, s);
}

/* ---------------------------------------------------------------- the R-tree */

LOCAL void rt_put( T_SHCW *w, T_SHCELEM *e )
{
	if ( ( e->flags & SHC_E_BOX ) != 0 && !w->rt_bad && shc_rt_insert(&w->rt, &e->box, e->id) < E_OK ) {
		w->rt_bad = TRUE;
	}
}

LOCAL void rt_take( T_SHCW *w, T_SHCELEM *e )
{
	if ( ( e->flags & SHC_E_BOX ) != 0 && !w->rt_bad && shc_rt_delete(&w->rt, &e->box, e->id) < E_OK ) {
		w->rt_bad = TRUE;
	}
}

/* Built again from the boxes, after memory ran short in the middle of a change */
LOCAL ER rt_rebuild( T_SHCW *w )
{
	UW	s;

	shc_rt_free(&w->rt);
	for ( s = 0; s < w->nslot; s++ ) {
		if ( w->el[s].id == 0 || ( w->el[s].flags & SHC_E_BOX ) == 0 ) continue;
		if ( shc_rt_insert(&w->rt, &w->el[s].box, w->el[s].id) < E_OK ) return E_NOMEM;
	}
	w->rt_bad = FALSE;
	return E_OK;
}

/* ---------------------------------------------------------------- the operations */

EXPORT void shc_begin( T_SHCW *w )
{
	if ( w == NULL || w->in_op ) {
		return;
	}
	w->in_op = TRUE;
	w->what = 0;
	w->has_changed = FALSE;
	knl_memset(&w->changed, 0, sizeof(w->changed));
}

EXPORT UW shc_add( T_SHCW *w, UW before, UINT kind, CONST T_SHCRECT *box,
		   CONST UB *tad, SZ len )
{
	T_SHCELEM	*e;
	UW		s, b = NONE;

	if ( w == NULL || ( len > 0 && tad == NULL ) ) {
		return 0;
	}
	if ( before != SHC_END_AT ) {
		if ( elem_of(w, before) == NULL ) return 0;
		b = SHC_ID_SLOT(before);
	}
	op(w);
	s = slot_new(w);
	if ( s == NONE ) {
		return 0;
	}
	e = &w->el[s];
	knl_memset(e, 0, sizeof(*e));
	e->id = ( (UW)w->ws[s].gen << SHC_ID_BITS ) | s;
	if ( text_set(w, s, tad, len) < E_OK ) {
		e->id = 0;
		w->ws[s].prev = w->freeslot;
		w->freeslot = s;
		return 0;
	}
	e->kind = (UH)kind;
	e->ser = w->head.serial + 1;
	e->tser = e->ser;
	if ( box != NULL && kind != SHC_K_GLUE ) {
		e->box = *box;
		box_fix(&e->box);
		e->flags |= SHC_E_BOX;
		touch_box(w, &e->box);
	}
	link_slot(w, s, b);
	rt_put(w, e);
	w->head.nelem++;
	w->what |= SHC_W_CONTENT;
	return e->id;
}

EXPORT ER shc_set_text( T_SHCW *w, UW id, CONST UB *tad, SZ len )
{
	T_SHCELEM	*e = elem_of(w, id);
	UW		s = SHC_ID_SLOT(id);
	ER		er;

	if ( e == NULL ) {
		return E_NOEXS;
	}
	if ( len == (SZ)e->len && ( len == 0 || same_mem(w->ws[s].tad, tad, len) ) ) {
		return E_OK;			/* as it was: nothing to tell */
	}
	op(w);
	er = text_set(w, s, tad, len);
	if ( er < E_OK ) {
		return er;
	}
	e->ser = w->head.serial + 1;
	e->tser = e->ser;
	if ( ( e->flags & SHC_E_BOX ) != 0 ) touch_box(w, &e->box);
	dirty(w, s);
	w->what |= SHC_W_CONTENT;
	return E_OK;
}

EXPORT ER shc_set_box( T_SHCW *w, UW id, CONST T_SHCRECT *box )
{
	T_SHCELEM	*e = elem_of(w, id);
	T_SHCRECT	nb;

	if ( e == NULL ) {
		return E_NOEXS;
	}
	if ( box != NULL ) {
		nb = *box;
		box_fix(&nb);
		if ( ( e->flags & SHC_E_BOX ) != 0 && e->box.left == nb.left && e->box.top == nb.top
		  && e->box.right == nb.right && e->box.bottom == nb.bottom ) {
			return E_OK;
		}
		if ( e->kind == SHC_K_GLUE ) return E_PAR;
	} else if ( ( e->flags & SHC_E_BOX ) == 0 ) {
		return E_OK;
	}
	op(w);
	if ( ( e->flags & SHC_E_BOX ) != 0 ) {
		touch_box(w, &e->box);
		rt_take(w, e);
	}
	if ( box != NULL ) {
		e->box = nb;
		e->flags |= SHC_E_BOX;
		touch_box(w, &e->box);
		rt_put(w, e);
	} else {
		e->flags &= (UH)~SHC_E_BOX;
		knl_memset(&e->box, 0, sizeof(e->box));
	}
	e->ser = w->head.serial + 1;
	dirty(w, SHC_ID_SLOT(id));
	w->what |= SHC_W_CONTENT;
	return E_OK;
}

EXPORT ER shc_set_kind( T_SHCW *w, UW id, UINT kind, UINT flags )
{
	T_SHCELEM	*e = elem_of(w, id);
	UH		nf;

	if ( e == NULL ) {
		return E_NOEXS;
	}
	nf = (UH)( ( e->flags & ( SHC_E_SEL | SHC_E_BOX ) ) | ( flags & ( SHC_E_HIDDEN | SHC_E_LOCKED ) ) );
	if ( e->kind == (UH)kind && e->flags == nf ) {
		return E_OK;
	}
	if ( kind == SHC_K_GLUE && ( e->flags & SHC_E_BOX ) != 0 ) {
		(void)shc_set_box(w, id, NULL);
		nf &= (UH)~SHC_E_BOX;
	}
	op(w);
	e->kind = (UH)kind;
	e->flags = nf;
	e->ser = w->head.serial + 1;
	dirty(w, SHC_ID_SLOT(id));
	w->what |= SHC_W_CONTENT;
	return E_OK;
}

EXPORT ER shc_set_aux( T_SHCW *w, UW id, UW a0, UW a1, UW parent )
{
	T_SHCELEM	*e = elem_of(w, id);

	if ( e == NULL ) {
		return E_NOEXS;
	}
	if ( e->aux[0] == a0 && e->aux[1] == a1 && e->parent == parent ) {
		return E_OK;
	}
	op(w);
	e->aux[0] = a0;
	e->aux[1] = a1;
	e->parent = parent;
	e->ser = w->head.serial + 1;
	dirty(w, SHC_ID_SLOT(id));
	w->what |= SHC_W_CONTENT;
	return E_OK;
}

EXPORT ER shc_move( T_SHCW *w, UW id, UW before )
{
	T_SHCELEM	*e = elem_of(w, id);
	UW		s = SHC_ID_SLOT(id), b = NONE;

	if ( e == NULL ) {
		return E_NOEXS;
	}
	if ( before != SHC_END_AT ) {
		if ( elem_of(w, before) == NULL || before == id ) return E_PAR;
		b = SHC_ID_SLOT(before);
	}
	if ( w->ws[s].next == b ) {
		return E_OK;			/* there already */
	}
	op(w);
	unlink_slot(w, s);
	link_slot(w, s, b);
	e->ser = w->head.serial + 1;
	if ( ( e->flags & SHC_E_BOX ) != 0 ) touch_box(w, &e->box);
	w->what |= SHC_W_ORDER;
	return E_OK;
}

EXPORT ER shc_del( T_SHCW *w, UW id )
{
	T_SHCELEM	*e = elem_of(w, id);
	UW		s = SHC_ID_SLOT(id);

	if ( e == NULL ) {
		return E_NOEXS;
	}
	op(w);
	if ( ( e->flags & SHC_E_BOX ) != 0 ) {
		touch_box(w, &e->box);
		rt_take(w, e);
	}
	if ( ( e->flags & SHC_E_SEL ) != 0 ) {
		w->head.nsel--;
		w->what |= SHC_W_SEL;
	}
	unlink_slot(w, s);
	w->textlive -= e->len;
	FREE(w->ws[s].tad);
	w->ws[s].tad = NULL;
	knl_memset(e, 0, sizeof(*e));
	w->ws[s].prev = w->freeslot;
	w->freeslot = s;
	dirty(w, s);
	w->head.nelem--;
	w->what |= SHC_W_CONTENT;
	return E_OK;
}

EXPORT void shc_clear( T_SHCW *w )
{
	UW	s;

	if ( w == NULL ) {
		return;
	}
	op(w);
	for ( s = 0; s < w->nslot; s++ ) {
		if ( w->el[s].id != 0 && ( w->el[s].flags & SHC_E_BOX ) != 0 ) touch_box(w, &w->el[s].box);
		FREE(w->ws[s].tad);
		w->ws[s].tad = NULL;
		w->ws[s].prev = ( s + 1 < w->nslot ) ? s + 1 : NONE;
		w->ws[s].next = NONE;
		knl_memset(&w->el[s], 0, sizeof(T_SHCELEM));
	}
	w->freeslot = ( w->nslot > 0 ) ? 0 : NONE;
	w->first = w->last = NONE;
	shc_rt_free(&w->rt);
	w->rt_bad = FALSE;
	w->head.nelem = 0;
	w->head.nsel = 0;
	w->textlen = w->textlive = 0;
	w->npend = 0;
	(void)ob_trn_rec(w->key, SHC_R_TEXT, 0);
	w->all = TRUE;
	w->what |= SHC_W_CONTENT | SHC_W_ALL | SHC_W_SEL;
}

EXPORT ER shc_sel( T_SHCW *w, UW id, BOOL on )
{
	T_SHCELEM	*e = elem_of(w, id);

	if ( e == NULL ) {
		return E_NOEXS;
	}
	if ( ( ( e->flags & SHC_E_SEL ) != 0 ) == ( on != FALSE ) ) {
		return E_OK;
	}
	op(w);
	if ( on ) {
		e->flags |= SHC_E_SEL;
		w->head.nsel++;
	} else {
		e->flags &= (UH)~SHC_E_SEL;
		w->head.nsel--;
	}
	dirty(w, SHC_ID_SLOT(id));
	w->what |= SHC_W_SEL;
	return E_OK;
}

EXPORT void shc_sel_none( T_SHCW *w )
{
	UW	s;

	if ( w == NULL || w->head.nsel == 0 ) {
		return;
	}
	for ( s = 0; s < w->nslot; s++ ) {
		if ( w->el[s].id != 0 && ( w->el[s].flags & SHC_E_SEL ) != 0 ) {
			(void)shc_sel(w, w->el[s].id, FALSE);
		}
	}
}

EXPORT void shc_sel_text( T_SHCW *w, UW from, UW to )
{
	if ( w == NULL || ( w->head.selfrom == from && w->head.selto == to ) ) {
		return;
	}
	op(w);
	w->head.selfrom = from;
	w->head.selto = to;
	w->what |= SHC_W_SEL;
}

EXPORT void shc_set_view( T_SHCW *w, CONST T_SHCVIEW *v )
{
	if ( w == NULL || v == NULL || same_mem(&w->head.view, v, sizeof(*v)) ) {
		return;
	}
	op(w);
	w->head.view = *v;
	if ( w->head.view.num == 0 ) w->head.view.num = 1;
	if ( w->head.view.den == 0 ) w->head.view.den = 1;
	w->what |= SHC_W_VIEW;
}

EXPORT void shc_saved( T_SHCW *w )
{
	if ( w == NULL ) {
		return;
	}
	op(w);
	w->what |= SHC_W_SAVED;
}

/* The runs of dirty slots written, a few clean ones between two runs taken with them */
LOCAL ER write_slots( T_SHCW *w )
{
	UW	s = 0, a;
	ER	er = E_OK;

	if ( w->all ) {
		for ( s = 0; s < w->nslot; s++ ) w->ws[s].dirty = 0;
		if ( w->nslot > 0 ) {
			er = ob_wri_rec(w->key, SHC_R_ELEM, 0, w->el, (SZ)( sizeof(T_SHCELEM) * w->nslot ), NULL);
		}
		w->slots_written = w->nslot;
		return er;
	}
	while ( s < w->nslot && er >= E_OK ) {
		UW	gap;

		if ( !w->ws[s].dirty && s < w->slots_written ) {
			s++;
			continue;
		}
		a = s;
		for ( gap = 0; s < w->nslot && gap < 8; s++ ) {
			if ( w->ws[s].dirty || s >= w->slots_written ) {
				w->ws[s].dirty = 0;
				gap = 0;
			} else {
				gap++;
			}
		}
		s -= gap;
		er = ob_wri_rec(w->key, SHC_R_ELEM, (D)( sizeof(T_SHCELEM) * a ), &w->el[a],
				(SZ)( sizeof(T_SHCELEM) * ( s - a ) ), NULL);
	}
	if ( er >= E_OK && w->nslot > w->slots_written ) w->slots_written = w->nslot;
	return er;
}

LOCAL BOOL node_dirty( CONST T_SHCRT *t, UW i )
{
	return (BOOL)( ( i >> 5 ) >= t->dcap || ( t->dirty[i >> 5] & ( 1U << ( i & 31 ) ) ) != 0 );
}

LOCAL ER write_tree( T_SHCW *w, BOOL whole )
{
	T_SHCRT	*t = &w->rt;
	UW	i = 0, a;
	ER	er = E_OK;

	if ( whole ) {
		if ( t->nnode > 0 ) {
			er = ob_wri_rec(w->key, SHC_R_TREE, 0, t->node, (SZ)( sizeof(T_SHCRNODE) * t->nnode ), NULL);
		}
		shc_rt_clean(t);
		return er;
	}
	while ( i < t->nnode && er >= E_OK ) {
		if ( !node_dirty(t, i) ) {
			i++;
			continue;
		}
		for ( a = i; i < t->nnode && node_dirty(t, i); i++ ) ;
		er = ob_wri_rec(w->key, SHC_R_TREE, (D)( sizeof(T_SHCRNODE) * a ), &t->node[a],
				(SZ)( sizeof(T_SHCRNODE) * ( i - a ) ), NULL);
	}
	shc_rt_clean(t);
	return er;
}

EXPORT ER shc_end( T_SHCW *w, ID by )
{
	UW	serial;
	BOOL	tree_whole = FALSE;
	ER	er;

	if ( w == NULL ) {
		return E_PAR;
	}
	if ( !w->in_op ) {
		return E_OK;
	}
	w->in_op = FALSE;
	if ( w->what == 0 ) {
		return E_OK;			/* nothing changed: no serial, no notice */
	}
	serial = w->head.serial + 1;
	er = ob_wri_rec(w->key, SHC_R_BUSY, 0, &serial, sizeof(serial), NULL);

	if ( er >= E_OK && w->textlen > TEXT_MIN && w->textlive < w->textlen / 2 ) {
		er = text_compact(w);
	}
	if ( er >= E_OK && w->npend > 0 ) {
		er = ob_wri_rec(w->key, SHC_R_TEXT, (D)( w->textlen - (UD)w->npend ), w->pend, w->npend, NULL);
		w->npend = 0;
	}
	if ( er >= E_OK ) er = write_slots(w);
	if ( er >= E_OK && w->rt_bad ) {
		er = rt_rebuild(w);
		tree_whole = TRUE;
	}
	if ( er >= E_OK ) er = write_tree(w, tree_whole || w->all);
	w->all = FALSE;

	if ( w->head.nsel == 0 ) {
		w->head.selfrom = w->head.selto = 0;	/* nothing selected: no characters of it */
	}
	w->head.serial = serial;
	w->head.what = w->what;
	w->head.by = by;
	if ( ( w->what & SHC_W_SAVED ) != 0 ) w->head.saved = serial;
	w->head.nslot = w->nslot;
	w->head.textlen = w->textlen;
	w->head.troot = w->rt.root;
	w->head.tnode = w->rt.nnode;
	w->head.theight = w->rt.height;
	if ( w->has_changed ) {
		w->head.changed = w->changed;
	} else {
		knl_memset(&w->head.changed, 0, sizeof(w->head.changed));
	}
	knl_memset(&w->head.extent, 0, sizeof(w->head.extent));
	if ( w->rt.root != SHC_RT_NONE && w->rt.node[w->rt.root].n > 0 ) {
		T_SHCRNODE	*r = &w->rt.node[w->rt.root];
		INT		k;

		w->head.extent = r->e[0].box;
		for ( k = 1; k < r->n; k++ ) box_add(&w->head.extent, &r->e[k].box);
	}
	if ( er >= E_OK ) {
		er = ob_wri_rec(w->key, SHC_R_HEAD, 0, &w->head, sizeof(w->head), NULL);
	}
	if ( er < E_OK ) {
		w->all = TRUE;			/* the next operation writes it all again */
		w->rt_bad = TRUE;
	}
	return er;
}

/* ---------------------------------------------------------------- requests of other processes */

EXPORT void shc_set_reqq( T_SHCW *w, CONST TS_UUID *q )
{
	if ( w == NULL ) {
		return;
	}
	if ( q != NULL ) {
		w->head.reqq = *q;
	} else {
		knl_memset(&w->head.reqq, 0, sizeof(w->head.reqq));
	}
}

EXPORT UW shc_wserial( CONST T_SHCW *w )
{
	return ( w != NULL ) ? w->head.serial : 0;
}

/*
 * An answer put in the ring and the ring written whole in one write, so
 * that a reader never finds the count ahead of the answer it counts
 */
EXPORT ER shc_answer( T_SHCW *w, CONST T_SHCANS *a )
{
	if ( w == NULL || a == NULL ) {
		return E_PAR;
	}
	w->ans.a[w->ans.count % SHC_ANS_MAX] = *a;
	w->ans.count++;
	return ob_wri_rec(w->key, SHC_R_ANS, 0, &w->ans, sizeof(w->ans), NULL);
}

EXPORT ER shc_req_check( CONST T_SHCW *w, CONST T_SHCREQ *r )
{
	CONST T_SHCELEM	*e;

	if ( w == NULL || r == NULL ) {
		return E_PAR;
	}
	if ( ( r->flags & SHC_QF_SERIAL ) != 0 && r->serial != w->head.serial ) {
		return E_CTX;
	}
	if ( ( r->flags & SHC_QF_ELEM ) == 0 ) {
		return E_OK;
	}
	if ( r->op == SHC_Q_UNDO ) {
		return E_PAR;			/* 取消 names no element to look at */
	}
	if ( ( r->op == SHC_Q_INSERT && r->id == SHC_END_AT ) || ( r->op == SHC_Q_SELECT && r->id == 0 ) ) {
		return E_OK;			/* no element named: nothing of it can have changed */
	}
	e = elem_of(w, r->id);
	if ( e == NULL || e->kind == SHC_K_GLUE ) {
		return E_NOEXS;
	}
	return ( e->tser > r->serial ) ? E_CTX : E_OK;
}

/* ---------------------------------------------------------------- read back */

EXPORT CONST T_SHCELEM *shc_welem( CONST T_SHCW *w, UW id )
{
	return elem_of(w, id);
}

EXPORT UW shc_first( CONST T_SHCW *w )
{
	return ( w != NULL && w->first != NONE ) ? w->el[w->first].id : 0;
}

EXPORT UW shc_next( CONST T_SHCW *w, UW id )
{
	UW	n;

	if ( elem_of(w, id) == NULL ) {
		return 0;
	}
	n = w->ws[SHC_ID_SLOT(id)].next;
	return ( n != NONE ) ? w->el[n].id : 0;
}

EXPORT CONST UB *shc_wtext( CONST T_SHCW *w, UW id, SZ *p_len )
{
	T_SHCELEM	*e = elem_of(w, id);

	if ( p_len != NULL ) *p_len = ( e != NULL ) ? (SZ)e->len : 0;
	return ( e != NULL ) ? w->ws[SHC_ID_SLOT(id)].tad : NULL;
}

EXPORT ER shc_compose( CONST T_SHCW *w, UB **p_buf, SZ *p_len )
{
	UB	*buf;
	SZ	n = 0;
	UW	s;

	if ( w == NULL || p_buf == NULL || p_len == NULL ) {
		return E_PAR;
	}
	*p_buf = NULL;
	*p_len = 0;
	buf = (UB *)Kmalloc((size_t)( w->textlive + 1 ));
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	for ( s = w->first; s != NONE; s = w->ws[s].next ) {
		if ( w->el[s].len > 0 ) knl_memcpy(buf + n, w->ws[s].tad, (INT)w->el[s].len);
		n += (SZ)w->el[s].len;
	}
	buf[n] = 0;
	*p_buf = buf;
	*p_len = n;
	return E_OK;
}
