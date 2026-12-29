/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_store.c
 *	What pages store: cookies, localStorage, IndexedDB, the caches and
 *	their quotas, the file system, and what browsers share of them.
 */

#include "ktest_v8_int.h"

/*
 * The pages of test_blink_storage: "/st" holds "/stc" of the same origin,
 * which posts each storage event it is sent to the page (its key, old and
 * new values, which of its two Storage objects it names, the end of the
 * address of the document that made the change). The page then sets a
 * key of localStorage twice, removes it and sets one of sessionStorage;
 * the page itself must not be told of its own changes.
 */
LOCAL CONST char page_storage[] =
	"<!DOCTYPE html><html><head><title>storage</title></head><body>"
	"<script>var r = [], own = 0;"
	"window.onstorage = function () { own++; };"
	"function done() { document.title = 'st ' + r.join(' ') + ' own' + own; }"
	"window.onmessage = function (e) { r.push(e.data); if (r.length == 4) setTimeout(done, 500); };"
	"function go() {"
	" localStorage.removeItem('k'); sessionStorage.removeItem('s');"
	" localStorage.setItem('k', 'v1'); localStorage.setItem('k', 'v2'); localStorage.removeItem('k');"
	" sessionStorage.setItem('s', 'x');"
	"}"
	"setTimeout(function () { if (document.title == 'storage') { r.push('pending'); done(); } }, 8000);"
	"</script><iframe src=\"/stc\" onload=\"go()\"></iframe></body></html>";

LOCAL CONST char page_storage_child[] =
	"<!DOCTYPE html><html><head><title>stc</title></head><body><script>"
	"window.onstorage = function (e) {"
	" parent.postMessage([e.key, e.oldValue, e.newValue,"
	"  e.storageArea === localStorage ? 'L' : e.storageArea === sessionStorage ? 'S' : '?',"
	"  e.url.slice(-3)].join(','), '*');"
	"};</script></body></html>";

/*
 * The page of test_blink_cache: Cache Storage -- a response put in a
 * cache and matched from it, matched again from all the caches with
 * ignoreSearch, the caches' names, the cache's keys, the entry deleted,
 * the cache deleted, and whether it is still there.
 */
LOCAL CONST char page_cache[] =
	"<!DOCTYPE html><html><head><title>cache</title></head><body><script>var r = [];"
	"function done() { document.title = 'cs ' + r.join(' '); }"
	"caches.open('c1').then(c => c.put('/x?a=1', new Response('hello', { headers: { 'Content-Type': 'text/plain' } }))"
	" .then(() => c.match('/x?a=1')))"
	".then(m => m.text()).then(t => { r.push(t); return caches.match('/x', { ignoreSearch: true }); })"
	".then(m => m ? m.text() : 'none').then(t => { r.push(t); return caches.keys(); })"
	".then(k => { r.push(k.join(',')); return caches.open('c1'); }).then(c => c.keys())"
	".then(ks => { r.push(ks.length + new URL(ks[0].url).pathname); return caches.open('c1'); })"
	".then(c => c.delete('/x?a=1')).then(d => { r.push(d); return caches.delete('c1'); })"
	".then(d => { r.push(d); return caches.has('c1'); })"
	".then(h => { r.push(h); done(); }, e => { r.push('err:' + e); done(); });"
	"</script></body></html>";

/*
 * The page of test_blink_cachekeep: "?fill" makes the cache "big" anew
 * with 24 responses of 512KB, and six seconds later puts one small one
 * more ("/k/tiny"), so that the store writes the 12MB once and then only
 * the small entry; "?check", in the next browser, counts the entries
 * read back, reads the small one and checks the bytes of a large one,
 * and deletes the cache.
 */
LOCAL CONST char page_cachekeep[] =
	"<!DOCTYPE html><html><head><title>csk</title></head><body><script>"
	"function done(t) { document.title = 'csk ' + t; }"
	"function fail(e) { done('err:' + e); }"
	"if (location.search == '?fill') {"
	" caches.delete('big').then(function () { return caches.open('big'); }).then(function (c) {"
	"  var b = new Uint8Array(524288), p = Promise.resolve();"
	"  for (var i = 0; i < b.length; i++) b[i] = i & 255;"
	"  for (var i = 0; i < 24; i++) (function (n) { p = p.then(function () {"
	"   return c.put('/k/' + n, new Response(b, { headers: { 'Content-Type': 'application/octet-stream' } })); }); })(i);"
	"  return p.then(function () { setTimeout(function () {"
	"   c.put('/k/tiny', new Response('tiny')).then(function () { return c.keys(); }).then(function (k) {"
	"    setTimeout(function () { done('filled ' + k.length); }, 5000); }, fail); }, 6000); });"
	" }).catch(fail);"
	"} else {"
	" caches.open('big').then(function (c) { return c.keys().then(function (k) {"
	"  return c.match('/k/tiny').then(function (m) { return m ? m.text() : 'none'; }).then(function (t) {"
	"   return c.match('/k/3').then(function (m) { return m ? m.arrayBuffer() : null; }).then(function (a) {"
	"    var ok = a && a.byteLength == 524288 && new Uint8Array(a)[300] == 44;"
	"    return caches.delete('big').then(function () { done(k.length + ' ' + t + ' ' + (ok ? 'body' : 'nobody')); });"
	"   }); }); }); }).catch(fail);"
	"}"
	"</script></body></html>";

/*
 * The page of test_blink_cachefull: "?fill" puts 16 bodies of 1MB in the
 * cache "full", one by one, past the quota of its origin (12MB of the
 * pool of 16MB the test gives); each put either takes its body or is
 * refused (its name, QuotaExceededError). It waits for the store to
 * save, and says how many were put, how many keys the cache has and why
 * the last refused was. "?check", in the next browser, reads every entry
 * back: whole (1MB, its bytes as put) or not.
 */
LOCAL CONST char page_cachefull[] =
	"<!DOCTYPE html><html><head><title>csfull</title></head><body><script>"
	"function done(t) { document.title = 'csfull ' + t; }"
	"var N = 16, SZ = 1048576;"
	"async function fill() {"
	" await caches.delete('full'); var c = await caches.open('full');"
	" var b = new Uint8Array(SZ); for (var i = 0; i < SZ; i++) b[i] = i & 255;"
	" var ok = 0, why = 'none';"
	" for (var i = 0; i < N; i++) {"
	"  try { await c.put('/f/' + i, new Response(b, { headers: { 'Content-Type': 'application/octet-stream' } })); ok++; }"
	"  catch (e) { why = e.name; }"
	" }"
	" var k = await c.keys();"
	" setTimeout(function () { done('filled ' + ok + ' keys ' + k.length + ' ' + why); }, 20000);"
	"}"
	"async function check() {"
	" var c = await caches.open('full'), k = await c.keys(), whole = 0, bad = 0;"
	" for (var i = 0; i < k.length; i++) {"
	"  var m = await c.match(k[i]), a = new Uint8Array(await m.arrayBuffer());"
	"  if (a.length == SZ && a[300] == 44 && a[SZ - 1] == 255) whole++; else bad++;"
	" }"
	" await caches.delete('full');"
	" done(k.length + ' whole ' + whole + ' bad ' + bad);"
	"}"
	"(location.search == '?fill' ? fill() : check()).catch(function (e) { done('err:' + e); });"
	"</script></body></html>";

