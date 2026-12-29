/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bt_usb.c
 *	A Bluetooth controller on USB (design 6.8).
 *
 *	A USB controller (class 0xE0, subclass 1, protocol 1) takes commands
 *	as class requests to the device, gives events on an interrupt
 *	endpoint and ACL data on a bulk pair. The streams' callbacks run with
 *	the USB manager's lock held and cannot wait, so what comes is put in
 *	the controller's ring (bt_hci.c), and the controller's task, which is
 *	the protocol stack's (peripheral_kernel/bt/bt.c), takes it from there.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/bt.h>
#include <ts/board.h>
#include "../usb/usbdev.h"
#include "bthci.h"

#define USB_CLASS_WIRELESS	0xE0
#define USB_VID_INTEL		0x8087
#define REQ_HCI_COMMAND		0x00

#define EV_MAX			64
#define ACL_IN_XFER		64

LOCAL BTC	*usb_c = NULL;		/* the controller here that is in use, NULL none */

/* ---------------------------------------------------------------- what comes */

LOCAL void ev_xfer( void *ctx, DMABUF *b, INT off, INT len, INT err )
{
	if ( err == 0 && len > 0 ) knl_btx_ring_dma((BTC *)ctx, RK_EVENT, b, off, len);
}

LOCAL void acl_xfer( void *ctx, DMABUF *b, INT off, INT len, INT err )
{
	if ( err == 0 && len > 0 ) knl_btx_ring_dma((BTC *)ctx, RK_ACL, b, off, len);
}

/* ---------------------------------------------------------------- what goes, and the adapter suspended */

/*
 * The adapter suspended while idle, as a USB device may be: allowed
 * unless the start-up setting says "btusb.enable_autosuspend=0"; after
 * AUTOSUSP_MS with nothing sent or received, while it has no connection,
 * no search (an inquiry or an active LE scan), no command, frame or event
 * waiting, and is up. Its remote wakeup is on while suspended, so that
 * an event (a connection asked for by a device, an advertisement of a
 * passive scan) brings it back; anything to send brings it back first.
 */
#define AUTOSUSP_MS	2000

/* Nothing came from the adapter that its task has yet to take, and nothing went either way of late */
LOCAL BOOL usb_quiet( BTC *c )
{
	return (BOOL)( c->head == c->tail && (W)( knl_usb_ms() - c->last_busy ) >= AUTOSUSP_MS );
}

/* In the controller's task, while the stack has nothing going on with it */
LOCAL void usb_idle( BTC *c )
{
	if ( !c->autosusp || c->dev == NULL || c->dev->suspended || !usb_quiet(c) ) return;
	knl_usb_lock();
	if ( !c->gone && usb_quiet(c) ) (void)knl_usb_dev_suspend(c->dev, TRUE);
	knl_usb_unlock();
}

/* With the manager's lock held: the adapter brought back before anything goes to it */
LOCAL ER usb_awake( BTC *c )
{
	c->last_busy = knl_usb_ms();
	return c->dev->suspended ? knl_usb_dev_resume(c->dev) : E_OK;
}

LOCAL ER usb_cmd( BTC *c, UB *b, INT n )
{
	ER	er;

	knl_usb_lock();
	er = c->gone ? E_IO : usb_awake(c);
	if ( er >= E_OK ) er = knl_usb_control(c->dev, USB_RT_CLASS, REQ_HCI_COMMAND, 0, 0, b, (UH)n, NULL);
	knl_usb_unlock();
	return er;
}

LOCAL ER usb_acl( BTC *c, UB *b, INT n )
{
	INT	got = 0;
	ER	er;

	knl_usb_lock();
	er = c->gone ? E_IO : usb_awake(c);
	if ( er >= E_OK ) er = c->dev->hc->ops->bulk(c->dev->hc, c->dev, &c->ep_out, b, n, &got, 1000);
	knl_usb_unlock();
	return er;
}

/* ISO data goes on the same bulk endpoint as ACL data */
LOCAL CONST BTTRANS	usb_tr = { usb_cmd, usb_acl, NULL, usb_acl, NULL, NULL, usb_idle };	/* SCO on the voice interface (bt_hfp.c) */

EXPORT BOOL knl_bt_match( USBDEV *dev )
{
	UB	*p, *end;

	if ( dev->cfg == NULL ) return FALSE;
	end = dev->cfg + dev->cfglen;
	for ( p = dev->cfg; p != NULL; p = knl_usb_next_desc(p, end) ) {
		if ( p[1] == USB_DT_INTERFACE && p[0] >= 9 && p[3] == 0
		  && p[5] == USB_CLASS_WIRELESS && p[6] == 1 && p[7] == 1 ) return TRUE;
	}
	return FALSE;
}

