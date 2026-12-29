/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_sysup.c
 *	The system updated from its package (design 11.8, application/desktop/dtsysup.c)
 *
 *	A package is made here as tools/mktpk.py --system makes one, for a
 *	newer version than the system is: an object of the system's own, an
 *	object of the person's that is to be kept, a box the person added a
 *	link to, an object the system does not have yet, the machine's real
 *	settings as one to be kept, and boot files, one to be replaced and
 *	two to be put only where there is none. Put on, the system's objects
 *	and the boot file are the package's, the person's object, the
 *	settings, the link the person added and the start-up settings the
 *	person wrote are as they were, the previous boot file is kept as
 *	.old, and nothing is left half done. Put on again, and again from
 *	the start as after a cut in the power, it comes out the same. A
 *	package for another machine or processor, one that is not newer
 *	without being told, and one that is not a system's, are refused.
 *	Taken up at the start is only what the system box notes: a SYSUP
 *	line of the machine's settings is taken off and not acted on, and a
 *	package written over after it was agreed to is not put on; while
 *	an update is under way nobody writes its package.
 *	A program of the system's, the clock, packed with a newer version
 *	in its metadata and a record more, is updated in place: the
 *	registry knows it by the new version under the same object.
 *	A box's link to an object the package does not hold and the system
 *	does not have is passed over by the update and given at the first
 *	start of the new version, once (dt_sysup_fill).
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/fs.h>
#include <ts/uuid.h>
#include <ts/conf.h>
#include <ts/wm.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include "../../application/desktop/desktop.h"

#define SU_SYS		"01a0d8c4-5fa0-7a01-8b01-00000005fa01"	/* the system's own */
#define SU_KEEP		"01a0d8c4-5fa0-7a02-8b02-00000005fa02"	/* the person's, kept */
#define SU_BOX		"01a0d8c4-5fa0-7a03-8b03-00000005fa03"	/* a box the person adds to */
#define SU_NEW		"01a0d8c4-5fa0-7a04-8b04-00000005fa04"	/* one the system does not have */
#define SU_MINE		"01a0d8c4-5fa0-7a05-8b05-00000005fa05"	/* what the person linked from the box */

#if defined(_RPI5_)
#define SU_MACH		"rpi5"
#elif defined(_RPI4_)
#define SU_MACH		"rpi4"
#elif defined(_X64_)
#define SU_MACH		"x64"
#else
#define SU_MACH		"qemu_virt"
#endif
#if defined(_X64_)
#define SU_ARCH		"x86_64"
#define SU_OTHER_ARCH	"aarch64"
#else
#define SU_ARCH		"aarch64"
#define SU_OTHER_ARCH	"x86_64"
#endif

#define SU_IMG		"/boot/SUTEST.IMG"
#define SU_TXT		"/boot/SUTEST.TXT"
#define SU_DIR		"/boot/sutest"
#define SU_NEWTXT	"/boot/sutest/NEW.TXT"

#define NENT_MAX	24

LOCAL INT	nent;
LOCAL char	ename[NENT_MAX][48];
LOCAL CONST UB	*edata[NENT_MAX];
LOCAL SZ	esize[NENT_MAX];
LOCAL UW	ert[NENT_MAX];

LOCAL SZ s_len( CONST char *s )
{
	SZ	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL same( CONST UB *a, SZ an, CONST char *b )
{
	SZ	i;

	if ( a == NULL || an != s_len(b) ) return FALSE;
	for ( i = 0; i < an; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL void ent( CONST char *uuid, CONST char *tail, CONST char *data, UW rt )
{
	if ( nent >= NENT_MAX ) return;
	knl_strcpy(ename[nent], uuid);
	knl_strcat(ename[nent], tail);
	edata[nent] = (CONST UB *)data;
	esize[nent] = s_len(data);
	ert[nent] = rt;
	nent++;
}

/* An entry of bytes that may hold zeros, as a program's executable does */
LOCAL void ent_bytes( CONST char *uuid, CONST char *tail, CONST UB *data, SZ size, UW rt )
{
	if ( nent >= NENT_MAX ) return;
	knl_strcpy(ename[nent], uuid);
	knl_strcat(ename[nent], tail);
	edata[nent] = data;
	esize[nent] = size;
	ert[nent] = rt;
	nent++;
}

LOCAL void put32( UB *p, UW v )
{
	p[0] = (UB)v;
	p[1] = (UB)( v >> 8 );
	p[2] = (UB)( v >> 16 );
	p[3] = (UB)( v >> 24 );
}

/* The package as tools/mktpk.py lays it out, with package.json first */
LOCAL UB *pk_make( CONST char *man, SZ *p_len )
{
	SZ	len = 16 + 64 * (SZ)( nent + 1 ), at;
	UB	*raw;
	INT	i, k;

	len += s_len(man);
	for ( i = 0; i < nent; i++ ) len += esize[i];
	raw = (UB *)Kmalloc(len);
	if ( raw == NULL ) return NULL;
	knl_memset(raw, 0, len);
	raw[0] = 'T'; raw[1] = 'S'; raw[2] = 'P'; raw[3] = 'K';
	raw[4] = 1;
	raw[6] = (UB)( nent + 1 );
	at = 16 + 64 * (SZ)( nent + 1 );
	for ( i = -1; i < nent; i++ ) {
		UB		*d = raw + 16 + 64 * ( i + 1 );
		CONST char	*nm = ( i < 0 ) ? "package.json" : ename[i];
		CONST UB	*b = ( i < 0 ) ? (CONST UB *)man : edata[i];
		SZ		n = ( i < 0 ) ? s_len(man) : esize[i];

		for ( k = 0; nm[k] != 0 && k < 47; k++ ) d[k] = (UB)nm[k];
		put32(d + 48, (UW)at);
		put32(d + 52, (UW)n);
		put32(d + 56, ( i < 0 ) ? OB_RT_SYSDATA : ert[i]);
		knl_memcpy(raw + at, b, n);
		at += n;
	}
	*p_len = len;
	return raw;
}

/* The package taken in, as ファイル変換 makes an object of a file */
LOCAL ER pk_object( CONST char *man, TS_UUID *p_u )
{
	CONST char	*j = "{\"name\":\"システムのパッケージ\",\"refCount\":0,\"recordCount\":2}";
	CONST char	*x = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>sysup.tpk</p></document></tad>";
	T_OBCRE		c;
	UB		*raw;
	SZ		len = 0;
	ER		er;

	raw = pk_make(man, &len);
	if ( raw == NULL ) return E_NOMEM;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)j;
	c.jsonsz = s_len(j);
	er = ob_cre_obj(&c, p_u);
	if ( er >= E_OK ) er = knl_obj_record_put(p_u, 0, OB_RT_TAD, 0, (CONST UB *)x, s_len(x));
	if ( er >= E_OK ) er = knl_obj_record_put(p_u, 1, OB_RT_SYSDATA, 0, raw, len);
	Kfree(raw);
	return er;
}

LOCAL ER mk_object( CONST char *us, CONST char *name, CONST char *rec0, CONST char *rec1 )
{
	char	j[160];
	T_OBCRE	c;
	TS_UUID	u, got;
	ER	er;

	knl_strcpy(j, "{\"name\":\"");
	knl_strcat(j, name);
	knl_strcat(j, "\",\"refCount\":0,\"recordCount\":0}");
	(void)ts_str_to_uuid(us, &u);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)j;
	c.jsonsz = s_len(j);
	c.uuid = u;
	er = ob_cre_obj(&c, &got);
	if ( er >= E_OK ) er = knl_obj_record_put(&u, 0, OB_RT_TAD, 0, (CONST UB *)rec0, s_len(rec0));
	if ( er >= E_OK && rec1 != NULL ) {
		er = knl_obj_record_put(&u, 1, OB_RT_SYSDATA, 0, (CONST UB *)rec1, s_len(rec1));
	}
	return er;
}

LOCAL ER file_put( CONST char *path, CONST char *s )
{
	INT	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	ER	er;

	if ( fd < 0 ) return (ER)fd;
	er = ( fs_write(fd, s, s_len(s)) == (INT)s_len(s) ) ? E_OK : E_IO;
	fs_close(fd);
	return er;
}

LOCAL BOOL file_is( CONST char *path, CONST char *s )
{
	UB	b[128];
	INT	fd = fs_open(path, O_RDONLY), n;

	if ( fd < 0 ) return FALSE;
	n = fs_read(fd, b, sizeof(b));
	fs_close(fd);
	return (BOOL)( n >= 0 && same(b, (SZ)n, s) );
}

LOCAL BOOL rec_is( CONST char *us, INT recno, CONST char *s )
{
	TS_UUID	u;
	UB	*b;
	SZ	n = 0;
	BOOL	ok;

	(void)ts_str_to_uuid(us, &u);
	b = knl_obj_record(&u, recno, &n);
	ok = same(b, n, s);
	if ( b != NULL ) Kfree(b);
	return ok;
}

LOCAL INT links_of( CONST char *us, TS_UUID *ids, INT max )
{
	TS_UUID	u;
	UB	*b;
	SZ	n = 0;
	INT	k;

	(void)ts_str_to_uuid(us, &u);
	b = knl_obj_record(&u, 0, &n);
	if ( b == NULL ) return -1;
	k = knl_obj_links(b, n, ids, max);
	Kfree(b);
	return k;
}

LOCAL BOOL has_link( TS_UUID *ids, INT n, CONST char *us )
{
	TS_UUID	u;
	INT	i;

	(void)ts_str_to_uuid(us, &u);
	for ( i = 0; i < n; i++ ) {
		if ( ts_uuid_cmp(&ids[i], &u) == 0 ) return TRUE;
	}
	return FALSE;
}

/*
 * The system box's list of the system's objects (record SU_MAN_REC) as it
 * was when this group began: the packages put on here write theirs there.
 */
LOCAL UB	*man_was;
LOCAL SZ	man_wasn;

LOCAL void man_save( void )
{
	TS_UUID	box;

	man_was = NULL;
	man_wasn = 0;
	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) >= E_OK ) man_was = knl_obj_record(&box, 1, &man_wasn);
}

