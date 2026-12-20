/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	mc_obj.c
 *	マイクロカード: the object, its records, the desktop and the tray
 *	(design 11.18)
 *
 *	The records are read once when the program starts and written when
 *	the person saves: record 0 (xmlTAD) and the records of type 31 --
 *	the format, the cards and the links; the order record is left out,
 *	the cards being written in their order, and taken away when the
 *	object had one. A record of the subtypes kept with no type of its
 *	own (type 15, as an archive or a backup brings them in) is read and
 *	written as it is. The objects the links point at are counted when
 *	record 0 is written: a link that came since the last writing counts
 *	its object once more, one that went once less, unless the store
 *	counts the links of its records itself.
 *
 *	Read in from another object: a マイクロカード実身 by its records, a
 *	基本表計算 sheet by its cells, a text by its letters -- record 1, the
 *	file ファイル変換 took in, in whatever code it is written, or else
 *	record 0's text. Written out, the cards worked on make a new object
 *	of one of the forms, and its link goes to the tray to be put where
 *	the person wants it. 差し込み makes the merged pages an object the
 *	same way and opens it.
 */

#include "mc.h"
#include <ts/json.h>
#include <ts/obatr.h>
#include <ts/txc.h>
#include <ts/tvvop.h>
#include <ts/tvwork.h>
#include "../dtask.h"

/* The words of the next request and the last answer, as long as they are (dtask.h) */
static DTASK	g_dq;

/* ---------------------------------------------------------------- records */

static UB *rec_read( ID k, INT recno, UD size, INT *p_len )
{
	UB	*buf;
	INT	at = 0;
	SZ	asz = 0;

	*p_len = 0;
	if ( size >= 0x7FFFFFF0 ) return NULL;		/* its length is an INT */
	buf = malloc((size_t)size + 1);
	while ( buf != NULL && (UD)at < size ) {
		SZ	n = ( size - at > CHUNK ) ? CHUNK : (SZ)( size - at );

		if ( ob_rea_rec(k, recno, (D)at, buf + at, n, &asz) < E_OK || asz <= 0 ) break;
		at += (INT)asz;
	}
	if ( buf != NULL && (UD)at != size ) {
		free(buf);
		return NULL;
	}
	if ( buf != NULL ) {
		buf[size] = 0;
		*p_len = (INT)size;
	}
	return buf;
}

static ER rec_write( ID k, INT recno, CONST UB *data, INT len )
{
	INT	at = 0;
	SZ	asz = 0;
	ER	er = E_OK;

	while ( at < len && er >= E_OK ) {
		SZ	n = ( len - at > CHUNK ) ? CHUNK : (SZ)( len - at );

		er = ob_wri_rec(k, recno, (D)at, data + at, n, &asz);
		if ( er >= E_OK && asz != n ) er = E_IO;
		at += (INT)n;
	}
	if ( er >= E_OK ) er = ob_trn_rec(k, recno, (UD)len);
	return er;
}

/* Whether a record is one of マイクロカード実身's, and which: its subtype, 0 not */
static INT mc_sub( CONST T_OBREC *r )
{
	if ( r->sub < MC_SUB_FORMAT || r->sub >= MC_SUBS ) return 0;
	if ( r->rt == MC_RT || r->rt == OB_RT_SYSDATA ) return (INT)r->sub;
	return 0;
}

/* The records of an object read: record 0 and those of type 31; the caller frees them */
typedef struct {
	MCRECS	rs;
	UB	*mem[MC_SUBS + 1];
	INT	recno[MC_SUBS];		/* where each subtype is, -1 none */
	INT	xrec;
	INT	r1;			/* record 1 when it is not one of these, -1 none */
	UD	r1size;
} RECS;

static void recs_free( RECS *s )
{
	INT	i;

	for ( i = 0; i <= MC_SUBS; i++ ) free(s->mem[i]);
	memset(s, 0, sizeof(*s));
}

static ER recs_read( CONST TS_UUID *u, RECS *s )
{
	T_OBREC	*r;
	INT	cnt = 0, i, len;
	ID	k;

	memset(s, 0, sizeof(*s));
	for ( i = 0; i < MC_SUBS; i++ ) s->recno[i] = -1;
	s->xrec = -1;
	s->r1 = -1;
	k = ob_opn_obj(u, OB_OP_R);
	if ( k <= 0 ) return (ER)k;
	r = ob_rec_read(k, &cnt);
	for ( i = 0; i < cnt; i++ ) {
		INT	sub = mc_sub(&r[i]);

		if ( sub > 0 && s->recno[sub] < 0 ) {
			s->recno[sub] = r[i].recno;
			s->mem[sub] = rec_read(k, r[i].recno, r[i].size, &len);
			s->rs.r[sub] = s->mem[sub];
			s->rs.n[sub] = len;
		} else if ( r[i].rt == OB_RT_TAD && s->xrec < 0 ) {
			s->xrec = r[i].recno;
			s->mem[0] = rec_read(k, r[i].recno, r[i].size, &len);
			s->rs.x = s->mem[0];
			s->rs.xn = len;
		} else if ( r[i].recno == 1 && sub == 0 ) {
			s->r1 = 1;
			s->r1size = r[i].size;
		}
	}
	free(r);
	ob_cls_obj(k);
	return E_OK;
}

UB *name_of( CONST TS_UUID *u )
{
	UB	*nm = ui_obj_name(u);

	return ( nm != NULL ) ? nm : (UB *)calloc(1, 1);
}

char *name_with( CONST UB *name, CONST char *after )
{
	size_t	a = strlen((CONST char *)name), b = strlen(after);
	char	*s = (char *)malloc(a + b + 1);

	if ( s != NULL ) {
		memcpy(s, name, a);
		memcpy(s + a, after, b + 1);
	}
	return s;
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
		u->b[14] ^= 0x4D;
	}
}

BOOL link_target( CONST UB *el, TS_UUID *u )
{
	return (BOOL)( el != NULL && ct_target(el, (INT)strlen((CONST char *)el), u) );
}

/* ---------------------------------------------------------------- the links counted */

static TS_UUID	*g_was;			/* the objects record 0 pointed at when last written */
static INT	g_nwas;

/* The objects the database's links point at now, each once */
static INT links_now( TS_UUID **p )
{
	INT	i, f, n = 0, max = mc_link_count(&g_db) + 1;
	TS_UUID	*u = malloc(sizeof(TS_UUID) * (size_t)max);

	*p = u;
	if ( u == NULL ) return 0;
	for ( i = -1; i < g_db.n; i++ ) {
		for ( f = ( i < 0 ) ? -1 : 0; f < ( ( i < 0 ) ? 0 : g_db.nf ); f++ ) {
			CONST UB	*el = ( i < 0 ) ? g_db.layout : ( g_db.f[f].type == MC_T_LINK ) ? mc_get(g_db.c[i], f) : NULL;
			TS_UUID		t;
			INT		k;

			if ( el == NULL || !link_target(el, &t) ) continue;
			for ( k = 0; k < n && memcmp(&u[k], &t, sizeof(t)) != 0; k++ ) ;
			if ( k == n && n < max ) u[n++] = t;
		}
	}
	return n;
}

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

