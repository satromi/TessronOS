/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sndmix.c
 *	音量ミキサー: the accessory (design 11.6, 6.5.6)
 *
 *	The sound device's mixer, as its object shows it (OB_SND_MIX) and
 *	takes it (OB_SND_MIXSET):
 *
 *	  全体		    the output the sound plays on, the volume of the
 *			    left and of the right, 消音, and 左右をそろえる,
 *			    with which a move of either takes the other along
 *	  マイク	    the input that records, or would (OB_SND_MIXIN):
 *			    what it is and how it takes its volume (機器で:
 *			    the hardware's amplifier, ソフトウェアで: the
 *			    samples multiplied), 録音中 while a program
 *			    records, its volume (50 as it comes), its level
 *			    as a meter, and 消音
 *	  アプリケーション  every program that has played on the device and
 *			    is still there, a row each: its icon, its name
 *			    with 再生中 while it plays, its volume and 消音
 *
 *	The window can be made taller and shorter; as many rows are shown as
 *	its work area has room for, and the rest are wound with the window's
 *	own scroll bar down its right side, or the wheel, as in any window.
 *	The panel's definition has a few rows; when the window is taller
 *	than they fill, the first row's parts are copied whole below the
 *	last (ui_clone, wm_panel_clone) as many times as more rows fit, and
 *	the panel is made as tall. A window made shorter again keeps them,
 *	hidden. The bar counts programs:
 *	everything there is is the list, what is shown the rows from the
 *	top one. The top row stays on the program it shows when programs
 *	come and go before it.
 *
 *	A change is written at once and so heard at once; the device keeps
 *	it for the next start by itself, a second after the last change.
 *	The page is read again when the device tells that the mixer changed
 *	(OB_E_CHANGE of OB_SND_MIX: a program come or gone, one that starts
 *	or stops playing, a volume set here or elsewhere -- システム環境設定's
 *	音量 is the whole's) and when the system object tells that the output
 *	changed (OB_SYS_SOUND); nothing is looked at between but the
 *	microphone's level, read every METER_MS while it records. A part the hand
 *	has just moved is left as the hand put it for a second, so that a
 *	reading does not pull it back mid-drag, and read again once the
 *	second is over.
 *
 *	Everything is the window manager's parts from the data box
 *	(SYSDEF_BOX_SNDMIX): volumes, switches, boxes, the icon part that
 *	shows a program object's icon; the level's meter is a volume that is
 *	shown and not to be worked. Nothing here draws.
 */

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ts/ui.h>
#include <ts/conf.h>
#include <ts/sysdef.h>
#include <ts/snd.h>
#include <ts/wm.h>
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define HOLD_MS		1000		/* a part just moved is left alone this long */
#define METER_MS	100		/* the microphone's level read this often while it records */
#define TEXT_MAX	4096

#define PN_MAIN		1
#define P_OUT		1
#define P_LEFT		2
#define P_LEFT_BOX	3
#define P_RIGHT		4
#define P_RIGHT_BOX	5
#define P_MUTE		6
#define P_LINK		7
#define P_MIC		8		/* the input, how, 録音中 */
#define P_MIC_VOL	9
#define P_MIC_BOX	10
#define P_MIC_LEVEL	11		/* the meter */
#define P_MIC_MUTE	12
#define ROW_TOP		366		/* where the first row is in the panel */
#define ROW_H		40
#define START_ROWS	5		/* rows the window opens with */
#define P_ROW(k)	( row_at[(k)] )	/* the first part of row k */
#define R_ICON		0
#define R_NAME		1
#define R_VOL		2
#define R_VOL_BOX	3
#define R_MUTE		4

LOCAL UI	ui;
LOCAL BOOL	closing;
LOCAL ID	dev = 0;		/* the sound device's object */
LOCAL SDMix	mix_none;		/* no mixer: nothing at all */
LOCAL SDMix	*mixp = &mix_none;	/* the mixer as last read: the whole and every program */
#define mix	(*mixp)
LOCAL UB	*mixv = NULL;		/* the same with every name whole (OB_SND_MIXV), NULL when not read */
LOCAL INT	top;			/* the program in the first row, from 0 */
LOCAL INT	vis = START_ROWS;	/* rows the work area has room for */
LOCAL UB	top_prog[16];		/* the program in the first row, to keep it there */
LOCAL INT	top_pid = -1;
LOCAL INT	said_vis = -1, said_top = -1, said_n = -1, said_pid = -2;	/* the list as last said */
LOCAL UD	hold_all;		/* the whole left as the hand put it until then, 0 not */
LOCAL UD	hold_mic;		/* the microphone */
LOCAL SDMixIn	mic;			/* the microphone as last read */
LOCAL INT	said_lv = -1;		/* its level's tenth as last told, for the tests */
LOCAL INT	said_rec = -1;		/* and whether it recorded */
/*
 * The rows of programs: those the panel's definition has (parts 100,
 * 110, ... up, counted as the panel opens) and those copied from the
 * first since (rows_more), nrow of them in tables with room for
 * row_room. Row k's parts are P_ROW(k) + R_ICON .. R_MUTE. Every
 * program is in the list, the rows show those from the top one.
 */
LOCAL INT	nrow = 0;
LOCAL INT	row_room = 0;
LOCAL INT	*row_at = NULL;		/* each row's first part */
LOCAL UD	*hold_row = NULL;	/* and each row */
LOCAL BOOL	rows_short = FALSE;	/* no more rows could be made: the window shows those there are */

/*
 * What the parts were last set to from the mixer. A reading sets a part
 * only when what the mixer says of it is other than that, or the row now
 * shows another program: a reading told of something else -- a program
 * come or gone, the click's own sound -- leaves a switch the hand has
 * just turned as it is, before the program has taken the turn.
 */
typedef struct {
	BOOL	set;
	UB	prog[16];
	INT	pid;
	UINT	vol, mute;
} SHOWN;

LOCAL SHOWN	shown_all;
LOCAL SHOWN	shown_mic;		/* pid: the kind, -1 no input */
LOCAL SHOWN	*shown_row = NULL;
LOCAL INT	shown_rows = -1;	/* rows shown, -1 not yet set */
LOCAL char	said[512];		/* what was last said of the programs */

/* ---------------------------------------------------------------- the device */

LOCAL ID dev_open( void )
{
	TS_UUID	u;
	INT	cnt = 0;

	if ( dev > 0 ) return dev;
	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, &u, 1, &cnt) < E_OK || cnt < 1 ) return E_NOEXS;
	dev = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE);
	return dev;
}

