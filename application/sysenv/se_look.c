/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_look.c
 *	システム環境設定: 〈ウィンドウ〉: how the windows look, set at once and kept a moment
 *	after the last change
 */

#include "sysenv_int.h"

/* ---------------------------------------------------------------- 〈ウィンドウ〉 */

/*
 * The windows' look is entries of the look table (LK_LOOK..LK_OPA_WHOLE)
 * written with wm_set_look: the window layer takes each at once, on
 * every window with a frame. What is set is kept as the machine's
 * settings' lines that cf_look_items names (WIN_*): a second after the
 * last change rather than at every step of a volume, and when the
 * window closes.
 *
 * How far a frame is seen through is shown as a percentage, up to
 * ninety -- a frame not there at all is not a frame; the strengths and
 * the shadow's darkness as percentages of their 255.
 */
#define LK_KEEP_MS	1000		/* a second with nothing changed */
#define WASH_ON		72		/* the strength a colour comes with */
#define BAR_ON		110

LOCAL CONST UW	wash_col[3] = { 0x00202838U, 0x00303030U, 0x00F0F0F0U };	/* 青 墨 白 */
LOCAL CONST UW	bar_col[3] = { 0x00405878U, 0x00303030U, 0x00F0F0F0U };

LOCAL INT	lk_was[LK_N];		/* as the window found them, for 取り消し */
EXPORT BOOL	lk_unkept;		/* changed since last kept */
EXPORT UD	lk_at;			/* when it is kept, the last change a second before */

/* A copy's look, shown in 〈ウィンドウ〉's parts and not set (写し, cv_show): what lk_get reads while it is on */
EXPORT INT	lk_pv_val[LK_N];
EXPORT BOOL	lk_pv_on = FALSE;

EXPORT INT lk_get( UINT num )
{
	INT	i;

	for ( i = 0; lk_pv_on && i < cf_look_nitem && i < LK_N; i++ ) {
		if ( cf_look_items[i].look == num ) return lk_pv_val[i];
	}
	return (INT)wm_look(num);
}

EXPORT void lk_put( UINT num, INT v )
{
	ER	er;

	if ( lk_get(num) == v ) return;
	er = wm_set_look(num, (UW)v);
	if ( er < E_OK ) {
		char	s[80];

		snprintf(s, sizeof(s), "sysenv: look %d = %d refused (%d)\n", (INT)num, v, (INT)er);
		DLOG(APP, (CONST UB *)s);
		return;
	}
	lk_unkept = TRUE;
	lk_at = ui_now() + LK_KEEP_MS;
}

LOCAL INT pct_of( INT v255 )
{
	return ( v255 * 100 + 127 ) / 255;
}

LOCAL INT v255_of( INT pct )
{
	return ( pct * 255 + 50 ) / 100;
}

LOCAL INT clamp( INT v, INT lo, INT hi )
{
	return ( v < lo ) ? lo : ( v > hi ) ? hi : v;
}

/* A volume's value, in the box after it */
LOCAL void lk_box( INT num, INT v, CONST char *unit )
{
	char	t[32];

	if ( num == P_LK_MOTION ) {
		snprintf(t, sizeof(t), "%d.%02d秒", v / 1000, ( v % 1000 ) / 10);
	} else {
		snprintf(t, sizeof(t), "%d%s", v, unit);
	}
	ui_set_text(&ui, num + 1, t);
}

/* A volume, its left end the least, and its value in the box after it */
LOCAL void lk_vol( INT num, INT v, INT lo, INT hi, CONST char *unit )
{
	ui_set_range(&ui, num, v, hi, lo);
	lk_box(num, v, unit);
}

/* Which of 配色 青 墨 白 a wash stands at, counted from one */
LOCAL INT colour_choice( CONST UW *col, INT c, BOOL scheme )
{
	INT	k;

	if ( scheme ) return 1;
	for ( k = 0; k < 3; k++ ) {
		if ( ( (UW)c & 0x00FFFFFFU ) == col[k] ) return k + 2;
	}
	return 2;
}

/*
 * Which parts can be worked: with the look off nothing but the switch
 * counts, and a wash left to the scheme has no strength. A part is
 * written only when that changes -- every write is a round trip to the
 * window, and a volume worked meanwhile would be written back over.
 */
LOCAL CONST INT	lk_parts[] = { P_LK_OPA, P_LK_WHOLE, P_LK_WASH, P_LK_WASH_STR, P_LK_BAR, P_LK_BAR_STR,
			       P_LK_ROUND, P_LK_SHD_DARK, P_LK_SHD_XY, P_LK_SHD_SIZE, P_LK_BLUR,
			       P_LK_MOTION, P_LK_LIVE };
