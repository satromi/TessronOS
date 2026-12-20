/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_sysnote.c
 *	システムの知らせ (knl_sys_note, peripheral_kernel/obj/obnote.c,
 *	design 11.28.1): the notices kept in the kernel, the same key and
 *	object taking the place of the one before, the oldest dropped when
 *	the table is full, each person seeing their own and those for every
 *	person only once logged in, and the change of the system object's
 *	record OB_SYS_NOTE told to whoever watches it.
 *
 *	The notices made here are for persons that do not exist, so that the
 *	desktop keeps them waiting and shows none; the one for every person
 *	is SN_INFO and goes from the screen by itself.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/sysnote.h>

IMPORT void knl_sysnote_reset( void );
IMPORT INT  knl_sysnote_text_as( BOOL all, CONST TS_UUID *user, BOOL loggedin, UB **p_buf );
IMPORT INT  knl_sysnote_max( void );

LOCAL TS_UUID	pa, pb;			/* two persons nobody is */

LOCAL void persons( void )
{
	knl_memset(&pa, 0, sizeof(pa));
	knl_memset(&pb, 0, sizeof(pb));
	pa.b[0] = 0x5E; pa.b[15] = 0xA1;
	pb.b[0] = 0x5E; pb.b[15] = 0xB2;
}

/* How many times s is in t */
LOCAL INT count( CONST UB *t, CONST char *s )
{
	INT	n = 0, k, l = (INT)knl_strlen(s);

	for ( ; *t != 0; t++ ) {
		for ( k = 0; k < l && t[k] == (UB)s[k]; k++ ) ;
		if ( k == l ) n++;
	}
	return n;
}

/* The record as one would see it: all, or user (logged in or not); Kfree it */
LOCAL UB *seen( BOOL all, CONST TS_UUID *user, BOOL loggedin )
{
	UB	*b = NULL;

	return ( knl_sysnote_text_as(all, user, loggedin, &b) >= 0 ) ? b : NULL;
}

/* Kept, title and lines as given */
LOCAL void test_keep( void )
{
	UB	*t;

	knl_sysnote_reset();
	knl_sys_note(SN_WARN, "kt.keep", &pa, NULL, "題A", "一行目\n二行目");
	t = seen(TRUE, NULL, TRUE);
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), 1);
	KT_ASSERT_EQ(count(t, "KEY\tkt.keep\n"), 1);
	KT_ASSERT_EQ(count(t, "LEVEL\t1\n"), 1);
	KT_ASSERT_EQ(count(t, "TITLE\t題A\n"), 1);
	KT_ASSERT_EQ(count(t, "TEXT\t一行目\nTEXT\t二行目\n"), 1);
	KT_ASSERT_EQ(count(t, "PERSON\t"), 1);
	KT_ASSERT_EQ(count(t, "OBJ\t"), 0);
	Kfree(t);
}

/* The same key and object: the place of the one before taken; another object: one more */
LOCAL void test_replace( void )
{
	TS_UUID	o;
	UB	*t;

	knl_memset(&o, 0, sizeof(o));
	o.b[0] = 0x77;
	knl_sysnote_reset();
	knl_sys_note(SN_ERROR, "kt.rep", &pa, &o, "古い題", NULL);
	knl_sys_note(SN_ERROR, "kt.rep", &pa, &o, "新しい題", NULL);
	t = seen(TRUE, NULL, TRUE);
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), 1);
	KT_ASSERT_EQ(count(t, "古い題"), 0);
	KT_ASSERT_EQ(count(t, "新しい題"), 1);
	KT_ASSERT_EQ(count(t, "OBJ\t77000000-0000-0000-0000-000000000000\n"), 1);	/* as ts_str_to_uuid reads it */
	Kfree(t);
	knl_sys_note(SN_ERROR, "kt.rep", &pa, NULL, "物なし", NULL);
	t = seen(TRUE, NULL, TRUE);
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), 2);
	Kfree(t);
}

