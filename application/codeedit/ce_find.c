/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_find.c
 *	コード編集: 検索/置換 and 行へ移動 (design 11.36.8)
 *
 *	検索/置換 is panel 7 of the data box in a window of its own,
 *	subordinate to the main window (ui_sub), whose notices come to the
 *	main window's channel (ui_open_on): it stays up while the person
 *	goes on editing. The words looked for are matched within a line, as
 *	bytes, with the case of ASCII letters told apart or not, and as a
 *	whole word or not (a word: ASCII letters, figures and '_'). What is
 *	found becomes the selection, and the view moves to it. 次へ looks on
 *	from the selection's end, 前へ back from its start, and either goes
 *	round past the file's end. 置換 replaces the selection when it is
 *	what is looked for, then finds the next; すべて置換 replaces every
 *	one in the file as one step that 取消 takes back whole. What came of
 *	it is written on the panel (part 14).
 *
 *	行へ移動 is panel 8, asked over the main window: the line's number,
 *	and the caret goes to the start of that line.
 */

#include "ce.h"
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define P_FIND		11
#define P_REPL		12
#define P_CASE		13
#define P_SAID		14
#define P_WORD		15
#define B_NEXT		101
#define B_PREV		102
#define B_REPL		103
#define B_ALL		104
#define B_CLOSE		105

#define G_LINE		11
#define G_OF		12
#define G_GO		102

LOCAL UI	fu;			/* the window of 検索/置換 */
LOCAL BOOL	fu_open = FALSE;

EXPORT BOOL ce_find_shown( void )
{
	return fu_open;
}

EXPORT BOOL ce_find_mine( CONST T_OBNTM *m )
{
	return (BOOL)( fu_open && ui_mine(&fu, m) );
}

EXPORT void ce_find_close( void )
{
	if ( fu_open ) ui_close(&fu);
	fu_open = FALSE;
}

LOCAL void said( CONST char *s )
{
	ui_set_text(&fu, P_SAID, ( s != NULL && s[0] != 0 ) ? s : " ");
}

EXPORT void ce_find_open( void )
{
	static UI	with;
	CEFILE		*f = ( ce_cur >= 0 ) ? &ce_files[ce_cur] : NULL;
	INT		x, y, y0, x0, y1, x1;

	if ( fu_open ) {
		ce_find_close();
		ce_say("codeedit: find off\n");
		return;
	}
	/* at the right of the main window, below its title, within the screen */
	x = ce_win.pos.wright - 460;
	y = ce_win.pos.wtop + 40;
	if ( x < 0 ) x = 0;
	if ( y < 0 ) y = 0;
	memset(&with, 0, sizeof(with));
	with.port = ce_win.port;
	ui_sub(&ce_win.win);
	ui_icon(SYSDEF_PROG_CODEEDIT);
	if ( ui_open_on(&fu, &with, SYSDEF_BOX_CODEEDIT, CE_PN_FIND, x, y) < E_OK ) {
		ui_sub(NULL);
		ce_say("codeedit: no find panel\n");
		return;
	}
	ui_sub(NULL);
	fu_open = TRUE;
	/* the selection within a line is what is looked for at first */
	if ( f != NULL && ce_sel_range(f, &y0, &x0, &y1, &x1) && y0 == y1 && x1 - x0 < 200 ) {
		char	w[201];

		memcpy(w, f->line[y0].s + x0, (size_t)( x1 - x0 ));
		w[x1 - x0] = 0;
		ui_set_text(&fu, P_FIND, w);
	}
	ui_focus(&fu, P_FIND);
	ce_say("codeedit: find on\n");
}

/* ---------------------------------------------------------------- matching */

typedef struct {
	UB	*w;			/* looked for */
	INT	n;
	BOOL	cs;			/* the case of ASCII letters told apart */
	BOOL	word;			/* a whole word only */
} PAT;

