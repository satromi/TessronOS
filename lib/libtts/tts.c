/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tts.c
 *	Speech synthesis: the calls of include/ts/tts.h (design 6.5.9)
 *
 *	The engines are behind tts_eng.c (tts_ja, tts_en); this file
 *	chooses the voice, gives the engines their files, and plays what
 *	they make on the sound device.
 *
 *	Record 1 of 音声合成の辞書 (made by tools/tts/mkrec.py):
 *
 *	  "TSTTS001", the number of files (u32), then for each a name of
 *	  32 bytes, its offset and size in the record (u64 each), whether
 *	  it is zlib compressed (u32) and its size inflated (u32); the
 *	  files follow. A compressed file is its size inflated (u64)
 *	  before the zlib stream, so that a reader that hands the bytes on
 *	  (TTS_READER) carries the size with them.
 *
 *	The files inflated are shared by every process that speaks: the
 *	first to need them makes a memory object found by its name
 *	(OB_F_GLOBAL and OB_F_TRANSIENT, design 8.3) whose one record is all
 *	the files inflated, maps it and fills it; the others find it and map
 *	it read only. The object goes when the last process that maps it
 *	ends, as a file's pages leave the page cache. A process that may not
 *	find it (the browser's restricted renderer) is given it mapped
 *	already (tts_use_pack) by one that may (tts_pack_key). When there is
 *	no memory for it, a file is read the first time it is asked for and
 *	kept, inflated, in the process's own memory. Either way it stays as
 *	long as the program runs: MeCab and hts_engine keep pointers into
 *	the files.
 *
 *	The pack (record 0 of the memory object):
 *
 *	  "TSTTSP01", ready (u32, 1 once every file is in), the number of
 *	  files (u32), then for each a name of 32 bytes, its offset in the
 *	  record and its size (u64 each); the files follow, each from a
 *	  multiple of 64 bytes. The object's name carries a digest of the
 *	  dictionary's index, so a dictionary made again is packed again.
 *
 *	Playing: one thread of the library takes the utterances in turn.
 *	Each is made whole, then written to a channel of the sound device
 *	at the voice's own rate in mono (the device converts it) as it has
 *	room, and waited for until the device has played it out.
 */

#include <config.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uapp.h>
#include <ts/uuid.h>
#include <ts/snd.h>
#include <ts/sysdef.h>
#include <ts/tts.h>
#define DLOG_PRINTF	printf
#include <ts/dlog.h>

IMPORT INT ts_zlib_inflate( CONST UB *in, SZ in_len, UB *out, SZ out_len );

/* The engines (tts_eng.c) */
IMPORT INT tts_ja( const char *utf8, double speed, double pitch, double volume, short **pcm, INT *n, INT *hz );
IMPORT INT tts_en( const char *utf8, double speed, double pitch, double volume, short **pcm, INT *n, INT *hz );

#define REC_DATA	1
#define REC_MAGIC	"TSTTS001"
#define ENT_SIZE	56

/* ---------------------------------------------------------------- the data */

typedef struct FILE_ENT {
	struct FILE_ENT	*next;
	char		name[33];
	UD		off, size;
	BOOL		zipped;
	UB		*bytes;		/* as kept in the record, once read */
	UB		*plain;		/* inflated, once asked for */
	UD		plain_len;
} FILE_ENT;

LOCAL pthread_mutex_t	data_lock = PTHREAD_MUTEX_INITIALIZER;
LOCAL BOOL		index_read;
LOCAL FILE_ENT		*files;
LOCAL TTS_READER	reader = tts_data;

/* What kept the voice from being heard, told once each (tts_set_trouble) */
LOCAL pthread_mutex_t	trouble_lock = PTHREAD_MUTEX_INITIALIZER;
LOCAL TTS_TROUBLE	trouble_fn;
LOCAL UINT		trouble_told;	/* 1 << TTS_TROUBLE_* told already */

EXPORT void tts_set_trouble( TTS_TROUBLE fn )
{
	pthread_mutex_lock(&trouble_lock);
	trouble_fn = fn;
	pthread_mutex_unlock(&trouble_lock);
}

LOCAL void trouble( INT what )
{
	TTS_TROUBLE	fn;

	pthread_mutex_lock(&trouble_lock);
	fn = ( ( trouble_told & ( 1u << what ) ) == 0 ) ? trouble_fn : NULL;
	if ( fn != NULL ) trouble_told |= 1u << what;
	pthread_mutex_unlock(&trouble_lock);
	if ( fn != NULL ) fn(what);
}

LOCAL INT hexv( char c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	return -1;
}

LOCAL ID open_data( void );
LOCAL void read_index( ID key );
LOCAL BOOL read_at( ID key, UD off, void *buf, UD len );
LOCAL UD get64( CONST UB *p );
LOCAL UW get32( CONST UB *p );

/* ---------------------------------------------------------------- the pack */

#define PACK_MAGIC	"TSTTSP01"
#define PACK_ENT	48
#define PACK_ALIGN	64
#define PACK_WAIT_MS	600000		/* another process inflating it, under TCG at worst */

LOCAL pthread_mutex_t	pack_lock = PTHREAD_MUTEX_INITIALIZER;
LOCAL BOOL		pack_tried;
LOCAL CONST UB		*pack;		/* mapped, read only once made */
LOCAL UD		pack_len;
LOCAL ID		pack_key;	/* the key it was made or found with: a key handed on is made from it */

LOCAL void pack_sleep( INT ms )
{
	struct timespec	t;

	t.tv_sec = ms / 1000;
	t.tv_nsec = (long)( ms % 1000 ) * 1000000;
	nanosleep(&t, NULL);
}

LOCAL UD pack_round( UD n )
{
	return ( n + PACK_ALIGN - 1 ) & ~(UD)( PACK_ALIGN - 1 );
}

/* A pack that says it is whole */
LOCAL BOOL pack_whole( CONST UB *p, UD len )
{
	UW	n;

	if ( len < 16 || memcmp(p, PACK_MAGIC, 8) != 0 || get32(p + 8) != 1 ) return FALSE;
	n = get32(p + 12);
	return n > 0 && n <= 64 && 16 + (UD)n * PACK_ENT <= len;
}

LOCAL BOOL pack_find( CONST UB *p, UD len, CONST char *name, CONST UB **data, unsigned long *n )
{
	UW	i, cnt = get32(p + 12);

	for ( i = 0; i < cnt; i++ ) {
		CONST UB	*e = p + 16 + (size_t)i * PACK_ENT;
		UD		off = get64(e + 32), size = get64(e + 40);

		if ( strncmp((CONST char *)e, name, 32) == 0 && off <= len && size <= len - off ) {
			*data = p + off;
			*n = (unsigned long)size;
			return TRUE;
		}
	}
	return FALSE;
}

/* The object's name: the dictionary's index digested (FNV-1a), so a new dictionary has a new pack */
LOCAL void pack_name( char *out, size_t max )
{
	FILE_ENT	*f;
	UD		h = 0xcbf29ce484222325ULL;

	for ( f = files; f != NULL; f = f->next ) {
		UD	v[3];
		CONST UB *b = (CONST UB *)v;
		size_t	i;

		v[0] = f->off;
		v[1] = f->size;
		v[2] = f->plain_len;
		for ( i = 0; f->name[i] != '\0'; i++ ) h = ( h ^ (UB)f->name[i] ) * 0x100000001b3ULL;
		for ( i = 0; i < sizeof(v); i++ ) h = ( h ^ b[i] ) * 0x100000001b3ULL;
	}
	snprintf(out, max, "音声合成の辞書(展開) %016llx", (unsigned long long)h);
}

LOCAL UD pack_size( void )
{
	FILE_ENT	*f;
	UD		len;
	UW		n = 0;

	for ( f = files; f != NULL; f = f->next ) n++;
	len = pack_round(16 + (UD)n * PACK_ENT);
	for ( f = files; f != NULL; f = f->next ) {
		len += pack_round(f->zipped ? f->plain_len : f->size);
	}
	return len;
}

/* Every file of the dictionary inflated into the record mapped at p, then said to be ready */
LOCAL BOOL pack_fill( ID dict, UB *p, UD len )
{
	FILE_ENT	*f;
	UW		n = 0;
	UD		at;

	for ( f = files; f != NULL; f = f->next ) n++;
	at = pack_round(16 + (UD)n * PACK_ENT);
	n = 0;
	for ( f = files; f != NULL; f = f->next ) {
		UB	*e = p + 16 + (size_t)n * PACK_ENT;
		UD	raw = f->zipped ? f->plain_len : f->size;

		if ( at + raw > len ) return FALSE;
		if ( f->zipped ) {
			UB	*z = malloc(f->size > 0 ? (size_t)f->size : 1);
			INT	got;

			if ( z == NULL || f->size <= 8 || !read_at(dict, f->off, z, f->size) || get64(z) != raw ) {
				free(z);
				return FALSE;
			}
			got = ts_zlib_inflate(z + 8, (SZ)( f->size - 8 ), p + at, (SZ)raw);
			free(z);
			if ( got < 0 || (UD)got != raw ) {
				DLOG(APP, "tts: %s is not inflated (%d)\n", f->name, (int)got);
				return FALSE;
			}
		} else if ( !read_at(dict, f->off, p + at, raw) ) {
			return FALSE;
		}
		memcpy(e, f->name, 32);
		memcpy(e + 32, &at, 8);
		memcpy(e + 40, &raw, 8);
		n++;
		at = pack_round(at + raw);
	}
	memcpy(p + 12, &n, 4);
	memcpy(p, PACK_MAGIC, 8);
	__sync_synchronize();		/* every file in before it says it is ready */
	*(volatile UW *)( p + 8 ) = 1;
	return TRUE;
}

/* The pack another process made, mapped read only, waited for while that process fills it */
LOCAL BOOL pack_map( CONST TS_UUID *u )
{
	T_OBMAP	m;
	ID	key;
	INT	waited = 0;

	key = ob_opn_obj(u, OB_OP_R);
	if ( key <= 0 ) return FALSE;		/* gone meanwhile */
	memset(&m, 0, sizeof(m));
	if ( ob_map_rec(key, 0, 0, &m) < E_OK || m.size < 16 ) {
		ob_cls_obj(key);
		return FALSE;
	}
	while ( *(volatile CONST UW *)( (CONST UB *)m.addr + 8 ) != 1 && waited < PACK_WAIT_MS ) {
		pack_sleep(50);
		waited += 50;
	}
	__sync_synchronize();
	if ( !pack_whole(m.addr, (UD)m.size) ) {
		DLOG(APP, "tts: the dictionary shared is not ready\n");
		(void)ob_unm_rec(key, 0, 0);
		ob_cls_obj(key);
		return FALSE;
	}
	pack = m.addr;
	pack_len = (UD)m.size;
	pack_key = key;
	DLOG(APP, "tts: the dictionary shared, %llu bytes, mapped\n", (unsigned long long)pack_len);
	return TRUE;
}

/* The pack made and filled here: FALSE when another process made it first (*p_taken), or there is no room */
LOCAL BOOL pack_make( ID dict, CONST char *name, BOOL *p_taken )
{
	T_OBCRE		c;
	T_OBPRT		prt;
	T_OBMAP		m;
	TS_UUID		u;
	UD		len = pack_size();
	INT		recno = -1;
	ID		key;
	ER		er;

	*p_taken = FALSE;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.flags = OB_F_GLOBAL | OB_F_TRANSIENT;
	c.name = (CONST UB *)name;
	/* the processes of every user map it: readable by all, as an object the system makes (its owner the maker) */
	memset(&prt, 0, sizeof(prt));
	prt.mode = 0644;
	c.prt = &prt;
	er = ob_cre_obj(&c, &u);
	if ( er < E_OK ) {
		*p_taken = ( er == E_OBJ );
		return FALSE;
	}
	key = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD);
	if ( key <= 0 ) return FALSE;		/* never opened: it goes when this process ends */
	memset(&m, 0, sizeof(m));
	m.flags = OB_M_WRITE;
	m.size = (SZ)len;
	if ( ob_apd_rec(key, OB_RT_SYSDATA, 0, &recno) < E_OK || recno != 0
	  || ob_trn_rec(key, 0, len) < E_OK || ob_map_rec(key, 0, 0, &m) < E_OK ) {
		DLOG(APP, "tts: no room for the dictionary shared (%llu bytes)\n", (unsigned long long)len);
		ob_cls_obj(key);
		return FALSE;
	}
	if ( !pack_fill(dict, m.addr, len) ) {
		(void)ob_unm_rec(key, 0, 0);
		ob_cls_obj(key);
		return FALSE;
	}
	pack = m.addr;
	pack_len = len;
	pack_key = key;
	DLOG(APP, "tts: the dictionary shared, %llu bytes, made\n", (unsigned long long)len);
	return TRUE;
}

