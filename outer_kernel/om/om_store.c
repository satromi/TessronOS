/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	om_store.c
 *	The real objects a program shows and edits (design 16.3.3, 18)
 *
 *	An object is reached by its identity through the basic operations
 *	of the object layer: its metadata, its records, the resources
 *	beside them (obj/obrec.c). Where they are kept -- the files a TADjs
 *	Desktop writes, on a volume the file manager has attached -- is the
 *	object layer's business, and so is who may read or change them.
 *
 *	What is read is kept. A link is drawn every time the document it
 *	stands in is drawn, and going to the disk for the name and the
 *	content each time means a file opened and a directory walked for
 *	every link on every screen. On a page of twenty links that came to
 *	twenty seconds -- more than everything else the drawing does put
 *	together.
 *
 *	The store owns what it has read until it is emptied. A record that
 *	has been parsed keeps its bytes with it, because the tree points
 *	into them.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/om.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/img.h>
#include <ts/dt.h>
#include <ts/sysdef.h>
#include <ts/wm.h>
#include <ts/fn.h>
#include <ts/bytes.h>
#include "obj/obj.h"
#include "omlayer.h"
#include "tkernel/pfalloc.h"
#include <ts/dlog.h>

/*
 * The table of objects held (design 11.x, om_store): its entries, each
 * an object's record with its document, or its metadata (recno -1) with
 * what a link's band shows. The table is sized once, from the memory
 * the machine has: ST_BUDGET_PERMILLE of it for the entries and their
 * icons, counted at their real size (an icon is as large as it was
 * decoded, larger on a screen of more pixels to the inch). The number
 * of entries is what the budget holds at ST_ENTRY_ICON bytes of icon
 * each, between ST_MIN and ST_LIMIT. When either runs out, an entry
 * nothing is using makes room, the one asked for the longest time ago
 * (slot_of).
 */
#define ST_BUDGET_PERMILLE	5	/* 0.5% of the memory */
#define ST_ENTRY_ICON		1024	/* an icon of 16 x 16, the smallest drawn */
#define ST_MIN			256
#define ST_LIMIT		8192
#define ST_ORPHANS		32	/* icons in use when their entry was let go */
#define ST_KEEP			16	/* the entries asked for last, never made room of */

typedef struct {
	BOOL	used;
	TS_UUID	id;
	INT	recno;			/* -1: the metadata rather than a record */
	T_TAD	*doc;
	UB	*xml;
	SZ	snap;			/* how long its text came to when last written out */
	BOOL	redo;			/* the record was replaced by another: read it again */
	T_TAD	*odoc;			/* what was read before it was read again: a drawing */
	UB	*oxml;			/* begun on it may still be going through it */
	UB	*name;			/* the whole name, its escapes undone (NULL none) */
	SZ	namelen;
	BOOL	named;			/* the name has been looked for */
	BOOL	has_name;		/* and was found */
	UW	paper;			/* what it is written on */
	BOOL	has_paper;
	/* what a link's band says of it: its relationship, its program, its date */
	BOOL	described;
	UB	*rel;			/* its relationship as the band says it, whole (NULL none) */
	UB	*app;			/* the program it opens with, by its shown name (NULL none) */
	TS_TIME	updated;
	BOOL	has_updated;
	/* its icon */
	BOOL	icon_tried;
	UW	*icon;
	INT	icon_w, icon_h;
	/* the volume it is on, and the volumes' number when that was looked for (0 not yet) */
	ID	vol;
	UW	volser;
	UW	stamp;			/* when it was last asked for (st_clock) */
	INT	icon_pins;		/* drawings holding its icon (store_icon to icon_done) */
	SZ	icon_bytes;
	INT	hnext;			/* the next in its hash chain, or in the free list */
	INT	lprev, lnext;		/* the order of use, the latest first */
} STENT;

LOCAL STENT	*st_tab = NULL;
LOCAL INT	st_max = 0;		/* entries */
LOCAL INT	*st_hash = NULL;	/* the first entry of each chain, -1 none */
LOCAL UW	st_hmask = 0;
LOCAL INT	st_free = -1;		/* unused entries, chained by hnext */
LOCAL INT	st_lru = -1, st_lru_tail = -1;
LOCAL SZ	st_bytes = 0;		/* entries in use and their icons */
LOCAL INT	st_used = 0;		/* entries in use */
LOCAL INT	st_cap = 0;		/* entries at most, for the tests (om_store_cap); 0 the table */
LOCAL SZ	st_budget = 0;
LOCAL UW	st_clock = 0;
LOCAL UW	st_evicted = 0;		/* entries made room of, counted (om_store_stat) */
LOCAL CONST UW	*st_orphan[ST_ORPHANS];	/* icons let go while drawn, freed when done */
LOCAL INT	st_orphan_pins[ST_ORPHANS];

/*
 * Pictures, by the file name the record gives them. Decoding one is the
 * whole of the cost of showing it, and the same picture is shown on
 * every screen the record is on.
 */
/*
 * The pictures are held to a budget of their own, counted at their
 * decoded size (width x height x 4): PIC_BUDGET_PERMILLE of the memory,
 * between PIC_BUDGET_MIN and PIC_BUDGET_MAX, in at most PIC_MAX of them.
 * A picture a drawing holds (picture to picture_done) is never let go;
 * of the others, the one asked for the longest time ago goes first.
 */
#define PIC_MAX			512
#define PIC_NAME		80
#define PIC_BUDGET_PERMILLE	20		/* 2% of the memory */
#define PIC_BUDGET_MIN		( (SZ)16 * 1024 * 1024 )
#define PIC_BUDGET_MAX		( (SZ)256 * 1024 * 1024 )

typedef struct {
	BOOL	used;
	UB	name[PIC_NAME];
	UW	*px;
	INT	w, h;
	BOOL	bad;			/* looked for and not usable */
	BOOL	stale;			/* written anew while drawn: found by no name, freed when done */
	INT	pins;			/* drawings holding px */
	UW	stamp;			/* when it was last asked for */
	SZ	bytes;
} STPIC;

LOCAL STPIC	st_pic[PIC_MAX];
LOCAL SZ	st_pic_bytes = 0;
LOCAL SZ	st_pic_budget = 0;
LOCAL UW	st_pic_clock = 0;
LOCAL UW	st_pic_evicted = 0;

/*
 * The table's lock. The desktop's task reads and draws through the store;
 * other tasks reach it too (a process renaming an object through the
 * file system, ファイル変換, the forced quit emptying it), on other
 * processors. Taking an entry, making room and letting entries go are
 * done under it. The lock may be taken again by the task holding it.
 */
LOCAL ID	st_mtx = 0;
LOCAL ID	st_owner = 0;
LOCAL INT	st_depth = 0;
LOCAL ID	st_home = 0;		/* the task that draws through the store (om_store_files) */

