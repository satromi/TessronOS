/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	uconf.c
 *	The person's settings, as ユーザ環境設定 left them (design 16.5.23)
 *
 *	The user information object (SYSDEF_CONF_USER) keeps in its record 1
 *	a line for each thing the accessory sets (lib/libconf's table): the
 *	times, sizes and switches of the pointer, the keyboard, the screen
 *	and the sound, which are entries of the look table, and the name of
 *	the person who uses the machine. They are taken once the store is
 *	there; the look table's entries are what the window layer, the
 *	keyboard and the pointer read as they go, so nothing else is told.
 *	The name is taken once for each person: a name changed is the
 *	machine's from its next start, as the accessory says.
 *
 *	The machine's settings (SYSDEF_CONF_DEV) are taken here too: the
 *	keyboard's kind and the mode it starts in, and the output the sound
 *	plays on (SOUND_OUT). The network's are the network layer's
 *	(so_conf.c). The colour scheme and the wallpaper are each person's,
 *	in the look of their own object in USERS (usres.conf.look); the
 *	machine's own lines of them are the login screen's.
 *
 *	The objects are found, read and written by the object layer
 *	(obconf.c); what is here takes what they say.
 *
 *	The objects are watched once taken: a program that writes one of
 *	them -- a settings accessory -- has it taken again, as a notice of
 *	the change (OB_E_CHANGE) reaches a task of this file. Nobody asks
 *	the system to take them; writing them is enough. Each time another
 *	session is made the active one (knl_ses_hook, and wm_conf_follow from
 *	the desktop), the new person's ユーザ情報 is taken -- what it does not
 *	say back at the defaults, not left as the one before set it -- and
 *	their objects are watched in place of the one before's.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/keymap.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/conf.h>
#include <ts/sysdef.h>
#include <ts/hid.h>
#include <ts/so.h>
#include <ts/lockup.h>
#include <ts/xf.h>
#include <ts/snd.h>
#include "obj/obj.h"
#include "obj/obconf.h"
#include <ts/dlog.h>
#include <ts/sysnote.h>

LOCAL UB	user_name[CF_VAL_MAX];	/* UTF-8, the whole value of its line (a value is CF_VAL_MAX at most) */
LOCAL BOOL	user_named = FALSE;

/*
 * The keyboard's and the pointer's attributes as the look table has
 * them, given to the device layer, which takes every report through
 * them: called whenever one of their entries is written. They are
 * written to the input object 入力 (OB_IN_ATTR), as whoever set the
 * entry -- the kernel, or the administrator's program that asked --
 * and directly only before the object layer is up.
 */
EXPORT void knl_input_sync( void )
{
	T_HIDATTR	a;
	ID		key;

	knl_memset(&a, 0, sizeof(a));
	a.pd_on = (UINT)wm_num(LK_PD_ON, 0);
	a.pd_off = (UINT)wm_num(LK_PD_OFF, 0);
	a.speed = (UINT)wm_num(LK_PD_SPEED, 12);
	a.accel = (UINT)wm_num(LK_PD_ACCEL, 7);
	a.main = (UINT)wm_num(LK_PD_MAIN, 0);
	a.absolute = (UINT)wm_num(LK_PD_ABS, 1);
	a.middbl = (UINT)wm_num(LK_PD_MIDDBL, 1);
	a.key_on = (UINT)wm_num(LK_KEY_ON, 0);
	a.key_off = (UINT)wm_num(LK_KEY_OFF, 0);
	a.key_sim = (UINT)wm_num(LK_KEY_SIM, 0);
	a.krp = (UINT)wm_num(LK_KRP, 1);
	a.krp_start = (UINT)wm_num(LK_KRP_START, 800);
	a.krp_int = (UINT)wm_num(LK_KRP_INT, 100);
	a.sclk = (UINT)wm_num(LK_SCLK, 0);
	a.tshift = (UINT)wm_num(LK_TSHIFT, 0);
	a.tch_off = ( wm_num(LK_TCH_ON, 1) == 0 );
	a.tch_dbl = (UINT)wm_num(LK_TCH_DBL, 50);
	a.tch_hold = (UINT)wm_num(LK_TCH_HOLD, 1000);
	a.tch_noscr = ( wm_num(LK_TCH_SCR, 1) == 0 );
	a.tch_scr = (UINT)wm_num(LK_TCH_STEP, 100);
	key = ob_opn_obj(&ob_uuid_input, OB_OP_WRITE);
	if ( key > 0 ) {
		(void)ob_wri_rec(key, OB_IN_ATTR, 0, &a, sizeof(a), NULL);
		(void)ob_cls_obj(key);
	} else if ( key == E_NOEXS ) {
		(void)ts_hid_setattr(&a);	/* before there are objects */
	}
}

/*
 * Whose ユーザ情報 the settings now in the look table are (conf_who): the
 * person they were last taken for. The ユーザ情報 read is that of the
 * person the reader works for (knl_usres_sys): the active session's for
 * the watcher.
 */
LOCAL TS_UUID	conf_who;
LOCAL BOOL	conf_who_ok = FALSE;

LOCAL void conf_person( TS_UUID *u )
{
	ID		pid = ts_get_pid();
	CONST T_OBCRD	*crd = ( pid > 0 ) ? knl_ob_crd_of(pid) : knl_ses_crd(knl_ses_of(0));

	*u = ( crd != NULL ) ? crd->user : ob_user_system;
}

/* Whether the settings in the look table are another person's than the one the reader works for */
LOCAL BOOL conf_moved( void )
{
	TS_UUID	u;

	conf_person(&u);
	return (BOOL)( !conf_who_ok || ts_uuid_cmp(&u, &conf_who) != 0 );
}

EXPORT ER wm_conf_apply( void )
{
	UB	*text;
	char	v[CF_VAL_MAX];
	INT	len, i, n, got = 0;
	TS_UUID	who;
	BOOL	moved;

	conf_person(&who);
	/* the first taking finds the table as the system starts it, which is what nothing said leaves */
	moved = (BOOL)( conf_who_ok && ts_uuid_cmp(&who, &conf_who) != 0 );
	len = knl_conf_text_of(SYSROLE_CONF_USER, SYSDEF_CONF_USER, &text);
	if ( len < 0 ) {
		return (ER)len;
	}
	conf_who = who;
	conf_who_ok = TRUE;
	if ( moved ) {
		/* another person's: the name and what their ユーザ情報 does not say are not the one before's */
		user_name[0] = 0;
		user_named = FALSE;
	}
	for ( i = 0; i < cf_user_nitem; i++ ) {
		CONST CF_ITEM	*it = &cf_user_items[i];

		if ( !cf_get(text, len, it->key, 0, v, sizeof(v)) ) {
			if ( moved ) (void)knl_look_setting(it->look, (UW)it->dflt);
			continue;
		}
		n = cf_num(v, it->dflt);
		if ( n < it->lo ) n = it->lo;
		if ( n > it->hi ) n = it->hi;
		(void)knl_look_setting(it->look, (UW)n);
		got++;
	}
	if ( !user_named && cf_get(text, len, CF_USER_NAME, 0, v, sizeof(v)) ) {
		for ( i = 0; v[i] != 0 && i < (INT)sizeof(user_name) - 1; i++ ) {	/* v holds no more than this */
			user_name[i] = (UB)v[i];
		}
		user_name[i] = 0;
		user_named = TRUE;
	}
	Kfree(text);
	knl_input_sync();
	DLOG(WM, (UB *)"user: %d settings taken, the user is \"%s\"\n", got, user_name);
	return E_OK;
}

/*
 * Weak, and so not in the header of what defines it: a machine built
 * without that has none, and the definition would become weak as well
 */
IMPORT void	knl_pm_policy( INT button_sleep, INT lid_sleep ) __attribute__((weak));

/*
 * The machine's settings: KBTYPE 0x41 or 0x40 (a Japanese or an English
 * keyboard), KBMODE (the input mode the desktop starts in: 0 かな, 1
 * 英数), the windows' look (WIN_*, cf_look_items), the watchdog (WATCHDOG
 * seconds, 0 off) and the processors' clock (CPU_MHZ). A line not there
 * leaves what is, but for the watchdog and the clock, which go back to
 * their defaults. Its SCHEME and WALLPAPER lines are drawn only while
 * nobody is at the machine (wm_look_apply).
 */

/*
 * The mixer's settings (include/ts/snd.h): the whole's volume as
 * "SOUND_VOL left right mute", each program's as "SOUND_APP uuid volume
 * mute", a line each, and the microphone's of each kind of input that
 * had its volume set as "SOUND_MIC kind volume mute ...", three words a
 * kind (usb, i2s, hda, bt) in one line. Taken as they are read, without being kept again;
 * the mixer has them kept, a second after they last changed, by
 * snd_keep. There are as many SOUND_APP lines as programs have had
 * a volume kept.
 */

/*
 * The mixer's lines as they were last kept or taken, summed. The
 * watcher takes them again only when they are not those: a write of
 * another line (the keyboard's, the output chosen), or the mixer's own
 * keeping, leaves them as the mixer had them a moment before, and a
 * volume or a mute changed since -- before the watcher came round, or
 * before the second the keeper waits -- would be set back by them and
 * then never kept, the mixer being set from the settings without
 * keeping them again.
 */
LOCAL UW	snd_lines_last = 0;

LOCAL UW snd_lines_sum( CONST UB *text, INT len )
{
	char	v[CF_VAL_MAX];
	UW	h = 2166136261U;
	INT	k, i;

	for ( k = -2; ; k++ ) {
		if ( !cf_get(text, len, ( k == -2 ) ? "SOUND_VOL" : ( k == -1 ) ? "SOUND_MIC" : "SOUND_APP",
			     ( k < 0 ) ? 0 : k, v, sizeof(v)) ) {
			if ( k >= 0 ) {
				break;
			}
			v[0] = 0;
		}
		for ( i = 0; v[i] != 0; i++ ) {
			h = ( h ^ (UB)v[i] ) * 16777619U;
		}
		h = ( h ^ '\n' ) * 16777619U;
	}
	return h;
}

LOCAL void snd_keep( void );

/*
 * The lines of the output chosen and of the stream kept going (SOUND_OUT,
 * SOUND_KEEP), as the mixer's: taken for a write the watcher heard of
 * only when the line is not the one taken last. Choosing an output or
 * keeping the stream through the system object's record 8 does not write
 * the settings, so a write of another line (the mixer's keeper saving
 * SOUND_VOL) would otherwise set them back to what the settings hold.
 * A sum of the line's value, read whole (an id has no length of its own),
 * and another for no line.
 */
LOCAL UW	snd_out_last = 0, snd_keep_last = 0;

LOCAL UW line_sum( CONST UB *text, INT len, CONST char *key, CONST UB **p_v, INT *p_vlen )
{
	UW	h = 2166136261U;
	INT	i;

	if ( !cf_find(text, len, key, 0, p_v, p_vlen) ) {
		*p_v = NULL;
		*p_vlen = 0;
		return 1;			/* no line */
	}
	for ( i = 0; i < *p_vlen; i++ ) {
		h = ( h ^ (*p_v)[i] ) * 16777619U;
	}
	return ( h == 1 ) ? 2 : h;
}

/* SOUND_OUT and SOUND_KEEP taken; when 'changed' only, only a line that is not the one taken last */
LOCAL void snd_out_conf( CONST UB *text, INT len, BOOL changed )
{
	CONST UB	*v;
	INT		n;
	UW		sum;

	/* the output the sound plays on (include/ts/snd.h); no line leaves it as it is */
	sum = line_sum(text, len, "SOUND_OUT", &v, &n);
	if ( !changed || sum != snd_out_last ) {
		snd_out_last = sum;
		if ( v != NULL && n > 0 ) {
			UB	*id = (UB *)Kmalloc((SZ)n + 1);

			if ( id == NULL ) {
				DLOG(WM, (UB *)"settings: no memory for SOUND_OUT\n");
				snd_out_last = 0;	/* taken again at the next write */
			} else {
				knl_memcpy(id, v, (SZ)n);
				id[n] = 0;
				(void)knl_snd_select(id);
				Kfree(id);
			}
		}
	}
	/* whether the stream is kept going in silence; no line leaves it as it is */
	sum = line_sum(text, len, "SOUND_KEEP", &v, &n);
	if ( !changed || sum != snd_keep_last ) {
		char	kv[CF_VAL_MAX];

		snd_keep_last = sum;
		if ( cf_get(text, len, "SOUND_KEEP", 0, kv, sizeof(kv)) && kv[0] != 0 ) {
			(void)knl_snd_keep(cf_num(kv, 0) != 0);	/* a number: no longer than a value */
		}
	}
}

/* The mixer's lines taken; when 'changed' only, only when they are not those last kept or taken */
LOCAL void snd_conf( CONST UB *text, INT len, BOOL changed )
{
	SDMixSet	s;
	char		v[CF_VAL_MAX], w[48];
	INT		k;
	TS_UUID		u;
	UW		sum = snd_lines_sum(text, len);

	knl_snd_mix_keeper(snd_keep);
	if ( changed && sum == snd_lines_last ) {
		return;
	}
	snd_lines_last = sum;
	if ( cf_get(text, len, "SOUND_VOL", 0, v, sizeof(v)) && cf_word(v, 1, w, sizeof(w)) ) {
		knl_memset(&s, 0, sizeof(s));
		s.what = SND_MIX_ALL;
		(void)cf_word(v, 0, w, sizeof(w));
		s.lv = (UW)cf_num(w, SND_VOL_MAX);
		(void)cf_word(v, 1, w, sizeof(w));
		s.rv = (UW)cf_num(w, SND_VOL_MAX);
		s.mute = ( cf_word(v, 2, w, sizeof(w)) && cf_num(w, 0) != 0 );
		(void)knl_snd_mix_set(&s, FALSE);
	}
	if ( cf_get(text, len, "SOUND_MIC", 0, v, sizeof(v)) ) {
		for ( k = 0; cf_word(v, k * 3, w, sizeof(w)); k++ ) {
			INT	kind = knl_snd_mic_kind(w);

			if ( kind < 0 ) {
				continue;		/* a kind this machine does not know */
			}
			knl_memset(&s, 0, sizeof(s));
			s.what = SND_MIX_IN;
			s.pid = kind;
			s.lv = s.rv = ( cf_word(v, k * 3 + 1, w, sizeof(w)) ) ? (UW)cf_num(w, SND_MIC_UNITY) : SND_MIC_UNITY;
			if ( s.lv > SND_VOL_MAX ) s.lv = s.rv = SND_VOL_MAX;
			s.mute = ( cf_word(v, k * 3 + 2, w, sizeof(w)) && cf_num(w, 0) != 0 );
			(void)knl_snd_mix_set(&s, FALSE);
		}
	}
	for ( k = 0; cf_get(text, len, "SOUND_APP", k, v, sizeof(v)); k++ ) {
		if ( !cf_word(v, 0, w, sizeof(w)) || ts_str_to_uuid(w, &u) < E_OK ) {
			continue;			/* a line left empty */
		}
		knl_memset(&s, 0, sizeof(s));
		s.what = SND_MIX_APP;
		knl_memcpy(s.prog, &u, 16);
		s.lv = s.rv = ( cf_word(v, 1, w, sizeof(w)) ) ? (UW)cf_num(w, SND_VOL_MAX) : SND_VOL_MAX;
		s.mute = ( cf_word(v, 2, w, sizeof(w)) && cf_num(w, 0) != 0 );
		(void)knl_snd_mix_set(&s, FALSE);
	}
}

/* The mixer's settings into the machine's settings: one write for all the lines */
LOCAL void snd_keep( void )
{
	SDMix		*m = (SDMix *)Kmalloc(sizeof(SDMix));
	SDMixSet	*a = NULL;
	UB		*text = NULL;
	char		v[CF_VAL_MAX], w[CF_VAL_MAX], us[40];
	TS_UUID		u;
	SZ		asz = 0;
	INT		len, n = 0, k, cap = 0, room = 0;
	ID		key = E_NOMEM;
	ER		er = E_NOMEM;

	if ( m != NULL && knl_sys_find(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) ) {
		key = knl_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	}
	if ( key > 0 ) {
		(void)knl_snd_mix_get(m, 0);
		/* every program kept: as many as the mixer says, asked again while that grows */
		for ( ;; ) {
			n = knl_snd_mix_kept(a, room);
			if ( n <= room ) {
				break;
			}
			if ( a != NULL ) Kfree(a);
			room = n + 8;
			a = (SDMixSet *)Kmalloc(sizeof(SDMixSet) * (SZ)room);
			if ( a == NULL ) {
				room = 0;
				n = 0;
				break;
			}
		}
		/* room for the volume's and the microphone's lines and a line for each program, whatever the record holds */
		len = knl_ob_rea_all(key, 1, ( n + 2 ) * ( CF_VAL_MAX + 16 ), &text, &cap);
		if ( len < 0 ) {
			len = 0;
			text = (UB *)Kmalloc(( n + 2 ) * ( CF_VAL_MAX + 16 ) + 1);
			cap = ( text != NULL ) ? ( n + 2 ) * ( CF_VAL_MAX + 16 ) : 0;
		}
		tm_sprintf((UB *)v, (CONST UB *)"%d %d %d", (INT)m->lv, (INT)m->rv, (INT)( m->mute != 0 ));
		len = ( text != NULL ) ? cf_put(text, len, cap, "SOUND_VOL", 0, v) : -1;
		/* the microphone's: every kind of input that had its volume set, in one line */
		{
			SDMixSet	mk[8];
			INT		nm = knl_snd_mic_kept(mk, 8), at = 0, i;

			v[0] = 0;
			for ( i = 0; i < nm && i < 8 && at < CF_VAL_MAX - 24; i++ ) {
				at += tm_sprintf((UB *)v + at, (CONST UB *)"%s%s %d %d", ( at > 0 ) ? " " : "",
						 knl_snd_mic_kind_name(mk[i].pid), (INT)mk[i].lv, (INT)( mk[i].mute != 0 ));
			}
			if ( len >= 0 && ( nm > 0 || cf_get(text, len, "SOUND_MIC", 0, w, sizeof(w)) ) ) {
				len = cf_put(text, len, cap, "SOUND_MIC", 0, v);
			}
		}
		for ( k = 0; len >= 0; k++ ) {
			if ( k < n ) {
				knl_memcpy(&u, a[k].prog, 16);
				(void)ts_uuid_to_str(&u, us, sizeof(us));
				tm_sprintf((UB *)v, (CONST UB *)"%s %d %d", us, (INT)a[k].lv, (INT)( a[k].mute != 0 ));
				len = cf_put(text, len, cap, "SOUND_APP", k, v);
			} else if ( cf_get(text, len, "SOUND_APP", k, v, sizeof(v)) ) {
				len = cf_put(text, len, cap, "SOUND_APP", k, "");	/* one no longer kept */
			} else {
				break;
			}
		}
		if ( len >= 0 ) {
			snd_lines_last = snd_lines_sum(text, len);	/* what the watcher is not to take again */
		}
		/* replaced in one change: a cut in the power leaves the old record or the new one */
		er = ( len < 0 ) ? E_LIMIT : ob_rpl_rec(key, 1, text, (SZ)len);
		(void)asz;
		ob_cls_obj(key);
	}
	if ( er < E_OK ) {
		DLOG(WM, (UB *)"wm: the mixer's settings not kept (%d)\n", (INT)er);
		knl_sys_note(SN_WARN, "conf.mixer", NULL, NULL, "ミキサーの設定を保存できません",
			     "音量の設定を保存できませんでした。次に起動したときは、前の音量に戻ります。\n"
			     "システムのディスクの空きを確かめてください。");
	}
	if ( m != NULL ) Kfree(m);
	if ( a != NULL ) Kfree(a);
	if ( text != NULL ) Kfree(text);
}

LOCAL ER dev_conf_apply( BOOL watched );

EXPORT ER wm_dev_conf_apply( void )
{
	return dev_conf_apply(FALSE);
}

/* The machine's settings applied; 'watched': for a write the watcher heard of (snd_conf) */
LOCAL ER dev_conf_apply( BOOL watched )
{
	UB	*text;
	char	v[CF_VAL_MAX], *map;
	INT	len, i, n;
	BOOL	looked = FALSE;

	len = knl_conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len < 0 ) {
		return (ER)len;
	}
	/* its colour scheme and wallpaper written while they are what is drawn: nobody at the machine */
	{
		TS_UUID	lk;

		if ( watched && !knl_usres_sys(SYSROLE_CONF_LOOK, &lk) ) {
			(void)wm_look_apply();
		}
	}
	for ( i = 0; i < cf_look_nitem; i++ ) {
		CONST CF_ITEM	*it = &cf_look_items[i];

		if ( !cf_get(text, len, it->key, 0, v, sizeof(v)) ) {
			continue;
		}
		n = cf_num(v, it->dflt);
		if ( n < it->lo ) n = it->lo;
		if ( n > it->hi ) n = it->hi;
		if ( knl_wm_look(it->look, n) > 0 ) {
			looked = TRUE;
		}
	}
	if ( looked ) {
		(void)wm_composite();		/* the windows in their look */
	}
	/* the watchdog: seconds from a stopped machine found to its reset, 0 none (lockup.c) */
	knl_wdog_set(cf_get(text, len, "WATCHDOG", 0, v, sizeof(v)) ? cf_num(v, LK_RESET_S_DEFAULT)
								 : LK_RESET_S_DEFAULT);
	knl_conf_cpu(text, len);
	/* what the power button and the lid do, where the machine sleeps (kernel/sysdepend/x64/pm.c) */
	if ( knl_pm_policy != NULL ) {
		INT	b = cf_get(text, len, "BUTTON_SLEEP", 0, v, sizeof(v)) ? cf_num(v, -1) : -1;
		INT	l = cf_get(text, len, "LID_SLEEP", 0, v, sizeof(v)) ? cf_num(v, -1) : -1;

		if ( b >= 0 || l >= 0 ) knl_pm_policy(b, l);
	}
	snd_out_conf(text, len, watched);
	snd_conf(text, len, watched);
	if ( cf_get(text, len, "KBTYPE", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_US, ( cf_num(v, 0x41) == 0x40 ) ? 1 : 0);
	}
	if ( cf_get(text, len, "KBMODE", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_MODE, (UW)( cf_num(v, 1) & 3 ));
	}
	/* the layouts and the keys given other numbers (キー配列) */
	if ( cf_get(text, len, "KBLAYOUT", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_LAYOUT, (UW)cf_num(v, KM_LATIN_KEYS));
	}
	if ( cf_get(text, len, "KBKANA", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_KANA, (UW)cf_num(v, KM_KANA_JIS));
	}
	/* the keys given other numbers: a list, taken whole however long */
	map = knl_conf_dup(text, len, "KBMAP");
	km_map_parse(( map != NULL ) ? (CONST char *)map : "");
	if ( map != NULL ) Kfree(map);
	Kfree(text);
	return E_OK;
}

