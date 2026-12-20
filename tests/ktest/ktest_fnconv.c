/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_fnconv.c
 *	文字種の変換 (application/fnconv), the function of 〈機能〉 that the
 *	system gives as its example (docs/design/10-display.md 10.11.4,
 *	11-desktop.md 11.34.4): what it does to the content, without the
 *	menu and the call. Group fncv (KTONLY=fncv).
 *
 *	- letters: fc_zen2han makes the full-width letters and digits of an
 *	  element's text half-width, in the range of characters asked
 *	  alone, and leaves the tags, their attributes and the rest as they
 *	  are; fc_count counts the characters of the text.
 *	- doc: a document opened in 基本文章編集. Characters of its first
 *	  paragraph selected (SHC_QS_RANGE); fc_convert reads them from the
 *	  content and asks for the change through the queue (SHC_Q_REPLACE,
 *	  SHC_QF_ELEM): the selected full-width letters are half-width, the
 *	  one before the range and the other paragraph are not. 取消
 *	  (SHC_Q_UNDO) takes the change back. With nothing selected it is
 *	  E_OBJ; with no queue E_NOSPT.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/wm.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/shc.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/fnconv/fc.h"

#define LOG_MAX		( 128 * 1024 )

LOCAL UB	*logb;
LOCAL BOOL	desk;
LOCAL BOOL	up;

LOCAL CONST char doc_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n"
	"<text lang=\"0\" bpat=\"0\"/>\n"
	"<p>\nＡＢＣ１２３ｘｙｚ\n</p>\n"
	"<p>\nＦＵＬＬ\n</p>\n"
	"</document>\n</tad>\n";

LOCAL INT same_bytes( CONST void *a, CONST void *b, INT n )
{
	CONST UB	*x = (CONST UB *)a, *y = (CONST UB *)b;
	INT		i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return 1;
	}
	return 0;
}

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL INT find( CONST UB *s, INT n, CONST char *w, INT from )
{
	INT	i, k, wl = s_len(w);

	for ( i = from; i + wl <= n; i++ ) {
		for ( k = 0; k < wl && s[i + k] == (UB)w[k]; k++ ) ;
		if ( k == wl ) return i;
	}
	return -1;
}

LOCAL INT log_from( UD pos, UB *buf, INT max )
{
	INT	n = 0, k;

	while ( n < max && ( k = tm_log_read(&pos, buf + n, max - n) ) > 0 ) n += k;
	return n;
}

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, logb, LOG_MAX) > 0 ) ;
	return pos;
}