/* The list put back as it was, the record taken off when there was none */
LOCAL void man_back( void )
{
	TS_UUID	box;
	T_OBREC	*rec = NULL;
	ID	k;

	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK ) return;
	if ( man_was != NULL ) {
		(void)knl_obj_record_put(&box, 1, OB_RT_SYSDATA, 0, man_was, man_wasn);
	} else if ( knl_obj_records_all(&box, &rec) > 1 ) {
		k = ob_opn_obj(&box, OB_OP_WRITE | OB_OP_RECORD);
		if ( k > 0 ) {
			(void)ob_del_rec(k, 1);
			ob_cls_obj(k);
		}
	}
	if ( rec != NULL ) Kfree(rec);
}

/*
 * An object of the test deleted. An update holds once (ob_lnk_obj) each
 * object of its package no link reaches, so that it is not a 屑実身; with
 * 'unhold', every count left on it is taken for such a hold and let go
 * first, as an object holding a count is not deleted (E_OBJ).
 */
LOCAL ER del_us( CONST char *us, BOOL unhold )
{
	TS_UUID	u;
	T_OBPRT	*prt;
	INT	n;

	if ( ts_str_to_uuid(us, &u) < E_OK ) return E_PAR;
	prt = knl_ob_prt_get(&u);
	if ( prt != NULL && ( prt->attr & ( OB_A_PERM | OB_A_RONLY ) ) ) {
		prt->attr &= ~( OB_A_PERM | OB_A_RONLY );
		(void)ob_set_prt(&u, prt);
	}
	if ( prt != NULL ) Kfree(prt);
	if ( unhold ) {
		for ( n = knl_obj_refs(&u); n > 0; n-- ) {
			if ( ob_unl_obj(&u) < E_OK ) break;
		}
	}
	return ob_del_obj(&u);
}

/*
 * What the tests made taken away, and the system box's list put back.
 * Nothing links to the box, so every count on it is a hold; the box gone,
 * its links to the others go with it, and what is left on them is an
 * update's hold. While the box is there, the others' counts are its
 * links and are kept.
 */
LOCAL void clean( void )
{
	TS_UUID	box;
	T_OBREF	r;
	BOOL	gone;

	man_back();
	(void)del_us(SU_BOX, TRUE);
	gone = (BOOL)( ts_str_to_uuid(SU_BOX, &box) >= E_OK && ob_ref_obj(&box, &r) < E_OK );
	(void)del_us(SU_SYS, gone);
	(void)del_us(SU_KEEP, TRUE);
	(void)del_us(SU_NEW, gone);
	(void)del_us(SU_MINE, gone);
	(void)fs_unlink(SU_IMG);
	(void)fs_unlink(SU_IMG ".old");
	(void)fs_unlink(SU_IMG ".new");
	(void)fs_unlink(SU_TXT);
	(void)fs_unlink(SU_NEWTXT);
	(void)fs_rmdir(SU_DIR);
}

/* package.json of a system's package */
LOCAL void manifest( char *m, CONST char *ver, CONST char *mach, CONST char *arch, CONST char *kind )
{
	knl_strcpy(m, "{\"format\":1,\"kind\":\"");
	knl_strcat(m, kind);
	knl_strcat(m, "\",\"id\":\"tessronos\",\"name\":\"TessronOS\",\"version\":\"");
	knl_strcat(m, ver);
	knl_strcat(m, "\",\"machine\":\"");
	knl_strcat(m, mach);
	knl_strcat(m, "\",\"arch\":\"");
	knl_strcat(m, arch);
	knl_strcat(m, "\",\"objects\":[\"" SU_SYS "\",\"" SU_KEEP "\",\"" SU_BOX "\",\"" SU_NEW "\",\""
		   SYSDEF_CONF_DEV "\"],\"keep\":[\"" SU_KEEP "\",\"" SYSDEF_CONF_DEV "\"],"
		   "\"links\":[\"" SU_BOX "\"],\"boot\":[\"SUTEST.IMG\"],"
		   "\"bootkeep\":[\"SUTEST.TXT\",\"sutest/NEW.TXT\"]}");
}

#define BOX_OLD	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>" \
	"<link id=\"" SU_SYS "_0.xtad\" vobjid=\"01a0d8c4-5fa1-7a01-8b01-00000005fa11\" vobjleft=\"8\" vobjtop=\"8\" vobjright=\"248\" vobjbottom=\"33\" height=\"25\" chsz=\"14\"/>" \
	"<link id=\"" SU_MINE "_0.xtad\" vobjid=\"01a0d8c4-5fa1-7a02-8b02-00000005fa12\" vobjleft=\"8\" vobjtop=\"40\" vobjright=\"248\" vobjbottom=\"65\" height=\"25\" chsz=\"14\"/>" \
	"</figure></tad>"
#define BOX_NEW	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>" \
	"<link id=\"" SU_SYS "_0.xtad\" vobjid=\"01a0d8c4-5fa1-7a01-8b01-00000005fa11\" vobjleft=\"8\" vobjtop=\"8\" vobjright=\"248\" vobjbottom=\"33\" height=\"25\" chsz=\"14\"/>" \
	"<link id=\"" SU_NEW "_0.xtad\" vobjid=\"01a0d8c4-5fa1-7a03-8b03-00000005fa13\" vobjleft=\"8\" vobjtop=\"40\" vobjright=\"248\" vobjbottom=\"65\" height=\"25\" chsz=\"14\"/>" \
	"</figure></tad>"
#define DOC(s)	"<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>" s "</p></document></tad>"

/* Whether the system box notes an update begun and not ended */
LOCAL BOOL noted( void )
{
	TS_UUID	u;

	return dt_sysup_noted(&u);
}

