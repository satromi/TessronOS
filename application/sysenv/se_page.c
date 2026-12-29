/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_page.c
 *	システム環境設定: a page asked for by its name (固有データ), 写し (a page's settings
 *	made an object, and set from one), and a link of a page
 */

#include "sysenv_int.h"

/* ---------------------------------------------------------------- the page asked for (固有データ) */

/*
 * The program is started, or run again while its window is open, with
 * the 固有データ of the applist entry it was opened from (T_PRCOPEN's
 * data, design 11.3): the name of a page, which is shown. Only the page
 * is chosen by it; nothing else is done with it. A name it does not know,
 * an empty one, or one that is not a name leaves the window as it is:
 * the first tag when it has just opened. Opened on a device's object
 * (its applist names this program and the device's page), the page shows
 * that device where it can choose one; opened on a 写し (an object whose
 * metadata says tessronos.confcopy), the copy's values are shown (copy_open).
 */

LOCAL CONST PAGE pages[] = {
	{ "devices",	S_DEVS,		-1, "機器情報",			FALSE },
	{ "power",	S_POWER,	-1, "電源管理",			TRUE },
	{ "users",	S_USERS,	-1, "ユーザ管理",		FALSE },
	{ "wallpaper",	S_WALL,		-1, "背景",			TRUE },
	{ "colour",	S_SCHEME,	-1, "配色",			TRUE },
	{ "window",	S_LOOK,		-1, "ウィンドウ",		TRUE },
	{ "font",	S_FONT,		-1, "書体",			TRUE },
	{ "version",	S_VERSION,	-1, "バージョン",		FALSE },
	{ "screen",	S_D_SCREEN,	0,  "画面",			TRUE },
	{ "network",	S_D_NET,	1,  "ネットワークアダプタ",	FALSE },
	{ "usb",	S_D_USB,	2,  "ＵＳＢ接続機器",		FALSE },
	{ "disk",	S_D_DISK,	3,  "ディスク",			FALSE },
	{ "video",	S_D_VIDEO,	4,  "ビデオアダプタ",		FALSE },
	{ "keyboard",	S_D_KBD,	5,  "キーボード",		TRUE },
	{ "sound",	S_D_SOUND,	6,  "サウンド",			TRUE },
	{ "cpu",	S_D_CPU,	7,  "プロセッサ",		FALSE },
	{ "bluetooth",	S_D_BT,		8,  "Bluetooth",		FALSE },
	{ "browser",	S_D_BROWSER,	9,  "ブラウザ",		FALSE },
};
#define NPAGE	( (INT)( sizeof(pages) / sizeof(pages[0]) ) )

LOCAL CONST PAGE *page_named( CONST char *s )
{
	INT	i;

	for ( i = 0; s != NULL && s[0] != 0 && i < NPAGE; i++ ) {
		if ( strcmp(pages[i].name, s) == 0 ) return &pages[i];
	}
	return NULL;
}

EXPORT CONST PAGE *page_of_sheet( INT sheet )
{
	INT	i;

	for ( i = 0; i < NPAGE; i++ ) {
		if ( pages[i].sheet == sheet ) return &pages[i];
	}
	return NULL;
}

LOCAL BOOL no_uuid( CONST TS_UUID *u )
{
	static CONST TS_UUID	zero;

	return (BOOL)( u == NULL || memcmp(u, &zero, sizeof(zero)) == 0 );
}

/* The output of 画面 that the device object dev is, chosen on the screen's page */
LOCAL void scr_out_pick( CONST TS_UUID *dev )
{
	UB	*nm;
	INT	i, n;

	if ( no_uuid(dev) || ( nm = ui_obj_name(dev) ) == NULL ) return;
	n = ( nm[0] != 0 ) ? outs_read(disp_rec()) : 0;
	for ( i = 0; i < n; i++ ) {
		CONST char	*at = strstr(scr_out_nm[i], "：");
		size_t		l = strlen((CONST char *)nm);

		/* "2：HDMI-A-1", the main one "1：Virtual-1（主画面）" */
		if ( at != NULL && strncmp(at + 3, (CONST char *)nm, l) == 0
		  && ( at[3 + l] == 0 || (UB)at[3 + l] == 0xEF ) ) {
			scr_out = i;
			break;
		}
	}
	free(nm);
}

/* The page shown, opened as its tag or its row of 機器情報 opens it; dev the device it was opened on */
LOCAL void page_show( CONST PAGE *pg, CONST TS_UUID *dev )
{
	char	s[96];

	if ( pg->dev >= 0 ) {
		ui_set_value(&ui, P_DEVS, pg->dev + 1);
		if ( pg->sheet == S_D_SCREEN ) scr_out_pick(dev);
		open_page(pg->sheet);
	} else {
		ui_show_sheet(&ui, pg->sheet);
		if ( pg->sheet == S_POWER ) power_sheet();
		if ( pg->sheet == S_USERS ) users_fill();
	}
	snprintf(s, sizeof(s), "sysenv: page \"%s\"\n", pg->name);
	DLOG(APP, (CONST UB *)s);
}

LOCAL BOOL is_copy( CONST TS_UUID *u, char *page, INT max );

/*
 * Opened on target (0 none, or the program object itself) with data:
 * a copy shows its values, anything else the page data names
 */
