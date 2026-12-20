/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_shc.c
 *	A parsed document kept in a content object, an element for each
 *	child of its body (ts/tvshc.h, design 10.11.3)
 *
 *	What the content object was last made from is kept: for each child
 *	of the body, the node, its generation then and its element. The
 *	next sync goes over the children as they are now: a node it had is
 *	the same element, written again only if its generation moved, and
 *	put back in its place if the order changed; a node it did not have
 *	is a new element; an element whose node is no longer a child goes.
 *	What is before the first child and after the last is written out
 *	again each time and compared, as it is short.
 *
 *	The nodes are found by their address in a table hashed open, made
 *	anew at each sync for the children there are then. An address is
 *	a node's only within one document: a document read again (an undo,
 *	a read from the record) may be put where the one before was, its
 *	nodes at the same addresses and their generations counted from 0
 *	again, so a document whose tad_serial is not the one synced is
 *	written anew whole, whatever its address.
 */

#include <ts/tvport.h>
#include <ts/tad.h>
#include <ts/shc.h>
#include <ts/tvshc.h>

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

typedef struct {
	T_TADNODE	*nd;		/* NULL: an empty place in the table */
	UW		gen;
	UW		id;
	BOOL		seen;
} TVREC;

struct t_tvshc {
	T_SHCW		*w;
	CONST T_TAD	*doc;		/* what it was made from, NULL nothing yet */
	UW		serial;		/* and its tad_serial: another document at the same address is another */
	CONST T_TADNODE	*body;
	TVREC		*tab;
	UW		cap;		/* a power of two, at least twice the records */
	UW		n;
	UW		pre, post;	/* the glue before and after the children */
	UB		*buf;		/* where a node is written out */
	SZ		bcap;
	T_TADNODE	**byslot;	/* the child each slot of the content object is, by SHC_ID_SLOT */
	UW		*slotid;	/* and the ID it had then */
	UW		nslot;
};

LOCAL UW hash_of( CONST T_TADNODE *nd, UW cap )
{
	UD	h = (UD)(UBINT)nd;

	h ^= h >> 17;
	h *= 0x9E3779B97F4A7C15ULL;
	return (UW)( h >> 32 ) & ( cap - 1 );
}

LOCAL TVREC *find( CONST TVREC *tab, UW cap, CONST T_TADNODE *nd )
{
	UW	i;

	if ( tab == NULL || cap == 0 ) {
		return NULL;
	}
	for ( i = hash_of(nd, cap); tab[i].nd != NULL; i = ( i + 1 ) & ( cap - 1 ) ) {
		if ( tab[i].nd == nd ) return (TVREC *)&tab[i];
	}
	return NULL;
}

LOCAL void put( TVREC *tab, UW cap, CONST TVREC *r )
{
	UW	i;

	for ( i = hash_of(r->nd, cap); tab[i].nd != NULL; i = ( i + 1 ) & ( cap - 1 ) ) ;
	tab[i] = *r;
}

/* A node, or the bytes around the body, written into s->buf: their length, or an error */
LOCAL ER out( T_TVSHC *s, CONST T_TAD *doc, CONST T_TADNODE *nd, INT which, SZ *p_len )
{
	SZ	need = 0;
	ER	er;

	er = ( which < 0 ) ? tad_write_node(nd, NULL, 0, &need)
			   : tad_write_around(doc, nd, (UINT)which, NULL, 0, &need);
	if ( er < E_OK ) {
		return er;
	}
	if ( need > s->bcap ) {
		SZ	ncap = ( s->bcap < 4096 ) ? 4096 : s->bcap;
		UB	*nb;

		while ( ncap < need ) ncap *= 2;
		nb = (UB *)Krealloc(s->buf, (size_t)ncap);
		if ( nb == NULL ) return E_NOMEM;
		s->buf = nb;
		s->bcap = ncap;
	}
	er = ( which < 0 ) ? tad_write_node(nd, s->buf, s->bcap, p_len)
			   : tad_write_around(doc, nd, (UINT)which, s->buf, s->bcap, p_len);
	return er;
}

/* Text of nothing but white space: glue between two elements */
LOCAL BOOL blank( CONST T_TADNODE *nd )
{
	CONST UB	*t;

	if ( nd->kind == TAD_ND_COMMENT || nd->kind == TAD_ND_DECL ) {
		return TRUE;
	}
	if ( nd->kind != TAD_ND_TEXT ) {
		return FALSE;
	}
	for ( t = nd->text; t != NULL && *t != 0; t++ ) {
		if ( *t != ' ' && *t != '\t' && *t != '\r' && *t != '\n' ) return FALSE;
	}
	return TRUE;
}

EXPORT ER tv_shc_new( T_SHCW *w, T_TVSHC **p_s )
{
	T_TVSHC	*s;

	if ( w == NULL || p_s == NULL ) {
		return E_PAR;
	}
	s = (T_TVSHC *)Kcalloc(1, sizeof(T_TVSHC));
	if ( s == NULL ) {
		return E_NOMEM;
	}
	s->w = w;
	*p_s = s;
	return E_OK;
}

