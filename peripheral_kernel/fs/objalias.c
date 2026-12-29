/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	objalias.c
 *	The second names of an object (design 7.2, links)
 *
 *	A box links an object once, and the link shows the object's own
 *	name. A POSIX program may give a file a second name that is not its
 *	own -- link(2) to another name, in the same box or another, as
 *	musl's sem_open does ("tmp-N" linked as "sem.NAME") --; the object
 *	stays one, and the second name is kept in its metadata, by the box
 *	it is in:
 *
 *	  "tessronos": { "alias": [ { "b": "<box>", "n": "<name>" } ... ],
 *	                 "noown": [ "<box>" ... ] }
 *
 *	alias lists the second names and the boxes they are in; noown the
 *	boxes that link the object only under second names (its own name was
 *	taken away there while second names stayed). A box is linked to the
 *	object as long as it holds a name of it, so TSFS's count of the links
 *	stays the count of the boxes, and the names are the links, and the
 *	second names, less the boxes in noown (knl_objal_extra).
 *
 *	The object's own name taken away where no box shows it any more,
 *	while second names stay, the object takes one of them as its own:
 *	after musl's "make tmp-N, link it as sem.NAME, unlink tmp-N" the
 *	object is named sem.NAME and has no second name. The desktop shows
 *	the object's own name in every link, as always: a second name is
 *	seen only by the programs that walk the boxes as directories
 *	(objfs.c).
 *
 *	A box's link to the object taken out by any other way -- thrown away
 *	or taken out of the box on the desktop, the box itself deleted --
 *	takes the box's entries out of the metadata as well: the link tables
 *	tell each link that goes (knl_objal_note, from TSFS's making the
 *	table again and from om's counting for a store that does not keep
 *	one), and a task of its own takes them out at once, holding no lock
 *	of the one that took the link out (al_task). Should that be lost
 *	(no memory), the entry is dropped the next time the object's second
 *	names change (al_prune). Changes are made under the object's lock
 *	(knl_obj_lock), the caller holding the boxes' (objfs.c); the box and
 *	the object are bumped (knl_ob_chg_bump) after, so that the names
 *	kept of the box are read again.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/obrec.h>
#include <ts/xf.h>
#include <ts/uuid.h>
#include "../obj/obj.h"
#include "objalias.h"

#define AL_NAME_MAX	1024		/* bytes of a second name at most */

/* ---------------------------------------------------------------- which objects have none */

/*
 * Whether an object has entries at all, and its extra names, kept by
 * its change serial (knl_ob_chg_serial), taken before its metadata was
 * read: a change since moves the serial, and the entry is not used.
 * Most objects have no second name, and stat and the listing of a box
 * then read no metadata for them. Two objects of one slot put each
 * other out: what is not kept is read again.
 */
#define AC_N		512

typedef struct {
	TS_UUID	u;
	UW	ser;
	INT	extra;
	BOOL	any;
	BOOL	used;
} ACE;

LOCAL ACE	ac_tab[AC_N];
LOCAL T_SPLOCK	al_spin;
LOCAL UW	al_spin_init = 0;

