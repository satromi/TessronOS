/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	calc_test.c
 *	基本表計算: the program's own test (design 11.13)
 *
 *	Started with "selftest" (tests/ktest/ktest_calc.c starts it so), the
 *	program works out the sheets of calc_cases.h with its engine and
 *	compares every cell's words with what the plugin's own formula
 *	methods and formula.min.js gave for them (tools/calc_cases.js); a
 *	program built without V8 is held to the sheets its small evaluator
 *	knows. It draws the charts of the table as the record keeps them and
 *	compares them with the plugin's, byte for byte, and reads and writes
 *	the records of the table, reads a sheet by a work of a task of its
 *	own and stops another (lib/libtv/tv_work.c), and works the parts of
 *	the 操作パネル on a sheet of its own (calc_panel.c). It says on the console what
 *	differed and "calc: selftest N of M" at the end; its exit code is 0
 *	when all of them matched.
 */

#include "calc.h"
#include "calc_cases.h"
#include <tk/syscall.h>

#define N_OF(a)		( (INT)( sizeof(a) / sizeof((a)[0]) ) )

typedef struct {
	INT	col, row;
	char	w[256];
} SEEN;

static SEEN	seen[64];
static INT	nseen;

static void got( int col, int row, const unsigned char *s, int len, void *arg )
{
	INT	i;

	(void)arg;
	for ( i = 0; i < nseen && !( seen[i].col == col && seen[i].row == row ); i++ ) ;
	if ( i == nseen ) {
		if ( nseen == N_OF(seen) ) return;
		nseen++;
	}
	seen[i].col = col;
	seen[i].row = row;
	snprintf(seen[i].w, sizeof(seen[i].w), "%.*s", len, (CONST char *)s);
}

static CONST char *seen_of( INT col, INT row )
{
	INT	i;

	for ( i = 0; i < nseen; i++ ) {
		if ( seen[i].col == col && seen[i].row == row ) return seen[i].w;
	}
	return "";
}

static void cell_ref( CONST char *s, INT *p_col, INT *p_row )
{
	(void)cx_cell_parse((CONST UB *)s, (INT)strlen(s), p_col, p_row);
}

/* How many times w is in s */
static INT count_of( CONST char *s, CONST char *w )
{
	INT	n = 0;

	while ( ( s = strstr(s, w) ) != NULL ) {
		n++;
		s += strlen(w);
	}
	return n;
}

/* A cell's words set straight in the sheet, as a record read sets them */
static void put_words( INT col, INT row, CONST char *w )
{
	CXCELL	*c = cx_make(&g_s, col, row);

	if ( c != NULL ) (void)cx_set_text(c, (CONST UB *)w);
	cx_grow(&g_s, col, row);
}

/*
 * Charts of many series (70, more than the 64 a table of a fixed size
 * once held) and of many labels (520, more than 512, the last of them
 * 600 bytes long): every series and every label drawn, and the chart
 * written to a record, read back, and drawn again the same.
 */
