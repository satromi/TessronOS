/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bt_hci.c
 *	What the drivers of the Bluetooth controllers share (design 6.8): the
 *	ring that what a controller sends waits in until its task takes it,
 *	and the functions the protocol stack (peripheral_kernel/bt) registers
 *	for the drivers.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/bt.h>
#include "../devhook.h"
#include "../usb/usbdev.h"
#include "bthci.h"

/* ---------------------------------------------------------------- the stack above */

/* NULL until the stack registers it: a table that is never changed, put in whole */
LOCAL CONST T_BTHOOK	*bt_hook = NULL;

EXPORT void knl_bt_hook( CONST T_BTHOOK *h )
{
	__atomic_store_n(&bt_hook, h, __ATOMIC_RELEASE);
}

EXPORT CONST T_BTHOOK *knl_bt_hook_of( void )
{
	return __atomic_load_n(&bt_hook, __ATOMIC_ACQUIRE);
}

/* A notice of the adapter to the persons */
EXPORT void knl_bt_drv_note( INT level, CONST char *key, CONST char *title, CONST char *what, CONST char *todo )
{
	CONST T_BTHOOK	*h = knl_bt_hook_of();

	if ( h != NULL ) h->note(level, key, title, what, todo);
}

/* A firmware's bytes from its object (Kfree them); NULL when there is none */
EXPORT UB *knl_bt_drv_firmware( CONST char *uuid, INT wait_ms, INT *p_n )
{
	UB	*b = NULL;
	INT	len = knl_dev_fw_read(uuid, wait_ms, &b);

	if ( len < 0 ) {
		if ( len != E_NOEXS ) DLOG(BT, (UB *)"bt: a firmware's record not read (%d)\n", len);
		return NULL;
	}
	*p_n = len;
	return b;
}

