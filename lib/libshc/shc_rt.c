/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shc_rt.c
 *	The R-tree of a content object's boxes (ts/shc.h, design 10.11.3)
 *
 *	A balanced tree of nodes of at most SHC_RT_MAX entries, each entry
 *	a box and either an element's ID (in a leaf) or the node below it,
 *	whose box covers every box under it. Finding what a rectangle
 *	meets goes down only where the boxes meet it, so it takes the order
 *	of log N nodes rather than N boxes.
 *
 *	The nodes are an array and name one another by index, with no
 *	pointer: the writer's copy is written to the record as it is, and
 *	a reader scans the record's bytes with shc_rt_scan.
 *
 *	Inserting chooses at each level the entry whose box grows least
 *	(the smaller box when two grow alike), and a node that overflows is
 *	split in two by the quadratic split: the two entries that would
 *	waste most room together start the two groups, and each of the
 *	others goes where it makes the box grow least, so that neither
 *	group is left with fewer than SHC_RT_MIN. Deleting takes the entry
 *	from its leaf; a node left with fewer than SHC_RT_MIN is taken out
 *	and its entries are put in again at their own level, so the tree
 *	stays balanced and its nodes full enough.
 */

#include <ts/tvport.h>
#include <ts/shc.h>

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

#define NONE		SHC_RT_NONE
#define STACK_MAX	64		/* levels: far more than 16^levels entries can reach */

/* ---------------------------------------------------------------- boxes */

LOCAL D area( CONST T_SHCRECT *r )
{
	return (D)( r->right - r->left ) * (D)( r->bottom - r->top );
}

LOCAL void add_box( T_SHCRECT *a, CONST T_SHCRECT *b )
{
	if ( b->left < a->left ) a->left = b->left;
	if ( b->top < a->top ) a->top = b->top;
	if ( b->right > a->right ) a->right = b->right;
	if ( b->bottom > a->bottom ) a->bottom = b->bottom;
}

LOCAL D grown( CONST T_SHCRECT *a, CONST T_SHCRECT *b )
{
	T_SHCRECT	u = *a;

	add_box(&u, b);
	return area(&u) - area(a);
}

LOCAL BOOL meets( CONST T_SHCRECT *a, CONST T_SHCRECT *b )
{
	return (BOOL)( a->left < b->right && b->left < a->right
		    && a->top < b->bottom && b->top < a->bottom );
}

/* b wholly within a */
LOCAL BOOL holds( CONST T_SHCRECT *a, CONST T_SHCRECT *b )
{
	return (BOOL)( a->left <= b->left && b->right <= a->right
		    && a->top <= b->top && b->bottom <= a->bottom );
}

LOCAL BOOL same_box( CONST T_SHCRECT *a, CONST T_SHCRECT *b )
{
	return (BOOL)( a->left == b->left && a->top == b->top
		    && a->right == b->right && a->bottom == b->bottom );
}

/* ---------------------------------------------------------------- nodes */

LOCAL void mark( T_SHCRT *t, UW i )
{
	UW	w = i >> 5;

	if ( w >= t->dcap ) {
		UW	ncap = ( t->dcap < 16 ) ? 16 : t->dcap;
		UW	*nd;

		while ( ncap <= w ) ncap *= 2;
		nd = (UW *)Krealloc(t->dirty, sizeof(UW) * ncap);
		if ( nd == NULL ) {
			return;			/* the node is written whole when the record is (shc_wr.c) */
		}
		knl_memset(nd + t->dcap, 0, (INT)( sizeof(UW) * ( ncap - t->dcap ) ));
		t->dirty = nd;
		t->dcap = ncap;
	}
	t->dirty[w] |= 1U << ( i & 31 );
}

LOCAL UW node_new( T_SHCRT *t, UH level )
{
	UW	i;

	if ( t->freehead != NONE ) {
		i = t->freehead;
		t->freehead = t->node[i].parent;
		t->nfree--;
	} else {
		if ( t->nnode == t->cap ) {
			UW		ncap = ( t->cap < 16 ) ? 16 : t->cap * 2;
			T_SHCRNODE	*nn = (T_SHCRNODE *)Krealloc(t->node, sizeof(T_SHCRNODE) * ncap);

			if ( nn == NULL ) {
				return NONE;
			}
			t->node = nn;
			t->cap = ncap;
		}
		i = t->nnode++;
	}
	knl_memset(&t->node[i], 0, sizeof(T_SHCRNODE));
	t->node[i].level = level;
	t->node[i].parent = NONE;
	mark(t, i);
	return i;
}

