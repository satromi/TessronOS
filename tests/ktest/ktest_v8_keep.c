/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_keep.c
 *	What the browser keeps for the user: the settings, the history, the
 *	passwords and addresses, what 〈消去〉 takes away, and the downloads.
 */

#include "ktest_v8_int.h"

LOCAL volatile BOOL	srv_stop_slow;

/*
 * The pages of test_blink_keep: "/k" is given a cookie that lasts an hour,
 * puts a value in localStorage and sends its form with POST to "/p",
 * whose title says what came in the body; "/k2", opened by another run of
 * the browser, puts in its title the cookie and the value it finds
 */
LOCAL CONST char page_keep[] =
	"<!DOCTYPE html><html><head><title>keep</title></head><body>"
	"<form method=\"post\" action=\"/p\"><input name=\"q\" value=\"abc\">"
	"<input name=\"r\" value=\"日本\"></form>"
	"<script>localStorage.setItem('keep', 'yes'); document.forms[0].submit();</script>"
	"</body></html>";
LOCAL CONST char page_keep2[] =
	"<!DOCTYPE html><html><head><title>keep2</title></head><body>"
	"<script>document.title = 'kept ' + document.cookie + ' ' + localStorage.getItem('keep');"
	"</script></body></html>";

/*
 * The pages of the tests of what the browser keeps for the user: "/clr"
 * leaves something of every kind, "/clrchk" says in its title what is
 * there; "/hi1" and "/hi2" are pages to have visited; "/dlgo" downloads
 * "/dlslow", which comes slowly; "/dlok" downloads "/dlfile"; "/aff" is a
 * form with an address's and "/cff" a card's fields.
 */
LOCAL CONST char page_clr[] =
	"<!doctype html><title>clr</title><script>(async function () {"
	" document.cookie = 'cl=1; max-age=3600; path=/'; localStorage.setItem('cl', '1');"
	" await new Promise(function (ok) { var o = indexedDB.open('cl', 1);"
	"  o.onupgradeneeded = function () { o.result.createObjectStore('s'); };"
	"  o.onsuccess = function () { o.result.close(); ok(); }; o.onerror = ok; });"
	" var c = await caches.open('cl'); await c.put('/clr', new Response('x'));"
	" await navigator.serviceWorker.register('/sw.js');"
	" var d = await navigator.storage.getDirectory(); await d.getFileHandle('cl', { create: true });"
	" document.title = 'set done'; })();</script>";
LOCAL CONST char page_clrchk[] =
	"<!doctype html><title>chk</title><script>(async function () {"
	" var r = 'c=' + ( document.cookie.indexOf('cl=1') >= 0 ? 1 : 0 ) + ' l=' + ( localStorage.getItem('cl') ? 1 : 0 );"
	" r += ' i=' + (await indexedDB.databases()).filter(function (x) { return x.name == 'cl'; }).length;"
	" r += ' k=' + (await caches.keys()).length;"
	" r += ' w=' + (await navigator.serviceWorker.getRegistrations()).length;"
	" var d = await navigator.storage.getDirectory(), n = 0; for await (var e of d.keys()) n++;"
	" r += ' f=' + n; document.title = 'chk ' + r; })();</script>";
LOCAL CONST char page_hi[] = "<!doctype html><title>visited page</title>";
LOCAL CONST char page_dlgo[] =
	"<!doctype html><title>dl</title><a id=a href='/dlslow' download='slow.bin'>x</a>"
	"<script>document.getElementById('a').click();</script>";
LOCAL CONST char page_dlok[] =
	"<!doctype html><title>dl</title><a id=a href='/dlfile' download='done.txt'>x</a>"
	"<script>document.getElementById('a').click();</script>";
/* test_blink_dlatt: an attachment of another site, opened from this page (a renderer of its own) */
LOCAL CONST char page_dlx[] =
	"<!doctype html><title>dlx</title>"
	"<script>setTimeout(function () { location.href = 'http://localhost:' + location.port + '/att2'; }, 1500);</script>";
/* test_blink_dlmime: a page that goes to the answer named after its "/dmp" (1 to 6) a while after it is shown */
LOCAL CONST char page_dmp[] =
	"<!doctype html><title>dmp</title>"
	"<script>setTimeout(function () { location.href = location.pathname.replace('/dmp', '/dm')"
	" + ( location.pathname == '/dmp1' ? '.zip' : location.pathname == '/dmp3' ? '.bin' : '' ); }, 1500);</script>";
/* test_blink_dlslow: a page that counts its seconds in its title, and goes to a download that comes slowly */
LOCAL CONST char page_dsp[] =
	"<!doctype html><title>dsp 0</title><script>var n = 0;"
	" setInterval(function () { document.title = 'dsp ' + ( ++n ); }, 1000);"
	" setTimeout(function () { location.href = '/dsl.bin'; }, 1500);</script>";
LOCAL CONST char page_aff[] =
	"<!doctype html><title>aff</title><body style='margin:0'><form>"
	"<input id=n autocomplete=name style='position:absolute;left:10px;top:10px;width:300px;height:30px'>"
	"<input id=z autocomplete=postal-code style='position:absolute;left:10px;top:60px'>"
	"<input id=e name=email style='position:absolute;left:10px;top:100px'></form><script>"
	"setInterval(function () { document.title = 'af n=' + n.value + ' z=' + z.value + ' e=' + e.value; }, 200);</script>";
LOCAL CONST char page_cff[] =
	"<!doctype html><title>cff</title><body style='margin:0'><form>"
	"<input id=c autocomplete=cc-number style='position:absolute;left:10px;top:10px;width:300px;height:30px'>"
	"<input id=m autocomplete=cc-exp-month style='position:absolute;left:10px;top:60px'>"
	"<input id=y autocomplete=cc-exp-year style='position:absolute;left:10px;top:100px'></form><script>"
	"setInterval(function () { document.title = 'cf c=' + c.value + ' m=' + m.value + ' y=' + y.value; }, 200);</script>";

/*
 * The pages of test_blink_pw. "/pw1": the password of "dave" (kept by an
 * older browser in the plain form, see pw_prepare) asked for, a passkey
 * made, a PasswordCredential stored ("bob"), and a login form filled in
 * ("alice") and sent; each is agreed to on the browser's panel. "/pw2",
 * in a browser started again: a sign-in with the passkey kept,
 * navigator.credentials.get({password}) chosen on the panel (the one kept
 * last offered first), and the login form's field focused, which the
 * browser offers to fill (the panel again). The passwords are put
 * together by the script and only whether they match is shown, so that
 * neither the pages kept in the cache nor the titles hold them;
 * localStorage carries the first run's answers to the title of the second.
 */
#define PW_PAGE_PWS \
	"var dave = ['Dl6', 'Jc2', 'Yf9'].join(''), bob = ['Kp4', 'Rw8', 'Zt1'].join(''), alice = ['Hm7', 'Vq3', 'Ns5'].join('');" \
	"function said(c) { return c ? c.id + ':' + ( c.password === dave ? 'dave' : c.password === bob ? 'bob'" \
	" : c.password === alice ? 'alice' : 'differ' ) : 'null'; }"