/* The package's file with the bytes of from (once) made to, as one writing it over would: whether written */
LOCAL BOOL pkg_poke( CONST TS_UUID *pkg, CONST char *from, CONST char *to )
{
	UB	*raw;
	SZ	len = 0, i, n = s_len(from);
	INT	k;
	BOOL	done = FALSE;

	raw = knl_obj_record(pkg, 1, &len);
	if ( raw == NULL ) return FALSE;
	for ( i = 0; i + n <= len; i++ ) {
		for ( k = 0; k < (INT)n && raw[i + k] == (UB)from[k]; k++ ) ;
		if ( k == (INT)n ) {
			knl_memcpy(raw + i, to, n);
			done = (BOOL)( knl_obj_record_put(pkg, 1, OB_RT_SYSDATA, 0, raw, len) >= E_OK );
			break;
		}
	}
	Kfree(raw);
	return done;
}

LOCAL void test_sysup( void )
{
	static char	man[1024], ver[24];
	TS_UUID		pkg, other, same_v, notsys, devu, ids[8];
	UB		text[DT_TEXT_MAX], *dev0 = NULL, *dev1 = NULL;
	SZ		dn0 = 0, dn1 = 0;
	char		v[64];
	INT		n, total = 0;
	TS_UUID		u;
	T_OBREF		r;

	clean();
	(void)wm_dev_conf_put("SYSUP", "");
	(void)ts_str_to_uuid(SYSDEF_CONF_DEV, &devu);
	if ( ob_ref_obj(&devu, &r) < E_OK ) {
		KT_SKIP("no machine settings");
	}

	/* the system as it was: its own object, the person's, the box with the person's link */
	KT_ASSERT_ER(mk_object(SU_SYS, "更新の試験・システム", DOC("old system"), "OLD-SYSTEM-RECORD"), E_OK);
	KT_ASSERT_ER(mk_object(SU_KEEP, "更新の試験・利用者", DOC("mine"), "PERSON'S SETTINGS"), E_OK);
	KT_ASSERT_ER(mk_object(SU_MINE, "更新の試験・利用者の実身", DOC("mine too"), NULL), E_OK);
	KT_ASSERT_ER(mk_object(SU_BOX, "更新の試験・箱", BOX_OLD, NULL), E_OK);
	KT_ASSERT_ER(file_put(SU_IMG, "old kernel"), E_OK);
	KT_ASSERT_ER(file_put(SU_TXT, "the person's settings"), E_OK);
	dev1 = knl_obj_record(&devu, 1, &dn1);
	KT_ASSERT(dev1 != NULL);

	/* the package: a newer version for this machine */
	nent = 0;
	ent(SU_SYS, ".json", "{\"name\":\"更新の試験・新しいシステム\",\"tessronos\":{\"x\":2}}", OB_RT_SYSDATA);
	ent(SU_SYS, "_0.xtad", DOC("new system"), OB_RT_TAD);
	ent(SU_SYS, "_1.bin", "NEW-SYSTEM-RECORD, LONGER", OB_RT_SYSDATA);
	ent(SU_SYS, "_0_0.png", "a resource", OB_RT_SYSDATA);
	ent(SU_KEEP, ".json", "{\"name\":\"更新の試験・既定\",\"tessronos\":{\"update\":\"keep\"}}", OB_RT_SYSDATA);
	ent(SU_KEEP, "_0.xtad", DOC("default"), OB_RT_TAD);
	ent(SU_KEEP, "_1.bin", "DEFAULT SETTINGS", OB_RT_SYSDATA);
	ent(SU_BOX, ".json", "{\"name\":\"更新の試験・新しい箱\",\"tessronos\":{\"update\":\"links\"}}", OB_RT_SYSDATA);
	ent(SU_BOX, "_0.xtad", BOX_NEW, OB_RT_TAD);
	ent(SU_NEW, ".json", "{\"name\":\"更新の試験・新しい実身\"}", OB_RT_SYSDATA);
	ent(SU_NEW, "_0.xtad", DOC("brand new"), OB_RT_TAD);
	ent(SU_NEW, "_1.bin", "NEW OBJECT", OB_RT_SYSDATA);
	ent(SYSDEF_CONF_DEV, ".json", "{\"name\":\"機器の設定\"}", OB_RT_SYSDATA);
	ent(SYSDEF_CONF_DEV, "_0.xtad", DOC("defaults"), OB_RT_TAD);
	ent(SYSDEF_CONF_DEV, "_1.bin", "VIDEOMODE\t640x480\n", OB_RT_SYSDATA);
	ent("boot/", "SUTEST.IMG", "new kernel, a longer one", OB_RT_SYSDATA);
	ent("boot/", "SUTEST.TXT", "the system's settings", OB_RT_SYSDATA);
	ent("boot/", "sutest/NEW.TXT", "settings put where there were none", OB_RT_SYSDATA);

	manifest(man, "R9.999", SU_MACH, SU_ARCH, "system");
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);
	KT_ASSERT_ER(dt_sysup_check(&pkg, text, sizeof(text)), E_OK);
	KT_ASSERT(text[0] == 'R' && text[1] == '9' && text[6] == '\t' && text[7] == 'R');
	knl_strncpy(ver, (CONST char *)text + 7, sizeof(ver) - 1);
	ver[sizeof(ver) - 1] = 0;
	/* "PACKAGE<tab>SYSTEM<tab>CONVERT" (11.8.1): the package names no "tsfs_format", so nothing is converted */
	{
		char	*t = ver;

		while ( *t != 0 && *t != '\t' ) t++;
		KT_ASSERT(t[0] == '\t' && t[1] == '0' && t[2] == 0);
		*t = 0;
	}
	tm_printf((UB *)"ktest sysup: package R9.999, system %s\n", ver);

	/* refused: another machine, another processor, the same version, not a system's */
	manifest(man, "R9.999", ( SU_MACH[0] == 'q' ) ? "rpi5" : "qemu_virt", SU_ARCH, "system");
	KT_ASSERT_ER(pk_object(man, &other), E_OK);
	KT_ASSERT_ER(dt_sysup_check(&other, text, sizeof(text)), E_NOSPT);
	KT_ASSERT_ER(dt_sysup_run(&other, TRUE), E_NOSPT);
	(void)ob_del_obj(&other);
	manifest(man, "R9.999", SU_MACH, SU_OTHER_ARCH, "system");
	KT_ASSERT_ER(pk_object(man, &other), E_OK);
	KT_ASSERT_ER(dt_sysup_check(&other, text, sizeof(text)), E_NOSPT);
	(void)ob_del_obj(&other);
	manifest(man, ver, SU_MACH, SU_ARCH, "system");
	KT_ASSERT_ER(pk_object(man, &same_v), E_OK);
	KT_ASSERT_ER(dt_sysup_check(&same_v, text, sizeof(text)), E_LIMIT);
	KT_ASSERT_ER(dt_sysup_begin(&same_v, FALSE, 0, &total), E_LIMIT);
	(void)ob_del_obj(&same_v);
	manifest(man, "R9.999", SU_MACH, SU_ARCH, "application");
	KT_ASSERT_ER(pk_object(man, &notsys), E_OK);
	KT_ASSERT_ER(dt_sysup_check(&notsys, text, sizeof(text)), E_OBJ);
	(void)ob_del_obj(&notsys);
	/* nothing of the refused ones was done */
	KT_ASSERT(rec_is(SU_SYS, 1, "OLD-SYSTEM-RECORD"));
	KT_ASSERT(file_is(SU_IMG, "old kernel"));

	/* put on */
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	KT_ASSERT(!noted());
	KT_ASSERT(rec_is(SU_SYS, 0, DOC("new system")));
	KT_ASSERT(rec_is(SU_SYS, 1, "NEW-SYSTEM-RECORD, LONGER"));
	/* the list of the system's objects the volume keeps is the package's */
	manifest(man, "R9.999", SU_MACH, SU_ARCH, "system");
	KT_ASSERT(rec_is(SYSDEF_SYSTEM_BOX, 1, man));
	{
		UB	*res;
		SZ	rn = 0;

		(void)ts_str_to_uuid(SU_SYS, &u);
		res = knl_obj_res(&u, (CONST UB *)"_0_0.png", &rn);
		KT_ASSERT(same(res, rn, "a resource"));
		if ( res != NULL ) Kfree(res);
		KT_ASSERT_ER(ob_ref_obj(&u, &r), E_OK);
		KT_ASSERT(kt_name_is(&u, "更新の試験・新しいシステム"));
	}
	KT_ASSERT(rec_is(SU_KEEP, 0, DOC("mine")));
	KT_ASSERT(rec_is(SU_KEEP, 1, "PERSON'S SETTINGS"));
	(void)ts_str_to_uuid(SU_KEEP, &u);
	KT_ASSERT_ER(ob_ref_obj(&u, &r), E_OK);
	KT_ASSERT(kt_name_is(&u, "更新の試験・利用者"));
	KT_ASSERT(rec_is(SU_NEW, 0, DOC("brand new")));
	KT_ASSERT(rec_is(SU_NEW, 1, "NEW OBJECT"));
	(void)ts_str_to_uuid(SU_NEW, &u);
	KT_ASSERT(knl_obj_refs(&u) >= 1);		/* the box links to it */
	n = links_of(SU_BOX, ids, 8);
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT(has_link(ids, n, SU_SYS) && has_link(ids, n, SU_MINE) && has_link(ids, n, SU_NEW));
	KT_ASSERT(rec_is(SU_MINE, 0, DOC("mine too")));	/* not the package's: not touched */
	(void)ts_str_to_uuid(SU_BOX, &u);
	KT_ASSERT_ER(ob_ref_obj(&u, &r), E_OK);
	KT_ASSERT(kt_name_is(&u, "更新の試験・箱"));
	dev0 = knl_obj_record(&devu, 1, &dn0);
	KT_ASSERT(dev0 != NULL && dn0 == dn1 && dev1 != NULL);
	if ( dev0 != NULL && dev1 != NULL && dn0 == dn1 ) {
		for ( n = 0; n < (INT)dn0 && dev0[n] == dev1[n]; n++ ) ;
		KT_ASSERT_EQ(n, (INT)dn0);		/* the machine's settings as they were */
	}
	KT_ASSERT(file_is(SU_IMG, "new kernel, a longer one"));
	KT_ASSERT(file_is(SU_IMG ".old", "old kernel"));
	{
		T_FSTAT	st;

		KT_ASSERT(fs_stat(SU_IMG ".new", &st) < E_OK);
	}
	KT_ASSERT(file_is(SU_TXT, "the person's settings"));
	KT_ASSERT(file_is(SU_NEWTXT, "settings put where there were none"));

	/* again, told to: the same comes out, no link twice, the .old not the new one */
	KT_ASSERT_ER(dt_sysup_run(&pkg, TRUE), E_OK);
	KT_ASSERT_EQ(links_of(SU_BOX, ids, 8), 3);
	KT_ASSERT(file_is(SU_IMG ".old", "old kernel"));
	KT_ASSERT(rec_is(SU_KEEP, 1, "PERSON'S SETTINGS"));

	/*
	 * cut in the power after the objects, at the boot file's rename: the
	 * boot file and the system's object set back, the update noted in the
	 * system box, and done again at the start
	 */
	KT_ASSERT_ER(file_put(SU_IMG, "old kernel"), E_OK);	/* a boot file to be renamed, for the cut */
	dt_sysup_test(NULL, 0);
	KT_ASSERT_ER(dt_sysup_run(&pkg, TRUE), E_IO);
	dt_sysup_test(NULL, -1);
	{
		TS_UUID	np;

		KT_ASSERT(dt_sysup_noted(&np) && ts_uuid_cmp(&np, &pkg) == 0);
	}
	KT_ASSERT(!wm_dev_conf_get("SYSUP", v, sizeof(v)) || v[0] == 0);	/* not where anyone writes */
	KT_ASSERT_ER(file_put(SU_IMG, "old kernel"), E_OK);
	KT_ASSERT_ER(file_put(SU_IMG ".new", "new ker"), E_OK);	/* written short */
	(void)ts_str_to_uuid(SU_SYS, &u);
	KT_ASSERT_ER(knl_obj_record_put(&u, 1, OB_RT_SYSDATA, 0, (CONST UB *)"OLD-SYSTEM-RECORD", 17), E_OK);
	dt_sysup_resume(NULL);
	KT_ASSERT(!noted());
	KT_ASSERT(rec_is(SU_SYS, 1, "NEW-SYSTEM-RECORD, LONGER"));
	KT_ASSERT(file_is(SU_IMG, "new kernel, a longer one"));
	KT_ASSERT(file_is(SU_IMG ".old", "old kernel"));
	KT_ASSERT(file_is(SU_TXT, "the person's settings"));

	/* a SYSUP line of the machine's settings, which any person may write: taken off, not acted on */
	{
		char	us[TS_UUID_STRLEN + 1];

		(void)ts_uuid_to_str(&pkg, us, sizeof(us));
		KT_ASSERT_ER(knl_obj_record_put(&u, 1, OB_RT_SYSDATA, 0, (CONST UB *)"OLD-SYSTEM-RECORD", 17), E_OK);
		KT_ASSERT_ER(wm_dev_conf_put("SYSUP", us), E_OK);
		dt_sysup_resume(NULL);
		KT_ASSERT(!wm_dev_conf_get("SYSUP", v, sizeof(v)) || v[0] == 0);
		KT_ASSERT(rec_is(SU_SYS, 1, "OLD-SYSTEM-RECORD"));
		KT_ASSERT(!noted());
	}

	/*
	 * the package written over after the update was agreed to and cut:
	 * the note's hash is not the package's, and nothing of it is put on
	 */
	KT_ASSERT_ER(knl_obj_record_put(&u, 1, OB_RT_SYSDATA, 0, (CONST UB *)"NEW-SYSTEM-RECORD, LONGER", 25), E_OK);
	KT_ASSERT_ER(file_put(SU_IMG, "old kernel"), E_OK);	/* a boot file to be renamed, for the cut */
	dt_sysup_test(NULL, 0);
	KT_ASSERT_ER(dt_sysup_run(&pkg, TRUE), E_IO);
	dt_sysup_test(NULL, -1);
	KT_ASSERT(noted());
	KT_ASSERT(pkg_poke(&pkg, "NEW OBJECT", "BAD OBJECT"));
	KT_ASSERT_ER(knl_obj_record_put(&u, 1, OB_RT_SYSDATA, 0, (CONST UB *)"OLD-SYSTEM-RECORD", 17), E_OK);
	dt_sysup_resume(NULL);
	KT_ASSERT(!noted());
	KT_ASSERT(rec_is(SU_SYS, 1, "OLD-SYSTEM-RECORD"));
	KT_ASSERT(rec_is(SU_NEW, 1, "NEW OBJECT"));
	KT_ASSERT(pkg_poke(&pkg, "BAD OBJECT", "NEW OBJECT"));

	/* the steps one request at a time, as システム環境設定 asks for them, and only by who began */
	{
		INT	done = 0;

		KT_ASSERT_ER(dt_sysup_begin(&pkg, TRUE, 7, &total), E_OK);
		KT_ASSERT(total > 0);
		/* while it is under way, nobody writes the package */
		KT_ASSERT(!pkg_poke(&pkg, "NEW OBJECT", "BAD OBJECT"));
		KT_ASSERT_ER(dt_sysup_step(8, &done, &total), E_OACV);
		while ( done < total ) {
			ER	er = dt_sysup_step(7, &done, &total);

			KT_ASSERT_ER(er, E_OK);
			if ( er < E_OK ) break;
		}
		KT_ASSERT_ER(dt_sysup_step(7, &done, &total), E_NOEXS);
		KT_ASSERT(!noted());
		KT_ASSERT(rec_is(SU_SYS, 1, "NEW-SYSTEM-RECORD, LONGER"));
	}

	(void)ob_del_obj(&pkg);
	if ( dev0 != NULL ) Kfree(dev0);
	if ( dev1 != NULL ) Kfree(dev1);
	clean();
}