/* The pack of this process: found, or made, once; NULL when there is none */
LOCAL CONST UB *pack_get( void )
{
	char	name[96];
	TS_UUID	u;
	ID	dict;
	BOOL	taken = FALSE;
	INT	tries;

	pthread_mutex_lock(&pack_lock);
	if ( pack_tried || reader != tts_data ) {
		pthread_mutex_unlock(&pack_lock);
		return pack;			/* a reader of its own: given one (tts_use_pack), or none */
	}
	pack_tried = TRUE;
	dict = open_data();
	if ( dict > 0 ) {
		pthread_mutex_lock(&data_lock);
		if ( !index_read ) {
			read_index(dict);
			index_read = TRUE;
		}
		pthread_mutex_unlock(&data_lock);
		pack_name(name, sizeof(name));
		/* found, or made here; made by another process meanwhile, found again */
		for ( tries = 0; files != NULL && pack == NULL && tries < 3; tries++ ) {
			if ( ob_fnd_nam((CONST UB *)name, &u) >= E_OK && pack_map(&u) ) break;
			if ( pack_make(dict, name, &taken) || !taken ) break;
		}
		ob_cls_obj(dict);
	}
	pthread_mutex_unlock(&pack_lock);
	return pack;
}

EXPORT ID tts_pack_key( void )
{
	ID	k;

	if ( pack_get() == NULL || pack_key <= 0 ) return E_NOEXS;
	k = ob_dup_key(pack_key, OB_OP_R, ts_get_pid());
	return ( k > 0 ) ? k : E_NOMEM;
}

