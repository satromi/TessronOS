/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	mw_main.c
 *	イメージ書込み: an image -- the object a disk image was taken in as
 *	(sd.img) -- written over the whole of a USB disk or an SD card put
 *	in, read back and compared, an accessory running as a process
 *	(docs/design/11-desktop.md 11.39)
 *
 *	The window is a panel of the data box (SYSDEF_BOX_MEDIAWR). The
 *	image is the object of a link put on the window, or the one the
 *	program was started on (実行 on a link: the program lists "img" among
 *	its fileTypes); its name and size are shown at the top. 〈書き込み先
 *	の媒体〉 lists the media that may be written, each with what it is
 *	(its product), its size, its partitions and whether it is in use; the
 *	partitions of the one chosen are listed below it. [書き込む] has the
 *	image and the medium looked at and says why when they cannot be
 *	taken; else it asks first, on a warning panel, with the medium, every
 *	partition that goes and the image -- and the writing is done, for an
 *	administrator, the window following the bytes written and read back.
 *	[中止] stops it at the next piece. The window is not closed while it
 *	runs.
 *
 *	The media, the plan and the writing are the kernel's: each is asked
 *	of the desktop (DT_RQ_MEDIAWR, ts/dtreq.h), which reads the media,
 *	keeps the plan, and does it in a task of its own that runs to its end
 *	whatever this program does.
 *
 *	Its window says it shows the program object, so that running the
 *	program again brings it forward. What it does is said on the console
 *	for the tests ("mediawr: ...").
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <tk/typedef.h>
#include <tk/syscall.h>
#include <ts/ui.h>
#include <ts/wm.h>
#include <ts/hid.h>
#include <ts/sysdef.h>
#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/obdrop.h>
#include <ts/dtreq.h>
#include "../dtask.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

/* The words of the next request and the last answer, as long as they are (dtask.h) */
static DTASK	g_dq;

/* The text of the last answer (DT_TAIL_TEXT), "" when it has none */
#define ANS_TEXT	dq_ans_text(&g_dq, DT_TAIL_TEXT)

#define MW_W		620		/* the window's panel */
#define MW_H		514
#define MW_ROWS		6		/* lines of what is under way and what came of it */
#define ROW_MAX		DT_MW_LINE_MAX
#define POLL_MS		200		/* how often a writing that runs is asked how it goes */

/* the panels and their parts */
#define PN_MAIN		1
#define PN_ASK		10		/* 書き込む */
#define P_DISK		1
#define P_IMAGE		2
#define P_PART		3
#define B_WRITE		30
#define B_LIST		31
#define B_STOP		32
#define B_END		34
#define P_LINE0		41
#define B_YES		101

#define MW_SETUP	0
#define MW_RUN		1
#define MW_DONE		2

static UI	mw;
static BOOL	g_quit = FALSE;

/* The media and the partitions of the one chosen, as many as the desktop says (malloc) */
static char	**mw_dname = NULL;			/* the media's device names */
static char	**mw_drows = NULL;			/* and their rows */
static BOOL	*mw_dbusy = NULL;
static INT	mw_dcap = 0;
static INT	mw_ndisk = 0, mw_sel = 0;
static char	**mw_prows = NULL;
static INT	mw_pcap = 0, mw_npart = 0;
static TS_UUID	mw_image;				/* the image, zero for none yet */
static BOOL	mw_has_image = FALSE;
static char	mw_itext[ROW_MAX];			/* its name and size */
static INT	mw_state = MW_SETUP;
static char	mw_line[MW_ROWS][ROW_MAX];

static void note( CONST char *s )
{
	char	b[ROW_MAX + 32];

	snprintf(b, sizeof(b), "mediawr: %s\n", s);
	DLOG(APP, (CONST UB *)b);
}

/* ---------------------------------------------------------------- the desktop */

/* What op asks, with its numbers, the image as target and a medium's name; the answer in *an */
static ER ask( UINT op, INT x, INT y, CONST char *name, T_DTANS *an, INT wait_ms )
{
	T_DTREQ	rq;

	memset(&rq, 0, sizeof(rq));
	memset(an, 0, sizeof(*an));
	rq.req = DT_RQ_MEDIAWR;
	rq.recno = (INT)op;
	rq.grab_x = x;
	rq.grab_y = y;
	if ( mw_has_image ) rq.target = mw_image;
	if ( name != NULL ) (void)dq_part(&g_dq, DT_TAIL_NAME, (CONST UB *)name, -1);
	return dq_ask(&g_dq, &rq, an, &mw.win, wait_ms);
}

