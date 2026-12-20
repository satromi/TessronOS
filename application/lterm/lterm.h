/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lterm.h
 *	Lines of text and a terminal in a window of a program's own: what
 *	コンソール, シリアル通信 and the terminal of コード編集 are drawn
 *	with (design 16.5.19). lterm.c is the window of lines, lt_vt.c the
 *	xterm-like screen, lt_ime.c the かな漢字変換 of what is typed, and
 *	lt_pty.c a program run on a pty; lt_pty.c calls the POSIX layer, so
 *	only the programs that link it (コンソール, コード編集) take it in.
 *	lt_clip.c is what the pointer and the tray do with what is shown:
 *	a stretch taken, copied to the tray, the tray's text pasted, an
 *	address under the pointer opened in the browser.
 *
 *	The lines are kept in a ring, the oldest going when it is full; the
 *	bytes a terminal is sent are put in as a terminal takes them. A line
 *	longer than the window is wide goes on over as many rows as it takes,
 *	and the view is counted in those rows: the last of them, unless it
 *	has been wound back with the keys, the wheel or the scroll bar down
 *	the window's right side. The window, its channel and the notices are
 *	here too, since the programs have them the same way.
 */

#ifndef __LTERM_H__
#define __LTERM_H__

#include <tk/typedef.h>
#include <ts/uapp.h>
#include <ts/mn.h>

extern unsigned long strlen( const char *s );
IMPORT ER ts_get_mono( UD *p_ns );

#define LT_LINES	300		/* lines kept */
#define LT_COLS		1024		/* bytes of one line */
#define LT_PX		14		/* the letters' size */
#define LT_LH		18		/* one row to the next */
#define LT_PAD		4
#define LT_WHEEL	3		/* rows a notch of the wheel winds */

typedef struct {
	UB	line[LT_LINES][LT_COLS];
	INT	len[LT_LINES];
	INT	first;			/* the oldest line in the ring */
	INT	n;			/* lines in use; the last is being written */
	BOOL	cr;			/* a CR came: the line starts again */
	INT	esc;			/* in an escape sequence */
	INT	back;			/* rows the view is wound back from the foot */

	/* the rows each line takes, for the width they were counted at */
	INT	rows[LT_LINES];		/* 0: not counted since it changed */
	INT	wrap_w;

	/* what the last drawing showed: the scroll bar works from it */
	INT	total;			/* rows there are */
	INT	shown;			/* rows the window shows */
	T_DPRECT bar;			/* the bar, in the work area */
	INT	grab;			/* the knob held: where it was taken, -1 not */

	/* where the tail ended (the caret), -1 when it was not in the view */
	INT	tail_x, tail_y;
	BOOL	hold;			/* TRUE: lt_draw leaves showing it to the caller */

	/*
	 * A stretch of the lines taken with the pointer, shown turned over:
	 * from a byte of a line to a byte of a line, the lines counted from
	 * the oldest kept (they move down as the oldest go)
	 */
	BOOL	sel;
	INT	sa_l, sa_b;		/* where it was pressed */
	INT	sb_l, sb_b;		/* where it runs to */
	INT	view_first;		/* the first row the last drawing showed */
	BOOL	held;			/* the first button held since a press on the lines */
	BOOL	moved;			/* and moved off where it was pressed */
} LTERM;

/* The window of the program and where what happens to it arrives */
typedef struct {
	TS_UUID	win, ch;
	ID	kw;			/* the window's key */
	ID	port;			/* the channel's */
	INT	gid;
} LTWIN;

IMPORT void lt_clear( LTERM *t );
IMPORT void lt_put( LTERM *t, CONST UB *s, INT n );
IMPORT void lt_puts( LTERM *t, CONST char *s );
IMPORT void lt_putn( LTERM *t, D v );

/* Drawn: the lines, then `tail` (a prompt and what is typed, or NULL) with the caret */
IMPORT void lt_draw( LTERM *t, LTWIN *w, CONST UB *tail, BOOL caret );
IMPORT void lt_wind( LTERM *t, INT rows );	/* + back, - forward */

/*
 * A press, a move or a let go of the first button, or a wheel: what the
 * scroll bar and the wheel do. Answers TRUE when it was theirs and the
 * view changed or may have.
 */
