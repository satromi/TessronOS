/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sysenv.c
 *	システム環境設定: the accessory (design 16.5.23)
 *
 *	What the machine is and how it is set:
 *	  〈機器〉〈機器情報〉 the devices; [表示] opens the page of the one
 *			      chosen -- the screen's size (one of the sizes
 *			      it offers, or a width and height typed in, and
 *			      on a PC's panel how a size of another shape is
 *			      laid on it; set at once and asked about, kept
 *			      or put back by the desktop), the network card,
 *			      with the adapters and the one to use (自動 or
 *			      one of them, kept as NET_ADAPTER), the USB
 *			      devices, the disks, the video, the
 *			      keyboard, the sound: where it goes (chosen at
 *			      once and kept), what plays, its volume, and
 *			      〈試聴〉; and the processors (〈プロセッサ〉):
 *			      each one's role -- 普通, 雑務 or 実時間, the
 *			      first always the system's -- kept in the
 *			      machine's settings with [設定], and the
 *			      processor each device's interrupts go to, kept
 *			      in the device's object
 *	  〈機器〉〈電源管理〉 how the machine is powered -- on a PC the
 *			      AC adapter and the batteries of the ACPI, read
 *			      again as they tell of a change -- and 再起動 and
 *			      電源を切る; the clock now with the temperature,
 *			      what the firmware says of the supply (not on a
 *			      PC, where nothing tells it), the limit of the
 *			      processors' clock (not on a PC, whose firmware
 *			      chooses it), and the watchdog, the limit and the
 *			      watchdog kept with [設定]
 *	  〈ユーザ管理〉	   the persons' accounts, each with whether it is of
 *			   the administrators' group and whether the person
 *			   is logged in; 追加..., 削除..., 管理者にする,
 *			   管理者を外す and ログアウト... asked of the desktop,
 *			   which does them for an administrator alone and
 *			   asks the password and what is deleted in panels
 *			   of its own; for anyone else the buttons are off,
 *			   and why is said under the list
 *	  〈画面〉〈背景〉	   the wallpaper, one of the wallpaper box's pictures
 *	  〈画面〉〈配色〉	   the colour scheme; both written to the system
 *			   object, which lays them and keeps them as the
 *			   person's own (usres.conf.look), not the machine's
 *	  〈画面〉〈ウィンドウ〉 the windows' look: how far the frame, or the
 *			      whole window, is seen through, the colours
 *			      washed over the frame and the title band, the
 *			      corners, the shadow, the spread of what shows
 *			      through, the opening and closing, and whether a
 *			      window dragged moves as it goes; each takes at
 *			      once, and is kept a moment after the last change
 *			      and when the window closes; 初期値 and 取り消し
 *			      put back what nothing says and what there was
 *			      when the window opened
 *	  〈書体〉		   the faces of the font box, each used or not;
 *			   [詳細情報] opens フォント設定 for the one chosen;
 *			   a face saved, or a font file, dropped on the list
 *			   is registered; 保存 and 削除 in the menu's 操作
 *			   save the one chosen as an object and delete it
 *	  〈バージョン〉	   the system and the programs of the program box,
 *			   each with its version (R1.000) at the right end;
 *			   [詳細情報] shows the one chosen; a package (.tpk),
 *			   or the object ファイル変換 made of a TADjs plugin's
 *			   directory, dropped on the list is installed, or
 *			   updates the program it is a newer version of; 削除 in the
 *			   menu's 操作 deletes the one chosen
 *
 *	Everything is read and changed through objects: what the machine is
 *	from the system object's records (SYSDEF_SYSTEM, OB_SYS_*), which
 *	also take the scheme, the wallpaper and the power when written; what
 *	is kept from one start to the next in the machine's settings
 *	(SYSDEF_CONF_DEV), which the system takes again as it is written;
 *	the disks as the device objects they are, and the pictures, faces
 *	and programs as the objects their boxes link to.
 *
 *	Its files, which share sysenv_int.h:
 *
 *	  sysenv.c	the window, its menu and its loop, and what the pages
 *			share: the system object, the settings, the desktop asked
 *	  se_prog.c	the programs and the trees of 〈バージョン〉: listed, their detail,
 *			deleted, and a package dropped installed or updated
 *	  se_power.c	〈電源管理〉: the supply and the batteries, the limit of the clock
 *			and the watchdog, 再起動 and 電源を切る
 *	  se_screen.c	〈背景〉, 〈配色〉 and the page of the screen: its size, its shape,
 *			its scale and its outputs
 *	  se_look.c	〈ウィンドウ〉: how the windows look, set at once and kept a moment
 *			after the last change
 *	  se_dev.c	the pages of the devices opened from 〈機器情報〉: the network
 *			adapters, USB, Bluetooth, the disks, the video, the keyboard and the
 *			browser
 *	  se_cpu.c	〈プロセッサ〉: the processors' roles, and the processor each
 *			device's interrupts go to
 *	  se_sound.c	〈サウンド〉: where it goes, its volume, and 〈試聴〉
 *	  se_users.c	〈ユーザ管理〉: the persons' accounts, changed through the desktop
 *	  se_font.c	〈書体〉 and フォント設定: the faces of the font box, a face's file
 *			read, and what each face is registered as
 *	  se_page.c	a page asked for by its name (固有データ), 写し (a page's settings
 *			made an object, and set from one), and a link of a page
 */

