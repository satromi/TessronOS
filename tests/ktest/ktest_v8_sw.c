/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_sw.c
 *	Service workers, notifications, push messages and background sync.
 */

#include "ktest_v8_int.h"

/*
 * The pages of test_blink_sw: "/swr" registers "/swr.js", which skips
 * waiting and claims the page when it activates; the page then fetches
 * "/swr-data" (the worker answers it), sends the worker a message (it
 * answers "pong"), and goes to "/swr-page" with what it saw, which the
 * worker answers too. The server never sees those two.
 */
LOCAL CONST char page_sw[] =
	"<!DOCTYPE html><html><head><title>swr</title></head><body><script>var r = [], left = 2;"
	"function done() { document.title = 'swr ' + r.join(' ');"
	" if (--left == 0) location.href = '/swr-page?' + r.join('_'); }"
	"navigator.serviceWorker.onmessage = function (e) { r.push(e.data); done(); };"
	"navigator.serviceWorker.oncontrollerchange = function () { r.push('ctl');"
	" fetch('/swr-data').then(function (x) { return x.text(); }).then(function (t) {"
	"  r.push(t); navigator.serviceWorker.controller.postMessage('ping'); }); };"
	"navigator.serviceWorker.register('/swr.js').then(function (reg) { r.push('reg');"
	" return navigator.serviceWorker.ready; }).then(function (reg) {"
	" r.push('ready:' + (reg.active ? reg.active.state : 'none')); done(); },"
	" function (e) { r.push('err:' + e.name + ':' + e.message); left = 1; done(); });"
	"</script></body></html>";