IMPORT BOOL lt_pointer( LTERM *t, CONST T_OBNTM *m );

/*
 * The place in the lines under x, y of the work area, as the last drawing
 * laid them out: the line and the byte a letter starts at (or the line's
 * end). FALSE when there are no lines.
 */
IMPORT BOOL lt_hit( LTERM *t, INT x, INT y, INT *p_line, INT *p_byte );
IMPORT void lt_sel_set( LTERM *t, INT al, INT ab, INT bl, INT bb );	/* the stretch, ends in either order */
IMPORT void lt_sel_clear( LTERM *t );
/* The stretch's text, the lines parted by '\n': its length; with out NULL, the most it can be */
IMPORT INT  lt_sel_text( LTERM *t, UB *out, INT max );
IMPORT CONST UB *lt_line_of( LTERM *t, INT line, INT *p_len );	/* a line, counted from the oldest; NULL none */

IMPORT ER   lt_open( LTWIN *w, CONST char *name, CONST char *json );
IMPORT void lt_close( LTWIN *w );

/* Text helpers: a number into a buffer; answers the length */
IMPORT INT  lt_num( UB *out, D v );
IMPORT BOOL lt_same( CONST UB *a, CONST char *b );
IMPORT ER   lt_uuid( CONST char *s, TS_UUID *u );	/* "xxxxxxxx-xxxx-..." */

/*
 * Letters in the face of the window's text (lterm.c), LT_PX tall and xpx
 * wide (0: as wide as tall): drawn on the baseline at (x, y) when gid is
 * not negative, else measured; answers how far the pen went. lt_face is
 * the face, -1 none (the system's face through dp_text, which cannot be
 * narrowed).
 */
IMPORT ID   lt_face( void );
IMPORT INT  lt_letters( INT gid, INT x, INT y, CONST UB *s, UW ink, INT xpx );

/* ---------------------------------------------------------------- lt_vt.c */

/*
 * The screen of a terminal (lt_vt.c): what a POSIX program on a pseudo
 * terminal writes, its cursor addressed, in cells of the width of a
 * half-width letter. What it takes is what xterm takes of the programs
 * that run full screen -- the sequences of the ANSI standard and of the
 * VT100 and VT220, 256 colours and colours of 24 bits, a second screen,
 * the modes of the mouse, of focus, of pasting and of output held
 * until it is whole -- so that it serves as the terminal xterm-256color
 * and as tessron, the console's own. The lines that go off the top of
 * its first screen, while the scrolling region is the whole screen, go
 * into its history (VTHIST) and into an LTERM when it was given one.
 *
 * The history is shown above the screen when the view is wound back
 * (lt_vt_wind, the wheel, the window's scroll bar): the rows of its
 * lines laid out again at the screen's width, the rows of the screen
 * under them. Output that comes meanwhile does not move what is shown;
 * the caller winds the view to the foot when a key is typed. The rows
 * are counted from the first row of the screen: 0 .. rows - 1 the
 * screen, -1 the last row of the history, up to minus the history's
 * rows. The selection is in those rows, so that it may take in the
 * history.
 *
 * The history is kept as the cells were, letters, their widths, their
 * colours and attributes, a line of rows that went on from one another
 * as one line. Its room is one reservation whose pages are made as it
 * fills (lt_hist_budget bytes: a part of the memory there is), the
 * oldest lines given up when it is full. The second screen has none:
 * what a program that takes the whole screen scrolls is not kept.
 *
 * The screen is as large as the window holds: its cells, both screens'
 * of them, its tab stops and its rows to draw are in pages made for the
 * size asked (VTROOM), made again larger when the window grows, what
 * they held kept. When there is no memory for the larger size the
 * screen stays the size it had, and lt_vt_fit says that size, so the
 * size the program on the pty is told is always the screen's.
 *
 * The parameters of a sequence are held in the screen up to
 * VT_PAR_FIRST; a sequence with more takes pages for twice as many,
 * as often as it needs to. Without memory for them the ones past the
 * room there is run into the last, as a terminal with a fixed table
 * of parameters takes them.
 *
 * An LTVT is all zero before its first lt_vt_init (a static one is);
 * lt_vt_init again, and the reset a program asks for (ESC c), keep the
 * pages it has and the colours of the window (lt_vt_colours). lt_vt_free
 * gives the pages back.
 */
