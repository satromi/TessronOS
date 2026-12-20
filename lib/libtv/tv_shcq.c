/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_shcq.c
 *	What other processes ask of the content of an editor's window,
 *	done as the editor's own operations (include/ts/tvapp.h,
 *	ts/shc.h, design 10.11.3)
 *
 *	The queue is a channel of the program's own (OB_S_QUEUE, made and
 *	read by lib/libshc/shc_req.c's shc_wq_*), said in
 *	the content's header and in the window's OB_WR_CONTENT; the kernel
 *	lets another program open it only to write, and only with the
 *	leave to look at other programs' windows. It is watched for what
 *	comes (OB_E_CHANGE on a queue: once after a read found it empty),
 *	the notice coming on the window's channel with the rest.
 *
 *	At the end of each turn of the loop the program calls ta_shcq_run.
 *	What the person did that turn is written first, as an operation of
 *	its own (ta_shc_op(0)), so that the serial an asker gives is
 *	looked at against the content as it is, and the person's change is
 *	never counted as the asker's. Each request is then the record
 *	changed in g_rec, kept first for 取消 (before), the model made
 *	again (after), and one operation by the asker (ta_shc_op(by)).
 *	Who asked is the queue's word (OB_CH_FROM), not the request's.
 *	The answer goes in SHC_R_ANS after the operation is written.
 *
 *	A request names an element by its whole ID: the child of the body
 *	the element is now (tv_shc_node), none when the ID's slot was used
 *	again since. Glue is no element to be named. An element with a
 *	link in it, and xmlTAD with one, are not taken: a link refers to an
 *	object, and the program's own operations keep that count and what
 *	is opened from it. A link alone is taken as those operations take
 *	it (link_request): one element that is a link alone (a figure's
 *	<link>, a paragraph holding one link and nothing else) put in at the
 *	end, such an element taken out, its link's name set -- what a route
 *	does to a box or a paper (application/tacl, design 11.35.4). The
 *	link goes in the record as one the person puts in does, and is
 *	counted when the record is written. A replacement whose xmlTAD has the links of the
 *	element as they are written, in their order, is taken: the old
 *	links are moved into the new element in place of their copies, so
 *	that the links stay what they were and the letters around them
 *	change (a function that changes letters, 10.11.4).
 */

#include <ts/tvapp.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ts/tvshc.h>

static T_SHCWQ		*q_q;			/* the queue, NULL none */
static CONST T_TASHCQ	*q_h;
static T_TVSHC		*q_tv;

/* Made with the content object, before the window is told of it (ta_shc_open) */
ER ta_shcq_make( void )
{
	if ( g_shc == NULL || q_q != NULL ) {
		return E_OK;
	}
	return shc_wq_make(g_shc, g_port, &q_q);
}

void ta_shcq_on( CONST T_TASHCQ *h, struct t_tvshc *tv )
{
	q_h = h;
	q_tv = tv;
}

BOOL ta_shcq_event( CONST T_OBNTM *m )
{
	return (BOOL)( q_q != NULL && m != NULL && memcmp(&m->uuid, shc_wq_uuid(q_q), sizeof(TS_UUID)) == 0 );
}

/* ---------------------------------------------------------------- the tree */

static BOOL has_link( CONST T_TADNODE *nd )
{
	CONST T_TADNODE	*c;

	if ( nd->kind == TAD_ND_ELEM && nd->name != NULL && strcmp((CONST char *)nd->name, "link") == 0 ) {
		return TRUE;
	}
	for ( c = nd->first; c != NULL; c = c->next ) {
		if ( has_link(c) ) return TRUE;
	}
	return FALSE;
}

static BOOL str_same( CONST UB *a, CONST UB *b )
{
	if ( a == NULL || b == NULL ) return (BOOL)( a == b );
	return (BOOL)( strcmp((CONST char *)a, (CONST char *)b) == 0 );
}