LOCAL void al_spin_ready( void )
{
	UW	was = 0;

	if ( __atomic_load_n(&al_spin_init, __ATOMIC_ACQUIRE) == 2 ) {
		return;
	}
	if ( __atomic_compare_exchange_n(&al_spin_init, &was, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		InitSpinLock(&al_spin);
		__atomic_store_n(&al_spin_init, 2, __ATOMIC_RELEASE);
		return;
	}
	while ( __atomic_load_n(&al_spin_init, __ATOMIC_ACQUIRE) != 2 ) ;
}

LOCAL ACE *ac_slot( CONST TS_UUID *u )
{
	UW	h = 2166136261u;
	INT	i;

	for ( i = 0; i < 16; i++ ) h = ( h ^ u->b[i] ) * 16777619u;
	return &ac_tab[h % AC_N];
}

/* What is kept of u, while its serial has not moved: FALSE when nothing is */
LOCAL BOOL ac_get( CONST TS_UUID *u, BOOL *p_any, INT *p_extra )
{
	ACE	*e = ac_slot(u);
	UW	ser = knl_ob_chg_serial(u);
	UINT	imask;
	BOOL	hit;

	al_spin_ready();
	ISpinLock(&al_spin, &imask);
	hit = (BOOL)( e->used && e->ser == ser && ts_uuid_cmp(&e->u, u) == 0 );
	if ( hit ) {
		if ( p_any != NULL ) *p_any = e->any;
		if ( p_extra != NULL ) *p_extra = e->extra;
	}
	ISpinUnlock(&al_spin, &imask);
	return hit;
}

LOCAL void ac_put( CONST TS_UUID *u, UW ser, BOOL any, INT extra )
{
	ACE	*e = ac_slot(u);
	UINT	imask;

	al_spin_ready();
	ISpinLock(&al_spin, &imask);
	e->u = *u;
	e->ser = ser;
	e->any = any;
	e->extra = extra;
	e->used = TRUE;
	ISpinUnlock(&al_spin, &imask);
}

/* Whether metadata j (len bytes) holds entries of second names */
LOCAL BOOL al_any( CONST UB *j, INT len )
{
	return (BOOL)( j != NULL && len > 0
		       && ( knl_oj_path(j, len, "tessronos", "alias") >= 0
			 || knl_oj_path(j, len, "tessronos", "noown") >= 0 ) );
}

typedef struct {
	TS_UUID	b;
	UB	*n;
} ALI;

typedef struct {
	INT	na;			/* second names */
	ALI	*a;
	INT	nn;			/* boxes without the own name */
	TS_UUID	*no;
	UB	*meta;			/* the metadata read, len bytes in cap */
	INT	len, cap;
} ALSET;

LOCAL void al_free( ALSET *s )
{
	INT	i;

	for ( i = 0; i < s->na; i++ ) {
		if ( s->a[i].n != NULL ) Kfree(s->a[i].n);
	}
	if ( s->a != NULL ) Kfree(s->a);
	if ( s->no != NULL ) Kfree(s->no);
	if ( s->meta != NULL ) Kfree(s->meta);
	knl_memset(s, 0, sizeof(*s));
}

LOCAL UB *al_dup( CONST UB *s )
{
	INT	n = knl_strlen((CONST char *)s);
	UB	*d = (UB *)Kmalloc((SZ)n + 1);

	if ( d != NULL ) knl_memcpy(d, s, n + 1);
	return d;
}

LOCAL BOOL al_uuid_at( CONST UB *j, INT len, INT p, TS_UUID *u )
{
	char	s[TS_UUID_STRLEN + 8];

	return (BOOL)( knl_oj_str(j, len, p, (UB *)s, sizeof(s)) > 0 && ts_str_to_uuid(s, u) >= E_OK );
}

/* The entries of metadata j (len bytes) into s (its arrays; s->meta is the caller's) */
LOCAL ER al_parse( CONST UB *j, INT len, ALSET *s )
{
	INT	arr, pos, p, v, n;
	UB	*nm;
	TS_UUID	b;

	arr = knl_oj_path(j, len, "tessronos", "alias");
	if ( arr >= 0 && j[arr] == '[' ) {
		for ( n = 0, pos = arr; knl_oj_next(j, len, arr, &pos) >= 0; n++ ) ;
		s->a = ( n > 0 ) ? (ALI *)Kmalloc(sizeof(ALI) * (SZ)n) : NULL;
		if ( n > 0 && s->a == NULL ) return E_NOMEM;
		pos = arr;
		while ( s->na < n && ( p = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
			if ( j[p] != '{' ) continue;
			v = knl_oj_member(j, len, p, "b");
			if ( v < 0 || !al_uuid_at(j, len, v, &b) ) continue;
			v = knl_oj_member(j, len, p, "n");
			if ( v < 0 ) continue;
			nm = (UB *)Kmalloc(AL_NAME_MAX + 1);
			if ( nm == NULL ) return E_NOMEM;
			if ( knl_oj_str(j, len, v, nm, AL_NAME_MAX + 1) <= 0 ) {
				Kfree(nm);
				continue;
			}
			s->a[s->na].b = b;
			s->a[s->na].n = nm;
			s->na++;
		}
	}
	arr = knl_oj_path(j, len, "tessronos", "noown");
	if ( arr >= 0 && j[arr] == '[' ) {
		for ( n = 0, pos = arr; knl_oj_next(j, len, arr, &pos) >= 0; n++ ) ;
		s->no = ( n > 0 ) ? (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n) : NULL;
		if ( n > 0 && s->no == NULL ) return E_NOMEM;
		pos = arr;
		while ( s->nn < n && ( p = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
			if ( al_uuid_at(j, len, p, &b) ) s->no[s->nn++] = b;
		}
	}
	return E_OK;
}

/* The second names of u read, with the kernel's rights */
LOCAL ER al_read( CONST TS_UUID *u, ALSET *s )
{
	INT	n;
	ER	er;

	knl_memset(s, 0, sizeof(*s));
	n = knl_ob_meta_all(u, 0, &s->meta, &s->cap);
	if ( n < 0 ) {
		return (ER)n;
	}
	s->len = n;
	er = al_parse(s->meta, s->len, s);
	if ( er < E_OK ) al_free(s);
	return er;
}

/* The links of box, Kmalloc'd: how many, or an error */
LOCAL INT box_links( CONST TS_UUID *box, TS_UUID **p_ids )
{
	TS_UUID	*ids = NULL;
	INT	max = 64, cnt = 0;
	ER	er;

	*p_ids = NULL;
	for ( ;; ) {
		ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)max);
		if ( ids == NULL ) return E_NOMEM;
		er = knl_ob_lnk_all(box, ids, max, &cnt);
		if ( er < E_OK ) {
			Kfree(ids);
			return er;
		}
		if ( cnt <= max ) break;
		Kfree(ids);
		max = cnt + 16;
	}
	*p_ids = ids;
	return cnt;
}

LOCAL BOOL box_links_to( CONST TS_UUID *box, CONST TS_UUID *u )
{
	TS_UUID	*ids;
	INT	n, i;
	BOOL	is = FALSE;

	n = box_links(box, &ids);
	for ( i = 0; i < n && !is; i++ ) {
		is = (BOOL)( ts_uuid_cmp(&ids[i], u) == 0 );
	}
	if ( ids != NULL ) Kfree(ids);
	return is;
}

LOCAL BOOL al_noown( CONST ALSET *s, CONST TS_UUID *box )
{
	INT	i;

	for ( i = 0; i < s->nn; i++ ) {
		if ( ts_uuid_cmp(&s->no[i], box) == 0 ) return TRUE;
	}
	return FALSE;
}

LOCAL INT al_count( CONST ALSET *s, CONST TS_UUID *box )
{
	INT	i, n = 0;

	for ( i = 0; i < s->na; i++ ) {
		if ( ts_uuid_cmp(&s->a[i].b, box) == 0 ) n++;
	}
	return n;
}

LOCAL INT al_index( CONST ALSET *s, CONST TS_UUID *box, CONST UB *name )
{
	INT	i;

	for ( i = 0; i < s->na; i++ ) {
		if ( ts_uuid_cmp(&s->a[i].b, box) == 0
		  && ( name == NULL || knl_strcmp((CONST char *)s->a[i].n, (CONST char *)name) == 0 ) ) {
			return i;
		}
	}
	return -1;
}

LOCAL void al_take( ALSET *s, INT i )
{
	Kfree(s->a[i].n);
	s->a[i] = s->a[--s->na];
}

LOCAL void no_take( ALSET *s, CONST TS_UUID *box )
{
	INT	i;

	for ( i = 0; i < s->nn; i++ ) {
		if ( ts_uuid_cmp(&s->no[i], box) == 0 ) {
			s->no[i] = s->no[--s->nn];
			return;
		}
	}
}

LOCAL ER no_add( ALSET *s, CONST TS_UUID *box )
{
	TS_UUID	*n;

	if ( al_noown(s, box) ) return E_OK;
	n = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( s->nn + 1 ));
	if ( n == NULL ) return E_NOMEM;
	if ( s->nn > 0 ) knl_memcpy(n, s->no, sizeof(TS_UUID) * s->nn);
	if ( s->no != NULL ) Kfree(s->no);
	s->no = n;
	s->no[s->nn++] = *box;
	return E_OK;
}

