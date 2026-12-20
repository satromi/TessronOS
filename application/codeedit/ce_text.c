/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_text.c
 *	コード編集: the files open, right of the tree (design 11.36)
 *
 *	A file is the bytes of a file taken in (record 1 of its object),
 *	kept as they were read and parted into lines: each line points at
 *	its bytes and says how it ended (LF, CR LF, CR, or not at all on
 *	the last), so that a file is written back with the ends it had. The
 *	bytes are UTF-8; a byte that is not is shown as its value in
 *	brackets (〔E3〕) and kept as it is. A byte order mark at the start is
 *	kept aside and is not part of the first line.
 *
 *	A file of Shift_JIS or EUC-JP is turned into UTF-8 when it is read
 *	(lib/libtxc), when the person chooses that encoding in 〈文字コード〉
 *	or when the bytes are no UTF-8 and read as one of those (the person
 *	is told and chooses), and is written back in it. A record larger than
 *	LOAD_PIECE is read a piece at a time by a task of its own (tv_work.c),
 *	with a panel that shows how far it has come and has 中止; one larger
 *	than CE_BIG is opened to be read only, when the person says so.
 *
 *	The letters are laid on columns: one for a letter of the half width,
 *	two for one of the full width (lt_cp_width, the table the terminal
 *	uses), none for one that joins the letter before, and a tab goes on
 *	to the next multiple of ce_tab; an emoji sequence (U+FE0F after a
 *	letter that is also an emoji, a skin tone, emoji joined by zero width
 *	joiners, a flag) is one letter two columns wide (lt_seq_width), as on
 *	the terminal. The letters
 *	are drawn in the terminal's face (lt_letters: monospace when there is
 *	one), so that a column is as wide as each ASCII letter and the caret,
 *	the selection and かな漢字変換, all placed by columns, stand where the
 *	letters are. Only the lines in view are drawn; when the face is as
 *	wide for every ASCII letter, a run of them is drawn at once, and any
 *	other letter is drawn in its columns, narrowed when the face draws it
 *	wider and in their middle when narrower. The line numbers stand at
 *	the left.
 *
 *	Each file open has a tag in the strip along the top; choosing a tag
 *	shows its file, and a file changed and not saved has 「＊」 after
 *	its name; one whose object no link points at any more, 「(削除)」
 *	(ce_sync.c). The keys move the caret, and with Shift take a selection; so
 *	does the pointer pressed and moved. What is typed goes through かな
 *	漢字変換 (lt_ime.c) in the input mode it was typed in, and the change
 *	itself is ce_edit.c's.
 */

#include "ce.h"
#include <ts/tvwork.h>
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define BAD_COLS	6		/* 〔E3〕: two brackets of the full width and two digits */
#define RUN_MAX		256
#define LOAD_PIECE	( 1024 * 1024 )	/* a record larger is read a piece at a time by a task of its own */

EXPORT CEFILE	*ce_files = NULL;
EXPORT INT	ce_nfiles = 0;
EXPORT INT	ce_cur = -1;

LOCAL INT	files_room = 0;
LOCAL INT	cw = 0;			/* a column's width */
LOCAL BOOL	mono = FALSE;		/* every ASCII letter as wide as a column */

LOCAL void measure( void )
{
	if ( cw > 0 ) return;
	/* a column as wide as a figure in the terminal's face, as its cell (lt_vt.c) */
	cw = lt_letters(-1, 0, 0, (CONST UB *)"0", 0, 0);
	if ( cw < 4 || cw > CE_PX ) cw = CE_PX / 2 + 1;
	mono = (BOOL)( lt_letters(-1, 0, 0, (CONST UB *)"iiii", 0, 0) == 4 * cw
		       && lt_letters(-1, 0, 0, (CONST UB *)"WWWW", 0, 0) == 4 * cw
		       && lt_letters(-1, 0, 0, (CONST UB *)"0 0 ", 0, 0) == 4 * cw );
}

/* ---------------------------------------------------------------- letters */

/* The letter at s (n bytes left): its code point and length, or 0 for a byte that is no UTF-8 */
LOCAL INT decode( CONST UB *s, INT n, UW *p_cp )
{
	UW	c = s[0];
	INT	k, i;

	if ( c < 0x80 ) {
		*p_cp = c;
		return 1;
	}
	if ( c >= 0xC2 && c <= 0xDF ) {
		k = 2;
		c &= 0x1F;
	} else if ( c >= 0xE0 && c <= 0xEF ) {
		k = 3;
		c &= 0x0F;
	} else if ( c >= 0xF0 && c <= 0xF4 ) {
		k = 4;
		c &= 0x07;
	} else {
		return 0;
	}
	if ( n < k ) return 0;
	for ( i = 1; i < k; i++ ) {
		if ( ( s[i] & 0xC0 ) != 0x80 ) return 0;
		c = ( c << 6 ) | ( s[i] & 0x3F );
	}
	/* the shortest form only, and no surrogates */
	if ( ( k == 3 && c < 0x800 ) || ( k == 4 && ( c < 0x10000 || c > 0x10FFFF ) )
	  || ( c >= 0xD800 && c <= 0xDFFF ) ) {
		return 0;
	}
	*p_cp = c;
	return k;
}

