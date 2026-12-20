/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sr_main.c
 *	画面読み上げ: the screen reader (docs/design/11-desktop.md 11.34.2)
 *
 *	It follows the keys as the person moves them, told by the screen
 *	(OB_E_FOCUS of ob_uuid_display), and the parts of the window that
 *	has them as they change (OB_E_CHANGE of the panels placed on it: a
 *	button pushed is told as a change too), and says what they are: a window by the name of the
 *	object it shows (tessronos.window.shows) and its title, a part by its
 *	words and what it holds. It changes nothing of the other programs'
 *	windows; it only reads their objects, as the person allows once for
 *	this program (tessronos.program.peek, 10.11.1).
 *
 *	What it says is spoken with lib/libtts (tts_speak), what comes later
 *	cutting short what is being said, and written on the console
 *	("screenreader: say ...") and in the window's last line. Its window
 *	is its settings, a panel of its data box: reading on or off, the
 *	speed, the pitch and the loudness, kept in the person's settings
 *	(SYSDEF_CONF_USER: READER, READER_RATE, READER_PITCH, READER_VOLUME).
 */

#include <config.h>		/* first: the core's types as wide as the kernel's */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uapp.h>
#include <ts/ob.h>
#include <ts/obatr.h>
#include <ts/part.h>
#include <ts/ui.h>
#include <ts/conf.h>
#include <ts/json.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/tts.h>
#include "sr_say.h"
#include "../dtask.h"
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

/* The parts of the window's panel (the data box) */
#define PN_MAIN		1
#define P_ON		11		/* 読み上げる, 読み上げない */
#define P_RATE		12		/* the speed, 1 up */
#define P_PITCH		13
#define P_VOL		14
#define P_LAST		15		/* what was said last */
#define P_STOP		16		/* 止める */
#define P_TRY		17		/* 試しに読む */

/* What the notices asked here carry, beside the window's own */
#define NT_FOCUS	0x53520001
#define NT_PANEL	0x53520002

/* The numbers of this program's notices of the desktop (DT_RQ_NOTIFY) */
#define NOTE_DICT	1
#define NOTE_SOUND	2

#define WATCH_MAX	32		/* panels of one window followed */
#define SAY_MAX		1024

LOCAL CONST double	rates[] = { 0.7, 0.85, 1.0, 1.25, 1.5 };
LOCAL CONST double	pitches[] = { 0.9, 1.0, 1.12 };
LOCAL CONST double	volumes[] = { 0.4, 0.7, 1.0 };
#define NRATE		( (INT)( sizeof(rates) / sizeof(rates[0]) ) )
#define NPITCH		( (INT)( sizeof(pitches) / sizeof(pitches[0]) ) )
#define NVOL		( (INT)( sizeof(volumes) / sizeof(volumes[0]) ) )

LOCAL UI	ui;
LOCAL BOOL	reading = TRUE;
LOCAL INT	rate_i = 3, pitch_i = 2, vol_i = 3;	/* 1 up, as the selectors say */
LOCAL TS_UUID	win_now;			/* the window that has the keys, 0 none followed */
LOCAL struct {
	TS_UUID	u;
	ID	key;				/* its requests go when it is closed */
} watch[WATCH_MAX];
LOCAL INT	nwatch;

/* ---------------------------------------------------------------- saying */

/*
 * What kept the voice from being heard (tts_set_trouble), told the person
 * as a notice of the desktop that stays until it is closed: once each in
 * the program's run, the library telling each once. It may come from the
 * library's thread that plays, which waits a moment for the desktop.
 */