/* ---------------------------------------------------------------- words */

static void line_set( INT i, CONST char *s )
{
	if ( i >= 0 && i < MW_ROWS ) snprintf(mw_line[i], sizeof(mw_line[i]), "%s", s);
}

static void lines_clear( void )
{
	INT	i;

	for ( i = 0; i < MW_ROWS; i++ ) mw_line[i][0] = 0;
}

/* The words before the tab and after it, each whole in memory of its own; FALSE without memory */
static BOOL split_dup( CONST UB *t, char **p_a, char **p_b )
{
	INT	i = 0;

	while ( t[i] != 0 && t[i] != '\t' ) i++;
	*p_a = (char *)malloc((size_t)i + 1);
	*p_b = strdup((CONST char *)t + ( ( t[i] == '\t' ) ? i + 1 : i ));
	if ( *p_a == NULL || *p_b == NULL ) {
		free(*p_a);
		free(*p_b);
		*p_a = *p_b = NULL;
		return FALSE;
	}
	memcpy(*p_a, t, (size_t)i);
	( *p_a )[i] = 0;
	return TRUE;
}

/* Room for one more of n entries of esz bytes in *pp (cap of them), doubled when full */
static BOOL grow( void **pp, INT *cap, INT n, size_t esz )
{
	void	*q;
	INT	c;

	if ( n < *cap ) return TRUE;
	c = ( *cap > 0 ) ? *cap * 2 : 8;
	q = realloc(*pp, esz * (size_t)c);
	if ( q == NULL ) return FALSE;
	*pp = q;
	*cap = c;
	return TRUE;
}

/* The lines of what grab_x of DT_MW_LINE says, from the first */
static void lines_take( INT which )
{
	T_DTANS	an;
	INT	i, n = MW_ROWS;

	lines_clear();
	for ( i = 0; i < n && i < MW_ROWS; i++ ) {
		if ( ask(DT_MW_LINE, which, i, NULL, &an, 3000) < E_OK ) break;
		n = (INT)an.how;
		line_set(i, (CONST char *)ANS_TEXT);
	}
}

static void setup_lines( void )
{
	lines_clear();
	line_set(0, mw_has_image ? "書き込み先の媒体を選んで、〈書き込む〉を押してください。"
		 : "書き込むイメージの実身の仮身を、このウインドウに置いてください。");
	line_set(1, "媒体の全体を書き換えます。媒体にある区画と中身はすべて消えます。");
	line_set(2, "システムが動いているディスクと内蔵のディスクは、一覧に出ません。");
	line_set(3, "使用中の媒体は、ディスク操作の〈切り離し〉で外してから書き込みます。");
	line_set(4, "書き込みには管理者の権限が要ります。書いたあと読み返して照合します。");
	if ( mw_ndisk == 0 ) line_set(5, "書き込める媒体がありません。挿してから〈媒体の一覧を更新〉を押してください。");
}

/* ---------------------------------------------------------------- the lists */

/* The partitions of the medium chosen */
static void list_parts( void )
{
	T_DTANS	an;
	INT	i, n = 1;

	for ( i = 0; i < mw_npart; i++ ) free(mw_prows[i]);
	mw_npart = 0;
	for ( i = 0; mw_sel < mw_ndisk && i < n; i++ ) {
		if ( ask(DT_MW_PART, mw_sel, i, NULL, &an, 10000) < E_OK ) break;
		n = (INT)an.how;
		if ( !grow((void **)&mw_prows, &mw_pcap, i, sizeof(char *)) ) break;
		mw_prows[i] = strdup((CONST char *)ANS_TEXT);
		if ( mw_prows[i] == NULL ) break;
		mw_npart++;
	}
	ui_names(&mw, P_PART, (CONST char *const *)mw_prows, mw_npart);
	ui_set_value(&mw, P_PART, 0);
}

