/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	kconv.c
 *	かな漢字変換: the converter behind the text input port (ts/kconv.h)
 *
 *	Two converters answer to the same calls. The one always here turns
 *	romaji into kana as it is typed and commits it as it stands. With
 *	USE_MOZC the mozc engine (tools/mozc, ts/tsmozc.h) converts to kanji
 *	as well; it is built apart into one object and linked in, and runs
 *	in a task of its own:
 *
 *	  - it uses the FP/SIMD registers, which the rest of the system does
 *	    not, so the task is created TA_FPU;
 *	  - it wants a deep stack and a large heap, and its start takes a
 *	    while, which the desktop should not wait for.
 *
 *	A call hands its request to that task and waits for the answer. Until
 *	the engine is up, or when it could not be made, the romaji converter
 *	answers instead.
 *
 *	The engine's C library stands on the tsmozc_host_* functions here:
 *	memory from a region of its own, the clock, and files. The files
 *	are objects: the profile directory the engine names is the 学習箱
 *	of the person at the machine, in their own object in USERS (kc_box),
 *	and each file in it an object the box links to (design 18.20). When
 *	someone else comes to the machine, what was learnt is written to the
 *	box of the one before and the engine reads the new one's.
 *
 *	The words the person registered (ユーザ辞書, ts/udic.h) are read when
 *	the converter starts and again whenever their object is written,
 *	which 単語登録 does: the romaji converter offers them for a reading
 *	typed whole, and mozc is given them as its user dictionary (design
 *	11.16). They are the ones in the own object in USERS of the person
 *	at the machine, nobody's on the screens of the login and the lock (kw_person).
 *
 *	The same object keeps the person's settings of the conversion
 *	(UD_REC_CONF, which ユーザ環境設定's かな漢字変換設定 writes): they
 *	are read as mozc starts and again whenever the record is written,
 *	and handed to mozc as they are (tsmozc_config).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tk/smem.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/xf.h>
#include <ts/sysdef.h>
#include <ts/kconv.h>
#include <ts/keymap.h>
#include <ts/hid.h>
#include <ts/udic.h>
#include <ts/sysnote.h>
#include <ts/dlog.h>

/* ---------------------------------------------------------------- the user's words */

/*
 * The user dictionary's text, read whole; kw_sem (a mutex, TA_INHERIT) keeps a look-up
 * from meeting the text being replaced.
 */
LOCAL UB	*kw_text = NULL;
LOCAL INT	kw_len = 0;
LOCAL ID	kw_sem = 0;

LOCAL void kw_lock( void )
{
	if ( kw_sem > 0 ) (void)tk_loc_mtx(kw_sem, TMO_FEVR);
}

LOCAL void kw_unlock( void )
{
	if ( kw_sem > 0 ) (void)tk_unl_mtx(kw_sem);
}

/*
 * The person whose words are typed with: the owner of the active session,
 * the system's while none is. Set when the sessions change, in the task
 * that switched them (kw_ses), so that the words are looked for in the
 * new person's object at once; the watcher (kw_watch) then reads them
 * and has the engine follow.
 */
LOCAL TS_UUID	kw_who;
LOCAL volatile BOOL kw_who_ok = FALSE;

LOCAL void kw_front( TS_UUID *u )
{
	CONST T_OBCRD	*c;

	kw_lock();
	if ( kw_who_ok ) {
		*u = kw_who;
		kw_unlock();
		return;
	}
	kw_unlock();
	c = knl_ses_crd(knl_ses_front());
	*u = ( c != NULL ) ? c->user : ob_user_system;
}

LOCAL void kw_front_put( CONST TS_UUID *u )
{
	kw_lock();
	kw_who = *u;
	kw_who_ok = TRUE;
	kw_unlock();
}

LOCAL BOOL kw_same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( a->d.hi == b->d.hi && a->d.lo == b->d.lo );
}

/* The size of an object's record recno, or -1 when it has none */
LOCAL SZ kw_rec_size_of( ID key, INT recno )
{
	T_OBREC	rec[8];
	INT	cnt = 0, i;
	SZ	size = -1;

	if ( ob_lst_rec(key, rec, 8, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 8; i++ ) {
			if ( rec[i].recno == recno ) size = (SZ)rec[i].size;
		}
	}
	return size;
}

/* The size of an object's record 1: what the dictionary holds, whatever it is */
LOCAL SZ kw_rec_size( ID key )
{
	SZ	size = kw_rec_size_of(key, UD_REC_WORDS);

	return ( size > 0 ) ? size : 0;
}

/*
 * The dictionary of whoever is at the machine, into *u: the one in their
 * own object in USERS (USRES_K_USERDIC), copied from 標準's the first
 * time it is asked for; the words of 利用者 when nobody is logged in.
 * Should USERS give none (a volume made before it), the machine's,
 * SYSDEF_DICT_USER: typing goes on, and the words are not lost. The
 * words (UD_REC_WORDS) and the settings (UD_REC_CONF) are both looked
 * for here alone.
 */
LOCAL ER kw_person( TS_UUID *u )
{
	TS_UUID	who;

	kw_front(&who);
	if ( kw_same(&who, &ob_user_system) ) {
		return E_NOEXS;		/* the screens of the login and the lock: nobody's words (design 8.7.8) */
	}
	if ( knl_usres_find(&who, USRES_K_USERDIC, OB_USR_MAKE, u) >= E_OK ) {
		return E_OK;
	}
	return ts_str_to_uuid(SYSDEF_DICT_USER, u);
}

#ifdef USE_KTEST
/* For a test: whose dictionary is in use now */
EXPORT ER kc_words_dict( TS_UUID *u )
{
	return kw_person(u);
}
#endif

/* The object's record 1, read whole into memory taken for it; NULL when there is no such object */
LOCAL UB *kw_read( INT *p_len )
{
	TS_UUID	u;
	UB	*t;
	SZ	size, asz = 0;
	D	at = 0;
	ID	key;

	*p_len = 0;
	if ( kw_person(&u) < E_OK ) {
		return NULL;
	}
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) {
		return NULL;
	}
	size = kw_rec_size(key);
	t = (UB *)Kmalloc(size + 1);
	while ( t != NULL && at < (D)size ) {
		if ( ob_rea_rec(key, 1, at, t + at, size - at, &asz) < E_OK || asz <= 0 ) break;
		at += asz;
	}
	ob_cls_obj(key);
	if ( t == NULL ) {
		return NULL;
	}
	t[at] = 0;
	*p_len = (INT)at;
	return t;
}

#if USE_MOZC
/*
 * The person's settings (UD_REC_CONF of their dictionary object), read
 * whole into memory taken for them; NULL when the object or the record
 * is not there, which is the engine's defaults.
 */
LOCAL UB *kw_conf_read( INT *p_len )
{
	TS_UUID	u;
	UB	*t = NULL;
	SZ	size, asz = 0;
	D	at = 0;
	ID	key;

	*p_len = 0;
	if ( kw_person(&u) < E_OK ) {
		return NULL;
	}
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) {
		return NULL;
	}
	size = kw_rec_size_of(key, UD_REC_CONF);
	if ( size >= 0 ) {
		t = (UB *)Kmalloc(size + 1);
	}
	while ( t != NULL && at < (D)size ) {
		if ( ob_rea_rec(key, UD_REC_CONF, at, t + at, size - at, &asz) < E_OK || asz <= 0 ) break;
		at += asz;
	}
	ob_cls_obj(key);
	if ( t == NULL ) {
		return NULL;
	}
	t[at] = 0;
	*p_len = (INT)at;
	return t;
}
#endif

/* The words read again, in place of those there were */
LOCAL void kw_load( void )
{
	UB	*t, *old;
	INT	len = 0;

	t = kw_read(&len);
	if ( t == NULL ) {
		t = (UB *)Kmalloc(1);		/* none: no words */
		if ( t == NULL ) return;
		t[0] = 0;
	}
	kw_lock();
	old = kw_text;
	kw_text = t;
	kw_len = len;
	kw_unlock();
	if ( old != NULL ) {
		Kfree(old);
	}
	DLOG(APP, (UB *)"kconv: user dictionary read (%d words)\n", ud_count(t, len));
}

#if USE_MOZC
/* The words as the engine takes them, in memory taken for them; NULL when there is none */
LOCAL UB *kw_engine( INT *p_n )
{
	UB	*b;
	INT	n;

	kw_lock();
	b = (UB *)Kmalloc(kw_len + 16);
	n = ( b != NULL ) ? ud_engine(( kw_text != NULL ) ? kw_text : (CONST UB *)"", kw_len, b, kw_len + 16) : 0;
	kw_unlock();
	if ( b != NULL && n < 0 ) {
		Kfree(b);
		b = NULL;
	}
	*p_n = n;
	return b;
}
#endif

/* ---------------------------------------------------------------- the romaji converter */

/*
 * The composition and what is committed with it go out in one T_KCOUT,
 * whose text holds TSMOZC_TEXT_MAX bytes: the kana kept is no more than
 * leaves room for what one key adds (RK_STEP: up to four romaji settled
 * as kana of two letters each), and when a key would go past it the kana
 * so far is committed first, so nothing typed is lost. A candidate is
 * committed alone, so it may be as long as leaves room for what the key
 * that committed it adds.
 */
#define RK_STEP		32
#define RK_KANA		( TSMOZC_TEXT_MAX - 1 - 2 * RK_STEP )
#define RK_PAGE		9		/* candidates a page of the list shows: keys 1 to 9 choose */

typedef struct {
	BOOL	used;
	UB	kana[TSMOZC_TEXT_MAX];	/* the kana made so far, nk of RK_KANA at most */
	INT	nk;
	UB	roma[4];		/* romaji not yet a kana */
	INT	nr;
	BOOL	conv;			/* converted: a candidate is shown for the kana */
	BOOL	listed;			/* ... and the list of them is shown */
	INT	ncand, sel;
	INT	*coff;			/* where each candidate starts in cand, ncand + 1 of them; grown */
	INT	coffcap;
	UB	*cand;			/* the candidates' words, end to end; grown as they need */
	INT	candcap;
} RKSESS;

/*
 * The sessions, each made once and kept (its number is its place): the
 * table grows by doubling, the one before left in place, so that rk_of
 * reads it without the lock.
 */
LOCAL RKSESS	**volatile rk_sess = NULL;
LOCAL volatile INT rk_nsess = 0;
LOCAL INT	rk_cap = 0;

typedef struct {
	CONST char	*roma;
	CONST char	*kana;
} ROMA;