#define VT_PAR_FIRST	16
#define VT_OSC_MAX	256		/* bytes of an OSC string kept in the screen; more go into pages */
#define VT_STR_MAX	( 1024 * 1024 )	/* bytes of an OSC string kept at most; a longer one is passed over */
#define VT_TITLE_MAX	128
#define VT_LINKS	63		/* addresses of OSC 8 kept, the oldest given up for a new one */
#define VT_LINK_MAX	2048		/* bytes of one, with its nought */

/*
 * A cell's colour: the kind in the top byte, the window's own (VC_DEFAULT),
 * one of the 256 of the table, or red, green and blue of 8 bits each
 */
#define VC_DEFAULT	0x00000000U
#define VC_INDEX	0x01000000U
#define VC_RGB		0x02000000U
#define VC_KIND(c)	( (c) & 0xFF000000U )
#define VC_IDX(i)	( VC_INDEX | (UW)( (i) & 0xFF ) )

/*
 * A cell's pad: at column 0, VP_CONT says the row goes on from the row
 * above (the line was longer than the screen is wide); in any column, the
 * OSC 8 address the letter was written under (1 .. VT_LINKS, 0 none)
 */
#define VP_CONT		0x80
#define VP_LINK		0x3F

/* A cell's attributes */
#define A_BOLD		0x01
#define A_UNDER		0x02
#define A_REV		0x04
#define A_DIM		0x08
#define A_ITALIC	0x10
#define A_INVIS		0x20
#define A_STRIKE	0x40
#define A_OVER		0x80

typedef struct {
	UB	ch[44];			/* the letter, UTF-8, with the marks put on it and the
					   emoji a zero width joiner joins to it */
	UB	n;			/* bytes of it; 0 the right half of a wide letter */
	UB	w;			/* cells it takes: 1, 2, or 0 for that right half */
	UB	attr;
	UB	pad;			/* VP_* */
	UW	fg, bg;			/* VC_* */
} VTCELL;

/* What the screen's pages hold, and what they have room for */
typedef struct {
	void	*mem;			/* the pages of the cells, the stops and the rows to draw */
	SZ	size;
	INT	rows, cols;		/* the room: a row of the cells is `cols` long */
	VTCELL	*scr[2];		/* the first screen and the second, rows by cols */
	VTCELL	*hrow[2];		/* rows of the history laid out to be read: cols each */
	UB	*tabs;			/* cols of them */
	BOOL	*dirty;			/* rows of them: the rows to draw again */
	INT	*par;			/* the parameters, when more than VT_PAR_FIRST came */
	SZ	parsize;
	UB	*str;			/* an OSC string longer than VT_OSC_MAX */
	SZ	strsize;
	UB	*links;			/* the OSC 8 addresses, VT_LINKS of VT_LINK_MAX bytes */
	SZ	linksize;
} VTROOM;

/* A line of the history: where its bytes are, and the rows it takes at the history's width */
typedef struct {
	UD	off;			/* its first byte, counted from the history's start */
	INT	len;
	INT	rows;			/* 0: not counted at this width */
} VTHLINE;

/*
 * The history: the bytes of the lines in a ring, and the lines in a
 * ring of their own, both in one reservation of pages made as they are
 * touched. Bytes t0 .. t1 and lines l0 .. l1 are held, counted from
 * the start, each ring indexed by the count modulo its size.
 */
typedef struct {
	void	*mem;
	SZ	size;
	BOOL	none;			/* no room could be had: nothing is kept */
	UB	*text;
	SZ	tcap;
	VTHLINE	*line;
	INT	lcap;
	UD	t0, t1;
	UD	l0, l1;
	BOOL	open;			/* the last line goes on: the next row to come is a part of it */
	INT	width;			/* the columns its rows are counted at, 0 none yet */
	INT	total;			/* the rows there are at that width */
	INT	endcol;			/* the column the last line's letters end at, at that width */
	UD	grown;			/* rows that have been added at the foot, ever */
	BOOL	c_ok;			/* a line looked up last and the row it starts at, from the oldest */
	UD	c_line;
	INT	c_row;
	BOOL	d_ok;			/* a row of a line laid out last: where its letters begin, and their look */
	UD	d_line, d_at;
	INT	d_seg;
	UB	d_attr;
	UW	d_fg, d_bg;
} VTHIST;

