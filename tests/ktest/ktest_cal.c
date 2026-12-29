/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_cal.c
 *	予定表 (design 11.10): the records it reads and writes
 *
 *	The month record is the one TADjs Desktop keeps for the same month
 *	and the same link, byte for byte: its length and its FNV-1a hash
 *	are those of the record of January 2026 with the holidays 元日 and
 *	成人の日 and a link to 2026/01/05 as TADjs Desktop writes it.
 *	The holidays are read from the 休日 object as TADjs Desktop writes it
 *	and as a text edited here writes it, and back from a month record;
 *	a link keeps every attribute it came with; the day's text is made
 *	from the template. A link's attributes are set, taken off and read
 *	as text; a link sized is closed or open by its height; what is
 *	taken goes to the tray as a figure of links; an applist's program
 *	is kept to and let go. The program itself, started on a 予定表 as
 *	a system before wrote it, finds the 休日 object and the template by
 *	their names, gives their links the relationships 休日 and 年月日実身,
 *	and finds them by those once they are renamed. There is no bound on
 *	how many: 1000 holidays and a month of 600 links, a record of more
 *	than 512 KB made in a text that grows, are counted and read whole,
 *	here and by the program.
 */

#include "ktest.h"
#include "tstdlib.h"
#include "../../application/calendar/cal_tad.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/proc.h>
#include <ts/sysdef.h>
#include <tm/tmonitor.h>

#define OUT_MAX		( 64 * 1024 )

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL has( CONST UB *s, INT n, CONST char *w )
{
	INT	i, k, m = s_len(w);

	for ( i = 0; i + m <= n; i++ ) {
		for ( k = 0; k < m && s[i + k] == (UB)w[k]; k++ ) ;
		if ( k == m ) return TRUE;
	}
	return FALSE;
}

