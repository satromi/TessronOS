/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obcopy.c
 *	A real object copied, with everything it holds (design 16.3.3, 18)
 *
 *	A copy of a real object is a new real object: a new identity, the
 *	same records, the same resources beside them, and metadata of its
 *	own. What it links to is copied as well, so that changing the copy
 *	changes nothing of the original -- a copy whose inner objects are
 *	still the original's is two objects sharing their insides.
 *
 *	Every object of the copy is made first through the object layer,
 *	which gives it its identity and makes the one copying its owner;
 *	then its records are written, xmlTAD as text with every copied
 *	identity changed to the copy's (an identity is 36 letters wherever
 *	it stands, so every other byte stays as it was written), other
 *	records as they are; then its resources; and last its metadata --
 *	the new identity, the name, today's dates, and how many links in
 *	the copy point at it.
 *
 *	A linked object that cannot be copied -- it is not there, or the
 *	copy has grown past what one copy may reach -- has its link taken
 *	out of the copy. A link left pointing at nothing would open nothing.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/obrec.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/tadlnk.h>
#include <ts/conf.h>
#include <ts/sysdef.h>
#include <ts/json.h>
#include <ts/dlog.h>
#include "obj.h"		/* knl_ob_del_sys, T_OBCHG */
#include "obconf.h"
#include "fs/objalias.h"

#define CP_ID_LEN	36		/* letters of an identity */
#define CP_FIRST	32		/* objects the map has room for at first; it grows */
#define CP_CHUNK	( 4 * 1024 * 1024 )	/* bytes of a record copied at a time */

typedef char	CPID[CP_ID_LEN + 1];

/*
 * The objects one copy reaches, as many as there are: the tables grow
 * twice as large when they fill (cp_room, cp_shroom).
 */
typedef struct {
	INT	n, cap;
	TS_UUID	*from;
	TS_UUID	*to;
	CPID	*from_s;
	CPID	*to_s;
	INT	*refs;			/* links in the copy that point here */
	BOOL	*done;			/* it is written */
	BOOL	*bad;			/* it could not be copied */
	BOOL	deep;			/* what is linked to is copied too */

	/* shared, when not deep: what the copy links to, and how often */
	TS_UUID	*shared;
	INT	*nshared;
	INT	nsh, shcap;
} CPMAP;

/* One table of the map made `n` entries of `esz` bytes long, what it held kept */
LOCAL BOOL cp_grow( void **p, INT have, INT n, SZ esz )
{
	void	*nb = Kmalloc((SZ)n * esz);

	if ( nb == NULL ) {
		return FALSE;
	}
	if ( *p != NULL ) {
		knl_memcpy(nb, *p, (SZ)have * esz);
		Kfree(*p);
	}
	*p = nb;
	return TRUE;
}

/* Room for one more object in the map */
LOCAL BOOL cp_room( CPMAP *m )
{
	INT	n = ( m->cap > 0 ) ? m->cap * 2 : CP_FIRST;

	if ( m->n < m->cap ) {
		return TRUE;
	}
	if ( !cp_grow((void **)&m->from, m->n, n, sizeof(TS_UUID))
	  || !cp_grow((void **)&m->to, m->n, n, sizeof(TS_UUID))
	  || !cp_grow((void **)&m->from_s, m->n, n, sizeof(CPID))
	  || !cp_grow((void **)&m->to_s, m->n, n, sizeof(CPID))
	  || !cp_grow((void **)&m->refs, m->n, n, sizeof(INT))
	  || !cp_grow((void **)&m->done, m->n, n, sizeof(BOOL))
	  || !cp_grow((void **)&m->bad, m->n, n, sizeof(BOOL)) ) {
		return FALSE;			/* the tables grown so far keep what they held */
	}
	m->cap = n;
	return TRUE;
}

/* Room for one more shared object */
LOCAL BOOL cp_shroom( CPMAP *m )
{
	INT	n = ( m->shcap > 0 ) ? m->shcap * 2 : CP_FIRST;

	if ( m->nsh < m->shcap ) {
		return TRUE;
	}
	if ( !cp_grow((void **)&m->shared, m->nsh, n, sizeof(TS_UUID))
	  || !cp_grow((void **)&m->nshared, m->nsh, n, sizeof(INT)) ) {
		return FALSE;
	}
	m->shcap = n;
	return TRUE;
}

LOCAL void cp_free( CPMAP *m )
{
	if ( m->from != NULL ) Kfree(m->from);
	if ( m->to != NULL ) Kfree(m->to);
	if ( m->from_s != NULL ) Kfree(m->from_s);
	if ( m->to_s != NULL ) Kfree(m->to_s);
	if ( m->refs != NULL ) Kfree(m->refs);
	if ( m->done != NULL ) Kfree(m->done);
	if ( m->bad != NULL ) Kfree(m->bad);
	if ( m->shared != NULL ) Kfree(m->shared);
	if ( m->nshared != NULL ) Kfree(m->nshared);
	Kfree(m);
}

/* ---------------------------------------------------------------- bytes */

LOCAL SZ cp_strlen( CONST char *s )
{
	SZ	n = 0;

	while ( s[n] != 0 ) {
		n++;
	}

	return n;
}

LOCAL BOOL cp_same( CONST UB *a, CONST char *b, SZ n )
{
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != (UB)b[i] ) {
			return FALSE;
		}
	}

	return TRUE;
}

/*
 * Bytes cut out of a buffer and others put in their place. The buffer
 * is made again, because what goes in need not be as long as what came
 * out.
 */
LOCAL ER cp_splice( UB **p_buf, SZ *p_len, SZ at, SZ cut, CONST UB *ins,
		    SZ ins_len )
{
	UB	*old = *p_buf, *nb;
	SZ	len = *p_len, nlen, i, k = 0;

	nlen = len - cut + ins_len;
	nb = (UB *)Kmalloc(nlen + 1);
	if ( nb == NULL ) {
		return E_NOMEM;
	}
	for ( i = 0; i < at; i++ ) {
		nb[k++] = old[i];
	}
	for ( i = 0; i < ins_len; i++ ) {
		nb[k++] = ins[i];
	}
	for ( i = at + cut; i < len; i++ ) {
		nb[k++] = old[i];
	}
	nb[k] = 0;
	Kfree(old);
	*p_buf = nb;
	*p_len = nlen;

	return E_OK;
}

/* Every place one identity's letters stand, given another's */
LOCAL void cp_swap_id( UB *buf, SZ len, CONST char *from, CONST char *to )
{
	SZ	i;
	INT	k;

	for ( i = 0; i + CP_ID_LEN <= len; i++ ) {
		if ( cp_same(buf + i, from, CP_ID_LEN) ) {
			for ( k = 0; k < CP_ID_LEN; k++ ) {
				buf[i + (SZ)k] = (UB)to[k];
			}
			i += CP_ID_LEN - 1;
		}
	}
}

/* ---------------------------------------------------------------- the map */

LOCAL INT cp_find( CONST CPMAP *m, CONST TS_UUID *id )
{
	INT	i;

	for ( i = 0; i < m->n; i++ ) {
		if ( ts_uuid_cmp(&m->from[i], id) == 0 ) {
			return i;
		}
	}

	return -1;
}

LOCAL INT cp_find_new( CONST CPMAP *m, CONST TS_UUID *id )
{
	INT	i;

	for ( i = 0; i < m->n; i++ ) {
		if ( ts_uuid_cmp(&m->to[i], id) == 0 ) {
			return i;
		}
	}

	return -1;
}

/* ---------------------------------------------------------------- links */

/*
 * The next <link> at or after 'from': where its tag starts and ends,
 * and the identity its id names. The attribute is " id=", with the
 * space: "vobjid=" also ends in id=, and is the link's own identity,
 * not what it points at.
 */