/* The mouse's modes a program asks for (DEC private 1000, 1002, 1003) */
#define VT_MOUSE_OFF	0
#define VT_MOUSE_PRESS	1000		/* presses, releases and the wheel */
#define VT_MOUSE_DRAG	1002		/* and moves with a button down */
#define VT_MOUSE_ANY	1003		/* and every move */

typedef struct {
	INT	rows, cols;
	VTROOM	room;
	INT	alt;			/* the second is shown */
	INT	cx, cy;			/* the cursor */
	BOOL	wrapnext;		/* the last column written: the next letter goes on a new line */
	INT	top, bot;		/* the scrolling region */
	INT	scx, scy;		/* the cursor kept by ESC 7 */
	UB	sattr;
	UW	sfg, sbg;
	BOOL	sorigin;
	UB	attr;
	UW	fg, bg;			/* what a letter is written with */
	BOOL	insert, appkeys, show_cursor, autowrap, origin;
	UB	gset[2];		/* G0 and G1: 'B' as they are, '0' the DEC lines */
	INT	gl;			/* which of them is in use (SI 0, SO 1) */

	/* the modes a program sets that the caller acts on */
	INT	mouse;			/* VT_MOUSE_* */
	BOOL	mouse_sgr;		/* reported as SGR does it (1006) */
	BOOL	focus;			/* focus in and out told (1004) */
	BOOL	paste;			/* what is pasted bracketed (2004) */
	BOOL	sync;			/* output held until it is whole (2026) */
	UD	sync_at;		/* when it began, ns */
	INT	cursor_shape;		/* DECSCUSR: 0..2 a block, 3..4 a line under, 5..6 a bar */

	/* parsing */
	INT	state;			/* VTS_* in lt_vt.c */
	INT	par0[VT_PAR_FIRST];
	INT	*par;			/* par0, or room.par */
	INT	parcap;
	INT	npar;
	BOOL	priv;			/* the sequence had a prefix */
	UB	pfx;			/* '?', '>', '=', '<' or 0 */
	UB	imd;			/* its last intermediate byte, 0 none */
	UB	osc0[VT_OSC_MAX];
	UB	*osc;			/* an OSC string, or the head of a DCS: osc0, or room.str */
	INT	osccap;
	INT	nosc;
	BOOL	osc_long;
	UB	utf[6];			/* a letter of several bytes coming */
	INT	un, uneed;
	UW	ucp;
	UB	last[6];		/* the last letter put, for REP */
	INT	nlast;
	UW	lastcp;

	UB	reply[256];		/* answers to the program, for the caller to send */
	INT	nreply;
	UB	title[VT_TITLE_MAX];	/* what the program named the window (OSC 0, 2), UTF-8 */
	BOOL	titled;			/* set when it changes; the caller takes it back */

	UW	ink, ground;		/* the window's own colours */
	BOOL	coloured;		/* lt_vt_colours set them */
	INT	drawn_cy;
	INT	cw;			/* pixels of a cell */
	INT	mono;			/* 1 the letters of ASCII are each a cell wide, 0 not, -1 not measured */
	INT	back;			/* rows the view is wound back into the history, 0 at the foot */
	INT	drawn_back;		/* what the last drawing showed */
	INT	bar_hi, bar_clo;	/* what the scroll bar was last told, bar_hi -1 nothing yet */
	INT	bar_rows;
	VTHIST	hist;
	BOOL	hdirty;			/* the rows of the history shown to be drawn again */
	INT	mdown;			/* the button reported pressed to the program, + 1; 0 none */
	INT	wide, high;		/* the work area as lt_vt_fit last read it; 0 not read */
	INT	caret_x, caret_y;	/* where the cursor was drawn, for the converter's letters */
	LTERM	*log;

	/* rows that go on from the row above, as they are written */
	BOOL	cont;			/* the next letter at column 0 starts a row that goes on */
	BOOL	fullrow;		/* a CR came with the last column written */

	/* OSC 8: the address the letters are written under, and the next place for one */
	INT	link;
	INT	linknext;

	/*
	 * The selection: the cells from one to another, both taken, as the
	 * pointer pressed and moved (lt_vt_sel); its rows move with the
	 * screen's when it scrolls
	 */
	BOOL	sel;
	INT	sa_r, sa_c, sb_r, sb_c;
	BOOL	held;			/* the first button held since a press on the screen */
	BOOL	moved;			/* and moved off the cell it was pressed on */

	/* OSC 52: what a program puts in the clipboard, handed on as it comes (NULL: not taken) */
	void	(*on_clip)( void *arg, CONST UB *s, INT n );
	void	*clip_arg;
} LTVT;

