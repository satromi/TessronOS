/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtnotify.c
 *	通知: notices processes show the person (DT_RQ_NOTIFY,
 *	docs/design/11-desktop.md 11.28)
 *
 *	Each notice is a small window of the desktop's (DTOWN) standing at
 *	the screen's top right, under those shown before it, which never
 *	takes the keys from the window that has them (WM_ATTR_NOFOCUS). Its
 *	band says where it comes from; its work area is a panel: the title,
 *	what it says in up to three lines, the process's own buttons, and
 *	〈開く〉 and 〈閉じる〉 (the safe one, framed thick). Its menu holds
 *	閉じる, 開く and the tail every window has.
 *
 *	What comes of it is answered to the process at the reply channel of
 *	its request, with the request's seq: a press of 〈開く〉 or of one of
 *	its buttons, 閉じる (its button, its frame, its menu), or its going
 *	by itself after DT_NOTE_MS unless it was asked to stay. A notice the
 *	process takes back (DT_F_NOTE_CLOSE) goes with nothing answered, and
 *	one shown again under the same number takes the place of the old.
 *	A process's notice goes with nothing answered when the process has
 *	ended, so that one asked to stay is not left up by a process that
 *	ended without taking it back (looked at every NT_LOOK_MS). When one
 *	goes, those under it move up.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/hid.h>
#include <ts/mn.h>
#include <ts/fn.h>
#include <ts/kinsoku.h>
#include <ts/dtreq.h>
#include <ts/sysdef.h>
#include <ts/uuid.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/tad.h>
#include <ts/sysnote.h>
#include <ts/bytes.h>
#include "desktop.h"
#include <ts/dlog.h>

#define NT_LOOK_MS	1000		/* how often a notice's process is looked at */
#define NT_W		340		/* the work area's width */
#define NT_LINE_H	20
#define NT_FH		16		/* the letters of the labels (PD_FH) */
#define NT_EDGE		12		/* from the screen's right and between notices */
#define NT_TOP		40		/* the first one's top */
#define NT_BTN_W	76
#define NT_BTN_H	26

#define ANS_OPEN	( WM_ANS_ACT + 1 )
#define ANS_ACT1	( WM_ANS_ACT + 2 )
#define ANS_ACT2	( WM_ANS_ACT + 3 )
#define ANS_CLOSE	( WM_ANS_ACT + 4 )

typedef struct {
	TS_UUID	reply;			/* where what comes of it is answered */
	UINT	seq;
	INT	id;			/* the process's number for it */
	SZ	anssz;			/* the size of the answers, the form it asked in */
	/* what it says, as long as it is (Kmalloc, "" none): the panel shows what it holds */
	UB	*src;
	UB	*title;
	UB	**line;			/* the lines laid out as they are shown, each whole (Kmalloc) */
	INT	nline, lroom;
	UB	*act[2];
	BOOL	stay;
	BOOL	answered;		/* what came of it was answered, or nothing is to be */
	UW	shown;			/* when it was shown, ms */
	ID	asker;			/* the process that asked for it, 0 the desktop's own */
	TS_UUID	asker_u;		/* and that process's own UUID, so that a pid used again is not taken for it */
	UW	looked;			/* when the process was last looked at, ms */
	ID	ses;			/* the session it is shown in (its window's, design 8.7.8) */
	BOOL	sys;			/* システムの知らせ: no process to answer; 〈開く〉 opens obj */
	BOOL	has_obj;
	TS_UUID	obj;
	INT	pid;			/* its panel */
	INT	h;			/* its work area's height */
	DTWIN	*d;
} NOTE;

LOCAL CONST DTOWN	nt_own;
LOCAL NOTE		**notes;		/* top to bottom, a table that grows */
LOCAL INT		nnote, noteroom;

LOCAL UW now_ms( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return (UW)t.lo;
}

/* The bytes of the UTF-8 letter that starts at s */
LOCAL INT letter_len( CONST UB *s )
{
	if ( s[0] < 0x80 ) return 1;
	if ( ( s[0] & 0xE0 ) == 0xC0 ) return 2;
	if ( ( s[0] & 0xF0 ) == 0xE0 ) return 3;
	return 4;
}

/* A line kept whole, the table of lines grown to take it: FALSE for no memory */
LOCAL BOOL line_add( NOTE *n, CONST UB *b, INT len )
{
	UB	*l;

	if ( n->nline >= n->lroom ) {
		INT	room = ( n->lroom > 0 ) ? n->lroom * 2 : 16;
		UB	**t = (UB **)Kmalloc(sizeof(UB *) * (SZ)room);

		if ( t == NULL ) {
			return FALSE;
		}
		if ( n->line != NULL ) {
			knl_memcpy(t, n->line, sizeof(UB *) * (SZ)n->nline);
			Kfree(n->line);
		}
		n->line = t;
		n->lroom = room;
	}
	l = (UB *)Kmalloc((SZ)len + 1);
	if ( l == NULL ) {
		return FALSE;
	}
	knl_memcpy(l, b, (SZ)len);
	l[len] = 0;
	n->line[n->nline++] = l;
	return TRUE;
}

LOCAL void lines_free( NOTE *n )
{
	INT	i;

	for ( i = 0; i < n->nline; i++ ) Kfree(n->line[i]);
	if ( n->line != NULL ) Kfree(n->line);
	n->line = NULL;
	n->nline = n->lroom = 0;
}

/*
 * What it says broken into lines as wide as the panel holds, at its line
 * feeds and where a line is full, as 禁則 lets it (kin_break). Every line
 * is kept: the panel shows what fits and scrolls the rest. E_NOMEM when
 * the lines cannot be kept.
 */
