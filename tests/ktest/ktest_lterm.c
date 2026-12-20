/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_lterm.c
 *	The terminal's screen of コンソール (application/lterm/lt_vt.c,
 *	design 16.5.19), its own code built in here: what a program writes
 *	to a screen larger than 80 rows by 200 columns read back cell by
 *	cell, the lines that go off its top in the record of lines, a
 *	change of size keeping what is shown, the size a window holds, and
 *	a sequence of more than 16 parameters, up to a thousand, and the
 *	history: the lines the first screen scrolls off while its region is
 *	whole kept (not those of the second screen or of a smaller region),
 *	laid out again at another width, the view wound back and held while
 *	output comes, the scroll bar told, the wheel's bytes, a selection
 *	taken in it, the oldest given up when its room is full.
 *
 *	The calls the screen makes of a process -- the pages it is kept
 *	in, the size of the window, the letters' width, the record of
 *	lines -- are answered here: the pages from the kernel's memory,
 *	which a test can make run out, the record of lines into a buffer
 *	the tests read.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/dp.h>

/* ---------------------------------------------------------------- what a process would have */

#define ob_rea_rec	ktlt_rea_rec
#define dp_text_width	ktlt_text_width
#define dp_text		ktlt_text
#define dp_fill_rect	ktlt_fill_rect
#define lt_put		ktlt_put
#define lt_num		ktlt_num
#define ts_get_mono	ktlt_get_mono
#define lt_face		ktlt_face
#define lt_letters	ktlt_letters
#define ts_map_mem	ktlt_map_mem
#define ts_unm_mem	ktlt_unm_mem
#define ts_ctl_mem	ktlt_ctl_mem
#define ob_wri_rec	ktlt_wri_rec
#define dp_set_mode	ktlt_set_mode
#define lt_hist_budget	ktlt_hist_budget
#define __TS_UAPP_H__			/* the process's calls are not the kernel's */

extern void *memset( void *d, int c, unsigned long n );
extern void *memcpy( void *d, CONST void *s, unsigned long n );
IMPORT ER  ktlt_rea_rec( ID key, INT recno, D off, void *buf, SZ size, SZ *p_asize );
IMPORT INT ktlt_text_width( CONST UB *utf8, INT px );
IMPORT INT ktlt_text( INT gid, INT x, INT y, CONST UB *utf8, UW colour, INT px );
IMPORT ER  ktlt_fill_rect( INT gid, CONST T_DPRECT *r, UW colour );
IMPORT ER  ktlt_wri_rec( ID key, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize );
IMPORT ER  ktlt_set_mode( INT gid, INT mode );
IMPORT SZ  ktlt_hist_budget( void );

#include "../../application/lterm/lt_vt.c"

LOCAL BOOL	mem_fail;		/* the pages asked for are not there */
LOCAL INT	mem_maps;		/* pages made and not given back */
LOCAL INT	win_w = 600, win_h = 360;

EXPORT ER ktlt_map_mem( void **p_adr, SZ size, SZ align, UINT prot )
{
	void	*p;

	(void)align;
	(void)prot;
	if ( mem_fail ) return E_NOMEM;
	p = Kmalloc(size);
	if ( p == NULL ) return E_NOMEM;
	knl_memset(p, 0, size);
	*p_adr = p;
	mem_maps++;
	return E_OK;
}

EXPORT ER ktlt_unm_mem( void *adr, SZ size )
{
	(void)size;
	Kfree(adr);
	mem_maps--;
	return E_OK;
}

EXPORT ER ktlt_ctl_mem( void *adr, SZ size, UINT prot )
{
	(void)adr;
	(void)size;
	(void)prot;
	return E_OK;
}

/* The history's room: small, so that a test fills it */
LOCAL SZ	hist_budget = 64 * 1024;

EXPORT SZ ktlt_hist_budget( void )
{
	return hist_budget;
}

/* The scroll bar the window was told of last, and how many times */
LOCAL T_OBWBAR	bar_told;
LOCAL INT	bar_writes;

EXPORT ER ktlt_wri_rec( ID key, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize )
{
	(void)key;
	(void)off;
	if ( recno != OB_WR_BARS || size < (SZ)sizeof(T_OBWBAR) ) return E_PAR;
	knl_memcpy(&bar_told, buf, sizeof(bar_told));
	bar_writes++;
	*p_asize = size;
	return E_OK;
}

EXPORT ER ktlt_set_mode( INT gid, INT mode )
{
	(void)gid;
	(void)mode;
	return E_OK;
}

/* The window's place: win_w by win_h */
EXPORT ER ktlt_rea_rec( ID key, INT recno, D off, void *buf, SZ size, SZ *p_asize )
{
	T_OBWPOS	*wp = (T_OBWPOS *)buf;

	(void)key;
	(void)off;
	if ( recno != OB_WR_PLACE || size < (SZ)sizeof(T_OBWPOS) ) return E_PAR;
	knl_memset(wp, 0, sizeof(*wp));
	wp->wright = win_w;
	wp->wbottom = win_h;
	*p_asize = sizeof(*wp);
	return E_OK;
}

EXPORT INT ktlt_text_width( CONST UB *utf8, INT px )
{
	(void)utf8;
	(void)px;
	return 8;
}

EXPORT INT ktlt_text( INT gid, INT x, INT y, CONST UB *utf8, UW colour, INT px )
{
	(void)gid; (void)y; (void)utf8; (void)colour; (void)px;
	return x;
}

EXPORT ER ktlt_fill_rect( INT gid, CONST T_DPRECT *r, UW colour )
{
	(void)gid; (void)r; (void)colour;
	return E_OK;
}

/* No face of the window's own: letters as dp_text would draw them, 8 pixels each */
EXPORT ID ktlt_face( void )
{
	return -1;
}

