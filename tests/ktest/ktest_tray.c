/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_tray.c
 *	The tray (design 18.16)
 *
 *	A set of several kinds of tray record put in and read back byte for
 *	byte; the levels kept newest first and the oldest falling off; the
 *	level in hand chosen, added to, moved and taken out; the place of
 *	its own; the tray as a real object whose record 0 says what it
 *	holds; and the tray as a process uses it, through its calls.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/tray.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/sysdef.h>
#include <ts/tad.h>
#include "../../application/desktop/desktop.h"

LOCAL CONST char	tad[] = "<p>トレーの文字<link id=\"0199ce60-532a-7670-b8bc-84c970de11dc_0.xtad\"/></p>";
LOCAL CONST UB		png[] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13 };
LOCAL CONST UB		prog[] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0 };

LOCAL BOOL same_bytes( CONST UB *a, CONST UB *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL same_name( CONST UB *a, CONST char *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && a[i] == (UB)b[i]; i++ ) ;
	return (BOOL)( a[i] == (UB)b[i] );
}

LOCAL BOOL same_uuid( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return same_bytes((CONST UB *)a, (CONST UB *)b, (INT)sizeof(TS_UUID));
}

/* A set of one xmlTAD record, named by a number */
LOCAL ER push_one( INT k )
{
	T_TRREC	r;
	UB	name[8];

	name[0] = (UB)( '0' + k / 10 );
	name[1] = (UB)( '0' + k % 10 );
	name[2] = 0;
	r.kind = TR_TAD;
	r.rt = r.sub = 0;
	r.data = tad;
	r.size = sizeof(tad) - 1;
	return tr_psh_dat(&r, 1, name);
}

/* several kinds in one set, and each read back as it went in */
LOCAL void test_set( void )
{
	T_TRREC	r[3];
	T_TRINF	inf;
	T_TRSTS	*sts;
	UB	buf[128];
	SZ	asz = 0;

	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	r[0].kind = TR_TAD;  r[0].rt = 0;  r[0].sub = 0;  r[0].data = tad;  r[0].size = sizeof(tad) - 1;
	r[1].kind = TR_PNG;  r[1].rt = 0;  r[1].sub = 0;  r[1].data = png;  r[1].size = sizeof(png);
	r[2].kind = TR_REC;  r[2].rt = OB_RT_PROG;  r[2].sub = 5;  r[2].data = prog;  r[2].size = sizeof(prog);
	KT_ASSERT_EQ(tr_psh_dat(r, 3, (CONST UB *)"三つ"), 3);

	sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	KT_ASSERT(sts != NULL);
	if ( sts == NULL ) return;
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT_EQ(sts->nlevel, 1);
	KT_ASSERT_EQ(sts->hand, 1);
	KT_ASSERT_EQ(sts->set[1].nrec, 3);
	KT_ASSERT_EQ(sts->set[1].kinds, ( 1U << TR_TAD ) | ( 1U << TR_PNG ) | ( 1U << TR_REC ));
	KT_ASSERT(same_name(sts->set[1].name, "三つ"));
	Kfree(sts);

	KT_ASSERT_ER(tr_ref_rec(TR_HAND, 2, &inf), E_OK);
	KT_ASSERT_EQ(inf.kind, TR_REC);
	KT_ASSERT_EQ(inf.rt, OB_RT_PROG);
	KT_ASSERT_EQ(inf.sub, 5);
	KT_ASSERT_EQ(inf.size, sizeof(prog));
	KT_ASSERT_ER(tr_rea_rec(1, 0, buf, sizeof(buf), &asz), E_OK);
	KT_ASSERT_EQ(asz, sizeof(tad) - 1);
	KT_ASSERT(same_bytes(buf, (CONST UB *)tad, sizeof(tad) - 1));
	KT_ASSERT_ER(tr_rea_rec(1, 1, buf, sizeof(buf), &asz), E_OK);
	KT_ASSERT(same_bytes(buf, png, sizeof(png)));
	KT_ASSERT_ER(tr_rea_rec(1, 2, buf, 4, &asz), E_OK);	/* too little room: what fits */
	KT_ASSERT_EQ(asz, sizeof(prog));
	KT_ASSERT(same_bytes(buf, prog, 4));
	KT_ASSERT_ER(tr_ref_rec(1, 3, &inf), E_NOEXS);
}