/* Full: the oldest go, the newest stay, and how many went is said */
LOCAL void test_overflow( void )
{
	INT	max = knl_sysnote_max(), i;
	char	key[16];
	UB	*t;

	knl_sysnote_reset();
	for ( i = 0; i < max + 5; i++ ) {
		knl_strcpy(key, "kt.o");
		key[4] = (char)( 'A' + i / 26 );
		key[5] = (char)( 'a' + i % 26 );
		key[6] = 0;
		knl_sys_note(SN_INFO, key, &pa, NULL, "あふれ", NULL);
	}
	t = seen(TRUE, NULL, TRUE);
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), max);
	KT_ASSERT_EQ(count(t, "LOST\t5\n"), 1);
	KT_ASSERT_EQ(count(t, "KEY\tkt.oAa\n"), 0);		/* the first five went */
	KT_ASSERT_EQ(count(t, "KEY\tkt.oAe\n"), 0);
	KT_ASSERT_EQ(count(t, "KEY\tkt.oAf\n"), 1);		/* the sixth stays */
	key[4] = (char)( 'A' + ( max + 4 ) / 26 );
	key[5] = (char)( 'a' + ( max + 4 ) % 26 );
	{
		char	want[24];

		knl_strcpy(want, "KEY\t");
		knl_strcpy(want + 4, key);
		knl_strcpy(want + 4 + 6, "\n");
		KT_ASSERT_EQ(count(t, want), 1);		/* the last stays */
	}
	Kfree(t);
}

/* Each person their own; those for every person only once logged in */
LOCAL void test_person( void )
{
	UB	*t;

	knl_sysnote_reset();
	knl_sys_note(SN_WARN, "kt.pa", &pa, NULL, "Aさんへ", NULL);
	knl_sys_note(SN_WARN, "kt.pb", &pb, NULL, "Bさんへ", NULL);
	knl_sys_note(SN_INFO, "kt.all", NULL, NULL, "試験: 全員への知らせ", NULL);

	t = seen(FALSE, &pa, TRUE);
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), 2);
	KT_ASSERT_EQ(count(t, "Aさんへ"), 1);
	KT_ASSERT_EQ(count(t, "Bさんへ"), 0);
	KT_ASSERT_EQ(count(t, "全員への知らせ"), 1);
	Kfree(t);

	t = seen(FALSE, &pa, FALSE);			/* not logged in: their own alone */
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), 1);
	KT_ASSERT_EQ(count(t, "全員への知らせ"), 0);
	Kfree(t);

	t = seen(TRUE, NULL, TRUE);			/* the system's tasks: all */
	KT_ASSERT(t != NULL);
	if ( t == NULL ) return;
	KT_ASSERT_EQ(count(t, "NOTE\t"), 3);
	Kfree(t);
}

/* A notice given: the change of record OB_SYS_NOTE told; the record read through a key shows it */
LOCAL void test_told( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	T_OBNTM	m;
	TS_UUID	cu;
	ID	sys, chan;
	SZ	asz = 0;
	UB	*b;
	ER	er;
	INT	tries;
	BOOL	got = FALSE;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	KT_ASSERT_ER(ob_cre_obj(&c, &cu), E_OK);
	chan = ob_opn_obj(&cu, OB_OP_READ | OB_OP_WRITE);
	sys = ob_opn_obj(&ob_uuid_system, OB_OP_R);
	KT_ASSERT(chan > 0);
	KT_ASSERT(sys > 0);
	if ( chan <= 0 || sys <= 0 ) goto out;
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	er = ob_ntf_evt(sys, OB_SYS_NOTE, &req, chan);
	if ( er <= 0 ) tm_printf((UB *)"  ob_ntf_evt: %d\n", (INT)er);
	KT_ASSERT(er > 0);

	knl_sys_note(SN_WARN, "kt.told", &pb, NULL, "知らせの試験", "伝わる");
	for ( tries = 0; tries < 10 && !got; tries++ ) {
		er = ob_rea_tmo(chan, 0, 0, &m, sizeof(m), &asz, 500);
		if ( er >= E_OK && m.event == OB_E_CHANGE && m.recno == OB_SYS_NOTE ) got = TRUE;
	}
	KT_ASSERT(got);

	b = (UB *)Kmalloc(64 * 1024 + 1);
	KT_ASSERT(b != NULL);
	if ( b != NULL ) {
		KT_ASSERT_ER(ob_rea_rec(sys, OB_SYS_NOTE, 0, b, 64 * 1024, &asz), E_OK);
		b[asz] = 0;
		KT_ASSERT_EQ(count(b, "KEY\tkt.told\n"), 1);
		KT_ASSERT_EQ(count(b, "TEXT\t伝わる\n"), 1);
		Kfree(b);
	}
out:
	if ( sys > 0 ) (void)ob_cls_obj(sys);
	if ( chan > 0 ) (void)ob_cls_obj(chan);
	(void)ob_del_obj(&cu);
	knl_sysnote_reset();
}

EXPORT void ktest_sysnote( void )
{
	persons();
	KT_RUN(test_keep);
	KT_RUN(test_replace);
	KT_RUN(test_overflow);
	KT_RUN(test_person);
	KT_RUN(test_told);
}