/* Whether two nodes are written the same, with all they hold */
static BOOL node_same( CONST T_TADNODE *a, CONST T_TADNODE *b )
{
	CONST T_TADNODE	*x, *y;
	INT		i;

	if ( a->kind != b->kind || !str_same(a->name, b->name) || !str_same(a->text, b->text) || a->nattr != b->nattr ) {
		return FALSE;
	}
	for ( i = 0; i < a->nattr; i++ ) {
		if ( !str_same(a->attr[i].name, b->attr[i].name) || !str_same(a->attr[i].value, b->attr[i].value) ) return FALSE;
	}
	for ( x = a->first, y = b->first; x != NULL && y != NULL; x = x->next, y = y->next ) {
		if ( !node_same(x, y) ) return FALSE;
	}
	return (BOOL)( x == NULL && y == NULL );
}

static BOOL is_link( CONST T_TADNODE *nd )
{
	return (BOOL)( nd->kind == TAD_ND_ELEM && nd->name != NULL && strcmp((CONST char *)nd->name, "link") == 0 );
}

/* The links within nd, in their order, put in l from n (as many as max): how many there are in all */
static INT links_of( T_TADNODE *nd, T_TADNODE **l, INT max, INT n )
{
	T_TADNODE	*c;

	if ( is_link(nd) ) {
		if ( n < max ) l[n] = nd;
		return n + 1;
	}
	for ( c = nd->first; c != NULL; c = c->next ) n = links_of(c, l, max, n);
	return n;
}

/*
 * A paragraph with links replaced by xmlTAD with the same links, written
 * the same and in the same order: the links of the new one (made, put in
 * the record) given way to the old ones, moved in where they stand, so
 * that each keeps what it is to the program -- what is opened from it,
 * its identity held with the document -- and only the rest changes.
 * E_NOSPT when the links are not the same. Before anything is changed:
 * check with made NULL.
 */
static ER links_kept( T_TADNODE *old, CONST T_TADNODE *neu, T_TADNODE *made )
{
	T_TADNODE	**a, **b;
	INT		na, nb, i;
	ER		er = E_OK;

	na = links_of(old, NULL, 0, 0);
	nb = links_of((T_TADNODE *)( ( made != NULL ) ? made : neu ), NULL, 0, 0);
	if ( na != nb ) return E_NOSPT;
	if ( na == 0 ) return E_OK;
	a = malloc(sizeof(T_TADNODE *) * (size_t)na * 2);
	if ( a == NULL ) return E_NOMEM;
	b = a + na;
	(void)links_of(old, a, na, 0);
	(void)links_of((T_TADNODE *)( ( made != NULL ) ? made : neu ), b, na, 0);
	for ( i = 0; i < na && er >= E_OK; i++ ) {
		if ( !node_same(a[i], b[i]) ) er = E_NOSPT;
	}
	for ( i = 0; made != NULL && er >= E_OK && i < na; i++ ) {
		T_TADNODE	*at = b[i];

		tad_node_move(a[i], at->parent, at);
		tad_node_remove(at);
	}
	free(a);
	return er;
}

static BOOL blank( CONST T_TADNODE *nd )
{
	CONST UB	*t;

	if ( nd->kind == TAD_ND_COMMENT ) return TRUE;
	if ( nd->kind != TAD_ND_TEXT ) return FALSE;
	for ( t = nd->text; t != NULL && *t != 0; t++ ) {
		if ( *t != ' ' && *t != '\t' && *t != '\r' && *t != '\n' ) return FALSE;
	}
	return TRUE;
}

/*
 * The link an element is: a <link> of a figure or a box, or the one link
 * a document's paragraph holds with nothing but blanks beside it. NULL
 * when it is none, or holds anything else.
 */
static T_TADNODE *link_alone( T_TADNODE *nd )
{
	T_TADNODE	*c, *l = NULL;

	if ( is_link(nd) ) return nd;
	if ( nd->kind != TAD_ND_ELEM ) return NULL;
	for ( c = nd->first; c != NULL; c = c->next ) {
		if ( blank(c) ) continue;
		if ( !is_link(c) || l != NULL ) return NULL;
		l = c;
	}
	return l;
}