ER load( void )
{
	RECS	s;
	ER	er = recs_read(&g_obj, &s);
	char	line[120];

	if ( er < E_OK ) return er;
	er = mc_read(&g_db, &s.rs);
	snprintf(line, sizeof(line), "read %s (%d) fields %d cards %d", ( er == E_PAR ) ? "new" : "records", (INT)er,
		 g_db.nf, g_db.n);
	note(line);
	recs_free(&s);
	if ( er == E_OBJ ) warn("カードのデータの一部が読めませんでした。", NULL);
	free(g_was);
	g_nwas = links_now(&g_was);
	g_changed = FALSE;
	return ( er == E_NOMEM ) ? er : E_OK;
}

/* The records of a database into memory: record 0 and the binary ones by subtype */
typedef struct {
	UB	*x;
	INT	xn;
	UB	*bin[MC_SUBS];
	INT	n[MC_SUBS];
} WRECS;

static void wrecs_free( WRECS *w )
{
	INT	i;

	free(w->x);
	for ( i = 0; i < MC_SUBS; i++ ) free(w->bin[i]);
	memset(w, 0, sizeof(*w));
}

static ER wrecs_make( WRECS *w, CONST UB *name, BOOL found_only )
{
	INT	sub;
	CTBUF	b;

	/* each record in memory made larger as it is written */
	memset(w, 0, sizeof(*w));
	out_open(&b, 256 * 1024);
	mc_write_x(&b, &g_db, name, found_only);
	w->x = b.p;
	w->xn = b.n;
	if ( b.fail ) return E_NOMEM;
	for ( sub = MC_SUB_FORMAT; sub < MC_SUBS; sub++ ) {
		out_open(&b, 64 * 1024);
		w->n[sub] = mc_write_bin(&b, &g_db, sub, found_only);
		w->bin[sub] = b.p;
		if ( b.fail ) return E_NOMEM;
	}
	return E_OK;
}

ER save( void )
{
	WRECS	w;
	RECS	s;
	ID	k;
	INT	sub, del[MC_SUBS], nd = 0, i;
	ER	er;

	ed_commit();
	er = wrecs_make(&w, g_name, FALSE);
	if ( er < E_OK ) {
		wrecs_free(&w);
		return er;
	}
	er = recs_read(&g_obj, &s);
	for ( i = 0; i <= MC_SUBS; i++ ) {
		/* only where the records are is wanted */
		free(s.mem[i]);
		s.mem[i] = NULL;
	}
	if ( er < E_OK ) {
		wrecs_free(&w);
		return er;
	}
	k = ob_opn_obj(&g_obj, OB_OP_R | OB_OP_W | OB_O_EXCL);	/* its records written together */
	if ( k <= 0 ) {
		wrecs_free(&w);
		return (ER)k;
	}
	if ( s.xrec < 0 ) {
		INT	r = -1;

		er = ob_apd_rec(k, OB_RT_TAD, 0, &r);
		s.xrec = r;
	}
	if ( er >= E_OK ) er = rec_write(k, s.xrec, w.x, w.xn);
	for ( sub = MC_SUB_FORMAT; sub < MC_SUBS && er >= E_OK; sub++ ) {
		if ( w.n[sub] == 0 ) {
			if ( s.recno[sub] >= 0 ) del[nd++] = s.recno[sub];
			continue;
		}
		if ( s.recno[sub] < 0 ) {
			INT	r = -1;

			er = ob_apd_rec(k, MC_RT, (UINT)sub, &r);
			if ( er < E_OK ) er = ob_apd_rec(k, OB_RT_SYSDATA, (UINT)sub, &r);
			s.recno[sub] = r;
		}
		if ( er >= E_OK ) er = rec_write(k, s.recno[sub], w.bin[sub], w.n[sub]);
	}
	/* records the object no longer has: from the last, so the numbers before stay */
	while ( er >= E_OK && nd > 0 ) {
		INT	hi = 0;

		for ( i = 1; i < nd; i++ ) {
			if ( del[i] > del[hi] ) hi = i;
		}
		(void)ob_del_rec(k, del[hi]);
		del[hi] = del[--nd];
	}
	ob_cls_obj(k);
	wrecs_free(&w);
	if ( er >= E_OK ) {
		links_count();
		g_changed = FALSE;
	}
	return er;
}

/* ---------------------------------------------------------------- the desktop */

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

ER ask_desktop( T_DTREQ *rq, T_DTANS *an, INT wait_ms )
{
	ER	er = dq_ask(&g_dq, rq, an, &g_cw.win, wait_ms);

	settle();
	return er;
}

/* The link in the field in hand */
static CONST UB *the_link( void )
{
	if ( g_screen != SCR_CARD || g_field < 0 || g_field >= g_db.nf || g_db.f[g_field].type != MC_T_LINK ) return NULL;
	return mc_get(cur_card(), g_field);
}

/* The link in hand with attributes set (a value of NULL takes one off) */
static BOOL link_edit( CONST CTSET *set, INT n )
{
	CONST UB	*el = the_link();
	INT		len, max, k;
	UB		*tmp;
	CTBUF		b;
	BOOL		ok;

	if ( el == NULL ) return FALSE;
	len = (INT)strlen((CONST char *)el);
	max = len + 512;
	for ( k = 0; k < n; k++ ) {
		if ( set[k].value != NULL ) max += 6 * (INT)strlen((CONST char *)set[k].value);
	}
	tmp = malloc((size_t)max);
	if ( tmp == NULL ) return FALSE;
	ct_buf(&b, tmp, max);
	ct_link_edit(&b, el, len, set, n);
	ok = (BOOL)( !b.fail && mc_set(&g_db, cur_card(), g_field, b.p, b.n) >= E_OK );
	free(tmp);
	if ( ok ) g_changed = TRUE;
	return ok;
}

/* ---------------------------------------------------------------- 仮身操作 and 実身操作 */

/* A link as the 仮身操作 take it, its words in memory of their own */
typedef struct {
	T_TVLINK	l;
	UB		*words;
} MLINK;

/* Link el, drawn in box (NULL: the size a link is put with) */
static BOOL mlink_of( CONST UB *el, CONST T_DPRECT *box, MLINK *k )
{
	INT	n = (INT)strlen((CONST char *)el), room = CT_VOP_ROOM(n);

	k->words = malloc((size_t)room);
	if ( k->words == NULL ) {
		say("メモリが足りません");
		return FALSE;
	}
	(void)ct_vop_link(&k->l, el, n, k->words, room);
	if ( box != NULL ) {
		k->l.box = *box;
	} else {
		k->l.box.left = k->l.box.top = 0;
		k->l.box.right = LINK_W;
		k->l.box.bottom = LINK_H;
	}
	return TRUE;
}

/* The link in the field in hand */
static BOOL mlink_hand( MLINK *k )
{
	CONST UB	*el = the_link();
	T_DPRECT	r;
	TS_UUID		u;

	if ( el == NULL || !link_target(el, &u) ) return FALSE;
	link_box(g_field, &r);
	return mlink_of(el, &r, k);
}

