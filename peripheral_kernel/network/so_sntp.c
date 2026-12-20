/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	so_sntp.c
 *	The system clock from the network (SNTP, RFC 4330 and RFC 5905;
 *	design 12.6).
 *
 *	A board without a battery for its RTC (the Raspberry Pi 5 as sold)
 *	starts its clock at 1985 on every power up, and until the clock is
 *	set no UUID and so no object can be made (design 11.4). Once the
 *	interface has an address, a task of its own asks the time servers
 *	(CNF_NTP_SERVER, looked up through the DNS server that came with the
 *	address) and sets the system clock from their answers, which also
 *	writes the RTC. It asks again every hour to stay close; a failure is
 *	tried again after a short wait.
 *
 *	The servers are CNF_NTP_SERVER until the network's settings name
 *	others, or none (so_sntp_server, from so_conf.c): one name, or
 *	several separated by spaces or commas. Servers named anew are asked
 *	at once. CNF_NET_SNTP starts the task with the network; otherwise the
 *	settings start it.
 *
 *	A request goes over a socket connected to the server, so that only
 *	datagrams from its address and port 123 come back, and carries 64
 *	random bits as its transmit time (RFC 5905 8, RFC 9109): an answer
 *	whose originate time is not those bits is not to this request and is
 *	passed over, as an attacker who cannot see the request cannot make
 *	one up. An answer that is not a server's (mode 4), that comes from a
 *	server that has lost its own time or says to go away (stratum 0, a
 *	kiss of death; the alarm in the leap indicator), whose times do not
 *	hold together, or that says a time before 2020 is refused. The time
 *	is the server's transmit time plus half the round trip less the time
 *	the server held the request.
 *
 *	An offset within SNTP_STEP_MS (RFC 5905's step threshold) is taken
 *	from one answer. A larger one -- the first setting after the power
 *	up, or a clock pulled away -- is taken only when a burst of answers
 *	of each server agree among themselves within SNTP_AGREE_MS, and,
 *	when more than one server answers, when more than half of those that
 *	answered agree with each other: then the middle of those is taken.
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/so.h>
#include <ts/uuid.h>

#define NTP_PORT		123
#define NTP_PACKET		48
#define NTP_UNIX_OFFSET		2208988800ULL	/* seconds from 1900 to 1970 */
#define UNIX_2020_S		1577836800ULL
#define TRON_UNIX_MS		473385600000LL	/* ms from 1970 to 1985 */

#define SNTP_TASK_PRI		30
#define SNTP_TASK_STKSZ		(8 * 1024)
#define SNTP_ANSWER_MS		3000		/* how long one answer is waited for */
#define SNTP_RETRY_MS		15000		/* after a failure */
#define SNTP_RESYNC_MS		3600000		/* after a success */
#define SNTP_ADDR_POLL_MS	1000		/* while the interface has no address */
#define SNTP_IDLE_MS		60000		/* with no server named, how often to look again */

#define SNTP_STEP_MS		128		/* an offset taken from one answer (RFC 5905 STEPT) */
#define SNTP_BURST		4		/* the answers asked of a server for a larger one */
#define SNTP_BURST_MIN		3		/* of which at least these must come */
#define SNTP_BURST_GAP_MS	2000		/* between them (RFC 5905's burst spacing) */
#define SNTP_AGREE_MS		500		/* answers this close together agree */

LOCAL BOOL	sntp_synced = FALSE;
LOCAL D		sntp_last_ms = 0;		/* the Unix time of the last setting, ms */
#define SNTP_HOST_MAX		255		/* the names, as the settings' field holds them */

LOCAL char	sntp_host[SNTP_HOST_MAX + 1] = CNF_NTP_SERVER;	/* "" asks none */
LOCAL ID	sntp_tskid = 0;

/* The system clock as Unix time in ms */
LOCAL D unix_now_ms( void )
{
	SYSTIM	t;

	if ( tk_get_tim(&t) < E_OK ) {
		return 0;
	}
	return ( ( (D)t.hi << 32 ) | t.lo ) + TRON_UNIX_MS;
}

LOCAL UW be32( CONST UB *p )
{
	return ( (UW)p[0] << 24 ) | ( (UW)p[1] << 16 ) | ( (UW)p[2] << 8 ) | p[3];
}

/* An NTP time (seconds since 1900 and their fraction) as Unix time in ms */
LOCAL D ntp_ms( CONST UB *p )
{
	UD	sec = be32(p), frac = be32(p + 4);

	return (D)( sec - NTP_UNIX_OFFSET ) * 1000 + (D)( ( frac * 1000 ) >> 32 );
}

LOCAL D otm_ms( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return ( (D)t.hi << 32 ) | t.lo;
}

/*
 * Ask the server once. Answers in *p_off how far the server's clock is
 * ahead of this one (ms), or an error: E_TMOUT when no answer to this
 * request came, E_OBJ when the server answered with no time to take.
 * For the tests as well (ktest_so.c).
 */
EXPORT ER knl_sntp_ask( CONST struct sockaddr_in *srv, D *p_off )
{
	UB		pkt[NTP_PACKET], org[8];
	struct pollfd	pf;
	D		t1, t4, until, srv_rx, srv_tx, held, delay;
	INT		s, n, i;
	ER		er;

	s = so_socket(AF_INET, SOCK_DGRAM, 0);
	if ( s < 0 ) {
		return (ER)s;
	}
	er = so_connect(s, (CONST struct sockaddr *)srv, sizeof(*srv));
	if ( er < E_OK ) {
		so_close(s);
		return er;
	}
	for ( i = 0; i < NTP_PACKET; i++ ) pkt[i] = 0;
	pkt[0] = ( 0 << 6 ) | ( 4 << 3 ) | 3;	/* no leap warning, version 4, a client */
	(void)ts_get_random(org, sizeof(org));
	for ( i = 0; i < 8; i++ ) pkt[40 + i] = org[i];

	t1 = otm_ms();
	if ( so_send(s, pkt, NTP_PACKET, 0) != NTP_PACKET ) {
		so_close(s);
		return E_IO;
	}
	until = t1 + SNTP_ANSWER_MS;
	er = E_TMOUT;
	for ( ;; ) {
		t4 = otm_ms();
		if ( t4 >= until ) {
			break;
		}
		/* so_poll, not so_select: the socket may have any number of the table, past FD_SETSIZE too */
		pf.fd = s;
		pf.events = POLLIN;
		pf.revents = 0;
		if ( so_poll(&pf, 1, (TMO)( until - t4 )) != 1 ) {
			continue;
		}
		n = so_recv(s, pkt, NTP_PACKET, MSG_DONTWAIT);
		t4 = otm_ms();
		if ( n < NTP_PACKET ) {
			continue;
		}
		for ( i = 0; i < 8 && pkt[24 + i] == org[i]; i++ ) ;
		if ( i < 8 ) {
			continue;		/* not the answer to this request */
		}
		if ( ( pkt[0] & 7 ) != 4 || ( ( pkt[0] >> 3 ) & 7 ) < 1 || ( ( pkt[0] >> 3 ) & 7 ) > 4
		  || ( pkt[0] >> 6 ) == 3 || pkt[1] == 0 || pkt[1] > 15 ) {
			er = E_OBJ;		/* not a server's answer, or one without time */
			break;
		}
		if ( be32(&pkt[40]) < NTP_UNIX_OFFSET + UNIX_2020_S || be32(&pkt[32]) < NTP_UNIX_OFFSET + UNIX_2020_S ) {
			er = E_OBJ;
			break;
		}
		srv_rx = ntp_ms(&pkt[32]);
		srv_tx = ntp_ms(&pkt[40]);
		held = srv_tx - srv_rx;
		delay = ( t4 - t1 ) - held;
		if ( held < 0 || delay < -1 ) {
			er = E_OBJ;		/* times that do not hold together */
			break;
		}
		if ( delay < 0 ) {
			delay = 0;
		}
		*p_off = srv_tx + delay / 2 - unix_now_ms();
		er = E_OK;
		break;
	}
	so_close(s);
	return er;
}

/* The nth server's name of the list (spaces or commas between): its length, 0 none */
LOCAL INT host_nth( INT nth, char *out, INT max )
{
	INT	i = 0, k, n;

	for ( k = 0; ; k++ ) {
		while ( sntp_host[i] == ' ' || sntp_host[i] == ',' || sntp_host[i] == '\t' ) i++;
		if ( sntp_host[i] == '\0' ) {
			return 0;
		}
		for ( n = 0; sntp_host[i + n] != '\0' && sntp_host[i + n] != ' ' && sntp_host[i + n] != ','
			     && sntp_host[i + n] != '\t'; n++ ) ;
		if ( k == nth ) {
			if ( n >= max ) {
				return 0;
			}
			knl_memcpy(out, &sntp_host[i], n);
			out[n] = '\0';
			return n;
		}
		i += n;
	}
}

/* A server by name, through DNS */
LOCAL ER sntp_server( CONST char *name, struct sockaddr_in *srv )
{
	struct addrinfo	hints, *res = NULL;
	INT		i;
	ER		er;

	for ( i = 0; i < (INT)sizeof(hints); i++ ) ((UB *)&hints)[i] = 0;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	er = so_getaddrinfo(name, "123", &hints, &res);
	if ( er < E_OK || res == NULL ) {
		return ( er < E_OK ) ? er : E_NOEXS;
	}
	*srv = *(struct sockaddr_in *)res->ai_addr;
	srv->sin_port = lwip_htons(NTP_PORT);
	so_freeaddrinfo(res);
	return E_OK;
}

LOCAL void sort_d( D *v, INT n )
{
	INT	i, j;
	D	t;

	for ( i = 1; i < n; i++ ) {
		for ( j = i; j > 0 && v[j - 1] > v[j]; j-- ) {
			t = v[j];
			v[j] = v[j - 1];
			v[j - 1] = t;
		}
	}
}

LOCAL D abs_d( D v )
{
	return ( v < 0 ) ? -v : v;
}

/*
 * What one server says of this clock's offset: one answer when it is
 * small, else a burst whose answers must agree (the middle one taken).
 * E_OBJ when they do not.
 */
LOCAL ER sntp_offset( CONST struct sockaddr_in *srv, D *p_off )
{
	D	v[SNTP_BURST];
	INT	n = 0, i;
	ER	er;

	er = knl_sntp_ask(srv, &v[0]);
	if ( er < E_OK && er != E_TMOUT ) {
		return er;
	}
	if ( er >= E_OK ) {
		if ( abs_d(v[0]) <= SNTP_STEP_MS ) {
			*p_off = v[0];
			return E_OK;
		}
		n = 1;
	}
	for ( i = 1; i < SNTP_BURST; i++ ) {
		tk_dly_tsk(SNTP_BURST_GAP_MS);
		er = knl_sntp_ask(srv, &v[n]);
		if ( er >= E_OK ) {
			n++;
		} else if ( er != E_TMOUT ) {
			return er;
		}
	}
	if ( n < SNTP_BURST_MIN ) {
		return E_TMOUT;
	}
	sort_d(v, n);
	if ( v[n - 1] - v[0] > SNTP_AGREE_MS ) {
		DLOG(NET, (UB *)"sntp: answers of one server %d ms apart: not taken\n", (INT)( v[n - 1] - v[0] ));
		return E_OBJ;
	}
	*p_off = v[n / 2];
	return E_OK;
}

/* Set the system clock (and through it the RTC) to Unix time 'ms' */
LOCAL void sntp_set( D ms, INT nsrv )
{
	SYSTIM	t;
	D	was = unix_now_ms();
	D	tron = ms - TRON_UNIX_MS;

	t.hi = (W)( tron >> 32 );
	t.lo = (UW)tron;
	if ( tk_set_tim(&t) < E_OK ) {
		return;
	}
	sntp_synced = TRUE;
	sntp_last_ms = ms;
	DLOG(NET, (UB *)"sntp: the clock set from %d server(s): Unix %d s, it was %d ms off\n",
		  nsrv, (INT)( ms / 1000 ), (INT)( ms - was ));
}

/*
 * One round: each server named asked, and the offset most of those that
 * answered agree on taken. E_OK when the clock was set.
 */
LOCAL ER sntp_round( void )
{
	char			name[SNTP_HOST_MAX + 1];
	struct sockaddr_in	srv;
	D			*off = NULL, *grown, o;
	INT			nth, n = 0, cap = 0, best = 0, at = 0, i, j;
	ER			er, last = E_NOEXS;

	for ( nth = 0; host_nth(nth, name, sizeof(name)) > 0; nth++ ) {
		er = sntp_server(name, &srv);
		if ( er >= E_OK ) {
			er = sntp_offset(&srv, &o);
		}
		if ( er < E_OK ) {
			last = er;
			continue;
		}
		if ( n >= cap ) {
			cap = ( cap > 0 ) ? cap * 2 : 4;
			grown = (D *)Krealloc(off, sizeof(D) * (SZ)cap);
			if ( grown == NULL ) {
				break;
			}
			off = grown;
		}
		off[n++] = o;
	}
	if ( n == 0 ) {
		if ( off != NULL ) Kfree(off);
		return last;
	}
	/* the largest group within SNTP_AGREE_MS of each other */
	sort_d(off, n);
	for ( i = 0; i < n; i++ ) {
		for ( j = i; j < n && off[j] - off[i] <= SNTP_AGREE_MS; j++ ) ;
		if ( j - i > best ) {
			best = j - i;
			at = i;
		}
	}
	if ( 2 * best <= n ) {
		DLOG(NET, (UB *)"sntp: %d servers answered, no more than half of them agree: not taken\n", n);
		Kfree(off);
		return E_OBJ;
	}
	o = off[at + best / 2];
	Kfree(off);
	sntp_set(unix_now_ms() + o, n);
	return E_OK;
}

LOCAL void sntp_task( INT stacd, void *exinf )
{
	UW	addr;

	for (;;) {
		if ( sntp_host[0] == '\0' ) {
			tk_dly_tsk(SNTP_IDLE_MS);	/* none named; woken when one is */
			continue;
		}
		/* an address first, and with it the DNS server */
		addr = 0;
		if ( so_getifaddr(&addr, NULL, NULL) < E_OK || addr == 0 ) {
			tk_dly_tsk(SNTP_ADDR_POLL_MS);
			continue;
		}
		if ( sntp_round() >= E_OK ) {
			tk_dly_tsk(SNTP_RESYNC_MS);
		} else {
			tk_dly_tsk(SNTP_RETRY_MS);
		}
	}
}

EXPORT ER so_sntp_start( void )
{
	T_CTSK	ctsk;
	ID	tskid;

	if ( sntp_tskid > 0 ) {
		return E_OK;
	}
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)sntp_task;
	ctsk.itskpri = SNTP_TASK_PRI;
	ctsk.stksz   = SNTP_TASK_STKSZ;
	tskid = tk_cre_tsk(&ctsk);
	if ( tskid <= 0 ) {
		return (ER)tskid;
	}
	sntp_tskid = tskid;
	return tk_sta_tsk(tskid, 0);
}