/* ---------------------------------------------------------------- the look: the colour scheme and the wallpaper */

/*
 * 外観の設定 (usres.conf.look, design 8.7.8). The colour scheme is the
 * line SCHEME n; the wallpaper is the link of record 0 whose
 * relationship is CF_ROLE_WALL, with how it is laid in the line
 * WALLPAPER uuid [mode] (a system before kept the picture in that line
 * alone: it is followed, and the link made from it, once). What is
 * drawn is the look of the person at the machine (knl_usres_sys: the
 * one of their own object in USERS); while there is none -- the login
 * screen, a volume without USERS -- it is the machine's settings, whose
 * lines are kept as the login screen's. A look with no SCHEME line is
 * the light scheme the system starts in, so that a person who chose
 * none is not drawn in the one before's.
 *
 * The picture is read again only when it is not the one laid: writing
 * another line is not to load a picture the size of the screen again.
 */
LOCAL char	wall_line[CF_VAL_MAX];		/* the wallpaper laid, "uuid mode"; "" none of a look's */

LOCAL void wall_mark( CONST TS_UUID *u, INT mode )
{
	char	now[CF_VAL_MAX];
	INT	n, i;

	if ( u == NULL || ts_uuid_to_str(u, now, sizeof(now)) < E_OK ) {
		wall_line[0] = 0;
		return;
	}
	n = (INT)knl_strlen(now);
	now[n++] = ' ';
	n += cf_itoa(mode, now + n);
	now[n] = 0;
	for ( i = 0; now[i] != 0 && i < (INT)sizeof(wall_line) - 1; i++ ) {
		wall_line[i] = now[i];
	}
	wall_line[i] = 0;
}

