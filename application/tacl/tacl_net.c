/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_net.c
 *	TACL: one HTTP or HTTPS request and its answer, for btron:net's
 *	fetch (docs/design/11-desktop.md 11.35.2). A host of this machine
 *	or of a network kept from the Internet is reached only with the leave
 *	declared for it (TH_NET_LOCAL), looked at on the address resolved.
 *
 *	Done by a job's own thread (tacl_job.c), which may wait as long as
 *	the other side takes: the loop of the run goes on, and the job is
 *	stopped by its flag, looked at between every wait. HTTPS is the
 *	system's TLS for programs (lib/libtls on mbed TLS, include/ts/tls.h):
 *	the server's certificate is checked against ルート証明書 and the
 *	host's name. The answer is taken whole, a chunked body put together.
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
#include "tacl_host.h"

#define CONN_TIMEOUT	10000		/* ms to connect */
#define BODY_MAX	( 16 * 1024 * 1024 )

typedef struct {
	int		tls;
	char		host[256];
	int		port;
	char		*path;
} TN_URL;

typedef struct {
	int		s;
	TS_TLS		*tls;
	long long	until;
	volatile int	*stop;
} TN_CONN;

static int url_parse( const char *u, TN_URL *o )
{
	const char	*p, *h, *e, *c;
	long		n;

	memset(o, 0, sizeof(*o));
	if ( strncmp(u, "http://", 7) == 0 ) {
		o->port = 80;
		p = u + 7;
	} else if ( strncmp(u, "https://", 8) == 0 ) {
		o->tls = 1;
		o->port = 443;
		p = u + 8;
	} else {
		return 0;
	}
	h = p;
	while ( *p != 0 && *p != '/' && *p != '?' && *p != '#' ) p++;
	e = p;
	for ( c = h; c < e; c++ ) {
		if ( *c == '@' ) return 0;		/* user:password@ is not taken */
	}
	for ( c = e; c > h && c[-1] != ':'; c-- ) ;
	if ( c > h ) {
		o->port = atoi(c);
		e = c - 1;
	}
	n = (long)( e - h );
	if ( n <= 0 || n >= (long)sizeof(o->host) || o->port <= 0 || o->port > 65535 ) return 0;
	memcpy(o->host, h, (size_t)n);
	o->host[n] = 0;
	for ( c = p; *c != 0 && *c != '#'; c++ ) ;
	n = (long)( c - p );
	o->path = (char *)malloc((size_t)n + 2);
	if ( o->path == NULL ) return 0;
	if ( n == 0 || *p != '/' ) {
		o->path[0] = '/';
		memcpy(o->path + 1, p, (size_t)n);
		o->path[n + 1] = 0;
	} else {
		memcpy(o->path, p, (size_t)n);
		o->path[n] = 0;
	}
	return 1;
}

/* Until the socket can be read or written, the time is up, or the job is to stop */
static int sock_wait( TN_CONN *c, short ev )
{
	struct pollfd	p;

	for ( ;; ) {
		p.fd = c->s;
		p.events = ev;
		p.revents = 0;
		if ( so_poll(&p, 1, 50) > 0 ) return E_OK;
		if ( *c->stop ) return E_ABORT;
		if ( th_now_ms() >= c->until ) return E_TMOUT;
	}
}

/* The secure connection's wait between tries: FALSE when the job is to stop */
static BOOL tls_wait( void *arg )
{
	TN_CONN		*c = (TN_CONN *)arg;
	struct pollfd	p;

	p.fd = c->s;
	p.events = POLLIN;
	p.revents = 0;
	(void)so_poll(&p, 1, 20);
	return (BOOL)( !*c->stop && th_now_ms() < c->until );
}

/*
 * Whether an address (as so_resolve gives it) is of this machine or of a
 * network kept from the Internet: this network, the private ones, the
 * shared one of a provider, loopback, link-local, multicast and the
 * reserved block with the broadcast address
 */