LOCAL void st_lock( void )
{
	ID	me = tk_get_tid();

	if ( st_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		/* the first to set it wins; tasks on other processors race here */
		if ( id > 0 && atomic_cmpxchg((UW *)&st_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	/* only this task ever sets st_owner to itself */
	if ( st_owner == me ) {
		st_depth++;
		return;
	}
	(void)tk_loc_mtx(st_mtx, TMO_FEVR);
	st_owner = me;
	st_depth = 1;
}

LOCAL void st_unlock( void )
{
	if ( --st_depth == 0 ) {
		st_owner = 0;
		(void)tk_unl_mtx(st_mtx);
	}
}

LOCAL INT	store_name( CONST T_VOBJ *v, UB *buf, INT max, void *arg );
LOCAL INT	store_label( CONST T_VOBJ *v, UB *buf, INT max, void *arg );
LOCAL ER	store_icon( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h, void *arg );
LOCAL ER	store_paper( CONST T_VOBJ *v, UW *p_colour, void *arg );
LOCAL UINT	store_state( CONST T_VOBJ *v, void *arg );
LOCAL T_TAD	*store_open( CONST T_VOBJ *v, void *arg );
LOCAL void	meta_forget( CONST TS_UUID *id );

/* The table made, on first use, as large as the memory says (with the lock held) */
LOCAL BOOL st_make( void )
{
	UD	mem = knl_pf_total_count(-1) * 4096;	/* pages of 4KB */
	SZ	budget = (SZ)( mem / 1000 * ST_BUDGET_PERMILLE );
	INT	n = (INT)( budget / (SZ)( sizeof(STENT) + ST_ENTRY_ICON ) ), i;
	UW	nb = 1;

	if ( st_tab != NULL ) {
		return TRUE;
	}
	if ( n < ST_MIN ) n = ST_MIN;
	if ( n > ST_LIMIT ) n = ST_LIMIT;
	while ( nb < (UW)n ) nb <<= 1;
	for ( ; n >= ST_MIN / 2; n /= 2 ) {
		st_tab = (STENT *)Kcalloc((SZ)n, sizeof(STENT));
		st_hash = (INT *)Kmalloc((SZ)nb * sizeof(INT));
		if ( st_tab != NULL && st_hash != NULL ) break;
		if ( st_tab != NULL ) Kfree(st_tab);
		if ( st_hash != NULL ) Kfree(st_hash);
		st_tab = NULL;
		st_hash = NULL;
	}
	if ( st_tab == NULL ) {
		return FALSE;
	}
	st_max = n;
	st_hmask = nb - 1;
	st_budget = ( budget > (SZ)n * (SZ)sizeof(STENT) ) ? budget : (SZ)n * (SZ)sizeof(STENT);
	for ( i = 0; i < (INT)nb; i++ ) st_hash[i] = -1;
	for ( i = 0; i < n; i++ ) st_tab[i].hnext = ( i + 1 < n ) ? i + 1 : -1;
	st_free = 0;
	st_lru = st_lru_tail = -1;
	st_bytes = 0;
	st_used = 0;
	st_pic_budget = (SZ)( mem / 1000 * PIC_BUDGET_PERMILLE );
	if ( st_pic_budget < PIC_BUDGET_MIN ) st_pic_budget = PIC_BUDGET_MIN;
	if ( st_pic_budget > PIC_BUDGET_MAX ) st_pic_budget = PIC_BUDGET_MAX;
	return TRUE;
}

LOCAL UW st_hash_of( CONST TS_UUID *id, INT recno )
{
	CONST UB	*b = (CONST UB *)id;
	UW		h = 2166136261U;
	UINT		i;

	for ( i = 0; i < sizeof(TS_UUID); i++ ) {
		h = ( h ^ b[i] ) * 16777619U;
	}
	return ( h ^ (UW)recno ) & st_hmask;
}

LOCAL void lru_unlink( INT i )
{
	STENT	*e = &st_tab[i];

	if ( e->lprev >= 0 ) st_tab[e->lprev].lnext = e->lnext; else st_lru = e->lnext;
	if ( e->lnext >= 0 ) st_tab[e->lnext].lprev = e->lprev; else st_lru_tail = e->lprev;
	e->lprev = e->lnext = -1;
}

LOCAL void lru_front( INT i )
{
	STENT	*e = &st_tab[i];

	e->lprev = -1;
	e->lnext = st_lru;
	if ( st_lru >= 0 ) st_tab[st_lru].lprev = i; else st_lru_tail = i;
	st_lru = i;
}

/* An icon a drawing still holds, kept until it says it is done (icon_done) */
LOCAL void icon_orphan( CONST UW *px, INT pins )
{
	INT	k;

	for ( k = 0; k < ST_ORPHANS; k++ ) {
		if ( st_orphan[k] == NULL ) {
			st_orphan[k] = px;
			st_orphan_pins[k] = pins;
			return;
		}
	}
	/* no room to remember it: left allocated rather than freed under a drawing */
}

/* The name an entry keeps, let go; its bytes are counted with the entry's */
LOCAL void name_drop( STENT *e )
{
	if ( e->name != NULL ) {
		st_bytes -= e->namelen + 1;
		Kfree(e->name);
		e->name = NULL;
	}
	e->namelen = 0;
}

/* The shown name of the program it opens with, and the relationship, let go */
LOCAL void app_drop( STENT *e )
{
	if ( e->app != NULL ) {
		Kfree(e->app);
		e->app = NULL;
	}
	if ( e->rel != NULL ) {
		Kfree(e->rel);
		e->rel = NULL;
	}
}

/* The icon an entry keeps, let go; one a drawing still holds is freed when it is done */
LOCAL void icon_drop( STENT *e )
{
	if ( e->icon != NULL ) {
		if ( e->icon_pins > 0 ) {
			icon_orphan(e->icon, e->icon_pins);
		} else {
			Kfree(e->icon);
		}
		e->icon = NULL;
	}
	st_bytes -= e->icon_bytes;
	e->icon_bytes = 0;
	e->icon_pins = 0;
}

/* Entry i let go: out of its chain and the order of use, onto the free list */
LOCAL void st_release( INT i )
{
	STENT	*e = &st_tab[i];
	UW	h = st_hash_of(&e->id, e->recno);
	INT	*pp = &st_hash[h];

	while ( *pp >= 0 && *pp != i ) pp = &st_tab[*pp].hnext;
	if ( *pp == i ) *pp = e->hnext;
	lru_unlink(i);
	name_drop(e);
	app_drop(e);
	if ( e->doc != NULL ) tad_free(e->doc);
	if ( e->xml != NULL ) Kfree(e->xml);
	if ( e->odoc != NULL ) tad_free(e->odoc);
	if ( e->oxml != NULL ) Kfree(e->oxml);
	icon_drop(e);
	st_bytes -= (SZ)sizeof(STENT);
	st_used--;
	e->used = FALSE;
	e->doc = NULL;
	e->xml = NULL;
	e->odoc = NULL;
	e->oxml = NULL;
	e->redo = FALSE;
	e->hnext = st_free;
	st_free = i;
}

/*
 * The entry asked for the longest time ago that nothing is using: no
 * document (a window may be showing it), no drawing holding its icon,
 * and not among the last ST_KEEP asked for. -1 if there is none.
 */
LOCAL INT st_victim( void )
{
	INT	i;

	for ( i = st_lru_tail; i >= 0; i = st_tab[i].lprev ) {
		STENT	*e = &st_tab[i];

		if ( (INT)( st_clock - e->stamp ) < ST_KEEP ) {
			return -1;		/* the rest are newer still */
		}
		if ( e->doc == NULL && e->xml == NULL && e->icon_pins == 0 ) {
			return i;
		}
	}
	return -1;
}

/* Room made for bytes more by the task that may make it; FALSE if not */
LOCAL BOOL st_room( SZ more )
{
	BOOL	home = (BOOL)( st_home == 0 || tk_get_tid() == st_home );

	while ( st_free < 0 || st_bytes + more > st_budget
	     || ( st_cap > 0 && more == (SZ)sizeof(STENT) && st_used >= st_cap ) ) {
		INT	v = home ? st_victim() : -1;

		if ( v < 0 ) {
			return (BOOL)( st_free >= 0 );	/* over the budget, but not by an entry */
		}
		st_release(v);
		st_evicted++;
	}
	return TRUE;
}

/*
 * The entry of an object's record (-1 its metadata), found or taken.
 * Taking one when the table is full makes room (st_room): only the task
 * that draws through the store does, so another task never has an entry
 * it is using let go under it, and only of an entry nothing is using.
 * Everything that reads or writes an entry holds the table's lock for
 * the whole of it (the store_ hooks, the om_store_ calls), and an icon
 * handed out stays until the drawing says it is done with it.
 */
LOCAL INT slot_of( CONST TS_UUID *id, INT recno )
{
	INT	i;
	UW	h;
	STENT	*e;

	st_lock();
	if ( !st_make() ) {
		st_unlock();
		return -1;
	}
	h = st_hash_of(id, recno);
	for ( i = st_hash[h]; i >= 0; i = st_tab[i].hnext ) {
		if ( st_tab[i].recno == recno && ts_uuid_same(&st_tab[i].id, id) ) {
			st_tab[i].stamp = ++st_clock;
			lru_unlink(i);
			lru_front(i);
			st_unlock();
			return i;
		}
	}
	if ( !st_room((SZ)sizeof(STENT)) ) {
		st_unlock();
		return -1;
	}
	i = st_free;
	e = &st_tab[i];
	st_free = e->hnext;
	knl_memset(e, 0, sizeof(*e));
	e->used     = TRUE;
	e->id       = *id;
	e->recno    = recno;
	e->stamp    = ++st_clock;
	e->hnext    = st_hash[h];
	st_hash[h]  = i;
	lru_front(i);
	st_bytes += (SZ)sizeof(STENT);
	st_used++;
	st_unlock();

	return i;
}

/* ---------------------------------------------------------------- reading */

/*
 * A colour written as "#rrggbb" in the metadata. Answers below E_OK when
 * the text is not a colour, which is not a fault: an object that does
 * not say is written on the system's own paper.
 */
LOCAL ER hex_colour( CONST UB *p, INT n, UW *p_col )
{
	UW	v = 0;
	INT	i;

	if ( n < 7 || p[0] != '#' ) {
		return E_PAR;
	}
	for ( i = 1; i < 7; i++ ) {
		UB	c = p[i];
		UW	d;

		if ( c >= '0' && c <= '9' )      d = (UW)( c - '0' );
		else if ( c >= 'a' && c <= 'f' ) d = (UW)( c - 'a' + 10 );
		else if ( c >= 'A' && c <= 'F' ) d = (UW)( c - 'A' + 10 );
		else                             return E_PAR;
		v = ( v << 4 ) | d;
	}
	*p_col = v;

	return E_OK;
}

/*
 * What the object is written on: "backgroundColor" in its metadata.
 * The key is looked for by hand for the same reason the name is -- two
 * keys out of a file this layer does not otherwise care about are not
 * worth a parser.
 */
LOCAL ER store_paper_u( CONST T_VOBJ *v, UW *p_colour, void *arg )
{
	UB	*meta;
	SZ	size = 0;
	INT	i, slot;
	ER	er = E_NOEXS;

	slot = slot_of(&v->target, -1);
	if ( slot >= 0 && st_tab[slot].has_paper ) {
		if ( p_colour != NULL ) {
			*p_colour = st_tab[slot].paper;
		}
		return E_OK;
	}
	meta = knl_obj_meta(&v->target, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	for ( i = 0; i + 24 < (INT)size; i++ ) {
		if ( meta[i] != '"' || meta[i + 1] != 'b' ) {
			continue;
		}
		if ( !knl_obj_json_is(meta + i + 1, (INT)size - i - 1, "backgroundColor") ) {
			continue;
		}
		{
			INT	j = i + 17;
			UW	col = 0;

			while ( j < (INT)size && meta[j] != '"' ) {
				j++;		/* past the colon and the space */
			}
			j++;
			if ( j + 7 <= (INT)size
			  && hex_colour(meta + j, 7, &col) >= E_OK ) {
				if ( p_colour != NULL ) {
					*p_colour = col;
				}
				if ( slot >= 0 ) {
					st_tab[slot].paper = col;
					st_tab[slot].has_paper = TRUE;
				}
				er = E_OK;
			}
		}
		break;
	}
	Kfree(meta);

	return er;
}

LOCAL ER store_paper( CONST T_VOBJ *v, UW *p_colour, void *arg )
{
	ER r;

	st_lock();
	r = store_paper_u(v, p_colour, arg);
	st_unlock();
	return r;
}

/*
 * The object's whole name, with the table's lock held: the one the entry
 * keeps, or read from the metadata ("name", its escapes undone) and
 * kept. When there is no entry to keep it in, it is answered in memory
 * of its own in *p_own for the caller to free. NULL when it has none.
 * A name that could not be read for want of memory is not remembered as
 * missing, so it is looked for again.
 */
LOCAL CONST UB *name_of_u( CONST TS_UUID *id, SZ *p_len, UB **p_own )
{
	UB	*meta, *nm = NULL;
	SZ	size = 0, n = 0;
	INT	slot, at;
	BOOL	str = FALSE;

	*p_own = NULL;
	*p_len = 0;
	slot = slot_of(id, -1);
	if ( slot >= 0 && st_tab[slot].named ) {
		if ( !st_tab[slot].has_name ) {
			return NULL;
		}
		*p_len = st_tab[slot].namelen;
		return st_tab[slot].name;
	}
	meta = knl_obj_meta(id, &size);
	if ( meta == NULL ) {
		if ( slot >= 0 ) {
			st_tab[slot].named = TRUE;
		}
		return NULL;
	}
	at = knl_obj_json_key(meta, 0, (INT)size, "name");
	if ( at >= 0 && meta[at] == '"' ) {
		str = TRUE;
		nm = knl_obj_json_unquote(meta, at, size, &n);
	}
	Kfree(meta);
	if ( str && nm == NULL ) {
		DLOG(OB, (UB *)"om: no memory for an object's name\n");
		return NULL;
	}
	if ( nm != NULL && n == 0 ) {
		Kfree(nm);
		nm = NULL;
	}
	if ( slot < 0 ) {
		*p_own = nm;
		*p_len = n;
		return nm;
	}
	name_drop(&st_tab[slot]);
	st_tab[slot].name = nm;
	st_tab[slot].namelen = ( nm != NULL ) ? n : 0;
	st_tab[slot].named = TRUE;
	st_tab[slot].has_name = (BOOL)( nm != NULL );
	if ( nm != NULL ) {
		st_bytes += n + 1;
	}
	*p_len = st_tab[slot].namelen;
	return nm;
}

/* What of s fits in max bytes and a 0, cut at a whole letter; answers what was put */
LOCAL SZ put_fit( UB *buf, SZ max, CONST UB *s, SZ len )
{
	SZ	k;

	if ( max < 1 ) {
		return 0;
	}
	k = knl_utf8_fit(s, len, max - 1);
	knl_memcpy(buf, s, k);
	buf[k] = 0;
	return k;
}

/*
 * The link's source of names (T_TVSRC.name): what fits of the name,
 * and how many bytes that came to.
 */
LOCAL INT store_name( CONST T_VOBJ *v, UB *buf, INT max, void *arg )
{
	CONST UB	*nm;
	UB		*own;
	SZ		n;
	INT		r = -1;

	if ( buf == NULL || max < 1 ) {
		return -1;
	}
	st_lock();
	nm = name_of_u(&v->target, &n, &own);
	if ( nm != NULL ) {
		r = (INT)put_fit(buf, (SZ)max, nm, n);
	} else {
		buf[0] = 0;
	}
	st_unlock();
	if ( own != NULL ) {
		Kfree(own);
	}
	return r;
}

LOCAL T_TAD *store_open_u( CONST T_VOBJ *v, void *arg )
{
	UB	*xml;
	SZ	size = 0;
	T_TAD	*doc = NULL;
	INT	recno = ( v->recno >= 0 ) ? v->recno : 0;
	INT	slot;
	ER	er;

	slot = slot_of(&v->target, recno);
	if ( slot >= 0 && st_tab[slot].doc != NULL && !st_tab[slot].redo ) {
		return st_tab[slot].doc;	/* read already */
	}
	xml = knl_obj_record(&v->target, recno, &size);
	if ( xml == NULL ) {
		return ( slot >= 0 ) ? st_tab[slot].doc : NULL;
	}
	er = tad_parse(xml, size, NULL, &doc);
	if ( er < E_OK || doc == NULL ) {
		DLOG(OB, (UB *)"om: record %d of %d bytes not parsed (%d): %.40s\n", recno, (INT)size, (INT)er, xml);
		Kfree(xml);
		return ( slot >= 0 ) ? st_tab[slot].doc : NULL;
	}
	if ( slot < 0 ) {
		/* nowhere to keep it, and the tree points into the bytes */
		tad_free(doc);
		Kfree(xml);
		return NULL;
	}
	if ( st_tab[slot].doc != NULL ) {
		/*
		 * Read again after another replaced the record: what was read
		 * before is kept one more round, for a drawing that took it
		 * before the record changed and has not finished with it
		 */
		if ( st_tab[slot].odoc != NULL ) tad_free(st_tab[slot].odoc);
		if ( st_tab[slot].oxml != NULL ) Kfree(st_tab[slot].oxml);
		st_tab[slot].odoc = st_tab[slot].doc;
		st_tab[slot].oxml = st_tab[slot].xml;
	}
	st_tab[slot].redo = FALSE;
	st_tab[slot].doc = doc;
	st_tab[slot].xml = xml;
	st_tab[slot].snap = size;	/* about how long it comes to written out */

	return doc;
}

LOCAL T_TAD *store_open( CONST T_VOBJ *v, void *arg )
{
	T_TAD *r;

	st_lock();
	r = store_open_u(v, arg);
	st_unlock();
	return r;
}

/*
 * Done with for now. What was read stays: the same link will be drawn
 * again on the next screen.
 */
LOCAL void store_shut( T_TAD *doc, void *arg )
{
	(void)doc;
	(void)arg;
}

/*
 * A picture the record names, read from beside the record and kept. A
 * name that could not be read or decoded is remembered as such, so that
 * a missing picture is looked for once and not on every screen.
 */
LOCAL TS_UUID	st_self;
LOCAL BOOL	st_has_self = FALSE;

EXPORT void om_store_self( CONST TS_UUID *id )
{
	st_has_self = (BOOL)( id != NULL );
	if ( id != NULL ) {
		st_self = *id;
	}
}

/* Picture i let go: its pixels freed, or kept until the last drawing holding them is done */
LOCAL void pic_release( INT i, BOOL drop )
{
	STPIC	*pc = &st_pic[i];

	if ( pc->pins > 0 ) {
		pc->stale = TRUE;		/* no name finds it any more */
		pc->name[0] = 0;
		return;
	}
	if ( pc->px != NULL ) {
		Kfree(pc->px);
	}
	st_pic_bytes -= pc->bytes;
	if ( drop ) {
		st_pic_evicted++;
	}
	knl_memset(pc, 0, sizeof(*pc));
}

/* Room for bytes more: pictures nothing holds let go, the longest unasked first */
LOCAL void pic_room( SZ more, INT keep )
{
	for ( ;; ) {
		INT	i, v = -1, n = 0;

		for ( i = 0; i < PIC_MAX; i++ ) {
			if ( st_pic[i].used ) n++;
		}
		if ( n < PIC_MAX && st_pic_bytes + more <= st_pic_budget ) {
			return;
		}
		for ( i = 0; i < PIC_MAX; i++ ) {
			STPIC	*pc = &st_pic[i];

			if ( !pc->used || pc->pins > 0 || pc->stale || i == keep ) continue;
			if ( v < 0 || (INT)( pc->stamp - st_pic[v].stamp ) < 0 ) v = i;
		}
		if ( v < 0 ) {
			return;			/* every one held: over the budget until they are done */
		}
		pic_release(v, TRUE);
	}
}

LOCAL ER store_picture_u( CONST UB *href, CONST UW **p_px, INT *p_w, INT *p_h )
{
	UB	*data;
	SZ	size = 0;
	INT	i, k, free = -1;
	STPIC	*pc;
	TS_UUID	id;
	CONST UB *name;
	UB	whole[PIC_NAME];

	if ( href == NULL || href[0] == 0 ) {
		return E_PAR;
	}
	(void)st_make();
	/* "{realId}_0_1.png": a resource of the object being drawn */
	if ( st_has_self && href[0] == '{' && href[1] == 'r' && href[2] == 'e' && href[3] == 'a'
	  && href[4] == 'l' && href[5] == 'I' && href[6] == 'd' && href[7] == '}' ) {
		if ( ts_uuid_to_str(&st_self, (char *)whole, sizeof(whole)) >= E_OK ) {
			for ( k = TS_UUID_STRLEN, i = 8; k < PIC_NAME - 1 && href[i] != 0; ) {
				whole[k++] = href[i++];
			}
			whole[k] = 0;
			href = whole;
		}
	}
	for ( i = 0; i < PIC_MAX; i++ ) {
		if ( !st_pic[i].used || st_pic[i].stale ) {
			continue;
		}
		for ( k = 0; k < PIC_NAME - 1 && href[k] != 0; k++ ) {
			if ( st_pic[i].name[k] != href[k] ) {
				break;
			}
		}
		if ( href[k] == 0 && st_pic[i].name[k] == 0 ) {
			st_pic[i].stamp = ++st_pic_clock;
			if ( st_pic[i].bad ) {
				return E_NOEXS;
			}
			st_pic[i].pins++;
			*p_px = st_pic[i].px;
			*p_w = st_pic[i].w;
			*p_h = st_pic[i].h;
			return E_OK;
		}
	}
	pic_room(0, -1);
	for ( i = 0; i < PIC_MAX && free < 0; i++ ) {
		if ( !st_pic[i].used ) free = i;
	}
	if ( free < 0 ) {
		return E_LIMIT;			/* every one held by a drawing */
	}
	pc = &st_pic[free];
	knl_memset(pc, 0, sizeof(*pc));
	pc->used = TRUE;
	pc->bad = TRUE;
	pc->stamp = ++st_pic_clock;
	for ( k = 0; k < PIC_NAME - 1 && href[k] != 0; k++ ) {
		pc->name[k] = href[k];
	}
	pc->name[k] = 0;

	/* "<uuid>_0_1.png": a resource of that object */
	if ( !knl_obj_href(href, &id, &name) ) {
		return E_NOEXS;
	}
	data = knl_obj_res(&id, name, &size);
	if ( data == NULL ) {
		return E_NOEXS;
	}
	if ( img_png_decode(data, size, &pc->px, &pc->w, &pc->h) >= E_OK ) {
		pc->bad = FALSE;
		pc->bytes = (SZ)pc->w * (SZ)pc->h * 4;
		st_pic_bytes += pc->bytes;
	}
	Kfree(data);
	if ( pc->bad ) {
		return E_OBJ;
	}
	pc->pins = 1;
	pic_room(0, free);		/* the others make room for it, if any can */
	*p_px = pc->px;
	*p_w = pc->w;
	*p_h = pc->h;

	return E_OK;
}

/*
 * A picture the record names, read from beside the record and kept. A
 * name that could not be read or decoded is remembered as such, so that
 * a missing picture is looked for once and not on every screen. The
 * pixels are the caller's to read until it says it is done with them
 * (store_picture_done, om_store_picture_done).
 */
LOCAL ER store_picture( CONST UB *href, CONST UW **p_px, INT *p_w, INT *p_h,
			void *arg )
{
	ER	er;

	st_lock();
	er = store_picture_u(href, p_px, p_w, p_h);
	st_unlock();
	return er;
}

/* The drawing done with the pixels of a picture store_picture gave it */
LOCAL void store_picture_done( CONST UW *px, void *arg )
{
	INT	i;

	if ( px == NULL ) {
		return;
	}
	st_lock();
	for ( i = 0; i < PIC_MAX; i++ ) {
		STPIC	*pc = &st_pic[i];

		if ( pc->used && pc->px == px && pc->pins > 0 ) {
			if ( --pc->pins == 0 && pc->stale ) {
				pic_release(i, FALSE);
			}
			break;
		}
	}
	st_unlock();
}

LOCAL INT store_label( CONST T_VOBJ *v, UB *buf, INT max, void *arg );
LOCAL ER store_icon( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h, void *arg );
LOCAL UINT store_state( CONST T_VOBJ *v, void *arg );

LOCAL void store_icon_done( CONST UW *px, void *arg );

LOCAL CONST T_TVSRC	om_files = { store_name, store_open, store_shut,
				     store_paper, store_picture, store_label,
				     store_icon, store_state, store_icon_done,
				     store_picture_done };

/*
 * The volume an object is on, remembered with the rest of it and looked
 * for again when the volumes attached have changed (0: on none).
 */
LOCAL ID store_vol( CONST TS_UUID *id )
{
	UW	ser = knl_obfile_serial() + 1;
	INT	slot = slot_of(id, -1);
	ID	vol;

	if ( slot >= 0 && st_tab[slot].volser == ser ) {
		return st_tab[slot].vol;
	}
	vol = knl_obfile_vol_of(id);
	if ( vol < 0 ) {
		vol = 0;
	}
	if ( slot >= 0 ) {
		st_tab[slot].vol = vol;
		st_tab[slot].volser = ser;
	}
	return vol;
}

/*
 * A link whose object cannot be found is a 虚身; one in a window whose
 * object is on another volume than its own is marked so.
 */
LOCAL UINT state_on_u( CONST T_VOBJ *v, CONST TS_UUID *host )
{
	UB	nm[8];
	UINT	st = 0;
	ID	vt;

	if ( store_name(v, nm, sizeof(nm), NULL) < 0 ) {
		return TV_ST_GONE;
	}
	if ( host != NULL && ( vt = store_vol(&v->target) ) > 0 ) {
		ID	vh = store_vol(host);

		if ( vh > 0 && vh != vt ) {
			st |= TV_ST_OTHER;
		}
	}
	return st;
}

/* Against the object whose window the task asking is drawing (tv_draw_host) */
LOCAL UINT store_state_u( CONST T_VOBJ *v, void *arg )
{
	TS_UUID	host;

	(void)arg;
	return state_on_u(v, tv_host_of(&host) ? &host : NULL);
}

LOCAL UINT store_state( CONST T_VOBJ *v, void *arg )
{
	UINT r;

	st_lock();
	r = store_state_u(v, arg);
	st_unlock();
	return r;
}

/* The same against an object named, for a process that draws the window itself (ob_ref_vob) */
EXPORT UINT om_store_state_on( CONST T_VOBJ *v, CONST TS_UUID *host )
{
	UINT r;

	if ( v == NULL ) {
		return TV_ST_GONE;
	}
	st_lock();
	r = state_on_u(v, host);
	st_unlock();
	return r;
}

/*
 * What is remembered of objects that cannot be found now let go of --
 * the disk they were on went -- and of those remembered as not found,
 * which may be found now that a disk came. For when the volumes
 * attached change; the windows of what went are closed first.
 */
EXPORT void om_store_recheck( void )
{
	T_OBREF	*r = (T_OBREF *)Kmalloc(sizeof(T_OBREF));
	INT	i;

	st_lock();
	for ( i = 0; i < st_max; i++ ) {
		BOOL	absent;

		if ( !st_tab[i].used ) {
			continue;
		}
		absent = (BOOL)( ( st_tab[i].named && !st_tab[i].has_name )
				 || ( r != NULL && ob_ref_obj(&st_tab[i].id, r) == E_NOEXS ) );
		st_tab[i].volser = 0;
		if ( absent ) {
			om_store_forget(&st_tab[i].id);
		}
	}
	st_unlock();
	if ( r != NULL ) Kfree(r);
}

/*
 * Whether om_store_recheck lets go of what is held of the object: it
 * can no longer be found, its disk taken out or the object thrown away.
 * Whoever keeps a record of the store's past that lets go of it first.
 */
EXPORT BOOL om_store_lost( CONST TS_UUID *id )
{
	T_OBREF	*r;
	BOOL	lost;

	if ( id == NULL || ( r = (T_OBREF *)Kmalloc(sizeof(T_OBREF)) ) == NULL ) {
		return FALSE;
	}
	lost = (BOOL)( ob_ref_obj(id, r) == E_NOEXS );
	Kfree(r);
	return lost;
}

/*
 * A record taken out of the store: the caller's from now on, freed with
 * tad_free, and the store keeps no document of it. For a window that
 * stays open showing an object whose disk went, which the store lets go
 * of at the next om_store_recheck. NULL when the store holds none.
 */
EXPORT T_TAD *om_store_take( CONST TS_UUID *id, INT recno )
{
	T_TAD	*doc = NULL;
	INT	slot;

	if ( id == NULL ) {
		return NULL;
	}
	st_lock();
	slot = slot_of(id, recno);
	if ( slot >= 0 && st_tab[slot].doc != NULL ) {
		doc = st_tab[slot].doc;
		st_tab[slot].doc = NULL;
		if ( st_tab[slot].xml != NULL ) {
			Kfree(st_tab[slot].xml);
			st_tab[slot].xml = NULL;
		}
	}
	st_unlock();
	return doc;
}

/* A picture beside the records: its pixels, the store's, not to be freed */
EXPORT ER om_store_picture( CONST UB *href, CONST UW **p_px, INT *p_w, INT *p_h )
{
	return store_picture(href, p_px, p_w, p_h, NULL);
}

/* Done with the pixels om_store_picture gave: they may be let go from now on */
EXPORT void om_store_picture_done( CONST UW *px )
{
	store_picture_done(px, NULL);
}

/* How many pictures, their bytes, the budget and how many were let go, for the tests */
EXPORT void om_store_picture_stat( INT *p_n, SZ *p_bytes, SZ *p_budget, UW *p_evicted )
{
	INT	i, n = 0;

	st_lock();
	(void)st_make();
	for ( i = 0; i < PIC_MAX; i++ ) {
		if ( st_pic[i].used ) n++;
	}
	if ( p_n != NULL ) *p_n = n;
	if ( p_bytes != NULL ) *p_bytes = st_pic_bytes;
	if ( p_budget != NULL ) *p_budget = st_pic_budget;
	if ( p_evicted != NULL ) *p_evicted = st_pic_evicted;
	st_unlock();
}

/* The picture budget held to bytes (0: as made), for the tests */
EXPORT void om_store_picture_cap( SZ bytes )
{
	LOCAL SZ	made = 0;

	st_lock();
	(void)st_make();
	if ( made == 0 ) made = st_pic_budget;
	st_pic_budget = ( bytes > 0 ) ? bytes : made;
	st_unlock();
}

/*
 * A picture written beside the records under a name, as a PNG, and what
 * is kept of it in memory made that picture, so that it is drawn as it
 * now is.
 */
EXPORT ER om_store_put_picture( CONST UB *href, CONST UW *px, INT w, INT h )
{
	UB	*png = NULL;
	SZ	len = 0;
	INT	i, k;
	TS_UUID	id;
	CONST UB *name;
	ER	er;

	if ( href == NULL || href[0] == 0 || px == NULL ) {
		return E_PAR;
	}
	if ( !knl_obj_href(href, &id, &name) ) {
		return E_PAR;			/* not a name an object gives */
	}
	er = img_png_encode(px, w, h, &png, &len);
	if ( er < E_OK ) {
		return er;
	}
	er = knl_obj_res_put(&id, name, png, len);
	Kfree(png);
	/*
	 * What was kept of it goes, and is read again as it now is. A
	 * drawing still holding the old pixels keeps them until it is done.
	 */
	st_lock();
	for ( i = 0; i < PIC_MAX; i++ ) {
		if ( !st_pic[i].used || st_pic[i].stale ) {
			continue;
		}
		for ( k = 0; k < PIC_NAME - 1 && href[k] != 0; k++ ) {
			if ( st_pic[i].name[k] != href[k] ) {
				break;
			}
		}
		if ( href[k] == 0 && st_pic[i].name[k] == 0 ) {
			pic_release(i, FALSE);
		}
	}
	st_unlock();

	return er;
}

/* ---------------------------------------------------------------- the window */

/*
 * The screen a kept place is from ("window": {"screen": "8 hex digits"},
 * T_WMPLACE): 0, the main screen, when it names none
 */
LOCAL UW win_screen( CONST UB *b, INT size )
{
	INT	at, end, k;
	char	s[9];

	at = knl_obj_json_win(b, size, "screen", NULL, &end);
	if ( at < 0 || b[at] != '"' ) {
		return 0;
	}
	for ( k = 0; k < 8 && at + 1 + k < end && b[at + 1 + k] != '"'; k++ ) {
		s[k] = (char)b[at + 1 + k];
	}
	s[k] = 0;
	return wm_place_screen_of(s);
}

/*
 * The screen of a kept place written: in place of the one named, or put
 * last among the window's members where there is none and the place is
 * not the main screen's (a place of the main screen is kept as before)
 */
LOCAL BOOL win_screen_put( UB **p_meta, SZ *p_size, UW screen )
{
	UB	*b = *p_meta, *nb;
	INT	at, end, e, w, we, k, n;
	char	txt[24];
	SZ	nsize;

	at = knl_obj_json_win(b, (INT)*p_size, "screen", NULL, &end);
	if ( at >= 0 && b[at] == '"' ) {
		for ( e = at + 1; e < end && b[e] != '"'; e++ ) ;
		if ( e < end ) e++;
		n = ( screen != 0 ) ? tm_sprintf((UB *)txt, (UB *)"\"%08x\"", (UINT)screen) : tm_sprintf((UB *)txt, (UB *)"\"\"");
	} else {
		if ( screen == 0 ) {
			return TRUE;
		}
		w = knl_obj_json_key(b, 0, (INT)*p_size, "window");
		if ( w < 0 || b[w] != '{' ) {
			return FALSE;
		}
		we = knl_obj_json_close(b, w, (INT)*p_size) - 1;	/* the window's closing brace */
		for ( k = we - 1; k > w && ( b[k] == ' ' || b[k] == '\n' || b[k] == '\r' || b[k] == '\t' ); k-- ) ;
		n = tm_sprintf((UB *)txt, (UB *)"%s\"screen\":\"%08x\"", ( k > w ) ? "," : "", (UINT)screen);
		at = we;
		e = we;
	}
	nsize = *p_size - (SZ)( e - at ) + (SZ)n;
	nb = (UB *)Kmalloc(nsize + 1);
	if ( nb == NULL ) {
		return FALSE;
	}
	knl_memcpy(nb, b, (SZ)at);
	knl_memcpy(nb + at, txt, (SZ)n);
	knl_memcpy(nb + at + n, b + e, *p_size - (SZ)e);
	nb[nsize] = 0;
	Kfree(b);
	*p_meta = nb;
	*p_size = nsize;
	return TRUE;
}

/*
 * Where a window showing the object stood, as a rectangle of the view now:
 * the kept place is from the corner of the screen it names, the main
 * screen's when it names none (wm_place_open)
 */
EXPORT ER om_store_window( CONST TS_UUID *id, T_DPRECT *r )
{
	UB		*meta;
	SZ		size = 0;
	INT		x = 0, y = 0, w = 0, h = 0, at, end;
	BOOL		ok;
	T_WMPLACE	p;

	if ( id == NULL || r == NULL ) {
		return E_PAR;
	}
	meta = knl_obj_meta(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	at = knl_obj_json_win(meta, (INT)size, "x", "pos", &end);
	ok = ( at >= 0 && knl_obj_json_int(meta, at, end, &x) );
	at = knl_obj_json_win(meta, (INT)size, "y", "pos", &end);
	ok = ok && at >= 0 && knl_obj_json_int(meta, at, end, &y);
	at = knl_obj_json_win(meta, (INT)size, "width", NULL, &end);
	ok = ok && at >= 0 && knl_obj_json_int(meta, at, end, &w);
	at = knl_obj_json_win(meta, (INT)size, "height", NULL, &end);
	ok = ok && at >= 0 && knl_obj_json_int(meta, at, end, &h);
	p.screen = win_screen(meta, (INT)size);
	Kfree(meta);
	if ( !ok || w <= 0 || h <= 0 ) {
		return E_NOEXS;
	}
	p.r.left = x;
	p.r.top = y;
	p.r.right = x + w;
	p.r.bottom = y + h;
	(void)wm_place_open(&p, r);

	return E_OK;
}

/*
 * The window object put into metadata that has none (an object made
 * without one): before the closing brace of the whole, as TADjs writes
 * it. FALSE when there is no room or the metadata is no object.
 */
LOCAL BOOL win_add( UB **p_meta, SZ *p_size, CONST T_DPRECT *r )
{
	UB	*b = *p_meta, *nb;
	char	txt[96];
	INT	end = (INT)*p_size, n, k, comma;

	while ( end > 0 && b[end - 1] != '}' ) end--;
	if ( end <= 0 ) {
		return FALSE;
	}
	end--;				/* the closing brace */
	for ( k = end - 1; k >= 0 && ( b[k] == ' ' || b[k] == '\n' || b[k] == '\r' || b[k] == '\t' ); k-- ) ;
	comma = ( k >= 0 && b[k] != '{' ) ? 1 : 0;
	(void)tm_sprintf((UB *)txt, (UB *)"%s\"window\":{\"pos\":{\"x\":%d,\"y\":%d},\"width\":%d,\"height\":%d}",
		       comma ? "," : "", (INT)r->left, (INT)r->top, (INT)( r->right - r->left ), (INT)( r->bottom - r->top ));
	for ( n = 0; txt[n] != 0; n++ ) ;
	nb = (UB *)Kmalloc(*p_size + (SZ)n + 1);
	if ( nb == NULL ) {
		return FALSE;
	}
	knl_memcpy(nb, b, (SZ)end);
	knl_memcpy(nb + end, txt, (SZ)n);
	knl_memcpy(nb + end + n, b + end, *p_size - (SZ)end);
	nb[*p_size + (SZ)n] = 0;
	Kfree(b);
	*p_meta = nb;
	*p_size += (SZ)n;
	return TRUE;
}

/* One number of the window object put in place of what was there */
LOCAL BOOL win_put( UB **p_meta, SZ *p_size, CONST char *key, CONST char *sub,
		    INT v )
{
	UB	*b = *p_meta, *nb;
	INT	at, end, e, n = 0, k;
	char	txt[16];
	SZ	nsize;
	UINT	u = ( v < 0 ) ? (UINT)-v : (UINT)v;

	at = knl_obj_json_win(b, (INT)*p_size, key, sub, &end);
	if ( at < 0 ) {
		return FALSE;
	}
	e = at;
	if ( e < end && b[e] == '-' ) {
		e++;
	}
	while ( e < end && ( ( b[e] >= '0' && b[e] <= '9' ) || b[e] == '.' ) ) {
		e++;
	}
	do {
		txt[n++] = (char)( '0' + u % 10 );
		u /= 10;
	} while ( u > 0 && n < 12 );
	if ( v < 0 ) {
		txt[n++] = '-';
	}
	nsize = *p_size - (SZ)( e - at ) + (SZ)n;
	nb = (UB *)Kmalloc(nsize + 1);
	if ( nb == NULL ) {
		return FALSE;
	}
	knl_memcpy(nb, b, (SZ)at);
	for ( k = 0; k < n; k++ ) {
		nb[at + k] = (UB)txt[n - 1 - k];
	}
	knl_memcpy(nb + at + n, b + e, *p_size - (SZ)e);
	nb[nsize] = 0;
	Kfree(b);
	*p_meta = nb;
	*p_size = nsize;

	return TRUE;
}

/*
 * Where a window showing the object stands, kept in its metadata so
 * that it opens there next time. Only the numbers change; every other
 * byte of the file is written back as it was read.
 */
LOCAL ER set_window_locked( CONST TS_UUID *id, CONST T_DPRECT *view )
{
	UB		*meta;
	SZ		size = 0;
	ER		er;
	T_WMPLACE	p;
	CONST T_DPRECT	*r = &p.r;

	if ( id == NULL || view == NULL ) {
		return E_PAR;
	}
	/* kept from the corner of the screen it stands on (wm_place_keep) */
	if ( wm_place_keep(view, &p) < E_OK ) {
		p.r = *view;
		p.screen = 0;
	}
	meta = knl_obj_meta(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	if ( !win_put(&meta, &size, "x", "pos", r->left) && !win_add(&meta, &size, r) ) {
		Kfree(meta);
		return E_NOMEM;
	}
	win_put(&meta, &size, "y", "pos", r->top);
	win_put(&meta, &size, "width", NULL, r->right - r->left);
	win_put(&meta, &size, "height", NULL, r->bottom - r->top);
	(void)win_screen_put(&meta, &size, p.screen);
	er = knl_obj_meta_put(id, meta, size);
	Kfree(meta);

	return er;
}

EXPORT ER om_store_set_window( CONST TS_UUID *id, CONST T_DPRECT *view )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_window_locked(id, view);
		knl_obj_unlock(id);
	}
	return er;
}

/*
 * Where the tool panel of a window showing the object was left, kept in
 * its metadata as TADjs keeps it ("window": {"panelpos": {"x", "y"}}, the
 * panel window's corner on the screen): E_NOEXS when it has none.
 */
EXPORT ER om_store_panelpos( CONST TS_UUID *id, INT *p_x, INT *p_y )
{
	UB	*meta;
	SZ	size = 0;
	INT	at, end;
	BOOL	ok;

	if ( id == NULL || p_x == NULL || p_y == NULL ) {
		return E_PAR;
	}
	meta = knl_obj_meta(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	at = knl_obj_json_win(meta, (INT)size, "x", "panelpos", &end);
	ok = ( at >= 0 && knl_obj_json_int(meta, at, end, p_x) );
	at = knl_obj_json_win(meta, (INT)size, "y", "panelpos", &end);
	ok = ok && at >= 0 && knl_obj_json_int(meta, at, end, p_y);
	Kfree(meta);

	return ok ? E_OK : E_NOEXS;
}

/* The tool panel's place kept: only the two numbers change, where the metadata has them */
LOCAL ER set_panelpos_locked( CONST TS_UUID *id, INT x, INT y )
{
	UB	*meta;
	SZ	size = 0;
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	meta = knl_obj_meta(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	if ( !win_put(&meta, &size, "x", "panelpos", x) || !win_put(&meta, &size, "y", "panelpos", y) ) {
		Kfree(meta);
		return E_NOEXS;
	}
	er = knl_obj_meta_put(id, meta, size);
	Kfree(meta);

	return er;
}

EXPORT ER om_store_set_panelpos( CONST TS_UUID *id, INT x, INT y )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_panelpos_locked(id, x, y);
		knl_obj_unlock(id);
	}
	return er;
}

/* ---------------------------------------------------------------- what a link's band says */

/* What the store remembers of an object's metadata, forgotten */
LOCAL void meta_forget_u( CONST TS_UUID *id )
{
	INT	slot = slot_of(id, -1);

	if ( slot >= 0 ) {
		name_drop(&st_tab[slot]);
		app_drop(&st_tab[slot]);
		st_tab[slot].named = FALSE;
		st_tab[slot].has_name = FALSE;
		st_tab[slot].has_paper = FALSE;
		st_tab[slot].described = FALSE;
		/* the icon lives beside the metadata and is looked for again with it */
		icon_drop(&st_tab[slot]);
		st_tab[slot].icon_tried = FALSE;
	}
}

LOCAL void meta_forget( CONST TS_UUID *id )
{
	st_lock();
	meta_forget_u(id);
	st_unlock();
}

/* A time written "YYYY-MM-DDTHH:MM:SS[.sss](Z|±HH:MM)", in system time */
LOCAL BOOL iso_time( CONST UB *s, INT n, TS_TIME *p_t )
{
	TS_TM	tm;
	INT	f[6], i, k = 0, v = 0, digits = 0, off = 0;

	for ( i = 0; i < n && k < 6; i++ ) {
		if ( s[i] >= '0' && s[i] <= '9' ) {
			v = v * 10 + ( s[i] - '0' );
			digits++;
			continue;
		}
		if ( digits == 0 ) return FALSE;
		f[k++] = v;
		v = 0;
		digits = 0;
		if ( k == 6 ) break;
	}
	if ( k < 6 && digits > 0 ) f[k++] = v;
	if ( k < 6 ) return FALSE;
	/* past the fraction, the zone */
	while ( i < n && ( s[i] == '.' || ( s[i] >= '0' && s[i] <= '9' ) ) ) i++;
	if ( i + 5 < n + 1 && ( s[i] == '+' || s[i] == '-' ) && i + 5 < n ) {
		INT	hh = ( s[i + 1] - '0' ) * 10 + ( s[i + 2] - '0' );
		INT	mm = ( s[i + 4] - '0' ) * 10 + ( s[i + 5] - '0' );

		off = ( hh * 60 + mm ) * 60;
		if ( s[i] == '-' ) off = -off;
	}
	knl_memset(&tm, 0, sizeof(tm));
	tm.tm_year = f[0] - 1900;
	tm.tm_mon = f[1] - 1;
	tm.tm_mday = f[2];
	tm.tm_hour = f[3];
	tm.tm_min = f[4];
	tm.tm_sec = f[5];
	if ( dt_mktime(&tm, p_t) < E_OK ) return FALSE;
	*p_t -= off;
	return TRUE;
}

/* The relationship, the program and the date of an object, looked for once */
LOCAL STENT *described( CONST TS_UUID *id )
{
	INT	slot = slot_of(id, -1), at, n;
	UB	*meta;
	SZ	size = 0;
	STENT	*e;

	if ( slot < 0 ) {
		return NULL;
	}
	e = &st_tab[slot];
	if ( e->described ) {
		return e;
	}
	app_drop(e);
	e->has_updated = FALSE;
	e->rel = knl_obj_relationship(id);
	meta = knl_obj_meta(id, &size);
	if ( meta != NULL ) {
		e->app = knl_obj_meta_app(meta, (INT)size);
		at = knl_obj_json_key(meta, 0, (INT)size, "updateDate");
		if ( at >= 0 && meta[at] == '"' ) {
			for ( n = at + 1; n < (INT)size && meta[n] != '"'; n++ ) ;
			e->has_updated = iso_time(meta + at + 1, n - at - 1, &e->updated);
		}
		Kfree(meta);
	}
	e->described = TRUE;
	return e;
}

/*
 * s put after the n bytes in buf. What does not fit is cut at a whole
 * letter, and then buf counts as full (n answered as max), so that
 * nothing after it is put behind a cut word.
 */
LOCAL INT put_s( UB *buf, INT n, INT max, CONST UB *s )
{
	SZ	len, k;

	if ( n >= max - 1 ) {
		return n;
	}
	for ( len = 0; s[len] != 0; len++ ) {
		;
	}
	k = knl_utf8_fit(s, len, (SZ)( max - 1 - n ));
	knl_memcpy(buf + n, s, k);
	buf[n + (INT)k] = 0;
	return ( k < len ) ? max : n + (INT)k;
}

LOCAL INT store_label_u( CONST T_VOBJ *v, UB *buf, INT max, void *arg )
{
	STENT	*e = described(&v->target);
	INT	n = 0;

	buf[0] = 0;
	if ( ( v->disp & TAD_D_NAME ) != 0 ) {
		/* the object's own name before what the link remembers of it */
		CONST UB	*nm;
		UB		*own;
		SZ		nl;

		nm = name_of_u(&v->target, &nl, &own);
		n = put_s(buf, n, max, ( nm != NULL ) ? nm : TAD_VS(v->vname));
		if ( own != NULL ) {
			Kfree(own);
		}
	}
	if ( ( v->disp & TAD_D_ROLE ) != 0 ) {
		/* the object's relationship and the link's, as long as they are */
		CONST UB	*orel = ( e != NULL && e->rel != NULL ) ? e->rel : (CONST UB *)"";
		CONST UB	*lrel = ( v->vrel != NULL ) ? v->vrel : (CONST UB *)"";
		INT		cap = (INT)knl_strlen((CONST char *)orel) + (INT)knl_strlen((CONST char *)lrel) + 2;
		UB		*rel = (UB *)Kmalloc((SZ)cap);
		INT		k = 0;

		if ( rel != NULL ) {
			rel[0] = 0;
			k = put_s(rel, k, cap, orel);
			if ( lrel[0] != 0 ) {
				if ( k > 0 ) k = put_s(rel, k, cap, (CONST UB *)" ");
				k = put_s(rel, k, cap, lrel);
			}
			if ( k > 0 ) {
				n = put_s(buf, n, max, (CONST UB *)" : ");
				n = put_s(buf, n, max, rel);
			}
			Kfree(rel);
		}
	}
	if ( ( v->disp & TAD_D_TYPE ) != 0 ) {
		UB		*own = NULL;
		CONST UB	*app;
		BOOL		locked = knl_obj_link_locked(v);

		if ( e != NULL && e->app != NULL && !locked ) {
			app = e->app;
		} else {
			app = own = knl_obj_link_app(v);
		}
		if ( app != NULL && app[0] != 0 ) {
			n = put_s(buf, n, max, (CONST UB *)" (");
			n = put_s(buf, n, max, app);
			n = put_s(buf, n, max, (CONST UB *)")");
		}
		if ( own != NULL ) {
			Kfree(own);
		}
	}
	if ( ( v->disp & TAD_D_UPDATE ) != 0 && e != NULL && e->has_updated ) {
		TS_TM	tm;
		char	d[24];

		if ( dt_localtime(&e->updated, &tm) >= E_OK
		  && dt_strftime(d, sizeof(d), " %Y/%m/%d %H:%M:%S", &tm) > 0 ) {
			n = put_s(buf, n, max, (CONST UB *)d);
		}
	}
	/* what was put, a cut label counted as it stands */
	for ( n = 0; buf[n] != 0; n++ ) {
		;
	}
	return n;
}

LOCAL INT store_label( CONST T_VOBJ *v, UB *buf, INT max, void *arg )
{
	INT r;

	st_lock();
	r = store_label_u(v, buf, max, arg);
	st_unlock();
	return r;
}

EXPORT INT om_store_label( CONST T_VOBJ *v, UB *buf, INT max )
{
	if ( v == NULL || buf == NULL || max < 1 ) {
		return -1;
	}
	return store_label(v, buf, max, NULL);
}

EXPORT ER om_store_icon( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h )
{
	if ( v == NULL || p_px == NULL || p_w == NULL || p_h == NULL ) {
		return E_PAR;
	}
	return store_icon(v, p_px, p_w, p_h, NULL);
}

/* Done with an icon om_store_icon gave: it may be let go from now on */
EXPORT void om_store_icon_done( CONST UW *px )
{
	store_icon_done(px, NULL);
}

/* The object's icon, beside its metadata, read and decoded once */
LOCAL ER store_icon_u( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h, void *arg )
{
	INT	slot = slot_of(&v->target, -1);
	STENT	*e;

	if ( slot < 0 ) {
		return E_LIMIT;
	}
	e = &st_tab[slot];
	if ( !e->icon_tried ) {
		UB	*file;
		SZ	size = 0;

		e->icon_tried = TRUE;
		file = knl_obj_icon(&v->target, &size);
		if ( file != NULL ) {
			UW	*px = NULL;
			INT	w = 0, h = 0;

			if ( img_decode(file, size, &px, &w, &h) >= E_OK && px != NULL ) {
				SZ	bytes = (SZ)w * (SZ)h * 4;

				/* room for it made first: the entry itself is the newest and stays */
				(void)st_room(bytes);
				e = &st_tab[slot];
				e->icon = px;
				e->icon_w = w;
				e->icon_h = h;
				e->icon_bytes = bytes;
				st_bytes += bytes;
			}
			Kfree(file);
		}
	}
	if ( e->icon == NULL ) {
		return E_NOEXS;
	}
	e->icon_pins++;
	*p_px = e->icon;
	*p_w = e->icon_w;
	*p_h = e->icon_h;
	return E_OK;
}

LOCAL ER store_icon( CONST T_VOBJ *v, CONST UW **p_px, INT *p_w, INT *p_h, void *arg )
{
	ER r;

	st_lock();
	r = store_icon_u(v, p_px, p_w, p_h, arg);
	st_unlock();
	return r;
}

/* The drawing done with an icon store_icon handed it */
LOCAL void store_icon_done( CONST UW *px, void *arg )
{
	INT	i;

	if ( px == NULL ) {
		return;
	}
	st_lock();
	for ( i = 0; i < st_max; i++ ) {
		if ( st_tab[i].used && st_tab[i].icon == px ) {
			if ( st_tab[i].icon_pins > 0 ) st_tab[i].icon_pins--;
			st_unlock();
			return;
		}
	}
	for ( i = 0; i < ST_ORPHANS; i++ ) {
		if ( st_orphan[i] == px ) {
			if ( --st_orphan_pins[i] <= 0 ) {
				Kfree((void *)st_orphan[i]);
				st_orphan[i] = NULL;
			}
			break;
		}
	}
	st_unlock();
}

/* ---------------------------------------------------------------- the calls */

EXPORT ER om_store_files( CONST char *dir )
{
	ER	er = E_OK;

	/* the volume, for the file manager to find the objects on */
	if ( dir != NULL ) {
		er = ob_att_vol(dir, 0);
	}
	tv_source(&om_files, NULL);
	st_home = tk_get_tid();

	return er;
}

/* The table held to n entries, as on a machine with little memory (0: as made), for the tests */
EXPORT void om_store_cap( INT n )
{
	st_lock();
	st_cap = ( n > 0 ) ? n : 0;
	st_unlock();
}

/* How full the table is and how often room was made in it, for the tests */
EXPORT void om_store_stat( INT *p_used, INT *p_docs, INT *p_max, UW *p_evicted,
			   SZ *p_bytes, SZ *p_budget )
{
	INT	i, u = 0, d = 0;

	st_lock();
	(void)st_make();
	for ( i = 0; i < st_max; i++ ) {
		if ( st_tab[i].used ) u++;
		if ( st_tab[i].used && st_tab[i].doc != NULL ) d++;
	}
	if ( p_evicted != NULL ) *p_evicted = st_evicted;
	if ( p_bytes != NULL ) *p_bytes = st_bytes;
	if ( p_budget != NULL ) *p_budget = st_budget;
	if ( p_max != NULL ) *p_max = st_max;
	st_unlock();
	if ( p_used != NULL ) *p_used = u;
	if ( p_docs != NULL ) *p_docs = d;
}

EXPORT void om_store_empty( void )
{
	INT	i;

	st_lock();
	for ( i = 0; i < st_max; i++ ) {
		if ( st_tab[i].used ) {
			st_release(i);
		}
	}
	st_unlock();
}

/*
 * One record read by its identity, for a program that wants to open an
 * object rather than to draw a link to it. What comes back belongs to
 * the store.
 */
EXPORT T_TAD *om_store_get( CONST TS_UUID *id, INT recno )
{
	T_VOBJ	v = { .recno = 0 };

	if ( id == NULL ) {
		return NULL;
	}
	knl_memset(&v, 0, sizeof(v));
	v.target = *id;
	v.recno  = recno;

	return store_open(&v, NULL);
}

/*
 * A record replaced by another than the store (a program writing the
 * object as a file): what is read of it is read again when it is next
 * asked for, and the date its link's band shows looked for again. Any
 * task may say so; nothing in use is freed here.
 */
EXPORT void om_store_outdated( CONST TS_UUID *id, INT recno )
{
	INT	i;

	if ( id == NULL || st_tab == NULL ) {
		return;
	}
	st_lock();
	for ( i = 0; i < st_max; i++ ) {
		if ( !st_tab[i].used || !ts_uuid_same(&st_tab[i].id, id) ) {
			continue;
		}
		if ( st_tab[i].recno == recno && st_tab[i].doc != NULL ) {
			st_tab[i].redo = TRUE;
		} else if ( st_tab[i].recno == -1 ) {
			st_tab[i].described = FALSE;
		}
	}
	st_unlock();
}

/*
 * What the store holds of an object in memory, let go: its records and
 * what was remembered of its metadata. For an object that is thrown
 * away, so that nothing of it is drawn from memory afterwards.
 */
EXPORT void om_store_forget( CONST TS_UUID *id )
{
	INT	i;

	if ( id == NULL ) {
		return;
	}
	st_lock();
	for ( i = 0; i < st_max; i++ ) {
		if ( st_tab[i].used && ts_uuid_same(&st_tab[i].id, id) ) {
			st_release(i);
		}
	}
	st_unlock();
}

/*
 * A record written back to its file.
 *
 * What is written is the record as it now stands -- everything in it
 * that this system did not understand is kept as it was read, because
 * the writer keeps what it was given -- so a record saved here opens in
 * the program that wrote it with nothing lost.
 */
LOCAL ER om_store_save_u( CONST TS_UUID *id, INT recno )
{
	INT	slot;
	ER	er;

	slot = slot_of(id, recno);
	if ( slot < 0 || st_tab[slot].doc == NULL ) {
		return E_NOEXS;			/* nothing of it was read */
	}
	er = knl_obj_doc_put(id, recno, st_tab[slot].doc);
	meta_forget(id);			/* its date of change has moved */
	return er;
}

/*
 * Under the object's lock taken before the table's (knl_obj_lock, ts/om.h),
 * which knl_obj_record_put takes again: the record's writing waits for a
 * change of the object under way instead of being refused (E_BUSY).
 * A rename holds the object's lock too, from the metadata to the record
 * and the document held here (rename_locked, store_renamed), so what is
 * saved never has the name from before it.
 */
EXPORT ER om_store_save( CONST TS_UUID *id, INT recno )
{
	ER r;

	if ( id == NULL ) {
		return E_PAR;
	}
	r = knl_obj_lock(id);
	if ( r < E_OK ) {
		return r;
	}
	st_lock();
	r = om_store_save_u(id, recno);
	st_unlock();
	knl_obj_unlock(id);
	return r;
}

/*
 * The record as it now stands, as text. The caller owns what comes
 * back. This is what a change is taken back to: the record is the one
 * true copy of the object, so taking back a change is putting back
 * the record as it was, and everything drawn from it is drawn again.
 */
LOCAL ER om_store_snapshot_u( CONST TS_UUID *id, INT recno, UB **p_xml,
			       SZ *p_size )
{
	INT	slot;
	SZ	size = 0;
	UB	*buf;
	ER	er;

	if ( id == NULL || p_xml == NULL || p_size == NULL ) {
		return E_PAR;
	}
	slot = slot_of(id, recno);
	if ( slot < 0 || st_tab[slot].doc == NULL ) {
		return E_NOEXS;
	}
	/*
	 * Written once into room for about as much as last time: a record
	 * being edited changes little between two snapshots. Only when it
	 * has grown past that room is it written again, into room enough.
	 */
	size = st_tab[slot].snap + st_tab[slot].snap / 16 + 4096;
	buf = (UB *)Kmalloc(size + 1);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	er = tad_write_mem(st_tab[slot].doc, buf, size + 1, &size);
	if ( er == E_NOMEM && size > 0 ) {
		Kfree(buf);
		buf = (UB *)Kmalloc(size + 1);
		if ( buf == NULL ) {
			return E_NOMEM;
		}
		er = tad_write_mem(st_tab[slot].doc, buf, size + 1, &size);
	}
	if ( er < E_OK || size == 0 ) {
		Kfree(buf);
		return ( er < E_OK ) ? er : E_OBJ;
	}
	st_tab[slot].snap = size;
	buf[size] = 0;
	*p_xml = buf;
	*p_size = size;

	return E_OK;
}

EXPORT ER om_store_snapshot( CONST TS_UUID *id, INT recno, UB **p_xml, SZ *p_size )
{
	ER	r;

	st_lock();
	r = om_store_snapshot_u(id, recno, p_xml, p_size);
	st_unlock();
	return r;
}

/*
 * The record replaced by the text given. What the store kept is
 * given back, and the new record is what everything reads from now
 * on. Answers the new record.
 */
LOCAL T_TAD *om_store_restore_u( CONST TS_UUID *id, INT recno,
				CONST UB *xml, SZ size )
{
	INT	slot;
	T_TAD	*doc = NULL;
	UB	*copy;

	if ( id == NULL || xml == NULL || size == 0 ) {
		return NULL;
	}
	slot = slot_of(id, recno);
	if ( slot < 0 ) {
		return NULL;
	}
	copy = (UB *)Kmalloc(size + 1);
	if ( copy == NULL ) {
		return NULL;
	}
	knl_memcpy(copy, xml, size);
	copy[size] = 0;
	if ( tad_parse(copy, size, NULL, &doc) < E_OK || doc == NULL ) {
		Kfree(copy);
		return NULL;
	}
	if ( st_tab[slot].doc != NULL ) {
		tad_free(st_tab[slot].doc);
	}
	if ( st_tab[slot].xml != NULL ) {
		Kfree(st_tab[slot].xml);
	}
	st_tab[slot].doc = doc;
	st_tab[slot].xml = copy;
	st_tab[slot].redo = FALSE;

	return doc;
}

EXPORT T_TAD *om_store_restore( CONST TS_UUID *id, INT recno, CONST UB *xml, SZ size )
{
	T_TAD	*r;

	st_lock();
	r = om_store_restore_u(id, recno, xml, size);
	st_unlock();
	return r;
}

/* What an object is written on, by identity */
EXPORT ER om_store_paper( CONST TS_UUID *id, UW *p_colour )
{
	T_VOBJ	v = { .recno = 0 };

	if ( id == NULL ) {
		return E_PAR;
	}
	knl_memset(&v, 0, sizeof(v));
	v.target = *id;
	v.recno  = 0;

	return store_paper(&v, p_colour, NULL);
}

/* And what it is called */
EXPORT INT om_store_name( CONST TS_UUID *id, UB *buf, INT max )
{
	CONST UB	*nm;
	UB		*own;
	SZ		n;
	INT		r = -1;

	if ( id == NULL || buf == NULL || max < 1 ) {
		return -1;
	}
	st_lock();
	nm = name_of_u(id, &n, &own);
	if ( nm != NULL ) {
		(void)put_fit(buf, (SZ)max, nm, n);
		r = (INT)n;
	} else {
		buf[0] = 0;
	}
	st_unlock();
	if ( own != NULL ) {
		Kfree(own);
	}
	return r;
}

/* The whole name, in memory of the caller's own */
EXPORT UB *om_store_name_dup( CONST TS_UUID *id, SZ *p_len )
{
	CONST UB	*nm;
	UB		*own, *out = NULL;
	SZ		n = 0;

	if ( p_len != NULL ) {
		*p_len = 0;
	}
	if ( id == NULL ) {
		return NULL;
	}
	st_lock();
	nm = name_of_u(id, &n, &own);
	if ( own != NULL ) {
		out = own;		/* already the caller's */
	} else if ( nm != NULL ) {
		out = (UB *)Kmalloc(n + 1);
		if ( out != NULL ) {
			knl_memcpy(out, nm, n);
			out[n] = 0;
		} else {
			DLOG(OB, (UB *)"om: no memory for a copy of an object's name\n");
		}
	}
	st_unlock();
	if ( out != NULL && p_len != NULL ) {
		*p_len = n;
	}
	return out;
}

/* ---------------------------------------------------------------- for the object layer */

/* How wide the object's name is with the system's face; the face is left as it was set */
LOCAL INT view_name_w( CONST TS_UUID *id, INT chsz )
{
	UB		*nm;
	T_FNSTATE	st;
	ID		fid;
	INT		w = -1;

	nm = om_store_name_dup(id, NULL);
	if ( nm == NULL ) {
		return -1;
	}
	fn_hold();
	fid = fn_system();
	if ( fid > 0 && fn_state_get(fid, &st) >= E_OK ) {
		if ( fn_set_size(fid, chsz) >= E_OK ) {
			w = fn_width(fid, nm);
		}
		(void)fn_state_set(fid, &st);
	}
	fn_release();
	Kfree(nm);
	return w;
}

/*
 * How wide the window of a box shows: the width kept in its metadata
 * (om_store_window), the main screen's when it keeps none (box NULL too)
 */
LOCAL INT view_box_w( CONST TS_UUID *box )
{
	T_DPRECT	r;
	INT		w = 0, h = 0;

	if ( box != NULL && om_store_window(box, &r) >= E_OK && r.right > r.left ) {
		return r.right - r.left;
	}
	wm_screen_main(&w, &h);
	return w;
}

LOCAL CONST T_OBVIEW store_view = {
	.name_w		= view_name_w,
	.box_w		= view_box_w,
	.name		= om_store_name_dup,
	.label		= om_store_label,
	.paper		= om_store_paper,
	.state		= om_store_state_on,
	.icon		= om_store_icon,
	.icon_done	= om_store_icon_done,
};

/*
 * An object renamed: the document of its record 0 held here is given the
 * name and saved, so that a later saving does not put the old name back.
 * One to be read again (redo) is not saved: the record on the disk is
 * newer than it is.
 */
LOCAL INT store_renamed( CONST TS_UUID *id, CONST UB *name )
{
	T_TADNODE	*root;
	INT		i, r = 0;
	ER		er;

	st_lock();
	for ( i = ( st_tab != NULL ) ? st_hash[st_hash_of(id, 0)] : -1; i >= 0; i = st_tab[i].hnext ) {
		if ( st_tab[i].recno == 0 && ts_uuid_same(&st_tab[i].id, id) ) {
			break;
		}
	}
	if ( i >= 0 && st_tab[i].doc != NULL && !st_tab[i].redo ) {
		root = tad_root(st_tab[i].doc);
		if ( root != NULL && tad_set_attr(st_tab[i].doc, root, "filename", name) >= E_OK ) {
			er = om_store_save(id, 0);
			r = ( er < E_OK ) ? (INT)er : 1;
		}
	}
	st_unlock();
	return r;
}

LOCAL CONST T_OBCHG store_chg = {
	.meta		= meta_forget,
	.renamed	= store_renamed,
	.gone		= om_store_forget,
	.record		= om_store_outdated,
};

EXPORT void knl_om_regist( void )
{
	knl_obview_regist(&store_view);
	knl_obchg_regist(&store_chg);
}
