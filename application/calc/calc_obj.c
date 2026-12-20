/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	calc_obj.c
 *	基本表計算: the object, its record, the desktop and the tray
 *	(design 11.13)
 *
 *	The record is read once when the program starts and written when the
 *	person saves. The objects the links of the sheet point at are
 *	counted when it is written: a link that came since the last writing
 *	counts its object once more, one that went once less, unless the
 *	store counts the links of its records itself.
 *
 *	The 仮身操作, 実身操作 and 実行 of a link in a cell are lib/libtv's
 *	(ts/tvvop.h), the desktop asked as for any program's link; what it
 *	answers the link is to become is written into the cell, and a link
 *	to a copy it made is put in the first empty cell under it. Links dropped on the window are put in the
 *	cells from the one they were let go over to the right, one a cell;
 *	a link carried out of the window is put where it is let go.
 *
 *	The tray: cells copied go to it as text (their words, a tab between
 *	the columns and a paragraph a row), or, when they hold links, as a
 *	figure of the links. The program keeps the cells themselves too --
 *	their formulas, their look -- and pastes them back as they were while
 *	what it put in the tray is still the set in hand; anything else in
 *	hand is pasted as its words in one cell, or its links in a row.
 */

#include "calc.h"
#include <ts/json.h>
#include <ts/obatr.h>
#include <ts/hid.h>
#include <ts/tray.h>
#include <ts/tadlnk.h>
#include <ts/tvvop.h>
#include "../dtask.h"
#include <ts/tvwork.h>

/* The words of the next request and the last answer, as long as they are (dtask.h) */
static DTASK	g_dq;

/* ---------------------------------------------------------------- records */

static UB *rec_read( CONST TS_UUID *u, INT recno, INT *p_len )
{
	UB	*buf = NULL;
	INT	len = ui_rec_all(u, recno, 1, &buf);

	if ( len < 0 || buf == NULL ) {
		free(buf);
		*p_len = 0;
		return NULL;
	}
	buf[len] = 0;
	*p_len = len;
	return buf;
}

static ER vol_of( CONST TS_UUID *obj, TS_UUID *p_vol, void *arg )
{
	return ob_ref_vid(obj, p_vol, NULL);
}

/*
 * Record 0 of an object written whole, its links first made to say on
 * which volume their objects are, as seen from the object's (design 8.3),
 * as the desktop does when it saves
 */
static ER rec_write( CONST TS_UUID *u, CONST UB *data, INT len )
{
	TS_UUID	hv, mine;
	UB	*fixed = NULL;
	INT	changed = 0;
	ID	k;
	ER	er;

	if ( ob_ref_vid(u, &hv, &mine) >= E_OK
	  && ( fixed = malloc((size_t)tad_lnk_vol_room(data, (SZ)len)) ) != NULL ) {
		SZ	n = tad_lnk_vol_fix(data, (SZ)len, fixed, &hv, &mine, vol_of, NULL, &changed);

		if ( changed > 0 ) {
			data = fixed;
			len = (INT)n;
		}
	}
	k = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( k <= 0 ) {
		free(fixed);
		return (ER)k;
	}
	/* replaced in one change: a cut in the power leaves the old record or the new one */
	er = ob_rpl_rec(k, 0, data, (SZ)len);
	ob_cls_obj(k);
	free(fixed);
	return er;
}

UB *name_of( CONST TS_UUID *u )
{
	UB	*nm = ui_obj_name(u);

	return ( nm != NULL ) ? nm : (UB *)calloc(1, 1);
}

INT meta_of( CONST TS_UUID *u )
{
	UB	*m = NULL;
	INT	n;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);

	/* the metadata whole, in memory of its own: the last one read let go */
	if ( g_meta != g_meta_none ) free(g_meta);
	g_meta = g_meta_none;
	if ( k <= 0 ) return 0;
	n = ob_atr_read(k, 0, &m);
	ob_cls_obj(k);
	if ( n <= 0 ) {
		free(m);
		return 0;
	}
	g_meta = (char *)m;
	return n;
}

void new_vobjid( TS_UUID *u )
{
	static UB	seq;

	memset(u, 0, sizeof(*u));
	if ( ts_gen_uuid(u) < E_OK ) {
		*u = g_obj;
		u->b[15] ^= ++seq;
		u->b[14] ^= 0x3C;
	}
}

BOOL link_target( CONST CXCELL *c, TS_UUID *u )
{
	return (BOOL)( c != NULL && c->kind == CX_LINK && c->el != NULL && ct_target(c->el, c->ellen, u) );
}

/* ---------------------------------------------------------------- the engine */

static void taken_one( int col, int row, const unsigned char *s, int len, void *arg )
{
	CXCELL	*c = cx_get(&g_s, col, row);

	(void)arg;
	if ( c != NULL && c->kind == CX_TEXT ) (void)cx_set_shown(c, s, len);
}

/* ---------------------------------------------------------------- the engine's work */

/*
 * Working a formula out again can take seconds on a large sheet (a cell
 * of a column that 100000 cells' SUM names), and so can writing the
 * record. Once the window is being worked (eng_async), they are done by
 * a work of their own (lib/libtv/tv_work.c): a cell typed puts its words
 * in the sheet at once and hands the engine to the work, which works out
 * what names the cell and gathers what each cell changed now shows; the
 * program's task goes on drawing the sheet and, when the work ends, puts
 * those words in the cells. Until then the engine is the work's alone,
 * and the program holds every press, key and choice of the menu and the
 * 操作パネル it is told of (eng_hold) and hands them on in order once the
 * work has ended (eng_event), for they may change the sheet or ask the
 * engine. Saving writes the record from the sheet, which nothing changes
 * meanwhile. The program's own test, with no window, does all this at
 * once as before.
 */
#define EJ_SET		1		/* ce_set, then what changed */
#define EJ_CLEAR	2		/* ce_clear, then what changed */
#define EJ_BULK		3		/* ce_bulk(0): many cells put in, worked out together */
#define EJ_SAVE		4		/* the record written */

typedef struct {
	INT	col, row;
	UB	*w;			/* the words it shows now (malloc) */
	INT	len;
} TAKEN;

typedef struct {
	INT	kind;
	INT	col, row;
	UB	*text;			/* EJ_SET: the words given (malloc) */
	TAKEN	*t;			/* what changed, gathered by the work */
	INT	nt, mt;
	BOOL	fail;			/* no memory for what changed: every cell taken again */
	BOOL	close_after;		/* EJ_SAVE: the window closes when saved */
	ER	er;
} EJOB;

static TV_WORK	g_eng;
static EJOB	g_ej;
static BOOL	g_async;
static T_OBNTM	*g_held;		/* what the window was told while the work went on */
static INT	g_nheld, g_mheld;

void eng_async( BOOL on )
{
	g_async = on;
}

BOOL eng_busy( void )
{
	return tw_busy(&g_eng);
}

static void gather( int col, int row, const unsigned char *s, int len, void *arg )
{
	EJOB	*j = (EJOB *)arg;
	TAKEN	*t;

	if ( j->fail ) return;
	if ( j->nt == j->mt ) {
		INT	m = ( j->mt == 0 ) ? 256 : j->mt * 2;

		t = realloc(j->t, sizeof(TAKEN) * (size_t)m);
		if ( t == NULL ) {
			j->fail = TRUE;
			return;
		}
		j->t = t;
		j->mt = m;
	}
	t = &j->t[j->nt];
	t->w = malloc((size_t)len + 1);
	if ( t->w == NULL ) {
		j->fail = TRUE;
		return;
	}
	memcpy(t->w, s, (size_t)len);
	t->w[len] = 0;
	t->len = len;
	t->col = col;
	t->row = row;
	j->nt++;
}

static ER save_write( TV_WORK *w );

static ER eng_work1( TV_WORK *w, EJOB *j );

static ER eng_work( TV_WORK *w, void *arg )
{
	ER	er;

	ce_hold(1);
	er = eng_work1(w, (EJOB *)arg);
	ce_hold(0);
	return er;
}

static ER eng_work1( TV_WORK *w, EJOB *j )
{

	switch ( j->kind ) {
	case EJ_SET:
		tw_step(w, "数式を計算しています");
		(void)ce_set(j->col, j->row, j->text);
		break;
	case EJ_CLEAR:
		tw_step(w, "数式を計算しています");
		(void)ce_clear(j->col, j->row);
		break;
	case EJ_BULK:
		tw_step(w, "数式を計算しています");
		(void)ce_bulk(0);
		break;
	case EJ_SAVE:
		return save_write(w);
	default:
		return E_PAR;
	}
	(void)ce_taken(gather, j);
	return E_OK;
}

static void job_free( EJOB *j )
{
	INT	i;

	for ( i = 0; i < j->nt; i++ ) free(j->t[i].w);
	free(j->t);
	free(j->text);
	memset(j, 0, sizeof(*j));
}

static void saved( ER er, BOOL close_after );
static void rq_work_ended( void );

/* The work ended: what it found put in the sheet */
static void eng_done( void )
{
	EJOB	*j = &g_ej;
	INT	i;

	if ( j->kind == EJ_SAVE ) {
		BOOL	ca = j->close_after;
		ER	er = g_eng.er;

		job_free(j);
		saved(er, ca);
		return;
	}
	for ( i = 0; i < j->nt; i++ ) {
		CXCELL	*c = cx_get(&g_s, j->t[i].col, j->t[i].row);

		if ( c != NULL && c->kind == CX_TEXT ) (void)cx_set_shown(c, j->t[i].w, j->t[i].len);
	}
	if ( j->nt > 0 || j->fail ) shown_changed();
	if ( j->fail ) {
		/* not all of it kept: the words of every cell taken again, here */
		(void)ce_taken(taken_one, NULL);
		say("メモリが足りないため、表示を作り直しました");
	}
	if ( j->kind == EJ_SET ) {
		CXCELL	*c = cx_get(&g_s, j->col, j->row);
		char	s[200], nm[16];

		(void)cx_cell_name(j->col, j->row, nm);
		snprintf(s, sizeof(s), "set %s shows %.80s", nm, ( c != NULL ) ? (CONST char *)cx_shown(c) : "");
		note(s);
	}
	job_free(j);
	g_dirty = TRUE;
	rq_work_ended();		/* a request's change worked out: its operation written and answered */
}

/* The engine handed to a work: FALSE when it could not be (and the caller does it here) */
static BOOL eng_start( INT kind )
{
	g_ej.kind = kind;
	if ( !g_async || tw_start(&g_eng, g_port, eng_work, &g_ej) < E_OK ) return FALSE;
	if ( kind == EJ_SAVE ) tw_panel(&g_eng, &g_ui, PN_WORK);
	return TRUE;
}

/* Until the work has ended, here: before the engine or the sheet is used at once */
void eng_wait( void )
{
	if ( !tw_busy(&g_eng) ) return;
	while ( tw_busy(&g_eng) ) {
		T_OBNTM	m;
		SZ	asz = 0;

		/* the work's end is told at the channel; what else comes is held */
		if ( ob_rea_tmo(g_port, 0, 0, &m, sizeof(m), &asz, 1000) < E_OK ) {
			if ( tw_event(&g_eng, NULL) == TW_ENDED ) eng_done();
			continue;
		}
		if ( tw_event(&g_eng, &m) == TW_ENDED ) eng_done();
		else if ( !print_event(&m) ) eng_hold(&m);
	}
}

void eng_hold( CONST T_OBNTM *m )
{
	if ( g_nheld == g_mheld ) {
		INT	n = ( g_mheld == 0 ) ? 64 : g_mheld * 2;
		T_OBNTM	*p = realloc(g_held, sizeof(T_OBNTM) * (size_t)n);

		if ( p == NULL ) return;	/* not held: lost, as a notice the channel had no room for */
		g_held = p;
		g_mheld = n;
	}
	g_held[g_nheld++] = *m;
}

INT eng_event( CONST T_OBNTM *m )
{
	INT	e = tw_event(&g_eng, m);

	if ( e == TW_ENDED ) eng_done();
	return e;
}

BOOL eng_next( T_OBNTM *m )
{
	if ( tw_busy(&g_eng) || g_nheld == 0 ) return FALSE;
	*m = g_held[0];
	g_nheld--;
	memmove(g_held, g_held + 1, sizeof(T_OBNTM) * (size_t)g_nheld);
	return TRUE;
}

void eng_end( void )
{
	if ( tw_busy(&g_eng) ) {
		(void)tw_wait(&g_eng);
		if ( g_ej.kind != EJ_SAVE ) eng_done();
		else job_free(&g_ej);
	}
	free(g_held);
	g_held = NULL;
	g_nheld = g_mheld = 0;
}

void shown_all( void )
{
	eng_wait();
	(void)ce_taken(taken_one, NULL);
	shown_changed();
	g_dirty = TRUE;
}

/*
 * Many cells being put in at once (a paste): each is not told on the
 * console, nor are the words shown taken one cell at a time; that is
 * done once when they are all in.
 */
static BOOL	g_many = FALSE;

