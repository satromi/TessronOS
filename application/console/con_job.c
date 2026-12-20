/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	con_job.c
 *	コンソール: a program run from the command line (design 16.5.19)
 *
 *	A program of the POSIX layer -- one whose metadata says
 *	tessronos.program.posix, tsh and the standard commands of bin -- and
 *	a Linux program -- an executable file whose tessronos.exec.abi is
 *	"linux", as bash that lxpkg put in bin (lt_takes_pty) -- are
 *	started on a pseudo terminal of their own (design 5.8.4): the console
 *	keeps the master, the program has the slave as its standard input,
 *	output and error and as the terminal of a session it leads, and is
 *	started with ts_spn_obj and the start-up argument of the POSIX layer
 *	(lib/libposix: argv, an environment, the place it starts in, the
 *	descriptors). What it writes is read from the master and shown as a
 *	terminal shows it (lterm/lt_vt.c); the keys typed are written to the
 *	master, so the terminal's own line editing, ^C and the rest work as
 *	on any other terminal.
 *
 *	Any other program object is made a process (ob_cre_obj of
 *	OB_T_PROCESS); the words after the command go to it as its start-up
 *	argument: one line of UTF-8, the words a space apart, ended with 0
 *	-- the argument ts_get_arg gives it -- and no argument at all when
 *	there are none, as the desktop starts a program. What it writes on
 *	its standard output and its standard error goes to the system's
 *	console as every process's does (tm_putstring), and the console's
 *	record brings it into the window with the rest.
 *
 *	The console is the parent of either: it waits for it (ts_wai_prc)
 *	and may end it.
 */

#include "console.h"
#include <ts/proc.h>
#include <ts/fs.h>
#include <ts/psx.h>
#include <ts/json.h>
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

LOCAL ID	pid;			/* the program running, 0 none */
LOCAL TS_UUID	proc;
LOCAL UB	*pname = (UB *)"";	/* the program running, whole: held while it runs (cm_hold) */
LOCAL BOOL	pname_held = FALSE;
LOCAL BOOL	stopping;
LOCAL LTPTY	pty = { -1, 0, { { 0 } }, 0, 0, 0 };	/* a POSIX program on a pty of its own; ptm -1 none */

/*
 * Where the console waits (its window's channel), and the key whose
 * notice comes there of the end of a program not on the pty (OB_E_EXIT
 * of its process object); one on the pty is told by the pty's own keys
 * (lt_pty.c), so that the console sleeps until one of them, or its
 * window, has something
 */
LOCAL ID	wport = 0;
LOCAL ID	kexit = 0;

EXPORT void job_port( ID port )
{
	wport = port;
}

/* ---------------------------------------------------------------- a POSIX program on a pty */

/*
 * Where the program starts: the object the console is in, by the path
 * that names it from "/", when that path reaches that very object (the
 * console's path is made of the objects' names, the file layer's of
 * the names it shows); otherwise NULL, HOME (lt_pty_start).
 */
LOCAL CONST UB *start_place( void )
{
	UB		*p = box_where();	/* the line's memory: it goes into the argument made now */
	TS_UUID		here, at;
	INT		i;

	box_here_uuid(&here);
	if ( p == NULL || p[0] != '/' || ts_lkp_obj((CONST char *)p, &at) < E_OK ) return NULL;
	for ( i = 0; i < (INT)sizeof(at); i++ ) {
		if ( at.b[i] != here.b[i] ) return NULL;
	}
	return p;
}

/*
 * The environment of a program on the pty: LINES, COLUMNS and HOME (the
 * person's own object) are added by lt_pty_start, which puts HOME's
 * .local/bin before PATH
 */
LOCAL CONST char *const psx_env[] = {
	"PATH=/bin", "TERM=tessron", "LANG=ja_JP.UTF-8",
	"SHELL=/bin/tsh", NULL
};

EXPORT BOOL job_on_pty( void )
{
	return (BOOL)( pty.ptm >= 0 );
}

EXPORT INT job_pty_read( UB *buf, INT max )
{
	return lt_pty_read(&pty, buf, max);
}

EXPORT void job_pty_write( CONST UB *s, INT n )
{
	lt_pty_write(&pty, s, n);
}

EXPORT void job_pty_size( INT rows, INT cols )
{
	lt_pty_size(&pty, rows, cols);
}

EXPORT void job_pty_close( void )
{
	lt_pty_close(&pty);
}

/* ---------------------------------------------------------------- starting */

/* The words typed after the name not given to the program: why, said */
LOCAL void arg_not( CONST UB *name, ER er )
{
	say_u(name);
	if ( er == E_LIMIT ) {
		say(": 引数が長すぎるため起動できません(");
		say_num(TS_SPN_ARG_MAX / 1024);
		say("KBまで)\n");
	} else {
		say(": メモリが足りないため起動できません\n");
	}
}