/*
 * A program's name, whole: from the mixer read with every name whole, the
 * entry of the same program and process; the fixed form's (cut at a
 * whole letter) when there is none
 */
LOCAL CONST UB *app_name( CONST SDMixApp *a )
{
	CONST SDMixes	*h = (CONST SDMixes *)mixv;
	CONST SDMixAppV	*e;
	UINT		k;

	if ( h != NULL ) {
		e = SND_MIXES_FIRST(h);
		for ( k = 0; k < h->napp && (CONST UB *)e + sizeof(SDMixAppV) <= mixv + h->size && e->size > 0; k++ ) {
			if ( memcmp(e->prog, a->prog, 16) == 0 && e->pid == a->pid ) return e->name;
			e = SND_MIXV_NEXT(e);
		}
	}
	return a->name;
}

/* The mixer with every name whole, read beside the fixed form; kept as it was when it cannot be */
LOCAL void mixv_read( void )
{
	UB	*b = NULL;
	INT	cap = 0, len = ui_key_all(dev, OB_SND_MIXV, 0, &b, &cap);

	if ( len >= (INT)sizeof(SDMixes) && (UINT)len >= ((SDMixes *)b)->size ) {
		free(mixv);
		mixv = b;
	} else {
		free(b);
		free(mixv);
		mixv = NULL;		/* a system before: the names of the fixed form */
	}
}

LOCAL BOOL mix_read( void )
{
	SZ	asz = 0;
	ER	er = E_NOEXS;
	LOCAL ER said_er = 1;

	if ( dev_open() > 0 ) {
		UB	*b = NULL;
		INT	cap = 0, len = ui_key_all(dev, OB_SND_MIX, 0, &b, &cap);

		er = ( len < 0 ) ? (ER)len : E_OK;
		asz = ( len < 0 ) ? 0 : len;
		if ( er >= E_OK && ( asz < (SZ)sizeof(SDMix)
				  || asz < (SZ)SND_MIX_SIZE(((SDMix *)b)->napp) ) ) er = E_OBJ;
		if ( er >= E_OK ) {
			if ( mixp != &mix_none ) free(mixp);
			mixp = (SDMix *)b;
			mixv_read();
		} else {
			free(b);
		}
	}
	if ( er < E_OK && er != said_er ) {
		char	s[80];

		snprintf(s, sizeof(s), "sndmix: the mixer not read (%d, %d bytes)\n", (INT)er, (INT)asz);
		DLOG(APP, (CONST UB *)s);
	}
	said_er = er;
	return (BOOL)( er >= E_OK );
}

/* The microphone as the device has it now; FALSE with no device or no answer */
LOCAL BOOL mic_read( void )
{
	SZ	asz = 0;

	memset(&mic, 0, sizeof(mic));
	if ( dev_open() <= 0 || ob_rea_rec(dev, OB_SND_MIXIN, 0, &mic, sizeof(mic), &asz) < E_OK
	  || asz < (SZ)sizeof(mic) ) {
		memset(&mic, 0, sizeof(mic));
		return FALSE;
	}
	return TRUE;
}

LOCAL ER mix_put( CONST SDMixSet *s )
{
	SZ	asz = 0;

	if ( dev_open() <= 0 ) return E_NOEXS;
	return ob_wri_rec(dev, OB_SND_MIXSET, 0, s, sizeof(*s), &asz);
}

/*
 * The output the sound plays on now, or would, for a person: allocated
 * as long as its name is (the device's list with the names whole,
 * OB_SND_OUTV), for the caller to free; NULL when there is no memory
 */
