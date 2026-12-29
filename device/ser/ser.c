/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ser.c
 *	The serial ports, as devices "sera", "serb", ... (design 10.5)
 *
 *	What the ports are and which there are is not here: the registers of
 *	the machine's kind of UART are in pl011.h or x86_64/ns16550.h, and
 *	the ports are found and given to knl_ser_add by ser_pl011.c or
 *	x86_64/ser_16550.c.
 *
 *	What comes in is taken off the port's FIFO by its interrupt into a
 *	ring of SER_RING bytes, where a read finds it; a read empties the
 *	FIFO itself as well, for what came without an interrupt. A port
 *	without an interrupt the driver can use is read when a read asks,
 *	and a read that waits looks again every SER_POLL_MS. What goes out is
 *	written as there is room; the console's port is the one the monitor
 *	writes on too, and the two are not kept apart.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ser.h>
#include <ts/ob.h>
#include <ts/dlog.h>
#include "../../lib/libtm/libtm.h"
#include "serport.h"
#include "../devhook.h"
#ifdef CPU_CORE_X86_64
#include "x86_64/ns16550.h"
#else
#include "pl011.h"
#endif

#define SER_POLL_MS	10

#define FLG_RX		0x0001

/*
 * The ports, as many as the machine has: each is allocated when it is
 * found and never freed, and the table of them is made whole before it
 * is put in place (the one before is kept), so that the interrupt
 * handler walks it without a lock.
 */
EXPORT SERPORT	**knl_ser_tbl = NULL;
EXPORT INT	knl_ser_n = 0;
LOCAL INT	ser_cap = 0;

#define SER_AT(i)	( knl_ser_tbl[(i)] )

/* ---------------------------------------------------------------- what came in */

/* The FIFO emptied into the ring; the caller holds the ring's lock */
LOCAL INT drain_locked( SERPORT *p )
{
	INT	n = 0;
	UW	next;
	UB	c;

	while ( ser_hw_get(p, &c) ) {
		next = ( p->tail + 1 ) % SER_RING;
		if ( next == p->head ) {
			p->info.lost++;		/* full: the newest is dropped */
			continue;
		}
		p->ring[p->tail] = c;
		p->tail = next;
		n++;
	}
	if ( n > 0 && knl_obedge_came(&p->rx_edge) ) {
		p->rx_kick = 1;
	}
	return n;
}

/*
 * The edge of what came in (ts/ob.h, T_OBEDGE), kicked once the ring's
 * lock is let go: the kick may set the flag of the task that tells it
 */
LOCAL void ser_kick( SERPORT *p )
{
	if ( __atomic_exchange_n(&p->rx_kick, 0, __ATOMIC_SEQ_CST) != 0 ) {
		knl_dev_edge_kick(&p->rx_edge);
	}
}

LOCAL INT drain( SERPORT *p )
{
	UINT	s = disint();
	INT	n;

	SpinLock(&p->lk);
	n = drain_locked(p);
	SpinUnlock(&p->lk);
	enaint(s);
	ser_kick(p);
	return n;
}

/*
 * A read found nothing: the edge armed. What is in the ring by now
 * (taken in from the FIFO here) makes the notice due at once.
 */
LOCAL void ser_arm( SERPORT *p )
{
	UINT	s = disint();

	SpinLock(&p->lk);
	(void)drain_locked(p);
	knl_obedge_arm(&p->rx_edge);
	if ( p->head != p->tail && knl_obedge_came(&p->rx_edge) ) {
		p->rx_kick = 1;
	}
	SpinUnlock(&p->lk);
	enaint(s);
	ser_kick(p);
}

/* What the ring holds, up to `max` bytes, taken */
LOCAL INT take( SERPORT *p, UB *buf, INT max )
{
	UINT	s = disint();
	INT	n = 0;

	SpinLock(&p->lk);
	while ( n < max && p->head != p->tail ) {
		buf[n++] = p->ring[p->head];
		p->head = ( p->head + 1 ) % SER_RING;
	}
	SpinUnlock(&p->lk);
	enaint(s);
	return n;
}

/*
 * Whether the port named devnm is the console's: what the kernel and
 * its monitor say goes over it, so that it is the administrators' alone
 * (its device object, obdev.c, and sr_opn_prt)
 */