LOCAL ER wrap( NOTE *n, CONST UB *s, INT width )
{
	ID	fid = fn_system();
	UB	*b = (UB *)Kmalloc((SZ)knl_strlen((CONST char *)s) + 2);
	INT	k = 0;

	if ( b == NULL ) {
		return E_NOMEM;
	}
	if ( fid > 0 ) {
		(void)fn_set_size(fid, NT_FH);
	}
	lines_free(n);
	while ( *s != 0 ) {
		INT	l = ( *s == '\n' ) ? 1 : letter_len(s), i;
		BOOL	full;

		if ( *s == '\n' ) {
			if ( !line_add(n, b, k) ) goto nomem;
			k = 0;
			s++;
			continue;
		}
		for ( i = 0; i < l; i++ ) b[k + i] = s[i];
		b[k + l] = 0;
		full = ( fid > 0 && fn_width(fid, b) > width );
		if ( full && k > 0 ) {
			/* broken where 禁則 lets it: the letters after the break start the next line */
			INT	brk = kin_break(s - k, k);

			if ( !line_add(n, b, brk) ) goto nomem;
			s -= k - brk;
			while ( *s == ' ' ) s++;
			k = 0;
			continue;
		}
		k += l;
		s += l;
	}
	if ( k > 0 && !line_add(n, b, k) ) goto nomem;
	Kfree(b);
	return E_OK;
nomem:
	Kfree(b);
	lines_free(n);
	return E_NOMEM;
}

LOCAL T_WMPART *button( T_WMPANEL *def, INT num, UINT ans, INT x, INT y, CONST char *label, UW emph )
{
	T_WMPART	*pt = dt_pn_add(def, WM_PT_BUTTON | emph, num, x, y, NT_BTN_W, NT_BTN_H, label);

	if ( pt != NULL ) {
		pt->answer = ans;
	}
	return pt;
}

/* The panel: the title, the lines, the buttons along the foot */
LOCAL void build( NOTE *n )
{
	T_WMPANEL	*def;
	INT		y, x, i, rows;
	BOOL		scroll;
	T_DPRECT	m;

	if ( n->pid >= 0 ) {
		(void)wm_panel_close(n->pid);
		n->pid = -1;
	}
	/* as many lines as fit in half the screen; more are in a list that scrolls */
	wm_screen_main_rect(&m);
	rows = ( ( m.bottom - m.top ) / 2 - ( 8 + 24 + 10 + NT_BTN_H + 8 ) ) / NT_LINE_H;
	if ( rows < 3 ) rows = 3;
	scroll = (BOOL)( n->nline > rows );
	if ( !scroll ) rows = n->nline;
	n->h = 8 + 24 + NT_LINE_H * rows + ( scroll ? 4 : 0 ) + 10 + NT_BTN_H + 8;
	def = dt_pn_new(DT_PNL_NOTE, NT_W - 2 * DT_PN_IN, n->h - 2 * DT_PN_IN);
	if ( def == NULL ) {
		return;
	}
	def->kind = WM_PNL_BARE;
	def->r.left = 0;
	def->r.top = 0;
	def->r.right = NT_W;
	def->r.bottom = n->h;
	(void)dt_pn_add(def, WM_PT_LABEL, 0, 12, 8, NT_W - 24, 22, (CONST char *)n->title);
	y = 8 + 24;
	if ( scroll ) {
		T_WMPART	*ls = dt_pn_add(def, WM_PT_LIST, 3, 12, y, NT_W - 24, NT_LINE_H * rows + 4, NULL);
		INT		cnt = 0;

		for ( i = 0; ls != NULL && i < n->nline; i++ ) {
			if ( wm_part_name(ls, n->line[i]) < 0 ) break;
			cnt++;
		}
		if ( ls != NULL ) {
			ls->count = cnt;
			ls->top = 1;
		}
		y += NT_LINE_H * rows + 4;
	} else {
		for ( i = 0; i < n->nline; i++, y += NT_LINE_H ) {
			(void)dt_pn_add(def, WM_PT_LABEL, 0, 12, y, NT_W - 24, NT_LINE_H, (CONST char *)n->line[i]);
		}
	}
	y += 10;
	x = 12;
	for ( i = 0; i < 2; i++ ) {
		if ( n->act[i][0] != 0 ) {
			(void)button(def, 10 + i, ( i == 0 ) ? ANS_ACT1 : ANS_ACT2, x, y, (CONST char *)n->act[i], 0);
			x += NT_BTN_W + 6;
		}
	}
	(void)button(def, 1, ANS_OPEN, NT_W - 12 - 2 * NT_BTN_W - 6, y, "開く", 0);
	(void)button(def, 2, ANS_CLOSE, NT_W - 12 - NT_BTN_W, y, "閉じる", P_EMPHAS);
	n->pid = wm_panel_open(n->d->wid, def);
	wm_panel_free(def);
}

/*
 * The notices of session ses stood one under another from the screen's
 * top right: each session's apart, as only the active one's are shown
 */
LOCAL void stack_of( ID ses )
{
	INT		top, i, col = 0, first;
	T_WMWIN		w;
	T_DPRECT	m;

	wm_screen_main_rect(&m);	/* the main screen's top right, wherever it is in the view */
	first = top = m.top + NT_TOP;
	for ( i = 0; i < nnote; i++ ) {
		NOTE		*n = notes[i];
		T_DPRECT	o;
		INT		ow, oh;

		if ( n == NULL || n->d == NULL || n->ses != ses || wm_ref(n->d->wid, &w) < E_OK ) {
			continue;
		}
		/* the frame measured: the work area NT_W by the panel's height */
		ow = ( w.outer.right - w.outer.left ) + NT_W - ( w.work.right - w.work.left );
		oh = ( w.outer.bottom - w.outer.top ) + n->h - ( w.work.bottom - w.work.top );
		if ( top > first && top + oh > m.bottom - NT_EDGE ) {
			/* the column is full: the next notices stand in a column to its left */
			col += ow + NT_EDGE;
			top = first;
		}
		o.left = m.right - NT_EDGE - ow - col;
		o.top = top;
		o.right = o.left + ow;
		o.bottom = o.top + oh;
		if ( o.left != w.outer.left || o.top != w.outer.top || ow != w.outer.right - w.outer.left
		  || oh != w.outer.bottom - w.outer.top ) {
			(void)wm_move(n->d->wid, &o);
		}
		top = o.bottom + NT_EDGE;
	}
}

LOCAL void stack( void )
{
	INT	i, k;

	for ( i = 0; i < nnote; i++ ) {
		if ( notes[i] == NULL ) continue;
		for ( k = 0; k < i && ( notes[k] == NULL || notes[k]->ses != notes[i]->ses ); k++ ) ;
		if ( k == i ) {
			stack_of(notes[i]->ses);	/* the first of its session: that session's laid */
		}
	}
	wm_update();
}

