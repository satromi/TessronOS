/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obmeta.c
 *	The metadata of an object read and changed (design 11.3, 18.5): its
 *	name, paper, relationship, programs and icon, the programs a link
 *	carries, and JSON strings read and written
 *
 *	All of it is on the disk, and nothing read is kept here. What is
 *	kept in memory elsewhere of an object that is changed here is
 *	brought up to date by whoever registered for it (T_OBCHG, obj.h).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/obrec.h>
#include <ts/ob.h>
#include <ts/tad.h>
#include <ts/tadlnk.h>
#include <ts/uuid.h>
#include <ts/bytes.h>
#include <ts/sysdef.h>
#include "obj.h"
#include <ts/dlog.h>

/* The metadata of an object changed: its name, paper, relationship, programs or icon */
LOCAL void chg_meta( CONST TS_UUID *id )
{
	CONST T_OBCHG	*c = knl_obchg();

	if ( c != NULL ) {
		c->meta(id);
	}
}

/*
 * Whether the text at p is that key, quote and all. The metadata is
 * read by hand rather than parsed, so the match is written out: a key
 * is its letters followed by the quote that ends it, which is what
 * keeps "background" from matching "backgroundColor".
 */
EXPORT BOOL knl_obj_json_is( CONST UB *p, INT left, CONST char *key )
{
	INT	i;

	for ( i = 0; key[i] != 0; i++ ) {
		if ( i >= left || p[i] != (UB)key[i] ) {
			return FALSE;
		}
	}

	return (BOOL)( i < left && p[i] == '"' );
}

/*
 * Where a key's value starts, looking between 'from' and 'to' only, or
 * -1. A key is its name in quotes followed by a colon; the name in
 * quotes as a value is not a key.
 */
EXPORT INT knl_obj_json_key( CONST UB *b, INT from, INT to, CONST char *key )
{
	INT	i, j;

	for ( i = from; i + 2 < to; i++ ) {
		if ( b[i] != '"' || !knl_obj_json_is(b + i + 1, to - i - 1, key) ) {
			continue;
		}
		for ( j = i + 1; j < to && b[j] != '"'; j++ ) {
			;
		}
		for ( j++; j < to && ( b[j] == ' ' || b[j] == '\t' ); j++ ) {
			;
		}
		if ( j >= to || b[j] != ':' ) {
			continue;
		}
		for ( j++; j < to && ( b[j] == ' ' || b[j] == '\t'
				    || b[j] == '\r' || b[j] == '\n' ); j++ ) {
			;
		}
		return ( j < to ) ? j : -1;
	}

	return -1;
}

/* Where the object or list starting at 'at' ends, just past its bracket */
EXPORT INT knl_obj_json_close( CONST UB *b, INT at, INT to )
{
	INT	depth = 0, i;
	BOOL	in_str = FALSE;

	for ( i = at; i < to; i++ ) {
		if ( in_str ) {
			if ( b[i] == '"' && b[i - 1] != 0x5C ) {
				in_str = FALSE;
			}
			continue;
		}
		if ( b[i] == '"' ) {
			in_str = TRUE;
		} else if ( b[i] == '{' || b[i] == '[' ) {
			depth++;
		} else if ( b[i] == '}' || b[i] == ']' ) {
			if ( --depth == 0 ) {
				return i + 1;
			}
		}
	}

	return to;
}

/* A number, whole part only; FALSE when there is none there */
EXPORT BOOL knl_obj_json_int( CONST UB *b, INT at, INT to, INT *p_v )
{
	INT	v = 0;
	BOOL	neg = FALSE, any = FALSE;

	if ( at < to && b[at] == '-' ) {
		neg = TRUE;
		at++;
	}
	while ( at < to && b[at] >= '0' && b[at] <= '9' ) {
		v = v * 10 + ( b[at] - '0' );
		at++;
		any = TRUE;
	}
	if ( any ) {
		*p_v = neg ? -v : v;
	}

	return any;
}

/*
 * Where the value of one key of the window object stands, or -1: of the
 * object in it named sub ("pos", "panelpos"), or of its own when sub is NULL
 */
EXPORT INT knl_obj_json_win( CONST UB *b, INT size, CONST char *key, CONST char *sub,
		   INT *p_end )
{
	INT	w, we, at, ae;

	w = knl_obj_json_key(b, 0, size, "window");
	if ( w < 0 || b[w] != '{' ) {
		return -1;
	}
	we = knl_obj_json_close(b, w, size);
	at = w + 1;
	ae = we;
	if ( sub != NULL ) {
		INT	p = knl_obj_json_key(b, w + 1, we, sub);

		if ( p < 0 || b[p] != '{' ) {
			return -1;
		}
		at = p + 1;
		ae = knl_obj_json_close(b, p, we);
	} else {
		/* the window's own, not the ones inside what it holds */
		INT	p = knl_obj_json_key(b, w + 1, we, "pos");

		if ( p >= 0 && b[p] == '{' ) {
			INT	pe = knl_obj_json_close(b, p, we);
			INT	k = knl_obj_json_key(b, w + 1, p, key);

			if ( k >= 0 ) {
				*p_end = p;
				return k;
			}
			at = pe;
		}
	}
	*p_end = ae;

	return knl_obj_json_key(b, at, ae, key);
}

/*
 * Whether the object opens with a program: its applist names that
 * program and marks it as the one to open with.
 */
EXPORT BOOL knl_obj_opens_with( CONST TS_UUID *id, CONST char *app )
{
	UB	*meta;
	SZ	size = 0;
	INT	a, ae, p, pe, d;
	BOOL	yes = FALSE;

	if ( id == NULL || app == NULL ) {
		return FALSE;
	}
	meta = knl_obj_meta(id, &size);
	if ( meta == NULL ) {
		return FALSE;
	}
	a = knl_obj_json_key(meta, 0, (INT)size, "applist");
	if ( a >= 0 && meta[a] == '{' ) {
		ae = knl_obj_json_close(meta, a, (INT)size);
		p = knl_obj_json_key(meta, a + 1, ae, app);
		if ( p >= 0 && meta[p] == '{' ) {
			pe = knl_obj_json_close(meta, p, ae);
			d = knl_obj_json_key(meta, p + 1, pe, "defaultOpen");
			yes = (BOOL)( d >= 0 && d + 4 <= pe && meta[d] == 't'
				   && meta[d + 1] == 'r' && meta[d + 2] == 'u'
				   && meta[d + 3] == 'e' );
		}
	}
	Kfree(meta);

	return yes;
}

/* ---------------------------------------------------------------- metadata */

/* How long the value at 'at' runs: a string with its quotes, a list or an
   object to its bracket, anything else to the comma or brace after it */
LOCAL INT json_extent( CONST UB *b, INT at, INT to )
{
	INT	j;

	if ( b[at] == '"' ) {
		for ( j = at + 1; j < to && b[j] != '"'; j++ ) {
			if ( b[j] == 0x5C ) {
				j++;
			}
		}
		return ( j < to ) ? j + 1 - at : to - at;
	}
	if ( b[at] == '[' || b[at] == '{' ) {
		return knl_obj_json_close(b, at, to) - at;
	}
	for ( j = at; j < to && b[j] != ',' && b[j] != '}' && b[j] != ']'
		     && b[j] != '\r' && b[j] != '\n'; j++ ) {
		;
	}
	while ( j > at && ( b[j - 1] == ' ' || b[j - 1] == '\t' ) ) {
		j--;
	}

	return j - at;
}

/* The bytes from 'at' for 'len' replaced by 'val' */
LOCAL BOOL meta_splice( UB **p_meta, SZ *p_size, INT at, INT len,
			CONST UB *val, SZ n )
{
	UB	*b = *p_meta, *nb;
	SZ	nsize = *p_size - (SZ)len + n;

	nb = (UB *)Kmalloc(nsize + 1);
	if ( nb == NULL ) {
		return FALSE;
	}
	knl_memcpy(nb, b, (SZ)at);
	knl_memcpy(nb + at, val, n);
	knl_memcpy(nb + at + (INT)n, b + at + len, *p_size - (SZ)( at + len ));
	nb[nsize] = 0;
	Kfree(b);
	*p_meta = nb;
	*p_size = nsize;

	return TRUE;
}

/*
 * A string written as JSON writes one (RFC 8259 7): the quote, the
 * backslash and the control letters escaped, the short forms where
 * there are some and \u00XX for the rest. What is not ASCII is left as
 * the UTF-8 it is.
 */
