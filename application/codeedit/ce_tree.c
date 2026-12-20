/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_tree.c
 *	コード編集: the links of the place, down the left (design 11.36)
 *
 *	The links of the place are listed one row each, a closed link (the
 *	icon and the name), and under a box that is open the links of that
 *	box, further in. Only links are followed, as the cabinet follows
 *	them; no path is made. A box is an object with links of its own; a
 *	file is one taken in from outside ("tessronos.file" in its metadata).
 *	The links are drawn by the system from a figure made of them, so
 *	they look as links look everywhere.
 *
 *	A press takes a row; a second press on it opens it: a box opens
 *	below (or closes), a file opens in a tag, anything else is opened by
 *	the desktop as a double press opens it there. The keys do the same:
 *	up and down take the next row, right opens a box, left closes it,
 *	Enter opens what is taken.
 */

#include "ce.h"
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define TREE_DEPTH_MAX	16		/* boxes opened within boxes, as deep as is shown */
#define NAME_PAD	35		/* a closed link's width past its name: the icon and the frame */
#define LINK_H		19

#define KEY_ENTER	0x28
#define KEY_RIGHT	0x4F
#define KEY_LEFT	0x50
#define KEY_DOWN	0x51
#define KEY_UP		0x52

EXPORT CEROW	*ce_rows = NULL;
EXPORT INT	ce_nrows = 0;
EXPORT INT	ce_tree_top = 0;
EXPORT INT	ce_tree_sel = -1;

LOCAL INT	rows_room = 0;
LOCAL TS_UUID	*opened = NULL;		/* the boxes open */
LOCAL INT	nopened = 0, opened_room = 0;

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( memcmp(a, b, sizeof(TS_UUID)) == 0 );
}

LOCAL INT open_at( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nopened; i++ ) if ( same(&opened[i], u) ) return i;
	return -1;
}

LOCAL void set_open( CONST TS_UUID *u, BOOL on )
{
	INT	i = open_at(u);

	if ( on && i < 0 ) {
		if ( nopened == opened_room ) {
			INT	room = ( opened_room > 0 ) ? opened_room * 2 : 16;
			TS_UUID	*p = (TS_UUID *)realloc(opened, sizeof(TS_UUID) * (size_t)room);

			if ( p == NULL ) return;
			opened = p;
			opened_room = room;
		}
		opened[nopened++] = *u;
	} else if ( !on && i >= 0 ) {
		opened[i] = opened[--nopened];
	}
}

LOCAL BOOL is_file( CONST TS_UUID *u )
{
	SZ	asz = 0;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);
	BOOL	yes;

	if ( k <= 0 ) return FALSE;
	yes = (BOOL)( ob_get_atv(k, (CONST UB *)"tessronos.file", NULL, 0, &asz) >= E_OK );
	ob_cls_obj(k);
	return yes;
}

LOCAL CEROW *add_row( CONST TS_UUID *u, INT depth )
{
	CEROW	*r;

	if ( ce_nrows == rows_room ) {
		INT	room = ( rows_room > 0 ) ? rows_room * 2 : 64;
		CEROW	*p = (CEROW *)realloc(ce_rows, sizeof(CEROW) * (size_t)room);

		if ( p == NULL ) return NULL;
		ce_rows = p;
		rows_room = room;
	}
	r = &ce_rows[ce_nrows++];
	memset(r, 0, sizeof(*r));
	r->u = *u;
	r->depth = depth;
	r->name = ce_name(u);
	return r;
}

/* The links of box, depth levels in, and under each box open its own; up[] the boxes it is in */
LOCAL void walk( CONST TS_UUID *box, INT depth, TS_UUID *up )
{
	TS_UUID	*ids = NULL, *sub = NULL;
	INT	n = ui_lst_lnk(box, &ids), i, k, ns;
	CEROW	*r;
	BOOL	loop;

	up[depth] = *box;
	for ( i = 0; i < n; i++ ) {
		r = add_row(&ids[i], depth);
		if ( r == NULL ) break;
		r->file = is_file(&ids[i]);
		if ( r->file ) continue;
		ns = ui_lst_lnk(&ids[i], &sub);
		free(sub);
		sub = NULL;
		r->box = (BOOL)( ns > 0 );
		if ( !r->box || open_at(&ids[i]) < 0 || depth + 1 >= TREE_DEPTH_MAX ) continue;
		/* a box that holds a link to one it is in is shown open once, not again inside itself */
		for ( loop = FALSE, k = 0; k <= depth; k++ ) if ( same(&up[k], &ids[i]) ) loop = TRUE;
		if ( loop ) continue;
		r->open = TRUE;
		walk(&ids[i], depth + 1, up);
	}
	free(ids);
}