LOCAL BOOL cp_next_link( CONST UB *buf, SZ len, SZ from, SZ *p_start,
			 SZ *p_end, TS_UUID *p_id )
{
	SZ	i, j;

	for ( i = from; i + 5 < len; i++ ) {
		if ( !cp_same(buf + i, "<link", 5)
		  || ( buf[i + 5] != ' ' && buf[i + 5] != '\t'
		    && buf[i + 5] != '\n' && buf[i + 5] != '\r' ) ) {
			continue;
		}
		for ( j = i + 5; j < len && buf[j] != '>'; j++ ) {
			;
		}
		if ( j >= len ) {
			return FALSE;
		}
		*p_start = i;
		*p_end = j + 1;
		{
			SZ	a;
			char	txt[CP_ID_LEN + 1];
			INT	k;

			for ( a = i + 5; a + 5 + CP_ID_LEN < j; a++ ) {
				if ( ( buf[a] == ' ' || buf[a] == '\t'
				    || buf[a] == '\n' || buf[a] == '\r' )
				  && cp_same(buf + a + 1, "id=\"", 4) ) {
					/* past the volume and the machine it names (design 8.3) */
					SZ	o = a + 5 + (SZ)ts_lnk_split(buf + a + 5, (INT)( j - a - 5 ), NULL, NULL);

					if ( o + CP_ID_LEN > j ) {
						break;
					}
					for ( k = 0; k < CP_ID_LEN; k++ ) {
						txt[k] = (char)buf[o + (SZ)k];
					}
					txt[CP_ID_LEN] = 0;
					if ( ts_str_to_uuid(txt, p_id) >= E_OK ) {
						return TRUE;
					}
					break;
				}
			}
		}
		/* a link with no identity to follow: look further on */
		i = j;
	}

	return FALSE;
}

/*
 * The links an applist keeps in the data of its entries (design
 * 11.35.3): those of a record's text, in the applist attributes of its
 * links (JS_APL_XTAD), or those of an object's metadata (JS_APL_META).
 * Each is read as a link of a record is (cp_next_link).
 */
typedef struct {
	TS_UUID	*ids;
	INT	max, n;
} CPAPL;

LOCAL INT cp_apl_id( CONST T_JSAPL *l, void *arg )
{
	CPAPL	*a = (CPAPL *)arg;
	SZ	s, e;
	TS_UUID	id;

	if ( cp_next_link(l->elem, l->elen, 0, &s, &e, &id) ) {
		if ( a->ids != NULL && a->n < a->max ) {
			a->ids[a->n] = id;
		}
		a->n++;
	}
	return 0;
}

LOCAL INT cp_apl_links( CONST UB *buf, SZ len, INT form, TS_UUID *ids, INT max )
{
	CPAPL	a;

	if ( buf == NULL || len <= 0 || len > 0x7FFFFFF0 ) {
		return 0;
	}
	a.ids = ids;
	a.max = ( ids != NULL ) ? max : 0;
	a.n = 0;
	(void)js_apl_links(buf, (INT)len, form, cp_apl_id, &a);
	return a.n;
}

/* Every one of them, in a table of their own (Kfree it): how many, or -1 for no memory */
LOCAL INT cp_apl_all( CONST UB *buf, SZ len, INT form, TS_UUID **p_ids )
{
	INT	n = cp_apl_links(buf, len, form, NULL, 0);

	*p_ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( ( n > 0 ) ? n : 1 ));
	if ( *p_ids == NULL ) {
		return -1;
	}
	return ( n > 0 ) ? cp_apl_links(buf, len, form, *p_ids, n) : 0;
}

/*
 * A link taken out of a record. A link written as one tag goes whole;
 * one with its name between an opening and a closing tag keeps the
 * name, which was words of the record, and loses only the tags.
 */
LOCAL void cp_drop_link( UB **p_buf, SZ *p_len, SZ start, SZ end )
{
	UB	*buf = *p_buf;
	SZ	i;

	if ( end >= 2 && buf[end - 2] == '/' ) {
		cp_splice(p_buf, p_len, start, end - start, NULL, 0);
		return;
	}
	for ( i = end; i + 7 <= *p_len; i++ ) {
		if ( cp_same(buf + i, "</link>", 7) ) {
			cp_splice(p_buf, p_len, i, 7, NULL, 0);
			break;
		}
	}
	cp_splice(p_buf, p_len, start, end - start, NULL, 0);
}

/* ---------------------------------------------------------------- the name */

/* The record's own name, in the <tad> element, made the copy's */
LOCAL ER cp_set_filename( UB **p_buf, SZ *p_len, CONST UB *name )
{
	UB	*buf = *p_buf;
	UB	*esc;
	SZ	i, j, n = 0, k;
	ER	er;

	for ( i = 0; i + 4 < *p_len; i++ ) {
		if ( cp_same(buf + i, "<tad", 4) ) {
			break;
		}
	}
	for ( ; i + 11 < *p_len && buf[i] != '>'; i++ ) {
		if ( cp_same(buf + i, " filename=\"", 11) ) {
			break;
		}
	}
	if ( i + 11 >= *p_len || buf[i] == '>' ) {
		return E_OK;			/* it has none to change */
	}
	i += 11;
	for ( j = i; j < *p_len && buf[j] != '"'; j++ ) {
		;
	}
	/* as long as the escaped name comes to: "&quot;" is the longest, six */
	for ( k = 0; name[k] != 0; k++ ) {
		;
	}
	esc = (UB *)Kmalloc(k * 6 + 1);
	if ( esc == NULL ) {
		return E_NOMEM;
	}
	for ( k = 0; name[k] != 0; k++ ) {
		CONST char	*e = NULL;

		switch ( name[k] ) {
		case '&':	e = "&amp;";	break;
		case '<':	e = "&lt;";	break;
		case '>':	e = "&gt;";	break;
		case '"':	e = "&quot;";	break;
		default:	break;
		}
		if ( e != NULL ) {
			while ( *e != 0 ) {
				esc[n++] = (UB)*e++;
			}
		} else {
			esc[n++] = name[k];
		}
	}
	er = cp_splice(p_buf, p_len, i, j - i, esc, n);
	Kfree(esc);
	return er;
}

/* ---------------------------------------------------------------- metadata */

/* Where the value of a key at the top of the metadata starts, or -1 */
LOCAL INT cp_json_value( CONST UB *buf, SZ len, CONST char *key )
{
	SZ	kl = cp_strlen(key), i, j;
	INT	depth = 0;

	for ( i = 0; i + kl + 2 < len; i++ ) {
		if ( buf[i] == '{' ) {
			depth++;
			continue;
		}
		if ( buf[i] == '}' ) {
			depth--;
			continue;
		}
		if ( depth != 1 || buf[i] != '"'
		  || !cp_same(buf + i + 1, key, kl) || buf[i + 1 + kl] != '"' ) {
			continue;
		}
		for ( j = i + kl + 2; j < len && buf[j] != ':'; j++ ) {
			;
		}
		for ( j++; j < len && ( buf[j] == ' ' || buf[j] == '\t' ); j++ ) {
			;
		}
		return ( j < len ) ? (INT)j : -1;
	}

	return -1;
}

/* How long the value starting there is: a string with its quotes, or up
   to the comma or brace that ends it */
LOCAL SZ cp_json_extent( CONST UB *buf, SZ len, SZ at )
{
	SZ	j = at;

	/* a list or an object: to the bracket that closes it */
	if ( buf[at] == '[' || buf[at] == '{' ) {
		INT	depth = 0;
		BOOL	in_str = FALSE;

		for ( j = at; j < len; j++ ) {
			if ( in_str ) {
				if ( buf[j] == '\\' ) {
					j++;
				} else if ( buf[j] == '"' ) {
					in_str = FALSE;
				}
				continue;
			}
			if ( buf[j] == '"' ) {
				in_str = TRUE;
			} else if ( buf[j] == '[' || buf[j] == '{' ) {
				depth++;
			} else if ( buf[j] == ']' || buf[j] == '}' ) {
				if ( --depth == 0 ) {
					return j + 1 - at;
				}
			}
		}
		return len - at;
	}

	if ( buf[at] == '"' ) {
		for ( j = at + 1; j < len && buf[j] != '"'; j++ ) {
			if ( buf[j] == '\\' ) {
				j++;
			}
		}
		return ( j < len ) ? j + 1 - at : len - at;
	}
	while ( j < len && buf[j] != ',' && buf[j] != '}' && buf[j] != '\n'
	     && buf[j] != '\r' ) {
		j++;
	}
	while ( j > at && ( buf[j - 1] == ' ' || buf[j - 1] == '\t' ) ) {
		j--;
	}

	return j - at;
}

/*
 * A key at the top of the metadata given a new value, written as it is
 * to stand in the file (quotes and all for a string). A key that is not
 * there is put in at the start.
 */
