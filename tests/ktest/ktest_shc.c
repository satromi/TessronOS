/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_shc.c
 *	Content objects: what a program edits, kept where other processes
 *	read it (lib/libshc, lib/libtv/tv_shc.c, design 10.11.3)
 *
 *	- rt: the R-tree of 50000 boxes against looking at every box --
 *	  inserting, the boxes a region meets and holds, under a point,
 *	  deleting half and then the rest -- and the tree checked whole
 *	  between; how long each takes, and a region found by looking at
 *	  every box, for comparison.
 *	- wr: a content object written and read in the same task: elements
 *	  added, changed, moved, selected and taken away, one serial for
 *	  each operation and nothing for one that changed nothing; each
 *	  addressing; an element's xmlTAD and the whole document; what
 *	  changed after a serial; SHC_R_TEXT made compact; a stale ID.
 *	- tv: a figure's tree kept in a content object by tv_shc_sync: the
 *	  bytes in order are what tad_write_mem writes, after a change of
 *	  an element, one added, one taken away, two put in another order,
 *	  and after the document is freed and read again (it may be at the
 *	  same address, its nodes too: written anew whole all the same).
 *	- win: the window says its content object (OB_WR_CONTENT); another
 *	  process (SHCPROG) allowed to look at other programs' windows reads
 *	  it by the window, watches it and is told of each operation with
 *	  the serial it made, and finds what the test put there by a point,
 *	  a region, the selection and an ID; one that is not allowed is
 *	  refused the record and the object.
 *
 *	The suites of the editors (ktest_shcfig.c, ktest_shcdoc.c) are run
 *	at the end.
 */

#include "kernel.h"
#include "ktest.h"
#include "ktest_shc.h"
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/tad.h>
#include <ts/tvshc.h>
#include <tm/tmonitor.h>

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

#ifdef _X64_
#define SH_ARCH		"x86_64"
#else
#define SH_ARCH		"aarch64"
#endif

#define RT_N		50000
#define RT_SPAN		20000

LOCAL UW	rnd_state = 12345;

LOCAL UW rnd( void )
{
	rnd_state = rnd_state * 1103515245U + 12345U;
	return rnd_state >> 8;
}

LOCAL UD now_us( void )
{
	SYSTIM_U	t = 0;
	UW		ofs = 0;

	(void)tk_get_otm_u(&t, &ofs);
	return (UD)t;
}