LOCAL CONST ROMA rk_tab[] = {
	{ "a", "あ" }, { "i", "い" }, { "u", "う" }, { "e", "え" }, { "o", "お" },
	{ "ka", "か" }, { "ki", "き" }, { "ku", "く" }, { "ke", "け" }, { "ko", "こ" },
	{ "sa", "さ" }, { "si", "し" }, { "shi", "し" }, { "su", "す" }, { "se", "せ" }, { "so", "そ" },
	{ "ta", "た" }, { "ti", "ち" }, { "chi", "ち" }, { "tu", "つ" }, { "tsu", "つ" }, { "te", "て" }, { "to", "と" },
	{ "na", "な" }, { "ni", "に" }, { "nu", "ぬ" }, { "ne", "ね" }, { "no", "の" },
	{ "ha", "は" }, { "hi", "ひ" }, { "hu", "ふ" }, { "fu", "ふ" }, { "he", "へ" }, { "ho", "ほ" },
	{ "ma", "ま" }, { "mi", "み" }, { "mu", "む" }, { "me", "め" }, { "mo", "も" },
	{ "ya", "や" }, { "yu", "ゆ" }, { "yo", "よ" },
	{ "ra", "ら" }, { "ri", "り" }, { "ru", "る" }, { "re", "れ" }, { "ro", "ろ" },
	{ "wa", "わ" }, { "wo", "を" }, { "nn", "ん" }, { "n'", "ん" },
	{ "ga", "が" }, { "gi", "ぎ" }, { "gu", "ぐ" }, { "ge", "げ" }, { "go", "ご" },
	{ "za", "ざ" }, { "zi", "じ" }, { "ji", "じ" }, { "zu", "ず" }, { "ze", "ぜ" }, { "zo", "ぞ" },
	{ "da", "だ" }, { "di", "ぢ" }, { "du", "づ" }, { "de", "で" }, { "do", "ど" },
	{ "ba", "ば" }, { "bi", "び" }, { "bu", "ぶ" }, { "be", "べ" }, { "bo", "ぼ" },
	{ "pa", "ぱ" }, { "pi", "ぴ" }, { "pu", "ぷ" }, { "pe", "ぺ" }, { "po", "ぽ" },
	{ "kya", "きゃ" }, { "kyu", "きゅ" }, { "kyo", "きょ" },
	{ "sya", "しゃ" }, { "syu", "しゅ" }, { "syo", "しょ" },
	{ "sha", "しゃ" }, { "shu", "しゅ" }, { "sho", "しょ" },
	{ "tya", "ちゃ" }, { "tyu", "ちゅ" }, { "tyo", "ちょ" },
	{ "cha", "ちゃ" }, { "chu", "ちゅ" }, { "cho", "ちょ" },
	{ "nya", "にゃ" }, { "nyu", "にゅ" }, { "nyo", "にょ" },
	{ "hya", "ひゃ" }, { "hyu", "ひゅ" }, { "hyo", "ひょ" },
	{ "mya", "みゃ" }, { "myu", "みゅ" }, { "myo", "みょ" },
	{ "rya", "りゃ" }, { "ryu", "りゅ" }, { "ryo", "りょ" },
	{ "gya", "ぎゃ" }, { "gyu", "ぎゅ" }, { "gyo", "ぎょ" },
	{ "ja", "じゃ" }, { "ju", "じゅ" }, { "jo", "じょ" },
	{ "zya", "じゃ" }, { "zyu", "じゅ" }, { "zyo", "じょ" },
	{ "bya", "びゃ" }, { "byu", "びゅ" }, { "byo", "びょ" },
	{ "pya", "ぴゃ" }, { "pyu", "ぴゅ" }, { "pyo", "ぴょ" },
	{ "fa", "ふぁ" }, { "fi", "ふぃ" }, { "fe", "ふぇ" }, { "fo", "ふぉ" },
	{ "xa", "ぁ" }, { "xi", "ぃ" }, { "xu", "ぅ" }, { "xe", "ぇ" }, { "xo", "ぉ" },
	{ "xtu", "っ" }, { "xya", "ゃ" }, { "xyu", "ゅ" }, { "xyo", "ょ" },
	{ "-", "ー" }, { ",", "、" }, { ".", "。" }, { "[", "「" }, { "]", "」" },
};

