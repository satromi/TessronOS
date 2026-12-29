/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_gpu.c
 *	The GPU: WebGL, WebGPU, WebNN, the page rastered on it, and the GPU
 *	process.
 */

#include "ktest_v8_int.h"

/*
 * The page of test_blink_gpu: what Skia draws differently on the GPU --
 * a box with rounded corners, a gradient and a shadow, text, a box of one
 * colour, an image -- and a canvas whose 2D context fills it orange, a
 * blue circle, a gradient and text, writes a green square with
 * putImageData and is drawn into a second canvas with drawImage; WebGL's
 * red triangle on blue; a video ("/g.webm") of one colour, played muted
 * in a loop. The title says what getImageData read of the canvases (the
 * orange, the circle, the square, and the second canvas's copy of the
 * orange), what WebGL drew, and after 2.5 s whether frames of the video
 * were shown.
 */
LOCAL CONST char page_gpu[] =
	"<!DOCTYPE html><html><head><title>gpu</title><style>"
	"body{margin:0;background:#fff;font:16px sans-serif}"
	"#r{position:absolute;left:20px;top:20px;width:200px;height:60px;border-radius:12px;"
	"background:linear-gradient(90deg,rgb(255,0,0),rgb(0,0,255));box-shadow:4px 4px 6px rgba(0,0,0,0.5)}"
	"#b{position:absolute;left:20px;top:100px;width:100px;height:50px;background:rgb(0,160,80)}"
	"#t{position:absolute;left:240px;top:20px;width:320px}</style></head><body>"
	"<div id=\"r\"></div><div id=\"b\"></div><p id=\"t\">GPU で描く頁。 Ganesh on OpenGL ES.</p>"
	"<img src=\"/i.png\" width=64 height=64 style=\"position:absolute;left:140px;top:100px\">"
	"<canvas id=\"c\" width=256 height=160 style=\"position:absolute;left:20px;top:180px\"></canvas>"
	"<canvas id=\"d\" width=160 height=100 style=\"position:absolute;left:20px;top:360px\"></canvas>"
	"<canvas id=\"w\" width=64 height=64 style=\"position:absolute;left:300px;top:180px\"></canvas>"
	"<video id=\"v\" src=\"/g.webm\" width=128 height=96 autoplay muted loop"
	" style=\"position:absolute;left:400px;top:180px\"></video>"
	"<script>var c = document.getElementById('c').getContext('2d');"
	"c.fillStyle = 'rgb(250,160,0)'; c.fillRect(0, 0, 256, 160);"
	"c.fillStyle = 'rgb(0,0,200)'; c.beginPath(); c.arc(64, 80, 40, 0, Math.PI * 2); c.fill();"
	"var lg = c.createLinearGradient(128, 0, 256, 0); lg.addColorStop(0, '#000'); lg.addColorStop(1, '#fff');"
	"c.fillStyle = lg; c.fillRect(128, 100, 128, 60);"
	"c.fillStyle = '#000'; c.font = '20px sans-serif'; c.fillText('canvas 2D', 120, 40);"
	"var im = c.createImageData(16, 16); for (var i = 0; i < 1024; i += 4) {"
	" im.data[i] = 0; im.data[i + 1] = 200; im.data[i + 2] = 0; im.data[i + 3] = 255; }"
	"c.putImageData(im, 200, 60);"
	"function px(g, x, y) { var p = g.getImageData(x, y, 1, 1).data; return p[0] + '.' + p[1] + '.' + p[2]; }"
	"var d = document.getElementById('d').getContext('2d'); d.drawImage(c.canvas, 0, 0, 160, 100);"
	"var r = 'cv ' + px(c, 10, 10) + '/' + px(c, 64, 80) + '/' + px(c, 208, 68) + '/' + px(d, 5, 5);"
	"var gl = document.getElementById('w').getContext('webgl');"
	"if (gl) { gl.clearColor(0, 0.5, 1, 1); gl.clear(gl.COLOR_BUFFER_BIT);"
	"var vs = gl.createShader(gl.VERTEX_SHADER);"
	"gl.shaderSource(vs, 'attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }');"
	"gl.compileShader(vs);"
	"var fs = gl.createShader(gl.FRAGMENT_SHADER);"
	"gl.shaderSource(fs, 'precision mediump float; void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }');"
	"gl.compileShader(fs);"
	"var pr = gl.createProgram(); gl.attachShader(pr, vs); gl.attachShader(pr, fs); gl.linkProgram(pr);"
	"gl.useProgram(pr); var b = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, b);"
	"gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-0.5, -0.5, 0.5, -0.5, 0, 0.5]), gl.STATIC_DRAW);"
	"var l = gl.getAttribLocation(pr, 'p'); gl.enableVertexAttribArray(l);"
	"gl.vertexAttribPointer(l, 2, gl.FLOAT, false, 0, 0); gl.drawArrays(gl.TRIANGLES, 0, 3); r += ' gl'; }"
	"document.title = r;"
	"var v = document.getElementById('v');"
	"setTimeout(function () { var q = v.getVideoPlaybackQuality().totalVideoFrames;"
	" document.title = r + ' video ' + (q > 0 ? 'shown' : 'none'); }, 2500);"
	"</script></body></html>";

/*
 * The page of test_blink_gpulost: a box, and a canvas (2D, large enough to
 * be on the GPU) drawn again every 200 ms, orange with a blue circle; the
 * title says what getImageData reads of it, every 500 ms
 */
LOCAL CONST char page_gpl[] =
	"<!DOCTYPE html><html><head><title>gpl</title><style>body{margin:0;background:#fff}"
	"#b{position:absolute;left:20px;top:100px;width:100px;height:50px;background:rgb(0,160,80)}</style></head><body>"
	"<div id=\"b\"></div>"
	"<canvas id=\"c\" width=256 height=160 style=\"position:absolute;left:20px;top:180px\"></canvas>"
	"<script>var c = document.getElementById('c').getContext('2d');"
	"function draw() { c.fillStyle = 'rgb(250,160,0)'; c.fillRect(0, 0, 256, 160);"
	" c.fillStyle = 'rgb(0,0,200)'; c.beginPath(); c.arc(64, 80, 40, 0, Math.PI * 2); c.fill();"
	" setTimeout(draw, 200); }"
	"draw();"
	"function px(x, y) { var p = c.getImageData(x, y, 1, 1).data; return p[0] + '.' + p[1] + '.' + p[2]; }"
	"setInterval(function () { document.title = 'gpl ' + px(10, 10) + '/' + px(64, 80); }, 500);"
	"</script></body></html>";

/*
 * The page of test_blink_glproc: a WebGL canvas that keeps its context
 * when it is lost (preventDefault) and is cleared every 200 ms, red
 * before a restore and green after, one pixel read back; a draw ANGLE
 * refuses (a vertex buffer too small for it, which Blink leaves to ANGLE:
 * getError's code in "err");
 * a WebGL 2 context cleared blue. The title says the losses, the restores
 * and the pixels.
 */
LOCAL CONST char page_glp[] =
	"<!DOCTYPE html><html><head><title>glp</title></head><body><canvas id=\"c\" width=64 height=64></canvas><script>"
	"var r = { lost: 0, restored: 0 }, c = document.getElementById('c'), g = c.getContext('webgl');"
	"function done() { document.title = 'glp ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"c.addEventListener('webglcontextlost', function (e) { e.preventDefault(); r.lost++; done(); });"
	"c.addEventListener('webglcontextrestored', function () { r.restored++; done(); });"
	"r.gl1 = g ? 'yes' : 'no';"
	"if (g) { var s = g.createShader(g.VERTEX_SHADER), f = g.createShader(g.FRAGMENT_SHADER), p = g.createProgram();"
	" g.shaderSource(s, 'attribute vec4 a; void main() { gl_Position = a; }');"
	" g.shaderSource(f, 'precision mediump float; void main() { gl_FragColor = vec4(1.0); }');"
	" g.compileShader(s); g.compileShader(f); g.attachShader(p, s); g.attachShader(p, f); g.bindAttribLocation(p, 0, 'a');"
	" g.linkProgram(p); g.useProgram(p); g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer());"
	" g.bufferData(g.ARRAY_BUFFER, 4, g.STATIC_DRAW); g.vertexAttribPointer(0, 4, g.FLOAT, false, 0, 0);"
	" g.enableVertexAttribArray(0); g.drawArrays(g.TRIANGLES, 0, 3); r.err = g.getError();"
	" g.disableVertexAttribArray(0); g.useProgram(null); }"
	"var g2 = document.createElement('canvas').getContext('webgl2'); r.gl2 = g2 ? 'yes' : 'no';"
	"if (g2) { g2.clearColor(0, 0, 1, 1); g2.clear(g2.COLOR_BUFFER_BIT); var q = new Uint8Array(4);"
	" g2.readPixels(0, 0, 1, 1, g2.RGBA, g2.UNSIGNED_BYTE, q); r.gl2px = q.join('.'); }"
	"function draw() { if (g && !g.isContextLost()) { g.clearColor(r.restored ? 0 : 1, r.restored ? 1 : 0, 0, 1);"
	" g.clear(g.COLOR_BUFFER_BIT); var p = new Uint8Array(4); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, p);"
	" r.px = p.join('.'); } done(); setTimeout(draw, 200); }"
	"draw();"
	"</script></body></html>";

/*
 * The page of test_blink_glproc's fourth part: a WebGL canvas on the page,
 * drawn every 200 ms, green with its upper half (GL's rows 32 to 63)
 * blue. On the screen the blue must be above the green: the frame is the
 * colour buffer (bottom up) drawn as it is
 */
LOCAL CONST char page_glo[] =
	"<!DOCTYPE html><html><head><title>glo</title></head><body style=\"margin:0\">"
	"<canvas id=\"c\" width=64 height=64 style=\"position:absolute;left:20px;top:20px\"></canvas><script>"
	"var n = 0, g = document.getElementById('c').getContext('webgl');"
	"function draw() { if (g) { g.disable(g.SCISSOR_TEST); g.clearColor(0, 1, 0, 1); g.clear(g.COLOR_BUFFER_BIT);"
	" g.enable(g.SCISSOR_TEST); g.scissor(0, 32, 64, 32); g.clearColor(0, 0, 1, 1); g.clear(g.COLOR_BUFFER_BIT);"
	" g.disable(g.SCISSOR_TEST); n++; } document.title = 'glo gl=' + (g ? 'yes' : 'no') + ' n=' + (n > 5 ? 'many' : n);"
	" setTimeout(draw, 200); }"
	"draw();"
	"</script></body></html>";

/*
 * The page of test_blink_gltex. Textures made in a WebGL 1 and a WebGL 2
 * context from an array (texImage2D), the PNG and the JPEG of one colour
 * (/i.png, /i.jpg; mipmaps made), a small canvas whose size is not a power
 * of two, a 256 x 256 canvas (rastered on the GPU with "gpu=on"), an
 * ImageBitmap; in WebGL 2 also texStorage2D and texSubImage2D of the PNG,
 * an R8 texture, and a layer of a 2D array texture (texImage3D). Each is
 * drawn into a framebuffer and a pixel read back: "texbad" names those
 * whose colour is not the source's (their pixel under their name).
 * The canvas on the page is drawn at every animation frame: red until 1.5 s
 * after the textures are done (frames of it shown meanwhile), then green
 * with its upper half (GL's rows 32 to 63) the PNG's blue. "raf" is the
 * frame callbacks a second from then, counted over 2 s.
 */
