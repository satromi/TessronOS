/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sr_say.c
 *	画面読み上げ: the words said of a window and of a part. A part is
 *	said by its words, then, given the keys, its kind, then what it
 *	holds: a switch オン or オフ, a selector the name chosen, a volume its
 *	number, a box its letters. A secret box's letters are never said.
 *	Without the C library: the kernel's test links this file too.
 */

#include <tk/typedef.h>
#include <ts/part.h>
#include "sr_say.h"

LOCAL INT len_of( CONST char *s )
{
	INT	n = 0;

	while ( s != NULL && s[n] != '\0' ) n++;
	return n;
}

/* s after what out holds (*p_n bytes), cut at a character's start to fit max with its nought */
LOCAL void put( char *out, INT *p_n, INT max, CONST char *s )
{
	INT	n = *p_n, k = len_of(s);

	if ( n + k > max - 1 ) {
		k = max - 1 - n;
		while ( k > 0 && ( (UB)s[k] & 0xC0 ) == 0x80 ) k--;
	}
	while ( k-- > 0 ) out[n++] = *s++;
	out[n] = '\0';
	*p_n = n;
}

/* A part of a sentence after what is there, with 、 between */
LOCAL void clause( char *out, INT *p_n, INT max, CONST char *s )
{
	if ( s == NULL || s[0] == '\0' ) return;
	if ( *p_n > 0 ) put(out, p_n, max, "、");
	put(out, p_n, max, s);
}

LOCAL void number( char *buf, INT v )
{
	char	t[16];
	INT	k = 0, n = 0;
	UINT	u = ( v < 0 ) ? (UINT)( -v ) : (UINT)v;

	do {
		t[k++] = (char)( '0' + u % 10 );
		u /= 10;
	} while ( u > 0 && k < 15 );
	if ( v < 0 ) buf[n++] = '-';
	while ( k > 0 ) buf[n++] = t[--k];
	buf[n] = '\0';
}

EXPORT BOOL sr_kind_text( INT kind )
{
	return kind == TB_PARTS || kind == NB_PARTS || kind == SB_PARTS;
}

EXPORT BOOL sr_kind_names( INT kind )
{
	return kind == WS_PARTS || kind == SS_PARTS || kind == WM_PT_POPUP;
}

LOCAL CONST char *kind_name( INT kind )
{
	switch ( kind ) {
	case TB_PARTS:		return "テキストボックス";
	case XB_PARTS:		return "パスワード";
	case NB_PARTS:		return "数値";
	case SB_PARTS:		return "入力欄";
	case AS_PARTS:
	case PA_PARTS:		return "スイッチ";
	case MS_PARTS:
	case PM_PARTS:		return "ボタン";
	case WS_PARTS:		return "選択";
	case SS_PARTS:		return "一覧";
	case VL_PARTS:		return "スライダー";
	case TG_PARTS:		return "タブ";
	case WM_PT_POPUP:	return "ポップアップ";
	case WM_PT_SWATCH:	return "色見本";
	default:		return NULL;
	}
}

/* The value-th (1 up) of the names, each ending in a nought: NULL none */
LOCAL CONST char *name_at( CONST SR_PART *p, INT value )
{
	INT	at = 0, i;

	if ( value < 1 ) return NULL;
	for ( i = 1; i < value && at < p->nnames; i++ ) {
		while ( at < p->nnames && p->names[at] != '\0' ) at++;
		at++;
	}
	return ( at < p->nnames && p->names[at] != '\0' ) ? &p->names[at] : NULL;
}

EXPORT BOOL sr_say_part( CONST SR_PART *p, BOOL focus, BOOL released, char *out, INT max )
{
	CONST char	*kn = kind_name(p->kind);
	CONST char	*nm;
	char		num[16];
	INT		n = 0;
	BOOL		button = ( p->kind == MS_PARTS || p->kind == PM_PARTS );

	out[0] = '\0';
	if ( kn == NULL || max < 8 ) return FALSE;
	/* what changed is said as it changes: a button pushed changes too, and its letting go says nothing more */
	if ( !focus && released ) return FALSE;
	clause(out, &n, max, p->label);
	if ( focus || button ) clause(out, &n, max, kn);
	switch ( p->kind ) {
	case AS_PARTS:
	case PA_PARTS:
		clause(out, &n, max, ( p->value != 0 ) ? "オン" : "オフ");
		break;
	case WS_PARTS:
	case SS_PARTS:
	case WM_PT_POPUP:
		nm = name_at(p, p->value);
		clause(out, &n, max, ( nm != NULL ) ? nm : "選択なし");
		break;
	case VL_PARTS:
		number(num, p->value);
		clause(out, &n, max, num);
		break;
	case TG_PARTS:
		number(num, p->value);
		clause(out, &n, max, num);
		put(out, &n, max, "番目");
		break;
	case TB_PARTS:
	case NB_PARTS:
	case SB_PARTS:
		clause(out, &n, max, ( p->text[0] != '\0' ) ? p->text : "空");
		break;
	default:
		break;			/* a button, a secret box, a swatch: their kind alone */
	}
	return n > 0;
}

EXPORT void sr_say_window( CONST char *title, CONST char *shown, char *out, INT max )
{
	INT	n = 0, i, k, ls = len_of(shown);
	BOOL	inside = FALSE;

	out[0] = '\0';
	/* a title that holds the object's name says nothing more */
	for ( i = 0; ls > 0 && title != NULL && title[i] != '\0' && !inside; i++ ) {
		for ( k = 0; k < ls && title[i + k] == shown[k]; k++ ) ;
		inside = ( k == ls );
	}
	clause(out, &n, max, shown);
	if ( !inside ) clause(out, &n, max, title);
	if ( n == 0 ) put(out, &n, max, "ウインドウ");
}