LOCAL BOOL str_eq( CONST UB *a, CONST char *b )
{
	INT	i;

	for ( i = 0; b[i] != 0; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return (BOOL)( a[i] == 0 );
}

LOCAL UW fnv( CONST UB *s, INT n )
{
	UW	h = 0x811C9DC5U;
	INT	i;

	for ( i = 0; i < n; i++ ) h = ( h ^ s[i] ) * 0x01000193U;
	return h;
}

/* the calendar's arithmetic */
LOCAL void test_dates( void )
{
	INT	y = 0, m = 0, d = 0, row = 0, col = 0, box[4];
	UB	s[12];

	KT_ASSERT_EQ(ct_days(2026, 2), 28);
	KT_ASSERT_EQ(ct_days(2024, 2), 29);
	KT_ASSERT_EQ(ct_days(2000, 2), 29);
	KT_ASSERT_EQ(ct_days(1900, 2), 28);
	KT_ASSERT_EQ(ct_days(2026, 12), 31);
	KT_ASSERT_EQ(ct_wday(2026, 1, 1), 4);		/* Thursday */
	KT_ASSERT_EQ(ct_wday(2026, 10, 1), 4);
	KT_ASSERT_EQ(ct_wday(2026, 2, 1), 0);		/* Sunday */
	KT_ASSERT_EQ(ct_wday(2024, 2, 29), 4);

	KT_ASSERT(ct_is_day((CONST UB *)"2026/01/05", &y, &m, &d));
	KT_ASSERT_EQ(y, 2026);
	KT_ASSERT_EQ(m, 1);
	KT_ASSERT_EQ(d, 5);
	KT_ASSERT(!ct_is_day((CONST UB *)"2026/1/05", NULL, NULL, NULL));
	KT_ASSERT(!ct_is_day((CONST UB *)"2026/13/05", NULL, NULL, NULL));
	KT_ASSERT(!ct_is_day((CONST UB *)"2026/01/05 会議", NULL, NULL, NULL));
	KT_ASSERT(ct_is_month((CONST UB *)"2026/10", &y, &m));
	KT_ASSERT_EQ(m, 10);
	KT_ASSERT(!ct_is_month((CONST UB *)"2026/10/01", NULL, NULL));
	ct_day_name(s, 2026, 3, 7);
	KT_ASSERT(str_eq(s, "2026/03/07"));
	ct_month_name(s, 987, 11);
	KT_ASSERT(str_eq(s, "0987/11"));

	/* 2026/01/05 is the Monday of the second row */
	ct_cell(2026, 1, 5, &row, &col);
	KT_ASSERT_EQ(row, 1);
	KT_ASSERT_EQ(col, 1);
	ct_day_box(2026, 1, 5, 1, box);
	KT_ASSERT_EQ(box[0], 116);
	KT_ASSERT_EQ(box[1], 198);
	KT_ASSERT_EQ(box[2], 226);
	KT_ASSERT_EQ(box[3], 216);
}

/* 休日: as TADjs Desktop writes it, and as a text edited here may write it */
LOCAL void test_holidays( void )
{
	static CONST char	tadjs[] =
		"<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"休日\">\r\n<document>\r\n<p>\r\n"
		"2026/01/01\t元日<br/>\r\n2026/01/12\t成人の日<br/>\r\n"
		"2026/10/12\tスポーツの日<br/>\r\n2026/11/23\t勤労感謝の日<br/>\r\n</p>\r\n</document>\r\n</tad>\r\n";
	static CONST char	edited[] =
		"<tad version=\"1.0\" encoding=\"UTF-8\"><document><text lang=\"0\"/><p>2026/05/03<tab/>憲法記念日"
		"<br/>2026/05/04\t &amp;みどりの日　</p><p><font size=\"14\"/>2026/05/05\tこどもの日</p>"
		"<p>覚え書き</p></document></tad>";
	CTHOL	h[8];
	UB	room[512];
	INT	n, rs = sizeof(room);

	n = ct_hol_text((CONST UB *)tadjs, s_len(tadjs), h, 8, room, &rs);
	KT_ASSERT_EQ(n, 4);
	KT_ASSERT(ct_hol_find(h, n, 2026, 1, 1) != NULL && str_eq(ct_hol_find(h, n, 2026, 1, 1), "元日"));
	KT_ASSERT(str_eq(ct_hol_find(h, n, 2026, 10, 12), "スポーツの日"));
	KT_ASSERT(ct_hol_find(h, n, 2026, 1, 2) == NULL);

	rs = sizeof(room);
	n = ct_hol_text((CONST UB *)edited, s_len(edited), h, 8, room, &rs);
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT(str_eq(ct_hol_find(h, n, 2026, 5, 3), "憲法記念日"));
	KT_ASSERT(str_eq(ct_hol_find(h, n, 2026, 5, 4), "&みどりの日"));	/* the ideographic space left off */
	KT_ASSERT(str_eq(ct_hol_find(h, n, 2026, 5, 5), "こどもの日"));

	/* no more than there is room for; with no room, how many there are */
	rs = sizeof(room);
	KT_ASSERT_EQ(ct_hol_text((CONST UB *)tadjs, s_len(tadjs), h, 2, room, &rs), 2);
	KT_ASSERT_EQ(ct_hol_text((CONST UB *)tadjs, s_len(tadjs), NULL, 0, NULL, &rs), 4);
	KT_ASSERT(rs > 4 * 7);				/* a place for each name and its end */
	KT_ASSERT_EQ(ct_hol_text((CONST UB *)edited, s_len(edited), NULL, 0, NULL, NULL), 3);
}

/*
 * Names of any length: a name of 1500 bytes (one with an entity in it, one
 * after a long run of spaces) is counted, read whole, written in a month's
 * record and read back from it, nothing cut.
 */
LOCAL void test_holiday_long( void )
{
	enum { LONG = 1500 };
	CTBUF	b;
	CTHOL	*h, *back;
	UB	*x = (UB *)Kmalloc(LONG * 2 + 600), *room, *out = (UB *)Kmalloc(OUT_MAX);
	INT	n, rs = 0, k, xn = 0, i;
	static CONST char	head[] = "<tad><document><p>2026/03/01\t";

	if ( x == NULL || out == NULL ) KT_SKIP("no memory");
	knl_strcpy((char *)x, head);
	xn = (INT)sizeof(head) - 1;
	for ( k = 0; k < LONG; k++ ) x[xn++] = (UB)( 'a' + k % 26 );
	knl_strcpy((char *)x + xn, "<br/>2026/03/02\t");
	xn += 16;
	for ( k = 0; k < 40; k++ ) x[xn++] = ' ';
	for ( k = 0; k < 20; k++ ) {
		knl_strcpy((char *)x + xn, "&amp;長");
		xn += 8;
	}
	knl_strcpy((char *)x + xn, "</p></document></tad>");
	xn += 21;
	KT_ASSERT_EQ(ct_hol_text(x, xn, NULL, 0, NULL, &rs), 2);
	KT_ASSERT(rs >= LONG + 1 + 20 * 4 + 1);
	h = (CTHOL *)Kmalloc(sizeof(CTHOL) * 2 + (size_t)rs);
	if ( h == NULL ) {
		Kfree(x);
		Kfree(out);
		return;
	}
	room = (UB *)( h + 2 );
	KT_ASSERT_EQ(ct_hol_text(x, xn, h, 2, room, &rs), 2);
	KT_ASSERT_EQ(s_len((CONST char *)h[0].name), LONG);
	for ( i = 0; i < LONG && h[0].name[i] == (UB)( 'a' + i % 26 ); i++ ) ;
	KT_ASSERT_EQ(i, LONG);
	KT_ASSERT_EQ(s_len((CONST char *)h[1].name), 20 * 4);			/* "&長" a time, the spaces left off */
	KT_ASSERT(h[1].name[0] == '&' && h[1].name[1] == 0xE9);

	/* written in a month's record and read back */
	ct_buf(&b, out, OUT_MAX);
	KT_ASSERT_ER(ct_month_xml(&b, 2026, 3, 0, h, 2, NULL, 0), E_OK);
	KT_ASSERT_EQ(ct_hol_month(b.p, b.n, 2026, 3, NULL, 0, NULL, &rs), 2);
	back = (CTHOL *)Kmalloc(sizeof(CTHOL) * 2 + (size_t)rs);
	KT_ASSERT(back != NULL);
	if ( back != NULL ) {
		n = ct_hol_month(b.p, b.n, 2026, 3, back, 2, (UB *)( back + 2 ), &rs);
		KT_ASSERT_EQ(n, 2);
		KT_ASSERT(ct_hol_find(back, n, 2026, 3, 1) != NULL && s_len((CONST char *)ct_hol_find(back, n, 2026, 3, 1)) == LONG);
		Kfree(back);
	}
	Kfree(h);
	Kfree(x);
	Kfree(out);
}

/* Room for a text made as long as it is, as ct_buf_grow takes it */
LOCAL void *kt_grow( void *p, SZ size )
{
	if ( size == 0 ) {
		Kfree(p);
		return NULL;
	}
	return Krealloc(p, (size_t)size);
}

/* The day of the i-th of the many holidays: 28 a month, from 2001/01 */
LOCAL void many_day( INT i, INT *p_y, INT *p_m, INT *p_d )
{
	*p_y = 2001 + i / ( 28 * 12 );
	*p_m = 1 + ( i / 28 ) % 12;
	*p_d = 1 + i % 28;
}

#define MANY_HOL	1000
#define MANY_LINK	600

/* A 休日 text of n lines, each a holiday with a name of its own; NULL without memory (Kfree it) */
LOCAL UB *many_hol_text( INT n, INT *p_len )
{
	CTBUF	b;
	INT	i, y, m, d;
	char	line[64];

	ct_buf_grow(&b, 1024, kt_grow);
	ct_put(&b, "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"休日\">\r\n<document>\r\n<p>\r\n");
	for ( i = 0; i < n; i++ ) {
		many_day(i, &y, &m, &d);
		tm_sprintf((UB *)line, (CONST UB *)"%04d/%02d/%02d\t休日%d<br/>\r\n", y, m, d, i);
		ct_put(&b, line);
	}
	ct_put(&b, "</p>\r\n</document>\r\n</tad>\r\n");
	if ( b.fail ) {
		Kfree(b.p);
		return NULL;
	}
	*p_len = b.n;
	return b.p;
}

/*
 * A month record of n links, each with a long relationship, made in a
 * text that grows (more than 512 KB all told); NULL without memory (Kfree it)
 */
LOCAL UB *many_month( INT y, INT mo, CONST TS_UUID *t, INT n, CONST CTHOL *h, INT nh, INT *p_len )
{
	CTBUF	b, e;
	CTLNK	*l = (CTLNK *)Kmalloc(sizeof(CTLNK) * (size_t)n);
	UB	*els = (UB *)Kmalloc((size_t)n * 2048);
	CTSET	set;
	UB	rel[1024];
	INT	i, k, box[4];
	TS_UUID	v;

	if ( l == NULL || els == NULL ) {
		if ( l != NULL ) Kfree(l);
		if ( els != NULL ) Kfree(els);
		return NULL;
	}
	for ( k = 0; k < 1000; k++ ) rel[k] = (UB)( 'a' + k % 26 );
	rel[1000] = 0;
	set.name = "relationship";
	set.value = rel;
	for ( i = 0; i < n; i++ ) {
		UB	one[1024];
		CTBUF	o;

		KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-000000000100", &v));
		v.b[14] = (UB)( i >> 8 );
		v.b[15] = (UB)i;
		box[0] = 10 + ( i % 4 ) * 180;
		box[1] = CT_GRID_TOP + 10 + ( i / 4 ) % 20 * 25;
		box[2] = box[0] + 150;
		box[3] = box[1] + CT_LINK_H;
		ct_buf(&o, one, sizeof(one));
		ct_link_new(&o, t, &v, box, FALSE);
		ct_buf(&e, els + i * 2048, 2048);
		ct_link_edit(&e, o.p, o.n, &set, 1);
		KT_ASSERT(!o.fail && !e.fail);
		l[i].el = e.p;
		l[i].len = e.n;
		l[i].name = (CONST UB *)"会議";
	}
	ct_buf_grow(&b, 4096, kt_grow);
	(void)ct_month_xml(&b, y, mo, 0, h, nh, l, n);
	Kfree(l);
	Kfree(els);
	if ( b.fail ) {
		Kfree(b.p);
		return NULL;
	}
	*p_len = b.n;
	return b.p;
}

/* 1000 holidays and a month of 600 links: counted first, read whole, written in a text that grows */
LOCAL void test_many( void )
{
	UB	*x, *mx;
	INT	n = 0, mn = 0, k, i, y, m, d, rs = 0;
	CTHOL	*h;
	CTEL	*el;
	TS_UUID	t, u;

	x = many_hol_text(MANY_HOL, &n);
	if ( x == NULL ) KT_SKIP("no memory");
	KT_ASSERT_EQ(ct_hol_text(x, n, NULL, 0, NULL, &rs), MANY_HOL);
	h = (CTHOL *)Kmalloc(sizeof(CTHOL) * MANY_HOL + (size_t)rs);
	KT_ASSERT(h != NULL);
	if ( h == NULL ) {
		Kfree(x);
		return;
	}
	KT_ASSERT_EQ(ct_hol_text(x, n, h, MANY_HOL, (UB *)( h + MANY_HOL ), &rs), MANY_HOL);
	many_day(MANY_HOL - 1, &y, &m, &d);
	KT_ASSERT(str_eq(ct_hol_find(h, MANY_HOL, y, m, d), "休日999"));
	KT_ASSERT(str_eq(ct_hol_find(h, MANY_HOL, 2001, 1, 1), "休日0"));
	Kfree(x);

	/* the month of the first holidays: its 28 named in its cells, and 600 links */
	many_day(0, &y, &m, &d);
	KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-0000000000aa", &t));
	mx = many_month(y, m, &t, MANY_LINK, h, MANY_HOL, &mn);
	KT_ASSERT(mx != NULL);
	if ( mx == NULL ) {
		Kfree(h);
		return;
	}
	tm_printf((UB *)"  month of %d links: %d bytes\n", MANY_LINK, mn);
	KT_ASSERT(mn > 512 * 1024);
	KT_ASSERT_EQ(ct_hol_month(mx, mn, y, m, NULL, 0, NULL, &rs), 28);
	{
		CTHOL	*mh = (CTHOL *)Kmalloc(sizeof(CTHOL) * 28 + (size_t)rs);

		KT_ASSERT(mh != NULL);
		if ( mh != NULL ) {
			KT_ASSERT_EQ(ct_hol_month(mx, mn, y, m, mh, 4, (UB *)( mh + 28 ), &rs), 4);
			Kfree(mh);
		}
	}
	k = ct_links(mx, mn, NULL, 0);
	KT_ASSERT_EQ(k, MANY_LINK);
	el = (CTEL *)Kmalloc(sizeof(CTEL) * (size_t)( k > 0 ? k : 1 ));
	KT_ASSERT(el != NULL);
	if ( el != NULL ) {
		KT_ASSERT_EQ(ct_links(mx, mn, el, k), MANY_LINK);
		for ( i = 0; i < k; i++ ) {
			if ( !ct_target(mx + el[i].at, el[i].len, &u) || ts_uuid_cmp(&u, &t) != 0 ) break;
		}
		KT_ASSERT_EQ(i, MANY_LINK);
		KT_ASSERT_EQ(ct_attr_text(mx + el[k - 1].at, el[k - 1].len, "relationship", NULL, 0), 1000);
		Kfree(el);
	}
	Kfree(mx);
	Kfree(h);
}

/* a month written as TADjs Desktop writes it, and read back */
LOCAL void test_month( void )
{
	UB	*out = (UB *)Kmalloc(OUT_MAX), el[1024];
	CTBUF	b, e;
	CTHOL	h[4], back[4];
	UB	room[256];
	INT	rs = sizeof(room);
	CTLNK	l[2];
	CTEL	links[4];
	TS_UUID	t, v, u;
	INT	box[4] = { 0, 0, 0, 0 }, n;

	if ( out == NULL ) KT_SKIP("no memory");
	knl_memset(h, 0, sizeof(h));
	h[0].y = 2026; h[0].m = 1; h[0].d = 1;
	h[0].name = (CONST UB *)"元日";
	h[1].y = 2026; h[1].m = 1; h[1].d = 12;
	h[1].name = (CONST UB *)"成人の日";
	KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-0000000000aa", &t));
	KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-000000000001", &v));
	ct_buf(&e, el, sizeof(el));
	ct_link_new(&e, &t, &v, box, TRUE);
	l[0].el = e.p;
	l[0].len = e.n;
	l[0].name = (CONST UB *)"2026/01/05";
	ct_buf(&b, out, OUT_MAX);
	KT_ASSERT_ER(ct_month_xml(&b, 2026, 1, 0, h, 2, l, 1), E_OK);
	tm_printf((UB *)"  month record: %d bytes, %08x\n", b.n, fnv(b.p, b.n));
	KT_ASSERT_EQ(b.n, 22148);
	KT_ASSERT_EQ(fnv(b.p, b.n), 0xFA5DF6C3U);
	KT_ASSERT(has(b.p, b.n, "vobjleft=\"116\" vobjtop=\"178\" vobjright=\"226\" vobjbottom=\"196\" height=\"18\""));
	KT_ASSERT(has(b.p, b.n, "<docmemo text=\"holiday\"/>成人の日\n"));

	/* the holidays and the link read back from it */
	n = ct_hol_month(b.p, b.n, 2026, 1, back, 4, room, &rs);
	KT_ASSERT_EQ(n, 2);
	KT_ASSERT(str_eq(ct_hol_find(back, n, 2026, 1, 1), "元日"));
	KT_ASSERT(str_eq(ct_hol_find(back, n, 2026, 1, 12), "成人の日"));
	n = ct_links(b.p, b.n, links, 4);
	KT_ASSERT_EQ(n, 1);
	KT_ASSERT(ct_target(b.p + links[0].at, links[0].len, &u));
	KT_ASSERT_EQ(ts_uuid_cmp(&u, &t), 0);
	KT_ASSERT_EQ(ct_attr_int(b.p + links[0].at, links[0].len, "zIndex", -1), 200);

	/* today's cell, and a second link of the day under the first */
	l[1] = l[0];
	ct_buf(&b, out, OUT_MAX);
	KT_ASSERT_ER(ct_month_xml(&b, 2026, 1, 5, h, 2, l, 2), E_OK);
	KT_ASSERT(has(b.p, b.n, "f_pat=\"133\" l_pat=\"130\" left=\"114\" top=\"158\""));
	KT_ASSERT(has(b.p, b.n, "vobjtop=\"198\" vobjright=\"226\" vobjbottom=\"216\""));

	/* too small a buffer says so */
	ct_buf(&b, out, 1000);
	KT_ASSERT_ER(ct_month_xml(&b, 2026, 1, 0, h, 2, l, 1), E_LIMIT);
	Kfree(out);
}

/* a link written again keeps what it had; a day's gets the calendar's look when it has none */
LOCAL void test_link( void )
{
	static CONST char	in[] = "<link id=\"019d0000-0000-7000-8000-0000000000bb_0.xtad\" vobjleft=\"5\""
				       " vobjtop='6' relationship=\"会議 定例\" applist=\"{&quot;a&quot;:1}\""
				       " zIndex=\"3\" frcol=\"\">2026/01/07</link>";
	UB	out[1024], val[64];
	CTBUF	b;
	CTEL	el[2];
	INT	box[4] = { 10, 20, 110, 38 };

	KT_ASSERT_EQ(ct_links((CONST UB *)in, s_len(in), el, 2), 1);
	KT_ASSERT_EQ(el[0].len, s_len(in));		/* the words and the end tag with it */
	ct_buf(&b, out, sizeof(out));
	ct_link_put(&b, (CONST UB *)in, s_len(in), box, 205, TRUE);
	KT_ASSERT(!b.fail);
	KT_ASSERT(has(b.p, b.n, "vobjleft=\"10\" vobjtop=\"20\""));
	KT_ASSERT(has(b.p, b.n, " relationship=\"会議 定例\" applist=\"{&quot;a&quot;:1}\" zIndex=\"205\""));
	KT_ASSERT(has(b.p, b.n, "frcol=\"#b0c0d0\""));
	KT_ASSERT(has(b.p, b.n, "vobjright=\"110\" vobjbottom=\"38\" height=\"18\" chsz=\"10\""));
	KT_ASSERT(b.p[b.n - 2] == '/' && b.p[b.n - 1] == '>');
	KT_ASSERT_EQ(ct_attr(b.p, b.n, "chcol", val, sizeof(val)), 7);
	KT_ASSERT(str_eq(val, "#000000"));
	KT_ASSERT_EQ(ct_attr(b.p, b.n, "tbcol", val, sizeof(val)), 7);
	KT_ASSERT(str_eq(val, "#e8f4ff"));
	KT_ASSERT_EQ(ct_attr(b.p, b.n, "hidden", val, sizeof(val)), -1);
}

/* a month's link put in the 予定表 object, and a day's text from the template */
LOCAL void test_records( void )
{
	static CONST char	cal[] =
		"<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"予定表\">\n<figure>\n"
		"<link id=\"019b8230-f63a-7985-b69d-20e43d55506c_0.xtad\" vobjleft=\"10\"/>\n</figure>\n</tad>\n";
	static CONST char	tpl[] =
		"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<p>\n<text align=\"center\"/>"
		"<font size=\"21\">YYYY/MM/DD</font>\n</p>\n<p>□TODO YYYY/MM/DD</p>\n</document>\n</tad>\n";
	static CONST char	named[] = "<tad version=\"1.0\" filename=\"年月日実身\" encoding=\"UTF-8\"><document/></tad>";
	UB	out[1024], el[600];
	CTBUF	b, e;
	CTEL	links[4];
	TS_UUID	t, v;
	INT	box[4] = { 10, 90, 160, 115 };

	KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-0000000000cc", &t));
	KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-000000000002", &v));
	ct_buf(&e, el, sizeof(el));
	ct_link_new(&e, &t, &v, box, FALSE);
	KT_ASSERT(has(e.p, e.n, "height=\"25\" chsz=\"14\" frcol=\"#000000\" chcol=\"#000000\" tbcol=\"#ffffff\""));
	ct_buf(&b, out, sizeof(out));
	KT_ASSERT_ER(ct_insert(&b, (CONST UB *)cal, s_len(cal), e.p, e.n), E_OK);
	KT_ASSERT_EQ(ct_links(b.p, b.n, links, 4), 2);
	KT_ASSERT(has(b.p, b.n, "zoomratio=\"1\"/>\n</figure>\n</tad>\n"));

	ct_buf(&b, out, sizeof(out));
	ct_apply_date(&b, (CONST UB *)tpl, s_len(tpl), (CONST UB *)"2026/10/05");
	KT_ASSERT(!has(b.p, b.n, "YYYY"));
	KT_ASSERT(has(b.p, b.n, "<font size=\"21\">2026/10/05</font>"));
	KT_ASSERT(has(b.p, b.n, "□TODO 2026/10/05"));
	ct_buf(&b, out, sizeof(out));
	ct_apply_date(&b, (CONST UB *)named, s_len(named), (CONST UB *)"2026/10/05");
	KT_ASSERT(has(b.p, b.n, "filename=\"2026/10/05\" encoding"));
	ct_buf(&b, out, sizeof(out));
	ct_day_doc(&b, (CONST UB *)"2026/10/06");
	KT_ASSERT(has(b.p, b.n, "<font size=\"20\"/>\n<text align=\"center\"/>\n2026/10/06\n</p>"));
}

/* a link's attributes set, taken off and added, and read as text */
LOCAL void test_edit( void )
{
	static CONST char	in[] = "<link id=\"019d0000-0000-7000-8000-0000000000bb_0.xtad\" vobjleft=\"5\""
				       " relationship=\"会議 &amp; 定例\" chsz=\"10\" hidden=\"false\">2026/01/07</link>";
	CTSET	set[4];
	UB	out[1024], val[64];
	CTBUF	b;

	set[0].name = "chsz";		set[0].value = (CONST UB *)"14";
	set[1].name = "hidden";		set[1].value = NULL;
	set[2].name = "autoopen";	set[2].value = (CONST UB *)"true";
	set[3].name = "applist";	set[3].value = (CONST UB *)"{\"a\":\"<b>\"}";
	ct_buf(&b, out, sizeof(out));
	ct_link_edit(&b, (CONST UB *)in, s_len(in), set, 4);
	KT_ASSERT(!b.fail);
	KT_ASSERT(has(b.p, b.n, " vobjleft=\"5\" relationship=\"会議 &amp; 定例\" chsz=\"14\""));
	KT_ASSERT(!has(b.p, b.n, "hidden"));
	KT_ASSERT(has(b.p, b.n, " autoopen=\"true\" applist=\"{&quot;a&quot;:&quot;&lt;b&gt;&quot;}\"/>"));
	KT_ASSERT(!has(b.p, b.n, "</link>"));

	/* read back as text, the escapes undone */
	KT_ASSERT_EQ(ct_attr_text((CONST UB *)in, s_len(in), "relationship", val, sizeof(val)), 15);
	KT_ASSERT(str_eq(val, "会議 & 定例"));
	KT_ASSERT_EQ(ct_attr_text(b.p, b.n, "applist", val, sizeof(val)), 11);
	KT_ASSERT(str_eq(val, "{\"a\":\"<b>\"}"));
	KT_ASSERT_EQ(ct_attr_text(b.p, b.n, "hidden", val, sizeof(val)), -1);
	KT_ASSERT_EQ(ct_attr_text((CONST UB *)in, s_len(in), "relationship", val, 5), 3);	/* not in a letter */
	KT_ASSERT(str_eq(val, "会"));
	KT_ASSERT(!ct_attr_bool((CONST UB *)in, s_len(in), "hidden", TRUE));
	KT_ASSERT(ct_attr_bool(b.p, b.n, "autoopen", FALSE));
	KT_ASSERT(ct_attr_bool(b.p, b.n, "pictdisp", TRUE));
}

/* a link sized: closed or open by its height; a box kept inside the month */
LOCAL void test_box( void )
{
	INT	b1[4] = { 700, 50, 850, 75 }, b2[4] = { -5, 590, 145, 615 }, b3[4] = { 10, 100, 900, 800 };

	/* the letters, a quarter more and two; closed within eight above that */
	KT_ASSERT_EQ(ct_band_h(14), 19);
	KT_ASSERT_EQ(ct_band_h(0), 19);
	KT_ASSERT_EQ(ct_band_h(10), 14);
	KT_ASSERT_EQ(ct_snap_h(14, 25), 19);
	KT_ASSERT_EQ(ct_snap_h(14, 27), 19);
	KT_ASSERT_EQ(ct_snap_h(14, 28), 28);
	KT_ASSERT_EQ(ct_snap_h(10, 12), 14);
	ct_fit_box(b1);
	KT_ASSERT(b1[0] == 650 && b1[1] == 70 && b1[2] == 800 && b1[3] == 95);
	ct_fit_box(b2);
	KT_ASSERT(b2[0] == 0 && b2[1] == 575 && b2[2] == 150 && b2[3] == 600);
	ct_fit_box(b3);
	KT_ASSERT(b3[0] == 0 && b3[1] == CT_GRID_TOP && b3[2] == 800 && b3[3] == 600);
}

/* what is taken, as the figure it goes to the tray as, and read back from it */
LOCAL void test_frag( void )
{
	static CONST char	a[] = "<link id=\"019d0000-0000-7000-8000-0000000000aa_0.xtad\" vobjleft=\"1\" vobjtop=\"80\""
				      " vobjright=\"151\" vobjbottom=\"105\">2026/01/05</link>";
	static CONST char	c[] = "<link id=\"019d0000-0000-7000-8000-0000000000cc_0.xtad\" chsz=\"10\"/>";
	UB	out[1024];
	CTBUF	b;
	CTLNK	l[2];
	CTEL	el[4];
	TS_UUID	u, t;

	l[0].el = (CONST UB *)a;
	l[0].len = s_len(a);
	l[0].name = (CONST UB *)"2026/01/05";
	l[1].el = (CONST UB *)c;
	l[1].len = s_len(c);
	l[1].name = (CONST UB *)"会議";
	ct_buf(&b, out, sizeof(out));
	KT_ASSERT_ER(ct_frag(&b, l, 2), E_OK);
	KT_ASSERT(has(b.p, b.n, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<figure>\n<link "));
	KT_ASSERT(has(b.p, b.n, "</figure>\n</tad>\n"));
	KT_ASSERT_EQ(ct_links(b.p, b.n, el, 4), 2);
	KT_ASSERT_EQ(ct_attr_int(b.p + el[0].at, el[0].len, "vobjtop", -1), 80);
	KT_ASSERT(ct_target(b.p + el[1].at, el[1].len, &u));
	KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-0000000000cc", &t));
	KT_ASSERT_EQ(ts_uuid_cmp(&u, &t), 0);
	ct_buf(&b, out, 40);
	KT_ASSERT_ER(ct_frag(&b, l, 2), E_LIMIT);
}

/* an applist: the program the object opens with kept to and let go, its entries listed; a colour of metadata */
LOCAL void test_apps( void )
{
	static CONST char	apps[] = "{\"basic-text-editor\":{\"name\":\"基本文章編集\",\"defaultOpen\":true},"
					 "\"basic-figure-editor\":{\"name\":\"基本図形編集\",\"defaultOpen\":false}}";
	static CONST char	none[] = "{\"x\":{\"name\":\"X\"}}";
	static CONST char	meta[] = "{\"name\":\"予定表\",\"window\":{\"width\":800,\"backgroundColor\":\"#dedede\"}}";
	UB	out[512], back[512], ids[4][CT_APP_ID], names[4][CT_APP_NAME];
	CTBUF	b, c;

	KT_ASSERT(!ct_app_locked((CONST UB *)apps, s_len(apps)));
	ct_buf(&b, out, sizeof(out));
	KT_ASSERT_ER(ct_app_lock(&b, (CONST UB *)apps, s_len(apps), TRUE), E_OK);
	KT_ASSERT(has(b.p, b.n, "\"defaultOpen\":true,\"defaultOpenLock\":true},\"basic-figure-editor\""));
	KT_ASSERT(ct_app_locked(b.p, b.n));
	ct_buf(&c, back, sizeof(back));
	KT_ASSERT_ER(ct_app_lock(&c, b.p, b.n, FALSE), E_OK);
	KT_ASSERT(has(c.p, c.n, "\"defaultOpenLock\":false}"));
	KT_ASSERT_EQ(c.n, b.n + 1);
	KT_ASSERT(!ct_app_locked(c.p, c.n));
	ct_buf(&b, out, sizeof(out));
	KT_ASSERT_ER(ct_app_lock(&b, (CONST UB *)none, s_len(none), TRUE), E_NOEXS);

	KT_ASSERT_EQ(ct_app_list((CONST UB *)apps, s_len(apps), ids, names, 4), 2);
	KT_ASSERT(str_eq(ids[0], "basic-text-editor"));
	KT_ASSERT(str_eq(names[0], "基本文章編集"));
	KT_ASSERT(str_eq(ids[1], "basic-figure-editor"));
	KT_ASSERT_EQ(ct_app_list((CONST UB *)apps, s_len(apps), ids, names, 1), 1);

	KT_ASSERT_EQ(ct_json_colour((CONST UB *)meta, s_len(meta), "window", "backgroundColor", 0), 0xDEDEDEU);
	KT_ASSERT_EQ(ct_json_colour((CONST UB *)meta, s_len(meta), "window", "foreground", 7), 7U);
	KT_ASSERT_EQ(ct_json_colour((CONST UB *)none, s_len(none), "window", "backgroundColor", 9), 9U);
}

/* ---------------------------------------------------------------- the program on a 予定表 */

#define CAL_SAMPLE	"019d6f00-1a2b-7c3d-8e4f-a1b2c3d4e5f6"	/* the 予定表 of the samples (etc/xtad) */
#define CAL_LOG_MAX	( 64 * 1024 )

LOCAL UB	*cal_log;

/* What the console says after pos, up to tries tenths of a second, until it says w; the line's rest */
LOCAL BOOL cal_wait( UD pos, CONST char *w, char *line, INT max )
{
	INT	i, n, k, at, m = s_len(w);
	UD	p;

	for ( i = 0; i < 150; i++ ) {
		p = pos;
		n = tm_log_read(&p, cal_log, CAL_LOG_MAX - 1);
		if ( n < 0 ) n = 0;
		for ( at = 0; at + m <= n; at++ ) {
			for ( k = 0; k < m && cal_log[at + k] == (UB)w[k]; k++ ) ;
			if ( k < m ) continue;
			at += m;
			for ( k = 0; line != NULL && k < max - 1 && at + k < n && cal_log[at + k] != '\n'; k++ ) {
				line[k] = (char)cal_log[at + k];
			}
			if ( line != NULL ) line[k] = 0;
			return TRUE;
		}
		tk_dly_tsk(100);
	}
	return FALSE;
}

LOCAL UD cal_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, cal_log, CAL_LOG_MAX) > 0 ) ;
	return pos;
}

