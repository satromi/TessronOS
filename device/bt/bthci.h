/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bthci.h
 *	The Bluetooth controllers' drivers (design 6.8): what the USB and the
 *	UART transports (bt_usb.c, bt_uart.c), the makers' starts (bt_intel.c,
 *	bt_bcm.c) and the ring of what a controller sends (bt_hci.c) share,
 *	and what they and the protocol stack above them
 *	(peripheral_kernel/bt) have between them: the controller BTC, how it
 *	is reached (BTTRANS), and the functions the stack registers for the
 *	drivers (T_BTHOOK).
 */

#ifndef __BTHCI_H__
#define __BTHCI_H__

/* The controller, and what of the stack's hangs on it (peripheral_kernel/bt/btint.h) */
typedef struct bt_ctl	BTC;
typedef struct btpeer	PEER;
typedef struct btfound	BTFOUND;
typedef struct btcmdq	BTCMDQ;
typedef struct btframe	BTFRAME;

/*
 * What comes from the controller waits in a ring of bytes, each item a
 * head of four bytes (its kind, its length in 24 bits) and its bytes. The
 * ring starts at RING_FIRST and is doubled by the controller's task once
 * it is half full; RING_LIMIT is what it may take, so that a controller
 * gone wrong does not take all the memory: past it what does not fit is
 * counted and said on the console.
 */
#define RING_FIRST		( 16 * 1024 )
#define RING_LIMIT		( 1024 * 1024 )
#define RING_SEM_MAX		0x7fffffff	/* the ring's semaphore counts every item */
#define HCI_PARAM_MAX		255	/* a command's parameters: their length is one byte (Core 5.4 Vol 4 Part E 5.4.1) */

/* The kinds of what comes in the ring */
#define RK_EVENT		0
#define RK_ACL			1
#define RK_SCO			2

/*
 * How the controller is reached: on USB (bt_usb.c), or on a UART in H4
 * (bt_uart.c). A command is its opcode, its length and its parameters;
 * an ACL packet its header and its data. What comes back goes into the
 * ring, as knl_btx_ring_in puts it. prep runs in the controller's task
 * before the ordinary start, NULL for nothing: FALSE leaves the
 * controller, the reason in its state.
 */
typedef struct {
	ER	(*cmd)( struct bt_ctl *c, UB *b, INT n );
	ER	(*acl)( struct bt_ctl *c, UB *b, INT n );
	BOOL	(*prep)( struct bt_ctl *c );
	ER	(*iso)( struct bt_ctl *c, UB *b, INT n );	/* an ISO data packet, NULL where none can go */
	ER	(*sco)( struct bt_ctl *c, UB *b, INT n );	/* an SCO data packet on the HCI, NULL where none can go */
	void	(*rx_size)( struct bt_ctl *c, INT n );	/* the longest packet the controller sends is n bytes; NULL nothing to do */
	void	(*idle)( struct bt_ctl *c );	/* each round of the task with no link, search or command going on; NULL nothing to do */
} BTTRANS;

/*
 * The controller. Its driver makes it and fills in how it is reached;
 * from "the start" on it is the stack's, but for the state, the step and
 * the marks of its kind that a maker's start leaves there.
 */
