/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shc_req.c
 *	Another process asking the program that edits a content object
 *	for a change (ts/shc.h, design 10.11.3)
 *
 *	The request goes on the queue the header names, written without
 *	waiting: a full queue is E_BUSY at once. The answer comes in
 *	SHC_R_ANS of the content object, which the asker watches on a
 *	channel of its own; it is found there by the asker's process and
 *	its number for the request. The ring holds the last SHC_ANS_MAX, so
 *	an asker that waits on one request at a time never misses its
 *	answer. While it waits it looks whether the program let the
 *	content go (shc_snap answers E_NOEXS): requests left on the queue
 *	then are answered E_NOEXS by the program, and one written after it
 *	took the queue away never comes to it.
 */

#include <ts/tvport.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/shc.h>

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

#define SLICE_MS	200		/* a wait looks again whether the program is there */

struct t_shcrq {
	T_SHCRD		*rd;
	ID		qkey;		/* the program's queue, to write */
	ID		port;		/* where SHC_R_ANS is told to change */
	ID		nid;
	UW		seq;
	ID		pid;
	UB		*buf;		/* a request and what follows it */
	SZ		bcap;
};

LOCAL BOOL zero_uuid( CONST TS_UUID *u )
{
	CONST UB	*b = (CONST UB *)u;
	INT		i;

	for ( i = 0; i < (INT)sizeof(*u); i++ ) {
		if ( b[i] != 0 ) return FALSE;
	}
	return TRUE;
}

/*
 * The last seq of this process's answers in rd's ring, for a queue
 * opened again to go on after it: a request numbered from 1 again would
 * be taken as answered by an answer to one of the queue before
 */
LOCAL UW last_seq( T_SHCRD *rd, ID pid )
{
	T_SHCANSR	*r = (T_SHCANSR *)Kmalloc(sizeof(T_SHCANSR));
	SZ		got = 0;
	UW		k, from, last = 0;

	if ( r == NULL ) {
		return 0;
	}
	if ( ob_rea_rec(shc_key(rd), SHC_R_ANS, 0, r, sizeof(*r), &got) >= E_OK && got == (SZ)sizeof(*r) ) {
		from = ( r->count > SHC_ANS_MAX ) ? r->count - SHC_ANS_MAX : 0;
		for ( k = r->count; k > from; k-- ) {
			CONST T_SHCANS	*a = &r->a[( k - 1 ) % SHC_ANS_MAX];

			if ( a->by == pid && (INT)( a->seq - last ) > 0 ) last = a->seq;
		}
	}
	Kfree(r);
	return last;
}

