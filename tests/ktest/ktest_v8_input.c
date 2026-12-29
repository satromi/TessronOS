/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_input.c
 *	Keys, the pointer and the input method given to a page, scrolling,
 *	dialogs, the clipboard, drag and drop, files chosen, spelling and
 *	the search in the page.
 */

#include "ktest_v8_int.h"

/*
 * The pages of test_blink_input: a field in a form that goes to "/r",
 * and "/r", a page taller than the window, red at its top and blue under
 * that
 */
LOCAL CONST char page_form[] =
	"<!DOCTYPE html><html><head><title>form</title></head><body style=\"margin:0\">"
	"<form action=\"/r\"><input id=\"q\" name=\"q\" "
	"style=\"position:absolute;left:40px;top:100px;width:300px;height:30px\"></form></body></html>";
LOCAL CONST char page_tall[] =
	"<!DOCTYPE html><html><head><title>result</title></head><body style=\"margin:0\">"
	"<a href=\"/r?blank\" target=\"_blank\" style=\"position:absolute;left:300px;top:20px;"
	"width:200px;height:40px;background:#fff\">別のウインドウへ</a>"
	"<div style=\"height:400px;background:rgb(200,0,0)\"></div>"
	"<div style=\"height:3000px;background:rgb(0,0,200)\"></div></body></html>";

/*
 * The page of test_blink_hwheel: wider and taller than the window. A
 * moment after each wheel event, the title gets which way the event said
 * it went (deltaX: R right, L left; deltaY: D down, U up; 0 neither) and
 * whether the page is scrolled across (X) and down (Y)
 */
LOCAL CONST char page_wide[] =
	"<!DOCTYPE html><html><head><title>hw</title></head><body style=\"margin:0\">"
	"<div style=\"width:4000px;height:4000px;background:rgb(0,160,0)\"></div><script>var r = [];"
	"addEventListener('wheel', function (e) {"
	" var t = (e.deltaX > 0 ? 'R' : e.deltaX < 0 ? 'L' : '0') + (e.deltaY > 0 ? 'D' : e.deltaY < 0 ? 'U' : '0');"
	" setTimeout(function () { r.push(t + ':' + (scrollX > 0 ? 'X' : '0') + (scrollY > 0 ? 'Y' : '0'));"
	"  document.title = 'hw ' + r.join(' '); }, 800); });"
	"</script></body></html>";

/*
 * The page of test_blink_dialog: a <select> at its top left, whose
 * change is put in the title, and, half a second after the page is
 * loaded, alert(), confirm() twice and prompt(), each answer kept for the
 * title.
 */
LOCAL CONST char page_dialog[] =
	"<!DOCTYPE html><html><head><title>dialog</title></head><body style=\"margin:8px\">"
	"<select id=\"s\" style=\"font-size:16px\"><option>one</option><option>two</option><option>three</option></select>"
	"<script>var r = [], s = document.getElementById('s');"
	"function done() { document.title = 'dlg ' + r.join(' '); }"
	"s.onchange = function () { r.push('sel=' + s.value); done(); };"
	"window.onload = function () { setTimeout(function () {"
	" alert('hello'); r.push('a');"
	" r.push('c1=' + confirm('yes?'));"
	" r.push('c2=' + confirm('no?'));"
	" r.push('p=' + prompt('name?'));"
	" done();"
	"}, 500); };"
	"</script></body></html>";

/*
 * The page of test_blink_clip: navigator.clipboard writes two lines of
 * text (into the tray), reads them back -- which asks the user for the
 * permission on a panel -- and queries the permission after.
 */
LOCAL CONST char page_clip[] =
	"<!DOCTYPE html><html><head><title>clip</title></head><body><script>var r = [];"
	"function done() { document.title = 'clip ' + r.join(' '); }"
	"window.onload = function () { setTimeout(function () {"
	" navigator.clipboard.writeText('tray A&B\\nline2').then(function () {"
	"  r.push('w'); return navigator.clipboard.readText(); })"
	" .then(function (t) { r.push(t.replace('\\n', '|')); }, function (e) { r.push('err:' + e.name); })"
	" .then(function () { return navigator.permissions.query({ name: 'clipboard-read' }); })"
	" .then(function (p) { r.push(p.state); done(); }, function (e) { r.push('qerr:' + e.name); done(); });"
	"}, 300); };"
	"</script></body></html>";

/*
 * The page of test_blink_urldrag: a title with a letter that XML writes
 * escaped, so the object's name and its record show both
 */
LOCAL CONST char page_urldrag[] =
	"<!DOCTYPE html><html><head><title>URLドラッグ &amp; 実身</title></head><body><p>ud</p></body></html>";

/*
 * The page of test_blink_drag: a red box that may be dragged (it carries
 * the letters "moved") at the top left, and a green box below it that
 * takes drops -- letters, or a file whose text it reads.
 */
LOCAL CONST char page_drag[] =
	"<!DOCTYPE html><html><head><title>dd</title></head><body style=\"margin:0\">"
	"<div id=\"src\" draggable=\"true\" style=\"position:absolute;left:0;top:0;width:120px;height:40px;"
	"background:#c00\">drag</div>"
	"<div id=\"dst\" style=\"position:absolute;left:0;top:120px;width:300px;height:150px;"
	"background:#0c0\">drop</div><script>var r = [];"
	"function done() { document.title = 'dd ' + r.join(' '); }"
	"var src = document.getElementById('src'), dst = document.getElementById('dst');"
	"src.ondragstart = function (e) { e.dataTransfer.setData('text/plain', 'moved'); r.push('start'); };"
	"src.ondragend = function (e) { r.push('end:' + e.dataTransfer.dropEffect); done(); };"
	"dst.ondragover = function (e) { e.preventDefault(); };"
	"dst.ondrop = function (e) { e.preventDefault(); var dt = e.dataTransfer;"
	" if (dt.files.length) { var f = dt.files[0], item = dt.items[0];"
	"  var en = item.webkitGetAsEntry(); r.push('entry:' + (en ? 'yes' : 'none'));"
	"  var hp = item.getAsFileSystemHandle();"
	"  f.text().then(function (t) { r.push('file:' + t.trim()); return hp; })"
	"  .then(function (h) { return h ? h.getFile() : null; })"
	"  .then(function (hf) { return hf ? hf.text() : 'none'; })"
	"  .then(function (t) { r.push('handle:' + t.trim()); done(); })"
	"  .catch(function (e) { r.push('handle:' + e.name); done(); }); }"
	" else { r.push('in:' + dt.getData('text/plain')); done(); } };"
	"</script></body></html>";

/*
 * The page of test_blink_spell: a field one types into (contenteditable,
 * focused) and a paragraph below it, both of words misspelt, black on
 * white; only the field is checked.
 */
LOCAL CONST char page_spell[] =
	"<!DOCTYPE html><html><head><title>sp</title></head><body style=\"margin:0;background:#fff\">"
	"<div id=\"e\" contenteditable spellcheck=\"true\" style=\"position:absolute;left:10px;top:10px;"
	"width:400px;height:40px;font:24px sans-serif;color:#000;outline:none\">wrod speling misteak</div>"
	"<p style=\"position:absolute;left:10px;top:100px;margin:0;font:24px sans-serif;color:#000\">"
	"wrod speling misteak</p><script>var e = document.getElementById('e'); e.focus();"
	"var sel = getSelection(); sel.selectAllChildren(e); sel.collapseToEnd();"
	"setTimeout(function () { document.title = 'sp ready'; }, 300);"
	"</script></body></html>";

/*
 * The page of test_blink_dir: a press of its button chooses a folder
 * (showDirectoryPicker), lists it and its folder, reads a file, and
 * writes a new one; a press of the file input below it (webkitdirectory)
 * is given every file of a folder with its relative path. The title says
 * what it found.
 */
LOCAL CONST char page_dirp[] =
	"<!DOCTYPE html><html><head><title>dir</title></head><body style=\"margin:0\">"
	"<button id=\"b1\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">folder</button>"
	"<input id=\"f\" type=\"file\" webkitdirectory style=\"position:absolute;left:0;top:60px;width:200px;height:40px\">"
	"<script>var up = 'none';"
	"document.getElementById('f').onchange = async function () { var fs = Array.from(this.files), l = [];"
	" fs.sort(function (a, b) { return a.webkitRelativePath < b.webkitRelativePath ? -1 : 1; });"
	" for ( var i = 0; i < fs.length; i++ ) l.push(fs[i].webkitRelativePath + ':' + (await fs[i].text()).trim());"
	" up = l.join(','); document.title = 'dir up=' + up; };"
	"document.getElementById('b1').onclick = async function () { var r = [];"
	" try { var d = await showDirectoryPicker({ mode: 'readwrite' }), names = [];"
	"  for await (var e of d.entries()) names.push(e[0] + ':' + e[1].kind);"
	"  var sub = await d.getDirectoryHandle('sub'), inner = [];"
	"  for await (var k of sub.keys()) inner.push(k);"
	"  var a = await (await (await d.getFileHandle('a.txt')).getFile()).text();"
	"  var w = await (await d.getFileHandle('c.txt', { create: true })).createWritable();"
	"  await w.write('ccc'); await w.close();"
	"  r.push(d.name, names.sort().join(','), inner.join(','), a.trim(), 'written');"
	" } catch (e) { r.push('err:' + e.name + ':' + e.message); }"
	" document.title = 'dir ' + r.join('|') + ' up=' + up; };"
	"</script></body></html>";

