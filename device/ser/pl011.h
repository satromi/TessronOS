/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pl011.h
 *	The registers of a PL011, for the driver of the serial ports (ser.c)
 */

#ifndef __SER_PL011_H__
#define __SER_PL011_H__

#include "serport.h"

/* PL011 */
#define PL_DR		0x00
#define PL_FR		0x18
#define PL_IBRD		0x24
#define PL_FBRD		0x28
#define PL_LCRH		0x2c
#define PL_CR		0x30
#define PL_IFLS		0x34
#define PL_IMSC		0x38
#define PL_ICR		0x44

#define FR_BUSY		0x0008
#define FR_RXFE		0x0010
#define FR_TXFF		0x0020
#define LCRH_FEN	0x0010
#define LCRH_WLEN_8	0x0060
#define CR_UARTEN	0x0001
#define CR_TXE		0x0100
#define CR_RXE		0x0200
#define IM_RX		0x0010		/* the FIFO passed its mark */
#define IM_RT		0x0040		/* bytes have waited in it */

#define SER_SPEED_MAX	4000000
#define SER_INT_SHARED	0		/* each port has an interrupt of its own */

Inline UW pl_rd( SERPORT *p, UW off )
{
	return in_w(p->base + off);
}

Inline void pl_wr( SERPORT *p, UW off, UW v )
{
	out_w(p->base + off, v);
}

/* A byte off the FIFO, FALSE when it is empty */
Inline BOOL ser_hw_get( SERPORT *p, UB *c )
{
	if ( ( pl_rd(p, PL_FR) & FR_RXFE ) != 0 ) {
		return FALSE;
	}
	*c = (UB)pl_rd(p, PL_DR);
	return TRUE;
}

/* The interrupt taken, its FIFO emptied */
Inline void ser_hw_ack( SERPORT *p )
{
	pl_wr(p, PL_ICR, IM_RX | IM_RT);
}

/* A byte sent, once there is room for it */
Inline void ser_hw_put( SERPORT *p, UB c )
{
	while ( ( pl_rd(p, PL_FR) & FR_TXFF ) != 0 ) {
		;			/* the FIFO is full */
	}
	pl_wr(p, PL_DR, c);
}

/*
 * The speed set: the divisor is the clock over sixteen times the speed,
 * kept in six fractional bits, which clk * 4 / speed gives at once. The
 * caller keeps others from sending.
 */
Inline ER ser_hw_speed( SERPORT *p, UW speed )
{
	UW	div;

	if ( p->clock == 0 ) {
		return E_OK;
	}
	while ( ( pl_rd(p, PL_FR) & FR_BUSY ) != 0 ) {
		;
	}
	pl_wr(p, PL_CR, 0);
	div = (UW)( ( (UD)p->clock * 4 ) / speed );
	pl_wr(p, PL_IBRD, div / 64);
	pl_wr(p, PL_FBRD, div % 64);
	pl_wr(p, PL_LCRH, LCRH_WLEN_8 | LCRH_FEN);	/* takes the divisor in */
	pl_wr(p, PL_CR, CR_UARTEN | CR_TXE | CR_RXE);
	return E_OK;
}

/*
 * The FIFOs on, the port on, its interrupts off. What is already set up
 * stays, and the speed is what the firmware or the monitor gave it, so
 * dfltspeed asks nothing here.
 */
Inline void ser_hw_setup( SERPORT *p, BOOL dfltspeed )
{
	(void)dfltspeed;
	if ( ( pl_rd(p, PL_CR) & CR_UARTEN ) == 0 ) {
		pl_wr(p, PL_LCRH, LCRH_WLEN_8 | LCRH_FEN);
		pl_wr(p, PL_CR, CR_UARTEN | CR_TXE | CR_RXE);
	}
	pl_wr(p, PL_IMSC, 0);
	pl_wr(p, PL_ICR, 0x7FF);
}

/* What comes in raises the interrupt, or nothing does */
Inline void ser_hw_int( SERPORT *p, BOOL on )
{
	if ( on ) {
		pl_wr(p, PL_IFLS, 0);		/* a mark of an eighth */
	}
	pl_wr(p, PL_IMSC, on ? ( IM_RX | IM_RT ) : 0);
}

#endif /* __SER_PL011_H__ */