LOCAL ER cp_json_set( UB **p_buf, SZ *p_len, CONST char *key,
		      CONST UB *val, SZ vlen )
{
	INT	at = cp_json_value(*p_buf, *p_len, key);
	UB	*line;
	SZ	n = 0, i, kl;
	ER	er;

	if ( at >= 0 ) {
		return cp_splice(p_buf, p_len, (SZ)at,
				 cp_json_extent(*p_buf, *p_len, (SZ)at), val, vlen);
	}
	for ( i = 0; i < *p_len && (*p_buf)[i] != '{'; i++ ) {
		;
	}
	if ( i >= *p_len ) {
		return E_OBJ;		/* not an object to put a key in */
	}
	kl = cp_strlen(key);
	line = (UB *)Kmalloc(kl + vlen + 12);
	if ( line == NULL ) {
		return E_NOMEM;
	}
	line[n++] = '\n';  line[n++] = ' ';  line[n++] = ' ';
	line[n++] = '"';
	knl_memcpy(line + n, key, kl);  n += kl;
	line[n++] = '"';  line[n++] = ':';  line[n++] = ' ';
	knl_memcpy(line + n, val, vlen);  n += vlen;
	line[n++] = ',';
	er = cp_splice(p_buf, p_len, i + 1, 0, line, n);
	Kfree(line);
	return er;
}

/* A key and its value taken out */
LOCAL void cp_json_drop( UB **p_buf, SZ *p_len, CONST char *key )
{
	INT	at = cp_json_value(*p_buf, *p_len, key);
	SZ	start, end;
	UB	*b = *p_buf;

	if ( at < 0 ) {
		return;
	}
	/* from the quote before the key to the comma after the value */
	start = (SZ)at;
	while ( start > 0 && b[start] != '"' ) {
		start--;
	}
	if ( start > 0 ) {
		start--;
		while ( start > 0 && b[start] != '"' ) {
			start--;
		}
	}
	end = (SZ)at + cp_json_extent(b, *p_len, (SZ)at);
	if ( end < *p_len && b[end] == ',' ) {
		end++;
	} else {
		/* the last key: the comma before it goes instead */
		SZ	c = start;

		while ( c > 0 && ( b[c - 1] == ' ' || b[c - 1] == '\t'
				|| b[c - 1] == '\n' || b[c - 1] == '\r' ) ) {
			c--;
		}
		if ( c > 0 && b[c - 1] == ',' ) {
			start = c - 1;
		}
	}
	cp_splice(p_buf, p_len, start, end - start, NULL, 0);
}

/* A member of the object a top-level member holds, dropped ("tessronos" -> "file") */
LOCAL void cp_json_drop_in( UB **p_buf, SZ *p_len, CONST char *outer, CONST char *key )
{
	INT	at = cp_json_value(*p_buf, *p_len, outer);
	SZ	ext, ilen;
	UB	*inner;

	if ( at < 0 || (*p_buf)[at] != '{' ) {
		return;
	}
	ext = cp_json_extent(*p_buf, *p_len, (SZ)at);
	inner = (UB *)Kmalloc(ext + 1);
	if ( inner == NULL ) {
		return;
	}
	knl_memcpy(inner, *p_buf + at, (INT)ext);
	ilen = ext;
	cp_json_drop(&inner, &ilen, key);
	cp_splice(p_buf, p_len, (SZ)at, ext, inner, ilen);
	Kfree(inner);
}

/* A key given a string value, the whole of it, quoted as JSON quotes one (knl_obj_json_quote) */
LOCAL ER cp_json_set_str( UB **p_buf, SZ *p_len, CONST char *key, CONST UB *s )
{
	SZ	n;
	UB	*q = knl_obj_json_quote_dup(s, -1, &n);
	ER	er;

	if ( q == NULL ) {
		return E_NOMEM;
	}
	er = cp_json_set(p_buf, p_len, key, q, n);
	Kfree(q);
	return er;
}

/* Now, as the metadata writes a time: "2026-09-24T10:03:12.345Z" */
LOCAL SZ cp_now( UB *out )
{
	SYSTIM	tim;
	UD	ms, secs, days;
	D	z, era, doe, yoe, y, doy, mp, d, m;
	INT	hh, mi, ss, ml, i;
	char	txt[32];
	INT	n = 0;

	if ( tk_get_tim(&tim) < E_OK ) {
		tim.hi = 0;
		tim.lo = 0;
	}
	/* system time counts from 1985; the date arithmetic below from 1970 */
	ms = (((UD)(UW)tim.hi << 32) | tim.lo) + 473385600000ULL;
	secs = ms / 1000;
	ml = (INT)( ms % 1000 );
	days = secs / 86400;
	ss = (INT)( secs % 60 );
	mi = (INT)( ( secs / 60 ) % 60 );
	hh = (INT)( ( secs / 3600 ) % 24 );

	/* days since 1970 as a date in the proleptic Gregorian calendar */
	z = (D)days + 719468;
	era = z / 146097;
	doe = z - era * 146097;
	yoe = ( doe - doe / 1460 + doe / 36524 - doe / 146096 ) / 365;
	y = yoe + era * 400;
	doy = doe - ( 365 * yoe + yoe / 4 - yoe / 100 );
	mp = ( 5 * doy + 2 ) / 153;
	d = doy - ( 153 * mp + 2 ) / 5 + 1;
	m = ( mp < 10 ) ? mp + 3 : mp - 9;
	if ( m <= 2 ) {
		y++;
	}

	txt[n++] = '"';
	txt[n++] = (char)( '0' + (INT)( y / 1000 ) % 10 );
	txt[n++] = (char)( '0' + (INT)( y / 100 ) % 10 );
	txt[n++] = (char)( '0' + (INT)( y / 10 ) % 10 );
	txt[n++] = (char)( '0' + (INT)y % 10 );
	txt[n++] = '-';
	txt[n++] = (char)( '0' + (INT)m / 10 );
	txt[n++] = (char)( '0' + (INT)m % 10 );
	txt[n++] = '-';
	txt[n++] = (char)( '0' + (INT)d / 10 );
	txt[n++] = (char)( '0' + (INT)d % 10 );
	txt[n++] = 'T';
	txt[n++] = (char)( '0' + hh / 10 );
	txt[n++] = (char)( '0' + hh % 10 );
	txt[n++] = ':';
	txt[n++] = (char)( '0' + mi / 10 );
	txt[n++] = (char)( '0' + mi % 10 );
	txt[n++] = ':';
	txt[n++] = (char)( '0' + ss / 10 );
	txt[n++] = (char)( '0' + ss % 10 );
	txt[n++] = '.';
	txt[n++] = (char)( '0' + ml / 100 );
	txt[n++] = (char)( '0' + ( ml / 10 ) % 10 );
	txt[n++] = (char)( '0' + ml % 10 );
	txt[n++] = 'Z';
	txt[n++] = '"';
	for ( i = 0; i < n; i++ ) {
		out[i] = (UB)txt[i];
	}

	return (SZ)n;
}

/* ---------------------------------------------------------------- the copy */

LOCAL INT cp_tree( CPMAP *m, CONST TS_UUID *src, BOOL root, CONST UB *name );

/*
 * What the object at map entry 'me' links to, shared by the copy: each
 * shared object is counted, so that it can be told it is linked to once
 * more for every link the copy has to it. FALSE for no memory.
 */
LOCAL BOOL cp_share( CPMAP *m, INT me, CONST TS_UUID *id )
{
	INT	k;

	if ( ts_uuid_cmp(id, &m->from[me]) == 0 ) {
		return TRUE;
	}
	for ( k = 0; k < m->nsh; k++ ) {
		if ( ts_uuid_cmp(&m->shared[k], id) == 0 ) {
			break;
		}
	}
	if ( k == m->nsh ) {
		if ( !cp_shroom(m) ) {
			return FALSE;
		}
		m->shared[k] = *id;
		m->nshared[k] = 0;
		m->nsh++;
	}
	m->nshared[k]++;
	return TRUE;
}

/*
 * The links an applist keeps in its data, of a record's text or of the
 * metadata (form): copied with the object when the copy is deep, shared
 * otherwise, as the links of a record are. One that cannot be copied
 * stays, a link to the original: the data is the program's own, and is
 * not cut. When the copy is deep, those to objects of the copy are
 * counted for them (refs) by the original's identity: the metadata is
 * written last.
 */
LOCAL ER cp_apl_follow( CPMAP *m, INT me, CONST UB *buf, SZ len, INT form, BOOL count )
{
	TS_UUID	*ids;
	INT	n, i, r;
	ER	er = E_OK;

	n = cp_apl_all(buf, len, form, &ids);
	if ( n < 0 ) {
		return E_NOMEM;
	}
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		r = m->deep ? cp_tree(m, &ids[i], FALSE, NULL) : E_NOEXS;
		if ( r == E_NOEXS ) {
			if ( !cp_share(m, me, &ids[i]) ) er = E_NOMEM;
		} else if ( r < 0 ) {
			er = (ER)r;
		} else if ( count && !m->bad[r] ) {
			m->refs[r]++;
		}
	}
	Kfree(ids);
	return er;
}