/*
 * The page of test_blink_caret: a field and a text area at known places;
 * a press on the field leaves its caret at its end, and every key let up
 * says in the title what the two hold and where their carets are.
 */
LOCAL CONST char page_caret[] =
	"<!doctype html><title>caret</title><body style='margin:0'>"
	"<input id=i value=abcd style='position:absolute;left:10px;top:10px;width:300px;height:30px'>"
	"<textarea id=t style='position:absolute;left:10px;top:60px;width:300px;height:80px'>one\ntwo</textarea>"
	"<script>var i = document.getElementById('i'), t = document.getElementById('t');"
	"i.onmouseup = function () { setTimeout(function () { i.setSelectionRange(4, 4); }, 0); };"
	"t.onfocus = function () { setTimeout(function () { t.setSelectionRange(0, 0); say(); }, 0); };"
	"function say() { document.title = 'i=' + i.value + ':' + i.selectionStart + '-' + i.selectionEnd"
	" + ' t=' + t.value.replace('\\n', '/') + ':' + t.selectionStart + ' keys=' + n; }"
	"var n = 0; addEventListener('keyup', function () { n++; say(); });"
	"</script>";

/* The page of test_blink_ctrll: a field that has the focus, which says each change of what it holds */
LOCAL CONST char page_ctrll[] =
	"<!doctype html><title>ctrl</title><body style='margin:0'>"
	"<input id=i autofocus style='position:absolute;left:10px;top:10px;width:300px;height:30px'>"
	"<script>var i = document.getElementById('i');"
	"i.oninput = function () { new Image().src = '/fv' + encodeURIComponent(i.value); };"
	"</script>";

/*
 * The page of test_blink_find: "apple" three times, at the top, 1500 and
 * 3000 pixels down, in a page 4000 high; where the view is scrolled to is
 * said in the title at each scroll.
 */
LOCAL CONST char page_find[] =
	"<!DOCTYPE html><html><head><title>find</title></head><body style=\"margin:0;height:4000px;font-size:20px\">"
	"<p style=\"position:absolute;top:20px;left:20px;margin:0\">an apple a day</p>"
	"<p style=\"position:absolute;top:1500px;left:20px;margin:0\">Apple pie</p>"
	"<p style=\"position:absolute;top:3000px;left:20px;margin:0\">the last APPLE</p>"
	"<script>var ys = [];"
	"addEventListener('scroll', function () { var y = Math.round(scrollY); if ( ys[ys.length - 1] !== y ) ys.push(y);"
	" document.title = 'find ' + ys.join(','); });"
	"</script></body></html>";

/*
 * The page of test_blink_clipa: CSS animations of clip-path (the red box
 * "c", cut from the right between none and half of it) and of
 * background-color (the box "b"), and a transition of clip-path (the
 * green box "t"), each run on the page's own thread. The page reads the
 * clip-path of "c" twice some frames apart (it must have moved), the
 * transition's clip-path as it runs, and the count of the animations.
 */
LOCAL CONST char page_clipa[] =
	"<!DOCTYPE html><html><head><title>clipa</title><style>"
	"@keyframes cp { from { clip-path: inset(0 0 0 0); } to { clip-path: inset(0 50% 0 0); } }"
	"@keyframes bg { from { background-color: rgb(0,0,255); } to { background-color: rgb(0,0,120); } }"
	"#c { position:absolute; left:20px; top:20px; width:200px; height:80px; background:rgb(200,0,0);"
	" animation: cp 2s linear infinite alternate; }"
	"#t { position:absolute; left:260px; top:20px; width:80px; height:80px; background:rgb(0,160,0);"
	" clip-path: circle(50%); transition: clip-path 4s linear; }"
	"#b { position:absolute; left:20px; top:140px; width:80px; height:80px; animation: bg 1s infinite alternate; }"
	"</style></head><body style=\"margin:0\"><div id=\"c\"></div><div id=\"t\"></div><div id=\"b\"></div>"
	"<script>var r = {};"
	"function done() { document.title = 'clipa ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function frames(n) { return new Promise(function (ok) { (function f() { if ( n-- <= 0 ) ok(); else requestAnimationFrame(f); })(); }); }"
	"(async function () {"
	" try { var c = document.getElementById('c'), t = document.getElementById('t');"
	"  await frames(5);"
	"  var a = getComputedStyle(c).clipPath;"
	"  t.style.clipPath = 'circle(10%)';"
	"  await frames(30);"
	"  var b = getComputedStyle(c).clipPath;"
	"  r.cp = ( a.indexOf('inset') == 0 && b.indexOf('inset') == 0 && a != b ) ? 'moved' : a + '|' + b;"
	"  var tc = getComputedStyle(t).clipPath;"
	"  r.tr = ( tc.indexOf('circle') == 0 && tc != 'circle(50%)' && tc != 'circle(10%)' ) ? 'running' : tc;"
	"  r.n = document.getAnimations().length;"
	"  await frames(10);"
	"  r.end = 'ok';"
	" } catch (e) { r.err = e.name + ':' + e.message; }"
	" done(); })();"
	"done();"
	"</script></body></html>";

/*
 * The page of test_blink_file: an <input type="file"> at the top left,
 * whose file (a real object chosen on the browser's panel) the page
 * reads; then what the page saves -- a link with download, a Blob's
 * blob: URL revoked at once, a data: URL -- and an address the server
 * answers as an attachment, which is saved and not shown.
 */
LOCAL CONST char page_file[] =
	"<!DOCTYPE html><html><head><title>file</title></head><body style=\"margin:0\">"
	"<input type=\"file\" id=\"f\" style=\"position:absolute;left:0;top:0;width:240px;height:36px\">"
	"<div style=\"position:absolute;top:60px\"><a id=\"a1\" href=\"/dl\" download=\"saved.txt\">a</a>"
	"<a id=\"a2\">b</a><a id=\"a3\">c</a></div><script>"
	"var inp = document.getElementById('f');"
	"inp.oncancel = function () { document.title = 'file cancel'; };"
	"inp.onchange = function () { var n = inp.files.length, f = inp.files[0];"
	" document.title = 'file changed ' + n + ' ' + (f ? f.size : -1);"
	" f.text().catch(function (e) { document.title = 'file err ' + e.name + ' ' + e.message; throw e; })"
	" .then(function (t) {"
	"  document.title = 'file ' + n + ' [' + t.trim() + '] ' + f.name;"
	"  document.getElementById('a1').click();"
	"  var b = document.getElementById('a2');"
	"  b.href = URL.createObjectURL(new Blob(['blobdata'], { type: 'text/plain' }));"
	"  b.download = 'b.txt'; b.click(); URL.revokeObjectURL(b.href);"
	"  var c = document.getElementById('a3');"
	"  c.href = 'data:text/plain,datadata'; c.download = 'd.txt'; c.click();"
	"  setTimeout(function () { location.href = '/att'; }, 800); }); };"
	"</script></body></html>";