#include "sysenv_int.h"

LOCAL CONST char *CONST dev_names[] = {
	"画面サイズ／色数", "ネットワークアダプタ", "ＵＳＢ接続機器", "ディスク",
	"ビデオアダプタ", "キーボード", "サウンド", "プロセッサ", "Bluetooth", "ブラウザ",
};
LOCAL CONST INT dev_pages[] = { S_D_SCREEN, S_D_NET, S_D_USB, S_D_DISK, S_D_VIDEO, S_D_KBD, S_D_SOUND, S_D_CPU, S_D_BT, S_D_BROWSER };
#define NDEV	10

EXPORT UI	ui;
EXPORT BOOL	closing;
EXPORT TS_UUID	*ask_win = NULL;	/* the window the desktop's panels go over, when not ui's */
EXPORT UB	*text = NULL;		/* the record last read, whole however long */
EXPORT CONST char *desk_name = NULL;	/* the name (T_DTREQ's name) the next request to the desktop carries */

/* A list's names, as pointers to what is kept */
EXPORT void names_of( INT num, NAME64 *v, INT n )
{
	CONST char	**p = (CONST char **)malloc(sizeof(char *) * (size_t)( ( n > 0 ) ? n : 1 ));
	INT		i;

	if ( p == NULL ) return;
	for ( i = 0; i < n; i++ ) p[i] = v[i];
	ui_names(&ui, num, p, n);
	free((void *)p);
}

/*
 * Every line of a key, each value copied whole into a string of its own:
 * how many (lines_free lets them go). A line is never cut to a size.
 */
EXPORT INT lines_of( CONST UB *t, INT len, CONST char *key, char ***p_v )
{
	CONST UB	*v;
	INT		n = 0, k, vl;
	char		**a;

	*p_v = NULL;
	while ( len > 0 && cf_find(t, len, key, n, &v, &vl) ) n++;
	a = (char **)calloc((size_t)( ( n > 0 ) ? n : 1 ), sizeof(char *));
	if ( a == NULL ) return 0;
	for ( k = 0; k < n; k++ ) {
		(void)cf_find(t, len, key, k, &v, &vl);
		a[k] = (char *)malloc((size_t)vl + 1);
		if ( a[k] == NULL ) break;
		memcpy(a[k], v, (size_t)vl);
		a[k][vl] = 0;
	}
	*p_v = a;
	return k;
}

EXPORT void lines_free( char **v, INT n )
{
	INT	i;

	for ( i = 0; v != NULL && i < n; i++ ) free(v[i]);
	free(v);
}

/* ---------------------------------------------------------------- objects */

/* A record of an object read whole into text, however long; its length or an error */
EXPORT INT rec_of( CONST TS_UUID *u, INT recno )
{
	UB	*b;
	INT	len = ui_rec_all(u, recno, 0, &b);

	if ( len < 0 ) return len;
	free(text);
	text = b;
	return len;
}

EXPORT INT sys_rec( INT recno )
{
	TS_UUID	u;

	if ( ui_uuid(SYSDEF_SYSTEM, &u) < E_OK ) return E_SYS;
	return rec_of(&u, recno);
}

/* The screen's mode, from the screen's own object 画面 (SIZE, BPP, DRIVER, MODES) */
EXPORT INT disp_rec( void )
{
	CONST TS_UUID	u = OB_UUID_DISPLAY_INIT;

	return rec_of(&u, OB_DSP_MODE);
}

