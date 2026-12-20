/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_func.c
 *	For a program that offers functions of 〈機能〉 (ts/tvfunc.h,
 *	docs/design/10-display.md 10.11.4): the call read from the start-up
 *	argument or the channel, the window's object, content and queue of
 *	requests opened under the grant of the call, how far it has come,
 *	its end, and the items a running process puts on a window.
 *
 *	A program that says "once" is told its later calls at a channel of
 *	its own named with DT_RQ_TELL. That needs the program's id, which a
 *	process does not know of itself: it is read from the metadata of the
 *	program object the first call names (T_OBWFCALL.prog), once the call
 *	is taken. A program whose groups of calls the desktop closed before
 *	it started (sandbox "obj") opens neither that object nor the
 *	desktop's channel, and is then started anew with a T_DTFUNC for each
 *	call: everything here works from the start-up argument alone, and
 *	the channel is only a way of being told without being started again.
 *
 *	The notices this asks at the program's channel carry TF_NTF (T_OBNTM.
 *	id): the window's OB_E_DELETE, OB_E_FUNC of the windows the process
 *	put items on, and OB_E_CHANGE of the channel of DT_RQ_TELL. They are
 *	told apart by the event and the object (T_OBNTM.uuid).
 *
 *	A call says what it works on (T_DTFUNC.target): the letters
 *	selected, the whole content, or the real objects the links selected
 *	point at. For those the desktop, once it sees the call taken, gives
 *	the process a key of each in its messages (T_DTFNKEYS); tf_open takes
 *	them, and the process reads and writes the objects through them
 *	(tf_obj_read, tf_obj_write) without the right to open any other.
 *	tf_chars reads the characters of xmlTAD as the content's header
 *	counts them, a link one character standing for its name.
 */

#include <ts/tvport.h>
#include <ts/tvfunc.h>
#include <ts/proc.h>
#include <ts/uuid.h>

#define TF_NTF		0x7446		/* "tF": the notices asked here */
#define TF_TELL_MS	3000		/* the desktop's answer to DT_RQ_TELL waited for */
#define TF_META_MAX	4096		/* bytes of a program object's metadata read for its id */
#define TF_ID_MAX	64

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

/* The program's channel of DT_RQ_TELL: one for the process */
LOCAL BOOL	t_once;			/* tf_take was asked for a program that says "once" */
LOCAL BOOL	t_tried;		/* the channel was tried for (not again when it could not be) */
LOCAL TS_UUID	t_ch;
LOCAL ID	t_key;			/* to read; 0 none */
LOCAL ID	t_port;			/* the program's channel its notices go to */
LOCAL UB	*t_buf;
LOCAL SZ	t_cap;

/* The windows the process put items on (tf_add) */
typedef struct {
	TS_UUID	win;
	ID	key;			/* 0: a free entry */
	ID	nid;			/* OB_E_FUNC of OB_WR_FCALL at the program's channel */
	INT	items;
} TF_ON;

LOCAL TF_ON	t_on[OB_FN_ITEMS];

/* memcmp: the kernel has none of its own */
LOCAL INT same_bytes( CONST void *a, CONST void *b, SZ n )
{
	CONST UB	*x = (CONST UB *)a, *y = (CONST UB *)b;
	SZ		i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return ( x[i] < y[i] ) ? -1 : 1;
	}
	return 0;
}