EXPORT ER job_start( CONST TS_UUID *prog, CONST UB *name, INT argc, UB **argv, INT rows, INT cols )
{
	T_OBCRE	c;
	INT	i, n = 0;
	UB	*arg;
	ER	er;

	{
		UB	*h = cm_hold(name);

		if ( h == NULL ) {
			cm_no_memory();
			return E_NOMEM;
		}
		if ( pname_held ) cm_let_go(pname);
		pname = h;
		pname_held = TRUE;
	}
	stopping = FALSE;

	if ( lt_takes_pty(prog) ) {
		er = lt_pty_start(&pty, wport, prog, name, argc, argv, psx_env, start_place(), rows, cols,
				  LT_PTY_UNESCAPE);
		if ( er >= E_OK ) {
			pid = pty.pid;
			DLOG(APP, (CONST UB *)"console: started on a pty\n");
			return E_OK;
		}
		if ( er == E_LIMIT || er == E_NOMEM ) {
			arg_not(name, er);
			return er;
		}
		/* no pty: started as any other program, its output on the console */
	}

	/* the words, their escapes taken off, a space apart: in the line's memory, as long as they are */
	for ( i = 1; i < argc; i++ ) n += (INT)strlen((CONST char *)argv[i]) + 1;
	if ( (SZ)n > TS_SPN_ARG_MAX ) {
		arg_not(name, E_LIMIT);
		return E_LIMIT;
	}
	arg = (UB *)cm_take((SZ)n + 1);
	if ( arg == NULL ) {
		arg_not(name, E_NOMEM);
		return E_NOMEM;
	}
	n = 0;
	for ( i = 1; i < argc; i++ ) {
		CONST UB *w = argv[i];

		if ( i > 1 ) arg[n++] = ' ';
		for ( ; *w != 0; w++ ) {
			if ( *w == '\\' && w[1] != 0 ) w++;
			arg[n++] = *w;
		}
	}
	arg[n] = 0;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = *prog;
	if ( argc > 1 ) {
		c.arg = arg;
		c.argsz = n + 1;
	}
	er = ob_cre_obj(&c, &proc);
	if ( er == E_LIMIT ) {
		arg_not(name, er);
		return er;
	}
	if ( er < E_OK ) {
		say_u(name);
		say(": 起動できませんでした (");
		say_num(er);
		say(")\n");
		return er;
	}
	pid = lt_pid_of(&proc);
	if ( pid <= 0 ) {
		say_u(name);
		say(": 起動したプロセスが見つかりません\n");
		pid = 0;
		return E_SYS;
	}
	DLOG(APP, (CONST UB *)"console: started as a process\n");
	kexit = lt_watch(wport, &proc, -1, OB_E_EXIT);	/* an end before this is found as the loop comes round */
	return E_OK;
}

EXPORT BOOL job_running( void )
{
	return (BOOL)( pid > 0 );
}

/* A child's end told to the process's queue: taken off, as the wait answers it */
LOCAL void drain( void )
{
	static T_TSMSG	m;
	INT		k;

	for ( k = 0; k < TS_MSG_QLEN && ts_rcv_msg(&m, TMO_POL) >= E_OK; k++ ) ;
}

EXPORT BOOL job_poll( void )
{
	T_PSTS	ps;
	ER	er;
	BOOL	onpty = (BOOL)( pty.ptm >= 0 );

	if ( pid <= 0 ) return FALSE;
	er = ts_wai_prc(pid, &ps, TMO_POL);
	if ( er == E_TMOUT ) return FALSE;
	drain();
	pid = 0;
	lt_unwatch(&kexit);
	lt_pty_ended(&pty);
	if ( onpty && er >= E_OK && ps.exitcd == 0 ) {
		return TRUE;			/* a shell or a command that ended well: nothing to say */
	}
	say_u(pname);
	if ( er < E_OK ) {
		say(": 終わりを待てませんでした (");
		say_num(er);
		say(")\n");
	} else if ( ps.exitcd == TS_ABORT_TERM ) {
		say(": 止めました\n");
	} else if ( ps.exitcd == TS_ABORT_FAULT ) {
		say(": メモリの例外で終わりました\n");
	} else if ( ps.exitcd == TS_ABORT_ILL ) {
		say(": 不正な命令で終わりました\n");
	} else {
		say(": 終了コード ");
		say_num(ps.exitcd);
		say("\n");
	}
	return TRUE;
}

EXPORT void job_stop( void )
{
	ER	er;

	if ( pid <= 0 || stopping ) return;
	if ( pty.ptm >= 0 ) {
		/* the terminal hung up: its session is told SIGHUP, as a closed terminal's is */
		job_pty_close();
		(void)ts_kil_prc(pid, TS_SIGHUP);
		(void)ts_kil_prc(pid, TS_SIGCONT);
		stopping = TRUE;
		return;
	}
	er = ts_ter_prc(pid, TS_ABORT_TERM);
	if ( er < E_OK ) {
		say_u(pname);
		say(": 止められません (");
		say_num(er);
		say(")\n");
		return;
	}
	stopping = TRUE;
}
