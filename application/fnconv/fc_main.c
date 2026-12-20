/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fc_main.c
 *	文字種の変換: a program that offers two functions of 〈機能〉 to the
 *	windows of other programs (docs/design/11-desktop.md 11.34.4).
 *
 *	  全角英数を半角に (zen2han)	in a document or a sheet, the full-width
 *					letters and digits of what is selected
 *					made half-width, asked of 基本文章編集 or
 *					基本表計算 through its queue (取消 takes
 *					it back)
 *	  文字数を数える (count)	the characters of the content, told in
 *					a panel over the window
 *
 *	What each works on is the call's (TV_FUNC.target): the letters
 *	selected, a link among them left as it is by the change and counted
 *	by its name; the whole content when nothing is selected; or, when
 *	links alone are selected, the real objects they point at, through
 *	the keys the desktop gave (fc_convert_objs, fc_count_obj), each
 *	object's count listed in panel 2.
 *
 *	The desktop starts it for each call with a T_DTFUNC (its metadata
 *	does not say "once"). It takes the call (tf_take, tf_open), does it
 *	and ends it (tf_end), and ends itself. The change is done by a work
 *	of its own (tw_start), so that its panel of how far it has come,
 *	over the window worked on (tw_panel_sub), answers 中止 while it goes
 *	on. The window closing meanwhile stops it.
 *
 *	It has no window of its own: its channel is a queue it makes itself,
 *	which the window's notices, the work's and its panels' come to.
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <tk/syscall.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/ui.h>
#include <ts/tvwork.h>
#include <ts/tvfunc.h>
#include "fc.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

/* 文字種の変換のデータボックス: its panels */
#define FC_BOX		"01a0d8c4-5b62-7c71-8d82-9fab0c1d5b62"
#define PN_COUNT	1		/* 文字数: label 1, 了解 101 */
#define PN_WORK		7		/* how far it has come and 中止 (TW_P_*) */
#define P_COUNT_TEXT	1
#define P_COUNT_OK	101

static UI	g_u;			/* the data box and the channel: no window */
static ID	g_port;
static TV_FUNC	g_f;

#define PN_OBJS		2		/* 文字数 of objects: label 1 the total, list 2 each, 了解 101 */
#define P_OBJS_LIST	2

typedef struct {
	TV_WORK		*w;
	TV_FUNC		*f;
	INT		changed;
	INT		each[DT_FN_OBJS_MAX];	/* OB_FN_T_OBJS: what each object had changed, -1 passed over */
} FC_JOB;

/* The name of object i of the call */
static void obj_name( INT i, char *buf, INT max )
{
	SZ	asz = 0;

	buf[0] = 0;
	if ( ob_ref_nam(&g_f.obj[i].obj, (UB *)buf, max - 1, &asz) < E_OK ) asz = 0;
	if ( asz >= max ) asz = max - 1;
	buf[asz] = 0;
}

static void note( CONST char *s )
{
	char	line[160];

	snprintf(line, sizeof(line), "fnconv: %s\n", s);
	DLOG(APP, (CONST UB *)line);
}

/* How far the change has come: on the panel and in the call's record */
static BOOL stepped( void *arg, INT done, INT total )
{
	FC_JOB	*j = (FC_JOB *)arg;

	tf_step(j->f, done, total);
	return tw_go(j->w, done, total);
}

static ER work( TV_WORK *w, void *arg )
{
	FC_JOB	*j = (FC_JOB *)arg;

	j->w = w;
	tw_step(w, "全角英数を半角にしています");
	if ( j->f->target == OB_FN_T_OBJS ) {
		return fc_convert_objs(j->f, stepped, j, &j->changed, j->each);
	}
	return fc_convert(j->f->rd, j->f->rq, stepped, j, &j->changed);
}

/* 全角英数を半角に, its work waited for while the channel is read */
static ER zen2han( void )
{
	static TV_WORK	w;
	static FC_JOB	j;
	T_OBNTM		m;
	char		s[96];
	ER		er;

	memset(&j, 0, sizeof(j));
	j.f = &g_f;
	j.w = &w;
	er = tw_start(&w, g_port, work, &j);
	if ( er < E_OK ) {
		return er;
	}
	tw_panel_sub(&w, &g_u, PN_WORK, &g_f.win);
	for ( ;; ) {
		if ( ui_wait(&g_u, &m, TMO_FEVR) < E_OK ) {
			er = tw_wait(&w);
			break;
		}
		if ( tf_event(&g_f, &m) == TF_GONE ) {
			note("the window closed: stopped");
			tw_stop(&w);
			continue;
		}
		if ( tw_event(&w, &m) == TW_ENDED ) {
			er = w.er;
			break;
		}
	}
	if ( g_f.target == OB_FN_T_OBJS ) {
		INT	i;
		char	name[96], line[160];

		for ( i = 0; i < g_f.nobj; i++ ) {
			obj_name(i, name, (INT)sizeof(name));
			snprintf(line, sizeof(line), "zen2han %s: %d", name, j.each[i]);
			note(line);
		}
	}
	snprintf(s, sizeof(s), "zen2han: %d changed (%d)", j.changed, (INT)er);
	note(s);
	return er;
}