EXPORT INT ktlt_letters( INT gid, INT x, INT y, CONST UB *s, UW ink, INT xpx )
{
	(void)xpx;
	return ( gid >= 0 ) ? ktlt_text(gid, x, y, s, ink, LT_PX) : ktlt_text_width(s, LT_PX);
}

EXPORT ER ktlt_get_mono( UD *p_ns )
{
	*p_ns = 0;
	return E_OK;
}

/* The record of lines: what goes off the top of the first screen */
#define LOGB_MAX	( 256 * 1024 )
LOCAL UB	*logb;
LOCAL INT	logn, logcalls;

EXPORT void ktlt_put( LTERM *t, CONST UB *s, INT n )
{
	(void)t;
	logcalls++;
	if ( logb != NULL && logn + n <= LOGB_MAX ) {
		knl_memcpy(logb + logn, s, n);
		logn += n;
	}
}

EXPORT INT ktlt_num( UB *out, D v )
{
	UB	d[24];
	UD	u = ( v < 0 ) ? (UD)-v : (UD)v;
	INT	n = 0, i = 0;

	if ( v < 0 ) out[n++] = '-';
	do {
		d[i++] = (UB)( '0' + u % 10 );
		u /= 10;
	} while ( u > 0 );
	while ( i > 0 ) out[n++] = d[--i];
	out[n] = 0;
	return n;
}

/* ---------------------------------------------------------------- helpers */

#define LOGP	( (LTERM *)1 )		/* a record of lines: ktlt_put takes it */

LOCAL LTVT	vt;
LOCAL UB	seq[16 * 1024];

LOCAL void put_s( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	lt_vt_put(&vt, (CONST UB *)s, n);
}

/* ESC [ row ; col H */
LOCAL void go( INT row, INT col )
{
	UB	b[32];
	INT	n = 0;

	b[n++] = 0x1B;
	b[n++] = '[';
	n += ktlt_num(b + n, row);
	b[n++] = ';';
	n += ktlt_num(b + n, col);
	b[n++] = 'H';
	lt_vt_put(&vt, b, n);
}

LOCAL UB letter( INT r, INT c )
{
	return (UB)( 'A' + ( r * 7 + c ) % 26 );
}

/* Each row of rows by cols written whole: row r column c the letter of (r, c) */
LOCAL void fill( INT rows, INT cols )
{
	INT	r, c;

	for ( r = 0; r < rows; r++ ) {
		go(r + 1, 1);
		for ( c = 0; c < cols && c < (INT)sizeof(seq); c++ ) seq[c] = letter(r, c);
		/* the last row's last cell written leaves the cursor there, nothing scrolled */
		lt_vt_put(&vt, seq, c);
	}
}

/* Cells of the shown screen not as fill() wrote them, inside rows by cols */
LOCAL INT wrong( INT rows, INT cols, INT shift )
{
	INT	r, c, bad = 0;

	for ( r = 0; r < rows; r++ ) {
		for ( c = 0; c < cols; c++ ) {
			VTCELL	*x = cell(&vt, r, c);

			if ( x->n != 1 || x->ch[0] != letter(r + shift, c) ) bad++;
		}
	}
	return bad;
}

LOCAL INT blank_cells( INT r0, INT r1, INT c0, INT c1 )
{
	INT	r, c, n = 0;

	for ( r = r0; r < r1; r++ ) {
		for ( c = c0; c < c1; c++ ) {
			VTCELL	*x = cell(&vt, r, c);

			if ( x->n == 1 && x->ch[0] == ' ' ) n++;
		}
	}
	return n;
}

LOCAL void begin( INT rows, INT cols )
{
	mem_fail = FALSE;
	logn = logcalls = 0;
	lt_vt_init(&vt, LOGP, rows, cols);
}

LOCAL void end( void )
{
	lt_vt_free(&vt);
	mem_fail = FALSE;
}

/* ---------------------------------------------------------------- the tests */