LOCAL CONST char page_pw1[] =
	"<!DOCTYPE html><html><head><title>pw1</title></head><body>"
	"<form id=\"f\" action=\"/pwdone\" method=\"post\"><input id=\"u\" name=\"u\"><input id=\"p\" type=\"password\" name=\"p\"></form>"
	"<script>var r = {};" PW_PAGE_PWS
	"function done() { localStorage.setItem('pw', JSON.stringify(r));"
	" document.title = 'pw1 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"(async function () {"
	" try { r.old = said(await navigator.credentials.get({ password: true, mediation: 'optional' })); }"
	" catch (e) { r.old = 'err:' + e.name; }"
	" done();"
	" try { var c = await navigator.credentials.create({ publicKey: { rp: { name: 't' },"
	"   user: { id: new Uint8Array([7]), name: 'carol', displayName: 'Carol' },"
	"   challenge: new Uint8Array(16), pubKeyCredParams: [{ type: 'public-key', alg: -7 }] } }); r.pk = 'made';"
	"  localStorage.setItem('pkid', JSON.stringify(Array.from(new Uint8Array(c.rawId)))); }"
	" catch (e) { r.pk = 'err:' + e.name; }"
	" done();"
	" try { await navigator.credentials.store(new PasswordCredential({ id: 'bob', password: bob, name: 'Bob' })); r.st = 'ok'; }"
	" catch (e) { r.st = 'err:' + e.name; }"
	" done();"
	" setTimeout(function () { document.getElementById('u').value = 'alice'; document.getElementById('p').value = alice;"
	"  document.getElementById('f').requestSubmit(); }, 2500);"
	"})();"
	"</script></body></html>";

LOCAL CONST char page_pw2[] =
	"<!DOCTYPE html><html><head><title>pw2</title></head><body>"
	"<form id=\"f\"><input id=\"u\"><input id=\"p\" type=\"password\"></form>"
	"<script>var r = JSON.parse(localStorage.getItem('pw') || '{}');" PW_PAGE_PWS
	"function done() { document.title = 'pw2 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"(async function () {"
	" try { var g = await navigator.credentials.get({ publicKey: { challenge: new Uint8Array([1, 2, 3]),"
	"   allowCredentials: [{ type: 'public-key', id: new Uint8Array(JSON.parse(localStorage.getItem('pkid'))) }] } });"
	"  r.pk2 = 'signed:' + new Uint8Array(g.response.userHandle)[0]; }"
	" catch (e) { r.pk2 = 'err:' + e.name; }"
	" done();"
	" try { r.get = said(await navigator.credentials.get({ password: true, mediation: 'optional' })); }"
	" catch (e) { r.get = 'err:' + e.name; }"
	" done();"
	" var u = document.getElementById('u'), p = document.getElementById('p'); u.focus();"
	" setInterval(function () { if ( p.value && !r.fill ) { r.fill = said({ id: u.value, password: p.value }); done(); } }, 300);"
	"})();"
	"</script></body></html>";

LOCAL CONST char page_pwdone[] =
	"<!DOCTYPE html><html><head><title>pwdone</title></head><body>sent</body></html>";

/*
 * "/pw3", of another site (localhost), in a third browser: an iframe of
 * 127.0.0.1 ("/pwf") whose login form's field takes the focus. The
 * renderer is localhost's, so 127.0.0.1's passwords are not offered there
 * (no panel, the field stays empty), and localhost has none of its own.
 */
LOCAL CONST char page_pw3[] =
	"<!DOCTYPE html><html><head><title>pw3</title></head><body>"
	"<iframe src=\"http://127.0.0.1:18156/pwf\" style=\"width:300px;height:120px\"></iframe>"
	"<script>var r = { frame: 'none' };"
	"function done() { document.title = 'pw3 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"window.onmessage = function (e) { if ( r.frame !== 'filled' ) r.frame = e.data; done(); };"
	"(async function () {"
	" try { var c = await navigator.credentials.get({ password: true, mediation: 'optional' }); r.get = c ? c.id : 'null'; }"
	" catch (e) { r.get = 'err:' + e.name; }"
	" done(); })();"
	"</script></body></html>";

LOCAL CONST char page_pwf[] =
	"<!DOCTYPE html><html><head><title>pwf</title></head><body>"
	"<form id=\"f\" onsubmit=\"return false\"><input id=\"u\"><input id=\"p\" type=\"password\"></form>"
	"<script>var u = document.getElementById('u'), p = document.getElementById('p');"
	"setTimeout(function () { u.focus(); }, 500);"
	"setInterval(function () { parent.postMessage(p.value ? 'filled' : ( document.activeElement === u ? 'empty' : 'nofocus' ), '*'); }, 300);"
	"</script></body></html>";

/*
 * test_blink_dlmime's answers: 'size' bytes that are not text (a fixed
 * run of pseudo-random bytes, beginning as a zip does when it is said to
 * be one) or lines of letters, under 'ctype' (NULL: no Content-Type)
 */
LOCAL void srv_dm( INT s, CONST char *ctype, UW size, BOOL text )
{
	static UB	buf[4096];
	char		num[16];
	UW		x = 12345, sent, i, n;

	srv_put(s, "HTTP/1.1 200 OK\r\n");
	if ( ctype != NULL ) {
		srv_put(s, "Content-Type: ");
		srv_put(s, ctype);
		srv_put(s, "\r\n");
	}
	srv_put(s, "Content-Length: ");
	srv_num(num, size, 10);
	srv_put(s, num);
	srv_put(s, "\r\nConnection: close\r\n\r\n");
	for ( sent = 0; sent < size; sent += n ) {
		n = ( size - sent < sizeof(buf) ) ? size - sent : sizeof(buf);
		for ( i = 0; i < n; i++ ) {
			x = x * 1103515245 + 12345;
			if ( text ) {
				buf[i] = ( ( sent + i ) % 64 == 63 ) ? '\n' : (UB)( 'a' + ( x >> 16 ) % 26 );
			} else {
				buf[i] = (UB)( x >> 16 );
			}
		}
		if ( sent == 0 && n >= 4 && ctype != NULL && knl_strcmp(ctype, "application/zip") == 0 ) {
			buf[0] = 'P';
			buf[1] = 'K';
			buf[2] = 3;
			buf[3] = 4;
		}
		if ( so_send(s, buf, n, 0) < 0 ) break;
	}
}

/* What test_blink_dlmime downloads */
LOCAL void srv_dm_file( CONST SRV_REQ *r )
{
	switch ( r->path[3] ) {
	  case '1': srv_dm(r->s, "application/zip", 1024, FALSE);		break;
	  case '2': srv_dm(r->s, "application/octet-stream", 1024, FALSE);	break;
	  case '3': srv_dm(r->s, NULL, 1024, FALSE);				break;
	  case '4': srv_dm(r->s, NULL, 2048, TRUE);				break;
	  case '5': srv_dm(r->s, "text/plain", 1024, FALSE);			break;
	  default:  srv_dm(r->s, "text/html", 1536 * 1024, FALSE);		break;
	}
}

/* "/dsl.bin": 640000 bytes that are not text, 5000 every half second: 64 s, longer than a page is waited for */
LOCAL void srv_dsl( CONST SRV_REQ *r )
{
	static UB	piece[5000];
	UW		x = 777, j;
	INT		k;

	srv_put(r->s, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: 640000\r\n"
		      "Connection: close\r\n\r\n");
	for ( k = 0; k < 128; k++ ) {
		for ( j = 0; j < sizeof(piece); j++ ) {
			x = x * 1103515245 + 12345;
			piece[j] = (UB)( x >> 16 );
		}
		if ( so_send(r->s, piece, sizeof(piece), 0) < 0 ) break;
		tk_dly_tsk(500);
	}
}

/* "/dlslow": half a megabyte in pieces, for a minute: long enough to be seen going and stopped */
LOCAL void srv_dlslow( CONST SRV_REQ *r )
{
	INT	k;

	srv_put(r->s, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: 512000\r\nConnection: close\r\n\r\n");
	for ( k = 0; k < 120 && !srv_stop_slow; k++ ) {
		static char	piece[4267];

		knl_memset(piece, 'd', sizeof(piece) - 1);
		srv_put(r->s, piece);
		tk_dly_tsk(500);
	}
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_keep[] = {
	SRV_BODY("/k", SRV_SAME, SRV_HTML "Set-Cookie: pk=kept; Max-Age=3600; Path=/\r\n", page_keep),
	SRV_PAGE("/k2", page_keep2),
	SRV_PAGE("/clr", page_clr),
	SRV_PAGE("/clrchk", page_clrchk),
	SRV_PAGE("/hi1", page_hi),
	SRV_PAGE("/hi2", page_hi),
	SRV_PAGE("/dlgo", page_dlgo),
	SRV_PAGE("/dlok", page_dlok),
	SRV_PAGE("/dlx", page_dlx),
	SRV_PAGE("/dsp", page_dsp),
	SRV_PAGE("/aff", page_aff),
	SRV_PAGE("/cff", page_cff),
	SRV_PAGE("/pw1", page_pw1),
	SRV_PAGE("/pw2", page_pw2),
	SRV_PAGE("/pw3", page_pw3),
	SRV_PAGE("/pwf", page_pwf),
	SRV_PAGE("/pwdone", page_pwdone),
	SRV_SAYS("/dlfile", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello"),
	SRV_CALL("/dlslow", srv_dlslow),
	SRV_SAYS("/att2", SRV_SAME, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
		 "Content-Disposition: attachment; filename=\"att2.txt\"\r\nContent-Length: 8\r\n"
		 "Connection: close\r\n\r\natt2text"),
	SRV_PAGE("/dmp1", page_dmp),
	SRV_PAGE("/dmp2", page_dmp),
	SRV_PAGE("/dmp3", page_dmp),
	SRV_PAGE("/dmp4", page_dmp),
	SRV_PAGE("/dmp5", page_dmp),
	SRV_PAGE("/dmp6", page_dmp),
	SRV_CALL("/dm1.zip", srv_dm_file),
	SRV_CALL("/dm2", srv_dm_file),
	SRV_CALL("/dm3.bin", srv_dm_file),
	SRV_CALL("/dm4", srv_dm_file),
	SRV_CALL("/dm5", srv_dm_file),
	SRV_CALL("/dm6", srv_dm_file),
	SRV_CALL("/dsl.bin", srv_dsl),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

/* How many windows, panels and parts there are (ob_lst_obj) */
LOCAL INT windows_count( void )
{
	TS_UUID	*list;
	INT	cnt = kt_lst_obj(OB_T_WINDOW, 0, &list);

	if ( cnt >= 0 ) Kfree(list);
	return cnt;
}

/*
 * A form sent with POST, and what outlives the browser (BROWSER_BLINK=1).
 * "/k" is given a cookie that lasts an hour, puts "yes" in localStorage
 * and sends its form with POST: the server must be asked for "/p" with
 * the form's fields in the body (the Japanese one encoded), and the page
 * object's title is then the page "/p" made of it. A second run of the
 * browser opens "/k2", whose script finds the cookie and the value the
 * first run left in their objects (the learning box's ブラウザのCookie and
 * ブラウザの保存域) and puts them in its title.
 */
EXPORT void test_blink_keep( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2;
	INT	n, i;
	BOOL	posted = FALSE;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18085/k", &page) ) return;
	if ( !make_page("http://127.0.0.1:18085/k2", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 5) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		KT_SKIP("no network stack");
	}
	srv_body[0] = '\0';
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=posted q=abc&r=%E6%97%A5%E6%9C%AC\nquit=60000\n",
				 NULL, NULL), 0);
	for ( i = 0; i < srv_seen && i < SEEN_MAX; i++ ) {
		if ( knl_strcmp(srv_path[i], "/p") == 0 ) posted = TRUE;
	}
	tm_printf((UB*)"  the form sent: %s\n", srv_body);
	KT_ASSERT(posted);
	KT_ASSERT(knl_strcmp(srv_body, "q=abc&r=%E6%97%A5%E6%9C%AC") == 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"posted q=abc&r=%E6%97%A5%E6%9C%AC\"") > 0);

	KT_ASSERT_EQ(run_browser(&page2, "ready=" BRREADY "\nquit=3000\n", "/boot/BKEEP.PPM", NULL), 0);
	srv_end();
	n = read_title();
	/*
	 * The cookie that lasts an hour and the value came back. The jar is
	 * the machine's session's (14.8): the session cookies the tests
	 * before this one left on 127.0.0.1 (test_blink's k and j) may be
	 * there with it, as they would be for any window of this session.
	 */
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"kept ") > 0);
	KT_ASSERT(find_text(brmeta, n, "pk=kept") > 0);
	KT_ASSERT(find_text(brmeta, n, " yes\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
}

/*
 * Passkeys and passwords kept (BROWSER_BLINK=1): "/pw1" and, in a browser
 * started again, "/pw2" (see page_pw1). Enter agrees on each panel: the
 * passkey's making, the stored password, the form's password; then the
 * passkey's sign-in, the password chosen (the first of the list), the
 * form filled.
 */
LOCAL INT	pw_panels;		/* the panels the run asks on */

LOCAL void pw_check( CONST TS_UUID *page )
{
	INT	i;

	(void)page;
	for ( i = 0; i < pw_panels; i++ ) {
		tk_dly_tsk(2500);
		type_key(0x28, 0);
	}
	tk_dly_tsk(2000);
}

/*
 * The passwords of test_blink_pw, kept backwards here so that the
 * kernel's image on the disk does not hold them as they are
 */
LOCAL CONST char *CONST pw_backwards[3] = { "9fY2cJ6lD", "1tZ8wR4pK", "5sN3qV7mH" };	/* dave, bob, alice */
#define PW_LEN		9

LOCAL void pw_word( INT i, char *out )
{
	INT	k;

	for ( k = 0; k < PW_LEN; k++ ) out[k] = pw_backwards[i][PW_LEN - 1 - k];
	out[PW_LEN] = '\0';
}

LOCAL UW pw_crc32( CONST UB *p, INT n )
{
	UW	c = 0xffffffffU;
	INT	i, k;

	for ( i = 0; i < n; i++ ) {
		c ^= p[i];
		for ( k = 0; k < 8; k++ ) c = ( c >> 1 ) ^ ( 0xedb88320U & ( 0U - ( c & 1U ) ) );
	}
	return c ^ 0xffffffffU;
}

LOCAL UW pw_get32( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

LOCAL void pw_put32( UB *p, UW v )
{
	p[0] = (UB)v;
	p[1] = (UB)( v >> 8 );
	p[2] = (UB)( v >> 16 );
	p[3] = (UB)( v >> 24 );
}

#define PW_REC		9		/* the passwords and passkeys in the browser's storage object */
#define PW_RECMAX	16384
LOCAL UB	pw_rec[PW_RECMAX];

/* Record 9 of the browser's storage object into pw_rec: its size, -1 when there is none */
LOCAL INT pw_read( TS_UUID *st )
{
	T_OBREC	r[32];
	INT	cnt = 0, i, size = -1;
	SZ	got = 0;
	ID	k;

	if ( ts_str_to_uuid(SYSDEF_BROWSER_STORAGE, st) < E_OK ) return -1;
	k = ob_opn_obj(st, OB_OP_R);
	if ( k <= 0 ) return -1;
	if ( ob_lst_rec(k, r, 32, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 32; i++ ) {
			if ( r[i].recno == PW_REC ) size = (INT)r[i].size;
		}
	}
	if ( size > PW_RECMAX ) size = PW_RECMAX;
	if ( size > 0 && ( ob_rea_rec(k, PW_REC, 0, pw_rec, size, &got) < E_OK || got != size ) ) size = -1;
	ob_cls_obj(k);
	return size;
}

/*
 * The sealed record's parts (after its 12-byte head and "BRK1"): for
 * each, the user and the key object; the number of parts, -1 when the
 * record is not sealed
 */
LOCAL INT pw_parts( INT size, TS_UUID *user, TS_UUID *keyobj, INT max )
{
	INT	at = 20, n = 0, len;
	UW	cnt;

	if ( size < 20 || pw_rec[0] != 'B' || pw_rec[1] != 'R' || pw_rec[2] != 'S' || pw_rec[3] != '1'
	     || pw_rec[12] != 'B' || pw_rec[13] != 'R' || pw_rec[14] != 'K' || pw_rec[15] != '1' ) return -1;
	cnt = pw_get32(pw_rec + 16);
	while ( n < (INT)cnt && at + 48 <= size ) {
		if ( n < max ) {
			knl_memcpy(&user[n], pw_rec + at, 16);
			knl_memcpy(&keyobj[n], pw_rec + at + 16, 16);
		}
		len = (INT)pw_get32(pw_rec + at + 44);
		at += 48 + len;
		n++;
	}
	return ( at == size ) ? n : -1;
}

/*
 * Before the first run: what earlier runs kept taken away (the key
 * objects of the parts deleted), and the password of "dave" put in
 * record 9 in the plain form an older browser kept it in. The name is
 * long, so that the record is more than an object block holds in itself
 * and is written to blocks of its own, and the password is at both ends.
 */
#define PW_NAMELEN	6000
LOCAL BOOL pw_prepare( void )
{
	static CONST char head[] = "{\"passkeys\":[],\"passwords\":[{\"origin\":\"http://127.0.0.1:18156\","
				   "\"id\":\"dave\",\"name\":\"";
	TS_UUID	st, user[8], keyobj[8];
	T_OBREC	r[32];
	INT	size, n, i, cnt = 0, recno, len;
	char	pw[16];
	SZ	asz = 0;
	ID	k;
	BOOL	ok;

	size = pw_read(&st);
	n = pw_parts(size, user, keyobj, 8);
	for ( i = 0; i < n && i < 8; i++ ) {
		(void)ob_unl_obj(&keyobj[i]);
		(void)ob_del_obj(&keyobj[i]);
	}
	pw_word(0, pw);
	len = (INT)knl_strlen(head);
	knl_memcpy(pw_rec + 12, head, len);
	knl_memcpy(pw_rec + 12 + len, pw, PW_LEN);
	len += PW_LEN;
	knl_memset(pw_rec + 12 + len, 'n', PW_NAMELEN);
	len += PW_NAMELEN;
	knl_memcpy(pw_rec + 12 + len, "\",\"password\":\"", 14);
	len += 14;
	knl_memcpy(pw_rec + 12 + len, pw, PW_LEN);
	len += PW_LEN;
	knl_memcpy(pw_rec + 12 + len, "\"}]}", 4);
	len += 4;
	knl_memcpy(pw_rec, "BRS1", 4);
	pw_put32(pw_rec + 4, (UW)len);
	pw_put32(pw_rec + 8, pw_crc32(pw_rec + 12, len));
	k = ob_opn_obj(&st, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD);
	if ( k <= 0 ) return FALSE;
	ok = ob_lst_rec(k, r, 32, &cnt) >= E_OK;
	for ( i = cnt; ok && i <= PW_REC; i++ ) {
		recno = -1;
		ok = ob_apd_rec(k, OB_RT_SYSDATA, 0, &recno) >= E_OK && recno == i;
	}
	ok = ok && ob_wri_rec(k, PW_REC, 0, pw_rec, 12 + len, &asz) >= E_OK && asz == 12 + len
	     && ob_trn_rec(k, PW_REC, (UD)( 12 + len )) >= E_OK;
	ob_cls_obj(k);
	knl_memset(pw_rec, 0, sizeof(pw_rec));
	return ok;
}

/* The places on the disk the machine started from that hold one of the passwords: their number */
LOCAL INT pw_scan( void )
{
	DiskInfo	info;
	char		pw[3][16];
	UB		*buf;
	SZ		asz = 0;
	INT		i, w, k, n, found = 0;
	UD		at, total;
	ID		dd;
	CONST INT	chunk = 2048;	/* blocks of 512 bytes read at a time */

	for ( w = 0; w < 3; w++ ) pw_word(w, pw[w]);
	dd = tk_opn_dev((UB *)KT_DISK, TD_READ);
	if ( dd < E_OK ) return -1;
	buf = (UB *)Kmalloc(chunk * 512 + 16);
	if ( buf == NULL || tk_srea_dev(dd, TDN_DISKINFO, &info, sizeof(info), &asz) < E_OK ) {
		if ( buf != NULL ) Kfree(buf);
		tk_cls_dev(dd, 0);
		return -1;
	}
	total = (UD)info.blockcont;
	knl_memset(buf, 0, 16);
	for ( at = 0; at < total; at += (UD)n ) {
		n = ( total - at > (UD)chunk ) ? chunk : (INT)( total - at );
		/* the last 16 bytes of the chunk before are kept in front, for a word across the two */
		if ( tk_srea_dev(dd, (W)at, buf + 16, (SZ)n * 512, &asz) < E_OK ) break;
		for ( i = 0; i + PW_LEN <= n * 512 + 16; i++ ) {
			for ( w = 0; w < 3; w++ ) {
				for ( k = 0; k < PW_LEN && buf[i + k] == (UB)pw[w][k]; k++ ) ;
				if ( k == PW_LEN && i + PW_LEN > 16 ) {
					tm_printf((UB *)"  the password %d is on the disk at byte %u\n", w,
						  (UINT)( at * 512 + (UD)i - 16 ));
					found++;
				}
			}
		}
		knl_memcpy(buf, buf + n * 512, 16);
	}
	tk_cls_dev(dd, 0);
	Kfree(buf);
	return found;
}

/*
 * After the runs: record 9 sealed, of one part, whose key object is the
 * user's own and is open to no one else; none of the passwords on the
 * disk, once the volume's blocks are written
 */
LOCAL void pw_verify( void )
{
	TS_UUID	st, user[8], keyobj[8];
	static UD	prt_b[KT_PRT_UD];	/* a protection with room for its entries */
	T_OBPRT		*prt = (T_OBPRT *)prt_b;
	INT	size, n, w, k, i;
	char	pw[16];

	size = pw_read(&st);
	n = pw_parts(size, user, keyobj, 8);
	tm_printf((UB *)"  record 9: %d bytes, %d parts\n", size, n);
	KT_ASSERT_EQ(n, 1);
	if ( n == 1 ) {
		KT_ASSERT_ER(ob_get_prt(&keyobj[0], prt, KT_PRT_SIZE, NULL), E_OK);
		KT_ASSERT(ts_uuid_cmp(&prt->owner, &user[0]) == 0);
		KT_ASSERT_EQ(prt->mode, 0600);
		KT_ASSERT_EQ(prt->nacl, 0);
	}
	for ( w = 0; w < 3 && size > 0; w++ ) {
		pw_word(w, pw);
		for ( i = 0; i + PW_LEN <= size; i++ ) {
			for ( k = 0; k < PW_LEN && pw_rec[i + k] == (UB)pw[k]; k++ ) ;
			KT_ASSERT(k < PW_LEN);
		}
	}
	KT_ASSERT(size <= 0 || find_text((CONST char *)pw_rec, size, "passwords") < 0);
	(void)ts_sync_blk(knl_obfile_vol_of(&st));
	KT_ASSERT_EQ(pw_scan(), 0);
}

EXPORT void test_blink_pw( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2, page3;
	INT	n;
	BOOL	up;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18156/pw1", &page) ) return;
	if ( !make_page("http://127.0.0.1:18156/pw2", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !make_page("http://localhost:18156/pw3", &page3) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		return;
	}
	if ( !srv_start(HTTP_PORT + 76) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		(void)ob_del_obj(&page3);
		KT_SKIP("no network stack");
	}
	KT_ASSERT(pw_prepare());
	up = desk_up();
	if ( up ) {
		pw_panels = 4;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=17000\n", NULL, pw_check), 0);
		n = read_title();
		tm_printf((UB *)"  first run: %s\n", brmeta);
		pw_panels = 3;
		KT_ASSERT_EQ(run_browser(&page2, "ready=" BRREADY "\nquit=14000\n", NULL, pw_check), 0);
	}
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "old=dave:dave") > 0);
	KT_ASSERT(find_text(brmeta, n, "pk=made") > 0);
	KT_ASSERT(find_text(brmeta, n, "st=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "pk2=signed:7") > 0);
	KT_ASSERT(find_text(brmeta, n, "get=alice:alice") > 0);
	KT_ASSERT(find_text(brmeta, n, "fill=alice:alice") > 0);
	if ( up ) {
		/* another site's page with an iframe of 127.0.0.1: Enter twice, which would agree to a panel if one came */
		pw_panels = 2;
		KT_ASSERT_EQ(run_browser(&page3, "ready=" BRREADY "\nquit=12000\n", NULL, pw_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	tm_printf((UB *)"  another site: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "frame=empty") > 0);
	KT_ASSERT(find_text(brmeta, n, "get=null") > 0);
	pw_verify();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page3), E_OK);
}

/*
 * 〈設定〉 (BROWSER_BLINK=1): the run of test_blink_pw leaves two passwords
 * and more kept and a passkey; the window opened from the menu's item
 * lists them, the passwords hidden until the switch is on; one changed
 * and one removed, and the passkey removed, are so in the next run too.
 */
EXPORT void test_blink_settings( void )
{
	T_FSTAT	st;
	TS_UUID	page, blank;
	static char	got[4096];
	char		pw[16];
	INT	n, rows;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18261/pw1", &page) ) return;
	if ( !make_page("about:blank", &blank) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 181) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&blank);
		KT_SKIP("no network stack");
	}
	KT_ASSERT(pw_prepare());
	if ( desk_up() ) {
		pw_panels = 4;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=17000\n", NULL, pw_check), 0);
		/* hidden at first: the first row's password is not to be read in what the list shows */
		pw_word(0, pw);
		KT_ASSERT_EQ(run_browser(&blank, "ready=" BRREADY "\nquit=9000\nmenu=settings\nsetstep=dump:" BRSET "\n",
					 NULL, NULL), 0);
		n = set_read(got, sizeof(got));
		tm_printf((UB *)"  listed %d bytes\n", n);
		KT_ASSERT(find_text(got, n, "1:http://127.0.0.1") >= 0);
		KT_ASSERT(find_text(got, n, "dave") >= 0);
		KT_ASSERT(find_text(got, n, pw) < 0);
		/* the switch on: the password is there */
		KT_ASSERT_EQ(run_browser(&blank, "ready=" BRREADY "\nquit=9000\nmenu=settings\nsetstep=set:2:1\nsetstep=dump:" BRSET "\n",
					 NULL, NULL), 0);
		n = set_read(got, sizeof(got));
		KT_ASSERT(find_text(got, n, pw) >= 0);
		/* the first changed, the second removed, the passkey removed */
		KT_ASSERT_EQ(run_browser(&blank, "ready=" BRREADY "\nquit=12000\nmenu=settings\nsetstep=answer:102\nsetstep=pw:Zq7Newpass\n"
					 "setstep=set:2:1\nsetstep=pick:1:1\nsetstep=press:3\nsetstep=pick:1:2\nsetstep=press:4\n"
					 "setstep=sheet:2\nsetstep=pick:10:1\nsetstep=press:11\nsetstep=dump:" BRSET "\n",
					 NULL, NULL), 0);
		/* the next run: what was done is kept */
		KT_ASSERT_EQ(run_browser(&blank, "ready=" BRREADY "\nquit=9000\nmenu=settings\nsetstep=set:2:1\n"
					 "setstep=sheet:2\nsetstep=sheet:1\nsetstep=set:2:1\nsetstep=dump:" BRSET "\n", NULL, NULL), 0);
		n = set_read(got, sizeof(got));
		tm_printf((UB *)"  after: %s\n", "(rows)");
		KT_ASSERT(find_text(got, n, "Zq7Newpass") >= 0);
		KT_ASSERT(find_text(got, n, pw) < 0);
		KT_ASSERT(find_text(got, n, "10:") < 0);	/* no passkey */
		for ( rows = 0, n = find_text(got, n, "1:http"); n >= 0 && got[n] != '\0'; ) {
			INT	m = find_text(got + n, (INT)knl_strlen(got + n), "1:http");

			if ( m < 0 ) break;
			rows++;
			n += m + 1;
		}
		tm_printf((UB *)"  %d passwords left\n", rows);
		KT_ASSERT(rows >= 1);
		/* the window as it looks, for a person to read */
		shot_later = "/boot/BSET3B.PPM";
		shot_wait = 3000;
		(void)run_browser(&blank, "ready=" BRREADY "\nquit=8000\nmenu=settings\nsetstep=sheet:3\n", "/boot/BSET3.PPM", NULL);
		shot_later = NULL;
		(void)run_browser(&blank, "ready=" BRREADY "\nquit=6000\nmenu=settings\nsetstep=sheet:7\n", "/boot/BSET7.PPM", NULL);
		/*
		 * The browser ends while the settings window is still busy (a
		 * step waiting): its window is told to close and not waited
		 * for, and the process ends with the window up. The system
		 * takes the window, its panel and the panel's parts with it,
		 * and the next browser's window is found among the windows
		 */
		n = windows_count();
		KT_ASSERT_EQ(run_browser(&blank, "ready=" BRREADY "\nquit=4000\nmenu=settings\nsetstep=wait:20000\n",
					 NULL, NULL), 0);
		tk_dly_tsk(500);
		rows = windows_count();
		tm_printf((UB *)"  windows before %d, after the browser ended with its settings up %d\n", n, rows);
		KT_ASSERT(rows <= n);
		KT_ASSERT_EQ(run_browser(&blank, "ready=" BRREADY "\nquit=3000\n", NULL, NULL), 0);
		desk_down();
	}
	srv_end();
	knl_memset(got, 0, sizeof(got));
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&blank), E_OK);
}

/* ---------------------------------------------------------------- what the browser keeps for the user */

IMPORT INT  knl_oj_put( UB *out, INT pos, INT max, CONST char *s );
IMPORT INT  knl_oj_put_uuid( UB *out, INT pos, INT max, CONST TS_UUID *u );
IMPORT ER   knl_ob_login_check( CONST TS_UUID *user, CONST UB *password, T_OBCRD *crd );

/* A browser on 'page' with these lines and a test's time; the title as read_title gives it, in brmeta */
LOCAL INT keep_run( CONST TS_UUID *page, CONST char *lines, void (*check)( CONST TS_UUID *page ) )
{
	static char	l[1024];

	knl_strcpy(l, "ready=" BRREADY "\n");
	knl_strcat(l, lines);
	KT_ASSERT_EQ(run_browser(page, l, NULL, check), 0);
	return read_title();
}

#define SET_OPEN	"menu=settings\nsetstep=answer:102\n"

/*
 * 閲覧データの消去: "/clr" leaves a cookie, localStorage, a database, a
 * cache, a service worker and a file; "/clrchk" sees them in a later run.
 * A clearing from a time still to come takes nothing; one of the other
 * site takes nothing of this; all of the site takes it all, and the next
 * run finds nothing.
 */
EXPORT void test_blink_clear( void )
{
	T_FSTAT	st;
	TS_UUID	set, chk, blank;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18262/clr", &set) ) return;
	if ( !make_page("http://127.0.0.1:18262/clrchk", &chk) ) return;
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 182) ) KT_SKIP("no network stack");
	n = keep_run(&set, "quit=9000\n", NULL);
	KT_ASSERT(find_text(brmeta, n, "set done") > 0);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  kept: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "chk c=1 l=1 i=1 k=1 w=1 f=1") > 0);
	/* from a time to come: nothing is that new */
	n = keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:3\nsetstep=future:1\nsetstep=press:32\n", NULL);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  after a clearing from later: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "chk c=1 l=1 i=1 k=1 w=1 f=1") > 0);
	/* another site's: nothing of this */
	n = keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:3\nsetstep=site:example.org\nsetstep=press:32\n", NULL);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  after another site's clearing: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "chk c=1 l=1 i=1 k=1 w=1 f=1") > 0);
	/* this site's: all of it, off the disk */
	n = keep_run(&blank, "quit=8000\n" SET_OPEN "setstep=sheet:3\nsetstep=site:127.0.0.1\nsetstep=press:32\n", NULL);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  after this site's clearing: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "chk c=0 l=0 i=0 k=0 w=0 f=0") > 0);
	/* left again, and everything cleared: the default of the sheet */
	n = keep_run(&set, "quit=9000\n", NULL);
	n = keep_run(&blank, "quit=8000\n" SET_OPEN "setstep=sheet:3\nsetstep=press:32\n", NULL);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  after clearing everything: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "chk c=0 l=0 i=0 k=0 w=0 f=0") > 0);
	srv_end();
	(void)ob_del_obj(&set);
	(void)ob_del_obj(&chk);
	(void)ob_del_obj(&blank);
}

