/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dc_main.c
 *	基本文章編集 as a program running as a process (design 11.3)
 *
 *	The program is started on a document's object and shows it in an
 *	ordinary window, with a frame, a title, its size changed by its
 *	corner and scroll bars down the right and along the foot. The text
 *	is drawn by the same code that draws it in the desktop, linked into
 *	the program (include/ts/tvport.h), and edited by the same editor of
 *	text (application/doc/docedit.c): what the editor asks of the one
 *	showing the text is dc_host.c's. A window of the desktop's showing a
 *	document and this window lay the text on the same page: as wide as
 *	the window, or as the paper when the text does not wrap to the
 *	window or 用紙枠 is shown.
 *
 *	The record is held in the program's memory and written back to the
 *	object by 元の実身に保存 (Ctrl+S) and when the window is closed, when
 *	it has been changed. A window that could not be saved is not closed.
 *	What any editor running as a process does with its object, its
 *	window and the desktop is lib/libtv/tv_app.c's.
 *
 *	The record is kept in a content object as well, for other processes
 *	to read by its paragraphs (ts/shc.h, design 10.11.3): brought to the
 *	record once at the end of each turn of the loop that changed it, the
 *	selection or the view, and saved from (ta_save).
 *
 *	The caret of the window that has the keys is shown and hidden by
 *	turns (LK_BLINK), a turn counted from the last key or press. While
 *	nothing comes, the paragraphs laid only as a guess are laid a few at
 *	a time, as the desktop lays them while it is idle.
 *
 *	The second button opens the editor's menu (SYSDEF_MENU_DOC).
 *
 *	What it does is said on the console for the tests ("document: ...").
 */

#include "dc.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <ts/sysdef.h>
#include <ts/hid.h>
#include <ts/look.h>
#include <ts/wm.h>
#include <ts/tray.h>
#include <ts/obdrop.h>
#include <ts/tvsrc.h>
#include <ts/tadlnk.h>
#include <ts/docmenu.h>
#include <ts/shc.h>
#include <ts/tvshc.h>

/* The program object of 基本文章編集: the icon of its windows */
#define DC_PROG		"01a0d6d1-08d1-781f-8f58-35c45aeacef9"

#define WHEEL_STEP	48		/* a notch of the wheel */
#define SETTLE_MS	20		/* laying in one turn of the loop, at most */
#define SETTLE_DRAW	25		/* turns between two drawings of the scroll bar */
#define PAPER_DESK	0x00A0A0A0U	/* beside the paper */
#define PAPER_EDGE	0x00606060U

#define K_DEL		0x4C
#define M_CTRL		( HID_MOD_LCTRL | HID_MOD_RCTRL )
#define M_SHIFT		( HID_MOD_LSHIFT | HID_MOD_RSHIFT )

/* ---------------------------------------------------------------- what it holds */

T_DDED		g_de;
T_TVDOC		*g_doc;
T_TAD		*g_xrec;
INT		g_sx, g_sy;
INT		g_height;
UINT		g_kind = TV_KIND_DOC;
BOOL		g_xml_view, g_detail_view, g_sealed, g_used = TRUE, g_settling;
BOOL		g_nowrap;
BOOL		g_paper_frame;
BOOL		g_show_hidden;
BOOL		g_caret_hidden;
BOOL		g_banded;
T_DPRECT	g_band;

static UINT	g_band_asks;		/* how many times a part was asked to be drawn */
static UD	g_key_at;		/* when the key typed into the text happened, until it is shown */
static UD	g_key_in, g_key_done;	/* when it came to the program, and when the editor was done with it */
static UD	g_blink_at;		/* when the caret's turn last changed, or a key or a press showed it */
static INT	g_settle_turns, g_settle_left;

/*
 * The link under the pointer when the menu was opened, or the link picked
 * alone, for 仮身操作, 実身操作 and 実行; where it is drawn when it was under
 * the pointer
 */
static T_VOBJ	g_link;
static BOOL	g_has_link;
static T_DPRECT	g_link_box;
static BOOL	g_has_box;

/* told that the text cannot be saved and that closing again throws the changes away */
static BOOL	g_unsaved_close = FALSE;

/* ---------------------------------------------------------------- saying things */

/* A panel over the window that says what could not be done, two lines and 了解 */
void tell( CONST char *l1, CONST char *l2 )
{
	CONST char	*lines[2];

	lines[0] = l1;
	lines[1] = ( l2 != NULL ) ? l2 : " ";
	(void)ui_ask(&g_ui, PN_TELL, lines, 2);
	g_dirty = TRUE;
}

/* A number of the look: what the system says, or dflt when it says none */
INT dc_look( UINT num, INT dflt )
{
	INT	v = (INT)wm_look(num);

	return ( v > 0 || dflt <= 1 ) ? v : dflt;
}

/* ---------------------------------------------------------------- the model and the page */

/*
 * The model made again from the record, what of its layout still holds
 * taken over: what is drawn and asked about lays only what it wants and
 * what has changed. In 原稿, the record's text is what is shown.
 */
static UW	g_model_gen;		/* counted up each time g_doc is made again */

void dc_model( void )
{
	T_TVDOC	*was = g_doc;

	g_model_gen++;
	g_doc = NULL;
	if ( g_rec == NULL ) {
		if ( was != NULL ) tv_doc_free(was);
		return;
	}
	(void)tv_doc_again(( g_xml_view && g_xrec != NULL ) ? g_xrec : g_rec, was, &g_doc);
	if ( g_doc != NULL && tv_doc_cache(g_doc, was) >= E_OK ) g_settling = TRUE;
	if ( g_doc != NULL && !g_xml_view ) {
		g_doc->detail = g_detail_view;
		g_doc->show_hidden = g_show_hidden;
		g_doc->page_h = !g_paper_frame ? 0 : ( g_doc->paper_h > 0 ) ? g_doc->paper_h : DC_PAPER_H;
		if ( g_paper_frame && g_doc->vert ) {
			/* 縦書き: the pages follow one another across */
			g_doc->page_h = ( g_doc->paper_w > 0 ) ? g_doc->paper_w : DC_PAPER_W;
		}
	}
	if ( was != NULL ) tv_doc_free(was);
}

/*
 * Where the text is laid: the work area, to the frame on every side. A
 * document not wrapped to the window is wrapped to its paper: the
 * paper's whole width when the paper is shown, its margins and all, and
 * the width inside the margins when it is not. 縦書き: the paper decides
 * how tall the page is, likewise.
 */
void dc_work_rect( T_DPRECT *r )
{
	r->left = 0;
	r->top = 0;
	r->right = g_w;
	r->bottom = g_h;
	if ( g_doc != NULL && !g_xml_view && g_doc->vert && ( g_paper_frame || g_nowrap ) ) {
		INT	ph = ( g_doc->paper_h > 0 ) ? g_doc->paper_h : DC_PAPER_H;

		if ( !g_paper_frame ) ph -= g_doc->margin[1] + g_doc->margin[3];
		if ( ph < 64 ) ph = 64;
		r->bottom = r->top + ph;
	} else if ( g_doc != NULL && !g_xml_view && ( g_paper_frame || g_nowrap ) ) {
		INT	pw = ( g_doc->paper_w > 0 ) ? g_doc->paper_w : DC_PAPER_W;

		if ( !g_paper_frame ) pw -= g_doc->margin[0] + g_doc->margin[2];
		if ( pw < 64 ) pw = 64;
		r->right = r->left + pw;
	}
}

/*
 * 用紙枠: the edge of each page of the paper, and the desk beside it.
 * The pages are as the layout made them, one under another, each as
 * tall as the paper; 縦書き, side by side from the right.
 */
static void paper_frame( CONST T_DPRECT *r )
{
	T_DPRECT	pg, desk;
	INT		ph = g_doc->page_h, k, pages;

	if ( ph <= 0 ) return;
	if ( g_doc->vert ) {
		desk.left = 0;
		desk.top = r->bottom + 1;
		desk.right = g_w;
		desk.bottom = g_h;
		if ( desk.bottom > desk.top ) dp_fill_rect(g_gid, &desk, PAPER_DESK);
		pages = ( g_height + ph - 1 ) / ph;
		if ( pages < 1 ) pages = 1;
		desk.top = r->top;
		desk.bottom = r->bottom + 1;
		desk.left = 0;
		desk.right = r->right - pages * ph + g_sy;
		if ( desk.right > desk.left ) dp_fill_rect(g_gid, &desk, PAPER_DESK);
		for ( k = 0; k < pages; k++ ) {
			pg.right = r->right - k * ph + g_sy;
			pg.left = pg.right - ph - 1;
			pg.top = r->top;
			pg.bottom = r->bottom + 1;
			if ( pg.right < 0 || pg.left > r->right ) continue;
			dp_frame_rect(g_gid, &pg, PAPER_EDGE, 1);
		}
		return;
	}
	desk.left = r->right + 1;
	desk.top = 0;
	desk.right = g_w;
	desk.bottom = g_h;
	if ( desk.right > desk.left ) dp_fill_rect(g_gid, &desk, PAPER_DESK);
	pages = ( g_height + ph - 1 ) / ph;
	if ( pages < 1 ) pages = 1;
	for ( k = 0; k < pages; k++ ) {
		pg.left = r->left;
		pg.right = r->right + 1;
		pg.top = r->top + k * ph - g_sy;
		pg.bottom = pg.top + ph;
		if ( pg.bottom < 0 || pg.top > desk.bottom ) continue;
		dp_frame_rect(g_gid, &pg, PAPER_EDGE, 1);
	}
}