EXPORT void tv_shc_free( T_TVSHC *s )
{
	if ( s == NULL ) {
		return;
	}
	FREE(s->tab);
	FREE(s->buf);
	FREE(s->byslot);
	FREE(s->slotid);
	FREE(s);
}

/* The child of each element by its slot, for tv_shc_node */
LOCAL ER slots_make( T_TVSHC *s )
{
	UW	i, top = 0;

	for ( i = 0; i < s->cap; i++ ) {
		if ( s->tab[i].nd != NULL && SHC_ID_SLOT(s->tab[i].id) + 1 > top ) top = SHC_ID_SLOT(s->tab[i].id) + 1;
	}
	if ( top > s->nslot ) {
		T_TADNODE	**nb = (T_TADNODE **)Krealloc(s->byslot, sizeof(T_TADNODE *) * top);
		UW		*ni;

		if ( nb == NULL ) return E_NOMEM;
		s->byslot = nb;
		ni = (UW *)Krealloc(s->slotid, sizeof(UW) * top);
		if ( ni == NULL ) return E_NOMEM;
		s->slotid = ni;
	}
	s->nslot = top;
	for ( i = 0; i < top; i++ ) {
		s->byslot[i] = NULL;
		s->slotid[i] = 0;
	}
	for ( i = 0; i < s->cap; i++ ) {
		if ( s->tab[i].nd != NULL ) {
			UW	k = SHC_ID_SLOT(s->tab[i].id);

			s->byslot[k] = s->tab[i].nd;
			s->slotid[k] = s->tab[i].id;
		}
	}
	return E_OK;
}

/* The glue before or after the children made what it is now; *p_id 0 makes it */
LOCAL ER glue( T_TVSHC *s, CONST T_TAD *doc, CONST T_TADNODE *body, INT which, UW *p_id, UW before )
{
	SZ	len = 0;
	ER	er;

	er = out(s, doc, body, which, &len);
	if ( er < E_OK ) {
		return er;
	}
	if ( *p_id == 0 ) {
		*p_id = shc_add(s->w, before, SHC_K_GLUE, NULL, s->buf, len);
		return ( *p_id != 0 ) ? E_OK : E_NOMEM;
	}
	return shc_set_text(s->w, *p_id, s->buf, len);
}

/* A document without a body: one piece of glue, the whole of it */
LOCAL ER whole_glue( T_TVSHC *s, CONST T_TAD *doc )
{
	SZ	need = 0, len = 0;
	ER	er;

	shc_clear(s->w);
	(void)tad_write_mem(doc, NULL, 0, &need);
	if ( need > s->bcap ) {
		UB	*nb = (UB *)Krealloc(s->buf, (size_t)need);

		if ( nb == NULL ) return E_NOMEM;
		s->buf = nb;
		s->bcap = need;
	}
	er = tad_write_mem(doc, s->buf, s->bcap, &len);
	if ( er < E_OK ) return er;
	s->pre = shc_add(s->w, SHC_END_AT, SHC_K_GLUE, NULL, s->buf, len);
	s->post = 0;
	return ( s->pre != 0 ) ? E_OK : E_NOMEM;
}

