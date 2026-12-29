/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtrtc.h
 *	Between the calendar (datetime.c) and the part of it for a real time
 *	clock that may keep the local time (rtclocal.c), which only the
 *	machines with such a clock have
 */

#ifndef _SYSMAN_DTRTC_H_
#define _SYSMAN_DTRTC_H_

#include <ts/dt.h>

/* What the calendar asks of it, given once (knl_dt_rtc_def) */
typedef struct {
	INT	(*put)( UB *v, INT n, INT max );	/* its members added to the calendar's metadata */
	void	(*stored)( void );			/* these were written */
	void	(*conf_read)( ID key );			/* its members read, the calendar open */
	void	(*loaded)( void );			/* the calendar was read, or there is none */
	void	(*lock)( void );			/* one writer of the calendar at a time */
	void	(*unlock)( void );
	void	(*zone_moved)( void );			/* the system's zone was changed */
} T_DTRTC;

/* datetime.c */
IMPORT void	knl_dt_rtc_def( CONST T_DTRTC *rtc );
IMPORT BOOL	knl_dt_dst_at( TS_TIME t );		/* summer time at a moment (UTC), in the system's zone */
IMPORT ER	knl_dt_zone_store( ID key, INT minutes, CONST char *name );

/* rtclocal.c: from the start, before the system timer reads the clock */
IMPORT void	knl_dt_rtc_init( void );

#endif /* _SYSMAN_DTRTC_H_ */