LOCAL BOOL rk_vowel( UB c )
{
	return (BOOL)( c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o' );
}

/*
 * The romaji typed so far looked up: 2 when it is a whole entry (the
 * kana given), 1 when an entry starts with it, 0 when none does.
 */
LOCAL INT rk_look( CONST UB *r, INT n, CONST char **p_kana )
{
	UINT	i;
	INT	k;
	BOOL	prefix = FALSE;

	for ( i = 0; i < sizeof(rk_tab) / sizeof(rk_tab[0]); i++ ) {
		CONST char	*e = rk_tab[i].roma;

		for ( k = 0; k < n && e[k] != 0 && e[k] == (char)r[k]; k++ ) {
			;
		}
		if ( k == n ) {
			if ( e[k] == 0 ) {
				*p_kana = rk_tab[i].kana;
				return 2;
			}
			prefix = TRUE;
		}
	}
	return prefix ? 1 : 0;
}

LOCAL void rk_put( RKSESS *s, CONST char *t )
{
	INT	i;

	/* rk_key commits the kana before a key could go past RK_KANA: this stops only past the field */
	for ( i = 0; t[i] != 0 && s->nk < TSMOZC_TEXT_MAX - 1; i++ ) {
		s->kana[s->nk++] = (UB)t[i];
	}
}

/* The romaji waiting, settled as it stands: a lone n is ん */
LOCAL void rk_settle( RKSESS *s )
{
	INT	k;

	if ( s->nr == 1 && s->roma[0] == 'n' ) {
		rk_put(s, "ん");
	} else {
		for ( k = 0; k < s->nr; k++ ) {
			UB	one[2] = { s->roma[k], 0 };

			rk_put(s, (CONST char *)one);
		}
	}
	s->nr = 0;
}

/* A letter typed: the romaji waiting turned into kana as far as it goes */
LOCAL void rk_letter( RKSESS *s, UB c )
{
	CONST char	*kana = NULL;
	INT		m, k;

	if ( s->nr >= (INT)sizeof(s->roma) ) {
		rk_settle(s);
	}
	s->roma[s->nr++] = c;
	for ( ;; ) {
		m = rk_look(s->roma, s->nr, &kana);
		if ( m == 2 ) {
			rk_put(s, kana);
			s->nr = 0;
			return;
		}
		if ( m == 1 ) {
			return;			/* more to come */
		}
		/* the first letter settles: ん, っ, or itself */
		if ( s->nr >= 2 && s->roma[0] == 'n' && !rk_vowel(s->roma[1])
		  && s->roma[1] != 'y' ) {
			rk_put(s, "ん");
		} else if ( s->nr >= 2 && s->roma[0] == s->roma[1]
			 && !rk_vowel(s->roma[0]) ) {
			rk_put(s, "っ");
		} else {
			UB	one[2] = { s->roma[0], 0 };

			rk_put(s, (CONST char *)one);
		}
		for ( k = 0; k + 1 < s->nr; k++ ) {
			s->roma[k] = s->roma[k + 1];
		}
		s->nr--;
		if ( s->nr == 0 ) {
			return;
		}
	}
}

/* The composition, as the port takes it: one clause, the caret at its end */
LOCAL void rk_out( RKSESS *s, T_KCOUT *out, CONST UB *committed, INT nc )
{
	INT	at = 0, i;

	knl_memset(out, 0, sizeof(*out));
	if ( nc > 0 ) {
		for ( i = 0; i < nc && at < TSMOZC_TEXT_MAX - 1; i++ ) {
			out->text[at++] = (char)committed[i];
		}
		out->n_out = 1;
		out->n_cl = 1;
		out->cl[1] = at;
	}
	if ( s->conv ) {
		/* the candidate chosen, standing for the kana */
		out->cl[out->n_cl] = at;
		for ( i = s->coff[s->sel]; i < s->coff[s->sel + 1] && at < TSMOZC_TEXT_MAX - 1; i++ ) {
			out->text[at++] = (char)s->cand[i];
		}
		out->n_cl++;
		out->cl[out->n_cl] = at;
		out->clause = out->n_cl - 1;
		out->sel = s->sel + 1;
	} else if ( s->nk + s->nr > 0 ) {
		out->cl[out->n_cl] = at;
		for ( i = 0; i < s->nk && at < TSMOZC_TEXT_MAX - 1; i++ ) {
			out->text[at++] = (char)s->kana[i];
		}
		for ( i = 0; i < s->nr && at < TSMOZC_TEXT_MAX - 1; i++ ) {
			out->text[at++] = (char)s->roma[i];
		}
		out->n_cl++;
		out->cl[out->n_cl] = at;
		out->clause = out->n_cl - 1;
	}
	out->text[at] = 0;
	out->caret = at;
}

/* Hiragana in n bytes of UTF-8 turned into katakana where they stand */
LOCAL void to_katakana( UB *p, INT n )
{
	INT	i;

	for ( i = 0; i + 2 < n; i++ ) {
		UB	a = p[i], b = p[i + 1], c = p[i + 2];
		UINT	u;

		if ( ( a & 0xF0 ) != 0xE0 ) {
			continue;
		}
		u = ( (UINT)( a & 0x0F ) << 12 ) | ( (UINT)( b & 0x3F ) << 6 ) | ( c & 0x3F );
		if ( u >= 0x3041 && u <= 0x3096 ) {
			u += 0x60;
			p[i] = (UB)( 0xE0 | ( u >> 12 ) );
			p[i + 1] = (UB)( 0x80 | ( ( u >> 6 ) & 0x3F ) );
			p[i + 2] = (UB)( 0x80 | ( u & 0x3F ) );
		}
		i += 2;
	}
}

/* The composition's hiragana from byte from on turned into katakana */
LOCAL void rk_katakana( RKSESS *s, INT from )
{
	to_katakana(s->kana + from, s->nk - from);
}

/* A candidate added, unless it is one already there */
LOCAL void rk_cand_add( RKSESS *s, CONST UB *w, INT n )
{
	INT	k, i, at = s->coff[s->ncand];

	/* the composition handed out holds TSMOZC_TEXT_MAX bytes: a longer word could not be committed whole */
	if ( n <= 0 || n > RK_KANA ) {
		return;
	}
	if ( s->ncand + 2 > s->coffcap ) {
		INT	cap = ( s->coffcap > 0 ) ? s->coffcap * 2 : 16, *nc;

		while ( cap < s->ncand + 2 ) cap *= 2;
		nc = (INT *)Kmalloc(sizeof(INT) * (SZ)cap);
		if ( nc == NULL ) {
			return;
		}
		knl_memcpy(nc, s->coff, sizeof(INT) * (SZ)( s->ncand + 1 ));
		Kfree(s->coff);
		s->coff = nc;
		s->coffcap = cap;
	}
	if ( at + n > s->candcap ) {
		INT	cap = ( s->candcap > 0 ) ? s->candcap : 256;
		UB	*nb;

		while ( cap < at + n ) cap *= 2;
		nb = (UB *)Kmalloc(cap);
		if ( nb == NULL ) {
			return;
		}
		if ( s->cand != NULL ) {
			knl_memcpy(nb, s->cand, at);
			Kfree(s->cand);
		}
		s->cand = nb;
		s->candcap = cap;
	}
	for ( k = 0; k < s->ncand; k++ ) {
		if ( s->coff[k + 1] - s->coff[k] != n ) continue;
		for ( i = 0; i < n && s->cand[s->coff[k] + i] == w[i]; i++ ) ;
		if ( i == n ) return;
	}
	for ( i = 0; i < n; i++ ) s->cand[at + i] = w[i];
	s->ncand++;
	s->coff[s->ncand] = at + n;
}

/*
 * The kana composed looked up in the user's words: when there are any,
 * the candidates are they, the kana in hiragana and in katakana, the
 * first shown, and TRUE.
 */
LOCAL BOOL rk_convert( RKSESS *s )
{
	UDENT	*e = NULL;
	UB	y[TSMOZC_TEXT_MAX];
	INT	n, i;

	if ( s->nk <= 0 ) {
		return FALSE;
	}
	if ( s->coff == NULL ) {
		s->coff = (INT *)Kmalloc(sizeof(INT) * 16);
		if ( s->coff == NULL ) return FALSE;
		s->coffcap = 16;
	}
	for ( i = 0; i < s->nk; i++ ) y[i] = s->kana[i];
	ud_hira(y, s->nk);
	s->ncand = 0;
	s->coff[0] = 0;
	kw_lock();
	/* every word the reading has: asked how many, then taken */
	n = ( kw_text != NULL ) ? ud_lookup(kw_text, kw_len, y, s->nk, NULL, 0) : 0;
	if ( n > 0 ) {
		e = (UDENT *)Kmalloc(sizeof(UDENT) * (SZ)n);
		n = ( e != NULL ) ? ud_lookup(kw_text, kw_len, y, s->nk, e, n) : 0;
	}
	for ( i = 0; i < n; i++ ) {
		rk_cand_add(s, e[i].word, e[i].nword);	/* copied while the text cannot change */
	}
	kw_unlock();
	if ( e != NULL ) Kfree(e);
	if ( s->ncand == 0 ) {
		return FALSE;
	}
	rk_cand_add(s, y, s->nk);
	to_katakana(y, s->nk);
	rk_cand_add(s, y, s->nk);
	s->conv = TRUE;
	s->listed = FALSE;
	s->sel = 0;
	return TRUE;
}

/* The candidate shown, committed: into done (n bytes there), the composition emptied */
LOCAL INT rk_fix( RKSESS *s, UB *done )
{
	INT	n = 0, i;

	if ( s->conv ) {
		for ( i = s->coff[s->sel]; i < s->coff[s->sel + 1]; i++ ) done[n++] = s->cand[i];
		s->conv = FALSE;
		s->nk = s->nr = 0;
	}
	return n;
}

/* A character of the BMP put as UTF-8 */
LOCAL void rk_put_u( RKSESS *s, UINT u )
{
	UB	t[4];

	if ( u < 0x80 ) {
		t[0] = (UB)u;  t[1] = 0;
	} else if ( u < 0x800 ) {
		t[0] = (UB)( 0xC0 | ( u >> 6 ) );
		t[1] = (UB)( 0x80 | ( u & 0x3F ) );  t[2] = 0;
	} else {
		t[0] = (UB)( 0xE0 | ( u >> 12 ) );
		t[1] = (UB)( 0x80 | ( ( u >> 6 ) & 0x3F ) );
		t[2] = (UB)( 0x80 | ( u & 0x3F ) );  t[3] = 0;
	}
	rk_put(s, (CONST char *)t);
}

/* A kana key's TRON code as its character, or 0 for one that is not */
LOCAL UINT rk_tc_ucs( UINT tc )
{
	LOCAL CONST UH	sign[][2] = {
		{ 0x213C, 0x30FC },	/* ー */
		{ 0x212B, 0x309B },	/* ゛ */
		{ 0x212C, 0x309C },	/* ゜ */
		{ 0x2156, 0x300C },	/* 「 */
		{ 0x2157, 0x300D },	/* 」 */
		{ 0x2122, 0x3001 },	/* 、 */
		{ 0x2123, 0x3002 },	/* 。 */
		{ 0x2126, 0x30FB },	/* ・ */
	};
	UINT	i;

	if ( tc >= 0x2421 && tc <= 0x2473 ) {
		return 0x3041 + ( tc - 0x2421 );
	}
	if ( tc >= 0x2521 && tc <= 0x2576 ) {
		return 0x30A1 + ( tc - 0x2521 );
	}
	for ( i = 0; i < sizeof(sign) / sizeof(sign[0]); i++ ) {
		if ( sign[i][0] == tc ) {
			return sign[i][1];
		}
	}
	return 0;
}

/*
 * A voiced sound mark (゛, or ゜ when half) typed after a kana: the kana
 * before it voiced when it can be, TRUE then.
 */
LOCAL BOOL rk_voice( RKSESS *s, BOOL half )
{
	UB	*p;
	UINT	u, h, to = 0;

	if ( s->nk < 3 ) {
		return FALSE;
	}
	p = &s->kana[s->nk - 3];
	if ( ( p[0] & 0xF0 ) != 0xE0 ) {
		return FALSE;
	}
	u = ( (UINT)( p[0] & 0x0F ) << 12 ) | ( (UINT)( p[1] & 0x3F ) << 6 ) | ( p[2] & 0x3F );
	h = ( u >= 0x30A1 && u <= 0x30F6 ) ? u - 0x60 : u;	/* as hiragana */
	if ( h >= 0x306F && h <= 0x307B && ( h - 0x306F ) % 3 == 0 ) {
		to = h + ( half ? 2 : 1 );			/* は行 */
	} else if ( !half && h >= 0x304B && h <= 0x3061 && ( h - 0x304B ) % 2 == 0 ) {
		to = h + 1;					/* か行 to ち */
	} else if ( !half && h >= 0x3064 && h <= 0x3068 && ( h - 0x3064 ) % 2 == 0 ) {
		to = h + 1;					/* つ, て, と */
	} else if ( !half && h == 0x3046 ) {
		to = 0x3094;					/* ゔ */
	}
	if ( to == 0 ) {
		return FALSE;
	}
	s->nk -= 3;
	rk_put_u(s, ( u != h ) ? to + 0x60 : to);
	return TRUE;
}

LOCAL INT rk_open( void )
{
	RKSESS	**t, *s;
	INT	i, cap;

	kw_lock();
	for ( i = 0; i < rk_nsess; i++ ) {
		if ( !rk_sess[i]->used ) {
			s = rk_sess[i];
			knl_memset(s, 0, sizeof(*s));
			s->used = TRUE;
			kw_unlock();
			return i + 1;
		}
	}
	/* one more: the table doubled when it is full (the one before is not let go) */
	t = rk_sess;
	cap = rk_cap;
	if ( rk_nsess >= rk_cap ) {
		cap = ( rk_cap > 0 ) ? rk_cap * 2 : 8;
		t = (RKSESS **)Kcalloc((SZ)cap, sizeof(RKSESS *));
		if ( t == NULL ) {
			kw_unlock();
			return E_NOMEM;
		}
		for ( i = 0; i < rk_nsess; i++ ) t[i] = rk_sess[i];
	}
	s = (RKSESS *)Kcalloc(1, sizeof(RKSESS));
	if ( s == NULL ) {
		if ( t != rk_sess ) Kfree(t);
		kw_unlock();
		return E_NOMEM;
	}
	s->used = TRUE;
	t[rk_nsess] = s;
	rk_sess = t;
	rk_cap = cap;
	rk_nsess++;
	i = rk_nsess;
	kw_unlock();
	return i;
}

LOCAL RKSESS *rk_of( INT kid )
{
	INT	n = rk_nsess;
	RKSESS	**t = rk_sess;

	return ( t != NULL && kid >= 1 && kid <= n && t[kid - 1]->used ) ? t[kid - 1] : NULL;
}

/*
 * A key while a candidate is shown: the flags of what it did to the
 * conversion, or -1 for a key that types on, before which the
 * candidate is committed.
 */
LOCAL INT rk_conv_key( RKSESS *s, UINT code, T_KCOUT *out )
{
	UB	done[TSMOZC_TEXT_MAX];
	INT	n;

	switch ( code ) {
	case TSMOZC_K_SPACE:
	case TSMOZC_K_CNV:
	case TSMOZC_K_DOWN:
	case TSMOZC_K_SC_D:
	case TSMOZC_K_UP:
	case TSMOZC_K_SC_U: {
		/* the next candidate, and from the second conversion on the list of them */
		BOOL	was = s->listed;

		if ( code == TSMOZC_K_UP || code == TSMOZC_K_SC_U ) {
			s->sel = ( s->sel + s->ncand - 1 ) % s->ncand;
		} else {
			s->sel = ( s->sel + 1 ) % s->ncand;
		}
		s->listed = TRUE;
		rk_out(s, out, NULL, 0);
		return TSMOZC_CNV | TSMOZC_LIST | ( was ? 0 : TSMOZC_LISTCHG );
	}
	case TSMOZC_K_CR:
	case TSMOZC_K_NL:
	case TSMOZC_K_IEND:
		n = rk_fix(s, done);
		rk_out(s, out, done, n);
		return TSMOZC_OUT | TSMOZC_CNV;
	case TSMOZC_K_BS:
	case TSMOZC_K_ESC:
	case TSMOZC_K_CAN:
		/* back to the kana */
		s->conv = FALSE;
		s->listed = FALSE;
		rk_out(s, out, NULL, 0);
		return TSMOZC_CNV | TSMOZC_CAR;
	case TSMOZC_K_LIST_PREV:
	case TSMOZC_K_LIST_NEXT:
	case TSMOZC_K_PG_U:
	case TSMOZC_K_PG_D: {
		/* the page before or after, its first candidate chosen; the first and last pages go round */
		INT	pages = ( s->ncand + RK_PAGE - 1 ) / RK_PAGE, pg = s->sel / RK_PAGE;

		if ( s->listed && pages > 1 ) {
			pg = ( code == TSMOZC_K_LIST_PREV || code == TSMOZC_K_PG_U ) ? ( pg + pages - 1 ) % pages
										     : ( pg + 1 ) % pages;
			s->sel = pg * RK_PAGE;
			rk_out(s, out, NULL, 0);
			return TSMOZC_CNV | TSMOZC_LIST | TSMOZC_LISTCHG;
		}
		rk_out(s, out, NULL, 0);
		return s->listed ? TSMOZC_LIST : 0;
	}
	default:
		return -1;
	}
}

LOCAL INT rk_key( INT kid, UINT code, UINT stat, T_KCOUT *out )
{
	RKSESS	*s = rk_of(kid);
	BOOL	busy, kata = (BOOL)( ( stat & TSMOZC_S_KANA ) != 0 );
	UB	done[TSMOZC_TEXT_MAX];
	INT	was, nd = 0, r;
	UINT	u, also;

	if ( s == NULL ) {
		return E_ID;
	}
	if ( s->conv ) {
		r = rk_conv_key(s, code, out);
		if ( r >= 0 ) {
			return r;
		}
		nd = rk_fix(s, done);			/* typing on: what was shown is committed */
	}
	/*
	 * A key that types, with the kana near as long as it is kept: the
	 * kana so far committed first, the key starting what comes after
	 */
	if ( nd == 0 && s->nk + RK_STEP > RK_KANA
	  && ( ( code > 0x20 && code < 0x7F ) || ( code != TSMOZC_K_SPACE && rk_tc_ucs(code) != 0 ) ) ) {
		for ( nd = 0; nd < s->nk; nd++ ) done[nd] = s->kana[nd];
		s->nk = 0;
	}
	also = ( nd > 0 ) ? TSMOZC_OUT : 0;
	busy = (BOOL)( s->nk + s->nr > 0 );
	was = s->nk;
	if ( ( code >= 'a' && code <= 'z' ) || code == '-' || code == ','
	  || code == '.' || code == '[' || code == ']' || code == '\'' ) {
		rk_letter(s, (UB)code);
		if ( kata ) {
			rk_katakana(s, was);
		}
		rk_out(s, out, done, nd);
		return TSMOZC_CNV | TSMOZC_CAR | also;
	}
	if ( code > 0x20 && code < 0x7F ) {
		UB	one[2] = { (UB)code, 0 };

		rk_settle(s);
		rk_put(s, (CONST char *)one);
		rk_out(s, out, done, nd);
		return TSMOZC_CNV | TSMOZC_CAR | also;
	}
	/* a kana key: the kana itself, or the mark voicing the one before */
	u = ( code != TSMOZC_K_SPACE ) ? rk_tc_ucs(code) : 0;
	if ( u != 0 ) {
		rk_settle(s);
		was = s->nk;
		if ( ( u != 0x309B && u != 0x309C ) || !rk_voice(s, (BOOL)( u == 0x309C )) ) {
			rk_put_u(s, u);
		}
		if ( kata ) {
			rk_katakana(s, was);
		}
		rk_out(s, out, done, nd);
		return TSMOZC_CNV | TSMOZC_CAR | also;
	}
	if ( !busy ) {
		if ( nd > 0 ) {
			rk_out(s, out, done, nd);
			return TSMOZC_OUT | TSMOZC_CNV;
		}
		return KC_NOTMINE;
	}
	switch ( code ) {
	case TSMOZC_K_SPACE:
	case TSMOZC_K_CNV:
		/* the user's words for the reading, when there are any */
		rk_settle(s);
		if ( rk_convert(s) ) {
			rk_out(s, out, NULL, 0);
			return TSMOZC_CNV | TSMOZC_CL | TSMOZC_CAR;
		}
		/* there is nothing to convert it to: committed as below */
		/* fall through */
	case TSMOZC_K_CR:
	case TSMOZC_K_NL:
	case TSMOZC_K_IEND: {
		/* committed as it stands */
		UB	all[TSMOZC_TEXT_MAX];
		INT	n = 0, i;

		rk_settle(s);
		for ( i = 0; i < s->nk; i++ ) all[n++] = s->kana[i];
		s->nk = 0;
		rk_out(s, out, all, n);
		return TSMOZC_OUT | TSMOZC_CNV;
	}
	case TSMOZC_K_BS:
		if ( s->nr > 0 ) {
			s->nr--;
		} else if ( s->nk > 0 ) {
			do {
				s->nk--;
			} while ( s->nk > 0 && ( s->kana[s->nk] & 0xC0 ) == 0x80 );
		}
		rk_out(s, out, NULL, 0);
		return TSMOZC_CNV | TSMOZC_CAR;
	case TSMOZC_K_ESC:
	case TSMOZC_K_CAN:
		s->nk = s->nr = 0;
		rk_out(s, out, NULL, 0);
		return TSMOZC_CNV;
	case TSMOZC_K_KATA:
		rk_settle(s);
		rk_katakana(s, 0);
		rk_out(s, out, NULL, 0);
		return TSMOZC_CNV;
	default:
		rk_out(s, out, NULL, 0);
		return 0;			/* taken, and nothing done */
	}
}

/* The candidates shown, as kc_list gives them; the one chosen (from 1), or E_NOEXS */
LOCAL INT rk_list( INT kid, UB *buf, INT size, INT *p_count, INT *p_first, INT *p_total )
{
	RKSESS	*s = rk_of(kid);
	INT	k, i, at = 0, n = 0, first;

	if ( s == NULL || !s->conv || buf == NULL || size <= 0 ) {
		return E_NOEXS;
	}
	/* the page of RK_PAGE the one chosen is on */
	first = s->sel - s->sel % RK_PAGE;
	for ( k = first; k < s->ncand && k < first + RK_PAGE; k++ ) {
		INT	len = s->coff[k + 1] - s->coff[k];

		if ( at + len + 1 > size ) break;
		for ( i = 0; i < len; i++ ) buf[at++] = s->cand[s->coff[k] + i];
		buf[at++] = 0;
		n++;
	}
	if ( p_count != NULL ) *p_count = n;
	if ( p_first != NULL ) *p_first = first + 1;
	if ( p_total != NULL ) *p_total = s->ncand;
	return s->sel + 1;
}

/* Candidate n (from 1) chosen and committed */
LOCAL INT rk_choose( INT kid, INT n, T_KCOUT *out )
{
	RKSESS	*s = rk_of(kid);
	UB	done[TSMOZC_TEXT_MAX];
	INT	nd;

	if ( s == NULL || !s->conv ) {
		return KC_NOTMINE;
	}
	if ( n < 1 || n > s->ncand ) {
		return E_PAR;
	}
	s->sel = n - 1;
	nd = rk_fix(s, done);
	rk_out(s, out, done, nd);
	return TSMOZC_OUT | TSMOZC_CNV;
}

/* ---------------------------------------------------------------- mozc */

#if USE_MOZC

/*
 * The engine's task. A request is put in kc_req and the task woken; it
 * answers in the request and wakes the caller. Callers take turns. The
 * request the engine works on is a job of its own (KCJOB), not the
 * caller's: a caller that stops waiting leaves the job to the engine,
 * which frees it when done, so that nothing is written to a caller's
 * stack or buffers after it has returned. A job lives only while its
 * caller holds the turn (kc_turn, a mutex): 強制終了 does not stop a
 * task of the desktop that holds a mutex but cuts its wait for the
 * answer (an event flag, kc_dflg), and the caller then gives the job up
 * itself; so no job is left behind by a task stopped where it stood.
 */
#define KC_STACK	( 8 * 1024 * 1024 )
#define KC_HEAP_MB	256

typedef struct {
	INT		op;
	INT		kid;
	UINT		code, stat;
	INT		n;
	T_KCOUT		*out;
	UB		*buf;
	INT		size;
	INT		*p1, *p2, *p3;
	INT		ret;
	volatile BOOL	done;		/* the engine has answered this one */
} KCREQ;

#define OP_OPEN		1
#define OP_CLOSE	2
#define OP_KEY		3
#define OP_CHOOSE	4
#define OP_LIST		5
#define OP_INPUT	6
#define OP_WORDS	7
#define OP_CONFIG	8
#define OP_CLEAR	9
#define OP_FOLLOW	10
#define OP_FLUSH	11

/*
 * The settings and the clearing are the engine's from when it could be
 * told them: an engine object made before has neither, and an image
 * linked with it converts with the engine's defaults.
 */
IMPORT int tsmozc_config( const char *text, unsigned long size ) __attribute__((weak));
IMPORT int tsmozc_clear( void ) __attribute__((weak));

LOCAL TS_UUID		kc_lbox;			/* the 学習箱 the engine's files are in (kc_box) */
LOCAL volatile BOOL	kc_lbox_ok = FALSE;
/*
 * Whose 学習箱 that is: the person the engine learnt for, changed only
 * where what it learnt is written out (OP_FOLLOW), so that what one
 * person taught it never goes to the box of the one after
 */
LOCAL TS_UUID		kc_lwho;
LOCAL volatile BOOL	kc_lwho_ok = FALSE;

/* The engine follows the person whose words are typed with: their box from the next file opened */
LOCAL void kc_lwho_follow( void )
{
	kw_front(&kc_lwho);
	kc_lwho_ok = TRUE;
	kc_lbox_ok = FALSE;
}
LOCAL ID	kc_task = 0;
LOCAL ID	kc_go;			/* a semaphore: a request put in kc_req */
LOCAL ID	kc_dflg;		/* an event flag: bit 1, a job answered */
LOCAL ID	kc_turn;		/* a mutex: one request at a time */
LOCAL KCREQ	*kc_req;		/* the request not yet taken by the engine, NULL none; under kc_jmtx */
LOCAL KCREQ	*kc_cur = NULL;		/* the request the engine works on, NULL none */
LOCAL ID	kc_jmtx;		/* a mutex (TA_INHERIT): kc_req, a job's done and gone */
#if USE_KTEST
EXPORT volatile BOOL	kc_test_hold = FALSE;	/* the tests: the engine holds the request it took, unanswered */
#endif

/*
 * A request as the engine works on it: the caller's copied in, with
 * room of its own for what the engine writes (q's pointers point here)
 */
typedef struct {
	KCREQ	q;			/* first: the engine's KCREQ * is the job's */
	T_KCOUT	out;
	INT	v1, v2, v3;
	BOOL	gone;			/* the caller stopped waiting: the engine frees the job */
	UB	data[];			/* the caller's buf, copied */
} KCJOB;

/* The engine's answer to job r given: to its caller, or the job freed when the caller has gone */
LOCAL void kc_finish( KCREQ *r )
{
	KCJOB	*j = (KCJOB *)r;

	kc_cur = NULL;
	tk_loc_mtx(kc_jmtx, TMO_FEVR);
	if ( j->gone ) {
		Kfree(j);
		tk_unl_mtx(kc_jmtx);
		DLOG(APP, (UB *)"kconv: a request given up on, freed as answered\n");
		return;
	}
	r->done = TRUE;
	tk_set_flg(kc_dflg, 1);
	tk_unl_mtx(kc_jmtx);
}

LOCAL volatile BOOL	kc_up = FALSE;		/* the engine is made and running */
LOCAL volatile BOOL	kc_gone = FALSE;	/* it could not be, or it stopped */

IMPORT void (*__tsmozc_init_start[])( void );
IMPORT void (*__tsmozc_init_end[])( void );

#define KC_DICT_CHUNK	( 1024 * 1024 )

/*
 * The dictionary: record 1 of the dictionary object (design 18.20), read
 * whole into pages of its own that stay while the engine runs. NULL when
 * the object is not there or cannot be read.
 */
LOCAL UB *kc_dict( SZ *p_size )
{
	TS_UUID	u;
	T_OBREC	rec[4];
	UB	*d = NULL;
	SZ	size = 0, asz = 0;
	D	at = 0;
	INT	cnt = 0, i;
	ID	key;
	ER	er = E_OK;

	if ( ts_str_to_uuid(SYSDEF_DICT_MOZC, &u) < E_OK ) {
		return NULL;
	}
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) {
		return NULL;
	}
	if ( ob_lst_rec(key, rec, 4, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt; i++ ) {
			if ( rec[i].recno == 1 ) size = (SZ)rec[i].size;
		}
	}
	if ( size > 0 ) {
		d = (UB *)knl_vmap(( size + 4095 ) / 4096, 0);
	}
	while ( d != NULL && at < (D)size && er >= E_OK ) {
		er = ob_rea_rec(key, 1, at, d + at,
				( size - at < KC_DICT_CHUNK ) ? size - at : KC_DICT_CHUNK, &asz);
		if ( er >= E_OK && asz <= 0 ) er = E_IO;
		at += asz;
	}
	ob_cls_obj(key);
	if ( d == NULL || er < E_OK ) {
		return NULL;				/* the pages stay the engine's */
	}
	*p_size = size;
	return d;
}

