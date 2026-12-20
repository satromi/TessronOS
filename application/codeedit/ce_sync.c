/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ce_sync.c
 *	コード編集: the files kept in step with their objects (design 11.36.7)
 *
 *	Each file open is watched (OB_E_CHANGE, OB_E_DELETE and OB_E_DETACH
 *	of its object, told to the main window's channel with the id
 *	CE_ID_FILE). A change of its attributes (record -1) is its count of
 *	links or its name; a change of a record does not say
 *	what changed, and the change serial it carries is shared by every
 *	object, so the file's record is read again and compared with what
 *	was last read or saved (its size and a sum of its bytes): the same
 *	bytes are the program's own save, or a change of the metadata alone,
 *	and nothing is done. Other bytes are read in at once when the file
 *	is not changed here; when it is, the person chooses (panel 4).
 *	An object no link points at any more (a 屑実身) has 「(削除)」 on its
 *	tag, and saving it makes a new object of the file's form in the box
 *	its link was in.
 *
 *	The window says it shows the place; the files of its tags are the
 *	other objects it shows (OB_WR_ALSO), written whole whenever one opens
 *	or closes. The desktop, opening one of them again, brings the window
 *	forward and tells the program which (DT_HOW_AGAIN on the channel of
 *	DT_RQ_TELL), and its tag is shown.
 *
 *	新たな実身に保存 asks the desktop (DT_RQ_SAVE_NEW) to copy the file
 *	under a name it asks for and to put a link to the copy after the
 *	file's link; the link is named by the box it is in and its vobjid,
 *	found in the box's record.
 */

#include "ce.h"
#include <ts/dtreq.h>
#include <ts/uuid.h>
#include "../dtask.h"
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

#define TELL_MS		10000		/* the desktop's answer to DT_RQ_TELL waited for */
#define SAVE_NEW_MS	( 30 * 60 * 1000 )	/* a person may take a while to name the copy */

LOCAL DTASK	desk_q;
LOCAL TS_UUID	told_ch;
LOCAL ID	told_port = 0;

EXPORT UW ce_sum( CONST UB *b, SZ n )
{
	UW	h = 2166136261U;
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		h ^= b[i];
		h *= 16777619U;
	}
	return h;
}

/* ---------------------------------------------------------------- the other objects shown */

EXPORT void ce_sync_also( void )
{
	TS_UUID	*t = NULL;
	SZ	asz = 0;
	INT	i, n = ( ce_nfiles < OB_ALSO_MAX ) ? ce_nfiles : OB_ALSO_MAX;
	ER	er;

	if ( ce_win.kw <= 0 ) return;
	if ( n > 0 ) {
		t = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)n);
		if ( t == NULL ) return;
		for ( i = 0; i < n; i++ ) t[i] = ce_files[i].u;
	}
	er = ob_wri_rec(ce_win.kw, OB_WR_ALSO, 0, t, sizeof(TS_UUID) * (SZ)n, &asz);
	free(t);
	DLOG(APP, "codeedit: also %d (%d)\n", n, (int)er);
	fflush(stdout);
}

/* ---------------------------------------------------------------- watching the files */

/* The object u watched for events, told to the main window's channel: its key, 0 when it cannot be */
LOCAL ID watch( CONST TS_UUID *u, UINT events )
{
	T_OBNTF	req;
	ID	k;

	/* told to one who may read its attributes: a key that reads no records keeps no writer out */
	k = ob_opn_obj(u, OB_OP_ATRRD);
	if ( k <= 0 ) return 0;
	memset(&req, 0, sizeof(req));
	req.events = events;
	req.id = CE_ID_FILE;
	if ( ob_ntf_evt(k, OB_REC_ANY, &req, ce_win.port) <= 0 ) {
		ob_cls_obj(k);
		return 0;
	}
	return k;
}

/*
 * The file's object: a link to it put in or taken out changes its count
 * of links, an attribute, and is told as a change of its attributes
 */
EXPORT void ce_sync_watch( CEFILE *f )
{
	if ( ce_win.port <= 0 ) return;
	if ( f->wkey <= 0 ) f->wkey = watch(&f->u, OB_E_CHANGE | OB_E_DELETE | OB_E_DETACH);
}

EXPORT void ce_sync_unwatch( CEFILE *f )
{
	if ( f->wkey > 0 ) ob_cls_obj(f->wkey);
	f->wkey = 0;
}

/* The file's record as it is now: its bytes (free them) and size; an error when it cannot be read */
LOCAL INT now_bytes( CONST CEFILE *f, UB **p_b )
{
	T_OBREF	ref;

	*p_b = NULL;
	if ( ob_ref_obj(&f->u, &ref) < E_OK ) return E_NOEXS;
	return ui_rec_all(&f->u, ( ref.nrec >= 2 ) ? 1 : 0, 0, p_b);
}