LOCAL ER al_add( ALSET *s, CONST TS_UUID *box, CONST UB *name )
{
	ALI	*n;
	UB	*d;

	if ( al_index(s, box, name) >= 0 ) return E_OK;
	d = al_dup(name);
	n = (ALI *)Kmalloc(sizeof(ALI) * (SZ)( s->na + 1 ));
	if ( d == NULL || n == NULL ) {
		if ( d != NULL ) Kfree(d);
		if ( n != NULL ) Kfree(n);
		return E_NOMEM;
	}
	if ( s->na > 0 ) knl_memcpy(n, s->a, sizeof(ALI) * s->na);
	if ( s->a != NULL ) Kfree(s->a);
	s->a = n;
	s->a[s->na].b = *box;
	s->a[s->na].n = d;
	s->na++;
	return E_OK;
}

/* The entries of boxes that no longer link u taken out */
LOCAL void al_prune( ALSET *s, CONST TS_UUID *u )
{
	INT	i, k;
	BOOL	seen;

	for ( i = 0; i < s->na; ) {
		for ( seen = FALSE, k = 0; k < i && !seen; k++ ) {
			seen = (BOOL)( ts_uuid_cmp(&s->a[k].b, &s->a[i].b) == 0 );
		}
		if ( !seen && !box_links_to(&s->a[i].b, u) ) {
			TS_UUID	b = s->a[i].b;
			INT	j;

			for ( j = s->na - 1; j >= 0; j-- ) {
				if ( ts_uuid_cmp(&s->a[j].b, &b) == 0 ) al_take(s, j);
			}
			no_take(s, &b);
			i = 0;
			continue;
		}
		i++;
	}
	for ( i = s->nn - 1; i >= 0; i-- ) {
		if ( al_count(s, &s->no[i]) == 0 ) s->no[i] = s->no[--s->nn];	/* no name left there: not kept */
	}
}

