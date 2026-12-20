/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route_mgr.c
 *	お回しマネージャ: the routes under way taken step by step (route.h)
 *
 *	tacl started with "--manager" when the person's session starts. It
 *	reads the person's 「お回しの一覧」, and for every route on it that
 *	is under way ("state" "run") takes the step it is at as far as it
 *	goes now: a move, a link or a branch at once, a wait until its time,
 *	a script by starting another tacl on it (`tacl --step <route> <n>`)
 *	and waiting for that process to end (OB_E_EXIT of its object), a
 *	person's answer on a standard panel. It holds no V8 of its own.
 *
 *	A route is taken on only while its pins fit (route.h): what its
 *	person allowed when they started it -- its steps, its links and every
 *	script a step runs, with what each declares, sealed with their key.
 *	A route that does not fit is stopped where it is, the reason logged
 *	and told on a notice, until its person starts it again.
 *
 *	Record 2 is written before a step starts ("run"), when it has ended
 *	(its result), and when the route goes on to the next (route.h): a
 *	route found with a step "run" that no process of this manager is
 *	running -- the machine or the manager went down under it -- has that
 *	step started again from its beginning.
 *
 *	Everything that may move a route on is a notice on one channel: the
 *	list written (a route started from its window), a route's records
 *	written (its window stopped, skipped or redid a step; a step's tacl
 *	wrote its end), a step's process ended, a panel answered. Each wakes
 *	the loop, which looks at every route again; the nearest due time is
 *	how long it waits when nothing comes.
 */

#if __has_include("tacl_ids.h")
#include "tacl_ids.h"
#endif
#include <stdarg.h>
#include <ts/tacl.h>
#include <ts/dtreq.h>
#include "../dtask.h"
#include "route_int.h"

#ifndef TACL_PROG_UUID
#define TACL_PROG_UUID	""
#endif

#define MAX_ROUTES	64
#define MAX_KIDS	32
#define MAX_ASKS	8
#define POLL_MS		60000		/* looked at again at least this often */
#define CHANGED_MS	2000		/* a wait for an object's change looks this often */
#define SCAN_MS		30000		/* the routes other users put to this one looked for this often */
#define NOTE_LOOK_MS	1000		/* the desktop's answer to a notice looked for this often */
#define GUARD_STEPS	256		/* steps taken at once at most, a branch that loops back */

#define PN_ASK		2		/* the person's panel: the question, a remark, two buttons */
#define P_ASK_TEXT	1
#define P_ASK_REMARK	2
#define B_APPROVE	11
#define B_RETURN	12

/* What became of a step taken */
#define SR_WAIT		0
#define SR_DONE		1
#define SR_FAILED	2
#define SR_AGAIN	3		/* started again from its beginning */
#define SR_HALT		4		/* not to run as it is: the route stopped (its pins, route.h) */

typedef struct {
	BOOL	used;
	TS_UUID	route;
	ID	key;			/* the route watched (OB_E_CHANGE, OB_E_DELETE) */
	BOOL	seen;			/* on the list this round */
} RWATCH;

typedef struct {
	BOOL	used;
	TS_UUID	route;
	INT	step;
	TS_UUID	proc;
	ID	key;			/* the process watched (OB_E_EXIT) */
} RKID;

typedef struct {
	BOOL	used;
	TS_UUID	route;
	INT	step;
	UI	ui;
	BOOL	other;			/* a route of another user's put to this one */
} RASK;

/*
 * A step another user's route puts to this one, told on a notice of the
 * desktop's (通知, DT_RQ_NOTIFY): shown, opened (its panel up) or closed
 */
#define NT_SHOWN	0
#define NT_OPEN		1
#define NT_CLOSED	2

typedef struct {
	BOOL	used;
	TS_UUID	route;
	INT	step;
	UINT	seq;			/* the request's, which its answers carry */
	INT	state;			/* NT_* */
	char	ask[256];
} RNOTE;

/* A step this manager began, as against one it found under way */
typedef struct {
	BOOL	used;
	TS_UUID	route;
	INT	step;
} RBEGUN;

LOCAL UI	base;			/* the channel every notice comes to */
LOCAL TS_UUID	base_ch;
LOCAL ID	list_key;
LOCAL RWATCH	watch[MAX_ROUTES];
LOCAL RKID	kid[MAX_KIDS];
LOCAL RASK	ask[MAX_ASKS];
LOCAL RBEGUN	begun[MAX_ROUTES];
/* A part a wait step watches (tl_part_watch): its changes wake the loop */
typedef struct {
	BOOL	used;
	TS_UUID	route;
	INT	step;
	TS_UUID	part;
} RPART;

LOCAL UD	wake_at;		/* ui_now's ms: the nearest due, 0 none */
LOCAL BOOL	ending;
LOCAL TL	*tl;			/* the parts of other programs' windows (lib/libtacl) */
LOCAL RPART	parts[MAX_ROUTES];
LOCAL INT	fresh_said;		/* the step whose watch of a part was said last */
LOCAL RNOTE	notes[MAX_ASKS * 2];
LOCAL TS_UUID	note_ch;		/* where the desktop answers the notices */
LOCAL ID	note_key;
LOCAL UINT	note_seq;
LOCAL UD	scan_at;		/* ui_now ms: when the routes put to this user are looked for again */
LOCAL TS_UUID	me;			/* the user this manager acts for */

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b );
LOCAL void rlog( ID key, CONST char *fmt, ... );

LOCAL void part_drop( RPART *p )
{
	if ( tl != NULL ) (void)tl_part_unwatch(tl, &p->part);
	memset(p, 0, sizeof(*p));
}

/* The part a route's wait watches: let go once the step is no longer the one under way */
LOCAL void part_check( CONST TS_UUID *r, CONST RSTATE *st )
{
	INT	i;

	for ( i = 0; i < MAX_ROUTES; i++ ) {
		if ( !parts[i].used || !same(&parts[i].route, r) ) continue;
		if ( strcmp(st->state, RT_RUN) != 0 || parts[i].step != st->cur || st->cur < 1 || st->cur > st->n
		  || strcmp(st->s[st->cur - 1].status, ROUTE_ST_RUN) != 0 ) {
			part_drop(&parts[i]);
		}
	}
}

/* The part watched for the step: its changes told on the channel */
LOCAL void part_watch( CONST TS_UUID *r, INT step, CONST TS_UUID *part )
{
	INT	i, free_at = -1;

	for ( i = 0; i < MAX_ROUTES; i++ ) {
		if ( parts[i].used && same(&parts[i].route, r) ) {
			if ( parts[i].step == step && same(&parts[i].part, part) ) return;
			part_drop(&parts[i]);
		}
		if ( !parts[i].used && free_at < 0 ) free_at = i;
	}
	if ( free_at < 0 || tl_part_watch(tl, part, (UW)( free_at + 1 )) < E_OK ) return;
	parts[free_at].used = TRUE;
	parts[free_at].route = *r;
	parts[free_at].step = step;
	parts[free_at].part = *part;
}

/* rt_now's ms ahead turned into the monotonic clock's, for the wait */
LOCAL void wake_in( UD ms )
{
	UD	at = ui_now() + ms;

	if ( wake_at == 0 || at < wake_at ) wake_at = at;
}

LOCAL void wake_on( UD when )
{
	UD	now = rt_now();

	wake_in(( when > now ) ? when - now : 0);
}

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( memcmp(a, b, sizeof(TS_UUID)) == 0 );
}