EXPORT ER tv_shc_sync( T_TVSHC *s, CONST T_TAD *doc, UINT flags, FN_TVSHC_BOX fn, void *arg )
{
	CONST T_TADNODE	*body;
	T_TADNODE	*c;
	TVREC		*ntab = NULL, *old;
	UW		ncap = 16, nn = 0, prev, i;
	BOOL		full;
	ER		er = E_OK;

	if ( s == NULL || doc == NULL ) {
		return E_PAR;
	}
	body = tad_body(doc);
	full = (BOOL)( doc != s->doc || tad_serial(doc) != s->serial || body != s->body );
	if ( body == NULL ) {
		er = whole_glue(s, doc);
		FREE(s->tab);
		s->tab = NULL;
		s->cap = s->n = 0;
		s->doc = ( er >= E_OK ) ? doc : NULL;
		s->serial = tad_serial(doc);
		s->body = NULL;
		s->nslot = 0;
		return er;
	}
	if ( full ) {
		shc_clear(s->w);
		FREE(s->tab);
		s->tab = NULL;
		s->cap = s->n = 0;
		s->pre = s->post = 0;
	}

	/* the table for the children there are now */
	for ( c = body->first; c != NULL; c = c->next ) nn++;
	while ( ncap < nn * 2 + 2 ) ncap *= 2;
	ntab = (TVREC *)Kcalloc(ncap, sizeof(TVREC));
	if ( ntab == NULL ) {
		er = E_NOMEM;
		goto fail;
	}

	er = glue(s, doc, body, TAD_WR_BEFORE, &s->pre, SHC_END_AT);
	if ( er >= E_OK ) er = glue(s, doc, body, TAD_WR_AFTER, &s->post, SHC_END_AT);
	if ( er >= E_OK && shc_next(s->w, s->pre) == 0 && s->pre != 0 ) {
		/* the glue after made first (the content was empty): the one before put ahead of it */
		er = shc_move(s->w, s->pre, s->post);
	}
	if ( er >= E_OK && shc_first(s->w) != s->pre ) {
		er = shc_move(s->w, s->pre, shc_first(s->w));
	}
	if ( er >= E_OK && shc_next(s->w, s->post) != 0 ) {
		er = shc_move(s->w, s->post, SHC_END_AT);
	}

	/*
	 * The elements whose nodes are no longer children go first, so
	 * that where each child stands is found among those that stay: a
	 * child after one taken away is then where it was, and is neither
	 * moved nor written again
	 */
	for ( c = body->first; c != NULL; c = c->next ) {
		old = find(s->tab, s->cap, c);
		if ( old != NULL ) old->seen = TRUE;
	}
	for ( i = 0; i < s->cap; i++ ) {
		if ( s->tab[i].nd != NULL && !s->tab[i].seen ) {
			(void)shc_del(s->w, s->tab[i].id);	/* its node is no child now: never found below */
		}
	}

	prev = s->pre;
	for ( c = body->first; c != NULL && er >= E_OK; c = c->next ) {
		TVREC		r;
		T_SHCRECT	box;
		UINT		kind = SHC_K_OTHER;
		BOOL		has_box = FALSE, gl = blank(c);
		UW		at = shc_next(s->w, prev);

		old = find(s->tab, s->cap, c);
		r.nd = c;
		r.gen = c->gen;
		r.seen = FALSE;
		if ( old == NULL ) {
			SZ	len = 0;

			er = out(s, doc, c, -1, &len);
			if ( er < E_OK ) break;
			if ( gl ) {
				kind = SHC_K_GLUE;
			} else if ( fn != NULL ) {
				has_box = fn(arg, c, &kind, &box);
			}
			r.id = shc_add(s->w, ( at != 0 ) ? at : SHC_END_AT, kind, has_box ? &box : NULL, s->buf, len);
			if ( r.id == 0 ) {
				er = E_NOMEM;
				break;
			}
		} else {
			r.id = old->id;
			if ( old->gen != c->gen ) {
				SZ	len = 0;

				er = out(s, doc, c, -1, &len);
				if ( er >= E_OK ) er = shc_set_text(s->w, r.id, s->buf, len);
			}
			if ( er >= E_OK && !gl && fn != NULL
			  && ( old->gen != c->gen || ( flags & TV_SHC_BOXES ) != 0 ) ) {
				CONST T_SHCELEM	*e = shc_welem(s->w, r.id);

				has_box = fn(arg, c, &kind, &box);
				if ( e != NULL && e->kind != kind ) {
					er = shc_set_kind(s->w, r.id, kind, e->flags);
				}
				if ( er >= E_OK ) er = shc_set_box(s->w, r.id, has_box ? &box : NULL);
			}
			if ( er >= E_OK && at != r.id ) {
				er = shc_move(s->w, r.id, ( at != 0 ) ? at : SHC_END_AT);
			}
		}
		if ( er < E_OK ) break;
		put(ntab, ncap, &r);
		prev = r.id;
	}

	if ( er < E_OK ) {
		goto fail;
	}
	FREE(s->tab);
	s->tab = ntab;
	s->cap = ncap;
	s->n = nn;
	if ( slots_make(s) < E_OK ) {
		ntab = NULL;
		er = E_NOMEM;
		goto fail;
	}
	s->doc = doc;
	s->serial = tad_serial(doc);
	s->body = body;
	return E_OK;

fail:
	/*
	 * Left part made: the next sync makes it all again (shc_clear and
	 * every child written), and saving does not take the content object
	 * meanwhile (ta_save writes the tree when ta_shc_sync fails).
	 */
	FREE(ntab);
	FREE(s->tab);
	s->tab = NULL;
	s->cap = s->n = 0;
	s->doc = NULL;
	s->body = NULL;
	s->nslot = 0;
	return er;
}

EXPORT UW tv_shc_id( CONST T_TVSHC *s, CONST T_TADNODE *nd )
{
	TVREC	*r;

	if ( s == NULL || s->body == NULL || nd == NULL ) {
		return 0;
	}
	while ( nd->parent != NULL && nd->parent != s->body ) {
		nd = nd->parent;
	}
	if ( nd->parent != s->body ) {
		return 0;
	}
	r = find(s->tab, s->cap, nd);
	return ( r != NULL ) ? r->id : 0;
}

EXPORT T_TADNODE *tv_shc_node( CONST T_TVSHC *s, UW id )
{
	UW	k = SHC_ID_SLOT(id);

	if ( s == NULL || id == 0 || k >= s->nslot || s->slotid[k] != id ) {
		return NULL;
	}
	return s->byslot[k];
}