LOCAL void voice_trouble( INT what )
{
	DTASK		q;
	T_DTREQ		rq;
	T_DTANS		an;
	CONST char	*text;
	ER		er;

	if ( what == TTS_TROUBLE_DICT ) {
		text = "画面読み上げの声を出せません\n"
		       "音声合成の辞書がないため、読み上げる声を作れません。"
		       "読み上げる内容は、画面読み上げのウィンドウの最後の行に表示されます。";
	} else {
		text = "画面読み上げの声を出せません\n"
		       "サウンドの機器が見つからないか、開けないため、読み上げる声を出せません。"
		       "スピーカーやヘッドホンのつなぎ方と、音量の設定を確認してください。";
	}
	dq_init(&q);
	memset(&rq, 0, sizeof(rq));
	memset(&an, 0, sizeof(an));
	rq.req = DT_RQ_NOTIFY;
	rq.recno = ( what == TTS_TROUBLE_DICT ) ? NOTE_DICT : NOTE_SOUND;
	rq.flags = DT_F_NOTE_STAY;
	(void)dq_part(&q, DT_TAIL_TEXT, (CONST UB *)text, -1);
	(void)dq_part(&q, DT_TAIL_NAME, (CONST UB *)"画面読み上げ", -1);
	(void)dq_part(&q, DT_TAIL_ASK1, (CONST UB *)"", -1);
	(void)dq_part(&q, DT_TAIL_ASK2, (CONST UB *)"", -1);
	er = dq_ask(&q, &rq, &an, NULL, 2000);
	dq_free(&q);
	DLOG(APP, "screenreader: the voice is not heard (%d), told the person (%d)\n", (int)what, (int)er);
}

LOCAL void say( CONST char *text )
{
	TTS_OPT	opt;

	if ( text == NULL || text[0] == '\0' ) return;
	DLOG(APP, "screenreader: say %s\n", text);
	ui_set_text(&ui, P_LAST, text);
	if ( !reading ) return;
	opt.rate = rates[rate_i - 1];
	opt.pitch = pitches[pitch_i - 1];
	opt.volume = volumes[vol_i - 1];
	tts_stop();			/* the person has moved on: what is newer is said at once */
	(void)tts_speak(text, TTS_AUTO, &opt);
}

/* ---------------------------------------------------------------- the settings */

LOCAL ER conf_read( UB *buf, INT max, INT *p_len )
{
	TS_UUID	u;
	ID	key;
	SZ	asz = 0;
	ER	er;

	*p_len = 0;
	if ( ob_fnd_sys(SYSROLE_CONF_USER, SYSDEF_CONF_USER, &u) < E_OK ) return E_SYS;
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key < E_OK ) return (ER)key;
	er = ob_rea_rec(key, 1, 0, buf, max, &asz);
	ob_cls_obj(key);
	if ( er >= E_OK ) *p_len = (INT)( ( asz > max ) ? max : asz );
	return er;
}

LOCAL INT conf_int( CONST UB *t, INT len, CONST char *k, INT dflt, INT lo, INT hi )
{
	char	v[CF_VAL_MAX];
	INT	n;

	if ( !cf_get(t, len, k, 0, v, sizeof(v)) || v[0] < '0' || v[0] > '9' ) return dflt;
	n = atoi(v);
	return ( n < lo || n > hi ) ? dflt : n;
}

LOCAL void settings_read( void )
{
	static UB	t[CF_TEXT_MAX];
	INT		len = 0;

	if ( conf_read(t, sizeof(t), &len) < E_OK ) return;
	reading = conf_int(t, len, "READER", 1, 0, 1) != 0;
	rate_i = conf_int(t, len, "READER_RATE", rate_i, 1, NRATE);
	pitch_i = conf_int(t, len, "READER_PITCH", pitch_i, 1, NPITCH);
	vol_i = conf_int(t, len, "READER_VOLUME", vol_i, 1, NVOL);
}

LOCAL void settings_write( void )
{
	static UB	t[CF_TEXT_MAX];
	TS_UUID		u;
	char		v[8];
	INT		len = 0;
	ID		key;

	(void)conf_read(t, sizeof(t), &len);
	snprintf(v, sizeof(v), "%d", reading ? 1 : 0);
	len = cf_put(t, len, sizeof(t), "READER", 0, v);
	snprintf(v, sizeof(v), "%d", (int)rate_i);
	if ( len >= 0 ) len = cf_put(t, len, sizeof(t), "READER_RATE", 0, v);
	snprintf(v, sizeof(v), "%d", (int)pitch_i);
	if ( len >= 0 ) len = cf_put(t, len, sizeof(t), "READER_PITCH", 0, v);
	snprintf(v, sizeof(v), "%d", (int)vol_i);
	if ( len >= 0 ) len = cf_put(t, len, sizeof(t), "READER_VOLUME", 0, v);
	if ( len < 0 || ob_fnd_sys(SYSROLE_CONF_USER, SYSDEF_CONF_USER, &u) < E_OK ) return;
	key = ui_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	if ( key < E_OK ) return;
	(void)ob_rpl_rec(key, 1, t, (SZ)len);	/* in one change: the old record or the new one */
	ob_cls_obj(key);
}

