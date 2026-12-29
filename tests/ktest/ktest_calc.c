/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_calc.c
 *	基本表計算 (design 11.13): the sheet's record, and the program's own test
 *
 *	The records of application/calc/calc_cases.h are read and written
 *	again, and must come out byte for byte as the plugin's own reading
 *	and writing of them did (tools/calc_cases.js); so must the loading
 *	conversion of a cell (the marks of full width, ［row，col］) and the
 *	moving of a formula's references when it is copied. The sample
 *	sheet the system brings (基本表計算 in the samples) is read for its
 *	cells, look, links, sizes, joins and charts, and written twice to
 *	the same bytes. A row and a column are put in and taken out, and a
 *	range framed. The menus the 操作パネル opens are made, and a window
 *	made a sub window of another as the program makes its panel is
 *	carried and raised with it. Then the program itself is started with
 *	"selftest": it works out the sheets of the table with its engine, V8
 *	or its own, draws the charts and compares them, works the panel's
 *	parts, and answers 0 when all match.
 *
 *	The record is also written in its pieces (cx_w_*), as the program
 *	keeps it in its content object, and the pieces put together must be
 *	cx_write's bytes. Last the desktop opens a sheet with the program,
 *	and the content object its window says is read from here, outside
 *	the program: cells found by a point, a region, the selection and
 *	their IDs, a notice and a serial for each operation as cells are
 *	selected and typed in, and saving writing what the content holds.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/wm.h>
#include <ts/mn.h>
#include <ts/hid.h>
#include <ts/dtreq.h>
#include <ts/shc.h>
#include "ktest_shc.h"
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/calc/calc_tad.h"
#include "../../application/calc/calc_cases.h"

#define N_OF(a)		( (INT)( sizeof(a) / sizeof((a)[0]) ) )
#define OUT_MAX		( 256 * 1024 )
#define SAMPLE		"019b15f8-72b8-7151-a57f-149fb1f59a17"
#define TEXT_ONE	8192		/* bytes of one cell's piece */
#define RUN_TMO		600000		/* ms: the program with V8 read in and started under TCG */

EXPORT void *cx_alloc( INT size )
{
	return Kmalloc((SZ)( size > 0 ? size : 1 ));
}

