/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	json.c
 *	JSON reader (design 18.15)
 *
 *	Values are spans of the text (json.h). skip() finds where a value
 *	ends; it is the one routine that knows the grammar, and js_parse is
 *	skip() over the whole text with the checking turned on.
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/json.h>

#define JS_DEPTH	32		/* nesting js_parse accepts */

LOCAL BOOL is_space( UB c )
{
	return (BOOL)( c == ' ' || c == '\t' || c == '\n' || c == '\r' );
}

LOCAL INT blank( CONST UB *s, INT at, INT end )
{
	while ( at < end && is_space(s[at]) ) at++;
	return at;
}

LOCAL BOOL same( CONST UB *s, INT at, INT end, CONST char *w )
{
	INT	i;

	for ( i = 0; w[i] != 0; i++ ) {
		if ( at + i >= end || s[at + i] != (UB)w[i] ) {
			return FALSE;
		}
	}
	return TRUE;
}

/* The end of the string that starts at s[at] ('"'), past its closing quote */
LOCAL INT skip_str( CONST UB *s, INT at, INT end )
{
	for ( at++; at < end; at++ ) {
		if ( s[at] == '\\' ) {
			at++;
		} else if ( s[at] == '"' ) {
			return at + 1;
		} else if ( s[at] < 0x20 ) {
			return -1;			/* a control character inside */
		}
	}
	return -1;
}

LOCAL INT skip_num( CONST UB *s, INT at, INT end )
{
	INT	from = at;

	if ( at < end && s[at] == '-' ) at++;
	while ( at < end && ( ( s[at] >= '0' && s[at] <= '9' ) || s[at] == '.'
			   || s[at] == 'e' || s[at] == 'E' || s[at] == '+' || s[at] == '-' ) ) {
		at++;
	}
	return ( at > from && s[at - 1] != '-' ) ? at : -1;
}

/*
 * The end of the value that starts at s[at] (no blank before it), or -1
 * when it is not a value. depth counts the nesting left to allow.
 */
LOCAL INT skip( CONST UB *s, INT at, INT end, INT depth )
{
	UB	close;
	BOOL	obj;

	if ( at >= end ) {
		return -1;
	}
	switch ( s[at] ) {
	case '"':
		return skip_str(s, at, end);
	case 't':
		return same(s, at, end, "true") ? at + 4 : -1;
	case 'f':
		return same(s, at, end, "false") ? at + 5 : -1;
	case 'n':
		return same(s, at, end, "null") ? at + 4 : -1;
	case '{':
	case '[':
		break;
	default:
		return skip_num(s, at, end);
	}
	if ( depth <= 0 ) {
		return -1;
	}
	obj = (BOOL)( s[at] == '{' );
	close = obj ? '}' : ']';
	at = blank(s, at + 1, end);
	if ( at < end && s[at] == close ) {
		return at + 1;
	}
	for ( ;; ) {
		if ( obj ) {
			if ( at >= end || s[at] != '"' ) {
				return -1;
			}
			at = blank(s, skip_str(s, at, end), end);
			if ( at < 0 || at >= end || s[at] != ':' ) {
				return -1;
			}
			at = blank(s, at + 1, end);
		}
		at = skip(s, at, end, depth - 1);
		if ( at < 0 ) {
			return -1;
		}
		at = blank(s, at, end);
		if ( at >= end ) {
			return -1;
		}
		if ( s[at] == close ) {
			return at + 1;
		}
		if ( s[at] != ',' ) {
			return -1;
		}
		at = blank(s, at + 1, end);
	}
}

EXPORT ER js_parse( CONST UB *text, INT len, T_JSON *root )
{
	INT	at, e;

	if ( text == NULL || root == NULL || len <= 0 ) {
		return E_PAR;
	}
	at = blank(text, 0, len);
	e = skip(text, at, len, JS_DEPTH);
	if ( e < 0 || blank(text, e, len) != len ) {
		return E_PAR;
	}
	root->s = text + at;
	root->len = e - at;

	return E_OK;
}

EXPORT ER js_span( CONST UB *text, INT len, INT at, T_JSON *v )
{
	INT	e;

	if ( text == NULL || v == NULL || at < 0 || at >= len ) {
		return E_PAR;
	}
	at = blank(text, at, len);
	e = skip(text, at, len, JS_DEPTH);
	if ( e < 0 ) {
		return E_PAR;
	}
	v->s = text + at;
	v->len = e - at;

	return E_OK;
}

