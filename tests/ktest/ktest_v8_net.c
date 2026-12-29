/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_net.c
 *	The network: HTTPS and HTTP/3 over the user mode network, the
 *	network changed under the browser, WebSocket and event streams, IPv6.
 */

#include "ktest_v8_int.h"

/*
 * The page of test_blink_socket: a WebSocket to "/ws" of the test's server,
 * which sends back what it is sent, carries a text message, a Blob and a
 * binary message sent after it (which does not pass the Blob) there and
 * back and is closed by the page; then an EventSource on "/ev",
 * whose server sends an event of its own type and two messages and keeps
 * the stream open. The title says what came, in order.
 */
LOCAL CONST char page_socket[] =
	"<!DOCTYPE html><html><head><title>socket</title></head><body><script>"
	"var r = [typeof WebSocket, typeof EventSource], got = 0;"
	"var ws = new WebSocket('ws://127.0.0.1:18090/ws'); ws.binaryType = 'arraybuffer';"
	"ws.onopen = function () { ws.send('hello'); ws.send(new Blob([new Uint8Array([4, 5])]));"
	" ws.send(new Uint8Array([1, 2, 3]).buffer); };"
	"ws.onmessage = function (e) {"
	" r.push(typeof e.data == 'string' ? 't:' + e.data : 'b:' + new Uint8Array(e.data).join('.'));"
	" if (++got == 3) ws.close(1000, 'bye'); };"
	"ws.onerror = function () { r.push('wserror'); };"
	"ws.onclose = function (e) { r.push('c' + e.code + (e.wasClean ? 'w' : 'n')); events(); };"
	"function events() { var es = new EventSource('/ev'), n = 0;"
	" es.addEventListener('ping', function (e) { r.push('p:' + e.data); });"
	" es.onmessage = function (e) { r.push('m:' + e.data);"
	"  if (++n == 2) { es.close(); document.title = r.join(' '); } };"
	" es.onerror = function () { if (n < 2) { es.close(); r.push('eserror'); document.title = r.join(' '); } }; }"
	"</script></body></html>";

LOCAL volatile INT	ws_msgs;		/* messages the WebSocket server sent back */
LOCAL volatile INT	ws_close_code;		/* the code the page closed it with */

/*
 * A WebSocket on a request that asked for one: the handshake, then every
 * text or binary message sent back as it came (unmasked, as a server
 * sends), until the page closes it; the close is answered with its code
 */