EXPORT void cx_free( void *p )
{
	if ( p != NULL ) Kfree(p);
}

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL s_eq( CONST UB *a, CONST char *b )
{
	INT	i;

	for ( i = 0; b[i] != 0; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return (BOOL)( a[i] == 0 );
}

/* Where two strings first differ, -1 when they do not */
LOCAL INT differ( CONST UB *a, INT n, CONST char *b )
{
	INT	i, m = s_len(b);

	for ( i = 0; i < n && i < m; i++ ) {
		if ( a[i] != (UB)b[i] ) return i;
	}
	return ( n == m ) ? -1 : i;
}

LOCAL void test_names( void )
{
	char	nm[16];
	INT	col = 0, row = 0;
	CXRANGE	r;

	KT_ASSERT_EQ(cx_col_name(1, nm), 1);
	KT_ASSERT(s_eq((UB *)nm, "A"));
	(void)cx_col_name(26, nm);
	KT_ASSERT(s_eq((UB *)nm, "Z"));
	(void)cx_col_name(27, nm);
	KT_ASSERT(s_eq((UB *)nm, "AA"));
	(void)cx_col_name(16384, nm);
	KT_ASSERT(s_eq((UB *)nm, "XFD"));
	KT_ASSERT_EQ(cx_col_num((CONST UB *)"XFD", 3), 16384);
	(void)cx_cell_name(28, 107, nm);
	KT_ASSERT(s_eq((UB *)nm, "AB107"));
	KT_ASSERT(cx_cell_parse((CONST UB *)"C12", 3, &col, &row));
	KT_ASSERT_EQ(col, 3);
	KT_ASSERT_EQ(row, 12);
	KT_ASSERT(!cx_cell_parse((CONST UB *)"c12", 3, &col, &row));
	KT_ASSERT(cx_range_parse((CONST UB *)"E7:G13", 6, &r));
	KT_ASSERT_EQ(r.c0, 5);
	KT_ASSERT_EQ(r.r1, 13);
}

/* What a cell read holds: as the plugin's conversion makes it */
LOCAL void test_old_form( void )
{
	UB	out[256];
	INT	i, n;

	for ( i = 0; i < N_OF(calc_old); i++ ) {
		n = cx_old_form((CONST UB *)calc_old[i].in, s_len(calc_old[i].in), out, sizeof(out));
		if ( differ(out, n, calc_old[i].out) >= 0 ) {
			tm_printf((UB *)"  conversion %d: \"%s\", not \"%s\"\n", i, out, calc_old[i].out);
		}
		KT_ASSERT_EQ(differ(out, n, calc_old[i].out), -1);
	}
}

/* A formula copied: its references moved as the plugin moves them */
LOCAL void test_refs( void )
{
	UB	out[256];
	INT	i, n;

	for ( i = 0; i < N_OF(calc_adj); i++ ) {
		n = cx_move_refs((CONST UB *)calc_adj[i].in, s_len(calc_adj[i].in), calc_adj[i].dc, calc_adj[i].dr,
				 CX_COLS, CX_ROWS, out, sizeof(out));
		if ( differ(out, n, calc_adj[i].out) >= 0 ) {
			tm_printf((UB *)"  move %d: \"%s\", not \"%s\"\n", i, out, calc_adj[i].out);
		}
		KT_ASSERT_EQ(differ(out, n, calc_adj[i].out), -1);
	}
}

/* A record read and written again: as the plugin writes it */
LOCAL void test_records( void )
{
	UB	*out = (UB *)Kmalloc(OUT_MAX);
	INT	i;

	KT_ASSERT(out != NULL);
	if ( out == NULL ) return;
	for ( i = 0; i < N_OF(calc_records); i++ ) {
		CXSHEET		s;
		CTBUF		b;
		UB		name[64];
		CONST char	*in = calc_records[i].in;
		INT		k = 0, at, d;

		at = 0;
		while ( in[at] != 0 && !( in[at] == 'n' && in[at + 1] == 'a' && in[at + 2] == 'm' && in[at + 3] == 'e'
				   && in[at + 4] == '=' ) ) at++;
		at += 6;
		while ( in[at] != 0 && in[at] != '"' && k < 63 ) name[k++] = (UB)in[at++];
		name[k] = 0;
		cx_init(&s);
		KT_ASSERT_ER(cx_read(&s, (CONST UB *)in, s_len(in)), E_OK);
		ct_buf(&b, out, OUT_MAX);
		cx_write(&b, &s, name, NULL, NULL);
		KT_ASSERT(!b.fail);
		d = differ(b.p, b.n, calc_records[i].out);
		if ( d >= 0 ) {
			tm_printf((UB *)"  record %d differs at %d: \"%.60s\"\n", i, d, b.p + d);
		}
		KT_ASSERT_EQ(d, -1);
		cx_free_all(&s);
	}
	Kfree(out);
}

/* The sample sheet: what it holds, and written twice the same */
LOCAL void test_sample( void )
{
	TS_UUID		u;
	SZ		size = 0;
	UB		*x, *out1, *out2;
	CXSHEET		s;
	CTBUF		b, c;
	CXCELL		*cl;
	TS_UUID		t;
	INT		i;

	KT_ASSERT_ER(ts_str_to_uuid(SAMPLE, &u), E_OK);
	x = knl_obj_record(&u, 0, &size);
	if ( x == NULL ) KT_SKIP("no sample sheet on the system volume");
	out1 = (UB *)Kmalloc(OUT_MAX);
	out2 = (UB *)Kmalloc(OUT_MAX);
	KT_ASSERT(out1 != NULL && out2 != NULL);
	cx_init(&s);
	KT_ASSERT_ER(cx_read(&s, x, (INT)size), E_OK);
	tm_printf((UB *)"  %d bytes: %d cells, %d charts, %d joins\n", (INT)size, s.n, s.nch, s.nm);
	KT_ASSERT(s.paper != NULL);
	KT_ASSERT(s.margin != NULL);
	KT_ASSERT_EQ(cx_width(&s, 2), 137);
	KT_ASSERT_EQ(cx_width(&s, 4), 245);
	KT_ASSERT_EQ(cx_width(&s, 3), CX_CELL_W);
	KT_ASSERT_EQ(cx_height(&s, 5), 49);
	KT_ASSERT_EQ(cx_height(&s, 6), 55);
	cl = cx_get(&s, 2, 5);
	KT_ASSERT(cl != NULL && cl->kind == CX_TEXT && s_eq(cl->text, "仮身も入れられます"));
	cl = cx_get(&s, 4, 5);
	KT_ASSERT(cl != NULL && cl->kind == CX_LINK);
	if ( cl != NULL && cl->kind == CX_LINK ) {
		KT_ASSERT(ct_target(cl->el, cl->ellen, &t));
		KT_ASSERT_EQ(ct_attr_int(cl->el, cl->ellen, "width", 0), 77);	/* the link's width as the sample on the system volume has it */
	}
	cl = cx_get(&s, 5, 7);
	KT_ASSERT(cl != NULL && s_eq(cl->text, "A"));
	KT_ASSERT(cl != NULL && cl->st->side[CX_TOP].on && cl->st->side[CX_LEFT].on && cl->st->side[CX_RIGHT].on
		  && cl->st->side[CX_BOTTOM].on);
	cl = cx_get(&s, 7, 13);
	KT_ASSERT(cl != NULL && s_eq(cl->text, "13"));
	KT_ASSERT_EQ(s.nch, 2);
	if ( s.nch == 2 ) {
		KT_ASSERT_EQ(s.ch[0].kind, CX_CH_BAR);
		KT_ASSERT_EQ(s.ch[1].kind, CX_CH_LINE);
		KT_ASSERT(s.ch[0].has_range && s.ch[0].range.c0 == 5 && s.ch[0].range.r0 == 7
			  && s.ch[0].range.c1 == 7 && s.ch[0].range.r1 == 13);
		KT_ASSERT_EQ(s.ch[0].left, 574);
		KT_ASSERT_EQ(s.ch[0].bottom, 595);
	}
	ct_buf(&b, out1, OUT_MAX);
	cx_write(&b, &s, (CONST UB *)"基本表計算", NULL, NULL);
	KT_ASSERT(!b.fail);
	cx_free_all(&s);

	/* and read back: the same sheet, the same bytes */
	cx_init(&s);
	KT_ASSERT_ER(cx_read(&s, b.p, b.n), E_OK);
	ct_buf(&c, out2, OUT_MAX);
	cx_write(&c, &s, (CONST UB *)"基本表計算", NULL, NULL);
	KT_ASSERT_EQ(c.n, b.n);
	KT_ASSERT_EQ(differ(c.p, c.n, (CONST char *)b.p), -1);
	for ( i = 0; i < s.n && s.c[i]->kind != CX_LINK; i++ ) ;
	KT_ASSERT(i < s.n);
	cx_free_all(&s);
	Kfree(out1);
	Kfree(out2);
	Kfree(x);
}

/* Rows and columns put in and taken out, a range framed */
LOCAL void test_edit( void )
{
	CXSHEET	s;
	CXCELL	*c;
	CXRANGE	r;
	CXSIDE	sd;
	INT	col, row;

	cx_init(&s);
	for ( row = 1; row <= 3; row++ ) {
		for ( col = 1; col <= 3; col++ ) {
			char	t[8];

			t[0] = (char)( 'a' + col - 1 );
			t[1] = (char)( '0' + row );
			t[2] = 0;
			c = cx_make(&s, col, row);
			KT_ASSERT(c != NULL && cx_set_text(c, (CONST UB *)t));
		}
	}
	cx_set_height(&s, 2, 40);
	cx_set_width(&s, 3, 120);
	cx_insert_row(&s, 2);
	KT_ASSERT(cx_get(&s, 1, 2) == NULL);
	KT_ASSERT(s_eq(cx_get(&s, 1, 3)->text, "a2"));
	KT_ASSERT_EQ(cx_height(&s, 3), 40);
	KT_ASSERT_EQ(cx_height(&s, 2), CX_CELL_H);
	cx_delete_col(&s, 1);
	KT_ASSERT(s_eq(cx_get(&s, 1, 1)->text, "b1"));
	KT_ASSERT_EQ(cx_width(&s, 2), 120);
	cx_delete_row(&s, 2);
	KT_ASSERT(s_eq(cx_get(&s, 2, 2)->text, "c2"));
	KT_ASSERT_EQ(s.n, 6);

	r.c0 = 1;
	r.r0 = 1;
	r.c1 = 2;
	r.r1 = 2;
	sd.on = TRUE;
	sd.type = CX_DASHED;
	sd.width = 2;
	sd.colour[0] = '#'; sd.colour[1] = 'f'; sd.colour[2] = 'f'; sd.colour[3] = '0';
	sd.colour[4] = '0'; sd.colour[5] = '0'; sd.colour[6] = '0'; sd.colour[7] = 0;
	cx_frame_range(&s, &r, CX_FR_OUTLINE, &sd);
	c = cx_get(&s, 1, 1);
	KT_ASSERT(c->st->side[CX_TOP].on && c->st->side[CX_LEFT].on && !c->st->side[CX_RIGHT].on && !c->st->side[CX_BOTTOM].on);
	c = cx_get(&s, 2, 2);
	KT_ASSERT(!c->st->side[CX_TOP].on && c->st->side[CX_RIGHT].on && c->st->side[CX_BOTTOM].on);
	KT_ASSERT_EQ(c->st->side[CX_RIGHT].type, CX_DASHED);
	cx_frame_range(&s, &r, CX_FR_NONE, &sd);
	KT_ASSERT(!cx_get(&s, 2, 2)->st->side[CX_RIGHT].on);
	KT_ASSERT(cx_merge_add(&s, &r));
	KT_ASSERT_EQ(cx_merge_of(&s, 2, 2), 0);
	KT_ASSERT_EQ(cx_merge_of(&s, 3, 2), -1);
	cx_free_all(&s);
}

/* A window made as the program makes its windows; its number */
LOCAL INT made( CONST char *name, CONST char *json, TS_UUID *u )
{
	T_OBCRE	c;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)name;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)knl_strlen(json);
	if ( ob_cre_obj(&c, u) < E_OK ) return -1;
	return wm_obj_wid(u);
}