LOCAL BOOL same_mem( CONST void *a, CONST void *b, SZ n )
{
	CONST UB	*p = (CONST UB *)a, *q = (CONST UB *)b;

	while ( n-- > 0 ) {
		if ( *p++ != *q++ ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL name_is( CONST T_TADNODE *nd, CONST char *name )
{
	CONST UB	*a = nd->name;

	if ( a == NULL ) return FALSE;
	while ( *a != 0 && *a == (UB)*name ) {
		a++;
		name++;
	}
	return (BOOL)( *a == 0 && *name == 0 );
}

LOCAL BOOL uuid_zero( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < (INT)sizeof(*u); i++ ) {
		if ( ((CONST UB *)u)[i] != 0 ) return FALSE;
	}
	return TRUE;
}

LOCAL INT num( CONST UB *s )
{
	INT	v = 0, neg = 0;

	if ( *s == '-' ) {
		neg = 1;
		s++;
	}
	while ( *s >= '0' && *s <= '9' ) v = v * 10 + ( *s++ - '0' );
	return neg ? -v : v;
}

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* ---------------------------------------------------------------- the R-tree */

LOCAL T_SHCRECT	*rt_box;
LOCAL UB	*rt_live;

LOCAL BOOL count_one( void *arg, UW ref, CONST T_SHCRECT *box )
{
	(void)ref;
	(void)box;
	(*(INT *)arg)++;
	return TRUE;
}

LOCAL BOOL b_meets( CONST T_SHCRECT *a, CONST T_SHCRECT *b )
{
	return (BOOL)( a->left < b->right && b->left < a->right && a->top < b->bottom && b->top < a->bottom );
}

LOCAL BOOL b_holds( CONST T_SHCRECT *a, CONST T_SHCRECT *b )
{
	return (BOOL)( a->left <= b->left && b->right <= a->right && a->top <= b->top && b->bottom <= a->bottom );
}

/* Every box looked at: how many match */
LOCAL INT linear( CONST T_SHCRECT *r, UINT how )
{
	INT	i, n = 0;

	for ( i = 0; i < RT_N; i++ ) {
		if ( !rt_live[i] ) continue;
		if ( ( how & SHC_A_INSIDE ) ? b_holds(r, &rt_box[i])
		   : ( how & SHC_A_CONTAINS ) ? b_holds(&rt_box[i], r) : b_meets(r, &rt_box[i]) ) n++;
	}
	return n;
}

LOCAL INT queries_wrong( CONST T_SHCRT *t, INT nq, INT side, UINT how )
{
	INT	q, bad = 0;

	for ( q = 0; q < nq; q++ ) {
		T_SHCRECT	r;
		INT		c = 0;

		r.left = (INT)( rnd() % RT_SPAN );
		r.top = (INT)( rnd() % RT_SPAN );
		r.right = r.left + side;
		r.bottom = r.top + side;
		(void)shc_rt_scan(t->node, t->nnode, t->root, &r, how, count_one, &c);
		if ( c != linear(&r, how) ) bad++;
	}
	return bad;
}

LOCAL void test_rt( void )
{
	T_SHCRT	t;
	UD	t0, us_ins, us_pt, us_rg, us_lin, us_del;
	INT	i, found = 0, lin = 0;
	UW	height, nodes;

	rt_box = (T_SHCRECT *)Kmalloc(sizeof(T_SHCRECT) * RT_N);
	rt_live = (UB *)Kcalloc(RT_N, 1);
	KT_ASSERT(rt_box != NULL && rt_live != NULL);
	if ( rt_box == NULL || rt_live == NULL ) {
		FREE(rt_box);
		FREE(rt_live);
		return;
	}
	for ( i = 0; i < RT_N; i++ ) {
		INT	x = (INT)( rnd() % RT_SPAN ), y = (INT)( rnd() % RT_SPAN );

		rt_box[i].left = x;
		rt_box[i].top = y;
		rt_box[i].right = x + 1 + (INT)( rnd() % 200 );
		rt_box[i].bottom = y + 1 + (INT)( rnd() % 200 );
	}
	shc_rt_init(&t);
	KT_ASSERT_ER(shc_rt_check(&t), E_OK);

	t0 = now_us();
	for ( i = 0; i < RT_N; i++ ) {
		if ( shc_rt_insert(&t, &rt_box[i], (UW)i + 1) < E_OK ) break;
		rt_live[i] = 1;
	}
	us_ins = now_us() - t0;
	KT_ASSERT_EQ(i, RT_N);
	KT_ASSERT_EQ(t.count, RT_N);
	height = t.height;
	nodes = t.nnode;
	KT_ASSERT_ER(shc_rt_check(&t), E_OK);

	KT_ASSERT_EQ(queries_wrong(&t, 100, 500, SHC_A_OVERLAP), 0);
	KT_ASSERT_EQ(queries_wrong(&t, 100, 800, SHC_A_INSIDE), 0);
	KT_ASSERT_EQ(queries_wrong(&t, 100, 1, SHC_A_CONTAINS), 0);

	t0 = now_us();
	for ( i = 0; i < 10000; i++ ) {
		T_SHCRECT	r;

		r.left = (INT)( rnd() % RT_SPAN );
		r.top = (INT)( rnd() % RT_SPAN );
		r.right = r.left + 1;
		r.bottom = r.top + 1;
		(void)shc_rt_scan(t.node, t.nnode, t.root, &r, SHC_A_CONTAINS, count_one, &found);
	}
	us_pt = now_us() - t0;
	t0 = now_us();
	for ( i = 0; i < 1000; i++ ) {
		T_SHCRECT	r;

		r.left = (INT)( rnd() % RT_SPAN );
		r.top = (INT)( rnd() % RT_SPAN );
		r.right = r.left + 500;
		r.bottom = r.top + 500;
		(void)shc_rt_scan(t.node, t.nnode, t.root, &r, SHC_A_OVERLAP, count_one, &found);
	}
	us_rg = now_us() - t0;
	t0 = now_us();
	for ( i = 0; i < 100; i++ ) {
		T_SHCRECT	r;

		r.left = (INT)( rnd() % RT_SPAN );
		r.top = (INT)( rnd() % RT_SPAN );
		r.right = r.left + 500;
		r.bottom = r.top + 500;
		lin += linear(&r, SHC_A_OVERLAP);
	}
	us_lin = now_us() - t0;
	(void)found;

	t0 = now_us();
	for ( i = 0; i < RT_N; i += 2 ) {
		if ( shc_rt_delete(&t, &rt_box[i], (UW)i + 1) < E_OK ) break;
		rt_live[i] = 0;
	}
	us_del = now_us() - t0;
	KT_ASSERT(i >= RT_N);
	KT_ASSERT_EQ(t.count, RT_N / 2);
	KT_ASSERT_ER(shc_rt_check(&t), E_OK);
	KT_ASSERT_EQ(queries_wrong(&t, 100, 500, SHC_A_OVERLAP), 0);
	KT_ASSERT_EQ(queries_wrong(&t, 100, 800, SHC_A_INSIDE), 0);
	KT_ASSERT_ER(shc_rt_delete(&t, &rt_box[0], 1), E_NOEXS);	/* gone already */

	for ( i = 1; i < RT_N; i += 2 ) {
		if ( shc_rt_delete(&t, &rt_box[i], (UW)i + 1) < E_OK ) break;
		rt_live[i] = 0;
		if ( i % 4999 == 0 && shc_rt_check(&t) < E_OK ) break;
	}
	KT_ASSERT(i >= RT_N);
	KT_ASSERT_EQ(t.count, 0);
	KT_ASSERT_EQ(t.root, SHC_RT_NONE);
	KT_ASSERT_ER(shc_rt_check(&t), E_OK);

	tm_printf((UB *)"  R-tree %d boxes: insert %d us, height %d, %d nodes; "
		  "point %d.%02d us, region 500x500 %d us (every box looked at: %d us, %d found); delete half %d us\n",
		  RT_N, (INT)us_ins, (INT)height, (INT)nodes, (INT)( us_pt / 10000 ), (INT)( ( us_pt % 10000 ) / 100 ),
		  (INT)( us_rg / 1000 ), (INT)( us_lin / 100 ), lin, (INT)us_del);
	shc_rt_free(&t);
	FREE(rt_box);
	FREE(rt_live);
	rt_box = NULL;
	rt_live = NULL;
}

/* ---------------------------------------------------------------- writing and reading */

LOCAL T_SHCRECT box_of( INT l, INT t, INT r, INT b )
{
	T_SHCRECT	x;

	x.left = l;
	x.top = t;
	x.right = r;
	x.bottom = b;
	return x;
}

LOCAL BOOL same_bytes( CONST UB *a, SZ na, CONST char *b )
{
	SZ	i;

	if ( na != (SZ)s_len(b) ) return FALSE;
	for ( i = 0; i < na; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL void test_wr( void )
{
	T_SHCW		*w = NULL;
	T_SHCRD		*rd = NULL;
	T_SHCKEY	k;
	T_SHCRECT	b;
	UW		g0, g1, a, c, d, ids[8];
	UB		buf[256];
	UB		*doc = NULL;
	SZ		len = 0;
	INT		i;

	KT_ASSERT_ER(shc_make(SHC_C_FIG, NULL, 0, &w), E_OK);
	if ( w == NULL ) return;
	KT_ASSERT_ER(shc_open_obj(shc_uuid(w), &rd), E_OK);
	if ( rd == NULL ) {
		shc_drop(w);
		return;
	}
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT_EQ(shc_head(rd)->serial, 0);
	KT_ASSERT_EQ(shc_head(rd)->kind, SHC_C_FIG);

	shc_begin(w);
	g0 = shc_add(w, SHC_END_AT, SHC_K_GLUE, NULL, (CONST UB *)"<tad><figure>", 13);
	b = box_of(10, 10, 50, 50);
	a = shc_add(w, SHC_END_AT, SHC_K_SHAPE, &b, (CONST UB *)"<rect a/>", 9);
	b = box_of(40, 40, 100, 100);
	c = shc_add(w, SHC_END_AT, SHC_K_SHAPE, &b, (CONST UB *)"<rect c/>", 9);
	g1 = shc_add(w, SHC_END_AT, SHC_K_GLUE, NULL, (CONST UB *)"</figure></tad>", 15);
	b = box_of(200, 200, 210, 210);
	d = shc_add(w, g1, SHC_K_LINK, &b, (CONST UB *)"<link d/>", 9);
	KT_ASSERT(g0 != 0 && a != 0 && c != 0 && g1 != 0 && d != 0);
	KT_ASSERT_ER(shc_sel(w, c, TRUE), E_OK);
	KT_ASSERT_ER(shc_end(w, 0), E_OK);

	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT_EQ(shc_head(rd)->serial, 1);
	KT_ASSERT_EQ(shc_head(rd)->nelem, 5);
	KT_ASSERT_EQ(shc_head(rd)->nsel, 1);
	KT_ASSERT(( shc_head(rd)->what & SHC_W_CONTENT ) != 0);

	/* a point under two boxes, front to back and back to front */
	k.pt.x = 45;
	k.pt.y = 45;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT | SHC_A_FRONT, &k, ids, 8), 2);
	KT_ASSERT_EQ(ids[0], c);
	KT_ASSERT_EQ(ids[1], a);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT | SHC_A_BACK, &k, ids, 8), 2);
	KT_ASSERT_EQ(ids[0], a);
	k.pt.x = 5;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT, &k, ids, 8), 0);
	/* a region: what meets it, what is wholly in it */
	k.rect = box_of(0, 0, 60, 60);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_REGION | SHC_A_OVERLAP, &k, ids, 8), 2);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_REGION | SHC_A_INSIDE, &k, ids, 8), 1);
	KT_ASSERT_EQ(ids[0], a);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, 8), 1);
	KT_ASSERT_EQ(ids[0], c);
	k.id = d;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_ID, &k, ids, 8), 1);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, 8), 3);
	KT_ASSERT(ids[0] == a && ids[1] == c && ids[2] == d);
	KT_ASSERT(shc_elem(rd, d) != NULL && shc_elem(rd, d)->kind == SHC_K_LINK);

	KT_ASSERT_ER(shc_text(rd, c, buf, sizeof(buf), &len), E_OK);
	KT_ASSERT(same_bytes(buf, len, "<rect c/>"));
	KT_ASSERT_ER(shc_text(rd, 0, buf, sizeof(buf), &len), E_OK);
	KT_ASSERT(same_bytes(buf, len, "<tad><figure><rect a/><rect c/><link d/></figure></tad>"));
	KT_ASSERT_ER(shc_compose(w, &doc, &len), E_OK);
	KT_ASSERT(doc != NULL && same_bytes(doc, len, "<tad><figure><rect a/><rect c/><link d/></figure></tad>"));
	FREE(doc);

	/* the view: a point of the work area at 200%, scrolled */
	{
		T_SHCVIEW	v;

		knl_memset(&v, 0, sizeof(v));
		v.sx = 20;
		v.sy = 20;
		v.num = 2;
		v.den = 1;
		shc_set_view(w, &v);
		KT_ASSERT_ER(shc_end(w, 0), E_OK);
		KT_ASSERT_ER(shc_snap(rd), E_OK);
		KT_ASSERT_EQ(shc_head(rd)->serial, 2);
		KT_ASSERT_EQ(shc_head(rd)->what, SHC_W_VIEW);
		k.pt.x = 380;			/* (380 + 20) / 2 = 200 */
		k.pt.y = 380;
		KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT | SHC_A_VIEW, &k, ids, 8), 1);
		KT_ASSERT_EQ(ids[0], d);
	}

	/* changed, moved to the back, the one before taken away */
	shc_begin(w);
	KT_ASSERT_ER(shc_set_text(w, c, (CONST UB *)"<rect cc/>", 10), E_OK);
	b = box_of(300, 300, 320, 320);
	KT_ASSERT_ER(shc_set_box(w, c, &b), E_OK);
	KT_ASSERT_ER(shc_move(w, c, a), E_OK);
	KT_ASSERT_ER(shc_del(w, d), E_OK);
	KT_ASSERT_ER(shc_end(w, 1234), E_OK);
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT_EQ(shc_head(rd)->serial, 3);
	KT_ASSERT_EQ(shc_head(rd)->by, 1234);
	KT_ASSERT_EQ(shc_head(rd)->nsel, 1);
	KT_ASSERT_EQ(shc_head(rd)->changed.right, 320);
	KT_ASSERT(shc_elem(rd, d) == NULL);
	KT_ASSERT_EQ(shc_changed(rd, 2, ids, 8), 1);
	KT_ASSERT_EQ(ids[0], c);
	KT_ASSERT_ER(shc_text(rd, 0, buf, sizeof(buf), &len), E_OK);
	KT_ASSERT(same_bytes(buf, len, "<tad><figure><rect cc/><rect a/></figure></tad>"));
	k.pt.x = 45;
	k.pt.y = 45;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT, &k, ids, 8), 1);
	KT_ASSERT_EQ(ids[0], a);

	/* an operation that changed nothing: no serial, no notice */
	shc_begin(w);
	KT_ASSERT_ER(shc_set_text(w, a, (CONST UB *)"<rect a/>", 9), E_OK);
	KT_ASSERT_ER(shc_end(w, 0), E_OK);
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT_EQ(shc_head(rd)->serial, 3);

	/* a slot used again gives another ID: the old one names nothing */
	shc_begin(w);
	b = box_of(1, 1, 2, 2);
	{
		UW	e = shc_add(w, g1, SHC_K_SHAPE, &b, (CONST UB *)"<x/>", 4);

		KT_ASSERT(e != 0 && e != d && SHC_ID_SLOT(e) == SHC_ID_SLOT(d));
	}
	KT_ASSERT_ER(shc_end(w, 0), E_OK);
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT(shc_elem(rd, d) == NULL);

	/* rewritten many times: SHC_R_TEXT made compact, the document the same */
	for ( i = 0; i < 400; i++ ) {
		UB	t[40];
		INT	n;

		for ( n = 0; n < 30; n++ ) t[n] = (UB)( 'a' + ( ( i + n ) % 26 ) );
		shc_begin(w);
		KT_ASSERT_ER(shc_set_text(w, a, t, 30), E_OK);
		if ( shc_end(w, 0) < E_OK ) break;
	}
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT(shc_head(rd)->textlen < 8 * 1024);
	KT_ASSERT_ER(shc_text(rd, 0, buf, sizeof(buf), &len), E_OK);
	KT_ASSERT_ER(shc_compose(w, &doc, &len), E_OK);
	{
		SZ	l2 = 0;

		KT_ASSERT_ER(shc_text(rd, 0, buf, sizeof(buf), &l2), E_OK);
		KT_ASSERT_EQ(l2, len);
		KT_ASSERT(doc != NULL && l2 == len && same_mem(doc, buf, len));
	}
	FREE(doc);

	/* cleared: nothing found, the document empty */
	shc_clear(w);
	KT_ASSERT_ER(shc_end(w, 0), E_OK);
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT(( shc_head(rd)->what & SHC_W_ALL ) != 0);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_EVERY, NULL, ids, 8), 0);
	KT_ASSERT_ER(shc_text(rd, 0, buf, sizeof(buf), &len), E_OK);
	KT_ASSERT_EQ(len, 0);

	/* let go by the writer: the reader is told it is the end, and still reads the last */
	shc_begin(w);
	b = box_of(5, 5, 6, 6);
	(void)shc_add(w, SHC_END_AT, SHC_K_SHAPE, &b, (CONST UB *)"<z/>", 4);
	(void)shc_end(w, 0);
	shc_drop(w);
	KT_ASSERT_ER(shc_snap(rd), E_NOEXS);
	KT_ASSERT(shc_head(rd) != NULL && ( shc_head(rd)->what & SHC_W_END ) != 0);
	KT_ASSERT_ER(shc_text(rd, 0, buf, sizeof(buf), &len), E_OK);
	KT_ASSERT(same_bytes(buf, len, "<z/>"));
	KT_ASSERT_ER(shc_snap(rd), E_NOEXS);
	shc_close(rd);
}