EXPORT ER tts_use_pack( const void *addr, unsigned long len )
{
	if ( addr == NULL || !pack_whole(addr, len) ) return E_PAR;
	pthread_mutex_lock(&pack_lock);
	pack = addr;
	pack_len = len;
	pack_tried = TRUE;
	pthread_mutex_unlock(&pack_lock);
	return E_OK;
}

LOCAL ID open_data( void )
{
	CONST char	*s = SYSDEF_DICT_TTS;
	TS_UUID		u;
	INT		k = 0;
	ID		key;

	while ( k < 16 && *s != '\0' ) {
		if ( *s == '-' ) {
			s++;
			continue;
		}
		if ( hexv(s[0]) < 0 || hexv(s[1]) < 0 ) return E_SYS;
		u.b[k++] = (UB)( hexv(s[0]) * 16 + hexv(s[1]) );
		s += 2;
	}
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) {
		DLOG(APP, "tts: %s is not opened (%d)\n", SYSDEF_DICT_TTS, (int)key);
		trouble(TTS_TROUBLE_DICT);
	}
	return key;
}

/* len bytes at off of record 1, in pieces of a megabyte */
LOCAL BOOL read_at( ID key, UD off, void *buf, UD len )
{
	UD	at = 0;

	while ( at < len ) {
		SZ	want = ( len - at > ( 1u << 20 ) ) ? (SZ)( 1u << 20 ) : (SZ)( len - at ), got = 0;

		if ( ob_rea_rec(key, REC_DATA, (D)( off + at ), (UB *)buf + at, want, &got) < E_OK || got <= 0 ) {
			return FALSE;
		}
		at += (UD)got;
	}
	return TRUE;
}