LOCAL BOOL wall_same( CONST TS_UUID *u, INT mode )
{
	char	now[CF_VAL_MAX];
	INT	n;

	if ( ts_uuid_to_str(u, now, sizeof(now)) < E_OK ) {
		return FALSE;
	}
	n = (INT)knl_strlen(now);
	now[n++] = ' ';
	n += cf_itoa(mode, now + n);
	now[n] = 0;
	return (BOOL)( knl_strcmp(now, wall_line) == 0 );
}

EXPORT ER wm_look_apply( void )
{
	TS_UUID	u, w;
	UB	*text = NULL, *t0 = NULL;
	char	v[CF_VAL_MAX], word[TS_UUID_STRLEN + 1], m[8], idb[TS_UUID_STRLEN + 1];
	INT	len, len0, scheme = WM_SCHEME_LIGHT, mode = WM_WALL_FIT;
	BOOL	person, line, has = FALSE;
	ID	key;
	ER	er;

	person = knl_usres_sys(SYSROLE_CONF_LOOK, &u);
	if ( !person && !knl_sys_find(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) ) {
		return E_SYS;
	}
	key = knl_conf_open(&u, OB_OP_READ);
	if ( key < E_OK ) {
		return (ER)key;
	}
	len = knl_ob_rea_all(key, 1, 0, &text, NULL);
	len0 = knl_ob_rea_all(key, 0, 0, &t0, NULL);
	ob_cls_obj(key);

	if ( len > 0 && cf_get(text, len, "SCHEME", 0, v, sizeof(v)) && cf_num(v, -1) >= 0 ) {
		scheme = cf_num(v, -1);
	}
	if ( (UINT)scheme != wm_scheme() && wm_set_scheme((UINT)scheme) >= E_OK ) {
		knl_obsys_changed(OB_SYS_SCHEME);
	}

	line = (BOOL)( len > 0 && cf_get(text, len, "WALLPAPER", 0, v, sizeof(v)) && cf_word(v, 0, word, sizeof(word)) );
	if ( line && cf_word(v, 1, m, sizeof(m)) ) {
		mode = cf_num(m, WM_WALL_FIT);
	}
	if ( len0 > 0 && cf_link_get(t0, len0, CF_ROLE_WALL, &w) ) {
		has = TRUE;
	} else if ( line && ts_str_to_uuid(word, &w) >= E_OK ) {
		has = TRUE;
		if ( ts_uuid_to_str(&u, idb, sizeof(idb)) >= E_OK ) {
			(void)knl_conf_link_put(idb, CF_ROLE_WALL, &w, "壁紙：");
		}
	}
	if ( text != NULL ) Kfree(text);
	if ( t0 != NULL ) Kfree(t0);
	DLOG(WM, (UB *)"look: the %s's, scheme %d%s\n", person ? "person" : "machine", scheme,
		  has ? "" : ", no wallpaper of its own");
	if ( !has ) {
		wall_mark(NULL, 0);
		return E_NOEXS;
	}
	if ( wall_same(&w, mode) ) {
		return E_OK;
	}
	er = wm_load_wall_obj(&w, xf_data_rec(&w), (UINT)mode);
	if ( er < E_OK ) {
		wall_mark(NULL, 0);		/* a picture gone: the desktop lays the system's (E_NOEXS) */
		return er;
	}
	knl_obsys_wall(&w, mode);
	knl_obsys_changed(OB_SYS_WALL);
	wall_mark(&w, mode);
	return E_OK;
}