/* What came of a notice, told to its process (once) */
LOCAL void answer( NOTE *n, UINT how, UINT which )
{
	T_DTANS	an;

	if ( n->answered ) {
		return;
	}
	n->answered = TRUE;
	if ( n->sys ) {
		DLOG(APP, (UB *)"system notice %d: %s\n", n->id,
			  ( how == DT_HOW_NOTE_CLICK ) ? "opened" : ( how == DT_HOW_NOTE_CLOSED ) ? "closed" : "gone");
		return;
	}
	knl_memset(&an, 0, sizeof(an));
	an.seq = n->seq;
	an.er = E_OK;
	an.how = how;
	an.flags = which;
	dt_answer(&n->reply, &an, n->anssz);
	DLOG(APP, (UB *)"notice %d: %s%s\n", n->id,
		  ( how == DT_HOW_NOTE_CLICK ) ? "pressed " : ( how == DT_HOW_NOTE_CLOSED ) ? "closed" : "gone",
		  ( how == DT_HOW_NOTE_CLICK ) ? ( which == 0 ? "開く" : (CONST char *)n->act[which - 1] ) : "");
}

LOCAL NOTE *note_of( DTWIN *d )
{
	return ( d != NULL ) ? (NOTE *)d->self : NULL;
}

/* 〈開く〉 of a system notice: the object it is about opened, in the notice's session */
LOCAL void sys_open( NOTE *n )
{
	T_VOBJ	v;
	ID	was;

	if ( !n->sys || !n->has_obj ) {
		return;
	}
	DLOG(APP, (UB *)"system notice %d: its object opened\n", n->id);
	was = knl_ses_work(n->ses);
	tad_vobj_init(&v);
	v.target = n->obj;
	v.recno = -1;
	v.frcol = v.chcol = v.tbcol = v.bgcol = TAD_COL_NONE;
	dt_open_vobj(NULL, &v);
	tad_vobj_clear(&v);
	(void)knl_ses_work(was);
}

LOCAL void nt_draw( DTWIN *d )
{
	NOTE	*n = note_of(d);

	if ( n == NULL ) {
		return;
	}
	dt_own_ground(d);
	if ( n->pid >= 0 ) {
		wm_panel_draw(n->pid);
	}
	wm_update();
}

LOCAL BOOL nt_input( DTWIN *d, CONST T_WMEV *ev )
{
	NOTE	*n = note_of(d);
	UINT	ans = WM_ANS_NONE;

	if ( n == NULL || n->pid < 0 ) {
		return FALSE;
	}
	if ( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_KEY_UP ) {
		return FALSE;
	}
	if ( ( ev->type == HID_EV_BTN_DOWN || ev->type == HID_EV_BTN_UP ) && ev->code != 0 ) {
		return TRUE;			/* the second button: the desktop's menu */
	}
	if ( wm_panel_event(n->pid, ev, &ans) < E_OK ) {
		return TRUE;
	}
	if ( ans == ANS_OPEN || ans == ANS_ACT1 || ans == ANS_ACT2 ) {
		answer(n, DT_HOW_NOTE_CLICK, ( ans == ANS_OPEN ) ? 0 : ( ans == ANS_ACT1 ) ? 1 : 2);
		if ( ans == ANS_OPEN ) sys_open(n);
		dt_close(d);
		return TRUE;
	}
	if ( ans == ANS_CLOSE || ans == WM_ANS_CANCEL ) {
		answer(n, DT_HOW_NOTE_CLOSED, 0);
		dt_close(d);
		return TRUE;
	}
	if ( ev->type != HID_EV_MOVE ) {
		wm_panel_draw(n->pid);
		wm_update();
	}
	return TRUE;
}

LOCAL void nt_menu_do( DTWIN *d, CONST T_MNSEL *sel )
{
	NOTE	*n = note_of(d);

	if ( n != NULL && mn_is(sel, "note.open") ) {
		answer(n, DT_HOW_NOTE_CLICK, 0);
		sys_open(n);
		dt_close(d);
	}
}

/* Whether the process that asked for notice n is still there: the same process, not ended */
LOCAL BOOL asker_lives( CONST NOTE *n )
{
	TS_UUID		u;
	T_PRCINFO	pi;

	if ( knl_prc_uuid(n->asker, &u, NULL) < E_OK || ts_uuid_cmp(&u, &n->asker_u) != 0 ) {
		return FALSE;
	}
	return (BOOL)( knl_prc_info(n->asker, &pi) >= E_OK && pi.state != PS_ZOMBIE );
}

/* A notice not asked to stay goes by itself after DT_NOTE_MS; one whose process ended goes */
LOCAL void nt_poll( DTWIN *d )
{
	NOTE	*n = note_of(d);

	if ( n != NULL && n->asker > 0 && (UW)( now_ms() - n->looked ) >= NT_LOOK_MS ) {
		n->looked = now_ms();
		if ( !asker_lives(n) ) {
			n->answered = TRUE;		/* nobody to answer */
			DLOG(APP, (UB *)"notice %d: its process ended\n", n->id);
			dt_close(d);
			return;
		}
	}
	if ( n != NULL && n->ses != OB_SES_SYSTEM && n->ses != knl_ses_front() ) {
		n->shown = now_ms();		/* kept while its session is not on the screen: its time counts from its return */
	}
	if ( n != NULL && !n->stay && (UW)( now_ms() - n->shown ) >= DT_NOTE_MS ) {
		answer(n, DT_HOW_NOTE_GONE, 0);
		dt_close(d);
	}
}

/* The window going: closed by the person unless something was answered already */
LOCAL void words_free( NOTE *n );

LOCAL void nt_close( DTWIN *d )
{
	NOTE	*n = note_of(d);
	INT	i, k;

	if ( n == NULL ) {
		return;
	}
	answer(n, DT_HOW_NOTE_CLOSED, 0);
	if ( n->pid >= 0 ) {
		(void)wm_panel_close(n->pid);
	}
	for ( i = 0, k = 0; i < nnote; i++ ) {
		if ( notes[i] != n ) {
			notes[k++] = notes[i];
		}
	}
	nnote = k;
	words_free(n);
	Kfree(n);
	d->self = NULL;
	stack();			/* those under it move up */
}

LOCAL CONST DTOWN	nt_own = {
	SYSDEF_MENU_NOTE,
	nt_draw,
	nt_input,
	NULL,
	NULL,
	nt_menu_do,
	NULL,
	nt_close,
	nt_poll,
	NULL
};