/* s written back into u's metadata (the members taken out when empty) */
LOCAL ER al_write( CONST TS_UUID *u, ALSET *s )
{
	UB	*t, *nw;
	INT	tcap, at, i, n, len, cap, obj;
	ER	er;

	tcap = 64 + s->nn * ( TS_UUID_STRLEN + 8 );
	for ( i = 0; i < s->na; i++ ) {
		tcap += TS_UUID_STRLEN + 24 + 6 * knl_strlen((CONST char *)s->a[i].n);
	}
	len = s->len;
	cap = len + 2 * tcap + 64;
	if ( (D)cap > OB_META_LIMIT ) return E_LIMIT;
	t = (UB *)Kmalloc((SZ)tcap + 1);
	nw = (UB *)Kmalloc((SZ)cap + 1);
	if ( t == NULL || nw == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( nw != NULL ) Kfree(nw);
		return E_NOMEM;
	}
	if ( len > 0 ) knl_memcpy(nw, s->meta, len);
	nw[len] = 0;
	n = len;

	obj = knl_oj_path(nw, n, "tessronos", NULL);
	if ( s->na == 0 ) {
		if ( obj >= 0 && nw[obj] == '{' ) n = knl_oj_drop(nw, n, obj, "alias");
	} else {
		at = knl_oj_put(t, 0, tcap, "[");
		for ( i = 0; i < s->na && at >= 0; i++ ) {
			if ( i > 0 ) at = knl_oj_put(t, at, tcap, ",");
			at = knl_oj_put(t, at, tcap, "{\"b\":");
			at = knl_oj_put_uuid(t, at, tcap, &s->a[i].b);
			at = knl_oj_put(t, at, tcap, ",\"n\":");
			at = knl_oj_put_str(t, at, tcap, s->a[i].n);
			at = knl_oj_put(t, at, tcap, "}");
		}
		if ( at >= 0 ) at = knl_oj_put(t, at, tcap, "]");
		n = ( at >= 0 ) ? knl_oj_set_path(nw, n, cap, "tessronos", "alias", t, at) : -1;
	}
	if ( n >= 0 ) {
		obj = knl_oj_path(nw, n, "tessronos", NULL);
		if ( s->nn == 0 ) {
			if ( obj >= 0 && nw[obj] == '{' ) n = knl_oj_drop(nw, n, obj, "noown");
		} else {
			at = knl_oj_put(t, 0, tcap, "[");
			for ( i = 0; i < s->nn && at >= 0; i++ ) {
				if ( i > 0 ) at = knl_oj_put(t, at, tcap, ",");
				at = knl_oj_put_uuid(t, at, tcap, &s->no[i]);
			}
			if ( at >= 0 ) at = knl_oj_put(t, at, tcap, "]");
			n = ( at >= 0 ) ? knl_oj_set_path(nw, n, cap, "tessronos", "noown", t, at) : -1;
		}
	}
	er = ( n < 0 ) ? E_SYS : knl_ob_meta_write(u, nw, n);
	Kfree(t);
	Kfree(nw);
	if ( er >= E_OK ) knl_ob_chg_bump(u);
	return er;
}