/*
 * A program of the system's in the system's package: its metadata, with
 * the version made R9 of it, and its records as they are with one more.
 * Put on, the registry knows the program by the new version, under the
 * same object, and its executable is as it was. Put back after.
 */
LOCAL void test_sysup_program( void )
{
	static char	man[512];
	TS_UUID		clk, pkg;
	CONST DTPROG	*pp;
	T_OBREF		r;
	UB		*meta = NULL, *nmeta = NULL, *r0 = NULL, *r1 = NULL;
	SZ		msz = 0, n0 = 0, n1 = 0;
	INT		k;
	BOOL		bumped = FALSE;

	if ( ts_str_to_uuid(SYSDEF_PROG_CLOCK, &clk) < E_OK || ob_ref_obj(&clk, &r) < E_OK ) {
		KT_SKIP("no clock program");
	}
	(void)dt_prog_start();
	pp = dt_prog_find((CONST UB *)"clock");
	KT_ASSERT(pp != NULL && !pp->builtin);
	if ( pp == NULL ) return;
	meta = knl_obj_meta(&clk, &msz);
	r0 = knl_obj_record(&clk, 0, &n0);
	r1 = knl_obj_record(&clk, 1, &n1);
	nmeta = ( meta != NULL ) ? (UB *)Kmalloc(msz) : NULL;
	KT_ASSERT(meta != NULL && r0 != NULL && r1 != NULL && nmeta != NULL);
	if ( meta == NULL || r0 == NULL || r1 == NULL || nmeta == NULL ) goto out;
	knl_memcpy(nmeta, meta, msz);
	for ( k = 0; k + 6 <= (INT)msz; k++ ) {
		if ( nmeta[k] == '"' && nmeta[k + 1] == 'R' && nmeta[k + 2] >= '0' && nmeta[k + 2] <= '8'
		  && nmeta[k + 3] == '.' ) {
			nmeta[k + 2] = '9';
			bumped = TRUE;
		}
	}
	KT_ASSERT(bumped);

	nent = 0;
	ent_bytes(SYSDEF_PROG_CLOCK, ".json", nmeta, msz, OB_RT_SYSDATA);
	ent_bytes(SYSDEF_PROG_CLOCK, "_0.xtad", r0, n0, OB_RT_TAD);
	ent_bytes(SYSDEF_PROG_CLOCK, "_1.bin", r1, n1, OB_RT_PROG);
	ent(SYSDEF_PROG_CLOCK, "_2.bin", "SYSUP-CLOCK-RECORD", OB_RT_SYSDATA);
	knl_strcpy(man, "{\"format\":1,\"kind\":\"system\",\"id\":\"tessronos\",\"name\":\"TessronOS\","
		   "\"version\":\"R9.999\",\"machine\":\"" SU_MACH "\",\"arch\":\"" SU_ARCH "\","
		   "\"objects\":[\"" SYSDEF_PROG_CLOCK "\"],\"keep\":[],\"links\":[],\"boot\":[],\"bootkeep\":[]}");
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	(void)ob_del_obj(&pkg);

	pp = dt_prog_find((CONST UB *)"clock");
	KT_ASSERT(pp != NULL && pp->version[1] == '9' && ts_uuid_cmp(&pp->uuid, &clk) == 0);
	if ( pp != NULL ) tm_printf((UB *)"ktest sysup: the clock is %s\n", pp->version);
	KT_ASSERT(rec_is(SYSDEF_PROG_CLOCK, 2, "SYSUP-CLOCK-RECORD"));
	{
		SZ	nn = 0;
		UB	*now = knl_obj_record(&clk, 1, &nn);

		KT_ASSERT(now != NULL && nn == n1);
		for ( k = 0; now != NULL && nn == n1 && k < (INT)n1 && now[k] == r1[k]; k++ ) ;
		KT_ASSERT_EQ(k, (INT)n1);
		if ( now != NULL ) Kfree(now);
	}

	/* put back: the metadata it had, the record more taken out */
	{
		ID	key;

		KT_ASSERT_ER(knl_obj_meta_put(&clk, meta, msz), E_OK);
		key = ob_opn_obj(&clk, OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
		KT_ASSERT(key > 0);
		if ( key > 0 ) {
			KT_ASSERT_ER(ob_del_rec(key, 2), E_OK);
			ob_cls_obj(key);
		}
		dt_prog_reread();
	}
out:
	if ( meta != NULL ) Kfree(meta);
	if ( nmeta != NULL ) Kfree(nmeta);
	if ( r0 != NULL ) Kfree(r0);
	if ( r1 != NULL ) Kfree(r1);
}

/* ---------------------------------------------------------------- the PC's boot files */

/*
 * A boot partition of its own below /boot, as an ESP of a PC the system
 * was put on with システム登録 beside Windows: \EFI\TESSRON\ holds the
 * loader, the kernel, the settings and INSTALL.TXT, \EFI\BOOT\ the
 * loader of Windows.
 */
#define R		"/boot/sutestrt"
#define R_TS		R "/EFI/TESSRON"
#define R_BOOT		R "/EFI/BOOT"
#define R_LOADER	R_TS "/BOOTX64.EFI"
#define R_KERNEL	R_TS "/tessronos.elf"
#define R_CMDLINE	R_TS "/cmdline.txt"
#define R_INSTALL	R_TS "/INSTALL.TXT"
#define R_FALLBACK	R_BOOT "/BOOTX64.EFI"

#define OLD_LOADER	"MZ old TessronOS loader"
#define NEW_LOADER	"MZ new TessronOS loader"
#define WIN_LOADER	"MZ Windows Boot Manager"
#define OLD_KERNEL	"old kernel"
#define NEW_KERNEL	"new kernel, the one to start"
#define PERSON_CMD	"video=1280x800"

/* Kilobytes of the ESP of a Surface Go 2 that Windows set up, and of what is on it, scaled down 64 times */
#define ESP_SCALE	64
#define ESP_BYTES	( 200ULL * 1024 * 1024 )	/* nvmea0: 409600 sectors */
#define ESP_WINDOWS	( 35ULL * 1024 * 1024 )		/* \EFI\Microsoft\ and \EFI\Boot\ */
#define ESP_KERNEL	( 69ULL * 1024 * 1024 )		/* tessronos.elf */
#define ESP_RECORDS	( 4ULL * 1024 * 1024 )		/* the loader's records, LOADER.TXT, HW.TXT, ACPI\ */

LOCAL CONST char * CONST r_files[] = {
	R_LOADER, R_KERNEL, R_CMDLINE, R_INSTALL, R_FALLBACK, R "/tessronos.elf", R "/init.elf",
	R "/cmdline.txt", R "/EFI/TESSRON/init.elf", NULL
};

LOCAL void r_clean( void )
{
	char	p[96];
	INT	i;

	for ( i = 0; r_files[i] != NULL; i++ ) {
		knl_strcpy(p, r_files[i]);
		(void)fs_unlink(p);
		knl_strcat(p, ".new");
		(void)fs_unlink(p);
		knl_strcpy(p, r_files[i]);
		knl_strcat(p, ".old");
		(void)fs_unlink(p);
	}
	(void)fs_rmdir(R_TS);
	(void)fs_rmdir(R_BOOT);
	(void)fs_rmdir(R "/EFI");
	(void)fs_rmdir(R);
}

/* n bytes of c written to path */
LOCAL ER file_fill( CONST char *path, UB c, SZ n )
{
	UB	*b = (UB *)Kmalloc(n);
	INT	fd;
	ER	er;

	if ( b == NULL ) return E_NOMEM;
	knl_memset(b, c, n);
	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
	er = ( fd >= 0 && fs_write(fd, b, n) == (INT)n ) ? E_OK : E_IO;
	if ( fd >= 0 ) fs_close(fd);
	Kfree(b);
	return er;
}

LOCAL BOOL gone( CONST char *path )
{
	T_FSTAT	st;

	return (BOOL)( fs_stat(path, &st) < E_OK );
}

/*
 * The file the UEFI loader reads, looked for as it looks (loader.c
 * read_near): in \EFI\TESSRON\ (its own directory, and the next) and
 * the root, in each NAME, NAME.new, NAME.old. Whether what it reads is s.
 */
LOCAL BOOL loader_reads( CONST char *name, CONST char *s )
{
	static CONST char * CONST dirs[] = { R "/EFI/TESSRON/", R "/" };
	static CONST char * CONST tails[] = { "", ".new", ".old" };
	char	p[96];
	T_FSTAT	st;
	INT	i, j;

	for ( i = 0; i < 2; i++ ) {
		for ( j = 0; j < 3; j++ ) {
			knl_strcpy(p, dirs[i]);
			knl_strcat(p, name);
			knl_strcat(p, tails[j]);
			if ( fs_stat(p, &st) >= E_OK ) return file_is(p, s);
		}
	}
	return FALSE;
}

/* The ESP as システム登録 left it beside Windows, with the update before's .old when old_k */
LOCAL ER r_setup( SZ old_k )
{
	ER	er;

	r_clean();
	(void)fs_mkdir(R);
	(void)fs_mkdir(R "/EFI");
	(void)fs_mkdir(R_TS);
	(void)fs_mkdir(R_BOOT);
	er = file_put(R_INSTALL, "TessronOS installed by システム登録\r\nmode=coexist\r\n");
	if ( er >= E_OK ) er = file_put(R_LOADER, OLD_LOADER);
	if ( er >= E_OK ) er = file_put(R_KERNEL, OLD_KERNEL);
	if ( er >= E_OK ) er = file_put(R_CMDLINE, PERSON_CMD);
	if ( er >= E_OK ) er = file_put(R_FALLBACK, WIN_LOADER);
	if ( er >= E_OK && old_k > 0 ) er = file_fill(R_KERNEL ".old", 'o', old_k);
	return er;
}

/* package.json of a package of the PC's boot files only */
LOCAL void manifest_boot( char *m )
{
	knl_strcpy(m, "{\"format\":1,\"kind\":\"system\",\"id\":\"tessronos\",\"name\":\"TessronOS\","
		   "\"version\":\"R9.999\",\"machine\":\"" SU_MACH "\",\"arch\":\"" SU_ARCH "\",\"objects\":[],"
		   "\"boot\":[\"EFI/BOOT/BOOTX64.EFI\",\"tessronos.elf\",\"init.elf\"],"
		   "\"bootkeep\":[\"cmdline.txt\"]}");
}

/*
 * Put on a PC installed beside Windows, the boot files go to \EFI\TESSRON\
 * and Windows's \EFI\BOOT\BOOTX64.EFI is left as it is; nothing is put at
 * the root. On one installed on the whole disk, \EFI\BOOT\BOOTX64.EFI is
 * TessronOS's and is updated as well.
 */
LOCAL void test_sysup_installed( void )
{
	static char	man[512];
	TS_UUID		pkg;

	KT_ASSERT_ER(r_setup(0), E_OK);
	(void)wm_dev_conf_put("SYSUP", "");
	nent = 0;
	ent("boot/", "EFI/BOOT/BOOTX64.EFI", NEW_LOADER, OB_RT_SYSDATA);
	ent("boot/", "tessronos.elf", NEW_KERNEL, OB_RT_SYSDATA);
	ent("boot/", "init.elf", "init", OB_RT_SYSDATA);
	ent("boot/", "cmdline.txt", "video=default", OB_RT_SYSDATA);
	manifest_boot(man);
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);

	dt_sysup_test(R, -1);
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	KT_ASSERT(file_is(R_LOADER, NEW_LOADER));
	KT_ASSERT(file_is(R_LOADER ".old", OLD_LOADER));
	KT_ASSERT(file_is(R_KERNEL, NEW_KERNEL));
	KT_ASSERT(file_is(R_KERNEL ".old", OLD_KERNEL));
	KT_ASSERT(gone(R_KERNEL ".new") && gone(R_LOADER ".new"));
	KT_ASSERT(file_is(R_CMDLINE, PERSON_CMD));
	KT_ASSERT(file_is(R_FALLBACK, WIN_LOADER));		/* Windows's, not written */
	KT_ASSERT(gone(R_FALLBACK ".new") && gone(R_FALLBACK ".old"));
	KT_ASSERT(gone(R "/tessronos.elf") && gone(R "/init.elf") && gone(R "/cmdline.txt"));
	KT_ASSERT(gone(R "/EFI/TESSRON/init.elf"));
	KT_ASSERT(loader_reads("tessronos.elf", NEW_KERNEL));

	/* installed on the whole disk: \EFI\BOOT\ has TessronOS's loader too */
	KT_ASSERT_ER(file_put(R_FALLBACK, OLD_LOADER), E_OK);
	KT_ASSERT_ER(dt_sysup_run(&pkg, TRUE), E_OK);
	KT_ASSERT(file_is(R_FALLBACK, NEW_LOADER));
	KT_ASSERT(file_is(R_FALLBACK ".old", OLD_LOADER));
	KT_ASSERT(file_is(R_LOADER, NEW_LOADER));
	KT_ASSERT(file_is(R_KERNEL ".old", OLD_KERNEL));	/* the same kernel: the .old kept */

	dt_sysup_test(NULL, -1);
	(void)ob_del_obj(&pkg);
	r_clean();
}