EXPORT ER sys_write( INT recno, CONST char *s )
{
	TS_UUID	u;
	ID	key;
	SZ	asz = 0;
	ER	er;

	if ( ui_uuid(SYSDEF_SYSTEM, &u) < E_OK ) return E_SYS;
	key = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE);
	if ( key < E_OK ) return (ER)key;
	er = ob_wri_rec(key, recno, 0, s, (SZ)strlen(s), &asz);
	ob_cls_obj(key);
	return er;
}

/* A line of the machine's settings written; the system takes it as it sees it */
EXPORT ER dev_put( CONST char *key, CONST char *val )
{
	TS_UUID	u;
	ID	k;
	SZ	asz = 0;
	UB	*t = NULL;
	INT	len, cap = 0;
	ER	er;

	if ( ui_uuid(SYSDEF_CONF_DEV, &u) < E_OK ) return E_SYS;
	k = ui_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	if ( k < E_OK ) return (ER)k;
	/* the settings whole, with room for the line however long it is */
	len = ui_key_all(k, 1, (INT)( strlen(key) + strlen(val) ) + 4, &t, &cap);
	if ( len < 0 ) {
		ob_cls_obj(k);
		return (ER)len;
	}
	len = cf_put(t, len, cap, key, 0, val);
	/* replaced in one change: a cut in the power leaves the old record or the new one */
	er = ( len < 0 ) ? E_LIMIT : ob_rpl_rec(k, 1, t, (SZ)len);
	(void)asz;
	ob_cls_obj(k);
	free(t);
	return er;
}

/*
 * The link of 機器の設定's record 0 with the relationship role set to
 * point at target (ts/conf.h cf_link_put); the object it pointed at
 * before counted out, and target in, where the store does not count
 */
EXPORT ER dev_link_put( CONST char *role, CONST TS_UUID *target, CONST char *label )
{
	TS_UUID	u, vobj, old;
	T_OBREF	r;
	ID	k;
	SZ	asz = 0;
	UB	*t = NULL;
	INT	len, cap = 0, n;
	ER	er;
	static CONST TS_UUID zero;

	if ( ui_uuid(SYSDEF_CONF_DEV, &u) < E_OK || ts_gen_uuid(&vobj) < E_OK ) return E_SYS;
	k = ui_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	if ( k < E_OK ) return (ER)k;
	len = ui_key_all(k, 0, 640, &t, &cap);
	if ( len < 0 ) {
		ob_cls_obj(k);
		return (ER)len;
	}
	n = cf_link_put(t, len, cap, role, target, &vobj, label, &old);
	/* replaced in one change: a reader, let in meanwhile, sees the old record or the new one */
	er = ( n == -2 ) ? E_OBJ : ( n < 0 ) ? E_LIMIT : ob_rpl_rec(k, 0, t, (SZ)n);
	(void)asz;
	ob_cls_obj(k);
	free(t);
	if ( er >= E_OK && ob_ref_obj(&u, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) == 0
	  && memcmp(&old, target, sizeof(old)) != 0 ) {
		(void)ob_lnk_obj(target);
		if ( memcmp(&old, &zero, sizeof(old)) != 0 ) (void)ob_unl_obj(&old);
	}
	return er;
}

EXPORT BOOL dev_get( CONST char *key, char *v, INT max )
{
	TS_UUID	u;
	INT	len;

	if ( ui_uuid(SYSDEF_CONF_DEV, &u) < E_OK ) return FALSE;
	len = rec_of(&u, 1);
	return (BOOL)( len > 0 && cf_get(text, len, key, 0, v, max) );
}

/*
 * The objects a box links to (ob_lst_lnk), those that are there, and
 * each one's name, as many as there are, in buffers of their own (free
 * them): how many.
 */
EXPORT INT box_links( CONST char *box, TS_UUID **p_ids, NAME64 **p_names )
{
	TS_UUID	b, *lk = NULL, *ids;
	NAME64	*names;
	T_OBREF	r;
	INT	all, i, n = 0;

	*p_ids = NULL;
	*p_names = NULL;
	if ( ui_uuid(box, &b) < E_OK ) return 0;
	all = ui_lst_lnk(&b, &lk);
	if ( all < 0 ) return 0;
	ids = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)( ( all > 0 ) ? all : 1 ));
	names = (NAME64 *)malloc(sizeof(NAME64) * (size_t)( ( all > 0 ) ? all : 1 ));
	if ( ids == NULL || names == NULL ) {
		free(ids);
		free(names);
		free(lk);
		return 0;
	}
	for ( i = 0; i < all; i++ ) {
		if ( ob_ref_obj(&lk[i], &r) < E_OK ) continue;
		ids[n] = lk[i];
		/* NAME64 is the list's row: the name, what fits at a whole letter */
		(void)ob_ref_nam(&lk[i], (UB *)names[n], (SZ)sizeof(NAME64), NULL);
		n++;
	}
	free(lk);
	*p_ids = ids;
	*p_names = names;
	return n;
}