LOCAL void kc_serve( INT stacd, void *exinf )
{
	void	(**f)( void );
	UB	*dict;
	SZ	dsize = 0;

	/* the engine's static constructors, then the engine */
	for ( f = __tsmozc_init_start; f < __tsmozc_init_end; f++ ) {
		(*f)();
	}
	dict = kc_dict(&dsize);
	if ( dict == NULL ) {
		DLOG(APP, (UB *)"kconv: no dictionary for mozc\n");
		knl_sys_note(SN_WARN, "kconv.mozc", NULL, NULL, "かな漢字変換を使えません",
			     "かな漢字変換の辞書が見つからないため、漢字に変換できません。\n"
			     "ひらがなとカタカナは、これまでどおり入力できます。");
		kc_gone = TRUE;
		tk_ext_tsk();
	}
	if ( tsmozc_start(dict, (unsigned long)dsize) < 0 ) {
		DLOG(APP, (UB *)"kconv: mozc could not be started\n");
		knl_sys_note(SN_WARN, "kconv.mozc", NULL, NULL, "かな漢字変換を使えません",
			     "かな漢字変換を起動できなかったため、漢字に変換できません。\n"
			     "ひらがなとカタカナは、これまでどおり入力できます。");
		kc_gone = TRUE;
		tk_ext_tsk();
	}
	DLOG(APP, (UB *)"kconv: mozc started (%s)\n", tsmozc_note());
	/* the user's words, as its user dictionary */
	{
		UB	*w;
		INT	n = 0;

		if ( kw_text == NULL ) {
			kw_load();
		}
		w = kw_engine(&n);
		if ( w != NULL ) {
			if ( tsmozc_words((CONST char *)w, (unsigned long)n) < 0 ) {
				DLOG(APP, (UB *)"kconv: mozc did not take the user dictionary\n");
			}
			Kfree(w);
		}
	}
	/* the person's settings */
	if ( tsmozc_config != NULL ) {
		UB	*c;
		INT	n = 0;

		c = kw_conf_read(&n);
		(void)tsmozc_config(( c != NULL ) ? (CONST char *)c : "", (unsigned long)n);
		DLOG(APP, (UB *)"kconv: settings given to mozc (%d bytes)\n", n);
		if ( c != NULL ) Kfree(c);
	}
	kc_up = TRUE;

	for ( ;; ) {
		KCREQ	*r;

		if ( tk_wai_sem(kc_go, 1, TMO_FEVR) < E_OK ) {
			continue;
		}
		tk_loc_mtx(kc_jmtx, TMO_FEVR);
		r = kc_req;
		kc_req = NULL;
		kc_cur = r;
		tk_unl_mtx(kc_jmtx);
		if ( r == NULL ) {
			continue;		/* withdrawn before it was taken */
		}
#if USE_KTEST
		while ( kc_test_hold ) {
			tk_dly_tsk(10);
		}
#endif
		switch ( r->op ) {
		case OP_OPEN:
			r->ret = tsmozc_open(TSMOZC_M_ROMAN);
			break;
		case OP_CLOSE:
			tsmozc_close(r->kid);
			r->ret = E_OK;
			break;
		case OP_KEY:
			r->ret = tsmozc_key(r->kid, r->code, r->stat, r->out);
			break;
		case OP_CHOOSE:
			r->ret = tsmozc_choose(r->kid, r->n, r->out);
			break;
		case OP_INPUT:
			r->ret = ( tsmozc_input(r->kid, r->n) < 0 ) ? E_PAR : E_OK;
			break;
		case OP_LIST:
			r->ret = tsmozc_list(r->kid, (char *)r->buf, r->size,
					     r->p1, r->p2, r->p3);
			break;
		case OP_WORDS:
			r->ret = ( tsmozc_words((CONST char *)r->buf, (unsigned long)r->size) < 0 ) ? E_IO : E_OK;
			break;
		case OP_CONFIG:
			r->ret = ( tsmozc_config == NULL ) ? E_NOSPT
				 : ( tsmozc_config((CONST char *)r->buf, (unsigned long)r->size) < 0 ) ? E_IO : E_OK;
			break;
		case OP_CLEAR:
			/* only what the engine learnt for the person who asks: their own 学習箱 (r->buf) */
			if ( !kc_lwho_ok ) {
				kw_front(&kc_lwho);
				kc_lwho_ok = TRUE;
			}
			if ( kw_same(&kc_lwho, &ob_user_system) || !kw_same(&kc_lwho, (CONST TS_UUID *)r->buf) ) {
				r->ret = E_BUSY;
				break;
			}
			r->ret = ( tsmozc_clear == NULL ) ? E_NOSPT : ( tsmozc_clear() < 0 ) ? E_IO : E_OK;
			break;
		case OP_FOLLOW:
			/*
			 * What was learnt written to the box it came from. What the
			 * engine holds of it in memory -- the history of the
			 * predictions, of the segments and of the boundaries --
			 * is let go next, with the box taken away first, so that
			 * clearing writes nothing to anyone's: the new person's
			 * box is not read into memory still holding the one
			 * before's, and nothing of the one before's is written to
			 * the new one's (a box with no history leaves the history
			 * empty). The next file opened finds the new one's; the
			 * engine reads them when it is given the words
			 * (kc_words_reload), which follows this.
			 */
			tsmozc_flush();
			kc_lwho = ob_user_system;
			kc_lwho_ok = TRUE;
			kc_lbox_ok = FALSE;
			if ( tsmozc_clear != NULL ) (void)tsmozc_clear();
			kc_lwho_follow();
			r->ret = E_OK;
			break;
		case OP_FLUSH:
			tsmozc_flush();
			r->ret = E_OK;
			break;
		default:
			r->ret = E_PAR;
			break;
		}
		kc_finish(r);
	}
}

