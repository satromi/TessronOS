/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	route_doc.c
 *	お回し: links put in and taken out of the records 0 of other objects
 *
 *	The steps move and link put a link to the paper in a box and take
 *	the one there was out of another; a paper that is a text or a figure
 *	carries a link to its route (回覧票) whose shown name says the step
 *	it waits at.
 *
 *	An object a window shows is the window's program's to change: it is
 *	asked on the queue of the window's content (design 10.11.3), which
 *	does it as the program's own operation on its link -- put in at the
 *	end, taken out, named -- so that what the window saves afterwards
 *	holds it, and the person can take it back with 取消. An object no
 *	window shows is opened alone (OB_O_EXCL), its record 0 changed as
 *	xmlTAD text, the rest of it left byte for byte, and replaced whole
 *	(ob_rpl_rec); the volume counts the links again as the key is
 *	closed.
 */

#include <ts/tacl.h>
#include <ts/shc.h>
#include "route_int.h"

#define ASK_TMO		10000		/* ms an answer of the window's program is waited for */

#define CARD_W		200
#define CARD_H		19

/* Record 0 of the object, whole: its length, the text in *p_b (free it) */
LOCAL INT rec0( ID key, UB **p_b )
{
	INT	cap = 0, n = ui_key_all(key, 0, 0, p_b, &cap);

	if ( n < 0 ) *p_b = NULL;
	return n;
}

/* The id of the program that opens obj by default (its applist's defaultOpen, else its first entry); "" none */
EXPORT void rt_default_app( CONST TS_UUID *obj, char *first, INT max )
{
	T_JSON	root, al, it;
	UB	*meta = NULL;
	INT	len;
	ID	key = ob_opn_obj(obj, OB_OP_ATRRD);

	first[0] = 0;
	if ( key <= 0 ) return;
	len = ob_atr_read(key, 0, &meta);
	ob_cls_obj(key);
	if ( len > 0 && js_parse(meta, len, &root) >= E_OK && js_get(&root, "applist", &al) >= E_OK
	  && js_type(&al) == JS_OBJECT ) {
		CONST UB	*p;
		char		id[64];
		INT		k;

		/* the members' names walked: js_next gives the values, the name stands before each */
		it.s = NULL;
		while ( js_next(&al, &it) ) {
			p = it.s;
			while ( p > al.s && *p != ':' ) p--;
			while ( p > al.s && *p != '"' ) p--;
			k = 0;
			if ( p > al.s ) {
				CONST UB	*q = p - 1;

				while ( q > al.s && *q != '"' ) q--;
				for ( q++; q < p && k < (INT)sizeof(id) - 1; q++ ) id[k++] = (char)*q;
			}
			id[k] = 0;
			if ( first[0] == 0 ) snprintf(first, (size_t)max, "%s", id);
			if ( js_get_bool(&it, "defaultOpen", FALSE) ) {
				snprintf(first, (size_t)max, "%s", id);
				break;
			}
		}
	}
	free(meta);
}

/* Whether the paper is a text or a figure: what opens it by default */
EXPORT BOOL rt_doc_is_paper( CONST TS_UUID *doc )
{
	char	first[64];

	rt_default_app(doc, first, sizeof(first));
	return (BOOL)( strcmp(first, "basic-text-editor") == 0 || strcmp(first, "basic-figure-editor") == 0 );
}

/* Where a new link goes in a figure: under the lowest link there is */
LOCAL INT lowest( CONST char *b )
{
	CONST char	*p = b;
	INT		low = 0, v;

	while ( ( p = strstr(p, "vobjbottom=\"") ) != NULL ) {
		p += 12;
		v = atoi(p);
		if ( v > low ) low = v;
	}
	return low;
}

