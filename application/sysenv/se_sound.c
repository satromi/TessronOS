/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_sound.c
 *	システム環境設定: 〈サウンド〉: where it goes, its volume, and 〈試聴〉
 */

#include "sysenv_int.h"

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

LOCAL char	**snd_id = NULL;	/* the outputs the system has, and one chosen not there, ids whole */
LOCAL char	**snd_line = NULL;	/* and each as a person reads it */
LOCAL INT	nsnd;
LOCAL char	*snd_said = NULL;	/* the record as last shown, whole */
EXPORT ID	snd_key = 0;		/* the sound device's object, while a tone may play */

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

EXPORT void fill_sound( void )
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
EXPORT void sound_told( void )
{
	INT	len;

	len = sys_rec(OB_SYS_SOUND);
	if ( len > 0 && ( snd_said == NULL || (INT)strlen(snd_said) != len || memcmp(snd_said, text, len) != 0 ) ) {
		fill_sound();
	}
}

/* An output chosen: taken now, kept for the next start */
EXPORT void sound_set( void )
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
EXPORT void sound_test( void )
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
EXPORT void sound_keep( void )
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
EXPORT void sound_level( void )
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
