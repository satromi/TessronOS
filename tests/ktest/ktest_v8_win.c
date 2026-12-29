/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_win.c
 *	The browser as an application: started on a page object, its
 *	windows, menu, tool panel and address field, a page that hangs,
 *	printing and PDF.
 */

#include "ktest_v8_int.h"

LOCAL CONST char page_top[] =
	"<html><head><title>TessronOS の試験</title></head><body>"
	"<h1>試験の頁</h1><p>日本語の文と <a href=\"/go\">次の頁へ</a> の結び。</p>"
	"<ul><li>一つ目</li><li>二つ目</li></ul><hr><pre>  pre  text</pre></body></html>";

/*
 * The page of test_blink_frame: a field, a small box whose colour a
 * timer changes every 100 ms until the page is first pressed, and 150
 * rows of text under them
 */
LOCAL CONST char page_frame[] =
	"<!DOCTYPE html><html><head><title>frames</title><style>"
	"body{margin:0;font:16px sans-serif;background:#fff}"
	"#q{position:absolute;left:40px;top:40px;width:300px;height:30px}"
	"#dot{position:absolute;left:600px;top:40px;width:40px;height:40px;background:rgb(0,160,0)}"
	"p{margin:6px 40px}</style></head><body><input id=\"q\"><div id=\"dot\"></div>"
	"<div style=\"height:100px\"></div><script>"
	"var s = ''; for (var i = 0; i < 150; i++) s += '<p>行 ' + i + ' 日本語の文と English text, the rows of a long page.</p>';"
	"document.body.insertAdjacentHTML('beforeend', s);"
	"var n = 0, t = setInterval(function () { n++;"
	"document.getElementById('dot').style.background = (n & 1) ? 'rgb(0,0,200)' : 'rgb(0,160,0)'; }, 100);"
	"document.addEventListener('mousedown', function () { clearInterval(t); });"
	"</script></body></html>";

/*
 * The page of test_blink_hide: a band of six boxes fixed at the top of
 * the view, which the page's script takes away once it is scrolled past
 * 50 px, each another way (display:none, visibility:hidden, opacity 0,
 * removed from the document, opacity to 0 in a transition, carried out
 * of the view in a transition of its transform); a pop-up of two boxes a
 * click shows, which 700 ms later goes (display:none, and opacity to 0
 * in a transition); under them rows of images that come as the view
 * reaches them: an image loaded lazily (PNG), one loaded lazily that
 * fades in once loaded (GIF), and a box whose background an observer of
 * the view sets and fades in (WebP). The title tells where the page is
 * scrolled, the images loaded and the boxes set, whether the band was
 * taken away, and the clicks.
 */
LOCAL CONST char page_hide[] =
	"<!DOCTYPE html><html><head><title>hide</title><style>"
	"body{margin:0;background:rgb(224,224,224)}"
	".m{position:fixed;top:0;width:90px;height:50px}"
	"#e{transition:opacity .3s}#f{transition:transform .3s}"
	".row{position:relative;height:220px}"
	".row img,.row div{position:absolute;top:20px;width:64px;height:64px}"
	".fade{opacity:0;transition:opacity .3s}.fade.on{opacity:1}"
	"#pop,#pop2{position:fixed;top:200px;width:120px;height:80px;display:none}"
	"</style></head><body>"
	"<div class=\"m\" id=\"a\" style=\"left:0;background:rgb(200,0,0)\"></div>"
	"<div class=\"m\" id=\"b\" style=\"left:100px;background:rgb(0,160,0)\"></div>"
	"<div class=\"m\" id=\"c\" style=\"left:200px;background:rgb(200,200,0)\"></div>"
	"<div class=\"m\" id=\"d\" style=\"left:300px;background:rgb(0,128,64)\"></div>"
	"<div class=\"m\" id=\"e\" style=\"left:400px;background:rgb(100,0,200)\"></div>"
	"<div class=\"m\" id=\"f\" style=\"left:500px;background:rgb(128,64,0)\"></div>"
	"<div id=\"pop\" style=\"left:400px;background:rgb(255,128,192)\"></div>"
	"<div id=\"pop2\" style=\"left:540px;background:rgb(0,64,128);transition:opacity .3s\"></div>"
	"<div style=\"height:500px\"></div><div id=\"rows\"></div><script>"
	"var $ = function (i) { return document.getElementById(i); }, hid = 0, io = 0, clicks = 0;"
	"var s = '';"
	"for (var i = 0; i < 16; i++) s += '<div class=\"row\"><img loading=\"lazy\" src=\"/i.png\" style=\"left:20px\">'"
	" + '<div class=\"bg fade\" style=\"left:120px\"></div>'"
	" + '<img class=\"fade\" loading=\"lazy\" src=\"/i.gif\" style=\"left:220px\" onload=\"this.classList.add(\\'on\\')\"></div>';"
	"$('rows').innerHTML = s;"
	"var ob = new IntersectionObserver(function (es) { es.forEach(function (e) {"
	" if (!e.isIntersecting) return; ob.unobserve(e.target); io++;"
	" e.target.style.backgroundImage = 'url(/i.webp)'; e.target.style.backgroundSize = 'cover';"
	" setTimeout(function () { e.target.classList.add('on'); }, 50); }); });"
	"document.querySelectorAll('.bg').forEach(function (b) { ob.observe(b); });"
	"addEventListener('scroll', function () { if (hid || scrollY < 50) return; hid = 1;"
	" $('a').style.display = 'none'; $('b').style.visibility = 'hidden'; $('c').style.opacity = '0';"
	" $('d').remove(); $('e').style.opacity = '0'; $('f').style.transform = 'translateY(-100px)'; });"
	"addEventListener('click', function () { clicks++; $('pop').style.display = 'block'; $('pop2').style.display = 'block';"
	" setTimeout(function () { $('pop').style.display = 'none'; $('pop2').style.opacity = '0'; }, 700); });"
	"setInterval(function () { var l = 0; document.querySelectorAll('img').forEach(function (m) {"
	" if (m.complete && m.naturalWidth > 0) l++; });"
	" document.title = 'hide y=' + Math.round(scrollY) + ' img=' + l + ' io=' + io + ' hid=' + hid + ' click=' + clicks; }, 300);"
	"</script></body></html>";

/* hello_world.pdf of PDFium's test resources (one page, "Hello, world!" in Helvetica), 840 bytes */
LOCAL CONST UB doc_pdf[] = {
	0x25, 0x50, 0x44, 0x46, 0x2d, 0x31, 0x2e, 0x37, 0x0a, 0x25, 0xa0, 0xf2, 0xa4, 0xf4, 0x0a, 0x31,
	0x20, 0x30, 0x20, 0x6f, 0x62, 0x6a, 0x20, 0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x2f, 0x54, 0x79, 0x70,
	0x65, 0x20, 0x2f, 0x43, 0x61, 0x74, 0x61, 0x6c, 0x6f, 0x67, 0x0a, 0x20, 0x20, 0x2f, 0x50, 0x61,
	0x67, 0x65, 0x73, 0x20, 0x32, 0x20, 0x30, 0x20, 0x52, 0x0a, 0x3e, 0x3e, 0x0a, 0x65, 0x6e, 0x64,
	0x6f, 0x62, 0x6a, 0x0a, 0x32, 0x20, 0x30, 0x20, 0x6f, 0x62, 0x6a, 0x20, 0x3c, 0x3c, 0x0a, 0x20,
	0x20, 0x2f, 0x54, 0x79, 0x70, 0x65, 0x20, 0x2f, 0x50, 0x61, 0x67, 0x65, 0x73, 0x0a, 0x20, 0x20,
	0x2f, 0x4d, 0x65, 0x64, 0x69, 0x61, 0x42, 0x6f, 0x78, 0x20, 0x5b, 0x30, 0x20, 0x30, 0x20, 0x32,
	0x30, 0x30, 0x20, 0x32, 0x30, 0x30, 0x5d, 0x0a, 0x20, 0x20, 0x2f, 0x43, 0x6f, 0x75, 0x6e, 0x74,
	0x20, 0x31, 0x0a, 0x20, 0x20, 0x2f, 0x4b, 0x69, 0x64, 0x73, 0x20, 0x5b, 0x33, 0x20, 0x30, 0x20,
	0x52, 0x5d, 0x0a, 0x3e, 0x3e, 0x0a, 0x65, 0x6e, 0x64, 0x6f, 0x62, 0x6a, 0x0a, 0x33, 0x20, 0x30,
	0x20, 0x6f, 0x62, 0x6a, 0x20, 0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x2f, 0x54, 0x79, 0x70, 0x65, 0x20,
	0x2f, 0x50, 0x61, 0x67, 0x65, 0x0a, 0x20, 0x20, 0x2f, 0x50, 0x61, 0x72, 0x65, 0x6e, 0x74, 0x20,
	0x32, 0x20, 0x30, 0x20, 0x52, 0x0a, 0x20, 0x20, 0x2f, 0x52, 0x65, 0x73, 0x6f, 0x75, 0x72, 0x63,
	0x65, 0x73, 0x20, 0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x2f, 0x46, 0x6f, 0x6e, 0x74, 0x20,
	0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x2f, 0x46, 0x31, 0x20, 0x34, 0x20, 0x30,
	0x20, 0x52, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x2f, 0x46, 0x32, 0x20, 0x35, 0x20, 0x30,
	0x20, 0x52, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x3e, 0x3e, 0x0a, 0x20, 0x20, 0x3e, 0x3e, 0x0a, 0x20,
	0x20, 0x2f, 0x43, 0x6f, 0x6e, 0x74, 0x65, 0x6e, 0x74, 0x73, 0x20, 0x36, 0x20, 0x30, 0x20, 0x52,
	0x0a, 0x3e, 0x3e, 0x0a, 0x65, 0x6e, 0x64, 0x6f, 0x62, 0x6a, 0x0a, 0x34, 0x20, 0x30, 0x20, 0x6f,
	0x62, 0x6a, 0x20, 0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x2f, 0x54, 0x79, 0x70, 0x65, 0x20, 0x2f, 0x46,
	0x6f, 0x6e, 0x74, 0x0a, 0x20, 0x20, 0x2f, 0x53, 0x75, 0x62, 0x74, 0x79, 0x70, 0x65, 0x20, 0x2f,
	0x54, 0x79, 0x70, 0x65, 0x31, 0x0a, 0x20, 0x20, 0x2f, 0x42, 0x61, 0x73, 0x65, 0x46, 0x6f, 0x6e,
	0x74, 0x20, 0x2f, 0x54, 0x69, 0x6d, 0x65, 0x73, 0x2d, 0x52, 0x6f, 0x6d, 0x61, 0x6e, 0x0a, 0x3e,
	0x3e, 0x0a, 0x65, 0x6e, 0x64, 0x6f, 0x62, 0x6a, 0x0a, 0x35, 0x20, 0x30, 0x20, 0x6f, 0x62, 0x6a,
	0x20, 0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x2f, 0x54, 0x79, 0x70, 0x65, 0x20, 0x2f, 0x46, 0x6f, 0x6e,
	0x74, 0x0a, 0x20, 0x20, 0x2f, 0x53, 0x75, 0x62, 0x74, 0x79, 0x70, 0x65, 0x20, 0x2f, 0x54, 0x79,
	0x70, 0x65, 0x31, 0x0a, 0x20, 0x20, 0x2f, 0x42, 0x61, 0x73, 0x65, 0x46, 0x6f, 0x6e, 0x74, 0x20,
	0x2f, 0x48, 0x65, 0x6c, 0x76, 0x65, 0x74, 0x69, 0x63, 0x61, 0x0a, 0x3e, 0x3e, 0x0a, 0x65, 0x6e,
	0x64, 0x6f, 0x62, 0x6a, 0x0a, 0x36, 0x20, 0x30, 0x20, 0x6f, 0x62, 0x6a, 0x20, 0x3c, 0x3c, 0x0a,
	0x20, 0x20, 0x25, 0x20, 0x4e, 0x6f, 0x74, 0x65, 0x20, 0x74, 0x68, 0x69, 0x73, 0x20, 0x6f, 0x62,
	0x6a, 0x65, 0x63, 0x74, 0x20, 0x64, 0x65, 0x6c, 0x69, 0x62, 0x65, 0x72, 0x61, 0x74, 0x65, 0x6c,
	0x79, 0x20, 0x64, 0x6f, 0x65, 0x73, 0x20, 0x6e, 0x6f, 0x74, 0x20, 0x75, 0x73, 0x65, 0x20, 0x2f,
	0x4c, 0x65, 0x6e, 0x67, 0x74, 0x68, 0x20, 0x38, 0x33, 0x2e, 0x0a, 0x3e, 0x3e, 0x0a, 0x73, 0x74,
	0x72, 0x65, 0x61, 0x6d, 0x0a, 0x42, 0x54, 0x0a, 0x32, 0x30, 0x20, 0x35, 0x30, 0x20, 0x54, 0x64,
	0x0a, 0x2f, 0x46, 0x31, 0x20, 0x31, 0x32, 0x20, 0x54, 0x66, 0x0a, 0x28, 0x48, 0x65, 0x6c, 0x6c,
	0x6f, 0x2c, 0x20, 0x77, 0x6f, 0x72, 0x6c, 0x64, 0x21, 0x29, 0x20, 0x54, 0x6a, 0x0a, 0x30, 0x20,
	0x35, 0x30, 0x20, 0x54, 0x64, 0x0a, 0x2f, 0x46, 0x32, 0x20, 0x31, 0x36, 0x20, 0x54, 0x66, 0x0a,
	0x28, 0x47, 0x6f, 0x6f, 0x64, 0x62, 0x79, 0x65, 0x2c, 0x20, 0x77, 0x6f, 0x72, 0x6c, 0x64, 0x21,
	0x29, 0x20, 0x54, 0x6a, 0x0a, 0x45, 0x54, 0x0a, 0x65, 0x6e, 0x64, 0x73, 0x74, 0x72, 0x65, 0x61,
	0x6d, 0x0a, 0x65, 0x6e, 0x64, 0x6f, 0x62, 0x6a, 0x0a, 0x78, 0x72, 0x65, 0x66, 0x0a, 0x30, 0x20,
	0x37, 0x0a, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x20, 0x36, 0x35, 0x35,
	0x33, 0x35, 0x20, 0x66, 0x20, 0x0a, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x31, 0x35,
	0x20, 0x30, 0x30, 0x30, 0x30, 0x30, 0x20, 0x6e, 0x20, 0x0a, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
	0x30, 0x30, 0x36, 0x38, 0x20, 0x30, 0x30, 0x30, 0x30, 0x30, 0x20, 0x6e, 0x20, 0x0a, 0x30, 0x30,
	0x30, 0x30, 0x30, 0x30, 0x30, 0x31, 0x35, 0x37, 0x20, 0x30, 0x30, 0x30, 0x30, 0x30, 0x20, 0x6e,
	0x20, 0x0a, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x32, 0x39, 0x39, 0x20, 0x30, 0x30, 0x30,
	0x30, 0x30, 0x20, 0x6e, 0x20, 0x0a, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x33, 0x37, 0x37,
	0x20, 0x30, 0x30, 0x30, 0x30, 0x30, 0x20, 0x6e, 0x20, 0x0a, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
	0x30, 0x34, 0x35, 0x33, 0x20, 0x30, 0x30, 0x30, 0x30, 0x30, 0x20, 0x6e, 0x20, 0x0a, 0x74, 0x72,
	0x61, 0x69, 0x6c, 0x65, 0x72, 0x20, 0x3c, 0x3c, 0x0a, 0x20, 0x20, 0x2f, 0x52, 0x6f, 0x6f, 0x74,
	0x20, 0x31, 0x20, 0x30, 0x20, 0x52, 0x0a, 0x20, 0x20, 0x2f, 0x53, 0x69, 0x7a, 0x65, 0x20, 0x37,
	0x0a, 0x3e, 0x3e, 0x0a, 0x73, 0x74, 0x61, 0x72, 0x74, 0x78, 0x72, 0x65, 0x66, 0x0a, 0x36, 0x33,
	0x33, 0x0a, 0x25, 0x25, 0x45, 0x4f, 0x46, 0x0a,
};