/*
 * One xmlTAD record of the object at map entry 'me' copied: its links
 * followed and copied first, then every copied identity in it changed to
 * the copy's, then written as the copy's record of the same number.
 */
LOCAL ER cp_record( CPMAP *m, INT me, INT recno, BOOL root, CONST UB *name )
{
	UB	*buf;
	SZ	len = 0, at = 0, s, e;
	TS_UUID	id;
	INT	i, r;
	ER	er;

	buf = knl_obj_record(&m->from[me], recno, &len);
	if ( buf == NULL ) {
		return E_NOEXS;
	}

	/*
	 * What it links to: copied, when the copy is deep, and a link
	 * that cannot be is taken out; otherwise shared, and counted, so
	 * that each shared object can be told it is linked to once more.
	 */
	while ( cp_next_link(buf, len, at, &s, &e, &id) ) {
		if ( !m->deep ) {
			if ( !cp_share(m, me, &id) ) {
				Kfree(buf);
				return E_NOMEM;
			}
			at = e;
			continue;
		}
		r = cp_tree(m, &id, FALSE, NULL);
		if ( r == E_NOEXS ) {
			/* not an object that can be copied (gone, or not kept
			   on a volume): the link is taken out of the copy */
			cp_drop_link(&buf, &len, s, e);
			at = s;
			continue;
		}
		if ( r < 0 ) {
			Kfree(buf);
			return (ER)r;		/* the copy as a whole fails */
		}
		at = e;
	}
	/* and what the applists of its links keep in their data */
	er = cp_apl_follow(m, me, buf, len, JS_APL_XTAD, FALSE);
	if ( er < E_OK ) {
		Kfree(buf);
		return er;
	}

	/* every identity the copy has made, changed to its copy's */
	for ( i = 0; i < m->n; i++ ) {
		if ( !m->bad[i] ) {
			cp_swap_id(buf, len, m->from_s[i], m->to_s[i]);
		}
	}
	if ( root && name != NULL ) {
		er = cp_set_filename(&buf, &len, name);
		if ( er < E_OK ) {
			DLOG(OB, (UB *)"om: no memory for the copy's name in its record\n");
			Kfree(buf);
			return er;
		}
	}

	/* how many links in the copy point at each object of the copy */
	at = 0;
	while ( cp_next_link(buf, len, at, &s, &e, &id) ) {
		INT	k = cp_find_new(m, &id);

		if ( k >= 0 ) {
			m->refs[k]++;
		}
		at = e;
	}
	{
		TS_UUID	*ids;
		INT	n = cp_apl_all(buf, len, JS_APL_XTAD, &ids), k;

		if ( n < 0 ) {
			Kfree(buf);
			return E_NOMEM;
		}
		for ( i = 0; i < n; i++ ) {
			k = cp_find_new(m, &ids[i]);
			if ( k >= 0 ) m->refs[k]++;
		}
		Kfree(ids);
	}

	/* the copy may be on another volume: where each link says its object is, made right */
	(void)knl_obj_link_fix(&buf, &len, &m->to[me]);
	er = knl_obj_record_put(&m->to[me], recno, OB_RT_TAD, 0, buf, len);
	Kfree(buf);

	return er;
}

/*
 * A record that is not xmlTAD: the same bytes, the same type. It goes
 * across a piece at a time, so that a record of any size is copied
 * without being held whole; the pieces are as large as CP_CHUNK, each
 * one write of the copy (each made durable when it returns).
 */
LOCAL ER cp_bytes( CPMAP *m, INT me, CONST T_OBREC *rec )
{
	T_OBREC	*dr;
	UB	*buf = NULL;
	SZ	chunk = CP_CHUNK, got, put;
	D	at = 0;
	INT	cnt, n;
	ID	sk, dk;
	ER	er;

	/* the original read in pieces as one version, no writer between; the copy not read half made */
	sk = ob_opn_obj(&m->from[me], OB_OP_READ | OB_O_WEXCL);
	if ( sk < E_OK ) {
		return (ER)sk;
	}
	dk = ob_opn_obj(&m->to[me], OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRRD | OB_O_EXCL);
	if ( dk < E_OK ) {
		ob_cls_obj(sk);
		return (ER)dk;
	}
	/* the copy's record: the next one, added with the original's type,
	   or one it has already, emptied */
	cnt = knl_obj_key_records_all(dk, &dr);
	er = ( cnt < 0 ) ? (ER)cnt : E_OK;
	if ( cnt >= 0 ) Kfree(dr);
	if ( er >= E_OK ) {
		if ( rec->recno == cnt ) {
			er = ob_apd_rec(dk, rec->rt, rec->sub, &n);
		} else if ( rec->recno < cnt ) {
			er = ob_trn_rec(dk, rec->recno, 0);
		} else {
			er = E_PAR;
		}
	}
	if ( (UD)chunk > rec->size ) chunk = ( rec->size > 4096 ) ? (SZ)rec->size : 4096;
	while ( er >= E_OK && ( buf = (UB *)Kmalloc(chunk) ) == NULL && chunk > 65536 ) {
		chunk /= 2;			/* short of memory: smaller pieces */
	}
	if ( er >= E_OK && buf == NULL ) er = E_NOMEM;
	while ( er >= E_OK ) {
		got = 0;
		er = ob_rea_rec(sk, rec->recno, at, buf, chunk, &got);
		if ( er < E_OK || got <= 0 ) break;
		put = 0;
		er = ob_wri_rec(dk, rec->recno, at, buf, got, &put);
		if ( er >= E_OK && put != got ) er = E_IO;
		at += got;
		if ( got < chunk ) break;
	}
	if ( buf != NULL ) Kfree(buf);
	ob_cls_obj(dk);
	ob_cls_obj(sk);

	return er;
}

/*
 * The resources beside the records, the same bytes under the copy:
 * every one of them, the list of names asked for as long as it is.
 */
LOCAL ER cp_resources( CPMAP *m, INT me )
{
	UB	*names = NULL;
	INT	cnt = 0, k, at = 0;
	ID	key;
	ER	er;

	key = ob_opn_obj(&m->from[me], OB_OP_ATRRD);
	if ( key < E_OK ) {
		return (ER)key;
	}
	er = ob_lst_res(key, NULL, 0, &cnt);		/* the room all the names take */
	if ( er >= E_OK && cnt > 0 ) {
		SZ	room = ( er > 0 ) ? (SZ)er : (SZ)cnt * OB_RES_NAME;

		names = (UB *)Kmalloc(room);
		er = ( names == NULL ) ? E_NOMEM : ob_lst_res(key, names, room, &cnt);
	}
	ob_cls_obj(key);
	if ( er == E_NOSPT ) {
		er = E_OK;			/* a store that keeps none */
		cnt = 0;
	}
	for ( k = 0; k < cnt && er >= E_OK; k++ ) {
		CONST UB	*nm = names + at;
		UB		*data;
		SZ		size = 0;
		INT		l = 0;

		while ( nm[l] != 0 ) l++;
		at += l + 1;
		if ( nm[0] == '.' ) {
			continue;		/* the icon: made with the object (cp_make) */
		}
		data = knl_obj_res(&m->from[me], nm, &size);
		if ( data == NULL ) {
			er = E_NOMEM;
			break;
		}
		er = knl_obj_res_put(&m->to[me], nm, data, size);
		Kfree(data);
	}
	if ( names != NULL ) Kfree(names);
	return er;
}

/*
 * The object the copy of 'src' will be: made now, with the original's
 * metadata, so that it has its identity before any record that links to
 * it is written. It counts as linked to by nothing until the copy is
 * done, so that a copy that fails can take it away again.
 */
