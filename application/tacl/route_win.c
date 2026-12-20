/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route_win.c
 *	お回し: the window of a route object (design 11.35.4)
 *
 *	An ordinary window of the panel of お回しのデータボックス (ROUTE_BOX,
 *	panel 1), standard parts alone: record 0's text a line a paragraph
 *	(its links by their names), the steps with their state in a scroll
 *	selector, the last lines of the log, and 〈始める〉〈止める〉
 *	〈この手順をやり直す〉〈この手順を飛ばす〉〈手順を編集...〉. The
 *	buttons write record 2 and the person's 「お回しの一覧」; the manager
 *	hears the records written and takes the route on. 〈手順を編集...〉
 *	puts up panel 3, where the steps are added, deleted and moved. The
 *	window watches the route's records and shows them again as they
 *	change.
 */

#if __has_include("tacl_ids.h")
#include "tacl_ids.h"
#endif
#include "route_int.h"
#include "tacl_host.h"

#ifndef TACL_PROG_UUID
#define TACL_PROG_UUID	""
#endif

#define PN_ROUTE	1
#define P_TEXT		1		/* record 0, a line a paragraph */
#define P_STEPS		2		/* the steps and their state */
#define P_LOG		3		/* the last lines of the log */
#define P_STATE		4		/* the route's state, in words */
#define B_START		11
#define B_STOP		12
#define B_REDO		13
#define B_SKIP		14
#define B_CLOSE		15
#define B_EDIT		16		/* 手順を編集...: panel 3 */
#define LOG_LINES	6
#define WIN_X		120
#define WIN_Y		80

LOCAL UI	ui;
LOCAL TS_UUID	route;
LOCAL ID	watch_key;

/* ---------------------------------------------------------------- texts made into lines */

typedef struct {
	char	**v;
	INT	n, room;
} LINES;

LOCAL void lines_add( LINES *l, CONST char *s, INT len )
{
	char	**nv, *d;

	if ( l->n >= l->room ) {
		INT	room = ( l->room > 0 ) ? l->room * 2 : 16;

		nv = (char **)realloc(l->v, sizeof(char *) * (size_t)room);
		if ( nv == NULL ) return;
		l->v = nv;
		l->room = room;
	}
	d = (char *)malloc((size_t)len + 1);
	if ( d == NULL ) return;
	memcpy(d, s, (size_t)len);
	d[len] = 0;
	l->v[l->n++] = d;
}

LOCAL void lines_free( LINES *l )
{
	INT	i;

	for ( i = 0; i < l->n; i++ ) free(l->v[i]);
	free(l->v);
	memset(l, 0, sizeof(*l));
}

/* An attribute's value in a tag (from < to >) */
LOCAL BOOL attr_of( CONST char *t, CONST char *e, CONST char *name, char *out, INT max )
{
	char	pat[32];
	CONST char *a, *q;
	INT	n;

	snprintf(pat, sizeof(pat), " %s=\"", name);
	a = strstr(t, pat);
	if ( a == NULL || a > e ) return FALSE;
	a += strlen(pat);
	q = strchr(a, '"');
	if ( q == NULL || q > e ) return FALSE;
	n = (INT)( q - a );
	if ( n >= max ) n = max - 1;
	memcpy(out, a, (size_t)n);
	out[n] = 0;
	return TRUE;
}