LOCAL char *out_name( void )
{
	SDOuts		*l;
	SDOutV		*e, *at = NULL;
	UB		*b = NULL;
	INT		cap = 0, len;
	UINT		k;
	CONST char	*nm, *head = NULL, *none = "";
	char		*out;
	SZ		room;

	if ( dev_open() <= 0 || ( len = ui_key_all(dev, OB_SND_OUTV, 0, &b, &cap) ) < (INT)sizeof(SDOuts) ) {
		free(b);
		return strdup("（なし）");
	}
	l = (SDOuts *)b;
	if ( (INT)l->size > len ) {
		l->n = 0;			/* cannot be: read whole */
	}
	for ( k = 0, e = SND_OUTS_FIRST(l); k < l->n && at == NULL; k++, e = SND_OUTV_NEXT(e) ) {
		if ( ( e->flags & SND_OF_PLAYING ) != 0 ) at = e;
	}
	for ( k = 0, e = SND_OUTS_FIRST(l); k < l->n && at == NULL; k++, e = SND_OUTV_NEXT(e) ) {
		if ( k > 0 && ( e->flags & SND_OF_NOSOUND ) == 0 ) at = e;	/* what 自動 would take */
	}
	if ( at == NULL ) {
		free(b);
		return strdup("（なし）");
	}
	nm = (CONST char *)SND_OUTV_NAME(at);
	switch ( at->kind ) {
	case SND_BE_USB:
		head = "ＵＳＢ：";
		none = "オーディオ機器";
		break;
	case SND_BE_I2S:
		head = "Ｉ２ＳのＤＡＣ（ＧＰＩＯ１８〜２１）";
		nm = "";
		break;
	case SND_BE_HDMI:
		head = ( strcmp((CONST char *)at->id, "hdmi1") == 0 ) ? "ＨＤＭＩ１：" : "ＨＤＭＩ０：";
		none = "画面";
		break;
	case SND_BE_HDA:
		head = "内蔵のサウンド：";
		none = "ＨＤオーディオ";
		break;
	case SND_BE_BT:
		head = "Ｂｌｕｅｔｏｏｔｈ：";
		none = "イヤホン";
		break;
	default:
		head = "（なし）";
		nm = "";
		break;
	}
	if ( nm[0] == 0 ) nm = none;
	room = strlen(head) + strlen(nm) + strlen("（いまは鳴っていません）") + 1;
	out = (char *)malloc(room);
	if ( out != NULL ) {
		snprintf(out, room, "%s%s%s", head, nm, ( ( at->flags & SND_OF_PLAYING ) == 0 ) ? "（いまは鳴っていません）" : "");
	}
	free(b);
	return out;
}

/* ---------------------------------------------------------------- the page */

LOCAL void vol_show( INT num, INT box, INT v )
{
	char	t[16];

	ui_set_range(&ui, num, v, SND_VOL_MAX, 0);
	snprintf(t, sizeof(t), "%d", v);
	ui_set_text(&ui, box, t);
}

/*
 * A level of 0 .. 32767 as the meter's 0 .. 100: -60 dB of full scale at
 * 0, full scale at 100, even steps of dB between (a halving is 6 dB, and
 * within one a straight line, which is near enough for the eye)
 */
LOCAL INT meter_of( UINT level )
{
	INT	l = (INT)level, db10 = 0;		/* tenths of a dB */

	if ( l <= 0 ) return 0;
	if ( l > 32767 ) l = 32767;
	while ( l < 16384 && db10 > -600 ) {
		l <<= 1;
		db10 -= 60;
	}
	db10 += ( l - 32767 ) * 60 / 16384;
	if ( db10 <= -600 ) return 0;
	return ( 600 + db10 ) * 100 / 600;
}

/* The microphone's meter, and 録音中 with what records, from what was last read */
LOCAL void mic_level( void )
{
	INT	pct = mic.recording ? meter_of(mic.level) : 0;

	ui_set_range(&ui, P_MIC_LEVEL, pct, 100, 0);
	if ( mic.recording && pct / 10 != said_lv ) {
		char	l[64];

		/* the meter's tenth, told as it changes, for the tests */
		said_lv = pct / 10;
		snprintf(l, sizeof(l), "sndmix: microphone level %d (%d)\n", pct, (INT)mic.level);
		DLOG(APP, (CONST UB *)l);
	} else if ( !mic.recording ) {
		said_lv = -1;
	}
}