EXPORT INT js_type( CONST T_JSON *v )
{
	if ( v == NULL || v->s == NULL || v->len <= 0 ) {
		return JS_NONE;
	}
	switch ( v->s[0] ) {
	case '{':	return JS_OBJECT;
	case '[':	return JS_ARRAY;
	case '"':	return JS_STRING;
	case 't':	return JS_TRUE;
	case 'f':	return JS_FALSE;
	case 'n':	return JS_NULL;
	default:	return JS_NUMBER;
	}
}

/*
 * The next member of an object or element of an array after position
 * at (just inside the opening bracket, or just after a value). Answers
 * where the value starts, and its name's span for a member.
 */
LOCAL INT step( CONST T_JSON *c, INT at, INT *p_name, INT *p_nlen )
{
	CONST UB *s = c->s;
	INT	end = c->len - 1;			/* the closing bracket */
	INT	e;

	at = blank(s, at, end);
	if ( at < end && s[at] == ',' ) {
		at = blank(s, at + 1, end);
	}
	if ( at >= end ) {
		return -1;
	}
	if ( s[0] == '{' ) {
		e = skip_str(s, at, end);
		if ( e < 0 ) {
			return -1;
		}
		*p_name = at + 1;
		*p_nlen = e - at - 2;
		at = blank(s, e, end);
		if ( at >= end || s[at] != ':' ) {
			return -1;
		}
		at = blank(s, at + 1, end);
	}
	return at;
}

EXPORT ER js_get( CONST T_JSON *obj, CONST char *name, T_JSON *val )
{
	INT	at = 1, nm = 0, nl = 0, e, i;

	if ( js_type(obj) != JS_OBJECT || name == NULL || val == NULL ) {
		return E_PAR;
	}
	while ( ( at = step(obj, at, &nm, &nl) ) >= 0 ) {
		e = skip(obj->s, at, obj->len - 1, JS_DEPTH);
		if ( e < 0 ) {
			break;
		}
		for ( i = 0; i < nl && name[i] != 0 && obj->s[nm + i] == (UB)name[i]; i++ ) ;
		if ( i == nl && name[i] == 0 ) {
			val->s = obj->s + at;
			val->len = e - at;
			return E_OK;
		}
		at = e;
	}
	return E_NOEXS;
}

EXPORT BOOL js_next( CONST T_JSON *arr, T_JSON *it )
{
	INT	t = js_type(arr), at, nm = 0, nl = 0, e;

	if ( ( t != JS_ARRAY && t != JS_OBJECT ) || it == NULL ) {
		return FALSE;
	}
	at = ( it->s == NULL ) ? 1 : (INT)( it->s - arr->s ) + it->len;
	at = step(arr, at, &nm, &nl);
	if ( at < 0 ) {
		return FALSE;
	}
	e = skip(arr->s, at, arr->len - 1, JS_DEPTH);
	if ( e < 0 ) {
		return FALSE;
	}
	it->s = arr->s + at;
	it->len = e - at;

	return TRUE;
}

EXPORT INT js_count( CONST T_JSON *arr )
{
	T_JSON	it;
	INT	n = 0;

	it.s = NULL;
	it.len = 0;
	while ( js_next(arr, &it) ) n++;
	return n;
}

LOCAL INT hex4( CONST UB *s )
{
	INT	v = 0, i;

	for ( i = 0; i < 4; i++ ) {
		UB	c = s[i];

		v <<= 4;
		if ( c >= '0' && c <= '9' ) v |= c - '0';
		else if ( c >= 'a' && c <= 'f' ) v |= c - 'a' + 10;
		else if ( c >= 'A' && c <= 'F' ) v |= c - 'A' + 10;
		else return -1;
	}
	return v;
}

/* A character as UTF-8 into out[n..]; answers the new n, or -1 when it does not fit */
LOCAL INT put_utf8( UB *out, INT n, INT max, UW c )
{
	INT	k = ( c < 0x80 ) ? 1 : ( c < 0x800 ) ? 2 : ( c < 0x10000 ) ? 3 : 4;

	if ( n + k >= max ) {
		return -1;
	}
	switch ( k ) {
	case 1:
		out[n] = (UB)c;
		break;
	case 2:
		out[n] = (UB)( 0xC0 | ( c >> 6 ) );
		out[n + 1] = (UB)( 0x80 | ( c & 0x3F ) );
		break;
	case 3:
		out[n] = (UB)( 0xE0 | ( c >> 12 ) );
		out[n + 1] = (UB)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
		out[n + 2] = (UB)( 0x80 | ( c & 0x3F ) );
		break;
	default:
		out[n] = (UB)( 0xF0 | ( c >> 18 ) );
		out[n + 1] = (UB)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
		out[n + 2] = (UB)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
		out[n + 3] = (UB)( 0x80 | ( c & 0x3F ) );
		break;
	}
	return n + k;
}

