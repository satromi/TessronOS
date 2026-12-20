/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_work.c
 *	A long piece of work on a task of its own, and a long request to the
 *	desktop answered as a notice (include/ts/tvwork.h, design 10.11.2)
 *
 *	The work's task wakes the UI's by writing a notice (T_OBNTM) of its
 *	own to the UI's channel, as the system writes the window's: the UI's
 *	task, waiting there for its window's notices, wakes for the work's
 *	too and needs no other way of waiting. The notice carries nothing
 *	but whose it is (TW_NTF_WORK and the work's tag in its uuid); what
 *	the work has done is read from the TV_WORK, its state with an
 *	acquire matching the work's release. A channel tells nothing of the
 *	messages written to it, so this is how one task wakes another that
 *	waits on its channel.
 *
 *	A request whose answer is long in coming is waited for by a task of
 *	its own the same way: a small work that waits on the request's reply
 *	channel until the answer is there, leaves it there, and ends. The
 *	UI's task reads the answer when it sees the work end.
 */

#include <string.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <tk/syscall.h>
#include <ts/ob.h>
#include <ts/ui.h>
#include <ts/tvwork.h>

#if defined(__has_include)
#if __has_include(<tschan.h>)
/* a program linked with the POSIX threads (include/tsposix is on its path) */
#define TW_THREADS	1
#include <pthread.h>
#endif
#endif

#define LOAD(p)		__atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v)	__atomic_store_n((p), (v), __ATOMIC_RELEASE)

#define TW_STOP_ASKED	1		/* bits of TV_WORK.stop */
#define TW_GONE		2		/* the work's task touches the TV_WORK no more */

#define ASK_STACK	( 64 * 1024 )	/* the task that waits for an answer */

/* ---------------------------------------------------------------- the work's task */

/* The tag of the work's notices: "tWrk" and where the TV_WORK is */
static void tag_of( CONST TV_WORK *w, TS_UUID *u )
{
	UBINT	a = (UBINT)w;
	INT	i;

	memset(u, 0, sizeof(*u));
	u->b[0] = 't';
	u->b[1] = 'W';
	u->b[2] = 'r';
	u->b[3] = 'k';
	for ( i = 0; i < (INT)sizeof(a) && i < 8; i++ ) u->b[8 + i] = (UB)( a >> ( 8 * i ) );
}

/* The UI woken: a notice of the work at its channel. FALSE when the channel would not take it */
static BOOL wake( TV_WORK *w )
{
	T_OBNTM	m;
	SZ	asz = 0;

	memset(&m, 0, sizeof(m));
	m.id = TW_NTF_WORK;
	tag_of(w, &m.uuid);
	m.recno = -1;
	m.event = OB_E_CHANGE;
	return (BOOL)( ob_wri_rec(w->port, 0, 0, &m, sizeof(m), &asz) >= E_OK );
}

static void run( TV_WORK *w )
{
	T_RTSK	r;
	ER	er;
	INT	i;

	/* one below the UI's, so that its answers come first on one processor too */
	if ( tk_ref_tsk(TSK_SELF, &r) >= E_OK && r.tskbpri < 32 ) {
		(void)tk_chg_pri(TSK_SELF, r.tskbpri + 1);
	}
	w->told = ui_now();
	er = w->fn(w, w->arg);
	w->er = er;
	STORE(&w->state, TW_S_DONE);
	/*
	 * The last notice must arrive: a channel that cannot take it now is
	 * full of notices the UI has still to read, and it is tried again
	 */
	for ( i = 0; i < 500 && !wake(w); i++ ) (void)tk_dly_tsk(10);
	(void)__atomic_fetch_or(&w->stop, TW_GONE, __ATOMIC_ACQ_REL);
}

#ifdef TW_THREADS
static void *thread_entry( void *p )
{
	run((TV_WORK *)p);
	return NULL;
}
#else
static void task_entry( INT stacd, void *exinf )
{
	(void)stacd;
	run((TV_WORK *)exinf);
	tk_exd_tsk();
}
#endif

/* ---------------------------------------------------------------- the UI's task */

static ER start( TV_WORK *w, ID port, TV_WORKFN fn, void *arg, SZ stack )
{
	ER	er;

	memset(w, 0, sizeof(*w));
	w->fn = fn;
	w->arg = arg;
	w->port = port;
	w->said = -1;
	w->began = ui_now();
	w->state = TW_S_RUN;
#ifdef TW_THREADS
	{
		pthread_attr_t	a;
		pthread_t	th;
		INT		e;

		(void)pthread_attr_init(&a);
		(void)pthread_attr_setstacksize(&a, (size_t)stack);
		e = pthread_create(&th, &a, thread_entry, w);
		(void)pthread_attr_destroy(&a);
		er = ( e == 0 ) ? E_OK : E_NOMEM;
		if ( e == 0 ) w->th = (void *)th;
	}
#else
	{
		T_CTSK	ct;
		T_RTSK	r;

		memset(&ct, 0, sizeof(ct));
		ct.exinf = w;
		ct.tskatr = TA_HLNG | TA_RNG3;
		ct.task = (FP)task_entry;
		ct.itskpri = ( tk_ref_tsk(TSK_SELF, &r) >= E_OK ) ? r.tskbpri : 16;
		ct.stksz = ( stack > TW_STACK_TK ) ? TW_STACK_TK : stack;
		w->tid = tk_cre_tsk(&ct);
		er = ( w->tid > 0 ) ? tk_sta_tsk(w->tid, 0) : (ER)w->tid;
		if ( er < E_OK && w->tid > 0 ) (void)tk_del_tsk(w->tid);
	}
#endif
	if ( er < E_OK ) {
		w->state = TW_S_IDLE;
		return er;
	}
	return E_OK;
}

EXPORT ER tw_start( TV_WORK *w, ID port, TV_WORKFN fn, void *arg )
{
	return start(w, port, fn, arg, TW_STACK);
}

EXPORT void tw_panel( TV_WORK *w, UI *u, INT num )
{
	w->u = u;
	w->pnum = num;
	memset(&w->over, 0, sizeof(w->over));
}

EXPORT void tw_panel_sub( TV_WORK *w, UI *u, INT num, CONST TS_UUID *over )
{
	w->u = u;
	w->pnum = num;
	if ( over != NULL ) w->over = *over;
	else memset(&w->over, 0, sizeof(w->over));
}

/* Whether the panel stands over another program's window (tw_panel_sub) */
static BOOL over_other( CONST TV_WORK *w )
{
	CONST UB	*b = (CONST UB *)&w->over;
	INT		i;

	for ( i = 0; i < (INT)sizeof(w->over); i++ ) {
		if ( b[i] != 0 ) return TRUE;
	}
	return FALSE;
}

/* The panel brought up to what the work has done, put up once it has taken long enough */
static void panel_shown( TV_WORK *w )
{
	CONST char	*what = (CONST char *)LOAD(&w->what);
	INT		pm = tw_permille(w);
	char		s[64];

	if ( w->u == NULL ) return;
	if ( !w->shown ) {
		/* not put up to say only that it is stopping */
		if ( tw_stopping(w) || ui_now() - w->began < TW_PANEL_AFTER ) return;
		/* over another program's window: a subordinate window of it, which moves with it */
		if ( over_other(w) ) ui_sub(&w->over);
		if ( ui_dlg_open(w->u, w->pnum, &w->q) < E_OK ) {
			if ( over_other(w) ) ui_sub(NULL);
			w->u = NULL;		/* the work goes on without it */
			return;
		}
		w->shown = TRUE;
		w->said = -1000;
		w->said_what = NULL;
	}
	if ( what != w->said_what ) {
		ui_set_text(&w->q, TW_P_WHAT, ( what != NULL ) ? what : " ");
		w->said_what = what;
	}
	if ( !tw_stopping(w) && pm / 10 != w->said / 10 ) {
		if ( pm >= 0 ) snprintf(s, sizeof(s), "進み具合：%d%%", pm / 10);
		else snprintf(s, sizeof(s), " ");
		ui_set_text(&w->q, TW_P_HOW, s);
		w->said = pm;
	}
}

/* The work seen to have ended: its task gone, its panel taken away */
static void finish( TV_WORK *w )
{
#ifdef TW_THREADS
	if ( w->th != NULL ) (void)pthread_join((pthread_t)w->th, NULL);
	w->th = NULL;
#else
	/* the task's last touch of the TV_WORK is a moment after its state */
	while ( ( LOAD(&w->stop) & TW_GONE ) == 0 ) (void)tk_dly_tsk(1);
#endif
	if ( w->shown ) ui_dlg_close(&w->q);
	w->shown = FALSE;
	STORE(&w->state, TW_S_IDLE);
}

/* Whether m is a notice the work's task wrote */
static BOOL its_notice( CONST TV_WORK *w, CONST T_OBNTM *m )
{
	TS_UUID	u;

	if ( m->id != TW_NTF_WORK ) return FALSE;
	tag_of(w, &u);
	return (BOOL)( memcmp(&m->uuid, &u, sizeof(u)) == 0 );
}

EXPORT INT tw_event( TV_WORK *w, CONST T_OBNTM *m )
{
	INT	num = 0;

	if ( m == NULL ) {
		/* no notice: only whether it has ended, for a notice a panel's own wait may have taken */
		if ( LOAD(&w->state) != TW_S_DONE ) return TW_NOT;
	} else if ( its_notice(w, m) ) {
		if ( LOAD(&w->state) == TW_S_IDLE ) return TW_GOING;	/* came after the end was seen */
	} else if ( w->shown && LOAD(&w->state) != TW_S_IDLE ) {
		INT	ev = ui_dlg_take(&w->q, m, &num);

		if ( ev == UI_EV_OTHER ) return TW_NOT;
		/* 中止, Esc on the panel, or the panel closed */
		if ( ( ev == UI_EV_BUTTON && num == TW_P_STOP ) || ev == UI_EV_CLOSE ) tw_stop(w);
	} else {
		return TW_NOT;
	}
	if ( LOAD(&w->state) == TW_S_DONE ) {
		finish(w);
		return TW_ENDED;
	}
	panel_shown(w);
	return TW_GOING;
}

EXPORT void tw_stop( TV_WORK *w )
{
	if ( LOAD(&w->state) == TW_S_IDLE ) return;
	(void)__atomic_fetch_or(&w->stop, TW_STOP_ASKED, __ATOMIC_ACQ_REL);
	if ( w->shown ) {
		ui_set_text(&w->q, TW_P_HOW, "中止しています");
		ui_off(&w->q, TW_P_STOP, TRUE);
	}
}

EXPORT BOOL tw_busy( CONST TV_WORK *w )
{
	return (BOOL)( LOAD(&w->state) != TW_S_IDLE );
}

EXPORT BOOL tw_stopping( CONST TV_WORK *w )
{
	return (BOOL)( ( LOAD(&w->stop) & TW_STOP_ASKED ) != 0 );
}

EXPORT ER tw_wait( TV_WORK *w )
{
	if ( LOAD(&w->state) == TW_S_IDLE ) return w->er;
	tw_stop(w);
	while ( LOAD(&w->state) != TW_S_DONE ) (void)tk_dly_tsk(5);
	finish(w);
	return w->er;
}

/* ---------------------------------------------------------------- the work's side */

EXPORT BOOL tw_go( TV_WORK *w, INT done, INT total )
{
	UD	now;

	__atomic_store_n(&w->total, total, __ATOMIC_RELAXED);
	__atomic_store_n(&w->done, done, __ATOMIC_RELAXED);
	now = ui_now();
	if ( now - w->told >= TW_TELL_MS ) {
		w->told = now;
		(void)wake(w);		/* a full channel has woken the UI already */
	}
	return (BOOL)( ( LOAD(&w->stop) & TW_STOP_ASKED ) == 0 );
}

EXPORT void tw_step( TV_WORK *w, CONST char *what )
{
	__atomic_store_n(&w->total, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&w->done, 0, __ATOMIC_RELAXED);
	STORE(&w->what, what);
	w->told = ui_now();
	(void)wake(w);
}

EXPORT INT tw_permille( CONST TV_WORK *w )
{
	INT	t = __atomic_load_n(&w->total, __ATOMIC_RELAXED);
	INT	d = __atomic_load_n(&w->done, __ATOMIC_RELAXED);

	if ( t <= 0 ) return -1;
	if ( d < 0 ) d = 0;
	if ( d > t ) d = t;
	return (INT)( (D)d * 1000 / t );
}

/* ---------------------------------------------------------------- a long request */

/*
 * The waiting task: until a message is on the reply channel, left there
 * (a room of one byte takes no answer, E_LIMIT), or the channel goes
 * (E_DLT, the request dropped). It takes no memory, so that a program
 * of newlib alone needs no lock of malloc for it.
 */
static ER ask_wait( TV_WORK *w, void *arg )
{
	TV_ASKING	*q = (TV_ASKING *)arg;
	UB		b[1];
	SZ		asz = 0;

	return ob_rea_tmo(q->k, 0, 0, b, sizeof(b), &asz, TMO_FEVR);
}

EXPORT ER tw_ask( TV_ASKING *q, T_DTREQ *rq, CONST UB *tail, UINT tailsz, CONST TS_UUID *win,
		  ID port, TV_ANSWER fn, void *arg )
{
	static UINT	seq;
	TS_UUID		d;
	T_OBCRE		c;
	SZ		asz = 0, msz;
	UB		*msg, *ans = q->ans;
	SZ		acap = q->acap;
	ID		k;
	ER		er;

	/* the room for answers kept from a request before */
	memset(q, 0, sizeof(*q));
	q->ans = ans;
	q->acap = acap;
	if ( tail == NULL ) tailsz = 0;
	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	msz = (SZ)sizeof(*rq) + (SZ)tailsz;
	msg = (UB *)malloc((size_t)msz);
	if ( msg == NULL ) return E_NOMEM;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &q->reply) < E_OK ) {
		free(msg);
		return E_NOMEM;
	}
	q->k = ob_opn_obj(&q->reply, OB_OP_READ | OB_O_NOWAIT);
	if ( q->k <= 0 ) {
		q->k = 0;
		(void)ob_del_obj(&q->reply);
		free(msg);
		return E_OBJ;
	}
	/* waited for before it is asked, so that an answer at once is not missed */
	er = start(&q->w, port, ask_wait, q, ASK_STACK);
	if ( er < E_OK ) {
		(void)ob_cls_obj(q->k);
		q->k = 0;
		(void)ob_del_obj(&q->reply);
		free(msg);
		return er;
	}
	q->seq = ++seq;
	q->fn = fn;
	q->arg = arg;
	rq->seq = q->seq;
	rq->reply = q->reply;
	if ( win != NULL ) rq->win = *win;
	rq->tailsz = tailsz;
	memcpy(msg, rq, sizeof(*rq));
	if ( tailsz > 0 ) memcpy(msg + sizeof(*rq), tail, tailsz);
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, msg, msz, &asz) : (ER)k;
	if ( k > 0 ) (void)ob_cls_obj(k);
	free(msg);
	if ( er < E_OK ) {
		tw_ask_drop(q);
		return er;
	}
	return E_OK;
}