EXPORT SZ knl_obj_json_quote( UB *out, SZ max, CONST UB *s, SZ len )
{
	CONST char	*hex = "0123456789abcdef";
	SZ		i, n = 2;

	if ( s == NULL ) {
		len = 0;
	} else if ( len < 0 ) {
		for ( len = 0; s[len] != 0; len++ ) {
			;
		}
	}
	for ( i = 0; i < len; i++ ) {
		UB	c = s[i];

		if ( c == '"' || c == 0x5C || c == 0x08 || c == 0x09
		  || c == 0x0A || c == 0x0C || c == 0x0D ) {
			n += 2;
		} else if ( c < 0x20 ) {
			n += 6;
		} else {
			n += 1;
		}
	}
	if ( out == NULL || max < n ) {
		return n;
	}
	n = 0;
	out[n++] = '"';
	for ( i = 0; i < len; i++ ) {
		UB	c = s[i];
		UB	e = 0;

		switch ( c ) {
		case '"':	e = '"';	break;
		case 0x5C:	e = 0x5C;	break;
		case 0x08:	e = 'b';	break;
		case 0x09:	e = 't';	break;
		case 0x0A:	e = 'n';	break;
		case 0x0C:	e = 'f';	break;
		case 0x0D:	e = 'r';	break;
		default:	break;
		}
		if ( e != 0 ) {
			out[n++] = 0x5C;
			out[n++] = e;
		} else if ( c < 0x20 ) {
			out[n++] = 0x5C;
			out[n++] = 'u';
			out[n++] = '0';
			out[n++] = '0';
			out[n++] = (UB)hex[c >> 4];
			out[n++] = (UB)hex[c & 15];
		} else {
			out[n++] = c;
		}
	}
	out[n++] = '"';
	if ( max > n ) {
		out[n] = 0;
	}

	return n;
}

EXPORT UB *knl_obj_json_quote_dup( CONST UB *s, SZ len, SZ *p_n )
{
	SZ	n = knl_obj_json_quote(NULL, 0, s, len);
	UB	*out = (UB *)Kmalloc(n + 1);

	if ( p_n != NULL ) {
		*p_n = 0;
	}
	if ( out == NULL ) {
		return NULL;
	}
	(void)knl_obj_json_quote(out, n + 1, s, len);
	if ( p_n != NULL ) {
		*p_n = n;
	}
	return out;
}

/* Four hex digits at p (n bytes there); FALSE when they are not */
LOCAL BOOL json_hex4( CONST UB *p, SZ n, UW *p_v )
{
	UW	v = 0;
	INT	i;

	if ( n < 4 ) {
		return FALSE;
	}
	for ( i = 0; i < 4; i++ ) {
		UB	c = p[i];
		UW	d;

		if ( c >= '0' && c <= '9' )      d = (UW)( c - '0' );
		else if ( c >= 'a' && c <= 'f' ) d = (UW)( c - 'a' + 10 );
		else if ( c >= 'A' && c <= 'F' ) d = (UW)( c - 'A' + 10 );
		else                             return FALSE;
		v = ( v << 4 ) | d;
	}
	*p_v = v;
	return TRUE;
}

/*
 * A JSON string read back. What it decodes to is never longer than how
 * it is written (an escape of six bytes is at most three of UTF-8, a
 * pair of twelve four), so the memory is taken once, as long as the
 * string as written.
 */
EXPORT UB *knl_obj_json_unquote( CONST UB *b, SZ at, SZ to, SZ *p_len )
{
	SZ	i, end, n = 0;
	UB	*out;

	if ( p_len != NULL ) {
		*p_len = 0;
	}
	if ( b == NULL || at < 0 || at >= to || b[at] != '"' ) {
		return NULL;
	}
	for ( end = at + 1; end < to && b[end] != '"'; end++ ) {
		if ( b[end] == 0x5C ) {
			end++;
		}
	}
	if ( end > to ) {
		end = to;
	}
	out = (UB *)Kmalloc(end - at);
	if ( out == NULL ) {
		return NULL;
	}
	for ( i = at + 1; i < end; i++ ) {
		UW	u, lo;

		if ( b[i] != 0x5C ) {
			out[n++] = b[i];
			continue;
		}
		if ( ++i >= end ) {
			break;
		}
		switch ( b[i] ) {
		case 'b':	out[n++] = 0x08;	continue;
		case 't':	out[n++] = 0x09;	continue;
		case 'n':	out[n++] = 0x0A;	continue;
		case 'f':	out[n++] = 0x0C;	continue;
		case 'r':	out[n++] = 0x0D;	continue;
		case 'u':	break;
		default:	out[n++] = b[i];	continue;	/* '"', '\', '/' */
		}
		if ( !json_hex4(b + i + 1, end - i - 1, &u) ) {
			out[n++] = 0x5C;
			out[n++] = 'u';
			continue;
		}
		i += 4;
		if ( u >= 0xD800 && u <= 0xDBFF && i + 2 < end
		  && b[i + 1] == 0x5C && b[i + 2] == 'u'
		  && json_hex4(b + i + 3, end - i - 3, &lo)
		  && lo >= 0xDC00 && lo <= 0xDFFF ) {
			u = 0x10000 + ( ( u - 0xD800 ) << 10 ) + ( lo - 0xDC00 );
			i += 6;
		} else if ( ( u >= 0xD800 && u <= 0xDFFF ) || u == 0 ) {
			u = 0xFFFD;	/* not a letter a 0 ended UTF-8 string can hold */
		}
		n += ts_utf8_put(out + n, u);
	}
	out[n] = 0;
	if ( p_len != NULL ) {
		*p_len = n;
	}
	return out;
}

/* A string quoted into out, or nothing when it does not fit; answers what was put */
LOCAL SZ meta_quote( UB *out, SZ max, CONST UB *s )
{
	SZ	n = knl_obj_json_quote(out, max, s, -1);

	return ( n <= max ) ? n : 0;
}

#define meta_write	knl_obj_meta_put
#define meta_read	knl_obj_meta

LOCAL ER rename_locked( CONST TS_UUID *id, CONST UB *name, BOOL sys );

/*
 * A native volume's label is the name of its top object (design 7.6);
 * the superblock keeps a copy, cut to its 64 bytes, for older systems
 * and the tools that boot. When the object renamed is a volume's top,
 * that copy is written again and the name the volume is known by
 * follows (knl_obfile_label_sync; nothing for any other object). Done
 * outside the object's lock, since it takes the volume's own.
 */
LOCAL void label_follow( CONST TS_UUID *id )
{
	ER	er = knl_obfile_label_sync(id);

	if ( er < E_OK && er != E_NOEXS ) {
		DLOG(OB, (UB *)"om: the volume's label was not written again (%d)\n", er);
	}
}

/*
 * From any task (the file system's rename too): all of it under the
 * object's lock (knl_obj_lock), so that the metadata read and written
 * back here and that a file's closing or chmod reads and writes back
 * (xf.c) never write over each other, and a saving of the record
 * (om_store_save) comes before the whole of it or after
 */
EXPORT ER knl_obj_rename( CONST TS_UUID *id, CONST UB *name )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er < E_OK ) {
		return er;
	}
	er = rename_locked(id, name, FALSE);
	knl_obj_unlock(id);
	if ( er >= E_OK ) {
		label_follow(id);
	}
	return er;
}

/*
 * knl_obj_rename with the system's right, for a name taken out of a box
 * or moved within one by the POSIX layer (objfs): the right asked is the
 * box's, as Linux asks a directory's, not the object's own. The record's
 * own copy of the name (its <tad> element) is changed only when the
 * record may be written: a read-only object's contents stay as they are.
 */
EXPORT ER knl_obj_rename_sys( CONST TS_UUID *id, CONST UB *name )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er < E_OK ) {
		return er;
	}
	er = rename_locked(id, name, TRUE);
	knl_obj_unlock(id);
	if ( er >= E_OK ) {
		label_follow(id);
	}
	return er;
}

/*
 * The record's own name for itself, the filename of the <tad> element of
 * record 0, changed on the disk: 1 when the record was written, 0 when
 * it has none to change
 */
LOCAL INT rename_record( CONST TS_UUID *id, CONST UB *name )
{
	UB		*xml;
	SZ		size = 0;
	T_TAD		*doc = NULL;
	T_TADNODE	*root;
	INT		r = 0;
	ER		er;

	xml = knl_obj_record(id, 0, &size);
	if ( xml == NULL ) {
		return 0;
	}
	er = tad_parse(xml, size, NULL, &doc);
	if ( er < E_OK || doc == NULL ) {
		DLOG(OB, (UB *)"om: record 0 of %d bytes not parsed for a new name (%d)\n", (INT)size, (INT)er);
		Kfree(xml);
		return 0;
	}
	root = tad_root(doc);
	if ( root != NULL && tad_set_attr(doc, root, "filename", name) >= E_OK ) {
		er = knl_obj_doc_put(id, 0, doc);
		r = ( er < E_OK ) ? (INT)er : 1;
	}
	tad_free(doc);
	Kfree(xml);			/* the tree pointed into it */
	return r;
}

/*
 * A new name, with the object's lock held: in the metadata, and in the
 * record's own name for itself
 */