void cell_text( INT col, INT row, CONST UB *text )
{
	CXCELL	*c;

	eng_wait();
	c = cx_get(&g_s, col, row);
	/* a link or an image is not lost to an empty typing */
	if ( c != NULL && c->kind != CX_TEXT && text[0] == 0 ) return;
	c = cx_make(&g_s, col, row);
	if ( c == NULL || !cx_set_text(c, text) ) {
		say("メモリが足りません");
		return;
	}
	cx_grow(&g_s, col, row);
	changed_cell(col, row);
	if ( g_many ) {
		(void)ce_set(col, row, text);
		return;
	}
	memset(&g_ej, 0, sizeof(g_ej));
	g_ej.col = col;
	g_ej.row = row;
	g_ej.text = (UB *)strdup((CONST char *)text);
	if ( g_ej.text != NULL && eng_start(EJ_SET) ) return;
	job_free(&g_ej);
	(void)ce_set(col, row, text);
	shown_all();
	{
		char	s[200], nm[16];

		(void)cx_cell_name(col, row, nm);
		snprintf(s, sizeof(s), "set %s shows %.80s", nm, (CONST char *)cx_shown(c));
		note(s);
	}
}

void cell_clear( INT col, INT row )
{
	eng_wait();
	cx_remove(&g_s, col, row);
	changed_cell(col, row);
	memset(&g_ej, 0, sizeof(g_ej));
	g_ej.col = col;
	g_ej.row = row;
	if ( eng_start(EJ_CLEAR) ) return;
	(void)ce_clear(col, row);
	shown_all();
}

/* Many cells put in (ce_bulk(1) and then each): worked out together, by the work when it can */
static void bulk_end( void )
{
	memset(&g_ej, 0, sizeof(g_ej));
	if ( eng_start(EJ_BULK) ) return;
	(void)ce_bulk(0);
	shown_all();
}

/* ---------------------------------------------------------------- the content object */

/*
 * What the sheet holds, kept where other programs may read it (ts/shc.h,
 * design 10.11.3): a memory object of elements, each a piece of the
 * record as cx_write writes it (calc_tad.h), in its order. Each cell of
 * the grid the record writes (every column to the furthest cell's, every
 * row to the furthest cell's, the empty ones too) is an element, its box
 * where it is drawn when the sheet is not scrolled (the whole join for a
 * cell of one); so is each chart, the sizes and joins, and the paper.
 * The heading, what is between the rows and the end are glue.
 *
 * The program alone writes it, and only from its own task: whatever
 * changes the sheet says which cells (changed), and when the operation
 * ends (content_sync, from the window's loop) those cells are written
 * again where their words differ, and the rest -- the furthest cells,
 * the sizes and joins, the charts, the boxes, the selection, the view --
 * compared and written where they differ, all as one operation of one
 * serial. While a work holds the sheet or the engine (opening, working a
 * formula out, saving) nothing is written; what changed waits until the
 * work has ended. Saving writes the elements together (shc_compose),
 * which are cx_write's bytes.
 */
#define CONTENT_MAX	( 2 * 1024 * 1024 )	/* cells of the grid at most: beyond, no content object */
#define PR_MAX		256			/* more ranges than this become the one that holds them */

static T_SHCW	*g_shc;			/* NULL: no content object */
static BOOL	g_shc_bad;		/* an element could not be written: written anew at the next change */
static UW	g_e_head, g_e_sizes, g_e_page, g_e_tail;
static UW	*g_e_row;		/* the glue before row r, 1..g_er + 1 (the last the rows' end) */
static UW	*g_e_cell;		/* cell (c, r) at E_CELL(c, r) */
static INT	g_er, g_ec;		/* the rows and columns of cells the elements are */
static UW	*g_e_chart;		/* each chart */
static INT	g_ech;
static INT	*g_ex, *g_ey;		/* the edges the boxes are made from: column c's left g_ex[c] */
static INT	g_nex, g_ney;		/* the last edge made */
static CXRANGE	*g_em;			/* the joins the boxes were made with */
static INT	g_nem;
static INT	g_egrow, g_egcol;	/* the grid's reach when the sizes were written */
static CXRANGE	g_esel;			/* the cells selected, when g_esel_on */
static BOOL	g_esel_on;
static INT	g_echart = -1;		/* the chart selected, -1 none */
static T_SHCVIEW g_eview;

/* What changed since the last operation was written */
static BOOL	g_p_any;		/* something of the sheet */
static BOOL	g_p_all;		/* everything: written anew */
static BOOL	g_p_shown;		/* what the cells show, which the charts are drawn from */
static CXRANGE	*g_pr;			/* the cells named */
static INT	g_npr, g_mpr;

static CTBUF	g_fb;			/* the piece being written */
static BOOL	g_in_req;		/* the sheet being changed by a request (calc_obj.c below) */
static void rq_undo_clear( void );

#define E_CELL(c, r)	g_e_cell[(size_t)( (r) - 1 ) * (size_t)g_ec + (size_t)( (c) - 1 )]

static void content_all( void )
{
	g_p_any = TRUE;
	g_p_all = TRUE;
}

void changed( CONST CXRANGE *r )
{
	g_changed = TRUE;
	g_p_any = TRUE;
	if ( !g_in_req ) rq_undo_clear();	/* the person's change: what requests did can no more be taken back */
	if ( r == NULL || g_p_all ) return;
	if ( g_npr == PR_MAX ) {
		INT	i;
		CXRANGE	u = g_pr[0];

		for ( i = 1; i < g_npr; i++ ) {
			if ( g_pr[i].c0 < u.c0 ) u.c0 = g_pr[i].c0;
			if ( g_pr[i].r0 < u.r0 ) u.r0 = g_pr[i].r0;
			if ( g_pr[i].c1 > u.c1 ) u.c1 = g_pr[i].c1;
			if ( g_pr[i].r1 > u.r1 ) u.r1 = g_pr[i].r1;
		}
		g_pr[0] = u;
		g_npr = 1;
	}
	if ( g_npr == g_mpr ) {
		INT	m = ( g_mpr == 0 ) ? 16 : g_mpr * 2;
		CXRANGE	*p = realloc(g_pr, sizeof(CXRANGE) * (size_t)m);

		if ( p == NULL ) {
			g_p_all = TRUE;
			return;
		}
		g_pr = p;
		g_mpr = m;
	}
	g_pr[g_npr++] = *r;
}

void changed_cell( INT col, INT row )
{
	CXRANGE	r;

	r.c0 = r.c1 = col;
	r.r0 = r.r1 = row;
	changed(&r);
}

void changed_all( void )
{
	g_changed = TRUE;
	if ( !g_in_req ) rq_undo_clear();
	content_all();
}

void shown_changed( void )
{
	g_p_shown = TRUE;
}

/* A piece begun: the buffer emptied */
static CTBUF *piece( void )
{
	if ( g_fb.more == NULL ) ct_buf_grow(&g_fb, 4096, ct_more);
	g_fb.n = 0;
	g_fb.fail = (BOOL)( g_fb.p == NULL );
	if ( g_fb.p != NULL ) g_fb.p[0] = 0;
	return &g_fb;
}

/* An element's words made the piece's, when they differ */
static void put_text( UW id, CONST CTBUF *b )
{
	SZ		len = 0;
	CONST UB	*t;

	if ( id == 0 || b->fail ) {
		g_shc_bad = TRUE;
		return;
	}
	t = shc_wtext(g_shc, id, &len);
	if ( t != NULL && len == (SZ)b->n && ( len == 0 || memcmp(t, b->p, (size_t)len) == 0 ) ) return;
	if ( shc_set_text(g_shc, id, b->p, (SZ)b->n) < E_OK ) g_shc_bad = TRUE;
}

static UW add( UW before, UINT kind, CONST T_SHCRECT *box, CONST CTBUF *b )
{
	UW	id;

	if ( b->fail ) {
		g_shc_bad = TRUE;
		return 0;
	}
	id = shc_add(g_shc, before, kind, box, b->p, (SZ)b->n);
	if ( id == 0 ) g_shc_bad = TRUE;
	return id;
}

/* The edges of the columns and rows, as far as the cells and the joins reach */
static BOOL edges( INT **p_x, INT *p_nx, INT **p_y, INT *p_ny, INT cols, INT rows )
{
	INT	i, nx = cols + 1, ny = rows + 1;
	INT	*x, *y;

	for ( i = 0; i < g_s.nm; i++ ) {
		if ( g_s.m[i].c1 + 1 > nx ) nx = g_s.m[i].c1 + 1;
		if ( g_s.m[i].r1 + 1 > ny ) ny = g_s.m[i].r1 + 1;
	}
	x = malloc(sizeof(INT) * (size_t)( nx + 1 ));
	y = malloc(sizeof(INT) * (size_t)( ny + 1 ));
	if ( x == NULL || y == NULL ) {
		free(x);
		free(y);
		return FALSE;
	}
	/* each size looked up once, not each edge summed from the first */
	x[0] = x[1] = 0;
	for ( i = 1; i < nx; i++ ) x[i + 1] = x[i] + ( ( g_s.nw > 0 ) ? cx_width(&g_s, i) : CX_CELL_W );
	y[0] = y[1] = 0;
	for ( i = 1; i < ny; i++ ) y[i + 1] = y[i] + ( ( g_s.nh > 0 ) ? cx_height(&g_s, i) : CX_CELL_H );
	*p_x = x;
	*p_nx = nx;
	*p_y = y;
	*p_ny = ny;
	return TRUE;
}

/* A cell's box in the content's coordinates: the window's work area, the sheet not scrolled */
static void cell_rect( INT col, INT row, T_SHCRECT *b )
{
	INT	m = ( g_s.nm > 0 ) ? cx_merge_of(&g_s, col, row) : -1, c1 = col, r1 = row;

	if ( m >= 0 ) {
		col = g_s.m[m].c0;
		row = g_s.m[m].r0;
		c1 = g_s.m[m].c1;
		r1 = g_s.m[m].r1;
	}
	b->left = HEAD_W + g_ex[col];
	b->top = HEAD_H + g_ey[row];
	b->right = HEAD_W + g_ex[c1 + 1];
	b->bottom = HEAD_H + g_ey[r1 + 1];
}

/* A chart's box: its place counts the rows' numbers across, and is from under the letters down */
static void chart_rect( INT i, T_SHCRECT *b )
{
	CONST CXCHART	*c = &g_s.ch[i];

	b->left = c->left;
	b->top = HEAD_H + c->top;
	b->right = c->right;
	b->bottom = HEAD_H + c->bottom;
}

/* Cell (col, row) made an element before 'before' */
static UW add_cell( UW before, INT col, INT row, CONST CXCELL *c )
{
	T_SHCRECT	box;
	UW		id;

	cx_w_cell(piece(), col, row, c);
	cell_rect(col, row, &box);
	id = add(before, SHC_K_CELL, &box, &g_fb);
	if ( id != 0 ) (void)shc_set_aux(g_shc, id, (UW)col, (UW)row, 0);
	return id;
}

static void put_cell( INT col, INT row )
{
	cx_w_cell(piece(), col, row, cx_get(&g_s, col, row));
	put_text(E_CELL(col, row), &g_fb);
}

static void sizes_piece( void )
{
	cx_w_sizes(piece(), &g_s);
	g_egrow = g_s.maxrow;
	g_egcol = g_s.maxcol;
}

static void charts_add( void )
{
	INT	i;

	free(g_e_chart);
	g_ech = 0;
	g_e_chart = ( g_s.nch > 0 ) ? malloc(sizeof(UW) * (size_t)g_s.nch) : NULL;
	if ( g_s.nch > 0 && g_e_chart == NULL ) {
		g_shc_bad = TRUE;
		return;
	}
	for ( i = 0; i < g_s.nch; i++ ) {
		T_SHCRECT	box;

		cx_w_chart(piece(), &g_s, i, chart_xml, NULL);
		chart_rect(i, &box);
		g_e_chart[i] = add(g_e_tail, SHC_K_CHART, &box, &g_fb);
		if ( g_e_chart[i] != 0 ) (void)shc_set_aux(g_shc, g_e_chart[i], (UW)( i + 1 ), 0, 0);
		g_ech++;
	}
}

static void elems_free( void )
{
	free(g_e_row);
	free(g_e_cell);
	free(g_e_chart);
	free(g_ex);
	free(g_ey);
	free(g_em);
	g_e_row = g_e_cell = g_e_chart = NULL;
	g_ex = g_ey = NULL;
	g_em = NULL;
	g_er = g_ec = g_ech = g_nex = g_ney = g_nem = 0;
	g_e_head = g_e_sizes = g_e_page = g_e_tail = 0;
}

/* The joins as the boxes are made now, kept to see when they change */
static void joins_kept( void )
{
	free(g_em);
	g_em = NULL;
	g_nem = 0;
	if ( g_s.nm == 0 ) return;
	g_em = malloc(sizeof(CXRANGE) * (size_t)g_s.nm);
	if ( g_em == NULL ) {
		g_shc_bad = TRUE;
		return;
	}
	memcpy(g_em, g_s.m, sizeof(CXRANGE) * (size_t)g_s.nm);
	g_nem = g_s.nm;
}

/* Whether a grid of cols and rows may be kept: the elements' room, and memory for them */
static BOOL grid_fits( INT cols, INT rows )
{
	return (BOOL)( (UD)cols * (UD)rows <= (UD)CONTENT_MAX );
}

/*
 * Everything written anew, as cx_write would write the sheet, in parts:
 * build_begin writes what comes before the cells, and each build_step
 * the rows it has time for (BUILD_MS), as one operation, the window
 * answering in between; the last writes what comes after the rows. A
 * million cells take seconds to write, which the window would otherwise
 * not answer for. Until it has ended (g_building) the selection is not
 * written and saving writes the sheet itself; what the person changes
 * meanwhile waits and is written after the last part. A row not yet
 * written is read as it is when its part comes; the edges and joins
 * the boxes are made from are those of the beginning, compared after
 * the last part like any change's.
 */
