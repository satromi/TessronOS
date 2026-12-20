/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lxp_net.c
 *	Getting a file of the mirror: HTTP/1.1 GET, over TLS (lib/libtls)
 *	for https://, the whole reply read to the end of the connection
 *	(Connection: close) and taken apart afterwards: its status, a body
 *	in chunks put together, and a redirect followed (at most
 *	REDIR_MAX). Nothing here is trusted: what comes is checked by its
 *	signature and checksums (lxp_apk.c).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/soapp.h>
#include <ts/tls.h>
#include <ts/httpchunk.h>
#include "lxpkg.h"

#define NET_TMO		30000		/* ms a wait for the server is given */
#define REDIR_MAX	5
#define URL_MAX		1024

typedef struct {
	char	host[256];
	UINT	port;
	BOOL	tls;
	char	path[URL_MAX];
} URL;

LOCAL INT url_parse( CONST char *u, URL *o )
{
	CONST char *h, *p, *c;
	SZ	hl;

	memset(o, 0, sizeof(*o));
	if ( strncmp(u, "https://", 8) == 0 ) {
		o->tls = TRUE;
		o->port = 443;
		h = u + 8;
	} else if ( strncmp(u, "http://", 7) == 0 ) {
		o->port = 80;
		h = u + 7;
	} else {
		return LXP_E_NET;
	}
	p = strchr(h, '/');
	if ( p == NULL ) p = h + strlen(h);
	c = memchr(h, ':', (size_t)( p - h ));
	hl = (SZ)( ( c != NULL ? c : p ) - h );
	if ( hl == 0 || hl >= (SZ)sizeof(o->host) ) return LXP_E_NET;
	memcpy(o->host, h, (size_t)hl);
	if ( c != NULL ) o->port = (UINT)strtoul(c + 1, NULL, 10);
	if ( strlen(p) + 1 >= sizeof(o->path) ) return LXP_E_NET;
	strcpy(o->path, ( *p == 0 ) ? "/" : p);
	return E_OK;
}

LOCAL BOOL tls_wait( void *arg )
{
	struct pollfd	p;

	p.fd = *(INT *)arg;
	p.events = POLLIN;
	p.revents = 0;
	(void)so_poll(&p, 1, 20);
	return TRUE;
}

LOCAL INT sock_open( CONST URL *u )
{
	struct sockaddr_in	sa;
	UINT			addr = 0;
	INT			s;
	ER			er;

	if ( so_resolve(u->host, &addr) < E_OK ) return LXP_E_NET;
	s = so_socket(AF_INET, SOCK_STREAM, 0);
	if ( s < 0 ) return s;
	memset(&sa, 0, sizeof(sa));
	sa.sin_len = sizeof(sa);
	sa.sin_family = AF_INET;
	sa.sin_port = so_htons((UH)u->port);
	sa.sin_addr.s_addr = addr;
	er = so_connect(s, (struct sockaddr *)&sa, sizeof(sa));
	if ( er < E_OK ) {
		(void)so_close(s);
		return LXP_E_NET;
	}
	return s;
}

/* The whole reply, to the end of the connection */
LOCAL INT exchange( CONST URL *u, LXBUF *raw, char *why, INT whymax )
{
	char	req[URL_MAX + 512], buf[16384];
	TS_TLS	*t = NULL;
	INT	s, n, err = 0, r = E_OK;

	s = sock_open(u);
	if ( s < 0 ) {
		snprintf(why, (size_t)whymax, "cannot connect to %s", u->host);
		return LXP_E_NET;
	}
	if ( u->tls ) {
		t = ts_tls_open(s, u->host, NET_TMO, tls_wait, &s, &err);
		if ( t == NULL ) {
			char	e[96];

			ts_tls_strerror(err, e, sizeof(e));
			snprintf(why, (size_t)whymax, "TLS with %s: %s", u->host, e);
			(void)so_close(s);
			return LXP_E_NET;
		}
	}
	n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: lxpkg\r\n"
		     "Accept-Encoding: identity\r\nConnection: close\r\n\r\n", u->path, u->host);
	if ( ( t != NULL ) ? ( ts_tls_write(t, req, n) != n ) : ( so_send(s, req, (SZ)n, 0) != n ) ) {
		snprintf(why, (size_t)whymax, "cannot send to %s", u->host);
		r = LXP_E_NET;
	}
	while ( r >= E_OK ) {
		if ( t != NULL ) {
			n = ts_tls_read(t, buf, (INT)sizeof(buf));
		} else {
			struct pollfd	p;

			p.fd = s;
			p.events = POLLIN;
			p.revents = 0;
			if ( so_poll(&p, 1, NET_TMO) <= 0 ) {
				n = E_TMOUT;
			} else {
				n = so_recv(s, buf, sizeof(buf), 0);
			}
		}
		if ( n == 0 ) break;
		if ( n < 0 ) {
			snprintf(why, (size_t)whymax, "the reply of %s was cut (%d)", u->host, n);
			r = LXP_E_NET;
			break;
		}
		if ( lxb_add(raw, buf, n) < E_OK ) r = E_NOMEM;
	}
	if ( t != NULL ) ts_tls_close(t);
	(void)so_close(s);
	return r;
}