/* Whether the n bytes at a and b are the same */
EXPORT BOOL same_bt_bytes( CONST void *a, CONST void *b, INT n )
{
	CONST UB	*x = (CONST UB *)a, *y = (CONST UB *)b;
	INT		i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

EXPORT UW knl_btx_now( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return t.lo;
}

/* ---------------------------------------------------------------- streams */

/*
 * The ring: one writer at a time under rlk (a USB stream's callback, or
 * the UART's interrupt handler), one reader, the controller's task, which
 * alone makes it bigger, under rlk as well. An item's head is its kind
 * and its length in 24 bits; its bytes follow, perhaps around the end.
 */
#define RI_HEAD		4

LOCAL void ring_byte( BTC *c, UW at, UB v )
{
	c->rb[at & ( c->rcap - 1 )] = v;
}

/*
 * Room for an item of len bytes, with rlk held: its head written, where
 * its bytes go (two runs, the second perhaps empty). FALSE when it does
 * not fit, counted for the task to say; it is then made bigger.
 */
LOCAL BOOL ring_room( BTC *c, UB kind, INT len, UB **p_a, INT *p_na, UB **p_b )
{
	UW	used = c->tail - c->head;
	UW	at, off;

	if ( c->rb == NULL || len < 0 || len > 0xffffff || used + RI_HEAD + (UW)len > c->rcap ) {
		c->rlost++;
		c->rgrow = TRUE;
		return FALSE;
	}
	at = c->tail;
	ring_byte(c, at, kind);
	ring_byte(c, at + 1, (UB)len);
	ring_byte(c, at + 2, (UB)( len >> 8 ));
	ring_byte(c, at + 3, (UB)( len >> 16 ));
	off = ( at + RI_HEAD ) & ( c->rcap - 1 );
	*p_a = c->rb + off;
	*p_na = ( off + (UW)len > c->rcap ) ? (INT)( c->rcap - off ) : len;
	*p_b = c->rb;
	if ( used + RI_HEAD + (UW)len > c->rcap / 2 ) c->rgrow = TRUE;
	return TRUE;
}

/* The item made known, its bytes there before the place that says so */
LOCAL void ring_done( BTC *c, INT len )
{
	__sync_synchronize();
	c->tail += RI_HEAD + (UW)len;
}

/* What a USB stream has had, out of its buffer; called with the USB manager's lock held */
EXPORT void knl_btx_ring_dma( BTC *c, UB kind, DMABUF *b, INT off, INT len )
{
	UB	*pa, *pb;
	INT	na;
	UINT	im;

	ISpinLock(&c->rlk, &im);
	if ( ring_room(c, kind, len, &pa, &na, &pb) ) {
		knl_dmabuf_read(b, off, pa, na);
		if ( na < len ) knl_dmabuf_read(b, off + na, pb, len - na);
		ring_done(c, len);
	}
	ISpinUnlock(&c->rlk, &im);
	c->last_busy = knl_usb_ms();
	(void)tk_sig_sem(c->sem, 1);
}

/*
 * What a way other than USB has had from the controller, a whole event
 * or ACL packet, into the ring as one item. From an interrupt handler
 * too.
 */
EXPORT void knl_btx_ring_in( BTC *c, UB kind, CONST UB *b, INT len )
{
	UB	*pa, *pb;
	INT	na;
	UINT	im;

	if ( len <= 0 ) return;
	ISpinLock(&c->rlk, &im);
	if ( ring_room(c, kind, len, &pa, &na, &pb) ) {
		knl_memcpy(pa, b, na);
		if ( na < len ) knl_memcpy(pb, b + na, len - na);
		ring_done(c, len);
	}
	ISpinUnlock(&c->rlk, &im);
	(void)tk_sig_sem(c->sem, 1);
}

/* The ring made, at the start: FALSE when there is no room for it */
EXPORT BOOL knl_btx_ring_make( BTC *c )
{
	InitSpinLock(&c->rlk);
	c->rb = (UB *)Kmalloc(RING_FIRST);
	if ( c->rb == NULL ) return FALSE;
	c->rcap = RING_FIRST;
	c->head = c->tail = 0;
	return TRUE;
}

/*
 * In the controller's task: the ring made twice as big when it was half
 * full or something did not fit, what is in it kept in order; and what
 * was lost said.
 */
EXPORT void knl_btx_ring_grow( BTC *c )
{
	UB	*nb, *ob;
	UW	used, i, lost;
	UINT	im;

	if ( !c->rgrow ) return;
	nb = ( c->rcap * 2 <= RING_LIMIT ) ? (UB *)Kmalloc(c->rcap * 2) : NULL;
	ISpinLock(&c->rlk, &im);
	lost = c->rlost;
	c->rlost = 0;
	c->rgrow = FALSE;
	ob = NULL;
	if ( nb != NULL ) {
		used = c->tail - c->head;
		for ( i = 0; i < used; i++ ) nb[i] = c->rb[( c->head + i ) & ( c->rcap - 1 )];
		ob = c->rb;
		c->rb = nb;
		c->rcap *= 2;
		c->head = 0;
		c->tail = used;
	}
	ISpinUnlock(&c->rlk, &im);
	if ( ob != NULL ) Kfree(ob);
	if ( lost > 0 ) {
		DLOG(BT, (UB *)"bt: %d packets from the controller lost: the ring of %d bytes was full%s\n",
			  (INT)lost, (INT)c->rcap / ( nb != NULL ? 2 : 1 ), ( nb != NULL ) ? ", made bigger" :
			  ( c->rcap * 2 > RING_LIMIT ) ? ", which is as big as it may be" : ", and no room to make it bigger");
	}
}

/*
 * The next item of the ring, whole in c->ri: its kind, its bytes and
 * their length. FALSE when there is none. One whose room cannot be had
 * is let go and said.
 */
EXPORT BOOL knl_btx_ring_take( BTC *c, UB *p_kind, CONST UB **p_b, INT *p_len )
{
	for ( ;; ) {
		UW	h = c->head, m, i;
		INT	len;
		UB	kind;

		if ( h == c->tail ) return FALSE;
		__sync_synchronize();		/* the item's bytes after the place that said it is there */
		m = c->rcap - 1;
		kind = c->rb[h & m];
		len = c->rb[( h + 1 ) & m] | ( c->rb[( h + 2 ) & m] << 8 ) | ( c->rb[( h + 3 ) & m] << 16 );
		if ( len > c->ri_cap ) {
			INT	cap = ( c->ri_cap > 0 ) ? c->ri_cap : 512;
			UB	*nb;

			while ( cap < len ) cap *= 2;
			nb = (UB *)Kmalloc((SZ)cap);
			if ( nb == NULL ) {
				DLOG(BT, (UB *)"bt: a packet of %d bytes from the controller let go: no room for it\n", len);
				c->head = h + RI_HEAD + (UW)len;
				continue;
			}
			if ( c->ri != NULL ) Kfree(c->ri);
			c->ri = nb;
			c->ri_cap = cap;
		}
		for ( i = 0; i < (UW)len; i++ ) c->ri[i] = c->rb[( h + RI_HEAD + i ) & m];
		__sync_synchronize();
		c->head = h + RI_HEAD + (UW)len;
		*p_kind = kind;
		*p_b = c->ri;
		*p_len = len;
		return TRUE;
	}
}