static int addr_local( UINT a )
{
	static const struct { unsigned char n[4], m[4]; } nets[] = {
		{ { 0, 0, 0, 0 },	{ 255, 0, 0, 0 } },
		{ { 10, 0, 0, 0 },	{ 255, 0, 0, 0 } },
		{ { 100, 64, 0, 0 },	{ 255, 192, 0, 0 } },
		{ { 127, 0, 0, 0 },	{ 255, 0, 0, 0 } },
		{ { 169, 254, 0, 0 },	{ 255, 255, 0, 0 } },
		{ { 172, 16, 0, 0 },	{ 255, 240, 0, 0 } },
		{ { 192, 168, 0, 0 },	{ 255, 255, 0, 0 } },
		{ { 224, 0, 0, 0 },	{ 240, 0, 0, 0 } },
		{ { 240, 0, 0, 0 },	{ 240, 0, 0, 0 } },
	};
	size_t	i;

	for ( i = 0; i < sizeof(nets) / sizeof(nets[0]); i++ ) {
		UINT	n = SO_IPADDR(nets[i].n[0], nets[i].n[1], nets[i].n[2], nets[i].n[3]);
		UINT	m = SO_IPADDR(nets[i].m[0], nets[i].m[1], nets[i].m[2], nets[i].m[3]);

		if ( ( a & m ) == n ) return 1;
	}
	return 0;
}

static int tcp_connect( TN_CONN *c, const char *host, int port, int net )
{
	struct sockaddr_in	sa;
	UINT			addr = 0;
	long long		until = c->until;
	ER			er;

	if ( strcmp(host, "localhost") == 0 ) {
		addr = SO_IPADDR(127, 0, 0, 1);
	} else if ( so_resolve(host, &addr) < E_OK ) {
		return E_NOEXS;
	}
	/* the address the connection goes to, whatever the name said (TH_NET_*) */
	if ( ( net & ( addr_local(addr) ? TH_NET_LOCAL : TH_NET_PUBLIC ) ) == 0 ) return E_OACV;
	c->s = so_socket(AF_INET, SOCK_STREAM, 0);
	if ( c->s < 0 ) return c->s;
	(void)so_fcntl(c->s, F_SETFL, O_NONBLOCK);
	memset(&sa, 0, sizeof(sa));
	sa.sin_len = sizeof(sa);
	sa.sin_family = AF_INET;
	sa.sin_port = so_htons((UH)port);
	sa.sin_addr.s_addr = addr;
	er = so_connect(c->s, (struct sockaddr *)&sa, sizeof(sa));
	if ( er == E_BUSY ) {
		INT		e = 0;
		socklen_t	el = sizeof(e);

		c->until = th_now_ms() + CONN_TIMEOUT;
		er = sock_wait(c, POLLOUT);
		c->until = until;
		if ( er >= E_OK && so_getsockopt(c->s, SOL_SOCKET, SO_ERROR, &e, &el) >= E_OK && e != 0 ) er = E_IO;
	}
	return er;
}

static int conn_send( TN_CONN *c, const void *buf, long len )
{
	long	done = 0;

	if ( c->tls != NULL ) return ( ts_tls_write(c->tls, buf, (INT)len) == (INT)len ) ? E_OK : E_IO;
	while ( done < len ) {
		INT	n = so_send(c->s, (const UB *)buf + done, (SZ)( len - done ), 0);

		if ( n > 0 ) {
			done += n;
			continue;
		}
		if ( n < 0 && n != E_BUSY && n != E_TMOUT ) return n;
		if ( sock_wait(c, POLLOUT) < E_OK ) return E_TMOUT;
	}
	return E_OK;
}

/* Bytes that came, 0 at the end, < 0 an error */
static int conn_recv( TN_CONN *c, void *buf, int len )
{
	int	n;

	if ( c->tls != NULL ) return ts_tls_read(c->tls, buf, len);
	n = sock_wait(c, POLLIN);
	if ( n < E_OK ) return n;
	n = so_recv(c->s, buf, len, 0);
	return ( n < 0 ) ? E_IO : n;
}

/* A header's value, the name in any case; NULL none */
static const char *hdr_find( const char *h, const char *name, long *p_len )
{
	size_t	nl = strlen(name);

	while ( h != NULL && *h != 0 ) {
		const char	*e = strstr(h, "\r\n");
		size_t		ll = ( e != NULL ) ? (size_t)( e - h ) : strlen(h);

		if ( ll > nl && h[nl] == ':' && strncasecmp(h, name, nl) == 0 ) {
			const char	*v = h + nl + 1;

			while ( *v == ' ' || *v == '\t' ) v++;
			*p_len = (long)ll - (long)( v - h );
			return v;
		}
		h = ( e != NULL ) ? e + 2 : NULL;
	}
	return NULL;
}