LOCAL BOOL zero_uuid( CONST TS_UUID *u )
{
	CONST UB	*b = (CONST UB *)u;
	INT		i;

	for ( i = 0; i < (INT)sizeof(*u); i++ ) {
		if ( b[i] != 0 ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL same_uuid( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( same_bytes(a, b, sizeof(*a)) == 0 );
}

LOCAL void copy_code( UB *to, CONST UB *from, INT max )
{
	INT	i;

	for ( i = 0; i < max - 1 && from[i] != 0; i++ ) to[i] = from[i];
	to[i] = 0;
}

/* ---------------------------------------------------------------- the call */

/* "UUID<tab>call<tab>code" of DT_HOW_FUNC read into f: E_OK, E_PAR not one */
LOCAL ER take_text( TV_FUNC *f, CONST UB *s, SZ len )
{
	char	u[TS_UUID_STRLEN + 1];
	SZ	i = 0, at;
	INT	call = 0;
	BOOL	digits = FALSE;

	if ( s == NULL || len < TS_UUID_STRLEN + 2 ) {
		return E_PAR;
	}
	for ( i = 0; i < TS_UUID_STRLEN; i++ ) u[i] = (char)s[i];
	u[TS_UUID_STRLEN] = 0;
	if ( s[TS_UUID_STRLEN] != '\t' || ts_str_to_uuid(u, &f->win) < E_OK ) {
		return E_PAR;
	}
	for ( at = TS_UUID_STRLEN + 1; at < len && s[at] >= '0' && s[at] <= '9'; at++ ) {
		call = call * 10 + ( s[at] - '0' );
		digits = TRUE;
	}
	if ( !digits || at >= len || s[at] != '\t' ) {
		return E_PAR;
	}
	at++;
	for ( i = 0; at + i < len && s[at + i] != 0 && s[at + i] != '\t' && i < OB_FN_CODE_MAX - 1; i++ ) {
		f->code[i] = s[at + i];
	}
	f->code[i] = 0;
	f->call = call;
	if ( i == 0 || call <= 0 ) {
		return E_PAR;
	}
	/* what it works on and how many objects, after the code: none from a desktop that does not say them */
	at += i;
	while ( at < len && s[at] != 0 && s[at] != '\t' ) at++;
	if ( at < len && s[at] == '\t' ) {
		INT	v[2] = { 0, 0 }, k;

		for ( k = 0; k < 2 && at < len && s[at] == '\t'; k++ ) {
			for ( at++; at < len && s[at] >= '0' && s[at] <= '9'; at++ ) v[k] = v[k] * 10 + ( s[at] - '0' );
		}
		f->target = (UINT)v[0];
		f->nobj = v[1];
	}
	return E_OK;
}

/* What the call works on kept to what this library knows */
LOCAL void target_fit( TV_FUNC *f )
{
	if ( f->target > OB_FN_T_OBJS ) f->target = OB_FN_T_WHOLE;
	if ( f->target != OB_FN_T_OBJS || f->nobj < 0 ) f->nobj = 0;
	if ( f->nobj > DT_FN_OBJS_MAX ) f->nobj = DT_FN_OBJS_MAX;
}

EXPORT ER tf_take( TV_FUNC *f, CONST void *arg, SZ size, CONST T_DTANS *ans, ID port, BOOL once )
{
	ER	er = E_PAR;

	if ( f == NULL ) {
		return E_PAR;
	}
	knl_memset(f, 0, sizeof(*f));
	if ( arg != NULL ) {
		CONST T_DTFUNC	*a = (CONST T_DTFUNC *)arg;

		if ( size >= (SZ)DT_FUNC_SIZE_OLD && same_bytes(a->magic, DT_FUNC_MAGIC, sizeof(a->magic)) == 0
		  && a->call > 0 && !zero_uuid(&a->win) ) {
			f->win = a->win;
			f->call = a->call;
			copy_code(f->code, a->code, OB_FN_CODE_MAX);
			if ( size >= (SZ)sizeof(T_DTFUNC) ) {
				f->target = a->target;
				f->nobj = a->nobj;
			}
			er = ( f->code[0] != 0 ) ? E_OK : E_PAR;
		}
	} else if ( ans != NULL && ans->how == DT_HOW_FUNC ) {
		CONST UB	*t;
		SZ		tl = 0;

		/* the words in the tail of an answer read whole, else in its own field */
		t = dt_tail_get(dt_ans_tail(ans, size), ans->tailsz, DT_TAIL_TEXT, &tl);
		if ( t == NULL ) {
			t = ans->text;
			for ( tl = 0; tl < (SZ)sizeof(ans->text) && t[tl] != 0; tl++ ) ;
		}
		er = take_text(f, t, tl);
	}
	if ( er < E_OK ) {
		knl_memset(f, 0, sizeof(*f));
		return E_PAR;
	}
	target_fit(f);
	if ( once ) t_once = TRUE;
	if ( port > 0 ) t_port = port;
	return E_OK;
}

/* ---------------------------------------------------------------- DT_RQ_TELL */

/* The id of the program object prog (tessronos.program.id) into id: FALSE none to be read */
LOCAL BOOL prog_id( CONST TS_UUID *prog, char *id, INT max )
{
	UB	*m;
	SZ	got = 0;
	ID	k;
	INT	i, j, n;
	BOOL	yes = FALSE;

	k = ob_opn_obj(prog, OB_OP_ATRRD);
	if ( k <= 0 ) {
		return FALSE;
	}
	m = (UB *)Kmalloc(TF_META_MAX + 1);
	if ( m != NULL && ob_get_atr(k, m, TF_META_MAX, &got) >= E_OK ) {
		n = ( got > TF_META_MAX ) ? TF_META_MAX : (INT)got;
		m[n] = 0;
		/* "id" after "program": the program's own, not another object's */
		for ( i = 0; i + 9 <= n && same_bytes(m + i, "\"program\"", 9) != 0; i++ ) ;
		for ( ; i + 4 <= n && same_bytes(m + i, "\"id\"", 4) != 0; i++ ) ;
		for ( i += 4; i < n && ( m[i] == ' ' || m[i] == ':' || m[i] == '\t' || m[i] == '\n' || m[i] == '\r' ); i++ ) ;
		if ( i < n && m[i] == '"' ) {
			for ( i++, j = 0; i < n && m[i] != '"' && j < max - 1; i++, j++ ) id[j] = (char)m[i];
			id[j] = 0;
			yes = (BOOL)( i < n && m[i] == '"' && j > 0 );
		}
	}
	FREE(m);
	(void)ob_cls_obj(k);
	return yes;
}

/* DT_RQ_TELL asked of the desktop for the program id, the channel t_ch: its answer */
LOCAL ER ask_tell( CONST char *id )
{
	T_DTREQ	*rq;
	T_DTANS	an;
	T_OBCRE	c;
	TS_UUID	d, reply;
	char	ch[TS_UUID_STRLEN + 1];
	SZ	cap, asz = 0, il;
	ID	k, ka;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) {
		return E_NOEXS;
	}
	ts_uuid_text(&t_ch, ch);
	for ( il = 0; id[il] != 0; il++ ) ;
	cap = dt_tail_room(il) + dt_tail_room(TS_UUID_STRLEN);
	rq = (T_DTREQ *)Kcalloc(1, sizeof(T_DTREQ) + (SZ)cap);
	if ( rq == NULL ) {
		return E_NOMEM;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) {
		Kfree(rq);
		return E_NOMEM;
	}
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	if ( ka <= 0 ) {
		(void)ob_del_obj(&reply);
		Kfree(rq);
		return E_OBJ;
	}
	rq->req = DT_RQ_TELL;
	rq->seq = 1;
	rq->reply = reply;
	(void)dt_tail_put((UB *)( rq + 1 ), &rq->tailsz, cap, DT_TAIL_NAME, (CONST UB *)id, il);
	(void)dt_tail_put((UB *)( rq + 1 ), &rq->tailsz, cap, DT_TAIL_TEXT, (CONST UB *)ch, TS_UUID_STRLEN);
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, rq, (SZ)sizeof(T_DTREQ) + (SZ)rq->tailsz, &asz) : (ER)k;
	if ( k > 0 ) (void)ob_cls_obj(k);
	Kfree(rq);
	if ( er >= E_OK ) {
		knl_memset(&an, 0, sizeof(an));
		asz = 0;
		er = ob_rea_tmo(ka, 0, 0, &an, sizeof(an), &asz, TF_TELL_MS);
		/* an answer with a tail is longer than the structure: what it says is in the structure */
		if ( er == E_LIMIT && asz >= (SZ)sizeof(an) ) er = E_OK;
		if ( er >= E_OK ) er = an.er;
	}
	(void)ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/* The channel of DT_RQ_TELL made and named for the program of the call f has taken, once */
LOCAL void tell_open( TV_FUNC *f )
{
	T_OBWFCALL	*cs;
	T_OBCRE		c;
	T_OBNTF		n;
	TS_UUID		prog;
	char		id[TF_ID_MAX];
	SZ		got = 0;
	INT		i;
	BOOL		found = FALSE;

	if ( !t_once || t_tried || t_port <= 0 ) {
		return;
	}
	t_tried = TRUE;
	cs = (T_OBWFCALL *)Kcalloc(OB_FN_CALLS, sizeof(T_OBWFCALL));
	if ( cs == NULL ) {
		return;
	}
	if ( ob_rea_rec(f->wkey, OB_WR_FCALL, 0, cs, (SZ)sizeof(T_OBWFCALL) * OB_FN_CALLS, &got) >= E_OK ) {
		for ( i = 0; i < (INT)( got / (SZ)sizeof(T_OBWFCALL) ) && !found; i++ ) {
			if ( cs[i].call == f->call && !zero_uuid(&cs[i].prog) ) {
				prog = cs[i].prog;
				found = TRUE;
			}
		}
	}
	Kfree(cs);
	if ( !found || !prog_id(&prog, id, (INT)sizeof(id)) ) {
		return;				/* started anew with a T_DTFUNC for each call */
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &t_ch) < E_OK ) {
		return;
	}
	t_key = ob_opn_obj(&t_ch, OB_OP_READ | OB_OP_ATRRD | OB_O_NOWAIT);
	if ( t_key <= 0 ) {
		t_key = 0;
		(void)ob_del_obj(&t_ch);
		return;
	}
	knl_memset(&n, 0, sizeof(n));
	n.events = OB_E_CHANGE;
	n.id = TF_NTF;
	if ( ob_ntf_evt(t_key, OB_REC_ANY, &n, t_port) <= 0 || ask_tell(id) < E_OK ) {
		(void)ob_cls_obj(t_key);
		t_key = 0;
		(void)ob_del_obj(&t_ch);
	}
}

/* The next message at the channel of DT_RQ_TELL read whole: its size, or <= 0 none */
LOCAL SZ tell_read( void )
{
	SZ	asz = 0;
	ER	er;

	for ( ;; ) {
		if ( t_buf == NULL ) {
			t_cap = (SZ)sizeof(T_DTANS) + 256;
			t_buf = (UB *)Kmalloc((SZ)t_cap);
			if ( t_buf == NULL ) return E_NOMEM;
		}
		er = ob_rea_tmo(t_key, 0, 0, t_buf, t_cap, &asz, TMO_POL);
		if ( er == E_LIMIT && asz > t_cap ) {
			UB	*b = (UB *)Krealloc(t_buf, (SZ)asz);

			if ( b == NULL ) return E_NOMEM;
			t_buf = b;
			t_cap = asz;
			continue;
		}
		return ( er < E_OK ) ? (SZ)er : asz;
	}
}

/* ---------------------------------------------------------------- the window */

/* The window's content and its queue opened, under the grant of the call taken */
LOCAL ER content_open( TV_FUNC *f )
{
	SZ	got = 0;
	ER	er;

	knl_memset(&f->cont, 0, sizeof(f->cont));
	er = ob_rea_rec(f->wkey, OB_WR_CONTENT, 0, &f->cont, sizeof(f->cont), &got);
	if ( er < E_OK || got < (SZ)sizeof(f->cont) || zero_uuid(&f->cont.content) ) {
		return E_OBJ;			/* the window shows no content */
	}
	er = shc_open(&f->win, &f->rd);
	if ( er >= E_OK ) er = shc_snap(f->rd);
	if ( er < E_OK ) {
		return ( er == E_NOEXS ) ? E_NOEXS : E_OBJ;
	}
	/* no queue: the program takes no requests, and the function only reads */
	if ( !zero_uuid(&f->cont.reqq) && shc_req_open(f->rd, &f->rq) < E_OK ) f->rq = NULL;
	return E_OK;
}

/* One object of a T_DTFNKEYS taken into o: its keys held from here (closed when it cannot be) */
LOCAL void obj_take( TV_FNOBJ *o, CONST T_DTFNOBJ *d )
{
	knl_memset(o, 0, sizeof(*o));
	o->obj = d->obj;
	o->kind = d->kind;
	if ( d->key > 0 ) {
		o->key = d->key;
		if ( d->ckey > 0 ) (void)ob_cls_obj(d->ckey);
		if ( d->qkey > 0 ) (void)ob_cls_obj(d->qkey);
		return;
	}
	/* a failed shc_open_key has closed the key itself */
	if ( d->ckey <= 0 || shc_open_key(d->ckey, &o->rd) < E_OK ) {
		o->rd = NULL;
		if ( d->qkey > 0 ) (void)ob_cls_obj(d->qkey);
		return;
	}
	(void)shc_snap(o->rd);
	if ( d->qkey > 0 && shc_req_open_key(o->rd, d->qkey, &o->rq) < E_OK ) o->rq = NULL;
}

/*
 * The keys of the objects of a call of OB_FN_T_OBJS, from the desktop's
 * messages: those that came, in their order, in f->obj (f->nobj of them)
 */
LOCAL void keys_take( TV_FUNC *f )
{
	T_TSMSG		m;
	T_DTFNKEYS	k;
	TV_FNOBJ	*o;
	BOOL		*have;
	INT		want = f->nobj, got = 0, tries, i, n;

	f->nobj = 0;
	o = (TV_FNOBJ *)Kcalloc((SZ)want, sizeof(TV_FNOBJ));
	have = (BOOL *)Kcalloc((SZ)want, sizeof(BOOL));
	if ( o == NULL || have == NULL ) {
		FREE(o);
		FREE(have);
		o = NULL;
		have = NULL;
	}
	/* each message holds DT_FN_MSG_OBJS: a few more read for those of other kinds meanwhile */
	tries = ( want + DT_FN_MSG_OBJS - 1 ) / DT_FN_MSG_OBJS + 8;
	while ( got < want && tries-- > 0 && ts_rcv_msg(&m, TF_KEYS_MS) >= E_OK ) {
		if ( m.type != DT_FN_MSG || m.from != 0 || m.size < (SZ)sizeof(k) ) {
			continue;		/* not the kernel's keys: let go */
		}
		knl_memcpy(&k, m.body, sizeof(k));
		if ( k.call != f->call || k.first < 0 || k.n < 0 || k.n > DT_FN_MSG_OBJS ) {
			continue;
		}
		for ( i = 0; i < k.n; i++ ) {
			n = k.first + i;
			if ( o == NULL || n >= want || have[n] ) {
				/* no room, or not one asked: the keys let go at once */
				if ( k.obj[i].key > 0 ) (void)ob_cls_obj(k.obj[i].key);
				if ( k.obj[i].ckey > 0 ) (void)ob_cls_obj(k.obj[i].ckey);
				if ( k.obj[i].qkey > 0 ) (void)ob_cls_obj(k.obj[i].qkey);
				continue;
			}
			obj_take(&o[n], &k.obj[i]);
			have[n] = TRUE;
			got++;
		}
	}
	if ( o == NULL ) {
		return;
	}
	/* those that came, in their order */
	for ( i = 0, n = 0; i < want; i++ ) {
		if ( have[i] && ( o[i].key > 0 || o[i].rd != NULL ) ) o[n++] = o[i];
	}
	Kfree(have);
	f->obj = o;
	f->nobj = n;
}

LOCAL void objs_close( TV_FUNC *f )
{
	INT	i;

	for ( i = 0; f->obj != NULL && i < f->nobj; i++ ) {
		if ( f->obj[i].rq != NULL ) shc_req_close(f->obj[i].rq);
		if ( f->obj[i].rd != NULL ) shc_close(f->obj[i].rd);
		if ( f->obj[i].key > 0 ) (void)ob_cls_obj(f->obj[i].key);
	}
	FREE(f->obj);
	f->obj = NULL;
	f->nobj = 0;
}

EXPORT ER tf_obj_read( TV_FUNC *f, INT i, UB **p_buf, SZ *p_len )
{
	TV_FNOBJ	*o;
	UB		*b;
	SZ		need = 0, got = 0;
	ER		er;

	if ( p_buf == NULL ) {
		return E_PAR;
	}
	*p_buf = NULL;
	if ( p_len != NULL ) *p_len = 0;
	if ( f == NULL || f->obj == NULL || i < 0 || i >= f->nobj ) {
		return E_PAR;
	}
	o = &f->obj[i];
	if ( o->rd != NULL ) {
		(void)shc_snap(o->rd);
		er = shc_text(o->rd, 0, NULL, 0, &need);
	} else {
		er = ob_rea_rec(o->key, 0, 0, NULL, 0, &need);
	}
	if ( er < E_OK ) {
		return er;
	}
	b = (UB *)Kmalloc(need + 1);
	if ( b == NULL ) {
		return E_NOMEM;
	}
	er = ( o->rd != NULL ) ? shc_text(o->rd, 0, b, need + 1, &got) : ob_rea_rec(o->key, 0, 0, b, need, &got);
	if ( er < E_OK ) {
		Kfree(b);
		return er;
	}
	if ( got > need ) got = need;
	b[got] = 0;
	*p_buf = b;
	if ( p_len != NULL ) *p_len = got;
	return E_OK;
}

EXPORT ER tf_obj_write( TV_FUNC *f, INT i, CONST UB *buf, SZ len )
{
	if ( f == NULL || f->obj == NULL || i < 0 || i >= f->nobj || buf == NULL || len < 0 ) {
		return E_PAR;
	}
	if ( f->obj[i].key <= 0 ) {
		return E_OACV;			/* a window shows it: asked of its program instead */
	}
	return ob_rpl_rec(f->obj[i].key, 0, buf, len);
}

/* ---------------------------------------------------------------- the characters of xmlTAD */

/* Whether s (len bytes) begins with the word w */
LOCAL BOOL at_word( CONST UB *s, SZ len, CONST char *w )
{
	SZ	i;

	for ( i = 0; w[i] != 0; i++ ) {
		if ( i >= len || s[i] != (UB)w[i] ) return FALSE;
	}
	return TRUE;
}

/* Past the tag at s[i] ('<'), its quoted values with '>' in them read over */
LOCAL SZ past_tag( CONST UB *s, SZ i, SZ len )
{
	UB	q = 0;

	for ( i++; i < len; i++ ) {
		if ( q != 0 ) {
			if ( s[i] == q ) q = 0;
		} else if ( s[i] == '"' || s[i] == '\'' ) {
			q = s[i];
		} else if ( s[i] == '>' ) {
			return i + 1;
		}
	}
	return len;
}

/* The UTF-8 sequence at s[i] into *cp: the bytes it takes */
LOCAL SZ u8_at( CONST UB *s, SZ i, SZ len, UW *cp )
{
	SZ	k, n;
	UW	v;

	if ( s[i] < 0x80 ) {
		*cp = s[i];
		return 1;
	}
	n = ( s[i] >= 0xF0 ) ? 4 : ( s[i] >= 0xE0 ) ? 3 : ( s[i] >= 0xC0 ) ? 2 : 1;
	if ( i + n > len ) n = len - i;
	v = ( n == 4 ) ? ( s[i] & 0x07 ) : ( n == 3 ) ? ( s[i] & 0x0F ) : ( n == 2 ) ? ( s[i] & 0x1F ) : s[i];
	for ( k = 1; k < n; k++ ) v = ( v << 6 ) | ( s[i + k] & 0x3F );
	*cp = v;
	return n;
}

/* The character of xmlTAD text at s[i] into *cp: the bytes it takes (an entity, a UTF-8 sequence) */
LOCAL SZ char_at( CONST UB *s, SZ i, SZ len, UW *cp )
{
	SZ	k, n;
	UW	v = 0;

	if ( s[i] == '&' ) {
		for ( k = i + 1; k < len && k < i + 12 && s[k] != ';' && s[k] != '<' && s[k] != '&'; k++ ) ;
		if ( k < len && s[k] == ';' ) {
			n = k - i + 1;
			if ( at_word(s + i, len - i, "&amp;") ) *cp = '&';
			else if ( at_word(s + i, len - i, "&lt;") ) *cp = '<';
			else if ( at_word(s + i, len - i, "&gt;") ) *cp = '>';
			else if ( at_word(s + i, len - i, "&quot;") ) *cp = '"';
			else if ( at_word(s + i, len - i, "&apos;") ) *cp = '\'';
			else if ( i + 2 < k && s[i + 1] == '#' ) {
				BOOL	hex = (BOOL)( s[i + 2] == 'x' || s[i + 2] == 'X' );

				for ( k = i + ( hex ? 3 : 2 ); s[k] != ';'; k++ ) {
					UB	c = s[k];

					if ( c >= '0' && c <= '9' ) v = v * ( hex ? 16 : 10 ) + (UW)( c - '0' );
					else if ( hex && ( c | 0x20 ) >= 'a' && ( c | 0x20 ) <= 'f' ) v = v * 16 + (UW)( ( c | 0x20 ) - 'a' + 10 );
				}
				*cp = v;
			} else {
				*cp = '&';
			}
			return n;
		}
		*cp = '&';
		return 1;
	}
	return u8_at(s, i, len, cp);
}

EXPORT SZ tf_link_len( CONST UB *s, SZ len )
{
	SZ	e, i;

	if ( s == NULL || len < 6 || !at_word(s, len, "<link")
	  || !( s[5] == ' ' || s[5] == '\t' || s[5] == '\n' || s[5] == '\r' || s[5] == '/' || s[5] == '>' ) ) {
		return 0;
	}
	e = past_tag(s, 0, len);
	if ( e >= 2 && s[e - 2] == '/' ) {
		return e;			/* <link .../> */
	}
	/* <link ...>what it holds</link>: a link holds no link */
	for ( i = e; i + 7 <= len; i++ ) {
		if ( s[i] == '<' && at_word(s + i, len - i, "</link>") ) return i + 7;
	}
	return len;
}

/* The value of attribute name of the start tag at s (tag bytes): where it begins, its bytes in *p_n; -1 none */
LOCAL SZ attr_at( CONST UB *s, SZ tag, CONST char *name, SZ *p_n )
{
	SZ	i, nl, k;
	UB	q;

	for ( nl = 0; name[nl] != 0; nl++ ) ;
	for ( i = 1; i + nl + 2 < tag; i++ ) {
		if ( s[i] == '"' || s[i] == '\'' ) {
			/* a value: read over */
			for ( q = s[i++]; i < tag && s[i] != q; i++ ) ;
			continue;
		}
		if ( ( s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '\n' || s[i - 1] == '\r' )
		  && at_word(s + i, tag - i, name) ) {
			for ( k = i + nl; k < tag && ( s[k] == ' ' || s[k] == '\t' ); k++ ) ;
			if ( k >= tag || s[k] != '=' ) continue;
			for ( k++; k < tag && ( s[k] == ' ' || s[k] == '\t' ); k++ ) ;
			if ( k >= tag || ( s[k] != '"' && s[k] != '\'' ) ) continue;
			q = s[k++];
			for ( i = k; i < tag && s[i] != q; i++ ) ;
			*p_n = i - k;
			return k;
		}
	}
	return -1;
}

/* A code point put in buf (max bytes, a nought kept room for) as UTF-8, at *p_at */
LOCAL void put_utf8( UB *buf, INT max, INT *p_at, UW cp )
{
	UB	t[4];
	INT	n, k;

	if ( cp < 0x80 ) { t[0] = (UB)cp; n = 1; }
	else if ( cp < 0x800 ) { t[0] = (UB)( 0xC0 | ( cp >> 6 ) ); t[1] = (UB)( 0x80 | ( cp & 0x3F ) ); n = 2; }
	else if ( cp < 0x10000 ) {
		t[0] = (UB)( 0xE0 | ( cp >> 12 ) ); t[1] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
		t[2] = (UB)( 0x80 | ( cp & 0x3F ) ); n = 3;
	} else {
		t[0] = (UB)( 0xF0 | ( cp >> 18 ) ); t[1] = (UB)( 0x80 | ( ( cp >> 12 ) & 0x3F ) );
		t[2] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) ); t[3] = (UB)( 0x80 | ( cp & 0x3F ) ); n = 4;
	}
	if ( *p_at + n >= max ) {
		return;
	}
	for ( k = 0; k < n; k++ ) buf[(*p_at)++] = t[k];
}