/* Columns the letter at s takes from column col, and its length in *p_len */
LOCAL INT cols_of( CONST UB *s, INT n, INT col, INT *p_len )
{
	UW	cp;
	INT	k = decode(s, n, &cp);

	if ( k == 0 ) {
		*p_len = 1;
		return BAD_COLS;
	}
	*p_len = k;
	if ( cp == '\t' ) return ce_tab - col % ce_tab;
	if ( cp < 0x20 || cp == 0x7F ) return 2;		/* a control letter as ^X */
	/*
	 * the letter with what goes on it (marks, U+FE0F, skin tones, the
	 * emoji joined by zero width joiners, a flag's pair), as the terminal
	 * lays it: an emoji sequence is one letter two wide
	 */
	return lt_seq_width(s, n, p_len);
}

/* The column byte `at` of line l starts at */
LOCAL INT col_at( CONST CELINE *l, INT at )
{
	INT	i = 0, col = 0, k;

	while ( i < at && i < l->len ) {
		col += cols_of(l->s + i, l->len - i, col, &k);
		i += k;
	}
	return col;
}

/* The byte of line l whose letter holds column col (the end when past it) */
LOCAL INT byte_at( CONST CELINE *l, INT col )
{
	INT	i = 0, c = 0, k, w;

	while ( i < l->len ) {
		w = cols_of(l->s + i, l->len - i, c, &k);
		if ( c + w > col ) return ( col - c > w / 2 && w > 1 ) ? i + k : i;
		c += w;
		i += k;
	}
	return l->len;
}

/* The widest line: counted once, and from then on with the lines changed (ce_text_touched) */
LOCAL INT widest_of( CEFILE *f )
{
	INT	i, w, most = 0;

	if ( f->widest >= 0 ) return f->widest;
	for ( i = 0; i < f->n; i++ ) {
		w = col_at(&f->line[i], f->line[i].len);
		if ( w > most ) most = w;
	}
	f->widest = most;
	return most;
}

/*
 * A line made shorter leaves the widest as it was until the file is
 * counted again (read again, the tab's width changed): the bar is a
 * little longer than the text, which costs nothing, where counting every
 * line after each change would cost as much as the file is large
 */
EXPORT void ce_text_touched( CEFILE *f, INT y0, INT y1 )
{
	INT	i, w;

	if ( f->widest < 0 ) return;
	for ( i = y0; i <= y1 && i < f->n; i++ ) {
		w = col_at(&f->line[i], f->line[i].len);
		if ( w > f->widest ) f->widest = w;
	}
}

EXPORT void ce_text_retab( void )
{
	INT	i;

	for ( i = 0; i < ce_nfiles; i++ ) ce_files[i].widest = -1;
}

/* ---------------------------------------------------------------- the geometry */

LOCAL INT strip_h( void )
{
	return ce_has_strip ? ce_strip.h : 0;
}

LOCAL INT gutter( void )
{
	INT	d = 1, n;

	if ( !ce_lineno || ce_cur < 0 ) return 4;
	for ( n = ce_files[ce_cur].n; n >= 10; n /= 10 ) d++;
	if ( d < 3 ) d = 3;
	return d * cw + 12;
}

LOCAL INT text_x( void )
{
	return ce_tree_w + 1 + gutter();
}

EXPORT INT ce_text_rows( void )
{
	INT	n = ( ce_win.h - strip_h() ) / CE_LH;

	return ( n > 0 ) ? n : 1;
}

EXPORT INT ce_text_cols( void )
{
	INT	n;

	measure();
	n = ( ce_win.w - text_x() ) / cw;
	return ( n > 0 ) ? n : 1;
}

EXPORT INT ce_text_widest( void )
{
	return ( ce_cur >= 0 ) ? widest_of(&ce_files[ce_cur]) : 0;
}

/* ---------------------------------------------------------------- reading */

/* The bytes parted into lines, each with how it ended */
LOCAL ER part_lines( CEFILE *f )
{
	UB	*b = f->bytes;
	SZ	n = f->size, i, start;
	INT	count = 1, k = 0;

	if ( n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF ) {
		f->bom = TRUE;
		b += 3;
		n -= 3;
	}
	for ( i = 0; i < n; i++ ) {
		if ( b[i] == '\n' || ( b[i] == '\r' && ( i + 1 >= n || b[i + 1] != '\n' ) ) ) count++;
	}
	f->line = (CELINE *)calloc((size_t)count, sizeof(CELINE));
	if ( f->line == NULL ) return E_NOMEM;
	for ( start = 0, i = 0; i < n; i++ ) {
		UB	eol;

		if ( b[i] == '\n' ) {
			eol = CE_EOL_LF;
		} else if ( b[i] == '\r' && i + 1 < n && b[i + 1] == '\n' ) {
			eol = CE_EOL_CRLF;
		} else if ( b[i] == '\r' ) {
			eol = CE_EOL_CR;
		} else {
			continue;
		}
		f->line[k].s = b + start;
		f->line[k].len = (INT)( i - start );
		f->line[k].eol = eol;
		k++;
		if ( eol == CE_EOL_CRLF ) i++;
		start = i + 1;
	}
	f->line[k].s = b + start;
	f->line[k].len = (INT)( n - start );
	f->line[k].eol = CE_EOL_NONE;
	f->n = k + 1;
	return E_OK;
}

/* ---------------------------------------------------------------- the record read */

typedef struct {
	TS_UUID	u;
	INT	rec;
	SZ	size;
	UB	*b;
	SZ	got;
} LOAD;