LOCAL ID watch_obj( CONST TS_UUID *u, UINT ev )
{
	T_OBNTF	req;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);

	if ( k <= 0 ) return 0;
	memset(&req, 0, sizeof(req));
	req.events = ev;
	if ( ob_ntf_evt(k, OB_REC_ANY, &req, base.port) <= 0 ) {
		ob_cls_obj(k);
		return 0;
	}
	return k;
}

/* ---------------------------------------------------------------- the tables */

LOCAL BOOL was_begun( CONST TS_UUID *r, INT step )
{
	INT	i;

	for ( i = 0; i < MAX_ROUTES; i++ ) {
		if ( begun[i].used && begun[i].step == step && same(&begun[i].route, r) ) return TRUE;
	}
	return FALSE;
}

LOCAL void set_begun( CONST TS_UUID *r, INT step )
{
	INT	i, free_at = -1;

	for ( i = 0; i < MAX_ROUTES; i++ ) {
		if ( begun[i].used && same(&begun[i].route, r) ) {
			begun[i].step = step;		/* one step of a route under way at a time */
			return;
		}
		if ( !begun[i].used && free_at < 0 ) free_at = i;
	}
	if ( free_at >= 0 ) {
		begun[free_at].used = TRUE;
		begun[free_at].route = *r;
		begun[free_at].step = step;
	}
}

LOCAL void forget_route( CONST TS_UUID *r )
{
	INT	i;

	for ( i = 0; i < MAX_ROUTES; i++ ) {
		if ( begun[i].used && same(&begun[i].route, r) ) begun[i].used = FALSE;
	}
}

LOCAL RKID *kid_of( CONST TS_UUID *r )
{
	INT	i;

	for ( i = 0; i < MAX_KIDS; i++ ) {
		if ( kid[i].used && same(&kid[i].route, r) ) return &kid[i];
	}
	return NULL;
}

LOCAL void kid_drop( RKID *k, BOOL end_it )
{
	if ( end_it ) (void)ob_del_obj(&k->proc);	/* deleting a process's object ends it */
	if ( k->key > 0 ) ob_cls_obj(k->key);
	memset(k, 0, sizeof(*k));
}

LOCAL BOOL kid_add( CONST TS_UUID *r, INT step, CONST TS_UUID *proc )
{
	INT	i;

	for ( i = 0; i < MAX_KIDS; i++ ) {
		if ( kid[i].used ) continue;
		kid[i].used = TRUE;
		kid[i].route = *r;
		kid[i].step = step;
		kid[i].proc = *proc;
		kid[i].key = watch_obj(proc, OB_E_EXIT | OB_E_DELETE);
		return TRUE;
	}
	return FALSE;
}

LOCAL BOOL alive( CONST TS_UUID *proc )
{
	T_OBREF	r;

	return (BOOL)( ob_ref_obj(proc, &r) >= E_OK );
}

LOCAL RASK *ask_of( CONST TS_UUID *r )
{
	INT	i;

	for ( i = 0; i < MAX_ASKS; i++ ) {
		if ( ask[i].used && same(&ask[i].route, r) ) return &ask[i];
	}
	return NULL;
}

LOCAL void ask_drop( RASK *a )
{
	ui_close(&a->ui);
	memset(a, 0, sizeof(*a));
}

/* ---------------------------------------------------------------- the steps */

/* Record 0's link n's object; FALSE when there is none */
LOCAL BOOL link_of( ID key, INT n, TS_UUID *u )
{
	return (BOOL)( n > 0 && rt_link(key, n, u) >= E_OK );
}

/* The process of tacl started on the step: its object's UUID into proc */
LOCAL ER spawn( CONST TS_UUID *r, INT step, char *proc )
{
	T_OBCRE	c;
	TS_UUID	prog, pu;
	char	arg[96], rt[40];
	ER	er;

	if ( TACL_PROG_UUID[0] == 0 || ui_uuid(TACL_PROG_UUID, &prog) < E_OK ) return E_NOEXS;
	rt_uuid_text(r, rt);
	snprintf(arg, sizeof(arg), "--step %s %d", rt, step);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = arg;
	c.argsz = (SZ)strlen(arg) + 1;
	er = ob_cre_obj(&c, &pu);
	if ( er < E_OK ) return er;
	rt_uuid_text(&pu, proc);
	(void)kid_add(r, step, &pu);
	return E_OK;
}

/* The person's panel put up for a step that asks them */
LOCAL ER ask_open( CONST TS_UUID *r, INT step, CONST char *question )
{
	INT	i;
	ER	er;

	for ( i = 0; i < MAX_ASKS && ask[i].used; i++ ) ;
	if ( i >= MAX_ASKS ) return E_LIMIT;
	ui_attr(UI_ATTR_HIDDEN);		/* filled hidden, and shown once (ui_reveal) */
	er = ui_open_on(&ask[i].ui, &base, ROUTE_BOX, PN_ASK, wm_new_x(240), wm_new_y(160));
	if ( er < E_OK ) return er;
	ask[i].used = TRUE;
	ask[i].route = *r;
	ask[i].step = step;
	ui_set_text(&ask[i].ui, P_ASK_TEXT, question);
	ui_focus(&ask[i].ui, P_ASK_REMARK);
	ui_reveal(&ask[i].ui);
	return E_OK;
}

/* Two JSON values the same, blanks outside strings not counted */
LOCAL BOOL json_same( CONST char *a, CONST char *b )
{
	BOOL	sa = FALSE, sb = FALSE;
	char	pa = 0, pb = 0;

	for ( ;; ) {
		while ( !sa && ( *a == ' ' || *a == '\t' || *a == '\n' || *a == '\r' ) ) a++;
		while ( !sb && ( *b == ' ' || *b == '\t' || *b == '\n' || *b == '\r' ) ) b++;
		if ( *a == 0 || *b == 0 ) return (BOOL)( *a == *b );
		if ( *a != *b ) return FALSE;
		if ( *a == '"' && pa != '\\' ) sa = (BOOL)!sa;
		if ( *b == '"' && pb != '\\' ) sb = (BOOL)!sb;
		pa = *a;
		pb = *b;
		a++;
		b++;
	}
}

/* The updateDate of an object, as rt_now's ms; 0 when it is not read */
LOCAL UD updated( CONST TS_UUID *u )
{
	UB	b[48];
	SZ	asz = 0;
	UD	ms = 0;
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);

	if ( key <= 0 ) return 0;
	if ( ob_get_atv(key, (CONST UB *)"updateDate", b, sizeof(b) - 1, &asz) >= E_OK ) {
		b[asz] = 0;
		/* the value as JSON text: its quotes passed over */
		(void)rt_time((CONST char *)( b[0] == '"' ? b + 1 : b ), &ms);
	}
	ob_cls_obj(key);
	return ms;
}

/* A part's value the same as a JSON value: a number as a number, letters as a string */
LOCAL BOOL value_is( CONST TL_VAL *v, CONST char *json )
{
	T_JSON	j;
	D	n;
	UB	*s;
	INT	len;
	BOOL	yes = FALSE;

	if ( js_parse((CONST UB *)json, (INT)strlen(json), &j) < E_OK ) return FALSE;
	if ( v->kind == TL_V_NUM ) return (BOOL)( js_num(&j, &n) >= E_OK && n == v->num );
	if ( js_type(&j) != JS_STRING ) return FALSE;
	s = (UB *)malloc((size_t)j.len + 1);
	if ( s == NULL ) return FALSE;
	len = js_str(&j, s, j.len + 1);
	yes = (BOOL)( len >= 0 && (SZ)len == v->len && memcmp(s, v->str, (size_t)len) == 0 );
	free(s);
	return yes;
}