LOCAL UD get64( CONST UB *p )
{
	UD	v;

	memcpy(&v, p, 8);
	return v;
}

LOCAL UW get32( CONST UB *p )
{
	UW	v;

	memcpy(&v, p, 4);
	return v;
}

LOCAL void read_index( ID key )
{
	UB	head[12], *ents;
	UW	n, i;

	if ( !read_at(key, 0, head, sizeof(head)) || memcmp(head, REC_MAGIC, 8) != 0 ) {
		DLOG(APP, "tts: no data in record %d of the dictionary (make TTS=1)\n", REC_DATA);
		trouble(TTS_TROUBLE_DICT);
		return;
	}
	n = get32(head + 8);
	if ( n == 0 || n > 64 ) return;
	ents = malloc((size_t)n * ENT_SIZE);
	if ( ents == NULL ) return;
	if ( read_at(key, 12, ents, (UD)n * ENT_SIZE) ) {
		for ( i = 0; i < n; i++ ) {
			CONST UB	*e = ents + (size_t)i * ENT_SIZE;
			FILE_ENT	*f = calloc(1, sizeof(FILE_ENT));

			if ( f == NULL ) break;
			memcpy(f->name, e, 32);
			f->name[32] = '\0';
			f->off = get64(e + 32);
			f->size = get64(e + 40);
			f->zipped = get32(e + 48) != 0;
			f->plain_len = get32(e + 52);
			f->next = files;
			files = f;
		}
	}
	free(ents);
}