/*
 * The order kept as cells are put again and again before the glue at
 * the end, as a sheet puts each row's: the slots numbered anew each time
 * stay few, and the numbers still rise in the order
 */
#define ORD_N	3000

LOCAL void test_ord( void )
{
	T_SHCW	*w = NULL;
	UW	*was, g, id, prev;
	INT	i, moved, total = 0, most = 0;
	BOOL	rising = TRUE;

	was = (UW *)Kcalloc(ORD_N + 8, sizeof(UW));
	KT_ASSERT_ER(shc_make(SHC_C_CALC, NULL, 0, &w), E_OK);
	if ( w == NULL || was == NULL ) {
		if ( w != NULL ) shc_drop(w);
		FREE(was);
		return;
	}
	shc_begin(w);
	(void)shc_add(w, SHC_END_AT, SHC_K_GLUE, NULL, (CONST UB *)"<tad><document>", 15);
	g = shc_add(w, SHC_END_AT, SHC_K_GLUE, NULL, (CONST UB *)"</document></tad>", 17);
	(void)shc_end(w, 0);
	for ( i = 0; i < ORD_N; i++ ) {
		shc_begin(w);
		id = shc_add(w, g, SHC_K_CELL, NULL, (CONST UB *)"<p/>", 4);
		(void)shc_end(w, 0);
		if ( id == 0 ) break;
		/* how many ords moved: every element looked at, in order */
		moved = 0;
		for ( id = shc_first(w); id != 0; id = shc_next(w, id) ) {
			UW	o = shc_welem(w, id)->ord;
			UW	sl = SHC_ID_SLOT(id);

			if ( sl < ORD_N + 8 && was[sl] != 0 && was[sl] != o ) moved++;
			if ( sl < ORD_N + 8 ) was[sl] = o;
		}
		total += moved;
		if ( moved > most ) most = moved;
	}
	KT_ASSERT_EQ(i, ORD_N);
	for ( prev = 0, id = shc_first(w); id != 0; id = shc_next(w, id) ) {
		if ( shc_welem(w, id)->ord <= prev && prev != 0 ) rising = FALSE;
		prev = shc_welem(w, id)->ord;
	}
	KT_ASSERT(rising);
	KT_ASSERT(total <= ORD_N * 4);		/* a few on the average */
	KT_ASSERT(most <= 64);
	tm_printf((UB *)"  %d put before the end: %d numbers moved in all, %d at most at once\n", ORD_N, total, most);
	shc_drop(w);
	FREE(was);
}