/*
 * Cookies and site data are the user's own. What an older browser left in
 * the shared record ("BRLS" of an origin, in the older form) is found by
 * the first user, and is gone from the shared record; another user finds
 * neither that nor what the first left, and the user's object is the
 * user's alone.
 */
LOCAL void put_shared_local( CONST char *origin )
{
	static UB	r[512];
	TS_UUID		u;
	INT		n = 12, len, k;
	SZ		asz = 0;
	ID		key;
	CONST char	*key1 = "cl", *val = "1";

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BROWSER_STORAGE, &u), E_OK);
	knl_memcpy(r + n, "BRLS", 4);
	n += 4;
	pw_put32(r + n, 1);
	n += 4;
	pw_put32(r + n, 1);
	n += 4;
	len = (INT)knl_strlen(origin);
	pw_put32(r + n, (UW)len);
	n += 4;
	knl_memcpy(r + n, origin, len);
	n += len;
	pw_put32(r + n, 1);
	n += 4;
	for ( k = 0; k < 2; k++ ) {
		CONST char *t = k == 0 ? key1 : val;
		len = (INT)knl_strlen(t);
		pw_put32(r + n, (UW)len);
		n += 4;
		knl_memcpy(r + n, t, len);
		n += len;
	}
	knl_memcpy(r, "BRS1", 4);
	pw_put32(r + 4, (UW)( n - 12 ));
	pw_put32(r + 8, pw_crc32(r + 12, n - 12));
	key = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD);
	KT_ASSERT(key > 0);
	if ( key <= 0 ) return;
	KT_ASSERT_ER(ob_wri_rec(key, 1, 0, r, n, &asz), E_OK);
	KT_ASSERT_ER(ob_trn_rec(key, 1, (UD)n), E_OK);
	(void)ob_trn_rec(key, 17, 0);
	ob_cls_obj(key);
}