/*
 * The page of the tests of the storage quota (test_blink_csevict,
 * test_blink_csquota, test_blink_cspersist), at "/cqp" of 127.0.0.1 ("A")
 * and of localhost ("B"), two origins: "#<steps>|<said>". Each step is
 * done by the page of its origin and says what came of it; the page then
 * waits four seconds (the stores written) and goes to the next step's
 * origin, a new page ("?<steps left>"), with what was said so far. The
 * last says it all in its title: "csq done <step>:<what came> ...".
 *
 *	<o>p<n>	 puts n bodies of 1MB in the cache "q": how many were put, and
 *		 why the last refused was ("none")
 *	<o>P<n>	 navigator.storage.persist(), then the same
 *	<o>c	 six seconds later (another process's eviction carried out),
 *		 the keys of "q" and how many bodies are whole
 *	<o>s	 navigator.storage.persisted(), then the same at once
 *	<o>e	 navigator.storage.estimate(): the quota and the usage in KB
 *	<o>d	 "q" deleted
 */
LOCAL CONST char page_csq[] =
	"<!DOCTYPE html><html><head><title>csq</title></head><body><script>"
	"var MB = 1048576, h = decodeURIComponent(location.hash.slice(1)).split('|'),"
	" plan = h[0].split(','), said = h[1] || '', step = plan.shift();"
	"function wait(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }"
	"async function put(c, tag, n) {"
	" var b = new Uint8Array(MB), ok = 0, why = 'none';"
	" for (var i = 0; i < MB; i++) b[i] = i & 255;"
	" for (var i = 0; i < n; i++) {"
	"  try { await c.put('/q/' + tag + i, new Response(b, { headers: { 'Content-Type': 'application/octet-stream' } })); ok++; }"
	"  catch (e) { why = e.name; }"
	" }"
	" return ok + '/' + why;"
	"}"
	"async function whole(c) {"
	" var k = await c.keys(), w = 0;"
	" for (var i = 0; i < k.length; i++) {"
	"  var m = await c.match(k[i]), a = new Uint8Array(await m.arrayBuffer());"
	"  if (a.length == MB && a[300] == 44 && a[MB - 1] == 255) w++;"
	" }"
	" return k.length + '/' + w;"
	"}"
	"async function one() {"
	" var op = step.charAt(1), n = parseInt(step.slice(2)) || 0;"
	" if (op == 'c') await wait(6000);"
	" var c = await caches.open('q');"
	" if (op == 'p') return await put(c, step, n);"
	" if (op == 'P') { var g = await navigator.storage.persist(); return g + '/' + await put(c, step, n); }"
	" if (op == 'c') return await whole(c);"
	" if (op == 's') { var s = await navigator.storage.persisted(); return s + '/' + await whole(c); }"
	" if (op == 'e') { var e = await navigator.storage.estimate(); return Math.round(e.quota / 1024) + '/' + Math.round(e.usage / 1024); }"
	" if (op == 'd') { await caches.delete('q'); return 'gone'; }"
	" return 'what';"
	"}"
	"one().catch(function (e) { return 'err:' + e.name; }).then(async function (r) {"
	" said += (said ? ' ' : '') + step + ':' + r;"
	" if (plan.length == 0) { document.title = 'csq done ' + said; return; }"
	" document.title = 'csq ' + said;"
	" await wait(4000);"
	" location.href = 'http://' + (plan[0].charAt(0) == 'A' ? '127.0.0.1' : 'localhost') + ':' + location.port"
	"  + '/cqp?' + plan.length + '#' + encodeURIComponent(plan.join(',') + '|' + said);"
	"});"
	"</script></body></html>";

/*
 * The page of test_blink_storelog: a fetch through the HTTP cache, of an
 * address of its own each time (so that the cache has something new to
 * save at the end); the title says what came.
 */
LOCAL CONST char page_slog[] =
	"<!DOCTYPE html><html><head><title>slog</title></head><body><script>"
	"fetch('/slog.js?' + Date.now()).then(function (r) { return r.text(); })"
	".then(function (t) { document.title = 'slog ' + t; })"
	".catch(function (e) { document.title = 'slog err:' + e.name; });"
	"</script></body></html>";

/*
 * The page of test_blink_fsa: two buttons. The first saves "fsa-data"
 * into a file chosen with showSaveFilePicker(); the second reads the file
 * of showOpenFilePicker(). The title lists what each did.
 */
LOCAL CONST char page_fsa[] =
	"<!DOCTYPE html><html><head><title>fsa</title></head><body style=\"margin:0\">"
	"<button id=\"b1\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">save</button>"
	"<button id=\"b2\" style=\"position:absolute;left:0;top:60px;width:200px;height:40px\">open</button>"
	"<script>var r = [];"
	"function done() { document.title = 'fsa ' + r.join(' '); }"
	"document.getElementById('b1').onclick = async function () { try {"
	" var h = await showSaveFilePicker({ suggestedName: 'fsa.txt' });"
	" var w = await h.createWritable(); await w.write('fsa-data'); await w.close();"
	" r.push('saved:' + h.name); } catch (e) { r.push('save-err:' + e.name); } done(); };"
	"document.getElementById('b2').onclick = async function () { try {"
	" var hs = await showOpenFilePicker(); var f = await hs[0].getFile();"
	" r.push('open:' + (await f.text()).trim()); } catch (e) { r.push('open-err:' + e.name); } done(); };"
	"</script></body></html>";

/*
 * The page of test_blink_cookie: cookieStore beside document.cookie -- a
 * cookie set by document.cookie read with get(), one set with set() seen
 * in document.cookie, the change event of a set, and a delete. The
 * cookies of its own are deleted first and only they are counted, so that
 * what the tests before it left for the host (cookies are not kept apart
 * by port) does not change the answer.
 */
LOCAL CONST char page_cookie[] =
	"<!DOCTYPE html><html><head><title>ck</title></head><body><script>var r = [];"
	"function done() { document.title = 'ck ' + r.join(' '); }"
	"var mine = ['a', 'b', 'c'];"
	"async function run() { try {"
	" for (var i = 0; i < mine.length; i++) await cookieStore.delete(mine[i]);"
	" document.cookie = 'a=1; path=/';"
	" var a = await cookieStore.get('a'); r.push('get=' + (a ? a.value : 'none'));"
	" await cookieStore.set('b', '2'); r.push('doc=' + (document.cookie.indexOf('b=2') >= 0));"
	" var ev = new Promise(function (ok) { cookieStore.onchange = function (e) {"
	"  if (e.changed.length && e.changed[0].name === 'c') ok('c:' + e.changed[0].value); }; setTimeout(function () { ok('none'); }, 3000); });"
	" await cookieStore.set('c', '3'); r.push('ev=' + await ev);"
	" var all = await cookieStore.getAll(); r.push('all=' + all.filter(function (c) { return mine.indexOf(c.name) >= 0; }).length);"
	" await cookieStore.delete('b'); r.push('del=' + (document.cookie.indexOf('b=2') < 0));"
	" } catch (e) { r.push('err=' + e.name + ':' + e.message); } done(); }"
	"run();"
	"</script></body></html>";

/*
 * The pages of test_blink_idb: "/i" makes the database "tdb" (version 2)
 * with a store keyed by "id" and an index on "name", and a store that
 * makes its keys, puts records in them, and reads back with get, count,
 * the index and a cursor going backwards, and a store of values with a
 * Blob, a File and a large string (which the engine wraps in a Blob),
 * the Blob read back at once; "/i2", opened by another run of the
 * browser, opens the database without a version and reads what the first
 * run left, the Blob's and the File's bytes among it.
 */
