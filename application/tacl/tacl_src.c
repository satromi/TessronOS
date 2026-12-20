/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_src.c
 *	TACL: a script's text out of its record 0 (docs/design/11-desktop.md
 *	11.35.2)
 *
 *	A script is a text object: the letters of its paragraphs are the
 *	JavaScript, a paragraph a line, so that a line the person sees in
 *	基本文章編集 is the line an error names. A link put in the text
 *	stands for the object it points at: it becomes $v(n), n its place
 *	among the links of the record (1 the first). A link right after
 *	import or from is the module the script reads; it becomes the
 *	string "tacl:obj:<UUID>", which the loader of tacl_v8.cc reads the
 *	same way. Tags that only dress the letters are passed over; a <tab/>
 *	is a tab and a <br/> a new line. A record with no paragraph is taken
 *	as its letters alone.
 *
 *	The 固有データ of an applist entry of tacl is a fragment of xmlTAD
 *	with the script's link, the arguments (<args>, JSON) and the seal
 *	(<seal>); th_data_of reads the first two.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uuid.h>
#include "tacl_host.h"

typedef struct {
	char	*s;
	long	n, cap;
	int	bad;
} SB;

static void sb_add( SB *b, const char *s, long n )
{
	if ( b->bad ) return;
	if ( b->n + n + 1 > b->cap ) {
		long	cap = ( b->cap == 0 ) ? 1024 : b->cap;
		char	*t;

		while ( cap < b->n + n + 1 ) cap *= 2;
		t = (char *)realloc(b->s, (size_t)cap);
		if ( t == NULL ) {
			b->bad = 1;
			return;
		}
		b->s = t;
		b->cap = cap;
	}
	memcpy(b->s + b->n, s, (size_t)n);
	b->n += n;
	b->s[b->n] = 0;
}

static void sb_str( SB *b, const char *s )
{
	sb_add(b, s, (long)strlen(s));
}

/* A code point as UTF-8 */
static void sb_cp( SB *b, unsigned long c )
{
	char	u[4];

	if ( c < 0x80 ) {
		u[0] = (char)c;
		sb_add(b, u, 1);
	} else if ( c < 0x800 ) {
		u[0] = (char)( 0xC0 | ( c >> 6 ) );
		u[1] = (char)( 0x80 | ( c & 0x3F ) );
		sb_add(b, u, 2);
	} else if ( c < 0x10000 ) {
		u[0] = (char)( 0xE0 | ( c >> 12 ) );
		u[1] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
		u[2] = (char)( 0x80 | ( c & 0x3F ) );
		sb_add(b, u, 3);
	} else if ( c < 0x110000 ) {
		u[0] = (char)( 0xF0 | ( c >> 18 ) );
		u[1] = (char)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
		u[2] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
		u[3] = (char)( 0x80 | ( c & 0x3F ) );
		sb_add(b, u, 4);
	}
}

/* Letters from p to e with the references undone, added to b */
static void sb_text( SB *b, const char *p, const char *e )
{
	while ( p < e ) {
		const char	*semi;

		if ( *p != '&' || ( semi = (const char *)memchr(p, ';', (size_t)( e - p )) ) == NULL || semi - p > 12 ) {
			const char	*q = p;

			while ( q < e && *q != '&' ) q++;
			if ( q == p ) q++;
			sb_add(b, p, (long)( q - p ));
			p = q;
			continue;
		}
		if ( p[1] == '#' ) {
			unsigned long	c = strtoul(p + ( ( p[2] == 'x' || p[2] == 'X' ) ? 3 : 2 ), NULL,
						    ( p[2] == 'x' || p[2] == 'X' ) ? 16 : 10);

			sb_cp(b, c);
		} else if ( semi - p == 3 && strncmp(p, "&lt;", 4) == 0 ) {
			sb_str(b, "<");
		} else if ( semi - p == 3 && strncmp(p, "&gt;", 4) == 0 ) {
			sb_str(b, ">");
		} else if ( semi - p == 4 && strncmp(p, "&amp;", 5) == 0 ) {
			sb_str(b, "&");
		} else if ( semi - p == 5 && strncmp(p, "&quot;", 6) == 0 ) {
			sb_str(b, "\"");
		} else if ( semi - p == 5 && strncmp(p, "&apos;", 6) == 0 ) {
			sb_str(b, "'");
		} else {
			sb_add(b, p, (long)( semi + 1 - p ));
		}
		p = semi + 1;
	}
}