LOCAL ER cp_make( CPMAP *m, INT me )
{
	T_OBCRE	c;
	UB	*meta, zero = '0';
	SZ	len = 0;
	ER	er;

	meta = knl_obj_meta(&m->from[me], &len);
	if ( meta == NULL ) {
		return E_NOEXS;
	}
	cp_json_set(&meta, &len, "refCount", &zero, 1);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = meta;
	c.jsonsz = len;
	c.near = m->from[me];		/* on the original's volume */
	/* and its icon, as its metadata: made with it */
	c.icon = knl_obj_icon(&m->from[me], &c.iconsz);
	er = ob_cre_obj(&c, &m->to[me]);
	if ( er == E_PAR && c.icon != NULL ) {
		/* an icon that is not one (a store that did not look) is left behind */
		Kfree((void *)c.icon);
		c.icon = NULL;
		c.iconsz = 0;
		er = ob_cre_obj(&c, &m->to[me]);
	}
	Kfree(meta);
	if ( c.icon != NULL ) {
		Kfree((void *)c.icon);
	}
	if ( er < E_OK ) {
		return er;
	}
	return ( ts_uuid_to_str(&m->to[me], m->to_s[me], CP_ID_LEN + 1) >= E_OK )
	       ? E_OK : E_OBJ;
}

/*
 * One object and everything it links to, copied. Answers its place in
 * the map, or an error. An object met again -- two links to it, or a
 * link back to something the copy is already inside -- is the copy
 * already made, which is what keeps a loop of links from copying for
 * ever.
 */
LOCAL INT cp_tree( CPMAP *m, CONST TS_UUID *src, BOOL root, CONST UB *name )
{
	T_OBREC	*rec;
	T_OBREF	r;
	INT	me, i, n, got = 0;
	ER	er;

	me = cp_find(m, src);
	if ( me >= 0 ) {
		return m->bad[me] ? E_NOEXS : me;
	}
	if ( !cp_room(m) ) {
		return E_NOMEM;
	}
	/* only what is kept on a volume is copied */
	if ( ob_ref_obj(src, &r) < E_OK || r.type != OB_T_STORAGE || r.sub != OB_S_FILE ) {
		return E_NOEXS;
	}
	me = m->n;
	m->from[me] = *src;
	if ( ts_uuid_to_str(src, m->from_s[me], CP_ID_LEN + 1) < E_OK ) {
		return E_PAR;
	}
	m->refs[me] = 0;
	m->done[me] = FALSE;
	m->bad[me] = FALSE;
	if ( cp_make(m, me) < E_OK ) {
		return E_NOEXS;
	}
	m->n++;

	/* every record, however many: one that cannot be copied fails the
	   copy, which is then taken away, rather than leaving it short */
	n = knl_obj_records_all(src, &rec);
	er = ( n < 0 ) ? (ER)n : E_OK;
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		er = ( rec[i].rt == OB_RT_TAD )
		   ? cp_record(m, me, rec[i].recno, root, name)
		   : cp_bytes(m, me, &rec[i]);
		if ( er >= E_OK ) got++;
	}
	if ( n >= 0 ) Kfree(rec);
	if ( er >= E_OK ) {
		er = cp_resources(m, me);
	}
	/* what the applist of its metadata keeps in its data (design 11.35.3) */
	if ( er >= E_OK ) {
		UB	*meta;
		SZ	mlen = 0;

		meta = knl_obj_meta(src, &mlen);
		if ( meta != NULL ) {
			er = cp_apl_follow(m, me, meta, mlen, JS_APL_META, TRUE);
			Kfree(meta);
		}
	}
	if ( er < E_OK || got == 0 ) {
		m->bad[me] = TRUE;	/* met again, it is still not there */
		(void)ob_del_obj(&m->to[me]);
		return ( er < E_OK && er != E_NOEXS ) ? (INT)er : E_NOEXS;
	}
	m->done[me] = TRUE;

	return me;
}

LOCAL INT cp_apl_vol_fix( UB **p_buf, SZ *p_len, INT form, CONST TS_UUID *host );

typedef struct {
	CPMAP	*m;
	UB	*buf;
} CPSWAP;

/*
 * A link in the data of an applist pointed at the copy of what it
 * pointed at, in place: the identity is 36 letters, past the volume and
 * the machine the id may name.
 */
LOCAL INT cp_apl_swap( CONST T_JSAPL *l, void *arg )
{
	CPSWAP	*w = (CPSWAP *)arg;
	SZ	s, e;
	TS_UUID	id;
	INT	k, at, q;

	if ( l->id_at < 0 || !l->id_plain || !cp_next_link(l->elem, l->elen, 0, &s, &e, &id) ) {
		return 0;
	}
	k = cp_find(w->m, &id);
	if ( k < 0 || w->m->bad[k] ) {
		return 0;
	}
	at = l->id_at + ts_lnk_split(w->buf + l->id_at, l->id_len, NULL, NULL);
	if ( at + CP_ID_LEN > l->id_at + l->id_len ) {
		return 0;
	}
	for ( q = 0; q < CP_ID_LEN; q++ ) {
		w->buf[at + q] = (UB)w->m->to_s[k][q];
	}
	return 0;
}

/*
 * The metadata written as it is given, through the object layer: the
 * links its applist keeps in its data are among those the copy counts
 * itself (cp_meta), so the counts are not moved for them
 * (knl_obj_meta_put moves them).
 */
LOCAL ER cp_meta_write( CONST TS_UUID *id, CONST UB *buf, SZ size )
{
	ID	key;
	ER	er;

	key = ob_opn_obj(id, OB_OP_ATRRD | OB_OP_ATRWR);
	if ( key < E_OK ) {
		return (ER)key;
	}
	er = ob_set_atr(key, buf, size);
	ob_cls_obj(key);
	return er;
}

/*
 * The metadata of one object of the copy: the copy's identity, name and
 * dates, and the count of links to it. What the original's metadata
 * says about who may reach it over a network or a port is not carried:
 * that was given to the original, not to whatever is made from it.
 */
LOCAL ER cp_meta( CPMAP *m, INT me, BOOL root, CONST UB *name )
{
	UB	*buf, val[CP_ID_LEN + 40];	/* an identity or a time, quoted */
	SZ	len = 0, n;
	ER	er;
	INT	refs = m->refs[me];
	INT	i;

	buf = knl_obj_meta(&m->to[me], &len);
	if ( buf == NULL ) {
		return E_NOEXS;
	}
	n = 0;
	val[n++] = '"';
	for ( i = 0; i < CP_ID_LEN; i++ ) {
		val[n++] = (UB)m->to_s[me][i];
	}
	val[n++] = '"';
	cp_json_set(&buf, &len, "realId", val, n);
	/* the links in the data of its applist: to the copies, and saying on which volume (design 11.35.3) */
	{
		CPSWAP	w;

		w.m = m;
		w.buf = buf;
		(void)js_apl_links(buf, (INT)len, JS_APL_META, cp_apl_swap, &w);
	}
	(void)cp_apl_vol_fix(&buf, &len, JS_APL_META, &m->to[me]);
	if ( root && name != NULL ) {
		er = cp_json_set_str(&buf, &len, "name", name);
		if ( er < E_OK ) {
			DLOG(OB, (UB *)"om: the copy's name was not written (%d)\n", er);
			Kfree(buf);
			return er;
		}
	}
	/*
	 * An object inside the copy is linked to from the copy. The root is
	 * linked to by nothing yet: the link the caller puts to it counts
	 * when the record it goes in is saved, as every link does.
	 */
	if ( refs <= 0 && !root ) {
		refs = 1;
	}
	if ( refs < 0 ) {
		refs = 0;
	}
	n = cp_now(val);
	cp_json_set(&buf, &len, "makeDate", val, n);
	cp_json_set(&buf, &len, "updateDate", val, n);
	cp_json_set(&buf, &len, "accessDate", val, n);
	cp_json_drop(&buf, &len, "networkGrants");
	cp_json_drop(&buf, &len, "serialPorts");
	/* the file an import made the original from is the original's, not the copy's */
	cp_json_drop_in(&buf, &len, "tessronos", "file");

	er = cp_meta_write(&m->to[me], buf, len);
	Kfree(buf);

	/*
	 * The count is the volume's to keep, not a member the text can set:
	 * set as what the links in the copy come to, in one hold of the
	 * volume's lock; the shared ones are counted after. A store that
	 * counts the links itself has counted them as the records were written.
	 */
	if ( er >= E_OK && !knl_obj_counts(&m->to[me]) ) {
		er = knl_ob_set_ref(&m->to[me], refs);
	}
	return er;
}

/* An object that is linked to 'more' times more than it was (never below nought) */
LOCAL void cp_bump( CONST TS_UUID *id, INT more )
{
	for ( ; more > 0; more-- ) {
		if ( ob_lnk_obj(id) < E_OK ) break;
	}
	for ( ; more < 0; more++ ) {
		if ( ob_unl_obj(id) < E_OK ) break;
	}
}