/*
 * A wait for a part of another program's window: the window by the
 * object it shows (record 0's link "in") or by its title ("title"), the
 * part by its name ("part") or its number in its panel ("index"). With
 * "equals" the step ends when the part holds that value; without, when
 * its value changes after the step began (its change serial, kept as
 * "mark"). A window or a part not there yet is looked for again; one
 * there is watched (tl_part_watch), its changes waking the loop.
 */
LOCAL INT wait_part( ID key, CONST TS_UUID *r, CONST T_JSON *step, INT n, RSTEP *s, CONST char *pname )
{
	TS_UUID	shows, win, part;
	TL_VAL	v;
	UINT	ser = 0;
	char	title[128], *eq, msg[160];
	BOOL	by_obj, done = FALSE;
	RTBUF	b;

	if ( tl == NULL ) {
		rs_set(&s->error, "ほかのウインドウの部品を見られません");
		return SR_FAILED;
	}
	by_obj = link_of(key, rt_num(step, "in", 0), &shows);
	rt_str(step, "title", title, sizeof(title), "");
	if ( !by_obj && title[0] == 0 ) {
		rs_set(&s->error, "見るウインドウが書いてありません");
		return SR_FAILED;
	}
	if ( tl_win_find(tl, by_obj ? &shows : NULL, ( title[0] != 0 ) ? (CONST UB *)title : NULL, &win) < E_OK
	  || tl_part_find(tl, &win, ( pname[0] != 0 ) ? (CONST UB *)pname : NULL, rt_num(step, "index", -1), &part) < E_OK ) {
		wake_in(CHANGED_MS);		/* not up yet */
		return SR_WAIT;
	}
	memset(&v, 0, sizeof(v));
	if ( tl_part_get(tl, &part, &v, &ser) < E_OK ) {
		wake_in(CHANGED_MS);
		return SR_WAIT;
	}
	eq = rt_raw(step, "equals");
	if ( eq != NULL ) {
		done = value_is(&v, eq);
	} else if ( s->mark == 0 ) {
		s->mark = ser;			/* what it holds as the step begins */
	} else {
		done = (BOOL)( ser != s->mark );
	}
	free(eq);
	if ( done ) {
		memset(&b, 0, sizeof(b));
		rt_buf_str(&b, "{\"value\":");
		if ( v.kind == TL_V_NUM ) rt_buf_fmt(&b, "%d", v.num);
		else rt_buf_json(&b, ( v.str != NULL ) ? (CONST char *)v.str : "");
		rt_buf_str(&b, "}");
		rs_set(&s->result, b.s);
		rt_buf_free(&b);
	} else {
		part_watch(r, n, &part);
		snprintf(msg, sizeof(msg), "tacl route: step %d watches a part\n", n);
		if ( fresh_said != n ) rt_say("%s", msg);
		fresh_said = n;
	}
	tl_val_free(&v);
	return done ? SR_DONE : SR_WAIT;
}

/*
 * The answer of the user a person step is put to, out of record 4: what
 * it was (SR_DONE approved, SR_FAILED sent back) with its result and
 * how it is logged, record 4 emptied; SR_WAIT none yet. Only an answer
 * to this step by that user counts: record 4 is all they may write.
 */
LOCAL INT answer_of( ID key, INT n, CONST char *who, RSTEP *s )
{
	UB	*text = NULL;
	T_JSON	root, ap;
	RTBUF	b;
	char	by[40], *remark;
	BOOL	yes;

	if ( rt_answer_rec(key, &text, &root) < E_OK || rt_num(&root, "step", 0) != n
	  || js_get(&root, "approved", &ap) < E_OK || js_get_str(&root, "by", (UB *)by, sizeof(by)) <= 0
	  || strcmp(by, who) != 0 ) {
		free(text);
		return SR_WAIT;
	}
	yes = js_bool(&ap, FALSE);
	remark = (char *)malloc((size_t)root.len + 1);
	if ( remark == NULL || js_get_str(&root, "remark", (UB *)remark, root.len + 1) < 0 ) {
		if ( remark != NULL ) remark[0] = 0;
	}
	memset(&b, 0, sizeof(b));
	rt_buf_fmt(&b, "{\"approved\":%s,\"by\":", yes ? "true" : "false");
	rt_buf_json(&b, by);
	rt_buf_str(&b, ",\"remark\":");
	rt_buf_json(&b, ( remark != NULL ) ? remark : "");
	rt_buf_str(&b, "}");
	rs_set(&s->result, b.s);
	rs_set(&s->error, yes ? NULL : "差し戻されました");
	rlog(key, "手順%dを利用者 %s が%sしました: %s", n, by, yes ? "承認" : "差し戻", ( remark != NULL ) ? remark : "");
	rt_say("tacl route: step %d %s by %s\n", n, yes ? "approved" : "sent back", by);
	(void)rt_ask_clear(key);
	rt_buf_free(&b);
	free(remark);
	free(text);
	return yes ? SR_DONE : SR_FAILED;
}

/*
 * A step "run" taken as far as it goes now: SR_WAIT with what it waits
 * for watched, SR_DONE or SR_FAILED with its result or error written in
 * s, SR_AGAIN when it was found under way without its process and is to
 * start again. fresh: it was begun just now.
 */