EXPORT void val_of( INT len, CONST char *key, char *v, INT max )
{
	if ( len <= 0 || !cf_get(text, len, key, 0, v, max) ) snprintf(v, max, "（不明）");
}

/* ---------------------------------------------------------------- what is done */

EXPORT void tell( CONST char *line )
{
	CONST char *l[1];

	l[0] = line;
	(void)ui_ask(&ui, PN_TELL, l, 1);
}

/*
 * 機器情報's list shown again, from a device's page: said on the console,
 * as each page is (pressed), for the tests that go on from it
 */
EXPORT void devs_show( void )
{
	ui_show_sheet(&ui, S_DEVS);
	DLOG(APP, (CONST UB *)"sysenv: devices\n");
}

EXPORT void open_page( INT sheet )
{
	switch ( sheet ) {
	case S_D_SCREEN:	fill_screen();	break;
	case S_D_NET:		if ( adp_said != NULL ) adp_said[0] = 0;
				net_at = ui_now() + NET_MS; net_now = -1; net_nadp = -1; ui_set_now(&ui, P_NET_LIST, 0, 0);
				fill_net();
				break;
	case S_D_USB:		fill_usb();	break;
	case S_D_DISK:		fill_disks();	break;
	case S_D_VIDEO:		fill_video();	break;
	case S_D_KBD:		fill_kbd();	break;
	case S_D_SOUND:		fill_sound();	break;
	case S_D_CPU:		fill_cpu();	break;
	case S_D_BT:		fill_bt();	break;
	case S_D_BROWSER:	fill_browser();	break;
	default:		break;
	}
	ui_show_sheet(&ui, sheet);
	if ( sheet == S_D_SCREEN ) outs_shown();	/* parts are hidden only on the sheet shown */
}

/* ---------------------------------------------------------------- the programs */

/* The words of the next request and the last answer, as long as they are (dtask.h) */
EXPORT DTASK	desk_q;

/*
 * A request to the desktop (DT_RQ_INSTALL, DT_RQ_REMOVE, DT_RQ_FONT_*,
 * DT_RQ_OPEN, DT_RQ_CLOSE), waited for: what it answered, and the answer
 * itself. flags and text are the request's (text NULL: none), the text
 * and desk_name whole in its tail; with DT_F_APPLIST the text is the
 * link's applist (DT_TAIL_APPLIST).
 */
EXPORT ER desk_req( UINT req, CONST TS_UUID *target, INT recno, UINT flags, CONST char *text, T_DTANS *an )
{
	T_DTREQ	rq;

	memset(an, 0, sizeof(*an));
	memset(&rq, 0, sizeof(rq));
	rq.req = req;
	rq.target = *target;
	rq.recno = recno;
	rq.flags = flags;
	if ( text != NULL ) {
		(void)dq_part(&desk_q, ( ( flags & DT_F_APPLIST ) != 0 ) ? DT_TAIL_APPLIST : DT_TAIL_TEXT,
			      (CONST UB *)text, -1);
	}
	if ( desk_name != NULL ) (void)dq_part(&desk_q, DT_TAIL_NAME, (CONST UB *)desk_name, -1);
	/* long enough for the person to type the administrator's password */
	return dq_ask(&desk_q, &rq, an, ( ask_win != NULL ) ? ask_win : &ui.win, 600000);
}

EXPORT ER desk_ask( UINT req, CONST TS_UUID *target, INT recno, T_DTANS *an )
{
	return desk_req(req, target, recno, 0, NULL, an);
}

/* A question with two buttons (panel 11): TRUE for the one that goes ahead */
EXPORT BOOL confirm( CONST char *l1, CONST char *l2, CONST char *yes )
{
	CONST char *l[3];

	l[0] = l1;
	l[1] = l2;
	l[2] = yes;
	return (BOOL)( ui_ask(&ui, PN_POWER, l, 3) == B_POWER );
}

/* Told in two lines, for what is longer than a line of PN_TELL */
EXPORT void tell2( CONST char *l1, CONST char *l2 )
{
	CONST char *l[2];

	l[0] = l1;
	l[1] = l2;
	(void)ui_ask(&ui, PN_TELL2, l, 2);
}