/* ---------------------------------------------------------------- the calls */

EXPORT INT knl_objal_parse( CONST UB *meta, INT len, CONST TS_UUID *box, UB **alias, INT max, BOOL *p_own )
{
	ALSET	s;
	INT	i, n = 0;
	ER	er;

	knl_memset(&s, 0, sizeof(s));
	*p_own = TRUE;
	if ( meta == NULL || len <= 0 ) {
		return 0;
	}
	er = al_parse(meta, len, &s);
	if ( er < E_OK ) {
		al_free(&s);
		return er;
	}
	*p_own = (BOOL)!al_noown(&s, box);
	for ( i = 0; i < s.na; i++ ) {
		if ( ts_uuid_cmp(&s.a[i].b, box) != 0 ) continue;
		if ( n < max ) {
			alias[n] = s.a[i].n;		/* handed over */
			s.a[i].n = NULL;
		}
		n++;
	}
	al_free(&s);
	if ( n > max ) n = max;
	return n;
}

EXPORT ER knl_ob_lnk_all_alias( CONST TS_UUID *box, TS_UUID *ids, UB **alias, INT max, INT *p_cnt )
{
	TS_UUID	*l;
	UB	*meta = NULL, *one[16];
	INT	n, i, k, m, cnt = 0, len, cap;
	UW	ser;
	BOOL	own, seen, any;

	if ( box == NULL || p_cnt == NULL || max < 0 || ( max > 0 && ( ids == NULL || alias == NULL ) ) ) {
		return E_PAR;
	}
	n = box_links(box, &l);
	if ( n < 0 ) {
		return (ER)n;
	}
	for ( i = 0; i < n; i++ ) {
		for ( seen = FALSE, k = 0; k < i && !seen; k++ ) {
			seen = (BOOL)( ts_uuid_cmp(&l[k], &l[i]) == 0 );
		}
		if ( seen ) continue;
		own = TRUE;
		m = 0;
		/* most have no second name, known without reading their metadata */
		if ( !ac_get(&l[i], &any, NULL) || any ) {
			ser = knl_ob_chg_serial(&l[i]);
			len = knl_ob_meta_all(&l[i], 0, &meta, &cap);
			if ( len > 0 ) {
				m = knl_objal_parse(meta, len, box, one, 16, &own);
				if ( m < 0 ) m = 0;
				if ( !al_any(meta, len) ) ac_put(&l[i], ser, FALSE, 0);
			} else if ( len == 0 ) {
				ac_put(&l[i], ser, FALSE, 0);
			}
		}
		if ( meta != NULL ) {
			Kfree(meta);
			meta = NULL;
		}
		if ( own ) {
			if ( cnt < max ) {
				ids[cnt] = l[i];
				alias[cnt] = NULL;
			}
			cnt++;
		}
		for ( k = 0; k < m; k++ ) {
			if ( cnt < max ) {
				ids[cnt] = l[i];
				alias[cnt] = one[k];
			} else {
				Kfree(one[k]);
			}
			cnt++;
		}
	}
	if ( l != NULL ) Kfree(l);
	*p_cnt = cnt;
	return E_OK;
}