#define BUILD_MS	40

static BOOL	g_building;		/* written anew, rows 1..g_brow so far */
static INT	g_brow;
static UD	g_bbegan, g_bwork;	/* when it began; ms of the parts' own work */
static INT	g_bparts;

/* The first cell of row or after it, in the sheet's order */
static INT first_of_row( INT row )
{
	INT	lo = 0, hi = g_s.n;

	while ( lo < hi ) {
		INT	mid = lo + ( hi - lo ) / 2;

		if ( g_s.c[mid]->row < row ) lo = mid + 1;
		else hi = mid;
	}
	return lo;
}

static void build_begin( void )
{
	INT	cols, rows;

	shc_clear(g_shc);
	elems_free();
	g_shc_bad = FALSE;
	g_building = FALSE;
	cx_extent(&g_s, &cols, &rows);
	if ( !grid_fits(cols, rows) ) {
		g_shc_bad = TRUE;
		return;
	}
	g_e_row = malloc(sizeof(UW) * (size_t)( rows + 2 ));
	g_e_cell = malloc(sizeof(UW) * (size_t)rows * (size_t)cols);
	if ( g_e_row == NULL || g_e_cell == NULL || !edges(&g_ex, &g_nex, &g_ey, &g_ney, cols, rows) ) {
		elems_free();
		g_shc_bad = TRUE;
		return;
	}
	g_er = rows;
	g_ec = cols;
	joins_kept();
	cx_w_head(piece(), g_name);
	g_e_head = add(SHC_END_AT, SHC_K_GLUE, NULL, &g_fb);
	sizes_piece();
	g_e_sizes = add(SHC_END_AT, SHC_K_SETTING, NULL, &g_fb);
	cx_w_row(piece(), 1, rows);
	g_e_row[1] = add(SHC_END_AT, SHC_K_GLUE, NULL, &g_fb);
	cx_w_page(piece(), &g_s);
	g_e_page = add(SHC_END_AT, SHC_K_SETTING, NULL, &g_fb);
	g_brow = 0;
	g_bbegan = ui_now();
	g_bwork = 0;
	g_bparts = 0;
	g_building = (BOOL)!g_shc_bad;
}

static void build_step( void )
{
	UD	t0 = ui_now();
	INT	row, col, at = first_of_row(g_brow + 1);

	g_bparts++;
	for ( row = g_brow + 1; row <= g_er && !g_shc_bad; row++ ) {
		if ( row > 1 ) {
			cx_w_row(piece(), row, g_er);
			g_e_row[row] = add(SHC_END_AT, SHC_K_GLUE, NULL, &g_fb);
		}
		for ( col = 1; col <= g_ec; col++ ) {
			CONST CXCELL	*c = NULL;

			while ( at < g_s.n && ( g_s.c[at]->row < row || ( g_s.c[at]->row == row && g_s.c[at]->col < col ) ) ) at++;
			if ( at < g_s.n && g_s.c[at]->row == row && g_s.c[at]->col == col ) c = g_s.c[at];
			E_CELL(col, row) = add_cell(SHC_END_AT, col, row, c);
		}
		g_brow = row;
		if ( ui_now() - t0 >= BUILD_MS ) break;
	}
	if ( !g_shc_bad && g_brow >= g_er ) {
		cx_w_row(piece(), g_er + 1, g_er);
		g_e_row[g_er + 1] = add(SHC_END_AT, SHC_K_GLUE, NULL, &g_fb);
		cx_w_tail(piece());
		g_e_tail = add(SHC_END_AT, SHC_K_GLUE, NULL, &g_fb);
		charts_add();
	}
	g_bwork += ui_now() - t0;
	if ( g_shc_bad || g_brow >= g_er ) {
		char	n[96];

		g_building = FALSE;
		if ( !g_shc_bad ) {
			snprintf(n, sizeof(n), "content written in %d ms, %d parts, %d ms of their own", (INT)( ui_now() - g_bbegan ),
				 g_bparts, (INT)g_bwork);
			note(n);
		}
	}
}

/* Parts left to write now: not while a work holds the sheet, whose end is told at the channel */
BOOL content_busy( void )
{
	return (BOOL)( g_shc != NULL && g_building && !tw_busy(&g_eng) );
}

/*
 * The furthest cells moved: the cells at the rows' ends and the rows at
 * the sheet's end put in or taken away, the others left as they are.
 * The edges are already made to reach as far.
 */
static void reach( INT cols, INT rows )
{
	INT	r, c, keep = ( rows < g_er ) ? rows : g_er;
	UW	*cell, *rowe;

	if ( !grid_fits(cols, rows) ) {
		g_shc_bad = TRUE;
		return;
	}
	cell = malloc(sizeof(UW) * (size_t)rows * (size_t)cols);
	rowe = malloc(sizeof(UW) * (size_t)( rows + 2 ));
	if ( cell == NULL || rowe == NULL ) {
		free(cell);
		free(rowe);
		g_shc_bad = TRUE;
		return;
	}
#define N_CELL(c, r)	cell[(size_t)( (r) - 1 ) * (size_t)cols + (size_t)( (c) - 1 )]
	/* the rows that go, and the glue after each */
	for ( r = g_er; r > rows; r-- ) {
		for ( c = 1; c <= g_ec; c++ ) (void)shc_del(g_shc, E_CELL(c, r));
		(void)shc_del(g_shc, g_e_row[r + 1]);
	}
	/* the rows that stay: their cells to the new furthest column, before the glue after them */
	for ( r = 1; r <= keep; r++ ) {
		for ( c = 1; c <= cols; c++ ) {
			N_CELL(c, r) = ( c <= g_ec ) ? E_CELL(c, r) : add_cell(g_e_row[r + 1], c, r, cx_get(&g_s, c, r));
		}
		for ( c = cols + 1; c <= g_ec; c++ ) (void)shc_del(g_shc, E_CELL(c, r));
		rowe[r] = g_e_row[r];
	}
	rowe[keep + 1] = g_e_row[keep + 1];
	if ( rows > keep ) {
		/* the rows that come, before the charts: the rows' end becomes the glue before the first */
		UW	at = ( g_ech > 0 ) ? g_e_chart[0] : g_e_tail;

		cx_w_row(piece(), keep + 1, rows);
		put_text(rowe[keep + 1], &g_fb);
		for ( r = keep + 1; r <= rows; r++ ) {
			if ( r > keep + 1 ) {
				cx_w_row(piece(), r, rows);
				rowe[r] = add(at, SHC_K_GLUE, NULL, &g_fb);
			}
			for ( c = 1; c <= cols; c++ ) N_CELL(c, r) = add_cell(at, c, r, cx_get(&g_s, c, r));
		}
		cx_w_row(piece(), rows + 1, rows);
		rowe[rows + 1] = add(at, SHC_K_GLUE, NULL, &g_fb);
	} else {
		/* the glue after the last row that stays is the rows' end now */
		cx_w_row(piece(), rows + 1, rows);
		put_text(rowe[rows + 1], &g_fb);
	}
#undef N_CELL
	free(g_e_cell);
	free(g_e_row);
	g_e_cell = cell;
	g_e_row = rowe;
	g_er = rows;
	g_ec = cols;
}

/* The boxes of the cells from column kc or row kr on, and of those in a join, before or now */
static void boxes( INT kc, INT kr, BOOL joins )
{
	INT		r, c, i;
	T_SHCRECT	box;

	if ( kc <= g_ec || kr <= g_er ) {
		for ( r = 1; r <= g_er; r++ ) {
			for ( c = ( r >= kr ) ? 1 : kc; c <= g_ec; c++ ) {
				cell_rect(c, r, &box);
				(void)shc_set_box(g_shc, E_CELL(c, r), &box);
			}
		}
	}
	if ( !joins ) return;
	for ( i = 0; i < g_nem + g_s.nm; i++ ) {
		CONST CXRANGE	*m = ( i < g_nem ) ? &g_em[i] : &g_s.m[i - g_nem];

		for ( r = m->r0; r <= m->r1 && r <= g_er; r++ ) {
			for ( c = m->c0; c <= m->c1 && c <= g_ec; c++ ) {
				cell_rect(c, r, &box);
				(void)shc_set_box(g_shc, E_CELL(c, r), &box);
			}
		}
	}
}

/* The first column (row) whose box reads an edge that moved: the cell before an edge reads it too */
static INT edge_moved( CONST INT *a, INT na, CONST INT *b, INT nb, INT none )
{
	INT	i;

	for ( i = 1; i <= na && i <= nb; i++ ) {
		if ( a[i] != b[i] ) return ( i > 1 ) ? i - 1 : 1;
	}
	return none;
}

/*
 * The boxes compared with the edges and joins they were made from (ox,
 * oy, g_em; g_ex, g_ey are the edges now) and those that moved made again
 */
static void boxes_check( CONST INT *ox, INT onx, CONST INT *oy, INT ony )
{
	INT	kc = edge_moved(g_ex, g_nex, ox, onx, g_ec + 1);
	INT	kr = edge_moved(g_ey, g_ney, oy, ony, g_er + 1);
	BOOL	joins = (BOOL)( g_nem != g_s.nm || ( g_nem > 0 && memcmp(g_em, g_s.m, sizeof(CXRANGE) * (size_t)g_nem) != 0 ) );

	/* a join's box spans edges of other columns: made again when any edge moved */
	boxes(kc, kr, (BOOL)( joins || ( g_nem > 0 && ( kc <= g_ec || kr <= g_er ) ) ));
	if ( joins ) joins_kept();
}

/* The charts: an element for each, as it is drawn now. TRUE when they were made anew */
static BOOL charts_check( void )
{
	INT	i;

	if ( g_ech != g_s.nch ) {
		for ( i = 0; i < g_ech; i++ ) (void)shc_del(g_shc, g_e_chart[i]);
		charts_add();
		return TRUE;
	}
	for ( i = 0; i < g_ech; i++ ) {
		T_SHCRECT	box;
		CONST T_SHCELEM	*e = shc_welem(g_shc, g_e_chart[i]);

		cx_w_chart(piece(), &g_s, i, chart_xml, NULL);
		put_text(g_e_chart[i], &g_fb);
		chart_rect(i, &box);
		if ( e == NULL || memcmp(&e->box, &box, sizeof(box)) != 0 ) (void)shc_set_box(g_shc, g_e_chart[i], &box);
	}
	return FALSE;
}

/* The cells of r on or off, but those of 'not' */
static void sel_cells( CONST CXRANGE *r, CONST CXRANGE *not, BOOL on )
{
	INT	row, col, c1 = ( r->c1 < g_ec ) ? r->c1 : g_ec, r1 = ( r->r1 < g_er ) ? r->r1 : g_er;

	for ( row = r->r0; row <= r1; row++ ) {
		BOOL	inrow = (BOOL)( not != NULL && row >= not->r0 && row <= not->r1 );

		for ( col = r->c0; col <= c1; col++ ) {
			if ( inrow && col >= not->c0 && col <= not->c1 ) {
				col = not->c1;
				continue;
			}
			(void)shc_sel(g_shc, E_CELL(col, row), on);
		}
	}
}

/* The chart selected now, -1 none */
static INT chart_on( void )
{
	return ( !g_cells_on && g_chart >= 0 && g_chart < g_ech ) ? g_chart : -1;
}

/* What is selected now, against what the elements say; anew: they say nothing yet */
static void sel_check( BOOL anew )
{
	CXRANGE	r;
	BOOL	on = g_cells_on;
	INT	ch = chart_on();

	range_of(&r);
	if ( anew ) {
		shc_sel_none(g_shc);
		g_esel_on = FALSE;
		g_echart = -1;
	}
	if ( on == g_esel_on && ( !on || memcmp(&r, &g_esel, sizeof(r)) == 0 ) && ch == g_echart ) return;
	if ( g_esel_on ) sel_cells(&g_esel, on ? &r : NULL, FALSE);
	if ( on ) sel_cells(&r, g_esel_on ? &g_esel : NULL, TRUE);
	if ( g_echart != ch ) {
		if ( g_echart >= 0 && g_echart < g_ech ) (void)shc_sel(g_shc, g_e_chart[g_echart], FALSE);
		if ( ch >= 0 ) (void)shc_sel(g_shc, g_e_chart[ch], TRUE);
	}
	g_esel = r;
	g_esel_on = on;
	g_echart = ch;
}

static void view_now( T_SHCVIEW *v )
{
	memset(v, 0, sizeof(*v));
	v->sx = g_sx;
	v->sy = g_sy;
	v->num = v->den = 1;
	v->w = g_w;
	v->h = g_h;
}

/* Whether the selection or the view differ from what the elements say */
static BOOL moved( void )
{
	CXRANGE		r;
	T_SHCVIEW	v;

	range_of(&r);
	if ( g_cells_on != g_esel_on || chart_on() != g_echart ) return TRUE;
	if ( g_cells_on && memcmp(&r, &g_esel, sizeof(r)) != 0 ) return TRUE;
	view_now(&v);
	return (BOOL)( memcmp(&v, &g_eview, sizeof(v)) != 0 );
}