/*
 * A request done by the engine's task: its answer. The engine works on a
 * copy (KCJOB), made, answered and freed while the caller holds the turn
 * (kc_turn), and its results are copied back to r under kc_jmtx: a task
 * of the desktop holding a mutex is not stopped by 強制終了, so the job
 * is never left half handed back. A wait that ends unanswered -- the
 * engine not answering in 10 seconds, or the wait cut (E_RLWAI, 強制終了
 * starting the desktop again) -- withdraws a job the engine has not
 * taken, or leaves one it has taken to it, which frees it if it ever
 * answers. After 10 seconds the engine is not asked again.
 */
LOCAL INT kc_call( KCREQ *r )
{
	KCJOB	*j;
	SZ	len;
	UINT	ptn;
	ER	er;

	if ( !kc_up ) {
		return E_NOEXS;
	}
	len = ( r->buf == NULL ) ? 0 : ( r->op == OP_CLEAR ) ? (SZ)sizeof(TS_UUID)
	    : ( r->size > 0 ) ? (SZ)r->size : 0;
	if ( tk_loc_mtx(kc_turn, TMO_FEVR) < E_OK ) {
		return E_SYS;
	}
	if ( !kc_up ) {
		tk_unl_mtx(kc_turn);
		return E_NOEXS;
	}
	j = (KCJOB *)Kmalloc(sizeof(KCJOB) + (size_t)len);
	if ( j == NULL ) {
		tk_unl_mtx(kc_turn);
		return E_NOMEM;
	}
	j->q = *r;
	j->q.done = FALSE;
	j->gone = FALSE;
	if ( r->out != NULL ) {
		j->out = *r->out;
		j->q.out = &j->out;
	}
	j->v1 = j->v2 = j->v3 = 0;
	if ( r->p1 != NULL ) j->q.p1 = &j->v1;
	if ( r->p2 != NULL ) j->q.p2 = &j->v2;
	if ( r->p3 != NULL ) j->q.p3 = &j->v3;
	if ( len > 0 ) {
		knl_memcpy(j->data, r->buf, len);
		j->q.buf = j->data;
	}
	tk_loc_mtx(kc_jmtx, TMO_FEVR);
	kc_req = &j->q;
	tk_unl_mtx(kc_jmtx);
	tk_sig_sem(kc_go, 1);
	for ( ;; ) {
		er = tk_wai_flg(kc_dflg, 1, TWF_ORW | TWF_BITCLR, &ptn, 10000);
		tk_loc_mtx(kc_jmtx, TMO_FEVR);
		if ( j->q.done ) {
			break;			/* kc_jmtx held */
		}
		if ( er >= E_OK ) {
			/* the bit of an answer to a job given up on before: not this one's */
			tk_unl_mtx(kc_jmtx);
			continue;
		}
		if ( kc_req == &j->q ) {
			kc_req = NULL;		/* not taken: withdrawn */
			Kfree(j);
		} else {
			j->gone = TRUE;		/* taken: the engine frees it when it answers */
		}
		tk_unl_mtx(kc_jmtx);
		if ( er == E_TMOUT ) {
			/* the engine stopped in the middle: it is not asked again */
			kc_up = FALSE;
			kc_gone = TRUE;
			DLOG(APP, (UB *)"kconv: mozc did not answer\n");
		} else {
			DLOG(APP, (UB *)"kconv: the wait for mozc cut (%d): the request given up on\n", (INT)er);
		}
		tk_unl_mtx(kc_turn);
		return er;
	}
	r->ret = j->q.ret;
	if ( r->out != NULL ) *r->out = j->out;
	if ( r->p1 != NULL ) *r->p1 = j->v1;
	if ( r->p2 != NULL ) *r->p2 = j->v2;
	if ( r->p3 != NULL ) *r->p3 = j->v3;
	if ( r->op == OP_LIST && len > 0 ) knl_memcpy(r->buf, j->data, len);
	Kfree(j);
	tk_unl_mtx(kc_jmtx);
	tk_unl_mtx(kc_turn);

	return r->ret;
}

/* ---------------------------------------------------------------- what the engine asks of the system */

LOCAL UB	*kc_heap = NULL;
LOCAL SZ	kc_heap_used = 0;

EXPORT void *tsmozc_host_sbrk( long incr )
{
	SZ	size = (SZ)KC_HEAP_MB * 1024 * 1024;
	void	*p;

	if ( kc_heap == NULL ) {
		kc_heap = (UB *)knl_vmap(size / 4096, 0);
		if ( kc_heap == NULL ) {
			DLOG(APP, (UB *)"kconv: no heap for mozc\n");
			return (void *)-1;
		}
	}
	if ( incr < 0 ? (SZ)-incr > kc_heap_used : kc_heap_used + (SZ)incr > size ) {
		DLOG(APP, (UB *)"kconv: mozc's heap is full\n");
		return (void *)-1;
	}
	p = kc_heap + kc_heap_used;
	kc_heap_used += (SZ)incr;

	return p;
}

EXPORT long long tsmozc_host_clock( int monotonic )
{
	SYSTIM	t;

	if ( monotonic ) {
		(void)tk_get_otm(&t);
	} else {
		(void)tk_get_tim(&t);
	}
	return ( ( (long long)t.hi << 32 ) | t.lo ) * 1000000LL;
}

EXPORT void tsmozc_host_sleep( long long ns )
{
	long long ms = ns / 1000000LL;

	tk_dly_tsk(( ms > 0 ) ? (TMO)ms : 1);
}

EXPORT void tsmozc_host_log( const char *s, int len )
{
	UB	line[160];
	INT	i, k = 0;

	for ( i = 0; i < len; i++ ) {
		line[k++] = (UB)s[i];
		if ( k == (INT)sizeof(line) - 1 || s[i] == '\n' ) {
			line[k] = 0;
			DLOG(APP, (UB *)"%s", line);
			k = 0;
		}
	}
	if ( k > 0 ) {
		line[k] = 0;
		DLOG(APP, (UB *)"%s", line);
	}
}

EXPORT void tsmozc_host_exit( int code )
{
	DLOG(APP, (UB *)"kconv: mozc stopped (%d)\n", code);
	kc_up = FALSE;
	kc_gone = TRUE;
	if ( kc_cur != NULL ) {
		/* the request it stopped in answered: a finished one is not touched again */
		kc_cur->ret = E_SYS;
		kc_finish(kc_cur);
	}
	tk_ext_tsk();
}

/*
 * The engine's files. The profile directory it names (/SYS/DIC/mozcprof,
 * or /SYS/WORK/mozcprof when that cannot be made) is the 学習箱, and a
 * file in it is the object the box links to that was taken in under
 * that name ("tessronos.file.name"), its bytes in record 1. A file made
 * by the engine is taken in empty by the common module; one it renames
 * is renamed as a file (xf_rename); one it removes loses its link and
 * is deleted. Nothing outside the directory is a file to the engine.
 * An open file is a key to the object and a place in its record.
 *
 * The engine writes a file through its C++ stream, a kilobyte at a
 * time: a learning file of 320KB made at the first start would be some
 * three hundred writes of the record, each a change of the volume of its
 * own that waits for the medium. What it writes one piece after another
 * is gathered here and written as one (KC_WBUF at most); the gathered
 * bytes go to the record before anything reads the file, asks its size,
 * moves it or closes it.
 */
#define KC_FD_MAX	8
#define KC_WBUF		( 256 * 1024 )

typedef struct {
	ID	key;		/* 0: free */
	D	at;
	BOOL	append;
	UB	*wbuf;		/* bytes written and not yet in the record */
	D	wat;		/* where in the record they go */
	SZ	wlen;
	BOOL	werr;		/* gathered bytes could not be written */
} KCFD;

LOCAL KCFD	kc_fd[KC_FD_MAX];

/* The gathered bytes of an open file into its record */
LOCAL ER kc_wflush( KCFD *f )
{
	SZ	asz = 0;
	ER	er;

	if ( f->wlen <= 0 ) {
		return E_OK;
	}
	er = ob_wri_rec(f->key, 1, f->wat, f->wbuf, f->wlen, &asz);
	if ( er >= E_OK && asz != f->wlen ) {
		er = E_IO;
	}
	f->wlen = 0;
	if ( er < E_OK ) {
		f->werr = TRUE;
	}
	return er;
}

/* Every open file's gathered bytes, before a file is looked up, moved or removed by name */
LOCAL void kc_wflush_all( void )
{
	INT	i;

	for ( i = 0; i < KC_FD_MAX; i++ ) {
		if ( kc_fd[i].key > 0 ) {
			(void)kc_wflush(&kc_fd[i]);
		}
	}
}