/*
 * The 操作パネル: the menus its buttons open are there and are made; its
 * window, made a sub window of the sheet's with "sub" as the program
 * makes it, is carried with the sheet's window, stops at the top of the
 * screen, and when it is raised the sheet's window comes forward with
 * it, the panel just in front.
 */
LOCAL void test_panel( void )
{
	static CONST char *CONST menus[] = {
		SYSDEF_MENU_CALC_FACE, SYSDEF_MENU_CALC_SIZE, SYSDEF_MENU_CALC_COLOUR, SYSDEF_MENU_CALC_GROUND,
		SYSDEF_MENU_CALC_LCOLOUR, SYSDEF_MENU_CALC_ALIGN, SYSDEF_MENU_CALC_VALIGN, SYSDEF_MENU_CALC_LINE,
		SYSDEF_MENU_CALC_LWIDTH, SYSDEF_MENU_CALC
	};
	TS_UUID		u, win, sub;
	T_WMWIN		w, s0, s1;
	T_DPRECT	o;
	char		j[160], par[TS_UUID_STRLEN + 1];
	INT		i, wid, sid, other, sw = 0, sh = 0;
	ID		mid;

	for ( i = 0; i < N_OF(menus); i++ ) {
		KT_ASSERT_ER(ts_str_to_uuid(menus[i], &u), E_OK);
		KT_ASSERT_ER(mn_cre_men(&u, &mid), E_OK);
		(void)mn_del_men(mid);
	}

	wm_screen(&sw, &sh);
	if ( sw <= 0 ) KT_SKIP("no windows");
	wid = made("calc sheet", "{\"rect\":[200,300,600,600],\"attr\":7}", &win);
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	(void)ts_uuid_to_str(&win, par, sizeof(par));
	knl_strcpy(j, "{\"rect\":[220,200,540,296],\"attr\":1,\"sub\":\"");
	knl_strcat(j, par);
	knl_strcat(j, "\"}");
	sid = made("calc panel", j, &sub);
	KT_ASSERT(sid > 0);
	if ( sid > 0 && wm_ref(sid, &s0) >= E_OK && wm_ref(wid, &w) >= E_OK ) {
		KT_ASSERT_EQ(s0.parent, wid);

		/* carried with the sheet's window */
		o = w.outer;
		o.left += 30;  o.right += 30;
		o.top += 40;   o.bottom += 40;
		KT_ASSERT_ER(wm_move(wid, &o), E_OK);
		KT_ASSERT_ER(wm_ref(sid, &s1), E_OK);
		KT_ASSERT_EQ(s1.outer.left, s0.outer.left + 30);
		KT_ASSERT_EQ(s1.outer.top, s0.outer.top + 40);
		KT_ASSERT_EQ(s1.outer.right - s1.outer.left, s0.outer.right - s0.outer.left);

		/* only resized: it stays */
		o.right += 50;
		KT_ASSERT_ER(wm_move(wid, &o), E_OK);
		KT_ASSERT_ER(wm_ref(sid, &s0), E_OK);
		KT_ASSERT_EQ(s0.outer.left, s1.outer.left);
		KT_ASSERT_EQ(s0.outer.top, s1.outer.top);

		/* to the top of the screen: the panel above it stops there */
		o.bottom -= o.top;
		o.top = 0;
		KT_ASSERT_ER(wm_move(wid, &o), E_OK);
		KT_ASSERT_ER(wm_ref(sid, &s1), E_OK);
		KT_ASSERT_EQ(s1.outer.top, 0);
		KT_ASSERT_EQ(s1.outer.bottom - s1.outer.top, s0.outer.bottom - s0.outer.top);

		/* another window in front; the panel raised brings the sheet's forward */
		o.left = 100;  o.top = 100;  o.right = 700;  o.bottom = 700;
		other = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE, "calc other");
		KT_ASSERT(other > 0);
		KT_ASSERT_ER(wm_raise(sid), E_OK);
		KT_ASSERT_ER(wm_ref(sid, &s1), E_OK);
		KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
		KT_ASSERT_EQ(s1.z, 0);
		KT_ASSERT_EQ(w.z, 1);
		if ( other > 0 ) (void)wm_close(other);
	}
	if ( sid > 0 ) (void)ob_del_obj(&sub);
	(void)ob_del_obj(&win);
}

/* The program started with "selftest": its formulas, charts and records checked by itself */
LOCAL void test_program( void )
{
	TS_UUID	prog, pu;
	T_OBCRE	c;
	T_PSTS	psts;
	ID	pid;
	SYSTIM	t0, t1;
	ER	er;

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_CALC, &prog), E_OK);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = "selftest";
	c.argsz = 8;
	(void)tk_get_otm(&t0);
	er = ob_cre_obj(&c, &pu);
	if ( er < E_OK ) {
		tm_printf((UB *)"  the program cannot be started (%d)\n", (INT)er);
		KT_SKIP("no program object of 基本表計算");
	}
	pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, RUN_TMO);
	(void)tk_get_otm(&t1);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return;
	}
	tm_printf((UB *)"  exit code %d in %d ms\n", psts.exitcd, (INT)( t1.lo - t0.lo ));
	KT_ASSERT_EQ(psts.exitcd, 0);
}