/* The notice of a process's number, shown now */
LOCAL NOTE *find( CONST TS_UUID *reply, INT id )
{
	INT	i;

	for ( i = 0; i < nnote; i++ ) {
		if ( notes[i] != NULL && notes[i]->id == id
		  && ts_uuid_cmp(&notes[i]->reply, reply) == 0 ) {
			return notes[i];
		}
	}
	return NULL;
}

/* A word of a notice kept whole (Kmalloc); NULL no memory */
LOCAL UB *word_dup( CONST UB *s, SZ len )
{
	UB	*w = (UB *)Kmalloc((size_t)( len + 1 ));

	if ( w != NULL ) {
		knl_memcpy(w, s, len);
		w[len] = 0;
	}
	return w;
}

LOCAL void words_free( NOTE *n )
{
	INT	i;

	if ( n->src != NULL ) Kfree(n->src);
	if ( n->title != NULL ) Kfree(n->title);
	for ( i = 0; i < 2; i++ ) {
		if ( n->act[i] != NULL ) Kfree(n->act[i]);
		n->act[i] = NULL;
	}
	n->src = n->title = NULL;
	lines_free(n);
}

LOCAL BOOL sys_req( CONST T_DTREQ *rq, ID asker, ID *p_sid );

/* What a request says, into a notice: E_NOMEM when its words cannot be kept */
LOCAL ER take( NOTE *n, CONST T_DTREQ *rq, ID asker )
{
	SZ		tl, sl, a0, a1;
	CONST UB	*t = dt_rq_word(rq, DT_TAIL_TEXT, &tl), *nl;
	CONST UB	*src = dt_rq_word(rq, DT_TAIL_NAME, &sl);
	CONST UB	*ask1 = dt_rq_word(rq, DT_TAIL_ASK1, &a0), *ask2 = dt_rq_word(rq, DT_TAIL_ASK2, &a1);

	words_free(n);
	n->reply = rq->reply;
	n->seq = rq->seq;
	n->id = rq->recno;
	n->anssz = dt_rq_anssz();
	n->stay = (BOOL)( ( rq->flags & DT_F_NOTE_STAY ) != 0 );
	n->answered = FALSE;
	n->shown = n->looked = now_ms();
	n->asker = asker;
	n->ses = knl_ses_of(0);		/* the session the request came from (the desktop works for it) */
	if ( n->ses < 0 ) n->ses = OB_SES_SYSTEM;
	n->sys = sys_req(rq, asker, NULL);
	n->has_obj = (BOOL)( n->sys && !ts_uuid_is_zero(&rq->target) );
	n->obj = rq->target;
	if ( asker > 0 && knl_prc_uuid(asker, &n->asker_u, NULL) < E_OK ) {
		knl_memset(&n->asker_u, 0, sizeof(n->asker_u));	/* ended already: it goes at the first look */
	}
	for ( nl = t; *nl != 0 && *nl != '\n'; nl++ ) ;
	n->src = word_dup(src, sl);
	n->title = word_dup(t, (SZ)( nl - t ));
	n->act[0] = word_dup(ask1, a0);
	n->act[1] = word_dup(ask2, a1);
	if ( n->src == NULL || n->title == NULL || n->act[0] == NULL || n->act[1] == NULL ) {
		words_free(n);
		return E_NOMEM;
	}
	if ( wrap(n, ( *nl == '\n' ) ? nl + 1 : nl, NT_W - 24) < E_OK ) {
		words_free(n);
		return E_NOMEM;
	}
	return E_OK;
}

/* The band: where it comes from */
LOCAL void band( NOTE *n, UB *out, INT max )
{
	INT	k = 0, i;
	CONST char *tail = ( n->src[0] != 0 ) ? " からの通知" : "通知";

	for ( i = 0; n->src[i] != 0 && k < max - 1; i++ ) out[k++] = n->src[i];
	for ( i = 0; tail[i] != 0 && k < max - 1; i++ ) out[k++] = (UB)tail[i];
	out[k] = 0;
}

/* DT_RQ_NOTIFY (desktop.c): shown, shown again in the place of the old one, or taken back */
LOCAL ER note_req( CONST T_DTREQ *rq, T_DTANS *an, ID asker );

EXPORT ER dt_note_req( CONST T_DTREQ *rq, T_DTANS *an, ID asker )
{
	ID	sid, was;
	ER	er;

	if ( !sys_req(rq, asker, &sid) ) {
		return note_req(rq, an, asker);
	}
	/* a system notice: shown among the windows of the session it was given to */
	was = knl_ses_work(sid);
	er = note_req(rq, an, asker);
	(void)knl_ses_work(was);
	return er;
}

LOCAL ER note_req( CONST T_DTREQ *rq, T_DTANS *an, ID asker )
{
	NOTE		*n = find(&rq->reply, rq->recno);
	DTWIN		*w;
	T_DPRECT	o, m;
	UB		title[WM_TITLE_MAX];

	if ( ( rq->flags & DT_F_NOTE_CLOSE ) != 0 ) {
		if ( n == NULL ) {
			return E_NOEXS;
		}
		n->answered = TRUE;		/* the process took it back: nothing to tell it */
		dt_close(n->d);
		stack();
		return E_OK;
	}
	if ( n != NULL ) {
		/* the same number again: what it shows made anew, its time begun again */
		ER	er;

		n->answered = TRUE;
		if ( ( er = take(n, rq, asker) ) < E_OK ) {
			dt_close(n->d);
			stack();
			return er;
		}
		band(n, title, sizeof(title));
		(void)wm_set_title(n->d->wid, (CONST char *)title);
		build(n);
		stack();
		nt_draw(n->d);
		an->how = DT_HOW_NOTE_SHOWN;
		return E_OK;
	}
	if ( nnote >= noteroom ) {
		/* the table grows; none is put away for want of a place */
		INT	room = ( noteroom > 0 ) ? noteroom * 2 : 8;
		NOTE	**t = (NOTE **)Kmalloc(sizeof(NOTE *) * (SZ)room);

		if ( t == NULL ) {
			return E_NOMEM;
		}
		if ( notes != NULL ) {
			knl_memcpy(t, notes, sizeof(NOTE *) * (SZ)nnote);
			Kfree(notes);
		}
		notes = t;
		noteroom = room;
	}
	n = (NOTE *)Kmalloc(sizeof(NOTE));
	if ( n == NULL ) {
		return E_NOMEM;
	}
	knl_memset(n, 0, sizeof(*n));
	n->pid = -1;
	if ( take(n, rq, asker) < E_OK ) {
		Kfree(n);
		return E_NOMEM;
	}
	band(n, title, sizeof(title));
	wm_screen_main_rect(&m);
	o.left = m.right - NT_EDGE - NT_W - 40;
	o.top = m.top + NT_TOP;
	o.right = o.left + NT_W + 40;
	o.bottom = o.top + 120;
	w = dt_own_open(&nt_own, n, &o, WM_ATTR_FRAME | WM_ATTR_TITLE | WM_ATTR_NOFOCUS, (CONST char *)title, NULL);
	if ( w == NULL ) {
		words_free(n);
		Kfree(n);
		return E_LIMIT;
	}
	n->d = w;
	notes[nnote++] = n;
	build(n);
	stack();
	nt_draw(w);
	DLOG(APP, (UB *)"notice %d shown: %s\n", n->id, n->title);
	an->how = DT_HOW_NOTE_SHOWN;
	return E_OK;
}

