/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sysenv_int.h
 *	システム環境設定: what its files share -- the numbers of the sheets,
 *	the parts and the panels, the types, and each file's variables and
 *	functions that another uses
 */

#ifndef __SYSENV_INT_H__
#define __SYSENV_INT_H__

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

/* What lists show: names kept here, as many as there are */
typedef char	NAME64[64];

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

#define SCR_OUTS	4		/* the outputs of the screen shown at most */
#define SCALE_MAX	DISP_NSCALE	/* the scales the system has (ts/disp.h) */
#define NET_MS		1000		/* the measured values read again, while the page is shown */
#define BT_MS		1000		/* the list read again, while a search goes */
#define LK_N		24		/* the entries of the look table a look is */

/* The sizes the display offers, as many as it lists */
typedef struct {
	INT	w, h;
	char	name[40];
} SCRMODE;

#define FNAME_MAX	64

/* What a face is registered as (se_font.c) */
typedef struct {
	char	name[FNAME_MAX];	/* 詳細名 */
	BOOL	use;
	char	family[FNAME_MAX];
	UINT	cls, attr;		/* FN_FA_* bits, as fn.h numbers them */
	char	base[FNAME_MAX];
} FSET;

/* フォント設定, the window: what it holds of the face object it is on */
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

/* A page asked for by its name (page_named, se_page.c) */
typedef struct {
	CONST char	*name;		/* the data that asks for it */
	INT		sheet;
	INT		dev;		/* its row in 機器情報's list, from 0; -1 a tag of its own */
	CONST char	*label;		/* as a copy's name says it */
	BOOL		copies;		/* 写しを作る takes its values (cf_copy_allowed) */
} PAGE;

/* ---------------------------------------------------------------- sysenv.c */

IMPORT UI	ui;
IMPORT BOOL	closing;
IMPORT TS_UUID	*ask_win;	/* the window the desktop's panels go over, when not ui's */
IMPORT UB	*text;		/* the record last read, whole however long */
IMPORT CONST char *desk_name;	/* the name (T_DTREQ's name) the next request to the desktop carries */
IMPORT DTASK	desk_q;

IMPORT void names_of( INT num, NAME64 *v, INT n );
IMPORT INT lines_of( CONST UB *t, INT len, CONST char *key, char ***p_v );
IMPORT void lines_free( char **v, INT n );
IMPORT INT rec_of( CONST TS_UUID *u, INT recno );
IMPORT INT sys_rec( INT recno );
IMPORT INT disp_rec( void );
IMPORT ER sys_write( INT recno, CONST char *s );
IMPORT ER dev_put( CONST char *key, CONST char *val );
IMPORT ER dev_link_put( CONST char *role, CONST TS_UUID *target, CONST char *label );
IMPORT BOOL dev_get( CONST char *key, char *v, INT max );
IMPORT INT box_links( CONST char *box, TS_UUID **p_ids, NAME64 **p_names );
IMPORT void val_of( INT len, CONST char *key, char *v, INT max );
IMPORT void tell( CONST char *line );
IMPORT void devs_show( void );
IMPORT void open_page( INT sheet );
IMPORT ER desk_req( UINT req, CONST TS_UUID *target, INT recno, UINT flags, CONST char *text, T_DTANS *an );
IMPORT ER desk_ask( UINT req, CONST TS_UUID *target, INT recno, T_DTANS *an );
IMPORT BOOL confirm( CONST char *l1, CONST char *l2, CONST char *yes );
IMPORT void tell2( CONST char *l1, CONST char *l2 );
IMPORT BOOL confirm3( CONST char *l1, CONST char *l2, CONST char *l3, CONST char *yes );
IMPORT BOOL is_code( CONST T_MNSEL *sel, CONST char *code );

/* The text of the last answer (DT_TAIL_TEXT), "" when it has none */
#define DESK_TEXT	( (CONST char *)dq_ans_text(&desk_q, DT_TAIL_TEXT) )

/* ---------------------------------------------------------------- se_prog.c */

IMPORT INT	nprog;
IMPORT PROGINFO	*prog_info;

IMPORT void fill_version( void );
IMPORT void prog_detail( void );
IMPORT void prog_delete( void );
IMPORT void prog_drop( CONST T_OBDROP *d );

/* ---------------------------------------------------------------- se_power.c */

IMPORT UD	perf_at;		/* when the state is read again */

IMPORT BOOL pw_told( CONST T_OBNTM *m );
IMPORT void pw_close( void );
IMPORT void sleep_rows( void );
IMPORT void fill_power( void );
IMPORT void fill_perf_state( void );
IMPORT void power_sheet( void );
IMPORT void power( BOOL restart );
IMPORT void perf_set( void );

/* ---------------------------------------------------------------- se_screen.c */