/* 120 rows by 300 columns, every cell written and read back; the far corner addressed */
LOCAL void test_vt_big( void )
{
	begin(120, 300);
	KT_ASSERT_EQ(vt.rows, 120);
	KT_ASSERT_EQ(vt.cols, 300);
	KT_ASSERT(vt.room.rows >= 120 && vt.room.cols >= 300);
	fill(120, 300);
	KT_ASSERT_EQ(wrong(120, 300, 0), 0);
	KT_ASSERT_EQ(vt.cy, 119);
	KT_ASSERT_EQ(vt.cx, 299);
	KT_ASSERT_EQ(logn, 0);				/* nothing went off the top */

	go(120, 300);
	put_s("Z");
	KT_ASSERT_EQ(cell(&vt, 119, 299)->ch[0], 'Z');
	go(200, 500);					/* past the screen: its last cell */
	KT_ASSERT_EQ(vt.cy, 119);
	KT_ASSERT_EQ(vt.cx, 299);

	/* the second screen of the same size, the first kept under it */
	put_s("\033[?1049h");
	KT_ASSERT_EQ(vt.alt, 1);
	KT_ASSERT_EQ(blank_cells(0, 120, 0, 300), 120 * 300);
	go(110, 250);
	put_s("Q");
	KT_ASSERT_EQ(cell(&vt, 109, 249)->ch[0], 'Q');
	put_s("\033[?1049l");
	KT_ASSERT_EQ(vt.alt, 0);
	KT_ASSERT_EQ(cell(&vt, 109, 249)->ch[0], letter(109, 249));

	/* a tab stop past column 200 */
	go(5, 201);
	put_s("\tT");
	KT_ASSERT_EQ(cell(&vt, 4, 208)->ch[0], 'T');	/* the stop at column 208 (0-based) */
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* The lines that go off the top of a 300-column screen, whole, in the record of lines */
LOCAL void test_vt_scroll( void )
{
	INT	i, r, c, bad = 0, lines = 0;

	logb = (UB *)Kmalloc(LOGB_MAX);
	if ( logb == NULL ) KT_SKIP("no memory");
	begin(120, 300);
	fill(120, 300);
	/* 130 lines more: every row of the screen, and 10 of them again, go off the top */
	for ( i = 0; i < 130; i++ ) put_s("\r\n");
	for ( i = 0; i < logn; i++ ) if ( logb[i] == '\n' ) lines++;
	KT_ASSERT_EQ(lines, 130);
	KT_ASSERT(logcalls > 130);			/* a line of 300 handed on in more than one piece */
	for ( r = 0; r < 120; r++ ) {
		for ( c = 0; c < 300; c++ ) if ( logb[r * 301 + c] != letter(r, c) ) bad++;
		if ( logb[r * 301 + 300] != '\n' ) bad++;
	}
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_EQ(logn, 120 * 301 + 10);		/* the ten blank lines: their '\n' alone */
	KT_ASSERT_EQ(blank_cells(0, 120, 0, 300), 120 * 300);
	end();
	Kfree(logb);
	logb = NULL;
}

/* A change of size: what was shown stays where it was, what comes into view is blank */
LOCAL void test_vt_resize( void )
{
	INT	lines = 0, i;

	logb = (UB *)Kmalloc(LOGB_MAX);
	if ( logb == NULL ) KT_SKIP("no memory");
	begin(24, 80);
	fill(24, 80);
	lt_vt_resize(&vt, 120, 300);
	KT_ASSERT_EQ(vt.rows, 120);
	KT_ASSERT_EQ(vt.cols, 300);
	KT_ASSERT_EQ(wrong(24, 80, 0), 0);
	KT_ASSERT_EQ(blank_cells(0, 24, 80, 300), 24 * 220);
	KT_ASSERT_EQ(blank_cells(24, 120, 0, 300), 96 * 300);

	/* larger than before: the pages made again, what was there moved with it */
	fill(120, 300);
	lt_vt_resize(&vt, 150, 400);
	KT_ASSERT_EQ(vt.rows, 150);
	KT_ASSERT_EQ(vt.cols, 400);
	KT_ASSERT_EQ(wrong(120, 300, 0), 0);
	KT_ASSERT_EQ(blank_cells(0, 120, 300, 400), 120 * 100);
	KT_ASSERT_EQ(blank_cells(120, 150, 0, 400), 30 * 400);

	/* smaller with the cursor on row 120: the 80 rows above row 40 go off the top */
	go(120, 1);
	logn = 0;
	lt_vt_resize(&vt, 40, 100);
	KT_ASSERT_EQ(vt.rows, 40);
	KT_ASSERT_EQ(vt.cols, 100);
	KT_ASSERT_EQ(vt.cy, 39);
	for ( i = 0; i < logn; i++ ) if ( logb[i] == '\n' ) lines++;
	KT_ASSERT_EQ(lines, 80);
	KT_ASSERT_EQ(wrong(40, 100, 80), 0);	/* row 80 of before is row 0 now */

	/* the reset a program asks for keeps the pages and the size */
	{
		void	*mem = vt.room.mem;

		put_s("\033c");
		KT_ASSERT(vt.room.mem == mem);
		KT_ASSERT_EQ(vt.rows, 40);
		KT_ASSERT_EQ(vt.cols, 100);
		KT_ASSERT_EQ(blank_cells(0, 40, 0, 100), 40 * 100);
	}
	end();
	KT_ASSERT_EQ(mem_maps, 0);
	Kfree(logb);
	logb = NULL;
}

/* No memory for a larger screen: it stays as it was, and the window's fit says so */
LOCAL void test_vt_nomem( void )
{
	LTWIN	w;
	INT	rows = 0, cols = 0;

	begin(24, 80);
	fill(24, 80);
	mem_fail = TRUE;
	lt_vt_resize(&vt, 120, 300);
	KT_ASSERT_EQ(vt.rows, 24);
	KT_ASSERT_EQ(vt.cols, 80);
	KT_ASSERT_EQ(wrong(24, 80, 0), 0);

	knl_memset(&w, 0, sizeof(w));
	win_w = 3000;
	win_h = 2400;
	lt_vt_fit(&vt, &w, &rows, &cols);
	KT_ASSERT_EQ(rows, 24);				/* what the program on the pty is told */
	KT_ASSERT_EQ(cols, 80);

	/* the parameters past the 16 there is room for run into the last, as before */
	put_s("\033[");
	for ( INT i = 0; i < 19; i++ ) put_s("22;");
	put_s("4m");
	KT_ASSERT_EQ(vt.npar, VT_PAR_FIRST);
	KT_ASSERT_EQ(vt.attr & A_UNDER, 0);
	mem_fail = FALSE;
	win_w = 600;
	win_h = 360;
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* The size a large window holds: more than 80 rows and 200 columns, the room made for it */
LOCAL void test_vt_fit( void )
{
	LTWIN	w;
	INT	rows = 0, cols = 0;

	begin(24, 80);
	knl_memset(&w, 0, sizeof(w));
	win_w = 3000;
	win_h = 2400;
	lt_vt_fit(&vt, &w, &rows, &cols);
	KT_ASSERT_EQ(cols, ( 3000 - 2 * LT_PAD ) / 8);
	KT_ASSERT_EQ(rows, ( 2400 - 2 * LT_PAD ) / LT_LH);
	KT_ASSERT(cols > 200 && rows > 80);
	KT_ASSERT(vt.room.rows >= rows && vt.room.cols >= cols);
	lt_vt_resize(&vt, rows, cols);
	KT_ASSERT_EQ(vt.rows, rows);
	KT_ASSERT_EQ(vt.cols, cols);
	fill(rows, cols);
	KT_ASSERT_EQ(wrong(rows, cols, 0), 0);
	win_w = 600;
	win_h = 360;
	end();
}

/* Sequences of 20 and of 1000 parameters: the last ones are read, not run into the 16th */
LOCAL void test_vt_params( void )
{
	INT	i, n = 0, bad = 0;

	begin(24, 80);
	/* 19 times 22 (not bold, not dim) and then 4 (underline) */
	put_s("\033[");
	for ( i = 0; i < 19; i++ ) put_s("22;");
	put_s("4m");
	KT_ASSERT_EQ(vt.npar, 20);
	KT_ASSERT(( vt.attr & A_UNDER ) != 0);
	put_s("\033[0m");
	KT_ASSERT_EQ(vt.attr, 0);

	/* 1 (bold), 998 times 22, then 1 and 7 (reverse): the table made twice as large, again and again */
	n = 0;
	seq[n++] = 0x1B;
	seq[n++] = '[';
	seq[n++] = '1';
	for ( i = 0; i < 998; i++ ) {
		seq[n++] = ';';
		seq[n++] = '2';
		seq[n++] = '2';
	}
	seq[n++] = ';';
	seq[n++] = '1';
	seq[n++] = ';';
	seq[n++] = '7';
	seq[n++] = 'm';
	lt_vt_put(&vt, seq, n);
	KT_ASSERT_EQ(vt.npar, 1001);
	KT_ASSERT(vt.parcap >= 1001);
	KT_ASSERT_EQ(vt.par[0], 1);
	for ( i = 1; i < 999; i++ ) if ( vt.par[i] != 22 ) bad++;
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT_EQ(vt.par[999], 1);
	KT_ASSERT_EQ(vt.par[1000], 7);
	KT_ASSERT_EQ(vt.attr, A_BOLD | A_REV);

	/* a sequence after it starts from nothing again: two parameters */
	put_s("\033[3;250H");
	KT_ASSERT_EQ(vt.npar, 2);
	KT_ASSERT_EQ(vt.cy, 2);
	KT_ASSERT_EQ(vt.cx, 79);			/* a column past the 80 there are: the last */

	/* a value of more digits than any row or column stops growing, not to run over */
	put_s("\033[99999999999;5H");
	KT_ASSERT_EQ(vt.cy, 23);
	KT_ASSERT_EQ(vt.cx, 4);
	KT_ASSERT(vt.par[0] > 0 && vt.par[0] < 100000);

	/* the answer to where the cursor is, on a screen of more than 200 columns */
	lt_vt_resize(&vt, 100, 260);
	go(90, 255);
	put_s("\033[6n");
	{
		UB	ans[32];
		INT	k = lt_vt_reply(&vt, ans, sizeof(ans) - 1);

		ans[( k > 0 ) ? k : 0] = 0;
		KT_ASSERT_EQ(k, 9);
		KT_ASSERT(k == 9 && ans[0] == 0x1B && ans[1] == '[' && ans[2] == '9' && ans[3] == '0'
			  && ans[4] == ';' && ans[5] == '2' && ans[6] == '5' && ans[7] == '5' && ans[8] == 'R');
	}
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* What the terminal answered since the last look: TRUE when it is exactly s */
LOCAL BOOL replied( CONST char *s )
{
	UB	ans[256];
	INT	k = lt_vt_reply(&vt, ans, sizeof(ans)), i;

	for ( i = 0; i < k && s[i] != 0; i++ ) {
		if ( ans[i] != (UB)s[i] ) return FALSE;
	}
	return (BOOL)( i == k && s[i] == 0 );
}

/* The cell at row r, column c of the screen shown (0 up) */
LOCAL VTCELL *at( INT r, INT c )
{
	return cell(&vt, r, c);
}

/* SGR's colours in each of their forms, and what they are drawn as */
LOCAL void test_vt_colours( void )
{
	begin(24, 80);
	put_s("\033[38;5;196mA");
	KT_ASSERT_EQ(at(0, 0)->fg, VC_IDX(196));
	KT_ASSERT_EQ(lt_vt_rgb(&vt, at(0, 0)->fg, TRUE), 0x00FF0000U);
	put_s("\033[38;2;10;20;30;48;5;232mB");
	KT_ASSERT_EQ(at(0, 1)->fg, VC_RGB | 0x000A141EU);
	KT_ASSERT_EQ(lt_vt_rgb(&vt, at(0, 1)->bg, FALSE), 0x00080808U);
	/* after ':' with the colour space left empty, and left out */
	put_s("\033[0;48:2::1:2:3;38:2:4:5:6mC");
	KT_ASSERT_EQ(at(0, 2)->bg, VC_RGB | 0x00010203U);
	KT_ASSERT_EQ(at(0, 2)->fg, VC_RGB | 0x00040506U);
	put_s("\033[38:5:21;4:3;9;53mD");
	KT_ASSERT_EQ(at(0, 3)->fg, VC_IDX(21));
	KT_ASSERT_EQ(at(0, 3)->attr, A_UNDER | A_STRIKE | A_OVER);
	put_s("\033[4:0;58;5;3;1;31mE");
	KT_ASSERT_EQ(at(0, 4)->attr, A_STRIKE | A_OVER | A_BOLD);
	KT_ASSERT_EQ(at(0, 4)->fg, VC_IDX(1));
	put_s("\033[mF");
	KT_ASSERT_EQ(at(0, 5)->fg, VC_DEFAULT);
	KT_ASSERT_EQ(at(0, 5)->attr, 0);
	KT_ASSERT_EQ(lt_vt_rgb(&vt, VC_DEFAULT, TRUE), 0x00000000U);
	lt_vt_colours(&vt, 0x00D0D0D0U, 0x00202020U);
	KT_ASSERT_EQ(lt_vt_rgb(&vt, VC_DEFAULT, FALSE), 0x00202020U);
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* The modes a full-screen program sets, reported back and acted on */
LOCAL void test_vt_modes( void )
{
	UB	b[40];
	INT	n;

	begin(24, 80);
	KT_ASSERT_EQ(lt_vt_paste(&vt, TRUE, b), 0);
	put_s("\033[?2004h");
	n = lt_vt_paste(&vt, TRUE, b);
	KT_ASSERT(n == 6 && b[0] == 0x1B && b[2] == '2' && b[5] == '~');
	b[0] = 'a'; b[1] = 0x1B; b[2] = 'b';
	KT_ASSERT_EQ(lt_vt_paste_clean(b, 3), 2);

	KT_ASSERT_EQ(lt_vt_mouse(&vt, VTP_PRESS, 0, 0, 4, 2, TRUE, b), 0);
	put_s("\033[?1000h\033[?1006h");
	n = lt_vt_mouse(&vt, VTP_PRESS, 0, VTM_CTRL, 4, 2, TRUE, b);
	b[n] = 0;
	KT_ASSERT(n == 10 && b[2] == '<' && b[3] == '1' && b[4] == '6' && b[6] == '5' && b[8] == '3' && b[9] == 'M');
	KT_ASSERT_EQ(lt_vt_mouse(&vt, VTP_MOVE, 0, 0, 5, 2, TRUE, b), 0);	/* 1000 tells no moves */
	n = lt_vt_mouse(&vt, VTP_RELEASE, 0, 0, 4, 2, FALSE, b);
	KT_ASSERT(n > 0 && b[n - 1] == 'm');
	put_s("\033[?1002h\033[?1006l");
	n = lt_vt_mouse(&vt, VTP_MOVE, 0, 0, 5, 2, TRUE, b);
	KT_ASSERT(n == 6 && b[2] == 'M' && b[3] == 32 + 32 && b[4] == 33 + 5 && b[5] == 33 + 2);
	KT_ASSERT_EQ(lt_vt_mouse(&vt, VTP_MOVE, 0, 0, 5, 2, FALSE, b), 0);
	put_s("\033[?1002l");
	KT_ASSERT_EQ(vt.mouse, VT_MOUSE_OFF);

	KT_ASSERT_EQ(lt_vt_focus(&vt, TRUE, b), 0);
	put_s("\033[?1004h");
	KT_ASSERT(lt_vt_focus(&vt, FALSE, b) == 3 && b[2] == 'O');

	put_s("\033[?2026$p");
	KT_ASSERT(replied("\033[?2026;2$y"));
	put_s("\033[?2026h\033[?2026$p");
	KT_ASSERT(replied("\033[?2026;1$y"));
	KT_ASSERT(vt.sync);
	put_s("\033[?2026l");
	KT_ASSERT(!vt.sync);
	KT_ASSERT_EQ(lt_vt_holding(&vt), 0);
	put_s("\033[?9999$p\033[4$p");
	KT_ASSERT(replied("\033[?9999;0$y\033[4;2$y"));

	put_s("\033[5 q");
	KT_ASSERT_EQ(vt.cursor_shape, 5);
	put_s("\033[!p");
	KT_ASSERT_EQ(vt.cursor_shape, 0);

	/* origin mode: rows counted from the region's top, and kept in it */
	put_s("\033[5;10r\033[?6h\033[2;3HX\033[99;1HY");
	KT_ASSERT_EQ(at(5, 2)->ch[0], 'X');
	KT_ASSERT_EQ(at(9, 0)->ch[0], 'Y');
	put_s("\033[?6l\033[r");
	end();
}

/* What the terminal answers to the questions a program asks of it */
LOCAL void test_vt_answers( void )
{
	begin(24, 80);
	lt_vt_colours(&vt, 0x00000000U, 0x00FFFFFFU);	/* kept from an earlier test otherwise */
	put_s("\033[c");
	KT_ASSERT(replied("\033[?1;2c"));
	put_s("\033[>c");
	KT_ASSERT(replied("\033[>0;10;1c"));
	put_s("\033[>q");
	KT_ASSERT(replied("\033P>|tessron(1)\033\\"));
	put_s("\033]11;?\007");
	KT_ASSERT(replied("\033]11;rgb:ffff/ffff/ffff\007"));
	put_s("\033]10;?\033\\");
	KT_ASSERT(replied("\033]10;rgb:0000/0000/0000\033\\"));
	put_s("\033]4;196;?\007");
	KT_ASSERT(replied("\033]4;196;rgb:ffff/0000/0000\007"));
	put_s("\033[18t");
	KT_ASSERT(replied("\033[8;24;80t"));
	put_s("\033[?u");
	KT_ASSERT(replied(""));		/* the kitty keys: not had, not answered */
	put_s("\033[3;4H\033[?6n");
	KT_ASSERT(replied("\033[?3;4R"));
	end();
}

/* The strings a terminal does not show, passed over whole; the title kept */
LOCAL void test_vt_strings( void )
{
	begin(24, 80);
	put_s("\033P+q544e\033\\A");
	KT_ASSERT_EQ(at(0, 0)->ch[0], 'A');
	KT_ASSERT(replied("\033P0+r\033\\"));
	put_s("\033_Gf=100;AAAA\033\\B\033^pm\033\\C\033Xsos\033\\D");
	KT_ASSERT(at(0, 1)->ch[0] == 'B' && at(0, 2)->ch[0] == 'C' && at(0, 3)->ch[0] == 'D');
	put_s("\033%GE\033#8F");
	KT_ASSERT(at(0, 4)->ch[0] == 'E' && at(0, 5)->ch[0] == 'F');
	put_s("\033]0;\xE3\x82\xBF\xE3\x82\xA4\xE3\x83\x88\xE3\x83\xAB\007G");
	KT_ASSERT(vt.titled);
	KT_ASSERT(vt.title[0] == 0xE3 && vt.title[12] == 0);
	KT_ASSERT_EQ(at(0, 6)->ch[0], 'G');
	put_s("\033]8;;http://example.com/\033\\link\033]8;;\033\\H");
	KT_ASSERT(at(0, 7)->ch[0] == 'l' && at(0, 11)->ch[0] == 'H');
	/* the lines of the DEC set in G0, and back */
	put_s("\033(0qx\033(BqI");
	KT_ASSERT(at(0, 12)->n == 3 && at(0, 12)->ch[0] == 0xE2 && at(0, 12)->ch[1] == 0x94 && at(0, 12)->ch[2] == 0x80);
	KT_ASSERT(at(0, 13)->ch[2] == 0x82);
	KT_ASSERT(at(0, 14)->ch[0] == 'q' && at(0, 15)->ch[0] == 'I');
	end();
}

/* The widths of letters, and a letter put again (REP) */
LOCAL void test_vt_wide( void )
{
	begin(24, 80);
	KT_ASSERT_EQ(lt_cp_width('a'), 1);
	KT_ASSERT_EQ(lt_cp_width(0x3042), 2);		/* あ */
	KT_ASSERT_EQ(lt_cp_width(0x1F600), 2);		/* an emoji */
	KT_ASSERT_EQ(lt_cp_width(0x2500), 1);		/* a line */
	KT_ASSERT_EQ(lt_cp_width(0x0301), 0);
	KT_ASSERT_EQ(lt_cp_width(0xFE0F), 0);
	put_s("\xF0\x9F\x98\x80" "x\033[3bZ");
	KT_ASSERT(at(0, 0)->w == 2 && at(0, 1)->w == 0);
	KT_ASSERT(at(0, 2)->ch[0] == 'x' && at(0, 5)->ch[0] == 'x' && at(0, 6)->ch[0] == 'Z');
	KT_ASSERT_EQ(vt.cx, 7);
	/* a C1 control in UTF-8 is not shown */
	put_s("\xC2\x9B" "Q");
	KT_ASSERT_EQ(at(0, 7)->ch[0], 'Q');
	end();

	/* emoji sequences: one cell of two each, as lt_seq_width counts them */
	{
		/* man ZWJ woman ZWJ girl, a flag (JP), #-FE0F-20E3, a thumb with a skin tone */
		static CONST UB seq[] = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"
					"\xF0\x9F\x87\xAF\xF0\x9F\x87\xB5" "#\xEF\xB8\x8F\xE2\x83\xA3"
					"\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD" "Z";
		INT	len = 0, at0 = 0;

		KT_ASSERT_EQ(lt_seq_width(seq, 18, &len), 2);
		KT_ASSERT_EQ(len, 18);
		at0 = len;
		KT_ASSERT_EQ(lt_seq_width(seq + at0, 8, &len), 2);
		KT_ASSERT_EQ(len, 8);
		at0 += len;
		KT_ASSERT_EQ(lt_seq_width(seq + at0, 7, &len), 2);
		KT_ASSERT_EQ(len, 7);
		at0 += len;
		KT_ASSERT_EQ(lt_seq_width(seq + at0, 9, &len), 2);
		KT_ASSERT_EQ(len, 8);
		begin(24, 80);
		put_s((CONST char *)seq);
		KT_ASSERT(at(0, 0)->w == 2 && at(0, 0)->n == 18 && at(0, 1)->w == 0);
		KT_ASSERT(at(0, 2)->w == 2 && at(0, 2)->n == 8);
		KT_ASSERT(at(0, 4)->w == 2 && at(0, 4)->n == 7);
		KT_ASSERT(at(0, 6)->w == 2 && at(0, 6)->n == 8);
		KT_ASSERT_EQ(at(0, 8)->ch[0], 'Z');
		KT_ASSERT_EQ(vt.cx, 9);
		end();
	}
}

/* The keys with modifiers, as xterm sends them */
LOCAL void test_vt_keys( void )
{
	UB	b[16];
	INT	n;

	begin(24, 80);
	n = lt_vt_key_mod(&vt, VTK_UP, VTM_CTRL, b);
	KT_ASSERT(n == 6 && b[2] == '1' && b[3] == ';' && b[4] == '5' && b[5] == 'A');
	n = lt_vt_key_mod(&vt, VTK_F1 + 4, VTM_SHIFT, b);
	KT_ASSERT(n == 7 && b[2] == '1' && b[3] == '5' && b[5] == '2' && b[6] == '~');
	n = lt_vt_key(&vt, VTK_F1, b);
	KT_ASSERT(n == 3 && b[1] == 'O' && b[2] == 'P');
	n = lt_vt_key(&vt, VTK_DEL, b);
	KT_ASSERT(n == 4 && b[2] == '3' && b[3] == '~');
	put_s("\033[?1h");
	n = lt_vt_key(&vt, VTK_LEFT, b);
	KT_ASSERT(n == 3 && b[1] == 'O' && b[2] == 'D');
	end();
}

/* ---------------------------------------------------------------- the history */

LOCAL BOOL same( CONST UB *a, CONST UB *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) if ( a[i] != b[i] ) return FALSE;
	return TRUE;
}

/* "L<n>" and CR LF, for n from a to b */
LOCAL void put_lines( INT a, INT b )
{
	UB	t[32];
	INT	n, k;

	for ( n = a; n <= b; n++ ) {
		k = 0;
		t[k++] = 'L';
		k += ktlt_num(t + k, n);
		t[k++] = '\r';
		t[k++] = '\n';
		lt_vt_put(&vt, t, k);
	}
}

/* A row of the screen or the history as ASCII, the spaces at its end taken off */
LOCAL INT row_text( INT row, UB *out )
{
	VTCELL	*c = lt_vt_row(&vt, row, 0);
	INT	i, n = 0, keep = 0;

	out[0] = 0;
	if ( c == NULL ) return -1;
	for ( i = 0; i < vt.cols; i++ ) {
		if ( c[i].w == 0 ) continue;
		out[n++] = ( c[i].n == 1 ) ? c[i].ch[0] : '?';
		if ( out[n - 1] != ' ' ) keep = n;
	}
	out[keep] = 0;
	return keep;
}

LOCAL BOOL row_is( INT row, CONST char *s )
{
	UB	t[512];
	INT	i;

	if ( row_text(row, t) < 0 ) return FALSE;
	for ( i = 0; s[i] != 0; i++ ) if ( t[i] != (UB)s[i] ) return FALSE;
	return (BOOL)( t[i] == 0 );
}

/* The lines that go off the top of the first screen, with the region whole, kept; none else */
LOCAL void test_vt_hist( void )
{
	begin(5, 20);
	put_lines(1, 30);
	/* the cursor on the last row: 26 went off */
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 26);
	KT_ASSERT(row_is(-26, "L1"));
	KT_ASSERT(row_is(-1, "L26"));
	KT_ASSERT(row_is(0, "L27"));
	KT_ASSERT(lt_vt_row(&vt, -27, 0) == NULL);

	/* the second screen keeps none, and the first is as it was after it */
	put_s("\033[?1049h");
	put_lines(100, 120);
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 26);
	KT_ASSERT(lt_vt_row(&vt, -1, 0) == NULL);	/* not shown on the second screen */
	lt_vt_wind(&vt, 5);
	KT_ASSERT_EQ(vt.back, 0);
	put_s("\033[?1049l");
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 26);
	KT_ASSERT(row_is(-1, "L26"));

	/* a region smaller than the screen keeps none */
	put_s("\033[1;3r\033[3;1H");
	put_lines(200, 210);
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 26);
	put_s("\033[r\033[5;1H");
	put_lines(31, 31);
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 27);

	/* ED 3 gives up the lines kept, not the screen */
	put_s("\033[3J");
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 0);
	KT_ASSERT(row_is(3, "L31"));
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* A line longer than the screen is wide: one line, laid out again at another width; colours and emoji kept */
LOCAL void test_vt_hist_wrap( void )
{
	static CONST UB fam[] = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7";
	UB	t[256];
	INT	i, n;
	VTCELL	*c;

	begin(4, 20);
	for ( i = 0; i < 45; i++ ) seq[i] = (UB)( 'a' + i % 26 );
	lt_vt_put(&vt, seq, 45);
	put_s("\r\n\033[31mR\033[m");
	lt_vt_put(&vt, fam, sizeof(fam) - 1);
	put_s("x\r\n");
	put_lines(1, 4);
	/* the 45 letters in 3 rows, the red R with the family after it, L1 */
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 5);
	KT_ASSERT(row_is(-5, "abcdefghijklmnopqrst"));
	KT_ASSERT((lt_vt_row(&vt, -4, 0)[0].pad & VP_CONT) != 0);
	KT_ASSERT(row_is(-3, "opqrs"));
	c = lt_vt_row(&vt, -2, 0);
	KT_ASSERT(c[0].ch[0] == 'R' && c[0].fg == VC_IDX(1));
	KT_ASSERT(c[1].w == 2 && c[1].n == sizeof(fam) - 1 && same(c[1].ch, fam, sizeof(fam) - 1));
	KT_ASSERT(c[2].w == 0 && c[3].ch[0] == 'x' && c[3].fg == VC_DEFAULT);

	/* the selection over the rows of the long line: one line, no breaks */
	lt_vt_sel(&vt, -5, 0, -3, 4);
	n = lt_vt_sel_text(&vt, t, sizeof(t));
	KT_ASSERT_EQ(n, 45);
	for ( i = 0; i < 45 && t[i] == (UB)( 'a' + i % 26 ); i++ ) ;
	KT_ASSERT_EQ(i, 45);

	/* wider: the long line in two rows, nothing lost */
	lt_vt_resize(&vt, 4, 30);
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 4);
	KT_ASSERT(row_is(-3, "efghijklmnopqrs"));
	KT_ASSERT(row_is(-1, "L1"));
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* The view wound back: held while output comes, its top and its foot, the bar told; the wheel's bytes */
LOCAL void test_vt_hist_view( void )
{
	LTWIN	w;
	UB	b[64];
	INT	n, total;

	knl_memset(&w, 0, sizeof(w));
	begin(5, 20);
	put_lines(1, 30);
	total = lt_vt_hist_rows(&vt);
	lt_vt_wind(&vt, 5);
	KT_ASSERT_EQ(vt.back, 5);
	put_lines(31, 33);
	KT_ASSERT_EQ(vt.back, 8);			/* what was shown is still shown */
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), total + 3);
	total += 3;
	lt_vt_wind(&vt, 1000);
	KT_ASSERT_EQ(vt.back, total);			/* the top */
	KT_ASSERT(row_is(-vt.back, "L1"));
	lt_vt_bar(&vt, 2);
	KT_ASSERT_EQ(vt.back, total - 2);
	lt_vt_bar(&vt, total + 100);
	KT_ASSERT_EQ(vt.back, 0);			/* the foot */

	/* the bar told of all the rows, written only when it changes */
	lt_vt_wind(&vt, 4);
	bar_writes = 0;
	lt_vt_draw(&vt, &w, TRUE, TRUE);
	KT_ASSERT(bar_told.lo == 0 && bar_told.hi == total + 5 && bar_told.clo == total - 4 && bar_told.chi == total + 1);
	lt_vt_draw(&vt, &w, TRUE, FALSE);
	KT_ASSERT_EQ(bar_writes, 1);
	lt_vt_wind(&vt, -vt.back);
	lt_vt_draw(&vt, &w, TRUE, FALSE);
	KT_ASSERT(bar_writes == 2 && bar_told.clo == total && bar_told.chi == total + 5);

	/* the cell under the pointer is the history's while wound back */
	{
		INT	r, c;

		lt_vt_wind(&vt, 3);
		KT_ASSERT(lt_vt_cell(&vt, LT_PAD + 1, LT_PAD + 1, &r, &c) && r == -3 && c == 0);
		lt_vt_wind(&vt, -3);
	}

	/* the wheel: the view wound with no mouse asked for, three rows a notch */
	KT_ASSERT_EQ(lt_vt_wheel(&vt, 2, 0, 0, 0, b, sizeof(b)), 0);
	KT_ASSERT_EQ(vt.back, 2 * LT_WHEEL);
	KT_ASSERT_EQ(lt_vt_wheel(&vt, -1, 0, 0, 0, b, sizeof(b)), 0);
	KT_ASSERT_EQ(vt.back, LT_WHEEL);
	lt_vt_wind(&vt, -vt.back);

	/* the mouse asked for: buttons 64 and 65 at the cell, in SGR's form and the old one */
	put_s("\033[?1000h\033[?1006h");
	n = lt_vt_wheel(&vt, 1, 0, LT_PAD + 2 * 8 + 1, LT_PAD + LT_LH + 1, b, sizeof(b));
	b[n] = 0;
	KT_ASSERT(n == 10 && same(b, (CONST UB *)"\033[<64;3;2M", 10));
	n = lt_vt_wheel(&vt, -2, 0, 0, 0, b, sizeof(b));
	KT_ASSERT(n == 20 && same(b, (CONST UB *)"\033[<65;1;1M\033[<65;1;1M", 20));
	put_s("\033[?1006l");
	n = lt_vt_wheel(&vt, 1, 0, 0, 0, b, sizeof(b));
	KT_ASSERT(n == 6 && b[2] == 'M' && b[3] == 32 + 64 && b[4] == 33 && b[5] == 33);
	/* a press reported, and none with Shift held (the selection's then) */
	n = lt_vt_report(&vt, VTP_PRESS, 0, 0, LT_PAD, LT_PAD, TRUE, b);
	KT_ASSERT(n == 6 && b[3] == 32);
	KT_ASSERT_EQ(lt_vt_report(&vt, VTP_PRESS, 0, VTM_SHIFT, LT_PAD, LT_PAD, TRUE, b), -1);
	put_s("\033[?1000l");
	KT_ASSERT_EQ(lt_vt_report(&vt, VTP_PRESS, 0, 0, LT_PAD, LT_PAD, TRUE, b), -1);

	/* the second screen with no mouse: the keys of the cursor, three a notch */
	put_s("\033[?1049h");
	n = lt_vt_wheel(&vt, 1, 0, 0, 0, b, sizeof(b));
	KT_ASSERT(n == 9 && same(b, (CONST UB *)"\033[A\033[A\033[A", 9));
	n = lt_vt_wheel(&vt, -1, 0, 0, 0, b, sizeof(b));
	KT_ASSERT(n == 9 && b[2] == 'B');
	KT_ASSERT_EQ(vt.back, 0);
	put_s("\033[?1049l");
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