LOCAL CONST char page_idb[] =
	"<!DOCTYPE html><html><head><title>idb</title></head><body><script>"
	"var del = indexedDB.deleteDatabase('tdb'); del.onsuccess = del.onerror = function () {"
	"var q = indexedDB.open('tdb', 2);"
	"q.onupgradeneeded = function () { var db = q.result;"
	" db.createObjectStore('items', {keyPath: 'id'}).createIndex('by_name', 'name');"
	" db.createObjectStore('auto', {autoIncrement: true}); db.createObjectStore('files', {keyPath: 'k'}); };"
	"q.onerror = function () { document.title = 'idb1 error ' + q.error; };"
	"q.onsuccess = function () { var db = q.result, t = db.transaction(['items', 'auto', 'files'], 'readwrite'),"
	" s = t.objectStore('items'), fs = t.objectStore('files');"
	" fs.put({k: 1, b: new Blob(['blob data'], {type: 'text/plain'})});"
	" fs.put({k: 2, f: new File(['file data'], 'f.txt', {type: 'text/plain', lastModified: 1234567890000})});"
	" fs.put({k: 3, big: 'x'.repeat(200000)});"
	" s.put({id: 3, name: 'c', n: 30}); s.put({id: 1, name: 'a', n: 10}); s.put({id: 2, name: 'b', n: 20});"
	" s.put({id: [1, 'x'], name: 'arr', n: 0});"
	" t.objectStore('auto').add('first'); t.objectStore('auto').add('second');"
	" t.oncomplete = function () { var r = [], keys = [], t2 = db.transaction('items'),"
	"  st = t2.objectStore('items');"
	"  st.get(2).onsuccess = function (e) { r.push('g' + e.target.result.n); };"
	"  st.count().onsuccess = function (e) { r.push('n' + e.target.result); };"
	"  st.index('by_name').get('c').onsuccess = function (e) { r.push('i' + e.target.result.id); };"
	"  st.openCursor(null, 'prev').onsuccess = function (e) { var c = e.target.result;"
	"   if (c) { keys.push(Array.isArray(c.key) ? 'A' : c.key); c.continue(); } else r.push('k' + keys.join(',')); };"
	"  t2.oncomplete = function () { db.transaction('files').objectStore('files').get(1).onsuccess = function (e) {"
	"   e.target.result.b.text().then(function (x) { r.push('b:' + x); document.title = 'idb1 ' + r.join(' '); }); }; }; }; }; };"
	"</script></body></html>";
LOCAL CONST char page_idb2[] =
	"<!DOCTYPE html><html><head><title>idb2</title></head><body><script>"
	"var q = indexedDB.open('tdb');"
	"q.onerror = function () { document.title = 'idb2 error ' + q.error; };"
	"q.onsuccess = function () { var db = q.result, r = ['v' + db.version],"
	" t = db.transaction(['items', 'auto', 'files']);"
	" t.objectStore('items').count().onsuccess = function (e) { r.push('n' + e.target.result); };"
	" t.objectStore('auto').get(2).onsuccess = function (e) { r.push(e.target.result); };"
	" t.objectStore('items').index('by_name').getAll().onsuccess = function (e) {"
	"  r.push(e.target.result.map(function (v) { return v.name; }).join('.')); };"
	" var fs = t.objectStore('files'), b, f, L;"
	" fs.get(1).onsuccess = function (e) { b = e.target.result.b; };"
	" fs.get(2).onsuccess = function (e) { f = e.target.result.f; };"
	" fs.get(3).onsuccess = function (e) { L = e.target.result.big.length; };"
	" t.oncomplete = function () { Promise.all([b.text(), f.text()]).then(function (x) {"
	"  r.push('b:' + x[0], 'f:' + f.name + ':' + f.lastModified + ':' + x[1], 'L' + L);"
	"  document.title = 'idb2 ' + r.join(' '); }).catch(function (e) { document.title = 'idb2 blob ' + e; }); }; };"
	"</script></body></html>";

/*
 * The page of test_blink_cachecut ("/ccut"): once loaded it adds the
 * script "/ccut.js", which names the page "ccut whole"; the script ends
 * inside a comment, so a part of it does not run at all
 */
LOCAL CONST char page_ccut[] =
	"<!doctype html><title>ccut start</title><script>\n"
	"onload=function(){var s=document.createElement('script');s.src='/ccut.js';document.head.appendChild(s);};\n"
	"</script><p>ccut</p>\n";
LOCAL char	ccut_js[8192];
LOCAL BOOL	ccut_half;	/* "/ccut.js" answered with half of its body, the rest never sent */

/* "/ccut.js": kept a day; the first time only half of it comes, and the connection stays open */
LOCAL void srv_ccut_js( CONST SRV_REQ *r )
{
	char	num[16];
	SZ	len = knl_strlen(ccut_js);

	srv_put(r->s, SRV_OK("text/javascript") "Cache-Control: max-age=86400\r\n" SRV_LEN);
	srv_num(num, len, 10);
	srv_put(r->s, num);
	srv_put(r->s, "\r\nConnection: close\r\n\r\n");
	(void)so_send(r->s, ccut_js, ccut_half ? len / 2 : len, 0);
	if ( ccut_half ) srv_keep(r->s);
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_store[] = {
	SRV_PAGE("/st", page_storage),
	SRV_PAGE("/stc", page_storage_child),
	SRV_PAGE("/i", page_idb),
	SRV_PAGE("/i2", page_idb2),
	SRV_PAGE("/cs", page_cache),
	SRV_PAGE("/slog", page_slog),
	SRV_PAGE("/fsa", page_fsa),
	SRV_PAGE("/ck", page_cookie),
	SRV_BODY("/csk", SRV_QUERY, SRV_HTML, page_cachekeep),
	SRV_BODY("/csfull", SRV_QUERY, SRV_HTML, page_cachefull),
	SRV_BODY("/cqp", SRV_QUERY, SRV_HTML, page_csq),
	SRV_SAYS("/slog.js", SRV_BEGIN, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: max-age=3600\r\n"
		 "Access-Control-Allow-Origin: *\r\nContent-Length: 8\r\nConnection: close\r\n\r\nslogbody"),
	SRV_BODY("/ccut", SRV_SAME, SRV_HTML "Cache-Control: no-store\r\n", page_ccut),
	SRV_CALL("/ccut.js", srv_ccut_js),
	/* test_blink_storebusy: a cookie for an hour; one more, and what the page has */
	SRV_TEXT("/sko", "text/html",
		 "<!DOCTYPE html><title>o</title><script>document.cookie='zz=old; max-age=3600';</script>\n"),
	SRV_TEXT("/skr", "text/html",
		 "<!DOCTYPE html><title>r</title><script>document.title='ck '+document.cookie;document.cookie='yy=new; max-age=3600';</script>\n"),
	/*
	 * test_blink_cookieshare: "/cka" changes a cookie every second, as an
	 * open page of a site does; "/ckb" is the sign-in, a long-lived
	 * cookie and a session cookie in its response; "/ckc" says what it has
	 */
	SRV_TEXT("/cka", "text/html",
		 "<!DOCTYPE html><title>a</title><script>let n=0;setInterval(()=>{document.cookie='tick='+(++n)+'; max-age=3600';document.title='a '+document.cookie},1000);</script>\n"),
	SRV_BODY("/ckb", SRV_SAME, SRV_OK("text/html") SRV_SIGNIN, "<!DOCTYPE html><title>b</title>\n"),
	SRV_TEXT("/ckc", "text/html", "<!DOCTYPE html><title>c</title><script>document.title='c '+document.cookie;</script>\n"),
	/*
	 * test_blink_storeshare: "/sha" stays open, changing an item every
	 * second and saying what came from elsewhere; "/shb" leaves an item, a
	 * record and a service worker; "/shc" says what it has; "/shw" the worker
	 */
	SRV_TEXT("/sha", "text/html",
		 "<!DOCTYPE html><title>a</title><script>let n=0,ev='none',idb='none';onstorage=e=>{if(e.key=='sb')ev=e.newValue};"
		 "setInterval(async()=>{localStorage.tick=++n;"
		 "if(idb=='none'&&(await indexedDB.databases()).some(d=>d.name=='d')){const r=indexedDB.open('d');"
		 "r.onsuccess=()=>{const q=r.result.transaction('s').objectStore('s').get('k');q.onsuccess=()=>{idb=q.result;r.result.close()}}}"
		 "document.title='a ev='+ev+' sb='+localStorage.sb+' idb='+idb},1000);</script>\n"),
	SRV_TEXT("/shb", "text/html",
		 "<!DOCTYPE html><title>b</title><script>localStorage.sb='1';const r=indexedDB.open('d',1);"
		 "r.onupgradeneeded=()=>r.result.createObjectStore('s');"
		 "r.onsuccess=()=>{const t=r.result.transaction('s','readwrite');t.objectStore('s').put('v1','k');"
		 "t.oncomplete=()=>{r.result.close();navigator.serviceWorker.register('/shw').then(()=>document.title='b ok',e=>document.title='b '+e)}};</script>\n"),
	SRV_TEXT("/shc", "text/html",
		 "<!DOCTYPE html><title>c</title><script>const r=indexedDB.open('d');r.onsuccess=()=>{"
		 "const q=r.result.transaction('s').objectStore('s').get('k');q.onsuccess=async()=>{"
		 "const g=await navigator.serviceWorker.getRegistrations();"
		 "document.title='c sb='+localStorage.sb+' tick='+(localStorage.tick?'yes':'no')+' idb='+q.result+' sw='+g.length}};</script>\n"),
	SRV_TEXT("/shw", "text/javascript", "self.onfetch=()=>{};\n"),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

/*
 * Browsers of separate windows share the jar. While one browser stays open
 * on a page that keeps changing a cookie, a second signs in and ends: what
 * the second was given must reach the first, must not be lost to the first's
 * saves, and must be there for a browser started later. A session cookie
 * lives as long as the machine's session: the same to every window, and gone
 * after a restart ("newboot"), where the long-lived cookie stays.
 */
#define BRTCK1	"/tmp/BRCK1.TXT"
#define BRTCK2	"/tmp/BRCK2.TXT"

LOCAL void ck_start( CONST char *arg )
{
	T_OBCRE	c;
	TS_UUID	prog, pu;

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_BROWSER, &prog), E_OK);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = arg;
	c.argsz = (SZ)knl_strlen(arg) + 1;
	KT_ASSERT_ER(ob_cre_obj(&c, &pu), E_OK);
}