/* The text of xmlTAD s (len bytes) put in buf as UTF-8, its entities as what they stand for, the tags left out */
LOCAL INT text_put( CONST UB *s, SZ len, UB *buf, INT max )
{
	SZ	i = 0;
	INT	at = 0;
	UW	cp;

	while ( i < len ) {
		if ( s[i] == '<' ) {
			i = past_tag(s, i, len);
			continue;
		}
		i += char_at(s, i, len, &cp);
		put_utf8(buf, max, &at, cp);
	}
	buf[at] = 0;
	return at;
}

EXPORT BOOL tf_link_obj( CONST UB *s, SZ len, TS_UUID *p_obj )
{
	SZ	tag, at, n = 0, i, b;
	char	u[TS_UUID_STRLEN + 1];

	if ( tf_link_len(s, len) == 0 || p_obj == NULL ) {
		return FALSE;
	}
	tag = past_tag(s, 0, len);
	at = attr_at(s, tag, "id", &n);
	if ( at < 0 ) {
		return FALSE;
	}
	/* "[machine/][volume/]UUID_record.xtad": the last part's UUID */
	for ( b = at, i = at; i < at + n; i++ ) {
		if ( s[i] == '/' ) b = i + 1;
	}
	if ( at + n - b < TS_UUID_STRLEN ) {
		return FALSE;
	}
	for ( i = 0; i < TS_UUID_STRLEN; i++ ) u[i] = (char)s[b + i];
	u[TS_UUID_STRLEN] = 0;
	return (BOOL)( ts_str_to_uuid(u, p_obj) >= E_OK );
}