/* What changed in the cells and of the sheet besides, written; TRUE when the elements were made anew */
static BOOL sheet_sync( void )
{
	INT	cols = g_ec, rows = g_er, i, *ox, *oy, onx, ony;
	BOOL	anew = FALSE;

	/* the furthest cells found again only when a change reached as far */
	for ( i = 0; i < g_npr; i++ ) {
		if ( g_pr[i].c1 >= g_ec || g_pr[i].r1 >= g_er ) {
			cx_extent(&g_s, &cols, &rows);
			break;
		}
	}
	ox = g_ex;
	oy = g_ey;
	onx = g_nex;
	ony = g_ney;
	if ( !edges(&g_ex, &g_nex, &g_ey, &g_ney, cols, rows) ) {
		g_ex = ox;
		g_ey = oy;
		g_shc_bad = TRUE;
		return TRUE;
	}
	if ( cols != g_ec || rows != g_er ) {
		reach(cols, rows);
		anew = TRUE;
	}
	if ( !g_shc_bad ) {
		for ( i = 0; i < g_npr; i++ ) {
			INT	r, c, c1 = ( g_pr[i].c1 < g_ec ) ? g_pr[i].c1 : g_ec, r1 = ( g_pr[i].r1 < g_er ) ? g_pr[i].r1 : g_er;

			for ( r = ( g_pr[i].r0 > 0 ) ? g_pr[i].r0 : 1; r <= r1; r++ ) {
				for ( c = ( g_pr[i].c0 > 0 ) ? g_pr[i].c0 : 1; c <= c1; c++ ) put_cell(c, r);
			}
		}
		/* the sizes and joins, the paper, the boxes and the charts where they differ */
		sizes_piece();
		put_text(g_e_sizes, &g_fb);
		cx_w_page(piece(), &g_s);
		put_text(g_e_page, &g_fb);
		boxes_check(ox, onx, oy, ony);
		if ( charts_check() ) anew = TRUE;
	}
	free(ox);
	free(oy);
	return anew;
}

/* The operation's end, by whom it was asked (0 the person): what changed written as one */
static void content_op( ID by )
{
	BOOL		anew = FALSE;
	T_SHCVIEW	v;
	UD		t0;

	if ( g_shc == NULL || tw_busy(&g_eng) ) return;
	if ( !g_building && !g_p_all && !g_p_any && !( g_p_shown && g_s.nch > 0 ) && !moved()
	  && !( ( g_s.nh > 0 || g_s.nw > 0 ) && ( g_s.maxrow != g_egrow || g_s.maxcol != g_egcol ) ) ) {
		g_p_shown = FALSE;
		return;
	}
	t0 = ui_now();
	shc_begin(g_shc);
	if ( g_p_all || ( g_shc_bad && g_p_any ) ) {
		/* written anew from the sheet as it is now, which holds what was changed before */
		g_p_all = g_p_any = g_p_shown = FALSE;
		g_npr = 0;
		build_begin();
	}
	if ( g_building ) {
		build_step();
		anew = TRUE;
	}
	if ( !g_building && !g_shc_bad ) {
		if ( g_p_any ) {
			if ( sheet_sync() ) anew = TRUE;
		} else if ( !anew ) {
			if ( g_s.maxrow != g_egrow || g_s.maxcol != g_egcol ) {
				/* the grid reached further: the sizes are written for the rows and columns it reaches */
				sizes_piece();
				put_text(g_e_sizes, &g_fb);
			}
			if ( g_p_shown && g_s.nch > 0 && charts_check() ) anew = TRUE;
		}
	}
	if ( g_shc_bad ) {
		/* no memory even for that: the content says nothing, and saving writes the sheet itself */
		shc_clear(g_shc);
		elems_free();
		g_building = FALSE;
	} else if ( !g_building ) {
		sel_check(anew);
	}
	view_now(&v);
	if ( memcmp(&v, &g_eview, sizeof(v)) != 0 ) {
		g_eview = v;
		shc_set_view(g_shc, &v);
	}
	(void)shc_end(g_shc, by);
	if ( !g_building ) {
		g_p_any = g_p_all = g_p_shown = FALSE;
		g_npr = 0;
	}
	if ( !g_building && !anew && ui_now() - t0 >= 50 ) {
		/* an operation that took long to write: told, with how much the content holds */
		char	n[96];

		snprintf(n, sizeof(n), "content operation %d ms, %d x %d cells", (INT)( ui_now() - t0 ), g_ec, g_er);
		note(n);
	}
}

void content_sync( void )
{
	content_op(0);
}

static void content_reqs_end( void );
static T_SHCWQ	*g_wq;			/* the queue of requests, NULL none */

void content_start( ID winkey )
{
	if ( shc_make(SHC_C_CALC, &g_obj, 0, &g_shc) < E_OK ) {
		g_shc = NULL;
		note("no content object");
		return;
	}
	/* the queue of requests, said in the header before the window is told */
	if ( shc_wq_make(g_shc, g_port, &g_wq) < E_OK ) {
		g_wq = NULL;
		note("no queue of requests");
	}
	if ( winkey > 0 && shc_show(g_shc, winkey) < E_OK ) note("the content object is not said in the window");
	memset(&g_eview, 0, sizeof(g_eview));
}

void content_end( void )
{
	UD	t0 = ui_now();

	content_reqs_end();
	if ( g_shc != NULL ) shc_drop(g_shc);
	g_building = FALSE;
	if ( ui_now() - t0 >= 50 ) {
		char	n[64];

		snprintf(n, sizeof(n), "content let go in %d ms", (INT)( ui_now() - t0 ));
		note(n);
	}
	g_shc = NULL;
	elems_free();
	free(g_pr);
	g_pr = NULL;
	g_npr = g_mpr = 0;
	if ( g_fb.more != NULL ) (void)ct_more(g_fb.p, 0);
	memset(&g_fb, 0, sizeof(g_fb));
}

CONST T_SHCW *content_writer( void )
{
	return ( g_shc != NULL && !g_shc_bad && !g_building && !g_p_all && !g_p_any && !g_p_shown ) ? g_shc : NULL;
}

/* Saved: the record holds what the elements say */
static void content_saved( void )
{
	if ( g_shc == NULL || g_shc_bad || g_building || tw_busy(&g_eng) ) return;
	shc_begin(g_shc);
	shc_saved(g_shc);
	(void)shc_end(g_shc, 0);
}

/* ---------------------------------------------------------------- what other processes ask */

/*
 * Other processes ask for changes of the sheet through the queue the
 * content's header names (ts/shc.h SHC_Q_*, design 10.11.3), and the
 * program does each as an operation of its own, by the asker. The
 * queue is read at the end of each turn of the window's loop
 * (content_reqs), after what the person did that turn is written as an
 * operation of its own (content_op(0)), so that a serial the asker gives
 * is looked at against the content as it is.
 *
 * A request is of a cell, named by its element: its piece replaced
 * (the words, the formula and the look of one cell, read as cx_read
 * reads a record), its words set (SHC_Q_ATTR "text"), it emptied
 * (SHC_Q_DELETE), the cells or a chart selected, the last request taken
 * back. A cell with a link or an image is not changed, nor one a join
 * hides. While a work holds the engine or the sheet, while the content
 * is being written anew in parts, while the person holds something down
 * or types in a cell, the answer is E_BUSY.
 *
 * Changing a cell's words hands the engine a work (cell_text): the
 * request's operation is written, and answered, when that work ends
 * (eng_done), before anything the person did meanwhile is handed on;
 * the queue is not read again until then.
 *
 * The sheet has no 取消 of the person's own: each request done keeps
 * what its cell was, for SHC_Q_UNDO. A change the person makes to the
 * sheet cannot be taken back, and so ends what can be (the kept cells
 * let go), as an operation that cannot be undone ends an editor's
 * history.
 */
#define RQ_UNDO_MAX	64

typedef struct {
	INT		col, row;
	BOOL		had;		/* there was a cell */
	UB		*text;		/* its words (malloc) */
	CONST CXSTYLE	*st;		/* its look, one of the shared ones */
} RQUNDO;

static RQUNDO	g_rqu[RQ_UNDO_MAX];
static INT	g_nrqu;
static struct {
	BOOL		on;		/* a request's work going on: answered when it ends */
	T_SHCREQ	r;
	ID		by;
	UW		s0;
	UW		id;		/* the element to answer */
} g_rqp;

static void rq_undo_free( RQUNDO *u )
{
	free(u->text);
	memset(u, 0, sizeof(*u));
}

static void rq_undo_clear( void )
{
	while ( g_nrqu > 0 ) rq_undo_free(&g_rqu[--g_nrqu]);
}

/* What cell (col, row) is now, kept for SHC_Q_UNDO; FALSE without memory */
static BOOL rq_undo_keep( INT col, INT row )
{
	CONST CXCELL	*c = cx_get(&g_s, col, row);
	RQUNDO		u;

	memset(&u, 0, sizeof(u));
	u.col = col;
	u.row = row;
	if ( c != NULL ) {
		u.had = TRUE;
		u.text = (UB *)strdup((CONST char *)c->text);
		u.st = c->st;
		if ( u.text == NULL ) return FALSE;
	}
	if ( g_nrqu == RQ_UNDO_MAX ) {
		/* the oldest let go */
		rq_undo_free(&g_rqu[0]);
		memmove(g_rqu, g_rqu + 1, sizeof(RQUNDO) * ( RQ_UNDO_MAX - 1 ));
		g_nrqu--;
	}
	g_rqu[g_nrqu++] = u;
	return TRUE;
}

/* Cell (col, row) given words and a look, as a request does */
static void rq_put( INT col, INT row, CONST UB *text, CONST CXSTYLE *st )
{
	CXCELL	*c;

	cell_text(col, row, text);
	c = cx_get(&g_s, col, row);
	if ( c != NULL && st != NULL && c->st != st ) {
		if ( cx_style_put(c, st) ) changed_cell(col, row);
		else say("メモリが足りません");
	}
	g_dirty = TRUE;
}

/* The cell element id is: E_NOEXS none (or glue), E_NOSPT not a cell */
static ER rq_cell( UW id, INT *p_col, INT *p_row )
{
	CONST T_SHCELEM	*e = shc_welem(g_shc, id);
	INT		col, row;

	if ( e == NULL || e->kind == SHC_K_GLUE ) return E_NOEXS;
	if ( e->kind != SHC_K_CELL ) return E_NOSPT;
	col = (INT)e->aux[0];
	row = (INT)e->aux[1];
	if ( g_e_cell == NULL || col < 1 || row < 1 || col > g_ec || row > g_er || E_CELL(col, row) != id ) return E_NOEXS;
	*p_col = col;
	*p_row = row;
	return E_OK;
}

/* Whether cell (col, row) may be changed: E_NOSPT a link or an image, E_OBJ a join hides it */
static ER rq_changeable( INT col, INT row )
{
	CONST CXCELL	*c = cx_get(&g_s, col, row);
	INT		m = cx_merge_of(&g_s, col, row);

	if ( c != NULL && c->kind != CX_TEXT ) return E_NOSPT;
	if ( m >= 0 && ( g_s.m[m].c0 != col || g_s.m[m].r0 != row ) ) return E_OBJ;
	return E_OK;
}

static BOOL has_bytes( CONST UB *d, SZ n, CONST char *w )
{
	SZ	wl = (SZ)strlen(w), i;

	for ( i = 0; i + wl <= n; i++ ) {
		if ( memcmp(d + i, w, (size_t)wl) == 0 ) return TRUE;
	}
	return FALSE;
}