static void mlink_free( MLINK *k )
{
	free(k->words);
	k->words = NULL;
}

/* What came while the desktop was asked, taken after each answer */
static void vop_after( void )
{
	settle();
}

/* What the desktop answered, written into the field's link */
static BOOL vop_put( T_TVLINK *l, UINT what, CONST T_TVPUT *p )
{
	CTSET		set[CT_VOP_LOOK_SET];
	CTVOPTXT	t;

	if ( what == TV_VOP_W_LOOK ) return link_edit(set, ct_vop_look(p->an, set, &t));
	set[0].name = ( what == TV_VOP_W_REL ) ? "relationship" : "applist";
	set[0].value = ( p->len > 0 ) ? p->text : NULL;
	return link_edit(set, 1);
}

/* 実身複製 and 新版作成: the field points at the copy from now on */
static void vop_put_copy( T_TVLINK *l, CONST TS_UUID *copy, UINT why )
{
	char	ids[TS_UUID_STRLEN + 8];
	CTSET	set;

	ct_uuid_str(copy, ids);
	strcat(ids, "_0.xtad");
	set.name = "id";
	set.value = (CONST UB *)ids;
	(void)link_edit(&set, 1);
}

static void vop_changed( void )
{
	g_changed = TRUE;
}

/* ---------------------------------------------------------------- what the desktop tells of the links */

static TS_UUID	g_lch;			/* where the desktop says what was done to a link of the cards */
static ID	g_lport;

/* The record's object and that channel (DT_F_LINK): FALSE while there is none */
static BOOL vop_named( TS_UUID *p_parent, TS_UUID *p_chan )
{
	if ( g_lport <= 0 ) return FALSE;
	*p_parent = g_obj;
	*p_chan = g_lch;
	return TRUE;
}

/*
 * What the desktop told of link vobjid of the cards (DT_HOW_LINK_VIEW,
 * DT_HOW_LINK_KEEP): set in the field of whichever card holds it; a
 * link to a copy (DT_HOW_LINK_ADD) has no field to go in, and is not put
 */
static void link_told( CONST T_DTANS *an )
{
	CTVIEW	v;
	CTSET	set[CT_VIEW_SET];
	TS_UUID	obj, vid, u;
	UB	vs[TS_UUID_STRLEN + 1];
	INT	n = ct_link_told(an, &obj, &vid, &v, set), i, f, len, max, k;
	CTBUF	b;
	UB	*tmp;
	char	s[96];

	if ( n <= 0 || memcmp(&obj, &g_obj, sizeof(obj)) != 0 ) return;
	for ( i = 0; i < g_db.n; i++ ) {
		for ( f = 0; f < g_db.nf; f++ ) {
			CONST UB	*el;

			if ( g_db.f[f].type != MC_T_LINK || ( el = mc_get(g_db.c[i], f) ) == NULL ) continue;
			len = (INT)strlen((CONST char *)el);
			if ( ct_attr_text(el, len, "vobjid", vs, (INT)sizeof(vs)) != TS_UUID_STRLEN
			  || !ct_uuid_parse(vs, &u) || memcmp(&u, &vid, sizeof(u)) != 0 ) continue;
			max = len + 512;
			for ( k = 0; k < n; k++ ) {
				if ( set[k].value != NULL ) max += 6 * (INT)strlen((CONST char *)set[k].value);
			}
			tmp = malloc((size_t)max);
			if ( tmp == NULL ) {
				note("link told: no memory");
				return;
			}
			ct_buf(&b, tmp, max);
			ct_link_edit(&b, el, len, set, n);
			if ( !b.fail && mc_set(&g_db, g_db.c[i], f, b.p, b.n) >= E_OK ) {
				g_changed = TRUE;
				g_cw.dirty = TRUE;
			}
			free(tmp);
			if ( an->how == DT_HOW_LINK_KEEP ) {
				snprintf(s, sizeof(s), "link applist told: %s", ( set[0].value != NULL ) ? "kept as said" : "none");
			} else {
				snprintf(s, sizeof(s), "link view written back: %s,%s", v.sx, v.sy);
			}
			note(s);
			return;
		}
	}
}

BOOL links_event( CONST T_OBNTM *m )
{
	static UB	*buf = NULL;
	static SZ	cap = 0;
	SZ		n;

	if ( g_lport <= 0 || memcmp(&m->uuid, &g_lch, sizeof(TS_UUID)) != 0 ) return FALSE;
	/* each notice whole, its tail after it */
	while ( ( n = dq_read(g_lport, &buf, &cap, TMO_POL) ) >= (SZ)sizeof(T_DTANS) ) {
		T_DTANS	*an = (T_DTANS *)buf;

		if ( n < (SZ)sizeof(T_DTANS) + (SZ)an->tailsz ) an->tailsz = 0;	/* not one: shorter than it says */
		link_told(an);
	}
	return TRUE;
}

void links_channel( void )
{
	T_OBCRE	c;
	T_OBNTF	req;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &g_lch) < E_OK ) return;
	g_lport = ob_opn_obj(&g_lch, OB_OP_READ | OB_OP_ATRRD | OB_O_NOWAIT);
	if ( g_lport <= 0 ) {
		g_lport = 0;
		(void)ob_del_obj(&g_lch);
		return;
	}
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = 4;
	(void)ob_ntf_evt(g_lport, OB_REC_ANY, &req, g_port);
}

void links_channel_close( void )
{
	if ( g_lport > 0 ) {
		ob_cls_obj(g_lport);
		(void)ob_del_obj(&g_lch);
		g_lport = 0;
	}
}

static CONST T_TVVOP *vop( void )
{
	static T_TVVOP	h;
	static DQTV	d;

	if ( h.put == NULL ) {
		dq_tv_asker(&h.ask, &d, &g_dq, &g_cw.win, vop_after);
		h.note = note;
		h.say = say;
		h.put = vop_put;
		h.put_copy = vop_put_copy;
		h.changed = vop_changed;
		h.named = vop_named;
	}
	return &h;
}

void link_open_el( CONST UB *el )
{
	MLINK	k;
	TS_UUID	u;

	if ( !link_target(el, &u) || !mlink_of(el, NULL, &k) ) return;
	(void)tv_vop_open(vop(), &k.l);
	mlink_free(&k);
}

void link_menu( ID mid, BOOL on )
{
	MLINK	k;

	if ( !on || !mlink_hand(&k) ) {
		tv_vop_menu(vop(), mid, NULL);
		return;
	}
	tv_vop_menu(vop(), mid, &k.l);
	mlink_free(&k);
}

void link_op( CONST char *code, INT index )
{
	MLINK	k;

	if ( !mlink_hand(&k) ) return;
	(void)tv_vop_command(vop(), &k.l, code, index);
	mlink_free(&k);
	redraw_all();
}

ER paper_ask( void )
{
	return E_OK;
}

/* ---------------------------------------------------------------- links put in */