static void many_charts( INT *pass, INT *all )
{
	static CONST struct {
		INT	nl, ns, kind;
	} t[] = {
		{ 2, 70, CX_CH_BAR }, { 520, 1, CX_CH_LINE },
	};
	static CONST char *CONST kinds[CX_CH_KINDS] = { "clustered-bar", "stacked-bar", "line", "stacked-line" };
	char	s[200], *longw = malloc(601);
	INT	i, k, col0, row0;
	BOOL	metrics = (BOOL)( dp_text_width((CONST UB *)"x", 10) > 0 );	/* the letters' widths are known only with a screen */

	if ( longw == NULL ) {
		note("selftest many: no memory");
		*all += 1;
		return;
	}
	memset(longw, 'x', 600);
	longw[600] = 0;
	cell_ref("A1", &col0, &row0);
	for ( i = 0; i < N_OF(t); i++ ) {
		CXCHART	c;
		CTBUF	b1, b2, b3;
		INT	shapes, want;
		BOOL	ok;

		cx_init(&g_s);
		for ( k = 0; k < t[i].nl; k++ ) {
			char	w[16];

			snprintf(w, sizeof(w), "L%d", k + 1);
			put_words(col0, row0 + k, ( k == t[i].nl - 1 && t[i].nl > 2 ) ? longw : w);
		}
		for ( k = 0; k < t[i].ns; k++ ) {
			char	w[16];

			snprintf(w, sizeof(w), "%d", k + 1);
			put_words(col0 + 1 + k, row0, w);
		}
		memset(&c, 0, sizeof(c));
		c.kind = t[i].kind;
		snprintf(c.name, sizeof(c.name), "%s", kinds[c.kind]);
		c.left = 100;
		c.top = 0;
		c.right = 500;
		c.bottom = 300;
		c.has_range = TRUE;
		c.range.c0 = col0;
		c.range.r0 = row0;
		c.range.c1 = col0 + t[i].ns;
		c.range.r1 = row0 + t[i].nl - 1;
		(void)cx_chart_add(&g_s, &c);

		/* every series and every label in its shapes */
		ct_buf_grow(&b1, 64 * 1024, ct_more);
		chart_xml(&b1, &g_s, 0, NULL);
		shapes = b1.fail ? -1 : ( t[i].kind == CX_CH_BAR ) ? count_of((char *)b1.p, "<rect ") - 1
								    : count_of((char *)b1.p, "<ellipse ");
		want = t[i].nl * t[i].ns;
		ok = (BOOL)( shapes == want && count_of((char *)b1.p, "<document>") == t[i].nl );
		/* a label longer than its box is cut with "…" (not drawn whole to be clipped) */
		if ( ok && t[i].nl > 2 && metrics ) ok = (BOOL)( strstr((char *)b1.p, longw) == NULL );
		*all += 1;
		if ( ok ) *pass += 1;
		snprintf(s, sizeof(s), "selftest many %d: %d labels %d series, %d shapes of %d, %s", i, t[i].nl, t[i].ns,
			 shapes, want, ok ? "ok" : "differs");
		note(s);

		/* written to a record and read back: the same chart */
		ct_buf_grow(&b2, 64 * 1024, ct_more);
		cx_write(&b2, &g_s, (CONST UB *)"many", chart_xml, NULL);
		cx_free_all(&g_s);
		cx_init(&g_s);
		ok = (BOOL)( !b1.fail && !b2.fail && cx_read(&g_s, b2.p, b2.n) >= E_OK && g_s.nch == 1 &&
			     g_s.ch[0].has_range && g_s.ch[0].range.c1 == c.range.c1 && g_s.ch[0].range.r1 == c.range.r1 );
		ct_buf_grow(&b3, 64 * 1024, ct_more);
		if ( ok ) chart_xml(&b3, &g_s, 0, NULL);
		ok = (BOOL)( ok && !b3.fail && strcmp((char *)b3.p, (char *)b1.p) == 0 );
		*all += 1;
		if ( ok ) *pass += 1;
		snprintf(s, sizeof(s), "selftest many %d: the record of %d bytes read back %s", i, b2.n, ok ? "the same" : "differs");
		note(s);
		(void)ct_more(b1.p, 0);
		(void)ct_more(b2.p, 0);
		(void)ct_more(b3.p, 0);
		cx_free_all(&g_s);
	}
	/* a label's words cut to the box: "…" at the end of the cut ones, the short ones whole */
	{
		char	*cut = fit_text((CONST UB *)longw, 10, 100), *keep = fit_text((CONST UB *)"L1", 10, 100);
		INT	n = ( cut != NULL ) ? (INT)strlen(cut) : 0;
		BOOL	ok = (BOOL)( cut != NULL && keep != NULL && strcmp(keep, "L1") == 0
				     && ( !metrics || ( n > 3 && n < 600 && strcmp(cut + n - 3, "…") == 0
							&& dp_text_width((CONST UB *)cut, 10) <= 100 ) ) );

		*all += 1;
		if ( ok ) *pass += 1;
		snprintf(s, sizeof(s), "selftest many: a label of 600 bytes cut to %d bytes with the ellipsis %s", n, ok ? "ok" : "differs");
		note(s);
		free(cut);
		free(keep);
	}
	free(longw);
}

/*
 * The work of a task of its own (lib/libtv/tv_work.c): a sheet of 20000
 * cells read by a work as the program reads one it opens (cx_read_go),
 * the same as read at once, with its notices at the program's channel
 * and an end seen; and a work that would not end, asked to stop, ending
 * with E_ABORT soon after.
 */
typedef struct {
	CONST UB	*x;
	INT		n;
	CXSHEET		s;
	INT		goes;
} WREAD;

static BOOL wread_go( INT done, INT total, void *arg )
{
	return tw_go((TV_WORK *)arg, done, total);
}

static ER wread( TV_WORK *w, void *arg )
{
	WREAD	*r = (WREAD *)arg;

	tw_step(w, "selftest");
	return cx_read_go(&r->s, r->x, r->n, wread_go, w);
}