/* The program started on the object, until it says it is ready: what it said after "ready " */
LOCAL ID cal_start( CONST TS_UUID *obj, char *ready, INT max )
{
	TS_UUID	prog, pu;
	T_OBCRE	c;
	UD	pos = cal_now();
	ID	pid;

	if ( ts_str_to_uuid(SYSDEF_PROG_CALENDAR, &prog) < E_OK ) return E_SYS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = obj;
	c.argsz = sizeof(*obj);
	if ( ob_cre_obj(&c, &pu) < E_OK ) return E_OBJ;
	pid = knl_prc_of_uuid(&pu);
	if ( pid <= 0 || !cal_wait(pos, "calendar: ready ", ready, max) ) return E_TMOUT;
	return pid;
}

LOCAL void cal_stop( ID pid )
{
	T_PSTS	ps;

	(void)ts_ter_prc(pid, TS_ABORT_TERM);
	(void)ts_wai_prc(pid, &ps, 5000);
}

/* Every occurrence of w taken out of a record of n bytes: the new length */
LOCAL INT cut_all( UB *s, INT n, CONST char *w )
{
	INT	m = s_len(w), i = 0, k;

	while ( i + m <= n ) {
		for ( k = 0; k < m && s[i + k] == (UB)w[k]; k++ ) ;
		if ( k < m ) {
			i++;
			continue;
		}
		knl_memcpy(s + i, s + i + m, n - i - m);
		n -= m;
	}
	return n;
}