EXPORT INT js_str( CONST T_JSON *v, UB *out, INT max )
{
	CONST UB *s;
	INT	i, end, n = 0, k;

	if ( js_type(v) != JS_STRING || out == NULL || max <= 0 ) {
		return E_PAR;
	}
	s = v->s;
	end = v->len - 1;				/* the closing quote */
	for ( i = 1; i < end; i++ ) {
		UW	c = s[i];

		if ( c == '\\' && i + 1 < end ) {
			i++;
			switch ( s[i] ) {
			case 'n':	c = '\n';	break;
			case 't':	c = '\t';	break;
			case 'r':	c = '\r';	break;
			case 'b':	c = '\b';	break;
			case 'f':	c = '\f';	break;
			case 'u':
				if ( i + 4 >= end || ( k = hex4(s + i + 1) ) < 0 ) {
					out[n] = 0;
					return E_PAR;
				}
				c = (UW)k;
				i += 4;
				/* a pair of surrogates is one character */
				if ( c >= 0xD800 && c < 0xDC00 && i + 6 < end
				  && s[i + 1] == '\\' && s[i + 2] == 'u'
				  && ( k = hex4(s + i + 3) ) >= 0xDC00 && k < 0xE000 ) {
					c = 0x10000 + ( ( c - 0xD800 ) << 10 ) + ( (UW)k - 0xDC00 );
					i += 6;
				}
				break;
			default:	c = s[i];	break;	/* \" \\ \/ */
			}
			k = put_utf8(out, n, max, c);
		} else {
			k = ( n + 1 < max ) ? n + 1 : -1;
			if ( k > 0 ) out[n] = (UB)c;
		}
		if ( k < 0 ) {
			out[n] = 0;
			return E_LIMIT;
		}
		n = k;
	}
	out[n] = 0;

	return n;
}

EXPORT ER js_num( CONST T_JSON *v, D *p_num )
{
	CONST UB *s;
	INT	i = 0;
	BOOL	neg = FALSE;
	D	x = 0;

	if ( js_type(v) != JS_NUMBER || p_num == NULL ) {
		return E_PAR;
	}
	s = v->s;
	if ( s[0] == '-' ) {
		neg = TRUE;
		i = 1;
	}
	for ( ; i < v->len && s[i] >= '0' && s[i] <= '9'; i++ ) {
		x = x * 10 + ( s[i] - '0' );
	}
	*p_num = neg ? -x : x;

	return E_OK;
}

EXPORT BOOL js_bool( CONST T_JSON *v, BOOL dflt )
{
	switch ( js_type(v) ) {
	case JS_TRUE:	return TRUE;
	case JS_FALSE:	return FALSE;
	default:	return dflt;
	}
}

EXPORT INT js_get_str( CONST T_JSON *obj, CONST char *name, UB *out, INT max )
{
	T_JSON	v;

	if ( js_get(obj, name, &v) < E_OK ) {
		if ( out != NULL && max > 0 ) out[0] = 0;
		return E_NOEXS;
	}
	return js_str(&v, out, max);
}

EXPORT D js_get_num( CONST T_JSON *obj, CONST char *name, D dflt )
{
	T_JSON	v;
	D	x;

	if ( js_get(obj, name, &v) < E_OK || js_num(&v, &x) < E_OK ) {
		return dflt;
	}
	return x;
}

EXPORT BOOL js_get_bool( CONST T_JSON *obj, CONST char *name, BOOL dflt )
{
	T_JSON	v;

	if ( js_get(obj, name, &v) < E_OK ) {
		return dflt;
	}
	return js_bool(&v, dflt);
}