LOCAL INT run_step( ID key, CONST TS_UUID *r, CONST T_JSON *root, CONST T_JSON *step, INT n, RSTATE *st,
		    BOOL fresh )
{
	RSTEP	*s = &st->s[n - 1];
	char	kind[16], t[64], msg[160];
	TS_UUID	doc, to, from;
	UD	now = rt_now(), when;
	RKID	*k;
	ER	er;

	rt_str(step, "kind", kind, sizeof(kind), "");
	if ( strcmp(kind, "script") == 0 ) {
		if ( fresh ) {
			TS_UUID	su;
			char	why[256];

			/* the script and what it declares as its person allowed when the route began */
			if ( !link_of(key, rt_num(step, "script", 0), &su) ) {
				rs_set(&s->error, "台本の仮身がありません");
				return SR_FAILED;
			}
			if ( route_pin_check(r, &su, NULL, why, sizeof(why)) < E_OK ) {
				rs_set(&s->error, why);
				return SR_HALT;
			}
			k = kid_of(r);
			if ( k != NULL ) kid_drop(k, TRUE);	/* one step of a route at a time */
			er = spawn(r, n, s->proc);
			if ( er < E_OK ) {
				snprintf(msg, sizeof(msg), "tacl を起動できませんでした(%d)", (int)er);
				rs_set(&s->error, msg);
				return SR_FAILED;
			}
			rt_say("tacl route: step %d started tacl %s\n", n, s->proc);
			return SR_WAIT;
		}
		k = kid_of(r);
		if ( k != NULL && k->step == n && alive(&k->proc) ) return SR_WAIT;
		if ( k == NULL && s->proc[0] != 0 ) {
			TS_UUID	pu;

			/* found under way: its tacl may still be running */
			if ( ui_uuid(s->proc, &pu) >= E_OK && alive(&pu) ) {
				(void)kid_add(r, n, &pu);
				set_begun(r, n);
				return SR_WAIT;
			}
		}
		if ( k != NULL ) kid_drop(k, FALSE);
		if ( !was_begun(r, n) ) return SR_AGAIN;
		rs_set(&s->error, "tacl が結果を書かずに終わりました");
		return SR_FAILED;
	}
	if ( !fresh && !was_begun(r, n) && strcmp(kind, "wait") != 0 && strcmp(kind, "person") != 0 ) {
		return SR_AGAIN;		/* a step of no time cut in the middle: again */
	}
	if ( strcmp(kind, "wait") == 0 ) {
		if ( !fresh && !was_begun(r, n) ) return SR_AGAIN;
		rt_str(step, "part", t, sizeof(t), "");
		if ( t[0] != 0 || rt_num(step, "index", 0) > 0 ) return wait_part(key, r, step, n, s, t);
		rt_str(step, "at", t, sizeof(t), "");
		if ( t[0] != 0 ) {
			if ( !rt_time(t, &when) ) {
				rs_set(&s->error, "待つ時刻が読めません");
				return SR_FAILED;
			}
			if ( now >= when ) return SR_DONE;
			wake_on(when);
			return SR_WAIT;
		}
		rt_str(step, "after", t, sizeof(t), "");
		if ( t[0] != 0 ) {
			UD	d;

			if ( !rt_dur(t, &d) ) {
				rs_set(&s->error, "待つ時間が読めません");
				return SR_FAILED;
			}
			if ( now >= s->start + d ) return SR_DONE;
			wake_on(s->start + d);
			return SR_WAIT;
		}
		if ( link_of(key, rt_num(step, "changed", 0), &doc) ) {
			UD	u = updated(&doc);

			if ( u > s->start ) return SR_DONE;
			wake_in(CHANGED_MS);
			return SR_WAIT;
		}
		rs_set(&s->error, "何を待つかが書いてありません");
		return SR_FAILED;
	}
	if ( strcmp(kind, "move") == 0 || strcmp(kind, "link") == 0 ) {
		INT	tn = rt_num(step, "to", 0), fn = rt_num(step, "from", 0), taken = 0;

		if ( !link_of(key, rt_num(step, "doc", rt_num(root, "doc", 1)), &doc) ) {
			rs_set(&s->error, "書類の仮身がありません");
			return SR_FAILED;
		}
		if ( !link_of(key, tn, &to) ) {
			rs_set(&s->error, "移す先の仮身がありません");
			return SR_FAILED;
		}
		/*
		 * A move puts the link in the box it goes to before it takes it
		 * out of the one it was in, and puts none where there is one
		 * already: a manager stopped between the two (the power going
		 * off) leaves the paper in a box, and the step done again after
		 * the restart takes it out of the first box without a second
		 * link in the other.
		 */
		if ( strcmp(kind, "move") == 0 && fn <= 0 ) fn = st->at;
		if ( strcmp(kind, "link") == 0 || ( fn != tn && !rt_doc_has(&to, &doc) ) ) {
			er = rt_doc_put(&to, &doc);
			if ( er < E_OK ) {
				snprintf(msg, sizeof(msg), "仮身を置けませんでした(%d)", (int)er);
				rs_set(&s->error, msg);
				return SR_FAILED;
			}
		}
		if ( strcmp(kind, "move") == 0 && fn > 0 && fn != tn && link_of(key, fn, &from) ) {
			er = rt_doc_take(&from, &doc, &taken);
			if ( er < E_OK ) {
				snprintf(msg, sizeof(msg), "移す元から仮身を外せませんでした(%d)", (int)er);
				rs_set(&s->error, msg);
				return SR_FAILED;
			}
		}
		st->at = tn;
		snprintf(msg, sizeof(msg), "{\"to\":%d,\"taken\":%d}", tn, taken);
		rs_set(&s->result, msg);
		return SR_DONE;
	}
	if ( strcmp(kind, "branch") == 0 ) {
		INT	of = rt_num(step, "of", n - 1), go;
		char	want[16], *eq = rt_raw(step, "equals");
		BOOL	yes = FALSE;

		if ( of < 1 || of > st->n ) {
			free(eq);
			rs_set(&s->error, "分かれ道の見る手順がありません");
			return SR_FAILED;
		}
		rt_str(step, "status", want, sizeof(want), "");
		if ( want[0] != 0 ) {
			yes = (BOOL)( strcmp(st->s[of - 1].status, want) == 0 );
		} else if ( eq != NULL ) {
			yes = (BOOL)( st->s[of - 1].result != NULL && json_same(st->s[of - 1].result, eq) );
		} else {
			yes = (BOOL)( strcmp(st->s[of - 1].status, ROUTE_ST_DONE) == 0 );
		}
		free(eq);
		go = rt_num(step, yes ? "then" : "else", n + 1);
		snprintf(msg, sizeof(msg), "{\"next\":%d,\"taken\":%s}", go, yes ? "true" : "false");
		rs_set(&s->result, msg);
		return SR_DONE;
	}
	if ( strcmp(kind, "person") == 0 ) {
		char	q[256], who[40], mine[40];
		TS_UUID	wu;

		rt_str(step, "who", who, sizeof(who), "");
		rt_uuid_text(&me, mine);
		if ( who[0] != 0 && strcmp(who, mine) != 0 ) {
			/*
			 * another user: leave to read the route and write how it
			 * went given to them while the step waits; their manager
			 * finds it and tells them (scan_asks). Nothing of theirs
			 * is written.
			 */
			if ( ts_str_to_uuid(who, &wu) < E_OK ) {
				rs_set(&s->error, "回す相手の利用者が読めません");
				return SR_FAILED;
			}
			if ( strcmp(s->who, who) != 0 ) {
				rt_str(step, "ask", q, sizeof(q), "この書類を承認しますか");
				er = rt_ask_put(key, n, who, q);
				if ( er >= E_OK ) er = rt_acl_user(r, &wu, OB_OP_R | OB_OP_WRITE);
				if ( er < E_OK ) {
					(void)rt_ask_clear(key);
					snprintf(msg, sizeof(msg), "相手の利用者に読む権利を渡せませんでした(%d)", (int)er);
					rs_set(&s->error, msg);
					return SR_FAILED;
				}
				snprintf(s->who, sizeof(s->who), "%s", who);
				(void)rs_store(key, st);
				rlog(key, "手順%dを利用者 %s に回しました", n, who);
				rt_say("tacl route: step %d asks %s\n", n, who);
			} else {
				INT	got = answer_of(key, n, who, s);

				if ( got != SR_WAIT ) return got;
			}
			set_begun(r, n);
			return SR_WAIT;
		}
		if ( ask_of(r) == NULL ) {
			rt_str(step, "ask", q, sizeof(q), "この書類を承認しますか");
			er = ask_open(r, n, q);
			if ( er < E_OK ) {
				snprintf(msg, sizeof(msg), "承認のパネルを出せませんでした(%d)", (int)er);
				rs_set(&s->error, msg);
				return SR_FAILED;
			}
		}
		set_begun(r, n);
		return SR_WAIT;
	}
	snprintf(msg, sizeof(msg), "知らない種類の手順です: %s", kind);
	rs_set(&s->error, msg);
	return SR_FAILED;
}

/* The name a step is shown by, for the log and the card */
LOCAL void step_name( CONST T_JSON *steps, INT n, char *out, INT max )
{
	T_JSON	step;

	if ( rt_step_at(steps, n, &step) ) rt_step_name(&step, n, out, max);
	else snprintf(out, (size_t)max, "手順%d", n);
}