EXPORT BOOL	copy_due = FALSE;	/* a copy to be shown once the window is up */
EXPORT TS_UUID	copy_obj;

EXPORT void opened_on( CONST TS_UUID *target, CONST char *data, BOOL up )
{
	TS_UUID		me;
	CONST PAGE	*pg;
	char		page[32], s[160];

	/* a note for the log: long data shown in part */
	snprintf(s, sizeof(s), "sysenv: opened with data \"%.100s\"\n", ( data != NULL ) ? data : "");
	DLOG(APP, (CONST UB *)s);
	if ( !no_uuid(target) && ( ui_uuid(SYSDEF_PROG_SYSENV, &me) < E_OK || memcmp(&me, target, sizeof(me)) != 0 )
	  && is_copy(target, page, (INT)sizeof(page)) ) {
		copy_obj = *target;
		copy_due = TRUE;
		if ( up ) {
			copy_due = FALSE;
			copy_open(&copy_obj);
		}
		return;
	}
	pg = page_named(data);
	if ( pg != NULL ) page_show(pg, target);
}

/* ---------------------------------------------------------------- 写し: a page's settings as an object */

/*
 * 写しを作る (design 11.6): what a page sets, as it is now, written into
 * a new object of the person's -- record 1 the lines of those settings
 * in the form of the machine's settings ("KEY<tab>VALUE"), record 0 a
 * document with a link to each object a setting names (the wallpaper),
 * its metadata's applist this program with the page as the entry's
 * data, and tessronos.confcopy saying what it is: the page and the kind
 * of machine it was made on. The settings stay where they are kept; the
 * copy is a thing to carry and keep, and a link to it is put in the
 * desktop's first window (DT_RQ_LINK_PUT).
 *
 * Opened (copy_open), the page shows the copy's values in its parts --
 * a list marking the copy's choice and underlining the one set now --
 * and asks before anything is set: 〈設定〉 sets them as the page's own
 * parts would, 〈取り消し〉 puts the parts back as they are. Only the
 * lines of the page's table are read (copy_allowed); any other line a
 * copy has is passed over, so that a copy made elsewhere sets nothing
 * but what the page sets, and nothing at all until 〈設定〉 is pressed.
 * What is kept for this machine alone (the processors' roles, the
 * devices' interrupts, the clock's limit, the watchdog, NET_ADAPTER,
 * SYSUP, the network's addresses and Wi-Fi keys) is on no table.
 */
#define COPY_ROWS	48
#define COPY_KEY	40

typedef struct {
	INT	n;
	char	key[COPY_ROWS][COPY_KEY];
	char	val[COPY_ROWS][CF_VAL_MAX];
	BOOL	has_wall;
	TS_UUID	wall;			/* the object a line names by the link of record 0: the wallpaper, the system's face */
} COPYV;

LOCAL COPYV	cv_now, cv_copy, cv_tmp;

LOCAL CONST char *CONST keys_power[] = { "BUTTON_SLEEP", "LID_SLEEP", NULL };

/* The relationship of the link of record 0 a page's line names its object by, and its label; NULL none */
LOCAL CONST char *copy_role( CONST PAGE *pg, CONST char **p_label )
{
	if ( pg->sheet == S_WALL ) {
		if ( p_label != NULL ) *p_label = "壁紙：";
		return CF_ROLE_WALL;
	}
	if ( pg->sheet == S_FONT ) {
		if ( p_label != NULL ) *p_label = "システムの書体：";
		return CF_ROLE_FACE;
	}
	return NULL;
}
/* A DISPLAY.<ident> line: the ident hexadecimal, as the system writes it */
LOCAL BOOL display_key( CONST char *k )
{
	INT	i;

	if ( strncmp(k, "DISPLAY.", 8) != 0 || k[8] == 0 ) return FALSE;
	for ( i = 8; k[i] != 0; i++ ) {
		char	c = k[i];

		if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ) ) ) return FALSE;
	}
	return (BOOL)( i < COPY_KEY );
}

/* Whether the page's table has the line (cf_copy_allowed, lib/libconf) */
LOCAL BOOL copy_allowed( CONST PAGE *pg, CONST char *key )
{
	return cf_copy_allowed(pg->name, key);
}

LOCAL void cv_put( COPYV *c, CONST char *key, CONST char *val )
{
	INT	i;

	for ( i = 0; i < c->n; i++ ) {
		if ( strcmp(c->key[i], key) == 0 ) break;
	}
	if ( i == c->n ) {
		if ( c->n >= COPY_ROWS ) return;
		c->n++;
	}
	snprintf(c->key[i], COPY_KEY, "%s", key);
	snprintf(c->val[i], CF_VAL_MAX, "%s", val);
}

LOCAL CONST char *cv_get( CONST COPYV *c, CONST char *key )
{
	INT	i;

	for ( i = 0; i < c->n; i++ ) {
		if ( strcmp(c->key[i], key) == 0 ) return c->val[i];
	}
	return NULL;
}

/*
 * The lines of a text of settings ("KEY<tab or blank>VALUE", # a remark),
 * those the table has, into c
 */
