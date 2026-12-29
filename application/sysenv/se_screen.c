/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_screen.c
 *	システム環境設定: 〈背景〉, 〈配色〉 and the page of the screen: its size, its shape,
 *	its scale and its outputs
 */

#include "sysenv_int.h"

LOCAL NAME64	*wall_name = NULL;
EXPORT TS_UUID	*wall_id = NULL;
EXPORT INT	nwall, wall_cur;
LOCAL char	scheme_name[WM_SCHEME_MAX][32];
EXPORT INT	nscheme;

EXPORT SCRMODE	*modes;
LOCAL CONST char **mode_nm;
EXPORT INT	nmode, mode_cap, mode_cur;

EXPORT void fill_walls( void )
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

EXPORT void fill_schemes( void )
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
EXPORT char	scr_fit[16];			/* 画面's FIT: "" where the screen does not choose */
LOCAL INT	scr_w, scr_h;

/*
 * The outputs, where 画面 says there is more than one (OUTPUTS, OUTi):
 * how many, the one chosen (0 the main one), and for each its name in
 * the popup, whether it is on, its side and its size
 */
EXPORT INT	scr_nout = 0, scr_out = 0;
EXPORT char	scr_out_nm[SCR_OUTS][64];
LOCAL CONST char *scr_out_names[SCR_OUTS];
LOCAL BOOL	scr_out_on[SCR_OUTS];
LOCAL INT	scr_out_side[SCR_OUTS], scr_out_w[SCR_OUTS], scr_out_h[SCR_OUTS];
LOCAL INT	scr_mir_w[SCR_OUTS], scr_mir_h[SCR_OUTS];	/* the mode it would mirror the main screen in */
LOCAL BOOL	scr_mir_ok[SCR_OUTS];				/* and whether it can */

/* "WIDTHxHEIGHT" read; 0 for each part not there */
EXPORT void wxh( CONST char *s, INT *p_w, INT *p_h )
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
EXPORT INT outs_read( INT len )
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
EXPORT void mirror_chosen( void )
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
EXPORT void outs_shown( void )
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
EXPORT INT	scale_of[SCALE_MAX], nscale, scale_now = 100;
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

EXPORT void fill_screen( void )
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
EXPORT void screen_chosen( void )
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
 * The width and height typed (or the size chosen) and the shape set now
 * by the desktop (DT_RQ_SCREEN), which asks whether it shows right and
 * keeps it for the next start, or puts back what there was
 */
EXPORT void screen_set( void )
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

/* A picture of the wallpaper box laid now, and kept for the next start */
EXPORT void wall_set( void )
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

EXPORT void scheme_set( void )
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