/* Asked in three lines: what is so in two, and the question */
EXPORT BOOL confirm3( CONST char *l1, CONST char *l2, CONST char *l3, CONST char *yes )
{
	CONST char *l[4];

	l[0] = l1;
	l[1] = l2;
	l[2] = l3;
	l[3] = yes;
	return (BOOL)( ui_ask(&ui, PN_ASK3, l, 4) == B_ASK3 );
}

/* Links dropped on the window: packages on 〈バージョン〉, faces on 〈書体〉 */
LOCAL void drop( void )
{
	T_OBDROP	*d;

	if ( ( d = ui_drop(&ui) ) == NULL ) return;
	if ( ui_sheet(&ui) == S_VERSION ) {
		ui_drop_answer(&ui, d, OB_DR_ACCEPT, "");
		prog_drop(d);
	} else if ( ui_sheet(&ui) == S_FONT ) {
		ui_drop_answer(&ui, d, OB_DR_ACCEPT, "");
		font_drop(d);
	} else {
		ui_drop_answer(&ui, d, OB_DR_REFUSE, "〈書体〉か〈バージョン〉の一覧に落としてください");
	}
}

/*
 * The channel the desktop tells (DT_RQ_TELL): run again while the window
 * is open (DT_HOW_AGAIN), with the object and the data it was run on
 */
LOCAL TS_UUID	told_ch;
LOCAL ID	told_port = 0;

LOCAL void listen( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	T_DTANS	an;
	char	t[TS_UUID_STRLEN + 1];

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &told_ch) < E_OK ) return;
	told_port = ob_opn_obj(&told_ch, OB_OP_READ | OB_OP_ATRRD | OB_O_NOWAIT);
	if ( told_port <= 0 ) {
		told_port = 0;
		(void)ob_del_obj(&told_ch);
		return;
	}
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = 3;
	(void)ob_ntf_evt(told_port, OB_REC_ANY, &req, ui.port);
	ts_uuid_text(&told_ch, t);
	desk_name = "tessronos-sysenv";
	(void)desk_req(DT_RQ_TELL, &told_ch, 0, 0, t, &an);
	desk_name = NULL;
}

/* What the desktop told: TRUE when the notice was of that channel */
LOCAL BOOL told( CONST T_OBNTM *m )
{
	static UB	*buf = NULL;	/* each notice read whole, its tail after it */
	static SZ	cap = 0;
	SZ		n;

	if ( told_port <= 0 || memcmp(&m->uuid, &told_ch, sizeof(TS_UUID)) != 0 ) return FALSE;
	while ( ( n = dq_read(told_port, &buf, &cap, TMO_POL) ) >= (SZ)sizeof(T_DTANS) ) {
		CONST T_DTANS	*an = (CONST T_DTANS *)buf;

		if ( an->how == DT_HOW_AGAIN ) {
			/* the 固有データ it was run again with, as long as it is */
			opened_on(&an->into, (CONST char *)dq_told_text(buf, n, DT_TAIL_DATA, NULL), TRUE);
		}
	}
	return TRUE;
}

/* ---------------------------------------------------------------- the menu */

EXPORT BOOL is_code( CONST T_MNSEL *sel, CONST char *code )
{
	return (BOOL)( strcmp((CONST char *)sel->code, code) == 0 );
}

