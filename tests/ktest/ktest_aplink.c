/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_aplink.c
 *	The links an applist keeps in the data of its entries, and seals
 *	(design 11.35.3, 8.7.5)
 *
 *	A <link> of xmlTAD written in the data of an entry of an applist --
 *	the object's own (its metadata) or a link's (its applist attribute,
 *	'<' and '"' written as references) -- is a link of the object: it
 *	counts for what it points at, goes when the object goes, is followed
 *	by a copy, deep or shallow, and by the check of a volume. Seals are
 *	HMAC-SHA256 of data with a key of each user's own.
 *
 *	The objects are made on the system volume, beside the first cabinet,
 *	and taken away again.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/json.h>
#include <ts/tsfs.h>
#include <ts/tsfsck.h>

#define AP_JSON		1024
#define AP_HID		16

LOCAL TS_UUID	cab0;

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* 0 when the n bytes are the same */
LOCAL INT ap_cmp( CONST void *a, CONST void *b, INT n )
{
	CONST UB	*p = a, *q = b;
	INT		i;

	for ( i = 0; i < n; i++ ) {
		if ( p[i] != q[i] ) return ( p[i] < q[i] ) ? -1 : 1;
	}
	return 0;
}

LOCAL INT refcnt_of( CONST TS_UUID *u )
{
	T_OBREF	r;

	return ( ob_ref_obj(u, &r) >= E_OK ) ? r.refcnt : -1;
}

/* An object of the metadata given, with a record 0 of xmlTAD */
LOCAL ER make( CONST char *json, CONST char *xml, TS_UUID *u )
{
	T_OBCRE	c;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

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
	if ( er >= E_OK && xml != NULL ) er = ob_wri_rec(k, rec, 0, xml, s_len(xml), &asz);
	ob_cls_obj(k);
	return er;
}

LOCAL ER set_meta( CONST TS_UUID *u, CONST char *json )
{
	ID	k = ob_opn_obj(u, OB_OP_ATRRD | OB_OP_ATRWR);
	ER	er;

	if ( k <= 0 ) return E_NOEXS;
	er = ob_set_atr(k, (CONST UB *)json, s_len(json));
	ob_cls_obj(k);
	return er;
}

LOCAL ER set_rec0( CONST TS_UUID *u, CONST char *xml )
{
	SZ	asz = 0;
	ID	k = ob_opn_obj(u, OB_OP_ALL);
	ER	er;

	if ( k <= 0 ) return E_NOEXS;
	er = ob_wri_rec(k, 0, 0, xml, s_len(xml), &asz);
	if ( er >= E_OK ) er = ob_trn_rec(k, 0, (UD)s_len(xml));
	ob_cls_obj(k);
	return er;
}

/* The metadata of an object, in memory to Kfree; NULL none */
LOCAL UB *meta_of( CONST TS_UUID *u, INT *p_len )
{
	UB	*j = (UB *)Kmalloc(KT_META_ROOM + 1);
	SZ	asz = 0;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);

	*p_len = 0;
	if ( j != NULL && k > 0 && ob_get_atr(k, j, KT_META_ROOM, &asz) >= E_OK ) {
		j[asz] = 0;
		*p_len = (INT)asz;
	} else if ( j != NULL ) {
		Kfree(j);
		j = NULL;
	}
	if ( k > 0 ) ob_cls_obj(k);
	return j;
}

/* A metadata text whose applist has a TACL entry keeping a link to `to` in its data */
LOCAL void meta_with( char *out, CONST char *name, CONST TS_UUID *to )
{
	char	id[40];

	ts_uuid_to_str(to, id, sizeof(id));
	tm_sprintf((UB *)out, (UB *)"{\"name\":\"%s\",\"applist\":{\"basic-text-editor\":{\"defaultOpen\":true},"
		   "\"tacl\":{\"name\":\"KT台本\",\"data\":\"<link id=\\\"%s_0.xtad\\\" name=\\\"KT台本\\\"/>"
		   "<args>{\\\"copies\\\":1}</args>\"}}}", name, id);
}

LOCAL void meta_plain( char *out, CONST char *name )
{
	tm_sprintf((UB *)out, (UB *)"{\"name\":\"%s\",\"applist\":{\"basic-text-editor\":{\"defaultOpen\":true},"
		   "\"tacl\":{\"name\":\"KT台本\",\"data\":\"<args>{}</args>\"}}}", name);
}