EXPORT ER knl_obj_copy( CONST TS_UUID *src, CONST UB *name, BOOL deep,
			TS_UUID *p_new )
{
	CPMAP	*m;
	INT	root, i;
	ER	er = E_OK;

	if ( src == NULL || p_new == NULL ) {
		return E_PAR;
	}
	m = (CPMAP *)Kmalloc(sizeof(CPMAP));
	if ( m == NULL ) {
		return E_NOMEM;
	}
	knl_memset(m, 0, sizeof(*m));
	m->deep = deep;
	root = cp_tree(m, src, TRUE, name);
	if ( root < 0 ) {
		/* what was made on the way is taken away again */
		for ( i = 0; i < m->n; i++ ) {
			if ( !m->bad[i] ) {
				(void)ob_del_obj(&m->to[i]);
			}
		}
		cp_free(m);
		return (ER)root;
	}
	/* the metadata last, when every link to every object is counted */
	for ( i = 0; i < m->n; i++ ) {
		if ( m->done[i] ) {
			ER	e = cp_meta(m, i, (BOOL)( i == root ), name);

			if ( e < E_OK && i == root ) {
				er = e;
			}
		}
	}
	for ( i = 0; i < m->nsh && !knl_obj_counts(&m->to[root]); i++ ) {
		cp_bump(&m->shared[i], m->nshared[i]);
	}
	*p_new = m->to[root];
	cp_free(m);

	return er;
}

/* ---------------------------------------------------------------- references */

/*
 * How many links point at each object is kept in its metadata as
 * refCount, moved through the object layer (ob_lnk_obj, ob_unl_obj). It
 * is kept right by counting where links come and go: a record written
 * back is compared with what was there, and each object gains or loses
 * what it gained or lost in that record; an object thrown away takes its
 * links with it. An object no link points at any more is a 屑実身:
 * nothing reaches it, and only the list of such objects can bring it
 * back or throw it away for good.
 *
 * The count can still go wrong -- a record changed outside this system,
 * or a machine stopped between one write and the next -- so it can also
 * be counted again from nothing: every record read, every link in it
 * counted.
 */

/* The name ユーザ環境設定 gave the user the caller acts for, in memory of its own; NULL for none */
LOCAL UB *user_conf_name( void )
{
	UB	*text = NULL;
	char	*v;
	INT	len;

	len = knl_conf_text_of(SYSROLE_CONF_USER, SYSDEF_CONF_USER, &text);
	if ( len < 0 ) {
		return NULL;
	}
	v = knl_conf_dup(text, len, CF_USER_NAME);
	Kfree(text);
	if ( v != NULL && v[0] == 0 ) {
		Kfree(v);
		v = NULL;
	}
	return (UB *)v;
}

/*
 * The maker of an object set to the user the caller acts for (a new
 * object made from a template is the user's, not the template's maker's).
 * Nothing is changed when the caller acts for no named user.
 */
LOCAL ER set_maker_locked( CONST TS_UUID *id )
{
	T_OBCRD	*crd;
	UB	*name = NULL, *buf;
	SZ	len = 0;
	ER	er;

	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( crd == NULL ) {
		return E_NOMEM;
	}
	er = ob_get_crd(crd);
	if ( er >= E_OK ) {
		name = knl_obj_name_dup(&crd->user);
		if ( name == NULL ) name = user_conf_name();	/* a user with no object of its own */
		if ( name == NULL ) er = E_NOEXS;
	}
	Kfree(crd);
	if ( er < E_OK ) {
		return er;
	}
	buf = knl_obj_meta(id, &len);
	if ( buf == NULL ) {
		Kfree(name);
		return E_NOEXS;
	}
	er = cp_json_set_str(&buf, &len, "maker", name);
	Kfree(name);
	if ( er >= E_OK ) {
		er = knl_obj_meta_put(id, buf, len);
	}
	Kfree(buf);
	return er;
}

EXPORT ER knl_obj_set_maker( CONST TS_UUID *id )
{
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	er = knl_obj_lock(id);
	if ( er >= E_OK ) {
		er = set_maker_locked(id);
		knl_obj_unlock(id);
	}
	return er;
}

EXPORT BOOL knl_obj_counts( CONST TS_UUID *id )
{
	T_OBREF	r;

	return (BOOL)( id != NULL && ob_ref_obj(id, &r) >= E_OK
		    && ( r.flags & OB_F_AUTOREF ) != 0 );
}

/* An object's count moved by 'more'. It never goes below nought */
EXPORT void knl_obj_bump( CONST TS_UUID *id, INT more )
{
	if ( id != NULL && more != 0 ) {
		cp_bump(id, more);
	}
}

/* An object's count as its metadata gives it; -1 when it has none */
EXPORT INT knl_obj_refs( CONST TS_UUID *id )
{
	UB	*buf;
	SZ	len = 0, j;
	INT	at, refs = 0;

	if ( id == NULL ) {
		return -1;
	}
	buf = knl_obj_meta(id, &len);
	if ( buf == NULL ) {
		return -1;
	}
	at = cp_json_value(buf, len, "refCount");
	if ( at < 0 ) {
		Kfree(buf);
		return -1;
	}
	for ( j = (SZ)at; j < len && buf[j] >= '0' && buf[j] <= '9'; j++ ) {
		refs = refs * 10 + ( buf[j] - '0' );
	}
	Kfree(buf);

	return refs;
}

/*
 * The objects the links of a record point at, one for every link --
 * an object linked to twice is there twice. At most 'max' are given;
 * what comes back is how many there were.
 */
EXPORT INT knl_obj_links( CONST UB *buf, SZ len, TS_UUID *ids, INT max )
{
	SZ	at = 0, s, e;
	TS_UUID	id;
	INT	n = 0;

	if ( buf == NULL ) {
		return 0;
	}
	while ( cp_next_link(buf, len, at, &s, &e, &id) ) {
		if ( ids != NULL && n < max ) {
			ids[n] = id;
		}
		n++;
		at = e;
	}
	/* and those the applists of its links keep in their data (design 11.35.3) */
	n += cp_apl_links(buf, len, JS_APL_XTAD, ( ids != NULL && n < max ) ? ids + n : NULL,
			  ( ids != NULL && n < max ) ? max - n : 0);

	return n;
}

/* The links of a record's text, every one, in a table of their own (Kfree it): how many, or -1 for no memory */
LOCAL INT links_all( CONST UB *buf, SZ len, TS_UUID **p_ids )
{
	INT	n = knl_obj_links(buf, len, NULL, 0);

	*p_ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)( ( n > 0 ) ? n : 1 ));
	if ( *p_ids == NULL ) {
		return -1;
	}
	return ( n > 0 ) ? knl_obj_links(buf, len, *p_ids, n) : 0;
}

/*
 * A record's text replaced: every object gains the links to it that
 * the new text has and the old did not, and loses those it had and has
 * no more. Either text may be missing -- a record written for the first
 * time, or one thrown away.
 */
LOCAL void relink_texts( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
			 SZ now_len, BOOL meta )
{
	TS_UUID	*a, *b, hv, tv;
	INT	na, nb, i, k;
	BOOL	known;

	/* every link of both texts, however many: a count left short would let an object go */
	na = meta ? cp_apl_all(was, was_len, JS_APL_META, &a) : links_all(was, was_len, &a);
	nb = meta ? cp_apl_all(now, now_len, JS_APL_META, &b) : links_all(now, now_len, &b);
	if ( na < 0 || nb < 0 ) {
		DLOG(OB, (UB *)"om: no memory to count the links of a record: the counts are as they were\n");
		if ( a != NULL ) Kfree(a);
		if ( b != NULL ) Kfree(b);
		return;
	}

	/* what the two have in common cancels, one link against one */
	for ( i = 0; i < na; i++ ) {
		for ( k = 0; k < nb; k++ ) {
			if ( ts_uuid_cmp(&a[i], &b[k]) == 0 ) {
				b[k] = b[--nb];
				a[i] = a[--na];
				i--;
				break;
			}
		}
	}
	/*
	 * A link to an object of another volume is not counted here (design
	 * 8.3): the count of an object is the links to it on its own
	 * volume, which is what the check of a volume counts as well. That
	 * volume keeps a record of it instead (knl_obxref_move), which its
	 * count takes in.
	 */
	known = (BOOL)( host != NULL && knl_obfile_vuuid_of(host, &hv) >= E_OK );
	for ( i = 0; i < na; i++ ) {
		if ( !known || knl_obfile_vuuid_of(&a[i], &tv) < E_OK || ts_uuid_cmp(&tv, &hv) == 0 ) {
			cp_bump(&a[i], -1);
			if ( !meta && host != NULL ) knl_objal_note(host, &a[i]);	/* the box's second names of it go too */
		} else {
			(void)knl_obxref_move(&hv, host, &a[i], -1);
		}
	}
	for ( k = 0; k < nb; k++ ) {
		if ( !known || knl_obfile_vuuid_of(&b[k], &tv) < E_OK || ts_uuid_cmp(&tv, &hv) == 0 ) {
			cp_bump(&b[k], 1);
		} else {
			(void)knl_obxref_move(&hv, host, &b[k], 1);
		}
	}
	Kfree(a);
	Kfree(b);
}