EXPORT INT tf_link_name( CONST UB *s, SZ len, UB *buf, INT max )
{
	TS_UUID	u;
	SZ	e, tag, at, n = 0, asz = 0;
	INT	k;

	if ( buf == NULL || max <= 0 ) {
		return 0;
	}
	buf[0] = 0;
	e = tf_link_len(s, len);
	if ( e == 0 ) {
		return 0;
	}
	if ( tf_link_obj(s, e, &u) && ob_ref_nam(&u, buf, max - 1, &asz) >= E_OK && asz > 0 ) {
		k = ( asz < (SZ)max - 1 ) ? (INT)asz : max - 1;
		/* cut short at a whole letter */
		while ( k > 0 && k < (INT)asz && ( buf[k] & 0xC0 ) == 0x80 ) k--;
		buf[k] = 0;
		/* the size said counts the nought that ends the name */
		while ( k > 0 && buf[k - 1] == 0 ) k--;
		return k;
	}
	tag = past_tag(s, 0, e);
	at = attr_at(s, tag, "name", &n);
	if ( at >= 0 && n > 0 ) {
		return text_put(s + at, n, buf, max);
	}
	return ( tag < e ) ? text_put(s + tag, e - tag, buf, max) : 0;
}

EXPORT INT tf_chars( CONST UB *s, SZ len, UW from, UW to, UINT how, FP_TFPUT put, void *arg )
{
	SZ	i = 0, n;
	UW	at = 0, cp;
	INT	given = 0, k, nl;
	UB	name[256];

	while ( s != NULL && i < len ) {
		BOOL	in = (BOOL)( at >= from && ( to == 0 || at < to ) );

		if ( s[i] == '<' ) {
			n = tf_link_len(s + i, len - i);
			if ( n == 0 ) {
				i = past_tag(s, i, len);
				continue;
			}
			/* a link: one character, its name's letters in its place when asked */
			if ( in && ( how & TF_C_NAMES ) != 0 ) {
				nl = tf_link_name(s + i, n, name, (INT)sizeof(name));
				for ( k = 0; k < nl; ) {
					k += (INT)u8_at(name, (SZ)k, (SZ)nl, &cp);
					if ( put != NULL ) put(arg, cp);
					given++;
				}
			}
			i += n;
			at++;
			continue;
		}
		i += char_at(s, i, len, &cp);
		if ( in && cp != '\n' && cp != '\r' ) {
			if ( put != NULL ) put(arg, cp);
			given++;
		}
		at++;
	}
	return given;
}