/* ---------------------------------------------------------------- a tree kept */

LOCAL CONST char tv_fig[] =
	"<?xml version=\"1.0\"?>\n<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n"
	"<figView top=\"0\" left=\"0\" right=\"400\" bottom=\"300\"/>\n"
	"<rect left=\"10\" top=\"10\" right=\"50\" bottom=\"50\"/>\n"
	"<rect left=\"60\" top=\"10\" right=\"90\" bottom=\"40\"/>\n"
	"<group><rect left=\"100\" top=\"100\" right=\"120\" bottom=\"130\"/></group>\n"
	"</figure></tad>\n";

LOCAL BOOL tv_box( void *arg, CONST T_TADNODE *nd, UINT *p_kind, T_SHCRECT *box )
{
	CONST UB	*l, *t, *r, *b;

	(*(INT *)arg)++;
	*p_kind = SHC_K_SHAPE;
	if ( nd->kind == TAD_ND_ELEM && name_is(nd, "figView") ) {
		*p_kind = SHC_K_SETTING;	/* not drawn: no box */
		return FALSE;
	}
	l = tad_attr(nd, "left");
	t = tad_attr(nd, "top");
	r = tad_attr(nd, "right");
	b = tad_attr(nd, "bottom");
	if ( l == NULL || t == NULL || r == NULL || b == NULL ) {
		*p_kind = ( nd->kind == TAD_ND_ELEM && name_is(nd, "group") ) ? SHC_K_GROUP : SHC_K_SETTING;
		return FALSE;
	}
	box->left = num(l);
	box->top = num(t);
	box->right = num(r);
	box->bottom = num(b);
	return TRUE;
}