/* The words of a record of xmlTAD, a line a paragraph; a link shown as ［its name］ */
LOCAL void text_lines( CONST char *b, LINES *l )
{
	RTBUF	cur;
	CONST char *p = b, *e;
	BOOL	in_body = FALSE;

	memset(&cur, 0, sizeof(cur));
	while ( p != NULL && *p != 0 ) {
		if ( *p == '<' ) {
			e = strchr(p, '>');
			if ( e == NULL ) break;
			if ( strncmp(p, "<document", 9) == 0 || strncmp(p, "<figure", 7) == 0 ) in_body = TRUE;
			if ( strncmp(p, "</p>", 4) == 0 || strncmp(p, "<br", 3) == 0 ) {
				lines_add(l, ( cur.s != NULL ) ? cur.s : "", cur.n);
				cur.n = 0;
				if ( cur.s != NULL ) cur.s[0] = 0;
			} else if ( strncmp(p, "<link", 5) == 0 ) {
				char	name[160], id[160];
				TS_UUID	u;
				UB	*on = NULL;

				name[0] = 0;
				if ( !attr_of(p, e, "name", name, sizeof(name)) && attr_of(p, e, "id", id, sizeof(id)) ) {
					CONST char	*s = strrchr(id, '/');
					char		t[37];

					s = ( s != NULL ) ? s + 1 : id;
					if ( strlen(s) >= 36 ) {
						memcpy(t, s, 36);
						t[36] = 0;
						if ( ts_str_to_uuid(t, &u) >= E_OK ) on = ui_obj_name(&u);
					}
					snprintf(name, sizeof(name), "%s", ( on != NULL ) ? (CONST char *)on : "仮身");
					free(on);
				}
				rt_buf_str(&cur, "［");
				rt_buf_str(&cur, name);
				rt_buf_str(&cur, "］");
			}
			p = e + 1;
			continue;
		}
		if ( in_body ) {
			if ( *p == '&' ) {
				if ( strncmp(p, "&lt;", 4) == 0 ) { rt_buf_str(&cur, "<"); p += 4; continue; }
				if ( strncmp(p, "&gt;", 4) == 0 ) { rt_buf_str(&cur, ">"); p += 4; continue; }
				if ( strncmp(p, "&amp;", 5) == 0 ) { rt_buf_str(&cur, "&"); p += 5; continue; }
				if ( strncmp(p, "&quot;", 6) == 0 ) { rt_buf_str(&cur, "\""); p += 6; continue; }
			}
			if ( *p != '\n' && *p != '\r' ) rt_buf_add(&cur, p, 1);
		}
		p++;
	}
	if ( cur.n > 0 ) lines_add(l, cur.s, cur.n);
	rt_buf_free(&cur);
}

/* ---------------------------------------------------------------- shown */

LOCAL CONST char *state_word( CONST char *s )
{
	if ( strcmp(s, RT_RUN) == 0 ) return "進行中";
	if ( strcmp(s, RT_STOPPED) == 0 ) return "止めています";
	if ( strcmp(s, RT_DONE) == 0 ) return "終わりました";
	if ( strcmp(s, RT_FAILED) == 0 ) return "失敗して止まりました";
	return "始める前";
}

LOCAL void show( void )
{
	T_JSON	root, steps, step;
	RSTATE	st;
	LINES	l;
	UB	*text = NULL, *b = NULL;
	INT	cap = 0, n, i, keep;
	ID	key;
	char	line[256], sn[128], s[160];

	key = rt_open_read(&route);
	if ( key < E_OK ) {
		ui_set_text(&ui, P_STATE, "お回しの実身を読めません");
		return;
	}
	memset(&l, 0, sizeof(l));
	if ( ui_key_all(key, ROUTE_REC_TEXT, 0, &b, &cap) > 0 ) text_lines((CONST char *)b, &l);
	free(b);
	b = NULL;
	(void)ui_names(&ui, P_TEXT, (CONST char *CONST *)l.v, l.n);
	lines_free(&l);

	(void)rt_path(key, &text, &root);
	n = rt_steps(&root, &steps);
	rs_init(&st);
	(void)rs_load(key, &st);
	(void)rs_size(&st, n);
	keep = ui_value(&ui, P_STEPS);
	for ( i = 1; i <= n; i++ ) {
		if ( rt_step_at(&steps, i, &step) ) rt_step_name(&step, i, sn, sizeof(sn));
		else snprintf(sn, sizeof(sn), "手順%d", i);
		snprintf(line, sizeof(line), "%s%d. %s\t%s", ( i == st.cur && strcmp(st.state, RT_RUN) == 0 ) ? "▶ " : "",
			 i, sn, rt_status_word(st.s[i - 1].status));
		lines_add(&l, line, (INT)strlen(line));
	}
	(void)ui_names(&ui, P_STEPS, (CONST char *CONST *)l.v, l.n);
	lines_free(&l);
	if ( keep <= 0 || keep > n ) keep = ( st.cur >= 1 && st.cur <= n ) ? st.cur : ( n > 0 ? 1 : 0 );
	ui_set_value(&ui, P_STEPS, keep);
	if ( st.cur >= 1 && st.cur <= n && strcmp(st.state, RT_RUN) == 0 ) {
		snprintf(s, sizeof(s), "%s（手順%d）", state_word(st.state), st.cur);
	} else {
		snprintf(s, sizeof(s), "%s", state_word(st.state));
	}
	ui_set_text(&ui, P_STATE, s);
	ui_off(&ui, B_START, (BOOL)( strcmp(st.state, RT_RUN) == 0 || n == 0 ));
	ui_off(&ui, B_STOP, (BOOL)( strcmp(st.state, RT_RUN) != 0 ));
	ui_off(&ui, B_REDO, (BOOL)( n == 0 ));
	ui_off(&ui, B_SKIP, (BOOL)( n == 0 ));
	free(text);
	rs_free(&st);

	b = NULL;
	cap = 0;
	if ( ui_key_all(key, ROUTE_REC_LOG, 0, &b, &cap) > 0 ) text_lines((CONST char *)b, &l);
	free(b);
	i = ( l.n > LOG_LINES ) ? l.n - LOG_LINES : 0;
	(void)ui_names(&ui, P_LOG, (CONST char *CONST *)( l.v + i ), l.n - i);
	lines_free(&l);
	ob_cls_obj(key);
}