/*
 * The scroll bars, to say how much of the text is shown. 縦書き: the
 * text runs on to the left, so the bar across is the one that winds
 * it, its knob at the right end at the head of the text; where the knob
 * is, is kept in g_sx, so that what moves the knob moves the text.
 */
static void bars( CONST T_DPRECT *r )
{
	T_OBWBARS	b;
	SZ		asz = 0;
	INT		hi;

	memset(&b, 0, sizeof(b));
	if ( g_doc != NULL && g_doc->vert && !g_xml_view ) {
		INT	view = r->right - r->left, room;

		b.bar[OB_BAR_R].hi = ( r->bottom - r->top > 0 ) ? r->bottom - r->top : 1;
		b.bar[OB_BAR_R].chi = b.bar[OB_BAR_R].hi;
		hi = ( g_height > view ) ? g_height : view;
		if ( hi <= 0 ) hi = 1;
		room = hi - view;
		g_sx = room - g_sy;
		if ( g_sx < 0 ) g_sx = 0;
		b.bar[OB_BAR_B].hi = hi;
		b.bar[OB_BAR_B].clo = g_sx;
		b.bar[OB_BAR_B].chi = ( g_sx + view > hi ) ? hi : g_sx + view;
	} else {
		b.bar[OB_BAR_R].hi = ( g_height > 0 ) ? g_height : 1;
		b.bar[OB_BAR_R].clo = g_sy;
		b.bar[OB_BAR_R].chi = g_sy + ( r->bottom - r->top );
		if ( b.bar[OB_BAR_R].chi > b.bar[OB_BAR_R].hi ) b.bar[OB_BAR_R].chi = b.bar[OB_BAR_R].hi;
		/* across: as wide as the page, unless scrolled over */
		hi = r->right - r->left;
		if ( hi < g_sx + ( r->right - r->left ) ) hi = g_sx + ( r->right - r->left );
		if ( hi <= 0 ) hi = 1;
		b.bar[OB_BAR_B].hi = hi;
		b.bar[OB_BAR_B].clo = g_sx;
		b.bar[OB_BAR_B].chi = g_sx + ( r->right - r->left );
		if ( b.bar[OB_BAR_B].chi > hi ) b.bar[OB_BAR_B].chi = hi;
	}
	(void)ob_wri_rec(g_kw, OB_WR_BARS, 0, &b, (SZ)( sizeof(T_OBWBAR) * 2 ), &asz);
}

/*
 * The window drawn: the page in its colour to the frame, the text over
 * it, 用紙枠, and the selection and the caret. clip, when it is given,
 * is all that goes to the screen.
 */
static void paint( BOOL quiet, CONST T_DPRECT *clip )
{
	T_DPRECT	all, r;
	UD		t0 = ta_now(), f0, f1, f2, f3, f4, c0 = tv_fn_calls();
	char		s[128];

	all.left = all.top = 0;
	all.right = g_w;
	all.bottom = g_h;
	if ( clip != NULL ) (void)dp_set_visible(g_gid, clip);
	dp_fill_rect(g_gid, &all, ( g_paper == TV_PAPER_LOOK ) ? wm_look(WM_LOOK_WORK) : g_paper);
	dc_work_rect(&r);
	f0 = ta_now();
	if ( g_doc != NULL ) {
		tv_src_self(&g_obj);
		tv_src_prefetch(g_rec);
		g_height = tv_doc_draw(g_gid, g_doc, &r, g_sy, g_rec, g_paper);
		tv_src_self(NULL);
		if ( g_doc->layc != NULL ) g_settling = TRUE;	/* what was not laid at this width, laid while idle */
		if ( g_paper_frame && !g_xml_view ) paper_frame(&r);
	}
	f1 = ta_now();
	de_draw(&g_de, g_gid);
	if ( clip != NULL ) (void)dp_set_visible(g_gid, &all);
	f2 = ta_now();
	(void)wm_obj_flush(g_kw, clip);
	f3 = ta_now();
	bars(&r);
	f4 = ta_now();
	if ( clip == NULL ) g_dirty = g_banded = FALSE;
	/* the times taken before anything is said: saying it on the console is not drawing */
	if ( !quiet ) {
		snprintf(s, sizeof(s), "drew in %d us text %d us letters %d flush %d us bars %d us",
			 (INT)( ( f4 - t0 ) / 1000 ), (INT)( ( f1 - f0 ) / 1000 ), (INT)( tv_fn_calls() - c0 ),
			 (INT)( ( f3 - f2 ) / 1000 ), (INT)( ( f4 - f3 ) / 1000 ));
		note(s);
	}
	if ( g_key_at != 0 ) {
		/* from the key, as the keyboard told it, to the window shown */
		snprintf(s, sizeof(s), "key to screen %d us came %d us edited %d us drawn from %d us",
			 (INT)( ( f4 - g_key_at ) / 1000 ), (INT)( ( g_key_in - g_key_at ) / 1000 ),
			 (INT)( ( g_key_done - g_key_in ) / 1000 ), (INT)( ( t0 - g_key_at ) / 1000 ));
		note(s);
		g_key_at = 0;
	}
	g_input_at = 0;
}

/*
 * A part of the work area to be drawn again, in the work area: joined to
 * what is waiting to be, and drawn when the notices waiting have been
 * taken, unless the whole is to be by then
 */
void dc_band( CONST T_DPRECT *r )
{
	T_DPRECT	b = *r;

	g_band_asks++;
	if ( b.left < 0 ) b.left = 0;
	if ( b.top < 0 ) b.top = 0;
	if ( b.right > g_w ) b.right = g_w;
	if ( b.bottom > g_h ) b.bottom = g_h;
	if ( b.right <= b.left || b.bottom <= b.top ) return;
	if ( !g_banded ) {
		g_band = b;
		g_banded = TRUE;
		return;
	}
	if ( b.left < g_band.left ) g_band.left = b.left;
	if ( b.top < g_band.top ) g_band.top = b.top;
	if ( b.right > g_band.right ) g_band.right = b.right;
	if ( b.bottom > g_band.bottom ) g_band.bottom = b.bottom;
}

/* The caret's turn: the window drawn again inside the caret alone */
static void caret_turn( void )
{
	T_DPRECT	r;

	g_caret_hidden = (BOOL)!g_caret_hidden;
	if ( de_caret_rect(&g_de, &r) ) paint(TRUE, &r);
	else paint(TRUE, NULL);
}

/* A key or a press: the caret shown, and its turn counted from now */
static void blink_restart( void )
{
	T_DPRECT	r;

	g_blink_at = ta_now();
	if ( g_caret_hidden ) {
		/* the caret shown again: only it drawn */
		g_caret_hidden = FALSE;
		if ( de_caret_rect(&g_de, &r) ) dc_band(&r);
		else g_dirty = TRUE;
	}
}

/* ---------------------------------------------------------------- winding */

static void scroll_to( INT to )
{
	T_DPRECT	r;
	INT		room;

	dc_work_rect(&r);
	room = g_height - ( r.bottom - r.top );
	if ( g_doc != NULL && g_doc->vert && !g_xml_view ) room = g_height - ( r.right - r.left );	/* 縦書き: across */
	if ( room < 0 ) room = 0;
	if ( to < 0 ) to = 0;
	if ( to > room ) to = room;
	if ( to == g_sy ) return;
	g_sy = to;
	g_dirty = TRUE;
}

/* Across: a document is as wide as its page and does not go across */
static void scroll_x_to( INT to )
{
	T_DPRECT	r;
	INT		room;

	dc_work_rect(&r);
	if ( g_doc != NULL && g_doc->vert && !g_xml_view ) {
		/* 縦書き: the text is wound as far as the knob is from the right end */
		room = g_height - ( r.right - r.left );
		if ( room < 0 ) room = 0;
		if ( to > room ) to = room;
		if ( to < 0 ) to = 0;
		scroll_to(room - to);
		return;
	}
	to = 0;
	if ( to == g_sx ) return;
	g_sx = to;
	g_dirty = TRUE;
}

/* A notch of the wheel: up and down, or across for the wheel that goes across or with Shift */
static void wheel( CONST T_OBNTM *m )
{
	BOOL	across = (BOOL)( m->code == HID_WHEEL_H || ( m->mods & M_SHIFT ) != 0 );

	if ( m->dz == 0 || dc_look(LK_PD_WHEEL, 1) == 0 ) return;
	if ( across ) scroll_x_to(g_sx + ( m->code == HID_WHEEL_H ? m->dz : -m->dz ) * WHEEL_STEP);
	else scroll_to(g_sy - m->dz * WHEEL_STEP);
}

/* While nothing comes: a few more of the paragraphs laid, the window drawn when the text moved */
static BOOL settle_pending( void )
{
	return (BOOL)( g_settling && g_doc != NULL && g_doc->layc != NULL );
}

