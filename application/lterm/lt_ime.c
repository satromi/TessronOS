/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lt_ime.c
 *	かな漢字変換 for what is typed into a window of a program's own:
 *	the line of コンソール, the terminal of コード編集 (design 16.5.19)
 *
 *	The keys go to a session of the system's converter (kc_hid_key) in
 *	the input mode each key came in (T_OBNTM imode), as in the other
 *	programs that run as processes. What it commits is handed to the
 *	caller's put; what it is still working on -- the composition -- is
 *	drawn where the caller says, each clause underlined and the one
 *	being converted turned over. While candidates are chosen the system
 *	lists them under it (over it when there is no room below) in a window
 *	of its own (OB_WR_CAND); a digit, or a press on a name there, takes a
 *	candidate. In 英語 a letter goes in as it is when the mode is 半角,
 *	and in its full-width form otherwise.
 */

#include "lterm.h"
#include <ts/wm.h>
#include <ts/hid.h>

#define IME_GROUND	0x00FFFFFFU
#define IME_INK		0x00000000U
#define IME_TARGET	0x000050A0U
#define KEY_ENTER	0x28

EXPORT void lt_ime_init( LTIME *m, void (*put)( void *arg, CONST UB *s, INT n ), void *arg )
{
	memset(m, 0, sizeof(*m));
	m->kmode = WM_MODE_ROMAN;
	m->put = put;
	m->arg = arg;
}

LOCAL BOOL ready( LTIME *m )
{
	if ( m->kid <= 0 ) {
		m->kid = kc_open();
		if ( m->kid <= 0 ) m->kid = 0;
	}
	return (BOOL)( m->kid > 0 );
}

EXPORT BOOL lt_ime_busy( LTIME *m )
{
	return (BOOL)( m->kid > 0 && m->out.cl[m->out.n_cl] > m->base );
}

/* What the converter gave: the committed part handed on, the rest kept, the list fetched */
LOCAL void take( LTIME *m, INT r )
{
	m->base = 0;
	if ( m->out.n_out > 0 ) {
		INT	end = m->out.cl[m->out.n_out];

		if ( end > 0 ) m->put(m->arg, (CONST UB *)m->out.text, end);
		m->base = end;
	}
	m->list = FALSE;
	if ( ( r & TSMOZC_LIST ) != 0 && lt_ime_busy(m) ) {
		INT	sel = kc_list(m->kid, m->cand, LT_IME_LIST, &m->ncand, &m->first, &m->total);

		if ( sel > 0 && m->ncand > 0 ) {
			m->list = TRUE;
			m->chosen = sel;
		}
	}
}

/* A letter as it is (半角) or in its full-width form */
LOCAL BOOL plain( LTIME *m, UB ch, BOOL han )
{
	UB	u[4];
	UW	cp;

	if ( ch < 0x20 || ch >= 0x7F ) return FALSE;
	if ( han ) {
		m->put(m->arg, &ch, 1);
		return TRUE;
	}
	cp = ( ch == ' ' ) ? 0x3000 : 0xFF01 + ( ch - 0x21 );
	u[0] = (UB)( 0xE0 | ( cp >> 12 ) );
	u[1] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
	u[2] = (UB)( 0x80 | ( cp & 0x3F ) );
	m->put(m->arg, u, 3);
	return TRUE;
}

/*
 * A key, in the input mode it came in (T_OBNTM imode). A key in 英語
 * that comes while something is being composed -- 英数 itself, or one
 * typed after it -- commits that first, then is 英語's.
 */
EXPORT BOOL lt_ime_key( LTIME *m, UINT key, UINT mods, UINT mode )
{
	BOOL	han = (BOOL)( ( mode & WM_MODE_HAN ) != 0 );
	UB	ch = wm_key_char(key, mods);
	INT	r;

	if ( ( mode & WM_MODE_ALPH ) != 0 && lt_ime_busy(m) ) {
		lt_ime_commit(m);
	}
	if ( ( mods & ( HID_MOD_LCTRL | HID_MOD_RCTRL ) ) != 0 ) return FALSE;
	if ( ( mode & WM_MODE_ALPH ) != 0 ) {
		if ( ( mode & WM_MODE_KANA ) != 0 && ( ( ch >= 'a' && ch <= 'z' ) || ( ch >= 'A' && ch <= 'Z' ) ) ) {
			ch ^= 0x20;		/* 英語 in capitals: the shift turns it back */
		}
		return ( ch > 0x20 && ch < 0x7F ) ? plain(m, ch, han) : FALSE;
	}
	if ( !ready(m) ) return FALSE;
	if ( m->list && ch >= '1' && ch <= '9' && ch - '1' < m->ncand ) {
		r = kc_choose(m->kid, m->first + ( ch - '1' ), &m->out);
		if ( r >= 0 && r != KC_NOTMINE ) take(m, r);
		return TRUE;
	}
	m->kmode = mode;
	r = kc_hid_key(m->kid, key, mods, mode, &m->out);
	if ( r >= 0 && r != KC_NOTMINE ) {
		take(m, r);
		return TRUE;
	}
	/* nothing being composed: a space as the mode types it, the rest the caller's */
	if ( ch == ' ' && !lt_ime_busy(m) ) return plain(m, ' ', han);
	return lt_ime_busy(m);
}