/* The work's task: the record read a piece at a time, how far told */
LOCAL ER load_work( TV_WORK *w, void *arg )
{
	LOAD	*j = (LOAD *)arg;
	ID	key = ob_opn_obj(&j->u, OB_OP_R);
	SZ	asz;
	ER	er = E_OK;

	if ( key < E_OK ) return (ER)key;
	j->b = (UB *)malloc((size_t)j->size + 1);
	if ( j->b == NULL ) {
		ob_cls_obj(key);
		return E_NOMEM;
	}
	tw_step(w, "ファイルを読み込んでいます");
	while ( j->got < j->size ) {
		SZ	piece = ( j->size - j->got < LOAD_PIECE ) ? j->size - j->got : LOAD_PIECE;

		asz = 0;
		er = ob_rea_rec(key, j->rec, (D)j->got, j->b + j->got, piece, &asz);
		if ( er < E_OK || asz <= 0 ) break;
		j->got += ( asz < piece ) ? asz : piece;
		if ( !tw_go(w, (INT)( j->got >> 10 ), (INT)( j->size >> 10 )) ) {
			er = E_ABORT;
			break;
		}
	}
	ob_cls_obj(key);
	if ( er < E_OK ) {
		free(j->b);
		j->b = NULL;
		return er;
	}
	j->b[j->got] = 0;
	return E_OK;
}

/*
 * Record rec of u, size bytes, read whole (free it): at once when it is
 * small, else by a task of its own while the window is still drawn and
 * the panel of the work (panel CE_PN_WORK) shows how far it has come.
 * What else the window is told meanwhile waits: the person sees the
 * panel, whose 中止 stops the reading (E_ABORT).
 */
LOCAL INT load_record( CONST TS_UUID *u, INT rec, SZ size, UB **p_b )
{
	static TV_WORK	w;
	LOAD		j;
	T_OBNTM		m;
	SZ		asz = 0;
	ER		er;

	*p_b = NULL;
	if ( size <= LOAD_PIECE ) return ui_rec_all(u, rec, 0, p_b);
	memset(&j, 0, sizeof(j));
	j.u = *u;
	j.rec = rec;
	j.size = size;
	memset(&w, 0, sizeof(w));
	er = tw_start(&w, ce_win.port, load_work, &j);
	if ( er < E_OK ) return (INT)er;
	tw_panel(&w, ce_asker(), CE_PN_WORK);
	for ( ;; ) {
		if ( ob_rea_tmo(ce_win.port, 0, 0, &m, sizeof(m), &asz, TMO_FEVR) < E_OK ) {
			er = tw_wait(&w);
			break;
		}
		if ( tw_event(&w, &m) == TW_ENDED ) {
			er = w.er;
			break;
		}
		if ( m.id == CE_ID_MAIN && m.event == OB_E_REDRAW ) ce_draw();
	}
	DLOG(APP, "codeedit: read %d of %d bytes (%d)\n", (int)j.got, (int)size, (int)er);
	fflush(stdout);
	if ( er < E_OK ) return (INT)er;
	*p_b = j.b;
	return (INT)j.got;
}

/* The size of record rec of u, -1 when it cannot be read */
LOCAL SZ record_size( CONST TS_UUID *u, INT rec )
{
	T_OBREC	r[8];
	INT	cnt = 0, i;
	ID	key = ob_opn_obj(u, OB_OP_ATRRD);
	SZ	size = -1;

	if ( key < E_OK ) return -1;
	if ( ob_lst_rec(key, r, 8, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 8; i++ ) if ( r[i].recno == rec ) size = (SZ)r[i].size;
	}
	ob_cls_obj(key);
	return size;
}

/* Whether the bytes are UTF-8 throughout */
LOCAL BOOL all_utf8( CONST UB *b, SZ n )
{
	SZ	i = 0;
	UW	cp;
	INT	k;

	while ( i < n ) {
		k = decode(b + i, (INT)( ( n - i > 4 ) ? 4 : n - i ), &cp);
		if ( k == 0 ) return FALSE;
		i += k;
	}
	return TRUE;
}

/*
 * The bytes of the record (raw, n bytes) as the lines' UTF-8: themselves
 * for UTF-8, else turned into it (free them when they are not raw).
 * Characters that became 〓 counted in *p_bad.
 */
LOCAL UB *as_utf8( INT enc, UB *raw, SZ n, SZ *p_n, INT *p_bad )
{
	SZ	m;
	UB	*u;

	*p_bad = 0;
	*p_n = n;
	if ( enc == TXC_UTF8 ) return raw;
	m = txc_to_utf8(enc, raw, n, NULL, 0, NULL);
	u = (UB *)malloc((size_t)m + 1);
	if ( u == NULL ) return NULL;
	(void)txc_to_utf8(enc, raw, n, u, m + 1, p_bad);
	*p_n = m;
	return u;
}

LOCAL INT find( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < ce_nfiles; i++ ) {
		if ( memcmp(&ce_files[i].u, u, sizeof(TS_UUID)) == 0 ) return i;
	}
	return -1;
}

