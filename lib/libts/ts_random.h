/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts_random.h
 *	The key to the random source object 乱数 (ts_random.c), for the
 *	libraries that read it themselves (lib/libcxxrt, lib/libposix)
 */

#ifndef __TS_RANDOM_H__
#define __TS_RANDOM_H__

#include <tk/typedef.h>

IMPORT ID ts_random_key( void );	/* opened the first time; an error code when it cannot be */

#endif /* __TS_RANDOM_H__ */