#define LK_NPART	( (INT)( sizeof(lk_parts) / sizeof(lk_parts[0]) ) )
LOCAL INT	lk_off[LK_NPART];	/* 1 off, 0 on, -1 not yet written */

LOCAL void look_offs( void )
{
	INT	on = ( lk_get(LK_LOOK) != 0 ), from = lk_get(LK_FROM), k, off;

	for ( k = 0; k < LK_NPART; k++ ) {
		off = !on;
		if ( on && lk_parts[k] == P_LK_WASH_STR ) off = ( ( from & 1 ) != 0 );
		if ( on && lk_parts[k] == P_LK_BAR_STR ) off = ( ( from & 2 ) != 0 );
		if ( lk_off[k] != off ) {
			ui_off(&ui, lk_parts[k], off);
			lk_off[k] = off;
		}
	}
}

/* The parts from the look as it is */
EXPORT void look_fill( void )
{
	INT	on = ( lk_get(LK_LOOK) != 0 ), from = lk_get(LK_FROM), solid = lk_get(LK_OPACITY);
	INT	f[2];

	ui_set_value(&ui, P_LK_ON, on);
	lk_vol(P_LK_OPA, ( solid >= 255 ) ? 0 : clamp(( ( 255 - solid ) * 100 + 127 ) / 255, 0, 90), 0, 90, "％");
	ui_set_value(&ui, P_LK_WHOLE, ( lk_get(LK_OPA_WHOLE) != 0 ) ? 2 : 1);
	ui_set_value(&ui, P_LK_WASH, colour_choice(wash_col, lk_get(LK_WASH), ( from & 1 ) != 0));
	lk_vol(P_LK_WASH_STR, pct_of(lk_get(LK_WASH_STR)), 0, 100, "％");
	ui_set_value(&ui, P_LK_BAR, colour_choice(bar_col, lk_get(LK_BAR_WASH), ( from & 2 ) != 0));
	lk_vol(P_LK_BAR_STR, pct_of(lk_get(LK_BAR_STR)), 0, 100, "％");
	lk_vol(P_LK_ROUND, clamp(lk_get(LK_ROUND), 0, 16), 0, 16, "ドット");
	lk_vol(P_LK_SHD_DARK, pct_of(lk_get(LK_SHD_DARK)), 0, 100, "％");
	f[0] = clamp(lk_get(LK_SHD_DX), 0, 16);
	f[1] = clamp(lk_get(LK_SHD_DY), 0, 16);
	ui_set_fields(&ui, P_LK_SHD_XY, f, 2);
	lk_vol(P_LK_SHD_SIZE, clamp(lk_get(LK_SHD_SIZE), 0, 16), 0, 16, "ドット");
	lk_vol(P_LK_BLUR, clamp(lk_get(LK_BLUR), 0, 16), 0, 16, "ドット");
	lk_vol(P_LK_MOTION, clamp(lk_get(LK_MOTION), 0, 1000), 0, 1000, "");
	ui_set_value(&ui, P_LK_LIVE, ( lk_get(LK_LIVE) != 0 ) ? 1 : 2);
	ui_set_value(&ui, P_LK_GPU, lk_get(LK_GPU) != 0);
	look_offs();
}

/* As the window found it, kept for 取り消し */
EXPORT void look_start( void )
{
	INT	i;

	for ( i = 0; i < cf_look_nitem && i < LK_N; i++ ) lk_was[i] = lk_get(cf_look_items[i].look);
	for ( i = 0; i < LK_NPART; i++ ) lk_off[i] = -1;
	lk_unkept = FALSE;
	look_fill();
}

/* All of it at once: what nothing says (初期値), or what there was (取り消し) */
EXPORT void look_all( BOOL dflt )
{
	INT	i;

	for ( i = 0; i < cf_look_nitem && i < LK_N; i++ ) {
		lk_put(cf_look_items[i].look, dflt ? cf_look_items[i].dflt : lk_was[i]);
	}
	look_fill();
}