EXPORT ER ce_text_open( CONST TS_UUID *u, CONST TS_UUID *parent )
{
	CEFILE	*f;
	T_OBREF	ref;
	INT	i = find(u), len, rec, guess = TXC_UTF8;
	SZ	size;
	BOOL	ro = FALSE;
	ER	er;

	if ( i >= 0 ) {
		ce_text_show(i);
		return E_OK;
	}
	if ( ob_ref_obj(u, &ref) < E_OK ) return E_NOEXS;
	if ( ce_nfiles == files_room ) {
		INT	room = ( files_room > 0 ) ? files_room * 2 : 8;
		CEFILE	*p = (CEFILE *)realloc(ce_files, sizeof(CEFILE) * (size_t)room);

		if ( p == NULL ) return E_NOMEM;
		ce_files = p;
		files_room = room;
	}
	/* the file's bytes are record 1; a file of xmlTAD is its own record 0 */
	rec = ( ref.nrec >= 2 ) ? 1 : 0;
	size = record_size(u, rec);
	if ( size > CE_BIG ) {
		/* too large to be changed: read only, when the person says so */
		UB		*nm = ce_file_name(u);
		CONST char	*l[1] = { (CONST char *)nm };
		INT		a = ce_ask(CE_PN_BIG, l, 1);

		DLOG(APP, "codeedit: asked big %s %d bytes %d\n", (char *)nm, (int)size, a);
		fflush(stdout);
		free(nm);
		if ( a != CE_CP_READONLY ) return E_ABORT;
		ro = TRUE;
	}
	f = &ce_files[ce_nfiles];
	memset(f, 0, sizeof(*f));
	f->u = *u;
	f->enc = TXC_UTF8;
	f->ro = ro;
	f->widest = -1;
	len = load_record(u, rec, ( size >= 0 ) ? size : 0, &f->bytes);
	if ( len < 0 ) return (ER)len;
	f->size = len;
	f->sum = ce_sum(f->bytes, len);
	f->ssize = len;
	if ( !all_utf8(f->bytes, len) ) {
		/*
		 * not UTF-8: Shift_JIS or EUC-JP, as far as one can tell, is said
		 * and left to the person; only when the whole reads in it with no
		 * fault (the guess is the better of the two even when neither
		 * reads, as for a stray byte in ASCII text)
		 */
		INT	d = txc_detect(f->bytes, len), bad = 0;

		if ( d == TXC_SJIS || d == TXC_EUCJP ) {
			(void)txc_to_utf8(d, f->bytes, len, NULL, 0, &bad);
			if ( bad == 0 ) guess = d;
		}
	}
	er = part_lines(f);
	if ( er < E_OK ) {
		free(f->bytes);
		return er;
	}
	ce_edit_init(f);
	f->name = ce_file_name(u);
	if ( parent != NULL ) {
		f->parent = *parent;
		f->has_parent = TRUE;
	}
	ce_nfiles++;
	DLOG(APP, "codeedit: file opened %s lines %d bytes %d%s\n", (char *)f->name, f->n, len, f->ro ? " read only" : "");
	fflush(stdout);
	ce_sync_watch(f);
	ce_sync_also();
	ce_text_show(ce_nfiles - 1);
	if ( guess != TXC_UTF8 ) {
		DLOG(APP, "codeedit: looks like %s\n", txc_name(guess));
		fflush(stdout);
		ce_warn((CONST char *)f->name, ( guess == TXC_SJIS )
			? "シフトJISとして読めます。〈文字コード〉で読み替えられます。"
			: "EUC-JPとして読めます。〈文字コード〉で読み替えられます。");
	}
	return E_OK;
}

/*
 * The record of file i read again and turned into UTF-8 from its
 * encoding: the lines made from it, the steps let go. The caret's line
 * and the first line shown kept, within the lines there are now. The
 * characters that became 〓, or an error.
 */
LOCAL INT read_again( INT i, INT enc )
{
	CEFILE	*f = &ce_files[i];
	T_OBREF	ref;
	UB	*raw = NULL, *b;
	SZ	n;
	INT	len, cy, cx, top, rec, bad = 0;
	ER	er;

	if ( ob_ref_obj(&f->u, &ref) < E_OK ) return E_NOEXS;
	rec = ( ref.nrec >= 2 ) ? 1 : 0;
	len = load_record(&f->u, rec, record_size(&f->u, rec), &raw);
	if ( len < 0 ) return len;
	b = as_utf8(enc, raw, len, &n, &bad);
	if ( b == NULL ) {
		free(raw);
		return E_NOMEM;
	}
	if ( i == ce_cur ) ce_text_ime_end();
	cy = f->cy;
	cx = f->cx;
	top = f->top;
	ce_edit_free(f);
	free(f->line);
	free(f->bytes);
	f->line = NULL;
	f->bytes = b;
	f->size = n;
	f->bom = FALSE;
	f->sel = FALSE;
	f->ubytes = 0;
	f->umerge = FALSE;
	f->enc = enc;
	f->widest = -1;
	er = part_lines(f);
	if ( er < E_OK ) abort();	/* no memory for the table of the lines */
	ce_edit_init(f);
	if ( cy > f->n - 1 ) cy = f->n - 1;
	if ( cx > f->line[cy].len ) cx = f->line[cy].len;
	while ( cx > 0 && cx < f->line[cy].len && ( f->line[cy].s[cx] & 0xC0 ) == 0x80 ) cx--;
	if ( top > f->n - 1 ) top = f->n - 1;
	if ( top < 0 ) top = 0;
	f->cy = f->ay = cy;
	f->cx = f->ax = cx;
	f->top = top;
	/* what its object holds, as it is there: what a notice of a change is compared with */
	f->sum = ce_sum(raw, len);
	f->ssize = len;
	if ( b != raw ) free(raw);
	return bad;
}

EXPORT INT ce_text_recode( INT i, INT enc )
{
	INT	bad;

	if ( i < 0 || i >= ce_nfiles ) return E_PAR;
	bad = read_again(i, enc);
	if ( bad < 0 ) return bad;
	DLOG(APP, "codeedit: recoded %s as %s lines %d geta %d\n", (char *)ce_files[i].name, txc_name(enc),
	       ce_files[i].n, bad);
	fflush(stdout);
	ce_tags();
	if ( i == ce_cur ) ce_draw();
	return bad;
}