EXPORT INT tf_links( CONST UB *s, SZ len, UW from, UW to, FP_TFLINK fn, void *arg )
{
	SZ	i = 0, n;
	UW	at = 0, cp;
	INT	other = 0;

	while ( s != NULL && i < len ) {
		BOOL	in = (BOOL)( at >= from && ( to == 0 || at < to ) );

		if ( s[i] == '<' ) {
			n = tf_link_len(s + i, len - i);
			if ( n == 0 ) {
				i = past_tag(s, i, len);
				continue;
			}
			if ( in && fn != NULL ) fn(arg, s + i, n);
			i += n;
			at++;
			continue;
		}
		i += char_at(s, i, len, &cp);
		if ( in && cp != '\n' && cp != '\r' ) other++;
		at++;
	}
	return other;
}

EXPORT ER tf_open( TV_FUNC *f, ID port )
{
	T_OBWFSET	s;
	T_OBNTF		n;
	SZ		got = 0;
	ER		er;

	if ( f == NULL || f->call <= 0 ) {
		return E_PAR;
	}
	if ( port > 0 ) t_port = port;
	f->wkey = ob_opn_obj(&f->win, OB_OP_R | OB_OP_W);
	if ( f->wkey <= 0 ) {
		er = ( f->wkey < 0 ) ? (ER)f->wkey : E_NOEXS;
		f->wkey = 0;
		return ( er == E_DLT ) ? E_NOEXS : er;
	}
	knl_memset(&s, 0, sizeof(s));
	s.call = f->call;
	s.op = OB_FN_TAKE;
	er = ob_wri_rec(f->wkey, OB_WR_FCALL, 0, &s, sizeof(s), &got);
	if ( er < E_OK ) {
		/* taken away (not taken in time), or another process's to take */
		(void)ob_cls_obj(f->wkey);
		f->wkey = 0;
		return E_NOEXS;
	}
	f->taken = TRUE;
	/* from here the call grants the window: its notices, its content and its queue */
	knl_memset(&n, 0, sizeof(n));
	n.events = OB_E_DELETE;
	n.id = TF_NTF;
	f->nid = ( port > 0 ) ? ob_ntf_evt(f->wkey, OB_REC_ANY, &n, port) : 0;
	if ( f->nid < 0 ) f->nid = 0;
	tell_open(f);
	er = content_open(f);
	/* the keys come whatever came of the content: taken, so that they are let go with the call */
	if ( f->target == OB_FN_T_OBJS && f->nobj > 0 ) keys_take(f);
	return er;
}