EXPORT BOOL knl_objal_find( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name )
{
	ALSET	s;
	BOOL	is;

	if ( al_read(u, &s) < E_OK ) {
		return FALSE;
	}
	is = (BOOL)( al_index(&s, box, name) >= 0 );
	al_free(&s);
	return is;
}

EXPORT ER knl_objal_add( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name )
{
	ALSET	s;
	BOOL	linked;
	ER	er;

	if ( name == NULL || name[0] == 0 || knl_strlen((CONST char *)name) > AL_NAME_MAX ) {
		return E_PAR;
	}
	er = knl_obj_lock(u);
	if ( er < E_OK ) {
		return er;
	}
	er = al_read(u, &s);
	if ( er >= E_OK ) {
		al_prune(&s, u);
		linked = box_links_to(box, u);
		if ( !linked ) {
			er = knl_obj_link_add(box, u);
			if ( er >= E_OK ) er = no_add(&s, box);
		}
		if ( er >= E_OK ) er = al_add(&s, box, name);
		if ( er >= E_OK ) er = al_write(u, &s);
		if ( er < E_OK && !linked ) (void)knl_obj_link_del(box, u);
		al_free(&s);
	}
	knl_obj_unlock(u);
	knl_ob_chg_bump(box);
	return er;
}

EXPORT ER knl_objal_own( CONST TS_UUID *box, CONST TS_UUID *u )
{
	ALSET	s;
	ER	er;

	er = knl_obj_lock(u);
	if ( er < E_OK ) {
		return er;
	}
	er = al_read(u, &s);
	if ( er >= E_OK ) {
		if ( al_noown(&s, box) ) {
			no_take(&s, box);
			er = al_write(u, &s);
		}
		al_free(&s);
	}
	knl_obj_unlock(u);
	knl_ob_chg_bump(box);
	return er;
}

/*
 * u renamed to name, as its form keeps its name: the rename writes the
 * metadata, so s's copy of it is read again, for al_write to keep it
 */
LOCAL ER al_rename( CONST TS_UUID *u, CONST UB *name, BOOL file, ALSET *s )
{
	UB	*meta = NULL;
	INT	n, cap = 0;
	ER	er;

	/* the name is in the object: changed with the system's right, the box's asked by objfs before */
	er = file ? xf_rename_sys(u, name) : knl_obj_rename_sys(u, name);
	if ( er >= E_OK ) {
		n = knl_ob_meta_all(u, 0, &meta, &cap);
		if ( n < 0 ) {
			return (ER)n;
		}
		if ( s->meta != NULL ) Kfree(s->meta);
		s->meta = meta;
		s->len = n;
		s->cap = cap;
	}
	return er;
}