/* ---------------------------------------------------------------- for the system object */

/* The picture of object u laid as the wallpaper */
LOCAL ER look_lay_wall( CONST TS_UUID *u, INT mode )
{
	return wm_load_wall_obj(u, xf_data_rec(u), (UINT)mode);
}

/* What the system object (obsys.c) sets and shows of the look and the sounds */
LOCAL CONST T_SYSLOOK sys_look = {
	wm_scheme, wm_scheme_name, wm_set_scheme, look_lay_wall, wall_mark, wm_beep_try
};

EXPORT void knl_uconf_regist( void )
{
	knl_obsys_look_regist(&sys_look);
}

/* ---------------------------------------------------------------- watched */

#define WATCH_PRI	30		/* low, and within 1..CNF_MAX_TSKPRI: beyond it the task is not made */

#define WATCH_RETRY	10		/* rounds of 200 ms: an object whose disk is out looked for again every 2 s */

LOCAL ID	watch_tsk = 0;

/* Settings object u watched at port: its key, 0 when it cannot be */
LOCAL ID conf_watch_one( CONST TS_UUID *u, ID port )
{
	T_OBNTF	req;
	ID	key;

	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_DETACH;
	key = ob_opn_obj(u, OB_OP_ATRRD);
	if ( key > 0 && ob_ntf_evt(key, 1, &req, port) <= 0 ) {
		(void)ob_cls_obj(key);
		key = 0;
	}
	return ( key > 0 ) ? key : 0;
}