/*
 * Whether the request being done puts in, takes out or names a link
 * alone (q_links): those are the program's own operations on its links
 * -- what it does when the person puts a link in, deletes one or names
 * it -- and a program that takes no other change (a box, 仮身一覧)
 * takes these (ta_shcq_links_only)
 */
static BOOL	q_links;
/*
 * A change asked with SHC_QF_JOIN joins the asker's change before it:
 * what 取消 goes back to stays the one kept before the first of them
 * (keep_for_undo), so that one 取消 takes them all back. q_jby and q_jserial are
 * the asker and the serial after its last request; a join is done only
 * while nothing has been written since.
 */
static BOOL	q_join;
static ID	q_jby;
static UW	q_jserial;

static void keep_for_undo( void )
{
	if ( !q_join ) q_h->before();
}

BOOL ta_shcq_links_only( void )
{
	return q_links;
}

/* The child of the body element id is: E_NOEXS none (or glue), E_OBJ protected when that matters */
static ER elem_node( UW id, BOOL change, T_TADNODE **p_nd )
{
	CONST T_SHCELEM	*e = shc_welem(g_shc, id);
	T_TADNODE	*nd = ( e != NULL ) ? tv_shc_node(q_tv, id) : NULL;

	*p_nd = NULL;
	if ( e == NULL || nd == NULL || e->kind == SHC_K_GLUE ) return E_NOEXS;
	if ( change && ( e->flags & SHC_E_LOCKED ) != 0 ) return E_OBJ;
	if ( change && has_link(nd) ) return E_NOSPT;
	*p_nd = nd;
	return E_OK;
}

/*
 * The xmlTAD given read as children of a body of the record's kind:
 * the document they are in (tad_free it), its body in *p_body. E_PAR
 * when it is not elements alone; E_NOSPT with a link in it, unless
 * links are let through (a replacement, which looks at them itself).
 */
static ER fragment( CONST UB *data, SZ len, T_TAD **p_frag, T_TADNODE **p_body, INT *p_n, BOOL links )
{
	T_TADNODE	*body = tad_body(g_rec), *fb, *c;
	CONST char	*name;
	T_TAD		*frag = NULL;
	UB		*x;
	SZ		nl, n;
	INT		cnt = 0;
	ER		er;

	*p_frag = NULL;
	if ( body == NULL || body->name == NULL || len <= 0 ) return E_PAR;
	name = (CONST char *)body->name;
	nl = (SZ)strlen(name);
	x = malloc((size_t)( len + nl * 2 + 80 ));
	if ( x == NULL ) return E_NOMEM;
	n = (SZ)sprintf((char *)x, "<tad version=\"1.0\" encoding=\"UTF-8\"><%s>", name);
	memcpy(x + n, data, (size_t)len);
	n += len;
	n += (SZ)sprintf((char *)x + n, "</%s></tad>", name);
	er = tad_parse(x, n, NULL, &frag);
	free(x);
	if ( er < E_OK || frag == NULL ) return E_PAR;
	fb = tad_body(frag);
	if ( fb == NULL || fb->name == NULL || strcmp((CONST char *)fb->name, name) != 0 ) {
		tad_free(frag);
		return E_PAR;
	}
	for ( c = fb->first; c != NULL; c = c->next ) {
		if ( blank(c) ) continue;
		if ( c->kind != TAD_ND_ELEM ) {
			tad_free(frag);
			return E_PAR;
		}
		if ( !links && has_link(c) ) {
			tad_free(frag);
			return E_NOSPT;
		}
		cnt++;
	}
	if ( cnt == 0 ) {
		tad_free(frag);
		return E_PAR;
	}
	*p_frag = frag;
	*p_body = fb;
	*p_n = cnt;
	return E_OK;
}