LOCAL void cv_lines( COPYV *c, CONST PAGE *pg, CONST UB *src, INT slen )
{
	INT	i = 0, len;
	UB	*t = (UB *)malloc((size_t)slen + 2);

	/* the lines of the page's table alone (cf_copy_lines), the rest passed over */
	if ( t == NULL ) return;
	len = cf_copy_lines(src, slen, pg->name, t, slen + 2);

	while ( i < len ) {
		INT	s = i, ke, vs, e;
		char	k[COPY_KEY], v[CF_VAL_MAX];

		while ( i < len && t[i] != '\n' ) i++;
		e = i;
		i++;
		if ( e > s && t[e - 1] == '\r' ) e--;
		if ( s >= e || t[s] == '#' ) continue;
		for ( ke = s; ke < e && t[ke] != ' ' && t[ke] != '\t'; ke++ ) ;
		for ( vs = ke; vs < e && ( t[vs] == ' ' || t[vs] == '\t' ); vs++ ) ;
		if ( ke - s >= COPY_KEY || e - vs >= CF_VAL_MAX ) continue;
		memcpy(k, t + s, (size_t)( ke - s ));
		k[ke - s] = 0;
		memcpy(v, t + vs, (size_t)( e - vs ));
		v[e - vs] = 0;
		if ( copy_allowed(pg, k) ) cv_put(c, k, v);
	}
	free(t);
}

