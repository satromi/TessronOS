/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_main.c
 *	コード編集: the window, its menu and what it is told (design 11.36)
 *
 *	Started on an object, the program works in it: a box (an object
 *	whose links are listed, as the cabinet lists them) is the place, and
 *	its links are the tree down the left. Started on a file taken in, it
 *	works in the object that holds the file's link and opens the file.
 *	Started on nothing, it works in the root. The window says it shows
 *	the place, so that opening the place again brings it forward, and
 *	the files of its tags as the other objects it shows (ce_sync.c).
 *
 *	The window is a plain one the program draws, with the three scroll
 *	bars: the left one moves the tree, the right and the lower ones the
 *	text. Along the top of the text lies a strip of tags from panel 1 of
 *	the data box, a tag for each file open. The terminal is a window of
 *	its own under it, subordinate to it (ce_term.c). All of them tell
 *	one channel, and a notice says by its id which one it came from.
 */

#include "ce.h"
#include <ts/mn.h>
#include <ts/dtreq.h>
#include <ts/hid.h>
#include <ts/tray.h>
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define WIN_ATTR	( WM_ATTR_FRAME | WM_ATTR_TITLE | WM_ATTR_RESIZE | WM_ATTR_RBAR | WM_ATTR_BBAR | WM_ATTR_LBAR )
#define WIN_X		60
#define WIN_Y		40
#define WIN_W		800
#define WIN_H		460
#define DBL_NS		( 450ULL * 1000000ULL )

EXPORT CEWIN	ce_win;
EXPORT UI	ce_strip;
EXPORT BOOL	ce_has_strip = FALSE;
EXPORT INT	ce_tree_w = CE_TREE_W;
EXPORT BOOL	ce_lineno = TRUE;
EXPORT TS_UUID	ce_place;
EXPORT INT	ce_tab = CE_TAB;
EXPORT BOOL	ce_tab_blanks = FALSE;

EXPORT void ce_say( CONST char *s )
{
	if ( DLOG_ON(APP) ) tm_putstring((CONST UB *)s);	/* unbuffered, unlike stdout */
}

EXPORT UB *ce_name( CONST TS_UUID *u )
{
	UB	*n = ui_obj_name(u);

	if ( n == NULL ) {
		n = (UB *)malloc(4);
		if ( n == NULL ) abort();
		strcpy((char *)n, "?");
	}
	return n;
}

EXPORT UB *ce_file_name( CONST TS_UUID *u )
{
	UB	buf[OB_ATV_PATH];
	SZ	asz = 0;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);
	INT	n;
	UB	*s;

	if ( k <= 0 ) return ce_name(u);
	if ( ob_get_atv(k, (CONST UB *)"tessronos.file.name", buf, sizeof(buf) - 1, &asz) < E_OK
	  || asz < 2 || asz >= (SZ)sizeof(buf) ) asz = 0;
	ob_cls_obj(k);
	/* a plain JSON string: one with escapes in it, or empty, keeps the object's name */
	n = (INT)asz - 2;
	if ( n <= 0 || buf[0] != '"' || buf[asz - 1] != '"' || memchr(buf + 1, '\\', (size_t)n) != NULL ) {
		return ce_name(u);
	}
	s = (UB *)malloc((size_t)n + 1);
	if ( s == NULL ) abort();
	memcpy(s, buf + 1, (size_t)n);
	s[n] = '\0';
	return s;
}

/* The work area's size, and where the window is, read again */
LOCAL void work_size( void )
{
	SZ	asz = 0;

	if ( ob_rea_rec(ce_win.kw, OB_WR_PLACE, 0, &ce_win.pos, sizeof(ce_win.pos), &asz) >= E_OK
	  && asz >= (SZ)sizeof(ce_win.pos) ) {
		ce_win.w = ce_win.pos.wright - ce_win.pos.wleft;
		ce_win.h = ce_win.pos.wbottom - ce_win.pos.wtop;
	}
	if ( ce_win.w < 80 ) ce_win.w = 80;
	if ( ce_win.h < CE_LH ) ce_win.h = CE_LH;
}