/* The content object's document is what tad_write_mem writes of doc */
LOCAL BOOL tv_same( T_SHCW *w, CONST T_TAD *doc )
{
	UB	*a = NULL, *b;
	SZ	na = 0, nb = 0;
	BOOL	same;

	if ( shc_compose(w, &a, &na) < E_OK ) return FALSE;
	(void)tad_write_mem(doc, NULL, 0, &nb);
	b = (UB *)Kmalloc((SZ)nb + 1);
	same = (BOOL)( b != NULL && tad_write_mem(doc, b, nb + 1, &nb) >= E_OK && na == nb
		       && same_mem(a, b, na) );
	FREE(a);
	FREE(b);
	return same;
}

LOCAL ER tv_sync( T_TVSHC *s, T_SHCW *w, CONST T_TAD *doc, INT *asked )
{
	ER	er;

	shc_begin(w);
	er = tv_shc_sync(s, doc, 0, tv_box, asked);
	(void)shc_end(w, 0);
	return er;
}

LOCAL void test_tv( void )
{
	T_SHCW		*w = NULL;
	T_TVSHC		*s = NULL;
	T_TAD		*doc = NULL, *again = NULL;
	T_TADNODE	*body, *c, *r1, *r2;
	T_SHCRD		*rd = NULL;
	T_SHCKEY	k;
	UW		ids[8], id1, id2;
	INT		asked = 0, n;
	CONST void	*was;

	KT_ASSERT_ER(tad_parse((CONST UB *)tv_fig, (SZ)sizeof(tv_fig) - 1, NULL, &doc), E_OK);
	KT_ASSERT_ER(shc_make(SHC_C_FIG, NULL, 0, &w), E_OK);
	KT_ASSERT_ER(tv_shc_new(w, &s), E_OK);
	if ( doc == NULL || w == NULL || s == NULL ) goto out;
	KT_ASSERT_ER(shc_open_obj(shc_uuid(w), &rd), E_OK);

	KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
	KT_ASSERT(tv_same(w, doc));
	KT_ASSERT_EQ(asked, 4);			/* figView, two rects, the group */
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	k.pt.x = 70;
	k.pt.y = 20;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT, &k, ids, 8), 1);
	body = tad_body(doc);
	r1 = r2 = NULL;
	for ( c = body->first, n = 0; c != NULL; c = c->next ) {
		if ( c->kind != TAD_ND_ELEM || !name_is(c, "rect") ) continue;
		if ( n++ == 0 ) r1 = c; else r2 = c;
	}
	KT_ASSERT(r1 != NULL && r2 != NULL);
	if ( r1 == NULL || r2 == NULL ) goto out;
	id1 = tv_shc_id(s, r1);
	id2 = tv_shc_id(s, r2);
	KT_ASSERT_EQ(ids[0], id2);
	KT_ASSERT(tv_shc_node(s, id1) == r1);

	/* nothing changed: no child asked again, no serial */
	asked = 0;
	{
		UW	ser = shc_head(rd)->serial;

		KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
		KT_ASSERT_EQ(asked, 0);
		KT_ASSERT_ER(shc_snap(rd), E_OK);
		KT_ASSERT_EQ(shc_head(rd)->serial, ser);
	}

	/* one changed: only it written again, its box moved in the R-tree */
	KT_ASSERT_ER(tad_set_attr(doc, r2, "left", (CONST UB *)"500"), E_OK);
	KT_ASSERT_ER(tad_set_attr(doc, r2, "right", (CONST UB *)"520"), E_OK);
	asked = 0;
	KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
	KT_ASSERT_EQ(asked, 1);
	KT_ASSERT(tv_same(w, doc));
	KT_ASSERT_ER(shc_snap(rd), E_OK);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT, &k, ids, 8), 0);
	k.pt.x = 510;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_POINT, &k, ids, 8), 1);
	KT_ASSERT_EQ(ids[0], id2);
	KT_ASSERT_EQ(shc_changed(rd, shc_head(rd)->serial - 1, ids, 8), 1);

	/*
	 * One moved, one taken away, one added: only that one is changed
	 * (written again, moved), the others stay as they were
	 */
	{
		UW	before;

		KT_ASSERT_ER(shc_snap(rd), E_OK);
		before = shc_head(rd)->serial;
		tad_node_move(r2, body, r1);
		KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
		KT_ASSERT(tv_same(w, doc));
		KT_ASSERT_EQ(tv_shc_id(s, r2), id2);
		KT_ASSERT_ER(shc_snap(rd), E_OK);
		KT_ASSERT_EQ(shc_changed(rd, before, ids, 8), 1);
		KT_ASSERT_EQ(ids[0], id2);

		/* the first element (figView) taken away: the ones after it untouched */
		before = shc_head(rd)->serial;
		for ( c = body->first; c != NULL && !( c->kind == TAD_ND_ELEM && name_is(c, "figView") ); c = c->next ) ;
		KT_ASSERT(c != NULL);
		if ( c != NULL ) {
			UW	fv = tv_shc_id(s, c);

			tad_node_remove(c);
			KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
			KT_ASSERT(tv_same(w, doc));
			KT_ASSERT_ER(shc_snap(rd), E_OK);
			KT_ASSERT(shc_elem(rd, fv) == NULL);
			KT_ASSERT_EQ(shc_changed(rd, before, ids, 8), 0);
		}

		before = shc_head(rd)->serial;
		tad_node_remove(r1);
		KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
		KT_ASSERT(tv_same(w, doc));
		KT_ASSERT_ER(shc_snap(rd), E_OK);
		KT_ASSERT(shc_elem(rd, id1) == NULL);
		KT_ASSERT_EQ(shc_changed(rd, before, ids, 8), 0);

		before = shc_head(rd)->serial;
		c = tad_elem_new(doc, "rect", body, r2, TRUE);
		KT_ASSERT(c != NULL);
		if ( c != NULL ) {
			(void)tad_set_attr(doc, c, "left", (CONST UB *)"1");
			(void)tad_set_attr(doc, c, "top", (CONST UB *)"1");
			(void)tad_set_attr(doc, c, "right", (CONST UB *)"3");
			(void)tad_set_attr(doc, c, "bottom", (CONST UB *)"3");
			KT_ASSERT_ER(tv_sync(s, w, doc, &asked), E_OK);
			KT_ASSERT(tv_same(w, doc));
			KT_ASSERT(tv_shc_id(s, c) != 0);
			KT_ASSERT_ER(shc_snap(rd), E_OK);
			KT_ASSERT_EQ(shc_changed(rd, before, ids, 8), 1);
			KT_ASSERT_EQ(ids[0], tv_shc_id(s, c));
		}
	}

	/*
	 * Freed and read again from other text: a document that may stand
	 * where the one before stood, its nodes at the same addresses with
	 * the same generations. It is another document, written anew whole.
	 */
	was = doc;
	tad_free(doc);
	doc = NULL;
	{
		static CONST char other[] =
			"<?xml version=\"1.0\"?>\n<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n"
			"<figView top=\"0\" left=\"0\" right=\"400\" bottom=\"300\"/>\n"
			"<rect left=\"11\" top=\"10\" right=\"50\" bottom=\"50\"/>\n"
			"<rect left=\"61\" top=\"10\" right=\"90\" bottom=\"40\"/>\n"
			"<group><rect left=\"101\" top=\"100\" right=\"120\" bottom=\"130\"/></group>\n"
			"</figure></tad>\n";

		KT_ASSERT_ER(tad_parse((CONST UB *)other, (SZ)sizeof(other) - 1, NULL, &again), E_OK);
	}
	if ( again != NULL ) {
		tm_printf((UB *)"  read again %s the same address\n", ( (CONST void *)again == was ) ? "at" : "not at");
		KT_ASSERT_ER(tv_sync(s, w, again, &asked), E_OK);
		KT_ASSERT(tv_same(w, again));
		KT_ASSERT_ER(shc_snap(rd), E_OK);
		KT_ASSERT(( shc_head(rd)->what & SHC_W_ALL ) != 0);
	}