/*
 * The settings objects watched: the network's, the person's ユーザ情報, the
 * machine's and the person's look (W_LOOK, none while nobody is at the
 * machine). Their disk taken out (the system's, OB_E_DETACH), each key is
 * let go at once so that the volume is not held, and the objects are
 * looked for again until they are back. Another person at the machine
 * (watch_moved, wm_conf_follow), the person's two are that person's.
 */
#define W_NET		0
#define W_USER		1
#define W_DEV		2
#define W_LOOK		3
#define NWATCH		4

LOCAL volatile BOOL	watch_moved = FALSE;

LOCAL void conf_watch( INT stacd, void *exinf )
{
	CONST char *CONST which[NWATCH] = { SYSDEF_CONF_NET, SYSDEF_CONF_USER, SYSDEF_CONF_DEV, NULL };
	CONST char *CONST role[NWATCH] = { SYSROLE_CONF_NET, SYSROLE_CONF_USER, SYSROLE_CONF_DEV, SYSROLE_CONF_LOOK };
	CONST INT	person[2] = { W_USER, W_LOOK };
	TS_UUID	u[NWATCH], ch;
	T_OBCRE	c;
	T_OBNTM	m;
	ID	port = 0, key[NWATCH];
	SZ	asz = 0;
	INT	i, k, lost_rounds = 0;
	BOOL	found[NWATCH];

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK || ( port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) ) <= 0 ) {
		watch_tsk = 0;
		tk_exd_tsk();
	}
	/*
	 * The network's settings, taken behind the desktop's start: the
	 * interface may have to ask the network for an address, which is
	 * not to hold up the first window. A machine run for its tests
	 * keeps the interface its tests set.
	 */