/*
 * A notice of the desktop's own: no process to answer, so that its
 * buttons only put it away. name is where it comes from, text its title,
 * a line feed and what it says, as DT_RQ_NOTIFY's text; id its number
 * among the desktop's own (one shown again under it takes its place).
 */
EXPORT ER dt_note_own( INT id, CONST char *name, CONST char *text )
{
	T_DTREQ	*r;
	T_DTANS	an;
	UINT	tailsz = 0;
	SZ	room;
	ER	er;

	if ( text == NULL ) {
		return E_PAR;
	}
	room = (SZ)knl_strlen(text) + ( ( name != NULL ) ? (SZ)knl_strlen(name) : 0 ) + 256;
	r = (T_DTREQ *)Kmalloc(sizeof(T_DTREQ) + (size_t)room);
	if ( r == NULL ) {
		return E_NOMEM;
	}
	knl_memset(r, 0, sizeof(*r));
	knl_memset(&an, 0, sizeof(an));
	r->req = DT_RQ_NOTIFY;
	r->recno = id;
	r->flags = DT_F_NOTE_STAY;
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_TEXT, (CONST UB *)text, -1);
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_NAME,
			  (CONST UB *)( ( name != NULL ) ? name : "" ), -1);
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_ASK1, (CONST UB *)"", -1);
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_ASK2, (CONST UB *)"", -1);
	r->tailsz = tailsz;
	er = dt_note_req(r, &an, 0);
	Kfree(r);
	return er;
}

/* ---------------------------------------------------------------- システムの知らせ */

/*
 * The notices of failures the kernel and the drivers give (knl_sys_note,
 * ts/sysnote.h) are kept in the kernel and shown on the system object's
 * record OB_SYS_NOTE. A task of the desktop's waits at a channel of its
 * own for the change of that record (ob_ntf_evt, OB_E_CHANGE), reads it,
 * and takes what is new by the notices' serials. Each is given to the
 * sessions it concerns -- that person's, or every person's logged in --
 * as a request DT_RQ_NOTIFY to the desktop's own request channel, so that
 * it is shown by the loop as any other notice is. One that concerns
 * nobody logged in waits here until someone logs in: the kernel tells a
 * session made active as a change of the record too.
 *
 * A system notice is known by its number (SN_ID_BASE up) among the
 * notices of no reply channel, asked by a task of the kernel (asker 0):
 * sn_ids says, for its number, the session it is for. The same key and
 * object in the same session is given the same number, so that it takes
 * the place of one still shown.
 */
#define SN_ID_BASE	0x53000000	/* the numbers of the system notices */
#define SN_IDS		64		/* numbers remembered for a key, an object and a session */
#define SN_PEND		64		/* notices waiting for someone to log in */
#define SN_SES_MAX	64		/* sessions looked at when a notice is for every person */
#define SN_BUF0		( 16 * 1024 )	/* the room the record is first read into */

typedef struct {
	INT	id;			/* 0: free */
	ID	sid;
	BOOL	has_obj;
	TS_UUID	obj;
	char	key[32];
} SNID;

typedef struct {
	UW	seq;			/* 0: free */
	INT	level;
	BOOL	has_person, has_obj;
	TS_UUID	person, obj;
	char	key[32];
	UB	*text;			/* the title, a line feed and what it says (Kmalloc) */
} SNPEND;

LOCAL SNID	sn_ids[SN_IDS];
LOCAL INT	sn_ids_next = 0;	/* the slot given next when none is free (round) */
LOCAL INT	sn_id_last = SN_ID_BASE;
LOCAL T_SPLOCK	sn_ids_lock;		/* the task writes sn_ids, the loop reads it */
LOCAL SNPEND	sn_pend[SN_PEND];
LOCAL UW	sn_seen = 0;		/* the serial of the newest notice taken */
LOCAL ID	sn_tid = 0;
/*
 * The channel the task watches the system object at: an object of no
 * name that only this finds, made by the task and deleted by this file
 * (sn_task when the watch fails, dt_sysnote_release when 強制終了 stops
 * the task). All zero when there is none.
 */
LOCAL TS_UUID	sn_chan_u;

/* Whether the request is a system notice, and for which session (*p_sid) */
LOCAL BOOL sys_req( CONST T_DTREQ *rq, ID asker, ID *p_sid )
{
	UINT	im;
	INT	i;
	BOOL	yes = FALSE;

	if ( asker != 0 || rq->recno <= SN_ID_BASE || !ts_uuid_is_zero(&rq->reply) ) {
		return FALSE;
	}
	ISpinLock(&sn_ids_lock, &im);
	for ( i = 0; i < SN_IDS; i++ ) {
		if ( sn_ids[i].id == rq->recno ) {
			if ( p_sid != NULL ) *p_sid = sn_ids[i].sid;
			yes = TRUE;
			break;
		}
	}
	ISpinUnlock(&sn_ids_lock, &im);
	return yes;
}

LOCAL BOOL same_obj( BOOL ha, CONST TS_UUID *a, BOOL hb, CONST TS_UUID *b )
{
	return (BOOL)( ha == hb && ( !ha || ts_uuid_cmp(a, b) == 0 ) );
}