EXPORT INT js_set_str( CONST UB *text, INT len, CONST T_JSON *obj, CONST char *name, CONST char *val,
		       UB *out, INT max )
{
	T_JSON	v;
	INT	a, e, k, n, nl, vl, at;
	BOOL	add, comma = FALSE;

	if ( text == NULL || obj == NULL || name == NULL || val == NULL || js_type(obj) != JS_OBJECT ) {
		return E_PAR;
	}
	for ( nl = 0; name[nl] != 0; nl++ ) ;
	for ( vl = 0; val[vl] != 0; vl++ ) ;
	add = (BOOL)( js_get(obj, name, &v) < E_OK );
	if ( !add ) {
		a = (INT)( v.s - text );
		e = a + v.len;
	} else {
		/* before the object's closing brace, after a comma when it has members */
		e = (INT)( obj->s - text ) + obj->len - 1;
		for ( k = e - 1; k > (INT)( obj->s - text ) && ( text[k] == ' ' || text[k] == '\t'
							       || text[k] == '\r' || text[k] == '\n' ); k-- ) ;
		comma = (BOOL)( k > (INT)( obj->s - text ) );
		a = e;
	}
	n = len - ( e - a ) + vl + 2 + ( add ? nl + 3 + ( comma ? 1 : 0 ) : 0 );
	if ( out == NULL || n + 1 > max ) {
		return E_LIMIT;
	}
	for ( k = 0; k < a; k++ ) out[k] = text[k];
	at = a;
	if ( add ) {
		if ( comma ) out[at++] = ',';
		out[at++] = '"';
		for ( k = 0; k < nl; k++ ) out[at++] = (UB)name[k];
		out[at++] = '"';
		out[at++] = ':';
	}
	out[at++] = '"';
	for ( k = 0; k < vl; k++ ) out[at++] = (UB)val[k];
	out[at++] = '"';
	for ( k = e; k < len; k++ ) out[at++] = text[k];
	out[at] = 0;
	return at;
}

/* ---------------------------------------------------------------- the links in the data of an applist */

#define APL_ELEM	512		/* bytes of one <link> given to the caller, with its 0 */
#define APL_DEPTH	32

/* A text read a letter at a time: as it stands, or as the value of an XML attribute */
typedef struct {
	CONST UB	*t;
	INT		end;
	BOOL		xml;
} APLRD;

LOCAL BOOL apl_word( CONST UB *s, INT n, CONST char *w )
{
	INT	i;

	for ( i = 0; i < n && w[i] != 0 && s[i] == (UB)w[i]; i++ ) ;
	return (BOOL)( i == n && w[i] == 0 );
}