/* "/p": the title says what the form sent */
LOCAL void srv_posted( CONST SRV_REQ *r )
{
	char	page[256];

	tm_sprintf((UB *)page, (UB *)"<html><head><title>posted %s</title></head><body>%s</body></html>",
		   r->req[0] == 'P' ? srv_body : "(GET)", r->req[0] == 'P' ? srv_body : "");
	srv_body_out(r->s, SRV_HTML SRV_LEN, page, 0);
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_input[] = {
	SRV_PAGE("/f", page_form),
	SRV_CALL("/p", srv_posted),
	SRV_BODY("/r", SRV_BEGIN, SRV_HTML, page_tall),
	SRV_PAGE("/clip", page_clip),
	SRV_PAGE("/ud", page_urldrag),
	SRV_PAGE("/dd", page_drag),
	SRV_PAGE("/caret", page_caret),
	SRV_PAGE("/ctrl", page_ctrll),
	SRV_PAGE("/sp", page_spell),
	SRV_PAGE("/dirp", page_dirp),
	SRV_PAGE("/find", page_find),
	SRV_PAGE("/clipa", page_clipa),
	SRV_PAGE("/fl", page_file),
	SRV_PAGE("/dlg", page_dialog),
	SRV_PAGE("/hw", page_wide),
	SRV_SAYS("/dl", SRV_SAME, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 6\r\n"
		 "Connection: close\r\n\r\ndltext"),
	SRV_SAYS("/att", SRV_SAME, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
		 "Content-Disposition: attachment; filename=\"att.txt\"\r\nContent-Length: 7\r\n"
		 "Connection: close\r\n\r\natttext"),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

/*
 * Input given to the page (BROWSER_BLINK=1), as the keyboard and the
 * pointer give it (kt_inject, through 入力): a press in the field of "/f" gives it
 * the focus, "abc" typed and Enter send the form ("/r?q=abc"); the wheel
 * turned over "/r" scrolls it inside Blink (where the view showed its red
 * top, it shows the blue under it); the window's own bar down the right
 * side says the page is taller than the view and scrolled, and a press
 * on its track above the knob brings the red top back (the desktop tells
 * the browser with OB_E_SCROLL); back on "/f", in 日本語 (romaji) "ai"
 * typed goes through the kana-kanji converter, Enter commits "あい" into
 * the field and a second Enter sends it ("/r?q=%E3%81%82%E3%81%84").
 * Deleting the window then ends the browser.
 */
LOCAL INT	in_red = -1, in_blue = -1, in_bar = -1, in_bar_up = -1;

LOCAL BOOL	in_abc, in_kana, in_blank;

/*
 * The window's right bar: with 'up' FALSE, saying that the page is taller
 * than the view and scrolled down; with 'up' TRUE, at the top of its track
 * with the page's red top under (px, py) again
 */
typedef struct {
	CONST TS_UUID	*win;
	BOOL		up;
	T_OBWBARS	bs;
	INT		px, py;
	UW		c;
} IN_BAR;

LOCAL BOOL in_bar_at( void *arg )
{
	IN_BAR	*b = (IN_BAR *)arg;
	SZ	asz = 0;
	ID	k;

	knl_memset(&b->bs, 0, sizeof(b->bs));
	k = ob_opn_obj(b->win, OB_OP_READ);
	if ( k > 0 ) {
		(void)ob_rea_rec(k, OB_WR_BARS, 0, &b->bs, sizeof(b->bs), &asz);
		ob_cls_obj(k);
	}
	b->c = screen_px(b->px, b->py);
	if ( !b->up ) return (BOOL)( b->bs.bar[OB_BAR_R].hi > b->bs.bar[OB_BAR_R].chi && b->bs.bar[OB_BAR_R].clo > 0 );
	return (BOOL)( b->bs.bar[OB_BAR_R].clo == 0 && near_rgb(b->c, 0xC80000, 8) );
}

/*
 * The focus ring of the field of "/f" (its box from (40, 100)) on the
 * screen: a pixel of the ring's orange (0xe59700) across the box's top
 * edge, where the border alone is grey (0x767676, 0x4f4f4f with the
 * pointer over it)
 */
#define IN_RING_RGB	0xE59700

typedef struct {
	CONST T_OBWPOS	*wp;
	UW		c;		/* the pixel with the least blue last read */
} IN_RING;

LOCAL BOOL in_ring( void *arg )
{
	IN_RING	*r = (IN_RING *)arg;
	INT	x, y;
	UW	p;

	r->c = 0xFFFFFF;
	for ( y = 96; y <= 104; y++ ) {
		for ( x = 150; x < 230; x += 4 ) {
			p = screen_px(r->wp->wleft + x, r->wp->wtop + BAR_H + y);
			if ( ( p & 0xFF ) < ( r->c & 0xFF ) ) r->c = p;
			if ( near_rgb(p, IN_RING_RGB, 0x20) ) {
				r->c = p;
				return TRUE;
			}
		}
	}
	return FALSE;
}

LOCAL void input_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		fx, fy, px, py;
	UW		c, ring;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	fx = wp.wleft + 100;
	fy = wp.wtop + BAR_H + 115;
	px = wp.wleft + 400;
	py = wp.wtop + BAR_H + 150;

	/* the field focused, "abc" and Enter */
	hid_ev(HID_EV_MOVE, 0, fx, fy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, fx, fy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, fx, fy, 0, 0);
	tk_dly_tsk(300);
	type_key(0x04, 0);
	type_key(0x05, 0);
	type_key(0x06, 0);
	type_key(0x28, 0);
	in_abc = asked_for("/r?q=abc", 8000);
	tm_printf((UB*)"  typed and sent: %s\n", in_abc ? "/r?q=abc" : "(nothing)");

	/* the wheel over the page, once "/r" (red at its top) is on the screen */
	c = px_wait1(&wp, 400, 150, 0xC80000, 8, SCREEN_WAIT, "before the wheel");
	in_red = near_rgb(c, 0xC80000, 8) ? 1 : 0;
	hid_ev(HID_EV_MOVE, 0, px, py, 0, 0);
	hid_ev(HID_EV_WHEEL, HID_WHEEL_V, px, py, 0, -3);
	c = px_wait1(&wp, 400, 150, 0x0000C8, 8, SCREEN_WAIT, "after the wheel");
	in_blue = near_rgb(c, 0x0000C8, 8) ? 1 : 0;

	/* the window's bar: where the view is, and the track above the knob pressed */
	{
		IN_BAR		b;
		INT		bx = wp.wright + 4, by = wp.wtop + 4, t;

		b.win = &win;
		b.px = px;
		b.py = py;
		b.up = FALSE;
		t = screen_wait(in_bar_at, &b, SCREEN_WAIT);
		tm_printf((UB*)"  the bar: %d..%d of %d..%d (%d ms)\n", b.bs.bar[OB_BAR_R].clo, b.bs.bar[OB_BAR_R].chi,
			  b.bs.bar[OB_BAR_R].lo, b.bs.bar[OB_BAR_R].hi, ( t < 0 ) ? SCREEN_WAIT : t);
		in_bar = ( t >= 0 ) ? 1 : 0;
		/* halfway between the track's top and the knob's */
		if ( b.bs.bar[OB_BAR_R].hi > 0 ) by = wp.wtop + ( wp.wbottom - wp.wtop ) * b.bs.bar[OB_BAR_R].clo / b.bs.bar[OB_BAR_R].hi / 2;
		hid_ev(HID_EV_MOVE, 0, bx, by, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, bx, by, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, bx, by, 0, 0);
		b.up = TRUE;
		t = screen_wait(in_bar_at, &b, SCREEN_WAIT);
		tm_printf((UB*)"  after the track pressed: %d..%d, 0x%06x (%d ms)\n", b.bs.bar[OB_BAR_R].clo,
			  b.bs.bar[OB_BAR_R].chi, b.c, ( t < 0 ) ? SCREEN_WAIT : t);
		in_bar_up = ( t >= 0 ) ? 1 : 0;
	}

	/* back to the form ("/f", white where "/r" is red); 日本語 in romaji */
	type_key(0x50, HID_MOD_LALT);
	(void)px_wait1(&wp, 400, 150, 0xFFFFFF, 8, SCREEN_WAIT, "back on the form");
	{
		IN_RING		f;
		INT		t;

		f.wp = &wp;
		(void)in_ring(&f);
		ring = f.c;
		hid_ev(HID_EV_MOVE, 0, fx, fy, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, fx, fy, 0, 0);
		hid_ev(HID_EV_BTN_UP, 0, fx, fy, 0, 0);
		/*
		 * a key goes to the converter only once the browser has been told by
		 * the renderer that a field has the focus (BrEngine::editable); until
		 * then it goes to the page as it is. Told in the renderer's state
		 * that goes with the frame that shows the focus
		 */
		t = screen_wait(in_ring, &f, SCREEN_WAIT);
		tm_printf((UB*)"  the field's edge before the press 0x%06x, focused 0x%06x (%d ms)\n", ring, f.c,
			  ( t < 0 ) ? SCREEN_WAIT : t);
		tk_dly_tsk(300);
	}
	(void)wm_msg_mode(WM_MODE_ROMAN);
	type_key(0x04, 0);
	type_key(0x0C, 0);
	type_key(0x28, 0);
	tk_dly_tsk(300);
	type_key(0x28, 0);
	/* the field gone back to keeps what was typed into it ("abc"), as Chrome gives it back */
	in_kana = asked_for("/r?q=abc%E3%81%82%E3%81%84", 8000);
	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
	tm_printf((UB*)"  converted and sent: %s\n", in_kana ? "/r?q=abc%E3%81%82%E3%81%84" : "(nothing)");

	/* a link to be opened in another window, with no opener: a browser of its own asks for it */
	(void)px_wait1(&wp, 400, 150, 0xC80000, 8, SCREEN_WAIT, "the result shown");
	{
		SYSTIM	t0, t1;

		hid_ev(HID_EV_MOVE, 0, wp.wleft + 400, wp.wtop + BAR_H + 40, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 400, wp.wtop + BAR_H + 40, 0, 0);
		(void)tk_get_otm(&t0);
		hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 400, wp.wtop + BAR_H + 40, 0, 0);
		/*
		 * the new browser is a process of its own: its program is about
		 * 190 MB with GL=1, and the new browser comes up before it asks
		 */
		in_blank = asked_for("/r?blank", 20000);
		(void)tk_get_otm(&t1);
		tm_printf((UB*)"  target=_blank opened apart: %s, %d ms after the click\n",
			  in_blank ? "/r?blank" : "(nothing)", (INT)( t1.lo - t0.lo ));
	}
	(void)ob_del_obj(&win);
}