/* What is set, into the machine's settings: one write for all the lines */
EXPORT void look_keep( void )
{
	TS_UUID	u;
	ID	k;
	SZ	asz = 0;
	UB	*t = NULL;
	INT	len, i, cap = 0, room = 0;
	char	v[16];
	ER	er;

	if ( !lk_unkept ) return;
	lk_unkept = FALSE;
	if ( ui_uuid(SYSDEF_CONF_DEV, &u) < E_OK ) return;
	k = ui_conf_open(&u, OB_OP_R | OB_OP_WRITE);
	if ( k < E_OK ) return;
	/* the settings whole, with room for every line of the look */
	for ( i = 0; i < cf_look_nitem; i++ ) room += (INT)strlen(cf_look_items[i].key) + (INT)sizeof(v) + 2;
	len = ui_key_all(k, 1, room, &t, &cap);
	if ( len < 0 ) {
		ob_cls_obj(k);
		tell("設定した内容が保存できません。");
		return;
	}
	for ( i = 0; i < cf_look_nitem && len >= 0; i++ ) {
		CONST CF_ITEM	*it = &cf_look_items[i];
		INT		n = lk_get(it->look);

		if ( it->look == LK_WASH || it->look == LK_BAR_WASH ) {
			snprintf(v, sizeof(v), "0x%06x", (UINT)n & 0x00FFFFFFU);
		} else {
			snprintf(v, sizeof(v), "%d", n);
		}
		len = cf_put(t, len, cap, it->key, 0, v);
	}
	/* replaced in one change: a cut in the power leaves the old record or the new one */
	er = ( len < 0 ) ? E_LIMIT : ob_rpl_rec(k, 1, t, (SZ)len);
	(void)asz;
	ob_cls_obj(k);
	free(t);
	if ( er < E_OK ) tell("設定した内容が保存できません。");
}

/* A wash chosen: the scheme's colours, or one of the three with a strength that shows */
LOCAL void look_colour( BOOL bar )
{
	INT	c = ui_value(&ui, bar ? P_LK_BAR : P_LK_WASH);
	INT	bit = bar ? 2 : 1, from = lk_get(LK_FROM);
	UINT	str = bar ? LK_BAR_STR : LK_WASH_STR;

	if ( c <= 1 ) {
		lk_put(LK_FROM, from | bit);
		return;
	}
	if ( c > 4 ) c = 4;
	lk_put(bar ? LK_BAR_WASH : LK_WASH, (INT)( bar ? bar_col : wash_col )[c - 2]);
	if ( lk_get(str) <= 0 ) lk_put(str, bar ? BAR_ON : WASH_ON);
	lk_put(LK_FROM, from & ~bit);
}

/*
 * A part of 〈ウィンドウ〉 worked: TRUE when it was one. A volume being
 * dragged has only its box written, not its range, which would move the
 * knob under the hand; a choice has the parts it governs shown again.
 */
EXPORT BOOL look_changed( INT id )
{
	INT	v = ui_value(&ui, id), f[2];

	switch ( id ) {
	case P_LK_OPA:
		v = clamp(v, 0, 90);
		lk_put(LK_OPACITY, 255 - v255_of(v));
		lk_box(id, v, "％");
		return TRUE;
	case P_LK_WASH_STR:
	case P_LK_BAR_STR:
	case P_LK_SHD_DARK:
		v = clamp(v, 0, 100);
		lk_put(( id == P_LK_WASH_STR ) ? LK_WASH_STR : ( id == P_LK_BAR_STR ) ? LK_BAR_STR : LK_SHD_DARK,
		       v255_of(v));
		lk_box(id, v, "％");
		return TRUE;
	case P_LK_ROUND:
	case P_LK_SHD_SIZE:
	case P_LK_BLUR:
		v = clamp(v, 0, 16);
		lk_put(( id == P_LK_ROUND ) ? LK_ROUND : ( id == P_LK_SHD_SIZE ) ? LK_SHD_SIZE : LK_BLUR, v);
		lk_box(id, v, "ドット");
		return TRUE;
	case P_LK_MOTION:
		v = ( clamp(v, 0, 1000) + 25 ) / 50 * 50;
		lk_put(LK_MOTION, v);
		lk_box(id, v, "");
		return TRUE;
	case P_LK_SHD_XY:
		(void)ui_fields(&ui, P_LK_SHD_XY, f, 2);
		lk_put(LK_SHD_DX, clamp(f[0], 0, 16));
		lk_put(LK_SHD_DY, clamp(f[1], 0, 16));
		return TRUE;
	case P_LK_WASH:
	case P_LK_BAR:
		look_colour(id == P_LK_BAR);
		id = ( id == P_LK_BAR ) ? P_LK_BAR_STR : P_LK_WASH_STR;
		lk_vol(id, pct_of(lk_get(( id == P_LK_BAR_STR ) ? LK_BAR_STR : LK_WASH_STR)), 0, 100, "％");
		break;
	case P_LK_ON:		lk_put(LK_LOOK, v != 0);		break;
	case P_LK_WHOLE:	lk_put(LK_OPA_WHOLE, v == 2);		break;
	case P_LK_LIVE:		lk_put(LK_LIVE, v == 1);		break;
	case P_LK_GPU:		lk_put(LK_GPU, v != 0);			break;
	default:		return FALSE;
	}
	look_offs();
	return TRUE;
}