LOCAL INT apl_hex( INT c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

LOCAL BOOL apl_blank( INT c )
{
	return (BOOL)( c == ' ' || c == '\t' || c == '\n' || c == '\r' );
}

/*
 * The letter at `at` and where the next one starts (*p_next); -1 at the
 * end. In an attribute's value an entity is the letter it stands for; a
 * character reference past ASCII stands for '?', which no word that is
 * looked for here has.
 */
LOCAL INT apl_c( CONST APLRD *r, INT at, INT *p_next )
{
	INT	i, j, k, v = 0, d;
	BOOL	hex;
	UB	c;

	*p_next = at;
	if ( at >= r->end ) {
		return -1;
	}
	c = r->t[at];
	*p_next = at + 1;
	if ( !r->xml || c != '&' ) {
		return c;
	}
	for ( i = at + 1; i < r->end && i < at + 12 && r->t[i] != ';'; i++ ) ;
	if ( i >= r->end || r->t[i] != ';' ) {
		return c;			/* no entity: the '&' itself */
	}
	k = i - at - 1;
	if ( apl_word(r->t + at + 1, k, "lt") ) {
		v = '<';
	} else if ( apl_word(r->t + at + 1, k, "gt") ) {
		v = '>';
	} else if ( apl_word(r->t + at + 1, k, "amp") ) {
		v = '&';
	} else if ( apl_word(r->t + at + 1, k, "quot") ) {
		v = '"';
	} else if ( apl_word(r->t + at + 1, k, "apos") ) {
		v = '\'';
	} else if ( k >= 2 && r->t[at + 1] == '#' ) {
		hex = (BOOL)( r->t[at + 2] == 'x' || r->t[at + 2] == 'X' );
		for ( j = at + ( hex ? 3 : 2 ); j < i; j++ ) {
			d = hex ? apl_hex(r->t[j]) : ( r->t[j] >= '0' && r->t[j] <= '9' ) ? r->t[j] - '0' : -1;
			if ( d < 0 ) return c;
			v = v * ( hex ? 16 : 10 ) + d;
			if ( v > 0x10FFFF ) return c;
		}
		if ( v > 0x7F || v == 0 ) v = '?';
	} else {
		return c;
	}
	*p_next = i + 1;
	return v;
}

LOCAL INT apl_ws( CONST APLRD *r, INT at )
{
	INT	n;

	while ( apl_blank(apl_c(r, at, &n)) ) {
		at = n;
	}
	return at;
}

/* Past the string at `at`, its closing quote too; -1 when it is none or does not end */
LOCAL INT apl_skip_str( CONST APLRD *r, INT at )
{
	INT	n, c = apl_c(r, at, &n);

	if ( c != '"' ) {
		return -1;
	}
	for ( at = n; ; ) {
		c = apl_c(r, at, &n);
		if ( c < 0 ) {
			return -1;
		}
		at = n;
		if ( c == '\\' ) {
			if ( apl_c(r, at, &n) < 0 ) return -1;
			at = n;
		} else if ( c == '"' ) {
			return at;
		}
	}
}

/* Past the value at `at`; -1 when it is not well formed */
LOCAL INT apl_skip( CONST APLRD *r, INT at, INT depth )
{
	INT	n, c;

	at = apl_ws(r, at);
	c = apl_c(r, at, &n);
	if ( c == '"' ) {
		return apl_skip_str(r, at);
	}
	if ( c == '{' || c == '[' ) {
		if ( depth >= APL_DEPTH ) {
			return -1;
		}
		for ( at = n; ; ) {
			at = apl_ws(r, at);
			c = apl_c(r, at, &n);
			if ( c < 0 ) {
				return -1;
			}
			if ( c == '}' || c == ']' ) {
				return n;
			}
			if ( c == ',' || c == ':' ) {
				at = n;
				continue;
			}
			at = apl_skip(r, at, depth + 1);
			if ( at < 0 ) {
				return -1;
			}
		}
	}
	if ( c < 0 || c == ',' || c == ':' || c == '}' || c == ']' ) {
		return -1;
	}
	/* a number or a word, to what ends it */
	while ( c >= 0 && c != ',' && c != '}' && c != ']' && !apl_blank(c) ) {
		at = n;
		c = apl_c(r, at, &n);
	}
	return at;
}

/* Whether the string at `at` is the word w */
LOCAL BOOL apl_key_is( CONST APLRD *r, INT at, CONST char *w )
{
	INT	n, c, i;

	if ( apl_c(r, at, &n) != '"' ) {
		return FALSE;
	}
	for ( at = n, i = 0; ; i++ ) {
		c = apl_c(r, at, &n);
		if ( c < 0 ) {
			return FALSE;
		}
		at = n;
		if ( c == '\\' ) {
			c = apl_c(r, at, &n);
			if ( c < 0 ) return FALSE;
			at = n;
		} else if ( c == '"' ) {
			return (BOOL)( w[i] == 0 );
		}
		if ( w[i] == 0 || (UB)w[i] != (UB)c ) {
			return FALSE;
		}
	}
}

/*
 * The next member of the object read from *p_at (just past its brace,
 * or past a member): where its name and its value start. FALSE after
 * the last, or where the object is not well formed.
 */
LOCAL BOOL apl_next( CONST APLRD *r, INT *p_at, INT *p_key, INT *p_val )
{
	INT	n, at = apl_ws(r, *p_at), c = apl_c(r, at, &n);

	if ( c == ',' ) {
		at = apl_ws(r, n);
		c = apl_c(r, at, &n);
	}
	if ( c != '"' ) {
		return FALSE;
	}
	*p_key = at;
	at = apl_skip_str(r, at);
	if ( at < 0 ) {
		return FALSE;
	}
	at = apl_ws(r, at);
	if ( apl_c(r, at, &n) != ':' ) {
		return FALSE;
	}
	at = apl_ws(r, n);
	*p_val = at;
	at = apl_skip(r, at, 0);
	if ( at < 0 ) {
		return FALSE;
	}
	*p_at = at;
	return TRUE;
}

/* A letter of a JSON string read from `at`, inside its quotes: -1 at its closing quote or the end */
LOCAL INT apl_sc( CONST APLRD *r, INT at, INT *p_next )
{
	INT	n, c = apl_c(r, at, &n), v = 0, i, d;

	*p_next = n;
	if ( c < 0 || c == '"' ) {
		return -1;
	}
	if ( c != '\\' ) {
		return c;
	}
	c = apl_c(r, n, &n);
	*p_next = n;
	switch ( c ) {
	case 'n':	return '\n';
	case 't':	return '\t';
	case 'r':	return '\r';
	case 'b':	return 0x08;
	case 'f':	return 0x0C;
	case 'u':
		for ( i = 0; i < 4; i++ ) {
			d = apl_hex(apl_c(r, n, &n));
			if ( d < 0 ) return -1;
			v = v * 16 + d;
		}
		*p_next = n;
		return ( v < 0x80 && v != 0 ) ? v : '?';
	default:
		return c;			/* \" \\ \/, or -1 at the end */
	}
}

/* Where the string read from `at` stands after `k` of its letters; -1 when it ends before */
LOCAL INT apl_after( CONST APLRD *r, INT at, INT k )
{
	INT	n;

	for ( ; k > 0; k-- ) {
		if ( apl_sc(r, at, &n) < 0 ) return -1;
		at = n;
	}
	return at;
}

/*
 * The <link> elements of the data at `at` (its opening quote): each
 * unescaped into a buffer of its own and given to fn, with where the
 * value of its id stands in the text. An element longer than the
 * buffer keeps what fits and its '>'.
 */
LOCAL INT apl_data( CONST APLRD *r, INT at, INT host, JS_APL_FN fn, void *arg, INT *p_n )
{
	UB	elem[APL_ELEM];
	T_JSAPL	l;
	INT	n, c, s, p, k, i, q, e, ret;
	BOOL	quote;

	if ( apl_c(r, at, &at) != '"' ) {
		return E_OK;
	}
	for ( ;; ) {
		s = at;
		c = apl_sc(r, at, &n);
		if ( c < 0 ) {
			return E_OK;
		}
		at = n;
		if ( c != '<' ) {
			continue;
		}
		/* "<link" and a blank */
		k = 0;
		elem[k++] = '<';
		for ( p = at; k < 6; p = n ) {
			c = apl_sc(r, p, &n);
			if ( c < 0 ) break;
			elem[k++] = (UB)c;
		}
		if ( k < 6 || !apl_word(elem + 1, 4, "link") || !apl_blank(elem[5]) ) {
			continue;
		}
		/* the element, to its '>' outside the attributes' quotes */
		quote = FALSE;
		for ( ;; p = n ) {
			c = apl_sc(r, p, &n);
			if ( c < 0 ) {
				break;
			}
			if ( k < APL_ELEM - 2 ) elem[k++] = (UB)c;
			if ( c == '"' ) {
				quote = (BOOL)!quote;
			} else if ( c == '>' && !quote ) {
				p = n;
				break;
			}
		}
		if ( c < 0 ) {
			return E_OK;			/* it does not end: no link */
		}
		if ( elem[k - 1] != '>' ) elem[k++] = '>';
		elem[k] = 0;
		at = p;

		/* the value of its id: "id=" after a blank (vobjid= is the link's own identity) */
		l.elem = elem;
		l.elen = k;
		l.id_at = -1;
		l.id_len = 0;
		l.id_plain = FALSE;
		l.host = host;
		for ( i = 6; i + 4 < k; i++ ) {
			if ( apl_blank(elem[i - 1]) && apl_word(elem + i, 4, "id=\"") ) {
				break;
			}
		}
		if ( i + 4 < k ) {
			for ( e = i + 4; e < k && elem[e] != '"'; e++ ) ;
			if ( e < k - 1 ) {
				q = apl_after(r, s, i + 4);
				p = ( q >= 0 ) ? apl_after(r, q, e - i - 4) : -1;
				if ( q >= 0 && p >= 0 ) {
					l.id_at = q;
					l.id_len = p - q;
					l.id_plain = (BOOL)( p - q == e - i - 4 );
				}
			}
		}
		(*p_n)++;
		if ( fn != NULL ) {
			ret = (*fn)(&l, arg);
			if ( ret < 0 ) {
				return ret;
			}
		}
	}
}

/* The data of every entry of the applist (an object) at `at` */
LOCAL INT apl_list( CONST APLRD *r, INT at, INT host, JS_APL_FN fn, void *arg, INT *p_n )
{
	INT	n, k, v, ek, ev, ea, er;

	if ( apl_c(r, at, &n) != '{' ) {
		return E_OK;
	}
	for ( at = n; apl_next(r, &at, &k, &v); ) {
		if ( apl_c(r, v, &n) != '{' ) {
			continue;
		}
		for ( ea = n; apl_next(r, &ea, &ek, &ev); ) {
			if ( apl_key_is(r, ek, "data") && apl_c(r, ev, &n) == '"' ) {
				er = apl_data(r, ev, host, fn, arg, p_n);
				if ( er < 0 ) {
					return er;
				}
			}
		}
	}
	return E_OK;
}

/* The applist attribute of each <link> of an xmlTAD text, the JSON in it unescaped */
LOCAL INT apl_xtad( CONST UB *t, INT len, JS_APL_FN fn, void *arg, INT *p_n )
{
	APLRD	rx;
	INT	i, j, a, b, er;
	BOOL	quote;

	for ( i = 0; i + 5 < len; i++ ) {
		if ( t[i] != '<' || !apl_word(t + i + 1, 4, "link") || !apl_blank(t[i + 5]) ) {
			continue;
		}
		quote = FALSE;
		a = -1;
		for ( j = i + 5; j < len; j++ ) {
			if ( t[j] == '"' ) {
				quote = (BOOL)!quote;
			} else if ( quote ) {
				continue;
			} else if ( t[j] == '>' ) {
				break;
			} else if ( j + 9 <= len && apl_blank(t[j - 1]) && apl_word(t + j, 9, "applist=\"") ) {
				a = j + 9;
				j += 7;			/* the quote is counted by the loop */
			}
		}
		if ( j >= len ) {
			break;
		}
		if ( a >= 0 ) {
			for ( b = a; b < j && t[b] != '"'; b++ ) ;
			rx.t = t;
			rx.end = b;
			rx.xml = TRUE;
			er = apl_list(&rx, apl_ws(&rx, a), i, fn, arg, p_n);
			if ( er < 0 ) {
				return er;
			}
		}
		i = j;
	}
	return E_OK;
}

EXPORT INT js_apl_links( CONST UB *text, INT len, INT form, JS_APL_FN fn, void *arg )
{
	APLRD	r;
	INT	n = 0, at, k, v, er = E_OK;

	if ( text == NULL || len <= 0 ) {
		return 0;
	}
	r.t = text;
	r.end = len;
	r.xml = FALSE;
	switch ( form ) {
	case JS_APL_META:
		at = apl_ws(&r, 0);
		if ( apl_c(&r, at, &at) != '{' ) {
			break;
		}
		while ( er >= E_OK && apl_next(&r, &at, &k, &v) ) {
			if ( apl_key_is(&r, k, "applist") ) {
				er = apl_list(&r, v, -1, fn, arg, &n);
			}
		}
		break;
	case JS_APL_LIST:
		er = apl_list(&r, apl_ws(&r, 0), -1, fn, arg, &n);
		break;
	case JS_APL_XTAD:
		er = apl_xtad(text, len, fn, arg, &n);
		break;
	default:
		return E_PAR;
	}
	return ( er < E_OK ) ? er : n;
}

/* ---------------------------------------------------------------- an entry of an applist made anew */

/* What is written, counted past the room too, so that the length wanted is known */
typedef struct {
	UB	*o;
	INT	n, max;
} APLOUT;

LOCAL void ao_put( APLOUT *w, CONST UB *s, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( w->o != NULL && w->n + 1 < w->max ) w->o[w->n] = s[i];
		w->n++;
	}
}