/* The keys a terminal sends sequences for */
#define VTK_UP		1
#define VTK_DOWN	2
#define VTK_RIGHT	3
#define VTK_LEFT	4
#define VTK_HOME	5
#define VTK_END		6
#define VTK_INS		7
#define VTK_DEL		8
#define VTK_PGUP	9
#define VTK_PGDN	10
#define VTK_BTAB	11
#define VTK_F1		12		/* VTK_F1 + n - 1 is Fn, up to F12 */
#define VTK_F12		23

/* Modifiers of a key or of the mouse (lt_vt_key_mod, lt_vt_mouse) */
#define VTM_SHIFT	0x01
#define VTM_ALT		0x02
#define VTM_CTRL	0x04

/* What the mouse did (lt_vt_mouse) */
#define VTP_PRESS	1
#define VTP_RELEASE	2
#define VTP_MOVE	3
#define VTP_WHEEL_UP	4
#define VTP_WHEEL_DOWN	5

IMPORT void lt_vt_init( LTVT *v, LTERM *log, INT rows, INT cols );
IMPORT void lt_vt_free( LTVT *v );	/* the pages of the screen given back */
IMPORT void lt_vt_resize( LTVT *v, INT rows, INT cols );
IMPORT void lt_vt_put( LTVT *v, CONST UB *s, INT n );
IMPORT INT  lt_vt_reply( LTVT *v, UB *out, INT max );	/* answers waiting; their length */
IMPORT INT  lt_vt_key( LTVT *v, INT key, UB *out );	/* the bytes of a key (VTK_*) */
/* The same with modifiers (VTM_*), as xterm sends them; out has room for 16 */
IMPORT INT  lt_vt_key_mod( LTVT *v, INT key, UINT mods, UB *out );
/*
 * The bytes reporting what the mouse did (VTP_*) with button 0 (the first),
 * 1 or 2, at the cell col, row, when the program asked for it (0 when it
 * did not, or not for that). `held` says a button is down, for a move.
 * out has room for 32.
 */
IMPORT INT  lt_vt_mouse( LTVT *v, INT what, INT button, UINT mods, INT col, INT row, BOOL held, UB *out );
IMPORT INT  lt_vt_focus( LTVT *v, BOOL in, UB *out );	/* focus in or out told, when asked for (4 bytes) */
/*
 * The marks round what is pasted (2004), when the program asked for them:
 * the start's or the end's bytes in out (room for 8), 0 none. What is
 * pasted between is to have its ESC bytes taken out (lt_vt_paste_clean),
 * so that it cannot end the paste itself.
 */
IMPORT INT  lt_vt_paste( LTVT *v, BOOL start, UB *out );
IMPORT INT  lt_vt_paste_clean( UB *s, INT n );		/* ESC taken out in place; the length left */
IMPORT void lt_vt_colours( LTVT *v, UW ink, UW ground );	/* the window's own colours */
IMPORT UW   lt_vt_rgb( LTVT *v, UW c, BOOL fore );	/* a cell's colour as 0x00RRGGBB */
IMPORT INT  lt_vt_holding( LTVT *v );	/* ms the output is still held (2026), 0 not held */
IMPORT INT  lt_cp_width( UW cp );	/* cells a code point takes: 0, 1 or 2 */
IMPORT BOOL lt_cp_vs16_wide( UW cp );	/* a letter of one cell that U+FE0F after it makes two */
IMPORT BOOL lt_cp_keycap( UW cp );	/* a letter that U+20E3 after it makes two cells */
IMPORT BOOL lt_cp_joins( UW cp );	/* an emoji a zero width joiner may join to the one before */
/*
 * The letter at s, with all that goes on it (its marks, variation
 * selectors, skin tones and tags, the emoji zero width joiners join to
 * it, the second of a pair of regional indicators): the cells it takes,
 * 0 to 2, and its bytes in *p_len; n the bytes there are at s
 */