/* What is to be sent first: the request line, Host, the script's headers, the length */
static char *request_head( const char *method, const TN_URL *u, const char *head, long blen )
{
	size_t	n = strlen(method) + strlen(u->path) + strlen(u->host) + ( head != NULL ? strlen(head) : 0 ) + 256;
	char	*r = (char *)malloc(n), *p;
	int	ua = 0;

	if ( r == NULL ) return NULL;
	p = r + sprintf(r, "%s %s HTTP/1.1\r\n", method, u->path);
	if ( ( u->tls && u->port == 443 ) || ( !u->tls && u->port == 80 ) ) p += sprintf(p, "Host: %s\r\n", u->host);
	else p += sprintf(p, "Host: %s:%d\r\n", u->host, u->port);
	for ( const char *h = head; h != NULL && *h != 0; ) {
		const char	*e = strchr(h, '\n'), *c;
		size_t		ll = ( e != NULL ) ? (size_t)( e - h ) : strlen(h);

		if ( ll > 0 && h[ll - 1] == '\r' ) ll--;
		c = (const char *)memchr(h, ':', ll);
		if ( c != NULL && c > h ) {
			size_t	nl = (size_t)( c - h );

			if ( !( nl == 14 && strncasecmp(h, "Content-Length", 14) == 0 )
			  && !( nl == 4 && strncasecmp(h, "Host", 4) == 0 )
			  && !( nl == 10 && strncasecmp(h, "Connection", 10) == 0 ) ) {
				if ( nl == 10 && strncasecmp(h, "User-Agent", 10) == 0 ) ua = 1;
				memcpy(p, h, ll);
				p += ll;
				*p++ = '\r';
				*p++ = '\n';
			}
		}
		h = ( e != NULL ) ? e + 1 : NULL;
	}
	if ( !ua ) p += sprintf(p, "User-Agent: TessronOS-TACL/1.0\r\n");
	if ( blen > 0 || strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 || strcmp(method, "PATCH") == 0 ) {
		p += sprintf(p, "Content-Length: %ld\r\n", blen);
	}
	strcpy(p, "Connection: close\r\n\r\n");
	return r;
}

/* The words of a TLS error, in *why */
static void tls_why( int err, char *why, size_t max )
{
	char	e[96];

	ts_tls_strerror(err, e, sizeof(e));
	snprintf(why, max, "TLS: %s (-0x%04x)", e, (unsigned)-err);
}

/*
 * The request q (TH_J_FETCH) made and its answer taken: E_OK with the
 * status, the header lines, the body; or an error, with words of why in
 * *head.
 */