/*
 * The page of test_blink_print: a heading and a paragraph, and
 * window.print() once it is shown; the title says whether afterprint
 * came.
 */
LOCAL CONST char page_print[] =
	"<!DOCTYPE html><html><head><title>pr</title></head><body>"
	"<h1>印刷の試験</h1><p>An ordinary paragraph to print.</p><script>var after = 0;"
	"window.onafterprint = function () { after = 1; };"
	"window.onload = function () { setTimeout(function () {"
	" window.print(); document.title = 'pr done ' + after; }, 500); };"
	"</script></body></html>";

/*
 * The pages of test_blink_windows. "/win" has four buttons down its right
 * side, each pressed in turn: a window opened with its opener ("/winc",
 * whose title the opener reads, which answers a message, whose field is
 * typed into through the kana-kanji converter, and which is then closed),
 * a document's picture-in-picture window (an element moved into it), the
 * video's picture-in-picture window (entered and left) and a window with
 * no opener ("/wina", a browser of its own, whose window comes over this
 * one's, so last).
 */
LOCAL CONST char page_win[] =
	"<!DOCTYPE html><html><head><title>win</title></head><body style=\"margin:0\">"
	"<div id=\"box\" style=\"width:60px;height:40px;background:#f00\"></div>"
	"<video id=\"v\" src=\"/g.webm\" muted autoplay loop style=\"position:absolute;left:300px;top:20px\"></video>"
	"<button id=\"b1\" style=\"position:absolute;left:620px;top:20px;width:120px;height:40px\">open</button>"
	"<button id=\"b2\" style=\"position:absolute;left:620px;top:80px;width:120px;height:40px\">pip</button>"
	"<button id=\"b3\" style=\"position:absolute;left:620px;top:200px;width:120px;height:40px\">apart</button>"
	"<button id=\"b4\" style=\"position:absolute;left:620px;top:140px;width:120px;height:40px\">video</button>"
	"<script>var r = {};"
	"function done() { document.title = 'win ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"window.addEventListener('message', function (e) { if (e.data === 'pong') { r.msg = 'pong'; done(); } });"
	"var w = null;"
	"document.getElementById('b1').onclick = function () {"
	" w = window.open('/winc', 'c', 'width=320,height=200'); r.open = w ? 'yes' : 'null'; done();"
	" var n = 0; (function look() {"
	"  if (w.document && w.document.title === 'child') {"
	"   r.child = w.document.title; w.postMessage('ping', '*'); done();"
	"   var m = 0; (function typed() {"
	"    var t = w.document.getElementById('t'); var val = t && t.dataset.done ? t.value : '';"
	"    if (val === '\\u3042\\u3044' || ++m >= 120) {"
	"     r.ime = val === '\\u3042\\u3044' ? 'ai' : 'none:' + encodeURIComponent(val);"
	"     w.close(); setTimeout(function () { r.closed = w.closed; done(); }, 800);"
	"    } else setTimeout(typed, 100);"
	"   })();"
	"  } else if (++n < 100) setTimeout(look, 100);"
	" })(); };"
	"documentPictureInPicture.addEventListener('enter', function () { r.enter = 'yes'; done(); });"
	"document.getElementById('b2').onclick = function () {"
	" documentPictureInPicture.requestWindow({ width: 200, height: 150 }).then(function (pw) {"
	"  var box = document.getElementById('box'); pw.document.body.append(box);"
	"  r.pip = pw.innerWidth + 'x' + pw.innerHeight + ',' + pw.document.body.children.length + ',' + (box.ownerDocument === pw.document);"
	"  r.pipwin = documentPictureInPicture.window === pw; done();"
	" }).catch(function (e) { r.pip = e.name + ':' + e.message; done(); }); };"
	"document.getElementById('b3').onclick = function () {"
	" var x = window.open('/wina', '_blank', 'noopener'); r.apart = x === null ? 'null' : 'win'; done(); };"
	"var v = document.getElementById('v');"
	"v.addEventListener('leavepictureinpicture', function () { r.vleft = 'yes'; done(); });"
	"document.getElementById('b4').onclick = function () {"
	" v.requestPictureInPicture().then(function (pw) {"
	"  r.vpip = pw.width + 'x' + pw.height + ',' + (document.pictureInPictureElement === v); done();"
	"  setTimeout(function () { document.exitPictureInPicture(); }, 1500);"
	" }).catch(function (e) { r.vpip = e.name + ':' + e.message; done(); }); };"
	"</script></body></html>";

LOCAL CONST char page_winc[] =
	"<!DOCTYPE html><html><head><title>child</title></head><body style=\"margin:0\">"
	"<input id=\"t\" style=\"position:absolute;left:0;top:0;width:100%;height:100%\">"
	"<script>var t = document.getElementById('t');"
	"t.addEventListener('compositionend', function () { t.dataset.done = '1'; });</script>"
	"<script>window.addEventListener('message', function (e) {"
	" if (e.data === 'ping') e.source.postMessage('pong', '*'); });</script></body></html>";

LOCAL CONST char page_wina[] =
	"<!DOCTYPE html><html><head><title>apart</title></head><body><p>a browser of its own</p></body></html>";

/*
 * The page of test_blink_spa, served at every address under "/spa" as a
 * single-page application is, and at "/spb". First visit: replaceState
 * gives the entry the state {n: 0}, two pushState calls make two entries
 * more, and once the page has loaded a fragment a third (a fragment gone
 * to while the page loads takes the place of the entry, as in Chrome);
 * then the test's Alt+Left (twice) and Alt+Right, navigation.back() and
 * history.go(-1) move through them, each popstate (the fragment's first)
 * saying where it came to and with what state. At "/spa" again it scrolls
 * down and goes to "/spb", a document of its own, which goes back: the
 * "/spa" entry is fetched again and committed as that entry (its state, its
 * scroll, the Navigation API's entries). What each document learns is kept
 * in localStorage and the last one says all of it in its title.
 */
LOCAL CONST char page_spa[] =
	"<!DOCTYPE html><html><head><title>spa</title></head><body style=\"height:4000px;margin:0\"><script>"
	"var K = 'spa', r = JSON.parse(localStorage.getItem(K) || '{}'), n = 0;"
	"function keep() { localStorage.setItem(K, JSON.stringify(r));"
	" document.title = 'spa ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function at() { return location.pathname + ':' + JSON.stringify(history.state); }"
	"var nt = performance.getEntriesByType('navigation')[0].type;"
	"if ( location.pathname == '/spb' ) {"
	" r.spb = history.length; keep(); setTimeout(function () { history.back(); }, 500);"
	"} else if ( nt == 'back_forward' ) {"
	" addEventListener('load', function () { setTimeout(function () {"
	"  r.rt = nt; r.rs = JSON.stringify(history.state); r.ry = Math.round(scrollY);"
	"  r.ne = navigation.entries().length; r.ni = navigation.currentEntry.index; r.nf = navigation.canGoForward;"
	"  keep(); }, 800); });"
	"} else {"
	" r = {};"
	" addEventListener('hashchange', function () { r.hc = (r.hc || 0) + 1; keep(); });"
	" addEventListener('popstate', function () { n++; r['p' + n] = at();"
	"  if ( n == 4 ) setTimeout(function () { navigation.back(); }, 300);"
	"  else if ( n == 5 ) setTimeout(function () { history.go(-1); }, 300);"
	"  else if ( n == 6 ) { scrollTo(0, 1200); setTimeout(function () { location.href = '/spb'; }, 500); }"
	"  keep(); });"
	" history.replaceState({n: 0}, '');"
	" r.len0 = history.length;"
	" history.pushState({n: 1}, '', '/spa/one');"
	" history.pushState({n: 2}, '', '/spa/two');"
	" r.len2 = history.length;"
	" addEventListener('load', function () { setTimeout(function () {"
	"  location.hash = 'h'; r.len = history.length; keep(); }, 300); });"
	" keep();"
	"}"
	"</script></body></html>";

/*
 * The page of test_blink_ui: a link (its address on the message line when
 * the pointer is over it; Ctrl and a press open it in a browser of its
 * own), a box whose contextmenu the page takes, a button that asks for
 * full screen (Esc leaves it), text to copy and a field to paste it into.
 * The zoom is said by devicePixelRatio at each resize; once pressed, the
 * page holds its leaving with beforeunload, which the test refuses once
 * (F5, then Esc on the panel) and then allows (F5, then Enter): the page
 * loaded again says so. What it learns is kept in localStorage.
 */