/*
 * The time servers by name (several separated by spaces or commas), ""
 * for none. Servers named are asked at once: the task is started, or
 * woken from its wait. Names longer than the field can hold are E_PAR,
 * and the servers named before stay.
 */
EXPORT ER so_sntp_server( CONST char *name )
{
	INT	i;

	for ( i = 0; name != NULL && name[i] != '\0'; i++ ) {
		if ( i >= SNTP_HOST_MAX ) {
			DLOG(NET, (UB *)"net: the time servers' names are longer than %d bytes\n", SNTP_HOST_MAX);
			return E_PAR;
		}
	}
	for ( i = 0; name != NULL && name[i] != '\0'; i++ ) {
		sntp_host[i] = name[i];
	}
	sntp_host[i] = '\0';
	if ( sntp_host[0] == '\0' ) {
		return E_OK;
	}
	if ( sntp_tskid <= 0 ) {
		return so_sntp_start();
	}
	(void)tk_rel_wai(sntp_tskid);
	return E_OK;
}

EXPORT ER so_sntp_state( D *p_unix_ms )
{
	if ( !sntp_synced ) {
		return E_OBJ;
	}
	if ( p_unix_ms != NULL ) {
		*p_unix_ms = sntp_last_ms;
	}
	return E_OK;
}
