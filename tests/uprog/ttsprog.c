/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ttsprog.c
 *	The test's program of speech synthesis (lib/libtts, design 6.5.9),
 *	run by ktest_tts as /boot/TTSPROG.ELF with one word:
 *
 *	  synth	 a Japanese and an English sentence made into samples, each
 *		 longer than half a second at its voice's rate (48 kHz, 16 kHz),
 *		 and TTS_AUTO choosing the voice by the text
 *	  ja	 a Japanese sentence spoken on the sound device and waited for
 *	  en	 an English sentence, the same
 *	  stop	 a long English sentence stopped four seconds after it was
 *		 asked for, while it sounds: tts_busy false soon after, the
 *		 one queued behind it dropped
 *	  hold	 a Japanese sentence made, then held until the test ends it
 *		 (the dictionary shared, ktest_tts test_shared)
 *
 *	The exit code is 0 when it went as it should, else the number of
 *	the check that failed.
 */

#include <config.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uapp.h>
#include <ts/tts.h>

#define JA_TEXT	"こんにちは。今日はいい天気ですね。"
#define EN_TEXT	"Hello. This is the speech synthesizer of TessronOS."
#define EN_LONG	"This sentence is long on purpose, so that it is still being said " \
		"when the test asks for it to stop, one second after it began."

static long now_ms( void )
{
	struct timespec	t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void sleep_ms( int ms )
{
	struct timespec	t;

	t.tv_sec = ms / 1000;
	t.tv_nsec = (long)( ms % 1000 ) * 1000000;
	nanosleep(&t, NULL);
}

/* One sentence made: its voice, samples and rate as asked */
static int synth_one( const char *text, int want_lang, int want_hz )
{
	short	*pcm = NULL;
	INT	n = 0, hz = 0, lang;
	long	t0 = now_ms();

	lang = tts_synth(text, TTS_AUTO, NULL, &pcm, &n, &hz);
	printf("ttsprog: %s: voice %d, %d samples at %d Hz (%.2f s), made in %ld ms\n",
	       want_lang == TTS_JA ? "ja" : "en", (int)lang, (int)n, (int)hz,
	       hz > 0 ? (double)n / hz : 0.0, now_ms() - t0);
	free(pcm);
	return lang == want_lang && hz == want_hz && n > want_hz / 2;
}

/* One sentence spoken, waited for up to tmo ms: how long it took, or -1 */
static long speak_one( const char *text, long tmo )
{
	long	t0 = now_ms();

	if ( tts_speak(text, TTS_AUTO, NULL) != E_OK ) return -1;
	if ( !tts_busy() ) return -1;
	while ( tts_busy() ) {
		if ( now_ms() - t0 > tmo ) return -1;
		sleep_ms(20);
	}
	return now_ms() - t0;
}

int main( void )
{
	char	m[16];
	SZ	k = ts_get_arg(m, sizeof(m) - 1);
	char	*mode = m;
	long	ms;

	m[k > 0 ? k : 0] = 0;

	if ( strcmp(mode, "synth") == 0 ) {
		if ( tts_lang(JA_TEXT) != TTS_JA || tts_lang(EN_TEXT) != TTS_EN ) return 1;
		if ( !synth_one(JA_TEXT, TTS_JA, 48000) ) return 2;
		if ( !synth_one(EN_TEXT, TTS_EN, 16000) ) return 3;
		return 0;
	}
	if ( strcmp(mode, "ja") == 0 || strcmp(mode, "en") == 0 ) {
		ms = speak_one(mode[0] == 'j' ? JA_TEXT : EN_TEXT, 300000);
		printf("ttsprog: %s spoken in %ld ms\n", mode, ms);
		return ( ms > 0 ) ? 0 : 4;
	}
	if ( strcmp(mode, "stop") == 0 ) {
		long	t0;

		if ( tts_speak(EN_LONG, TTS_EN, NULL) != E_OK ) return 5;
		if ( tts_speak(EN_TEXT, TTS_EN, NULL) != E_OK ) return 5;
		/* the first made and sounding (it lasts about seven seconds) */
		sleep_ms(4000);
		if ( !tts_busy() ) return 6;
		t0 = now_ms();
		tts_stop();
		while ( tts_busy() && now_ms() - t0 < 2000 ) sleep_ms(10);
		printf("ttsprog: stop: idle %ld ms after tts_stop\n", now_ms() - t0);
		if ( tts_busy() ) return 7;
		return 0;
	}
	if ( strcmp(mode, "hold") == 0 ) {
		/* the Japanese voice ready, held until the test ends the program */
		if ( !synth_one(JA_TEXT, TTS_JA, 48000) ) return 2;
		printf("ttsprog: hold ready\n");
		for ( ;; ) sleep_ms(1000);
	}
	printf("ttsprog: synth, ja, en, stop or hold\n");
	return 9;
}