LOCAL CONST char page_ui[] =
	"<!DOCTYPE html><html><head><title>ui</title></head><body style=\"margin:0\">"
	"<a id=\"l\" href=\"/ui/next\" style=\"position:absolute;left:10px;top:10px;width:200px;height:30px;display:block;background:#eef\">link</a>"
	"<div id=\"c\" style=\"position:absolute;left:10px;top:60px;width:200px;height:40px;background:#ddd\">ctx</div>"
	"<button id=\"f\" style=\"position:absolute;left:10px;top:120px;width:120px;height:40px\">full</button>"
	"<p id=\"t\" style=\"position:absolute;left:10px;top:170px;margin:0\">copy me</p>"
	"<textarea id=\"a\" style=\"position:absolute;left:10px;top:220px;width:200px;height:40px\"></textarea>"
	"<script>"
	"var K = 'ui', nt = performance.getEntriesByType('navigation')[0].type;"
	"var r = nt == 'reload' ? JSON.parse(localStorage.getItem(K) || '{}') : {};"
	"function keep() { localStorage.setItem(K, JSON.stringify(r));"
	" document.title = 'ui ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"if ( nt == 'reload' ) r.nt = nt;"
	"document.getElementById('c').addEventListener('contextmenu', function (e) { e.preventDefault(); r.ctx = (r.ctx || 0) + 1; keep(); });"
	"document.getElementById('f').addEventListener('click', function () {"
	" addEventListener('beforeunload', function (e) { r.bu = (r.bu || 0) + 1; keep(); e.preventDefault(); e.returnValue = ''; });"
	" document.documentElement.requestFullscreen().then(function () {"
	"  r.fs = 'in:' + (innerWidth == screen.width) + ':' + (document.fullscreenElement == document.documentElement); keep(); },"
	"  function (e) { r.fs = 'err:' + e.name; keep(); }); });"
	"document.addEventListener('fullscreenchange', function () {"
	" if ( !document.fullscreenElement ) { r.fx = 'out:' + (innerWidth < screen.width); keep(); } });"
	"addEventListener('resize', function () { r.dpr = (r.dpr ? r.dpr + ',' : '') + devicePixelRatio; keep(); });"
	"document.getElementById('a').addEventListener('input', function () { r.paste = this.value.replace(/\\s+/g, '_'); keep(); });"
	"r.fe = document.fullscreenEnabled; keep();"
	"</script></body></html>";

LOCAL CONST char page_ui_next[] =
	"<!DOCTYPE html><html><head><title>uinext</title></head><body>next</body></html>";

/*
 * The page of test_blink_pdf that asks what the browser says of PDF:
 * navigator.pdfViewerEnabled, the plugins and MIME types (Chrome's five
 * and two), and an iframe of the PDF
 */
LOCAL CONST char page_pdfp[] =
	"<!DOCTYPE html><html><head><title>pdfp</title></head><body>"
	"<iframe id=\"f\" src=\"/hello.pdf\" style=\"width:400px;height:300px\"></iframe><script>"
	"document.title = 'pdfp ' + navigator.pdfViewerEnabled + ' ' + navigator.plugins.length + ' '"
	" + navigator.mimeTypes.length + ' ' + navigator.plugins[0].name + ' ' + navigator.mimeTypes[0].type;"
	"document.getElementById('f').onload = function () {"
	" try { document.title += ' frame:' + document.getElementById('f').contentDocument.images.length; }"
	" catch (e) { document.title += ' frame:' + e.name; } };"
	"</script></body></html>";

LOCAL CONST char page_next[] =
	"<html><head><title>次の頁</title></head><body><h2>たどり着いた</h2>"
	"<p>リンクをたどり、転送を経て、分けて送られた頁を組んだ。</p></body></html>";

/* "/next": the page in two chunks */
LOCAL void srv_next( CONST SRV_REQ *r )
{
	char	num[16];
	SZ	len = knl_strlen(page_next), half = len / 2;
	INT	s = r->s;

	srv_put(s, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
		   "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n");
	srv_num(num, half, 16);
	srv_put(s, num);
	srv_put(s, "\r\n");
	(void)so_send(s, page_next, half, 0);
	srv_put(s, "\r\n");
	srv_num(num, len - half, 16);
	srv_put(s, num);
	srv_put(s, "\r\n");
	(void)so_send(s, page_next + half, len - half, 0);
	srv_put(s, "\r\n0\r\n\r\n");
}