/* The first link the data of a metadata's applist keeps: its target */
typedef struct {
	TS_UUID	u;
	INT	n;
} APFIRST;

LOCAL INT first_one( CONST T_JSAPL *l, void *arg )
{
	APFIRST	*f = arg;
	INT	i, v;
	char	s[37];

	for ( i = 6; i + 4 < l->elen; i++ ) {
		if ( l->elem[i - 1] == ' ' && ap_cmp(l->elem + i, "id=\"", 4) == 0 ) break;
	}
	if ( i + 4 + 36 > l->elen ) return 0;
	v = i + 4 + ts_lnk_split(l->elem + i + 4, l->elen - i - 4, NULL, NULL);
	for ( i = 0; i < 36; i++ ) s[i] = (char)l->elem[v + i];
	s[36] = 0;
	if ( f->n++ == 0 ) (void)ts_str_to_uuid(s, &f->u);
	return 0;
}

LOCAL INT meta_link( CONST TS_UUID *host, TS_UUID *p_to )
{
	APFIRST	f;
	INT	len = 0;
	UB	*m = meta_of(host, &len);

	knl_memset(&f, 0, sizeof(f));
	if ( m != NULL ) {
		(void)js_apl_links(m, len, JS_APL_META, first_one, &f);
		Kfree(m);
	}
	if ( p_to != NULL ) *p_to = f.u;
	return f.n;
}

/* ---------------------------------------------------------------- the walk of the data */

/* the reader gives each link of the data, unescaped, and where its id stands */
LOCAL void test_walk( void )
{
	static CONST char meta[] =
		"{\"name\":\"x\",\"data\":\"<link id=\\\"no\\\"/>\",\"applist\":{\"a\":{\"defaultOpen\":true},"
		"\"tacl\":{\"data\":\"<link id=\\\"019a6c96-e262-7dfd-a3bc-1e85d495d60d_0.xtad\\\" name=\\\"a>b\\\"/>"
		"<args>{}</args><link vobjid=\\\"q\\\" id=\\\"v/x\\\"/>\"}}}";
	static CONST char xtad[] =
		"<tad><link id=\"y\" applist=\"{&quot;tacl&quot;:{&quot;data&quot;:&quot;&lt;link id=\\&quot;z_0.xtad\\&quot;/&gt;&quot;}}\">"
		"n</link><link id=\"w\"/></tad>";
	APFIRST	f;

	KT_ASSERT_EQ(js_apl_links((CONST UB *)meta, s_len(meta), JS_APL_META, NULL, NULL), 2);
	KT_ASSERT_EQ(js_apl_links((CONST UB *)xtad, s_len(xtad), JS_APL_XTAD, NULL, NULL), 1);
	KT_ASSERT_EQ(js_apl_links((CONST UB *)"{\"applist\":{\"a\":{\"data\":\"plain\"}}}", 34, JS_APL_META, NULL, NULL), 0);
	KT_ASSERT_EQ(js_apl_links((CONST UB *)"{\"applist\":{\"a\":{\"data\":\"<link id=\\\"x", 38, JS_APL_META, NULL, NULL), 0);
	knl_memset(&f, 0, sizeof(f));
	(void)js_apl_links((CONST UB *)meta, s_len(meta), JS_APL_META, first_one, &f);
	KT_ASSERT_EQ(f.n, 1);				/* "v/x" is no UUID: not taken */
	{
		TS_UUID	want;

		(void)ts_str_to_uuid("019a6c96-e262-7dfd-a3bc-1e85d495d60d", &want);
		KT_ASSERT(ts_uuid_cmp(&f.u, &want) == 0);
	}
}

/* ---------------------------------------------------------------- the metadata */

