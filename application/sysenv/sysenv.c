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
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ts/ui.h>
#include <ts/obatr.h>
#include <ts/conf.h>
#include <ts/sysdef.h>
#include <ts/uuid.h>
#include <tk/typedef.h>
#include <ts/bt.h>
#include <ts/look.h>
#include <ts/json.h>
#include <ts/dtreq.h>
#include <ts/snd.h>
#include <ts/disp.h>
#include <ts/wm.h>
#include <ts/vobjsz.h>
#include <ts/tvvop.h>
#include <ts/tvpage.h>
#include <ts/brlimit.h>
#include "../dtask.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define TICK_MS		20

/* The sheets: the tags, and the devices' pages opened from 〈機器情報〉 */
#define S_DEVS		1
#define S_POWER		2
#define S_USERS		3
#define S_WALL		4
#define S_SCHEME	5
#define S_LOOK		6
#define S_FONT		7
#define S_VERSION	8
#define S_D_SCREEN	9
#define S_D_NET		10
#define S_D_USB		11
#define S_D_DISK	12
#define S_D_VIDEO	13
#define S_D_KBD		14
#define S_D_SOUND	15
#define S_D_CPU		16
#define S_D_BT		17
#define S_D_BROWSER	18

/* The parts, by the numbers the data box (SYSDEF_BOX_SYSENV) gives them */
#define P_DEVS		1
#define P_SHOW		2
#define P_USERS		180		/* 〈ユーザ管理〉: the accounts, */
#define P_U_ADD		181		/* 追加..., */
#define P_U_ADMIN	182		/* 管理者権限: the switch, the chosen user's state (183 is not used) */
#define P_U_DEL		184		/* 削除..., */
#define P_U_LOGOUT	185		/* ログアウト..., */
#define P_U_WHY		186		/* and why they cannot be worked */
#define P_POWER_NOW	3
#define P_BATTERY	4
#define P_PM		5
#define P_RESTART	6
#define P_OFF		7
#define P_SLEEP		168
#define P_BTN_LBL	169
#define P_BTN_SLEEP	170
#define P_LID_LBL	171
#define P_LID_SLEEP	172
#define P_WALLS		8
#define P_WALL_MODE	9
#define P_SCHEMES	11
#define P_FONTS		13
#define P_FONT_INFO	14
#define P_VER_NAME	15
#define P_VER_KERNEL	16
#define P_VER_BUILD	17
#define P_VER_BOARD	18
#define P_VER_CPU	19
#define P_VER_MEM	20
#define P_PROGS		21
#define P_BACK		22
#define P_SCR_LIST	23
#define P_SCR_CANCEL	25
#define P_SCR_SET	26
#define P_NET_1		27
#define P_BT_LIST	173
#define P_BT_SCAN	174
#define P_BT_PAIR	175
#define P_BT_FORGET	176
#define P_BT_AGAIN	177
#define P_SND_NOTE	178
#define P_USB_LIST	33
#define P_USB_AGAIN	34
#define P_DISK_LIST	35
#define P_VID_1		36
#define P_KBD_TYPE	39
#define P_KBD_MODE	40
#define P_KBD_CANCEL	41
#define P_KBD_SET	42
#define P_SND_1		43
#define P_PROG_INFO	46
#define P_SND_OUTS	47
#define P_SND_TEST	48
#define P_SND_VOL	49
#define P_SND_VOL_BOX	81
#define P_SND_KEEP	82
#define P_FONT_USE	83
#define P_SCR_SIZE	84		/* the width and the height, typed */
#define P_SCR_FIT	85		/* 比を保つ, 全体に広げる */
#define P_SCR_SCALE	86		/* 表示の倍率: the scales the screen can take (画面's SCALES) */
#define P_SCR_OUT	91		/* 画面: the outputs, the main one first (画面's OUTi), where there is more than one */
#define P_SCR_USE	92		/* 使う, 使わない: the output chosen, not the main one */
#define P_SCR_SIDE	93		/* 主画面の右, 主画面の下, 主画面の左, 主画面の上, 主画面の複製 */
#define P_SCR_IDENT	94		/* 識別: each screen's number shown on it */
#define P_NET_LIST	120		/* 〈ネットワークアダプタ〉: 自動 and the adapters; the row chosen is the one to use */
#define P_NET_SET	122

/* 〈機器情報〉の〈プロセッサ〉: the processors' roles and the devices' interrupts (design 4.5) */
#define P_CPU_LIST	130		/* the processors and their roles */
#define P_CPU_ROLE	131		/* 普通, 雑務, 実時間 */
#define P_CPU_SET	132
#define P_IRQ_LIST	133		/* the devices whose interrupts are known */
#define P_IRQ_CPU	134		/* the processor the chosen one's interrupts go to, 0 the system's choice */
#define P_IRQ_SET	135

/* 〈機器情報〉の〈ブラウザ〉: how many renderers the browser keeps at once */
#define P_BR_AUTO	136		/* 自動: the memory says */
#define P_BR_NUM	137		/* the number, when not 自動 */
#define P_BR_SET	138
#define P_BR_NOW	139		/* the limit that comes of it */

/* 〈ウィンドウ〉: a volume's value is shown in the box numbered after it */
#define P_LK_ON		50
#define P_LK_OPA	51
#define P_LK_WHOLE	53
#define P_LK_WASH	54
#define P_LK_WASH_STR	55
#define P_LK_BAR	57
#define P_LK_BAR_STR	58
#define P_LK_ROUND	60
#define P_LK_SHD_DARK	62
#define P_LK_SHD_XY	64
#define P_LK_SHD_SIZE	65
#define P_LK_BLUR	67
#define P_LK_MOTION	69
#define P_LK_LIVE	71
#define P_LK_DEFAULT	72
#define P_LK_CANCEL	73
#define P_LK_GPU	74	/* GPUで合成: whatever the look, so never turned off with it */

/* 〈電源管理〉: the processors' clock and the watchdog */
#define P_CPU_MAX	75
#define P_CPU_NOW	76
#define P_SUPPLY	77
#define P_WD_ON		78
#define P_WD_SEC	79
#define P_PERF_SET	80
#define P_CPU_NOTE	87		/* the line under the clock's limit */
#define P_CPU_NOW_LBL	88		/* the words before the clock now, the supply, the limit */
#define P_SUPPLY_LBL	89
#define P_CPU_MAX_LBL	90

/*
 * On a PC the processor and its firmware choose the clock (HWP): the
 * limit is not offered, and CPU_MHZ is neither shown as chosen nor
 * written (the kernel does not use it there, cpuclk.c)
 */
#ifdef __x86_64__
#define CPU_BY_FIRMWARE	1
#else
#define CPU_BY_FIRMWARE	0
#endif

#define PN_MAIN		1
#define PN_TELL		10
#define PN_POWER	11
#define PN_SCREEN	12
#define PN_PROG		13
#define PN_SYSUP	22		/* the system being updated: what, and how far */
#define PN_TREE		33		/* a tree's detail */
#define PN_PKGRUN	34		/* a tree being installed or deleted: what, and how far */
#define PN_TELL2	23		/* told in two lines */
#define PN_ASK3		24		/* asked in three lines */
#define B_ASK3		4
#define PN_ASK4		25		/* asked in four lines: the update that converts the system's disk */
/* a program's detail with the person's answer kept for watching other programs' windows, which it takes back */
#define PN_PROG_PEEK	26
/* the same two with a line more: the functions of 〈機能〉 the program declares */
#define PN_PROG_FN	27
#define PN_PROG_PEEK_FN	28
#define B_PEEK_OFF	107
/* the same four for TACL, with the button that makes the person's seal key anew (ob_seal_reset) */
#define PN_PROG_SEAL		29
#define PN_PROG_SEAL_FN		30
#define PN_PROG_SEAL_PEEK	31
#define PN_PROG_SEAL_PEEK_FN	32
#define B_SEAL_RESET	108
#define B_ASK4		5
#define B_POWER		3
#define B_RESTART	105

/* 〈書体〉's window フォント設定 and the panels it asks with */
#define PN_FONTSET	14
#define PN_FONT_FAMILY	15
#define PN_FONT_END_NEW	16
#define PN_FONT_END_SAME 17
#define PN_FONT_END_UPD	18
#define PN_FONT_REG	19
#define PN_FONT_REG_SAME 20
#define PN_FONT_DEL	21
#define B_FONT_NOT_END	161		/* 登録しないで終了, 更新しないで終了 */
#define B_FONT_REG_END	163		/* 登録して終了 */
#define B_FONT_UPD_END	164		/* 更新して終了 */
#define B_FONT_REG	165		/* 登録 */
#define B_FONT_UPD	166		/* 更新 */
#define B_FONT_DEL	167		/* 削除 */

LOCAL CONST char *CONST dev_names[] = {
	"画面サイズ／色数", "ネットワークアダプタ", "ＵＳＢ接続機器", "ディスク",
	"ビデオアダプタ", "キーボード", "サウンド", "プロセッサ", "Bluetooth", "ブラウザ",
};
LOCAL CONST INT dev_pages[] = { S_D_SCREEN, S_D_NET, S_D_USB, S_D_DISK, S_D_VIDEO, S_D_KBD, S_D_SOUND, S_D_CPU, S_D_BT, S_D_BROWSER };
#define NDEV	10

LOCAL UI	ui;
LOCAL BOOL	closing;
LOCAL TS_UUID	*ask_win = NULL;	/* the window the desktop's panels go over, when not ui's */
LOCAL UB	*text = NULL;		/* the record last read, whole however long */
LOCAL CONST char *desk_name = NULL;	/* the name (T_DTREQ's name) the next request to the desktop carries */

/* What lists show: names kept here, as many as there are */
typedef char	NAME64[64];
LOCAL NAME64	*wall_name = NULL;
LOCAL TS_UUID	*wall_id = NULL;
LOCAL INT	nwall, wall_cur;
LOCAL char	scheme_name[WM_SCHEME_MAX][32];
LOCAL INT	nscheme;
LOCAL NAME64	*prog_name = NULL;
LOCAL TS_UUID	*prog_id = NULL;
LOCAL INT	nprog;

/* What each program's metadata says (tessronos.program) */
typedef struct {
	char	name[64];		/* the list's row: what fits at a whole letter */
	char	*id;			/* whole (malloc); NULL none */
	char	kind[16];		/* app, accessory, utility, command */
	char	version[24];		/* R, 13 digits, a dot and 3 digits at most (what a version is) */
	BOOL	builtin;	/* carried in the desktop: not deleted */
	BOOL	kept;		/* one the system's boxes need (SYSDEF_PROGS_KEPT): not deleted either */
	BOOL	system;		/* the system's own ("source": "system"): said so, and deleted all the same */
	char	*funcs;		/* the labels of the functions of 〈機能〉 it declares, split by 、, whole (malloc); NULL none */
	BOOL	tree;		/* a package of a tree whose top "/" links to (design 12.1.1), not a program */
	char	arch[16];	/* a tree's: the processor its programs run on */
	INT	files, objs;	/* a tree's: its files, and the objects it was made into */
	D	bytes;		/* a tree's: the bytes of its files */
} PROGINFO;
LOCAL PROGINFO	*prog_info = NULL;
LOCAL char	**usb_line = NULL;	/* a USB device's line each, whole */
LOCAL INT	nusb = 0;
LOCAL char	(*disk_line)[80] = NULL;
/* The sizes the display offers, as many as it lists */
typedef struct {
	INT	w, h;
	char	name[40];
} SCRMODE;
LOCAL SCRMODE	*modes;
LOCAL CONST char **mode_nm;
LOCAL INT	nmode, mode_cap, mode_cur;

/* A list's names, as pointers to what is kept */
LOCAL void names_of( INT num, NAME64 *v, INT n )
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
LOCAL INT lines_of( CONST UB *t, INT len, CONST char *key, char ***p_v )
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

LOCAL void lines_free( char **v, INT n )
{
	INT	i;

	for ( i = 0; v != NULL && i < n; i++ ) free(v[i]);
	free(v);
}

/* ---------------------------------------------------------------- objects */

/* A record of an object read whole into text, however long; its length or an error */
LOCAL INT rec_of( CONST TS_UUID *u, INT recno )
{
	UB	*b;
	INT	len = ui_rec_all(u, recno, 0, &b);

	if ( len < 0 ) return len;
	free(text);
	text = b;
	return len;
}

LOCAL INT sys_rec( INT recno )
{
	TS_UUID	u;

	if ( ui_uuid(SYSDEF_SYSTEM, &u) < E_OK ) return E_SYS;
	return rec_of(&u, recno);
}

/* The screen's mode, from the screen's own object 画面 (SIZE, BPP, DRIVER, MODES) */
LOCAL INT disp_rec( void )
{
	CONST TS_UUID	u = OB_UUID_DISPLAY_INIT;

	return rec_of(&u, OB_DSP_MODE);
}

LOCAL ER sys_write( INT recno, CONST char *s )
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
LOCAL ER dev_put( CONST char *key, CONST char *val )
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
LOCAL ER dev_link_put( CONST char *role, CONST TS_UUID *target, CONST char *label )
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

LOCAL BOOL dev_get( CONST char *key, char *v, INT max )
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
LOCAL INT box_links( CONST char *box, TS_UUID **p_ids, NAME64 **p_names )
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

LOCAL void val_of( INT len, CONST char *key, char *v, INT max )
{
	if ( len <= 0 || !cf_get(text, len, key, 0, v, max) ) snprintf(v, max, "（不明）");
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

LOCAL void fill_version( void )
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

LOCAL void fill_perf( void );

/*
 * 〈電源管理〉's supply and batteries. On a PC they are the ACPI's
 * device objects (OB_S_POWER, design 3.10.6): the AC adapter "acpower"
 * (ONLINE) and the batteries "battery0", "battery1" (PRESENT, STATE,
 * REMAINING, FULL, UNIT, CRITICAL), each one's record 1 read, and read
 * again when the object tells of a change of it -- the firmware's
 * notifications of the adapter and the batteries, and the kernel's own
 * reading of the batteries every 30 seconds for the firmware that tells
 * nothing. Two batteries are shown as one, their charges added. With no
 * such objects (a Raspberry Pi) the machine runs off its supply.
 */
#define PW_NOBJ		6
#define PW_NTF		30		/* the ids of the notices: PW_NTF and the object's index */

typedef struct {
	TS_UUID	u;
	char	name[16];
	ID	key;			/* opened for its notices: the adapter and the batteries */
} PWOBJ;

LOCAL PWOBJ	pw_obj[PW_NOBJ];
LOCAL INT	npw = -1;		/* -1 not yet looked for */
LOCAL char	pw_said[CF_VAL_MAX * 3];

/* The power objects found, and those that tell of the supply watched */
LOCAL void pw_find( void )
{
	TS_UUID		*ids = NULL;
	T_OBREF		r;
	T_OBNTF		req;
	PWOBJ		*p;
	INT		cnt, i;

	npw = 0;
	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_POWER, &ids);
	for ( i = 0; i < cnt && npw < PW_NOBJ; i++ ) {
		if ( ob_ref_obj(&ids[i], &r) < E_OK ) continue;
		p = &pw_obj[npw];
		memset(p, 0, sizeof(*p));
		p->u = ids[i];
		(void)ob_ref_nam(&ids[i], (UB *)p->name, (SZ)sizeof(p->name), NULL);	/* "battery0": the system's short names */
		if ( strcmp(p->name, "acpower") == 0 || strncmp(p->name, "battery", 7) == 0 ) {
			p->key = ob_opn_obj(&p->u, OB_OP_ATRRD);
			memset(&req, 0, sizeof(req));
			req.events = OB_E_CHANGE;
			req.id = PW_NTF + npw;
			if ( p->key > 0 && ob_ntf_evt(p->key, OB_PW_STATE, &req, ui.port) <= 0 ) {
				ob_cls_obj(p->key);
				p->key = 0;
			}
		}
		npw++;
	}
	free(ids);
}

/* An object's state, into text: its length, 0 when it cannot be read */
LOCAL INT pw_rec( PWOBJ *p )
{
	INT	len = rec_of(&p->u, OB_PW_STATE);

	return ( len > 0 ) ? len : 0;
}

/* A number of the state, -1 when it is not there */
LOCAL INT pw_num( INT len, CONST char *key )
{
	char	v[CF_VAL_MAX];

	return ( len > 0 && cf_get(text, len, key, 0, v, sizeof(v)) ) ? cf_num(v, -1) : -1;
}

/* A charge, in Wh with two places, or in mAh */
LOCAL void charge_of( INT amount, BOOL mah, char *s, INT max )
{
	if ( mah ) {
		snprintf(s, (size_t)max, "%dmAh", amount);
	} else {
		snprintf(s, (size_t)max, "%d.%02dWh", amount / 1000, ( amount % 1000 ) / 10);
	}
}

LOCAL void fill_supply( void )
{
	char	v[CF_VAL_MAX], now[32], bat[CF_VAL_MAX * 2], a[24], b[24], said[CF_VAL_MAX * 3];
	INT	i, len, nbat = 0, npresent = 0, online = -1, rem = 0, full = 0, pc = -1, k;
	BOOL	mah = FALSE, unit_set = FALSE, dis = FALSE, chg = FALSE, notfull = FALSE, crit = FALSE;

	if ( npw < 0 ) pw_find();
	for ( i = 0; i < npw; i++ ) {
		PWOBJ	*p = &pw_obj[i];

		if ( strcmp(p->name, "acpower") == 0 ) {
			len = pw_rec(p);
			if ( len > 0 ) online = pw_num(len, "ONLINE");
			continue;
		}
		if ( strncmp(p->name, "battery", 7) != 0 ) continue;
		nbat++;
		len = pw_rec(p);
		if ( pw_num(len, "PRESENT") != 1 ) continue;
		npresent++;
		v[0] = 0;
		(void)cf_get(text, len, "STATE", 0, v, sizeof(v));
		if ( strcmp(v, "discharging") == 0 ) {
			dis = TRUE;
		} else if ( strcmp(v, "charging") == 0 ) {
			chg = TRUE;
		} else if ( strcmp(v, "full") != 0 ) {
			notfull = TRUE;
		}
		if ( pw_num(len, "CRITICAL") == 1 ) crit = TRUE;
		if ( pc < 0 ) pc = pw_num(len, "PERCENT");
		(void)cf_get(text, len, "UNIT", 0, v, sizeof(v));
		if ( !unit_set ) {
			mah = (BOOL)( strcmp(v, "mAh") == 0 );
			unit_set = TRUE;
		} else if ( mah != (BOOL)( strcmp(v, "mAh") == 0 ) ) {
			continue;			/* a charge in the other unit is not added */
		}
		k = pw_num(len, "FULL");
		if ( k <= 0 ) k = pw_num(len, "DESIGN");
		if ( k > 0 && pw_num(len, "REMAINING") >= 0 ) {
			full += k;
			rem += pw_num(len, "REMAINING");
		}
	}

	/* the adapter's word, else a battery that discharges: the machine runs off it */
	snprintf(now, sizeof(now), "%s", ( online == 0 || ( online < 0 && dis ) ) ? "バッテリ" : "ＡＣ電源");
	if ( nbat == 0 ) {
		snprintf(bat, sizeof(bat), "なし");
	} else if ( npresent == 0 ) {
		snprintf(bat, sizeof(bat), "バッテリが入っていません");
	} else {
		if ( full > 0 ) pc = (INT)( (D)rem * 100 / full );
		if ( pc > 100 ) pc = 100;
		if ( pc >= 0 ) {
			snprintf(bat, sizeof(bat), "%d%%　", pc);
		} else {
			snprintf(bat, sizeof(bat), "（残量不明）　");
		}
		strncat(bat, dis ? "放電中" : chg ? "充電中" : notfull ? "充電していません" : "満充電",
			sizeof(bat) - strlen(bat) - 1);
		if ( crit ) strncat(bat, "（残りわずか）", sizeof(bat) - strlen(bat) - 1);
		if ( full > 0 ) {
			charge_of(rem, mah, a, sizeof(a));
			charge_of(full, mah, b, sizeof(b));
			snprintf(v, sizeof(v), "　残り %s（満充電 %s）", a, b);
			strncat(bat, v, sizeof(bat) - strlen(bat) - 1);
		}
	}
	ui_set_text(&ui, P_POWER_NOW, now);
	ui_set_text(&ui, P_BATTERY, bat);

	/* what the firmware tells of power, when it tells anything */
	if ( npw > 0 ) {
		CONST char	*nm[] = { "battery", "acpower" };
		CONST char	*jp[] = { "バッテリ", "ＡＣアダプタ" };
		char		pm[CF_VAL_MAX * 2];
		INT		j, m = 0;

		/* ＡＣＰＩ, and what it tells of when that fits the box: the battery and the adapter */
		snprintf(pm, sizeof(pm), "ＡＣＰＩ");
		for ( j = 0; j < 2; j++ ) {
			for ( i = 0; i < npw && strncmp(pw_obj[i].name, nm[j], strlen(nm[j])) != 0; i++ ) ;
			if ( i >= npw ) continue;
			strncat(pm, ( m++ == 0 ) ? "（" : "、", sizeof(pm) - strlen(pm) - 1);
			strncat(pm, jp[j], sizeof(pm) - strlen(pm) - 1);
		}
		if ( m > 0 ) strncat(pm, "）", sizeof(pm) - strlen(pm) - 1);
		ui_set_text(&ui, P_PM, pm);
	} else {
		ui_set_text(&ui, P_PM, "対応しない");
	}

	snprintf(said, sizeof(said), "%s / %s", now, bat);
	if ( strcmp(said, pw_said) != 0 ) {
		/* told when it changes, for the tests of the screen */
		snprintf(pw_said, sizeof(pw_said), "%s", said);
		DLOG(APP, (CONST UB *)"sysenv: power ");
		DLOG(APP, (CONST UB *)pw_said);
		DLOG(APP, (CONST UB *)"\n");
	}
}

/* A notice of the adapter or a battery: the supply read again */
LOCAL BOOL pw_told( CONST T_OBNTM *m )
{
	if ( npw <= 0 || m->id < PW_NTF || m->id >= PW_NTF + npw ) return FALSE;
	fill_supply();
	return TRUE;
}

LOCAL void pw_close( void )
{
	INT	i;

	for ( i = 0; i < npw; i++ ) {
		if ( pw_obj[i].key > 0 ) ob_cls_obj(pw_obj[i].key);
		pw_obj[i].key = 0;
	}
}

/*
 * The machine's sleep, where it has one (the system object says): the
 * button スリープ and the rows of the power button and the lid, which
 * stand where the row of the processors' limit stands on a machine that
 * has that row. Shown or hidden only while 〈電源管理〉 is shown, as
 * row_show says why; the page shown again does it again (power_sheet).
 */
