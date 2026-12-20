/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	console.c
 *	コンソール: an accessory that runs as a process of its own
 *	(design 16.5.19)
 *
 *	It shows what went to the console since the machine started and goes
 *	on showing what goes to it, with a line at its foot where a command
 *	is typed. What a command answers goes to the console like anything
 *	else -- out on the serial line too -- and comes back into the window
 *	by the same road. The second button's menu clears the window, shows
 *	the record again from the start, and says whether new lines bring the
 *	view back to the foot. Shift with PageUp and PageDown winds the view.
 *
 *	It is in a place -- an object that links to others, bin when it starts (con_box.c) --
 *	and a command that is not one of its own is the name of a program
 *	there or in bin, run as a process until it ends (con_job.c).
 *	The line is typed through かな漢字変換 as other programs are
 *	(con_ime.c), and Tab completes a name from the links of the place.
 *
 *	The first button takes a stretch of what the window shows, the
 *	lines or the screen of the program on the pty, and a click on an
 *	address opens it in the browser (lterm/lt_clip.c). 〈編集〉's
 *	トレーへ複写 (Ctrl+C while there is a stretch) copies it to the tray,
 *	トレーから複写 (Ctrl+V) gives the tray's text to the program on the pty,
 *	or puts it in the line typed; 〈開く〉 opens the address where the
 *	menu was opened. What the program puts in the clipboard (OSC 52)
 *	goes into the tray.
 *
 *	Started with the UUID of a program object as its argument -- the
 *	desktop starts it so when a command, a program without a window of
 *	its own, is opened -- it runs that program at once.
 */

#include "console.h"
#include <ts/wm.h>
#include <ts/umem.h>
#include <ts/dtreq.h>
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define TICK_MS		40
#define HIST_MAX	16
#define PROMPT_END	"> "

#define KEY_A		0x04
#define KEY_Z		0x1D
#define KEY_C		0x06
#define KEY_E		0x08
#define KEY_V		0x19
#define KEY_INS		0x49
#define KEY_HOME	0x4A
#define KEY_DEL		0x4C
#define KEY_END		0x4D
#define KEY_RIGHT	0x4F
#define KEY_LEFT	0x50
#define KEY_ENTER	0x28
#define KEY_ESC		0x29
#define KEY_BS		0x2A
#define KEY_TAB		0x2B
#define KEY_PGUP	0x4B
#define KEY_PGDN	0x4E
#define KEY_DOWN	0x51
#define KEY_UP		0x52
#define KEY_KPENTER	0x58
#define KEY_L		0x0F
#define MOD_CTRL	0x11
#define MOD_SHIFT	0x22

LOCAL CONST char win_json[] = "{\"rect\":[100,80,760,500],\"attr\":15}";

LOCAL LTERM	term;
LOCAL LTWIN	win;
LOCAL UD	logpos = 0;
/*
 * The line typed: in room held for it (cm_room) of input_cap bytes, made
 * twice as large as it fills (input_room). The lines before, each held
 * as long as it is.
 */
LOCAL UB	*input = NULL;
LOCAL INT	input_cap = 0;
LOCAL INT	ninput = 0;
LOCAL UB	*hist[HIST_MAX];
LOCAL INT	nhist = 0, hat = 0;
LOCAL BOOL	follow = TRUE;

/*
 * A program of the POSIX layer on the pty (con_job.c): the window is
 * its terminal's screen (lterm/lt_vt.c) until it ends, the keys go to it
 */
LOCAL LTVT	vt;
LOCAL BOOL	vtmode = FALSE;
LOCAL BOOL	vtfull = TRUE;		/* the whole screen to draw next */

/* ---------------------------------------------------------------- what goes out */

EXPORT void say( CONST char *s )
{
	tm_putstring((CONST UB *)s);
}

EXPORT void say_u( CONST UB *s )
{
	tm_putstring(s);
}

EXPORT void say_num( D v )
{
	UB	b[24];

	(void)lt_num(b, v);
	tm_putstring(b);
}

/* ---------------------------------------------------------------- memory for names */

#define CM_STRETCH	( 1024 * 1024 )	/* a line's memory taken this much at a time, more for more */
#define CM_PAGE		4096
#define CM_ALIGN(n)	( ( (n) + 15 ) & ~(SZ)15 )

typedef struct CMSTR {
	struct CMSTR	*next;
	SZ		size;		/* bytes of the stretch, this head with them */
	SZ		used;
} CMSTR;

LOCAL CMSTR	*cm_first = NULL, *cm_last = NULL;
LOCAL BOOL	cm_said = FALSE;

LOCAL CMSTR *cm_stretch( SZ need )
{
	void	*p = NULL;
	SZ	size = CM_ALIGN(sizeof(CMSTR)) + need;
	CMSTR	*s;

	size = ( size < CM_STRETCH ) ? CM_STRETCH : ( size + CM_PAGE - 1 ) & ~(SZ)( CM_PAGE - 1 );
	if ( ts_map_mem(&p, size, 0, TS_MEM_RW) < E_OK || p == NULL ) return NULL;
	s = (CMSTR *)p;
	s->next = NULL;
	s->size = size;
	s->used = CM_ALIGN(sizeof(CMSTR));
	return s;
}

EXPORT void *cm_take( SZ n )
{
	CMSTR	*s;
	void	*p;

	if ( n < 0 ) return NULL;
	n = CM_ALIGN(( n > 0 ) ? n : 1);
	if ( cm_first == NULL ) {
		cm_first = cm_last = cm_stretch(n);
		if ( cm_first == NULL ) return NULL;
	}
	if ( cm_last->used + n > cm_last->size ) {
		s = cm_stretch(n);
		if ( s == NULL ) return NULL;
		cm_last->next = s;
		cm_last = s;
	}
	p = (UB *)cm_last + cm_last->used;
	cm_last->used += n;
	return p;
}

