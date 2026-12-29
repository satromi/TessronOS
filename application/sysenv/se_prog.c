/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_prog.c
 *	システム環境設定: the programs and the trees of 〈バージョン〉: listed, their detail,
 *	deleted, and a package dropped installed or updated
 */

#include "sysenv_int.h"

LOCAL NAME64	*prog_name = NULL;
LOCAL TS_UUID	*prog_id = NULL;
EXPORT INT	nprog;

EXPORT PROGINFO	*prog_info = NULL;

/* ---------------------------------------------------------------- filled from what is */

/* A program object's metadata read: its name, id, kind, version */
LOCAL void prog_read( CONST TS_UUID *u, PROGINFO *pi )
{
	UB		*meta = NULL;
	T_JSON		root, tf, g, v;
	INT		asz;
	ID		key;

	memset(pi, 0, sizeof(*pi));
	key = ob_opn_obj(u, OB_OP_R);
	if ( key <= 0 ) return;
	/* the metadata whole, however long */
	asz = ob_atr_read(key, 0, &meta);
	if ( asz > 0 && js_parse(meta, asz, &root) >= E_OK
	  && js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "program", &g) >= E_OK ) {
		if ( js_get_str(&g, "name", (UB *)pi->name, sizeof(pi->name)) <= 0 ) {
			(void)js_get_str(&root, "name", (UB *)pi->name, sizeof(pi->name));
		}
		/* the id whole: never longer than the metadata it is in */
		if ( js_get(&g, "id", &v) >= E_OK && ( pi->id = (char *)malloc((size_t)asz + 1) ) != NULL
		  && js_str(&v, (UB *)pi->id, asz + 1) < 0 ) {
			free(pi->id);
			pi->id = NULL;
		}
		(void)js_get_str(&g, "kind", (UB *)pi->kind, sizeof(pi->kind));
		(void)js_get_str(&g, "version", (UB *)pi->version, sizeof(pi->version));
		{
			char	src[16];

			static CONST char	*CONST kept[] = SYSDEF_PROGS_KEPT;
			char			us[TS_UUID_STRLEN + 1];
			INT			i;

			pi->builtin = js_get_bool(&g, "builtin", FALSE);
			ts_uuid_text(u, us);
			for ( i = 0; i < (INT)( sizeof(kept) / sizeof(kept[0]) ); i++ ) {
				if ( strcmp(us, kept[i]) == 0 ) pi->kept = TRUE;
			}
			pi->system = (BOOL)( js_get_str(&g, "source", (UB *)src, sizeof(src)) > 0
					     && strcmp(src, "system") == 0 );
		}
		/* the functions of 〈機能〉 (tessronos.program.functions): their labels, every one */
		if ( js_get(&g, "functions", &v) >= E_OK && js_type(&v) == JS_ARRAY ) {
			T_JSON	it, lb;
			size_t	room = 1, at = 0;

			for ( it.s = NULL; js_next(&v, &it); ) {
				if ( js_get(&it, "label", &lb) >= E_OK && js_type(&lb) == JS_STRING ) room += (size_t)lb.len + 4;
			}
			pi->funcs = ( room > 1 ) ? (char *)malloc(room) : NULL;
			for ( it.s = NULL; pi->funcs != NULL && js_next(&v, &it); ) {
				INT	l;

				if ( js_get(&it, "label", &lb) < E_OK || js_type(&lb) != JS_STRING ) continue;
				if ( at > 0 ) {
					memcpy(pi->funcs + at, "、", 3);
					at += 3;
				}
				l = js_str(&lb, (UB *)pi->funcs + at, (INT)( room - at ));
				if ( l > 0 ) at += (size_t)l;
				else if ( at >= 3 ) at -= 3;
			}
			if ( pi->funcs != NULL && at == 0 ) {
				free(pi->funcs);
				pi->funcs = NULL;
			}
			if ( pi->funcs != NULL ) pi->funcs[at] = 0;
		}
	}
	free(meta);
	ob_cls_obj(key);
}

/*
 * A tree's top, as its record 1 says (package.json, "kind": "tree"):
 * its name, id, version, processor, files and objects. FALSE when u is
 * not the top of the tree its record 1 names.
 */