/* The selection in the history goes up with the rows; the oldest given up when the room is full */
LOCAL void test_vt_hist_full( void )
{
	UB	t[64];
	INT	n, held;

	begin(5, 20);
	put_lines(1, 10);
	lt_vt_sel(&vt, -2, 0, -1, 1);			/* L5, L6 */
	n = lt_vt_sel_text(&vt, t, sizeof(t));
	KT_ASSERT(n == 5 && same(t, (CONST UB *)"L5\nL6", 5));
	put_lines(11, 12);
	KT_ASSERT(vt.sel && vt.sa_r == -4);
	n = lt_vt_sel_text(&vt, t, sizeof(t));
	KT_ASSERT(n == 5 && same(t, (CONST UB *)"L5\nL6", 5));

	/* far more than its room holds: the newest kept, the oldest gone, and the selection with them */
	put_lines(13, 20000);
	held = lt_vt_hist_rows(&vt);
	KT_ASSERT(held > 100 && held < 19996);
	KT_ASSERT(!vt.sel);
	KT_ASSERT(row_is(-1, "L19996"));
	KT_ASSERT(row_text(-held, t) > 0 && t[0] == 'L');
	KT_ASSERT(vt.hist.t1 - vt.hist.t0 <= (UD)vt.hist.tcap);
	end();
	KT_ASSERT_EQ(mem_maps, 0);

	/* no room for it: nothing kept, the screen as before */
	begin(5, 20);
	mem_fail = TRUE;
	put_lines(1, 10);
	KT_ASSERT_EQ(lt_vt_hist_rows(&vt), 0);
	KT_ASSERT(row_is(0, "L7"));
	mem_fail = FALSE;
	end();
	KT_ASSERT_EQ(mem_maps, 0);
}

EXPORT void ktest_lterm( void )
{
	KT_RUN(test_vt_big);
	KT_RUN(test_vt_scroll);
	KT_RUN(test_vt_resize);
	KT_RUN(test_vt_nomem);
	KT_RUN(test_vt_fit);
	KT_RUN(test_vt_params);
	KT_RUN(test_vt_colours);
	KT_RUN(test_vt_modes);
	KT_RUN(test_vt_answers);
	KT_RUN(test_vt_strings);
	KT_RUN(test_vt_wide);
	KT_RUN(test_vt_keys);
	KT_RUN(test_vt_hist);
	KT_RUN(test_vt_hist_wrap);
	KT_RUN(test_vt_hist_view);
	KT_RUN(test_vt_hist_full);
}