/* A link to target as xmlTAD: a <link> of a figure under top, or a paragraph holding it alone */
LOCAL void link_text( RTBUF *o, CONST TS_UUID *target, CONST TS_UUID *vobjid, CONST char *name, BOOL fig, INT top )
{
	char	tid[40], vid[40];

	rt_uuid_text(target, tid);
	rt_uuid_text(vobjid, vid);
	rt_buf_str(o, fig ? "<link" : "<p><link");
	rt_buf_fmt(o, " id=\"%s_0.xtad\" vobjid=\"%s\"", tid, vid);
	if ( name != NULL ) {
		rt_buf_str(o, " name=\"");
		rt_buf_xml(o, name);
		rt_buf_str(o, "\"");
	}
	if ( fig ) {
		rt_buf_fmt(o, " vobjleft=\"8\" vobjtop=\"%d\" vobjright=\"%d\" vobjbottom=\"%d\" height=\"%d\"",
			   top, 8 + CARD_W, top + CARD_H, CARD_H);
	} else {
		rt_buf_fmt(o, " width=\"%d\" heightpx=\"%d\"", CARD_W, CARD_H);
	}
	rt_buf_str(o, " chsz=\"14\" frcol=\"#000000\" chcol=\"#000000\" tbcol=\"#ffffff\" bgcol=\"#ffffff\""
		      " pictdisp=\"true\" namedisp=\"true\" framedisp=\"true\"/>");
	rt_buf_str(o, fig ? "\n" : "</p>\n");
}

/* A link to target added at the end of the body of record 0, with name when given */
EXPORT ER rt_put_link( ID key, CONST TS_UUID *target, CONST char *name, TS_UUID *p_vobjid )
{
	UB	*b = NULL;
	RTBUF	o;
	CONST char *at;
	BOOL	fig;
	ER	er;

	(void)rec0(key, &b);
	if ( b == NULL ) return E_NOEXS;
	fig = (BOOL)( strstr((CONST char *)b, "</figure>") != NULL );
	at = strstr((CONST char *)b, fig ? "</figure>" : "</document>");
	if ( at == NULL ) {
		free(b);
		return E_PAR;
	}
	if ( ts_gen_uuid(p_vobjid) < E_OK ) {
		free(b);
		return E_SYS;
	}
	memset(&o, 0, sizeof(o));
	rt_buf_add(&o, (CONST char *)b, (INT)( at - (CONST char *)b ));
	link_text(&o, target, p_vobjid, name, fig, lowest((CONST char *)b) + 8);
	rt_buf_str(&o, at);
	free(b);
	er = o.bad ? E_NOMEM : ob_rpl_rec(key, 0, o.s, (SZ)o.n);
	rt_buf_free(&o);
	return er;
}

/* The start of the tag of the link from p on whose attribute name is value, NULL none */
LOCAL CONST char *find_tag( CONST char *b, CONST char *name, CONST char *value, BOOL prefix,
			    CONST char **p_end )
{
	CONST char	*p = b, *e, *a;
	char		pat[64];
	INT		pl;

	snprintf(pat, sizeof(pat), " %s=\"", name);
	pl = (INT)strlen(pat);
	while ( ( p = strstr(p, "<link") ) != NULL ) {
		e = strchr(p, '>');
		if ( e == NULL ) return NULL;
		for ( a = p; a < e; a++ ) {
			if ( memcmp(a, pat, (size_t)pl) != 0 ) continue;
			a += pl;
			if ( prefix ) {
				/* "uuid", "uuid_0.xtad" or "volume/uuid...": the UUID anywhere in the value */
				CONST char	*q = strchr(a, '"'), *hit = strstr(a, value);

				if ( q != NULL && hit != NULL && hit < q ) {
					*p_end = e + 1;
					return p;
				}
			} else if ( strncmp(a, value, strlen(value)) == 0 && a[strlen(value)] == '"' ) {
				*p_end = e + 1;
				return p;
			}
			break;
		}
		p = e;
	}
	return NULL;
}