/* ---------------------------------------------------------------- the buttons */

/* Record 2 changed by what the button asks, and the log told */
LOCAL void act( INT button )
{
	T_JSON	root, steps;
	RSTATE	st;
	UB	*text = NULL;
	INT	n, i, k = ui_value(&ui, P_STEPS);
	ID	key = rt_open(&route);
	BOOL	listed = FALSE;
	char	line[96];
	ER	er = E_OK;

	if ( key < E_OK ) {
		ui_set_text(&ui, P_STATE, "お回しの実身に書けません");
		return;
	}
	(void)rt_path(key, &text, &root);
	n = rt_steps(&root, &steps);
	rs_init(&st);
	(void)rs_load(key, &st);
	(void)rs_size(&st, n);
	line[0] = 0;
	switch ( button ) {
	case B_START:
		if ( strcmp(st.state, RT_DONE) == 0 || strcmp(st.state, RT_IDLE) == 0 || st.cur < 1 || st.cur > n ) {
			for ( i = 0; i < st.n; i++ ) {
				strcpy(st.s[i].status, ROUTE_ST_WAIT);
				st.s[i].tries = 0;
			}
			st.cur = 1;
			st.at = 0;
		} else if ( strcmp(st.s[st.cur - 1].status, ROUTE_ST_FAILED) == 0
			 || strcmp(st.s[st.cur - 1].status, ROUTE_ST_RUN) == 0 ) {
			strcpy(st.s[st.cur - 1].status, ROUTE_ST_WAIT);
		}
		strcpy(st.state, RT_RUN);
		listed = TRUE;
		snprintf(line, sizeof(line), "お回しを始めました");
		break;
	case B_STOP:
		strcpy(st.state, RT_STOPPED);
		snprintf(line, sizeof(line), "お回しを止めました");
		break;
	case B_REDO:
		if ( k < 1 || k > n ) break;
		for ( i = k; i <= n; i++ ) {
			if ( i == k || strcmp(st.s[i - 1].status, ROUTE_ST_SKIPPED) != 0 ) strcpy(st.s[i - 1].status, ROUTE_ST_WAIT);
		}
		st.cur = k;
		if ( strcmp(st.state, RT_FAILED) == 0 || strcmp(st.state, RT_DONE) == 0 ) {
			strcpy(st.state, RT_RUN);
			listed = TRUE;
		}
		snprintf(line, sizeof(line), "手順%dをやり直します", k);
		break;
	case B_SKIP:
		if ( k < 1 || k > n ) break;
		strcpy(st.s[k - 1].status, ROUTE_ST_SKIPPED);
		if ( k == st.cur ) st.cur = k + 1;
		if ( strcmp(st.state, RT_FAILED) == 0 && k == st.cur - 1 ) {
			strcpy(st.state, RT_RUN);
			listed = TRUE;
		}
		snprintf(line, sizeof(line), "手順%dを飛ばしました", k);
		break;
	default:
		break;
	}
	if ( line[0] != 0 ) {
		er = rs_store(key, &st);
		if ( er >= E_OK ) (void)rt_log_key(key, line);
	}
	/* set going by this person: what it runs with their rights pinned as it is now, sealed with their key */
	if ( er >= E_OK && listed ) er = rt_pin(key, &route);
	free(text);
	rs_free(&st);
	ob_cls_obj(key);
	if ( er >= E_OK && listed ) er = rl_add(&route);
	if ( er < E_OK ) {
		snprintf(line, sizeof(line), "書けませんでした(%d)", (int)er);
		ui_set_text(&ui, P_STATE, line);
	} else if ( line[0] != 0 ) {
		rt_say("tacl route: window %s\n", line);
	}
	show();
}

