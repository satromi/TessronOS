/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ns16550.h
 *	The registers of a 16550 reached through I/O ports, for the driver of
 *	the serial ports (ser.c)
 */

#ifndef __SER_NS16550_H__
#define __SER_NS16550_H__

#include "../serport.h"

/* 16550 registers, from the port's base (UART_* of sysdef.h, and these) */
#define UART_IIR	2		/* read: what is pending */
#define UART_DLL	0		/* with LCR_DLAB */
#define UART_DLM	1
#define UART_SCR	7
#define LCR_8N1		0x03
#define LCR_DLAB	0x80
#define FCR_ON		0x07		/* FIFOs on and emptied, trigger at 1 byte */
#define MCR_DTR_RTS	0x03
#define MCR_OUT2	0x08		/* lets the interrupt out to the board */
#define IER_RX		0x01		/* data or its time-out */
#define LSR_TEMT	0x40

#define SER_CLOCK	1843200		/* the divisor latch counts this over sixteen */
#define SER_SPEED_MAX	115200
#define SER_INT_SHARED	1		/* COM1 and COM3 are on one interrupt, COM2 and COM4 on another */

Inline UB ns_rd( SERPORT *p, UW off )
{
	return in_port_b((UH)( p->base + off ));
}

Inline void ns_wr( SERPORT *p, UW off, UB v )
{
	out_port_b((UH)( p->base + off ), v);
}

/* A byte off the FIFO, FALSE when it is empty */
Inline BOOL ser_hw_get( SERPORT *p, UB *c )
{
	if ( ( ns_rd(p, UART_LSR) & UART_LSR_DR ) == 0 ) {
		return FALSE;
	}
	*c = ns_rd(p, UART_RBR);
	return TRUE;
}

/* The interrupt taken, its FIFO emptied */
Inline void ser_hw_ack( SERPORT *p )
{
	(void)ns_rd(p, UART_IIR);
}

/* A byte sent, once there is room for it */
Inline void ser_hw_put( SERPORT *p, UB c )
{
	while ( ( ns_rd(p, UART_LSR) & UART_LSR_THRE ) == 0 ) {
		CpuRelax();		/* the holding register is full */
	}
	ns_wr(p, UART_THR, c);
}

/* The speed set through the divisor latch. The caller keeps others from sending */
Inline ER ser_hw_speed( SERPORT *p, UW speed )
{
	UW	div = SER_CLOCK / 16 / speed;

	if ( div == 0 || div > 0xffff ) {
		return E_PAR;
	}
	while ( ( ns_rd(p, UART_LSR) & LSR_TEMT ) == 0 ) {
		CpuRelax();
	}
	ns_wr(p, UART_LCR, LCR_DLAB | LCR_8N1);
	ns_wr(p, UART_DLL, (UB)div);
	ns_wr(p, UART_DLM, (UB)( div >> 8 ));
	ns_wr(p, UART_LCR, LCR_8N1);
	return E_OK;
}

/*
 * 8 bits, no parity, one stop bit, the FIFOs on and emptied, the
 * interrupt off; the speed 115200 with dfltspeed, else as it is
 */
Inline void ser_hw_setup( SERPORT *p, BOOL dfltspeed )
{
	ns_wr(p, UART_IER, 0);
	if ( dfltspeed ) {
		ns_wr(p, UART_LCR, LCR_DLAB | LCR_8N1);
		ns_wr(p, UART_DLL, (UB)( SER_CLOCK / 16 / 115200 ));
		ns_wr(p, UART_DLM, 0);
	}
	ns_wr(p, UART_LCR, LCR_8N1);
	ns_wr(p, UART_FCR, FCR_ON);
	ns_wr(p, UART_MCR, MCR_DTR_RTS | MCR_OUT2);
	(void)ns_rd(p, UART_LSR);
	(void)ns_rd(p, UART_RBR);
	(void)ns_rd(p, UART_IIR);
}

/* What comes in raises the interrupt, or nothing does */
Inline void ser_hw_int( SERPORT *p, BOOL on )
{
	ns_wr(p, UART_IER, on ? IER_RX : 0);
}

#endif /* __SER_NS16550_H__ */