/* The elements of fb put into the record's body before nd (NULL: last); the first in *p_first */
static ER put_in( T_TADNODE *fb, T_TADNODE *before, T_TADNODE **p_first )
{
	T_TADNODE	*body = tad_body(g_rec), *c, *nn;

	*p_first = NULL;
	for ( c = fb->first; c != NULL; c = c->next ) {
		if ( blank(c) ) continue;
		nn = tad_node_copy(g_rec, body, before, c);
		if ( nn == NULL ) return E_NOMEM;
		tad_touch(nn);
		if ( *p_first == NULL ) *p_first = nn;
	}
	return E_OK;
}

static BOOL attr_name_ok( CONST UB *s )
{
	if ( *s == 0 ) return FALSE;
	for ( ; *s != 0; s++ ) {
		if ( !( ( *s >= 'a' && *s <= 'z' ) || ( *s >= 'A' && *s <= 'Z' ) || ( *s >= '0' && *s <= '9' )
		     || *s == '_' || *s == '-' || *s == ':' || *s == '.' ) ) return FALSE;
	}
	return TRUE;
}

/* ---------------------------------------------------------------- one request */

/* Whether an attribute's name, data up to its nought, is "name" */
static BOOL attr_is_name( CONST T_SHCREQ *r, CONST UB *data )
{
	return (BOOL)( r->len >= 5 && memcmp(data, "name", 4) == 0 && data[4] == 0 );
}

/*
 * Whether the request is one of a link alone: SHC_Q_INSERT at the end of
 * one element that is a link alone, SHC_Q_DELETE of such an element,
 * SHC_Q_ATTR of the name of one
 */
static BOOL link_request( CONST T_SHCREQ *r, CONST UB *data )
{
	T_TADNODE	*nd = NULL, *fb, *c;
	T_TAD		*frag = NULL;
	INT		cnt = 0;
	BOOL		yes = FALSE;

	switch ( r->op ) {
	case SHC_Q_INSERT:
		if ( r->id != SHC_END_AT || fragment(data, (SZ)r->len, &frag, &fb, &cnt, TRUE) < E_OK ) return FALSE;
		for ( c = fb->first; c != NULL && blank(c); c = c->next ) ;
		yes = (BOOL)( cnt == 1 && c != NULL && link_alone(c) != NULL );
		tad_free(frag);
		return yes;
	case SHC_Q_DELETE:
		return (BOOL)( elem_node(r->id, FALSE, &nd) >= E_OK && link_alone(nd) != NULL );
	case SHC_Q_ATTR:
		return (BOOL)( attr_is_name(r, data) && elem_node(r->id, FALSE, &nd) >= E_OK && link_alone(nd) != NULL );
	default:
		return FALSE;
	}
}