#if !USE_KTEST
	(void)so_conf(SO_CONF_APPLY);
#endif
	for ( i = 0; i < NWATCH; i++ ) {
		key[i] = 0;
		found[i] = knl_sys_find(role[i], which[i], &u[i]);
		if ( found[i] ) key[i] = conf_watch_one(&u[i], port);
	}
	for ( ;; ) {
		BOOL	got[NWATCH] = { FALSE, FALSE, FALSE, FALSE };
		BOOL	lost = FALSE;

		if ( watch_moved ) {
			watch_moved = FALSE;
			/* the person now at the machine: their ユーザ情報 taken, unless the desktop took it already */
			if ( conf_moved() ) (void)wm_conf_apply();
			for ( k = 0; k < 2; k++ ) {
				i = person[k];
				if ( key[i] > 0 ) (void)ob_cls_obj(key[i]);
				key[i] = 0;
				found[i] = knl_sys_find(role[i], which[i], &u[i]);
				if ( found[i] ) key[i] = conf_watch_one(&u[i], port);
			}
		}
		if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) < E_OK || asz == 0 ) {
			for ( i = 0; i < NWATCH; i++ ) {
				if ( found[i] && key[i] == 0 ) lost = TRUE;
			}
			if ( lost && ++lost_rounds >= WATCH_RETRY ) {
				lost_rounds = 0;
				for ( i = 0; i < NWATCH; i++ ) {
					if ( found[i] && key[i] == 0 && ( key[i] = conf_watch_one(&u[i], port) ) > 0 ) {
						DLOG(WM, (UB *)"settings: %s watched again\n", role[i]);
					}
				}
			}
			(void)tk_slp_tsk(200);		/* nothing yet: woken at once by a change of the session (conf_ses) */
			continue;
		}
		/* a write and the cut after it are one change: what else comes soon is the same */
		for ( ;; ) {
			for ( i = 0; i < NWATCH; i++ ) {
				if ( !found[i] || ts_uuid_cmp(&m.uuid, &u[i]) != 0 ) continue;
				if ( m.event == OB_E_DETACH ) {
					if ( key[i] > 0 ) (void)ob_cls_obj(key[i]);
					key[i] = 0;
					lost_rounds = 0;
				} else {
					got[i] = TRUE;
				}
			}
			tk_dly_tsk(100);
			if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) < E_OK || asz == 0 ) break;
		}