/* Every link to target taken out of record 0, with the paragraph a link alone stood in */
LOCAL ER take_links( ID key, CONST TS_UUID *target, INT *p_n )
{
	UB	*b = NULL;
	RTBUF	o;
	CONST char *p, *s, *e;
	char	tid[40];
	ER	er = E_OK;

	*p_n = 0;
	(void)rec0(key, &b);
	if ( b == NULL ) return E_NOEXS;
	rt_uuid_text(target, tid);
	memset(&o, 0, sizeof(o));
	p = (CONST char *)b;
	while ( ( s = find_tag(p, "id", tid, TRUE, &e) ) != NULL ) {
		/* <p><link .../></p> goes whole */
		if ( s - p >= 3 && memcmp(s - 3, "<p>", 3) == 0 && strncmp(e, "</p>", 4) == 0 ) {
			s -= 3;
			e += 4;
			if ( *e == '\n' ) e++;
		}
		rt_buf_add(&o, p, (INT)( s - p ));
		p = e;
		(*p_n)++;
	}
	rt_buf_str(&o, p);
	if ( *p_n > 0 ) er = o.bad ? E_NOMEM : ob_rpl_rec(key, 0, o.s, (SZ)o.n);
	rt_buf_free(&o);
	free(b);
	return er;
}

/* The link vobjid of record 0 shown with name */
LOCAL ER name_link( ID key, CONST char *vobjid, CONST char *name )
{
	UB	*b = NULL;
	RTBUF	o;
	CONST char *s, *e, *a, *q;
	ER	er;

	(void)rec0(key, &b);
	if ( b == NULL ) return E_NOEXS;
	s = find_tag((CONST char *)b, "vobjid", vobjid, FALSE, &e);
	if ( s == NULL ) {
		free(b);
		return E_NOEXS;
	}
	memset(&o, 0, sizeof(o));
	a = strstr(s, " name=\"");
	if ( a != NULL && a < e ) {
		q = strchr(a + 7, '"');
		rt_buf_add(&o, (CONST char *)b, (INT)( a - (CONST char *)b ));
		rt_buf_str(&o, " name=\"");
		rt_buf_xml(&o, name);
		rt_buf_str(&o, q);
	} else {
		rt_buf_add(&o, (CONST char *)b, (INT)( s + 5 - (CONST char *)b ));
		rt_buf_str(&o, " name=\"");
		rt_buf_xml(&o, name);
		rt_buf_str(&o, "\"");
		rt_buf_str(&o, s + 5);
	}
	free(b);
	er = o.bad ? E_NOMEM : ob_rpl_rec(key, 0, o.s, (SZ)o.n);
	rt_buf_free(&o);
	return er;
}

/* An object no window shows, opened alone to be written: E_BUSY while another holds it */
LOCAL ID open_alone( CONST TS_UUID *u )
{
	ID	key;
	INT	i;

	for ( i = 0; ; i++ ) {
		key = ob_opn_obj(u, OB_OP_R | OB_OP_WRITE | OB_O_EXCL);
		if ( key != E_BUSY || i >= 100 ) break;
		tk_dly_tsk(10);
	}
	return ( key == 0 ) ? E_SYS : key;
}

/* ---------------------------------------------------------------- through a window's queue */

typedef struct {
	T_SHCRD	*rd;
	T_SHCRQ	*q;
	BOOL	fig;
} SHOWN;

/* The content of a window that shows obj, opened with its queue to ask: FALSE when no window shows it */
LOCAL BOOL shown_open( CONST TS_UUID *obj, SHOWN *w )
{
	TS_UUID	*list = NULL;
	INT	n = tl_win_showing(obj, &list), i;

	memset(w, 0, sizeof(*w));
	for ( i = 0; i < n; i++ ) {
		if ( shc_open(&list[i], &w->rd) < E_OK ) continue;
		if ( shc_snap(w->rd) >= E_OK && shc_req_open(w->rd, &w->q) >= E_OK ) {
			w->fig = (BOOL)( shc_head(w->rd)->kind == SHC_C_FIG );
			break;
		}
		shc_close(w->rd);
		w->rd = NULL;
	}
	free(list);
	return (BOOL)( w->q != NULL );
}

