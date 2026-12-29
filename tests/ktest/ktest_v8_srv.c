/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_srv.c
 *	The HTTP server on the loopback interface the tests of ブラウザ take
 *	their pages from. What it answers for a path is in the tables of
 *	the files the tests are in (v8_srv_*, SRV_ENT).
 */

#include "ktest_v8_int.h"

LOCAL volatile INT	srv_sock = -1;
EXPORT volatile BOOL	srv_stop;
EXPORT volatile INT	srv_seen;
EXPORT char		srv_path[SEEN_MAX][40];
LOCAL ID		srv_done;
EXPORT char	srv_body[128];		/* what the last POST carried */

EXPORT void srv_put( INT s, CONST char *t )
{
	(void)so_send(s, t, knl_strlen(t), 0);
}

EXPORT void srv_num( char *b, UW v, INT base )
{
	char	t[12];
	INT	n = 0, i = 0;

	do {
		t[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while ( v != 0 );
	while ( n > 0 ) b[i++] = t[--n];
	b[i] = '\0';
}

/* The value of a header of the request, as a number; -1 when it has none */
LOCAL INT srv_hdr_num( CONST char *req, INT n, CONST char *name )
{
	INT	at = find_text(req, n, name), v = 0;

	if ( at < 0 ) return -1;
	for ( at += (INT)knl_strlen(name); at < n && req[at] == ' '; at++ ) ;
	while ( at < n && req[at] >= '0' && req[at] <= '9' ) v = v * 10 + ( req[at++] - '0' );
	return v;
}

/* SHA-1 of n bytes (at most 119: one or two blocks), for the WebSocket handshake */
EXPORT void srv_sha1( CONST UB *m, INT n, UB out[20] )
{
	UB	blk[128];
	UW	h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
	UW	w[80], a, b, c, d, e, f, k, t;
	INT	len, i, j;
	UD	bits = (UD)n * 8;

	len = ( n + 9 + 63 ) / 64 * 64;
	knl_memset(blk, 0, sizeof(blk));
	knl_memcpy(blk, m, n);
	blk[n] = 0x80;
	for ( i = 0; i < 8; i++ ) blk[len - 1 - i] = (UB)( bits >> ( 8 * i ) );
	for ( j = 0; j < len; j += 64 ) {
		for ( i = 0; i < 16; i++ ) {
			w[i] = ( (UW)blk[j + 4 * i] << 24 ) | ( (UW)blk[j + 4 * i + 1] << 16 )
			     | ( (UW)blk[j + 4 * i + 2] << 8 ) | blk[j + 4 * i + 3];
		}
		for ( i = 16; i < 80; i++ ) {
			t = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
			w[i] = ( t << 1 ) | ( t >> 31 );
		}
		a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4];
		for ( i = 0; i < 80; i++ ) {
			if ( i < 20 )      { f = ( b & c ) | ( ~b & d );           k = 0x5A827999; }
			else if ( i < 40 ) { f = b ^ c ^ d;                       k = 0x6ED9EBA1; }
			else if ( i < 60 ) { f = ( b & c ) | ( b & d ) | ( c & d ); k = 0x8F1BBCDC; }
			else               { f = b ^ c ^ d;                       k = 0xCA62C1D6; }
			t = ( ( a << 5 ) | ( a >> 27 ) ) + f + e + k + w[i];
			e = d; d = c; c = ( b << 30 ) | ( b >> 2 ); b = a; a = t;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
	}
	for ( i = 0; i < 20; i++ ) out[i] = (UB)( h[i / 4] >> ( 24 - 8 * ( i % 4 ) ) );
}

EXPORT void srv_base64( CONST UB *m, INT n, char *out )
{
	static CONST char tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	INT	i, o = 0;
	UW	v;

	for ( i = 0; i < n; i += 3 ) {
		v = (UW)m[i] << 16 | ( i + 1 < n ? (UW)m[i + 1] << 8 : 0 ) | ( i + 2 < n ? m[i + 2] : 0 );
		out[o++] = tab[( v >> 18 ) & 63];
		out[o++] = tab[( v >> 12 ) & 63];
		out[o++] = ( i + 1 < n ) ? tab[( v >> 6 ) & 63] : '=';
		out[o++] = ( i + 2 < n ) ? tab[v & 63] : '=';
	}
	out[o] = '\0';
}

/* Whether the socket has something to read within 'ms' */
EXPORT BOOL srv_wait( INT s, INT ms )
{
	fd_set	rs;

	FD_ZERO(&rs);
	FD_SET(s, &rs);
	return so_select(s + 1, &rs, NULL, NULL, ms) > 0;
}

/* Exactly n bytes, or FALSE when the peer went or 10 s passed */
EXPORT BOOL srv_read( INT s, UB *p, INT n )
{
	INT	k;

	while ( n > 0 ) {
		if ( !srv_wait(s, 10000) ) return FALSE;
		k = so_recv(s, p, n, 0);
		if ( k <= 0 ) return FALSE;
		p += k;
		n -= k;
	}
	return TRUE;
}
EXPORT volatile BOOL	push_busy;		/* a push task has a connection */
EXPORT BOOL		srv_taken;		/* the connection is another task's to close */

/* Connections held open unanswered (srv_keep) until the server ends */
#define SRV_HOLD	4
LOCAL INT	srv_hold[SRV_HOLD];
LOCAL INT	srv_nhold;

LOCAL BOOL srv_held( INT s )
{
	INT	i;

	for ( i = 0; i < srv_nhold; i++ ) {
		if ( srv_hold[i] == s ) return TRUE;
	}
	return FALSE;
}

/* The connection of a request left unanswered, or half answered, held open until the server ends */
EXPORT void srv_keep( INT s )
{
	if ( srv_nhold < SRV_HOLD ) srv_hold[srv_nhold++] = s;
}

/* Whether 's' begins with 'p' */
EXPORT BOOL srv_begins( CONST char *s, CONST char *p )
{
	while ( *p != '\0' && *s == *p ) {
		s++;
		p++;
	}
	return (BOOL)( *p == '\0' );
}

/* An answer: the header lines up to the length's name, then the length and the body (size 0: a text, up to its end) */
EXPORT void srv_body_out( INT s, CONST char *head, CONST void *body, SZ size )
{
	char	num[16];

	if ( size == 0 ) size = knl_strlen((CONST char *)body);
	srv_put(s, head);
	srv_num(num, (UW)size, 10);
	srv_put(s, num);
	srv_put(s, "\r\nConnection: close\r\n\r\n");
	(void)so_send(s, body, size, 0);
}

/* What is answered, by the files the tests are in */
LOCAL CONST SRV_ENT *CONST srv_tables[] = {
	v8_srv_win, v8_srv_keep, v8_srv_page, v8_srv_input, v8_srv_gpu, v8_srv_media,
	v8_srv_net, v8_srv_store, v8_srv_sw, v8_srv_ext, v8_srv_dev, v8_srv_proc,
};
#define SRV_TABLES	( (INT)( sizeof(srv_tables) / sizeof(srv_tables[0]) ) )

/* The row for a path: one that is the path itself goes before one that takes several */
LOCAL CONST SRV_ENT *srv_find( CONST char *path )
{
	CONST SRV_ENT	*e;
	INT		t;

	for ( t = 0; t < SRV_TABLES; t++ ) {
		for ( e = srv_tables[t]; e->path != NULL; e++ ) {
			if ( knl_strcmp(path, e->path) == 0 ) return e;
		}
	}
	for ( t = 0; t < SRV_TABLES; t++ ) {
		for ( e = srv_tables[t]; e->path != NULL; e++ ) {
			if ( e->how == SRV_SAME || !srv_begins(path, e->path) ) continue;
			if ( e->how == SRV_BEGIN || path[knl_strlen(e->path)] == '?' ) return e;
		}
	}
	return NULL;
}

/* One request: its path is noted and the page for it sent; a POST's body is kept */
LOCAL void srv_one( INT s )
{
	char		req[2048], path[40];
	INT		n = 0, k, i, head = -1, off, len;
	CONST SRV_ENT	*e;
	SRV_REQ		r;

	while ( n < (INT)sizeof(req) - 1 ) {
		k = so_recv(s, req + n, sizeof(req) - 1 - n, 0);
		if ( k <= 0 ) break;
		n += k;
		req[n] = '\0';
		if ( head < 0 ) {
			for ( i = 3; i < n; i++ ) {
				if ( req[i - 3] == '\r' && req[i - 2] == '\n' && req[i - 1] == '\r' && req[i] == '\n' ) break;
			}
			if ( i < n ) head = i + 1;
		}
		if ( head < 0 ) continue;
		/* the body of a POST, as long as its Content-Length says */
		len = ( req[0] == 'P' ) ? srv_hdr_num(req, head, "Content-Length:") : 0;
		if ( len <= 0 || n - head >= len ) break;
	}
	req[n] = '\0';
	if ( n < 5 || ( req[0] != 'G' && req[0] != 'P' ) ) return;
	off = ( req[0] == 'P' ) ? 5 : 4;
	for ( i = 0; i < (INT)sizeof(path) - 1 && req[off + i] != ' ' && req[off + i] != '\0'; i++ ) {
		path[i] = req[off + i];
	}
	path[i] = '\0';
	if ( srv_seen < SEEN_MAX ) knl_strcpy(srv_path[srv_seen], path);
	srv_seen++;
	if ( req[0] == 'P' && head > 0 ) {
		len = n - head;
		if ( len > (INT)sizeof(srv_body) - 1 ) len = sizeof(srv_body) - 1;
		knl_memcpy(srv_body, req + head, len);
		srv_body[len] = '\0';
	}

	e = srv_find(path);
	if ( e == NULL ) {
		srv_put(s, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
		return;
	}
	r.s = s;
	r.path = path;
	r.req = req;
	r.n = n;
	if ( e->fn != NULL ) e->fn(&r);
	if ( e->body != NULL ) srv_body_out(s, e->head, e->body, e->size);
	else if ( e->head != NULL ) srv_put(s, e->head);
}

LOCAL void srv_task( INT stacd, void *exinf )
{
	INT	s;

	(void)stacd;
	(void)exinf;
	while ( !srv_stop ) {
		s = so_accept(srv_sock, NULL, NULL);
		if ( s < 0 ) break;
		srv_taken = FALSE;
		if ( !srv_stop ) srv_one(s);
		if ( !srv_held(s) && !srv_taken ) (void)so_close(s);
	}
	(void)tk_sig_sem(srv_done, 1);
	tk_exd_tsk();
}

LOCAL union {
	struct sockaddr_in	in;
#if TS_NETSTACK_NETBSD
	struct sockaddr_in6	in6;
#endif
}			srv_me;
EXPORT INT		srv_family = AF_INET;
LOCAL socklen_t		srv_melen;

/*
 * The test's HTTP server on the loopback interface, in a task of its own:
 * at 127.0.0.1, or at ::1 when srv_family is AF_INET6. Each test takes a
 * port of its own: the one before may still be held by its closed
 * connections.
 */
EXPORT BOOL srv_start( UH port )
{
	T_CTSK	ctsk;
	T_CSEM	csem;
	ID	tid;
	ER	er;

	knl_memset(&srv_me, 0, sizeof(srv_me));
#if TS_NETSTACK_NETBSD
	if ( srv_family == AF_INET6 ) {
		srv_me.in6.sin6_len = sizeof(srv_me.in6);
		srv_me.in6.sin6_family = AF_INET6;
		srv_me.in6.sin6_port = lwip_htons(port);
		srv_me.in6.sin6_addr.s6_addr[15] = 1;
		srv_melen = sizeof(srv_me.in6);
	} else
#endif
	{
		srv_me.in.sin_family = AF_INET;
		srv_me.in.sin_port = lwip_htons(port);
		srv_me.in.sin_addr.s_addr = lwip_htonl(LOOPBACK);
		srv_melen = sizeof(srv_me.in);
	}
	srv_sock = so_socket(srv_family, SOCK_STREAM, 0);
	if ( srv_sock < 0 ) return FALSE;
	er = so_bind(srv_sock, (struct sockaddr *)&srv_me, srv_melen);
	KT_ASSERT_ER(er, E_OK);
	if ( er >= E_OK ) er = so_listen(srv_sock, 4);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)so_close(srv_sock);
		srv_sock = -1;
		return FALSE;
	}
	srv_stop = FALSE;
	srv_seen = 0;
	srv_nhold = 0;
	csem.exinf = NULL;
	csem.sematr = TA_TFIFO | TA_FIRST;
	csem.isemcnt = 0;
	csem.maxsem = 1;
	srv_done = tk_cre_sem(&csem);
	KT_ASSERT(srv_done > 0);
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)srv_task;
	ctsk.itskpri = KT_PRI_HIGH;
	ctsk.stksz   = 8192;
	ctsk.assprc  = 0;
	tid = tk_cre_tsk(&ctsk);
	KT_ASSERT(tid > 0);
	if ( tid <= 0 || srv_done <= 0 ) {
		(void)so_close(srv_sock);
		srv_sock = -1;
		return FALSE;
	}
	KT_ASSERT_ER(tk_sta_tsk(tid, 0), E_OK);
	return TRUE;
}

/* The server let go by one more connection of its own; the pages asked for shown */
EXPORT void srv_end( void )
{
	INT	cl, i;

	srv_stop = TRUE;
	cl = so_socket(srv_family, SOCK_STREAM, 0);
	if ( cl >= 0 ) {
		(void)so_connect(cl, (struct sockaddr *)&srv_me, srv_melen);
		(void)so_close(cl);
	}
	KT_ASSERT_ER(tk_wai_sem(srv_done, 1, 10000), E_OK);
	for ( i = 0; i < 50 && push_busy; i++ ) tk_dly_tsk(100);
	for ( i = 0; i < srv_nhold; i++ ) (void)so_close(srv_hold[i]);
	srv_nhold = 0;
	(void)so_close(srv_sock);
	srv_sock = -1;
	(void)tk_del_sem(srv_done);
	tm_printf((UB*)"  pages asked for: %d", srv_seen);
	for ( i = 0; i < srv_seen && i < SEEN_MAX; i++ ) {
		tm_printf((UB*)" %s", srv_path[i]);
	}
	tm_printf((UB*)"\n");
}