EXPORT ER ce_text_reload( INT i )
{
	CEFILE	*f;
	INT	bad;

	if ( i < 0 || i >= ce_nfiles ) return E_PAR;
	f = &ce_files[i];
	bad = read_again(i, f->enc);
	if ( bad < 0 ) return (ER)bad;
	DLOG(APP, "codeedit: reloaded %s lines %d bytes %d caret %d top %d\n", (char *)f->name, f->n, (int)f->ssize,
	       f->cy + 1, f->top + 1);
	fflush(stdout);
	ce_tags();
	if ( i == ce_cur ) ce_draw();
	return E_OK;
}

LOCAL void file_free( CEFILE *f )
{
	ce_edit_free(f);
	free(f->line);
	free(f->bytes);
	free(f->name);
}

EXPORT void ce_text_close( INT i )
{
	if ( i < 0 || i >= ce_nfiles ) return;
	DLOG(APP, "codeedit: file closed %s\n", (char *)ce_files[i].name);
	fflush(stdout);
	ce_sync_unwatch(&ce_files[i]);
	file_free(&ce_files[i]);
	memmove(&ce_files[i], &ce_files[i + 1], sizeof(CEFILE) * (size_t)( ce_nfiles - i - 1 ));
	ce_nfiles--;
	if ( ce_cur >= ce_nfiles ) ce_cur = ce_nfiles - 1;
	ce_sync_also();
	ce_tags();
	ce_draw();
}

EXPORT void ce_text_free( void )
{
	INT	i;

	for ( i = 0; i < ce_nfiles; i++ ) file_free(&ce_files[i]);
	free(ce_files);
	ce_files = NULL;
	ce_nfiles = files_room = 0;
	ce_cur = -1;
}

EXPORT void ce_tags( void )
{
	CONST char	**names;
	INT		named;
	INT		i;

	if ( !ce_has_strip ) return;
	if ( ce_nfiles == 0 ) {
		ui_show(&ce_strip, 1, FALSE);
		return;
	}
	names = (CONST char **)malloc(sizeof(char *) * (size_t)ce_nfiles);
	if ( names == NULL ) return;
	for ( i = 0; i < ce_nfiles; i++ ) {
		CEFILE	*f = &ce_files[i];
		char	*s = NULL;

		f->tagdirty = ce_edit_dirty(f);
		if ( ( f->tagdirty || f->gone ) && ( s = (char *)malloc(strlen((char *)f->name) + 16) ) != NULL ) {
			strcpy(s, (char *)f->name);
			if ( f->gone ) strcat(s, "(削除)");
			if ( f->tagdirty ) strcat(s, "＊");
		}
		names[i] = ( s != NULL ) ? s : (CONST char *)f->name;
	}
	named = (INT)ui_names(&ce_strip, 1, names, ce_nfiles);
	for ( i = 0; i < ce_nfiles; i++ ) {
		if ( names[i] != (CONST char *)ce_files[i].name ) free((void *)names[i]);
	}
	free(names);
	i = named;
	ui_set_value(&ce_strip, 1, ce_cur + 1);
	ui_show(&ce_strip, 1, TRUE);
	{
		/* the tags as the window manager laid them out, in the work area: where the first one is */
		T_OBTAG	tg[OB_TAG_MAX];
		SZ	asz = 0;
		INT	k, key = 0;

		for ( k = 0; k < ce_strip.np; k++ ) if ( ce_strip.p[k].num == 1 ) key = ce_strip.p[k].key;
		if ( key <= 0 || ob_rea_rec(key, OB_WR_TAGS, 0, tg, sizeof(tg), &asz) < E_OK ) asz = 0;
		k = (INT)( ( asz < (SZ)sizeof(tg) ? asz : (SZ)sizeof(tg) ) / (SZ)sizeof(T_OBTAG) );
		DLOG(APP, "codeedit: tags %d (%d) seen %d first at %d\n", ce_nfiles, (int)i, k,
		       ( k > 0 ) ? tg[0].left : -1);
		fflush(stdout);
	}
}

EXPORT void ce_text_show( INT i )
{
	if ( i < 0 || i >= ce_nfiles ) return;
	ce_cur = i;
	ce_tags();
	ce_draw();
}

/* ---------------------------------------------------------------- drawing */

typedef struct {
	UB	buf[RUN_MAX + 1];
	INT	n, x;
} RUN;

LOCAL void run_out( RUN *r, INT y )
{
	if ( r->n == 0 ) return;
	r->buf[r->n] = 0;
	(void)lt_letters(ce_win.gid, r->x, y, r->buf, CE_INK, 0);
	r->n = 0;
}

/*
 * One letter (with what joins it) in its `cols` columns at x: one the
 * face draws wider -- a letter of the East Asian ambiguous width drawn a
 * full em wide in a column of one -- is narrowed to them, so that it does
 * not run into the next; a narrower one stands in their middle. A letter
 * of two columns in a face whose ASCII letters are each a column wide is
 * as wide as its two: it is not measured.
 */
LOCAL void cell_letter( INT x, INT y, CONST UB *s, UW ink, INT cols )
{
	INT	room = cols * cw, gw, xpx = 0;

	gw = ( cols == 2 && mono ) ? room : lt_letters(-1, 0, 0, s, 0, 0);
	if ( gw > room && lt_face() > 0 ) {
		xpx = ( CE_PX * room ) / gw;
		if ( xpx < 1 ) xpx = 1;
		gw = lt_letters(-1, 0, 0, s, 0, xpx);
	}
	if ( gw > 0 && gw < room ) x += ( room - gw ) / 2;
	(void)lt_letters(ce_win.gid, x, y, s, ink, xpx);
}