#if !USE_KTEST
		if ( got[0] ) {
			DLOG(WM, (UB *)"settings: the network's were written\n");
			(void)so_conf(SO_CONF_APPLY);
		}
#endif
		if ( got[1] ) {
			DLOG(WM, (UB *)"settings: the person's were written\n");
			(void)wm_conf_apply();
		}
		if ( got[W_DEV] ) {
			DLOG(WM, (UB *)"settings: the machine's were written\n");
			(void)dev_conf_apply(TRUE);
		}
		if ( got[W_LOOK] ) {
			DLOG(WM, (UB *)"settings: the person's look was written\n");
			(void)wm_look_apply();
		}
	}
}

/* Another person at the machine: their ユーザ情報 taken, and their settings watched */
EXPORT void wm_conf_follow( void )
{
	(void)wm_conf_apply();
	watch_moved = TRUE;
	if ( watch_tsk > 0 ) (void)tk_wup_tsk(watch_tsk);
}

/*
 * Another session made the active one (knl_ses_hook): the watcher takes
 * the new person's ユーザ情報 and watches their settings, whoever
 * switched the session. Nothing is read here, in the task that switched.
 */
LOCAL void conf_ses( UINT ev, ID sid, ID other, CONST TS_UUID *user )
{
	(void)sid;
	(void)other;
	(void)user;
	if ( ev != OB_SES_EV_SWITCH ) {
		return;
	}
	watch_moved = TRUE;
	if ( watch_tsk > 0 ) (void)tk_wup_tsk(watch_tsk);
}