/* A cell's piece read as the record's: its words and look; E_PAR not one cell, E_NOSPT a link or image */
static ER rq_piece( CONST UB *d, SZ n, UB **p_text, CONST CXSTYLE **p_st )
{
	static CONST char	head[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>";
	static CONST char	tail[] = "</p></document></tad>";
	CXSHEET		t;
	UB		*x;
	SZ		hl = (SZ)strlen(head), tl = (SZ)strlen(tail);
	ER		er;

	*p_text = NULL;
	*p_st = &cx_plain;
	if ( has_bytes(d, n, "<link") || has_bytes(d, n, "<image") ) return E_NOSPT;
	if ( !has_bytes(d, n, "<calcPos") || has_bytes(d, n, "<p") || has_bytes(d, n, "</p") ) return E_PAR;
	x = malloc((size_t)( hl + n + tl ));
	if ( x == NULL ) return E_NOMEM;
	memcpy(x, head, (size_t)hl);
	memcpy(x + hl, d, (size_t)n);
	memcpy(x + hl + n, tail, (size_t)tl);
	cx_init(&t);
	er = cx_read(&t, x, (INT)( hl + n + tl ));
	free(x);
	if ( er >= E_OK && t.n > 1 ) er = E_PAR;
	if ( er >= E_OK && t.n == 1 && t.c[0]->kind != CX_TEXT ) er = E_NOSPT;
	if ( er >= E_OK ) {
		*p_text = (UB *)strdup(( t.n == 1 ) ? (CONST char *)t.c[0]->text : "");
		if ( t.n == 1 ) *p_st = t.c[0]->st;
		if ( *p_text == NULL ) er = E_NOMEM;
	}
	cx_free_all(&t);
	return er;
}

/* The selection made as a request says */
static ER rq_select( CONST T_SHCREQ *r, CONST UB *d )
{
	CONST T_SHCELEM	*e;
	T_SHCQSEL	qs;
	INT		col, row, col2, row2;
	ER		er;

	if ( r->value == SHC_QS_ONLY && r->id == 0 ) {
		take_range(g_col, g_row, g_col, g_row);
		return E_OK;
	}
	if ( r->value != SHC_QS_ONLY && r->value != SHC_QS_RANGE ) {
		return ( r->value <= SHC_QS_OFF ) ? E_NOSPT : E_PAR;	/* one range or one chart, not a set */
	}
	e = shc_welem(g_shc, r->id);
	if ( e == NULL || e->kind == SHC_K_GLUE ) return E_NOEXS;
	if ( e->kind == SHC_K_CHART && r->value == SHC_QS_ONLY ) {
		if ( e->aux[0] < 1 || (INT)e->aux[0] > g_s.nch ) return E_NOEXS;
		take_chart((INT)e->aux[0] - 1);
		return E_OK;
	}
	if ( ( er = rq_cell(r->id, &col, &row) ) < E_OK ) return er;
	col2 = col;
	row2 = row;
	if ( r->value == SHC_QS_RANGE ) {
		if ( r->len != sizeof(qs) ) return E_PAR;
		memcpy(&qs, d, sizeof(qs));
		if ( qs.to != 0 && ( er = rq_cell(qs.to, &col2, &row2) ) < E_OK ) return er;
	}
	take_range(col, row, col2, row2);
	return E_OK;
}

/* The last request taken back: FALSE nothing to take back */
static BOOL rq_undo( void )
{
	RQUNDO	*u;

	if ( g_nrqu == 0 ) return FALSE;
	u = &g_rqu[g_nrqu - 1];
	if ( !u->had ) {
		if ( cx_get(&g_s, u->col, u->row) != NULL ) cell_clear(u->col, u->row);
	} else {
		rq_put(u->col, u->row, u->text, u->st);
	}
	rq_undo_free(u);
	g_nrqu--;
	return TRUE;
}

/* The sheet changed as r asks: *p_id the element to answer */
static ER rq_change( CONST T_SHCREQ *r, CONST UB *d, UW *p_id )
{
	CONST CXSTYLE	*st = NULL;
	UB		*text = NULL;
	SZ		nl;
	INT		col = 0, row = 0;
	ER		er;

	*p_id = 0;
	switch ( r->op ) {
	case SHC_Q_SELECT:
		return rq_select(r, d);
	case SHC_Q_UNDO:
		return rq_undo() ? E_OK : E_OBJ;
	case SHC_Q_REPLACE:
	case SHC_Q_ATTR:
	case SHC_Q_DELETE:
		break;
	default:
		return E_NOSPT;
	}
	if ( ( er = rq_cell(r->id, &col, &row) ) < E_OK ) return er;
	if ( ( er = rq_changeable(col, row) ) < E_OK ) return er;
	if ( r->op == SHC_Q_REPLACE ) {
		if ( r->len == 0 ) return E_PAR;
		if ( ( er = rq_piece(d, (SZ)r->len, &text, &st) ) < E_OK ) return er;
		*p_id = r->id;
	} else if ( r->op == SHC_Q_ATTR ) {
		for ( nl = 0; nl < (SZ)r->len && d[nl] != 0; nl++ ) ;
		if ( nl == 0 || nl >= (SZ)r->len ) return E_PAR;	/* a name, and a nought after it */
		if ( nl != 4 || memcmp(d, "text", 4) != 0 ) return E_NOSPT;
		text = malloc((size_t)( r->len - nl ));
		if ( text == NULL ) return E_NOMEM;
		memcpy(text, d + nl + 1, (size_t)( r->len - nl - 1 ));
		text[r->len - nl - 1] = 0;
		if ( strlen((CONST char *)text) != (size_t)( r->len - nl - 1 ) ) {
			free(text);
			return E_PAR;			/* a nought within the words */
		}
	}
	if ( !rq_undo_keep(col, row) ) {
		free(text);
		return E_NOMEM;
	}
	if ( r->op == SHC_Q_DELETE ) {
		if ( cx_get(&g_s, col, row) != NULL ) cell_clear(col, row);
	} else {
		CONST CXCELL	*c = cx_get(&g_s, col, row);

		rq_put(col, row, text, ( st != NULL ) ? st : ( c != NULL ) ? c->st : NULL);
	}
	free(text);
	return E_OK;
}

static void rq_answer( CONST T_SHCREQ *r, ID by, ER er, T_SHCANS *a )
{
	char	s[96];

	a->by = by;
	a->seq = r->seq;
	a->er = er;
	(void)shc_answer(g_shc, a);
	snprintf(s, sizeof(s), "request %u of %d: %d, element %08x, serial %u",
		 (UINT)r->op, (INT)by, (INT)er, (UINT)a->id, (UINT)a->serial);
	note(s);
}

/* The request's operation written, by the asker, and answered */
static void rq_finish( CONST T_SHCREQ *r, ID by, UW s0, UW id )
{
	T_SHCANS	a;
	UW		s;

	memset(&a, 0, sizeof(a));
	content_op(by);
	s = shc_wserial(g_shc);
	a.serial = ( s != s0 ) ? s : 0;
	a.id = ( id != 0 && shc_welem(g_shc, id) != NULL ) ? id : 0;
	rq_answer(r, by, E_OK, &a);
}

/* The work a request handed the engine has ended (eng_done): its operation and answer */
static void rq_work_ended( void )
{
	if ( !g_rqp.on ) return;
	g_rqp.on = FALSE;
	rq_finish(&g_rqp.r, g_rqp.by, g_rqp.s0, g_rqp.id);
}

/* One request: E_OK done (and answered), else the answer; *p_wait TRUE: answered when its work ends */
static ER rq_do( CONST T_SHCREQ *r, CONST UB *d, ID by, BOOL *p_wait )
{
	UW	s0, id = 0;
	ER	er;

	*p_wait = FALSE;
	if ( g_shc == NULL ) return E_NOEXS;
	if ( sheet_held() || tw_busy(&g_eng) || g_building ) return E_BUSY;
	content_op(0);			/* what the person did, before: its own operation */
	if ( g_building || g_shc_bad || g_e_cell == NULL ) return E_BUSY;
	s0 = shc_wserial(g_shc);
	if ( ( er = shc_req_check(g_shc, r) ) < E_OK ) return er;
	/* 取消 takes back one cell's change at a time: changes joined as one are not taken */
	if ( ( r->flags & SHC_QF_JOIN ) != 0 ) return E_NOSPT;
	g_in_req = TRUE;
	er = rq_change(r, d, &id);
	g_in_req = FALSE;
	if ( er < E_OK ) return er;
	if ( tw_busy(&g_eng) ) {
		/* the engine works the change out: written and answered when it has */
		g_rqp.on = TRUE;
		g_rqp.r = *r;
		g_rqp.by = by;
		g_rqp.s0 = s0;
		g_rqp.id = id;
		*p_wait = TRUE;
		return E_OK;
	}
	rq_finish(r, by, s0, id);
	return E_OK;
}

void content_reqs( void )
{
	T_SHCREQ	r;
	T_SHCANS	a;
	CONST UB	*d;
	ID		by = 0;
	BOOL		wait = FALSE;
	INT		done;
	ER		er;

	if ( g_wq == NULL || g_shc == NULL || g_rqp.on ) return;
	for ( done = 0; done < SHC_Q_TURN && !wait; done++ ) {
		er = shc_wq_read(g_wq, &r, &d, &by);
		if ( er == E_TMOUT || er == E_NOMEM || ( er < E_OK && er != E_PAR && er != E_LIMIT ) ) break;
		if ( er >= E_OK ) er = rq_do(&r, d, by, &wait);
		if ( er < E_OK ) {
			memset(&a, 0, sizeof(a));
			rq_answer(&r, by, er, &a);
		}
	}
	/* more may wait: the next turn comes round without waiting for the person (a work's end comes by itself) */
	if ( done == SHC_Q_TURN && !wait ) shc_wq_more(g_wq);
}

/* Before the content object goes: what is still asked answered E_NOEXS, the queue taken away */
static void content_reqs_end( void )
{
	T_SHCREQ	r;
	T_SHCANS	a;
	CONST UB	*d;
	ID		by = 0;
	ER		er;

	if ( g_wq == NULL ) return;
	if ( g_rqp.on ) {
		g_rqp.on = FALSE;
		memset(&a, 0, sizeof(a));
		rq_answer(&g_rqp.r, g_rqp.by, E_NOEXS, &a);
	}
	for ( ;; ) {
		er = shc_wq_read(g_wq, &r, &d, &by);
		if ( er == E_TMOUT || er == E_NOMEM || ( er < E_OK && er != E_PAR && er != E_LIMIT ) ) break;
		memset(&a, 0, sizeof(a));
		rq_answer(&r, by, E_NOEXS, &a);
	}
	shc_wq_drop(g_wq);
	g_wq = NULL;
	rq_undo_clear();
}

/* ---------------------------------------------------------------- the links counted */

static TS_UUID	*g_was;			/* the objects the record's links pointed at when last written */
static INT	g_nwas;

/* The objects the sheet's links point at now, one for each link */
static INT links_now( TS_UUID **p )
{
	INT	i, n = 0;
	TS_UUID	*u = malloc(sizeof(TS_UUID) * (size_t)( g_s.n + 1 ));

	*p = u;
	if ( u == NULL ) return 0;
	for ( i = 0; i < g_s.n; i++ ) {
		if ( link_target(g_s.c[i], &u[n]) ) n++;
	}
	return n;
}

/* Each object counted once more for a link that came, once less for one that went */
static void links_count( void )
{
	TS_UUID	*now;
	INT	n = links_now(&now), i, k;
	BOOL	*used = calloc((size_t)( g_nwas + 1 ), sizeof(BOOL));

	if ( !g_autoref && now != NULL && used != NULL ) {
		for ( i = 0; i < n; i++ ) {
			for ( k = 0; k < g_nwas && ( used[k] || memcmp(&g_was[k], &now[i], sizeof(TS_UUID)) != 0 ); k++ ) ;
			if ( k < g_nwas ) used[k] = TRUE;
			else (void)ob_lnk_obj(&now[i]);
		}
		for ( k = 0; k < g_nwas; k++ ) {
			if ( !used[k] ) (void)ob_unl_obj(&g_was[k]);
		}
	}
	free(used);
	free(g_was);
	g_was = now;
	g_nwas = n;
}

/* ---------------------------------------------------------------- reading and writing */

/* What the cells of the sheet being read show, from the engine */
static void taken_into( int col, int row, const unsigned char *s, int len, void *arg )
{
	CXCELL	*c = cx_get((CXSHEET *)arg, col, row);

	if ( c != NULL && c->kind == CX_TEXT ) (void)cx_set_shown(c, s, len);
}

static BOOL read_go( INT done, INT total, void *arg )
{
	return tw_go((TV_WORK *)arg, done, total);
}

static int bulk_go( int done, int total, void *arg )
{
	return tw_go((TV_WORK *)arg, done, total) ? 1 : 0;
}

static void step( TV_WORK *w, CONST char *what )
{
	if ( w != NULL ) tw_step(w, what);
}

/*
 * The record read into s (empty), its formulas worked out and what each
 * cell shows taken from the engine. Run by the work of opening (w), it
 * says on the work's panel what it does and stops at the next hundreds
 * of cells when 中止 is asked (E_ABORT): s is then the caller's to let
 * go, and the engine holds part of the sheet. Nothing else of the
 * program is read or written here, so that the program's task may go on
 * drawing g_s meanwhile; the engine is the work's alone until it ends.
 */
static ER load_in( CXSHEET *s, TV_WORK *w );

ER load_into( CXSHEET *s, TV_WORK *w )
{
	ER	er;

	ce_hold(1);
	er = load_in(s, w);
	ce_hold(0);
	return er;
}

static ER load_in( CXSHEET *s, TV_WORK *w )
{
	UB	*x;
	INT	n = 0, i;
	ER	er;

	step(w, "実身を読み込んでいます");
	x = rec_read(&g_obj, 0, &n);
	if ( x == NULL ) return E_NOEXS;
	(void)ce_reset();
	if ( w != NULL && !tw_go(w, 0, 1) ) {
		free(x);
		return E_ABORT;
	}
	step(w, "セルを読み取っています");
	er = cx_read_go(s, x, n, ( w != NULL ) ? read_go : NULL, w);
	free(x);
	if ( er < E_OK ) return er;
	/* the cells' text given all at once, and the formulas worked out together */
	step(w, "セルを計算部に渡しています");
	(void)ce_bulk(1);
	for ( i = 0; i < s->n; i++ ) {
		CXCELL	*c = s->c[i];

		if ( w != NULL && ( i % CX_GO_EVERY ) == 0 && !tw_go(w, i, s->n) ) {
			(void)ce_bulk(0);
			return E_ABORT;
		}
		if ( c->kind == CX_TEXT ) (void)ce_set(c->col, c->row, c->text);
	}
	if ( w != NULL && !tw_go(w, s->n, s->n) ) {
		(void)ce_bulk(0);
		return E_ABORT;
	}
	step(w, "数式を計算しています");
	if ( w != NULL ) ce_poll(bulk_go, w);
	n = ce_bulk(0);
	ce_poll(NULL, NULL);
	if ( n == -2 || ( w != NULL && !tw_go(w, 0, 0) ) ) return E_ABORT;
	step(w, "表示を整えています");
	(void)ce_taken(taken_into, s);
	return E_OK;
}

/* The sheet load_into read made the program's: g_s and what its links point at */
void load_take( CXSHEET *s )
{
	cx_free_all(&g_s);
	g_s = *s;
	cx_init(s);
	free(g_was);
	g_nwas = links_now(&g_was);
	g_changed = FALSE;
	content_all();
	g_dirty = TRUE;
}

ER load( void )
{
	CXSHEET	s;
	ER	er;

	cx_init(&s);
	er = load_into(&s, NULL);
	if ( er < E_OK ) {
		cx_free_all(&s);
		return er;
	}
	load_take(&s);
	return E_OK;
}

/*
 * The record written: by the work of saving (w), or at once. It is what
 * the content object's elements say together (shc_compose), which the
 * program's task does not touch until the work has ended; when there is
 * no content object, or it could not be kept, it is written from the
 * sheet itself (cx_write), the same bytes.
 */
static ER save_write( TV_WORK *w )
{
	CONST T_SHCW	*cw = content_writer();
	CTBUF		b;
	UB		*x = NULL;
	SZ		n = 0;
	ER		er;

	if ( w != NULL ) tw_step(w, "実身に保存しています");
	if ( cw == NULL || shc_compose(cw, &x, &n) < E_OK || n > 0x7FFFFFF0 ) {
		free(x);
		x = NULL;
		/* written out as long as it comes to */
		ct_buf_grow(&b, 256 * 1024, ct_more);
		cx_write(&b, &g_s, g_name, chart_xml, NULL);
		if ( b.fail ) {
			(void)ct_more(b.p, 0);
			return E_NOMEM;
		}
	} else {
		b.p = x;
		b.n = (INT)n;
	}
	/* 中止 is taken until the record is written, not while it is */
	if ( w != NULL && !tw_go(w, 1, 1) ) {
		if ( x != NULL ) free(x);
		else (void)ct_more(b.p, 0);
		return E_ABORT;
	}
	er = rec_write(&g_obj, b.p, b.n);
	if ( x != NULL ) free(x);
	else (void)ct_more(b.p, 0);
	return er;
}

static void content_saved( void );

ER save( void )
{
	ER	er;

	eng_wait();
	content_sync();
	er = save_write(NULL);
	if ( er >= E_OK ) {
		links_count();
		g_changed = FALSE;
		content_saved();
	}
	return er;
}

/* What saving came to: told, and the window closed when it was to be */
static void saved( ER er, BOOL close_after )
{
	char	s[48];

	g_dirty = TRUE;
	if ( er >= E_OK ) {
		links_count();
		g_changed = FALSE;
		content_saved();
		note("saved");
		say("保存しました");
		if ( close_after ) g_closing = TRUE;
	} else if ( er == E_ABORT ) {
		note("save stopped");
		say("保存を中止しました。実身は元のままです");
	} else {
		snprintf(s, sizeof(s), "not saved %d", (INT)er);
		note(s);
		/* the window stays, and what was changed with it */
		warn("保存できませんでした", ( er == E_NOMEM ) ? "メモリが足りません"
					     : ( er == E_LIMIT ) ? "ディスクの空きが足りません"
					     : "実身に書き込めませんでした");
	}
}

/* 保存, by the work of saving when it can; close_after: the window then closes */
void save_start( BOOL close_after )
{
	eng_wait();
	content_sync();		/* what the elements say is the sheet as it is now */
	memset(&g_ej, 0, sizeof(g_ej));
	g_ej.close_after = close_after;
	if ( eng_start(EJ_SAVE) ) return;
	saved(save_write(NULL), close_after);
}

BOOL eng_saving( void )
{
	return (BOOL)( tw_busy(&g_eng) && g_ej.kind == EJ_SAVE );
}

/* ---------------------------------------------------------------- the desktop */

/* What came while the desktop was asked: the presses and keys were the desktop's */
static void settle( void )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( !g_closing && ob_rea_rec(g_port, 0, 0, &m, sizeof(m), &asz) >= E_OK ) {
		if ( ( m.event & ( OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY | OB_E_ENTER
				 | OB_E_LEAVE | OB_E_WHEEL ) ) != 0 ) {
			continue;
		}
		event(&m);
	}
}

