/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_ext.c
 *	Extensions of the browser.
 */

#include "ktest_v8_int.h"

/*
 * The page of test_blink_ext: what extensions made of it shows. Their
 * content scripts write their findings in elements; a blocked image, a
 * redirected fetch and a file the extension gives pages are the page's
 * own to see, and so are what the rules did to documents, WebSockets and
 * headers.
 */
LOCAL CONST char page_ext[] =
	"<!DOCTYPE html><html><head><title>ext</title></head><body><p id=\"cssme\">x</p><script>var pagevar = 1, r = [];"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"function img(u) { var im = new Image(); var p = new Promise(function (ok) { im.onload = function () { ok('loaded'); }; im.onerror = function () { ok('blocked'); }; }); im.src = u; return p; }"
	"function ws(p) { return new Promise(function (ok) { var w; try { w = new WebSocket('ws://' + location.host + p); } catch (e) { ok('throw'); return; }"
	" w.onopen = function () { ok('open'); w.close(); }; w.onerror = function () { ok('failed'); }; setTimeout(function () { ok('none'); }, 8000); }); }"
	"function frame(u) { return new Promise(function (ok) { var f = document.createElement('iframe'); f.src = u;"
	" f.onload = function () { var t = 'empty'; try { var d = f.contentDocument, x = d && d.getElementById('x'); t = x ? x.textContent : 'nodoc'; } catch (e) { t = 'noaccess'; } ok(t); };"
	" document.body.appendChild(f); setTimeout(function () { ok('none'); }, 8000); }); }"
	"async function run() {"
	" r.push('mainchrome=' + (window.chrome && chrome.storage ? 'has' : 'none'));"
	" r.push('ad=' + await img('/ad.png'));"
	" try { r.push('rd=' + await (await fetch('/rd.txt')).text()); } catch (e) { r.push('rd=' + e.name); }"
	" try { var m = await fetch('/moved.txt'); r.push('mv=' + m.redirected + ',' + m.url.split('/').pop() + ',' + await m.text()); } catch (e) { r.push('mv=' + e.name); }"
	" try { var h = await fetch('/hdr'); r.push('hdr=' + await h.text() + ',' + h.headers.get('X-Kt-Resp') + ',' + h.headers.get('X-Drop')); } catch (e) { r.push('hdr=' + e.name); }"
	" try { var h2 = await fetch('/hdr2'); r.push('limhdr=' + await h2.text()); } catch (e) { r.push('limhdr=' + e.name); }"
	" r.push('re=' + await img('/re12.png'));"
	" r.push('dyn=' + await img('/dyn.png'));"
	" r.push('limb=' + await img('/limb.png'));"
	" try { r.push('limr=' + await (await fetch('/limr.txt')).text()); } catch (e) { r.push('limr=' + e.name); }"
	" r.push('wsb=' + await ws('/wsb'));"
	" r.push('wsr=' + await ws('/wsr'));"
	" r.push('fb=' + await frame('/fb.html'));"
	" r.push('fr=' + await frame('/fr.html'));"
	" for (var i = 0; i < 200 && !(document.getElementById('ext') && document.getElementById('lim')); i++) await wait(100);"
	" var d = document.getElementById('ext'), l = document.getElementById('lim');"
	" r.push(d ? d.textContent : 'content=none');"
	" r.push(l ? l.textContent : 'lim=none');"
	" r.push('css=' + getComputedStyle(document.getElementById('cssme')).color.replace(/ /g, ''));"
	" r.push('inj=' + document.documentElement.dataset.inj);"
	" document.title = 'ext ' + r.join(' ') + ' end'; }"
	"run();"
	"</script></body></html>";

#ifdef KT_BROWSER_BLINK
/* A file of test_blink_ext's extensions; 'comp' its bytes as raw deflate, 'text' what they come to */
typedef struct {
	CONST char	*name, *text;
	CONST UB	*comp;
	UW		compn;
} EXT_FILE;

#define EXT_BIG_LEN	840
#define EXT_BIG_LENS	"840"
/* ("deflate-check " 60 times, by zlib) */
LOCAL CONST UB ext_big[] = { 0x4b, 0x49, 0x4d, 0xcb, 0x49, 0x2c, 0x49, 0xd5, 0x4d, 0xce, 0x48, 0x4d, 0xce, 0x56, 0x48, 0x19, 0xe5, 0x8d, 0xf2, 0x46, 0x79, 0x64, 0xf0, 0x00 };

