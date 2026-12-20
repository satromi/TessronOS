/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_main.c
 *	TACL: the program tacl, what it was started for (docs/design/11-desktop.md
 *	11.35.2)
 *
 *	The start-up argument says how the script runs:
 *
 *	  T_DTSTICK (DT_STICK_MAGIC)	stuck on a window as a 付箋: the script
 *					and the window (tacl.target)
 *	  T_DTFUNCS (DT_FUNC_SCRIPT)	a function of 〈機能〉 the person keeps
 *					for the script: the call, its window
 *					(tacl.target) and the link that keeps it
 *	  T_PRCOPEN (openArg "link")	opened. A route object (tessronos.tacl.route)
 *					is the route's window (route_win.c). With
 *					the 固有データ of an applist entry of
 *					tacl, the script is its link and the
 *					object opened is what it works on
 *					(tacl.target; with "on":"container" in
 *					<args>, the object that holds the link);
 *					else the object opened is the script
 *	  a UUID			the script
 *	  words (the console)		"--manager": the route manager (route.c);
 *					"--step <route> <n>": a step of a route;
 *					else the script's name or UUID, the words
 *					after it its arguments (tacl.args, an array)
 *
 *	The process ends with 0 when the script ended well, 1 when it
 *	threw, 2 when it could not be read, 3 when it was stopped.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/ob.h>
#include <ts/uapp.h>
#include <ts/uuid.h>
#include <ts/dtreq.h>
#include <ts/proc.h>
#include "tacl_host.h"
#include "route.h"

/* ---------------------------------------------------------------- the route's, until they are there */

__attribute__((weak)) int tacl_route_main( int ac, char **av )
{
	(void)ac;
	(void)av;
	th_out("--manager: no route manager in this build");
	return 2;
}

__attribute__((weak)) int tacl_route_window( CONST void *arg, long size )
{
	(void)arg;
	(void)size;
	th_out("no route window in this build");
	return 2;
}

__attribute__((weak)) ER route_step_get( CONST TS_UUID *route, INT step, ROUTE_STEP *s )
{
	(void)route;
	(void)step;
	memset(s, 0, sizeof(*s));
	return E_NOSPT;
}

__attribute__((weak)) void route_step_free( ROUTE_STEP *s )
{
	free(s->args);
	free(s->saved);
	s->args = s->saved = NULL;
}

__attribute__((weak)) ER route_step_put( CONST TS_UUID *route, INT step, BOOL ok, CONST char *result,
					 CONST char *error )
{
	(void)route;
	(void)step;
	(void)ok;
	(void)result;
	(void)error;
	return E_NOSPT;
}

__attribute__((weak)) ER route_step_save( CONST TS_UUID *route, INT step, CONST char *json )
{
	(void)route;
	(void)step;
	(void)json;
	return E_NOSPT;
}

__attribute__((weak)) ER route_pin_check( CONST TS_UUID *route, CONST TS_UUID *script, CONST char *digest,
					   char *why, INT max )
{
	(void)route;
	(void)script;
	(void)digest;
	snprintf(why, (size_t)max, "このビルドにはお回しがありません");
	return E_NOSPT;
}

__attribute__((weak)) ER route_halt( CONST TS_UUID *route, INT step, CONST char *why )
{
	(void)route;
	(void)step;
	(void)why;
	return E_NOSPT;
}

int th_route_save( const TH_RUN *r, const char *json )
{
	if ( r->mode != TH_RUN_STEP ) return E_OBJ;
	return route_step_save((CONST TS_UUID *)&r->route, r->step, json);
}

/* ---------------------------------------------------------------- the argument */

static int zero( const TH_UUID *u )
{
	static const TH_UUID	z;

	return memcmp(u, &z, sizeof(z)) == 0;
}

/* Words: a line of UTF-8 ending in its only 0 */
static int is_words( const unsigned char *b, long n )
{
	long	i;

	if ( n < 1 || b[n - 1] != 0 ) return 0;
	for ( i = 0; i < n - 1; i++ ) {
		if ( b[i] < 0x20 && b[i] != '\t' ) return 0;
	}
	return 1;
}

