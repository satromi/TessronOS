/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_font.c
 *	システム環境設定: 〈書体〉 and フォント設定: the faces of the font box, a face's file
 *	read, and what each face is registered as
 */

#include "sysenv_int.h"
#include <ts/bytes.h>

/* ---------------------------------------------------------------- 〈書体〉 */

/*
 * The faces of the 書体箱 (design 10.3). A face object is one whose data
 * record is a font file: OpenType, TrueType, or a collection of them
 * (ttcf) whose faces are counted from 0. What each face is registered
 * as -- 詳細名, used or not, the family documents name it by, its class,
 * its attributes, its base family -- is the JSON of the object's
 * resource DT_FONT_RES, over the defaults the system's own face objects
 * carry in their metadata (tessronos.font.faces); a face neither names
 * is as its file says.
 * The list shows one line a face. Whatever changes the box or what a
 * face is registered as is asked of the desktop (DT_RQ_FONT_*), which
 * opens the faces and draws with them.
 *
 * What a face's file says is read here from the file itself, a table
 * at a time: its names (the 'name' table), the letters it has ('cmap'),
 * whether it is bold or italic ('OS/2', 'head'), whether its letters
 * differ in width ('post') and whether it has forms for vertical writing
 * ('vert' of 'GSUB').
 */

/* the attributes, as include/ts/fn.h numbers them */
#define FA_BOLD		0x0001
#define FA_ITALIC	0x0002
#define FA_BAG		0x0004
#define FA_SHADOW	0x0008
#define FA_PROP		0x0010
#define FA_VERT		0x0020
#define FA_LOOK		0x000F
#define CLS_SERIF	0x6000U

typedef struct {
	TS_UUID	obj;
	INT	index;
	FSET	s;
} FROW;

LOCAL FROW	*frow = NULL;		/* a line for each face of the box, as many as there are */
EXPORT INT	nfrow;

/* ------------------------------------------------ a face's file, read as it is */

#define SF_TABLES	48

typedef struct {
	ID	key;
	INT	rec;			/* the record that is the file */
	INT	nface;
	INT	ntab;
	UW	tag[SF_TABLES], off[SF_TABLES], len[SF_TABLES];
	UD	size;			/* bytes of the whole object */
} SFNT;

#define TAG(a, b, c, d)	( ( (UW)(a) << 24 ) | ( (UW)(b) << 16 ) | ( (UW)(c) << 8 ) | (UW)(d) )

LOCAL BOOL sf_read( SFNT *sf, UW off, void *buf, SZ n )
{
	SZ	asz = 0;

	return (BOOL)( ob_rea_rec(sf->key, sf->rec, (D)off, buf, n, &asz) >= E_OK && asz == n );
}

LOCAL BOOL sf_magic( UW m )
{
	return (BOOL)( m == 0x00010000U || m == TAG('O', 'T', 'T', 'O') || m == TAG('t', 'r', 'u', 'e')
		    || m == TAG('t', 't', 'c', 'f') );
}

LOCAL void sf_close( SFNT *sf )
{
	if ( sf->key > 0 ) ob_cls_obj(sf->key);
	sf->key = 0;
}

/* Face 'index' of an object's font file: E_OK, its tables known */
LOCAL ER sf_open( CONST TS_UUID *u, INT index, SFNT *sf )
{
	T_OBREC	rec[16];
	T_OBREF	r;
	UB	h[16], d[16];
	INT	cnt = 0, i;
	UW	dir = 0;

	memset(sf, 0, sizeof(*sf));
	sf->rec = -1;
	if ( ob_ref_obj(u, &r) >= E_OK ) sf->size = r.size;
	sf->key = ob_opn_obj(u, OB_OP_R);
	if ( sf->key <= 0 ) {
		sf->key = 0;
		return E_NOEXS;
	}
	if ( ob_lst_rec(sf->key, rec, 16, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 16 && sf->rec < 0; i++ ) {
			if ( rec[i].rt == OB_RT_FONT ) sf->rec = rec[i].recno;
		}
		for ( i = 0; i < cnt && i < 16 && sf->rec < 0; i++ ) {
			sf->rec = rec[i].recno;
			if ( !sf_read(sf, 0, h, 4) || !sf_magic(ts_get_be32(h)) ) sf->rec = -1;
		}
	}
	if ( sf->rec < 0 || !sf_read(sf, 0, h, 16) || !sf_magic(ts_get_be32(h)) ) {
		sf_close(sf);
		return E_OBJ;
	}
	sf->nface = 1;
	if ( ts_get_be32(h) == TAG('t', 't', 'c', 'f') ) {
		sf->nface = (INT)ts_get_be32(h + 8);
		if ( sf->nface < 1 ) sf->nface = 1;
		if ( index >= sf->nface || !sf_read(sf, 12 + 4 * (UW)index, d, 4) ) {
			sf_close(sf);
			return E_PAR;
		}
		dir = ts_get_be32(d);
	} else if ( index != 0 ) {
		sf_close(sf);
		return E_PAR;
	}
	if ( !sf_read(sf, dir, d, 12) ) {
		sf_close(sf);
		return E_OBJ;
	}
	sf->ntab = (INT)ts_get_be16(d + 4);
	if ( sf->ntab > SF_TABLES ) sf->ntab = SF_TABLES;
	for ( i = 0; i < sf->ntab; i++ ) {
		if ( !sf_read(sf, dir + 12 + 16 * (UW)i, d, 16) ) break;
		sf->tag[i] = ts_get_be32(d);
		sf->off[i] = ts_get_be32(d + 8);
		sf->len[i] = ts_get_be32(d + 12);
	}
	sf->ntab = i;
	return E_OK;
}

/* A table of the face read whole (at most max bytes); NULL when it has none. The caller frees it */
LOCAL UB *sf_table( SFNT *sf, UW tag, UW max, UW *p_len )
{
	INT	i;
	UB	*b;
	UW	n;

	for ( i = 0; i < sf->ntab && sf->tag[i] != tag; i++ ) ;
	if ( i == sf->ntab || sf->len[i] == 0 ) return NULL;
	n = ( sf->len[i] < max ) ? sf->len[i] : max;
	b = malloc(n);
	if ( b == NULL ) return NULL;
	if ( !sf_read(sf, sf->off[i], b, n) ) {
		free(b);
		return NULL;
	}
	*p_len = n;
	return b;
}

/* UTF-16 written high byte first, as UTF-8 */
LOCAL void utf16_to8( CONST UB *s, UW n, char *out, INT max )
{
	INT	k = 0;
	UW	i;

	for ( i = 0; i + 1 < n && k < max - 4; i += 2 ) {
		UW	c = ts_get_be16(s + i);

		if ( c >= 0xD800 && c < 0xDC00 && i + 3 < n ) {
			UW	lo = ts_get_be16(s + i + 2);

			if ( lo >= 0xDC00 && lo < 0xE000 ) {
				c = 0x10000 + ( ( c - 0xD800 ) << 10 ) + ( lo - 0xDC00 );
				i += 2;
			}
		}
		if ( c < 0x20 ) continue;
		if ( c < 0x80 ) {
			out[k++] = (char)c;
		} else if ( c < 0x800 ) {
			out[k++] = (char)( 0xC0 | ( c >> 6 ) );
			out[k++] = (char)( 0x80 | ( c & 0x3F ) );
		} else if ( c < 0x10000 ) {
			out[k++] = (char)( 0xE0 | ( c >> 12 ) );
			out[k++] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
			out[k++] = (char)( 0x80 | ( c & 0x3F ) );
		} else {
			out[k++] = (char)( 0xF0 | ( c >> 18 ) );
			out[k++] = (char)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
			out[k++] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
			out[k++] = (char)( 0x80 | ( c & 0x3F ) );
		}
	}
	out[k] = 0;
}

/*
 * One of the face's names (the 'name' table's nameID): Japanese when it
 * has it in Japanese, else English, else in whatever it has; "" none.
 */