EXPORT void lt_ime_commit( LTIME *m )
{
	INT	r;

	if ( !lt_ime_busy(m) ) {
		m->list = FALSE;
		return;
	}
	r = kc_hid_key(m->kid, KEY_ENTER, HID_MOD_LSHIFT, m->kmode, &m->out);
	if ( r >= 0 && r != KC_NOTMINE ) take(m, r);
	m->base = m->out.cl[m->out.n_cl];
	m->list = FALSE;
}

/*
 * A press on the system's list: a name taken, or its bar worked
 * (OB_CAND_PREV and above) and the converter's list turned that many
 * pages with the page keys
 */
EXPORT void lt_ime_pick( LTIME *m, INT row )
{
	INT	r = -1, steps;

	if ( m->list && m->kid > 0 && row >= 0 && (UINT)row >= OB_CAND_PREV ) {
		for ( steps = ob_cand_pages((UINT)row, m->first, m->total); steps != 0; steps += ( steps > 0 ) ? -1 : 1 ) {
			r = kc_hid_key(m->kid, ( steps > 0 ) ? OB_CAND_PGDN : OB_CAND_PGUP, 0, m->kmode, &m->out);
			if ( r < 0 || r == KC_NOTMINE ) break;
		}
		if ( r >= 0 && r != KC_NOTMINE ) take(m, r);
		return;
	}
	if ( m->list && m->kid > 0 && row >= 0 && row < m->ncand ) {
		r = kc_choose(m->kid, m->first + row, &m->out);
		if ( r >= 0 && r != KC_NOTMINE ) take(m, r);
	}
}

/* The system's list put away */
LOCAL void unlist( LTIME *m )
{
	if ( m->listed > 0 ) (void)ob_cand_put(m->listed, 0, 0, 0, NULL, 0, -1, 0, 0);
	m->listed = 0;
}

EXPORT void lt_ime_end( LTIME *m )
{
	unlist(m);
	if ( m->kid > 0 ) kc_close(m->kid);
	m->kid = 0;
	m->base = 0;
	m->list = FALSE;
	memset(&m->out, 0, sizeof(m->out));
}

/* Bytes a..b of the composition as a string */
LOCAL void piece( LTIME *m, INT a, INT b, UB *buf, INT size )
{
	INT	n = 0;

	for ( ; a < b && n < size - 1; a++ ) buf[n++] = (UB)m->out.text[a];
	buf[n] = 0;
}

EXPORT void lt_ime_draw( LTIME *m, LTWIN *w, INT x, INT y )
{
	static UB	s[TSMOZC_TEXT_MAX];
	T_DPRECT	r, u;
	INT		i, cx = x, end, wd, gid = w->gid;

	if ( !lt_ime_busy(m) || x < 0 || y < 0 ) {
		unlist(m);
		return;
	}
	end = m->out.cl[m->out.n_cl];
	piece(m, m->base, end, s, sizeof(s));
	r.left = x;
	r.top = y;
	r.right = x + lt_letters(-1, 0, 0, s, 0, 0) + 2;
	r.bottom = y + LT_LH;
	(void)dp_fill_rect(gid, &r, IME_GROUND);
	for ( i = m->out.n_out; i < m->out.n_cl; i++ ) {
		INT	a = m->out.cl[i], b = m->out.cl[i + 1];
		BOOL	target = (BOOL)( i == m->out.clause && !m->out.yomi );

		if ( b <= m->base ) continue;
		if ( a < m->base ) a = m->base;
		piece(m, a, b, s, sizeof(s));
		wd = lt_letters(-1, 0, 0, s, 0, 0);
		if ( target ) {
			u.left = cx;
			u.top = y;
			u.right = cx + wd;
			u.bottom = y + LT_LH;
			(void)dp_fill_rect(gid, &u, IME_TARGET);
		}
		(void)lt_letters(gid, cx, y + LT_PX, s, target ? IME_GROUND : IME_INK, 0);
		u.left = cx + 1;
		u.right = cx + wd - 1;
		u.top = y + LT_LH - 2;
		u.bottom = y + LT_LH - 1;
		(void)dp_fill_rect(gid, &u, IME_INK);
		cx += wd;
	}
	if ( m->out.caret >= m->base && m->out.caret <= end ) {
		piece(m, m->base, m->out.caret, s, sizeof(s));
		r.left = x + lt_letters(-1, 0, 0, s, 0, 0);
		r.right = r.left + 2;
		r.top = y;
		r.bottom = y + LT_LH;
		(void)dp_fill_rect(gid, &r, IME_INK);
	}
	if ( !m->list ) {
		unlist(m);
		return;
	}
	/* the candidates, listed by the system under the composition */
	if ( ob_cand_put(w->kw, x, y, y + LT_LH, m->cand, m->ncand, m->chosen - m->first, m->first, m->total) >= E_OK ) {
		m->listed = w->kw;
	}
}