LOCAL BOOL tree_info( CONST TS_UUID *u, PROGINFO *pi )
{
	T_JSON	root, v;
	char	us[TS_UUID_STRLEN + 1], top[TS_UUID_STRLEN + 1], kind[16];
	INT	len;

	memset(pi, 0, sizeof(*pi));
	len = rec_of(u, 1);
	if ( len <= 0 || js_parse(text, len, &root) < E_OK
	  || js_get_str(&root, "kind", (UB *)kind, sizeof(kind)) <= 0 || strcmp(kind, "tree") != 0
	  || js_get_str(&root, "top", (UB *)top, sizeof(top)) != TS_UUID_STRLEN ) {
		return FALSE;
	}
	ts_uuid_text(u, us);
	if ( strcmp(us, top) != 0 ) {
		return FALSE;
	}
	(void)js_get_str(&root, "name", (UB *)pi->name, sizeof(pi->name));
	if ( js_get(&root, "id", &v) >= E_OK && ( pi->id = (char *)malloc((size_t)len + 1) ) != NULL
	  && js_str(&v, (UB *)pi->id, len + 1) < 0 ) {
		free(pi->id);
		pi->id = NULL;
	}
	(void)js_get_str(&root, "version", (UB *)pi->version, sizeof(pi->version));
	(void)js_get_str(&root, "arch", (UB *)pi->arch, sizeof(pi->arch));
	pi->files = (INT)js_get_num(&root, "files", 0);
	pi->bytes = js_get_num(&root, "bytes", 0);
	pi->objs = ( js_get(&root, "objects", &v) >= E_OK ) ? js_count(&v) : 0;
	pi->tree = TRUE;
	return TRUE;
}

/*
 * The trees "/" links to, after the n programs of the lists: those whose
 * UUID is of a tree (the first 48 bits 01a0d8c4-5d70, tools/mktpk.py) and
 * whose top keeps its package.json. How many were added.
 */
LOCAL INT trees_add( INT n )
{
	static CONST UB	pre[6] = { 0x01, 0xa0, 0xd8, 0xc4, 0x5d, 0x70 };
	TS_UUID		*tid, *ids;
	NAME64		*tnm, *nm;
	PROGINFO	*pi;
	INT		tn, j, m = 0;
	char		s[64];

	tn = box_links(SYSDEF_ROOT, &tid, &tnm);
	if ( tn <= 0 ) {
		free(tid);
		free(tnm);
		return 0;
	}
	ids = (TS_UUID *)realloc(prog_id, sizeof(TS_UUID) * (size_t)( n + tn ));
	if ( ids != NULL ) prog_id = ids;
	nm = (NAME64 *)realloc(prog_name, sizeof(NAME64) * (size_t)( n + tn ));
	if ( nm != NULL ) prog_name = nm;
	pi = (PROGINFO *)realloc(prog_info, sizeof(PROGINFO) * (size_t)( n + tn ));
	if ( pi != NULL ) prog_info = pi;
	for ( j = 0; ids != NULL && nm != NULL && pi != NULL && j < tn; j++ ) {
		PROGINFO	*t = &prog_info[n + m];

		if ( memcmp(tid[j].b, pre, sizeof(pre)) != 0 || !tree_info(&tid[j], t) ) {
			continue;
		}
		if ( t->name[0] == 0 ) snprintf(t->name, sizeof(t->name), "%s", tnm[j]);
		prog_id[n + m] = tid[j];
		/* the name, and the version against the right end, as a program's */
		snprintf(prog_name[n + m], sizeof(NAME64), "%s\t%s", t->name,
			 ( t->version[0] != 0 ) ? t->version : "－");
		m++;
	}
	free(tid);
	free(tnm);
	snprintf(s, sizeof(s), "sysenv: trees %d\n", (INT)m);
	DLOG(APP, (CONST UB *)s);
	return m;
}