LOCAL void menu( CONST T_OBNTM *m )
{
	TS_UUID	def;
	T_MNSEL	sel;
	ID	mid;
	BOOL	chosen;

	if ( ui_uuid(SYSDEF_MENU_SYSENV, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	{
		TS_UUID	od;
		INT	k = ui_value(&ui, P_PROGS) - 1;

		INT	f = ui_value(&ui, P_FONTS) - 1;
		BOOL	font = (BOOL)( ui_sheet(&ui) == S_FONT && f >= 0 && f < nfrow );

		/*
		 * 保存: a face chosen on 〈書体〉; 削除: that, or a program chosen
		 * on 〈バージョン〉 that is not the system's own
		 */
		if ( ui_uuid(SYSDEF_MENU_SYSENV_OP, &od) >= E_OK ) {
			(void)mn_chg_atr(mid, &od, "font.save", font ? 0 : MN_GREY);
			{
				CONST PAGE	*pg = page_of_sheet(ui_sheet(&ui));

				(void)mn_chg_atr(mid, &od, "copy.make", ( pg != NULL && pg->copies ) ? 0 : MN_GREY);
				(void)mn_chg_atr(mid, &od, "page.link", ( pg != NULL ) ? 0 : MN_GREY);
			}
			(void)mn_chg_atr(mid, &od, "delete",
					 ( font || ( ui_sheet(&ui) == S_VERSION && k >= 0 && k < nprog
						     && !prog_info[k].builtin && !prog_info[k].kept ) ) ? 0 : MN_GREY);
		}
	}
	chosen = (BOOL)( mn_pop_men(mid, ui.kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( !chosen ) return;
	if ( is_code(&sel, "close") ) {
		closing = TRUE;
	} else if ( is_code(&sel, "delete") ) {
		if ( ui_sheet(&ui) == S_FONT ) {
			font_delete();
		} else {
			prog_delete();
		}
	} else if ( is_code(&sel, "font.save") ) {
		font_save();
	} else if ( is_code(&sel, "copy.make") ) {
		copy_make();
	} else if ( is_code(&sel, "page.link") ) {
		page_link();
	} else if ( is_code(&sel, "again") ) {
		fill_power();
		fill_walls();
		fill_schemes();
		look_fill();
		fill_fonts();
		fill_version();
	}
}

LOCAL void changed( INT id )
{
	if ( look_changed(id) ) {
		return;
	}
	switch ( id ) {
	case P_USERS:
		users_buttons();
		break;
	case P_U_ADMIN:
		users_do(id);	/* the list read again sets the switch back when it was refused */
		break;
	case P_WALLS:
	case P_WALL_MODE:
		wall_set();
		break;
	case P_SCHEMES:
		scheme_set();
		break;
	case P_FONTS:
		font_chosen();
		break;
	case P_FONT_USE:
		font_use();
		break;
	case P_WD_ON:
		ui_off(&ui, P_WD_SEC, ui_value(&ui, P_WD_ON) == 0);
		break;
	case P_BR_AUTO:
		ui_off(&ui, P_BR_NUM, ui_value(&ui, P_BR_AUTO) != 0);
		break;
	case P_SND_OUTS:
		sound_set();
		break;
	case P_SND_VOL:
		sound_level();
		break;
	case P_SND_KEEP:
		sound_keep();
		break;
	case P_SCR_LIST:
		screen_chosen();
		break;
	case P_SCR_OUT:
		scr_out = ui_value(&ui, P_SCR_OUT) - 1;
		fill_screen();
		break;
	case P_SCR_USE:
		break;
	case P_SCR_SIDE:
		mirror_chosen();
		break;
	case P_CPU_LIST:
		cpu_chosen();
		break;
	case P_IRQ_LIST:
		irq_chosen();
		break;
	default:
		break;
	}
}

LOCAL void pressed( INT id )
{
	switch ( id ) {
	case P_U_ADD:
	case P_U_DEL:
	case P_U_LOGOUT:
		users_do(id);
		break;
	case P_SHOW:
	{
		INT	k = ui_value(&ui, P_DEVS) - 1;

		if ( k >= 0 && k < NDEV ) {
			char	s[32];

			open_page(dev_pages[k]);
			snprintf(s, sizeof(s), "sysenv: page %d\n", (INT)( k + 1 ));	/* its row in the list, from 1 */
			DLOG(APP, (CONST UB *)s);
		}
		break;
	}
	case P_BACK:
	case P_SCR_CANCEL:
	case P_KBD_CANCEL:
		devs_show();
		break;
	case P_SCR_SET:
		screen_set();
		break;
	case P_SCR_IDENT:
	{
		T_DTANS	an;
		TS_UUID	nil;

		memset(&nil, 0, sizeof(nil));
		(void)desk_req(DT_RQ_SCREEN, &nil, 0, 0, "IDENT", &an);
		DLOG(APP, (CONST UB *)"sysenv: screens identified\n");
		break;
	}
	case P_KBD_SET:
		kbd_set();
		break;
	case P_NET_SET:
		net_set();
		break;
	case P_PERF_SET:
		perf_set();
		break;
	case P_CPU_SET:
		cpu_set();
		break;
	case P_IRQ_SET:
		irq_set();
		break;
	case P_BR_SET:
		browser_set();
		break;
	case P_USB_AGAIN:
		fill_usb();
		break;
	case P_BT_SCAN:
		bt_cmd(BT_C_SCAN);
		bt_asked = ui_now();
		bt_at = bt_asked + BT_MS;
		fill_bt();
		break;
	case P_BT_PAIR:
		bt_cmd(BT_C_PAIR);
		bt_asked = ui_now();		/* read again while the connection is set up */
		bt_at = bt_asked + BT_MS;
		fill_bt();
		break;
	case P_BT_FORGET:
		bt_cmd(BT_C_FORGET);
		fill_bt();
		break;
	case P_BT_AGAIN:
		fill_bt();
		break;
	case P_PROG_INFO:
		prog_detail();
		break;
	case P_FONT_INFO:
		font_detail();
		break;
	case P_SND_TEST:
		sound_test();
		break;
	case P_SLEEP:
		if ( sys_write(OB_SYS_POWER, "SLEEP") < E_OK ) tell("スリープできません。");
		break;
	case P_RESTART:
		power(TRUE);
		break;
	case P_OFF:
		power(FALSE);
		break;
	case P_LK_DEFAULT:
		look_all(TRUE);
		break;
	case P_LK_CANCEL:
		look_all(FALSE);
		break;
	default:
		break;
	}
}

/* Whether a notice is of the system object, which the window's channel is told of too */
LOCAL BOOL sys_said( CONST T_OBNTM *m )
{
	TS_UUID	u;

	return (BOOL)( ui_uuid(SYSDEF_SYSTEM, &u) >= E_OK && memcmp(&u, &m->uuid, sizeof(u)) == 0 );
}

/* What plays sound, told to the window's channel as it changes (sound_told) */
LOCAL ID sound_watch( void )
{
	TS_UUID	u;
	T_OBNTF	req;
	ID	k;

	if ( ui_uuid(SYSDEF_SYSTEM, &u) < E_OK || ( k = ob_opn_obj(&u, OB_OP_ATRRD) ) <= 0 ) return 0;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	if ( ob_ntf_evt(k, OB_SYS_SOUND, &req, ui.port) <= 0 ) {
		ob_cls_obj(k);
		return 0;
	}
	return k;
}

/*
 * Until something is told, or the first of what has a time: the look
 * waiting to be kept, and a page of measured values read again while
 * it is shown (電源管理: the clock and the temperature; ネットワーク
 * アダプタ: the counts of the frames and the Wi-Fi's signal). What is
 * told is read again as it is told: サウンド (sound_told), the adapters
 * (adp_told), the AC adapter and the batteries of 電源管理 (pw_told), and
 * フォント設定, whose window's notices come to the same channel.
 */
LOCAL TMO wait_for( void )
{
	INT	sh = ui_sheet(&ui);
	UD	at = ~(UD)0;

	if ( lk_unkept ) at = lk_at;
	if ( sh == S_POWER && perf_at < at ) at = perf_at;
	if ( sh == S_D_NET && net_at < at ) at = net_at;
	if ( sh == S_D_BT && bt_seek && bt_at < at ) at = bt_at;
	if ( sh == S_USERS && u_again != 0 && u_again < at ) at = u_again;
	return ( at == ~(UD)0 ) ? TMO_FEVR : ui_left(at);
}

/* What has its time come, done */
LOCAL void due( void )
{
	UD	now = ui_now();

	if ( lk_unkept && now >= lk_at ) look_keep();	/* the look, once the hand has stopped */
	if ( ui_sheet(&ui) == S_POWER && now >= perf_at ) fill_perf_state();
	if ( ui_sheet(&ui) == S_D_NET && now >= net_at ) {
		net_at = now + NET_MS;
		fill_net();
	}
	if ( ui_sheet(&ui) == S_D_BT && bt_seek && now >= bt_at ) {
		bt_at = now + BT_MS;
		fill_bt();				/* the findings so far; the last time, all of them */
	}
	if ( u_again != 0 && now >= u_again ) {
		u_again = 0;
		if ( ui_sheet(&ui) == S_USERS ) users_fill();
	}
}

int main( void )
{
	T_OBNTM	m;
	INT	id, ev;
	ID	ksnd;

	{
		char	a[8];

		if ( ts_get_arg(NULL, 0) == (SZ)sizeof(a) && ts_get_arg(a, sizeof(a)) == (SZ)sizeof(a)
		  && memcmp(a, "selftest", sizeof(a)) == 0 ) {
			return selftest();
		}
	}
	ui_icon(SYSDEF_PROG_SYSENV);
	/*
	 * the window stands for the program object: opened again, from a
	 * page's link, a copy or a device, this window is told ("once")
	 */
	ui_shows(SYSDEF_PROG_SYSENV);
	/*
	 * The bar down the right: the panel's sheets scroll in it when the
	 * screen leaves the window shorter than the panel (scroll="true"
	 * on its tags); the buttons at the sheets' foot stay in sight.
	 */
	ui_attr(WM_ATTR_RBAR | UI_ATTR_HIDDEN | UI_ATTR_TAGPULL);	/* filled hidden, and shown once (ui_reveal); its tags pulled out */
	if ( ui_open(&ui, SYSDEF_BOX_SYSENV, PN_MAIN, wm_new_x(160), wm_new_y(80)) < E_OK ) {
		DLOG(APP, (CONST UB *)"sysenv: no window\n");
		return 1;
	}
	ui_names(&ui, P_DEVS, dev_names, NDEV);
	ui_set_value(&ui, P_DEVS, 1);
	fill_power();
	fill_walls();
	fill_schemes();
	look_start();
	fill_fonts();
	fill_version();
	/*
	 * the object and the 固有データ it was opened with (T_PRCOPEN): the
	 * page shown before the window comes up, a copy's question after
	 */
	{
		SZ		n = ts_get_arg(NULL, 0);	/* the whole argument's size, the data after it */
		T_PRCOPEN	*a = (T_PRCOPEN *)calloc(1, ( n > (SZ)sizeof(T_PRCOPEN) ) ? (size_t)n : sizeof(T_PRCOPEN));

		if ( a == NULL ) {
			tell("メモリが足りないため、開いたページを表示できませんでした。");
		} else {
			if ( n > 0 ) n = ts_get_arg(a, ( n > (SZ)sizeof(T_PRCOPEN) ) ? n : (SZ)sizeof(T_PRCOPEN));
			if ( n >= (SZ)sizeof(TS_UUID) ) {
				CONST UB	*data = dt_prcopen_data(a, n);

				opened_on(&a->target, ( data != NULL ) ? (CONST char *)data : "", FALSE);
			}
			free(a);
		}
	}
	listen();
	ui_reveal(&ui);
	DLOG(APP, (CONST UB *)"sysenv: ready\n");
	if ( copy_due ) {
		copy_due = FALSE;
		copy_open(&copy_obj);
	}

	ksnd = sound_watch();
	while ( !closing ) {
		for ( TMO tmo = wait_for(); !closing && ui_wait(&ui, &m, tmo) >= E_OK; tmo = TMO_POL ) {
			if ( m.event == OB_E_CHANGE && m.recno == OB_SYS_SOUND && sys_said(&m) ) {
				if ( ui_sheet(&ui) == S_D_SOUND ) sound_told();
				continue;
			}
			if ( told(&m) ) continue;
			if ( adp_told(&m) ) continue;
			if ( pw_told(&m) ) continue;
			if ( fsw.open && ui_mine(&fsw.w, &m) ) {
				fs_event(&m);
				continue;
			}
			if ( !ui_mine(&ui, &m) ) continue;	/* of a window gone: フォント設定 closed */
			ev = ui_event(&ui, &m, &id);
			switch ( ev ) {
			case UI_EV_CLOSE:
				closing = TRUE;
				break;
			case UI_EV_MENU:
				menu(&m);
				break;
			case UI_EV_DROP:
				drop();
				break;
			case UI_EV_KEY:
				if ( ( m.mods & ( 0x01 | 0x10 ) ) != 0 ) {
					UB	c = wm_key_char(m.code, m.mods);

					if ( c == 'e' || c == 'E' ) closing = TRUE;
				}
				break;
			case UI_EV_CHANGE:
				changed(id);
				break;
			case UI_EV_BUTTON:
				pressed(id);
				break;
			case UI_EV_SHEET:
				if ( id == S_POWER ) power_sheet();
				if ( id == S_USERS ) users_fill();
				break;
			case UI_EV_TAGPULL:
				page_carry(&m, id);
				break;
			default:
				break;
			}
		}
		if ( !closing ) due();
	}
	if ( ksnd > 0 ) ob_cls_obj(ksnd);
	if ( told_port > 0 ) {
		ob_cls_obj(told_port);
		(void)ob_del_obj(&told_ch);
	}
	if ( adp_kn > 0 ) ob_cls_obj(adp_kn);
	if ( adp_kdevs > 0 ) ob_cls_obj(adp_kdevs);
	pw_close();
	look_keep();
	fset_close();
	if ( snd_key > 0 ) ob_cls_obj(snd_key);
	ui_close(&ui);
	DLOG(APP, (CONST UB *)"sysenv: closed\n");
	return 0;
}
