/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tm_log.h
 *	What the console's log (libtm.c) tells the kernel
 */

#ifndef __TM_LOG_H__
#define __TM_LOG_H__

#include <ts/ob.h>

IMPORT T_OBEDGE	knl_tm_log_edge;	/* raised by what is written */
IMPORT UD   tm_log_at( void );		/* bytes ever written */
IMPORT INT  tm_log_size( void );	/* and how many the log keeps */

#endif /* __TM_LOG_H__ */
