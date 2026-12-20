/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ms_win.c
 *	マイクロスクリプト: the parts of other programs' windows, found by
 *	their names, read, worked and waited for (docs/design/11-desktop.md
 *	11.34.1, 10-display.md 10.11.1), through lib/libtacl (ts/tacl.h,
 *	11.35.1)
 *
 *	  WFIND var[, object]	the window that shows the object (a virtual
 *				object segment, a path, or a window's title);
 *				with none, the window the script is stuck on
 *				(スクリプトの付箋). 0 when there is none
 *	  PARTFIND var, window, name
 *				the part of the window whose name (its label)
 *				is name, or whose number in its panel is name
 *				when it is a number. 0 when there is none
 *	  PARTGET var, part	its value: the letters of a box, a label or
 *				a button, the number of anything else
 *	  PARTPUSH part		pressed and let go, as a click on it
 *	  PARTCHOOSE part, value
 *				the value chosen: a number (a selector's name,
 *				1 up, a tag, a volume), or one of its names
 *	  PARTTEXT part, letters
 *				a box's letters set
 *	  PARTWAIT var, part[:timeout]
 *				until it changes or is pressed, then its value
 *
 *	Windows and parts are numbers (1 up) the statements give and take;
 *	each stands for the object, by its UUID. What PARTGET and PARTWAIT
 *	read is read with the part's change serial (tessronos.window.serial),
 *	and the next PARTPUSH, PARTCHOOSE or PARTTEXT of it names that serial
 *	(OB_OPE_SERIAL): when the part changed in between, nothing is done and
 *	$ERR is 3, so that a script never works on a value it did not see.
 *	Once it is worked, the serial is not named again until it is read.
 *
 *	$ERR: 0 done, 1 timed out, 2 BREAK, 3 changed since it was read, 4 the
 *	person holds it down, 5 the person did not allow this program to work
 *	other programs' windows, 48 no such window or part, or it cannot be
 *	worked so (grey, hidden, not that kind of part).
 *
 *	A part's changes are told on the window's channel, which the loop
 *	gives to ms_win_notice; tl_notice tells them with the part's number
 *	here as the tag.
 *
 *	Items of the window's 〈機能〉 (docs/design/10-display.md 10.11.4),
 *	put on while the script runs:
 *
 *	  FUNCADD var, window, name[, flags]
 *				an item named name put on the window (0: the
 *				window the script is stuck on); flags 1 it asks
 *				for changes, 2 it works on what is selected (grey
 *				with nothing selected). var: the item (1 up)
 *	  FUNCDEL item		taken off
 *	  FUNCWAIT var, item[:timeout]
 *				until the item is chosen, then the call taken
 *				(OB_FN_TAKE): var is the call (1 up). A call
 *				chosen while no FUNCWAIT waits is kept for the
 *				next one
 *	  FUNCTEXT var, call	the letters selected in the content of the
 *				call's window (a document), its paragraphs one
 *				line each
 *	  FUNCEND call[, result]
 *				the call ended (OB_FN_END): result 0 or none
 *				done, else given up (E_ABORT)
 *
 *	Each item has a code of its own, made of the script object's UUID
 *	and a count, so that two scripts on one window do not take each
 *	other's. Its calls are told as OB_E_FUNC on the window's channel,
 *	which the loop gives to ms_win_notice as well. What is still put
 *	on, and every call not ended, is taken off and ended when the script
 *	stops (ms_win_end, after EPILOGUE). $ERR as for the parts, and 6 when
 *	the window has no room for more items (E_LIMIT, OB_FN_ITEMS).
 */

#include "ms.h"
#include "ms_run.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <ts/tacl.h>
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define ERR_CHANGED	3
#define ERR_BUSY	4
#define ERR_REFUSED	5
#define ERR_FULL	6
#define ERR_NONE	48

typedef struct {
	BOOL	used;
	BOOL	part;			/* a part; else a window */
	TS_UUID	u;
	BOOL	known;			/* serial is the one read with its value */
	UINT	serial;
	BOOL	watched;		/* its notices asked (tl_part_watch) */
	UINT	told;			/* its changes and presses told since */
} MSWO;

static MSWO	*wo;
static INT	nwo, wocap;
static TL	*tl;
static UINT	fcodes;			/* the items whose code was made */

/*
 * While the desktop's answer is waited for, a thread lets the others run
 * and looks again soon; outside a thread the answer is waited for at once
 */
static BOOL tl_wait( void *arg, UD until, BOOL again )
{
	(void)arg;
	if ( rt.cur == NULL ) return FALSE;
	th_look(rt.cur, until, again);
	return TRUE;
}

/* The program's TL, opened on the window's channel the first time it is wanted */
TL *ms_tl( void )
{
	if ( tl == NULL && tl_open(&tl, ms_win_port()) >= E_OK ) tl_set_wait(tl, tl_wait, NULL);
	return tl;
}

/* ---------------------------------------------------------------- the table */

static INT wo_put( BOOL part, const TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nwo; i++ ) {
		if ( wo[i].used && wo[i].part == part && memcmp(&wo[i].u, u, sizeof(*u)) == 0 ) return i + 1;
	}
	if ( nwo == wocap ) {
		INT	ncap = ( wocap < 16 ) ? 16 : wocap * 2;
		MSWO	*n = (MSWO *)realloc(wo, sizeof(MSWO) * (size_t)ncap);

		if ( n == NULL ) return 0;
		wo = n;
		wocap = ncap;
	}
	memset(&wo[nwo], 0, sizeof(MSWO));
	wo[nwo].used = TRUE;
	wo[nwo].part = part;
	wo[nwo].u = *u;
	return ++nwo;
}