/* The record changed by the request; *p_made the node made, NULL none */
static ER change( CONST T_SHCREQ *r, CONST UB *data, T_TADNODE **p_made )
{
	T_TADNODE	*nd = NULL, *fb, *first;
	T_TAD		*frag = NULL;
	CONST UB	*value;
	UB		*copy;
	INT		cnt = 0;
	SZ		nl;
	ER		er;

	*p_made = NULL;
	switch ( r->op ) {
	case SHC_Q_INSERT:
		if ( r->id != SHC_END_AT && ( er = elem_node(r->id, FALSE, &nd) ) < E_OK ) return er;
		/* a link comes in alone, at the end, as a link the person puts in (link_request) */
		er = fragment(data, (SZ)r->len, &frag, &fb, &cnt, q_links);
		if ( er < E_OK ) return er;
		keep_for_undo();
		er = put_in(fb, nd, &first);
		tad_free(frag);
		*p_made = first;
		return er;

	case SHC_Q_DELETE:
		if ( q_links ) {
			/* a link alone taken out, as the person deletes one: unless it is protected */
			if ( ( er = elem_node(r->id, FALSE, &nd) ) < E_OK ) return er;
			if ( ( shc_welem(g_shc, r->id)->flags & SHC_E_LOCKED ) != 0 ) return E_OBJ;
		} else if ( ( er = elem_node(r->id, TRUE, &nd) ) < E_OK ) {
			return er;
		}
		keep_for_undo();
		tad_node_remove(nd);
		tad_touch(tad_body(g_rec));
		return E_OK;

	case SHC_Q_REPLACE:
		/* links in it are taken when the new one has the same (links_kept) */
		if ( ( er = elem_node(r->id, FALSE, &nd) ) < E_OK ) return er;
		if ( ( shc_welem(g_shc, r->id)->flags & SHC_E_LOCKED ) != 0 ) return E_OBJ;
		er = fragment(data, (SZ)r->len, &frag, &fb, &cnt, TRUE);
		if ( er < E_OK ) return er;
		if ( cnt != 1 ) {
			tad_free(frag);
			return E_PAR;
		}
		for ( first = fb->first; first != NULL && blank(first); first = first->next ) ;
		/* a link itself is changed by the program's own operations alone; one within an element is kept */
		if ( first != NULL && ( is_link(nd) || is_link(first) ) ) {
			tad_free(frag);
			return E_NOSPT;
		}
		er = ( first != NULL ) ? links_kept(nd, first, NULL) : E_PAR;
		if ( er < E_OK ) {
			tad_free(frag);
			return er;
		}
		keep_for_undo();
		er = put_in(fb, nd, &first);
		tad_free(frag);
		*p_made = first;
		if ( er < E_OK ) return er;
		er = links_kept(nd, NULL, first);
		if ( er < E_OK ) return er;
		tad_node_remove(nd);
		tad_touch(first);
		tad_touch(tad_body(g_rec));
		return E_OK;

	case SHC_Q_ATTR:
		if ( q_links ) {
			/* the name a link alone shows, set on the link itself (a paragraph's one link too) */
			if ( ( er = elem_node(r->id, FALSE, &nd) ) < E_OK ) return er;
			if ( ( shc_welem(g_shc, r->id)->flags & SHC_E_LOCKED ) != 0 ) return E_OBJ;
			nd = link_alone(nd);
			if ( nd == NULL ) return E_NOSPT;
		} else if ( ( er = elem_node(r->id, TRUE, &nd) ) < E_OK ) {
			return er;
		}
		if ( nd->kind != TAD_ND_ELEM ) return E_PAR;
		for ( nl = 0; nl < (SZ)r->len && data[nl] != 0; nl++ ) ;
		if ( nl == 0 || nl >= (SZ)r->len ) return E_PAR;	/* a name, and a nought after it */
		copy = malloc((size_t)r->len + 1);
		if ( copy == NULL ) return E_NOMEM;
		memcpy(copy, data, (size_t)r->len);
		copy[r->len] = 0;
		value = copy + nl + 1;
		if ( !attr_name_ok(copy) ) {
			free(copy);
			return E_PAR;
		}
		keep_for_undo();
		er = tad_set_attr(g_rec, nd, (CONST char *)copy, value);
		free(copy);
		if ( er < E_OK ) return er;
		tad_touch(nd);
		return E_OK;

	default:
		return E_NOSPT;
	}
}