/* The name of a file in the profile directory; NULL for the directory itself or outside it */
LOCAL CONST UB *kc_file( CONST char *path, BOOL *p_dir )
{
	LOCAL CONST char *CONST names[] = { "/SYS/DIC/mozcprof", "/SYS/WORK/mozcprof" };
	UINT	i;
	INT	k;

	*p_dir = FALSE;
	for ( i = 0; i < sizeof(names) / sizeof(names[0]); i++ ) {
		for ( k = 0; names[i][k] != 0 && names[i][k] == path[k]; k++ ) {
			;
		}
		if ( names[i][k] != 0 ) {
			continue;
		}
		if ( path[k] == 0 || ( path[k] == '/' && path[k + 1] == 0 ) ) {
			*p_dir = TRUE;
			return NULL;
		}
		return ( path[k] == '/' ) ? (CONST UB *)path + k + 1 : NULL;
	}
	return NULL;
}

/*
 * The box mozc's profile (what it learns, its user dictionary file) is
 * kept in: decided here alone. It is the 学習箱 in the own object in
 * USERS of the person the engine learns for (kc_lwho), found the first
 * time the engine asks and kept: what the engine holds learnt is written
 * to the box it was read from. kc_learn_follow lets it go, and takes the
 * person now at the machine, each time the active session changes.
 */
LOCAL ER kc_box( TS_UUID *box )
{
	ER	er;

	if ( kc_lbox_ok ) {
		*box = kc_lbox;
		return E_OK;
	}
	if ( !kc_lwho_ok ) {
		kw_front(&kc_lwho);
		kc_lwho_ok = TRUE;
	}
	if ( kw_same(&kc_lwho, &ob_user_system) ) {
		return E_NOEXS;		/* nobody at the machine: nothing is learnt nor read (design 8.7.8) */
	}
	er = knl_usres_find(&kc_lwho, USRES_K_LEARN, OB_USR_MAKE, box);
	if ( er < E_OK ) {
		er = ob_fnd_sys(SYSROLE_LEARN, SYSDEF_LEARN_BOX, box);	/* a volume without USERS: the machine's */
	}
	if ( er >= E_OK ) {
		kc_lbox = *box;
		kc_lbox_ok = TRUE;
	}
	return er;
}

LOCAL INT kc_nothing( void *ctx, void *buf, SZ n )
{
	(void)ctx;
	(void)buf;
	(void)n;
	return 0;
}

/* A new, empty file: an object taken in into the box */
LOCAL ER kc_make( CONST TS_UUID *box, CONST UB *name, TS_UUID *p_uuid )
{
	T_XFSRC	src;

	knl_memset(&src, 0, sizeof(src));
	src.filename = name;
	src.source = "mozc";
	src.read = kc_nothing;
	return xf_import(&src, box, p_uuid);
}

/* The size of an open file's record */
LOCAL D kc_size( ID key )
{
	T_OBREC	r[4];
	INT	cnt = 0, i;

	if ( ob_lst_rec(key, r, 4, &cnt) < E_OK ) {
		return 0;
	}
	for ( i = 0; i < cnt; i++ ) {
		if ( r[i].recno == 1 ) return (D)r[i].size;
	}
	return 0;
}

LOCAL KCFD *kc_of( int fd )
{
	return ( fd >= 0 && fd < KC_FD_MAX && kc_fd[fd].key > 0 ) ? &kc_fd[fd] : NULL;
}

EXPORT int tsmozc_host_open( const char *path, int flags )
{
	CONST UB	*name;
	TS_UUID		box, u;
	BOOL		dir;
	ID		key;
	INT		i;

	name = kc_file(path, &dir);
	if ( name == NULL || kc_box(&box) < E_OK ) {
		return -1;
	}
	for ( i = 0; i < KC_FD_MAX && kc_fd[i].key > 0; i++ ) ;
	if ( i >= KC_FD_MAX ) {
		return -1;
	}
	if ( xf_find(&box, name, &u) >= E_OK ) {
		if ( ( flags & TSMOZC_O_CREATE ) && ( flags & TSMOZC_O_EXCL ) ) return -1;
	} else if ( !( flags & TSMOZC_O_CREATE ) || kc_make(&box, name, &u) < E_OK ) {
		return -1;
	}
	key = ob_opn_obj(&u, ( flags & TSMOZC_O_WRITE ) ? ( OB_OP_R | OB_OP_WRITE ) : OB_OP_R);
	if ( key <= 0 ) {
		return -1;
	}
	if ( ( flags & TSMOZC_O_TRUNC ) && ( flags & TSMOZC_O_WRITE ) ) {
		(void)ob_trn_rec(key, 1, 0);
	}
	kc_fd[i].key = key;
	kc_fd[i].at = 0;
	kc_fd[i].append = (BOOL)( ( flags & TSMOZC_O_APPEND ) != 0 );
	kc_fd[i].wlen = 0;
	kc_fd[i].werr = FALSE;
	return i;
}

EXPORT int tsmozc_host_close( int fd )
{
	KCFD	*f = kc_of(fd);
	BOOL	bad;

	if ( f == NULL ) {
		return -1;
	}
	(void)kc_wflush(f);
	bad = f->werr;
	ob_cls_obj(f->key);
	f->key = 0;
	if ( f->wbuf != NULL ) {
		Kfree(f->wbuf);
		f->wbuf = NULL;
	}
	return bad ? -1 : 0;
}

EXPORT int tsmozc_host_read( int fd, void *buf, int len )
{
	KCFD	*f = kc_of(fd);
	SZ	asz = 0;
	ER	er;

	if ( f == NULL || len < 0 ) {
		return -1;
	}
	if ( kc_wflush(f) < E_OK ) {
		return -1;
	}
	er = ob_rea_rec(f->key, 1, f->at, buf, (SZ)len, &asz);
	if ( er < E_OK ) {
		return ( f->at >= kc_size(f->key) ) ? 0 : -1;	/* read past the end */
	}
	f->at += asz;
	return (int)asz;
}

EXPORT int tsmozc_host_write( int fd, const void *buf, int len )
{
	KCFD	*f = kc_of(fd);
	SZ	asz = 0;

	if ( f == NULL || len < 0 ) {
		return -1;
	}
	if ( f->append ) {
		if ( kc_wflush(f) < E_OK ) {
			return -1;
		}
		f->at = kc_size(f->key);
	}
	if ( f->wlen > 0 && ( f->at != f->wat + f->wlen || f->wlen + len > KC_WBUF ) ) {
		if ( kc_wflush(f) < E_OK ) {
			return -1;		/* not one after the other, or no room */
		}
	}
	if ( f->wbuf == NULL && len < KC_WBUF ) {
		f->wbuf = (UB *)Kmalloc(KC_WBUF);
	}
	if ( f->wbuf == NULL || len >= KC_WBUF ) {
		if ( ob_wri_rec(f->key, 1, f->at, buf, (SZ)len, &asz) < E_OK ) {
			return -1;
		}
		f->at += asz;
		return (int)asz;
	}
	if ( f->wlen == 0 ) {
		f->wat = f->at;
	}
	knl_memcpy(f->wbuf + f->wlen, buf, (SZ)len);
	f->wlen += len;
	f->at += len;
	return len;
}

EXPORT long long tsmozc_host_lseek( int fd, long long off, int whence )
{
	KCFD	*f = kc_of(fd);
	D	to;

	if ( f == NULL ) {
		return -1;
	}
	if ( whence == 2 && kc_wflush(f) < E_OK ) {
		return -1;
	}
	to = ( whence == 1 ) ? f->at + off : ( whence == 2 ) ? kc_size(f->key) + off : off;
	if ( to < 0 ) {
		return -1;
	}
	f->at = to;
	return (long long)to;
}

EXPORT int tsmozc_host_stat( const char *path, long long *p_size, int *p_dir,
			     long long *p_mtime )
{
	CONST UB	*name;
	TS_UUID		box, u;
	BOOL		dir;
	ID		key;

	name = kc_file(path, &dir);
	*p_size = 0;
	*p_dir = dir;
	*p_mtime = 0;
	if ( dir ) {
		return 0;
	}
	kc_wflush_all();
	if ( name == NULL || kc_box(&box) < E_OK || xf_find(&box, name, &u) < E_OK ) {
		return -1;
	}
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) {
		return -1;
	}
	*p_size = (long long)kc_size(key);
	ob_cls_obj(key);
	return 0;
}

EXPORT int tsmozc_host_fstat( int fd, long long *p_size, int *p_dir, long long *p_mtime )
{
	KCFD	*f = kc_of(fd);

	if ( f == NULL || kc_wflush(f) < E_OK ) {
		return -1;
	}
	*p_size = (long long)kc_size(f->key);
	*p_dir = 0;
	*p_mtime = 0;
	return 0;
}

EXPORT int tsmozc_host_unlink( const char *path )
{
	CONST UB	*name;
	TS_UUID		box, u;
	BOOL		dir;

	name = kc_file(path, &dir);
	kc_wflush_all();
	if ( name == NULL || kc_box(&box) < E_OK || xf_find(&box, name, &u) < E_OK ) {
		return -1;
	}
	(void)om_obj_link_del(&box, &u);
	return ( ob_del_obj(&u) >= E_OK ) ? 0 : -1;
}

EXPORT int tsmozc_host_rename( const char *from, const char *to )
{
	CONST UB	*a, *b;
	TS_UUID		box, u, was;
	BOOL		dir;

	a = kc_file(from, &dir);
	b = kc_file(to, &dir);
	kc_wflush_all();
	if ( a == NULL || b == NULL || kc_box(&box) < E_OK || xf_find(&box, a, &u) < E_OK ) {
		return -1;
	}
	if ( xf_find(&box, b, &was) >= E_OK && ts_uuid_cmp(&was, &u) != 0 ) {
		(void)om_obj_link_del(&box, &was);	/* what had the name goes */
		(void)ob_del_obj(&was);
	}
	return ( xf_rename(&u, b) >= E_OK ) ? 0 : -1;
}

EXPORT int tsmozc_host_mkdir( const char *path )
{
	BOOL	dir;

	(void)kc_file(path, &dir);
	return dir ? 0 : -1;				/* the box is always there */
}

#endif /* USE_MOZC */

/* ---------------------------------------------------------------- the calls */

/*
 * A session is either mozc's or the romaji converter's: mozc's numbers
 * are kept as they are, the others above RK_BASE.
 */
#define RK_BASE		0x10000

/* ---------------------------------------------------------------- keys */

/* keyboard usages */
#define KEY_ENTER	0x28
#define KEY_ESC		0x29
#define KEY_BS		0x2A
#define KEY_TAB		0x2B
#define KEY_SPACE	0x2C
#define KEY_EISU	0x39
#define KEY_F1		0x3A
#define KEY_F8		0x41
#define KEY_F9		0x42
#define KEY_F10		0x43
#define KEY_F11		0x44
#define KEY_HOME	0x4A
#define KEY_PGUP	0x4B
#define KEY_DEL		0x4C
#define KEY_END		0x4D
#define KEY_PGDN	0x4E
#define KEY_RIGHT	0x4F
#define KEY_LEFT	0x50
#define KEY_DOWN	0x51
#define KEY_UP		0x52
#define KEY_HENKAN	0x8A
#define KEY_MUHENKAN	0x8B
#define MOD_SHIFT	( HID_MOD_LSHIFT | HID_MOD_RSHIFT )
#define MOD_ALT		( HID_MOD_LALT | HID_MOD_RALT )

/*
 * The kana on the Japanese keyboard's keys, by usage: without shift and
 * with it. ゛ and ゜ are keys of their own; the converter puts them on
 * the kana before.
 */
typedef struct {
	UB		key;
	CONST char	*plain, *shift;
} KCKANA;