EXPORT void knl_obj_relink( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
			    SZ now_len )
{
	relink_texts(host, was, was_len, now, now_len, FALSE);
}

/* The same for the links the applist of host's metadata keeps in its data (design 11.35.3) */
EXPORT void knl_obj_meta_relink( CONST TS_UUID *host, CONST UB *was, SZ was_len, CONST UB *now,
				 SZ now_len )
{
	relink_texts(host, was, was_len, now, now_len, TRUE);
}

/*
 * The ids of the links of an xmlTAD text made to say where their objects
 * are as seen from the object 'host' the text is a record of (design
 * 8.3): an object of the same volume by its UUID alone, one of another
 * volume with that volume's UUID before it. A link whose object is on
 * no volume attached is left as it is, and so is one that names another
 * machine. The text is made again when it changes (*p_buf is then a new
 * one, the old freed). Answers how many were changed, or an error.
 */
LOCAL ER cp_vol_of( CONST TS_UUID *obj, TS_UUID *p_vol, void *arg )
{
	/* an object of the record's own volume first: another machine's system volume holds the system's UUIDs */
	return knl_obfile_vuuid_near(obj, (CONST TS_UUID *)arg, p_vol);
}

EXPORT INT knl_obj_link_fix( UB **p_buf, SZ *p_len, CONST TS_UUID *host )
{
	UB	*nb;
	SZ	nlen;
	TS_UUID	hv, mine;
	INT	n = 0;

	if ( *p_buf == NULL || host == NULL || knl_obfile_vuuid_of(host, &hv) < E_OK ) {
		return 0;
	}
	if ( knl_obfile_machine(&mine) < E_OK ) {
		knl_memset(&mine, 0, sizeof(mine));
	}
	nb = (UB *)Kmalloc(tad_lnk_vol_room(*p_buf, *p_len));
	if ( nb == NULL ) {
		return E_NOMEM;
	}
	nlen = tad_lnk_vol_fix(*p_buf, *p_len, nb, &hv, &mine, cp_vol_of, &hv, &n);
	if ( n == 0 ) {
		Kfree(nb);
	} else {
		Kfree(*p_buf);
		*p_buf = nb;
		*p_len = nlen;
	}
	/* and the links the applists of its links keep in their data (design 11.35.3) */
	return n + cp_apl_vol_fix(p_buf, p_len, JS_APL_XTAD, host);
}

/*
 * The links in the data of an applist made to say where their objects
 * are, as knl_obj_link_fix makes those of a record: each id taken alone into
 * a link of its own and fixed with the same source (tad_lnk_vol_fix),
 * then put back where it stood. An id written with an escape in it is
 * left as it is. Answers how many changed.
 */
typedef struct {
	SZ	at, len;		/* where the id's value stands, and its length */
	UB	id[3 * TS_LNK_PART + 16];	/* what it becomes */
	INT	idlen;
} CPFIX;

#define CP_FIX_ID	( 3 * TS_LNK_PART + 8 )	/* the longest id looked at: machine, volume, object, record */

typedef struct {
	CONST UB	*text;
	CPFIX		*f;		/* NULL: only counted */
	INT		n, max;
	CONST TS_UUID	*hv, *mine;
} CPFIXS;

LOCAL INT cp_apl_fix_one( CONST T_JSAPL *l, void *arg )
{
	CPFIXS		*x = (CPFIXS *)arg;
	CONST char	*head = "<link id=\"";
	UB		in[CP_FIX_ID + 16], out[CP_FIX_ID + TS_LNK_PART + 16];
	SZ		n = 0, o, e;
	INT		changed = 0, k;

	if ( l->id_at < 0 || !l->id_plain || l->id_len <= 0 || l->id_len > CP_FIX_ID ) {
		return 0;
	}
	if ( x->f == NULL ) {
		x->n++;
		return 0;
	}
	if ( x->n >= x->max ) {
		return 0;
	}
	for ( k = 0; head[k] != 0; k++ ) in[n++] = (UB)head[k];
	for ( k = 0; k < l->id_len; k++ ) in[n++] = x->text[l->id_at + k];
	in[n++] = '"';
	in[n++] = '/';
	in[n++] = '>';
	if ( tad_lnk_vol_room(in, n) > (SZ)sizeof(out) ) {
		return 0;
	}
	(void)tad_lnk_vol_fix(in, n, out, x->hv, x->mine, cp_vol_of, (void *)x->hv, &changed);
	if ( changed == 0 ) {
		return 0;
	}
	/* the id it became: from past the head to its closing quote */
	o = 10;
	for ( e = o; out[e] != 0 && out[e] != '"'; e++ ) ;
	if ( out[e] != '"' || e - o > (SZ)sizeof(x->f[0].id) ) {
		return 0;
	}
	x->f[x->n].at = l->id_at;
	x->f[x->n].len = l->id_len;
	x->f[x->n].idlen = (INT)( e - o );
	knl_memcpy(x->f[x->n].id, out + o, (INT)( e - o ));
	x->n++;
	return 0;
}

LOCAL INT cp_apl_vol_fix( UB **p_buf, SZ *p_len, INT form, CONST TS_UUID *host )
{
	CPFIXS	x;
	TS_UUID	hv, mine;
	UB	*nb, *b = *p_buf;
	SZ	len = *p_len, nlen, at, k;
	INT	i, q;

	if ( b == NULL || host == NULL || len <= 0 || len > 0x7FFFFFF0
	  || knl_obfile_vuuid_of(host, &hv) < E_OK ) {
		return 0;
	}
	if ( knl_obfile_machine(&mine) < E_OK ) {
		knl_memset(&mine, 0, sizeof(mine));
	}
	knl_memset(&x, 0, sizeof(x));
	x.text = b;
	x.hv = &hv;
	x.mine = &mine;
	(void)js_apl_links(b, (INT)len, form, cp_apl_fix_one, &x);
	if ( x.n == 0 ) {
		return 0;
	}
	x.max = x.n;
	x.n = 0;
	x.f = (CPFIX *)Kmalloc(sizeof(CPFIX) * (SZ)x.max);
	if ( x.f == NULL ) {
		return 0;
	}
	(void)js_apl_links(b, (INT)len, form, cp_apl_fix_one, &x);
	if ( x.n == 0 ) {
		Kfree(x.f);
		return 0;
	}
	/* the text again, each id in its place given what it became: they come in the order they stand */
	nlen = len;
	for ( i = 0; i < x.n; i++ ) nlen += (SZ)x.f[i].idlen - x.f[i].len;
	nb = (UB *)Kmalloc(nlen + 1);
	if ( nb == NULL ) {
		Kfree(x.f);
		return 0;
	}
	for ( at = 0, k = 0, i = 0; at < len; ) {
		if ( i < x.n && at == x.f[i].at ) {
			for ( q = 0; q < x.f[i].idlen; q++ ) nb[k++] = x.f[i].id[q];
			at += x.f[i].len;
			i++;
		} else {
			nb[k++] = b[at++];
		}
	}
	nb[k] = 0;
	Kfree(x.f);
	Kfree(*p_buf);
	*p_buf = nb;
	*p_len = k;
	return x.n;
}

/*
 * Every object kept on the volumes, as the object layer lists them. At
 * most 'max' are given; what comes back is how many there are.
 */