int tn_fetch( const TH_JOBREQ *q, volatile int *stop, int *status, char **head, unsigned char **body, long *blen )
{
	TN_URL		u;
	TN_CONN		c;
	char		*req = NULL, why[512];
	unsigned char	*raw = NULL;
	long		n = 0, cap = 0, i, hend = -1;
	int		er = E_OK, err = 0, net;

	*status = 0;
	*head = NULL;
	*body = NULL;
	*blen = 0;
	why[0] = 0;
	memset(&c, 0, sizeof(c));
	c.s = -1;
	c.stop = stop;
	c.until = th_now_ms() + ( q->tmo > 0 ? q->tmo : 30000 );
	if ( !url_parse(q->url != NULL ? q->url : "", &u) ) {
		*head = strdup("http: か https: の URL ではありません");
		free(u.path);
		return E_PAR;
	}
	net = th_net_leave(u.host);
	if ( net <= 0 ) {
		er = E_OACV;
		snprintf(why, sizeof(why), "%s につなぐ許可を、台本は宣言していません(network か network:%s が要ります)", u.host, u.host);
		goto done;
	}
	er = tcp_connect(&c, u.host, u.port, net);
	if ( er == E_OACV ) {
		if ( net & TH_NET_LOCAL ) {
			snprintf(why, sizeof(why), "%s はインターネットのアドレスです(network か network:%s の宣言が要ります)", u.host, u.host);
		} else {
			snprintf(why, sizeof(why), "%s はこのマシンか家庭・会社の中のネットワークのアドレスです(network:local の宣言が要ります)", u.host);
		}
		goto done;
	}
	if ( er < E_OK ) {
		snprintf(why, sizeof(why), "%s:%d につながりません", u.host, u.port);
		goto done;
	}
	if ( u.tls ) {
		c.tls = ts_tls_open(c.s, u.host, q->tmo > 0 ? q->tmo : 30000, tls_wait, &c, &err);
		if ( c.tls == NULL ) {
			tls_why(err, why, sizeof(why));
			er = ( err == TS_TLS_E_STOPPED && *stop ) ? E_ABORT : E_IO;
			goto done;
		}
	}
	req = request_head(q->text != NULL && q->text[0] != 0 ? q->text : "GET", &u, q->head, q->dlen);
	if ( req == NULL ) {
		er = E_NOMEM;
		goto done;
	}
	er = conn_send(&c, req, (long)strlen(req));
	if ( er >= E_OK && q->dlen > 0 ) er = conn_send(&c, q->data, q->dlen);
	if ( er < E_OK ) {
		snprintf(why, sizeof(why), "送れませんでした");
		goto done;
	}
	for ( ;; ) {
		int	k;

		if ( n + 4096 > cap ) {
			unsigned char	*nb = (unsigned char *)realloc(raw, (size_t)( cap = cap * 2 + 16384 ));

			if ( nb == NULL ) {
				er = E_NOMEM;
				goto done;
			}
			raw = nb;
		}
		k = conn_recv(&c, raw + n, (int)( cap - n - 1 ));
		if ( k == 0 ) break;
		if ( k < 0 ) {
			if ( *stop ) {
				er = E_ABORT;
				goto done;
			}
			if ( n > 0 ) break;		/* what came is the answer */
			er = ( k == E_TMOUT ) ? E_TMOUT : E_IO;
			snprintf(why, sizeof(why), "答えがありません");
			goto done;
		}
		n += k;
		if ( n > BODY_MAX ) break;
	}
	for ( i = 0; i + 3 < n; i++ ) {
		if ( raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n' ) {
			hend = i;
			break;
		}
	}
	if ( hend < 0 || n < 12 || memcmp(raw, "HTTP/", 5) != 0 ) {
		er = E_OBJ;
		snprintf(why, sizeof(why), "HTTP の答えではありません");
		goto done;
	}
	{
		const unsigned char	*sp = (const unsigned char *)memchr(raw, ' ', (size_t)hend);
		const unsigned char	*l = (const unsigned char *)memchr(raw, '\n', (size_t)hend);
		long			hl = ( l != NULL ) ? hend - (long)( l + 1 - raw ) : 0, bl = n - ( hend + 4 ), v;
		const char		*cv;

		*status = ( sp != NULL ) ? atoi((const char *)sp + 1) : 0;
		*head = (char *)malloc((size_t)hl + 3);
		*body = (unsigned char *)malloc((size_t)bl + 1);
		if ( *head == NULL || *body == NULL ) {
			er = E_NOMEM;
			goto done;
		}
		if ( hl > 0 ) memcpy(*head, l + 1, (size_t)hl);
		memcpy(*head + hl, "\r\n", 3);
		memcpy(*body, raw + hend + 4, (size_t)bl);
		cv = hdr_find(*head, "Transfer-Encoding", &v);
		if ( cv != NULL && v >= 7 && strncasecmp(cv, "chunked", 7) == 0 ) {
			bl = ts_http_unchunk(*body, bl);
			if ( bl < 0 ) {
				er = E_OBJ;
				snprintf(why, sizeof(why), "HTTP の chunked の本文が壊れています");
				goto done;
			}
			cv = NULL;		/* chunked: Content-Length is not looked at */
		} else {
			cv = hdr_find(*head, "Content-Length", &v);
		}
		if ( cv != NULL ) {
			long	cl = atol(cv);

			if ( cl >= 0 && cl < bl ) bl = cl;
		}
		(*body)[bl] = 0;
		*blen = bl;
	}
    done:
	if ( c.tls != NULL ) ts_tls_close(c.tls);
	if ( c.s >= 0 ) (void)so_close(c.s);
	free(req);
	free(raw);
	free(u.path);
	if ( er < E_OK ) {
		free(*head);
		free(*body);
		*body = NULL;
		*blen = 0;
		*head = strdup(why[0] != 0 ? why : ( er == E_ABORT ? "中止しました" : "失敗しました" ));
	}
	return er;
}