/* (a) a link in the data of the object's applist counts, goes with the metadata and with the object */
LOCAL void test_meta( void )
{
	static char	json[AP_JSON];
	TS_UUID		s, h;

	KT_ASSERT_ER(make("{\"name\":\"KT台本\",\"applist\":{\"basic-text-editor\":{\"defaultOpen\":true}}}",
			  "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>1</p></document></tad>\n", &s), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 0);
	meta_with(json, "KT付箋の実身", &s);
	KT_ASSERT_ER(make(json, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>2</p></document></tad>\n", &h), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 1);			/* made with it */
	{
		T_RLNK	l[4];
		INT	n = 0;
		ID	vol = knl_obfile_vol_of(&h);

		KT_ASSERT(vol > 0);
		if ( vol > 0 ) {
			KT_ASSERT_ER(knl_tsfs_lst_lnk(vol, &h, l, 4, &n), E_OK);
			KT_ASSERT_EQ(n, 1);
			if ( n == 1 ) {
				KT_ASSERT(ts_uuid_cmp(&l[0].target, &s) == 0);
				KT_ASSERT_EQ(l[0].recno, -1);	/* in no record: the metadata */
			}
		}
	}
	meta_plain(json, "KT付箋の実身");
	KT_ASSERT_ER(set_meta(&h, json), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 0);			/* taken out */
	meta_with(json, "KT付箋の実身", &s);
	KT_ASSERT_ER(set_meta(&h, json), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 1);			/* put back */
	KT_ASSERT_ER(ob_del_obj(&h), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 0);			/* gone with the object */
	KT_ASSERT_ER(ob_del_obj(&s), E_OK);
}

/* (b) the same in the applist attribute of a link of a record */
LOCAL void test_attr( void )
{
	static char	xml[AP_JSON];
	TS_UUID		s, x, h;
	char		is[40], ix[40];

	KT_ASSERT_ER(make("{\"name\":\"KT台本2\"}", "<tad version=\"1.0\" encoding=\"UTF-8\"><document/></tad>\n", &s), E_OK);
	KT_ASSERT_ER(make("{\"name\":\"KT書類\"}", "<tad version=\"1.0\" encoding=\"UTF-8\"><document/></tad>\n", &x), E_OK);
	ts_uuid_to_str(&s, is, sizeof(is));
	ts_uuid_to_str(&x, ix, sizeof(ix));
	tm_sprintf((UB *)xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>"
		   "<link id=\"%s_0.xtad\" applist=\"{&quot;tacl&quot;:{&quot;name&quot;:&quot;t&quot;,&quot;data&quot;:"
		   "&quot;&lt;link id=\\&quot;%s_0.xtad\\&quot;/&gt;&lt;args&gt;{\\&quot;on\\&quot;:\\&quot;container\\&quot;}"
		   "&lt;/args&gt;&quot;}}\">KT書類</link></p></document></tad>\n", ix, is);
	KT_ASSERT_ER(make("{\"name\":\"KT文書\"}", xml, &h), E_OK);
	KT_ASSERT_EQ(refcnt_of(&x), 1);			/* the link itself */
	KT_ASSERT_EQ(refcnt_of(&s), 1);			/* and the one in its applist's data */
	tm_sprintf((UB *)xml, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>"
		   "<link id=\"%s_0.xtad\">KT書類</link></p></document></tad>\n", ix);
	KT_ASSERT_ER(set_rec0(&h, xml), E_OK);
	KT_ASSERT_EQ(refcnt_of(&x), 1);
	KT_ASSERT_EQ(refcnt_of(&s), 0);
	KT_ASSERT_ER(ob_del_obj(&h), E_OK);
	KT_ASSERT_EQ(refcnt_of(&x), 0);
	KT_ASSERT_ER(ob_del_obj(&x), E_OK);
	KT_ASSERT_ER(ob_del_obj(&s), E_OK);
}

/* ---------------------------------------------------------------- copies */

/* (c) a deep copy copies what the data links to and points at the copy; a shallow one shares it */
LOCAL void test_copy( void )
{
	static char	json[AP_JSON];
	TS_UUID		s, h, deep, shallow, to, to2;

	KT_ASSERT_ER(make("{\"name\":\"KT複製台本\"}", "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>s</p></document></tad>\n",
			  &s), E_OK);
	meta_with(json, "KT複製元", &s);
	KT_ASSERT_ER(make(json, "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>h</p></document></tad>\n", &h), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 1);

	KT_ASSERT_ER(om_store_copy(&h, (CONST UB *)"KT深い複製", TRUE, &deep), E_OK);
	KT_ASSERT_EQ(meta_link(&deep, &to), 1);
	KT_ASSERT(ts_uuid_cmp(&to, &s) != 0);		/* the script's copy */
	KT_ASSERT(ts_uuid_cmp(&to, &h) != 0);
	KT_ASSERT_EQ(refcnt_of(&to), 1);
	KT_ASSERT_EQ(refcnt_of(&s), 1);			/* the original's is the original's */

	KT_ASSERT_ER(om_store_copy(&h, (CONST UB *)"KT浅い複製", FALSE, &shallow), E_OK);
	KT_ASSERT_EQ(meta_link(&shallow, &to2), 1);
	KT_ASSERT(ts_uuid_cmp(&to2, &s) == 0);		/* the same script */
	KT_ASSERT_EQ(refcnt_of(&s), 2);

	KT_ASSERT_ER(ob_del_obj(&shallow), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 1);
	KT_ASSERT_ER(ob_del_obj(&deep), E_OK);
	KT_ASSERT_EQ(refcnt_of(&to), 0);
	KT_ASSERT_ER(ob_del_obj(&to), E_OK);
	KT_ASSERT_ER(ob_del_obj(&h), E_OK);
	KT_ASSERT_EQ(refcnt_of(&s), 0);
	KT_ASSERT_ER(ob_del_obj(&s), E_OK);
}

/* ---------------------------------------------------------------- the check of a volume */

LOCAL TS_UUID	ck_u[4];
LOCAL INT	ck_hid[4], ck_other[4];

LOCAL void ck_note( void *ctx, CONST T_TSFSCKEV *ev )
{
	INT	i;

	(void)ctx;
	if ( ev->kind == TSFSCK_K_PHASE || !ev->has_uuid ) return;
	for ( i = 0; i < 4; i++ ) {
		if ( ts_uuid_cmp(&ev->uuid, &ck_u[i]) != 0 ) continue;
		if ( ev->kind == TSFSCK_K_HIDDEN ) ck_hid[i]++;
		else ck_other[i]++;
	}
}

/*
 * (e) the check follows the links of the data: a script that only a held
 * object's applist links to is reached; two objects whose applists link
 * to each other and that nothing else reaches are 隠れ屑実身, which they
 * could not be were those links not counted
 */
LOCAL void test_check( void )
{
	static char	json[AP_JSON];
	T_TSFSCKDEV	d[8];
	T_TSFSCK	r;
	TS_UUID		s, h, a, b;
	INT		n, i, sys = -1;

	n = ob_chk_list(d, 8);
	if ( n > 8 ) n = 8;
	for ( i = 0; i < n; i++ ) {
		if ( d[i].system ) sys = i;
	}
	if ( sys < 0 ) KT_SKIP("no system volume");

	KT_ASSERT_ER(make("{\"name\":\"KT検査台本\"}", "<tad version=\"1.0\" encoding=\"UTF-8\"><document/></tad>\n", &s), E_OK);
	meta_with(json, "KT検査付箋", &s);
	KT_ASSERT_ER(make(json, "<tad version=\"1.0\" encoding=\"UTF-8\"><document/></tad>\n", &h), E_OK);
	KT_ASSERT_ER(ob_lnk_obj(&h), E_OK);		/* held: where the walk starts */
	KT_ASSERT_ER(make("{\"name\":\"KT検査A\"}", "<tad version=\"1.0\" encoding=\"UTF-8\"><document/></tad>\n", &a), E_OK);
	meta_with(json, "KT検査B", &a);
	KT_ASSERT_ER(make(json, "<tad version=\"1.0\" encoding=\"UTF-8\"><document/></tad>\n", &b), E_OK);
	meta_with(json, "KT検査A", &b);
	KT_ASSERT_ER(set_meta(&a, json), E_OK);
	KT_ASSERT_EQ(refcnt_of(&a), 1);
	KT_ASSERT_EQ(refcnt_of(&b), 1);

	ck_u[0] = s;
	ck_u[1] = h;
	ck_u[2] = a;
	ck_u[3] = b;
	for ( i = 0; i < 4; i++ ) ck_hid[i] = ck_other[i] = 0;
	KT_ASSERT_ER(ob_chk_run((CONST char *)d[sys].devnm, 0, &r, ck_note, NULL), E_OK);
	KT_ASSERT_EQ(ck_hid[0] + ck_other[0], 0);	/* the script: reached, counted right */
	KT_ASSERT_EQ(ck_hid[1] + ck_other[1], 0);
	KT_ASSERT_EQ(ck_hid[2], 1);
	KT_ASSERT_EQ(ck_hid[3], 1);
	KT_ASSERT_EQ(ck_other[2] + ck_other[3], 0);	/* their counts are what the links make */

	/* taken away: the pair's links first, so that neither is left behind */
	meta_plain(json, "KT検査A");
	KT_ASSERT_ER(set_meta(&a, json), E_OK);
	KT_ASSERT_ER(ob_del_obj(&b), E_OK);
	KT_ASSERT_ER(ob_del_obj(&a), E_OK);
	KT_ASSERT_ER(ob_unl_obj(&h), E_OK);
	KT_ASSERT_ER(ob_del_obj(&h), E_OK);
	KT_ASSERT_ER(ob_del_obj(&s), E_OK);
}

/* ---------------------------------------------------------------- seals */

/* (f) a seal matches its data for its user only, and no longer once the key is made anew */
LOCAL void test_seal( void )
{
	static CONST UB data[] = "{\"script\":\"01a0d8c4-0000-7000-8000-0000000a5e10\",\"allow\":[\"read\",\"push\"]}";
	UB	d[sizeof(data)], s1[OB_SEAL_LEN], s2[OB_SEAL_LEN], s3[OB_SEAL_LEN];
	TS_UUID	u1, u2;
	INT	n = (INT)sizeof(data) - 1;

	(void)ts_str_to_uuid("01a0d8c4-0000-7000-8000-0000000a5e01", &u1);
	(void)ts_str_to_uuid("01a0d8c4-0000-7000-8000-0000000a5e02", &u2);
	KT_ASSERT_ER(knl_ob_seal_as(&u1, data, n, s1), E_OK);
	KT_ASSERT_ER(knl_ob_seal_as(&u1, data, n, s2), E_OK);
	KT_ASSERT(ap_cmp(s1, s2, OB_SEAL_LEN) == 0);	/* the same each time */
	KT_ASSERT_ER(knl_ob_unseal_as(&u1, data, n, s1), E_OK);

	/* one byte changed */
	knl_memcpy(d, data, sizeof(data));
	d[12] ^= 0x01;
	KT_ASSERT_ER(knl_ob_unseal_as(&u1, d, n, s1), E_OBJ);
	s3[0] = 0;
	knl_memcpy(s3, s1, OB_SEAL_LEN);
	s3[OB_SEAL_LEN - 1] ^= 0x80;
	KT_ASSERT_ER(knl_ob_unseal_as(&u1, data, n, s3), E_OBJ);

	/* another user: its own key, another seal */
	KT_ASSERT_ER(knl_ob_unseal_as(&u2, data, n, s1), E_OBJ);
	KT_ASSERT_ER(knl_ob_seal_as(&u2, data, n, s3), E_OK);
	KT_ASSERT(ap_cmp(s1, s3, OB_SEAL_LEN) != 0);
	KT_ASSERT_ER(knl_ob_unseal_as(&u2, data, n, s1), E_OBJ);
	KT_ASSERT_ER(knl_ob_unseal_as(&u1, data, n, s3), E_OBJ);

	/* the key made anew: what was sealed before no longer matches */
	KT_ASSERT_ER(ob_seal_reset(&u1), E_OK);
	KT_ASSERT_ER(knl_ob_unseal_as(&u1, data, n, s1), E_OBJ);
	KT_ASSERT_ER(knl_ob_seal_as(&u1, data, n, s2), E_OK);
	KT_ASSERT(ap_cmp(s1, s2, OB_SEAL_LEN) != 0);
	KT_ASSERT_ER(knl_ob_unseal_as(&u1, data, n, s2), E_OK);
	KT_ASSERT_ER(knl_ob_unseal_as(&u2, data, n, s3), E_OK);	/* the other's is as it was */

	/* the calls of a program, for the caller (the kernel acts as the system) */
	KT_ASSERT_ER(ob_seal(data, n, s1), E_OK);
	KT_ASSERT_ER(ob_unseal(data, n, s1), E_OK);
	KT_ASSERT_ER(ob_unseal(d, n, s1), E_OBJ);
	KT_ASSERT_ER(ob_seal(data, -1, s1), E_PAR);
	KT_ASSERT_ER(ob_seal(data, OB_SEAL_MAX + 1, s1), E_PAR);
}

EXPORT void ktest_aplink( void )
{
	if ( ts_str_to_uuid(SYSDEF_CABINET, &cab0) < E_OK ) {
		kt_skip("aplink", "no cabinet");
		return;
	}
	KT_RUN(test_walk);
	KT_RUN(test_meta);
	KT_RUN(test_attr);
	KT_RUN(test_copy);
	KT_RUN(test_check);
	KT_RUN(test_seal);
}
