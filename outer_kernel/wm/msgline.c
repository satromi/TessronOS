/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	msgline.c
 *	The message line (the status bar along the foot of the screen)
 *
 *	A band as high as the system's letters and a few more, laid over
 *	the windows. From the left: a program's message; the keyboard's
 *	input mode; a rule; and the day of the week with the time. A press
 *	on the clock shows the date for three seconds instead. A note of
 *	the system's own (the volume a key set, knl_msg_note) stands in the
 *	message's place for two seconds, and the program's message comes
 *	back after it.
 *
 *	The measurements come from the letters' size h (and width w, the
 *	same): the band is h + h/32 + 3 + (h/32 + 1) high and the letters
 *	sit h/32 + 3 down. From the right, the clock takes four and a
 *	quarter letters, half a letter more before its rule; before the
 *	rule two letters show the input mode, and four letters before those
 *	are kept for the keyboard's lamps, where the message stops.
 *
 *	The band has pixels of its own, laid out like a piece of the screen
 *	(the screen's pitch, from its own corner), and an environment that
 *	draws into them with the band's corner as its origin. What is drawn
 *	there is laid onto the screen by the compositor after the windows
 *	and before the menus (knl_msg_lay).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/wm.h>
#include <ts/dp.h>
#include <ts/disp.h>
#include <ts/fn.h>
#include <ts/dt.h>
#include <ts/hid.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include "wmlayer.h"

#define ML_DATE_HOLD	3000		/* ms the date stays after a press */
#define ML_NOTE_HOLD	2000		/* ms a note stays */

LOCAL BOOL	ml_on = FALSE;
LOCAL INT	ml_gid = -1;
LOCAL UB	*ml_pixels = NULL;
LOCAL UD	ml_pages = 0;
LOCAL UINT	ml_pitch;
LOCAL INT	ml_w, ml_h, ml_top;		/* the band, on the screen */
LOCAL INT	ml_left = 0;			/* and where it starts: the main screen's left edge */
/*
 * The band's own pixels, in pixels of the screen: at a scale other than
 * 100 (T_DISPSPEC scale) the band is laid out in view pixels and its
 * pixels are the screen's, from row ml_dtop and column ml_dleft of the
 * screen, ml_dh rows. What is drawn in the band is placed from its own
 * left edge.
 */
LOCAL UINT	ml_scale = 100;
LOCAL INT	ml_dtop, ml_dh, ml_dleft = 0;
LOCAL INT	ml_fh = 16, ml_fw = 16;		/* the letters */
LOCAL INT	ml_margin;			/* the rules above the letters */
LOCAL INT	ml_x0, ml_lim;			/* where a message starts and ends */
LOCAL INT	ml_modex, ml_sepx, ml_clkx;

/*
 * The message and the note, as long as they are: each allocated, NULL
 * for none, put in place and read under ml_lock, which is held only to
 * swap a pointer or copy out of one, so that a message put by one task
 * while another draws the band is never read after it was let go.
 */
LOCAL char	*ml_text = NULL;
LOCAL char	*ml_note = NULL;
LOCAL T_SPLOCK	ml_lock;
LOCAL UD	ml_note_at = 0;			/* when the note was put, or 0: none */

/*
 * The messages of the sessions not on the screen, by the session's
 * number (design 10.4.12): what a program of a locked session puts is
 * kept here and shown when its session is the active one again, the
 * active one's message going here in its place. A table that grows as
 * the numbers do, read and written under ml_lock.
 */
LOCAL char	**ml_ses = NULL;
LOCAL INT	ml_ses_cap = 0;
LOCAL UINT	ml_mode = WM_MODE_ALPH | WM_MODE_ROMAN;
LOCAL UD	ml_date_at = 0;			/* when the date was asked for, or 0 */
LOCAL INT	ml_shown[4] = { -1, -1, -1, -1 };	/* what the clock shows */

/* ---------------------------------------------------------------- drawing */

LOCAL UD ml_now( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return ( (UD)(UW)t.hi << 32 ) | (UW)t.lo;
}

LOCAL void ml_fill( INT l, INT t, INT r, INT b, UW colour )
{
	T_DPRECT	q;

	if ( r <= l || b <= t ) {
		return;
	}
	q.left = l;  q.top = t;  q.right = r;  q.bottom = b;
	dp_fill_rect(ml_gid, &q, colour);
}

/* Only what is inside l..r is drawn until it is said again */
LOCAL void ml_clip( INT l, INT r )
{
	T_DPRECT	v;

	v.left = l;  v.top = 0;  v.right = r;  v.bottom = ml_h;
	dp_set_visible(ml_gid, &v);
}

/* The part of the band from l to r laid onto the screen again */
LOCAL void ml_show( INT l, INT r )
{
	T_DPRECT	s;

	s.left = ml_left + l;  s.top = ml_top;  s.right = ml_left + r;  s.bottom = ml_top + ml_h;
	(void)wm_composite_at(&s);
}

/*
 * Words drawn from x on the letters' line: at full size, at half width
 * (half), or smaller by a quarter (small), which is how the mark for
 * romaji is. Answers how far the pen went.
 */
LOCAL INT ml_words( INT x, CONST char *s, UW colour, BOOL half, BOOL small )
{
	ID		fid = fn_system();
	T_FNMET		met;
	INT		px = small ? 3 * ml_fh / 4 : ml_fh, off, w;

	if ( fid <= 0 ) {
		return 0;
	}
	(void)fn_set_size(fid, px);
	(void)fn_set_style(fid, 0, half ? ml_fw / 2 : 0);
	if ( fn_metrics(fid, &met) < E_OK ) {
		met.ascent = px * 7 / 8;
		met.descent = px - met.ascent;
	}
	/* in the middle of what is under the rules, the smaller ones too */
	off = ml_margin + 2 + ( ml_h - ml_margin - 2 - met.ascent - met.descent ) / 2;
	w = fn_draw(ml_gid, fid, x, off + met.ascent, (CONST UB *)s, colour);
	(void)fn_set_style(fid, 0, 0);

	return w;
}

LOCAL INT ml_width( CONST char *s )
{
	ID	fid = fn_system();

	if ( fid <= 0 ) {
		return 0;
	}
	(void)fn_set_size(fid, ml_fh);
	(void)fn_set_style(fid, 0, 0);
	return fn_width(fid, (CONST UB *)s);
}

/* The rules: black along the top, lit under it, and before the clock */
LOCAL void ml_rules( void )
{
	ml_clip(0, ml_w);
	ml_fill(0, 0, ml_w, ml_h, wm_look(LK_MSGGREY));
	ml_fill(0, 0, ml_w, 1, 0x00000000U);
	ml_fill(0, 1, ml_w, 2, wm_look(LK_LIGHT));
	ml_fill(ml_sepx, 1, ml_sepx + 1, ml_h, wm_look(LK_SHADOW));
	ml_fill(ml_sepx + 1, 1, ml_sepx + 2, ml_h, wm_look(LK_LIGHT));
}

/*
 * What is shown now -- the note while it is up, else the message --
 * copied into buf, no more than max - 1 bytes and at a letter's end:
 * the bytes it is whole
 */
LOCAL INT ml_copy( char *buf, INT max )
{
	CONST char	*s;
	INT		n = 0, whole = 0;
	UINT		imask;

	ISpinLock(&ml_lock, &imask);
	s = ( ml_note_at != 0 ) ? ml_note : ml_text;
	if ( s != NULL ) {
		while ( s[whole] != 0 ) whole++;
		n = ( whole < max - 1 ) ? whole : max - 1;
		while ( n > 0 && n < whole && ( (UB)s[n] & 0xC0 ) == 0x80 ) n--;
		if ( n > 0 ) knl_memcpy(buf, s, (SZ)n);
	}
	ISpinUnlock(&ml_lock, &imask);
	if ( max > 0 ) buf[( n > 0 ) ? n : 0] = 0;
	return whole;
}

/*
 * The message, from the left; cut with … when it does not fit. No more
 * of it is taken than the band could show at its narrowest letters (a
 * quarter of the letters' height, four bytes each).
 */
LOCAL void ml_message( void )
{
	ID		fid = fn_system();
	char		*buf;
	INT		n, room, take, whole;

	ml_clip(0, ml_lim);
	ml_fill(0, ml_margin + 2, ml_lim, ml_h, wm_look(LK_MSGGREY));
	room = ml_lim - ml_x0;
	if ( fid <= 0 || room <= 0 ) {
		return;
	}
	take = ( room / ( ( ml_fh > 4 ) ? ml_fh / 4 : 1 ) + 2 ) * 4 + 1;
	buf = (char *)Kmalloc((SZ)take + sizeof("…"));
	if ( buf == NULL ) {
		return;
	}
	whole = ml_copy(buf, take);
	if ( buf[0] == 0 ) {
		Kfree(buf);
		return;
	}
	if ( whole >= take || ml_width(buf) > room ) {
		n = fn_fit(fid, (CONST UB *)buf, room - ml_width("…"));
		if ( n < 0 ) n = 0;
		buf[n] = 0;
		knl_memcpy(buf + n, "…", sizeof("…"));
	}
	(void)ml_words(ml_x0, buf, wm_look(LK_MSGCOL), FALSE, FALSE);
	Kfree(buf);
}

/*
 * A copy of n bytes of s put in *slot under the lock, the one before let
 * go: FALSE when there was not the memory (the one before then stays)
 */
LOCAL BOOL ml_set( char **slot, CONST char *s, INT n )
{
	char	*d = NULL, *old;
	UINT	imask;

	if ( n > 0 ) {
		d = (char *)Kmalloc((SZ)n + 1);
		if ( d == NULL ) {
			return FALSE;
		}
		knl_memcpy(d, s, (SZ)n);
		d[n] = 0;
	}
	ISpinLock(&ml_lock, &imask);
	old = *slot;
	*slot = d;
	ISpinUnlock(&ml_lock, &imask);
	if ( old != NULL ) Kfree(old);
	return TRUE;
}

/*
 * The input mode, before the rule: R, smaller, when romaji is typed,
 * then the mode's letter -- あ, ア, ａ or Ａ -- or two of them at half
 * width when letters are typed half width.
 */
LOCAL void ml_input_mode( void )
{
	LOCAL CONST char	*one[4] = { "あ", "ａ", "ア", "Ａ" };
	LOCAL CONST char	*two[4] = { "あい", "ａｂ", "アイ", "ＡＢ" };
	UINT	k = 0;
	BOOL	half = (BOOL)( ( ml_mode & WM_MODE_HAN ) != 0 );

	if ( ( ml_mode & WM_MODE_ALPH ) != 0 ) k |= 1;
	if ( ( ml_mode & WM_MODE_KANA ) != 0 ) k |= 2;
	ml_clip(ml_modex, ml_sepx);
	ml_fill(ml_modex, ml_margin + 2, ml_sepx, ml_h, wm_look(LK_MSGGREY));
	if ( ( ml_mode & WM_MODE_ROMAN ) != 0 ) {
		(void)ml_words(ml_modex, "Ｒ", wm_look(LK_MSGCOL), TRUE, TRUE);
	}
	(void)ml_words(ml_modex + 3 * ml_fw / 4, half ? two[k] : one[k],
		       wm_look(LK_MSGCOL), half, FALSE);
}

/* Two figures of a number, full width, a space before one alone */
LOCAL INT ml_figures( char *out, INT v, BOOL spaced )
{
	LOCAL CONST char	*fig[10] = {
		"０", "１", "２", "３", "４", "５", "６", "７", "８", "９"
	};
	CONST char	*a = ( spaced && v < 10 ) ? "　" : fig[( v / 10 ) % 10];
	CONST char	*b = fig[v % 10];
	INT		n = 0;

	while ( *a != 0 ) out[n++] = *a++;
	while ( *b != 0 ) out[n++] = *b++;
	out[n] = 0;
	return n;
}

/*
 * The clock, at the right: the day's name -- red on a Sunday, blue on a
 * Saturday -- and the time in half-width figures; the date instead while
 * a press has asked for it. Drawn again only when what it shows changed;
 * TRUE when it was.
 */
LOCAL BOOL ml_clock( BOOL force )
{
	LOCAL CONST char	*days[7] = { "日", "月", "火", "水", "木", "金", "土" };
	TS_TIME	t;
	TS_TM	tm;
	char	buf[64];
	INT	n = 0, v[4];
	BOOL	date = (BOOL)( ml_date_at != 0 );

	if ( dt_gettime(&t) < E_OK || dt_localtime(&t, &tm) < E_OK ) {
		return FALSE;
	}
	v[0] = date ? 1 : 0;
	v[1] = date ? tm.tm_year : tm.tm_hour;
	v[2] = date ? tm.tm_mon : tm.tm_min;
	v[3] = date ? tm.tm_mday : tm.tm_wday;
	if ( !force && v[0] == ml_shown[0] && v[1] == ml_shown[1]
	  && v[2] == ml_shown[2] && v[3] == ml_shown[3] ) {
		return FALSE;
	}
	knl_memcpy(ml_shown, v, sizeof(v));

	ml_clip(ml_clkx - 2, ml_w);
	ml_fill(ml_clkx - 2, ml_margin + 2, ml_w, ml_h, wm_look(LK_MSGGREY));
	if ( date ) {
		n += ml_figures(buf + n, tm.tm_year % 100, FALSE);
		knl_memcpy(buf + n, "／", sizeof("／"));  n += sizeof("／") - 1;
		n += ml_figures(buf + n, tm.tm_mon + 1, FALSE);
		knl_memcpy(buf + n, "／", sizeof("／"));  n += sizeof("／") - 1;
		(void)ml_figures(buf + n, tm.tm_mday, FALSE);
		(void)ml_words(ml_clkx, buf, wm_look(LK_MSGCOL), TRUE, FALSE);
	} else {
		UW	col = wm_look(LK_MSGCOL);
		INT	c = 3 * ml_fw / 2, b = ( c - ml_fw ) / 2;

		if ( tm.tm_wday == 0 ) {
			col = 0x00FF4040U;
		} else if ( tm.tm_wday == 6 ) {
			col = 0x0000FFFFU;
		}
		if ( tm.tm_wday >= 0 && tm.tm_wday < 7 ) {
			(void)ml_words(ml_clkx + b - 2, days[tm.tm_wday], col,
				       FALSE, FALSE);
		}
		n += ml_figures(buf + n, tm.tm_hour, TRUE);
		knl_memcpy(buf + n, "：", sizeof("："));  n += sizeof("：") - 1;
		(void)ml_figures(buf + n, tm.tm_min, FALSE);
		(void)ml_words(ml_clkx + c, buf, wm_look(LK_MSGCOL), TRUE, FALSE);
	}
	return TRUE;
}

/* Everything in the band drawn again */
LOCAL void ml_redraw( void )
{
	ml_rules();
	ml_message();
	ml_input_mode();
	(void)ml_clock(TRUE);
}

/* ---------------------------------------------------------------- the calls */

/* The band's shape and its pixels, for a screen of the size it is */
LOCAL ER ml_make( void )
{
	T_DISPSPEC	spec;
	T_DPRECT	r;
	INT		q;

	if ( ts_disp_ref(&spec) < E_OK ) {
		return E_NOEXS;
	}
	q = ml_fh / 32;
	ml_margin = q + 1;
	ml_h = ml_fh + q + 3 + ml_margin;
	ml_scale = ( spec.scale >= 100 ) ? spec.scale : 100;
	/* on the main screen, at its bottom, wherever it is in the view */
	{
		INT	x, y, w, h;

		if ( ts_disp_screen(0, &x, &y, &w, &h) < E_OK ) {
			x = y = 0;
			w = (INT)( ( spec.view_w > 0 ) ? spec.view_w : spec.width );
			h = (INT)( ( spec.view_h > 0 ) ? spec.view_h : spec.height );
		}
		ml_left = x;
		ml_w = w;
		ml_top = y + h - ml_h;
	}
	ml_pitch = spec.pitch;
	ml_dtop = disp_dev_of(ml_top, ml_scale);
	ml_dleft = disp_dev_of(ml_left, ml_scale);
	ml_dh = disp_dev_of(ml_h, ml_scale);
	if ( (UINT)disp_dev_of(ml_w, ml_scale) * 4 > ml_pitch ) {
		ml_pitch = ( (UINT)disp_dev_of(ml_w, ml_scale) * 4 + 63 ) & ~63U;
	}
	ml_x0 = ml_fw / 4;
	ml_clkx = ml_w - ( 4 * ml_fw + ml_fw / 4 );
	ml_sepx = ml_clkx - ml_fw / 2;
	ml_modex = ml_sepx - 2 * ml_fw;
	ml_lim = ml_modex - 4 * ml_fw + 1;

	if ( ml_pixels != NULL && ml_pages < (UD)( ( (SZ)ml_pitch * ml_dh + 4095 ) / 4096 ) ) {
		knl_vunmap(ml_pixels, ml_pages);	/* a wider screen: rows longer than it has */
		ml_pixels = NULL;
	}
	if ( ml_pixels == NULL ) {
		ml_pages = (UD)( ( (SZ)ml_pitch * ml_dh + 4095 ) / 4096 );
		ml_pixels = (UB *)knl_vmap(ml_pages, 0);
		if ( ml_pixels == NULL ) {
			ml_on = FALSE;
			return E_NOMEM;
		}
	}
	if ( ml_gid < 0 ) {
		ml_gid = dp_open();
		if ( ml_gid < 0 ) {
			return E_LIMIT;
		}
	}
	dp_set_target(ml_gid, ml_pixels, ml_pitch, ml_dh, ml_left, ml_top);
	(void)dp_set_scale(ml_gid, ml_scale);
	dp_set_origin(ml_gid, ml_left, ml_top);
	r.left = ml_left;  r.top = ml_top;  r.right = ml_left + ml_w;  r.bottom = ml_top + ml_h;
	dp_set_frame(ml_gid, &r);
	ml_clip(0, ml_w);

	return E_OK;
}

EXPORT ER wm_msg_show( BOOL on )
{
	ER	er;

	if ( on && !ml_on ) {
		er = ml_make();
		if ( er < E_OK ) {
			return er;
		}
		ml_on = TRUE;
		ml_redraw();
	} else if ( !on && ml_on ) {
		ml_on = FALSE;
	} else {
		return E_OK;
	}
	(void)wm_composite_at(NULL);

	return E_OK;
}

EXPORT INT wm_msg_height( void )
{
	return ml_on ? ml_h : 0;
}

/* Room in ml_ses for session sid: FALSE for no memory */
LOCAL BOOL ml_ses_room( ID sid )
{
	char	**nt, **old;
	INT	cap, ncap, i;
	UINT	imask;

	for ( ;; ) {
		ISpinLock(&ml_lock, &imask);
		cap = ml_ses_cap;
		ISpinUnlock(&ml_lock, &imask);
		if ( sid < cap ) {
			return TRUE;
		}
		ncap = ( cap > 0 ) ? cap * 2 : 4;
		while ( ncap <= sid ) ncap *= 2;
		nt = (char **)Kmalloc(sizeof(char *) * (SZ)ncap);
		if ( nt == NULL ) {
			return FALSE;
		}
		for ( i = 0; i < ncap; i++ ) nt[i] = NULL;
		old = NULL;
		ISpinLock(&ml_lock, &imask);
		if ( ml_ses_cap == cap ) {	/* else another grew it meanwhile: looked at again */
			for ( i = 0; i < cap; i++ ) nt[i] = ml_ses[i];
			old = ml_ses;
			ml_ses = nt;
			ml_ses_cap = ncap;
			nt = NULL;
		}
		ISpinUnlock(&ml_lock, &imask);
		if ( old != NULL ) Kfree(old);
		if ( nt != NULL ) Kfree(nt);
	}
}

/* The message of session sid put in its place, the one there before given back (Kfree it) */
LOCAL char *ml_ses_swap( ID sid, char *d )
{
	char	*old = d;
	UINT	imask;

	ISpinLock(&ml_lock, &imask);
	if ( sid >= 0 && sid < ml_ses_cap ) {
		old = ml_ses[sid];
		ml_ses[sid] = d;
	}
	ISpinUnlock(&ml_lock, &imask);
	return old;
}

/*
 * The session after made the active one in the place of before: the
 * message of before kept for it, after's shown
 */
EXPORT void knl_msg_ses_switched( ID before, ID after )
{
	char	*mine, *old;
	UINT	imask;

	if ( !ml_ses_room(( before > after ) ? before : after) ) {
		return;				/* no memory: the message stays as it is */
	}
	ISpinLock(&ml_lock, &imask);
	mine = ml_text;
	ml_text = ( after >= 0 && after < ml_ses_cap ) ? ml_ses[after] : NULL;
	if ( after >= 0 && after < ml_ses_cap ) ml_ses[after] = NULL;
	old = ( before >= 0 && before < ml_ses_cap ) ? ml_ses[before] : NULL;
	if ( before >= 0 && before < ml_ses_cap ) {
		ml_ses[before] = mine;
		mine = NULL;
	}
	ISpinUnlock(&ml_lock, &imask);
	if ( old != NULL ) Kfree(old);
	if ( mine != NULL ) Kfree(mine);
	if ( ml_on && ml_note_at == 0 ) {
		ml_message();
		ml_show(0, ml_lim);
	}
}

/* Session sid gone: the message kept for it let go, so that a session given its number starts with none */
EXPORT void knl_msg_ses_gone( ID sid )
{
	char	*old = ml_ses_swap(sid, NULL);

	if ( old != NULL ) Kfree(old);
}

/*
 * The message put, as long as it is (the band shows what fits its width,
 * ending in …): E_NOMEM when there is not the memory for it, the message
 * before then left standing.
 */
EXPORT ER wm_msg_put( CONST char *utf8 )
{
	INT	n = 0;

	ID	mine = knl_ses_of(( ts_get_pid() > 0 ) ? ts_get_pid() : 0);

	while ( utf8 != NULL && utf8[n] != 0 ) {
		n++;
	}
	if ( mine > OB_SES_SYSTEM && mine != knl_ses_front() ) {
		/* a program of a session not on the screen: kept for when it is */
		char	*d = NULL, *old;

		if ( n > 0 ) {
			d = (char *)Kmalloc((SZ)n + 1);
			if ( d == NULL ) {
				return E_NOMEM;
			}
			knl_memcpy(d, utf8, (SZ)n);
			d[n] = 0;
		}
		if ( !ml_ses_room(mine) ) {
			if ( d != NULL ) Kfree(d);
			return E_NOMEM;
		}
		old = ml_ses_swap(mine, d);
		if ( old != NULL ) Kfree(old);
		return E_OK;
	}
	if ( n == 0 && ml_text == NULL ) {
		return E_OK;			/* nothing was there, nothing is */
	}
	if ( !ml_set(&ml_text, utf8, n) ) {
		return E_NOMEM;
	}
	if ( ml_on && ml_note_at == 0 ) {	/* under a note: shown when the note goes */
		ml_message();
		ml_show(0, ml_lim);
	}
	return E_OK;
}

/*
 * A note of the system's: shown in the message's place for ML_NOTE_HOLD,
 * a note after it taking its place, and then the program's message
 * again (knl_msg_tick)
 */
EXPORT void knl_msg_note( CONST char *utf8 )
{
	INT	n = 0;

	while ( utf8 != NULL && utf8[n] != 0 ) {
		n++;
	}
	if ( !ml_set(&ml_note, utf8, n) ) {
		return;				/* no memory: the note is not shown */
	}
	ml_note_at = ( n > 0 ) ? ( ml_now() | 1 ) : 0;
	if ( ml_on ) {
		ml_message();
		ml_show(0, ml_lim);
	}
}

/* The message shown, "" for none: the bytes written, whole letters; a note while it is up */
EXPORT INT wm_msg_text( char *buf, INT max )
{
	INT	n = 0;

	if ( buf == NULL || max <= 0 ) {
		return 0;
	}
	(void)ml_copy(buf, max);
	while ( buf[n] != 0 ) n++;
	return n;
}

EXPORT UINT wm_msg_get_mode( void )
{
	return ml_mode;
}

/* ---------------------------------------------------------------- the input mode */

/*
 * The keyboard's input mode is worked here, as each key comes and
 * before it is addressed (wm_read_event, knl_msg_mode_key), so that it
 * changes in its place among the keys. Every notice of a key carries
 * the mode as it stands once that key has been worked (T_OBNTM imode),
 * and a program takes what to do with a key from that: the mode now
 * may already be one set by a key pressed after it, still on its way
 * to the program. A key that sets the mode carries the mode it set, so
 * a program composing when 英数 comes commits there, before the keys
 * that follow it.
 *
 * The mode keys are the 106 keyboard's, with the 101 keyboard's
 * combinations beside them where they do not collide:
 *
 *	[ひらがなカタカナ] (左Ctrl+CapsLock)	日本語, in hiragana
 *	Shift+[ひらがなカタカナ]		日本語, in katakana
 *	Alt+[ひらがなカタカナ]			かな入力 and ローマ字入力 in turn
 *	[英数] (CapsLock)			英語
 *	Shift+[英数]				英語, in capitals
 *	[半角/全角] (101: `)			letters half width or full
 *
 * Alt+[英数] is not one: it is the converter's 補助. かな入力 or
 * ローマ字入力 is as ユーザ環境設定 last set it (LK_KANA), taken when it
 * changes; Alt with the kana key changes it for the time being between.
 */
#define ML_KEY_ZENKAKU	0x35		/* 半角/全角 (101: `~) */
#define ML_KEY_EISU	0x39		/* 英数 (101: CapsLock) */
#define ML_KEY_KANA	0x88		/* ひらがなカタカナ */
#define ML_MOD_SHIFT	( HID_MOD_LSHIFT | HID_MOD_RSHIFT )
#define ML_MOD_ALT	( HID_MOD_LALT | HID_MOD_RALT )

LOCAL BOOL	ml_roman = TRUE;	/* romaji in 日本語 (else kana keys), kept through 英語 */
LOCAL INT	ml_kana_seen = -1;	/* LK_KANA as last taken */

/* The mode from its parts */
LOCAL UINT ml_mode_of( BOOL jp, BOOL kana, BOOL han )
{
	UINT	m = han ? WM_MODE_HAN : 0;

	if ( kana ) {
		m |= WM_MODE_KANA;		/* katakana; in 英語, capitals */
	}
	if ( !jp ) {
		m |= WM_MODE_ALPH | WM_MODE_ROMAN;
	} else if ( ml_roman ) {
		m |= WM_MODE_ROMAN;
	}
	return m;
}

/* LK_KANA taken when it has changed since last looked at */
LOCAL void ml_follow( void )
{
	INT	v = wm_num(LK_KANA, 0);

	if ( v == ml_kana_seen ) {
		return;
	}
	ml_kana_seen = v;
	ml_roman = (BOOL)( v == 0 );
	if ( ( ml_mode & WM_MODE_ALPH ) == 0 ) {
		(void)wm_msg_mode(ml_mode_of(TRUE, ( ml_mode & WM_MODE_KANA ) != 0,
					     ( ml_mode & WM_MODE_HAN ) != 0));
	}
}

EXPORT BOOL wm_kbmode_key( UINT key, UINT mods )
{
	switch ( key ) {
	case ML_KEY_KANA:
	case ML_KEY_ZENKAKU:
		return TRUE;
	case ML_KEY_EISU:
		return (BOOL)( ( mods & HID_MOD_LCTRL ) != 0 || ( mods & ML_MOD_ALT ) == 0 );
	default:
		return FALSE;
	}
}

/* The mode the machine's settings say to start in (LK_KBD_MODE: 0 かな, 1 英数) */
EXPORT void wm_kbmode_start( void )
{
	ml_kana_seen = -1;
	ml_follow();
	(void)wm_msg_mode(ml_mode_of(wm_num(LK_KBD_MODE, 1) == 0, FALSE,
				     ( ml_mode & WM_MODE_HAN ) != 0));
}

/*
 * A key pressed, worked as it comes: TRUE when it set the mode. Called
 * by the reader of the input before the key goes anywhere.
 */
EXPORT BOOL knl_msg_mode_key( UINT key, UINT mods )
{
	BOOL	jp = (BOOL)( ( ml_mode & WM_MODE_ALPH ) == 0 );
	BOOL	kana = (BOOL)( ( ml_mode & WM_MODE_KANA ) != 0 );
	BOOL	han = (BOOL)( ( ml_mode & WM_MODE_HAN ) != 0 );
	BOOL	shift = (BOOL)( ( mods & ML_MOD_SHIFT ) != 0 );

	ml_follow();
	if ( !wm_kbmode_key(key, mods) ) {
		return FALSE;
	}
	switch ( key ) {
	case ML_KEY_KANA:
		if ( ( mods & ML_MOD_ALT ) != 0 ) {
			ml_roman = (BOOL)!ml_roman;	/* かな入力 and ローマ字入力 in turn */
		} else {
			jp = TRUE;
			kana = shift;
		}
		break;
	case ML_KEY_EISU:
		if ( ( mods & HID_MOD_LCTRL ) != 0 ) {
			jp = TRUE;			/* 101: 左Ctrl+CapsLock */
			kana = FALSE;
		} else {
			jp = FALSE;
			kana = shift;
		}
		break;
	default:				/* ML_KEY_ZENKAKU */
		han = (BOOL)!han;
		break;
	}
	(void)wm_msg_mode(ml_mode_of(jp, kana, han));
	return TRUE;
}

EXPORT ER wm_msg_mode( UINT mode )
{
	if ( ( mode & WM_MODE_ALPH ) == 0 ) {
		ml_roman = (BOOL)( ( mode & WM_MODE_ROMAN ) != 0 );
	}
	if ( mode == ml_mode ) {
		return E_OK;
	}
	ml_mode = mode;
	if ( ml_on ) {
		ml_input_mode();
		ml_show(ml_modex, ml_sepx);
	}
	return E_OK;
}

/* ---------------------------------------------------------------- the manager's */

/* The top of the band on the screen: below it the windows are not */
EXPORT INT knl_msg_top( void )
{
	return ml_on ? ml_top : 0x7FFFFFFF;
}

/* The band's rectangle in the view: the main screen's bottom (10.4.8); FALSE when it is not shown */
EXPORT BOOL knl_msg_band( T_DPRECT *r )
{
	if ( !ml_on ) {
		return FALSE;
	}
	r->left = ml_left;
	r->top = ml_top;
	r->right = ml_left + ml_w;
	r->bottom = ml_top + ml_h;
	return TRUE;
}

/* The band laid onto the screen being built, as far as box reaches */
EXPORT void knl_msg_lay( UB *back, UINT pitch, CONST T_DPRECT *box )
{
	INT	y, from, to, wide, left, right;

	if ( !ml_on || ml_pixels == NULL ) {
		return;
	}
	/* box is in pixels of the screen, as the band's own are */
	from = ( box->top > ml_dtop ) ? box->top : ml_dtop;
	to = ( box->bottom < ml_dtop + ml_dh ) ? box->bottom : ml_dtop + ml_dh;
	/* only as far as the band reaches: the main screen; the screens beside it keep their own ground */
	left = ( box->left > ml_dleft ) ? box->left : ml_dleft;
	right = ml_dleft + disp_dev_of(ml_w, ml_scale);
	if ( box->right < right ) {
		right = box->right;
	}
	wide = right - left;
	if ( to <= from || wide <= 0 ) {
		return;
	}
	for ( y = from; y < to; y++ ) {
		knl_memcpy(back + (SZ)y * pitch + (SZ)left * sizeof(UW),
			   ml_pixels + (SZ)( y - ml_dtop ) * ml_pitch
			   + (SZ)( left - ml_dleft ) * sizeof(UW),
			   (SZ)wide * sizeof(UW));
	}
}

/*
 * A press on the band. On the clock it shows the date, for three
 * seconds; a second press there puts the time back.
 */
EXPORT void knl_msg_press( INT x, INT y )
{
	x -= ml_left;
	if ( !ml_on || y < ml_top || y >= ml_top + ml_h || x <= ml_sepx || x >= ml_w ) {
		return;
	}
	ml_date_at = ( ml_date_at == 0 ) ? ( ml_now() | 1 ) : 0;
	(void)ml_clock(TRUE);
	ml_show(ml_sepx, ml_w);
}

/* Time going by: the clock moved on, and the date and a note put away when due */
EXPORT void knl_msg_tick( void )
{
	if ( ml_note_at != 0 && ml_now() >= ml_note_at + ML_NOTE_HOLD ) {
		ml_note_at = 0;
		if ( ml_on ) {
			ml_message();
			ml_show(0, ml_lim);
		}
	}
	if ( !ml_on ) {
		return;
	}
	if ( ml_date_at != 0 && ml_now() - ml_date_at >= ML_DATE_HOLD ) {
		ml_date_at = 0;
	}
	if ( ml_clock(FALSE) ) {
		ml_show(ml_sepx, ml_w);
	}
}

/*
 * The screen came to another size: the band laid along the new bottom,
 * as wide as the screen now is, and drawn again. Called with the window
 * manager's lock held, so nothing lays the band meanwhile.
 */
EXPORT void knl_msg_screen_changed( void )
{
	if ( ml_pixels == NULL ) {
		return;				/* not made yet: made when it is shown */
	}
	if ( ml_make() >= E_OK && ml_on ) {
		ml_redraw();
	}
}

/* The look changed: the band drawn in the new one */
EXPORT void knl_msg_restyle( void )
{
	if ( ml_on ) {
		ml_redraw();
	}
}