LOCAL FILE_ENT *find( CONST char *name )
{
	FILE_ENT	*f;

	for ( f = files; f != NULL; f = f->next ) {
		if ( strcmp(f->name, name) == 0 ) return f;
	}
	return NULL;
}

/*
 * A file of record 1 by its name, as it is kept there: its bytes, kept
 * as long as the program runs; 0 when there is no such file
 */
EXPORT INT tts_data( const char *name, const unsigned char **data, unsigned long *len, INT *zipped )
{
	FILE_ENT	*f;
	ID		key = 0;
	INT		ok = 0;

	pthread_mutex_lock(&data_lock);
	f = index_read ? find(name) : NULL;
	if ( f == NULL || f->bytes == NULL ) {
		key = open_data();
		if ( key > 0 ) {
			if ( !index_read ) {
				read_index(key);
				index_read = TRUE;
			}
			f = find(name);
			if ( f != NULL && f->bytes == NULL ) {
				UB	*b = malloc(f->size > 0 ? (size_t)f->size : 1);

				if ( b != NULL && read_at(key, f->off, b, f->size) ) {
					f->bytes = b;
				} else {
					DLOG(APP, "tts: %s is not read from the dictionary\n", name);
					free(b);
				}
			}
			ob_cls_obj(key);
		}
	}
	if ( f != NULL && f->bytes != NULL ) {
		*data = f->bytes;
		*len = (unsigned long)f->size;
		*zipped = f->zipped ? 1 : 0;
		ok = 1;
	}
	pthread_mutex_unlock(&data_lock);
	return ok;
}

EXPORT void tts_set_reader( TTS_READER r )
{
	reader = ( r != NULL ) ? r : tts_data;
}

/* The files inflated, by name, for the engines */
typedef struct PLAIN {
	struct PLAIN	*next;
	char		name[33];
	UB		*bytes;
	unsigned long	len;
} PLAIN;

LOCAL pthread_mutex_t	plain_lock = PTHREAD_MUTEX_INITIALIZER;
LOCAL PLAIN		*plains;