LOCAL void node_free( T_SHCRT *t, UW i )
{
	knl_memset(&t->node[i], 0, sizeof(T_SHCRNODE));
	t->node[i].parent = t->freehead;
	t->freehead = i;
	t->nfree++;
	mark(t, i);
}

LOCAL void node_box( CONST T_SHCRNODE *n, T_SHCRECT *r )
{
	INT	k;

	*r = n->e[0].box;
	for ( k = 1; k < n->n; k++ ) {
		add_box(r, &n->e[k].box);
	}
}

/* Where node i is among its parent's entries */
LOCAL INT slot_in_parent( CONST T_SHCRT *t, UW i )
{
	CONST T_SHCRNODE	*p = &t->node[t->node[i].parent];
	INT			k;

	for ( k = 0; k < p->n; k++ ) {
		if ( p->e[k].ref == i ) return k;
	}
	return -1;
}

/* An entry put in node i; above a leaf, the node it names is told its parent */
LOCAL void put( T_SHCRT *t, UW i, CONST T_SHCRENT *e )
{
	T_SHCRNODE	*n = &t->node[i];

	n->e[n->n++] = *e;
	if ( n->level > 0 ) {
		t->node[e->ref].parent = i;
		mark(t, e->ref);
	}
	mark(t, i);
}

/* ---------------------------------------------------------------- splitting */

/*
 * Node i holds SHC_RT_MAX entries and e is one more: the SHC_RT_MAX + 1
 * shared between i and a new node, whose index is answered (NONE: no
 * memory, and nothing is changed).
 */
LOCAL UW split( T_SHCRT *t, UW i, CONST T_SHCRENT *e )
{
	T_SHCRENT	all[SHC_RT_MAX + 1];
	BOOL		used[SHC_RT_MAX + 1];
	T_SHCRECT	ba, bb;
	INT		na, nb, k, j, s0 = 0, s1 = 1, left;
	D		worst = -1;
	UW		o;

	o = node_new(t, t->node[i].level);
	if ( o == NONE ) {
		return NONE;
	}
	knl_memcpy(all, t->node[i].e, (INT)sizeof(T_SHCRENT) * SHC_RT_MAX);
	all[SHC_RT_MAX] = *e;
	for ( k = 0; k <= SHC_RT_MAX; k++ ) used[k] = FALSE;

	/* the seeds: the pair whose box together wastes the most */
	for ( k = 0; k <= SHC_RT_MAX; k++ ) {
		for ( j = k + 1; j <= SHC_RT_MAX; j++ ) {
			T_SHCRECT	u = all[k].box;
			D		d;

			add_box(&u, &all[j].box);
			d = area(&u) - area(&all[k].box) - area(&all[j].box);
			if ( d > worst ) {
				worst = d;
				s0 = k;
				s1 = j;
			}
		}
	}
	t->node[i].n = 0;
	put(t, i, &all[s0]);
	put(t, o, &all[s1]);
	used[s0] = used[s1] = TRUE;
	ba = all[s0].box;
	bb = all[s1].box;
	na = nb = 1;
	left = SHC_RT_MAX + 1 - 2;

	while ( left > 0 ) {
		INT	pick = -1;
		D	best = -1, da = 0, db = 0;

		/* one group must take all that is left to reach the least */
		if ( na + left == SHC_RT_MIN || nb + left == SHC_RT_MIN ) {
			UW	to = ( na + left == SHC_RT_MIN ) ? i : o;

			for ( k = 0; k <= SHC_RT_MAX; k++ ) {
				if ( used[k] ) continue;
				put(t, to, &all[k]);
				used[k] = TRUE;
			}
			break;
		}
		/* the entry that cares most which group it goes to */
		for ( k = 0; k <= SHC_RT_MAX; k++ ) {
			D	a, b, d;

			if ( used[k] ) continue;
			a = grown(&ba, &all[k].box);
			b = grown(&bb, &all[k].box);
			d = ( a > b ) ? a - b : b - a;
			if ( d > best ) {
				best = d;
				pick = k;
				da = a;
				db = b;
			}
		}
		used[pick] = TRUE;
		left--;
		if ( da < db || ( da == db && ( area(&ba) < area(&bb)
				|| ( area(&ba) == area(&bb) && na <= nb ) ) ) ) {
			put(t, i, &all[pick]);
			add_box(&ba, &all[pick].box);
			na++;
		} else {
			put(t, o, &all[pick]);
			add_box(&bb, &all[pick].box);
			nb++;
		}
	}
	return o;
}