LOCAL CONST KCKANA kc_kana_keys[] = {
	{ 0x1E, "ぬ", "ぬ" }, { 0x1F, "ふ", "ふ" }, { 0x20, "あ", "ぁ" },
	{ 0x21, "う", "ぅ" }, { 0x22, "え", "ぇ" }, { 0x23, "お", "ぉ" },
	{ 0x24, "や", "ゃ" }, { 0x25, "ゆ", "ゅ" }, { 0x26, "よ", "ょ" },
	{ 0x27, "わ", "を" }, { 0x2D, "ほ", "ほ" }, { 0x2E, "へ", "へ" },
	{ 0x89, "ー", "ー" },
	{ 0x14, "た", "た" }, { 0x1A, "て", "て" }, { 0x08, "い", "ぃ" },
	{ 0x15, "す", "す" }, { 0x17, "か", "か" }, { 0x1C, "ん", "ん" },
	{ 0x18, "な", "な" }, { 0x0C, "に", "に" }, { 0x12, "ら", "ら" },
	{ 0x13, "せ", "せ" }, { 0x2F, "゛", "゛" }, { 0x30, "゜", "「" },
	{ 0x04, "ち", "ち" }, { 0x16, "と", "と" }, { 0x07, "し", "し" },
	{ 0x09, "は", "は" }, { 0x0A, "き", "き" }, { 0x0B, "く", "く" },
	{ 0x0D, "ま", "ま" }, { 0x0E, "の", "の" }, { 0x0F, "り", "り" },
	{ 0x33, "れ", "れ" }, { 0x34, "け", "け" }, { 0x31, "む", "」" },
	{ 0x32, "む", "」" },
	{ 0x1D, "つ", "っ" }, { 0x1B, "さ", "さ" }, { 0x06, "そ", "そ" },
	{ 0x19, "ひ", "ひ" }, { 0x05, "こ", "こ" }, { 0x11, "み", "み" },
	{ 0x10, "も", "も" }, { 0x36, "ね", "、" }, { 0x37, "る", "。" },
	{ 0x38, "め", "・" }, { 0x87, "ろ", "ろ" },
};

/* The kana a key types, UTF-8, with Shift or without; NULL for a key with none */
EXPORT CONST char *kc_kana_label( UINT key, BOOL shift )
{
	UINT	i;

	for ( i = 0; i < sizeof(kc_kana_keys) / sizeof(kc_kana_keys[0]); i++ ) {
		if ( kc_kana_keys[i].key == key ) {
			return (CONST char *)( shift ? kc_kana_keys[i].shift : kc_kana_keys[i].plain );
		}
	}
	return NULL;
}

/* A kana as its TRON code (JIS X 0208), from its UTF-8; 0 for one with none */
LOCAL UINT kana_code( CONST UB *s )
{
	LOCAL CONST UH	sign[][2] = {
		{ 0x30FC, 0x213C },	/* ー */
		{ 0x309B, 0x212B },	/* ゛ */
		{ 0x309C, 0x212C },	/* ゜ */
		{ 0x300C, 0x2156 },	/* 「 */
		{ 0x300D, 0x2157 },	/* 」 */
		{ 0x3001, 0x2122 },	/* 、 */
		{ 0x3002, 0x2123 },	/* 。 */
		{ 0x30FB, 0x2126 },	/* ・ */
		{ 0xFF0C, 0x2124 },	/* ， */
		{ 0xFF0E, 0x2125 },	/* ． */
		{ 0x30F4, 0x2574 },	/* ヴ */
		{ 0x30F5, 0x2575 },	/* ヵ */
		{ 0x30F6, 0x2576 },	/* ヶ */
	};
	UINT	i, u;

	if ( s == NULL || ( s[0] & 0xF0 ) != 0xE0 ) {
		return 0;
	}
	u = ( (UINT)( s[0] & 0x0F ) << 12 ) | ( (UINT)( s[1] & 0x3F ) << 6 ) | ( s[2] & 0x3F );
	if ( u >= 0x3041 && u <= 0x3093 ) {
		return 0x2421 + ( u - 0x3041 );
	}
	for ( i = 0; i < sizeof(sign) / sizeof(sign[0]); i++ ) {
		if ( sign[i][0] == u ) {
			return sign[i][1];
		}
	}
	return 0;
}

/*
 * A kana key's character as its TRON code, in the kana layout chosen
 * (キー配列), or the key's own (KM_MOD_LAYOUT, a screen keyboard's): JIS
 * かな by Shift, or a thumb-shift layout by the thumbs held
 * (ts/keymap.h); 0 for a key with none
 */
EXPORT UINT kc_kana_key_m( UINT key, UINT mods )
{
	if ( km_kana_of(mods) != KM_KANA_JIS ) {
		return kana_code((CONST UB *)km_kana_text(key, mods));
	}
	return kc_kana_key(key, (BOOL)( ( mods & MOD_SHIFT ) != 0 ));
}

/* A kana key's character as its TRON code (JIS X 0208), or 0 */
EXPORT UINT kc_kana_key( UINT key, BOOL shift )
{
	LOCAL CONST UH	sign[][2] = {
		{ 0x30FC, 0x213C },	/* ー */
		{ 0x309B, 0x212B },	/* ゛ */
		{ 0x309C, 0x212C },	/* ゜ */
		{ 0x300C, 0x2156 },	/* 「 */
		{ 0x300D, 0x2157 },	/* 」 */
		{ 0x3001, 0x2122 },	/* 、 */
		{ 0x3002, 0x2123 },	/* 。 */
		{ 0x30FB, 0x2126 },	/* ・ */
	};
	CONST UB	*s = NULL;
	UINT		i, u;

	for ( i = 0; i < sizeof(kc_kana_keys) / sizeof(kc_kana_keys[0]); i++ ) {
		if ( kc_kana_keys[i].key == key ) {
			s = (CONST UB *)( shift ? kc_kana_keys[i].shift
						: kc_kana_keys[i].plain );
			break;
		}
	}
	if ( s == NULL || ( s[0] & 0xF0 ) != 0xE0 ) {
		return 0;
	}
	u = ( (UINT)( s[0] & 0x0F ) << 12 ) | ( (UINT)( s[1] & 0x3F ) << 6 ) | ( s[2] & 0x3F );
	if ( u >= 0x3041 && u <= 0x3093 ) {
		return 0x2421 + ( u - 0x3041 );
	}
	for ( i = 0; i < sizeof(sign) / sizeof(sign[0]); i++ ) {
		if ( sign[i][0] == u ) {
			return sign[i][1];
		}
	}
	return 0;
}

/* The BTRON key a key is in 日本語 (TSMOZC_K_*), or 0 for a letter's key */
EXPORT UINT kc_code_key( UINT key, UINT mods )
{
	BOOL	shift = (BOOL)( ( mods & MOD_SHIFT ) != 0 );
	BOOL	alt = (BOOL)( ( mods & MOD_ALT ) != 0 );

	switch ( key ) {
	case KEY_SPACE:
		if ( alt ) {
			return shift ? TSMOZC_K_KATA : TSMOZC_K_HIRA;
		}
		return TSMOZC_K_SPACE;
	case KEY_TAB:		return alt ? TSMOZC_K_SPACE : TSMOZC_K_TAB;
	case KEY_HENKAN:	return shift ? TSMOZC_K_RCNV : TSMOZC_K_CNV;
	case KEY_MUHENKAN:	return shift ? TSMOZC_K_KATA : TSMOZC_K_HIRA;
	case KEY_ENTER:		return shift ? TSMOZC_K_CR : TSMOZC_K_NL;
	case KEY_BS:		return TSMOZC_K_BS;
	case KEY_DEL:		return TSMOZC_K_DEL;
	case KEY_ESC:
	case KEY_F9:		return TSMOZC_K_CAN;
	case KEY_F10:		return TSMOZC_K_IEND;
	case KEY_F11:		return TSMOZC_K_ASSIST;
	case KEY_EISU:		return alt ? TSMOZC_K_ASSIST : 0;
	case KEY_UP:		return alt ? TSMOZC_K_SC_U : TSMOZC_K_UP;
	case KEY_DOWN:		return alt ? TSMOZC_K_SC_D : TSMOZC_K_DOWN;
	case KEY_RIGHT:		return alt ? TSMOZC_K_SC_R : TSMOZC_K_RIGHT;
	case KEY_LEFT:		return alt ? TSMOZC_K_SC_L : TSMOZC_K_LEFT;
	case KEY_PGUP:		return TSMOZC_K_PG_U;
	case KEY_PGDN:		return TSMOZC_K_PG_D;
	case KEY_HOME:		return TSMOZC_K_HOME;
	case KEY_END:		return TSMOZC_K_END;
	default:
		break;
	}
	if ( key >= KEY_F1 && key <= KEY_F8 ) {
		return TSMOZC_K_PF1 + ( key - KEY_F1 );
	}
	return 0;
}

/* ---------------------------------------------------------------- the user dictionary watched */

EXPORT ER kc_words_reload( void )
{
	kw_load();
#if USE_MOZC
	if ( kc_up ) {
		KCREQ	r;
		UB	*w;
		INT	n = 0;
		ER	er;

		w = kw_engine(&n);
		if ( w == NULL ) {
			return E_NOMEM;
		}
		knl_memset(&r, 0, sizeof(r));
		r.op = OP_WORDS;
		r.buf = w;
		r.size = n;
		er = kc_call(&r);
		Kfree(w);
		if ( er < E_OK ) {
			DLOG(APP, (UB *)"kconv: mozc did not take the user dictionary (%d)\n", (INT)er);
			return er;
		}
	}
#endif
	return E_OK;
}

EXPORT ER kc_config_reload( void )
{
#if USE_MOZC
	KCREQ	r;
	UB	*c;
	INT	n = 0;
	ER	er;

	if ( !kc_up ) {
		return E_NOSPT;
	}
	c = kw_conf_read(&n);
	knl_memset(&r, 0, sizeof(r));
	r.op = OP_CONFIG;
	r.buf = ( c != NULL ) ? c : (UB *)"";
	r.size = n;
	er = kc_call(&r);
	if ( c != NULL ) Kfree(c);
	DLOG(APP, (UB *)"kconv: settings read (%d bytes, %d)\n", n, (INT)er);
	return er;
#else
	return E_NOSPT;
#endif
}

/*
 * Someone else at the machine: what the engine learnt written to the
 * 学習箱 of the one before, and the engine's files looked for in the new
 * one's from now on. The engine reads them again when it is next given
 * the words (kc_words_reload, tsmozc_words), which follows this.
 */
LOCAL ER kc_learn_follow( void )
{
#if USE_MOZC
	KCREQ	r;

	if ( !kc_up ) {
		kc_lwho_follow();
		return E_OK;
	}
	knl_memset(&r, 0, sizeof(r));
	r.op = OP_FOLLOW;
	return kc_call(&r);
#else
	return E_OK;
#endif
}

/*
 * What the engine holds written to the box of the person it now learns
 * for, at once: the learning files it kept open while it was told to
 * follow (OP_FOLLOW) wrote what was let go to the new box as they were
 * opened again on it, and the person's own, now in memory, is to be in
 * the box again before anything else happens.
 */
LOCAL void kc_learn_flush( void )
{
#if USE_MOZC
	KCREQ	r;

	if ( !kc_up ) {
		return;
	}
	knl_memset(&r, 0, sizeof(r));
	r.op = OP_FLUSH;
	(void)kc_call(&r);
#endif
}

/*
 * What mozc learnt forgotten for user: their own 学習箱 alone, the one
 * the engine learns into while user is the person at the machine.
 * E_BUSY while it learns for another person (user's session is not the
 * active one), or for nobody.
 */
