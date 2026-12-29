/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	snd_ext.h
 *	What the sound driver gives the peripheral kernel, besides ts/snd.h
 */

#ifndef __SND_EXT_H__
#define __SND_EXT_H__

/* snd.c: told of what plays sound as it changes */
IMPORT void knl_snd_arm( void );

#endif /* __SND_EXT_H__ */