LOCAL ER rename_locked( CONST TS_UUID *id, CONST UB *name, BOOL sys )
{
	CONST T_OBCHG	*c = knl_obchg();
	UB	*meta, *val;
	SZ	size = 0, n;
	INT	at, r;
	ER	er;
	BOOL	ok, kept;
	T_OBTIM	t;

	if ( id == NULL || name == NULL || name[0] == 0 ) {
		return E_PAR;
	}
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	at = knl_obj_json_key(meta, 0, (INT)size, "name");
	if ( at < 0 ) {
		Kfree(meta);
		return E_OBJ;
	}
	/* the whole name, every letter JSON wants escaped escaped */
	val = knl_obj_json_quote_dup(name, -1, &n);
	if ( val == NULL ) {
		Kfree(meta);
		return E_NOMEM;
	}
	ok = meta_splice(&meta, &size, at, json_extent(meta, at, (INT)size), val, n);
	Kfree(val);
	if ( !ok ) {
		Kfree(meta);
		return E_NOMEM;
	}
	er = sys ? knl_obj_meta_put_sys(id, meta, size) : meta_write(id, meta, size);
	Kfree(meta);
	chg_meta(id);
	if ( er < E_OK ) {
		return er;
	}

	/*
	 * The record's own name for itself. A new name is no change of the
	 * contents (design 7.3): the times its reading and writing here
	 * move are put back.
	 *
	 * A document that is open is the one to be written, with what was
	 * changed in it, and it keeps the name (renamed). When none is, the
	 * record on the disk is written here, and renamed is asked again: a
	 * document opened meanwhile may have been read from the record as it
	 * was, and its saving, which waits for the object's lock, would put
	 * the old name back.
	 */
	kept = (BOOL)( knl_obfile_get_tim(id, &t) >= E_OK );
	r = ( c != NULL ) ? c->renamed(id, name) : 0;
	if ( r == 0 ) {
		r = rename_record(id, name);
		if ( r > 0 && c != NULL ) (void)c->renamed(id, name);
	}
	if ( sys && r == E_OACV ) r = 1;	/* read-only: the copy in it left */
	if ( r > 0 ) {
		if ( kept ) (void)knl_obfile_set_tim(id, OB_TIM_UPDATED | OB_TIM_READ, &t);
		chg_meta(id);			/* its dates moved */
	}

	return ( r < 0 ) ? (ER)r : E_OK;
}

/*
 * What the object is written on, set, in the metadata's window. With
 * TAD_COL_NONE the object has no paper of its own any more: the colour
 * is left empty (""), which reads as none (TV_PAPER_LOOK), and what
 * shows it lays it on the link's 表示領域背景 or the system's look.
 */
LOCAL ER set_paper_locked( CONST TS_UUID *id, UW colour )
{
	UB	*meta, val[12];
	SZ	size = 0;
	INT	at, end, i;
	CONST char *hex = "0123456789abcdef";
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	val[0] = '"';
	val[1] = '#';
	for ( i = 0; i < 6; i++ ) {
		val[2 + i] = (UB)hex[( colour >> ( 20 - i * 4 ) ) & 0xF];
	}
	val[8] = '"';
	at = knl_obj_json_win(meta, (INT)size, "backgroundColor", NULL, &end);
	if ( at < 0 ) {
		Kfree(meta);
		return ( colour == TAD_COL_NONE ) ? E_OK : E_OBJ;	/* none, as asked */
	}
	if ( colour == TAD_COL_NONE ) {
		val[1] = '"';
	}
	if ( !meta_splice(&meta, &size, at, json_extent(meta, at, end), val, ( colour == TAD_COL_NONE ) ? 2 : 9) ) {
		Kfree(meta);
		return E_NOMEM;
	}
	er = meta_write(id, meta, size);
	Kfree(meta);
	chg_meta(id);

	return er;
}

EXPORT ER knl_obj_set_paper( CONST TS_UUID *id, UW colour )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_paper_locked(id, colour);
		knl_obj_unlock(id);
	}
	return er;
}

/*
 * The relationship of the object: the tags of its metadata's
 * "relationship" list, as "[tag] [tag]", one after another.
 */
/* The relationship of metadata as the band says it ("[a] [b]"), into buf of max bytes: its length */
LOCAL INT rel_of_meta( CONST UB *meta, SZ size, UB *buf, INT max )
{
	INT	at, end, i, n = 0;

	buf[0] = 0;
	at = knl_obj_json_key(meta, 0, (INT)size, "relationship");
	if ( at >= 0 && meta[at] == '[' ) {
		end = knl_obj_json_close(meta, at, (INT)size);
		for ( i = at + 1; i < end; i++ ) {
			if ( meta[i] != '"' ) {
				continue;
			}
			if ( n > 0 && n < max - 1 ) {
				buf[n++] = ' ';
			}
			if ( n < max - 1 ) {
				buf[n++] = '[';
			}
			for ( i++; i < end && meta[i] != '"' && n < max - 2; i++ ) {
				buf[n++] = meta[i];
			}
			if ( n < max - 1 ) {
				buf[n++] = ']';
			}
		}
	}
	/* never half a letter when the room was short */
	while ( n > 0 && n >= max - 2 && ( buf[n - 1] & 0xC0 ) == 0x80 ) n--;
	while ( n > 0 && ( buf[n - 1] & 0xC0 ) == 0xC0 ) n--;
	buf[n] = 0;
	return n;
}

EXPORT INT knl_obj_get_relationship( CONST TS_UUID *id, UB *buf, INT max )
{
	UB	*meta;
	SZ	size = 0;
	INT	n;

	if ( id == NULL || buf == NULL || max < 1 ) {
		return -1;
	}
	buf[0] = 0;
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return -1;
	}
	n = rel_of_meta(meta, size, buf, max);
	Kfree(meta);
	return n;
}

/*
 * The same, whole, in memory to Kfree (NULL when it has none): no
 * longer than the metadata, a space and brackets for each word at most
 */
EXPORT UB *knl_obj_relationship( CONST TS_UUID *id )
{
	UB	*meta, *b;
	SZ	size = 0;

	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return NULL;
	}
	b = (UB *)Kmalloc(size * 2 + 4);
	if ( b != NULL && rel_of_meta(meta, size, b, (INT)( size * 2 + 4 )) <= 0 ) {
		Kfree(b);
		b = NULL;
	}
	Kfree(meta);
	return b;
}

/* The tags given as "[tag] [tag]" made the metadata's relationship list */
LOCAL ER set_relationship_locked( CONST TS_UUID *id, CONST UB *tags )
{
	UB	*meta, *val;
	SZ	size = 0, n = 0, cap = 512;
	INT	at, i, k;
	ER	er;
	BOOL	first = TRUE;

	if ( id == NULL || tags == NULL ) {
		return E_PAR;
	}
	val = (UB *)Kmalloc(cap);
	if ( val == NULL ) {
		return E_NOMEM;
	}
	val[n++] = '[';
	for ( i = 0; tags[i] != 0; i++ ) {
		if ( tags[i] != '[' ) {
			continue;
		}
		for ( k = i + 1; tags[k] != 0 && tags[k] != ']'; k++ ) {
			;
		}
		if ( n + (SZ)( k - i ) + 6 >= cap ) {
			break;
		}
		if ( !first ) {
			val[n++] = ',';
			val[n++] = ' ';
		}
		first = FALSE;
		val[n++] = '"';
		for ( i++; i < k; i++ ) {
			if ( tags[i] == '"' || tags[i] == 0x5C ) {
				val[n++] = 0x5C;
			}
			val[n++] = tags[i];
		}
		val[n++] = '"';
		if ( tags[i] == 0 ) {
			break;
		}
	}
	val[n++] = ']';

	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		Kfree(val);
		return E_NOEXS;
	}
	at = knl_obj_json_key(meta, 0, (INT)size, "relationship");
	if ( at < 0 ) {
		Kfree(meta);
		Kfree(val);
		return E_OBJ;
	}
	if ( !meta_splice(&meta, &size, at, json_extent(meta, at, (INT)size),
			  val, n) ) {
		Kfree(meta);
		Kfree(val);
		return E_NOMEM;
	}
	Kfree(val);
	er = meta_write(id, meta, size);
	Kfree(meta);
	chg_meta(id);

	return er;
}

EXPORT ER knl_obj_set_relationship( CONST TS_UUID *id, CONST UB *tags )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_relationship_locked(id, tags);
		knl_obj_unlock(id);
	}
	return er;
}

/*
 * The programs the object's applist names, by the names they are shown
 * under, in the order the list gives them: each whole, its escapes
 * undone, in memory of its own, in an array of its own (knl_obj_apps_free).
 * names NULL counts them; *p_er E_NOMEM when the memory runs out.
 */
LOCAL INT names_of( CONST UB *meta, SZ size, UB **names, ER *p_er )
{
	INT	a, ae, i, n = 0;

	a = knl_obj_json_key(meta, 0, (INT)size, "applist");
	if ( a >= 0 && meta[a] == '{' ) {
		ae = knl_obj_json_close(meta, a, (INT)size);
		for ( i = a + 1; i < ae; i++ ) {
			if ( meta[i] == '{' ) {
				INT	e = knl_obj_json_close(meta, i, ae);
				INT	v = knl_obj_json_key(meta, i + 1, e, "name");

				/*
				 * every entry, as app_key counts them, so that a place
				 * names the same program in both: one written with no
				 * "name" (what ファイル変換 writes) is given an empty
				 * one, for who lists it to show the program's own
				 */
				if ( names != NULL ) {
					SZ	l = 0;

					if ( v >= 0 && meta[v] == '"' ) {
						names[n] = knl_obj_json_unquote(meta, v, e, &l);
					} else if ( ( names[n] = (UB *)Kmalloc(1) ) != NULL ) {
						names[n][0] = 0;
					}
					if ( names[n] == NULL ) {
						*p_er = E_NOMEM;
						return n;
					}
				}
				n++;
				i = e - 1;
				continue;
			}
		}
	}
	return n;
}