EXPORT void ce_bars( void )
{
	T_OBWBARS	b;
	SZ		asz = 0;
	INT		rows = ce_text_rows(), cols = ce_text_cols(), tr = ce_tree_shown();

	memset(&b, 0, sizeof(b));
	if ( ce_cur >= 0 ) {
		CEFILE	*f = &ce_files[ce_cur];
		INT	wide = ce_text_widest();

		b.bar[OB_BAR_R].hi = ( f->n > rows ) ? f->n : rows;
		b.bar[OB_BAR_R].clo = f->top;
		b.bar[OB_BAR_R].chi = f->top + rows;
		b.bar[OB_BAR_B].hi = ( wide > cols ) ? wide : cols;
		b.bar[OB_BAR_B].clo = f->left;
		b.bar[OB_BAR_B].chi = f->left + cols;
	} else {
		b.bar[OB_BAR_R].hi = b.bar[OB_BAR_R].chi = 1;
		b.bar[OB_BAR_B].hi = b.bar[OB_BAR_B].chi = 1;
	}
	b.bar[OB_BAR_L].hi = ( ce_nrows > tr ) ? ce_nrows : tr;
	b.bar[OB_BAR_L].clo = ce_tree_top;
	b.bar[OB_BAR_L].chi = ce_tree_top + tr;
	(void)ob_wri_rec(ce_win.kw, OB_WR_BARS, 0, &b, sizeof(b), &asz);
}

EXPORT void ce_flush( void )
{
	(void)wm_obj_flush(ce_win.kw, NULL);
}

EXPORT void ce_draw( void )
{
	T_DPRECT	r;

	ce_tree_draw();
	r.left = ce_tree_w;
	r.right = ce_tree_w + 1;
	r.top = 0;
	r.bottom = ce_win.h;
	(void)dp_fill_rect(ce_win.gid, &r, CE_LINE);
	ce_text_draw();
	ce_bars();
	ce_flush();
}

/* ---------------------------------------------------------------- the desktop */

EXPORT void ce_open_with_desktop( CONST TS_UUID *u )
{
	T_DTREQ	rq;
	TS_UUID	d;
	SZ	asz = 0;
	ID	k;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return;
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 1;
	rq.target = *u;
	rq.recno = -1;
	rq.win = ce_win.win;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	if ( k > 0 ) {
		(void)ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz);
		ob_cls_obj(k);
	}
}

/* ---------------------------------------------------------------- telling and asking */

/* The panels of the data box: 2 asks before a changed file is closed, 3 tells what could not be done */
#define PN_CLOSE	2
#define PN_WARN		3
#define CP_SAVE		102
#define CP_DROP		103

EXPORT UI *ce_asker( void )
{
	static UI	q;

	if ( ce_has_strip ) return &ce_strip;
	memset(&q, 0, sizeof(q));
	(void)ui_uuid(SYSDEF_BOX_CODEEDIT, &q.box);
	q.kw = ce_win.kw;
	return &q;
}

EXPORT INT ce_ask( INT panel, CONST char **lines, INT n )
{
	return ui_ask(ce_asker(), panel, lines, n);
}

EXPORT void ce_warn( CONST char *a, CONST char *b )
{
	CONST char	*l[2] = { a, ( b != NULL ) ? b : " " };

	DLOG(APP, "codeedit: warn %s %s\n", a, l[1]);
	fflush(stdout);
	(void)ui_ask(ce_asker(), PN_WARN, l, 2);
}

/*
 * File i saved. One whose object is gone is made anew first, when the
 * person says so; one written by another since it was read is written
 * over only when the person says so (or chose to keep what is edited
 * when told of that change: ce_sync_event)
 */