/* What a browser started by ck_start wrote as it ended, in brmeta */
LOCAL INT ck_read( CONST char *path )
{
	T_FSTAT	st;
	INT	i, fd, n = 0;

	for ( i = 0; i < 400 && fs_stat(path, &st) < EX_OK; i++ ) tk_dly_tsk(100);
	brmeta[0] = '\0';
	fd = fs_open(path, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, brmeta, 512);
		(void)fs_close(fd);
	}
	if ( n < 0 ) n = 0;
	brmeta[n] = '\0';
	tm_printf((UB *)"  %s: %s\n", path, brmeta);
	return n;
}

LOCAL void ck_during( CONST TS_UUID *page )
{
	INT	n;

	(void)page;
	/* the sign-in, in a browser of its own that ends */
	ck_start("http://127.0.0.1:18201/ckb\nquit=5000\ntitle=" BRTCK1 "\n");
	(void)ck_read(BRTCK1);
	tk_dly_tsk(6000);		/* the first has changed its cookie and saved since */
	/* another window while the first is still open: everything the sign-in left */
	ck_start("http://127.0.0.1:18201/ckc\nquit=5000\ntitle=" BRTCK2 "\n");
	n = ck_read(BRTCK2);
	KT_ASSERT(find_text(brmeta, n, "SIDJS=login") > 0);
	KT_ASSERT(find_text(brmeta, n, "SS=sess") > 0);
	KT_ASSERT(find_text(brmeta, n, "tick=") > 0);
	(void)fs_unlink(BRTCK1);
	(void)fs_unlink(BRTCK2);
}