/* The value of header name in the head (head ends at hend), NULL when there is none */
LOCAL CONST char *header( CONST char *head, CONST char *hend, CONST char *name, SZ *p_len )
{
	CONST char *p = strstr(head, "\r\n");
	SZ	nl = (SZ)strlen(name);

	while ( p != NULL && p < hend ) {
		p += 2;
		if ( strncasecmp(p, name, (size_t)nl) == 0 && p[nl] == ':' ) {
			CONST char *v = p + nl + 1, *e;

			while ( *v == ' ' || *v == '\t' ) v++;
			e = strstr(v, "\r\n");
			if ( e == NULL ) e = hend;
			*p_len = (SZ)( e - v );
			return v;
		}
		p = strstr(p, "\r\n");
	}
	return NULL;
}

EXPORT INT lxp_get( CONST char *url, LXBUF *out, char *why, INT whymax )
{
	char	cur[URL_MAX];
	URL	u;
	INT	hop, r;

	if ( strlen(url) >= sizeof(cur) ) return LXP_E_NET;
	strcpy(cur, url);
	for ( hop = 0; hop <= REDIR_MAX; hop++ ) {
		LXBUF		raw = { NULL, 0, 0 };
		CONST char	*hend, *v;
		SZ		vl, body, len;
		INT		status;

		r = url_parse(cur, &u);
		if ( r < E_OK ) {
			snprintf(why, (size_t)whymax, "not a URL: %s", cur);
			return r;
		}
		r = exchange(&u, &raw, why, whymax);
		if ( r < E_OK ) {
			lxb_free(&raw);
			return r;
		}
		hend = ( raw.p != NULL ) ? strstr((CONST char *)raw.p, "\r\n\r\n") : NULL;
		if ( hend == NULL || strncmp((CONST char *)raw.p, "HTTP/1.", 7) != 0 ) {
			snprintf(why, (size_t)whymax, "%s did not answer in HTTP", u.host);
			lxb_free(&raw);
			return LXP_E_NET;
		}
		status = atoi((CONST char *)raw.p + 9);
		body = (SZ)( hend + 4 - (CONST char *)raw.p );
		if ( status == 301 || status == 302 || status == 303 || status == 307 || status == 308 ) {
			v = header((CONST char *)raw.p, hend, "Location", &vl);
			if ( v == NULL || vl >= (SZ)sizeof(cur) ) {
				lxb_free(&raw);
				return LXP_E_HTTP;
			}
			if ( *v == '/' ) {			/* a path on the same server */
				char	t[URL_MAX];
				INT	k = snprintf(t, sizeof(t), "%s://%s:%u", u.tls ? "https" : "http", u.host, u.port);

				if ( k + vl >= (SZ)sizeof(t) ) {
					lxb_free(&raw);
					return LXP_E_HTTP;
				}
				memcpy(t + k, v, (size_t)vl);
				t[k + vl] = 0;
				strcpy(cur, t);
			} else {
				memcpy(cur, v, (size_t)vl);
				cur[vl] = 0;
			}
			lxb_free(&raw);
			/* what came over TLS is not let go on in the clear: the
			   package and its index would no longer be the server's */
			if ( u.tls ) {
				URL	nu;

				if ( url_parse(cur, &nu) < E_OK || !nu.tls ) {
					snprintf(why, (size_t)whymax, "%s redirected from https to %s, not followed",
						 u.host, cur);
					return LXP_E_HTTP;
				}
			}
			continue;
		}
		if ( status != 200 ) {
			snprintf(why, (size_t)whymax, "%s answered %d for %s", u.host, status, u.path);
			lxb_free(&raw);
			return ( status == 404 ) ? LXP_E_NOTFOUND : LXP_E_HTTP;
		}
		len = raw.n - body;
		v = header((CONST char *)raw.p, hend, "Transfer-Encoding", &vl);
		if ( v != NULL && vl >= 7 && strncasecmp(v, "chunked", 7) == 0 ) {
			len = (SZ)ts_http_unchunk(raw.p + body, (long)len);
			if ( len < 0 ) {
				snprintf(why, (size_t)whymax, "the reply of %s is not whole", u.host);
				lxb_free(&raw);
				return LXP_E_NET;
			}
		} else if ( ( v = header((CONST char *)raw.p, hend, "Content-Length", &vl) ) != NULL ) {
			if ( (SZ)strtoull(v, NULL, 10) != len ) {
				snprintf(why, (size_t)whymax, "the reply of %s is not whole", u.host);
				lxb_free(&raw);
				return LXP_E_NET;
			}
		}
		memmove(raw.p, raw.p + body, (size_t)len);
		raw.n = len;
		raw.p[len] = 0;
		*out = raw;
		return E_OK;
	}
	snprintf(why, (size_t)whymax, "too many redirects");
	return LXP_E_HTTP;
}