LOCAL BOOL save( INT i )
{
	CEFILE		*f = &ce_files[i];
	CONST char	*l[1];
	ER		er;
	INT		a;
	char		s[128];

	ce_text_commit();
	l[0] = (CONST char *)f->name;
	if ( ce_sync_gone(f) ) {
		ce_text_show(i);
		a = ui_ask(ce_asker(), CE_PN_GONE, l, 1);
		DLOG(APP, "codeedit: asked gone %s %d\n", (char *)f->name, a);
		fflush(stdout);
		if ( a != CE_CP_MAKE ) return FALSE;
		er = ce_sync_remake(f);
		if ( er < E_OK ) {
			if ( er == E_LIMIT ) snprintf(s, sizeof(s), "ディスクの空きが足りないため、実身を作れませんでした");
			else snprintf(s, sizeof(s), "実身を作れませんでした (%d)", (int)er);
			ce_warn((CONST char *)f->name, s);
			return FALSE;
		}
		(void)ce_tree_load();
	} else if ( ce_sync_outside(f, NULL, NULL) ) {
		ce_text_show(i);
		a = ui_ask(ce_asker(), CE_PN_OVER, l, 1);
		DLOG(APP, "codeedit: asked over %s %d\n", (char *)f->name, a);
		fflush(stdout);
		if ( a != CE_CP_OVER ) return FALSE;
	}
	er = ce_edit_save(f);
	if ( er < E_OK ) {
		if ( er == E_LIMIT ) snprintf(s, sizeof(s), "ディスクの空きが足りないため、保存できませんでした");
		else snprintf(s, sizeof(s), "保存できませんでした (%d)", (int)er);
		ce_warn((CONST char *)f->name, s);
		return FALSE;
	}
	ce_tags();
	return TRUE;
}

/* File i may be closed: not changed, saved, or its change let go. FALSE when 取消 was chosen or saving failed */
LOCAL BOOL may_close( INT i )
{
	CEFILE		*f = &ce_files[i];
	CONST char	*l[1];
	INT		a;

	ce_text_commit();
	if ( !ce_edit_dirty(f) ) return TRUE;
	ce_text_show(i);
	l[0] = (CONST char *)f->name;
	a = ui_ask(ce_asker(), PN_CLOSE, l, 1);
	DLOG(APP, "codeedit: asked %s %d\n", (char *)f->name, a);
	fflush(stdout);
	if ( a == CP_SAVE ) return save(i);
	return (BOOL)( a == CP_DROP );
}

LOCAL void close_tab( INT i )
{
	if ( i >= 0 && may_close(i) ) ce_text_close(i);
}