/*
 * 文字数を数える of the real objects of the call: each counted whole, in
 * the list of panel 2 with the total above it. Those that could not be
 * read are left out. The lines of the list ("name<tab>count") in
 * *p_names, *p_n of them; the total.
 */
static INT count_objs( char ***p_names, INT *p_n )
{
	static char	*names[DT_FN_OBJS_MAX];
	static char	lines[DT_FN_OBJS_MAX][128];
	char		name[96], s[160];
	INT		i, c, total = 0, n = 0;

	for ( i = 0; i < g_f.nobj && i < DT_FN_OBJS_MAX; i++ ) {
		c = fc_count_obj(&g_f, i);
		obj_name(i, name, (INT)sizeof(name));
		snprintf(s, sizeof(s), "count %s: %d", name, c);
		note(s);
		if ( c < 0 ) continue;
		snprintf(lines[n], sizeof(lines[n]), "%s\t%d", name, c);
		names[n] = lines[n];
		n++;
		total += c;
	}
	*p_names = names;
	*p_n = n;
	return total;
}

/* 文字数を数える: told in a panel over the window, until 了解 */
static ER count( void )
{
	UI	q;
	T_OBNTM	m;
	char	s[96], **names = NULL;
	INT	n, num = 0, ev, nn = 0;

	if ( g_f.target == OB_FN_T_OBJS ) {
		n = count_objs(&names, &nn);
	} else if ( g_f.target == OB_FN_T_RANGE ) {
		n = fc_count_sel(g_f.rd);
	} else {
		n = fc_count_all(g_f.rd);
	}
	snprintf(s, sizeof(s), "count: %d", n);
	note(s);
	if ( n < 0 ) {
		return (ER)n;
	}
	ui_sub(&g_f.win);
	if ( ui_dlg_open(&g_u, ( names != NULL ) ? PN_OBJS : PN_COUNT, &q) < E_OK ) {
		ui_sub(NULL);
		return E_OK;			/* counted; the console says how many */
	}
	if ( names != NULL ) {
		snprintf(s, sizeof(s), "%d個の実身の文字数：%d", nn, n);
		(void)ui_names(&q, P_OBJS_LIST, (CONST char *const *)names, nn);
	} else {
		snprintf(s, sizeof(s), "文字数：%d", n);
	}
	ui_set_text(&q, P_COUNT_TEXT, s);
	for ( ;; ) {
		if ( ui_wait(&g_u, &m, TMO_FEVR) < E_OK ) break;
		if ( tf_event(&g_f, &m) == TF_GONE ) break;
		ev = ui_dlg_take(&q, &m, &num);
		if ( ev == UI_EV_CLOSE || ( ev == UI_EV_BUTTON && num == P_COUNT_OK ) ) break;
	}
	ui_dlg_close(&q);
	return E_OK;
}

int main( void )
{
	T_DTFUNC	a;
	T_OBCRE		c;
	char		s[96];
	SZ		an;
	ER		er;

	memset(&a, 0, sizeof(a));
	an = ts_get_arg(&a, sizeof(a));
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.sub = OB_S_QUEUE;		/* the notices and the panels' events come as messages */
	if ( ob_cre_key(&c, OB_OP_R | OB_OP_W, &g_port, NULL) < E_OK ) {
		note("no channel");
		return 1;
	}
	memset(&g_u, 0, sizeof(g_u));
	(void)ui_uuid(FC_BOX, &g_u.box);
	g_u.port = g_port;
	if ( tf_take(&g_f, &a, an, NULL, g_port, FALSE) < E_OK ) {
		note("started without a call");
		return 1;
	}
	er = tf_open(&g_f, g_port);
	snprintf(s, sizeof(s), "call %d %s taken (%d)", g_f.call, (CONST char *)g_f.code, (INT)er);
	note(s);
	snprintf(s, sizeof(s), "call %d on %s, %d objects", g_f.call,
		 ( g_f.target == OB_FN_T_OBJS ) ? "objects" : ( g_f.target == OB_FN_T_RANGE ) ? "range" : "whole", g_f.nobj);
	note(s);
	if ( er >= E_OK ) {
		if ( strcmp((CONST char *)g_f.code, FC_CODE_ZEN2HAN) == 0 ) er = zen2han();
		else if ( strcmp((CONST char *)g_f.code, FC_CODE_COUNT) == 0 ) er = count();
		else er = E_NOSPT;
	}
	tf_end(&g_f, er);
	snprintf(s, sizeof(s), "call %d ended (%d)", g_f.call, (INT)er);
	note(s);
	return 0;
}
