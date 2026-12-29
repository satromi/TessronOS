/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_win.c
 *	Small parts that the programs with a window of their own share
 *	(ts/tvwin.h): the window's size and 全画面表示, an object's metadata,
 *	the pages of the list of candidates, and a step over a letter
 */

#include <ts/tvwin.h>
#include <ts/ui.h>
#include <ts/obatr.h>
#include <string.h>
#include <stdlib.h>

EXPORT void tv_work_size( ID kw, INT *p_w, INT *p_h )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	if ( ob_rea_rec(kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		*p_w = wp.wright - wp.wleft;
		*p_h = wp.wbottom - wp.wtop;
	}
}

EXPORT INT tv_fullscreen( TV_ASKFN ask, ID kw, BOOL *p_full, T_OBWPOS *p_restore )
{
	T_DTREQ		rq;
	T_DTANS		an;
	T_OBWPOS	was;
	SZ		asz = 0;
	BOOL		read;
	ER		er;

	read = ( ob_rea_rec(kw, OB_WR_PLACE, 0, &was, sizeof(was), &asz) >= E_OK );
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_FULL;
	er = ask(&rq, &an, 5000);
	if ( er < E_OK ) return (INT)er;
	*p_full = (BOOL)( ( an.flags & DT_F_FULL ) != 0 && read );
	if ( *p_full ) *p_restore = was;
	return ( ( an.flags & DT_F_FULL ) != 0 ) ? 1 : 0;
}

EXPORT BOOL tv_full_shown( TV_ASKFN ask, BOOL *p_full )
{
	T_DTREQ	rq;
	T_DTANS	an;

	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_FULL;
	rq.flags = DT_F_ASK;
	if ( ask(&rq, &an, 1000) < E_OK ) return *p_full;
	if ( ( an.flags & DT_F_FULL ) == 0 ) *p_full = FALSE;
	return (BOOL)( ( an.flags & DT_F_FULL ) != 0 );
}

EXPORT INT tv_meta_read( CONST TS_UUID *u, char **p_meta, char *none )
{
	UB	*m = NULL;
	INT	n;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);

	/* the metadata whole, in memory of its own: the last one read let go */
	if ( *p_meta != none ) free(*p_meta);
	*p_meta = none;
	if ( k <= 0 ) return 0;
	n = ob_atr_read(k, 0, &m);
	ob_cls_obj(k);
	if ( n <= 0 ) {
		free(m);
		return 0;
	}
	*p_meta = (char *)m;
	return n;
}

EXPORT INT tv_cand_turn( INT kid, UINT code, INT first, INT total, UINT mode, T_KCOUT *out )
{
	INT	r = -1, steps;

	for ( steps = ob_cand_pages(code, first, total); steps != 0; steps += ( steps > 0 ) ? -1 : 1 ) {
		r = kc_hid_key(kid, ( steps > 0 ) ? OB_CAND_PGDN : OB_CAND_PGUP, 0, mode, out);
		if ( r < 0 || r == KC_NOTMINE ) break;
	}
	return r;
}

EXPORT INT tv_utf8_step( CONST UB *buf, INT len, INT at, INT d )
{
	if ( d < 0 ) {
		if ( at <= 0 ) return 0;
		do {
			at--;
		} while ( at > 0 && ( buf[at] & 0xC0 ) == 0x80 );
		return at;
	}
	if ( at >= len ) return len;
	do {
		at++;
	} while ( at < len && ( buf[at] & 0xC0 ) == 0x80 );
	return at;
}