/* The words split at the spaces into av, *ac of them */
static char **words_of( char *s, int *ac )
{
	int	n = 1, cap = 8;
	char	**av = (char **)malloc(sizeof(char *) * (size_t)cap), *p = s;

	if ( av == NULL ) return NULL;
	av[0] = (char *)"tacl";
	while ( *p != 0 ) {
		while ( *p == ' ' || *p == '\t' ) *p++ = 0;
		if ( *p == 0 ) break;
		if ( n + 1 >= cap ) {
			char	**na = (char **)realloc(av, sizeof(char *) * (size_t)( cap *= 2 ));

			if ( na == NULL ) {
				free(av);
				return NULL;
			}
			av = na;
		}
		av[n++] = p;
		while ( *p != 0 && *p != ' ' && *p != '\t' ) p++;
	}
	av[n] = NULL;
	*ac = n;
	return av;
}

/* The words after the name made a JSON array of strings */
static char *args_of( int ac, char **av, int from )
{
	size_t	len = 3;
	int	i;
	char	*j, *p;

	for ( i = from; i < ac; i++ ) len += strlen(av[i]) * 6 + 3;
	j = (char *)malloc(len);
	if ( j == NULL ) return NULL;
	p = j;
	*p++ = '[';
	for ( i = from; i < ac; i++ ) {
		const unsigned char	*s;

		if ( i > from ) *p++ = ',';
		*p++ = '"';
		for ( s = (const unsigned char *)av[i]; *s != 0; s++ ) {
			if ( *s == '"' || *s == '\\' ) {
				*p++ = '\\';
				*p++ = (char)*s;
			} else if ( *s < 0x20 ) {
				p += sprintf(p, "\\u%04x", *s);
			} else {
				*p++ = (char)*s;
			}
		}
		*p++ = '"';
	}
	*p++ = ']';
	*p = 0;
	return j;
}

/* The script named at the console: its UUID, or the object of that name */
static int named( const char *w, TH_UUID *u )
{
	if ( strlen(w) == 36 && th_str_uuid(w, u) >= E_OK ) return E_OK;
	/* a global name, else a stored object of that name */
	if ( th_find(w, u) >= E_OK ) return E_OK;
	return th_find_script(w, u);
}

/*
 * tacl --log [max=<bytes>] [days=<days>]: the limits of the person's log
 * of runs set (0: none), what is not given kept as it is
 */
static int log_limits( int ac, char **av )
{
	TH_UUID	u;
	char	*m, *d, t[96];
	long	max, days;
	int	i, er;

	if ( th_log_object(&u) < E_OK ) {
		th_out("--log: there is no log of runs (the system's)");
		return 2;
	}
	m = th_attr(&u, "tessronos.tacl.log.maxBytes");
	d = th_attr(&u, "tessronos.tacl.log.keepDays");
	max = ( m != NULL ) ? strtol(m, NULL, 10) : 0;
	days = ( d != NULL ) ? strtol(d, NULL, 10) : 0;
	free(m);
	free(d);
	for ( i = 2; i < ac; i++ ) {
		if ( strncmp(av[i], "max=", 4) == 0 ) max = strtol(av[i] + 4, NULL, 10);
		else if ( strncmp(av[i], "days=", 5) == 0 ) days = strtol(av[i] + 5, NULL, 10);
		else {
			th_out("--log [max=<bytes>] [days=<days>]");
			return 2;
		}
	}
	if ( max < 0 || days < 0 ) {
		th_out("--log: the limits are 0 (none) or more");
		return 2;
	}
	er = ( ac > 2 ) ? th_log_set(max, days) : E_OK;
	snprintf(t, sizeof(t), "log: max %ld bytes, %ld days (%d)", max, days, er);
	th_out(t);
	return ( er < E_OK ) ? 1 : 0;
}

static int is_route( const TH_UUID *u )
{
	char	*v = th_attr(u, "tessronos.tacl.route");
	int	yes = ( v != NULL && strncmp(v, "true", 4) == 0 );

	free(v);
	return yes;
}

/* ---------------------------------------------------------------- the runs */

static int run( TH_RUN *r )
{
	int	rc;

	/* the person's log found before the process is restricted, the run kept there whatever its end */
	th_log_begin(r);
	rc = th_begin(r);
	if ( rc < E_OK ) {
		th_out("the run cannot be made ready");
		th_log_end(2, NULL, "実行の準備ができませんでした");
		th_end();
		return 2;
	}
	rc = tj_run(r);
	th_log_end(rc, r->result, r->error);
	if ( r->mode == TH_RUN_STICK ) {
		/* the 付箋 stays, saying how it went, until it is closed or its window goes */
		while ( th_stuck() && !th_abort_flag ) {
			TH_EV	ev;

			(void)th_wait(500, &ev);
		}
	}
	th_end();
	return rc;
}