static void hex_col( char *o, UINT c, CONST char *dflt )
{
	if ( c == 0xFFFFFFFFU ) strcpy(o, dflt);
	else snprintf(o, 8, "#%06x", c & 0x00FFFFFFU);
}

/* Room for an element made as long as it is */
static void *grow( void *p, SZ size )
{
	if ( size == 0 ) {
		free(p);
		return NULL;
	}
	return realloc(p, (size_t)size);
}

/*
 * The element of a link as v says it, with the words entry i of the drop
 * d carried (its name, relationship and applist; d NULL none): in memory
 * of its own (free it), NULL when there is no memory
 */
static UB *link_el( CONST T_OBDROPV *v, CONST T_OBDROP *d, INT i, INT *p_len )
{
	char	el[1024], fr[8], ch[8], tb[8], bg[8], vs[40], ts[40];
	INT	w = v->right - v->left, h = v->bottom - v->top;
	UINT	disp = ( v->disp != 0 ) ? v->disp : 0x31U;
	TS_UUID	vid;
	CTBUF	b;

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
		 "<link id=\"%s_0.xtad\" vobjid=\"%s\" vobjleft=\"0\" vobjtop=\"0\" vobjright=\"%d\" vobjbottom=\"%d\""
		 " tbcol=\"%s\" frcol=\"%s\" chcol=\"%s\" bgcol=\"%s\" chsz=\"%d\" dlen=\"0\" framedisp=\"%s\" namedisp=\"%s\""
		 " pictdisp=\"%s\" roledisp=\"%s\" typedisp=\"%s\" updatedisp=\"%s\" hidden=\"false\" width=\"%d\" height=\"%d\""
		 " autoopen=\"false\" scrollx=\"0\" scrolly=\"0\" zoomratio=\"1\"",
		 ts, vs, w, h, tb, fr, ch, bg, ( v->chsz > 0 ) ? v->chsz : 14,
		 ( disp & 0x10 ) ? "true" : "false", ( disp & 0x01 ) ? "true" : "false",
		 ( disp & 0x20 ) ? "true" : "false", ( disp & 0x02 ) ? "true" : "false",
		 ( disp & 0x04 ) ? "true" : "false", ( disp & 0x08 ) ? "true" : "false", w, h);
	ct_buf_grow(&b, 1024, grow);
	ct_put(&b, el);
	if ( d != NULL ) ct_drop_words(&b, d, i);
	ct_put(&b, "/>");
	if ( b.fail ) {
		free(b.p);
		return NULL;
	}
	*p_len = b.n;
	return b.p;
}

UB *link_el_from_drop( CONST T_OBDROP *d, INT i, INT *p_len )
{
	return link_el(&d->v[i], d, i, p_len);
}

/* A link to a new object, as a link of the program writes it */
static INT link_new_el( CONST TS_UUID *u, UB *out, INT max )
{
	T_OBDROPV	v;
	UB		*el;
	INT		n = 0;

	memset(&v, 0, sizeof(v));
	v.target = *u;
	v.right = LINK_W;
	v.bottom = LINK_H;
	v.frcol = v.chcol = v.tbcol = v.bgcol = 0xFFFFFFFFU;
	el = link_el(&v, NULL, 0, &n);
	if ( el == NULL || n >= max ) {
		free(el);
		return 0;
	}
	memcpy(out, el, (size_t)n + 1);
	free(el);
	return n;
}

/* ---------------------------------------------------------------- carried out of the window */

void carry_link_out( INT x0, INT y0, BOOL twice )
{
	T_TVCARRY	r;
	MLINK		k;

	if ( !mlink_hand(&k) ) return;
	if ( tv_vop_carry_out(vop(), &k.l, 1, NULL, x0, y0, twice, NULL, &r) >= E_OK && r.moved ) {
		(void)mc_set(&g_db, cur_card(), g_field, NULL, 0);
		g_link_on = FALSE;
		g_changed = TRUE;
	}
	mlink_free(&k);
	redraw_all();
}

