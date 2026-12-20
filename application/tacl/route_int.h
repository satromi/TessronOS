/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route_int.h
 *	What the files of お回し share among themselves (route.h says the form)
 */

#ifndef __TACL_ROUTE_INT_H__
#define __TACL_ROUTE_INT_H__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/syscall.h>
#include <ts/ui.h>
#include <ts/ob.h>
#include <ts/obatr.h>
#include <ts/json.h>
#include <ts/uuid.h>
#include "route.h"

/* A text that grows as it is written: s ends in 0, n bytes before it */
typedef struct {
	char	*s;
	INT	n, cap;
	BOOL	bad;			/* memory ran out on the way */
} RTBUF;

IMPORT void rt_buf_add( RTBUF *b, CONST char *s, INT n );
IMPORT void rt_buf_str( RTBUF *b, CONST char *s );
IMPORT void rt_buf_fmt( RTBUF *b, CONST char *fmt, ... );
IMPORT void rt_buf_json( RTBUF *b, CONST char *s );	/* as a JSON string, with its quotes */
IMPORT void rt_buf_xml( RTBUF *b, CONST char *s );	/* as XML text, < & > " written as references */
IMPORT void rt_buf_free( RTBUF *b );

/* ms since 1985-01-01 UTC, the system's time (tk_get_tim) */
IMPORT UD   rt_now( void );
IMPORT void rt_iso( UD ms, char *out );		/* 21 bytes: "2026-11-26T09:30:00Z" */
IMPORT BOOL rt_time( CONST char *s, UD *p_ms );	/* a date and time, as rt_iso writes them */
IMPORT BOOL rt_dur( CONST char *s, UD *p_ms );	/* "P3DT4H5M6S" */
/* A step's "until": a duration from start, or a date and time; 0 none */
IMPORT UD   rt_due( CONST char *until, UD start );

/* A step of record 2 */
typedef struct {
	char	status[8];
	UD	start, end, due;	/* rt_now's ms, 0 none */
	char	proc[40];		/* the process of tacl running it, "" none */
	INT	tries;
	UW	mark;			/* a wait for a part: its change serial when the step began, 0 none */
	char	who[40];		/* a person step put to another user: who, while they may read the route and write record 4; "" none */
	char	*result;		/* JSON, NULL none */
	char	*error;			/* words, NULL none */
	char	*saved;			/* JSON, NULL none */
} RSTEP;

/* Record 2 read */
typedef struct {
	char	state[8];
	INT	cur;
	UW	serial;
	INT	at;
	char	card[40];
	INT	n;
	RSTEP	*s;
} RSTATE;

#define RT_IDLE		"idle"
#define RT_RUN		"run"
#define RT_STOPPED	"stopped"
#define RT_DONE		"done"
#define RT_FAILED	"failed"

IMPORT void rs_init( RSTATE *st );
IMPORT void rs_free( RSTATE *st );
IMPORT ER   rs_parse( CONST UB *text, INT len, RSTATE *st );
IMPORT ER   rs_text( CONST RSTATE *st, RTBUF *b );
IMPORT ER   rs_size( RSTATE *st, INT n );		/* as many steps, the new ones "wait" */
IMPORT void rs_set( char **field, CONST char *s );	/* a copy of s (NULL none), the old let go */

/*
 * A route opened to be read and written, the other writers kept out
 * (ui_conf_open): its records made up to the log when they are not
 * there. route_close closes it.
 */
IMPORT ID   rt_open( CONST TS_UUID *u );
IMPORT ID   rt_open_read( CONST TS_UUID *u );
IMPORT ER   rs_load( ID key, RSTATE *st );
IMPORT ER   rs_store( ID key, RSTATE *st );	/* serial counted up */

/* Record 1: its text (free it), and the root object; E_PAR when it is no JSON object */
IMPORT ER   rt_path( ID key, UB **p_text, T_JSON *root );
IMPORT INT  rt_steps( CONST T_JSON *root, T_JSON *steps );	/* how many, steps the array */
IMPORT BOOL rt_step_at( CONST T_JSON *steps, INT n, T_JSON *step );	/* n from 1 */
IMPORT INT  rt_num( CONST T_JSON *o, CONST char *name, INT dflt );
IMPORT void rt_str( CONST T_JSON *o, CONST char *name, char *out, INT max, CONST char *dflt );
IMPORT char *rt_raw( CONST T_JSON *o, CONST char *name );	/* a member's JSON text, NULL none (free it) */