/* The names of an applist (metadata or a link's), counted, then taken */
LOCAL UB **apps_of( CONST UB *meta, SZ size, INT *p_n )
{
	INT	n = names_of(meta, size, NULL, NULL), got;
	UB	**names;
	ER	er = E_OK;

	*p_n = 0;
	if ( n <= 0 ) {
		return NULL;
	}
	names = (UB **)Kcalloc((SZ)n, sizeof(UB *));
	if ( names == NULL ) {
		*p_n = E_NOMEM;
		return NULL;
	}
	got = names_of(meta, size, names, &er);
	if ( er < E_OK ) {
		knl_obj_apps_free(names, got);
		*p_n = E_NOMEM;
		return NULL;
	}
	*p_n = got;
	return names;
}

EXPORT void knl_obj_apps_free( UB **names, INT n )
{
	INT	i;

	if ( names == NULL ) {
		return;
	}
	for ( i = 0; i < n; i++ ) {
		if ( names[i] != NULL ) Kfree(names[i]);
	}
	Kfree(names);
}

EXPORT UB **knl_obj_apps( CONST TS_UUID *id, INT *p_n )
{
	UB	*meta, **names;
	SZ	size = 0;
	INT	n = 0;

	if ( p_n != NULL ) *p_n = 0;
	if ( id == NULL || p_n == NULL ) {
		return NULL;
	}
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return NULL;
	}
	names = apps_of(meta, size, &n);
	Kfree(meta);
	*p_n = n;
	return names;
}

/*
 * The identity of the program at a place in the applist, the same order
 * knl_obj_apps gives the names in ("basic-text-editor"); and the one
 * the object opens with: the first marked defaultOpen, or the first.
 * Answers the whole length, or -1; buf holds what fits of it (max bytes
 * with the terminator), so a length of max or more is to be asked again
 * with room enough.
 */
LOCAL INT app_key( CONST UB *meta, SZ size, INT index, BOOL dflt, UB *buf, INT max )
{
	INT	a, ae, i, j = 0, fs = -1, fl = 0, k;
	BOOL	found = FALSE;

	a = knl_obj_json_key(meta, 0, (INT)size, "applist");
	if ( a < 0 || meta[a] != '{' ) {
		return -1;
	}
	ae = knl_obj_json_close(meta, a, (INT)size);
	for ( i = a + 1; i < ae; ) {
		INT	ks, kl, v, e, d;
		BOOL	hit;

		while ( i < ae && meta[i] != '"' ) i++;		/* the next program's key */
		if ( i >= ae ) break;
		ks = i + 1;
		for ( i = ks; i < ae && meta[i] != '"'; i++ ) ;
		kl = i - ks;
		for ( v = i + 1; v < ae && meta[v] != '{'; v++ ) ;	/* what it says of it */
		if ( v >= ae ) break;
		e = knl_obj_json_close(meta, v, ae);
		if ( fs < 0 ) {
			fs = ks;
			fl = kl;
		}
		d = dflt ? knl_obj_json_key(meta, v + 1, e, "defaultOpen") : -1;
		hit = dflt ? (BOOL)( d >= 0 && meta[d] == 't' ) : (BOOL)( j == index );
		if ( hit ) {
			fs = ks;
			fl = kl;
			found = TRUE;
			break;
		}
		j++;
		i = e;
	}
	/* a place past the last names none (the first is only the default's stand-in) */
	if ( fs < 0 || ( !dflt && !found ) ) {
		return -1;
	}
	/* what fits, cut at a letter's end; the whole length answered, as snprintf does */
	for ( k = 0; k < fl && k < max - 1; k++ ) {
		buf[k] = meta[fs + k];
	}
	if ( k < fl ) {
		while ( k > 0 && ( meta[fs + k] & 0xC0 ) == 0x80 ) k--;
	}
	buf[k] = 0;

	return fl;
}

EXPORT INT knl_obj_app_id( CONST TS_UUID *id, INT index, UB *buf, INT max )
{
	UB	*meta;
	SZ	size = 0;
	INT	n;

	if ( id == NULL || buf == NULL || max < 2 || index < 0 ) {
		return -1;
	}
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return -1;
	}
	n = app_key(meta, size, index, FALSE, buf, max);
	Kfree(meta);

	return n;
}

EXPORT INT knl_obj_default_app( CONST TS_UUID *id, UB *buf, INT max )
{
	UB	*meta;
	SZ	size = 0;
	INT	n;

	if ( id == NULL || buf == NULL || max < 2 ) {
		return -1;
	}
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return -1;
	}
	n = app_key(meta, size, 0, TRUE, buf, max);
	Kfree(meta);

	return n;
}

/*
 * The applist made anew: the programs given, in their order, each by its
 * identity with the name it is shown under, and 'dflt' (0 up) the one
 * the object opens with; -1 none. What else the old list said of each
 * program is not kept. An object whose metadata has no applist is given
 * one.
 */
EXPORT ER knl_obj_set_apps( CONST TS_UUID *id, CONST UB *CONST *ids,
			    CONST UB *CONST *names, INT n, INT dflt )
{
	return knl_obj_set_apps_data(id, ids, names, NULL, n, dflt);
}

/*
 * The same, each entry with its 固有データ (design 11.3): datas[i] the
 * data of entry i, NULL or empty none; datas NULL: none has any.
 */
LOCAL ER set_apps_locked( CONST TS_UUID *id, CONST UB *CONST *ids, CONST UB *CONST *names,
				  CONST UB *CONST *datas, INT n, INT dflt )
{
	UB	*meta, *val;
	SZ	size = 0, k = 0, cap;
	INT	at, i;
	ER	er;
	BOOL	ok;

	if ( id == NULL || n < 0 || ( n > 0 && ( ids == NULL || names == NULL ) ) ) {
		return E_PAR;
	}
	/* as long as it comes to: each entry quoted whole, and its fixed text */
	cap = 32;
	for ( i = 0; i < n; i++ ) {
		cap += knl_obj_json_quote(NULL, 0, ids[i], -1)
		     + knl_obj_json_quote(NULL, 0, names[i], -1) + 48;
		if ( datas != NULL && datas[i] != NULL && datas[i][0] != 0 ) {
			cap += knl_obj_json_quote(NULL, 0, datas[i], -1) + 16;
		}
	}
	val = (UB *)Kmalloc(cap);
	if ( val == NULL ) {
		return E_NOMEM;
	}
	val[k++] = '{';
	for ( i = 0; i < n; i++ ) {
		CONST char	*d = ( i == dflt ) ? "true" : "false";
		CONST char	*mid = ":{\"name\":";
		CONST char	*tail = ",\"defaultOpen\":";

		if ( i > 0 ) {
			val[k++] = ',';
		}
		k += meta_quote(val + k, cap - k, ids[i]);
		while ( *mid != 0 ) val[k++] = (UB)*mid++;
		k += meta_quote(val + k, cap - k, names[i]);
		while ( *tail != 0 ) val[k++] = (UB)*tail++;
		while ( *d != 0 ) val[k++] = (UB)*d++;
		if ( datas != NULL && datas[i] != NULL && datas[i][0] != 0 ) {
			CONST char	*dk = ",\"data\":";

			while ( *dk != 0 ) val[k++] = (UB)*dk++;
			k += meta_quote(val + k, cap - k, datas[i]);
		}
		val[k++] = '}';
	}
	val[k++] = '}';

	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		Kfree(val);
		return E_NOEXS;
	}
	at = knl_obj_json_key(meta, 0, (INT)size, "applist");
	if ( at >= 0 ) {
		ok = meta_splice(&meta, &size, at, json_extent(meta, at, (INT)size), val, k);
	} else {
		/* a new key, first in the object */
		UB	*v2;
		SZ	k2 = 0;
		CONST char *key = "\"applist\":";

		for ( at = 0; at < (INT)size && meta[at] != '{'; at++ ) {
			;
		}
		v2 = ( at < (INT)size ) ? (UB *)Kmalloc(k + 16) : NULL;
		ok = FALSE;
		if ( v2 != NULL ) {
			while ( *key != 0 ) v2[k2++] = (UB)*key++;
			knl_memcpy(v2 + k2, val, k);
			k2 += k;
			/* a comma unless the object was empty */
			for ( i = at + 1; i < (INT)size && ( meta[i] == ' ' || meta[i] == '\t'
					|| meta[i] == '\r' || meta[i] == '\n' ); i++ ) {
				;
			}
			if ( i < (INT)size && meta[i] != '}' ) {
				v2[k2++] = ',';
			}
			ok = meta_splice(&meta, &size, at + 1, 0, v2, k2);
			Kfree(v2);
		}
	}
	Kfree(val);
	if ( !ok ) {
		Kfree(meta);
		return E_NOMEM;
	}
	er = meta_write(id, meta, size);
	Kfree(meta);
	chg_meta(id);

	return er;
}