LOCAL void ao_str( APLOUT *w, CONST char *s )
{
	INT	n;

	for ( n = 0; s[n] != 0; n++ ) ;
	ao_put(w, (CONST UB *)s, n);
}

/* A string as JSON writes it: in quotes, '"', '\' and the control characters escaped */
LOCAL void ao_quote( APLOUT *w, CONST UB *s, INT n )
{
	static CONST char	hx[] = "0123456789abcdef";
	INT			i;
	UB			e[6];

	ao_put(w, (CONST UB *)"\"", 1);
	for ( i = 0; i < n; i++ ) {
		if ( s[i] == '"' || s[i] == '\\' ) {
			e[0] = '\\';
			e[1] = s[i];
			ao_put(w, e, 2);
		} else if ( s[i] < 0x20 ) {
			e[0] = '\\';
			e[1] = 'u';
			e[2] = '0';
			e[3] = '0';
			e[4] = (UB)hx[s[i] >> 4];
			e[5] = (UB)hx[s[i] & 15];
			ao_put(w, e, 6);
		} else {
			ao_put(w, s + i, 1);
		}
	}
	ao_put(w, (CONST UB *)"\"", 1);
}

LOCAL BOOL name_is( CONST UB *s, INT nl, CONST char *w )
{
	INT	i;

	for ( i = 0; i < nl && w[i] != 0 && s[i] == (UB)w[i]; i++ ) ;
	return (BOOL)( i == nl && w[i] == 0 );
}