/* ---------------------------------------------------------------- scripts dropped */

/* Whether the object is a script: tacl opens it, and it is no route */
LOCAL BOOL is_script( CONST TS_UUID *u )
{
	char	id[64];

	rt_default_app(u, id, sizeof(id));
	return (BOOL)( strcmp(id, "tacl") == 0 && !route_is(u) );
}

/*
 * Scripts' links let go on the window: each is put in record 0 and a
 * script step running it put in the route after the step chosen in the
 * list (at the end when none is chosen), taking the next number. A link
 * that is no script is refused, the whole drop with it.
 */
LOCAL void dropped( void )
{
	T_OBDROP	*d = ui_drop(&ui);
	RSTATE		st;
	RTBUF		step;
	TS_UUID		vid;
	CONST UB	*nm;
	INT		i, at, n, ln, added = 0;
	ID		key;
	char		line[192], name[128];
	ER		er = E_OK;

	if ( d == NULL ) return;
	for ( i = 0; i < d->n; i++ ) {
		if ( !is_script(&d->v[i].target) ) {
			ui_drop_answer(&ui, d, OB_DR_REFUSE, "台本の仮身をドロップしてください");
			return;
		}
	}
	key = rt_open(&route);
	if ( key < E_OK ) {
		ui_drop_answer(&ui, d, OB_DR_REFUSE, "お回しの実身に書けません");
		return;
	}
	rs_init(&st);
	{
		T_JSON	root, steps;
		UB	*text = NULL;

		(void)rt_path(key, &text, &root);
		n = rt_steps(&root, &steps);
		free(text);
	}
	at = ui_value(&ui, P_STEPS);
	at = ( at >= 1 && at <= n ) ? at + 1 : n + 1;
	if ( rs_load(key, &st) >= E_OK ) er = rs_size(&st, n);
	for ( i = 0; i < d->n && er >= E_OK; i++, at++ ) {
		UB	*on = ui_obj_name(&d->v[i].target);

		nm = ( on != NULL && on[0] != 0 ) ? on : ob_drop_name(d, i, NULL);
		snprintf(name, sizeof(name), "%s", ( nm != NULL ) ? (CONST char *)nm : "台本");
		free(on);
		er = rt_put_link(key, &d->v[i].target, name, &vid);
		ln = rt_link_count(key);
		if ( er >= E_OK ) {
			memset(&step, 0, sizeof(step));
			rt_buf_str(&step, "{\"kind\":\"script\",\"name\":");
			rt_buf_json(&step, name);
			rt_buf_fmt(&step, ",\"script\":%d}", ln);
			er = step.bad ? E_NOMEM : rt_path_insert(key, at, step.s);
			rt_buf_free(&step);
		}
		if ( er >= E_OK ) er = rs_insert(&st, at);
		if ( er >= E_OK ) {
			snprintf(line, sizeof(line), "手順%dに台本「%s」を足しました", at, name);
			(void)rt_log_key(key, line);
			rt_say("tacl route: window added script step %d\n", at);
			added++;
		}
	}
	if ( added > 0 ) (void)rs_store(key, &st);
	/* the steps added by this person: the pins made again by them (route.h) */
	if ( added > 0 ) (void)rt_pin(key, &route);
	rs_free(&st);
	ob_cls_obj(key);
	if ( added == 0 ) {
		snprintf(line, sizeof(line), "台本を足せませんでした(%d)", (int)er);
		ui_drop_answer(&ui, d, OB_DR_REFUSE, line);
		return;
	}
	/* taken as any window takes links carried in: the route's record 0 holds them now */
	ui_drop_answer(&ui, d, OB_DR_ACCEPT, "台本を手順に足しました");
	ui_set_value(&ui, P_STEPS, at - 1);
	show();
}