EXPORT void test_blink_cookieshare( void )
{
	T_FSTAT	st;
	TS_UUID	a, c;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18201/cka", &a) ) return;
	if ( !make_page("http://127.0.0.1:18201/ckc", &c) ) {
		(void)ob_del_obj(&a);
		return;
	}
	if ( !srv_start(18201) ) {
		(void)ob_del_obj(&a);
		(void)ob_del_obj(&c);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRTCK1);
	(void)fs_unlink(BRTCK2);
	KT_ASSERT_EQ(run_browser(&a, "ready=" BRREADY "\nquit=45000\n", NULL, ck_during), 0);
	/* the page left open has had the sign-in brought to it */
	n = read_title();
	tm_printf((UB *)"  the first: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "SIDJS=login") > 0);

	/* a browser started later, in the same session */
	KT_ASSERT_EQ(run_browser(&c, "ready=" BRREADY "\nquitwhen=SIDJS=login\nquitwhen=SS=sess\nquit=60000\n", NULL, NULL), 0);
	n = read_title();
	tm_printf((UB *)"  later: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "SIDJS=login") > 0);
	KT_ASSERT(find_text(brmeta, n, "SS=sess") > 0);

	/* and after the machine started again */
	KT_ASSERT_EQ(run_browser(&c, "ready=" BRREADY "\nquitwhen=SIDJS=login\nquit=60000\nnewboot\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  restarted: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "SIDJS=login") > 0);
	KT_ASSERT(find_text(brmeta, n, "SS=sess") < 0);
	KT_ASSERT_ER(ob_del_obj(&a), E_OK);
	KT_ASSERT_ER(ob_del_obj(&c), E_OK);
}

/*
 * The rest of what a browser keeps is shared as the cookies are: with one
 * browser left open and changing its own, a second leaves an item of
 * localStorage, a record of IndexedDB and a service worker. The first is told
 * by the storage event and finds the record; a third started then has them all,
 * and the first's saves have not taken them away from a fourth started after.
 */
LOCAL void sh_during( CONST TS_UUID *page )
{
	INT	n;

	(void)page;
	ck_start("http://127.0.0.1:18203/shb\nquit=7000\ntitle=" BRTCK1 "\n");
	n = ck_read(BRTCK1);
	KT_ASSERT(find_text(brmeta, n, "b ok") >= 0);
	tk_dly_tsk(6000);
	ck_start("http://127.0.0.1:18203/shc\nquit=6000\ntitle=" BRTCK2 "\n");
	n = ck_read(BRTCK2);
	KT_ASSERT(find_text(brmeta, n, "sb=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "tick=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "idb=v1") > 0);
	KT_ASSERT(find_text(brmeta, n, "sw=1") > 0);
	(void)fs_unlink(BRTCK1);
	(void)fs_unlink(BRTCK2);
}

EXPORT void test_blink_storeshare( void )
{
	T_FSTAT	st;
	TS_UUID	a, c;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18203/sha", &a) ) return;
	if ( !make_page("http://127.0.0.1:18203/shc", &c) ) {
		(void)ob_del_obj(&a);
		return;
	}
	if ( !srv_start(18203) ) {
		(void)ob_del_obj(&a);
		(void)ob_del_obj(&c);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRTCK1);
	(void)fs_unlink(BRTCK2);
	KT_ASSERT_EQ(run_browser(&a, "ready=" BRREADY "\nquit=60000\n", NULL, sh_during), 0);
	n = read_title();
	tm_printf((UB *)"  the first: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "ev=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "sb=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "idb=v1") > 0);
	KT_ASSERT_EQ(run_browser(&c, "ready=" BRREADY "\nquitwhen=sb=1\nquitwhen=tick=yes\nquitwhen=idb=v1\nquitwhen=sw=1\n"
				 "quit=60000\nnewboot\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  later: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "sb=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "tick=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "idb=v1") > 0);
	KT_ASSERT(find_text(brmeta, n, "sw=1") > 0);
	KT_ASSERT_ER(ob_del_obj(&a), E_OK);
	KT_ASSERT_ER(ob_del_obj(&c), E_OK);
}

/*
 * What is kept, when it cannot be read as the browser starts (another
 * browser in the same object for long, a disk gone and back): the jar starts
 * empty, and what is saved then must not replace what was there. The user's
 * own object is held by this task while a browser starts and sets a cookie;
 * the next start has the old cookie and the new.
 */
LOCAL ID	store_held;

LOCAL void store_hold_end( CONST TS_UUID *page )
{
	(void)page;
	tk_dly_tsk(38000);
	if ( store_held > 0 ) ob_cls_obj(store_held);
	store_held = 0;
}

EXPORT void test_blink_storebusy( void )
{
	static UB	dir[1024];
	T_FSTAT		st;
	TS_UUID		a, b, store, mine;
	T_OBCRD		*crd;
	SZ		asz = 0;
	ID		k;
	INT		n, at;
	BOOL		found = FALSE;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18087/sko", &a) ) return;
	if ( !make_page("http://127.0.0.1:18087/skr", &b) ) {
		(void)ob_del_obj(&a);
		return;
	}
	if ( !srv_start(HTTP_PORT + 7) ) {
		(void)ob_del_obj(&a);
		(void)ob_del_obj(&b);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&a, "ready=" BRREADY "\nquit=6000\n", NULL, NULL), 0);

	/* where this user's things are: the list in record 13 */
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_BROWSER_STORAGE, &store), E_OK);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	k = ob_opn_obj(&store, OB_OP_R);
	if ( k > 0 && crd != NULL && ob_get_crd(crd) >= E_OK && ob_rea_rec(k, 13, 0, dir, sizeof(dir), &asz) >= E_OK ) {
		/* the first row unless this task is itself listed: a browser the test starts acts as the first user */
		if ( asz >= 48 ) {
			knl_memcpy(&mine, dir + 32, 16);
			found = TRUE;
		}
		for ( at = 16; at + 32 <= asz; at += 32 ) {
			INT j = 0;

			while ( j < 16 && dir[at + j] == ((UB *)&crd->user)[j] ) j++;
			if ( j == 16 ) {
				knl_memcpy(&mine, dir + at + 16, 16);
				found = TRUE;
			}
		}
	}
	if ( k > 0 ) ob_cls_obj(k);
	if ( crd != NULL ) Kfree(crd);
	KT_ASSERT(found);
	if ( found ) {
		store_held = ob_opn_obj(&mine, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
		KT_ASSERT(store_held > 0);
		/* the browser sets a cookie of its own with the jar empty, and the object comes free while it runs */
		KT_ASSERT_EQ(run_browser(&b, "ready=" BRREADY "\nquit=60000\n", NULL, store_hold_end), 0);
		if ( store_held > 0 ) ob_cls_obj(store_held);
		store_held = 0;
		KT_ASSERT_EQ(run_browser(&b, "ready=" BRREADY "\nquitwhen=zz=old\nquitwhen=yy=new\nquit=60000\n", NULL, NULL), 0);
		n = read_title();
		tm_printf((UB *)"  %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "zz=old") > 0);
		KT_ASSERT(find_text(brmeta, n, "yy=new") > 0);
	}
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&a), E_OK);
	KT_ASSERT_ER(ob_del_obj(&b), E_OK);
}

/*
 * The storage event (BROWSER_BLINK=1): "/st" changes localStorage and
 * sessionStorage, and its frame "/stc" of the same origin is told of each
 * change with its key, old and new values (null as an empty field), the
 * Storage object it names and the page's address; the page that made the
 * changes is told of none.
 */
EXPORT void test_blink_storage( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18115/st", &page) ) return;
	if ( !srv_start(HTTP_PORT + 35) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=10000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/stc"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"st k,,v1,L,/st k,v1,v2,L,/st k,v2,,L,/st s,,x,S,/st own0\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Cache Storage (BROWSER_BLINK=1): "/cs" puts a response in a cache of
 * caches and reads it back as the specification has it.
 */
EXPORT void test_blink_cache( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18118/cs", &page) ) return;
	if ( !srv_start(HTTP_PORT + 38) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=cs hello hello c1 1/x true true false\nquit=60000\n",
				 NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"cs hello hello c1 1/x true true false\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Cache Storage kept by entries (BROWSER_BLINK=1, design 14.8): "/csk?fill"
 * puts 12MB in a cache and then one small entry, which the store writes
 * on its own thread, the second time only the small entry (the console
 * says how long each save took and how much it wrote, "store caches
 * saved"); the next browser reads all 25 back, the large bodies whole.
 */
EXPORT void test_blink_cachekeep( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 97) ) {
		KT_SKIP("no network stack");
	}
	if ( !make_page("http://127.0.0.1:18177/csk?fill", &page) ) {
		srv_end();
		return;
	}
	/*
	 * the pool given (64MB, an origin 48MB): the test disk's volume has
	 * some 16MB free, and a put that leaves less than the free space the
	 * quota keeps (1% of the volume, design 14.4.5.1) is refused
	 */
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=csk filled 25\nquit=60000\nquotapool=65536\n", NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csk filled 25\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	if ( !make_page("http://127.0.0.1:18177/csk?check", &page) ) {
		srv_end();
		return;
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=csk 25 tiny body\nquit=30000\nquotapool=65536\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csk 25 tiny body\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Cache Storage past its origin's quota (BROWSER_BLINK=1, design
 * 14.4.5.1, 14.8): with a pool of 16MB ("quotapool=16384"), the origin's
 * quota is 12MB, and "/csfull?fill" puts 16 bodies of 1MB: the 12th and
 * those after are refused with QuotaExceededError, so every entry the
 * cache has is one the store keeps whole; the next browser reads each
 * back whole ("bad 0"). A cache that took every put and kept only the
 * bodies that fitted would give the rest back as responses of no body,
 * which a service worker then answers a page's scripts and style sheets
 * with.
 */
EXPORT void test_blink_cachefull( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, at;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 257) ) {
		KT_SKIP("no network stack");
	}
	if ( !make_page("http://127.0.0.1:18337/csfull?fill", &page) ) {
		srv_end();
		return;
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=csfull filled 11 keys 11 QuotaExceededError\nquit=60000\n"
				 "quotapool=16384\n", NULL, NULL), 0);
	n = read_title();
	at = find_text(brmeta, n, "\"title\": \"csfull");
	tm_printf((UB *)"  fill: %s\n", at >= 0 ? brmeta + at : "(no title)");
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csfull filled 11 keys 11 QuotaExceededError\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	if ( !make_page("http://127.0.0.1:18337/csfull?check", &page) ) {
		srv_end();
		return;
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=csfull 11 whole 11 bad 0\nquit=60000\nquotapool=16384\n",
				 NULL, NULL), 0);
	srv_end();
	n = read_title();
	at = find_text(brmeta, n, "\"title\": \"csfull");
	tm_printf((UB *)"  check: %s\n", at >= 0 ? brmeta + at : "(no title)");
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csfull 11 whole 11 bad 0\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The console watched while a browser of the quota's tests runs: how many
 * times each of up to four lines was said. The console keeps only its
 * last 64KB, and a browser says more than that as it runs.
 */
#define CSW_LOG		8192
#define CSW_TAIL	160

LOCAL CONST char	*csw_want[4];
LOCAL INT		csw_seen[4];
LOCAL volatile BOOL	csw_stop, csw_done;
LOCAL UD		csw_pos;
LOCAL char		csw_log[CSW_TAIL + CSW_LOG + 1];

LOCAL void csw_watch( INT stacd, void *exinf )
{
	INT	n, k, i, at, from, tail = 0;

	(void)stacd;
	(void)exinf;
	while ( !csw_stop ) {
		k = tm_log_read(&csw_pos, (UB *)csw_log + tail, CSW_LOG);
		if ( k <= 0 ) {
			tk_dly_tsk(50);
			continue;
		}
		n = tail + k;
		csw_log[n] = '\0';
		for ( i = 0; i < 4; i++ ) {
			if ( csw_want[i] == NULL ) continue;
			for ( from = 0; ( at = find_text(csw_log + from, n - from, csw_want[i]) ) >= 0; from = at + 1 ) {
				at += from;
				if ( at + (INT)knl_strlen(csw_want[i]) <= tail ) continue;	/* counted with the read before */
				csw_seen[i]++;
			}
		}
		tail = ( n < CSW_TAIL ) ? n : CSW_TAIL;
		for ( i = 0; i < tail; i++ ) csw_log[i] = csw_log[n - tail + i];
	}
	csw_done = TRUE;
	tk_exd_tsk();
}

/* The lines to count from now on (NULL: none), and the task that counts them started */
LOCAL ID csw_begin( CONST char *w0, CONST char *w1, CONST char *w2, CONST char *w3 )
{
	T_CTSK	ct;
	ID	tid;
	INT	i;

	csw_want[0] = w0;
	csw_want[1] = w1;
	csw_want[2] = w2;
	csw_want[3] = w3;
	for ( i = 0; i < 4; i++ ) csw_seen[i] = 0;
	csw_stop = csw_done = FALSE;
	csw_pos = 0;
	while ( tm_log_read(&csw_pos, (UB *)csw_log, CSW_LOG) > 0 ) ;
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)csw_watch;
	ct.itskpri = KT_PRI_HIGH;
	ct.stksz = 8192;
	tid = tk_cre_tsk(&ct);
	if ( tid > 0 && tk_sta_tsk(tid, 0) < E_OK ) {
		(void)tk_del_tsk(tid);
		tid = -1;
	}
	return tid;
}

LOCAL void csw_end( ID tid )
{
	INT	i;

	csw_stop = TRUE;
	for ( i = 0; i < 100 && tid > 0 && !csw_done; i++ ) tk_dly_tsk(50);
	tm_printf((UB *)"  the console: %d %d %d %d\n", csw_seen[0], csw_seen[1], csw_seen[2], csw_seen[3]);
}

/* The browser at the quota's page with 'steps' (page_csq), for 'quit' ms, with 'lines' besides; the title in brmeta */
LOCAL INT csq_run( UH port, CONST char *steps, CONST char *lines, INT quit )
{
	TS_UUID	page;
	char	url[160], arg[256];
	INT	n, at;

	/* the first page is that of the first step's origin */
	tm_sprintf((UB *)url, (UB *)"http://%s:%d/cqp#%s%%7C", steps[0] == 'A' ? "127.0.0.1" : "localhost", port, steps);
	if ( !make_page(url, &page) ) return 0;
	tm_sprintf((UB *)arg, (UB *)"ready=" BRREADY "\nquit=%d\nquotapool=8192\n%s", quit, lines);
	KT_ASSERT_EQ(run_browser(&page, arg, NULL, NULL), 0);
	n = read_title();
	at = find_text(brmeta, n, "\"title\": \"csq");
	tm_printf((UB *)"  %s: %s\n", steps, at >= 0 ? brmeta + at : "(no title)");
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	return n;
}

/*
 * The pool of the storage quota made room in (BROWSER_BLINK=1, design
 * 14.4.5.1): with a pool of 8MB ("quotapool=8192", an origin's quota 6MB),
 * 127.0.0.1 ("A") and localhost ("B") put by turns, A 3MB, B 3MB, A 1MB;
 * B's 2MB then takes the pool past its size, and A, used longer ago than
 * B and not open, is evicted whole ("evicted http://127.0.0.1:18338 ...
 * for room"), so that B's puts all succeed. A's page then finds its cache
 * empty. The origins the tests before left are older still, and may be
 * evicted before A.
 */
EXPORT void test_blink_csevict( void )
{
	T_FSTAT	st;
	ID	tid;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 258) ) {
		KT_SKIP("no network stack");
	}
	tid = csw_begin("browser: storage: evicted http://127.0.0.1:18338 (", "browser: storage: evicted http://localhost:18338 (",
			NULL, NULL);
	n = csq_run(HTTP_PORT + 258, "Ap3,Bp3,Ap1,Bp2,Ac,Bd", "", 150000);
	csw_end(tid);
	srv_end();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csq done Ap3:3/none Bp3:3/none Ap1:1/none Bp2:2/none Ac:0/0 Bd:gone\"") > 0);
	KT_ASSERT_EQ(csw_seen[0], 1);
	KT_ASSERT_EQ(csw_seen[1], 0);
}