EXPORT void cm_line_reset( void )
{
	CMSTR	*s, *nx;

	if ( cm_first == NULL ) return;
	for ( s = cm_first->next; s != NULL; s = nx ) {
		nx = s->next;
		(void)ts_unm_mem(s, s->size);
	}
	cm_first->next = NULL;
	cm_last = cm_first;
	/* the pages the line used given back, made again (zeros) when touched */
	if ( cm_first->used > CM_PAGE ) {
		(void)ts_ctl_mem((UB *)cm_first + CM_PAGE, cm_first->size - CM_PAGE, TS_MEM_DISCARD);
	}
	cm_first->used = CM_ALIGN(sizeof(CMSTR));
	cm_said = FALSE;
}

EXPORT UB *cm_dup( CONST UB *s )
{
	SZ	n = (SZ)strlen((CONST char *)s);
	UB	*d = (UB *)cm_take(n + 1);

	if ( d != NULL ) memcpy(d, s, n + 1);
	return d;
}

EXPORT UB *cm_name( CONST TS_UUID *u )
{
	UB	*b;
	SZ	need = 0, have;

	if ( ob_ref_nam(u, NULL, 0, &need) < E_OK ) return NULL;
	for ( ;; ) {
		have = need;
		b = (UB *)cm_take(have);
		if ( b == NULL ) {
			cm_no_memory();
			return NULL;
		}
		if ( ob_ref_nam(u, b, have, &need) < E_OK ) return NULL;
		if ( need <= have ) return b;
		/* renamed longer meanwhile: the line's memory is given back at its end */
	}
}

EXPORT UB *cm_room( SZ n )
{
	SZ	size;
	void	*p = NULL;

	size = ( CM_ALIGN(sizeof(SZ)) + n + CM_PAGE - 1 ) & ~(SZ)( CM_PAGE - 1 );
	if ( ts_map_mem(&p, size, 0, TS_MEM_RW) < E_OK || p == NULL ) return NULL;
	*(SZ *)p = size;
	return (UB *)p + CM_ALIGN(sizeof(SZ));
}

EXPORT UB *cm_hold( CONST UB *s )
{
	SZ	n = (SZ)strlen((CONST char *)s);
	UB	*d = cm_room(n + 1);

	if ( d != NULL ) memcpy(d, s, n + 1);
	return d;
}

EXPORT void cm_let_go( UB *p )
{
	UB	*h;

	if ( p == NULL ) return;
	h = p - CM_ALIGN(sizeof(SZ));
	(void)ts_unm_mem(h, *(SZ *)h);
}

EXPORT void cm_no_memory( void )
{
	if ( !cm_said ) say("メモリが足りません\n");
	cm_said = TRUE;
}

/* ---------------------------------------------------------------- letters */

/*
 * The full-width forms of ASCII (U+FF01 to U+FF5E, UTF-8 EF BC 81 to
 * EF BD 9E) and the ideographic space (E3 80 80) as ASCII, in place
 */
EXPORT void con_fold( UB *s )
{
	INT	i = 0, o = 0;

	while ( s[i] != 0 ) {
		if ( s[i] == 0xEF && ( s[i + 1] == 0xBC || s[i + 1] == 0xBD ) && s[i + 2] >= 0x80 && s[i + 2] <= 0xBF ) {
			UW	cp = 0xF000 | ( (UW)( s[i + 1] & 0x3F ) << 6 ) | ( s[i + 2] & 0x3F );

			if ( cp >= 0xFF01 && cp <= 0xFF5E ) {
				s[o++] = (UB)( cp - 0xFF01 + 0x21 );
				i += 3;
				continue;
			}
		}
		if ( s[i] == 0xE3 && s[i + 1] == 0x80 && s[i + 2] == 0x80 ) {
			s[o++] = ' ';
			i += 3;
			continue;
		}
		s[o++] = s[i++];
	}
	s[o] = 0;
}

/* The next letter of s at *pi as con_fold would leave it: a byte, the full-width forms of ASCII as ASCII */
LOCAL UB fold_next( CONST UB *s, INT *pi )
{
	INT	i = *pi;

	if ( s[i] == 0xEF && ( s[i + 1] == 0xBC || s[i + 1] == 0xBD ) && s[i + 2] >= 0x80 && s[i + 2] <= 0xBF ) {
		UW	cp = 0xF000 | ( (UW)( s[i + 1] & 0x3F ) << 6 ) | ( s[i + 2] & 0x3F );

		if ( cp >= 0xFF01 && cp <= 0xFF5E ) {
			*pi = i + 3;
			return (UB)( cp - 0xFF01 + 0x21 );
		}
	}
	if ( s[i] == 0xE3 && s[i + 1] == 0x80 && s[i + 2] == 0x80 ) {
		*pi = i + 3;
		return ' ';
	}
	if ( s[i] != 0 ) *pi = i + 1;
	return s[i];
}

/* Compared as they are folded, letter by letter: names of any length, nothing copied */
EXPORT BOOL con_same_name( CONST UB *a, CONST UB *b )
{
	INT	i = 0, k = 0;
	UB	x, y;

	do {
		x = fold_next(a, &i);
		y = fold_next(b, &k);
		if ( x != y ) return FALSE;
	} while ( x != 0 );
	return TRUE;
}

/*
 * Room in the line for n bytes and its nought, the room twice as large
 * as before when it is not: the letters so far moved into it. FALSE
 * when there is no memory, the line as it was.
 */