EXPORT void test_blink_input( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18083/f", &page) ) return;
	if ( !srv_start(HTTP_PORT + 3) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	/* the desktop takes the input and gives it to the window in front */
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	in_abc = in_kana = in_blank = FALSE;
	in_red = in_blue = in_bar = in_bar_up = -1;
	KT_ASSERT_EQ(run_browser(&page, "trace\nready=" BRREADY "\nquit=60000\napart=quit=4000\n", "/boot/BINPUT.PPM",
				 input_check), 0);
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT(in_abc);
	KT_ASSERT_EQ(in_red, 1);
	KT_ASSERT_EQ(in_blue, 1);
	KT_ASSERT_EQ(in_bar, 1);
	KT_ASSERT_EQ(in_bar_up, 1);
	KT_ASSERT(in_kana);
	KT_ASSERT(in_blank);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The caret moved by the keys (BROWSER_BLINK=1), as the keyboard gives
 * them (kt_inject, through 入力). In a page's field and text area, in 英語
 * and again in 日本語 with nothing being composed: Left, Home, End, Up,
 * Down, Delete and Shift+Left do what they do in any browser, and a
 * letter typed goes in at the caret. In the address field: Ctrl+L takes
 * the address, Left and Home move the caret, and what is typed and
 * deleted there is at the caret, so that Enter asks for the address
 * edited in the middle.
 */
#define KC_RIGHT	0x4F
#define KC_LEFT		0x50
#define KC_DOWN		0x51
#define KC_UP		0x52
#define KC_HOME		0x4A
#define KC_END		0x4D
#define KC_DEL		0x4C

LOCAL BOOL	caret_addr;

/* abcd: X before c, Y at the start, Z at the end, d gone by Left and Delete; then the text area */
LOCAL void caret_field( CONST TS_UUID *page )
{
	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
	tk_dly_tsk(100);
	caret_press(page);
	type_key(KC_LEFT, 0);
	type_key(KC_LEFT, 0);
	type_key(0x1B, 0);		/* x: abxcd */
	type_key(KC_HOME, 0);
	type_key(0x1C, 0);		/* y: yabxcd */
	type_key(KC_END, 0);
	type_key(KC_LEFT, 0);
	type_key(KC_DEL, 0);		/* yabxc */
	type_key(KC_RIGHT, 0);
	type_key(0x1D, 0);		/* z: yabxcz */
	type_key(KC_LEFT, HID_MOD_LSHIFT);	/* z chosen: 5-6 */
	tk_dly_tsk(300);
	type_key(0x2B, 0);		/* Tab: the text area, its caret at its start */
	tk_dly_tsk(300);
	type_key(KC_DOWN, 0);		/* the second line */
	type_key(0x1B, 0);		/* x */
	type_key(KC_UP, 0);
	type_key(0x1C, 0);		/* y on the first */
	tk_dly_tsk(500);
}

/* The same keys in 日本語, nothing being composed: the keys are still the page's */
LOCAL void caret_kana( CONST TS_UUID *page )
{
	caret_press(page);
	(void)wm_msg_mode(WM_MODE_ROMAN);
	tk_dly_tsk(200);
	type_key(KC_LEFT, 0);
	type_key(KC_LEFT, 0);
	type_key(KC_HOME, 0);
	type_key(KC_RIGHT, 0);
	type_key(KC_END, 0);
	type_key(KC_LEFT, 0);
	tk_dly_tsk(500);
	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
}

/* http://127.0.0.1:18260/caret: Ctrl+L, End, Left 5 times, x; Delete takes c; Home and End move; Enter */
LOCAL void caret_address( CONST TS_UUID *page )
{
	INT	i;

	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
	caret_press(page);
	type_key(0x0F, HID_MOD_LCTRL);		/* Ctrl+L */
	tk_dly_tsk(300);
	type_key(KC_END, 0);
	for ( i = 0; i < 5; i++ ) type_key(KC_LEFT, 0);
	type_key(0x1B, 0);			/* x */
	type_key(KC_DEL, 0);			/* the c */
	type_key(KC_HOME, 0);
	type_key(KC_END, 0);
	type_key(0x28, 0);			/* Enter */
	caret_addr = asked_for("/xaret", 8000);
}

EXPORT void test_blink_caret( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i, n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18260/caret", &page) ) return;
	if ( !srv_start(HTTP_PORT + 180) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=20000\n", NULL, caret_field), 0);
	n = read_title();
	tm_printf((UB *)"  in 英語: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "i=yabxcz:5-6") > 0);
	/* Up keeps the place across, in letters of other widths: either side of the "o"; no Tab went in */
	KT_ASSERT(find_text(brmeta, n, "t=oyne/xtwo") > 0 || find_text(brmeta, n, "t=yone/xtwo") > 0);
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, caret_kana), 0);
	n = read_title();
	tm_printf((UB *)"  in 日本語: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "i=abcd:3-3") > 0);
	KT_ASSERT(find_text(brmeta, n, "keys=6") > 0);
	caret_addr = FALSE;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=18000\n", NULL, caret_address), 0);
	tm_printf((UB *)"  the address edited: %s\n", caret_addr ? "/xaret" : "(not asked for)");
	KT_ASSERT(caret_addr);
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Ctrl+L while a field of the page has the focus (BROWSER_BLINK=1): the
 * keys come as a keyboard gives them, Ctrl as a key of its own before L
 * and let go after it. The page "/ctrl" asks for "/fv<the field's value>"
 * at each change of its field. "a" typed after a press on the field goes
 * there ("/fva"); then Ctrl+L takes the address, End and "x" make it
 * "/ctrlx" and Enter goes there; nothing more reaches the field. In 英語;
 * again in 日本語 (romaji), the mode changed just before Ctrl+L; with the
 * keys on QEMU's USB keyboard, through the keyboard's reports and what
 * the attributes do with them; and over the whole screen (F11), where the
 * panel is hidden: Ctrl+L brings the window back so that its address is
 * seen as it is typed.
 */
LOCAL BOOL	ctrll_field, ctrll_addr, ctrll_leak, ctrll_jp, ctrll_usb;
LOCAL BOOL	ctrll_full, ctrll_was_full, ctrll_now_full;
LOCAL INT	ctrll_from;

/* Whether the page's window is over the whole screen now */
LOCAL BOOL ctrll_window_full( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;

	if ( !window_of(page, &win) ) return FALSE;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return FALSE;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	return (BOOL)( ( wp.flags & OB_WP_FULL ) != 0 );
}

/* Keys pressed on QEMU's USB keyboard (the monitor's sendkey): the report as a keyboard sends it */
LOCAL void ctrll_send( CONST char *keys )
{
	tm_printf((UB *)"KTEST QMP {\"execute\":\"human-monitor-command\",\"arguments\":{\"command-line\":"
		  "\"sendkey %s\"}}\n", keys);
	tk_dly_tsk(400);
}

LOCAL void ctrll_keys( CONST TS_UUID *page )
{
	INT	i;

	ctrll_from = srv_seen;
	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
	caret_press(page);
	if ( ctrll_usb ) {
		ctrll_send("a");
	} else {
		type_key(0x04, 0);			/* a: the field's */
	}
	ctrll_field = asked_for("/fva", 8000);
	if ( ctrll_jp ) (void)wm_msg_mode(WM_MODE_ROMAN);
	if ( ctrll_full ) {
		type_key(0x44, 0);			/* F11: over the whole screen, the panel hidden */
		tk_dly_tsk(1500);
		ctrll_was_full = ctrll_window_full(page);
	}
	tk_dly_tsk(200);
	if ( ctrll_usb ) {
		ctrll_send("ctrl-l");
		tk_dly_tsk(300);
		ctrll_send("end");
		ctrll_send("x");
		ctrll_send("ret");
	} else {
		hid_ev(HID_EV_KEY_DOWN, 0xE0, 0, 0, HID_MOD_LCTRL, 0);	/* Ctrl held */
		type_key(0x0F, HID_MOD_LCTRL);		/* L */
		hid_ev(HID_EV_KEY_UP, 0xE0, 0, 0, 0, 0);
		tk_dly_tsk(ctrll_full ? 1500 : 300);
		if ( ctrll_full ) ctrll_now_full = ctrll_window_full(page);
		type_key(KC_END, 0);
		type_key(0x1B, 0);			/* x */
		type_key(0x28, 0);			/* Enter */
	}
	ctrll_addr = asked_for("/ctrlx", 8000);
	ctrll_leak = FALSE;
	for ( i = ctrll_from; i < srv_seen && i < SEEN_MAX; i++ ) {
		if ( srv_path[i][0] == '/' && srv_path[i][1] == 'f' && srv_path[i][2] == 'v'
		  && knl_strcmp(srv_path[i], "/fva") != 0 ) {
			tm_printf((UB *)"  the field had: %s\n", srv_path[i]);
			ctrll_leak = TRUE;
		}
	}
	(void)wm_msg_mode(WM_MODE_ALPH | WM_MODE_ROMAN);
}

EXPORT void test_blink_ctrll( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i, pass;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18343/ctrl", &page) ) return;
	if ( !srv_start(HTTP_PORT + 263) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	for ( pass = 0; pass < 4; pass++ ) {
		ctrll_jp = ( pass == 1 );
		ctrll_usb = ( pass == 2 );
		ctrll_full = ( pass == 3 );
		ctrll_field = ctrll_addr = ctrll_leak = ctrll_was_full = ctrll_now_full = FALSE;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=24000\n", NULL, ctrll_keys), 0);
		tm_printf((UB *)"  %s: the field %s, the address %s%s\n",
			  ctrll_full ? "全画面" : ctrll_usb ? "USB のキーボード" : ctrll_jp ? "日本語" : "英語",
			  ctrll_field ? "typed in" : "not typed in", ctrll_addr ? "/ctrlx" : "(not asked for)",
			  ctrll_leak ? ", and the field took keys after Ctrl+L" : "");
		KT_ASSERT(ctrll_field);
		KT_ASSERT(ctrll_addr);
		KT_ASSERT(!ctrll_leak);
		if ( ctrll_full ) {
			tm_printf((UB *)"  全画面: before Ctrl+L %s, after it %s\n", ctrll_was_full ? "full" : "not full",
				  ctrll_now_full ? "still full" : "in its window");
			KT_ASSERT(ctrll_was_full);
			KT_ASSERT(!ctrll_now_full);
		}
	}
	dt_quit();
	wm_update();
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The wheel across (BROWSER_BLINK=1): over "/hw" (see page_wide), the
 * wheel across turned 3 notches to the right (HID_WHEEL_H, dz > 0, as two
 * fingers moved to the left turn it) is a wheel event to the right and
 * scrolls the page across only; the wheel up and down turned towards the
 * user scrolls it down only; across to the left brings it back to its
 * left edge.
 */
LOCAL void hwheel_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		px, py;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	px = wp.wleft + 300;
	py = wp.wtop + BAR_H + 150;
	hid_ev(HID_EV_MOVE, 0, px, py, 0, 0);
	tk_dly_tsk(500);
	hid_ev(HID_EV_WHEEL, HID_WHEEL_H, px, py, 0, 3);
	tk_dly_tsk(2000);
	hid_ev(HID_EV_WHEEL, HID_WHEEL_V, px, py, 0, -3);
	tk_dly_tsk(2000);
	hid_ev(HID_EV_WHEEL, HID_WHEEL_H, px, py, 0, -3);
	tk_dly_tsk(2000);
}

EXPORT void test_blink_hwheel( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i, n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18099/hw", &page) ) return;
	if ( !srv_start(HTTP_PORT + 19) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	/* the desktop takes the input and gives it to the window in front */
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=25000\n", "/boot/BHWHEEL.PPM", hwheel_check), 0);
	dt_quit();
	wm_update();
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"hw R0:X0 0D:XY L0:0Y") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The window's bar follows the page without going back (BROWSER_BLINK=1).
 * Over "/r?bar" (page_tall), the right bar's knob is carried down in 8
 * steps, then the wheel is turned 4 notches down, one every 150 ms (each
 * notch a smooth scroll of the page's own). The bar the browser writes is
 * read every 10 ms: while the view only goes down, its start must never
 * go back, and once the input has ended it must come to rest (not go to
 * and fro between two places). What it went through is printed.
 */
LOCAL INT	bs_back[2], bs_late[2], bs_end[2];

LOCAL INT bar_start( CONST TS_UUID *win, INT *hi, INT *len )
{
	T_OBWBARS	bs;
	SZ		asz = 0;
	ID		k;

	knl_memset(&bs, 0, sizeof(bs));
	k = ob_opn_obj(win, OB_OP_READ);
	if ( k <= 0 ) return -1;
	(void)ob_rea_rec(k, OB_WR_BARS, 0, &bs, sizeof(bs), &asz);
	ob_cls_obj(k);
	if ( hi != NULL ) *hi = bs.bar[OB_BAR_R].hi;
	if ( len != NULL ) *len = bs.bar[OB_BAR_R].chi - bs.bar[OB_BAR_R].clo;
	return bs.bar[OB_BAR_R].clo;
}

/* The bar sampled for 'ms' after the input of phase 'ph' began, which 'step' gives at its times */
LOCAL void bar_watch( INT ph, CONST TS_UUID *win, INT ms, INT rest_ms, void (*step)( INT t ) )
{
	INT	t, v, last = -1, said = 0, changed_at = 0;

	bs_back[ph] = bs_late[ph] = 0;
	tm_printf((UB*)"  bar %d:", ph);
	for ( t = 0; t < ms; t += 10 ) {
		if ( step != NULL ) step(t);
		v = bar_start(win, NULL, NULL);
		if ( v != last ) {
			if ( last >= 0 && v < last ) bs_back[ph]++;
			if ( t >= ms - rest_ms ) bs_late[ph]++;
			if ( said++ < 40 ) tm_printf((UB*)" %d", v);
			last = v;
			changed_at = t;
		}
		tk_dly_tsk(10);
	}
	bs_end[ph] = last;
	tm_printf((UB*)"\n  bar %d: %d back, %d moves in the last %d ms, last moved at %d ms, at %d\n", ph,
		  bs_back[ph], bs_late[ph], rest_ms, changed_at, last);
}

LOCAL INT	bs_px, bs_py, bs_kx, bs_ky;

LOCAL void knob_step( INT t )
{
	if ( t == 0 ) {
		hid_ev(HID_EV_MOVE, 0, bs_kx, bs_ky, 0, 0);
		hid_ev(HID_EV_BTN_DOWN, 0, bs_kx, bs_ky, 0, 0);
	} else if ( t <= 480 && t % 60 == 0 ) {
		hid_ev(HID_EV_MOVE, 0, bs_kx, bs_ky + t / 60 * 8, 0, 0);
	} else if ( t == 540 ) {
		hid_ev(HID_EV_BTN_UP, 0, bs_kx, bs_ky + 64, 0, 0);
	}
}

LOCAL void wheel_step( INT t )
{
	if ( t == 0 ) hid_ev(HID_EV_MOVE, 0, bs_px, bs_py, 0, 0);
	if ( t >= 100 && t <= 550 && ( t - 100 ) % 150 == 0 ) hid_ev(HID_EV_WHEEL, HID_WHEEL_V, bs_px, bs_py, 0, -1);
}

LOCAL void barstep_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		hi = 0, len = 0, v;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(1500);
	v = bar_start(&win, &hi, &len);
	if ( v < 0 || hi <= 0 ) return;
	bs_px = wp.wleft + 100;
	bs_py = wp.wtop + BAR_H + 300;
	/* a point in the knob of the bar right of the work area, as the window manager finds it */
	{
		INT	wid = wm_at(bs_px, bs_py), y;
		UINT	which = 0;

		bs_kx = ( wp.wright + wp.right ) / 2;
		bs_ky = -1;
		for ( y = wp.wtop; y < wp.wbottom && bs_ky < 0; y++ ) {
			if ( wm_bar_at(wid, bs_kx, y, &which) == WM_BARHIT_KNOB && which == WM_BAR_R ) bs_ky = y + 4;
		}
		tm_printf((UB*)"  the knob at %d,%d (window %d, %d of %d)\n", bs_kx, bs_ky, wid, len, hi);
		if ( bs_ky < 0 ) return;
	}
	bar_watch(0, &win, 2500, 1000, knob_step);
	bar_watch(1, &win, 3500, 1000, wheel_step);
}

EXPORT void test_blink_barstep( void )
{
	T_FSTAT	st;
	TS_UUID	page, d;
	INT	i;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18334/r?bar", &page) ) return;
	if ( !srv_start(HTTP_PORT + 254) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	bs_end[0] = bs_end[1] = -1;
	bs_back[0] = bs_back[1] = bs_late[0] = bs_late[1] = -1;
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=25000\n", "/boot/BBARSTEP.PPM", barstep_check), 0);
	dt_quit();
	wm_update();
	srv_end();
	/* the knob carried the view down, the wheel further, neither going back nor to and fro after */
	KT_ASSERT(bs_end[0] > 0);
	KT_ASSERT(bs_end[1] > bs_end[0]);
	KT_ASSERT_EQ(bs_back[0], 0);
	KT_ASSERT_EQ(bs_back[1], 0);
	KT_ASSERT_EQ(bs_late[0], 0);
	KT_ASSERT_EQ(bs_late[1], 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The page's questions (BROWSER_BLINK=1): "/dlg" asks alert(), confirm()
 * twice and prompt(); each is a panel of the browser's data box over its
 * window, answered with the keys -- Enter pushes 了解, Esc 取消, and "12"
 * is written in prompt's field. Then a press on the page's <select> shows
 * its options as a list on a panel, the second is pressed and Enter
 * chooses it. The title says what each gave.
 */
#define DLG_SEL_W	360		/* the list's panel of the browser's data box */
#define DLG_SEL_H	320

LOCAL void dialog_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y, was;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);

	tk_dly_tsk(1000);
	type_key(0x28, 0);		/* alert: 了解 */
	tk_dly_tsk(1000);
	type_key(0x28, 0);		/* confirm: 了解 */
	tk_dly_tsk(1000);
	type_key(0x29, 0);		/* confirm: 取消 */
	tk_dly_tsk(1000);
	type_key(0x1E, 0);		/* prompt: "12" and 了解 */
	type_key(0x1F, 0);
	tk_dly_tsk(300);
	type_key(0x28, 0);
	/*
	 * the <select> once the page has taken prompt's answer (its title
	 * says p=12): on a slow machine the page's script is still busy
	 * after the fixed waits, and the list comes later than the press
	 * on it that the waits gave it
	 */
	if ( !title_came(&win, "p=12", 30000) ) tm_printf((UB *)"  the page did not take prompt's answer\n");
	tk_dly_tsk(500);

	/* the <select>, and the second of its list once the list's panel is up */
	was = panels_up();
	x = wp.wleft + 30;
	y = wp.wtop + BAR_H + 18;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	if ( !panel_came(was, 20000) ) tm_printf((UB *)"  no list of the <select> came\n");
	tk_dly_tsk(500);
	panel_corner(&wp, DLG_SEL_W, DLG_SEL_H, &x, &y);
	x += DLG_SEL_W / 2;
	y += 43;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(500);
	type_key(0x28, 0);
	tk_dly_tsk(1500);
}

EXPORT void test_blink_dialog( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18116/dlg", &page) ) return;
	if ( !srv_start(HTTP_PORT + 36) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=60000\n", "/boot/DLGEND.PPM", dialog_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"dlg a c1=true c2=false p=12 sel=two\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The clipboard (BROWSER_BLINK=1): "/clip" writes text with
 * navigator.clipboard, which goes into the tray, and reads it back: the
 * permission to read is asked on a panel over the window, given with
 * Enter (許可), and kept, so that a query of it says "granted".
 */
LOCAL void clip_check( CONST TS_UUID *page )
{
	(void)page;
	tk_dly_tsk(1500);
	type_key(0x28, 0);		/* 許可 */
	tk_dly_tsk(1500);
}

EXPORT void test_blink_clip( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18117/clip", &page) ) return;
	if ( !srv_start(HTTP_PORT + 37) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=12000\n", NULL, clip_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"clip w tray A&B|line2 granted\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Files given and saved (BROWSER_BLINK=1): a real object whose link is in
 * the tray is chosen on the browser's panel for "/fl"'s <input
 * type="file"> (a click on it, then Enter), and the page reads it as a
 * file. What the page then saves -- "/dl" by a link with download, a
 * Blob, a data: URL, and "/att", which the server answers as an
 * attachment -- becomes four real objects in ブラウザの保存箱, and the
 * attachment is not shown.
 */
LOCAL void file_check( CONST TS_UUID *page )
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

	tk_dly_tsk(1000);
	x = wp.wleft + 30;
	y = wp.wtop + BAR_H + 18;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(2000);
	type_key(0x28, 0);		/* the first of the list: 了解 */
	tk_dly_tsk(4000);
}

EXPORT void test_blink_file( void )
{
	T_FSTAT	st;
	TS_UUID	page, doc;
	T_TRREC	r;
	char	id[40], frag[256];
	INT	n, before;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	/* the object chosen: a document whose text the page reads, its link in the tray */
	if ( !make_page_text("<p>filebody42</p>", &doc) ) return;
	(void)ts_uuid_to_str(&doc, id, sizeof(id));
	n = tm_sprintf((UB *)frag, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure><link id=\"%s_0.xtad\""
		       " name=\"fileobj\"/></figure></tad>", id);
	KT_ASSERT_ER(tr_clr_tra(), E_OK);
	knl_memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = frag;
	r.size = n;
	KT_ASSERT(tr_psh_dat(&r, 1, (CONST UB *)"fileobj") >= E_OK);
	before = saved_links();
	KT_ASSERT(before >= 0);

	if ( !make_page("http://127.0.0.1:18120/fl", &page) ) {
		(void)ob_del_obj(&doc);
		return;
	}
	if ( !srv_start(HTTP_PORT + 40) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&doc);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, file_check), 0);
		desk_down();
	}
	srv_end();
	KT_ASSERT_EQ(seen_count("/dl"), 1);
	KT_ASSERT_EQ(seen_count("/att"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"file 1 [") > 0);
	KT_ASSERT(find_text(brmeta, n, "filebody42") > 0);
	tm_printf((UB *)"  saved: %d links in the box before, %d after\n", before, saved_links());
	KT_ASSERT_EQ(saved_links(), before + 4);
	(void)tr_clr_tra();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&doc), E_OK);
}

/*
 * Drag and drop (BROWSER_BLINK=1): on "/dd" the red box is dragged with
 * the pointer onto the green box, which takes the letters it carries;
 * then a link to a document is let go over the green box (as the desktop
 * drops one), which the page reads as a file, and letters carried out of
 * a text, which it takes as letters.
 */
LOCAL TS_UUID	dd_doc;

LOCAL void drag_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	T_OBDROPV	v;
	UB		words[16];
	UINT		wsz = 0;
	SZ		asz = 0;
	ID		k;
	INT		x, y, i, wid;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	wid = wm_obj_wid(&win);

	tk_dly_tsk(1500);
	/* the red box carried down onto the green one */
	x = wp.wleft + 30;
	y = wp.wtop + BAR_H + 20;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	for ( i = 1; i <= 8; i++ ) {
		tk_dly_tsk(150);
		hid_ev(HID_EV_MOVE, 0, x + i * 5, y + i * 22, 0, 0);
	}
	tk_dly_tsk(300);
	hid_ev(HID_EV_BTN_UP, 0, x + 40, y + 176, 0, 0);
	tk_dly_tsk(1500);

	/* a link let go over the green box, and letters */
	knl_memset(&v, 0, sizeof(v));
	v.target = dd_doc;
	(void)ob_drop_put(words, &wsz, sizeof(words), (CONST UB *)"dropdoc", -1, &v.name_at, &v.name_len);
	v.right = 120;
	v.bottom = 24;
	KT_ASSERT_ER(wm_obj_drop(wid, wp.wleft + 60, wp.wtop + BAR_H + 200, 0, NULL, &v, 1, words, wsz), E_OK);
	tk_dly_tsk(2500);
	KT_ASSERT_ER(wm_obj_drop_text(wid, wp.wleft + 60, wp.wtop + BAR_H + 200, 0, NULL,
				      (CONST UB *)"lettersX", 8), E_OK);
	tk_dly_tsk(2000);
}

EXPORT void test_blink_drag( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page_text("<p>dropbody7</p>", &dd_doc) ) return;
	if ( !make_page("http://127.0.0.1:18123/dd", &page) ) {
		(void)ob_del_obj(&dd_doc);
		return;
	}
	if ( !srv_start(HTTP_PORT + 43) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&dd_doc);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=16000\n", NULL, drag_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"dd start in:moved end:") > 0);
	KT_ASSERT(find_text(brmeta, n, "file:dropbody7") > 0);
	KT_ASSERT(find_text(brmeta, n, "handle:") > 0);
	KT_ASSERT(find_text(brmeta, n, "handle:none") < 0);
	KT_ASSERT(find_text(brmeta, n, "in:lettersX") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&dd_doc), E_OK);
}

/*
 * The address field carried out (BROWSER_BLINK=1): the field of the tool
 * panel of a window showing "/ud" is pressed and the pointer carried onto
 * a figure opened with 基本図形編集 (a process that is asked first whether
 * it takes the link there, OB_E_ASK). The browser makes a page object from
 * the base and the figure takes its link. The object is named after the
 * page's title, its record 0 is the address, its applist names the browser
 * and the basic text editor, and its metadata keeps the title.
 */
#define UD_URL		"http://127.0.0.1:18351/ud"
#define UD_NAME		"URLドラッグ & 実身"
#define UD_LOG		8192

LOCAL TS_UUID	ud_fig, ud_made;
LOCAL BOOL	ud_got;
LOCAL char	ud_log[UD_LOG + 1];

/*
 * Waited for (tries tenths of a second) until the console says w after
 * pos; the rest of its line. Read on in pieces, the end of each kept
 * before the next, as the browser says much while it runs.
 */
#define UD_TAIL		160

LOCAL BOOL ud_wait( UD pos, CONST char *w, char *rest, INT max, INT tries )
{
	INT	i = 0, n, k, at, tail = 0;
	UD	p = pos;

	while ( i < tries ) {
		k = tm_log_read(&p, (UB *)ud_log + tail, UD_LOG - UD_TAIL);
		if ( k <= 0 ) {
			tk_dly_tsk(100);
			i++;
			continue;
		}
		n = tail + k;
		ud_log[n] = '\0';
		at = find_text(ud_log, n, w);
		if ( at >= 0 ) {
			at += (INT)knl_strlen(w);
			if ( rest != NULL ) {
				for ( k = 0; k < max - 1 && at + k < n && ud_log[at + k] != '\n'; k++ ) rest[k] = ud_log[at + k];
				rest[k] = '\0';
			}
			return TRUE;
		}
		tail = ( n < UD_TAIL ) ? n : UD_TAIL;
		for ( k = 0; k < tail; k++ ) ud_log[k] = ud_log[n - tail + k];
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* The tool panel of the window win: the window that names it as its own ("sub"); its place */
LOCAL BOOL ud_panel( CONST TS_UUID *win, T_OBWPOS *wp )
{
	TS_UUID	*list;
	char	us[40], want[64];
	UB	j[512];
	INT	cnt, i;
	SZ	asz = 0;
	BOOL	yes = FALSE;
	ID	kw;

	ts_uuid_to_str(win, us, sizeof(us));
	tm_sprintf((UB *)want, (UB *)"\"sub\":\"%s\"", us);
	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return FALSE;
	for ( i = 0; i < cnt && !yes; i++ ) {
		kw = ob_opn_obj(&list[i], OB_OP_ATRRD | OB_OP_READ);
		if ( kw <= 0 ) continue;
		if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK && find_text((char *)j, (INT)asz, want) >= 0 ) {
			knl_memset(wp, 0, sizeof(*wp));
			yes = (BOOL)( ob_rea_rec(kw, OB_WR_PLACE, 0, wp, sizeof(*wp), &asz) >= E_OK );
		}
		ob_cls_obj(kw);
	}
	Kfree(list);
	return yes;
}

LOCAL void urldrag_check( CONST TS_UUID *page )
{
	TS_UUID		win, fwin;
	T_OBWPOS	tp, fp;
	T_DPRECT	mr;
	T_WMWIN		w;
	char		line[96];
	SZ		asz = 0;
	ID		k;
	INT		bw, x, y, tx, ty, fw, fh, i;
	UD		pos = 0;

	if ( !window_of(page, &win) || !window_of(&ud_fig, &fwin) ) {
		KT_ASSERT(FALSE);
		return;
	}
	bw = wm_obj_wid(&win);
	KT_ASSERT(bw > 0);
	if ( bw <= 0 || wm_ref(bw, &w) < E_OK ) return;
	if ( !ud_panel(&win, &tp) ) {
		KT_ASSERT(FALSE);
		return;
	}
	/*
	 * The figure beside the browser's window, made narrower when the
	 * screen has less room there, so that nothing covers it
	 */
	wm_screen_main_rect(&mr);
	k = ob_opn_obj(&fwin, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(k > 0);
	if ( k <= 0 ) return;
	knl_memset(&fp, 0, sizeof(fp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &fp, sizeof(fp), &asz);
	fw = fp.right - fp.left;
	fh = fp.bottom - fp.top;
	if ( fw > mr.right - w.outer.right - 20 ) fw = mr.right - w.outer.right - 20;
	KT_ASSERT(fw >= 120);
	fp.left = w.outer.right + 10;
	fp.top = w.outer.top + 40;
	fp.right = fp.left + fw;
	fp.bottom = fp.top + fh;
	fp.flags = OB_WP_SHOWN;
	(void)ob_wri_rec(k, OB_WR_PLACE, 0, &fp, sizeof(fp), &asz);
	tk_dly_tsk(200);
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &fp, sizeof(fp), &asz);
	ob_cls_obj(k);
	tm_printf((UB *)"  the browser at %d,%d-%d,%d, its panel's work area at %d,%d-%d,%d, the figure's at %d,%d-%d,%d\n",
		  w.outer.left, w.outer.top, w.outer.right, w.outer.bottom, tp.wleft, tp.wtop, tp.wright, tp.wbottom,
		  fp.wleft, fp.wtop, fp.wright, fp.wbottom);
	/* the browser in front again, its panel shown */
	(void)wm_focus(bw);
	tk_dly_tsk(800);

	/* pressed on the address in the field, and carried to the middle of the figure */
	x = tp.wleft + 6 + 32 * 4 + 4 + 40;
	y = ( tp.wtop + tp.wbottom ) / 2;
	tx = ( fp.wleft + fp.wright ) / 2;
	ty = ( fp.wtop + fp.wbottom ) / 2;
	while ( tm_log_read(&pos, (UB *)ud_log, UD_LOG) > 0 ) ;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	tk_dly_tsk(200);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	for ( i = 1; i <= 10; i++ ) {
		tk_dly_tsk(150);
		hid_ev(HID_EV_MOVE, 0, x + ( tx - x ) * i / 10, y + ( ty - y ) * i / 10, 0, 0);
	}
	tk_dly_tsk(300);
	hid_ev(HID_EV_BTN_UP, 0, tx, ty, 0, 0);
	KT_ASSERT(ud_wait(pos, "figure: asked to take links at ", NULL, 0, 100));
	KT_ASSERT(ud_wait(pos, "figure: dropped 1", NULL, 0, 100));
	if ( ud_wait(pos, "browser: page object ", line, sizeof(line), 100) ) {
		tm_printf((UB *)"  browser: page object %s\n", line);
		KT_ASSERT(find_text(line, (INT)knl_strlen(line), "its link put (0)") > 0);
		line[TS_UUID_STRLEN] = '\0';
		ud_got = (BOOL)( ts_str_to_uuid(line, &ud_made) >= E_OK );
	}
	KT_ASSERT(ud_got);
	/* the figure closed without being saved: the test deletes the object itself */
	(void)ob_del_obj(&fwin);
	tk_dly_tsk(500);
}

EXPORT void test_blink_urldrag( void )
{
	CONST char	*fj = "{\"name\":\"KTURL先\",\"applist\":{\"basic-figure-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
			      "\"window\":{\"pos\":{\"x\":20,\"y\":380},\"width\":320,\"height\":200}}";
	CONST char	*fx = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>\n";
	T_FSTAT		st;
	T_OBCRE		c;
	T_DTANS		an;
	TS_UUID		page;
	SZ		asz = 0;
	INT		n, rec = -1, i;
	ID		k;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	ud_got = FALSE;
	if ( !make_page(UD_URL, &page) ) return;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)fj;
	c.jsonsz = (SZ)knl_strlen(fj);
	KT_ASSERT_ER(ob_cre_obj(&c, &ud_fig), E_OK);
	k = ob_opn_obj(&ud_fig, OB_OP_ALL);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_apd_rec(k, OB_RT_TAD, 0, &rec), E_OK);
		KT_ASSERT_ER(ob_wri_rec(k, rec, 0, fx, (SZ)knl_strlen(fx), &asz), E_OK);
		ob_cls_obj(k);
	}
	if ( !srv_start(HTTP_PORT + 271) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&ud_fig);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		TS_UUID	fwin;

		/* the figure opened as the desktop opens it: 基本図形編集's process */
		KT_ASSERT_ER(ask_open(&ud_fig, &an, NULL), E_OK);
		for ( i = 0; i < 50 && !window_of(&ud_fig, &fwin); i++ ) tk_dly_tsk(100);
		KT_ASSERT(i < 50);
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=12000\n", NULL, urldrag_check), 0);
		desk_down();
	}
	srv_end();
	if ( ud_got ) {
		n = read_meta(&ud_made);
		tm_printf((UB *)"  its metadata: %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "\"name\": \"" UD_NAME "\"") > 0);
		KT_ASSERT(find_text(brmeta, n, "\"web-browser\"") > 0);
		KT_ASSERT(find_text(brmeta, n, "\"basic-text-editor\"") > 0);
		KT_ASSERT(find_text(brmeta, n, "\"title\": \"" UD_NAME "\"") > 0);
		n = read_text(&ud_made);
		tm_printf((UB *)"  its record 0: %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "<p>" UD_URL "</p>") > 0);
		KT_ASSERT(find_text(brmeta, n, "filename=\"URLドラッグ &amp; 実身\"") > 0);
		(void)ob_del_obj(&ud_made);
	}
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	(void)ob_del_obj(&ud_fig);
}