EXPORT ER knl_obj_set_apps_data( CONST TS_UUID *id, CONST UB *CONST *ids, CONST UB *CONST *names,
				 CONST UB *CONST *datas, INT n, INT dflt )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_apps_locked(id, ids, names, datas, n, dflt);
		knl_obj_unlock(id);
	}
	return er;
}

/*
 * The program the object opens with made 'app', one its applist already
 * names: that entry's "defaultOpen" becomes true and every other's
 * false, and whatever else the entries say is kept as it was written.
 */
LOCAL ER set_default_app_locked( CONST TS_UUID *id, CONST UB *app )
{
	UB	*meta, *out;
	SZ	size = 0, n = 0, cap;
	INT	a, ae, i, cur, alen = 0;
	BOOL	found = FALSE;
	ER	er;

	if ( id == NULL || app == NULL || app[0] == 0 ) {
		return E_PAR;
	}
	while ( app[alen] != 0 ) alen++;
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	a = knl_obj_json_key(meta, 0, (INT)size, "applist");
	if ( a < 0 || meta[a] != '{' ) {
		Kfree(meta);
		return E_OBJ;
	}
	ae = knl_obj_json_close(meta, a, (INT)size);
	cap = (SZ)( ae - a ) * 2 + 64;
	out = (UB *)Kmalloc(cap);
	if ( out == NULL ) {
		Kfree(meta);
		return E_NOMEM;
	}
	cur = a;
	for ( i = a + 1; i < ae; ) {
		INT		ks, kl, v, e, d, k;
		BOOL		want;
		CONST char	*val;

		while ( i < ae && meta[i] != '"' ) i++;		/* the next program's key */
		if ( i >= ae ) break;
		ks = i + 1;
		for ( i = ks; i < ae && meta[i] != '"'; i++ ) ;
		kl = i - ks;
		for ( v = i + 1; v < ae && meta[v] != '{'; v++ ) ;	/* what it says of it */
		if ( v >= ae ) break;
		e = knl_obj_json_close(meta, v, ae);
		want = (BOOL)( kl == alen );
		for ( k = 0; want && k < kl; k++ ) {
			if ( meta[ks + k] != app[k] ) want = FALSE;
		}
		found = (BOOL)( found || want );
		val = want ? "true" : "false";
		d = knl_obj_json_key(meta, v + 1, e, "defaultOpen");
		if ( d >= 0 ) {
			knl_memcpy(out + n, meta + cur, (SZ)( d - cur ));
			n += (SZ)( d - cur );
			while ( *val != 0 ) out[n++] = (UB)*val++;
			cur = d + json_extent(meta, d, e);
		} else if ( want ) {
			CONST char	*key = "\"defaultOpen\":true";
			BOOL		empty = TRUE;

			knl_memcpy(out + n, meta + cur, (SZ)( v + 1 - cur ));
			n += (SZ)( v + 1 - cur );
			while ( *key != 0 ) out[n++] = (UB)*key++;
			for ( k = v + 1; k < e - 1; k++ ) {
				if ( meta[k] != ' ' && meta[k] != '\t' && meta[k] != '\r' && meta[k] != '\n' ) {
					empty = FALSE;
				}
			}
			if ( !empty ) out[n++] = ',';
			cur = v + 1;
		}
		i = e;
	}
	knl_memcpy(out + n, meta + cur, (SZ)( ae - cur ));
	n += (SZ)( ae - cur );
	if ( !found ) {
		Kfree(out);
		Kfree(meta);
		return E_NOEXS;
	}
	if ( !meta_splice(&meta, &size, a, ae - a, out, n) ) {
		Kfree(out);
		Kfree(meta);
		return E_NOMEM;
	}
	Kfree(out);
	er = meta_write(id, meta, size);
	Kfree(meta);
	chg_meta(id);

	return er;
}

EXPORT ER knl_obj_set_default_app( CONST TS_UUID *id, CONST UB *app )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_default_app_locked(id, app);
		knl_obj_unlock(id);
	}
	return er;
}

/*
 * The template a program of the program box names first in its "base",
 * when its "tessronos.program.id" is the one asked for.
 */
LOCAL BOOL prog_base( CONST TS_UUID *prog, CONST UB *app, TS_UUID *p_base )
{
	UB	*meta, us[TS_UUID_STRLEN + 1];
	SZ	size = 0;
	INT	t, te, p, pe, d, b, k;
	BOOL	ok = FALSE;

	meta = meta_read(prog, &size);
	if ( meta == NULL ) {
		return FALSE;
	}
	t = knl_obj_json_key(meta, 0, (INT)size, "tessronos");
	if ( t >= 0 && meta[t] == '{' ) {
		te = knl_obj_json_close(meta, t, (INT)size);
		p = knl_obj_json_key(meta, t + 1, te, "program");
		if ( p >= 0 && meta[p] == '{' ) {
			pe = knl_obj_json_close(meta, p, te);
			d = knl_obj_json_key(meta, p + 1, pe, "id");
			for ( k = 0; d >= 0 && meta[d] == '"' && app[k] != 0
				     && d + 1 + k < pe && meta[d + 1 + k] == app[k]; k++ ) ;
			b = knl_obj_json_key(meta, p + 1, pe, "base");
			if ( d >= 0 && app[k] == 0 && d + 1 + k < pe && meta[d + 1 + k] == '"'
			  && b >= 0 && meta[b] == '[' ) {
				for ( b++; b < pe && meta[b] != '"' && meta[b] != ']'; b++ ) ;
				if ( b + 1 + TS_UUID_STRLEN < pe && meta[b] == '"' ) {
					for ( k = 0; k < TS_UUID_STRLEN; k++ ) us[k] = meta[b + 1 + k];
					us[k] = 0;
					ok = (BOOL)( ts_str_to_uuid((CONST char *)us, p_base) >= E_OK );
				}
			}
		}
	}
	Kfree(meta);
	return ok;
}

/*
 * The icon of the template of a program ("basic-text-editor"), which an
 * object that opens in that program is given when it is made; NULL when
 * the program or its template or its icon is not there. The caller's to
 * Kfree.
 */
EXPORT UB *knl_obj_app_icon( CONST UB *app, SZ *p_size )
{
	TS_UUID	box, base, *lk;
	UB	*ico = NULL;
	INT	n = 0, i;

	*p_size = 0;
	if ( app == NULL || app[0] == 0 || ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) < E_OK ) {
		return NULL;
	}
	/* every program of the box: asked how many, then taken */
	if ( ob_lst_lnk(&box, NULL, NULL, 0, &n) < E_OK || n <= 0 ) {
		return NULL;
	}
	lk = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)n);
	if ( lk != NULL ) {
		INT	all = 0;

		if ( ob_lst_lnk(&box, NULL, lk, n, &all) < E_OK ) all = 0;
		if ( all < n ) n = all;
	} else {
		n = 0;
	}
	for ( i = 0; i < n && ico == NULL; i++ ) {
		if ( prog_base(&lk[i], app, &base) ) {
			ico = knl_obj_icon(&base, p_size);
		}
	}
	if ( lk != NULL ) {
		Kfree(lk);
	}
	return ico;
}

/*
 * The same three for a link: the object's own applist when it has one,
 * else the one the link carries (with the quotes a record may have left
 * as &quot;).
 */
LOCAL UB *link_applist( CONST T_VOBJ *v, SZ *p_size )
{
	UB	*j;
	INT	i, n = 0;
	CONST char *head = "{\"applist\":";

	CONST UB *a = v->vapplist;
	SZ	len = v->vapplist_len;

	if ( a == NULL || len <= 0 ) {
		return NULL;
	}
	j = (UB *)Kmalloc(len + 16);
	if ( j == NULL ) {
		return NULL;
	}
	for ( i = 0; head[i] != 0; i++ ) j[n++] = (UB)head[i];
	for ( i = 0; i < (INT)len && a[i] != 0; ) {
		if ( i + 5 < (INT)len && a[i] == '&' && a[i + 1] == 'q' && a[i + 2] == 'u'
		  && a[i + 3] == 'o' && a[i + 4] == 't' && a[i + 5] == ';' ) {
			j[n++] = '"';
			i += 6;
			continue;
		}
		j[n++] = a[i++];
	}
	j[n++] = '}';
	j[n] = 0;
	*p_size = n;
	return j;
}

EXPORT UB **knl_obj_link_apps( CONST T_VOBJ *v, INT *p_n )
{
	UB	*j, **names;
	SZ	size = 0;
	INT	n = 0;

	if ( p_n != NULL ) *p_n = 0;
	if ( v == NULL || p_n == NULL ) {
		return NULL;
	}
	names = knl_obj_apps(&v->target, &n);
	if ( n != 0 || ( j = link_applist(v, &size) ) == NULL ) {
		*p_n = n;
		return names;
	}
	names = apps_of(j, size, &n);
	Kfree(j);
	*p_n = n;
	return names;
}