LOCAL BOOL input_room( INT n )
{
	INT	cap = ( input_cap > 0 ) ? input_cap : CM_PAGE - 16;
	UB	*p;

	if ( n < input_cap ) return TRUE;
	while ( cap <= n ) {
		if ( cap > 0x3FFFFFFF ) return FALSE;
		cap *= 2;
	}
	p = cm_room((SZ)cap);
	if ( p == NULL ) return FALSE;
	if ( input != NULL ) {
		memcpy(p, input, ninput);
		cm_let_go(input);
	}
	p[ninput] = 0;
	input = p;
	input_cap = cap;
	return TRUE;
}

/* Letters onto the end of the line, every one: only when there is no memory for them are they left, and that said */
/* What is typed or pasted to the program on the pty: the view back at the screen, as a terminal's goes */
LOCAL void vt_typed( CONST UB *s, INT n )
{
	if ( n <= 0 ) return;
	lt_vt_wind(&vt, -vt.back);
	job_pty_write(s, n);
}

/* What the pointer and the wheel report to the program: the view stays where it is */
LOCAL void vt_report( void *arg, CONST UB *s, INT n )
{
	job_pty_write(s, n);
}

EXPORT void con_insert( CONST UB *s, INT n )
{
	if ( vtmode ) {
		vt_typed(s, n);			/* typed to the program, its terminal echoes */
		return;
	}
	if ( n <= 0 ) return;
	if ( !input_room(ninput + n) ) {
		say("メモリが足りないため、これ以上入力できません\n");
		return;
	}
	memcpy(input + ninput, s, n);
	ninput += n;
	input[ninput] = 0;
	term.back = 0;
}

/* ---------------------------------------------------------------- the window */

LOCAL INT prompt( UB *out, INT max )
{
	CONST UB *h = box_here_name();
	INT	n = 0, i;

	for ( i = 0; h[i] != 0 && n < max - 3; i++ ) out[n++] = h[i];
	for ( i = 0; PROMPT_END[i] != 0 && n < max - 1; i++ ) out[n++] = (UB)PROMPT_END[i];
	out[n] = 0;
	return n;
}

/* The prompt and the line, in a stretch held for them: as long as the place's name makes them */
LOCAL UB	*tail_room = NULL;
LOCAL INT	tail_cap = 0;

/*
 * Where the view of the program's screen stands, to the console's record
 * when it moved (DLOG of APP): "console: view back B of H", B rows wound
 * back of the H the history has, so that a test sees the scroll bar and
 * the keys work
 */
LOCAL INT	told_back = -1;

LOCAL void vt_told( void )
{
	UB	line[64];
	INT	k = 0;
	CONST char *s;

	if ( !DLOG_ON(APP) || vt.back == told_back ) return;
	told_back = vt.back;
	for ( s = "console: view back "; *s != 0; s++ ) line[k++] = (UB)*s;
	k += lt_num(line + k, vt.back);
	for ( s = " of "; *s != 0; s++ ) line[k++] = (UB)*s;
	k += lt_num(line + k, lt_vt_hist_rows(&vt));
	line[k++] = '\n';
	line[k] = 0;
	tm_putstring(line);
}

LOCAL void redraw( void )
{
	UB		*tail = NULL;
	INT		n, i, need;
	BOOL		running = job_running();

	if ( vtmode ) {
		lt_vt_draw(&vt, &win, (BOOL)!ime_busy(), vtfull);
		vt_told();
		vtfull = FALSE;
		ime_draw(&win, vt.caret_x, vt.caret_y);
		(void)wm_obj_flush(win.kw, NULL);
		return;
	}

	if ( !running ) {
		need = (INT)strlen((CONST char *)box_here_name()) + (INT)sizeof(PROMPT_END) + ninput + 4;
		if ( need > tail_cap ) {
			cm_let_go(tail_room);
			tail_room = cm_room((SZ)need);
			tail_cap = ( tail_room != NULL ) ? need : 0;
		}
		tail = tail_room;
		if ( tail != NULL ) {
			n = prompt(tail, need);
			for ( i = 0; i < ninput; i++ ) tail[n++] = input[i];
			tail[n] = 0;
		}
	}
	term.hold = TRUE;
	lt_draw(&term, &win, running ? NULL : tail, (BOOL)( !running && !ime_busy() ));
	if ( !running ) {
		ime_draw(&win, term.tail_x, term.tail_y);
	}
	(void)wm_obj_flush(win.kw, NULL);
}

/* What has gone to the console since the last look; TRUE when anything did */
LOCAL BOOL take_log( void )
{
	UB	buf[512];
	INT	n;
	BOOL	got = FALSE;

	while ( ( n = tm_log_read(&logpos, buf, sizeof(buf)) ) > 0 ) {
		lt_put(&term, buf, n);
		got = TRUE;
	}
	if ( got && follow ) {
		term.back = 0;
	}
	return got;
}

/* ---------------------------------------------------------------- commands */

/* The name of each object of a kind the object layer lists */
/*
 * The objects of a kind, every one, a page at a time: each page asked
 * from the last object of the one before (the console keeps no heap)
 */
#define LIST_PAGE	64

LOCAL void list_names( UINT type, CONST char *none )
{
	TS_UUID	ids[LIST_PAGE], last;
	INT	cnt, i, all = 0;

	do {
		cnt = 0;
		if ( ob_lst_obj(type, 0, ( all > 0 ) ? &last : NULL, ids, LIST_PAGE, &cnt) < E_OK ) break;
		for ( i = 0; i < cnt; i++ ) {
			UB	*nm = cm_name(&ids[i]);

			if ( nm != NULL ) {
				say("  ");
				tm_putstring(( nm[0] != 0 ) ? nm : (CONST UB *)"(名前なし)");
				say("\n");
			}
		}
		if ( cnt > 0 ) last = ids[cnt - 1];
		all += cnt;
	} while ( cnt == LIST_PAGE );
	if ( all == 0 ) {
		say(none);
	}
}