EXPORT void tf_step( TV_FUNC *f, INT done, INT total )
{
	T_OBWFSET	s;
	SZ		got = 0;

	if ( f == NULL || !f->taken || f->ended || f->wkey <= 0 ) {
		return;
	}
	knl_memset(&s, 0, sizeof(s));
	s.call = f->call;
	s.op = OB_FN_STEP;
	if ( total > 0 ) {
		if ( done < 0 ) done = 0;
		if ( done > total ) done = total;
		s.value = (INT)( (D)done * 1000 / total );
	} else {
		s.value = -1;
	}
	(void)ob_wri_rec(f->wkey, OB_WR_FCALL, 0, &s, sizeof(s), &got);
}

EXPORT void tf_end( TV_FUNC *f, ER er )
{
	T_OBWFSET	s;
	SZ		got = 0;

	if ( f == NULL ) {
		return;
	}
	if ( f->taken && !f->ended && f->wkey > 0 ) {
		knl_memset(&s, 0, sizeof(s));
		s.call = f->call;
		s.op = OB_FN_END;
		s.value = (INT)er;
		(void)ob_wri_rec(f->wkey, OB_WR_FCALL, 0, &s, sizeof(s), &got);
	}
	f->ended = TRUE;
	objs_close(f);
	if ( f->rq != NULL ) shc_req_close(f->rq);
	f->rq = NULL;
	if ( f->rd != NULL ) shc_close(f->rd);
	f->rd = NULL;
	if ( f->nid > 0 ) (void)ob_can_evt(f->nid);
	f->nid = 0;
	if ( f->wkey > 0 ) (void)ob_cls_obj(f->wkey);
	f->wkey = 0;
}