EXPORT INT knl_obj_link_napps( CONST T_VOBJ *v )
{
	UB	*j;
	SZ	size = 0;
	INT	n = 0;

	j = meta_read(&v->target, &size);
	if ( j != NULL ) {
		n = names_of(j, size, NULL, NULL);
		Kfree(j);
	}
	if ( n > 0 || ( j = link_applist(v, &size) ) == NULL ) {
		return n;
	}
	n = names_of(j, size, NULL, NULL);
	Kfree(j);
	return n;
}

EXPORT INT knl_obj_link_app_id( CONST T_VOBJ *v, INT index, UB *buf, INT max )
{
	INT	n = knl_obj_app_id(&v->target, index, buf, max);
	UB	*j;
	SZ	size = 0;

	if ( n > 0 || ( j = link_applist(v, &size) ) == NULL ) {
		return n;
	}
	n = app_key(j, size, index, FALSE, buf, max);
	Kfree(j);
	return n;
}

/*
 * Whether the program an applist opens with is fixed to it (起動アプリの
 * 固定: "defaultOpenLock" on the entry marked defaultOpen). A link fixed
 * so opens with its own program whatever the object's applist says.
 */
LOCAL BOOL app_locked( CONST UB *j, SZ size )
{
	INT	a, ae, i;

	a = knl_obj_json_key(j, 0, (INT)size, "applist");
	if ( a < 0 || j[a] != '{' ) {
		return FALSE;
	}
	ae = knl_obj_json_close(j, a, (INT)size);
	for ( i = a + 1; i < ae; i++ ) {
		INT	e, d, k;

		if ( j[i] != '{' ) {
			continue;
		}
		e = knl_obj_json_close(j, i, ae);
		d = knl_obj_json_key(j, i + 1, e, "defaultOpen");
		k = knl_obj_json_key(j, i + 1, e, "defaultOpenLock");
		if ( d >= 0 && j[d] == 't' ) {
			return (BOOL)( k >= 0 && j[k] == 't' );
		}
		i = e - 1;
	}
	return FALSE;
}

EXPORT INT knl_obj_link_default_app( CONST T_VOBJ *v, UB *buf, INT max )
{
	SZ	size = 0;
	UB	*j = link_applist(v, &size);
	INT	n;

	if ( j != NULL && app_locked(j, size) ) {
		n = app_key(j, size, 0, TRUE, buf, max);
		Kfree(j);
		return n;
	}
	n = knl_obj_default_app(&v->target, buf, max);
	if ( n <= 0 && j != NULL ) {
		n = app_key(j, size, 0, TRUE, buf, max);
	}
	if ( j != NULL ) {
		Kfree(j);
	}
	return n;
}

/*
 * 起動アプリの固定 of a link (design 11.3): whether it keeps to the
 * program it opens with, "defaultOpenLock" on the entry of the link's
 * own applist that is marked defaultOpen. A link that does not keep to
 * one opens with the program its object's applist marks, which 実行
 * makes the one run last (knl_obj_link_ran).
 */
EXPORT BOOL knl_obj_link_locked( CONST T_VOBJ *v )
{
	SZ	size = 0;
	UB	*j = ( v != NULL ) ? link_applist(v, &size) : NULL;
	BOOL	locked;

	if ( j == NULL ) {
		return FALSE;
	}
	locked = app_locked(j, size);
	Kfree(j);
	return locked;
}

/*
 * A program of the applist run on the object from a link (実行): unless
 * the link keeps to its program, the object opens with that one from
 * now, written into the object's metadata.
 */
EXPORT ER knl_obj_link_ran( CONST T_VOBJ *v, CONST UB *app )
{
	if ( v == NULL || app == NULL || app[0] == 0 ) {
		return E_PAR;
	}
	if ( knl_obj_link_locked(v) ) {
		return E_OK;
	}
	return knl_obj_set_default_app(&v->target, app);
}