LOCAL BOOL word_byte( UB c )
{
	return (BOOL)( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' );
}

LOCAL UB fold( UB c )
{
	return ( c >= 'A' && c <= 'Z' ) ? (UB)( c + 0x20 ) : c;
}

/* Whether what is looked for stands at byte x of line l */
LOCAL BOOL match_at( CONST PAT *p, CONST CELINE *l, INT x )
{
	INT	i;

	if ( x < 0 || x + p->n > l->len ) return FALSE;
	if ( p->cs ) {
		if ( memcmp(l->s + x, p->w, (size_t)p->n) != 0 ) return FALSE;
	} else {
		for ( i = 0; i < p->n; i++ ) if ( fold(l->s[x + i]) != fold(p->w[i]) ) return FALSE;
	}
	if ( p->word ) {
		if ( x > 0 && word_byte(l->s[x - 1]) ) return FALSE;
		if ( x + p->n < l->len && word_byte(l->s[x + p->n]) ) return FALSE;
	}
	/* never from the middle of a letter */
	return (BOOL)( x == 0 || ( l->s[x] & 0xC0 ) != 0x80 );
}

/* The first match on line l at or after byte from, -1 none */
LOCAL INT next_on( CONST PAT *p, CONST CELINE *l, INT from )
{
	INT	x;

	for ( x = from; x + p->n <= l->len; x++ ) if ( match_at(p, l, x) ) return x;
	return -1;
}

/* The last match on line l starting before byte before, -1 none */
LOCAL INT prev_on( CONST PAT *p, CONST CELINE *l, INT before )
{
	INT	x = ( before > l->len - p->n + 1 ) ? l->len - p->n + 1 : before;

	for ( x--; x >= 0; x-- ) if ( match_at(p, l, x) ) return x;
	return -1;
}

/* What the panel says to look for: FALSE when nothing is written */
LOCAL BOOL pattern( PAT *p )
{
	p->w = (UB *)ui_text_all(&fu, P_FIND);
	if ( p->w == NULL || p->w[0] == 0 ) {
		free(p->w);
		p->w = NULL;
		said("検索する文字を入力してください。");
		return FALSE;
	}
	p->n = (INT)strlen((char *)p->w);
	p->cs = (BOOL)( ui_value(&fu, P_CASE) != 0 );
	p->word = (BOOL)( ui_value(&fu, P_WORD) != 0 );
	return TRUE;
}

/*
 * The next match from the caret (back: the one before the selection's
 * start), round past the file's end: the selection made of it. FALSE
 * when there is none.
 */
LOCAL BOOL find_one( CEFILE *f, CONST PAT *p, BOOL back )
{
	INT	y0, x0, y1, x1, y, x = -1, k;
	BOOL	round = FALSE;
	char	s[80];

	if ( !ce_sel_range(f, &y0, &x0, &y1, &x1) ) {
		y0 = y1 = f->cy;
		x0 = x1 = f->cx;
	}
	if ( !back ) {
		for ( k = 0, y = y1; k <= f->n; k++, y++ ) {
			if ( y >= f->n ) {
				y = 0;
				round = TRUE;
			}
			x = next_on(p, &f->line[y], ( k == 0 ) ? x1 : 0);
			if ( x >= 0 ) break;
		}
	} else {
		for ( k = 0, y = y0; k <= f->n; k++, y-- ) {
			if ( y < 0 ) {
				y = f->n - 1;
				round = TRUE;
			}
			x = prev_on(p, &f->line[y], ( k == 0 ) ? x0 : f->line[y].len + 1);
			if ( x >= 0 ) break;
		}
	}
	if ( x < 0 ) {
		said("見つかりません。");
		DLOG(APP, "codeedit: not found %s\n", (char *)p->w);
		fflush(stdout);
		return FALSE;
	}
	ce_edit_break(f);
	f->ay = f->cy = y;
	f->ax = x;
	f->cx = x + p->n;
	f->sel = TRUE;
	snprintf(s, sizeof(s), "%d行目%s", y + 1, round ? ( back ? "(末尾から)" : "(先頭から)" ) : "");
	said(s);
	DLOG(APP, "codeedit: found %d.%d%s\n", y + 1, x, round ? " round" : "");
	fflush(stdout);
	ce_text_follow(f);
	ce_draw();
	return TRUE;
}

/* 置換: the selection, when it is what is looked for, replaced; then the next found */
LOCAL void replace_one( CEFILE *f, CONST PAT *p )
{
	INT	y0, x0, y1, x1;
	char	*r = ui_text_all(&fu, P_REPL);

	if ( r == NULL ) return;
	if ( ce_sel_range(f, &y0, &x0, &y1, &x1) && y0 == y1 && x1 - x0 == p->n && match_at(p, &f->line[y0], x0) ) {
		ce_edit_replace(f, y0, x0, x1, (CONST UB *)r, (INT)strlen(r), FALSE);
		DLOG(APP, "codeedit: replaced %d.%d\n", y0 + 1, x0);
		fflush(stdout);
		ce_text_changed(f);
	}
	free(r);
	(void)find_one(f, p, FALSE);
}

/* すべて置換: every one in the file, one step to take back */
LOCAL void replace_all( CEFILE *f, CONST PAT *p )
{
	char	*r = ui_text_all(&fu, P_REPL), s[64];
	INT	rn, y, x, count = 0;

	if ( r == NULL ) return;
	rn = (INT)strlen(r);
	for ( y = 0; y < f->n; y++ ) {
		for ( x = next_on(p, &f->line[y], 0); x >= 0; x = next_on(p, &f->line[y], x + rn) ) {
			ce_edit_replace(f, y, x, x + p->n, (CONST UB *)r, rn, (BOOL)( count > 0 ));
			count++;
		}
	}
	free(r);
	snprintf(s, sizeof(s), ( count > 0 ) ? "%d件を置換しました。" : "見つかりません。", count);
	said(s);
	DLOG(APP, "codeedit: replaced all %d lines %d dirty %d\n", count, f->n, (int)ce_edit_dirty(f));
	fflush(stdout);
	ce_text_changed(f);
}

EXPORT void ce_find_event( CONST T_OBNTM *m )
{
	CEFILE	*f = ( ce_cur >= 0 ) ? &ce_files[ce_cur] : NULL;
	INT	num = 0, ev = ui_event(&fu, m, &num);
	PAT	p;

	if ( ev == UI_EV_CLOSE || ( ev == UI_EV_BUTTON && num == B_CLOSE ) ) {
		ce_find_close();
		ce_say("codeedit: find off\n");
		return;
	}
	if ( ev != UI_EV_BUTTON || f == NULL ) return;
	ce_text_commit();
	if ( !pattern(&p) ) return;
	if ( f->ro && ( num == B_REPL || num == B_ALL ) ) {
		said("読み取り専用のファイルです。");
	} else if ( num == B_NEXT || num == B_PREV ) {
		(void)find_one(f, &p, (BOOL)( num == B_PREV ));
	} else if ( num == B_REPL ) {
		replace_one(f, &p);
	} else if ( num == B_ALL ) {
		replace_all(f, &p);
	}
	free(p.w);
}

/* ---------------------------------------------------------------- 行へ移動 */

EXPORT void ce_goto_line( void )
{
	CEFILE	*f = ( ce_cur >= 0 ) ? &ce_files[ce_cur] : NULL;
	UI	q;
	T_OBNTM	m;
	SZ	asz = 0;
	INT	v, num = 0, ev, a = 0;
	char	s[32];

	if ( f == NULL || ui_dlg_open(ce_asker(), CE_PN_GOTO, &q) < E_OK ) return;
	v = f->cy + 1;
	ui_set_fields(&q, G_LINE, &v, 1);
	snprintf(s, sizeof(s), "/ %d", f->n);
	ui_set_text(&q, G_OF, s);
	ui_focus(&q, G_LINE);
	ce_say("codeedit: goto panel\n");
	while ( a == 0 && ob_rea_tmo(ce_win.port, 0, 0, &m, sizeof(m), &asz, TMO_FEVR) >= E_OK ) {
		ev = ui_dlg_take(&q, &m, &num);
		if ( ev == UI_EV_BUTTON ) {
			a = num;
		} else if ( ev == UI_EV_CLOSE ) {
			a = -1;
		} else if ( ev == UI_EV_OTHER && m.id == CE_ID_MAIN && m.event == OB_E_REDRAW ) {
			ce_draw();
		}
	}
	if ( a == G_GO && ui_fields(&q, G_LINE, &v, 1) >= 0 ) {
		if ( v < 1 ) v = 1;
		if ( v > f->n ) v = f->n;
		ce_edit_break(f);
		f->sel = FALSE;
		f->cy = f->ay = v - 1;
		f->cx = f->ax = 0;
		/* the line a third of the way down the view, with what leads to it above */
		f->top = f->cy - ce_text_rows() / 3;
		if ( f->top < 0 ) f->top = 0;
		DLOG(APP, "codeedit: went to %d\n", v);
		fflush(stdout);
	}
	ui_dlg_close(&q);
	ce_text_follow(f);
	ce_draw();
}