/*
 * A root of 120 bytes, past the 40 once taken, with paths below it past
 * the 96 they were once cut to: the boot files go where they belong,
 * whole. A root so long that its paths cannot be paths is said and not
 * written below.
 */
#define LR		"/boot/sutest_long_root_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define LR_TS		LR "/EFI/TESSRON"

LOCAL void test_sysup_long_root( void )
{
	static char	man[512];
	TS_UUID		pkg;
	ER		er;

	KT_ASSERT(sizeof(LR) - 1 >= 120);
	KT_ASSERT(sizeof(LR_TS "/tessronos.elf") - 1 > 96);
	(void)fs_mkdir(LR);
	(void)fs_mkdir(LR "/EFI");
	(void)fs_mkdir(LR_TS);
	(void)fs_mkdir(LR "/EFI/BOOT");
	er = file_put(LR_TS "/INSTALL.TXT", "TessronOS installed by システム登録\r\nmode=coexist\r\n");
	if ( er >= E_OK ) er = file_put(LR_TS "/BOOTX64.EFI", OLD_LOADER);
	if ( er >= E_OK ) er = file_put(LR_TS "/tessronos.elf", OLD_KERNEL);
	if ( er >= E_OK ) er = file_put(LR "/EFI/BOOT/BOOTX64.EFI", WIN_LOADER);
	KT_ASSERT_ER(er, E_OK);
	(void)wm_dev_conf_put("SYSUP", "");
	nent = 0;
	ent("boot/", "EFI/BOOT/BOOTX64.EFI", NEW_LOADER, OB_RT_SYSDATA);
	ent("boot/", "tessronos.elf", NEW_KERNEL, OB_RT_SYSDATA);
	manifest_boot(man);
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);

	dt_sysup_test(LR, -1);
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	KT_ASSERT(file_is(LR_TS "/tessronos.elf", NEW_KERNEL));
	KT_ASSERT(file_is(LR_TS "/tessronos.elf.old", OLD_KERNEL));
	KT_ASSERT(file_is(LR_TS "/BOOTX64.EFI", NEW_LOADER));
	KT_ASSERT(file_is(LR "/EFI/BOOT/BOOTX64.EFI", WIN_LOADER));
	dt_sysup_test(NULL, -1);
	(void)ob_del_obj(&pkg);

	(void)fs_unlink(LR_TS "/tessronos.elf");
	(void)fs_unlink(LR_TS "/tessronos.elf.old");
	(void)fs_unlink(LR_TS "/BOOTX64.EFI");
	(void)fs_unlink(LR_TS "/BOOTX64.EFI.old");
	(void)fs_unlink(LR_TS "/INSTALL.TXT");
	(void)fs_unlink(LR "/EFI/BOOT/BOOTX64.EFI");
	(void)fs_rmdir(LR "/EFI/BOOT");
	(void)fs_rmdir(LR_TS);
	(void)fs_rmdir(LR "/EFI");
	(void)fs_rmdir(LR);
}