EXPORT void fill_version( void )
{
	char	v[CF_VAL_MAX], s[CF_VAL_MAX * 2];
	INT	len = sys_rec(OB_SYS_INFO), i;
	TS_UUID	*ids;
	NAME64	*nm;
	PROGINFO *pi;
	INT	n;

	val_of(len, "NAME", v, sizeof(v));
	if ( len > 0 && cf_get(text, len, "VERSION", 0, s, sizeof(s)) ) {
		strncat(v, " ", sizeof(v) - strlen(v) - 1);
		strncat(v, s, sizeof(v) - strlen(v) - 1);
	}
	ui_set_text(&ui, P_VER_NAME, v);
	val_of(len, "KERNEL", v, sizeof(v));
	ui_set_text(&ui, P_VER_KERNEL, v);
	val_of(len, "BUILD", v, sizeof(v));
	ui_set_text(&ui, P_VER_BUILD, v);
	val_of(len, "BOARD", v, sizeof(v));
	ui_set_text(&ui, P_VER_BOARD, v);
	val_of(len, "CPU", v, sizeof(v));
	snprintf(s, sizeof(s), "%s ×", v);
	val_of(len, "CPUS", v, sizeof(v));
	strncat(s, v, sizeof(s) - strlen(s) - 1);
	{
		char	c[CF_VAL_MAX], w[48];

		/* the cores, where the processors are threads of fewer cores (a PC) */
		if ( len > 0 && cf_get(text, len, "CPU_CORES", 0, c, sizeof(c)) && strcmp(c, v) != 0 && cf_num(c, 0) > 0 ) {
			snprintf(w, sizeof(w), "（%sコア）", c);
			strncat(s, w, sizeof(s) - strlen(s) - 1);
		}
	}
	ui_set_text(&ui, P_VER_CPU, s);
	val_of(len, "MEMORY_MB", v, sizeof(v));
	snprintf(s, sizeof(s), "%sMB（空き ", v);
	val_of(len, "FREE_MB", v, sizeof(v));
	strncat(s, v, sizeof(s) - strlen(s) - 1);
	strncat(s, "MB）", sizeof(s) - strlen(s) - 1);
	ui_set_text(&ui, P_VER_MEM, s);

	/* every program of the program box, however many */
	n = box_links(SYSDEF_PROG_BOX, &ids, &nm);
	pi = (PROGINFO *)calloc((size_t)( ( n > 0 ) ? n : 1 ), sizeof(PROGINFO));
	if ( pi == NULL ) n = 0;
	free(prog_id);
	free(prog_name);
	for ( i = 0; prog_info != NULL && i < nprog; i++ ) {
		free(prog_info[i].id);
		free(prog_info[i].funcs);
	}
	free(prog_info);
	prog_id = ids;
	prog_name = nm;
	prog_info = pi;
	for ( i = 0; i < n; i++ ) {
		prog_read(&ids[i], &prog_info[i]);
		if ( prog_info[i].name[0] == 0 ) {
			snprintf(prog_info[i].name, sizeof(prog_info[i].name), "%s", prog_name[i]);
		}
		/* the name, and the version against the right end */
		snprintf(prog_name[i], sizeof(prog_name[i]), "%s\t%s", prog_info[i].name,
			 ( prog_info[i].version[0] != 0 ) ? prog_info[i].version : "－");
	}
	n += trees_add(n);
	nprog = n;
	names_of(P_PROGS, prog_name, n);
	ui_set_value(&ui, P_PROGS, 0);
}

/*
 * What the person kept as their answer to program object u's watching
 * and working other programs' windows (docs/design/10-display.md
 * 10.11.1): in their own object in USERS (tessronos.peek and the
 * program's UUID), each person's own; with none of theirs, the answer
 * the program object carries for everyone (tessronos.program.peekAnswer),
 * which the desktop takes back the same way. 1 allowed, 0 refused, -1
 * none kept (or the program does not say it would)
 */
LOCAL INT peek_kept( CONST TS_UUID *u )
{
	UB	b[8];
	char	path[64];
	SZ	asz = 0;
	TS_UUID	own;
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);
	INT	st = -1, given = -1;
	BOOL	wants;

	if ( key <= 0 ) return -1;
	wants = (BOOL)( ob_get_atv(key, (CONST UB *)"tessronos.program.peek", b, sizeof(b), &asz) >= E_OK
			&& asz == 4 && memcmp(b, "true", 4) == 0 );
	asz = 0;
	if ( ob_get_atv(key, (CONST UB *)"tessronos.program.peekAnswer", b, sizeof(b), &asz) >= E_OK
	  && asz == 1 && ( b[0] == '0' || b[0] == '1' ) ) {
		given = b[0] - '0';
	}
	ob_cls_obj(key);
	if ( !wants ) return -1;
	strcpy(path, "tessronos.peek.");
	ts_uuid_text(u, path + strlen(path));
	if ( ob_fnd_usr(NULL, OB_USR_FIND, &own) >= E_OK && ( key = ob_opn_obj(&own, OB_OP_ATRRD) ) > 0 ) {
		asz = 0;
		if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b), &asz) >= E_OK
		  && asz == 1 && ( b[0] == '0' || b[0] == '1' ) ) {
			st = b[0] - '0';
		}
		ob_cls_obj(key);
	}
	return ( st >= 0 ) ? st : given;
}

/* The answer kept taken back by the desktop: asked again the next time the program watches */
LOCAL void peek_revoke( INT k )
{
	T_DTANS	an;
	char	s[128];
	ER	er = desk_ask(DT_RQ_PEEK_OFF, &prog_id[k], 0, &an);

	snprintf(s, sizeof(s), "sysenv: peek answer of %s taken back %d\n", prog_info[k].id, (INT)er);
	DLOG(APP, (CONST UB *)s);
	tell(( er >= E_OK ) ? "許可の記録を取り消しました。"
			    : "許可の記録を取り消せませんでした。");
}

/*
 * The leave every TACL 付箋 keeps for the person taken back: the person's
 * seal key made anew (ob_seal_reset, design 8.7.5), so that no seal made
 * before fits, and each script asks again when it is run
 */