/*
 * Spelling (BROWSER_BLINK=1): "/sp" has a field and a paragraph, both
 * with words misspelt; the field is clicked into and a space typed (the
 * spelling is checked only for what the person works in).
 * The field's words get the red underline of a misspelling, the
 * paragraph's none: the pixels of red under each are counted.
 */
LOCAL INT	spell_field = -1, spell_plain = -1;

LOCAL INT reds( INT x0, INT y0, INT x1, INT y1 )
{
	INT	x, y, n = 0;

	for ( y = y0; y < y1; y++ ) {
		for ( x = x0; x < x1; x++ ) {
			UW	p = screen_px(x, y);
			INT	r = (INT)( ( p >> 16 ) & 0xFF ), g = (INT)( ( p >> 8 ) & 0xFF ), b = (INT)( p & 0xFF );

			if ( p != 0xFFFFFFFF && r > 160 && g < 110 && b < 110 ) n++;
		}
	}
	return n;
}

/* Whether the field's words have the red underline of a misspelling (as asserted) */
LOCAL BOOL spell_marked( void *arg )
{
	CONST T_OBWPOS	*wp = (CONST T_OBWPOS *)arg;

	spell_field = reds(wp->wleft + 10, wp->wtop + BAR_H + 10, wp->wleft + 410, wp->wtop + BAR_H + 52);
	return (BOOL)( spell_field > 10 );
}