/*
 * The processes: each one's number and the name of the program object
 * it was started from, which its object links to
 */
/*
 * The processes, as proc (the list of the processes, SYSROLE_PROCS)
 * links to them: each named by its number, with the program its exe
 * stands for
 */
LOCAL void cmd_ps( void )
{
	TS_UUID	proc, *ids, alias, prog;
	T_OBREF	r;
	UB	*nm, *pn;
	INT	cnt = 0, all, i, shown = 0;

	if ( ob_fnd_sys(SYSROLE_PROCS, SYSDEF_PROC, &proc) < E_OK
	  || ob_lst_lnk(&proc, NULL, NULL, 0, &cnt) < E_OK ) {
		say("プロセスの一覧が読めません\n");
		return;
	}
	for ( ;; ) {
		ids = (TS_UUID *)cm_take(sizeof(TS_UUID) * (SZ)( cnt + 1 ));
		if ( ids == NULL ) {
			cm_no_memory();
			return;
		}
		all = 0;
		if ( ob_lst_lnk(&proc, NULL, ids, cnt + 1, &all) < E_OK ) return;
		if ( all <= cnt + 1 ) break;
		cnt = all;	/* more came meanwhile: the line's memory is given back at its end */
	}
	for ( i = 0; i < all; i++ ) {
		if ( ob_ref_obj(&ids[i], &r) < E_OK || r.type != OB_T_PROCESS || r.sub != 0 ) continue;
		if ( ( nm = cm_name(&ids[i]) ) == NULL ) continue;
		say("  ");
		say_u(nm);
		say("  ");
		if ( ob_acc_obj(&ids[i], OB_OP_READ) < E_OK ) {
			say("(読めません)");	/* asked, not opened to be refused */
		} else if ( ob_fnd_lnk(&ids[i], (CONST UB *)"exe", &alias) >= E_OK
		  && ob_fnd_lnk(&alias, NULL, &prog) >= E_OK
		  && ( pn = cm_name(&prog) ) != NULL && pn[0] != 0 ) {
			say_u(pn);
		} else {
			say("(プログラムの実身はありません)");
		}
		say("\n");
		shown++;
	}
	if ( shown == 0 ) {
		say("プロセスはありません\n");
	}
}

LOCAL void cmd_date( void )
{
	CONST TS_UUID	clk = OB_UUID_CLOCK_INIT;
	UB		t[48];
	SZ		asz = 0;
	ID		k = ob_opn_obj(&clk, OB_OP_READ);

	if ( k <= 0 || ob_rea_rec(k, 1, 0, t, sizeof(t) - 2, &asz) < E_OK || asz == 0 ) {
		say("時計が読めません\n");
	} else {
		t[asz] = '\n';
		t[asz + 1] = 0;
		tm_putstring(t);
	}
	if ( k > 0 ) ob_cls_obj(k);
}

LOCAL void cmd_uptime( void )
{
	UD	ns, s;

	if ( ts_get_mono(&ns) < E_OK ) {
		return;
	}
	s = ns / 1000000000U;
	say_num((D)( s / 86400 ));
	say(" 日 ");
	say_num((D)( s / 3600 % 24 ));
	say(" 時間 ");
	say_num((D)( s / 60 % 60 ));
	say(" 分 ");
	say_num((D)( s % 60 ));
	say(" 秒\n");
}

LOCAL void cmd_help( void )
{
	say("help        この一覧\n"
	    "clear       ウインドウを消す\n"
	    "echo 文     文をそのまま出す\n"
	    "date        今の日時\n"
	    "uptime      起動からの時間\n"
	    "ps          プロセスの一覧(番号とプログラムの実身名)\n"
	    "dev         デバイスの一覧\n"
	    "pwd         いまいる所のパス\n"
	    "ls [-l] [パス]  仮身を実身名で並べる(/ は中に仮身を持つ実身、-l で UUID とレコード)\n"
	    "cd [パス]   仮身を持つ実身に移る(.. で戻る、/ でルート、パスなしで bin)\n"
	    "名前 [引数]  プログラムを実行する(いまいる所、~/.local/bin、bin の順に探す)\n"
	    "Tab で名前を補う。実行中は Ctrl+C か Esc で止める\n");
}

/*
 * The line cut into words: spaces part them, except one after '\' or
 * between '"'s, which stays in the word as "\ "; the other escapes are
 * kept for the paths, the quotes are taken off. A line of len bytes has
 * at most len / 2 + 1 words, and its words with their noughts take at
 * most 3 * len + 2 bytes: the caller gives that room (run), so that no
 * word is left out.
 */
LOCAL INT words( UB *line, UB **argv, INT amax, UB *store, INT smax )
{
	INT	argc = 0, n = 0;
	BOOL	quote = FALSE, in = FALSE;
	UB	*p;

	for ( p = line; *p != 0 && n < smax - 3; p++ ) {
		if ( *p == '"' ) {
			quote = (BOOL)!quote;
			if ( !in ) {
				if ( argc == amax ) break;
				argv[argc++] = store + n;
				in = TRUE;
			}
			continue;
		}
		if ( *p == ' ' && !quote ) {
			if ( in ) {
				store[n++] = 0;
				in = FALSE;
			}
			continue;
		}
		if ( !in ) {
			if ( argc == amax ) break;
			argv[argc++] = store + n;
			in = TRUE;
		}
		if ( *p == '\\' && p[1] != 0 ) {
			store[n++] = *p++;
		} else if ( *p == ' ' ) {
			store[n++] = '\\';
		}
		store[n++] = *p;
	}
	if ( in ) store[n] = 0;
	return argc;
}

/* ---------------------------------------------------------------- a program on the pty */