/* The tag's name at p (just after '<'): whether it is name */
static int tag_is( const char *p, const char *e, const char *name )
{
	long	n = (long)strlen(name);

	if ( e - p < n || strncmp(p, name, (size_t)n) != 0 ) return 0;
	return ( p + n == e || p[n] == ' ' || p[n] == '/' || p[n] == '>' || p[n] == '\t' || p[n] == '\n' || p[n] == '\r' );
}

/* An attribute's value in the tag from p to e (the references undone): its length, -1 none */
static long attr_of( const char *p, const char *e, const char *name, char *out, long max )
{
	long	n = (long)strlen(name);
	const char *q;

	for ( q = p; q + n + 2 <= e; q++ ) {
		if ( ( q == p || q[-1] == ' ' || q[-1] == '\t' || q[-1] == '\n' ) && strncmp(q, name, (size_t)n) == 0
		  && q[n] == '=' && ( q[n + 1] == '"' || q[n + 1] == '\'' ) ) {
			char		quote = q[n + 1];
			const char	*v = q + n + 2, *ve = v;
			SB		b;
			long		len;

			while ( ve < e && *ve != quote ) ve++;
			memset(&b, 0, sizeof(b));
			sb_text(&b, v, ve);
			if ( b.bad ) return -1;
			len = b.n;
			if ( max > 0 ) {
				long	k = ( len < max - 1 ) ? len : max - 1;

				if ( b.s != NULL ) memcpy(out, b.s, (size_t)k);
				out[k] = 0;
			}
			free(b.s);
			return len;
		}
	}
	return -1;
}

/*
 * The object a link's id names: the UUID, after a volume's and its
 * slash when it has one, before a file name's _0.xtad when it has one
 */
static int link_target( const char *tag, const char *e, TH_UUID *u )
{
	char		id[160], one[40];
	const char	*s;
	long		n = attr_of(tag, e, "id", id, sizeof(id));

	if ( n <= 0 ) return E_PAR;
	s = strrchr(id, '/');
	s = ( s != NULL ) ? s + 1 : id;
	if ( strlen(s) < 36 ) return E_PAR;
	memcpy(one, s, 36);
	one[36] = 0;
	return ( ts_str_to_uuid(one, (TS_UUID *)u) >= E_OK ) ? E_OK : E_PAR;
}

/* The text b holds ends in the word import or from: a link put there is a module */
static int after_import( const SB *b )
{
	long	i = b->n;

	while ( i > 0 && ( b->s[i - 1] == ' ' || b->s[i - 1] == '\t' || b->s[i - 1] == '\n' || b->s[i - 1] == '\r' ) ) i--;
	if ( i >= 4 && strncmp(b->s + i - 4, "from", 4) == 0 ) {
		i -= 4;
	} else if ( i >= 6 && strncmp(b->s + i - 6, "import", 6) == 0 ) {
		i -= 6;
	} else {
		return 0;
	}
	if ( i == 0 ) return 1;
	{
		char	c = b->s[i - 1];

		return !( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_'
			  || c == '$' || ( c & 0x80 ) != 0 );
	}
}