LOCAL void srv_websocket( CONST SRV_REQ *r )
{
	CONST char *req = r->req;
	INT	s = r->s, n = r->n;
	UB	sum[20], hd[14], buf[256];
	char	key[128], acc[40];
	INT	at, i, len, op;

	at = find_text(req, n, "Sec-WebSocket-Key:");
	if ( at < 0 ) return;
	for ( at += 18; at < n && req[at] == ' '; at++ ) ;
	for ( i = 0; at < n && req[at] != '\r' && i < 60; i++ ) key[i] = req[at++];
	key[i] = '\0';
	knl_strcpy(key + i, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
	srv_sha1((UB *)key, (INT)knl_strlen(key), sum);
	srv_base64(sum, 20, acc);
	srv_put(s, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
		   "Sec-WebSocket-Accept: ");
	srv_put(s, acc);
	srv_put(s, "\r\n\r\n");
	for ( ;; ) {
		if ( !srv_read(s, hd, 2) ) return;
		op = hd[0] & 0x0F;
		len = hd[1] & 0x7F;
		if ( len == 126 ) {
			if ( !srv_read(s, hd + 2, 2) ) return;
			len = ( hd[2] << 8 ) | hd[3];
		} else if ( len == 127 ) {
			return;
		}
		if ( len > (INT)sizeof(buf) || !srv_read(s, hd + 4, 4) || !srv_read(s, buf, len) ) return;
		for ( i = 0; i < len; i++ ) buf[i] ^= hd[4 + ( i & 3 )];
		hd[0] = (UB)( 0x80 | op );
		hd[1] = (UB)len;
		if ( op == 1 || op == 2 ) {
			(void)so_send(s, hd, 2, 0);
			(void)so_send(s, buf, len, 0);
			ws_msgs++;
		} else if ( op == 8 ) {
			/* the close answered with its code alone */
			ws_close_code = ( len >= 2 ) ? ( buf[0] << 8 ) | buf[1] : 1005;
			hd[1] = (UB)( len >= 2 ? 2 : 0 );
			(void)so_send(s, hd, 2, 0);
			if ( len >= 2 ) (void)so_send(s, buf, 2, 0);
			return;
		}
	}
}

/*
 * An event stream: an event of its own type and two messages, then the
 * stream kept open until the page lets it go (or 20 s pass), as a server
 * that has more to say later does
 */
LOCAL volatile INT	sse_held_ms;

LOCAL void srv_events( CONST SRV_REQ *r )
{
	INT	s = r->s;
	UB	b[64];
	INT	t;

	srv_put(s, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n\r\n");
	srv_put(s, ": a comment\n\nevent: ping\ndata: x\n\n");
	srv_put(s, "data: one\n\n");
	srv_put(s, "id: 2\ndata: two\n\n");
	for ( t = 0; t < 20000; t += 200 ) {
		if ( srv_wait(s, 200) && so_recv(s, b, sizeof(b), 0) <= 0 ) break;
	}
	sse_held_ms = t;
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_net[] = {
	SRV_PAGE("/s", page_socket),
	SRV_CALL("/ws", srv_websocket),
	SRV_CALL("/ev", srv_events),
	{ NULL }
};

/*
 * HTTPS to the internet, when the machine is on QEMU's user mode network
 * (NET=user): a page over TLS comes and is shown (exit code 0), and one
 * whose certificate has run out is refused (4, the page did not come).
 */
#ifdef KT_NET_USER
#define DHCP_WAIT_S	15

/* The address the user mode network gives (10.0.2.15), asked of its DHCP server when there is none yet; 0 for none */
EXPORT UW user_net_addr( void )
{
	UW	addr = 0, mask = 0, gw = 0;
	INT	i;

	if ( so_getifaddr(&addr, &mask, &gw) >= E_OK && addr != 0 && ( lwip_ntohl(addr) >> 24 ) == 10 ) return addr;
	KT_ASSERT(so_dhcp_start() >= E_OK);
	for ( i = 0; i < DHCP_WAIT_S * 10; i++ ) {
		if ( so_getifaddr(&addr, &mask, &gw) >= E_OK && ( lwip_ntohl(addr) >> 24 ) == 10 ) return addr;
		tk_dly_tsk(100);
	}
	return 0;
}

EXPORT void test_https( void )
{
	T_FSTAT	st;
	UW	addr = 0, mask = 0, gw = 0;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( so_getifaddr(&addr, &mask, &gw) < E_OK ) {
		KT_SKIP("no network stack");
	}
	addr = user_net_addr();
	KT_ASSERT(( lwip_ntohl(addr) >> 24 ) == 10);
	KT_ASSERT_EQ(run_browser(NULL, "https://example.com/\nready=" BRREADY "\nquit=3000\n",
				 "/boot/HTTPS.PPM", NULL), 0);
	KT_ASSERT_EQ(run_browser(NULL, "https://expired.badssl.com/\nready=" BRREADY "\nquit=500\n",
				 NULL, NULL), 4);
#ifdef KT_BROWSER_BLINK
	{
		/*
		 * Ordinary sites with images, style sheets, scripts and forms:
		 * each must come (exit code 0) and is taken to the screen
		 */
		static CONST char *CONST sites[][2] = {
			{ "https://www.wikipedia.org/", "/boot/SITE1.PPM" },
			{ "https://ja.wikipedia.org/wiki/BTRON", "/boot/SITE2.PPM" },
			{ "https://news.ycombinator.com/", "/boot/SITE3.PPM" },
			{ "https://html.duckduckgo.com/html/?q=TRON", "/boot/SITE4.PPM" },
			{ "https://www.gnu.org/", "/boot/SITE5.PPM" },
		};
		char	lines[160];
		INT	s;

		for ( s = 0; s < (INT)( sizeof(sites) / sizeof(sites[0]) ); s++ ) {
			tm_sprintf((UB *)lines, (UB *)"%s\nready=" BRREADY "\nquit=8000\n", sites[s][0]);
			tm_printf((UB*)"  %s\n", sites[s][0]);
			KT_ASSERT_EQ(run_browser(NULL, lines, sites[s][1], NULL), 0);
		}
	}
#endif
}
#ifdef KT_SITE
#ifdef KT_SITE_CLICK
/*
 * make ... KT_SITE_CLICK=<x>,<y>,...: after the screens, the pointer goes
 * to each point of the screen and the left button is pressed there and
 * let go, through the desktop as a user's hand gives it; each press is
 * followed 4 s later by the screen (SITEC1.PPM, SITEC2.PPM...)
 */
LOCAL CONST INT	site_at[] = { KT_SITE_CLICK };
#define SITE_CLICKS	( (INT)( sizeof(site_at) / sizeof(site_at[0]) ) / 2 )
/*
 * The browser's "quit=" counts from the page shown, but each screen
 * written to /boot takes many seconds while the browser keeps the
 * processors busy (12 to 15 s with Google Maps on QEMU): the clicks get
 * that much room on top of their own time, or the browser has ended
 * and its window gone before they come
 */
#define SITE_CLICK_MS	( SITE_CLICKS * 25000 + 30000 )

LOCAL void site_clicks( void )
{
	char	name[32];
	INT	i, x, y;
	SYSTIM	t;

	for ( i = 0; i < SITE_CLICKS; i++ ) {
		x = site_at[i * 2];
		y = site_at[i * 2 + 1];
		(void)tk_get_otm(&t);
		tm_printf((UB*)"  click %d at %d,%d (%d ms after the start)\n", i + 1, x, y, (INT)t.lo);
		hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
		tk_dly_tsk(200);
		hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
		tk_dly_tsk(100);
		hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
		tk_dly_tsk(4000);
		tm_sprintf((UB *)name, (UB *)"/boot/SITEC%d.PPM", i + 1);
		(void)kt_shot(name);
	}
}
#else
#define SITE_CLICK_MS	0
#endif
/* One site on its own (make ... NET=user KT_SITE=<URL>): it must come, and the screen is taken */
EXPORT void test_site( void )
{
	T_FSTAT	st;
	UW	addr = 0, mask = 0, gw = 0;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( so_getifaddr(&addr, &mask, &gw) < E_OK ) {
		KT_SKIP("no network stack");
	}
	addr = user_net_addr();
	tm_printf((UB*)"  %s\n", KT_SITE);
	shot_later = "/boot/SITE2.PPM";
#ifdef KT_SITE_CLICK
	{
		/* the desktop takes the input and gives it to the window in front */
		TS_UUID	d;
		INT	i;

		KT_ASSERT_ER(dt_start(), E_OK);
		for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
			tk_dly_tsk(100);
		}
		KT_ASSERT(i < 100);
		KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	}
	shot_then = site_clicks;
#endif
#ifdef KT_SITE_WAIT
	/* a page that goes on building itself after it is shown: the second screen later (make KT_SITE_WAIT=<ms>) */
	{
		char	lines[1024];

		shot_wait = KT_SITE_WAIT;
		tm_sprintf((UB *)lines, (UB *)"%s\nready=" BRREADY "\nquit=%d\n", KT_SITE, KT_SITE_WAIT + 7000 + SITE_CLICK_MS);
		KT_ASSERT_EQ(run_browser(NULL, lines, "/boot/SITE.PPM", NULL), 0);
		shot_wait = 3000;
	}
#else
	{
		char	lines[1024];

		tm_sprintf((UB *)lines, (UB *)"%s\nready=" BRREADY "\nquit=%d\n", KT_SITE, 10000 + SITE_CLICK_MS);
		KT_ASSERT_EQ(run_browser(NULL, lines, "/boot/SITE.PPM", NULL), 0);
	}
#endif
	shot_later = NULL;
	shot_then = NULL;
}
#endif

/*
 * HTTP/3 to the internet (NET=user): a site that speaks it is first
 * reached over TCP and says so in its answer (Alt-Svc); the network
 * stack then makes a QUIC connection to it over UDP, which the user mode
 * network carries to the world through the host's sockets, and what is
 * asked for after that comes over it. The request that follows the
 * answer races the QUIC connection being made and goes over the TCP one
 * already there, so each site's page is opened, then two more pages of
 * the same site ("then=" lines); the browser counts the responses by the
 * protocol they came over ("proto=" line), and some of each site's must
 * have come over HTTP/3 ('h3'). The browser keeps what it learnt of the
 * servers (that they speak HTTP/3, their QUIC sessions): run again, the
 * very first response of the new run comes over HTTP/3 ("first=h3").
 */
#ifdef KT_BROWSER_BLINK
#define PROTO		"/tmp/PROTO.TXT"

/* The count the browser wrote for a protocol ("h3=N h2=N ..."), -1 when it wrote none */
LOCAL INT proto_count( CONST char *t, INT n, CONST char *name )
{
	char	want[16];
	INT	at, v = 0;

	tm_sprintf((UB *)want, (UB *)"%s=", name);
	at = find_text(t, n, want);
	if ( at < 0 || ( at > 0 && t[at - 1] != ' ' ) ) return -1;
	for ( at += (INT)knl_strlen(want); at < n && t[at] >= '0' && t[at] <= '9'; at++ ) v = v * 10 + ( t[at] - '0' );
	return v;
}

/* The protocol the first response came over ("first=h3"), into 'out' ("" when not written) */
LOCAL void proto_first( CONST char *t, INT n, char *out, INT cap )
{
	INT	at = find_text(t, n, " first="), k = 0;

	if ( at >= 0 ) {
		for ( at += 7; at < n && k < cap - 1 && t[at] > ' '; at++ ) out[k++] = t[at];
	}
	out[k] = '\0';
}

/* Runs the browser with 'lines' and reads what it wrote to PROTO into t (cap bytes); its length */
LOCAL INT run_proto( CONST char *lines, char *t, INT cap )
{
	INT	n = 0, fd;

	(void)fs_unlink(PROTO);
	KT_ASSERT_EQ(run_browser(NULL, lines, NULL, NULL), 0);
	fd = fs_open(PROTO, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, t, cap - 1);
		(void)fs_close(fd);
	}
	if ( n < 0 ) n = 0;
	t[n] = '\0';
	return n;
}

EXPORT void test_http3( void )
{
	static CONST char *CONST sites[][3] = {
		{ "https://cloudflare-quic.com/", "https://cloudflare-quic.com/?second", "https://cloudflare-quic.com/?third" },
		{ "https://www.google.com/", "https://www.google.com/?hl=ja", "https://www.google.com/?hl=en" },
	};
	T_FSTAT	st;
	UW	addr = 0, mask = 0, gw = 0;
	char	lines[320], t[128], first[16];
	INT	s, n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( so_getifaddr(&addr, &mask, &gw) < E_OK ) {
		KT_SKIP("no network stack");
	}
	addr = user_net_addr();
	KT_ASSERT(( lwip_ntohl(addr) >> 24 ) == 10);
	for ( s = 0; s < (INT)( sizeof(sites) / sizeof(sites[0]) ); s++ ) {
		tm_sprintf((UB *)lines, (UB *)"%s\nthen=%s\nthen=%s\nproto=" PROTO "\nready=" BRREADY "\nquit=2000\n",
			   sites[s][0], sites[s][1], sites[s][2]);
		tm_printf((UB*)"  %s\n", sites[s][0]);
		n = run_proto(lines, t, sizeof(t));
		tm_printf((UB*)"  responses over h3 %d, h2 %d, http/1.1 %d\n",
			  proto_count(t, n, "h3"), proto_count(t, n, "h2"), proto_count(t, n, "http/1.1"));
		KT_ASSERT(proto_count(t, n, "h3") > 0);
	}
	/*
	 * Opened again, one page of each site that the cache cannot answer:
	 * the browser knows from the run before that the server speaks
	 * HTTP/3 and has a session to resume, and its first response comes
	 * over it. Names go through the system's resolver, so that no HTTPS
	 * record tells it what the kept knowledge must
	 */
	for ( s = 0; s < (INT)( sizeof(sites) / sizeof(sites[0]) ); s++ ) {
		tm_sprintf((UB *)lines, (UB *)"%s?again\ndns=system\nproto=" PROTO "\nready=" BRREADY "\nquit=2000\n",
			   sites[s][0]);
		tm_printf((UB*)"  again: %s?again\n", sites[s][0]);
		n = run_proto(lines, t, sizeof(t));
		proto_first(t, n, first, sizeof(first));
		tm_printf((UB*)"  first response over %s; h3 %d, h2 %d\n", first,
			  proto_count(t, n, "h3"), proto_count(t, n, "h2"));
		KT_ASSERT(knl_strcmp(first, "h3") == 0);
	}
	/*
	 * Nothing kept ("forget"): the HTTPS record of the name (RFC 9460),
	 * which the browser's DNS client asks for beside the addresses, says
	 * the server speaks HTTP/3, and a QUIC connection is raced beside TCP
	 * from the first request. One page alone, with no other page after it
	 * for an Alt-Svc to help, has answers over HTTP/3
	 */
	for ( s = 0; s < (INT)( sizeof(sites) / sizeof(sites[0]) ); s++ ) {
		tm_sprintf((UB *)lines, (UB *)"%s?dns\nforget\nproto=" PROTO "\nready=" BRREADY "\nquit=2000\n",
			   sites[s][0]);
		tm_printf((UB*)"  from DNS: %s?dns\n", sites[s][0]);
		n = run_proto(lines, t, sizeof(t));
		proto_first(t, n, first, sizeof(first));
		tm_printf((UB*)"  first response over %s; h3 %d, h2 %d\n", first,
			  proto_count(t, n, "h3"), proto_count(t, n, "h2"));
		KT_ASSERT(proto_count(t, n, "h3") > 0);
	}
	(void)fs_unlink(PROTO);
}
#else
EXPORT void test_http3( void )
{
	KT_SKIP("the browser is built without Blink");
}
#endif
#else
EXPORT void test_https( void )
{
	KT_SKIP("not on the user mode network (NET=user)");
}

EXPORT void test_http3( void )
{
	KT_SKIP("not on the user mode network (NET=user)");
}
#endif

/*
 * The network changing under a running browser, as when Wi-Fi joins
 * another network (a phone's hotspot after the one at home): the address,
 * the gateway and the name server all change while the browser holds
 * connections, sessions and names from the network before.
 *
 * The machine is on a hub with two user mode networks behind it, u1
 * (10.0.2.0/24, its name server 10.0.2.3) and u2 (10.1.2.0/24, its name
 * server 10.1.2.3), made by giving the test's make
 *
 *   TEST_NETDEV='-netdev hubport,id=n0,hubid=0
 *     -netdev user,id=u1,ipv4=on,ipv6=on -netdev hubport,id=p1,hubid=0,netdev=u1
 *     -netdev user,id=u2,net=10.1.2.0/24,ipv6=off -netdev hubport,id=p2,hubid=0,netdev=u2'
 *
 * The test first cuts u2 off (the QMP helper's set_link) and takes u1's
 * address. Once the browser has shown https://example.com/, it takes the
 * card's link down, cuts u1 off, puts u2 back, brings the link up and has
 * the system ask DHCP again with u1's address still held (in a KTEST
 * kernel the adapters' manager leaves the asking to the tests); the
 * system takes u2's address, gateway and name server. Nothing of u1 answers any more: what was sent
 * to it, or from its address, is lost, as on a network left behind.
 * Then the page fetches example.com again (a server the browser has a
 * connection to from before) and a host it has not looked up yet
 * (www.wikipedia.org, whose name must be asked of the new name server);
 * both must come. The page's title says how each went and how long it
 * took. Without the second network (another TEST_NETDEV) the address does
 * not move, and the test is skipped. Afterwards u2 is cut off again and
 * u1 put back.
 */
#if defined(KT_NET_USER) && defined(KT_BROWSER_BLINK)
#define NSW_AFTER_MS	45000	/* from the page shown to the fetches: the switch is done by then */
#define NSW_ADDR(a)	( lwip_ntohl(a) >> 8 )

LOCAL UW	nsw_addr, nsw_gw, nsw_dns;	/* what the system had after the switch */

LOCAL void nsw_link( CONST char *name, BOOL up )
{
	tm_printf((UB*)"KTEST QMP {\"execute\":\"set_link\",\"arguments\":{\"name\":\"%s\",\"up\":%s}}\n",
		  name, up ? "true" : "false");
}

/* The address of the network 'net' (0x0a0102: 10.1.2.x) taken by DHCP; FALSE when it did not come */
LOCAL BOOL nsw_dhcp( UW net )
{
	UW	addr = 0, mask = 0, gw = 0;
	INT	i;

	/*
	 * Asked again with the address of the network before held, as the
	 * adapters' manager asks when the Wi-Fi joined another network: the
	 * broadcasts must leave to 255.255.255.255 (so_dhcp.c), which is all
	 * the user mode network's DHCP server takes
	 */
	(void)so_dhcp_start();
	for ( i = 0; i < DHCP_WAIT_S * 2 * 10; i++ ) {
		if ( so_getifaddr(&addr, &mask, &gw) >= E_OK && addr != 0 && NSW_ADDR(addr) == net ) break;
		tk_dly_tsk(100);
	}
	nsw_addr = addr;
	nsw_gw = gw;
	nsw_dns = 0;
	(void)so_getdns(&nsw_dns);
	tm_printf((UB*)"  after %d ms: address %08x, gateway %08x, name server %08x\n", i * 100,
		  (UINT)lwip_ntohl(addr), (UINT)lwip_ntohl(gw), (UINT)lwip_ntohl(nsw_dns));
	return NSW_ADDR(addr) == net;
}

/* The switch, from u1 to u2, while the browser shows its page */
LOCAL void nsw_switch( void )
{
	/* the card's link down while it goes to the other network, as the Wi-Fi's does */
	nsw_link("n0", FALSE);
	tk_dly_tsk(1500);
	nsw_link("u1", FALSE);
	nsw_link("u2", TRUE);
	tk_dly_tsk(1500);
	nsw_link("n0", TRUE);
	tk_dly_tsk(1500);
	(void)nsw_dhcp(0x0a0102);
}

EXPORT void test_netswitch( void )
{
	T_FSTAT	st;
	UW	addr = 0, mask = 0, gw = 0;
	char	lines[1536];
	INT	n;
	BOOL	moved;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( so_getifaddr(&addr, &mask, &gw) < E_OK ) {
		KT_SKIP("no network stack");
	}
	/* u1 alone to begin with: both answered DHCP as the machine started */
	nsw_link("u2", FALSE);
	tk_dly_tsk(1500);
	addr = user_net_addr();
	if ( NSW_ADDR(addr) != 0x0a0002 ) {
		(void)nsw_dhcp(0x0a0002);
		addr = nsw_addr;
	}
	KT_ASSERT(NSW_ADDR(addr) == 0x0a0002);
	/*
	 * The page's script: after the switch, the two fetches side by side,
	 * each given 60 s; the title says each one's end as it comes
	 */
	tm_sprintf((UB *)lines, (UB *)"https://example.com/\nready=" BRREADY "\nquit=%d\n"
		   "script=js:(function(){var r={};function say(){var t='nsw';"
		   "for(var k in r)t+=' '+k+'='+r[k];document.title=t;}"
		   "function go(n,u,o){var t0=Date.now();o.cache='no-store';o.signal=AbortSignal.timeout(60000);"
		   "r[n]='wait';fetch(u,o).then(function(){r[n]='ok:'+(Date.now()-t0);say();},"
		   "function(e){r[n]='err:'+(Date.now()-t0);say();});}"
		   "document.title='nsw before';setTimeout(function(){"
		   "go('same','https://example.com/?nsw='+Date.now(),{});"
		   "go('other','https://www.wikipedia.org/?nsw='+Date.now(),{mode:'no-cors'});say();},%d);})();\n",
		   NSW_AFTER_MS + 75000, NSW_AFTER_MS);
	nsw_addr = 0;
	shot_then = nsw_switch;
	KT_ASSERT_EQ(run_browser(NULL, lines, "/boot/NSW.PPM", NULL), 0);
	shot_then = NULL;
	moved = ( NSW_ADDR(nsw_addr) == 0x0a0102 );
	n = read_title();
	tm_printf((UB*)"  %s\n", brmeta);
	if ( moved ) {
		KT_ASSERT(NSW_ADDR(nsw_gw) == 0x0a0102);
		KT_ASSERT(NSW_ADDR(nsw_dns) == 0x0a0102);
		KT_ASSERT(find_text(brmeta, n, "same=ok") > 0);
		KT_ASSERT(find_text(brmeta, n, "other=ok") > 0);
	}
	/* u1 back, as the tests after this one want it */
	nsw_link("u2", FALSE);
	nsw_link("u1", TRUE);
	tk_dly_tsk(1500);
	KT_ASSERT(nsw_dhcp(0x0a0002));
	if ( !moved ) KT_SKIP("the address did not move: no second network (TEST_NETDEV, above)");
}
#else
EXPORT void test_netswitch( void )
{
	KT_SKIP("not on the user mode network with the browser with Blink (NET=user, BROWSER_BLINK=1)");
}
#endif

#ifdef KT_BROWSER_BLINK

/*
 * WebSocket and EventSource (BROWSER_BLINK=1): "/s" opens a WebSocket to
 * the test's server ("/ws"), which sends back a text and a binary message,
 * and closes it with 1000; then it opens an EventSource on "/ev", whose
 * server sends an event named ping and two messages and holds the stream
 * open. The page must get each in order while the stream is still open,
 * and let it go when it closes the EventSource (the server sees the
 * connection end before its 20 s are up).
 */
EXPORT void test_blink_socket( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18090/s", &page) ) return;
	if ( !srv_start(HTTP_PORT + 10) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	ws_msgs = 0;
	ws_close_code = 0;
	sse_held_ms = -1;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=8000\n", NULL, NULL), 0);
	srv_end();
	tm_printf((UB*)"  websocket: %d messages back, closed with %d; the event stream held %d ms\n",
		  ws_msgs, ws_close_code, sse_held_ms);
	KT_ASSERT_EQ(ws_msgs, 3);
	KT_ASSERT_EQ(ws_close_code, 1000);
	KT_ASSERT(sse_held_ms >= 0 && sse_held_ms < 20000);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n,
			    "\"title\": \"function function t:hello b:4.5 b:1.2.3 c1000w p:x m:one m:two\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A page over IPv6: the test's server listens at [::1] only, and the
 * page is asked for by an address in brackets. The network stack opens
 * an IPv6 socket for it (tcp_socket_tessronos.cc) and the page comes:
 * its title is the one the server's answer gives.
 */
EXPORT void test_blink_ipv6( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;
	BOOL	up;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
#if !TS_NETSTACK_NETBSD
	KT_SKIP("the network stack has no IPv6 (NETSTACK=lwip)");
#endif
	if ( !make_page("http://[::1]:18093/p", &page) ) return;
	srv_family = AF_INET6;
	up = srv_start(HTTP_PORT + 13);
	srv_family = AF_INET;
	if ( !up ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	srv_family = AF_INET6;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=posted (GET)\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	srv_family = AF_INET;
	KT_ASSERT(srv_seen >= 1 && knl_strcmp(srv_path[0], "/p") == 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"posted (GET)\"") > 0);
	n = read_text(&page);
	KT_ASSERT(find_text(brmeta, n, "<p>http://[::1]:18093/p</p>") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

#else
EXPORT void test_blink_ipv6( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_socket( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