/* The microphone's part of the page */
LOCAL void mic_show( void )
{
	char		t[160];
	CONST char	*what, *how;

	(void)mic_read();
	if ( !mic.have ) {
		ui_set_text(&ui, P_MIC, "（マイクがありません）");
	} else {
		what = ( mic.kind == SND_BE_USB ) ? "ＵＳＢのマイク"
		     : ( mic.kind == SND_BE_BT ) ? "Ｂｌｕｅｔｏｏｔｈ：イヤホンのマイク（通話）"
		     : ( mic.kind == SND_BE_I2S ) ? "Ｉ２Ｓの入力"
		     : ( mic.kind == SND_BE_HDA ) ? "内蔵のサウンド：マイク入力"
		     : "試験用の入力";
		how = ( mic.how == SND_MIC_HW ) ? "（機器で調整）" : "（ソフトウェアで調整）";
		snprintf(t, sizeof(t), "%s%s%s", what, how, mic.recording ? "　録音中" : "");
		ui_set_text(&ui, P_MIC, t);
	}
	ui_off(&ui, P_MIC_VOL, !mic.have);
	ui_off(&ui, P_MIC_MUTE, !mic.have);
	if ( ui_now() >= hold_mic && ( !shown_mic.set || shown_mic.pid != ( mic.have ? (INT)mic.kind : -1 )
				       || shown_mic.vol != mic.vol || shown_mic.mute != mic.mute ) ) {
		vol_show(P_MIC_VOL, P_MIC_BOX, (INT)mic.vol);
		ui_set_value(&ui, P_MIC_MUTE, mic.mute != 0);
		shown_mic.set = TRUE;
		shown_mic.pid = mic.have ? (INT)mic.kind : -1;
		shown_mic.vol = mic.vol;
		shown_mic.mute = mic.mute;
		snprintf(t, sizeof(t), "sndmix: microphone %s kind %d volume %d mute %d how %d recording %d\n",
			 mic.have ? "there" : "none", (INT)mic.kind, (INT)mic.vol, (INT)mic.mute, (INT)mic.how,
			 (INT)mic.recording);
		DLOG(APP, (CONST UB *)t);
	}
	if ( (INT)mic.recording != said_rec ) {
		/* told as it changes, for the tests */
		said_rec = (INT)mic.recording;
		snprintf(t, sizeof(t), "sndmix: microphone recording %d\n", said_rec);
		DLOG(APP, (CONST UB *)t);
	}
	mic_level();
}

LOCAL BOOL prog_none( CONST UB *p )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		if ( p[i] != 0 ) return FALSE;
	}
	return TRUE;
}

/* A program object's UUID as text, for the icon part; "" with none */
LOCAL void uuid_text( CONST UB *p, char *out )
{
	INT	i, at = 0;

	out[0] = 0;
	if ( prog_none(p) ) return;
	for ( i = 0; i < 16; i++ ) {
		if ( i == 4 || i == 6 || i == 8 || i == 10 ) out[at++] = '-';
		at += sprintf(out + at, "%02x", p[i]);
	}
}

/*
 * The keys a script names the parts of row k by, whatever row the
 * program comes to stand in (docs/design/10-display.md 10.11.5): the
 * program object's UUID (none: "system"), its process after a colon when
 * another row shows the same program, then a dot and what the part is
 */
LOCAL void row_keys( INT k, CONST SDMixApp *a, INT n )
{
	static CONST char *CONST what[R_MUTE + 1] = { "icon", "name", "vol", "volbox", "mute" };
	char	u[40], key[80];
	INT	f, j, same = 0;

	uuid_text(a->prog, u);
	for ( j = 0; j < n; j++ ) {
		if ( &mix.app[j] != a && memcmp(mix.app[j].prog, a->prog, 16) == 0 ) same++;
	}
	for ( f = R_ICON; f <= R_MUTE; f++ ) {
		if ( same > 0 ) {
			snprintf(key, sizeof(key), "%s:%d.%s", ( u[0] != 0 ) ? u : "system", (INT)a->pid, what[f]);
		} else {
			snprintf(key, sizeof(key), "%s.%s", ( u[0] != 0 ) ? u : "system", what[f]);
		}
		(void)ui_key(&ui, P_ROW(k) + f, key);
	}
}

LOCAL void row_show( INT k, BOOL on )
{
	INT	f;

	for ( f = R_ICON; f <= R_MUTE; f++ ) {
		ui_show(&ui, P_ROW(k) + f, on);
	}
}

/* Whether the panel has the part numbered num */
LOCAL BOOL has_part( INT num )
{
	INT	i;

	for ( i = 0; i < ui.np; i++ ) {
		if ( ui.p[i].num == num && ui.p[i].key > 0 ) return TRUE;
	}
	return FALSE;
}

/* Room in the tables of the rows for want rows, twice as large when short: FALSE without the memory */
LOCAL BOOL rows_room( INT want )
{
	INT	room = ( row_room > 0 ) ? row_room * 2 : 16, k;
	INT	*a;
	UD	*h;
	SHOWN	*s;

	if ( want <= row_room ) return TRUE;
	if ( room < want ) room = want;
	a = (INT *)realloc(row_at, sizeof(INT) * (size_t)room);
	if ( a == NULL ) return FALSE;
	row_at = a;
	h = (UD *)realloc(hold_row, sizeof(UD) * (size_t)room);
	if ( h == NULL ) return FALSE;
	hold_row = h;
	s = (SHOWN *)realloc(shown_row, sizeof(SHOWN) * (size_t)room);
	if ( s == NULL ) return FALSE;
	shown_row = s;
	for ( k = row_room; k < room; k++ ) {
		row_at[k] = 0;
		hold_row[k] = 0;
		memset(&shown_row[k], 0, sizeof(SHOWN));
	}
	row_room = room;
	return TRUE;
}

/*
 * The rows the panel's definition has: a row is there when every part
 * of it is. The tables of the rows made as long; FALSE without the memory
 * or without a row to copy more from.
 */