/* ---------------------------------------------------------------- the steps edited */

/*
 * Panel 3 of the data box, in front of the window: the steps in a list,
 * moved one up or down, deleted, and steps of approval (person) and of
 * waiting (wait) added after the one chosen or put in its place. The
 * person a step goes to is picked from the people of the system
 * (DT_RQ_USERS), by their names; the step keeps the UUID ("who"), which
 * the manager gives the leave to. Steps of other kinds are moved and
 * deleted as they are. Nothing is changed while the route runs.
 */
typedef struct {
	INT	n;
	char	**uuid, **name;		/* the first is the person who edits */
} USERS;

LOCAL void users_free( USERS *u )
{
	INT	i;

	for ( i = 0; i < u->n; i++ ) {
		free(u->uuid[i]);
		free(u->name[i]);
	}
	free(u->uuid);
	free(u->name);
	memset(u, 0, sizeof(*u));
}

LOCAL void users_read( USERS *u )
{
	char	*s = th_user_list(), *p, *e, *t;
	INT	room = 0;

	memset(u, 0, sizeof(*u));
	for ( p = s; p != NULL && *p != 0; p = ( *e != 0 ) ? e + 1 : e ) {
		e = strchr(p, '\n');
		if ( e == NULL ) e = p + strlen(p);
		t = strchr(p, '\t');
		if ( t == NULL || t > e ) continue;
		if ( u->n == room ) {
			INT	nr = ( room > 0 ) ? room * 2 : 8;
			char	**nu = (char **)realloc(u->uuid, sizeof(char *) * (size_t)nr);
			char	**nn = ( nu != NULL ) ? (char **)realloc(u->name, sizeof(char *) * (size_t)nr) : NULL;

			if ( nu != NULL ) u->uuid = nu;
			if ( nn == NULL ) break;
			u->name = nn;
			room = nr;
		}
		u->uuid[u->n] = strndup(p, (size_t)( t - p ));
		u->name[u->n] = strndup(t + 1, (size_t)( e - t - 1 ));
		if ( u->uuid[u->n] == NULL || u->name[u->n] == NULL ) {
			free(u->uuid[u->n]);
			free(u->name[u->n]);
			break;
		}
		u->n++;
	}
	free(s);
}

#define PN_EDIT		3
#define E_STEPS		1		/* the steps */
#define E_KIND		2		/* 承認, 待つ */
#define E_WHO		3		/* the person, a popup */
#define E_ASK		4		/* the question */
#define E_TIME		5		/* 承認: the time it may take; 待つ: how long */
#define E_SAY		6		/* what came of the last button */
#define BE_UP		21
#define BE_DOWN		22
#define BE_DEL		23
#define BE_ADD		24
#define BE_SET		25
#define BE_CLOSE	15
#define K_PERSON	1
#define K_WAIT		2

LOCAL CONST char *kind_word( CONST char *k )
{
	if ( strcmp(k, "script") == 0 ) return "台本";
	if ( strcmp(k, "wait") == 0 ) return "待つ";
	if ( strcmp(k, "move") == 0 ) return "移す";
	if ( strcmp(k, "link") == 0 ) return "仮身を置く";
	if ( strcmp(k, "branch") == 0 ) return "分かれ道";
	if ( strcmp(k, "person") == 0 ) return "承認";
	return k;
}

/* The steps listed again, k (1 up) chosen: how many there are */
LOCAL INT edit_list( UI *q, INT k )
{
	T_JSON	root, steps, step;
	LINES	l;
	UB	*text = NULL;
	INT	n = 0, i;
	ID	key = rt_open_read(&route);
	char	sn[128], kind[16], line[200];

	memset(&l, 0, sizeof(l));
	if ( key >= E_OK ) {
		(void)rt_path(key, &text, &root);
		n = rt_steps(&root, &steps);
		for ( i = 1; i <= n; i++ ) {
			kind[0] = 0;
			if ( rt_step_at(&steps, i, &step) ) {
				rt_step_name(&step, i, sn, sizeof(sn));
				rt_str(&step, "kind", kind, sizeof(kind), "");
			} else {
				snprintf(sn, sizeof(sn), "手順%d", i);
			}
			snprintf(line, sizeof(line), "%d. %s\t%s", i, sn, kind_word(kind));
			lines_add(&l, line, (INT)strlen(line));
		}
		free(text);
		ob_cls_obj(key);
	}
	(void)ui_names(q, E_STEPS, (CONST char *CONST *)l.v, l.n);
	lines_free(&l);
	ui_set_value(q, E_STEPS, ( k >= 1 && k <= n ) ? k : ( n > 0 ? n : 0 ));
	return n;
}