/* the levels: newest first, the oldest falling off below the last */
LOCAL void test_levels( void )
{
	T_TRSTS	*sts;
	INT	k;

	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	for ( k = 1; k <= TR_LEVELS + 2; k++ ) {
		KT_ASSERT_EQ(push_one(k), 1);
	}
	sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	KT_ASSERT(sts != NULL);
	if ( sts == NULL ) return;
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT_EQ(sts->nlevel, TR_LEVELS);
	KT_ASSERT(same_name(sts->set[1].name, "12"));
	KT_ASSERT(same_name(sts->set[TR_LEVELS].name, "03"));	/* 01 and 02 fell off */

	/* another level in hand; what is added goes to it */
	KT_ASSERT_ER(tr_sel_dat(3), E_OK);
	KT_ASSERT_EQ(push_one(99) >= E_OK, TRUE);		/* a new set takes the hand */
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT_EQ(sts->hand, 1);
	KT_ASSERT_ER(tr_sel_dat(3), E_OK);
	{
		T_TRREC	r;

		r.kind = TR_PNG;  r.rt = 0;  r.sub = 0;  r.data = png;  r.size = sizeof(png);
		KT_ASSERT_EQ(tr_add_dat(&r, 1), 1);
	}
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT_EQ(sts->set[3].nrec, 2);
	KT_ASSERT(same_name(sts->set[3].name, "11"));		/* the name it had */
	KT_ASSERT_EQ(sts->set[3].kinds, ( 1U << TR_TAD ) | ( 1U << TR_PNG ));

	/* moved to the top, the hand going with it */
	KT_ASSERT_ER(tr_mov_dat(3, 1), E_OK);
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT(same_name(sts->set[1].name, "11"));
	KT_ASSERT(same_name(sts->set[2].name, "99"));
	KT_ASSERT_EQ(sts->hand, 1);

	/* taken out: the one after comes into the hand */
	KT_ASSERT_ER(tr_del_dat(TR_HAND), E_OK);
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT_EQ(sts->nlevel, TR_LEVELS - 1);
	KT_ASSERT(same_name(sts->set[1].name, "99"));
	KT_ASSERT_EQ(sts->hand, 1);

	/* what cannot be */
	KT_ASSERT_ER(tr_sel_dat(0), E_PAR);
	KT_ASSERT_ER(tr_sel_dat(TR_LEVELS), E_PAR);
	KT_ASSERT_ER(tr_psh_dat(NULL, 1, NULL), E_PAR);
	{
		T_TRREC	r;

		r.kind = 9;  r.rt = 0;  r.sub = 0;  r.data = png;  r.size = sizeof(png);
		KT_ASSERT_ER(tr_psh_dat(&r, 1, NULL), E_PAR);
	}
	Kfree(sts);
}

/* the place of its own, apart from the levels */
LOCAL void test_put( void )
{
	T_TRREC	r;
	T_TRSTS	*sts;
	UB	buf[16];
	SZ	asz = 0;

	r.kind = TR_PNG;  r.rt = 0;  r.sub = 0;  r.data = png;  r.size = sizeof(png);
	KT_ASSERT_ER(tr_set_dat(&r, 1), E_OK);
	KT_ASSERT_ER(tr_rea_rec(TR_PUT, 0, buf, sizeof(buf), &asz), E_OK);
	KT_ASSERT_EQ(asz, sizeof(png));
	sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	if ( sts != NULL ) {
		KT_ASSERT_ER(tr_get_sts(sts), E_OK);
		KT_ASSERT_EQ(sts->set[TR_PUT].nrec, 1);
		KT_ASSERT_EQ(sts->nlevel, TR_LEVELS - 1);	/* the levels are as they were */
		Kfree(sts);
	}
	KT_ASSERT_ER(tr_set_dat(NULL, 0), E_OK);
	KT_ASSERT_ER(tr_rea_rec(TR_PUT, 0, buf, sizeof(buf), &asz), E_NOEXS);
}

/*
 * the tray is a real object: record 0 lists what it holds. It is the
 * session's (the test person's): theirs alone, rw-------, of a UUID of
 * its own and not the system's tray
 */