int th_src_of( const char *xml, long len, TH_SRC *s )
{
	SB		b;
	const char	*p = xml, *e = xml + len;
	int		has_p = 0, in_p = 0, cap = 0;
	long		i;

	memset(s, 0, sizeof(*s));
	memset(&b, 0, sizeof(b));
	for ( i = 0; i + 2 < len; i++ ) {
		if ( xml[i] == '<' && xml[i + 1] == 'p' && ( xml[i + 2] == '>' || xml[i + 2] == ' ' ) ) {
			has_p = 1;
			break;
		}
	}
	sb_add(&b, "", 0);
	while ( p < e ) {
		const char	*lt = (const char *)memchr(p, '<', (size_t)( e - p )), *gt, *t;

		if ( lt == NULL ) lt = e;
		if ( lt > p && ( in_p || !has_p ) ) sb_text(&b, p, lt);
		if ( lt == e ) break;
		if ( e - lt >= 4 && strncmp(lt, "<!--", 4) == 0 ) {
			const char	*end = NULL;

			for ( t = lt + 4; t + 3 <= e; t++ ) {
				if ( strncmp(t, "-->", 3) == 0 ) { end = t + 3; break; }
			}
			p = ( end != NULL ) ? end : e;
			continue;
		}
		gt = (const char *)memchr(lt, '>', (size_t)( e - lt ));
		if ( gt == NULL ) break;
		t = lt + 1;
		if ( tag_is(t, gt, "p") ) {
			in_p = ( gt[-1] != '/' );
			if ( !in_p ) sb_str(&b, "\n");
		} else if ( tag_is(t, gt, "/p") ) {
			if ( in_p ) sb_str(&b, "\n");
			in_p = 0;
		} else if ( ( in_p || !has_p ) && tag_is(t, gt, "br") ) {
			sb_str(&b, "\n");
		} else if ( ( in_p || !has_p ) && tag_is(t, gt, "tab") ) {
			sb_str(&b, "\t");
		} else if ( tag_is(t, gt, "link") ) {
			TH_UUID	u;
			char	us[40], num[40];

			if ( link_target(t, gt, &u) >= E_OK ) {
				if ( s->nlinks == cap ) {
					int	ncap = ( cap == 0 ) ? 8 : cap * 2;
					TH_UUID	*nl = (TH_UUID *)realloc(s->links, sizeof(TH_UUID) * (size_t)ncap);

					if ( nl == NULL ) {
						b.bad = 1;
						break;
					}
					s->links = nl;
					cap = ncap;
				}
				s->links[s->nlinks++] = u;
				if ( in_p || !has_p ) {
					if ( after_import(&b) ) {
						th_uuid_str(&u, us);
						sb_str(&b, "\"tacl:obj:");
						sb_str(&b, us);
						sb_str(&b, "\"");
					} else {
						snprintf(num, sizeof(num), "$v(%d)", s->nlinks);
						sb_str(&b, num);
					}
				}
			}
			/* the link's own letters, its name, are no part of the script */
			if ( gt[-1] != '/' ) {
				const char	*q;

				for ( q = gt + 1; q + 7 <= e; q++ ) {
					if ( strncmp(q, "</link>", 7) == 0 ) break;
				}
				gt = ( q + 7 <= e ) ? q + 6 : e - 1;
			}
		}
		p = gt + 1;
	}
	if ( b.bad ) {
		free(b.s);
		free(s->links);
		memset(s, 0, sizeof(*s));
		return E_NOMEM;
	}
	s->src = b.s;
	s->len = b.n;
	return E_OK;
}

void th_src_free( TH_SRC *s )
{
	free(s->src);
	free(s->links);
	memset(s, 0, sizeof(*s));
}

int th_load( const TH_UUID *u, TH_SRC *s )
{
	unsigned char	*buf = NULL;
	long		len = 0;
	int		er;

	memset(s, 0, sizeof(*s));
	/*
	 * the record as it was hashed for the leave (th_src_take); a module
	 * that was not, such as one import() names as the script runs, only
	 * when the person allows it (th_seal_extra)
	 */
	er = th_src_take(u, &buf, &len);
	if ( er == E_NOEXS ) {
		er = th_seal_extra(u);
		if ( er >= E_OK ) er = th_src_take(u, &buf, &len);
		if ( er == E_NOEXS ) er = th_rec_read(u, 0, 0, &buf, &len);
	}
	if ( er < E_OK ) return er;
	er = th_src_of((const char *)buf, len, s);
	free(buf);
	return er;
}

int th_data_of( const char *data, TH_UUID *script, char **args )
{
	const char	*e = data + strlen(data), *l, *a;
	int		er = E_NOEXS;

	*args = NULL;
	l = strstr(data, "<link");
	if ( l != NULL ) {
		const char	*gt = strchr(l, '>');

		if ( gt != NULL ) er = link_target(l + 1, gt, script);
	}
	a = strstr(data, "<args>");
	if ( a != NULL ) {
		const char	*ae = strstr(a, "</args>");
		SB		b;

		if ( ae == NULL ) ae = e;
		memset(&b, 0, sizeof(b));
		sb_add(&b, "", 0);
		sb_text(&b, a + 6, ae);
		if ( b.bad ) {
			free(b.s);
			return E_NOMEM;
		}
		*args = b.s;
	}
	return er;
}