struct bt_ctl {
	CONST BTTRANS	*tr;
	void		*tr_ctx;	/* what the way it is reached keeps of its own */
	USBDEV		*dev;
	USBPIPE		*ev_pipe, *acl_pipe;
	USBEP		ep_out;
	BOOL		gone;
	ID		sem, tsk;
	T_SPLOCK	rlk;		/* the ring's writers, and its growing */
	UB		*rb;		/* the ring: items of a head and their bytes */
	UW		rcap;		/* its bytes, a power of two */
	volatile UW	head, tail;	/* where its items are, in bytes, running on past rcap */
	volatile BOOL	rgrow;		/* half full: the task makes it bigger */
	volatile UW	rlost;		/* items that did not fit */
	UB		*ri;		/* the item taken out of it, whole */
	INT		ri_cap;
	UB		ev[2 + 255];	/* an event coming in pieces: its length is one byte */
	INT		ev_have;
	UB		*acl;		/* and an ACL packet, as long as its header says */
	INT		acl_have, acl_cap;
	/* the start */
	INT		step;
	BOOL		ready;
	BOOL		cmd_busy;
	UH		cmd_op;
	UW		cmd_ms;		/* when the command went */
	UB		lmp[8];		/* its LMP features, as Read Local Supported Features answered */
	UB		sco_mtu;	/* the data of one SCO packet on the HCI (Read Buffer Size) */
	UH		sco_num;	/* and the packets it holds */
	BOOL		sco_hci;	/* its SCO goes to the host on the HCI, not to pins of its own (bt_bcm.c) */
	/* the commands waiting their turn, in order */
	BTCMDQ		*q_first, *q_last;
	UB		addr[6];
	BOOL		intel;
	UB		addr_status;	/* what asking its address answered */
	BOOL		has_le;
	T_BTSTATE	st;		/* what the device object tells */
	/* requests from outside */
	volatile INT	req_scan_s;
	volatile BOOL	req_pair, req_forget;
	UB		pair_addr[6], forget_addr[6];
	/* the one device that may pair now: the one a person chose, until pair_until (ms) */
	BOOL		pair_on;
	UB		pair_ok[6];
	UW		pair_until;
	BOOL		obj_up;
	BOOL		recalled;	/* the devices kept have been read */
	BOOL		scanning;	/* a search: the inquiry, then the names it did not tell */
	BOOL		inq_on;		/* the inquiry itself */
	UW		scan_at;	/* when the scan was asked of the controller (ms) */
	/*
	 * The devices the search found, as many as it finds. Each is room
	 * of its own, never let go: a new search uses them again. The table
	 * is made anew twice as big when full, the old one kept, so that a
	 * reader in another task that took nfound and then found stays in it.
	 */
	volatile INT	nfound;
	BTFOUND		* volatile *found;
	INT		found_cap, found_made;
	BOOL		naming;		/* a Remote Name Request of the search is out */
	UB		name_addr[6];
	UW		name_due;
	/* a device whose BR/EDR side is paired once its LE link has gone */
	BOOL		fb_on;
	UH		fb_handle;
	UB		fb_addr[6];
	UB		fb_name[BT_NAME_MAX + 1];
	/* the devices paired or being, grown as the found ones are */
	volatile INT	npeer;
	PEER		* volatile *peer;
	INT		peer_cap;
	/* what goes out: frames in order, as the controller has room for their packets */
	UH		acl_len, le_len;	/* the data of one packet */
	INT		acl_room, le_room;	/* the packets it can hold now */
	BTFRAME		*tx_first, *tx_last;
	INT		tx_count, tx_off;
	UB		*txp;		/* one packet going out */
	INT		txp_cap;
	/* LE */
	BOOL		le_scan_on, le_scan_active;
	BOOL		le_user_scan;
	PEER		*le_conn;	/* the connection being made */
	UW		le_conn_due;
	BOOL		le_conn_cancelled;
	INT		le_other;	/* devices seen that do not say they are for input */
	/* LE: what the controller can do, and its ISO packets (bt_iso.c) */
	UB		le_feat[8];
	BOOL		has_ext_adv;	/* extended advertising: the scan and the connection by the extended commands */
	BOOL		has_cis;	/* the central of CISes, with buffers for them: LE Audio */
	UH		iso_len;	/* the data of one ISO packet */
	INT		iso_room;	/* the ISO packets it can hold now */
	/* the USB device suspended while idle (bt_usb.c) */
	BOOL		autosusp;	/* allowed */
	volatile UW	last_busy;	/* when something last went to it or came from it (ms) */
};

/*
 * What the protocol stack does for the drivers, registered once at the
 * start of the system before any of them starts (knl_bt_hook). Before
 * that no controller is taken.
 */
typedef struct {
	/* The controller in use, NULL none: one is used, another is left alone */
	BTC	*(*ctl)( void );
	/* c, made by its driver and able to receive, is the one in use from here, its task started */
	void	(*start)( BTC *c );
	/* A controller made for a transport, and started: NULL when one is in use already or there is no room */
	BTC	*(*open)( CONST BTTRANS *tr, void *ctx );
	/* c, marked gone and its streams closed, is no longer in use; its room is left, as its task may be in a call with it */
	void	(*gone)( BTC *c );
	/* A notice of the adapter to the persons (SN_*): it waits for the object layer, so not from a handler */
	void	(*note)( INT level, CONST char *key, CONST char *title, CONST char *what, CONST char *todo );
} T_BTHOOK;

/* bt_hci.c */
IMPORT void	knl_bt_hook( CONST T_BTHOOK *h );
IMPORT CONST T_BTHOOK *knl_bt_hook_of( void );	/* NULL until it is registered */
IMPORT void	knl_bt_drv_note( INT level, CONST char *key, CONST char *title, CONST char *what, CONST char *todo );
IMPORT UB	*knl_bt_drv_firmware( CONST char *uuid, INT wait_ms, INT *p_n );
IMPORT BOOL	same_bt_bytes( CONST void *a, CONST void *b, INT n );
IMPORT UW	knl_btx_now( void );
IMPORT void	knl_btx_ring_in( BTC *c, UB kind, CONST UB *b, INT len );
IMPORT void	knl_btx_ring_dma( BTC *c, UB kind, DMABUF *b, INT off, INT len );	/* the same, out of a USB transfer's buffer */
IMPORT BOOL	knl_btx_ring_make( BTC *c );	/* FALSE: no room for it */
IMPORT BOOL	knl_btx_ring_take( BTC *c, UB *p_kind, CONST UB **p_b, INT *p_len );
IMPORT void	knl_btx_ring_grow( BTC *c );

/* bt_intel.c */
IMPORT BOOL	knl_bti_load( BTC *c );
IMPORT void	knl_bti_log_bytes( CONST char *what, CONST UB *b, INT n );

#endif /* __BTHCI_H__ */