/* ---------------------------------------------------------------- the content object */

/*
 * A sheet's record in its pieces (cx_w_*), each made by itself and put
 * one after another as the program keeps them in its content object:
 * the same bytes as cx_write, for every record of the table and the
 * sample
 */
LOCAL BOOL pieces_same( CONST CXSHEET *s, CONST UB *name, UB *whole, UB *cat )
{
	CTBUF	b, p;
	INT	cols, rows, row, col, i, at = 0;
	BOOL	ok;

	ct_buf(&b, whole, OUT_MAX);
	cx_write(&b, s, name, NULL, NULL);
	ct_buf(&p, cat, OUT_MAX);
	cx_extent(s, &cols, &rows);
	cx_w_head(&p, name);
	cx_w_sizes(&p, s);
	cx_w_row(&p, 1, rows);
	cx_w_page(&p, s);
	for ( row = 1; row <= rows; row++ ) {
		if ( row > 1 ) cx_w_row(&p, row, rows);
		for ( col = 1; col <= cols; col++ ) {
			CTBUF	one;
			LOCAL UB	cell[TEXT_ONE];
			CONST CXCELL	*c = NULL;

			while ( at < s->n && ( s->c[at]->row < row || ( s->c[at]->row == row && s->c[at]->col < col ) ) ) at++;
			if ( at < s->n && s->c[at]->row == row && s->c[at]->col == col ) c = s->c[at];
			/* a cell's piece is its own: made alone, then put on */
			ct_buf(&one, cell, TEXT_ONE);
			cx_w_cell(&one, col, row, c);
			if ( one.fail ) return FALSE;
			ct_putn(&p, one.p, one.n);
		}
	}
	cx_w_row(&p, rows + 1, rows);
	for ( i = 0; i < s->nch; i++ ) cx_w_chart(&p, s, i, NULL, NULL);
	cx_w_tail(&p);
	ok = (BOOL)( !b.fail && !p.fail && b.n == p.n && differ(p.p, p.n, (CONST char *)b.p) == -1 );
	if ( !ok ) {
		INT	d = differ(p.p, p.n, (CONST char *)b.p);

		tm_printf((UB *)"  pieces %d bytes, cx_write %d, differ at %d: \"%.40s\"\n", p.n, b.n, d,
			  ( d >= 0 && d < p.n ) ? p.p + d : (UB *)"");
	}
	return ok;
}

LOCAL void test_pieces( void )
{
	UB	*whole = (UB *)Kmalloc(OUT_MAX), *cat = (UB *)Kmalloc(OUT_MAX), *x;
	TS_UUID	u;
	SZ	size = 0;
	INT	i;

	KT_ASSERT(whole != NULL && cat != NULL);
	if ( whole == NULL || cat == NULL ) goto out;
	for ( i = 0; i < N_OF(calc_records); i++ ) {
		CXSHEET	s;

		cx_init(&s);
		KT_ASSERT_ER(cx_read(&s, (CONST UB *)calc_records[i].in, s_len(calc_records[i].in)), E_OK);
		cx_grow(&s, CX_COLS, CX_ROWS);
		KT_ASSERT(pieces_same(&s, (CONST UB *)"pieces", whole, cat));
		cx_free_all(&s);
	}
	KT_ASSERT_ER(ts_str_to_uuid(SAMPLE, &u), E_OK);
	x = knl_obj_record(&u, 0, &size);
	if ( x != NULL ) {
		CXSHEET	s;

		cx_init(&s);
		KT_ASSERT_ER(cx_read(&s, x, (INT)size), E_OK);
		cx_grow(&s, CX_COLS, CX_ROWS);
		KT_ASSERT(pieces_same(&s, (CONST UB *)"基本表計算", whole, cat));
		cx_free_all(&s);
		Kfree(x);
	}
out:
	if ( whole != NULL ) Kfree(whole);
	if ( cat != NULL ) Kfree(cat);
}

/*
 * The content object of the running program, read from outside it (the
 * test's task is not the program's process; design 10.11.3). The
 * desktop opens a sheet of three columns and three rows -- B wider, row
 * 2 higher, A3:B3 joined -- with 基本表計算, and its window says where
 * the content is (shc_open on the window's UUID).
 *
 * - read: a cell for each place of the grid the record writes, and the
 *   sizes and the paper, are its elements; a cell is found by a point
 *   (a joined one by any point of the join), a region, its ID and the
 *   selection, with its column and row and its piece of the record; all
 *   of them together are the record.
 * - other: a program of its own process, allowed to look at other
 *   programs' windows, is told of an operation and finds the same cells.
 * - edit: a press on C3 selects it, and 5 typed and Enter put in it,
 *   each operation one notice and one serial; the cells it did not
 *   change are not newer. 7 typed in C4 makes a fourth row of elements.
 * - save: Ctrl+S writes record 0 the bytes the content object holds and
 *   the header says the serial saved; closed, the content goes; opened
 *   again, it holds the same.
 */
#define KT_HW		50		/* the rows' numbers' width (calc.h HEAD_W) */
#define KT_HH		24		/* the columns' letters' height (HEAD_H) */
#define LOG_MAX		( 128 * 1024 )
#define IDS_MAX		64

LOCAL UB	*logb;
LOCAL BOOL	desk, up;
LOCAL TS_UUID	sheet, swin;
LOCAL BOOL	sheet_made;
LOCAL INT	swid = -1;
LOCAL T_SHCRD	*rd;
LOCAL UW	ids[IDS_MAX];
LOCAL UB	*made_rec;		/* the record the sheet was made with */
LOCAL INT	made_len;
LOCAL ID	port;
LOCAL TS_UUID	port_u;
LOCAL ID	nid;

LOCAL INT find_at( CONST UB *s, INT n, CONST char *w, INT from )
{
	INT	i, k, wl = s_len(w);

	for ( i = from; i + wl <= n; i++ ) {
		for ( k = 0; k < wl && s[i + k] == (UB)w[k]; k++ ) ;
		if ( k == wl ) return i;
	}
	return -1;
}

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, logb, LOG_MAX) > 0 ) ;
	return pos;
}