EXPORT INT knl_objal_del( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name, BOOL file )
{
	ALSET	s;
	INT	i, links, owns, r = 0;
	TS_UUID	other;
	ER	er;

	er = knl_obj_lock(u);
	if ( er < E_OK ) {
		return er;
	}
	er = al_read(u, &s);
	if ( er < E_OK ) {
		knl_obj_unlock(u);
		return er;
	}
	al_prune(&s, u);
	if ( s.na == 0 && s.nn == 0 ) {
		/* no second name anywhere: the link goes, as always */
		al_free(&s);
		knl_obj_unlock(u);
		er = knl_obj_link_del(box, u);
		return ( er < E_OK ) ? er : 1;
	}
	if ( name != NULL ) {
		i = al_index(&s, box, name);
		if ( i < 0 ) {
			er = E_NOEXS;
		} else {
			al_take(&s, i);
			if ( al_noown(&s, box) && al_count(&s, box) == 0 ) {
				no_take(&s, box);
				er = knl_obj_link_del(box, u);	/* the box's last name of it */
				r = 1;
			}
			if ( er >= E_OK ) er = al_write(u, &s);
		}
	} else {
		links = knl_obj_refs(u);
		owns = links - s.nn;		/* boxes that show the own name */
		if ( owns > 1 ) {
			/* shown by its own name elsewhere: only this box stops */
			if ( al_count(&s, box) > 0 ) {
				er = no_add(&s, box);
			} else {
				er = knl_obj_link_del(box, u);
				r = 1;
			}
		} else if ( ( i = al_index(&s, box, NULL) ) >= 0 ) {
			/* its last own name: it takes this box's second name as its own */
			er = al_rename(u, s.a[i].n, file, &s);
			if ( er >= E_OK ) {
				al_take(&s, i);
			} else {
				er = no_add(&s, box);
			}
		} else {
			/* its last own name, second names only in other boxes: one of them becomes its own */
			er = knl_obj_link_del(box, u);
			r = 1;
			if ( er >= E_OK && s.na > 0 ) {
				other = s.a[0].b;
				if ( al_rename(u, s.a[0].n, file, &s) >= E_OK ) {
					al_take(&s, 0);
					no_take(&s, &other);
					knl_ob_chg_bump(&other);
				}
			}
		}
		if ( er >= E_OK ) er = al_write(u, &s);
	}
	al_free(&s);
	knl_obj_unlock(u);
	knl_ob_chg_bump(box);
	return ( er < E_OK ) ? er : r;
}

EXPORT INT knl_objal_extra( CONST TS_UUID *u )
{
	UB	*meta = NULL;
	INT	len, cap, n = 0;
	UW	ser;
	BOOL	any = FALSE;
	ALSET	s;

	if ( ac_get(u, NULL, &n) ) {
		return n;
	}
	ser = knl_ob_chg_serial(u);		/* before: a change while it is read shows */
	len = knl_ob_meta_all(u, 0, &meta, &cap);
	if ( len > 0 ) {
		knl_memset(&s, 0, sizeof(s));
		if ( al_parse(meta, len, &s) >= E_OK ) {
			n = s.na - s.nn;
			any = (BOOL)( s.na > 0 || s.nn > 0 );
			ac_put(u, ser, any, n);
		}
		al_free(&s);
	} else if ( len == 0 ) {
		ac_put(u, ser, FALSE, 0);
	}
	if ( meta != NULL ) Kfree(meta);
	return n;
}

/* ---------------------------------------------------------------- links that went */

/*
 * The box's entries taken out of u's metadata, the box no longer
 * linking u: nothing when it links u again meanwhile
 */
LOCAL void al_gone( CONST TS_UUID *box, CONST TS_UUID *u )
{
	ALSET	s;
	INT	i, na, nn;
	BOOL	any;

	if ( ac_get(u, &any, NULL) && !any ) {
		return;
	}
	if ( knl_obj_lock(u) < E_OK ) {
		return;
	}
	if ( al_read(u, &s) >= E_OK ) {
		na = s.na;
		nn = s.nn;
		if ( ( na > 0 || nn > 0 ) && !box_links_to(box, u) ) {
			for ( i = s.na - 1; i >= 0; i-- ) {
				if ( ts_uuid_cmp(&s.a[i].b, box) == 0 ) al_take(&s, i);
			}
			no_take(&s, box);
			if ( s.na != na || s.nn != nn ) (void)al_write(u, &s);
		}
		al_free(&s);
	}
	knl_obj_unlock(u);
}

/*
 * The links that went, waiting for al_task: a ring made twice as large
 * each time it fills (outside the lock, put in under it), up to AQ_MAX;
 * past that, or with no memory, one is lost, and al_prune drops its
 * entries later.
 */
#define AQ_FIRST	256
#define AQ_MAX		65536