static int step( const char *route, const char *num )
{
	TH_RUN		r;
	ROUTE_STEP	s;
	ER		er;
	int		rc;

	memset(&r, 0, sizeof(r));
	memset(&s, 0, sizeof(s));
	r.mode = TH_RUN_STEP;
	r.step = atoi(num);
	if ( th_str_uuid(route, &r.route) < E_OK || r.step < 1 ) {
		th_out("--step <route> <n>: no such route or step");
		return 2;
	}
	er = route_step_get((CONST TS_UUID *)&r.route, r.step, &s);
	if ( er < E_OK ) {
		th_out("--step: the step cannot be read");
		return 2;
	}
	memcpy(&r.script, &s.script, sizeof(r.script));
	memcpy(&r.subject, &s.doc, sizeof(r.subject));
	r.has_subject = !zero(&r.subject);
	r.fn = s.fn;
	r.args = s.args;
	r.saved = s.saved;
	rc = run(&r);
	if ( th_seal_halt() != NULL ) {
		/* not as the route was started: stopped where it is, for its person to start it again */
		er = route_halt((CONST TS_UUID *)&r.route, r.step, th_seal_halt());
	} else er = route_step_put((CONST TS_UUID *)&r.route, r.step, rc == 0, r.result,
			    r.error != NULL ? r.error : ( rc == 0 ? NULL : "the script did not end" ));
	if ( er < E_OK ) th_out("--step: how it went cannot be written");
	free(r.result);
	free(r.error);
	route_step_free(&s);
	return rc;
}