/* The extension of test_blink_ext that may do things, a ZIP with one file really compressed */
LOCAL CONST EXT_FILE ext_files[] = {
	{ "manifest.json",
	  "{\"manifest_version\":3,\"name\":\"__MSG_nm__\",\"version\":\"1.2\",\"default_locale\":\"en\","
	  "\"permissions\":[\"storage\",\"declarativeNetRequest\",\"scripting\",\"alarms\",\"contextMenus\",\"webRequest\",\"tabs\"],"
	  "\"host_permissions\":[\"http://127.0.0.1/*\"],"
	  "\"action\":{\"default_title\":\"ktbutton\"},"
	  "\"content_scripts\":[{\"matches\":[\"http://127.0.0.1/extp\"],\"js\":[\"c.js\"],\"run_at\":\"document_end\"}],"
	  "\"background\":{\"service_worker\":\"/w.js\"},"
	  "\"web_accessible_resources\":[{\"resources\":[\"/pub.txt\",\"big.txt\"],\"matches\":[\"<all_urls>\"]}],"
	  "\"declarative_net_request\":{\"rule_resources\":[{\"id\":\"r\",\"enabled\":true,\"path\":\"/r.json\"},{\"id\":\"off\",\"enabled\":false,\"path\":\"off.json\"}]}}", NULL, 0 },
	{ "_locales/en/messages.json", "{\"nm\":{\"message\":\"english\"},\"hi\":{\"message\":\"en\"},\"only\":{\"message\":\"onlyen\"}}", NULL, 0 },
	{ "_locales/ja/messages.json",
	  "{\"nm\":{\"message\":\"ktext\"},\"hi\":{\"message\":\"hi$WHO$\",\"placeholders\":{\"who\":{\"content\":\"$1\"}}}}", NULL, 0 },
	{ "off.json", "[{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"/never\"}}]", NULL, 0 },
	{ "r.json",
	  "[{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"||127.0.0.1^*ad.png\",\"resourceTypes\":[\"image\"]}},"
	  "{\"id\":2,\"action\":{\"type\":\"redirect\",\"redirect\":{\"extensionPath\":\"/pub.txt\"}},\"condition\":{\"urlFilter\":\"/rd.txt\"}},"
	  "{\"id\":3,\"action\":{\"type\":\"redirect\",\"redirect\":{\"regexSubstitution\":\"/target.txt\"}},\"condition\":{\"regexFilter\":\"/moved\\\\.txt$\"}},"
	  "{\"id\":4,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"/fb.html\",\"resourceTypes\":[\"sub_frame\"]}},"
	  "{\"id\":5,\"action\":{\"type\":\"redirect\",\"redirect\":{\"transform\":{\"path\":\"/frt.html\"}}},\"condition\":{\"urlFilter\":\"/fr.html\",\"resourceTypes\":[\"sub_frame\"]}},"
	  "{\"id\":6,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"/mb.html\",\"resourceTypes\":[\"main_frame\"]}},"
	  "{\"id\":7,\"action\":{\"type\":\"redirect\",\"redirect\":{\"url\":\"http://127.0.0.1:18180/mt.html\"}},\"condition\":{\"urlFilter\":\"/mr.html\",\"resourceTypes\":[\"main_frame\"]}},"
	  "{\"id\":8,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"/wsb\",\"resourceTypes\":[\"websocket\"]}},"
	  "{\"id\":9,\"action\":{\"type\":\"redirect\",\"redirect\":{\"url\":\"ws://127.0.0.1:18180/ws\"}},\"condition\":{\"urlFilter\":\"/wsr\",\"resourceTypes\":[\"websocket\"]}},"
	  "{\"id\":10,\"action\":{\"type\":\"block\"},\"condition\":{\"regexFilter\":\"/re[0-9]+\\\\.png$\",\"resourceTypes\":[\"image\"]}},"
	  "{\"id\":11,\"action\":{\"type\":\"modifyHeaders\",\"requestHeaders\":[{\"header\":\"X-Kt\",\"operation\":\"set\",\"value\":\"hello\"}],"
	  "\"responseHeaders\":[{\"header\":\"X-Kt-Resp\",\"operation\":\"set\",\"value\":\"yes\"},{\"header\":\"X-Drop\",\"operation\":\"remove\"}]},\"condition\":{\"urlFilter\":\"/hdr|\"}}]" , NULL, 0 },
	{ "pub.txt", "pubfile", NULL, 0 },
	{ "big.txt", NULL, ext_big, sizeof(ext_big) },
	{ "pop.html", "<!DOCTYPE html><html><body><script src=\"pop.js\"></script></body></html>", NULL, 0 },
	{ "pop.js",
	  "chrome.runtime.sendMessage({ fromPage: 1 }).then(function (a) { fetch('http://127.0.0.1:18180/popseen' + a.ok); });" },
	{ "w.js",
	  "var seen = [], alarmed = 'none', fromPage = 0;"
	  "function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	  "chrome.webRequest.onBeforeRequest.addListener(function (d) { seen.push(d.type + ':' + new URL(d.url).pathname); }, { urls: ['<all_urls>'] });"
	  "chrome.alarms.onAlarm.addListener(function (a) { alarmed = a.name; });"
	  "chrome.action.onClicked.addListener(function () { fetch('http://127.0.0.1:18180/actclick'); });"
	  "chrome.contextMenus.onClicked.addListener(function (i) { fetch('http://127.0.0.1:18180/menuclick' + i.menuItemId); });"
	  "chrome.contextMenus.create({ id: 'm1', title: 'ktmenu', contexts: ['page'] });"
	  "chrome.declarativeNetRequest.updateDynamicRules({ removeRuleIds: [50], addRules: [{ id: 50, action: { type: 'block' }, condition: { urlFilter: '/dyn.png' } }] });"
	  "async function apis() { var r = [];"
	  " r.push('i18n=' + chrome.i18n.getMessage('hi', ['X']) + ',' + chrome.i18n.getMessage('only'));"
	  " await chrome.alarms.create('al', { when: Date.now() + 300 }); await wait(1000); r.push('alarm=' + alarmed);"
	  " var t = (await chrome.tabs.query({}))[0]; r.push('taburl=' + (t.url || '').split('/').pop());"
	  " var x = await chrome.scripting.executeScript({ target: { tabId: t.id }, func: function (a) { document.documentElement.dataset.inj = '' + a; return a + 1; }, args: [41] }); r.push('exec=' + x[0].result);"
	  " x = await chrome.scripting.executeScript({ target: { tabId: t.id }, func: function () { return Promise.resolve('pr'); } }); r.push('execp=' + x[0].result);"
	  " x = await chrome.scripting.executeScript({ target: { tabId: t.id }, world: 'MAIN', func: function () { return typeof pagevar; } }); r.push('execm=' + x[0].result);"
	  " await chrome.scripting.insertCSS({ target: { tabId: t.id }, css: '#cssme { color: rgb(1, 2, 3) }' });"
	  " var s = await chrome.tabs.sendMessage(t.id, { q: 1 }); r.push('tabmsg=' + s.a);"
	  " try { chrome.webRequest.onCompleted.addListener(function () {}, { urls: ['<all_urls>'] }, ['blocking']); r.push('blocking=taken'); } catch (e) { r.push('blocking=refused'); }"
	  " await wait(300); r.push('web=' + (seen.indexOf('xmlhttprequest:/webseen') >= 0));"
	  " r.push('dynlist=' + (await chrome.declarativeNetRequest.getDynamicRules()).length);"
	  " try { await chrome.declarativeNetRequest.updateDynamicRules({ addRules: [{ id: 99, action: { type: 'nosuch' }, condition: {} }] }); r.push('badrule=taken'); } catch (e) { r.push('badrule=refused'); }"
	  " await chrome.declarativeNetRequest.updateEnabledRulesets({ enableRulesetIds: ['off'], disableRulesetIds: [] });"
	  " r.push('sets=' + (await chrome.declarativeNetRequest.getEnabledRulesets()).length);"
	  " await chrome.declarativeNetRequest.updateEnabledRulesets({ disableRulesetIds: ['off'] });"
	  " await chrome.action.setBadgeText({ text: '3' }); r.push('badge=' + await chrome.action.getBadgeText({}));"
	  " r.push('cors=' + await fetch('http://127.0.0.1:18180/nocors').then(function (a) { return a.text(); }, function (e) { return e.name; }));"
	  " await chrome.tabs.create({ url: 'http://127.0.0.1:18180/tabc' });"
	  " await chrome.tabs.create({ url: 'pop.html' });"
	  " return r.join(' '); }"
	  "chrome.runtime.onMessage.addListener(function (m, s, send) {"
	  " if (m.apis) { apis().then(function (t) { send({ t: t }); }, function (e) { send({ t: 'apis=' + e.message.replace(/ /g, '_') }); }); return true; }"
	  " if (m.fromPage) { fromPage = 1; send({ ok: 1 }); return; }"
	  " chrome.tabs.query({}).then(function (t) { send({ pong: m.ping + 1, tab: t.length, seen: s.tab ? s.tab.id : 0 }); }); return true; });"
	  "chrome.runtime.onInstalled.addListener(function () { chrome.storage.local.set({ inst: 7 }); });" },
	{ "c.js",
	  "chrome.runtime.onMessage.addListener(function (m, s, send) { if (m.q) send({ a: 'fromtab' }); });"
	  "(async function () { var r = []; r.push('iso=' + typeof pagevar);"
	  " r.push('old=' + (await chrome.storage.local.get('a')).a);"
	  " await chrome.storage.local.set({ a: 5 }); r.push('st=' + (await chrome.storage.local.get('a')).a);"
	  " try { var p = await chrome.runtime.sendMessage({ ping: 1 }); r.push('bg=' + p.pong + ',' + p.tab + ',' + p.seen); } catch (e) { r.push('bg=' + e.message.replace(/ /g, '_')); }"
	  " r.push('inst=' + (await chrome.storage.local.get('inst')).inst);"
	  " r.push('mf=' + chrome.runtime.getManifest().name);"
	  " r.push('ctabs=' + typeof chrome.tabs + ',' + typeof chrome.alarms);"
	  " try { var b = await fetch(chrome.runtime.getURL('big.txt')); var bt = await b.text(); r.push('big=' + bt.length + ',' + bt.substring(0, 7)); } catch (e) { r.push('big=' + e.name); }"
	  " fetch('/webseen');"
	  " try { var a = await chrome.runtime.sendMessage({ apis: 1 }); r.push(a.t); } catch (e) { r.push('apis=' + e.message.replace(/ /g, '_')); }"
	  " var d = document.createElement('div'); d.id = 'ext'; d.textContent = r.join(' ');"
	  " document.documentElement.appendChild(d); })();" },
};