/* A page of the sheet into the object the desktop prints from */
static ER prn_put( void *arg, CONST UB *xml, INT n )
{
	return ui_prn_page((T_UIPRN *)arg, xml, n);
}

/*
 * 印刷 asked of the desktop and not answered yet (ts/tvwork.h, TV_PRINTS):
 * the answer comes when 基本印刷 has printed or been put away, and the
 * window goes on being drawn and worked meanwhile
 */
static TV_PRINTS	g_prn;

static void printed( ER er, void *arg )
{
	char	line[48];

	snprintf(line, sizeof(line), "print answered %d", (INT)er);
	note(line);
	g_dirty = TRUE;
}

BOOL print_event( CONST T_OBNTM *m )
{
	return tw_print_event(&g_prn, m);
}

void prints_drop( void )
{
	tw_print_drop(&g_prn);
}

/*
 * 印刷: the sheet made pages (calc_print.c) in an object the desktop is
 * asked to print (DT_RQ_PRINT); its panels say how, and the file it
 * writes goes on the desktop.
 */
ER print_sheet( void )
{
	T_UIPRN		*up = tw_print_room(&g_prn);
	CXPRINT		pr;
	INT		n;
	ER		er;
	char		line[96];

	if ( up == NULL ) {
		say("前の印刷が終わってから印刷してください");
		return E_LIMIT;
	}
	er = ui_prn_open(up, &g_obj);
	if ( er < E_OK ) {
		return er;
	}
	memset(&pr, 0, sizeof(pr));
	pr.put = prn_put;
	pr.arg = up;
	pr.chart = chart_print;
	pr.more = ct_more;
	n = cx_print(&g_s, &pr);
	er = ( n < 0 ) ? (ER)n : ui_prn_ready(up);
	snprintf(line, sizeof(line), "print %d pages (%d)", n, (INT)er);
	note(line);
	if ( n == 0 ) {
		say("印刷するセルがありません");
	} else if ( er >= E_OK ) {
		T_DTREQ	rq;

		memset(&rq, 0, sizeof(rq));
		rq.req = DT_RQ_PRINT;
		rq.target = up->obj;
		(void)dq_part(&g_dq, DT_TAIL_NAME, g_name, -1);
		er = g_dq.er;
		g_dq.er = E_OK;
		if ( er >= E_OK ) {
			/* the person works the desktop's panels: answered whenever that ends */
			er = tw_print_ask(&g_prn, up, &rq, g_dq.tail, g_dq.tailsz, &g_win, g_port, printed, NULL);
			g_dq.tailsz = 0;
			if ( er >= E_OK ) {
				note("print asked");
				return E_OK;
			}
			snprintf(line, sizeof(line), "print answered %d", (INT)er);
			note(line);
			return er;		/* the pages' object thrown away by tw_print_ask */
		}
		g_dq.tailsz = 0;
		snprintf(line, sizeof(line), "print answered %d", (INT)er);
		note(line);
	}
	ui_prn_close(up);
	return er;
}

ER ask_desktop( T_DTREQ *rq, T_DTANS *an, INT wait_ms )
{
	ER	er = dq_ask(&g_dq, rq, an, &g_win, wait_ms);

	settle();
	return er;
}

/* The link in the cell in hand, and its element */
static CXCELL *the_link( void )
{
	CXCELL	*c = cx_get(&g_s, g_col, g_row);

	return ( c != NULL && c->kind == CX_LINK && c->el != NULL ) ? c : NULL;
}

/* The cell's link with attributes set (a value of NULL takes one off) */
static BOOL link_edit( CXCELL *c, CONST CTSET *set, INT n )
{
	INT	max = c->ellen + 512, k;
	UB	*tmp;
	CTBUF	b;
	BOOL	ok;

	for ( k = 0; k < n; k++ ) {
		if ( set[k].value != NULL ) max += 6 * (INT)strlen((CONST char *)set[k].value);
	}
	tmp = malloc((size_t)max);
	if ( tmp == NULL ) return FALSE;
	ct_buf(&b, tmp, max);
	ct_link_edit(&b, c->el, c->ellen, set, n);
	ok = (BOOL)( !b.fail && cx_set_el(c, CX_LINK, b.p, b.n) );
	free(tmp);
	if ( ok ) changed_cell(c->col, c->row);
	return ok;
}

/* A link to a new object put in the first empty cell under the link in hand */
static void link_below( CXCELL *c, CONST TS_UUID *nid )
{
	eng_wait();		/* the engine not the work's */
	CTSET	set[3];
	char	ids[TS_UUID_STRLEN + 8], vs[TS_UUID_STRLEN + 1];
	TS_UUID	vid;
	INT	row, max = c->ellen + 256;
	UB	*tmp = malloc((size_t)max);
	CTBUF	b;

	if ( tmp == NULL ) return;
	for ( row = c->row + 1; row <= CX_ROWS_MAX; row++ ) {
		CXCELL	*d = cx_get(&g_s, c->col, row);

		if ( cx_merge_of(&g_s, c->col, row) >= 0 ) continue;
		if ( d == NULL || ( d->kind == CX_TEXT && d->text[0] == 0 ) ) break;
	}
	ct_uuid_str(nid, ids);
	strcat(ids, "_0.xtad");
	new_vobjid(&vid);
	ct_uuid_str(&vid, vs);
	set[0].name = "id";
	set[0].value = (CONST UB *)ids;
	set[1].name = "vobjid";
	set[1].value = (CONST UB *)vs;
	set[2].name = "name";
	set[2].value = NULL;
	ct_buf(&b, tmp, max);
	ct_link_edit(&b, c->el, c->ellen, set, 3);
	if ( !b.fail && row <= CX_ROWS_MAX ) {
		CXCELL	*d = cx_make(&g_s, c->col, row);

		if ( d != NULL && cx_set_el(d, CX_LINK, b.p, b.n) ) {
			(void)ce_blank(c->col, row);
			cx_grow(&g_s, c->col, row);
			g_row = g_arow = row;
			changed_cell(c->col, row);
		}
	}
	free(tmp);
}

/*
 * What a window opened from a link of the sheet did to it, told by the
 * desktop (DT_F_LINK): the view it closed with written into the link, or
 * a link to the copy it was saved as put under it, as 新版作成 puts one
 */
void link_told( CONST T_DTANS *an )
{
	CTVIEW	v;
	CTSET	set[CT_VIEW_SET];
	TS_UUID	obj, vid, u;
	UB	vs[TS_UUID_STRLEN + 1];
	INT	n = ct_link_told(an, &obj, &vid, &v, set), i;
	char	s[96];

	if ( n < 0 || memcmp(&obj, &g_obj, sizeof(obj)) != 0 ) return;
	for ( i = 0; i < g_s.n; i++ ) {
		CXCELL	*c = g_s.c[i];

		if ( c->kind != CX_LINK || ct_attr_text(c->el, c->ellen, "vobjid", vs, (INT)sizeof(vs)) != TS_UUID_STRLEN
		  || !ct_uuid_parse(vs, &u) || memcmp(&u, &vid, sizeof(u)) != 0 ) continue;
		if ( an->how == DT_HOW_LINK_ADD ) {
			link_below(c, &an->into);
			snprintf(s, sizeof(s), "a link to the copy saved put with its link");
		} else if ( an->how == DT_HOW_LINK_KEEP ) {
			(void)link_edit(c, set, n);
			snprintf(s, sizeof(s), "link applist told: %s", ( set[0].value != NULL ) ? "kept as said" : "none");
		} else {
			(void)link_edit(c, set, n);
			snprintf(s, sizeof(s), "link view written back: %s,%s", v.sx, v.sy);
		}
		note(s);
		g_dirty = TRUE;
		return;
	}
}

/* ---------------------------------------------------------------- 仮身操作 and 実身操作 */

/* A cell's link as the 仮身操作 take it, its words in memory of their own */
typedef struct {
	T_TVLINK	l;
	UB		*words;
} CLINK;

static INT	g_vop_col, g_vop_row;	/* the cell of the link the desktop was last asked of */

static BOOL clink_of( CXCELL *c, CLINK *k )
{
	INT	room = CT_VOP_ROOM(c->ellen);

	k->words = malloc((size_t)room);
	if ( k->words == NULL ) {
		say("メモリが足りません");
		return FALSE;
	}
	(void)ct_vop_link(&k->l, c->el, c->ellen, k->words, room);
	link_box(c, &k->l.box);
	k->l.app = c;
	g_vop_col = c->col;
	g_vop_row = c->row;
	return TRUE;
}

static void clink_free( CLINK *k )
{
	free(k->words);
	k->words = NULL;
}

/* What came while the desktop was asked, taken after each answer */
static void vop_after( void )
{
	settle();
}

/* The links are named for the desktop (DT_F_LINK) while it has the channel to tell */
static BOOL vop_named( TS_UUID *p_parent, TS_UUID *p_chan )
{
	if ( g_lport <= 0 ) return FALSE;
	*p_parent = g_obj;
	*p_chan = g_lch;
	return TRUE;
}

/* What the desktop answered, written into the cell's link */
static BOOL vop_put( T_TVLINK *l, UINT what, CONST T_TVPUT *p )
{
	CXCELL		*c = (CXCELL *)l->app;
	CTSET		set[CT_VOP_LOOK_SET];
	CTVOPTXT	t;

	if ( what == TV_VOP_W_LOOK ) return link_edit(c, set, ct_vop_look(p->an, set, &t));
	set[0].name = ( what == TV_VOP_W_REL ) ? "relationship" : "applist";
	set[0].value = ( p->len > 0 ) ? p->text : NULL;
	return link_edit(c, set, 1);
}