EXPORT INT knl_obj_objects( TS_UUID *ids, INT max )
{
	TS_UUID	page[32];
	TS_UUID	last;
	INT	n = 0, cnt, i;
	BOOL	first = TRUE;

	for (;;) {
		if ( ob_lst_obj(OB_T_STORAGE, OB_S_FILE, first ? NULL : &last,
				page, 32, &cnt) < E_OK || cnt <= 0 ) {
			break;
		}
		for ( i = 0; i < cnt; i++ ) {
			if ( ids != NULL && n < max ) {
				ids[n] = page[i];
			}
			n++;
		}
		last = page[cnt - 1];
		first = FALSE;
		if ( cnt < 32 ) {
			break;
		}
	}
	return n;
}

/*
 * An object thrown away for good, with everything beside its records.
 * What its records linked to is linked to that much less. What the
 * store holds of it in memory is let go first.
 */
/*
 * The links of an object's records and of its metadata's applist
 * taken away from the counts of what they point at (gone), or given
 * back to them (!gone), for a store that does not count them itself
 */
LOCAL void delete_relink( CONST TS_UUID *id, BOOL gone )
{
	T_OBREC	*rec;
	INT	n, i;
	SZ	len;
	UB	*buf;

	if ( knl_obj_counts(id) ) {
		return;				/* the native store moves them as the object goes or stays */
	}
	n = knl_obj_records_all(id, &rec);
	for ( i = 0; i < n; i++ ) {
		if ( rec[i].rt != OB_RT_TAD ) continue;
		len = 0;
		buf = knl_obj_record(id, rec[i].recno, &len);
		if ( buf != NULL ) {
			if ( gone ) knl_obj_relink(id, buf, len, NULL, 0);
			else knl_obj_relink(id, NULL, 0, buf, len);
			Kfree(buf);
		}
	}
	if ( n >= 0 ) Kfree(rec);
	len = 0;
	buf = knl_obj_meta(id, &len);
	if ( buf != NULL ) {
		if ( gone ) knl_obj_meta_relink(id, buf, len, NULL, 0);
		else knl_obj_meta_relink(id, NULL, 0, buf, len);
		Kfree(buf);
	}
}

/*
 * An object nothing links to deleted: what its records link to loses
 * those links, the holds on it are let go, and the object goes. When it
 * does not go (no right to delete it, it says it may not go, a fault of
 * the medium), every count is put back as it was, so that a failed
 * deletion leaves no object with a count too low. One that something
 * still links to is not deleted (E_OBJ). sys: judged with the system's
 * rights (knl_ob_del_sys) instead of the caller's.
 */
LOCAL ER store_delete( CONST TS_UUID *id, BOOL sys )
{
	CONST T_OBCHG	*c = knl_obchg();
	INT	held = 0, refs;
	ER	er;

	if ( id == NULL ) {
		return E_PAR;
	}
	refs = knl_obj_refs(id);
	if ( refs < 0 ) {
		T_OBREF	r;

		if ( ob_ref_obj(id, &r) < E_OK ) {
			return E_NOEXS;
		}
	}
	if ( c != NULL ) c->gone(id);
	delete_relink(id, TRUE);
	/* the holds: the count of a 屑実身 is its holds alone */
	while ( ob_unl_obj(id) >= E_OK ) held++;
	if ( refs > held ) {
		er = E_OBJ;			/* links counted besides the holds */
	} else {
		er = sys ? knl_ob_del_sys(id) : ob_del_obj(id);
	}
	if ( er < E_OK ) {
		for ( ; held > 0; held-- ) {
			if ( ob_lnk_obj(id) < E_OK ) break;
		}
		delete_relink(id, FALSE);
	}
	return er;
}

EXPORT ER knl_obj_delete( CONST TS_UUID *id )
{
	return store_delete(id, FALSE);
}

EXPORT ER knl_obj_delete_sys( CONST TS_UUID *id )
{
	return store_delete(id, TRUE);
}

/*
 * Every count made again from nothing: each record read, each link in
 * it counted against what it points at, and each of 'roots' counted
 * once more -- the objects the system itself holds, which no record
 * links to. The count of an object that was wrong is put right. Answers
 * how many objects there are and how many were wrong.
 */
EXPORT ER knl_obj_recount( CONST TS_UUID *roots, INT nroot, INT *p_total,
			   INT *p_changed )
{
	TS_UUID	*obj, *lk;
	INT	*cnt;
	INT	i, k, nobj, changed = 0;
	BOOL	missed = FALSE;		/* a record not read whole: no count is put right */

	if ( p_total != NULL ) *p_total = 0;
	if ( p_changed != NULL ) *p_changed = 0;
	nobj = knl_obj_objects(NULL, 0);
	obj = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * ( (SZ)nobj + 1 ));
	cnt = (INT *)Kmalloc(sizeof(INT) * ( (SZ)nobj + 1 ));
	if ( obj == NULL || cnt == NULL ) {
		if ( obj != NULL ) Kfree(obj);
		if ( cnt != NULL ) Kfree(cnt);
		return E_NOMEM;
	}
	nobj = knl_obj_objects(obj, nobj);
	for ( k = 0; k < nobj; k++ ) {
		cnt[k] = 0;
	}

	/* the links of every record; a store that counts them itself
	   keeps its own counts, and fsck.tsfs puts those right */
	for ( i = 0; i < nobj; i++ ) {
		T_OBREC	*rec;
		INT	nr, r;

		if ( knl_obj_counts(&obj[i]) ) {
			continue;
		}
		nr = knl_obj_records_all(&obj[i], &rec);
		if ( nr == E_NOMEM ) missed = TRUE;

		for ( r = 0; r < nr && !missed; r++ ) {
			UB	*buf;
			SZ	len = 0;
			INT	n, j;

			if ( rec[r].rt != OB_RT_TAD ) continue;
			buf = knl_obj_record(&obj[i], rec[r].recno, &len);
			if ( buf == NULL ) continue;
			/* every link of the record, however many */
			n = links_all(buf, len, &lk);
			Kfree(buf);
			if ( n < 0 ) {
				missed = TRUE;
				continue;
			}
			for ( j = 0; j < n; j++ ) {
				for ( k = 0; k < nobj; k++ ) {
					if ( ts_uuid_cmp(&lk[j], &obj[k]) == 0 ) {
						cnt[k]++;
						break;
					}
				}
			}
			Kfree(lk);
		}
		if ( nr >= 0 ) Kfree(rec);

		/* and those the applist of its metadata keeps in its data (design 11.35.3) */
		if ( !missed ) {
			UB	*meta;
			SZ	mlen = 0;
			INT	n, j;

			meta = knl_obj_meta(&obj[i], &mlen);
			n = ( meta != NULL ) ? cp_apl_all(meta, mlen, JS_APL_META, &lk) : 0;
			if ( meta != NULL ) Kfree(meta);
			if ( n < 0 ) {
				missed = TRUE;
			} else if ( meta != NULL ) {
				for ( j = 0; j < n; j++ ) {
					for ( k = 0; k < nobj; k++ ) {
						if ( ts_uuid_cmp(&lk[j], &obj[k]) == 0 ) {
							cnt[k]++;
							break;
						}
					}
				}
				Kfree(lk);
			}
		}
	}
	if ( missed ) {
		DLOG(OB, (UB *)"om: no memory to read every record: the counts are left as they are\n");
		Kfree(obj);
		Kfree(cnt);
		return E_NOMEM;
	}
	for ( i = 0; roots != NULL && i < nroot; i++ ) {
		for ( k = 0; k < nobj; k++ ) {
			if ( ts_uuid_cmp(&roots[i], &obj[k]) == 0 ) {
				cnt[k]++;
				break;
			}
		}
	}

	/* and each count that was wrong, put right */
	for ( k = 0; k < nobj; k++ ) {
		INT	was;

		if ( knl_obj_counts(&obj[k]) ) {
			continue;
		}
		was = knl_obj_refs(&obj[k]);
		/* set as a whole in one hold of the volume's lock: a link that comes meanwhile is not lost */
		if ( was != cnt[k] && knl_ob_set_ref(&obj[k], cnt[k]) >= E_OK ) {
			changed++;
		}
	}
	if ( p_total != NULL ) *p_total = nobj;
	if ( p_changed != NULL ) *p_changed = changed;

	Kfree(obj);
	Kfree(cnt);

	return E_OK;
}

/*
 * A record read whole, as it was last written, with a nought after it.
 * The caller owns what comes back. For what looks through records
 * without opening them: the search, the network of links.
 */
EXPORT UB *knl_obj_read( CONST TS_UUID *id, INT recno, SZ *p_len )
{
	if ( id == NULL ) {
		return NULL;
	}
	return knl_obj_record(id, ( recno < 0 ) ? 0 : recno, p_len);
}