IMPORT INT  lt_seq_width( CONST UB *s, INT n, INT *p_len );
IMPORT void lt_vt_fit( LTVT *v, LTWIN *w, INT *p_rows, INT *p_cols );	/* rows and columns the window holds, room made */
IMPORT void lt_vt_draw( LTVT *v, LTWIN *w, BOOL caret, BOOL all );	/* the rows changed, or all */
IMPORT void lt_vt_flush( LTVT *v );	/* what the first screen shows, into the record of lines */

/* The history (VTHIST): its rows at the screen's width, and the view wound back into it */
IMPORT INT  lt_vt_hist_rows( LTVT *v );
IMPORT void lt_vt_wind( LTVT *v, INT rows );	/* + back, - forward, kept within the history */
IMPORT void lt_vt_bar( LTVT *v, INT first );	/* the scroll bar asked for row `first` at the view's top */
IMPORT void lt_vt_hist_clear( LTVT *v );
/*
 * A row of the screen or of the history (row < 0) as cells, cols of
 * them: the history's laid out in one of two rows kept for it (k 0 or
 * 1), so that two may be looked at together. NULL out of them.
 */
IMPORT VTCELL *lt_vt_row( LTVT *v, INT row, INT k );
/*
 * The wheel turned dz notches (> 0 away, up) over the cell under x, y:
 * reported to the program when it asked for the mouse, as the keys of
 * the cursor up or down, three a notch, on the second screen when it
 * did not, and otherwise the view wound back or on by LT_WHEEL rows a
 * notch. The bytes for the program in out (room for max): their length,
 * 0 when the view was wound.
 */
IMPORT INT  lt_vt_wheel( LTVT *v, INT dz, UINT mods, INT x, INT y, UB *out, INT max );
/*
 * A press, a move or a let go of a button (VTP_*, button 0 the first,
 * 1 the middle) at x, y of the work area, reported to the program as
 * it asked: the bytes in out (room for 32), -1 when it is not the
 * program's -- no mode of the mouse asked, Shift held (the selection
 * then, as always), or the view wound back.
 */
IMPORT INT  lt_vt_report( LTVT *v, INT what, INT button, UINT mods, INT x, INT y, BOOL held, UB *out );

/* The cell under x, y of the work area, kept within the screen; FALSE when the screen has none */
IMPORT BOOL lt_vt_cell( LTVT *v, INT x, INT y, INT *p_row, INT *p_col );
IMPORT void lt_vt_sel( LTVT *v, INT ar, INT ac, INT br, INT bc );	/* the selection, ends in either order */
IMPORT void lt_vt_sel_clear( LTVT *v );
/*
 * The selection's text, UTF-8: a row that goes on into the next is
 * joined to it as it is, the others end in '\n' with the spaces at
 * their end taken off. Its length; with out NULL, the most it can be.
 */
IMPORT INT  lt_vt_sel_text( LTVT *v, UB *out, INT max );
/*
 * The line a cell is in, the rows that go on from one another together,
 * a byte for each cell: the ASCII letter in it, or a space for anything
 * else. Its length, and in *p_at the place of the cell in it.
 */
IMPORT INT  lt_vt_line( LTVT *v, INT row, INT col, UB *out, INT max, INT *p_at );
IMPORT INT  lt_vt_cell_link( LTVT *v, INT row, INT col, UB *out, INT max );	/* the OSC 8 address of a cell: its length, 0 none */

/* ---------------------------------------------------------------- lt_pty.c */