LOCAL INT shared_local_size( void )
{
	TS_UUID	u;
	T_OBREC	r[32];
	INT	cnt = 0, i;
	ID	key;
	INT	size = -1;

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BROWSER_STORAGE, &u), E_OK);
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) return -1;
	if ( ob_lst_rec(key, r, 32, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 32; i++ ) {
			if ( r[i].recno == 1 ) size = (INT)r[i].size;
		}
	}
	ob_cls_obj(key);
	return size;
}

EXPORT void test_blink_users( void )
{
	static CONST char *names[2] = { "ktbrowser1", "ktbrowser2" };
	T_FSTAT	st;
	TS_UUID	set, chk, user[2];
	T_OBCRD	*crd[2];
	UB	meta[256];
	T_OBCRE	oc;
	INT	i, n;
	CONST char	*pw = "ktest-pw";

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	for ( i = 0; i < 2; i++ ) {
		n = knl_oj_put(meta, 0, sizeof(meta), "{\"name\":\"");
		n = knl_oj_put(meta, n, sizeof(meta), names[i]);
		n = knl_oj_put(meta, n, sizeof(meta), "\",\"tessronos\":{\"user\":{\"name\":\"");
		n = knl_oj_put(meta, n, sizeof(meta), names[i]);
		n = knl_oj_put(meta, n, sizeof(meta), "\",\"groups\":[");
		n = knl_oj_put_uuid(meta, n, sizeof(meta), &ob_group_users);
		n = knl_oj_put(meta, n, sizeof(meta), "]}}}");
		knl_memset(&oc, 0, sizeof(oc));
		oc.type = OB_T_STORAGE;
		oc.sub = OB_S_FILE;
		oc.json = meta;
		oc.jsonsz = n;
		if ( ob_cre_obj(&oc, &user[i]) < E_OK ) KT_SKIP("no store for a user object");
		KT_ASSERT_ER(ob_set_pwd(&user[i], (CONST UB *)pw), E_OK);
		crd[i] = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
		KT_ASSERT_ER(knl_ob_login_check(&user[i], (CONST UB *)pw, crd[i]), E_OK);
	}
	if ( !make_page("http://127.0.0.1:18263/clr", &set) ) return;
	if ( !make_page("http://127.0.0.1:18263/clrchk", &chk) ) return;
	if ( !srv_start(HTTP_PORT + 183) ) KT_SKIP("no network stack");

	/* the first user: what the older browser left is theirs, and the shared record gives it up */
	put_shared_local("http://127.0.0.1:18263");
	KT_ASSERT_ER(kt_session(crd[0]), E_OK);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  the first user finds: %s; the shared record %d bytes\n", brmeta, shared_local_size());
	KT_ASSERT(find_text(brmeta, n, "l=1") > 0);
	KT_ASSERT(shared_local_size() < 12);
	n = keep_run(&set, "quit=9000\n", NULL);
	n = keep_run(&chk, "quit=6000\n", NULL);
	KT_ASSERT(find_text(brmeta, n, "chk c=1 l=1 i=1 k=1 w=1 f=1") > 0);

	/* the second: nothing of the first's */
	KT_ASSERT_ER(kt_session(crd[1]), E_OK);
	n = keep_run(&chk, "quit=6000\n", NULL);
	tm_printf((UB *)"  the second user finds: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "chk c=0 l=0 i=0 k=0 w=0 f=0") > 0);

	/* and the first still has theirs */
	KT_ASSERT_ER(kt_session(crd[0]), E_OK);
	n = keep_run(&chk, "quit=6000\n", NULL);
	KT_ASSERT(find_text(brmeta, n, "chk c=1 l=1 i=1 k=1 w=1 f=1") > 0);

	KT_ASSERT_ER(kt_session(NULL), E_OK);
	srv_end();
	for ( i = 0; i < 2; i++ ) Kfree(crd[i]);
	(void)ob_del_obj(&set);
	(void)ob_del_obj(&chk);
}

/*
 * History: pages visited in one run are listed in the next, with their
 * titles; one is removed; letters typed in the address field complete to
 * the page that is left, and Enter goes to it.
 */
LOCAL BOOL hist_went;

LOCAL void hist_type( CONST TS_UUID *page )
{
	static CONST UB	keys[] = { 0x1E, 0x1F, 0x24 };	/* 1 2 7: the start of 127.0.0.1 */
	INT		i;

	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
	caret_press(page);
	type_key(0x0F, HID_MOD_LCTRL);
	tk_dly_tsk(300);
	for ( i = 0; i < 3; i++ ) type_key(keys[i], 0);
	tk_dly_tsk(300);
	type_key(0x28, 0);
	hist_went = asked_for("/hi2", 8000);
}

EXPORT void test_blink_history( void )
{
	T_FSTAT	st;
	TS_UUID	hi1, blank, d;
	static char	got[4096];
	INT	n, i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18264/hi1", &hi1) ) return;
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 184) ) KT_SKIP("no network stack");
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
	/* everything of earlier tests out, then the two visited */
	n = keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:3\nsetstep=set:28:1\nsetstep=press:32\n", NULL);
	n = keep_run(&hi1, "quit=6000\nthen=http://127.0.0.1:18264/hi2\n", NULL);
	n = keep_run(&blank, "quit=6000\n" SET_OPEN "setstep=sheet:4\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  listed: %d bytes\n", n);
	KT_ASSERT(find_text(got, n, "/hi1") > 0);
	KT_ASSERT(find_text(got, n, "/hi2") > 0);
	KT_ASSERT(find_text(got, n, "visited page") > 0);
	/* the first row is the last visited, /hi2: the one before it removed */
	n = keep_run(&blank, "quit=6000\n" SET_OPEN "setstep=sheet:4\nsetstep=pick:40:2\nsetstep=press:41\n", NULL);
	n = keep_run(&blank, "quit=6000\n" SET_OPEN "setstep=sheet:4\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	KT_ASSERT(find_text(got, n, "/hi1") < 0);
	KT_ASSERT(find_text(got, n, "/hi2") > 0);
	hist_went = FALSE;
	(void)keep_run(&blank, "quit=16000\n", hist_type);
	tm_printf((UB *)"  completed to /hi2: %d\n", hist_went);
	KT_ASSERT(hist_went);
	dt_quit();
	wm_update();
	srv_end();
	(void)ob_del_obj(&hi1);
	(void)ob_del_obj(&blank);
}