LOCAL void spell_check( CONST TS_UUID *page )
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
	/* the page drawn (the field's white after its words) before it is clicked */
	(void)px_wait1(&wp, 380, 30, 0xFFFFFF, 0, SCREEN_WAIT, "the field");
	hid_ev(HID_EV_MOVE, 0, wp.wleft + 380, wp.wtop + BAR_H + 30, 0, 0);	/* into the field, after its words */
	hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 380, wp.wtop + BAR_H + 30, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 380, wp.wtop + BAR_H + 30, 0, 0);
	tk_dly_tsk(1000);
	type_key(0x2C, 0);		/* a space at the end of the field */
	/* looked at until the field's words are underlined */
	t = screen_wait(spell_marked, &wp, SCREEN_WAIT);
	spell_plain = reds(wp.wleft + 10, wp.wtop + BAR_H + 100, wp.wleft + 410, wp.wtop + BAR_H + 142);
	tm_printf((UB *)"  red under the field %d (%d ms), under the paragraph %d\n", spell_field,
		  ( t < 0 ) ? SCREEN_WAIT : t, spell_plain);
}

EXPORT void test_blink_spell( void )
{
	T_FSTAT	st;
	TS_UUID	page;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18143/sp", &page) ) return;
	if ( !srv_start(HTTP_PORT + 63) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	spell_field = spell_plain = -1;
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=\nquit=60000\n", NULL, spell_check), 0);
		desk_down();
	}
	srv_end();
	KT_ASSERT(spell_field > 10);
	KT_ASSERT_EQ(spell_plain, 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A folder chosen by a page (BROWSER_BLINK=1): a folder of the file layer
 * ("fsadir": a.txt and the folder sub with b.txt) taken in as a real
 * object (a figure of links), whose link is put in the tray. The page's
 * button opens showDirectoryPicker; panel 6 is answered with its first
 * link. The page lists the folder and the one in it, reads a.txt and
 * writes c.txt; what it changed is taken in as a new real object, whose
 * link goes into the tray.
 */
LOCAL void dir_check( CONST TS_UUID *page )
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
	tk_dly_tsk(1500);
	x = wp.wleft + 30;
	y = wp.wtop + BAR_H + 18;
	hid_ev(HID_EV_MOVE, 0, x, y + 60, 0, 0);	/* the file input: a folder's files */
	hid_ev(HID_EV_BTN_DOWN, 0, x, y + 60, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y + 60, 0, 0);
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 了解: the first link */
	tk_dly_tsk(3000);
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 了解: the first link */
	tk_dly_tsk(6000);
}

LOCAL BOOL dir_file( CONST char *path, CONST char *text )
{
	INT	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);

	if ( fd < 0 ) return FALSE;
	(void)fs_write(fd, text, (SZ)knl_strlen(text));
	fs_close(fd);
	return TRUE;
}