LOCAL void rows_free( void )
{
	INT	i;

	for ( i = 0; i < ce_nrows; i++ ) free(ce_rows[i].name);
	ce_nrows = 0;
}

EXPORT ER ce_tree_load( void )
{
	TS_UUID	up[TREE_DEPTH_MAX + 1], was;
	BOOL	had = (BOOL)( ce_tree_sel >= 0 && ce_tree_sel < ce_nrows );
	INT	i;

	if ( had ) was = ce_rows[ce_tree_sel].u;
	rows_free();
	walk(&ce_place, 0, up);
	ce_tree_sel = -1;
	for ( i = 0; had && i < ce_nrows; i++ ) {
		if ( same(&ce_rows[i].u, &was) ) {
			ce_tree_sel = i;
			break;
		}
	}
	if ( ce_tree_top > ce_nrows - 1 ) ce_tree_top = ( ce_nrows > 0 ) ? ce_nrows - 1 : 0;
	return E_OK;
}

EXPORT void ce_tree_free( void )
{
	rows_free();
	free(ce_rows);
	ce_rows = NULL;
	rows_room = 0;
	free(opened);
	opened = NULL;
	nopened = opened_room = 0;
}

EXPORT INT ce_tree_shown( void )
{
	INT	n = ce_win.h / CE_ROW;

	return ( n > 0 ) ? n : 1;
}

EXPORT INT ce_tree_at( INT y )
{
	INT	i = ce_tree_top + ( y - 4 ) / CE_ROW;

	if ( y < 4 || i < 0 || i >= ce_nrows ) return -1;
	return i;
}

/* ---------------------------------------------------------------- drawing */

/* A piece of the figure, put at the end of what is made; FALSE when the memory ran out */
LOCAL BOOL put( char **p_buf, SZ *p_len, SZ *p_room, CONST char *s )
{
	SZ	n = (SZ)strlen(s);

	if ( *p_len + n + 1 > *p_room ) {
		SZ	room = ( *p_room > 0 ) ? *p_room * 2 : 4096;
		char	*b;

		while ( room < *p_len + n + 1 ) room *= 2;
		b = (char *)realloc(*p_buf, (size_t)room);
		if ( b == NULL ) return FALSE;
		*p_buf = b;
		*p_room = room;
	}
	memcpy(*p_buf + *p_len, s, (size_t)n + 1);
	*p_len += n;
	return TRUE;
}