/* One message of the reply channel whole: its size, or an error (none waiting) */
static SZ read_whole( TV_ASKING *q )
{
	SZ	asz = 0;
	ER	er;

	for ( ;; ) {
		if ( q->ans == NULL || q->acap < (SZ)sizeof(T_DTANS) ) {
			UB	*b = (UB *)realloc(q->ans, sizeof(T_DTANS) + 256);

			if ( b == NULL ) return E_NOMEM;
			q->ans = b;
			q->acap = (SZ)sizeof(T_DTANS) + 256;
		}
		er = ob_rea_rec(q->k, 0, 0, q->ans, q->acap, &asz);
		if ( er == E_LIMIT && asz > q->acap ) {
			UB	*b = (UB *)realloc(q->ans, (size_t)asz);

			if ( b == NULL ) return E_NOMEM;
			q->ans = b;
			q->acap = asz;
			continue;		/* the message stays first: read again, whole */
		}
		return ( er < E_OK ) ? (SZ)er : asz;
	}
}

EXPORT BOOL tw_ask_event( TV_ASKING *q, CONST T_OBNTM *m )
{
	TV_ANSWER	fn = q->fn;
	void		*arg = q->arg;
	T_DTANS		*an = NULL;
	SZ		n;
	ER		er = E_OBJ;
	INT		e;

	if ( q->k <= 0 ) return FALSE;
	e = tw_event(&q->w, m);
	if ( e != TW_ENDED ) return (BOOL)( e != TW_NOT && m != NULL );
	/* the answer is first on the reply channel: read whole, the one asked for */
	while ( ( n = read_whole(q) ) >= 0 ) {
		T_DTANS	*a = (T_DTANS *)q->ans;

		if ( n < (SZ)sizeof(T_DTANS) || a->seq != q->seq ) continue;	/* not its answer */
		if ( n < (SZ)sizeof(T_DTANS) + (SZ)a->tailsz ) a->tailsz = 0;	/* shorter than it says */
		an = a;
		er = a->er;
		break;
	}
	/* done before fn is called, which may ask again with q */
	(void)ob_cls_obj(q->k);
	q->k = 0;
	(void)ob_del_obj(&q->reply);
	if ( fn != NULL ) fn(q, er, an, ( an != NULL ) ? n : 0, arg);
	return TRUE;
}