/*
 * The extension that declares little, a CRX. A block needs only its
 * permission; a redirect and modifyHeaders need the host, which it does not
 * have; the names it did not declare are not there, and asked for all the
 * same they are refused.
 */
LOCAL CONST EXT_FILE lim_files[] = {
	{ "manifest.json",
	  "{\"manifest_version\":3,\"name\":\"ktlim\",\"version\":\"0.9\","
	  "\"permissions\":[\"declarativeNetRequest\",\"scripting\",\"nosuchthing\"],"
	  "\"content_scripts\":[{\"matches\":[\"http://127.0.0.1/extp\"],\"js\":[\"c.js\"]}],"
	  "\"background\":{\"service_worker\":\"w.js\",\"type\":\"module\"},"
	  "\"declarative_net_request\":{\"rule_resources\":[{\"id\":\"l\",\"enabled\":true,\"path\":\"l.json\"}]}}", NULL, 0 },
	{ "l.json",
	  "[{\"id\":1,\"action\":{\"type\":\"block\"},\"condition\":{\"urlFilter\":\"/limb.png\"}},"
	  "{\"id\":2,\"action\":{\"type\":\"redirect\",\"redirect\":{\"url\":\"http://127.0.0.1:18180/target.txt\"}},\"condition\":{\"urlFilter\":\"/limr.txt\"}},"
	  "{\"id\":3,\"action\":{\"type\":\"modifyHeaders\",\"requestHeaders\":[{\"header\":\"X-Kt\",\"operation\":\"set\",\"value\":\"lim\"}]},\"condition\":{\"urlFilter\":\"/hdr2\"}}]", NULL, 0 },
	{ "m.js", "export const part = 'mod';", NULL, 0 },
	{ "w.js",
	  "import { part } from './m.js';"
	  "chrome.runtime.onMessage.addListener(function (m, s, send) { (async function () { var r = [];"
	  " r.push('limmod=' + part);"
	  " r.push('limapi=' + typeof chrome.alarms + ',' + typeof chrome.contextMenus + ',' + typeof chrome.webRequest + ',' + typeof chrome.storage);"
	  " var t = (await chrome.tabs.query({}))[0]; r.push('limurl=' + typeof t.url);"
	  " try { await chrome.scripting.executeScript({ target: { tabId: t.id }, func: function () {} }); r.push('limexec=ran'); } catch (e) { r.push('limexec=refused'); }"
	  " var o = await (await fetch('/__brext/alarms.getAll', { method: 'POST' })).text(); r.push('limnative=' + (o.indexOf('__err') >= 0 ? 'refused' : 'ran'));"
	  " r.push('limcors=' + await fetch('http://127.0.0.1:18180/nocors').then(function (a) { return a.text(); }, function (e) { return e.name; }));"
	  " send({ t: r.join(' ') }); })(); return true; });" },
	{ "c.js",
	  "fetch('/limonce');"
	  "(async function () { var r = ['limstore=' + typeof chrome.storage];"
	  " try { var a = await chrome.runtime.sendMessage({ go: 1 }); r.push(a.t); } catch (e) { r.push('limbg=' + e.message.replace(/ /g, '_')); }"
	  " var d = document.createElement('div'); d.id = 'lim'; d.textContent = r.join(' ');"
	  " document.documentElement.appendChild(d); })();" },
};
#endif