/*
 * A file the engines read, by its name ("mem/" before it is MeCab's
 * directory of the dictionary): its bytes, inflated when they are
 * kept compressed; 0 for a name there is no file of. Called by the
 * copies of mecab's Mmap and hts_engine's HTS_fopen_from_fn that
 * tools/tts/build.sh makes.
 */
EXPORT int tts_file( const char *name, const void **data, unsigned long *len )
{
	const unsigned char	*p = NULL;
	unsigned long		size = 0;
	INT			zipped = 0;
	PLAIN			*q;
	int			ok = 0;

	if ( strncmp(name, "mem/", 4) == 0 ) name += 4;
	if ( strlen(name) > 32 ) return 0;
	if ( pack_get() != NULL ) {
		CONST UB	*b;

		if ( pack_find(pack, pack_len, name, &b, len) ) {
			*data = b;
			return 1;
		}
	}
	pthread_mutex_lock(&plain_lock);
	for ( q = plains; q != NULL && strcmp(q->name, name) != 0; q = q->next ) ;
	if ( q == NULL && reader(name, &p, &size, &zipped) ) {
		if ( !zipped ) {
			*data = p;
			*len = size;
			pthread_mutex_unlock(&plain_lock);
			return 1;
		}
		if ( size > 8 ) {
			UD	raw = get64(p);
			UB	*out = malloc(raw > 0 ? (size_t)raw : 1);
			INT	got = ( out != NULL ) ? ts_zlib_inflate(p + 8, (SZ)( size - 8 ), out, (SZ)raw) : E_NOMEM;

			if ( got >= 0 && (UD)got == raw && ( q = calloc(1, sizeof(PLAIN)) ) != NULL ) {
				strcpy(q->name, name);
				q->bytes = out;
				q->len = (unsigned long)raw;
				q->next = plains;
				plains = q;
				DLOG(APP, "tts: %s, %lu bytes\n", name, q->len);
			} else {
				DLOG(APP, "tts: %s is not inflated (%d)\n", name, (int)got);
				free(out);
				q = NULL;
			}
		}
	}
	if ( q != NULL ) {
		*data = q->bytes;
		*len = q->len;
		ok = 1;
	}
	pthread_mutex_unlock(&plain_lock);
	return ok;
}

/* ---------------------------------------------------------------- synthesis */

LOCAL pthread_mutex_t	synth_lock = PTHREAD_MUTEX_INITIALIZER;

/* The next character of UTF-8 at *s, which is moved past it */
LOCAL UW next_char( CONST UB **s )
{
	CONST UB	*p = *s;
	UW		c = *p++;
	INT		more = ( c >= 0xf0 ) ? 3 : ( c >= 0xe0 ) ? 2 : ( c >= 0xc0 ) ? 1 : 0;

	if ( more > 0 ) c &= ( 0x3f >> more );
	while ( more-- > 0 && ( *p & 0xc0 ) == 0x80 ) c = ( c << 6 ) | ( *p++ & 0x3f );
	*s = p;
	return c;
}

EXPORT INT tts_lang( const char *utf8 )
{
	CONST UB	*s = (CONST UB *)utf8;

	while ( s != NULL && *s != '\0' ) {
		UW	c = next_char(&s);

		if ( ( c >= 0x3040 && c <= 0x30ff ) || ( c >= 0x4e00 && c <= 0x9fff ) ) return TTS_JA;
	}
	return TTS_EN;
}

EXPORT INT tts_synth( const char *utf8, INT lang, const TTS_OPT *opt, short **pcm, INT *n, INT *hz )
{
	double	rate = 1.0, pitch = 1.0, volume = 1.0;
	INT	ok;

	*pcm = NULL;
	*n = 0;
	*hz = 0;
	if ( utf8 == NULL || utf8[0] == '\0' ) return 0;
	if ( opt != NULL ) {
		rate = opt->rate > 0 ? opt->rate : 1.0;
		pitch = opt->pitch > 0 ? opt->pitch : 1.0;
		volume = opt->volume >= 0 ? opt->volume : 1.0;
	}
	if ( lang != TTS_JA && lang != TTS_EN ) lang = tts_lang(utf8);
	pthread_mutex_lock(&synth_lock);
	ok = ( lang == TTS_JA ) ? tts_ja(utf8, rate, pitch, volume, pcm, n, hz)
				: tts_en(utf8, rate, pitch, volume, pcm, n, hz);
	pthread_mutex_unlock(&synth_lock);
	if ( !ok || *n <= 0 ) {
		free(*pcm);
		*pcm = NULL;
		*n = 0;
		return 0;
	}
	return lang;
}