/* The fields set from step k when it is one the panel makes */
LOCAL void edit_load( UI *q, CONST USERS *u, INT k )
{
	T_JSON	root, steps, step;
	UB	*text = NULL;
	ID	key = rt_open_read(&route);
	char	kind[16], who[40], s[256];
	INT	i;

	if ( key < E_OK ) return;
	(void)rt_path(key, &text, &root);
	if ( rt_steps(&root, &steps) >= k && k >= 1 && rt_step_at(&steps, k, &step) ) {
		rt_str(&step, "kind", kind, sizeof(kind), "");
		if ( strcmp(kind, "person") == 0 ) {
			ui_set_value(q, E_KIND, K_PERSON);
			rt_str(&step, "who", who, sizeof(who), "");
			for ( i = 0; i < u->n && !( who[0] == 0 ? i == 0 : strcmp(u->uuid[i], who) == 0 ); i++ ) ;
			ui_set_value(q, E_WHO, ( i < u->n ) ? i + 1 : 0);
			rt_str(&step, "ask", s, sizeof(s), "");
			ui_set_text(q, E_ASK, s);
			rt_str(&step, "until", s, sizeof(s), "");
			ui_set_text(q, E_TIME, s);
		} else if ( strcmp(kind, "wait") == 0 ) {
			ui_set_value(q, E_KIND, K_WAIT);
			rt_str(&step, "after", s, sizeof(s), "");
			ui_set_text(q, E_TIME, s);
			ui_set_text(q, E_ASK, "");
		}
	}
	free(text);
	ob_cls_obj(key);
}

/* The step the fields make, as JSON (free it); NULL with why in the label */
LOCAL char *edit_step( UI *q, CONST USERS *u )
{
	RTBUF	b;
	INT	kind = ui_value(q, E_KIND), w = ui_value(q, E_WHO);
	char	ask[256], tm[64], name[160];
	UD	ms;

	ask[0] = tm[0] = 0;
	(void)ui_text(q, E_ASK, ask, sizeof(ask));
	(void)ui_text(q, E_TIME, tm, sizeof(tm));
	if ( tm[0] != 0 && !rt_dur(tm, &ms) && !( kind == K_PERSON && rt_time(tm, &ms) ) ) {
		ui_set_text(q, E_SAY, "時間は P3D、PT2H のように書いてください");
		return NULL;
	}
	memset(&b, 0, sizeof(b));
	if ( kind == K_WAIT ) {
		if ( tm[0] == 0 ) {
			ui_set_text(q, E_SAY, "待つ時間を書いてください");
			return NULL;
		}
		snprintf(name, sizeof(name), "待つ(%s)", tm);
		rt_buf_str(&b, "{\"kind\":\"wait\",\"name\":");
		rt_buf_json(&b, name);
		rt_buf_str(&b, ",\"after\":");
		rt_buf_json(&b, tm);
		rt_buf_str(&b, "}");
	} else {
		if ( w < 1 || w > u->n ) {
			ui_set_text(q, E_SAY, "回す相手を選んでください");
			return NULL;
		}
		snprintf(name, sizeof(name), "承認(%s)", u->name[w - 1]);
		rt_buf_str(&b, "{\"kind\":\"person\",\"name\":");
		rt_buf_json(&b, name);
		if ( w > 1 ) {
			/* the person who edits is the one the step goes to when it names none */
			rt_buf_str(&b, ",\"who\":");
			rt_buf_json(&b, u->uuid[w - 1]);
		}
		if ( ask[0] != 0 ) {
			rt_buf_str(&b, ",\"ask\":");
			rt_buf_json(&b, ask);
		}
		if ( tm[0] != 0 ) {
			rt_buf_str(&b, ",\"until\":");
			rt_buf_json(&b, tm);
		}
		rt_buf_str(&b, "}");
	}
	if ( b.bad ) {
		rt_buf_free(&b);
		return NULL;
	}
	return b.s;
}