/* The end of the letter at i (k bytes) with the letters of no column that join it */
LOCAL INT joined_end( CONST CELINE *l, INT i, INT k, INT col, INT most )
{
	INT	j = i + k, kj;

	while ( j < l->len && cols_of(l->s + j, l->len - j, col, &kj) == 0
		&& j + kj - i <= most ) j += kj;
	return j;
}

/* Line l at baseline y, from column `left`, as far as `cols` columns go */
LOCAL void draw_line( CONST CELINE *l, INT y, INT left, INT cols )
{
	static RUN	run;
	INT		i = 0, col = 0, k, w, j, x0 = text_x();
	UB		one[64];
	UW		cp;

	run.n = 0;
	while ( i < l->len && col < left + cols ) {
		w = cols_of(l->s + i, l->len - i, col, &k);
		if ( col + w > left && col >= left ) {
			INT	x = x0 + ( col - left ) * cw;

			if ( decode(l->s + i, l->len - i, &cp) == 0 ) {
				run_out(&run, y);
				snprintf((char *)one, sizeof(one), "%02X", l->s[i]);
				cell_letter(x, y, (CONST UB *)"〔", CE_BADINK, 2);
				(void)lt_letters(ce_win.gid, x + 2 * cw, y, one, CE_BADINK, 0);
				cell_letter(x + 4 * cw, y, (CONST UB *)"〕", CE_BADINK, 2);
			} else if ( cp == '\t' || cp == ' ' ) {
				run_out(&run, y);
			} else if ( cp < 0x20 || cp == 0x7F ) {
				run_out(&run, y);
				one[0] = '^';
				one[1] = (UB)( ( cp == 0x7F ) ? '?' : cp + 0x40 );
				one[2] = 0;
				(void)lt_letters(ce_win.gid, x, y, one, CE_BADINK, 0);
			} else if ( w > 0 ) {
				j = joined_end(l, i, k, col + w, (INT)sizeof(one) - 1);
				if ( j - i > (INT)sizeof(one) - 1 ) {
					/* a sequence longer than the buffer: cut at a letter's start */
					j = i + (INT)sizeof(one) - 1;
					while ( j > i + 1 && ( l->s[j] & 0xC0 ) == 0x80 ) j--;
				}
				if ( cp < 0x80 && k == 1 && mono && j == i + k ) {
					if ( run.n == 0 ) run.x = x;
					run.buf[run.n++] = (UB)cp;
					if ( run.n == RUN_MAX ) run_out(&run, y);
				} else {
					run_out(&run, y);
					memcpy(one, l->s + i, (size_t)( j - i ));
					one[j - i] = 0;
					cell_letter(x, y, one, CE_INK, w);
				}
			}
			/* a letter of no column was drawn with the one it joins */
		} else {
			run_out(&run, y);
		}
		col += w;
		i += k;
	}
	run_out(&run, y);
}

/* ---------------------------------------------------------------- かな漢字変換 */

LOCAL LTIME	ime;
LOCAL BOOL	ime_on = FALSE;
LOCAL BOOL	dragging = FALSE;	/* the pointer was pressed in the text and is held */

/* What the converter commits: typed into the file shown */
LOCAL void put_letters( void *arg, CONST UB *s, INT n )
{
	(void)arg;
	if ( ce_cur < 0 || n <= 0 || ce_files[ce_cur].ro ) return;
	ce_edit_type(&ce_files[ce_cur], s, n);
	ce_text_changed(&ce_files[ce_cur]);
}

LOCAL LTIME *the_ime( void )
{
	if ( !ime_on ) {
		lt_ime_init(&ime, put_letters, NULL);
		ime_on = TRUE;
	}
	return &ime;
}

EXPORT void ce_text_pick( INT row )
{
	lt_ime_pick(the_ime(), row);
	ce_draw();
}

EXPORT void ce_text_commit( void )
{
	if ( ime_on && lt_ime_busy(&ime) ) lt_ime_commit(&ime);
}

EXPORT void ce_text_ime_end( void )
{
	if ( ime_on ) lt_ime_end(&ime);
	ime_on = FALSE;
}

/* ---------------------------------------------------------------- drawing the text */

/* Behind line i the part of the selection on it */
LOCAL void draw_sel( CEFILE *f, INT i, INT y, INT cols )
{
	T_DPRECT	r;
	INT		y0, x0, y1, x1, c0, c1;

	if ( !ce_sel_range(f, &y0, &x0, &y1, &x1) || i < y0 || i > y1 ) return;
	c0 = ( i == y0 ) ? col_at(&f->line[i], x0) : 0;
	c1 = col_at(&f->line[i], ( i == y1 ) ? x1 : f->line[i].len);
	if ( i < y1 ) c1++;			/* the line's end is taken too */
	c0 -= f->left;
	c1 -= f->left;
	if ( c0 < 0 ) c0 = 0;
	if ( c1 > cols + 1 ) c1 = cols + 1;
	if ( c1 <= c0 ) return;
	r.left = text_x() + c0 * cw;
	r.right = text_x() + c1 * cw;
	r.top = y;
	r.bottom = y + CE_LH;
	(void)dp_fill_rect(ce_win.gid, &r, CE_SELECT);
}