/* ---------------------------------------------------------------- playing */

typedef struct JOB {
	struct JOB	*next;
	INT		lang;
	TTS_OPT		opt;
	BOOL		has_opt;
	char		text[1];
} JOB;

LOCAL pthread_mutex_t	play_lock = PTHREAD_MUTEX_INITIALIZER;
LOCAL pthread_cond_t	play_wake = PTHREAD_COND_INITIALIZER;
LOCAL JOB		*queue, *queue_end;
LOCAL BOOL		player_up;
LOCAL volatile BOOL	saying;		/* an utterance taken and not yet ended */
LOCAL volatile BOOL	stopping;	/* the one taken to be cut short */

#define DEV_BUFSZ	96000		/* the channel's buffer: a second at 48 kHz mono */
#define PLAY_PRIME	9600		/* bytes queued before playing starts */

LOCAL UW read_word( ID key, INT rec )
{
	UW	v = 0;
	SZ	a = 0;

	if ( ob_rea_rec(key, rec, 0, &v, sizeof(v), &a) < E_OK || a < (SZ)sizeof(v) ) return 0xffffffff;
	return v;
}

LOCAL void write_word( ID key, INT rec, UW v )
{
	SZ	a = 0;

	(void)ob_wri_rec(key, rec, 0, &v, sizeof(v), &a);
}

LOCAL void sleep_ms( INT ms )
{
	struct timespec	t;

	t.tv_sec = ms / 1000;
	t.tv_nsec = (long)( ms % 1000 ) * 1000000;
	nanosleep(&t, NULL);
}

LOCAL ID open_sound( INT hz )
{
	TS_UUID		dev;
	INT		cnt = 0;
	SDPcmMode	m;
	SZ		a = 0;
	ID		key;

	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, &dev, 1, &cnt) < E_OK || cnt < 1 ) {
		DLOG(APP, "tts: no sound device\n");
		trouble(TTS_TROUBLE_SOUND);
		return E_NOEXS;
	}
	key = ob_opn_obj(&dev, OB_OP_R | OB_OP_WRITE);
	if ( key <= 0 ) {
		DLOG(APP, "tts: the sound device is not opened (%d)\n", (int)key);
		trouble(TTS_TROUBLE_SOUND);
		return key;
	}
	write_word(key, OB_SND_CTL, PCM_STOP);
	memset(&m, 0, sizeof(m));
	m.sampling = ( hz == 16000 ) ? PCMST16K : ( hz == 22050 ) ? PCMST22K : ( hz == 44100 ) ? PCMST44K : PCMST48K;
	m.datafmt = PCMFmt16;
	m.stereo = 0;
	(void)ob_wri_rec(key, OB_SND_MODE, 0, &m, sizeof(m), &a);
	write_word(key, OB_SND_BUFSZ, DEV_BUFSZ);
	write_word(key, OB_SND_ENDCNT, PCM_COUNT_NONE);
	return key;
}