/*
 * An origin past its own quota (BROWSER_BLINK=1, design 14.4.5.1): with a
 * pool of 8MB, localhost ("B") puts 1MB, then 127.0.0.1 ("A") 8MB: the
 * 6th and those after are refused with QuotaExceededError, for A's quota
 * is 6MB (6144 KB, navigator.storage.estimate() answers it, and A's usage
 * of a little over 5MB), while the pool still has room: B is not evicted.
 * B then puts the same address again, which takes the old entry's place:
 * its estimate is still its 1MB, of the same quota.
 */
EXPORT void test_blink_csquota( void )
{
	T_FSTAT	st;
	ID	tid;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 259) ) {
		KT_SKIP("no network stack");
	}
	tid = csw_begin("browser: storage: evicted http://localhost:18339 (", "browser: storage: evicted http://127.0.0.1:18339 (",
			NULL, NULL);
	n = csq_run(HTTP_PORT + 259, "Bp1,Ap8,Ae,Bp1,Be,Ad,Bd", "", 150000);
	csw_end(tid);
	srv_end();
	KT_ASSERT(find_text(brmeta, n, "Bp1:1/none Ap8:5/QuotaExceededError Ae:6144/512") > 0);
	KT_ASSERT(find_text(brmeta, n, "Bp1:1/none Be:6144/102") > 0);
	KT_ASSERT(find_text(brmeta, n, " Ad:gone Bd:gone\"") > 0);
	KT_ASSERT_EQ(csw_seen[0], 0);
	KT_ASSERT_EQ(csw_seen[1], 0);
}

/*
 * The volume the quota is sized by, in the renderers (BROWSER_BLINK=1,
 * design 14.4.5.1): the browser runs its pages in renderers, as it does
 * on the machines, and each renderer, which opens no object, asks the
 * network process the volume its stores are on as its engine comes up.
 * With no pool of a test's ("quotapool="), every renderer's start line
 * gives the volume ("a pool of ... (volume <n> KB, <n> KB free"), none
 * says it is 0 or not known yet, and no stand-in of a declaration in an
 * unnamed namespace was called (as a renderer once got its volume from a
 * function the link left out). The page's estimate() says the quota.
 */
