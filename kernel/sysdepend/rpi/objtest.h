/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	objtest.h
 *	The checks on the board (objtest.c), and what they need to know of
 *	each: objtest.c of rpi4 and rpi5 has knl_objtest_board
 */

#ifndef __RPI_OBJTEST_H__
#define __RPI_OBJTEST_H__

#include <tk/typedef.h>

/* The activity LED: its bank, its line in the bank's record, lit and dark */
typedef struct {
	INT		bank;
	CONST char	*pin;		/* what the line begins with */
	CONST char	*lit, *dark;
	CONST char	*told;		/* what the console is told */
} T_OBJTEST_LED;

/* A pin the kernel or the board has, and a line that would set it: refused (E_BUSY) */
typedef struct {
	INT		bank;
	CONST char	*line;
} T_OBJTEST_OWN;

typedef struct {
	CONST INT	*pins;		/* the pins of each bank */
	INT		nbanks;
	INT		pull_bank;	/* the bank GPIO 26 is in */
	T_OBJTEST_LED	led;
	T_OBJTEST_OWN	own[2];
	CONST char	*own_told;	/* what the console is told, a %d for the answer of each */
	BOOL		rng200;		/* the hardware's random generator is read too */
	void		(*first)( void );	/* the board's own checks, before the others; NULL none */
	void		(*after_usb)( void );	/* and after the USB devices' */
} T_OBJTEST_BOARD;

IMPORT CONST T_OBJTEST_BOARD	knl_objtest_board;

/* One check done: its line on the console, counted for the summary; what may be NULL */
IMPORT void	knl_objtest_note( CONST char *name, BOOL ok, CONST char *what );

#endif /* __RPI_OBJTEST_H__ */
