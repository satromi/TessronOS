/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route_rec.c
 *	お回し: the records of a route object read and written (route.h)
 *
 *	Record 2 is read whole into an RSTATE and written whole again with
 *	ob_rpl_rec, so that a cut in the power leaves it as it was or as it
 *	became, never half of each. Whoever writes it -- the manager, the
 *	window, tacl running a step -- opens the route keeping the other
 *	writers out (OB_O_WEXCL) for as long as it reads, changes and writes
 *	it back.
 */

#include <stdarg.h>
#include "route_int.h"
#include <ts/dtreq.h>
#include "../dtask.h"
#include "tacl_seal.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define DIFF_TRON_UNIX	473385600000ULL		/* ms from 1970-01-01 to 1985-01-01 */
#define LOG_ROOM	256

/* ---------------------------------------------------------------- a growing text */

LOCAL BOOL buf_room( RTBUF *b, INT more )
{
	INT	cap;
	char	*ns;

	if ( b->bad ) return FALSE;
	if ( b->n + more + 1 <= b->cap ) return TRUE;
	cap = ( b->cap > 0 ) ? b->cap : 256;
	while ( cap < b->n + more + 1 ) cap *= 2;
	ns = (char *)realloc(b->s, (size_t)cap);
	if ( ns == NULL ) {
		b->bad = TRUE;
		return FALSE;
	}
	b->s = ns;
	b->cap = cap;
	return TRUE;
}

EXPORT void rt_buf_add( RTBUF *b, CONST char *s, INT n )
{
	if ( n <= 0 || !buf_room(b, n) ) return;
	memcpy(b->s + b->n, s, (size_t)n);
	b->n += n;
	b->s[b->n] = 0;
}

EXPORT void rt_buf_str( RTBUF *b, CONST char *s )
{
	if ( s != NULL ) rt_buf_add(b, s, (INT)strlen(s));
}

EXPORT void rt_buf_fmt( RTBUF *b, CONST char *fmt, ... )
{
	char	t[256];
	va_list	ap;
	INT	n;

	va_start(ap, fmt);
	n = vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	if ( n >= (INT)sizeof(t) ) n = (INT)sizeof(t) - 1;
	rt_buf_add(b, t, n);
}

EXPORT void rt_buf_json( RTBUF *b, CONST char *s )
{
	CONST UB	*p = (CONST UB *)( ( s != NULL ) ? s : "" );

	rt_buf_add(b, "\"", 1);
	for ( ; *p != 0; p++ ) {
		if ( *p == '"' ) rt_buf_add(b, "\\\"", 2);
		else if ( *p == '\\' ) rt_buf_add(b, "\\\\", 2);
		else if ( *p == '\n' ) rt_buf_add(b, "\\n", 2);
		else if ( *p == '\r' ) rt_buf_add(b, "\\r", 2);
		else if ( *p == '\t' ) rt_buf_add(b, "\\t", 2);
		else if ( *p < 0x20 ) rt_buf_fmt(b, "\\u%04x", *p);
		else rt_buf_add(b, (CONST char *)p, 1);
	}
	rt_buf_add(b, "\"", 1);
}

EXPORT void rt_buf_xml( RTBUF *b, CONST char *s )
{
	CONST char	*p = ( s != NULL ) ? s : "";

	for ( ; *p != 0; p++ ) {
		if ( *p == '<' ) rt_buf_str(b, "&lt;");
		else if ( *p == '>' ) rt_buf_str(b, "&gt;");
		else if ( *p == '&' ) rt_buf_str(b, "&amp;");
		else if ( *p == '"' ) rt_buf_str(b, "&quot;");
		else if ( *p == '\n' || *p == '\r' ) rt_buf_add(b, " ", 1);
		/* the other control characters (ESC in a program's arguments) are no XML text: left out */
		else if ( ( (UB)*p < 0x20 && *p != '\t' ) || *p == 0x7f ) continue;
		else rt_buf_add(b, p, 1);
	}
}

EXPORT void rt_buf_free( RTBUF *b )
{
	free(b->s);
	memset(b, 0, sizeof(*b));
}

EXPORT void rt_say( CONST char *fmt, ... )
{
	char	s[320];
	va_list	ap;

	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	DLOG(APP, (CONST UB *)s);
}

EXPORT void rt_uuid_text( CONST TS_UUID *u, char *out )
{
	if ( ts_uuid_to_str(u, out, 37) < E_OK ) out[0] = 0;
}

/* ---------------------------------------------------------------- times */

EXPORT UD rt_now( void )
{
	SYSTIM	t;

	if ( tk_get_tim(&t) < E_OK ) return 0;
	return ( (UD)(UW)t.hi << 32 ) | (UD)(UW)t.lo;
}