static ER wforever( TV_WORK *w, void *arg )
{
	INT	*p = (INT *)arg;

	while ( tw_go(w, ++*p, 0) ) (void)tk_dly_tsk(2);
	return E_ABORT;
}

/* The work's notices read from port until it ends (stop: 中止 asked at its first) */
static INT work_until_end( TV_WORK *w, ID port, BOOL stop, INT *p_notes )
{
	T_OBNTM	m;
	SZ	asz = 0;
	UD	t0 = ui_now();

	while ( ui_now() - t0 < 20000 ) {
		INT	e;

		if ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, 1000) < E_OK ) continue;
		e = tw_event(w, &m);
		if ( e == TW_NOT ) continue;
		(*p_notes)++;
		if ( e == TW_ENDED ) return (INT)( ui_now() - t0 );
		if ( stop ) tw_stop(w);
	}
	return -1;
}

static void work_test( INT *pass, INT *all )
{
	TS_UUID		ch;
	T_OBCRE		c;
	ID		port;
	TV_WORK		w;
	WREAD		r;
	CTBUF		b;
	CXSHEET		one;
	INT		i, ms, notes = 0, count = 0;
	char		s[160], t[16];
	BOOL		same;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	port = ( ob_cre_obj(&c, &ch) >= E_OK ) ? ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) : E_NOEXS;
	*all += 2;
	if ( port <= 0 ) {
		note("selftest work: no channel");
		return;
	}

	/* the sheet written, read by a work and at once, the two compared */
	cx_free_all(&g_s);
	cx_init(&g_s);
	for ( i = 0; i < 20000; i++ ) {
		snprintf(t, sizeof(t), "%d", i * 7);
		put_words(1 + i % 10, 1 + i / 10, t);
	}
	ct_buf_grow(&b, 1024 * 1024, ct_more);
	cx_write(&b, &g_s, (CONST UB *)"work", chart_xml, NULL);
	cx_free_all(&g_s);
	cx_init(&g_s);
	memset(&r, 0, sizeof(r));
	cx_init(&r.s);
	r.x = b.p;
	r.n = b.n;
	cx_init(&one);
	(void)cx_read(&one, b.p, b.n);
	ms = -1;
	if ( !b.fail && tw_start(&w, port, wread, &r) >= E_OK ) ms = work_until_end(&w, port, FALSE, &notes);
	same = (BOOL)( ms >= 0 && w.er == E_OK && r.s.n == one.n && r.s.n == 20000 );
	for ( i = 0; same && i < one.n; i++ ) {
		same = (BOOL)( r.s.c[i]->col == one.c[i]->col && r.s.c[i]->row == one.c[i]->row
			       && strcmp((CONST char *)r.s.c[i]->text, (CONST char *)one.c[i]->text) == 0 );
	}
	snprintf(s, sizeof(s), "selftest work read %d cells in %d ms, %d notices (%d)%s", r.s.n, ms, notes,
		 (INT)w.er, same ? "" : ": not the same");
	note(s);
	if ( same && !tw_busy(&w) ) (*pass)++;
	cx_free_all(&r.s);
	cx_free_all(&one);
	(void)ct_more(b.p, 0);

	/* 中止: a work that goes on until it is asked to stop */
	notes = 0;
	ms = -1;
	if ( tw_start(&w, port, wforever, &count) >= E_OK ) ms = work_until_end(&w, port, TRUE, &notes);
	snprintf(s, sizeof(s), "selftest work stopped in %d ms after %d steps (%d)", ms, count, (INT)w.er);
	note(s);
	if ( ms >= 0 && w.er == E_ABORT && !tw_busy(&w) ) (*pass)++;

	ob_cls_obj(port);
	(void)ob_del_obj(&ch);
}

/*
 * The content object (design 10.11.3): the elements the program writes,
 * put together (shc_compose), are what cx_write writes of the sheet --
 * when a record is read, and after each change made as the window makes
 * it: a cell typed in, one far beyond the others and then cleared, a
 * column made wider, cells joined, a chart put in
 */
#define BIG_ROWS	20000		/* the larger sheet: 200000 cells */
#define BIG_COLS	10
#define BIG_MORE	50		/* rows put after them, one operation each */

