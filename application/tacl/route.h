/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route.h
 *	お回し: the object of a route, its manager and its window (design 11.35.4)
 *
 *	A route is one object (お回しの実身) whose records are, by number:
 *
 *	  0  OB_RT_TAD      what it is, as a text: the links of the papers
 *	                    it carries, the scripts its steps run and the
 *	                    boxes papers go to, numbered from 1 in the
 *	                    order they stand in the record (ROUTE_REC_TEXT)
 *	  1  OB_RT_SYSDATA  the route: its steps, as JSON (ROUTE_REC_PATH)
 *	  2  OB_RT_SYSDATA  how far it has gone, as JSON (ROUTE_REC_STATE)
 *	  3  OB_RT_TAD      what happened, a paragraph a line, to be read
 *	                    by a person (ROUTE_REC_LOG)
 *	  4  OB_RT_SYSDATA  the question put to another user and their
 *	                    answer, as JSON (ROUTE_REC_ANSWER)
 *
 *	The metadata says it is a route (tessronos.tacl.route true) and its
 *	applist opens it with tacl. Records 1 to 4 a route made by hand
 *	lacks are added as they are first written.
 *
 *	tessronos.tacl.pins holds what the person who started the route
 *	allowed to run with their rights (route_rec.c, rt_pin): records 0
 *	and 1 and every script a step runs, as they were, sealed with that
 *	person's key. The window writes them when it starts the route or
 *	adds a step; the manager looks at them before it takes a route on,
 *	and tacl before it runs a step's script (route_pin_check). A route
 *	whose pins do not fit -- none (made before R1.600), another user's,
 *	copied, its steps, links or scripts changed after it began -- is
 *	stopped where it is, the reason logged and told, until its person
 *	starts it again; nothing of it is thrown away.
 *
 *	The route (record 1):
 *
 *	  { "doc": 1,                   the paper's link (default 1)
 *	    "onFail": "stop",           "stop" or "skip" (default "stop")
 *	    "steps": [ step, ... ] }
 *
 *	  every step: "kind", "name" (shown; default the kind), "until"
 *	  (the time it may take: an ISO 8601 duration "P3D", "PT1H",
 *	  "PT30S", or a date and time "2026-12-01T09:00:00Z"), "onFail"
 *	  (the route's when not said). By kind:
 *
 *	  script  "script": the script's link, "fn": the function (default
 *	          the module's default export), "args": any JSON
 *	  wait    "at": a date and time; or "after": a duration from the
 *	          step's start; or "changed": a link, the step ends when
 *	          that object's updateDate moves past the step's start; or
 *	          a part of another program's window: "part" its name (or
 *	          "index" its number in its panel) in the window that shows
 *	          link "in" (or whose title is "title"); with "equals" it
 *	          ends when the part holds that value, without when its
 *	          value changes after the step began. Its result is
 *	          {"value": what the part holds}
 *	  move   "to": the box's link; "from": the box whose link to the
 *	          paper is taken out (default the box the last move or link
 *	          put it in); "doc": the paper (the route's when not said)
 *	  link    "to", "doc": as move, the paper's link put, none taken out
 *	  branch  "of": the step looked at (default the one before),
 *	          "status": "done", "failed" or "skipped", or "equals": a
 *	          JSON value its result is to be; "then", "else": the step
 *	          to go on with (1 the first, 0 the end; default the next)
 *	  person  "ask": the question, put to the person who started the
 *	          route on a standard panel (〈承認〉〈差し戻し〉 and a
 *	          remark); approved ends it done, sent back failed. With
 *	          "who" (a user's UUID) it is put to that user: while it
 *	          waits they are given leave to read the route and write
 *	          record 4 alone (records 0 to 3 limited to those who may
 *	          control the route), and their answer there is taken by
 *	          the manager of the person who started it
 *
 *	  Steps are numbered from 1, as `tacl --step <route> <n>` names them.
 *
 *	How far it has gone (record 2):
 *
 *	  { "state": "idle" | "run" | "stopped" | "done" | "failed",
 *	    "cur": n,                   the step under way or next, 0 none
 *	    "serial": n,                counts every write
 *	    "at": n,                    the box the paper is in (move/link), 0 none
 *	    "card": "vobjid",           the link put in the paper (回覧票), "" none
 *	    "steps": [ { "status": "wait" | "run" | "done" | "failed" | "skipped",
 *	                 "start": "date", "end": "date", "due": "date",
 *	                 "proc": "uuid", "tries": n, "mark": n,
 *	                 "result": JSON, "error": "words", "saved": JSON }, ... ] }
 *
 *	  Dates are ISO 8601 in UTC with the Z ("2026-11-26T09:30:00Z");
 *	  "due" is the absolute time the step's "until" gave it when it
 *	  started. A member not there is "", 0 or null.
 *
 *	The manager writes the step "run" before it starts it; tacl, running
 *	the script's function (`tacl --step`), writes "done" with the value
 *	it returned as "result", or "failed" with the exception's message as
 *	"error" (route_step_put), and what route.save keeps as "saved"
 *	(route_step_save) whenever the script calls it; then the manager
 *	moves on and writes that. A step found "run" when the manager starts
 *	(the machine or the manager went down under it) is started again
 *	from the beginning, its "saved" kept for route.saved -- unless it is
 *	a script whose tacl ("proc") still runs, whose end is then waited
 *	for. A step whose tacl ended without saying how it went has failed.
 *
 *	The routes under way are listed, for each person, in a settings
 *	object of theirs (「お回しの一覧」, rw-------, held with ob_lnk_obj,
 *	found by its owner and tessronos.tacl.routes), record 1 as JSON:
 *	{ "routes": [ "uuid", ... ] }.
 */

#ifndef __TACL_ROUTE_H__
#define __TACL_ROUTE_H__

#include <tk/typedef.h>
#include <ts/uuid.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The records of a route object */
#define ROUTE_REC_TEXT		0
#define ROUTE_REC_PATH		1
#define ROUTE_REC_STATE		2
#define ROUTE_REC_LOG		3
#define ROUTE_REC_ANSWER	4

/* The data box of the route's window, and the templates of 原紙箱 */
#define ROUTE_BOX		"01a0d8c4-5c10-7a01-8b12-3c4d5e6f5c10"	/* お回しのデータボックス */
#define ROUTE_TMPL_SCRIPT	"01a0d8c4-5c12-7a03-8b14-3c4d5e6f5c12"	/* 原紙「TACL台本」 */
#define ROUTE_TMPL_ROUTE	"01a0d8c4-5c14-7a05-8b16-3c4d5e6f5c14"	/* 原紙「お回し」 */

/* A step's status, as record 2 writes it */
#define ROUTE_ST_WAIT		"wait"
#define ROUTE_ST_RUN		"run"
#define ROUTE_ST_DONE		"done"
#define ROUTE_ST_FAILED		"failed"
#define ROUTE_ST_SKIPPED	"skipped"

/*
 * What `tacl --step <route> <n>` runs: the step read from the route's
 * records. script is the script object (its link's target), doc the
 * paper (zero for none), fn the function ("" the default export), args
 * the step's "args" and saved its "saved", each JSON text ending in 0
 * ("null" when there is none), in memory of their own that
 * route_step_free lets go.
 */
typedef struct {
	TS_UUID	route;
	INT	step;			/* 1 up */
	TS_UUID	script;
	TS_UUID	doc;
	char	fn[128];
	char	*args;
	char	*saved;
} ROUTE_STEP;

IMPORT ER   route_step_get( CONST TS_UUID *route, INT step, ROUTE_STEP *s );
IMPORT void route_step_free( ROUTE_STEP *s );

/*
 * The step's end written into record 2: ok, the function returned and
 * result is the JSON of what it returned (NULL: null); not ok, it threw,
 * and error is the message (NULL: none). The step must be "run".
 */
IMPORT ER   route_step_put( CONST TS_UUID *route, INT step, BOOL ok, CONST char *result,
			    CONST char *error );

/* route.save(value): the JSON of value kept as the step's "saved" */
IMPORT ER   route_step_save( CONST TS_UUID *route, INT step, CONST char *json );

/* A line added to the route's record 3, with the time before it */
IMPORT ER   route_log( CONST TS_UUID *route, CONST char *line );

/*
 * Whether the route's pins fit, for the calling user: E_OK; E_NOEXS none
 * (a route of before R1.600), E_OACV another user's or not sealed for
 * this route, E_OBJ its steps or links changed. With script, also that
 * the script (its hash with what it imports digest, NULL read now) and
 * what it declares are as they were pinned (E_PAR). why says it to the
 * person (max bytes).
 */
IMPORT ER   route_pin_check( CONST TS_UUID *route, CONST TS_UUID *script, CONST char *digest, char *why,
			     INT max );

/* The route stopped where it is, the step under way to begin again, why logged and told the person */
IMPORT ER   route_halt( CONST TS_UUID *route, INT step, CONST char *why );

/* Whether the object is a route (tessronos.tacl.route) */
IMPORT BOOL route_is( CONST TS_UUID *u );

/*
 * tacl started with "--manager": the route manager, which stays until
 * the person logs out. tacl started on a route object (T_PRCOPEN, its
 * whole start-up argument as ts_get_arg gave it): the route's window.
 * Each answers what the process ends with.
 */
IMPORT int  tacl_route_main( int ac, char **av );
IMPORT int  tacl_route_window( CONST void *arg, long size );

#ifdef __cplusplus
}
#endif

#endif /* __TACL_ROUTE_H__ */