/* Days since 1970-01-01 of a date of the proleptic Gregorian calendar */
LOCAL D days_of( D y, INT m, INT d )
{
	D	era, yoe, doy, doe;

	y -= ( m <= 2 );
	era = ( y >= 0 ? y : y - 399 ) / 400;
	yoe = y - era * 400;
	doy = ( 153 * ( m + ( m > 2 ? -3 : 9 ) ) + 2 ) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

EXPORT void rt_iso( UD ms, char *out )
{
	D	z = (D)( ( ms + DIFF_TRON_UNIX ) / 1000 / 86400 ) + 719468;
	D	secs = (D)( ( ms + DIFF_TRON_UNIX ) / 1000 % 86400 );
	D	era = ( z >= 0 ? z : z - 146096 ) / 146097;
	D	doe = z - era * 146097;
	D	yoe = ( doe - doe / 1460 + doe / 36524 - doe / 146096 ) / 365;
	D	y = yoe + era * 400;
	D	doy = doe - ( 365 * yoe + yoe / 4 - yoe / 100 );
	D	mp = ( 5 * doy + 2 ) / 153;
	D	d = doy - ( 153 * mp + 2 ) / 5 + 1;
	D	m = mp + ( mp < 10 ? 3 : -9 );

	if ( m <= 2 ) y++;
	snprintf(out, 21, "%04d-%02d-%02dT%02d:%02d:%02dZ", (int)y, (int)m, (int)d,
		 (int)( secs / 3600 ), (int)( secs / 60 % 60 ), (int)( secs % 60 ));
}

LOCAL BOOL digits( CONST char *s, INT n, INT *v )
{
	INT	i, x = 0;

	for ( i = 0; i < n; i++ ) {
		if ( s[i] < '0' || s[i] > '9' ) return FALSE;
		x = x * 10 + ( s[i] - '0' );
	}
	*v = x;
	return TRUE;
}

EXPORT BOOL rt_time( CONST char *s, UD *p_ms )
{
	INT	y, mo, d, h = 0, mi = 0, se = 0;
	D	t;

	if ( s == NULL || strlen(s) < 10 || !digits(s, 4, &y) || s[4] != '-' || !digits(s + 5, 2, &mo)
	  || s[7] != '-' || !digits(s + 8, 2, &d) ) {
		return FALSE;
	}
	if ( s[10] == 'T' ) {
		if ( strlen(s) < 16 || !digits(s + 11, 2, &h) || s[13] != ':' || !digits(s + 14, 2, &mi) ) {
			return FALSE;
		}
		if ( s[16] == ':' && !digits(s + 17, 2, &se) ) return FALSE;
	}
	if ( mo < 1 || mo > 12 || d < 1 || d > 31 ) return FALSE;
	t = days_of(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
	t = t * 1000 - (D)DIFF_TRON_UNIX;
	if ( t < 0 ) return FALSE;
	*p_ms = (UD)t;
	return TRUE;
}

EXPORT BOOL rt_dur( CONST char *s, UD *p_ms )
{
	UD	ms = 0, v;
	BOOL	time = FALSE, any = FALSE;

	if ( s == NULL || *s != 'P' ) return FALSE;
	for ( s++; *s != 0; ) {
		if ( *s == 'T' ) {
			time = TRUE;
			s++;
			continue;
		}
		if ( *s < '0' || *s > '9' ) return FALSE;
		for ( v = 0; *s >= '0' && *s <= '9'; s++ ) v = v * 10 + (UD)( *s - '0' );
		switch ( *s ) {
		case 'W': ms += v * 7 * 86400000ULL; break;
		case 'D': ms += v * 86400000ULL; break;
		case 'H': ms += v * 3600000ULL; break;
		case 'M': ms += time ? v * 60000ULL : v * 30 * 86400000ULL; break;
		case 'S': ms += v * 1000ULL; break;
		default: return FALSE;
		}
		s++;
		any = TRUE;
	}
	if ( !any ) return FALSE;
	*p_ms = ms;
	return TRUE;
}

EXPORT UD rt_due( CONST char *until, UD start )
{
	UD	v;

	if ( until == NULL || until[0] == 0 ) return 0;
	if ( rt_dur(until, &v) ) return start + v;
	if ( rt_time(until, &v) ) return v;
	return 0;
}

/* ---------------------------------------------------------------- record 2 */

EXPORT void rs_set( char **field, CONST char *s )
{
	char	*d = NULL;

	if ( s != NULL ) {
		d = (char *)malloc(strlen(s) + 1);
		if ( d != NULL ) strcpy(d, s);
	}
	free(*field);
	*field = d;
}

EXPORT void rs_init( RSTATE *st )
{
	memset(st, 0, sizeof(*st));
	strcpy(st->state, RT_IDLE);
}

EXPORT void rs_free( RSTATE *st )
{
	INT	i;

	for ( i = 0; i < st->n; i++ ) {
		free(st->s[i].result);
		free(st->s[i].error);
		free(st->s[i].saved);
	}
	free(st->s);
	rs_init(st);
}

EXPORT ER rs_size( RSTATE *st, INT n )
{
	RSTEP	*ns;
	INT	i;

	if ( n <= st->n ) return E_OK;
	ns = (RSTEP *)realloc(st->s, sizeof(RSTEP) * (size_t)n);
	if ( ns == NULL ) return E_NOMEM;
	for ( i = st->n; i < n; i++ ) {
		memset(&ns[i], 0, sizeof(ns[i]));
		strcpy(ns[i].status, ROUTE_ST_WAIT);
	}
	st->s = ns;
	st->n = n;
	return E_OK;
}

/* A span's text copied, ending in 0 */
LOCAL char *span_dup( CONST T_JSON *v )
{
	char	*d = (char *)malloc((size_t)v->len + 1);

	if ( d != NULL ) {
		memcpy(d, v->s, (size_t)v->len);
		d[v->len] = 0;
	}
	return d;
}

/* A string member's words, NULL when it is none or empty */
LOCAL char *str_dup( CONST T_JSON *o, CONST char *name )
{
	T_JSON	v;
	char	*d;
	INT	n;

	if ( js_get(o, name, &v) < E_OK || js_type(&v) != JS_STRING ) return NULL;
	d = (char *)malloc((size_t)v.len + 1);
	if ( d == NULL ) return NULL;
	n = js_str(&v, (UB *)d, v.len + 1);
	if ( n <= 0 ) {
		free(d);
		return NULL;
	}
	return d;
}

LOCAL UD time_of( CONST T_JSON *o, CONST char *name )
{
	char	t[40];
	UD	ms = 0;

	if ( js_get_str(o, name, (UB *)t, sizeof(t)) <= 0 || !rt_time(t, &ms) ) return 0;
	return ms;
}

/* A member's JSON value, NULL when it is not there or null */
LOCAL char *val_dup( CONST T_JSON *o, CONST char *name )
{
	T_JSON	v;

	if ( js_get(o, name, &v) < E_OK || js_type(&v) == JS_NULL ) return NULL;
	return span_dup(&v);
}

EXPORT ER rs_parse( CONST UB *text, INT len, RSTATE *st )
{
	T_JSON	root, steps, it;
	INT	i;
	ER	er;

	rs_free(st);
	if ( text == NULL || len <= 0 ) return E_OK;		/* nothing yet: idle */
	if ( js_parse(text, len, &root) < E_OK || js_type(&root) != JS_OBJECT ) return E_PAR;
	if ( js_get_str(&root, "state", (UB *)st->state, sizeof(st->state)) <= 0 ) strcpy(st->state, RT_IDLE);
	st->cur = (INT)js_get_num(&root, "cur", 0);
	st->serial = (UW)js_get_num(&root, "serial", 0);
	st->at = (INT)js_get_num(&root, "at", 0);
	(void)js_get_str(&root, "card", (UB *)st->card, sizeof(st->card));
	if ( js_get(&root, "steps", &steps) < E_OK || js_type(&steps) != JS_ARRAY ) return E_OK;
	er = rs_size(st, js_count(&steps));
	if ( er < E_OK ) return er;
	it.s = NULL;
	for ( i = 0; i < st->n && js_next(&steps, &it); i++ ) {
		RSTEP	*s = &st->s[i];

		if ( js_type(&it) != JS_OBJECT ) continue;
		if ( js_get_str(&it, "status", (UB *)s->status, sizeof(s->status)) <= 0 ) {
			strcpy(s->status, ROUTE_ST_WAIT);
		}
		s->start = time_of(&it, "start");
		s->end = time_of(&it, "end");
		s->due = time_of(&it, "due");
		(void)js_get_str(&it, "proc", (UB *)s->proc, sizeof(s->proc));
		s->tries = (INT)js_get_num(&it, "tries", 0);
		s->mark = (UW)js_get_num(&it, "mark", 0);
		(void)js_get_str(&it, "who", (UB *)s->who, sizeof(s->who));
		s->result = val_dup(&it, "result");
		s->error = str_dup(&it, "error");
		s->saved = val_dup(&it, "saved");
	}
	return E_OK;
}

LOCAL void put_time( RTBUF *b, CONST char *name, UD ms )
{
	char	t[24];

	if ( ms == 0 ) return;
	rt_iso(ms, t);
	rt_buf_fmt(b, ",\"%s\":\"%s\"", name, t);
}

EXPORT ER rs_text( CONST RSTATE *st, RTBUF *b )
{
	INT	i;

	rt_buf_str(b, "{\"state\":");
	rt_buf_json(b, st->state);
	rt_buf_fmt(b, ",\"cur\":%d,\"serial\":%u,\"at\":%d,\"card\":", st->cur, (unsigned)st->serial, st->at);
	rt_buf_json(b, st->card);
	rt_buf_str(b, ",\"steps\":[");
	for ( i = 0; i < st->n; i++ ) {
		CONST RSTEP	*s = &st->s[i];

		if ( i > 0 ) rt_buf_str(b, ",");
		rt_buf_str(b, "{\"status\":");
		rt_buf_json(b, s->status);
		put_time(b, "start", s->start);
		put_time(b, "end", s->end);
		put_time(b, "due", s->due);
		if ( s->proc[0] != 0 ) rt_buf_fmt(b, ",\"proc\":\"%s\"", s->proc);
		if ( s->tries != 0 ) rt_buf_fmt(b, ",\"tries\":%d", s->tries);
		if ( s->mark != 0 ) rt_buf_fmt(b, ",\"mark\":%u", (unsigned)s->mark);
		if ( s->who[0] != 0 ) rt_buf_fmt(b, ",\"who\":\"%s\"", s->who);
		if ( s->result != NULL ) {
			rt_buf_str(b, ",\"result\":");
			rt_buf_str(b, s->result);
		}
		if ( s->error != NULL ) {
			rt_buf_str(b, ",\"error\":");
			rt_buf_json(b, s->error);
		}
		if ( s->saved != NULL ) {
			rt_buf_str(b, ",\"saved\":");
			rt_buf_str(b, s->saved);
		}
		rt_buf_str(b, "}");
	}
	rt_buf_str(b, "]}\n");
	return b->bad ? E_NOMEM : E_OK;
}

/* ---------------------------------------------------------------- the object */

/* The records up to the answer (record 4) made, each of its type, when there are fewer */
LOCAL ER make_records( ID key )
{
	static CONST char	log0[] = "<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n</document>\n</tad>\n";
	T_OBREC	recs[8];
	INT	cnt = 0, recno = -1;
	SZ	asz = 0;
	ER	er;

	er = ob_lst_rec(key, recs, 8, &cnt);
	if ( er < E_OK ) return er;
	while ( er >= E_OK && cnt <= ROUTE_REC_ANSWER ) {
		if ( cnt == ROUTE_REC_TEXT || cnt == ROUTE_REC_LOG ) {
			er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
			if ( er >= E_OK && cnt == ROUTE_REC_LOG ) {
				er = ob_wri_rec(key, recno, 0, log0, (SZ)strlen(log0), &asz);
			}
		} else {
			er = ob_apd_rec(key, OB_RT_SYSDATA, 0, &recno);
		}
		cnt++;
	}
	return er;
}

/*
 * A route opened with OB_OP_EXEC as well when the opener may control it:
 * while a step is put to another user, records 0 to 3 are limited to a
 * key that may (rt_acl_user, RT_RLIM), which the person who called and
 * the owner have by an entry of their own. One who may not opens it
 * without, as before.
 */
LOCAL ID open_ctl( CONST TS_UUID *u, UINT ops, BOOL conf )
{
	/* asked first, as access(2): a refusal of an open would be noted on the console */
	if ( ob_acc_obj(u, ops | OB_OP_EXEC) >= E_OK ) ops |= OB_OP_EXEC;
	return conf ? ui_conf_open(u, ops) : ob_opn_obj(u, ops);
}

EXPORT ID rt_open( CONST TS_UUID *u )
{
	ID	key = open_ctl(u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD, TRUE);
	ER	er;

	if ( key <= 0 ) return ( key < 0 ) ? key : E_SYS;
	er = make_records(key);
	if ( er < E_OK ) {
		ob_cls_obj(key);
		return er;
	}
	return key;
}

EXPORT ID rt_open_read( CONST TS_UUID *u )
{
	ID	key = open_ctl(u, OB_OP_R, FALSE);

	return ( key == 0 ) ? E_SYS : key;
}

/* A record whole, NULL and 0 when it is empty or not there */
LOCAL INT rec_all( ID key, INT recno, UB **p_buf )
{
	INT	cap = 0, n;

	n = ui_key_all(key, recno, 0, p_buf, &cap);
	if ( n < 0 ) {
		*p_buf = NULL;
		return 0;
	}
	return n;
}

EXPORT ER rs_load( ID key, RSTATE *st )
{
	UB	*b = NULL;
	INT	n = rec_all(key, ROUTE_REC_STATE, &b);
	ER	er = rs_parse(b, n, st);

	free(b);
	return er;
}

EXPORT ER rs_store( ID key, RSTATE *st )
{
	RTBUF	b;
	ER	er;

	memset(&b, 0, sizeof(b));
	st->serial++;
	er = rs_text(st, &b);
	if ( er >= E_OK ) er = ob_rpl_rec(key, ROUTE_REC_STATE, b.s, (SZ)b.n);
	rt_buf_free(&b);
	return er;
}

EXPORT ER rt_path( ID key, UB **p_text, T_JSON *root )
{
	UB	*b = NULL;
	INT	n = rec_all(key, ROUTE_REC_PATH, &b);

	*p_text = b;
	if ( n <= 0 || js_parse(b, n, root) < E_OK || js_type(root) != JS_OBJECT ) {
		static CONST UB	empty[] = "{}";

		(void)js_parse(empty, 2, root);
		return ( n <= 0 ) ? E_OK : E_PAR;
	}
	return E_OK;
}

EXPORT INT rt_steps( CONST T_JSON *root, T_JSON *steps )
{
	if ( js_get(root, "steps", steps) < E_OK || js_type(steps) != JS_ARRAY ) return 0;
	return js_count(steps);
}

EXPORT BOOL rt_step_at( CONST T_JSON *steps, INT n, T_JSON *step )
{
	INT	i = 0;

	step->s = NULL;
	while ( js_next(steps, step) ) {
		if ( ++i == n ) return (BOOL)( js_type(step) == JS_OBJECT );
	}
	return FALSE;
}

EXPORT INT rt_num( CONST T_JSON *o, CONST char *name, INT dflt )
{
	return (INT)js_get_num(o, name, (D)dflt);
}

EXPORT void rt_str( CONST T_JSON *o, CONST char *name, char *out, INT max, CONST char *dflt )
{
	if ( js_get_str(o, name, (UB *)out, max) <= 0 ) snprintf(out, (size_t)max, "%s", dflt);
}

EXPORT char *rt_raw( CONST T_JSON *o, CONST char *name )
{
	return val_dup(o, name);
}

/* ---------------------------------------------------------------- record 0's links */

/* The value of attribute name in the tag from t to e, into out */
LOCAL BOOL tag_attr( CONST char *t, CONST char *e, CONST char *name, char *out, INT max )
{
	INT	nl = (INT)strlen(name);
	CONST char *p;

	for ( p = t; p + nl + 2 < e; p++ ) {
		if ( ( p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' ) && memcmp(p, name, (size_t)nl) == 0
		  && p[nl] == '=' && p[nl + 1] == '"' ) {
			CONST char	*v = p + nl + 2, *q = v;
			INT		n;

			while ( q < e && *q != '"' ) q++;
			n = (INT)( q - v );
			if ( n >= max ) n = max - 1;
			memcpy(out, v, (size_t)n);
			out[n] = 0;
			return TRUE;
		}
	}
	return FALSE;
}

/* The object a link's id names: "uuid", "uuid_0.xtad", "volume/uuid..." */
LOCAL BOOL id_target( CONST char *id, TS_UUID *u )
{
	CONST char	*p = strrchr(id, '/');
	char		t[37];

	p = ( p != NULL ) ? p + 1 : id;
	if ( strlen(p) < 36 ) return FALSE;
	memcpy(t, p, 36);
	t[36] = 0;
	return (BOOL)( ts_str_to_uuid(t, u) >= E_OK );
}

EXPORT ER rt_link( ID key, INT n, TS_UUID *p_target )
{
	UB	*b = NULL;
	INT	len = rec_all(key, ROUTE_REC_TEXT, &b), k = 0;
	CONST char *p, *e, *end;
	char	id[160];
	ER	er = E_NOEXS;

	if ( b == NULL || n <= 0 ) {
		free(b);
		return E_NOEXS;
	}
	end = (CONST char *)b + len;
	for ( p = (CONST char *)b; ( p = strstr(p, "<link") ) != NULL && p < end; p = e ) {
		e = strchr(p, '>');
		if ( e == NULL ) break;
		if ( p[5] != ' ' && p[5] != '\t' && p[5] != '\n' && p[5] != '/' && p[5] != '>' ) continue;
		if ( ++k == n ) {
			if ( tag_attr(p + 5, e, "id", id, sizeof(id)) && id_target(id, p_target) ) er = E_OK;
			break;
		}
	}
	free(b);
	return er;
}

EXPORT INT rt_link_count( ID key )
{
	UB	*b = NULL;
	INT	len = rec_all(key, ROUTE_REC_TEXT, &b), k = 0;
	CONST char *p, *end;

	if ( b == NULL ) return 0;
	end = (CONST char *)b + len;
	for ( p = (CONST char *)b; ( p = strstr(p, "<link") ) != NULL && p < end; p += 5 ) {
		if ( p[5] == ' ' || p[5] == '\t' || p[5] == '\n' || p[5] == '/' || p[5] == '>' ) k++;
	}
	free(b);
	return k;
}

/* ---------------------------------------------------------------- steps put in */

/* A step's text with the step numbers its branch names (then, else, of) from at on one more */
LOCAL void step_shifted( RTBUF *o, CONST T_JSON *step, INT at )
{
	static CONST char * CONST names[] = { "then", "else", "of" };
	T_JSON	v[3];
	BOOL	has[3];
	CONST UB *p = step->s, *end = step->s + step->len;
	INT	i, k;
	D	n;
	char	kind[16];

	rt_str(step, "kind", kind, sizeof(kind), "");
	for ( i = 0; i < 3; i++ ) {
		has[i] = (BOOL)( strcmp(kind, "branch") == 0 && js_get(step, names[i], &v[i]) >= E_OK
				 && js_num(&v[i], &n) >= E_OK && n >= at );
	}
	/* the numbers replaced in the order they stand in the text */
	for ( ;; ) {
		k = -1;
		for ( i = 0; i < 3; i++ ) {
			if ( has[i] && v[i].s >= p && ( k < 0 || v[i].s < v[k].s ) ) k = i;
		}
		if ( k < 0 ) break;
		rt_buf_add(o, (CONST char *)p, (INT)( v[k].s - p ));
		(void)js_num(&v[k], &n);
		rt_buf_fmt(o, "%d", (int)( n + 1 ));
		p = v[k].s + v[k].len;
		has[k] = FALSE;
	}
	rt_buf_add(o, (CONST char *)p, (INT)( end - p ));
}

EXPORT ER rt_path_insert( ID key, INT at, CONST char *step )
{
	T_JSON	root, steps, it;
	UB	*text = NULL;
	RTBUF	o;
	INT	i = 0, n;
	BOOL	put = FALSE, first = TRUE;
	ER	er;

	er = rt_path(key, &text, &root);
	if ( er < E_OK ) {
		free(text);
		return er;
	}
	memset(&o, 0, sizeof(o));
	n = rt_steps(&root, &steps);
	if ( n == 0 && ( js_get(&root, "steps", &steps) < E_OK || js_type(&steps) != JS_ARRAY ) ) {
		/* no steps yet: the member put first in the object */
		CONST UB	*b = root.s + 1;

		rt_buf_str(&o, "{\"steps\":[");
		rt_buf_str(&o, step);
		rt_buf_str(&o, "]");
		while ( b < root.s + root.len && ( *b == ' ' || *b == '\n' || *b == '\t' || *b == '\r' ) ) b++;
		if ( *b != '}' ) rt_buf_str(&o, ",");
		rt_buf_add(&o, (CONST char *)b, (INT)( root.s + root.len - b ));
	} else {
		rt_buf_add(&o, (CONST char *)text, (INT)( steps.s - text ));
		rt_buf_str(&o, "[");
		it.s = NULL;
		while ( js_next(&steps, &it) ) {
			if ( ++i == at ) {
				if ( !first ) rt_buf_str(&o, ",");
				rt_buf_str(&o, step);
				first = FALSE;
				put = TRUE;
			}
			if ( !first ) rt_buf_str(&o, ",");
			step_shifted(&o, &it, at);
			first = FALSE;
		}
		if ( !put ) {
			if ( !first ) rt_buf_str(&o, ",");
			rt_buf_str(&o, step);
		}
		rt_buf_str(&o, "]");
		rt_buf_str(&o, (CONST char *)( steps.s + steps.len ));
	}
	free(text);
	er = o.bad ? E_NOMEM : ob_rpl_rec(key, ROUTE_REC_PATH, o.s, (SZ)o.n);
	rt_buf_free(&o);
	return er;
}

/*
 * Where old step k (1 up) stands among the new ones: its place, or for
 * one taken out the place of the first after it that stays; 0 none
 */
LOCAL INT step_moved( CONST INT *from, INT n, INT nold, INT k )
{
	INT	i, j;

	for ( j = k; j <= nold; j++ ) {
		for ( i = 0; i < n; i++ ) {
			if ( from[i] == j ) return i + 1;
		}
	}
	return 0;
}

/* A step's text with the step numbers its branch names (then, else, of) as the steps moved */
LOCAL void step_mapped( RTBUF *o, CONST T_JSON *step, CONST INT *from, INT n, INT nold )
{
	static CONST char * CONST names[] = { "then", "else", "of" };
	T_JSON	v[3];
	BOOL	has[3];
	CONST UB *p = step->s, *end = step->s + step->len;
	INT	i, k;
	D	d;
	char	kind[16];

	rt_str(step, "kind", kind, sizeof(kind), "");
	for ( i = 0; i < 3; i++ ) {
		has[i] = (BOOL)( strcmp(kind, "branch") == 0 && js_get(step, names[i], &v[i]) >= E_OK
				 && js_num(&v[i], &d) >= E_OK && d >= 1 && d <= nold );
	}
	for ( ;; ) {
		k = -1;
		for ( i = 0; i < 3; i++ ) {
			if ( has[i] && v[i].s >= p && ( k < 0 || v[i].s < v[k].s ) ) k = i;
		}
		if ( k < 0 ) break;
		rt_buf_add(o, (CONST char *)p, (INT)( v[k].s - p ));
		(void)js_num(&v[k], &d);
		rt_buf_fmt(o, "%d", (int)step_moved(from, n, nold, (INT)d));
		p = v[k].s + v[k].len;
		has[k] = FALSE;
	}
	rt_buf_add(o, (CONST char *)p, (INT)( end - p ));
}

EXPORT ER rt_path_steps( ID key, CONST INT *from, INT n, CONST char *CONST *put )
{
	T_JSON	root, steps, it, *old = NULL;
	UB	*text = NULL;
	RTBUF	o;
	INT	nold, i;
	ER	er;

	er = rt_path(key, &text, &root);
	if ( er < E_OK ) {
		free(text);
		return er;
	}
	nold = rt_steps(&root, &steps);
	if ( nold > 0 ) {
		old = (T_JSON *)calloc((size_t)nold, sizeof(T_JSON));
		if ( old == NULL ) {
			free(text);
			return E_NOMEM;
		}
		it.s = NULL;
		for ( i = 0; i < nold && js_next(&steps, &it); i++ ) old[i] = it;
	} else if ( js_get(&root, "steps", &steps) < E_OK || js_type(&steps) != JS_ARRAY ) {
		/* no steps yet: an empty array put first, and the steps into it */
		RTBUF	b;
		CONST UB *p = root.s + 1;

		memset(&b, 0, sizeof(b));
		rt_buf_str(&b, "{\"steps\":[]");
		while ( p < root.s + root.len && ( *p == ' ' || *p == '\n' || *p == '\t' || *p == '\r' ) ) p++;
		if ( *p != '}' ) rt_buf_str(&b, ",");
		rt_buf_add(&b, (CONST char *)p, (INT)( root.s + root.len - p ));
		free(text);
		if ( b.bad ) {
			rt_buf_free(&b);
			return E_NOMEM;
		}
		text = (UB *)b.s;
		if ( js_parse(text, b.n, &root) < E_OK || js_get(&root, "steps", &steps) < E_OK ) {
			free(text);
			return E_PAR;
		}
	}
	memset(&o, 0, sizeof(o));
	rt_buf_add(&o, (CONST char *)text, (INT)( steps.s - text ));
	rt_buf_str(&o, "[");
	for ( i = 0; i < n; i++ ) {
		if ( i > 0 ) rt_buf_str(&o, ",");
		if ( from[i] >= 1 && from[i] <= nold ) {
			step_mapped(&o, &old[from[i] - 1], from, n, nold);
		} else if ( put != NULL && put[i] != NULL ) {
			rt_buf_str(&o, put[i]);
		} else {
			rt_buf_str(&o, "{\"kind\":\"wait\",\"after\":\"PT0S\"}");
		}
	}
	rt_buf_str(&o, "]");
	rt_buf_str(&o, (CONST char *)( steps.s + steps.len ));
	free(old);
	free(text);
	er = o.bad ? E_NOMEM : ob_rpl_rec(key, ROUTE_REC_PATH, o.s, (SZ)o.n);
	rt_buf_free(&o);
	return er;
}

EXPORT ER rs_steps( RSTATE *st, CONST INT *from, INT n )
{
	RSTEP	*ns = NULL;
	INT	i, nold = st->n;

	if ( n > 0 ) {
		ns = (RSTEP *)calloc((size_t)n, sizeof(RSTEP));
		if ( ns == NULL ) return E_NOMEM;
	}
	for ( i = 0; i < n; i++ ) {
		if ( from[i] >= 1 && from[i] <= nold ) {
			ns[i] = st->s[from[i] - 1];
			memset(&st->s[from[i] - 1], 0, sizeof(RSTEP));	/* moved: not let go below */
		} else {
			strcpy(ns[i].status, ROUTE_ST_WAIT);
		}
	}
	for ( i = 0; i < nold; i++ ) {
		free(st->s[i].result);
		free(st->s[i].error);
		free(st->s[i].saved);
	}
	if ( st->cur > nold ) st->cur = n + 1;		/* past the last: past it still */
	else if ( st->cur >= 1 ) st->cur = step_moved(from, n, nold, st->cur);
	free(st->s);
	st->s = ns;
	st->n = n;
	return E_OK;
}

EXPORT ER rs_insert( RSTATE *st, INT at )
{
	INT	n = st->n, i;
	ER	er;

	if ( at < 1 ) at = 1;
	if ( at > n + 1 ) at = n + 1;
	er = rs_size(st, n + 1);
	if ( er < E_OK ) return er;
	for ( i = n; i >= at; i-- ) st->s[i] = st->s[i - 1];
	memset(&st->s[at - 1], 0, sizeof(RSTEP));
	strcpy(st->s[at - 1].status, ROUTE_ST_WAIT);
	if ( st->cur >= at ) st->cur++;
	return E_OK;
}

/* ---------------------------------------------------------------- another user's leave */

/*
 * What records 0 to 3 -- what the route is, its steps, how far it has
 * gone, its log -- let through while another user has leave on the
 * route: only a key that may also control the object (a limit naming
 * OB_OP_EXEC, knl_ob_permit), which the person who started it and its
 * owner are given by an entry of their own, and the administrators
 * hold. Record 4 (ROUTE_REC_ANSWER) has no limit: the one record the
 * user given leave reads and writes, so that what they write is never a
 * step that runs with the rights of the person who started the route.
 */
#define RT_RLIM		( OB_OP_READ | OB_OP_WRITE | OB_OP_RECORD | OB_OP_EXEC )

LOCAL BOOL same_user( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( memcmp(a, b, sizeof(TS_UUID)) == 0 );
}

/* An entry of the list for user with ops added (its ops made ops when replace); the entries after it */
LOCAL INT ace_put( T_OBPRT *np, INT n, CONST TS_UUID *user, UINT ops, BOOL replace )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( np->acl[i].kind == OB_ACE_USER && same_user(&np->acl[i].who, user) ) {
			np->acl[i].ops = replace ? ops : ( np->acl[i].ops | ops );
			return n;
		}
	}
	memset(&np->acl[n], 0, sizeof(T_OBACE));
	np->acl[n].kind = OB_ACE_USER;
	np->acl[n].who = *user;
	np->acl[n].ops = ops;
	return n + 1;
}

/* The route's protection read whole, in memory of its own (free it) */
LOCAL ER prt_read( CONST TS_UUID *route, T_OBPRT **p_prt )
{
	T_OBPRT	*p;
	SZ	asz = 0, cap = (SZ)OB_PRT_SIZE(4, 4);
	ER	er;

	*p_prt = NULL;
	for ( ;; ) {
		p = (T_OBPRT *)malloc((size_t)cap);
		if ( p == NULL ) return E_NOMEM;
		asz = 0;
		er = ob_get_prt(route, p, cap, &asz);
		if ( er >= E_OK && asz <= cap ) {
			*p_prt = p;
			return E_OK;
		}
		free(p);
		if ( ( er < E_OK && er != E_LIMIT ) || asz <= cap ) return ( er < E_OK ) ? er : E_SYS;
		cap = asz;
	}
}

/*
 * The route's protection with an entry of its access control list for
 * user given ops (grant) or taken away (ops 0). Granting also limits
 * records 0 to 3 to RT_RLIM, the person who calls and the owner given
 * OB_OP_EXEC by an entry of their own; taking away lifts those limits
 * and those entries again. One step under way at a time puts a route to
 * another user, so the limits are the leave of that one. What the owner
 * may change (OB_OP_PROT), as the person's own route is.
 */
EXPORT ER rt_acl_user( CONST TS_UUID *route, CONST TS_UUID *user, UINT ops )
{
	static CONST TS_UUID	nobody;
	T_OBPRT		*op = NULL, *np;
	T_OBRMASK	*om, *nm;
	T_OBCRD		*crd;
	INT		i, n = 0, nr = 0;
	BOOL		there = FALSE;
	ER		er;

	er = prt_read(route, &op);
	if ( er < E_OK ) return er;
	np = (T_OBPRT *)malloc((size_t)OB_PRT_SIZE(op->nacl + 3, op->nrmask + ROUTE_REC_LOG + 1));
	crd = (T_OBCRD *)malloc(sizeof(T_OBCRD));
	if ( np == NULL || crd == NULL ) {
		free(op);
		free(np);
		free(crd);
		return E_NOMEM;
	}
	*np = *op;
	for ( i = 0; i < op->nacl; i++ ) {
		CONST T_OBACE	*a = &op->acl[i];

		if ( a->kind == OB_ACE_USER && same_user(&a->who, user) ) {
			there = TRUE;
			if ( ops == 0 ) continue;
			np->acl[n] = *a;
			np->acl[n++].ops = ops;
			continue;
		}
		/* the entries that gave control alone, there for the limits, go with them */
		if ( ops == 0 && a->kind == OB_ACE_USER && a->ops == OB_OP_EXEC ) continue;
		np->acl[n++] = *a;
	}
	if ( !there && ops != 0 ) n = ace_put(np, n, user, ops, TRUE);
	if ( ops != 0 ) {
		if ( ob_get_crd(crd) >= E_OK ) n = ace_put(np, n, &crd->user, OB_OP_EXEC, FALSE);
		if ( !same_user(&op->owner, &nobody) ) n = ace_put(np, n, &op->owner, OB_OP_EXEC, FALSE);
	}
	np->nacl = n;
	om = OB_PRT_RMASK(op);
	nm = OB_PRT_RMASK(np);
	for ( i = 0; i < op->nrmask; i++ ) {
		if ( om[i].recno >= ROUTE_REC_TEXT && om[i].recno <= ROUTE_REC_LOG && om[i].ops == RT_RLIM ) continue;
		nm[nr++] = om[i];
	}
	if ( ops != 0 ) {
		for ( i = ROUTE_REC_TEXT; i <= ROUTE_REC_LOG; i++ ) {
			nm[nr].recno = i;
			nm[nr++].ops = RT_RLIM;
		}
	}
	np->nrmask = nr;
	if ( there || ops != 0 ) er = ob_set_prt(route, np);
	free(op);
	free(np);
	free(crd);
	return er;
}

/* ---------------------------------------------------------------- record 4 */

EXPORT ER rt_answer_rec( ID key, UB **p_text, T_JSON *root )
{
	INT	n = rec_all(key, ROUTE_REC_ANSWER, p_text);

	memset(root, 0, sizeof(*root));
	if ( *p_text == NULL || n <= 0 ) return E_NOEXS;
	if ( js_parse(*p_text, n, root) < E_OK || js_type(root) != JS_OBJECT ) return E_PAR;
	return E_OK;
}

EXPORT ER rt_ask_put( ID key, INT step, CONST char *who, CONST char *ask )
{
	RTBUF	b;
	ER	er;

	memset(&b, 0, sizeof(b));
	rt_buf_fmt(&b, "{\"step\":%d,\"who\":", step);
	rt_buf_json(&b, who);
	rt_buf_str(&b, ",\"ask\":");
	rt_buf_json(&b, ask);
	rt_buf_str(&b, "}\n");
	er = b.bad ? E_NOMEM : ob_rpl_rec(key, ROUTE_REC_ANSWER, b.s, (SZ)b.n);
	rt_buf_free(&b);
	return er;
}

EXPORT ER rt_ask_clear( ID key )
{
	return ob_rpl_rec(key, ROUTE_REC_ANSWER, "", 0);
}

/*
 * The answer of the user a step is put to, written into record 4 with
 * the leave the step gave them: the request there kept, approved, by and
 * remark put with it. E_OBJ when record 4 asks no such step of them.
 */
EXPORT ER rt_answer_put( CONST TS_UUID *route, INT step, BOOL yes, CONST char *by, CONST char *remark )
{
	ID	key = ob_opn_obj(route, OB_OP_R | OB_OP_WRITE);
	UB	*text = NULL;
	T_JSON	root;
	RTBUF	b;
	char	who[40], *ask = NULL;
	ER	er;

	if ( key <= 0 ) return ( key < 0 ) ? key : E_SYS;
	er = rt_answer_rec(key, &text, &root);
	who[0] = 0;
	if ( er >= E_OK ) {
		(void)js_get_str(&root, "who", (UB *)who, sizeof(who));
		ask = str_dup(&root, "ask");
		if ( rt_num(&root, "step", 0) != step || strcmp(who, by) != 0 ) er = E_OBJ;
	}
	memset(&b, 0, sizeof(b));
	if ( er >= E_OK ) {
		rt_buf_fmt(&b, "{\"step\":%d,\"who\":", step);
		rt_buf_json(&b, who);
		rt_buf_str(&b, ",\"ask\":");
		rt_buf_json(&b, ( ask != NULL ) ? ask : "");
		rt_buf_fmt(&b, ",\"approved\":%s,\"by\":", yes ? "true" : "false");
		rt_buf_json(&b, by);
		rt_buf_str(&b, ",\"remark\":");
		rt_buf_json(&b, ( remark != NULL ) ? remark : "");
		rt_buf_str(&b, "}\n");
		er = b.bad ? E_NOMEM : ob_rpl_rec(key, ROUTE_REC_ANSWER, b.s, (SZ)b.n);
	}
	rt_buf_free(&b);
	free(ask);
	free(text);
	ob_cls_obj(key);
	return er;
}

/* ---------------------------------------------------------------- record 3 */

EXPORT ER rt_log_key( ID key, CONST char *line )
{
	UB	*b = NULL;
	INT	n = rec_all(key, ROUTE_REC_LOG, &b);
	RTBUF	o;
	CONST char *at = NULL;
	char	t[24];
	ER	er;

	memset(&o, 0, sizeof(o));
	if ( b != NULL ) at = strstr((CONST char *)b, "</document>");
	if ( at == NULL ) {
		rt_buf_str(&o, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n");
	} else {
		rt_buf_add(&o, (CONST char *)b, (INT)( at - (CONST char *)b ));
	}
	rt_iso(rt_now(), t);
	rt_buf_str(&o, "<p>");
	rt_buf_str(&o, t);
	rt_buf_str(&o, " ");
	rt_buf_xml(&o, line);
	rt_buf_str(&o, "</p>\n");
	if ( at != NULL ) rt_buf_str(&o, at);
	else rt_buf_str(&o, "</document>\n</tad>\n");
	(void)n;
	free(b);
	er = o.bad ? E_NOMEM : ob_rpl_rec(key, ROUTE_REC_LOG, o.s, (SZ)o.n);
	rt_buf_free(&o);
	return er;
}

EXPORT ER route_log( CONST TS_UUID *route, CONST char *line )
{
	ID	key = rt_open(route);
	ER	er;

	if ( key < E_OK ) return key;
	er = rt_log_key(key, line);
	ob_cls_obj(key);
	return er;
}

/* ---------------------------------------------------------------- what tacl calls */

EXPORT BOOL route_is( CONST TS_UUID *u )
{
	UB	b[16];
	SZ	asz = 0;
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);
	BOOL	yes = FALSE;

	if ( key <= 0 ) return FALSE;
	if ( ob_get_atv(key, (CONST UB *)"tessronos.tacl.route", b, sizeof(b) - 1, &asz) >= E_OK ) {
		b[asz] = 0;
		yes = (BOOL)( asz >= 4 && memcmp(b, "true", 4) == 0 );
	}
	ob_cls_obj(key);
	return yes;
}

EXPORT ER route_step_get( CONST TS_UUID *route, INT step, ROUTE_STEP *s )
{
	T_JSON	root, steps, st;
	RSTATE	rs;
	UB	*text = NULL;
	ID	key;
	ER	er;
	INT	doc;

	memset(s, 0, sizeof(*s));
	s->route = *route;
	s->step = step;
	key = rt_open_read(route);
	if ( key < E_OK ) return key;
	er = rt_path(key, &text, &root);
	if ( er >= E_OK && ( rt_steps(&root, &steps) < step || !rt_step_at(&steps, step, &st) ) ) er = E_NOEXS;
	if ( er >= E_OK ) {
		char	kind[16];

		rt_str(&st, "kind", kind, sizeof(kind), "");
		if ( strcmp(kind, "script") != 0 ) er = E_PAR;
	}
	if ( er >= E_OK ) er = rt_link(key, rt_num(&st, "script", 0), &s->script);
	if ( er >= E_OK ) {
		doc = rt_num(&st, "doc", rt_num(&root, "doc", 1));
		if ( rt_link(key, doc, &s->doc) < E_OK ) memset(&s->doc, 0, sizeof(s->doc));
		rt_str(&st, "fn", s->fn, sizeof(s->fn), "");
		s->args = rt_raw(&st, "args");
		rs_init(&rs);
		if ( rs_load(key, &rs) >= E_OK && step <= rs.n && rs.s[step - 1].saved != NULL ) {
			rs_set(&s->saved, rs.s[step - 1].saved);
		}
		rs_free(&rs);
		if ( s->args == NULL ) rs_set(&s->args, "null");
		if ( s->saved == NULL ) rs_set(&s->saved, "null");
		if ( s->args == NULL || s->saved == NULL ) er = E_NOMEM;
	}
	free(text);
	ob_cls_obj(key);
	if ( er < E_OK ) route_step_free(s);
	return er;
}

EXPORT void route_step_free( ROUTE_STEP *s )
{
	free(s->args);
	free(s->saved);
	s->args = s->saved = NULL;
}

EXPORT ER route_step_put( CONST TS_UUID *route, INT step, BOOL ok, CONST char *result, CONST char *error )
{
	RSTATE	st;
	ID	key = rt_open(route);
	ER	er;

	if ( key < E_OK ) return key;
	rs_init(&st);
	er = rs_load(key, &st);
	if ( er >= E_OK && ( step <= 0 || step > st.n || strcmp(st.s[step - 1].status, ROUTE_ST_RUN) != 0 ) ) {
		er = E_OBJ;
	}
	if ( er >= E_OK ) {
		RSTEP	*s = &st.s[step - 1];

		strcpy(s->status, ok ? ROUTE_ST_DONE : ROUTE_ST_FAILED);
		s->end = rt_now();
		rs_set(&s->result, ok ? ( ( result != NULL ) ? result : "null" ) : NULL);
		rs_set(&s->error, ok ? NULL : ( ( error != NULL ) ? error : "" ));
		er = rs_store(key, &st);
	}
	rs_free(&st);
	ob_cls_obj(key);
	return er;
}

EXPORT ER route_step_save( CONST TS_UUID *route, INT step, CONST char *json )
{
	RSTATE	st;
	ID	key = rt_open(route);
	ER	er;

	if ( key < E_OK ) return key;
	rs_init(&st);
	er = rs_load(key, &st);
	if ( er >= E_OK && ( step <= 0 || step > st.n ) ) er = E_PAR;
	if ( er >= E_OK ) {
		rs_set(&st.s[step - 1].saved, ( json != NULL ) ? json : "null");
		er = rs_store(key, &st);
	}
	rs_free(&st);
	ob_cls_obj(key);
	return er;
}

/* ---------------------------------------------------------------- the pins */

/*
 * The pins of a route (tessronos.tacl.pins, route.h): what the person
 * who started it allowed to run with their rights, as it was then.
 *
 *   "1 BY MAC HASH0 HASH1 UUID:DIGEST:NEEDS ..."
 *
 * BY the user who started it, HASH0 and HASH1 the SHA-256 of records 0
 * and 1, and for each script a step runs its UUID, the hash of the
 * script with what it imports (tsl_digest) and the SHA-256 of what it
 * declares (tsl_needs_of). MAC is the HMAC the object manager makes with
 * BY's key (ob_seal) of
 *
 *   "tacl-pins 1\n" ROUTE "\n" BY "\n" HASH0 "\n" HASH1 "\n" ENTRIES "\n"
 *
 * ROUTE the route's UUID and ENTRIES the UUID:DIGEST:NEEDS parted by
 * spaces: a route copied (another UUID), another user's manager, steps,
 * links or a script changed after it began, or none of it there (a route
 * of before R1.600) does not fit, and the route is stopped until its
 * person starts it again.
 */

LOCAL char *pin_text( CONST TS_UUID *route, CONST char *by, CONST char *h0, CONST char *h1, CONST char *ent )
{
	RTBUF	b;
	char	ru[40];

	memset(&b, 0, sizeof(b));
	rt_uuid_text(route, ru);
	rt_buf_str(&b, "tacl-pins 1\n");
	rt_buf_str(&b, ru);
	rt_buf_str(&b, "\n");
	rt_buf_str(&b, by);
	rt_buf_str(&b, "\n");
	rt_buf_str(&b, h0);
	rt_buf_str(&b, "\n");
	rt_buf_str(&b, h1);
	rt_buf_str(&b, "\n");
	rt_buf_str(&b, ent);
	rt_buf_str(&b, "\n");
	if ( b.bad ) {
		rt_buf_free(&b);
		return NULL;
	}
	return b.s;
}

/* The SHA-256 of a record of the route, in hex */
LOCAL void rec_hash( ID key, INT recno, char out[TSL_HASH_HEX] )
{
	UB	*b = NULL;
	INT	n = rec_all(key, recno, &b);

	tsl_hash(b, n, out);
	free(b);
}

/* The pin of a script: "UUID:DIGEST:NEEDS" into out (TS_UUID_STRLEN + 2 * TSL_HASH_HEX + 2 bytes) */
LOCAL ER pin_of( CONST TS_UUID *script, CONST char *digest, char *out )
{
	char	d[TSL_HASH_HEX], nh[TSL_HASH_HEX], us[40], *nd;

	if ( digest == NULL ) {
		if ( tsl_digest(script, tsl_read_rec0, NULL, d) < E_OK ) return E_NOMEM;
		digest = d;
	}
	nd = tsl_needs_of(script);
	if ( nd == NULL ) return E_NOMEM;
	tsl_hash(nd, (long)strlen(nd), nh);
	free(nd);
	rt_uuid_text(script, us);
	sprintf(out, "%s:%s:%s", us, digest, nh);
	return E_OK;
}

/* A member of the route's tessronos.tacl made a string (letters that need no escape) */
LOCAL ER meta_set( CONST TS_UUID *route, CONST char *name, CONST char *val )
{
	ID	k = ob_opn_obj(route, OB_OP_ATRRD | OB_OP_ATRWR);
	UB	*m = NULL, *out = NULL;
	INT	n, max, len;
	T_JSON	root, ts, tc;
	ER	er;

	if ( k <= 0 ) return ( k < 0 ) ? k : E_SYS;
	n = ob_atr_read(k, 0, &m);
	er = ( n > 0 ) ? E_OK : ( n < 0 ) ? (ER)n : E_PAR;
	if ( er >= E_OK && ( js_parse(m, n, &root) < E_OK || js_get(&root, "tessronos", &ts) < E_OK
			     || js_get(&ts, "tacl", &tc) < E_OK || js_type(&tc) != JS_OBJECT ) ) {
		er = E_PAR;
	}
	if ( er >= E_OK ) {
		max = n + (INT)strlen(name) + (INT)strlen(val) + 16;
		out = (UB *)malloc((size_t)max);
		len = ( out != NULL ) ? js_set_str(m, n, &tc, name, val, out, max) : E_NOMEM;
		er = ( len > 0 ) ? ob_set_atr(k, out, (SZ)len) : (ER)len;
	}
	free(out);
	free(m);
	ob_cls_obj(k);
	return er;
}

EXPORT ER rt_pin( ID key, CONST TS_UUID *route )
{
	T_OBCRD	*crd = (T_OBCRD *)malloc(sizeof(T_OBCRD));
	T_JSON	root, steps, step;
	UB	*text = NULL, mac[OB_SEAL_LEN];
	RTBUF	ent, val;
	char	by[40], h0[TSL_HASH_HEX], h1[TSL_HASH_HEX], one[TS_UUID_STRLEN + 2 * TSL_HASH_HEX + 4];
	char	mh[2 * OB_SEAL_LEN + 1], us[40], *t;
	TS_UUID	u;
	INT	n, i;
	ER	er = E_OK;

	if ( crd == NULL ) return E_NOMEM;
	er = ob_get_crd(crd);
	if ( er >= E_OK ) rt_uuid_text(&crd->user, by);
	free(crd);
	if ( er < E_OK ) return er;
	rec_hash(key, ROUTE_REC_TEXT, h0);
	rec_hash(key, ROUTE_REC_PATH, h1);
	memset(&ent, 0, sizeof(ent));
	(void)rt_path(key, &text, &root);
	n = rt_steps(&root, &steps);
	for ( i = 1; i <= n && er >= E_OK; i++ ) {
		char	kind[16];

		if ( !rt_step_at(&steps, i, &step) ) continue;
		rt_str(&step, "kind", kind, sizeof(kind), "");
		if ( strcmp(kind, "script") != 0 || rt_link(key, rt_num(&step, "script", 0), &u) < E_OK ) continue;
		rt_uuid_text(&u, us);
		if ( ent.s != NULL && strstr(ent.s, us) != NULL ) continue;	/* a script run by two steps, once */
		er = pin_of(&u, NULL, one);
		if ( er >= E_OK ) {
			if ( ent.n > 0 ) rt_buf_str(&ent, " ");
			rt_buf_str(&ent, one);
		}
	}
	free(text);
	if ( er >= E_OK && ent.bad ) er = E_NOMEM;
	t = ( er >= E_OK ) ? pin_text(route, by, h0, h1, ( ent.s != NULL ) ? ent.s : "") : NULL;
	if ( er >= E_OK && t == NULL ) er = E_NOMEM;
	if ( er >= E_OK ) er = ob_seal(t, (SZ)strlen(t), mac);
	free(t);
	memset(&val, 0, sizeof(val));
	if ( er >= E_OK ) {
		tsl_hex(mac, OB_SEAL_LEN, mh);
		rt_buf_fmt(&val, "1 %s %s %s %s", by, mh, h0, h1);
		if ( ent.n > 0 ) {
			rt_buf_str(&val, " ");
			rt_buf_str(&val, ent.s);
		}
		er = val.bad ? E_NOMEM : meta_set(route, "pins", val.s);
	}
	rt_buf_free(&val);
	rt_buf_free(&ent);
	return er;
}

/* The route's pins as their words, in memory of its own; NULL none */
LOCAL char *pins_read( ID key )
{
	SZ	asz = 0;
	UB	*j;
	T_JSON	v;
	char	*o = NULL;

	if ( ob_get_atv(key, (CONST UB *)"tessronos.tacl.pins", NULL, 0, &asz) < E_OK || asz <= 0 ) return NULL;
	j = (UB *)malloc((size_t)asz + 1);
	if ( j == NULL ) return NULL;
	if ( ob_get_atv(key, (CONST UB *)"tessronos.tacl.pins", j, asz, &asz) >= E_OK
	  && js_parse(j, (INT)asz, &v) >= E_OK && js_type(&v) == JS_STRING ) {
		o = (char *)malloc((size_t)v.len + 1);
		if ( o != NULL && js_str(&v, (UB *)o, v.len + 1) < 0 ) {
			free(o);
			o = NULL;
		}
	}
	free(j);
	return o;
}

/* The field of words parted by spaces after *p: its start and length, *p moved past it */
LOCAL INT field( CONST char **p, CONST char **at )
{
	CONST char	*s = *p;

	while ( *s == ' ' ) s++;
	*at = s;
	while ( *s != 0 && *s != ' ' ) s++;
	*p = s;
	return (INT)( s - *at );
}

EXPORT ER route_pin_check( CONST TS_UUID *route, CONST TS_UUID *script, CONST char *digest, char *why, INT max )
{
	ID		key = rt_open_read(route);
	T_OBCRD		*crd = NULL;
	char		*pins = NULL, *t = NULL, me[40], h[TSL_HASH_HEX], one[TS_UUID_STRLEN + 2 * TSL_HASH_HEX + 4];
	CONST char	*p, *f[5];
	INT		fl[5], i;
	UB		mac[OB_SEAL_LEN];
	ER		er = E_OK;

	snprintf(why, (size_t)max, "%s", "");
	if ( key < E_OK ) {
		snprintf(why, (size_t)max, "お回しの実身を読めません");
		return key;
	}
	pins = pins_read(key);
	if ( pins == NULL ) {
		snprintf(why, (size_t)max, "新しい形のお回しにするため、開始し直してください");
		er = E_NOEXS;
	}
	p = pins;
	for ( i = 0; i < 5 && er >= E_OK; i++ ) {
		fl[i] = field(&p, &f[i]);
		if ( fl[i] == 0 ) er = E_PAR;
	}
	if ( er >= E_OK && ( fl[0] != 1 || f[0][0] != '1' || fl[1] != TS_UUID_STRLEN || fl[2] != 2 * OB_SEAL_LEN
			     || fl[3] != TSL_HASH_HEX - 1 || fl[4] != TSL_HASH_HEX - 1 || tsl_unhex(f[2], mac, OB_SEAL_LEN) < 0 ) ) {
		er = E_PAR;
	}
	if ( er == E_PAR ) snprintf(why, (size_t)max, "お回しの確認の印が読めません。開始し直してください");
	crd = (T_OBCRD *)malloc(sizeof(T_OBCRD));
	if ( er >= E_OK && ( crd == NULL || ob_get_crd(crd) < E_OK ) ) er = E_NOMEM;
	if ( er >= E_OK ) {
		rt_uuid_text(&crd->user, me);
		if ( strncmp(f[1], me, TS_UUID_STRLEN) != 0 ) {
			snprintf(why, (size_t)max, "ほかの利用者が開始したお回しです。動かすには開始し直してください");
			er = E_OACV;
		}
	}
	if ( er >= E_OK ) {
		char	h0[TSL_HASH_HEX], h1[TSL_HASH_HEX];

		while ( *p == ' ' ) p++;
		memcpy(h0, f[3], TSL_HASH_HEX - 1);
		h0[TSL_HASH_HEX - 1] = 0;
		memcpy(h1, f[4], TSL_HASH_HEX - 1);
		h1[TSL_HASH_HEX - 1] = 0;
		t = pin_text(route, me, h0, h1, p);
		if ( t == NULL ) er = E_NOMEM;
		if ( er >= E_OK && ob_unseal(t, (SZ)strlen(t), mac) != E_OK ) {
			snprintf(why, (size_t)max, "お回しの確認の印が合いません(写したお回しか、ほかの所から移したお回しです)。開始し直してください");
			er = E_OACV;
		}
		if ( er >= E_OK ) {
			rec_hash(key, ROUTE_REC_TEXT, h);
			if ( strcmp(h, h0) != 0 ) er = E_OBJ;
			rec_hash(key, ROUTE_REC_PATH, h);
			if ( strcmp(h, h1) != 0 ) er = E_OBJ;
			if ( er == E_OBJ ) snprintf(why, (size_t)max, "開始した後に、手順か仮身が書き換えられています");
		}
	}
	if ( er >= E_OK && script != NULL ) {
		char	us[40];
		CONST char *at;

		rt_uuid_text(script, us);
		at = strstr(p, us);
		er = pin_of(script, digest, one);
		if ( er >= E_OK && at == NULL ) {
			snprintf(why, (size_t)max, "開始したときにはなかった台本です");
			er = E_PAR;
		} else if ( er >= E_OK && strncmp(at, one, TS_UUID_STRLEN + TSL_HASH_HEX) != 0 ) {
			snprintf(why, (size_t)max, "開始した後に、台本が書き換えられています");
			er = E_PAR;
		} else if ( er >= E_OK && strncmp(at, one, strlen(one)) != 0 ) {
			snprintf(why, (size_t)max, "開始した後に、台本の許可の宣言が変わっています");
			er = E_PAR;
		}
	}
	free(crd);
	free(t);
	free(pins);
	ob_cls_obj(key);
	return er;
}

/* ---------------------------------------------------------------- stopped, and told */

EXPORT ER rt_stop_key( ID key, RSTATE *st, CONST char *why )
{
	char	line[512];
	ER	er;

	strcpy(st->state, RT_STOPPED);
	/* the step under way begins again from its beginning when the route is started again */
	if ( st->cur >= 1 && st->cur <= st->n && strcmp(st->s[st->cur - 1].status, ROUTE_ST_RUN) == 0 ) {
		strcpy(st->s[st->cur - 1].status, ROUTE_ST_WAIT);
	}
	er = rs_store(key, st);
	snprintf(line, sizeof(line), "お回しを止めました: %s", why);
	if ( er >= E_OK ) er = rt_log_key(key, line);
	return er;
}

EXPORT void route_notify( CONST TS_UUID *route, CONST char *what )
{
	DTASK	q;
	T_DTREQ	rq;
	T_DTANS	an;
	UB	*rn = ui_obj_name(route);
	RTBUF	b;

	memset(&b, 0, sizeof(b));
	rt_buf_str(&b, "お回しを止めました\n「");
	rt_buf_str(&b, ( rn != NULL ) ? (CONST char *)rn : "お回し");
	rt_buf_str(&b, "」: ");
	rt_buf_str(&b, what);
	free(rn);
	if ( b.bad ) {
		rt_buf_free(&b);
		return;
	}
	dq_init(&q);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_NOTIFY;
	rq.recno = 1;
	(void)dq_part(&q, DT_TAIL_TEXT, (CONST UB *)b.s, -1);
	(void)dq_part(&q, DT_TAIL_NAME, (CONST UB *)"お回し", -1);
	memset(&an, 0, sizeof(an));
	(void)dq_ask(&q, &rq, &an, NULL, 3000);
	dq_free(&q);
	rt_buf_free(&b);
	rt_say("tacl route: stopped, told: %s\n", what);
}

EXPORT ER route_halt( CONST TS_UUID *route, INT step, CONST char *why )
{
	RSTATE	st;
	ID	key = rt_open(route);
	ER	er;

	if ( key < E_OK ) return key;
	rs_init(&st);
	er = rs_load(key, &st);
	if ( er >= E_OK && step >= 1 && step <= st.n && strcmp(st.state, RT_RUN) == 0 ) er = rt_stop_key(key, &st, why);
	rs_free(&st);
	ob_cls_obj(key);
	if ( er >= E_OK ) route_notify(route, why);
	return er;
}

/* ---------------------------------------------------------------- names */

EXPORT CONST char *rt_status_word( CONST char *status )
{
	if ( strcmp(status, ROUTE_ST_RUN) == 0 ) return "実行中";
	if ( strcmp(status, ROUTE_ST_DONE) == 0 ) return "済み";
	if ( strcmp(status, ROUTE_ST_FAILED) == 0 ) return "失敗";
	if ( strcmp(status, ROUTE_ST_SKIPPED) == 0 ) return "飛ばした";
	return "待ち";
}

EXPORT void rt_step_name( CONST T_JSON *step, INT n, char *out, INT max )
{
	char	kind[16];

	rt_str(step, "kind", kind, sizeof(kind), "");
	if ( js_get_str(step, "name", (UB *)out, max) > 0 ) return;
	if ( strcmp(kind, "script") == 0 ) snprintf(out, (size_t)max, "台本");
	else if ( strcmp(kind, "wait") == 0 ) snprintf(out, (size_t)max, "待つ");
	else if ( strcmp(kind, "move") == 0 ) snprintf(out, (size_t)max, "移す");
	else if ( strcmp(kind, "link") == 0 ) snprintf(out, (size_t)max, "仮身を置く");
	else if ( strcmp(kind, "branch") == 0 ) snprintf(out, (size_t)max, "分かれ道");
	else if ( strcmp(kind, "person") == 0 ) snprintf(out, (size_t)max, "承認");
	else snprintf(out, (size_t)max, "手順%d", n);
}