/*
 * A cut in the power at each rename of the commit: the loader is always
 * there for the firmware, the kernel always readable by the loader (the
 * old one or the new, between the kernel's two renames the new from
 * tessronos.elf.new), and the next start finishes the update.
 */
LOCAL void test_sysup_cut( void )
{
	static char	man[512];
	TS_UUID		pkg;
	INT		cut;

	nent = 0;
	ent("boot/", "EFI/BOOT/BOOTX64.EFI", NEW_LOADER, OB_RT_SYSDATA);
	ent("boot/", "tessronos.elf", NEW_KERNEL, OB_RT_SYSDATA);
	ent("boot/", "init.elf", "init", OB_RT_SYSDATA);
	ent("boot/", "cmdline.txt", "video=default", OB_RT_SYSDATA);
	manifest_boot(man);
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);

	for ( cut = 0; cut < 3; cut++ ) {		/* the loader's one rename, the kernel's two */
		KT_ASSERT_ER(r_setup(0), E_OK);
		(void)wm_dev_conf_put("SYSUP", "");
		dt_sysup_test(R, cut);
		KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_IO);
		KT_ASSERT(noted());
		KT_ASSERT(file_is(R_LOADER, ( cut == 0 ) ? OLD_LOADER : NEW_LOADER));
		KT_ASSERT(loader_reads("tessronos.elf", ( cut < 2 ) ? OLD_KERNEL : NEW_KERNEL));
		if ( cut == 2 ) {
			KT_ASSERT(gone(R_KERNEL));		/* between the two renames */
			KT_ASSERT(file_is(R_KERNEL ".new", NEW_KERNEL));
		}
		KT_ASSERT(loader_reads("cmdline.txt", PERSON_CMD));

		dt_sysup_test(R, -1);
		dt_sysup_resume(NULL);
		KT_ASSERT(!noted());
		KT_ASSERT(file_is(R_LOADER, NEW_LOADER));
		KT_ASSERT(file_is(R_LOADER ".old", OLD_LOADER));
		KT_ASSERT(file_is(R_KERNEL, NEW_KERNEL));
		KT_ASSERT(file_is(R_KERNEL ".old", OLD_KERNEL));
		KT_ASSERT(gone(R_KERNEL ".new"));
		KT_ASSERT(file_is(R_FALLBACK, WIN_LOADER));
		tm_printf((UB *)"ktest sysup: cut after %d renames, put right at the start\n", cut);
	}

	/* a cut between the kernel's two renames, then another package: the old kernel put back first */
	KT_ASSERT_ER(r_setup(0), E_OK);
	KT_ASSERT_ER(fs_rename(R_KERNEL, R_KERNEL ".old"), E_OK);
	KT_ASSERT_ER(file_put(R_KERNEL ".new", "another update's kernel"), E_OK);
	dt_sysup_test(R, -1);
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	KT_ASSERT(file_is(R_KERNEL, NEW_KERNEL));
	KT_ASSERT(file_is(R_KERNEL ".old", OLD_KERNEL));

	(void)wm_dev_conf_put("SYSUP", "");
	dt_sysup_test(NULL, -1);
	(void)ob_del_obj(&pkg);
	r_clean();
}