/* 実身複製 and 新版作成: the copy's link in the first empty cell under the link */
static void vop_put_copy( T_TVLINK *l, CONST TS_UUID *copy, UINT why )
{
	link_below((CXCELL *)l->app, copy);
}

/* What the desktop did changed the link it was asked of */
static void vop_changed( void )
{
	changed_cell(g_vop_col, g_vop_row);
}

static CONST T_TVVOP *vop( void )
{
	static T_TVVOP	h;
	static DQTV	d;

	if ( h.put == NULL ) {
		dq_tv_asker(&h.ask, &d, &g_dq, &g_win, vop_after);
		h.note = note;
		h.say = say;
		h.named = vop_named;
		h.put = vop_put;
		h.put_copy = vop_put_copy;
		h.changed = vop_changed;
	}
	return &h;
}

void link_open( INT col, INT row )
{
	CXCELL	*c = cx_get(&g_s, col, row);
	TS_UUID	u;
	CLINK	k;

	if ( c == NULL || c->kind != CX_LINK || !link_target(c, &u) || !clink_of(c, &k) ) return;
	(void)tv_vop_open(vop(), &k.l);
	clink_free(&k);
}

void link_menu( ID mid, BOOL on )
{
	CXCELL	*c = on ? the_link() : NULL;
	CLINK	k;

	if ( c == NULL || !clink_of(c, &k) ) {
		tv_vop_menu(vop(), mid, NULL);
		return;
	}
	tv_vop_menu(vop(), mid, &k.l);
	clink_free(&k);
}

void link_op( CONST char *code, INT index )
{
	CXCELL	*c = the_link();
	TS_UUID	u;
	CLINK	k;

	if ( c == NULL || !link_target(c, &u) || !clink_of(c, &k) ) return;
	(void)tv_vop_command(vop(), &k.l, code, index);
	clink_free(&k);
	g_dirty = TRUE;
}

/* 背景色変更: the paper of the sheet's object */
void paper_ask( void )
{
	T_DTREQ	rq;
	T_DTANS	an;
	char	s[40];

	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_PAPER;
	rq.target = g_obj;
	rq.look.bgcol = g_bg;
	if ( ask_desktop(&rq, &an, 30 * 60 * 1000) < E_OK ) return;
	/* 仮身属性と同じ: no paper of its own, the sheet's as when its metadata says none */
	g_bg = ( an.look.bgcol == DT_PAPER_SAME ) ? C_PAPER : ( an.look.bgcol & 0x00FFFFFFU );
	snprintf(s, sizeof(s), ( an.look.bgcol == DT_PAPER_SAME ) ? "paper same as the link #%06x" : "paper #%06x", (UINT)g_bg);
	note(s);
	say("背景色を変更しました");
	g_dirty = TRUE;
}

/* ---------------------------------------------------------------- links put in */

static void hex_col( char *out, UINT c, CONST char *dflt )
{
	if ( c == 0xFFFFFFFFU ) strcpy(out, dflt);
	else snprintf(out, 8, "#%06x", c & 0x00FFFFFFU);
}

/* A link put in a cell, its element as given; what the cell held before goes */
static BOOL put_link( INT col, INT row, CONST UB *el, INT len )
{
	eng_wait();		/* the engine not the work's */
	CXCELL	*c;
	INT	m = cx_merge_of(&g_s, col, row);

	if ( m >= 0 ) {
		col = g_s.m[m].c0;		/* a join takes it in its corner */
		row = g_s.m[m].r0;
	}
	c = cx_make(&g_s, col, row);
	if ( c == NULL || !cx_set_el(c, CX_LINK, el, len) ) return FALSE;
	(void)ce_blank(col, row);
	cx_grow(&g_s, col, row);
	changed_cell(col, row);
	return TRUE;
}

/* Links dropped on the window: in a row of cells from the one they were let go over */
void dropped( void )
{
	T_OBDROP	*d;
	CTBUF		b;
	char		el[900], fr[8], ch[8], tb[8], bg[8], vs[40], ts[40];
	INT		i, n = 0, col, row;

	if ( ( d = ui_drop(&g_ui) ) == NULL ) return;
	col = col_at(d->x - grid_left() + g_sx);
	row = row_at(d->y - grid_top() + g_sy);
	if ( d->y < grid_top() || d->x < grid_left() || col < 1 || row < 1 ) {
		ui_drop_answer(&g_ui, d, OB_DR_REFUSE, "セルの上に置いてください");
		return;
	}
	ui_drop_answer(&g_ui, d, OB_DR_ACCEPT, "");
	for ( i = 0; i < d->n && col + i <= CX_COLS_MAX; i++ ) {
		T_OBDROPV	*v = &d->v[i];
		INT		w = v->right - v->left, h = v->bottom - v->top;
		UINT		disp = ( v->disp != 0 ) ? v->disp : 0x31U;
		TS_UUID		vid;

		if ( w < 20 ) w = LINK_W;
		if ( h < 12 ) h = LINK_H;
		new_vobjid(&vid);
		ct_uuid_str(&v->target, ts);
		ct_uuid_str(&vid, vs);
		hex_col(fr, v->frcol, "#000000");
		hex_col(ch, v->chcol, "#000000");
		hex_col(tb, v->tbcol, "#ffffff");
		hex_col(bg, v->bgcol, "#ffffff");
		snprintf(el, sizeof(el),
			 "<link id=\"%s_0.xtad\" vobjid=\"%s\" tbcol=\"%s\" frcol=\"%s\" chcol=\"%s\" bgcol=\"%s\""
			 " chsz=\"%d\" dlen=\"0\" framedisp=\"%s\" namedisp=\"%s\" pictdisp=\"%s\" roledisp=\"%s\""
			 " typedisp=\"%s\" updatedisp=\"%s\" hidden=\"false\" width=\"%d\" height=\"%d\""
			 " autoopen=\"false\" scrollx=\"0\" scrolly=\"0\" zoomratio=\"1\"",
			 ts, vs, tb, fr, ch, bg, ( v->chsz > 0 ) ? v->chsz : 14,
			 ( disp & 0x10 ) ? "true" : "false", ( disp & 0x01 ) ? "true" : "false",
			 ( disp & 0x20 ) ? "true" : "false", ( disp & 0x02 ) ? "true" : "false",
			 ( disp & 0x04 ) ? "true" : "false", ( disp & 0x08 ) ? "true" : "false", w, h);
		/* and the name, relationship and applist it was carried with, as long as they are */
		ct_buf_grow(&b, 1024, ct_more);
		ct_put(&b, el);
		ct_drop_words(&b, d, i);
		ct_put(&b, "/>");
		if ( b.fail ) {
			(void)ct_more(b.p, 0);
			say("メモリが足りないため、仮身をすべては置けませんでした");
			break;
		}
		if ( put_link(col + i, row, b.p, b.n) ) n++;
		(void)ct_more(b.p, 0);
	}
	if ( n > 0 ) {
		char	s[80];

		g_col = g_acol = col + n - 1;
		g_row = g_arow = row;
		g_cells_on = TRUE;
		g_chart = -1;
		shown_all();
		snprintf(s, sizeof(s), "dropped %d", n);
		note(s);
	}
}

/*
 * The link in the cell in hand, carried out of the window: the desktop
 * follows the pointer with its outline and answers where it was let go
 * (tv_vop_carry_out). Over a window that takes links, it is put there
 * and, unless the second button went down on the way (a copy), taken out
 * of the cell. Pressed twice before it was carried, a link to a copy of
 * its object is put there and the cell keeps its own.
 */
void carry_out( INT x0, INT y0, BOOL twice )
{
	CXCELL		*c = the_link();
	T_TVCARRY	r;
	TS_UUID		u;
	CLINK		k;

	if ( c == NULL || !link_target(c, &u) || !clink_of(c, &k) ) return;
	if ( tv_vop_carry_out(vop(), &k.l, 1, NULL, x0, y0, twice, NULL, &r) >= E_OK && r.moved ) {
		cell_clear(g_col, g_row);
		g_link_on = FALSE;
	}
	clink_free(&k);
	g_dirty = TRUE;
}

/* ---------------------------------------------------------------- the tray */

typedef struct {
	INT	kind;
	UB	*text, *el;
	INT	ellen;
	CONST CXSTYLE	*st;	/* shared (cx_style) */
	INT	dc, dr;			/* where in the range, from its corner */
} CLIP;

static CLIP	*g_clip;		/* the cells copied that were there, row by row */
static INT	g_nclip;
static INT	g_clip_w, g_clip_h, g_clip_col, g_clip_row;
static BOOL	g_clip_cut;
static D	g_clip_time;		/* when it went in the tray */
static UB	*g_clip_name;		/* its name then, whole (malloc) */

static void clip_free( void )
{
	INT	i;

	for ( i = 0; g_clip != NULL && i < g_nclip; i++ ) {
		free(g_clip[i].text);
		free(g_clip[i].el);
	}
	free(g_clip);
	g_clip = NULL;
	g_nclip = 0;
	g_clip_w = g_clip_h = 0;
}

/*
 * The tray whole (tr_get_stsv), malloc'd: asked with room for what it
 * said it takes, again while a set put in meanwhile makes it more
 */
T_TRSTSV *tray_stsv( void )
{
	T_TRSTSV	*s;
	ER		n = tr_get_stsv(NULL, 0), got;

	while ( n > 0 ) {
		s = malloc((size_t)n);
		if ( s == NULL ) return NULL;
		got = tr_get_stsv(s, n);
		if ( got >= E_OK && got <= n ) return s;
		free(s);
		n = got;
	}
	return NULL;
}

/* The set in hand: its time and name (malloc'd, when p_name is given), FALSE when the tray is empty */
static BOOL hand_set( D *p_time, UB **p_name, UINT *p_kinds )
{
	T_TRSTSV *s = tray_stsv();
	BOOL	yes = FALSE;

	if ( p_name != NULL ) *p_name = NULL;
	if ( s != NULL && s->hand > 0 && s->hand <= s->nlevel ) {
		*p_time = s->set[s->hand].time;
		if ( p_name != NULL ) *p_name = (UB *)strdup((CONST char *)TR_STSV_NAME(s, s->hand));
		if ( p_kinds != NULL ) *p_kinds = s->set[s->hand].kinds;
		yes = (BOOL)( p_name == NULL || *p_name != NULL );
	}
	free(s);
	return yes;
}

BOOL tray_has( void )
{
	D	t;
	UINT	k = 0;

	return (BOOL)( hand_set(&t, NULL, &k) && ( k & ( 1U << TR_TAD ) ) != 0 );
}

void tray_menu( ID mid )
{
	TS_UUID		td;
	T_TRSTSV	*s = tray_stsv();
	UB		*rows;
	INT		i, at = 0, room = 0;

	if ( s == NULL ) return;
	if ( ui_uuid(SYSDEF_MENU_TRAY, &td) >= E_OK ) {
		/* the rows one after another, each with its terminator: the list whole (stride 0) */
		for ( i = 1; i <= s->nlevel; i++ ) room += 12 + s->set[i].namelen + 1;
		rows = malloc((size_t)room + 1);
		if ( rows != NULL ) {
			for ( i = 1; i <= s->nlevel; i++ ) {
				at += snprintf((char *)rows + at, (size_t)( room + 1 - at ), "%d %s", i,
					       (CONST char *)TR_STSV_NAME(s, i)) + 1;
			}
			(void)mn_set_lst(mid, &td, "tray.level", rows, 0, s->nlevel);
			free(rows);
		}
		if ( s->hand > 0 ) (void)mn_chg_idx(mid, &td, "tray.level", s->hand - 1, MN_TICK);
		(void)mn_chg_atr(mid, &td, "tray.clear", ( s->nlevel == 0 ) ? MN_GREY : 0);
	}
	free(s);
}

static UB *dup_str( CONST UB *s, INT n )
{
	UB	*d = malloc((size_t)n + 1);

	if ( d != NULL ) {
		memcpy(d, s, (size_t)n);
		d[n] = 0;
	}
	return d;
}

/*
 * What is taken, to the tray: kept here as cells, put there as words or
 * links. Only the cells that are there are kept, so that a large range
 * with little in it takes little; what could not be kept is told, and
 * nothing is taken away then.
 */