/*
 * A program started on a pseudo terminal of its own (lt_pty.c): the
 * caller keeps the master, the program has the slave as its standard
 * input, output and error and as the terminal of a session it leads.
 * It is started with ts_spn_obj and the start-up argument of the POSIX
 * layer: argv, the environment, the place it starts in, the
 * descriptors. The caller is told at `port` when the program writes
 * (OB_E_CHANGE of the slave's device object) and when it ends
 * (OB_E_EXIT of its process object).
 */
typedef struct {
	INT	ptm;			/* the master, -1 none */
	ID	pid;			/* the program, 0 none */
	TS_UUID	proc;			/* its process object */
	ID	kpts, kexit;		/* the keys the notices come by, 0 none */
	ID	port;
} LTPTY;

#define LT_PTY_UNESCAPE	0x0001		/* the words of argv carry \ before a letter to be taken as it is */

/*
 * The program prog started, named `name` (its argv[0]), with argv[1..argc-1],
 * the environment env (NULL ended; LINES and COLUMNS are added) and the
 * place place (a path from "/"; NULL: HOME). HOME is the starting
 * person's own object (ts_home), in place of one env names, and PATH
 * starts with its .local/bin; with no own object (the system) env is
 * taken as it is and NULL place is "/". E_OK, or an error and nothing started:
 * E_LIMIT when the argument would be larger than a process may be started
 * with, E_NOMEM, E_NOEXS when there is no pseudo terminal.
 */
IMPORT ER   lt_pty_start( LTPTY *p, ID port, CONST TS_UUID *prog, CONST UB *name, INT argc, UB **argv,
			  CONST char *const *env, CONST UB *place, INT rows, INT cols, UINT flags );
IMPORT INT  lt_pty_read( LTPTY *p, UB *buf, INT max );	/* what it wrote, without waiting */
IMPORT void lt_pty_write( LTPTY *p, CONST UB *s, INT n );
IMPORT void lt_pty_size( LTPTY *p, INT rows, INT cols );	/* the size told: SIGWINCH to its group */
IMPORT void lt_pty_close( LTPTY *p );	/* the master closed: the terminal hangs up */
IMPORT void lt_pty_ended( LTPTY *p );	/* the program waited for: its notices let go */
/*
 * Whether the program is started on a pty in the POSIX layer's form: a
 * program of the POSIX layer (tessronos.program.posix) or a Linux one
 * (tessronos.exec.abi "linux")
 */
IMPORT BOOL lt_takes_pty( CONST TS_UUID *prog );
/* Told at port of events ev of record recno of the object u: the key, or 0 */
IMPORT ID   lt_watch( ID port, CONST TS_UUID *u, INT recno, UINT ev );
IMPORT void lt_unwatch( ID *p_key );
IMPORT ID   lt_pid_of( CONST TS_UUID *pu );		/* a process's number, as its object says it */

/* ---------------------------------------------------------------- lt_ime.c */

/*
 * かな漢字変換 for what is typed into a window (lt_ime.c): the keys go to
 * a session of the system's converter in the input mode each came in;
 * what it commits is handed to `put`, and what it is still working on is
 * drawn at the place the caller says, with the system's list of
 * candidates under it.
 */
#include <ts/kconv.h>

#define LT_IME_LIST	4096

typedef struct {
	ID	kid;			/* the converter's session, 0 none yet */
	T_KCOUT	out;
	UINT	kmode;			/* the input mode what is being composed was typed in */
	INT	base;			/* where the composition starts in out.text */
	BOOL	list;
	UB	cand[LT_IME_LIST];
	INT	ncand, first, total, chosen;
	ID	listed;			/* the window the system lists them for, 0 none */
	void	(*put)( void *arg, CONST UB *s, INT n );
	void	*arg;
} LTIME;

IMPORT void lt_ime_init( LTIME *m, void (*put)( void *arg, CONST UB *s, INT n ), void *arg );
IMPORT BOOL lt_ime_key( LTIME *m, UINT key, UINT mods, UINT mode );	/* TRUE when the key was the converter's */
IMPORT BOOL lt_ime_busy( LTIME *m );
IMPORT void lt_ime_commit( LTIME *m );
IMPORT void lt_ime_pick( LTIME *m, INT row );	/* a press on the system's list of candidates */
IMPORT void lt_ime_draw( LTIME *m, LTWIN *w, INT x, INT y );	/* the composition with its top left at x, y */
IMPORT void lt_ime_end( LTIME *m );