EXPORT void test_blink_dir( void )
{
	T_FSTAT		st;
	TS_UUID		page, dir;
	T_TRREC		r;
	T_XFUFS		*fs;
	T_XFUTREE	t;
	char		id[40], frag[256];
	INT		n, before;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	(void)fs_mkdir("/boot/fsadir");
	(void)fs_mkdir("/boot/fsadir/sub");
	if ( !dir_file("/boot/fsadir/a.txt", "aaa") || !dir_file("/boot/fsadir/sub/b.txt", "bbb") ) {
		KT_SKIP("no file system");
	}
	fs = (T_XFUFS *)Kmalloc(sizeof(T_XFUFS));
	KT_ASSERT(fs != NULL);
	if ( fs == NULL ) return;
	KT_ASSERT_ER(xfu_fs_tree(fs, "/boot", &t), E_OK);
	KT_ASSERT_ER(xfu_import(&t, (CONST UB *)"fsadir", NULL, NULL, &dir), E_OK);
	Kfree(fs);
	(void)ts_uuid_to_str(&dir, id, sizeof(id));
	n = tm_sprintf((UB *)frag, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure><link id=\"%s_0.xtad\""
		       " name=\"fsadir\"/></figure></tad>", id);
	(void)tr_clr_tra();
	knl_memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = frag;
	r.size = n;
	KT_ASSERT(tr_psh_dat(&r, 1, (CONST UB *)"fsadir") >= E_OK);
	before = saved_links();
	if ( !make_page("http://127.0.0.1:18140/dirp", &page) ) {
		(void)ob_del_obj(&dir);
		return;
	}
	if ( !srv_start(HTTP_PORT + 60) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&dir);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, dir_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "dir fsadir|a.txt:file,sub:directory|b.txt|aaa|written") > 0);
	KT_ASSERT(find_text(brmeta, n, "up=fsadir/a.txt:aaa,fsadir/sub/b.txt:bbb") > 0);
	KT_ASSERT_EQ(saved_links(), before + 1);	/* the folder as the page left it */
	(void)tr_clr_tra();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	(void)ob_del_obj(&dir);
}