LOCAL BOOL rows_count( void )
{
	INT	k, f;

	for ( k = 0; ; k++ ) {
		for ( f = R_ICON; f <= R_MUTE && has_part(100 + k * 10 + f); f++ ) ;
		if ( f <= R_MUTE ) break;
		if ( !rows_room(k + 1) ) return FALSE;
		row_at[k] = 100 + k * 10;
	}
	nrow = k;
	return (BOOL)( nrow > 0 );
}

/*
 * Rows up to want: the first row's parts copied whole (ui_clone) one
 * row below the last each time, and the panel made as tall as its rows.
 * When the memory runs out the rows there are stay, and the rest of the
 * programs are wound to as before.
 */
LOCAL void rows_more( INT want )
{
	INT		map[R_MUTE + 1], f, made = 0, cnt;
	T_OBWPOS	wp;
	SZ		asz = 0;

	while ( nrow < want && !rows_short ) {
		if ( !rows_room(nrow + 1) ) {
			cnt = E_NOMEM;
		} else {
			cnt = ui_clone(&ui, P_ROW(0), R_MUTE + 1, 0, nrow * ROW_H, map);
		}
		for ( f = R_ICON; cnt >= 0 && f <= R_MUTE; f++ ) {
			if ( map[f] != map[R_ICON] + f ) cnt = E_OBJ;	/* a row is all its parts, in their order */
		}
		if ( cnt < 0 ) {
			char	l[80];

			rows_short = TRUE;
			snprintf(l, sizeof(l), "sndmix: no more rows than %d (%d)\n", nrow, cnt);
			DLOG(APP, (CONST UB *)l);
			if ( cnt == E_NOMEM ) {
				(void)wm_msg_put("メモリが足りないため、行を増やせません");
			}
			break;
		}
		row_at[nrow] = map[R_ICON];
		hold_row[nrow] = 0;
		memset(&shown_row[nrow], 0, sizeof(SHOWN));
		row_show(nrow, FALSE);		/* shown once a program is there */
		nrow++;
		made++;
	}
	if ( made == 0 ) return;
	shown_rows = -1;			/* every row's shown or hidden set again */
	/* the panel as tall as its rows, as the definition has it for its own */
	if ( ob_rea_rec(ui.pk, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK
	  && wp.bottom - wp.top < ROW_TOP + nrow * ROW_H + 8 ) {
		wp.bottom = wp.top + ROW_TOP + nrow * ROW_H + 8;
		(void)ob_wri_rec(ui.pk, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	}
	{
		char	l[48];

		snprintf(l, sizeof(l), "sndmix: the panel has %d rows\n", nrow);
		DLOG(APP, (CONST UB *)l);
	}
}

/* The rows the work area has room for, as many made as there is not */
LOCAL void rows_fit( void )
{
	INT	w, h;

	ui_work(&ui, &w, &h);
	vis = ( h - ROW_TOP ) / ROW_H;
	if ( vis < 1 ) vis = 1;
	if ( vis > nrow ) rows_more(vis);
	if ( vis > nrow ) vis = nrow;
}

/* The first row kept inside the list, the bar told, and which program is there remembered */
LOCAL void top_keep( INT n )
{
	if ( top > n - vis ) top = n - vis;
	if ( top < 0 ) top = 0;
	ui_bar(&ui, 0, n, top, ( top + vis < n ) ? top + vis : n);
	if ( top < n ) {
		memcpy(top_prog, mix.app[top].prog, 16);
		top_pid = mix.app[top].pid;
	} else {
		top_pid = -1;
	}
}

/* The program that was in the first row, found again in a list read anew */
LOCAL void top_find( INT n )
{
	INT	i;

	if ( top_pid < 0 ) return;
	for ( i = 0; i < n; i++ ) {
		if ( memcmp(mix.app[i].prog, top_prog, 16) == 0 && mix.app[i].pid == top_pid ) {
			top = i;
			return;
		}
	}
}

/* The page from the mixer as it is now */
LOCAL void fill( void )
{
	char	t[160], u[40], s[512];
	INT	k, n, at = 0, i, shown;

	if ( !mix_read() ) {
		if ( mixp != &mix_none ) free(mixp);
		mixp = &mix_none;
		ui_set_text(&ui, P_OUT, "（サウンドデバイスがありません）");
	} else {
		char	*o = out_name();

		ui_set_text(&ui, P_OUT, ( o != NULL ) ? o : "（メモリが足りません）");
		free(o);
	}
	if ( ui_now() >= hold_all && ( !shown_all.set || shown_all.vol != ( mix.lv << 16 | mix.rv )
				       || shown_all.mute != mix.mute ) ) {
		vol_show(P_LEFT, P_LEFT_BOX, (INT)mix.lv);
		vol_show(P_RIGHT, P_RIGHT_BOX, (INT)mix.rv);
		ui_set_value(&ui, P_MUTE, mix.mute != 0);
		shown_all.set = TRUE;
		shown_all.vol = mix.lv << 16 | mix.rv;
		shown_all.mute = mix.mute;
	}
	mic_show();
	n = (INT)mix.napp;
	top_find(n);
	top_keep(n);
	for ( k = 0; k < vis; k++ ) {
		SDMixApp	*a;

		i = top + k;
		if ( i >= n ) {
			break;
		}
		a = &mix.app[i];
		uuid_text(a->prog, u);
		if ( u[0] == 0 && a->pid == 0 ) {
			TS_UUID	snd;

			/* the system's own: the icon of システムの音 */
			if ( ob_fnd_sys(SYSROLE_SOUNDS, SYSDEF_SND_BOX, &snd) >= E_OK ) uuid_text(snd.b, u);
		}
		ui_set_text(&ui, P_ROW(k) + R_ICON, u);
		/* two of the same name (started from one file) are told apart by their process */
		{
			INT	j, same = 0;

			for ( j = 0; j < n; j++ ) {
				if ( j != i && strcmp((CONST char *)app_name(&mix.app[j]), (CONST char *)app_name(a)) == 0 ) same++;
			}
			if ( same > 0 && a->pid > 0 ) {
				snprintf(t, sizeof(t), "%s（%d）%s", (CONST char *)app_name(a), (INT)a->pid,
					 ( a->playing > 0 ) ? "　再生中" : "");
			} else {
				snprintf(t, sizeof(t), "%s%s", (CONST char *)app_name(a), ( a->playing > 0 ) ? "　再生中" : "");
			}
		}
		ui_set_text(&ui, P_ROW(k) + R_NAME, t);
		if ( !shown_row[k].set || memcmp(shown_row[k].prog, a->prog, 16) != 0 || shown_row[k].pid != a->pid ) {
			row_keys(k, a, n);	/* the row shows another program */
		}
		if ( ui_now() >= hold_row[k] ) {
			SHOWN	*w = &shown_row[k];

			if ( !w->set || memcmp(w->prog, a->prog, 16) != 0 || w->pid != a->pid
			  || w->vol != a->vol || w->mute != a->mute ) {
				vol_show(P_ROW(k) + R_VOL, P_ROW(k) + R_VOL_BOX, (INT)a->vol);
				ui_set_value(&ui, P_ROW(k) + R_MUTE, a->mute != 0);
				w->set = TRUE;
				memcpy(w->prog, a->prog, 16);
				w->pid = a->pid;
				w->vol = a->vol;
				w->mute = a->mute;
			}
		}
	}
	shown = ( n - top < vis ) ? n - top : vis;
	if ( shown < 0 ) shown = 0;
	for ( k = shown; k < nrow; k++ ) shown_row[k].set = FALSE;	/* set again when shown again */
	if ( shown != shown_rows ) {
		for ( k = 0; k < nrow; k++ ) row_show(k, k < shown);
		shown_rows = shown;
	}
	for ( i = 0; i < n; i++ ) {
		SDMixApp	*a = &mix.app[i];

		at += snprintf(s + at, sizeof(s) - at, "%s %d %d %d; ", (CONST char *)app_name(a),
			       (INT)a->vol, (INT)a->mute, (INT)a->playing);
		if ( at >= (INT)sizeof(s) - 1 ) at = (INT)sizeof(s) - 1;
	}
	s[at] = 0;
	if ( vis != said_vis || top != said_top || n != said_n || top_pid != said_pid ) {
		char	l[80];

		/* where the list is wound and which process is first, told when it changes, for the tests */
		said_vis = vis;
		said_top = top;
		said_n = n;
		said_pid = top_pid;
		snprintf(l, sizeof(l), "sndmix: rows %d from %d of %d, pid %d first\n", vis, top, n, top_pid);
		DLOG(APP, (CONST UB *)l);
	}
	if ( strcmp(s, said) != 0 ) {
		char	l[600];

		/* told when it changes, for the tests of the screen */
		snprintf(said, sizeof(said), "%s", s);
		snprintf(l, sizeof(l), "sndmix: %d programs: %s\n", n, s);
		DLOG(APP, (CONST UB *)l);
	}
}

/* The list wound so that program first is in the first row */
LOCAL void wind( INT first )
{
	INT	k;

	top = first;
	top_keep((INT)mix.napp);	/* the program now first is the one kept first */
	for ( k = 0; k < nrow; k++ ) hold_row[k] = 0;
	fill();
}

/* The window made larger or smaller: as many rows as there is room for */
LOCAL void resized( void )
{
	INT	w, h, was = vis;
	T_OBWPOS wp;
	SZ	asz = 0;

	ui_work(&ui, &w, &h);
	/* never so short that no row is left */
	if ( h < ROW_TOP + ROW_H && ob_rea_rec(ui.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		wp.bottom += ROW_TOP + ROW_H - h;
		(void)ob_wri_rec(ui.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	}
	rows_fit();
	if ( vis != was ) {
		wind(top);
	}
}

/* ---------------------------------------------------------------- what is done */

LOCAL void all_set( INT moved )
{
	SDMixSet	s;
	INT		l = ui_value(&ui, P_LEFT), r = ui_value(&ui, P_RIGHT);
	char		t[96];
	ER		er;

	if ( l < 0 ) l = 0;
	if ( l > SND_VOL_MAX ) l = SND_VOL_MAX;
	if ( r < 0 ) r = 0;
	if ( r > SND_VOL_MAX ) r = SND_VOL_MAX;
	if ( ui_value(&ui, P_LINK) != 0 ) {
		/* the two together: the other follows the one moved */
		if ( moved == P_LEFT ) {
			r = l;
			vol_show(P_RIGHT, P_RIGHT_BOX, r);
		} else if ( moved == P_RIGHT ) {
			l = r;
			vol_show(P_LEFT, P_LEFT_BOX, l);
		}
	}
	snprintf(t, sizeof(t), "%d", l);
	ui_set_text(&ui, P_LEFT_BOX, t);
	snprintf(t, sizeof(t), "%d", r);
	ui_set_text(&ui, P_RIGHT_BOX, t);
	memset(&s, 0, sizeof(s));
	s.what = SND_MIX_ALL;
	s.lv = (UW)l;
	s.rv = (UW)r;
	s.mute = ( ui_value(&ui, P_MUTE) != 0 );
	er = mix_put(&s);
	hold_all = ui_now() + HOLD_MS;
	snprintf(t, sizeof(t), "sndmix: whole %d %d mute %d (%d)\n", l, r, (INT)s.mute, (INT)er);
	DLOG(APP, (CONST UB *)t);
}

LOCAL void mic_set( void )
{
	SDMixSet	s;
	INT		v = ui_value(&ui, P_MIC_VOL);
	char		t[96];
	ER		er;

	if ( v < 0 ) v = 0;
	if ( v > SND_VOL_MAX ) v = SND_VOL_MAX;
	snprintf(t, sizeof(t), "%d", v);
	ui_set_text(&ui, P_MIC_BOX, t);
	memset(&s, 0, sizeof(s));
	s.what = SND_MIX_IN;
	s.pid = SND_MIC_NOW;
	s.lv = s.rv = (UINT)v;
	s.mute = ( ui_value(&ui, P_MIC_MUTE) != 0 );
	er = mix_put(&s);
	hold_mic = ui_now() + HOLD_MS;
	snprintf(t, sizeof(t), "sndmix: microphone %d mute %d (%d)\n", v, (INT)s.mute, (INT)er);
	DLOG(APP, (CONST UB *)t);
}

LOCAL void row_set( INT k )
{
	INT		i = top + k, v;
	SDMixApp	*a;
	SDMixSet	s;
	char		t[160];
	ER		er;

	if ( k < 0 || k >= vis || i >= (INT)mix.napp ) return;
	a = &mix.app[i];
	v = ui_value(&ui, P_ROW(k) + R_VOL);
	if ( v < 0 ) v = 0;
	if ( v > SND_VOL_MAX ) v = SND_VOL_MAX;
	snprintf(t, sizeof(t), "%d", v);
	ui_set_text(&ui, P_ROW(k) + R_VOL_BOX, t);
	memset(&s, 0, sizeof(s));
	s.what = SND_MIX_APP;
	memcpy(s.prog, a->prog, 16);
	s.pid = a->pid;
	s.lv = s.rv = (UW)v;
	s.mute = ( ui_value(&ui, P_ROW(k) + R_MUTE) != 0 );
	er = mix_put(&s);
	a->vol = s.lv;
	a->mute = s.mute;
	hold_row[k] = ui_now() + HOLD_MS;
	snprintf(t, sizeof(t), "sndmix: %s %d mute %d (%d)\n", (CONST char *)a->name, v, (INT)s.mute, (INT)er);
	DLOG(APP, (CONST UB *)t);
}

LOCAL void changed( INT id )
{
	INT	k;

	if ( id == P_LEFT || id == P_RIGHT || id == P_MUTE ) {
		all_set(id);
		return;
	}
	if ( id == P_MIC_VOL || id == P_MIC_MUTE ) {
		mic_set();
		return;
	}
	for ( k = 0; k < nrow; k++ ) {
		if ( id == P_ROW(k) + R_VOL || id == P_ROW(k) + R_MUTE ) {
			row_set(k);
			return;
		}
	}
}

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

	if ( ui_uuid(SYSDEF_MENU_SNDMIX, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	chosen = (BOOL)( mn_pop_men(mid, ui.kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( !chosen ) return;
	if ( is_code(&sel, "close") ) {
		closing = TRUE;
	} else if ( is_code(&sel, "again") ) {
		fill();
	}
}

/* When the first part left as the hand put it is to be read again, 0 none */
LOCAL UD hold_next( void )
{
	UD	at = 0;
	INT	k;

	if ( hold_all != 0 ) at = hold_all;
	if ( hold_mic != 0 && ( at == 0 || hold_mic < at ) ) at = hold_mic;
	for ( k = 0; k < nrow; k++ ) {
		if ( hold_row[k] != 0 && ( at == 0 || hold_row[k] < at ) ) at = hold_row[k];
	}
	return at;
}

/* The parts whose second is over: no more left alone */
LOCAL void hold_over( void )
{
	UD	now = ui_now();
	INT	k;

	if ( hold_all != 0 && now >= hold_all ) hold_all = 0;
	if ( hold_mic != 0 && now >= hold_mic ) hold_mic = 0;
	for ( k = 0; k < nrow; k++ ) {
		if ( hold_row[k] != 0 && now >= hold_row[k] ) hold_row[k] = 0;
	}
}

#define NTF_MIX		12		/* the id of the notices of the mixer */
#define NTF_OUT		13		/* and of what plays sound (the system object) */

/*
 * The mixer and the output watched, asked before the page is first read
 * so that nothing that changes after that read goes untold
 */
LOCAL ID mix_watch( void )
{
	T_OBNTF	req;
	TS_UUID	u;
	ID	k = 0;

	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = NTF_MIX;
	if ( dev_open() > 0 ) (void)ob_ntf_evt(dev, OB_SND_MIX, &req, ui.port);
	req.id = NTF_OUT;
	if ( ui_uuid(SYSDEF_SYSTEM, &u) >= E_OK && ( k = ob_opn_obj(&u, OB_OP_ATRRD) ) > 0
	  && ob_ntf_evt(k, OB_SYS_SOUND, &req, ui.port) <= 0 ) {
		ob_cls_obj(k);
		k = 0;
	}
	return ( k > 0 ) ? k : 0;
}

/*
 * What plays sound, the record the output's notice is of, read whole: a
 * change after this read is told again (the page names the output from
 * the device's own list, OB_SND_OUTV)
 */
LOCAL void out_read( void )
{
	TS_UUID	u;
	UB	*b = NULL;

	if ( ui_uuid(SYSDEF_SYSTEM, &u) >= E_OK ) (void)ui_rec_all(&u, OB_SYS_SOUND, 0, &b);
	free(b);
}

int main( void )
{
	T_OBNTM	m;
	SZ	asz = 0;
	INT	id, ev;
	ID	ksys;
	BOOL	told;

	ui_icon(SYSDEF_PROG_SNDMIX);
	ui_attr(WM_ATTR_RESIZE | WM_ATTR_RBAR | UI_ATTR_HIDDEN);	/* filled hidden, and shown once (ui_reveal) */
	if ( ui_open(&ui, SYSDEF_BOX_SNDMIX, PN_MAIN, wm_new_x(200), wm_new_y(100)) < E_OK ) {
		DLOG(APP, (CONST UB *)"sndmix: no window\n");
		return 1;
	}
	if ( !rows_count() ) {
		DLOG(APP, (CONST UB *)"sndmix: no memory for the rows\n");
		(void)wm_msg_put("メモリが足りないため、音量ミキサーを開けません");
		ui_close(&ui);
		return 1;
	}
	{
		char	l[48];

		snprintf(l, sizeof(l), "sndmix: the panel has %d rows\n", nrow);
		DLOG(APP, (CONST UB *)l);
	}
	/* opened with START_ROWS rows; the panel has more, for a taller window */
	{
		T_OBWPOS	wp;

		if ( ob_rea_rec(ui.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
			wp.bottom -= ( wp.wbottom - wp.wtop ) - ( ROW_TOP + START_ROWS * ROW_H + 8 );
			/* a panel taller than the screen had the window put higher: back where it was asked, once it fits */
			if ( wp.top < 100 && wp.bottom + ( 100 - wp.top ) <= wp.sh ) {
				wp.bottom += 100 - wp.top;
				wp.top = 100;
			}
			(void)ob_wri_rec(ui.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
		}
	}
	rows_fit();
	ksys = mix_watch();
	out_read();
	fill();
	ui_reveal(&ui);
	DLOG(APP, (CONST UB *)"sndmix: ready\n");

	/* until something is told, or a part's second of being left alone is over */
	while ( !closing ) {
		UD	hold_at = hold_next(), lv_at = 0, at = hold_at;

		if ( mic.recording ) {
			/* the level read again soon: the earlier of that and the part's second */
			lv_at = ui_now() + METER_MS;
			if ( at == 0 || lv_at < at ) at = lv_at;
		}
		told = FALSE;
		for ( TMO tmo = ( at != 0 ) ? ui_left(at) : TMO_FEVR;
		      !closing && ui_wait(&ui, &m, tmo) >= E_OK; tmo = TMO_POL ) {
			if ( m.id == NTF_MIX || m.id == NTF_OUT ) {
				if ( m.id == NTF_OUT ) out_read();
				told = TRUE;		/* the mixer or the output changed: read once the notices are taken */
				continue;
			}
			ev = ui_event(&ui, &m, &id);
			switch ( ev ) {
			case UI_EV_CLOSE:
				closing = TRUE;
				break;
			case UI_EV_MENU:
				menu(&m);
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
			case UI_EV_WHEEL:
				wind(top - id);		/* a notch away from the person: up the list */
				break;
			case UI_EV_SCROLL:
				wind(id);
				break;
			case UI_EV_SIZE:
				resized();
				break;
			default:
				break;
			}
		}
		if ( closing ) break;
		if ( hold_at != 0 && ui_now() >= hold_at ) {
			hold_over();
			told = TRUE;		/* what a part left alone shows, read again */
		}
		if ( told ) {
			fill();
		} else if ( lv_at != 0 && ui_now() >= lv_at ) {
			(void)mic_read();	/* only the level: what else changed is told */
			mic_level();
			if ( !mic.recording ) fill();
		}
	}
	if ( ksys > 0 ) ob_cls_obj(ksys);
	if ( dev > 0 ) ob_cls_obj(dev);
	ui_close(&ui);
	DLOG(APP, (CONST UB *)"sndmix: closed\n");
	return 0;
}