/* Past the spaces, tabs and line ends between the parts of a JSON text */
LOCAL INT lk_ws( CONST UB *b, INT i, INT to )
{
	while ( i < to && ( b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n' ) ) {
		i++;
	}
	return i;
}

/* Past the spaces and the comma before the next member */
LOCAL INT lk_next( CONST UB *b, INT i, INT to )
{
	while ( i < to && ( b[i] == ' ' || b[i] == '\t' || b[i] == '\r' || b[i] == '\n' || b[i] == ',' ) ) {
		i++;
	}
	return i;
}

LOCAL BOOL lk_put( UB *out, INT max, INT *n, CONST UB *s, INT len )
{
	if ( *n + len >= max ) {
		return FALSE;
	}
	knl_memcpy(out + *n, s, (SZ)len);
	*n += len;
	return TRUE;
}

LOCAL BOOL lk_str( UB *out, INT max, INT *n, CONST char *s )
{
	INT	len = 0;

	while ( s[len] != 0 ) len++;
	return lk_put(out, max, n, (CONST UB *)s, len);
}

/*
 * One member of an object at 'at' (its key's quote): where its key ends
 * (*p_ke, past the quote), where its value starts (*p_vs) and ends
 * (answered); -1 when there is no member there.
 */
LOCAL INT lk_member( CONST UB *b, INT at, INT to, INT *p_ke, INT *p_vs )
{
	INT	i;

	if ( at >= to || b[at] != '"' ) {
		return -1;
	}
	*p_ke = at + json_extent(b, at, to);
	i = lk_ws(b, *p_ke, to);
	if ( i >= to || b[i] != ':' ) {
		return -1;
	}
	*p_vs = lk_ws(b, i + 1, to);
	if ( *p_vs >= to ) {
		return -1;
	}
	return *p_vs + json_extent(b, *p_vs, to);
}

LOCAL BOOL same_n( CONST UB *a, CONST UB *b, INT n )
{
	INT	i;

	for ( i = 0; i < n && a[i] == b[i]; i++ ) ;
	return (BOOL)( i == n );
}

/*
 * The value of "data" of the entry of an applist keyed app (固有データ,
 * design 11.3): where its string starts (its quote, *p_vs) and ends (past
 * its closing quote); -1 when the entry is not there or says none.
 */
LOCAL INT entry_data_at( CONST UB *j, SZ size, CONST UB *app, INT alen, INT *p_vs )
{
	INT	a, ae, i, e, ke, vs, d;

	a = knl_obj_json_key(j, 0, (INT)size, "applist");
	if ( a < 0 || j[a] != '{' ) {
		return -1;
	}
	ae = knl_obj_json_close(j, a, (INT)size);
	for ( i = lk_next(j, a + 1, ae - 1); ( e = lk_member(j, i, ae - 1, &ke, &vs) ) >= 0;
	      i = lk_next(j, e, ae - 1) ) {
		if ( ke - i - 2 != alen || !same_n(j + i + 1, app, alen) || j[vs] != '{' ) {
			continue;
		}
		d = knl_obj_json_key(j, vs + 1, e, "data");
		if ( d < 0 || j[d] != '"' ) {
			return -1;
		}
		*p_vs = d;
		return d + json_extent(j, d, e);
	}
	return -1;
}

/*
 * That data, its \" and \\ taken as the letters they stand for, in
 * memory of its own ending in 0 (*p_len its length): NULL when there is
 * none, *p_found FALSE then too, or no memory (*p_found TRUE)
 */
LOCAL UB *entry_data( CONST UB *j, SZ size, CONST UB *app, SZ *p_len, BOOL *p_found )
{
	INT	alen = 0, vs = 0, ve, i, n = 0;
	UB	*d;

	*p_found = FALSE;
	while ( app[alen] != 0 ) alen++;
	ve = entry_data_at(j, size, app, alen, &vs);
	if ( ve < 0 ) {
		return NULL;
	}
	*p_found = TRUE;
	d = (UB *)Kmalloc((SZ)( ve - vs ) + 1);
	if ( d == NULL ) {
		return NULL;
	}
	for ( i = vs + 1; i < ve - 1; i++ ) {
		UB	c = j[i];

		if ( c == 0x5C && i + 1 < ve - 1 ) {
			c = j[++i];
		}
		d[n++] = c;
	}
	d[n] = 0;
	*p_len = n;
	return d;
}

EXPORT UB *knl_obj_app_data( CONST TS_UUID *target, CONST UB *lapp, CONST UB *app, SZ *p_len )
{
	UB	*j, *d = NULL;
	SZ	size = 0, len = 0;
	BOOL	found = FALSE;

	if ( p_len != NULL ) *p_len = 0;
	if ( app == NULL || app[0] == 0 ) {
		return NULL;
	}
	if ( lapp != NULL && lapp[0] != 0 ) {
		T_VOBJ	lv = { .recno = 0 };

		tad_vobj_init(&lv);
		lv.vapplist = (UB *)lapp;		/* looked at, not owned */
		for ( lv.vapplist_len = 0; lapp[lv.vapplist_len] != 0; lv.vapplist_len++ ) ;
		j = link_applist(&lv, &size);
		if ( j != NULL ) {
			d = entry_data(j, size, app, &len, &found);
			Kfree(j);
		}
	}
	if ( !found && target != NULL && ( j = meta_read(target, &size) ) != NULL ) {
		d = entry_data(j, size, app, &len, &found);
		Kfree(j);
	}
	if ( d != NULL && p_len != NULL ) *p_len = len;
	return d;
}

EXPORT UB *knl_obj_link_app_data( CONST T_VOBJ *v, CONST UB *app, SZ *p_len )
{
	if ( v == NULL ) {
		if ( p_len != NULL ) *p_len = 0;
		return NULL;
	}
	return knl_obj_app_data(&v->target, v->vapplist, app, p_len);
}

/*
 * The applist from s[0] (its brace) to s[to - 1] (its closing brace)
 * written again into out without the spaces between its parts: the
 * entry the object opens with -- the first marked defaultOpen, else the
 * first -- marked so, with "defaultOpenLock" as 'keep' says, and no
 * other entry with one. An entry
 * whose program the link's own applist (own, ownsz; NULL none) gives
 * data to keeps that data in place of the one in s: the link's data
 * comes first, as its applist does when it is fixed; an entry of the
 * link's that gives data to a program s does not name is kept after them. The length, -1 when
 * the list names no program, -2 when out cannot hold it.
 */
LOCAL INT applist_kept( CONST UB *s, INT to, BOOL keep, CONST UB *own, SZ ownsz,
			 UB *out, INT max )
{
	INT	i, e, ke, vs, d, nth = 0, dflt = -1, n = 0;
	INT	m, me, mke, mvs, dvs, dve;
	BOOL	ok = TRUE, first = TRUE, mfirst;

	if ( to < 2 || s[0] != '{' ) {
		return -1;
	}
	for ( i = lk_next(s, 1, to - 1); ( e = lk_member(s, i, to - 1, &ke, &vs) ) >= 0;
	      i = lk_next(s, e, to - 1) ) {
		if ( s[vs] == '{' ) {
			d = knl_obj_json_key(s, vs + 1, e, "defaultOpen");
			if ( dflt < 0 && d >= 0 && s[d] == 't' ) {
				dflt = nth;
			}
		}
		nth++;
	}
	if ( nth == 0 ) {
		return -1;
	}
	if ( dflt < 0 ) {
		dflt = 0;
	}
	ok = lk_str(out, max, &n, "{");
	nth = 0;
	for ( i = lk_next(s, 1, to - 1); ok && ( e = lk_member(s, i, to - 1, &ke, &vs) ) >= 0;
	      i = lk_next(s, e, to - 1) ) {
		if ( !first ) ok = lk_str(out, max, &n, ",");
		first = FALSE;
		ok = ok && lk_put(out, max, &n, s + i, ke - i) && lk_str(out, max, &n, ":");
		if ( s[vs] != '{' ) {
			ok = ok && lk_put(out, max, &n, s + vs, e - vs);
			nth++;
			continue;
		}
		/* the entry's members, the marks of the default dropped and put back where they belong */
		ok = ok && lk_str(out, max, &n, "{");
		mfirst = TRUE;
		dvs = 0;
		dve = ( own != NULL ) ? entry_data_at(own, ownsz, s + i + 1, ke - i - 2, &dvs) : -1;
		for ( m = lk_next(s, vs + 1, e - 1); ok && ( me = lk_member(s, m, e - 1, &mke, &mvs) ) >= 0;
		      m = lk_next(s, me, e - 1) ) {
			if ( knl_obj_json_is(s + m + 1, mke - m - 1, "defaultOpenLock")
			  || ( nth == dflt && knl_obj_json_is(s + m + 1, mke - m - 1, "defaultOpen") )
			  || ( dve >= 0 && knl_obj_json_is(s + m + 1, mke - m - 1, "data") ) ) {
				continue;
			}
			if ( !mfirst ) ok = lk_str(out, max, &n, ",");
			mfirst = FALSE;
			ok = ok && lk_put(out, max, &n, s + m, mke - m) && lk_str(out, max, &n, ":")
			     && lk_put(out, max, &n, s + mvs, me - mvs);
		}
		if ( ok && dve >= 0 ) {
			ok = ( mfirst || lk_str(out, max, &n, ",") ) && lk_str(out, max, &n, "\"data\":")
			     && lk_put(out, max, &n, own + dvs, dve - dvs);
			mfirst = FALSE;
		}
		if ( ok && nth == dflt ) {
			ok = ( mfirst || lk_str(out, max, &n, ",") )
			     && lk_str(out, max, &n, "\"defaultOpen\":true,\"defaultOpenLock\":")
			     && lk_str(out, max, &n, keep ? "true" : "false");
		}
		ok = ok && lk_str(out, max, &n, "}");
		nth++;
	}
	/*
	 * the entries of the link's own that give data to a program the list
	 * does not name: kept, with what they say but the marks of the default
	 */
	if ( own != NULL ) {
		INT	oa = knl_obj_json_key(own, 0, (INT)ownsz, "applist"), oe, oi, oke, ovs, ox;

		oe = ( oa >= 0 && own[oa] == '{' ) ? knl_obj_json_close(own, oa, (INT)ownsz) : -1;
		for ( oi = ( oe > 0 ) ? lk_next(own, oa + 1, oe - 1) : 0;
		      ok && oe > 0 && ( ox = lk_member(own, oi, oe - 1, &oke, &ovs) ) >= 0; oi = lk_next(own, ox, oe - 1) ) {
			INT	k, kk, kke, kvs, dd;
			BOOL	named = FALSE;

			if ( own[ovs] != '{' ) continue;
			dd = knl_obj_json_key(own, ovs + 1, ox, "data");
			if ( dd < 0 || own[dd] != '"' ) continue;
			for ( k = lk_next(s, 1, to - 1); !named && ( kk = lk_member(s, k, to - 1, &kke, &kvs) ) >= 0;
			      k = lk_next(s, kk, to - 1) ) {
				named = (BOOL)( kke - k == oke - oi && same_n(s + k, own + oi, oke - oi) );
			}
			if ( named ) continue;
			if ( !first ) ok = lk_str(out, max, &n, ",");
			first = FALSE;
			ok = ok && lk_put(out, max, &n, own + oi, oke - oi) && lk_str(out, max, &n, ":{");
			mfirst = TRUE;
			for ( m = lk_next(own, ovs + 1, ox - 1); ok && ( me = lk_member(own, m, ox - 1, &mke, &mvs) ) >= 0;
			      m = lk_next(own, me, ox - 1) ) {
				if ( knl_obj_json_is(own + m + 1, mke - m - 1, "defaultOpenLock")
				  || knl_obj_json_is(own + m + 1, mke - m - 1, "defaultOpen") ) {
					continue;
				}
				if ( !mfirst ) ok = lk_str(out, max, &n, ",");
				mfirst = FALSE;
				ok = ok && lk_put(out, max, &n, own + m, mke - m) && lk_str(out, max, &n, ":")
				     && lk_put(out, max, &n, own + mvs, me - mvs);
			}
			ok = ok && lk_str(out, max, &n, "}");
		}
	}
	ok = ok && lk_str(out, max, &n, "}");
	if ( !ok ) {
		return -2;
	}
	out[n] = 0;
	return n;
}

/*
 * The applist of a JSON text (from its brace to just past its closing one)
 * made into out, whole: -2 when out does not hold it, for the caller to
 * make more room.
 */
LOCAL INT applist_kept_of( CONST UB *j, SZ size, BOOL keep, CONST UB *own, SZ ownsz, UB *out, INT max )
{
	INT	a = knl_obj_json_key(j, 0, (INT)size, "applist"), to, n;

	if ( a < 0 || j[a] != '{' ) {
		return -1;
	}
	to = knl_obj_json_close(j, a, (INT)size) - a;
	n = applist_kept(j + a, to, keep, own, ownsz, out, max);
	return n;
}

/*
 * 起動アプリの固定 set or let go: the link given the applist its object
 * has now (an object with none, the link's own), with "defaultOpenLock"
 * as 'keep' says on the entry the object opens with. A link fixed so
 * keeps to the program the object opens with at that moment.
 */
EXPORT ER knl_obj_link_lock( T_VOBJ *v, BOOL keep )
{
	UB	*j, *out = NULL, *own;
	SZ	size = 0, ownsz = 0, cap;
	INT	n = -1;
	ER	er;

	if ( v == NULL ) {
		return E_PAR;
	}
	/* the link's own applist, whose data stays the link's (固有データ) */
	own = link_applist(v, &ownsz);
	j = meta_read(&v->target, &size);
	/* the whole list, in room made larger until it holds it */
	for ( cap = size + ownsz + 256, n = -2; n == -2; cap *= 2 ) {
		if ( out != NULL ) Kfree(out);
		out = (UB *)Kmalloc(cap);
		if ( out == NULL ) {
			n = -3;
			break;
		}
		n = ( j != NULL ) ? applist_kept_of(j, size, keep, own, ownsz, out, (INT)cap) : -1;
		if ( n == -1 && own != NULL ) {
			n = applist_kept_of(own, ownsz, keep, NULL, 0, out, (INT)cap);
		}
	}
	if ( j != NULL ) Kfree(j);
	if ( own != NULL ) Kfree(own);
	er = ( n >= 0 ) ? tad_vobj_set(v, TAD_W_APPLIST, out, n) : ( n == -3 ) ? E_NOMEM : E_NOEXS;
	if ( out != NULL ) Kfree(out);
	return er;
}

/*
 * One string value of the metadata, its escapes undone, in memory of its
 * own ("" when the metadata does not say); NULL only for want of memory.
 */
LOCAL UB *meta_str_dup( CONST UB *meta, SZ size, CONST char *key, SZ *p_len )
{
	INT	at = knl_obj_json_key(meta, 0, (INT)size, key);
	UB	*s;

	*p_len = 0;
	if ( at >= 0 && meta[at] == '"' ) {
		return knl_obj_json_unquote(meta, at, size, p_len);
	}
	s = (UB *)Kmalloc(1);
	if ( s != NULL ) {
		s[0] = 0;
	}
	return s;
}

/* The object's whole name as its metadata says it now, in memory of its own; NULL when it has none */
EXPORT UB *knl_obj_name_dup( CONST TS_UUID *id )
{
	UB	*meta, *nm;
	SZ	size = 0, n = 0;

	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return NULL;
	}
	nm = meta_str_dup(meta, size, "name", &n);
	Kfree(meta);
	if ( nm != NULL && n == 0 ) {
		Kfree(nm);
		nm = NULL;
	}
	return nm;
}

