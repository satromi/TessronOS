/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	omlayer.h
 *	Inside the outer kernel: what the store of objects gives the
 *	object layer as the windows start
 */

#ifndef __OMLAYER_H__
#define __OMLAYER_H__

/* How the objects are shown and what follows their changes, registered (T_OBVIEW, T_OBCHG in obj/obj.h) */
IMPORT void knl_om_regist( void );

#endif /* __OMLAYER_H__ */