LOCAL void seal_reset( void )
{
	char	s[96];
	ER	er;

	if ( !confirm3("台本(TACLの付箋)に与えた許可を、すべて取り消します。",
		       "封印の鍵を作り直すので、どの付箋も次に動かすときに尋ねます。",
		       "取り消しますか", "取り消す") ) {
		return;
	}
	er = ob_seal_reset(NULL);
	snprintf(s, sizeof(s), "sysenv: seal key made anew %d\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	tell(( er >= E_OK ) ? "台本の許可をすべて取り消しました。" : "台本の許可を取り消せませんでした。");
}

/* A count with a comma every three digits */
LOCAL void count_text( char *s, size_t max, D v )
{
	char	d[32];
	INT	n, i, at = 0;

	n = snprintf(d, sizeof(d), "%lld", (long long)v);
	for ( i = 0; i < n && (size_t)at + 2 < max; i++ ) {
		if ( i > 0 && d[i - 1] != '-' && ( n - i ) % 3 == 0 ) s[at++] = ',';
		s[at++] = d[i];
	}
	s[at] = 0;
}

/* Bytes as the person reads them: MB, or KB when less */
LOCAL void bytes_text( char *s, size_t max, D v )
{
	char	c[32];

	if ( v >= 1024 * 1024 ) {
		count_text(c, sizeof(c), ( v + 512 * 1024 ) / ( 1024 * 1024 ));
		snprintf(s, max, "%sMB", c);
	} else {
		count_text(c, sizeof(c), ( v + 1023 ) / 1024);
		snprintf(s, max, "%sKB", c);
	}
}

/* A tree's 詳細情報: what its package.json says, where it is, and its top */
LOCAL void tree_detail( INT k )
{
	PROGINFO	*pi = &prog_info[k];
	char		l[7][128], us[TS_UUID_STRLEN + 1], fc[24], oc[24], bc[24], top[64], *idl = NULL;
	CONST char	*lp[7];
	size_t		n;
	INT		i;

	ts_uuid_text(&prog_id[k], us);
	count_text(fc, sizeof(fc), pi->files);
	count_text(oc, sizeof(oc), pi->objs);
	bytes_text(bc, sizeof(bc), pi->bytes);
	snprintf(l[0], sizeof(l[0]), "名前：%s", pi->name);
	snprintf(l[1], sizeof(l[1]), "バージョン：%s", ( pi->version[0] != 0 ) ? pi->version : "（なし）");
	snprintf(l[2], sizeof(l[2]), "識別子：%s", ( pi->id != NULL ) ? pi->id : "");
	snprintf(l[3], sizeof(l[3]), "種類：ファイルのツリー（%s用）", ( pi->arch[0] != 0 ) ? pi->arch : "不明");
	/* the top's own name, the path "/" reaches it by */
	top[0] = 0;
	(void)ob_ref_nam(&prog_id[k], (UB *)top, (SZ)sizeof(top), NULL);
	snprintf(l[4], sizeof(l[4]), "場所：/%s", ( top[0] != 0 ) ? top : pi->name);
	snprintf(l[5], sizeof(l[5]), "中身：ファイル%s個、%s（実身%s個）", fc, bc, oc);
	snprintf(l[6], sizeof(l[6]), "実身：%s", us);
	for ( i = 0; i < 7; i++ ) lp[i] = l[i];
	/* the id whole on its line, however long */
	n = ( pi->id != NULL ) ? strlen(pi->id) + 16 : 0;
	if ( n > 0 && ( idl = (char *)malloc(n) ) != NULL ) {
		snprintf(idl, n, "識別子：%s", pi->id);
		lp[2] = idl;
	}
	(void)ui_ask(&ui, PN_TREE, lp, 7);
	free(idl);
}

EXPORT void prog_detail( void )
{
	INT		k = ui_value(&ui, P_PROGS) - 1;
	PROGINFO	*pi;
	char		l[7][96], us[40];
	CONST char	*lp[8];
	INT		i, peek, ans, nl, pn;

	if ( k < 0 || k >= nprog ) {
		tell("アプリケーションかパッケージを選んでください。");
		return;
	}
	if ( prog_info[k].tree ) {
		tree_detail(k);
		return;
	}
	pi = &prog_info[k];
	for ( i = 0; i < 16; i++ ) {
		snprintf(us + i * 2 + ( i >= 4 ) + ( i >= 6 ) + ( i >= 8 ) + ( i >= 10 ), 3, "%02x",
			 prog_id[k].b[i]);
	}
	us[8] = us[13] = us[18] = us[23] = '-';
	us[36] = 0;
	snprintf(l[0], sizeof(l[0]), "名前：%s", pi->name);
	snprintf(l[1], sizeof(l[1]), "バージョン：%s", ( pi->version[0] != 0 ) ? pi->version : "（なし）");
	snprintf(l[2], sizeof(l[2]), "識別子：%s", ( pi->id != NULL ) ? pi->id : "");
	snprintf(l[3], sizeof(l[3]), "種類：%s",
		 ( strcmp(pi->kind, "accessory") == 0 ) ? "小物"
		 : ( strcmp(pi->kind, "utility") == 0 ) ? "道具" : "アプリケーション");
	snprintf(l[4], sizeof(l[4]), "実身：%s", us);
	snprintf(l[5], sizeof(l[5]), "%s", pi->builtin ? "システムに組み込み（削除できません）"
					   : pi->kept ? "システムに必要なもの（削除できません）"
					   : pi->system ? "システムのもの（削除できます）" : "追加したもの（削除できます）");
	peek = peek_kept(&prog_id[k]);
	snprintf(l[6], sizeof(l[6]), "ほかのプログラムの部品を見る：%s（記録あり）",
		 ( peek == 1 ) ? "許可" : "拒否");
	for ( i = 0; i < 7; i++ ) lp[i] = l[i];
	{
		/* the id whole on its line, however long */
		size_t	n = ( pi->id != NULL ) ? strlen(pi->id) + 16 : 0;
		char	*idl = ( n > 0 ) ? (char *)malloc(n) : NULL;
		/* the functions it declares, on a line of their own after the rest */
		size_t	fl = ( pi->funcs != NULL ) ? strlen(pi->funcs) + 16 : 0;
		char	*fnl = ( fl > 0 ) ? (char *)malloc(fl) : NULL;

		if ( idl != NULL ) {
			snprintf(idl, n, "識別子：%s", pi->id);
			lp[2] = idl;
		}
		nl = ( peek >= 0 ) ? 7 : 6;
		pn = ( peek >= 0 ) ? PN_PROG_PEEK : PN_PROG;
		if ( fnl != NULL ) {
			snprintf(fnl, fl, "機能：%s", pi->funcs);
			lp[nl++] = fnl;
			pn = ( peek >= 0 ) ? PN_PROG_PEEK_FN : PN_PROG_FN;
		}
		/* TACL: the leave its 付箋 keep, all taken back at once by a new seal key */
		if ( pi->id != NULL && strcmp(pi->id, "tacl") == 0 ) {
			pn = ( pn == PN_PROG ) ? PN_PROG_SEAL : ( pn == PN_PROG_FN ) ? PN_PROG_SEAL_FN
			   : ( pn == PN_PROG_PEEK ) ? PN_PROG_SEAL_PEEK : PN_PROG_SEAL_PEEK_FN;
		}
		/* an answer kept is shown, with the button that takes it back */
		ans = ui_ask(&ui, pn, lp, nl);
		free(idl);
		free(fnl);
	}
	if ( peek >= 0 && ans == B_PEEK_OFF ) peek_revoke(k);
	if ( ans == B_SEAL_RESET ) seal_reset();
}

/*
 * The steps of a tree's install or delete the desktop has begun, asked
 * for one after another (DT_PKG_STEP), with what is done and how far it
 * has come shown in a panel (PN_PKGRUN) until they are all done: what the
 * last answered, and in *p_done and *p_total the steps
 */
LOCAL ER pkg_steps( CONST TS_UUID *u, CONST char *l1, CONST char *l2, INT total, INT *p_done, INT *p_total )
{
	T_DTANS	an;
	T_OBNTM	m;
	UI	q;
	char	s[64], dc[24], tc[24];
	INT	done = 0, num = 0;
	BOOL	shown;
	ER	er;

	shown = (BOOL)( ui_dlg_open(&ui, PN_PKGRUN, &q) >= E_OK );
	if ( shown ) {
		ui_set_text(&q, 1, l1);
		ui_set_text(&q, 2, l2);
	}
	do {
		if ( shown ) {
			count_text(dc, sizeof(dc), done);
			count_text(tc, sizeof(tc), total);
			snprintf(s, sizeof(s), "%d％（%s／%s）", ( total > 0 ) ? done * 100 / total : 0, dc, tc);
			ui_set_text(&q, 3, s);
			/* what the panel told while the desktop worked, read and let go */
			while ( ui_wait(&ui, &m, 0) >= E_OK ) (void)ui_dlg_take(&q, &m, &num);
		}
		er = desk_req(DT_RQ_INSTALL, u, DT_PKG_STEP, 0, NULL, &an);
		done = (INT)an.how;
		total = (INT)an.flags;
	} while ( er >= E_OK && done < total );
	if ( shown ) ui_dlg_close(&q);
	*p_done = done;
	*p_total = total;
	return er;
}

/*
 * A tree's 削除: asked, then its objects deleted for good by the desktop
 * a step at a time (they are not 屑実身: a tree is put back by its
 * package), and its top taken out of "/"
 */
LOCAL void tree_delete( INT k )
{
	PROGINFO	*pi = &prog_info[k];
	T_DTANS		an;
	char		l1[160], l2[160], oc[24], s[192];
	INT		done = 0, total = 0;
	ER		er;

	snprintf(l1, sizeof(l1), "〈%s %s〉を削除します。", pi->name, pi->version);
	count_text(oc, sizeof(oc), pi->objs);
	snprintf(l2, sizeof(l2), "入れた実身%s個を消し、屑実身には残しません。", oc);
	if ( !confirm3(l1, l2, "削除しますか？", "削除") ) return;
	er = desk_req(DT_RQ_REMOVE, &prog_id[k], 0, DT_F_PKG_STEPS, NULL, &an);
	total = (INT)an.flags;
	if ( er >= E_OK && total > 0 ) {
		snprintf(l1, sizeof(l1), "〈%s %s〉を削除しています。", pi->name, pi->version);
		er = pkg_steps(&prog_id[k], l1, "途中で止まったときは、もう一度削除すると続きを行います。",
			       total, &done, &total);
	}
	snprintf(s, sizeof(s), "sysenv: tree remove %s %d of %d (%d)\n", ( pi->id != NULL ) ? pi->id : "",
		 done, total, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV && total == 0 ) {
		tell("パッケージを削除する権限がありません。");
	} else if ( er == E_BUSY ) {
		tell2("ほかのパッケージのインストールか削除が行われています。", "終わってから、もう一度削除してください。");
	} else if ( er < E_OK && er != E_ABORT && total > 0 ) {
		tell2("削除が途中で止まりました。", "もう一度削除すると続きを行います。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("削除できませんでした。");
	}
	fill_version();
}

EXPORT void prog_delete( void )
{
	INT		k = ui_value(&ui, P_PROGS) - 1;
	T_DTANS		an;
	char		l1[128], s[128];
	ER		er;

	if ( ui_sheet(&ui) != S_VERSION || k < 0 || k >= nprog ) {
		tell("削除するアプリケーションかパッケージを選んでください。");
		return;
	}
	if ( prog_info[k].tree ) {
		tree_delete(k);
		return;
	}
	if ( prog_info[k].builtin || prog_info[k].kept ) {
		tell(prog_info[k].builtin ? "システムに組み込みのアプリケーションは削除できません。"
					  : "システムに必要なアプリケーションは削除できません。");
		return;
	}
	snprintf(l1, sizeof(l1), "〈%s %s〉を削除します。", prog_info[k].name, prog_info[k].version);
	if ( !confirm(l1, "実身は屑実身になり、屑実身操作で取り出せます。", "削除") ) return;
	er = desk_ask(DT_RQ_REMOVE, &prog_id[k], 0, &an);
	snprintf(s, sizeof(s), "sysenv: remove %s %d\n", prog_info[k].id, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("アプリケーションを削除する権限がありません。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("削除できませんでした。");
	}
	fill_version();
}

/* The machine a system's package names, as the person knows it */
LOCAL CONST char *machine_name( CONST char *m )
{
	return ( strcmp(m, "rpi5") == 0 ) ? "Raspberry Pi 5"
	     : ( strcmp(m, "rpi4") == 0 ) ? "Raspberry Pi 4、400"
	     : ( strcmp(m, "x64") == 0 ) ? "x64のPC"
	     : ( strcmp(m, "qemu_virt") == 0 ) ? "QEMU" : m;
}

/*
 * A package of the system dropped on the list (design 11.8): what it is
 * asked of the desktop, the person asked whether to go ahead, and the
 * update done a step at a time with how far it has come shown, then a
 * restart asked for. FALSE when it is not a system's package.
 */
LOCAL BOOL sys_drop( CONST TS_UUID *pkg )
{
	T_DTANS		an;
	T_OBNTM		m;
	UI		q;
	char		pv[24], sv[24], l1[160], s[160], *tab;
	INT		done = 0, total = 0, num = 0;
	UINT		force = 0;
	BOOL		shown, conv;
	ER		er;

	er = desk_ask(DT_RQ_SYSUP, pkg, DT_SYSUP_CHECK, &an);
	if ( er == E_OBJ || er == E_PAR ) {
		return FALSE;
	}
	/* "PACKAGE<tab>SYSTEM<tab>CONVERT": CONVERT 1 when the update converts the system's disk at the next start */
	tab = strchr(DESK_TEXT, '\t');
	snprintf(pv, sizeof(pv), "%.*s", ( tab != NULL ) ? (INT)( tab - DESK_TEXT ) : (INT)strlen(DESK_TEXT), DESK_TEXT);
	snprintf(sv, sizeof(sv), "%s", ( tab != NULL ) ? tab + 1 : "");
	conv = FALSE;
	if ( ( tab = strchr(sv, '\t') ) != NULL ) {
		conv = (BOOL)( tab[1] == '1' );
		*tab = 0;
	}
	snprintf(s, sizeof(s), "sysenv: system package %s (%s) %d\n", pv, sv, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_NOSPT ) {
		snprintf(l1, sizeof(l1), "%s用のシステムのパッケージなので、", machine_name(pv));
		tell2(l1, "この機械には入れられません。");
		return TRUE;
	}
	if ( er == E_OK && conv ) {
		CONST char *l[5];

		snprintf(l1, sizeof(l1), "システムを%sから%sに更新します。", sv, pv);
		l[0] = l1;
		l[1] = "更新のあとの最初の起動で、システムのディスクを検査し、新しい形式に変えます。";
		l[2] = "変えたあとは、前のバージョンでは起動できません。";
		l[3] = "更新が終わったら、システムを再起動します。";
		l[4] = "更新";
		if ( ui_ask(&ui, PN_ASK4, l, 5) != B_ASK4 ) return TRUE;
	} else if ( er == E_OK ) {
		snprintf(l1, sizeof(l1), "システムを%sから%sに更新します。", sv, pv);
		if ( !confirm(l1, "更新が終わったら、システムを再起動します。", "更新") ) return TRUE;
	} else if ( er == E_LIMIT ) {
		snprintf(l1, sizeof(l1), "パッケージのバージョン%sは、", pv);
		snprintf(s, sizeof(s), "今のシステム（%s）と同じか古いものです。", sv);
		if ( !confirm3(l1, s, "置き換えますか？", "置き換え") ) return TRUE;
		force = 1;
	} else {
		tell("システムのパッケージを読めませんでした。");
		return TRUE;
	}

	er = desk_req(DT_RQ_SYSUP, pkg, DT_SYSUP_BEGIN, force, NULL, &an);
	if ( er == E_ABORT ) {
		return TRUE;			/* the administrator's password was not given */
	}
	if ( er < E_OK ) {
		if ( er == E_NOMEM ) {
			tell2("起動の区画の空きが足りないので、", "システムを更新できません。");
		} else {
			tell(( er == E_OACV ) ? "システムを更新する権限がありません。" : "システムの更新を始められませんでした。");
		}
		return TRUE;
	}
	total = (INT)an.how;
	shown = (BOOL)( ui_dlg_open(&ui, PN_SYSUP, &q) >= E_OK );
	if ( shown ) {
		snprintf(l1, sizeof(l1), "システムを%sに更新しています。", pv);
		ui_set_text(&q, 1, l1);
		ui_set_text(&q, 2, "電源を切らないでください。");
	}
	do {
		if ( shown ) {
			snprintf(s, sizeof(s), "%d％（%d／%d）", ( total > 0 ) ? done * 100 / total : 0, done, total);
			ui_set_text(&q, 3, s);
			/* what the panel told while the desktop worked, read and let go */
			while ( ui_wait(&ui, &m, 0) >= E_OK ) (void)ui_dlg_take(&q, &m, &num);
		}
		er = desk_req(DT_RQ_SYSUP, pkg, DT_SYSUP_STEP, 0, NULL, &an);
		done = (INT)an.how;
		total = (INT)an.flags;
	} while ( er >= E_OK && done < total );
	if ( shown ) ui_dlg_close(&q);
	snprintf(s, sizeof(s), "sysenv: system update %d of %d (%d)\n", done, total, (INT)er);
	DLOG(APP, (CONST UB *)s);
	fill_version();
	if ( er < E_OK ) {
		tell2("システムを更新できませんでした。", "次に起動したときに続きを行います。");
		return TRUE;
	}
	snprintf(l1, sizeof(l1), "システムを%sに更新しました。", pv);
	if ( confirm(l1, "再起動すると、新しいバージョンになります。", "再起動") ) {
		if ( sys_write(OB_SYS_POWER, "RESTART") < E_OK ) {
			tell("再起動できません。電源を入れ直してください。");
		} else {
			closing = TRUE;
		}
	}
	return TRUE;
}

/* What the desktop said of a tree's package: "NAME<tab>VERSION<tab>VERSION THERE<tab>ARCH" */
typedef struct {
	char	name[64], ver[24], over[24], arch[16];
} TREESAID;

/* The answer's text read as a tree's package: FALSE when it is not one */
LOCAL BOOL tree_said( TREESAID *t )
{
	CONST char	*p = DESK_TEXT, *e;
	char		*f[4];
	size_t		sz[4], n;
	INT		i;

	memset(t, 0, sizeof(*t));
	if ( p[0] == 0 ) {
		return FALSE;
	}
	f[0] = t->name;  sz[0] = sizeof(t->name);
	f[1] = t->ver;   sz[1] = sizeof(t->ver);
	f[2] = t->over;  sz[2] = sizeof(t->over);
	f[3] = t->arch;  sz[3] = sizeof(t->arch);
	for ( i = 0; i < 4; i++ ) {
		e = strchr(p, '\t');
		n = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);
		snprintf(f[i], sz[i], "%.*s", (INT)n, p);
		if ( e == NULL ) break;
		p = e + 1;
	}
	return (BOOL)( t->name[0] != 0 );
}

/*
 * A package of a tree dropped: the desktop answered its beginning (er,
 * an), asked to go ahead with one not newer, then its steps done with how
 * far they have come shown, and the person told what came of it
 */
LOCAL void tree_drop( CONST TS_UUID *pkg, ER er, T_DTANS *an, TREESAID *ts )
{
	char	l1[192], l2[192], s[192];
	INT	done = 0, total = 0;
	BOOL	upd;

	if ( er == E_LIMIT ) {
		snprintf(l1, sizeof(l1), "〈%s %s〉は、入っているもの（%s）と", ts->name, ts->ver, ts->over);
		if ( !confirm3(l1, "同じか古いバージョンです。", "置き換えますか？", "置き換え") ) return;
		er = desk_req(DT_RQ_INSTALL, pkg, 1, DT_F_PKG_STEPS, NULL, an);
		(void)tree_said(ts);
	}
	upd = (BOOL)( an->how == DT_HOW_UPDATED );
	total = (INT)an->flags;
	if ( er >= E_OK && total > 0 ) {
		snprintf(l1, sizeof(l1), "〈%s %s〉を%sしています。", ts->name, ts->ver, upd ? "更新" : "インストール");
		er = pkg_steps(pkg, l1, "途中で止まったときは、もう一度ドロップすると続きを行います。",
			       total, &done, &total);
	}
	snprintf(s, sizeof(s), "sysenv: tree install %s %d of %d how %d (%d)\n", ts->name, done, total,
		 (INT)an->how, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_ABORT ) {
		return;				/* the administrator's password was not given */
	}
	if ( er == E_NOSPT ) {
		snprintf(l1, sizeof(l1), "〈%s〉は%s用のパッケージなので、", ts->name, ts->arch);
		tell2(l1, "このシステムには入れられません。");
	} else if ( er == E_BUSY ) {
		tell2("ほかのパッケージのインストールか削除が行われています。", "終わってから、もう一度ドロップしてください。");
	} else if ( er == E_ILUSE ) {
		tell2("このパッケージはシステムの実身を書き換えようとしたので、", "インストールしませんでした。");
	} else if ( er == E_OACV ) {
		tell("パッケージをインストールする権限がありません。");
	} else if ( er < E_OK && total > 0 ) {
		snprintf(l1, sizeof(l1), "〈%s %s〉のインストールが途中で止まりました。", ts->name, ts->ver);
		tell2(l1, "もう一度ドロップすると続きを行います。");
	} else if ( er < E_OK ) {
		tell("パッケージを読めませんでした。");
	} else {
		snprintf(l1, sizeof(l1), "〈%s %s〉を%sしました。", ts->name, ts->ver, upd ? "更新" : "インストール");
		snprintf(l2, sizeof(l2), "「/%s」の下のプログラムを使えます。", ts->name);
		tell2(l1, l2);
	}
}

/* A package dropped on the list: installed, or the program it is a newer version of updated */
EXPORT void prog_drop( CONST T_OBDROP *d )
{
	T_DTANS		an;
	TREESAID	ts;
	char		s[160];
	INT		i, done = 0;
	UINT		how = 0;
	ER		er;

	for ( i = 0; i < d->n; i++ ) {
		if ( sys_drop(&d->v[i].target) ) {
			continue;		/* the system's own package */
		}
		er = desk_req(DT_RQ_INSTALL, &d->v[i].target, 0, DT_F_PKG_STEPS, NULL, &an);
		if ( tree_said(&ts) ) {
			tree_drop(&d->v[i].target, er, &an, &ts);
			fill_version();
			continue;		/* a package of a tree */
		}
		if ( er == E_LIMIT ) {
			if ( !confirm("同じか、より新しいバージョンがすでにあります。",
				      "置き換えますか？", "置き換え") ) continue;
			er = desk_req(DT_RQ_INSTALL, &d->v[i].target, 1, DT_F_PKG_STEPS, NULL, &an);
		}
		snprintf(s, sizeof(s), "sysenv: install %d how %d\n", (INT)er, (INT)an.how);
		DLOG(APP, (CONST UB *)s);
		if ( er == E_OBJ ) {
			tell("アプリケーションのパッケージではありません。");
		} else if ( er == E_PAR ) {
			tell("システムに組み込みのアプリケーションは置き換えられません。");
		} else if ( er == E_ILUSE ) {
			tell("このパッケージはシステムの実身を書き換えようとしたので、インストールしませんでした。");
		} else if ( er == E_OACV ) {
			tell("アプリケーションをインストールする権限がありません。");
		} else if ( er == E_ABORT ) {
			continue;		/* the administrator's password was not given */
		} else if ( er < E_OK ) {
			tell("インストールできませんでした。");
		} else {
			done++;
			how = an.how;
		}
	}
	fill_version();
	if ( done > 0 ) {
		tell(( how == DT_HOW_UPDATED ) ? "アプリケーションを更新しました。"
					       : "アプリケーションをインストールしました。");
	}
}