/* What the page sets now */
LOCAL void cv_of_now( CONST PAGE *pg, COPYV *c )
{
	char	v[CF_VAL_MAX], w[48];
	INT	len, i;

	memset(c, 0, sizeof(*c));
	switch ( pg->sheet ) {
	case S_POWER:
		len = sys_rec(OB_SYS_POWER);
		if ( len > 0 && cf_get(text, len, "CAN", 0, v, sizeof(v)) && strstr(v, "SLEEP") != NULL ) {
			cv_put(c, "BUTTON_SLEEP", ( cf_get(text, len, "BUTTON_SLEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0 ) ? "1" : "0");
			cv_put(c, "LID_SLEEP", ( cf_get(text, len, "LID_SLEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0 ) ? "1" : "0");
		}
		break;
	case S_WALL:
		len = sys_rec(OB_SYS_WALL);
		if ( len > 0 && cf_get(text, len, "WALLPAPER", 0, v, sizeof(v)) && cf_word(v, 0, w, sizeof(w))
		  && ui_uuid(w, &c->wall) >= E_OK ) {
			char	m[8], line[CF_VAL_MAX];

			c->has_wall = TRUE;
			snprintf(line, sizeof(line), "%s %d", w,
				 ( cf_get(text, len, "MODE", 0, m, sizeof(m)) ) ? cf_num(m, 2) : 2);
			cv_put(c, "WALLPAPER", line);
		}
		break;
	case S_SCHEME:
		len = sys_rec(OB_SYS_SCHEME);
		cv_put(c, "SCHEME", ( len > 0 && cf_get(text, len, "SCHEME", 0, v, sizeof(v)) ) ? v : "0");
		break;
	case S_LOOK:
		for ( i = 0; i < cf_look_nitem; i++ ) {
			CONST CF_ITEM	*it = &cf_look_items[i];
			INT		n = lk_get(it->look);

			if ( it->look == LK_WASH || it->look == LK_BAR_WASH ) {
				snprintf(v, sizeof(v), "0x%06x", (UINT)n & 0x00FFFFFFU);
			} else {
				snprintf(v, sizeof(v), "%d", n);
			}
			cv_put(c, it->key, v);
		}
		break;
	case S_D_SCREEN:
		len = disp_rec();
		if ( len > 0 && cf_get(text, len, "SIZE", 0, v, sizeof(v)) ) cv_put(c, "SIZE", v);
		if ( len > 0 && cf_get(text, len, "FIT", 0, v, sizeof(v)) && v[0] != 0 ) cv_put(c, "FIT", v);
		if ( len > 0 && cf_get(text, len, "SCALE", 0, v, sizeof(v)) ) cv_put(c, "SCALE", v);
		{
			TS_UUID	u;

			if ( ui_uuid(SYSDEF_CONF_DEV, &u) >= E_OK && ( len = rec_of(&u, 1) ) > 0 ) {
				COPYV	*d = &cv_tmp;		/* only the DISPLAY lines are taken from it */
				INT	k;

				memset(d, 0, sizeof(*d));
				cv_lines(d, pg, text, len);
				for ( k = 0; k < d->n; k++ ) {
					if ( display_key(d->key[k]) ) cv_put(c, d->key[k], d->val[k]);
				}
			}
		}
		break;
	case S_FONT:
	{
		TS_UUID	u;
		UB	*t = NULL;

		if ( ui_uuid(SYSDEF_CONF_DEV, &u) >= E_OK && ( len = ui_rec_all(&u, 0, 0, &t) ) > 0
		  && cf_link_get(t, len, CF_ROLE_FACE, &c->wall) ) {
			char	us[TS_UUID_STRLEN + 1];

			c->has_wall = TRUE;
			ts_uuid_text(&c->wall, us);
			cv_put(c, "SYSTEMFACE", us);
		}
		free(t);
		break;
	}
	case S_D_KBD:
		cv_put(c, "KBTYPE", ( dev_get("KBTYPE", v, sizeof(v)) && cf_num(v, 0x41) == 0x40 ) ? "0x40" : "0x41");
		cv_put(c, "KBMODE", ( dev_get("KBMODE", v, sizeof(v)) && ( cf_num(v, 1) & 3 ) == 0 ) ? "0" : "1");
		break;
	case S_D_SOUND:
		len = sys_rec(OB_SYS_SOUND);
		cv_put(c, "SOUND_KEEP", ( len > 0 && cf_get(text, len, "KEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0 ) ? "1" : "0");
		break;
	default:
		break;
	}
}

/* The machine's kind, as the system object says it (BOARD) */
LOCAL void board_of( char *b, INT max )
{
	INT	len = sys_rec(OB_SYS_INFO), i;

	b[0] = 0;
	if ( len > 0 ) (void)cf_get(text, len, "BOARD", 0, b, max);
	for ( i = 0; b[i] != 0; i++ ) {
		if ( b[i] == '"' || b[i] == '\\' || (UB)b[i] < 0x20 ) b[i] = ' ';
	}
}

/* 写しを作る: the page shown, as it is now, into a new object linked from the first window */
EXPORT void copy_make( void )
{
	CONST PAGE	*pg = page_of_sheet(ui_sheet(&ui));
	static char	json[1024], body[COPY_ROWS * ( COPY_KEY + CF_VAL_MAX + 2 ) + 128];
	static UB	doc[1024];
	char		name[128], board[64], s[128];
	CONST char	*label = "";
	T_OBCRE		c;
	T_OBREF		r;
	T_DTANS		an;
	TS_UUID		u, vobj, old;
	INT		recno = -1, i, n, dlen;
	SZ		asz = 0;
	ID		k;
	ER		er;

	if ( pg == NULL || !pg->copies ) {
		tell("このページには写せる設定がありません。");
		return;
	}
	cv_of_now(pg, &cv_now);
	if ( cv_now.n == 0 ) {
		tell("このページには写せる設定がありません。");
		return;
	}
	snprintf(name, sizeof(name), "システム環境設定（%s）の写し", pg->label);
	board_of(board, (INT)sizeof(board));
	snprintf(json, sizeof(json),
		 "{\"name\":\"%s\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
		 "\"editable\":true,\"deletable\":true,\"readable\":true,"
		 "\"applist\":{\"tessronos-sysenv\":{\"name\":\"システム環境設定\",\"defaultOpen\":true,\"data\":\"%s\"}},"
		 "\"tessronos\":{\"confcopy\":{\"page\":\"%s\",\"machine\":\"%s\"}}}",
		 name, pg->name, pg->name, board);
	n = snprintf(body, sizeof(body), "# システム環境設定の写し：%s\n", pg->label);
	for ( i = 0; i < cv_now.n && n < (INT)sizeof(body) - 1; i++ ) {
		n += snprintf(body + n, sizeof(body) - (size_t)n, "%s\t%s\n", cv_now.key[i], cv_now.val[i]);
	}
	dlen = snprintf((char *)doc, sizeof(doc),
			"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<p>%s</p>\n</document>\n</tad>\n", name);
	if ( cv_now.has_wall && copy_role(pg, &label) != NULL && ts_gen_uuid(&vobj) >= E_OK ) {
		INT	m = cf_link_put(doc, dlen, (INT)sizeof(doc) - 1, copy_role(pg, NULL), &cv_now.wall, &vobj, label, &old);

		if ( m > 0 ) dlen = m;
	}
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	er = ob_cre_obj(&c, &u);
	if ( er < E_OK ) {
		tell("写しの実身を作れませんでした。");
		return;
	}
	k = ob_opn_obj(&u, OB_OP_R | OB_OP_W | OB_O_EXCL);	/* filled before anyone reads it */
	if ( k <= 0 ) {
		(void)ob_del_obj(&u);
		tell("写しの実身を作れませんでした。");
		return;
	}
	er = ob_apd_rec(k, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(k, recno, 0, doc, (SZ)dlen, &asz);
	if ( er >= E_OK ) er = ob_apd_rec(k, OB_RT_SYSDATA, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(k, recno, 0, body, (SZ)n, &asz);
	ob_cls_obj(k);
	if ( er < E_OK ) {
		(void)ob_del_obj(&u);
		tell("写しの実身を作れませんでした。");
		return;
	}
	/* the wallpaper counted as linked from the copy, where the store does not count */
	if ( cv_now.has_wall && ob_ref_obj(&u, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) == 0 ) {
		(void)ob_lnk_obj(&cv_now.wall);
	}
	desk_name = name;
	er = desk_req(DT_RQ_LINK_PUT, &u, 0, 0, NULL, &an);
	desk_name = NULL;
	snprintf(s, sizeof(s), "sysenv: copy of \"%s\" made, %d lines (%d)\n", pg->name, cv_now.n, (INT)er);
	DLOG(APP, (CONST UB *)s);
}

/*
 * このページの仮身を作る, and a tag pulled out (UI_EV_TAGPULL): the
 * object of the page, named システム環境設定：<the page>, made and a link
 * to it put -- in the desktop's first window, or where the tag was let go
 * (lib/libtv/tv_page.c). Opened, it opens this program on the page (its
 * applist's 固有データ, opened_on). The page shown stays. A tag that is a
 * device's row of 機器情報 rather than a page of its own carries nothing.
 */
LOCAL void page_of( CONST PAGE *pg, T_TVPAGE *p )
{
	p->key = "tessronos-sysenv";
	p->prog = "システム環境設定";
	p->progobj = SYSDEF_PROG_SYSENV;
	p->page = pg->name;
	p->label = pg->label;
}

EXPORT void page_link( void )
{
	CONST PAGE	*pg = page_of_sheet(ui_sheet(&ui));
	T_TVPAGE	p;
	T_TVASK		ask;
	DQTV		dt;
	char		s[128];
	ER		er;

	if ( pg == NULL ) return;
	page_of(pg, &p);
	dq_tv_asker(&ask, &dt, &desk_q, &ui.win, NULL);
	er = tv_page_put(&ask, &p);
	snprintf(s, sizeof(s), "sysenv: link of page \"%s\" put (%d)\n", pg->name, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er < E_OK ) tell("このページの仮身を置けませんでした。");
}

EXPORT void page_carry( CONST T_OBNTM *m, INT tag )
{
	CONST PAGE	*pg = page_of_sheet(tag);
	T_TVPAGE	p;
	T_TVASK		ask;
	DQTV		dt;
	char		s[160];
	ER		er;

	if ( pg == NULL || pg->dev >= 0 ) {
		snprintf(s, sizeof(s), "sysenv: tag %d pulled out, not a page\n", tag);
		DLOG(APP, (CONST UB *)s);
		return;
	}
	page_of(pg, &p);
	dq_tv_asker(&ask, &dt, &desk_q, &ui.win, NULL);
	er = tv_page_pull(&ask, &ui, m, &p);
	snprintf(s, sizeof(s), "sysenv: link of page \"%s\" carried (%d)\n", pg->name, (INT)er);
	DLOG(APP, (CONST UB *)s);
}

/* Whether u is a 写し, and of which page */
LOCAL BOOL is_copy( CONST TS_UUID *u, char *page, INT max )
{
	static UB	meta[4096];
	T_JSON		root, tf, g;
	SZ		asz = 0;
	ID		key;
	BOOL		is = FALSE;

	page[0] = 0;
	key = ob_opn_obj(u, OB_OP_R);
	if ( key <= 0 ) return FALSE;
	if ( ob_get_atr(key, meta, sizeof(meta) - 1, &asz) >= E_OK
	  && js_parse(meta, (INT)asz, &root) >= E_OK
	  && js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "confcopy", &g) >= E_OK ) {
		is = (BOOL)( js_get_str(&g, "page", (UB *)page, max) > 0 );
	}
	ob_cls_obj(key);
	return is;
}

/* A value of the copy that this machine cannot take, said and left out */
LOCAL INT	cv_dropped;
LOCAL char	cv_drop_said[96];

LOCAL void cv_drop( CONST char *key, CONST char *why )
{
	INT	i;

	for ( i = 0; i < cv_copy.n; i++ ) {
		if ( strcmp(cv_copy.key[i], key) != 0 ) continue;
		for ( ; i + 1 < cv_copy.n; i++ ) {
			memcpy(cv_copy.key[i], cv_copy.key[i + 1], COPY_KEY);
			memcpy(cv_copy.val[i], cv_copy.val[i + 1], CF_VAL_MAX);
		}
		cv_copy.n--;
		if ( cv_dropped++ == 0 ) snprintf(cv_drop_said, sizeof(cv_drop_said), "%s", why);
		return;
	}
}

/*
 * The copy's values checked as this machine can take them: a size of
 * the screen it does not offer, a scale it does not have, a scheme or a
 * value out of its range are left out
 */
LOCAL void cv_check( CONST PAGE *pg )
{
	CONST char	*v;
	INT		i, a, b;

	switch ( pg->sheet ) {
	case S_POWER:
		for ( i = 0; keys_power[i] != NULL; i++ ) {
			if ( ( v = cv_get(&cv_copy, keys_power[i]) ) != NULL && cv_get(&cv_now, keys_power[i]) == NULL ) {
				cv_drop(keys_power[i], "この機器はスリープできません。");
			}
		}
		break;
	case S_SCHEME:
		if ( ( v = cv_get(&cv_copy, "SCHEME") ) != NULL && ( cf_num(v, -1) < 0 || cf_num(v, -1) >= nscheme ) ) {
			cv_drop("SCHEME", "その配色はこの機器にありません。");
		}
		break;
	case S_WALL:
		if ( cv_get(&cv_copy, "WALLPAPER") != NULL && !cv_copy.has_wall ) {
			cv_drop("WALLPAPER", "写しに背景の実身がありません。");
		}
		break;
	case S_FONT:
		if ( cv_get(&cv_copy, "SYSTEMFACE") != NULL && ( !cv_copy.has_wall || !in_box(&cv_copy.wall) ) ) {
			cv_drop("SYSTEMFACE", "その書体はこの機器の書体箱にありません。");
		}
		break;
	case S_LOOK:
		for ( i = 0; i < cf_look_nitem; i++ ) {
			CONST CF_ITEM	*it = &cf_look_items[i];
			INT		n;

			if ( ( v = cv_get(&cv_copy, it->key) ) == NULL ) continue;
			n = cf_num(v, it->lo - 1);
			if ( it->look != LK_WASH && it->look != LK_BAR_WASH && ( n < it->lo || n > it->hi ) ) {
				cv_drop(it->key, "ウィンドウの値の一部が範囲の外です。");
			}
		}
		break;
	case S_D_SCREEN:
		if ( ( v = cv_get(&cv_copy, "SIZE") ) != NULL ) {
			a = b = 0;
			wxh(v, &a, &b);
			scr_out = 0;
			fill_screen();
			for ( i = 0; i < nmode && !( modes[i].w == a && modes[i].h == b ); i++ ) ;
			if ( i == nmode ) cv_drop("SIZE", "この画面はその大きさにできないので、大きさを外しました。");
		}
		if ( ( v = cv_get(&cv_copy, "SCALE") ) != NULL ) {
			a = cf_num(v, 100);
			for ( i = 0; i < nscale && scale_of[i] != a; i++ ) ;
			if ( i == nscale ) cv_drop("SCALE", "この画面にない倍率なので、倍率を外しました。");
		}
		if ( ( v = cv_get(&cv_copy, "FIT") ) != NULL && strcmp(v, "aspect") != 0 && strcmp(v, "stretch") != 0 ) {
			cv_drop("FIT", "比の違う大きさの置き方が正しくありません。");
		}
		for ( i = 0; i < cv_copy.n; i++ ) {
			char	w[8];

			if ( display_key(cv_copy.key[i]) && ( !cf_word(cv_copy.val[i], 0, w, sizeof(w))
							   || ( strcmp(w, "on") != 0 && strcmp(w, "off") != 0 ) ) ) {
				cv_drop(cv_copy.key[i], "ディスプレイの配置の値が正しくありません。");
				i--;
			}
		}
		break;
	case S_D_KBD:
		if ( ( v = cv_get(&cv_copy, "KBTYPE") ) != NULL && cf_num(v, 0) != 0x40 && cf_num(v, 0) != 0x41 ) {
			cv_drop("KBTYPE", "キーボード種別の値が正しくありません。");
		}
		if ( ( v = cv_get(&cv_copy, "KBMODE") ) != NULL && ( cf_num(v, -1) < 0 || cf_num(v, -1) > 1 ) ) {
			cv_drop("KBMODE", "起動時の入力モードの値が正しくありません。");
		}
		break;
	default:
		break;
	}
}

/* The wallpaper's place in the wallpaper box's list, from 1; 0 not there */
LOCAL INT wall_row( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nwall; i++ ) {
		if ( memcmp(u, &wall_id[i], sizeof(*u)) == 0 ) return i + 1;
	}
	return 0;
}

/*
 * The copy's values in the page's parts, not set: a list marks the
 * copy's choice and underlines what is set now. show FALSE puts the
 * parts back as things are.
 */
LOCAL void cv_show( CONST PAGE *pg, BOOL show )
{
	CONST char	*v;
	INT		i, f[2];

	switch ( pg->sheet ) {
	case S_POWER:
		sleep_rows();
		if ( show && ( v = cv_get(&cv_copy, "BUTTON_SLEEP") ) != NULL ) ui_set_value(&ui, P_BTN_SLEEP, cf_num(v, 0) != 0);
		if ( show && ( v = cv_get(&cv_copy, "LID_SLEEP") ) != NULL ) ui_set_value(&ui, P_LID_SLEEP, cf_num(v, 0) != 0);
		break;
	case S_WALL:
		fill_walls();
		if ( show && ( v = cv_get(&cv_copy, "WALLPAPER") ) != NULL ) {
			char	m[8];

			ui_set_now(&ui, P_WALLS, wall_row(&cv_copy.wall), wall_cur);
			if ( cf_word(v, 1, m, sizeof(m)) ) ui_set_value(&ui, P_WALL_MODE, cf_num(m, 2) + 1);
		}
		break;
	case S_SCHEME:
		fill_schemes();
		if ( show && ( v = cv_get(&cv_copy, "SCHEME") ) != NULL ) {
			INT	now = ui_value(&ui, P_SCHEMES);

			ui_set_now(&ui, P_SCHEMES, cf_num(v, 0) + 1, now);
		}
		break;
	case S_LOOK:
		lk_pv_on = FALSE;
		if ( show ) {
			for ( i = 0; i < cf_look_nitem && i < LK_N; i++ ) {
				v = cv_get(&cv_copy, cf_look_items[i].key);
				lk_pv_val[i] = ( v != NULL ) ? cf_num(v, 0) : lk_get(cf_look_items[i].look);
			}
			lk_pv_on = TRUE;
		}
		look_fill();
		lk_pv_on = FALSE;
		break;
	case S_D_SCREEN:
		scr_out = 0;
		fill_screen();
		if ( !show ) break;
		if ( ( v = cv_get(&cv_copy, "SIZE") ) != NULL ) {
			f[0] = f[1] = 0;
			wxh(v, &f[0], &f[1]);
			ui_set_fields(&ui, P_SCR_SIZE, f, 2);
			for ( i = 0; i < nmode; i++ ) {
				if ( modes[i].w == f[0] && modes[i].h == f[1] ) ui_set_now(&ui, P_SCR_LIST, i + 1, mode_cur);
			}
		}
		if ( ( v = cv_get(&cv_copy, "FIT") ) != NULL && scr_fit[0] != 0 ) {
			ui_set_value(&ui, P_SCR_FIT, ( strcmp(v, "stretch") == 0 ) ? 2 : 1);
		}
		if ( ( v = cv_get(&cv_copy, "SCALE") ) != NULL ) {
			for ( i = 0; i < nscale; i++ ) {
				if ( scale_of[i] == cf_num(v, 100) ) ui_set_value(&ui, P_SCR_SCALE, i + 1);
			}
		}
		break;
	case S_D_KBD:
		fill_kbd();
		if ( !show ) break;
		if ( ( v = cv_get(&cv_copy, "KBTYPE") ) != NULL ) {
			ui_set_now(&ui, P_KBD_TYPE, ( cf_num(v, 0x41) == 0x40 ) ? 2 : 1, ( wm_look(LK_KBD_US) != 0 ) ? 2 : 1);
		}
		if ( ( v = cv_get(&cv_copy, "KBMODE") ) != NULL ) ui_set_value(&ui, P_KBD_MODE, ( cf_num(v, 1) == 0 ) ? 1 : 2);
		break;
	case S_D_SOUND:
		fill_sound();
		if ( show && ( v = cv_get(&cv_copy, "SOUND_KEEP") ) != NULL ) ui_set_value(&ui, P_SND_KEEP, cf_num(v, 0) != 0);
		break;
	default:
		break;
	}
}

/* 〈設定〉: the copy's values set as the page's own parts set them */
LOCAL void cv_set( CONST PAGE *pg )
{
	CONST char	*v;
	INT		i;
	ER		er = E_OK;

	switch ( pg->sheet ) {
	case S_POWER:
	{
		CONST char	*b = cv_get(&cv_copy, "BUTTON_SLEEP"), *l = cv_get(&cv_copy, "LID_SLEEP");
		INT		bi = ( b != NULL ) ? ( cf_num(b, 0) != 0 ) : ( ui_value(&ui, P_BTN_SLEEP) != 0 );
		INT		li = ( l != NULL ) ? ( cf_num(l, 0) != 0 ) : ( ui_value(&ui, P_LID_SLEEP) != 0 );
		char		p[32];

		er = dev_put("BUTTON_SLEEP", bi ? "1" : "0");
		if ( er >= E_OK ) er = dev_put("LID_SLEEP", li ? "1" : "0");
		snprintf(p, sizeof(p), "POLICY %d %d", bi, li);
		if ( er >= E_OK ) (void)sys_write(OB_SYS_POWER, p);
		sleep_rows();
		break;
	}
	case S_WALL:
		if ( ( v = cv_get(&cv_copy, "WALLPAPER") ) != NULL && cv_copy.has_wall ) {
			char	us[TS_UUID_STRLEN + 1], m[8], line[64];

			ts_uuid_text(&cv_copy.wall, us);
			snprintf(line, sizeof(line), "%s %d", us, cf_word(v, 1, m, sizeof(m)) ? cf_num(m, 2) : 2);
			/* kept by the system in this person's look, as the page keeps it */
			if ( sys_write(OB_SYS_WALL, line) < E_OK ) {
				tell("背景画面データは不正またはサポート範囲外です。");
			}
		}
		fill_walls();
		break;
	case S_SCHEME:
		if ( ( v = cv_get(&cv_copy, "SCHEME") ) != NULL ) {
			ui_set_value(&ui, P_SCHEMES, cf_num(v, 0) + 1);
			scheme_set();
		}
		break;
	case S_FONT:
		if ( cv_get(&cv_copy, "SYSTEMFACE") != NULL && cv_copy.has_wall ) {
			char	m[96], us[TS_UUID_STRLEN + 1];

			er = dev_link_put(CF_ROLE_FACE, &cv_copy.wall, "システムの書体：");
			ts_uuid_text(&cv_copy.wall, us);
			snprintf(m, sizeof(m), "sysenv: system face %s (%d)\n", us, (INT)er);
			DLOG(APP, (CONST UB *)m);
			if ( er >= E_OK ) tell("システムの書体は、次の起動から使われます。");
		}
		break;
	case S_LOOK:
		for ( i = 0; i < cf_look_nitem; i++ ) {
			if ( ( v = cv_get(&cv_copy, cf_look_items[i].key) ) != NULL ) lk_put(cf_look_items[i].look, cf_num(v, 0));
		}
		look_keep();
		look_fill();
		break;
	case S_D_SCREEN:
		/* the displays' places first: kept, and taken when that display is there */
		for ( i = 0; i < cv_copy.n && er >= E_OK; i++ ) {
			if ( display_key(cv_copy.key[i]) ) er = dev_put(cv_copy.key[i], cv_copy.val[i]);
		}
		cv_show(pg, TRUE);
		if ( cv_get(&cv_copy, "SIZE") != NULL || cv_get(&cv_copy, "SCALE") != NULL || cv_get(&cv_copy, "FIT") != NULL ) {
			screen_set();			/* the desktop asks whether it shows right */
		}
		break;
	case S_D_KBD:
		cv_show(pg, TRUE);
		kbd_set();
		break;
	case S_D_SOUND:
		cv_show(pg, TRUE);
		sound_keep();
		break;
	default:
		break;
	}
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
}

/* The words a line of the copy is said by, in the question */
LOCAL CONST char *cv_label( CONST char *key )
{
	if ( strcmp(key, "WALLPAPER") == 0 ) return "背景";
	if ( strcmp(key, "SYSTEMFACE") == 0 ) return "システムの書体";
	if ( strcmp(key, "SCHEME") == 0 ) return "配色";
	if ( strcmp(key, "SIZE") == 0 ) return "画面の大きさ";
	if ( strcmp(key, "FIT") == 0 ) return "比の違う大きさ";
	if ( strcmp(key, "SCALE") == 0 ) return "表示の倍率";
	if ( strncmp(key, "DISPLAY.", 8) == 0 ) return "ディスプレイの配置";
	if ( strcmp(key, "KBTYPE") == 0 ) return "キーボード種別";
	if ( strcmp(key, "KBMODE") == 0 ) return "起動時の入力モード";
	if ( strcmp(key, "SOUND_KEEP") == 0 ) return "出力を止めずに流し続ける";
	if ( strcmp(key, "BUTTON_SLEEP") == 0 ) return "電源ボタン";
	if ( strcmp(key, "LID_SLEEP") == 0 ) return "蓋を閉じたとき";
	return "ウィンドウの見た目";
}

/*
 * A copy opened: its page shown with the copy's values in the parts, and
 * asked whether to set them. Nothing is set by opening it.
 */
EXPORT void copy_open( CONST TS_UUID *u )
{
	CONST PAGE	*pg;
	char		page[32], l1[128], l2[160], s[128];
	UB		*t = NULL, *cname;
	INT		len, i, differ = 0, n = 0;
	BOOL		yes;

	if ( !is_copy(u, page, (INT)sizeof(page)) || ( pg = page_named(page) ) == NULL || !pg->copies ) {
		tell("この写しはシステム環境設定のページのものではありません。");
		return;
	}
	page_show(pg, NULL);
	memset(&cv_copy, 0, sizeof(cv_copy));
	len = ui_rec_all(u, 1, 0, &t);
	if ( len > 0 ) cv_lines(&cv_copy, pg, t, len);
	free(t);
	t = NULL;
	if ( copy_role(pg, NULL) != NULL && ( len = ui_rec_all(u, 0, 0, &t) ) > 0 ) {
		cv_copy.has_wall = cf_link_get(t, len, copy_role(pg, NULL), &cv_copy.wall);
	}
	free(t);
	cv_of_now(pg, &cv_now);
	cv_dropped = 0;
	cv_check(pg);
	l2[0] = 0;
	for ( i = 0; i < cv_copy.n; i++ ) {
		CONST char	*now = cv_get(&cv_now, cv_copy.key[i]), *lb = cv_label(cv_copy.key[i]);
		BOOL		same = (BOOL)( now != NULL && strcmp(now, cv_copy.val[i]) == 0 );

		if ( strcmp(cv_copy.key[i], "SYSTEMFACE") == 0 ) {
			same = (BOOL)( cv_now.has_wall && cv_copy.has_wall
				      && memcmp(&cv_now.wall, &cv_copy.wall, sizeof(TS_UUID)) == 0 );
		}
		if ( strcmp(cv_copy.key[i], "WALLPAPER") == 0 && cv_now.has_wall && cv_copy.has_wall ) {
			char	a[8], b[8];

			same = (BOOL)( memcmp(&cv_now.wall, &cv_copy.wall, sizeof(TS_UUID)) == 0 && now != NULL
				      && cf_word(now, 1, a, sizeof(a)) && cf_word(cv_copy.val[i], 1, b, sizeof(b))
				      && strcmp(a, b) == 0 );
		}
		if ( same ) continue;
		differ++;
		if ( strstr(l2, lb) != NULL ) continue;
		if ( strlen(l2) + strlen(lb) + 8 < 96 ) {
			if ( n++ > 0 ) strcat(l2, "、");
			strcat(l2, lb);
		} else if ( strstr(l2, " ほか") == NULL ) {
			strcat(l2, " ほか");
		}
	}
	snprintf(s, sizeof(s), "sysenv: copy of \"%s\" opened, %d lines, %d differ, %d left out\n",
		 pg->name, cv_copy.n, differ, cv_dropped);
	DLOG(APP, (CONST UB *)s);
	if ( cv_dropped > 0 ) tell(cv_drop_said);
	if ( cv_copy.n == 0 ) {
		tell("この写しには、このページで設定できる値がありません。");
		return;
	}
	cv_show(pg, TRUE);
	cname = ui_obj_name(u);
	snprintf(l1, sizeof(l1), "「%s」の値を表示しています。", ( cname != NULL ) ? (CONST char *)cname : "");
	free(cname);
	if ( differ == 0 ) {
		snprintf(l2, sizeof(l2), "今の設定と同じです。");
	} else {
		char	w[176];

		snprintf(w, sizeof(w), "違う項目：%s", l2);
		snprintf(l2, sizeof(l2), "%s", w);
	}
	yes = confirm3(l1, l2, "〈設定〉を押すと、この値を設定します。", "設定");
	if ( yes ) {
		cv_set(pg);
	} else {
		cv_show(pg, FALSE);
	}
	snprintf(s, sizeof(s), "sysenv: copy of \"%s\" %s\n", pg->name, yes ? "set" : "put back");
	DLOG(APP, (CONST UB *)s);
}