static BOOL content_same( CONST char *what, INT i )
{
	CONST T_SHCW	*w;
	UB		*x = NULL;
	SZ		n = 0;
	CTBUF		b;
	BOOL		ok = FALSE;
	char		s[200];

	do content_sync(); while ( content_busy() );
	w = content_writer();
	ct_buf_grow(&b, 64 * 1024, ct_more);
	cx_write(&b, &g_s, g_name, chart_xml, NULL);
	if ( w != NULL && !b.fail && shc_compose(w, &x, &n) >= E_OK ) {
		ok = (BOOL)( n == (SZ)b.n && memcmp(x, b.p, (size_t)n) == 0 );
		if ( !ok ) {
			SZ	at;

			for ( at = 0; at < n && at < (SZ)b.n && x[at] == b.p[at]; at++ ) ;
			snprintf(s, sizeof(s), "selftest content %d %s differs at %d of %d/%d: \"%.50s\"", i, what, (INT)at,
				 (INT)n, b.n, ( at < n ) ? (char *)x + at : "");
			note(s);
		}
	} else {
		snprintf(s, sizeof(s), "selftest content %d %s: no content", i, what);
		note(s);
	}
	free(x);
	(void)ct_more(b.p, 0);
	return ok;
}

static void content_test( INT *pass, INT *all )
{
	INT	i, k, ok = 0, n = 0;
	char	s[80];

	for ( i = 0; i < N_OF(calc_records); i++ ) {
		INT	cols, rows;
		CXRANGE	r;
		CXCHART	c;

		(void)ce_reset();
		cx_init(&g_s);
		(void)cx_read(&g_s, (CONST UB *)calc_records[i].in, (INT)strlen(calc_records[i].in));
		cx_order(&g_s);
		cx_grow(&g_s, CX_COLS, CX_ROWS);
		g_col = g_acol = g_row = g_arow = 1;
		g_cells_on = TRUE;
		content_start(0);
		changed_all();
		n++;	ok += content_same("read", i);
		cell_text(2, 2, (CONST UB *)"<中身> & \"x\"");
		n++;	ok += content_same("typed", i);
		cx_extent(&g_s, &cols, &rows);
		cell_text(cols + 2, rows + 3, (CONST UB *)"=1+2");
		n++;	ok += content_same("far", i);
		cell_text(1, rows + 1, (CONST UB *)"7");
		n++;	ok += content_same("row", i);
		cell_clear(cols + 2, rows + 3);
		n++;	ok += content_same("cleared", i);
		cx_set_width(&g_s, 1, 133);
		cx_set_height(&g_s, 2, 41);
		changed(NULL);
		n++;	ok += content_same("sizes", i);
		r.c0 = 1;  r.r0 = 3;  r.c1 = 2;  r.r1 = 4;
		if ( cx_merge_of(&g_s, 1, 3) < 0 && cx_merge_add(&g_s, &r) ) {
			changed(&r);
			n++;	ok += content_same("joined", i);
		}
		memset(&c, 0, sizeof(c));
		c.kind = CX_CH_BAR;
		snprintf(c.name, sizeof(c.name), "clustered-bar");
		c.left = 400;  c.top = 30;  c.right = 600;  c.bottom = 230;
		c.has_range = TRUE;
		c.range.c0 = 1;  c.range.r0 = 1;  c.range.c1 = 2;  c.range.r1 = 3;
		if ( cx_chart_add(&g_s, &c) ) {
			changed(NULL);
			n++;	ok += content_same("chart", i);
			cell_text(2, 1, (CONST UB *)"42");
			n++;	ok += content_same("charted", i);
		}
		for ( k = 0; k < 3; k++ ) cell_text(k + 1, 1, (CONST UB *)"");
		g_col = 3;  g_row = 2;  g_acol = 1;  g_arow = 1;
		n++;	ok += content_same("selected", i);
		content_end();
		cx_free_all(&g_s);
	}
	/*
	 * A larger sheet: how long it takes to write it whole, and then each
	 * operation that puts a row in after the last (the elements put
	 * before the end of the rows, and the order numbered as it needs)
	 */
	{
		INT	r, c, most = 0, sum = 0;
		UD	t0, built;
		char	w[16];

		cx_init(&g_s);
		for ( r = 1; r <= BIG_ROWS; r++ ) {
			for ( c = 1; c <= BIG_COLS; c++ ) {
				CXCELL	*cl = cx_make(&g_s, c, r);

				snprintf(w, sizeof(w), "%d", r * 10 + c);
				if ( cl != NULL ) (void)cx_set_text(cl, (CONST UB *)w);
			}
		}
		cx_grow(&g_s, CX_COLS, CX_ROWS);
		g_col = g_acol = g_row = g_arow = 1;
		content_start(0);
		changed_all();
		t0 = ui_now();
		do content_sync(); while ( content_busy() );
		built = ui_now() - t0;
		for ( r = BIG_ROWS + 1; r <= BIG_ROWS + BIG_MORE; r++ ) {
			UD	d;

			for ( c = 1; c <= BIG_COLS; c++ ) {
				CXCELL	*cl = cx_make(&g_s, c, r);

				if ( cl != NULL ) (void)cx_set_text(cl, (CONST UB *)"9");
			}
			cx_grow(&g_s, BIG_COLS, r);
			changed_cell(1, r);
			changed_cell(BIG_COLS, r);
			t0 = ui_now();
			content_sync();
			d = ui_now() - t0;
			sum += (INT)d;
			if ( (INT)d > most ) most = (INT)d;
		}
		n++;	ok += content_same("big", 0);
		snprintf(s, sizeof(s), "selftest content big %d cells written in %d ms; a row after them in %d ms at most, %d ms in all for %d",
			 BIG_ROWS * BIG_COLS, (INT)built, most, sum, BIG_MORE);
		note(s);
		content_end();
		cx_free_all(&g_s);
	}
	snprintf(s, sizeof(s), "selftest content %d of %d", ok, n);
	note(s);
	*pass += ok;
	*all += n;
}