/* A program started; one on the pty makes the window its terminal's screen */
LOCAL void start_job( CONST TS_UUID *prog, CONST UB *name, INT argc, UB **argv )
{
	INT	rows, cols;

	lt_vt_fit(&vt, &win, &rows, &cols);
	if ( job_start(prog, name, argc, argv, rows, cols) < E_OK ) return;
	if ( job_on_pty() ) {
		lt_vt_init(&vt, &term, rows, cols);
		vtmode = TRUE;
		vtfull = TRUE;
	}
}

/*
 * What the program wrote, onto the screen, and the terminal's answers
 * back to it; TRUE when anything came. Read until there is nothing,
 * which asks to be told of what comes next, or for 64 pieces at most,
 * the rest left for the next round (vt_more) rather than waited for.
 */
LOCAL BOOL	vt_more = FALSE;

/*
 * What the program wrote, to the console's record as one line (DLOG of
 * APP): the bytes that are not printable ASCII as '.', so that a test
 * sees what came on the terminal
 */
LOCAL void vt_seen( CONST UB *b, INT n )
{
	static UB	line[1024 + 16];
	INT		i, k = 0;
	CONST char	*head = "console: pty [";

	for ( i = 0; head[i] != 0; i++ ) line[k++] = (UB)head[i];
	for ( i = 0; i < n && k < (INT)sizeof(line) - 3; i++ ) {
		line[k++] = ( b[i] >= 0x20 && b[i] < 0x7F ) ? b[i] : '.';
	}
	line[k++] = ']';
	line[k++] = '\n';
	line[k] = 0;
	tm_putstring(line);
}

LOCAL BOOL vt_pump( void )
{
	static UB	buf[1024];
	INT		n = 0, k = 0;
	BOOL		got = FALSE;

	while ( k++ < 64 && ( n = job_pty_read(buf, sizeof(buf)) ) > 0 ) {
		if ( DLOG_ON(APP) ) vt_seen(buf, n);
		lt_vt_put(&vt, buf, n);
		got = TRUE;
	}
	vt_more = (BOOL)( n > 0 );
	while ( ( n = lt_vt_reply(&vt, buf, sizeof(buf)) ) > 0 ) job_pty_write(buf, n);
	return got;
}

/* The program ended: its screen into the record of lines, the window the console's again */
LOCAL void vt_end( void )
{
	(void)vt_pump();
	lt_vt_flush(&vt);
	job_pty_close();
	vtmode = FALSE;
	term.back = 0;
}

/* The window's size changed: the screen and the terminal's size with it */
LOCAL void vt_fit( void )
{
	INT	rows, cols;

	lt_vt_fit(&vt, &win, &rows, &cols);
	if ( rows != vt.rows || cols != vt.cols ) {
		lt_vt_resize(&vt, rows, cols);
		job_pty_size(rows, cols);
	}
	vtfull = TRUE;
}

/* A key typed at the program: the bytes a terminal sends for it */
LOCAL void vt_key( CONST T_OBNTM *m )
{
	BOOL	ctrl = (BOOL)( ( m->mods & MOD_CTRL ) != 0 );
	BOOL	shift = (BOOL)( ( m->mods & MOD_SHIFT ) != 0 );
	UB	b[8];
	INT	n = 0;

	if ( ime_busy() && ime_key(m->code, m->mods, m->imode) ) {
		lt_vt_wind(&vt, -vt.back);	/* what is being converted is drawn at the cursor */
		return;
	}
	switch ( m->code ) {
	case KEY_ENTER:
	case KEY_KPENTER:	b[n++] = '\r'; break;
	case KEY_BS:		b[n++] = 0x7F; break;
	case KEY_TAB:		if ( shift ) n = lt_vt_key(&vt, VTK_BTAB, b); else b[n++] = '\t'; break;
	case KEY_ESC:		b[n++] = 0x1B; break;
	case KEY_UP:		n = lt_vt_key(&vt, VTK_UP, b); break;
	case KEY_DOWN:		n = lt_vt_key(&vt, VTK_DOWN, b); break;
	case KEY_RIGHT:		n = lt_vt_key(&vt, VTK_RIGHT, b); break;
	case KEY_LEFT:		n = lt_vt_key(&vt, VTK_LEFT, b); break;
	case KEY_HOME:		n = lt_vt_key(&vt, VTK_HOME, b); break;
	case KEY_END:		n = lt_vt_key(&vt, VTK_END, b); break;
	case KEY_INS:		n = lt_vt_key(&vt, VTK_INS, b); break;
	case KEY_DEL:		n = lt_vt_key(&vt, VTK_DEL, b); break;
	case KEY_PGUP:		n = lt_vt_key(&vt, VTK_PGUP, b); break;
	case KEY_PGDN:		n = lt_vt_key(&vt, VTK_PGDN, b); break;
	default:
		if ( ctrl && wm_key_cmd(m->code) >= KEY_A && wm_key_cmd(m->code) <= KEY_Z ) {
			b[n++] = (UB)( wm_key_cmd(m->code) - KEY_A + 1 );	/* ^A .. ^Z of the letter typed: ^C stops what runs */
			break;
		}
		if ( ime_key(m->code, m->mods, m->imode) ) {
			lt_vt_wind(&vt, -vt.back);	/* its letters come through con_insert */
			return;
		}
		b[0] = wm_key_char(m->code, m->mods);
		if ( !ctrl && b[0] >= 0x20 && b[0] < 0x7F ) n = 1;
		break;
	}
	if ( n > 0 ) vt_typed(b, n);
}

/* A program by its name, run */
LOCAL void run_prog( INT argc, UB **argv )
{
	TS_UUID	prog;
	UB	*pname = NULL;
	ER	er = box_find_prog(argv[0], &prog, &pname);

	if ( er == E_NOEXS ) {
		say_u(argv[0]);
		say(": そういう命令もプログラムもありません(help で一覧)\n");
		return;
	}
	if ( er < E_OK ) {
		return;				/* why was said */
	}
	start_job(&prog, pname, argc, argv);
}