/* The window may be closed: every changed file asked about */
LOCAL BOOL may_quit( void )
{
	INT	i;

	for ( i = 0; i < ce_nfiles; i++ ) {
		if ( !may_close(i) ) return FALSE;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- the menu */

LOCAL BOOL is_code( CONST T_MNSEL *sel, CONST char *code )
{
	return (BOOL)( strcmp((CONST char *)sel->code, code) == 0 );
}

/* The tray's sets listed in 〈トレー〉, the one in hand ticked */
LOCAL void tray_menu( ID mid )
{
	TS_UUID		td;
	T_TRSTSV	*s = NULL;
	SZ		n = (SZ)sizeof(T_TRSTSV) + 1024, got;
	UB		*rows;
	INT		i, at = 0, room = 0;

	for ( i = 0; i < 4; i++ ) {
		s = (T_TRSTSV *)malloc((size_t)n);
		if ( s == NULL ) return;
		got = tr_get_stsv(s, n);
		if ( got >= E_OK && got <= n ) break;
		free(s);
		s = NULL;
		if ( got < E_OK ) return;
		n = got;
	}
	if ( s == NULL ) return;
	if ( ui_uuid(SYSDEF_MENU_TRAY, &td) >= E_OK ) {
		for ( i = 1; i <= s->nlevel; i++ ) room += 12 + s->set[i].namelen + 1;
		rows = (UB *)malloc((size_t)room + 1);
		if ( rows != NULL ) {
			for ( i = 1; i <= s->nlevel; i++ ) {
				at += snprintf((char *)rows + at, (size_t)( room + 1 - at ), "%d %s", i,
					       (CONST char *)TR_STSV_NAME(s, i)) + 1;
			}
			(void)mn_set_lst(mid, &td, "tray.level", rows, 0, s->nlevel);
			free(rows);
		}
		if ( s->hand > 0 ) (void)mn_chg_idx(mid, &td, "tray.level", s->hand - 1, MN_TICK);
		(void)mn_chg_atr(mid, &td, "tray.clear", ( s->nlevel == 0 ) ? MN_GREY : 0);
	}
	free(s);
}

/* The menu made, its items grey or ticked as things stand */
LOCAL ER menu_make( ID *p_mid )
{
	TS_UUID	def;
	ID	mid;
	CEFILE	*f = ( ce_cur >= 0 ) ? &ce_files[ce_cur] : NULL;
	INT	y0, x0, y1, x1;
	BOOL	sel = (BOOL)( f != NULL && ce_sel_range(f, &y0, &x0, &y1, &x1) );
	T_TRINF	inf;
	BOOL	tray = (BOOL)( tr_ref_rec(TR_HAND, 0, &inf) >= E_OK );
	BOOL	w = (BOOL)( f != NULL && !f->ro );	/* the file may be changed */
	UB	eol = ( f != NULL ) ? ce_edit_eol_all(f) : CE_EOL_NONE;

	if ( ui_uuid(SYSDEF_MENU_CODEEDIT, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return E_NOEXS;
	(void)mn_chg_atr(mid, NULL, "term", ce_term_shown() ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "lineno", ce_lineno ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "tab2", ( ce_tab == 2 ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "tab4", ( ce_tab == 4 ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "tab8", ( ce_tab == 8 ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "tabblank", ce_tab_blanks ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "closetab", ( f != NULL ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "save", w ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "save.new", ( w && ce_sync_can_new(f) ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "undo", ( w && f->uat > 0 ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "redo", ( w && f->uat < f->nundo ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "copy", sel ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "cut", ( w && sel ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "paste", ( w && tray ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "moveback", ( w && tray ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "selectall", ( f != NULL ) ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "find", ( f != NULL ) ? ( ce_find_shown() ? MN_TICK : 0 ) : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "goto", ( f != NULL ) ? 0 : MN_GREY);
	/* the encoding read in, ticked; another chosen reads the record again */
	(void)mn_chg_atr(mid, NULL, "enc.utf8", ( f == NULL ) ? MN_GREY : ( f->enc == TXC_UTF8 ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "enc.sjis", ( f == NULL ) ? MN_GREY : ( f->enc == TXC_SJIS ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "enc.eucjp", ( f == NULL ) ? MN_GREY : ( f->enc == TXC_EUCJP ) ? MN_TICK : 0);
	/* the line end every line has, ticked; one chosen makes every line end so */
	(void)mn_chg_atr(mid, NULL, "eol.lf", !w ? MN_GREY : ( eol == CE_EOL_LF ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "eol.crlf", !w ? MN_GREY : ( eol == CE_EOL_CRLF ) ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "openlink", MN_GREY);
	if ( ce_term_menu ) {
		/* opened on the terminal: 〈編集〉 copies from it and pastes to its shell; the file's items rest */
		static CONST char *CONST file_only[] = {
			"closetab", "save", "save.new", "undo", "redo", "cut", "moveback", "selectall",
			"find", "goto", "enc.utf8", "enc.sjis", "enc.eucjp", "eol.lf", "eol.crlf", NULL
		};
		INT	i;

		for ( i = 0; file_only[i] != NULL; i++ ) (void)mn_chg_atr(mid, NULL, file_only[i], MN_GREY);
		(void)mn_chg_atr(mid, NULL, "copy", ce_term_can_copy() ? 0 : MN_GREY);
		(void)mn_chg_atr(mid, NULL, "paste", ce_term_can_paste() ? 0 : MN_GREY);
		(void)mn_chg_atr(mid, NULL, "openlink", ce_term_can_open() ? 0 : MN_GREY);
	}
	tray_menu(mid);
	*p_mid = mid;
	return E_OK;
}

/*
 * The file shown read again in another encoding. One changed is saved
 * first; characters that encoding cannot read become 〓, and saving then
 * writes them so, which the person is told of.
 */
LOCAL void recode( CEFILE *f, INT enc )
{
	INT	bad;
	char	s[96];

	if ( enc == f->enc ) return;
	if ( ce_edit_dirty(f) ) {
		ce_warn((CONST char *)f->name, "保存してから文字コードを選んでください。");
		return;
	}
	bad = ce_text_recode(ce_cur, enc);
	if ( bad < 0 ) {
		snprintf(s, sizeof(s), "読み替えられませんでした (%d)", bad);
		ce_warn((CONST char *)f->name, s);
	} else if ( bad > 0 ) {
		snprintf(s, sizeof(s), "%d文字を〓にしました。保存すると〓のまま書きます。", bad);
		ce_warn((CONST char *)f->name, s);
	}
}

LOCAL void command( CONST T_MNSEL *sel, BOOL *p_done )
{
	CEFILE	*f = ( ce_cur >= 0 ) ? &ce_files[ce_cur] : NULL;
	ER	er = E_OK;

	DLOG(APP, "codeedit: command %s\n", (char *)sel->code);
	fflush(stdout);
	if ( is_code(sel, "close") ) {
		if ( may_quit() ) *p_done = TRUE;
		return;
	}
	if ( is_code(sel, "closetab") ) {
		close_tab(ce_cur);
		return;
	}
	if ( is_code(sel, "term") ) {
		ce_term_show(!ce_term_shown());
		return;
	}
	if ( is_code(sel, "lineno") ) {
		ce_lineno = (BOOL)!ce_lineno;
		ce_say(ce_lineno ? "codeedit: lineno on\n" : "codeedit: lineno off\n");
		ce_draw();
		return;
	}
	if ( is_code(sel, "tab2") || is_code(sel, "tab4") || is_code(sel, "tab8") ) {
		ce_tab = sel->code[3] - '0';
		DLOG(APP, "codeedit: tab %d\n", ce_tab);
		fflush(stdout);
		ce_text_retab();
		ce_draw();
		return;
	}
	if ( is_code(sel, "tabblank") ) {
		ce_tab_blanks = (BOOL)!ce_tab_blanks;
		DLOG(APP, "codeedit: tab blanks %d\n", (int)ce_tab_blanks);
		fflush(stdout);
		return;
	}
	if ( is_code(sel, "tray.level") ) {
		(void)tr_sel_dat(sel->index + 1);
		return;
	}
	if ( is_code(sel, "tray.clear") ) {
		(void)tr_clr_tra();
		return;
	}
	if ( ce_term_menu ) {
		/* the menu of the terminal: what it has that the file has not */
		if ( is_code(sel, "copy") ) ce_term_copy();
		else if ( is_code(sel, "paste") ) ce_term_paste();
		else if ( is_code(sel, "openlink") ) ce_term_open_link();
		return;
	}
	if ( f == NULL ) return;
	ce_text_commit();
	if ( is_code(sel, "find") ) {
		ce_find_open();
		return;
	}
	if ( is_code(sel, "goto") ) {
		ce_goto_line();
		return;
	}
	if ( is_code(sel, "enc.utf8") || is_code(sel, "enc.sjis") || is_code(sel, "enc.eucjp") ) {
		recode(f, is_code(sel, "enc.sjis") ? TXC_SJIS : is_code(sel, "enc.eucjp") ? TXC_EUCJP : TXC_UTF8);
		return;
	}
	/* a file read only is copied from and selected in, and nothing else */
	if ( f->ro && !is_code(sel, "copy") && !is_code(sel, "selectall") ) return;
	if ( is_code(sel, "eol.lf") || is_code(sel, "eol.crlf") ) {
		ce_edit_eols(f, is_code(sel, "eol.lf") ? CE_EOL_LF : CE_EOL_CRLF);
		DLOG(APP, "codeedit: eol %s lines %d dirty %d\n", (char *)sel->code + 4, f->n, (int)ce_edit_dirty(f));
		fflush(stdout);
		ce_text_changed(f);
		return;
	}
	if ( is_code(sel, "save") ) {
		(void)save(ce_cur);
		return;
	}
	if ( is_code(sel, "save.new") ) {
		/* saved first, as 新たな実身に保存 does in every program; the tag goes on with this file */
		if ( !ce_sync_can_new(f) || ( ce_edit_dirty(f) && !save(ce_cur) ) ) return;
		er = ce_sync_save_new(f);
		if ( er < E_OK && er != E_ABORT ) {
			char	s[128];

			if ( er == E_LIMIT ) snprintf(s, sizeof(s), "ディスクの空きが足りないため、新たな実身に保存できませんでした");
			else snprintf(s, sizeof(s), "新たな実身に保存できませんでした (%d)", (int)er);
			ce_warn((CONST char *)f->name, s);
		}
		ce_draw();
		return;
	}
	if ( is_code(sel, "undo") ) {
		(void)ce_edit_undo(f, FALSE);
	} else if ( is_code(sel, "redo") ) {
		(void)ce_edit_undo(f, TRUE);
	} else if ( is_code(sel, "copy") ) {
		er = ce_edit_copy(f, FALSE);
	} else if ( is_code(sel, "cut") ) {
		er = ce_edit_copy(f, TRUE);
	} else if ( is_code(sel, "paste") ) {
		er = ce_edit_paste(f, FALSE);
	} else if ( is_code(sel, "moveback") ) {
		er = ce_edit_paste(f, TRUE);
	} else if ( is_code(sel, "selectall") ) {
		ce_edit_selall(f);
	} else {
		return;
	}
	DLOG(APP, "codeedit: %s %d lines %d dirty %d\n", (char *)sel->code, (int)er, f->n, (int)ce_edit_dirty(f));
	fflush(stdout);
	ce_text_changed(f);
}

EXPORT void ce_menu( CONST T_OBNTM *m, ID kw, BOOL *p_done )
{
	T_MNSEL	sel;
	ID	mid;

	if ( menu_make(&mid) < E_OK ) return;
	if ( mn_pop_men(mid, kw, m->x, m->y, m->when, &sel) >= E_OK ) command(&sel, p_done);
	(void)mn_del_men(mid);
}

/*
 * Ctrl with a letter: the item of the menu the letter stands by
 * (the key="..." of its definition). TRUE when there was one. An item
 * that is grey does nothing chosen this way either: command looks at
 * the same things menu_make does.
 */
LOCAL BOOL menu_key( CONST T_OBNTM *m, BOOL *p_done )
{
	static CONST struct {
		UB		letter;
		CONST char	*code;
	} keys[] = {
		{ 'E', "close" }, { 'S', "save" }, { 'C', "copy" }, { 'V', "paste" },
		{ 'X', "cut" }, { 'Z', "moveback" }, { 'A', "selectall" }, { 'F', "find" },
		{ 'G', "goto" },
	};
	UINT	cmd = wm_key_cmd(m->code);
	T_MNSEL	sel;
	INT	i;

	if ( !CE_CTRL(m) || cmd < KEY_A || cmd > KEY_Z ) return FALSE;
	for ( i = 0; i < (INT)( sizeof(keys) / sizeof(keys[0]) ); i++ ) {
		if ( keys[i].letter == (UB)( 'A' + ( cmd - KEY_A ) ) ) {
			memset(&sel, 0, sizeof(sel));
			snprintf((char *)sel.code, sizeof(sel.code), "%s", keys[i].code);
			command(&sel, p_done);
			return TRUE;
		}
	}
	return FALSE;
}

/* ---------------------------------------------------------------- what it was started on */

LOCAL BOOL is_file( CONST TS_UUID *u )
{
	SZ	asz = 0;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);
	BOOL	yes;

	if ( k <= 0 ) return FALSE;
	yes = (BOOL)( ob_get_atv(k, (CONST UB *)"tessronos.file", NULL, 0, &asz) >= E_OK );
	ob_cls_obj(k);
	return yes;
}

LOCAL BOOL zero( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) if ( u->b[i] != 0 ) return FALSE;
	return TRUE;
}

/* The place, and the file to open first (zero none) and the box its link is in (zero not known) */
LOCAL void started_on( TS_UUID *p_first, TS_UUID *p_box )
{
	UB		arg[sizeof(T_PRCOPEN) + 256];
	T_PRCOPEN	*po = (T_PRCOPEN *)arg;
	SZ		n = ts_get_arg(arg, sizeof(arg));

	memset(p_first, 0, sizeof(*p_first));
	memset(p_box, 0, sizeof(*p_box));
	if ( n >= (SZ)sizeof(TS_UUID) && !zero(&po->target) ) {
		if ( is_file(&po->target) ) {
			*p_first = po->target;
			if ( n >= (SZ)sizeof(T_PRCOPEN) && !zero(&po->parent) ) {
				ce_place = po->parent;
				*p_box = po->parent;
				return;
			}
		} else {
			ce_place = po->target;
			return;
		}
	}
	if ( ob_fnd_sys(SYSROLE_ROOT, SYSDEF_ROOT, &ce_place) < E_OK ) (void)ui_uuid(SYSDEF_ROOT, &ce_place);
}

/* ---------------------------------------------------------------- the window */

LOCAL ER win_open( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	char	json[256], ps[40];
	UB	*pname = ce_name(&ce_place);
	char	*title;
	SZ	tl;

	(void)ts_uuid_to_str(&ce_place, ps, sizeof(ps));
	snprintf(json, sizeof(json), "{\"rect\":[%d,%d,%d,%d],\"attr\":%d,\"shows\":\"%s\",\"icon\":\"%s\"}",
		 WIN_X, WIN_Y, WIN_X + WIN_W, WIN_Y + WIN_H, WIN_ATTR, ps, SYSDEF_PROG_CODEEDIT);
	tl = strlen((char *)pname) + 32;
	title = (char *)malloc((size_t)tl);
	if ( title == NULL ) abort();
	snprintf(title, (size_t)tl, "%s - コード編集", (char *)pname);
	free(pname);

	memset(&ce_win, 0, sizeof(ce_win));
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)title;
	c.json = (CONST UB *)json;
	c.jsonsz = (INT)strlen(json);
	if ( ob_cre_obj(&c, &ce_win.win) < E_OK ) {
		free(title);
		return E_OBJ;
	}
	free(title);
	ce_win.kw = ob_opn_obj(&ce_win.win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	ce_win.gid = ( ce_win.kw > 0 ) ? wm_obj_gid(ce_win.kw) : E_ID;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	ce_win.port = ( ob_cre_obj(&c, &ce_win.ch) >= E_OK )
		? ob_opn_obj(&ce_win.ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) : E_NOEXS;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY
		   | OB_E_REDRAW | OB_E_DELETE | OB_E_WHEEL | OB_E_SCROLL;
	req.id = CE_ID_MAIN;
	if ( ce_win.kw <= 0 || ce_win.gid < 0 || ce_win.port <= 0
	  || ob_ntf_evt(ce_win.kw, OB_REC_ANY, &req, ce_win.port) <= 0 ) {
		return E_OBJ;
	}
	work_size();
	return E_OK;
}

LOCAL void win_close( void )
{
	if ( ce_has_strip ) ui_strip_close(&ce_strip);
	ce_has_strip = FALSE;
	if ( ce_win.port > 0 ) {
		ob_cls_obj(ce_win.port);
		(void)ob_del_obj(&ce_win.ch);
	}
	if ( ce_win.kw > 0 ) ob_cls_obj(ce_win.kw);
	(void)ob_del_obj(&ce_win.win);
	ce_win.port = ce_win.kw = 0;
}

/* The window's size or place changed: the terminal follows, all is drawn again */
LOCAL void resized( void )
{
	work_size();
	ce_term_place();
	ce_draw();
}

/* ---------------------------------------------------------------- notices of the main window */

LOCAL UD	last_press = 0;
LOCAL INT	last_x = -1, last_y = -1;
LOCAL BOOL	took_twice = FALSE;
LOCAL BOOL	in_tree = TRUE;		/* the keys work the tree, not the text: the last press was there */

LOCAL void main_event( CONST T_OBNTM *m, BOOL *p_done )
{
	switch ( m->event ) {
	case OB_E_CLOSE:
		if ( may_quit() ) *p_done = TRUE;
		break;
	case OB_E_DELETE:
		*p_done = TRUE;
		break;
	case OB_E_PRESS:
		if ( m->recno == OB_WR_CAND ) {
			ce_text_pick((INT)m->code);
			break;
		}
		if ( m->code == 1 ) {
			ce_menu(m, ce_win.kw, p_done);
			break;
		}
		in_tree = (BOOL)( m->x < ce_tree_w );
		if ( in_tree ) {
			ce_tree_press(m);
		} else {
			ce_text_press(m);
		}
		/* a press that made a double press is no first press of another */
		last_press = took_twice ? 0 : m->when;
		took_twice = FALSE;
		last_x = m->x;
		last_y = m->y;
		break;
	case OB_E_KEY:
		/* Ctrl with a letter chooses from the menu (Ctrl+E 閉じる, Ctrl+S 保存, ...) */
		if ( menu_key(m, p_done) ) break;
		if ( in_tree ) {
			ce_tree_key(m->code);
		} else {
			ce_text_key(m);
		}
		break;
	case OB_E_MOVE:
		ce_text_drag(m);
		break;
	case OB_E_RELEASE:
		ce_text_release();
		break;
	case OB_E_WHEEL:
		if ( m->code != HID_WHEEL_V ) break;
		if ( m->x < ce_tree_w ) {
			ce_tree_top -= m->dz * 3;
			if ( ce_tree_top > ce_nrows - 1 ) ce_tree_top = ce_nrows - 1;
			if ( ce_tree_top < 0 ) ce_tree_top = 0;
			ce_draw();
		} else {
			ce_text_wheel(m->dz);
		}
		break;
	case OB_E_SCROLL:
		if ( m->code == OB_BAR_L ) {
			ce_tree_top = m->x;
			ce_draw();
		} else {
			ce_text_scroll((INT)m->code, m->x);
		}
		break;
	case OB_E_REDRAW:
		resized();
		break;
	default:
		break;
	}
}

/* Whether the press m is the second of a double press: near the first, soon after it */
EXPORT BOOL ce_twice( CONST T_OBNTM *m )
{
	INT	dx = m->x - last_x, dy = m->y - last_y;

	took_twice = (BOOL)( last_press != 0 && m->when - last_press < DBL_NS
			     && dx > -4 && dx < 4 && dy > -4 && dy < 4 );
	return took_twice;
}

/* ---------------------------------------------------------------- the start and the round */

int main( void )
{
	T_OBNTM	m;
	SZ	asz = 0;
	BOOL	done = FALSE;
	TS_UUID	first, box;
	INT	num;

	started_on(&first, &box);
	if ( win_open() < E_OK ) {
		ce_say("codeedit: no window\n");
		win_close();
		return 1;
	}
	if ( ui_strip(&ce_strip, SYSDEF_BOX_CODEEDIT, 1, ce_win.kw, ce_win.port, ce_tree_w + 1, 0) >= E_OK ) {
		ce_has_strip = TRUE;
	} else {
		ce_say("codeedit: no strip\n");
	}
	ce_sync_start();
	(void)ce_tree_load();
	if ( !zero(&first) ) (void)ce_text_open(&first, zero(&box) ? NULL : &box);
	ce_tags();
	ce_draw();
	if ( !ce_term_open() ) ce_say("codeedit: no terminal\n");
	{
		char	ps[40];

		(void)ts_uuid_to_str(&ce_place, ps, sizeof(ps));
		DLOG(APP, "codeedit: opened %s rows %d\n", ps, ce_nrows);
		fflush(stdout);
	}

	while ( !done ) {
		for ( TMO tmo = ce_term_more() ? TMO_POL : TMO_FEVR;
		      !done && ob_rea_tmo(ce_win.port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK; tmo = TMO_POL ) {
			if ( ce_find_mine(&m) ) {
				/* the window of 検索/置換: its notices have the id the strip's have, and its window's UUID */
				ce_find_event(&m);
			} else if ( ce_has_strip && m.id == CE_ID_STRIP ) {
				/* a part of the strip: its notices come with the id ui_strip asked them with */
				if ( ui_event(&ce_strip, &m, &num) == UI_EV_SHEET ) ce_text_show(num - 1);
			} else if ( m.id == CE_ID_MAIN ) {
				main_event(&m, &done);
			} else if ( m.id == CE_ID_FILE ) {
				ce_sync_event(&m);
			} else if ( m.id == CE_ID_TOLD ) {
				ce_sync_told();
			} else if ( ce_term_mine(&m) ) {
				ce_term_event(&m, &done);
			}
		}
		if ( done ) break;
		if ( ce_term_pump() ) ce_term_draw(FALSE);
		ce_term_poll();
	}
	ce_find_close();
	ce_term_close();
	ce_text_ime_end();
	ce_sync_end();
	ce_text_free();
	ce_tree_free();
	win_close();
	ce_say("codeedit: closed\n");
	return 0;
}