/* "/hang": asked for and never answered, the connection stays open */
LOCAL void srv_hang( CONST SRV_REQ *r )
{
	srv_keep(r->s);
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_win[] = {
	SRV_PAGE("/", page_top),
	SRV_SAYS("/go", SRV_SAME, "HTTP/1.1 302 Found\r\nLocation: /next\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"),
	SRV_CALL("/next", srv_next),
	SRV_PAGE("/pr", page_print),
	SRV_PAGE("/win", page_win),
	SRV_PAGE("/winc", page_winc),
	SRV_PAGE("/wina", page_wina),
	SRV_DATA("/hello.pdf", "application/pdf", doc_pdf),
	SRV_PAGE("/pdfp", page_pdfp),
	SRV_PAGE("/hide", page_hide),
	SRV_PAGE("/fr", page_frame),
	SRV_PAGE("/ui", page_ui),
	SRV_PAGE("/ui/next", page_ui_next),
	SRV_BODY("/spa", SRV_BEGIN, SRV_HTML, page_spa),	/* and what the page's own moves lead to */
	SRV_PAGE("/spb", page_spa),
	SRV_CALL("/hang", srv_hang),
	SRV_PAGE("/busy", "<html><head><title>busy</title></head><body><p>busy</p>"
			  "<script>for (;;) {}</script></body></html>"),
	/* test_blink_subaddr: the opener, the window it opens which moves itself by pushState, where the field goes */
	SRV_TEXT("/sba", "text/html",
		 "<!DOCTYPE html><title>a</title><script>document.onclick=()=>window.open('/sbb','w','width=420,height=260');</script>\n"),
	SRV_TEXT("/sbb", "text/html", "<!DOCTYPE html><title>b</title><script>history.pushState({},'','/sbb2');</script>\n"),
	SRV_TEXT("/sbe", "text/html", "<!DOCTYPE html><title>e</title><p>e\n"),
	{ NULL }
};

/*
 * The application ブラウザ (application/browser), started from its program
 * object on a page object as the desktop starts it. A task of this test
 * serves three pages over HTTP on the loopback interface: "/" has a link
 * to "/go", which sends the browser on to "/next" (a redirect), and
 * "/next" comes in chunks. The page object is copied from the base, its
 * text a line of title and then "/"'s address in letters of full width,
 * as a user may write it; the browser is told to follow the first link,
 * make a file when the last page is shown and end a little later. The
 * pages asked for must be "/", "/go" and "/next", in that order, a window
 * must say it shows the page object, and the object must then be as it
 * was: its text as written, its metadata with the window's size and
 * nothing of the pages. Run again with "sethome" (what 〈ホームページに設定〉
 * does), the object's text is "/next"'s address as its one paragraph
 * and its metadata has the page's title; run once more, it starts at
 * "/next".
 */
EXPORT void test_browser( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	/*
	 * The text as a user writes it: a line of title before the address,
	 * the address in letters of full width
	 */
	if ( !make_page_text("<p>試験の頁</p>\n<p>ｈｔｔｐ：／／１２７．０．０．１：１８０８０／</p>", &page) ) return;
	if ( !srv_start(HTTP_PORT) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}

	KT_ASSERT_EQ(run_browser(&page, "follow\nready=" BRREADY "\nquit=3000\n", "/boot/BROWSER.PPM", NULL), 0);

	KT_ASSERT_EQ(srv_seen, 3);
	KT_ASSERT(knl_strcmp(srv_path[0], "/") == 0);
	KT_ASSERT(knl_strcmp(srv_path[1], "/go") == 0);
	KT_ASSERT(knl_strcmp(srv_path[2], "/next") == 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"次の頁\"") >= 0);

	/*
	 * going to other pages leaves the object as it was: its text as the
	 * user wrote it, and in its metadata the window and nothing of the
	 * pages (no address, title or histories)
	 */
	n = read_text(&page);
	KT_ASSERT(find_text(brmeta, n, "試験の頁") > 0);
	KT_ASSERT(find_text(brmeta, n, "ｈｔｔｐ：／／１２７．０．０．１：１８０８０／") > 0);
	KT_ASSERT(find_text(brmeta, n, "/next") < 0);
	n = read_meta(&page);
	KT_ASSERT(find_text(brmeta, n, "\"url\"") < 0);
	KT_ASSERT(find_text(brmeta, n, "\"back\"") < 0);
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"次の頁\"") < 0);
	KT_ASSERT(find_text(brmeta, n, "\"width\": 800") > 0);
	KT_ASSERT(find_text(brmeta, n, "\"height\": 560") > 0);

	/*
	 * 〈ホームページに設定〉 on "/next" ("sethome", as the menu's item
	 * does): the text is then that address as its one paragraph, the
	 * title is in the metadata, and the object opens there next time
	 */
	KT_ASSERT_EQ(run_browser(&page, "follow\nsethome\nready=" BRREADY "\nquit=2000\n", NULL, NULL), 0);
	KT_ASSERT_EQ(srv_seen, 6);
	n = read_text(&page);
	KT_ASSERT(find_text(brmeta, n, "<document>\n<p>http://127.0.0.1:18080/next</p>\n</document>") > 0);
	KT_ASSERT(find_text(brmeta, n, "試験の頁") < 0);
	n = read_meta(&page);
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"次の頁\"") > 0);
	KT_ASSERT(find_text(brmeta, n, "\"url\"") < 0);
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=1000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(srv_seen, 7);
	KT_ASSERT(srv_seen == 7 && knl_strcmp(srv_path[6], "/next") == 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The same opened as a user opens it: the desktop is asked to open the
 * page object as a double click does (its request port, 16.5.20), finds
 * ブラウザ in the object's applist and starts it on the object. The page
 * the object holds is asked for and a window shows the object. A
 * second request to open it starts one more, which finds the window
 * showing the object and ends at once, the first staying; deleting the
 * window ends the first.
 *
 * While the browser is read in and started, the desktop goes on: the
 * pointer is moved to and fro while the answer is waited for, and each
 * move has to be on the screen (wm_pointer_last) soon after it was
 * made. The longest wait for one is given back in 'p_lag', in ms.
 */
EXPORT void test_desk( void )
{
	T_FSTAT	st;
	T_DTANS	an;
	T_PSTS	psts;
	TS_UUID	page, win, d;
	T_RPRC	rp;
	BOOL	got = FALSE;
	INT	i, n;
	ID	pid = -1, pid2;
	UW	lag = 0;
	ER	er;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18081/next", &page) ) return;
	if ( !srv_start(HTTP_PORT + 1) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */

	knl_memset(&an, 0, sizeof(an));
	wm_show_pointer(TRUE);			/* the tests keep it off; this one watches it */
	er = ask_open(&page, &an, &lag);
	wm_show_pointer(FALSE);
	KT_ASSERT_ER(er, E_OK);
	/* the pointer went on following while the browser was read in */
	tm_printf((UB *)"  the pointer followed within %d ms while the browser started\n", (INT)lag);
	KT_ASSERT(lag < 1000);
	if ( er >= E_OK ) pid = knl_prc_of_uuid(&an.proc);
	KT_ASSERT(pid > 0);
	for ( i = 0; pid > 0 && i < 600 && !got; i++ ) {
		got = ( srv_seen >= 1 && window_of(&page, &win) );
		if ( !got ) tk_dly_tsk(100);
	}
	n = read_text(&page);
	KT_ASSERT(find_text(brmeta, n, "<p>http://127.0.0.1:18081/next</p>") > 0);
	KT_ASSERT(got);
	KT_ASSERT(window_of(&page, &win));
	if ( got && kt_screen() ) {
		tk_dly_tsk(1000);
		(void)kt_shot("/boot/BRDESK.PPM");
	}

	/* open again: the second sees the window there is, and goes; the first stays */
	knl_memset(&an, 0, sizeof(an));
	KT_ASSERT_ER(ask_open(&page, &an, NULL), E_OK);
	pid2 = knl_prc_of_uuid(&an.proc);
	if ( pid2 > 0 && pid2 != pid ) {
		psts.exitcd = -1;
		KT_ASSERT_ER(ts_wai_prc(pid2, &psts, 60000), E_OK);
		KT_ASSERT_EQ(psts.exitcd, 0);
	}
	KT_ASSERT(pid > 0 && ts_ref_prc(pid, &rp) >= E_OK);

	if ( pid > 0 && window_of(&page, &win) ) {
		KT_ASSERT_ER(ob_del_obj(&win), E_OK);
		psts.exitcd = -1;
		er = ts_wai_prc(pid, &psts, 10000);
		KT_ASSERT_ER(er, E_OK);
		if ( er < E_OK ) {
			(void)ts_ter_prc(pid, TS_ABORT_TERM);
			(void)ts_wai_prc(pid, &psts, 5000);
		}
	}
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT(srv_seen >= 1 && knl_strcmp(srv_path[0], "/next") == 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

#ifdef KT_BROWSER_BLINK

/*
 * What the page takes away goes from the screen, and the images that come
 * into the view are drawn (BROWSER_BLINK=1). "/hide" (page_hide) is shown
 * and its band of six boxes looked for in the work area; the wheel is
 * turned six notches down, which makes the page's script take the band
 * away in six ways and the rows of images come into the view; then the
 * page is clicked, which shows a pop-up of two boxes that goes 700 ms
 * later. Once each has had time to end, no pixel of the band or of the
 * pop-up may be left, and the images of the rows in the view (PNG, the
 * GIF faded in, the WebP background faded in) must be seen. The page is
 * opened three times: in a renderer, rastered on the processor ("check="
 * compares each view the window shows with the renderer's whole view);
 * in a renderer rastered on the GPU (softpipe in QEMU); and in the
 * browser's own process.
 */
#define HIDE_RUNS	3
#define HIDE_BOXES	6
#define HIDE_CHECK	"/tmp/BHIDECHK.TXT"

LOCAL CONST UW	hide_box[HIDE_BOXES] = { 0xC80000, 0x00A000, 0xC8C800, 0x008040, 0x6400C8, 0x804000 };
LOCAL CONST UW	hide_pop[2] = { 0xFF80C0, 0x004080 };
LOCAL CONST UW	hide_img[3] = { 0x0000C8, 0xC800C8, 0x00A0A0 };	/* PNG, GIF, WebP */
LOCAL INT	hide_before[HIDE_RUNS][HIDE_BOXES], hide_after[HIDE_RUNS][HIDE_BOXES];
LOCAL INT	hide_pop_on[HIDE_RUNS][2], hide_pop_off[HIDE_RUNS][2], hide_imgs[HIDE_RUNS][3];
LOCAL INT	hide_run;

LOCAL void hide_count( CONST T_OBWPOS *wp, CONST UW *rgb, INT n, INT *out, CONST char *what )
{
	INT	i;

	tm_printf((UB*)"  %s:", what);
	for ( i = 0; i < n; i++ ) {
		out[i] = count_px(wp, rgb[i], 8, 2);
		tm_printf((UB*)" %06x %d", rgb[i], out[i]);
	}
	tm_printf((UB*)"\n");
}

/* After the wheel: no pixel of the band ('arg', PX_NONE) and some of each image in the view */
LOCAL BOOL hide_scrolled( void *arg )
{
	PX_COUNT	img = *(PX_COUNT *)arg;

	img.rgb = hide_img;
	img.n = 3;
	img.out = hide_imgs[hide_run];
	img.want = PX_SOME;
	/* both counted each time, so that what is judged is from the same look */
	return (BOOL)( px_counted(arg) & px_counted(&img) );
}

LOCAL void hide_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	PX_COUNT	c;
	SZ		asz = 0;
	ID		k;
	INT		i, t, px, py;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	px = wp.wleft + 360;
	py = wp.wtop + BAR_H + 330;
	/* every box of the band drawn */
	knl_memset(&c, 0, sizeof(c));
	c.wp = &wp;
	c.tol = 8;
	c.step = 2;
	c.rgb = hide_box;
	c.n = HIDE_BOXES;
	c.out = hide_before[hide_run];
	c.want = PX_SOME;
	t = screen_wait(px_counted, &c, SCREEN_WAIT);
	tm_printf((UB*)"  the band looked for %d ms\n", ( t < 0 ) ? SCREEN_WAIT : t);
	hide_count(&wp, hide_box, HIDE_BOXES, hide_before[hide_run], "the band before");
	hid_ev(HID_EV_MOVE, 0, px, py, 0, 0);
	tk_dly_tsk(300);
	for ( i = 0; i < 6; i++ ) {
		hid_ev(HID_EV_WHEEL, HID_WHEEL_V, px, py, 0, -1);
		tk_dly_tsk(300);
	}
	/* no pixel of the band left, and every image of the rows in the view drawn */
	c.out = hide_after[hide_run];
	c.want = PX_NONE;
	t = screen_wait(hide_scrolled, &c, SCREEN_WAIT);
	tm_printf((UB*)"  the band gone and the images looked for %d ms\n", ( t < 0 ) ? SCREEN_WAIT : t);
	hide_count(&wp, hide_box, HIDE_BOXES, hide_after[hide_run], "the band after the wheel");
	hide_count(&wp, hide_img, 3, hide_imgs[hide_run], "the images in the view");
	hid_ev(HID_EV_BTN_DOWN, 0, px, py, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, px, py, 0, 0);
	/*
	 * the pop-up is on the screen from the frame after the click is taken
	 * until 700 ms after it: looked at as soon as both its boxes are seen,
	 * since a renderer drawing on the GPU of a loaded machine takes longer
	 * than a fixed wait to show that frame
	 */
	for ( i = 0; i < 40; i++ ) {
		tk_dly_tsk(50);
		if ( count_px(&wp, hide_pop[0], 8, 2) > 0 && count_px(&wp, hide_pop[1], 8, 2) > 0 ) break;
	}
	tm_printf((UB*)"  the pop-up looked for %d ms\n", ( i + 1 ) * 50);
	hide_count(&wp, hide_pop, 2, hide_pop_on[hide_run], "the pop-up shown");
	/* no pixel of the pop-up left once it has gone */
	c.rgb = hide_pop;
	c.n = 2;
	c.out = hide_pop_off[hide_run];
	c.want = PX_NONE;
	t = screen_wait(px_counted, &c, SCREEN_WAIT);
	tm_printf((UB*)"  the pop-up's going looked for %d ms\n", ( t < 0 ) ? SCREEN_WAIT : t);
	hide_count(&wp, hide_pop, 2, hide_pop_off[hide_run], "the pop-up gone");
}

EXPORT void test_blink_hide( void )
{
	static CONST char *CONST lines[HIDE_RUNS] = {
		"check=" HIDE_CHECK "\nready=" BRREADY "\nquitwhen=\nquit=90000\n",
		"gpu=on\nready=" BRREADY "\nquitwhen=\nquit=90000\n",
		"process=single\nready=" BRREADY "\nquitwhen=\nquit=90000\n",
	};
	static CONST char *CONST shots[HIDE_RUNS] = { "/boot/BHIDE0.PPM", "/boot/BHIDE1.PPM", "/boot/BHIDE2.PPM" };
	T_FSTAT	st;
	TS_UUID	page, d;
	char	b[64];
	INT	i, j, n, fd, views = -1, bad = -1;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18335/hide", &page) ) return;
	if ( !srv_start(HTTP_PORT + 255) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	(void)fs_unlink(HIDE_CHECK);
	knl_memset(hide_before, 0xFF, sizeof(hide_before));
	knl_memset(hide_after, 0xFF, sizeof(hide_after));
	knl_memset(hide_pop_on, 0xFF, sizeof(hide_pop_on));
	knl_memset(hide_pop_off, 0xFF, sizeof(hide_pop_off));
	knl_memset(hide_imgs, 0xFF, sizeof(hide_imgs));
	for ( hide_run = 0; hide_run < HIDE_RUNS; hide_run++ ) {
		tm_printf((UB*)"  run %d: %s", hide_run, lines[hide_run]);
		KT_ASSERT_EQ(run_browser(&page, lines[hide_run], shots[hide_run], hide_check), 0);
		n = read_title();
		tm_printf((UB*)"  run %d: %s\n", hide_run, brmeta);
		(void)n;
	}
	dt_quit();
	wm_update();
	srv_end();

	fd = fs_open(HIDE_CHECK, O_RDONLY);
	if ( fd >= 0 ) {
		n = fs_read(fd, b, sizeof(b) - 1);
		(void)fs_close(fd);
		if ( n > 0 ) {
			b[n] = '\0';
			for ( views = 0, i = 0; b[i] >= '0' && b[i] <= '9'; i++ ) views = views * 10 + ( b[i] - '0' );
			if ( b[i] == ' ' ) i++;
			for ( bad = 0; b[i] >= '0' && b[i] <= '9'; i++ ) bad = bad * 10 + ( b[i] - '0' );
		}
	}
	(void)fs_unlink(HIDE_CHECK);
	tm_printf((UB*)"  views compared with the renderer's whole view: %d, pixels that differed: %d\n", views, bad);
	KT_ASSERT_EQ(bad, 0);
	for ( i = 0; i < HIDE_RUNS; i++ ) {
		for ( j = 0; j < HIDE_BOXES; j++ ) {
			KT_ASSERT(hide_before[i][j] > 0);
			KT_ASSERT_EQ(hide_after[i][j], 0);
		}
		for ( j = 0; j < 2; j++ ) {
			KT_ASSERT(hide_pop_on[i][j] > 0);
			KT_ASSERT_EQ(hide_pop_off[i][j], 0);
		}
		for ( j = 0; j < 3; j++ ) {
			KT_ASSERT(hide_imgs[i][j] > 0);
		}
	}
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The window's menu worked with the pointer (BROWSER_BLINK=1), as a user
 * works it: the right button pressed over the page opens ブラウザのメニュー,
 * and 再読込 chosen in it with the left button reads the page again (the
 * server is asked for "/f" a second time). The screen is taken with the
 * menu open.
 */
LOCAL INT	menu_seen = -1;

/* The panels up that are lists (a menu and what it opens), by their windows: how many */
#define POPUP_MAX	8
LOCAL INT popups( INT *wid, INT max )
{
	T_DPRECT	r;
	T_WMWIN		w;
	INT		pid, id, n = 0;

	for ( pid = 1; pid <= kt_panel_last() && n < max; pid++ ) {
		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		id = wm_panel_wid(pid);
		if ( id <= 0 || wm_ref(id, &w) < E_OK ) continue;
		if ( ( w.attr & WM_ATTR_POPUP ) == 0 ) continue;
		wid[n++] = id;
	}
	return n;
}

/* The middle of a row of a list not among 'old' (rows counted from 0, the lines between groups among them) */
LOCAL BOOL new_popup_row( CONST INT *old, INT nold, INT row, INT *x, INT *y )
{
	T_DPRECT	r;
	T_WMWIN		w;
	INT		pid, id, k;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		id = wm_panel_wid(pid);
		if ( id <= 0 || wm_ref(id, &w) < E_OK ) continue;
		if ( ( w.attr & WM_ATTR_POPUP ) == 0 ) continue;
		for ( k = 0; k < nold && old[k] != id; k++ ) ;
		if ( k < nold ) continue;
		*x = w.work.left + ( r.right - r.left ) / 2;
		*y = w.work.top + r.top + 1 + row * wm_menu_row_h() + wm_menu_row_h() / 2;
		return TRUE;
	}
	return FALSE;
}

LOCAL void menu_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y, rh, t, mx, my, old[POPUP_MAX], nold;
	BOOL		up;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	x = wp.wleft + 300;
	y = wp.wtop + BAR_H + 200;
	rh = wm_menu_row_h();
	nold = popups(old, POPUP_MAX);
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 1, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 1, x, y, 0, 0);
	/*
	 * The press goes to the page first (its contextmenu) when the
	 * engine's thread is free, and the menu is put up from there, so
	 * it may come a while after the press. The menu -- a list that was
	 * not up before the press -- is waited for: a press that misses its
	 * row (or lands on one greyed) leaves it waiting for an answer.
	 */
	mx = x + 20;
	my = y + 4 * rh + rh / 2;
	for ( t = 0; t < 10000 && !( up = new_popup_row(old, nold, 4, &mx, &my) ); t += 100 ) tk_dly_tsk(100);
	tk_dly_tsk(300);
	if ( kt_screen() ) (void)kt_shot("/boot/BMENU.PPM");
	/*
	 * 閉じる, the line under it, 戻る, 進む, then 再読込: the fifth row (a
	 * line between groups is a row high). Where the menu opens is the
	 * list's own (the item chosen last may be put under the pointer), so
	 * the row is found on the list itself.
	 */
	tm_printf((UB*)"  the menu %s after %d ms, 再読込 at %d,%d\n", up ? "up" : "not up", t, mx, my);
	hid_ev(HID_EV_MOVE, 0, mx, my, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, mx, my, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, mx, my, 0, 0);
	for ( t = 0; t < 8000 && seen_count("/f") < 2; t += 100 ) tk_dly_tsk(100);
	menu_seen = seen_count("/f");
	tm_printf((UB*)"  row %d: \"/f\" asked for %d times\n", rh, menu_seen);
	(void)ob_del_obj(&win);
}

EXPORT void test_blink_menu( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18087/f", &page) ) return;
	if ( !srv_start(HTTP_PORT + 7) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	menu_seen = -1;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=30000\n", NULL, menu_check), 0);
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT_EQ(menu_seen, 2);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * 〈ホームページに設定〉 chosen with the pointer, as a user chooses it
 * (BROWSER_BLINK=1): the page object starts at "/f" and the browser goes
 * on to "/next" ("then=" line). The window's menu is opened with the
 * right button; the pointer stays on 〈編集〉 (the tenth row: 閉じる, a
 * line, 戻る, 進む, 再読込, a line, アドレス入力, 最初のページ, a line) until
 * its list opens beside it, then presses the list's first row. The
 * object's text must then be "/next"'s address.
 */
LOCAL INT	home_set = -1;

/*
 * The list opened from a menu's row: the list farthest to the right on
 * the screen, its first row's middle, once there are two lists up (the
 * menu and the one beside it); false while there is only the menu
 */
LOCAL BOOL menu_sub_row( INT *x, INT *y )
{
	T_DPRECT	r;
	T_WMWIN		w;
	INT		pid, wid, best = -1, lists = 0;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		wid = wm_panel_wid(pid);
		if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) continue;
		if ( ( w.attr & WM_ATTR_POPUP ) == 0 ) continue;
		lists++;
		if ( w.work.left > best ) {
			best = w.work.left;
			*x = w.work.left + ( r.right - r.left ) / 2;
			*y = w.work.top + r.top + 1 + wm_menu_row_h() / 2;
		}
	}
	return lists >= 2;
}

/*
 * The middle of a row of the menu that is up (the list farthest to the
 * left on the screen), its rows counted from 0 with the lines between
 * groups: false while no list is up
 */
LOCAL BOOL menu_row( INT row, INT *x, INT *y )
{
	T_DPRECT	r;
	T_WMWIN		w;
	INT		pid, wid, best = 0x7fffffff;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		wid = wm_panel_wid(pid);
		if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) continue;
		if ( ( w.attr & WM_ATTR_POPUP ) == 0 ) continue;
		if ( w.work.left < best ) {
			best = w.work.left;
			*x = w.work.left + ( r.right - r.left ) / 2;
			*y = w.work.top + r.top + 1 + row * wm_menu_row_h() + wm_menu_row_h() / 2;
		}
	}
	return best != 0x7fffffff;
}