LOCAL void run( void )
{
	UB		*line, *store, **argv, *h;
	INT		k, argc, len = ninput, amax, smax;

	cm_line_reset();		/* a new line: what the one before took is given back */
	input[ninput] = 0;
	say_u(box_here_name());
	say(PROMPT_END);
	tm_putstring(input);
	say("\n");
	if ( ninput > 0 ) {
		/* the line kept whole; without the memory for it, the lines before stay as they were */
		h = cm_hold(input);
		if ( h != NULL ) {
			if ( nhist == HIST_MAX ) {
				cm_let_go(hist[0]);
				for ( k = 0; k < HIST_MAX - 1; k++ ) hist[k] = hist[k + 1];
				nhist--;
			}
			hist[nhist++] = h;
		}
	}
	hat = nhist;
	/* the line, its words and where they are kept, in the line's memory: as long and as many as the line has */
	amax = len / 2 + 2;
	smax = 3 * len + 8;
	line = cm_dup(input);
	store = (UB *)cm_take((SZ)smax);
	argv = (UB **)cm_take((SZ)sizeof(UB *) * amax);
	ninput = 0;
	input[0] = 0;
	term.back = 0;
	if ( line == NULL || store == NULL || argv == NULL ) {
		cm_no_memory();
		return;
	}

	con_fold(line);
	argc = words(line, argv, amax, store, smax);
	if ( argc == 0 ) {
		return;
	}
	if ( lt_same(argv[0], "help") ) {
		cmd_help();
	} else if ( lt_same(argv[0], "clear") ) {
		lt_clear(&term);
	} else if ( lt_same(argv[0], "echo") ) {
		UB	*c = line;

		while ( *c == ' ' ) c++;
		c += 4;
		while ( *c == ' ' ) c++;
		tm_putstring(c);
		say("\n");
	} else if ( lt_same(argv[0], "date") ) {
		cmd_date();
	} else if ( lt_same(argv[0], "uptime") ) {
		cmd_uptime();
	} else if ( lt_same(argv[0], "ps") ) {
		cmd_ps();
	} else if ( lt_same(argv[0], "dev") ) {
		list_names(OB_T_DEVICE, "デバイスはありません\n");
	} else if ( lt_same(argv[0], "pwd") ) {
		cmd_pwd();
	} else if ( lt_same(argv[0], "ls") ) {
		cmd_ls(argc, argv);
	} else if ( lt_same(argv[0], "cd") ) {
		cmd_cd(argc, argv);
	} else {
		run_prog(argc, argv);
	}
}

/* ---------------------------------------------------------------- completion */

/* Tab: the last word of the line completed from the names of the links of the place */
LOCAL void complete( void )
{
	UB		*pre, *common = NULL, *b;
	INT		ws = 0, i, n, k;
	BOOL		first = TRUE, quote = FALSE;

	cm_line_reset();
	input[ninput] = 0;
	for ( i = 0; i < ninput; i++ ) {
		if ( input[i] == '\\' && i + 1 < ninput ) {
			i++;
		} else if ( input[i] == '"' ) {
			quote = (BOOL)!quote;
		} else if ( input[i] == ' ' && !quote ) {
			for ( k = ws; k < i && input[k] == ' '; k++ ) ;
			if ( k < i ) first = FALSE;
			ws = i + 1;
		}
	}
	if ( quote ) return;
	/* the last word, as long as it is, in the line's memory */
	pre = cm_dup(input + ws);
	if ( pre == NULL ) {
		cm_no_memory();
		return;
	}
	con_fold(pre);
	n = box_complete(pre, first, &common, TRUE);
	if ( n <= 0 || common == NULL ) return;

	/* the line takes what was found only when it says more than was typed */
	b = cm_dup(common);
	if ( b == NULL ) {
		cm_no_memory();
		return;
	}
	con_fold(b);
	for ( i = 0; pre[i] != 0 && pre[i] == b[i]; i++ ) ;
	if ( pre[i] != 0 ) return;
	ninput = ws;
	con_insert(common, (INT)strlen((CONST char *)common));
}

/* ---------------------------------------------------------------- 全画面表示 */

/*
 * The window made the size of the screen above the message line, or put
 * back where it stood: the desktop keeps the place, as for a double press
 * on the window's corner, and says which it did (DT_F_FULL). With ask
 * set, nothing is changed and only the state is told. The request and
 * its answer are in static room, for the console keeps no heap. The
 * window's redraw event that follows the new size is read by the loop.
 * TRUE when the desktop answered, *p_full whether the window is full now.
 */
LOCAL BOOL full_ask( BOOL ask, BOOL *p_full )
{
	static T_DTREQ	rq;
	static UB	msg[sizeof(T_DTANS) + 256];
	TS_UUID		d, reply;
	T_OBCRE		c;
	SZ		asz = 0;
	ID		k, ka;
	BOOL		ok = FALSE;
	ER		er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return FALSE;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) return FALSE;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	if ( ka <= 0 ) {
		(void)ob_del_obj(&reply);
		return FALSE;
	}
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_FULL;
	rq.seq = 1;
	rq.reply = reply;
	rq.win = win.win;
	rq.flags = ask ? DT_F_ASK : 0;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	if ( er >= E_OK ) {
		er = ob_rea_tmo(ka, 0, 0, msg, sizeof(msg), &asz, ask ? 1000 : 5000);
		if ( er >= E_OK && asz >= sizeof(T_DTANS) && ((T_DTANS *)msg)->er >= E_OK ) {
			*p_full = (BOOL)( ( ((T_DTANS *)msg)->flags & DT_F_FULL ) != 0 );
			ok = TRUE;
		}
	}
	ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return ok;
}