EXPORT BOOL knl_ser_console( CONST UB *devnm )
{
	INT	i, k;

	if ( devnm == NULL ) return FALSE;
	for ( i = 0; i < knl_ser_n; i++ ) {
		CONST UB	*n = SER_AT(i)->devnm;

		for ( k = 0; k < L_DEVNM && n[k] != 0 && n[k] == devnm[k]; k++ ) ;
		if ( ( k == L_DEVNM || n[k] == devnm[k] ) && SER_AT(i)->info.console ) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * The monitor's input, when the console's port is ours: what the ring
 * holds, the FIFO taken in first so that it works with interrupts off.
 */
LOCAL INT console_getc( void )
{
	INT	i;
	UB	c;

	for ( i = 0; i < knl_ser_n; i++ ) {
		if ( SER_AT(i)->info.console ) {
			(void)drain(SER_AT(i));
			return ( take(SER_AT(i), &c, 1) == 1 ) ? (INT)c : -1;
		}
	}
	return -1;
}

/* Ports may share an interrupt: each that has something is emptied */
LOCAL void ser_inthdr( UINT intno, UW iar )
{
	INT	i, n;

	for ( i = 0; i < knl_ser_n; i++ ) {
		SERPORT	*p = SER_AT(i);

		if ( p->intno != intno ) {
			continue;
		}
		SpinLock(&p->lk);
		n = drain_locked(p);
		SpinUnlock(&p->lk);
		ser_kick(p);
		ser_hw_ack(p);
		if ( n > 0 ) {
			tk_set_flg(p->flgid, FLG_RX);
		}
	}
	EndOfInt(intno);
}

/*
 * The ports without an interrupt that a reader waits to be told of,
 * looked at by the task that tells the edges: TRUE while there is one
 */
LOCAL BOOL ser_look( void )
{
	BOOL	any = FALSE;
	INT	i;

	for ( i = 0; i < knl_ser_n; i++ ) {
		SERPORT	*p = SER_AT(i);

		if ( p->info.polled && __atomic_load_n(&p->rx_edge.armed, __ATOMIC_SEQ_CST) != 0 ) {
			(void)drain(p);
			any = TRUE;
		}
	}
	return any;
}

/*
 * A read: what has come in, or, when nothing has, what comes first
 * within the receive time-out.
 */
LOCAL INT ser_read( SERPORT *p, UB *buf, INT size )
{
	UINT	ptn;
	INT	n, waited = 0;
	ER	er;

	if ( size <= 0 ) {
		return 0;
	}
	for ( ;; ) {
		if ( !p->info.polled ) {
			(void)tk_clr_flg(p->flgid, ~(UINT)FLG_RX);
		}
		/*
		 * The FIFO is emptied here as well as by the interrupt: bytes
		 * that came without one (fewer than the FIFO's trigger level,
		 * and no receive time-out raised for them) are not left there.
		 */
		(void)drain(p);
		n = take(p, buf, size);
		if ( n > 0 || p->rcvtmo == TMO_POL ) {
			if ( n == 0 ) {
				ser_arm(p);	/* told (OB_E_CHANGE of record 1) when something comes */
			}
			return n;
		}
		if ( p->info.polled ) {
			if ( p->rcvtmo != TMO_FEVR && waited >= p->rcvtmo ) {
				return 0;
			}
			/*
			 * A wait cut by someone else (tk_rel_wai: 強制終了 ending
			 * the process whose call this is, design 5.5.4) ends the
			 * read with what there is, however long it was to wait.
			 */
			if ( tk_dly_tsk(SER_POLL_MS) == E_RLWAI ) {
				return 0;
			}
			waited += SER_POLL_MS;
		} else if ( ( er = tk_wai_flg(p->flgid, FLG_RX, TWF_ORW | TWF_BITCLR, &ptn,
				       ( p->rcvtmo == TMO_FEVR || p->rcvtmo > SER_POLL_MS * 10 )
				       ? SER_POLL_MS * 10 : p->rcvtmo) ) < E_OK ) {
			if ( er == E_RLWAI ) {
				return 0;
			}
			/* nothing said so within the while: look at the FIFO itself */
			(void)drain(p);
			n = take(p, buf, size);
			if ( n > 0 || p->rcvtmo != TMO_FEVR ) {
				waited += SER_POLL_MS * 10;
				if ( n > 0 || waited >= p->rcvtmo ) return n;
			}
		}
	}
}

/* ---------------------------------------------------------------- what goes out */

LOCAL void ser_write( SERPORT *p, CONST UB *buf, INT size )
{
	INT	i;

	tk_loc_mtx(p->txmtx, TMO_FEVR);
	for ( i = 0; i < size; i++ ) {
		ser_hw_put(p, buf[i]);
	}
	tk_unl_mtx(p->txmtx);
}

/* The speed set. The console's port stays as the monitor set it up */
LOCAL ER ser_speed( SERPORT *p, UW speed )
{
	ER	er;

	if ( speed < 300 || speed > SER_SPEED_MAX ) {
		return E_PAR;
	}
	if ( p->info.console ) {
		return ( speed == p->info.speed ) ? E_OK : E_NOSPT;
	}
	tk_loc_mtx(p->txmtx, TMO_FEVR);
	er = ser_hw_speed(p, speed);
	tk_unl_mtx(p->txmtx);
	if ( er < E_OK ) {
		return er;
	}
	p->info.speed = speed;
	return E_OK;
}

/* ---------------------------------------------------------------- the driver */

LOCAL ER ser_open( ID devid, UINT omode, void *exinf )
{
	return E_OK;
}

LOCAL ER ser_close( ID devid, UINT option, void *exinf )
{
	return E_OK;
}

LOCAL ER ser_attr( SERPORT *p, T_DEVREQ *req )
{
	BOOL	rd_req = (BOOL)( req->cmd == TDC_READ );

	switch ( req->start ) {
	case TDN_SER_SPEED:
		if ( req->size < (SZ)sizeof(UW) ) return E_PAR;
		req->asize = sizeof(UW);
		if ( rd_req ) {
			*(UW *)req->buf = p->info.speed;
			return E_OK;
		}
		return ser_speed(p, *(UW *)req->buf);
	case TDN_SER_RCVTMO:
		if ( req->size < (SZ)sizeof(TMO) ) return E_PAR;
		req->asize = sizeof(TMO);
		if ( rd_req ) {
			*(TMO *)req->buf = p->rcvtmo;
		} else {
			p->rcvtmo = *(TMO *)req->buf;
		}
		return E_OK;
	case TDN_SER_INFO:
		if ( !rd_req || req->size < (SZ)sizeof(T_SERINFO) ) return E_PAR;
		*(T_SERINFO *)req->buf = p->info;
		req->asize = sizeof(T_SERINFO);
		return E_OK;
	default:
		return E_PAR;
	}
}

LOCAL ER ser_exec( T_DEVREQ *req, TMO tmout, void *exinf )
{
	SERPORT	*p = (SERPORT *)exinf;

	req->asize = 0;
	req->error = E_OK;
	if ( req->start < 0 ) {
		req->error = ser_attr(p, req);
	} else if ( req->cmd == TDC_READ ) {
		req->asize = ser_read(p, (UB *)req->buf, (INT)req->size);
	} else {
		ser_write(p, (CONST UB *)req->buf, (INT)req->size);
		req->asize = req->size;
	}
	return E_OK;
}

LOCAL INT ser_wait( T_DEVREQ *req, INT nreq, TMO tmout, void *exinf )
{
	return ( nreq > 0 ) ? 0 : E_PAR;
}

LOCAL ER ser_abort( ID tskid, T_DEVREQ *req, INT nreq, void *exinf )
{
	return E_OK;
}

LOCAL INT ser_event( INT evttyp, void *evtinf, void *exinf )
{
	return E_NOSPT;
}

/* ---------------------------------------------------------------- start-up */

/* The name of the port at place n: "sera" to "serz", then "seraa" on */
LOCAL void ser_name( INT n, UB *out )
{
	UB	t[L_DEVNM];
	INT	k = 0, i;

	n++;
	while ( n > 0 && k < L_DEVNM - 3 ) {
		n--;
		t[k++] = (UB)( 'a' + n % 26 );
		n /= 26;
	}
	out[0] = 's';
	out[1] = 'e';
	out[2] = 'r';
	for ( i = 0; i < k; i++ ) {
		out[3 + i] = t[k - 1 - i];
	}
	out[3 + k] = 0;
}

/*
 * One port set up and registered as the next name (serport.h)
 */
EXPORT ER knl_ser_add( UBINT base, UINT intno, UW clock, CONST UB *label, BOOL console )
{
	SERPORT	*p;
	T_DDEV	ddev;
	T_CMTX	cmtx;
	T_CFLG	cflg;
	INT	i;

	if ( knl_ser_n == ser_cap ) {
		INT	cap = ( ser_cap > 0 ) ? ser_cap * 2 : 4;
		SERPORT	**t = (SERPORT **)Kcalloc((SZ)cap, sizeof(SERPORT *));

		if ( t == NULL ) {
			return E_NOMEM;
		}
		for ( i = 0; i < knl_ser_n; i++ ) {
			t[i] = knl_ser_tbl[i];
		}
		__sync_synchronize();
		knl_ser_tbl = t;			/* the table before is not freed */
		ser_cap = cap;
	}
	if ( knl_ser_tbl[knl_ser_n] == NULL ) {
		knl_ser_tbl[knl_ser_n] = (SERPORT *)Kcalloc(1, sizeof(SERPORT));
		if ( knl_ser_tbl[knl_ser_n] == NULL ) {
			return E_NOMEM;
		}
	}
	p = knl_ser_tbl[knl_ser_n];
	knl_memset(p, 0, sizeof(*p));
	p->base = base;
	p->intno = intno;
	p->clock = clock;
	p->rcvtmo = TMO_POL;
	p->info.console = console;
	p->info.polled = (BOOL)( p->intno == 0 );
	p->info.speed = 115200;
	for ( i = 0; label[i] != 0 && i < SER_LABEL_MAX - 1; i++ ) {
		p->info.label[i] = label[i];
	}
	p->info.label[i] = 0;
	ser_name(knl_ser_n, p->devnm);

	cmtx.exinf = NULL;
	cmtx.mtxatr = TA_TFIFO;
	p->txmtx = tk_cre_mtx(&cmtx);
	cflg.exinf = NULL;
	cflg.flgatr = TA_TFIFO | TA_WMUL;
	cflg.iflgptn = 0;
	p->flgid = tk_cre_flg(&cflg);
	(void)knl_dev_edge_add(&p->rx_edge, p->devnm, 1, p->info.polled ? ser_look : NULL);
	if ( p->txmtx <= 0 || p->flgid <= 0 ) {
		return E_LIMIT;
	}

	ser_hw_setup(p, !p->info.console);
	knl_ser_n++;			/* counted before the interrupt can come */
	if ( !p->info.polled ) {
		knl_define_inthdr((INT)p->intno, TA_HLNG, (FP)ser_inthdr);
		EnableInt(p->intno, INTPRI_DEVICE);
		ser_hw_int(p, TRUE);
	}

	ddev.exinf   = p;
	ddev.drvatr  = 0;
	ddev.devatr  = TDK_SERIAL;
	ddev.nsub    = 0;
	ddev.blksz   = 1;
	ddev.openfn  = (FP)ser_open;
	ddev.closefn = (FP)ser_close;
	ddev.execfn  = (FP)ser_exec;
	ddev.waitfn  = (FP)ser_wait;
	ddev.abortfn = (FP)ser_abort;
	ddev.eventfn = (FP)ser_event;
	p->devid = tk_def_dev(p->devnm, &ddev, NULL);
	if ( p->devid <= 0 ) {
		ser_hw_int(p, FALSE);
		if ( !p->info.polled && !SER_INT_SHARED ) {
			DisableInt(p->intno);
		}
		knl_ser_n--;
		return (ER)p->devid;
	}
	if ( SER_INT_SHARED ) {
		DLOG(SYS, (UB *)"TessronOS: %s %s, interrupt %d%s\n", p->devnm, p->info.label,
			  (INT)p->intno, p->info.console ? " (console)" : "");
	} else {
		DLOG(SYS, (UB *)"TessronOS: %s %s%s\n", p->devnm, p->info.label,
			  p->info.console ? " (console)" : "");
	}
	if ( p->info.console ) {
		tm_getc_hook = console_getc;	/* the monitor reads through us now */
	}
	return E_OK;
}