EXPORT void test_blink_csvolume( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	ID	tid;
	INT	n, at;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 261) ) {
		KT_SKIP("no network stack");
	}
	if ( !make_page("http://127.0.0.1:18341/cqp#Ae%7C", &page) ) {
		srv_end();
		return;
	}
	tid = csw_begin("browser: storage: a pool of ", " an origin (volume 0 KB", " an origin (volume not known yet",
			"browser: stand-in called: _ZN12_GLOBAL__N_");
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=60000\n", NULL, NULL), 0);
	csw_end(tid);
	srv_end();
	n = read_title();
	at = find_text(brmeta, n, "\"title\": \"csq");
	tm_printf((UB *)"  Ae: %s\n", at >= 0 ? brmeta + at : "(no title)");
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csq done Ae:") > 0);
	KT_ASSERT(csw_seen[0] > 0);
	KT_ASSERT_EQ(csw_seen[1], 0);
	KT_ASSERT_EQ(csw_seen[2], 0);
	KT_ASSERT_EQ(csw_seen[3], 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A persisted origin kept (BROWSER_BLINK=1, design 14.4.5.1): with a pool
 * of 8MB, 127.0.0.1 ("A"), taken as installed ("persist=", as an app is),
 * is granted navigator.storage.persist() and puts 4MB; localhost ("B")
 * puts 3MB. The next browser (no "persist=") says as it starts that A
 * holds its 4MB, when it last used them and that it is persisted; B's
 * 2MB more would take the pool past its size, and with A not evicted
 * B's quota is what A leaves of the pool (4MB): B's put is refused. A's
 * page then finds persisted() true and its four bodies whole.
 */
EXPORT void test_blink_cspersist( void )
{
	T_FSTAT	st;
	ID	tid;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 260) ) {
		KT_SKIP("no network stack");
	}
	n = csq_run(HTTP_PORT + 260, "AP4,As,Bp3", "persist=http://127.0.0.1:18340\n", 100000);
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csq done AP4:true/4/none As:true/4/4 Bp3:3/none\"") > 0);
	tid = csw_begin("browser: storage: http://127.0.0.1:18340 409", ", persisted\n",
			"browser: storage: evicted http://127.0.0.1:18340 (", "used -1 s ago");
	n = csq_run(HTTP_PORT + 260, "Bp2,As,Ad,Bd", "", 100000);
	csw_end(tid);
	srv_end();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"csq done Bp2:0/QuotaExceededError As:true/4/4 Ad:gone Bd:gone\"") > 0);
	KT_ASSERT(csw_seen[0] > 0);
	KT_ASSERT(csw_seen[1] > 0);
	KT_ASSERT_EQ(csw_seen[2], 0);
}

/*
 * The HTTP cache kept between runs (BROWSER_BLINK=1, design 14.8) keeps
 * no entry whose body is still coming: "/ccut.js" may be kept a day, but
 * its first answer stops halfway with the connection left open, and the
 * browser ends so, its cache saved as it ends. The next browser asks the
 * server for the script again and runs the whole of it ("ccut whole"),
 * where a cache that kept the half would give that half as the whole
 * response (the script cut short does not parse, the title stays
 * "ccut start", and the server is asked once).
 */
EXPORT void test_blink_cachecut( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	knl_strcpy(ccut_js, "document.title = 'ccut ' + 'whole';\n/*");
	n = (INT)knl_strlen(ccut_js);
	for ( i = 0; i < 6000; i++ ) ccut_js[n++] = (char)( 'a' + i % 26 );
	knl_strcpy(ccut_js + n, "*/\n");
	if ( !srv_start(HTTP_PORT + 98) ) {
		KT_SKIP("no network stack");
	}
	if ( !make_page("http://127.0.0.1:18178/ccut", &page) ) {
		srv_end();
		return;
	}
	ccut_half = TRUE;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=4000\n", NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"ccut start\"") > 0);
	KT_ASSERT_EQ(seen_count("/ccut.js"), 1);
	ccut_half = FALSE;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=4000\n", NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"ccut whole\"") > 0);
	KT_ASSERT_EQ(seen_count("/ccut.js"), 2);
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The File System Access API (BROWSER_BLINK=1): on "/fsa" the first
 * button saves into a file named on the prompt's panel (Enter: the name
 * the page suggested), which becomes a real object in ブラウザの保存箱
 * with its link put in the tray; the second opens the first link in the
 * tray, that object (chosen on panel 6 with Enter), and reads it back.
 */
LOCAL void fsa_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(1500);
	for ( i = 0; i < 2; i++ ) {
		INT x = wp.wleft + 30, y = wp.wtop + BAR_H + 18 + i * 60;

		hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
		tk_dly_tsk(2500);
		type_key(0x28, 0);		/* 了解: the name suggested, then the first link */
		tk_dly_tsk(3000);
	}
}

EXPORT void test_blink_fsa( void )
{
	T_FSTAT	st;
	TS_UUID	page, doc;
	T_TRREC	r;
	char	id[40], frag[256];
	INT	n, before;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page_text("<p>fsabody9</p>", &doc) ) return;
	(void)ts_uuid_to_str(&doc, id, sizeof(id));
	n = tm_sprintf((UB *)frag, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure><link id=\"%s_0.xtad\""
		       " name=\"fsaobj\"/></figure></tad>", id);
	(void)tr_clr_tra();
	knl_memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = frag;
	r.size = n;
	KT_ASSERT(tr_psh_dat(&r, 1, (CONST UB *)"fsaobj") >= E_OK);
	before = saved_links();
	if ( !make_page("http://127.0.0.1:18127/fsa", &page) ) {
		(void)ob_del_obj(&doc);
		return;
	}
	if ( !srv_start(HTTP_PORT + 47) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&doc);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=16000\n", NULL, fsa_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "saved:fsa.txt") > 0);
	KT_ASSERT(find_text(brmeta, n, "open:fsa-data") > 0);	/* the file just saved: its link went into the tray */
	KT_ASSERT_EQ(saved_links(), before + 1);
	(void)tr_clr_tra();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&doc), E_OK);
}

/*
 * The browser's stores with a long log (BROWSER_BLINK=1). The HTTP cache's
 * log in the user's object of the stores is made hundreds of megabytes of
 * dead bytes -- one entry put again and again, then deleted -- as a log
 * grows where the entries put again and deleted are not counted out of
 * what is kept. The network process reads it a part at a time at its
 * start: the page's fetch through the cache is answered, and the save at
 * the end writes the log afresh, small again.
 */
#define SLOG_REC	3		/* the HTTP cache in the user's object of the stores */
#define SLOG_ALT	19		/* its other record */
#define SLOG_USERS	13		/* the users' objects, in the storage object */
#define SLOG_VAL	( 1024 * 1024 )	/* the bytes of each entry put */
#define SLOG_MOST	320		/* entries put, at most */
#define SLOG_PIECE	( 256 * 1024 )

LOCAL UW slog_crc( UW c, CONST UB *p, SZ n )
{
	SZ	i;
	INT	k;

	c ^= 0xffffffffU;
	for ( i = 0; i < n; i++ ) {
		c ^= p[i];
		for ( k = 0; k < 8; k++ ) c = ( c >> 1 ) ^ ( 0xedb88320U & ( 0U - ( c & 1U ) ) );
	}
	return c ^ 0xffffffffU;
}

LOCAL void slog_put32( UB *p, UW v )
{
	p[0] = (UB)v;
	p[1] = (UB)( v >> 8 );
	p[2] = (UB)( v >> 16 );
	p[3] = (UB)( v >> 24 );
}

/* The size of record 'rec' of the open object, -1 when there is none */
LOCAL D slog_rec_size( ID k, INT rec )
{
	T_OBREC	r[32];
	INT	cnt = 0, i;

	if ( ob_lst_rec(k, r, 32, &cnt) < E_OK ) return -1;
	for ( i = 0; i < cnt && i < 32; i++ ) {
		if ( r[i].recno == rec ) return (D)r[i].size;
	}
	return -1;
}

