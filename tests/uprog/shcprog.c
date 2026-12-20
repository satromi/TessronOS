/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shcprog.c
 *	Another process reading a window's content object, for the tests
 *	(tests/uprog/shcprog.h, design 10.11.3)
 *
 *	Exits 0 when every step was made, whatever each step answered
 *	(those are in T_SHPOUT for the test to judge); 1 the argument, 2
 *	the test's object, 3 the request, 4 the channel, 5 writing the
 *	answer.
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <tk/syscall.h>
#include <ts/uapp.h>
#include <ts/ob.h>
#include <ts/shc.h>
#include <string.h>
#include <stdlib.h>
#include <ts/proc.h>
#include "shcprog.h"

static T_SHPARG	a;
static T_SHPREQ	rq;
static T_SHPOUT	out;

static ER put_out( ID io )
{
	return ob_wri_rec(io, 1, 0, &out, sizeof(out), NULL);
}

int main( void )
{
	T_SHCRD	*rd = NULL;
	T_SHCRQ	*q = NULL;
	T_OBCRE	c;
	T_OBNTF	n;
	T_OBNTM	m;
	TS_UUID	ch;
	ID	io, port = 0;
	SZ	got = 0;
	UINT	i;

	if ( ts_get_arg(&a, sizeof(a)) < (SZ)sizeof(a) ) return 1;
	io = ob_opn_obj(&a.io, OB_OP_R | OB_OP_W);
	if ( io <= 0 ) return 2;
	if ( ob_rea_rec(io, 0, 0, &rq, sizeof(rq), &got) < E_OK || got < (SZ)sizeof(rq) || rq.nq > SHP_MAXQ ) return 3;
	memset(&out, 0, sizeof(out));

	out.open = shc_open(&a.win, &rd);
	if ( out.open >= E_OK && rq.watch > 0 ) {
		memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		if ( ob_cre_obj(&c, &ch) < E_OK ) return 4;
		port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
		if ( port <= 0 ) return 4;
		memset(&n, 0, sizeof(n));
		n.events = OB_E_CHANGE;
		out.notice = ob_ntf_evt(shc_key(rd), SHC_R_HEAD, &n, port);
	}
	out.pid = ts_get_pid();
	if ( out.open >= E_OK && rq.nreq > 0 ) {
		out.rqopen = shc_req_open(rd, &q);
	}
	for ( i = 0; i < sizeof(rq.rawq) && ((UB *)&rq.rawq)[i] == 0; i++ ) ;
	if ( i < sizeof(rq.rawq) ) {
		ID	k = ob_opn_obj(&rq.rawq, OB_OP_WRITE | OB_O_NOWAIT);

		out.raw_w = ( k > 0 ) ? E_OK : (ER)k;
		if ( k > 0 ) ob_cls_obj(k);
		k = ob_opn_obj(&rq.rawq, OB_OP_READ | OB_O_NOWAIT);
		out.raw_r = ( k > 0 ) ? E_OK : (ER)k;
		if ( k > 0 ) ob_cls_obj(k);
	}
	out.ready = 1;
	if ( put_out(io) < E_OK ) return 5;

	if ( out.open >= E_OK ) {
		for ( i = 0; i < rq.watch && out.notice > 0 && out.nseen < SHP_SEEN; i++ ) {
			got = 0;
			if ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &got, (TMO)rq.tmo) < E_OK ) break;
			if ( shc_snap(rd) >= E_OK ) {
				out.seen[out.nseen] = shc_head(rd)->serial;
				out.seen_what[out.nseen] = shc_head(rd)->what;
			}
			out.nseen++;
		}
		if ( rq.wait_end ) {
			for ( i = 0; i < rq.tmo / 20 && ( out.ended = shc_snap(rd) ) != E_NOEXS; i++ ) tk_dly_tsk(20);
		}
		UW	first = 0;

		(void)shc_snap(rd);
		if ( shc_head(rd) != NULL ) first = shc_head(rd)->serial;
		for ( i = 0; q != NULL && i < rq.nreq && i < SHP_MAXR; i++ ) {
			T_SHPR	*r = &rq.r[i];
			UW	id = r->id, ser = 0;
			UINT	qf = 0;

			(void)shc_snap(rd);
			if ( shc_head(rd) != NULL ) ser = shc_head(rd)->serial;
			if ( ( r->flags & SHP_F_SER_OLD ) != 0 ) ser--;
			if ( ( r->flags & SHP_F_SER_FIRST ) != 0 ) ser = first;
			if ( ( r->flags & SHP_F_ID_ANS ) != 0 ) id = ( id < i ) ? out.ans[id].id : 0;
			if ( ( r->flags & ( SHP_F_SER_NOW | SHP_F_SER_OLD | SHP_F_SER_FIRST ) ) != 0 ) qf = SHC_QF_SERIAL;
			if ( ( r->flags & SHP_F_ELEM ) != 0 ) qf = SHC_QF_ELEM;
			(void)shc_req_do(q, r->op, qf, ser, id, r->value, r->data,
					 (SZ)( r->len < SHP_RDATA ? r->len : SHP_RDATA ), &out.ans[i], (TMO)rq.tmo);
			(void)shc_snap(rd);
			if ( shc_head(rd) != NULL ) {
				out.ser[i] = shc_head(rd)->serial;
				out.by[i] = shc_head(rd)->by;
			}
		}
		if ( q != NULL ) shc_req_close(q);
		out.snap = shc_snap(rd);
		if ( shc_head(rd) != NULL ) out.head = *shc_head(rd);
		for ( i = 0; i < rq.nq; i++ ) {
			out.n[i] = shc_find(rd, rq.q[i].mode, &rq.q[i].key, out.id[i], SHP_MAXID);
		}
		if ( rq.text_id != SHP_NOTEXT ) {
			out.text = shc_text(rd, rq.text_id, out.text_buf, sizeof(out.text_buf) - 1, &out.textlen);
		}
		shc_close(rd);
	}
	if ( port > 0 ) {
		ob_cls_obj(port);
		(void)ob_del_obj(&ch);
	}
	if ( put_out(io) < E_OK ) return 5;
	ob_cls_obj(io);
	return 0;
}