/* ---------------------------------------------------------------- lt_clip.c */

/*
 * What the pointer and the tray do with what a window of lines or a
 * terminal's screen shows (lt_clip.c). A press of the first button and
 * a move with it held take a stretch, shown turned over as a text's
 * selection is; a press let go where it was made, on an address (an
 * OSC 8 link, or http:// or https:// and what follows it to a space),
 * opens it in the browser. 複写 puts the stretch in the tray as an xmlTAD
 * text; 貼り込み gives the text of the set in hand to the program, its
 * line ends as CR, between the marks of a bracketed paste when it asked
 * for them.
 */

/* The first button on the lines or the screen: TRUE when they are to be drawn again */
IMPORT BOOL lt_select( LTERM *t, CONST T_OBNTM *m );
IMPORT BOOL lt_vt_select( LTVT *v, CONST T_OBNTM *m );
/*
 * What the pointer does on a terminal's screen: a press, move or let
 * go reported to the program when it asked for the mouse (lt_vt_report)
 * or else taking a stretch (lt_vt_select); the wheel (lt_vt_wheel, with
 * the system's setting of the wheel); the scroll bar down the window's
 * right side. What is for the program is handed to put. TRUE when the
 * screen is to be drawn again.
 */
IMPORT BOOL lt_vt_pointer( LTVT *v, CONST T_OBNTM *m, void (*put)( void *arg, CONST UB *s, INT n ), void *arg );
/* The bytes of the history's room (VTHIST): a part of the memory there is, kept between bounds */
IMPORT SZ   lt_hist_budget( void );
/* The address under x, y of the work area: its length, 0 none (out NULL: only whether there is one) */
IMPORT INT  lt_link_xy( LTERM *t, INT x, INT y, UB *out, INT max );
IMPORT INT  lt_vt_link_xy( LTVT *v, INT x, INT y, UB *out, INT max );
/* An address in the selection, or else under x, y, opened in the browser: E_NOEXS when there is none */
IMPORT ER   lt_open_at( LTERM *t, INT x, INT y );
IMPORT ER   lt_vt_open_at( LTVT *v, INT x, INT y );
/* The selection put in the tray: E_NOEXS when there is none */
IMPORT ER   lt_copy( LTERM *t );
IMPORT ER   lt_vt_copy( LTVT *v );
/*
 * The text of the set in hand given to the program on the screen,
 * through put a piece at a time (at most 256 bytes): line ends as CR,
 * bracketed when the program asked for it (2004). E_NOEXS when the tray
 * holds no text.
 */
IMPORT ER   lt_vt_paste_tray( LTVT *v, void (*put)( void *arg, CONST UB *s, INT n ), void *arg );
/* The same as one line of letters, for a line typed: line ends and controls as spaces */
IMPORT ER   lt_paste_line( void (*put)( void *arg, CONST UB *s, INT n ), void *arg );
IMPORT BOOL lt_tray_text_in( void );		/* the set in hand holds a text */
IMPORT ER   lt_tray_put( CONST UB *s, INT n );	/* text put in the tray as an xmlTAD text, a set of its own */
IMPORT void lt_clip_osc52( void *arg, CONST UB *s, INT n );	/* LTVT.on_clip: into the tray */
IMPORT void lt_tray_menu( ID mid );		/* the tray's sets listed in 〈トレー〉, the one in hand ticked */
IMPORT BOOL lt_tray_cmd( CONST T_MNSEL *sel );	/* 〈トレー〉's items done: TRUE when it was one */
/* The browser started on an address (http:// or https://, no spaces or controls) */
IMPORT ER   lt_url_open( CONST UB *url, INT n );
/* The address that the letter at `at` of s is in: its length and *p_start, 0 none */
IMPORT INT  lt_url_find( CONST UB *s, INT n, INT at, INT *p_start );
/* Memory of pages for the programs with no heap: NULL none */
IMPORT void *lt_mem( SZ n );
IMPORT void lt_mem_free( void *p );

#endif /* __LTERM_H__ */