static void settle_step( void )
{
	INT	left, shift = 0, laid = 0, was = g_settle_left;

	left = de_settle(&g_de, SETTLE_MS, &shift, &laid);
	g_settle_left = left;
	/* the last laid, the first time round too: drawn, the bars as tall as the text */
	if ( shift != 0 || ( left == 0 && ( was > 0 || laid > 0 ) )
	  || ( left > 0 && ++g_settle_turns % SETTLE_DRAW == 0 ) ) {
		paint(TRUE, NULL);
		if ( left == 0 ) g_settling = FALSE;	/* drawn with nothing left: done */
	}
}

/* ---------------------------------------------------------------- the content object */

/*
 * The document kept in a content object (ts/shc.h, design 10.11.3) for
 * other processes to read: each child of <document> an element, a <p>
 * a paragraph (SHC_K_TEXT) and the rest settings. It is brought to the
 * record at the end of each turn of the loop, after the window has been
 * drawn (shc_flush): what the turn changed is one operation, one serial,
 * one notice, and since it is written after the screen is, a key is
 * shown no later for it.
 *
 * A paragraph's box runs from where it begins to where the next one
 * begins, across the page, in the work area's coordinates with nothing
 * scrolled (縦書き: from the right edge leftwards). Where each begins
 * is the heights the layout kept (T_TVLAYC) added up, which is how the
 * layout itself steps over the paragraphs it does not lay, so the box
 * of each costs nothing more than a sum; laying each paragraph again to
 * ask where it is (tv_doc_caret_box) would lay the whole document at
 * every key. Boxes are given only when every paragraph is laid at the
 * present width (none a guess): while the layout is still settling, or
 * in 原稿, whose lines are not the record's paragraphs, a paragraph that
 * changed has none, and when the layout is whole again every box is
 * asked again if any paragraph begins elsewhere than it did.
 *
 * The selection is the paragraphs from the caret's to the other end's,
 * the last left out when the selection ends at its head.
 */
static T_TVSHC	*g_tvshc;

/* What the content object was last brought to */
static T_TAD	*s_rec;			/* the record */
static UW	s_rser, s_rgen;		/* its tad_serial, and its <tad>'s count of changes */
static BOOL	s_xml;			/* in 原稿 */
static INT	*s_top, *s_was;		/* where each paragraph begins now, and when the boxes were given */
static INT	s_ntop, s_nwas = -1, s_cap;	/* paragraphs and one: the end */
static T_DPRECT	s_wrect;		/* the work area the boxes were given in */
static UW	*s_sel;			/* the elements selected */
static INT	s_nsel, s_selcap;
static UW	s_sfrom, s_sto;		/* the characters of them the selection holds, as written */
static UW	n_sfrom, n_sto;		/* as sel_now found them */
static T_SHCVIEW s_view;
static BOOL	s_laid;			/* s_top holds the layout now */
static UD	s_sync_ns;		/* what tv_shc_sync took the last time, said with the operation */

/* The paragraph of each <p>, looked up by its address; made again with the model */
static CONST T_TADNODE **s_hnode;
static INT	*s_hidx;
static UW	s_hmask, s_hgen;

static UW node_hash( CONST void *p )
{
	UW	v = (UW)( (UD)(uintptr_t)p >> 4 );

	return v * 2654435761U;
}

static BOOL para_map( void )
{
	INT	n = ( g_doc != NULL ) ? g_doc->npara : 0, i;
	UW	size = 16, k;

	if ( s_hnode != NULL && s_hgen == g_model_gen ) return TRUE;
	while ( size < (UW)n * 2 ) size <<= 1;
	if ( s_hnode == NULL || s_hmask + 1 < size ) {
		free(s_hnode);
		free(s_hidx);
		s_hnode = calloc(size, sizeof(*s_hnode));
		s_hidx = malloc(sizeof(INT) * size);
		if ( s_hnode == NULL || s_hidx == NULL ) {
			free(s_hnode);
			free(s_hidx);
			s_hnode = NULL;
			s_hidx = NULL;
			return FALSE;
		}
		s_hmask = size - 1;
	} else {
		memset(s_hnode, 0, sizeof(*s_hnode) * ( s_hmask + 1 ));
	}
	for ( i = 0; i < n; i++ ) {
		CONST T_TADNODE	*nd = g_doc->para[i].node;

		if ( nd == NULL ) continue;
		for ( k = node_hash(nd) & s_hmask; s_hnode[k] != NULL && s_hnode[k] != nd; k = ( k + 1 ) & s_hmask ) {
		}
		if ( s_hnode[k] == NULL ) {
			s_hnode[k] = nd;
			s_hidx[k] = i;
		}
	}
	s_hgen = g_model_gen;
	return TRUE;
}

static INT para_of( CONST T_TADNODE *nd )
{
	UW	k;
	INT	i, n = ( g_doc != NULL ) ? g_doc->npara : 0;

	/* the paragraph a key changed is the caret's, or next to it: found without the table */
	for ( i = g_de.cpara - 1; i <= g_de.cpara + 1; i++ ) {
		if ( i >= 0 && i < n && g_doc->para[i].node == nd ) return i;
	}
	if ( !para_map() ) return -1;
	for ( k = node_hash(nd) & s_hmask; s_hnode[k] != NULL; k = ( k + 1 ) & s_hmask ) {
		if ( s_hnode[k] == nd ) return s_hidx[k];
	}
	return -1;
}

/* Where each paragraph begins, from the heights the layout kept: FALSE while any is not laid */
static BOOL tops_now( void )
{
	CONST T_TVLAYC	*c;
	INT		i, n, y;

	s_laid = FALSE;
	if ( g_doc == NULL || g_xml_view || ( c = g_doc->layc ) == NULL ) return FALSE;
	n = g_doc->npara;
	if ( c->n != n || c->nnone != 0 ) return FALSE;
	for ( i = 0; i < c->nb; i++ ) {
		if ( c->bx[i] != 0 ) return FALSE;
	}
	if ( n + 1 > s_cap ) {
		INT	m = ( n + 1 ) * 2, *a = realloc(s_top, sizeof(INT) * (size_t)m), *b;

		if ( a == NULL ) return FALSE;
		s_top = a;
		b = realloc(s_was, sizeof(INT) * (size_t)m);
		if ( b == NULL ) return FALSE;
		s_was = b;
		s_cap = m;
	}
	for ( y = 0, i = 0; i < n; i++ ) {
		s_top[i] = y;
		y += c->e[i].h;
	}
	s_top[n] = y;
	s_ntop = n + 1;
	s_laid = TRUE;
	return TRUE;
}

/* A child of <document>: a paragraph, with its box when the layout is whole, or a setting */
static BOOL shc_box( void *arg, CONST T_TADNODE *nd, UINT *p_kind, T_SHCRECT *box )
{
	T_DPRECT	r;
	INT		pi, a, b;

	(void)arg;
	if ( nd->kind != TAD_ND_ELEM ) {
		*p_kind = SHC_K_OTHER;
		return FALSE;
	}
	if ( nd->name == NULL || strcmp((CONST char *)nd->name, "p") != 0 ) {
		*p_kind = SHC_K_SETTING;
		return FALSE;
	}
	*p_kind = SHC_K_TEXT;
	if ( !s_laid ) return FALSE;
	pi = para_of(nd);
	if ( pi < 0 || pi + 1 >= s_ntop ) return FALSE;
	a = s_top[pi];
	b = s_top[pi + 1];
	if ( b <= a ) return FALSE;
	dc_work_rect(&r);
	if ( g_doc->vert ) {
		box->left = r.right - b;
		box->right = r.right - a;
		box->top = r.top;
		box->bottom = r.bottom;
	} else {
		box->left = r.left;
		box->right = r.right;
		box->top = r.top + a;
		box->bottom = r.top + b;
	}
	return TRUE;
}

/*
 * Whether the box of the caret's paragraph is where the layout draws its
 * first line (on a single length, where a paragraph's first line is
 * where it begins): said on the console when it is not, for the tests
 */
static void box_check( void )
{
	T_DPRECT	r, cb;
	INT		pi = g_de.cpara, want, got;

	if ( !s_laid || g_doc->page_h > 0 || pi < 0 || pi + 1 >= s_ntop ) return;
	dc_work_rect(&r);
	if ( tv_doc_caret_box(g_doc, &r, g_sy, g_rec, pi, 0, &cb) < E_OK ) return;
	want = g_doc->vert ? r.right - s_top[pi] : r.top + s_top[pi];
	got = g_doc->vert ? cb.right - g_sy : cb.top + g_sy;
	if ( got != want ) {
		char	s[96];

		snprintf(s, sizeof(s), "content box of paragraph %d at %d, drawn at %d", pi, want, got);
		note(s);
	}
}

/*
 * Characters of an element's text (T_SHCHEAD.selfrom): the Unicode
 * characters of its text nodes in order, the newlines the record is
 * written with counted, tags nothing. A place of the editor (a
 * paragraph and the editor's count in it: bytes of a run of text, one
 * for any other run) is taken to that count and back.
 */
