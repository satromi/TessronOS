/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_seal.h
 *	TACL: the leave a TACL 付箋 keeps for its script, and its seal
 *	(docs/design/11-desktop.md 11.35.3), for the program tacl and for
 *	管理情報 (application/realinfo), which both make it. The functions
 *	are static, so that each program has them without another source.
 *
 *	The 固有データ of an applist entry of tacl is a fragment of xmlTAD of
 *	three elements: the script's link, the arguments and the seal.
 *
 *	  <link id="UUID_0.xtad" name="..."/><args>{...}</args><seal>...</seal>
 *
 *	A 付箋 that only keeps the leave of the link it is on, the script
 *	being the object the link points at (the link carried onto a window,
 *	〈実行〉 of the script's link), has the seal alone.
 *
 *	The seal is "1 SCOPE USER HASH MAC": the leave given (the names of
 *	tessronos.tacl.needs and "device:UUID" for each device, parted by
 *	commas; "-" none), the user it was given by, the hash of the script
 *	with the scripts it imports as they were then (tsl_digest), and the
 *	HMAC-SHA256 the object
 *	manager made with that user's key (ob_seal) of
 *
 *	  "tacl-seal 1\n" SCOPE "\n" USER "\n" HASH "\n" SCRIPT "\n" ARGS "\n"
 *	  HOLDER "\n" VOBJID "\n"
 *
 *	SCRIPT the script's UUID, ARGS the <args> as they are written in the
 *	固有データ, HOLDER the object whose applist (or whose record's link)
 *	keeps the 付箋 and VOBJID that link's vobjid (all 0 for an object's
 *	own applist). A 付箋 copied to another object, a link copied (its
 *	vobjid changes), the script written anew, the leave or the arguments
 *	changed, another user or another machine: the seal does not fit or
 *	the hash is another, and the person is asked again.
 */

#ifndef __TACL_SEAL_H__
#define __TACL_SEAL_H__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/ob.h>
#include <ts/json.h>
#include <ts/uuid.h>

#define TSL_FN		static __attribute__((unused))
#define TSL_HASH_HEX	65		/* bytes of a SHA-256 in hex, with its 0 */
#define TSL_SCOPE_MAX	2048		/* bytes of the leave written in a seal */
#define TSL_SEAL_TEXT	( 8 + TSL_SCOPE_MAX + 2 * 37 + 2 * TSL_HASH_HEX )

/* ---------------------------------------------------------------- SHA-256 */

typedef struct {
	unsigned int		h[8];
	unsigned long long	n;		/* bytes taken */
	unsigned char		b[64];
	unsigned int		bl;
} TSL_SHA;

static const unsigned int	tsl_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define TSL_ROR(x, n)	( ( (x) >> (n) ) | ( (x) << ( 32 - (n) ) ) )

TSL_FN void tsl_sha_block( TSL_SHA *c, const unsigned char *p )
{
	unsigned int	w[64], a, b, d, e, f, g, h, cc, t1, t2;
	int		i;

	for ( i = 0; i < 16; i++ ) {
		w[i] = ( (unsigned int)p[i * 4] << 24 ) | ( (unsigned int)p[i * 4 + 1] << 16 )
		     | ( (unsigned int)p[i * 4 + 2] << 8 ) | p[i * 4 + 3];
	}
	for ( i = 16; i < 64; i++ ) {
		unsigned int	s0 = TSL_ROR(w[i - 15], 7) ^ TSL_ROR(w[i - 15], 18) ^ ( w[i - 15] >> 3 );
		unsigned int	s1 = TSL_ROR(w[i - 2], 17) ^ TSL_ROR(w[i - 2], 19) ^ ( w[i - 2] >> 10 );

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
	e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
	for ( i = 0; i < 64; i++ ) {
		t1 = h + ( TSL_ROR(e, 6) ^ TSL_ROR(e, 11) ^ TSL_ROR(e, 25) ) + ( ( e & f ) ^ ( ~e & g ) ) + tsl_k[i] + w[i];
		t2 = ( TSL_ROR(a, 2) ^ TSL_ROR(a, 13) ^ TSL_ROR(a, 22) ) + ( ( a & b ) ^ ( a & cc ) ^ ( b & cc ) );
		h = g; g = f; f = e; e = d + t1;
		d = cc; cc = b; b = a; a = t1 + t2;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
	c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

TSL_FN void tsl_sha_init( TSL_SHA *c )
{
	static const unsigned int	h0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
						  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

	memcpy(c->h, h0, sizeof(h0));
	c->n = 0;
	c->bl = 0;
}

TSL_FN void tsl_sha_add( TSL_SHA *c, const void *data, size_t n )
{
	const unsigned char	*p = (const unsigned char *)data;

	c->n += n;
	while ( n > 0 ) {
		size_t	k = 64 - c->bl;

		if ( k > n ) k = n;
		memcpy(c->b + c->bl, p, k);
		c->bl += (unsigned int)k;
		p += k;
		n -= k;
		if ( c->bl == 64 ) {
			tsl_sha_block(c, c->b);
			c->bl = 0;
		}
	}
}

TSL_FN void tsl_sha_end( TSL_SHA *c, unsigned char out[32] )
{
	unsigned long long	bits = c->n * 8;
	unsigned char		pad = 0x80, z = 0, lb[8];
	int			i;

	tsl_sha_add(c, &pad, 1);
	while ( c->bl != 56 ) tsl_sha_add(c, &z, 1);
	for ( i = 0; i < 8; i++ ) lb[i] = (unsigned char)( bits >> ( 56 - 8 * i ) );
	tsl_sha_add(c, lb, 8);
	for ( i = 0; i < 8; i++ ) {
		out[i * 4] = (unsigned char)( c->h[i] >> 24 );
		out[i * 4 + 1] = (unsigned char)( c->h[i] >> 16 );
		out[i * 4 + 2] = (unsigned char)( c->h[i] >> 8 );
		out[i * 4 + 3] = (unsigned char)c->h[i];
	}
}

TSL_FN void tsl_hex( const unsigned char *b, int n, char *out )
{
	static const char	hx[] = "0123456789abcdef";
	int			i;

	for ( i = 0; i < n; i++ ) {
		out[i * 2] = hx[b[i] >> 4];
		out[i * 2 + 1] = hx[b[i] & 15];
	}
	out[n * 2] = 0;
}

TSL_FN int tsl_unhex( const char *s, unsigned char *b, int n )
{
	int	i, k;

	for ( i = 0; i < n * 2; i++ ) {
		char	c = s[i];
		int	v = ( c >= '0' && c <= '9' ) ? c - '0' : ( c >= 'a' && c <= 'f' ) ? c - 'a' + 10
			  : ( c >= 'A' && c <= 'F' ) ? c - 'A' + 10 : -1;

		if ( v < 0 ) return -1;
		k = i / 2;
		b[k] = (unsigned char)( ( i & 1 ) ? ( b[k] | v ) : ( v << 4 ) );
	}
	return n;
}

/* The SHA-256 of a script's record 0 as it is, in hex */
TSL_FN void tsl_hash( const void *rec, long len, char out[TSL_HASH_HEX] )
{
	TSL_SHA		c;
	unsigned char	d[32];

	tsl_sha_init(&c);
	if ( rec != NULL && len > 0 ) tsl_sha_add(&c, rec, (size_t)len);
	tsl_sha_end(&c, d);
	tsl_hex(d, 32, out);
}

/* ---------------------------------------------------------------- the script with what it imports */

/*
 * A link of record 0 standing right after the word import or from: a
 * module the script reads (tacl_src.c makes it the string
 * "tacl:obj:<UUID>"). The letters before it are looked at with the tags
 * between passed over, so that a word split by a tag of its paragraph
 * still counts.
 */
TSL_FN int tsl_after_import( const char *xml, const char *at )
{
	const char	*p = at, *e;
	int		n;

	for ( ;; ) {
		while ( p > xml && ( p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' || p[-1] == '\r' ) ) p--;
		if ( p > xml && p[-1] == '>' ) {
			/* a tag before it: passed over to its '<' */
			while ( p > xml && p[-1] != '<' ) p--;
			if ( p > xml ) p--;
			continue;
		}
		break;
	}
	e = p;
	while ( p > xml && ( ( p[-1] >= 'a' && p[-1] <= 'z' ) || ( p[-1] >= 'A' && p[-1] <= 'Z' ) ) ) p--;
	n = (int)( e - p );
	if ( !( ( n == 6 && strncmp(p, "import", 6) == 0 ) || ( n == 4 && strncmp(p, "from", 4) == 0 ) ) ) return 0;
	if ( p == xml ) return 1;
	return !( ( p[-1] >= '0' && p[-1] <= '9' ) || p[-1] == '_' || p[-1] == '$' || ( p[-1] & 0x80 ) != 0 );
}

/* The modules a record 0 imports, in their order, into *list (free it): how many, or -1 no memory */
TSL_FN int tsl_imports( const char *xml, long len, TS_UUID **list )
{
	const char	*p = xml, *end = xml + len;
	int		n = 0, cap = 0;

	*list = NULL;
	while ( p < end && ( p = strstr(p, "<link") ) != NULL && p < end ) {
		const char	*gt = strchr(p, '>'), *id;
		char		us[TS_UUID_STRLEN + 1];
		TS_UUID		u;

		if ( gt == NULL ) break;
		id = strstr(p, " id=\"");
		if ( id != NULL && id < gt && tsl_after_import(xml, p) ) {
			const char	*v = id + 5, *q = strchr(v, '"'), *s;

			for ( s = q; q != NULL && s > v && s[-1] != '/'; s-- ) ;
			if ( q != NULL && q - s >= TS_UUID_STRLEN ) {
				memcpy(us, s, TS_UUID_STRLEN);
				us[TS_UUID_STRLEN] = 0;
				if ( ts_str_to_uuid(us, &u) >= E_OK ) {
					if ( n == cap ) {
						int	nc = ( cap == 0 ) ? 8 : cap * 2;
						TS_UUID	*nl = (TS_UUID *)realloc(*list, sizeof(TS_UUID) * (size_t)nc);

						if ( nl == NULL ) {
							free(*list);
							*list = NULL;
							return -1;
						}
						*list = nl;
						cap = nc;
					}
					(*list)[n++] = u;
				}
			}
		}
		p = gt + 1;
	}
	return n;
}

/* Record 0 of an object read whole for tsl_digest, into memory of its own: E_OK, or why not */
typedef int (*TSL_READ)( void *arg, const TS_UUID *u, unsigned char **rec, long *len );

/* The reader of a program that keeps nothing: record 0 as the object holds it now */
TSL_FN int tsl_read_rec0( void *arg, const TS_UUID *u, unsigned char **rec, long *len )
{
	ID		k = ob_opn_obj(u, OB_OP_READ);
	SZ		asz = 0, cap;
	unsigned char	*b;
	ER		er;

	(void)arg;
	*rec = NULL;
	*len = 0;
	if ( k <= 0 ) return ( k < 0 ) ? (int)k : E_OBJ;
	er = ob_rea_rec(k, 0, 0, NULL, 0, &asz);
	cap = ( er >= E_OK && asz > 0 ) ? asz : 0;
	b = (unsigned char *)malloc((size_t)cap + 1);
	if ( b == NULL ) {
		ob_cls_obj(k);
		return E_NOMEM;
	}
	asz = 0;
	er = ( cap > 0 ) ? ob_rea_rec(k, 0, 0, b, cap, &asz) : E_OK;
	ob_cls_obj(k);
	if ( er < E_OK ) {
		free(b);
		return er;
	}
	if ( asz > cap ) asz = cap;
	b[asz] = 0;
	*rec = b;
	*len = (long)asz;
	return E_OK;
}

typedef struct {
	TSL_READ	rd;
	void		*arg;
	TS_UUID		*seen;		/* the main script, then every module met, in the order met */
	char		(*hash)[TSL_HASH_HEX];
	int		n, cap;
	int		bad;		/* memory ran out */
} TSL_WALK;

TSL_FN int tsl_walk_seen( const TSL_WALK *w, const TS_UUID *u )
{
	int	i;

	for ( i = 0; i < w->n; i++ ) {
		if ( memcmp(&w->seen[i], u, sizeof(*u)) == 0 ) return 1;
	}
	return 0;
}

/* u and the modules it imports, depth first, each once */
TSL_FN void tsl_walk( TSL_WALK *w, const TS_UUID *u )
{
	unsigned char	*rec = NULL;
	long		len = 0;
	TS_UUID		*im = NULL;
	int		k, ni, at;

	if ( w->bad || tsl_walk_seen(w, u) ) return;
	if ( w->n == w->cap ) {
		int	nc = ( w->cap == 0 ) ? 8 : w->cap * 2;
		TS_UUID	*ns = (TS_UUID *)realloc(w->seen, sizeof(TS_UUID) * (size_t)nc);
		char	(*nh)[TSL_HASH_HEX];

		if ( ns == NULL ) {
			w->bad = 1;
			return;
		}
		w->seen = ns;
		nh = (char (*)[TSL_HASH_HEX])realloc(w->hash, sizeof(*nh) * (size_t)nc);
		if ( nh == NULL ) {
			w->bad = 1;
			return;
		}
		w->hash = nh;
		w->cap = nc;
	}
	at = w->n++;
	w->seen[at] = *u;
	if ( w->rd(w->arg, u, &rec, &len) < E_OK ) {
		/* not read: named as missing, so that its coming later changes the whole */
		strcpy(w->hash[at], "-");
		return;
	}
	tsl_hash(rec, len, w->hash[at]);
	ni = tsl_imports((const char *)rec, len, &im);
	free(rec);
	if ( ni < 0 ) {
		w->bad = 1;
		return;
	}
	for ( k = 0; k < ni; k++ ) tsl_walk(w, &im[k]);
	free(im);
}

/*
 * The hash a seal and a route keep of a script: the SHA-256 of its
 * record 0 when it imports nothing (as before), else the SHA-256 of
 *
 *   "tacl-digest 1\n" HASH0 "\n" then for each module met, depth first
 *   and each once, UUID " " HASH "\n"
 *
 * HASH the module's record 0's ("-" when it cannot be read). rd reads a
 * record 0 (tsl_read_rec0, or a reader that keeps what it read for the
 * run to use). E_OK, or E_NOMEM.
 */
TSL_FN int tsl_digest( const TS_UUID *script, TSL_READ rd, void *arg, char out[TSL_HASH_HEX] )
{
	TSL_WALK	w;
	TSL_SHA		c;
	unsigned char	d[32];
	char		us[TS_UUID_STRLEN + 1];
	int		i;

	memset(&w, 0, sizeof(w));
	w.rd = rd;
	w.arg = arg;
	tsl_walk(&w, script);
	if ( w.bad || w.n == 0 ) {
		free(w.seen);
		free(w.hash);
		return E_NOMEM;
	}
	if ( w.n == 1 ) {
		strcpy(out, w.hash[0]);
	} else {
		tsl_sha_init(&c);
		tsl_sha_add(&c, "tacl-digest 1\n", 14);
		tsl_sha_add(&c, w.hash[0], strlen(w.hash[0]));
		tsl_sha_add(&c, "\n", 1);
		for ( i = 1; i < w.n; i++ ) {
			ts_uuid_text(&w.seen[i], us);
			tsl_sha_add(&c, us, TS_UUID_STRLEN);
			tsl_sha_add(&c, " ", 1);
			tsl_sha_add(&c, w.hash[i], strlen(w.hash[i]));
			tsl_sha_add(&c, "\n", 1);
		}
		tsl_sha_end(&c, d);
		tsl_hex(d, 32, out);
	}
	free(w.seen);
	free(w.hash);
	return E_OK;
}

/* ---------------------------------------------------------------- what a script declares */

/*
 * The leave a script object declares (tessronos.tacl.needs, a JSON array
 * of names) as its names parted by commas, in the order written, each of
 * any length, in memory of its own ("" none); NULL no memory. The one
 * form the run, the seal, the route's pins and 管理情報 all read it in.
 */
TSL_FN char *tsl_needs_of( const TS_UUID *u )
{
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);
	SZ	asz = 0;
	UB	*j = NULL, *w;
	char	*out = NULL;
	size_t	n = 0;
	T_JSON	root, it;

	if ( k > 0 && ob_get_atv(k, (CONST UB *)"tessronos.tacl.needs", NULL, 0, &asz) >= E_OK && asz > 0 ) {
		j = (UB *)malloc((size_t)asz + 1);
		if ( j != NULL && ob_get_atv(k, (CONST UB *)"tessronos.tacl.needs", j, asz, &asz) >= E_OK ) {
			j[asz] = 0;
		} else {
			free(j);
			j = NULL;
		}
	}
	if ( k > 0 ) ob_cls_obj(k);
	out = (char *)calloc(1, ( j != NULL ) ? (size_t)asz + 1 : 1);
	if ( out == NULL || j == NULL ) {
		free(j);
		return out;
	}
	if ( js_parse(j, (INT)asz, &root) >= E_OK && js_type(&root) == JS_ARRAY ) {
		memset(&it, 0, sizeof(it));
		while ( js_next(&root, &it) ) {
			INT	l;

			if ( js_type(&it) != JS_STRING ) continue;
			w = (UB *)malloc((size_t)it.len + 1);
			if ( w == NULL ) break;
			l = js_str(&it, w, it.len + 1);
			/* a name with a comma in it would be read as two: it is no name of a leave */
			if ( l > 0 && strchr((const char *)w, ',') == NULL ) {
				if ( n > 0 ) out[n++] = ',';
				memcpy(out + n, w, (size_t)l);
				n += (size_t)l;
				out[n] = 0;
			}
			free(w);
		}
	}
	free(j);
	return out;
}

/* ---------------------------------------------------------------- the leave */

/* The words the person is asked with for a leave of tessronos.tacl.needs; NULL a name not known */
TSL_FN const char *tsl_need_words( const char *need, int len )
{
	static const struct { const char *n, *w; } all[] = {
		{ "read",	"ほかのウインドウの部品と中身を読む" },
		{ "operate",	"部品を押し、文字を入れ、〈機能〉に項目を出す" },
		{ "object",	"書類のほかの実身を書き換え、作り、消す" },
		{ "network",	"ネットワークを使う" },
		{ "person",	"ほかの利用者に仕事を回す" },
		{ "device",	"デバイスに書き込む(デバイスごとに尋ねます)" },
		{ "objread",	"仮身でたどれないほかの実身を読む" },
		{ "edit",	"開いている書類の中身を書き換える(〈取消〉で戻せます)" },
		{ "network:local", "このマシンや、家庭・会社の中のネットワークにつなぐ" },
		{ "stay",	"〈中止〉のパネルを出さずに動き続ける(止めるための通知を出し続けます)" },
	};
	int	i;

	for ( i = 0; i < (int)( sizeof(all) / sizeof(all[0]) ); i++ ) {
		if ( (int)strlen(all[i].n) == len && strncmp(all[i].n, need, (size_t)len) == 0 ) return all[i].w;
	}
	return NULL;
}

/*
 * The line the person is asked with for an item of the leave of l bytes:
 * the words of a name, for "network:<host>" the host named, for
 * "spawn:<name>" the program named (a program of bin by its name), written
 * into buf (cap bytes); NULL an item not known
 */
TSL_FN const char *tsl_need_line( const char *item, size_t l, char *buf, size_t cap )
{
	const char	*w = tsl_need_words(item, (int)l);

	if ( w != NULL ) return w;
	if ( l > 8 && strncmp(item, "network:", 8) == 0 ) {
		snprintf(buf, cap, "ネットワークで「%.*s」につなぐ", (int)( l - 8 ), item + 8);
		return buf;
	}
	if ( l > 6 && strncmp(item, "spawn:", 6) == 0 ) {
		snprintf(buf, cap, "プログラム「%.*s」を台本と同じ制限で起動する", (int)( l - 6 ), item + 6);
		return buf;
	}
	return NULL;
}

/* Whether a list parted by commas has the item of il bytes */
TSL_FN int tsl_scope_hasn( const char *scope, const char *item, size_t il )
{
	const char	*p = scope;

	while ( p != NULL && *p != 0 ) {
		const char	*e = strchr(p, ',');
		size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);

		if ( l == il && strncmp(p, item, il) == 0 ) return 1;
		p = ( e != NULL ) ? e + 1 : NULL;
	}
	return 0;
}

/* Whether a list parted by commas has the item */
TSL_FN int tsl_scope_has( const char *scope, const char *item )
{
	return tsl_scope_hasn(scope, item, strlen(item));
}

/* The item added to the list (cap bytes of room) unless it is in it: 0, or -1 when there is no room */
TSL_FN int tsl_scope_add( char *scope, size_t cap, const char *item )
{
	size_t	n = strlen(scope), il = strlen(item);

	if ( il == 0 || tsl_scope_has(scope, item) ) return 0;
	if ( n + il + 2 > cap ) return -1;
	if ( n > 0 ) scope[n++] = ',';
	memcpy(scope + n, item, il + 1);
	return 0;
}

/* Whether the item of l bytes is device, asked of each device and not kept by its name */
TSL_FN int tsl_is_device( const char *p, size_t l )
{
	return ( l == 6 && strncmp(p, "device", 6) == 0 );
}

/* Every item of need (but device, asked of each device) in scope, items of any length */
TSL_FN int tsl_scope_covers( const char *scope, const char *needs )
{
	const char	*p = needs;

	while ( p != NULL && *p != 0 ) {
		const char	*e = strchr(p, ',');
		size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);

		if ( l > 0 && !tsl_is_device(p, l) && !tsl_scope_hasn(scope, p, l) ) return 0;
		p = ( e != NULL ) ? e + 1 : NULL;
	}
	return 1;
}

/*
 * The leave given for needs: its names, device left out (device:UUID is
 * put for each device). -1 when it does not all fit in cap bytes, so
 * that a leave cut short is never sealed as if it were the whole.
 */
TSL_FN int tsl_scope_of( const char *needs, char *scope, size_t cap )
{
	const char	*p = needs;
	int		r = 0;

	scope[0] = 0;
	while ( p != NULL && *p != 0 ) {
		const char	*e = strchr(p, ',');
		size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);

		if ( l > 0 && !tsl_is_device(p, l) && !tsl_scope_hasn(scope, p, l) ) {
			size_t	n = strlen(scope);

			if ( n + l + 2 > cap ) {
				r = -1;
			} else {
				if ( n > 0 ) scope[n++] = ',';
				memcpy(scope + n, p, l);
				scope[n + l] = 0;
			}
		}
		p = ( e != NULL ) ? e + 1 : NULL;
	}
	return r;
}

/* ---------------------------------------------------------------- the 固有データ */

/* Where element tag ("args", "seal") stands in data: its text's start and length; 0 none */
TSL_FN int tsl_part( const char *data, const char *tag, const char **p_at, size_t *p_len )
{
	char		open[16], close[16];
	const char	*a, *e;

	*p_at = NULL;
	*p_len = 0;
	if ( data == NULL ) return 0;
	snprintf(open, sizeof(open), "<%s>", tag);
	snprintf(close, sizeof(close), "</%s>", tag);
	a = strstr(data, open);
	if ( a == NULL ) return 0;
	a += strlen(open);
	e = strstr(a, close);
	if ( e == NULL ) return 0;
	*p_at = a;
	*p_len = (size_t)( e - a );
	return 1;
}

/* The 固有データ with its seal made seal (NULL: none), in memory of its own; NULL no memory */
TSL_FN char *tsl_data_sealed( const char *data, const char *seal )
{
	const char	*at = NULL;
	size_t		len = 0, n = ( data != NULL ) ? strlen(data) : 0, sl = ( seal != NULL ) ? strlen(seal) : 0;
	char		*o = (char *)malloc(n + sl + 16);

	if ( o == NULL ) return NULL;
	if ( tsl_part(data, "seal", &at, &len) ) {
		size_t	head = (size_t)( at - data ) - 6;		/* before "<seal>" */
		size_t	tail = (size_t)( at - data ) + len + 7;	/* after "</seal>" */

		memcpy(o, data, head);
		o[head] = 0;
		if ( seal != NULL ) sprintf(o + head, "<seal>%s</seal>", seal);
		strcat(o, data + tail);
	} else {
		if ( n > 0 ) memcpy(o, data, n);
		o[n] = 0;
		if ( seal != NULL ) sprintf(o + n, "<seal>%s</seal>", seal);
	}
	return o;
}

/*
 * The 固有データ of a TACL 付箋 of a script: its link (named name,
 * written as an attribute says it), the arguments as they are written
 * (NULL none) and the seal (NULL none); in memory of its own
 */
TSL_FN char *tsl_data_make( const TS_UUID *script, const char *name, const char *args, const char *seal )
{
	size_t	n = 96 + ( name != NULL ? strlen(name) * 6 : 0 ) + ( args != NULL ? strlen(args) : 0 )
		  + ( seal != NULL ? strlen(seal) : 0 );
	char	*o = (char *)malloc(n), us[TS_UUID_STRLEN + 1];
	size_t	k = 0;

	if ( o == NULL ) return NULL;
	ts_uuid_text(script, us);
	k += (size_t)sprintf(o + k, "<link id=\"%s_0.xtad\"", us);
	if ( name != NULL && name[0] != 0 ) {
		const char	*s;

		k += (size_t)sprintf(o + k, " name=\"");
		for ( s = name; *s != 0; s++ ) {
			if ( *s == '"' ) k += (size_t)sprintf(o + k, "&quot;");
			else if ( *s == '<' ) k += (size_t)sprintf(o + k, "&lt;");
			else if ( *s == '&' ) k += (size_t)sprintf(o + k, "&amp;");
			else o[k++] = *s;
		}
		o[k++] = '"';
	}
	k += (size_t)sprintf(o + k, "/>");
	if ( args != NULL && args[0] != 0 ) k += (size_t)sprintf(o + k, "<args>%s</args>", args);
	if ( seal != NULL ) k += (size_t)sprintf(o + k, "<seal>%s</seal>", seal);
	o[k] = 0;
	return o;
}

/* The script a 固有データ links to: 1 and *u, 0 none */
TSL_FN int tsl_data_script( const char *data, TS_UUID *u )
{
	const char	*l = ( data != NULL ) ? strstr(data, "<link") : NULL, *id;
	char		us[TS_UUID_STRLEN + 1];

	if ( l == NULL || ( id = strstr(l, "id=\"") ) == NULL ) return 0;
	id += 4;
	if ( strlen(id) < TS_UUID_STRLEN ) return 0;
	memcpy(us, id, TS_UUID_STRLEN);
	us[TS_UUID_STRLEN] = 0;
	return ( ts_str_to_uuid(us, u) >= E_OK ) ? 1 : 0;
}

/* ---------------------------------------------------------------- the seal */

typedef struct {
	char		scope[TSL_SCOPE_MAX];
	TS_UUID		user;
	char		hash[TSL_HASH_HEX];
	unsigned char	mac[OB_SEAL_LEN];
} TSL_SEAL;

/* What is sealed, into out (TSL_SEAL_TEXT + the arguments' bytes): its length */
TSL_FN int tsl_seal_text( char *out, size_t cap, const char *scope, const TS_UUID *user, const char *hash,
			  const TS_UUID *script, const char *args, size_t alen, const TS_UUID *holder,
			  const TS_UUID *vobjid )
{
	char	u[TS_UUID_STRLEN + 1], s[TS_UUID_STRLEN + 1], h[TS_UUID_STRLEN + 1], v[TS_UUID_STRLEN + 1];
	int	n;

	ts_uuid_text(user, u);
	ts_uuid_text(script, s);
	ts_uuid_text(holder, h);
	ts_uuid_text(vobjid, v);
	n = snprintf(out, cap, "tacl-seal 1\n%s\n%s\n%s\n%s\n%.*s\n%s\n%s\n", ( scope[0] != 0 ) ? scope : "-",
		     u, hash, s, (int)alen, ( args != NULL ) ? args : "", h, v);
	return ( n > 0 && (size_t)n < cap ) ? n : -1;
}

/*
 * A seal made by the calling user's key for the 固有データ data (its
 * arguments read from it) of script: its words ("1 SCOPE USER HASH MAC")
 * into out (TSL_SEAL_TEXT bytes). E_OK, or what ob_seal said
 */
TSL_FN ER tsl_seal_make( char *out, const char *scope, const TS_UUID *user, const char *hash,
			 const TS_UUID *script, const char *data, const TS_UUID *holder, const TS_UUID *vobjid )
{
	const char	*args = NULL;
	size_t		alen = 0, cap;
	char		*t, us[TS_UUID_STRLEN + 1], mh[2 * OB_SEAL_LEN + 1];
	unsigned char	mac[OB_SEAL_LEN];
	int		n;
	ER		er;

	(void)tsl_part(data, "args", &args, &alen);
	cap = TSL_SEAL_TEXT + alen + 64;
	t = (char *)malloc(cap);
	if ( t == NULL ) return E_NOMEM;
	n = tsl_seal_text(t, cap, scope, user, hash, script, args, alen, holder, vobjid);
	er = ( n > 0 ) ? ob_seal(t, (SZ)n, mac) : E_LIMIT;
	free(t);
	if ( er < E_OK ) return er;
	ts_uuid_text(user, us);
	tsl_hex(mac, OB_SEAL_LEN, mh);
	snprintf(out, TSL_SEAL_TEXT, "1 %s %s %s %s", ( scope[0] != 0 ) ? scope : "-", us, hash, mh);
	return E_OK;
}

/* The seal of a 固有データ read: 1 and *s, 0 none or not in this form */
TSL_FN int tsl_seal_read( const char *data, TSL_SEAL *s )
{
	const char	*at = NULL, *p, *f[5];
	size_t		len = 0, fl[5];
	char		us[TS_UUID_STRLEN + 1];
	int		i;

	memset(s, 0, sizeof(*s));
	if ( !tsl_part(data, "seal", &at, &len) ) return 0;
	p = at;
	for ( i = 0; i < 5; i++ ) {
		while ( (size_t)( p - at ) < len && *p == ' ' ) p++;
		f[i] = p;
		while ( (size_t)( p - at ) < len && *p != ' ' ) p++;
		fl[i] = (size_t)( p - f[i] );
		if ( fl[i] == 0 ) return 0;
	}
	if ( fl[0] != 1 || f[0][0] != '1' || fl[1] >= sizeof(s->scope) || fl[2] != TS_UUID_STRLEN
	  || fl[3] != TSL_HASH_HEX - 1 || fl[4] != 2 * OB_SEAL_LEN ) {
		return 0;
	}
	if ( !( fl[1] == 1 && f[1][0] == '-' ) ) {
		memcpy(s->scope, f[1], fl[1]);
		s->scope[fl[1]] = 0;
	}
	memcpy(us, f[2], TS_UUID_STRLEN);
	us[TS_UUID_STRLEN] = 0;
	memcpy(s->hash, f[3], TSL_HASH_HEX - 1);
	s->hash[TSL_HASH_HEX - 1] = 0;
	if ( ts_str_to_uuid(us, &s->user) < E_OK || tsl_unhex(f[4], s->mac, OB_SEAL_LEN) < 0 ) return 0;
	return 1;
}

/* Whether the seal read fits what it says, made by the calling user's key for this script and place */
TSL_FN int tsl_seal_fits( const TSL_SEAL *s, const TS_UUID *script, const char *data, const TS_UUID *holder,
			  const TS_UUID *vobjid )
{
	const char	*args = NULL;
	size_t		alen = 0, cap;
	char		*t;
	int		n, ok = 0;

	(void)tsl_part(data, "args", &args, &alen);
	cap = TSL_SEAL_TEXT + alen + 64;
	t = (char *)malloc(cap);
	if ( t == NULL ) return 0;
	n = tsl_seal_text(t, cap, s->scope, &s->user, s->hash, script, args, alen, holder, vobjid);
	if ( n > 0 && ob_unseal(t, (SZ)n, s->mac) == E_OK ) ok = 1;
	free(t);
	return ok;
}

#endif /* __TACL_SEAL_H__ */