/* The number of the notice of key and obj in session sid: the one given before, or a new one */
LOCAL INT sn_id_for( CONST char *key, BOOL has_obj, CONST TS_UUID *obj, ID sid )
{
	UINT	im;
	INT	i, at = -1, id;

	ISpinLock(&sn_ids_lock, &im);
	for ( i = 0; i < SN_IDS; i++ ) {
		SNID	*e = &sn_ids[i];

		if ( e->id == 0 ) {
			if ( at < 0 ) at = i;
		} else if ( e->sid == sid && knl_strcmp(e->key, key) == 0
			 && same_obj(e->has_obj, &e->obj, has_obj, obj) ) {
			id = e->id;
			ISpinUnlock(&sn_ids_lock, &im);
			return id;
		}
	}
	if ( at < 0 ) {
		at = sn_ids_next;		/* the oldest given goes */
		sn_ids_next = ( sn_ids_next + 1 ) % SN_IDS;
	}
	if ( ++sn_id_last <= SN_ID_BASE ) sn_id_last = SN_ID_BASE + 1;
	sn_ids[at].id = id = sn_id_last;
	sn_ids[at].sid = sid;
	sn_ids[at].has_obj = has_obj;
	if ( has_obj ) sn_ids[at].obj = *obj;
	knl_memset(sn_ids[at].key, 0, sizeof(sn_ids[at].key));
	knl_strncpy(sn_ids[at].key, key, sizeof(sn_ids[at].key) - 1);
	ISpinUnlock(&sn_ids_lock, &im);
	return id;
}

/* A notice asked of the desktop's loop at its request channel, for session sid */
LOCAL ER sn_ask( CONST SNPEND *p, ID sid )
{
	T_DTREQ	*r;
	UINT	tailsz = 0;
	SZ	room = (SZ)knl_strlen((CONST char *)p->text) + 256, asz = 0;
	TS_UUID	u;
	ID	k;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &u) < E_OK ) {
		return E_NOEXS;
	}
	r = (T_DTREQ *)Kmalloc(sizeof(T_DTREQ) + (size_t)room);
	if ( r == NULL ) {
		return E_NOMEM;
	}
	knl_memset(r, 0, sizeof(*r));
	r->req = DT_RQ_NOTIFY;
	r->recno = sn_id_for(p->key, p->has_obj, &p->obj, sid);
	r->flags = ( p->level >= SN_ERROR ) ? DT_F_NOTE_STAY : 0;	/* a failure that may lose data stays until it is closed */
	if ( p->has_obj ) r->target = p->obj;
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_TEXT, p->text, -1);
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_NAME, (CONST UB *)"システム", -1);
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_ASK1, (CONST UB *)"", -1);
	(void)dt_tail_put((UB *)( r + 1 ), &tailsz, room, DT_TAIL_ASK2, (CONST UB *)"", -1);
	r->tailsz = tailsz;
	k = ob_opn_obj(&u, OB_OP_WRITE);
	if ( k <= 0 ) {
		Kfree(r);
		return ( k < 0 ) ? (ER)k : E_SYS;
	}
	er = ob_wri_rec(k, 0, 0, r, (SZ)sizeof(T_DTREQ) + (SZ)tailsz, &asz);
	(void)ob_cls_obj(k);
	Kfree(r);
	return er;
}

/* The sessions of the persons logged in, at most max: how many */
LOCAL INT sn_people( ID *sids, INT max )
{
	ID		all[SN_SES_MAX];
	INT		n = knl_ses_list(all, SN_SES_MAX), i, k = 0;
	T_SESINFO	si;

	if ( n > SN_SES_MAX ) n = SN_SES_MAX;
	for ( i = 0; i < n && k < max; i++ ) {
		if ( all[i] == OB_SES_SYSTEM || knl_ses_info(all[i], &si) < E_OK ) {
			continue;
		}
		if ( si.name != NULL ) Kfree(si.name);
		if ( si.state != OB_SES_ENDING ) {
			sids[k++] = all[i];
		}
	}
	return k;
}

/* What waits given to the sessions it concerns; what concerns nobody logged in left waiting */
LOCAL void sn_deliver( void )
{
	ID	sids[SN_SES_MAX];
	INT	i, j, k, n;

	for ( i = 0; i < SN_PEND; i++ ) {
		SNPEND	*p = &sn_pend[i];

		if ( p->seq == 0 ) {
			continue;
		}
		if ( p->has_person ) {
			ID	sid = knl_ses_of_user(&p->person);

			n = 0;
			if ( sid > OB_SES_SYSTEM ) sids[n++] = sid;
		} else {
			n = sn_people(sids, SN_SES_MAX);
		}
		if ( n == 0 ) {
			continue;		/* nobody it concerns is logged in: after the login */
		}
		for ( j = 0, k = 0; j < n; j++ ) {
			ER	er = sn_ask(p, sids[j]);

			if ( er < E_OK ) {
				DLOG(APP, (UB *)"system notice %s: not asked of session %d (%d)\n",
					  p->key, (INT)sids[j], (INT)er);
			} else {
				k++;
			}
		}
		if ( k == 0 ) {
			continue;		/* the request channel not there yet: asked again at the next change */
		}
		Kfree(p->text);
		p->text = NULL;
		p->seq = 0;
	}
}

/* A notice read from the record, put to wait: one of the same key, object and person replaced; the oldest goes when full */
LOCAL void sn_keep( SNPEND *x )
{
	INT	i, at = -1;

	for ( i = 0; i < SN_PEND; i++ ) {
		SNPEND	*p = &sn_pend[i];

		if ( p->seq == 0 ) {
			if ( at < 0 ) at = i;
		} else if ( knl_strcmp(p->key, x->key) == 0 && same_obj(p->has_obj, &p->obj, x->has_obj, &x->obj)
			 && same_obj(p->has_person, &p->person, x->has_person, &x->person) ) {
			at = i;
			break;
		}
	}
	if ( at < 0 ) {
		for ( i = 0; i < SN_PEND; i++ ) {
			if ( at < 0 || (W)( sn_pend[i].seq - sn_pend[at].seq ) < 0 ) at = i;
		}
	}
	if ( sn_pend[at].text != NULL ) Kfree(sn_pend[at].text);
	sn_pend[at] = *x;
	x->text = NULL;
}