LOCAL void sf_name( CONST UB *nt, UW len, UW id, BOOL japanese, char *out, INT max )
{
	UW	n, so, i, best = 0xFFFF;
	INT	rank = 0;

	out[0] = 0;
	if ( nt == NULL || len < 6 ) return;
	n = ts_get_be16(nt + 2);
	so = ts_get_be16(nt + 4);
	for ( i = 0; i < n && 6 + 12 * i + 12 <= len; i++ ) {
		CONST UB *r = nt + 6 + 12 * i;
		UW	pl = ts_get_be16(r), en = ts_get_be16(r + 2), lang = ts_get_be16(r + 4);
		INT	k = 0;

		if ( ts_get_be16(r + 6) != id ) continue;
		if ( pl == 3 && ( en == 1 || en == 10 ) ) {
			k = ( japanese && lang == 0x0411 ) ? 4 : ( lang == 0x0409 ) ? 3 : 2;
		} else if ( pl == 0 ) {
			k = 2;
		} else if ( pl == 1 && en == 0 ) {
			k = 1;
		}
		if ( k > rank ) {
			rank = k;
			best = i;
		}
	}
	if ( rank == 0 ) return;
	{
		CONST UB *r = nt + 6 + 12 * best;
		UW	l = ts_get_be16(r + 8), o = so + ts_get_be16(r + 10);

		if ( o + l > len ) return;
		if ( rank == 1 ) {
			INT	k;

			for ( k = 0; k < (INT)l && k < max - 1; k++ ) out[k] = ( nt[o + k] < 0x80 ) ? (char)nt[o + k] : '?';
			out[k] = 0;
		} else {
			utf16_to8(nt + o, l, out, max);
		}
	}
}

/* What the face's data says of it */
typedef struct {
	char	family[FNAME_MAX];	/* its family (16, else 1) */
	char	full[FNAME_MAX];	/* its full name (4) */
	UINT	attr;			/* FA_BOLD FA_ITALIC FA_PROP FA_VERT as the data says */
	UINT	cls;			/* a class guessed from what it says of its kind */
	UW	lo, hi;			/* the codes it has letters for */
	UW	count;
} SFINFO;

/* The codes a cmap subtable maps (format 4 or 12) */
LOCAL void cmap_range( CONST UB *t, UW len, SFINFO *si )
{
	UW	n, i, best = 0, fmt = 0, sub;
	INT	rank = 0;

	if ( len < 4 ) return;
	n = ts_get_be16(t + 2);
	for ( i = 0; i < n && 4 + 8 * i + 8 <= len; i++ ) {
		UW	pl = ts_get_be16(t + 4 + 8 * i), en = ts_get_be16(t + 6 + 8 * i), o = ts_get_be32(t + 8 + 8 * i);
		INT	k = 0;

		if ( o + 4 > len ) continue;
		if ( ( pl == 3 && en == 10 ) || ( pl == 0 && ( en == 4 || en == 6 ) ) ) k = 3;
		else if ( ( pl == 3 && en == 1 ) || pl == 0 ) k = 2;
		if ( k > rank && ( ts_get_be16(t + o) == 4 || ts_get_be16(t + o) == 12 ) ) {
			rank = k;
			best = o;
		}
	}
	if ( rank == 0 ) return;
	sub = best;
	fmt = ts_get_be16(t + sub);
	si->lo = 0xFFFFFFFFU;
	if ( fmt == 12 && sub + 16 <= len ) {
		UW	ng = ts_get_be32(t + sub + 12);

		for ( i = 0; i < ng && sub + 16 + 12 * i + 12 <= len; i++ ) {
			UW	a = ts_get_be32(t + sub + 16 + 12 * i), b = ts_get_be32(t + sub + 20 + 12 * i);

			if ( b < a ) continue;
			if ( a < si->lo ) si->lo = a;
			if ( b > si->hi ) si->hi = b;
			si->count += b - a + 1;
		}
	} else if ( fmt == 4 && sub + 14 <= len ) {
		UW	seg = ts_get_be16(t + sub + 6) / 2;

		for ( i = 0; i < seg; i++ ) {
			UW	eo = sub + 14 + 2 * i, so = sub + 16 + 2 * seg + 2 * i;
			UW	a, b;

			if ( so + 2 > len ) break;
			a = ts_get_be16(t + so);
			b = ts_get_be16(t + eo);
			if ( a == 0xFFFF || b < a ) continue;
			if ( a < si->lo ) si->lo = a;
			if ( b > si->hi ) si->hi = b;
			si->count += b - a + 1;
		}
	}
	if ( si->count == 0 ) si->lo = 0;
}

/* Whether the face's substitutions have the vertical forms ('vert' or 'vrt2') */
LOCAL BOOL has_vert( CONST UB *g, UW len )
{
	UW	fl, n, i;

	if ( g == NULL || len < 10 ) return FALSE;
	fl = ts_get_be16(g + 6);
	if ( fl + 2 > len ) return FALSE;
	n = ts_get_be16(g + fl);
	for ( i = 0; i < n && fl + 2 + 6 * i + 6 <= len; i++ ) {
		UW	t = ts_get_be32(g + fl + 2 + 6 * i);

		if ( t == TAG('v', 'e', 'r', 't') || t == TAG('v', 'r', 't', '2') ) return TRUE;
	}
	return FALSE;
}

LOCAL void sf_info( SFNT *sf, SFINFO *si )
{
	UB	*t;
	UW	len = 0;

	memset(si, 0, sizeof(*si));
	t = sf_table(sf, TAG('n', 'a', 'm', 'e'), 256 * 1024, &len);
	if ( t != NULL ) {
		sf_name(t, len, 16, FALSE, si->family, sizeof(si->family));
		if ( si->family[0] == 0 ) sf_name(t, len, 1, FALSE, si->family, sizeof(si->family));
		sf_name(t, len, 4, TRUE, si->full, sizeof(si->full));
		free(t);
	}
	if ( si->full[0] == 0 ) snprintf(si->full, sizeof(si->full), "%s", si->family);
	t = sf_table(sf, TAG('c', 'm', 'a', 'p'), 4 * 1024 * 1024, &len);
	if ( t != NULL ) {
		cmap_range(t, len, si);
		free(t);
	}
	si->attr = FA_PROP;
	t = sf_table(sf, TAG('O', 'S', '/', '2'), 96, &len);
	if ( t != NULL ) {
		if ( len >= 64 ) {
			UW	sel = ts_get_be16(t + 62), fam = ts_get_be16(t + 30) >> 8;

			if ( ( sel & 0x01 ) != 0 ) si->attr |= FA_ITALIC;
			if ( ( sel & 0x20 ) != 0 || ts_get_be16(t + 4) >= 600 ) si->attr |= FA_BOLD;
			/* the kind it says it is: the serif kinds, the sans, the script */
			if ( ( fam >= 1 && fam <= 5 ) || fam == 7 ) si->cls = CLS_SERIF | 0x1000U;
			else if ( fam == 8 ) si->cls = 0x0040U;
			else if ( fam == 10 ) si->cls = 0x0100U;
			if ( len >= 82 && ( ts_get_be32(t + 78) & ( 1U << 17 ) ) != 0 && si->cls != 0 ) si->cls |= 0x0010U;
		}
		free(t);
	}
	t = sf_table(sf, TAG('p', 'o', 's', 't'), 16, &len);
	if ( t != NULL ) {
		if ( len >= 16 && ts_get_be32(t + 12) != 0 ) si->attr &= ~FA_PROP;
		free(t);
	}
	t = sf_table(sf, TAG('G', 'S', 'U', 'B'), 64 * 1024, &len);
	if ( t != NULL ) {
		if ( has_vert(t, len) ) si->attr |= FA_VERT;
		free(t);
	}
}

/* ------------------------------------------------ the settings, as the resource keeps them */

LOCAL UINT hex4( CONST char *s )
{
	UINT	v = 0;
	INT	i;

	for ( i = 0; s[i] != 0 && i < 8; i++ ) {
		char	c = s[i];

		if ( c >= '0' && c <= '9' )      v = ( v << 4 ) | (UINT)( c - '0' );
		else if ( c >= 'a' && c <= 'f' ) v = ( v << 4 ) | (UINT)( c - 'a' + 10 );
		else if ( c >= 'A' && c <= 'F' ) v = ( v << 4 ) | (UINT)( c - 'A' + 10 );
		else if ( c == 'x' || c == 'X' ) v = 0;
		else if ( c != ' ' ) return 0x10000U;	/* not a number */
	}
	return v;
}

/*
 * A resource of an object read whole, however long, into a buffer of its
 * own (free it): read from its start into twice the room while it fills
 * the room. Its length, or an error.
 */
LOCAL INT res_all( ID key, CONST char *name, UB **p_buf )
{
	SZ	room = 4096, asz;
	UB	*b;
	ER	er;

	for ( ;; ) {
		b = (UB *)malloc((size_t)room + 1);
		if ( b == NULL ) {
			*p_buf = NULL;
			return E_NOMEM;
		}
		asz = 0;
		er = ob_rea_res(key, (CONST UB *)name, 0, b, room, &asz);
		if ( er < E_OK || asz < room ) break;
		free(b);
		room *= 2;
	}
	if ( er < E_OK ) {
		free(b);
		*p_buf = NULL;
		return (INT)er;
	}
	b[asz] = 0;
	*p_buf = b;
	return (INT)asz;
}