IMPORT TS_UUID	*wall_id;
IMPORT INT	nwall, wall_cur;
IMPORT INT	nscheme;
IMPORT SCRMODE	*modes;
IMPORT INT	nmode, mode_cap, mode_cur;
IMPORT char	scr_fit[16];			/* 画面's FIT: "" where the screen does not choose */
IMPORT INT	scr_nout, scr_out;
IMPORT char	scr_out_nm[SCR_OUTS][64];
IMPORT INT	scale_of[SCALE_MAX], nscale, scale_now;

IMPORT void fill_walls( void );
IMPORT void fill_schemes( void );
IMPORT void wxh( CONST char *s, INT *p_w, INT *p_h );
IMPORT INT outs_read( INT len );
IMPORT void mirror_chosen( void );
IMPORT void outs_shown( void );
IMPORT void fill_screen( void );
IMPORT void screen_chosen( void );
IMPORT void screen_set( void );
IMPORT void wall_set( void );
IMPORT void scheme_set( void );

/* ---------------------------------------------------------------- se_look.c */

IMPORT BOOL	lk_unkept;		/* changed since last kept */
IMPORT UD	lk_at;			/* when it is kept, the last change a second before */
IMPORT INT	lk_pv_val[LK_N];
IMPORT BOOL	lk_pv_on;

IMPORT INT lk_get( UINT num );
IMPORT void lk_put( UINT num, INT v );
IMPORT void look_fill( void );
IMPORT void look_start( void );
IMPORT void look_all( BOOL dflt );
IMPORT void look_keep( void );
IMPORT BOOL look_changed( INT id );

/* ---------------------------------------------------------------- se_dev.c */

IMPORT char	*adp_said;	/* as it was last shown */
IMPORT UD	net_at;			/* when the page is read again */
IMPORT ID	adp_kn;		/* opened for its notices */
IMPORT ID	adp_kdevs;		/* the list of the devices, opened while it is not there */
IMPORT INT	net_now;		/* the row last shown as set now, -1 none yet */
IMPORT INT	net_nadp;		/* the adapters last told of on the console, -1 none yet */
IMPORT BOOL	bt_seek;		/* a search is going, or was just asked for, or a connection is being set up */
IMPORT UD	bt_at, bt_asked;

IMPORT void fill_net( void );
IMPORT void net_set( void );
IMPORT BOOL adp_told( CONST T_OBNTM *m );
IMPORT void fill_usb( void );
IMPORT void fill_bt( void );
IMPORT void bt_cmd( UINT op );
IMPORT void fill_disks( void );
IMPORT void fill_video( void );
IMPORT void fill_kbd( void );
IMPORT void kbd_set( void );
IMPORT void fill_browser( void );
IMPORT void browser_set( void );
IMPORT INT selftest( void );

/* ---------------------------------------------------------------- se_cpu.c */

IMPORT void fill_cpu( void );
IMPORT void cpu_chosen( void );
IMPORT void irq_chosen( void );
IMPORT void cpu_set( void );
IMPORT void irq_set( void );

/* ---------------------------------------------------------------- se_sound.c */

IMPORT ID	snd_key;		/* the sound device's object, while a tone may play */

IMPORT void fill_sound( void );
IMPORT void sound_told( void );
IMPORT void sound_set( void );
IMPORT void sound_test( void );
IMPORT void sound_keep( void );
IMPORT void sound_level( void );

/* ---------------------------------------------------------------- se_users.c */

IMPORT UD	u_again;		/* when the list is read again, ms; 0 not */

IMPORT void users_buttons( void );
IMPORT void users_fill( void );
IMPORT void users_do( INT id );

/* ---------------------------------------------------------------- se_font.c */

IMPORT INT	nfrow;
IMPORT FSWIN	fsw;

IMPORT void fill_fonts( void );
IMPORT void font_chosen( void );
IMPORT void font_use( void );
IMPORT void font_save( void );
IMPORT void font_delete( void );
IMPORT void fset_close( void );
IMPORT void fs_event( CONST T_OBNTM *m );
IMPORT void font_detail( void );
IMPORT BOOL in_box( CONST TS_UUID *u );
IMPORT void font_drop( CONST T_OBDROP *d );

/* ---------------------------------------------------------------- se_page.c */

IMPORT BOOL	copy_due;	/* a copy to be shown once the window is up */
IMPORT TS_UUID	copy_obj;

IMPORT CONST PAGE *page_of_sheet( INT sheet );
IMPORT void opened_on( CONST TS_UUID *target, CONST char *data, BOOL up );
IMPORT void copy_make( void );
IMPORT void page_link( void );
IMPORT void page_carry( CONST T_OBNTM *m, INT tag );
IMPORT void copy_open( CONST TS_UUID *u );

#endif /* __SYSENV_INT_H__ */