/*
 * One entry written: the members it had, but those set here, kept as they
 * were; then its name, defaultOpen and defaultOpenLock (dflt, lock: 1
 * true, 0 false, -1 as they were, which keeps them where they were), and
 * its data (data NULL: as it was; JS_APL_NODATA: none)
 */
LOCAL void ao_entry( APLOUT *w, CONST T_JSON *e, CONST UB *name, INT dflt, INT lock, CONST UB *data, BOOL nodata )
{
	INT	at = 1, nm = 0, nl = 0, end, k;
	BOOL	first = TRUE;

	ao_put(w, (CONST UB *)"{", 1);
	while ( e != NULL && js_type(e) == JS_OBJECT && ( at = step(e, at, &nm, &nl) ) >= 0 ) {
		end = skip(e->s, at, e->len - 1, JS_DEPTH);
		if ( end < 0 ) break;
		if ( ( name != NULL && name_is(e->s + nm, nl, "name") )
		  || ( dflt >= 0 && name_is(e->s + nm, nl, "defaultOpen") )
		  || ( lock >= 0 && name_is(e->s + nm, nl, "defaultOpenLock") )
		  || ( ( data != NULL || nodata ) && name_is(e->s + nm, nl, "data") ) ) {
			at = end;
			continue;
		}
		if ( !first ) ao_put(w, (CONST UB *)",", 1);
		first = FALSE;
		ao_put(w, e->s + nm - 1, end - ( nm - 1 ));
		at = end;
	}
	if ( name != NULL ) {
		for ( k = 0; name[k] != 0; k++ ) ;
		if ( !first ) ao_put(w, (CONST UB *)",", 1);
		first = FALSE;
		ao_str(w, "\"name\":");
		ao_quote(w, name, k);
	}
	if ( dflt >= 0 ) {
		if ( !first ) ao_put(w, (CONST UB *)",", 1);
		first = FALSE;
		ao_str(w, dflt ? "\"defaultOpen\":true" : "\"defaultOpen\":false");
	}
	if ( lock > 0 ) {
		if ( !first ) ao_put(w, (CONST UB *)",", 1);
		first = FALSE;
		ao_str(w, "\"defaultOpenLock\":true");
	}
	if ( data != NULL && !nodata ) {
		for ( k = 0; data[k] != 0; k++ ) ;
		if ( !first ) ao_put(w, (CONST UB *)",", 1);
		ao_str(w, "\"data\":");
		ao_quote(w, data, k);
	}
	ao_put(w, (CONST UB *)"}", 1);
}