LOCAL BOOL wait_for( UD pos, CONST char *w, INT tries )
{
	INT	i, n, k;
	UD	p;

	for ( i = 0; i < tries; i++ ) {
		p = pos;
		n = 0;
		while ( n < LOG_MAX && ( k = tm_log_read(&p, logb + n, LOG_MAX - n) ) > 0 ) n += k;
		if ( find_at(logb, n, w, 0) >= 0 ) return TRUE;
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* The sheet's object: a record 0 that 基本表計算 opens, its panel not shown */
LOCAL ER sheet_make( TS_UUID *u )
{
	static CONST char json[] =
		"{\"name\":\"KT中身表\",\"applist\":{\"basic-calc-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
		"\"window\":{\"pos\":{\"x\":260,\"y\":90},\"width\":560,\"height\":380,\"panel\":false}}";
	CXSHEET	s;
	CXCELL	*c;
	CXSTYLE	st;
	CXRANGE	r;
	CTBUF	b;
	T_OBCRE	cr;
	TS_UUID	cab0;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	cx_init(&s);
	c = cx_make(&s, 1, 1);	(void)cx_set_text(c, (CONST UB *)"1");
	c = cx_make(&s, 2, 1);	(void)cx_set_text(c, (CONST UB *)"2");
	c = cx_make(&s, 3, 1);	(void)cx_set_text(c, (CONST UB *)"=A1+B1");
	c = cx_make(&s, 1, 2);	(void)cx_set_text(c, (CONST UB *)"x");
	knl_memset(&st, 0, sizeof(st));
	st.has = CX_S_BOLD;
	(void)cx_style_add(c, &st);
	c = cx_make(&s, 1, 3);	(void)cx_set_text(c, (CONST UB *)"j");
	(void)cx_make(&s, 2, 3);
	r.c0 = 1;  r.r0 = 3;  r.c1 = 2;  r.r1 = 3;
	(void)cx_merge_add(&s, &r);
	cx_set_width(&s, 2, 120);
	cx_set_height(&s, 2, 30);
	cx_grow(&s, CX_COLS, CX_ROWS);
	made_rec = (UB *)Kmalloc(OUT_MAX);
	if ( made_rec == NULL ) {
		cx_free_all(&s);
		return E_NOMEM;
	}
	ct_buf(&b, made_rec, OUT_MAX);
	cx_write(&b, &s, (CONST UB *)"KT中身表", NULL, NULL);
	made_len = b.n;
	cx_free_all(&s);

	(void)ts_str_to_uuid(SYSDEF_CABINET, &cab0);
	knl_memset(&cr, 0, sizeof(cr));
	cr.type = OB_T_STORAGE;
	cr.sub = OB_S_FILE;
	cr.json = (CONST UB *)json;
	cr.jsonsz = s_len(json);
	cr.near = cab0;
	er = ob_cre_obj(&cr, u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(u, OB_OP_ALL);
	if ( k <= 0 ) return E_NOEXS;
	er = ob_apd_rec(k, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, made_rec, made_len, &asz);
	ob_cls_obj(k);
	return er;
}

/* The window whose attributes say it shows u: its number, its UUID in *win */
LOCAL INT window_showing( CONST TS_UUID *u, TS_UUID *win )
{
	TS_UUID	*list;
	char	us[40], want[64];
	UB	j[512];
	INT	cnt, i, p, wid = -1;
	SZ	asz = 0;
	D	d = 0;
	ID	kw;

	ts_uuid_to_str(u, us, sizeof(us));
	tm_sprintf((UB *)want, (UB *)"\"shows\":\"%s\"", us);
	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return -1;
	for ( i = 0; i < cnt && wid < 0; i++ ) {
		kw = ob_opn_obj(&list[i], OB_OP_ATRRD);
		if ( kw <= 0 ) continue;
		if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK && find_at(j, (INT)asz, want, 0) >= 0 ) {
			p = knl_oj_path(j, (INT)asz, "tessronos", "window");
			p = ( p >= 0 ) ? knl_oj_member(j, (INT)asz, p, "number") : -1;
			if ( p >= 0 && knl_oj_num(j, (INT)asz, p, &d) ) {
				wid = (INT)d;
				*win = list[i];
			}
		}
		ob_cls_obj(kw);
	}
	Kfree(list);
	return wid;
}

/* The desktop asked to open an object, as a process asks it; its answer */
LOCAL ER ask_open( CONST TS_UUID *u )
{
	TS_UUID	d, reply;
	T_DTREQ	rq;
	T_DTANS	an;
	T_OBCRE	c;
	SZ	asz = 0;
	ID	k, ka;
	INT	i;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 13;
	rq.target = *u;
	rq.recno = -1;
	rq.reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	for ( i = 0; er >= E_OK && i < 150; i++ ) {
		if ( ob_rea_rec(ka, 0, 0, &an, sizeof(an), &asz) >= E_OK && asz == (SZ)sizeof(an) && an.seq == rq.seq ) {
			er = an.er;
			break;
		}
		tk_dly_tsk(20);
	}
	if ( i >= 150 ) er = E_TMOUT;
	if ( ka > 0 ) ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/* The sheet opened with 基本表計算 and its window found; the window's number, -1 none */
LOCAL INT sheet_open( TS_UUID *win )
{
	UD	pos = log_now();
	INT	wid = -1, i;

	if ( ask_open(&sheet) < E_OK ) return -1;
	if ( !wait_for(pos, "calc: ready KT中身表", 600) ) return -1;
	for ( i = 0; i < 30 && wid <= 0; i++ ) {
		wid = window_showing(&sheet, win);
		if ( wid <= 0 ) tk_dly_tsk(100);
	}
	if ( wid > 0 ) (void)wm_focus(wid);
	tk_dly_tsk(300);
	return wid;
}

LOCAL void sheet_close( CONST TS_UUID *win )
{
	UD	pos = log_now();

	(void)ob_del_obj(win);
	(void)wait_for(pos, "calc: closed", 100);
}

LOCAL void hid( UINT type, INT x, INT y )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.x = x;
	e.y = y;
	(void)kt_inject(&e);
	tk_dly_tsk(60);
}

LOCAL void key_to( INT wid, UINT code, UINT mods )
{
	T_WMEV	ev;

	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.code = code;
	ev.mods = mods;
	ev.wid = wid;
	knl_wmobj_event(&ev);
	tk_dly_tsk(30);
	ev.type = HID_EV_KEY_UP;
	knl_wmobj_event(&ev);
	tk_dly_tsk(80);
}

/* Notices of the content object's operations, to port */
LOCAL BOOL watch( void )
{
	T_OBCRE	c;
	T_OBNTF	req;

	if ( port <= 0 ) {
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		if ( ob_cre_obj(&c, &port_u) < E_OK ) return FALSE;
		port = ob_opn_obj(&port_u, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
		if ( port <= 0 ) return FALSE;
	}
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = 0x5343;
	nid = ob_ntf_evt(shc_key(rd), SHC_R_HEAD, &req, port);
	return (BOOL)( nid > 0 );
}

/* The notices that came, waiting first_ms for the first and quiet_ms after each */
LOCAL INT notices( INT first_ms, INT quiet_ms )
{
	T_OBNTM	m;
	SZ	asz = 0;
	INT	n = 0, waited = 0, limit = first_ms;

	while ( waited < limit ) {
		if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) >= E_OK && asz == (SZ)sizeof(m) ) {
			if ( m.event == OB_E_CHANGE && m.recno == SHC_R_HEAD ) n++;
			waited = 0;
			limit = quiet_ms;
			continue;
		}
		tk_dly_tsk(20);
		waited += 20;
	}
	return n;
}

LOCAL void unwatch( void )
{
	if ( nid > 0 ) (void)ob_can_evt(nid);
	nid = 0;
}

LOCAL CONST T_SHCHEAD *snap_at( UW serial )
{
	CONST T_SHCHEAD	*h = NULL;
	INT		i;

	for ( i = 0; i < 150; i++ ) {
		if ( shc_snap(rd) >= E_OK && ( h = shc_head(rd) ) != NULL && h->serial >= serial ) return h;
		tk_dly_tsk(20);
	}
	return h;
}

/* The xmlTAD of element id (0 the whole), in memory of its own ending in 0; NULL none */
LOCAL UB *text_of( UW id, SZ *p_len )
{
	SZ	need = 0;
	UB	*b;

	*p_len = 0;
	if ( shc_text(rd, id, NULL, 0, &need) < E_OK && need <= 0 ) return NULL;
	b = (UB *)Kmalloc(need + 1);
	if ( b == NULL ) return NULL;
	if ( shc_text(rd, id, b, need + 1, p_len) < E_OK ) {
		Kfree(b);
		return NULL;
	}
	b[*p_len] = 0;
	return b;
}

LOCAL BOOL bytes_same( CONST UB *a, SZ na, CONST UB *b, SZ nb )
{
	SZ	i;

	if ( na != nb ) return FALSE;
	for ( i = 0; i < na && a[i] == b[i]; i++ ) ;
	return (BOOL)( i == na );
}

/* The cell element of col, row: 0 none */
LOCAL UW cell_id( INT col, INT row )
{
	INT	n = shc_find(rd, SHC_A_EVERY, NULL, ids, IDS_MAX), i;

	for ( i = 0; i < n && i < IDS_MAX; i++ ) {
		CONST T_SHCELEM	*e = shc_elem(rd, ids[i]);

		if ( e != NULL && e->kind == SHC_K_CELL && e->aux[0] == (UW)col && e->aux[1] == (UW)row ) return ids[i];
	}
	return 0;
}

LOCAL INT find_pt( UINT mode, INT x, INT y )
{
	T_SHCKEY	k;

	knl_memset(&k, 0, sizeof(k));
	k.pt.x = x;
	k.pt.y = y;
	return shc_find(rd, SHC_A_POINT | mode, &k, ids, IDS_MAX);
}

LOCAL INT find_rect( UINT mode, INT l, INT t, INT r, INT b )
{
	T_SHCKEY	k;

	k.rect.left = l;
	k.rect.top = t;
	k.rect.right = r;
	k.rect.bottom = b;
	return shc_find(rd, SHC_A_REGION | mode, &k, ids, IDS_MAX);
}

/* Whether element id's piece begins with w */
LOCAL BOOL piece_is( UW id, CONST char *w )
{
	SZ	n = 0;
	UB	*t = text_of(id, &n);
	BOOL	ok = (BOOL)( t != NULL && find_at(t, (INT)n, w, 0) == 0 );

	if ( t != NULL ) {
		if ( !ok ) tm_printf((UB *)"  element %x is \"%.60s\", not \"%s\"\n", (UINT)id, t, w);
		Kfree(t);
	}
	return ok;
}

LOCAL void test_shc_setup( void )
{
	UD	pos;
	TS_UUID	d;
	INT	i;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) {
		up = TRUE;
	} else {
		pos = log_now();
		KT_ASSERT_ER(dt_start(), E_OK);
		up = desk = wait_for(pos, "TessronOS desktop: start", 100);
		for ( i = 0; up && i < 50 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
		/*
		 * the windows the desktop opens by itself as it starts come up in
		 * front of what is opened before them: the sheet waits for them,
		 * since test_shc_edit presses on it
		 */
		if ( up ) (void)wait_for(pos, "settled in ", 1300);	/* or "not settled in": DT_SETTLE_MS over */
		tk_dly_tsk(1000);
	}
	KT_ASSERT(up);
	if ( !up ) return;
	KT_ASSERT_ER(sheet_make(&sheet), E_OK);
	sheet_made = TRUE;
	swid = sheet_open(&swin);
	KT_ASSERT(swid > 0);
	if ( swid <= 0 ) return;
	KT_ASSERT_ER(shc_open(&swin, &rd), E_OK);
}

LOCAL void test_shc_read( void )
{
	CONST T_SHCHEAD	*h;
	CONST T_SHCELEM	*e;
	T_SHCKEY	k;
	UB		*all;
	SZ		na = 0;
	UW		b2;
	INT		n, i;

	if ( rd == NULL ) KT_SKIP("no content object");
	h = snap_at(1);
	KT_ASSERT(h != NULL);
	if ( h == NULL ) return;
	KT_ASSERT_EQ(h->magic, SHC_MAGIC);
	KT_ASSERT_EQ(h->kind, SHC_C_CALC);
	KT_ASSERT_EQ(ts_uuid_cmp(&h->obj, &sheet), 0);
	KT_ASSERT_EQ(h->view.num, h->view.den);

	/* nine cells, the sizes and the paper */
	n = shc_find(rd, SHC_A_EVERY | SHC_A_BACK, NULL, ids, IDS_MAX);
	KT_ASSERT_EQ(n, 11);
	for ( i = 0, n = 0; i < 11 && i < IDS_MAX; i++ ) {
		e = shc_elem(rd, ids[i]);
		if ( e != NULL && e->kind == SHC_K_CELL ) n++;
	}
	KT_ASSERT_EQ(n, 9);

	/* B2 by a point: B is 120 wide from 80, row 2 30 high from 22 */
	b2 = cell_id(2, 2);
	KT_ASSERT(b2 != 0);
	KT_ASSERT_EQ(find_pt(0, KT_HW + 100, KT_HH + 30), 1);
	KT_ASSERT_EQ(ids[0], b2);
	e = shc_elem(rd, b2);
	KT_ASSERT(e != NULL && e->box.left == KT_HW + 80 && e->box.right == KT_HW + 200
		  && e->box.top == KT_HH + 22 && e->box.bottom == KT_HH + 52);
	KT_ASSERT(piece_is(b2, "\t<calcPos cell=\"B2\"/>"));
	KT_ASSERT(piece_is(cell_id(1, 2), "<calcPos cell=\"A2\"/><bold>x</bold>"));
	KT_ASSERT(piece_is(cell_id(3, 1), "\t<calcPos cell=\"C1\"/>=A1+B1"));
	/* the scroll at 0: the window's work area the same */
	KT_ASSERT_EQ(find_pt(SHC_A_VIEW, KT_HW + 100 - h->view.sx, KT_HH + 30 - h->view.sy), 1);
	/* A3:B3 joined: either cell's box is the join's */
	KT_ASSERT_EQ(find_pt(0, KT_HW + 150, KT_HH + 60), 2);
	e = shc_elem(rd, cell_id(1, 3));
	KT_ASSERT(e != NULL && e->box.left == KT_HW && e->box.right == KT_HW + 200);
	/* a region: the four within A1:B2, and the four that meet the edge of B and C */
	KT_ASSERT_EQ(find_rect(SHC_A_INSIDE, KT_HW, KT_HH, KT_HW + 200, KT_HH + 52), 4);
	KT_ASSERT_EQ(find_rect(SHC_A_OVERLAP, KT_HW + 190, KT_HH + 10, KT_HW + 210, KT_HH + 30), 4);
	/* by its ID */
	k.id = b2;
	KT_ASSERT_EQ(shc_find(rd, SHC_A_ID, &k, ids, IDS_MAX), 1);
	/* the cell in hand when it opens: A1 */
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 1);
	KT_ASSERT_EQ(ids[0], cell_id(1, 1));
	/* the whole: the record it was opened from */
	all = text_of(0, &na);
	KT_ASSERT(all != NULL && bytes_same(all, na, made_rec, made_len));
	if ( all != NULL ) Kfree(all);
}