LOCAL void sleep_rows( void )
{
	char	v[CF_VAL_MAX];
	INT	len = sys_rec(OB_SYS_POWER);
	BOOL	can = ( len > 0 && cf_get(text, len, "CAN", 0, v, sizeof(v)) && strstr(v, "SLEEP") != NULL );

	if ( can ) {
		ui_set_value(&ui, P_BTN_SLEEP, cf_get(text, len, "BUTTON_SLEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0);
		ui_set_value(&ui, P_LID_SLEEP, cf_get(text, len, "LID_SLEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0);
	}
	if ( ui_sheet(&ui) != S_POWER ) return;
	ui_show(&ui, P_SLEEP, can);
	ui_show(&ui, P_BTN_LBL, can);
	ui_show(&ui, P_BTN_SLEEP, can);
	ui_show(&ui, P_LID_LBL, can);
	ui_show(&ui, P_LID_SLEEP, can);
}

LOCAL void fill_power( void )
{
	char	v[CF_VAL_MAX];
	INT	len;

	fill_supply();
	len = sys_rec(OB_SYS_POWER);
	if ( len <= 0 || !cf_get(text, len, "CAN", 0, v, sizeof(v)) || strstr(v, "RESTART") == NULL ) {
		ui_off(&ui, P_RESTART, TRUE);
		ui_off(&ui, P_OFF, TRUE);
	}
	sleep_rows();
	fill_perf();
}

/*
 * 〈電源管理〉's clock and watchdog. The machine's settings CPU_MHZ (the
 * limit in MHz, 0 the most the firmware allows, CPU_DEFAULT with no
 * line) and WATCHDOG (seconds, 0 off) are what the system takes; what
 * it made of them is read back from the system object's record of the
 * hardware (OB_SYS_HW), which the firmware's answers fill.
 */
#define CPU_DEFAULT	1800
#define WD_DEFAULT	30
#define PERF_MS		2000		/* the state read again every two seconds while shown */
#define PERF_SOON_MS	600		/* and soon after a setting, once the system has taken it */

LOCAL CONST INT	cpu_mhz_of[] = { 1500, 1800, 2000, 2200, 0 };
#define NCPU		( (INT)( sizeof(cpu_mhz_of) / sizeof(cpu_mhz_of[0]) ) )

LOCAL UD	perf_at;		/* when the state is read again */
LOCAL char	perf_said[CF_VAL_MAX * 2];

/* A rate in Hz of the record, in MHz: 2.4GHz is beyond what cf_num's INT holds; 0 when not a number */
LOCAL INT mhz_of( INT len, CONST char *key )
{
	char	v[CF_VAL_MAX];
	UINT	u = 0;
	INT	i;

	if ( len <= 0 || !cf_get(text, len, key, 0, v, sizeof(v)) ) return 0;
	for ( i = 0; v[i] >= '0' && v[i] <= '9'; i++ ) u = u * 10 + (UINT)( v[i] - '0' );
	return ( i > 0 && v[i] == 0 ) ? (INT)( u / 1000000 ) : 0;
}

/*
 * A row of words and a box shown or not, changed only when it changes:
 * the state is read every two seconds. Only while 〈電源管理〉 is shown:
 * the parts of a sheet not shown read as not shown, and the window
 * manager does not take a part hidden then (part.c); one hidden while
 * its sheet is shown stays hidden as the tags go from sheet to sheet.
 * The page shown again (UI_EV_SHEET) sets the rows again (power_sheet).
 */
LOCAL INT	clock_row = -1, supply_row = -1, limit_row = -1;

LOCAL void row_show( INT *was, INT label, INT box, BOOL shown )
{
	if ( *was == (INT)shown || ui_sheet(&ui) != S_POWER ) return;
	*was = (INT)shown;
	ui_show(&ui, label, shown);
	ui_show(&ui, box, shown);
}

LOCAL void fill_perf_state( void )
{
	char	v[CF_VAL_MAX], s[CF_VAL_MAX * 2], w[CF_VAL_MAX + 16];
	INT	len = sys_rec(OB_SYS_HW), hz, lim, mx, base;
	UINT	thr;
	BOOL	known;

	perf_at = ui_now() + PERF_MS;
	hz = mhz_of(len, "ARM_HZ");
	mx = mhz_of(len, "ARM_MAX_HZ");
	base = -1;
	lim = ( len > 0 && cf_get(text, len, "ARM_LIMIT_MHZ", 0, v, sizeof(v)) ) ? cf_num(v, -1) : -1;
#if CPU_BY_FIRMWARE
	/*
	 * A PC's clock in MHz: the mean of the processors over the last half
	 * second, from their counters (CLOCK_MHZ, as /proc/cpuinfo's cpu MHz),
	 * and the base and turbo clocks they name; none on a virtual machine
	 */
	lim = -1;				/* kept but not used: no limit to show */
	if ( len > 0 && cf_get(text, len, "CLOCK_MHZ", 0, v, sizeof(v)) ) hz = cf_num(v, 0);
	if ( len > 0 && cf_get(text, len, "TURBO_MHZ", 0, v, sizeof(v)) ) mx = cf_num(v, 0);
	if ( len > 0 && cf_get(text, len, "BASE_MHZ", 0, v, sizeof(v)) ) base = cf_num(v, -1);
	row_show(&clock_row, P_CPU_NOW_LBL, P_CPU_NOW, hz > 0);
#else
	row_show(&clock_row, P_CPU_NOW_LBL, P_CPU_NOW, TRUE);	/* the limit is shown in it, whatever the clock */
#endif
	if ( hz > 0 ) {
		snprintf(s, sizeof(s), "%dMHz", hz);
	} else {
		snprintf(s, sizeof(s), "（不明）");
	}
	if ( lim == 0 ) {
		strncat(s, "　上限 最大", sizeof(s) - strlen(s) - 1);
	} else if ( lim > 0 ) {
		snprintf(w, sizeof(w), "　上限 %dMHz", lim);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	}
	if ( base > 0 && mx > 0 ) {
		snprintf(w, sizeof(w), "（基本 %dMHz、最大 %dMHz）", base, mx);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	} else if ( mx > 0 ) {
		snprintf(w, sizeof(w), "（最大 %dMHz）", mx);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	}
	if ( len > 0 && cf_get(text, len, "TEMPERATURE", 0, v, sizeof(v)) && strcmp(v, "unknown") != 0 ) {
		snprintf(w, sizeof(w), "　%s℃", v);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	}
	ui_set_text(&ui, P_CPU_NOW, s);
	if ( strcmp(s, perf_said) != 0 ) {
		/* told when it changes, for the tests of the screen */
		snprintf(perf_said, sizeof(perf_said), "%s", s);
		DLOG(APP, (CONST UB *)"sysenv: clock ");
		DLOG(APP, (CONST UB *)s);
		DLOG(APP, (CONST UB *)"\n");
	}

	thr = ( len > 0 && cf_get(text, len, "THROTTLED", 0, v, sizeof(v)) ) ? (UINT)cf_num(v, 0) : 0;
	/* the supply as the Raspberry Pi's firmware tells it; the row not shown where nothing tells it */
	known = (BOOL)( len > 0 && cf_get(text, len, "UNDERVOLT", 0, v, sizeof(v)) && strcmp(v, "unknown") != 0 );
	row_show(&supply_row, P_SUPPLY_LBL, P_SUPPLY, known);
	if ( !known ) {
		snprintf(s, sizeof(s), "（不明）");
	} else if ( strcmp(v, "now") == 0 ) {
		snprintf(s, sizeof(s), "低電圧（電源が足りません）");
	} else if ( strcmp(v, "before") == 0 ) {
		snprintf(s, sizeof(s), "正常（起動後に低電圧がありました）");
	} else {
		snprintf(s, sizeof(s), "正常");
	}
	if ( thr & 0x6U ) {
		strncat(s, "　クロック制限中", sizeof(s) - strlen(s) - 1);
	}
	ui_set_text(&ui, P_SUPPLY, s);
}

LOCAL void fill_perf( void )
{
	char	v[CF_VAL_MAX];
	INT	mhz = CPU_DEFAULT, wd = WD_DEFAULT, i, f[1];

	if ( dev_get("CPU_MHZ", v, sizeof(v)) ) {
		mhz = cf_num(v, CPU_DEFAULT);
		if ( mhz < 0 ) mhz = CPU_DEFAULT;
	}
	for ( i = 0; i < NCPU && cpu_mhz_of[i] != mhz; i++ ) ;
#if CPU_BY_FIRMWARE
	/* the processor and its firmware choose the clock: no limit to choose, the row not shown */
	ui_set_value(&ui, P_CPU_MAX, 0);
	if ( limit_row != 0 && ui_sheet(&ui) == S_POWER ) {
		limit_row = 0;
		ui_show(&ui, P_CPU_MAX_LBL, FALSE);
		ui_show(&ui, P_CPU_MAX, FALSE);
		ui_show(&ui, P_CPU_NOTE, FALSE);
	}
#else
	ui_set_value(&ui, P_CPU_MAX, ( i < NCPU ) ? i + 1 : 0);
#endif
	if ( dev_get("WATCHDOG", v, sizeof(v)) ) {
		wd = cf_num(v, WD_DEFAULT);
		if ( wd < 0 ) wd = WD_DEFAULT;
	}
	ui_set_value(&ui, P_WD_ON, wd > 0);
	f[0] = ( wd > 0 ) ? wd : WD_DEFAULT;
	ui_set_fields(&ui, P_WD_SEC, f, 1);
	ui_off(&ui, P_WD_SEC, wd <= 0);
	{
		char	s[80];

		snprintf(s, sizeof(s), "sysenv: settings CPU_MHZ %d WATCHDOG %d\n", mhz, wd);
		DLOG(APP, (CONST UB *)s);
	}
	fill_perf_state();
}

/* 〈電源管理〉 shown: the rows that are not to be shown hidden now that they can be, and the state read */
LOCAL void power_sheet( void )
{
	clock_row = supply_row = limit_row = -1;
	sleep_rows();
	fill_perf();
}

LOCAL void fill_walls( void )
{
	char	v[CF_VAL_MAX], w[48], m[8];
	INT	i, len;

	free(wall_id);
	free(wall_name);
	nwall = box_links(SYSDEF_WALL_BOX, &wall_id, &wall_name);
	names_of(P_WALLS, wall_name, nwall);
	wall_cur = 0;
	len = sys_rec(OB_SYS_WALL);
	if ( len > 0 && cf_get(text, len, "WALLPAPER", 0, v, sizeof(v)) && cf_word(v, 0, w, sizeof(w)) ) {
		TS_UUID	u;

		if ( ui_uuid(w, &u) >= E_OK ) {
			for ( i = 0; i < nwall; i++ ) {
				if ( memcmp(&u, &wall_id[i], sizeof(u)) == 0 ) wall_cur = i + 1;
			}
		}
	}
	ui_set_now(&ui, P_WALLS, wall_cur, wall_cur);
	ui_set_value(&ui, P_WALL_MODE, ( len > 0 && cf_get(text, len, "MODE", 0, m, sizeof(m)) ) ? cf_num(m, 2) + 1 : 3);
}

LOCAL void fill_schemes( void )
{
	char	v[CF_VAL_MAX];
	CONST char *nm[WM_SCHEME_MAX];
	INT	len = sys_rec(OB_SYS_SCHEME), cur;

	/* the system has WM_SCHEME_MAX schemes at most (ts/wm.h) */
	nscheme = 0;
	while ( len > 0 && nscheme < WM_SCHEME_MAX && cf_get(text, len, "NAME", nscheme, scheme_name[nscheme], 32) ) {
		nm[nscheme] = scheme_name[nscheme];
		nscheme++;
	}
	ui_names(&ui, P_SCHEMES, nm, nscheme);
	cur = ( len > 0 && cf_get(text, len, "SCHEME", 0, v, sizeof(v)) ) ? cf_num(v, 0) + 1 : 1;
	ui_set_now(&ui, P_SCHEMES, cur, cur);
}

/* The screen's page: the sizes it offers, the one it has underlined, its width and height, and its shape */
LOCAL char	scr_fit[16];			/* 画面's FIT: "" where the screen does not choose */
LOCAL INT	scr_w, scr_h;

/*
 * The outputs, where 画面 says there is more than one (OUTPUTS, OUTi):
 * how many, the one chosen (0 the main one), and for each its name in
 * the popup, whether it is on, its side and its size
 */
#define SCR_OUTS	4
LOCAL INT	scr_nout = 0, scr_out = 0;
LOCAL char	scr_out_nm[SCR_OUTS][64];
LOCAL CONST char *scr_out_names[SCR_OUTS];
LOCAL BOOL	scr_out_on[SCR_OUTS];
LOCAL INT	scr_out_side[SCR_OUTS], scr_out_w[SCR_OUTS], scr_out_h[SCR_OUTS];
LOCAL INT	scr_mir_w[SCR_OUTS], scr_mir_h[SCR_OUTS];	/* the mode it would mirror the main screen in */
LOCAL BOOL	scr_mir_ok[SCR_OUTS];				/* and whether it can */

/* "WIDTHxHEIGHT" read; 0 for each part not there */
LOCAL void wxh( CONST char *s, INT *p_w, INT *p_h )
{
	INT	w = 0, h = 0;

	while ( *s >= '0' && *s <= '9' ) w = w * 10 + ( *s++ - '0' );
	if ( *s == 'x' ) {
		s++;
		while ( *s >= '0' && *s <= '9' ) h = h * 10 + ( *s++ - '0' );
	}
	*p_w = w;
	*p_h = h;
}

/*
 * The sides an output besides the main one is put at, as the screen's
 * record words them, in the order of the choice P_SCR_SIDE (1 主画面の右,
 * 2 主画面の下, 3 主画面の左, 4 主画面の上, 5 主画面の複製: the same
 * picture as the main screen's, no place of its own)
 */
#define SIDE_MIRROR	5
LOCAL CONST char *CONST side_words[5] = { "right", "below", "left", "above", "mirror" };

/* The choice of P_SCR_SIDE a side's word is: right where it is none of them */
LOCAL INT side_value( CONST char *word )
{
	INT	k;

	for ( k = 0; k < 5; k++ ) {
		if ( strcmp(word, side_words[k]) == 0 ) return k + 1;
	}
	return 1;
}

/* The outputs as 画面's record says them (text, len long): their number, 0 or 1 where there is one */
LOCAL INT outs_read( INT len )
{
	char	v[CF_VAL_MAX], key[8] = "OUT0", w[6][32];
	INT	n, i, k, a, b;

	if ( len <= 0 || !cf_get(text, len, "OUTPUTS", 0, v, sizeof(v)) ) return 0;
	n = cf_num(v, 0);
	if ( n > SCR_OUTS ) n = SCR_OUTS;
	for ( i = 0; i < n; i++ ) {
		key[3] = (char)( '0' + i );
		if ( !cf_get(text, len, key, 0, v, sizeof(v)) ) break;
		for ( k = 0; k < 6; k++ ) {
			if ( !cf_word(v, k, w[k], sizeof(w[k])) ) w[k][0] = 0;
		}
		/* name on|off WIDTHxHEIGHT side offset ident */
		scr_out_on[i] = (BOOL)( strcmp(w[1], "on") == 0 );
		scr_out_side[i] = side_value(w[3]);
		a = b = 0;
		wxh(w[2], &a, &b);
		scr_out_w[i] = a;
		scr_out_h[i] = b;
		snprintf(scr_out_nm[i], sizeof(scr_out_nm[i]), "%d：%s%s", i + 1, w[0], ( i == 0 ) ? "（主画面）" : "");
		scr_out_names[i] = scr_out_nm[i];
		/* OUTMIRRORi WIDTHxHEIGHT ok|no */
		scr_mir_w[i] = scr_mir_h[i] = 0;
		scr_mir_ok[i] = FALSE;
		{
			char	mk[12] = "OUTMIRROR0";

			mk[9] = (char)( '0' + i );
			if ( i > 0 && cf_get(text, len, mk, 0, v, sizeof(v)) && cf_word(v, 0, w[0], sizeof(w[0]))
			  && cf_word(v, 1, w[1], sizeof(w[1])) ) {
				wxh(w[0], &scr_mir_w[i], &scr_mir_h[i]);
				scr_mir_ok[i] = (BOOL)( strcmp(w[1], "ok") == 0 && scr_mir_w[i] > 0 );
			}
		}
	}
	return i;
}

/*
 * 主画面の複製 chosen for the output: the size it mirrors in put in the
 * fields and chosen on the list (the main screen's own size where it
 * offers it, else its preferred one, scaled); where it cannot mirror (its
 * scaler cannot scale the main screen's size into any of its modes) told
 * why, and the side put back as it was
 */
LOCAL void tell( CONST char *line );

LOCAL void mirror_chosen( void )
{
	INT	f[2], k;

	if ( scr_out <= 0 || scr_out >= scr_nout || ui_value(&ui, P_SCR_SIDE) != SIDE_MIRROR ) return;
	if ( !scr_mir_ok[scr_out] ) {
		ui_set_value(&ui, P_SCR_SIDE, ( scr_out_side[scr_out] != SIDE_MIRROR ) ? scr_out_side[scr_out] : 1);
		tell("この画面には、主画面と同じ大きさのモードがなく、主画面を拡大・縮小しても映せないため、複製は選べません。");
		return;
	}
	f[0] = scr_mir_w[scr_out];
	f[1] = scr_mir_h[scr_out];
	ui_set_fields(&ui, P_SCR_SIZE, f, 2);
	for ( k = 0; k < nmode; k++ ) {
		if ( modes[k].w == f[0] && modes[k].h == f[1] ) {
			ui_set_now(&ui, P_SCR_LIST, k, k);
			break;
		}
	}
}

/* The parts of the outputs shown only where there is more than one; the main one's choice not its own */
LOCAL void outs_shown( void )
{
	BOOL	many = (BOOL)( scr_nout > 1 );

	ui_show(&ui, P_SCR_OUT, many);
	ui_show(&ui, P_SCR_USE, many);
	ui_show(&ui, P_SCR_SIDE, many);
	ui_show(&ui, P_SCR_IDENT, many);
	ui_off(&ui, P_SCR_USE, !many || scr_out == 0);
	ui_off(&ui, P_SCR_SIDE, !many || scr_out == 0);
}

/*
 * 表示の倍率: the scales the screen can be drawn at at its size (画面's
 * SCALES, those that leave a view large enough), the one it is drawn at
 * (SCALE) chosen. Only those it can take are offered.
 */
#define SCALE_MAX	DISP_NSCALE	/* the scales the system has (ts/disp.h) */
LOCAL INT	scale_of[SCALE_MAX], nscale, scale_now = 100;
LOCAL char	scale_name[SCALE_MAX][8];

LOCAL void fill_scale( INT len )
{
	char	v[CF_VAL_MAX], w[16];
	CONST char *nm[SCALE_MAX];
	CONST UB *sv, *sw;
	INT	i, cur = 0, slen = 0, wl;

	scale_now = 100;
	if ( len > 0 && cf_get(text, len, "SCALE", 0, v, sizeof(v)) ) scale_now = cf_num(v, 100);
	nscale = 0;
	/* the words read where they stand in the line, however long it is */
	if ( len > 0 && cf_find(text, len, "SCALES", 0, &sv, &slen) ) {
		for ( i = 0; nscale < SCALE_MAX && cf_wfind(sv, slen, i, &sw, &wl); i++ ) {
			snprintf(w, sizeof(w), "%.*s", wl, (CONST char *)sw);
			scale_of[nscale] = cf_num(w, 100);
			snprintf(scale_name[nscale], sizeof(scale_name[nscale]), "%d％", scale_of[nscale]);
			nm[nscale] = scale_name[nscale];
			if ( scale_of[nscale] == scale_now ) cur = nscale + 1;
			nscale++;
		}
	}
	if ( nscale == 0 ) {
		scale_of[0] = 100;
		snprintf(scale_name[0], sizeof(scale_name[0]), "100％");
		nm[0] = scale_name[0];
		nscale = 1;
		cur = 1;
	}
	ui_names(&ui, P_SCR_SCALE, nm, nscale);
	ui_set_value(&ui, P_SCR_SCALE, cur);
	ui_off(&ui, P_SCR_SCALE, nscale < 2);
	{
		char	m[64];

		snprintf(m, sizeof(m), "sysenv: screen scale %d%%, %d scales\n", scale_now, nscale);
		DLOG(APP, (CONST UB *)m);
	}
}

/* The scale chosen, as the word the desktop takes ("150%"), or "" when it stays */
LOCAL void scale_word( char *buf, INT max )
{
	INT	k = ui_value(&ui, P_SCR_SCALE) - 1;

	buf[0] = 0;
	if ( k >= 0 && k < nscale && scale_of[k] != scale_now ) {
		snprintf(buf, (size_t)max, "%d%%", scale_of[k]);
	}
}

/* One more size on the list: FALSE when there is no room for it */
LOCAL BOOL mode_add( INT w, INT h )
{
	if ( nmode == mode_cap ) {
		INT		cap = ( mode_cap == 0 ) ? 16 : mode_cap * 2;
		SCRMODE		*m = (SCRMODE *)realloc(modes, sizeof(SCRMODE) * (size_t)cap);
		CONST char	**n;

		if ( m == NULL ) return FALSE;
		modes = m;
		n = (CONST char **)realloc((void *)mode_nm, sizeof(char *) * (size_t)cap);
		if ( n == NULL ) return FALSE;
		mode_nm = n;
		mode_cap = cap;
	}
	modes[nmode].w = w;
	modes[nmode].h = h;
	snprintf(modes[nmode].name, sizeof(modes[nmode].name), "%d×%d：１６７７万色", w, h);
	nmode++;
	return TRUE;
}

LOCAL void fill_screen( void )
{
	char	v[CF_VAL_MAX], cur[32] = "", mkey[16] = "MODES";
	CONST UB *mv;
	INT	len = disp_rec(), i, f[2], mlen = 0;

	if ( len > 0 ) (void)cf_get(text, len, "SIZE", 0, cur, sizeof(cur));
	scr_nout = outs_read(len);
	if ( scr_out >= scr_nout ) scr_out = 0;
	if ( scr_out > 0 ) {
		snprintf(cur, sizeof(cur), "%dx%d", scr_out_w[scr_out], scr_out_h[scr_out]);
		snprintf(mkey, sizeof(mkey), "OUTMODES%d", scr_out);
	}
	nmode = 0;
	mode_cur = 0;
	/* the list read where it is in the record, however long it is: WIDTHxHEIGHT words parted by blanks */
	if ( len > 0 && cf_find(text, len, mkey, 0, &mv, &mlen) ) {
		i = 0;
		while ( i < mlen ) {
			INT	at, a = 0, b = 0, k;
			BOOL	x = FALSE, ok = TRUE;

			while ( i < mlen && ( mv[i] == ' ' || mv[i] == '	' ) ) i++;
			at = i;
			while ( i < mlen && mv[i] != ' ' && mv[i] != '	' ) i++;
			if ( i == at ) break;
			for ( k = at; k < i && ok; k++ ) {
				if ( mv[k] == 'x' && !x ) {
					x = TRUE;
				} else if ( mv[k] >= '0' && mv[k] <= '9' && ( x ? b : a ) < 100000 ) {
					if ( x ) b = b * 10 + ( mv[k] - '0' ); else a = a * 10 + ( mv[k] - '0' );
				} else {
					ok = FALSE;
				}
			}
			if ( !ok || !x || a == 0 || b == 0 || !mode_add(a, b) ) continue;
			if ( (INT)strlen(cur) == i - at && memcmp(cur, mv + at, (size_t)( i - at )) == 0 ) {
				mode_cur = nmode;
			}
		}
	}
	for ( i = 0; i < nmode; i++ ) mode_nm[i] = modes[i].name;
	ui_names(&ui, P_SCR_LIST, mode_nm, nmode);
	ui_set_now(&ui, P_SCR_LIST, mode_cur, mode_cur);

	scr_w = scr_h = 0;
	if ( len > 0 && cf_get(text, len, "WIDTH", 0, v, sizeof(v)) ) scr_w = cf_num(v, 0);
	if ( len > 0 && cf_get(text, len, "HEIGHT", 0, v, sizeof(v)) ) scr_h = cf_num(v, 0);
	/* the main screen's own size, where the back buffer is larger round more than one */
	if ( len > 0 && cf_get(text, len, "SIZE", 0, v, sizeof(v)) ) wxh(v, &scr_w, &scr_h);
	f[0] = ( scr_out > 0 ) ? scr_out_w[scr_out] : scr_w;
	f[1] = ( scr_out > 0 ) ? scr_out_h[scr_out] : scr_h;
	ui_set_fields(&ui, P_SCR_SIZE, f, 2);
	if ( scr_nout > 1 ) {
		ui_names(&ui, P_SCR_OUT, scr_out_names, scr_nout);
		ui_set_value(&ui, P_SCR_OUT, scr_out + 1);
		ui_set_value(&ui, P_SCR_USE, ( scr_out == 0 || scr_out_on[scr_out] ) ? 1 : 2);
		ui_set_value(&ui, P_SCR_SIDE, ( scr_out > 0 ) ? scr_out_side[scr_out] : 1);
	}
	outs_shown();
	scr_fit[0] = 0;
	if ( len > 0 ) (void)cf_get(text, len, "FIT", 0, scr_fit, sizeof(scr_fit));
	ui_set_value(&ui, P_SCR_FIT, ( strcmp(scr_fit, "stretch") == 0 ) ? 2 : 1);
	ui_off(&ui, P_SCR_FIT, scr_fit[0] == 0);
	fill_scale(len);
	{
		char	m[128];

		snprintf(m, sizeof(m), "sysenv: screen page %dx%d fit \"%s\", %d sizes, %d chosen, output %d of %d\n",
			 scr_w, scr_h, scr_fit, nmode, mode_cur, scr_out + 1, ( scr_nout > 0 ) ? scr_nout : 1);
		DLOG(APP, (CONST UB *)m);
	}
}

/* A size chosen from the list: its width and height into the fields */
LOCAL void screen_chosen( void )
{
	INT	k = ui_value(&ui, P_SCR_LIST) - 1, f[2];

	if ( k < 0 || k >= nmode ) return;
	f[0] = modes[k].w;
	f[1] = modes[k].h;
	ui_set_fields(&ui, P_SCR_SIZE, f, 2);
	{
		char	m[64];

		snprintf(m, sizeof(m), "sysenv: screen size chosen %dx%d\n", f[0], f[1]);
		DLOG(APP, (CONST UB *)m);
	}
}

/*
 * 〈ネットワークアダプタ〉: the card the stack uses, as the system object's
 * record of the network says, and the adapters of the machine as their
 * device object says (netadp, OB_S_NET: one line each, with its link,
 * and the Wi-Fi's network and signal). The list's first row is 自動 (a
 * wired card whose link is up, else the Wi-Fi that is connected); the
 * row chosen in it (its lamp) is kept with [設定] as the machine's
 * setting NET_ADAPTER, the row set now is underlined, and ＊ marks the
 * adapter in use. The page is read again when the adapters' object
 * tells that they changed (a link up or down, another card used or
 * chosen, the Wi-Fi joined or left), and every second while it is
 * shown for the counts of the frames and the Wi-Fi's signal, measured
 * values that change all the time and are not told.
 */
LOCAL void tell( CONST char *line );
#define NET_MS		1000		/* the measured values read again, while the page is shown */
#define NET_NTF_ADP	11		/* the id of the notices of the adapters' object */
#define NET_NTF_DEVS	12		/* and of the list of the devices, until that object is there */

LOCAL UB	*adp_text = NULL;	/* the adapters' record, whole */
LOCAL char	*adp_said = NULL;	/* as it was last shown */
/*
 * The list's rows, 自動 then every adapter the record has, each row and
 * its NET_ADAPTER ("" a row not to be set) as long as they are: made
 * anew from the record each time it changes (adp_rows)
 */
LOCAL char	**adp_line = NULL;
LOCAL char	**adp_id = NULL;
LOCAL INT	nadp_use = 0;		/* the rows */
LOCAL UD	net_at;			/* when the page is read again */
LOCAL TS_UUID	adp_u;			/* the adapters' object, once found */
LOCAL ID	adp_kn = 0;		/* opened for its notices */
LOCAL ID	adp_kdevs = 0;		/* the list of the devices, opened while it is not there */
LOCAL INT	net_now = -1;		/* the row last shown as set now, -1 none yet */
LOCAL INT	net_nadp = -1;		/* the adapters last told of on the console, -1 none yet */

/* The adapters' object found among the devices, into adp_u */
LOCAL BOOL adp_find( void )
{
	TS_UUID		*ids = NULL;
	INT		cnt, i;
	BOOL		found = FALSE;

	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_NET, &ids);
	for ( i = 0; i < cnt && !found; i++ ) {
		UB	*nm = ui_obj_name(&ids[i]);

		if ( nm != NULL && strcmp((CONST char *)nm, "netadp") == 0 ) {
			adp_u = ids[i];
			found = TRUE;
		}
		free(nm);
	}
	free(ids);
	return found;
}

/*
 * The adapters' object watched: a change of its record told to the
 * window's channel, asked before the record is read so that nothing
 * that changes after the read goes untold. While it is not there, the
 * list of the devices is watched for it.
 */
LOCAL void adp_watch( void )
{
	CONST TS_UUID	devlist = OB_UUID_DEVLIST_INIT;
	T_OBNTF		req;

	if ( adp_kn > 0 ) return;
	memset(&req, 0, sizeof(req));
	if ( adp_find() ) {
		adp_kn = ob_opn_obj(&adp_u, OB_OP_ATRRD);
		req.events = OB_E_CHANGE | OB_E_DELETE;
		req.id = NET_NTF_ADP;
		if ( adp_kn > 0 && ob_ntf_evt(adp_kn, OB_REC_ANY, &req, ui.port) <= 0 ) {
			ob_cls_obj(adp_kn);
			adp_kn = 0;
		}
		if ( adp_kn > 0 && adp_kdevs > 0 ) {
			ob_cls_obj(adp_kdevs);
			adp_kdevs = 0;
		}
	} else if ( adp_kdevs <= 0 ) {
		adp_kdevs = ob_opn_obj(&devlist, OB_OP_ATRRD);
		req.events = OB_E_ATTACH;
		req.id = NET_NTF_DEVS;
		if ( adp_kdevs > 0 && ob_ntf_evt(adp_kdevs, OB_REC_ANY, &req, ui.port) <= 0 ) {
			ob_cls_obj(adp_kdevs);
			adp_kdevs = 0;
		}
		if ( adp_find() ) adp_watch();	/* it came before the list was watched */
	}
}

/* The adapters' object's record 1 into adp_text: its length, or 0 when there is none */
LOCAL INT adp_rec( void )
{
	UB	*b;
	INT	len;

	adp_watch();
	if ( adp_kn <= 0 ) return 0;
	len = ui_rec_all(&adp_u, OB_NET_STATE, 0, &b);
	if ( len <= 0 ) {
		free(b);
		return 0;
	}
	free(adp_text);
	adp_text = b;
	return len;
}

/* An SSID given in hexadecimal, as text (its bytes, the control characters left out) */
LOCAL void ssid_of( CONST char *hex, char *out, INT max )
{
	INT	n = 0, h, l;

	while ( hex[0] != 0 && hex[1] != 0 && n < max - 1 ) {
		h = ( hex[0] <= '9' ) ? hex[0] - '0' : ( hex[0] | 0x20 ) - 'a' + 10;
		l = ( hex[1] <= '9' ) ? hex[1] - '0' : ( hex[1] | 0x20 ) - 'a' + 10;
		if ( h < 0 || h > 15 || l < 0 || l > 15 ) break;
		if ( h * 16 + l >= 0x20 ) out[n++] = (char)( h * 16 + l );
		hex += 2;
	}
	out[n] = 0;
}

/* The rows let go */
LOCAL void adp_rows_free( void )
{
	INT	i;

	for ( i = 0; i < nadp_use; i++ ) {
		if ( adp_line != NULL ) free(adp_line[i]);
		if ( adp_id != NULL ) free(adp_id[i]);
	}
	free(adp_line);
	free(adp_id);
	adp_line = adp_id = NULL;
	nadp_use = 0;
}

/* The words one after another in a string of its own, as long as they make it; NULL without the memory */
LOCAL char *adp_cat( CONST char *a, CONST char *b, CONST char *c, CONST char *d, CONST char *e )
{
	CONST char	*w[5];
	size_t		n = 1, k = 0, l;
	INT		i;
	char		*s;

	w[0] = a; w[1] = b; w[2] = c; w[3] = d; w[4] = e;
	for ( i = 0; i < 5; i++ ) n += ( w[i] != NULL ) ? strlen(w[i]) : 0;
	s = (char *)malloc(n);
	if ( s == NULL ) return NULL;
	for ( i = 0; i < 5; i++ ) {
		if ( w[i] == NULL ) continue;
		l = strlen(w[i]);
		memcpy(s + k, w[i], l);
		k += l;
	}
	s[k] = 0;
	return s;
}

/*
 * The list's rows from the adapters' record of alen bytes (alen 0: no
 * record): 自動, then a row for every ADAPTER line, each line read whole.
 * *p_cur the row (from 1) of the adapter set now (SELECT). How many rows;
 * -1 without the memory for them, the rows let go.
 */
LOCAL INT adp_rows( CONST UB *text, INT alen, INT *p_cur )
{
	char		w[5][48], using[48], sel[48], wifi[CF_VAL_MAX], ss[40], sp[64], sg_l[96];
	CONST UB	*val;
	INT		vl, n, i, k, at, cnt = 0;

	adp_rows_free();
	*p_cur = 1;
	using[0] = sel[0] = wifi[0] = 0;
	if ( alen > 0 ) {
		(void)cf_get(text, alen, "USING", 0, using, sizeof(using));
		(void)cf_get(text, alen, "SELECT", 0, sel, sizeof(sel));
		(void)cf_get(text, alen, "WIFI", 0, wifi, sizeof(wifi));
		while ( cf_find(text, alen, "ADAPTER", cnt, &val, &vl) ) cnt++;
	}
	/* 自動, the adapters, or the row that says there are none */
	adp_line = (char **)calloc((size_t)( cnt + 2 ), sizeof(char *));
	adp_id = (char **)calloc((size_t)( cnt + 2 ), sizeof(char *));
	if ( adp_line == NULL || adp_id == NULL ) {
		adp_rows_free();
		return -1;
	}
	nadp_use = n = 1;
	adp_line[0] = adp_cat("　自動\t有線を優先", NULL, NULL, NULL, NULL);
	adp_id[0] = adp_cat("auto", NULL, NULL, NULL, NULL);
	if ( adp_line[0] == NULL || adp_id[0] == NULL ) {
		adp_rows_free();
		return -1;
	}
	for ( i = 0; i < cnt; i++ ) {
		BOOL		isw, up, wstart = FALSE, wfail = FALSE;
		CONST char	*link;
		char		*v, wst[16], *mid, *tail;

		(void)cf_find(text, alen, "ADAPTER", i, &val, &vl);
		v = (char *)malloc((size_t)vl + 1);
		if ( v == NULL ) {
			adp_rows_free();
			return -1;
		}
		memcpy(v, val, (size_t)vl);
		v[vl] = 0;
		/* the card's name, kind, link, speed and address: words bounded by what they are */
		for ( k = 0; k < 5; k++ ) {
			if ( !cf_word(v, k, w[k], sizeof(w[k])) ) w[k][0] = 0;
		}
		/* what is after the address is the adapter's name, whole */
		for ( k = 0, at = 0; k < 5 && v[at] != 0; k++ ) {
			while ( v[at] != 0 && v[at] != ' ' ) at++;
			while ( v[at] == ' ' ) at++;
		}
		isw = ( strcmp(w[1], "wifi") == 0 );
		up = ( strcmp(w[2], "up") == 0 );
		/* the Wi-Fi's card still starting, or not started: its address is not the card's yet */
		if ( isw && wifi[0] != 0 && cf_word(wifi, 0, wst, sizeof(wst)) ) {
			wstart = ( strcmp(wst, "starting") == 0 || strcmp(wst, "off") == 0 );
			wfail = ( strcmp(wst, "nofirmware") == 0 );
		}
		link = up ? "接続" : wstart ? "準備中" : wfail ? "起動の失敗" : "未接続";
		sp[0] = sg_l[0] = 0;
		if ( up && atoi(w[3]) > 0 ) snprintf(sp, sizeof(sp), " %sMb/s", w[3]);
		if ( isw && wifi[0] != 0 ) {
			char	st[16], sg[8], hx[72];

			if ( cf_word(wifi, 0, st, sizeof(st)) && strcmp(st, "connected") == 0
			  && cf_word(wifi, 1, sg, sizeof(sg)) && cf_word(wifi, 2, hx, sizeof(hx)) ) {
				ssid_of(hx, ss, sizeof(ss));
				snprintf(sg_l, sizeof(sg_l), "「%s」%sdBm", ss, sg);
			}
		}
		/* columns (the data box's cols): in use and kind, name, link, address */
		mid = adp_cat(( strcmp(w[0], using) == 0 ) ? "＊" : "　", isw ? "Ｗｉ－Ｆｉ\t" : "有線\t", v + at, "\t", link);
		tail = adp_cat(sp, sg_l, "\t", ( wstart || wfail ) ? "－" : w[4], NULL);
		adp_line[n] = ( mid != NULL && tail != NULL ) ? adp_cat(mid, tail, NULL, NULL, NULL) : NULL;
		adp_id[n] = adp_cat(w[0], NULL, NULL, NULL, NULL);
		free(mid);
		free(tail);
		free(v);
		nadp_use = n + 1;
		if ( adp_line[n] == NULL || adp_id[n] == NULL ) {
			adp_rows_free();
			return -1;
		}
		if ( strcmp(w[0], sel) == 0 ) *p_cur = n + 1;
		n++;
	}
	if ( n == 1 ) {
		nadp_use = n = 2;
		adp_line[1] = adp_cat("（アダプタの情報がありません）", NULL, NULL, NULL, NULL);
		adp_id[1] = adp_cat("", NULL, NULL, NULL, NULL);
		if ( adp_line[1] == NULL || adp_id[1] == NULL ) {
			adp_rows_free();
			return -1;
		}
	}
	return n;
}

LOCAL void fill_net( void )
{
	char	v[CF_VAL_MAX], s[CF_VAL_MAX * 2], *keep = NULL;
	INT	len = sys_rec(OB_SYS_NET), alen, n, k, cur = 1, was, pick;

	val_of(len, "ADAPTER", v, sizeof(v));
	ui_set_text(&ui, P_NET_1, v);
	val_of(len, "MAC", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 1 ), v);
	val_of(len, "LINK", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 2 ), strcmp(v, "up") == 0 ? "接続" : strcmp(v, "down") == 0 ? "未接続" : v);
	val_of(len, "IFUP", v, sizeof(v));
	if ( strcmp(v, "down") == 0 ) ui_set_text(&ui, ( P_NET_1 + 2 ), "インタフェースは停止中");	/* taken down by ip, ifconfig */
	val_of(len, "ADDRESS", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 3 ), v);
	val_of(len, "DHCP", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 4 ), strcmp(v, "on") == 0 ? "使用する" : "使用しない");
	val_of(len, "SENT", v, sizeof(v));
	snprintf(s, sizeof(s), "送信 %s／受信 ", v);
	val_of(len, "RECEIVED", v, sizeof(v));
	strncat(s, v, sizeof(s) - strlen(s) - 1);
	strncat(s, " フレーム", sizeof(s) - strlen(s) - 1);
	ui_set_text(&ui, ( P_NET_1 + 5 ), s);

	alen = adp_rec();
	if ( alen > 0 && adp_said != NULL && (INT)strlen(adp_said) == alen && memcmp(adp_said, adp_text, alen) == 0 ) {
		return;			/* the adapters are as they were shown */
	}
	free(adp_said);
	adp_said = (char *)malloc((size_t)alen + 1);
	if ( adp_said != NULL ) {
		if ( alen > 0 ) memcpy(adp_said, adp_text, (size_t)alen);
		adp_said[alen] = 0;
	}
	/* the adapter of the row chosen now, to be chosen again where its row is after this */
	was = ui_value(&ui, P_NET_LIST);
	if ( was > 0 && was <= nadp_use && adp_id != NULL ) keep = adp_cat(adp_id[was - 1], NULL, NULL, NULL, NULL);
	n = adp_rows(adp_text, alen, &cur);
	if ( n < 0 ) {
		CONST char	*none = "（メモリが足りないため、アダプタを表示できません）";

		free(keep);
		free(adp_said);
		adp_said = NULL;		/* made again the next time the page is read */
		DLOG(APP, (CONST UB *)"sysenv: adapters: no memory\n");
		ui_names(&ui, P_NET_LIST, &none, 1);
		return;
	}
	k = ( adp_id[1][0] != 0 ) ? n - 1 : 0;	/* the adapters listed */
	if ( k != net_nadp ) {
		char	m[48];

		snprintf(m, sizeof(m), "sysenv: adapters %d\n", k);
		DLOG(APP, (CONST UB *)m);
		net_nadp = k;
	}
	/* the names written again do nothing to the row chosen (the part keeps its number) */
	ui_names(&ui, P_NET_LIST, (CONST char *const *)adp_line, n);
	/*
	 * the row chosen and the one set now written only when they are other
	 * than the part holds: the adapters' record changes every second while
	 * a Wi-Fi network is joined (its signal), and writing them then would
	 * take back a row the person has just chosen. A row chosen stays with
	 * its adapter when the rows move; none chosen, or its adapter gone,
	 * the row set now is chosen.
	 */
	pick = 0;
	for ( k = 0; keep != NULL && keep[0] != 0 && k < n; k++ ) {
		if ( strcmp(adp_id[k], keep) == 0 ) {
			pick = k + 1;
			break;
		}
	}
	free(keep);
	if ( pick == 0 ) pick = cur;
	if ( pick != was || cur != net_now ) {
		ui_set_now(&ui, P_NET_LIST, pick, cur);
		net_now = cur;
	}
}

