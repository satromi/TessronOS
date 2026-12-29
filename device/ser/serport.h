/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	serport.h
 *	A serial port, between the driver (ser.c), the registers of its kind
 *	of UART (pl011.h, x86_64/ns16550.h) and what finds the machine's
 *	ports (ser_pl011.c, x86_64/ser_16550.c)
 */

#ifndef __SERPORT_H__
#define __SERPORT_H__

#include <ts/ser.h>
#include <ts/ob.h>

#define SER_RING	4096		/* bytes kept of what came in */

typedef struct {
	UB		devnm[L_DEVNM + 1];
	UBINT		base;		/* registers: their address, or the I/O port they begin at */
	UINT		intno;		/* 0: polled */
	UW		clock;		/* what the divisor is taken from, 0: unknown */
	T_SERINFO	info;
	UB		ring[SER_RING];
	UW		head, tail;	/* taken at head, put at tail */
	T_SPLOCK	lk;		/* the ring, against the handler on another processor */
	ID		flgid;		/* something came in */
	ID		txmtx;		/* one writer at a time */
	TMO		rcvtmo;
	ID		devid;
	T_OBEDGE	rx_edge;	/* what came in, told (ts/ob.h): armed by a read that found nothing */
	volatile UW	rx_kick;	/* the edge to be kicked once the ring's lock is let go */
} SERPORT;

/* The ports, in the order of their names: never taken away */
IMPORT SERPORT	**knl_ser_tbl;
IMPORT INT	knl_ser_n;

/*
 * One port set up and registered as the next name: its registers, its
 * interrupt (0: none the driver can use, the port is polled), the clock
 * its divisor is taken from (0: unknown, the speed stays), what it is
 * called, and whether the monitor writes on it
 */
IMPORT ER	knl_ser_add( UBINT base, UINT intno, UW clock, CONST UB *label, BOOL console );

#endif /* __SERPORT_H__ */