LOCAL void fullscreen( void )
{
	BOOL	full;

	if ( full_ask(FALSE, &full) ) {
		vtfull = TRUE;
	}
}

/* ---------------------------------------------------------------- the tray */

/* A stretch of what the window shows: the program's screen, or the lines */
LOCAL BOOL taken( void )
{
	return vtmode ? vt.sel : term.sel;
}

/* トレーへ複写: the stretch into the tray; taken, it is shown no longer */
LOCAL void copy( void )
{
	if ( vtmode ) {
		if ( lt_vt_copy(&vt) >= E_OK ) lt_vt_sel_clear(&vt);
	} else if ( lt_copy(&term) >= E_OK ) {
		lt_sel_clear(&term);
	}
}

/* A piece of what is pasted, to the program: what it writes back read meanwhile, so that neither waits */
LOCAL void put_pty( void *arg, CONST UB *s, INT n )
{
	vt_typed(s, n);
	(void)vt_pump();
}

LOCAL void put_line( void *arg, CONST UB *s, INT n )
{
	con_insert(s, n);
}

/* Whether トレーから複写 has somewhere to go: the program on the pty, or the line typed */
LOCAL BOOL may_paste( void )
{
	return (BOOL)( ( vtmode || !job_running() ) && lt_tray_text_in() );
}

/* トレーから複写: the tray's text to the program on the pty, or into the line typed */
LOCAL void paste( void )
{
	if ( vtmode ) {
		(void)lt_vt_paste_tray(&vt, put_pty, NULL);
	} else if ( !job_running() ) {
		(void)lt_paste_line(put_line, NULL);
		term.back = 0;
	}
}

/* 〈開く〉: the address at x, y, or in the stretch */
LOCAL void open_link( INT x, INT y )
{
	if ( vtmode ) (void)lt_vt_open_at(&vt, x, y);
	else (void)lt_open_at(&term, x, y);
}

LOCAL BOOL can_open( INT x, INT y )
{
	if ( taken() ) return TRUE;
	return (BOOL)( ( vtmode ? lt_vt_link_xy(&vt, x, y, NULL, 0) : lt_link_xy(&term, x, y, NULL, 0) ) > 0 );
}

/* ---------------------------------------------------------------- input */

LOCAL void key( CONST T_OBNTM *m, BOOL *p_done )
{
	BOOL	ctrl = (BOOL)( ( m->mods & MOD_CTRL ) != 0 );
	BOOL	shift = (BOOL)( ( m->mods & MOD_SHIFT ) != 0 );
	UB	ch;

	if ( ctrl && wm_key_cmd(m->code) == KEY_E ) {
		*p_done = TRUE;			/* 閉じる, the window menu's letter */
		return;
	}
	if ( ctrl && wm_key_cmd(m->code) == KEY_L ) {
		fullscreen();			/* 全画面表示, the window menu's letter */
		return;
	}
	if ( ( m->code == KEY_PGUP || m->code == KEY_PGDN ) && shift && !( vtmode && vt.alt ) ) {
		/* the record wound back or on: a screen's height but a row on the program's screen */
		if ( vtmode ) lt_vt_wind(&vt, ( m->code == KEY_PGUP ) ? vt.rows - 1 : -( vt.rows - 1 ));
		else lt_wind(&term, ( m->code == KEY_PGUP ) ? 10 : -10);
		return;
	}
	/* トレーへ複写 and トレーから複写, the keys of 〈編集〉; Ctrl+C with nothing taken is as it was */
	if ( ctrl && wm_key_cmd(m->code) == KEY_C && taken() ) {
		copy();
		return;
	}
	if ( ctrl && wm_key_cmd(m->code) == KEY_V ) {
		paste();
		return;
	}
	if ( vtmode ) {
		vt_key(m);
		return;
	}
	if ( job_running() ) {
		/* the program has no input: the keys only stop it */
		if ( ( ctrl && m->code == KEY_C ) || m->code == KEY_ESC ) job_stop();
		return;
	}
	if ( ime_key(m->code, m->mods, m->imode) ) {
		term.back = 0;
		return;
	}
	switch ( m->code ) {
	case KEY_ENTER:
	case KEY_KPENTER:
		run();
		break;
	case KEY_BS:
		while ( ninput > 0 && ( input[--ninput] & 0xC0 ) == 0x80 ) ;
		input[ninput] = 0;
		break;
	case KEY_ESC:
		ninput = 0;
		input[0] = 0;
		break;
	case KEY_TAB:
		complete();
		break;
	case KEY_UP:
	case KEY_DOWN:
		if ( nhist == 0 ) break;
		hat += ( m->code == KEY_UP ) ? -1 : 1;
		if ( hat < 0 ) hat = 0;
		if ( hat >= nhist ) {
			hat = nhist;
			ninput = 0;
			input[0] = 0;
		} else {
			ninput = 0;
			input[0] = 0;
			con_insert(hist[hat], (INT)strlen((CONST char *)hist[hat]));
		}
		break;
	default:
		if ( ctrl && m->code == KEY_C ) {
			ninput = 0;
			input[0] = 0;
			break;
		}
		ch = wm_key_char(m->code, m->mods);
		if ( !ctrl && ch >= 0x20 && ch < 0x7F ) {
			con_insert(&ch, 1);
		}
		break;
	}
}

LOCAL BOOL is_code( CONST T_MNSEL *sel, CONST char *code )
{
	INT	i;

	for ( i = 0; code[i] != 0; i++ ) {
		if ( sel->code[i] != (UB)code[i] ) return FALSE;
	}
	return (BOOL)( sel->code[i] == 0 );
}