EXPORT void ce_text_draw( void )
{
	T_DPRECT	r;
	CEFILE		*f;
	INT		rows = ce_text_rows(), cols = ce_text_cols(), y0 = strip_h(), i, y;
	UB		num[16];

	measure();
	r.left = ce_tree_w + 1;
	r.right = ce_win.w;
	r.top = y0;
	r.bottom = ce_win.h;
	(void)dp_fill_rect(ce_win.gid, &r, CE_GROUND);
	if ( ce_cur < 0 ) return;
	f = &ce_files[ce_cur];
	if ( ce_lineno ) {
		r.right = text_x() - 4;
		(void)dp_fill_rect(ce_win.gid, &r, CE_GUTTER);
	}
	for ( i = f->top; i < f->n && i < f->top + rows + 1; i++ ) {
		y = y0 + ( i - f->top ) * CE_LH;
		if ( ce_lineno ) {
			INT	nw;

			snprintf((char *)num, sizeof(num), "%d", i + 1);
			nw = lt_letters(-1, 0, 0, num, 0, 0);
			(void)lt_letters(ce_win.gid, text_x() - 8 - nw, y + CE_PX, num, CE_NUMINK, 0);
		}
		draw_sel(f, i, y, cols);
		draw_line(&f->line[i], y + CE_PX, f->left, cols);
	}
	/* the caret, and what is being converted at it */
	if ( f->cy >= f->top && f->cy < f->top + rows ) {
		INT	c = col_at(&f->line[f->cy], f->cx) - f->left;

		if ( c >= 0 && c <= cols ) {
			r.left = text_x() + c * cw;
			r.right = r.left + 2;
			r.top = y0 + ( f->cy - f->top ) * CE_LH + 1;
			r.bottom = r.top + CE_LH - 2;
			(void)dp_fill_rect(ce_win.gid, &r, CE_CARET);
			if ( ime_on && lt_ime_busy(&ime) ) {
				LTWIN	w;

				memset(&w, 0, sizeof(w));
				w.win = ce_win.win;
				w.ch = ce_win.ch;
				w.kw = ce_win.kw;
				w.port = ce_win.port;
				w.gid = ce_win.gid;
				lt_ime_draw(&ime, &w, r.left, r.top - 1);
			}
		}
	}
}

/* ---------------------------------------------------------------- the caret and the view */

/* The view moved so that the caret is in it */
LOCAL void follow( CEFILE *f )
{
	INT	rows = ce_text_rows(), cols = ce_text_cols(), c;

	if ( f->cy < f->top ) f->top = f->cy;
	if ( f->cy >= f->top + rows ) f->top = f->cy - rows + 1;
	c = col_at(&f->line[f->cy], f->cx);
	if ( c < f->left ) f->left = c;
	if ( c >= f->left + cols ) f->left = c - cols + 1;
}

EXPORT void ce_text_follow( CEFILE *f )
{
	follow(f);
}

EXPORT void ce_text_changed( CEFILE *f )
{
	if ( f->top > f->n - 1 ) f->top = f->n - 1;
	follow(f);
	if ( f->tagdirty != ce_edit_dirty(f) ) ce_tags();
	ce_draw();
}

/* The byte after the letter at `at`, or before it */
EXPORT INT ce_text_step( CONST CELINE *l, INT at, BOOL on )
{
	INT	k, i, col;

	if ( on ) {
		if ( at >= l->len ) return at;
		(void)cols_of(l->s + at, l->len - at, 0, &k);
		return at + ( ( k > 0 ) ? k : 1 );
	}
	if ( at <= 0 ) return 0;
	/* the start of the letter before, an emoji sequence whole, found from the line's start */
	for ( i = 0, col = 0; i < at; ) {
		col += cols_of(l->s + i, l->len - i, col, &k);
		if ( k <= 0 ) k = 1;
		if ( i + k >= at ) return i;
		i += k;
	}
	return at - 1;
}

/* A key that moves the caret: TRUE when it was one */
LOCAL BOOL move_key( CEFILE *f, CONST T_OBNTM *m )
{
	INT	rows = ce_text_rows(), col = col_at(&f->line[f->cy], f->cx);
	BOOL	ctrl = (BOOL)CE_CTRL(m);

	switch ( m->code ) {
	case KEY_UP: case KEY_DOWN: case KEY_LEFT: case KEY_RIGHT:
	case KEY_HOME: case KEY_END: case KEY_PGUP: case KEY_PGDN:
		break;
	default:
		return FALSE;
	}
	/* with Shift the selection runs on from where the caret was; without, it goes */
	if ( CE_SHIFT(m) ) {
		if ( !f->sel ) {
			f->ay = f->cy;
			f->ax = f->cx;
			f->sel = TRUE;
		}
	} else {
		f->sel = FALSE;
	}
	ce_edit_break(f);
	switch ( m->code ) {
	case KEY_UP:
		if ( f->cy > 0 ) f->cy--;
		f->cx = byte_at(&f->line[f->cy], col);
		break;
	case KEY_DOWN:
		if ( f->cy < f->n - 1 ) f->cy++;
		f->cx = byte_at(&f->line[f->cy], col);
		break;
	case KEY_LEFT:
		if ( f->cx > 0 ) {
			f->cx = ce_text_step(&f->line[f->cy], f->cx, FALSE);
		} else if ( f->cy > 0 ) {
			f->cy--;
			f->cx = f->line[f->cy].len;
		}
		break;
	case KEY_RIGHT:
		if ( f->cx < f->line[f->cy].len ) {
			f->cx = ce_text_step(&f->line[f->cy], f->cx, TRUE);
		} else if ( f->cy < f->n - 1 ) {
			f->cy++;
			f->cx = 0;
		}
		break;
	case KEY_HOME:
		if ( ctrl ) f->cy = 0;
		f->cx = 0;
		break;
	case KEY_END:
		if ( ctrl ) f->cy = f->n - 1;
		f->cx = f->line[f->cy].len;
		break;
	case KEY_PGUP:
		f->cy = ( f->cy > rows ) ? f->cy - rows : 0;
		f->top = ( f->top > rows ) ? f->top - rows : 0;
		f->cx = byte_at(&f->line[f->cy], col);
		break;
	case KEY_PGDN:
		f->cy = ( f->cy + rows < f->n ) ? f->cy + rows : f->n - 1;
		f->top = ( f->top + rows < f->n ) ? f->top + rows : f->top;
		f->cx = byte_at(&f->line[f->cy], col);
		break;
	}
	return TRUE;
}