/*
 * Find in the page (BROWSER_BLINK=1): "/find" (see page_find). Ctrl+F asks
 * for the words on the browser's panel, "apple" and Enter go to the first
 * match; F3 twice goes down to the second and the third (the view
 * scrolls), Shift+F3 back to the second. The active match is marked in
 * Chrome's orange.
 */
LOCAL INT	find_orange = -1;

/* Whether the active match's orange is on the screen (as asserted) */
LOCAL BOOL find_marked( void *arg )
{
	find_orange = count_px((CONST T_OBWPOS *)arg, 0xFF9632, 24, 2);
	return (BOOL)( find_orange > 50 );
}

LOCAL void find_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		was, t;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	/* the page drawn (its white ground) before it is clicked */
	(void)px_wait1(&wp, 400, 300, 0xFFFFFF, 0, SCREEN_WAIT, "the page");
	hid_ev(HID_EV_MOVE, 0, wp.wleft + 400, wp.wtop + BAR_H + 300, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, wp.wleft + 400, wp.wtop + BAR_H + 300, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, wp.wleft + 400, wp.wtop + BAR_H + 300, 0, 0);
	tk_dly_tsk(800);
	was = panels_up();
	type_key(0x09, 0x01);			/* Ctrl+F */
	if ( !panel_came(was, SCREEN_WAIT) ) not_came("the panel of the words");
	type_key(0x04, 0);			/* "apple" */
	type_key(0x13, 0);
	type_key(0x13, 0);
	type_key(0x0F, 0);
	type_key(0x08, 0);
	tk_dly_tsk(300);
	type_key(0x28, 0);			/* 了解 */
	/* each step waited for on the message line, which says the active match of the three */
	if ( !msg_came("1 / 3", SCREEN_WAIT) ) not_came("the first match");
	type_key(0x3C, 0);			/* F3 */
	if ( !msg_came("2 / 3", SCREEN_WAIT) ) not_came("the second match");
	type_key(0x3C, 0);			/* F3 */
	if ( !msg_came("3 / 3", SCREEN_WAIT) ) not_came("the third match");
	type_key(0x3C, 0x02);			/* Shift+F3 */
	if ( !msg_came("2 / 3", SCREEN_WAIT) ) not_came("the second match again");
	t = screen_wait(find_marked, &wp, SCREEN_WAIT);
	tm_printf((UB*)"  the active match's orange: %d pixels (%d ms)\n", find_orange, ( t < 0 ) ? SCREEN_WAIT : t);
}

EXPORT void test_blink_find( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18154/find", &page) ) return;
	if ( !srv_start(HTTP_PORT + 74) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		/* the view scrolled to the second match, the third, the second again */
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=find 12\nquitwhen=,27\nquitwhen=,12\nquit=90000\n",
					 NULL, find_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	/* the second match in the middle of the view, then the third, then the second again */
	KT_ASSERT(find_text(brmeta, n, "find 12") > 0);
	KT_ASSERT(find_text(brmeta, n, ",27") > 0);
	KT_ASSERT(find_text(brmeta, n, ",12") > 0);
	KT_ASSERT(find_orange > 50);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Animations of clip-path and background-color (BROWSER_BLINK=1):
 * "/clipa" (see page_clipa). There is no compositor thread, so they are
 * animated and painted on the page's thread; the browser must go on
 * painting them and end by itself. The check counts the red of the box
 * clipped by its animation.
 */
LOCAL INT	clipa_red = -1;

/* Whether the box clipped by its animation shows its red (as asserted) */
LOCAL BOOL clipa_drawn( void *arg )
{
	clipa_red = count_px((CONST T_OBWPOS *)arg, 0xC80000, 8, 2);
	return (BOOL)( clipa_red > 300 );
}

LOCAL void clipa_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		t;

	clipa_red = -1;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	t = screen_wait(clipa_drawn, &wp, SCREEN_WAIT);
	tm_printf((UB*)"  clipped box's red: %d pixels (%d ms)\n", clipa_red, ( t < 0 ) ? SCREEN_WAIT : t);
}

EXPORT void test_blink_clipa( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18179/clipa", &page) ) return;
	if ( !srv_start(HTTP_PORT + 99) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=cp=moved\nquitwhen=tr=running\nquitwhen=n=3\n"
				 "quitwhen=end=ok\nquit=60000\n", NULL, clipa_check), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "cp=moved") > 0);
	KT_ASSERT(find_text(brmeta, n, "tr=running") > 0);
	KT_ASSERT(find_text(brmeta, n, "n=3") > 0);
	KT_ASSERT(find_text(brmeta, n, "end=ok") > 0);
	KT_ASSERT(clipa_red > 300);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

#else
EXPORT void test_blink_dialog( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_clip( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_file( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_drag( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_urldrag( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_dir( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_spell( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_clipa( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_find( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_caret( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_ctrll( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_input( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_hwheel( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_barstep( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