/* The value after the key of a line "key<TAB>value", or NULL when the line is not of that key */
LOCAL CONST UB *sn_val( CONST UB *line, CONST char *key )
{
	INT	k;

	for ( k = 0; key[k] != 0 && line[k] == (UB)key[k]; k++ ) ;
	return ( key[k] == 0 && line[k] == '\t' ) ? line + k + 1 : NULL;
}

LOCAL UW sn_num( CONST UB *s )
{
	UW	v = 0;

	while ( *s >= '0' && *s <= '9' ) v = v * 10 + (UW)( *s++ - '0' );
	return v;
}

/* Text added to the notice being read: its title, or a line of what it says */
LOCAL void sn_add( SNPEND *x, CONST UB *s, BOOL title )
{
	SZ	old = ( x->text != NULL ) ? (SZ)knl_strlen((CONST char *)x->text) : 0;
	SZ	l = (SZ)knl_strlen((CONST char *)s);
	UB	*t = (UB *)Kmalloc((size_t)( old + l + 2 ));

	if ( t == NULL ) {
		return;
	}
	if ( old > 0 ) knl_memcpy(t, x->text, old);
	if ( !title ) t[old++] = '\n';
	knl_memcpy(t + old, s, l);
	t[old + l] = 0;
	if ( x->text != NULL ) Kfree(x->text);
	x->text = t;
}

/* The record read, what is new kept to wait, and given out */
LOCAL void sn_take( ID sys )
{
	SZ	room = SN_BUF0, asz = 0;
	UB	*b = NULL, *l, *e;
	SNPEND	x;
	UW	newest = sn_seen, lost = 0;
	BOOL	in = FALSE;
	ER	er;

	for ( ;; ) {
		b = (UB *)Kmalloc((size_t)room + 1);
		if ( b == NULL ) {
			return;			/* read again at the next change */
		}
		if ( ( er = ob_rea_rec(sys, OB_SYS_NOTE, 0, b, room, &asz) ) < E_OK ) {
			DLOG(APP, (UB *)"system notices: not read (%d)\n", (INT)er);
			Kfree(b);
			return;
		}
		if ( asz < room ) break;
		Kfree(b);			/* it may have been longer: read again in room twice as large */
		room *= 2;
	}
	b[asz] = 0;
	knl_memset(&x, 0, sizeof(x));
	for ( l = b; *l != 0; l = e ) {
		CONST UB	*v;

		for ( e = l; *e != 0 && *e != '\n'; e++ ) ;
		if ( *e != 0 ) *e++ = 0;	/* the line ended: the next begins after it */
		if ( ( v = sn_val(l, "LOST") ) != NULL ) {
			lost = sn_num(v);
		} else if ( ( v = sn_val(l, "NOTE") ) != NULL ) {
			if ( in && x.text != NULL ) sn_keep(&x);
			if ( x.text != NULL ) Kfree(x.text);
			knl_memset(&x, 0, sizeof(x));
			x.seq = sn_num(v);
			/* one taken before (the serials only grow) is passed over */
			in = (BOOL)( x.seq != 0 && (W)( x.seq - sn_seen ) > 0 );
			if ( in && (W)( x.seq - newest ) > 0 ) newest = x.seq;
		} else if ( !in ) {
			continue;
		} else if ( ( v = sn_val(l, "LEVEL") ) != NULL ) {
			x.level = (INT)sn_num(v);
		} else if ( ( v = sn_val(l, "KEY") ) != NULL ) {
			knl_strncpy(x.key, (CONST char *)v, sizeof(x.key) - 1);
		} else if ( ( v = sn_val(l, "PERSON") ) != NULL ) {
			x.has_person = (BOOL)( ts_str_to_uuid((CONST char *)v, &x.person) >= E_OK );
		} else if ( ( v = sn_val(l, "OBJ") ) != NULL ) {
			x.has_obj = (BOOL)( ts_str_to_uuid((CONST char *)v, &x.obj) >= E_OK );
		} else if ( ( v = sn_val(l, "TITLE") ) != NULL ) {
			sn_add(&x, v, TRUE);
		} else if ( ( v = sn_val(l, "TEXT") ) != NULL ) {
			sn_add(&x, v, FALSE);
		}
	}
	if ( in && x.text != NULL ) sn_keep(&x);
	if ( x.text != NULL ) Kfree(x.text);
	Kfree(b);
	if ( newest != sn_seen ) {
		DLOG(APP, (UB *)"system notices: up to %u taken (%u dropped in the kernel since the start)\n",
			  (UINT)newest, (UINT)lost);
	}
	sn_seen = newest;
	sn_deliver();
}

/* The task's channel deleted, when there is one; its key closed before */
LOCAL void sn_chan_drop( void )
{
	TS_UUID	none;
	ER	er;

	knl_memset(&none, 0, sizeof(none));
	if ( ts_uuid_cmp(&sn_chan_u, &none) == 0 ) {
		return;
	}
	if ( ( er = ob_del_obj(&sn_chan_u) ) < E_OK ) {
		DLOG(APP, (UB *)"system notices: the channel not deleted (%d)\n", (INT)er);
	}
	knl_memset(&sn_chan_u, 0, sizeof(sn_chan_u));
}

/*
 * The task: the system object watched for changes of its record
 * OB_SYS_NOTE at a channel of its own, and the record taken at each
 * change, waiting for the next with nothing to do in between
 */