typedef struct {
	TS_UUID	box, u;
} AQE;

LOCAL AQE	*aq_tbl = NULL;
LOCAL INT	aq_n = 0, aq_cap = 0, aq_head = 0;
LOCAL ID	al_tid = 0;
LOCAL BOOL	al_busy = FALSE;		/* al_task has one taken and not yet done */

EXPORT void knl_objal_note( CONST TS_UUID *box, CONST TS_UUID *u )
{
	AQE	*fresh, *old;
	UINT	imask;
	INT	i, cap;
	BOOL	any, done = FALSE;

	if ( box == NULL || u == NULL || ( ac_get(u, &any, NULL) && !any ) ) {
		return;				/* known to have no second name */
	}
	al_spin_ready();
	for ( ;; ) {
		ISpinLock(&al_spin, &imask);
		if ( aq_n < aq_cap ) {
			AQE	*q = &aq_tbl[( aq_head + aq_n ) % aq_cap];

			q->box = *box;
			q->u = *u;
			aq_n++;
			done = TRUE;
		}
		cap = aq_cap;
		ISpinUnlock(&al_spin, &imask);
		if ( done || cap >= AQ_MAX ) {
			break;
		}
		cap = ( cap > 0 ) ? cap * 2 : AQ_FIRST;
		fresh = (AQE *)Kmalloc(sizeof(AQE) * (SZ)cap);
		if ( fresh == NULL ) {
			break;
		}
		ISpinLock(&al_spin, &imask);
		old = NULL;
		if ( cap > aq_cap ) {
			for ( i = 0; i < aq_n; i++ ) fresh[i] = aq_tbl[( aq_head + i ) % aq_cap];
			old = aq_tbl;
			aq_tbl = fresh;
			aq_cap = cap;
			aq_head = 0;
			fresh = NULL;
		}
		ISpinUnlock(&al_spin, &imask);
		if ( old != NULL ) Kfree(old);
		if ( fresh != NULL ) Kfree(fresh);
	}
	if ( done && al_tid > 0 ) {
		(void)tk_wup_tsk(al_tid);
	}
}

LOCAL BOOL aq_take( AQE *e )
{
	UINT	imask;
	BOOL	got = FALSE;

	al_spin_ready();
	ISpinLock(&al_spin, &imask);
	if ( aq_n > 0 ) {
		*e = aq_tbl[aq_head];
		aq_head = ( aq_head + 1 ) % aq_cap;
		aq_n--;
		got = TRUE;
		al_busy = TRUE;
	}
	ISpinUnlock(&al_spin, &imask);
	return got;
}

/*
 * The links that went taken out of the metadata, by a task of its own:
 * the one that took a link out may hold the box's lock, the store's, or
 * the volume's, and al_gone takes the object's and reads boxes
 */
LOCAL void al_task( INT stacd, void *exinf )
{
	AQE	e;

	for ( ;; ) {
		while ( aq_take(&e) ) {
			al_gone(&e.box, &e.u);
			__atomic_store_n(&al_busy, FALSE, __ATOMIC_RELEASE);
		}
		(void)tk_slp_tsk(TMO_FEVR);
	}
}

/* Whether no link that went waits to be taken out (a look without the lock) */
EXPORT BOOL knl_objal_idle( void )
{
	return (BOOL)( __atomic_load_n(&aq_n, __ATOMIC_ACQUIRE) == 0
		       && !__atomic_load_n(&al_busy, __ATOMIC_ACQUIRE) );
}

EXPORT void knl_objal_start( void )
{
	T_CTSK	ct;
	ID	tid;

	if ( al_tid > 0 ) {
		return;
	}
	ct.exinf = NULL;
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)al_task;
	ct.itskpri = 20;
	ct.stksz = 16 * 1024;
	tid = tk_cre_tsk(&ct);
	if ( tid > 0 && tk_sta_tsk(tid, 0) >= E_OK ) {
		al_tid = tid;
		(void)tk_wup_tsk(tid);		/* those noted before it was */
	}
}