/* A string member put over f's, when the JSON object has it and it is not empty */
LOCAL void fstr_over( CONST T_JSON *o, CONST char *name, char *to, INT max )
{
	char	t[FNAME_MAX];

	if ( js_get_str(o, name, (UB *)t, sizeof(t)) > 0 ) snprintf(to, (size_t)max, "%s", t);
}

/*
 * Each face of a JSON array put over the settings the arrays have for
 * its index, a face not there yet added (used unless it says not): the
 * arrays grow as they need to.
 */
LOCAL void faces_over( CONST T_JSON *list, FSET **p_fs, INT **p_idx, INT *p_n, INT *p_cap )
{
	T_JSON	it, v;
	char	h[16];
	INT	index, k;

	for ( it.s = NULL; js_next(list, &it); ) {
		FSET	*f;

		index = (INT)js_get_num(&it, "index", 0);
		if ( index < 0 || index >= 64 ) continue;
		for ( k = 0; k < *p_n && (*p_idx)[k] != index; k++ ) ;
		if ( k == *p_n ) {
			if ( *p_n == *p_cap ) {
				INT	nc = ( *p_cap > 0 ) ? *p_cap * 2 : 8;
				FSET	*nf = (FSET *)realloc(*p_fs, sizeof(FSET) * (size_t)nc);
				INT	*ni;

				if ( nf == NULL ) return;
				*p_fs = nf;
				ni = (INT *)realloc(*p_idx, sizeof(INT) * (size_t)nc);
				if ( ni == NULL ) return;
				*p_idx = ni;
				*p_cap = nc;
			}
			memset(&(*p_fs)[k], 0, sizeof(FSET));
			(*p_fs)[k].use = TRUE;
			(*p_idx)[k] = index;
			(*p_n)++;
		}
		f = &(*p_fs)[k];
		if ( js_get(&it, "use", &v) >= E_OK ) f->use = js_bool(&v, f->use);
		fstr_over(&it, "name", f->name, sizeof(f->name));
		fstr_over(&it, "family", f->family, sizeof(f->family));
		fstr_over(&it, "base", f->base, sizeof(f->base));
		if ( js_get_str(&it, "class", (UB *)h, sizeof(h)) > 0 ) f->cls = hex4(h) & 0xFFFFU;
		if ( js_get_str(&it, "attr", (UB *)h, sizeof(h)) > 0 ) f->attr = hex4(h) & 0xFFFFU;
	}
}

/*
 * The faces an object's settings name, every one, in arrays of their own
 * (free them): the defaults of its metadata (tessronos.font.faces), what
 * its resource DT_FONT_RES says over them, member by member -- a member
 * the resource leaves out or gives empty keeps the metadata's. How many.
 */
LOCAL INT faces_all( CONST TS_UUID *u, FSET **p_fs, INT **p_idx )
{
	UB		*raw = NULL;
	T_JSON		root, list;
	ID		key;
	SZ		asz = 0;
	INT		n = 0, cap = 0, len;

	*p_fs = NULL;
	*p_idx = NULL;
	key = ob_opn_obj(u, OB_OP_R);
	if ( key > 0 ) {
		if ( ob_get_atv(key, (CONST UB *)DT_FONT_META, NULL, 0, &asz) >= E_OK && asz > 0
		  && ( raw = (UB *)malloc((size_t)asz + 1) ) != NULL ) {
			if ( ob_get_atv(key, (CONST UB *)DT_FONT_META, raw, asz, &asz) >= E_OK
			  && js_parse(raw, (INT)asz, &list) >= E_OK ) {
				faces_over(&list, p_fs, p_idx, &n, &cap);
			}
			free(raw);
			raw = NULL;
		}
		len = res_all(key, DT_FONT_RES, &raw);
		if ( len > 0 && js_parse(raw, len, &root) >= E_OK && js_get(&root, "faces", &list) >= E_OK ) {
			faces_over(&list, p_fs, p_idx, &n, &cap);
		}
		free(raw);
		ob_cls_obj(key);
	}
	if ( *p_fs == NULL ) *p_fs = (FSET *)calloc(1, sizeof(FSET));
	if ( *p_idx == NULL ) *p_idx = (INT *)calloc(1, sizeof(INT));
	if ( *p_fs == NULL || *p_idx == NULL ) {
		free(*p_fs);
		free(*p_idx);
		*p_fs = NULL;
		*p_idx = NULL;
		return 0;
	}
	return n;
}

/*
 * What the object's settings say of its faces, every one of them, into
 * fs and idx of room for max (max 0: only how many). How many there are.
 */
LOCAL INT faces_said( CONST TS_UUID *u, FSET *fs, INT *idx, INT max )
{
	FSET	*all;
	INT	*ix, n, k;

	n = faces_all(u, &all, &ix);
	for ( k = 0; k < n && k < max; k++ ) {
		fs[k] = all[k];
		idx[k] = ix[k];
	}
	free(all);
	free(ix);
	return n;
}

/* Whether an object has settings of its own (a face saved, 書体を保存する) */
LOCAL BOOL has_settings( CONST TS_UUID *u )
{
	return (BOOL)( faces_said(u, NULL, NULL, 0) > 0 );
}

/* A string into JSON, in its quotes */
LOCAL void js_put_str( char *b, INT max, CONST char *s )
{
	INT	k = (INT)strlen(b);

	if ( k < max - 1 ) b[k++] = '"';
	for ( ; *s != 0 && k < max - 3; s++ ) {
		if ( *s == '"' || *s == '\\' ) b[k++] = '\\';
		if ( (UB)*s >= 0x20 ) b[k++] = *s;
	}
	if ( k < max - 1 ) b[k++] = '"';
	b[k] = 0;
}

/*
 * One face's settings as DT_RQ_FONT_REG and DT_RQ_FONT_SET take them:
 * three names of FNAME_MAX, each escaped twice as long at most, and the
 * words around them
 */
#define FSET_JSON_MAX	( 3 * 2 * FNAME_MAX + 128 )

LOCAL void fset_json( CONST FSET *f, char *b, INT max )
{
	char	t[64];

	snprintf(b, max, "{\"name\":");
	js_put_str(b, max, f->name);
	snprintf(t, sizeof(t), ",\"use\":%s,\"family\":", f->use ? "true" : "false");
	strncat(b, t, max - strlen(b) - 1);
	js_put_str(b, max, f->family);
	snprintf(t, sizeof(t), ",\"class\":\"%04x\",\"attr\":\"%04x\",\"base\":", f->cls & 0xFFFFU, f->attr & 0xFFFFU);
	strncat(b, t, max - strlen(b) - 1);
	js_put_str(b, max, f->base);
	strncat(b, "}", max - strlen(b) - 1);
}

/*
 * A face's settings: as its object's resource says, the rest as its file
 * says -- its full name for 詳細名, its family, the class its kind
 * suggests, its looks.
 */
LOCAL void fset_of( CONST SFINFO *si, CONST FSET *said, FSET *f )
{
	if ( said != NULL ) {
		*f = *said;
	} else {
		memset(f, 0, sizeof(*f));
		f->use = TRUE;
		f->cls = si->cls;
		f->attr = si->attr;
	}
	if ( f->name[0] == 0 ) snprintf(f->name, sizeof(f->name), "%s", si->full);
	if ( f->family[0] == 0 ) snprintf(f->family, sizeof(f->family), "%s", si->family);
	/* what the data says is the data's */
	f->attr = ( f->attr & ~( FA_PROP | FA_VERT ) ) | ( si->attr & ( FA_PROP | FA_VERT ) );
}

/* ------------------------------------------------ the list */