int main( void )
{
	TH_RUN		r;
	SZ		n = ts_get_arg(NULL, 0);
	unsigned char	*a;
	int		rc;

	memset(&r, 0, sizeof(r));
	r.mode = TH_RUN_ONCE;
	if ( n <= 0 ) {
		th_out("started without a script");
		return 2;
	}
	a = (unsigned char *)calloc(1, (size_t)n + 1);
	if ( a == NULL ) return 2;
	n = ts_get_arg(a, n);
	if ( n >= (SZ)sizeof(T_DTSTICK) && memcmp(a, DT_STICK_MAGIC, 8) == 0 ) {
		T_DTSTICK	*k = (T_DTSTICK *)a;
		T_DTSTICKL	*kl = (T_DTSTICKL *)a;

		r.mode = TH_RUN_STICK;
		memcpy(&r.script, &k->script, sizeof(r.script));
		memcpy(&r.target, &k->win, sizeof(r.target));
		r.has_target = 1;
		r.target_win = 1;
		th_log_via("stick", NULL);
		/* the link carried onto the band: the leave is kept in its 付箋 */
		if ( n >= (SZ)sizeof(T_DTSTICKL) && memcmp(kl->magic, DT_STICK_LINK, 8) == 0
		  && !zero((TH_UUID *)&kl->parent) && !zero((TH_UUID *)&kl->vobjid) ) {
			th_seal_origin(TH_SEAL_LINK, (TH_UUID *)&kl->parent, (TH_UUID *)&kl->vobjid, NULL);
		}
	} else if ( n >= (SZ)sizeof(T_DTFUNCS) && memcmp(a, DT_FUNC_MAGIC, 8) == 0
		 && memcmp(((T_DTFUNCS *)a)->magic, DT_FUNC_SCRIPT, 8) == 0 ) {
		/* a function of 〈機能〉 the person keeps for a script: the call is taken by th_begin */
		T_DTFUNCS	*f = (T_DTFUNCS *)a;

		f->f.code[DT_FUNC_CODE_MAX - 1] = 0;
		r.mode = TH_RUN_FUNC;
		memcpy(&r.script, &f->script, sizeof(r.script));
		memcpy(&r.target, &f->f.win, sizeof(r.target));
		r.has_target = 1;
		r.target_win = 1;
		r.fn = strdup((const char *)f->f.code);
		th_log_via("func", r.fn);
		r.func_arg = a;
		r.func_size = (long)n;
		a = NULL;			/* kept for th_begin, let go after the run */
		if ( !zero((TH_UUID *)&f->holder) && !zero((TH_UUID *)&f->vobjid) ) {
			char	*ld = th_link_data((TH_UUID *)&f->holder, (TH_UUID *)&f->vobjid);

			/* the leave is kept in the 付箋 of the link that keeps it on 〈機能〉 */
			r.has_link = 1;
			memcpy(&r.parent, &f->holder, sizeof(r.parent));
			memcpy(&r.vobjid, &f->vobjid, sizeof(r.vobjid));
			th_seal_origin(TH_SEAL_LINK, (TH_UUID *)&f->holder, (TH_UUID *)&f->vobjid, ld);
			free(ld);
		}
	} else if ( is_words(a, (long)n) ) {
		int	ac = 0;
		char	**av = words_of((char *)a, &ac);

		if ( av == NULL || ac < 2 ) {
			th_out("started without a script");
			free(av);
			free(a);
			return 2;
		}
		if ( strcmp(av[1], "--manager") == 0 ) {
			rc = tacl_route_main(ac, av);
			free(av);
			free(a);
			return rc;
		}
		if ( strcmp(av[1], "--log") == 0 ) {
			rc = log_limits(ac, av);
			free(av);
			free(a);
			return rc;
		}
		if ( strcmp(av[1], "--step") == 0 ) {
			rc = ( ac >= 4 ) ? step(av[2], av[3]) : 2;
			if ( ac < 4 ) th_out("--step <route> <n>");
			free(av);
			free(a);
			return rc;
		}
		if ( named(av[1], &r.script) < E_OK ) {
			th_out("no such script");
			free(av);
			free(a);
			return 2;
		}
		r.args = args_of(ac, av, 2);
		th_log_via("console", NULL);
		free(av);
	} else if ( n >= (SZ)sizeof(T_PRCOPEN) ) {
		T_PRCOPEN	*o = (T_PRCOPEN *)a;
		const UB	*data = dt_prcopen_data(a, n);
		TH_UUID		target;

		memcpy(&target, &o->target, sizeof(target));
		if ( !zero(&target) && is_route(&target) ) {
			rc = tacl_route_window(a, (long)n);
			free(a);
			return rc;
		}
		if ( o->fromlink || !zero((TH_UUID *)&o->parent) ) {
			r.has_link = 1;
			memcpy(&r.parent, &o->parent, sizeof(r.parent));
			memcpy(&r.vobjid, &o->vobjid, sizeof(r.vobjid));
		}
		if ( data != NULL && th_data_of((const char *)data, &r.script, &r.args) >= E_OK ) {
			/* a 付箋 of an object: the script works on the object opened, or on the one holding the link */
			if ( r.args != NULL && strstr(r.args, "\"on\":\"container\"") != NULL && r.has_link
			  && !zero(&r.parent) ) {
				r.target = r.parent;
			} else {
				r.target = target;
			}
			r.has_target = !zero(&r.target);
			th_log_via("tag", NULL);
		} else {
			r.script = target;
			th_log_via("open", NULL);
		}
		/*
		 * Where the 付箋 it came from is, for the leave to be kept: the
		 * link's own applist when it has a tacl entry (the desktop gave
		 * its data before the object's), else the object's; a script
		 * opened from a link with no 付箋 keeps it in a 付箋 of that link
		 */
		if ( r.has_link && !zero(&r.parent) && !zero(&r.vobjid) ) {
			char	*ld = th_link_data(&r.parent, &r.vobjid);

			/*
			 * A program holding the record tells the desktop the link as
			 * it has it, its 付箋 written there perhaps not saved yet: a
			 * 固有データ the desktop gave that is not the object's own is
			 * the link's
			 */
			if ( ld == NULL && data != NULL ) {
				char	*od = th_obj_data(&target);

				if ( od == NULL || strcmp(od, (const char *)data) != 0 ) ld = strdup((const char *)data);
				free(od);
			}

			if ( ld != NULL || data == NULL ) {
				th_seal_origin(TH_SEAL_LINK, &r.parent, &r.vobjid, ld);
			} else {
				th_seal_origin(TH_SEAL_OBJ, &target, NULL, (const char *)data);
			}
			free(ld);
		} else if ( data != NULL && !zero(&target) ) {
			th_seal_origin(TH_SEAL_OBJ, &target, NULL, (const char *)data);
		}
	} else if ( n >= (SZ)sizeof(TS_UUID) ) {
		memcpy(&r.script, a, sizeof(r.script));
	} else {
		th_out("started without a script");
		free(a);
		return 2;
	}
	free(a);
	if ( zero(&r.script) ) {
		th_out("started without a script");
		return 2;
	}
	rc = run(&r);
	free(r.args);
	free(r.result);
	free(r.error);
	if ( r.mode == TH_RUN_FUNC ) {
		free(r.fn);
		free(r.func_arg);
	}
	return rc;
}