LOCAL void settings_show( void )
{
	ui_set_value(&ui, P_ON, reading ? 1 : 2);
	ui_set_value(&ui, P_RATE, rate_i);
	ui_set_value(&ui, P_PITCH, pitch_i);
	ui_set_value(&ui, P_VOL, vol_i);
}

LOCAL INT in_range( INT v, INT n, INT was )
{
	return ( v >= 1 && v <= n ) ? v : was;
}

LOCAL void settings_changed( INT num )
{
	switch ( num ) {
	case P_ON:	reading = ui_value(&ui, P_ON) != 2;			break;
	case P_RATE:	rate_i = in_range(ui_value(&ui, P_RATE), NRATE, rate_i);	break;
	case P_PITCH:	pitch_i = in_range(ui_value(&ui, P_PITCH), NPITCH, pitch_i);	break;
	case P_VOL:	vol_i = in_range(ui_value(&ui, P_VOL), NVOL, vol_i);		break;
	default:	return;
	}
	if ( !reading ) tts_stop();
	settings_write();
}

/* ---------------------------------------------------------------- reading the objects */

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return memcmp(a, b, sizeof(TS_UUID)) == 0;
}

LOCAL INT hexv( char c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

/* A UUID as text, 8-4-4-4-12 hex digits */
LOCAL BOOL uuid_of( CONST char *s, TS_UUID *u )
{
	INT	k = 0;

	while ( k < 16 && *s != '\0' ) {
		if ( *s == '-' ) {
			s++;
			continue;
		}
		if ( hexv(s[0]) < 0 || hexv(s[1]) < 0 ) return FALSE;
		u->b[k++] = (UB)( hexv(s[0]) * 16 + hexv(s[1]) );
		s += 2;
	}
	return k == 16;
}

/* The metadata of the object open as key, parsed: its text in *p_buf (free it) */
LOCAL BOOL meta_of( ID key, UB **p_buf, T_JSON *root )
{
	INT	n = ob_atr_read(key, 0, p_buf);

	if ( n < 0 ) return FALSE;
	if ( js_parse(*p_buf, n, root) < E_OK ) {
		free(*p_buf);
		*p_buf = NULL;
		return FALSE;
	}
	return TRUE;
}

/* The name of the object u: FALSE when it cannot be read */
LOCAL BOOL name_of( CONST TS_UUID *u, char *out, INT max )
{
	T_JSON	root;
	UB	*j = NULL;
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);
	BOOL	ok = FALSE;

	out[0] = '\0';
	if ( key <= 0 ) return FALSE;
	if ( meta_of(key, &j, &root) ) {
		ok = js_get_str(&root, "name", (UB *)out, max) > 0;
		free(j);
	}
	ob_cls_obj(key);
	return ok;
}

/* A window's title, and the name of the object it shows ("" none) */
LOCAL BOOL window_names( CONST TS_UUID *w, char *title, char *shown, INT max )
{
	T_JSON	root, tf, wj;
	TS_UUID	su;
	UB	*j = NULL;
	char	us[40];
	ID	key = ob_opn_obj(w, OB_OP_ATRRD);

	title[0] = shown[0] = '\0';
	if ( key <= 0 ) return FALSE;
	if ( meta_of(key, &j, &root) ) {
		(void)js_get_str(&root, "name", (UB *)title, max);
		if ( js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "window", &wj) >= E_OK
		  && js_get_str(&wj, "shows", (UB *)us, sizeof(us)) > 0 && uuid_of(us, &su) ) {
			(void)name_of(&su, shown, max);
		}
		free(j);
	}
	ob_cls_obj(key);
	return TRUE;
}