/* A button of the panel: the steps put anew, the one to choose after it in *p_k */
LOCAL void edit_act( UI *q, CONST USERS *u, INT button, INT *p_k )
{
	RSTATE	st;
	INT	n, k = *p_k, i, *from, m = 0, at = 0;
	char	*step = NULL, line[160];
	CONST char **put;
	ID	key;
	ER	er;

	key = rt_open(&route);
	if ( key < E_OK ) {
		ui_set_text(q, E_SAY, "お回しの実身に書けません");
		return;
	}
	rs_init(&st);
	(void)rs_load(key, &st);
	if ( strcmp(st.state, RT_RUN) == 0 ) {
		ui_set_text(q, E_SAY, "進行中は手順を変えられません。先に止めてください");
		rs_free(&st);
		ob_cls_obj(key);
		return;
	}
	{
		T_JSON	root, steps;
		UB	*text = NULL;

		(void)rt_path(key, &text, &root);
		n = rt_steps(&root, &steps);
		free(text);
	}
	(void)rs_size(&st, n);
	from = (INT *)calloc((size_t)n + 1, sizeof(INT));
	put = (CONST char **)calloc((size_t)n + 1, sizeof(char *));
	if ( from == NULL || put == NULL ) {
		free(from);
		free(put);
		rs_free(&st);
		ob_cls_obj(key);
		return;
	}
	line[0] = 0;
	if ( ( button == BE_UP && k > 1 && k <= n ) || ( button == BE_DOWN && k >= 1 && k < n ) ) {
		INT	o = ( button == BE_UP ) ? k - 1 : k + 1;

		for ( i = 0; i < n; i++ ) from[i] = i + 1;
		from[k - 1] = o;
		from[o - 1] = k;
		m = n;
		at = o;
		snprintf(line, sizeof(line), "手順%dを手順%dに移しました", k, o);
	} else if ( button == BE_DEL && k >= 1 && k <= n ) {
		for ( i = 1; i <= n; i++ ) {
			if ( i != k ) from[m++] = i;
		}
		at = ( k <= m ) ? k : m;
		snprintf(line, sizeof(line), "手順%dを削除しました", k);
	} else if ( button == BE_ADD || ( button == BE_SET && k >= 1 && k <= n ) ) {
		step = edit_step(q, u);
		if ( step != NULL && button == BE_ADD ) {
			at = ( k >= 1 && k <= n ) ? k + 1 : n + 1;
			for ( i = 1; i <= n + 1; i++ ) {
				if ( i == at ) put[m++] = step;		/* from 0: the text put */
				if ( i <= n ) from[m++] = i;
			}
			snprintf(line, sizeof(line), "手順%dを足しました", at);
		} else if ( step != NULL ) {
			for ( i = 0; i < n; i++ ) from[i] = i + 1;
			from[k - 1] = 0;
			put[k - 1] = step;
			m = n;
			at = k;
			snprintf(line, sizeof(line), "手順%dを変えました", k);
		}
	}
	er = E_OK;
	if ( line[0] != 0 ) {
		er = rt_path_steps(key, from, m, put);
		if ( er >= E_OK ) er = rs_steps(&st, from, m);
		if ( er >= E_OK ) er = rs_store(key, &st);
		if ( er >= E_OK ) (void)rt_log_key(key, line);
		if ( er >= E_OK ) {
			rt_say("tacl route: edit %s\n", line);
			ui_set_text(q, E_SAY, line);
			*p_k = at;
		} else {
			snprintf(line, sizeof(line), "書けませんでした(%d)", (int)er);
			ui_set_text(q, E_SAY, line);
		}
	}
	free(step);
	free(from);
	free(put);
	rs_free(&st);
	ob_cls_obj(key);
}