/* The adapter of the row chosen, kept as the machine's setting NET_ADAPTER; the system takes it at once */
LOCAL void net_set( void )
{
	INT	k = ui_value(&ui, P_NET_LIST) - 1;
	char	m[64];
	ER	er;

	if ( k < 0 || k >= nadp_use || adp_id == NULL || adp_id[k][0] == 0 ) return;
	er = dev_put("NET_ADAPTER", adp_id[k]);
	snprintf(m, sizeof(m), "sysenv: adapter %s: %d\n", adp_id[k], (INT)er);
	DLOG(APP, (CONST UB *)m);
	if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
		return;
	}
	/* the system takes it as it reads the settings again: the adapters' object tells it then */
	if ( adp_said != NULL ) adp_said[0] = 0;
	fill_net();
}

/* A notice of the adapters' object or of the list of the devices: TRUE when it was one */
LOCAL BOOL adp_told( CONST T_OBNTM *m )
{
	if ( m->id == NET_NTF_DEVS ) {
		adp_watch();
	} else if ( m->id == NET_NTF_ADP ) {
		if ( m->event == OB_E_DELETE ) {
			ob_cls_obj(adp_kn);
			adp_kn = 0;
			adp_watch();
		}
	} else {
		return FALSE;
	}
	if ( ui_sheet(&ui) == S_D_NET ) fill_net();
	return TRUE;
}

LOCAL void fill_usb( void )
{
	CONST char *none = "（接続された機器はありません）";
	INT	len = sys_rec(OB_SYS_USB);

	/* every device's line whole, however many there are */
	lines_free(usb_line, nusb);
	nusb = ( len > 0 ) ? lines_of(text, len, "DEVICE", &usb_line) : 0;
	if ( nusb == 0 ) {
		ui_names(&ui, P_USB_LIST, &none, 1);
	} else {
		ui_names(&ui, P_USB_LIST, (CONST char *const *)usb_line, nusb);
	}
	ui_set_value(&ui, P_USB_LIST, 0);
}

/*
 * Bluetooth: the devices paired and those a search found, from its device
 * object; with no adapter, a line that says so and buttons that do nothing
 */
LOCAL UB	*bt_rec = NULL;		/* the record OB_BT_LIST, read whole: its lines one after the other */
LOCAL INT	bt_len = 0;
LOCAL INT	nbt = 0;
#define BT_MS		1000		/* the list read again, while a search goes */
#define BT_START_MS	3000		/* how long a search asked for may take to show it has begun */
LOCAL BOOL	bt_seek;		/* a search is going, or was just asked for, or a connection is being set up */
LOCAL UD	bt_at, bt_asked;

/*
 * The line of the list at byte at of the record, NULL past its end or
 * where a line is not well formed: its size as its name makes it, and
 * all of it in the record.
 */
LOCAL CONST T_BTLINE *bt_line_at( INT at )
{
	CONST T_BTLINE	*l;

	if ( bt_rec == NULL || at < 0 || at + BT_LINE_HEAD > bt_len ) return NULL;
	l = (CONST T_BTLINE *)( bt_rec + at );
	if ( l->size != BT_LINE_SIZE(l->namelen) || at + l->size > bt_len ) return NULL;
	return l;
}

/* The v-th line of the list, NULL none */
LOCAL CONST T_BTLINE *bt_line( INT v )
{
	CONST T_BTLINE	*l;
	INT		at = 0, i;

	for ( i = 0; ( l = bt_line_at(at) ) != NULL; i++ ) {
		if ( i == v ) return l;
		at += l->size;
	}
	return NULL;
}

LOCAL void fill_bt( void )
{
	static char	*text = NULL;
	static CONST char **p = NULL;
	CONST char	*none = "（機器はありません。〈探す〉で探します）", *noadp = "（Bluetoothのアダプタがありません）";
	CONST T_BTLINE	*l;
	TS_UUID		u;
	SZ		asz = 0;
	ID		k;
	INT		i, at, tl, len;

	nbt = 0;
	bt_seek = FALSE;
	(void)ui_uuid(BT_DEV_UUID, &u);
	k = ob_opn_obj(&u, OB_OP_READ);
	if ( k <= 0 ) {
		ui_names(&ui, P_BT_LIST, &noadp, 1);
		ui_set_value(&ui, P_BT_LIST, 0);
		return;
	}
	{
		T_BTSTATE	st;
		CONST char	*why = NULL;
		static char	line[128];

		memset(&st, 0, sizeof(st));
		st.state = BT_ST_READY;
		(void)ob_rea_rec(k, OB_BT_STATE, 0, &st, sizeof(st), &asz);
		bt_seek = ( st.scanning != 0 || ui_now() < bt_asked + BT_START_MS );
		if ( st.state == BT_ST_STARTING ) why = "（Bluetoothのアダプタを準備しています）";
		if ( st.state == BT_ST_NOFIRMWARE || st.state == BT_ST_FWFAILED ) {
			snprintf(line, sizeof(line), "（アダプタはありますが、ファームウェア%s%sので使えません）",
				 (CONST char *)st.file, ( st.state == BT_ST_NOFIRMWARE ) ? "がシステムにない" : "を読み込めなかった");
			why = line;
		}
		if ( st.state == BT_ST_NOANSWER ) why = "（アダプタはありますが、応答がないので使えません。ファームウェアが読み込まれていないのかもしれません）";
		if ( why != NULL ) {
			ob_cls_obj(k);
			ui_names(&ui, P_BT_LIST, &why, 1);
			ui_set_value(&ui, P_BT_LIST, 0);
			return;
		}
	}
	ob_cls_obj(k);
	/* the lines, all of them, each as long as its name */
	if ( bt_rec != NULL ) free(bt_rec);
	bt_rec = NULL;
	bt_len = 0;
	len = ui_rec_all(&u, OB_BT_LIST, 0, &bt_rec);
	if ( len > 0 && bt_rec != NULL ) bt_len = len;
	for ( at = 0, tl = 0; ( l = bt_line_at(at) ) != NULL; at += l->size ) {
		nbt++;
		tl += 256 + l->namelen;		/* the words of the state, the way, the address and the note, and the name */
	}
	if ( text != NULL ) free(text);
	if ( p != NULL ) free(p);
	text = NULL;
	p = NULL;
	if ( nbt > 0 ) {
		text = (char *)malloc((size_t)tl + 1);
		p = (CONST char **)malloc(sizeof(*p) * (size_t)nbt);
		if ( text == NULL || p == NULL ) nbt = 0;
	}
	for ( i = 0, at = 0, tl = 0; i < nbt && ( l = bt_line_at(at) ) != NULL; i++, at += l->size ) {
		/* 接続中 only for a device in use: a link still being set up, or one let go, is not one */
		CONST char	*st = ( l->use == BT_USE_SOUND ) ? "接続中（音声）" : ( l->use == BT_USE_INPUT ) ? "接続中（入力）"
				    : ( l->use == BT_USE_SETUP ) ? "接続処理中" : l->paired ? "登録済" : "未登録";
		CONST char	*by = ( l->bearer == ( BT_BEARER_LE | BT_BEARER_BREDR ) ) ? "LE・BR/EDR"
				    : ( l->bearer == BT_BEARER_LE ) ? "LE" : ( l->bearer == BT_BEARER_BREDR ) ? "BR/EDR" : "";
		CONST char	*note = ( l->note == BT_NOTE_LEA ) ? "（LE Audioはこのアダプタでは使えません。BR/EDRの側を選んでください）"
				      : ( l->note == BT_NOTE_BREDR ) ? "（LE Audioはこのアダプタでは使えないので、BR/EDRでつなぎます）"
				      : ( l->note == BT_NOTE_NOUSE ) ? "（この機械で使える機能がありません）" : "";
		CONST char	*name = ( l->namelen > 0 ) ? (CONST char *)l + BT_LINE_HEAD : "（名前なし）";
		INT		room = 256 + l->namelen, n;

		n = snprintf(text + tl, (size_t)room + 1, "%s  %s%s%02X:%02X:%02X:%02X:%02X:%02X  %s%s", st, by, by[0] != 0 ? "  " : "",
			     l->addr[5], l->addr[4], l->addr[3], l->addr[2], l->addr[1], l->addr[0], name, note);
		p[i] = text + tl;
		tl += ( n < 0 ) ? 0 : ( n > room ) ? room : n;
		text[tl++] = 0;
		if ( l->use == BT_USE_SETUP ) bt_seek = TRUE;	/* read again until it is set up or let go */
	}
	nbt = i;
	if ( nbt == 0 ) {
		ui_names(&ui, P_BT_LIST, &none, 1);
	} else {
		ui_names(&ui, P_BT_LIST, p, nbt);
	}
}

/* A command for the one chosen in the list, or for no one */
LOCAL void bt_cmd( UINT op )
{
	T_BTCMD	m;
	TS_UUID	u;
	SZ	asz = 0;
	ID	k;
	INT	v = ui_value(&ui, P_BT_LIST) - 1;

	memset(&m, 0, sizeof(m));
	m.op = op;
	if ( op != BT_C_SCAN ) {
		CONST T_BTLINE	*l = ( v >= 0 && v < nbt ) ? bt_line(v) : NULL;

		if ( l == NULL ) return;
		memcpy(m.addr, l->addr, 6);
	}
	(void)ui_uuid(BT_DEV_UUID, &u);
	k = ob_opn_obj(&u, OB_OP_WRITE);
	if ( k <= 0 ) return;
	(void)ob_wri_rec(k, OB_BT_CMD, 0, &m, sizeof(m), &asz);
	ob_cls_obj(k);
}

/* The disks: the device objects that are disks, their size and where they are mounted */
LOCAL void fill_disks( void )
{
	CONST char **nm;
	TS_UUID	*ids = NULL;
	INT	cnt, i, n = 0;

	/* every disk and partition there is, however many */
	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_DISK, &ids);
	if ( cnt < 0 ) cnt = 0;
	free(disk_line);
	disk_line = malloc(sizeof(*disk_line) * (size_t)( ( cnt > 0 ) ? cnt : 1 ));
	nm = (CONST char **)malloc(sizeof(char *) * (size_t)( ( cnt > 0 ) ? cnt : 1 ));
	if ( disk_line == NULL || nm == NULL ) cnt = 0;
	for ( i = 0; i < cnt; i++ ) {
		T_OBREF	r;
		T_OBREC	rec[2];
		INT	nr = 0;
		ID	key;
		UD	size = 0;
		SZ	asz = 0;
		static UB meta[2048];
		char	where[64] = "";

		if ( ob_ref_obj(&ids[i], &r) < E_OK ) continue;
		key = ob_opn_obj(&ids[i], OB_OP_ATRRD);
		if ( key > 0 ) {
			if ( ob_lst_rec(key, rec, 2, &nr) >= E_OK && nr > 1 ) size = rec[1].size;
			if ( ob_get_atr(key, meta, sizeof(meta) - 1, &asz) >= E_OK ) {
				CONST char *m;

				meta[asz] = 0;
				m = strstr((CONST char *)meta, "\"path\":\"");
				if ( m != NULL ) {
					INT	k;

					m += 8;
					for ( k = 0; m[k] != 0 && m[k] != '"' && k < 63; k++ ) where[k] = m[k];
					where[k] = 0;
				}
			}
			ob_cls_obj(key);
		}
		{
			UB	*dn = ui_obj_name(&ids[i]);	/* a T-Kernel device's name */

			snprintf(disk_line[n], sizeof(disk_line[n]), "%s\t%d MB\t%s", ( dn != NULL ) ? (CONST char *)dn : "",
				 (INT)( size >> 20 ), where);
			free(dn);
		}
		nm[n] = disk_line[n];
		n++;
	}
	if ( nm != NULL ) ui_names(&ui, P_DISK_LIST, nm, n);
	ui_set_value(&ui, P_DISK_LIST, 0);
	free((void *)nm);
	free(ids);
}

LOCAL void fill_video( void )
{
	char	v[CF_VAL_MAX];
	INT	len = disp_rec();

	val_of(len, "SIZE", v, sizeof(v));
	ui_set_text(&ui, P_VID_1, v);
	val_of(len, "BPP", v, sizeof(v));
	strncat(v, " ビット／画素（１６７７万色）", sizeof(v) - strlen(v) - 1);
	ui_set_text(&ui, ( P_VID_1 + 1 ), v);
	val_of(len, "DRIVER", v, sizeof(v));
	ui_set_text(&ui, ( P_VID_1 + 2 ), v);
}

LOCAL void fill_kbd( void )
{
	char	v[CF_VAL_MAX];

	ui_set_now(&ui, P_KBD_TYPE, ( dev_get("KBTYPE", v, sizeof(v)) && cf_num(v, 0x41) == 0x40 ) ? 2 : 1,
		   ( wm_look(LK_KBD_US) != 0 ) ? 2 : 1);
	ui_set_value(&ui, P_KBD_MODE, ( dev_get("KBMODE", v, sizeof(v)) && ( cf_num(v, 1) & 3 ) == 0 ) ? 1 : 2);
}

/*
 * 〈サウンド〉: the outputs the system object's record of sound has
 * (OUT, OUT_KIND, OUT_FLAGS, OUT_NAME, a set for each), "auto" first.
 * Choosing one takes it at once (the record written SELECT and the id)
 * and keeps it for the next start (the machine's settings' SOUND_OUT).
 * An output chosen that is not there now is shown after the others, so
 * what is chosen can always be seen. The page is read again every
 * second while it shows, so a USB device plugged in or out shows up.
 * 〈試聴〉 has the system play half a second of a tone, as it plays its
 * buzzer, on whatever it plays on; the volume is the whole's volume of
 * the mixer (both sides together; 音量ミキサー sets them apart), the
 * same on every output.
 */
LOCAL void tell( CONST char *line );
LOCAL BOOL is_code( CONST T_MNSEL *sel, CONST char *code );
LOCAL ER desk_req( UINT req, CONST TS_UUID *target, INT recno, UINT flags, CONST char *text, T_DTANS *an );

LOCAL char	**snd_id = NULL;	/* the outputs the system has, and one chosen not there, ids whole */
LOCAL char	**snd_line = NULL;	/* and each as a person reads it */
LOCAL INT	nsnd;
LOCAL char	*snd_said = NULL;	/* the record as last shown, whole */
LOCAL ID	snd_key = 0;		/* the sound device's object, while a tone may play */

/* The sound device's object, opened once */
LOCAL ID snd_dev( void )
{
	TS_UUID	u;
	INT	cnt = 0;

	if ( snd_key > 0 ) return snd_key;
	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, &u, 1, &cnt) < E_OK || cnt < 1 ) return E_NOEXS;
	snd_key = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE);
	return snd_key;
}

/* An output as a person reads it, allocated as long as its name and id are; NULL when there is no memory */
LOCAL char *snd_name( CONST char *id, CONST char *kind, CONST char *name, INT flags )
{
	CONST char *at = strchr(id, '@');
	INT	max = (INT)( strlen(id) + strlen(name) ) + 160;
	char	*out = (char *)malloc((size_t)max);

	if ( out == NULL ) return NULL;

	if ( strcmp(id, "auto") == 0 ) {
		snprintf(out, max, "自動（ＵＳＢ、Ｂｌｕｅｔｏｏｔｈ、Ｉ２Ｓ、ＨＤＭＩの順）");
	} else if ( strcmp(kind, "i2s") == 0 ) {
		snprintf(out, max, "Ｉ２ＳのＤＡＣ（ＧＰＩＯ１８〜２１）");
	} else if ( strcmp(kind, "hdmi") == 0 ) {
		snprintf(out, max, "%s：%s", ( strcmp(id, "hdmi1") == 0 ) ? "ＨＤＭＩ１" : "ＨＤＭＩ０",
			 ( name[0] != 0 ) ? name : "画面");
	} else if ( strcmp(kind, "hda") == 0 ) {
		snprintf(out, max, "内蔵のサウンド：%s", ( name[0] != 0 ) ? name : "ＨＤオーディオ");
	} else if ( strcmp(kind, "bt") == 0 ) {
		snprintf(out, max, "Ｂｌｕｅｔｏｏｔｈ：%s", ( name[0] != 0 ) ? name : "イヤホン");
	} else {
		snprintf(out, max, "ＵＳＢ：%s（%s）", ( name[0] != 0 ) ? name : "オーディオ機器",
			 ( at != NULL ) ? at + 1 : "");
	}
	if ( ( flags & SND_OF_NOSOUND ) != 0 ) {
		strncat(out, "　音を出せません", max - strlen(out) - 1);
	}
	return out;
}