/* The user's object of the stores, the first the storage object's record 13 lists */
LOCAL BOOL slog_user_object( TS_UUID *out )
{
	TS_UUID	st;
	UB	buf[12 + 4 + 32 * 4];
	SZ	got = 0;
	ID	k;

	if ( ts_str_to_uuid(SYSDEF_BROWSER_STORAGE, &st) < E_OK ) return FALSE;
	k = ob_opn_obj(&st, OB_OP_R);
	if ( k <= 0 ) return FALSE;
	if ( ob_rea_rec(k, SLOG_USERS, 0, buf, sizeof(buf), &got) < E_OK ) got = 0;
	ob_cls_obj(k);
	if ( got < 12 + 4 + 32 || buf[0] != 'B' || buf[1] != 'R' || buf[2] != 'S' || buf[3] != '1'
	     || buf[12] != 'B' || buf[13] != 'R' || buf[14] != 'U' || buf[15] != '1' ) return FALSE;
	knl_memcpy(out, buf + 16 + 16, sizeof(*out));
	return TRUE;
}

/*
 * The cache's log made 'nput' entries of the key "junk", SLOG_VAL bytes
 * each, then its deletion, under generation 1, the other record emptied:
 * TRUE when it is written
 */
LOCAL BOOL slog_fill( CONST TS_UUID *obj, INT nput )
{
	UB	*seg, del[24], head[32];
	SZ	segsz = 20 + 4 + SLOG_VAL, asz;
	UD	end;
	UW	c;
	T_OBREC	r[32];
	INT	cnt = 0, i, recno;
	SZ	at;
	ID	k;
	BOOL	ok;

	seg = (UB *)Kmalloc(segsz);
	if ( seg == NULL ) return FALSE;
	knl_memset(seg, 0, segsz);
	seg[0] = 1;
	slog_put32(seg + 4, 1);
	slog_put32(seg + 8, 4);
	slog_put32(seg + 12, SLOG_VAL);
	knl_memcpy(seg + 20, "junk", 4);
	c = slog_crc(0, seg, 16);
	c = slog_crc(c, seg + 20, 4 + SLOG_VAL);
	slog_put32(seg + 16, c);
	knl_memset(del, 0, sizeof(del));
	del[0] = 2;
	slog_put32(del + 4, 1);
	slog_put32(del + 8, 4);
	knl_memcpy(del + 20, "junk", 4);
	c = slog_crc(0, del, 16);
	c = slog_crc(c, del + 20, 4);
	slog_put32(del + 16, c);
	end = (UD)segsz * (UD)nput + sizeof(del);
	knl_memset(head, 0, sizeof(head));
	knl_memcpy(head, "BRS2", 4);
	slog_put32(head + 4, 1);
	slog_put32(head + 8, (UW)end);
	slog_put32(head + 12, (UW)( end >> 32 ));
	slog_put32(head + 28, slog_crc(0, head, 28));

	k = ob_opn_obj(obj, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD);
	if ( k <= 0 ) {
		Kfree(seg);
		return FALSE;
	}
	ok = ob_lst_rec(k, r, 32, &cnt) >= E_OK;
	for ( i = cnt; ok && i <= SLOG_ALT; i++ ) {
		recno = -1;
		ok = ob_apd_rec(k, OB_RT_SYSDATA, 0, &recno) >= E_OK && recno == i;
	}
	ok = ok && ob_trn_rec(k, SLOG_ALT, 0) >= E_OK;
	for ( i = 0; ok && i < nput; i++ ) {
		for ( at = 0; ok && at < segsz; at += SLOG_PIECE ) {
			SZ	part = ( segsz - at > SLOG_PIECE ) ? SLOG_PIECE : segsz - at;

			asz = 0;
			ok = ob_wri_rec(k, SLOG_REC, (D)( 32 + (UD)segsz * (UD)i + (UD)at ), seg + at, part, &asz) >= E_OK
			     && asz == part;
		}
	}
	asz = 0;
	ok = ok && ob_wri_rec(k, SLOG_REC, (D)( 32 + (UD)segsz * (UD)nput ), del, sizeof(del), &asz) >= E_OK
	     && asz == sizeof(del);
	asz = 0;
	ok = ok && ob_wri_rec(k, SLOG_REC, 0, head, sizeof(head), &asz) >= E_OK && asz == sizeof(head)
	     && ob_trn_rec(k, SLOG_REC, (UD)( 32 + end )) >= E_OK;
	ob_cls_obj(k);
	Kfree(seg);
	return ok;
}

EXPORT void test_blink_storelog( void )
{
	T_FSTAT	st;
	T_OBVOL	v;
	TS_UUID	page, obj;
	D	a, b;
	INT	n, nput;
	ID	k;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18352/slog", &page) ) return;
	if ( !srv_start(HTTP_PORT + 272) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( !desk_up() ) {
		srv_end();
		(void)ob_del_obj(&page);
		return;
	}
	/* the first run: the user's object of the stores made, a page fetched through the cache */
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=8000\n", NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "slog slogbody") > 0);
	KT_ASSERT(slog_user_object(&obj));
	/* as much of a long log as the volume has room for twice over, up to SLOG_MOST megabytes */
	nput = 0;
	if ( ob_ref_vol(&obj, &v) >= E_OK && v.bsize != 0 ) {
		UD	room = (UD)v.bfree * v.bsize / 2 / ( SLOG_VAL + 24 );

		nput = ( room > SLOG_MOST ) ? SLOG_MOST : (INT)room;
	}
	tm_printf((UB *)"KTEST storelog: a log of %d MB of dead entries\n", nput);
	KT_ASSERT(nput >= 64 && slog_fill(&obj, nput));
	/* the second run reads it: the network process answers the page's fetch */
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=20000\n", NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "slog slogbody") > 0);
	desk_down();
	srv_end();
	/* the save at its end wrote the log afresh: what is kept, not the dead bytes */
	a = b = -1;
	k = ob_opn_obj(&obj, OB_OP_R);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		a = slog_rec_size(k, SLOG_REC);
		b = slog_rec_size(k, SLOG_ALT);
		ob_cls_obj(k);
	}
	tm_printf((UB *)"KTEST storelog: records %ld and %ld bytes after the run\n", (long)a, (long)b);
	KT_ASSERT(a >= 0 && b >= 0 && a + b < 4 * 1024 * 1024);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * cookieStore (BROWSER_BLINK=1): "/ck" reads with cookieStore a cookie
 * document.cookie set, sets one document.cookie then shows, is told of
 * a change, lists the cookies and deletes one.
 */
EXPORT void test_blink_cookie( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18131/ck", &page) ) return;
	if ( !srv_start(HTTP_PORT + 51) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=get=1 doc=true ev=c:3 all=3 del=true\nquit=60000\n",
				 NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "get=1 doc=true ev=c:3 all=3 del=true") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * IndexedDB, and that it outlives the browser (BROWSER_BLINK=1): "/i"
 * makes a database and reads back what it put (a record by its key, the
 * count, one through the index, the keys backwards with a cursor); a
 * second run of the browser opens "/i2", which finds the database, its
 * version, its records and the key the store made, kept in ブラウザの保存域.
 */
EXPORT void test_blink_idb( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18091/i", &page) ) return;
	if ( !make_page("http://127.0.0.1:18091/i2", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 11) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=idb1 g20 n4 i3 kA,3,2,1 b:blob data\nquit=60000\n",
				 NULL, NULL), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"idb1 g20 n4 i3 kA,3,2,1 b:blob data\"") > 0);
	KT_ASSERT_EQ(run_browser(&page2, "ready=" BRREADY "\nquitwhen=idb2 v2 n4 second a.arr.b.c b:blob data"
				 " f:f.txt:1234567890000:file data L200000\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"idb2 v2 n4 second a.arr.b.c b:blob data "
				       "f:f.txt:1234567890000:file data L200000\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
}

#else
EXPORT void test_blink_storage( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cache( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cachekeep( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cachefull( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_csevict( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_csquota( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_csvolume( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cspersist( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cachecut( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_fsa( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_storelog( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cookie( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cookieshare( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_storeshare( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_storebusy( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_idb( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