/* The counts of the metadata and the size of record 0 */
LOCAL void info_counts( CONST TS_UUID *id, CONST UB *meta, SZ size,
			INT *p_refs, INT *p_records, INT *p_bytes )
{
	T_OBREC	rec[OM_REC_MAX];
	INT	at, n, i;

	at = knl_obj_json_key(meta, 0, (INT)size, "refCount");
	if ( at >= 0 ) {
		knl_obj_json_int(meta, at, (INT)size, p_refs);
	}
	at = knl_obj_json_key(meta, 0, (INT)size, "recordCount");
	if ( at >= 0 ) {
		knl_obj_json_int(meta, at, (INT)size, p_records);
	}
	n = knl_obj_records(id, rec, OM_REC_MAX);
	for ( i = 0; i < n; i++ ) {
		if ( rec[i].recno == 0 ) {
			*p_bytes = (INT)rec[i].size;
		}
	}
}

EXPORT void knl_obj_info_free( T_OMINFOV *info )
{
	if ( info == NULL ) {
		return;
	}
	if ( info->name != NULL )     Kfree(info->name);
	if ( info->maker != NULL )    Kfree(info->maker);
	if ( info->made != NULL )     Kfree(info->made);
	if ( info->updated != NULL )  Kfree(info->updated);
	if ( info->accessed != NULL ) Kfree(info->accessed);
	info->name = info->maker = info->made = info->updated = info->accessed = NULL;
}

/* Every text whole, each in memory of its own; knl_obj_info_free lets them go */
EXPORT ER knl_obj_info_v( CONST TS_UUID *id, T_OMINFOV *info )
{
	UB	*meta;
	SZ	size = 0, n;

	if ( id == NULL || info == NULL ) {
		return E_PAR;
	}
	knl_memset(info, 0, sizeof(*info));
	meta = meta_read(id, &size);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	info->name     = meta_str_dup(meta, size, "name", &n);
	info->maker    = meta_str_dup(meta, size, "maker", &n);
	info->made     = meta_str_dup(meta, size, "makeDate", &n);
	info->updated  = meta_str_dup(meta, size, "updateDate", &n);
	info->accessed = meta_str_dup(meta, size, "accessDate", &n);
	if ( info->name == NULL || info->maker == NULL || info->made == NULL
	  || info->updated == NULL || info->accessed == NULL ) {
		Kfree(meta);
		knl_obj_info_free(info);
		return E_NOMEM;
	}
	info_counts(id, meta, size, &info->refs, &info->records, &info->bytes);
	Kfree(meta);

	return E_OK;
}

/*
 * The name of the program an applist opens with: the entry marked
 * defaultOpen. Nothing when none is marked. The list is the object's
 * metadata's, or the one the link carries.
 */
EXPORT UB *knl_obj_meta_app( CONST UB *j, INT size )
{
	INT	a, ae, i;
	SZ	n = 0;
	UB	*nm = NULL;

	a = knl_obj_json_key(j, 0, size, "applist");
	if ( a < 0 ) {
		a = 0;				/* the link's: the list itself */
		while ( a < size && j[a] != '{' ) a++;
		if ( a >= size ) return NULL;
	}
	if ( j[a] != '{' ) {
		return NULL;
	}
	ae = knl_obj_json_close(j, a, size);
	for ( i = a + 1; i < ae; i++ ) {
		INT	e, d, v;

		if ( j[i] != '{' ) {
			continue;
		}
		e = knl_obj_json_close(j, i, ae);
		d = knl_obj_json_key(j, i + 1, e, "defaultOpen");
		if ( d >= 0 && j[d] == 't' ) {
			v = knl_obj_json_key(j, i + 1, e, "name");
			if ( v >= 0 && j[v] == '"' ) {
				nm = knl_obj_json_unquote(j, v, e, &n);	/* whole, its escapes undone */
			}
			break;
		}
		i = e - 1;
	}
	if ( nm != NULL && n == 0 ) {
		Kfree(nm);
		nm = NULL;
	}
	return nm;
}

/* The program the link's own applist opens with, by its shown name, in memory of its own; NULL none */
EXPORT UB *knl_obj_link_app( CONST T_VOBJ *v )
{
	UB	*j, *nm;
	SZ	size = 0;

	j = link_applist(v, &size);
	if ( j == NULL ) {
		return NULL;
	}
	nm = knl_obj_meta_app(j, (INT)size);
	Kfree(j);
	return nm;
}

EXPORT ER knl_obj_set_icon( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	ER	er = knl_obj_icon_put(id, buf, size);

	chg_meta(id);
	return er;
}

/* The volume an object is on, as the file manager knows it */
LOCAL ER vol_of_file( CONST TS_UUID *obj, TS_UUID *p_vol, void *arg )
{
	return knl_obfile_vuuid_of(obj, p_vol);
}

/*
 * The links of a record of the object 'host' made to say where their
 * objects are (design 8.3), as knl_obj_link_fix does to the text: no volume
 * for an object of host's own volume, that volume's UUID for one of
 * another; one whose object is on no volume attached, or on another
 * machine, as it is.
 */
LOCAL void links_fix_doc( T_TAD *doc, CONST TS_UUID *host )
{
	TS_UUID	hv, mine;
	INT	failed = 0;

	if ( doc == NULL || knl_obfile_vuuid_of(host, &hv) < E_OK ) {
		return;
	}
	if ( knl_obfile_machine(&mine) < E_OK ) knl_memset(&mine, 0, sizeof(mine));
	(void)tad_lnk_vol_doc(doc, &hv, &mine, vol_of_file, NULL, &failed);
	if ( failed > 0 ) {
		DLOG(OB, (UB *)"om: %d links were not given their volume\n", failed);
	}
}

/*
 * A document written as a record of the object. What the record linked
 * to before and what it links to now are compared, and the objects it
 * links to more or less often have their counts moved to match.
 *
 * The record is written whole, from a buffer, rather than a piece at a
 * time: a record half written because the disk filled up is a record
 * that no longer opens anywhere, and a whole write either happens or
 * leaves the old record as it was.
 */
EXPORT ER knl_obj_doc_put( CONST TS_UUID *id, INT recno, T_TAD *doc )
{
	UB	*buf, *was;
	SZ	size = 0, cap, was_len = 0;
	ER	er;

	/* each link says on which volume its object is, in the document as well as in what is written */
	links_fix_doc(doc, id);

	/* how large it comes to, then that much room */
	er = tad_write_mem(doc, NULL, 0, &size);
	if ( er < E_OK && size == 0 ) {
		return er;
	}
	cap = size + 1;
	buf = (UB *)Kmalloc(cap);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	er = tad_write_mem(doc, buf, cap, &size);
	if ( er < E_OK ) {
		Kfree(buf);
		return er;
	}
	/* each link says on which volume its object is, as seen from this one */
	(void)knl_obj_link_fix(&buf, &size, id);
	was = knl_obj_record(id, recno, &was_len);
	er = knl_obj_record_put(id, recno, OB_RT_TAD, 0, buf, size);
	if ( er >= E_OK && !knl_obj_counts(id) ) {
		knl_obj_relink(id, was, was_len, buf, size);
	}
	if ( was != NULL ) {
		Kfree(was);
	}
	Kfree(buf);

	return er;
}