/* ---------------------------------------------------------------- inserting */

/* The node of level at which an entry of box goes, going down from the root */
LOCAL UW choose( CONST T_SHCRT *t, CONST T_SHCRECT *box, UH level )
{
	UW	i = t->root;

	while ( t->node[i].level > level ) {
		CONST T_SHCRNODE	*n = &t->node[i];
		INT			k, best = 0;
		D			bg = 0, ba = 0;

		for ( k = 0; k < n->n; k++ ) {
			D	g = grown(&n->e[k].box, box);
			D	a = area(&n->e[k].box);

			if ( k == 0 || g < bg || ( g == bg && a < ba ) ) {
				best = k;
				bg = g;
				ba = a;
			}
		}
		i = n->e[best].ref;
	}
	return i;
}

/*
 * The boxes above node i made to cover it again, and o, the node split
 * from i (NONE none), put in i's parent, splitting it in turn; a root
 * split makes a new root
 */
LOCAL ER adjust( T_SHCRT *t, UW i, UW o )
{
	for ( ;; ) {
		UW		p = t->node[i].parent;
		T_SHCRENT	e;
		INT		k;

		if ( p == NONE ) {
			UW	r;

			if ( o == NONE ) {
				return E_OK;
			}
			r = node_new(t, (UH)( t->node[i].level + 1 ));
			if ( r == NONE ) {
				return E_NOMEM;
			}
			e.ref = i;
			node_box(&t->node[i], &e.box);
			put(t, r, &e);
			e.ref = o;
			node_box(&t->node[o], &e.box);
			put(t, r, &e);
			t->root = r;
			t->height++;
			return E_OK;
		}
		k = slot_in_parent(t, i);
		if ( k < 0 ) {
			return E_SYS;
		}
		node_box(&t->node[i], &t->node[p].e[k].box);
		mark(t, p);
		if ( o != NONE ) {
			e.ref = o;
			node_box(&t->node[o], &e.box);
			if ( t->node[p].n < SHC_RT_MAX ) {
				put(t, p, &e);
				o = NONE;
			} else {
				o = split(t, p, &e);
				if ( o == NONE ) {
					return E_NOMEM;
				}
			}
		}
		i = p;
	}
}

/* An entry of level (0: an element) put in the tree, which has a root of at least that level */
LOCAL ER insert_at( T_SHCRT *t, CONST T_SHCRENT *e, UH level )
{
	UW	i = choose(t, &e->box, level), o = NONE;

	if ( t->node[i].n < SHC_RT_MAX ) {
		put(t, i, e);
	} else {
		o = split(t, i, e);
		if ( o == NONE ) {
			return E_NOMEM;
		}
	}
	return adjust(t, i, o);
}

EXPORT void shc_rt_init( T_SHCRT *t )
{
	knl_memset(t, 0, sizeof(*t));
	t->root = NONE;
	t->freehead = NONE;
}

EXPORT void shc_rt_free( T_SHCRT *t )
{
	FREE(t->node);
	FREE(t->dirty);
	shc_rt_init(t);
}

EXPORT ER shc_rt_insert( T_SHCRT *t, CONST T_SHCRECT *box, UW ref )
{
	T_SHCRENT	e;
	ER		er;

	if ( t == NULL || box == NULL ) {
		return E_PAR;
	}
	if ( t->root == NONE ) {
		t->root = node_new(t, 0);
		if ( t->root == NONE ) {
			return E_NOMEM;
		}
		t->height = 1;
	}
	e.box = *box;
	e.ref = ref;
	er = insert_at(t, &e, 0);
	if ( er >= E_OK ) {
		t->count++;
	}
	return er;
}

/* ---------------------------------------------------------------- deleting */