LOCAL BOOL edit_open( void )
{
	UI	q;
	USERS	u;
	T_OBNTM	m;
	INT	num, ev, k, i;
	BOOL	done = FALSE, closing = FALSE;
	char	**names;

	if ( ui_dlg_open(&ui, PN_EDIT, &q) < E_OK ) {
		ui_set_text(&ui, P_STATE, "手順の編集のパネルを出せません");
		return FALSE;
	}
	users_read(&u);
	names = (char **)calloc((size_t)u.n + 1, sizeof(char *));
	for ( i = 0; names != NULL && i < u.n; i++ ) names[i] = u.name[i];
	(void)ui_names(&q, E_WHO, (CONST char *CONST *)names, ( names != NULL ) ? u.n : 0);
	free(names);
	ui_set_value(&q, E_WHO, ( u.n > 0 ) ? 1 : 0);
	ui_set_value(&q, E_KIND, K_PERSON);
	k = ui_value(&ui, P_STEPS);
	(void)edit_list(&q, k);
	k = ui_value(&q, E_STEPS);
	edit_load(&q, &u, k);
	rt_say("tacl route: edit open %d users\n", u.n);
	while ( !done && !closing ) {
		if ( ui_wait(&ui, &m, TMO_FEVR) < E_OK ) {
			closing = TRUE;
			break;
		}
		ev = ui_dlg_take(&q, &m, &num);
		if ( ev == UI_EV_CLOSE || ( ev == UI_EV_BUTTON && num == BE_CLOSE ) ) {
			done = TRUE;
		} else if ( ev == UI_EV_BUTTON ) {
			k = ui_value(&q, E_STEPS);
			edit_act(&q, &u, num, &k);
			(void)edit_list(&q, k);
		} else if ( ev == UI_EV_CHANGE && num == E_STEPS ) {
			edit_load(&q, &u, ui_value(&q, E_STEPS));
		} else if ( ev == UI_EV_OTHER && memcmp(&m.uuid, &route, sizeof(TS_UUID)) != 0
			 && ( m.event == OB_E_CLOSE || m.event == OB_E_DELETE ) ) {
			closing = TRUE;		/* the window asked to close */
		}
	}
	ui_dlg_close(&q);
	users_free(&u);
	rt_say("tacl route: edit closed\n");
	return !closing;
}

/* ---------------------------------------------------------------- the window */

EXPORT int tacl_route_window( CONST void *arg, long size )
{
	T_OBNTF	req;
	T_OBNTM	m;
	char	ru[40];
	INT	id, ev;
	BOOL	closing = FALSE;

	if ( arg == NULL || size < (long)sizeof(TS_UUID) ) return 1;
	memcpy(&route, arg, sizeof(TS_UUID));
	rt_uuid_text(&route, ru);
	if ( TACL_PROG_UUID[0] != 0 ) ui_icon(TACL_PROG_UUID);
	ui_shows(ru);
	ui_attr(UI_ATTR_HIDDEN);		/* filled hidden, and shown once (ui_reveal) */
	if ( ui_open(&ui, ROUTE_BOX, PN_ROUTE, wm_new_x(WIN_X), wm_new_y(WIN_Y)) < E_OK ) {
		rt_say("tacl route: no window\n");
		return 1;
	}
	/* the records written by the manager, tacl or another window: shown again */
	watch_key = ob_opn_obj(&route, OB_OP_ATRRD);
	if ( watch_key > 0 ) {
		memset(&req, 0, sizeof(req));
		req.events = OB_E_CHANGE;
		req.id = 9;
		(void)ob_ntf_evt(watch_key, OB_REC_ANY, &req, ui.port);
	}
	show();
	ui_reveal(&ui);
	rt_say("tacl route: window %s\n", ru);
	while ( !closing ) {
		BOOL	again = FALSE;

		for ( TMO tmo = TMO_FEVR; !closing && ui_wait(&ui, &m, tmo) >= E_OK; tmo = TMO_POL ) {
			if ( memcmp(&m.uuid, &route, sizeof(TS_UUID)) == 0 ) {
				again = TRUE;
				continue;
			}
			ev = ui_event(&ui, &m, &id);
			switch ( ev ) {
			case UI_EV_CLOSE:
				closing = TRUE;
				break;
			case UI_EV_BUTTON:
				if ( id == B_CLOSE ) closing = TRUE;
				else if ( id == B_EDIT ) {
					if ( !edit_open() ) closing = TRUE;
					show();
				} else act(id);
				break;
			case UI_EV_DROP:
				dropped();
				break;
			default:
				break;
			}
		}
		if ( again && !closing ) show();
	}
	if ( watch_key > 0 ) ob_cls_obj(watch_key);
	ui_close(&ui);
	rt_say("tacl route: window closed\n");
	return 0;
}
