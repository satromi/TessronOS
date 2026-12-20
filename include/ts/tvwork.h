/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tvwork.h
 *	A long piece of work done by a task of its own while the program's
 *	task goes on reading what its window is told, and a long request to
 *	the desktop whose answer comes as a notice (lib/libtv/tv_work.c,
 *	design 10.11.2 and 11.3)
 *
 *	A program that runs as a process has one task, which reads its
 *	window's channel and draws. Work that takes seconds -- reading a
 *	large record, working out every formula -- done by that task leaves
 *	the window without an answer to anything until it ends: it is not
 *	drawn again, its menu does not come up, and there is no stopping
 *	it. Here the program's task (the UI's) hands such work to a task of
 *	the work's own and goes back to its channel:
 *
 *	  TV_WORK	w;
 *	  tw_start(&w, port, fn, arg);	fn(&w, arg) runs on the work's task
 *	  ...
 *	  while the UI's task reads its channel, each notice first to
 *	  switch ( tw_event(&w, &m) ) {
 *	  case TW_NOT:		not the work's: the program's own
 *	  case TW_GOING:	it has gone on (tw_done, tw_total, tw_what)
 *	  case TW_ENDED:	fn has returned: w.er is what it answered
 *	  }
 *	  tw_stop(&w)		中止: fn is asked to stop
 *
 *	The work tells how far it has come with tw_go(&w, done, total) at
 *	each of its steps (a hundred cells, a hundred kilobytes), and stops
 *	there, answering E_ABORT, when tw_go answers FALSE. Its task is
 *	made one priority below the UI's, so that on a single processor too
 *	the UI's answers first.
 *
 *	What the two tasks share. Only the work writes what it works on
 *	until TW_ENDED; the UI's task neither reads nor writes it in the
 *	meantime, and greys out what would (the program's menu, its keys).
 *	What the work wrote is the UI's from TW_ENDED on: the work's last
 *	store is a release of its state, and tw_event's load of it an
 *	acquire, so that on a machine of several processors everything the
 *	work wrote before is seen by the UI. The asking to stop and how far
 *	the work has come are single words read and written atomically.
 *	Nothing is guarded by masking interrupts, which on a machine of
 *	several processors guards nothing.
 *
 *	The work's task is a POSIX thread in a program linked with the
 *	threads (lib/libpthread), which gives it the C library's locks and
 *	its own thread-local storage, and a task of the process
 *	(tk_cre_tsk, made with the floating point registers) in one of
 *	newlib alone; such a program whose work takes memory links
 *	lib/librtplay/rtp_mlock.c, which makes malloc's lock a semaphore.
 *	Either way the work's stack is TW_STACK bytes.
 *
 *	The panel that shows the work. tw_panel puts up a panel of the
 *	program's data box in front of its window once the work has taken
 *	longer than TW_PANEL_AFTER ms: its label TW_P_WHAT says what is
 *	being done (tw_step), TW_P_HOW how far it has come, and its push
 *	button TW_P_STOP is 中止. A press on 中止, Esc on the panel, and the
 *	panel closed each ask the work to stop (tw_event answers TW_GOING).
 *	The panel is one of the data box as any other, drawn and worked by
 *	the window manager; nothing of it is drawn by the program.
 */

#ifndef __TS_TVWORK_H__
#define __TS_TVWORK_H__

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/ob.h>
#include <ts/dtreq.h>
#include <ts/ui.h>
#include <ts/uiprn.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TW_STACK	( 8 * 1024 * 1024 )	/* the work's stack: as large as a C++ program's main task's */
#define TW_STACK_TK	( 1024 * 1024 )		/* the most a task of a process of newlib alone has */
#define TW_TELL_MS	100			/* the work tells how far it has come no oftener */
#define TW_PANEL_AFTER	500			/* ms of work before its panel comes up */

/* The parts of the panel of the work (tw_panel), in whichever data box */
#define TW_P_WHAT	1			/* label: what is being done */
#define TW_P_HOW	2			/* label: how far it has come */
#define TW_P_STOP	101			/* push button 中止 */

/* What tw_event says of a notice */
#define TW_NOT		0			/* not the work's */
#define TW_GOING	1			/* the work's: it goes on */
#define TW_ENDED	2			/* the work's: it has ended, w->er its answer */

/*
 * The id the work's notices carry (T_OBNTM.id): the work's task writes
 * them to the UI's channel itself, a channel telling nothing of what is
 * written to it, so port must be a key that may write (OB_OP_WRITE)
 */
#define TW_NTF_WORK	0x7457		/* "tW" */

typedef struct TV_WORK	TV_WORK;
typedef ER (*TV_WORKFN)( TV_WORK *w, void *arg );

struct TV_WORK {
	/* the UI's */
	TV_WORKFN	fn;
	void		*arg;
	ID		port;			/* the UI's channel, written by the work too */
	UD		began;			/* ms (ui_now) */
	UI		*u;			/* the window the panel stands over; NULL no panel */
	TS_UUID		over;			/* tw_panel_sub: another program's window the panel stands over; zero u's */
	INT		pnum;			/* the panel's number in the data box */
	UI		q;			/* the panel, when up */
	BOOL		shown;
	INT		said;			/* what the panel shows now: per mille, -1 none */
	CONST char	*said_what;
	/* shared, single words read and written atomically */
	INT		state;			/* TW_S_* */
	INT		stop;			/* 中止 asked; the work's task gone */
	INT		done, total;		/* how far the work has come */
	CONST char	*what;			/* words of the step, a string that stays */
	ER		er;			/* fn's answer: the UI's once TW_ENDED */
	/* the work's */
	UD		told;			/* ms the work last told */
	ID		tid;			/* its task, newlib alone */
	void		*th;			/* its thread, with the threads */
};

#define TW_S_IDLE	0
#define TW_S_RUN	1
#define TW_S_DONE	2

/*
 * The work started: fn(w, arg) on a task of its own, its notices written
 * to port (the UI task's channel, opened to be written as well). E_OK,
 * or why it could not be (and fn is not run).
 */
IMPORT ER   tw_start( TV_WORK *w, ID port, TV_WORKFN fn, void *arg );

/*
 * The panel of the work: panel num of u's data box, put up in front of
 * u's window once the work has taken TW_PANEL_AFTER ms, and taken away
 * when it ends. Called after tw_start.
 */
IMPORT void tw_panel( TV_WORK *w, UI *u, INT num );

/*
 * The same panel of u's data box put up over another program's window,
 * the window object over: a sub window of that window, which moves with
 * it and is not seen while another window is used. What a function of
 * 〈機能〉 does over the window it was chosen on (docs/design/
 * 10-display.md 10.11.4). Called after tw_start.
 */
IMPORT void tw_panel_sub( TV_WORK *w, UI *u, INT num, CONST TS_UUID *over );

/*
 * A notice at the UI's channel: TW_NOT, TW_GOING or TW_ENDED. m NULL asks
 * only whether the work has ended (TW_ENDED, else TW_NOT), for a program
 * whose panels' own waits may have taken the work's last notice.
 */
IMPORT INT  tw_event( TV_WORK *w, CONST T_OBNTM *m );

/* 中止: the work asked to stop at its next step */
IMPORT void tw_stop( TV_WORK *w );

/* The work going on (started and not yet seen to end by tw_event) */
IMPORT BOOL tw_busy( CONST TV_WORK *w );

/* Whether 中止 was asked */
IMPORT BOOL tw_stopping( CONST TV_WORK *w );

/*
 * The program ending while the work goes on: it is asked to stop and
 * waited for, the panel taken away; w->er its answer.
 */
IMPORT ER   tw_wait( TV_WORK *w );

/* ---------------------------------------------------------------- the work's side */

/*
 * How far the work has come (done of total, in whatever it counts):
 * FALSE when it is asked to stop, and it then stops and answers E_ABORT
 */
IMPORT BOOL tw_go( TV_WORK *w, INT done, INT total );

/* What the work does now: words that stay (a string constant), shown on the panel */
IMPORT void tw_step( TV_WORK *w, CONST char *what );

/* How far it has come, for the UI: per mille, -1 when it does not say */
IMPORT INT  tw_permille( CONST TV_WORK *w );

/*
 * ---------------------------------------------------------------- a long request
 *
 * A request to the desktop whose answer may be long in coming -- 印刷,
 * whose answer comes when 基本印刷 has printed or been put away -- sent
 * without waiting for it: the program goes back to its channel. A task
 * of the request's own (a small work, as above) waits on its reply
 * channel and, when the answer is there, ends, which is told at the
 * program's channel. tw_ask_event takes that notice, reads the answer
 * whole and calls fn with it, its tail after it (an, n bytes:
 * dt_ans_tail(an, n); an NULL when no answer could be read); fn is
 * called once, with the answer's er, and the request is done. A short
 * request is still asked and waited for.
 *
 *	  TV_ASKING	q;	zeroed before it is first used
 *	  tw_ask(&q, &rq, tail, tailsz, &win, port, fn, arg);
 *	  ...  each notice first to tw_ask_event(&q, &m)
 *	  tw_ask_drop(&q)	the program ending: no answer will be read
 */
typedef struct TV_ASKING TV_ASKING;
typedef void (*TV_ANSWER)( TV_ASKING *q, ER er, CONST T_DTANS *an, SZ n, void *arg );

struct TV_ASKING {
	TS_UUID		reply;			/* its reply channel */
	ID		k;			/* 0 when nothing is asked */
	UINT		seq;
	TV_ANSWER	fn;
	void		*arg;
	UB		*ans;			/* the answer, whole */
	SZ		acap;
	TV_WORK		w;			/* the task waiting for it */
};

/*
 * rq sent with a tail of tailsz bytes (tail NULL none) over the window
 * win, its answer to be told at port (a key that may write). E_OK: fn
 * will be called.
 */
IMPORT ER   tw_ask( TV_ASKING *q, T_DTREQ *rq, CONST UB *tail, UINT tailsz, CONST TS_UUID *win,
		    ID port, TV_ANSWER fn, void *arg );

/*
 * A notice at the program's channel: TRUE when it was q's (fn has been
 * called when the answer was there). m NULL looks whether the answer is
 * there without a notice, for a program whose panels' own waits may
 * have taken it: TRUE when fn was called.
 */
IMPORT BOOL tw_ask_event( TV_ASKING *q, CONST T_OBNTM *m );

/* Asked and not answered yet */
IMPORT BOOL tw_asking( CONST TV_ASKING *q );

/* Asked no more: the reply channel taken away; fn is not called */
IMPORT void tw_ask_drop( TV_ASKING *q );

/*
 * ---------------------------------------------------------------- 印刷 asked
 *
 * 印刷 (DT_RQ_PRINT) is answered when 基本印刷 has printed or been put
 * away, as long as the person takes over its panels. A program asks it
 * with tw_ask through these: the object of its pages (ts/uiprn.h) is
 * kept until the answer, for 基本印刷 reads the pages again when what it
 * prints is changed, and thrown away then. A few may be asked at once.
 *
 *	  T_UIPRN *up = tw_print_room(&p);	NULL: TW_PRINTS asked already
 *	  ui_prn_open(up, ...); ui_prn_page(up, ...); ui_prn_ready(up);
 *	  rq.target = up->obj;
 *	  tw_print_ask(&p, up, &rq, tail, tailsz, &win, port, fn, arg);
 *	  ...  each notice to tw_print_event(&p, &m); m NULL once a round
 *	  tw_print_drop(&p)		the program ending
 *
 * tw_print_ask throws the pages' object away itself when the request
 * cannot be sent; fn(er, arg) is called once the desktop has answered
 * and the object is thrown away.
 */
#define TW_PRINTS	4

typedef void (*TW_PRINTED)( ER er, void *arg );

typedef struct {
	TV_ASKING	q;
	T_UIPRN		up;
	TW_PRINTED	fn;
	void		*arg;
} TW_PRINT1;

typedef struct {
	TW_PRINT1	s[TW_PRINTS];		/* zeroed before it is first used */
} TV_PRINTS;

IMPORT T_UIPRN *tw_print_room( TV_PRINTS *p );
IMPORT ER   tw_print_ask( TV_PRINTS *p, T_UIPRN *up, T_DTREQ *rq, CONST UB *tail, UINT tailsz,
			  CONST TS_UUID *win, ID port, TW_PRINTED fn, void *arg );
IMPORT BOOL tw_print_event( TV_PRINTS *p, CONST T_OBNTM *m );
IMPORT void tw_print_drop( TV_PRINTS *p );

#ifdef __cplusplus
}
#endif

#endif /* __TS_TVWORK_H__ */