/*
 * The room the update asks of the ESP, at sizes 1/64 of a Surface Go 2's:
 * a 200 MB ESP of Windows with a 69 MB kernel in \EFI\TESSRON\ has room for
 * the new kernel once (the room asked before, the twice of every boot
 * file, it does not have), and with the .old of the update before left,
 * room for nothing but what deleting that .old frees.
 */
LOCAL void test_sysup_room( void )
{
	static char	man[512];
	SZ		k = (SZ)( ESP_KERNEL / ESP_SCALE );
	UD		free1 = ( ESP_BYTES - ESP_WINDOWS - ESP_KERNEL - ESP_RECORDS ) / ESP_SCALE;
	UD		free2 = free1 - ESP_KERNEL / ESP_SCALE;
	UD		need = 0, room = 0;
	UB		*kern;
	TS_UUID		pkg;

	kern = (UB *)Kmalloc(k + 1);
	KT_ASSERT(kern != NULL);
	if ( kern == NULL ) return;
	knl_memset(kern, 'n', k);
	kern[k] = 0;
	nent = 0;
	ent("boot/", "EFI/BOOT/BOOTX64.EFI", NEW_LOADER, OB_RT_SYSDATA);
	ent("boot/", "tessronos.elf", (CONST char *)kern, OB_RT_SYSDATA);
	ent("boot/", "init.elf", "init", OB_RT_SYSDATA);
	ent("boot/", "cmdline.txt", "video=default", OB_RT_SYSDATA);
	manifest_boot(man);
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);
	Kfree(kern);

	KT_ASSERT_ER(r_setup(0), E_OK);
	KT_ASSERT_ER(file_fill(R_KERNEL, 'k', k), E_OK);
	dt_sysup_test(R, -1);
	KT_ASSERT_ER(dt_sysup_need(&pkg, &need, &room), E_OK);
	tm_printf((UB *)"ktest sysup: ESP 200 MB / %d: %d KB free, %d KB needed (twice the files: %d KB)\n",
		  ESP_SCALE, (INT)( free1 / 1024 ), (INT)( need / 1024 ), (INT)( 2 * k / 1024 ));
	KT_ASSERT(need >= (UD)k);
	KT_ASSERT(need <= free1);
	KT_ASSERT(2 * (UD)k > free1);			/* what was asked before would not fit */

	KT_ASSERT_ER(file_fill(R_KERNEL ".old", 'o', k), E_OK);
	KT_ASSERT_ER(dt_sysup_need(&pkg, &need, &room), E_OK);
	tm_printf((UB *)"ktest sysup: with the .old left: %d KB free, %d KB needed\n",
		  (INT)( free2 / 1024 ), (INT)( need / 1024 ));
	KT_ASSERT(need <= free2);

	/* and it is put on so */
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	{
		T_FSTAT	st;

		KT_ASSERT(fs_stat(R_KERNEL, &st) >= E_OK && st.size == (UD)k);
		KT_ASSERT(fs_stat(R_KERNEL ".old", &st) >= E_OK && st.size == (UD)k);
	}
	KT_ASSERT(file_is(R_FALLBACK, WIN_LOADER));

	dt_sysup_test(NULL, -1);
	(void)ob_del_obj(&pkg);
	r_clean();
}

/*
 * The links an update could not give (dt_sysup_fill). The update is done
 * by the system before it: a box of "links" is given a link only to an
 * object that system has, and one the package does not hold -- as one
 * the new kernel keeps, proc -- is passed over. The first start of the
 * new version gives the box the links of the list's "outer_links" it
 * lacks, once: a start after it, and after the person took one away,
 * changes nothing.
 */
#define SU_OUT		"01a0d8c4-5fa0-7a06-8b06-00000005fa06"	/* one the package links to and does not hold */
#define SU_FILL_SUB	0x5346		/* dtsysup.c: the system box's note of the links filled */