LOCAL void rlog( ID key, CONST char *fmt, ... )
{
	char	s[320];
	va_list	ap;

	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	(void)rt_log_key(key, s);
}

/* The leave a step put to another user gave them on the route taken back, the step's "who" and question with it */
LOCAL void let_go_who( ID key, CONST TS_UUID *r, RSTEP *s )
{
	TS_UUID	wu;

	if ( s->who[0] == 0 ) return;
	if ( ts_str_to_uuid(s->who, &wu) >= E_OK ) (void)rt_acl_user(r, &wu, 0);
	(void)rt_ask_clear(key);
	s->who[0] = 0;
}

/* The card in a paper that is a text or a figure, shown as the route stands */
LOCAL void card( ID key, CONST TS_UUID *r, CONST T_JSON *root, CONST T_JSON *steps, RSTATE *st )
{
	TS_UUID	doc;
	char	name[160], sn[96], was[40];

	if ( !link_of(key, rt_num(root, "doc", 1), &doc) || !rt_doc_is_paper(&doc) ) return;
	if ( strcmp(st->state, RT_DONE) == 0 ) {
		snprintf(name, sizeof(name), "回覧済み");
	} else {
		step_name(steps, st->cur, sn, sizeof(sn));
		snprintf(name, sizeof(name), "%s: %s",
			 strcmp(st->state, RT_RUN) == 0 ? "回覧中" : strcmp(st->state, RT_FAILED) == 0 ? "回覧失敗" : "回覧停止",
			 sn);
	}
	snprintf(was, sizeof(was), "%s", st->card);
	if ( rt_card(&doc, r, st->card, name) >= E_OK && strcmp(was, st->card) != 0 ) {
		(void)rs_store(key, st);
	}
}

/* What advance answers */
#define AD_KEEP		0		/* under way */
#define AD_LEAVE	1		/* not under way: off the list */
#define AD_GONE		2		/* there is no such route */

/*
 * A route taken as far as it goes now. Record 2 is written at each turn:
 * before a step (run), after it (its end), and the route moved on.
 */
LOCAL INT advance( CONST TS_UUID *r )
{
	T_JSON	root, steps, step;
	RSTATE	st;
	UB	*text = NULL;
	ID	key;
	INT	nsteps, guard, n, res, was_cur;
	char	sn[96], was_state[8], rtxt[40], kind[16];
	RKID	*k;
	RASK	*a;
	BOOL	fresh;
	char	*stop_why = NULL;

	key = rt_open(r);
	if ( key < E_OK ) return ( key == E_NOEXS ) ? AD_GONE : AD_KEEP;
	rt_uuid_text(r, rtxt);
	(void)rt_path(key, &text, &root);
	nsteps = rt_steps(&root, &steps);
	rs_init(&st);
	if ( rs_load(key, &st) < E_OK || rs_size(&st, nsteps) < E_OK ) {
		free(text);
		rs_free(&st);
		ob_cls_obj(key);
		return AD_KEEP;
	}
	was_cur = st.cur;
	snprintf(was_state, sizeof(was_state), "%s", st.state);

	/*
	 * Taken on only as its person allowed when it began (its pins): one
	 * of before R1.600, another user's, copied or changed since is
	 * stopped where it is, nothing of it thrown away, until it is started
	 * again from its window
	 */
	if ( strcmp(st.state, RT_RUN) == 0 ) {
		char	why[256];

		if ( route_pin_check(r, NULL, NULL, why, sizeof(why)) < E_OK ) {
			(void)rt_stop_key(key, &st, why);
			rt_say("tacl route: %s stopped: %s\n", rtxt, why);
			stop_why = strdup(why);
		}
	}

	/* a step no longer "run" whose tacl still runs, or whose panel is up: ended */
	k = kid_of(r);
	if ( k != NULL ) {
		char	pt[40];

		/*
		 * known by its process, not by its number: a step put in
		 * before it (a script dropped on the window) moves it on
		 */
		rt_uuid_text(&k->proc, pt);
		if ( strcmp(st.state, RT_RUN) != 0 || st.cur < 1 || st.cur > st.n
		  || strcmp(st.s[st.cur - 1].status, ROUTE_ST_RUN) != 0 || strcmp(st.s[st.cur - 1].proc, pt) != 0 ) {
			kid_drop(k, TRUE);
		} else if ( k->step != st.cur ) {
			k->step = st.cur;
			set_begun(r, st.cur);
		}
	}
	part_check(r, &st);
	a = ask_of(r);
	if ( a != NULL && ( strcmp(st.state, RT_RUN) != 0 || a->step != st.cur || a->step > st.n
			    || strcmp(st.s[a->step - 1].status, ROUTE_ST_RUN) != 0 ) ) {
		ask_drop(a);
	}

	if ( strcmp(st.state, RT_RUN) != 0 ) {
		/* stopped: the step under way begins again when it is started again */
		if ( strcmp(st.state, RT_STOPPED) == 0 && st.cur >= 1 && st.cur <= st.n
		  && strcmp(st.s[st.cur - 1].status, ROUTE_ST_RUN) == 0 ) {
			strcpy(st.s[st.cur - 1].status, ROUTE_ST_WAIT);
			(void)rs_store(key, &st);
		}
		/* not under way: no other user keeps leave on it */
		if ( st.cur >= 1 && st.cur <= st.n && st.s[st.cur - 1].who[0] != 0 ) {
			let_go_who(key, r, &st.s[st.cur - 1]);
			(void)rs_store(key, &st);
		}
		forget_route(r);
		card(key, r, &root, &steps, &st);
		free(text);
		rs_free(&st);
		ob_cls_obj(key);
		if ( stop_why != NULL ) route_notify(r, stop_why);
		free(stop_why);
		return AD_LEAVE;
	}

	for ( guard = 0; guard < GUARD_STEPS; guard++ ) {
		if ( st.cur < 1 ) st.cur = 1;
		if ( st.cur > nsteps ) {
			strcpy(st.state, RT_DONE);
			(void)rs_store(key, &st);
			rlog(key, "お回しが終わりました");
			rt_say("tacl route: %s done\n", rtxt);
			break;
		}
		n = st.cur;
		step_name(&steps, n, sn, sizeof(sn));
		if ( !rt_step_at(&steps, n, &step) ) {
			strcpy(st.s[n - 1].status, ROUTE_ST_FAILED);
			rs_set(&st.s[n - 1].error, "手順が読めません");
		}
		fresh = FALSE;
		if ( strcmp(st.s[n - 1].status, ROUTE_ST_WAIT) == 0 ) {
			RSTEP	*s = &st.s[n - 1];
			char	until[48];

			/* 進み具合を書く: the step begun */
			strcpy(s->status, ROUTE_ST_RUN);
			s->start = rt_now();
			s->end = 0;
			rt_str(&step, "until", until, sizeof(until), "");
			s->due = rt_due(until, s->start);
			s->tries++;
			s->proc[0] = 0;
			s->mark = 0;
			rs_set(&s->result, NULL);
			rs_set(&s->error, NULL);
			set_begun(r, n);
			(void)rs_store(key, &st);
			fresh = TRUE;
		}
		if ( strcmp(st.s[n - 1].status, ROUTE_ST_RUN) == 0 ) {
			RSTEP	*s = &st.s[n - 1];
			UW	mark = s->mark;

			res = run_step(key, r, &root, &step, n, &st, fresh);
			/* the part's serial as it began, in record 2 before the step is told begun */
			if ( res == SR_WAIT && s->mark != mark ) (void)rs_store(key, &st);
			if ( fresh ) {
				rt_str(&step, "kind", kind, sizeof(kind), "");
				if ( strcmp(kind, "script") == 0 ) (void)rs_store(key, &st);	/* with its process */
				rlog(key, "手順%d「%s」を始めました", n, sn);
				rt_say("tacl route: %s step %d begun\n", rtxt, n);
			}
			if ( res == SR_HALT ) {
				stop_why = strdup(( s->error != NULL ) ? s->error : "");
				rs_set(&s->error, NULL);
				(void)rt_stop_key(key, &st, ( stop_why != NULL ) ? stop_why : "");
				rt_say("tacl route: %s stopped at %d\n", rtxt, n);
				break;
			}
			if ( res == SR_AGAIN ) {
				strcpy(s->status, ROUTE_ST_WAIT);
				(void)rs_store(key, &st);
				rlog(key, "途中で止まった手順%d「%s」を最初からやり直します", n, sn);
				rt_say("tacl route: %s step %d again\n", rtxt, n);
				continue;
			}
			if ( res == SR_WAIT ) {
				if ( s->due != 0 && rt_now() >= s->due ) {
					k = kid_of(r);
					if ( k != NULL ) kid_drop(k, TRUE);
					a = ask_of(r);
					if ( a != NULL ) ask_drop(a);
					rs_set(&s->error, "期限が過ぎました");
					res = SR_FAILED;
				} else {
					if ( s->due != 0 ) wake_on(s->due);
					break;
				}
			}
			/* 手順の結果を書く */
			strcpy(s->status, ( res == SR_DONE ) ? ROUTE_ST_DONE : ROUTE_ST_FAILED);
			s->end = rt_now();
			if ( res == SR_DONE && s->result == NULL ) rs_set(&s->result, "null");
			(void)rs_store(key, &st);
			if ( res == SR_DONE ) {
				rlog(key, "手順%d「%s」が済みました", n, sn);
			} else {
				rlog(key, "手順%d「%s」が失敗しました: %s", n, sn, ( s->error != NULL ) ? s->error : "");
			}
			rt_say("tacl route: %s step %d %s\n", rtxt, n, ( res == SR_DONE ) ? "done" : "failed");
		}
		/* a step put to another user that has ended: their leave on the route taken back */
		if ( strcmp(st.s[n - 1].status, ROUTE_ST_RUN) != 0 ) let_go_who(key, r, &st.s[n - 1]);
		/* 次の手順に進めたことを書く */
		if ( strcmp(st.s[n - 1].status, ROUTE_ST_DONE) == 0 ) {
			INT	next = n + 1;
			T_JSON	rv, nv;

			rt_str(&step, "kind", kind, sizeof(kind), "");
			if ( strcmp(kind, "branch") == 0 && st.s[n - 1].result != NULL
			  && js_parse((CONST UB *)st.s[n - 1].result, (INT)strlen(st.s[n - 1].result), &rv) >= E_OK
			  && js_get(&rv, "next", &nv) >= E_OK ) {
				next = (INT)js_get_num(&rv, "next", n + 1);
				if ( next <= 0 ) next = nsteps + 1;		/* 0: the end */
				/* the steps it goes back to are to be taken again */
				if ( next <= n ) {
					INT	i;

					for ( i = next; i <= nsteps && i <= st.n; i++ ) {
						if ( i != n ) strcpy(st.s[i - 1].status, ROUTE_ST_WAIT);
					}
					strcpy(st.s[n - 1].status, ROUTE_ST_WAIT);
				}
			}
			st.cur = next;
			(void)rs_store(key, &st);
			continue;
		}
		if ( strcmp(st.s[n - 1].status, ROUTE_ST_SKIPPED) == 0 ) {
			st.cur = n + 1;
			(void)rs_store(key, &st);
			continue;
		}
		if ( strcmp(st.s[n - 1].status, ROUTE_ST_FAILED) == 0 ) {
			char	of[8];

			rt_str(&step, "onFail", of, sizeof(of), "");
			if ( of[0] == 0 ) rt_str(&root, "onFail", of, sizeof(of), "stop");
			if ( strcmp(of, "skip") == 0 ) {
				st.cur = n + 1;
				(void)rs_store(key, &st);
				continue;
			}
			strcpy(st.state, RT_FAILED);
			(void)rs_store(key, &st);
			rlog(key, "お回しを止めました(手順%dの失敗)", n);
			rt_say("tacl route: %s failed at %d\n", rtxt, n);
			break;
		}
		break;
	}
	if ( st.cur != was_cur || strcmp(st.state, was_state) != 0 ) card(key, r, &root, &steps, &st);
	res = ( strcmp(st.state, RT_RUN) == 0 ) ? AD_KEEP : AD_LEAVE;
	if ( res == AD_LEAVE ) forget_route(r);
	free(text);
	rs_free(&st);
	ob_cls_obj(key);
	if ( stop_why != NULL ) route_notify(r, stop_why);
	free(stop_why);
	return res;
}