/* "/hdr" and "/hdr2": what came of the rule's header, and one for it to take away */
LOCAL void srv_hdr( CONST SRV_REQ *r )
{
	BOOL	hello = find_text(r->req, r->n, "X-Kt: hello") >= 0, lim = find_text(r->req, r->n, "X-Kt: lim") >= 0;

	srv_put(r->s, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nX-Drop: 1\r\nAccess-Control-Expose-Headers: *\r\nContent-Length: 5\r\nConnection: close\r\n\r\n");
	srv_put(r->s, hello ? "hello" : lim ? "lim  " : "none ");
}

#define EXT_FRAME	"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 21\r\nConnection: close\r\n\r\n" \
			"<p id=\"x\">frt</p>\n\n\n\n"
#define EXT_MAIN	"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 18\r\nConnection: close\r\n\r\n" \
			"<title>mt</title>\n"

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_ext[] = {
	SRV_PAGE("/extp", page_ext),
	/* where a rule's redirect leads, and what no rule changes */
	SRV_SAYS("/target.txt", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 3\r\nConnection: close\r\n\r\ntgt"),
	SRV_SAYS("/limr.txt", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 3\r\nConnection: close\r\n\r\nlim"),
	SRV_SAYS("/nocors", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 4\r\nConnection: close\r\n\r\nopen"),
	SRV_CALL("/hdr", srv_hdr),
	SRV_CALL("/hdr2", srv_hdr),
	SRV_SAYS("/frt.html", SRV_SAME, EXT_FRAME),
	SRV_SAYS("/fb.html", SRV_SAME, EXT_FRAME),
	SRV_SAYS("/fr.html", SRV_SAME, EXT_FRAME),
	SRV_SAYS("/mt.html", SRV_SAME, EXT_MAIN),
	SRV_SAYS("/mr.html", SRV_SAME, EXT_MAIN),
	SRV_SAYS("/mb.html", SRV_SAME, EXT_MAIN),
	/* test_blink_ubol: what a list of advertisements' hosts names, which nothing here could answer */
	SRV_TEXT("/ubt", "text/html", "<!DOCTYPE html><html><head><title>ubt</title></head><body><p>ubt</p>"
		 "<script src=\"http://doubleclick.net/x.js\"></script><img src=\"http://googlesyndication.com/a.png\">"
		 "<script src=\"http://google-analytics.com/analytics.js\"></script></body></html>"),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

/* A little-endian number into a ZIP being made */
LOCAL UB *zip_le( UB *p, UW v, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		*p++ = (UB)( v >> ( 8 * i ) );
	}
	return p;
}

/*
 * An extension's files as a ZIP, as the file conversion takes one in: stored
 * but for what comes compressed; with 'crx' a CRX's header in front (version
 * 3, whose ZIP's offsets count from the ZIP's start). Its bytes go in record 1
 * of an object of its own.
 */
LOCAL BOOL make_ext_of( CONST EXT_FILE *files, INT n, BOOL crx, CONST char *name, TS_UUID *u )
{
	static UB	raw[32768];
	static UW	off[16];
	UB		*zip = raw + ( crx ? 32 : 0 );
	UB		*p = zip, *cd;
	INT		i, recno = -1;
	ID		k;
	SZ		asz = 0;
	BOOL		ok;
	char		para[32];

	for ( i = 0; i < n; i++ ) {
		UW	nl = (UW)knl_strlen(files[i].name);
		UW	usz = files[i].comp != NULL ? (UW)EXT_BIG_LEN : (UW)knl_strlen(files[i].text);
		UW	csz = files[i].comp != NULL ? files[i].compn : usz;

		off[i] = (UW)( p - zip );
		p = zip_le(p, 0x04034b50, 4);
		p = zip_le(p, 20, 2);  p = zip_le(p, 0, 2);  p = zip_le(p, files[i].comp != NULL ? 8 : 0, 2);
		p = zip_le(p, 0, 4);  p = zip_le(p, 0, 4);
		p = zip_le(p, csz, 4);  p = zip_le(p, usz, 4);
		p = zip_le(p, nl, 2);  p = zip_le(p, 0, 2);
		knl_memcpy(p, files[i].name, nl);  p += nl;
		knl_memcpy(p, files[i].comp != NULL ? (CONST void *)files[i].comp : (CONST void *)files[i].text, csz);  p += csz;
	}
	cd = p;
	for ( i = 0; i < n; i++ ) {
		UW	nl = (UW)knl_strlen(files[i].name);
		UW	usz = files[i].comp != NULL ? (UW)EXT_BIG_LEN : (UW)knl_strlen(files[i].text);
		UW	csz = files[i].comp != NULL ? files[i].compn : usz;

		p = zip_le(p, 0x02014b50, 4);
		p = zip_le(p, 20, 2);  p = zip_le(p, 20, 2);  p = zip_le(p, 0, 2);  p = zip_le(p, files[i].comp != NULL ? 8 : 0, 2);
		p = zip_le(p, 0, 4);  p = zip_le(p, 0, 4);
		p = zip_le(p, csz, 4);  p = zip_le(p, usz, 4);
		p = zip_le(p, nl, 2);  p = zip_le(p, 0, 2);  p = zip_le(p, 0, 2);
		p = zip_le(p, 0, 2);  p = zip_le(p, 0, 2);  p = zip_le(p, 0, 4);
		p = zip_le(p, off[i], 4);
		knl_memcpy(p, files[i].name, nl);  p += nl;
	}
	{
		UW	cds = (UW)( p - cd ), cdo = (UW)( cd - zip );

		p = zip_le(p, 0x06054b50, 4);
		p = zip_le(p, 0, 2);  p = zip_le(p, 0, 2);
		p = zip_le(p, (UW)n, 2);  p = zip_le(p, (UW)n, 2);
		p = zip_le(p, cds, 4);  p = zip_le(p, cdo, 4);
		p = zip_le(p, 0, 2);
	}
	if ( crx ) {
		UB *h = raw;

		knl_memset(raw, 0, 32);
		knl_memcpy(h, "Cr24", 4);
		h = zip_le(h + 4, 3, 4);
		(void)zip_le(h, 20, 4);		/* a header of 20 bytes, whose signatures are not read */
	}
	tm_sprintf((UB *)para, (UB *)"<p>%s</p>", name);
	if ( !make_page_text(para, u) ) return FALSE;
	k = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( k <= 0 ) return FALSE;
	ok = ob_apd_rec(k, OB_RT_SYSDATA, 0, &recno) >= E_OK && recno == 1
	  && ob_wri_rec(k, 1, 0, raw, (SZ)( p - raw ), &asz) >= E_OK;
	ob_cls_obj(k);
	return ok;
}

LOCAL BOOL make_ext( TS_UUID *u )
{
	return make_ext_of(ext_files, sizeof(ext_files) / sizeof(ext_files[0]), FALSE, "ktext", u);
}

/* The panel of what an extension declares, over the browser's window */
#define EXT_PN_W	520
#define EXT_PN_H	372

LOCAL BOOL ext_panel_ok;	/* the press this run's panel is answered with */

LOCAL void ext_panel_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(6000);
	if ( kt_screen() ) (void)kt_shot("/boot/BEXTP.PPM");
	panel_corner(&wp, EXT_PN_W, EXT_PN_H, &x, &y);
	share_press(x + ( ext_panel_ok ? 464 : 368 ), y + 349);
	if ( ext_panel_ok ) {
		tk_dly_tsk(6000);
		if ( kt_screen() ) (void)kt_shot("/boot/BEXTS.PPM");
	}
}

/*
 * Extensions (BROWSER_BLINK=1, design 14.12), from their objects. One may do
 * what it declared: its content script in its isolated world, chrome.storage,
 * a message to the background worker and its answer, onInstalled; its rules
 * on images, fetches, frames, the window's own documents and WebSockets, with
 * real redirects and headers changed both ways, a regexFilter and a dynamic
 * rule; chrome.scripting, alarms, i18n, webRequest that only watches, action,
 * contextMenus, tabs.sendMessage, tabs.create and a page of its own. The other,
 * a CRX with a module worker, declares little and is refused the rest. A
 * second start has them from the list's links, with what they stored. The
 * panel of what is declared, its 〈取消〉 and its 〈読み込む〉; on 〈設定〉's
 * sheet one is made not to work and one removed.
 */

/*
 * The processes there are now, by number, for a test that opens browsers
 * of their own (tabs.create, a link to _blank): those it opened are closed
 * at its end, every process of theirs ends -- their renderers, the one
 * kept ready among them -- and the memory comes back, so that the tests
 * after it start on the machine as it was
 */
#define PRC_SEEN_MAX	256
#define PRC_PID_MAX	4096

LOCAL INT prc_seen( ID *pids, INT max )
{
	T_RPRC	rp;
	ID	pid;
	INT	n = 0;

	for ( pid = 1; pid < PRC_PID_MAX && n < max; pid++ ) {
		if ( ts_ref_prc(pid, &rp) >= E_OK ) pids[n++] = pid;
	}
	return n;
}

LOCAL BOOL prc_in( CONST ID *pids, INT n, ID pid )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( pids[i] == pid ) return TRUE;
	}
	return FALSE;
}

/*
 * Whether process pid runs the browser's program: a browser (one the
 * desktop started for tabs.create, or one a page opened apart) or a
 * renderer of one
 */
LOCAL BOOL browser_prc( ID pid )
{
	TS_UUID	u, prog, br;

	if ( knl_prc_uuid(pid, &u, &prog) < E_OK || ts_str_to_uuid(SYSDEF_PROG_BROWSER, &br) < E_OK ) return FALSE;
	return (BOOL)( ts_uuid_cmp(&prog, &br) == 0 );
}

/*
 * The windows of the browsers' processes that were not there in 'was'
 * closed, as a person closes them, and up to 'ms' for every such
 * process to end: how many were left. The desktop's own (the document
 * and the box it opens) are not touched
 */
LOCAL INT close_opened( CONST ID *was, INT nwas, INT ms )
{
	static ID	now[PRC_SEEN_MAX], ours[PRC_SEEN_MAX];
	static INT	wl[256];
	INT		nw, i, k, n, nours = 0, left = 0, asked = 0;
	T_RPRC		rp;

	/* which they are, taken while they all live (a renderer is known by the browser that made it) */
	n = prc_seen(now, PRC_SEEN_MAX);
	for ( i = 0; i < n; i++ ) {
		if ( prc_in(was, nwas, now[i]) ) continue;
		if ( browser_prc(now[i]) ) {
			ours[nours++] = now[i];
		} else if ( ts_ref_prc(now[i], &rp) >= E_OK ) {
			/* not the browsers', nor there before: said, so that what holds the memory is known */
			tm_printf((UB *)"  another process since the start: pid %d (made by %d, %d tasks, %ld KB)\n", now[i],
				  rp.ppid, rp.ntsk, (long)( rp.memsz >> 10 ));
		}
	}
	nw = wm_list(wl, 256);
	if ( nw > 256 ) nw = 256;
	for ( i = 0; i < nw; i++ ) {
		ID m = wm_obj_maker(wl[i]);
		if ( m > 0 && prc_in(ours, nours, m) && wm_obj_close_window(wl[i]) >= E_OK ) asked++;
	}
	tm_printf((UB *)"  processes the browsers it opened run: %d; their windows asked to close: %d\n", nours, asked);
	for ( ; ms >= 0; ms -= 500 ) {
		left = 0;
		/* one that ended and that nobody collects (its browser gone first: init's) is kept a while as PS_ZOMBIE, with nothing */
		for ( i = 0; i < nours; i++ ) {
			if ( ts_ref_prc(ours[i], &rp) >= E_OK && rp.state != PS_ZOMBIE ) left++;
		}
		if ( left == 0 ) break;
		tk_dly_tsk(500);
	}
	if ( left > 0 ) {
		nw = wm_list(wl, 256);
		if ( nw > 256 ) nw = 256;
		for ( i = 0; i < nours; i++ ) {
			INT	nwin = 0;

			if ( ts_ref_prc(ours[i], &rp) < E_OK || rp.state == PS_ZOMBIE ) continue;
			for ( k = 0; k < nw; k++ ) {
				if ( wm_obj_maker(wl[k]) == ours[i] ) nwin++;
			}
			tm_printf((UB *)"  still there: pid %d (made by %d, state %x, %d tasks, %ld KB, %d windows shown)\n",
				  ours[i], rp.ppid, rp.state, rp.ntsk, (long)( rp.memsz >> 10 ), nwin);
		}
	}
	return left;
}

EXPORT void test_blink_ext( void )
{
	static char	line[320], tad0[4096], got[1024];
	T_FSTAT		st;
	TS_UUID		page, ext, lim, list, mr, mb, plain;
	char		us[TS_UUID_STRLEN + 1], ls[TS_UUID_STRLEN + 1];
	SZ		tadn = 0;
	ID		k;
	INT		n;
	static ID	was[PRC_SEEN_MAX];
	INT		nwas;
	UD		free0, free1;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BROWSER_EXT, &list), E_OK);
	k = ob_opn_obj(&list, OB_OP_R);
	KT_ASSERT(k > 0);
	if ( k <= 0 ) return;
	(void)ob_rea_rec(k, 0, 0, tad0, sizeof(tad0), &tadn);
	ob_cls_obj(k);
	if ( !make_ext(&ext) || !make_ext_of(lim_files, sizeof(lim_files) / sizeof(lim_files[0]), TRUE, "ktlim", &lim)
	     || !make_page("http://127.0.0.1:18180/extp", &page) || !make_page("http://127.0.0.1:18180/mr.html", &mr)
	     || !make_page("http://127.0.0.1:18180/mb.html", &mb) || !make_page("http://127.0.0.1:18180/frt.html", &plain) ) {
		KT_ASSERT(FALSE);
		return;
	}
	if ( !srv_start(HTTP_PORT + 100) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	ts_uuid_text(&ext, us);
	ts_uuid_text(&lim, ls);
	if ( desk_up() ) {
		/* the processes and the memory with the desktop up, before any browser */
		nwas = prc_seen(was, PRC_SEEN_MAX);
		free0 = knl_pf_free_count(-1);
		/* the panel says what the CRX declares: 〈取消〉 leaves it out, 〈読み込む〉 brings it in */
		ext_panel_ok = FALSE;
		tm_sprintf((UB *)line, (UB *)"ready=" BRREADY "\nquit=25000\nlater=extask %s\nlater=settings\nsetstep=sheet:8\nsetstep=dump:/tmp/BRSET.TXT\n", ls);
		KT_ASSERT_EQ(run_browser(&plain, line, NULL, ext_panel_check), 0);
		n = set_read(got, sizeof(got));
		KT_ASSERT(find_text(got, n, "ktlim") < 0);
		ext_panel_ok = TRUE;
		KT_ASSERT_EQ(run_browser(&plain, line, NULL, ext_panel_check), 0);
		n = set_read(got, sizeof(got));
		KT_ASSERT(find_text(got, n, "ktlim") >= 0);
		KT_ASSERT(find_text(got, n, "0.9") >= 0);

		srv_seen = 0;
		tm_sprintf((UB *)line, (UB *)"ready=" BRREADY "\nquit=90000\nextadd=%s\n", us);
		KT_ASSERT_EQ(run_browser(&page, line, NULL, NULL), 0);
		n = read_title();
		tm_printf((UB *)"  %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "mainchrome=none") > 0);
		KT_ASSERT(find_text(brmeta, n, "ad=blocked") > 0);
		KT_ASSERT(find_text(brmeta, n, "rd=pubfile") > 0);
		/* redirects are redirects to whoever asked; the rules' headers both ways */
		KT_ASSERT(find_text(brmeta, n, "mv=true,target.txt,tgt") > 0);
		KT_ASSERT(find_text(brmeta, n, "hdr=hello,yes,null") > 0);
		KT_ASSERT(find_text(brmeta, n, "re=blocked") > 0);
		KT_ASSERT(find_text(brmeta, n, "dyn=blocked") > 0);
		KT_ASSERT(find_text(brmeta, n, "wsb=failed") > 0);
		KT_ASSERT(find_text(brmeta, n, "wsr=open") > 0);
		KT_ASSERT(find_text(brmeta, n, "fr=frt") > 0);
		KT_ASSERT(find_text(brmeta, n, "fb=frt") < 0);
		KT_ASSERT(!asked_for("/ad.png", 100));
		KT_ASSERT(!asked_for("/moved.txt", 100));
		KT_ASSERT(!asked_for("/re12.png", 100));
		KT_ASSERT(!asked_for("/dyn.png", 100));
		KT_ASSERT(!asked_for("/fb.html", 100));
		KT_ASSERT(!asked_for("/fr.html", 100));
		KT_ASSERT(!asked_for("/wsb", 100));
		/* a block needs no host; a redirect and modifyHeaders do, and it has none */
		KT_ASSERT(find_text(brmeta, n, "limb=blocked") > 0);
		KT_ASSERT(!asked_for("/limb.png", 100));
		KT_ASSERT(find_text(brmeta, n, "limr=tgt") < 0);
		KT_ASSERT(find_text(brmeta, n, "limhdr=none") > 0);
		/* what may do it */
		KT_ASSERT(find_text(brmeta, n, "iso=undefined") > 0);
		KT_ASSERT(find_text(brmeta, n, "old=undefined") > 0);
		KT_ASSERT(find_text(brmeta, n, "st=5") > 0);
		KT_ASSERT(find_text(brmeta, n, "bg=2,1,1") > 0);
		KT_ASSERT(find_text(brmeta, n, "inst=7") > 0);
		KT_ASSERT(find_text(brmeta, n, "mf=ktext") > 0);
		KT_ASSERT(find_text(brmeta, n, "ctabs=undefined,undefined") > 0);
		KT_ASSERT(find_text(brmeta, n, "big=" EXT_BIG_LENS ",deflate") > 0);
		KT_ASSERT(find_text(brmeta, n, "i18n=hiX,onlyen") > 0);
		KT_ASSERT(find_text(brmeta, n, "alarm=al") > 0);
		KT_ASSERT(find_text(brmeta, n, "taburl=extp") > 0);
		KT_ASSERT(find_text(brmeta, n, "exec=42") > 0);
		KT_ASSERT(find_text(brmeta, n, "execp=pr") > 0);
		KT_ASSERT(find_text(brmeta, n, "execm=number") > 0);
		KT_ASSERT(find_text(brmeta, n, "tabmsg=fromtab") > 0);
		KT_ASSERT(find_text(brmeta, n, "blocking=refused") > 0);
		KT_ASSERT(find_text(brmeta, n, "web=true") > 0);
		KT_ASSERT(find_text(brmeta, n, "dynlist=1") > 0);
		KT_ASSERT(find_text(brmeta, n, "badrule=refused") > 0);
		KT_ASSERT(find_text(brmeta, n, "sets=2") > 0);
		KT_ASSERT(find_text(brmeta, n, "badge=3") > 0);
		KT_ASSERT(find_text(brmeta, n, "cors=open") > 0);
		KT_ASSERT(find_text(brmeta, n, "css=rgb(1,2,3)") > 0);
		KT_ASSERT(find_text(brmeta, n, "inj=41") > 0);
		KT_ASSERT(asked_for("/tabc", 15000));
		KT_ASSERT(asked_for("/popseen1", 15000));
		/* what declares little */
		KT_ASSERT(find_text(brmeta, n, "limstore=undefined") > 0);
		KT_ASSERT(find_text(brmeta, n, "limmod=mod") > 0);
		KT_ASSERT(find_text(brmeta, n, "limapi=undefined,undefined,undefined,undefined") > 0);
		KT_ASSERT(find_text(brmeta, n, "limurl=undefined") > 0);
		KT_ASSERT(find_text(brmeta, n, "limexec=refused") > 0);
		KT_ASSERT(find_text(brmeta, n, "limnative=refused") > 0);
		KT_ASSERT(find_text(brmeta, n, "limcors=TypeError") > 0);
		{
			INT i, once = 0;

			/* a script of the moment the engine says more than once */
			for ( i = 0; i < srv_seen && i < SEEN_MAX; i++ ) {
				if ( knl_strcmp(srv_path[i], "/limonce") == 0 ) once++;
			}
			KT_ASSERT_EQ(once, 1);
		}

		/* again, from the list's links alone */
		srv_seen = 0;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=90000\n", NULL, NULL), 0);
		n = read_title();
		tm_printf((UB *)"  %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "old=5") > 0);
		KT_ASSERT(find_text(brmeta, n, "ad=blocked") > 0);
		KT_ASSERT(find_text(brmeta, n, "dyn=blocked") > 0);
		KT_ASSERT(!asked_for("/ad.png", 100));

		/* the window's own documents */
		srv_seen = 0;
		KT_ASSERT_EQ(run_browser(&mr, "ready=" BRREADY "\nquit=25000\n", NULL, NULL), 0);
		n = read_title();
		tm_printf((UB *)"  %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "mt") >= 0);
		KT_ASSERT(!asked_for("/mr.html", 100));
		/* a page that fails is what a run says in its answer */
		KT_ASSERT_EQ(run_browser(&mb, "ready=" BRREADY "\nquit=25000\n", NULL, NULL), 4);
		KT_ASSERT(!asked_for("/mb.html", 100));

		/* the button and what it added to the menu, chosen as a person does */
		srv_seen = 0;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=30000\nmenu=ext.action:0\nmenu=ext.ctx:0\n", NULL, NULL), 0);
		KT_ASSERT(asked_for("/actclick", 15000));
		KT_ASSERT(asked_for("/menuclickm1", 15000));

		/* on 〈設定〉's sheet, as it looks, and made not to work there: the next run's image reaches the server */
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=40000\nmenu=settings\nsetstep=sheet:8\n"
					 "setstep=pick:90:2\nsetstep=press:92\nsetstep=dump:/tmp/BRSET.TXT\n", NULL, NULL), 0);
		n = set_read(got, sizeof(got));
		KT_ASSERT(find_text(got, n, "ktext") >= 0);
		KT_ASSERT(find_text(got, n, "無効") >= 0);
		srv_seen = 0;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=30000\n", NULL, NULL), 0);
		n = read_title();
		tm_printf((UB *)"  %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "content=none") > 0);
		KT_ASSERT(asked_for("/ad.png", 100));

		/* 〈削除〉, its question answered: gone from the sheet and from the next start */
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=40000\nmenu=settings\nsetstep=sheet:8\nsetstep=answer:102\n"
					 "setstep=pick:90:1\nsetstep=press:93\nsetstep=dump:/tmp/BRSET.TXT\n", NULL, NULL), 0);
		n = set_read(got, sizeof(got));
		KT_ASSERT(find_text(got, n, "ktlim") < 0);
		KT_ASSERT(find_text(got, n, "ktext") >= 0);
		/* the browsers the extension opened (tabs.create) closed: all of their processes end */
		if ( !boot_word("ktextkeep") ) {
			KT_ASSERT_EQ(close_opened(was, nwas, 30000), 0);
			free1 = knl_pf_free_count(-1);
			tm_printf((UB *)"  free memory %ld MB at the start, %ld MB once they have ended\n",
				  (long)( free0 >> 8 ), (long)( free1 >> 8 ));
			KT_ASSERT(free1 + ( 48 << 8 ) >= free0);	/* back, but for what the stores and caches keep (48 MB) */
		}
		desk_down();
	}
	srv_end();
	/* the list as it was, so that the tests after this one have no extension */
	k = ob_opn_obj(&list, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_WEXCL);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_rpl_rec(k, 0, tad0, tadn), E_OK);
		KT_ASSERT_ER(ob_rpl_rec(k, 1, NULL, 0), E_OK);
		ob_cls_obj(k);
	}
	(void)ob_unl_obj(&ext);
	KT_ASSERT_ER(ob_del_obj(&ext), E_OK);
	(void)ob_del_obj(&lim);
	KT_ASSERT_ER(ob_del_obj(&mr), E_OK);
	KT_ASSERT_ER(ob_del_obj(&mb), E_OK);
	KT_ASSERT_ER(ob_del_obj(&plain), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A real extension, when the development machine was given one for the test
 * disk (make EXT_TEST=<a ZIP>): it comes in, its rules are read and its worker
 * runs, and what it does on a page and in its button's page is left in the
 * console to be read. Nothing here knows which extension it is.
 */
LOCAL void ubol_look( CONST TS_UUID *page )
{
	(void)page;
	tk_dly_tsk(45000);
	if ( kt_screen() ) (void)kt_shot("/boot/BUBOL.PPM");
}

EXPORT void test_blink_ubol( void )
{
	static char	line[160], tad0[4096];
	T_FSTAT		st;
	TS_UUID		page, ext, list;
	char		us[TS_UUID_STRLEN + 1];
	SZ		tadn = 0, asz = 0;
	ID		k;
	INT		fd = -1, recno = -1;
	UB		*buf;
	SZ		n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/extest.zip", &st) < EX_OK ) {
		KT_SKIP("no extension given (make EXT_TEST=<a ZIP>)");
	}
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BROWSER_EXT, &list), E_OK);
	k = ob_opn_obj(&list, OB_OP_R);
	if ( k <= 0 ) return;
	(void)ob_rea_rec(k, 0, 0, tad0, sizeof(tad0), &tadn);
	ob_cls_obj(k);
	buf = (UB *)Kmalloc(st.size);
	fd = fs_open("/boot/extest.zip", O_RDONLY);
	KT_ASSERT(buf != NULL && fd >= 0);
	if ( buf == NULL || fd < 0 ) return;
	n = fs_read(fd, buf, st.size);
	(void)fs_close(fd);
	KT_ASSERT(n == (SZ)st.size);
	if ( !make_page_text("<p>extest</p>", &ext) || !make_page("http://127.0.0.1:18180/ubt", &page) ) {
		KT_ASSERT(FALSE);
		return;
	}
	k = ob_opn_obj(&ext, OB_OP_R | OB_OP_W);
	KT_ASSERT(k > 0 && ob_apd_rec(k, OB_RT_SYSDATA, 0, &recno) >= E_OK && recno == 1
		  && ob_wri_rec(k, 1, 0, buf, n, &asz) >= E_OK);
	if ( k > 0 ) ob_cls_obj(k);
	Kfree(buf);
	if ( !srv_start(HTTP_PORT + 100) ) {
		KT_SKIP("no network stack");
	}
	ts_uuid_text(&ext, us);
	if ( desk_up() ) {
		tm_sprintf((UB *)line, (UB *)"ready=" BRREADY "\nquit=70000\nextadd=%s\n", us);
		KT_ASSERT_EQ(run_browser(&page, line, NULL, NULL), 0);
		/* its button: its page in a window of this browser, seen on the screen */
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=60000\nlater=ext.action:0\n", NULL, ubol_look), 0);
		desk_down();
	}
	srv_end();
	k = ob_opn_obj(&list, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_WEXCL);
	if ( k > 0 ) {
		(void)ob_rpl_rec(k, 0, tad0, tadn);
		(void)ob_rpl_rec(k, 1, NULL, 0);
		ob_cls_obj(k);
	}
	(void)ob_unl_obj(&ext);
	(void)ob_del_obj(&ext);
	(void)ob_del_obj(&page);
}

#else
EXPORT void test_blink_ext( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_ubol( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