LOCAL void test_object( void )
{
	TS_UUID	u, sys;
	T_OBREF	r;
	T_OBPRT	p;
	T_TRSTS	*sts;
	UB	*rec;
	SZ	size = 0;
	INT	i;
	BOOL	hand = FALSE;

	KT_ASSERT_ER(knl_tray_uuid(knl_ses_of(0), &u), E_OK);
	KT_ASSERT_ER(ob_ref_obj(&u, &r), E_OK);
	KT_ASSERT_EQ(r.sub, OB_S_MEMORY);
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_TRAY, &sys), E_OK);
	KT_ASSERT(!same_uuid(&u, &sys));
	KT_ASSERT_ER(ob_get_prt(&u, &p, sizeof(p), NULL), E_OK);
	KT_ASSERT(same_uuid(&p.owner, kt_person()));
	KT_ASSERT_EQ(p.mode & 0777, 0600);
	rec = knl_obj_record(&u, 0, &size);
	KT_ASSERT(rec != NULL);
	for ( i = 0; rec != NULL && i + 3 <= (INT)size && !hand; i++ ) {
		hand = same_bytes(rec + i, (CONST UB *)"▶", 3);
	}
	KT_ASSERT(hand);
	if ( rec != NULL ) Kfree(rec);

	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	if ( sts != NULL ) {
		KT_ASSERT_ER(tr_get_sts(sts), E_OK);
		KT_ASSERT_EQ(sts->nlevel, 0);
		KT_ASSERT_EQ(sts->hand, 0);
		Kfree(sts);
	}
	KT_ASSERT_ER(tr_rea_rec(TR_HAND, 0, NULL, 0, &size), E_NOEXS);
}

/*
 * What the desktop's windows put in the tray: a <figure> fragment of a
 * shape and a link, read back as a figure with its shapes and links
 * counted; a <document> fragment read back as text.
 */
LOCAL void test_frag( void )
{
	CONST char	*xml = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
			       "<rect l=\"1\" t=\"2\" r=\"30\" b=\"40\"><p>中</p></rect>"
			       "</figure></tad>";
	T_TAD		*src = NULL, *frag, *back;
	T_TADNODE	*body, *copy;
	T_VOBJ		v = { .recno = 0 };
	TS_UUID		id;
	INT		links = -1, n = 0;

	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	while ( xml[n] != 0 ) n++;
	KT_ASSERT_ER(tad_parse((CONST UB *)xml, (SZ)n, NULL, &src), E_OK);
	frag = dt_frag_new("figure");
	KT_ASSERT(frag != NULL && src != NULL);
	if ( frag == NULL || src == NULL ) return;

	/* a shape copied whole, with what it holds, from one document to another */
	body = tad_body(frag);
	copy = tad_node_copy(frag, body, NULL, tad_body(src)->first);
	KT_ASSERT(copy != NULL && copy->first != NULL && copy->first->first != NULL);
	knl_memset(&v, 0, sizeof(v));
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_MENU_WINDOW, &v.target), E_OK);
	v.right = 100;
	v.bottom = 20;
	KT_ASSERT_ER(tad_lnk_add(frag, &v, &id), E_OK);
	KT_ASSERT_ER(dt_tray_put(frag, "図形と仮身2個"), 1);
	tad_free(frag);
	tad_free(src);

	KT_ASSERT_EQ(dt_tray_kind(&links), DT_TRAY_FIG);
	KT_ASSERT_EQ(links, 1);
	back = dt_tray_frag();
	KT_ASSERT(back != NULL);
	if ( back != NULL ) {
		KT_ASSERT_EQ(dt_frag_shapes(back), 1);
		KT_ASSERT_EQ(tad_lnk_count(back), 1);
		tad_free(back);
	}

	/* a text on top of it: the hand moves to it, and the figure is still there */
	frag = dt_frag_new("document");
	KT_ASSERT(frag != NULL);
	if ( frag == NULL ) return;
	body = tad_body(frag);
	KT_ASSERT(tad_text_new(frag, tad_elem_new(frag, "p", body, NULL, FALSE), NULL,
			       (CONST UB *)"文字", 6) != NULL);
	KT_ASSERT_ER(dt_tray_put(frag, "文字列"), 1);
	tad_free(frag);
	KT_ASSERT_EQ(dt_tray_kind(NULL), DT_TRAY_DOC);
	KT_ASSERT_ER(tr_sel_dat(2), E_OK);
	KT_ASSERT_EQ(dt_tray_kind(NULL), DT_TRAY_FIG);

	/* moving from the tray takes the set out */
	dt_tray_taken();
	KT_ASSERT_EQ(dt_tray_kind(NULL), DT_TRAY_DOC);
	dt_tray_taken();
	KT_ASSERT_EQ(dt_tray_kind(NULL), DT_TRAY_NONE);
}

/*
 * The tray from a process (tests/uprog/svcprog.c, SP_TRAY): the set it
 * put in is the tray's, as the kernel reads it, and what it handed
 * that was not its own did not go in.
 */