/* The media that may be written, read again */
static void list_disks( void )
{
	T_DTANS	an;
	INT	i, n = 1, c1, c2;
	char	b[32];

	for ( i = 0; i < mw_ndisk; i++ ) {
		free(mw_dname[i]);
		free(mw_drows[i]);
	}
	mw_ndisk = 0;
	for ( i = 0; i < n; i++ ) {
		if ( ask(DT_MW_DISK, i, 0, NULL, &an, 30000) < E_OK ) break;
		n = (INT)an.how;
		c1 = c2 = mw_dcap;
		if ( !grow((void **)&mw_dname, &c1, i, sizeof(char *)) || !grow((void **)&mw_dbusy, &c2, i, sizeof(BOOL))
		  || !grow((void **)&mw_drows, &mw_dcap, i, sizeof(char *))
		  || !split_dup(ANS_TEXT, &mw_dname[i], &mw_drows[i]) ) {
			note("no memory for the media");
			break;
		}
		mw_dbusy[i] = (BOOL)( ( an.flags & DT_F_MW_BUSY ) != 0 );
		mw_ndisk++;
	}
	if ( mw_sel >= mw_ndisk ) mw_sel = 0;
	ui_names(&mw, P_DISK, (CONST char *const *)mw_drows, mw_ndisk);
	ui_set_value(&mw, P_DISK, ( mw_ndisk > 0 ) ? mw_sel + 1 : 0);
	list_parts();
	snprintf(b, sizeof(b), "%d media", mw_ndisk);
	note(b);
}

/* ---------------------------------------------------------------- the image */

/* The object u taken as the image when it is one: TRUE; why not in the lines */
static BOOL take_image( CONST TS_UUID *u )
{
	TS_UUID	was = mw_image;
	BOOL	had = mw_has_image;
	T_DTANS	an;
	char	*nm, *sz, b[ROW_MAX + 16];
	ER	er;

	mw_image = *u;
	mw_has_image = TRUE;
	er = ask(DT_MW_IMAGE, 0, 0, NULL, &an, 10000);
	if ( er < E_OK || an.how != 0 ) {
		lines_clear();
		line_set(0, ( er == E_OACV ) ? "この実身を読む権限がありません。"
			 : ( er < E_OK ) ? "イメージの実身を調べられませんでした。" : (CONST char *)ANS_TEXT);
		mw_image = was;
		mw_has_image = had;
		snprintf(b, sizeof(b), "not an image (%d)", (INT)( ( er < E_OK ) ? er : (ER)an.how ));
		note(b);
		return FALSE;
	}
	if ( split_dup(ANS_TEXT, &nm, &sz) ) {
		snprintf(mw_itext, sizeof(mw_itext), "%s  (%s)", nm, sz);
		free(nm);
		free(sz);
	} else {
		snprintf(mw_itext, sizeof(mw_itext), "%s", (CONST char *)ANS_TEXT);
	}
	snprintf(b, sizeof(b), "image %s", mw_itext);
	note(b);
	return TRUE;
}

/* Links put on the window: the first one's object taken as the image */
static void drop_in( void )
{
	T_OBDROP	*d = ui_drop(&mw);

	if ( d == NULL ) return;
	if ( mw_state == MW_RUN ) {
		ui_drop_answer(&mw, d, OB_DR_REFUSE, "イメージ書込み: 書き込みの最中です");
		return;
	}
	if ( !take_image(&d->v[0].target) ) {
		ui_drop_answer(&mw, d, OB_DR_REFUSE, "イメージ書込み: イメージとして書き込めない実身です");
		return;
	}
	ui_drop_answer(&mw, d, OB_DR_ACCEPT, "イメージ書込み: 書き込むイメージにしました");
	mw_state = MW_SETUP;
	setup_lines();
}

/* ---------------------------------------------------------------- the window */

static void keep_choice( void )
{
	INT	i;

	if ( mw_state == MW_RUN ) return;
	i = ui_value(&mw, P_DISK);
	if ( i >= 1 && i <= mw_ndisk && i - 1 != mw_sel ) {
		mw_sel = i - 1;
		list_parts();
	}
}

/* The window's parts set from what it shows now */
static void show( void )
{
	BOOL	run = (BOOL)( mw_state == MW_RUN );
	INT	i;

	ui_set_text(&mw, P_IMAGE, mw_has_image ? mw_itext : "(イメージの実身の仮身を、このウインドウに置いてください)");
	ui_off(&mw, P_DISK, run);
	ui_off(&mw, P_PART, run);
	ui_off(&mw, B_LIST, run);
	ui_off(&mw, B_WRITE, (BOOL)( run || mw_ndisk == 0 || !mw_has_image ));
	ui_off(&mw, B_STOP, (BOOL)!run);
	ui_off(&mw, B_END, run);
	for ( i = 0; i < MW_ROWS; i++ ) {
		ui_set_text(&mw, P_LINE0 + i, ( mw_line[i][0] != 0 ) ? mw_line[i] : " ");
	}
}

/* ---------------------------------------------------------------- writing */