EXPORT BOOL ce_sync_outside( CEFILE *f, UW *p_sum, SZ *p_size )
{
	UB	*b;
	INT	n = now_bytes(f, &b);
	UW	s;

	if ( n < 0 ) return FALSE;
	s = ce_sum(b, n);
	free(b);
	if ( p_sum != NULL ) *p_sum = s;
	if ( p_size != NULL ) *p_size = n;
	return (BOOL)( s != f->sum || (SZ)n != f->ssize );
}

/* Whether no link points at the file's object any more, or the object is gone */
LOCAL BOOL is_gone( CONST CEFILE *f )
{
	T_OBREF	ref;

	return (BOOL)( ob_ref_obj(&f->u, &ref) < E_OK || ref.refcnt <= 0 );
}

EXPORT BOOL ce_sync_gone( CEFILE *f )
{
	BOOL	gone = is_gone(f);

	if ( gone != f->gone ) {
		f->gone = gone;
		DLOG(APP, "codeedit: %s %s\n", gone ? "gone" : "back", (char *)f->name);
		fflush(stdout);
		ce_tags();
		ce_draw();
	}
	return gone;
}

LOCAL INT file_of( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < ce_nfiles; i++ ) {
		if ( memcmp(&ce_files[i].u, u, sizeof(TS_UUID)) == 0 ) return i;
	}
	return -1;
}

EXPORT void ce_sync_event( CONST T_OBNTM *m )
{
	INT	i = file_of(&m->uuid), a;
	CEFILE	*f;
	BOOL	gone;
	UW	sum;
	SZ	size;
	CONST char *l[1];

	if ( i < 0 ) return;
	f = &ce_files[i];
	gone = ce_sync_gone(f);
	/* a change of its attributes (its count of links, its name) leaves the record as it was */
	if ( gone || m->recno < 0 || !ce_sync_outside(f, &sum, &size) ) return;
	ce_text_commit();
	if ( !ce_edit_dirty(f) ) {
		(void)ce_text_reload(i);
		return;
	}
	ce_text_show(i);
	l[0] = (CONST char *)f->name;
	a = ce_ask(CE_PN_CHANGED, l, 1);
	DLOG(APP, "codeedit: changed outside %s %d\n", (char *)f->name, a);
	fflush(stdout);
	if ( a == CE_CP_RELOAD ) {
		(void)ce_text_reload(i);
	} else {
		/* what is edited stays: the bytes now there are what saving will write over, unasked */
		f->sum = sum;
		f->ssize = size;
	}
}

/* ---------------------------------------------------------------- the desktop */

EXPORT void ce_sync_start( void )
{
	T_OBCRE	c;
	T_OBNTF	req;
	T_DTREQ	rq;
	T_DTANS	an;
	char	t[TS_UUID_STRLEN + 1];
	ER	er;

	dq_init(&desk_q);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &told_ch) < E_OK ) return;
	told_port = ob_opn_obj(&told_ch, OB_OP_READ | OB_OP_ATRRD | OB_O_NOWAIT);
	if ( told_port <= 0 ) {
		told_port = 0;
		(void)ob_del_obj(&told_ch);
		return;
	}
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = CE_ID_TOLD;
	(void)ob_ntf_evt(told_port, OB_REC_ANY, &req, ce_win.port);
	ts_uuid_text(&told_ch, t);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_TELL;
	rq.recno = -1;
	(void)dq_part(&desk_q, DT_TAIL_NAME, (CONST UB *)"tessronos-codeedit", -1);
	(void)dq_part(&desk_q, DT_TAIL_TEXT, (CONST UB *)t, -1);
	er = dq_ask(&desk_q, &rq, &an, &ce_win.win, TELL_MS);
	DLOG(APP, "codeedit: told on (%d)\n", (int)er);
	fflush(stdout);
}

EXPORT void ce_sync_told( void )
{
	static UB	*buf = NULL;
	static SZ	cap = 0;
	SZ		n;
	TS_UUID		none;

	if ( told_port <= 0 ) return;
	memset(&none, 0, sizeof(none));
	while ( ( n = dq_read(told_port, &buf, &cap, TMO_POL) ) >= (SZ)sizeof(T_DTANS) ) {
		CONST T_DTANS	*an = (CONST T_DTANS *)buf;

		if ( an->how != DT_HOW_AGAIN || memcmp(&an->into, &none, sizeof(none)) == 0 ) continue;
		/* a file of a tag opened again from the desktop: its tag shown */
		(void)ce_text_open(&an->into, NULL);
		DLOG(APP, "codeedit: again %s\n", ( ce_cur >= 0 ) ? (char *)ce_files[ce_cur].name : "-");
		fflush(stdout);
	}
}