/* A new object beside the database: its metadata, its record 0 */
static ER obj_make( CONST char *name, CONST char *app, CONST char *appname, CONST UB *rec, INT len, TS_UUID *p_u )
{
	T_OBCRE	c;
	char	json[900], qn[600];
	INT	recno = -1, i, q = 0;
	ER	er;
	ID	k;

	/*
	 * The name as a string of JSON: the person may have put " or \ or a
	 * control in it. A character begun is ended, so that a long name is
	 * cut between characters.
	 */
	for ( i = 0; name[i] != 0 && ( q < (INT)sizeof(qn) - 7 || ( (UB)name[i] & 0xC0 ) == 0x80 ); i++ ) {
		UB	ch = (UB)name[i];

		if ( ch == '"' || ch == '\\' ) {
			qn[q++] = '\\';
			qn[q++] = (char)ch;
		} else if ( ch < 0x20 ) {
			q += snprintf(qn + q, sizeof(qn) - (size_t)q, "\\u%04x", ch);
		} else {
			qn[q++] = (char)ch;
		}
	}
	qn[q] = 0;
	snprintf(json, sizeof(json),
		 "{\"name\":\"%s\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
		 "\"editable\":true,\"deletable\":true,\"readable\":true,"
		 "\"applist\":{\"%s\":{\"name\":\"%s\",\"defaultOpen\":true}}}", qn, app, appname);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	c.near = g_obj;
	er = ob_cre_obj(&c, p_u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(p_u, OB_OP_R | OB_OP_W | OB_O_EXCL);
	if ( k <= 0 ) {
		(void)ob_del_obj(p_u);
		return (ER)k;
	}
	er = ob_apd_rec(k, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = rec_write(k, recno, rec, len);
	ob_cls_obj(k);
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/* A link to an object put in the tray, as a figure of it */
static ER tray_link( CONST TS_UUID *u, CONST UB *name )
{
	UB	el[1024];
	CTLNK	l;
	CTBUF	b;
	T_TRREC	r;
	INT	n = link_new_el(u, el, sizeof(el));
	ER	er;

	if ( n <= 0 ) return E_NOMEM;
	l.el = el;
	l.len = n;
	l.name = name;
	out_open(&b, 4096);			/* the name whole */
	(void)ct_frag(&b, &l, 1);
	if ( b.fail ) {
		free(b.p);
		return E_NOMEM;
	}
	memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = b.p;
	r.size = b.n;
	er = tr_psh_dat(&r, 1, name);
	free(b.p);
	return er;
}

void carry_rows_out( INT from, INT to )
{
	CTBUF	b, d;
	TS_UUID	u;
	T_DTREQ	rq;
	T_DTANS	an;
	char	s[120], *name;
	ER	er;
	UINT	seq;

	out_open(&b, 64 * 1024);
	mc_out_rows(&b, &g_db, from, to, TRUE, 0);
	out_open(&d, b.n * 2 + 1024);
	name = name_with(g_name, "のカード");
	if ( !b.fail ) mc_text_doc(&d, b.p, b.n, (CONST UB *)( ( name != NULL ) ? name : "" ));
	if ( name == NULL || b.fail || d.fail ) {
		free(b.p);
		free(d.p);
		free(name);
		warn("カードを運べません。", "メモリが足りません。");
		return;
	}
	free(b.p);
	/* the rows go as a text of their own, whose link is put where the hand lets go */
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_CARRY;
	rq.recno = -1;
	rq.look.w = LINK_W;
	rq.look.h = LINK_H;
	rq.look.frcol = rq.look.chcol = rq.look.tbcol = rq.look.bgcol = 0xFFFFFFFFU;
	er = ask_desktop(&rq, &an, 30 * 60 * 1000);
	if ( er < E_OK ) {
		free(d.p);
		free(name);
		redraw_all();
		return;
	}
	seq = rq.seq;
	er = obj_make(name, "basic-text-editor", "基本文章編集", d.p, d.n, &u);
	free(d.p);
	free(name);
	if ( er < E_OK ) return;
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_PLACE;
	rq.target = u;
	rq.recno = -1;
	rq.carry = seq;
	rq.look.w = LINK_W;
	rq.look.h = LINK_H;
	rq.look.frcol = rq.look.chcol = rq.look.tbcol = rq.look.bgcol = 0xFFFFFFFFU;
	er = ask_desktop(&rq, &an, 10 * 60 * 1000);
	if ( er < E_OK ) (void)ob_del_obj(&u);
	snprintf(s, sizeof(s), "rows carried %d..%d (%d)", from + 1, to + 1, (INT)er);
	note(s);
	redraw_all();
}

/* ---------------------------------------------------------------- reading in */

/* A text of record 1 (a file taken in) as UTF-8, whatever its code; NULL none */
static UB *file_text( CONST TS_UUID *u, UD size, INT *p_len )
{
	ID	k = ob_opn_obj(u, OB_OP_R);
	UB	*raw, *t;
	INT	n = 0;
	SZ	tn;

	*p_len = 0;
	if ( k <= 0 ) return NULL;
	raw = rec_read(k, 1, size, &n);
	ob_cls_obj(k);
	if ( raw == NULL ) return NULL;
	t = malloc((size_t)n * 3 + 8);
	if ( t != NULL ) {
		INT	bad = 0, enc = txc_detect(raw, n);

		tn = txc_to_utf8(enc, raw, n, t, (SZ)n * 3 + 4, &bad);
		if ( tn < 0 ) tn = 0;
		t[tn] = 0;
		*p_len = (INT)tn;
	}
	free(raw);
	return t;
}

INT import_obj( CONST TS_UUID *u, INT at )
{
	RECS	s;
	INT	r = 0;
	ER	er;

	if ( memcmp(u, &g_obj, sizeof(*u)) == 0 ) return 0;
	er = recs_read(u, &s);
	if ( er < E_OK ) return er;
	if ( s.rs.r[MC_SUB_FORMAT] != NULL ) {
		MCDB	*src = malloc(sizeof(MCDB));

		if ( src != NULL ) {
			mc_init(src);
			if ( mc_read(src, &s.rs) != E_PAR ) r = mc_in_db(&g_db, src, at);
			mc_clear(src);
			free(src);
		}
	} else if ( s.rs.x != NULL && strstr((CONST char *)s.rs.x, "<calcPos") != NULL ) {
		CXSHEET	*sh = malloc(sizeof(CXSHEET));

		if ( sh != NULL ) {
			cx_init(sh);
			if ( cx_read(sh, s.rs.x, s.rs.xn) >= E_OK ) {
				cx_order(sh);
				r = mc_in_sheet(&g_db, sh, at);
			}
			cx_free_all(sh);
			free(sh);
		}
	} else {
		UB	*t = NULL;
		INT	n = 0;

		if ( s.r1 >= 0 && s.r1size > 0 ) t = file_text(u, s.r1size, &n);
		if ( t == NULL && s.rs.x != NULL ) {
			t = malloc((size_t)s.rs.xn + 8);
			if ( t != NULL ) n = mc_doc_text(s.rs.x, s.rs.xn, t, s.rs.xn + 8);
		}
		if ( t != NULL ) r = mc_in_text(&g_db, t, n, at, MC_IN_AUTO);
		free(t);
	}
	recs_free(&s);
	if ( r > 0 ) g_changed = TRUE;
	return r;
}

/*
 * The tray whole (tr_get_stsv), malloc'd: asked with room for what it
 * said it takes, again while a set put in meanwhile makes it more
 */
static T_TRSTSV *tray_stsv( void )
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

/* ---------------------------------------------------------------- the tray */

static BOOL hand_kinds( UINT *p_kinds )
{
	T_TRSTSV *s = tray_stsv();
	BOOL	yes = FALSE;

	if ( s != NULL && s->hand > 0 && s->hand <= s->nlevel ) {
		*p_kinds = s->set[s->hand].kinds;
		yes = TRUE;
	}
	free(s);
	return yes;
}

BOOL tray_has( void )
{
	UINT	k = 0;

	return (BOOL)( hand_kinds(&k) && ( k & ( 1U << TR_TAD ) ) != 0 );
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

/* The xmlTAD fragment of the set in hand, read whole */
static UB *tray_frag( INT *p_len )
{
	T_TRINF	inf;
	UB	*buf;
	SZ	asz = 0;
	INT	i;

	*p_len = 0;
	for ( i = 0; ; i++ ) {	/* to the last record of the set: tr_ref_rec ends it */
		if ( tr_ref_rec(TR_HAND, i, &inf) < E_OK ) return NULL;
		if ( inf.kind == TR_TAD && inf.size > 0 && inf.size < 0x7FFFFFF0 ) break;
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

static ER push_text( CONST UB *t, INT n, CONST char *name )
{
	CTBUF	b;
	T_TRREC	r;
	ER	er;

	out_open(&b, n * 2 + 256);
	mc_text_doc(&b, t, n, NULL);
	if ( b.fail ) {
		free(b.p);
		return E_NOMEM;
	}
	memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = b.p;
	r.size = b.n;
	er = tr_psh_dat(&r, 1, (CONST UB *)name);
	free(b.p);
	return er;
}

void tray_copy_field( BOOL cut )
{
	MCCARD	*c = cur_card();
	INT	f = g_field;
	char	s[80];
	ER	er;

	ed_commit();
	if ( c == NULL || f < 0 || f >= g_db.nf || mc_get(c, f) == NULL ) {
		say("トレーへ入れるデータがありません");
		return;
	}
	if ( g_db.f[f].type == MC_T_LINK ) {
		CTLNK	l;
		CTBUF	b;
		T_TRREC	r;

		l.el = mc_get(c, f);
		l.len = (INT)strlen((CONST char *)l.el);
		l.name = (CONST UB *)"";
		out_open(&b, l.len + 1024);
		(void)ct_frag(&b, &l, 1);
		memset(&r, 0, sizeof(r));
		r.kind = TR_TAD;
		r.data = b.p;
		r.size = b.n;
		er = b.fail ? E_NOMEM : tr_psh_dat(&r, 1, (CONST UB *)"仮身1個");
		free(b.p);
	} else {
		CONST UB	*v = mc_get(c, f);	/* a text or a number: what it holds, whole */

		er = push_text(v, (INT)strlen((CONST char *)v), (CONST char *)v);
	}
	if ( er < E_OK ) {
		say("トレーに入れられませんでした");
		return;
	}
	if ( cut ) {
		(void)mc_set(&g_db, c, f, NULL, 0);
		g_changed = TRUE;
		g_link_on = FALSE;
	}
	snprintf(s, sizeof(s), "%s field %d", cut ? "cut" : "copied", f + 1);
	note(s);
	say(cut ? "トレーへ移動しました" : "トレーへ複写しました");
	redraw_all();
}

void tray_paste_field( BOOL take )
{
	MCCARD	*c = cur_card();
	INT	f = g_field, len = 0;
	UB	*x;
	char	s[80];

	if ( c == NULL || f < 0 || f >= g_db.nf ) {
		say("項目を選んでから複写してください");
		return;
	}
	x = tray_frag(&len);
	if ( x == NULL ) {
		say("トレーに複写できるものがありません");
		return;
	}
	if ( g_db.f[f].type == MC_T_LINK ) {
		CTEL	el[1];

		if ( ct_links(x, len, el, 1) > 0 ) {
			UB	*tmp = malloc((size_t)el[0].len + 256);
			CTSET	set[1];
			CTBUF	b;
			char	vs[TS_UUID_STRLEN + 1];
			TS_UUID	vid;

			if ( tmp != NULL ) {
				new_vobjid(&vid);
				ct_uuid_str(&vid, vs);
				set[0].name = "vobjid";
				set[0].value = (CONST UB *)vs;
				ct_buf(&b, tmp, el[0].len + 256);
				ct_link_edit(&b, x + el[0].at, el[0].len, set, 1);
				if ( !b.fail ) {
					ed_commit();
					(void)mc_set(&g_db, c, f, b.p, b.n);
					g_changed = TRUE;
				}
				free(tmp);
			}
		} else {
			say("仮身の項目には仮身だけを入れられます");
			free(x);
			return;
		}
	} else {
		UB	*t = malloc((size_t)len + 8);
		INT	n, e;

		if ( t == NULL ) {
			free(x);
			return;
		}
		n = mc_doc_text(x, len, t, len + 8);
		for ( e = 0; e < n && t[e] != '\n'; e++ ) {
			if ( t[e] == '\t' ) t[e] = ' ';
		}
		if ( ed_on() && ( ed_kind() == ED_VALUE || ed_kind() == ED_COND ) ) {
			ed_insert(t, e);
		} else if ( mc_set(&g_db, c, f, t, e) < E_OK ) {
			warn("数値として読めない値です。", NULL);
		} else {
			g_changed = TRUE;
		}
		free(t);
	}
	free(x);
	if ( take ) (void)tr_del_dat(TR_HAND);
	snprintf(s, sizeof(s), "pasted field %d", f + 1);
	note(s);
	say(take ? "トレーから移動しました" : "トレーから複写しました");
	redraw_all();
}

void tray_copy_rows( INT from, INT to )
{
	CTBUF	b;
	char	s[80];
	INT	n = ( from < 0 ) ? mc_count(&g_db) : to - from + 1;

	out_open(&b, 64 * 1024);
	mc_out_rows(&b, &g_db, from, to, TRUE, 0);
	snprintf(s, sizeof(s), "カード%d枚", n);
	if ( b.fail ) say("メモリが足りないため、トレーに入れられませんでした");
	else if ( push_text(b.p, b.n, s) < E_OK ) say("トレーに入れられませんでした");
	else say("トレーへ複写しました");
	free(b.p);
	snprintf(s, sizeof(s), "rows copied %d", n);
	note(s);
}

void tray_paste_rows( BOOL take )
{
	INT	len = 0, k, n = 0, at = cur_index() + 1;
	UB	*x = tray_frag(&len);
	CTEL	*el;
	char	s[80];

	if ( x == NULL ) {
		say("トレーに複写できるものがありません");
		return;
	}
	k = ct_links(x, len, NULL, 0);		/* the links, as many as there are */
	el = malloc(sizeof(CTEL) * (size_t)( k + 1 ));
	k = ( el != NULL ) ? ct_links(x, len, el, k) : 0;
	if ( k > 0 ) {
		/* links: the objects they point at read in as cards */
		INT	i;

		for ( i = 0; i < k; i++ ) {
			TS_UUID	u;

			if ( !ct_target(x + el[i].at, el[i].len, &u) ) continue;
			{
				INT	r = import_obj(&u, at);

				if ( r > 0 ) {
					n += r;
					at += r;
				}
			}
		}
	} else {
		UB	*t = malloc((size_t)len + 8);

		if ( t != NULL ) {
			INT	tn = mc_doc_text(x, len, t, len + 8);

			n = mc_in_rows(&g_db, t, tn, at);
			free(t);
		}
	}
	free(el);
	free(x);
	if ( n > 0 ) {
		g_changed = TRUE;
		if ( take ) (void)tr_del_dat(TR_HAND);
		show_card(mc_pos(&g_db, cur_index() + 1 < g_db.n ? cur_index() + 1 : cur_index()));
	}
	snprintf(s, sizeof(s), "rows pasted %d", n);
	note(s);
	snprintf(s, sizeof(s), "%d 枚のカードを読み込みました", n > 0 ? n : 0);
	say(s);
	redraw_all();
}

/* ---------------------------------------------------------------- written out */

ER export_obj( INT form, CONST UB *name )
{
	TS_UUID	u;
	CTBUF	b;
	ER	er;
	char	s[160];

	out_open(&b, 64 * 1024);
	switch ( form ) {
	case EX_MCARD:
		{
			WRECS	w;
			ID	k;
			INT	sub;

			er = wrecs_make(&w, name, TRUE);
			if ( er >= E_OK ) er = obj_make((CONST char *)name, "tessronos-microcard", "マイクロカード", w.x, w.xn, &u);
			if ( er >= E_OK && ( k = ob_opn_obj(&u, OB_OP_R | OB_OP_W | OB_O_EXCL) ) > 0 ) {
				for ( sub = MC_SUB_FORMAT; sub < MC_SUBS && er >= E_OK; sub++ ) {
					INT	r = -1;

					if ( w.n[sub] == 0 ) continue;
					er = ob_apd_rec(k, MC_RT, (UINT)sub, &r);
					if ( er < E_OK ) er = ob_apd_rec(k, OB_RT_SYSDATA, (UINT)sub, &r);
					if ( er >= E_OK ) er = rec_write(k, r, w.bin[sub], w.n[sub]);
				}
				ob_cls_obj(k);
				if ( er >= E_OK && !g_autoref ) {
					/* its links count their objects */
					TS_UUID	*now;
					INT	n = links_now(&now), i;

					for ( i = 0; i < n; i++ ) (void)ob_lnk_obj(&now[i]);
					free(now);
				}
			}
			wrecs_free(&w);
		}
		break;
	case EX_AT:
	case EX_CSV:
		{
			CTBUF	tb;

			out_open(&tb, 64 * 1024);
			if ( form == EX_AT ) mc_out_at(&tb, &g_db, TRUE);
			else mc_out_rows(&tb, &g_db, -1, -1, TRUE, MC_OUT_HEAD | MC_OUT_CSV | MC_OUT_QUOTE);
			if ( !tb.fail ) mc_text_doc(&b, tb.p, tb.n, name);
			er = ( tb.fail || b.fail ) ? E_NOMEM : obj_make((CONST char *)name, "basic-text-editor", "基本文章編集", b.p, b.n, &u);
			free(tb.p);
		}
		break;
	case EX_SHEET:
		{
			CXSHEET	*sh = malloc(sizeof(CXSHEET));

			if ( sh == NULL ) {
				free(b.p);
				return E_NOMEM;
			}
			cx_init(sh);
			mc_out_sheet(sh, &g_db, TRUE);
			cx_order(sh);
			cx_write(&b, sh, name, NULL, NULL);
			cx_free_all(sh);
			free(sh);
			er = b.fail ? E_NOMEM : obj_make((CONST char *)name, "basic-calc-editor", "基本表計算", b.p, b.n, &u);
		}
		break;
	default:
		free(b.p);
		return E_PAR;
	}
	free(b.p);
	if ( er < E_OK ) return er;
	(void)tray_link(&u, name);
	snprintf(s, sizeof(s), "exported %d %s", form, (char *)name);
	note(s);
	snprintf(s, sizeof(s), "「%s」に書き出しました。仮身をトレーに入れました", (char *)name);
	say(s);
	return E_OK;
}

/* ---------------------------------------------------------------- 差し込み */

/*
 * The layouts: the objects of the layout cabinet's links, as many as it
 * has, with room for 'before' more ahead of them. The names (each as
 * long as it is) and objects are in memory of their own (layout_names_free
 * and free); -1, and NULL both, without it.
 */
INT layout_names( UB ***p_names, TS_UUID **p_objs, INT before )
{
	TS_UUID	cab, *objs;
	RECS	s;
	CTEL	*el = NULL;
	UB	**names;
	INT	n = 0, k = 0, i;
	BOOL	have = FALSE;

	*p_names = NULL;
	*p_objs = NULL;
	if ( g_db.layout != NULL && link_target(g_db.layout, &cab) && recs_read(&cab, &s) >= E_OK ) {
		have = TRUE;
		k = ( s.rs.x != NULL ) ? ct_links(s.rs.x, s.rs.xn, NULL, 0) : 0;
	}
	names = calloc((size_t)( before + k + 1 ), sizeof(UB *));
	objs = malloc(sizeof(TS_UUID) * (size_t)( before + k + 1 ));
	if ( k > 0 ) el = malloc(sizeof(CTEL) * (size_t)k);
	if ( names == NULL || objs == NULL || ( k > 0 && el == NULL ) ) {
		free(names);
		free(objs);
		free(el);
		if ( have ) recs_free(&s);
		return -1;
	}
	if ( k > 0 ) k = ct_links(s.rs.x, s.rs.xn, el, k);
	for ( i = 0; i < k; i++ ) {
		UB	*nm;

		if ( !ct_target(s.rs.x + el[i].at, el[i].len, &objs[before + n]) ) continue;
		nm = ui_obj_name(&objs[before + n]);		/* whole */
		if ( nm == NULL ) continue;
		if ( nm[0] == 0 ) {
			free(nm);
			continue;
		}
		names[before + n] = nm;
		n++;
	}
	free(el);
	if ( have ) recs_free(&s);
	*p_names = names;
	*p_objs = objs;
	return n;
}

/* The names layout_names made (n of them after the 'before' ahead) and the table */
void layout_names_free( UB **names, INT before, INT n )
{
	INT	i;

	if ( names == NULL ) return;
	for ( i = 0; i < n; i++ ) free(names[before + i]);
	free(names);
}

/* The pages put in one record: a text's one after another with a break between, a figure's down */
typedef struct {
	CTBUF	*b;
	INT	kind, w, h, n;
} OSINK;

static void os_start( void *arg, INT kind, INT w, INT h )
{
	OSINK	*o = arg;

	o->kind = kind;
	o->w = w;
	o->h = h;
	o->n = 0;
	ct_put(o->b, "<tad version=\"1.0\" encoding=\"UTF-8\">\n");
	ct_put(o->b, ( kind == MC_PG_FIG ) ? "<figure>\n" : "<document>\n");
}

static void os_page( void *arg, CONST UB *body, INT n )
{
	OSINK	*o = arg;

	if ( o->kind == MC_PG_FIG ) {
		mc_shift(o->b, body, n, 0, o->n * ( o->h + 40 ));
	} else {
		if ( o->n > 0 ) ct_put(o->b, "<p><pagebreak/></p>\n");
		ct_putn(o->b, body, n);
	}
	o->n++;
}

static void os_end( void *arg )
{
	OSINK	*o = arg;

	ct_put(o->b, ( o->kind == MC_PG_FIG ) ? "</figure>\n</tad>\n" : "</document>\n</tad>\n");
}

static void today( INT *y, INT *m, INT *d )
{
	CONST TS_UUID	clk = OB_UUID_CLOCK_INIT;
	UB		t[48];
	SZ		asz = 0;
	ID		k = ob_opn_obj(&clk, OB_OP_READ);

	*y = 2026;
	*m = 1;
	*d = 1;
	if ( k > 0 ) {
		if ( ob_rea_rec(k, 1, 0, t, sizeof(t) - 1, &asz) >= E_OK && asz >= 10 ) {
			t[asz] = 0;
			*y = atoi((char *)t);
			*m = atoi((char *)t + 5);
			*d = atoi((char *)t + 8);
		}
		ob_cls_obj(k);
	}
}

/* A page of the merge into the object the desktop prints from */
static ER prn_put( void *arg, CONST UB *xml, INT n )
{
	return ui_prn_page((T_UIPRN *)arg, xml, n);
}

/*
 * 印刷: the cards merged into the layout, page by page, into an object
 * of pages that the desktop is asked to print (DT_RQ_PRINT). The
 * desktop's panels say how; the file it writes goes on the desktop.
 */
/*
 * 印刷 asked of the desktop and not answered yet (ts/tvwork.h,
 * TV_PRINTS): the answer comes when 基本印刷 has printed or been put
 * away, and the window goes on being drawn and worked meanwhile
 */
static TV_PRINTS	g_prn;

static void printed( ER er, void *arg )
{
	char	s[48];

	snprintf(s, sizeof(s), "print answered %d", (INT)er);
	note(s);
}

BOOL print_event( CONST T_OBNTM *m )
{
	return tw_print_event(&g_prn, m);
}

void prints_drop( void )
{
	tw_print_drop(&g_prn);
}

ER merge_print( CONST UB *layout_name, BOOL one )
{
	UB		**names = NULL;
	TS_UUID		*objs = NULL;
	RECS		s;
	CONST UB	*x = NULL;
	INT		xn = 0, nl, k, n, *idx;
	MCMINFO		mi;
	MCPRINT		*p = mc_print_of(&g_db, layout_name);
	MCSINK		sink;
	MCPSINK		ps;
	T_UIPRN		*up = tw_print_room(&g_prn);
	UB		*work, *page;
	ER		er;
	char		line[160];
	BOOL		fig = FALSE;

	if ( up == NULL ) {
		say("前の印刷が終わってから印刷してください");
		return E_ABORT;
	}
	memset(&s, 0, sizeof(s));
	if ( layout_name[0] != 0 ) {
		nl = layout_names(&names, &objs, 0);
		if ( nl < 0 ) return E_NOMEM;
		for ( k = 0; k < nl && strcmp((char *)names[k], (CONST char *)layout_name) != 0; k++ ) ;
		if ( k == nl || recs_read(&objs[k], &s) < E_OK || s.rs.x == NULL ) {
			layout_names_free(names, 0, nl);
			free(objs);
			recs_free(&s);
			return E_NOEXS;
		}
		layout_names_free(names, 0, nl);
		free(objs);
		x = s.rs.x;
		xn = s.rs.xn;
		fig = (BOOL)( strstr((CONST char *)x, "<figure") != NULL );
	}
	idx = malloc(sizeof(INT) * (size_t)( g_db.n + 1 ));
	work = malloc(256 * 1024);		/* the first room for a page: a longer one is made larger */
	page = malloc(256 * 1024 + 4096);
	if ( idx == NULL || work == NULL || page == NULL ) {
		free(idx);
		free(work);
		free(page);
		recs_free(&s);
		return E_NOMEM;
	}
	er = ui_prn_open(up, &g_obj);
	if ( er >= E_OK ) {
		n = mc_targets(&g_db, one, g_cur, idx, g_db.n);
		memset(&mi, 0, sizeof(mi));
		mi.name = ui_obj_name(&g_obj);		/* whole; NULL: %N puts nothing */
		today(&mi.y, &mi.m, &mi.d);
		mi.pages = mc_pages(&g_db, p, fig, (BOOL)( x == NULL ), n);
		mc_prn_sink(&sink, &ps, p, page, 256 * 1024 + 4096, prn_put, up);
		er = mc_merge(&g_db, p, x, xn, idx, n, &mi, &sink, work, 256 * 1024);
		free(mi.name);
		if ( er >= E_OK && ps.er < E_OK ) er = ps.er;
		if ( er >= E_OK ) er = ui_prn_ready(up);
		snprintf(line, sizeof(line), "print %s cards %d pages %d (%d)",
			 layout_name[0] ? (CONST char *)layout_name : "list", n, ps.pages, (INT)er);
		note(line);
		if ( er >= E_OK ) {
			T_DTREQ	rq;

			memset(&rq, 0, sizeof(rq));
			rq.req = DT_RQ_PRINT;
			rq.target = up->obj;
			(void)dq_part(&g_dq, DT_TAIL_NAME, g_name, -1);
			/* the person works the desktop's panels: answered whenever that ends */
			er = dq_print(&g_dq, &g_prn, up, &rq, &g_cw.win, g_port, printed, NULL);
			if ( er >= E_OK ) note("print asked");
			else {
				snprintf(line, sizeof(line), "print answered %d", (INT)er);
				note(line);
			}
		} else {
			ui_prn_close(up);
		}
	}
	free(idx);
	free(work);
	free(page);
	recs_free(&s);
	return er;
}

ER merge_obj( CONST UB *layout_name, BOOL one )
{
	UB		**names = NULL;
	TS_UUID		*objs = NULL, u;
	RECS		s;
	CONST UB	*x = NULL;
	INT		xn = 0, nl, k, n, *idx;
	MCMINFO		mi;
	MCPRINT		*p = mc_print_of(&g_db, layout_name);
	OSINK		o;
	MCSINK		sink;
	CTBUF		b;
	UB		*work;
	ER		er;
	char		*name, line[160];
	BOOL		fig = FALSE;

	memset(&s, 0, sizeof(s));
	if ( layout_name[0] != 0 ) {
		nl = layout_names(&names, &objs, 0);
		if ( nl < 0 ) return E_NOMEM;
		for ( k = 0; k < nl && strcmp((char *)names[k], (CONST char *)layout_name) != 0; k++ ) ;
		if ( k == nl || recs_read(&objs[k], &s) < E_OK || s.rs.x == NULL ) {
			layout_names_free(names, 0, nl);
			free(objs);
			recs_free(&s);
			return E_NOEXS;
		}
		layout_names_free(names, 0, nl);
		free(objs);
		x = s.rs.x;
		xn = s.rs.xn;
		fig = (BOOL)( strstr((CONST char *)x, "<figure") != NULL );
	}
	idx = malloc(sizeof(INT) * (size_t)( g_db.n + 1 ));
	work = malloc(256 * 1024);		/* the first room for a page: a longer one is made larger */
	if ( idx == NULL || work == NULL ) {
		free(idx);
		free(work);
		recs_free(&s);
		return E_NOMEM;
	}
	n = mc_targets(&g_db, one, g_cur, idx, g_db.n);
	memset(&mi, 0, sizeof(mi));
	mi.name = ui_obj_name(&g_obj);			/* whole; NULL: %N puts nothing */
	today(&mi.y, &mi.m, &mi.d);
	mi.pages = mc_pages(&g_db, p, fig, (BOOL)( x == NULL ), n);
	out_open(&b, 256 * 1024);		/* the merged object, made larger as it is written */
	o.b = &b;
	sink.arg = &o;
	sink.start = os_start;
	sink.page = os_page;
	sink.end = os_end;
	er = mc_merge(&g_db, p, x, xn, idx, n, &mi, &sink, work, 256 * 1024);
	free(mi.name);
	free(idx);
	free(work);
	recs_free(&s);
	if ( er >= E_OK && b.fail ) er = E_NOMEM;
	name = name_with(g_name, "の差し込み");
	if ( er >= E_OK && name == NULL ) er = E_NOMEM;
	if ( er >= E_OK ) {
		er = fig ? obj_make(name, "basic-figure-editor", "基本図形編集", b.p, b.n, &u)
			 : obj_make(name, "basic-text-editor", "基本文章編集", b.p, b.n, &u);
	}
	free(b.p);
	snprintf(line, sizeof(line), "merged %s cards %d pages %d (%d)", layout_name[0] ? (CONST char *)layout_name : "list", n,
		 mi.pages, (INT)er);
	note(line);
	if ( er < E_OK ) {
		free(name);
		return er;
	}
	(void)tray_link(&u, (CONST UB *)name);
	{
		T_DTREQ	rq;
		T_DTANS	an;

		memset(&rq, 0, sizeof(rq));
		rq.req = DT_RQ_OPEN;
		rq.target = u;
		rq.recno = -1;
		(void)ask_desktop(&rq, &an, 3000);
	}
	snprintf(line, sizeof(line), "差し込みの結果「%s」を作りました（%dページ）。仮身をトレーに入れました", name, mi.pages);
	free(name);
	say(line);
	return E_OK;
}