/* ---------------------------------------------------------------- the person's answer */

LOCAL RNOTE *note_of( CONST TS_UUID *r, INT step )
{
	INT	i;

	for ( i = 0; i < (INT)( sizeof(notes) / sizeof(notes[0]) ); i++ ) {
		if ( notes[i].used && notes[i].step == step && same(&notes[i].route, r) ) return &notes[i];
	}
	return NULL;
}

/* A request to the desktop written, its answers to come at the notices' channel */
/* rq sent to the desktop with q's tail (the notice's text and name) after it; q may be NULL */
LOCAL ER desk_send_tail( T_DTREQ *rq, CONST DTASK *q )
{
	TS_UUID	d;
	SZ	asz = 0, msz;
	UB	*msg;
	ID	k;
	ER	er;

	if ( q != NULL && q->er < E_OK ) return q->er;
	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	rq->reply = note_ch;
	rq->tailsz = ( q != NULL ) ? q->tailsz : 0;
	msz = (SZ)sizeof(*rq) + (SZ)rq->tailsz;
	msg = (UB *)malloc((size_t)msz);
	if ( msg == NULL ) return E_NOMEM;
	memcpy(msg, rq, sizeof(*rq));
	if ( rq->tailsz > 0 ) memcpy(msg + sizeof(*rq), q->tail, rq->tailsz);
	k = ob_opn_obj(&d, OB_OP_WRITE);
	if ( k <= 0 ) {
		free(msg);
		return ( k < 0 ) ? (ER)k : E_OBJ;
	}
	er = ob_wri_rec(k, 0, 0, msg, msz, &asz);
	ob_cls_obj(k);
	free(msg);
	return er;
}

LOCAL ER desk_send( T_DTREQ *rq )
{
	return desk_send_tail(rq, NULL);
}

/* The notice of a step put to this user taken back (answered, or no longer asked) */
LOCAL void note_drop( RNOTE *nt )
{
	T_DTREQ	rq;

	if ( nt->state == NT_SHOWN ) {
		memset(&rq, 0, sizeof(rq));
		rq.req = DT_RQ_NOTIFY;
		rq.seq = nt->seq;
		rq.recno = (INT)nt->seq;
		rq.flags = DT_F_NOTE_CLOSE;
		(void)desk_send(&rq);
	}
	memset(nt, 0, sizeof(*nt));
}