EXPORT void ce_tree_draw( void )
{
	T_DPRECT	clip;
	char		*buf = NULL, el[512], us[40];
	SZ		len = 0, room = 0;
	INT		i, y, x, w, shown = ce_tree_shown();
	BOOL		ok;

	clip.left = 0;
	clip.top = 0;
	clip.right = ce_tree_w;
	clip.bottom = ce_win.h;
	(void)dp_fill_rect(ce_win.gid, &clip, CE_GROUND);
	ok = put(&buf, &len, &room, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<figure>\n");
	for ( i = ce_tree_top; ok && i < ce_nrows && i < ce_tree_top + shown + 1; i++ ) {
		CEROW	*r = &ce_rows[i];
		BOOL	taken = (BOOL)( i == ce_tree_sel );

		(void)ts_uuid_to_str(&r->u, us, sizeof(us));
		x = 6 + r->depth * CE_INDENT;
		y = 4 + ( i - ce_tree_top ) * CE_ROW;
		w = dp_text_width(r->name, CE_PX) + NAME_PAD;
		/* the row taken is shown turned over, as a link that is taken */
		snprintf(el, sizeof(el), "<link id=\"%s_0.xtad\" vobjid=\"%s\" vobjleft=\"%d\" vobjtop=\"%d\" vobjright=\"%d\" "
			 "vobjbottom=\"%d\" height=\"%d\" chsz=\"%d\" frcol=\"#000000\" chcol=\"%s\" tbcol=\"%s\" "
			 "bgcol=\"#ffffff\" pictdisp=\"true\" namedisp=\"true\" framedisp=\"true\"/>\n",
			 us, us, x, y, x + w, y + LINK_H, LINK_H, CE_PX,
			 taken ? "#ffffff" : "#000000", taken ? "#000000" : "#ffffff");
		ok = put(&buf, &len, &room, el);
	}
	if ( ok ) ok = put(&buf, &len, &room, "</figure>\n</tad>\n");
	if ( ok ) (void)dp_draw_tad(ce_win.gid, &clip, 0, 0, (CONST UB *)buf, len);
	free(buf);
}

/* ---------------------------------------------------------------- what is done to it */

/* The row taken scrolled into view */
LOCAL void keep_in_view( void )
{
	INT	shown = ce_tree_shown();

	if ( ce_tree_sel < 0 ) return;
	if ( ce_tree_sel < ce_tree_top ) ce_tree_top = ce_tree_sel;
	if ( ce_tree_sel >= ce_tree_top + shown ) ce_tree_top = ce_tree_sel - shown + 1;
}

LOCAL void open_box( INT i, BOOL on )
{
	char	us[40];

	if ( i < 0 || i >= ce_nrows || !ce_rows[i].box || ce_rows[i].open == on ) return;
	set_open(&ce_rows[i].u, on);
	(void)ts_uuid_to_str(&ce_rows[i].u, us, sizeof(us));
	(void)ce_tree_load();
	DLOG(APP, "codeedit: box %s %s rows %d\n", on ? "opened" : "closed", us, ce_nrows);
	fflush(stdout);
}

/* The box row i's link is in: the row above it one level out, the place for the first level */
LOCAL CONST TS_UUID *box_of( INT i )
{
	INT	k;

	for ( k = i - 1; k >= 0; k-- ) {
		if ( ce_rows[k].depth == ce_rows[i].depth - 1 ) return &ce_rows[k].u;
	}
	return &ce_place;
}

/* What a row stands for, opened: a box below, a file in a tag, the rest by the desktop */
LOCAL void open_row( INT i )
{
	CEROW	*r;

	if ( i < 0 || i >= ce_nrows ) return;
	r = &ce_rows[i];
	if ( !r->box && !r->file ) {
		/* links put in since the rows were made (a file the shell wrote there): a box now */
		TS_UUID	*ids = NULL;

		r->box = (BOOL)( ui_lst_lnk(&r->u, &ids) > 0 );
		free(ids);
	}
	if ( r->box ) {
		open_box(i, !r->open);
	} else if ( r->file ) {
		(void)ce_text_open(&r->u, box_of(i));
	} else {
		ce_open_with_desktop(&r->u);
		DLOG(APP, "codeedit: asked the desktop to open %s\n", (char *)r->name);
		fflush(stdout);
	}
}

EXPORT void ce_tree_press( CONST T_OBNTM *m )
{
	INT	i = ce_tree_at(m->y);

	if ( i >= 0 && i == ce_tree_sel && ce_twice(m) ) {
		open_row(i);
	} else {
		ce_tree_sel = i;
	}
	ce_draw();
}

EXPORT void ce_tree_key( UINT code )
{
	switch ( code ) {
	case KEY_UP:
		if ( ce_tree_sel > 0 ) ce_tree_sel--;
		break;
	case KEY_DOWN:
		if ( ce_tree_sel < ce_nrows - 1 ) ce_tree_sel++;
		break;
	case KEY_RIGHT:
		open_box(ce_tree_sel, TRUE);
		break;
	case KEY_LEFT:
		open_box(ce_tree_sel, FALSE);
		break;
	case KEY_ENTER:
		open_row(ce_tree_sel);
		break;
	default:
		return;
	}
	keep_in_view();
	ce_draw();
}