/*
 * A history of thousands of pages, as a machine used for long has: the
 * list of 〈履歴〉 shows every one of them (its names are more than a
 * panel's parts once had room for together), and the window opens with
 * them in a few seconds. The history is cleared again afterwards.
 */
#define HIST_MANY	3000

EXPORT void test_blink_hist_many( void )
{
	T_FSTAT	st;
	TS_UUID	blank, d;
	SYSTIM	t0, t1;
	char	*got;
	INT	n, i, rows;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("about:blank", &blank) ) return;
	got = (char *)Kmalloc(512 * 1024);
	KT_ASSERT(got != NULL);
	if ( got == NULL ) return;
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
	(void)fs_unlink(BRSET);
	(void)tk_get_otm(&t0);
	(void)keep_run(&blank, "quit=15000\n" SET_OPEN "setstep=histfill:3000\nsetstep=sheet:4\nsetstep=dump:" BRSET "\n", NULL);
	(void)tk_get_otm(&t1);
	n = set_read(got, 512 * 1024);
	for ( rows = 0, i = 0; i + 3 < n; i++ ) {
		if ( ( i == 0 || got[i - 1] == '\n' ) && got[i] == '4' && got[i + 1] == '0' && got[i + 2] == ':' ) rows++;
	}
	tm_printf((UB *)"  %d rows of the history listed, %d bytes, the run %d ms\n", rows, n, (INT)( t1.lo - t0.lo ));
	KT_ASSERT(rows >= HIST_MANY);
	KT_ASSERT(find_text(got, n, "fill.test/2999/") > 0);
	/* the window as it looks with them, for a person to read */
	(void)run_browser(&blank, "ready=" BRREADY "\nquit=8000\nmenu=settings\nsetstep=sheet:4\n", "/boot/BHIST.PPM", NULL);
	/* everything out again */
	(void)keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:3\nsetstep=set:28:1\nsetstep=press:32\n", NULL);
	dt_quit();
	wm_update();
	Kfree(got);
	(void)ob_del_obj(&blank);
}