out:
	if ( rd != NULL ) shc_close(rd);
	tv_shc_free(s);
	if ( w != NULL ) shc_drop(w);
	if ( doc != NULL ) tad_free(doc);
	if ( again != NULL ) tad_free(again);
}

/* ---------------------------------------------------------------- another process */

EXPORT ER kt_shc_prog( CONST char *said, TS_UUID *prog )
{
	UB		meta[400];
	T_OBCRE		c;
	T_OBPRT		*prt;
	UB		*buf;
	SZ		asz;
	INT		fd, n, total = 0, recno, m = 0;
	ID		key;
	ER		er = E_OK;
	CONST char	*parts[] = { "{\"name\":\"ktshc\",\"refCount\":0,\"tessronos\":{\"program\":{", said,
				     "},\"exec\":{\"record\":0,\"arch\":\"", SH_ARCH, "\"}}}", NULL };

	for ( n = 0; parts[n] != NULL; n++ ) {
		INT	l = s_len(parts[n]);

		if ( m + l >= (INT)sizeof(meta) ) return E_LIMIT;
		knl_memcpy(meta + m, parts[n], l);
		m += l;
	}
	fd = fs_open(KT_SHCPROG, O_RDONLY);
	if ( fd < 0 ) return E_NOEXS;
	prt = knl_ob_prt_new(0, 0);
	if ( prt != NULL ) {
		prt->owner = ob_user_system;
		prt->group = ob_group_admin;
		prt->mode = 0755;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = meta;
	c.jsonsz = m;
	c.prt = prt;
	er = ob_cre_obj(&c, prog);
	if ( prt != NULL ) FREE(prt);
	if ( er < E_OK ) {
		fs_close(fd);
		return er;
	}
	key = ob_opn_obj(prog, OB_OP_R | OB_OP_W);
	buf = (UB *)Kmalloc(4096);
	if ( key <= 0 || buf == NULL || ob_apd_rec(key, OB_RT_PROG, 0, &recno) < E_OK ) {
		er = E_OBJ;
	}
	while ( er >= E_OK && ( n = fs_read(fd, buf, 4096) ) > 0 ) {
		er = ob_wri_rec(key, recno, total, buf, n, &asz);
		total += n;
	}
	fs_close(fd);
	if ( buf != NULL ) FREE(buf);
	if ( key > 0 ) (void)ob_cls_obj(key);
	if ( er < E_OK ) (void)ob_del_obj(prog);
	return er;
}

EXPORT void kt_shc_prog_del( CONST TS_UUID *prog )
{
	(void)ob_del_obj(prog);
}

EXPORT INT kt_shc_ask( CONST TS_UUID *prog, CONST TS_UUID *win, CONST T_SHPREQ *rq,
		       T_SHPOUT *out, void (*between)( void *arg ), void *arg, TMO tmo )
{
	T_OBCRE		c;
	T_OBPRT		*prt;
	T_SHPARG	a;
	T_PSTS		psts;
	TS_UUID		pu;
	SZ		asz = 0;
	ID		io, pid;
	INT		rn, t, ret;
	ER		er;

	knl_memset(out, 0, sizeof(*out));
	prt = knl_ob_prt_new(0, 0);
	if ( prt != NULL ) {
		prt->owner = ob_user_system;
		prt->group = ob_group_admin;
		prt->mode = 0666;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.prt = prt;
	er = ob_cre_obj(&c, &a.io);
	if ( prt != NULL ) FREE(prt);
	if ( er < E_OK ) return (INT)er;
	io = ob_opn_obj(&a.io, OB_OP_ALL);
	if ( io <= 0 || ob_apd_rec(io, OB_RT_SYSDATA, 0, &rn) < E_OK || ob_apd_rec(io, OB_RT_SYSDATA, 0, &rn) < E_OK
	  || ob_wri_rec(io, 0, 0, rq, sizeof(*rq), NULL) < E_OK ) {
		if ( io > 0 ) (void)ob_cls_obj(io);
		(void)ob_del_obj(&a.io);
		return (INT)E_OBJ;
	}
	a.win = *win;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = *prog;
	c.arg = &a;
	c.argsz = sizeof(a);
	er = ob_cre_obj(&c, &pu);
	pid = ( er < E_OK ) ? (ID)er : knl_prc_of_uuid(&pu);
	ret = -1000;
	for ( t = 0; pid > 0 && t < tmo / 10; t++ ) {
		UW	ready = 0;

		asz = 0;
		if ( ob_rea_rec(io, 1, 0, &ready, sizeof(ready), &asz) >= E_OK && asz == sizeof(ready) && ready ) {
			ret = 0;
			break;
		}
		tk_dly_tsk(10);
	}
	if ( ret == 0 && between != NULL ) {
		between(arg);
	}
	if ( pid > 0 ) {
		psts.exitcd = -1;
		if ( ts_wai_prc(pid, &psts, tmo) < E_OK ) {
			(void)ts_ter_prc(pid, TS_ABORT_TERM);
			(void)ts_wai_prc(pid, &psts, 5000);
			ret = -2000;
		} else if ( ret == 0 ) {
			ret = psts.exitcd;
		}
	} else {
		ret = (INT)pid;
	}
	asz = 0;
	(void)ob_rea_rec(io, 1, 0, out, sizeof(*out), &asz);
	(void)ob_cls_obj(io);
	(void)ob_del_obj(&a.io);
	return ret;
}

/* The window of a program the test stands for, its content object said in it */
LOCAL TS_UUID	wn_win;
LOCAL ID	wn_kw;
LOCAL T_SHCW	*wn_w;
LOCAL UW	wn_a, wn_b, wn_c;

LOCAL void wn_change( void *arg )
{
	T_SHCRECT	b;

	(void)arg;
	shc_begin(wn_w);
	(void)shc_sel(wn_w, wn_a, TRUE);
	(void)shc_end(wn_w, 0);
	shc_begin(wn_w);
	b.left = 400;
	b.top = 400;
	b.right = 420;
	b.bottom = 420;
	(void)shc_set_box(wn_w, wn_b, &b);
	(void)shc_set_text(wn_w, wn_b, (CONST UB *)"<rect b2/>", 10);
	(void)shc_end(wn_w, 0);
}

LOCAL void test_win( void )
{
	static T_SHPREQ	rq;
	static T_SHPOUT	out;
	T_OBCRE		c;
	T_OBPRT		*prt;
	T_OBWCONT	wc;
	T_SHCRECT	b;
	T_FSTAT		st;
	TS_UUID		prog;
	SZ		asz = 0;
	INT		r;
	UW		ser;
	ER		er;

	if ( fs_stat(KT_SHCPROG, &st) < EX_OK ) KT_SKIP("no " KT_SHCPROG);
	prt = knl_ob_prt_new(0, 0);
	if ( prt != NULL ) {
		prt->owner = ob_user_system;
		prt->group = ob_group_admin;
		prt->mode = 0666;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktshc";
	c.json = (CONST UB *)"{\"rect\":[40,40,440,340],\"attr\":3}";
	c.jsonsz = s_len((CONST char *)c.json);
	c.prt = prt;
	er = ob_cre_obj(&c, &wn_win);
	if ( prt != NULL ) FREE(prt);
	if ( er == E_NOSPT || er == E_NOEXS ) KT_SKIP("no window manager");
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) return;
	wn_kw = ob_opn_obj(&wn_win, OB_OP_ALL);
	KT_ASSERT(wn_kw > 0);

	/* none said yet: read as empty */
	knl_memset(&wc, 0xFF, sizeof(wc));
	KT_ASSERT_ER(ob_rea_rec(wn_kw, OB_WR_CONTENT, 0, &wc, sizeof(wc), &asz), E_OK);
	KT_ASSERT(asz == 0 || uuid_zero(&wc.content));

	KT_ASSERT_ER(shc_make(SHC_C_FIG, &wn_win, 0, &wn_w), E_OK);
	if ( wn_w == NULL ) goto out;
	/* made by the test's task, opened by a process as its own program's would be */
	prt = knl_ob_prt_new(0, 0);
	if ( prt != NULL ) {
		prt->owner = ob_user_system;
		prt->group = ob_group_admin;
		prt->mode = 0666;
		KT_ASSERT_ER(ob_set_prt(shc_uuid(wn_w), prt), E_OK);
		FREE(prt);
	}
	KT_ASSERT_ER(shc_show(wn_w, wn_kw), E_OK);
	asz = 0;
	KT_ASSERT_ER(ob_rea_rec(wn_kw, OB_WR_CONTENT, 0, &wc, sizeof(wc), &asz), E_OK);
	KT_ASSERT_EQ(asz, sizeof(wc));
	KT_ASSERT(ts_uuid_cmp(&wc.content, shc_uuid(wn_w)) == 0);
	KT_ASSERT_EQ(wc.kind, SHC_C_FIG);

	shc_begin(wn_w);
	(void)shc_add(wn_w, SHC_END_AT, SHC_K_GLUE, NULL, (CONST UB *)"<tad><figure>", 13);
	b.left = 10; b.top = 10; b.right = 50; b.bottom = 50;
	wn_a = shc_add(wn_w, SHC_END_AT, SHC_K_SHAPE, &b, (CONST UB *)"<rect a/>", 9);
	b.left = 30; b.top = 30; b.right = 80; b.bottom = 80;
	wn_b = shc_add(wn_w, SHC_END_AT, SHC_K_SHAPE, &b, (CONST UB *)"<rect b/>", 9);
	b.left = 200; b.top = 10; b.right = 260; b.bottom = 40;
	wn_c = shc_add(wn_w, SHC_END_AT, SHC_K_TEXT, &b, (CONST UB *)"<text c/>", 9);
	(void)shc_add(wn_w, SHC_END_AT, SHC_K_GLUE, NULL, (CONST UB *)"</figure></tad>", 15);
	KT_ASSERT_ER(shc_end(wn_w, 0), E_OK);
	ser = 1;

	/* allowed: told of two operations, then finds what they made */
	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.watch = 2;
	rq.tmo = 5000;
	rq.text_id = 0;
	rq.nq = 5;
	rq.q[0].mode = SHC_A_POINT | SHC_A_FRONT;
	rq.q[0].key.pt.x = 40;
	rq.q[0].key.pt.y = 40;
	rq.q[1].mode = SHC_A_REGION | SHC_A_INSIDE;
	rq.q[1].key.rect.left = 0; rq.q[1].key.rect.top = 0;
	rq.q[1].key.rect.right = 300; rq.q[1].key.rect.bottom = 300;
	rq.q[2].mode = SHC_A_SELECT;
	rq.q[3].mode = SHC_A_ID;
	rq.q[3].key.id = wn_c;
	rq.q[4].mode = SHC_A_POINT;
	rq.q[4].key.pt.x = 410;
	rq.q[4].key.pt.y = 410;
	r = kt_shc_ask(&prog, &wn_win, &rq, &out, wn_change, NULL, 10000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT_ER(out.open, E_OK);
	KT_ASSERT(out.notice > 0);
	KT_ASSERT_EQ(out.nseen, 2);
	/* the second operation may be over before the first notice is read */
	KT_ASSERT(out.seen[0] == ser + 1 || out.seen[0] == ser + 2);
	if ( out.seen[0] == ser + 1 ) KT_ASSERT_EQ(out.seen_what[0], SHC_W_SEL);
	KT_ASSERT_EQ(out.seen[1], ser + 2);
	KT_ASSERT(( out.seen_what[1] & SHC_W_CONTENT ) != 0);
	KT_ASSERT_EQ(out.head.serial, ser + 2);
	KT_ASSERT_EQ(out.n[0], 1);		/* b went away from under the point */
	KT_ASSERT_EQ(out.id[0][0], wn_a);
	KT_ASSERT_EQ(out.n[1], 2);		/* a and c within; b now outside */
	KT_ASSERT_EQ(out.n[2], 1);
	KT_ASSERT_EQ(out.id[2][0], wn_a);
	KT_ASSERT_EQ(out.n[3], 1);
	KT_ASSERT_EQ(out.n[4], 1);
	KT_ASSERT_EQ(out.id[4][0], wn_b);
	KT_ASSERT_ER(out.text, E_OK);
	KT_ASSERT(same_bytes(out.text_buf, out.textlen, "<tad><figure><rect a/><rect b2/><text c/></figure></tad>"));
	kt_shc_prog_del(&prog);

	/* not allowed: neither the record nor the object */
	KT_ASSERT_ER(kt_shc_prog("\"kind\":\"app\"", &prog), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.text_id = SHP_NOTEXT;
	r = kt_shc_ask(&prog, &wn_win, &rq, &out, NULL, NULL, 10000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT(out.open < E_OK);
	kt_shc_prog_del(&prog);

out:
	if ( wn_w != NULL ) shc_drop(wn_w);
	wn_w = NULL;
	asz = 0;
	knl_memset(&wc, 0xFF, sizeof(wc));
	if ( wn_kw > 0 ) {
		/* dropped: the window says none */
		(void)ob_rea_rec(wn_kw, OB_WR_CONTENT, 0, &wc, sizeof(wc), &asz);
		KT_ASSERT(asz == 0 || uuid_zero(&wc.content));
		(void)ob_cls_obj(wn_kw);
	}
	wn_kw = 0;
	(void)ob_del_obj(&wn_win);
}

EXPORT void ktest_shc( void )
{
	tm_printf((UB *)"\n=== content objects (lib/libshc) ===\n");
	KT_RUN(test_rt);
	KT_RUN(test_wr);
	KT_RUN(test_ord);
	KT_RUN(test_tv);
	KT_RUN(test_win);
	ktest_shcfig();
	ktest_shcdoc();
}