LOCAL CONST char page_gltx[] =
	"<!DOCTYPE html><html><head><title>gltx</title></head><body style=\"margin:0\">"
	"<canvas id=\"v\" width=64 height=64 style=\"position:absolute;left:20px;top:20px\"></canvas><script>"
	"var r = {}, bad = [], ok = 0, nraf = 0, phase = 0, vg = document.getElementById('v').getContext('webgl'), vt, vq,"
	" ipng = new Image(), ijpg = new Image(), ibmp, left = 2;"
	"function done() { document.title = 'gltx ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function prog(g, kind) {"
	" var vs = kind ? '#version 300 es\\nin vec2 p; out vec2 v; void main() { v = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }'"
	"  : 'attribute vec2 p; varying vec2 v; void main() { v = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }';"
	" var fs = kind == 2 ? '#version 300 es\\nprecision mediump float; precision mediump sampler2DArray; in vec2 v;"
	" uniform sampler2DArray s; out vec4 o; void main() { o = texture(s, vec3(v, 1.0)); }'"
	"  : kind ? '#version 300 es\\nprecision mediump float; in vec2 v; uniform sampler2D s; out vec4 o; void main() { o = texture(s, v); }'"
	"  : 'precision mediump float; varying vec2 v; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, v); }';"
	" var a = g.createShader(g.VERTEX_SHADER), b = g.createShader(g.FRAGMENT_SHADER), q = g.createProgram();"
	" g.shaderSource(a, vs); g.shaderSource(b, fs); g.compileShader(a); g.compileShader(b);"
	" g.attachShader(q, a); g.attachShader(q, b); g.bindAttribLocation(q, 0, 'p'); g.linkProgram(q); return q; }"
	"function quad(g) { g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer());"
	" g.bufferData(g.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), g.STATIC_DRAW);"
	" g.enableVertexAttribArray(0); g.vertexAttribPointer(0, 2, g.FLOAT, false, 0, 0); }"
	"function mk(g, target) { var t = g.createTexture(); g.activeTexture(g.TEXTURE0); g.bindTexture(target, t); return t; }"
	"function par(g, target, mip) { if (mip) g.generateMipmap(target);"
	" g.texParameteri(target, g.TEXTURE_MIN_FILTER, mip ? g.LINEAR_MIPMAP_LINEAR : g.LINEAR);"
	" g.texParameteri(target, g.TEXTURE_MAG_FILTER, g.LINEAR);"
	" g.texParameteri(target, g.TEXTURE_WRAP_S, g.CLAMP_TO_EDGE); g.texParameteri(target, g.TEXTURE_WRAP_T, g.CLAMP_TO_EDGE); }"
	"function look(g, q, target, t) { var c = mk(g, g.TEXTURE_2D);"
	" g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, 4, 4, 0, g.RGBA, g.UNSIGNED_BYTE, null);"
	" var f = g.createFramebuffer(); g.bindFramebuffer(g.FRAMEBUFFER, f);"
	" g.framebufferTexture2D(g.FRAMEBUFFER, g.COLOR_ATTACHMENT0, g.TEXTURE_2D, c, 0); g.bindTexture(g.TEXTURE_2D, null);"
	" g.viewport(0, 0, 4, 4); g.useProgram(q); g.bindTexture(target, t);"
	" g.uniform1i(g.getUniformLocation(q, 's'), 0); g.drawArrays(g.TRIANGLE_STRIP, 0, 4);"
	" var p = new Uint8Array(4); g.readPixels(1, 1, 1, 1, g.RGBA, g.UNSIGNED_BYTE, p);"
	" g.bindFramebuffer(g.FRAMEBUFFER, null); g.deleteFramebuffer(f); g.deleteTexture(c); return p; }"
	"function judge(k, p, w, tol) { var good = true; for (var i = 0; i < 3; i++) if (Math.abs(p[i] - w[i]) > tol) good = false;"
	" if (good) ok++; else { bad.push(k); r[k] = p.join('.'); } }"
	"function canvas(w, h, colour) { var c = document.createElement('canvas'); c.width = w; c.height = h;"
	" var x = c.getContext('2d'); x.fillStyle = colour; x.fillRect(0, 0, w, h); return c; }"
	"function run(g, w, es3) { var q = prog(g, es3 ? 1 : 0), k = 'w' + w, t, d = new Uint8Array(64);"
	" quad(g); for (var i = 0; i < 64; i++) d[i] = [10, 200, 30, 255][i % 4];"
	" t = mk(g, g.TEXTURE_2D); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, 4, 4, 0, g.RGBA, g.UNSIGNED_BYTE, d); par(g, g.TEXTURE_2D, false);"
	" judge(k + 'buf', look(g, q, g.TEXTURE_2D, t), [10, 200, 30], 2);"
	" t = mk(g, g.TEXTURE_2D); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, ipng); par(g, g.TEXTURE_2D, true);"
	" judge(k + 'png', look(g, q, g.TEXTURE_2D, t), [0, 0, 200], 4);"
	" t = mk(g, g.TEXTURE_2D); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, ijpg); par(g, g.TEXTURE_2D, true);"
	" judge(k + 'jpg', look(g, q, g.TEXTURE_2D, t), [200, 100, 0], 16);"
	" t = mk(g, g.TEXTURE_2D); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, canvas(30, 20, 'rgb(30,60,220)'));"
	" par(g, g.TEXTURE_2D, false); judge(k + 'c2d', look(g, q, g.TEXTURE_2D, t), [30, 60, 220], 2);"
	" t = mk(g, g.TEXTURE_2D); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, canvas(256, 256, 'rgb(220,40,90)'));"
	" par(g, g.TEXTURE_2D, true); judge(k + 'cbig', look(g, q, g.TEXTURE_2D, t), [220, 40, 90], 2);"
	" t = mk(g, g.TEXTURE_2D); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, ibmp); par(g, g.TEXTURE_2D, true);"
	" judge(k + 'bmp', look(g, q, g.TEXTURE_2D, t), [0, 0, 200], 4);"
	" if (es3) {"
	"  t = mk(g, g.TEXTURE_2D); g.texStorage2D(g.TEXTURE_2D, 5, g.RGBA8, 16, 16);"
	"  g.texSubImage2D(g.TEXTURE_2D, 0, 0, 0, g.RGBA, g.UNSIGNED_BYTE, ipng); par(g, g.TEXTURE_2D, true);"
	"  judge(k + 'st', look(g, q, g.TEXTURE_2D, t), [0, 0, 200], 4);"
	"  t = mk(g, g.TEXTURE_2D); g.pixelStorei(g.UNPACK_ALIGNMENT, 1);"
	"  g.texImage2D(g.TEXTURE_2D, 0, g.R8, 3, 3, 0, g.RED, g.UNSIGNED_BYTE, new Uint8Array(9).fill(150));"
	"  g.pixelStorei(g.UNPACK_ALIGNMENT, 4); par(g, g.TEXTURE_2D, false); judge(k + 'r8', look(g, q, g.TEXTURE_2D, t), [150, 0, 0], 2);"
	"  var a3 = new Uint8Array(128); for (var i = 0; i < 128; i++) a3[i] = i < 64 ? [255, 0, 0, 255][i % 4] : [40, 90, 160, 255][i % 4];"
	"  t = mk(g, g.TEXTURE_2D_ARRAY); g.texImage3D(g.TEXTURE_2D_ARRAY, 0, g.RGBA8, 4, 4, 2, 0, g.RGBA, g.UNSIGNED_BYTE, a3);"
	"  par(g, g.TEXTURE_2D_ARRAY, false); judge(k + 'a3d', look(g, prog(g, 2), g.TEXTURE_2D_ARRAY, t), [40, 90, 160], 2); }"
	" r['err' + w] = g.getError(); }"
	"function vis() { vq = prog(vg, 0); quad(vg); vt = mk(vg, vg.TEXTURE_2D);"
	" vg.texImage2D(vg.TEXTURE_2D, 0, vg.RGBA, vg.RGBA, vg.UNSIGNED_BYTE, ipng); par(vg, vg.TEXTURE_2D, true); }"
	"function frame() { nraf++; if (vg) { vg.viewport(0, 0, 64, 64); vg.clearColor(phase ? 0 : 1, phase ? 1 : 0, 0, 1);"
	" vg.clear(vg.COLOR_BUFFER_BIT);"
	" if (phase) { vg.viewport(0, 32, 64, 32); vg.useProgram(vq); vg.activeTexture(vg.TEXTURE0); vg.bindTexture(vg.TEXTURE_2D, vt);"
	"  vg.uniform1i(vg.getUniformLocation(vq, 's'), 0); vg.drawArrays(vg.TRIANGLE_STRIP, 0, 4); } }"
	" requestAnimationFrame(frame); }"
	"async function go() { try { ibmp = await createImageBitmap(ipng);"
	" run(document.createElement('canvas').getContext('webgl'), 1, false);"
	" var g2 = document.createElement('canvas').getContext('webgl2'); r.gl2 = g2 ? 'yes' : 'no'; if (g2) run(g2, 2, true);"
	" if (vg) vis(); } catch (e) { r.exc = e.name + ':' + e.message; }"
	" r.texok = ok; r.texbad = bad.length ? bad.join(',') : 'none'; r.gl1 = vg ? 'yes' : 'no'; done();"
	" setTimeout(function () { phase = 1; var n0 = nraf;"
	"  setTimeout(function () { r.raf = Math.round(( nraf - n0 ) / 2); done(); }, 2000); }, 1500); }"
	"ipng.onload = ijpg.onload = function () { if (--left == 0) go(); };"
	"ipng.onerror = ijpg.onerror = function () { r.img = 'error'; done(); };"
	"ipng.src = '/i.png'; ijpg.src = '/i.jpg'; requestAnimationFrame(frame);"
	"</script></body></html>";

/*
 * The page of test_blink_capture: what a page sees of cameras,
 * microphones and speech on a machine without them -- the devices
 * listed, getUserMedia, the voices, an utterance, a recognition -- and
 * MediaRecorder recording a canvas's captureStream.
 */
/*
 * The page of test_blink_webgpu: an adapter and a device; a compute
 * shader doubling and adding one to four numbers, read back by mapping a
 * buffer; a canvas cleared green with a red triangle over its lower left
 * half, drawn into a 2D canvas and read there. The canvas's texture of
 * that frame, used again two frames later, must have been destroyed when
 * the frame ended (a validation error in its submit), and the frame
 * after it is drawn the same.
 */