LOCAL void home_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y, rh, t, n, sx = 0, sy = 0;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	x = wp.wleft + 200;
	y = wp.wtop + BAR_H + 60;
	rh = wm_menu_row_h();
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 1, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 1, x, y, 0, 0);
	tk_dly_tsk(800);
	/*
	 * on 〈編集〉, the menu's 19th row (閉じる, 戻る to 再読込, アドレス入力 to
	 * ページの中を検索, 印刷 and メディア, 拡大 to 全画面表示, each group after a
	 * line), until its list opens
	 */
	if ( menu_row(18, &x, &y) ) x -= 20;
	hid_ev(HID_EV_MOVE, 0, x + 20, y, 0, 0);
	for ( t = 0; t < 40 && !menu_sub_row(&sx, &sy); t++ ) {
		tk_dly_tsk(100);
		if ( t % 5 == 4 ) hid_ev(HID_EV_MOVE, 0, x + 20 + ( t / 5 ) % 2, y, 0, 0);
	}
	if ( kt_screen() ) (void)kt_shot("/boot/BHOME.PPM");
	if ( menu_sub_row(&sx, &sy) && sx > x + 20 ) {
		/* along the row into the list, then on 〈ホームページに設定〉, its sixth row (after the four of the tray and a line) */
		hid_ev(HID_EV_MOVE, 0, sx, y, 0, 0);
		tk_dly_tsk(200);
		hid_ev(HID_EV_MOVE, 0, sx, sy + 5 * rh, 0, 0);
		tk_dly_tsk(200);
		hid_ev(HID_EV_BTN_DOWN, 0, sx, sy + 5 * rh, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, sx, sy + 5 * rh, 0, 0);
	}
	for ( t = 0, home_set = 0; t < 5000 && home_set == 0; t += 100 ) {
		tk_dly_tsk(100);
		n = read_text(page);
		home_set = ( find_text(brmeta, n, "<p>http://127.0.0.1:18094/next</p>") > 0 );
	}
	tm_printf((UB*)"  row %d, the list's first row at %d,%d: the home page %s\n", rh, sx, sy,
		  home_set ? "set" : "not set");
	(void)ob_del_obj(&win);
}

EXPORT void test_blink_home( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i, n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18094/f", &page) ) return;
	if ( !srv_start(HTTP_PORT + 14) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	home_set = -1;
	KT_ASSERT_EQ(run_browser(&page, "then=http://127.0.0.1:18094/next\nready=" BRREADY "\nquit=30000\n",
				 NULL, home_check), 0);
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT_EQ(home_set, 1);
	n = read_meta(&page);
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The window answers while the engine's thread is held (BROWSER_BLINK=1):
 * by a page whose server never answers ("/hang") and by one whose script
 * never ends ("/busy"). The browser is started without waiting for the
 * page. In each, the right button shows the window's menu (a list is up),
 * and Esc (中止) stops the load, after which the page is shown (the ready
 * file is made). Then, started again on each, Ctrl+E on the one waiting
 * for its server and a double press on the pictogram on the one running
 * its script close the window, and the process ends within a few
 * seconds.
 */
LOCAL ID br_launch( CONST TS_UUID *page, CONST char *lines )
{
	T_OBCRE	c;
	TS_UUID	prog, pu;
	INT	n;
	ER	er;

	(void)fs_unlink(BRREADY);
	knl_memcpy(brarg, page, sizeof(*page));
	n = sizeof(*page);
	brarg[n++] = '\n';
	knl_strcpy(brarg + n, lines);
	n += (INT)knl_strlen(lines) + 1;
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_BROWSER, &prog), E_OK);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = brarg;
	c.argsz = n;
	er = ob_cre_obj(&c, &pu);
	KT_ASSERT_ER(er, E_OK);
	return ( er >= E_OK ) ? knl_prc_of_uuid(&pu) : -1;
}

/* Whether a menu's list is up */
LOCAL BOOL menu_up( void )
{
	T_DPRECT	r;
	T_WMWIN		w;
	INT		pid, wid;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		wid = wm_panel_wid(pid);
		if ( wid > 0 && wm_ref(wid, &w) >= E_OK && ( w.attr & WM_ATTR_POPUP ) != 0 ) return TRUE;
	}
	return FALSE;
}

/*
 * The menu shown and put away, then Esc: whether the page came, stopped.
 * The page's path asked of the server once more than 'before' first: the
 * window object is there as the browser starts, before its window is up
 * and takes the presses, which a slow start (its first renderer) can
 * keep for more than the 2 s stuck_window waits
 */
LOCAL BOOL stuck_menu_stop( CONST TS_UUID *page, CONST char *path, INT before )
{
	T_OBWPOS	wp;
	T_FSTAT		st;
	INT		x, y, i;
	BOOL		up;

	for ( i = 0; i < 300 && seen_count(path) <= before; i++ ) tk_dly_tsk(100);
	tm_printf((UB*)"  %s %s within %d ms\n", path, i < 300 ? "asked for" : "not asked for", i * 100);
	if ( !stuck_window(page, &wp) ) return FALSE;
	x = ( wp.wleft + wp.wright ) / 2;
	y = wp.wtop + 100;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 1, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 1, x, y, 0, 0);
	for ( i = 0, up = FALSE; i < 20 && !up; i++ ) {
		tk_dly_tsk(100);
		up = menu_up();
	}
	tm_printf((UB*)"  the menu %s within %d ms\n", up ? "up" : "not up", i * 100);
	KT_ASSERT(up);
	if ( kt_screen() ) (void)kt_shot("/boot/BSTUCK.PPM");
	/* put away by a press beside it, on the page */
	hid_ev(HID_EV_MOVE, 0, wp.wleft + 8, wp.wbottom - 8, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 8, wp.wbottom - 8, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 8, wp.wbottom - 8, 0, 0);
	tk_dly_tsk(500);
	KT_ASSERT(!menu_up());
	type_key(0x29, 0);			/* Esc */
	for ( i = 0; i < 100 && fs_stat(BRREADY, &st) < EX_OK; i++ ) tk_dly_tsk(100);
	tm_printf((UB*)"  stopped: the page %s within %d ms of Esc\n", i < 100 ? "shown" : "not shown", i * 100);
	return i < 100;
}

/* Whether the browser ended within 'ms' */
LOCAL BOOL ended_within( ID pid, INT ms )
{
	T_PSTS	psts;
	ER	er;

	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, ms);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return FALSE;
	}
	return TRUE;
}

EXPORT void test_blink_stuck( void )
{
	T_FSTAT		st;
	T_OBWPOS	wp;
	TS_UUID		hang, busy, d;
	INT		i, px, py;
	ID		pid;
	UW		t0;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18095/hang", &hang) ) return;
	if ( !make_page("http://127.0.0.1:18095/busy", &busy) ) {
		(void)ob_del_obj(&hang);
		return;
	}
	if ( !srv_start(HTTP_PORT + 15) ) {
		(void)ob_del_obj(&hang);
		(void)ob_del_obj(&busy);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) tk_dly_tsk(100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */

	/* the server never answers: the menu, then 中止 */
	i = seen_count("/hang");
	pid = br_launch(&hang, "ready=" BRREADY "\nquit=4000\n");
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(stuck_menu_stop(&hang, "/hang", i));
		KT_ASSERT(ended_within(pid, 20000));
	}
	/* the script never ends: the menu, then 中止 */
	i = seen_count("/busy");
	pid = br_launch(&busy, "ready=" BRREADY "\nquit=4000\n");
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(stuck_menu_stop(&busy, "/busy", i));
		KT_ASSERT(ended_within(pid, 20000));
	}
	/* the server never answers: Ctrl+E */
	pid = br_launch(&hang, "quit=60000\n");
	KT_ASSERT(pid > 0);
	if ( pid > 0 && stuck_window(&hang, &wp) ) {
		hid_ev(HID_EV_MOVE, 0, wp.wleft + 40, wp.wtop + 40, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 40, wp.wtop + 40, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 40, wp.wtop + 40, 0, 0);
		tk_dly_tsk(300);
		t0 = lag_now();
		type_key(0x08, 0x01);		/* Ctrl+E */
		KT_ASSERT(ended_within(pid, 8000));
		tm_printf((UB*)"  Ctrl+E: ended in %d ms\n", (INT)( lag_now() - t0 ));
	}
	/* the script never ends: a double press on the pictogram */
	pid = br_launch(&busy, "quit=60000\n");
	KT_ASSERT(pid > 0);
	if ( pid > 0 && stuck_window(&busy, &wp) ) {
		px = wp.left + 20;
		py = wp.top + 14;
		t0 = lag_now();
		hid_ev(HID_EV_MOVE, 0, px, py, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, px, py, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, px, py, 0, 0);
		tk_dly_tsk(100);
		hid_ev(HID_EV_BTN_DOWN, 0, px, py, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, px, py, 0, 0);
		KT_ASSERT(ended_within(pid, 8000));
		tm_printf((UB*)"  pictogram: ended in %d ms\n", (INT)( lag_now() - t0 ));
	}
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&hang), E_OK);
	KT_ASSERT_ER(ob_del_obj(&busy), E_OK);
}