#define BOX_OUT	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>" \
	"<link id=\"" SU_SYS "_0.xtad\" vobjid=\"01a0d8c4-5fa1-7a01-8b01-00000005fa11\" vobjleft=\"8\" vobjtop=\"8\" vobjright=\"248\" vobjbottom=\"33\" height=\"25\" chsz=\"14\"/>" \
	"<link id=\"" SU_OUT "_0.xtad\" vobjid=\"01a0d8c4-5fa1-7a06-8b06-00000005fa16\" vobjleft=\"8\" vobjtop=\"40\" vobjright=\"248\" vobjbottom=\"65\" height=\"25\" chsz=\"14\"/>" \
	"</figure></tad>"

/* package.json of a system's package whose box links to SU_OUT, which it does not hold */
LOCAL void manifest_out( char *m, CONST char *ver )
{
	knl_strcpy(m, "{\"format\":1,\"kind\":\"system\",\"id\":\"tessronos\",\"name\":\"TessronOS\",\"version\":\"");
	knl_strcat(m, ver);
	knl_strcat(m, "\",\"machine\":\"" SU_MACH "\",\"arch\":\"" SU_ARCH "\","
		   "\"objects\":[\"" SU_SYS "\",\"" SU_BOX "\"],\"keep\":[],\"links\":[\"" SU_BOX "\"],"
		   "\"outer_links\":{\"" SU_BOX "\":[\"" SU_OUT "\"]},\"boot\":[],\"bootkeep\":[]}");
}

/* The system box's note of the links filled: its record, -1 none */
LOCAL INT fill_rec( void )
{
	TS_UUID	box;
	T_OBREC	*rec = NULL;
	INT	n, i, at = -1;

	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK ) return -1;
	n = knl_obj_records_all(&box, &rec);
	for ( i = 0; i < n; i++ ) {
		if ( rec[i].rt == OB_RT_SYSDATA && rec[i].sub == SU_FILL_SUB && rec[i].recno > 1 ) at = rec[i].recno;
	}
	if ( rec != NULL ) Kfree(rec);
	return at;
}

/* The note taken off, as on a system the new version has not started on yet */
LOCAL void fill_drop( void )
{
	TS_UUID	box;
	INT	at = fill_rec();
	ID	k;

	if ( at < 0 || ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box) < E_OK ) return;
	k = ob_opn_obj(&box, OB_OP_WRITE | OB_OP_RECORD);
	if ( k > 0 ) {
		(void)ob_del_rec(k, at);
		ob_cls_obj(k);
	}
}

LOCAL void test_sysup_fill( void )
{
	static char	man[1024], ver[24];
	TS_UUID		pkg, box, out, sb;
	UB		text[DT_TEXT_MAX], *note = NULL;
	SZ		notesz = 0;
	INT		n, at;
	TS_UUID		ids[8];

	clean();
	(void)del_us(SU_OUT, TRUE);
	(void)ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &box);
	(void)ts_str_to_uuid(SU_OUT, &out);
	at = fill_rec();
	if ( at >= 0 ) note = knl_obj_record(&box, at, &notesz);	/* this start's, put back after */

	/* the system as it was: the box links to its object and to the person's */
	KT_ASSERT_ER(mk_object(SU_SYS, "更新の試験・システム", DOC("old system"), NULL), E_OK);
	KT_ASSERT_ER(mk_object(SU_MINE, "更新の試験・利用者の実身", DOC("mine too"), NULL), E_OK);
	KT_ASSERT_ER(mk_object(SU_BOX, "更新の試験・箱", BOX_OLD, NULL), E_OK);

	/* the package: its box links to SU_OUT too, which neither it holds nor the system has */
	nent = 0;
	ent(SU_SYS, ".json", "{\"name\":\"更新の試験・新しいシステム\"}", OB_RT_SYSDATA);
	ent(SU_SYS, "_0.xtad", DOC("new system"), OB_RT_TAD);
	ent(SU_BOX, ".json", "{\"name\":\"更新の試験・新しい箱\",\"tessronos\":{\"update\":\"links\"}}", OB_RT_SYSDATA);
	ent(SU_BOX, "_0.xtad", BOX_OUT, OB_RT_TAD);
	manifest_out(man, "R9.999");
	KT_ASSERT_ER(pk_object(man, &pkg), E_OK);
	KT_ASSERT_ER(dt_sysup_check(&pkg, text, sizeof(text)), E_OK);
	for ( n = 0; text[7 + n] != 0 && text[7 + n] != '\t' && n < (INT)sizeof(ver) - 1; n++ ) ver[n] = (char)text[7 + n];
	ver[n] = 0;

	/* put on: the link to what the system does not have is passed over */
	KT_ASSERT_ER(dt_sysup_run(&pkg, FALSE), E_OK);
	KT_ASSERT(rec_is(SYSDEF_SYSTEM_BOX, 1, man));
	n = links_of(SU_BOX, ids, 8);
	KT_ASSERT_EQ(n, 2);
	KT_ASSERT(has_link(ids, n, SU_SYS) && has_link(ids, n, SU_MINE) && !has_link(ids, n, SU_OUT));

	/* the new version has the object (the new kernel keeps it); the list is still of another version */
	KT_ASSERT_ER(mk_object(SU_OUT, "更新の試験・カーネルの実身", DOC("kept by the kernel"), NULL), E_OK);
	fill_drop();
	KT_ASSERT_EQ(dt_sysup_fill(), 0);
	KT_ASSERT_EQ(links_of(SU_BOX, ids, 8), 2);

	/* the first start of the version the list is of: the link given, and the version noted */
	manifest_out(man, ver);
	KT_ASSERT_ER(knl_obj_record_put(&box, 1, OB_RT_SYSDATA, 0, (CONST UB *)man, s_len(man)), E_OK);
	KT_ASSERT_EQ(dt_sysup_fill(), 1);
	n = links_of(SU_BOX, ids, 8);
	KT_ASSERT_EQ(n, 3);
	KT_ASSERT(has_link(ids, n, SU_SYS) && has_link(ids, n, SU_MINE) && has_link(ids, n, SU_OUT));
	KT_ASSERT(fill_rec() > 1);
	tm_printf((UB *)"ktest sysup: the links of the first start of %s given\n", ver);

	/* a start after it: nothing changes */
	KT_ASSERT_EQ(dt_sysup_fill(), 0);
	KT_ASSERT_EQ(links_of(SU_BOX, ids, 8), 3);

	/* the person takes the link away: no start puts it back */
	(void)ts_str_to_uuid(SU_BOX, &sb);
	KT_ASSERT_ER(knl_obj_link_del(&sb, &out), E_OK);
	KT_ASSERT_EQ(dt_sysup_fill(), 0);
	n = links_of(SU_BOX, ids, 8);
	KT_ASSERT_EQ(n, 2);
	KT_ASSERT(!has_link(ids, n, SU_OUT));

	/* put back: the list (by man_back) and this start's note */
	(void)ob_del_obj(&pkg);
	man_back();
	fill_drop();
	if ( note != NULL ) {
		T_OBREC	*rec = NULL;

		at = knl_obj_records_all(&box, &rec);
		if ( rec != NULL ) Kfree(rec);
		(void)knl_obj_record_put(&box, at, OB_RT_SYSDATA, SU_FILL_SUB, note, notesz);
		Kfree(note);
	}
	clean();
	(void)del_us(SU_OUT, TRUE);
}

EXPORT void ktest_sysup( void )
{
	/* the list of the system's objects the volume keeps, put back after the packages made here */
	man_save();
	KT_RUN(test_sysup);
	KT_RUN(test_sysup_program);
	KT_RUN(test_sysup_installed);
	KT_RUN(test_sysup_cut);
	KT_RUN(test_sysup_room);
	KT_RUN(test_sysup_long_root);
	KT_RUN(test_sysup_fill);
	man_back();
	if ( man_was != NULL ) Kfree(man_was);
	man_was = NULL;
	man_wasn = 0;
}