/*
 * The code of call on the window key k (OB_WR_FCALL) into code, and what
 * it works on: FALSE not there. An item's call is given no keys of
 * objects: it reads the letters selected, a link's name among them.
 */
LOCAL BOOL call_code( ID k, INT call, UB *code, UINT *p_target )
{
	T_OBWFCALL	*cs;
	SZ		got = 0;
	INT		i;
	BOOL		yes = FALSE;

	cs = (T_OBWFCALL *)Kcalloc(OB_FN_CALLS, sizeof(T_OBWFCALL));
	if ( cs == NULL ) {
		return FALSE;
	}
	if ( ob_rea_rec(k, OB_WR_FCALL, 0, cs, (SZ)sizeof(T_OBWFCALL) * OB_FN_CALLS, &got) >= E_OK ) {
		for ( i = 0; i < (INT)( got / (SZ)sizeof(T_OBWFCALL) ) && !yes; i++ ) {
			if ( cs[i].call == call ) {
				copy_code(code, cs[i].code, OB_FN_CODE_MAX);
				*p_target = ( cs[i].target <= OB_FN_T_OBJS ) ? cs[i].target : OB_FN_T_WHOLE;
				yes = TRUE;
			}
		}
	}
	Kfree(cs);
	return yes;
}

EXPORT INT tf_event( TV_FUNC *f, CONST T_OBNTM *m )
{
	INT	i;

	if ( f == NULL || m == NULL || m->id != TF_NTF ) {
		return TF_NOT;
	}
	if ( m->event == OB_E_DELETE ) {
		/* the window of the call went: gone with it */
		return ( f->call > 0 && !f->ended && same_uuid(&m->uuid, &f->win) ) ? TF_GONE : TF_NOT;
	}
	if ( m->event == OB_E_FUNC ) {
		for ( i = 0; i < OB_FN_ITEMS; i++ ) {
			if ( t_on[i].key > 0 && same_uuid(&t_on[i].win, &m->uuid) ) break;
		}
		if ( i >= OB_FN_ITEMS ) {
			return TF_NOT;
		}
		knl_memset(f, 0, sizeof(*f));
		f->win = m->uuid;
		f->call = (INT)m->code;
		if ( !call_code(t_on[i].key, f->call, f->code, &f->target) ) {
			knl_memset(f, 0, sizeof(*f));
			return TF_NOT;		/* taken away before it was read */
		}
		return TF_CALL;
	}
	if ( m->event == OB_E_CHANGE && t_key > 0 && same_uuid(&m->uuid, &t_ch) ) {
		SZ	n;

		/* each message read until one is a call; one left after it is told again */
		while ( ( n = tell_read() ) >= (SZ)sizeof(T_DTANS) ) {
			CONST T_DTANS	*an = (CONST T_DTANS *)t_buf;

			if ( an->how == DT_HOW_FUNC && tf_take(f, NULL, n, an, 0, FALSE) >= E_OK ) {
				T_OBNTM	again = *m;
				SZ	asz = 0;

				/* the channel tells only its first message after it was read empty */
				(void)ob_wri_rec(t_port, 0, 0, &again, sizeof(again), &asz);
				return TF_CALL;
			}
		}
	}
	return TF_NOT;
}