/* HTTPS rules: a host's kept to the next run, and gone with the history (the rule added by a test's line; no TLS server here) */
EXPORT void test_blink_hsts( void )
{
	T_FSTAT	st;
	TS_UUID	blank;
	static char	got[512];
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("about:blank", &blank) ) return;
	n = keep_run(&blank, "quit=5000\nmenu=settings\nsetstep=hsts:hsts.example\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	KT_ASSERT(find_text(got, n, "hsts=0") >= 0);
	n = keep_run(&blank, "quit=4000\nhstsadd=hsts.example\n", NULL);
	n = keep_run(&blank, "quit=5000\nmenu=settings\nsetstep=hsts:hsts.example\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  in the next run: %s\n", got);
	KT_ASSERT(find_text(got, n, "hsts=1") >= 0);
	n = keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:3\nsetstep=set:28:1\nsetstep=press:32\n", NULL);
	n = keep_run(&blank, "quit=5000\nmenu=settings\nsetstep=hsts:hsts.example\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	KT_ASSERT(find_text(got, n, "hsts=0") >= 0);
	(void)ob_del_obj(&blank);
}

/*
 * Downloads: "/dlslow" is seen going, its count moving; 中止 stops it and
 * the server is not read to its end; "/dlfile" is done; the list is the
 * same in the next run, and a row taken off it stays off.
 */
EXPORT void test_blink_dl( void )
{
	T_FSTAT	st;
	TS_UUID	go, ok, blank;
	static char	got[4096];
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18265/dlgo", &go) ) return;
	if ( !make_page("http://127.0.0.1:18265/dlok", &ok) ) return;
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 185) ) KT_SKIP("no network stack");
	srv_stop_slow = FALSE;
	n = keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:3\nsetstep=set:29:1\nsetstep=press:32\n", NULL);
	n = keep_run(&go, "quit=14000\nmenu=settings\nsetstep=sheet:5\nsetstep=wait:4000\nsetstep=dump:" BRSET "\n"
		     "setstep=pick:50:1\nsetstep=press:51\nsetstep=wait:2000\nsetstep=sheet:5\nsetstep=dump:/tmp/BRSET2.TXT\n", NULL);
	srv_stop_slow = TRUE;
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  while going: %s\n", got);
	KT_ASSERT(find_text(got, n, "slow.bin\t受信中") >= 0);
	(void)fs_unlink(BRSET);
	{
		INT fd = fs_open("/tmp/BRSET2.TXT", O_RDONLY);
		n = fd >= 0 ? fs_read(fd, got, sizeof(got) - 1) : 0;
		if ( fd >= 0 ) (void)fs_close(fd);
		if ( n < 0 ) n = 0;
		got[n] = '\0';
	}
	tm_printf((UB *)"  stopped: %s\n", got);
	KT_ASSERT(find_text(got, n, "slow.bin\t中止") >= 0);
	n = keep_run(&ok, "quit=6000\n", NULL);
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:5\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  the next run: %s\n", got);
	KT_ASSERT(find_text(got, n, "done.txt\t完了") >= 0);
	KT_ASSERT(find_text(got, n, "slow.bin\t中止") >= 0);
	/* the newest row, done.txt, off the list */
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:5\nsetstep=pick:50:1\nsetstep=press:52\n", NULL);
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:5\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	KT_ASSERT(find_text(got, n, "done.txt") < 0);
	srv_end();
	(void)ob_del_obj(&go);
	(void)ob_del_obj(&ok);
	(void)ob_del_obj(&blank);
}

