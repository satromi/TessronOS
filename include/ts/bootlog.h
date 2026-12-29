/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	bootlog.h
 *	The record of the console kept in files (kernel/sysdepend/x64/bootlog.c)
 *
 *	Only a PC keeps one. Whoever is compiled for the other machines too
 *	names what it calls weak (#pragma weak) and asks whether it is there.
 */

#ifndef __TS_BOOTLOG_H__
#define __TS_BOOTLOG_H__

#include <tk/typedef.h>

/* The files written once more soon: something worth keeping was said */
IMPORT void knl_bootlog_soon( void );

/* Where the record ends now, and its last lines before a place in it */
IMPORT UD   knl_bootlog_head( void );
IMPORT void knl_bootlog_tail( UD until, INT lines, void (*out)( CONST UB *s, INT n ) );

#endif /* __TS_BOOTLOG_H__ */