static UW u8_count( CONST UB *t, INT n )
{
	UW	k = 0;
	INT	i;

	for ( i = 0; i < n && t[i] != 0; i++ ) {
		if ( ( t[i] & 0xC0 ) != 0x80 ) k++;
	}
	return k;
}

/* The bytes of t (n of them) that k characters take */
static INT u8_bytes( CONST UB *t, INT n, UW k )
{
	INT	i = 0;

	while ( i < n && t[i] != 0 && k > 0 ) {
		i++;
		while ( i < n && ( t[i] & 0xC0 ) == 0x80 ) i++;
		k--;
	}
	return i;
}

/* The characters of nd before target (off bytes into it when it is text) added to *p_n; TRUE found */
static BOOL chars_to( CONST T_TADNODE *nd, CONST T_TADNODE *target, INT off, UW *p_n )
{
	CONST T_TADNODE	*c;

	if ( nd == target ) {
		if ( nd->kind == TAD_ND_TEXT && nd->text != NULL ) *p_n += u8_count(nd->text, off);
		return TRUE;
	}
	if ( nd->kind == TAD_ND_TEXT ) {
		if ( nd->text != NULL ) *p_n += u8_count(nd->text, 0x7FFFFFFF);
		return FALSE;
	}
	if ( nd->kind != TAD_ND_ELEM ) return FALSE;
	if ( nd->name != NULL && strcmp((CONST char *)nd->name, "link") == 0 ) {
		/* a link is one character whatever it holds: a selection's ends then tell whether it is in it */
		*p_n += 1;
		return FALSE;
	}
	for ( c = nd->first; c != NULL; c = c->next ) {
		if ( chars_to(c, target, off, p_n) ) return TRUE;
	}
	return FALSE;
}

/* The child of the body paragraph pi is in: its element; NULL none */
static CONST T_TADNODE *para_elem( INT pi )
{
	UW	id;

	if ( g_doc == NULL || g_tvshc == NULL || pi < 0 || pi >= g_doc->npara || g_doc->para[pi].node == NULL ) return NULL;
	id = tv_shc_id(g_tvshc, g_doc->para[pi].node);
	return ( id != 0 ) ? tv_shc_node(g_tvshc, id) : NULL;
}

/* The characters into el before node (off bytes into it); node NULL: all of el's */
static UW chars_at( CONST T_TADNODE *el, CONST T_TADNODE *node, INT off )
{
	UW	n = 0;

	(void)chars_to(el, node, off, &n);
	return n;
}

/* Place pos of paragraph pi as characters into its element */
static UW pos_chars( INT pi, INT pos )
{
	CONST T_TADNODE	*el = para_elem(pi);
	CONST T_TVPARA	*p;
	INT		i, at = 0, last;

	if ( el == NULL ) return 0;
	p = &g_doc->para[pi];
	last = p->first + p->n - 1;
	if ( last >= g_doc->nrun ) last = g_doc->nrun - 1;
	for ( i = p->first; i <= last; i++ ) {
		CONST T_TVRUN	*r = &g_doc->run[i];
		INT		len = ( r->kind == TV_RUN_TEXT ) ? r->len : 1;

		if ( r->node == NULL ) {
			at += len;
			continue;
		}
		if ( r->kind == TV_RUN_TEXT && pos <= at + len ) return chars_at(el, r->node, r->noff + ( pos - at ));
		if ( r->kind != TV_RUN_TEXT && pos == at ) return chars_at(el, r->node, 0);
		if ( i == last ) {
			/* past the last run: after what it holds */
			if ( r->kind == TV_RUN_TEXT ) return chars_at(el, r->node, r->noff + len);
			return chars_at(el, r->node, 0) + chars_at(r->node, NULL, 0);
		}
		at += len;
	}
	return chars_at(el, NULL, 0);
}

/* Characters ch into paragraph pi's element as a place of pi (its end when beyond) */
static INT chars_pos( INT pi, UW ch )
{
	CONST T_TADNODE	*el = para_elem(pi);
	CONST T_TVPARA	*p;
	INT		i, at = 0;

	if ( el == NULL ) return 0;
	p = &g_doc->para[pi];
	for ( i = p->first; i < p->first + p->n && i < g_doc->nrun; i++ ) {
		CONST T_TVRUN	*r = &g_doc->run[i];
		INT		len = ( r->kind == TV_RUN_TEXT ) ? r->len : 1;
		UW		s;

		if ( r->node != NULL ) {
			s = chars_at(el, r->node, ( r->kind == TV_RUN_TEXT ) ? r->noff : 0);
			if ( ch <= s ) return at;
			if ( r->kind == TV_RUN_TEXT && ch <= s + u8_count(r->node->text + r->noff, len) ) {
				return at + u8_bytes(r->node->text + r->noff, len, ch - s);
			}
		}
		at += len;
	}
	return at;
}

/* The elements of the paragraphs selected now, in their order; FALSE: no memory to say */
static BOOL sel_now( UW **p_ids, INT *p_n )
{
	static UW	*ids;
	static INT	cap;
	INT		lo, hi, lp, hp, n = 0, i;

	*p_ids = NULL;
	*p_n = 0;
	n_sfrom = n_sto = 0;
	if ( g_doc == NULL || g_xml_view || g_tvshc == NULL ) return TRUE;
	lo = g_de.cpara;
	lp = g_de.cpos;
	hi = g_de.apara;
	hp = g_de.apos;
	if ( lo > hi || ( lo == hi && lp > hp ) ) {
		INT	t = lo;

		lo = hi;
		hi = t;
		t = lp;
		lp = hp;
		hp = t;
	}
	if ( lo == hi && lp == hp ) return TRUE;
	if ( hi > lo && hp == 0 ) {
		hi--;
		hp = -1;			/* to the end of the one before */
	}
	if ( lo < 0 ) lo = 0;
	if ( hi >= g_doc->npara ) hi = g_doc->npara - 1;
	/* where in the first and the last element it begins and ends; the end 0 at the element's end */
	n_sfrom = pos_chars(lo, lp);
	n_sto = 0;
	if ( hp >= 0 ) {
		CONST T_TADNODE	*el = para_elem(hi);
		UW		e = pos_chars(hi, hp);

		if ( el != NULL && e < chars_at(el, NULL, 0) ) n_sto = e;
	}
	if ( hi - lo + 1 > cap ) {
		INT	m = hi - lo + 1 + 16;
		UW	*a = realloc(ids, sizeof(UW) * (size_t)m);

		if ( a == NULL ) return FALSE;
		ids = a;
		cap = m;
	}
	for ( i = lo; i <= hi; i++ ) {
		UW	id = ( g_doc->para[i].node != NULL ) ? tv_shc_id(g_tvshc, g_doc->para[i].node) : 0;

		if ( id != 0 && ( n == 0 || ids[n - 1] != id ) ) ids[n++] = id;
	}
	*p_ids = ids;
	*p_n = n;
	return TRUE;
}

static void view_now( T_SHCVIEW *v )
{
	memset(v, 0, sizeof(*v));
	v->num = v->den = 1;
	v->w = g_w;
	v->h = g_h;
	if ( g_doc != NULL && g_doc->vert && !g_xml_view ) {
		/* the text wound to the left by g_sy: a point of the window is that much to the left in the content */
		v->sx = -g_sy;
		v->flags = SHC_V_VERT;
	} else {
		v->sx = g_sx;
		v->sy = g_sy;
	}
}

static BOOL sel_differs( CONST UW *ids, INT n )
{
	return (BOOL)( n != s_nsel || ( n > 0 && memcmp(ids, s_sel, sizeof(UW) * (size_t)n) != 0 )
		       || n_sfrom != s_sfrom || n_sto != s_sto );
}

static void sel_write( CONST UW *ids, INT n, BOOL anew )
{
	INT	i;

	if ( n > s_selcap ) {
		UW	*a = realloc(s_sel, sizeof(UW) * (size_t)n);

		if ( a == NULL ) return;
		s_sel = a;
		s_selcap = n;
	}
	if ( s_nsel > 0 || anew ) shc_sel_none(g_shc);
	for ( i = 0; i < n; i++ ) (void)shc_sel(g_shc, ids[i], TRUE);
	if ( n > 0 ) memcpy(s_sel, ids, sizeof(UW) * (size_t)n);
	s_nsel = n;
	s_sfrom = ( n > 0 ) ? n_sfrom : 0;
	s_sto = ( n > 0 ) ? n_sto : 0;
	shc_sel_text(g_shc, s_sfrom, s_sto);
}

/*
 * What is to be written now: the record changed since it was (content),
 * every box to be asked again (boxes). Every box is asked again when the
 * layout is whole and a paragraph begins elsewhere than when the boxes
 * were given, the page is another width, or a box was left out since;
 * and on going into 原稿, whose lines are not the record's paragraphs.
 */