LOCAL CONST char page_wgpu[] =
	"<!DOCTYPE html><html><head><title>wgpu</title></head><body style=\"margin:0\">"
	"<canvas id=\"c\" width=\"64\" height=\"64\" style=\"position:absolute;left:20px;top:20px\"></canvas>"
	"<canvas id=\"d\" width=\"64\" height=\"64\" style=\"position:absolute;left:100px;top:20px\"></canvas>"
	"<script>var r = [];"
	"function done() { document.title = 'wgpu ' + r.join(' '); }"
	"async function run() { try {"
	" if (!navigator.gpu) { r.push('gpu=none'); done(); return; }"
	" var a = await navigator.gpu.requestAdapter();"
	" if (!a) { r.push('adapter=null'); done(); return; }"
	" r.push('adapter=' + (a.features.has('core-features-and-limits') ? 'core' : 'compatibility'));"
	" var dev = await a.requestDevice(); var errs = 0;"
	" dev.addEventListener('uncapturederror', function (ev) { errs++; console.log('webgpu error: ' + ev.error.message); });"
	" var m = dev.createShaderModule({ code: '@group(0) @binding(0) var<storage, read_write> d: array<u32>;"
	" @compute @workgroup_size(4) fn main(@builtin(global_invocation_id) i: vec3u) { d[i.x] = d[i.x] * 2u + 1u; }' });"
	" var p = dev.createComputePipeline({ layout: 'auto', compute: { module: m, entryPoint: 'main' } });"
	" var b = dev.createBuffer({ size: 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST });"
	" dev.queue.writeBuffer(b, 0, new Uint32Array([1, 2, 3, 40]));"
	" var rb = dev.createBuffer({ size: 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });"
	" var e = dev.createCommandEncoder(); var cp = e.beginComputePass(); cp.setPipeline(p);"
	" cp.setBindGroup(0, dev.createBindGroup({ layout: p.getBindGroupLayout(0), entries: [{ binding: 0, resource: { buffer: b } }] }));"
	" cp.dispatchWorkgroups(1); cp.end(); e.copyBufferToBuffer(b, 0, rb, 0, 16); dev.queue.submit([e.finish()]);"
	" await rb.mapAsync(GPUMapMode.READ); r.push('cs=' + Array.from(new Uint32Array(rb.getMappedRange())).join('.')); rb.unmap();"
	" var ctx = document.getElementById('c').getContext('webgpu'); var fmt = navigator.gpu.getPreferredCanvasFormat();"
	" ctx.configure({ device: dev, format: fmt, alphaMode: 'opaque' });"
	" var sm = dev.createShaderModule({ code: '@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {"
	" var p = array(vec2f(-1, -1), vec2f(1, -1), vec2f(-1, 1)); return vec4f(p[i], 0, 1); }"
	" @fragment fn fs() -> @location(0) vec4f { return vec4f(1, 0, 0, 1); }' });"
	" var rp = dev.createRenderPipeline({ layout: 'auto', vertex: { module: sm, entryPoint: 'vs' },"
	"  fragment: { module: sm, entryPoint: 'fs', targets: [{ format: fmt }] } });"
	" var e2 = dev.createCommandEncoder(); var pass = e2.beginRenderPass({ colorAttachments: [{"
	"  view: ctx.getCurrentTexture().createView(), clearValue: { r: 0, g: 0.5, b: 0, a: 1 }, loadOp: 'clear', storeOp: 'store' }] });"
	" pass.setPipeline(rp); pass.draw(3); pass.end(); dev.queue.submit([e2.finish()]);"
	" await dev.queue.onSubmittedWorkDone();"
	" var g = document.getElementById('d').getContext('2d'); g.drawImage(document.getElementById('c'), 0, 0);"
	" function px(x, y) { var d = g.getImageData(x, y, 1, 1).data; return d[0] + '.' + d[1] + '.' + d[2]; }"
	" r.push('px=' + px(8, 56) + '/' + px(56, 8)); r.push('fmt=' + fmt); r.push('errs=' + errs);"
	" var t0 = ctx.getCurrentTexture(); var framed = await Promise.race(["
	"  new Promise(function (f) { requestAnimationFrame(function () { requestAnimationFrame(function () { f(true); }); }); }),"
	"  new Promise(function (f) { setTimeout(function () { f(false); }, 3000); })]);"
	" if (!framed) { r.push('expired=noframe'); } else {"
	"  var t1 = ctx.getCurrentTexture(); dev.pushErrorScope('validation');"
	"  var e3 = dev.createCommandEncoder(); var p3 = e3.beginRenderPass({ colorAttachments: [{"
	"   view: t0.createView(), clearValue: { r: 0, g: 0, b: 1, a: 1 }, loadOp: 'clear', storeOp: 'store' }] });"
	"  p3.end(); dev.queue.submit([e3.finish()]);"
	"  var ve = await dev.popErrorScope(); r.push('expired=' + (ve ? 'destroyed' : 'alive'));"
	"  var e4 = dev.createCommandEncoder(); var p4 = e4.beginRenderPass({ colorAttachments: [{"
	"   view: t1.createView(), clearValue: { r: 0, g: 0.5, b: 0, a: 1 }, loadOp: 'clear', storeOp: 'store' }] });"
	"  p4.setPipeline(rp); p4.draw(3); p4.end(); dev.queue.submit([e4.finish()]); }"
	" } catch (x) { r.push('err=' + x.name + ':' + x.message); } done(); }"
	"run();</script></body></html>";

/*
 * The page of test_blink_webnn: a WebNN graph on the processor. A matrix
 * product with a constant, less a scalar, through relu, and its softmax
 * by rows; a convolution and a max pooling of a 3x3 picture; an integer
 * sum and a cast; the context's limits
 */
LOCAL CONST char page_webnn[] =
	"<!DOCTYPE html><html><head><title>webnn</title></head><body><script>var r = {};"
	"function done() { document.title = 'webnn ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function show(a, d) { return Array.from(a).map(function (x) { return d ? x.toFixed(d) : x; }).join(','); }"
	"async function run() {"
	" r.ml = typeof navigator.ml; done();"
	" try {"
	"  var ctx = await navigator.ml.createContext(); var b = new MLGraphBuilder(ctx);"
	"  var lim = ctx.opSupportLimits(); r.lim = lim.input.dataTypes.indexOf('float32') >= 0 && lim.input.dataTypes.indexOf('int32') >= 0;"
	"  var d22 = { dataType: 'float32', shape: [2, 2] };"
	"  var a = b.input('a', d22), c = b.constant(d22, new Float32Array([1, 2, 3, 4]));"
	"  var m = b.matmul(a, c);"
	"  var out = b.relu(b.sub(m, b.constant({ dataType: 'float32', shape: [] }, new Float32Array([3]))));"
	"  var soft = b.softmax(m, 1);"
	"  var x = b.input('x', { dataType: 'float32', shape: [1, 1, 3, 3] });"
	"  var conv = b.conv2d(x, b.constant({ dataType: 'float32', shape: [1, 1, 2, 2] }, new Float32Array([1, 2, 3, 4])));"
	"  var pool = b.maxPool2d(x, { windowDimensions: [2, 2] });"
	"  var i = b.input('i', { dataType: 'int32', shape: [3] });"
	"  var isum = b.add(i, b.constant({ dataType: 'int32', shape: [3] }, new Int32Array([10, 20, 30])));"
	"  var icast = b.cast(i, 'float32');"
	"  var g = await b.build({ out: out, soft: soft, conv: conv, pool: pool, isum: isum, icast: icast });"
	"  async function t(desc, w) { return ctx.createTensor(Object.assign({}, desc, w ? { writable: true } : { readable: true })); }"
	"  var ta = await t(d22, 1), tx = await t({ dataType: 'float32', shape: [1, 1, 3, 3] }, 1), ti = await t({ dataType: 'int32', shape: [3] }, 1);"
	"  var to = await t(d22), ts = await t(d22), tc = await t({ dataType: 'float32', shape: [1, 1, 2, 2] }), tp = await t({ dataType: 'float32', shape: [1, 1, 2, 2] });"
	"  var tis = await t({ dataType: 'int32', shape: [3] }), tic = await t({ dataType: 'float32', shape: [3] });"
	"  ctx.writeTensor(ta, new Float32Array([1, 1, 2, 0]));"
	"  ctx.writeTensor(tx, new Float32Array([1, 0, 2, 0, 1, 0, 3, 0, 1]));"
	"  ctx.writeTensor(ti, new Int32Array([1, -5, 7]));"
	"  ctx.dispatch(g, { a: ta, x: tx, i: ti }, { out: to, soft: ts, conv: tc, pool: tp, isum: tis, icast: tic });"
	"  r.out = show(new Float32Array(await ctx.readTensor(to)));"
	"  r.soft = show(new Float32Array(await ctx.readTensor(ts)), 3);"
	"  r.conv = show(new Float32Array(await ctx.readTensor(tc)));"
	"  r.pool = show(new Float32Array(await ctx.readTensor(tp)));"
	"  r.isum = show(new Int32Array(await ctx.readTensor(tis)));"
	"  r.icast = show(new Float32Array(await ctx.readTensor(tic)));"
	" } catch (e) { r.err = e.name + ':' + e.message; }"
	" done(); }"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_wgw: WebGL on WebGPU (features=WebGLOnWebGPU).
 * A canvas's "webgl" context is ANGLE on the WebGPU device: cleared green
 * and read back, then a red triangle over the whole of it drawn and read
 */