/* The leaf that holds ref at box, under node i; NONE none, *p_k its entry */
LOCAL UW find_leaf( CONST T_SHCRT *t, UW i, CONST T_SHCRECT *box, UW ref, INT *p_k )
{
	CONST T_SHCRNODE	*n = &t->node[i];
	INT			k;

	if ( n->level == 0 ) {
		for ( k = 0; k < n->n; k++ ) {
			if ( n->e[k].ref == ref && same_box(&n->e[k].box, box) ) {
				*p_k = k;
				return i;
			}
		}
		return NONE;
	}
	for ( k = 0; k < n->n; k++ ) {
		if ( holds(&n->e[k].box, box) ) {
			UW	l = find_leaf(t, n->e[k].ref, box, ref, p_k);

			if ( l != NONE ) return l;
		}
	}
	return NONE;
}

/* The leaf entries kept from the nodes taken out, to be put in again */
typedef struct {
	T_SHCRENT	*e;
	INT		n, cap;
} ORPHANS;

LOCAL BOOL keep( ORPHANS *o, CONST T_SHCRENT *e )
{
	if ( o->n == o->cap ) {
		INT		ncap = ( o->cap < 32 ) ? 32 : o->cap * 2;
		T_SHCRENT	*ne = (T_SHCRENT *)Krealloc(o->e, sizeof(T_SHCRENT) * (SZ)ncap);

		if ( ne == NULL ) return FALSE;
		o->e = ne;
		o->cap = ncap;
	}
	o->e[o->n++] = *e;
	return TRUE;
}

/*
 * Node i and every node under it freed, the elements of its leaves
 * kept. Above the leaves the subtree is not put back whole: it is rare
 * that a node above them runs short, and putting in elements alone
 * keeps every leaf at the same depth whatever the tree's height is now.
 */
LOCAL BOOL take_out( T_SHCRT *t, UW i, ORPHANS *o )
{
	T_SHCRNODE	*n = &t->node[i];
	INT		k;
	BOOL		ok = TRUE;

	for ( k = 0; k < n->n; k++ ) {
		if ( n->level == 0 ) {
			ok = keep(o, &n->e[k]) && ok;
		} else {
			ok = take_out(t, n->e[k].ref, o) && ok;
		}
	}
	node_free(t, i);
	return ok;
}

EXPORT ER shc_rt_delete( T_SHCRT *t, CONST T_SHCRECT *box, UW ref )
{
	ORPHANS	orph;
	INT	k;
	UW	i, l;
	ER	er = E_OK;
	BOOL	lost = FALSE;

	if ( t == NULL || box == NULL ) {
		return E_PAR;
	}
	if ( t->root == NONE ) {
		return E_NOEXS;
	}
	l = find_leaf(t, t->root, box, ref, &k);
	if ( l == NONE ) {
		return E_NOEXS;
	}
	t->node[l].e[k] = t->node[l].e[--t->node[l].n];
	mark(t, l);
	t->count--;
	orph.e = NULL;
	orph.n = orph.cap = 0;

	/* going up: an underfull node taken out, its elements kept */
	for ( i = l; t->node[i].parent != NONE; ) {
		UW	p = t->node[i].parent;
		INT	s = slot_in_parent(t, i);

		if ( s < 0 ) {
			FREE(orph.e);
			return E_SYS;
		}
		if ( t->node[i].n < SHC_RT_MIN ) {
			t->node[p].e[s] = t->node[p].e[--t->node[p].n];
			mark(t, p);
			if ( !take_out(t, i, &orph) ) lost = TRUE;
		} else {
			node_box(&t->node[i], &t->node[p].e[s].box);
			mark(t, p);
		}
		i = p;
	}

	/* the root: gone when nothing is under it, giving way to a single child */
	if ( t->node[t->root].n == 0 ) {
		node_free(t, t->root);
		t->root = NONE;
		t->height = 0;
	}
	while ( t->root != NONE && t->node[t->root].level > 0 && t->node[t->root].n == 1 ) {
		UW	r = t->root;

		t->root = t->node[r].e[0].ref;
		t->node[t->root].parent = NONE;
		mark(t, t->root);
		node_free(t, r);
		t->height--;
	}

	/* the elements kept put in again */
	for ( k = 0; k < orph.n && er >= E_OK; k++ ) {
		if ( t->root == NONE ) {
			t->root = node_new(t, 0);
			if ( t->root == NONE ) {
				er = E_NOMEM;
				break;
			}
			t->height = 1;
		}
		er = insert_at(t, &orph.e[k], 0);
	}
	if ( er < E_OK || lost ) {
		/* what could not be put back is no longer counted: the caller builds the tree again */
		t->count -= (UW)( orph.n - k );
		if ( er >= E_OK ) er = E_NOMEM;
	}
	FREE(orph.e);

	if ( t->root == NONE ) {
		/* nothing left: no node is kept */
		t->nnode = 0;
		t->freehead = NONE;
		t->nfree = 0;
		t->height = 0;
	}
	return er;
}