/* The object the link with that relationship points at in a record */
LOCAL BOOL link_with( CONST UB *x, INT n, CONST char *rel, TS_UUID *p_u )
{
	CTEL	el[16];
	UB	r[64];
	INT	k = ct_links(x, n, el, 16), i;

	for ( i = 0; i < k; i++ ) {
		INT	l = ct_attr_text(x + el[i].at, el[i].len, "relationship", r, sizeof(r));

		if ( l > 0 && str_eq(r, rel) && ct_target(x + el[i].at, el[i].len, p_u) ) return TRUE;
	}
	return FALSE;
}

/*
 * A 予定表 as a system before wrote it, its links to the 休日 object and
 * the template without a relationship: the program finds them by their
 * names and gives the links the words 休日 and 年月日実身; the 休日
 * object renamed afterwards is found all the same, by its link.
 */
LOCAL void test_relation( void )
{
	TS_UUID	src, cal, hol, tpl;
	UB	*x;
	SZ	size = 0;
	INT	n;
	char	first[160], again[160];
	ID	pid;

	cal_log = (UB *)Kmalloc(CAL_LOG_MAX);
	KT_ASSERT(cal_log != NULL);
	if ( cal_log == NULL ) return;
	KT_ASSERT_ER(ts_str_to_uuid(CAL_SAMPLE, &src), E_OK);
	/* the person's, as the desktop makes a copy, for the program to write it */
	knl_ob_make_for_person(TRUE);
	KT_ASSERT_ER(knl_obj_copy(&src, (CONST UB *)"KT予定表", TRUE, &cal), E_OK);
	knl_ob_make_for_person(FALSE);
	x = knl_obj_record(&cal, 0, &size);
	KT_ASSERT(x != NULL);
	if ( x == NULL ) {
		Kfree(cal_log);
		return;
	}
	n = cut_all(x, (INT)size, " relationship=\"休日\"");
	n = cut_all(x, n, " relationship=\"年月日実身\"");
	KT_ASSERT(!has(x, n, "relationship=\"休日\""));
	KT_ASSERT_ER(knl_obj_record_put(&cal, 0, OB_RT_TAD, 0, x, (SZ)n), E_OK);
	Kfree(x);

	pid = cal_start(&cal, first, sizeof(first));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) cal_stop(pid);
	tm_printf((UB *)"  as written before: ready %s\n", first);
	KT_ASSERT(cal_wait(0, "calendar: relationship given", NULL, 0));
	KT_ASSERT(has((CONST UB *)first, s_len(first), " template") && !has((CONST UB *)first, s_len(first), "holidays 0"));
	x = knl_obj_record(&cal, 0, &size);
	KT_ASSERT(x != NULL && link_with(x, (INT)size, "休日", &hol) && link_with(x, (INT)size, "年月日実身", &tpl));
	if ( x != NULL ) Kfree(x);

	/* the 休日 object and the template renamed: found by the links' relationships */
	KT_ASSERT_ER(knl_obj_rename(&hol, (CONST UB *)"KTやすみ"), E_OK);
	KT_ASSERT_ER(knl_obj_rename(&tpl, (CONST UB *)"KT日の原紙"), E_OK);
	pid = cal_start(&cal, again, sizeof(again));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) cal_stop(pid);
	tm_printf((UB *)"  renamed: ready %s\n", again);
	KT_ASSERT(has((CONST UB *)again, s_len(again), " template") && !has((CONST UB *)again, s_len(again), "holidays 0"));

	(void)ob_del_obj(&hol);
	(void)ob_del_obj(&tpl);
	(void)ob_del_obj(&cal);
	Kfree(cal_log);
}