EXPORT void fill_fonts( void )
{
	TS_UUID		*ids;
	NAME64		*nm;
	FSET		*said;
	INT		*idx, n, i, k, ns, cap = 0;
	char		**line = NULL;
	SFNT		sf;
	SFINFO		si;

	/* a line for every face of every object of the box, however many */
	n = box_links(SYSDEF_FONT_BOX, &ids, &nm);
	nfrow = 0;
	for ( i = 0; i < n; i++ ) {
		ns = faces_all(&ids[i], &said, &idx);
		if ( nfrow + ( ( ns > 0 ) ? ns : 1 ) > cap ) {
			INT	nc = ( cap > 0 ) ? cap * 2 : 32;
			FROW	*nf;
			char	**nl;

			while ( nc < nfrow + ( ( ns > 0 ) ? ns : 1 ) ) nc *= 2;
			nf = (FROW *)realloc(frow, sizeof(FROW) * (size_t)nc);
			if ( nf != NULL ) frow = nf;
			nl = (char **)realloc(line, sizeof(char *) * (size_t)nc);
			if ( nl != NULL ) line = nl;
			if ( nf == NULL || nl == NULL ) {
				free(said);
				free(idx);
				break;
			}
			cap = nc;
		}
		for ( k = 0; k < ( ( ns > 0 ) ? ns : 1 ); k++ ) {
			INT	index = ( ns > 0 ) ? idx[k] : 0;
			FROW	*r = &frow[nfrow];

			memset(&si, 0, sizeof(si));
			if ( sf_open(&ids[i], index, &sf) >= E_OK ) {
				sf_info(&sf, &si);
				sf_close(&sf);
			}
			if ( si.full[0] == 0 ) snprintf(si.full, sizeof(si.full), "%s", nm[i]);
			r->obj = ids[i];
			r->index = index;
			fset_of(&si, ( ns > 0 ) ? &said[k] : NULL, &r->s);
			line[nfrow] = (char *)malloc(FNAME_MAX + 24);
			if ( line[nfrow] == NULL ) break;
			snprintf(line[nfrow], FNAME_MAX + 24, "%s\t%s", r->s.name,
				 r->s.use ? "使用する" : "使用しない");
			nfrow++;
		}
		free(said);
		free(idx);
	}
	ui_names(&ui, P_FONTS, (CONST char *const *)line, nfrow);
	for ( i = 0; i < nfrow; i++ ) free(line[i]);
	free(line);
	ui_set_value(&ui, P_FONTS, 0);
	ui_set_value(&ui, P_FONT_USE, 0);
	ui_off(&ui, P_FONT_USE, TRUE);
	{
		char	s[48];

		snprintf(s, sizeof(s), "sysenv: fonts %d\n", nfrow);
		DLOG(APP, (CONST UB *)s);
	}
	free(ids);
	free(nm);
}

/* A line of the list chosen: whether it is used shows */
EXPORT void font_chosen( void )
{
	INT	k = ui_value(&ui, P_FONTS) - 1;

	if ( k < 0 || k >= nfrow ) {
		ui_off(&ui, P_FONT_USE, TRUE);
		return;
	}
	ui_off(&ui, P_FONT_USE, FALSE);
	ui_set_value(&ui, P_FONT_USE, frow[k].s.use ? 1 : 2);
}