LOCAL BOOL wait_for( UD pos, CONST char *w, INT tries )
{
	INT	i, n;

	for ( i = 0; i < tries; i++ ) {
		n = log_from(pos, logb, LOG_MAX);
		if ( find(logb, n, w, 0) >= 0 ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* ---------------------------------------------------------------- the letters */

/* in changed in [from, to) to want, n letters */
LOCAL void conv_is( CONST char *in, UW from, UW to, CONST char *want, INT n )
{
	UB	out[256];
	SZ	olen = 0;
	INT	ch;

	ch = fc_zen2han((CONST UB *)in, s_len(in), from, to, out, &olen);
	out[olen] = 0;
	if ( ch != n || olen != s_len(want) || same_bytes(out, want, (INT)olen) != 0 ) {
		tm_printf((UB *)"  \"%s\" %u..%u: \"%s\" (%d), not \"%s\" (%d)\n", in, from, to, out, ch, want, n);
	}
	KT_ASSERT_EQ(ch, n);
	KT_ASSERT_EQ((INT)olen, s_len(want));
	KT_ASSERT(same_bytes(out, want, (INT)olen) == 0);
}

LOCAL void test_letters( void )
{
	conv_is("<p>\nＡＢＣ１２３あいう\n</p>", 0, 0, "<p>\nABC123あいう\n</p>", 6);
	conv_is("<p>ａｚＡＺ０９</p>", 0, 0, "<p>azAZ09</p>", 6);
	/* the range: from the third character (Ｂ, after the newline and Ａ) to before the fifth */
	conv_is("<p>\nＡＢＣ１２\n</p>", 2, 4, "<p>\nＡBC１２\n</p>", 2);
	conv_is("<p>\nＡＢＣ\n</p>", 3, 0, "<p>\nＡＢC\n</p>", 1);
	/* the tags and their values are not text: ＡＢ in an attribute stays, a > in a value too */
	conv_is("<p><font face=\"ＡＢ>\"/>Ｘ</p>", 0, 0, "<p><font face=\"ＡＢ>\"/>X</p>", 1);
	/* an entity is one character */
	conv_is("<p>&amp;ＡＢ</p>", 1, 2, "<p>&amp;AＢ</p>", 1);
	/* other full-width letters, half-width kana and the like stay */
	conv_is("<p>！＠［ｶﾅ　</p>", 0, 0, "<p>！＠［ｶﾅ　</p>", 0);
	KT_ASSERT_EQ(fc_count((CONST UB *)"<p>\nab&amp;Ｃ\n</p>", 19), 4);
	KT_ASSERT_EQ(fc_count((CONST UB *)"<p>あい</p><p>う</p>", s_len("<p>あい</p><p>う</p>")), 3);
}

/* ---------------------------------------------------------------- links among the letters */

#define NO_OBJ	"00000000-0000-0000-0000-0000000000aa_0.xtad"

LOCAL UB	lk_seen[256];
LOCAL INT	lk_n;

LOCAL void lk_put( void *arg, CONST UB *link, SZ len )
{
	(void)arg;
	(void)link;
	(void)len;
	lk_n++;
}

LOCAL void cp_put( void *arg, UW cp )
{
	INT	*at = (INT *)arg;

	if ( *at < (INT)sizeof(lk_seen) - 1 && cp < 0x80 ) lk_seen[(*at)++] = (UB)cp;
	lk_seen[*at] = 0;
}

/*
 * A link is one character: the change passes it whole, what it holds
 * too; counting counts the letters of its name (here its own, the object
 * it names not being there); a selection of links alone has no other
 * letters
 */
LOCAL void test_link_letters( void )
{
	static CONST char	l1[] = "<p>Ａ<link id=\"" NO_OBJ "\" name=\"Ｂ\"/>Ｃ</p>";
	static CONST char	l2[] = "<p><link id=\"" NO_OBJ "\">ＸＹ</link>Ｚ</p>";
	static CONST char	l3[] = "<p>\n<link id=\"" NO_OBJ "\" name=\"nm\"/>\n</p>";
	TS_UUID	u, want;
	INT	at = 0;

	conv_is(l1, 0, 0, "<p>A<link id=\"" NO_OBJ "\" name=\"Ｂ\"/>C</p>", 2);
	/* the link is the second character: from it to before the third changes nothing */
	conv_is(l1, 1, 2, l1, 0);
	conv_is(l1, 2, 0, "<p>Ａ<link id=\"" NO_OBJ "\" name=\"Ｂ\"/>C</p>", 1);
	conv_is(l2, 0, 0, "<p><link id=\"" NO_OBJ "\">ＸＹ</link>Z</p>", 1);
	/* Ａ, the link's own name Ｂ, Ｃ */
	KT_ASSERT_EQ(fc_count((CONST UB *)l1, s_len(l1)), 3);
	/* its name, ＸＹ, and Ｚ */
	KT_ASSERT_EQ(fc_count((CONST UB *)l2, s_len(l2)), 3);
	/* the characters as the header counts them: the newline (0), the link (1), the newline (2) */
	lk_n = 0;
	KT_ASSERT_EQ(tf_links((CONST UB *)l3, s_len(l3), 0, 0, lk_put, NULL), 0);
	KT_ASSERT_EQ(lk_n, 1);
	lk_n = 0;
	KT_ASSERT_EQ(tf_links((CONST UB *)l1, s_len(l1), 1, 2, lk_put, NULL), 0);
	KT_ASSERT_EQ(lk_n, 1);
	lk_n = 0;
	KT_ASSERT_EQ(tf_links((CONST UB *)l1, s_len(l1), 0, 2, lk_put, NULL), 1);
	KT_ASSERT_EQ(lk_n, 1);
	KT_ASSERT_EQ(tf_chars((CONST UB *)l3, s_len(l3), 0, 0, TF_C_NAMES, cp_put, &at), 2);
	KT_ASSERT(same_bytes(lk_seen, "nm", 3) == 0);
	KT_ASSERT(tf_link_obj((CONST UB *)l1 + 6, s_len(l1) - 6, &u));
	(void)ts_str_to_uuid("00000000-0000-0000-0000-0000000000aa", &want);
	KT_ASSERT(ts_uuid_cmp(&u, &want) == 0);
}

/* ---------------------------------------------------------------- a document */

LOCAL ER make_as( CONST char *name, CONST char *app, CONST char *xml, TS_UUID *u );

LOCAL ER make( CONST char *name, TS_UUID *u )
{
	return make_as(name, "basic-text-editor", doc_xml, u);
}

LOCAL ER make_as( CONST char *name, CONST char *app, CONST char *xml, TS_UUID *u )
{
	char	json[320];
	T_OBCRE	c;
	TS_UUID	cab0;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\",\"applist\":{\"%s\":{\"name\":\"x\",\"defaultOpen\":true}},"
		   "\"window\":{\"pos\":{\"x\":300,\"y\":100},\"width\":480,\"height\":360}}", name, app);
	(void)ts_str_to_uuid(SYSDEF_CABINET, &cab0);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	c.near = cab0;
	er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(u, OB_OP_ALL);
	if ( k <= 0 ) return E_NOEXS;
	er = ob_apd_rec(k, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, xml, s_len(xml), &asz);
	ob_cls_obj(k);
	return er;
}

/* Record 0 of u in buf (max bytes, ending in 0): its bytes, or an error */
LOCAL INT rec_read( CONST TS_UUID *u, UB *buf, INT max )
{
	SZ	got = 0;
	ID	k = ob_opn_obj(u, OB_OP_READ);
	ER	er;

	if ( k <= 0 ) return ( k < 0 ) ? k : E_NOEXS;
	er = ob_rea_rec(k, 0, 0, buf, max - 1, &got);
	ob_cls_obj(k);
	if ( er < E_OK ) return er;
	if ( got > (SZ)max - 1 ) got = max - 1;
	buf[got] = 0;
	return (INT)got;
}

LOCAL ER rec_write( CONST TS_UUID *u, CONST char *xml )
{
	ID	k = ob_opn_obj(u, OB_OP_ALL);
	ER	er;

	if ( k <= 0 ) return ( k < 0 ) ? k : E_NOEXS;
	er = ob_rpl_rec(k, 0, xml, s_len(xml));
	ob_cls_obj(k);
	return er;
}

LOCAL INT window_showing( CONST TS_UUID *u, TS_UUID *win )
{
	TS_UUID	*list;
	char	us[40], want[64];
	UB	j[512];
	INT	cnt, i, p, wid = -1;
	SZ	asz = 0;
	D	d = 0;
	ID	kw;

	ts_uuid_to_str(u, us, sizeof(us));
	tm_sprintf((UB *)want, (UB *)"\"shows\":\"%s\"", us);
	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return -1;
	for ( i = 0; i < cnt && wid < 0; i++ ) {
		kw = ob_opn_obj(&list[i], OB_OP_ATRRD);
		if ( kw <= 0 ) continue;
		if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK && find(j, (INT)asz, want, 0) >= 0 ) {
			p = knl_oj_path(j, (INT)asz, "tessronos", "window");
			p = ( p >= 0 ) ? knl_oj_member(j, (INT)asz, p, "number") : -1;
			if ( p >= 0 && knl_oj_num(j, (INT)asz, p, &d) ) {
				wid = (INT)d;
				*win = list[i];
			}
		}
		ob_cls_obj(kw);
	}
	if ( list != NULL ) Kfree(list);
	return wid;
}

LOCAL ER ask_open( CONST TS_UUID *u )
{
	TS_UUID	d, reply;
	T_DTREQ	rq;
	T_DTANS	an;
	T_OBCRE	c;
	SZ	asz = 0;
	ID	k, ka;
	INT	i;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 13;
	rq.target = *u;
	rq.recno = -1;
	rq.reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	for ( i = 0; er >= E_OK && i < 150; i++ ) {
		if ( ob_rea_rec(ka, 0, 0, &an, sizeof(an), &asz) >= E_OK && asz == (SZ)sizeof(an) && an.seq == rq.seq ) {
			er = an.er;
			break;
		}
		tk_dly_tsk(20);
	}
	if ( i >= 150 ) er = E_TMOUT;
	if ( ka > 0 ) ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/* The content as one document, in memory of its own ending in 0; NULL none */
LOCAL UB *text_of( T_SHCRD *rd, SZ *p_len )
{
	SZ	need = 0;
	UB	*b;

	*p_len = 0;
	(void)shc_snap(rd);
	if ( shc_text(rd, 0, NULL, 0, &need) < E_OK && need <= 0 ) return NULL;
	b = (UB *)Kmalloc(need + 1);
	if ( b == NULL ) return NULL;
	if ( shc_text(rd, 0, b, need + 1, p_len) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	b[*p_len] = 0;
	return b;
}

/* Whether the content has w now, and not nw (NULL: not looked for) */
LOCAL BOOL holds( T_SHCRD *rd, CONST char *w, CONST char *nw )
{
	UB	*all;
	SZ	na = 0;
	BOOL	yes;

	all = text_of(rd, &na);
	if ( all == NULL ) return FALSE;
	yes = (BOOL)( find(all, (INT)na, w, 0) >= 0 && ( nw == NULL || find(all, (INT)na, nw, 0) < 0 ) );
	if ( !yes ) tm_printf((UB *)"  the content: %s\n", all);
	Kfree(all);
	return yes;
}

LOCAL INT steps;

LOCAL BOOL stepped( void *arg, INT done, INT total )
{
	(void)arg;
	(void)done;
	(void)total;
	steps++;
	return TRUE;
}

LOCAL void test_setup( void )
{
	UD	pos;
	TS_UUID	d;
	INT	i;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) {
		up = TRUE;
	} else {
		pos = log_now();
		KT_ASSERT_ER(dt_start(), E_OK);
		up = desk = wait_for(pos, "TessronOS desktop: start", 100);
		for ( i = 0; up && i < 50 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
		/* the windows the start opens by itself come up in front of what is opened before them */
		if ( up ) KT_ASSERT(kt_desk_settled());
	}
	KT_ASSERT(up);
}

LOCAL void test_doc( void )
{
	static CONST char name[] = "KT文字種の変換";
	T_SHCQSEL	sel;
	T_SHCANS	ans;
	TS_UUID		obj, win;
	T_SHCRD		*rd = NULL;
	T_SHCRQ		*rq = NULL;
	UW		ids[8];
	char		w[96];
	UD		pos;
	INT		wid = -1, n, i, changed = 0;
	BOOL		made = FALSE;

	if ( !up ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make(name, &obj), E_OK);
	made = TRUE;
	pos = log_now();
	KT_ASSERT_ER(ask_open(&obj), E_OK);
	tm_sprintf((UB *)w, (UB *)"document: opened %s ", name);
	KT_ASSERT(wait_for(pos, w, 300));
	KT_ASSERT(wait_for(pos, "document: content object shown", 50));
	for ( i = 0; i < 30 && wid <= 0; i++ ) {
		wid = window_showing(&obj, &win);
		if ( wid <= 0 ) tk_dly_tsk(100);
	}
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) goto out;
	KT_ASSERT_ER(shc_open(&win, &rd), E_OK);
	if ( rd == NULL ) goto out;
	KT_ASSERT_ER(shc_snap(rd), E_OK);

	/* no queue: it asks nothing */
	KT_ASSERT_ER(fc_convert(rd, NULL, NULL, NULL, &changed), E_NOSPT);
	KT_ASSERT_ER(shc_req_open(rd, &rq), E_OK);
	if ( rq == NULL ) goto out;

	/* nothing selected */
	KT_ASSERT_ER(shc_req_do(rq, SHC_Q_SELECT, 0, 0, 0, SHC_QS_ONLY, NULL, 0, &ans, 5000), E_OK);
	KT_ASSERT_ER(fc_convert(rd, rq, NULL, NULL, &changed), E_OBJ);

	/* the first paragraph from Ｂ (after its newline and Ａ) to its end */
	(void)shc_snap(rd);
	/* the text's setting and the two paragraphs: glue is not an element found */
	n = shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, 8);
	tm_printf((UB *)"  %d elements\n", n);
	KT_ASSERT(n >= 2);
	if ( n < 2 ) goto out;
	for ( i = 0; i < n && shc_elem(rd, ids[i])->kind != SHC_K_TEXT; i++ ) ;
	KT_ASSERT(i < n);
	if ( i >= n ) goto out;
	knl_memset(&sel, 0, sizeof(sel));
	sel.from = 2;
	sel.end = 0;
	KT_ASSERT_ER(shc_req_do(rq, SHC_Q_SELECT, 0, 0, ids[i], SHC_QS_RANGE, &sel, sizeof(sel), &ans, 5000), E_OK);
	(void)shc_snap(rd);
	tm_printf((UB *)"  selected %u, characters %u..%u\n", shc_head(rd)->nsel, shc_head(rd)->selfrom, shc_head(rd)->selto);
	KT_ASSERT_EQ(shc_head(rd)->nsel, 1);
	KT_ASSERT_EQ(shc_head(rd)->selfrom, 2);
	steps = 0;
	KT_ASSERT_ER(fc_convert(rd, rq, stepped, NULL, &changed), E_OK);
	tm_printf((UB *)"  changed %d, %d steps\n", changed, steps);
	KT_ASSERT_EQ(changed, 8);
	KT_ASSERT(steps >= 2);
	KT_ASSERT(holds(rd, "ＡBC123xyz", NULL));
	KT_ASSERT(holds(rd, "ＦＵＬＬ", "ＡＢＣ"));

	/* 取消: as it was */
	KT_ASSERT_ER(shc_req_do(rq, SHC_Q_UNDO, 0, 0, 0, 0, NULL, 0, &ans, 5000), E_OK);
	KT_ASSERT(holds(rd, "ＡＢＣ１２３ｘｙｚ", "BC123"));

out:
	if ( rq != NULL ) shc_req_close(rq);
	if ( rd != NULL ) shc_close(rd);
	if ( wid > 0 ) {
		pos = log_now();
		(void)ob_del_obj(&win);
		(void)wait_for(pos, "document: closed", 100);
	}
	if ( made ) (void)ob_del_obj(&obj);
}

/* ---------------------------------------------------------------- what a call works on */

LOCAL CONST char tgt_xml[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n"
	"<text lang=\"0\" bpat=\"0\"/>\n"
	"<p>\nＡＢ\n</p>\n"
	"</document>\n</tad>\n";

/* The element of the first paragraph of rd (shc_snap made): 0 none */
LOCAL UW para_of( T_SHCRD *rd )
{
	UW	ids[8];
	INT	n, i;

	(void)shc_snap(rd);
	n = shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, 8);
	for ( i = 0; i < n && i < 8; i++ ) {
		if ( shc_elem(rd, ids[i])->kind == SHC_K_TEXT ) return ids[i];
	}
	return 0;
}

/* Characters from..end of the first paragraph of rd selected through rq: TRUE done */
LOCAL BOOL select_range( T_SHCRD *rd, T_SHCRQ *rq, UW from, UW end )
{
	T_SHCQSEL	sel;
	T_SHCANS	ans;
	UW		p = para_of(rd);

	knl_memset(&sel, 0, sizeof(sel));
	sel.from = from;
	sel.end = end;
	if ( p == 0 || shc_req_do(rq, SHC_Q_SELECT, 0, 0, p, SHC_QS_RANGE, &sel, sizeof(sel), &ans, 5000) < E_OK ) {
		return FALSE;
	}
	(void)shc_snap(rd);
	tm_printf((UB *)"  selected %u..%u\n", shc_head(rd)->selfrom, shc_head(rd)->selto);
	return (BOOL)( shc_head(rd)->selfrom == from && shc_head(rd)->selto == end );
}

/* The window of the object u, once its program shows it with its content: its number, -1 none */
LOCAL INT shown_with_content( CONST TS_UUID *u, TS_UUID *win )
{
	T_SHCRD	*rd;
	INT	i, wid = -1;

	/* looked for every half second: listing every window takes the window layer's lock */
	for ( i = 0; i < 60; i++ ) {
		wid = window_showing(u, win);
		if ( wid > 0 && shc_open(win, &rd) >= E_OK ) {
			BOOL	ok = (BOOL)( shc_snap(rd) >= E_OK && shc_head(rd)->nelem > 0 );

			shc_close(rd);
			if ( ok ) return wid;
		}
		tk_dly_tsk(500);
	}
	return -1;
}

LOCAL BOOL has_text( CONST UB *s, INT n, CONST char *w )
{
	return (BOOL)( find(s, n, w, 0) >= 0 );
}

/*
 * A document with a link to another document between its letters, in
 * 基本文章編集: nothing selected is the whole (the link counted by the
 * name of its object); the letters and the link selected are the
 * letters, which the change makes half-width and leaves the link as it
 * was; the link alone is its object, for which the menu shows the
 * functions of a document: chosen, the desktop asks first, and 取消 does
 * nothing, 実行 has the object's record 0 changed through the key the
 * desktop gave fnconv. With the object shown in a window, that window's
 * content is changed through its queue, and nobody is asked. Counted,
 * each object is told. In a figure, a link selected is its object too.
 */
LOCAL void test_links( void )
{
	static CONST char	tname[] = "KT対象", dname[] = "KT仮身入り", fname[] = "KT図形";
	char		dxml[512], fxml[640], us[40], w[96];
	TS_UUID		tu, du, fu, dwin, twin, fwin, objs[4];
	UINT		target = 99, kinds[4];
	T_SHCRD		*rd = NULL, *trd = NULL, *frd = NULL;
	T_SHCRQ		*rq = NULL, *trq = NULL, *frq = NULL;
	T_SHCANS	ans;
	UB		rec[1024], list[512];
	UW		ids[8];
	UD		pos;
	INT		dwid = -1, twid = -1, fwid = -1, n, i, changed = 0;
	BOOL		tmade = FALSE, dmade = FALSE, fmade = FALSE;
	ID		k, k2;

	if ( !up ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make_as(tname, "basic-text-editor", tgt_xml, &tu), E_OK);
	tmade = TRUE;
	ts_uuid_to_str(&tu, us, sizeof(us));
	tm_sprintf((UB *)dxml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<text lang=\"0\" bpat=\"0\"/>\n"
		   "<p>\nＸ<link id=\"%s_0.xtad\" name=\"%s\"/>Ｙ\n</p>\n</document>\n</tad>\n", us, tname);
	KT_ASSERT_ER(make_as(dname, "basic-text-editor", dxml, &du), E_OK);
	dmade = TRUE;

	/* a key that writes kept exclusive keeps the others out while it is open */
	k = ob_opn_obj(&tu, OB_OP_R | OB_OP_WRITE | OB_O_EXCL);
	KT_ASSERT(k > 0);
	k2 = ob_opn_obj(&tu, OB_OP_READ);
	KT_ASSERT(k2 <= 0);
	if ( k2 > 0 ) ob_cls_obj(k2);
	if ( k > 0 ) ob_cls_obj(k);

	pos = log_now();
	KT_ASSERT_ER(ask_open(&du), E_OK);
	tm_sprintf((UB *)w, (UB *)"document: opened %s ", dname);
	KT_ASSERT(wait_for(pos, w, 300));
	dwid = shown_with_content(&du, &dwin);
	KT_ASSERT(dwid > 0);
	if ( dwid <= 0 ) goto out;
	KT_ASSERT_ER(shc_open(&dwin, &rd), E_OK);
	if ( rd == NULL ) goto out;
	(void)shc_snap(rd);
	KT_ASSERT_ER(shc_req_open(rd, &rq), E_OK);
	if ( rq == NULL ) goto out;

	/* nothing selected: the whole, Ｘ Ｙ and the four letters of the object's name */
	KT_ASSERT_ER(shc_req_do(rq, SHC_Q_SELECT, 0, 0, 0, SHC_QS_ONLY, NULL, 0, &ans, 5000), E_OK);
	KT_ASSERT_EQ(dt_func_test_target(dwid, &target, objs, kinds, 4), 0);
	KT_ASSERT_EQ(target, OB_FN_T_WHOLE);
	KT_ASSERT_EQ(fc_count_all(rd), 6);

	/* the newline, Ｘ (1), the link (2), Ｙ (3): Ｘ to Ｙ selected is the letters */
	KT_ASSERT(select_range(rd, rq, 1, 4));
	KT_ASSERT_EQ(dt_func_test_target(dwid, &target, objs, kinds, 4), 0);
	KT_ASSERT_EQ(target, OB_FN_T_RANGE);
	KT_ASSERT_EQ(fc_count_sel(rd), 6);
	KT_ASSERT_ER(fc_convert(rd, rq, NULL, NULL, &changed), E_OK);
	KT_ASSERT_EQ(changed, 2);
	KT_ASSERT(holds(rd, "X<link", "Ｘ"));
	KT_ASSERT(holds(rd, us, NULL));			/* the link points where it did */
	KT_ASSERT_ER(shc_req_do(rq, SHC_Q_UNDO, 0, 0, 0, 0, NULL, 0, &ans, 5000), E_OK);
	KT_ASSERT(holds(rd, "Ｘ<link", NULL));

	/* the link alone: its object, a document */
	KT_ASSERT(select_range(rd, rq, 2, 3));
	n = dt_func_test_target(dwid, &target, objs, kinds, 4);
	KT_ASSERT_EQ(n, 1);
	KT_ASSERT_EQ(target, OB_FN_T_OBJS);
	KT_ASSERT(n == 1 && ts_uuid_cmp(&objs[0], &tu) == 0);
	KT_ASSERT(n == 1 && kinds[0] == SHC_C_DOC);
	n = dt_func_test_list(dwid, list, (INT)sizeof(list));
	tm_printf((UB *)"  the menu:\n%s", list);
	/* not grey: the object is written through its key, not through this window's queue */
	KT_ASSERT(find(list, s_len((CONST char *)list), "全角英数を半角に", 0) >= 0);
	KT_ASSERT(find(list, s_len((CONST char *)list), "*全角英数を半角に", 0) < 0);

	/* chosen and asked: 取消 does nothing */
	dt_func_test_ask(TRUE, FALSE);
	pos = log_now();
	KT_ASSERT_ER(dt_func_test_choose(dwid, (CONST UB *)"tessronos-fnconv", (CONST UB *)"zen2han"), E_OK);
	KT_ASSERT(wait_for(pos, "desktop: func ask 1", 50));
	tk_dly_tsk(500);
	n = rec_read(&tu, rec, (INT)sizeof(rec));
	KT_ASSERT(n > 0 && has_text(rec, n, "ＡＢ"));

	/* 実行: its record 0 changed through the key the desktop gave */
	dt_func_test_ask(TRUE, TRUE);
	pos = log_now();
	KT_ASSERT_ER(dt_func_test_choose(dwid, (CONST UB *)"tessronos-fnconv", (CONST UB *)"zen2han"), E_OK);
	KT_ASSERT(wait_for(pos, "desktop: func objects 1 of call", 50));
	KT_ASSERT(wait_for(pos, "desktop: func keys 1 to", 100));
	KT_ASSERT(wait_for(pos, "on objects, 1 objects", 100));
	KT_ASSERT(wait_for(pos, "fnconv: zen2han: 2 changed (0)", 200));
	n = rec_read(&tu, rec, (INT)sizeof(rec));
	if ( n > 0 ) tm_printf((UB *)"  the object: %s\n", rec);
	KT_ASSERT(n > 0 && has_text(rec, n, "AB") && !has_text(rec, n, "ＡＢ"));
	(void)wait_for(pos, "fnconv: call", 50);
	tk_dly_tsk(300);

	/* shown in a window: that window's content changed through its queue, its record not */
	KT_ASSERT_ER(rec_write(&tu, tgt_xml), E_OK);
	pos = log_now();
	KT_ASSERT_ER(ask_open(&tu), E_OK);
	tm_sprintf((UB *)w, (UB *)"document: opened %s ", tname);
	KT_ASSERT(wait_for(pos, w, 300));
	twid = shown_with_content(&tu, &twin);
	KT_ASSERT(twid > 0);
	if ( twid <= 0 ) goto out;
	KT_ASSERT(select_range(rd, rq, 2, 3));
	dt_func_test_ask(TRUE, FALSE);			/* were it asked, nothing would be done */
	pos = log_now();
	KT_ASSERT_ER(dt_func_test_choose(dwid, (CONST UB *)"tessronos-fnconv", (CONST UB *)"zen2han"), E_OK);
	KT_ASSERT(wait_for(pos, "(0 unseen)", 50));
	KT_ASSERT(wait_for(pos, "fnconv: zen2han: 2 changed (0)", 200));
	KT_ASSERT_ER(shc_open(&twin, &trd), E_OK);
	if ( trd == NULL ) goto out;
	KT_ASSERT(holds(trd, "AB", "ＡＢ"));
	n = rec_read(&tu, rec, (INT)sizeof(rec));
	KT_ASSERT(n > 0 && has_text(rec, n, "ＡＢ"));
	KT_ASSERT_ER(shc_req_open(trd, &trq), E_OK);
	if ( trq != NULL ) {
		KT_ASSERT_ER(shc_req_do(trq, SHC_Q_UNDO, 0, 0, 0, 0, NULL, 0, &ans, 5000), E_OK);
		KT_ASSERT(holds(trd, "ＡＢ", NULL));
	}

	/* counted: each object told, the total in the panel over the window */
	pos = log_now();
	KT_ASSERT_ER(dt_func_test_choose(dwid, (CONST UB *)"tessronos-fnconv", (CONST UB *)"count"), E_OK);
	tm_sprintf((UB *)w, (UB *)"fnconv: count %s: 2", tname);
	KT_ASSERT(wait_for(pos, w, 200));
	KT_ASSERT(wait_for(pos, "fnconv: count: 2", 50));

	/* a figure (基本図形編集; 仮身一覧 takes no requests, so ui_func.steps selects there): a link selected is its object */
	tm_sprintf((UB *)fxml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>\n"
		   "<link id=\"%s_0.xtad\" vobjleft=\"20\" vobjtop=\"20\" vobjright=\"180\" vobjbottom=\"45\" height=\"25\""
		   " chsz=\"14\" frcol=\"#000000\" chcol=\"#000000\" tbcol=\"#ffffff\" bgcol=\"#ffffff\" pictdisp=\"true\""
		   " namedisp=\"true\" framedisp=\"true\"/>\n</figure></tad>\n", us);
	KT_ASSERT_ER(make_as(fname, "basic-figure-editor", fxml, &fu), E_OK);
	fmade = TRUE;
	KT_ASSERT_ER(ask_open(&fu), E_OK);
	fwid = shown_with_content(&fu, &fwin);
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) goto out;
	KT_ASSERT_ER(shc_open(&fwin, &frd), E_OK);
	if ( frd == NULL ) goto out;
	(void)shc_snap(frd);
	n = shc_find(frd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, 8);
	for ( i = 0; i < n && i < 8 && shc_elem(frd, ids[i])->kind != SHC_K_LINK; i++ ) ;
	KT_ASSERT(i < n);
	KT_ASSERT_ER(shc_req_open(frd, &frq), E_OK);
	if ( i >= n || frq == NULL ) goto out;
	KT_ASSERT_ER(shc_req_do(frq, SHC_Q_SELECT, 0, 0, ids[i], SHC_QS_ONLY, NULL, 0, &ans, 5000), E_OK);
	n = dt_func_test_target(fwid, &target, objs, kinds, 4);
	KT_ASSERT_EQ(n, 1);
	KT_ASSERT_EQ(target, OB_FN_T_OBJS);
	KT_ASSERT(n == 1 && ts_uuid_cmp(&objs[0], &tu) == 0);
	(void)dt_func_test_list(fwid, list, (INT)sizeof(list));
	tm_printf((UB *)"  the menu of the figure:\n%s", list);
	KT_ASSERT(find(list, s_len((CONST char *)list), "文字数を数える", 0) >= 0);

out:
	dt_func_test_ask(FALSE, FALSE);
	if ( frq != NULL ) shc_req_close(frq);
	if ( frd != NULL ) shc_close(frd);
	if ( trq != NULL ) shc_req_close(trq);
	if ( trd != NULL ) shc_close(trd);
	if ( rq != NULL ) shc_req_close(rq);
	if ( rd != NULL ) shc_close(rd);
	if ( fwid > 0 ) {
		(void)ob_del_obj(&fwin);
		tk_dly_tsk(500);
	}
	if ( twid > 0 ) {
		pos = log_now();
		(void)ob_del_obj(&twin);
		(void)wait_for(pos, "document: closed", 100);
	}
	if ( dwid > 0 ) {
		/* the count's panel over it goes with it, and fnconv ends its call */
		pos = log_now();
		(void)ob_del_obj(&dwin);
		(void)wait_for(pos, "document: closed", 100);
		(void)wait_for(pos, "ended", 50);
	}
	if ( fmade ) (void)ob_del_obj(&fu);
	if ( dmade ) (void)ob_del_obj(&du);
	if ( tmade ) (void)ob_del_obj(&tu);
}

LOCAL void test_teardown( void )
{
	if ( desk ) {
		dt_quit();
		desk = FALSE;
	}
	up = FALSE;
	wm_update();
}

EXPORT void ktest_fncv( void )
{
	tm_printf((UB *)"\n=== 文字種の変換 (application/fnconv) ===\n");
	KT_RUN(test_letters);
	KT_RUN(test_link_letters);
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_setup);
	KT_RUN(test_doc);
	KT_RUN(test_links);
	KT_RUN(test_teardown);
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}