/*
 * The program on a 予定表 whose 休日 object names 1000 holidays and whose
 * month shown first (today's) has an object of 600 links: it reads every
 * one of them, more than its tables once held
 */
LOCAL void test_many_program( void )
{
	TS_UUID	src, cal, hol, tpl, mon, v;
	UB	*x, *hx = NULL, *mx = NULL, one[1024], mname[8];
	SZ	size = 0;
	INT	hn = 0, mn = 0, y = 0, m = 0, k, box[4] = { 10, 400, 160, 400 + CT_LINK_H };
	CTBUF	e, b;
	CTHOL	none;
	char	line[160], ready[160], want[64];
	UD	pos;
	ID	pid;
	BOOL	ok;

	cal_log = (UB *)Kmalloc(CAL_LOG_MAX);
	KT_ASSERT(cal_log != NULL);
	if ( cal_log == NULL ) return;
	KT_ASSERT_ER(ts_str_to_uuid(CAL_SAMPLE, &src), E_OK);
	knl_ob_make_for_person(TRUE);
	KT_ASSERT_ER(knl_obj_copy(&src, (CONST UB *)"KT予定表多数", TRUE, &cal), E_OK);
	knl_ob_make_for_person(FALSE);
	x = knl_obj_record(&cal, 0, &size);
	ok = (BOOL)( x != NULL && link_with(x, (INT)size, "休日", &hol) && link_with(x, (INT)size, "年月日実身", &tpl) );
	KT_ASSERT(ok);
	if ( !ok ) {
		if ( x != NULL ) Kfree(x);
		(void)ob_del_obj(&cal);
		Kfree(cal_log);
		return;
	}

	/* the month it shows first, as it says */
	pos = cal_now();
	pid = cal_start(&cal, ready, sizeof(ready));
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) cal_stop(pid);
	KT_ASSERT(cal_wait(pos, "calendar: month ", line, sizeof(line)));
	for ( k = 0; k < 7 && line[k] != 0; k++ ) mname[k] = (UB)line[k];
	mname[k] = 0;
	KT_ASSERT(ct_is_month(mname, &y, &m));

	/* 1000 holidays, and the month of 600 links to the 休日 object put in the 予定表 */
	hx = many_hol_text(MANY_HOL, &hn);
	knl_memset(&none, 0, sizeof(none));
	mx = ( y > 0 ) ? many_month(y, m, &hol, MANY_LINK, &none, 0, &mn) : NULL;
	KT_ASSERT(hx != NULL && mx != NULL);
	if ( hx != NULL && mx != NULL ) {
		KT_ASSERT_ER(knl_obj_record_put(&hol, 0, OB_RT_TAD, 0, hx, (SZ)hn), E_OK);
		knl_ob_make_for_person(TRUE);
		KT_ASSERT_ER(knl_obj_copy(&hol, mname, FALSE, &mon), E_OK);
		knl_ob_make_for_person(FALSE);
		KT_ASSERT_ER(knl_obj_record_put(&mon, 0, OB_RT_TAD, 0, mx, (SZ)mn), E_OK);
		KT_ASSERT(ct_uuid_parse((CONST UB *)"019d0000-0000-7000-8000-0000000003ff", &v));
		ct_buf(&e, one, sizeof(one));
		ct_link_new(&e, &mon, &v, box, FALSE);
		ct_buf_grow(&b, (INT)size + 2048, kt_grow);
		KT_ASSERT(!e.fail && ct_insert(&b, x, (INT)size, e.p, e.n) >= E_OK && !b.fail);
		if ( !b.fail ) KT_ASSERT_ER(knl_obj_record_put(&cal, 0, OB_RT_TAD, 0, b.p, (SZ)b.n), E_OK);
		if ( b.p != NULL ) Kfree(b.p);

		pos = cal_now();
		pid = cal_start(&cal, ready, sizeof(ready));
		KT_ASSERT(pid > 0);
		if ( pid > 0 ) cal_stop(pid);
		tm_printf((UB *)"  many: ready %s\n", ready);
		KT_ASSERT(has((CONST UB *)ready, s_len(ready), "holidays 1000"));
		tm_sprintf((UB *)want, (CONST UB *)"calendar: month %s links %d", mname, MANY_LINK);
		KT_ASSERT(cal_wait(pos, want, NULL, 0));
		(void)ob_del_obj(&mon);
	}
	if ( hx != NULL ) Kfree(hx);
	if ( mx != NULL ) Kfree(mx);
	Kfree(x);
	(void)ob_del_obj(&hol);
	(void)ob_del_obj(&tpl);
	(void)ob_del_obj(&cal);
	Kfree(cal_log);
}

EXPORT void ktest_cal( void )
{
	tm_printf((UB *)"\n[cal] 予定表 (design 11.10)\n");
	KT_RUN(test_dates);
	KT_RUN(test_holidays);
	KT_RUN(test_holiday_long);
	KT_RUN(test_many);
	KT_RUN(test_month);
	KT_RUN(test_link);
	KT_RUN(test_records);
	KT_RUN(test_edit);
	KT_RUN(test_box);
	KT_RUN(test_frag);
	KT_RUN(test_apps);
	KT_RUN_SCREEN(test_relation);
	KT_RUN_SCREEN(test_many_program);
}