static void shc_state( BOOL *p_content, BOOL *p_boxes, T_DPRECT *wr )
{
	T_TADNODE	*root = ( g_rec != NULL ) ? tad_root(g_rec) : NULL;

	*p_content = (BOOL)( g_rec != s_rec || ( g_rec != NULL && tad_serial(g_rec) != s_rser )
			  || ( root != NULL && root->gen != s_rgen ) );
	*p_boxes = FALSE;
	dc_work_rect(wr);
	if ( tops_now() ) {
		*p_boxes = (BOOL)( s_nwas != s_ntop || memcmp(wr, &s_wrect, sizeof(*wr)) != 0
				|| memcmp(s_top, s_was, sizeof(INT) * (size_t)s_ntop) != 0 );
	} else if ( g_xml_view != s_xml ) {
		*p_boxes = TRUE;
	}
}

/*
 * What is to be written (SHC_W_CONTENT, SHC_W_VIEW, SHC_W_SEL; the
 * boxes asked again as SHC_W_ALL): 0 nothing, no operation, no serial,
 * no notice
 */
static UINT shc_pending( void )
{
	BOOL		content, boxes;
	T_DPRECT	wr;
	T_SHCVIEW	v;
	UW		*ids;
	INT		n;
	UINT		what = 0;

	if ( g_shc == NULL || g_tvshc == NULL || g_rec == NULL ) return 0;
	shc_state(&content, &boxes, &wr);
	if ( content ) what |= SHC_W_CONTENT;
	if ( boxes ) what |= SHC_W_ALL;
	view_now(&v);
	if ( memcmp(&v, &s_view, sizeof(v)) != 0 ) what |= SHC_W_VIEW;
	/* the elements as they were, and so their IDs: else the selection is written anew anyway */
	if ( what == 0 && sel_now(&ids, &n) && sel_differs(ids, n) ) what |= SHC_W_SEL;
	return what;
}

/*
 * ta_shc_sync: the content object brought to the record, the layout,
 * the selection and the view, within the operation the caller began --
 * ta_shc_op at the end of a turn, ta_save before it writes what the
 * content object holds (the record with its links fixed)
 */
static ER dc_shc_sync( void )
{
	T_TADNODE	*root;
	BOOL		content, boxes;
	T_DPRECT	wr;
	T_SHCVIEW	v;
	UW		*ids;
	INT		n;
	ER		er = E_OK;

	if ( g_shc == NULL || g_tvshc == NULL || g_rec == NULL ) return E_NOEXS;
	s_sync_ns = 0;
	shc_state(&content, &boxes, &wr);
	if ( content || boxes ) {
		UD	ts = ta_now();

		er = tv_shc_sync(g_tvshc, g_rec, boxes ? TV_SHC_BOXES : 0, shc_box, NULL);
		s_sync_ns = ta_now() - ts;
		if ( er >= E_OK ) {
			root = tad_root(g_rec);
			s_rec = g_rec;
			s_rser = tad_serial(g_rec);
			s_rgen = ( root != NULL ) ? root->gen : 0;
			s_xml = g_xml_view;
			if ( boxes && s_laid ) {
				memcpy(s_was, s_top, sizeof(INT) * (size_t)s_ntop);
				s_nwas = s_ntop;
				s_wrect = wr;
				box_check();
			} else if ( !s_laid ) {
				s_nwas = -1;		/* a box left out: all asked again when the layout is whole */
			}
		} else {
			s_rec = NULL;			/* written whole the next time */
		}
	}
	/* the IDs of the paragraphs selected, as the elements are now */
	if ( sel_now(&ids, &n) && ( content || boxes || sel_differs(ids, n) ) ) {
		sel_write(ids, n, (BOOL)( content || boxes ));
	}
	view_now(&v);
	if ( memcmp(&v, &s_view, sizeof(v)) != 0 ) {
		shc_set_view(g_shc, &v);
		s_view = v;
	}
	return er;
}

/* The end of a turn of the loop: one operation, when anything changed */
static void shc_flush( void )
{
	UD	t0;
	ER	er;
	UINT	what;
	char	s[96];

	if ( ( what = shc_pending() ) == 0 ) return;
	t0 = ta_now();
	er = ta_shc_op(0);
	snprintf(s, sizeof(s), "content written (%d) in %d us for %x, synced in %d us", (INT)er,
		 (INT)( ( ta_now() - t0 ) / 1000 ), what, (INT)( s_sync_ns / 1000 ));
	note(s);
}

/*
 * What other processes ask of the document (ta_shcq_run, ts/tvapp.h):
 * the record changed as the editor's own operations change it, kept
 * first for 取消, the model made again and drawn, so that the
 * operation written for the asker has the paragraphs' boxes, as one
 * the person makes does
 */
static ER shcq_ready( void )
{
	if ( g_doc == NULL || g_xml_view || g_sealed ) return E_OBJ;
	if ( de_dragging() || de_sel_held() || de_link_carrying() || de_mark_carrying() ) return E_BUSY;
	return E_OK;
}

static void shcq_before( void )
{
	g_de.typing = FALSE;		/* the letters typed after it are taken back on their own */
	dc_before();
}

/* Places in paragraph pi, as the editor counts them */
static INT shcq_para_len( INT pi )
{
	CONST T_TVPARA	*p;
	INT		i, n = 0;

	if ( g_doc == NULL || pi < 0 || pi >= g_doc->npara ) return 0;
	p = &g_doc->para[pi];
	for ( i = p->first; i < p->first + p->n && i < g_doc->nrun; i++ ) {
		n += ( g_doc->run[i].kind == TV_RUN_TEXT ) ? g_doc->run[i].len : 1;
	}
	return n;
}

/* The caret at the head of its paragraph, kept within those there are now */
static void shcq_caret( void )
{
	INT	np = ( g_doc != NULL ) ? g_doc->npara : 0;

	if ( g_de.cpara >= np ) g_de.cpara = np - 1;
	if ( g_de.cpara < 0 ) g_de.cpara = 0;
	g_de.apara = g_de.cpara;
	g_de.cpos = g_de.apos = 0;
}

static void shcq_after( void )
{
	dc_model();
	shcq_caret();
	g_changed = TRUE;
	g_dirty = TRUE;
	paint(FALSE, NULL);
}

/* The paragraph nd alone, or none: a document selects one run of paragraphs */
static ER shcq_select( CONST T_TADNODE *nd, UINT how )
{
	INT	i;

	if ( how != SHC_QS_ONLY ) return E_NOSPT;
	if ( nd == NULL ) {
		g_de.apara = g_de.cpara;
		g_de.apos = g_de.cpos;
		g_dirty = TRUE;
		return E_OK;
	}
	for ( i = 0; g_doc != NULL && i < g_doc->npara; i++ ) {
		if ( g_doc->para[i].node == nd ) break;
	}
	if ( g_doc == NULL || i >= g_doc->npara ) return E_NOEXS;
	g_de.apara = i;
	g_de.apos = 0;
	if ( i + 1 < g_doc->npara ) {
		g_de.cpara = i + 1;
		g_de.cpos = 0;
	} else {
		g_de.cpara = i;
		g_de.cpos = shcq_para_len(i);
	}
	g_dirty = TRUE;
	return E_OK;
}

/* The paragraphs of element el, the first and the last; FALSE none */
static BOOL shcq_paras( CONST T_TADNODE *el, INT *p_first, INT *p_last )
{
	INT	i;

	*p_first = *p_last = -1;
	for ( i = 0; g_doc != NULL && i < g_doc->npara; i++ ) {
		if ( para_elem(i) != el ) continue;
		if ( *p_first < 0 ) *p_first = i;
		*p_last = i;
	}
	return (BOOL)( *p_first >= 0 );
}

/* Characters ch into element el as a paragraph of it and a place there; end: ch 0 is its end */
static void shcq_place( CONST T_TADNODE *el, UW ch, BOOL end, INT *p_para, INT *p_pos )
{
	INT	f, l, i;

	(void)shcq_paras(el, &f, &l);
	if ( end && ch == 0 ) {
		*p_para = l;
		*p_pos = shcq_para_len(l);
		return;
	}
	for ( i = f; i < l && ch > pos_chars(i, shcq_para_len(i)); i++ ) ;
	*p_para = i;
	*p_pos = chars_pos(i, ch);
}

/* The selection from 'from' characters into first to 'end' into last (0: its end) */
static ER shcq_range( CONST T_TADNODE *first, CONST T_TADNODE *last, UW from, UW end )
{
	INT	f, l, ap, apos, cp, cpos;

	if ( g_doc == NULL || !shcq_paras(first, &f, &l) || !shcq_paras(last, &f, &l) ) return E_NOEXS;
	shcq_place(first, from, FALSE, &ap, &apos);
	shcq_place(last, end, TRUE, &cp, &cpos);
	if ( cp < ap || ( cp == ap && cpos < apos ) ) return E_PAR;	/* the end before the beginning */
	g_de.apara = ap;
	g_de.apos = apos;
	g_de.cpara = cp;
	g_de.cpos = cpos;
	g_dirty = TRUE;
	return E_OK;
}

static CONST T_TASHCQ dc_shcq = { shcq_ready, shcq_before, shcq_after, shcq_select, dc_undo, shcq_range };

/*
 * After the window is open: the content object (ta_shc_open) and what
 * keeps the record's children as its elements. Without them the program
 * goes on as before.
 */