/* The question before the plan kept is done, a line to a row: TRUE for the button that agrees */
static BOOL confirm( INT nline )
{
	T_DTANS		an;
	static char	l[DT_MW_ROWS][ROW_MAX];
	CONST char	*lines[DT_MW_ROWS];
	INT		i, a, n = 0;
	char		b[32];

	for ( i = 0; i < nline && i < DT_MW_ROWS; i++ ) {
		if ( ask(DT_MW_LINE, DT_MW_L_ASK, i, NULL, &an, 3000) < E_OK ) break;
		snprintf(l[i], sizeof(l[i]), "%s", (CONST char *)ANS_TEXT);
		lines[i] = l[i];
		n++;
	}
	for ( i = n; i < DT_MW_ROWS; i++ ) lines[i] = " ";
	note("ask");
	a = ui_ask(&mw, PN_ASK, lines, DT_MW_ROWS);
	snprintf(b, sizeof(b), "answered %d", ( a == B_YES ) ? 1 : 0);
	note(b);
	return (BOOL)( a == B_YES );
}

static void start( void )
{
	T_DTANS	an;
	ER	er;
	char	b[ROW_MAX + 32];

	keep_choice();
	if ( mw_state == MW_RUN || mw_ndisk == 0 || mw_sel >= mw_ndisk ) return;
	if ( !mw_has_image ) {
		lines_clear();
		line_set(0, "書き込むイメージの実身の仮身を、このウインドウに置いてください。");
		show();
		return;
	}
	er = ask(DT_MW_PLAN, 0, 0, mw_dname[mw_sel], &an, 60000);
	snprintf(b, sizeof(b), "plan %s: %d", mw_dname[mw_sel], (INT)( ( er < E_OK ) ? er : (ER)an.how ));
	note(b);
	if ( er < E_OK || an.how != 0 ) {
		lines_clear();
		line_set(0, ( er < E_OK ) ? "媒体を調べられませんでした。" : (CONST char *)ANS_TEXT);
		show();
		return;
	}
	if ( !confirm(an.look.w) ) return;
	/* the administrator's rights: the desktop asks for the password when the program has them not */
	er = ask(DT_MW_RUN, 0, 0, NULL, &an, 10 * 60 * 1000);
	snprintf(b, sizeof(b), "run %d", (INT)er);
	note(b);
	if ( er < E_OK ) {
		lines_clear();
		if ( er == E_OACV ) {
			ts_no_right("イメージの書き込みを");
			line_set(0, "管理者の権限がないため、書き込みませんでした。");
		} else if ( er == E_ABORT ) {
			line_set(0, "書き込みを取りやめました。媒体は書き換えていません。");
		} else if ( er == E_BUSY ) {
			line_set(0, "媒体が使用中のため書き込めません。開いているプログラムを閉じてください。");
		} else {
			line_set(0, "媒体が変わったため書き込めません。媒体の一覧を更新してください。");
		}
		show();
		return;
	}
	mw_state = MW_RUN;
	note("started");
	lines_take(DT_MW_L_RUN);
	show();
}

static void stop( void )
{
	T_DTANS	an;

	if ( mw_state != MW_RUN ) return;
	note("stop");
	(void)ask(DT_MW_STOP, 0, 0, NULL, &an, 3000);
}

/* The writing followed: the lines again as it goes, and what came of it at the end */
static void follow( void )
{
	T_DTANS	an;
	char	b[32];

	if ( mw_state != MW_RUN ) return;
	if ( ask(DT_MW_STATE, 0, 0, NULL, &an, 3000) < E_OK ) return;
	if ( ( an.flags & DT_F_MW_OVER ) != 0 ) {
		mw_state = MW_DONE;
		/* the media again: what was written may be other partitions */
		list_disks();
		lines_take(DT_MW_L_RESULT);
		show();
		snprintf(b, sizeof(b), "finished %d", (INT)an.look.w);
		note(b);
		return;
	}
	lines_take(DT_MW_L_RUN);
	show();
}

/* ---------------------------------------------------------------- the menu */

static BOOL is_code( CONST T_MNSEL *sel, CONST char *code )
{
	return (BOOL)( strcmp((CONST char *)sel->code, code) == 0 );
}

static BOOL closing( void )
{
	if ( mw_state == MW_RUN ) {
		(void)wm_msg_put("イメージ書込み: 書き込みが終わるまで閉じられません。止めるには〈中止〉を押してください");
		return FALSE;
	}
	return TRUE;
}