INT selftest( void )
{
	INT	i, k, pass = 0, all = 0;
	BOOL	v8;
	char	s[400];
	UB	*buf = malloc(256 * 1024);
	CTBUF	b;

	if ( buf == NULL || ce_start() < 0 ) {
		note("selftest: the engine cannot be started");
		return 2;
	}
	v8 = (BOOL)( strncmp(ce_name(), "V8", 2) == 0 );
	snprintf(s, sizeof(s), "selftest engine %s", ce_name());
	note(s);

	/* the formulas */
	for ( i = 0; i < N_OF(calc_sheets); i++ ) {
		CONST CALC_SHEET	*sh = &calc_sheets[i];

		if ( !v8 && !sh->c ) continue;
		(void)ce_reset();
		nseen = 0;
		for ( k = 0; k < sh->n; k++ ) {
			INT	col, row;

			cell_ref(sh->cells[k].cell, &col, &row);
			(void)ce_set(col, row, (CONST UB *)sh->cells[k].set);
			(void)ce_taken(got, NULL);
		}
		for ( k = 0; k < sh->n; k++ ) {
			INT		col, row;
			CONST char	*w;

			cell_ref(sh->cells[k].cell, &col, &row);
			w = seen_of(col, row);
			all++;
			if ( strcmp(w, sh->cells[k].shows) == 0 ) {
				pass++;
			} else {
				snprintf(s, sizeof(s), "selftest sheet %d %s %s: \"%s\", not \"%s\"", i, sh->cells[k].cell,
					 sh->cells[k].set, w, sh->cells[k].shows);
				note(s);
			}
		}
	}

	/* a range of two cells is the list of their numbers, not a [row,col] reference */
	{
		static CONST struct {
			CONST char	*cell, *set, *shows;
		} two[] = {
			{ "A1", "10", "10" }, { "A2", "20", "20" }, { "B1", "5", "5" },
			{ "C1", "=SUM(A1:A2)", "30" }, { "C2", "=AVERAGE(A1:B1)", "7.5" },
			{ "C3", "=MAX(A1:A2)*2", "40" }, { "C4", "=SUM(A1:A1)", "10" },
		};

		(void)ce_reset();
		nseen = 0;
		for ( k = 0; k < N_OF(two); k++ ) {
			INT	col, row;

			cell_ref(two[k].cell, &col, &row);
			(void)ce_set(col, row, (CONST UB *)two[k].set);
			(void)ce_taken(got, NULL);
		}
		for ( k = 0; k < N_OF(two); k++ ) {
			INT		col, row;
			CONST char	*w;

			cell_ref(two[k].cell, &col, &row);
			w = seen_of(col, row);
			all++;
			if ( strcmp(w, two[k].shows) == 0 ) {
				pass++;
			} else {
				snprintf(s, sizeof(s), "selftest two cells %s %s: \"%s\", not \"%s\"", two[k].cell,
					 two[k].set, w, two[k].shows);
				note(s);
			}
		}
	}

	/* a cell read from a record, and a formula copied */
	for ( i = 0; i < N_OF(calc_old); i++ ) {
		UB	out[256];

		(void)cx_old_form((CONST UB *)calc_old[i].in, (INT)strlen(calc_old[i].in), out, sizeof(out));
		all++;
		if ( strcmp((char *)out, calc_old[i].out) == 0 ) pass++;
		else note("selftest a conversion differs");
	}
	for ( i = 0; i < N_OF(calc_adj); i++ ) {
		UB	out[256];

		(void)cx_move_refs((CONST UB *)calc_adj[i].in, (INT)strlen(calc_adj[i].in), calc_adj[i].dc, calc_adj[i].dr,
				   CX_COLS, CX_ROWS, out, sizeof(out));
		all++;
		if ( strcmp((char *)out, calc_adj[i].out) == 0 ) pass++;
		else note("selftest a move of references differs");
	}

	/* the charts: the cells set as typing sets them, each chart written as the record keeps it */
	(void)ce_reset();
	cx_init(&g_s);
	for ( k = 0; k < N_OF(calc_chart_cells); k++ ) {
		INT	col, row;

		cell_ref(calc_chart_cells[k].cell, &col, &row);
		cell_text(col, row, (CONST UB *)calc_chart_cells[k].set);
	}
	if ( !v8 ) {
		/* the small evaluator's words are the engine's for these cells too */
		note("selftest charts with the small evaluator");
	}
	for ( i = 0; i < N_OF(calc_charts); i++ ) {
		CONST CALC_CHART	*t = &calc_charts[i];
		CXCHART			c;

		memset(&c, 0, sizeof(c));
		snprintf(c.name, sizeof(c.name), "%s", t->kind);
		for ( c.kind = 0; c.kind < CX_CH_KINDS; c.kind++ ) {
			static CONST char *CONST kinds[CX_CH_KINDS] = { "clustered-bar", "stacked-bar", "line", "stacked-line" };

			if ( strcmp(kinds[c.kind], t->kind) == 0 ) break;
		}
		c.left = t->x;
		c.top = t->y;
		c.right = t->x + t->w;
		c.bottom = t->y + t->h;
		c.has_range = cx_range_parse((CONST UB *)t->range, (INT)strlen(t->range), &c.range);
		(void)cx_chart_add(&g_s, &c);
		ct_buf(&b, buf, 256 * 1024);
		chart_xml(&b, &g_s, g_s.nch - 1, NULL);
		all++;
		if ( !b.fail && strcmp((CONST char *)b.p, t->xml) == 0 ) {
			pass++;
		} else {
			INT	at;

			for ( at = 0; b.p[at] != 0 && b.p[at] == (UB)t->xml[at]; at++ ) ;
			snprintf(s, sizeof(s), "selftest chart %d %s differs at %d: \"%.60s\"", i, t->kind, at, (char *)b.p + at);
			note(s);
		}
	}
	cx_free_all(&g_s);

	/* the records read and written again */
	for ( i = 0; i < N_OF(calc_records); i++ ) {
		CONST CALC_RECORD	*r = &calc_records[i];
		CONST char		*nm = strstr(r->in, "filename=\"");
		UB			name[64];

		cx_init(&g_s);
		snprintf((char *)name, sizeof(name), "%.*s", nm ? (int)( strchr(nm + 10, '"') - ( nm + 10 ) ) : 0, nm ? nm + 10 : "");
		(void)cx_read(&g_s, (CONST UB *)r->in, (INT)strlen(r->in));
		ct_buf(&b, buf, 256 * 1024);
		cx_write(&b, &g_s, name, chart_xml, NULL);
		all++;
		if ( !b.fail && strcmp((CONST char *)b.p, r->out) == 0 ) {
			pass++;
		} else {
			INT	at;

			for ( at = 0; b.p[at] != 0 && b.p[at] == (UB)r->out[at]; at++ ) ;
			snprintf(s, sizeof(s), "selftest record %d differs at %d: \"%.60s\"", i, at, (char *)b.p + at);
			note(s);
		}
		cx_free_all(&g_s);
	}
	free(buf);
	many_charts(&pass, &all);
	work_test(&pass, &all);
	content_test(&pass, &all);

	/* the 操作パネル: its parts and what they do */
	{
		INT	pall = 0, ppass;

		(void)ce_reset();
		ppass = panel_test(&pall);
		snprintf(s, sizeof(s), "selftest panel %d of %d", ppass, pall);
		note(s);
		pass += ppass;
		all += pall;
	}
	snprintf(s, sizeof(s), "selftest %d of %d", pass, all);
	note(s);
	ce_end();
	return ( pass == all ) ? 0 : 1;
}