static void dc_shc_open( void )
{
	ER	er;

	er = ta_shc_open(SHC_C_DOC);
	if ( er >= E_OK && g_shc != NULL && tv_shc_new(g_shc, &g_tvshc) < E_OK ) g_tvshc = NULL;
	if ( g_shc == NULL || g_tvshc == NULL ) {
		note("no content object");
		return;
	}
	ta_shc_sync = dc_shc_sync;
	ta_shcq_on(&dc_shcq, g_tvshc);
	er = ta_shc_op(0);
	note(( er >= E_OK ) ? "content object shown" : "content object not filled");
}

/* Before ta_end, which lets the content object go */
static void dc_shc_close( void )
{
	ta_shc_sync = NULL;
	if ( g_tvshc != NULL ) tv_shc_free(g_tvshc);
	g_tvshc = NULL;
	free(s_top);
	free(s_was);
	free(s_sel);
	free(s_hnode);
	free(s_hidx);
	s_top = s_was = NULL;
	s_sel = NULL;
	s_hnode = NULL;
	s_hidx = NULL;
	s_cap = s_selcap = 0;
}

/* ---------------------------------------------------------------- the record */

/* The document read from the object: E_OBJ when it is not a document */
static ER load( void )
{
	SZ	len = 0;
	UB	*x = NULL;
	T_TAD	*rec = NULL;
	ER	er;

	if ( ta_read(&x, &len) < E_OK ) return E_NOEXS;
	er = tad_parse(x, len, NULL, &rec);
	free(x);
	if ( er < E_OK ) return er;
	if ( tv_kind(rec) != TV_KIND_DOC ) {
		tad_free(rec);
		return E_OBJ;
	}
	g_rec = rec;
	g_kind = TV_KIND_DOC;
	ta_was();
	dc_model();
	if ( g_doc != NULL && tv_doc_has_sheet(g_doc) ) {
		/* something laid over the whole sheet -- the squares of 原稿用紙 -- is seen on its paper */
		g_paper_frame = TRUE;
		dc_model();
	}
	return E_OK;
}

/*
 * Opened from a link: shown as the link asks, in its viewMode (清書,
 * 詳細 or 原稿) with its wordWrap (its bgcol is the paper's, ta_paper_open).
 * The desktop gives the link as it is now (T_PRCOPEN), with what a window
 * that closed wrote back into it before the record holding it was saved.
 */
static void from_link( void )
{
	if ( !g_from_link ) return;
	if ( g_start_arg.wordwrap != TAD_WRAP_NONE ) g_nowrap = (BOOL)( g_start_arg.wordwrap == TAD_WRAP_OFF );
	if ( strcmp((CONST char *)g_start_arg.viewmode, "xml") == 0 ) {
		g_detail_view = FALSE;
		de_xml_enter(&g_de);
	} else {
		g_detail_view = (BOOL)( strcmp((CONST char *)g_start_arg.viewmode, "detailed") == 0 );
		de_view(&g_de);
	}
}

/* 元の実身に保存, when it has been changed; 原稿 being edited read back into the record first */
static ER save( void )
{
	if ( !g_changed || g_sealed ) return E_OK;
	if ( g_xml_view && !de_xml_commit(&g_de) ) return E_PAR;
	return ta_save();
}

/* Closing: what was changed saved first; a window that could not be saved stays */
static void close_asked( void )
{
	ta_ime_commit(&g_de);		/* a composition is part of what is saved */
	if ( g_xml_view && g_changed ) (void)de_xml_commit(&g_de);	/* what is handed over is the record as edited */
	if ( ta_disk_gone(FALSE) ) {
		g_closing = TRUE;		/* the disk of the object went: what changed was handed over */
		return;
	}
	/*
	 * One that cannot be saved is said why; when saving again cannot do
	 * better (no right to write it), closing again throws the changes
	 * away, so that the window does not stay for good
	 */
	if ( !g_unsaved_close ) {
		ER	se = save();

		if ( se < E_OK ) {
			CONST char	*l1, *l2;

			g_unsaved_close = ta_save_why(se, &l1, &l2);
			tell(l1, l2);
			return;
		}
	}
	ta_link_view_back(g_sx, g_sy, 0, g_nowrap ? TAD_WRAP_OFF : TAD_WRAP_ON,
			  g_xml_view ? "xml" : g_detail_view ? "detailed" : "formatted");
	ta_window_keep();
	g_closing = TRUE;
}

/* ---------------------------------------------------------------- the menu */

/* Whether the set in hand in the tray is one a text can take: a text or a figure */
static BOOL tray_has( void )
{
	T_TAD		*f = dc_tray_frag();
	T_TADNODE	*body;
	BOOL		has;

	if ( f == NULL ) return FALSE;
	body = tad_body(f);
	has = (BOOL)( body != NULL && body->name != NULL && ( body->name[0] == 'f' || body->name[0] == 'd' ) );
	tad_free(f);
	return has;
}

/* 印刷: what the window shows -- 原稿 its text, 詳細 its marks, the hidden letters when shown */
static void print_doc( void )
{
	UINT	flags = 0;

	if ( !g_xml_view && g_detail_view ) flags |= DT_F_PR_DETAIL;
	if ( !g_xml_view && g_show_hidden ) flags |= DT_F_PR_HIDDEN;
	(void)ta_print(( g_xml_view && g_xrec != NULL ) ? g_xrec : g_rec, flags);
}

static void doc_do( INT cmd )
{
	switch ( cmd ) {
	case DM_SAVE:
		(void)save();
		break;
	case DM_SAVE_AS_NEW:
		ta_save_new();
		break;
	case DM_BGCOLOUR:
		ta_paper_ask();
		break;
	case DM_REFRESH:
		tv_src_forget(NULL);
		ta_paper_refresh();
		break;
	case DM_FULLSCREEN:
		ta_fullscreen();
		break;
	case DM_PRINT:
		print_doc();
		break;
	case DM_WRAP:
		g_nowrap = (BOOL)!g_nowrap;
		de_view(&g_de);
		break;
	case DM_SHOW_HIDDEN:
		g_show_hidden = (BOOL)!g_show_hidden;
		de_view(&g_de);
		break;
	case DM_PAPER_FRAME:
		g_paper_frame = (BOOL)!g_paper_frame;
		de_view(&g_de);
		break;
	case DM_VIEW_SET_XML:
		if ( !g_xml_view ) {
			g_detail_view = FALSE;
			de_xml_enter(&g_de);
		}
		break;
	case DM_VIEW_SET_DETAIL:
	case DM_VIEW_SET_CLEAN:
		if ( g_xml_view && !de_xml_leave(&g_de) ) break;	/* the text does not read as a record */
		g_detail_view = (BOOL)( cmd == DM_VIEW_SET_DETAIL );
		de_view(&g_de);
		break;
	default:
		(void)de_command(&g_de, cmd);
		break;
	}
	g_dirty = TRUE;
}

/* What a chosen item does: the editor's command, or one of the system's items */
static void command( CONST T_MNSEL *sel )
{
	INT	cmd = doc_menu_cmd(sel);
	char	s[MN_CODE_MAX + 32];

	snprintf(s, sizeof(s), "command %s", (CONST char *)sel->code);
	note(s);
	if ( cmd != 0 ) doc_do(cmd);
	else if ( strcmp((CONST char *)sel->code, "close") == 0 ) close_asked();
	else if ( strcmp((CONST char *)sel->code, "trash") == 0 ) ta_trash_open();
	else if ( strcmp((CONST char *)sel->code, "tray.level") == 0 ) (void)tr_sel_dat(sel->index + 1);
	else if ( strcmp((CONST char *)sel->code, "tray.clear") == 0 ) (void)tr_clr_tra();
	else if ( tv_vop_disk(dc_vop(), (CONST char *)sel->code, g_has_link ? &g_link.target : NULL) ) {
		/* ディスク操作: done by the program of that name, on the link the menu was opened on */
	} else if ( g_has_link ) {
		T_TVLINK	l;

		dc_tvlink(&l, &g_link, g_has_box ? &g_link_box : NULL);
		(void)tv_vop_command(dc_vop(), &l, (CONST char *)sel->code, sel->index);
	}
	g_dirty = TRUE;
	/* where the caret and the other end are after it, for the tests */
	snprintf(s, sizeof(s), "caret %d,%d other %d,%d", g_de.cpara, g_de.cpos, g_de.apara, g_de.apos);
	note(s);
}