LOCAL void answered( RASK *a, BOOL yes )
{
	RSTATE	st;
	RTBUF	b;
	char	*remark = ui_text_all(&a->ui, P_ASK_REMARK), by[40];
	TS_UUID	r = a->route;
	INT	n = a->step;
	BOOL	other = a->other;
	RNOTE	*nt;
	ID	key;

	ask_drop(a);
	rt_uuid_text(&me, by);
	memset(&b, 0, sizeof(b));
	rt_buf_fmt(&b, "{\"approved\":%s,\"by\":\"%s\",\"remark\":", yes ? "true" : "false", by);
	rt_buf_json(&b, ( remark != NULL ) ? remark : "");
	rt_buf_str(&b, "}");
	/* another user's route: the answer written in record 4, the one record its leave lets this user write */
	if ( other ) {
		ER	er = rt_answer_put(&r, n, yes, by, remark);

		rt_say("tacl route: step %d answered %s (%d)\n", n, yes ? "approved" : "sent back", (int)er);
		if ( ( nt = note_of(&r, n) ) != NULL ) note_drop(nt);
		rt_buf_free(&b);
		free(remark);
		return;
	}
	key = rt_open(&r);
	if ( key > 0 ) {
		rs_init(&st);
		if ( rs_load(key, &st) >= E_OK && n >= 1 && n <= st.n
		  && strcmp(st.s[n - 1].status, ROUTE_ST_RUN) == 0 ) {
			RSTEP	*s = &st.s[n - 1];

			strcpy(s->status, yes ? ROUTE_ST_DONE : ROUTE_ST_FAILED);
			s->end = rt_now();
			rs_set(&s->result, b.s);
			rs_set(&s->error, yes ? NULL : "差し戻されました");
			(void)rs_store(key, &st);
			rlog(key, "手順%dを%sしました: %s", n, yes ? "承認" : "差し戻", ( remark != NULL ) ? remark : "");
			rt_say("tacl route: step %d %s by %s\n", n, yes ? "approved" : "sent back", by);
		}
		rs_free(&st);
		ob_cls_obj(key);
	}
	rt_buf_free(&b);
	free(remark);
}

/* A notice that is one of the person's panels' */
LOCAL BOOL ask_notice( CONST T_OBNTM *m )
{
	INT	i, id, ev;

	for ( i = 0; i < MAX_ASKS; i++ ) {
		if ( !ask[i].used || !ui_mine(&ask[i].ui, m) ) continue;
		ev = ui_event(&ask[i].ui, m, &id);
		if ( ev == UI_EV_BUTTON && ( id == B_APPROVE || id == B_RETURN ) ) {
			answered(&ask[i], (BOOL)( id == B_APPROVE ));
		} else if ( ev == UI_EV_CLOSE ) {
			RNOTE	*nt = ask[i].other ? note_of(&ask[i].route, ask[i].step) : NULL;

			/* put up again: one's own the next time the route is looked at, another's from its notice */
			if ( nt != NULL ) nt->state = NT_CLOSED;
			ask_drop(&ask[i]);
		}
		return TRUE;
	}
	return FALSE;
}

/* ---------------------------------------------------------------- steps other users put to this one */

/* Whether the route's access control list gives this user leave to read it, and its owner is another */
LOCAL BOOL put_to_me( CONST TS_UUID *u )
{
	T_OBPRT	*prt = NULL;
	SZ	asz = 0, cap = (SZ)OB_PRT_SIZE(4, 4);
	INT	i;
	BOOL	yes = FALSE;
	ER	er;

	/* the protection read whole, however many entries it has */
	for ( ;; ) {
		prt = (T_OBPRT *)malloc((size_t)cap);
		if ( prt == NULL ) return FALSE;
		asz = 0;
		er = ob_get_prt(u, prt, cap, &asz);
		if ( er >= E_OK && asz <= cap ) break;
		free(prt);
		if ( ( er < E_OK && er != E_LIMIT ) || asz <= cap ) return FALSE;
		cap = asz;
	}
	if ( !same(&prt->owner, &me) ) {
		for ( i = 0; i < prt->nacl && !yes; i++ ) {
			yes = (BOOL)( prt->acl[i].kind == OB_ACE_USER && same(&prt->acl[i].who, &me)
				      && ( prt->acl[i].ops & OB_OP_READ ) != 0 );
		}
	}
	free(prt);
	return yes;
}

/* A step of route r that asks this user told on a notice of the desktop's (DT_F_NOTE_STAY) */
LOCAL void note_put( CONST TS_UUID *r, INT step, CONST char *ask_text )
{
	T_DTREQ	rq;
	DTASK	q;
	UB	*rn = ui_obj_name(r);
	INT	i;
	ER	er;
	char	t[40], *body;
	SZ	bl;

	for ( i = 0; i < (INT)( sizeof(notes) / sizeof(notes[0]) ) && notes[i].used; i++ ) ;
	if ( i >= (INT)( sizeof(notes) / sizeof(notes[0]) ) ) {
		free(rn);
		return;
	}
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_NOTIFY;
	rq.seq = ++note_seq;
	rq.recno = (INT)rq.seq;
	rq.flags = DT_F_NOTE_STAY;
	bl = (SZ)strlen(ask_text) + ( ( rn != NULL ) ? (SZ)strlen((CONST char *)rn) : 0 ) + 64;
	body = (char *)malloc((size_t)bl);
	if ( body == NULL ) {
		free(rn);
		return;
	}
	snprintf(body, (size_t)bl, "お回しの承認\n「%s」の手順%d: %s",
		 ( rn != NULL ) ? (CONST char *)rn : "お回し", step, ask_text);
	free(rn);
	dq_init(&q);
	(void)dq_part(&q, DT_TAIL_TEXT, (CONST UB *)body, -1);
	(void)dq_part(&q, DT_TAIL_NAME, (CONST UB *)"お回し", -1);
	free(body);
	er = desk_send_tail(&rq, &q);
	dq_free(&q);
	if ( er < E_OK ) return;
	notes[i].used = TRUE;
	notes[i].route = *r;
	notes[i].step = step;
	notes[i].seq = rq.seq;
	notes[i].state = NT_SHOWN;
	snprintf(notes[i].ask, sizeof(notes[i].ask), "%s", ask_text);
	rt_uuid_text(r, t);
	rt_say("tacl route: noted %s step %d\n", t, step);
}

/*
 * The routes of other users whose step under way is put to this one:
 * found among all the objects as those whose access control list gives
 * this user leave to read them, whose owner is another, that are routes,
 * and whose record 4 puts a question to this user not answered yet
 * (records 0 to 3 are not theirs to read while the step waits). Each is told
 * once on a notice; a notice of a step no longer put to this user is
 * taken back.
 */