EXPORT void shc_rt_clean( T_SHCRT *t )
{
	if ( t->dirty != NULL ) {
		knl_memset(t->dirty, 0, (INT)( sizeof(UW) * t->dcap ));
	}
}

/* ---------------------------------------------------------------- scanning */

EXPORT INT shc_rt_scan( CONST T_SHCRNODE *node, UW nnode, UW root, CONST T_SHCRECT *r,
			UINT how, FN_SHCRT fn, void *arg )
{
	UW	stack[STACK_MAX * SHC_RT_MAX];
	INT	sp = 0, found = 0, k, guard = 0;
	BOOL	go = TRUE;

	if ( node == NULL || r == NULL || root == NONE || root >= nnode ) {
		return 0;
	}
	stack[sp++] = root;
	while ( sp > 0 && go ) {
		CONST T_SHCRNODE	*n;
		UW			i = stack[--sp];

		if ( i >= nnode || ++guard > (INT)nnode ) {
			break;			/* not a tree: a record read half written */
		}
		n = &node[i];
		if ( n->n > SHC_RT_MAX ) {
			break;
		}
		for ( k = 0; k < n->n && go; k++ ) {
			CONST T_SHCRECT	*b = &n->e[k].box;

			if ( n->level > 0 ) {
				BOOL	down = ( how & SHC_A_CONTAINS ) ? holds(b, r) : meets(b, r);

				if ( down && sp < (INT)( sizeof(stack) / sizeof(stack[0]) ) ) {
					stack[sp++] = n->e[k].ref;
				}
				continue;
			}
			if ( ( how & SHC_A_INSIDE ) ? holds(r, b)
			   : ( how & SHC_A_CONTAINS ) ? holds(b, r) : meets(b, r) ) {
				found++;
				if ( fn != NULL && !fn(arg, n->e[k].ref, b) ) go = FALSE;
			}
		}
	}
	return found;
}

/* ---------------------------------------------------------------- checking */

LOCAL ER check_node( CONST T_SHCRT *t, UW i, UW parent, UW level, UW *p_count )
{
	CONST T_SHCRNODE	*n;
	INT			k;

	if ( i >= t->nnode ) return E_SYS;
	n = &t->node[i];
	if ( n->level != level || n->parent != parent || n->n > SHC_RT_MAX ) return E_SYS;
	if ( n->n == 0 ) return E_SYS;
	if ( parent != NONE && n->n < SHC_RT_MIN ) return E_SYS;
	if ( level == 0 ) {
		*p_count += n->n;
		return E_OK;
	}
	for ( k = 0; k < n->n; k++ ) {
		T_SHCRECT	cb;
		UW		c = n->e[k].ref;

		if ( c >= t->nnode ) return E_SYS;
		if ( t->node[c].n == 0 ) return E_SYS;
		node_box(&t->node[c], &cb);
		if ( !same_box(&cb, &n->e[k].box) ) return E_SYS;
		if ( check_node(t, c, i, level - 1, p_count) < E_OK ) return E_SYS;
	}
	return E_OK;
}

EXPORT ER shc_rt_check( CONST T_SHCRT *t )
{
	UW	count = 0;

	if ( t->root == NONE ) {
		return ( t->count == 0 && t->height == 0 ) ? E_OK : E_SYS;
	}
	if ( t->height != (UW)t->node[t->root].level + 1 ) return E_SYS;
	if ( check_node(t, t->root, NONE, t->node[t->root].level, &count) < E_OK ) return E_SYS;
	return ( count == t->count ) ? E_OK : E_SYS;
}