#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_TRAY		28		/* as tests/uprog/svcprog.c */

LOCAL void test_process( void )
{
	static CONST char	frag[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
					 "<link id=\"0199ce60-532a-7670-b8bc-84c970de11dc_0.xtad\"/></figure></tad>";
	T_CPRC	cprc;
	T_PSTS	psts;
	T_TRSTS	*sts;
	T_TRINF	inf;
	UW	arg[8];
	UB	buf[sizeof(frag)];
	SZ	asz = 0;
	ID	pid;

	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_TRAY;
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = TS_PRC_USER;	/* in the test person's session, whose tray this task reads */
	cprc.stksz  = 0;
	cprc.arg    = arg;
	cprc.argsz  = sizeof(arg);
	pid = ts_cre_prc(SVCPROG, &cprc);
	if ( pid <= 0 ) KT_SKIP("no SVCPROG.ELF");
	psts.exitcd = -1;
	KT_ASSERT_ER(ts_wai_prc(pid, &psts, 30000), E_OK);
	tm_printf((UB *)"  the process's tray: exit %d\n", psts.exitcd);
	KT_ASSERT_EQ(psts.exitcd, 0);

	sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	KT_ASSERT(sts != NULL);
	if ( sts == NULL ) return;
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	/* its last set, of 40 records, on top; the one it added a picture to under it */
	KT_ASSERT_EQ(sts->nlevel, 2);
	KT_ASSERT_EQ(sts->hand, 1);
	KT_ASSERT_EQ(sts->set[1].nrec, 40);
	KT_ASSERT_EQ(sts->set[2].nrec, 2);
	KT_ASSERT(same_name(sts->set[2].name, "プロセスの組"));
	Kfree(sts);
	KT_ASSERT_ER(tr_ref_rec(2, 1, &inf), E_OK);
	KT_ASSERT_EQ(inf.kind, TR_PNG);
	KT_ASSERT_ER(tr_rea_rec(2, 0, buf, sizeof(buf), &asz), E_OK);
	KT_ASSERT_EQ(asz, sizeof(frag) - 1);
	KT_ASSERT(same_bytes(buf, (CONST UB *)frag, (INT)sizeof(frag) - 1));
	KT_ASSERT_ER(tr_clr_tra(), E_OK);
}

IMPORT void	knl_tray_levels( INT n );	/* tray.c: the levels kept, the user's TRAY_LEVELS */

/* The tray whole, Kmalloc'd */
LOCAL T_TRSTSV *stsv( void )
{
	T_TRSTSV	*v;
	ER		n = tr_get_stsv(NULL, 0), got;

	while ( n > 0 ) {
		v = (T_TRSTSV *)Kmalloc((SZ)n);
		if ( v == NULL ) return NULL;
		got = tr_get_stsv(v, (SZ)n);
		if ( got >= E_OK && got <= n ) return v;
		Kfree(v);
		n = got;
	}
	return NULL;
}

/*
 * More than the first forms held: a set of 60 records, a name of 400
 * bytes, and 30 levels kept (the tray's object then has 33 records):
 * every level and name shown whole by tr_get_stsv, the first ten and the
 * names cut by tr_get_sts; fewer levels kept lets the oldest go at once
 */
LOCAL void test_many( void )
{
	T_TRREC		*r = (T_TRREC *)Kmalloc(sizeof(T_TRREC) * 60);
	UB		*name = (UB *)Kmalloc(401);
	T_TRSTS		*sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	T_TRSTSV	*v, head;
	T_TRINF		inf;
	UB		buf[sizeof(tad)];
	SZ		asz = 0;
	INT		i, k;
	ER		need;

	KT_ASSERT(r != NULL && name != NULL && sts != NULL);
	if ( r == NULL || name == NULL || sts == NULL ) goto out;
	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	for ( i = 0; i < 399; i += 3 ) {			/* "あ" is 3 bytes of UTF-8 */
		name[i] = 0xE3;  name[i + 1] = 0x81;  name[i + 2] = 0x82;
	}
	name[399] = 0;						/* 133 characters, 399 bytes */
	for ( i = 0; i < 60; i++ ) {
		r[i].kind = ( i % 2 == 0 ) ? TR_TAD : TR_PNG;
		r[i].rt = r[i].sub = 0;
		r[i].data = ( i % 2 == 0 ) ? (CONST void *)tad : (CONST void *)png;
		r[i].size = ( i % 2 == 0 ) ? (SZ)sizeof(tad) - 1 : (SZ)sizeof(png);
	}
	KT_ASSERT_EQ(tr_psh_dat(r, 60, name), 60);
	KT_ASSERT_ER(tr_ref_rec(TR_HAND, 58, &inf), E_OK);
	KT_ASSERT_EQ(inf.kind, TR_TAD);
	KT_ASSERT_ER(tr_rea_rec(TR_HAND, 58, buf, sizeof(buf), &asz), E_OK);
	KT_ASSERT(asz == (SZ)sizeof(tad) - 1 && same_bytes(buf, (CONST UB *)tad, (INT)asz));
	KT_ASSERT_ER(tr_ref_rec(TR_HAND, 60, &inf), E_NOEXS);
	KT_ASSERT_EQ(tr_add_dat(r, 30), 30);			/* 90 in the set now */
	KT_ASSERT_ER(tr_ref_rec(TR_HAND, 89, &inf), E_OK);

	/* the head alone with room for it alone, and the whole */
	need = tr_get_stsv(NULL, 0);
	KT_ASSERT(need > (ER)TR_STSV_HEAD);
	knl_memset(&head, 0, sizeof(head));
	KT_ASSERT_EQ(tr_get_stsv(&head, TR_STSV_HEAD), need);
	KT_ASSERT(head.nlevel == 1 && head.hand == 1 && head.levels == TR_LEVELS_DEFAULT && head.size == need);
	v = stsv();
	KT_ASSERT(v != NULL);
	if ( v != NULL ) {
		KT_ASSERT_EQ(v->set[1].nrec, 90);
		KT_ASSERT_EQ(v->set[1].namelen, 399);
		KT_ASSERT(same_name(TR_STSV_NAME(v, 1), (CONST char *)name));
		KT_ASSERT_EQ(v->set[1].kinds, ( 1U << TR_TAD ) | ( 1U << TR_PNG ));
		Kfree(v);
	}
	/* the first form: the name cut where a character ends, 63 bytes leaving 21 characters */
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	for ( k = 0; sts->set[1].name[k] != 0; k++ ) ;
	KT_ASSERT_EQ(k, 63);
	KT_ASSERT(same_bytes(sts->set[1].name, name, 63));

	/* 30 levels kept, 35 sets put in: the first five fell off */
	knl_tray_levels(30);
	for ( k = 1; k <= 35; k++ ) {
		KT_ASSERT_EQ(push_one(k), 1);
	}
	v = stsv();
	KT_ASSERT(v != NULL);
	if ( v != NULL ) {
		KT_ASSERT_EQ(v->nlevel, 30);
		KT_ASSERT_EQ(v->levels, 30);
		KT_ASSERT(same_name(TR_STSV_NAME(v, 1), "35"));
		KT_ASSERT(same_name(TR_STSV_NAME(v, 30), "06"));
		Kfree(v);
	}
	KT_ASSERT_ER(tr_sel_dat(28), E_OK);
	KT_ASSERT_EQ(tr_add_dat(r, 1), 1);
	KT_ASSERT_ER(tr_ref_rec(28, 1, &inf), E_OK);
	KT_ASSERT_ER(tr_get_sts(sts), E_OK);
	KT_ASSERT_EQ(sts->nlevel, TR_LEVELS);			/* the first form shows the first ten */
	KT_ASSERT_EQ(sts->hand, 28);
	KT_ASSERT(same_name(sts->set[TR_LEVELS].name, "26"));

	/* back to ten: the oldest twenty go at once, the hand on the last kept */
	knl_tray_levels(TR_LEVELS_DEFAULT);
	v = stsv();
	KT_ASSERT(v != NULL);
	if ( v != NULL ) {
		KT_ASSERT_EQ(v->nlevel, TR_LEVELS_DEFAULT);
		KT_ASSERT_EQ(v->hand, TR_LEVELS_DEFAULT);
		KT_ASSERT(same_name(TR_STSV_NAME(v, TR_LEVELS_DEFAULT), "26"));
		Kfree(v);
	}
	KT_ASSERT_ER(tr_sel_dat(TR_LEVELS_DEFAULT + 1), E_PAR);
	KT_ASSERT_ER(tr_clr_tra(), E_OK);
    out:
	if ( r != NULL ) Kfree(r);
	if ( name != NULL ) Kfree(name);
	if ( sts != NULL ) Kfree(sts);
}

/* The number of levels in the tray of the session this task works for, -1 when it cannot be read */
LOCAL INT levels_now( UB *top, INT max )
{
	T_TRSTS	*sts = (T_TRSTS *)Kmalloc(sizeof(T_TRSTS));
	INT	n = -1, i;

	if ( sts == NULL ) return -1;
	if ( tr_get_sts(sts) >= E_OK ) {
		n = sts->nlevel;
		for ( i = 0; top != NULL && i < max - 1 && sts->set[1].name[i] != 0; i++ ) top[i] = sts->set[1].name[i];
		if ( top != NULL ) top[i] = 0;
	}
	Kfree(sts);
	return n;
}

/*
 * Two sessions, two trays (design 8.7.8): what is put in while working
 * for another person's session is in that session's tray alone, of a
 * UUID of its own owned by that person; the test person's tray is as it
 * was. The other session gone, its tray goes too; a session made again
 * under the same number starts with an empty tray.
 */
LOCAL void test_sessions( void )
{
	T_OBCRD	*crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	TS_UUID	mine, other, again;
	T_OBREF	r;
	T_OBPRT	p;
	UB	top[TR_NAME_MAX];
	ID	me = knl_ses_of(0), sid, sid2, was;

	KT_ASSERT(crd != NULL);
	if ( crd == NULL ) return;
	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	KT_ASSERT_EQ(push_one(1), 1);
	KT_ASSERT_ER(knl_tray_uuid(me, &mine), E_OK);

	/* another person, logged in but not on the screen */
	knl_memset(crd, 0, sizeof(*crd));
	KT_ASSERT_ER(ts_gen_uuid(&crd->user), E_OK);
	crd->ngrp = 1;
	crd->grp[0] = ob_group_users;
	sid = knl_ses_create(crd);
	KT_ASSERT(sid > 0 && sid != me);
	if ( sid <= 0 || sid == me ) goto out;
	KT_ASSERT_ER(knl_tray_ses_made(sid), E_OK);
	KT_ASSERT_ER(knl_tray_uuid(sid, &other), E_OK);
	KT_ASSERT(!same_uuid(&mine, &other));
	KT_ASSERT_ER(ob_get_prt(&other, &p, sizeof(p), NULL), E_OK);
	KT_ASSERT(same_uuid(&p.owner, &crd->user));
	KT_ASSERT_EQ(p.mode & 0777, 0600);

	/* working for it: its tray, empty, and what goes in stays there */
	was = knl_ses_work(sid);
	KT_ASSERT_EQ(levels_now(NULL, 0), 0);
	KT_ASSERT_EQ(push_one(2), 1);
	KT_ASSERT_EQ(push_one(3), 1);
	KT_ASSERT_EQ(levels_now(top, sizeof(top)), 2);
	KT_ASSERT(same_name(top, "03"));
	(void)knl_ses_work(was);

	/* the test person's tray is as it was */
	KT_ASSERT_EQ(levels_now(top, sizeof(top)), 1);
	KT_ASSERT(same_name(top, "01"));

	/* the other session gone: its tray deleted with it */
	KT_ASSERT_ER(knl_ses_end(sid), E_OK);
	knl_tray_ses_gone(sid);
	KT_ASSERT_ER(knl_tray_uuid(sid, &again), E_NOEXS);
	KT_ASSERT_ER(ob_ref_obj(&other, &r), E_NOEXS);

	/* a session of the same number made again: a tray of its own, empty */
	KT_ASSERT_ER(ts_gen_uuid(&crd->user), E_OK);
	sid2 = knl_ses_create(crd);
	KT_ASSERT(sid2 > 0);
	if ( sid2 <= 0 ) goto out;
	was = knl_ses_work(sid2);
	KT_ASSERT_EQ(levels_now(NULL, 0), 0);
	(void)knl_ses_work(was);
	KT_ASSERT_ER(knl_tray_uuid(sid2, &again), E_OK);
	KT_ASSERT(!same_uuid(&again, &other));
	KT_ASSERT_ER(knl_ses_end(sid2), E_OK);
	knl_tray_ses_gone(sid2);
	KT_ASSERT_ER(ob_ref_obj(&again, &r), E_NOEXS);
	KT_ASSERT_EQ(knl_ses_of(0), me);
    out:
	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	Kfree(crd);
}

EXPORT void ktest_tray( void )
{
	KT_RUN(test_set);
	KT_RUN(test_levels);
	KT_RUN(test_put);
	KT_RUN(test_object);
	KT_RUN_SCREEN(test_frag);
	KT_RUN(test_many);
	KT_RUN(test_process);
	KT_RUN(test_sessions);
}