EXPORT void ce_text_key( CONST T_OBNTM *m )
{
	CEFILE	*f;
	UB	c;

	if ( ce_cur < 0 ) return;
	f = &ce_files[ce_cur];
	/* what is being converted takes the keys first */
	if ( ime_on && lt_ime_busy(&ime) && lt_ime_key(&ime, m->code, m->mods, m->imode) ) {
		ce_draw();
		return;
	}
	if ( move_key(f, m) ) {
		follow(f);
		ce_draw();
		return;
	}
	if ( f->ro ) {
		if ( m->code == KEY_ESC ) {
			f->sel = FALSE;
			ce_draw();
		}
		return;			/* a file read only takes no letters */
	}
	switch ( m->code ) {
	case KEY_ENTER:
	case KEY_KPENTER:
		ce_edit_enter(f);
		break;
	case KEY_BS:
		ce_edit_erase(f, FALSE);
		break;
	case KEY_DEL:
		ce_edit_erase(f, TRUE);
		break;
	case KEY_TAB:
		if ( ce_tab_blanks ) {
			/* blanks as far as the next stop of the tab's width */
			UB	sp[8] = { ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ' };
			INT	c = col_at(&f->line[f->cy], f->cx);

			ce_edit_type(f, sp, ce_tab - c % ce_tab);
		} else {
			ce_edit_type(f, (CONST UB *)"\t", 1);
		}
		break;
	case KEY_ESC:
		f->sel = FALSE;
		break;
	default:
		if ( CE_CTRL(m) || CE_ALT(m) ) return;
		if ( lt_ime_key(the_ime(), m->code, m->mods, m->imode) ) {
			ce_draw();		/* its letters come through put_letters */
			return;
		}
		c = wm_key_char(m->code, m->mods);
		if ( c < 0x20 || c >= 0x7F ) return;
		ce_edit_type(f, &c, 1);
		break;
	}
	ce_text_changed(f);
}

/* The line and byte under the pointer, the view moved on when it is above or below the text */
LOCAL void point_at( CEFILE *f, CONST T_OBNTM *m, INT *p_y, INT *p_x )
{
	INT	row, col;

	measure();
	if ( m->y < strip_h() ) {
		row = f->top - 1;
	} else {
		row = f->top + ( m->y - strip_h() ) / CE_LH;
	}
	if ( row >= f->n ) row = f->n - 1;
	if ( row < 0 ) row = 0;
	col = f->left + ( m->x - text_x() + cw / 2 ) / cw;
	if ( col < 0 ) col = 0;
	*p_y = row;
	*p_x = byte_at(&f->line[row], col);
}

EXPORT void ce_text_press( CONST T_OBNTM *m )
{
	CEFILE	*f;

	if ( ce_cur < 0 || m->y < strip_h() ) return;
	f = &ce_files[ce_cur];
	ce_text_commit();
	ce_edit_break(f);
	/* with Shift the selection runs from where the caret was to here */
	if ( !CE_SHIFT(m) || !f->sel ) {
		if ( CE_SHIFT(m) ) {
			f->ay = f->cy;
			f->ax = f->cx;
		}
		f->sel = TRUE;
	}
	point_at(f, m, &f->cy, &f->cx);
	if ( !CE_SHIFT(m) ) {
		f->ay = f->cy;
		f->ax = f->cx;
	}
	dragging = TRUE;
	ce_draw();
}

EXPORT void ce_text_drag( CONST T_OBNTM *m )
{
	CEFILE	*f;
	INT	y, x;

	if ( !dragging || ce_cur < 0 ) return;
	f = &ce_files[ce_cur];
	point_at(f, m, &y, &x);
	if ( y == f->cy && x == f->cx ) return;
	f->cy = y;
	f->cx = x;
	follow(f);
	ce_draw();
}

EXPORT void ce_text_release( void )
{
	if ( dragging && ce_cur >= 0 ) {
		CEFILE	*f = &ce_files[ce_cur];
		INT	y0, x0, y1, x1;

		if ( ce_sel_range(f, &y0, &x0, &y1, &x1) ) {
			DLOG(APP, "codeedit: selected %d.%d-%d.%d\n", y0 + 1, x0, y1 + 1, x1);
			fflush(stdout);
		}
	}
	dragging = FALSE;
}

EXPORT void ce_text_scroll( INT bar, INT to )
{
	CEFILE	*f;

	if ( ce_cur < 0 || to < 0 ) return;
	f = &ce_files[ce_cur];
	if ( bar == OB_BAR_R ) {
		f->top = ( to < f->n ) ? to : f->n - 1;
	} else if ( bar == OB_BAR_B ) {
		f->left = to;
	}
	ce_draw();
}

EXPORT void ce_text_wheel( INT dz )
{
	CEFILE	*f;

	if ( ce_cur < 0 ) return;
	f = &ce_files[ce_cur];
	f->top -= dz * 3;
	if ( f->top > f->n - 1 ) f->top = f->n - 1;
	if ( f->top < 0 ) f->top = 0;
	ce_draw();
}
