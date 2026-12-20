/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	json.h
 *	JSON reader (design 18.15)
 *
 *	A value is a span of the text: where it starts and how many bytes
 *	it covers. Nothing is copied or allocated while reading; members and
 *	elements are found by walking the text, and a string is unescaped
 *	only when it is taken out with js_str.
 *
 *	js_parse checks the whole text once. The walking calls after it
 *	stop at the end of the span they are given and answer "not there"
 *	on anything they cannot read, so a span from js_parse or js_span is
 *	safe to walk.
 *
 *	This is the one JSON reader of the system: the kernel's layers use
 *	it, and a program links the same file (lib/libjson).
 */

#ifndef __TS_JSON_H__
#define __TS_JSON_H__

#ifdef __cplusplus
extern "C" {
#endif

/* What a value is */
#define JS_NONE		0
#define JS_OBJECT	1
#define JS_ARRAY	2
#define JS_STRING	3
#define JS_NUMBER	4
#define JS_TRUE		5
#define JS_FALSE	6
#define JS_NULL		7

typedef struct {
	CONST UB	*s;		/* first byte of the value */
	INT		len;		/* bytes it covers */
} T_JSON;

/* The value the whole text is, after checking that it is well formed */
IMPORT ER   js_parse( CONST UB *text, INT len, T_JSON *root );

/*
 * The value that starts at an offset of a text (blanks before it are
 * passed over), without looking at the rest of the text. For callers
 * that keep offsets into a buffer rather than spans.
 */
IMPORT ER   js_span( CONST UB *text, INT len, INT at, T_JSON *v );

IMPORT INT  js_type( CONST T_JSON *v );

/* A member of an object by name; E_NOEXS when there is none */
IMPORT ER   js_get( CONST T_JSON *obj, CONST char *name, T_JSON *val );

/*
 * The elements of an array (or the values of an object's members) one
 * after another: start with it->s == NULL; answers FALSE after the last.
 */
IMPORT BOOL js_next( CONST T_JSON *arr, T_JSON *it );
IMPORT INT  js_count( CONST T_JSON *arr );

/*
 * A string's text, unescaped into UTF-8 and ended with 0. Answers its
 * length, E_PAR when the value is not a string, E_LIMIT when it does not
 * fit (what fits is written).
 */
IMPORT INT  js_str( CONST T_JSON *v, UB *out, INT max );

/* A number's value, whole part only; E_PAR when it is not a number */
IMPORT ER   js_num( CONST T_JSON *v, D *p_num );

/* true or false; the default for anything else */
IMPORT BOOL js_bool( CONST T_JSON *v, BOOL dflt );

/* A member taken out at once: answers the default when it is missing */
IMPORT INT  js_get_str( CONST T_JSON *obj, CONST char *name, UB *out, INT max );
IMPORT D    js_get_num( CONST T_JSON *obj, CONST char *name, D dflt );
IMPORT BOOL js_get_bool( CONST T_JSON *obj, CONST char *name, BOOL dflt );

/*
 * The text with a member of one of its objects (obj, a span of text) set
 * to a string (val, which needs no escapes): in place of the member's
 * value where there is one, else put last in the object. Every other byte
 * stays as it was. The new text into out (max bytes, ended with 0);
 * answers its length, E_PAR when obj is no object, E_LIMIT when it does
 * not fit.
 */
IMPORT INT  js_set_str( CONST UB *text, INT len, CONST T_JSON *obj, CONST char *name, CONST char *val,
			UB *out, INT max );

/*
 * The links an applist keeps in the data of its entries (design
 * 11.35.3). The data of an entry is a string whose contents the program
 * decides; a <link> of xmlTAD written in it is a link of the object, as
 * one in a record is, whatever the program. They are found in
 *
 *	JS_APL_META	an object's metadata: its "applist"
 *	JS_APL_LIST	an applist itself (a link's, T_VOBJ.vapplist)
 *	JS_APL_XTAD	an xmlTAD text: the applist attribute of each of its
 *			<link>, whose JSON stands with '<' and '"' written
 *			as character references
 *
 * js_apl_links gives each to fn (NULL: only counted) as the element the
 * program wrote, unescaped and ended with 0, so that what reads links
 * reads it as it reads a record; and where in the text the value of its
 * id stands, for what changes the id in place (id_plain: the value is
 * written there as it is, no escape in it). A link inside one of those
 * is not looked at. Answers how many there were, or what fn answered
 * when that was below 0 (the walk stops there).
 */
#define JS_APL_META	0
#define JS_APL_LIST	1
#define JS_APL_XTAD	2

typedef struct {
	CONST UB	*elem;		/* "<link .../>", unescaped */
	INT		elen;
	INT		id_at;		/* where the value of its id starts in the text, -1 none */
	INT		id_len;		/* the bytes it takes there */
	BOOL		id_plain;
	INT		host;		/* JS_APL_XTAD: where the <link> holding the applist starts; else -1 */
} T_JSAPL;

typedef INT (*JS_APL_FN)( CONST T_JSAPL *l, void *arg );

IMPORT INT  js_apl_links( CONST UB *text, INT len, INT form, JS_APL_FN fn, void *arg );

/*
 * An applist (the object itself: a link's T_VOBJ.vapplist, or the value
 * of "applist" in metadata; empty or NULL is {}) with its entry key made
 * anew: given name (NULL: as it was) and data (NULL: as it was;
 * JS_APL_NODATA: none). With JS_APL_DFLT it is the one the object opens
 * with ("defaultOpen" true, every other entry's false and not fixed), and
 * with JS_APL_LOCK as well fixed to it ("defaultOpenLock"); JS_APL_DEL
 * takes the entry out. An entry that is not there is put last. What the
 * other entries say, and the members of the entry not set here, stay as
 * they were written. The new applist into out (max bytes, ended with 0):
 * its length; with out NULL the length it takes (without the 0), E_PAR
 * when text is no object, E_LIMIT when it does not fit.
 */
#define JS_APL_DFLT	0x0001
#define JS_APL_LOCK	0x0002
#define JS_APL_DEL	0x0004
#define JS_APL_NODATA	0x0008

IMPORT INT  js_apl_put( CONST UB *text, INT len, CONST char *key, CONST UB *name, CONST UB *data,
			UINT flags, UB *out, INT max );

#ifdef __cplusplus
}
#endif

#endif /* __TS_JSON_H__ */
