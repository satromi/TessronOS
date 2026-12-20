/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_rt.js
 *	TACL: what a script finds around it (docs/design/11-desktop.md
 *	11.35.2) -- the objects $v(n) gives, the btron: modules, the errors,
 *	the timers, the console, the AbortSignal of the run, and tacl.
 *
 *	Run once as the context is made, with the program's own calls in
 *	globalThis.__h (tacl_v8.cc), which it takes away. Everything that
 *	waits is a Promise; what it waits for is told by the program's loop
 *	through __taclEvent and __taclTimer, and __taclAbort ends every wait
 *	with AbortError. __taclBusy says how many waits there are, for the
 *	loop to know when the run is over.
 */

'use strict';
(function (h) {
const G = globalThis;
delete G.__h;

const E = (n) => h.er(n);
const E_ABORT = E('E_ABORT'), E_TMOUT = E('E_TMOUT'), E_NOEXS = E('E_NOEXS'), E_PAR = E('E_PAR'),
      E_OACV = E('E_OACV'), E_NOSPT = E('E_NOSPT'), E_OBJ = E('E_OBJ');

/* ------------------------------------------------------------ errors */

class TaclError extends Error {
	constructor(message, code) {
		super(message);
		this.name = new.target.name;
		this.code = code === undefined ? 0 : code;
	}
}
class TimeoutError extends TaclError {}
class StaleError extends TaclError {}
class BusyError extends TaclError {}
class DeniedError extends TaclError {}
class LimitError extends TaclError {}
class GoneError extends TaclError {}
class AbortError extends TaclError {}
const CLASSES = [TaclError, TimeoutError, StaleError, BusyError, DeniedError, LimitError, GoneError, AbortError];
const errors = { TaclError, TimeoutError, StaleError, BusyError, DeniedError, LimitError, GoneError, AbortError };
for (const k in errors) G[k] = errors[k];
G.__taclError = (cls, code, name, what) => new CLASSES[cls] (`${what}: ${name}`, code);

/* ------------------------------------------------------------ text */

/*
 * The encodings TextDecoder reads: the WHATWG Encoding Standard's labels
 * of utf-8, shift_jis and euc-jp, and x-tron for TRON code (16 bits a
 * character, little endian as BTRON keeps it; x-tron-be big endian).
 * The numbers are tacl_text.c's (TH_ENC_*).
 */
const ENC_NUM = { 'utf-8': 1, shift_jis: 2, 'euc-jp': 3, 'x-tron': 4, 'x-tron-be': 5 };
const ENC_LABELS = {
	'utf-8': ['unicode-1-1-utf-8', 'unicode11utf8', 'unicode20utf8', 'utf-8', 'utf8', 'x-unicode20utf8'],
	shift_jis: ['csshiftjis', 'ms932', 'ms_kanji', 'shift-jis', 'shift_jis', 'sjis', 'windows-31j', 'x-sjis'],
	'euc-jp': ['cseucpkdfmtjapanese', 'euc-jp', 'x-euc-jp'],
	'x-tron': ['tron', 'x-tron', 'tron-le'],
	'x-tron-be': ['tron-be', 'x-tron-be'],
};
const ENC_OF = new Map();
for (const e in ENC_LABELS) for (const l of ENC_LABELS[e]) ENC_OF.set(l, e);
function encodingOf(label) {
	const e = ENC_OF.get(String(label).trim().toLowerCase());
	if (e === undefined) throw new RangeError(`符号化の名前「${label}」は使えません`);
	return e;
}
function u8of(b) {
	if (b === undefined || b === null) return new Uint8Array(0);
	if (b instanceof ArrayBuffer) return new Uint8Array(b);
	if (ArrayBuffer.isView(b)) return new Uint8Array(b.buffer, b.byteOffset, b.byteLength);
	throw new TypeError('decode: ArrayBuffer か型付き配列を渡してください');
}

/* UTF-8 alone, as the standard has it */
class TextEncoder {
	get encoding() { return 'utf-8'; }
	encode(s) { return new Uint8Array(h.bytes(String(s === undefined ? '' : s))); }
	encodeInto(s, dest) {
		let n = 0, read = 0;
		for (const ch of String(s === undefined ? '' : s)) {
			const b = new Uint8Array(h.bytes(ch));
			if (n + b.length > dest.length) break;
			dest.set(b, n);
			n += b.length;
			read += ch.length;
		}
		return { read, written: n };
	}
}
class TextDecoder {
	constructor(label = 'utf-8', opts = {}) {
		this._e = encodingOf(label);
		this._fatal = !!(opts && opts.fatal);
		this._ignoreBOM = !!(opts && opts.ignoreBOM);
		this._reset();
	}
	_reset() { this._rest = null; this._start = true; this._state = 0; }
	get encoding() { return this._e; }
	get fatal() { return this._fatal; }
	get ignoreBOM() { return this._ignoreBOM; }
	decode(input, opts = {}) {
		let b = u8of(input);
		const stream = !!(opts && opts.stream);
		if (this._rest !== null) {
			const c = new Uint8Array(this._rest.length + b.length);
			c.set(this._rest, 0);
			c.set(b, this._rest.length);
			b = c;
			this._rest = null;
		}
		const r = h.textDecode(ENC_NUM[this._e], b, this._fatal, stream, this._state);
		if (r === null) {
			this._reset();
			throw new TypeError(`${this._e} として読めないバイト列です`);
		}
		let [s, used, state] = r;
		this._state = state;
		if (used < b.length) this._rest = b.slice(used);
		/* a byte order mark at the start of a stream of UTF-8 is not the text's */
		if (this._start && s.length > 0) {
			if (this._e === 'utf-8' && !this._ignoreBOM && s.charCodeAt(0) === 0xFEFF) s = s.slice(1);
			this._start = false;
		}
		if (!stream) this._reset();
		return s;
	}
}
G.TextEncoder = TextEncoder;
G.TextDecoder = TextDecoder;
const utf8 = (b) => h.utf8(b);

/*
 * btron:text: text written in the encodings TextEncoder does not write
 * (the standard's writes UTF-8 alone). A character the encoding has no
 * place for becomes 〓, as the system writes one, or with { fatal: true }
 * a TypeError.
 */
const text = {
	encode(s, label = 'utf-8', opts = {}) {
		const e = encodingOf(label);
		const r = h.textEncode(ENC_NUM[e], String(s === undefined ? '' : s), !!(opts && opts.fatal));
		if (r === null) throw new TypeError(`${e} で書けない文字があります`);
		return new Uint8Array(r);
	},
	decode(b, label = 'utf-8', opts = {}) { return new TextDecoder(label, opts).decode(b); },
	TextEncoder, TextDecoder,
};

/* ------------------------------------------------------------ the AbortSignal */

class AbortSignal {
	constructor() { this.aborted = false; this.reason = undefined; this.onabort = null; this._l = []; }
	addEventListener(type, f) { if (type === 'abort' && typeof f === 'function') this._l.push(f); }
	removeEventListener(type, f) { if (type === 'abort') this._l = this._l.filter((g) => g !== f); }
	throwIfAborted() { if (this.aborted) throw this.reason; }
	_fire(reason) {
		if (this.aborted) return;
		this.aborted = true;
		this.reason = reason;
		const ev = { type: 'abort', target: this };
		for (const f of this._l.slice()) { try { f(ev); } catch (e) { say(`abort: ${e}`); } }
		if (typeof this.onabort === 'function') { try { this.onabort(ev); } catch (e) { say(`abort: ${e}`); } }
	}
	static timeout(ms) { const c = new AbortController(); setTimeout(() => c.abort(new TimeoutError('時間切れです', E_TMOUT)), ms); return c.signal; }
}
class AbortController {
	constructor() { this.signal = new AbortSignal(); }
	abort(reason) { this.signal._fire(reason === undefined ? new AbortError('中止しました', E_ABORT) : reason); }
}
G.AbortSignal = AbortSignal;
G.AbortController = AbortController;
const run = new AbortController();

/* ------------------------------------------------------------ the console */

function show(v) {
	if (typeof v === 'string') return v;
	if (v instanceof Error) return `${v.name}: ${v.message}`;
	if (v instanceof Obj) return v.toString();
	try { const j = JSON.stringify(v); return j === undefined ? String(v) : j; } catch (e) { return String(v); }
}
function say(s) { h.say(s); }
G.console = {
	log: (...a) => say(a.map(show).join(' ')),
	info: (...a) => say(a.map(show).join(' ')),
	warn: (...a) => say(a.map(show).join(' ')),
	error: (...a) => say(a.map(show).join(' ')),
	debug: (...a) => h.out(a.map(show).join(' ')),
};

/* ------------------------------------------------------------ timers and waits */

let nextId = 1;
const timers = new Map();		/* id -> { f, every } */
const handlers = new Map();		/* tag -> what is told of it */
const waits = new Map();		/* tag -> { fail } */

function timerAfter(ms, f, every) {
	const id = nextId++;
	timers.set(id, { f, every: every ? Math.max(1, ms | 0) : 0 });
	h.timer(Math.max(0, ms | 0), id);
	return id;
}
function timerStop(id) {
	if (timers.delete(id)) h.untimer(id);
}
G.setTimeout = (f, ms, ...a) => timerAfter(ms, () => f(...a), false);
G.setInterval = (f, ms, ...a) => timerAfter(ms, () => f(...a), true);
G.clearTimeout = G.clearInterval = (id) => timerStop(id);
G.__taclTimer = (id) => {
	const t = timers.get(id);
	if (t === undefined) return;
	if (t.every) h.timer(t.every, id); else timers.delete(id);
	t.f();
};
G.__taclEvent = (kind, type, tag, event, code, x, y, serial, call, uuid) => {
	const f = handlers.get(tag);
	if (f !== undefined) f({ kind, type, event, code, x, y, serial, call, uuid });
};
G.__taclBusy = () => waits.size + timers.size;
G.__taclAbort = () => {
	const why = new AbortError('中止しました', E_ABORT);
	run.signal._fire(why);
	for (const w of Array.from(waits.values())) w.fail(why);
	for (const id of Array.from(timers.keys())) timerStop(id);
};

/*
 * A wait: start(tag) asks for what is waited for, handle(e, ok, fail)
 * is given what is told of tag, stop(tag) lets it go. opts.timeout (ms)
 * ends it with TimeoutError, opts.signal with what it is aborted with;
 * the run's end with AbortError.
 */
function wait(opts, start, handle, stop) {
	opts = opts || {};
	return new Promise((resolve, reject) => {
		const tag = nextId++;
		const sig = opts.signal;
		let timer = 0, over = false;
		const rec = { timer: 0, live: true };
		const end = (f, v) => {
			if (over) return;
			over = true;
			rec.live = false;
			waits.delete(tag);
			handlers.delete(tag);
			if (timer) timerStop(timer);
			if (rec.timer) timerStop(rec.timer);
			if (sig) sig.removeEventListener('abort', onab);
			if (stop) { try { stop(tag, rec); } catch (e) { /* gone already */ } }
			f(v);
		};
		const ok = (v) => end(resolve, v), fail = (e) => end(reject, e);
		const onab = () => fail(sig.reason !== undefined ? sig.reason : new AbortError('中止しました', E_ABORT));
		if (run.signal.aborted) { reject(run.signal.reason); return; }
		if (sig && sig.aborted) { reject(sig.reason); return; }
		rec.fail = fail;
		waits.set(tag, rec);
		if (handle) handlers.set(tag, (e) => { try { handle(e, ok, fail); } catch (x) { fail(x); } });
		if (sig) sig.addEventListener('abort', onab);
		if (opts.timeout > 0) timer = timerAfter(opts.timeout, () => fail(new TimeoutError('時間切れです', E_TMOUT)), false);
		try { start(tag, ok, fail, rec); } catch (x) { fail(x); }
	});
}

/* An error of the system as the class it belongs to */
function errOf(er, what) { return G.__taclError(h.erClass(er), er, h.erName(er), what); }

/*
 * A job of a thread of the program's own (tacl_job.c): what waits long,
 * the network, the sound and the camera, the desktop's panels. It ends
 * with { num, json, bytes } or the error it gave; stopped (opts.signal,
 * the run's end), its thread is asked to stop and what it gives is
 * thrown away.
 */
const J_FETCH = 1, J_PLAY = 2, J_RECORD = 3, J_SHOOT = 4, J_NEWVER = 5, J_DUP = 6, J_PRINT = 7, J_NOTIFY = 8, J_SPEAK = 9;
/* p.begin(tag), when given, starts the job its own way (a native of its own) and gives its number */
function job(kind, p, opts) {
	let id = 0;
	return wait(opts, (tag) => {
		if (p.begin) { id = p.begin(tag); return; }
		id = h.jobStart(kind, tag, p.obj || null, p.box || null, p.text || '', p.url || '', p.head || '',
				p.data === undefined || p.data === null ? '' : p.data, p.rate | 0, p.channels | 0, p.ms | 0, p.tmo | 0);
	}, (e, ok, fail) => {
		if (e.kind !== 4) return;
		const [er, num, json, bytes] = h.jobTake(id);
		id = 0;
		if (er < 0) fail(errOf(er, json ? `${p.what}: ${json}` : p.what));
		else ok({ num, json, bytes });
	}, () => { if (id) { h.jobStop(id); id = 0; } });
}

/* Looked at again every ms until look() gives something not undefined */
function poll(opts, ms, look) {
	return wait(opts, (tag, ok, fail, rec) => {
		const again = () => {
			rec.timer = 0;
			if (!rec.live) return;
			const v = look();
			if (v !== undefined) ok(v); else rec.timer = timerAfter(ms, again, false);
		};
		again();
	}, null, null);
}

/* ------------------------------------------------------------ what the script may do */

let info = { mode: 0, needs: '' };
let needs = new Set();
let peeked = false;
function need(n, what) {
	if (!needs.has(n)) {
		throw new DeniedError(`${what}: 台本は「${n}」の許可を宣言していません(tessronos.tacl.needs)`, E_OACV);
	}
}
function peek(what) {
	if (peeked) return;
	h.peek();
	peeked = true;
}
const reading = (what) => need('read', what);
function operating(what) { need('operate', what); peek(what); }
/* An object other than the paper the script was given is written: the 実身 leave */
function writing(o, what) {
	const mine = [info.target, info.subject, info.script].filter(Boolean);
	if (mine.includes(o.uuid)) return;
	if (typeof info.shows === 'string' && info.shows === o.uuid) return;
	need('object', what);
}

/* ------------------------------------------------------------ bytes */

function bytesOf(data) {
	if (typeof data === 'string') return h.bytes(data);
	if (data instanceof ArrayBuffer || ArrayBuffer.isView(data)) return data;
	if (data === undefined || data === null) return h.bytes('');
	return h.bytes(JSON.stringify(data));
}
/* "KEY value" lines into an object, numbers as numbers */
function kv(text) {
	const o = {};
	for (const line of text.split('\n')) {
		const m = /^\s*(\S+)\s*(.*?)\s*$/.exec(line);
		if (!m) continue;
		const v = m[2];
		o[m[1]] = v !== '' && /^-?\d+(\.\d+)?$/.test(v) ? Number(v) : v;
	}
	return o;
}

/* ------------------------------------------------------------ objects */

const T_STORAGE = 1, T_DEVICE = 2, T_PROCESS = 3, T_CHANNEL = 4, T_WINDOW = 5;
const S_PANEL = 2, S_MENU = 3, S_PART = 4;
const S_PRCLIST = 1;
const S_CHAR = 2, S_CLOCK = 3, S_SOUND = 4, S_DEVLIST = 5, S_SYSTEM = 6, S_INPUT = 7, S_DISPLAY = 8,
      S_GPIO = 9, S_USB = 10, S_CAMERA = 11, S_POWER = 13;

function uuidOf(o, what) {
	if (o instanceof Obj) return o.uuid;
	if (typeof o === 'string') {
		const m = /^(tacl:obj:)?([0-9a-fA-F-]{36})$/.exec(o);
		if (m) return m[2].toLowerCase();
	}
	throw new TaclError(`${what}: 実身を仮身で指してください`, E_PAR);
}

/* The object, as its kind and subtype make it */
function wrap(u, win) {
	if (u === null || u === undefined) return null;
	const k = h.kind(u);
	if (!k) return new Obj(u);
	const [t, s] = k;
	switch (t) {
	case T_DEVICE: return deviceOf(u, s);
	case T_PROCESS: return s === S_PRCLIST ? new ProcList(u) : s === 0 ? new Proc(u) : new Obj(u);
	case T_CHANNEL: return new Channel(u);
	case T_WINDOW: return s === S_PART ? new Part(u, win || null) : new Win(u);
	default: return new Obj(u);
	}
}

/* The events of an object, one after another, as they come */
function eventsOf(o, names, filter) {
	const queue = [], takers = [];
	let tags = [], nids = [], over = false;
	const close = () => {
		if (over) return;
		over = true;
		for (const n of nids) h.unwatch(n);
		for (const t of tags) { handlers.delete(t); waits.delete(t); }
		for (const t of takers) t.ok({ value: undefined, done: true });
		takers.length = 0;
	};
	const open = () => {
		const tag = nextId++;
		tags.push(tag);
		handlers.set(tag, (e) => {
			const ev = { type: h.evname(e.event), code: e.code, x: e.x, y: e.y, serial: e.serial, object: wrap(e.uuid) };
			if (filter && !filter(ev)) return;
			const t = takers.shift();
			if (t) t.ok({ value: ev, done: false }); else queue.push(ev);
		});
		waits.set(tag, { fail: (e) => { for (const t of takers) t.fail(e); takers.length = 0; close(); } });
		for (const n of names) nids.push(h.watch(o.uuid, -1, n, tag));
	};
	return {
		[Symbol.asyncIterator]() { return this; },
		next() {
			if (!over && tags.length === 0) open();
			if (queue.length > 0) return Promise.resolve({ value: queue.shift(), done: false });
			if (over) return Promise.resolve({ value: undefined, done: true });
			return new Promise((ok, fail) => takers.push({ ok, fail }));
		},
		return() { close(); return Promise.resolve({ value: undefined, done: true }); },
	};
}

/* One event of an object */
function onceOf(o, names, opts, filter) {
	const nids = [];
	return wait(opts, (tag) => { for (const n of names) nids.push(h.watch(o.uuid, -1, n, tag)); },
		    (e, ok) => {
			    const ev = { type: h.evname(e.event), code: e.code, x: e.x, y: e.y, serial: e.serial };
			    if (!filter || filter(ev)) ok(ev);
		    },
		    () => { for (const n of nids) h.unwatch(n); });
}

class Obj {
	constructor(u) { this.uuid = u; }
	get name() { return h.name(this.uuid); }
	get exists() { return h.alive(this.uuid); }
	get records() { return h.recs(this.uuid); }
	/* 文章, 図形, or 実身, as its record 0 begins */
	get kind() {
		try {
			const head = utf8(h.read(this.uuid, 0, 512));
			if (/<document[\s>]/.test(head)) return '文章';
			if (/<figure[\s>]/.test(head)) return '図形';
		} catch (e) { /* no record 0 */ }
		return '実身';
	}
	attr(path) {
		const j = h.attr(this.uuid, path === undefined ? null : String(path));
		return j === null ? undefined : JSON.parse(j);
	}
	/* A record: a TAD's letters (record 0, or { as: 'text' }), else its bytes */
	read(rec = 0, opts = {}) {
		const b = h.read(this.uuid, rec | 0, opts.max | 0);
		const as = opts.as || (rec === 0 ? 'text' : 'bytes');
		if (as === 'text') return utf8(b);
		if (as === 'json') return JSON.parse(utf8(b));
		return new Uint8Array(b);
	}
	write(rec, data) {
		writing(this, '書込み');
		h.write(this.uuid, rec | 0, bytesOf(data));
	}
	links() { return h.links(this.uuid).map((u) => wrap(u)); }
	copy(name) {
		need('object', '複製');
		return wrap(h.copy(this.uuid, name === undefined ? this.name : String(name)));
	}
	delete() { writing(this, '削除'); h.del(this.uuid); }
	open(opts) { return desk.open(this, opts); }
	changed(opts) { return onceOf(this, ['change'], opts); }
	events(...names) { return eventsOf(this, names.length ? names : ['change', 'delete']); }
	equals(o) { return o instanceof Obj && o.uuid === this.uuid; }
	toString() { return `tacl:obj:${this.uuid}`; }
	toJSON() { return { uuid: this.uuid, name: this.name }; }
}

class Proc extends Obj {
	get pid() { return this.attr('tessronos.process.pid'); }
	get role() { return this.attr('tessronos.process.role') || ''; }
	get running() { return h.alive(this.uuid); }
	get state() { return this.running ? 'run' : 'ended'; }
	exited(opts) {
		if (!this.running) return Promise.resolve({ type: 'exit' });
		return onceOf(this, ['exit', 'delete'], opts);
	}
}

/*
 * proc, the list of the processes (8.5): processes, those whose end is
 * not told yet; table, a row for each as record 1 has it
 */
const PRC_COLS = ['pid', 'ppid', 'state', 'flags', 'incall', 'tasks', 'memory', 'cpuMs', 'uid', 'session', 'role', 'name'];
class ProcList extends Obj {
	get processes() { return this.links().filter((o) => o instanceof Proc); }
	get table() {
		return this.read(1, { as: 'text' }).split('\n').slice(1).filter((l) => l !== '').map((l) => {
			const c = l.split('\t'), row = {};
			PRC_COLS.forEach((k, i) => {
				const v = c[i] === undefined ? '' : c[i];
				row[k] = (k === 'state' || k === 'flags' || k === 'role' || k === 'name') ? v : Number(v);
			});
			return row;
		});
	}
}

class Channel extends Obj {
	send(data) { h.write(this.uuid, 0, bytesOf(data)); }
	/* The next message: its bytes, or with { as: 'text' } its letters */
	receive(opts = {}) {
		return poll(opts, 50, () => {
			const b = h.read(this.uuid, 0, 0);
			if (b.byteLength === 0) return undefined;
			return opts.as === 'text' ? utf8(b) : new Uint8Array(b);
		});
	}
}

/* ------------------------------------------------------------ devices */

/*
 * The leave of a device: declared (device), and for this device the
 * seal's (a device the 付箋's leave does not name is asked for)
 */
function deviceLeave(d, what) {
	need('device', what);
	const er = h.sealDevice(d.uuid);
	if (er === E_OACV) throw new DeniedError(`${what}: このデバイスは許可されていません`, E_OACV);
}

/*
 * A device is opened only by a script that declares device: the process
 * of one that does not is shut out of the devices (TS_SBX_DEV, 11.35.3),
 * its attributes too. Its name and its place in the lists need no leave.
 */
const deviceRead = (what) => need('device', what);

class Device extends Obj {
	read(rec = 1, max = 0) { deviceRead('デバイスを読む'); return new Uint8Array(h.read(this.uuid, rec | 0, max | 0)); }
	text(rec = 1) { deviceRead('デバイスを読む'); return utf8(h.read(this.uuid, rec | 0, 0)); }
	write(rec, data) {
		deviceLeave(this, 'デバイスへの書込み');
		h.write(this.uuid, rec | 0, bytesOf(data));
	}
	get attrs() { deviceRead('デバイスの属性'); return this.attr(); }
	changed(opts) { deviceRead('デバイスの変化を待つ'); return onceOf(this, ['change'], opts); }
	events() { deviceRead('デバイスの変化を待つ'); return eventsOf(this, ['attach', 'detach', 'change']); }
}

class Pin {
	constructor(dev, n) { this.dev = dev; this.n = n; }
	_line() {
		for (const l of this.dev.text(1).split('\n')) {
			const w = l.trim().split(/\s+/);
			if (Number(w[0]) === this.n) return w;
		}
		throw new GoneError(`ピン ${this.n} はありません`, E_NOEXS);
	}
	get mode() { return this._line()[1]; }
	set mode(v) { this.dev.write(1, `${this.n} ${v} - -\n`); }
	get value() { return Number(this._line()[2]); }
	set value(v) { this.dev.write(1, `${this.n} - ${v ? 1 : 0} -\n`); }
	get pull() { return this._line()[3]; }
	set pull(v) { this.dev.write(1, `${this.n} - - ${v}\n`); }
	get kernel() { return this._line()[4] === 'kernel'; }
	async changed(opts) {
		const ev = await onceOf(this.dev, ['change'], opts, (e) => e.code === this.n);
		return ev.x;
	}
}
class Gpio extends Device {
	pin(n) { return new Pin(this, n | 0); }
	get pins() { return this.text(1).split('\n').filter((l) => l.trim()).map((l) => new Pin(this, Number(l.trim().split(/\s+/)[0]))); }
}
class Power extends Device {
	get state() { return kv(this.text(1)); }
}
class Input extends Device {
	/* The events the input reports from now on; the windows are told them all the same */
	events() {
		deviceRead('入力を読む');
		const key = h.devOpen(this.uuid);
		const queue = [];
		let over = false, closed = false;
		const it = {
			[Symbol.asyncIterator]() { return this; },
			next: () => {
				if (queue.length > 0) return Promise.resolve({ value: queue.shift(), done: false });
				if (over) return Promise.resolve({ value: undefined, done: true });
				return poll({}, 30, () => {
					if (over) return { value: undefined, done: true };
					const b = h.devRead(key, 1);
					if (b === null) return undefined;
					for (const e of JSON.parse(h.hid(b))) queue.push(e);
					return queue.length > 0 ? { value: queue.shift(), done: false } : undefined;
				});
			},
			return: () => {
				over = true;
				if (!closed) { closed = true; h.devClose(key); }
				return Promise.resolve({ value: undefined, done: true });
			},
		};
		return it;
	}
}
class Display extends Device {
	get mode() { return kv(this.text(1)); }
	setMode(m) { this.write(1, String(m)); }
}
class Usb extends Device {
	get info() { return kv(this.text(1)); }
	get vid() { return this.info.VID; }
	get pid() { return this.info.PID; }
	get class() { return this.info.CLASS; }
	get product() { return this.info.PRODUCT; }
}
class Clock extends Device {
	get now() { return new Date(); }
}
class DeviceList extends Device {
	get devices() { return this.links(); }
}
class System extends Device {
	get info() { return kv(this.text(1)); }
}

/* Samples of 16 bits as the bytes the device takes (little endian, as the machines are) */
function pcmBytes(pcm) {
	if (pcm instanceof Int16Array) return new Uint8Array(pcm.buffer, pcm.byteOffset, pcm.byteLength);
	if (pcm instanceof ArrayBuffer || ArrayBuffer.isView(pcm)) return pcm;
	if (Array.isArray(pcm)) return pcmBytes(Int16Array.from(pcm));
	throw new TaclError('play: 16ビットの標本(Int16Array)を渡してください', E_PAR);
}

/*
 * The sound device (8.4, 6.5): play(samples, { rate, channels }) plays
 * 16 bit samples on the output chosen and ends when they are played,
 * with { bytes } the device took; stop() cuts what is playing short;
 * volume is tacl's programs' volume in the mixer (0 .. 100).
 */
class Sound extends Device {
	constructor(u) { super(u); this._stops = new Set(); }
	async play(pcm, opts = {}) {
		deviceLeave(this, '音を鳴らす');
		const c = new AbortController();
		const stop = () => c.abort();
		this._stops.add(stop);
		const outer = opts.signal;
		const onab = () => c.abort(outer.reason);
		if (outer) { if (outer.aborted) c.abort(outer.reason); else outer.addEventListener('abort', onab); }
		try {
			const r = await job(J_PLAY, { obj: this.uuid, data: pcmBytes(pcm), rate: opts.rate || 48000,
						     channels: opts.channels || 1, what: '音を鳴らす' }, { signal: c.signal });
			return { bytes: r.num, stopped: false };
		} catch (e) {
			if (e instanceof AbortError && !run.signal.aborted && !(outer && outer.aborted)) return { bytes: 0, stopped: true };
			throw e;
		} finally {
			this._stops.delete(stop);
			if (outer) outer.removeEventListener('abort', onab);
		}
	}
	stop() { for (const f of Array.from(this._stops)) f(); }
	get volume() { deviceRead('音量'); return h.sndVol(this.uuid); }
	set volume(v) { deviceLeave(this, '音量'); h.sndSetVol(this.uuid, Math.round(Number(v))); }
	setVolume(v) { this.volume = v; }
	get mic() { return new Mic(this.uuid); }
	/* A sine of hz for ms, 16 bit samples at rate */
	static tone(hz, ms, rate = 48000, level = 8000) {
		const n = Math.max(0, Math.round(rate * ms / 1000)), s = new Int16Array(n);
		for (let i = 0; i < n; i++) s[i] = Math.round(level * Math.sin(2 * Math.PI * hz * i / rate));
		return s;
	}
}

/*
 * The microphone of a sound device: record(ms, { rate, channels })
 * records and gives { rate, channels, samples } (Int16Array). The
 * device's leave is needed to read it too, and while it records a
 * notice of the desktop's says so.
 */
class Mic extends Device {
	async record(ms = 1000, opts = {}) {
		deviceLeave(this, 'マイクで録音する');
		const ch = opts.channels >= 2 ? 2 : 1;
		const r = await job(J_RECORD, { obj: this.uuid, ms, rate: opts.rate || 48000, channels: ch, what: '録音' },
				    { signal: opts.signal });
		const b = r.bytes || new ArrayBuffer(0);
		return { rate: r.num, channels: ch, samples: new Int16Array(b, 0, b.byteLength >> 1) };
	}
}

/*
 * A camera (8.4, 6.6): shoot({ mode, timeout }) takes one picture and
 * gives { width, height, format, data } (format "yuy2", "mjpeg", ...).
 * The device's leave is needed, and while it is used a notice of the
 * desktop's says so.
 */
class Camera extends Device {
	get info() {
		deviceRead('カメラの情報');
		const b = h.read(this.uuid, 2, 0), v = new DataView(b);
		return b.byteLength >= 16 ? { state: v.getInt32(0, true), vid: v.getUint16(4, true), pid: v.getUint16(6, true),
					     modes: v.getInt32(12, true) } : null;
	}
	async shoot(opts = {}) {
		deviceLeave(this, 'カメラで撮る');
		const r = await job(J_SHOOT, { obj: this.uuid, rate: opts.mode | 0, tmo: opts.timeout | 0, what: '撮る' },
				    { signal: opts.signal });
		return { width: r.num >>> 16, height: r.num & 0xffff, format: r.json, data: new Uint8Array(r.bytes || new ArrayBuffer(0)) };
	}
}

function deviceOf(u, s) {
	switch (s) {
	case S_SOUND: return new Sound(u);
	case S_CAMERA: return new Camera(u);
	case S_GPIO: return new Gpio(u);
	case S_POWER: return new Power(u);
	case S_INPUT: return new Input(u);
	case S_DISPLAY: return new Display(u);
	case S_USB: return new Usb(u);
	case S_CLOCK: return new Clock(u);
	case S_DEVLIST: return new DeviceList(u);
	case S_SYSTEM: return new System(u);
	default: return new Device(u);
	}
}

/* ------------------------------------------------------------ windows and parts */

class Win extends Obj {
	get title() { return this.name; }
	/* The object the window shows */
	get shows() {
		const j = h.attr(this.uuid, 'tessronos.window.shows');
		if (j === null) return null;
		const u = JSON.parse(j);
		return typeof u === 'string' && u !== '' ? wrap(u) : null;
	}
	/*
	 * A part of its panels, by its name or its number in the panel, or
	 * by { num, name, key } (10.11.5); the one shown first, of a panel of
	 * tags the one on the sheet shown
	 */
	part(name) {
		reading('部品');
		if (name !== null && typeof name === 'object') return partBy(this.uuid, name, this);
		const byName = typeof name === 'string';
		const u = h.partFind(this.uuid, byName ? name : null, byName ? 0 : (name | 0));
		if (u === null) throw new GoneError(`部品「${name}」がありません`, E_NOEXS);
		return new Part(u, this);
	}
	/* A panel on it by the definition it is made from: { box, panel } (10.11.5) */
	panel(q = {}) {
		reading('パネル');
		const [box, num] = defOf(q, 'panel');
		const u = h.panelFind(this.uuid, box, num);
		if (u === null) throw new GoneError(`パネル ${box} ${num} がありません`, E_NOEXS);
		return new Panel(u, this);
	}
	/*
	 * An item of its menu chosen as the person chooses it, named by its
	 * code in its menu definition (10.11.5): { value, def } when more than
	 * one item has the code, { label } for an item of a list the program
	 * filled. Wherever it is in the menu, the items on the way are pushed.
	 */
	async menu(code, opts = {}) {
		operating('メニューを選ぶ');
		if (typeof code !== 'string' || code === '') throw new TaclError('menu: コードを指定してください', E_PAR);
		const def = opts.def !== undefined && opts.def !== null ? uuidOf(opts.def, 'menu') : null;
		const value = typeof opts.value === 'number' ? opts.value : null;
		const label = opts.label !== undefined && opts.label !== null ? String(opts.label) : null;
		h.menuCode(this.uuid, code, def, value, label);
	}
	/* Asked to close as its close box asks, and waited for until it is gone */
	async close(opts = {}) {
		operating('ウインドウを閉じる');
		h.winClose(this.uuid);
		await poll({ timeout: opts.timeout === undefined ? 30000 : opts.timeout, signal: opts.signal }, 100,
			   () => (h.alive(this.uuid) ? undefined : true));
	}
	gone(opts) { return poll(opts, 200, () => (h.alive(this.uuid) ? undefined : true)); }
	/* What the window shows, as its program shares it (10.11.3): null when it shares none */
	content() {
		/* the window a function of 〈機能〉 was chosen on is given with the call: no leave asked */
		if (!(info.mode === 4 && this.uuid === info.target)) {
			reading('中身');
			peek('中身');
		}
		let hd;
		try { hd = h.shcOpen(this.uuid); } catch (e) { if (e instanceof GoneError) return null; throw e; }
		return new Content(hd, this);
	}
}

/* A panel's definition { box, panel }: the box's UUID (an object or its text) and the number in it */
function defOf(q, what) {
	if (q === null || typeof q !== 'object' || q.box === undefined || q.box === null)
		throw new TaclError(`${what}: { box, panel } を指定してください`, E_PAR);
	return [uuidOf(q.box, what), q.panel === undefined ? 1 : (q.panel | 0)];
}

/* A part of a window or a panel by { num, name, key }: what is given is to be its */
function partBy(u, q, win) {
	const name = q.name !== undefined && q.name !== null ? String(q.name) : null;
	const num = typeof q.num === 'number' ? (q.num | 0) : -1;
	const key = q.key !== undefined && q.key !== null ? String(q.key) : null;
	if (name === null && num < 0 && key === null) throw new TaclError('part: num か name か key を指定してください', E_PAR);
	const p = h.partLookup(u, name, num, key);
	if (p === null) throw new GoneError(`部品 ${JSON.stringify(q)} がありません`, E_NOEXS);
	return new Part(p, win);
}

/* A panel of a window, found by its definition (win.panel) */
class Panel extends Obj {
	constructor(u, win) { super(u); this.win = win; }
	/* Its part by its number, or by { num, name, key } */
	part(q) {
		reading('部品');
		return partBy(this.uuid, typeof q === 'number' ? { num: q } : typeof q === 'string' ? { name: q } : q, this.win);
	}
}

/* ------------------------------------------------------------ the content of a window */

const A_POINT = 1, A_REGION = 2, A_SELECT = 3, A_ID = 4, A_EVERY = 5, A_INSIDE = 0x10, A_CONTAINS = 0x20,
      A_VIEW = 0x1000;

class Element {
	constructor(c, j) { Object.assign(this, j); this.content = c; }
	/* Its xmlTAD */
	get xml() { return this.content._text(this.id); }
	/* Its letters: what is between its tags, the entities as what they stand for */
	get text() {
		return this.xml.replace(/<br\s*\/?>/g, '\n').replace(/<tab\s*\/?>/g, '\t').replace(/<[^>]*>/g, '')
			.replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&apos;/g, "'")
			.replace(/&#(\d+);/g, (m, n) => String.fromCodePoint(Number(n)))
			.replace(/&#x([0-9a-fA-F]+);/g, (m, n) => String.fromCodePoint(parseInt(n, 16))).replace(/&amp;/g, '&');
	}
}

/*
 * The content of a window, read: its elements found by a point, a
 * region, the selection, an ID, or all of them; the elements changed
 * since a serial; and the next change waited for. Each read is of the
 * latest whole operation of the program.
 */
class Content {
	constructor(hd, win) { this._h = hd; this.win = win; this._open = true; this._batch = null; }
	_live() { if (!this._open) throw new GoneError('中身は閉じました', E_NOEXS); return this._h; }
	get head() { const j = h.shcHead(this._live()); return j === null ? null : JSON.parse(j); }
	get serial() { const hd = this.head; return hd ? hd.serial : 0; }
	_els(ids) {
		const out = [];
		for (const id of ids) { const j = h.shcElem(this._h, id); if (j !== null) out.push(new Element(this, JSON.parse(j))); }
		return out;
	}
	_text(id) { return h.shcText(this._live(), id); }
	_find(mode, k) { return this._els(h.shcFind(this._live(), mode, k[0] | 0, k[1] | 0, k[2] | 0, k[3] | 0)); }
	/* The elements whose box holds the point; { view: true } in the window's work area */
	at(x, y, opts = {}) { return this._find(A_POINT | (opts.view ? A_VIEW : 0), [x, y]); }
	/* The elements a region meets ({ inside: true }: that it holds whole) */
	region(left, top, right, bottom, opts = {}) {
		return this._find(A_REGION | (opts.inside ? A_INSIDE : 0) | (opts.view ? A_VIEW : 0), [left, top, right, bottom]);
	}
	selection() { return this._find(A_SELECT, []); }
	byId(id) { const e = this._find(A_ID, [id]); return e.length > 0 ? e[0] : null; }
	elements() { return this._find(A_EVERY, []); }
	/* The elements changed after serial since */
	changedSince(since) { return this._els(h.shcChanged(this._live(), since | 0)); }
	/* The whole as saving writes it */
	get xml() { return this._text(0); }
	/* Until the program writes its next operation: then the serial */
	changed(opts) {
		const hd = this._live(), was = this.serial;
		let nid = 0;
		return wait(opts, (tag) => { nid = h.shcWatch(hd, tag); }, (e, ok) => {
			if (e.kind === 2) { const s = this.serial; if (s !== was) ok(s); }
		}, () => h.unwatch(nid));
	}
	close() { if (this._open) { this._open = false; h.shcClose(this._h); } }

	/*
	 * Changes asked of the window's program, each done as an operation
	 * of its own that one 〈取消〉 takes back (10.11.3). The edit leave is
	 * needed. An element is asked of as it was read: changed since, the
	 * promise fails with StaleError, and it is read and asked again.
	 * Each gives { id, serial }: the element made, the operation.
	 */
	_ask(what, op, flags, serial, id, value, data, opts = {}) {
		this._live();
		const win = this.win.uuid;
		const b = this._batch, change = op !== Q_UNDO && op !== Q_SELECT;
		if (b && op === Q_UNDO) throw new TaclError('取消: まとめた変更(batch)の中では取消できません', E_PAR);
		/* in a batch, each change after the first joined to the one before: one 〈取消〉 for them all */
		if (b && change && b.done > 0) flags |= QF_JOIN;
		return job(0, { what, begin: (tag) => h.shcAsk(tag, win, op, flags, serial >>> 0, id >>> 0, value | 0,
								data === undefined ? '' : data, opts.timeout | 0) },
			   { signal: opts.signal }).then((r) => {
			if (b && change) b.done++;
			return r.json ? JSON.parse(r.json) : { id: 0, serial: 0 };
		});
	}
	_el(e, what) {
		if (e instanceof Element && e.content === this) return e;
		throw new TaclError(`${what}: この中身から読んだ要素を指定してください`, E_PAR);
	}
	/* xmlTAD's elements put before { before } (an element), else after the last */
	insert(xml, opts = {}) {
		const before = opts.before ? this._el(opts.before, '挿入').id : 0;
		return this._ask('中身に挿入', Q_INSERT, opts.serial !== undefined ? QF_SERIAL : 0, opts.serial | 0, before, 0, String(xml), opts);
	}
	replace(e, xml, opts = {}) {
		e = this._el(e, '置換え');
		return this._ask('中身の置換え', Q_REPLACE, QF_ELEM, e.tser, e.id, 0, String(xml), opts);
	}
	setAttr(e, name, value, opts = {}) {
		e = this._el(e, '属性の変更');
		return this._ask('中身の属性の変更', Q_ATTR, QF_ELEM, e.tser, e.id, 0, `${String(name)}\0${String(value)}`, opts);
	}
	remove(e, opts = {}) {
		e = this._el(e, '削除');
		return this._ask('中身の削除', Q_DELETE, QF_ELEM, e.tser, e.id, 0, '', opts);
	}
	/* The selection: the element alone (null: nothing), or { how: 'add' | 'off' } */
	select(e, opts = {}) {
		const how = ['only', 'add', 'off'].indexOf(opts.how || 'only');
		if (how < 0) throw new TaclError(`選択: how は only、add、off のどれかです`, E_PAR);
		return this._ask('選択', Q_SELECT, 0, 0, e === null ? 0 : this._el(e, '選択').id, how, '', opts);
	}
	/* From element first to last; { from, end }: the characters within them, counted as the head's selfrom and selto */
	selectRange(first, last, opts = {}) {
		const a = this._el(first, '範囲の選択'), b = last ? this._el(last, '範囲の選択') : null;
		const q = new Uint32Array([b ? b.id : 0, opts.from >>> 0, opts.end >>> 0, 0]);
		return this._ask('範囲の選択', Q_SELECT, 0, 0, a.id, QS_RANGE, q, opts);
	}
	/* 取消: the program's last operation taken back */
	undo(opts = {}) { return this._ask('取消', Q_UNDO, 0, 0, 0, 0, '', opts); }
	/*
	 * Changes made as one: fn(c) asks them of this content, each after
	 * the first joined to the change before it, so that one 〈取消〉 of the
	 * person takes them all back. When one fails (or fn throws), what
	 * was done is taken back with one 〈取消〉 and the error is thrown:
	 * none of them stays. What fn gives.
	 */
	async batch(fn, opts = {}) {
		if (this._batch) throw new TaclError('batch: まとめた変更の中で、さらにまとめることはできません', E_PAR);
		const b = { done: 0 };
		this._batch = b;
		try {
			return await fn(this);
		} catch (e) {
			this._batch = null;
			if (b.done > 0) {
				try {
					await this._ask('取消', Q_UNDO, 0, 0, 0, 0, '', opts);
				} catch (u) {
					throw new TaclError(`batch: 途中で失敗した変更を戻せませんでした(${u.name}: ${u.message})。失敗: ${e.name}: ${e.message}`,
							    u.code);
				}
			}
			throw e;
		} finally {
			this._batch = null;
		}
	}
}
const Q_INSERT = 1, Q_DELETE = 2, Q_REPLACE = 3, Q_ATTR = 4, Q_SELECT = 5, Q_UNDO = 6, QS_RANGE = 3;
const QF_SERIAL = 1, QF_ELEM = 2, QF_JOIN = 4;

class Part extends Obj {
	constructor(u, win) { super(u); this.win = win; this._serial = 0; }
	/* Its value, its serial kept for the next operation */
	get value() {
		reading('部品の値');
		const [v, s] = h.partGet(this.uuid);
		this._serial = s;
		return v;
	}
	_take() { const s = this._serial; this._serial = 0; return s; }
	async push() { operating('押す'); h.partPush(this.uuid, this._take()); }
	async choose(v) { operating('選ぶ'); h.partChoose(this.uuid, v, this._take()); }
	async text(s) { operating('文字を入れる'); h.partText(this.uuid, String(s), this._take()); }
	/* Until it changes or is let go after a press: then its value */
	changed(opts) {
		reading('部品の変化');
		peek('部品の変化');
		return wait(opts, (tag) => h.partWatch(this.uuid, tag), (e, ok) => {
			if (e.kind === 1 && (e.type === 1 || e.type === 2)) ok(this.value);
			else if (e.kind === 1 && e.type === 4) throw new GoneError('部品がなくなりました', E_NOEXS);
		}, () => h.partUnwatch(this.uuid));
	}
	/* fn tried again with the value read again, while the part changes under it (3 times at most) */
	async retry(fn) {
		for (let i = 0; ; i++) {
			void this.value;
			try { return await fn(this); } catch (e) { if (!(e instanceof StaleError) || i >= 2) throw e; }
		}
	}
}

/* ------------------------------------------------------------ 〈機能〉 */

const FN_TARGETS = ['whole', 'range', 'objects'];
const CONTENT_KINDS = ['', 'figure', 'document', 'sheet'];
/*
 * A call of a function of 〈機能〉: the letters selected (text), or,
 * when the person chose links alone, the real objects they point at
 * (objects: each read and written whole as xmlTAD, as the function was
 * given them), how far it has come (step), and its end
 */
class Call {
	constructor(n, item) { this.n = n; this.item = item; this.ended = false; }
	_t() { return h.funcTarget(this.n); }
	get win() { return new Win(this._t()[0]); }
	get target() { return FN_TARGETS[this._t()[1]] || 'whole'; }
	text() { const s = h.funcText(this.n); return s; }
	objects() {
		const n = this._t()[2], l = [];
		for (let i = 0; i < n; i++) {
			const [u, k] = h.funcObj(this.n, i);
			const c = this;
			l.push(Object.freeze({
				obj: wrap(u),
				kind: CONTENT_KINDS[k] || '',
				read: () => h.funcObjRead(c.n, i),
				write: (x) => h.funcObjWrite(c.n, i, String(x)),
			}));
		}
		return l;
	}
	step(done, total = 0) { h.funcStep(this.n, done | 0, total | 0); }
	end(ok = true) { if (this.ended) return; this.ended = true; h.funcEnd(this.n, !!ok); }
}
class FuncItem {
	constructor(win, name, flags) {
		this.win = win;
		this.name = name;
		this.tag = nextId++;
		this.told = 0;
		this.takers = [];
		this.removed = false;
		handlers.set(this.tag, (e) => {
			if (e.kind !== 1) return;
			if (e.type === 3) {
				this.told++;
				this._give();
			} else if (e.type === 4) {
				this._finish();
			}
		});
		this.item = h.funcAdd(win.uuid, name, flags, this.tag);
	}
	_give() {
		while (this.takers.length > 0 && this.told > 0) {
			const c = h.funcTake(this.item);
			this.told--;
			if (c === 0) continue;
			const t = this.takers.shift();
			waits.delete(t.tag);
			t.ok({ value: new Call(c, this), done: false });
		}
	}
	_finish() {
		for (const t of this.takers) { waits.delete(t.tag); t.ok({ value: undefined, done: true }); }
		this.takers.length = 0;
	}
	/* The next call chosen by the person */
	next() {
		if (this.removed) return Promise.resolve({ value: undefined, done: true });
		return new Promise((ok, fail) => {
			const tag = nextId++;
			this.takers.push({ ok, fail, tag });
			waits.set(tag, { fail: (e) => { this.takers = this.takers.filter((t) => t.tag !== tag); fail(e); } });
			this._give();
		});
	}
	remove() {
		if (this.removed) return;
		this.removed = true;
		handlers.delete(this.tag);
		h.funcDel(this.item);
		this._finish();
	}
	return() { this.remove(); return Promise.resolve({ value: undefined, done: true }); }
	[Symbol.asyncIterator]() { return this; }
}

/* ------------------------------------------------------------ the modules */

const obj = {
	obj: (o) => wrap(uuidOf(o, 'obj')),
	find: (name) => wrap(h.find(String(name))),
	children: (o) => wrap(uuidOf(o, 'children')).links(),
	create(name, opts = {}) {
		need('object', '実身を作る');
		const xml = opts.xml !== undefined ? String(opts.xml)
			: `<tad version="1.0" encoding="UTF-8"><document><p>${String(opts.text || '')
				.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').split('\n').join('</p><p>')}</p></document></tad>`;
		return wrap(h.create(String(name), xml, opts.near ? uuidOf(opts.near, 'create') : null));
	},
	/*
	 * 新版作成 and 実身複製 of a link to the object, as a program does them
	 * for a link of its own (lib/libtv tv_vop): the desktop makes the copy
	 * (実身複製 asks its name in its panel), and the link to it goes in
	 * { in } when it is given. The copy.
	 */
	async newVersion(o, opts = {}) { return vopCopy(J_NEWVER, o, opts, '新版作成'); },
	async duplicate(o, opts = {}) { return vopCopy(J_DUP, o, opts, '実身複製'); },
	/*
	 * An object of the file's form (as a file taken in from outside is
	 * kept), its link put in { in }: its name the file's less its
	 * extension ("data.csv" is named data),
	 * its record 1 the bytes (a string as UTF-8). The new object.
	 */
	createFile(name, data, opts = {}) {
		need('object', 'ファイルの実身を作る');
		if (opts.in === undefined || opts.in === null) throw new TaclError('createFile: 仮身を置く実身を in で指定してください', E_PAR);
		const b = wrap(uuidOf(opts.in, 'createFile'));
		writing(b, 'ファイルの実身を作る');
		return wrap(h.fileCreate(String(name), b.uuid, bytesOf(data)));
	},
	/* A link to the object put at the end of box's record 0 */
	place(box, o) {
		const b = wrap(uuidOf(box, 'place'));
		writing(b, '仮身を置く');
		h.place(b.uuid, uuidOf(o, 'place'));
		return b;
	},
	/*
	 * The links to the object taken out of box's record 0: through the
	 * window that shows box when it is open (〈取消〉 puts them back), else
	 * in the record. How many were taken
	 */
	unplace(box, o) {
		const b = wrap(uuidOf(box, 'unplace'));
		writing(b, '仮身を取り除く');
		return h.unplace(b.uuid, uuidOf(o, 'unplace'));
	},
	/* proc, the list of the processes */
	get processes() { return fixed('proclist'); },
	Obj, Proc, ProcList, Channel, ...errors,
};

async function vopCopy(kind, o, opts, what) {
	need('object', what);
	const u = uuidOf(o, what);
	const box = opts.in !== undefined && opts.in !== null ? wrap(uuidOf(opts.in, what)) : null;
	if (box) writing(box, what);
	const r = await job(kind, { obj: u, box: box ? box.uuid : null, what }, { signal: opts.signal });
	return wrap(r.json);
}

const win = {
	/*
	 * The window that shows the object, that holds a panel of the
	 * definition { panel: { box, panel } } (a dialog, 10.11.5), or is so
	 * titled: null when there is none
	 */
	async find(q = {}) {
		reading('ウインドウを探す');
		if (q.panel !== undefined && q.panel !== null) {
			const [box, num] = defOf(q.panel, 'find');
			const w = h.panelFind(null, box, num);
			return w === null ? null : new Win(w);
		}
		const shows = q.shows !== undefined && q.shows !== null ? uuidOf(q.shows, 'find') : null;
		const title = q.title !== undefined ? String(q.title) : null;
		if (shows === null && title === null) {
			if (info.target && info.targetWin) return new Win(info.target);
			throw new TaclError('find: shows か title を指定してください', E_PAR);
		}
		const u = h.winFind(shows, title);
		return u === null ? null : new Win(u);
	},
	Win, Panel, Part,
};

const func = {
	/* An item put on the window's 〈機能〉: its calls taken with for await */
	async add(w, name, opts = {}) {
		operating('〈機能〉に項目を出す');
		if (!(w instanceof Win)) throw new TaclError('add: ウインドウを指定してください', E_PAR);
		return new FuncItem(w, String(name), (opts.changes ? 1 : 0) | (opts.selection ? 2 : 0));
	},
	FuncItem, Call,
};

const desk = {
	/* Opened as a double click opens it ({ unseen: true } off the screen): its window */
	async open(o, opts = {}) {
		const u = uuidOf(o, 'open');
		h.open(u, !!opts.unseen);
		const w = await poll({ timeout: opts.timeout === undefined ? 30000 : opts.timeout, signal: opts.signal }, 100,
				     () => { const x = h.winShowing(u); return x === null ? undefined : x; });
		return new Win(w);
	},
	/*
	 * 印刷 of the window, as the person does it: the item of its menu
	 * chosen, then 〈印刷〉 of the panel that comes. The program prints
	 * as it does for the person.
	 */
	async print(w, opts = {}) {
		operating('印刷');
		if (!(w instanceof Win)) throw new TaclError('print: ウインドウを指定してください', E_PAR);
		await job(J_PRINT, { obj: w.uuid, tmo: opts.timeout | 0, what: '印刷' }, { signal: opts.signal });
	},
	message(s) { h.msg(s === undefined || s === null ? null : String(s)); },
	/*
	 * A notice (11.28) shown the person who runs the script, in their
	 * session alone: { buttons: up to two words, stay: until it is
	 * answered, open: the object 〈開く〉 opens }. What came of it:
	 * 'open', 'button1', 'button2', 'closed' or 'gone' (it went by itself).
	 */
	async notify(title, body = '', opts = {}) {
		const b = Array.isArray(opts.buttons) ? opts.buttons.map(String) : [];
		const r = await job(J_NOTIFY, { text: `${String(title).split('\n')[0]}\n${String(body)}`, url: b[0] || '', head: b[1] || '',
					       rate: opts.stay ? 1 : 0, what: '通知' }, { signal: opts.signal });
		const how = { 0: 'open', 1: 'button1', 2: 'button2', 8: 'closed', 9: 'gone' }[r.num] || 'closed';
		if (how === 'open' && opts.open !== undefined && opts.open !== null) h.open(uuidOf(opts.open, 'notify'), false);
		return how;
	},
	/*
	 * Text spoken with the system's speech synthesis, the screen reader's
	 * (6.5.9): { lang: 'ja' | 'en' (default by the text), rate, pitch,
	 * volume: 1 the voice's own }. On the sound device, which needs the
	 * device leave as playing a sound does; done when it has been said.
	 */
	async speak(words, opts = {}) {
		const d = opts.device !== undefined ? wrap(uuidOf(opts.device, 'speak')) : devFirst('sound');
		if (d === null) throw new GoneError('speak: サウンドデバイスがありません', E_NOEXS);
		deviceLeave(d, '読み上げる');
		const pc = (v) => (v === undefined ? 0 : Math.max(1, Math.round(Number(v) * 100)));
		await job(J_SPEAK, { obj: d.uuid, text: String(words), url: opts.lang ? String(opts.lang) : '',
				     rate: pc(opts.rate), channels: pc(opts.pitch), ms: pc(opts.volume), what: '読み上げ' },
			  { signal: opts.signal });
	},
	/* A question on a standard panel: true for 〈はい〉 */
	/* three lines or fewer on the small panels (1, 2), up to nine on the large ones (6, 7) */
	async ask(...lines) { return h.ask(lines.length > 3 ? 6 : 1, lines.map(String)) === 11; },
	async tell(...lines) { h.ask(lines.length > 3 ? 7 : 2, lines.map(String)); },
	/*
	 * A word on the panel of nine lines with 〈実行記録を開く〉 beside
	 * 〈了解〉: that button opens the log of runs (「TACLの実行記録」,
	 * record 0 in 基本文章編集), where what the programs the script
	 * started wrote is kept whole. True when it was opened.
	 */
	async tellLog(...lines) {
		if (h.ask(8, lines.map(String)) !== 13) return false;
		h.logShow();
		return true;
	},
};

const time = {
	sleep: (ms, opts = {}) => wait(opts, (tag, ok, fail, rec) => { rec.timer = timerAfter(ms, () => { rec.timer = 0; ok(); }, false); },
				       null, null),
	now: () => new Date(),
	until(when, opts) { const at = when instanceof Date ? when.getTime() : Number(when); return time.sleep(Math.max(0, at - Date.now()), opts); },
};

function fixed(name) { const u = h.fixed(name); return u === null ? null : wrap(u); }
/* Every device of a subtype ("gpio", "sound", "camera", "power", "usb", "display", ...) */
function devAll(kind) { return h.devs(String(kind)).map((u) => wrap(u)); }
function devFirst(kind) { const l = h.devs(kind); return l.length > 0 ? wrap(l[0]) : null; }
const dev = {
	device: (o) => wrap(uuidOf(o, 'device')),
	all: devAll,
	get gpio() { return devFirst('gpio'); },
	get power() { return devFirst('power'); },
	get usb() { return devAll('usb'); },
	get sound() { return devFirst('sound'); },
	get mic() { const s = devFirst('sound'); return s ? new Mic(s.uuid) : null; },
	get camera() { return devFirst('camera'); },
	Sound, Mic, Camera,
	get random() { return fixed('random'); },
	get input() { return fixed('input'); },
	get display() { return fixed('display'); },
	get clock() { return fixed('clock'); },
	get devices() { return fixed('devlist'); },
	get system() { return fixed('system'); },
	Device, Gpio, Pin, Power, Input, Display, Usb, Clock, DeviceList, System,
};

const route = {
	get subject() { return G.tacl.subject; },
	get saved() { return info.saved; },
	save(v) { info.saved = v; h.routeSave(JSON.stringify(v === undefined ? null : v)); },
};

/* ------------------------------------------------------------ the network */

class Headers {
	constructor(init) {
		this._m = new Map();
		if (init instanceof Headers) for (const [k, v] of init) this.append(k, v);
		else if (init && typeof init === 'object') for (const k of Object.keys(init)) this.append(k, init[k]);
	}
	append(k, v) { k = String(k).toLowerCase(); const was = this._m.get(k); this._m.set(k, was === undefined ? String(v) : `${was}, ${v}`); }
	set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); }
	get(k) { const v = this._m.get(String(k).toLowerCase()); return v === undefined ? null : v; }
	has(k) { return this._m.has(String(k).toLowerCase()); }
	delete(k) { this._m.delete(String(k).toLowerCase()); }
	forEach(f) { for (const [k, v] of this._m) f(v, k, this); }
	entries() { return this._m.entries(); }
	keys() { return this._m.keys(); }
	values() { return this._m.values(); }
	[Symbol.iterator]() { return this._m.entries(); }
}

class Response {
	constructor(status, head, bytes, url) {
		this.status = status;
		this.ok = status >= 200 && status < 300;
		this.url = url;
		this.headers = new Headers();
		this.statusText = '';
		for (const line of String(head || '').split('\r\n')) {
			const c = line.indexOf(':');
			if (c > 0) this.headers.append(line.slice(0, c).trim(), line.slice(c + 1).trim());
		}
		this._b = bytes || new ArrayBuffer(0);
		this.bodyUsed = false;
	}
	_take() { this.bodyUsed = true; return this._b; }
	async arrayBuffer() { return this._take(); }
	async bytes() { return new Uint8Array(this._take()); }
	async text() { return utf8(this._take()); }
	async json() { return JSON.parse(utf8(this._take())); }
}

/*
 * fetch(url, { method, headers, body, timeout, signal }): one request
 * of http: or https:, its answer whole. HTTPS is the system's TLS for
 * programs, the server's certificate checked against ルート証明書. A
 * host of the Internet needs network (any) or network:<host> (that one),
 * an address of this machine or of a network kept from the Internet
 * network:local.
 */
async function fetch(url, opts = {}) {
	/* network, network:<host> or network:local: which host is the system's to tell (tacl_net.c) */
	if (![...needs].some((n) => n === 'network' || n.startsWith('network:'))) need('network', 'fetch');
	const u = String(url instanceof Obj ? url.toString() : url);
	if (!/^https?:\/\//.test(u)) throw new TaclError(`fetch: http: か https: の URL を指定してください: ${u}`, E_PAR);
	const hd = new Headers(opts.headers);
	let body = opts.body;
	if (body !== undefined && body !== null && typeof body !== 'string' && !(body instanceof ArrayBuffer) && !ArrayBuffer.isView(body)) {
		body = JSON.stringify(body);
		if (!hd.has('content-type')) hd.set('content-type', 'application/json');
	}
	let head = '';
	for (const [k, v] of hd) head += `${k}: ${v}\n`;
	const r = await job(J_FETCH, { text: String(opts.method || 'GET').toUpperCase(), url: u, head,
				       data: body === undefined || body === null ? '' : body, tmo: opts.timeout | 0, what: `fetch ${u}` },
			    { signal: opts.signal });
	return new Response(r.num, r.json, r.bytes, u);
}
const net = { fetch, Headers, Response };

const content = {
	content: (w) => {
		if (!(w instanceof Win)) throw new TaclError('content: ウインドウを指定してください', E_PAR);
		return w.content();
	},
	Content, Element,
};

/*
 * btron:user: the people of the system by their names, the person who
 * runs the script first (me). Their UUIDs, by which the system's rights
 * and the seals name them, are not given to scripts.
 */
const user = {
	get me() { const l = h.users(); return l.length > 0 ? l[0] : ''; },
	list() { return h.users(); },
	/* the person's own box: their first window, their cabinet */
	box() { return wrap(h.userBox()); },
};

/*
 * btron:prog: a program of bin started by the name of its link there, on
 * a pseudo terminal of its own, and waited for. run(name, args, { onLine,
 * signal }) ends with { code, lines } as the program ends: code its exit
 * code, lines what it wrote line by line, each also handed to onLine as
 * it comes, tail the last three of them that are not blank. A line is
 * the text the person would read on a terminal: escape sequences,
 * control characters and what a carriage return wrote over are left out
 * (tacl_job.c sp_bytes). The program is one the script declares as spawn:<name>
 * (tessronos.tacl.needs); it runs restricted as the script's process is,
 * with HOME, PATH (HOME's .local/bin and bin) and LANG of コード編集's
 * terminal. Stopped (signal, the run's end), it is ended.
 */
const J_SPAWN = 17;
async function runProg(name, args = [], opts = {}) {
	const n = String(name);
	need(`spawn:${n}`, `プログラム「${n}」の起動`);
	if (!Array.isArray(args)) throw new TaclError('run: 引数は文字列の配列で指定してください', E_PAR);
	const id = h.spawn(n, args.map(String));
	const lines = [];
	try {
		for (;;) {
			const r = await job(J_SPAWN, { begin: (tag) => h.spawnWait(id, tag), what: `プログラム「${n}」` },
					    { signal: opts.signal });
			const got = JSON.parse(r.json);
			for (const l of got.lines) {
				lines.push(l);
				if (typeof opts.onLine === 'function') opts.onLine(l);
			}
			if (got.code !== null) return { code: got.code, lines, tail: lines.filter((l) => l.trim() !== '').slice(-3) };
		}
	} finally {
		h.spawnStop(id);
	}
}
const prog = { run: runProg };

G.__btron = { obj, win, func, desk, time, dev, route, net, content, text, user, prog };
G.__taclDyn = async (evaluated, ns) => { await evaluated; return ns; };

/* $v(n) of a module: the objects of the links of its record, in their order */
G.__taclV = (links) => (n) => {
	if (!Number.isInteger(n) || n < 1 || n > links.length) throw new GoneError(`仮身 ${n} はありません`, E_NOEXS);
	return wrap(links[n - 1]);
};

/* ------------------------------------------------------------ the run */

G.__taclInit = (i) => {
	info = i;
	needs = new Set(String(i.needs || '').split(',').filter(Boolean));
	const t = i.target ? (i.targetWin ? new Win(i.target) : wrap(i.target)) : null;
	if (t instanceof Win) { try { const s = t.shows; info.shows = s ? s.uuid : null; } catch (e) { info.shows = null; } }
	G.tacl = Object.freeze({
		mode: ['', 'once', 'stick', 'step', 'func'][i.mode] || '',
		script: wrap(i.script),
		target: t,
		subject: i.subject ? wrap(i.subject) : null,
		args: i.args !== undefined && i.args !== null ? JSON.parse(i.args) : null,
		signal: run.signal,
		needs: Array.from(needs),
		call: i.mode === 4 && h.funcCall() > 0 ? new Call(h.funcCall(), null) : null,
	});
	if (i.saved !== undefined && i.saved !== null) info.saved = JSON.parse(i.saved);
};

/*
 * A function of 〈機能〉 the person keeps for the script: the export its
 * declaration names ("fn" of tessronos.tacl.functions; default the code),
 * else the default export, called with the call. The call is ended as
 * the function ends -- done, or given up when it threw -- unless it
 * ended it itself.
 */
async function funcRun(ns, code) {
	const call = G.tacl.call;
	if (call === null) throw new GoneError('〈機能〉の呼出しを受け取れませんでした', E_NOEXS);
	let name = code;
	try {
		const l = JSON.parse(h.attr(info.script, 'tessronos.tacl.functions') || '[]');
		const d = Array.isArray(l) ? l.find((x) => x && x.code === code) : null;
		if (d && typeof d.fn === 'string' && d.fn !== '') name = d.fn;
	} catch (e) { /* no declaration to read: the code names it */ }
	const f = typeof ns[name] === 'function' ? ns[name] : ns.default;
	if (typeof f !== 'function') {
		call.end(false);
		throw new GoneError(`関数「${name}」がありません`, E_NOEXS);
	}
	try {
		const v = await f(call, G.tacl.args);
		call.end(true);
		return v;
	} catch (e) {
		call.end(false);
		throw e;
	}
}

function result(v) {
	if (v === undefined) return 'null';
	const j = JSON.stringify(v);
	return j === undefined ? 'null' : j;
}
/* The module evaluated, then what the run is for: the default export, or the step's function */
G.__taclRun = async (evaluated, ns, mode, fn) => {
	await evaluated;
	let v;
	if (mode === 3) {
		const f = fn ? ns[fn] : ns.default;
		if (typeof f !== 'function') throw new GoneError(`関数「${fn || 'default'}」がありません`, E_NOEXS);
		v = await f(G.tacl.subject, G.tacl.args);
	} else if (mode === 4) {
		v = await funcRun(ns, fn);
	} else {
		v = ns.default;
		if (typeof v === 'function') v = await v(G.tacl.target, G.tacl.args); else v = await v;
	}
	return result(v);
};
G.__taclShow = show;
})(globalThis.__h);