LOCAL CONST char page_wgw[] =
	"<!DOCTYPE html><html><head><title>wgw</title></head><body><script>var r = {};"
	"function done() { document.title = 'wgw ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"try {"
	" var c = document.createElement('canvas'); c.width = c.height = 16;"
	" var g = c.getContext('webgl'); r.ctx = g ? 'made' : 'null';"
	" var px = new Uint8Array(4);"
	" g.clearColor(0, 1, 0, 1); g.clear(g.COLOR_BUFFER_BIT); g.readPixels(8, 8, 1, 1, g.RGBA, g.UNSIGNED_BYTE, px); r.clear = px.join('.');"
	" var vs = g.createShader(g.VERTEX_SHADER); g.shaderSource(vs, 'attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }'); g.compileShader(vs);"
	" var fs = g.createShader(g.FRAGMENT_SHADER); g.shaderSource(fs, 'precision mediump float; void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }'); g.compileShader(fs);"
	" var pr = g.createProgram(); g.attachShader(pr, vs); g.attachShader(pr, fs); g.linkProgram(pr); g.useProgram(pr);"
	" var b = g.createBuffer(); g.bindBuffer(g.ARRAY_BUFFER, b); g.bufferData(g.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), g.STATIC_DRAW);"
	" var l = g.getAttribLocation(pr, 'p'); g.enableVertexAttribArray(l); g.vertexAttribPointer(l, 2, g.FLOAT, false, 0, 0);"
	" g.drawArrays(g.TRIANGLES, 0, 3); g.readPixels(8, 8, 1, 1, g.RGBA, g.UNSIGNED_BYTE, px); r.tri = px.join('.');"
	" r.err = g.getError();"
	"} catch (e) { r.exc = e.name + ':' + e.message; }"
	"done();"
	"</script></body></html>";

/*
 * The page of test_blink_v3dfall: a WebGL 2 canvas cleared red and read
 * back, with the renderer ANGLE draws on (its spaces and punctuation made
 * '_'), and a 2D canvas of the page painted after it
 */
LOCAL CONST char page_v3dfall[] =
	"<!DOCTYPE html><html><head><title>v3dfall</title></head><body><script>var r = [];"
	"try { var c = document.createElement('canvas'); c.width = c.height = 8; var g = c.getContext('webgl2');"
	" if ( !g ) { r.push('gl=none'); } else {"
	"  g.clearColor(1, 0, 0, 1); g.clear(g.COLOR_BUFFER_BIT);"
	"  var p = new Uint8Array(4); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, p); r.push('px=' + p.join('.'));"
	"  var x = g.getExtension('WEBGL_debug_renderer_info');"
	"  r.push('ren=' + (x ? String(g.getParameter(x.UNMASKED_RENDERER_WEBGL)) : 'noext').replace(/[ ,()]/g, '_')); }"
	" var d = document.createElement('canvas'); d.width = d.height = 4; var k = d.getContext('2d');"
	" k.fillStyle = '#00ff00'; k.fillRect(0, 0, 4, 4); r.push('two=' + Array.from(k.getImageData(1, 1, 1, 1).data).join('.'));"
	"} catch (e) { r.push('exc=' + e.name); }"
	"document.title = 'v3dfall ' + r.join(' ');"
	"</script></body></html>";

/*
 * The page of test_blink_glgpu: WebGL and WebGPU together. A WebGL
 * canvas cleared green is copied into a WebGPU texture
 * (copyExternalImageToTexture) and read back through a buffer; a WebGPU
 * canvas cleared red is taken into a WebGL texture (texImage2D) and read
 * back through a framebuffer
 */
LOCAL CONST char page_glgpu[] =
	"<!DOCTYPE html><html><head><title>glgpu</title></head><body><script>var r = {};"
	"function done() { document.title = 'glgpu ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"async function run() { try {"
	" var c = document.createElement('canvas'); c.width = c.height = 4; var g = c.getContext('webgl', { preserveDrawingBuffer: true });"
	" g.clearColor(0, 1, 0, 1); g.clear(g.COLOR_BUFFER_BIT);"
	" var q = new Uint8Array(4); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, q); r.glrp = q.join('.');"
	" r.url = c.toDataURL().length;"
	" var cA = document.createElement('canvas'); cA.width = cA.height = 4; var gA = cA.getContext('webgl', { preserveDrawingBuffer: true }); gA.clearColor(1, 0, 0, 1); gA.clear(gA.COLOR_BUFFER_BIT);"
	" var cB = document.createElement('canvas'); cB.width = cB.height = 4; var gB = cB.getContext('webgl'); gB.clearColor(1, 1, 0, 1); gB.clear(gB.COLOR_BUFFER_BIT);"
	" var ad = await navigator.gpu.requestAdapter(); var dev = await ad.requestDevice();"
	" var tex = dev.createTexture({ size: [4, 4], format: 'rgba8unorm', usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.RENDER_ATTACHMENT });"
	" dev.queue.copyExternalImageToTexture({ source: c }, { texture: tex }, [4, 4]);"
	" var buf = dev.createBuffer({ size: 1024, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });"
	" var enc = dev.createCommandEncoder(); enc.copyTextureToBuffer({ texture: tex }, { buffer: buf, bytesPerRow: 256 }, [4, 4]); dev.queue.submit([enc.finish()]);"
	" await buf.mapAsync(GPUMapMode.READ); r.gl2gpu = Array.from(new Uint8Array(buf.getMappedRange()).slice(0, 4)).join('.'); done();"
	" async function up(src) { var t2 = dev.createTexture({ size: [4, 4], format: 'rgba8unorm', usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.COPY_SRC | GPUTextureUsage.RENDER_ATTACHMENT });"
	"  dev.queue.copyExternalImageToTexture({ source: src }, { texture: t2 }, [4, 4]);"
	"  var b2 = dev.createBuffer({ size: 1024, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });"
	"  var e = dev.createCommandEncoder(); e.copyTextureToBuffer({ texture: t2 }, { buffer: b2, bytesPerRow: 256 }, [4, 4]); dev.queue.submit([e.finish()]);"
	"  await b2.mapAsync(GPUMapMode.READ); return Array.from(new Uint8Array(b2.getMappedRange()).slice(0, 4)).join('.'); }"
	" var c2 = document.createElement('canvas'); c2.width = c2.height = 4; var x2 = c2.getContext('2d'); x2.fillStyle = '#0000ff'; x2.fillRect(0, 0, 4, 4);"
	" r.c2d2gpu = await up(c2); r.bmp2gpu = await up(await createImageBitmap(c));"
	" r.a2gpu = await up(cA); var xA = document.createElement('canvas').getContext('2d'); xA.drawImage(cA, 0, 0); r.a2d = Array.from(xA.getImageData(0, 0, 1, 1).data).join('.');"
	" var tb = g.createTexture(); g.bindTexture(g.TEXTURE_2D, tb); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, 2, 2, 0, g.RGBA, g.UNSIGNED_BYTE, new Uint8Array(16).fill(200)); r.e0 = g.getError();"
	" var fb0 = g.createFramebuffer(); g.bindFramebuffer(g.FRAMEBUFFER, fb0); g.framebufferTexture2D(g.FRAMEBUFFER, g.COLOR_ATTACHMENT0, g.TEXTURE_2D, tb, 0);"
	" r.fb0 = g.checkFramebufferStatus(g.FRAMEBUFFER).toString(16); var q0 = new Uint8Array(4); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, q0); r.tab = q0.join('.'); g.bindFramebuffer(g.FRAMEBUFFER, null);"
	" var c3 = document.createElement('canvas'); c3.width = c3.height = 4; var x3 = c3.getContext('2d'); x3.drawImage(c, 0, 0); r.gl2d = Array.from(x3.getImageData(0, 0, 1, 1).data).join('.'); done();"
	" var gc = document.createElement('canvas'); gc.width = gc.height = 4; var ctx = gc.getContext('webgpu');"
	" ctx.configure({ device: dev, format: navigator.gpu.getPreferredCanvasFormat(), alphaMode: 'premultiplied' });"
	" var e2 = dev.createCommandEncoder(); var pass = e2.beginRenderPass({ colorAttachments: [{ view: ctx.getCurrentTexture().createView(), loadOp: 'clear', clearValue: [1, 0, 0, 1], storeOp: 'store' }] }); pass.end();"
	" dev.queue.submit([e2.finish()]); await dev.queue.onSubmittedWorkDone();"
	" var t = g.createTexture(); g.bindTexture(g.TEXTURE_2D, t); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, gc); r.e2 = g.getError();"
	" var t7 = g.createTexture(); g.bindTexture(g.TEXTURE_2D, t7); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, c2); r.e3 = g.getError(); g.bindTexture(g.TEXTURE_2D, t);"
	" var fb = g.createFramebuffer(); g.bindFramebuffer(g.FRAMEBUFFER, fb); g.framebufferTexture2D(g.FRAMEBUFFER, g.COLOR_ATTACHMENT0, g.TEXTURE_2D, t, 0);"
	" var px = new Uint8Array(4); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, px); r.gpu2gl = px.join('.');"
	" r.fbs = g.checkFramebufferStatus(g.FRAMEBUFFER).toString(16);"
	" var id = new ImageData(new Uint8ClampedArray([0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255]), 2, 2);"
	" var t5 = g.createTexture(); g.bindTexture(g.TEXTURE_2D, t5); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, id); r.e1 = g.getError();"
	" g.framebufferTexture2D(g.FRAMEBUFFER, g.COLOR_ATTACHMENT0, g.TEXTURE_2D, t5, 0); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, px); r.tid = px.join('.');"
	" var bm = await createImageBitmap(gc); var t6 = g.createTexture(); g.bindTexture(g.TEXTURE_2D, t6); g.texImage2D(g.TEXTURE_2D, 0, g.RGBA, g.RGBA, g.UNSIGNED_BYTE, bm);"
	" g.framebufferTexture2D(g.FRAMEBUFFER, g.COLOR_ATTACHMENT0, g.TEXTURE_2D, t6, 0); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, px); r.bmp2gl = px.join('.');"
	" var c4 = document.createElement('canvas'); c4.width = c4.height = 4; var x4 = c4.getContext('2d'); x4.drawImage(gc, 0, 0); r.gpu2d = Array.from(x4.getImageData(0, 0, 1, 1).data).join('.');"
	" } catch (e) { r.exc = e.name + ':' + e.message; } done(); }"
	"run();"
	"</script></body></html>";

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_gpu[] = {
	SRV_PAGE("/wgpu", page_wgpu),
	SRV_PAGE("/gltx", page_gltx),
	SRV_PAGE("/v3dfall", page_v3dfall),
	SRV_PAGE("/webnn", page_webnn),
	SRV_PAGE("/g", page_gpu),
	SRV_PAGE("/gpl", page_gpl),
	SRV_PAGE("/glp", page_glp),
	SRV_PAGE("/glo", page_glo),
	SRV_PAGE("/wgw", page_wgw),
	SRV_PAGE("/glgpu", page_glgpu),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK
/*
 * The page rastered on the GPU (BROWSER_BLINK=1, make GL=1): "/g" opened
 * with the lines "gpu=on" (on softpipe too) and "gpucheck=", which paint
 * each view again on the processor and compare the two. On the screen,
 * the box, the image, the canvas's orange and circle, WebGL's triangle
 * and the video's colour must be where the page puts them; the title
 * must say what getImageData read back from the canvases on the GPU (the
 * square put there, and the copy drawImage made in the second canvas)
 * and that frames of the video were shown. The comparison must have run
 * with no more than 0.5 % of the pixels differing by more than 48 in a
 * colour from the processor's, the frames of the video must have gone to
 * the GPU as YUV planes and the canvases must have been rastered there.
 */
#define BRGPU		"/tmp/BRGPU.TXT"

LOCAL INT	gp_ok[7];
LOCAL UW	gp_mask = PX_EVERY;	/* the places gpu_check waits for */
LOCAL BOOL	gp_after_kill;		/* the GPU process ended by "menu=killgpu": its drawing again looked at */
/* the title "/g" ends with; the browser runs until it says so ("quitwhen=") and quits then */
#define GP_TITLE	"cv 250.160.0/0.0.200/0.200.0/250.160.0 gl video shown"
#define GPP_TITLE	"cv 250.160.0/0.0.200/0.200.0/250.160.0 gl"	/* in the GPU process, the video aside */
LOCAL CONST char *CONST gp_name[7] = {
	"box", "image", "canvas orange", "canvas circle", "WebGL", "video", "gradient"
};

LOCAL void gpu_check( CONST TS_UUID *page )
{
	static CONST PX_AT at[7] = {
		{ 20 + 50, 100 + 25, 0x00A050, 4 },		/* the box */
		{ 140 + 32, 100 + 32, 0x0000C8, 8 },		/* the image */
		{ 20 + 10, 180 + 10, 0xFAA000, 4 },		/* the canvas's orange */
		{ 20 + 64, 180 + 80, 0x0000C8, 4 },		/* its circle */
		{ 300 + 32, 180 + 36, 0xFF0000, 8 },		/* WebGL's triangle */
		{ 400 + 64, 180 + 48, 0x20C040, 24 },		/* the video */
		{ 20 + 12, 20 + 30, 0xF00008, 40 },		/* the gradient's red end */
	};
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i;

	for ( i = 0; i < 7; i++ ) gp_ok[i] = -1;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	/* after the GPU process was ended, not what was on the screen before it */
	if ( gp_after_kill ) tk_dly_tsk(2000);
	/* looked at until each is drawn, the video's frames among them */
	px_wait(&wp, at, 7, gp_mask, gp_ok, gp_name, SCREEN_WAIT);
}

EXPORT void test_blink_gpu( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, at, i, fd;
	char	title[200], b[160];
	long	v[8];

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( !make_page("http://127.0.0.1:18096/g", &page) ) return;
	if ( !srv_start(HTTP_PORT + 16) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRGPU);
	/* on the renderer's own GPU thread, without the GPU process (test_blink_gpuproc rasters there) */
	KT_ASSERT_EQ(run_browser(&page, "gpuproc=off\ngpu=on\ngpucheck=" BRGPU "\nready=" BRREADY "\nquitwhen=" GP_TITLE
				 "\nquit=60000\n",
				 "/boot/BGPU.PPM", gpu_check), 0);
	srv_end();
	for ( i = 0; i < 7; i++ ) KT_ASSERT_EQ(gp_ok[i], 1);
	n = read_title();
	at = find_text(brmeta, n, "\"title\": \"");
	if ( at >= 0 ) {
		for ( i = 0; i < (INT)sizeof(title) - 1 && at + 10 + i < n && brmeta[at + 10 + i] != '"'; i++ ) {
			title[i] = brmeta[at + 10 + i];
		}
		title[i] = '\0';
		tm_printf((UB*)"  title: %s\n", title);
	}
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"" GP_TITLE "\"") > 0);

	/* views, pixels, those that differed, by more than 48, the most; frames as planes, as RGB; canvases */
	for ( i = 0; i < 8; i++ ) v[i] = -1;
	fd = fs_open(BRGPU, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, b, sizeof(b) - 1);
		(void)fs_close(fd);
		if ( n > 0 ) {
			b[n] = '\0';
			for ( at = 0, i = 0; i < 8 && b[at] != '\0'; i++ ) {
				for ( v[i] = 0; b[at] >= '0' && b[at] <= '9'; at++ ) v[i] = v[i] * 10 + ( b[at] - '0' );
				while ( b[at] == ' ' ) at++;
			}
		}
	}
	(void)fs_unlink(BRGPU);
	tm_printf((UB*)"  on the GPU: %ld views, %ld pixels compared, %ld differed, %ld by more than 48, by %ld at most;"
		  " video frames %ld as planes, %ld as RGB; %ld canvases rastered\n",
		  v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
	KT_ASSERT(v[0] > 0);
	KT_ASSERT(v[3] >= 0 && v[3] * 200 <= v[1]);
	KT_ASSERT(v[5] > 0);
	KT_ASSERT(v[7] > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGPU (BROWSER_BLINK=1, make GL=1): "/wgpu" gets an adapter of Dawn's
 * OpenGL ES backend (compatibility) and a device, runs a compute shader
 * (1 2 3 40 to 3 5 7 81) and draws a red triangle over green in a canvas,
 * which drawImage copies into a 2D canvas, with no error of the device.
 * The canvas's texture of the first frame, drawn into two frames later,
 * must have been destroyed when its frame ended: its submit fails
 * validation, as the decoder of Chromium's GPU process makes it.
 * On the screen, the WebGPU canvas must show the triangle and the green.
 * Without OpenGL ES the page is given no adapter.
 */
LOCAL INT	wg_ok[2];

LOCAL void wgpu_check( CONST TS_UUID *page )
{
	static CONST PX_AT at[2] = {
		{ 20 + 8, 20 + 56, 0xFF0000, 8 },		/* the triangle */
		{ 20 + 56, 20 + 8, 0x008000, 8 },		/* the green */
	};
	static CONST char *CONST name[2] = { "webgpu canvas 0", "webgpu canvas 1" };
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i;

	for ( i = 0; i < 2; i++ ) wg_ok[i] = -1;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	px_wait(&wp, at, 2, PX_EVERY, wg_ok, name, SCREEN_WAIT);
}

EXPORT void test_blink_webgpu( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i;
	BOOL	gl;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	gl = fs_stat("/boot/GLPROG.ELF", &st) >= EX_OK;
	if ( !make_page("http://127.0.0.1:18134/wgpu", &page) ) return;
	if ( !srv_start(HTTP_PORT + 54) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=20000\n", "/boot/BWGPU.PPM",
				 gl ? wgpu_check : NULL), 0);
	srv_end();
	n = read_title();
	if ( !gl ) {
		/* the browser is built without OpenGL ES (make GL=1) */
		KT_ASSERT(find_text(brmeta, n, "wgpu adapter=null") > 0);
		KT_ASSERT_ER(ob_del_obj(&page), E_OK);
		return;
	}
	KT_ASSERT(find_text(brmeta, n, "adapter=compatibility") > 0);
	KT_ASSERT(find_text(brmeta, n, "cs=3.5.7.81") > 0);
	KT_ASSERT(find_text(brmeta, n, "px=255.0.0/0.12") > 0);
	KT_ASSERT(find_text(brmeta, n, "errs=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "expired=destroyed") > 0);
	for ( i = 0; i < 2; i++ ) KT_ASSERT_EQ(wg_ok[i], 1);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebNN (BROWSER_BLINK=1): "/webnn" (see page_webnn), with the runtime
 * feature turned on (features=). The graph is computed on the processor
 * and its outputs are the arithmetic's: matmul [[1,1],[2,0]]x[[1,2],[3,4]]
 * = [[4,6],[2,4]], less 3 through relu; softmax by rows; the convolution
 * and the max pooling of the picture; the integers' sum and their cast to float32.
 */
EXPORT void test_blink_webnn( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18165/webnn", &page) ) return;
	if ( !srv_start(HTTP_PORT + 85) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=ml=object\nquitwhen=lim=true\nquitwhen=out=1,3,0,1\n"
				 "quitwhen=soft=0.119,0.881,0.119,0.881\nquitwhen=conv=5,7,11,5\nquitwhen=pool=1,2,3,1\n"
				 "quitwhen=isum=11,15,37\nquitwhen=icast=1,-5,7\nquit=60000\n"
				 "features=MachineLearningNeuralNetwork\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "ml=object") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT(find_text(brmeta, n, "lim=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "out=1,3,0,1") > 0);
	KT_ASSERT(find_text(brmeta, n, "soft=0.119,0.881,0.119,0.881") > 0);
	KT_ASSERT(find_text(brmeta, n, "conv=5,7,11,5") > 0);
	KT_ASSERT(find_text(brmeta, n, "pool=1,2,3,1") > 0);
	KT_ASSERT(find_text(brmeta, n, "isum=11,15,37") > 0);
	KT_ASSERT(find_text(brmeta, n, "icast=1,-5,7") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGL on WebGPU (BROWSER_BLINK=1 GL=1): "/wgw" (see page_wgw) with the
 * runtime feature turned on. The context is ANGLE's WebGPU backend on the
 * WebGPU device: its clear and its triangle read back as drawn.
 */
EXPORT void test_blink_wgw( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( !make_page("http://127.0.0.1:18166/wgw", &page) ) return;
	if ( !srv_start(HTTP_PORT + 86) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=ctx=made\nquitwhen=clear=0.255.0.255\n"
				 "quitwhen=tri=255.0.0.255\nquitwhen=err=0\nquit=60000\nfeatures=WebGLOnWebGPU\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "ctx=made") > 0);
	KT_ASSERT(find_text(brmeta, n, "clear=0.255.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "tri=255.0.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "exc=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGL and WebGPU together (BROWSER_BLINK=1 GL=1): "/glgpu" (see
 * page_glgpu). A WebGL canvas copied into a WebGPU texture and a WebGPU
 * canvas taken into a WebGL texture keep their colours.
 */
EXPORT void test_blink_glgpu( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( !make_page("http://127.0.0.1:18167/glgpu", &page) ) return;
	if ( !srv_start(HTTP_PORT + 87) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=gl2gpu=0.255.0.255\nquitwhen=gpu2gl=255.0.0.255\n"
				 "quit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "gl2gpu=0.255.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "gpu2gl=255.0.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "exc=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The GPU that does not draw (BROWSER_BLINK=1 GL=1): "/v3dfall" (see
 * page_v3dfall) with "gpufake=", the DRM shim pretending the Raspberry Pi
 * 5's V3D (on x86-64, a Kaby Lake GT2 for iris), whose jobs end without
 * drawing. The EGL platform takes the driver v3d (iris) through the
 * loader, makes its screen, finds its check frame wrong and goes back to
 * softpipe (step 6, TS_GL_PROBE_NODRAW): WebGL still draws, on softpipe,
 * and so does the page.
 */
#define GPUFAKE		"/tmp/GPUFAKE.TXT"

EXPORT void test_blink_v3dfall( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	char	got[64];
	INT	n, fd, len = 0;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( !make_page("http://127.0.0.1:18173/v3dfall", &page) ) return;
	if ( !srv_start(HTTP_PORT + 93) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(GPUFAKE);
	KT_ASSERT_EQ(run_browser(&page, "gpufake=" GPUFAKE "\nready=" BRREADY "\nquitwhen=px=255.0.0.255\nquitwhen=ren=\n"
				 "quitwhen=softpipe\nquitwhen=two=0.255.0.255\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "px=255.0.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "ren=") > 0);
	KT_ASSERT(find_text(brmeta, n, "softpipe") > 0);
	KT_ASSERT(find_text(brmeta, n, "two=0.255.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "exc=") < 0);
	fd = fs_open(GPUFAKE, O_RDONLY);
	if ( fd >= 0 ) {
		len = fs_read(fd, got, sizeof(got) - 1);
		(void)fs_close(fd);
	}
	got[len > 0 ? len : 0] = '\0';
	tm_printf((UB*)"  the pretended GPU: %s\n", got);
#if defined(X64)
	/*
	 * x86-64: the pretended Kaby Lake GT2. iris asks i915 through the
	 * C library's ioctl, which the browser has its own of: that one hands
	 * the GPU's descriptors to the DRM shim, or iris makes no screen (step 5)
	 */
	KT_ASSERT(find_text(got, len, "driver=iris step=6") >= 0);
#else
	KT_ASSERT(find_text(got, len, "driver=v3d step=6") >= 0);
#endif
	(void)fs_unlink(GPUFAKE);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The GPU process (design 14.13.10; BROWSER_BLINK=1, make GL=1): the
 * page of test_blink_gpu opened with "gpu=on" (softpipe), its renderer
 * rasters it in the GPU process. The browser must have started the GPU
 * process and written its number and the GL it is on ("procs="), which
 * is ANGLE over Mesa; the page must be on the screen as in
 * test_blink_gpu, and the comparison with the processor's raster must
 * have run with no more than 0.5 % of the pixels differing by more than
 * 48, and views must have been rastered in the GPU process. The first
 * canvas (2D) is a shared image of the GPU process: its records must have
 * been rastered there, and what getImageData read of it (the orange, the
 * circle, the square putImageData wrote) and of the second canvas, on the
 * processor, which drew a snapshot of it, must be what was drawn. The
 * video's planes are not asked of the GPU process yet.
 */
EXPORT void test_blink_gpuproc( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, at, i, fd;
	char	b[160];
	long	v[9];

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( boot_word("ktsingle") ) {
		KT_SKIP("one process: there is no GPU process");
	}
	if ( !make_page("http://127.0.0.1:18096/g", &page) ) return;
	if ( !srv_start(HTTP_PORT + 16) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRGPU);
	(void)fs_unlink(BRPROCS);
	KT_ASSERT_EQ(run_browser(&page, "gpuproc=on\ngpu=on\ngpucheck=" BRGPU "\nready=" BRREADY "\nquitwhen=" GPP_TITLE
				 "\nquit=60000\nprocs=" BRPROCS "\n",
				 "/boot/BGPUP.PPM", gpu_check), 0);
	srv_end();
	for ( i = 0; i < 7; i++ ) KT_ASSERT_EQ(gp_ok[i], 1);

	procs_text[0] = '\0';
	fd = fs_open(BRPROCS, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		INT got = fs_read(fd, procs_text, sizeof(procs_text) - 1);
		procs_text[got > 0 ? got : 0] = '\0';
		(void)fs_close(fd);
	}
	tm_printf((UB *)"  what the processes did:\n%s", procs_text);
	n = (INT)knl_strlen(procs_text);
	KT_ASSERT(find_text(procs_text, n, "gpu pid=") >= 0);
	KT_ASSERT(find_text(procs_text, n, " renderer=ANGLE (") >= 0);
	KT_ASSERT(find_text(procs_text, n, "softpipe") >= 0);

	for ( i = 0; i < 9; i++ ) v[i] = -1;
	fd = fs_open(BRGPU, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		n = fs_read(fd, b, sizeof(b) - 1);
		(void)fs_close(fd);
		if ( n > 0 ) {
			b[n] = '\0';
			for ( at = 0, i = 0; i < 9 && b[at] != '\0'; i++ ) {
				for ( v[i] = 0; b[at] >= '0' && b[at] <= '9'; at++ ) v[i] = v[i] * 10 + ( b[at] - '0' );
				while ( b[at] == ' ' ) at++;
			}
		}
	}
	(void)fs_unlink(BRGPU);
	(void)fs_unlink(BRPROCS);
	tm_printf((UB*)"  in the GPU process: %ld views, %ld pixels compared, %ld differed, %ld by more than 48, by %ld at most;"
		  " %ld views rastered there; %ld canvases' records\n", v[0], v[1], v[2], v[3], v[4], v[8], v[7]);
	KT_ASSERT(v[0] > 0);
	KT_ASSERT(v[3] >= 0 && v[3] * 200 <= v[1]);
	KT_ASSERT(v[8] > 0);
	KT_ASSERT(v[7] > 0);
	n = read_title();
	tm_printf((UB*)"  the title: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, GPP_TITLE) > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The window shown from the GPU process's buffers (design 14.13.10;
 * BROWSER_BLINK=1, make GL=1): the page of test_blink_gpu opened with
 * "gpuproc=on" and "gpu=on" (softpipe). The GPU process makes two BOs
 * the window is shown from (OB_WR_GSURF), and the renderer rasters the
 * page's frames into them in turn; with the GL on the processor, each
 * raster's end copies the drawing into the BO. The GPU process is then
 * ended once ("killgpu"): the page goes on into its memory meanwhile,
 * and the browser gives it the buffers of the new GPU process. The box,
 * the image, the video and the gradient must be on the screen as in
 * test_blink_gpu (now shown from a BO of the new process; the canvases
 * and WebGL lost what they held with the old one), the browser must say ("procs=") that the buffers were
 * copied into, that a set was made for each GPU process and that frames
 * were shown from them, and views must have been rastered after the
 * GPU process came back.
 */
#define BRGSURF		"/tmp/BRGSURF.TXT"

/* The number after 'key' in the n characters at s; -1 when it is not there */
LOCAL long gs_num( CONST char *s, INT n, CONST char *key )
{
	INT	at = find_text(s, n, key);
	long	v = 0;

	if ( at < 0 ) return -1;
	for ( s += at + (INT)knl_strlen(key); *s >= '0' && *s <= '9'; s++ ) v = v * 10 + ( *s - '0' );
	return v;
}

EXPORT void test_blink_gsurf( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, at, i, fd;
	long	sets = -1, shown = -1, drops = -1, v0 = -1, v1 = -1;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( boot_word("ktsingle") ) {
		KT_SKIP("one process: there is no GPU process");
	}
	if ( !make_page("http://127.0.0.1:18096/g", &page) ) return;
	if ( !srv_start(HTTP_PORT + 16) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRGSURF);
	/* the canvases and WebGL (2, 3, 4) are not waited for: see below */
	gp_mask = PX_EVERY & ~( ( 1U << 2 ) | ( 1U << 3 ) | ( 1U << 4 ) );
	gp_after_kill = TRUE;
	KT_ASSERT_EQ(run_browser(&page, "gpuproc=on\ngpu=on\nmenu=killgpu\nready=" BRREADY "\nquit=16000\nprocs=" BRGSURF "\n",
				 "/boot/BGSURF.PPM", gpu_check), 0);
	gp_mask = PX_EVERY;
	gp_after_kill = FALSE;
	srv_end();
	/*
	 * the page's own drawing, rastered again in the new GPU process; what
	 * the canvases and WebGL held there went with the old one (14.13.10),
	 * so their places are not looked at
	 */
	for ( i = 0; i < 7; i++ ) {
		if ( i == 2 || i == 3 || i == 4 ) continue;
		KT_ASSERT_EQ(gp_ok[i], 1);
	}

	procs_text[0] = '\0';
	fd = fs_open(BRGSURF, O_RDONLY);
	KT_ASSERT(fd >= 0);
	if ( fd >= 0 ) {
		INT got = fs_read(fd, procs_text, sizeof(procs_text) - 1);
		procs_text[got > 0 ? got : 0] = '\0';
		(void)fs_close(fd);
	}
	(void)fs_unlink(BRGSURF);
	tm_printf((UB *)"  what the processes did:\n%s", procs_text);
	n = (INT)knl_strlen(procs_text);
	at = find_text(procs_text, n, "gsurf how=copied ");
	KT_ASSERT(at >= 0);
	if ( at >= 0 ) {
		sets = gs_num(procs_text + at, n - at, "sets=");
		shown = gs_num(procs_text + at, n - at, "shown=");
		drops = gs_num(procs_text + at, n - at, "drops=");
	}
	at = find_text(procs_text, n, "gpukill old=");
	KT_ASSERT(at >= 0);
	if ( at >= 0 ) {
		INT vat = find_text(procs_text + at, n - at, " views=");
		if ( vat >= 0 ) {
			CONST char *q = procs_text + at + vat + 7;
			for ( v0 = 0; *q >= '0' && *q <= '9'; q++ ) v0 = v0 * 10 + ( *q - '0' );
			if ( *q == '>' ) {
				for ( q++, v1 = 0; *q >= '0' && *q <= '9'; q++ ) v1 = v1 * 10 + ( *q - '0' );
			}
		}
	}
	tm_printf((UB*)"  the window's buffers: %ld sets made, %ld frames shown from them, let go %ld times; views %ld before "
		  "the GPU process was ended, %ld after\n", sets, shown, drops, v0, v1);
	KT_ASSERT(sets >= 2);
	KT_ASSERT(shown > 0);
	KT_ASSERT(v1 > v0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The GPU process lost and come back (design 14.13.10; BROWSER_BLINK=1,
 * make GL=1). "/gpl" is a box and a canvas (2D, rastered in the GPU
 * process) that its script draws again every 200 ms, its title saying
 * what getImageData reads of it. The browser starts on a machine with no
 * GPU (softpipe), so the GPU process waits for one: the test registers
 * a backend of its own once the GPU process says it waits, and the GPU
 * process must tell the browser, which starts another, in which the page
 * is drawn again ("waitgpu"). Then the GPU process is ended three times
 * as one that fails ends ("killgpu"): the first two times the browser
 * starts another and the page's renderer, finding its channel lost, gets
 * a new one and draws the page again in it; the third time (three within
 * a minute) the browser gives up, and the page and its canvas are drawn
 * on the processor from then on. The box and the canvas must be on the
 * screen, and the title must still say the canvas's colours.
 */
#define GPL_TAIL	48
#define GPL_LOG		4096

LOCAL UD		gpl_pos;
LOCAL char		gpl_log[GPL_TAIL + GPL_LOG + 1];
LOCAL volatile INT	gpl_stop, gpl_done, gpl_reg;
LOCAL INT		gpl_seen[3];
LOCAL INT		gpl_ok[3];

LOCAL ER gpl_info( void *priv, T_GPUINFO *info )
{
	(void)priv;
	info->kind = GPU_KIND_TEST;
	info->feature = 0;
	return E_OK;
}

LOCAL CONST T_GPUOPS	gpl_ops = { .kind = GPU_KIND_TEST, .info = gpl_info };

/*
 * A task of the test's while the browser runs: the console read as it
 * comes; once the GPU process says it waits for a GPU, the test's backend
 * is registered. It counts the renderer's lines of a new channel and of
 * no GPU process.
 */
LOCAL void gpl_watch( INT stacd, void *exinf )
{
	static CONST char *CONST w[3] = {
		"registered later is waited for", "browser: gpu: a new channel to the GPU process",
		"browser: gpu: the browser has no GPU process to give"
	};
	INT	n, k, i, at, from, tail = 0;

	(void)stacd;
	(void)exinf;
	while ( !gpl_stop ) {
		k = tm_log_read(&gpl_pos, (UB *)gpl_log + tail, GPL_LOG);
		if ( k <= 0 ) {
			tk_dly_tsk(50);
			continue;
		}
		n = tail + k;
		gpl_log[n] = '\0';
		for ( i = 0; i < 3; i++ ) {
			for ( from = 0; ( at = find_text(gpl_log + from, n - from, w[i]) ) >= 0; from = at + 1 ) {
				at += from;
				if ( at + (INT)knl_strlen(w[i]) <= tail ) continue;	/* counted with the read before */
				gpl_seen[i]++;
			}
		}
		if ( gpl_seen[0] > 0 && !gpl_reg ) {
			tk_dly_tsk(500);
			gpl_reg = ( knl_gpu_register(&gpl_ops, NULL) >= E_OK ) ? 1 : -1;
			tm_printf((UB *)"  the test's GPU registered (%d)\n", gpl_reg);
		}
		tail = ( n < GPL_TAIL ) ? n : GPL_TAIL;
		for ( i = 0; i < tail; i++ ) gpl_log[i] = gpl_log[n - tail + i];
	}
	gpl_done = 1;
	tk_exd_tsk();
}

LOCAL void gpl_check( CONST TS_UUID *page )
{
	static CONST PX_AT at[3] = {
		{ 20 + 50, 100 + 25, 0x00A050, 4 },		/* the box */
		{ 20 + 10, 180 + 10, 0xFAA000, 4 },		/* the canvas's orange */
		{ 20 + 64, 180 + 80, 0x0000C8, 4 },		/* its circle */
	};
	static CONST char *CONST name[3] = { "0", "1", "2" };
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i;

	for ( i = 0; i < 3; i++ ) gpl_ok[i] = -1;
	tk_dly_tsk(1500);		/* the GPU lost before the screen is looked at */
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	/* until the canvas is drawn again on the processor */
	px_wait(&wp, at, 3, PX_EVERY, gpl_ok, name, SCREEN_WAIT);
}

/* The procs line that begins with 'what': its numbers after "old=", "new=", "none=" and the views before and after */
LOCAL BOOL gpl_line( CONST char *what, INT nth, long *old, long *now, long *none, long *v0, long *v1 )
{
	INT	len = (INT)knl_strlen(procs_text), at = -1, from = 0, i;
	long	*out[5] = { old, now, none, v0, v1 };
	CONST char *key[5] = { "old=", "new=", "none=", "views=", ">" };

	for ( i = 0; i <= nth; i++ ) {
		at = find_text(procs_text + from, len - from, what);
		if ( at < 0 ) return FALSE;
		at += from;
		from = at + 1;
	}
	for ( i = 0; i < 5; i++ ) {
		INT	e = at, k;
		*out[i] = -1;
		while ( procs_text[e] != '\0' && procs_text[e] != '\n' ) e++;
		k = find_text(procs_text + at, e - at, key[i]);
		if ( k < 0 ) continue;
		k += at + (INT)knl_strlen(key[i]);
		for ( *out[i] = 0; procs_text[k] >= '0' && procs_text[k] <= '9'; k++ ) *out[i] = *out[i] * 10 + ( procs_text[k] - '0' );
	}
	return TRUE;
}

EXPORT void test_blink_gpulost( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	T_CTSK	ct;
	T_GPUINFO gi;
	ID	tid;
	INT	n, i, fd, rc = -2;
	long	old, now, none, v0, v1;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( boot_word("ktsingle") ) {
		KT_SKIP("one process: there is no GPU process");
	}
	if ( knl_gpu_ref(&gi) >= E_OK ) {
		KT_SKIP("the machine has a GPU registered already");
	}
	if ( !make_page("http://127.0.0.1:18291/gpl", &page) ) return;
	if ( !srv_start(HTTP_PORT + 211) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)fs_unlink(BRPROCS);
	gpl_pos = 0;
	while ( tm_log_read(&gpl_pos, (UB *)gpl_log, GPL_LOG) > 0 ) ;
	gpl_stop = gpl_done = gpl_reg = 0;
	for ( i = 0; i < 3; i++ ) gpl_seen[i] = 0;
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)gpl_watch;
	ct.itskpri = KT_PRI_HIGH;
	ct.stksz = 8192;
	tid = tk_cre_tsk(&ct);
	KT_ASSERT(tid > 0);
	if ( tid > 0 && tk_sta_tsk(tid, 0) >= E_OK ) {
		rc = run_browser(&page, "gpuproc=on\ngpu=on\nmenu=waitgpu\nmenu=killgpu\nmenu=killgpu\nmenu=killgpu\n"
				 "ready=" BRREADY "\nquit=6000\nprocs=" BRPROCS "\n", "/boot/BGPL.PPM", gpl_check);
	}
	gpl_stop = 1;
	for ( i = 0; i < 100 && tid > 0 && !gpl_done; i++ ) tk_dly_tsk(50);
	if ( gpl_reg > 0 ) (void)knl_gpu_unregister();
	srv_end();
	KT_ASSERT_EQ(rc, 0);

	procs_text[0] = '\0';
	fd = fs_open(BRPROCS, O_RDONLY);
	if ( fd >= 0 ) {
		INT got = fs_read(fd, procs_text, sizeof(procs_text) - 1);
		procs_text[got > 0 ? got : 0] = '\0';
		(void)fs_close(fd);
	}
	tm_printf((UB *)"  what the processes did:\n%s", procs_text);
	tm_printf((UB *)"  the console: %d waits for a GPU, %d new channels, %d times no GPU process\n", gpl_seen[0],
		  gpl_seen[1], gpl_seen[2]);
	/* the GPU that came: the GPU process started again, the page drawn in the new one */
	KT_ASSERT_EQ(gpl_reg, 1);
	KT_ASSERT(gpl_line("gpuarrived n=1", 0, &old, &now, &none, &v0, &v1));
	KT_ASSERT(old > 0 && now > 0 && now != old);
	KT_ASSERT(v1 > v0);
	/* ended twice: started again each time, and the page drawn again in it */
	for ( i = 0; i < 2; i++ ) {
		KT_ASSERT(gpl_line("gpukill", i, &old, &now, &none, &v0, &v1));
		KT_ASSERT(old > 0 && now > 0 && now != old);
		KT_ASSERT_EQ(none, 0);
		KT_ASSERT(v1 > v0);
	}
	/* the third time within a minute: no GPU process from then on */
	KT_ASSERT(gpl_line("gpukill", 2, &old, &now, &none, &v0, &v1));
	KT_ASSERT(old > 0);
	KT_ASSERT_EQ(now, 0);
	KT_ASSERT_EQ(none, 1);
	KT_ASSERT(gpl_seen[1] >= 3);
	KT_ASSERT(gpl_seen[2] >= 1);
	/* the page and its canvas on the screen, drawn on the processor */
	for ( i = 0; i < 3; i++ ) KT_ASSERT_EQ(gpl_ok[i], 1);
	n = read_title();
	tm_printf((UB *)"  the title: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "gpl 250.160.0/0.0.200") > 0);
	(void)fs_unlink(BRPROCS);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGL in the GPU process (design 14.13.10; BROWSER_BLINK=1, make GL=1),
 * "gpuproc=on" and "gpu=on" (softpipe). The console is read as the
 * browser runs (glp_watch).
 *
 * 1. "/glw" (see test_blink_glw): the workers' WebGL 1 and 2 and the
 *    page's many contexts in the GPU process, with what test_blink_glw
 *    asks of them (the fence of WebGL 2, the link polled through
 *    KHR_parallel_shader_compile). The renderer must have said its
 *    contexts are in the GPU process, and must not have made one on its
 *    own ANGLE.
 * 2. "/glgpu" (see test_blink_glgpu): a WebGL canvas of the GPU process
 *    copied into a WebGPU texture, a WebGPU canvas taken into a WebGL
 *    texture.
 * 3. "/glp" (see page_glp): the error of a draw ANGLE refused, in the GPU
 *    process, comes back to the renderer and is put on the console; WebGL
 *    2 clears; the GPU process ended once ("killgpu"), the context is
 *    lost (webglcontextlost), restored on the new one
 *    (webglcontextrestored), and clears green there.
 */
#define GLP_TAIL	64
#define GLP_LOG		4096
#define GLP_N		7

LOCAL UD		glp_pos;
LOCAL char		glp_log[GLP_TAIL + GLP_LOG + 1];
LOCAL volatile INT	glp_stop, glp_done;
LOCAL INT		glp_seen[GLP_N];

/* The lines counted: WebGL's, or what a test sets before glp_run */
LOCAL CONST char *CONST glp_gl[GLP_N] = {
	"browser: webgl: WebGL 1 in the GPU process", "browser: webgl: WebGL 2 in the GPU process",
	"WebGL 1 on ANGLE", "browser: webgl: [", "browser: webgl: a context in the GPU process is lost",
	"shown from shared images of the GPU process", "of the GPU process was read back to be shown"
};
LOCAL CONST char *CONST *glp_words = glp_gl;

LOCAL void glp_watch( INT stacd, void *exinf )
{
	CONST char *CONST *w = glp_words;
	INT	n, k, i, at, from, tail = 0;

	(void)stacd;
	(void)exinf;
	while ( !glp_stop ) {
		k = tm_log_read(&glp_pos, (UB *)glp_log + tail, GLP_LOG);
		if ( k <= 0 ) {
			tk_dly_tsk(50);
			continue;
		}
		n = tail + k;
		glp_log[n] = '\0';
		for ( i = 0; i < GLP_N; i++ ) {
			for ( from = 0; ( at = find_text(glp_log + from, n - from, w[i]) ) >= 0; from = at + 1 ) {
				at += from;
				if ( at + (INT)knl_strlen(w[i]) <= tail ) continue;	/* counted with the read before */
				glp_seen[i]++;
			}
		}
		tail = ( n < GLP_TAIL ) ? n : GLP_TAIL;
		for ( i = 0; i < tail; i++ ) glp_log[i] = glp_log[n - tail + i];
	}
	glp_done = 1;
	tk_exd_tsk();
}

/*
 * The console watched while one page is shown, its window checked (ppm
 * and check as run_browser takes them); false when the watching task
 * could not start
 */
LOCAL BOOL glp_run_check( CONST TS_UUID *page, CONST char *lines, CONST char *ppm,
			  void (*check)( CONST TS_UUID * ), INT *rc )
{
	T_CTSK	ct;
	ID	tid;
	INT	i;

	glp_pos = 0;
	while ( tm_log_read(&glp_pos, (UB *)glp_log, GLP_LOG) > 0 ) ;
	glp_stop = glp_done = 0;
	for ( i = 0; i < GLP_N; i++ ) glp_seen[i] = 0;
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)glp_watch;
	ct.itskpri = KT_PRI_HIGH;
	ct.stksz = 8192;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 || tk_sta_tsk(tid, 0) < E_OK ) return FALSE;
	*rc = run_browser(page, lines, ppm, check);
	glp_stop = 1;
	for ( i = 0; i < 100 && !glp_done; i++ ) tk_dly_tsk(50);
	if ( glp_words == glp_gl ) {
		tm_printf((UB *)"  the console: %d WebGL 1 and %d WebGL 2 in the GPU process, %d on the renderer's ANGLE,"
			  " %d errors, %d losses; frames from shared images %d, read back %d\n", glp_seen[0], glp_seen[1],
			  glp_seen[2], glp_seen[3], glp_seen[4], glp_seen[5], glp_seen[6]);
	} else {
		for ( i = 0; i < GLP_N; i++ ) tm_printf((UB *)"  the console: %d of \"%s\"\n", glp_seen[i], glp_words[i]);
	}
	return TRUE;
}

/* The same with the window not checked */
LOCAL BOOL glp_run( CONST TS_UUID *page, CONST char *lines, INT *rc )
{
	return glp_run_check(page, lines, NULL, NULL, rc);
}

/* The WebGL canvas of "/glo" on the screen: blue above, green below */
LOCAL INT	glo_ok[2];

LOCAL void glo_check( CONST TS_UUID *page )
{
	static CONST PX_AT at[2] = {
		{ 20 + 32, 20 + 8, 0x0000FF, 8 },		/* the upper half */
		{ 20 + 32, 20 + 56, 0x00FF00, 8 },		/* the lower half */
	};
	static CONST char *CONST name[2] = { "webgl canvas 0", "webgl canvas 1" };
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i;

	for ( i = 0; i < 2; i++ ) glo_ok[i] = -1;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	px_wait(&wp, at, 2, PX_EVERY, glo_ok, name, SCREEN_WAIT);
}

EXPORT void test_blink_glproc( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, rc = -2;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( boot_word("ktsingle") ) {
		KT_SKIP("one process: there is no GPU process");
	}

	/* 1: the workers' and the page's contexts */
	if ( !make_page_text("<p>http://127.0.0.1:18292/glw</p>\n<p>trace=exceptions</p>", &page) ) return;
	if ( !srv_start(HTTP_PORT + 212) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	/* each of the page's contexts and the two workers says its part as it ends */
	KT_ASSERT(glp_run(&page, "gpuproc=on\ngpu=on\nready=" BRREADY "\nquitwhen=main=0,255,0,255\nquitwhen=mainn=many\n"
			  "quitwhen=bad=0\nquitwhen=w0=255,0,0,255:many:0:nofence:\nquitwhen=w1=\nquit=60000\n", &rc));
	KT_ASSERT_EQ(rc, 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  the title: %s\n", brmeta);
	KT_ASSERT(glp_seen[0] >= 1);
	KT_ASSERT(glp_seen[1] >= 1);
	KT_ASSERT_EQ(glp_seen[2], 0);
	KT_ASSERT(find_text(brmeta, n, "main=0,255,0,255") > 0);
	KT_ASSERT(find_text(brmeta, n, "mainn=many") > 0);
	KT_ASSERT(find_text(brmeta, n, "bad=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "w0=255,0,0,255:many:0:nofence:") > 0);
	KT_ASSERT(find_text(brmeta, n, ":nodone") < 0);
	KT_ASSERT(find_text(brmeta, n, ":fail") < 0);
	KT_ASSERT(find_text(brmeta, n, "w1=255,0,0,255:many:0:sig:255,0,0,255:0:done:0") > 0 ||
		  find_text(brmeta, n, "w1=255,0,0,255:many:0:sig:255,0,0,255:0:noext:0") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);

	/* 2: WebGL and WebGPU together */
	if ( !make_page("http://127.0.0.1:18292/glgpu", &page) ) return;
	if ( !srv_start(HTTP_PORT + 212) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	rc = -2;
	KT_ASSERT(glp_run(&page, "gpuproc=on\ngpu=on\nready=" BRREADY "\nquitwhen=gl2gpu=0.255.0.255\n"
			  "quitwhen=gpu2gl=255.0.0.255\nquit=60000\n", &rc));
	KT_ASSERT_EQ(rc, 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  the title: %s\n", brmeta);
	KT_ASSERT(glp_seen[0] >= 1);
	KT_ASSERT(find_text(brmeta, n, "gl2gpu=0.255.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "gpu2gl=255.0.0.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "exc=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);

	/* 3: an error of ANGLE's, WebGL 2, and the context lost with the GPU process and restored */
	if ( !make_page("http://127.0.0.1:18292/glp", &page) ) return;
	if ( !srv_start(HTTP_PORT + 212) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	rc = -2;
	/* the run ends once the context is restored and cleared green on the new GPU process */
	KT_ASSERT(glp_run(&page, "gpuproc=on\ngpu=on\nmenu=killgpu\nready=" BRREADY "\nquitwhen=gl1=yes\nquitwhen=err=\n"
			  "quitwhen=gl2=yes\nquitwhen=gl2px=0.0.255.255\nquitwhen=lost=1\nquitwhen=restored=1\n"
			  "quitwhen= px=0.255.0.255\nquit=60000\n", &rc));
	KT_ASSERT_EQ(rc, 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  the title: %s\n", brmeta);
	KT_ASSERT(glp_seen[0] >= 1);
	KT_ASSERT(glp_seen[4] >= 1);
	/* the page's canvas shown from shared images of the GPU process, none read back (stage 6) */
	KT_ASSERT(glp_seen[5] >= 1);
	KT_ASSERT_EQ(glp_seen[6], 0);
	KT_ASSERT(find_text(brmeta, n, "gl1=yes") > 0);
	/*
	 * ANGLE checks a vertex buffer's size itself only when the driver has
	 * no robust buffer access (GL_KHR_robust_buffer_access_behavior). The
	 * drivers here (softpipe, v3d, iris) have it: the draw is left to the
	 * driver's bounds, getError is 0 and nothing is told. Without it, the
	 * draw is refused with INVALID_OPERATION and its line.
	 */
	KT_ASSERT(( find_text(brmeta, n, "err=1282") > 0 && glp_seen[3] >= 1 ) ||
		  ( find_text(brmeta, n, "glp err=0 ") > 0 && glp_seen[3] == 0 ));
	KT_ASSERT(find_text(brmeta, n, "gl2=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "gl2px=0.0.255.255") > 0);
	KT_ASSERT(find_text(brmeta, n, "lost=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "restored=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "px=0.255.0.255") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);

	/* 4: the page's WebGL canvas on the screen, its frames drawn in the GPU process with no readback */
	if ( !make_page("http://127.0.0.1:18292/glo", &page) ) return;
	if ( !srv_start(HTTP_PORT + 212) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	rc = -2;
	KT_ASSERT(glp_run_check(&page, "gpuproc=on\ngpu=on\nready=" BRREADY "\nquit=12000\n", "/boot/BGLO.PPM", glo_check,
				&rc));
	KT_ASSERT_EQ(rc, 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  the title: %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "gl=yes") > 0);
	KT_ASSERT(find_text(brmeta, n, "n=many") > 0);
	KT_ASSERT(glp_seen[5] >= 1);
	KT_ASSERT_EQ(glp_seen[6], 0);
	KT_ASSERT_EQ(glo_ok[0], 1);
	KT_ASSERT_EQ(glo_ok[1], 1);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Textures and the page's WebGL canvas (BROWSER_BLINK=1, make GL=1):
 * "/gltx" (see page_gltx), the page rastered on the GPU ("gpu=on",
 * softpipe here) as a machine with a GPU rasters it, WebGL first on the
 * renderer's ANGLE, then in the GPU process ("gpuproc=on"). Every
 * texture gives its source's colour back; the canvas drawn at every
 * animation frame is on the screen as it was last drawn (the PNG's blue
 * above, green below), not as a frame before (red); and the frame
 * callbacks come no more often than the screen is refreshed (60 Hz),
 * though nothing but the WebGL canvas changes in the page.
 */
LOCAL INT	gltx_ok[2];

LOCAL void gltx_check( CONST TS_UUID *page )
{
	static CONST PX_AT at[2] = {
		{ 20 + 32, 20 + 8, 0x0000C8, 8 },		/* the upper half: the PNG */
		{ 20 + 32, 20 + 56, 0x00FF00, 8 },		/* the lower half */
	};
	static CONST char *CONST name[2] = { "webgl canvas 0", "webgl canvas 1" };
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i;

	for ( i = 0; i < 2; i++ ) gltx_ok[i] = -1;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	/* the canvas as the frames after the textures draw it (1.5 s after the page's checks) */
	px_wait(&wp, at, 2, PX_EVERY, gltx_ok, name, SCREEN_WAIT);
}

EXPORT void test_blink_gltex( void )
{
	static CONST char *CONST how[2] = { "gpuproc=off\ngpu=on\n", "gpuproc=on\ngpu=on\n" };
	T_FSTAT	st;
	TS_UUID	page;
	char	lines[320];
	INT	n, k, at, raf, rc;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	for ( k = 0; k < 2; k++ ) {
		if ( k == 1 && boot_word("ktsingle") ) break;		/* one process: there is no GPU process */
		tm_printf((UB *)"  WebGL %s\n", k == 0 ? "on the renderer's ANGLE" : "in the GPU process");
		if ( !make_page("http://127.0.0.1:18311/gltx", &page) ) return;
		if ( !srv_start(HTTP_PORT + 231) ) {
			(void)ob_del_obj(&page);
			KT_SKIP("no network stack");
		}
		/* the page says raf= last, after the textures, once it has counted the frames for 2 s */
		tm_sprintf((UB *)lines, (UB *)"%sready=" BRREADY "\nquitwhen=gl1=yes\nquitwhen=gl2=yes\nquitwhen=texbad=none\n"
			   "quitwhen=texok=15\nquitwhen=err1=0\nquitwhen=err2=0\nquitwhen=raf=\nquit=60000\n", how[k]);
		rc = -2;
		KT_ASSERT(glp_run_check(&page, lines, NULL, gltx_check, &rc));
		KT_ASSERT_EQ(rc, 0);
		srv_end();
		n = read_title();
		tm_printf((UB *)"  the title: %s\n", brmeta);
		KT_ASSERT(find_text(brmeta, n, "gl1=yes") > 0);
		KT_ASSERT(find_text(brmeta, n, "gl2=yes") > 0);
		KT_ASSERT(find_text(brmeta, n, "texbad=none") > 0);
		KT_ASSERT(find_text(brmeta, n, "texok=15") > 0);
		KT_ASSERT(find_text(brmeta, n, "err1=0") > 0);
		KT_ASSERT(find_text(brmeta, n, "err2=0") > 0);
		KT_ASSERT(find_text(brmeta, n, "exc=") < 0);
		raf = -1;
		at = find_text(brmeta, n, "raf=");
		if ( at >= 0 ) {
			for ( raf = 0, at += 4; brmeta[at] >= '0' && brmeta[at] <= '9'; at++ ) raf = raf * 10 + brmeta[at] - '0';
		}
		tm_printf((UB *)"  frame callbacks a second: %d\n", raf);
		KT_ASSERT(raf >= 1 && raf <= 64);
		KT_ASSERT_EQ(gltx_ok[0], 1);
		KT_ASSERT_EQ(gltx_ok[1], 1);
		KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	}
}

/*
 * WebGPU in the GPU process (design 14.13.10; BROWSER_BLINK=1, make GL=1),
 * "gpuproc=on" and "gpu=on" (softpipe): the page of test_blink_webgpu,
 * with what it asks of it (an adapter of the compatibility level, the
 * compute shader, the canvas's triangle drawn into a 2D canvas, no error
 * of the device) and the triangle and the green on the screen. The
 * renderer must have made its context in the GPU process, where Dawn runs
 * on ANGLE, and no adapter of its own.
 */
LOCAL CONST char *CONST gwg_words[GLP_N] = {
	"browser: webgpu: a context in the GPU process", "browser: webgpu: adapter ",
	"no WebGPU: ANGLE makes no context", "was not read back from the GPU process",
	"and WebGPU (Dawn on ANGLE", "the GPU process runs no WebGPU", "browser: webgpu: no WebGPU"
};

EXPORT void test_blink_gpuwgpu( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i, rc = -2;
	BOOL	ok;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( fs_stat("/boot/GLPROG.ELF", &st) < EX_OK ) {
		KT_SKIP("the browser is built without OpenGL ES (make GL=1)");
	}
	if ( boot_word("ktsingle") ) {
		KT_SKIP("one process: there is no GPU process");
	}
	if ( !make_page("http://127.0.0.1:18293/wgpu", &page) ) return;
	if ( !srv_start(HTTP_PORT + 213) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	glp_words = gwg_words;
	ok = glp_run_check(&page, "gpuproc=on\ngpu=on\nready=" BRREADY "\nquitwhen=adapter=compatibility\nquitwhen=cs=3.5.7.81\n"
			   "quitwhen=px=255.0.0/0.12\nquitwhen=errs=0\nquit=60000\n", "/boot/BGWGPU.PPM", wgpu_check, &rc);
	glp_words = glp_gl;
	KT_ASSERT(ok);
	KT_ASSERT_EQ(rc, 0);
	srv_end();
	n = read_title();
	tm_printf((UB *)"  the title: %s\n", brmeta);
	KT_ASSERT(glp_seen[4] >= 1);
	KT_ASSERT_EQ(glp_seen[2], 0);
	KT_ASSERT(glp_seen[0] >= 1);
	KT_ASSERT_EQ(glp_seen[1], 0);
	KT_ASSERT_EQ(glp_seen[3], 0);
	KT_ASSERT_EQ(glp_seen[5], 0);
	KT_ASSERT_EQ(glp_seen[6], 0);
	KT_ASSERT(find_text(brmeta, n, "adapter=compatibility") > 0);
	KT_ASSERT(find_text(brmeta, n, "cs=3.5.7.81") > 0);
	KT_ASSERT(find_text(brmeta, n, "px=255.0.0/0.12") > 0);
	KT_ASSERT(find_text(brmeta, n, "errs=0") > 0);
	for ( i = 0; i < 2; i++ ) KT_ASSERT_EQ(wg_ok[i], 1);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

#else
EXPORT void test_blink_webgpu( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_webnn( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_wgw( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_glgpu( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_v3dfall( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_gpu( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_gpuproc( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_gsurf( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_gpulost( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_glproc( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_gltex( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_gpuwgpu( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