EXPORT void ce_sync_end( void )
{
	INT	i;

	for ( i = 0; i < ce_nfiles; i++ ) ce_sync_unwatch(&ce_files[i]);
	if ( told_port > 0 ) {
		ob_cls_obj(told_port);
		(void)ob_del_obj(&told_ch);
	}
	told_port = 0;
	dq_free(&desk_q);
}

/* ---------------------------------------------------------------- 新たな実身に保存 */

/* The value of attribute name in the element from s to e: its start and length, -1 when it has none */
LOCAL INT attr_of( CONST char *s, CONST char *e, CONST char *name, CONST char **p_v )
{
	size_t		nl = strlen(name);
	CONST char	*p, *q;

	for ( p = s; p + nl + 2 < e; p++ ) {
		if ( ( p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' || p[-1] == '\r' )
		  && memcmp(p, name, nl) == 0 && p[nl] == '=' && p[nl + 1] == '"' ) {
			p += nl + 2;
			for ( q = p; q < e && *q != '"'; q++ ) ;
			*p_v = p;
			return (INT)( q - p );
		}
	}
	return -1;
}

/* The vobjid of the first link in the box's record that points at the file's object */
LOCAL ER vobjid_of( CONST CEFILE *f, TS_UUID *p_v )
{
	UB		*rec = NULL;
	INT		n = ui_rec_all(&f->parent, 0, 0, &rec);
	CONST char	*s, *e, *v;
	char		u[TS_UUID_STRLEN + 1];
	TS_UUID		t;
	INT		l;
	ER		er = E_NOEXS;

	if ( n < 0 ) return (ER)n;
	for ( s = (CONST char *)rec; er < E_OK && s != NULL && s < (CONST char *)rec + n; ) {
		s = strstr(s, "<link");
		if ( s == NULL ) break;
		e = strchr(s, '>');
		if ( e == NULL ) break;
		if ( attr_of(s + 5, e, "id", &v) >= TS_UUID_STRLEN ) {
			memcpy(u, v, TS_UUID_STRLEN);
			u[TS_UUID_STRLEN] = '\0';
			if ( ts_str_to_uuid(u, &t) >= E_OK && memcmp(&t, &f->u, sizeof(t)) == 0
			  && ( l = attr_of(s + 5, e, "vobjid", &v) ) == TS_UUID_STRLEN ) {
				memcpy(u, v, TS_UUID_STRLEN);
				u[TS_UUID_STRLEN] = '\0';
				er = ts_str_to_uuid(u, p_v);
			}
		}
		s = e + 1;
	}
	free(rec);
	return er;
}

EXPORT BOOL ce_sync_can_new( CONST CEFILE *f )
{
	return (BOOL)( f != NULL && f->has_parent && !f->gone );
}

EXPORT ER ce_sync_save_new( CEFILE *f )
{
	T_DTREQ	rq;
	T_DTANS	an;
	TS_UUID	v;
	char	p[TS_UUID_STRLEN + 1], vs[TS_UUID_STRLEN + 1], t[2 * ( TS_UUID_STRLEN + 1 )];
	ER	er;

	if ( !ce_sync_can_new(f) ) return E_NOEXS;
	er = vobjid_of(f, &v);
	if ( er < E_OK ) return er;
	ts_uuid_text(&f->parent, p);
	ts_uuid_text(&v, vs);
	snprintf(t, sizeof(t), "%s\t%s", p, vs);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_SAVE_NEW;
	rq.target = f->u;
	rq.recno = -1;
	(void)dq_part(&desk_q, DT_TAIL_TEXT, (CONST UB *)t, -1);
	er = dq_ask(&desk_q, &rq, &an, &ce_win.win, SAVE_NEW_MS);
	if ( er >= E_OK ) {
		char	nu[TS_UUID_STRLEN + 1];
		UB	*name = ce_file_name(&an.into);

		ts_uuid_text(&an.into, nu);
		DLOG(APP, "codeedit: saved as new %s %s\n", (char *)name, nu);
		fflush(stdout);
		free(name);
		(void)ce_tree_load();
	}
	return er;
}

/* ---------------------------------------------------------------- a file whose object went */

EXPORT ER ce_sync_remake( CEFILE *f )
{
	TS_UUID	box, nu;
	ER	er;

	if ( f->has_parent ) {
		box = f->parent;
	} else {
		box = ce_place;
	}
	er = ts_xf_create(f->name, &box, &nu);
	if ( er < E_OK && f->has_parent ) {
		/* the box it was in is gone as well: the place */
		box = ce_place;
		er = ts_xf_create(f->name, &box, &nu);
	}
	DLOG(APP, "codeedit: made anew %s (%d)\n", (char *)f->name, (int)er);
	fflush(stdout);
	if ( er < E_OK ) return er;
	ce_sync_unwatch(f);
	f->u = nu;
	f->parent = box;
	f->has_parent = TRUE;
	f->gone = FALSE;
	ce_sync_watch(f);
	ce_sync_also();
	return E_OK;
}