/* 使用する／使用しない: taken at once */
EXPORT void font_use( void )
{
	INT	k = ui_value(&ui, P_FONTS) - 1, keep = k + 1;
	BOOL	on = ( ui_value(&ui, P_FONT_USE) != 2 );
	T_DTANS	an;
	char	s[128];
	ER	er;

	if ( k < 0 || k >= nfrow || on == frow[k].s.use ) return;
	er = desk_req(DT_RQ_FONT_USE, &frow[k].obj, frow[k].index, on ? 0 : DT_F_FONT_OFF, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: font use %s %d (%d)\n", frow[k].s.name, (INT)on, (INT)er);
	fill_fonts();
	ui_set_value(&ui, P_FONTS, keep);
	font_chosen();
	DLOG(APP, (CONST UB *)s);		/* told once the list shows it */
	if ( er == E_RONLY ) {
		tell("システムが使う書体は、使用しないにできません。");
	} else if ( er < E_OK ) {
		tell("書体の設定を変更できませんでした。");
	}
}

/* The line chosen, or -1 told why there is none */
LOCAL INT font_pick( CONST char *what )
{
	INT	k = ui_value(&ui, P_FONTS) - 1;

	if ( ui_sheet(&ui) != S_FONT || k < 0 || k >= nfrow ) {
		tell(what);
		return -1;
	}
	return k;
}

/* 保存: the face's object copied as a real object, where the desktop asks */
EXPORT void font_save( void )
{
	INT	k = font_pick("保存する書体を選んでください。");
	T_DTANS	an;
	char	s[96];
	ER	er;

	if ( k < 0 ) return;
	er = desk_req(DT_RQ_FONT_SAVE, &frow[k].obj, frow[k].index, 0, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: font save %d\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er < E_OK && er != E_ABORT ) {
		tell("書体を保存できませんでした。");
	}
}

/* 削除: the face's object taken out of the 書体箱 and deleted */
EXPORT void font_delete( void )
{
	INT	k = font_pick("削除する書体を選んでください。"), i, others = 0;
	CONST char *l[2];
	char	l1[128], l2[128], s[128];
	T_DTANS	an;
	ER	er;

	if ( k < 0 ) return;
	for ( i = 0; i < nfrow; i++ ) {
		if ( i != k && ts_uuid_same(&frow[i].obj, &frow[k].obj) ) others++;
	}
	snprintf(l1, sizeof(l1), "〈%s〉を削除します。", frow[k].s.name);
	if ( others > 0 ) {
		snprintf(l2, sizeof(l2), "同じ実身の書体（ほかに%d書体）も削除されます。", others);
	} else {
		snprintf(l2, sizeof(l2), "保存していない書体は、元に戻せません。");
	}
	l[0] = l1;
	l[1] = l2;
	if ( ui_ask(&ui, PN_FONT_DEL, l, 2) != B_FONT_DEL ) return;
	er = desk_req(DT_RQ_FONT_DEL, &frow[k].obj, 0, 0, NULL, &an);
	snprintf(s, sizeof(s), "sysenv: font delete %s (%d)\n", frow[k].s.name, (INT)er);
	fill_fonts();
	DLOG(APP, (CONST UB *)s);		/* told once the list shows it */
	if ( er == E_RONLY ) {
		tell("システムが使う書体は削除できません。");
	} else if ( er == E_OACV ) {
		tell("書体を削除する権限がありません。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("書体を削除できませんでした。");
	}
}

/* ------------------------------------------------ フォント設定 */

/*
 * A window of its own, a normal one, with the face object's faces: what
 * the file is and what each face is registered as, worked with the
 * panel's parts. Opened from 詳細情報 for a face of the box, or for a
 * font file dropped on the list, which closing it registers when asked.
 * 見本表示 and 注釈表示 put a document of the face's letters and of what
 * its file says of itself in a window of the text editor; the documents
 * are the window's, deleted when it closes.
 */
#define FS_FACES	1
#define FS_SIZE		2
#define FS_RANGE	3
#define FS_SAMPLE	4
#define FS_NOTE		5
#define FS_NAME		6
#define FS_USE		7
#define FS_BOLD		8
#define FS_ITALIC	9
#define FS_BAG		10
#define FS_SHADOW	11
#define FS_PROP		12
#define FS_VERT		13
#define FS_DETAIL	14
#define FS_HEX		15
#define FS_FAMS		16
#define FS_FAMDET	17
#define FS_UNIFY	18

/* ファミリ: the panel of the family and the base */
#define FD_NAME		1
#define FD_CLASS	2
#define FD_LIST		3
#define FD_BNAME	4
#define FD_BCLASS	5
#define FD_BLIST	6
#define FD_SET		8

EXPORT FSWIN	fsw;

/* The face set window's arrays let go */
LOCAL void fsw_free( void )
{
	free(fsw.f);
	free(fsw.was);
	free(fsw.full);
	free(fsw.lo);
	free(fsw.hi);
	free(fsw.count);
	free(fsw.tried);
	free(fsw.fam);
	free(fsw.fam_cls);
	fsw.f = fsw.was = NULL;
	fsw.full = NULL;
	fsw.lo = fsw.hi = fsw.count = NULL;
	fsw.tried = NULL;
	fsw.fam = NULL;
	fsw.fam_cls = NULL;
	fsw.nfam = 0;
}

/* The families there are: those of the box's faces, and the face's own, however many */
LOCAL void fam_collect( void )
{
	INT	i, k;

	free(fsw.fam);
	free(fsw.fam_cls);
	fsw.nfam = 0;
	fsw.fam = malloc(sizeof(*fsw.fam) * (size_t)( nfrow + 1 ));
	fsw.fam_cls = (UINT *)malloc(sizeof(UINT) * (size_t)( nfrow + 1 ));
	if ( fsw.fam == NULL || fsw.fam_cls == NULL ) return;
	for ( i = -1; i < nfrow; i++ ) {
		CONST char *nm = ( i < 0 ) ? fsw.f[fsw.cur].family : frow[i].s.family;
		UINT	cls = ( i < 0 ) ? fsw.f[fsw.cur].cls : frow[i].s.cls;

		if ( nm[0] == 0 ) continue;
		for ( k = 0; k < fsw.nfam && strcmp(fsw.fam[k], nm) != 0; k++ ) ;
		if ( k < fsw.nfam ) continue;
		snprintf(fsw.fam[fsw.nfam], FNAME_MAX, "%s", nm);
		fsw.fam_cls[fsw.nfam] = cls;
		fsw.nfam++;
	}
}

/* The list of families, the face's chosen */
LOCAL void fam_show( UI *u, INT num, CONST char *now )
{
	char		(*line)[FNAME_MAX + 16];
	CONST char	**lp;
	INT		k, cur = 0;

	line = malloc(sizeof(*line) * (size_t)( fsw.nfam + 1 ));
	lp = (CONST char **)malloc(sizeof(char *) * (size_t)( fsw.nfam + 1 ));
	if ( line == NULL || lp == NULL ) {
		free(line);
		free((void *)lp);
		return;
	}
	for ( k = 0; k < fsw.nfam; k++ ) {
		snprintf(line[k], sizeof(line[k]), "%s\t%04X", fsw.fam[k], fsw.fam_cls[k] & 0xFFFFU);
		lp[k] = line[k];
		if ( strcmp(fsw.fam[k], now) == 0 ) cur = k + 1;
	}
	ui_names(u, num, lp, fsw.nfam);
	ui_set_value(u, num, cur);
	free(line);
	free((void *)lp);
}

LOCAL void fs_attr_show( void )
{
	FSET	*f = &fsw.f[fsw.cur];
	char	h[8];

	ui_set_value(&fsw.w, FS_BOLD, ( f->attr & FA_BOLD ) != 0);
	ui_set_value(&fsw.w, FS_ITALIC, ( f->attr & FA_ITALIC ) != 0);
	ui_set_value(&fsw.w, FS_BAG, ( f->attr & FA_BAG ) != 0);
	ui_set_value(&fsw.w, FS_SHADOW, ( f->attr & FA_SHADOW ) != 0);
	ui_set_value(&fsw.w, FS_PROP, ( f->attr & FA_PROP ) != 0);
	ui_set_value(&fsw.w, FS_VERT, ( f->attr & FA_VERT ) != 0);
	snprintf(h, sizeof(h), "%04X", f->attr & 0xFFFFU);
	ui_set_text(&fsw.w, FS_HEX, h);
}

/* The face chosen of the file, shown */
LOCAL void fs_show( void )
{
	FSET	*f = &fsw.f[fsw.cur];
	char	s[96];

	if ( fsw.size >= 1024 * 1024 ) {
		snprintf(s, sizeof(s), "%u KB（%u バイト）", (UINT)( fsw.size / 1024 ), (UINT)fsw.size);
	} else {
		snprintf(s, sizeof(s), "%u バイト", (UINT)fsw.size);
	}
	ui_set_text(&fsw.w, FS_SIZE, s);
	if ( fsw.count[fsw.cur] > 0 ) {
		snprintf(s, sizeof(s), "U+%04X〜U+%04X（%u 字）", (UINT)fsw.lo[fsw.cur], (UINT)fsw.hi[fsw.cur],
			 (UINT)fsw.count[fsw.cur]);
	} else {
		snprintf(s, sizeof(s), "（不明）");
	}
	ui_set_text(&fsw.w, FS_RANGE, s);
	ui_set_text(&fsw.w, FS_NAME, f->name);
	ui_set_value(&fsw.w, FS_USE, f->use ? 1 : 2);
	fs_attr_show();
	fam_collect();
	fam_show(&fsw.w, FS_FAMS, f->family);
	ui_off(&fsw.w, FS_UNIFY, fsw.nface <= 1);
}

/* What the parts hold, into the face chosen's settings */
LOCAL void fs_take( void )
{
	FSET	*f = &fsw.f[fsw.cur];
	char	t[FNAME_MAX];

	if ( ui_text(&fsw.w, FS_NAME, t, sizeof(t)) > 0 ) snprintf(f->name, sizeof(f->name), "%s", t);
	f->use = ( ui_value(&fsw.w, FS_USE) != 2 );
}

/* The attributes from the switches, or from the four digits when 詳細 is on */
LOCAL void fs_attr_take( INT id )
{
	FSET	*f = &fsw.f[fsw.cur];
	UINT	a = f->attr & ~FA_LOOK;

	if ( id == FS_HEX ) {
		char	h[16];
		UINT	v;

		(void)ui_text(&fsw.w, FS_HEX, h, sizeof(h));
		v = hex4(h);
		if ( v > 0xFFFFU ) return;	/* not four digits yet */
		f->attr = ( v & ~( FA_PROP | FA_VERT ) ) | ( f->attr & ( FA_PROP | FA_VERT ) );
		fs_attr_show();
		return;
	}
	if ( ui_value(&fsw.w, FS_BOLD) != 0 ) a |= FA_BOLD;
	if ( ui_value(&fsw.w, FS_ITALIC) != 0 ) a |= FA_ITALIC;
	if ( ui_value(&fsw.w, FS_BAG) != 0 ) a |= FA_BAG;
	if ( ui_value(&fsw.w, FS_SHADOW) != 0 ) a |= FA_SHADOW;
	/* 袋文字 and 影付文字 are not both */
	if ( ( a & FA_BAG ) != 0 && ( a & FA_SHADOW ) != 0 ) {
		a &= ( id == FS_BAG ) ? ~FA_SHADOW : ~FA_BAG;
	}
	f->attr = a;
	fs_attr_show();
}

/* ---- the documents of 見本 and 注釈 */

/*
 * Where a window of 見本 or 注釈 opens, as the "window" of its document's
 * metadata: stepped down and across from the フォント設定 window, so that
 * this one's title band stays in sight and a press on it brings it in
 * front again, on the screen it is on, as large as the text editor opens
 * one or as much of it as that screen leaves. Nothing when the window
 * cannot be read or the screen leaves too little: the editor's own place.
 */
#define DOC_STEP	28		/* down and across from the window it is opened from */
#define DOC_W		900		/* the text editor's own size of a window */
#define DOC_H		640
#define DOC_LEAST_W	200
#define DOC_LEAST_H	120

LOCAL void doc_window( char *s, INT max )
{
	T_OBWPOS	wp;
	T_DPRECT	on, v;
	T_WMPLACE	p;
	SZ		asz = 0;

	s[0] = 0;
	if ( fsw.w.kw <= 0 || ob_rea_rec(fsw.w.kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) < E_OK ) return;
	wm_screen_of(wp.left, wp.top, &on);
	v.left = wp.left + DOC_STEP;
	v.top = wp.top + DOC_STEP;
	v.right = v.left + DOC_W;
	v.bottom = v.top + DOC_H;
	if ( v.right > on.right ) v.right = on.right;
	if ( v.bottom > on.bottom ) v.bottom = on.bottom;
	if ( v.right - v.left < DOC_LEAST_W || v.bottom - v.top < DOC_LEAST_H ) return;
	if ( wm_place_keep(&v, &p) < E_OK ) return;
	snprintf(s, (size_t)max, ",\"window\":{\"pos\":{\"x\":%d,\"y\":%d},\"width\":%d,\"height\":%d",
		 (INT)p.r.left, (INT)p.r.top, (INT)( p.r.right - p.r.left ), (INT)( p.r.bottom - p.r.top ));
	if ( p.screen != 0 ) {
		snprintf(s + strlen(s), (size_t)max - strlen(s), ",\"screen\":\"%08x\"", (UINT)p.screen);
	}
	strncat(s, "}", (size_t)max - strlen(s) - 1);
}

/* A document of the text editor holding xml, made for the window and not to be edited */
LOCAL ER doc_make( CONST char *name, CONST char *xml, TS_UUID *p_u )
{
	T_OBCRE	c;
	char	json[560], win[140];
	INT	recno = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	doc_window(win, (INT)sizeof(win));
	snprintf(json, sizeof(json),
		 "{\"name\":\"%s\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
		 "\"editable\":false,\"deletable\":true,\"readable\":true,"
		 "\"applist\":{\"basic-text-editor\":{\"name\":\"基本文章編集\",\"defaultOpen\":true}}%s}", name, win);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	er = ob_cre_obj(&c, p_u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(p_u, OB_OP_R | OB_OP_W | OB_O_EXCL);	/* a new object filled: not read half made */
	if ( k <= 0 ) {
		(void)ob_del_obj(p_u);
		return (ER)k;
	}
	er = ob_apd_rec(k, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(k, recno, 0, xml, (SZ)strlen(xml), &asz);
	ob_cls_obj(k);
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/* Text put in a document: what XML takes as it is */
LOCAL void xml_put( char *b, INT max, CONST char *s )
{
	INT	k = (INT)strlen(b);

	for ( ; *s != 0 && k < max - 6; s++ ) {
		CONST char *e = ( *s == '<' ) ? "&lt;" : ( *s == '>' ) ? "&gt;" : ( *s == '&' ) ? "&amp;"
				: ( *s == '"' ) ? "&quot;" : NULL;

		if ( e != NULL ) {
			while ( *e != 0 ) b[k++] = *e++;
		} else {
			b[k++] = *s;
		}
	}
	b[k] = 0;
}

LOCAL void doc_close( BOOL *on, TS_UUID *u )
{
	T_DTANS	an;

	if ( !*on ) return;
	(void)desk_req(DT_RQ_CLOSE, u, -1, 0, NULL, &an);
	(void)ob_del_obj(u);
	*on = FALSE;
}

LOCAL CONST char *CONST sample_text[] = {
	"あいうえお　アイウエオ　漢字かな交じり文",
	"ABCDEFGHIJKLM abcdefghijklm 0123456789",
	"「、。」！？（）・ー〜　永遠の東京",
};
LOCAL CONST INT	sample_size[] = { 12, 18, 24, 36 };

/* 見本: the face's letters at four sizes, in a window of the text editor */
LOCAL void sample_show( BOOL on )
{
	static char	xml[4096];
	T_DTANS		an;
	char		*face, name[96], s[96];
	INT		i, j;
	ER		er;

	if ( !on ) {
		doc_close(&fsw.sample, &fsw.sample_obj);
		DLOG(APP, (CONST UB *)"sysenv: sample off\n");
		return;
	}
	if ( fsw.sample ) return;
	er = desk_req(DT_RQ_FONT_TRY, &fsw.obj, fsw.cur, 0, NULL, &an);
	if ( er < E_OK ) {
		tell("書体の見本を表示できません。");
		ui_set_value(&fsw.w, FS_SAMPLE, 0);
		return;
	}
	fsw.tried[fsw.cur] = TRUE;
	face = strdup(DESK_TEXT);		/* whole: the requests after this one answer into the same place */
	if ( face == NULL ) {
		tell("書体の見本を表示できません。");
		ui_set_value(&fsw.w, FS_SAMPLE, 0);
		return;
	}
	snprintf(name, sizeof(name), "見本：%s", fsw.f[fsw.cur].name);
	snprintf(xml, sizeof(xml), "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"");
	xml_put(xml, sizeof(xml), name);
	strncat(xml, "\">\n<document>\n", sizeof(xml) - strlen(xml) - 1);
	for ( j = 0; j < 4; j++ ) {
		for ( i = 0; i < 3; i++ ) {
			snprintf(s, sizeof(s), "<p><font size=\"%d\"/><font face=\"", sample_size[j]);
			strncat(xml, s, sizeof(xml) - strlen(xml) - 1);
			xml_put(xml, sizeof(xml), face);
			strncat(xml, "\"/>", sizeof(xml) - strlen(xml) - 1);
			xml_put(xml, sizeof(xml), sample_text[i]);
			strncat(xml, "</p>\n", sizeof(xml) - strlen(xml) - 1);
		}
	}
	strncat(xml, "</document>\n</tad>\n", sizeof(xml) - strlen(xml) - 1);
	if ( doc_make(name, xml, &fsw.sample_obj) < E_OK
	  || desk_req(DT_RQ_OPEN, &fsw.sample_obj, -1, 0, NULL, &an) < E_OK ) {
		tell("書体の見本を表示できません。");
		ui_set_value(&fsw.w, FS_SAMPLE, 0);
		free(face);
		return;
	}
	fsw.sample = TRUE;
	snprintf(s, sizeof(s), "sysenv: sample on %s\n", face);
	DLOG(APP, (CONST UB *)s);
	free(face);
}

/* 注釈: what the face's file says of itself, in a window of the text editor */
LOCAL void note_show( BOOL on )
{
	static CONST struct {
		UW		id;
		CONST char	*label;
	} what[] = {
		{ 4, "名前" }, { 1, "ファミリ" }, { 2, "スタイル" }, { 5, "バージョン" },
		{ 0, "著作権" }, { 7, "商標" }, { 8, "製作者" }, { 9, "デザイナー" },
		{ 10, "説明" }, { 11, "製作者のURL" }, { 13, "ライセンス" }, { 14, "ライセンスのURL" },
	};
	static char	xml[16384], v[2048];
	T_DTANS		an;
	char		name[96];
	SFNT		sf;
	UB		*t = NULL;
	UW		len = 0;
	INT		i, lines = 0;

	if ( !on ) {
		doc_close(&fsw.note, &fsw.note_obj);
		DLOG(APP, (CONST UB *)"sysenv: note off\n");
		return;
	}
	if ( fsw.note ) return;
	if ( sf_open(&fsw.obj, fsw.cur, &sf) >= E_OK ) {
		t = sf_table(&sf, TAG('n', 'a', 'm', 'e'), 256 * 1024, &len);
		sf_close(&sf);
	}
	snprintf(name, sizeof(name), "注釈：%s", fsw.f[fsw.cur].name);
	snprintf(xml, sizeof(xml), "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"");
	xml_put(xml, sizeof(xml), name);
	strncat(xml, "\">\n<document>\n", sizeof(xml) - strlen(xml) - 1);
	for ( i = 0; t != NULL && i < (INT)( sizeof(what) / sizeof(what[0]) ); i++ ) {
		sf_name(t, len, what[i].id, TRUE, v, sizeof(v));
		if ( v[0] == 0 ) continue;
		strncat(xml, "<p>", sizeof(xml) - strlen(xml) - 1);
		xml_put(xml, sizeof(xml), what[i].label);
		strncat(xml, "：", sizeof(xml) - strlen(xml) - 1);
		xml_put(xml, sizeof(xml), v);
		strncat(xml, "</p>\n", sizeof(xml) - strlen(xml) - 1);
		lines++;
	}
	if ( t != NULL ) free(t);
	if ( lines == 0 ) strncat(xml, "<p>注釈はありません。</p>\n", sizeof(xml) - strlen(xml) - 1);
	strncat(xml, "</document>\n</tad>\n", sizeof(xml) - strlen(xml) - 1);
	if ( doc_make(name, xml, &fsw.note_obj) < E_OK
	  || desk_req(DT_RQ_OPEN, &fsw.note_obj, -1, 0, NULL, &an) < E_OK ) {
		tell("書体の注釈を表示できません。");
		ui_set_value(&fsw.w, FS_NOTE, 0);
		return;
	}
	fsw.note = TRUE;
	{
		char	s[64];

		snprintf(s, sizeof(s), "sysenv: note on %d\n", lines);
		DLOG(APP, (CONST UB *)s);
	}
}

/* ---- opened and closed */

/*
 * The window for a face object: reg for a file dropped, else for the
 * face 'cur' of an object of the box. FALSE when the object is not a
 * font file.
 */
LOCAL BOOL fset_open( CONST TS_UUID *u, INT cur, BOOL reg )
{
	FSET		*said;
	INT		*idx, ns, k, i, nf;
	SFNT		sf;
	SFINFO		si;
	CONST char	**lp;
	char		(*line)[FNAME_MAX + 8];
	char		s[160];

	if ( sf_open(u, 0, &sf) < E_OK ) return FALSE;
	fsw_free();
	memset(&fsw, 0, sizeof(fsw));
	fsw.obj = *u;
	fsw.reg = reg;
	fsw.size = sf.size;
	/* every face the file has (a collection may have many) */
	nf = ( sf.nface > 0 ) ? sf.nface : 1;
	sf_close(&sf);
	fsw.f = (FSET *)calloc((size_t)nf, sizeof(FSET));
	fsw.was = (FSET *)calloc((size_t)nf, sizeof(FSET));
	fsw.full = calloc((size_t)nf, sizeof(*fsw.full));
	fsw.lo = (UW *)calloc((size_t)nf, sizeof(UW));
	fsw.hi = (UW *)calloc((size_t)nf, sizeof(UW));
	fsw.count = (UW *)calloc((size_t)nf, sizeof(UW));
	fsw.tried = (BOOL *)calloc((size_t)nf, sizeof(BOOL));
	line = calloc((size_t)nf, sizeof(*line));
	lp = (CONST char **)calloc((size_t)nf, sizeof(char *));
	ns = faces_all(u, &said, &idx);
	if ( fsw.f == NULL || fsw.was == NULL || fsw.full == NULL || fsw.lo == NULL || fsw.hi == NULL
	  || fsw.count == NULL || fsw.tried == NULL || line == NULL || lp == NULL ) {
		fsw_free();
		free(line);
		free((void *)lp);
		free(said);
		free(idx);
		tell("フォント設定のウインドウを開けません。");
		return TRUE;
	}
	fsw.nface = ( sf.nface > 0 ) ? sf.nface : 0;
	for ( k = 0; k < fsw.nface; k++ ) {
		FSET	*sd = NULL;

		memset(&si, 0, sizeof(si));
		if ( sf_open(u, k, &sf) >= E_OK ) {
			sf_info(&sf, &si);
			sf_close(&sf);
		}
		for ( i = 0; i < ns; i++ ) {
			if ( idx[i] == k ) sd = &said[i];
		}
		fset_of(&si, sd, &fsw.f[k]);
		fsw.was[k] = fsw.f[k];
		snprintf(fsw.full[k], FNAME_MAX, "%s", si.full);
		fsw.lo[k] = si.lo;
		fsw.hi[k] = si.hi;
		fsw.count[k] = si.count;
		snprintf(line[k], sizeof(line[k]), "%d：%s", k + 1, si.full);
		lp[k] = line[k];
	}
	free(said);
	free(idx);
	fsw.cur = ( cur >= 0 && cur < fsw.nface ) ? cur : 0;
	ui_icon(SYSDEF_PROG_SYSENV);
	if ( ui_open_on(&fsw.w, &ui, SYSDEF_BOX_SYSENV, PN_FONTSET, wm_new_x(200), wm_new_y(110)) < E_OK ) {
		free(line);
		free((void *)lp);
		tell("フォント設定のウインドウを開けません。");
		return TRUE;
	}
	fsw.open = TRUE;
	ask_win = &fsw.w.win;
	ui_names(&fsw.w, FS_FACES, lp, fsw.nface);
	free(line);
	free((void *)lp);
	ui_set_value(&fsw.w, FS_FACES, fsw.cur + 1);
	ui_off(&fsw.w, FS_HEX, TRUE);
	fs_show();
	snprintf(s, sizeof(s), "sysenv: fontset open %s faces %d %s range %u\n", fsw.f[fsw.cur].name,
		 fsw.nface, reg ? "register" : "registered", (UINT)fsw.count[fsw.cur]);
	DLOG(APP, (CONST UB *)s);
	return TRUE;
}

EXPORT void fset_close( void )
{
	T_DTANS	an;
	INT	k;

	if ( !fsw.open ) return;
	doc_close(&fsw.sample, &fsw.sample_obj);
	doc_close(&fsw.note, &fsw.note_obj);
	for ( k = 0; k < fsw.nface; k++ ) {
		if ( fsw.tried[k] ) (void)desk_req(DT_RQ_FONT_TRY, &fsw.obj, k, DT_F_FONT_DONE, NULL, &an);
	}
	ui_close(&fsw.w);
	fsw.open = FALSE;
	ask_win = NULL;
	DLOG(APP, (CONST UB *)"sysenv: fontset closed\n");
}

/* Whether a face of the box is of the same family and look as f (the 更新 a registration may be) */
LOCAL BOOL same_there( CONST FSET *f )
{
	INT	i;

	for ( i = 0; i < nfrow; i++ ) {
		if ( strcmp(frow[i].s.family, f->family) == 0
		  && ( frow[i].s.attr & FA_LOOK ) == ( f->attr & FA_LOOK ) ) return TRUE;
	}
	return FALSE;
}

/* The face object registered, its faces set as the window has them; update: the same replaced */
LOCAL ER fs_register( BOOL update )
{
	T_DTANS	an;
	TS_UUID	nu;
	char	j[FSET_JSON_MAX];
	INT	k;
	ER	er;

	fset_json(&fsw.f[0], j, sizeof(j));
	er = desk_req(DT_RQ_FONT_REG, &fsw.obj, 0, update ? DT_F_FONT_UPDATE : 0, j, &an);
	nu = an.into;
	for ( k = 1; er >= E_OK && k < fsw.nface; k++ ) {
		fset_json(&fsw.f[k], j, sizeof(j));
		er = desk_req(DT_RQ_FONT_SET, &nu, k, 0, j, &an);
	}
	return er;
}

/* The faces whose settings changed, set */
LOCAL ER fs_update( void )
{
	T_DTANS	an;
	char	j[FSET_JSON_MAX];
	INT	k;
	ER	er = E_OK;

	for ( k = 0; er >= E_OK && k < fsw.nface; k++ ) {
		if ( memcmp(&fsw.f[k], &fsw.was[k], sizeof(FSET)) == 0 ) continue;
		fset_json(&fsw.f[k], j, sizeof(j));
		er = desk_req(DT_RQ_FONT_SET, &fsw.obj, k, 0, j, &an);
	}
	return er;
}

/*
 * 閉じる: what is to become of the settings asked. A file dropped is
 * registered (登録して終了), registered in place of the face of the same
 * family and look (更新して終了), or not; a face of the box changed is
 * set as it now is (更新して終了), or not. 取消 leaves the window open.
 */
LOCAL void fs_end( void )
{
	CONST char *l[2];
	char	l1[128], l2[128], s[160];
	BOOL	changed = FALSE;
	INT	k, a;
	ER	er = E_OK;
	CONST char *how = "none";

	fs_take();
	if ( ui_value(&fsw.w, FS_UNIFY) != 0 ) {
		for ( k = 0; k < fsw.nface; k++ ) fsw.f[k].cls = fsw.f[fsw.cur].cls;
	}
	for ( k = 0; k < fsw.nface; k++ ) {
		if ( memcmp(&fsw.f[k], &fsw.was[k], sizeof(FSET)) != 0 ) changed = TRUE;
	}
	snprintf(l1, sizeof(l1), "〈%s〉", fsw.f[fsw.cur].name);
	l[0] = l1;
	l[1] = l2;
	if ( fsw.reg ) {
		BOOL	same = same_there(&fsw.f[0]);

		snprintf(l2, sizeof(l2), same ? "同じファミリと属性の書体が登録されています。登録しますか？"
					     : "この書体を登録しますか？");
		a = ui_ask(&fsw.w, same ? PN_FONT_END_SAME : PN_FONT_END_NEW, l, 2);
		if ( a == B_FONT_REG_END ) {
			er = fs_register(FALSE);
			how = "register";
		} else if ( a == B_FONT_UPD_END ) {
			er = fs_register(TRUE);
			how = "update";
		} else if ( a != B_FONT_NOT_END ) {
			return;
		}
	} else if ( changed ) {
		snprintf(l2, sizeof(l2), "設定を変更しました。更新しますか？");
		a = ui_ask(&fsw.w, PN_FONT_END_UPD, l, 2);
		if ( a == B_FONT_UPD_END ) {
			er = fs_update();
			how = "update";
		} else if ( a != B_FONT_NOT_END ) {
			return;
		}
	}
	snprintf(s, sizeof(s), "sysenv: fontset end %s %s (%d)\n", how, fsw.f[fsw.cur].family, (INT)er);
	if ( er != E_ABORT ) {
		fset_close();
		fill_fonts();
	}
	DLOG(APP, (CONST UB *)s);		/* told once the list shows it */
	if ( er == E_OACV ) {
		tell("書体を登録する権限がありません。");
	} else if ( er < E_OK && er != E_ABORT ) {
		tell("書体を登録できませんでした。");
	}
	/* the administrator's password not given: the window stays open */
}

/* ---- ファミリ: the family and the base, in a panel of their own */

LOCAL void fd_class_show( UI *q, INT num, UINT cls )
{
	char	h[8];

	snprintf(h, sizeof(h), "%04X", cls & 0xFFFFU);
	ui_set_text(q, num, h);
}

/* Whether a family is one a face of another object of the box has: it has its base already */
LOCAL BOOL fam_taken( CONST char *nm )
{
	INT	k;

	for ( k = 0; k < nfrow; k++ ) {
		if ( strcmp(frow[k].s.family, nm) == 0 && !ts_uuid_same(&frow[k].obj, &fsw.obj) ) return TRUE;
	}
	return FALSE;
}

/* The base's parts, off for a family there is already */
LOCAL void fd_base_off( UI *q )
{
	char	t[FNAME_MAX];
	BOOL	have;

	(void)ui_text(q, FD_NAME, t, sizeof(t));
	have = fam_taken(t);
	ui_off(q, FD_BNAME, have);
	ui_off(q, FD_BCLASS, have);
	ui_off(q, FD_BLIST, have);
}

LOCAL void fs_family( void )
{
	UI	q;
	T_OBNTM	m;
	INT	ev, num, k;
	BOOL	done = FALSE, set = FALSE;
	FSET	*f = &fsw.f[fsw.cur];
	char	t[FNAME_MAX];

	if ( ui_dlg_open(&fsw.w, PN_FONT_FAMILY, &q) < E_OK ) return;
	ui_set_text(&q, FD_NAME, f->family);
	fd_class_show(&q, FD_CLASS, f->cls);
	fam_show(&q, FD_LIST, f->family);
	ui_set_text(&q, FD_BNAME, f->base);
	fd_class_show(&q, FD_BCLASS, 0);
	for ( k = 0; k < fsw.nfam; k++ ) {
		if ( strcmp(fsw.fam[k], f->base) == 0 ) fd_class_show(&q, FD_BCLASS, fsw.fam_cls[k]);
	}
	fam_show(&q, FD_BLIST, f->base);
	fd_base_off(&q);
	DLOG(APP, (CONST UB *)"sysenv: family panel\n");
	while ( !done ) {
		if ( ui_wait(&fsw.w, &m, TMO_FEVR) < E_OK ) break;
		ev = ui_dlg_take(&q, &m, &num);
		if ( ev == UI_EV_CLOSE ) {
			done = TRUE;
		} else if ( ev == UI_EV_BUTTON ) {
			done = TRUE;
			set = ( num == FD_SET );
		} else if ( ev == UI_EV_CHANGE && ( num == FD_LIST || num == FD_BLIST ) ) {
			k = ui_value(&q, num) - 1;
			if ( k >= 0 && k < fsw.nfam ) {
				ui_set_text(&q, ( num == FD_LIST ) ? FD_NAME : FD_BNAME, fsw.fam[k]);
				fd_class_show(&q, ( num == FD_LIST ) ? FD_CLASS : FD_BCLASS, fsw.fam_cls[k]);
			}
		}
		if ( !done && ev == UI_EV_CHANGE ) {
			fd_base_off(&q);	/* a family there is already has its base: none is given here */
		}
	}
	if ( set ) {
		UINT	c;

		(void)ui_text(&q, FD_NAME, t, sizeof(t));
		if ( t[0] != 0 ) snprintf(f->family, sizeof(f->family), "%s", t);
		(void)ui_text(&q, FD_CLASS, t, sizeof(t));
		c = hex4(t);
		if ( c <= 0xFFFFU ) f->cls = c;
		if ( fam_taken(f->family) ) {
			f->base[0] = 0;
		} else {
			(void)ui_text(&q, FD_BNAME, t, sizeof(t));
			snprintf(f->base, sizeof(f->base), "%s", ( strcmp(t, f->family) == 0 ) ? "" : t);
		}
		{
			char	s[FNAME_MAX * 2 + 48];

			snprintf(s, sizeof(s), "sysenv: family %s %04X base %s\n", f->family, f->cls & 0xFFFFU,
				 ( f->base[0] != 0 ) ? f->base : "-");
			DLOG(APP, (CONST UB *)s);
		}
	}
	ui_dlg_close(&q);
	fs_show();
}

/* ---- what is done in the window */

LOCAL void fs_menu( CONST T_OBNTM *m )
{
	TS_UUID	def, vw;
	T_MNSEL	sel;
	ID	mid;
	BOOL	chosen;

	if ( ui_uuid(SYSDEF_MENU_FONTSET, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) return;
	if ( ui_uuid(SYSDEF_MENU_FONTSET_VIEW, &vw) >= E_OK ) {
		(void)mn_chg_atr(mid, &vw, "sample", fsw.sample ? MN_TICK : 0);
		(void)mn_chg_atr(mid, &vw, "note", fsw.note ? MN_TICK : 0);
	}
	chosen = (BOOL)( mn_pop_men(mid, fsw.w.kw, m->x, m->y, m->when, &sel) >= E_OK );
	(void)mn_del_men(mid);
	if ( !chosen ) return;
	if ( is_code(&sel, "close") ) {
		fs_end();
	} else if ( is_code(&sel, "sample") ) {
		sample_show(!fsw.sample);
		ui_set_value(&fsw.w, FS_SAMPLE, fsw.sample);
	} else if ( is_code(&sel, "note") ) {
		note_show(!fsw.note);
		ui_set_value(&fsw.w, FS_NOTE, fsw.note);
	}
}

EXPORT void fs_event( CONST T_OBNTM *m )
{
	INT	id, k;

	switch ( ui_event(&fsw.w, m, &id) ) {
	case UI_EV_CLOSE:
		fs_end();
		break;
	case UI_EV_MENU:
		fs_menu(m);
		break;
	case UI_EV_KEY:
		if ( ( m->mods & ( 0x01 | 0x10 ) ) != 0 ) {
			UB	c = wm_key_char(m->code, m->mods);

			if ( c == 'e' || c == 'E' ) fs_end();
		}
		break;
	case UI_EV_BUTTON:
		if ( id == FS_FAMDET ) fs_family();
		break;
	case UI_EV_CHANGE:
		switch ( id ) {
		case FS_FACES:
			k = ui_value(&fsw.w, FS_FACES) - 1;
			if ( k >= 0 && k < fsw.nface && k != fsw.cur ) {
				char	s[FNAME_MAX + 40];

				fs_take();
				fsw.cur = k;
				fs_show();
				snprintf(s, sizeof(s), "sysenv: fontset face %d %s\n", k + 1, fsw.f[k].name);
				DLOG(APP, (CONST UB *)s);
			}
			break;
		case FS_SAMPLE:
			sample_show(ui_value(&fsw.w, FS_SAMPLE) != 0);
			break;
		case FS_NOTE:
			note_show(ui_value(&fsw.w, FS_NOTE) != 0);
			break;
		case FS_NAME:
		case FS_USE:
			fs_take();
			break;
		case FS_BOLD:
		case FS_ITALIC:
		case FS_BAG:
		case FS_SHADOW:
		case FS_HEX:
			fs_attr_take(id);
			break;
		case FS_DETAIL:
			ui_off(&fsw.w, FS_HEX, ui_value(&fsw.w, FS_DETAIL) == 0);
			break;
		case FS_FAMS:
			k = ui_value(&fsw.w, FS_FAMS) - 1;
			if ( k >= 0 && k < fsw.nfam ) {
				char	s[FNAME_MAX + 40];

				memcpy(fsw.f[fsw.cur].family, fsw.fam[k], FNAME_MAX);
				fsw.f[fsw.cur].cls = fsw.fam_cls[k];
				snprintf(s, sizeof(s), "sysenv: fontset family %s %04X\n", fsw.f[fsw.cur].family,
					 fsw.f[fsw.cur].cls & 0xFFFFU);
				DLOG(APP, (CONST UB *)s);
			}
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
}

/* 詳細情報: the face chosen, in フォント設定 */
EXPORT void font_detail( void )
{
	INT	k = font_pick("書体を選んでください。");

	if ( k < 0 ) return;
	if ( fsw.open ) {
		tell("フォント設定のウインドウを閉じてから操作してください。");
		return;
	}
	(void)fset_open(&frow[k].obj, frow[k].index, FALSE);
}

/* Whether an object is one the box links to */
EXPORT BOOL in_box( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nfrow; i++ ) {
		if ( ts_uuid_same(&frow[i].obj, u) ) return TRUE;
	}
	return FALSE;
}

/*
 * A link dropped on 〈書体〉: a face saved (an object with its settings)
 * is registered, or registered in place of the same, as the panel asks;
 * a font file is opened in フォント設定 to be set and registered.
 */
EXPORT void font_drop( CONST T_OBDROP *d )
{
	CONST char *l[2];
	char	l1[128], l2[128], s[128];
	SFNT	sf;
	SFINFO	si;
	T_DTANS	an;
	INT	i, a;
	ER	er;

	for ( i = 0; i < d->n; i++ ) {
		CONST TS_UUID *u = &d->v[i].target;
		FSET	f;

		if ( sf_open(u, 0, &sf) < E_OK ) {
			tell("書体の実身ではありません。");
			continue;
		}
		sf_info(&sf, &si);
		sf_close(&sf);
		if ( in_box(u) ) {
			tell("この書体はすでに登録されています。");
			continue;
		}
		if ( !has_settings(u) ) {
			DLOG(APP, (CONST UB *)"sysenv: font drop file\n");
			if ( fsw.open ) {
				tell("フォント設定のウインドウを閉じてから操作してください。");
				return;
			}
			(void)fset_open(u, 0, TRUE);
			return;
		}
		{
			FSET	said[1];
			INT	idx[1];

			(void)faces_said(u, said, idx, 1);
			fset_of(&si, said, &f);
		}
		DLOG(APP, (CONST UB *)"sysenv: font drop saved\n");
		snprintf(l1, sizeof(l1), "〈%s〉を登録します。", f.name);
		snprintf(l2, sizeof(l2), same_there(&f) ? "同じファミリと属性の書体があるときは、更新できます。"
						      : "登録すると、すぐに使えます。");
		l[0] = l1;
		l[1] = l2;
		a = ui_ask(&ui, same_there(&f) ? PN_FONT_REG_SAME : PN_FONT_REG, l, 2);
		if ( a != B_FONT_REG && a != B_FONT_UPD ) continue;
		er = desk_req(DT_RQ_FONT_REG, u, 0, ( a == B_FONT_UPD ) ? DT_F_FONT_UPDATE : 0, NULL, &an);
		snprintf(s, sizeof(s), "sysenv: font register %s %s (%d)\n", f.name,
			 ( a == B_FONT_UPD ) ? "update" : "new", (INT)er);
		fill_fonts();
		DLOG(APP, (CONST UB *)s);	/* told once the list shows it */
		if ( er == E_OACV ) {
			tell("書体を登録する権限がありません。");
		} else if ( er < E_OK && er != E_ABORT ) {
			tell("書体を登録できませんでした。");
		}
	}
}