LOCAL void scan_asks( void )
{
	TS_UUID	*ids = NULL;
	T_JSON	root, ap;
	UB	*text = NULL;
	INT	n, i, k, at;
	char	mine[40], q[256], who[40];
	ID	key;
	BOOL	seen[sizeof(notes) / sizeof(notes[0])];

	rt_uuid_text(&me, mine);
	memset(seen, 0, sizeof(seen));
	n = ui_lst_obj(OB_T_STORAGE, OB_S_FILE, &ids);
	for ( i = 0; i < n; i++ ) {
		if ( !put_to_me(&ids[i]) || !route_is(&ids[i]) ) continue;
		key = rt_open_read(&ids[i]);
		if ( key < E_OK ) continue;
		/* record 4 alone: the question put to this user, not answered yet */
		if ( rt_answer_rec(key, &text, &root) >= E_OK && ( at = rt_num(&root, "step", 0) ) >= 1
		  && js_get_str(&root, "who", (UB *)who, sizeof(who)) > 0 && strcmp(who, mine) == 0
		  && js_get(&root, "approved", &ap) < E_OK ) {
			RNOTE	*nt = note_of(&ids[i], at);

			if ( nt == NULL ) {
				rt_str(&root, "ask", q, sizeof(q), "");
				note_put(&ids[i], at, ( q[0] != 0 ) ? q : "この書類を承認しますか");
				nt = note_of(&ids[i], at);
			}
			if ( nt != NULL ) seen[nt - notes] = TRUE;
		}
		free(text);
		text = NULL;
		ob_cls_obj(key);
	}
	free(ids);
	for ( k = 0; k < (INT)( sizeof(notes) / sizeof(notes[0]) ); k++ ) {
		if ( notes[k].used && !seen[k] ) {
			RASK	*a = ask_of(&notes[k].route);

			if ( a != NULL && a->other ) ask_drop(a);
			note_drop(&notes[k]);
		}
	}
}

/* What the desktop answered of the notices: 〈開く〉 (or the notice's own button) puts up the panel */
LOCAL void note_answers( void )
{
	UB	buf[sizeof(T_DTANS) + 512];
	T_DTANS	an;
	SZ	asz;
	INT	k, i;
	RNOTE	*nt;

	for ( k = 0; k < 16; k++ ) {
		asz = 0;
		if ( note_key <= 0 || ob_rea_tmo(note_key, 0, 0, buf, sizeof(buf), &asz, TMO_POL) < E_OK ) break;
		if ( asz < (SZ)sizeof(an) ) continue;
		memcpy(&an, buf, sizeof(an));
		nt = NULL;
		for ( i = 0; i < (INT)( sizeof(notes) / sizeof(notes[0]) ); i++ ) {
			if ( notes[i].used && notes[i].seq == an.seq ) nt = &notes[i];
		}
		if ( nt == NULL || an.how == DT_HOW_NOTE_SHOWN ) continue;
		if ( an.how == DT_HOW_NOTE_CLICK && nt->state == NT_SHOWN ) {
			if ( ask_open(&nt->route, nt->step, nt->ask) >= E_OK ) {
				RASK	*a = ask_of(&nt->route);

				if ( a != NULL ) a->other = TRUE;
				nt->state = NT_OPEN;
				rt_say("tacl route: panel up for step %d\n", nt->step);
			}
		} else if ( an.how == DT_HOW_NOTE_CLOSED || an.how == DT_HOW_NOTE_GONE ) {
			nt->state = NT_CLOSED;		/* told again the next time this user's manager starts */
		}
	}
}

/* ---------------------------------------------------------------- the loop */

LOCAL void round_all( void )
{
	TS_UUID	*ids = NULL;
	INT	n, i, w, res;

	n = rl_list(&ids);
	for ( w = 0; w < MAX_ROUTES; w++ ) watch[w].seen = FALSE;
	for ( i = 0; i < n && !ending; i++ ) {
		INT	free_at = -1;

		for ( w = 0; w < MAX_ROUTES; w++ ) {
			if ( watch[w].used && same(&watch[w].route, &ids[i]) ) break;
			if ( !watch[w].used && free_at < 0 ) free_at = w;
		}
		if ( w >= MAX_ROUTES && free_at >= 0 ) {
			w = free_at;
			watch[w].used = TRUE;
			watch[w].route = ids[i];
			watch[w].key = watch_obj(&ids[i], OB_E_CHANGE | OB_E_DELETE);
		}
		if ( w < MAX_ROUTES ) watch[w].seen = TRUE;
		res = advance(&ids[i]);
		if ( res != AD_KEEP ) {
			char	t[40];

			rt_uuid_text(&ids[i], t);
			(void)rl_del(&ids[i]);
			rt_say("tacl route: %s off the list\n", t);
		}
	}
	/* a route off the list is watched no more */
	for ( w = 0; w < MAX_ROUTES; w++ ) {
		if ( watch[w].used && !watch[w].seen ) {
			if ( watch[w].key > 0 ) ob_cls_obj(watch[w].key);
			memset(&watch[w], 0, sizeof(watch[w]));
		}
	}
	free(ids);
	/* the steps other users put to this one: at the start, and every SCAN_MS */
	note_answers();
	if ( ui_now() >= scan_at ) {
		scan_asks();
		scan_at = ui_now() + SCAN_MS;
	}
	wake_in(( scan_at > ui_now() ) ? scan_at - ui_now() : 0);
	for ( i = 0; i < (INT)( sizeof(notes) / sizeof(notes[0]) ); i++ ) {
		if ( notes[i].used && notes[i].state == NT_SHOWN ) wake_in(NOTE_LOOK_MS);	/* its answer looked for */
	}
}

LOCAL ER base_open( void )
{
	T_OBCRE	c;
	TS_UUID	lu;
	T_OBNTF	req;
	T_OBCRD	crd;

	memset(&base, 0, sizeof(base));
	if ( ob_get_crd(&crd) < E_OK ) return E_SYS;
	me = crd.user;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &base_ch) < E_OK ) return E_SYS;
	base.port = ob_opn_obj(&base_ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( base.port <= 0 ) return E_SYS;
	/* the desktop's answers to the notices, a channel of their own (they are no notices of objects) */
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &note_ch) >= E_OK ) note_key = ob_opn_obj(&note_ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( !rl_object(&lu) ) return E_NOEXS;
	list_key = ob_opn_obj(&lu, OB_OP_ATRRD);
	if ( list_key <= 0 ) return E_SYS;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	if ( ob_ntf_evt(list_key, OB_REC_ANY, &req, base.port) <= 0 ) return E_SYS;
	/* the parts of other windows a wait watches; without it such a wait fails */
	if ( tl_open(&tl, base.port) < E_OK ) tl = NULL;
	return E_OK;
}

LOCAL int manager( void )
{
	T_OBNTM	m;
	TMO	tmo;
	ER	er;
	INT	i;

	er = base_open();
	if ( er < E_OK ) {
		rt_say("tacl route: manager cannot start (%d)\n", (int)er);
		return 1;
	}
	rt_say("tacl route: manager up\n");
	while ( !ending ) {
		wake_at = 0;
		round_all();
		tmo = POLL_MS;
		if ( wake_at != 0 ) {
			TMO	left = ui_left(wake_at);

			if ( left < tmo ) tmo = left;
		}
		er = ui_wait(&base, &m, ( tmo > 0 ) ? tmo : TMO_POL);
		/* everything that came, taken before the routes are looked at again */
		for ( ; er >= E_OK; er = ui_wait(&base, &m, TMO_POL) ) {
			TL_EVT	e;

			if ( tl != NULL && tl_notice(tl, &m, (SZ)sizeof(m), &e) ) continue;	/* a part watched changed */
			(void)ask_notice(&m);
		}
	}
	for ( i = 0; i < MAX_ASKS; i++ ) {
		if ( ask[i].used ) ask_drop(&ask[i]);
	}
	return 0;
}

EXPORT int tacl_route_main( int ac, char **av )
{
	INT	i;

	for ( i = 1; i < ac; i++ ) {
		if ( strcmp(av[i], "--manager") == 0 ) return manager();
	}
	rt_say("tacl route: nothing to do\n");
	return 1;
}