LOCAL CONST char script_sw[] =
	"console.log('the worker runs');"
	"self.addEventListener('install', function (e) { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"self.addEventListener('fetch', function (e) { var u = new URL(e.request.url);"
	" console.log('fetch event ' + e.request.method + ' ' + e.request.url + ' ' + u.pathname);"
	" if (u.pathname == '/swr-data') e.respondWith(new Response('from-sw'));"
	" else if (u.pathname == '/swr-page') e.respondWith(new Response('<title>sw-made '"
	"  + decodeURIComponent(u.search.slice(1)) + '</title><p>made by the worker</p>',"
	"  { headers: { 'Content-Type': 'text/html' } })); });"
	"self.addEventListener('message', function (e) { e.source.postMessage('pong'); });";

/*
 * The pages of test_blink_swidle: "/swi" registers "/swi.js", which
 * claims it; the page fetches "/swi-data" (the worker answers it), waits
 * 40 seconds with nothing for the worker (past its idle delay of 30, when
 * it asks to be stopped), and fetches it again. Each answer is said in
 * the title, "quick" when it came within 10 seconds.
 */
LOCAL CONST char page_swidle[] =
	"<!DOCTYPE html><html><head><title>swi</title></head><body><script>var r = [];"
	"function ask(n) { var t0 = Date.now();"
	" fetch('/swi-data').then(function (x) { return x.text(); }).then(function (t) {"
	"  r.push(t + ':' + (Date.now() - t0 < 10000 ? 'quick' : 'slow')); document.title = 'swi ' + r.join(' ');"
	"  if (n == 1) setTimeout(function () { ask(2); }, 40000); }); }"
	"navigator.serviceWorker.oncontrollerchange = function () { ask(1); };"
	"navigator.serviceWorker.register('/swi.js');"
	"</script></body></html>";

LOCAL CONST char script_swidle[] =
	"self.addEventListener('install', function (e) { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"self.addEventListener('fetch', function (e) {"
	" if (new URL(e.request.url).pathname == '/swi-data') e.respondWith(new Response('from-sw')); });";

/*
 * The pages of test_blink_swframe: "/swf" registers "/swf.js", which
 * skips waiting and claims the page; once it is active, the page puts in
 * an iframe of "/swf-frame". The worker answers that navigation with
 * "/swf-inner", which it fetches, and the iframe's document is its
 * client: the iframe's fetch of "/swf-data" is answered by the worker,
 * and a message the iframe sends it is answered with the clients it has
 * (the page and the iframe) and their frame types. The server sees
 * neither "/swf-frame" nor "/swf-data".
 */
LOCAL CONST char page_swf[] =
	"<!DOCTYPE html><html><head><title>swf</title></head><body><script>var r = [];"
	"function done() { document.title = 'swf ' + r.join(' '); }"
	"window.onmessage = function (e) { r.push(e.data); done(); };"
	"navigator.serviceWorker.register('/swf.js').then(function () { return navigator.serviceWorker.ready; })"
	".then(function (reg) { r.push('ready'); done(); var f = document.createElement('iframe');"
	" f.src = '/swf-frame'; document.body.appendChild(f); },"
	" function (e) { r.push('err:' + e.name); done(); });"
	"</script></body></html>";

LOCAL CONST char page_swf_inner[] =
	"<!DOCTYPE html><html><head><title>swf-inner</title></head><body><script>"
	"var c = navigator.serviceWorker.controller ? 'ctl' : 'none';"
	"fetch('/swf-data').then(function (x) { return x.text(); }).then(function (t) {"
	" navigator.serviceWorker.onmessage = function (e) { parent.postMessage('frame=' + c + ':' + t + ':' + e.data, '*'); };"
	" if ( navigator.serviceWorker.controller ) navigator.serviceWorker.controller.postMessage('count');"
	" else parent.postMessage('frame=' + c + ':' + t, '*'); });"
	"</script></body></html>";

LOCAL CONST char script_swf[] =
	"self.addEventListener('install', function (e) { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"self.addEventListener('fetch', function (e) { var u = new URL(e.request.url);"
	" if (u.pathname == '/swf-frame') e.respondWith(fetch('/swf-inner'));"
	" else if (u.pathname == '/swf-data') e.respondWith(new Response('from-sw')); });"
	"self.addEventListener('message', function (e) { self.clients.matchAll().then(function (cs) {"
	" e.source.postMessage('clients=' + cs.length + ':' + cs.map(function (c) { return c.frameType; }).join(',')); }); });";

/*
 * The pages of test_blink_swredir: "/swd" registers "/swd.js", which
 * skips waiting and claims the page. The page fetches "/swd-sub", which
 * the worker answers with fetch(event.request): the server redirects it
 * to "/swd-subto", and the worker's fetch follows that (its redirect
 * mode is "follow"). The page tells the worker what it got and goes to
 * "/swd-a". The worker answers that navigation with fetch(event.request)
 * too: its redirect mode is "manual", so the server's redirect to
 * "/swd-b" comes back as an opaque redirect, which the navigation
 * follows. The worker answers "/swd-b" with Response.redirect() to
 * "/swd-c", and leaves "/swd-c" to the network. The document of
 * "/swd-c" is controlled, and asks the worker for what it saw.
 */
LOCAL CONST char page_swd[] =
	"<!DOCTYPE html><html><head><title>swd</title></head><body><script>"
	"navigator.serviceWorker.oncontrollerchange = function () {"
	" fetch('/swd-sub').then(function (x) { return x.text(); }).then(function (t) {"
	"  navigator.serviceWorker.onmessage = function () { location.href = '/swd-a'; };"
	"  navigator.serviceWorker.controller.postMessage('sub=' + t); },"
	"  function (e) { document.title = 'swd err:' + e.name; }); };"
	"navigator.serviceWorker.register('/swd.js').catch(function (e) { document.title = 'swd err:' + e.name; });"
	"</script></body></html>";

LOCAL CONST char page_swd_end[] =
	"<!DOCTYPE html><html><head><title>swd-c</title></head><body><script>"
	"var c = navigator.serviceWorker.controller, at = 'swd-end ' + location.pathname;"
	"if (!c) document.title = at + ' none';"
	"else { navigator.serviceWorker.onmessage = function (e) { document.title = at + ' ctl ' + e.data; };"
	" c.postMessage('log'); }"
	"</script></body></html>";

LOCAL CONST char script_swd[] =
	"var log = [];"
	"self.addEventListener('install', function (e) { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"self.addEventListener('message', function (e) { if (e.data != 'log') log.push(e.data);"
	" e.source.postMessage(log.join(' ')); });"
	"self.addEventListener('fetch', function (e) { var r = e.request, p = new URL(r.url).pathname;"
	" if (p == '/swd-sub') e.respondWith(fetch(r).then(function (x) {"
	"  log.push('sub:' + r.redirect + ':' + x.type + ':' + x.redirected); return x; }));"
	" else if (p == '/swd-a') e.respondWith(fetch(r).then(function (x) {"
	"  log.push('a:' + r.mode + ':' + r.redirect + ':' + x.type); return x; }));"
	" else if (p == '/swd-b') { log.push('b'); e.respondWith(Response.redirect('/swd-c', 302)); } });";

/*
 * The pages of test_blink_notify: "/note" asks to show notifications, then
 * shows one of the window's, one of its service worker's (with a button
 * of its own) and another of the window's, a button for each; the worker
 * ("/notesw.js") tells the page of the presses on its notifications.
 */
LOCAL CONST char page_note[] =
	"<!DOCTYPE html><html><head><title>note</title></head><body style=\"margin:0\">"
	"<button id=\"b1\" style=\"position:absolute;left:20px;top:20px;width:160px;height:40px\">one</button>"
	"<button id=\"b2\" style=\"position:absolute;left:20px;top:80px;width:160px;height:40px\">worker</button>"
	"<button id=\"b3\" style=\"position:absolute;left:20px;top:140px;width:160px;height:40px\">three</button>"
	"<script>var r = {}, reg = null;"
	"function done() { document.title = 'note ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"navigator.serviceWorker.register('/notesw.js').then(function () { return navigator.serviceWorker.ready; })"
	" .then(function (g) { reg = g; r.sw = 'ready'; done(); });"
	"navigator.serviceWorker.addEventListener('message', function (e) { r.swclick = e.data; done(); });"
	"document.getElementById('b1').onclick = function () {"
	" Notification.requestPermission().then(function (p) { r.perm = p; done(); if (p !== 'granted') return;"
	"  var n = new Notification('\\u304a\\u77e5\\u3089\\u305b', { body: '\\u672c\\u6587\\u306e\\u4e00\\u884c\\u76ee' });"
	"  n.onshow = function () { r.show = 'yes'; done(); };"
	"  n.onclick = function () { r.click = 'yes'; done(); }; }); };"
	"document.getElementById('b2').onclick = function () {"
	" reg.showNotification('two', { body: 'from the worker', tag: 't1', actions: [{ action: 'a1', title: '\\u8fd4\\u4fe1' }] })"
	" .then(function () { return reg.getNotifications(); })"
	" .then(function (l) { r.list = l.length + ':' + (l.length ? l[0].title : ''); done(); })"
	" .catch(function (e) { r.list = e.name; done(); }); };"
	"document.getElementById('b3').onclick = function () {"
	" var n = new Notification('three'); n.onclose = function () { r.close = 'yes'; done(); }; };"
	"</script></body></html>";

LOCAL CONST char page_notesw[] =
	"self.addEventListener('install', function () { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"self.addEventListener('notificationclick', function (e) {"
	" e.waitUntil(self.clients.matchAll({ includeUncontrolled: true }).then(function (cs) {"
	"  cs.forEach(function (c) { c.postMessage('click:' + e.action + ':' + e.notification.title); }); }));"
	"});";

/*
 * The pages of test_blink_push: "/pushp" registers its worker
 * ("/pushsw.js") and subscribes with an application server's key at a
 * press (the subscription's endpoint and keys, and getSubscription's
 * answer, in its title); the worker tells the page what the messages
 * pushed to it say. "/pushq", shown in the browser's next run, registers
 * nothing: it tells whether a worker controls it, the scope of the
 * registration and whether the subscription is still there; it asks the
 * worker for the last message pushed to it, and at a press unsubscribes
 * and unregisters.
 */
LOCAL CONST char page_pushp[] =
	"<!DOCTYPE html><html><head><title>push</title></head><body style=\"margin:0\">"
	"<button id=\"b1\" style=\"position:absolute;left:20px;top:20px;width:160px;height:40px\">subscribe</button>"
	"<button id=\"b2\" style=\"position:absolute;left:20px;top:80px;width:160px;height:40px\">unsubscribe</button>"
	"<script>var r = {}, reg = null;"
	"function done() { document.title = 'push ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"navigator.serviceWorker.register('/pushsw.js').then(function () { return navigator.serviceWorker.ready; })"
	" .then(function (g) { reg = g; r.sw = 'ready'; done(); });"
	"navigator.serviceWorker.addEventListener('message', function (e) {"
	" if ( e.data.indexOf('aesgcm') >= 0 ) r.old = e.data; else r.push = e.data; done(); });"
	"document.getElementById('b1').onclick = function () {"
	" reg.pushManager.subscribe({ userVisibleOnly: true, applicationServerKey: 'BP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A8' })"
	" .then(function (sub) { var j = sub.toJSON();"
	"  r.ep = sub.endpoint.indexOf('http://127.0.0.1:18137/pushep/') === 0 ? 'ok' : sub.endpoint;"
	"  r.key = j.keys.p256dh; r.auth = j.keys.auth; done(); return reg.pushManager.getSubscription(); })"
	" .then(function (s2) { r.again = s2 && s2.endpoint ? 'same' : 'none'; done(); })"
	" .catch(function (e) { r.ep = e.name + ':' + e.message; done(); }); };"
	"</script></body></html>";

LOCAL CONST char page_pushq[] =
	"<!DOCTYPE html><html><head><title>push2</title></head><body style=\"margin:0\">"
	"<button id=\"b1\" style=\"position:absolute;left:20px;top:20px;width:160px;height:40px\">unsubscribe</button>"
	"<script>var r = {}, reg = null, asks = 0;"
	"function done() { document.title = 'push2 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"r.ctl = navigator.serviceWorker.controller ? 'yes' : 'no'; done();"
	"navigator.serviceWorker.addEventListener('message', function (e) { r.last = e.data; done(); });"
	"navigator.serviceWorker.getRegistration().then(function (g) { reg = g; r.scope = g ? g.scope : 'none'; done();"
	"  return g.pushManager.getSubscription(); })"
	" .then(function (sub) { r.kept = sub && sub.endpoint.indexOf('http://127.0.0.1:18137/pushep/') === 0 ? 'yes' : 'no'; done(); })"
	" .catch(function (e) { r.kept = e.name; done(); });"
	"function ask() { if ( r.last && r.last !== 'none' ) return;"
	" if ( navigator.serviceWorker.controller ) navigator.serviceWorker.controller.postMessage('last');"
	" if ( ++asks < 12 ) setTimeout(ask, 1500); }"
	"setTimeout(ask, 1000);"
	"document.getElementById('b1').onclick = function () {"
	" reg.pushManager.getSubscription().then(function (sub) { return sub.unsubscribe(); })"
	" .then(function (ok) { r.unsub = ok; return reg.unregister(); })"
	" .then(function (ok) { r.unreg = ok; done(); }).catch(function (e) { r.unsub = e.name; done(); }); };"
	"</script></body></html>";

LOCAL CONST char page_pushsw[] =
	"var last = 'none';"
	"self.addEventListener('install', function () { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"self.addEventListener('push', function (e) {"
	" var t = e.data ? e.data.text() : 'none';"
	" last = 'push:' + t;"
	" e.waitUntil(self.clients.matchAll({ includeUncontrolled: true }).then(function (cs) {"
	"  cs.forEach(function (c) { c.postMessage('push:' + t); }); }));"
	"});"
	"self.addEventListener('message', function (e) { if ( e.source ) e.source.postMessage(last); });";

/*
 * The pages of test_blink_sync: "/syncp" registers its worker
 * ("/syncsw.js"), asks whether periodic syncs are allowed, registers a
 * one-shot sync and a periodic one, puts an article in the content index
 * and vibrates, and has two files fetched in the background, and waits
 * for its video's frames (requestVideoFrameCallback), and shows a
 * canvas's stream in a video (srcObject); the worker
 * tells the page each sync event, and what the fetch brought. "/syncq",
 * in the browser's next run, finds the periodic sync and the article
 * kept, and the response it put in a cache, sees the periodic sync fired
 * again, then takes them away and unregisters.
 */
LOCAL CONST char page_syncp[] =
	"<!DOCTYPE html><html><head><title>sync</title></head><body>"
	"<video id=\"v\" src=\"/g.webm\" muted autoplay loop></video>"
	"<canvas id=\"cs\" width=\"32\" height=\"24\"></canvas><video id=\"vs\" muted autoplay></video>"
	"<script>var r = {}, reg = null, vn = 0;"
	"var cs = document.getElementById('cs'), cx = cs.getContext('2d'), vs = document.getElementById('vs'), sn = 0;"
	"function paint() { cx.fillStyle = 'rgb(0,200,0)'; cx.fillRect(0, 0, 32, 24); }"
	"paint(); setInterval(paint, 100); vs.srcObject = cs.captureStream(10);"
	"caches.open('c1').then(function (c) { return c.put('/kept.txt', new Response('kept body', { headers: { 'Content-Type': 'text/plain' } })); })"
	" .then(function () { r.put = 'ok'; done(); });"
	"(function look() {"
	" if ( vs.videoWidth > 0 && vs.readyState >= 2 ) {"
	"  var k = document.createElement('canvas'); k.width = 32; k.height = 24; var kx = k.getContext('2d');"
	"  kx.drawImage(vs, 0, 0); var p = kx.getImageData(16, 12, 1, 1).data;"
	"  r.so = vs.videoWidth + 'x' + vs.videoHeight + ':' + ( p[1] > 150 && p[0] < 60 && p[2] < 60 ? 'green' : p.join('.') )"
	"   + ':' + ( vs.duration === Infinity ? 'live' : vs.duration ); done(); return; }"
	" if ( ++sn < 40 ) setTimeout(look, 250); else { r.so = 'none:' + vs.readyState; done(); } })();"
	"document.getElementById('v').requestVideoFrameCallback(function f(now, md) {"
	" if ( ++vn < 3 ) { document.getElementById('v').requestVideoFrameCallback(f); return; }"
	" r.vfc = md.presentedFrames > 1 && md.width > 0 && md.mediaTime >= 0 && md.expectedDisplayTime >= now ? 'ok' : JSON.stringify(md); done(); });"
	"function done() { document.title = 'sync ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"navigator.serviceWorker.addEventListener('message', function (e) {"
	" var i = e.data.indexOf(':'); r[e.data.slice(0, i)] = e.data.slice(i + 1); done(); });"
	"r.vib = navigator.vibrate(200);"
	"navigator.serviceWorker.register('/syncsw.js').then(function () { return navigator.serviceWorker.ready; })"
	" .then(function (g) { reg = g; return navigator.permissions.query({ name: 'periodic-background-sync' }); })"
	" .then(function (p) { r.perm = p.state; return reg.sync.register('t1'); })"
	" .then(function () { return reg.periodicSync.register('p1', { minInterval: 1000 }); })"
	" .then(function () { return reg.periodicSync.getTags(); })"
	" .then(function (t) { r.ptags = t.join(',');"
	"  return reg.index.add({ id: 'a1', title: '\xe8\xa8\x98\xe4\xba\x8b', description: 'd', category: 'article', icons: [], url: '/syncp' }); })"
	" .then(function () { return reg.index.getAll(); })"
	" .then(function (a) { r.index = a.length + ':' + a[0].id + ':' + a[0].title + ':' + a[0].category; done();"
	"  return reg.backgroundFetch.fetch('f1', ['/bf1.txt', '/bf2.txt'], { title: 'two files' }); })"
	" .then(function (f) { r.bf = f.id; done();"
	"  function seen() { if ( f.result ) { r.bfres = f.result; done(); } }"
	"  f.addEventListener('progress', seen); seen(); })"
	" .catch(function (e) { r.err = e.name + ':' + e.message; done(); });"
	"</script></body></html>";

LOCAL CONST char page_syncq[] =
	"<!DOCTYPE html><html><head><title>sync2</title></head><body>"
	"<script>var r = {}, reg = null;"
	"function done() { document.title = 'sync2 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"navigator.serviceWorker.addEventListener('message', function (e) {"
	" var i = e.data.indexOf(':'); r[e.data.slice(0, i)] = e.data.slice(i + 1); done(); });"
	"caches.open('c1').then(function (c) { return c.match('/kept.txt'); })"
	" .then(function (x) { return x ? x.text() : 'none'; }).then(function (t) { r.cache = t; done(); });"
	"navigator.serviceWorker.getRegistration().then(function (g) { reg = g; return g.periodicSync.getTags(); })"
	" .then(function (t) { r.ptags = t.join(','); return reg.index.getAll(); })"
	" .then(function (a) { r.index = a.length + ':' + ( a[0] ? a[0].title : '' ); done();"
	"  return new Promise(function (ok) { setTimeout(ok, 7000); }); })"
	" .then(function () { return reg.periodicSync.unregister('p1'); })"
	" .then(function () { return reg.index.delete('a1'); })"
	" .then(function () { return reg.periodicSync.getTags(); })"
	" .then(function (t) { r.after = t.length; return reg.index.getAll(); })"
	" .then(function (a) { r.after += '/' + a.length; return reg.unregister(); })"
	" .then(function (ok) { r.unreg = ok; done(); })"
	" .catch(function (e) { r.err = e.name + ':' + e.message; done(); });"
	"</script></body></html>";

LOCAL CONST char page_syncsw[] =
	"var n = 0;"
	"self.addEventListener('install', function () { self.skipWaiting(); });"
	"self.addEventListener('activate', function (e) { e.waitUntil(self.clients.claim()); });"
	"function tell(m) { return self.clients.matchAll({ includeUncontrolled: true }).then(function (cs) {"
	" cs.forEach(function (c) { c.postMessage(m); }); }); }"
	"self.addEventListener('sync', function (e) { e.waitUntil(tell('sync:' + e.tag + '/' + e.lastChance)); });"
	"self.addEventListener('periodicsync', function (e) { n++; e.waitUntil(tell('periodic:' + e.tag + '/' + n)); });"
	"self.addEventListener('backgroundfetchsuccess', function (e) {"
	" e.waitUntil(e.registration.matchAll().then(function (rs) {"
	"  return Promise.all(rs.map(function (x) { return x.responseReady.then(function (p) { return p.text(); }); })); })"
	" .then(function (t) { return tell('bgf:' + t.join('+') + '/' + e.registration.result); })); });";

/*
 * A push service as autopush speaks (its WebSocket, subprotocol
 * push-notification): hello answered with a uaid, a channel registered
 * with an endpoint of this server's and then sent a message, made with
 * http_ece for the browser's test keys (RFC 8291's example receiver),
 * then another in the older aesgcm encoding; the acknowledgements and
 * the unregistering counted.
 */
#define PUSH_OLD	"OR-6ltKZv0dairu2nNY5o7l8gB0AssCASD7Nlg"
#define PUSH_OLD_SALT	"mCBb-NbRZBlsapMGn1vPKw"
#define PUSH_OLD_DH	"BJjKeZRA_Ja9AJSIEDEAZ9s_ldDlaqD8P_QFQgQvaOQ4pxoTqbwnRn0s2d0lIoKG0OEA8Yo82vvbE9zqVZyWRp0"
#define PUSH_MSG	"Se0SQ2qpqkfdFcmkl_8mdAAAEABBBLfWvHVUHhG8rh6d4ugIvsqwwB_6iEo-uKhCkNaugZqwuoz_Kj7eIJKTOul0cqPwVYKYdz7LZNmJKo5hoWph_dfe6mBfnK5pItXNc246eLz82xGr-HS_obxUWLkmnK22jy84XI-cY7U"
LOCAL volatile INT	push_hello, push_acked, push_unreg, push_back;
LOCAL char		push_ch[64];
LOCAL char		push_req[2048];		/* the request the push task answers */
LOCAL INT		push_n;

LOCAL void ws_text( INT s, CONST char *t )
{
	UB	hd[4];
	INT	len = (INT)knl_strlen(t);

	hd[0] = 0x81;
	if ( len < 126 ) {
		hd[1] = (UB)len;
		(void)so_send(s, hd, 2, 0);
	} else {
		hd[1] = 126;
		hd[2] = (UB)( len >> 8 );
		hd[3] = (UB)len;
		(void)so_send(s, hd, 4, 0);
	}
	(void)so_send(s, t, len, 0);
}

LOCAL void srv_push( INT s, CONST char *req, INT n );

/* A connection to the push service, in a task of its own; it closes it */
LOCAL void push_task( INT stacd, void *exinf )
{
	(void)exinf;
	srv_push(stacd, push_req, push_n);
	(void)so_close(stacd);
	push_busy = FALSE;
	tk_exd_tsk();
}

LOCAL void push_start( CONST SRV_REQ *r )
{
	INT	s = r->s, n = r->n;
	T_CTSK	ctsk;
	ID	tid;

	if ( push_busy || n >= (INT)sizeof(push_req) ) return;
	knl_memcpy(push_req, r->req, n);
	push_n = n;
	knl_memset(&ctsk, 0, sizeof(ctsk));
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)push_task;
	ctsk.itskpri = KT_PRI_HIGH;
	ctsk.stksz   = 16384;
	tid = tk_cre_tsk(&ctsk);
	if ( tid <= 0 ) return;
	push_busy = TRUE;
	if ( tk_sta_tsk(tid, s) < E_OK ) {
		push_busy = FALSE;
		(void)tk_del_tsk(tid);
		return;
	}
	srv_taken = TRUE;
}

LOCAL void srv_push( INT s, CONST char *req, INT n )
{
	UB	sum[20], hd[14], buf[1024];
	char	key[128], acc[40], ch[64], out[900];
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
		   "Sec-WebSocket-Protocol: push-notification\r\nSec-WebSocket-Accept: ");
	srv_put(s, acc);
	srv_put(s, "\r\n\r\n");
	for ( ;; ) {
		/* the next frame, however long the browser keeps quiet, until the server ends */
		while ( !srv_wait(s, 500) ) {
			if ( srv_stop ) return;
		}
		if ( !srv_read(s, hd, 2) ) return;
		op = hd[0] & 0x0F;
		len = hd[1] & 0x7F;
		if ( len == 126 ) {
			if ( !srv_read(s, hd + 2, 2) ) return;
			len = ( hd[2] << 8 ) | hd[3];
		} else if ( len == 127 ) {
			return;
		}
		if ( len > (INT)sizeof(buf) - 1 || !srv_read(s, hd + 4, 4) || !srv_read(s, buf, len) ) return;
		for ( i = 0; i < len; i++ ) buf[i] ^= hd[4 + ( i & 3 )];
		buf[len] = '\0';
		if ( op == 8 ) {
			hd[0] = 0x88;
			hd[1] = 0;
			(void)so_send(s, hd, 2, 0);
			return;
		}
		if ( op != 1 ) continue;
		if ( find_text((CONST char *)buf, len, "\"hello\"") >= 0 ) {
			push_hello++;
			ws_text(s, "{\"messageType\":\"hello\",\"uaid\":\"ktestuaid\",\"status\":200,\"use_webpush\":true}");
			if ( find_text((CONST char *)buf, len, "ktestuaid") >= 0 && push_ch[0] != '\0' && push_back == 0 ) {
				/* the browser again, with what it kept: a message waiting for it */
				push_back++;
				knl_strcpy(out, "{\"messageType\":\"notification\",\"channelID\":\"");
				knl_strcat(out, push_ch);
				knl_strcat(out, "\",\"version\":\"v2\",\"data\":\"" PUSH_MSG "\",\"headers\":{\"encoding\":\"aes128gcm\"}}");
				ws_text(s, out);
			}
		} else if ( find_text((CONST char *)buf, len, "\"register\"") >= 0
			 || find_text((CONST char *)buf, len, "\"unregister\"") >= 0 ) {
			BOOL	unreg = (BOOL)( find_text((CONST char *)buf, len, "\"unregister\"") >= 0 );

			ch[0] = '\0';
			at = find_text((CONST char *)buf, len, "\"channelID\":\"");
			if ( at >= 0 ) {
				for ( at += 13, i = 0; at < len && buf[at] != '"' && i < (INT)sizeof(ch) - 1; i++ ) {
					ch[i] = (char)buf[at++];
				}
				ch[i] = '\0';
			}
			if ( unreg ) {
				push_unreg++;
				continue;
			}
			knl_strcpy(push_ch, ch);
			knl_strcpy(out, "{\"messageType\":\"register\",\"channelID\":\"");
			knl_strcat(out, ch);
			knl_strcat(out, "\",\"status\":200,\"pushEndpoint\":\"http://127.0.0.1:18137/pushep/");
			knl_strcat(out, ch);
			knl_strcat(out, "\"}");
			ws_text(s, out);
			/* and a message for it at once */
			knl_strcpy(out, "{\"messageType\":\"notification\",\"channelID\":\"");
			knl_strcat(out, ch);
			knl_strcat(out, "\",\"version\":\"v1\",\"data\":\"" PUSH_MSG "\",\"headers\":{\"encoding\":\"aes128gcm\"}}");
			ws_text(s, out);
			knl_strcpy(out, "{\"messageType\":\"notification\",\"channelID\":\"");
			knl_strcat(out, ch);
			knl_strcat(out, "\",\"version\":\"v1b\",\"data\":\"" PUSH_OLD "\",\"headers\":{\"encoding\":\"aesgcm\","
				   "\"encryption\":\"salt=" PUSH_OLD_SALT "\",\"crypto_key\":\"dh=" PUSH_OLD_DH "\"}}");
			ws_text(s, out);
		} else if ( find_text((CONST char *)buf, len, "\"ack\"") >= 0 ) {
			push_acked++;
		}
	}
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_sw[] = {
	SRV_PAGE("/swr", page_sw),
	SRV_TEXT("/swr.js", "text/javascript", script_sw),
	SRV_PAGE("/swi", page_swidle),
	SRV_TEXT("/swi.js", "text/javascript", script_swidle),
	SRV_PAGE("/swf", page_swf),
	SRV_TEXT("/swf.js", "text/javascript", script_swf),
	SRV_PAGE("/swf-inner", page_swf_inner),
	SRV_PAGE("/swd", page_swd),
	SRV_TEXT("/swd.js", "text/javascript", script_swd),
	SRV_PAGE("/swd-c", page_swd_end),
	SRV_SAYS("/swd-sub", SRV_SAME,
		 "HTTP/1.1 302 Found\r\nLocation: /swd-subto\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"),
	SRV_SAYS("/swd-subto", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 6\r\nConnection: close\r\n\r\nsub-ok"),
	SRV_SAYS("/swd-a", SRV_SAME, "HTTP/1.1 302 Found\r\nLocation: /swd-b\r\nContent-Type: text/plain; charset=utf-8\r\n"
		 "Content-Length: 0\r\nConnection: close\r\n\r\n"),
	SRV_PAGE("/note", page_note),
	SRV_TEXT("/notesw.js", "application/javascript", page_notesw),
	SRV_PAGE("/syncp", page_syncp),
	SRV_PAGE("/syncq", page_syncq),
	SRV_TEXT("/syncsw.js", "application/javascript", page_syncsw),
	SRV_PAGE("/pushp", page_pushp),
	SRV_PAGE("/pushq", page_pushq),
	SRV_TEXT("/pushsw.js", "application/javascript", page_pushsw),
	SRV_SAYS("/bf1.txt", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 3\r\nConnection: close\r\n\r\none"),
	SRV_SAYS("/bf2.txt", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 3\r\nConnection: close\r\n\r\ntwo"),
	SRV_CALL("/push", push_start),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

/*
 * Service workers (BROWSER_BLINK=1): "/swr" registers a worker that
 * claims it, answers its fetch of "/swr-data", answers its message, and
 * answers the page it goes to; the server sees only "/swr" and the
 * worker's script.
 */
EXPORT void test_blink_sw( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18125/swr", &page) ) return;
	if ( !srv_start(HTTP_PORT + 45) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=15000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/swr.js"), 1);
	KT_ASSERT_EQ(seen_count("/swr-data"), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"sw-made ") > 0);
	KT_ASSERT(find_text(brmeta, n, "reg") > 0);
	KT_ASSERT(find_text(brmeta, n, "ready:activ") > 0);
	KT_ASSERT(find_text(brmeta, n, "ctl") > 0);
	KT_ASSERT(find_text(brmeta, n, "from-sw") > 0);
	KT_ASSERT(find_text(brmeta, n, "pong") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A service worker that has been idle (BROWSER_BLINK=1): "/swi" (see
 * page_swidle). Past its idle delay the worker asks to be stopped and
 * holds what comes next until it is answered; the page's fetch after 40
 * seconds of nothing must still be answered by the worker at once.
 */
EXPORT void test_blink_swidle( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18097/swi", &page) ) return;
	if ( !srv_start(HTTP_PORT + 17) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=75000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/swi.js"), 1);
	KT_ASSERT_EQ(seen_count("/swi-data"), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"swi from-sw:quick from-sw:quick") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A service worker and an iframe (BROWSER_BLINK=1): "/swf" (see page_swf).
 * The iframe's navigation is the worker's fetch event, its document is
 * controlled and its loads go to the worker, and the worker counts the
 * page and the iframe among its clients.
 */
EXPORT void test_blink_swframe( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18168/swf", &page) ) return;
	if ( !srv_start(HTTP_PORT + 88) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=15000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/swf.js"), 1);
	KT_ASSERT_EQ(seen_count("/swf-frame"), 0);
	KT_ASSERT_EQ(seen_count("/swf-data"), 0);
	KT_ASSERT_EQ(seen_count("/swf-inner"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "ready") > 0);
	KT_ASSERT(find_text(brmeta, n, "frame=ctl:from-sw:clients=2:top-level,nested") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Redirects and a service worker (BROWSER_BLINK=1): "/swd" (see
 * page_swd). A navigation the worker answers with a redirect, the opaque
 * redirect of fetch(event.request) or Response.redirect(), goes on to
 * where it leads and asks the worker again there; the document shown is
 * that of "/swd-c", which the worker leaves to the network. A fetch of
 * the page's that the worker hands on follows its redirect as before.
 * The server never sees "/swd-b".
 */
EXPORT void test_blink_swredir( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18336/swd", &page) ) return;
	if ( !srv_start(HTTP_PORT + 256) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=15000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/swd.js"), 1);
	KT_ASSERT_EQ(seen_count("/swd-sub"), 1);
	KT_ASSERT_EQ(seen_count("/swd-subto"), 1);
	KT_ASSERT_EQ(seen_count("/swd-a"), 1);
	KT_ASSERT_EQ(seen_count("/swd-b"), 0);
	KT_ASSERT_EQ(seen_count("/swd-c"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"swd-end /swd-c ctl sub:follow:basic:true sub=sub-ok "
				       "a:navigate:manual:opaqueredirect b\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Notifications (BROWSER_BLINK=1): the three buttons of "/note" pressed
 * in turn. Showing them is asked on a panel (許可); the desktop shows
 * each in a window of its own at the screen's top right. The window's
 * notification pressed with 〈開く〉 tells the page (click); the worker's
 * is listed by getNotifications and its own button 〈返信〉 gives the
 * worker notificationclick with that action; the third closed with
 * 〈閉じる〉 tells the page (close).
 */
LOCAL INT	note_seen[3];

/* A button of the top notice pressed: its x in the work area, the row of buttons at the foot */
LOCAL BOOL note_press( INT x )
{
	T_WMWIN	w;
	INT	wid = 0, i, px, py;

	for ( i = 0; i < 200 && ( wid = dt_note_wid(0) ) == 0; i++ ) tk_dly_tsk(100);	/* the notice up */
	if ( wid == 0 || wm_ref(wid, &w) < E_OK ) return FALSE;
	px = w.work.left + x;
	py = w.work.bottom - 8 - 13;
	tm_printf((UB*)"  notice window %d at %d,%d..%d,%d: pressing %d,%d\n", wid, w.work.left, w.work.top,
		  w.work.right, w.work.bottom, px, py);
	hid_ev(HID_EV_MOVE, 0, px, py, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, px, py, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, px, py, 0, 0);
	return TRUE;
}

LOCAL void note_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i, x, y, was;
	static CONST char *CONST said[3] = { "click=yes", "swclick=", "close=yes" };

	for ( i = 0; i < 3; i++ ) note_seen[i] = 0;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	if ( !title_came(&win, "sw=ready", 30000) ) not_came("the worker ready");
	for ( i = 0; i < 3; i++ ) {
		x = wp.wleft + 100;
		y = wp.wtop + BAR_H + 40 + 60 * i;
		was = panels_up();
		hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
		if ( i == 0 ) {
			/* the panel that asks (許可), once it is up */
			if ( panel_came(was, 20000) ) {
				tk_dly_tsk(300);
				type_key(0x28, 0);
			} else {
				not_came("the panel asking to show notifications");
			}
		}
		/* 〈開く〉, 〈返信〉 (the notice's own, at the left), 〈閉じる〉 */
		note_seen[i] = note_press(( i == 0 ) ? 340 - 12 - 2 * 76 - 6 + 38 : ( i == 1 ) ? 12 + 38 : 340 - 12 - 38)
			       ? 1 : 0;
		if ( !title_came(&win, said[i], 20000) ) not_came(said[i]);
	}
}

EXPORT void test_blink_notify( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18136/note", &page) ) return;
	if ( !srv_start(HTTP_PORT + 56) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=30000\n", NULL, note_check), 0);
		desk_down();
	}
	srv_end();
	for ( i = 0; i < 3; i++ ) KT_ASSERT_EQ(note_seen[i], 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "perm=granted") > 0);
	KT_ASSERT(find_text(brmeta, n, "show=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "click=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "list=1:two") > 0);
	KT_ASSERT(find_text(brmeta, n, "swclick=click:a1:two") > 0);
	KT_ASSERT(find_text(brmeta, n, "close=yes") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Web Push and the service workers kept between runs (BROWSER_BLINK=1).
 * "/pushp" subscribes at a press, allowed on the panel (the
 * notifications' permission), through this server's push service
 * ("push=" names it; "pushkey=" gives the subscription RFC 8291's example
 * keys). The subscription's endpoint is the service's and its keys those
 * given; getSubscription finds it; the message the service sends is
 * decrypted and is the worker's push event, its text that of http_ece's,
 * and so is another in the older aesgcm encoding; it is acknowledged. The browser is run again, on "/pushq": the worker
 * registered in the first run controls it, the subscription is there,
 * the browser names the service's uaid again, and the message the
 * service has waiting reaches the worker; a press unsubscribes and
 * unregisters.
 */
LOCAL void push_press( CONST TS_UUID *page, BOOL allow )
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
	tk_dly_tsk(allow ? 2500 : 7000);	/* the worker ready; the message asked for */
	x = wp.wleft + 100;
	y = wp.wtop + BAR_H + 40;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	if ( allow ) {
		tk_dly_tsk(2500);
		type_key(0x28, 0);		/* 許可 */
	}
	tk_dly_tsk(5000);
}

LOCAL void push_check( CONST TS_UUID *page )
{
	push_press(page, TRUE);
}

LOCAL void push_check2( CONST TS_UUID *page )
{
	push_press(page, FALSE);
}

EXPORT void test_blink_push( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2;
	INT	n;
	static CONST char lines[] = "ready=" BRREADY "\nquit=18000\npush=ws://127.0.0.1:18137/push\n"
				    "pushkey=q1dXpw3UpT5VOmu_cf_v6ih07Aems3njxI-JWgLcM94.BTBZMqHH6r4Tts7J_aSIgg\n";

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18137/pushp", &page) ) return;
	if ( !make_page("http://127.0.0.1:18137/pushq", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 57) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		KT_SKIP("no network stack");
	}
	push_hello = push_acked = push_unreg = push_back = 0;
	push_ch[0] = '\0';
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, lines, NULL, push_check), 0);
		n = read_title();
		KT_ASSERT(find_text(brmeta, n, "ep=ok") > 0);
		KT_ASSERT(find_text(brmeta, n, "key=BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4") > 0);
		KT_ASSERT(find_text(brmeta, n, "auth=BTBZMqHH6r4Tts7J_aSIgg") > 0);
		KT_ASSERT(find_text(brmeta, n, "again=same") > 0);
		KT_ASSERT(find_text(brmeta, n, "push=push:push from the test \xe3\x81\x82") > 0);
		KT_ASSERT(find_text(brmeta, n, "old=push:aesgcm too") > 0);
		KT_ASSERT(push_hello >= 1);
		KT_ASSERT(push_acked >= 1);
		n = push_acked;
		KT_ASSERT_EQ(run_browser(&page2, lines, NULL, push_check2), 0);
		desk_down();
		tm_printf((UB*)"  push service: %d hello (%d again), %d acknowledged, %d unregistered\n",
			  push_hello, push_back, push_acked, push_unreg);
		KT_ASSERT(push_back >= 1);
		KT_ASSERT(push_acked > n);
		KT_ASSERT(push_unreg >= 1);
		n = read_title();
		KT_ASSERT(find_text(brmeta, n, "ctl=yes") > 0);
		KT_ASSERT(find_text(brmeta, n, "scope=http://127.0.0.1:18137/") > 0);
		KT_ASSERT(find_text(brmeta, n, "kept=yes") > 0);
		KT_ASSERT(find_text(brmeta, n, "last=push:push from the test \xe3\x81\x82") > 0);
		KT_ASSERT(find_text(brmeta, n, "unsub=true") > 0);
		KT_ASSERT(find_text(brmeta, n, "unreg=true") > 0);
	}
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
}

/*
 * Background Sync, Periodic Background Sync, the Content Index and
 * vibration (BROWSER_BLINK=1). "/syncp" is allowed periodic syncs; its
 * one-shot sync is the worker's sync event at once (not its last
 * chance); its periodic sync ("periodicsync=" makes the shortest interval
 * 3 seconds) fires more than once; the article it adds is in the index;
 * navigator.vibrate is false before the user touched the page (as Chrome
 * has it); the two files fetched in the background
 * reach the worker's backgroundfetchsuccess, and the page sees the fetch
 * succeed. In the browser's next run "/syncq" finds the
 * periodic sync and the article kept, the periodic sync fires again, and
 * after they are taken away there are none; the registration goes.
 */
EXPORT void test_blink_sync( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2;
	INT	n;
	static CONST char lines[] = "ready=" BRREADY "\nquit=15000\nperiodicsync=3000\nfeatures=ContentIndex\n";

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18138/syncp", &page) ) return;
	if ( !make_page("http://127.0.0.1:18138/syncq", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 58) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, lines, NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "vib=false") > 0);
	KT_ASSERT(find_text(brmeta, n, "perm=granted") > 0);
	KT_ASSERT(find_text(brmeta, n, "sync=t1/false") > 0);
	KT_ASSERT(find_text(brmeta, n, "ptags=p1") > 0);
	KT_ASSERT(find_text(brmeta, n, "periodic=p1/") > 0);
	KT_ASSERT(find_text(brmeta, n, "periodic=p1/1 ") < 0);
	KT_ASSERT(find_text(brmeta, n, "index=1:a1:\xe8\xa8\x98\xe4\xba\x8b:article") > 0);
	KT_ASSERT(find_text(brmeta, n, "bf=f1") > 0);
	KT_ASSERT(find_text(brmeta, n, "bfres=success") > 0);
	KT_ASSERT(find_text(brmeta, n, "bgf=one+two/success") > 0);
	KT_ASSERT(find_text(brmeta, n, "vfc=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "so=32x24:green:live") > 0);
	KT_ASSERT(find_text(brmeta, n, "put=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT_EQ(run_browser(&page2, lines, NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "ptags=p1") > 0);
	KT_ASSERT(find_text(brmeta, n, "index=1:\xe8\xa8\x98\xe4\xba\x8b") > 0);
	KT_ASSERT(find_text(brmeta, n, "periodic=p1/") > 0);
	KT_ASSERT(find_text(brmeta, n, "after=0/0") > 0);
	KT_ASSERT(find_text(brmeta, n, "cache=kept body") > 0);
	KT_ASSERT(find_text(brmeta, n, "unreg=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
}

#else
EXPORT void test_blink_sw( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_swidle( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_swframe( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_swredir( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_notify( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_push( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_sync( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