/*
 * The tool panel (BROWSER_BLINK=1), worked with the pointer and the keys
 * as a user works it: a small framed window subordinate to the page's
 * window above it, with the switches ← → ↻ × and the address field.
 * The field pressed, Ctrl+A and an address typed, Enter goes there
 * ("/next"); ← goes back ("/f" again), → forward ("/next" again) and ↻
 * loads it once more. After the page's window is pressed (it comes to the
 * front), the panel is still just in front of it. The screen is taken
 * with the address typed.
 */
LOCAL INT	tool_ok = 0, tool_z = -1;

/* The window at this outer corner that is not 'not' */
LOCAL BOOL window_at( INT left, INT top, CONST TS_UUID *not, TS_UUID *win, T_OBWPOS *wp )
{
	TS_UUID	*list;
	INT	cnt, i;
	SZ	asz = 0;
	ID	k;
	BOOL	found = FALSE;

	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, OB_S_WINDOW, &list) ) < 0 ) return FALSE;
	for ( i = 0; i < cnt && !found; i++ ) {
		if ( ts_uuid_cmp(&list[i], not) == 0 ) continue;
		k = ob_opn_obj(&list[i], OB_OP_READ);
		if ( k <= 0 ) continue;
		knl_memset(wp, 0, sizeof(*wp));
		(void)ob_rea_rec(k, OB_WR_PLACE, 0, wp, sizeof(*wp), &asz);
		ob_cls_obj(k);
		if ( wp->left == left && wp->top == top ) {
			*win = list[i];
			found = TRUE;
		}
	}
	Kfree(list);
	return found;
}

LOCAL void type_text( CONST char *s )
{
	for ( ; *s != '\0'; s++ ) {
		char	c = *s;

		if ( c >= 'a' && c <= 'z' ) type_key(0x04 + ( c - 'a' ), 0);
		else if ( c >= '1' && c <= '9' ) type_key(0x1E + ( c - '1' ), 0);
		else if ( c == '0' ) type_key(0x27, 0);
		else if ( c == '.' ) type_key(0x37, 0);
		else if ( c == '/' ) type_key(0x38, 0);
		else if ( c == ':' ) type_key(0x34, 0);		/* the JIS keyboard's ':' */
	}
}

LOCAL void tool_check( CONST TS_UUID *page )
{
	TS_UUID		win, tool;
	T_OBWPOS	wp, tp;
	SZ		asz = 0;
	ID		k;
	INT		top, sx, sy, t, step = 0;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	top = wp.top - ( 48 + 8 );
	if ( top < 30 ) top = 30;
	if ( !window_at(wp.left, top, &win, &tool, &tp) ) {
		tm_printf((UB*)"  no tool panel at %d,%d\n", wp.left, top);
		(void)ob_del_obj(&win);
		return;
	}
	tm_printf((UB*)"  tool panel at %d,%d, work area %d,%d-%d,%d\n", tp.left, tp.top, tp.wleft, tp.wtop,
		  tp.wright, tp.wbottom);
	sy = ( tp.wtop + tp.wbottom ) / 2;

	/* the field: the whole address taken, another typed, Enter */
	hid_ev(HID_EV_MOVE, 0, tp.wleft + 300, sy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, tp.wleft + 300, sy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, tp.wleft + 300, sy, 0, 0);
	tk_dly_tsk(300);
	type_key(0x04, HID_MOD_LCTRL);
	type_text("127.0.0.1:18088/next");
	tk_dly_tsk(300);
	if ( kt_screen() ) (void)kt_shot("/boot/BTOOL.PPM");
	type_key(0x28, 0);
	if ( asked_for("/next", 8000) ) step = 1;
	tm_printf((UB*)"  typed and gone: %s\n", step >= 1 ? "/next" : "(nothing)");

	/* ←, →, ↻: the switches 32 apart from 6 in */
	tk_dly_tsk(1500);
	sx = tp.wleft + 6 + 14;
	hid_ev(HID_EV_MOVE, 0, sx, sy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, sx, sy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, sx, sy, 0, 0);
	for ( t = 0; t < 8000 && seen_count("/f") < 2; t += 100 ) tk_dly_tsk(100);
	if ( step == 1 && seen_count("/f") == 2 ) step = 2;
	tk_dly_tsk(1500);
	sx = tp.wleft + 6 + 32 + 14;
	hid_ev(HID_EV_MOVE, 0, sx, sy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, sx, sy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, sx, sy, 0, 0);
	for ( t = 0; t < 8000 && seen_count("/next") < 2; t += 100 ) tk_dly_tsk(100);
	if ( step == 2 && seen_count("/next") == 2 ) step = 3;
	tk_dly_tsk(1500);
	sx = tp.wleft + 6 + 64 + 14;
	hid_ev(HID_EV_MOVE, 0, sx, sy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, sx, sy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, sx, sy, 0, 0);
	for ( t = 0; t < 8000 && seen_count("/next") < 3; t += 100 ) tk_dly_tsk(100);
	if ( step == 3 && seen_count("/next") == 3 ) step = 4;
	tm_printf((UB*)"  back, forward, reload: step %d, \"/f\" %d, \"/next\" %d\n", step, seen_count("/f"),
		  seen_count("/next"));
	tool_ok = step;

	/* the page's window pressed: it comes to the front, and the panel stays just in front of it */
	tk_dly_tsk(1500);
	hid_ev(HID_EV_MOVE, 0, wp.wleft + 400, wp.wtop + 300, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 400, wp.wtop + 300, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 400, wp.wtop + 300, 0, 0);
	tk_dly_tsk(500);
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k > 0 ) {
		(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
		ob_cls_obj(k);
	}
	k = ob_opn_obj(&tool, OB_OP_READ);
	if ( k > 0 ) {
		(void)ob_rea_rec(k, OB_WR_PLACE, 0, &tp, sizeof(tp), &asz);
		ob_cls_obj(k);
	}
	tm_printf((UB*)"  the page's window z %d, the panel's z %d\n", wp.z, tp.z);
	tool_z = ( tp.z == wp.z - 1 ) ? 1 : 0;
	(void)ob_del_obj(&win);
}

EXPORT void test_blink_tool( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18088/f", &page) ) return;
	if ( !srv_start(HTTP_PORT + 8) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	tool_ok = 0;
	tool_z = -1;
	KT_ASSERT_EQ(run_browser(&page, "trace\nready=" BRREADY "\nquit=60000\n", NULL, tool_check), 0);
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT_EQ(tool_ok, 4);
	KT_ASSERT_EQ(tool_z, 1);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * 印刷 (BROWSER_BLINK=1): "/pr" calls window.print(); the browser lays
 * the page out on A4 and asks the desktop, whose 印刷設定 panel is
 * answered with Enter (印刷). The browser writes what 印刷 came to
 * ("print=" line): one page, the desktop's answer E_OK, and the runs
 * of letters printed as letters (the heading's and the paragraph's).
 */
#define PRINTED		"/tmp/PRINT.TXT"

LOCAL void print_check( CONST TS_UUID *page )
{
	(void)page;
	tk_dly_tsk(5000);
	type_key(0x28, 0);		/* 印刷 */
	tk_dly_tsk(5000);
}

EXPORT void test_blink_print( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	char	b[32];
	INT	n, fd;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18122/pr", &page) ) return;
	if ( !srv_start(HTTP_PORT + 42) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(PRINTED);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=16000\nprint=" PRINTED "\n", NULL,
					 print_check), 0);
		desk_down();
	}
	srv_end();
	b[0] = '\0';
	fd = fs_open(PRINTED, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, b, sizeof(b) - 1);
		(void)fs_close(fd);
		b[( n > 0 ) ? n : 0] = '\0';
	}
	tm_printf((UB *)"  printed: %s", b);
	KT_ASSERT(b[0] == '1' && b[1] == ' ' && b[2] == '0');
	for ( fd = 0, n = 4; b[3] == ' ' && b[n] >= '0' && b[n] <= '9'; n++ ) fd = fd * 10 + ( b[n] - '0' );
	KT_ASSERT(fd >= 2);			/* the heading and the paragraph kept as letters */
	(void)fs_unlink(PRINTED);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"pr done 1\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Windows pages open (BROWSER_BLINK=1): the four buttons of "/win"
 * pressed in turn. A window with its opener is a page of the same
 * browser in a window of its own: the opener reads its title, it answers
 * a message, its field takes あい typed in romaji through the kana-kanji
 * converter, and closed by the opener it is closed. A document's
 * picture-in-picture window is as large as asked and takes an element of
 * the opener's. A window with no opener is a browser of its own, which
 * writes its title to BRTAPART when it ends. The video enters its
 * picture-in-picture window, a window of the browser's that shows its
 * frames, and leaves it.
 */
#define BRTAPART	"/tmp/BRTAPT.TXT"

LOCAL INT	win_video;	/* the video's colour seen in its window, at points */

/*
 * Up to ms for a window whose title has w in it (is w, with whole) to be up: its number, 0
 * when none came. What a test presses or types in it waits for it so,
 * not for a time
 */
LOCAL INT window_titled( CONST char *w, BOOL whole, INT ms )
{
	INT	wl[64], nw, q;
	char	tt[96];

	for ( ; ms > 0; ms -= 100 ) {
		nw = wm_list(wl, 64);
		if ( nw > 64 ) nw = 64;
		for ( q = 0; q < nw; q++ ) {
			tt[0] = '\0';
			(void)wm_title(wl[q], tt, sizeof(tt));
			if ( whole ? knl_strcmp(tt, w) == 0 : find_text(tt, (INT)knl_strlen(tt), w) >= 0 ) return wl[q];
		}
		tk_dly_tsk(100);
	}
	return 0;
}