/* Between the other process's watching and its queries: the cell in hand moved right, one operation */
LOCAL void other_change( void *arg )
{
	key_to(swid, 0x4F, 0);			/* → */
}

/*
 * Another process -- a program allowed to look at other programs'
 * windows -- reads the sheet's content: told of the operation of the
 * cell in hand moved, then the cells found by a point, a region, the
 * selection and an ID, and a cell's piece of the record
 */
LOCAL void test_shc_other( void )
{
	TS_UUID		prog;
	T_SHPREQ	rq;
	T_SHPOUT	*out;
	UW		b2 = ( rd != NULL ) ? cell_id(2, 2) : 0, b1 = ( rd != NULL ) ? cell_id(2, 1) : 0;
	INT		r;

	if ( rd == NULL || b2 == 0 ) KT_SKIP("no content object");
	out = (T_SHPOUT *)Kmalloc(sizeof(T_SHPOUT));
	KT_ASSERT(out != NULL);
	if ( out == NULL ) return;
	KT_ASSERT_ER(kt_shc_prog("\"peek\":true,\"peekAnswer\":1", &prog), E_OK);
	knl_memset(&rq, 0, sizeof(rq));
	rq.watch = 1;
	rq.tmo = 8000;
	rq.text_id = b2;
	rq.nq = 4;
	rq.q[0].mode = SHC_A_POINT;
	rq.q[0].key.pt.x = KT_HW + 100;
	rq.q[0].key.pt.y = KT_HH + 30;
	rq.q[1].mode = SHC_A_REGION | SHC_A_INSIDE | SHC_A_BACK;
	rq.q[1].key.rect.left = KT_HW;
	rq.q[1].key.rect.top = KT_HH;
	rq.q[1].key.rect.right = KT_HW + 200;
	rq.q[1].key.rect.bottom = KT_HH + 52;
	rq.q[2].mode = SHC_A_SELECT;
	rq.q[3].mode = SHC_A_ID;
	rq.q[3].key.id = b2;
	r = kt_shc_ask(&prog, &swin, &rq, out, other_change, NULL, 15000);
	KT_ASSERT_EQ(r, 0);
	KT_ASSERT_ER(out->open, E_OK);
	KT_ASSERT_EQ(out->nseen, 1);
	KT_ASSERT(( out->seen_what[0] & SHC_W_SEL ) != 0);
	KT_ASSERT_EQ(out->head.kind, SHC_C_CALC);
	KT_ASSERT_EQ(out->n[0], 1);
	KT_ASSERT_EQ(out->id[0][0], b2);
	KT_ASSERT_EQ(out->n[1], 4);
	KT_ASSERT_EQ(out->n[2], 1);
	KT_ASSERT_EQ(out->id[2][0], b1);		/* A1 to B1 */
	KT_ASSERT_EQ(out->n[3], 1);
	KT_ASSERT_ER(out->text, E_OK);
	KT_ASSERT(out->textlen >= 21 && find_at(out->text_buf, (INT)out->textlen, "\t<calcPos cell=\"B2\"/>", 0) == 0);
	kt_shc_prog_del(&prog);
	Kfree(out);
	key_to(swid, 0x50, 0);			/* ←: A1 in hand again */
	tk_dly_tsk(300);
}