static void menu( CONST T_OBNTM *m )
{
	TS_UUID	def;
	T_MNSEL	sel;
	ID	mid;
	BOOL	chosen, run = (BOOL)( mw_state == MW_RUN );

	if ( ui_uuid(SYSDEF_MENU_MEDIAWR, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	keep_choice();
	(void)mn_chg_atr(mid, NULL, "mediawr.write", ( run || mw_ndisk == 0 || !mw_has_image ) ? MN_GREY : 0);
	(void)mn_chg_atr(mid, NULL, "mediawr.stop", run ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "mediawr.list", run ? MN_GREY : 0);
	(void)mn_chg_atr(mid, NULL, "close", run ? MN_GREY : 0);
	chosen = (BOOL)( mn_pop_men(mid, mw.kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( !chosen ) return;
	if ( is_code(&sel, "close") ) {
		if ( closing() ) g_quit = TRUE;
	} else if ( is_code(&sel, "mediawr.write") ) {
		start();
	} else if ( is_code(&sel, "mediawr.stop") ) {
		stop();
	} else if ( is_code(&sel, "mediawr.list") && !run ) {
		list_disks();
		mw_state = MW_SETUP;
		setup_lines();
		show();
	}
}

/* ---------------------------------------------------------------- the window's notices */

static void event( CONST T_OBNTM *m )
{
	INT	num;

	switch ( ui_event(&mw, m, &num) ) {
	case UI_EV_CLOSE:
		if ( closing() ) g_quit = TRUE;
		break;
	case UI_EV_MENU:
		menu(m);
		break;
	case UI_EV_KEY:
		/* 閉じる's E is the only letter the menu's items have */
		if ( ( m->mods & ( HID_MOD_LCTRL | HID_MOD_RCTRL ) ) != 0 ) {
			UB	c = wm_key_char(m->code, 0);

			if ( ( c == 'e' || c == 'E' ) && closing() ) g_quit = TRUE;
		}
		break;
	case UI_EV_DROP:
		drop_in();
		show();
		break;
	case UI_EV_BUTTON:
		if ( num == B_WRITE ) start();
		else if ( num == B_STOP ) stop();
		else if ( num == B_LIST && mw_state != MW_RUN ) {
			list_disks();
			mw_state = MW_SETUP;
			setup_lines();
			show();
		} else if ( num == B_END && closing() ) g_quit = TRUE;
		break;
	case UI_EV_CHANGE:
		keep_choice();
		show();
		break;
	default:
		break;
	}
}

int main( void )
{
	T_OBNTM	m;
	T_DTANS	an;
	TS_UUID	arg, none;
	INT	wx = 0, wy = 0;
	BOOL	running;
	char	b[32];

	memset(&none, 0, sizeof(none));
	memset(&arg, 0, sizeof(arg));
	/* started on a link (実行): its object is the image */
	if ( ts_get_arg(&arg, sizeof(arg)) < (SZ)sizeof(TS_UUID) ) memset(&arg, 0, sizeof(arg));
	/* a writing that runs, from before this program was started: followed */
	running = (BOOL)( ask(DT_MW_STATE, 0, 0, NULL, &an, 3000) >= E_OK && ( an.flags & DT_F_MW_RUN ) != 0 );
	wm_new_centre(MW_W + 24, MW_H + 40, &wx, &wy);	/* the frame round it, on the screen new windows open on */
	ui_icon(SYSDEF_PROG_MEDIAWR);
	ui_shows(SYSDEF_PROG_MEDIAWR);
	ui_attr(UI_ATTR_HIDDEN);
	if ( ui_open(&mw, SYSDEF_BOX_MEDIAWR, PN_MAIN, wx, wy) < E_OK ) {
		note("no window");
		return 1;
	}
	if ( running ) {
		mw_state = MW_RUN;
		lines_take(DT_MW_L_RUN);
	} else {
		list_disks();
		setup_lines();
		if ( memcmp(&arg, &none, sizeof(arg)) != 0 && take_image(&arg) ) setup_lines();
	}
	show();
	ui_reveal(&mw);
	snprintf(b, sizeof(b), "opened %d", mw_ndisk);
	note(b);
	while ( !g_quit ) {
		/* while the writing runs, how it goes is asked a few times a second */
		ER	er = ui_wait(&mw, &m, ( mw_state == MW_RUN ) ? POLL_MS : TMO_FEVR);

		if ( er >= E_OK ) event(&m);
		follow();
	}
	ui_close(&mw);
	note("closed");
	return 0;
}