void copy_cells( BOOL cut )
{
	eng_wait();		/* the engine not the work's */
	CXRANGE	r;
	CTLNK	*l;
	CTBUF	b;
	T_TRREC	tr;
	INT	i, n = 0, nl = 0, row, last_row, last_col;
	char	s[80];
	ER	er;

	range_of(&r);
	clip_free();
	g_clip_w = r.c1 - r.c0 + 1;
	g_clip_h = r.r1 - r.r0 + 1;
	for ( i = 0; i < g_s.n; i++ ) {
		CONST CXCELL	*c = g_s.c[i];

		if ( c->col >= r.c0 && c->col <= r.c1 && c->row >= r.r0 && c->row <= r.r1 ) n++;
	}
	g_clip = calloc((size_t)( n + 1 ), sizeof(CLIP));
	l = calloc((size_t)( n + 1 ), sizeof(CTLNK));
	if ( g_clip == NULL || l == NULL ) {
		free(l);
		clip_free();
		warn("トレーに入れられませんでした", "メモリが足りません。セルは元のままです");
		return;
	}
	g_clip_col = r.c0;
	g_clip_row = r.r0;
	g_clip_cut = cut;
	/* the words, a paragraph a row and a tab between the cells, the cells in order */
	ct_buf_grow(&b, 64 * 1024, ct_more);
	ct_put(&b, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n");
	last_row = r.r0;
	last_col = r.c0;
	ct_put(&b, "<p>");
	for ( i = 0; i < g_s.n; i++ ) {
		CXCELL	*c = g_s.c[i];
		CLIP	*k;

		if ( c->col < r.c0 || c->col > r.c1 || c->row < r.r0 || c->row > r.r1 ) continue;
		for ( row = last_row; row < c->row; row++ ) {
			ct_put(&b, "</p>\n<p>");
			last_col = r.c0;
		}
		last_row = c->row;
		for ( ; last_col < c->col; last_col++ ) ct_put(&b, "\t");
		k = &g_clip[g_nclip++];
		k->dc = c->col - r.c0;
		k->dr = c->row - r.r0;
		k->kind = c->kind;
		k->text = dup_str(c->text, (INT)strlen((char *)c->text));
		k->st = c->st;
		if ( c->el != NULL ) {
			k->el = dup_str(c->el, c->ellen);
			k->ellen = c->ellen;
		}
		if ( k->text == NULL || ( c->el != NULL && k->el == NULL ) ) b.fail = TRUE;
		if ( c->kind == CX_LINK && c->el != NULL ) {
			l[nl].el = c->el;
			l[nl].len = c->ellen;
			l[nl].name = (CONST UB *)"";
			nl++;
		}
		cx_esc(&b, c->text, (INT)strlen((char *)c->text));
	}
	for ( row = last_row; row < r.r1; row++ ) ct_put(&b, "</p>\n<p>");
	ct_put(&b, "</p>\n</document>\n</tad>\n");
	if ( nl > 0 && !b.fail ) {
		(void)ct_more(b.p, 0);
		ct_buf_grow(&b, 64 * 1024, ct_more);
		(void)ct_frag(&b, l, nl);
		snprintf(s, sizeof(s), "仮身%d個", nl);
	} else {
		snprintf(s, sizeof(s), "セル%d個", g_clip_w * g_clip_h);
	}
	free(l);
	memset(&tr, 0, sizeof(tr));
	tr.kind = TR_TAD;
	tr.data = b.p;
	tr.size = b.n;
	er = b.fail ? E_NOMEM : tr_psh_dat(&tr, 1, (CONST UB *)s);
	(void)ct_more(b.p, 0);
	free(g_clip_name);
	g_clip_name = NULL;
	if ( er < E_OK || !hand_set(&g_clip_time, &g_clip_name, NULL) ) {
		clip_free();
		warn("トレーに入れられませんでした", ( er == E_NOMEM )
		     ? "メモリが足りません。セルは元のままです" : "セルは元のままです");
		return;
	}
	if ( cut ) {
		/* taken away all at once, and what named them worked out after */
		(void)ce_bulk(1);
		for ( i = 0; i < g_nclip; i++ ) {
			(void)ce_clear(r.c0 + g_clip[i].dc, r.r0 + g_clip[i].dr);
		}
		(void)cx_remove_range(&g_s, &r);
		bulk_end();
		changed(&r);
	}
	snprintf(s, sizeof(s), "%s %d", cut ? "cut" : "copied", g_clip_w * g_clip_h);
	note(s);
	say(cut ? "トレーへ移動しました" : "トレーへ複写しました");
	g_dirty = TRUE;
}

/* A cell copied put back: a formula's references moved by where it goes */
static void paste_one( CONST CLIP *k, INT col, INT row, INT dc, INT dr, BOOL keep_id )
{
	eng_wait();		/* the engine not the work's */
	if ( k->kind == CX_LINK && k->el != NULL ) {
		CXCELL	*c;
		CTBUF	b;

		ct_buf_grow(&b, k->ellen + 128, ct_more);
		if ( keep_id ) {
			ct_putn(&b, k->el, k->ellen);
		} else {
			CTSET	set;
			char	vs[TS_UUID_STRLEN + 1];
			TS_UUID	vid;

			new_vobjid(&vid);
			ct_uuid_str(&vid, vs);
			set.name = "vobjid";
			set.value = (CONST UB *)vs;
			ct_link_edit(&b, k->el, k->ellen, &set, 1);
		}
		if ( !b.fail && put_link(col, row, b.p, b.n) && ( c = cx_get(&g_s, col, row) ) != NULL ) {
			c->st = k->st;
		}
		(void)ct_more(b.p, 0);
	} else if ( k->kind == CX_IMAGE && k->el != NULL ) {
		CXCELL	*c = cx_make(&g_s, col, row);

		if ( c != NULL && cx_set_el(c, CX_IMAGE, k->el, k->ellen) ) {
			(void)cx_style_add(c, k->st);
			(void)ce_blank(col, row);
		}
	} else {
		/* a reference moved may grow by a few letters, or to #REF! */
		INT	n = (INT)strlen((char *)k->text), max = n * 2 + 64;
		UB	*t = malloc((size_t)max);
		CXCELL	*c;

		if ( t == NULL ) return;
		if ( k->text[0] == '=' ) (void)cx_move_refs(k->text, n, dc, dr, g_s.maxcol, g_s.maxrow, t, max);
		else memcpy(t, k->text, (size_t)n + 1);
		cell_text(col, row, t);
		c = cx_get(&g_s, col, row);
		if ( c != NULL && k->st->has != 0 ) (void)cx_style_add(c, k->st);
		free(t);
	}
	cx_grow(&g_s, col, row);
}

/* The xmlTAD fragment of the set in hand, read whole */
static UB *tray_frag( INT *p_len )
{
	T_TRINF	inf;
	UB	*buf;
	SZ	asz = 0;
	INT	i;

	*p_len = 0;
	for ( i = 0; ; i++ ) {
		if ( tr_ref_rec(TR_HAND, i, &inf) < E_OK ) return NULL;	/* past the last: none */
		if ( inf.kind == TR_TAD && inf.size > 0 ) break;
	}
	buf = malloc((size_t)inf.size + 1);
	if ( buf == NULL ) return NULL;
	if ( tr_rea_rec(TR_HAND, i, buf, inf.size, &asz) < E_OK || asz != inf.size ) {
		free(buf);
		return NULL;
	}
	buf[inf.size] = 0;
	*p_len = (INT)inf.size;
	return buf;
}

/* The words of a text fragment: its paragraphs a line each, its tabs as tabs, entities as letters */
static INT frag_words( CONST UB *x, INT n, UB *out, INT max )
{
	INT	i, k = 0, para = 0;
	BOOL	in_doc = FALSE;

	for ( i = 0; i < n && k < max - 4; ) {
		if ( x[i] == '<' ) {
			INT	e = i;

			while ( e < n && x[e] != '>' ) e++;
			if ( strncmp((CONST char *)x + i, "<document", 9) == 0 ) in_doc = TRUE;
			else if ( strncmp((CONST char *)x + i, "</document", 10) == 0 ) in_doc = FALSE;
			else if ( in_doc && strncmp((CONST char *)x + i, "<tab", 4) == 0 ) out[k++] = '\t';
			else if ( in_doc && ( strncmp((CONST char *)x + i, "<p>", 3) == 0 || strncmp((CONST char *)x + i, "<p ", 3) == 0 ) ) {
				if ( para++ > 0 ) out[k++] = '\n';
			} else if ( in_doc && strncmp((CONST char *)x + i, "<br", 3) == 0 ) out[k++] = '\n';
			i = e + 1;
			continue;
		}
		if ( !in_doc || x[i] == '\n' || x[i] == '\r' ) {
			i++;
			continue;
		}
		if ( x[i] == '&' ) {
			static CONST char *CONST ent[5] = { "&amp;", "&lt;", "&gt;", "&quot;", "&apos;" };
			static CONST char ch[5] = { '&', '<', '>', '"', '\'' };
			INT	e;

			for ( e = 0; e < 5 && strncmp((CONST char *)x + i, ent[e], strlen(ent[e])) != 0; e++ ) ;
			if ( e < 5 ) {
				out[k++] = (UB)ch[e];
				i += (INT)strlen(ent[e]);
				continue;
			}
		}
		out[k++] = x[i++];
	}
	out[k] = 0;
	return k;
}

/*
 * Pasted at the cell in hand: the cells copied here, while they are
 * what the tray holds in hand; otherwise the links of the fragment in
 * hand, a cell each to the right, or its words in the cell. 'take'
 * takes the set out of the tray after (moving from the tray).
 */
void paste_cells( BOOL take )
{
	eng_wait();		/* the engine not the work's */
	D	t;
	UB	*nm = NULL;
	BOOL	same;
	INT	i, n = 0;
	char	s[80];

	same = (BOOL)( g_clip != NULL && g_clip_name != NULL && hand_set(&t, &nm, NULL) && t == g_clip_time
		       && strcmp((CONST char *)nm, (CONST char *)g_clip_name) == 0 );
	free(nm);
	if ( same ) {
		/* put in all at once, and worked out together */
		(void)ce_bulk(1);
		g_many = TRUE;
		for ( i = 0; i < g_nclip; i++ ) {
			CLIP	*k = &g_clip[i];
			INT	tc = g_col + k->dc, tr = g_row + k->dr;

			if ( tc > CX_COLS_MAX || tr > CX_ROWS_MAX ) continue;
			paste_one(k, tc, tr, tc - ( g_clip_col + k->dc ), tr - ( g_clip_row + k->dr ), g_clip_cut);
			n++;
		}
		g_many = FALSE;
		(void)ce_bulk(0);
		shown_all();
		/* each cell told on the console as one typed is, while they are few enough to read */
		if ( g_nclip <= 256 ) {
			for ( i = 0; i < g_nclip; i++ ) {
				CONST CXCELL	*c = cx_get(&g_s, g_col + g_clip[i].dc, g_row + g_clip[i].dr);
				char		ln[200], cn[16];

				if ( c == NULL || c->kind != CX_TEXT ) continue;
				(void)cx_cell_name(c->col, c->row, cn);
				snprintf(ln, sizeof(ln), "set %s shows %.80s", cn, (CONST char *)cx_shown(c));
				note(ln);
			}
		}
	} else {
		INT	len = 0, k;
		UB	*x = tray_frag(&len);
		CTEL	*el;

		if ( x == NULL ) {
			say("トレーに貼り付けるものがありません");
			return;
		}
		/* every link in it */
		k = ct_links(x, len, NULL, 0);
		el = malloc(sizeof(CTEL) * (size_t)( k + 1 ));
		k = ( el != NULL ) ? ct_links(x, len, el, k) : 0;
		if ( k > 0 ) {
			for ( i = 0; i < k && g_col + i <= CX_COLS_MAX; i++ ) {
				CONST UB	*e = x + el[i].at;
				UB		*tmp = malloc((size_t)el[i].len + 256);
				CTSET		set[7];
				CTBUF		b;
				char		vs[TS_UUID_STRLEN + 1], ws[12], hs[12];
				TS_UUID		vid;
				INT		w, h;

				if ( tmp == NULL ) break;
				/* the box it had elsewhere is its size here */
				w = ct_attr_int(e, el[i].len, "width", 0);
				h = ct_attr_int(e, el[i].len, "height", 0);
				if ( w <= 0 ) w = ct_attr_int(e, el[i].len, "vobjright", 0) - ct_attr_int(e, el[i].len, "vobjleft", 0);
				if ( h <= 0 ) h = ct_attr_int(e, el[i].len, "vobjbottom", 0) - ct_attr_int(e, el[i].len, "vobjtop", 0);
				if ( w <= 0 ) w = LINK_W;
				if ( h <= 0 ) h = LINK_H;
				snprintf(ws, sizeof(ws), "%d", w);
				snprintf(hs, sizeof(hs), "%d", h);
				new_vobjid(&vid);
				ct_uuid_str(&vid, vs);
				set[0].name = "vobjid";	set[0].value = (CONST UB *)vs;
				set[1].name = "vobjleft";	set[1].value = NULL;
				set[2].name = "vobjtop";	set[2].value = NULL;
				set[3].name = "vobjright";	set[3].value = NULL;
				set[4].name = "vobjbottom";	set[4].value = NULL;
				set[5].name = "width";	set[5].value = (CONST UB *)ws;
				set[6].name = "height";	set[6].value = (CONST UB *)hs;
				ct_buf(&b, tmp, el[i].len + 256);
				ct_link_edit(&b, e, el[i].len, set, 7);
				if ( !b.fail && put_link(g_col + i, g_row, b.p, b.n) ) n++;
				free(tmp);
			}
		} else {
			UB	*w = malloc((size_t)len + 8);

			if ( w != NULL ) {
				(void)frag_words(x, len, w, len + 8);
				cell_text(g_col, g_row, w);
				n = 1;
			}
			free(w);
		}
		free(el);
		free(x);
	}
	if ( n > 0 && take ) (void)tr_del_dat(TR_HAND);
	shown_all();
	{
		/* the cells pasted over: the clip's, or a row of links, or the one cell */
		CXRANGE	r;

		r.c0 = g_col;
		r.r0 = g_row;
		r.c1 = g_col + ( same ? g_clip_w : ( n > 1 ? n : 1 ) ) - 1;
		r.r1 = g_row + ( same ? g_clip_h : 1 ) - 1;
		changed(&r);
	}
	snprintf(s, sizeof(s), "pasted %d", n);
	note(s);
	say(take ? "トレーから移動しました" : "トレーから複写しました");
}