/* The samples played out, or cut short by tts_stop */
LOCAL void play( CONST short *pcm, INT n, INT hz )
{
	CONST UB	*p = (CONST UB *)pcm;
	SZ		total = (SZ)n * 2, at = 0;
	BOOL		playing = FALSE;
	ID		key;
	INT		idle = 0;

	key = open_sound(hz);
	if ( key <= 0 ) return;
	while ( at < total && !stopping ) {
		SZ	a = 0;

		if ( ob_wri_rec(key, OB_SND_PCM, 0, p + at, total - at, &a) < E_OK ) break;
		at += a;
		if ( !playing && ( at >= PLAY_PRIME || at >= total ) ) {
			write_word(key, OB_SND_CTL, PCM_PLAY);
			playing = TRUE;
		}
		if ( a == 0 ) sleep_ms(20);
	}
	/*
	 * Heard: the device's count at what was written, or the channel
	 * stopped by the device when it ran out; a device that takes
	 * nothing for two seconds is let go
	 */
	while ( playing && !stopping && idle < 2000 ) {
		UW	cnt = read_word(key, OB_SND_CNT), was = cnt;

		if ( cnt != 0xffffffff && (SZ)cnt >= total ) break;
		if ( read_word(key, OB_SND_CTL) == PCM_STOP ) break;
		sleep_ms(20);
		cnt = read_word(key, OB_SND_CNT);
		idle = ( cnt == was ) ? idle + 20 : 0;
	}
	write_word(key, OB_SND_CTL, PCM_STOP);
	ob_cls_obj(key);
}

LOCAL void *player( void *arg )
{
	(void)arg;
	for ( ;; ) {
		JOB	*j;
		short	*pcm = NULL;
		INT	n = 0, hz = 0;

		pthread_mutex_lock(&play_lock);
		while ( queue == NULL ) pthread_cond_wait(&play_wake, &play_lock);
		j = queue;
		queue = j->next;
		if ( queue == NULL ) queue_end = NULL;
		saying = TRUE;
		stopping = FALSE;
		pthread_mutex_unlock(&play_lock);

		if ( tts_synth(j->text, j->lang, j->has_opt ? &j->opt : NULL, &pcm, &n, &hz) != 0 && !stopping ) {
			play(pcm, n, hz);
		}
		free(pcm);
		free(j);

		pthread_mutex_lock(&play_lock);
		saying = FALSE;
		pthread_mutex_unlock(&play_lock);
	}
	return NULL;
}

EXPORT ER tts_speak( const char *utf8, INT lang, const TTS_OPT *opt )
{
	size_t	len = ( utf8 != NULL ) ? strlen(utf8) : 0;
	JOB	*j;
	ER	er = E_OK;

	if ( len == 0 ) return E_OK;
	j = malloc(sizeof(JOB) + len);
	if ( j == NULL ) return E_NOMEM;
	memcpy(j->text, utf8, len + 1);
	j->lang = lang;
	j->has_opt = opt != NULL;
	if ( opt != NULL ) j->opt = *opt;
	j->next = NULL;
	pthread_mutex_lock(&play_lock);
	if ( !player_up ) {
		pthread_t	th;
		pthread_attr_t	at;

		pthread_attr_init(&at);
		/* MeCab's analysis and hts_engine's generation run on this thread */
		pthread_attr_setstacksize(&at, 1024 * 1024);
		pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
		if ( pthread_create(&th, &at, player, NULL) == 0 ) {
			player_up = TRUE;
		} else {
			er = E_LIMIT;
		}
		pthread_attr_destroy(&at);
	}
	if ( er == E_OK ) {
		if ( queue_end != NULL ) queue_end->next = j; else queue = j;
		queue_end = j;
		pthread_cond_signal(&play_wake);
	} else {
		free(j);
	}
	pthread_mutex_unlock(&play_lock);
	return er;
}

EXPORT void tts_stop( void )
{
	JOB	*j;

	pthread_mutex_lock(&play_lock);
	j = queue;
	queue = queue_end = NULL;
	if ( saying ) stopping = TRUE;
	pthread_mutex_unlock(&play_lock);
	while ( j != NULL ) {
		JOB	*next = j->next;

		free(j);
		j = next;
	}
}

EXPORT BOOL tts_busy( void )
{
	BOOL	b;

	pthread_mutex_lock(&play_lock);
	b = saying || queue != NULL;
	pthread_mutex_unlock(&play_lock);
	return b;
}