static void menu( CONST T_OBNTM *m )
{
	T_DOCMENU	st;
	T_MNSEL		sel;
	T_DPRECT	page;
	T_TVLINK	l;
	ID		mid;
	INT		which = -1;
	BOOL		ex;
	char		s[MN_CODE_MAX + 16];

	memset(&st, 0, sizeof(st));
	st.view = g_xml_view ? DM_VIEW_XML : g_detail_view ? DM_VIEW_DETAIL : DM_VIEW_CLEAN;
	st.wrap = (BOOL)!g_nowrap;
	st.show_hidden = g_show_hidden;
	st.paper_frame = g_paper_frame;
	st.is_root = (BOOL)!g_has_parent;
	st.has_pick = de_has_sel(&g_de);
	st.nrecent = de_recent_faces(st.recent, DM_RECENT_MAX);
	st.can_paste = tray_has();
	st.vertical = (BOOL)( g_doc != NULL && g_doc->vert );
	de_menu_state(&g_de, &st.comb, &st.turned);
	if ( doc_menu_make(&st, &mid) < E_OK ) return;
	ta_tray_menu(mid);
	dc_work_rect(&page);
	g_has_link = (BOOL)( g_doc != NULL
			  && tv_doc_at(g_doc, &page, g_sy, g_rec, m->x, m->y, &g_link, &g_link_box, &which) >= E_OK );
	g_has_box = g_has_link;
	/* away from a link, the items are for the link the selection is alone */
	if ( !g_has_link ) g_has_link = de_link_picked(&g_de, &g_link);
	if ( g_has_link ) dc_tvlink(&l, &g_link, g_has_box ? &g_link_box : NULL);
	ex = (BOOL)( tv_vop_menu(dc_vop(), mid, g_has_link ? &l : NULL) > 0 );
	note(ex ? "exec menu on" : "exec menu grey");	/* for the tests */
	note("menu");
	if ( mn_pop_men(mid, g_kw, m->x, m->y, m->when, &sel) >= E_OK ) {
		(void)mn_del_men(mid);
		snprintf(s, sizeof(s), "chosen %s", (char *)sel.code);
		note(s);
		command(&sel);
		return;
	}
	(void)mn_del_men(mid);
}

/* ---------------------------------------------------------------- what the person does */

/* A letter of the menu with Ctrl that the editor did not take: the item that has it */
static void menu_key( CONST T_OBNTM *m )
{
	static CONST struct {
		UB		letter;
		CONST char	*code;
	} keys[] = {
		{ 'E', "close" }, { 'S', "save" }, { 'L', "fullscreen" }, { 'C', "copy" }, { 'V', "paste" },
		{ 'X', "cut" }, { 'Z', "moveback" }, { 'F', "find" }, { '9', "virtualize" }, { 'P', "print" },
	};
	T_MNSEL	sel;
	UB	ch = wm_key_char(m->code, 0);
	INT	i;

	if ( ch >= 'a' && ch <= 'z' ) ch = (UB)( ch - 'a' + 'A' );
	for ( i = 0; i < (INT)( sizeof(keys) / sizeof(keys[0]) ); i++ ) {
		if ( keys[i].letter == ch ) {
			memset(&sel, 0, sizeof(sel));
			snprintf((char *)sel.code, sizeof(sel.code), "%s", keys[i].code);
			command(&sel);
			return;
		}
	}
}

static void key( CONST T_OBNTM *m )
{
	UINT	asks;

	ta_ime_mode(m->imode);
	/* a modifier key alone, but 右Ctrl (入力終), which commits what is being composed */
	if ( m->code >= 0xE0 && m->code <= 0xE7 && m->code != 0xE4 ) return;
	g_key_in = ta_now();
	asks = g_band_asks;
	if ( de_editable(&g_de) && de_key(&g_de, m->code, m->mods) ) {
		g_key_at = m->when;		/* typed into the text: said when it is shown */
		g_key_done = ta_now();
		/* the editor said what to draw again, a part or the whole; else the whole */
		if ( g_band_asks == asks ) g_dirty = TRUE;
		return;
	}
	if ( ( m->mods & M_CTRL ) != 0 ) menu_key(m);
}

/* The hand pressed: 詳細's marks, a link in the text, or the caret put there */
static void press( CONST T_OBNTM *m )
{
	static INT	px = -1000, py = -1000;
	static UD	pat = 0;
	T_DPRECT	page, box;
	T_VOBJ		v = { .recno = 0 };
	INT		which = -1, near = dc_look(LK_DBL_W, 10) / 2;
	UD		gap = (UD)dc_look(WM_LOOK_DBLTIME, 400) * 1000000ULL;
	BOOL		twice;

	ta_ime_commit(&g_de);		/* a press commits what is being composed */
	if ( de_mark_press(&g_de, m->x, m->y, m->when) ) return;
	twice = (BOOL)( m->x > px - near && m->x < px + near && m->y > py - near && m->y < py + near
		     && m->when - pat < gap );
	px = m->x;
	py = m->y;
	pat = m->when;
	dc_work_rect(&page);
	tad_vobj_init(&v);
	if ( g_doc != NULL && tv_doc_at(g_doc, &page, g_sy, g_rec, m->x, m->y, &v, &box, &which) >= E_OK ) {
		if ( twice ) {
			T_TVLINK	l;

			dc_tvlink(&l, &v, &box);
			(void)tv_vop_open(dc_vop(), &l);
		} else {
			de_link_take(&g_de, which, &box, m->x, m->y, m->when);
		}
		tad_vobj_clear(&v);
		g_dirty = TRUE;
		return;
	}
	tad_vobj_clear(&v);
	if ( de_editable(&g_de) ) {
		de_press(&g_de, m->x, m->y, (BOOL)( ( m->mods & M_SHIFT ) != 0 ), m->when);
		g_dirty = TRUE;
	}
}

static void released( INT x, INT y )
{
	if ( de_sel_carrying() ) de_sel_release(x, y);
	de_release();
	de_mark_release();
	if ( de_link_carrying() ) de_link_release(x, y);
	g_dirty = TRUE;
}

/*
 * The hand went out of the window carrying letters or a link: let go of
 * here as outside the window, where the desktop follows it on and puts
 * it where it is let go (dc_host.c, text_away and thing_away)
 */
#define DC_OUTSIDE	(-30000)

static void left( void )
{
	/*
	 * Out of the window, the hand has moved, even when no move was told
	 * before it left: the input layer merges a move into the one still
	 * waiting, and the move out may be the first heard. Letters or a thing
	 * pressed and let go without a move are only a click (the caret put,
	 * the thing picked), so the move out is followed first.
	 */
	if ( de_sel_held() ) de_follow(DC_OUTSIDE, DC_OUTSIDE);
	else if ( de_link_carrying() ) de_link_follow(DC_OUTSIDE, DC_OUTSIDE);
	if ( !de_sel_carrying() && !de_link_carrying() ) return;
	note("left the window carrying");
	released(DC_OUTSIDE, DC_OUTSIDE);
}

/*
 * What was let go on the window: letters where the outline's corner was,
 * or links, put in the text there as a text of the desktop's puts them
 * (as wide and high as each was, where the outline's corner and its place
 * in it say)
 */
static void dropped( void )
{
	T_OBDROP	*d = ob_drop_read(g_ui.kw);
	T_VOBJ		v = { .recno = 0 };
	INT		i, mx, my, n = 0;
	ER		er = E_OK;
	char		s[64];

	if ( d == NULL ) return;
	if ( g_doc == NULL || !de_editable(&g_de) || g_xml_view ) {
		ui_drop_answer(&g_ui, d, OB_DR_REFUSE, "");
		free(d);
		return;
	}
	ta_ime_commit(&g_de);
	if ( d->n <= 0 ) {
		INT	k = (INT)strlen((char *)OB_DROP_LETTERS(d));

		er = ( k > 0 ) ? de_text_drop(&g_de, d->x, d->y, OB_DROP_LETTERS(d), k) : E_PAR;
		ui_drop_answer(&g_ui, d, ( er >= E_OK ) ? OB_DR_ACCEPT : OB_DR_REFUSE, "");
		snprintf(s, sizeof(s), "letters dropped at %d,%d (%d)", (INT)d->x, (INT)d->y, (INT)er);
		note(s);
		free(d);
		g_dirty = TRUE;
		return;
	}
	ui_drop_answer(&g_ui, d, OB_DR_ACCEPT, "");
	/* the least corner of the boxes: where the outline's corner was, which is let go at x, y */
	mx = d->v[0].left;
	my = d->v[0].top;
	for ( i = 1; i < d->n; i++ ) {
		if ( d->v[i].left < mx ) mx = d->v[i].left;
		if ( d->v[i].top < my ) my = d->v[i].top;
	}
	tad_vobj_init(&v);
	for ( i = 0; i < d->n && er >= E_OK; i++ ) {
		CONST T_OBDROPV	*o = &d->v[i];
		CONST UB	*nm, *rl, *al;
		SZ		nl, rll, all;

		/* each with the name, relationship and applist it was carried with */
		tad_vobj_clear(&v);
		nm = ob_drop_name(d, i, &nl);
		rl = ob_drop_rel(d, i, &rll);
		al = ob_drop_applist(d, i, &all);
		if ( ( er = tad_vobj_set(&v, TAD_W_NAME, nm, nl) ) < E_OK
		  || ( er = tad_vobj_set(&v, TAD_W_REL, rl, rll) ) < E_OK
		  || ( er = tad_vobj_set(&v, TAD_W_APPLIST, al, all) ) < E_OK ) break;
		v.target = o->target;
		v.width = o->right - o->left;
		v.heightpx = o->bottom - o->top;
		v.chsz = o->chsz;
		v.frcol = o->frcol;
		v.chcol = o->chcol;
		v.tbcol = o->tbcol;
		v.bgcol = o->bgcol;
		v.disp = ( o->disp != 0 ) ? o->disp : TAD_D_DEFAULT;
		v.zoom = 100;
		if ( de_link_drop(&g_de, d->x + ( o->left - mx ) + 2, d->y + ( o->top - my ) + 2, &v) >= E_OK ) n++;
	}
	tad_vobj_clear(&v);
	if ( er == E_NOMEM ) tell("メモリが足りないため、仮身をすべては置けませんでした", NULL);
	snprintf(s, sizeof(s), "dropped %d", n);
	note(s);
	free(d);
	ta_watch_links();
	g_dirty = TRUE;
}