/* The nth value of key in the record, allocated whole; NULL when there is none or no memory */
LOCAL char *snd_val( INT len, CONST char *key, INT nth )
{
	CONST UB	*p;
	INT		n;
	char		*v;

	if ( len <= 0 || !cf_find(text, len, key, nth, &p, &n) ) return NULL;
	v = (char *)malloc((size_t)n + 1);
	if ( v == NULL ) return NULL;
	memcpy(v, p, (size_t)n);
	v[n] = 0;
	return v;
}

/* The rows of the outputs let go */
LOCAL void snd_free( void )
{
	INT	k;

	for ( k = 0; k < nsnd; k++ ) {
		if ( snd_id != NULL ) free(snd_id[k]);
		if ( snd_line != NULL ) free(snd_line[k]);
	}
	free(snd_id);
	free(snd_line);
	snd_id = NULL;
	snd_line = NULL;
	nsnd = 0;
}

/* The volume of the output in use, or its part off */
/* The whole's volume, as the mixer has it (the left's; 音量ミキサー sets the two apart) */
LOCAL SDMix	snd_mix;

LOCAL BOOL mix_read( void )
{
	SZ	asz = 0;
	ID	k = snd_dev();

	return (BOOL)( k > 0 && ob_rea_rec(k, OB_SND_MIX, 0, &snd_mix, sizeof(snd_mix), &asz) >= E_OK
		       && asz >= (SZ)sizeof(snd_mix) );
}

LOCAL void snd_volume( void )
{
	char	t[16];

	if ( mix_read() ) {
		ui_off(&ui, P_SND_VOL, FALSE);
		ui_set_range(&ui, P_SND_VOL, (INT)snd_mix.lv, 100, 0);
		snprintf(t, sizeof(t), "%d％", (INT)snd_mix.lv);
		ui_set_text(&ui, P_SND_VOL_BOX, t);
	} else {
		ui_set_range(&ui, P_SND_VOL, 0, 100, 0);
		ui_off(&ui, P_SND_VOL, TRUE);
		ui_set_text(&ui, P_SND_VOL_BOX, "なし");
	}
}