LOCAL void shown_close( SHOWN *w )
{
	if ( w->q != NULL ) shc_req_close(w->q);
	if ( w->rd != NULL ) shc_close(w->rd);
	memset(w, 0, sizeof(*w));
}

/* An element's xmlTAD, in memory of its own (free it); NULL none */
LOCAL char *elem_text( SHOWN *w, UW id )
{
	SZ	asz = 0;
	char	*b;

	if ( shc_text(w->rd, id, NULL, 0, &asz) < E_OK && asz == 0 ) return NULL;
	b = (char *)malloc((size_t)asz + 1);
	if ( b == NULL ) return NULL;
	if ( shc_text(w->rd, id, (UB *)b, asz, &asz) < E_OK ) {
		free(b);
		return NULL;
	}
	b[asz] = 0;
	return b;
}

/* The elements whose xmlTAD holds word, from the front: how many put in ids (max of them) */
LOCAL INT elems_with( SHOWN *w, CONST char *word, UW *ids, INT max )
{
	UW	all[256];
	INT	n, i, k = 0;
	char	*t;

	n = shc_find(w->rd, SHC_A_EVERY, NULL, all, 256);
	if ( n > 256 ) n = 256;
	for ( i = 0; i < n && k < max; i++ ) {
		t = elem_text(w, all[i]);
		if ( t != NULL && strstr(t, word) != NULL ) ids[k++] = all[i];
		free(t);
	}
	return k;
}

/* A link put at the end of what the window shows, by its program */
LOCAL ER shown_put( SHOWN *w, CONST TS_UUID *target, CONST char *name, TS_UUID *p_vobjid )
{
	T_SHCANS	a;
	RTBUF		o;
	char		*whole;
	INT		top = 8;
	ER		er;

	if ( ts_gen_uuid(p_vobjid) < E_OK ) return E_SYS;
	if ( w->fig && ( whole = elem_text(w, 0) ) != NULL ) {
		top = lowest(whole) + 8;
		free(whole);
	}
	memset(&o, 0, sizeof(o));
	link_text(&o, target, p_vobjid, name, w->fig, top);
	er = o.bad ? E_NOMEM : shc_req_do(w->q, SHC_Q_INSERT, 0, 0, SHC_END_AT, 0, o.s, (SZ)o.n, &a, ASK_TMO);
	rt_buf_free(&o);
	return er;
}

/* Every link to target the window shows taken out, by its program */
LOCAL ER shown_take( SHOWN *w, CONST TS_UUID *target, INT *p_n )
{
	T_SHCANS	a;
	UW		ids[32];
	char		tid[40];
	INT		n, i;
	ER		er = E_OK;

	rt_uuid_text(target, tid);
	n = elems_with(w, tid, ids, 32);
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		er = shc_req_do(w->q, SHC_Q_DELETE, 0, 0, ids[i], 0, NULL, 0, &a, ASK_TMO);
		if ( er >= E_OK ) (*p_n)++;
	}
	return er;
}

/* The link vobjid the window shows named, by its program: E_NOEXS when it shows none such */
LOCAL ER shown_name( SHOWN *w, CONST char *vobjid, CONST char *name )
{
	T_SHCANS	a;
	UW		id;
	char		key[64], *data;
	SZ		nl = (SZ)strlen(name);
	ER		er;

	snprintf(key, sizeof(key), "vobjid=\"%s\"", vobjid);
	if ( elems_with(w, key, &id, 1) < 1 ) return E_NOEXS;
	data = (char *)malloc((size_t)nl + 6);
	if ( data == NULL ) return E_NOMEM;
	memcpy(data, "name", 5);			/* the attribute's name, its nought, the value */
	memcpy(data + 5, name, (size_t)nl);
	er = shc_req_do(w->q, SHC_Q_ATTR, 0, 0, id, 0, data, nl + 5, &a, ASK_TMO);
	free(data);
	return er;
}

/* ---------------------------------------------------------------- what the steps call */