LOCAL void win_check( CONST TS_UUID *page )
{
	static CONST T_OBWPOS screen_at;	/* points of the screen, from its top left */
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i, x, y;

	win_video = 0;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	if ( !title_came(&win, "win", 15000) ) not_came("the page's title");
	for ( i = 0; i < 4; i++ ) {
		x = wp.wleft + 680;
		y = wp.wtop + BAR_H + 40 + 60 * i;
		hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
		if ( i == 0 ) {
			/*
			 * The window opened, down and right of the page's: its
			 * field (the whole of its page) pressed, and 日本語 typed
			 * in romaji, committed with Enter
			 */
			if ( window_titled("child", FALSE, 20000) == 0 ) not_came("the window the page opened");
			x = wp.left + 40 + 140;
			y = wp.top + 40 + 110;
			/* its first drawing: the field's white where it is pressed */
			(void)px_wait1(&screen_at, x, y - BAR_H, 0xFFFFFF, 8, SCREEN_WAIT, "the window's field");
			hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
			hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
			hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
			tk_dly_tsk(500);
			(void)wm_msg_mode(WM_MODE_ROMAN);
			type_key(0x04, 0);
			type_key(0x0C, 0);
			type_key(0x28, 0);
			tk_dly_tsk(300);
			(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
			if ( !title_came(&win, "closed=", 20000) ) not_came("the window's answer");
			continue;
		}
		if ( i == 1 ) {
			if ( !title_came(&win, "pipwin=", 20000) ) not_came("the picture-in-picture window");
			continue;
		}
		if ( i == 2 ) {
			/*
			 * The video's window, the third the page opened, a little
			 * down and right of the page's window: the video's colour
			 * there while it is open, looked for until it is drawn
			 */
			if ( !title_came(&win, "vpip=", 20000) ) not_came("the video's picture-in-picture");
			for ( k = 0; k < 50 && win_video < 40; k++ ) {
				win_video = 0;
				for ( y = wp.top + 80; y < wp.top + 80 + 120; y += 4 ) {
					for ( x = wp.left + 80; x < wp.left + 80 + 100; x += 4 ) {
						if ( near_rgb(screen_px(x, y), 0x20C040, 24) ) win_video++;
					}
				}
				if ( win_video < 40 ) tk_dly_tsk(100);
			}
			tm_printf((UB*)"  the video's window: its colour at %d points\n", win_video);
			{
				/* the windows from front to back, for when it is not seen */
				INT	wl[8], nw = wm_list(wl, 8), q;
				char	tt[48];
				T_WMWIN	wr;

				for ( q = 0; q < nw; q++ ) {
					tt[0] = '\0';
					(void)wm_title(wl[q], tt, sizeof(tt));
					if ( wm_ref(wl[q], &wr) >= E_OK ) {
						tm_printf((UB*)"  window %d from the front: %s at %d,%d, attr %x\n", q, tt,
							  wr.outer.left, wr.outer.top, wr.attr);
					}
				}
			}
			if ( !title_came(&win, "vleft=", 20000) ) not_came("the video back in the page");
			continue;
		}
		if ( !title_came(&win, "apart=", 20000) ) not_came("the window asked for apart");
	}
}

EXPORT void test_blink_windows( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i, fd;
	char	t[64];

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18135/win", &page) ) return;
	if ( !srv_start(HTTP_PORT + 55) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRTAPART);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=apart=\nquit=150000\napart=title=" BRTAPART
					 "\napart=quit=6000\n", NULL, win_check), 0);
		/* the browser of its own, ended by its quit= */
		for ( i = 0; i < 150 && fs_stat(BRTAPART, &st) < EX_OK; i++ ) tk_dly_tsk(100);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "open=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "child=child") > 0);
	KT_ASSERT(find_text(brmeta, n, "msg=pong") > 0);
	KT_ASSERT(find_text(brmeta, n, "closed=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "ime=ai") > 0);
	KT_ASSERT(find_text(brmeta, n, "enter=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "pip=200x150,1,true") > 0);
	KT_ASSERT(find_text(brmeta, n, "pipwin=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "apart=null") > 0);
	KT_ASSERT(find_text(brmeta, n, "vpip=64x60,true") > 0);
	KT_ASSERT(find_text(brmeta, n, "vleft=yes") > 0);
	KT_ASSERT(win_video >= 40);
	knl_memset(t, 0, sizeof(t));
	fd = fs_open(BRTAPART, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		(void)fs_read(fd, t, sizeof(t) - 1);
		(void)fs_close(fd);
	}
	tm_printf((UB*)"  the browser of its own: title %s\n", t);
	KT_ASSERT(knl_strcmp(t, "apart") == 0);
	(void)fs_unlink(BRTAPART);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A window a page opened has an address field of its own: it says where the
 * window really is, follows pushState, and Ctrl+L, an address and Enter go
 * there, in that window.
 */
#define BRTADDR	"/tmp/BRADDR.TXT"

LOCAL void subaddr_check( CONST TS_UUID *page )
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
	x = wp.wleft + 200;
	y = wp.wtop + BAR_H + 100;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	/* the window opened, its page shown (its title, "b") and moved on (pushState) */
	x = window_titled("b", TRUE, 20000);
	if ( x == 0 ) {
		not_came("the window the page opened");
	} else {
		(void)wm_focus(x);
	}
	if ( !asked_for("/sbb", 15000) ) not_came("its page");
	tk_dly_tsk(300);		/* its field drawn */
	type_key(0x0F, HID_MOD_LCTRL);	/* Ctrl+L */
	tk_dly_tsk(300);
	type_text("http://127.0.0.1:18202/sbe");
	tk_dly_tsk(300);
	type_key(0x28, 0);
	if ( !asked_for("/sbe", 15000) ) not_came("the address typed");
	tk_dly_tsk(500);		/* its address said (addr=) */
}

EXPORT void test_blink_subaddr( void )
{
	static char	got[1024];
	T_FSTAT		st;
	TS_UUID		page;
	INT		fd, n = 0;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18202/sba", &page) ) return;
	if ( !srv_start(18202) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRTADDR);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\naddr=" BRTADDR "\n", "/boot/BSUBADDR.PPM", subaddr_check), 0);
		desk_down();
	}
	srv_end();
	fd = fs_open(BRTADDR, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, got, sizeof(got) - 1);
		(void)fs_close(fd);
	}
	if ( n < 0 ) n = 0;
	got[n] = '\0';
	tm_printf((UB *)"  the addresses shown: %s\n", got);
	KT_ASSERT(find_text(got, n, "/sbb2") > 0);
	KT_ASSERT(find_text(got, n, "/sbe") > 0);
	(void)fs_unlink(BRTADDR);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * PDF (BROWSER_BLINK=1): "/hello.pdf" is shown as the page of its one page
 * drawn by PDFium (its name the title, white on the grey ground), and
 * "/pdfp" (see page_pdfp) is told the browser shows PDF, and shows the
 * PDF in an iframe.
 */
LOCAL INT	pdf_white = -1, pdf_grey = -1;

/* Whether the PDF's page and its ground are both drawn (as asserted) */
LOCAL BOOL pdf_drawn( void *arg )
{
	CONST T_OBWPOS	*wp = (CONST T_OBWPOS *)arg;

	pdf_white = count_px(wp, 0xFFFFFF, 4, 4);
	pdf_grey = count_px(wp, 0x525659, 4, 4);
	return (BOOL)( pdf_white > 1000 && pdf_grey > 1000 );
}

LOCAL void pdf_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		t;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	t = screen_wait(pdf_drawn, &wp, SCREEN_WAIT);
	tm_printf((UB*)"  the PDF's page %d, its ground %d pixels (%d ms)\n", pdf_white, pdf_grey,
		  ( t < 0 ) ? SCREEN_WAIT : t);
}

EXPORT void test_blink_pdf( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18157/hello.pdf", &page) ) return;
	if ( !make_page("http://127.0.0.1:18157/pdfp", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 77) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=hello.pdf\nquit=60000\n", NULL, pdf_check), 0);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "hello.pdf") > 0);
	KT_ASSERT(pdf_white > 1000);
	KT_ASSERT(pdf_grey > 1000);
	KT_ASSERT_EQ(run_browser(&page2, "ready=" BRREADY "\nquitwhen=pdfp true 5 2 PDF Viewer application/pdf\n"
				 "quitwhen=frame:1\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "pdfp true 5 2 PDF Viewer application/pdf") > 0);
	KT_ASSERT(find_text(brmeta, n, "frame:1") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
}

/*
 * The session history of a single-page application (BROWSER_BLINK=1):
 * "/spa" (see page_spa). The keys go back and forward through the entries
 * the page's pushState and fragment made, the page's navigation.back() and
 * history.go() do too, and going back to an entry of another document
 * fetches it and gives it its state and scroll again. The address field
 * follows each move ("addr=").
 */
#define BRADDR	"/tmp/BRADDR.TXT"

LOCAL INT	addr_n;
LOCAL char	addr_text[2048];

LOCAL void read_addrs( void )
{
	INT	fd = fs_open(BRADDR, O_RDONLY);

	addr_n = 0;
	addr_text[0] = '\0';
	if ( fd < 0 ) return;
	addr_n = fs_read(fd, addr_text, sizeof(addr_text) - 1);
	if ( addr_n < 0 ) addr_n = 0;
	addr_text[addr_n] = '\0';
	(void)fs_close(fd);
	tm_printf((UB *)"  addresses shown:\n%s", addr_text);
}

LOCAL void spa_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(2000);
	/* a press on the page: its window takes the keys */
	hid_ev(HID_EV_MOVE, 0, wp.wleft + 300, wp.wtop + BAR_H + 200, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 300, wp.wtop + BAR_H + 200, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 300, wp.wtop + BAR_H + 200, 0, 0);
	tk_dly_tsk(1000);
	type_key(0x50, 0x04);		/* Alt+Left: from "#h" back to "/spa/two" */
	tk_dly_tsk(1500);
	type_key(0x50, 0x04);		/* Alt+Left: "/spa/one" */
	tk_dly_tsk(1500);
	type_key(0x4F, 0x04);		/* Alt+Right: "/spa/two" */
	tk_dly_tsk(1500);
}

EXPORT void test_blink_spa( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18151/spa", &page) ) return;
	if ( !srv_start(HTTP_PORT + 71) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRADDR);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "trace\nready=" BRREADY "\nquit=24000\naddr=" BRADDR "\n", NULL, spa_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	read_addrs();
	KT_ASSERT(find_text(brmeta, n, "len0=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "len2=3") > 0);
	KT_ASSERT(find_text(brmeta, n, "len=4") > 0);
	KT_ASSERT(find_text(brmeta, n, "hc=2") > 0);
	KT_ASSERT(find_text(brmeta, n, "p1=/spa/two:null") > 0);
	KT_ASSERT(find_text(brmeta, n, "p2=/spa/two:{\"n\":2}") > 0);
	KT_ASSERT(find_text(brmeta, n, "p3=/spa/one:{\"n\":1}") > 0);
	KT_ASSERT(find_text(brmeta, n, "p4=/spa/two:{\"n\":2}") > 0);
	KT_ASSERT(find_text(brmeta, n, "p5=/spa/one:{\"n\":1}") > 0);
	KT_ASSERT(find_text(brmeta, n, "p6=/spa:{\"n\":0}") > 0);
	KT_ASSERT(find_text(brmeta, n, "spb=2") > 0);
	KT_ASSERT(find_text(brmeta, n, "rt=back_forward") > 0);
	KT_ASSERT(find_text(brmeta, n, "rs={\"n\":0}") > 0);
	KT_ASSERT(find_text(brmeta, n, "ry=1200") > 0);
	KT_ASSERT(find_text(brmeta, n, "ne=2 nf=true ni=0") > 0);
	KT_ASSERT(find_text(addr_text, addr_n, "/spa/one\n") >= 0);
	KT_ASSERT(find_text(addr_text, addr_n, "/spa/two#h\n") >= 0);
	KT_ASSERT(find_text(addr_text, addr_n, "/spb\n") >= 0);
	KT_ASSERT(find_text(addr_text, addr_n, "/spb\nhttp://127.0.0.1:18151/spa\n") >= 0);
	(void)fs_unlink(BRADDR);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * What a user of a browser does with it (BROWSER_BLINK=1): "/ui" (see
 * page_ui). The pointer over the link puts its address on the message
 * line ("addr=" writes it after "> "); the right button on the box is the
 * page's; Ctrl and + zoom to 110 % and Ctrl and 0 back; Ctrl+A, Ctrl+C,
 * a press in the field and Ctrl+V copy the page's text there through the
 * tray; the button takes the page to full screen and Esc out; Ctrl and a
 * press on the link opens it in a browser of its own (which writes its
 * title to BRTAPART); F5 is held once by beforeunload and then let go.
 */
LOCAL void ui_click( INT x, INT y, UINT button, UINT mods )
{
	hid_ev(HID_EV_MOVE, 0, x, y, mods, 0);
	hid_ev(HID_EV_BTN_DOWN, button, x, y, mods, 0);
	hid_ev(HID_EV_BTN_UP, button, x, y, mods, 0);
}

/*
 * The panel the page's window put up (more than 'was' up) answered with a
 * key, and waited for to go. The keys go to the window that has the focus:
 * the browser of its own may take it from the page's window while its own
 * window comes up, so the page's window is given the focus before each
 * key, and the key is given again while the panel stays up.
 */
LOCAL void ui_panel_answer( CONST TS_UUID *win, INT was, UINT key )
{
	INT	t, i;

	for ( t = 0; t < SCREEN_WAIT && panels_up() > was; t += 300 + 5000 ) {
		(void)wm_focus(wm_obj_wid(win));
		tk_dly_tsk(300);					/* the focus taken */
		type_key(key, 0);
		for ( i = 0; i < 50 && panels_up() > was; i++ ) tk_dly_tsk(100);
	}
	if ( panels_up() > was ) tm_printf((UB *)"  the panel did not go\n");
}

LOCAL void ui_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x0, y0;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	x0 = wp.wleft;
	y0 = wp.wtop + BAR_H;
	/* each step waits for what the page says of the one before (its title), a panel, or a page asked for */
	if ( !title_came(&win, "fe=", 15000) ) not_came("the page");
	hid_ev(HID_EV_MOVE, 0, x0 + 110, y0 + 25, 0, 0);		/* over the link */
	if ( !msg_came("/ui/next", 10000) ) not_came("the link's address on the message line");
	ui_click(x0 + 110, y0 + 80, 1, 0);				/* the box's contextmenu */
	if ( !title_came(&win, "ctx=1", 10000) ) not_came("ctx=1");
	type_key(0x2E, 0x01);						/* Ctrl+= : 110 % */
	if ( !title_came(&win, "1.1", 10000) ) not_came("110 %");
	type_key(0x27, 0x01);						/* Ctrl+0 : 100 % */
	if ( !title_came(&win, "1.100000023841858,1", 10000) ) not_came("100 %");
	ui_click(x0 + 300, y0 + 300, 0, 0);				/* the page, not a field */
	tk_dly_tsk(300);
	type_key(0x04, 0x01);						/* Ctrl+A */
	tk_dly_tsk(300);
	type_key(0x06, 0x01);						/* Ctrl+C */
	tk_dly_tsk(500);
	ui_click(x0 + 110, y0 + 240, 0, 0);				/* the field */
	tk_dly_tsk(300);
	type_key(0x19, 0x01);						/* Ctrl+V */
	if ( !title_came(&win, "copy_me", 10000) ) not_came("the text pasted");
	ui_click(x0 + 70, y0 + 140, 0, 0);				/* full screen */
	if ( !title_came(&win, "fs=", 10000) ) not_came("full screen");
	tk_dly_tsk(500);						/* the screen drawn so */
	type_key(0x29, 0);						/* Esc */
	if ( !title_came(&win, "fx=", 10000) ) not_came("full screen left");
	hid_ev(HID_EV_KEY_DOWN, 0xE0, 0, 0, 0x01, 0);			/* Ctrl held, and the link pressed */
	ui_click(x0 + 110, y0 + 25, 0, 0x01);
	hid_ev(HID_EV_KEY_UP, 0xE0, 0, 0, 0, 0);
	/*
	 * The browser of its own opens the link (its window, titled by the
	 * page, up); it ends by itself later (its apart=quit=). The keys go
	 * to the page's window again
	 */
	if ( !asked_for("/ui/next", 20000) ) not_came("the link in a browser of its own");
	if ( window_titled("uinext", FALSE, 20000) == 0 ) not_came("the window of the browser of its own");
	(void)wm_focus(wm_obj_wid(&win));
	tk_dly_tsk(300);						/* the focus taken */
	k = panels_up();
	type_key(0x3E, 0);						/* F5: held */
	if ( panel_came(k, SCREEN_WAIT) ) {
		ui_panel_answer(&win, k, 0x29);				/* 取消 */
	} else {
		not_came("the panel of beforeunload");
	}
	/* the panel gone, the keys may have gone to the browser of its own (still up): the page's window again */
	(void)wm_focus(wm_obj_wid(&win));
	tk_dly_tsk(300);						/* the focus taken */
	type_key(0x3E, 0);						/* F5 */
	if ( panel_came(k, SCREEN_WAIT) ) {
		ui_panel_answer(&win, k, 0x28);				/* 了解: loaded again */
	} else {
		not_came("the panel of beforeunload, again");
	}
	if ( !title_came(&win, "nt=reload", SCREEN_WAIT) ) not_came("the page loaded again");
}

EXPORT void test_blink_ui( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i, fd;
	char	apart[160];

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18152/ui", &page) ) return;
	if ( !srv_start(HTTP_PORT + 72) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRADDR);
	(void)fs_unlink(BRTAPART);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "trace\nready=" BRREADY "\nquitwhen=fe=true\nquitwhen=ctx=1\n"
					 "quitwhen=dpr=1.100000023841858,1\nquitwhen=copy_me\nquitwhen=fs=in:true:true\n"
					 "quitwhen=fx=out:true\nquitwhen=bu=2\nquitwhen=nt=reload\nquit=300000\naddr=" BRADDR "\napart=title=" BRTAPART
					 "\napart=quit=4000\n", "/boot/BRUI.PPM", ui_check), 0);
		for ( i = 0; i < 100 && fs_stat(BRTAPART, &st) < EX_OK; i++ ) tk_dly_tsk(100);
		desk_down();
	}
	srv_end();
	n = read_title();
	read_addrs();
	KT_ASSERT(find_text(brmeta, n, "fe=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "ctx=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "dpr=1.100000023841858,1") > 0);
	KT_ASSERT(find_text(brmeta, n, "copy_me") > 0);
	KT_ASSERT(find_text(brmeta, n, "fs=in:true:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "fx=out:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "bu=2") > 0);
	KT_ASSERT(find_text(brmeta, n, "nt=reload") > 0);
	KT_ASSERT(find_text(addr_text, addr_n, "> http://127.0.0.1:18152/ui/next") >= 0);
	apart[0] = '\0';
	fd = fs_open(BRTAPART, O_RDONLY);
	if ( fd >= 0 ) {
		INT got = fs_read(fd, apart, sizeof(apart) - 1);

		apart[got > 0 ? got : 0] = '\0';
		(void)fs_close(fd);
	}
	tm_printf((UB *)"  the browser of its own: %s\n", apart);
	KT_ASSERT(find_text(apart, (INT)knl_strlen(apart), "uinext") >= 0);
	(void)fs_unlink(BRADDR);
	(void)fs_unlink(BRTAPART);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * What showing a page costs (BROWSER_BLINK=1). "/fr" is opened three
 * times: drawn whole each time and copied into the window
 * ("draw=copy"), drawn where it changed into the surface the system maps
 * into the process, and the same with each view compared to the whole
 * view painted again ("check="). In each, three spells: the box changing
 * colour every 100 ms for 3 s, the caret blinking in the field for 3 s
 * (the box stopped), and the wheel turned eight notches. F12 makes the
 * browser print what its drawing took in the spell ("stat"); the test
 * prints what the window manager built and the display was sent. No
 * compared pixel may differ, and building the box and the caret drawn
 * where they changed must take less than a quarter of building them
 * drawn whole.
 */
#define BRCHECK		"/tmp/BRCHECK.TXT"
#define FRAME_RUNS	3

typedef struct {
	UD	builds, kpx, sent;
} SPELL;

LOCAL SPELL	frame_sp[FRAME_RUNS][3];
LOCAL INT	frame_run;

LOCAL void spell_end( CONST char *name, SPELL *sp, CONST T_WMSTAT *w0, CONST T_DISPSTAT *d0 )
{
	T_WMSTAT	w;
	T_DISPSTAT	d;

	type_key(0x45, 0);		/* F12: the browser says what the spell took */
	tk_dly_tsk(300);
	(void)wm_stat(&w);
	(void)ts_disp_stat(&d);
	sp->builds = w.composites - w0->composites;
	sp->kpx = ( w.pixels - w0->pixels ) / 1000;
	sp->sent = ( d.pixels - d0->pixels ) / 1000;
	tm_printf((UB*)"  %s: %ld builds, %ld kpx built, %ld kpx sent\n", name, sp->builds, sp->kpx, sp->sent);
}

LOCAL void spell_begin( T_WMSTAT *w0, T_DISPSTAT *d0 )
{
	type_key(0x45, 0);		/* F12: what came before is put aside */
	tk_dly_tsk(300);
	(void)wm_stat(w0);
	(void)ts_disp_stat(d0);
}

LOCAL void frame_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	T_WMSTAT	w0;
	T_DISPSTAT	d0;
	SZ		asz = 0;
	SPELL		*sp = frame_sp[frame_run];
	ID		k;
	INT		i, fx, fy, px, py;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	fx = wp.wleft + 100;
	fy = wp.wtop + 55;
	px = wp.wleft + 400;
	py = wp.wtop + 300;

	/*
	 * The window given the input by a press on its title band (a press on
	 * the page would stop the box), and what loading the page took put
	 * aside, before the first spell
	 */
	tk_dly_tsk(1000);
	hid_ev(HID_EV_MOVE, 0, px, wp.top + 12, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, px, wp.top + 12, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, px, wp.top + 12, 0, 0);
	tk_dly_tsk(500);
	type_key(0x45, 0);
	tk_dly_tsk(1000);
	spell_begin(&w0, &d0);
	tk_dly_tsk(3000);
	spell_end("the box changing for 3 s", &sp[0], &w0, &d0);

	hid_ev(HID_EV_MOVE, 0, fx, fy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, fx, fy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, fx, fy, 0, 0);
	tk_dly_tsk(1000);
	spell_begin(&w0, &d0);
	tk_dly_tsk(3000);
	spell_end("the caret blinking for 3 s", &sp[1], &w0, &d0);

	hid_ev(HID_EV_MOVE, 0, px, py, 0, 0);
	tk_dly_tsk(500);
	spell_begin(&w0, &d0);
	for ( i = 0; i < 8; i++ ) {
		hid_ev(HID_EV_WHEEL, HID_WHEEL_V, px, py, 0, -1);
		tk_dly_tsk(400);
	}
	spell_end("the wheel turned 8 notches", &sp[2], &w0, &d0);
	(void)ob_del_obj(&win);
}

EXPORT void test_blink_frame( void )
{
	static CONST char *CONST lines[FRAME_RUNS] = {
		"stat\ndraw=copy\nready=" BRREADY "\nquit=90000\n",
		"stat\nready=" BRREADY "\nquit=90000\n",
		"stat\ncheck=" BRCHECK "\nready=" BRREADY "\nquit=90000\n",
	};
	static CONST char *CONST say[FRAME_RUNS] = {
		"drawn whole and copied in", "drawn where it changed into the surface", "the same, each view compared"
	};
	T_FSTAT	st;
	TS_UUID	page, d;
	char	url[48], b[64];
	INT	i, fd, n, views = -1, bad = -1;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	(void)fs_unlink(BRCHECK);
	knl_memset(frame_sp, 0, sizeof(frame_sp));
	/* the tests keep it off, and the window manager builds the whole screen while it was never laid */
	wm_show_pointer(TRUE);
	for ( frame_run = 0; frame_run < FRAME_RUNS; frame_run++ ) {
		tm_sprintf((UB *)url, (UB *)"http://127.0.0.1:%d/fr", HTTP_PORT + 20 + frame_run);
		if ( !make_page(url, &page) ) break;
		if ( !srv_start((UH)( HTTP_PORT + 20 + frame_run )) ) {
			(void)ob_del_obj(&page);
			break;
		}
		tm_printf((UB*)"  %s:\n", say[frame_run]);
		KT_ASSERT_EQ(run_browser(&page, lines[frame_run], NULL, frame_check), 0);
		srv_end();
		KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	}
	wm_show_pointer(FALSE);
	dt_quit();
	wm_update();
	KT_ASSERT_EQ(frame_run, FRAME_RUNS);

	fd = fs_open(BRCHECK, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, b, sizeof(b) - 1);
		(void)fs_close(fd);
		if ( n > 0 ) {
			b[n] = '\0';
			for ( views = 0, i = 0; b[i] >= '0' && b[i] <= '9'; i++ ) views = views * 10 + ( b[i] - '0' );
			if ( b[i] == ' ' ) i++;
			for ( bad = 0; b[i] >= '0' && b[i] <= '9'; i++ ) bad = bad * 10 + ( b[i] - '0' );
		}
	}
	(void)fs_unlink(BRCHECK);
	tm_printf((UB*)"  views compared with the whole view: %d, pixels that differed: %d\n", views, bad);
	KT_ASSERT(views > 0);
	KT_ASSERT_EQ(bad, 0);
	KT_ASSERT(frame_sp[1][0].kpx * 4 < frame_sp[0][0].kpx);
	KT_ASSERT(frame_sp[1][1].kpx * 4 < frame_sp[0][1].kpx);
}

#else
EXPORT void test_blink_print( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_subaddr( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_windows( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_spa( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_ui( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_pdf( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_hide( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_menu( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_home( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_stuck( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_tool( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_frame( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