/* The second button: the menu, and what was chosen in it */
LOCAL void menu( CONST T_OBNTM *m, BOOL *p_done )
{
	TS_UUID	def;
	T_MNSEL	sel;
	ID	mid;

	if ( lt_uuid(SYSDEF_MENU_CONSOLE, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) {
		return;
	}
	(void)mn_chg_atr(mid, NULL, "follow", follow ? MN_TICK : 0);
	(void)mn_chg_atr(mid, NULL, "copy", taken() ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "paste", may_paste() ? 0 : MN_GREY);
	(void)mn_chg_atr(mid, NULL, "openlink", can_open(m->x, m->y) ? 0 : MN_GREY);
	lt_tray_menu(mid);
	{
		BOOL	full = FALSE;

		(void)full_ask(TRUE, &full);
		(void)mn_chg_atr(mid, NULL, "fullscreen", full ? MN_TICK : 0);
	}
	if ( mn_pop_men(mid, win.kw, m->x, m->y, m->when, &sel) >= E_OK ) {
		if ( is_code(&sel, "close") ) {
			*p_done = TRUE;
		} else if ( lt_tray_cmd(&sel) ) {
			/* 〈トレー〉: the level in hand chosen, or the tray emptied */
		} else if ( is_code(&sel, "copy") ) {
			copy();
		} else if ( is_code(&sel, "paste") ) {
			paste();
		} else if ( is_code(&sel, "openlink") ) {
			open_link(m->x, m->y);
		} else if ( is_code(&sel, "clear") ) {
			lt_clear(&term);
		} else if ( is_code(&sel, "history") ) {
			lt_clear(&term);
			logpos = 0;
			(void)take_log();
		} else if ( is_code(&sel, "fullscreen") ) {
			fullscreen();
		} else if ( is_code(&sel, "follow") ) {
			follow = (BOOL)!follow;
			if ( follow ) term.back = 0;
		}
	}
	(void)mn_del_men(mid);
}

/* The program whose object the console was started with, run as if its name had been typed */
LOCAL void run_given( void )
{
	TS_UUID	u;
	UB	*pname = NULL;
	UB	*argv[1];

	cm_line_reset();
	if ( ts_get_arg(&u, sizeof(u)) != (SZ)sizeof(u) || box_prog_named(&u, &pname) < E_OK ) {
		return;
	}
	say_u(box_here_name());
	say(PROMPT_END);
	say_u(pname);
	say("\n");
	argv[0] = pname;
	start_job(&u, pname, 1, argv);
}

int main( void )
{
	T_OBNTM	m;
	SZ	asz = 0;
	BOOL	done = FALSE, again;
	INT	k;
	ID	klog = 0;

	lt_clear(&term);
	vt.on_clip = lt_clip_osc52;		/* kept by lt_vt_init */
	if ( !input_room(0) ) {
		DLOG(APP, (CONST UB *)"console: no memory for the line\n");
		return 1;
	}
	box_init();
	if ( lt_open(&win, "コンソール", win_json) < E_OK ) {
		DLOG(APP, (CONST UB *)"console: no window\n");
		return 1;
	}
	job_port(win.port);
	/* what goes to the console told as it comes (OB_SYS_LOG), once the log has been read to its end */
	{
		TS_UUID	u;
		T_OBNTF	req;

		if ( lt_uuid(SYSDEF_SYSTEM, &u) >= E_OK && ( klog = ob_opn_obj(&u, OB_OP_ATRRD) ) > 0 ) {
			memset(&req, 0, sizeof(req));
			req.events = OB_E_CHANGE;
			(void)ob_ntf_evt(klog, OB_SYS_LOG, &req, win.port);
		}
	}
	(void)take_log();
	run_given();
	redraw();

	while ( !done ) {
		again = FALSE;
		/* asleep until the window, the log, the program's output or its end has something */
		for ( TMO tmo = vt_more ? TMO_POL : TMO_FEVR;
		      !done && ob_rea_tmo(win.port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK; tmo = TMO_POL ) {
			switch ( m.event ) {
			case OB_E_CLOSE:
			case OB_E_DELETE:
				done = TRUE;
				break;
			case OB_E_PRESS:
				if ( m.recno == OB_WR_CAND ) {
					ime_pick((INT)m.code);	/* a name on the list of candidates */
				} else if ( m.code == 1 ) {
					menu(&m, &done);
				} else {
					ime_press();
					if ( vtmode ) {
						(void)lt_vt_pointer(&vt, &m, vt_report, NULL);
					} else {
						(void)lt_pointer(&term, &m);
						(void)lt_select(&term, &m);
					}
				}
				again = TRUE;
				break;
			case OB_E_MOVE:
			case OB_E_RELEASE:
				if ( vtmode ? lt_vt_pointer(&vt, &m, vt_report, NULL) : lt_select(&term, &m) ) again = TRUE;
				break;
			case OB_E_WHEEL:
			case OB_E_SCROLL:
				if ( vtmode ? lt_vt_pointer(&vt, &m, vt_report, NULL) : lt_pointer(&term, &m) ) again = TRUE;
				break;
			case OB_E_KEY:
				key(&m, &done);
				again = TRUE;
				break;
			case OB_E_REDRAW:
				if ( vtmode ) vt_fit();
				again = TRUE;
				break;
			default:
				break;
			}
		}
		if ( done ) {
			break;
		}
		if ( vtmode && vt_pump() ) {
			again = TRUE;
		}
		if ( job_poll() ) {
			if ( vtmode ) vt_end();
			again = TRUE;
		}
		if ( take_log() || again ) {
			redraw();
		}
	}
	if ( klog > 0 ) ob_cls_obj(klog);

	/* a program still running ends with the window */
	job_stop();
	for ( k = 0; k < 50 && job_running(); k++ ) {
		(void)job_poll();
		tk_dly_tsk(TICK_MS);
	}
	ime_end();
	lt_close(&win);
	return 0;
}