LOCAL void test_shc_edit( void )
{
	CONST T_SHCHEAD	*h;
	T_WMWIN		w;
	UW		s0, c3, ch[16];
	INT		n, m, i;
	BOOL		a1;

	if ( rd == NULL || cell_id(3, 3) == 0 ) KT_SKIP("no content object");
	KT_ASSERT(watch());
	c3 = cell_id(3, 3);
	h = snap_at(1);
	s0 = h->serial;
	(void)notices(100, 100);

	/* a press on C3: the selection, one operation */
	KT_ASSERT_ER(wm_ref(swid, &w), E_OK);
	KT_ASSERT_EQ(wm_at(w.work.left + KT_HW + 240, w.work.top + KT_HH + 63), swid);	/* nothing over C3 */
	hid(HID_EV_MOVE, w.work.left + KT_HW + 240, w.work.top + KT_HH + 63);
	hid(HID_EV_BTN_DOWN, w.work.left + KT_HW + 240, w.work.top + KT_HH + 63);
	hid(HID_EV_BTN_UP, w.work.left + KT_HW + 240, w.work.top + KT_HH + 63);
	n = notices(3000, 500);
	h = snap_at(s0 + 1);
	tm_printf((UB *)"  pressed: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
	KT_ASSERT(n >= 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);
	KT_ASSERT(( h->what & SHC_W_SEL ) != 0);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_SELECT, NULL, ids, IDS_MAX), 1);
	KT_ASSERT_EQ(ids[0], c3);
	tk_dly_tsk(500);

	/* 5 and Enter: the cell's piece, newer than the others */
	s0 = h->serial;
	key_to(swid, 0x22, 0);
	key_to(swid, 0x28, 0);
	n = notices(5000, 800);
	h = snap_at(s0 + 1);
	tm_printf((UB *)"  typed: %d notices, serial %d to %d, what %x\n", n, (INT)s0, (INT)h->serial, (UINT)h->what);
	KT_ASSERT(n >= 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);
	KT_ASSERT(( h->what & ( SHC_W_CONTENT | SHC_W_SEL ) ) != 0);
	KT_ASSERT(piece_is(c3, "\t<calcPos cell=\"C3\"/>5"));
	m = shc_changed(rd, s0, ch, 16);
	for ( i = 0, a1 = FALSE; i < m; i++ ) {
		if ( ch[i] == cell_id(1, 1) ) a1 = TRUE;
	}
	KT_ASSERT(m >= 1 && m <= 2);
	KT_ASSERT(!a1);
	for ( i = 0; i < m && ch[i] != c3; i++ ) ;
	KT_ASSERT(i < m);

	/* 7 in C4: a row more */
	s0 = h->serial;
	key_to(swid, 0x24, 0);
	key_to(swid, 0x28, 0);
	n = notices(5000, 800);
	h = snap_at(s0 + 1);
	KT_ASSERT_EQ((INT)( h->serial - s0 ), n);
	KT_ASSERT_EQ(shc_find(rd, SHC_A_EVERY, NULL, ids, IDS_MAX), 14);
	KT_ASSERT(cell_id(3, 4) != 0 && piece_is(cell_id(3, 4), "\t<calcPos cell=\"C4\"/>7"));
	KT_ASSERT(piece_is(cell_id(1, 4), "<calcPos cell=\"A4\"/>"));
	KT_ASSERT_EQ(find_pt(0, KT_HW + 240, KT_HH + 74 + 11), 1);
	KT_ASSERT_EQ(ids[0], cell_id(3, 4));
}

