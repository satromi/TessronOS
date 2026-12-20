/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tts.h
 *	Speech synthesis (design 6.5.9)
 *
 *	Text in UTF-8 made into speech: Japanese by Open JTalk (MeCab with
 *	naist-jdic, hts_engine and the voice nitech_jp_atr503_m001, 48 kHz),
 *	English by Flite (the voice cmu_us_slt, 16 kHz). TTS_AUTO takes the
 *	Japanese voice when the text holds kana or kanji.
 *
 *	The dictionary and the Japanese voice are record 1 of the system
 *	object 音声合成の辞書 (SYSDEF_DICT_TTS), read the first time
 *	Japanese is spoken; the dictionary's files are kept compressed
 *	there and inflated then, once for all the processes that speak:
 *	into a memory object they map read only, kept while one maps it.
 *	English needs no data: Flite's voice is in the code.
 *
 *	The library is static (lib/libtts, built with tools/tts/build.sh
 *	into libtts.a) and is linked by programs of the C++ runtime
 *	(lib/libcxxrt): MeCab is C++, and tts_speak plays on a thread.
 *	Synthesis is done one call at a time; the calls may come from any
 *	thread.
 */

#ifndef __TS_TTS_H__
#define __TS_TTS_H__

#ifdef __cplusplus
extern "C" {
#endif

/* The voice */
#define TTS_AUTO	0		/* by the text: kana or kanji, Japanese */
#define TTS_JA		1		/* Open JTalk */
#define TTS_EN		2		/* Flite */

/*
 * How it is said: 'rate' the speed (1.0 the voice's own), 'pitch' the
 * height (1.0 the voice's own; Open JTalk takes it as semitones,
 * 12 * log2(pitch), Flite as the mean of its fundamental frequency),
 * 'volume' the loudness (0.0 to 1.0)
 */
typedef struct {
	double	rate;
	double	pitch;
	double	volume;
} TTS_OPT;

/* The voice TTS_AUTO takes for a text: TTS_JA or TTS_EN */
IMPORT INT tts_lang( const char *utf8 );

/*
 * The text made into 16-bit mono samples at the voice's rate (*hz):
 * the buffer from malloc (the caller frees it), its samples in *n. The
 * voice used (TTS_JA, TTS_EN), or 0 when nothing is said (an empty
 * text, the Japanese data missing). opt NULL is 1.0, 1.0, 1.0.
 */
IMPORT INT tts_synth( const char *utf8, INT lang, const TTS_OPT *opt, short **pcm, INT *n, INT *hz );

/*
 * The text spoken on the sound device, after what was asked before:
 * the call queues it and returns at once (E_OK, E_NOMEM). Each
 * utterance is made, then played on a channel of this process as it
 * is made room for, and the next is taken when it has played out.
 */
IMPORT ER  tts_speak( const char *utf8, INT lang, const TTS_OPT *opt );

/* What is being said stopped, and what is queued dropped */
IMPORT void tts_stop( void );

/* Whether something is being made, played or is queued */
IMPORT BOOL tts_busy( void );

/*
 * Where the data comes from. A reader answers the bytes of a file of
 * record 1 by its name (sys.dic, matrix.bin, char.bin, unk.dic,
 * voice.htsvoice) as they are kept there, compressed when *zipped;
 * the bytes stay valid as long as the program runs. The default reads
 * the system object (tts_data). A program that may not open it (the
 * browser's restricted renderer) gives a reader that asks one that may.
 */
typedef INT (*TTS_READER)( const char *name, const unsigned char **data, unsigned long *len, INT *zipped );
IMPORT void tts_set_reader( TTS_READER reader );
IMPORT INT  tts_data( const char *name, const unsigned char **data, unsigned long *len, INT *zipped );

/*
 * The files inflated, shared: a key that may read the memory object
 * that holds them (made now when no process has made it), for a process
 * that hands it on to one that may not find it -- E_NOEXS when there is
 * none. The one given the key maps its record 0 read only and says where
 * with tts_use_pack, before the first Japanese, with its own reader
 * (tts_set_reader) for when it is not given one. E_PAR when the memory
 * is not a whole pack.
 */
IMPORT ID  tts_pack_key( void );
IMPORT ER  tts_use_pack( const void *addr, unsigned long len );

/*
 * What kept the voice from being heard, told to the function a program
 * gives (NULL none), so that it can tell the person: TTS_TROUBLE_DICT,
 * the dictionary of the voices is not there or holds no data;
 * TTS_TROUBLE_SOUND, there is no sound device or it is not opened. Each
 * is told once in a process, however often it happens again. The
 * function may be called from the library's thread that plays.
 */
#define TTS_TROUBLE_DICT	1
#define TTS_TROUBLE_SOUND	2
typedef void (*TTS_TROUBLE)( INT what );
IMPORT void tts_set_trouble( TTS_TROUBLE fn );

#ifdef __cplusplus
}
#endif
#endif /* __TS_TTS_H__ */
