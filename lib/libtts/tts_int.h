/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tts_int.h
 *	Inside lib/libtts: the engines (tts_eng.c), one call at a time.
 *	Only plain C types are used, as the engines' own headers have names
 *	the system's headers have too.
 */

#ifndef __TTS_INT_H__
#define __TTS_INT_H__

int tts_ja( const char *utf8, double speed, double pitch, double volume, short **pcm, int *n, int *hz );
int tts_en( const char *utf8, double speed, double pitch, double volume, short **pcm, int *n, int *hz );

#endif /* __TTS_INT_H__ */