LOCAL void sn_task( INT stacd, void *exinf )
{
	T_OBCRE	c;
	T_OBNTF	req;
	T_OBNTM	m;
	ID	sys, chan;
	SZ	asz = 0;

	(void)stacd;
	(void)exinf;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	sys = ob_opn_obj(&ob_uuid_system, OB_OP_R);
	knl_memset(&sn_chan_u, 0, sizeof(sn_chan_u));
	chan = ( ob_cre_obj(&c, &sn_chan_u) >= E_OK ) ? ob_opn_obj(&sn_chan_u, OB_OP_READ | OB_OP_WRITE) : E_NOEXS;
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	if ( sys <= 0 || chan <= 0 || ob_ntf_evt(sys, OB_SYS_NOTE, &req, chan) < E_OK ) {
		DLOG(APP, (UB *)"system notices: not watched (%d, %d)\n", (INT)sys, (INT)chan);
		if ( sys > 0 ) (void)ob_cls_obj(sys);
		if ( chan > 0 ) (void)ob_cls_obj(chan);
		sn_chan_drop();
		sn_tid = 0;
		tk_exd_tsk();
	}
	DLOG(APP, (UB *)"system notices: watched\n");
	sn_take(sys);				/* what came before the watch */
	for ( ;; ) {
		ER	er = ob_rea_tmo(chan, 0, 0, &m, sizeof(m), &asz, TMO_FEVR);

		if ( er == E_LIMIT && asz > (SZ)sizeof(m) ) {
			/* longer than a notice: passed over */
			UB	*b = (UB *)Kmalloc((size_t)asz);

			if ( b != NULL ) {
				(void)ob_rea_rec(chan, 0, 0, b, asz, &asz);
				Kfree(b);
			}
			continue;
		}
		if ( er < E_OK ) {
			tk_dly_tsk(100);	/* the channel failing: not spun on */
			continue;
		}
		DLOG(APP, (UB *)"system notices: told %u on record %d\n", (UINT)m.event, (INT)m.recno);
		if ( m.event == OB_E_CHANGE && m.recno == OB_SYS_NOTE ) {
			sn_take(sys);
		}
	}
}

/* At the desktop's start: the task that takes the system notices, unless it runs already */
EXPORT void dt_sysnote_start( void )
{
	T_CTSK	ct;
	T_RTSK	r;
	ID	tid;

	if ( sn_tid > 0 && tk_ref_tsk(sn_tid, &r) >= E_OK && r.tskstat != TTS_DMT ) {
		return;
	}
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = sn_task;
	ct.itskpri = 20;
	ct.stksz = 8192;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 ) {
		DLOG(APP, (UB *)"system notices: no task (%d)\n", (INT)tid);
		return;
	}
	sn_tid = tid;
	if ( tk_sta_tsk(tid, 0) < E_OK ) {
		(void)tk_del_tsk(tid);
		sn_tid = 0;
	}
}

/*
 * What the task left, let go as 強制終了 starts the desktop again
 * (desktop.h): the task is deleted and its keys closed by then
 * (knl_ob_tsk_end), but the channel it made stays until it is deleted,
 * and the desktop started again makes a new one with a new task. The
 * notices shown and those waiting go as well: their windows and panels
 * are closed already, and only this file's variables point at what they
 * say.
 */
EXPORT void dt_sysnote_release( void )
{
	INT	i;

	sn_chan_drop();
	sn_tid = 0;
	for ( i = 0; i < SN_PEND; i++ ) {
		if ( sn_pend[i].text != NULL ) Kfree(sn_pend[i].text);
		sn_pend[i].text = NULL;
		sn_pend[i].seq = 0;
	}
	for ( i = 0; i < nnote; i++ ) {
		words_free(notes[i]);
		Kfree(notes[i]);
	}
	if ( notes != NULL ) Kfree(notes);
	notes = NULL;
	nnote = noteroom = 0;
}

/* The window of the i-th notice from the top, 0 when there is none (the tests) */
EXPORT INT dt_note_wid( INT i )
{
	return ( i >= 0 && i < nnote && notes[i] != NULL && notes[i]->d != NULL ) ? notes[i]->d->wid : 0;
}

#if USE_KTEST
/*
 * For a test: n notices of nlines lines each asked to stay, more than the
 * eight that fitted before: answers how many are shown, *p_lines how many
 * lines the first keeps. They are taken back again.
 */
EXPORT INT dt_notes_test( INT n, INT nlines, INT *p_lines )
{
	INT	i, k, shown = 0;
	UB	*text, *rq;
	SZ	tl = 8 + (SZ)nlines * 40 + 1;
	UINT	tailsz;

	text = (UB *)Kmalloc(tl);
	rq = (UB *)Kmalloc(sizeof(T_DTREQ) + 4096 + tl);
	*p_lines = 0;
	if ( text == NULL || rq == NULL ) {
		if ( text != NULL ) Kfree(text);
		if ( rq != NULL ) Kfree(rq);
		return -1;
	}
	{
		SZ	at = 0;

		knl_memcpy(text + at, "title\n", 6);
		at += 6;
		for ( k = 0; k < nlines; k++ ) {
			knl_memcpy(text + at, "a line of the notice", 20);
			at += 20;
			text[at++] = ( k + 1 < nlines ) ? '\n' : 0;
		}
		if ( nlines == 0 ) text[at] = 0;
	}
	for ( i = 0; i < n + 0; i++ ) {
		T_DTREQ	*r = (T_DTREQ *)rq;
		T_DTANS	an;

		knl_memset(r, 0, sizeof(*r));
		knl_memset(&an, 0, sizeof(an));
		r->req = DT_RQ_NOTIFY;
		r->recno = 9000 + i;
		r->flags = DT_F_NOTE_STAY;
		r->reply.b[0] = 0xDD;
		tailsz = 0;
		(void)dt_tail_put((UB *)( r + 1 ), &tailsz, 4096 + tl, DT_TAIL_TEXT, text, -1);
		(void)dt_tail_put((UB *)( r + 1 ), &tailsz, 4096 + tl, DT_TAIL_NAME, (CONST UB *)"test", -1);
		(void)dt_tail_put((UB *)( r + 1 ), &tailsz, 4096 + tl, DT_TAIL_ASK1, (CONST UB *)"", -1);
		(void)dt_tail_put((UB *)( r + 1 ), &tailsz, 4096 + tl, DT_TAIL_ASK2, (CONST UB *)"", -1);
		r->tailsz = tailsz;
		if ( dt_note_req(r, &an, 0) >= E_OK ) shown++;
	}
	for ( i = 0; i < nnote; i++ ) {
		if ( notes[i]->id >= 9000 && notes[i]->id < 9000 + n ) {
			if ( *p_lines == 0 ) *p_lines = notes[i]->nline;
		}
	}
	for ( i = 0; i < n; i++ ) {
		T_DTREQ	*r = (T_DTREQ *)rq;
		T_DTANS	an;

		knl_memset(r, 0, sizeof(*r));
		knl_memset(&an, 0, sizeof(an));
		r->req = DT_RQ_NOTIFY;
		r->recno = 9000 + i;
		r->flags = DT_F_NOTE_CLOSE;
		r->reply.b[0] = 0xDD;
		(void)dt_note_req(r, &an, 0);
	}
	Kfree(text);
	Kfree(rq);
	return shown;
}
#endif