EXPORT ER rt_doc_put( CONST TS_UUID *box, CONST TS_UUID *doc )
{
	TS_UUID	vid;
	SHOWN	w;
	ID	key;
	ER	er;

	if ( shown_open(box, &w) ) {
		er = shown_put(&w, doc, NULL, &vid);
		shown_close(&w);
		return er;
	}
	key = open_alone(box);
	if ( key < E_OK ) return key;
	er = rt_put_link(key, doc, NULL, &vid);
	ob_cls_obj(key);
	return er;
}

/*
 * A change of obj the caller has judged the script may make (the same
 * rule as the script's need()): a key that writes obj, held while the
 * change is asked of the window that shows obj, so that the system lets
 * the window's content and queue be used as a write of obj without the
 * leave to look at other programs' windows (tessronos.program.peekWrite
 * of tacl's program object). 0 when obj may not be opened to write:
 * the leave is asked then, as before. *p_shown: a window shows obj.
 */
EXPORT ID rt_write_hold( CONST TS_UUID *obj, BOOL *p_shown )
{
	ID	key;

	*p_shown = (BOOL)( tl_win_showing(obj, NULL) > 0 );
	if ( !*p_shown ) return 0;
	key = ob_opn_obj(obj, OB_OP_WRITE);
	return ( key > 0 ) ? key : 0;
}

EXPORT void rt_write_drop( ID key )
{
	if ( key > 0 ) ob_cls_obj(key);
}

/* Whether box holds a link to doc, in the window that shows it or in its record 0 */
EXPORT BOOL rt_doc_has( CONST TS_UUID *box, CONST TS_UUID *doc )
{
	SHOWN	w;
	UB	*b = NULL;
	UW	id;
	CONST char *e;
	char	tid[40];
	ID	key;
	BOOL	has;

	rt_uuid_text(doc, tid);
	if ( shown_open(box, &w) ) {
		has = (BOOL)( elems_with(&w, tid, &id, 1) > 0 );
		shown_close(&w);
		return has;
	}
	key = ob_opn_obj(box, OB_OP_R);
	if ( key < E_OK ) return FALSE;
	(void)rec0(key, &b);
	ob_cls_obj(key);
	has = (BOOL)( b != NULL && find_tag((CONST char *)b, "id", tid, TRUE, &e) != NULL );
	free(b);
	return has;
}

EXPORT ER rt_doc_take( CONST TS_UUID *box, CONST TS_UUID *doc, INT *p_n )
{
	SHOWN	w;
	ID	key;
	ER	er;

	*p_n = 0;
	if ( shown_open(box, &w) ) {
		er = shown_take(&w, doc, p_n);
		shown_close(&w);
		return er;
	}
	key = open_alone(box);
	if ( key < E_OK ) return key;
	er = take_links(key, doc, p_n);
	ob_cls_obj(key);
	return er;
}

/*
 * The route's card in the paper shown with name: put when card is
 * empty (its vobjid written into card), else renamed. When the card was
 * taken out of the paper it is put again.
 */
EXPORT ER rt_card( CONST TS_UUID *doc, CONST TS_UUID *route, char *card, CONST char *name )
{
	TS_UUID	vid;
	SHOWN	w;
	ID	key;
	ER	er = E_NOEXS;

	if ( shown_open(doc, &w) ) {
		if ( card[0] != 0 ) er = shown_name(&w, card, name);
		if ( er == E_NOEXS ) {
			er = shown_put(&w, route, name, &vid);
			if ( er >= E_OK ) rt_uuid_text(&vid, card);
		}
		shown_close(&w);
		return er;
	}
	key = open_alone(doc);
	if ( key < E_OK ) return key;
	if ( card[0] != 0 ) er = name_link(key, card, name);
	if ( er == E_NOEXS ) {
		er = rt_put_link(key, route, name, &vid);
		if ( er >= E_OK ) rt_uuid_text(&vid, card);
	}
	ob_cls_obj(key);
	return er;
}