/* A part as the reader says it: its words, its kind, what it holds */
LOCAL BOOL part_read( CONST TS_UUID *pu, SR_PART *p )
{
	T_JSON	root, tf, wj;
	UB	*j = NULL;
	SZ	asz = 0;
	ID	key = ob_opn_obj(pu, OB_OP_ATRRD | OB_OP_READ);
	BOOL	ok = FALSE;

	memset(p, 0, sizeof(*p));
	if ( key <= 0 ) return FALSE;
	if ( meta_of(key, &j, &root) ) {
		(void)js_get_str(&root, "name", (UB *)p->label, sizeof(p->label));
		if ( js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "window", &wj) >= E_OK ) {
			p->kind = (INT)js_get_num(&wj, "kind", -1);
			ok = p->kind >= 0;
		}
		free(j);
	}
	if ( ok ) {
		if ( sr_kind_text(p->kind) ) {
			if ( ob_rea_rec(key, OB_WR_STATE, 0, p->text, sizeof(p->text) - 1, &asz) >= E_OK ) {
				p->text[( asz < (SZ)sizeof(p->text) - 1 ) ? asz : (SZ)sizeof(p->text) - 1] = '\0';
			}
		} else {
			(void)ob_rea_rec(key, OB_WR_STATE, 0, &p->value, sizeof(p->value), &asz);
			if ( sr_kind_names(p->kind)
			  && ob_rea_rec(key, OB_WR_KIND, 0, p->names, sizeof(p->names) - 1, &asz) >= E_OK ) {
				p->nnames = ( asz < (SZ)sizeof(p->names) - 1 ) ? (INT)asz : (INT)sizeof(p->names) - 1;
				p->names[p->nnames] = '\0';
			}
		}
	}
	ob_cls_obj(key);
	return ok;
}

/* ---------------------------------------------------------------- following */

LOCAL void unwatch( void )
{
	INT	i;

	for ( i = 0; i < nwatch; i++ ) ob_cls_obj(watch[i].key);
	nwatch = 0;
}

/* The panels placed on window w followed: what changes on them, a button pushed among it */
LOCAL void watch_window( CONST TS_UUID *w )
{
	TS_UUID		buf[64], from;
	T_OBWPOS	wp;
	T_OBNTF		req;
	INT		cnt, i;
	BOOL		more = TRUE, first = TRUE;

	unwatch();
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = NT_PANEL;
	while ( more && nwatch < WATCH_MAX ) {
		cnt = 0;
		if ( ob_lst_obj(OB_T_WINDOW, OB_S_PANEL, first ? NULL : &from, buf, 64, &cnt) < E_OK || cnt <= 0 ) break;
		more = ( cnt == 64 );
		first = FALSE;
		from = buf[cnt - 1];
		for ( i = 0; i < cnt && nwatch < WATCH_MAX; i++ ) {
			SZ	asz = 0;
			ID	k = ob_opn_obj(&buf[i], OB_OP_ATRRD | OB_OP_READ);
			ER	er;

			if ( k <= 0 ) continue;
			if ( ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) < E_OK || asz < (SZ)sizeof(wp)
			  || !same(&wp.parent, w) ) {
				ob_cls_obj(k);
				continue;
			}
			er = ob_ntf_evt(k, OB_REC_ANY, &req, ui.port);
			if ( er < E_OK ) {
				DLOG(APP, "screenreader: the panels are not followed (%d)\n", (int)er);
				ob_cls_obj(k);
				continue;
			}
			watch[nwatch].u = buf[i];
			watch[nwatch].key = k;
			nwatch++;
		}
	}
}

LOCAL ID watched_key( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nwatch; i++ ) {
		if ( same(&watch[i].u, u) ) return watch[i].key;
	}
	return 0;
}

LOCAL void window_focused( CONST TS_UUID *w )
{
	char	title[256], shown[256], text[SAY_MAX];

	if ( same(w, &ui.win) ) return;	/* its own settings */
	win_now = *w;
	if ( !window_names(w, title, shown, sizeof(title)) ) return;
	watch_window(w);
	sr_say_window(title, shown, text, sizeof(text));
	say(text);
}

