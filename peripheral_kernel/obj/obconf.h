/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obconf.h
 *	The settings objects opened and read (obconf.c), for the files that
 *	apply the settings
 */

#ifndef __OBCONF_H__
#define __OBCONF_H__

#include <ts/uuid.h>

/* A settings object opened: one busy for a moment is waited for, up to a second */
IMPORT ID   knl_conf_open( CONST TS_UUID *u, UINT ops );
/*
 * Record 1 of the settings object システム links with role (fixed by
 * default), whole, in a buffer of its own (*p_text, Kfree it): its length
 * or an error
 */
IMPORT INT  knl_conf_text_of( CONST char *role, CONST char *fixed, UB **p_text );
/* A line's value whole, however long, as a string of its own (Kfree it); NULL for none */
IMPORT char *knl_conf_dup( CONST UB *text, INT len, CONST char *key );
/* The processors' clock and roles, as the machine's settings text of len bytes says */
IMPORT void knl_conf_cpu( CONST UB *text, INT len );

#endif /* __OBCONF_H__ */