EXPORT INT js_apl_put( CONST UB *text, INT len, CONST char *key, CONST UB *name, CONST UB *data,
		       UINT flags, UB *out, INT max )
{
	T_JSON	root, e;
	APLOUT	w;
	INT	at = 1, nm = 0, nl = 0, end, kl;
	BOOL	first = TRUE, found = FALSE, dflt = (BOOL)( ( flags & JS_APL_DFLT ) != 0 );
	BOOL	nodata = (BOOL)( ( flags & JS_APL_NODATA ) != 0 );

	if ( key == NULL || key[0] == 0 ) {
		return E_PAR;
	}
	for ( kl = 0; key[kl] != 0; kl++ ) ;
	root.s = NULL;
	root.len = 0;
	if ( text != NULL && len > 0 && blank(text, 0, len) < len ) {
		if ( js_parse(text, len, &root) < E_OK || js_type(&root) != JS_OBJECT ) {
			return E_PAR;
		}
	}
	w.o = out;
	w.n = 0;
	w.max = ( out != NULL ) ? max : 0;
	ao_put(&w, (CONST UB *)"{", 1);
	while ( root.s != NULL && ( at = step(&root, at, &nm, &nl) ) >= 0 ) {
		end = skip(root.s, at, root.len - 1, JS_DEPTH);
		if ( end < 0 ) break;
		e.s = root.s + at;
		e.len = end - at;
		if ( name_is(root.s + nm, nl, key) ) {
			found = TRUE;
			if ( ( flags & JS_APL_DEL ) == 0 ) {
				if ( !first ) ao_put(&w, (CONST UB *)",", 1);
				first = FALSE;
				ao_quote(&w, (CONST UB *)key, kl);
				ao_put(&w, (CONST UB *)":", 1);
				ao_entry(&w, &e, name, dflt ? 1 : -1, dflt ? ( ( flags & JS_APL_LOCK ) ? 1 : 0 ) : -1,
					 data, nodata);
			}
		} else {
			if ( !first ) ao_put(&w, (CONST UB *)",", 1);
			first = FALSE;
			if ( dflt ) {
				/* the one it opens with is the entry set here: every other is not, nor fixed */
				ao_put(&w, root.s + nm - 1, nl + 2);
				ao_put(&w, (CONST UB *)":", 1);
				ao_entry(&w, &e, NULL, 0, 0, NULL, FALSE);
			} else {
				ao_put(&w, root.s + nm - 1, end - ( nm - 1 ));
			}
		}
		at = end;
	}
	if ( !found && ( flags & JS_APL_DEL ) == 0 ) {
		if ( !first ) ao_put(&w, (CONST UB *)",", 1);
		ao_quote(&w, (CONST UB *)key, kl);
		ao_put(&w, (CONST UB *)":", 1);
		ao_entry(&w, NULL, ( name != NULL ) ? name : (CONST UB *)"", dflt ? 1 : 0,
			 ( dflt && ( flags & JS_APL_LOCK ) ) ? 1 : -1, data, nodata);
	}
	ao_put(&w, (CONST UB *)"}", 1);
	if ( out == NULL ) {
		return w.n;
	}
	if ( w.n + 1 > max ) {
		return E_LIMIT;
	}
	out[w.n] = 0;
	return w.n;
}