LOCAL void part_said( CONST TS_UUID *pu, BOOL focus, UINT event )
{
	SR_PART	p;
	char	text[SAY_MAX];

	if ( !part_read(pu, &p) ) return;
	if ( !sr_say_part(&p, focus, event == OB_E_RELEASE, text, sizeof(text)) ) return;
	say(text);
}

LOCAL void noticed( CONST T_OBNTM *m )
{
	TS_UUID	pu;
	SZ	asz = 0;
	ID	k;

	if ( m->id == NT_FOCUS ) {
		if ( m->code == OB_FC_WINDOW ) window_focused(&m->uuid);
		else if ( m->code == OB_FC_PART ) part_said(&m->uuid, TRUE, m->event);
		return;
	}
	/* a part of a panel followed: the link record names it */
	k = watched_key(&m->uuid);
	if ( k <= 0 || m->recno < OB_WR_KIND ) return;
	if ( ob_rea_rec(k, m->recno, 0, &pu, sizeof(pu), &asz) < E_OK || asz < (SZ)sizeof(pu) ) return;
	part_said(&pu, FALSE, m->event);
}

/* ---------------------------------------------------------------- the program */

int main( void )
{
	static CONST TS_UUID	screen = OB_UUID_DISPLAY_INIT;
	T_OBNTF			req;
	T_OBNTM			m;
	ID			dk;
	INT			num, ev;
	ER			er;
	BOOL			closing = FALSE;

	settings_read();
	tts_set_trouble(voice_trouble);
	ui_icon(SYSDEF_PROG_SCRREADER);
	/*
	 * no menu of its own: 閉じる and the tail every window's menu ends
	 * with; made hidden, its settings set, and shown once (ui_reveal)
	 */
	ui_attr(UI_ATTR_MENU | UI_ATTR_HIDDEN);
	if ( ui_open(&ui, SYSDEF_BOX_SCRREADER, PN_MAIN, wm_new_x(200), wm_new_y(90)) < E_OK ) {
		if ( DLOG_ON(APP) ) tm_putstring((CONST UB *)"screenreader: no window\n");
		return 1;
	}
	settings_show();
	/* shown before the focus is asked for: the question of leave the first time comes with the window in sight */
	ui_reveal(&ui);

	/* where the keys go, told by the screen: only with the person's leave (asked the first time) */
	dk = ob_opn_obj(&screen, OB_OP_ATRRD);
	memset(&req, 0, sizeof(req));
	req.events = OB_E_FOCUS;
	req.id = NT_FOCUS;
	er = ( dk > 0 ) ? ob_ntf_evt(dk, OB_REC_ANY, &req, ui.port) : (ER)dk;
	if ( er < E_OK ) {
		DLOG(APP, "screenreader: the keys are not followed (%d)\n", (int)er);
		ui_set_text(&ui, P_LAST, ( er == E_OACV ) ? "ほかのプログラムの部品を見ることが許可されていません"
							  : "画面のフォーカスを受け取れません");
	} else {
		DLOG(APP, "screenreader: ready\n");
		say("画面読み上げを始めます");
	}

	while ( !closing ) {
		for ( TMO tmo = TMO_FEVR; !closing && ui_wait(&ui, &m, tmo) >= E_OK; tmo = TMO_POL ) {
			if ( m.id == NT_FOCUS || m.id == NT_PANEL ) {
				noticed(&m);
				continue;
			}
			ev = ui_event(&ui, &m, &num);
			switch ( ev ) {
			case UI_EV_CLOSE:
				closing = TRUE;
				break;
			case UI_EV_CHANGE:
				settings_changed(num);
				break;
			case UI_EV_BUTTON:
				if ( num == P_STOP ) tts_stop();
				else if ( num == P_TRY ) say("画面読み上げの声の試しです");
				break;
			default:
				break;
			}
		}
	}
	tts_stop();
	unwatch();
	if ( dk > 0 ) ob_cls_obj(dk);
	ui_close(&ui);
	if ( DLOG_ON(APP) ) tm_putstring((CONST UB *)"screenreader: closed\n");
	return 0;
}