/*
 * An attachment of another site: "/dlx" on 127.0.0.1 goes to "/att2" on
 * localhost, which the server answers as an attachment. With renderers the
 * browser starts one of the other site for it and ends it as soon as the
 * answer is a download; what was saved is the browser's to keep, so it is
 * a real object in ブラウザの保存箱 all the same, and done in the list of
 * the next run.
 */
EXPORT void test_blink_dlatt( void )
{
	T_FSTAT	st;
	TS_UUID	dlx, blank;
	static char	got[4096];
	INT	n, before, after;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18294/dlx", &dlx) ) return;
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 214) ) KT_SKIP("no network stack");
	before = saved_links();
	KT_ASSERT(before >= 0);
	n = keep_run(&dlx, "quit=12000\n", NULL);
	after = saved_links();
	tm_printf((UB *)"  asked for /att2 %d times; links in the box %d before, %d after\n", seen_count("/att2"),
		  before, after);
	KT_ASSERT_EQ(seen_count("/att2"), 1);
	KT_ASSERT_EQ(after, before + 1);
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:5\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  the list: %s\n", got);
	KT_ASSERT(find_text(got, n, "att2.txt\t完了") >= 0);
	srv_end();
	(void)ob_del_obj(&dlx);
	(void)ob_del_obj(&blank);
}

/*
 * Answers Blink does not make a document of, with no attachment said, are
 * downloads, as Chrome makes them (a type it does not show; a type that
 * says nothing, or none, sniffed from the bytes, which are not text):
 * "/dm1.zip" (application/zip), "/dm2" (application/octet-stream),
 * "/dm3.bin" (no Content-Type) and "/dm5" (text/plain, its bytes not
 * text). The page shown stays; the message line says the object is in
 * the save box and goes on saying so; the box has a link more, the tray
 * the object's link on top, and the next run's list a done row. Text with
 * no type ("/dm4") is shown, not saved. "/dm6" is bytes that are not text
 * said to be HTML, long for the renderer to make a document of: 中止 is
 * taken while it works, and the page shown stays.
 */
LOCAL CONST char	*dm_name;	/* the name of the real object saved (the file's, without its extension) */
LOCAL BOOL		dm_said, dm_kept, dm_stopped;

LOCAL void dm_check( CONST TS_UUID *page )
{
	char	w[80], m[256];

	(void)page;
	knl_strcpy(w, "「");
	knl_strcat(w, dm_name);
	knl_strcat(w, "」をブラウザの保存箱に入れ");
	dm_said = msg_came(w, 30000);
	tk_dly_tsk(3000);
	m[0] = '\0';
	(void)wm_msg_text(m, sizeof(m));
	dm_kept = find_text(m, (INT)knl_strlen(m), w) >= 0;
	tm_printf((UB *)"  %s: the message line %s, 3 s later: %s\n", dm_name, dm_said ? "said it" : "did not say it", m);
}

LOCAL void dm_stop( CONST TS_UUID *page )
{
	T_OBWPOS	wp;
	INT		i;
	UW		t0;

	/* the window pressed, for the keys to go to it */
	if ( stuck_window(page, &wp) ) {
		hid_ev(HID_EV_MOVE, 0, wp.wleft + 40, wp.wtop + 40, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 40, wp.wtop + 40, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 40, wp.wtop + 40, 0, 0);
	}
	for ( i = 0; i < 300 && seen_count("/dm6") == 0; i++ ) tk_dly_tsk(100);
	tk_dly_tsk(4000);			/* its bytes come; the renderer works on them */
	t0 = lag_now();
	type_key(0x29, 0);			/* Esc */
	dm_stopped = msg_came("読み込みを中止しました", 5000);
	tm_printf((UB *)"  /dm6: 中止 %s in %d ms\n", dm_stopped ? "taken" : "not taken", (INT)( lag_now() - t0 ));
}

/* The name of the set on top of the tray, "" when there is none */
LOCAL void dm_tray_top( char *out, INT max )
{
	T_TRSTS	sts;
	INT	i;

	out[0] = '\0';
	if ( tr_get_sts(&sts) < E_OK || sts.nlevel <= 0 ) return;
	for ( i = 0; i < max - 1 && i < TR_NAME_MAX && sts.set[1].name[i] != '\0'; i++ ) out[i] = (char)sts.set[1].name[i];
	out[i] = '\0';
}

EXPORT void test_blink_dlmime( void )
{
	static CONST struct {
		CONST char	*page, *path, *name, *file;
	} kDl[] = {
		{ "http://127.0.0.1:18312/dmp1", "/dm1.zip", "dm1", "dm1.zip" },
		{ "http://127.0.0.1:18312/dmp2", "/dm2", "dm2", "dm2" },
		{ "http://127.0.0.1:18312/dmp3", "/dm3.bin", "dm3", "dm3.bin" },
		{ "http://127.0.0.1:18312/dmp5", "/dm5", "dm5", "dm5" },
	};
	T_FSTAT	st;
	TS_UUID	pg, blank;
	static char	got[4096];
	char	top[TR_NAME_MAX];
	INT	n, i, before, after;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 232) ) {
		(void)ob_del_obj(&blank);
		KT_SKIP("no network stack");
	}
	(void)tr_clr_tra();
	for ( i = 0; i < (INT)( sizeof(kDl) / sizeof(kDl[0]) ); i++ ) {
		if ( !make_page(kDl[i].page, &pg) ) break;
		before = saved_links();
		dm_name = kDl[i].name;
		dm_said = dm_kept = FALSE;
		n = keep_run(&pg, "quit=40000\n", dm_check);
		after = saved_links();
		dm_tray_top(top, sizeof(top));
		tm_printf((UB *)"  %s: asked %d times; links in the box %d before, %d after; the tray's top \"%s\"\n",
			  kDl[i].path, seen_count(kDl[i].path), before, after, top);
		KT_ASSERT_EQ(seen_count(kDl[i].path), 1);
		KT_ASSERT(dm_said);
		KT_ASSERT(dm_kept);
		KT_ASSERT_EQ(after, before + 1);
		KT_ASSERT(knl_strcmp(top, kDl[i].name) == 0);
		/* the page that went there is the one shown still */
		KT_ASSERT(find_text(brmeta, n, "\"title\": \"dmp") > 0);
		(void)ob_del_obj(&pg);
	}
	/* text with no type: shown */
	if ( make_page("http://127.0.0.1:18312/dmp4", &pg) ) {
		before = saved_links();
		n = keep_run(&pg, "quit=12000\n", NULL);
		after = saved_links();
		tm_printf((UB *)"  /dm4: asked %d times; links in the box %d before, %d after\n", seen_count("/dm4"),
			  before, after);
		KT_ASSERT_EQ(seen_count("/dm4"), 1);
		KT_ASSERT_EQ(after, before);
		KT_ASSERT(find_text(brmeta, n, "\"title\": \"dmp") < 0);
		(void)ob_del_obj(&pg);
	}
	/* a page long to make: 中止 taken while the renderer works on it */
	if ( make_page("http://127.0.0.1:18312/dmp6", &pg) ) {
		TS_UUID	d;

		/* with the desktop up, as a person works: the keys go to the window pressed */
		KT_ASSERT_ER(dt_start(), E_OK);
		for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
		KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
		dm_stopped = FALSE;
		/* the page shown is the one of its renderer ended: the run's own end is not looked at */
		(void)run_browser(&pg, "ready=" BRREADY "\nquit=20000\n", NULL, dm_stop);
		dt_quit();
		wm_update();
		/* the desktop gone before the next test brings its own up */
		for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK; i++ ) tk_dly_tsk(100);
		tk_dly_tsk(1000);
		KT_ASSERT(dm_stopped);
		(void)ob_del_obj(&pg);
	}
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:5\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  the list: %s\n", got);
	for ( i = 0; i < (INT)( sizeof(kDl) / sizeof(kDl[0]) ); i++ ) {
		char	row[40];

		knl_strcpy(row, kDl[i].file);
		knl_strcat(row, "\t完了");
		KT_ASSERT(find_text(got, n, row) >= 0);
	}
	(void)tr_clr_tra();
	srv_end();
	(void)ob_del_obj(&blank);
}

