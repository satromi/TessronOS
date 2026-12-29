/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_dev.c
 *	Devices given to pages: cameras, microphones, USB, HID, serial
 *	ports, gamepads, MIDI, and the screen shared, with WebRTC.
 */

#include "ktest_v8_int.h"

/*
 * The page of test_blink_wam: an AudioContext's output (sinkId) moved to
 * no device and back to the default, a device that is not there refused,
 * the outputs listed; then the microphone's stream (the panel answered
 * with Enter) taken into the context by createMediaStreamSource and read
 * by an AnalyserNode: the sound is there.
 */
LOCAL CONST char page_wam[] =
	"<!DOCTYPE html><html><head><title>wam</title></head><body><script>var r = {};"
	"function done() { document.title = 'wam ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"(async function () {"
	" var ctx = new AudioContext(); r.sink0 = JSON.stringify(ctx.sinkId);"
	" try { r.outs = (await navigator.mediaDevices.enumerateDevices())"
	"  .filter(function (d) { return d.kind === 'audiooutput'; }).length; } catch (e) { r.outs = e.name; }"
	" try { await ctx.setSinkId({ type: 'none' }); r.none = typeof ctx.sinkId === 'object' ? ctx.sinkId.type : 'str'; }"
	" catch (e) { r.none = e.name; }"
	" try { await ctx.setSinkId(''); r.back = JSON.stringify(ctx.sinkId); } catch (e) { r.back = e.name; }"
	" try { await ctx.setSinkId('nosuch'); r.bad = 'taken'; } catch (e) { r.bad = e.name; }"
	" done();"
	" try { var st = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: false,"
	"   noiseSuppression: false, autoGainControl: false } });"
	"  await ctx.resume();"
	"  var src = ctx.createMediaStreamSource(st), an = ctx.createAnalyser(); an.fftSize = 2048; src.connect(an);"
	"  var buf = new Float32Array(2048), loud = 0;"
	"  for ( var i = 0; i < 40; i++ ) { await wait(100); an.getFloatTimeDomainData(buf);"
	"   for ( var j = 0; j < buf.length; j++ ) loud = Math.max(loud, Math.abs(buf[j])); }"
	"  r.msrc = loud > 0.1 ? 'heard' : 'silent:' + loud.toFixed(3); r.state = ctx.state;"
	"  st.getTracks().forEach(function (t) { t.stop(); });"
	" } catch (e) { r.msrc = e.name + ':' + e.message; }"
	" done(); })();"
	"</script></body></html>";

/*
 * The page of test_blink_mic: the microphone among the devices, a stream
 * of it (asked on a panel), and the sound of its track read through a
 * MediaStreamTrackProcessor: the title says the device's label, the
 * track's settings and how loud what came was.
 */
LOCAL CONST char page_mic[] =
	"<!DOCTYPE html><html><head><title>mic</title></head><body><script>var r = {};"
	"function done() { document.title = 'mic ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"(async function () {"
	" try { var st = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: false,"
	"   noiseSuppression: false, autoGainControl: false } });"
	"  var tr = st.getAudioTracks()[0], set = tr.getSettings(); r.track = tr.kind + ':' + set.sampleRate;"
	"  var ds = await navigator.mediaDevices.enumerateDevices();"
	"  r.devs = ds.filter(function (d) { return d.kind === 'audioinput'; }).map(function (d) { return d.label; }).join(',');"
	"  done();"
	"  var rd = new MediaStreamTrackProcessor({ track: tr }).readable.getReader(), loud = 0, n = 0;"
	"  while ( n < 60 ) { var x = await rd.read(); if ( x.done ) break; var a = x.value;"
	"   var f = new Float32Array(a.numberOfFrames); a.copyTo(f, { planeIndex: 0, format: 'f32-planar' }); a.close();"
	"   for ( var i = 0; i < f.length; i++ ) loud = Math.max(loud, Math.abs(f[i])); n++; }"
	"  r.loud = loud > 0.1 ? 'heard' : 'silent:' + loud; tr.stop();"
	" } catch (e) { r.err = e.name + ':' + e.message; }"
	" done(); })();"
	"</script></body></html>";

/*
 * The page of test_blink_cam: a stream of the camera (asked on a panel),
 * the camera among the devices, and a frame of its track read through a
 * MediaStreamTrackProcessor: the title says the track's size, the
 * device's label, the frame's size and format and how bright it was.
 */
LOCAL CONST char page_cam[] =
	"<!DOCTYPE html><html><head><title>cam</title></head><body><script>var r = {};"
	"function done() { document.title = 'cam ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"(async function () {"
	" try { var st = await navigator.mediaDevices.getUserMedia({ video: { width: 64, height: 48 } });"
	"  console.log('cam: stream');"
	"  var tr = st.getVideoTracks()[0], set = tr.getSettings(); r.track = tr.kind + ':' + set.width + 'x' + set.height;"
	"  done();"
	"  var ds = await navigator.mediaDevices.enumerateDevices();"
	"  r.devs = ds.filter(function (d) { return d.kind === 'videoinput'; }).map(function (d) { return d.label; }).join(',');"
	"  done(); console.log('cam: devices');"
	"  var rd = new MediaStreamTrackProcessor({ track: tr }).readable.getReader();"
	"  var x = await rd.read(), f = x.value; r.frame = f.codedWidth + 'x' + f.codedHeight + ':' + f.format;"
	"  var b = new Uint8Array(f.allocationSize()); await f.copyTo(b); f.close();"
	"  var sum = 0; for ( var i = 0; i < 64 * 48; i++ ) sum += b[i]; r.luma = Math.round(sum / (64 * 48));"
	"  var ph = await new ImageCapture(tr).takePhoto(); r.photo = ph.type + ':' + (ph.size > 100);"
	"  tr.stop();"
	" } catch (e) { r.err = e.name + ':' + e.message; }"
	" done(); })();"
	"</script></body></html>";

/*
 * The page of test_blink_webusb: a press of its button asks for the FTDI
 * serial converter (navigator.usb.requestDevice, a panel), opens it,
 * picks its configuration and claims its interface, sets its speed on the
 * control endpoint, writes its bulk OUT endpoint and reads its bulk IN
 * one, resets it and sets its speed again, and closes it; then the
 * devices the page has. The title says what came of each.
 */
LOCAL CONST char page_webusb[] =
	"<!DOCTYPE html><html><head><title>usb</title></head><body style=\"margin:0\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">usb</button>"
	"<script>var r = [];"
	"document.getElementById('b').onclick = async function () {"
	" try { var d = await navigator.usb.requestDevice({ filters: [{ vendorId: 0x0403 }] });"
	"  r.push(d.vendorId.toString(16) + ':' + d.productId.toString(16), d.productName);"
	"  await d.open(); await d.selectConfiguration(1); await d.claimInterface(0);"
	"  r.push('if' + d.configuration.interfaces.length + '/' + d.configuration.interfaces[0].alternate.endpoints.length);"
	"  var c = await d.controlTransferOut({ requestType: 'vendor', recipient: 'device', request: 3, value: 0x4138, index: 0 });"
	"  r.push('ctl:' + c.status);"
	"  var o = await d.transferOut(2, new TextEncoder().encode('hello')); r.push('out:' + o.status + ':' + o.bytesWritten);"
	"  var i = await d.transferIn(1, 64); r.push('in:' + i.status + ':' + (i.data.byteLength >= 2));"
	"  await d.reset(); r.push('reset');"
	"  var c2 = await d.controlTransferOut({ requestType: 'vendor', recipient: 'device', request: 3, value: 0x4138, index: 0 });"
	"  r.push('ctl:' + c2.status);"
	"  await d.close(); r.push('closed');"
	"  r.push('have' + (await navigator.usb.getDevices()).length);"
	" } catch (e) { r.push('err:' + e.name + ':' + e.message); }"
	" document.title = 'usb ' + r.join(' '); };"
	"</script></body></html>";

/*
 * The page of test_blink_webhid: a press of its button asks for a HID
 * device of QEMU's (navigator.hid.requestDevice, a panel), opens it and
 * counts its input reports; the title says what it is, the usage of its
 * first collection and the input reports it and the ones within it
 * declare, and the reports that came so far.
 */
LOCAL CONST char page_webhid[] =
	"<!DOCTYPE html><html><head><title>hid</title></head><body style=\"margin:0\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">hid</button>"
	"<script>var r = [], got = 0, d = null;"
	"function reps(c) { var n = c.inputReports.length; c.children.forEach(function (x) { n += reps(x); }); return n; }"
	"function say() { document.title = 'hid ' + r.join(' ') + ' in:' + got; }"
	"document.getElementById('b').onclick = async function () {"
	" try { var ds = await navigator.hid.requestDevice({ filters: [{ vendorId: 0x0627 }] }); d = ds[0];"
	"  var c = d.collections[0];"
	"  r.push(d.productName, d.vendorId.toString(16), 'c' + c.usagePage + '/' + c.usage, 'reports' + reps(c));"
	"  d.oninputreport = function (e) { if ( e.device === d && e.data.byteLength > 0 ) got++; say(); };"
	"  await d.open(); r.push('opened');"
	"  r.push('have' + (await navigator.hid.getDevices()).length);"
	" } catch (e) { r.push('err:' + e.name + ':' + e.message); }"
	" say(); };"
	"</script></body></html>";

/*
 * The page of test_blink_webusb_iso: a press of its button asks for
 * QEMU's USB audio device, opens it, picks the playing interface's
 * second setting and sends eight packets of silence, a millisecond each,
 * on its isochronous endpoint; the title says what came of each.
 */
LOCAL CONST char page_webusb_iso[] =
	"<!DOCTYPE html><html><head><title>iso</title></head><body style=\"margin:0\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">iso</button>"
	"<script>var r = [];"
	"document.getElementById('b').onclick = async function () {"
	" try { var d = await navigator.usb.requestDevice({ filters: [{ vendorId: 0x46f4 }] });"
	"  await d.open(); await d.selectConfiguration(1); await d.claimInterface(1);"
	"  await d.selectAlternateInterface(1, 1);"
	"  var e = d.configuration.interfaces[1].alternate.endpoints[0];"
	"  r.push(e.type + ':' + e.direction + ':' + e.endpointNumber);"
	"  var ps = Math.min(e.packetSize, 192), lens = [], i; for ( i = 0; i < 8; i++ ) lens.push(ps);"
	"  var o = await d.isochronousTransferOut(e.endpointNumber, new Uint8Array(ps * 8), lens);"
	"  r.push('packets:' + o.packets.filter(function (p) { return p.status == 'ok' && p.bytesWritten == ps; }).length);"
	"  await d.close(); r.push('closed');"
	" } catch (e) { r.push('err:' + e.name + ':' + e.message); }"
	" document.title = 'iso ' + r.join(' '); };"
	"</script></body></html>";

/*
 * The page of test_blink_devices: what the interfaces to a machine's
 * devices say on this one -- the battery, a wake lock, an accelerometer,
 * the keyboard's layout map, MIDI, related apps, a presentation's screen,
 * the app badge, HID and USB devices, gamepads, the screen's orientation,
 * the network, the posture, the virtual keyboard, the window's controls,
 * a protocol's handler, the launch queue -- and, on a press of the
 * button, a HID and a USB device asked for and navigator.share().
 */
LOCAL CONST char page_devices[] =
	"<!DOCTYPE html><html><head><title>dev</title></head><body style=\"margin:0\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">share</button>"
	"<script>var r = [];"
	"function done() { document.title = 'dev ' + r.join(' '); }"
	"document.getElementById('b').onclick = async function () {"
	" try { r.push('hidreq=' + (await navigator.hid.requestDevice({ filters: [] })).length); } catch (e) { r.push('hidreq=' + e.name); }"
	" try { await navigator.usb.requestDevice({ filters: [] }); r.push('usbreq=ok'); } catch (e) { r.push('usbreq=' + e.name); }"
	" try { await navigator.share({ title: 'T', text: 'shared-text' }); r.push('share=ok'); }"
	" catch (e) { r.push('share=' + e.name); } done(); };"
	"async function run() {"
	" try { var b = await navigator.getBattery(); r.push('bat=' + b.charging + ',' + b.level); } catch (e) { r.push('bat=' + e.name); }"
	" try { var w = await navigator.wakeLock.request('screen'); r.push('wake=' + w.type); } catch (e) { r.push('wake=' + e.name); }"
	" try { var m = await navigator.keyboard.getLayoutMap(); r.push('kbd=' + m.get('KeyA')); } catch (e) { r.push('kbd=' + e.name); }"
	" try { var a = await navigator.getInstalledRelatedApps(); r.push('apps=' + a.length); } catch (e) { r.push('apps=' + e.name); }"
	" try { var av = await new PresentationRequest('https://screen.example/').getAvailability();"
	"  r.push('pres=' + av.value); } catch (e) { r.push('pres=' + e.name); }"
	" try { await navigator.setAppBadge(3); r.push('badge=ok'); } catch (e) { r.push('badge=' + e.name); }"
	" try { r.push('bt=' + await navigator.bluetooth.getAvailability()); } catch (e) { r.push('bt=' + e.name); }"
	" try { var x = await navigator.requestMIDIAccess(); r.push('midi=' + x.inputs.size); } catch (e) { r.push('midi=' + e.name); }"
	" try { r.push('hid=' + (await navigator.hid.getDevices()).length); } catch (e) { r.push('hid=' + e.name); }"
	" try { r.push('usb=' + (await navigator.usb.getDevices()).length); } catch (e) { r.push('usb=' + e.name); }"
	" try { var gp = navigator.getGamepads(); r.push('pads=' + gp.length + ',' + gp.filter(function (x) { return x; }).length); }"
	" catch (e) { r.push('pads=' + e.name); }"
	" try { r.push('ori=' + screen.orientation.type); await screen.orientation.lock('portrait'); r.push('lock=ok'); }"
	" catch (e) { r.push('lock=' + e.name); }"
	" try { r.push('net=' + navigator.connection.effectiveType); } catch (e) { r.push('net=' + e.name); }"
	" try { r.push('pos=' + navigator.devicePosture.type); } catch (e) { r.push('pos=' + e.name); }"
	" try { r.push('vk=' + navigator.virtualKeyboard.overlaysContent); } catch (e) { r.push('vk=' + e.name); }"
	" try { r.push('wco=' + navigator.windowControlsOverlay.visible); } catch (e) { r.push('wco=' + e.name); }"
	" try { navigator.registerProtocolHandler('web+tron', location.origin + '/h?u=%s'); r.push('proto=ok'); }"
	" catch (e) { r.push('proto=' + e.name); }"
	" r.push('lq=' + (typeof launchQueue));"
	" await new Promise(function (ok) { try { var s = new Accelerometer();"
	"  s.onerror = function (e) { r.push('acc=' + e.error.name); ok(); };"
	"  s.onreading = function () { r.push('acc=reading'); ok(); }; s.start(); setTimeout(ok, 3000); }"
	"  catch (e) { r.push('acc=' + e.name); ok(); } });"
	" done(); }"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_serial: a button that asks for a serial port
 * (navigator.serial.requestPort(), the port chosen on the browser's
 * panel), opens it, writes a line to it, reads for a while, and closes
 * it. The first port is the console's, so the line shows in the log.
 */
LOCAL CONST char page_serial[] =
	"<!DOCTYPE html><html><head><title>ser</title></head><body style=\"margin:0\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">port</button>"
	"<script>var r = [];"
	"function done() { document.title = 'ser ' + r.join(' '); }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"r.push('has=' + ('serial' in navigator));"
	"document.getElementById('b').onclick = async function () { try {"
	" var p = await navigator.serial.requestPort(); r.push('chosen');"
	" await p.open({ baudRate: 115200 }); r.push('open');"
	" var w = p.writable.getWriter(); await w.write(new TextEncoder().encode('webserial-hello\\n'));"
	" w.releaseLock(); r.push('wrote');"
	" var rd = p.readable.getReader(); var got = await Promise.race([rd.read(), wait(800).then(function () { return null; })]);"
	" r.push('read=' + (got ? 'data' : 'none')); await rd.cancel(); rd.releaseLock();"
	" var ps = await navigator.serial.getPorts(); r.push('ports=' + ps.length);"
	" r.push('info=' + JSON.stringify(p.getInfo()));"
	" await p.close(); r.push('closed');"
	" } catch (e) { r.push('err=' + e.name + ':' + e.message); } done(); };"
	"done();"
	"</script></body></html>";

/*
 * The page of test_blink_rtc: two RTCPeerConnections of the page joined
 * through their offer, answer and candidates; a data channel opened
 * across, a message sent each way, and a canvas's video track sent and
 * received.
 */
LOCAL CONST char page_rtc[] =
	"<!DOCTYPE html><html><head><title>rtc</title></head><body>"
	"<canvas id=\"c\" width=\"64\" height=\"48\"></canvas><script>var r = [];"
	"function done() { document.title = 'rtc ' + r.join(' '); }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"async function run() { try {"
	" var a = new RTCPeerConnection(), b = new RTCPeerConnection();"
	" a.onicecandidate = function (e) { if (e.candidate) b.addIceCandidate(e.candidate); };"
	" b.onicecandidate = function (e) { if (e.candidate) a.addIceCandidate(e.candidate); };"
	" var c = document.getElementById('c'), x = c.getContext('2d'); x.fillStyle = 'red'; x.fillRect(0, 0, 64, 48);"
	" var k = 0; setInterval(function () { k++; x.fillStyle = 'rgb(' + (k * 7 % 256) + ',0,0)'; x.fillRect(0, 0, 64, 48); }, 100);"
	" var st = c.captureStream(10); a.addTrack(st.getVideoTracks()[0], st);"
	" var gotTrack = new Promise(function (ok) { b.ontrack = function (e) { ok(e.track.kind); }; });"
	" var dc = a.createDataChannel('d');"
	" var gotMsg = new Promise(function (ok) { b.ondatachannel = function (e) {"
	"  e.channel.onmessage = function (m) { e.channel.send('pong:' + m.data); ok(m.data); }; }; });"
	" var back = new Promise(function (ok) { dc.onmessage = function (m) { ok(m.data); }; });"
	" var opened = new Promise(function (ok) { dc.onopen = ok; });"
	" var o = await a.createOffer(); await a.setLocalDescription(o); await b.setRemoteDescription(o);"
	" var an = await b.createAnswer(); await b.setLocalDescription(an); await a.setRemoteDescription(an);"
	" r.push('sdp=ok');"
	" await Promise.race([opened, wait(15000)]); r.push('dc=' + dc.readyState);"
	" if (dc.readyState === 'open') dc.send('hello');"
	" r.push('msg=' + await Promise.race([gotMsg, wait(5000).then(function () { return 'none'; })]));"
	" r.push('back=' + await Promise.race([back, wait(5000).then(function () { return 'none'; })]));"
	" r.push('track=' + await Promise.race([gotTrack, wait(3000).then(function () { return 'none'; })]));"
	" r.push('ice=' + a.iceConnectionState);"
	" var frames = 0; for (var i = 0; i < 30 && frames === 0; i++) { await wait(200); var rep = await b.getStats();"
	"  rep.forEach(function (s) { if (s.type === 'inbound-rtp' && s.kind === 'video') frames = s.framesDecoded || 0; }); }"
	" r.push('frames=' + (frames > 0 ? 'some' : 'none'));"
	" } catch (e) { r.push('err=' + e.name + ':' + e.message); } done(); }"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_share. Each click on the button is one request of
 * getDisplayMedia, answered on the panel by the test: refused; a window,
 * whose picture and name are read and whose closing ends the track; the
 * browser's own window with its sound, an oscillator being played.
 */
LOCAL CONST char page_share[] =
	"<!DOCTYPE html><html><head><title>share</title></head><body style=\"margin:0;background:#00a000\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:300px;height:100px\">go</button>"
	"<script>var r = [], n = 0;"
	"function done() { document.title = 'share ' + r.join(' ') + ' end'; }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"async function look(st, tag) { var t = st.getVideoTracks()[0], set = t.getSettings();"
	" var rd = new MediaStreamTrackProcessor({ track: t }).readable.getReader();"
	" var f = (await rd.read()).value, w = f.displayWidth, h = f.displayHeight;"
	" var c = new OffscreenCanvas(w, h), x = c.getContext('2d'); x.drawImage(f, 0, 0);"
	" var p = x.getImageData(w >> 1, h >> 1, 1, 1).data; f.close(); rd.releaseLock();"
	" r.push(tag + '=' + set.displaySurface + ',' + w + 'x' + h + ',audio' + st.getAudioTracks().length);"
	" r.push(tag + 'label=' + t.label.replace(/ /g, '_')); r.push(tag + 'rgb=' + p[0] + ',' + p[1] + ',' + p[2]);"
	" r.push(tag + 'red=' + (p[0] > 150 && p[1] < 90 && p[2] < 120)); return t; }"
	"document.getElementById('b').onclick = async function () { n++; try {"
	" if (n === 1) { try { await navigator.mediaDevices.getDisplayMedia({ video: true }); r.push('cancel=none'); }"
	"  catch (e) { r.push('cancel=' + e.name); } return; }"
	" if (n === 2) { var st = await navigator.mediaDevices.getDisplayMedia({ video: true, selfBrowserSurface: 'exclude' });"
	"  var t = await look(st, 'win');"
	"  var ended = new Promise(function (ok) { t.onended = function () { ok(true); }; setTimeout(function () { ok(false); }, 9000); });"
	"  r.push('ended=' + await ended); return; }"
	" var ac = new AudioContext(), o = ac.createOscillator(), g = ac.createGain(); g.gain.value = 0.5;"
	" o.frequency.value = 440; o.connect(g); g.connect(ac.destination); o.start(); await ac.resume();"
	" var st = await navigator.mediaDevices.getDisplayMedia({ video: true, audio: true, selfBrowserSurface: 'include' });"
	" var t = await look(st, 'self'); var at = st.getAudioTracks()[0];"
	" if (at) { var an = ac.createAnalyser(), z = ac.createGain(); z.gain.value = 0;"
	"  ac.createMediaStreamSource(new MediaStream([at])).connect(an); an.connect(z); z.connect(ac.destination);"
	"  var b = new Float32Array(2048), top = 0, i, k;"
	"  for (k = 0; k < 40; k++) { await wait(100); an.getFloatTimeDomainData(b);"
	"   for (i = 0; i < b.length; i++) top = Math.max(top, Math.abs(b[i])); }"
	"  r.push('level=' + (top > 0.05 ? 'some' : 'none') + ',' + top.toFixed(3)); }"
	" st.getTracks().forEach(function (q) { q.stop(); }); o.stop();"
	" } catch (e) { r.push('err' + n + '=' + e.name + ':' + e.message.replace(/ /g, '_')); } if (n >= 3) done(); };"
	"</script></body></html>";

/*
 * The page of test_blink_share2. Each click on the button asks for the
 * screen (getDisplayMedia), answered on the panel by the test with one of
 * the screens: the picture's surface, size, label and the colour at its
 * middle are read; the main screen's share is stopped at once. Another
 * screen's pictures are read until its track ends (the test changes the
 * screen and then takes it away): each size they came at in turn, with
 * the track's settings and the video element's size at the last picture
 * of that size, and the colours seen at the middle (r red, b blue).
 */
LOCAL CONST char page_share2[] =
	"<!DOCTYPE html><html><head><title>share2</title></head><body style=\"margin:0;background:#00a000\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:300px;height:100px\">go</button>"
	"<script>var r = [], n = 0;"
	"function done() { document.title = 'share2 ' + r.join(' ') + ' end'; }"
	"function colour(f) { var w = f.displayWidth, h = f.displayHeight, c = new OffscreenCanvas(w, h), x = c.getContext('2d');"
	" x.drawImage(f, 0, 0); var p = x.getImageData(w >> 1, h >> 1, 1, 1).data;"
	" return p[0] > 150 && p[1] < 90 && p[2] < 120 ? 'r' : p[2] > 150 && p[0] < 90 && p[1] < 120 ? 'b' : ''; }"
	"document.getElementById('b').onclick = async function () { n++; try {"
	" var st = await navigator.mediaDevices.getDisplayMedia({ video: true }), t = st.getVideoTracks()[0];"
	" var set = t.getSettings(), main = t.label.indexOf('画面 1') == 0 || t.label == '画面全体', tag = main ? 'm' + n : 'scr';"
	" var rd = new MediaStreamTrackProcessor({ track: t }).readable.getReader();"
	" var f = (await rd.read()).value, w = f.displayWidth, h = f.displayHeight, c0 = colour(f); f.close();"
	" r.push(tag + '=' + set.displaySurface + ',' + w + 'x' + h); r.push(tag + 'label=' + t.label.replace(/ /g, '_'));"
	" r.push(tag + 'red=' + (c0 == 'r'));"
	" if ( main ) { rd.releaseLock(); t.stop(); done(); return; }"
	" var v = document.createElement('video'); v.muted = true; v.srcObject = st; document.body.appendChild(v); v.play();"
	" var ended = false, start = Date.now(), seen = [], cur = null, pend = null; t.onended = function () { ended = true; };"
	" while (!ended && Date.now() - start < 40000) {"
	"  if (pend == null) pend = rd.read();"
	"  var got = await Promise.race([pend, new Promise(function (ok) { setTimeout(function () { ok(null); }, 1000); })]);"
	"  if (got == null) continue; pend = null; if (got.done) break; f = got.value;"
	"  w = f.displayWidth; h = f.displayHeight; var k = colour(f); f.close();"
	"  if (cur == null || cur.w != w || cur.h != h) { cur = { w: w, h: h, c: '' }; seen.push(cur); }"
	"  if (k && cur.c.indexOf(k) < 0) cur.c += k;"
	"  var s2 = t.getSettings(); cur.set = s2.width + 'x' + s2.height; cur.v = v.videoWidth + 'x' + v.videoHeight; }"
	" r.push('sizes=' + seen.map(function (q) { return q.w + 'x' + q.h + '/' + q.set + '/' + q.v + '/' + (q.c || '-'); }).join(';'));"
	" r.push('ended=' + ended);"
	" } catch (e) { r.push('err' + n + '=' + e.name); } done(); };"
	"</script></body></html>";

/*
 * The page of test_blink_meet: what a video meeting's page in a browser
 * uses of WebRTC. The codecs the senders offer; for each of VP8, VP9,
 * H.264 and AV1, two RTCPeerConnections of the page sending a 640x360
 * canvas at 30 frames a second with that codec alone, and how many frames
 * a second were encoded and decoded, at what size, by which encoder (the
 * first also sends an oscillator's sound, played by an <audio> element
 * on the receiving side: the samples received tell that WebRTC's sound
 * is pulled and played); the camera's permission as a query answers it.
 * A click on the button asks for the screen (getDisplayMedia) and reads
 * a frame of it.
 */
LOCAL CONST char page_meet[] =
	"<!DOCTYPE html><html><head><title>meet</title></head><body style=\"margin:0\">"
	"<canvas id=\"c\" width=\"640\" height=\"360\" style=\"width:320px;height:180px\"></canvas>"
	"<audio id=\"au\" autoplay></audio>"
	"<button id=\"share\" style=\"position:absolute;left:0;top:200px;width:300px;height:100px;z-index:9\">share</button>"
	"<script>var r = [], s2 = 'share=none';"
	"function done() { document.title = 'meet ' + r.join(' ') + ' ' + s2; }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"var c = document.getElementById('c'), x = c.getContext('2d'), k = 0;"
	"setInterval(function () { k++; x.fillStyle = 'hsl(' + (k * 7 % 360) + ',80%,50%)'; x.fillRect(0, 0, 640, 360);"
	" x.fillStyle = '#fff'; x.fillRect((k * 8) % 600, 100 + (k * 3) % 200, 40, 40); }, 33);"
	"document.getElementById('share').onclick = async function () { try {"
	" var st = await navigator.mediaDevices.getDisplayMedia({ video: true });"
	" var t = st.getVideoTracks()[0], set = t.getSettings();"
	" var rd = new MediaStreamTrackProcessor({ track: t }).readable.getReader();"
	" var f = (await rd.read()).value; s2 = 'share=' + set.displaySurface + ',' + f.codedWidth + 'x' + f.codedHeight"
	"  + ',audio' + st.getAudioTracks().length; f.close(); t.stop();"
	" } catch (e) { s2 = 'share=' + e.name; } done(); };"
	"function stat(rep, type, kind) { var o = null; rep.forEach(function (v) { if (v.type === type && v.kind === kind) o = v; }); return o || {}; }"
	"async function one(codec, sound) {"
	" var a = new RTCPeerConnection(), b = new RTCPeerConnection();"
	" a.onicecandidate = function (e) { if (e.candidate) b.addIceCandidate(e.candidate); };"
	" b.onicecandidate = function (e) { if (e.candidate) a.addIceCandidate(e.candidate); };"
	" var vs = c.captureStream(30); a.addTrack(vs.getVideoTracks()[0], vs);"
	" if (sound) a.addTrack(sound.getAudioTracks()[0], sound);"
	" b.ontrack = function (e) { if (e.track.kind === 'audio') { var el = document.getElementById('au');"
	"  el.srcObject = e.streams[0]; el.play().catch(function () {}); } };"
	" var o = await a.createOffer(); await a.setLocalDescription(o); await b.setRemoteDescription(o);"
	" var want = RTCRtpReceiver.getCapabilities('video').codecs.filter(function (q) { return q.mimeType.toLowerCase() === 'video/' + codec.toLowerCase(); });"
	" b.getTransceivers().forEach(function (t) { if (t.receiver.track.kind === 'video') t.setCodecPreferences(want); });"
	" var an = await b.createAnswer(); await b.setLocalDescription(an); await a.setRemoteDescription(an);"
	" await wait(4000);"
	" var s1 = stat(await a.getStats(), 'outbound-rtp', 'video'), d1 = stat(await b.getStats(), 'inbound-rtp', 'video');"
	" await wait(3000);"
	" var ra = await a.getStats(), rb = await b.getStats();"
	" var s3 = stat(ra, 'outbound-rtp', 'video'), d3 = stat(rb, 'inbound-rtp', 'video'), au = stat(rb, 'inbound-rtp', 'audio');"
	" var cd = ''; ra.forEach(function (v) { if (v.id === s3.codecId) cd = v.mimeType; });"
	" r.push(codec + '=' + cd + ',enc' + Math.round(((s3.framesEncoded || 0) - (s1.framesEncoded || 0)) / 3)"
	"  + ',dec' + Math.round(((d3.framesDecoded || 0) - (d1.framesDecoded || 0)) / 3) + ',' + s3.frameWidth + 'x' + s3.frameHeight"
	"  + ',' + s3.encoderImplementation + ',' + s3.qualityLimitationReason);"
	" if (sound) r.push('rtcaudio=' + ((au.totalSamplesReceived || 0) > 0 ? 'some' : 'none') + ',' + (au.totalSamplesReceived || 0)"
	"  + ',lvl' + (au.audioLevel || 0).toFixed(2));"
	" a.close(); b.close(); }"
	"async function run() { try {"
	" var vc = RTCRtpSender.getCapabilities('video').codecs.map(function (q) { return q.mimeType.split('/')[1]; });"
	" r.push('caps=' + ['VP8', 'VP9', 'H264', 'AV1'].filter(function (n) { return vc.indexOf(n) >= 0; }).join(','));"
	" r.push('opus=' + RTCRtpSender.getCapabilities('audio').codecs.some(function (q) { return q.mimeType === 'audio/opus'; }));"
	" r.push('camperm=' + (await navigator.permissions.query({ name: 'camera' })).state);"
	" r.push('coi=' + self.crossOriginIsolated);"
	" var ctx = new AudioContext(), osc = ctx.createOscillator(), dst = ctx.createMediaStreamDestination();"
	" osc.frequency.value = 440; osc.connect(dst); osc.start();"
	" await one('VP8', dst.stream); await one('VP9'); await one('H264'); await one('AV1');"
	" } catch (e) { r.push('err=' + e.name + ':' + e.message); } r.push('end'); done(); }"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_pad: the gamepads, looked at each tenth of a
 * second; the first one there written in the title with its mapping and
 * what its buttons, stick and pad say
 */
LOCAL CONST char page_pad[] =
	"<!DOCTYPE html><html><head><title>pad</title></head><body><script>var r = { ev: 0 };"
	"function done() { document.title = 'pad ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"addEventListener('gamepadconnected', function (e) { r.ev++; r.evid = e.gamepad.index; done(); });"
	"setInterval(function () {"
	" var g = navigator.getGamepads().filter(function (x) { return x; });"
	" r.n = g.length; if ( !g.length ) { done(); return; }"
	" var p = g[0]; r.id = '[' + p.id + ']'; r.map = p.mapping; r.nb = p.buttons.length; r.na = p.axes.length;"
	" if ( p.buttons[0].pressed ) r.b0 = 'pressed';"
	" if ( p.axes[0] > 0.9 ) r.ax0 = 'right';"
	" if ( p.buttons[12] && p.buttons[12].pressed ) r.up = 'pressed';"
	" if ( r.b0 && !p.buttons[0].pressed ) r.b0 = 'released';"
	" done(); }, 100);"
	"</script></body></html>";

/*
 * The page of test_blink_midi: Web MIDI with system exclusive messages on
 * the USB MIDI device, which sends back what it is sent: a note and a
 * system exclusive message go out and come back in
 */
LOCAL CONST char page_midi[] =
	"<!DOCTYPE html><html><head><title>midi</title></head><body><script>var r = {};"
	"function done() { document.title = 'midi ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"navigator.requestMIDIAccess({ sysex: true }).then(function (a) {"
	" r.in = a.inputs.size; r.out = a.outputs.size;"
	" var i = Array.from(a.inputs.values())[0], o = Array.from(a.outputs.values())[0];"
	" if ( !i || !o ) { done(); return; }"
	" r.name = '[' + i.name + '/' + o.name + ']'; var got = [];"
	" i.onmidimessage = function (e) { got.push(Array.from(e.data).join(',')); r.got = got.join('|'); done(); };"
	" o.send([0x90, 60, 100]);"
	" setTimeout(function () { o.send([0xf0, 0x7d, 1, 2, 3, 4, 5, 0xf7]); }, 400);"
	" done(); }, function (e) { r.err = e.name; done(); });"
	"</script></body></html>";

LOCAL CONST char page_capture[] =
	"<!DOCTYPE html><html><head><title>cap</title></head><body style=\"margin:0\">"
	"<canvas id=\"c\" width=\"64\" height=\"48\"></canvas>"
	"<script>var r = [];"
	"function done() { document.title = 'cap ' + r.join(' '); }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"async function run() {"
	" try { var d = await navigator.mediaDevices.enumerateDevices();"
	"  r.push('devs=' + d.filter(function (x) { return x.kind !== 'audiooutput'; }).length); } catch (e) { r.push('devs=' + e.name); }"
	" try { await navigator.mediaDevices.getUserMedia({ audio: true, video: true }); r.push('gum=ok'); }"
	" catch (e) { r.push('gum=' + e.name); }"
	" try { r.push('voices=' + speechSynthesis.getVoices().length); } catch (e) { r.push('voices=' + e.name); }"
	" await new Promise(function (ok) { try { var u = new SpeechSynthesisUtterance('a');"
	"  u.onerror = function (e) { r.push('speak=' + e.error); ok(); };"
	"  u.onend = function () { r.push('speak=end'); ok(); }; speechSynthesis.speak(u); setTimeout(ok, 2000); }"
	"  catch (e) { r.push('speak=' + e.name); ok(); } });"
	" await new Promise(function (ok) { try { var R = window.SpeechRecognition || window.webkitSpeechRecognition;"
	"  var s = new R(); s.onerror = function (e) { r.push('rec=' + e.error); ok(); };"
	"  s.onend = function () { ok(); }; s.start(); setTimeout(ok, 2000); }"
	"  catch (e) { r.push('rec=' + e.name); ok(); } });"
	" try { var c = document.getElementById('c'), x = c.getContext('2d');"
	"  var st = c.captureStream(10), parts = [];"
	"  var m = new MediaRecorder(st, { mimeType: 'video/webm;codecs=vp8' });"
	"  m.ondataavailable = function (e) { parts.push(e.data); };"
	"  var stopped = new Promise(function (ok) { m.onstop = ok; });"
	"  m.start();"
	"  for (var i = 0; i < 10; i++) { x.fillStyle = 'rgb(' + (i * 25) + ',80,160)'; x.fillRect(0, 0, 64, 48); await wait(100); }"
	"  m.stop(); await Promise.race([stopped, wait(3000)]);"
	"  var b = new Blob(parts); r.push('mr=' + (b.size > 0 ? 'data' : 'empty') + ',' + m.mimeType.split(';')[0]); }"
	" catch (e) { r.push('mr=' + e.name); }"
	" done(); }"
	"run();"
	"</script></body></html>";

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_dev[] = {
	SRV_PAGE("/dev", page_devices),
	SRV_PAGE("/ser", page_serial),
	SRV_PAGE("/share2", page_share2),
	SRV_PAGE("/share", page_share),
	SRV_PAGE("/meet", page_meet),
	SRV_PAGE("/rtc", page_rtc),
	SRV_PAGE("/wam", page_wam),
	SRV_PAGE("/mic", page_mic),
	SRV_PAGE("/cam", page_cam),
	SRV_PAGE("/usb", page_webusb),
	SRV_PAGE("/hid", page_webhid),
	SRV_PAGE("/iso", page_webusb_iso),
	SRV_PAGE("/pad", page_pad),
	SRV_PAGE("/midi", page_midi),
	SRV_PAGE("/cap", page_capture),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

/*
 * The microphone (BROWSER_BLINK=1): the sound device records what this
 * test hands it (knl_snd_loopback: a square wave of 1 kHz, as if from a
 * microphone at 48 kHz). "/mic" lists the microphone, asks for a stream of
 * it (the panel answered with Enter) and reads its track: the sound is
 * there.
 */
LOCAL void mic_check( CONST TS_UUID *page )
{
	static UB	wave[4800 * 4];
	INT		i, t;

	(void)page;
	for ( i = 0; i < 4800; i++ ) {
		H	v = ( ( i / 24 ) & 1 ) ? 12000 : -12000;

		wave[i * 4] = wave[i * 4 + 2] = (UB)( v & 0xff );
		wave[i * 4 + 1] = wave[i * 4 + 3] = (UB)( ( v >> 8 ) & 0xff );
	}
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 許可: the microphone */
	for ( t = 0; t < 80; t++ ) {	/* eight seconds of it, in tenths */
		knl_snd_feed(wave, 4800, 2);
		tk_dly_tsk(100);
	}
}

EXPORT void test_blink_mic( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18141/mic", &page) ) return;
	if ( !srv_start(HTTP_PORT + 61) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	knl_snd_loopback(TRUE);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, mic_check), 0);
		desk_down();
	}
	knl_snd_loopback(FALSE);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "track=audio:48000") > 0);
	KT_ASSERT(find_text(brmeta, n, "devs=\xe3\x83\x9e\xe3\x82\xa4\xe3\x82\xaf") > 0);	/* マイク */
	KT_ASSERT(find_text(brmeta, n, "loud=heard") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Web Audio's input and output (BROWSER_BLINK=1): the sound device records
 * the square wave mic_check hands it; "/wam" (see page_wam) moves an
 * AudioContext's output and reads the microphone through the context.
 */
EXPORT void test_blink_wam( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18150/wam", &page) ) return;
	if ( !srv_start(HTTP_PORT + 70) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	knl_snd_loopback(TRUE);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, mic_check), 0);
		desk_down();
	}
	knl_snd_loopback(FALSE);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "sink0=\"\"") > 0);
	KT_ASSERT(find_text(brmeta, n, "outs=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "none=none") > 0);
	KT_ASSERT(find_text(brmeta, n, "back=\"\"") > 0);
	KT_ASSERT(find_text(brmeta, n, "bad=NotFoundError") > 0);
	KT_ASSERT(find_text(brmeta, n, "msrc=heard") > 0);
	KT_ASSERT(find_text(brmeta, n, "state=running") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The camera (BROWSER_BLINK=1): the camera device's own camera
 * (knl_cam_loopback: YUY2 and MJPEG, 64 x 48) is handed frames of
 * brightness 200 by this test. "/cam" asks for a stream of it (the panel
 * answered with Enter), lists it and reads a frame of its track, which
 * came as YUY2 and is I420 now: as bright as it was; and a photo of it
 * (ImageCapture.takePhoto), a JPEG.
 */
LOCAL void cam_check( CONST TS_UUID *page )
{
	static UB	frame[64 * 48 * 2];
	INT		i, t;

	(void)page;
	for ( i = 0; i < 64 * 48; i++ ) {
		frame[i * 2] = 200;			/* Y */
		frame[i * 2 + 1] = 128;			/* U and V by turns */
	}
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 許可: the camera */
	for ( t = 0; t < 80; t++ ) {	/* eight seconds of it, ten frames a second */
		knl_cam_feed(frame, sizeof(frame));
		tk_dly_tsk(100);
	}
}

/* A JPEG of 64 x 48 all of grey 200 (RGB 200, 200, 200), a frame of the MJPEG test */
LOCAL CONST UB jpeg_grey[] = { 0xff,0xd8,0xff,0xe0,0x00,0x10,0x4a,0x46,0x49,0x46,0x00,0x01,0x01,0x00,0x00,0x01,0x00,0x01,0x00,0x00,0xff,0xdb,0x00,0x43,0x00,0x03,0x02,0x02,0x03,0x02,0x02,0x03,0x03,0x03,0x03,0x04,0x03,0x03,0x04,0x05,0x08,0x05,0x05,0x04,0x04,0x05,0x0a,0x07,0x07,0x06,0x08,0x0c,0x0a,0x0c,0x0c,0x0b,0x0a,0x0b,0x0b,0x0d,0x0e,0x12,0x10,0x0d,0x0e,0x11,0x0e,0x0b,0x0b,0x10,0x16,0x10,0x11,0x13,0x14,0x15,0x15,0x15,0x0c,0x0f,0x17,0x18,0x16,0x14,0x18,0x12,0x14,0x15,0x14,0xff,0xdb,0x00,0x43,0x01,0x03,0x04,0x04,0x05,0x04,0x05,0x09,0x05,0x05,0x09,0x14,0x0d,0x0b,0x0d,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0x14,0xff,0xc0,0x00,0x11,0x08,0x00,0x30,0x00,0x40,0x03,0x01,0x22,0x00,0x02,0x11,0x01,0x03,0x11,0x01,0xff,0xc4,0x00,0x1f,0x00,0x00,0x01,0x05,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0xff,0xc4,0x00,0xb5,0x10,0x00,0x02,0x01,0x03,0x03,0x02,0x04,0x03,0x05,0x05,0x04,0x04,0x00,0x00,0x01,0x7d,0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,0xff,0xc4,0x00,0x1f,0x01,0x00,0x03,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0xff,0xc4,0x00,0xb5,0x11,0x00,0x02,0x01,0x02,0x04,0x04,0x03,0x04,0x07,0x05,0x04,0x04,0x00,0x01,0x02,0x77,0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa,0xff,0xda,0x00,0x0c,0x03,0x01,0x00,0x02,0x11,0x03,0x11,0x00,0x3f,0x00,0xfb,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x02,0x8a,0x28,0xa0,0x0f,0xff,0xd9 };

/* As cam_check, the frames a JPEG */
LOCAL void cam_check_mjpeg( CONST TS_UUID *page )
{
	INT	t;

	(void)page;
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 許可: the camera */
	for ( t = 0; t < 80; t++ ) {
		knl_cam_feed(jpeg_grey, sizeof(jpeg_grey));
		tk_dly_tsk(100);
	}
}

/*
 * The camera's MJPEG (BROWSER_BLINK=1): the kernel's own camera offers
 * MJPEG alone, and is handed a JPEG of grey 200. The frame of the track
 * is I420, decoded and turned to YUV of the video range: its brightness
 * is near 16 + 219 * 200 / 255, 188.
 */
EXPORT void test_blink_cam_mjpeg( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18142/cam", &page) ) return;
	if ( !srv_start(HTTP_PORT + 62) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	knl_cam_loopback_formats(2);
	knl_cam_loopback(TRUE);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, cam_check_mjpeg), 0);
		desk_down();
	}
	knl_cam_loopback(FALSE);
	knl_cam_loopback_formats(3);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "track=video:64x48") > 0);
	KT_ASSERT(find_text(brmeta, n, "frame=64x48:I420") > 0);
	KT_ASSERT(find_text(brmeta, n, "luma=18") > 0 || find_text(brmeta, n, "luma=19") > 0);
	KT_ASSERT(find_text(brmeta, n, "photo=image/jpeg:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

EXPORT void test_blink_cam( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18142/cam", &page) ) return;
	if ( !srv_start(HTTP_PORT + 62) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	knl_cam_loopback(TRUE);
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, cam_check), 0);
		desk_down();
	}
	knl_cam_loopback(FALSE);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "track=video:64x48") > 0);
	KT_ASSERT(find_text(brmeta, n, "devs=Test camera") > 0);
	KT_ASSERT(find_text(brmeta, n, "frame=64x48:I420") > 0);
	KT_ASSERT(find_text(brmeta, n, "luma=200") > 0);
	KT_ASSERT(find_text(brmeta, n, "photo=image/jpeg:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebUSB (BROWSER_BLINK=1): an FTDI serial converter (QEMU's usb-serial,
 * which no class driver takes) is plugged into the hub's fourth port,
 * its line reading /dev/zero of the host. "/usb"'s button asks for it;
 * the panel is answered with Enter (the first device); the page opens
 * it and moves data on its control and bulk endpoints.
 */
LOCAL void webusb_check( CONST TS_UUID *page )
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
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 了解: the first device */
	tk_dly_tsk(6000);
}

EXPORT void test_blink_webusb( void )
{
	T_FSTAT		st;
	T_USBSTAT	us;
	TS_UUID		page;
	UW		gen;
	INT		n, t;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( ts_usb_stat(&us) < E_OK ) KT_SKIP("no USB");
	gen = us.gen;
	tm_printf((UB*)"KTEST QMP {\"execute\":\"chardev-add\",\"arguments\":{\"id\":\"wus1\","
		  "\"backend\":{\"type\":\"file\",\"data\":{\"in\":\"/dev/zero\",\"out\":\"/dev/null\"}}}}\n");
	tk_dly_tsk(300);
	tm_printf((UB*)"KTEST QMP {\"execute\":\"device_add\",\"arguments\":"
		  "{\"driver\":\"usb-serial\",\"bus\":\"xhci.0\",\"port\":\"4.4\",\"chardev\":\"wus1\",\"id\":\"wus\"}}\n");
	for ( t = 0; t < 50 && ts_usb_stat(&us) >= E_OK && us.gen == gen; t++ ) tk_dly_tsk(100);
	if ( us.gen == gen ) KT_SKIP("no QEMU monitor to plug a device in with");
	tk_dly_tsk(500);
	if ( !make_page("http://127.0.0.1:18144/usb", &page) ) return;
	if ( !srv_start(HTTP_PORT + 64) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, webusb_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "usb 403:6001 QEMU USB SERIAL if1/2 ctl:ok out:ok:5 in:ok:true reset ctl:ok closed have1") > 0);
	KT_ASSERT(find_text(brmeta, n, "err:") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	tm_printf((UB*)"KTEST QMP {\"execute\":\"device_del\",\"arguments\":{\"id\":\"wus\"}}\n");
	tk_dly_tsk(1000);
	tm_printf((UB*)"KTEST QMP {\"execute\":\"chardev-remove\",\"arguments\":{\"id\":\"wus1\"}}\n");
}

/*
 * WebHID (BROWSER_BLINK=1): a second QEMU USB mouse is plugged into the
 * hub's fourth port, with the HID class driver told to leave a device of
 * its name (knl_hid_leave), so that it is a program's. "/hid"'s button
 * asks for it; the panel is answered with Enter; the page opens it, and
 * the mouse is moved through the QEMU monitor: its input reports come.
 */
IMPORT void knl_hid_leave( CONST UB *product );

LOCAL void webhid_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y, t;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(1500);
	x = wp.wleft + 30;
	y = wp.wtop + BAR_H + 18;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 了解: the first device */
	tk_dly_tsk(3000);
	for ( t = 0; t < 10; t++ ) {	/* the mouse moved: its reports */
		tm_printf((UB*)"KTEST QMP {\"execute\":\"input-send-event\",\"arguments\":{\"events\":"
			  "[{\"type\":\"rel\",\"data\":{\"axis\":\"x\",\"value\":5}}]}}\n");
		tk_dly_tsk(300);
	}
	tk_dly_tsk(2000);
}

EXPORT void test_blink_webhid( void )
{
	T_FSTAT		st;
	T_USBSTAT	us;
	TS_UUID		page;
	UW		gen;
	INT		n, t;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( ts_usb_stat(&us) < E_OK ) KT_SKIP("no USB");
	knl_hid_leave((CONST UB *)"QEMU USB Mouse");
	gen = us.gen;
	tm_printf((UB*)"KTEST QMP {\"execute\":\"device_add\",\"arguments\":"
		  "{\"driver\":\"usb-mouse\",\"bus\":\"xhci.0\",\"port\":\"4.4\",\"id\":\"whm\"}}\n");
	for ( t = 0; t < 50 && ts_usb_stat(&us) >= E_OK && us.gen == gen; t++ ) tk_dly_tsk(100);
	tk_dly_tsk(500);
	knl_hid_leave(NULL);
	if ( us.gen == gen ) KT_SKIP("no QEMU monitor to plug a device in with");
	if ( !make_page("http://127.0.0.1:18145/hid", &page) ) return;
	if ( !srv_start(HTTP_PORT + 65) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=16000\n", NULL, webhid_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "hid QEMU USB Mouse 627 c1/2 reports1 opened have1 in:") > 0);
	KT_ASSERT(find_text(brmeta, n, "in:0") < 0);
	KT_ASSERT(find_text(brmeta, n, "err:") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	tm_printf((UB*)"KTEST QMP {\"execute\":\"device_del\",\"arguments\":{\"id\":\"whm\"}}\n");
	tk_dly_tsk(1000);
}

/*
 * WebUSB's isochronous transfers (BROWSER_BLINK=1): a second QEMU USB
 * audio device is plugged into the hub's fourth port, with the audio
 * class driver told to leave a device of its name (knl_uac_leave), so
 * that it is a program's. "/iso"'s button asks for it (the panel
 * answered with Enter); the page sends eight packets on its playing
 * endpoint, every one sent whole.
 */
IMPORT void knl_uac_leave( CONST UB *product );

EXPORT void test_blink_webusb_iso( void )
{
	T_FSTAT		st;
	T_USBSTAT	us;
	TS_UUID		page;
	UW		gen;
	INT		n, t;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( ts_usb_stat(&us) < E_OK ) KT_SKIP("no USB");
	knl_uac_leave((CONST UB *)"QEMU USB Audio");
	gen = us.gen;
	tm_printf((UB*)"KTEST QMP {\"execute\":\"device_add\",\"arguments\":"
		  "{\"driver\":\"usb-audio\",\"bus\":\"xhci.0\",\"port\":\"4.4\",\"audiodev\":\"snd0\",\"id\":\"wua\"}}\n");
	for ( t = 0; t < 50 && ts_usb_stat(&us) >= E_OK && us.gen == gen; t++ ) tk_dly_tsk(100);
	tk_dly_tsk(500);
	knl_uac_leave(NULL);
	if ( us.gen == gen ) KT_SKIP("no QEMU monitor to plug a device in with");
	if ( !make_page("http://127.0.0.1:18146/iso", &page) ) return;
	if ( !srv_start(HTTP_PORT + 66) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, webusb_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "iso isochronous:out:1 packets:8 closed") > 0);
	KT_ASSERT(find_text(brmeta, n, "err:") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	tm_printf((UB*)"KTEST QMP {\"execute\":\"device_del\",\"arguments\":{\"id\":\"wua\"}}\n");
	tk_dly_tsk(1000);
}

/*
 * The interfaces to a machine's devices (BROWSER_BLINK=1): "/dev" is told
 * what this machine has (no battery: charging and full; a wake lock;
 * the US layout; no related apps, no second screen; no sensor), and a
 * press of its button shares a text into the tray.
 */
LOCAL void devices_check( CONST TS_UUID *page )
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
	tk_dly_tsk(3500);
	type_key(0x28, 0);		/* 許可: the MIDI devices */
	tk_dly_tsk(3000);
	x = wp.wleft + 30;
	y = wp.wtop + BAR_H + 18;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(3000);
}

EXPORT void test_blink_devices( void )
{
	static char	buf[1024];
	T_FSTAT		st;
	TS_UUID		page;
	T_TRINF		inf;
	SZ		asz = 0;
	INT		n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	(void)tr_clr_tra();
	if ( !make_page("http://127.0.0.1:18128/dev", &page) ) return;
	if ( !srv_start(HTTP_PORT + 48) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=12000\nfeatures=WebShare\n", NULL, devices_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "bat=true,1") > 0);
	KT_ASSERT(find_text(brmeta, n, "wake=screen") > 0);
	KT_ASSERT(find_text(brmeta, n, "kbd=a") > 0);
	KT_ASSERT(find_text(brmeta, n, "apps=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "pres=false") > 0);
	KT_ASSERT(find_text(brmeta, n, "badge=ok") > 0);
	/* no Web Bluetooth, as in Chrome on Linux: navigator.bluetooth is not there */
	KT_ASSERT(find_text(brmeta, n, "bt=TypeError") > 0);
	KT_ASSERT(find_text(brmeta, n, "midi=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "hid=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "usb=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "pads=8,0") > 0);		/* eight places from Chromium 158 (kItemsLengthCap) */
	KT_ASSERT(find_text(brmeta, n, "hidreq=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "usbreq=NotFoundError") > 0);
	KT_ASSERT(find_text(brmeta, n, "ori=landscape-primary lock=NotSupportedError") > 0);
	KT_ASSERT(find_text(brmeta, n, "net=4g pos=continuous vk=false wco=false proto=ok lq=object") > 0);
	KT_ASSERT(find_text(brmeta, n, "acc=") > 0);
	KT_ASSERT(find_text(brmeta, n, "share=ok") > 0);
	/* what was shared: in the tray */
	buf[0] = '\0';
	if ( tr_ref_rec(TR_HAND, 0, &inf) >= E_OK && tr_rea_rec(TR_HAND, 0, buf, sizeof(buf) - 1, &asz) >= E_OK ) {
		buf[asz] = '\0';
	}
	KT_ASSERT(find_text(buf, (INT)asz, "shared-text") > 0);
	(void)tr_clr_tra();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Web Serial (BROWSER_BLINK=1): a press of "/ser"'s button asks for a
 * port; the panel's first (the console's port, "sera") is chosen with
 * Enter, and the page opens it, writes "webserial-hello" (seen in the
 * log), reads for a while, lists its ports and closes it.
 */
LOCAL void serial_check( CONST TS_UUID *page )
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
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 了解: the first port */
	tk_dly_tsk(4000);
}

EXPORT void test_blink_serial( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18130/ser", &page) ) return;
	if ( !srv_start(HTTP_PORT + 50) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=10000\n", NULL, serial_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "has=true chosen open wrote read=") > 0);
	KT_ASSERT(find_text(brmeta, n, "ports=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "closed") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebRTC (BROWSER_BLINK=1): "/rtc" joins two RTCPeerConnections of its
 * own over the machine's network (their host candidates behind mDNS
 * names), opens a data channel and sends a message each way, and sends
 * a canvas's video track that the other decodes.
 */
EXPORT void test_blink_rtc( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18132/rtc", &page) ) return;
	if ( !srv_start(HTTP_PORT + 52) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=sdp=ok dc=open msg=hello back=pong:hello track=video\n"
				 "quitwhen=frames=some\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "sdp=ok dc=open msg=hello back=pong:hello track=video") > 0);
	KT_ASSERT(find_text(brmeta, n, "ice=connected") > 0 || find_text(brmeta, n, "ice=completed") > 0);
	KT_ASSERT(find_text(brmeta, n, "frames=some") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * What a video meeting's page uses of WebRTC (BROWSER_BLINK=1): "/meet"
 * sends a canvas with each codec and a sound between two connections of
 * its own; a click on its button shares the screen, given on the panel
 * with Enter. The rates and sizes are printed for the record: on QEMU
 * the machine is far slower than the board.
 */
/*
 * The panel of what to share, worked with the pointer as a person would:
 * the row (0 as it comes up, another clicked), the sound's switch, and its
 * button. A panel has no name band to be found by: it stands in the middle
 * of the page's window, and the page has had time to ask for it.
 */
#define SHARE_PN_W	460
#define SHARE_PN_H	372

/* Whether a panel of the share's size is up */
LOCAL BOOL share_panel_up( void *arg )
{
	T_DPRECT	r;
	INT		pid;

	(void)arg;
	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		if ( r.right - r.left < SHARE_PN_W - 8 || r.right - r.left > SHARE_PN_W + 8 ) continue;
		if ( r.bottom - r.top < SHARE_PN_H - 8 || r.bottom - r.top > SHARE_PN_H + 8 ) continue;
		return TRUE;
	}
	return FALSE;
}

LOCAL BOOL share_panel_gone( void *arg )
{
	return (BOOL)!share_panel_up(arg);
}

LOCAL void share_answer( CONST T_OBWPOS *wp, INT row, BOOL sound, BOOL ok )
{
	INT	x, y, t;

	/* the panel up once the page has asked, and drawn */
	t = screen_wait(share_panel_up, NULL, SCREEN_WAIT);
	tm_printf((UB *)"  the panel of what to share looked for %d ms\n", ( t < 0 ) ? SCREEN_WAIT : t);
	tk_dly_tsk(300);
	panel_corner(wp, SHARE_PN_W, SHARE_PN_H, &x, &y);
	if ( row > 0 ) share_press(x + 100, y + 64 + 28 * row);
	if ( sound ) share_press(x + 30, y + 316);
	/*
	 * the button pressed until the panel goes: a loaded machine may put the
	 * panel up before its parts take a press
	 */
	for ( t = 0; t < SCREEN_WAIT; t += 5000 ) {
		share_press(x + ( ok ? 404 : 308 ), y + 349);
		if ( screen_wait(share_panel_gone, NULL, 5000) >= 0 ) break;
		tm_printf((UB *)"  the panel of what to share is still up: its button pressed again\n");
	}
}

LOCAL void meet_check( CONST TS_UUID *page )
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
	tk_dly_tsk(2000);
	x = wp.wleft + 100;
	y = wp.wtop + BAR_H + 250;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	share_answer(&wp, 0, FALSE, TRUE);	/* the whole screen, as it comes up */
}

EXPORT void test_blink_meet( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18180/meet", &page) ) return;
	if ( !srv_start(HTTP_PORT + 100) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		/* the calls of each codec take some 7 s; " end" after the last, the share's answer apart */
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen= end\nquitwhen=share=monitor,\nquit=300000\n", NULL,
					 meet_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	tm_printf((UB*)"  %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "caps=VP8,VP9,H264,AV1") > 0);
	KT_ASSERT(find_text(brmeta, n, "opus=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "camperm=prompt") > 0);
	KT_ASSERT(find_text(brmeta, n, "coi=false") > 0);
	KT_ASSERT(find_text(brmeta, n, "VP8=video/VP8") > 0);
	KT_ASSERT(find_text(brmeta, n, "VP9=video/VP9") > 0);
	KT_ASSERT(find_text(brmeta, n, "H264=video/H264") > 0);
	KT_ASSERT(find_text(brmeta, n, "AV1=video/AV1") > 0);
	KT_ASSERT(find_text(brmeta, n, "rtcaudio=some") > 0);
	KT_ASSERT(find_text(brmeta, n, "share=monitor,") > 0);
	KT_ASSERT(find_text(brmeta, n, ",audio0") > 0);
	KT_ASSERT(find_text(brmeta, n, " end") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Sharing a window and sound (BROWSER_BLINK=1, design 14.4.18). A window
 * of this task's, painted red, lies behind the browser's when it is shared:
 * red is its own pixels and not the screen's, which there show the page's
 * green. Closing it ends the page's track. The browser's own window is
 * shared with the sound its process plays, through the sound device's
 * monitor.
 */
LOCAL void share_click( INT x, INT y )
{
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
}

LOCAL void share_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	T_DPRECT	o, r;
	T_WMWIN		w;
	SZ		asz = 0;
	ID		k;
	INT		x, y, wid, gid;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(2000);
	x = wp.wleft + 100;
	y = wp.wtop + BAR_H + 50;

	/* refused */
	share_click(x, y);
	share_answer(&wp, 0, FALSE, FALSE);
	tk_dly_tsk(1500);

	/* a window, under the browser's once the click has brought that to the front */
	o.left = wp.wleft + 40;
	o.top = wp.wtop + BAR_H + 130;
	o.right = o.left + 301;
	o.bottom = o.top + 201;
	wid = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE, "ktshare");
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	gid = wm_gid(wid);
	KT_ASSERT_ER(wm_ref(wid, &w), E_OK);
	r.left = 0;
	r.top = 0;
	r.right = w.work.right - w.work.left;
	r.bottom = w.work.bottom - w.work.top;
	KT_ASSERT_ER(dp_fill_rect(gid, &r, 0x00E02020), E_OK);
	(void)wm_show(wid, TRUE);
	(void)wm_update();
	tk_dly_tsk(500);
	share_click(x, y);
	share_answer(&wp, 1, FALSE, TRUE);
	tk_dly_tsk(5000);
	(void)wm_close(wid);
	tk_dly_tsk(3000);

	/* the browser's own window, nearest the viewer, with its sound */
	share_click(x, y);
	share_answer(&wp, 1, TRUE, TRUE);
}

EXPORT void test_blink_share( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18180/share", &page) ) return;
	if ( !srv_start(HTTP_PORT + 100) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=60000\n", NULL, share_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	tm_printf((UB *)"  %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "cancel=NotAllowedError") > 0);
	KT_ASSERT(find_text(brmeta, n, "win=window,") > 0);
	KT_ASSERT(find_text(brmeta, n, "winlabel=ktshare") > 0);
	KT_ASSERT(find_text(brmeta, n, "winred=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "ended=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "self=browser,") > 0);
	KT_ASSERT(find_text(brmeta, n, ",audio1") > 0);
	KT_ASSERT(find_text(brmeta, n, "level=some") > 0);
	KT_ASSERT(find_text(brmeta, n, " end") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Sharing one of the screens (BROWSER_BLINK=1, design 14.4.8): an output
 * of memory ("Test-2", 640x480 or 800x600) is put beside the main one,
 * right of it in one run and left of it in the other (the main screen is
 * then away from the view's corner), and a window filled red is opened on
 * it. The browser's window, its place kept from the corner of the main
 * screen, opens on the main screen in both. The panel has a row for each
 * screen, the main one first; the second screen's share is its rectangle
 * (its size, red in the middle), the main screen's is the main screen
 * (not red). While the second screen is shared it is changed by the
 * outputs' layer as the screen settings change it (ts_disp_commit): in
 * the first run to 800x600, whose pictures, the track's settings and the
 * video's size follow, then left of the main one, its window made blue;
 * in the second above the main one, blue. Turning it off ends the page's
 * track.
 */
#define SH2_W		640
#define SH2_H		480
#define SH2_W2		800
#define SH2_H2		600

LOCAL INT	sh2_side;		/* where it is put first: DISP_SIDE_RIGHT or DISP_SIDE_LEFT */
LOCAL UW	*sh2_mem;		/* kept: the output stays listed, off, after the test */
LOCAL T_DISPHW	sh2_hw;

LOCAL INT sh2_modes( void *ctx, T_DISPMODE *m, INT max )
{
	INT	k;

	(void)ctx;
	if ( max < 2 ) return 0;
	knl_memset(m, 0, 2 * sizeof(*m));
	for ( k = 0; k < 2; k++ ) {
		m[k].hdisp = m[k].hss = m[k].hse = m[k].htotal = (UH)( k == 0 ? SH2_W : SH2_W2 );
		m[k].vdisp = m[k].vss = m[k].vse = m[k].vtotal = (UH)( k == 0 ? SH2_H : SH2_H2 );
		m[k].clock_khz = (UW)m[k].hdisp * m[k].vdisp * 60 / 1000;
		m[k].vrefresh = 60;
		m[k].flags = DISP_MODE_DRIVER | ( k == 0 ? DISP_MODE_PREFERRED : 0 );
	}
	return 2;
}

/* Either mode, on the one memory made for the larger */
LOCAL ER sh2_commit( void *ctx, CONST T_DISPMODE *m, T_DISPHW *hw )
{
	(void)ctx;
	if ( m == NULL ) return E_OK;
	*hw = sh2_hw;
	hw->width = m->hdisp;
	hw->height = m->vdisp;
	hw->pitch = (UW)m->hdisp * 4;
	return E_OK;
}

LOCAL CONST T_DISPOUTHW	sh2_ops = {
	DISP_CON_USB, "Test-2", NULL, NULL, sh2_modes, NULL, sh2_commit,
	NULL, NULL, NULL, NULL, NULL, NULL, NULL
};

/* The output's number on the outputs' list, -1 before it was first put on */
LOCAL INT sh2_index( void )
{
	T_DISPOUTINFO	oi;
	INT		k;

	for ( k = 0; ts_disp_output(k, &oi) >= E_OK; k++ ) {
		if ( knl_strcmp(oi.name, sh2_ops.name) == 0 ) return k;
	}
	return -1;
}

/* The output on at w x h on that side of the main screen, or off */
LOCAL BOOL sh2_set( BOOL on, INT side, UINT w, UINT h )
{
	T_DISPSTATE	st;
	INT		k = sh2_index();
	ER		er;

	if ( k < 0 ) {
		UBINT	pages = ( (UBINT)SH2_W2 * SH2_H2 * 4 + 4095 ) / 4096;

		if ( !on ) return TRUE;
		if ( sh2_mem == NULL ) {
			sh2_mem = (UW *)knl_vmap(pages, 0);
			if ( sh2_mem == NULL ) return FALSE;
			knl_memset(sh2_mem, 0, (SZ)( pages * 4096 ));
		}
		knl_memset(&sh2_hw, 0, sizeof(sh2_hw));
		sh2_hw.width = w;
		sh2_hw.height = h;
		sh2_hw.bpp = 32;
		sh2_hw.pitch = w * 4;
		sh2_hw.format = DISP_FMT_XRGB8888;
		sh2_hw.alpha = DISP_ALPHA_ANY;
		sh2_hw.fb_va = (UBINT)sh2_mem;
		sh2_hw.via = "memory (test)";
		sh2_hw.pages = 1;
		sh2_hw.out = &sh2_ops;
		return knl_disp_out_attach(&sh2_hw, side, 0) > 0;
	}
	if ( ts_disp_state(&st) < E_OK ) return FALSE;
	if ( k >= st.n ) {
		ts_disp_state_free(&st);
		return FALSE;
	}
	st.out[k].on = on;
	if ( on ) {
		st.out[k].w = (UH)w;
		st.out[k].h = (UH)h;
		st.out[k].side = side;
		st.out[k].offset = 0;
	}
	er = ts_disp_commit(&st);
	ts_disp_state_free(&st);
	tm_printf((UB *)"  the second screen %s, %d x %d, side %d: %d\n", on ? "on" : "off", (INT)w, (INT)h, side, (INT)er);
	return er >= E_OK;
}

/* The window on the second screen, as it stands now, filled with that colour */
LOCAL void sh2_paint( INT wid, UW colour )
{
	T_DPRECT	o, r;
	T_WMWIN		w;
	INT		sx, sy, sw, sh;

	if ( ts_disp_screen(1, &sx, &sy, &sw, &sh) < E_OK ) return;
	o.left = sx + 20;
	o.top = sy + 20;
	o.right = sx + sw - 20;
	o.bottom = sy + sh - 20;
	(void)wm_move(wid, &o);
	if ( wm_ref(wid, &w) < E_OK ) return;
	r.left = 0;
	r.top = 0;
	r.right = w.work.right - w.work.left;
	r.bottom = w.work.bottom - w.work.top;
	KT_ASSERT_ER(dp_fill_rect(wm_gid(wid), &r, colour), E_OK);
	(void)wm_raise(wid);
	(void)wm_update();
}

LOCAL void share2_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	T_DPRECT	o, mr;
	T_WMWIN		w;
	SZ		asz = 0;
	ID		k;
	INT		x, y, sx, sy, sw, sh, wid, bw;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	if ( ts_disp_screen(1, &sx, &sy, &sw, &sh) < E_OK ) return;
	/* the browser's window on the main screen, wherever the main screen stands in the view */
	bw = wm_obj_wid(&win);
	wm_screen_main_rect(&mr);
	KT_ASSERT(bw > 0);
	if ( bw > 0 && wm_ref(bw, &w) >= E_OK ) {
		tm_printf((UB *)"  the browser's window at %d,%d; the main screen at %d,%d, the second at %d,%d\n",
			  w.outer.left, w.outer.top, mr.left, mr.top, sx, sy);
		KT_ASSERT(w.outer.left >= mr.left && w.outer.left < mr.right);
		KT_ASSERT(w.outer.top >= mr.top && w.outer.top < mr.bottom);
	}
	/* the second screen, filled red by a window of its own */
	o.left = sx + 20;
	o.top = sy + 20;
	o.right = sx + sw - 20;
	o.bottom = sy + sh - 20;
	wid = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE, "ktscreen2");
	KT_ASSERT(wid > 0);
	if ( wid <= 0 ) return;
	(void)wm_show(wid, TRUE);
	sh2_paint(wid, 0x00E02020);
	tk_dly_tsk(2000);
	x = wp.wleft + 100;
	y = wp.wtop + BAR_H + 50;
	if ( sh2_side == DISP_SIDE_LEFT ) {
		/* the main screen first: its share is stopped by the page */
		share_click(x, y);
		share_answer(&wp, 0, FALSE, TRUE);
		tk_dly_tsk(5000);
	}
	/* the second screen, changed while it is shared */
	share_click(x, y);
	share_answer(&wp, 1, FALSE, TRUE);
	tk_dly_tsk(5000);
	if ( sh2_side == DISP_SIDE_RIGHT ) {
		/* a larger mode, then left of the main screen */
		KT_ASSERT(sh2_set(TRUE, DISP_SIDE_RIGHT, SH2_W2, SH2_H2));
		sh2_paint(wid, 0x00E02020);
		tk_dly_tsk(5000);
		KT_ASSERT(sh2_set(TRUE, DISP_SIDE_LEFT, SH2_W2, SH2_H2));
		sh2_paint(wid, 0x002020E0);
		tk_dly_tsk(5000);
	} else {
		/* above the main screen */
		KT_ASSERT(sh2_set(TRUE, DISP_SIDE_ABOVE, SH2_W, SH2_H));
		sh2_paint(wid, 0x002020E0);
		tk_dly_tsk(5000);
	}
	/* turned off while it is shared */
	KT_ASSERT(sh2_set(FALSE, 0, 0, 0));
	tk_dly_tsk(4000);
	(void)wm_close(wid);
}

EXPORT void test_blink_share2( void )
{
	static CONST INT	sides[2] = { DISP_SIDE_RIGHT, DISP_SIDE_LEFT };
	T_FSTAT		st;
	T_DISPSPEC	s;
	TS_UUID		page;
	INT		n, run, rc;
	char		want[48];

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( ts_disp_screens() != 1 ) KT_SKIP("more than one screen already");
	if ( !make_page("http://127.0.0.1:18332/share2", &page) ) return;
	if ( !srv_start(HTTP_PORT + 252) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	for ( run = 0; run < 2; run++ ) {
		sh2_side = sides[run];
		if ( !sh2_set(TRUE, sh2_side, SH2_W, SH2_H) ) {
			KT_ASSERT(FALSE);
			break;
		}
		KT_ASSERT_EQ(ts_disp_screens(), 2);
		rc = -2;
		if ( desk_up() ) {
			rc = run_browser(&page, "ready=" BRREADY "\nquit=60000\n", NULL, share2_check);
			desk_down();
		}
		(void)sh2_set(FALSE, 0, 0, 0);
		KT_ASSERT_EQ(ts_disp_screens(), 1);
		n = read_title();
		tm_printf((UB *)"  the second screen %s: %s\n", run == 0 ? "right" : "left", brmeta);
		tm_sprintf((UB *)want, (UB *)"scr=monitor,%dx%d", SH2_W, SH2_H);
		KT_ASSERT(find_text(brmeta, n, want) > 0);
		KT_ASSERT(find_text(brmeta, n, "scrlabel=画面_2（Test-2") > 0);
		KT_ASSERT(find_text(brmeta, n, "scrred=true") > 0);
		KT_ASSERT(find_text(brmeta, n, "ended=true") > 0);
		/* each size the pictures came at: its pictures', the track's settings', the video's, and the colours */
		if ( sh2_side == DISP_SIDE_RIGHT ) {
			KT_ASSERT(find_text(brmeta, n, "640x480/640x480/640x480/r") > 0);
			KT_ASSERT(find_text(brmeta, n, "800x600/800x600/800x600/rb") > 0);
		} else {
			KT_ASSERT(find_text(brmeta, n, "640x480/640x480/640x480/rb") > 0);
		}
		if ( sh2_side == DISP_SIDE_LEFT && ts_disp_ref(&s) >= E_OK ) {
			tm_sprintf((UB *)want, (UB *)"m1=monitor,%dx%d", (INT)( s.main_w & ~1 ), (INT)( s.main_h & ~1 ));
			KT_ASSERT(find_text(brmeta, n, want) > 0);
			KT_ASSERT(find_text(brmeta, n, "m1label=画面_1") > 0);
			KT_ASSERT(find_text(brmeta, n, "m1red=false") > 0);
		}
		KT_ASSERT(find_text(brmeta, n, " end") > 0);
		KT_ASSERT_EQ(rc, 0);
	}
	srv_end();
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

LOCAL BOOL snd_records( void )
{
	TS_UUID		list[8];
	SDPcmInfo	info;
	INT		cnt = 0;
	SZ		asz = 0;
	ID		k;
	ER		er;

	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, list, 8, &cnt) < E_OK || cnt < 1 ) return FALSE;
	k = ob_opn_obj(&list[cnt > 1 ? 1 : 0], OB_OP_R);
	if ( k <= 0 ) return FALSE;
	knl_memset(&info, 0, sizeof(info));
	er = ob_rea_rec(k, OB_SND_INFO, 0, &info, sizeof(info), &asz);
	ob_cls_obj(k);
	return (BOOL)( er >= E_OK && ( info.spt[PCMST48K].srecord || info.spt[PCMST48K].mrecord ) );
}

#if defined(_QEMU_VIRT_) || defined(X64)
/*
 * A USB gamepad and a USB MIDI device, plugged into the USB controller in
 * software of the tests (device/usb/vhc.c). The gamepad is a Logitech
 * Dual Action in its DirectInput mode (a HID game pad: four 8-bit axes, a
 * hat switch and twelve buttons), which Chromium has a standard mapping
 * for; the MIDI device has one cable each way and sends back whatever it
 * is sent.
 */
LOCAL CONST UB pad_ddesc[18] = {
	18, 1, 0x00, 0x02, 0, 0, 0, 8, 0x6d, 0x04, 0x16, 0xc2, 0x00, 0x01, 1, 2, 0, 1
};
LOCAL CONST UB pad_report[] = {
	0x05, 0x01, 0x09, 0x05, 0xa1, 0x01,
	0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x04,
	0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x81, 0x02,
	0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x09, 0x39, 0x81, 0x42,
	0x05, 0x09, 0x19, 0x01, 0x29, 0x0c, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0c, 0x81, 0x02,
	0x75, 0x08, 0x95, 0x02, 0x81, 0x01,
	0xc0
};
LOCAL CONST UB pad_cfg[34] = {
	9, 2, 34, 0, 1, 1, 0, 0x80, 50,
	9, 4, 0, 0, 1, 3, 0, 0, 0,
	9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(pad_report), 0,
	7, 5, 0x81, 3, 8, 0, 10
};
LOCAL CONST T_VHCDEV pad_dev = {
	pad_ddesc, pad_cfg, sizeof(pad_cfg), { "Logitech", "Logitech Dual Action", NULL, NULL },
	{ pad_report, NULL, NULL, NULL }, { sizeof(pad_report), 0, 0, 0 }, NULL, NULL
};

/* A report of the gamepad: the stick's X, the hat (8: in the middle), and buttons 1 to 12 */
LOCAL void pad_send( UB x, UB hat, UW buttons )
{
	UB	r[8];

	r[0] = x;
	r[1] = 128;
	r[2] = 128;
	r[3] = 128;
	r[4] = (UB)( ( hat & 0x0f ) | ( ( buttons & 0x0f ) << 4 ) );
	r[5] = (UB)( buttons >> 4 );
	r[6] = 0;
	r[7] = 0;
	(void)knl_vhc_in(0, 0x81, r, 8);
}

LOCAL void pad_check( CONST TS_UUID *page )
{
	(void)page;
	tk_dly_tsk(3000);
	pad_send(128, 8, 0);		/* there, but no one has touched it: not shown */
	tk_dly_tsk(1500);
	pad_send(255, 0, 0x002);	/* button 2 (A of the standard layout), the stick right, the pad up */
	tk_dly_tsk(1500);
	pad_send(255, 0, 0x000);	/* the button let go */
	tk_dly_tsk(1500);
}

/*
 * The gamepad (BROWSER_BLINK=1): "/pad" (see page_pad). It is not shown
 * before a button is pressed; then it is there with the standard mapping,
 * its press and release, the stick and the pad come through, and the
 * page is told it connected.
 */
EXPORT void test_blink_pad( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	knl_hid_leave((CONST UB *)"Logitech Dual Action");
	KT_ASSERT_ER(knl_vhc_plug(0, &pad_dev), E_OK);
	tk_dly_tsk(1500);
	knl_hid_leave(NULL);
	if ( !make_page("http://127.0.0.1:18160/pad", &page) ) return;
	if ( !srv_start(HTTP_PORT + 80) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=11000\n", NULL, pad_check), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "n=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "id=[Logitech Dual Action (STANDARD GAMEPAD Vendor: 046d Product: c216)]") > 0);
	KT_ASSERT(find_text(brmeta, n, "map=standard") > 0);
	KT_ASSERT(find_text(brmeta, n, "nb=16") > 0);
	KT_ASSERT(find_text(brmeta, n, "na=4") > 0);
	KT_ASSERT(find_text(brmeta, n, "b0=released") > 0);
	KT_ASSERT(find_text(brmeta, n, "ax0=right") > 0);
	KT_ASSERT(find_text(brmeta, n, "up=pressed") > 0);
	KT_ASSERT(find_text(brmeta, n, "ev=1") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	(void)knl_vhc_unplug(0);
	tk_dly_tsk(1000);
}

LOCAL CONST UB midi_ddesc[18] = {
	18, 1, 0x00, 0x02, 0, 0, 0, 8, 0x34, 0x12, 0x78, 0x56, 0x00, 0x01, 1, 2, 0, 1
};
LOCAL CONST UB midi_cfg[101] = {
	9, 2, 101, 0, 2, 1, 0, 0x80, 50,
	9, 4, 0, 0, 0, 1, 1, 0, 0,				/* audio control */
	9, 0x24, 1, 0x00, 0x01, 9, 0, 1, 1,
	9, 4, 1, 0, 2, 1, 3, 0, 0,				/* MIDI streaming */
	7, 0x24, 1, 0x00, 0x01, 65, 0,
	6, 0x24, 2, 1, 1, 0,					/* embedded IN jack 1 */
	6, 0x24, 2, 2, 2, 0,					/* external IN jack 2 */
	9, 0x24, 3, 1, 3, 1, 2, 1, 0,				/* embedded OUT jack 3, from 2 */
	9, 0x24, 3, 2, 4, 1, 1, 1, 0,				/* external OUT jack 4, from 1 */
	9, 5, 0x01, 2, 64, 0, 0, 0, 0,
	5, 0x25, 1, 1, 1,
	9, 5, 0x81, 2, 64, 0, 0, 0, 0,
	5, 0x25, 1, 1, 3
};

/* What is sent to the MIDI device comes back, as it is */
LOCAL void midi_out( UB ep, CONST UB *data, INT len )
{
	INT	at, n;

	(void)ep;
	for ( at = 0; at < len; at += n ) {
		n = ( len - at > 64 ) ? 64 : len - at;
		(void)knl_vhc_in(1, 0x81, data + at, n);
	}
}

LOCAL CONST T_VHCDEV midi_dev = {
	midi_ddesc, midi_cfg, sizeof(midi_cfg), { "TessronOS", "Loopback MIDI", NULL, NULL },
	{ NULL, NULL, NULL, NULL }, { 0, 0, 0, 0 }, midi_out, NULL
};

LOCAL void midi_check( CONST TS_UUID *page )
{
	INT	i;

	(void)page;
	for ( i = 0; i < 2; i++ ) {
		tk_dly_tsk(2500);
		type_key(0x28, 0);		/* the permissions' panels */
	}
	tk_dly_tsk(3000);
}

/*
 * Web MIDI (BROWSER_BLINK=1): "/midi" (see page_midi), with system
 * exclusive messages allowed on the panel: the device's input and output,
 * named after it, and a note and a system exclusive message sent out and
 * come back in.
 */
EXPORT void test_blink_midi( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	KT_ASSERT_ER(knl_vhc_plug(1, &midi_dev), E_OK);
	tk_dly_tsk(1500);
	if ( !make_page("http://127.0.0.1:18161/midi", &page) ) return;
	if ( !srv_start(HTTP_PORT + 81) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=12000\n", NULL, midi_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "in=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "out=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "name=[Loopback MIDI/Loopback MIDI]") > 0);
	KT_ASSERT(find_text(brmeta, n, "got=144,60,100|240,125,1,2,3,4,5,247") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	(void)knl_vhc_unplug(1);
	tk_dly_tsk(1000);
}
#else
EXPORT void test_blink_pad( void )
{
	KT_SKIP("the USB controller in software is on QEMU only");
}

EXPORT void test_blink_midi( void )
{
	KT_SKIP("the USB controller in software is on QEMU only");
}
#endif

/*
 * Cameras and microphones (BROWSER_BLINK=1): "/cap" lists the devices,
 * asks getUserMedia for a microphone and a camera, starts a recognition
 * and records a canvas with MediaRecorder. On a machine without a
 * microphone no device is listed and the recognition ends in its error
 * at once (no panel asked); with one (an HDA codec that records), the
 * microphone is listed and the recognition asks its panel, which nobody
 * answers here (test_blink_speech answers it). There is no camera either
 * way, so getUserMedia ends in NotFoundError. The voices are the
 * browser's (test_blink_speech).
 */
EXPORT void test_blink_capture( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;
	BOOL	mic;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18129/cap", &page) ) return;
	if ( !srv_start(HTTP_PORT + 49) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	mic = snd_records();
	tm_printf((UB*)"  the machine %s\n", mic ? "has a microphone" : "has no microphone");
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=devs=\nquitwhen=gum=NotFoundError\n"
				 "quitwhen=mr=data,video/webm\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, mic ? "devs=1" : "devs=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "gum=NotFoundError") > 0);
	if ( mic ) {
		KT_ASSERT(find_text(brmeta, n, "rec=audio-capture") < 0);
	} else {
		KT_ASSERT(find_text(brmeta, n, "rec=audio-capture") > 0);
	}
	KT_ASSERT(find_text(brmeta, n, "mr=data,video/webm") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

#else
EXPORT void test_blink_mic( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_wam( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cam( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_cam_mjpeg( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_webusb( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_webhid( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_webusb_iso( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_devices( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_capture( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_serial( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_rtc( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_meet( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_share( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_share2( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_pad( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_midi( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