LOCAL void fill_sound( void )
{
	char	v[CF_VAL_MAX], kind[16], fl[16], *sel, *now, *id, *name;
	CONST char **nm;
	INT	len = sys_rec(OB_SYS_SOUND), k, cur = 0, playing = 0, flags, room = 1;
	CONST UB *fv;
	INT	fl_len;

	free(snd_said);
	snd_said = (char *)malloc((size_t)( ( len > 0 ) ? len : 0 ) + 1);
	if ( snd_said != NULL ) {
		if ( len > 0 ) memcpy(snd_said, text, (size_t)len);
		snd_said[( len > 0 ) ? len : 0] = 0;
	}
	/* the ids as long as they are: the record has them whole */
	sel = snd_val(len, "SELECT", 0);
	now = snd_val(len, "OUTPUT", 0);
	if ( sel == NULL ) sel = strdup("auto");
	if ( now == NULL ) now = strdup("none");
	/* a row for each output, and one for an output chosen that is not there */
	for ( k = 0; len > 0 && cf_find(text, len, "OUT", k, &fv, &fl_len); k++ ) {
		room++;
	}
	snd_free();
	snd_id = (char **)calloc((size_t)room, sizeof(char *));
	snd_line = (char **)calloc((size_t)room, sizeof(char *));
	nm = (CONST char **)malloc(sizeof(char *) * (size_t)room);
	if ( snd_id == NULL || snd_line == NULL || nm == NULL || sel == NULL || now == NULL ) {
		free(nm);
		free(sel);
		free(now);
		snd_free();
		tell("メモリが足りないため、出力先を表示できません。");
		return;
	}
	for ( k = 0; nsnd < room - 1 && ( id = snd_val(len, "OUT", k) ) != NULL; k++ ) {
		if ( !cf_get(text, len, "OUT_KIND", k, kind, sizeof(kind)) ) strcpy(kind, "none");
		name = snd_val(len, "OUT_NAME", k);
		flags = cf_get(text, len, "OUT_FLAGS", k, fl, sizeof(fl)) ? cf_num(fl, 0) : 0;
		snd_id[nsnd] = id;
		snd_line[nsnd] = snd_name(id, kind, ( name != NULL ) ? name : "", flags);
		free(name);
		if ( snd_line[nsnd] == NULL ) {
			free(id);
			snd_id[nsnd] = NULL;
			break;
		}
		if ( ( flags & SND_OF_CHOSEN ) != 0 ) cur = nsnd + 1;
		if ( strcmp(id, now) == 0 ) playing = nsnd + 1;
		nm[nsnd] = snd_line[nsnd];
		nsnd++;
	}
	if ( cur == 0 && nsnd < room ) {
		/* chosen, and not there now: shown all the same */
		CONST char	*what = ( strncmp(sel, "usb:", 4) == 0 ) ? "前に選んだＵＳＢ機器" : sel;
		size_t		n = strlen(what) + 64;

		snd_id[nsnd] = strdup(sel);
		snd_line[nsnd] = (char *)malloc(n);
		if ( snd_id[nsnd] != NULL && snd_line[nsnd] != NULL ) {
			snprintf(snd_line[nsnd], n, "%s（つながっていません）", what);
			nm[nsnd] = snd_line[nsnd];
			cur = ++nsnd;
		} else {
			free(snd_id[nsnd]);
			free(snd_line[nsnd]);
			snd_id[nsnd] = snd_line[nsnd] = NULL;
		}
	}
	ui_names(&ui, P_SND_OUTS, nm, nsnd);
	free(nm);
	ui_set_now(&ui, P_SND_OUTS, cur, playing);
	ui_set_value(&ui, P_SND_KEEP, ( len > 0 && cf_get(text, len, "KEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0 ));

	if ( playing > 0 ) {
		ui_set_text(&ui, P_SND_1, snd_line[playing - 1]);
	} else {
		ui_set_text(&ui, P_SND_1, ( strcmp(now, "none") == 0 ) ? "（いまは鳴っていません）" : now);
	}
	/* why the machine's own sound may stay silent: shown only when there is a reason */
	{
		INT	note = ( len > 0 && cf_get(text, len, "HW_NOTE", 0, v, sizeof(v)) ) ? cf_num(v, 0) : 0;
		CONST char *say = ( ( note & SND_NOTE_SPK_DSP ) != 0 && ( note & SND_NOTE_MIC_DSP ) != 0 ) ? "内蔵の音はＤＳＰ経由で未対応"
			: ( ( note & SND_NOTE_SPK_DSP ) != 0 ) ? "内蔵スピーカーはＤＳＰ経由で未対応"
			: ( ( note & SND_NOTE_NOCODEC ) != 0 ) ? "内蔵の音の装置が応答しません"
			: ( ( note & SND_NOTE_DISPLAY ) != 0 ) ? "内蔵スピーカーが見つかりません"
			: ( ( note & SND_NOTE_MIC_DSP ) != 0 ) ? "内蔵マイクはＤＳＰ経由で未対応" : "";

		ui_set_text(&ui, P_SND_NOTE, say);
		ui_show(&ui, P_SND_NOTE, ( say[0] != 0 ));
		if ( DLOG_ON(APP) ) {
			char	l[40];

			snprintf(l, sizeof(l), "sysenv: sound note %x\n", note);
			DLOG(APP, l);
		}
	}
	val_of(len, "RATE", v, sizeof(v));
	if ( cf_num(v, 0) > 0 ) {
		strncat(v, " Hz", sizeof(v) - strlen(v) - 1);
	} else {
		snprintf(v, sizeof(v), "－");
	}
	ui_set_text(&ui, ( P_SND_1 + 1 ), v);
	val_of(len, "CHANNELS", v, sizeof(v));
	ui_set_text(&ui, ( P_SND_1 + 2 ), ( cf_num(v, 0) == 2 ) ? "ステレオ" : ( cf_num(v, 0) == 1 ) ? "モノラル" : "－");
	snd_volume();
	{
		char	s[48];

		snprintf(s, sizeof(s), "sysenv: sound %d outputs, chosen ", nsnd);
		DLOG(APP, (CONST UB *)s);
		DLOG(APP, (CONST UB *)sel);
		DLOG(APP, (CONST UB *)", playing ");
		DLOG(APP, (CONST UB *)now);
		DLOG(APP, (CONST UB *)"\n");
	}
	free(sel);
	free(now);
}

/* The page read again while it shows; shown again only when the record changed */
/* Told that what plays sound changed (OB_SYS_SOUND): the page read again when it is shown */
LOCAL void sound_told( void )
{
	INT	len;

	len = sys_rec(OB_SYS_SOUND);
	if ( len > 0 && ( snd_said == NULL || (INT)strlen(snd_said) != len || memcmp(snd_said, text, len) != 0 ) ) {
		fill_sound();
	}
}

/* An output chosen: taken now, kept for the next start */
LOCAL void sound_set( void )
{
	INT	k = ui_value(&ui, P_SND_OUTS) - 1;
	char	*v, s[24];
	size_t	n;
	ER	er;

	if ( k < 0 || k >= nsnd ) return;
	n = strlen(snd_id[k]) + 8;
	v = (char *)malloc(n);
	if ( v == NULL ) {
		tell("メモリが足りないため、出力先を選べません。");
		return;
	}
	snprintf(v, n, "SELECT %s", snd_id[k]);
	er = sys_write(OB_SYS_SOUND, v);
	free(v);
	if ( er >= E_OK ) er = dev_put("SOUND_OUT", snd_id[k]);
	DLOG(APP, (CONST UB *)"sysenv: sound output ");
	DLOG(APP, (CONST UB *)snd_id[k]);
	snprintf(s, sizeof(s), " (%d)\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	(void)tk_dly_tsk(100);			/* the stream moved, then read */
	fill_sound();
}

/*
 * Half a second of 880Hz, played as the system plays its sounds, on the
 * output chosen: asked of the system object's record 8 (PLAY test),
 * which answers whether it sounds.
 */
LOCAL void sound_test( void )
{
	ER	er = sys_write(OB_SYS_SOUND, "PLAY test");
	char	s[64];

	snprintf(s, sizeof(s), "sysenv: sound test %d\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_NOSPT || er == E_NOEXS ) {
		tell("音を出せる出力先がありません。");
		return;
	} else if ( er < E_OK ) {
		tell("音を鳴らせませんでした。");
		return;
	}
	(void)tk_dly_tsk(100);
	fill_sound();
}

/*
 * 出力を止めずに流し続ける: the stream kept going in silence while
 * nothing plays (for a screen that would cut the start of a short
 * sound), taken at once and kept for the next start.
 */
LOCAL void sound_keep( void )
{
	BOOL	on = ( ui_value(&ui, P_SND_KEEP) != 0 );
	char	s[64];
	ER	er;

	er = sys_write(OB_SYS_SOUND, on ? "KEEP 1" : "KEEP 0");
	if ( er >= E_OK ) er = dev_put("SOUND_KEEP", on ? "1" : "0");
	snprintf(s, sizeof(s), "sysenv: sound keep %d (%d)", (INT)on, (INT)er);
	DLOG(APP, (CONST UB *)s);
	DLOG(APP, (CONST UB *)"\n");
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
}

/* The volume worked: the output in use has it at once */
LOCAL void sound_level( void )
{
	SDMixSet	v;
	SZ		asz = 0;
	ID		k = snd_dev();
	INT		pct = ui_value(&ui, P_SND_VOL);
	char		t[16];
	ER		er;

	if ( k <= 0 ) return;
	if ( pct < 0 ) pct = 0;
	if ( pct > 100 ) pct = 100;
	memset(&v, 0, sizeof(v));
	v.what = SND_MIX_ALL;
	v.lv = v.rv = (UW)pct;
	v.mute = ( mix_read() && snd_mix.mute != 0 );
	er = ob_wri_rec(k, OB_SND_MIXSET, 0, &v, sizeof(v), &asz);
	snprintf(t, sizeof(t), "%d％", pct);
	ui_set_text(&ui, P_SND_VOL_BOX, t);
	{
		char	s[64];

		snprintf(s, sizeof(s), "sysenv: sound volume %d (%d)\n", pct, (INT)er);
		DLOG(APP, (CONST UB *)s);
	}
}

/* ---------------------------------------------------------------- what is done */

LOCAL void tell( CONST char *line )
{
	CONST char *l[1];

	l[0] = line;
	(void)ui_ask(&ui, PN_TELL, l, 1);
}

LOCAL void power( BOOL restart )
{
	CONST char *l[3];

	l[0] = restart ? "システムを再起動します。" : "システムを終了して電源を切ります。";
	l[1] = "開いているウィンドウは保存して閉じます。";
	l[2] = restart ? "再起動" : "電源を切る";
	if ( ui_ask(&ui, PN_POWER, l, 3) != B_POWER ) return;
	if ( sys_write(OB_SYS_POWER, restart ? "RESTART" : "OFF") < E_OK ) {
		tell("電源の操作ができません。");
		return;
	}
	closing = TRUE;
}

/*
 * The limit of the clock and the watchdog kept in the machine's
 * settings, which the system takes as it sees them written: the person
 * at the machine may set both (design 8.7.1), as the settings object
 * lets the users' group write it.
 */
LOCAL void perf_set( void )
{
	INT	k = ui_value(&ui, P_CPU_MAX) - 1, f[1] = { WD_DEFAULT }, wd;
	char	v[16], s[80];
	ER	er = E_OK;

#if CPU_BY_FIRMWARE
	k = -1;					/* the clock is the firmware's: nothing kept for it */
#endif
	if ( k >= 0 && k < NCPU ) {
		snprintf(v, sizeof(v), "%d", cpu_mhz_of[k]);
		er = dev_put("CPU_MHZ", v);
	}
	(void)ui_fields(&ui, P_WD_SEC, f, 1);
	wd = ( ui_value(&ui, P_WD_ON) != 0 ) ? f[0] : 0;
	if ( wd != 0 && wd < 5 ) wd = 5;
	if ( wd > 3600 ) wd = 3600;
	snprintf(v, sizeof(v), "%d", wd);
	if ( er >= E_OK ) er = dev_put("WATCHDOG", v);
#if CPU_BY_FIRMWARE
	/* the power button and the lid: kept with the settings, and told to the system now */
	{
		INT	b = ui_value(&ui, P_BTN_SLEEP) != 0, l = ui_value(&ui, P_LID_SLEEP) != 0;
		char	p[32];

		if ( er >= E_OK ) er = dev_put("BUTTON_SLEEP", b ? "1" : "0");
		if ( er >= E_OK ) er = dev_put("LID_SLEEP", l ? "1" : "0");
		snprintf(p, sizeof(p), "POLICY %d %d", b, l);
		(void)sys_write(OB_SYS_POWER, p);
	}
#endif
	snprintf(s, sizeof(s), "sysenv: performance CPU_MHZ %d WATCHDOG %d (%d)\n",
		 ( k >= 0 && k < NCPU ) ? cpu_mhz_of[k] : -1, wd, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	perf_at = ui_now() + PERF_SOON_MS;	/* the state read again once it is taken */
}

/*
 * 〈プロセッサ〉: each processor's role and the devices' interrupts, from
 * the system object's record of the system (CPUS, CPU_CHORE, CPU_RT, IRQ),
 * which says what the system took. A role is kept in the machine's
 * settings (CPU_CHORE, CPU_RT) and taken by the system as it is written;
 * the processor of a device's interrupts is an attribute of the device's
 * object (irq.cpu), which the system keeps for the next start.
 */
#define ROLE_PLAIN	1
#define ROLE_CHORE	2
#define ROLE_RT		3
#define CPU_LIMIT	1024		/* the most processors the system runs (CNF_MAX_PRCID of the PC) */

/* The processors and the devices' interrupts, as many as the system object names */
LOCAL INT	ncpu_shown;
LOCAL UB	*cpu_role = NULL;
LOCAL char	(*cpu_line)[48] = NULL;
LOCAL INT	nirq;
LOCAL char	(*irq_name)[16] = NULL;
LOCAL TS_UUID	*irq_uuid = NULL;
LOCAL INT	*irq_want = NULL;
LOCAL char	**irq_line = NULL;

/* len bytes of "1,3-4" into the roles, however long the list is */
LOCAL void roles_of( CONST UB *s, INT len, UB role )
{
	INT	i = 0, a, b;

	while ( s != NULL && i < len ) {
		while ( i < len && ( s[i] == ' ' || s[i] == ',' || s[i] == '\t' ) ) i++;
		if ( i >= len ) break;
		if ( s[i] < '0' || s[i] > '9' ) {
			while ( i < len && s[i] != ',' && s[i] != ' ' ) i++;
			continue;
		}
		for ( a = 0; i < len && s[i] >= '0' && s[i] <= '9'; i++ ) {
			if ( a <= ncpu_shown ) a = a * 10 + ( s[i] - '0' );
		}
		b = a;
		if ( i < len && s[i] == '-' ) {
			for ( i++, b = 0; i < len && s[i] >= '0' && s[i] <= '9'; i++ ) {
				if ( b <= ncpu_shown ) b = b * 10 + ( s[i] - '0' );
			}
		}
		if ( b > ncpu_shown ) b = ncpu_shown;
		for ( ; a <= b; a++ ) {
			if ( a >= 1 ) cpu_role[a - 1] = role;
		}
	}
}

/*
 * The processors of a role, as the settings write them: runs as n-m
 * ("2,4-63"), in a string of its own (free it) as long as it needs
 */
LOCAL char *roles_text( UB role )
{
	INT	i, j, n = 0, max = 16;
	char	*out = (char *)malloc((size_t)max), *o;

	if ( out == NULL ) return NULL;
	out[0] = 0;
	for ( i = 0; i < ncpu_shown; i = j + 1 ) {
		if ( cpu_role[i] != role ) {
			j = i;
			continue;
		}
		for ( j = i; j + 1 < ncpu_shown && cpu_role[j + 1] == role; j++ ) ;
		if ( n + 24 > max ) {
			max *= 2;
			o = (char *)realloc(out, (size_t)max);
			if ( o == NULL ) {
				free(out);
				return NULL;
			}
			out = o;
		}
		n += snprintf(out + n, (size_t)( max - n ), ( j > i ) ? "%s%d-%d" : "%s%d", ( n > 0 ) ? "," : "",
			      i + 1, j + 1);
	}
	return out;
}

LOCAL void cpu_lines( void )
{
	CONST char	**nm = (CONST char **)malloc(sizeof(char *) * (size_t)ncpu_shown);
	INT		i;

	if ( nm == NULL ) return;
	for ( i = 0; i < ncpu_shown; i++ ) {
		snprintf(cpu_line[i], sizeof(cpu_line[i]), "ＰＲＣ%d\t%s", i + 1,
			 ( i == 0 ) ? "雑務（システムタイマ）"
			 : ( cpu_role[i] == ROLE_CHORE ) ? "雑務"
			 : ( cpu_role[i] == ROLE_RT ) ? "実時間" : "普通");
		nm[i] = cpu_line[i];
	}
	ui_names(&ui, P_CPU_LIST, nm, ncpu_shown);
	free((void *)nm);
}

/* The arrays of the page made as large as the processors and the devices there are */
LOCAL BOOL cpu_room( INT ncpu, INT ndev )
{
	free(cpu_role);
	free(cpu_line);
	free(irq_name);
	free(irq_uuid);
	free(irq_want);
	cpu_role = (UB *)calloc((size_t)ncpu, sizeof(UB));
	cpu_line = malloc(sizeof(*cpu_line) * (size_t)ncpu);
	irq_name = malloc(sizeof(*irq_name) * (size_t)( ( ndev > 0 ) ? ndev : 1 ));
	irq_uuid = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)( ( ndev > 0 ) ? ndev : 1 ));
	irq_want = (INT *)malloc(sizeof(INT) * (size_t)( ( ndev > 0 ) ? ndev : 1 ));
	return (BOOL)( cpu_role != NULL && cpu_line != NULL && irq_name != NULL && irq_uuid != NULL
		       && irq_want != NULL );
}

LOCAL void fill_cpu( void )
{
	char	v[CF_VAL_MAX], w[48], **lines = NULL, *c, *r;
	CONST char **nm;
	CONST UB *rv;
	INT	len = sys_rec(OB_SYS_INFO), i, k, cur = ui_value(&ui, P_CPU_LIST), nl, rl;

	ncpu_shown = ( len > 0 && cf_get(text, len, "CPUS", 0, v, sizeof(v)) ) ? cf_num(v, 1) : 1;
	if ( ncpu_shown < 1 ) ncpu_shown = 1;
	if ( ncpu_shown > CPU_LIMIT ) ncpu_shown = CPU_LIMIT;
	/* IRQ name uuid want intno:prc,...: each line whole, however many interrupts it names */
	lines_free(irq_line, nirq);
	irq_line = NULL;
	nirq = 0;
	nl = ( len > 0 ) ? lines_of(text, len, "IRQ", &lines) : 0;
	if ( !cpu_room(ncpu_shown, nl) ) {
		lines_free(lines, nl);
		ncpu_shown = 0;
		return;
	}
	for ( i = 0; i < ncpu_shown; i++ ) cpu_role[i] = ROLE_PLAIN;
	/* the roles' lists read where they stand in the record, however long */
	if ( len > 0 && cf_find(text, len, "CPU_CHORE", 0, &rv, &rl) ) roles_of(rv, rl, ROLE_CHORE);
	if ( len > 0 && cf_find(text, len, "CPU_RT", 0, &rv, &rl) ) roles_of(rv, rl, ROLE_RT);
	cpu_role[0] = ROLE_CHORE;

	irq_line = (char **)calloc((size_t)( ( nl > 0 ) ? nl : 1 ), sizeof(char *));
	nm = (CONST char **)malloc(sizeof(char *) * (size_t)( ( nl > 0 ) ? nl : 1 ));
	for ( k = 0; irq_line != NULL && nm != NULL && k < nl; k++ ) {
		CONST UB	*at = (CONST UB *)"";
		INT		atl = 0;
		size_t		k2;
		char		us[48];

		if ( !cf_word(lines[k], 0, irq_name[nirq], sizeof(irq_name[nirq])) || !cf_word(lines[k], 1, us, sizeof(us))
		  || !cf_word(lines[k], 2, w, sizeof(w)) ) continue;
		(void)cf_wfind((CONST UB *)lines[k], (INT)strlen(lines[k]), 3, &at, &atl);
		if ( ui_uuid(us, &irq_uuid[nirq]) < E_OK ) memset(&irq_uuid[nirq], 0, sizeof(TS_UUID));
		irq_want[nirq] = cf_num(w, 0);
		k2 = strlen(irq_name[nirq]) + (size_t)atl + 32;
		irq_line[nirq] = (char *)malloc(k2);
		if ( irq_line[nirq] == NULL ) break;
		snprintf(irq_line[nirq], k2, "%s\t%.*s\t%s", irq_name[nirq], atl, (CONST char *)at,
			( irq_want[nirq] > 0 ) ? "指定" : "自動");
		nm[nirq] = irq_line[nirq];
		nirq++;
	}
	lines_free(lines, nl);
	cpu_lines();
	if ( cur < 1 || cur > ncpu_shown ) cur = 1;
	ui_set_value(&ui, P_CPU_LIST, cur);
	ui_set_value(&ui, P_CPU_ROLE, cpu_role[cur - 1]);
	ui_off(&ui, P_CPU_ROLE, cur == 1);
	if ( nm != NULL ) ui_names(&ui, P_IRQ_LIST, nm, nirq);
	free((void *)nm);
	ui_set_value(&ui, P_IRQ_LIST, ( nirq > 0 ) ? 1 : 0);
	{
		INT	f[1];

		f[0] = ( nirq > 0 ) ? irq_want[0] : 0;
		ui_set_fields(&ui, P_IRQ_CPU, f, 1);
	}
	ui_off(&ui, P_IRQ_SET, nirq == 0);
	c = roles_text(ROLE_CHORE);
	r = roles_text(ROLE_RT);
	{
		char	s[96];

		snprintf(s, sizeof(s), "sysenv: processors %d chores ", ncpu_shown);
		DLOG(APP, (CONST UB *)s);
		DLOG(APP, (CONST UB *)( ( c != NULL ) ? c : "?" ));
		DLOG(APP, (CONST UB *)" real-time ");
		DLOG(APP, (CONST UB *)( ( r != NULL ) ? r : "?" ));
		snprintf(s, sizeof(s), " interrupts %d\n", nirq);
		DLOG(APP, (CONST UB *)s);
	}
	free(c);
	free(r);
}

LOCAL void cpu_chosen( void )
{
	INT	cur = ui_value(&ui, P_CPU_LIST);

	if ( cur < 1 || cur > ncpu_shown ) return;
	ui_set_value(&ui, P_CPU_ROLE, cpu_role[cur - 1]);
	ui_off(&ui, P_CPU_ROLE, cur == 1);
}

LOCAL void irq_chosen( void )
{
	INT	k = ui_value(&ui, P_IRQ_LIST) - 1, f[1];

	if ( k < 0 || k >= nirq ) return;
	f[0] = irq_want[k];
	ui_set_fields(&ui, P_IRQ_CPU, f, 1);
}

LOCAL void tell( CONST char *line );

/* Whether the system object's roles are the lists c and r, as they were written */
LOCAL BOOL roles_taken( CONST char *c, CONST char *r )
{
	CONST UB	*v;
	INT		len = sys_rec(OB_SYS_INFO), vl;

	if ( c == NULL || r == NULL || len <= 0 ) return FALSE;
	if ( !cf_find(text, len, "CPU_CHORE", 0, &v, &vl) || vl != (INT)strlen(c) || memcmp(v, c, (size_t)vl) != 0 ) {
		return FALSE;
	}
	return (BOOL)( cf_find(text, len, "CPU_RT", 0, &v, &vl) && vl == (INT)strlen(r)
		       && memcmp(v, r, (size_t)vl) == 0 );
}

/* The role chosen for the processor chosen, kept in the machine's settings */
LOCAL void cpu_set( void )
{
	INT	cur = ui_value(&ui, P_CPU_LIST), role = ui_value(&ui, P_CPU_ROLE), i;
	char	*c, *r, s[48];
	ER	er;

	if ( cur < 2 || cur > ncpu_shown || role < ROLE_PLAIN || role > ROLE_RT ) return;
	cpu_role[cur - 1] = (UB)role;
	/* the lists as long as they need: a list cut short would lose a processor's role */
	c = roles_text(ROLE_CHORE);
	r = roles_text(ROLE_RT);
	er = ( c == NULL || r == NULL ) ? E_NOMEM : dev_put("CPU_CHORE", c);
	if ( er >= E_OK ) er = dev_put("CPU_RT", r);
	DLOG(APP, (CONST UB *)"sysenv: roles CPU_CHORE ");
	DLOG(APP, (CONST UB *)( ( c != NULL ) ? c : "?" ));
	DLOG(APP, (CONST UB *)" CPU_RT ");
	DLOG(APP, (CONST UB *)( ( r != NULL ) ? r : "?" ));
	snprintf(s, sizeof(s), " (%d)\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	/*
	 * The system takes the settings as it sees them written: the page is
	 * read again once the system object says the roles written (or after
	 * three seconds), so that the next change starts from them and not
	 * from the roles before
	 */
	for ( i = 0; er >= E_OK && i < 10; i++ ) {
		(void)tk_dly_tsk(300);
		if ( roles_taken(c, r) ) break;
	}
	free(c);
	free(r);
	fill_cpu();
}

/* The processor of the chosen device's interrupts, written into its object's attributes */
LOCAL void irq_set( void )
{
	INT	k = ui_value(&ui, P_IRQ_LIST) - 1, f[1] = { 0 };
	char	j[64], s[96];
	ID	key;
	ER	er;

	if ( k < 0 || k >= nirq ) return;
	(void)ui_fields(&ui, P_IRQ_CPU, f, 1);
	if ( f[0] < 0 ) f[0] = 0;
	snprintf(j, sizeof(j), "{\"irq\":{\"cpu\":%d}}", f[0]);
	key = ob_opn_obj(&irq_uuid[k], OB_OP_ATRRD | OB_OP_ATRWR);
	er = ( key < E_OK ) ? (ER)key : ob_set_atr(key, (CONST UB *)j, (SZ)strlen(j));
	if ( key >= E_OK ) ob_cls_obj(key);
	snprintf(s, sizeof(s), "sysenv: interrupts of %s to %d (%d)\n", irq_name[k], f[0], (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("この装置の設定を変更する権限がありません。");
	} else if ( er == E_OBJ ) {
		tell("実時間のＣＰＵには装置の割込みを向けられません。");
	} else if ( er < E_OK ) {
		tell("そのＣＰＵには割込みを向けられません。");
	}
	fill_cpu();
	ui_set_value(&ui, P_IRQ_LIST, k + 1);
	irq_chosen();
}

/*
 * 機器情報's list shown again, from a device's page: said on the console,
 * as each page is (pressed), for the tests that go on from it
 */
LOCAL void devs_show( void )
{
	ui_show_sheet(&ui, S_DEVS);
	DLOG(APP, (CONST UB *)"sysenv: devices\n");
}

LOCAL void fill_browser( void );

LOCAL void open_page( INT sheet )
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

/*
 * The width and height typed (or the size chosen) and the shape set now
 * by the desktop (DT_RQ_SCREEN), which asks whether it shows right and
 * keeps it for the next start, or puts back what there was
 */
LOCAL void screen_set( void )
{
	INT	f[2] = { 0, 0 };
	CONST char *fit = "";
	char	v[48], sc[8];
	T_DTANS	an;
	TS_UUID	nil;
	ER	er;

	(void)ui_fields(&ui, P_SCR_SIZE, f, 2);
	if ( scr_fit[0] != 0 ) fit = ( ui_value(&ui, P_SCR_FIT) == 2 ) ? "stretch" : "aspect";
	if ( f[0] <= 0 || f[1] <= 0 ) {
		tell("画面の幅と高さを入れてください。");
		return;
	}
	if ( scr_out > 0 && scr_out < scr_nout ) {
		/* an output besides the main one: on in that size and on that side, or off */
		BOOL	on = (BOOL)( ui_value(&ui, P_SCR_USE) == 1 );
		INT	side = ui_value(&ui, P_SCR_SIDE);

		if ( on == scr_out_on[scr_out] && ( !on || ( f[0] == scr_out_w[scr_out] && f[1] == scr_out_h[scr_out]
							   && side == scr_out_side[scr_out] ) ) ) {
			devs_show();
			return;
		}
		if ( on ) {
			snprintf(v, sizeof(v), "OUT%d on %dx%d %s 0", scr_out, f[0], f[1],
				 side_words[( side >= 1 && side <= 5 ) ? side - 1 : 0]);
		} else {
			snprintf(v, sizeof(v), "OUT%d off", scr_out);
		}
		memset(&nil, 0, sizeof(nil));
		er = desk_req(DT_RQ_SCREEN, &nil, 0, 0, v, &an);
		{
			char	m[80];

			snprintf(m, sizeof(m), "sysenv: screen %s: %d\n", v, (INT)er);
			DLOG(APP, (CONST UB *)m);
		}
		if ( er == E_NOSPT ) {
			tell("この画面はその大きさにできません。");
		} else if ( er < E_OK && er != E_ABORT ) {
			tell("画面の設定を変更できません。");
		}
		fill_screen();
		return;
	}
	scale_word(sc, sizeof(sc));
	if ( f[0] == scr_w && f[1] == scr_h && strcmp(fit, scr_fit) == 0 && sc[0] == 0 ) {
		devs_show();
		return;
	}
	if ( sc[0] != 0 ) {
		snprintf(v, sizeof(v), "%dx%d %s %s", f[0], f[1], fit, sc);
	} else {
		snprintf(v, sizeof(v), "%dx%d %s", f[0], f[1], fit);
	}
	memset(&nil, 0, sizeof(nil));
	er = desk_req(DT_RQ_SCREEN, &nil, 0, 0, v, &an);
	{
		char	m[80];

		snprintf(m, sizeof(m), "sysenv: screen %s: %d\n", v, (INT)er);
		DLOG(APP, (CONST UB *)m);
	}
	if ( er == E_NOSPT && sc[0] != 0 && f[0] == scr_w && f[1] == scr_h ) {
		tell("この画面の大きさではその倍率にできません。");
	} else if ( er == E_NOSPT ) {
		tell("この画面はその大きさにできません。");
	} else if ( er == E_PAR ) {
		tell("画面の幅と高さが正しくありません。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("画面の設定を変更できません。");
	}
	fill_screen();
}

LOCAL void kbd_set( void )
{
	char	v[8];

	snprintf(v, sizeof(v), "0x%02x", ( ui_value(&ui, P_KBD_TYPE) == 2 ) ? 0x40 : 0x41);
	if ( dev_put("KBTYPE", v) < E_OK ) {
		tell("設定した内容が保存できません。");
		return;
	}
	snprintf(v, sizeof(v), "%d", ( ui_value(&ui, P_KBD_MODE) == 1 ) ? 0 : 1);
	(void)dev_put("KBMODE", v);
	devs_show();
}

/*
 * 〈ブラウザ〉: how many renderers (page processes) the browser keeps at
 * once. The machine's settings' BROWSER_RENDERERS says (0 or no line:
 * the memory says); the browser reads the line each time it needs the
 * limit, so a change is used from the next renderer on. The number is
 * kept between 2 and what the memory allows (brlimit.h).
 */
LOCAL long memory_mb( void )
{
	INT	len = sys_rec(OB_SYS_INFO);
	char	v[24];

	return ( len > 0 && cf_get(text, len, "MEMORY_MB", 0, v, sizeof(v)) ) ? (long)cf_num(v, 1024) : 1024L;
}

LOCAL void fill_browser( void )
{
	char	v[24], s[96];
	long	mb = memory_mb();
	INT	want = 0, f[1], lim;

	if ( dev_get(TS_BR_RENDERERS_KEY, v, sizeof(v)) ) want = cf_num(v, 0);
	if ( want < 0 ) want = 0;
	lim = ts_br_renderers_of(mb, want);
	ui_set_value(&ui, P_BR_AUTO, want == 0);
	f[0] = ( want > 0 ) ? lim : ts_br_renderers_auto(mb);
	ui_set_fields(&ui, P_BR_NUM, f, 1);
	ui_off(&ui, P_BR_NUM, want == 0);
	snprintf(s, sizeof(s), "%d個（メモリ %ldMB、自動は%d個、最大%d個）", lim, mb,
		 ts_br_renderers_auto(mb), ts_br_renderers_max(mb));
	ui_set_text(&ui, P_BR_NOW, s);
	snprintf(s, sizeof(s), "sysenv: browser renderers %d (set %d, memory %ld MB)\n", lim, want, mb);
	DLOG(APP, (CONST UB *)s);
}

LOCAL void browser_set( void )
{
	INT	f[1] = { 0 }, want = 0, max = ts_br_renderers_max(memory_mb());
	char	v[16];
	ER	er;

	if ( ui_value(&ui, P_BR_AUTO) == 0 ) {
		(void)ui_fields(&ui, P_BR_NUM, f, 1);
		want = f[0];
		if ( want < TS_BR_RENDERERS_MIN ) want = TS_BR_RENDERERS_MIN;
		if ( want > max ) want = max;
	}
	snprintf(v, sizeof(v), "%d", want);
	er = dev_put(TS_BR_RENDERERS_KEY, v);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	{
		char	s[64];

		snprintf(s, sizeof(s), "sysenv: browser BROWSER_RENDERERS %d (%d)\n", want, (INT)er);
		DLOG(APP, (CONST UB *)s);
	}
	fill_browser();
}

/* A picture of the wallpaper box laid now, and kept for the next start */
LOCAL void wall_set( void )
{
	INT	k = ui_value(&ui, P_WALLS) - 1, i;
	char	us[48], v[64];
	CONST char *hex = "0123456789abcdef";

	if ( k < 0 || k >= nwall ) return;
	for ( i = 0; i < 16; i++ ) {
		INT	d = i * 2 + ( i >= 4 ) + ( i >= 6 ) + ( i >= 8 ) + ( i >= 10 );

		us[d] = hex[wall_id[k].b[i] >> 4];
		us[d + 1] = hex[wall_id[k].b[i] & 15];
	}
	us[8] = us[13] = us[18] = us[23] = '-';
	us[36] = 0;
	snprintf(v, sizeof(v), "%s %d", us, ui_value(&ui, P_WALL_MODE) - 1);
	/* laid at once, and kept by the system in this person's look (usres.conf.look) */
	if ( sys_write(OB_SYS_WALL, v) < E_OK ) {
		tell("背景画面データは不正またはサポート範囲外です。");
		return;
	}
	wall_cur = k + 1;
	ui_set_now(&ui, P_WALLS, wall_cur, wall_cur);
}

LOCAL void scheme_set( void )
{
	INT	k = ui_value(&ui, P_SCHEMES) - 1;
	char	v[8];

	if ( k < 0 || k >= nscheme ) return;
	snprintf(v, sizeof(v), "%d", k);
	/* used at once, and kept by the system in this person's look (usres.conf.look) */
	if ( sys_write(OB_SYS_SCHEME, v) < E_OK ) return;
	ui_set_now(&ui, P_SCHEMES, k + 1, k + 1);
	{
		char	m[40];

		snprintf(m, sizeof(m), "sysenv: scheme %d\n", k);
		DLOG(APP, (CONST UB *)m);
	}
}

/* ---------------------------------------------------------------- 〈ウィンドウ〉 */

/*
 * The windows' look is entries of the look table (LK_LOOK..LK_OPA_WHOLE)
 * written with wm_set_look: the window layer takes each at once, on
 * every window with a frame. What is set is kept as the machine's
 * settings' lines that cf_look_items names (WIN_*): a second after the
 * last change rather than at every step of a volume, and when the
 * window closes.
 *
 * How far a frame is seen through is shown as a percentage, up to
 * ninety -- a frame not there at all is not a frame; the strengths and
 * the shadow's darkness as percentages of their 255.
 */
#define LK_N		24
#define LK_KEEP_MS	1000		/* a second with nothing changed */
#define WASH_ON		72		/* the strength a colour comes with */
#define BAR_ON		110

LOCAL CONST UW	wash_col[3] = { 0x00202838U, 0x00303030U, 0x00F0F0F0U };	/* 青 墨 白 */
LOCAL CONST UW	bar_col[3] = { 0x00405878U, 0x00303030U, 0x00F0F0F0U };

LOCAL INT	lk_was[LK_N];		/* as the window found them, for 取り消し */
LOCAL BOOL	lk_unkept;		/* changed since last kept */
LOCAL UD	lk_at;			/* when it is kept, the last change a second before */

/* A copy's look, shown in 〈ウィンドウ〉's parts and not set (写し, cv_show): what lk_get reads while it is on */
LOCAL INT	lk_pv_val[LK_N];
LOCAL BOOL	lk_pv_on = FALSE;

LOCAL INT lk_get( UINT num )
{
	INT	i;

	for ( i = 0; lk_pv_on && i < cf_look_nitem && i < LK_N; i++ ) {
		if ( cf_look_items[i].look == num ) return lk_pv_val[i];
	}
	return (INT)wm_look(num);
}

LOCAL void lk_put( UINT num, INT v )
{
	ER	er;

	if ( lk_get(num) == v ) return;
	er = wm_set_look(num, (UW)v);
	if ( er < E_OK ) {
		char	s[80];

		snprintf(s, sizeof(s), "sysenv: look %d = %d refused (%d)\n", (INT)num, v, (INT)er);
		DLOG(APP, (CONST UB *)s);
		return;
	}
	lk_unkept = TRUE;
	lk_at = ui_now() + LK_KEEP_MS;
}

LOCAL INT pct_of( INT v255 )
{
	return ( v255 * 100 + 127 ) / 255;
}

LOCAL INT v255_of( INT pct )
{
	return ( pct * 255 + 50 ) / 100;
}

LOCAL INT clamp( INT v, INT lo, INT hi )
{
	return ( v < lo ) ? lo : ( v > hi ) ? hi : v;
}

/* A volume's value, in the box after it */
LOCAL void lk_box( INT num, INT v, CONST char *unit )
{
	char	t[32];

	if ( num == P_LK_MOTION ) {
		snprintf(t, sizeof(t), "%d.%02d秒", v / 1000, ( v % 1000 ) / 10);
	} else {
		snprintf(t, sizeof(t), "%d%s", v, unit);
	}
	ui_set_text(&ui, num + 1, t);
}

/* A volume, its left end the least, and its value in the box after it */
LOCAL void lk_vol( INT num, INT v, INT lo, INT hi, CONST char *unit )
{
	ui_set_range(&ui, num, v, hi, lo);
	lk_box(num, v, unit);
}

/* Which of 配色 青 墨 白 a wash stands at, counted from one */
LOCAL INT colour_choice( CONST UW *col, INT c, BOOL scheme )
{
	INT	k;

	if ( scheme ) return 1;
	for ( k = 0; k < 3; k++ ) {
		if ( ( (UW)c & 0x00FFFFFFU ) == col[k] ) return k + 2;
	}
	return 2;
}

/*
 * Which parts can be worked: with the look off nothing but the switch
 * counts, and a wash left to the scheme has no strength. A part is
 * written only when that changes -- every write is a round trip to the
 * window, and a volume worked meanwhile would be written back over.
 */
LOCAL CONST INT	lk_parts[] = { P_LK_OPA, P_LK_WHOLE, P_LK_WASH, P_LK_WASH_STR, P_LK_BAR, P_LK_BAR_STR,
			       P_LK_ROUND, P_LK_SHD_DARK, P_LK_SHD_XY, P_LK_SHD_SIZE, P_LK_BLUR,
			       P_LK_MOTION, P_LK_LIVE };
#define LK_NPART	( (INT)( sizeof(lk_parts) / sizeof(lk_parts[0]) ) )
LOCAL INT	lk_off[LK_NPART];	/* 1 off, 0 on, -1 not yet written */

LOCAL void look_offs( void )
{
	INT	on = ( lk_get(LK_LOOK) != 0 ), from = lk_get(LK_FROM), k, off;

	for ( k = 0; k < LK_NPART; k++ ) {
		off = !on;
		if ( on && lk_parts[k] == P_LK_WASH_STR ) off = ( ( from & 1 ) != 0 );
		if ( on && lk_parts[k] == P_LK_BAR_STR ) off = ( ( from & 2 ) != 0 );
		if ( lk_off[k] != off ) {
			ui_off(&ui, lk_parts[k], off);
			lk_off[k] = off;
		}
	}
}

/* The parts from the look as it is */
LOCAL void look_fill( void )
{
	INT	on = ( lk_get(LK_LOOK) != 0 ), from = lk_get(LK_FROM), solid = lk_get(LK_OPACITY);
	INT	f[2];

	ui_set_value(&ui, P_LK_ON, on);
	lk_vol(P_LK_OPA, ( solid >= 255 ) ? 0 : clamp(( ( 255 - solid ) * 100 + 127 ) / 255, 0, 90), 0, 90, "％");
	ui_set_value(&ui, P_LK_WHOLE, ( lk_get(LK_OPA_WHOLE) != 0 ) ? 2 : 1);
	ui_set_value(&ui, P_LK_WASH, colour_choice(wash_col, lk_get(LK_WASH), ( from & 1 ) != 0));
	lk_vol(P_LK_WASH_STR, pct_of(lk_get(LK_WASH_STR)), 0, 100, "％");
	ui_set_value(&ui, P_LK_BAR, colour_choice(bar_col, lk_get(LK_BAR_WASH), ( from & 2 ) != 0));
	lk_vol(P_LK_BAR_STR, pct_of(lk_get(LK_BAR_STR)), 0, 100, "％");
	lk_vol(P_LK_ROUND, clamp(lk_get(LK_ROUND), 0, 16), 0, 16, "ドット");
	lk_vol(P_LK_SHD_DARK, pct_of(lk_get(LK_SHD_DARK)), 0, 100, "％");
	f[0] = clamp(lk_get(LK_SHD_DX), 0, 16);
	f[1] = clamp(lk_get(LK_SHD_DY), 0, 16);
	ui_set_fields(&ui, P_LK_SHD_XY, f, 2);
	lk_vol(P_LK_SHD_SIZE, clamp(lk_get(LK_SHD_SIZE), 0, 16), 0, 16, "ドット");
	lk_vol(P_LK_BLUR, clamp(lk_get(LK_BLUR), 0, 16), 0, 16, "ドット");
	lk_vol(P_LK_MOTION, clamp(lk_get(LK_MOTION), 0, 1000), 0, 1000, "");
	ui_set_value(&ui, P_LK_LIVE, ( lk_get(LK_LIVE) != 0 ) ? 1 : 2);
	ui_set_value(&ui, P_LK_GPU, lk_get(LK_GPU) != 0);
	look_offs();
}

/* As the window found it, kept for 取り消し */
LOCAL void look_start( void )
{
	INT	i;

	for ( i = 0; i < cf_look_nitem && i < LK_N; i++ ) lk_was[i] = lk_get(cf_look_items[i].look);
	for ( i = 0; i < LK_NPART; i++ ) lk_off[i] = -1;
	lk_unkept = FALSE;
	look_fill();
}

/* All of it at once: what nothing says (初期値), or what there was (取り消し) */
LOCAL void look_all( BOOL dflt )
{
	INT	i;

	for ( i = 0; i < cf_look_nitem && i < LK_N; i++ ) {
		lk_put(cf_look_items[i].look, dflt ? cf_look_items[i].dflt : lk_was[i]);
	}
	look_fill();
}

/* What is set, into the machine's settings: one write for all the lines */
LOCAL void look_keep( void )
{
	TS_UUID	u;
	ID	k;
	SZ	asz = 0;
	UB	*t = NULL;
	INT	len, i, cap = 0, room = 0;
	char	v[16];
	ER	er;

	if ( !lk_unkept ) return;
	lk_unkept = FALSE;
	if ( ui_uuid(SYSDEF_CONF_DEV, &u) < E_OK ) return;
	k = ui_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	if ( k < E_OK ) return;
	/* the settings whole, with room for every line of the look */
	for ( i = 0; i < cf_look_nitem; i++ ) room += (INT)strlen(cf_look_items[i].key) + (INT)sizeof(v) + 2;
	len = ui_key_all(k, 1, room, &t, &cap);
	if ( len < 0 ) {
		ob_cls_obj(k);
		tell("設定した内容が保存できません。");
		return;
	}
	for ( i = 0; i < cf_look_nitem && len >= 0; i++ ) {
		CONST CF_ITEM	*it = &cf_look_items[i];
		INT		n = lk_get(it->look);

		if ( it->look == LK_WASH || it->look == LK_BAR_WASH ) {
			snprintf(v, sizeof(v), "0x%06x", (UINT)n & 0x00FFFFFFU);
		} else {
			snprintf(v, sizeof(v), "%d", n);
		}
		len = cf_put(t, len, cap, it->key, 0, v);
	}
	/* replaced in one change: a cut in the power leaves the old record or the new one */
	er = ( len < 0 ) ? E_LIMIT : ob_rpl_rec(k, 1, t, (SZ)len);
	(void)asz;
	ob_cls_obj(k);
	free(t);
	if ( er < E_OK ) tell("設定した内容が保存できません。");
}

/* A wash chosen: the scheme's colours, or one of the three with a strength that shows */
LOCAL void look_colour( BOOL bar )
{
	INT	c = ui_value(&ui, bar ? P_LK_BAR : P_LK_WASH);
	INT	bit = bar ? 2 : 1, from = lk_get(LK_FROM);
	UINT	str = bar ? LK_BAR_STR : LK_WASH_STR;

	if ( c <= 1 ) {
		lk_put(LK_FROM, from | bit);
		return;
	}
	if ( c > 4 ) c = 4;
	lk_put(bar ? LK_BAR_WASH : LK_WASH, (INT)( bar ? bar_col : wash_col )[c - 2]);
	if ( lk_get(str) <= 0 ) lk_put(str, bar ? BAR_ON : WASH_ON);
	lk_put(LK_FROM, from & ~bit);
}

/*
 * A part of 〈ウィンドウ〉 worked: TRUE when it was one. A volume being
 * dragged has only its box written, not its range, which would move the
 * knob under the hand; a choice has the parts it governs shown again.
 */
LOCAL BOOL look_changed( INT id )
{
	INT	v = ui_value(&ui, id), f[2];

	switch ( id ) {
	case P_LK_OPA:
		v = clamp(v, 0, 90);
		lk_put(LK_OPACITY, 255 - v255_of(v));
		lk_box(id, v, "％");
		return TRUE;
	case P_LK_WASH_STR:
	case P_LK_BAR_STR:
	case P_LK_SHD_DARK:
		v = clamp(v, 0, 100);
		lk_put(( id == P_LK_WASH_STR ) ? LK_WASH_STR : ( id == P_LK_BAR_STR ) ? LK_BAR_STR : LK_SHD_DARK,
		       v255_of(v));
		lk_box(id, v, "％");
		return TRUE;
	case P_LK_ROUND:
	case P_LK_SHD_SIZE:
	case P_LK_BLUR:
		v = clamp(v, 0, 16);
		lk_put(( id == P_LK_ROUND ) ? LK_ROUND : ( id == P_LK_SHD_SIZE ) ? LK_SHD_SIZE : LK_BLUR, v);
		lk_box(id, v, "ドット");
		return TRUE;
	case P_LK_MOTION:
		v = ( clamp(v, 0, 1000) + 25 ) / 50 * 50;
		lk_put(LK_MOTION, v);
		lk_box(id, v, "");
		return TRUE;
	case P_LK_SHD_XY:
		(void)ui_fields(&ui, P_LK_SHD_XY, f, 2);
		lk_put(LK_SHD_DX, clamp(f[0], 0, 16));
		lk_put(LK_SHD_DY, clamp(f[1], 0, 16));
		return TRUE;
	case P_LK_WASH:
	case P_LK_BAR:
		look_colour(id == P_LK_BAR);
		id = ( id == P_LK_BAR ) ? P_LK_BAR_STR : P_LK_WASH_STR;
		lk_vol(id, pct_of(lk_get(( id == P_LK_BAR_STR ) ? LK_BAR_STR : LK_WASH_STR)), 0, 100, "％");
		break;
	case P_LK_ON:		lk_put(LK_LOOK, v != 0);		break;
	case P_LK_WHOLE:	lk_put(LK_OPA_WHOLE, v == 2);		break;
	case P_LK_LIVE:		lk_put(LK_LIVE, v == 1);		break;
	case P_LK_GPU:		lk_put(LK_GPU, v != 0);			break;
	default:		return FALSE;
	}
	look_offs();
	return TRUE;
}

/* ---------------------------------------------------------------- the programs */

/* The words of the next request and the last answer, as long as they are (dtask.h) */
LOCAL DTASK	desk_q;

/* The text of the last answer (DT_TAIL_TEXT), "" when it has none */
#define DESK_TEXT	( (CONST char *)dq_ans_text(&desk_q, DT_TAIL_TEXT) )

/*
 * A request to the desktop (DT_RQ_INSTALL, DT_RQ_REMOVE, DT_RQ_FONT_*,
 * DT_RQ_OPEN, DT_RQ_CLOSE), waited for: what it answered, and the answer
 * itself. flags and text are the request's (text NULL: none), the text
 * and desk_name whole in its tail; with DT_F_APPLIST the text is the
 * link's applist (DT_TAIL_APPLIST).
 */
LOCAL ER desk_req( UINT req, CONST TS_UUID *target, INT recno, UINT flags, CONST char *text, T_DTANS *an )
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

LOCAL ER desk_ask( UINT req, CONST TS_UUID *target, INT recno, T_DTANS *an )
{
	return desk_req(req, target, recno, 0, NULL, an);
}

/* A question with two buttons (panel 11): TRUE for the one that goes ahead */
LOCAL BOOL confirm( CONST char *l1, CONST char *l2, CONST char *yes )
{
	CONST char *l[3];

	l[0] = l1;
	l[1] = l2;
	l[2] = yes;
	return (BOOL)( ui_ask(&ui, PN_POWER, l, 3) == B_POWER );
}

/* Told in two lines, for what is longer than a line of PN_TELL */
LOCAL void tell2( CONST char *l1, CONST char *l2 )
{
	CONST char *l[2];

	l[0] = l1;
	l[1] = l2;
	(void)ui_ask(&ui, PN_TELL2, l, 2);
}

/* Asked in three lines: what is so in two, and the question */
LOCAL BOOL confirm3( CONST char *l1, CONST char *l2, CONST char *l3, CONST char *yes )
{
	CONST char *l[4];

	l[0] = l1;
	l[1] = l2;
	l[2] = l3;
	l[3] = yes;
	return (BOOL)( ui_ask(&ui, PN_ASK3, l, 4) == B_ASK3 );
}

/* ---------------------------------------------------------------- 〈ユーザ管理〉 */

/*
 * The persons' accounts, as the desktop lists them (DT_RQ_ACCOUNT,
 * DT_ACC_LIST): whether the person here is an administrator, then each
 * account with whether it is of the administrators' group, whether it
 * has a session and whether it is the person's own. What is done to them
 * is asked of the desktop, which judges whether the asker may and asks
 * the person in panels of its own; the buttons here are off for one who
 * may not only to say so, not to keep them from it.
 */
typedef struct {
	TS_UUID	u;
	BOOL	admin, in, self;
	char	*name;
} UROW;

#define U_AGAIN_MS	1500		/* the list read again this long after a ログアウト asked */

LOCAL UROW	*urow = NULL;
LOCAL INT	nurow = 0;
LOCAL BOOL	u_admin = FALSE;
LOCAL UD	u_again = 0;		/* when the list is read again, ms; 0 not */

LOCAL void users_free( void )
{
	INT	i;

	for ( i = 0; i < nurow; i++ ) free(urow[i].name);
	free(urow);
	urow = NULL;
	nurow = 0;
}

LOCAL void users_buttons( void )
{
	INT	k = ui_value(&ui, P_USERS) - 1;
	BOOL	sel = (BOOL)( k >= 0 && k < nurow );

	ui_off(&ui, P_U_ADD, !u_admin);
	ui_set_value(&ui, P_U_ADMIN, sel && urow[k].admin);
	ui_off(&ui, P_U_ADMIN, !u_admin || !sel);
	ui_off(&ui, P_U_DEL, !u_admin || !sel || urow[k].self);
	ui_off(&ui, P_U_LOGOUT, !u_admin || !sel || urow[k].self || !urow[k].in);
}

/* One line of the list: "UUID<tab>A<tab>L<tab>S<tab>name"; FALSE when it is not one */
LOCAL BOOL users_line( CONST char *s, size_t len, UROW *r )
{
	char	us[TS_UUID_STRLEN + 1];

	if ( len < TS_UUID_STRLEN + 7 || s[TS_UUID_STRLEN] != '\t' ) return FALSE;
	memcpy(us, s, TS_UUID_STRLEN);
	us[TS_UUID_STRLEN] = 0;
	if ( ui_uuid(us, &r->u) < E_OK ) return FALSE;
	s += TS_UUID_STRLEN + 1;
	r->admin = (BOOL)( s[0] == '1' );
	r->in = (BOOL)( s[2] == '1' );
	r->self = (BOOL)( s[4] == '1' );
	len -= TS_UUID_STRLEN + 7;
	r->name = (char *)malloc(len + 1);
	if ( r->name == NULL ) return FALSE;
	memcpy(r->name, s + 6, len);
	r->name[len] = 0;
	return TRUE;
}

/* The list read again from the desktop and shown, the row chosen kept where it can be */
LOCAL void users_fill( void )
{
	T_DTANS		an;
	TS_UUID		nil;
	CONST char	*t, *e;
	char		**line = NULL, s[96];
	INT		keep = ui_value(&ui, P_USERS), cap = 0, i;
	ER		er;

	memset(&nil, 0, sizeof(nil));
	users_free();
	u_admin = FALSE;
	er = desk_req(DT_RQ_ACCOUNT, &nil, DT_ACC_LIST, 0, NULL, &an);
	t = ( er >= E_OK ) ? DESK_TEXT : "";
	for ( ; t[0] != 0; t = ( *e != 0 ) ? e + 1 : e ) {
		e = strchr(t, '\n');
		if ( e == NULL ) e = t + strlen(t);
		if ( strncmp(t, "admin\t", 6) == 0 ) {
			u_admin = (BOOL)( t[6] == '1' );
			continue;
		}
		if ( nurow >= cap ) {
			INT	nc = ( cap > 0 ) ? cap * 2 : 8;
			UROW	*nr = (UROW *)realloc(urow, sizeof(UROW) * (size_t)nc);

			if ( nr == NULL ) break;
			urow = nr;
			cap = nc;
		}
		if ( users_line(t, (size_t)( e - t ), &urow[nurow]) ) nurow++;
	}
	line = (char **)calloc((size_t)( nurow + 1 ), sizeof(char *));
	for ( i = 0; line != NULL && i < nurow; i++ ) {
		size_t	n = strlen(urow[i].name) + 64;

		line[i] = (char *)malloc(n);
		if ( line[i] != NULL ) {
			snprintf(line[i], n, "%s%s%s%s", urow[i].name, urow[i].admin ? "　（管理者）" : "",
				 urow[i].in ? "　（ログイン中）" : "", urow[i].self ? "　（自分）" : "");
		}
	}
	if ( line != NULL ) {
		(void)ui_names(&ui, P_USERS, (CONST char *const *)line, nurow);
		for ( i = 0; i < nurow; i++ ) free(line[i]);
		free(line);
	}
	ui_set_value(&ui, P_USERS, ( keep >= 1 && keep <= nurow ) ? keep : 0);
	ui_set_text(&ui, P_U_WHY, u_admin ? "" : "ユーザの管理は、管理者の権限のあるユーザだけが行えます。");
	users_buttons();
	snprintf(s, sizeof(s), "sysenv: users %d (administrator %d, %d)\n", (INT)nurow, (INT)u_admin, (INT)er);
	DLOG(APP, (CONST UB *)s);
}

/* A button of 〈ユーザ管理〉 pressed: asked of the desktop, and the list read again */
LOCAL void users_do( INT id )
{
	T_DTANS	an;
	TS_UUID	nil;
	INT	k = ui_value(&ui, P_USERS) - 1, op;
	UINT	flags = 0;
	char	s[80];
	ER	er;

	memset(&nil, 0, sizeof(nil));
	if ( id != P_U_ADD && ( k < 0 || k >= nurow ) ) return;
	switch ( id ) {
	case P_U_ADD:		op = DT_ACC_MAKE;	break;
	case P_U_ADMIN:		op = DT_ACC_ADMIN;
		if ( ui_value(&ui, P_U_ADMIN) == 0 ) flags = DT_F_ACC_OFF;
		break;
	case P_U_DEL:		op = DT_ACC_DROP;	break;
	default:		op = DT_ACC_LOGOUT;	break;
	}
	er = desk_req(DT_RQ_ACCOUNT, ( id == P_U_ADD ) ? &nil : &urow[k].u, op, flags, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: users: %d asked (%d)\n", (INT)op, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) tell("ユーザの管理は、管理者の権限のあるユーザだけが行えます。");
	users_fill();
	if ( op == DT_ACC_LOGOUT && er >= E_OK ) u_again = ui_now() + U_AGAIN_MS;	/* logged out by the desktop's loop */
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

LOCAL void prog_detail( void )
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

LOCAL void prog_delete( void )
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
LOCAL void prog_drop( CONST T_OBDROP *d )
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

/* ---------------------------------------------------------------- 〈書体〉 */

/*
 * The faces of the 書体箱 (design 10.3). A face object is one whose data
 * record is a font file: OpenType, TrueType, or a collection of them
 * (ttcf) whose faces are counted from 0. What each face is registered
 * as -- 詳細名, used or not, the family documents name it by, its class,
 * its attributes, its base family -- is the JSON of the object's
 * resource DT_FONT_RES, over the defaults the system's own face objects
 * carry in their metadata (tessronos.font.faces); a face neither names
 * is as its file says.
 * The list shows one line a face. Whatever changes the box or what a
 * face is registered as is asked of the desktop (DT_RQ_FONT_*), which
 * opens the faces and draws with them.
 *
 * What a face's file says is read here from the file itself, a table
 * at a time: its names (the 'name' table), the letters it has ('cmap'),
 * whether it is bold or italic ('OS/2', 'head'), whether its letters
 * differ in width ('post') and whether it has forms for vertical writing
 * ('vert' of 'GSUB').
 */
#define FNAME_MAX	64

typedef struct {
	char	name[FNAME_MAX];	/* 詳細名 */
	BOOL	use;
	char	family[FNAME_MAX];
	UINT	cls, attr;		/* FN_FA_* bits, as fn.h numbers them */
	char	base[FNAME_MAX];
} FSET;

/* the attributes, as include/ts/fn.h numbers them */
#define FA_BOLD		0x0001
#define FA_ITALIC	0x0002
#define FA_BAG		0x0004
#define FA_SHADOW	0x0008
#define FA_PROP		0x0010
#define FA_VERT		0x0020
#define FA_LOOK		0x000F
#define CLS_SERIF	0x6000U

typedef struct {
	TS_UUID	obj;
	INT	index;
	FSET	s;
} FROW;

LOCAL FROW	*frow = NULL;		/* a line for each face of the box, as many as there are */
LOCAL INT	nfrow;

/* ------------------------------------------------ a face's file, read as it is */

#define SF_TABLES	48

typedef struct {
	ID	key;
	INT	rec;			/* the record that is the file */
	INT	nface;
	INT	ntab;
	UW	tag[SF_TABLES], off[SF_TABLES], len[SF_TABLES];
	UD	size;			/* bytes of the whole object */
} SFNT;

LOCAL UW be16( CONST UB *p )
{
	return ( (UW)p[0] << 8 ) | p[1];
}

LOCAL UW be32( CONST UB *p )
{
	return ( (UW)p[0] << 24 ) | ( (UW)p[1] << 16 ) | ( (UW)p[2] << 8 ) | p[3];
}

#define TAG(a, b, c, d)	( ( (UW)(a) << 24 ) | ( (UW)(b) << 16 ) | ( (UW)(c) << 8 ) | (UW)(d) )

LOCAL BOOL sf_read( SFNT *sf, UW off, void *buf, SZ n )
{
	SZ	asz = 0;

	return (BOOL)( ob_rea_rec(sf->key, sf->rec, (D)off, buf, n, &asz) >= E_OK && asz == n );
}

LOCAL BOOL sf_magic( UW m )
{
	return (BOOL)( m == 0x00010000U || m == TAG('O', 'T', 'T', 'O') || m == TAG('t', 'r', 'u', 'e')
		    || m == TAG('t', 't', 'c', 'f') );
}

LOCAL void sf_close( SFNT *sf )
{
	if ( sf->key > 0 ) ob_cls_obj(sf->key);
	sf->key = 0;
}

/* Face 'index' of an object's font file: E_OK, its tables known */
LOCAL ER sf_open( CONST TS_UUID *u, INT index, SFNT *sf )
{
	T_OBREC	rec[16];
	T_OBREF	r;
	UB	h[16], d[16];
	INT	cnt = 0, i;
	UW	dir = 0;

	memset(sf, 0, sizeof(*sf));
	sf->rec = -1;
	if ( ob_ref_obj(u, &r) >= E_OK ) sf->size = r.size;
	sf->key = ob_opn_obj(u, OB_OP_R);
	if ( sf->key <= 0 ) {
		sf->key = 0;
		return E_NOEXS;
	}
	if ( ob_lst_rec(sf->key, rec, 16, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 16 && sf->rec < 0; i++ ) {
			if ( rec[i].rt == OB_RT_FONT ) sf->rec = rec[i].recno;
		}
		for ( i = 0; i < cnt && i < 16 && sf->rec < 0; i++ ) {
			sf->rec = rec[i].recno;
			if ( !sf_read(sf, 0, h, 4) || !sf_magic(be32(h)) ) sf->rec = -1;
		}
	}
	if ( sf->rec < 0 || !sf_read(sf, 0, h, 16) || !sf_magic(be32(h)) ) {
		sf_close(sf);
		return E_OBJ;
	}
	sf->nface = 1;
	if ( be32(h) == TAG('t', 't', 'c', 'f') ) {
		sf->nface = (INT)be32(h + 8);
		if ( sf->nface < 1 ) sf->nface = 1;
		if ( index >= sf->nface || !sf_read(sf, 12 + 4 * (UW)index, d, 4) ) {
			sf_close(sf);
			return E_PAR;
		}
		dir = be32(d);
	} else if ( index != 0 ) {
		sf_close(sf);
		return E_PAR;
	}
	if ( !sf_read(sf, dir, d, 12) ) {
		sf_close(sf);
		return E_OBJ;
	}
	sf->ntab = (INT)be16(d + 4);
	if ( sf->ntab > SF_TABLES ) sf->ntab = SF_TABLES;
	for ( i = 0; i < sf->ntab; i++ ) {
		if ( !sf_read(sf, dir + 12 + 16 * (UW)i, d, 16) ) break;
		sf->tag[i] = be32(d);
		sf->off[i] = be32(d + 8);
		sf->len[i] = be32(d + 12);
	}
	sf->ntab = i;
	return E_OK;
}

/* A table of the face read whole (at most max bytes); NULL when it has none. The caller frees it */
LOCAL UB *sf_table( SFNT *sf, UW tag, UW max, UW *p_len )
{
	INT	i;
	UB	*b;
	UW	n;

	for ( i = 0; i < sf->ntab && sf->tag[i] != tag; i++ ) ;
	if ( i == sf->ntab || sf->len[i] == 0 ) return NULL;
	n = ( sf->len[i] < max ) ? sf->len[i] : max;
	b = malloc(n);
	if ( b == NULL ) return NULL;
	if ( !sf_read(sf, sf->off[i], b, n) ) {
		free(b);
		return NULL;
	}
	*p_len = n;
	return b;
}

/* UTF-16 written high byte first, as UTF-8 */
LOCAL void utf16_to8( CONST UB *s, UW n, char *out, INT max )
{
	INT	k = 0;
	UW	i;

	for ( i = 0; i + 1 < n && k < max - 4; i += 2 ) {
		UW	c = be16(s + i);

		if ( c >= 0xD800 && c < 0xDC00 && i + 3 < n ) {
			UW	lo = be16(s + i + 2);

			if ( lo >= 0xDC00 && lo < 0xE000 ) {
				c = 0x10000 + ( ( c - 0xD800 ) << 10 ) + ( lo - 0xDC00 );
				i += 2;
			}
		}
		if ( c < 0x20 ) continue;
		if ( c < 0x80 ) {
			out[k++] = (char)c;
		} else if ( c < 0x800 ) {
			out[k++] = (char)( 0xC0 | ( c >> 6 ) );
			out[k++] = (char)( 0x80 | ( c & 0x3F ) );
		} else if ( c < 0x10000 ) {
			out[k++] = (char)( 0xE0 | ( c >> 12 ) );
			out[k++] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
			out[k++] = (char)( 0x80 | ( c & 0x3F ) );
		} else {
			out[k++] = (char)( 0xF0 | ( c >> 18 ) );
			out[k++] = (char)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
			out[k++] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
			out[k++] = (char)( 0x80 | ( c & 0x3F ) );
		}
	}
	out[k] = 0;
}

/*
 * One of the face's names (the 'name' table's nameID): Japanese when it
 * has it in Japanese, else English, else in whatever it has; "" none.
 */
LOCAL void sf_name( CONST UB *nt, UW len, UW id, BOOL japanese, char *out, INT max )
{
	UW	n, so, i, best = 0xFFFF;
	INT	rank = 0;

	out[0] = 0;
	if ( nt == NULL || len < 6 ) return;
	n = be16(nt + 2);
	so = be16(nt + 4);
	for ( i = 0; i < n && 6 + 12 * i + 12 <= len; i++ ) {
		CONST UB *r = nt + 6 + 12 * i;
		UW	pl = be16(r), en = be16(r + 2), lang = be16(r + 4);
		INT	k = 0;

		if ( be16(r + 6) != id ) continue;
		if ( pl == 3 && ( en == 1 || en == 10 ) ) {
			k = ( japanese && lang == 0x0411 ) ? 4 : ( lang == 0x0409 ) ? 3 : 2;
		} else if ( pl == 0 ) {
			k = 2;
		} else if ( pl == 1 && en == 0 ) {
			k = 1;
		}
		if ( k > rank ) {
			rank = k;
			best = i;
		}
	}
	if ( rank == 0 ) return;
	{
		CONST UB *r = nt + 6 + 12 * best;
		UW	l = be16(r + 8), o = so + be16(r + 10);

		if ( o + l > len ) return;
		if ( rank == 1 ) {
			INT	k;

			for ( k = 0; k < (INT)l && k < max - 1; k++ ) out[k] = ( nt[o + k] < 0x80 ) ? (char)nt[o + k] : '?';
			out[k] = 0;
		} else {
			utf16_to8(nt + o, l, out, max);
		}
	}
}

/* What the face's data says of it */
typedef struct {
	char	family[FNAME_MAX];	/* its family (16, else 1) */
	char	full[FNAME_MAX];	/* its full name (4) */
	UINT	attr;			/* FA_BOLD FA_ITALIC FA_PROP FA_VERT as the data says */
	UINT	cls;			/* a class guessed from what it says of its kind */
	UW	lo, hi;			/* the codes it has letters for */
	UW	count;
} SFINFO;

/* The codes a cmap subtable maps (format 4 or 12) */
LOCAL void cmap_range( CONST UB *t, UW len, SFINFO *si )
{
	UW	n, i, best = 0, fmt = 0, sub;
	INT	rank = 0;

	if ( len < 4 ) return;
	n = be16(t + 2);
	for ( i = 0; i < n && 4 + 8 * i + 8 <= len; i++ ) {
		UW	pl = be16(t + 4 + 8 * i), en = be16(t + 6 + 8 * i), o = be32(t + 8 + 8 * i);
		INT	k = 0;

		if ( o + 4 > len ) continue;
		if ( ( pl == 3 && en == 10 ) || ( pl == 0 && ( en == 4 || en == 6 ) ) ) k = 3;
		else if ( ( pl == 3 && en == 1 ) || pl == 0 ) k = 2;
		if ( k > rank && ( be16(t + o) == 4 || be16(t + o) == 12 ) ) {
			rank = k;
			best = o;
		}
	}
	if ( rank == 0 ) return;
	sub = best;
	fmt = be16(t + sub);
	si->lo = 0xFFFFFFFFU;
	if ( fmt == 12 && sub + 16 <= len ) {
		UW	ng = be32(t + sub + 12);

		for ( i = 0; i < ng && sub + 16 + 12 * i + 12 <= len; i++ ) {
			UW	a = be32(t + sub + 16 + 12 * i), b = be32(t + sub + 20 + 12 * i);

			if ( b < a ) continue;
			if ( a < si->lo ) si->lo = a;
			if ( b > si->hi ) si->hi = b;
			si->count += b - a + 1;
		}
	} else if ( fmt == 4 && sub + 14 <= len ) {
		UW	seg = be16(t + sub + 6) / 2;

		for ( i = 0; i < seg; i++ ) {
			UW	eo = sub + 14 + 2 * i, so = sub + 16 + 2 * seg + 2 * i;
			UW	a, b;

			if ( so + 2 > len ) break;
			a = be16(t + so);
			b = be16(t + eo);
			if ( a == 0xFFFF || b < a ) continue;
			if ( a < si->lo ) si->lo = a;
			if ( b > si->hi ) si->hi = b;
			si->count += b - a + 1;
		}
	}
	if ( si->count == 0 ) si->lo = 0;
}

/* Whether the face's substitutions have the vertical forms ('vert' or 'vrt2') */
LOCAL BOOL has_vert( CONST UB *g, UW len )
{
	UW	fl, n, i;

	if ( g == NULL || len < 10 ) return FALSE;
	fl = be16(g + 6);
	if ( fl + 2 > len ) return FALSE;
	n = be16(g + fl);
	for ( i = 0; i < n && fl + 2 + 6 * i + 6 <= len; i++ ) {
		UW	t = be32(g + fl + 2 + 6 * i);

		if ( t == TAG('v', 'e', 'r', 't') || t == TAG('v', 'r', 't', '2') ) return TRUE;
	}
	return FALSE;
}

LOCAL void sf_info( SFNT *sf, SFINFO *si )
{
	UB	*t;
	UW	len = 0;

	memset(si, 0, sizeof(*si));
	t = sf_table(sf, TAG('n', 'a', 'm', 'e'), 256 * 1024, &len);
	if ( t != NULL ) {
		sf_name(t, len, 16, FALSE, si->family, sizeof(si->family));
		if ( si->family[0] == 0 ) sf_name(t, len, 1, FALSE, si->family, sizeof(si->family));
		sf_name(t, len, 4, TRUE, si->full, sizeof(si->full));
		free(t);
	}
	if ( si->full[0] == 0 ) snprintf(si->full, sizeof(si->full), "%s", si->family);
	t = sf_table(sf, TAG('c', 'm', 'a', 'p'), 4 * 1024 * 1024, &len);
	if ( t != NULL ) {
		cmap_range(t, len, si);
		free(t);
	}
	si->attr = FA_PROP;
	t = sf_table(sf, TAG('O', 'S', '/', '2'), 96, &len);
	if ( t != NULL ) {
		if ( len >= 64 ) {
			UW	sel = be16(t + 62), fam = be16(t + 30) >> 8;

			if ( ( sel & 0x01 ) != 0 ) si->attr |= FA_ITALIC;
			if ( ( sel & 0x20 ) != 0 || be16(t + 4) >= 600 ) si->attr |= FA_BOLD;
			/* the kind it says it is: the serif kinds, the sans, the script */
			if ( ( fam >= 1 && fam <= 5 ) || fam == 7 ) si->cls = CLS_SERIF | 0x1000U;
			else if ( fam == 8 ) si->cls = 0x0040U;
			else if ( fam == 10 ) si->cls = 0x0100U;
			if ( len >= 82 && ( be32(t + 78) & ( 1U << 17 ) ) != 0 && si->cls != 0 ) si->cls |= 0x0010U;
		}
		free(t);
	}
	t = sf_table(sf, TAG('p', 'o', 's', 't'), 16, &len);
	if ( t != NULL ) {
		if ( len >= 16 && be32(t + 12) != 0 ) si->attr &= ~FA_PROP;
		free(t);
	}
	t = sf_table(sf, TAG('G', 'S', 'U', 'B'), 64 * 1024, &len);
	if ( t != NULL ) {
		if ( has_vert(t, len) ) si->attr |= FA_VERT;
		free(t);
	}
}

/* ------------------------------------------------ the settings, as the resource keeps them */

LOCAL UINT hex4( CONST char *s )
{
	UINT	v = 0;
	INT	i;

	for ( i = 0; s[i] != 0 && i < 8; i++ ) {
		char	c = s[i];

		if ( c >= '0' && c <= '9' )      v = ( v << 4 ) | (UINT)( c - '0' );
		else if ( c >= 'a' && c <= 'f' ) v = ( v << 4 ) | (UINT)( c - 'a' + 10 );
		else if ( c >= 'A' && c <= 'F' ) v = ( v << 4 ) | (UINT)( c - 'A' + 10 );
		else if ( c == 'x' || c == 'X' ) v = 0;
		else if ( c != ' ' ) return 0x10000U;	/* not a number */
	}
	return v;
}

/*
 * A resource of an object read whole, however long, into a buffer of its
 * own (free it): read from its start into twice the room while it fills
 * the room. Its length, or an error.
 */
LOCAL INT res_all( ID key, CONST char *name, UB **p_buf )
{
	SZ	room = 4096, asz;
	UB	*b;
	ER	er;

	for ( ;; ) {
		b = (UB *)malloc((size_t)room + 1);
		if ( b == NULL ) {
			*p_buf = NULL;
			return E_NOMEM;
		}
		asz = 0;
		er = ob_rea_res(key, (CONST UB *)name, 0, b, room, &asz);
		if ( er < E_OK || asz < room ) break;
		free(b);
		room *= 2;
	}
	if ( er < E_OK ) {
		free(b);
		*p_buf = NULL;
		return (INT)er;
	}
	b[asz] = 0;
	*p_buf = b;
	return (INT)asz;
}

/* A string member put over f's, when the JSON object has it and it is not empty */
LOCAL void fstr_over( CONST T_JSON *o, CONST char *name, char *to, INT max )
{
	char	t[FNAME_MAX];

	if ( js_get_str(o, name, (UB *)t, sizeof(t)) > 0 ) snprintf(to, (size_t)max, "%s", t);
}

/*
 * Each face of a JSON array put over the settings the arrays have for
 * its index, a face not there yet added (used unless it says not): the
 * arrays grow as they need to.
 */
LOCAL void faces_over( CONST T_JSON *list, FSET **p_fs, INT **p_idx, INT *p_n, INT *p_cap )
{
	T_JSON	it, v;
	char	h[16];
	INT	index, k;

	for ( it.s = NULL; js_next(list, &it); ) {
		FSET	*f;

		index = (INT)js_get_num(&it, "index", 0);
		if ( index < 0 || index >= 64 ) continue;
		for ( k = 0; k < *p_n && (*p_idx)[k] != index; k++ ) ;
		if ( k == *p_n ) {
			if ( *p_n == *p_cap ) {
				INT	nc = ( *p_cap > 0 ) ? *p_cap * 2 : 8;
				FSET	*nf = (FSET *)realloc(*p_fs, sizeof(FSET) * (size_t)nc);
				INT	*ni;

				if ( nf == NULL ) return;
				*p_fs = nf;
				ni = (INT *)realloc(*p_idx, sizeof(INT) * (size_t)nc);
				if ( ni == NULL ) return;
				*p_idx = ni;
				*p_cap = nc;
			}
			memset(&(*p_fs)[k], 0, sizeof(FSET));
			(*p_fs)[k].use = TRUE;
			(*p_idx)[k] = index;
			(*p_n)++;
		}
		f = &(*p_fs)[k];
		if ( js_get(&it, "use", &v) >= E_OK ) f->use = js_bool(&v, f->use);
		fstr_over(&it, "name", f->name, sizeof(f->name));
		fstr_over(&it, "family", f->family, sizeof(f->family));
		fstr_over(&it, "base", f->base, sizeof(f->base));
		if ( js_get_str(&it, "class", (UB *)h, sizeof(h)) > 0 ) f->cls = hex4(h) & 0xFFFFU;
		if ( js_get_str(&it, "attr", (UB *)h, sizeof(h)) > 0 ) f->attr = hex4(h) & 0xFFFFU;
	}
}

/*
 * The faces an object's settings name, every one, in arrays of their own
 * (free them): the defaults of its metadata (tessronos.font.faces), what
 * its resource DT_FONT_RES says over them, member by member -- a member
 * the resource leaves out or gives empty keeps the metadata's. How many.
 */
LOCAL INT faces_all( CONST TS_UUID *u, FSET **p_fs, INT **p_idx )
{
	UB		*raw = NULL;
	T_JSON		root, list;
	ID		key;
	SZ		asz = 0;
	INT		n = 0, cap = 0, len;

	*p_fs = NULL;
	*p_idx = NULL;
	key = ob_opn_obj(u, OB_OP_R);
	if ( key > 0 ) {
		if ( ob_get_atv(key, (CONST UB *)DT_FONT_META, NULL, 0, &asz) >= E_OK && asz > 0
		  && ( raw = (UB *)malloc((size_t)asz + 1) ) != NULL ) {
			if ( ob_get_atv(key, (CONST UB *)DT_FONT_META, raw, asz, &asz) >= E_OK
			  && js_parse(raw, (INT)asz, &list) >= E_OK ) {
				faces_over(&list, p_fs, p_idx, &n, &cap);
			}
			free(raw);
			raw = NULL;
		}
		len = res_all(key, DT_FONT_RES, &raw);
		if ( len > 0 && js_parse(raw, len, &root) >= E_OK && js_get(&root, "faces", &list) >= E_OK ) {
			faces_over(&list, p_fs, p_idx, &n, &cap);
		}
		free(raw);
		ob_cls_obj(key);
	}
	if ( *p_fs == NULL ) *p_fs = (FSET *)calloc(1, sizeof(FSET));
	if ( *p_idx == NULL ) *p_idx = (INT *)calloc(1, sizeof(INT));
	if ( *p_fs == NULL || *p_idx == NULL ) {
		free(*p_fs);
		free(*p_idx);
		*p_fs = NULL;
		*p_idx = NULL;
		return 0;
	}
	return n;
}

/*
 * What the object's settings say of its faces, every one of them, into
 * fs and idx of room for max (max 0: only how many). How many there are.
 */
LOCAL INT faces_said( CONST TS_UUID *u, FSET *fs, INT *idx, INT max )
{
	FSET	*all;
	INT	*ix, n, k;

	n = faces_all(u, &all, &ix);
	for ( k = 0; k < n && k < max; k++ ) {
		fs[k] = all[k];
		idx[k] = ix[k];
	}
	free(all);
	free(ix);
	return n;
}

/* Whether an object has settings of its own (a face saved, 書体を保存する) */
LOCAL BOOL has_settings( CONST TS_UUID *u )
{
	return (BOOL)( faces_said(u, NULL, NULL, 0) > 0 );
}

/* A string into JSON, in its quotes */
LOCAL void js_put_str( char *b, INT max, CONST char *s )
{
	INT	k = (INT)strlen(b);

	if ( k < max - 1 ) b[k++] = '"';
	for ( ; *s != 0 && k < max - 3; s++ ) {
		if ( *s == '"' || *s == '\\' ) b[k++] = '\\';
		if ( (UB)*s >= 0x20 ) b[k++] = *s;
	}
	if ( k < max - 1 ) b[k++] = '"';
	b[k] = 0;
}

/*
 * One face's settings as DT_RQ_FONT_REG and DT_RQ_FONT_SET take them:
 * three names of FNAME_MAX, each escaped twice as long at most, and the
 * words around them
 */
#define FSET_JSON_MAX	( 3 * 2 * FNAME_MAX + 128 )

LOCAL void fset_json( CONST FSET *f, char *b, INT max )
{
	char	t[64];

	snprintf(b, max, "{\"name\":");
	js_put_str(b, max, f->name);
	snprintf(t, sizeof(t), ",\"use\":%s,\"family\":", f->use ? "true" : "false");
	strncat(b, t, max - strlen(b) - 1);
	js_put_str(b, max, f->family);
	snprintf(t, sizeof(t), ",\"class\":\"%04x\",\"attr\":\"%04x\",\"base\":", f->cls & 0xFFFFU, f->attr & 0xFFFFU);
	strncat(b, t, max - strlen(b) - 1);
	js_put_str(b, max, f->base);
	strncat(b, "}", max - strlen(b) - 1);
}

/*
 * A face's settings: as its object's resource says, the rest as its file
 * says -- its full name for 詳細名, its family, the class its kind
 * suggests, its looks.
 */
LOCAL void fset_of( CONST SFINFO *si, CONST FSET *said, FSET *f )
{
	if ( said != NULL ) {
		*f = *said;
	} else {
		memset(f, 0, sizeof(*f));
		f->use = TRUE;
		f->cls = si->cls;
		f->attr = si->attr;
	}
	if ( f->name[0] == 0 ) snprintf(f->name, sizeof(f->name), "%s", si->full);
	if ( f->family[0] == 0 ) snprintf(f->family, sizeof(f->family), "%s", si->family);
	/* what the data says is the data's */
	f->attr = ( f->attr & ~( FA_PROP | FA_VERT ) ) | ( si->attr & ( FA_PROP | FA_VERT ) );
}

/* ------------------------------------------------ the list */

LOCAL BOOL same_obj( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( memcmp(a, b, sizeof(*a)) == 0 );
}

LOCAL void fill_fonts( void )
{
	TS_UUID		*ids;
	NAME64		*nm;
	FSET		*said;
	INT		*idx, n, i, k, ns, cap = 0;
	char		**line = NULL;
	SFNT		sf;
	SFINFO		si;

	/* a line for every face of every object of the box, however many */
	n = box_links(SYSDEF_FONT_BOX, &ids, &nm);
	nfrow = 0;
	for ( i = 0; i < n; i++ ) {
		ns = faces_all(&ids[i], &said, &idx);
		if ( nfrow + ( ( ns > 0 ) ? ns : 1 ) > cap ) {
			INT	nc = ( cap > 0 ) ? cap * 2 : 32;
			FROW	*nf;
			char	**nl;

			while ( nc < nfrow + ( ( ns > 0 ) ? ns : 1 ) ) nc *= 2;
			nf = (FROW *)realloc(frow, sizeof(FROW) * (size_t)nc);
			if ( nf != NULL ) frow = nf;
			nl = (char **)realloc(line, sizeof(char *) * (size_t)nc);
			if ( nl != NULL ) line = nl;
			if ( nf == NULL || nl == NULL ) {
				free(said);
				free(idx);
				break;
			}
			cap = nc;
		}
		for ( k = 0; k < ( ( ns > 0 ) ? ns : 1 ); k++ ) {
			INT	index = ( ns > 0 ) ? idx[k] : 0;
			FROW	*r = &frow[nfrow];

			memset(&si, 0, sizeof(si));
			if ( sf_open(&ids[i], index, &sf) >= E_OK ) {
				sf_info(&sf, &si);
				sf_close(&sf);
			}
			if ( si.full[0] == 0 ) snprintf(si.full, sizeof(si.full), "%s", nm[i]);
			r->obj = ids[i];
			r->index = index;
			fset_of(&si, ( ns > 0 ) ? &said[k] : NULL, &r->s);
			line[nfrow] = (char *)malloc(FNAME_MAX + 24);
			if ( line[nfrow] == NULL ) break;
			snprintf(line[nfrow], FNAME_MAX + 24, "%s\t%s", r->s.name,
				 r->s.use ? "使用する" : "使用しない");
			nfrow++;
		}
		free(said);
		free(idx);
	}
	ui_names(&ui, P_FONTS, (CONST char *const *)line, nfrow);
	for ( i = 0; i < nfrow; i++ ) free(line[i]);
	free(line);
	ui_set_value(&ui, P_FONTS, 0);
	ui_set_value(&ui, P_FONT_USE, 0);
	ui_off(&ui, P_FONT_USE, TRUE);
	{
		char	s[48];

		snprintf(s, sizeof(s), "sysenv: fonts %d\n", nfrow);
		DLOG(APP, (CONST UB *)s);
	}
	free(ids);
	free(nm);
}

/* A line of the list chosen: whether it is used shows */
LOCAL void font_chosen( void )
{
	INT	k = ui_value(&ui, P_FONTS) - 1;

	if ( k < 0 || k >= nfrow ) {
		ui_off(&ui, P_FONT_USE, TRUE);
		return;
	}
	ui_off(&ui, P_FONT_USE, FALSE);
	ui_set_value(&ui, P_FONT_USE, frow[k].s.use ? 1 : 2);
}

/* 使用する／使用しない: taken at once */
LOCAL void font_use( void )
{
	INT	k = ui_value(&ui, P_FONTS) - 1, keep = k + 1;
	BOOL	on = ( ui_value(&ui, P_FONT_USE) != 2 );
	T_DTANS	an;
	char	s[128];
	ER	er;

	if ( k < 0 || k >= nfrow || on == frow[k].s.use ) return;
	er = desk_req(DT_RQ_FONT_USE, &frow[k].obj, frow[k].index, on ? 0 : DT_F_FONT_OFF, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: font use %s %d (%d)\n", frow[k].s.name, (INT)on, (INT)er);
	fill_fonts();
	ui_set_value(&ui, P_FONTS, keep);
	font_chosen();
	DLOG(APP, (CONST UB *)s);		/* told once the list shows it */
	if ( er == E_RONLY ) {
		tell("システムが使う書体は、使用しないにできません。");
	} else if ( er < E_OK ) {
		tell("書体の設定を変更できませんでした。");
	}
}

/* The line chosen, or -1 told why there is none */
LOCAL INT font_pick( CONST char *what )
{
	INT	k = ui_value(&ui, P_FONTS) - 1;

	if ( ui_sheet(&ui) != S_FONT || k < 0 || k >= nfrow ) {
		tell(what);
		return -1;
	}
	return k;
}

/* 保存: the face's object copied as a real object, where the desktop asks */
LOCAL void font_save( void )
{
	INT	k = font_pick("保存する書体を選んでください。");
	T_DTANS	an;
	char	s[96];
	ER	er;

	if ( k < 0 ) return;
	er = desk_req(DT_RQ_FONT_SAVE, &frow[k].obj, frow[k].index, 0, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: font save %d\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er < E_OK && er != E_ABORT ) {
		tell("書体を保存できませんでした。");
	}
}

/* 削除: the face's object taken out of the 書体箱 and deleted */
LOCAL void font_delete( void )
{
	INT	k = font_pick("削除する書体を選んでください。"), i, others = 0;
	CONST char *l[2];
	char	l1[128], l2[128], s[128];
	T_DTANS	an;
	ER	er;

	if ( k < 0 ) return;
	for ( i = 0; i < nfrow; i++ ) {
		if ( i != k && same_obj(&frow[i].obj, &frow[k].obj) ) others++;
	}
	snprintf(l1, sizeof(l1), "〈%s〉を削除します。", frow[k].s.name);
	if ( others > 0 ) {
		snprintf(l2, sizeof(l2), "同じ実身の書体（ほかに%d書体）も削除されます。", others);
	} else {
		snprintf(l2, sizeof(l2), "保存していない書体は、元に戻せません。");
	}
	l[0] = l1;
	l[1] = l2;
	if ( ui_ask(&ui, PN_FONT_DEL, l, 2) != B_FONT_DEL ) return;
	er = desk_req(DT_RQ_FONT_DEL, &frow[k].obj, 0, 0, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: font delete %s (%d)\n", frow[k].s.name, (INT)er);
	fill_fonts();
	DLOG(APP, (CONST UB *)s);		/* told once the list shows it */
	if ( er == E_RONLY ) {
		tell("システムが使う書体は削除できません。");
	} else if ( er == E_OACV ) {
		tell("書体を削除する権限がありません。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("書体を削除できませんでした。");
	}
}

/* ------------------------------------------------ フォント設定 */

/*
 * A window of its own, a normal one, with the face object's faces: what
 * the file is and what each face is registered as, worked with the
 * panel's parts. Opened from 詳細情報 for a face of the box, or for a
 * font file dropped on the list, which closing it registers when asked.
 * 見本表示 and 注釈表示 put a document of the face's letters and of what
 * its file says of itself in a window of the text editor; the documents
 * are the window's, deleted when it closes.
 */
#define FS_FACES	1
#define FS_SIZE		2
#define FS_RANGE	3
#define FS_SAMPLE	4
#define FS_NOTE		5
#define FS_NAME		6
#define FS_USE		7
#define FS_BOLD		8
#define FS_ITALIC	9
#define FS_BAG		10
#define FS_SHADOW	11
#define FS_PROP		12
#define FS_VERT		13
#define FS_DETAIL	14
#define FS_HEX		15
#define FS_FAMS		16
#define FS_FAMDET	17
#define FS_UNIFY	18

/* ファミリ: the panel of the family and the base */
#define FD_NAME		1
#define FD_CLASS	2
#define FD_LIST		3
#define FD_BNAME	4
#define FD_BCLASS	5
#define FD_BLIST	6
#define FD_SET		8


typedef struct {
	BOOL	open;
	UI	w;
	BOOL	reg;			/* a file dropped, to be registered */
	TS_UUID	obj;
	INT	nface, cur;
	/* a set for each face of the file, as many as it has */
	FSET	*f, *was;
	char	(*full)[FNAME_MAX];
	UW	*lo, *hi, *count;
	UD	size;
	BOOL	sample, note;		/* the documents shown */
	TS_UUID	sample_obj, note_obj;
	BOOL	*tried;			/* faces opened to be looked at */
	char	(*fam)[FNAME_MAX];	/* the families there are, as many */
	UINT	*fam_cls;
	INT	nfam;
} FSWIN;

LOCAL FSWIN	fsw;

/* The face set window's arrays let go */
LOCAL void fsw_free( void )
{
	free(fsw.f);
	free(fsw.was);
	free(fsw.full);
	free(fsw.lo);
	free(fsw.hi);
	free(fsw.count);
	free(fsw.tried);
	free(fsw.fam);
	free(fsw.fam_cls);
	fsw.f = fsw.was = NULL;
	fsw.full = NULL;
	fsw.lo = fsw.hi = fsw.count = NULL;
	fsw.tried = NULL;
	fsw.fam = NULL;
	fsw.fam_cls = NULL;
	fsw.nfam = 0;
}

/* The families there are: those of the box's faces, and the face's own, however many */
LOCAL void fam_collect( void )
{
	INT	i, k;

	free(fsw.fam);
	free(fsw.fam_cls);
	fsw.nfam = 0;
	fsw.fam = malloc(sizeof(*fsw.fam) * (size_t)( nfrow + 1 ));
	fsw.fam_cls = (UINT *)malloc(sizeof(UINT) * (size_t)( nfrow + 1 ));
	if ( fsw.fam == NULL || fsw.fam_cls == NULL ) return;
	for ( i = -1; i < nfrow; i++ ) {
		CONST char *nm = ( i < 0 ) ? fsw.f[fsw.cur].family : frow[i].s.family;
		UINT	cls = ( i < 0 ) ? fsw.f[fsw.cur].cls : frow[i].s.cls;

		if ( nm[0] == 0 ) continue;
		for ( k = 0; k < fsw.nfam && strcmp(fsw.fam[k], nm) != 0; k++ ) ;
		if ( k < fsw.nfam ) continue;
		snprintf(fsw.fam[fsw.nfam], FNAME_MAX, "%s", nm);
		fsw.fam_cls[fsw.nfam] = cls;
		fsw.nfam++;
	}
}

/* The list of families, the face's chosen */
LOCAL void fam_show( UI *u, INT num, CONST char *now )
{
	char		(*line)[FNAME_MAX + 16];
	CONST char	**lp;
	INT		k, cur = 0;

	line = malloc(sizeof(*line) * (size_t)( fsw.nfam + 1 ));
	lp = (CONST char **)malloc(sizeof(char *) * (size_t)( fsw.nfam + 1 ));
	if ( line == NULL || lp == NULL ) {
		free(line);
		free((void *)lp);
		return;
	}
	for ( k = 0; k < fsw.nfam; k++ ) {
		snprintf(line[k], sizeof(line[k]), "%s\t%04X", fsw.fam[k], fsw.fam_cls[k] & 0xFFFFU);
		lp[k] = line[k];
		if ( strcmp(fsw.fam[k], now) == 0 ) cur = k + 1;
	}
	ui_names(u, num, lp, fsw.nfam);
	ui_set_value(u, num, cur);
	free(line);
	free((void *)lp);
}

LOCAL void fs_attr_show( void )
{
	FSET	*f = &fsw.f[fsw.cur];
	char	h[8];

	ui_set_value(&fsw.w, FS_BOLD, ( f->attr & FA_BOLD ) != 0);
	ui_set_value(&fsw.w, FS_ITALIC, ( f->attr & FA_ITALIC ) != 0);
	ui_set_value(&fsw.w, FS_BAG, ( f->attr & FA_BAG ) != 0);
	ui_set_value(&fsw.w, FS_SHADOW, ( f->attr & FA_SHADOW ) != 0);
	ui_set_value(&fsw.w, FS_PROP, ( f->attr & FA_PROP ) != 0);
	ui_set_value(&fsw.w, FS_VERT, ( f->attr & FA_VERT ) != 0);
	snprintf(h, sizeof(h), "%04X", f->attr & 0xFFFFU);
	ui_set_text(&fsw.w, FS_HEX, h);
}

/* The face chosen of the file, shown */
LOCAL void fs_show( void )
{
	FSET	*f = &fsw.f[fsw.cur];
	char	s[96];

	if ( fsw.size >= 1024 * 1024 ) {
		snprintf(s, sizeof(s), "%u KB（%u バイト）", (UINT)( fsw.size / 1024 ), (UINT)fsw.size);
	} else {
		snprintf(s, sizeof(s), "%u バイト", (UINT)fsw.size);
	}
	ui_set_text(&fsw.w, FS_SIZE, s);
	if ( fsw.count[fsw.cur] > 0 ) {
		snprintf(s, sizeof(s), "U+%04X〜U+%04X（%u 字）", (UINT)fsw.lo[fsw.cur], (UINT)fsw.hi[fsw.cur],
			 (UINT)fsw.count[fsw.cur]);
	} else {
		snprintf(s, sizeof(s), "（不明）");
	}
	ui_set_text(&fsw.w, FS_RANGE, s);
	ui_set_text(&fsw.w, FS_NAME, f->name);
	ui_set_value(&fsw.w, FS_USE, f->use ? 1 : 2);
	fs_attr_show();
	fam_collect();
	fam_show(&fsw.w, FS_FAMS, f->family);
	ui_off(&fsw.w, FS_UNIFY, fsw.nface <= 1);
}

/* What the parts hold, into the face chosen's settings */
LOCAL void fs_take( void )
{
	FSET	*f = &fsw.f[fsw.cur];
	char	t[FNAME_MAX];

	if ( ui_text(&fsw.w, FS_NAME, t, sizeof(t)) > 0 ) snprintf(f->name, sizeof(f->name), "%s", t);
	f->use = ( ui_value(&fsw.w, FS_USE) != 2 );
}

/* The attributes from the switches, or from the four digits when 詳細 is on */
LOCAL void fs_attr_take( INT id )
{
	FSET	*f = &fsw.f[fsw.cur];
	UINT	a = f->attr & ~FA_LOOK;

	if ( id == FS_HEX ) {
		char	h[16];
		UINT	v;

		(void)ui_text(&fsw.w, FS_HEX, h, sizeof(h));
		v = hex4(h);
		if ( v > 0xFFFFU ) return;	/* not four digits yet */
		f->attr = ( v & ~( FA_PROP | FA_VERT ) ) | ( f->attr & ( FA_PROP | FA_VERT ) );
		fs_attr_show();
		return;
	}
	if ( ui_value(&fsw.w, FS_BOLD) != 0 ) a |= FA_BOLD;
	if ( ui_value(&fsw.w, FS_ITALIC) != 0 ) a |= FA_ITALIC;
	if ( ui_value(&fsw.w, FS_BAG) != 0 ) a |= FA_BAG;
	if ( ui_value(&fsw.w, FS_SHADOW) != 0 ) a |= FA_SHADOW;
	/* 袋文字 and 影付文字 are not both */
	if ( ( a & FA_BAG ) != 0 && ( a & FA_SHADOW ) != 0 ) {
		a &= ( id == FS_BAG ) ? ~FA_SHADOW : ~FA_BAG;
	}
	f->attr = a;
	fs_attr_show();
}

/* ---- the documents of 見本 and 注釈 */

/*
 * Where a window of 見本 or 注釈 opens, as the "window" of its document's
 * metadata: stepped down and across from the フォント設定 window, so that
 * this one's title band stays in sight and a press on it brings it in
 * front again, on the screen it is on, as large as the text editor opens
 * one or as much of it as that screen leaves. Nothing when the window
 * cannot be read or the screen leaves too little: the editor's own place.
 */
#define DOC_STEP	28		/* down and across from the window it is opened from */
#define DOC_W		900		/* the text editor's own size of a window */
#define DOC_H		640
#define DOC_LEAST_W	200
#define DOC_LEAST_H	120

LOCAL void doc_window( char *s, INT max )
{
	T_OBWPOS	wp;
	T_DPRECT	on, v;
	T_WMPLACE	p;
	SZ		asz = 0;

	s[0] = 0;
	if ( fsw.w.kw <= 0 || ob_rea_rec(fsw.w.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) < E_OK ) return;
	wm_screen_of(wp.left, wp.top, &on);
	v.left = wp.left + DOC_STEP;
	v.top = wp.top + DOC_STEP;
	v.right = v.left + DOC_W;
	v.bottom = v.top + DOC_H;
	if ( v.right > on.right ) v.right = on.right;
	if ( v.bottom > on.bottom ) v.bottom = on.bottom;
	if ( v.right - v.left < DOC_LEAST_W || v.bottom - v.top < DOC_LEAST_H ) return;
	if ( wm_place_keep(&v, &p) < E_OK ) return;
	snprintf(s, (size_t)max, ",\"window\":{\"pos\":{\"x\":%d,\"y\":%d},\"width\":%d,\"height\":%d",
		 (INT)p.r.left, (INT)p.r.top, (INT)( p.r.right - p.r.left ), (INT)( p.r.bottom - p.r.top ));
	if ( p.screen != 0 ) {
		snprintf(s + strlen(s), (size_t)max - strlen(s), ",\"screen\":\"%08x\"", (UINT)p.screen);
	}
	strncat(s, "}", (size_t)max - strlen(s) - 1);
}

/* A document of the text editor holding xml, made for the window and not to be edited */
LOCAL ER doc_make( CONST char *name, CONST char *xml, TS_UUID *p_u )
{
	T_OBCRE	c;
	char	json[560], win[140];
	INT	recno = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	doc_window(win, (INT)sizeof(win));
	snprintf(json, sizeof(json),
		 "{\"name\":\"%s\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
		 "\"editable\":false,\"deletable\":true,\"readable\":true,"
		 "\"applist\":{\"basic-text-editor\":{\"name\":\"基本文章編集\",\"defaultOpen\":true}}%s}", name, win);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	er = ob_cre_obj(&c, p_u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(p_u, OB_OP_R | OB_OP_W | OB_O_EXCL);	/* a new object filled: not read half made */
	if ( k <= 0 ) {
		(void)ob_del_obj(p_u);
		return (ER)k;
	}
	er = ob_apd_rec(k, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(k, recno, 0, xml, (SZ)strlen(xml), &asz);
	ob_cls_obj(k);
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/* Text put in a document: what XML takes as it is */
LOCAL void xml_put( char *b, INT max, CONST char *s )
{
	INT	k = (INT)strlen(b);

	for ( ; *s != 0 && k < max - 6; s++ ) {
		CONST char *e = ( *s == '<' ) ? "&lt;" : ( *s == '>' ) ? "&gt;" : ( *s == '&' ) ? "&amp;"
				: ( *s == '"' ) ? "&quot;" : NULL;

		if ( e != NULL ) {
			while ( *e != 0 ) b[k++] = *e++;
		} else {
			b[k++] = *s;
		}
	}
	b[k] = 0;
}

LOCAL void doc_close( BOOL *on, TS_UUID *u )
{
	T_DTANS	an;

	if ( !*on ) return;
	(void)desk_req(DT_RQ_CLOSE, u, -1, 0, NULL, &an);
	(void)ob_del_obj(u);
	*on = FALSE;
}

LOCAL CONST char *CONST sample_text[] = {
	"あいうえお　アイウエオ　漢字かな交じり文",
	"ABCDEFGHIJKLM abcdefghijklm 0123456789",
	"「、。」！？（）・ー〜　永遠の東京",
};
LOCAL CONST INT	sample_size[] = { 12, 18, 24, 36 };

/* 見本: the face's letters at four sizes, in a window of the text editor */
LOCAL void sample_show( BOOL on )
{
	static char	xml[4096];
	T_DTANS		an;
	char		*face, name[96], s[96];
	INT		i, j;
	ER		er;

	if ( !on ) {
		doc_close(&fsw.sample, &fsw.sample_obj);
		DLOG(APP, (CONST UB *)"sysenv: sample off\n");
		return;
	}
	if ( fsw.sample ) return;
	er = desk_req(DT_RQ_FONT_TRY, &fsw.obj, fsw.cur, 0, NULL, &an);
	if ( er < E_OK ) {
		tell("書体の見本を表示できません。");
		ui_set_value(&fsw.w, FS_SAMPLE, 0);
		return;
	}
	fsw.tried[fsw.cur] = TRUE;
	face = strdup(DESK_TEXT);		/* whole: the requests after this one answer into the same place */
	if ( face == NULL ) {
		tell("書体の見本を表示できません。");
		ui_set_value(&fsw.w, FS_SAMPLE, 0);
		return;
	}
	snprintf(name, sizeof(name), "見本：%s", fsw.f[fsw.cur].name);
	snprintf(xml, sizeof(xml), "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"");
	xml_put(xml, sizeof(xml), name);
	strncat(xml, "\">\n<document>\n", sizeof(xml) - strlen(xml) - 1);
	for ( j = 0; j < 4; j++ ) {
		for ( i = 0; i < 3; i++ ) {
			snprintf(s, sizeof(s), "<p><font size=\"%d\"/><font face=\"", sample_size[j]);
			strncat(xml, s, sizeof(xml) - strlen(xml) - 1);
			xml_put(xml, sizeof(xml), face);
			strncat(xml, "\"/>", sizeof(xml) - strlen(xml) - 1);
			xml_put(xml, sizeof(xml), sample_text[i]);
			strncat(xml, "</p>\n", sizeof(xml) - strlen(xml) - 1);
		}
	}
	strncat(xml, "</document>\n</tad>\n", sizeof(xml) - strlen(xml) - 1);
	if ( doc_make(name, xml, &fsw.sample_obj) < E_OK
	  || desk_req(DT_RQ_OPEN, &fsw.sample_obj, -1, 0, NULL, &an) < E_OK ) {
		tell("書体の見本を表示できません。");
		ui_set_value(&fsw.w, FS_SAMPLE, 0);
		free(face);
		return;
	}
	fsw.sample = TRUE;
	snprintf(s, sizeof(s), "sysenv: sample on %s\n", face);
	DLOG(APP, (CONST UB *)s);
	free(face);
}

/* 注釈: what the face's file says of itself, in a window of the text editor */
LOCAL void note_show( BOOL on )
{
	static CONST struct {
		UW		id;
		CONST char	*label;
	} what[] = {
		{ 4, "名前" }, { 1, "ファミリ" }, { 2, "スタイル" }, { 5, "バージョン" },
		{ 0, "著作権" }, { 7, "商標" }, { 8, "製作者" }, { 9, "デザイナー" },
		{ 10, "説明" }, { 11, "製作者のURL" }, { 13, "ライセンス" }, { 14, "ライセンスのURL" },
	};
	static char	xml[16384], v[2048];
	T_DTANS		an;
	char		name[96];
	SFNT		sf;
	UB		*t = NULL;
	UW		len = 0;
	INT		i, lines = 0;

	if ( !on ) {
		doc_close(&fsw.note, &fsw.note_obj);
		DLOG(APP, (CONST UB *)"sysenv: note off\n");
		return;
	}
	if ( fsw.note ) return;
	if ( sf_open(&fsw.obj, fsw.cur, &sf) >= E_OK ) {
		t = sf_table(&sf, TAG('n', 'a', 'm', 'e'), 256 * 1024, &len);
		sf_close(&sf);
	}
	snprintf(name, sizeof(name), "注釈：%s", fsw.f[fsw.cur].name);
	snprintf(xml, sizeof(xml), "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"");
	xml_put(xml, sizeof(xml), name);
	strncat(xml, "\">\n<document>\n", sizeof(xml) - strlen(xml) - 1);
	for ( i = 0; t != NULL && i < (INT)( sizeof(what) / sizeof(what[0]) ); i++ ) {
		sf_name(t, len, what[i].id, TRUE, v, sizeof(v));
		if ( v[0] == 0 ) continue;
		strncat(xml, "<p>", sizeof(xml) - strlen(xml) - 1);
		xml_put(xml, sizeof(xml), what[i].label);
		strncat(xml, "：", sizeof(xml) - strlen(xml) - 1);
		xml_put(xml, sizeof(xml), v);
		strncat(xml, "</p>\n", sizeof(xml) - strlen(xml) - 1);
		lines++;
	}
	if ( t != NULL ) free(t);
	if ( lines == 0 ) strncat(xml, "<p>注釈はありません。</p>\n", sizeof(xml) - strlen(xml) - 1);
	strncat(xml, "</document>\n</tad>\n", sizeof(xml) - strlen(xml) - 1);
	if ( doc_make(name, xml, &fsw.note_obj) < E_OK
	  || desk_req(DT_RQ_OPEN, &fsw.note_obj, -1, 0, NULL, &an) < E_OK ) {
		tell("書体の注釈を表示できません。");
		ui_set_value(&fsw.w, FS_NOTE, 0);
		return;
	}
	fsw.note = TRUE;
	{
		char	s[64];

		snprintf(s, sizeof(s), "sysenv: note on %d\n", lines);
		DLOG(APP, (CONST UB *)s);
	}
}

/* ---- opened and closed */

/*
 * The window for a face object: reg for a file dropped, else for the
 * face 'cur' of an object of the box. FALSE when the object is not a
 * font file.
 */
LOCAL BOOL fset_open( CONST TS_UUID *u, INT cur, BOOL reg )
{
	FSET		*said;
	INT		*idx, ns, k, i, nf;
	SFNT		sf;
	SFINFO		si;
	CONST char	**lp;
	char		(*line)[FNAME_MAX + 8];
	char		s[160];

	if ( sf_open(u, 0, &sf) < E_OK ) return FALSE;
	fsw_free();
	memset(&fsw, 0, sizeof(fsw));
	fsw.obj = *u;
	fsw.reg = reg;
	fsw.size = sf.size;
	/* every face the file has (a collection may have many) */
	nf = ( sf.nface > 0 ) ? sf.nface : 1;
	sf_close(&sf);
	fsw.f = (FSET *)calloc((size_t)nf, sizeof(FSET));
	fsw.was = (FSET *)calloc((size_t)nf, sizeof(FSET));
	fsw.full = calloc((size_t)nf, sizeof(*fsw.full));
	fsw.lo = (UW *)calloc((size_t)nf, sizeof(UW));
	fsw.hi = (UW *)calloc((size_t)nf, sizeof(UW));
	fsw.count = (UW *)calloc((size_t)nf, sizeof(UW));
	fsw.tried = (BOOL *)calloc((size_t)nf, sizeof(BOOL));
	line = calloc((size_t)nf, sizeof(*line));
	lp = (CONST char **)calloc((size_t)nf, sizeof(char *));
	ns = faces_all(u, &said, &idx);
	if ( fsw.f == NULL || fsw.was == NULL || fsw.full == NULL || fsw.lo == NULL || fsw.hi == NULL
	  || fsw.count == NULL || fsw.tried == NULL || line == NULL || lp == NULL ) {
		fsw_free();
		free(line);
		free((void *)lp);
		free(said);
		free(idx);
		tell("フォント設定のウインドウを開けません。");
		return TRUE;
	}
	fsw.nface = ( sf.nface > 0 ) ? sf.nface : 0;
	for ( k = 0; k < fsw.nface; k++ ) {
		FSET	*sd = NULL;

		memset(&si, 0, sizeof(si));
		if ( sf_open(u, k, &sf) >= E_OK ) {
			sf_info(&sf, &si);
			sf_close(&sf);
		}
		for ( i = 0; i < ns; i++ ) {
			if ( idx[i] == k ) sd = &said[i];
		}
		fset_of(&si, sd, &fsw.f[k]);
		fsw.was[k] = fsw.f[k];
		snprintf(fsw.full[k], FNAME_MAX, "%s", si.full);
		fsw.lo[k] = si.lo;
		fsw.hi[k] = si.hi;
		fsw.count[k] = si.count;
		snprintf(line[k], sizeof(line[k]), "%d：%s", k + 1, si.full);
		lp[k] = line[k];
	}
	free(said);
	free(idx);
	fsw.cur = ( cur >= 0 && cur < fsw.nface ) ? cur : 0;
	ui_icon(SYSDEF_PROG_SYSENV);
	if ( ui_open_on(&fsw.w, &ui, SYSDEF_BOX_SYSENV, PN_FONTSET, wm_new_x(200), wm_new_y(110)) < E_OK ) {
		free(line);
		free((void *)lp);
		tell("フォント設定のウインドウを開けません。");
		return TRUE;
	}
	fsw.open = TRUE;
	ask_win = &fsw.w.win;
	ui_names(&fsw.w, FS_FACES, lp, fsw.nface);
	free(line);
	free((void *)lp);
	ui_set_value(&fsw.w, FS_FACES, fsw.cur + 1);
	ui_off(&fsw.w, FS_HEX, TRUE);
	fs_show();
	snprintf(s, sizeof(s), "sysenv: fontset open %s faces %d %s range %u\n", fsw.f[fsw.cur].name,
		 fsw.nface, reg ? "register" : "registered", (UINT)fsw.count[fsw.cur]);
	DLOG(APP, (CONST UB *)s);
	return TRUE;
}

LOCAL void fset_close( void )
{
	T_DTANS	an;
	INT	k;

	if ( !fsw.open ) return;
	doc_close(&fsw.sample, &fsw.sample_obj);
	doc_close(&fsw.note, &fsw.note_obj);
	for ( k = 0; k < fsw.nface; k++ ) {
		if ( fsw.tried[k] ) (void)desk_req(DT_RQ_FONT_TRY, &fsw.obj, k, DT_F_FONT_DONE, NULL, &an);
	}
	ui_close(&fsw.w);
	fsw.open = FALSE;
	ask_win = NULL;
	DLOG(APP, (CONST UB *)"sysenv: fontset closed\n");
}

/* Whether a face of the box is of the same family and look as f (the 更新 a registration may be) */
LOCAL BOOL same_there( CONST FSET *f )
{
	INT	i;

	for ( i = 0; i < nfrow; i++ ) {
		if ( strcmp(frow[i].s.family, f->family) == 0
		  && ( frow[i].s.attr & FA_LOOK ) == ( f->attr & FA_LOOK ) ) return TRUE;
	}
	return FALSE;
}

/* The face object registered, its faces set as the window has them; update: the same replaced */
LOCAL ER fs_register( BOOL update )
{
	T_DTANS	an;
	TS_UUID	nu;
	char	j[FSET_JSON_MAX];
	INT	k;
	ER	er;

	fset_json(&fsw.f[0], j, sizeof(j));
	er = desk_req(DT_RQ_FONT_REG, &fsw.obj, 0, update ? DT_F_FONT_UPDATE : 0, j, &an);
	nu = an.into;
	for ( k = 1; er >= E_OK && k < fsw.nface; k++ ) {
		fset_json(&fsw.f[k], j, sizeof(j));
		er = desk_req(DT_RQ_FONT_SET, &nu, k, 0, j, &an);
	}
	return er;
}

/* The faces whose settings changed, set */
LOCAL ER fs_update( void )
{
	T_DTANS	an;
	char	j[FSET_JSON_MAX];
	INT	k;
	ER	er = E_OK;

	for ( k = 0; er >= E_OK && k < fsw.nface; k++ ) {
		if ( memcmp(&fsw.f[k], &fsw.was[k], sizeof(FSET)) == 0 ) continue;
		fset_json(&fsw.f[k], j, sizeof(j));
		er = desk_req(DT_RQ_FONT_SET, &fsw.obj, k, 0, j, &an);
	}
	return er;
}

/*
 * 閉じる: what is to become of the settings asked. A file dropped is
 * registered (登録して終了), registered in place of the face of the same
 * family and look (更新して終了), or not; a face of the box changed is
 * set as it now is (更新して終了), or not. 取消 leaves the window open.
 */
LOCAL void fs_end( void )
{
	CONST char *l[2];
	char	l1[128], l2[128], s[160];
	BOOL	changed = FALSE;
	INT	k, a;
	ER	er = E_OK;
	CONST char *how = "none";

	fs_take();
	if ( ui_value(&fsw.w, FS_UNIFY) != 0 ) {
		for ( k = 0; k < fsw.nface; k++ ) fsw.f[k].cls = fsw.f[fsw.cur].cls;
	}
	for ( k = 0; k < fsw.nface; k++ ) {
		if ( memcmp(&fsw.f[k], &fsw.was[k], sizeof(FSET)) != 0 ) changed = TRUE;
	}
	snprintf(l1, sizeof(l1), "〈%s〉", fsw.f[fsw.cur].name);
	l[0] = l1;
	l[1] = l2;
	if ( fsw.reg ) {
		BOOL	same = same_there(&fsw.f[0]);

		snprintf(l2, sizeof(l2), same ? "同じファミリと属性の書体が登録されています。登録しますか？"
					     : "この書体を登録しますか？");
		a = ui_ask(&fsw.w, same ? PN_FONT_END_SAME : PN_FONT_END_NEW, l, 2);
		if ( a == B_FONT_REG_END ) {
			er = fs_register(FALSE);
			how = "register";
		} else if ( a == B_FONT_UPD_END ) {
			er = fs_register(TRUE);
			how = "update";
		} else if ( a != B_FONT_NOT_END ) {
			return;
		}
	} else if ( changed ) {
		snprintf(l2, sizeof(l2), "設定を変更しました。更新しますか？");
		a = ui_ask(&fsw.w, PN_FONT_END_UPD, l, 2);
		if ( a == B_FONT_UPD_END ) {
			er = fs_update();
			how = "update";
		} else if ( a != B_FONT_NOT_END ) {
			return;
		}
	}
	snprintf(s, sizeof(s), "sysenv: fontset end %s %s (%d)\n", how, fsw.f[fsw.cur].family, (INT)er);
	if ( er != E_ABORT ) {
		fset_close();
		fill_fonts();
	}
	DLOG(APP, (CONST UB *)s);		/* told once the list shows it */
	if ( er == E_OACV ) {
		tell("書体を登録する権限がありません。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("書体を登録できませんでした。");
	}
	/* the administrator's password not given: the window stays open */
}

/* ---- ファミリ: the family and the base, in a panel of their own */

LOCAL void fd_class_show( UI *q, INT num, UINT cls )
{
	char	h[8];

	snprintf(h, sizeof(h), "%04X", cls & 0xFFFFU);
	ui_set_text(q, num, h);
}

/* Whether a family is one a face of another object of the box has: it has its base already */
LOCAL BOOL fam_taken( CONST char *nm )
{
	INT	k;

	for ( k = 0; k < nfrow; k++ ) {
		if ( strcmp(frow[k].s.family, nm) == 0 && !same_obj(&frow[k].obj, &fsw.obj) ) return TRUE;
	}
	return FALSE;
}

/* The base's parts, off for a family there is already */
LOCAL void fd_base_off( UI *q )
{
	char	t[FNAME_MAX];
	BOOL	have;

	(void)ui_text(q, FD_NAME, t, sizeof(t));
	have = fam_taken(t);
	ui_off(q, FD_BNAME, have);
	ui_off(q, FD_BCLASS, have);
	ui_off(q, FD_BLIST, have);
}

LOCAL void fs_family( void )
{
	UI	q;
	T_OBNTM	m;
	INT	ev, num, k;
	BOOL	done = FALSE, set = FALSE;
	FSET	*f = &fsw.f[fsw.cur];
	char	t[FNAME_MAX];

	if ( ui_dlg_open(&fsw.w, PN_FONT_FAMILY, &q) < E_OK ) return;
	ui_set_text(&q, FD_NAME, f->family);
	fd_class_show(&q, FD_CLASS, f->cls);
	fam_show(&q, FD_LIST, f->family);
	ui_set_text(&q, FD_BNAME, f->base);
	fd_class_show(&q, FD_BCLASS, 0);
	for ( k = 0; k < fsw.nfam; k++ ) {
		if ( strcmp(fsw.fam[k], f->base) == 0 ) fd_class_show(&q, FD_BCLASS, fsw.fam_cls[k]);
	}
	fam_show(&q, FD_BLIST, f->base);
	fd_base_off(&q);
	DLOG(APP, (CONST UB *)"sysenv: family panel\n");
	while ( !done ) {
		if ( ui_wait(&fsw.w, &m, TMO_FEVR) < E_OK ) break;
		ev = ui_dlg_take(&q, &m, &num);
		if ( ev == UI_EV_CLOSE ) {
			done = TRUE;
		} else if ( ev == UI_EV_BUTTON ) {
			done = TRUE;
			set = ( num == FD_SET );
		} else if ( ev == UI_EV_CHANGE && ( num == FD_LIST || num == FD_BLIST ) ) {
			k = ui_value(&q, num) - 1;
			if ( k >= 0 && k < fsw.nfam ) {
				ui_set_text(&q, ( num == FD_LIST ) ? FD_NAME : FD_BNAME, fsw.fam[k]);
				fd_class_show(&q, ( num == FD_LIST ) ? FD_CLASS : FD_BCLASS, fsw.fam_cls[k]);
			}
		}
		if ( !done && ev == UI_EV_CHANGE ) {
			fd_base_off(&q);	/* a family there is already has its base: none is given here */
		}
	}
	if ( set ) {
		UINT	c;

		(void)ui_text(&q, FD_NAME, t, sizeof(t));
		if ( t[0] != 0 ) snprintf(f->family, sizeof(f->family), "%s", t);
		(void)ui_text(&q, FD_CLASS, t, sizeof(t));
		c = hex4(t);
		if ( c <= 0xFFFFU ) f->cls = c;
		if ( fam_taken(f->family) ) {
			f->base[0] = 0;
		} else {
			(void)ui_text(&q, FD_BNAME, t, sizeof(t));
			snprintf(f->base, sizeof(f->base), "%s", ( strcmp(t, f->family) == 0 ) ? "" : t);
		}
		{
			char	s[FNAME_MAX * 2 + 48];

			snprintf(s, sizeof(s), "sysenv: family %s %04X base %s\n", f->family, f->cls & 0xFFFFU,
				 ( f->base[0] != 0 ) ? f->base : "-");
			DLOG(APP, (CONST UB *)s);
		}
	}
	ui_dlg_close(&q);
	fs_show();
}

/* ---- what is done in the window */

LOCAL void fs_menu( CONST T_OBNTM *m )
{
	TS_UUID	def, vw;
	T_MNSEL	sel;
	ID	mid;
	BOOL	chosen;

	if ( ui_uuid(SYSDEF_MENU_FONTSET, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	if ( ui_uuid(SYSDEF_MENU_FONTSET_VIEW, &vw) >= E_OK ) {
		(void)mn_chg_atr(mid, &vw, "sample", fsw.sample ? MN_TICK : 0);
		(void)mn_chg_atr(mid, &vw, "note", fsw.note ? MN_TICK : 0);
	}
	chosen = (BOOL)( mn_pop_men(mid, fsw.w.kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( !chosen ) return;
	if ( is_code(&sel, "close") ) {
		fs_end();
	} else if ( is_code(&sel, "sample") ) {
		sample_show(!fsw.sample);
		ui_set_value(&fsw.w, FS_SAMPLE, fsw.sample);
	} else if ( is_code(&sel, "note") ) {
		note_show(!fsw.note);
		ui_set_value(&fsw.w, FS_NOTE, fsw.note);
	}
}

LOCAL void fs_event( CONST T_OBNTM *m )
{
	INT	id, k;

	switch ( ui_event(&fsw.w, m, &id) ) {
	case UI_EV_CLOSE:
		fs_end();
		break;
	case UI_EV_MENU:
		fs_menu(m);
		break;
	case UI_EV_KEY:
		if ( ( m->mods & ( 0x01 | 0x10 ) ) != 0 ) {
			UB	c = wm_key_char(m->code, m->mods);

			if ( c == 'e' || c == 'E' ) fs_end();
		}
		break;
	case UI_EV_BUTTON:
		if ( id == FS_FAMDET ) fs_family();
		break;
	case UI_EV_CHANGE:
		switch ( id ) {
		case FS_FACES:
			k = ui_value(&fsw.w, FS_FACES) - 1;
			if ( k >= 0 && k < fsw.nface && k != fsw.cur ) {
				char	s[FNAME_MAX + 40];

				fs_take();
				fsw.cur = k;
				fs_show();
				snprintf(s, sizeof(s), "sysenv: fontset face %d %s\n", k + 1, fsw.f[k].name);
				DLOG(APP, (CONST UB *)s);
			}
			break;
		case FS_SAMPLE:
			sample_show(ui_value(&fsw.w, FS_SAMPLE) != 0);
			break;
		case FS_NOTE:
			note_show(ui_value(&fsw.w, FS_NOTE) != 0);
			break;
		case FS_NAME:
		case FS_USE:
			fs_take();
			break;
		case FS_BOLD:
		case FS_ITALIC:
		case FS_BAG:
		case FS_SHADOW:
		case FS_HEX:
			fs_attr_take(id);
			break;
		case FS_DETAIL:
			ui_off(&fsw.w, FS_HEX, ui_value(&fsw.w, FS_DETAIL) == 0);
			break;
		case FS_FAMS:
			k = ui_value(&fsw.w, FS_FAMS) - 1;
			if ( k >= 0 && k < fsw.nfam ) {
				char	s[FNAME_MAX + 40];

				memcpy(fsw.f[fsw.cur].family, fsw.fam[k], FNAME_MAX);
				fsw.f[fsw.cur].cls = fsw.fam_cls[k];
				snprintf(s, sizeof(s), "sysenv: fontset family %s %04X\n", fsw.f[fsw.cur].family,
					 fsw.f[fsw.cur].cls & 0xFFFFU);
				DLOG(APP, (CONST UB *)s);
			}
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
}

/* 詳細情報: the face chosen, in フォント設定 */
LOCAL void font_detail( void )
{
	INT	k = font_pick("書体を選んでください。");

	if ( k < 0 ) return;
	if ( fsw.open ) {
		tell("フォント設定のウインドウを閉じてから操作してください。");
		return;
	}
	(void)fset_open(&frow[k].obj, frow[k].index, FALSE);
}

/* Whether an object is one the box links to */
LOCAL BOOL in_box( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nfrow; i++ ) {
		if ( same_obj(&frow[i].obj, u) ) return TRUE;
	}
	return FALSE;
}

/*
 * A link dropped on 〈書体〉: a face saved (an object with its settings)
 * is registered, or registered in place of the same, as the panel asks;
 * a font file is opened in フォント設定 to be set and registered.
 */
LOCAL void font_drop( CONST T_OBDROP *d )
{
	CONST char *l[2];
	char	l1[128], l2[128], s[128];
	SFNT	sf;
	SFINFO	si;
	T_DTANS	an;
	INT	i, a;
	ER	er;

	for ( i = 0; i < d->n; i++ ) {
		CONST TS_UUID *u = &d->v[i].target;
		FSET	f;

		if ( sf_open(u, 0, &sf) < E_OK ) {
			tell("書体の実身ではありません。");
			continue;
		}
		sf_info(&sf, &si);
		sf_close(&sf);
		if ( in_box(u) ) {
			tell("この書体はすでに登録されています。");
			continue;
		}
		if ( !has_settings(u) ) {
			DLOG(APP, (CONST UB *)"sysenv: font drop file\n");
			if ( fsw.open ) {
				tell("フォント設定のウインドウを閉じてから操作してください。");
				return;
			}
			(void)fset_open(u, 0, TRUE);
			return;
		}
		{
			FSET	said[1];
			INT	idx[1];

			(void)faces_said(u, said, idx, 1);
			fset_of(&si, said, &f);
		}
		DLOG(APP, (CONST UB *)"sysenv: font drop saved\n");
		snprintf(l1, sizeof(l1), "〈%s〉を登録します。", f.name);
		snprintf(l2, sizeof(l2), same_there(&f) ? "同じファミリと属性の書体があるときは、更新できます。"
						      : "登録すると、すぐに使えます。");
		l[0] = l1;
		l[1] = l2;
		a = ui_ask(&ui, same_there(&f) ? PN_FONT_REG_SAME : PN_FONT_REG, l, 2);
		if ( a != B_FONT_REG && a != B_FONT_UPD ) continue;
		er = desk_req(DT_RQ_FONT_REG, u, 0, ( a == B_FONT_UPD ) ? DT_F_FONT_UPDATE : 0, NULL, &an);
		snprintf(s, sizeof(s), "sysenv: font register %s %s (%d)\n", f.name,
			 ( a == B_FONT_UPD ) ? "update" : "new", (INT)er);
		fill_fonts();
		DLOG(APP, (CONST UB *)s);	/* told once the list shows it */
		if ( er == E_OACV ) {
			tell("書体を登録する権限がありません。");
		} else if ( er < E_OK && er != E_ABORT ) {
			tell("書体を登録できませんでした。");
		}
	}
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
typedef struct {
	CONST char	*name;		/* the data that asks for it */
	INT		sheet;
	INT		dev;		/* its row in 機器情報's list, from 0; -1 a tag of its own */
	CONST char	*label;		/* as a copy's name says it */
	BOOL		copies;		/* 写しを作る takes its values (cf_copy_allowed) */
} PAGE;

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

LOCAL CONST PAGE *page_of_sheet( INT sheet )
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
LOCAL void copy_open( CONST TS_UUID *u );

/*
 * Opened on target (0 none, or the program object itself) with data:
 * a copy shows its values, anything else the page data names
 */
LOCAL BOOL	copy_due = FALSE;	/* a copy to be shown once the window is up */
LOCAL TS_UUID	copy_obj;

LOCAL void opened_on( CONST TS_UUID *target, CONST char *data, BOOL up )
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
LOCAL void copy_make( void )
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

LOCAL void page_link( void )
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

LOCAL void page_carry( CONST T_OBNTM *m, INT tag )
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
LOCAL void copy_open( CONST TS_UUID *u )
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

/* ---------------------------------------------------------------- the menu */

LOCAL BOOL is_code( CONST T_MNSEL *sel, CONST char *code )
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

/*
 * Started with "selftest" instead of an object (the kernel's test, group
 * applim): the rows of 〈ネットワークアダプタ〉 made from a record of
 * the test's own with more adapters than any machine has now and a name
 * longer than a line of the settings, without a window. 0 when every row
 * is there whole.
 */
#define ST_ADP		40		/* the adapters of the record */
#define ST_NAME		300		/* bytes of the name of the last one */

LOCAL INT st_fail = 0;

LOCAL void st_check( BOOL ok, CONST char *what )
{
	char	s[160];

	if ( ok ) return;
	st_fail++;
	snprintf(s, sizeof(s), "sysenv: selftest failed: %s\n", what);
	DLOG(APP, (CONST UB *)s);
}

LOCAL INT selftest( void )
{
	char	*t, *name, want[24], s[96];
	size_t	room = (size_t)ST_ADP * 96 + ST_NAME + 256;
	INT	i, n, cur = 0, at = 0;

	t = (char *)malloc(room);
	name = (char *)malloc(ST_NAME + 1);
	if ( t == NULL || name == NULL ) {
		DLOG(APP, (CONST UB *)"sysenv: selftest: no memory\n");
		return 1;
	}
	for ( i = 0; i < ST_NAME; i++ ) name[i] = (char)( 'a' + i % 26 );
	name[ST_NAME] = 0;
	at += snprintf(t + at, room - at, "SELECT c%d\nUSING c%d\n", ST_ADP - 2, ST_ADP - 1);
	for ( i = 0; i < ST_ADP; i++ ) {
		at += snprintf(t + at, room - at, "ADAPTER c%d wired %s 1000 02:00:00:00:00:%02x %s%d\n", i,
			       ( i % 2 == 0 ) ? "up" : "down", i, ( i == ST_ADP - 1 ) ? name : "card ", i);
	}
	n = adp_rows((CONST UB *)t, at, &cur);
	snprintf(s, sizeof(s), "sysenv: selftest adapters: %d rows, row %d set now\n", n, cur);
	DLOG(APP, (CONST UB *)s);
	st_check(n == ST_ADP + 1, "a row for every adapter and 自動");
	st_check(cur == ST_ADP - 1 + 1, "the row of the adapter set now (SELECT)");
	for ( i = 0; n == ST_ADP + 1 && i < ST_ADP; i++ ) {
		snprintf(want, sizeof(want), "c%d", i);
		if ( strcmp(adp_id[i + 1], want) != 0 ) {
			st_check(FALSE, "the adapters in the record's order");
			break;
		}
	}
	if ( n == ST_ADP + 1 ) {
		CONST char	*l = adp_line[ST_ADP];

		st_check(strcmp(adp_id[0], "auto") == 0, "自動 first");
		st_check(strstr(l, name) != NULL, "the long name whole");
		st_check(strncmp(l, "＊", strlen("＊")) == 0, "the adapter in use marked");
		st_check(strstr(adp_line[1], "1000Mb/s") != NULL, "the speed of a link that is up");
		st_check(strstr(l, "02:00:00:00:00:27") != NULL, "the address after the long name");
	}
	/* no record: 自動 and the row that says there is nothing */
	n = adp_rows(NULL, 0, &cur);
	st_check(n == 2 && adp_id[1][0] == 0, "no adapters");
	adp_rows_free();
	free(t);
	free(name);
	snprintf(s, sizeof(s), "sysenv: selftest %s (%d failed)\n", ( st_fail == 0 ) ? "ok" : "failed", st_fail);
	DLOG(APP, (CONST UB *)s);
	return ( st_fail == 0 ) ? 0 : 1;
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