/* ---------------------------------------------------------------- items put on a window */

/*
 * How many items of this process the window of key k holds now, read
 * back from OB_WR_FUNC: an OB_FN_ADD of a code already there only renames
 * the item, and the window is let go when the count reaches nought, so
 * the count follows what the window holds rather than how often it was
 * written. guess is answered when the record cannot be read.
 */
LOCAL INT own_items( ID k, INT guess )
{
	T_OBWFITEM	*it;
	SZ		got = 0;
	ID		me = ts_get_pid();
	INT		i, n = 0;

	if ( me < 0 ) {
		me = 0;			/* as the window names the writer that is no process */
	}
	it = (T_OBWFITEM *)Kcalloc(OB_FN_ITEMS, sizeof(T_OBWFITEM));
	if ( it == NULL ) {
		return guess;
	}
	if ( ob_rea_rec(k, OB_WR_FUNC, 0, it, (SZ)sizeof(T_OBWFITEM) * OB_FN_ITEMS, &got) < E_OK ) {
		Kfree(it);
		return guess;
	}
	for ( i = 0; i < (INT)( got / (SZ)sizeof(T_OBWFITEM) ); i++ ) {
		if ( it[i].pid == me ) n++;
	}
	Kfree(it);
	return n;
}

EXPORT ER tf_add( CONST TS_UUID *win, ID port, CONST UB *code, UINT flags, CONST UB *name )
{
	T_OBWFUNC	*w;
	T_OBNTF		n;
	SZ		nl = 0, got = 0;
	INT		i, at = -1;
	ER		er;

	if ( win == NULL || code == NULL || code[0] == 0 || name == NULL ) {
		return E_PAR;
	}
	for ( nl = 0; name[nl] != 0 && nl < OB_FN_NAME_MAX - 1; nl++ ) ;
	for ( i = 0; i < OB_FN_ITEMS; i++ ) {
		if ( t_on[i].key > 0 && same_uuid(&t_on[i].win, win) ) break;
		if ( t_on[i].key <= 0 && at < 0 ) at = i;
	}
	if ( i >= OB_FN_ITEMS ) {
		if ( at < 0 ) return E_LIMIT;
		i = at;
		t_on[i].key = ob_opn_obj(win, OB_OP_R | OB_OP_W);
		if ( t_on[i].key <= 0 ) {
			er = ( t_on[i].key < 0 ) ? (ER)t_on[i].key : E_NOEXS;
			t_on[i].key = 0;
			return er;
		}
		t_on[i].win = *win;
		t_on[i].items = 0;
		knl_memset(&n, 0, sizeof(n));
		n.events = OB_E_FUNC;
		n.id = TF_NTF;
		t_on[i].nid = ob_ntf_evt(t_on[i].key, OB_WR_FCALL, &n, port);
		if ( t_on[i].nid <= 0 ) {
			er = ( t_on[i].nid < 0 ) ? (ER)t_on[i].nid : E_SYS;
			(void)ob_cls_obj(t_on[i].key);
			t_on[i].key = 0;
			t_on[i].nid = 0;
			return er;
		}
	}
	w = (T_OBWFUNC *)Kcalloc(1, sizeof(T_OBWFUNC) + (SZ)nl + 1);
	if ( w == NULL ) {
		er = E_NOMEM;
	} else {
		w->op = OB_FN_ADD;
		w->flags = flags & ( OB_FN_CHANGES | OB_FN_SELECTION );
		copy_code(w->code, code, OB_FN_CODE_MAX);
		knl_memcpy((UB *)( w + 1 ), name, (INT)nl);
		er = ob_wri_rec(t_on[i].key, OB_WR_FUNC, 0, w, (SZ)sizeof(T_OBWFUNC) + nl + 1, &got);
		Kfree(w);
	}
	if ( er >= E_OK ) {
		t_on[i].items = own_items(t_on[i].key, t_on[i].items + 1);
		return E_OK;
	}
	if ( t_on[i].items == 0 ) {
		(void)ob_can_evt(t_on[i].nid);
		(void)ob_cls_obj(t_on[i].key);
		t_on[i].key = 0;
		t_on[i].nid = 0;
	}
	return er;
}

EXPORT ER tf_del( CONST TS_UUID *win, CONST UB *code )
{
	T_OBWFUNC	w;
	SZ		got = 0;
	INT		i;
	ER		er;

	if ( win == NULL || code == NULL ) {
		return E_PAR;
	}
	for ( i = 0; i < OB_FN_ITEMS; i++ ) {
		if ( t_on[i].key > 0 && same_uuid(&t_on[i].win, win) ) break;
	}
	if ( i >= OB_FN_ITEMS ) {
		return E_NOEXS;
	}
	knl_memset(&w, 0, sizeof(w));
	w.op = OB_FN_DEL;
	copy_code(w.code, code, OB_FN_CODE_MAX);
	er = ob_wri_rec(t_on[i].key, OB_WR_FUNC, 0, &w, sizeof(w), &got);
	if ( er >= E_OK ) {
		t_on[i].items = own_items(t_on[i].key, t_on[i].items - 1);
	}
	if ( er >= E_OK && t_on[i].items <= 0 ) {
		/* nothing more of the process's there: the window let go */
		(void)ob_can_evt(t_on[i].nid);
		(void)ob_cls_obj(t_on[i].key);
		t_on[i].key = 0;
		t_on[i].nid = 0;
		t_on[i].items = 0;
	}
	return er;
}