/*
 * A download that comes slowly: "/dsp" counts its seconds in its title
 * and goes to "/dsl.bin", 640000 bytes that are not text, coming in 64 s,
 * longer than a page is waited for (60 s). The answer is a download at
 * its response and is handed over there: the message line says it is
 * being saved at once, the page shown stays and goes on counting (the
 * renderer does not wait for the bytes), the list shows it coming with
 * how much has come, and it is saved whole after more than 60 s, a link
 * more in the box and a done row in the next run's list.
 */
LOCAL BOOL	dsl_begun, dsl_done;
LOCAL INT	dsl_begin_ms, dsl_ms;

LOCAL void dsl_check( CONST TS_UUID *page )
{
	UW	t0;
	INT	i;

	(void)page;
	for ( i = 0; i < 300 && seen_count("/dsl.bin") == 0; i++ ) tk_dly_tsk(100);
	t0 = lag_now();
	dsl_begun = msg_came("「dsl.bin」を保存しています", 10000);
	dsl_begin_ms = (INT)( lag_now() - t0 );
	dsl_done = msg_came("「dsl」をブラウザの保存箱に入れ", 90000);
	dsl_ms = (INT)( lag_now() - t0 );
	tm_printf((UB *)"  /dsl.bin: saving said %s in %d ms, saved %s %d ms after it was asked for\n",
		  dsl_begun ? "" : "not", dsl_begin_ms, dsl_done ? "" : "not", dsl_ms);
}

/* The number after 'w' in 'got', -1 when 'w' is not there */
LOCAL INT num_after( CONST char *got, INT n, CONST char *w )
{
	INT	k = find_text(got, n, w), v = 0;

	if ( k < 0 ) return -1;
	for ( k += (INT)knl_strlen(w); k < n && got[k] >= '0' && got[k] <= '9'; k++ ) v = v * 10 + ( got[k] - '0' );
	return v;
}

EXPORT void test_blink_dlslow( void )
{
	T_FSTAT	st;
	TS_UUID	pg, blank;
	static char	got[4096];
	INT	n, before, after, counted, pct;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18325/dsp", &pg) ) return;
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 245) ) {
		(void)ob_del_obj(&pg);
		(void)ob_del_obj(&blank);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRSET);
	before = saved_links();
	dsl_begun = dsl_done = FALSE;
	dsl_begin_ms = dsl_ms = 0;
	/* the sheet shown again after the wait: the list is not filled again while a step waits */
	n = keep_run(&pg, "quit=95000\nmenu=settings\nsetstep=sheet:5\nsetstep=wait:30000\nsetstep=sheet:5\nsetstep=dump:" BRSET "\n",
		     dsl_check);
	after = saved_links();
	counted = num_after(brmeta, n, "\"title\": \"dsp ");
	tm_printf((UB *)"  asked for /dsl.bin %d times; links in the box %d before, %d after; the page counted %d s\n",
		  seen_count("/dsl.bin"), before, after, counted);
	KT_ASSERT_EQ(seen_count("/dsl.bin"), 1);
	KT_ASSERT(dsl_begun);
	KT_ASSERT(dsl_done);
	KT_ASSERT(dsl_ms > 60000);
	KT_ASSERT_EQ(after, before + 1);
	/* the page shown went on while the bytes came: its renderer did not wait for them */
	KT_ASSERT(counted >= 60);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  the list while it came: %s\n", got);
	pct = num_after(got, n, "dsl.bin\t受信中\t");
	KT_ASSERT(pct > 0 && pct < 100);
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:5\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  the next run's list: %s\n", got);
	KT_ASSERT(find_text(got, n, "dsl.bin\t完了") >= 0);
	(void)tr_clr_tra();
	srv_end();
	(void)ob_del_obj(&pg);
	(void)ob_del_obj(&blank);
}

/*
 * Addresses and cards: entered in the window and there in the next run,
 * the card's number hidden but for its end until the switch is on, and in
 * no record of the shared object in the clear. A form's field taking the
 * focus offers them on the panel: Esc leaves the form empty, Enter fills
 * it.
 */
LOCAL BOOL	af_esc;

LOCAL void af_press( CONST TS_UUID *page )
{
	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
	caret_press(page);
	tk_dly_tsk(2000);
	type_key(af_esc ? 0x29 : 0x28, 0);
	tk_dly_tsk(1500);
}

EXPORT void test_blink_autofill( void )
{
	T_FSTAT	st;
	TS_UUID	aff, cff, blank, u, d;
	static char	got[4096];
	static UB	rec[8192];
	SZ	asz = 0;
	INT	n, i;
	ID	k;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18266/aff", &aff) ) return;
	if ( !make_page("http://127.0.0.1:18266/cff", &cff) ) return;
	if ( !make_page("about:blank", &blank) ) return;
	if ( !srv_start(HTTP_PORT + 186) ) KT_SKIP("no network stack");
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
	n = keep_run(&blank, "quit=8000\n" SET_OPEN "setstep=sheet:6\nsetstep=text:61:Yamada\nsetstep=text:63:100-0001\n"
		     "setstep=text:69:y@example.jp\nsetstep=press:70\nsetstep=sheet:7\nsetstep=text:81:YAMADA\n"
		     "setstep=text:82:4111111111119876\nsetstep=text:83:12\nsetstep=text:84:2031\nsetstep=press:86\n", NULL);
	/* the next run: listed, the number hidden */
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:6\nsetstep=sheet:7\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	tm_printf((UB *)"  listed: %s\n", got);
	KT_ASSERT(find_text(got, n, "60:Yamada") >= 0);
	KT_ASSERT(find_text(got, n, "****9876") >= 0);
	KT_ASSERT(find_text(got, n, "4111111111119876") < 0);
	/* the switch on: the number */
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:7\nsetstep=set:85:1\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	KT_ASSERT(find_text(got, n, "4111111111119876") >= 0);
	(void)fs_unlink(BRSET);
	/* sealed in its record */
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BROWSER_STORAGE, &u), E_OK);
	k = ob_opn_obj(&u, OB_OP_R);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT(ob_rea_rec(k, 12, 0, rec, sizeof(rec), &asz) >= E_OK);
		ob_cls_obj(k);
		tm_printf((UB *)"  record 12: %d bytes\n", (INT)asz);
		KT_ASSERT(asz > 16 && rec[12] == 'B' && rec[13] == 'R' && rec[14] == 'K' && rec[15] == '1');
		KT_ASSERT(find_text((CONST char *)rec, (INT)asz, "4111111111119876") < 0);
		KT_ASSERT(find_text((CONST char *)rec, (INT)asz, "Yamada") < 0);
	}
	/* Esc on the panel: nothing goes in */
	af_esc = TRUE;
	n = keep_run(&aff, "quit=12000\n", af_press);
	tm_printf((UB *)"  refused: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "af n= z= e=") > 0);
	/* chosen: the address */
	af_esc = FALSE;
	n = keep_run(&aff, "quit=12000\n", af_press);
	tm_printf((UB *)"  filled: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "af n=Yamada z=100-0001 e=y@example.jp") > 0);
	/* the card, refused and chosen */
	af_esc = TRUE;
	n = keep_run(&cff, "quit=12000\n", af_press);
	KT_ASSERT(find_text(brmeta, n, "cf c= m= y=") > 0);
	af_esc = FALSE;
	n = keep_run(&cff, "quit=12000\n", af_press);
	tm_printf((UB *)"  the card filled: %d\n", find_text(brmeta, n, "cf c=4111111111119876 m=12 y=2031") > 0);
	KT_ASSERT(find_text(brmeta, n, "cf c=4111111111119876 m=12 y=2031") > 0);
	/* changed and removed */
	n = keep_run(&blank, "quit=7000\n" SET_OPEN "setstep=sheet:7\nsetstep=pick:80:1\nsetstep=press:88\nsetstep=sheet:6\n"
		     "setstep=pick:60:1\nsetstep=text:61:Suzuki\nsetstep=press:71\n", NULL);
	n = keep_run(&blank, "quit=6000\nmenu=settings\nsetstep=sheet:7\nsetstep=sheet:6\nsetstep=dump:" BRSET "\n", NULL);
	n = set_read(got, sizeof(got));
	KT_ASSERT(find_text(got, n, "60:Suzuki") >= 0);
	KT_ASSERT(find_text(got, n, "80:") < 0);
	dt_quit();
	wm_update();
	srv_end();
	knl_memset(got, 0, sizeof(got));
	(void)ob_del_obj(&aff);
	(void)ob_del_obj(&cff);
	(void)ob_del_obj(&blank);
}

#else
EXPORT void test_blink_settings( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_clear( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_users( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_history( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_hist_many( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_hsts( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_dl( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_dlatt( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_dlmime( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_dlslow( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_autofill( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_pw( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_keep( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