/* The settings objects watched from now on */
EXPORT ER wm_conf_watch( void )
{
	T_CTSK	ct;

	if ( watch_tsk > 0 ) {
		return E_OK;
	}
	(void)knl_ses_hook(conf_ses);
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)conf_watch;
	ct.itskpri = WATCH_PRI;
	ct.stksz = 16 * 1024;
	watch_tsk = tk_cre_tsk(&ct);
	if ( watch_tsk <= 0 ) {
		DLOG(WM, (UB *)"settings: the watcher could not be made (%d)\n", (INT)watch_tsk);
		return (ER)watch_tsk;
	}
	return tk_sta_tsk(watch_tsk, 0);
}

EXPORT INT wm_user_name( UB *buf, INT max )
{
	INT	i;

	if ( buf == NULL || max <= 0 ) {
		return 0;
	}
	/* what fits, cut at a letter's end; the whole length answered, as snprintf does */
	for ( i = 0; user_name[i] != 0 && i < max - 1; i++ ) {
		buf[i] = user_name[i];
	}
	if ( user_name[i] != 0 ) {
		while ( i > 0 && ( user_name[i] & 0xC0 ) == 0x80 ) i--;
	}
	buf[i] = 0;
	while ( user_name[i] != 0 ) i++;
	return i;
}