/* With the manager's lock held */
EXPORT ER knl_bt_attach( USBDEV *dev )
{
	UB	*p, *end = dev->cfg + dev->cfglen, *ev_d = NULL, *in_d = NULL, *out_d = NULL;
	BOOL	in = FALSE;
	BTC	*c;
	USBEP	ep;
	T_CSEM	cs;
	ER	er;
	CONST T_BTHOOK	*h = knl_bt_hook_of();

	if ( h == NULL ) return E_OBJ;
	if ( h->ctl() != NULL ) {
		DLOG(BT, (UB *)"bt: a second controller left alone\n");
		return E_LIMIT;
	}
	for ( p = dev->cfg; p != NULL; p = knl_usb_next_desc(p, end) ) {
		if ( p[1] == USB_DT_INTERFACE && p[0] >= 9 ) {
			in = (BOOL)( p[3] == 0 && p[5] == USB_CLASS_WIRELESS && p[6] == 1 && p[7] == 1 && p[2] == 0 );
		}
		if ( !in || p[1] != USB_DT_ENDPOINT || p[0] < 7 ) continue;
		if ( ( p[3] & 3 ) == USB_EP_INTR && ( p[2] & 0x80 ) != 0 ) ev_d = p;
		if ( ( p[3] & 3 ) == USB_EP_BULK && ( p[2] & 0x80 ) != 0 ) in_d = p;
		if ( ( p[3] & 3 ) == USB_EP_BULK && ( p[2] & 0x80 ) == 0 ) out_d = p;
	}
	if ( ev_d == NULL || in_d == NULL || out_d == NULL ) {
		DLOG(BT, (UB *)"bt: an interface without its endpoints\n");
		return E_NOEXS;
	}
	c = (BTC *)Kcalloc(1, sizeof(BTC));
	if ( c == NULL ) return E_NOMEM;
	if ( !knl_btx_ring_make(c) ) {
		Kfree(c);
		return E_NOMEM;
	}
	c->tr = &usb_tr;
	c->dev = dev;
	{
		UB	v[4];

		/* suspended while idle unless the start-up setting says "btusb.enable_autosuspend=0" */
		c->autosusp = !( knl_bootarg(knl_bootargs, "btusb.enable_autosuspend", v, sizeof(v))
				 && ( v[0] == '0' || v[0] == 'n' || v[0] == 'N' ) );
		c->last_busy = knl_usb_ms();
	}
	c->intel = (BOOL)( GET16(dev->ddesc + 8) == USB_VID_INTEL );
	c->st.state = BT_ST_STARTING;
	c->st.vid = (UH)GET16(dev->ddesc + 8);
	c->st.pid = (UH)GET16(dev->ddesc + 10);
	cs.exinf = NULL;
	cs.sematr = TA_TFIFO | TA_FIRST;
	cs.isemcnt = 0;
	cs.maxsem = RING_SEM_MAX;
	c->sem = tk_cre_sem(&cs);
	if ( c->sem <= 0 ) {
		Kfree(c->rb);
		Kfree(c);
		return E_LIMIT;
	}
	knl_usb_ep_from_desc(&c->ep_out, dev, out_d, NULL);
	knl_usb_ep_from_desc(&ep, dev, ev_d, NULL);
	er = dev->hc->ops->stream_open(dev->hc, dev, &ep, ( ep.size < EV_MAX ) ? EV_MAX : ep.size, ev_xfer, c, &c->ev_pipe);
	if ( er >= E_OK ) {
		knl_usb_ep_from_desc(&ep, dev, in_d, NULL);
		er = dev->hc->ops->stream_open(dev->hc, dev, &ep, ( ep.size > ACL_IN_XFER ) ? ep.size : ACL_IN_XFER, acl_xfer, c, &c->acl_pipe);
	}
	if ( er < E_OK ) {
		DLOG(BT, (UB *)"bt: its streams not opened (%d)\n", (INT)er);
		if ( c->ev_pipe != NULL ) dev->hc->ops->stream_close(dev->hc, c->ev_pipe);
		tk_del_sem(c->sem);
		Kfree(c->rb);
		Kfree(c);
		return er;
	}
	h->start(c);
	usb_c = c;
	DLOG(BT, (UB *)"bt: controller %04x:%04x%s\n", GET16(dev->ddesc + 8), GET16(dev->ddesc + 10), c->intel ? " (Intel)" : "");
	return E_OK;
}

/* With the manager's lock held */
EXPORT void knl_bt_detach( USBDEV *dev )
{
	BTC	*c = usb_c;

	if ( c == NULL || c->dev != dev ) return;
	c->gone = TRUE;
	if ( c->ev_pipe != NULL ) dev->hc->ops->stream_close(dev->hc, c->ev_pipe);
	if ( c->acl_pipe != NULL ) dev->hc->ops->stream_close(dev->hc, c->acl_pipe);
	knl_bt_hook_of()->gone(c);
	usb_c = NULL;
	DLOG(BT, (UB *)"bt: controller gone\n");
	/* the task and the room are left: the task may be in a call that holds a pointer to them */
}