static MSWO *wo_of( INT h, BOOL part )
{
	if ( h < 1 || h > nwo || !wo[h - 1].used || wo[h - 1].part != part ) return NULL;
	return &wo[h - 1];
}

/* ---------------------------------------------------------------- arguments */

static void text_of( MSTH *t, MSN *e, MSSCOPE *sc, MSBUF *b )
{
	MSV	v = rt_whole(t, e, sc);

	mb_init(b);
	mv_text(v, b);
	mv_drop(v);
	mb_putc(b, 0);
}

/* Letters into a variable's elements, a character each, the rest 0 */
static void put_text( MSVAR *v, INT start, const char *s, INT n )
{
	INT	i = 0, k = 0;
	UW	cp;

	while ( i < n && start + k < v->size ) {
		INT	m = ms_utf8_dec((const UB *)s + i, n - i, &cp);

		if ( m <= 0 ) break;
		i += m;
		var_set(v, start + k++, mv_num(cp));
	}
	while ( start + k < v->size ) var_set(v, start + k++, mv_num(0));
}

static void put_num( MSTH *t, MSN *e, MSSCOPE *sc, double n )
{
	INT	st;
	MSVAR	*v = rt_place(t, e, sc, &st);

	if ( v != NULL ) var_set(v, st, mv_num(n));
}

static INT err_of( ER er )
{
	if ( er >= E_OK ) return 0;
	if ( er == E_CTX ) return ERR_CHANGED;
	if ( er == E_BUSY ) return ERR_BUSY;
	if ( er == E_OACV ) return ERR_REFUSED;
	return ERR_NONE;
}

/* ---------------------------------------------------------------- WFIND */