/* The pointer's moves come one after another: only where it is last is followed */
static BOOL g_move_pending;
static INT  g_move_x, g_move_y;

static void moved( INT x, INT y )
{
	if ( de_dragging() ) de_follow(x, y);
	else if ( de_link_carrying() ) de_link_follow(x, y);
	else if ( de_mark_carrying() ) de_mark_follow(x, y);
	else return;
	g_dirty = TRUE;
}

static void event( CONST T_OBNTM *m )
{
	if ( m->event == OB_E_PRESSED ) {
		blink_restart();		/* a button or a key pressed anywhere on the screen */
		return;
	}
	if ( memcmp(&m->uuid, &g_win, sizeof(TS_UUID)) != 0 ) {
		if ( ta_links_event(m) ) return;
		/* what a link points at changed: what was read of it is read again */
		if ( m->event == OB_E_CHANGE ) {
			tv_src_forget(&m->uuid);
			(void)ta_paper_changed(&m->uuid);
			g_dirty = TRUE;
		}
		return;
	}
	if ( m->event != OB_E_MOVE && g_move_pending ) {
		g_move_pending = FALSE;
		moved(g_move_x, g_move_y);
	}
	switch ( m->event ) {
	case OB_E_CLOSE:
		close_asked();
		break;
	case OB_E_DELETE:
		g_closing = TRUE;
		break;
	case OB_E_PRESS:
		if ( g_input_at == 0 ) g_input_at = m->when;
		blink_restart();
		if ( m->recno == OB_WR_CAND ) ta_ime_pick(&g_de, (INT)m->code);
		else if ( m->code == 1 && ( de_dragging() || de_link_carrying() || de_sel_carrying() ) ) {
			de_link_copy();		/* 複写ドラッグ: what is carried goes as a copy */
			de_sel_copy();
		} else if ( m->code == 1 ) menu(m);
		else if ( m->code == 0 ) press(m);
		break;
	case OB_E_RELEASE:
		if ( m->code == 0 ) released(m->x, m->y);
		break;
	case OB_E_MOVE:
		if ( de_dragging() || de_link_carrying() || de_mark_carrying() ) {
			g_move_pending = TRUE;
			g_move_x = m->x;
			g_move_y = m->y;
		}
		break;
	case OB_E_KEY:
		if ( ( m->mods & OB_KEY_UP ) == 0 ) {
			if ( g_input_at == 0 ) g_input_at = m->when;
			blink_restart();
			key(m);
		}
		break;
	case OB_E_WHEEL:
		wheel(m);
		break;
	case OB_E_SCROLL:
		if ( m->code == OB_BAR_R ) scroll_to(m->x);
		else if ( m->code == OB_BAR_B ) scroll_x_to(m->x);
		break;
	case OB_E_LEAVE:
		left();
		break;
	case OB_E_DROP:
		dropped();
		break;
	case OB_E_ASK:
		/* links, or letters, would be taken as dropped() takes them */
		ta_ask_answer(m, (BOOL)( g_doc != NULL && de_editable(&g_de) && !g_xml_view ));
		break;
	case OB_E_REDRAW:
		ta_work_size();
		g_dirty = TRUE;
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- start and end */

static void remade( void )
{
	dc_model();
}

static CONST T_TAHOST	dc_tahost = {
	.who = "document", .prog = DC_PROG, .box = SYSDEF_BOX_DOC,
	.remade = remade, .picks_none = NULL,
};

static void editor_set( void )
{
	T_DDED	*e = &g_de;

	memset(e, 0, sizeof(*e));
	e->rec = &g_rec;
	e->doc = &g_doc;
	e->xrec = &g_xrec;
	e->scroll_x = &g_sx;
	e->scroll_y = &g_sy;
	e->height = &g_height;
	e->kind = &g_kind;
	e->xml_view = &g_xml_view;
	e->detail_view = &g_detail_view;
	e->dirty = &g_changed;
	e->sealed = &g_sealed;
	e->used = &g_used;
	e->settling = &g_settling;
	e->id = &g_obj;
	e->recno = &g_recno;
	e->framed = FALSE;
	e->host = &dc_host;
	e->arg = NULL;
}

int main( void )
{
	T_OBNTM	m;
	T_OBREF	ref;
	SZ	asz = 0;
	UD	t0 = ta_now();
	char	s[DC_LOG];
	ER	er;

	ta_stack_start();
	if ( ta_start(&dc_tahost, &ref) < E_OK ) {
		note("no object to open");
		(void)wm_msg_put("基本文章編集は、文章の実身を開いて使います");
		return 1;
	}
	editor_set();
	er = load();
	if ( er < E_OK ) {
		snprintf(s, sizeof(s), "the object cannot be read as a document (%d)", (INT)er);
		note(s);
		(void)wm_msg_put(( er == E_OBJ ) ? "文章の実身ではありません" : "実身を読めません");
		return 2;
	}
	if ( ta_channel() < E_OK ) {
		note("no channel");
		return 3;
	}
	if ( ta_win_open(OB_E_CLOSE | OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY | OB_E_REDRAW
			 | OB_E_DELETE | OB_E_DROP | OB_E_TEXT | OB_E_ASK | OB_E_WHEEL | OB_E_SCROLL | OB_E_LEAVE
			 | OB_E_PRESSED) < E_OK ) {
		note("no window");
		ta_channel_close();
		return 3;
	}
	tv_src_host(&g_obj);
	/* a link in it to itself, opened, shows it as it is being edited, not as it was saved */
	tv_src_live(&g_obj, g_recno, &g_rec);
	ta_paper_open();	/* opened from a link: laid on its bgcol when the object says no colour of its own */
	ta_watch(&g_obj);
	ta_watch_links();
	from_link();
	paint(FALSE, NULL);
	dc_shc_open();		/* after the first drawing: what shows is laid */
	snprintf(s, sizeof(s), "opened %s paragraphs %d links %d autoref %d parent %d up in %d us", (char *)g_name,
		 ( g_doc != NULL ) ? g_doc->npara : 0, tad_lnk_count(g_rec), (INT)( ( ref.flags & OB_F_AUTOREF ) != 0 ),
		 (INT)g_has_parent, (INT)( ( ta_now() - t0 ) / 1000 ));
	note(s);
	g_blink_at = ta_now();

	while ( !g_closing ) {
		INT	blink = dc_look(LK_BLINK, 800);
		TMO	tmo = TMO_FEVR;
		UD	now, gone;

		if ( settle_pending() ) {
			tmo = TMO_POL;
		} else if ( blink > 0 ) {
			/* until the caret's turn is due, counted from the last key or press */
			gone = ( ta_now() - g_blink_at ) / 1000000ULL;
			tmo = ( gone >= (UD)blink ) ? 1 : (TMO)( (UD)blink - gone );
		}
		er = ob_rea_tmo(g_port, 0, 0, &m, sizeof(m), &asz, tmo);
		/* everything waiting taken first, the window drawn once after */
		while ( er >= E_OK && !g_closing ) {
			event(&m);
			er = ob_rea_tmo(g_port, 0, 0, &m, sizeof(m), &asz, TMO_POL);
		}
		if ( er < E_OK && er != E_TMOUT ) break;
		ta_links_told();		/* what a panel's wait took the notice of is read too */
		if ( g_move_pending ) {
			g_move_pending = FALSE;
			moved(g_move_x, g_move_y);
		}
		if ( g_closing ) break;
		(void)ta_shcq_run();	/* what other processes asked, each an operation of its own */
		if ( g_dirty ) {
			paint(FALSE, NULL);
			shc_flush();
			continue;
		}
		if ( g_banded ) {
			T_DPRECT	b = g_band;

			g_banded = FALSE;
			paint(FALSE, &b);
			shc_flush();
			continue;
		}
		now = ta_now();
		if ( blink > 0 && now - g_blink_at >= (UD)blink * 1000000ULL ) {
			g_blink_at = now;
			if ( de_editable(&g_de) && !de_dragging() ) caret_turn();
		} else if ( blink <= 0 && g_caret_hidden ) {
			g_caret_hidden = FALSE;
			paint(TRUE, NULL);
		}
		if ( settle_pending() ) settle_step();
		shc_flush();		/* the end of what this turn did: one operation */
	}
	ta_ime_end(&g_de);
	dc_shc_close();
	ta_end();
	dc_undo_clear();
	if ( g_doc != NULL ) tv_doc_free(g_doc);
	g_doc = NULL;
	if ( g_xrec != NULL ) tad_free(g_xrec);
	g_xrec = NULL;
	if ( g_rec != NULL ) tad_free(g_rec);
	g_rec = NULL;
	snprintf(s, sizeof(s), "stack used %d of %d bytes", ta_stack_used(), TA_STACK_SIZE);
	note(s);
	note("closed");
	ta_channel_close();
	return 0;
}
