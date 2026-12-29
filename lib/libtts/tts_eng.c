/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tts_eng.c
 *	Speech synthesis: the two engines behind tts_synth (design 6.5.9),
 *	compiled with their sources by tools/tts/build.sh.
 *
 *	  - Japanese: Open JTalk (MeCab with naist-jdic, the NJD rules, the
 *	    full-context labels) and hts_engine with the voice of NIT, 48 kHz;
 *	  - English: Flite with the voice cmu_us_slt, 16 kHz.
 *
 *	The files the Japanese engine reads (the dictionary, the voice) are
 *	given by tts_file (tts.c). Each engine is made once, on its first
 *	call; tts_synth makes the calls one at a time.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tts_int.h"
#include "mecab.h"
#include "njd.h"
#include "jpcommon.h"
#include "HTS_engine.h"
#include "text2mecab.h"
#include "mecab2njd.h"
#include "njd_set_pronunciation.h"
#include "njd_set_digit.h"
#include "njd_set_accent_phrase.h"
#include "njd_set_accent_type.h"
#include "njd_set_unvoiced_vowel.h"
#include "njd_set_long_vowel.h"
#include "njd2jpcommon.h"

#include "flite.h"
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

cst_voice *register_cmu_us_slt( const char *voxdir );

/* ---------------------------------------------------------------- Japanese */

static int		ja_up;
static Mecab		ja_mecab;
static NJD		ja_njd;
static JPCommon		ja_jpcommon;
static HTS_Engine	ja_engine;

static int ja_load( void )
{
	char *voices[1] = { (char *)"mem:voice.htsvoice" };

	if ( ja_up ) return ja_up > 0;
	ja_up = -1;
	Mecab_initialize(&ja_mecab);
	NJD_initialize(&ja_njd);
	JPCommon_initialize(&ja_jpcommon);
	HTS_Engine_initialize(&ja_engine);
	if ( Mecab_load(&ja_mecab, "mem") != TRUE ) {
		DLOG(APP, "tts: the dictionary is not read\n");
		return 0;
	}
	if ( HTS_Engine_load(&ja_engine, voices, 1) != TRUE ) {
		DLOG(APP, "tts: the voice is not read\n");
		return 0;
	}
	ja_up = 1;
	return 1;
}

/*
 * Japanese text as 16-bit samples at *hz (the voice's, 48 kHz): the
 * buffer from malloc, its samples in *n; 0 when nothing is said
 */
int tts_ja( const char *utf8, double speed, double pitch, double volume, short **pcm, int *n, int *hz )
{
	char	*buf;
	size_t	len = strlen(utf8), i, ns;
	int	ok = 0;

	*pcm = NULL;
	*n = 0;
	if ( !ja_load() ) return 0;
	buf = (char *)malloc(len * 4 + 16);
	if ( buf == NULL ) return 0;
	text2mecab(buf, utf8);
	Mecab_analysis(&ja_mecab, buf);
	mecab2njd(&ja_njd, Mecab_get_feature(&ja_mecab), Mecab_get_size(&ja_mecab));
	njd_set_pronunciation(&ja_njd);
	njd_set_digit(&ja_njd);
	njd_set_accent_phrase(&ja_njd);
	njd_set_accent_type(&ja_njd);
	njd_set_unvoiced_vowel(&ja_njd);
	njd_set_long_vowel(&ja_njd);
	njd2jpcommon(&ja_jpcommon, &ja_njd);
	JPCommon_make_label(&ja_jpcommon);
	HTS_Engine_set_speed(&ja_engine, speed > 0.1 ? speed : 1.0);
	HTS_Engine_set_volume(&ja_engine, volume > 0 ? 20.0 * log10(volume) : -100.0);
	HTS_Engine_add_half_tone(&ja_engine, 12.0 * log2(pitch > 0.05 ? pitch : 1.0));
	if ( JPCommon_get_label_size(&ja_jpcommon) > 2
	     && HTS_Engine_synthesize_from_strings(&ja_engine, JPCommon_get_label_feature(&ja_jpcommon),
						   JPCommon_get_label_size(&ja_jpcommon)) == TRUE ) {
		ns = HTS_Engine_get_nsamples(&ja_engine);
		*pcm = (short *)malloc(ns * sizeof(short) + 2);
		if ( *pcm != NULL ) {
			for ( i = 0; i < ns; i++ ) {
				double v = HTS_Engine_get_generated_speech(&ja_engine, i);
				(*pcm)[i] = (short)( v > 32767 ? 32767 : v < -32768 ? -32768 : v );
			}
			*n = (int)ns;
			*hz = (int)HTS_Engine_get_sampling_frequency(&ja_engine);
			ok = 1;
		}
		HTS_Engine_refresh(&ja_engine);
	}
	/* the pitch back as the voice has it, for the next */
	HTS_Engine_add_half_tone(&ja_engine, -12.0 * log2(pitch > 0.05 ? pitch : 1.0));
	JPCommon_refresh(&ja_jpcommon);
	NJD_refresh(&ja_njd);
	Mecab_refresh(&ja_mecab);
	free(buf);
	return ok;
}

/* ---------------------------------------------------------------- English */

static cst_voice	*en_voice;

int tts_en( const char *utf8, double speed, double pitch, double volume, short **pcm, int *n, int *hz )
{
	cst_wave	*w;
	int		i;

	*pcm = NULL;
	*n = 0;
	if ( en_voice == NULL ) {
		flite_init();
		en_voice = register_cmu_us_slt(NULL);
		if ( en_voice == NULL ) return 0;
	}
	feat_set_float(en_voice->features, "duration_stretch", (float)( speed > 0.1 ? 1.0 / speed : 1.0 ));
	feat_set_float(en_voice->features, "int_f0_target_mean", (float)( 170.0 * ( pitch > 0.05 ? pitch : 1.0 ) ));
	w = flite_text_to_wave(utf8, en_voice);
	if ( w == NULL ) return 0;
	*pcm = (short *)malloc(w->num_samples * sizeof(short) + 2);
	if ( *pcm != NULL ) {
		for ( i = 0; i < w->num_samples; i++ ) {
			double v = w->samples[i] * ( volume >= 0 ? volume : 1.0 );
			(*pcm)[i] = (short)( v > 32767 ? 32767 : v < -32768 ? -32768 : v );
		}
		*n = w->num_samples;
		*hz = w->sample_rate;
	}
	delete_wave(w);
	return *pcm != NULL;
}