EXPORT ER kc_learn_clear( CONST TS_UUID *user )
{
#if USE_MOZC
	KCREQ	r;
	TS_UUID	who;
	ER	er;

	if ( user == NULL ) {
		return E_PAR;
	}
	if ( !kc_up ) {
		return E_NOSPT;
	}
	who = *user;
	knl_memset(&r, 0, sizeof(r));
	r.op = OP_CLEAR;
	r.buf = (UB *)&who;
	er = kc_call(&r);
	DLOG(APP, (UB *)"kconv: what mozc learnt cleared (%d)\n", (INT)er);
	return er;
#else
	(void)user;
	return E_NOSPT;
#endif
}

EXPORT INT kc_engine( void )
{
#if USE_MOZC
	if ( kc_up ) {
		return KC_ENGINE_UP;
	}
	return ( kc_task > 0 && !kc_gone ) ? KC_ENGINE_STARTING : KC_ENGINE_NONE;
#else
	return KC_ENGINE_NONE;
#endif
}

#define KW_WATCH_PRI	30		/* low: reading the words is not urgent */
#define KW_RETRY_TICKS	20		/* the dictionary looked for again every 2 s while its disk is out */

LOCAL ID	kw_watch_tsk = 0;
LOCAL BOOL	kw_hooked = FALSE;

/*
 * Another session made the active one (knl_ses_hook): its owner's words
 * are the ones looked for from now on, and the watcher woken to read
 * them, write out what the engine learnt for the one before and have it
 * read the new one's
 */
LOCAL void kw_ses( UINT ev, ID sid, ID other, CONST TS_UUID *user )
{
	(void)sid;
	(void)other;
	if ( ev != OB_SES_EV_SWITCH || user == NULL ) {
		return;
	}
	kw_front_put(user);
	if ( kw_watch_tsk > 0 ) (void)tk_wup_tsk(kw_watch_tsk);
}

/*
 * The user dictionary object watched: a write to its record 1 (単語登録
 * writing a word, or anyone) has the words read again, and one to its
 * record UD_REC_CONF (ユーザ環境設定) the settings. A write and the cut
 * after it come as two notices close together, which are one change.
 * Its disk taken out (OB_E_DETACH), the key is let go at once and the
 * object looked for again until it is back (quiet: nothing said when not).
 */
LOCAL ID kw_watch_on( ID port, BOOL quiet )
{
	TS_UUID	u;
	T_OBNTF	req;
	ID	key;

	if ( kw_person(&u) < E_OK ) {
		return 0;
	}
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_DETACH;
	key = ob_opn_obj(&u, OB_OP_ATRRD);
	if ( key <= 0 || ob_ntf_evt(key, OB_REC_ANY, &req, port) <= 0 ) {
		if ( !quiet ) DLOG(APP, (UB *)"kconv: the user dictionary cannot be watched\n");
		if ( key > 0 ) (void)ob_cls_obj(key);
		return 0;
	}
	return key;
}

LOCAL void kw_watch( INT stacd, void *exinf )
{
	TS_UUID	ch, who;
	T_OBCRE	c;
	T_OBNTM	m;
	ID	port = 0, key = 0;
	SZ	asz = 0;
	INT	lost_ticks = 0;

	(void)stacd;
	(void)exinf;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK
	  || ( port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) ) <= 0 ) {
		kw_watch_tsk = 0;
		tk_exd_tsk();
	}
	kw_front(&who);
	key = kw_watch_on(port, FALSE);
	for ( ;; ) {
		TS_UUID	now;

		kw_front(&now);
		if ( !kw_same(&who, &now) ) {
			/* someone else at the machine: their words, and theirs watched */
			who = now;
			if ( key > 0 ) (void)ob_cls_obj(key);
			key = kw_watch_on(port, FALSE);
			(void)kc_learn_follow();
			(void)kc_words_reload();
			kc_learn_flush();
			(void)kc_config_reload();
			DLOG(APP, (UB *)"kconv: the user dictionary of the person now at the machine read\n");
		}
		if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) < E_OK || asz == 0 ) {
			/*
			 * its medium gone (the system's disk taken out): watched
			 * again, and the words read, once it is back
			 */
			if ( key == 0 && ++lost_ticks >= KW_RETRY_TICKS ) {
				lost_ticks = 0;
				if ( ( key = kw_watch_on(port, TRUE) ) > 0 ) {
					(void)kc_words_reload();
					(void)kc_config_reload();
					DLOG(APP, (UB *)"kconv: the user dictionary watched again\n");
				}
			}
			(void)tk_slp_tsk(100);		/* nothing yet: woken at once by a change of the session (kw_ses) */
			continue;
		}
		if ( m.event == OB_E_DETACH ) {
			/* the disk of the dictionary went: the key let go at once, so that the volume is not held */
			if ( key > 0 ) (void)ob_cls_obj(key);
			key = 0;
			lost_ticks = 0;
			continue;
		}
		{
			/* which records the change was to: one not named (the object's) may be either */
			BOOL	words = FALSE, conf = FALSE;

			do {
				words = (BOOL)( words || m.recno == UD_REC_WORDS || m.recno < 0 );
				conf = (BOOL)( conf || m.recno == UD_REC_CONF || m.recno < 0 );
				tk_dly_tsk(50);
			} while ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) >= E_OK && asz > 0 );
			if ( words ) (void)kc_words_reload();
			if ( conf ) (void)kc_config_reload();
		}
	}
}

/* The words read, and their object watched from now on */
LOCAL void kw_start( void )
{
	T_CMTX	cs;
	T_CTSK	ct;
	ID	id;

	if ( kw_sem <= 0 ) {
		knl_memset(&cs, 0, sizeof(cs));
		cs.mtxatr = TA_INHERIT;
		id = tk_cre_mtx(&cs);
		if ( id > 0 ) kw_sem = id;
	}
	if ( !kw_hooked ) {
		/* hooked first, then the one at the machine now: no change of the session is missed between */
		kw_hooked = (BOOL)( knl_ses_hook(kw_ses) >= E_OK );
		if ( kw_hooked ) {
			CONST T_OBCRD	*c = knl_ses_crd(knl_ses_front());

			kw_lock();
			if ( !kw_who_ok ) {		/* a change told since is newer */
				kw_who = ( c != NULL ) ? c->user : ob_user_system;
				kw_who_ok = TRUE;
			}
			kw_unlock();
		}
	}
	if ( kw_text == NULL ) {
		kw_load();
	}
	if ( kw_watch_tsk > 0 ) {
		return;
	}
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)kw_watch;
	ct.itskpri = KW_WATCH_PRI;
	ct.stksz = 8 * 1024;
	id = tk_cre_tsk(&ct);
	if ( id > 0 && tk_sta_tsk(id, 0) >= E_OK ) {
		kw_watch_tsk = id;
	}
}

EXPORT ER kc_start( void )
{
#if USE_MOZC
	T_CSEM	cs;
	T_CTSK	ct;

	kw_start();
	if ( kc_task > 0 ) {
		return E_OK;
	}
	cs.exinf = NULL;
	cs.sematr = TA_TFIFO | TA_FIRST;
	cs.isemcnt = 0;
	cs.maxsem = 1;
	kc_go = tk_cre_sem(&cs);
	{
		T_CFLG	cf;

		cf.exinf = NULL;
		cf.flgatr = TA_TFIFO | TA_WSGL;
		cf.iflgptn = 0;
		kc_dflg = tk_cre_flg(&cf);
	}
	{
		T_CMTX	cm;

		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		kc_turn = tk_cre_mtx(&cm);
		cm.mtxatr = TA_INHERIT;
		kc_jmtx = tk_cre_mtx(&cm);
	}
	if ( kc_go < E_OK || kc_dflg < E_OK || kc_turn < E_OK || kc_jmtx < E_OK ) {
		return E_NOMEM;
	}
	ct.exinf = NULL;
	ct.tskatr = TA_HLNG | TA_RNG0 | TA_FPU;
	ct.task = (FP)kc_serve;
	ct.itskpri = 20;
	ct.stksz = KC_STACK;
	kc_task = tk_cre_tsk(&ct);
	if ( kc_task < E_OK ) {
		DLOG(APP, (UB *)"kconv: no task for mozc (%d)\n", (INT)kc_task);
		kc_gone = TRUE;
		return kc_task;
	}
	return tk_sta_tsk(kc_task, 0);
#else
	kw_start();
	return E_OK;
#endif
}

EXPORT BOOL kc_kanji( void )
{
#if USE_MOZC
	return kc_up;
#else
	return FALSE;
#endif
}

EXPORT INT kc_open( void )
{
#if USE_MOZC
	KCREQ	r;
	INT	w;

	/* the engine may still be starting: wait for it a while */
	for ( w = 0; w < 300 && !kc_up && !kc_gone && kc_task > 0; w++ ) {
		tk_dly_tsk(100);
	}
	if ( kc_up ) {
		knl_memset(&r, 0, sizeof(r));
		r.op = OP_OPEN;
		if ( kc_call(&r) > 0 && r.ret > 0 ) {
			return r.ret;
		}
	}
#endif
	{
		INT	k = rk_open();

		return ( k > 0 ) ? RK_BASE + k : k;
	}
}

EXPORT void kc_close( INT kid )
{
	if ( kid > RK_BASE ) {
		RKSESS	*s = rk_of(kid - RK_BASE);

		if ( s != NULL ) {
			if ( s->cand != NULL ) Kfree(s->cand);
			s->cand = NULL;
			s->candcap = 0;
			if ( s->coff != NULL ) Kfree(s->coff);
			s->coff = NULL;
			s->coffcap = 0;
			s->used = FALSE;
		}
		return;
	}
#if USE_MOZC
	{
		KCREQ	r;

		knl_memset(&r, 0, sizeof(r));
		r.op = OP_CLOSE;
		r.kid = kid;
		(void)kc_call(&r);
	}
#endif
}

EXPORT ER kc_input( INT kid, INT mode )
{
	if ( kid > RK_BASE ) {
		/* romaji and kana keys come as different codes: nothing to set */
		return ( rk_of(kid - RK_BASE) != NULL ) ? E_OK : E_ID;
	}
#if USE_MOZC
	{
		KCREQ	r;

		knl_memset(&r, 0, sizeof(r));
		r.op = OP_INPUT;
		r.kid = kid;
		r.n = mode;
		return kc_call(&r);
	}
#else
	(void)mode;
	return E_ID;
#endif
}

EXPORT INT kc_key( INT kid, UINT code, UINT stat, T_KCOUT *out )
{
	if ( kid > RK_BASE ) {
		return rk_key(kid - RK_BASE, code, stat, out);
	}
#if USE_MOZC
	{
		KCREQ	r;

		knl_memset(&r, 0, sizeof(r));
		r.op = OP_KEY;
		r.kid = kid;
		r.code = code;
		r.stat = stat;
		r.out = out;
		return kc_call(&r);
	}
#else
	return E_ID;
#endif
}

EXPORT INT kc_choose( INT kid, INT n, T_KCOUT *out )
{
	if ( kid > RK_BASE ) {
		return rk_choose(kid - RK_BASE, n, out);
	}
#if USE_MOZC
	{
		KCREQ	r;

		knl_memset(&r, 0, sizeof(r));
		r.op = OP_CHOOSE;
		r.kid = kid;
		r.n = n;
		r.out = out;
		return kc_call(&r);
	}
#else
	return E_ID;
#endif
}

EXPORT INT kc_list( INT kid, UB *buf, INT size, INT *p_count, INT *p_first,
		    INT *p_total )
{
	if ( kid > RK_BASE ) {
		return rk_list(kid - RK_BASE, buf, size, p_count, p_first, p_total);
	}
#if USE_MOZC
	{
		KCREQ	r;

		knl_memset(&r, 0, sizeof(r));
		r.op = OP_LIST;
		r.kid = kid;
		r.buf = buf;
		r.size = size;
		r.p1 = p_count;
		r.p2 = p_first;
		r.p3 = p_total;
		return kc_call(&r);
	}
#else
	return E_ID;
#endif
}