LOCAL void test_shc_save( void )
{
	CONST T_SHCHEAD	*h;
	UB		*all, *rec;
	SZ		na = 0, nr = 0;
	UD		pos;
	ER		er = E_OK;
	INT		i;

	if ( rd == NULL || swid <= 0 ) KT_SKIP("no content object");
	pos = log_now();
	key_to(swid, 0x16, HID_MOD_LCTRL);		/* Ctrl+S */
	KT_ASSERT(wait_for(pos, "calc: saved", 300));
	tk_dly_tsk(300);
	h = snap_at(1);
	h = snap_at(h->serial);
	KT_ASSERT_EQ(h->saved, h->serial);
	all = text_of(0, &na);
	rec = knl_obj_record(&sheet, 0, &nr);
	KT_ASSERT(all != NULL && rec != NULL);
	if ( all != NULL && rec != NULL ) KT_ASSERT(bytes_same(all, na, rec, nr));
	if ( rec != NULL ) Kfree(rec);

	/* closed: the content goes with the window; opened again, the same */
	unwatch();
	sheet_close(&swin);
	for ( i = 0; i < 50 && ( er = shc_snap(rd) ) >= E_OK; i++ ) tk_dly_tsk(100);
	KT_ASSERT_ER(er, E_NOEXS);
	shc_close(rd);
	rd = NULL;
	swid = sheet_open(&swin);
	KT_ASSERT(swid > 0);
	if ( swid > 0 && shc_open(&swin, &rd) >= E_OK ) {
		UB	*again;
		SZ	ng = 0;

		(void)snap_at(1);
		KT_ASSERT_EQ(shc_find(rd, SHC_A_EVERY, NULL, ids, IDS_MAX), 14);
		again = text_of(0, &ng);
		KT_ASSERT(again != NULL && all != NULL && bytes_same(again, ng, all, na));
		if ( again != NULL ) Kfree(again);
	}
	if ( all != NULL ) Kfree(all);
}

LOCAL void test_shc_teardown( void )
{
	unwatch();
	if ( rd != NULL ) shc_close(rd);
	rd = NULL;
	if ( swid > 0 ) sheet_close(&swin);
	swid = -1;
	if ( port > 0 ) {
		ob_cls_obj(port);
		(void)ob_del_obj(&port_u);
		port = 0;
	}
	if ( desk ) {
		dt_quit();
		desk = FALSE;
	}
	up = FALSE;
	if ( sheet_made ) (void)ob_del_obj(&sheet);
	sheet_made = FALSE;
	if ( made_rec != NULL ) Kfree(made_rec);
	made_rec = NULL;
	wm_update();
}

LOCAL void test_content( void )
{
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_shc_setup);
	KT_RUN(test_shc_read);
	KT_RUN(test_shc_other);
	KT_RUN(test_shc_edit);
	KT_RUN(test_shc_save);
	KT_RUN(test_shc_teardown);
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}

EXPORT void ktest_calc( void )
{
	tm_printf((UB *)"\n[calc] 基本表計算 (design 11.13)\n");
	tm_printf((UB *)"  %d sheets, %d charts in the table\n", N_OF(calc_sheets), N_OF(calc_charts));
	(void)calc_chart_cells;
	KT_RUN(test_names);
	KT_RUN(test_old_form);
	KT_RUN(test_refs);
	KT_RUN(test_records);
	KT_RUN(test_pieces);
	KT_RUN(test_sample);
	KT_RUN(test_edit);
	KT_RUN(test_panel);
	KT_RUN(test_program);
	test_content();
}