/* The queue rd names opened (qkey 0), or the key qkey of it taken: the asker holds the key from here */
LOCAL ER req_open( T_SHCRD *rd, ID qkey, T_SHCRQ **p_q )
{
	CONST T_SHCHEAD	*h;
	T_SHCRQ		*q;
	T_OBCRE		c;
	T_OBNTF		n;
	ER		er;

	*p_q = NULL;
	h = shc_head(rd);
	er = E_OK;
	if ( h == NULL ) {
		er = shc_snap(rd);
		h = shc_head(rd);
		if ( er >= E_OK && h == NULL ) er = E_NOEXS;
	}
	if ( er >= E_OK && ( h->what & SHC_W_END ) != 0 ) er = E_NOEXS;
	if ( er >= E_OK && qkey <= 0 && zero_uuid(&h->reqq) ) er = E_NOSPT;
	q = ( er >= E_OK ) ? (T_SHCRQ *)Kcalloc(1, sizeof(T_SHCRQ)) : NULL;
	if ( er >= E_OK && q == NULL ) er = E_NOMEM;
	if ( er < E_OK ) {
		if ( qkey > 0 ) (void)ob_cls_obj(qkey);
		return er;
	}
	q->rd = rd;
	q->pid = ts_get_pid();
	q->seq = last_seq(rd, q->pid);
	q->qkey = ( qkey > 0 ) ? qkey : ob_opn_obj(&h->reqq, OB_OP_WRITE | OB_O_NOWAIT);
	if ( q->qkey <= 0 ) {
		er = ( q->qkey < 0 ) ? (ER)q->qkey : E_NOEXS;
		FREE(q);
		return ( er == E_DLT ) ? E_NOEXS : er;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.sub = OB_S_QUEUE;
	er = ob_cre_key(&c, OB_OP_R | OB_OP_W, &q->port, NULL);
	if ( er >= E_OK ) {
		knl_memset(&n, 0, sizeof(n));
		n.events = OB_E_CHANGE;
		n.id = 0x5351;
		q->nid = ob_ntf_evt(shc_key(rd), SHC_R_ANS, &n, q->port);
		if ( q->nid <= 0 ) er = ( q->nid < 0 ) ? (ER)q->nid : E_SYS;
	}
	if ( er < E_OK ) {
		shc_req_close(q);
		return er;
	}
	*p_q = q;
	return E_OK;
}

EXPORT ER shc_req_open( T_SHCRD *rd, T_SHCRQ **p_q )
{
	if ( rd == NULL || p_q == NULL ) {
		return E_PAR;
	}
	return req_open(rd, 0, p_q);
}

EXPORT ER shc_req_open_key( T_SHCRD *rd, ID qkey, T_SHCRQ **p_q )
{
	if ( rd == NULL || p_q == NULL || qkey <= 0 ) {
		return E_PAR;
	}
	return req_open(rd, qkey, p_q);
}

EXPORT void shc_req_close( T_SHCRQ *q )
{
	if ( q == NULL ) {
		return;
	}
	if ( q->nid > 0 ) (void)ob_can_evt(q->nid);
	if ( q->port > 0 ) (void)ob_cls_obj(q->port);
	if ( q->qkey > 0 ) (void)ob_cls_obj(q->qkey);
	FREE(q->buf);
	FREE(q);
}

EXPORT ER shc_req_send( T_SHCRQ *q, T_SHCREQ *r, CONST void *data, SZ len )
{
	SZ	size;
	ER	er;

	if ( q == NULL || r == NULL || len < 0 || ( len > 0 && data == NULL ) ) {
		return E_PAR;
	}
	size = (SZ)sizeof(T_SHCREQ) + len;
	if ( size > SHC_Q_BYTES ) {
		return E_LIMIT;
	}
	if ( size > q->bcap ) {
		UB	*nb = (UB *)Krealloc(q->buf, (size_t)size);

		if ( nb == NULL ) return E_NOMEM;
		q->buf = nb;
		q->bcap = size;
	}
	r->magic = SHC_Q_MAGIC;
	r->len = (UW)len;
	r->seq = ++q->seq;
	knl_memcpy(q->buf, r, sizeof(*r));
	if ( len > 0 ) knl_memcpy(q->buf + sizeof(*r), data, (INT)len);
	er = ob_wri_rec(q->qkey, 0, 0, q->buf, size, NULL);
	if ( er == E_TMOUT ) {
		return E_BUSY;			/* the queue full: the program is behind */
	}
	if ( er == E_DLT || er == E_NOEXS || er == E_ID ) {
		return E_NOEXS;			/* the program took the queue away */
	}
	return er;
}

/* The answer to seq in the ring now: TRUE found */
LOCAL BOOL answered( T_SHCRQ *q, UW seq, T_SHCANS *ans, BOOL *p_lost )
{
	T_SHCANSR	*r;
	SZ		got = 0;
	UW		k, from;
	BOOL		yes = FALSE;

	*p_lost = FALSE;
	r = (T_SHCANSR *)Kmalloc(sizeof(T_SHCANSR));
	if ( r == NULL ) {
		return FALSE;
	}
	if ( ob_rea_rec(shc_key(q->rd), SHC_R_ANS, 0, r, sizeof(*r), &got) >= E_OK && got == (SZ)sizeof(*r) ) {
		from = ( r->count > SHC_ANS_MAX ) ? r->count - SHC_ANS_MAX : 0;
		for ( k = r->count; k > from && !yes; k-- ) {
			CONST T_SHCANS	*a = &r->a[( k - 1 ) % SHC_ANS_MAX];

			if ( a->by == q->pid && a->seq == seq ) {
				*ans = *a;
				yes = TRUE;
			}
		}
		/* answers past seq of this asker and none to seq: it went round the ring */
		for ( k = r->count; k > from && !yes && !*p_lost; k-- ) {
			CONST T_SHCANS	*a = &r->a[( k - 1 ) % SHC_ANS_MAX];

			if ( a->by == q->pid && (INT)( a->seq - seq ) > 0 && from > 0 ) *p_lost = TRUE;
		}
	}
	Kfree(r);
	return yes;
}

EXPORT ER shc_req_wait( T_SHCRQ *q, UW seq, T_SHCANS *ans, TMO tmo )
{
	T_OBNTM	m;
	SZ	got;
	TMO	left = tmo, t;
	BOOL	lost;
	ER	er;

	if ( q == NULL || ans == NULL ) {
		return E_PAR;
	}
	for ( ;; ) {
		if ( answered(q, seq, ans, &lost) ) {
			return E_OK;
		}
		if ( lost ) {
			return E_LIMIT;
		}
		if ( shc_snap(q->rd) == E_NOEXS ) {
			/* gone: its last answers are written before it says so */
			if ( answered(q, seq, ans, &lost) ) return E_OK;
			return E_NOEXS;
		}
		if ( tmo != TMO_FEVR && left <= 0 ) {
			return E_TMOUT;
		}
		t = ( tmo == TMO_FEVR || left > SLICE_MS ) ? SLICE_MS : left;
		got = 0;
		er = ob_rea_tmo(q->port, 0, 0, &m, sizeof(m), &got, t);
		if ( er < E_OK && er != E_TMOUT ) {
			return er;
		}
		if ( er == E_TMOUT && tmo != TMO_FEVR ) left -= t;
	}
}

EXPORT ER shc_req_do( T_SHCRQ *q, UINT op, UINT flags, UW serial, UW id, UW value,
		      CONST void *data, SZ len, T_SHCANS *ans, TMO tmo )
{
	T_SHCREQ	r;
	ER		er;

	if ( ans == NULL ) {
		return E_PAR;
	}
	knl_memset(ans, 0, sizeof(*ans));
	knl_memset(&r, 0, sizeof(r));
	r.op = (UH)op;
	r.flags = (UH)flags;
	r.serial = serial;
	r.id = id;
	r.value = value;
	er = shc_req_send(q, &r, data, len);
	if ( er >= E_OK ) er = shc_req_wait(q, r.seq, ans, tmo);
	if ( er >= E_OK ) er = ans->er;
	ans->er = er;
	return er;
}

/* ---------------------------------------------------------------- the program's queue */

/*
 * The program's side of the queue: the channel it reads requests from,
 * and the buffer one is read into. A request longer than any (past
 * SHC_Q_BYTES) is still taken off whole, so that it is answered E_LIMIT
 * rather than left to stop the queue.
 */
struct t_shcwq {
	T_SHCW		*w;
	ID		key;
	TS_UUID		uuid;
	ID		port;		/* the program's channel, told of what comes */
	UB		*buf;
	SZ		cap;
};

EXPORT ER shc_wq_make( T_SHCW *w, ID port, T_SHCWQ **p_q )
{
	T_SHCWQ	*q;
	T_OBCRE	c;
	T_OBNTF	n;
	ID	nid;
	ER	er;

	if ( w == NULL || p_q == NULL || port <= 0 ) {
		return E_PAR;
	}
	*p_q = NULL;
	q = (T_SHCWQ *)Kcalloc(1, sizeof(T_SHCWQ));
	if ( q == NULL ) {
		return E_NOMEM;
	}
	q->w = w;
	q->port = port;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.sub = OB_S_QUEUE;
	er = ob_cre_key(&c, OB_OP_R | OB_OP_W, &q->key, &q->uuid);
	if ( er < E_OK || q->key <= 0 ) {
		FREE(q);
		return ( er < E_OK ) ? er : E_SYS;
	}
	knl_memset(&n, 0, sizeof(n));
	n.events = OB_E_CHANGE;
	nid = ob_ntf_evt(q->key, 0, &n, port);
	if ( nid <= 0 ) {
		(void)ob_del_obj(&q->uuid);
		(void)ob_cls_obj(q->key);
		FREE(q);
		return ( nid < 0 ) ? (ER)nid : E_SYS;
	}
	shc_set_reqq(w, &q->uuid);
	*p_q = q;
	return E_OK;
}

EXPORT CONST TS_UUID *shc_wq_uuid( CONST T_SHCWQ *q )
{
	return ( q != NULL ) ? &q->uuid : NULL;
}

EXPORT ER shc_wq_read( T_SHCWQ *q, T_SHCREQ *r, CONST UB **p_data, ID *p_by )
{
	SZ	asz = 0;
	ER	er;

	if ( q == NULL || r == NULL || p_data == NULL || p_by == NULL ) {
		return E_PAR;
	}
	knl_memset(r, 0, sizeof(*r));
	*p_data = NULL;
	*p_by = 0;
	if ( q->cap < SHC_Q_BYTES ) {
		UB	*nb = (UB *)Krealloc(q->buf, SHC_Q_BYTES);

		if ( nb == NULL ) return E_NOMEM;
		q->buf = nb;
		q->cap = SHC_Q_BYTES;
	}
	er = ob_rea_tmo(q->key, 0, 0, q->buf, q->cap, &asz, TMO_POL);
	if ( er == E_LIMIT && asz > q->cap ) {
		UB	*nb = (UB *)Krealloc(q->buf, (size_t)asz);

		if ( nb == NULL ) return E_NOMEM;
		q->buf = nb;
		q->cap = asz;
		er = ob_rea_tmo(q->key, 0, 0, q->buf, q->cap, &asz, TMO_POL);
	}
	if ( er < E_OK ) {
		return er;
	}
	(void)ob_rea_rec(q->key, OB_CH_FROM, 0, p_by, sizeof(*p_by), NULL);
	if ( asz >= (SZ)sizeof(*r) ) knl_memcpy(r, q->buf, sizeof(*r));
	if ( asz > SHC_Q_BYTES ) {
		return E_LIMIT;
	}
	if ( asz < (SZ)sizeof(*r) || r->magic != SHC_Q_MAGIC || (SZ)r->len != asz - (SZ)sizeof(*r) ) {
		if ( asz < (SZ)sizeof(*r) ) knl_memset(r, 0, sizeof(*r));
		return E_PAR;
	}
	*p_data = q->buf + sizeof(*r);
	return E_OK;
}

EXPORT void shc_wq_more( T_SHCWQ *q )
{
	T_OBNTM	m;

	if ( q == NULL ) {
		return;
	}
	knl_memset(&m, 0, sizeof(m));
	m.uuid = q->uuid;
	m.recno = 0;
	m.event = OB_E_CHANGE;
	(void)ob_wri_rec(q->port, 0, 0, &m, sizeof(m), NULL);
}

EXPORT void shc_wq_drop( T_SHCWQ *q )
{
	if ( q == NULL ) {
		return;
	}
	(void)ob_del_obj(&q->uuid);
	(void)ob_cls_obj(q->key);
	FREE(q->buf);
	FREE(q);
}