EXPORT BOOL tw_asking( CONST TV_ASKING *q )
{
	return (BOOL)( q->k > 0 );
}

EXPORT void tw_ask_drop( TV_ASKING *q )
{
	if ( q->k > 0 ) {
		/* the waiting task woken by the channel going (E_DLT), and waited for */
		(void)ob_del_obj(&q->reply);
		(void)tw_wait(&q->w);
		(void)ob_cls_obj(q->k);
	}
	q->k = 0;
	free(q->ans);
	q->ans = NULL;
	q->acap = 0;
}

/* ---------------------------------------------------------------- 印刷 asked */

EXPORT T_UIPRN *tw_print_room( TV_PRINTS *p )
{
	INT	i;

	for ( i = 0; i < TW_PRINTS; i++ ) {
		if ( !tw_asking(&p->s[i].q) ) return &p->s[i].up;
	}
	return NULL;
}

static void printed( TV_ASKING *q, ER er, CONST T_DTANS *an, SZ n, void *arg )
{
	TW_PRINT1	*s = (TW_PRINT1 *)arg;

	ui_prn_close(&s->up);
	if ( s->fn != NULL ) s->fn(er, s->arg);
}

EXPORT ER tw_print_ask( TV_PRINTS *p, T_UIPRN *up, T_DTREQ *rq, CONST UB *tail, UINT tailsz,
			CONST TS_UUID *win, ID port, TW_PRINTED fn, void *arg )
{
	TW_PRINT1	*s = (TW_PRINT1 *)( (UB *)up - offsetof(TW_PRINT1, up) );
	ER		er;

	s->fn = fn;
	s->arg = arg;
	er = tw_ask(&s->q, rq, tail, tailsz, win, port, printed, s);
	if ( er < E_OK ) ui_prn_close(up);
	return er;
}

EXPORT BOOL tw_print_event( TV_PRINTS *p, CONST T_OBNTM *m )
{
	INT	i;

	for ( i = 0; i < TW_PRINTS; i++ ) {
		if ( tw_ask_event(&p->s[i].q, m) ) return TRUE;
	}
	return FALSE;
}

EXPORT void tw_print_drop( TV_PRINTS *p )
{
	INT	i;

	for ( i = 0; i < TW_PRINTS; i++ ) {
		if ( tw_asking(&p->s[i].q) ) ui_prn_close(&p->s[i].up);
		tw_ask_drop(&p->s[i].q);
	}
}