/* The target of record 0's link n (from 1): E_NOEXS none such */
IMPORT ER   rt_link( ID key, INT n, TS_UUID *p_target );

/* An entry of the route's access control list for user: ops given (0: taken away), records 0 to 3 limited while given */
IMPORT ER   rt_acl_user( CONST TS_UUID *route, CONST TS_UUID *user, UINT ops );

/* Record 4: its JSON (free the text; E_NOEXS empty), the question put, taken away, and answered */
IMPORT ER   rt_answer_rec( ID key, UB **p_text, T_JSON *root );
IMPORT ER   rt_ask_put( ID key, INT step, CONST char *who, CONST char *ask );
IMPORT ER   rt_ask_clear( ID key );
IMPORT ER   rt_answer_put( CONST TS_UUID *route, INT step, BOOL yes, CONST char *by, CONST char *remark );

/* The pins written by the calling user for the route as it is now (route.h) */
IMPORT ER   rt_pin( ID key, CONST TS_UUID *route );

/* The route stopped through key (st read), why logged; and a notice of the desktop's saying so */
IMPORT ER   rt_stop_key( ID key, RSTATE *st, CONST char *why );
IMPORT void route_notify( CONST TS_UUID *route, CONST char *what );

/* The log, through a key open to write */
IMPORT ER   rt_log_key( ID key, CONST char *line );

/* The person's 「お回しの一覧」: its routes, and one added or taken out */
IMPORT INT  rl_list( TS_UUID **p_ids );
IMPORT ER   rl_add( CONST TS_UUID *route );
IMPORT ER   rl_del( CONST TS_UUID *route );
IMPORT BOOL rl_object( TS_UUID *p_u );		/* the list's object, made when there is none */

/* Links in other objects (route_doc.c) */
IMPORT BOOL rt_doc_is_paper( CONST TS_UUID *doc );
IMPORT void rt_default_app( CONST TS_UUID *obj, char *id, INT max );	/* "" none */
IMPORT ER   rt_put_link( ID key, CONST TS_UUID *target, CONST char *name, TS_UUID *p_vobjid );

/* How many links record 0 holds */
IMPORT INT  rt_link_count( ID key );

/*
 * A step put into record 1 at number at (1 up; past the last: at the
 * end), the steps from there on numbered one more, as the branches that
 * name them are; and the step's place made in record 2, "wait"
 */
IMPORT ER   rt_path_insert( ID key, INT at, CONST char *step );
IMPORT ER   rs_insert( RSTATE *st, INT at );
/*
 * The steps of record 1 put anew, n of them: step i (from 1) is the old
 * step from[i-1], or the text put[i-1] when that is 0; the step numbers
 * branches name follow their steps (one taken out: the first after it
 * that stays, 0 none). rs_steps does the same to record 2's steps, a
 * new one "wait".
 */
IMPORT ER   rt_path_steps( ID key, CONST INT *from, INT n, CONST char *CONST *put );
IMPORT ER   rs_steps( RSTATE *st, CONST INT *from, INT n );
IMPORT ER   rt_doc_put( CONST TS_UUID *box, CONST TS_UUID *doc );
IMPORT BOOL rt_doc_has( CONST TS_UUID *box, CONST TS_UUID *doc );
IMPORT ER   rt_doc_take( CONST TS_UUID *box, CONST TS_UUID *doc, INT *p_n );
IMPORT ID   rt_write_hold( CONST TS_UUID *obj, BOOL *p_shown );
IMPORT void rt_write_drop( ID key );
IMPORT ER   rt_card( CONST TS_UUID *doc, CONST TS_UUID *route, char *card, CONST char *name );

/* A UUID as text, 37 bytes */
IMPORT void rt_uuid_text( CONST TS_UUID *u, char *out );

/* A line to the console, which the tests read */
IMPORT void rt_say( CONST char *fmt, ... );

/* The manager's step names, for the window: "名前" or the kind */
IMPORT void rt_step_name( CONST T_JSON *step, INT n, char *out, INT max );
IMPORT CONST char *rt_status_word( CONST char *status );	/* 待ち, 実行中 ... */

#endif /* __TACL_ROUTE_INT_H__ */