static ER do_one( CONST T_SHCREQ *r, CONST UB *data, ID by, T_SHCANS *a )
{
	T_TADNODE	*nd = NULL, *made = NULL;
	UW		s0;
	ER		er;

	if ( q_h == NULL || q_tv == NULL || q_h->before == NULL || q_h->after == NULL ) return E_NOSPT;
	if ( g_rec == NULL ) return E_OBJ;
	q_links = link_request(r, data);
	er = ( q_h->ready != NULL ) ? q_h->ready() : E_OK;
	if ( er < E_OK ) return er;
	(void)ta_shc_op(0);		/* what the person did, before: its own operation */
	s0 = shc_wserial(g_shc);
	if ( ( er = shc_req_check(g_shc, r) ) < E_OK ) return er;
	q_join = (BOOL)( ( r->flags & SHC_QF_JOIN ) != 0 );
	if ( q_join ) {
		if ( r->op == SHC_Q_UNDO || r->op == SHC_Q_SELECT ) return E_PAR;
		if ( by != q_jby || s0 != q_jserial ) return E_CTX;	/* written since: nothing to join */
	}

	switch ( r->op ) {
	case SHC_Q_SELECT:
		if ( r->value == SHC_QS_RANGE ) {
			T_SHCQSEL	qs;
			T_TADNODE	*last = NULL;

			if ( q_h->range == NULL ) return E_NOSPT;
			if ( r->len != sizeof(qs) ) return E_PAR;
			memcpy(&qs, data, sizeof(qs));
			if ( ( er = elem_node(r->id, FALSE, &nd) ) < E_OK ) return er;
			if ( qs.to != 0 && qs.to != r->id && ( er = elem_node(qs.to, FALSE, &last) ) < E_OK ) return er;
			er = q_h->range(nd, ( last != NULL ) ? last : nd, qs.from, qs.end);
			if ( er < E_OK ) return er;
			break;
		}
		if ( q_h->select == NULL ) return E_NOSPT;
		if ( r->value > SHC_QS_OFF ) return E_PAR;
		if ( !( r->id == 0 && r->value == SHC_QS_ONLY ) && ( er = elem_node(r->id, FALSE, &nd) ) < E_OK ) return er;
		er = q_h->select(nd, r->value);
		if ( er < E_OK ) return er;
		break;
	case SHC_Q_UNDO:
		if ( q_h->undo == NULL ) return E_NOSPT;
		if ( !q_h->undo() ) return E_OBJ;	/* nothing to take back */
		q_h->after();
		break;
	default:
		er = change(r, data, &made);
		if ( er < E_OK && made == NULL ) {
			return er;		/* the record as it was */
		}
		q_h->after();
		if ( er < E_OK ) {
			/* memory ran short with part of it in: the model and the content made what the record is */
			(void)ta_shc_op(by);
			return er;
		}
		break;
	}
	g_dirty = TRUE;
	er = ta_shc_op(by);
	/* what a change of this asker's may join next; 取消 leaves nothing to join */
	q_jby = ( r->op == SHC_Q_UNDO ) ? 0 : by;
	q_jserial = shc_wserial(g_shc);
	if ( made != NULL ) a->id = tv_shc_id(q_tv, made);
	a->serial = ( shc_wserial(g_shc) != s0 ) ? shc_wserial(g_shc) : 0;
	return er;
}

static void answer( CONST T_SHCREQ *r, ID by, ER er, T_SHCANS *a )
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

BOOL ta_shcq_run( void )
{
	T_SHCREQ	r;
	T_SHCANS	a;
	CONST UB	*data;
	ID		by = 0;
	INT		done;
	ER		er;

	if ( q_q == NULL || g_shc == NULL ) return FALSE;
	for ( done = 0; done < SHC_Q_TURN; done++ ) {
		er = shc_wq_read(q_q, &r, &data, &by);
		if ( er == E_TMOUT || er == E_NOMEM || ( er < E_OK && er != E_PAR && er != E_LIMIT ) ) break;
		memset(&a, 0, sizeof(a));
		if ( er >= E_OK ) er = do_one(&r, data, by, &a);
		answer(&r, by, er, &a);
	}
	/* more may wait: the next turn comes round without waiting for the person */
	if ( done == SHC_Q_TURN ) shc_wq_more(q_q);
	return (BOOL)( done > 0 );
}

/* Before the content object goes: what is still asked answered E_NOEXS, the queue taken away */
void ta_shcq_end( void )
{
	T_SHCREQ	r;
	T_SHCANS	a;
	CONST UB	*data;
	ID		by = 0;
	ER		er;

	if ( q_q == NULL ) return;
	while ( g_shc != NULL ) {
		er = shc_wq_read(q_q, &r, &data, &by);
		if ( er == E_TMOUT || er == E_NOMEM || ( er < E_OK && er != E_PAR && er != E_LIMIT ) ) break;
		memset(&a, 0, sizeof(a));
		answer(&r, by, E_NOEXS, &a);
	}
	/* written to from now on: E_DLT, and the asker finds the content let go (SHC_W_END) */
	shc_wq_drop(q_q);
	q_q = NULL;
	q_h = NULL;
	q_tv = NULL;
}