static INT st_wfind( MSTH *t, MSN *s, MSSCOPE *sc )
{
	TS_UUID	obj, w;
	BOOL	have = FALSE;
	INT	h = 0;

	if ( s->nv < 1 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	if ( s->nv < 2 ) {
		/* the window the script is stuck on, while it is there */
		if ( ms_win.isstuck && tl_alive(&ms_win.stuck) ) h = wo_put(FALSE, &ms_win.stuck);
	} else {
		MSN	*x = s->v[1];
		MSSEG	*g = ( x->k == N_NAME ) ? th_seg(t, x, sc) : NULL;
		MSBUF	b;

		if ( g != NULL && g->fs != NULL && g->fs->isvobj ) {
			obj = g->fs->target;
			have = TRUE;
		}
		text_of(t, x, sc, &b);
		if ( !have && b.s != NULL && b.s[0] != 0 && ms_path_resolve(b.s, &obj) ) have = TRUE;
		if ( have ) {
			if ( tl_win_find(ms_tl(), &obj, NULL, &w) >= E_OK ) h = wo_put(FALSE, &w);
		} else if ( b.s != NULL && b.s[0] != 0 ) {
			/* a window's title */
			if ( tl_win_find(ms_tl(), NULL, (const UB *)b.s, &w) >= E_OK ) h = wo_put(FALSE, &w);
		}
		mb_free(&b);
	}
	put_num(t, s->v[0], sc, h);
	rt.lasterr = ( h > 0 ) ? 0 : ERR_NONE;
	return FL_NONE;
}

/* ---------------------------------------------------------------- PARTFIND */

static INT st_partfind( MSTH *t, MSN *s, MSSCOPE *sc )
{
	MSWO	*w;
	MSV	v;
	INT	h = 0, num = -1;
	MSBUF	b;
	TS_UUID	pu;

	if ( s->nv < 3 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	w = wo_of(ms_int32(rt_num(t, s->v[1], sc)), FALSE);
	v = rt_whole(t, s->v[2], sc);
	if ( v.t == V_NUM ) num = ms_int32(v.u.n);
	mv_drop(v);
	text_of(t, s->v[2], sc, &b);
	if ( w != NULL && tl_part_find(ms_tl(), &w->u, ( num >= 0 ) ? NULL : (const UB *)( ( b.s != NULL ) ? b.s : "" ),
				       num, &pu) >= E_OK ) {
		h = wo_put(TRUE, &pu);
	}
	mb_free(&b);
	put_num(t, s->v[0], sc, h);
	rt.lasterr = ( h > 0 ) ? 0 : ERR_NONE;
	return FL_NONE;
}

/* ---------------------------------------------------------------- reading */

/* A part's value read into the variable e names, with its serial */
static BOOL part_read( MSTH *t, MSN *e, MSSCOPE *sc, MSWO *p )
{
	TL_VAL	val;
	UINT	serial = 0;
	INT	st;
	MSVAR	*v;

	if ( tl_part_get(ms_tl(), &p->u, &val, &serial) < E_OK ) return FALSE;
	p->serial = serial;
	p->known = TRUE;
	v = rt_place(t, e, sc, &st);
	if ( v != NULL ) {
		if ( val.kind == TL_V_STR ) put_text(v, st, (const char *)val.str, (INT)val.len);
		else var_set(v, st, mv_num(val.num));
	}
	tl_val_free(&val);
	return TRUE;
}

static INT st_partget( MSTH *t, MSN *s, MSSCOPE *sc )
{
	MSWO	*p;

	if ( s->nv < 2 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	p = wo_of(ms_int32(rt_num(t, s->v[1], sc)), TRUE);
	rt.lasterr = ( p != NULL && part_read(t, s->v[0], sc, p) ) ? 0 : ERR_NONE;
	return FL_NONE;
}

/* ---------------------------------------------------------------- working */

static INT st_partope( MSTH *t, MSN *s, MSSCOPE *sc )
{
	MSWO	*p;
	UINT	serial;
	ER	er;

	if ( s->nv < 1 || ( s->k != S_PARTPUSH && s->nv < 2 ) ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	p = wo_of(ms_int32(rt_num(t, s->v[0], sc)), TRUE);
	if ( p == NULL ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	/* the serial it was read at, when it was */
	serial = p->known ? p->serial : 0;
	if ( s->k == S_PARTPUSH ) {
		er = tl_part_push(ms_tl(), &p->u, serial);
	} else if ( s->k == S_PARTCHOOSE ) {
		MSV	v = rt_whole(t, s->v[1], sc);
		TL_VAL	val;
		MSBUF	b;

		memset(&val, 0, sizeof(val));
		mb_init(&b);
		if ( v.t == V_NUM ) {
			val.kind = TL_V_NUM;
			val.num = ms_int32(v.u.n);
		} else {
			mv_text(v, &b);
			mb_putc(&b, 0);
			val.kind = TL_V_STR;
			val.str = (UB *)b.s;
			val.len = ( b.s != NULL ) ? (SZ)strlen(b.s) : 0;
		}
		mv_drop(v);
		er = tl_part_choose(ms_tl(), &p->u, &val, serial);
		mb_free(&b);
	} else {
		MSBUF	b;

		text_of(t, s->v[1], sc, &b);
		er = tl_part_text(ms_tl(), &p->u, (const UB *)( ( b.s != NULL ) ? b.s : "" ),
				  ( b.s != NULL ) ? (SZ)strlen(b.s) : 0, serial);
		mb_free(&b);
	}
	if ( er >= E_OK ) p->known = FALSE;	/* worked: not what was read any more */
	rt.lasterr = err_of(er);
	return FL_NONE;
}

/* ---------------------------------------------------------------- PARTWAIT */

static ER watch( INT h, MSWO *p )
{
	ER	er;

	if ( p->watched ) return E_OK;
	if ( ms_tl() == NULL ) return E_NOMEM;
	er = tl_part_watch(ms_tl(), &p->u, (UW)h);
	if ( er >= E_OK ) p->watched = TRUE;
	return er;
}

static INT st_partwait( MSTH *t, MSN *s, MSSCOPE *sc )
{
	double	tmo = ( s->a != NULL ) ? rt_num(t, s->a, sc) : -1;
	UD	begin = ms_now_ms();
	INT	h;
	MSWO	*p;
	UINT	base;
	ER	er;

	if ( s->nv < 2 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	h = ms_int32(rt_num(t, s->v[1], sc));
	p = wo_of(h, TRUE);
	if ( p == NULL ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	if ( ( er = watch(h, p) ) < E_OK ) { rt.lasterr = err_of(er); return FL_NONE; }
	base = p->told;
	rt.lasterr = 0;
	t->waiting = TRUE;
	/* a notice stirs the run: the thread looks again whenever one came */
	for ( BOOL again = FALSE; !th_stop(t) && p->told == base; again = TRUE ) {
		if ( t->brk ) { t->brk = FALSE; rt.lasterr = 2; break; }
		if ( !tl_alive(&p->u) ) { rt.lasterr = ERR_NONE; break; }
		if ( tmo == 0 || ( tmo > 0 && (double)( ms_now_ms() - begin ) >= tmo * 1000 ) ) {
			rt.lasterr = 1;
			break;
		}
		th_wait(t, th_until(begin, tmo), TRUE, again);
		p = wo_of(h, TRUE);		/* the table may have moved */
		if ( p == NULL ) break;
	}
	t->waiting = FALSE;
	if ( rt.lasterr == 0 && p != NULL && !part_read(t, s->v[0], sc, p) ) rt.lasterr = ERR_NONE;
	return FL_NONE;
}

/* ---------------------------------------------------------------- items of 〈機能〉 */

/* A line on the console, for the record of what was called */
static void say( const char *fmt, ... )
{
	char	line[160];
	va_list	ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	DLOG(APP, (const UB *)line);
}

static INT func_err( ER er )
{
	if ( er == E_LIMIT ) return ERR_FULL;
	return err_of(er);
}

static INT st_funcadd( MSTH *t, MSN *s, MSSCOPE *sc )
{
	const TS_UUID	*win = NULL;
	MSBUF		b;
	UINT		flags = 0;
	INT		h = 0, i;
	ER		er = E_PAR;

	if ( s->nv < 3 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	i = ms_int32(rt_num(t, s->v[1], sc));
	if ( i == 0 ) {
		if ( ms_win.isstuck && tl_alive(&ms_win.stuck) ) win = &ms_win.stuck;
	} else {
		MSWO	*w = wo_of(i, FALSE);

		if ( w != NULL ) win = &w->u;
	}
	if ( s->nv >= 4 ) {
		INT	x = ms_int32(rt_num(t, s->v[3], sc));

		if ( x & 1 ) flags |= TL_F_CHANGES;
		if ( x & 2 ) flags |= TL_F_SELECTION;
	}
	text_of(t, s->v[2], sc, &b);
	if ( win != NULL && b.s != NULL && b.s[0] != 0 ) {
		/* the same name on the same window: the item already put */
		h = tl_func_find(ms_tl(), win, (const UB *)b.s);
		er = ( h > 0 ) ? E_OK : E_NOMEM;
		if ( h == 0 && ms_tl() != NULL ) {
			char	us[40];
			UB	code[OB_FN_CODE_MAX];

			ms_uuid_str(&ms_win.fig, us);
			/* the end of the script's UUID (its random part) and a count */
			snprintf((char *)code, sizeof(code), "ms%.12s.%u", us + 24, ++fcodes);
			er = tl_func_add(ms_tl(), win, (const UB *)b.s, flags, code, 0, &h);
			say("microscript: item %s put (%d)\n", ( tl_func_name(ms_tl(), h, NULL) != NULL )
			    ? (const char *)tl_func_name(ms_tl(), h, NULL) : b.s, (INT)er);
			if ( er < E_OK ) h = 0;
		}
	}
	mb_free(&b);
	put_num(t, s->v[0], sc, h);
	rt.lasterr = ( win == NULL ) ? ERR_NONE : func_err(er);
	return FL_NONE;
}

static INT st_funcdel( MSTH *t, MSN *s, MSSCOPE *sc )
{
	if ( s->nv < 1 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	rt.lasterr = func_err(tl_func_del(ms_tl(), ms_int32(rt_num(t, s->v[0], sc))));
	return FL_NONE;
}

static INT st_funcwait( MSTH *t, MSN *s, MSSCOPE *sc )
{
	double	tmo = ( s->a != NULL ) ? rt_num(t, s->a, sc) : -1;
	UD	begin = ms_now_ms();
	INT	h, got = 0;
	BOOL	again = FALSE;
	TS_UUID	win;

	if ( s->nv < 2 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	h = ms_int32(rt_num(t, s->v[1], sc));
	if ( tl_func_name(ms_tl(), h, NULL) == NULL ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	rt.lasterr = 0;
	t->waiting = TRUE;
	while ( !th_stop(t) ) {
		INT	call = 0, no = 0;
		ER	opened = E_OK;

		if ( tl_func_take(ms_tl(), h, &call) >= E_OK ) {
			(void)tl_func_info(ms_tl(), call, &no, &opened);
			got = call;
			say("microscript: call %d taken (%d)\n", no, (INT)opened);
			break;
		}
		if ( t->brk ) { t->brk = FALSE; rt.lasterr = 2; break; }
		if ( tl_func_name(ms_tl(), h, &win) == NULL || !tl_alive(&win) ) { rt.lasterr = ERR_NONE; break; }
		if ( tmo == 0 || ( tmo > 0 && (double)( ms_now_ms() - begin ) >= tmo * 1000 ) ) {
			rt.lasterr = 1;
			break;
		}
		th_wait(t, th_until(begin, tmo), TRUE, again);
		again = TRUE;
	}
	t->waiting = FALSE;
	put_num(t, s->v[0], sc, got);
	return FL_NONE;
}

static INT st_functext( MSTH *t, MSN *s, MSSCOPE *sc )
{
	UB	*txt = NULL;
	SZ	len = 0;
	INT	st;
	MSVAR	*v;
	ER	er;

	if ( s->nv < 2 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	er = tl_func_text(ms_tl(), ms_int32(rt_num(t, s->v[1], sc)), &txt, &len);
	if ( er >= E_OK && ( v = rt_place(t, s->v[0], sc, &st) ) != NULL ) put_text(v, st, (const char *)txt, (INT)len);
	free(txt);
	rt.lasterr = err_of(er);
	return FL_NONE;
}

static INT st_funcend( MSTH *t, MSN *s, MSSCOPE *sc )
{
	INT	c, r = 0, no = 0;

	if ( s->nv < 1 ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	c = ms_int32(rt_num(t, s->v[0], sc));
	if ( tl_func_info(ms_tl(), c, &no, NULL) < E_OK ) { rt.lasterr = ERR_NONE; return FL_NONE; }
	if ( s->nv >= 2 ) r = ms_int32(rt_num(t, s->v[1], sc));
	(void)tl_func_end(ms_tl(), c, ( r == 0 ) ? E_OK : E_ABORT);
	say("microscript: call %d ended (%d)\n", no, r);
	rt.lasterr = 0;
	return FL_NONE;
}

/* ---------------------------------------------------------------- the run time's side */

INT ms_win_exec( MSTH *t, MSN *s, MSSCOPE *sc )
{
	switch ( s->k ) {
	case S_WFIND:		return st_wfind(t, s, sc);
	case S_PARTFIND:	return st_partfind(t, s, sc);
	case S_PARTGET:		return st_partget(t, s, sc);
	case S_PARTPUSH: case S_PARTCHOOSE: case S_PARTTEXT:
		return st_partope(t, s, sc);
	case S_PARTWAIT:	return st_partwait(t, s, sc);
	case S_FUNCADD:		return st_funcadd(t, s, sc);
	case S_FUNCDEL:		return st_funcdel(t, s, sc);
	case S_FUNCWAIT:	return st_funcwait(t, s, sc);
	case S_FUNCTEXT:	return st_functext(t, s, sc);
	case S_FUNCEND:		return st_funcend(t, s, sc);
	}
	return FL_NONE;
}

BOOL ms_win_notice( const T_OBNTM *m )
{
	TL_EVT	e;
	INT	i;

	if ( tl == NULL || !tl_notice(tl, m, (SZ)sizeof(*m), &e) ) return FALSE;
	switch ( e.type ) {
	case TL_E_CHANGE:
	case TL_E_RELEASE:
		i = (INT)e.tag - 1;
		if ( i >= 0 && i < nwo ) wo[i].told++;
		break;
	case TL_E_FUNC: {
		const UB *nm = tl_func_name(tl, e.item, NULL);

		say("microscript: call %d of %s told\n", e.call, ( nm != NULL ) ? (const char *)nm : "");
		break;
	}
	}
	return TRUE;
}

void ms_win_end( void )
{
	/* every call not ended ended, every item taken off, every watch let go */
	if ( tl != NULL ) tl_close(tl);
	if ( fcodes > 0 ) say("microscript: items of 機能 taken off\n");
	tl = NULL;
	fcodes = 0;
	free(wo);
	wo = NULL;
	nwo = wocap = 0;
}
