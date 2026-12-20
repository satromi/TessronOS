/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_v8.cc
 *	TACL: the script run in V8 (docs/design/11-desktop.md 11.35.2)
 *
 *	One isolate and one context for the process, which runs one script.
 *	The program's main task takes the isolate's v8::Locker once, before
 *	anything else, and holds it until the end: everything V8 does is
 *	done on this task, and a Locker taken again for each call costs more
 *	than many a call.
 *
 *	The context is given the program's calls as globalThis.__h (the
 *	natives below, each a thin call of tacl_host.c), and tacl_rt.js,
 *	which the program carries in itself (tacl_js.S), is run in it: it
 *	takes them and makes of them what a script sees -- the objects, the
 *	btron: modules, the timers, the console and tacl.
 *
 *	The script is an ES module: its object's record 0 read as text
 *	(tacl_src.c), the links in it $v(n), with
 *	const $v = __taclV([UUIDs of its links]); put before its first line
 *	on the same line, so that the lines stay the lines the person sees.
 *	A module it imports is named by a link (the string tacl:obj:<UUID>)
 *	and read the same way, or is one of the btron: modules, made as a
 *	module of the members of __btron[name]. Any other name, a path, is
 *	refused with E_PAR: every resource is an object, reached by a link.
 *
 *	The loop: the microtasks run, then the timers that are due, then one
 *	notice of the run's channel at most (th_wait), each given to the
 *	script (__taclTimer, __taclEvent), until the run's promise -- the
 *	module evaluated and its default export, or the step's function,
 *	awaited -- is settled and nothing waits any more. The run stopped
 *	(th_abort_flag) is given to the script as its AbortSignal
 *	(__taclAbort), which ends every wait with AbortError; a script that
 *	does not come back to the loop is stopped by the watching thread of
 *	tacl_host.c with TerminateExecution (tj_terminate) 2 s after.
 *
 *	Built by tools/browser/build.sh v8app of the engine's tree, which
 *	gives this file the compiler's flags of V8's own and links V8 in.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <memory>

#include "include/libplatform/libplatform.h"
#include "include/v8-array-buffer.h"
#include "include/v8-container.h"
#include "include/v8-context.h"
#include "include/v8-debug.h"
#include "include/v8-exception.h"
#include "include/v8-function.h"
#include "include/v8-initialization.h"
#include "include/v8-isolate.h"
#include "include/v8-json.h"
#include "include/v8-local-handle.h"
#include "include/v8-locker.h"
#include "include/v8-message.h"
#include "include/v8-microtask-queue.h"
#include "include/v8-object.h"
#include "include/v8-persistent-handle.h"
#include "include/v8-primitive.h"
#include "include/v8-promise.h"
#include "include/v8-script.h"
#include "include/v8-template.h"

#include "tacl_host.h"

extern "C" {
extern const char tacl_js_rt[], tacl_js_rt_end[];
}

#define TICK_MS		200		/* the longest the loop waits for a notice */

volatile unsigned long tj_gen;

static std::unique_ptr<v8::Platform>	platform;
static v8::Isolate			*iso;
static v8::ArrayBuffer::Allocator	*allocator;
static v8::Locker			*held;
static v8::Global<v8::Context>		g_ctx;
static v8::Global<v8::Function>		g_mkerr, g_event, g_timer, g_abort, g_busy;
static std::map<std::string, v8::Global<v8::Module>> g_mods;
static std::map<int, long long>		g_timers;	/* id -> when it is due */
static volatile int			g_terminated;
static TH_RUN				*g_run;
/*
 * The stored objects the script may read without the objread leave:
 * what it was given (target, subject, the window's object), itself, the
 * links of its modules, what it made, and the links of any of these.
 * Any other stored object is read only with objread declared (object
 * declares it too: what may be written may be read). Kept here, below
 * the script, so that tacl_rt.js changed by the script cannot widen it
 */
static std::set<std::string>			g_reach;
static bool					g_objread;
static std::set<std::string>			g_mine;	/* what it was given and itself: written without the object leave */
static bool					g_object, g_edit;	/* the object and edit leaves declared */
static std::set<std::string>				g_needs;	/* what the main script declares */

extern "C" void tj_terminate( void )
{
	if ( iso != nullptr ) {
		g_terminated = 1;
		iso->TerminateExecution();
	}
}

/* JavaScript entered and left: tj_gen odd in between */
struct InJS {
	InJS() { tj_gen++; }
	~InJS() { tj_gen++; }
};

/* ---------------------------------------------------------------- values */

static v8::Local<v8::String> S( const char *s, long n = -1 )
{
	return v8::String::NewFromUtf8(iso, s != nullptr ? s : "", v8::NewStringType::kNormal,
				       (int)( n < 0 ? (long)strlen(s != nullptr ? s : "") : n )).ToLocalChecked();
}

static std::string str( v8::Local<v8::Value> v )
{
	v8::String::Utf8Value	u(iso, v);

	return ( *u != nullptr ) ? std::string(*u, (size_t)u.length()) : std::string();
}

static v8::Local<v8::Value> uuid_val( const TH_UUID &u )
{
	char	s[40];

	th_uuid_str(&u, s);
	return S(s);
}

static void reach_add( const TH_UUID &u )
{
	char	s[40];

	th_uuid_str(&u, s);
	g_reach.insert(s);
}

/* An error of the system thrown as the class it belongs to (tacl_rt.js __taclError) */
static void fail( int er, const char *what )
{
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();
	v8::Local<v8::Value>	argv[4] = { v8::Integer::New(iso, th_err_class(er)), v8::Integer::New(iso, er),
					    S(th_err_name(er)), S(what) };
	v8::Local<v8::Value>	e;

	if ( g_mkerr.IsEmpty() || !g_mkerr.Get(iso)->Call(ctx, v8::Undefined(iso), 4, argv).ToLocal(&e) ) {
		e = v8::Exception::Error(S(what));
	}
	iso->ThrowException(e);
}

typedef const v8::FunctionCallbackInfo<v8::Value> &ARGS;

static bool arg_uuid( ARGS a, int i, TH_UUID *u, const char *what )
{
	if ( i < a.Length() && a[i]->IsString() ) {
		std::string	s = str(a[i]);

		if ( s.size() == 36 && th_str_uuid(s.c_str(), u) >= 0 ) return true;
	}
	fail(th_err_code("E_PAR"), what);
	return false;
}

static bool arg_opt_uuid( ARGS a, int i, TH_UUID *u, bool *has, const char *what )
{
	*has = false;
	if ( i >= a.Length() || a[i]->IsNull() || a[i]->IsUndefined() ) return true;
	*has = true;
	return arg_uuid(a, i, u, what);
}

static int arg_int( ARGS a, int i )
{
	return ( i < a.Length() ) ? a[i]->Int32Value(iso->GetCurrentContext()).FromMaybe(0) : 0;
}

static std::string arg_str( ARGS a, int i )
{
	return ( i < a.Length() && !a[i]->IsUndefined() && !a[i]->IsNull() ) ? str(a[i]) : std::string();
}

/* Bytes of a string (UTF-8), an ArrayBuffer or a view of one */
static std::string arg_bytes( ARGS a, int i )
{
	if ( i >= a.Length() ) return std::string();
	if ( a[i]->IsArrayBuffer() ) {
		v8::Local<v8::ArrayBuffer>	b = a[i].As<v8::ArrayBuffer>();

		return std::string((const char *)b->Data(), b->ByteLength());
	}
	if ( a[i]->IsArrayBufferView() ) {
		v8::Local<v8::ArrayBufferView>	v = a[i].As<v8::ArrayBufferView>();
		std::string			s(v->ByteLength(), '\0');

		if ( !s.empty() ) v->CopyContents(&s[0], s.size());
		return s;
	}
	return str(a[i]);
}

static v8::Local<v8::ArrayBuffer> buffer( const unsigned char *b, long n )
{
	v8::Local<v8::ArrayBuffer>	ab = v8::ArrayBuffer::New(iso, (size_t)n);

	if ( n > 0 ) memcpy(ab->Data(), b, (size_t)n);
	return ab;
}

static void ret_str_free( ARGS a, char *s )
{
	if ( s == nullptr ) {
		a.GetReturnValue().SetNull();
		return;
	}
	a.GetReturnValue().Set(S(s));
	free(s);
}

static void ret_uuid( ARGS a, int er, const TH_UUID &u, const char *what, bool none_null = true )
{
	if ( er >= 0 ) {
		a.GetReturnValue().Set(uuid_val(u));
	} else if ( none_null && th_err_class(er) == TH_EC_GONE ) {
		a.GetReturnValue().SetNull();
	} else {
		fail(er, what);
	}
}

static const unsigned	K_STORAGE = 1;		/* OB_T_STORAGE (ts/ob.h) */

/* May the script read this object's records and links: else it is failed with E_OACV */
static bool read_ok( const TH_UUID &u, const char *what )
{
	unsigned	t = 0, sub = 0;
	char		s[40];

	if ( g_objread ) return true;
	/* gone: the read itself tells; a device or a process: its own leave */
	if ( th_kind(&u, &t, &sub) < 0 || t != K_STORAGE ) return true;
	th_uuid_str(&u, s);
	if ( g_reach.count(s) != 0 ) return true;
	fail(th_err_code("E_OACV"), ( std::string(what) + ": 渡された実身や台本の仮身からたどれない実身を読むには、"
				      "台本は「objread」の許可を宣言してください(tessronos.tacl.needs)" ).c_str());
	return false;
}

/*
 * The leave a call needs, looked at here below the script as well as in
 * tacl_rt.js: a script that changes the runtime's own objects (a
 * prototype written over, a function put in place of another) gets past
 * the runtime's checks, not these. g_needs is what the script and what
 * it imports declare (module_of)
 */
static bool leave_ok( const char *need, const char *what )
{
	if ( g_needs.count(need) != 0 ) return true;
	fail(th_err_code("E_OACV"), ( std::string(what) + ": 台本は「" + need + "」の許可を宣言していません(tessronos.tacl.needs)" ).c_str());
	return false;
}

/* What the script was given and itself: written without the object leave */
static bool given( const TH_UUID &u )
{
	char	s[40];

	th_uuid_str(&u, s);
	return g_mine.count(s) != 0;
}

/*
 * May the script change this stored object: what it was given, or any
 * with the object leave declared; never the person's log of runs and
 * their own object that links to it (tacl_log.c). Other kinds of object
 * (a channel, a device) have their own checks
 */
static bool write_ok( const TH_UUID &u, const char *what )
{
	unsigned	t = 0, sub = 0;

	if ( th_log_guard(&u) < 0 ) {
		fail(th_err_code("E_OACV"), ( std::string(what) + ": TACLの実行記録と利用者の実身は、台本からは書き換えられません" ).c_str());
		return false;
	}
	if ( g_object || th_kind(&u, &t, &sub) < 0 || t != K_STORAGE || given(u) ) return true;
	fail(th_err_code("E_OACV"), ( std::string(what) + ": 渡された実身でない実身を書き換えるには、台本は「object」の許可を宣言してください"
				      "(tessronos.tacl.needs)" ).c_str());
	return false;
}

/* ---------------------------------------------------------------- the natives */

static void n_out( ARGS a ) { th_out(arg_str(a, 0).c_str()); }
static void n_say( ARGS a ) { th_say(arg_str(a, 0).c_str()); }
static void n_er( ARGS a ) { a.GetReturnValue().Set(th_err_code(arg_str(a, 0).c_str())); }

static void n_kind( ARGS a )
{
	TH_UUID		u;
	unsigned	t = 0, s = 0;

	if ( !arg_uuid(a, 0, &u, "kind") ) return;
	if ( th_kind(&u, &t, &s) < 0 ) {
		a.GetReturnValue().SetNull();
		return;
	}
	v8::Local<v8::Array>	r = v8::Array::New(iso, 2);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();

	(void)r->Set(ctx, 0, v8::Integer::NewFromUnsigned(iso, t));
	(void)r->Set(ctx, 1, v8::Integer::NewFromUnsigned(iso, s));
	a.GetReturnValue().Set(r);
}

static void n_name( ARGS a )
{
	TH_UUID	u;

	if ( arg_uuid(a, 0, &u, "name") ) ret_str_free(a, th_name(&u));
}

static void n_attr( ARGS a )
{
	TH_UUID		u;
	std::string	p = arg_str(a, 1);

	if ( arg_uuid(a, 0, &u, "attr") ) ret_str_free(a, th_attr(&u, p.empty() ? nullptr : p.c_str()));
}

static void n_alive( ARGS a )
{
	TH_UUID	u;

	if ( arg_uuid(a, 0, &u, "alive") ) a.GetReturnValue().Set(th_alive(&u) != 0);
}

static void n_read( ARGS a )
{
	TH_UUID		u;
	unsigned char	*b = nullptr;
	long		n = 0;
	int		er;

	if ( !arg_uuid(a, 0, &u, "read") || !read_ok(u, "レコードを読む") ) return;
	er = th_rec_read(&u, arg_int(a, 1), arg_int(a, 2), &b, &n);
	if ( er < 0 ) {
		fail(er, "レコードを読む");
		return;
	}
	a.GetReturnValue().Set(buffer(b, n));
	free(b);
}

static void n_write( ARGS a )
{
	TH_UUID		u;
	std::string	d = arg_bytes(a, 2);
	unsigned	t = 0, sub = 0;
	int		er;

	if ( !arg_uuid(a, 0, &u, "write") || !write_ok(u, "レコードを書く") ) return;
	er = th_rec_write(&u, arg_int(a, 1), d.data(), (long)d.size());
	if ( er == th_err_code("E_BUSY") && th_kind(&u, &t, &sub) >= 0 && t == K_STORAGE ) {
		/* a stored object a window shows (th_rec_write): what the author does about it */
		fail(er, "レコードを書く: この実身はウインドウで開かれていて、編集中の内容と食い違うので書けません。"
			 "win.find({ shows: 実身 }) で探したウインドウの content() の insert、replace などで変える"
			 "(edit の許可が要り、〈取消〉で戻せます)か、ウインドウを閉じてから書いてください");
	} else if ( er < 0 ) {
		fail(er, "レコードを書く");
	}
}

static void n_recs( ARGS a )
{
	TH_UUID	u;
	int	n;

	if ( !arg_uuid(a, 0, &u, "records") ) return;
	n = th_rec_count(&u);
	if ( n < 0 ) fail(n, "レコードの数"); else a.GetReturnValue().Set(n);
}

static void n_links( ARGS a )
{
	TH_UUID	u, *l = nullptr;
	int	n, i;

	if ( !arg_uuid(a, 0, &u, "links") || !read_ok(u, "仮身の一覧") ) return;
	n = th_links(&u, &l);
	if ( n < 0 ) {
		fail(n, "仮身の一覧");
		return;
	}
	v8::Local<v8::Array>	r = v8::Array::New(iso, n);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();

	for ( i = 0; i < n; i++ ) {
		reach_add(l[i]);
		(void)r->Set(ctx, (uint32_t)i, uuid_val(l[i]));
	}
	free(l);
	a.GetReturnValue().Set(r);
}

static void n_find( ARGS a )
{
	TH_UUID	u;

	ret_uuid(a, th_find(arg_str(a, 0).c_str(), &u), u, "名前で探す");
}

static void n_fixed( ARGS a )
{
	TH_UUID	u;

	ret_uuid(a, th_fixed(arg_str(a, 0).c_str(), &u), u, "fixed");
}

static void n_copy( ARGS a )
{
	TH_UUID	u, o;

	int	er;

	if ( !arg_uuid(a, 0, &u, "copy") || !leave_ok("object", "複製") ) return;
	er = th_copy(&u, arg_str(a, 1).c_str(), &o);
	if ( er >= 0 ) reach_add(o);
	ret_uuid(a, er, o, "複製", false);
}

static void n_create( ARGS a )
{
	TH_UUID		near, o;
	bool		has = false;
	std::string	x = arg_str(a, 1);

	int		er;

	if ( !arg_opt_uuid(a, 2, &near, &has, "create") || !leave_ok("object", "実身を作る") ) return;
	er = th_create(arg_str(a, 0).c_str(), x.data(), (long)x.size(), has ? &near : nullptr, &o);
	if ( er >= 0 ) reach_add(o);
	ret_uuid(a, er, o, "実身を作る", false);
}

static void n_del( ARGS a )
{
	TH_UUID	u;
	int	er;

	if ( !arg_uuid(a, 0, &u, "delete") || !write_ok(u, "削除") ) return;
	er = th_delete(&u);
	if ( er < 0 ) fail(er, "削除");
}

static void n_watch( ARGS a )
{
	TH_UUID		u;
	unsigned	ev = th_event_bit(arg_str(a, 2).c_str());
	int		nid;

	if ( !arg_uuid(a, 0, &u, "watch") ) return;
	if ( ev == 0 ) {
		fail(th_err_code("E_PAR"), "知らせの種類");
		return;
	}
	nid = th_watch(&u, arg_int(a, 1), ev, (unsigned)arg_int(a, 3));
	if ( nid < 0 ) fail(nid, "知らせを求める"); else a.GetReturnValue().Set(nid);
}

static void n_unwatch( ARGS a ) { th_unwatch(arg_int(a, 0)); }

static void n_evname( ARGS a ) { a.GetReturnValue().Set(S(th_event_name((unsigned)arg_int(a, 0)))); }

static void n_dev_open( ARGS a )
{
	TH_UUID	u;
	int	k;

	if ( !arg_uuid(a, 0, &u, "device") ) return;
	k = th_dev_open(&u);
	if ( k < 0 ) fail(k, "デバイスを開く"); else a.GetReturnValue().Set(k);
}

static void n_dev_read( ARGS a )
{
	unsigned char	*b = nullptr;
	long		n = 0;
	int		er = th_dev_read(arg_int(a, 0), arg_int(a, 1), 0, &b, &n);

	if ( er < 0 ) {
		fail(er, "デバイスを読む");
		return;
	}
	if ( n == 0 ) a.GetReturnValue().SetNull(); else a.GetReturnValue().Set(buffer(b, n));
	free(b);
}

static void n_dev_close( ARGS a ) { th_dev_close(arg_int(a, 0)); }

static void n_hid( ARGS a )
{
	std::string	b = arg_bytes(a, 0);

	ret_str_free(a, th_hid_json((const unsigned char *)b.data(), (long)b.size()));
}

static void n_win_find( ARGS a )
{
	TH_UUID		shows, w;
	bool		has = false;
	std::string	t = arg_str(a, 1);

	if ( !arg_opt_uuid(a, 0, &shows, &has, "find") || !leave_ok("read", "ウインドウを探す") ) return;
	ret_uuid(a, th_win_find(has ? &shows : nullptr, ( a.Length() > 1 && a[1]->IsString() ) ? t.c_str() : nullptr, &w),
		 w, "ウインドウを探す");
}

static void n_win_close( ARGS a )
{
	TH_UUID	u;
	int	er;

	if ( !arg_uuid(a, 0, &u, "close") ) return;
	er = th_win_close(&u);
	if ( er < 0 ) fail(er, "ウインドウを閉じる");
}

static void n_win_showing( ARGS a )
{
	TH_UUID	u, w;

	if ( arg_uuid(a, 0, &u, "showing") ) ret_uuid(a, th_win_showing(&u, &w), w, "ウインドウ");
}

static void n_part_find( ARGS a )
{
	TH_UUID		w, p;
	std::string	nm = arg_str(a, 1);
	bool		byname = a.Length() > 1 && a[1]->IsString();

	if ( arg_uuid(a, 0, &w, "part") && leave_ok("read", "部品") ) {
		ret_uuid(a, th_part_find(&w, byname ? nm.c_str() : nullptr, arg_int(a, 2), &p), p, "部品を探す");
	}
}

/* panelFind(win | null, box, num): a panel of win by its definition, or (null) the window it is on */
static void n_panel_find( ARGS a )
{
	TH_UUID	w, b, out;
	bool	has = false;

	if ( !arg_opt_uuid(a, 0, &w, &has, "panel") || !arg_uuid(a, 1, &b, "panel") ) return;
	ret_uuid(a, th_panel_find(has ? &w : nullptr, &b, arg_int(a, 2), &out), out, "パネルを探す");
}

/* partLookup(in, name | null, index, key | null): a part of a window or a panel */
static void n_part_lookup( ARGS a )
{
	TH_UUID		in, p;
	std::string	nm = arg_str(a, 1), key = arg_str(a, 3);
	bool		byname = a.Length() > 1 && a[1]->IsString(), bykey = a.Length() > 3 && a[3]->IsString();

	if ( arg_uuid(a, 0, &in, "part") ) {
		ret_uuid(a, th_part_lookup(&in, byname ? nm.c_str() : nullptr, arg_int(a, 2), bykey ? key.c_str() : nullptr, &p),
			 p, "部品を探す");
	}
}

/* menuCode(win, code, def | null, value | null, label | null): an item of its menu chosen by its code */
static void n_menu_code( ARGS a )
{
	TH_UUID		w, d;
	bool		hasdef = false, hasval = a.Length() > 3 && a[3]->IsNumber();
	std::string	code = arg_str(a, 1), label = arg_str(a, 4);
	long long	v = hasval ? (long long)a[3]->NumberValue(iso->GetCurrentContext()).FromMaybe(0) : 0;
	int		er;

	if ( !arg_uuid(a, 0, &w, "menu") || !arg_opt_uuid(a, 2, &d, &hasdef, "menu") ) return;
	er = th_menu_code(&w, code.c_str(), hasdef ? &d : nullptr, hasval ? 1 : 0, v,
			  ( a.Length() > 4 && a[4]->IsString() ) ? label.c_str() : nullptr);
	if ( er < 0 ) fail(er, "メニューの項目を選ぶ");
}

static void n_part_get( ARGS a )
{
	TH_UUID		p;
	int		isnum = 0, num = 0, er;
	char		*s = nullptr;
	unsigned	serial = 0;

	if ( !arg_uuid(a, 0, &p, "value") || !leave_ok("read", "部品の値") ) return;
	er = th_part_get(&p, &isnum, &num, &s, &serial);
	if ( er < 0 ) {
		fail(er, "部品の値");
		return;
	}
	v8::Local<v8::Array>	r = v8::Array::New(iso, 2);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();

	(void)r->Set(ctx, 0, isnum ? v8::Integer::New(iso, num).As<v8::Value>() : S(s != nullptr ? s : "").As<v8::Value>());
	(void)r->Set(ctx, 1, v8::Integer::NewFromUnsigned(iso, serial));
	free(s);
	a.GetReturnValue().Set(r);
}

static void n_part_push( ARGS a )
{
	TH_UUID	p;
	int	er;

	if ( !arg_uuid(a, 0, &p, "push") || !leave_ok("operate", "押す") ) return;
	er = th_part_push(&p, (unsigned)arg_int(a, 1));
	if ( er < 0 ) fail(er, "押す");
}

static void n_part_choose( ARGS a )
{
	TH_UUID		p;
	bool		isnum = a.Length() > 1 && a[1]->IsNumber();
	std::string	s = arg_str(a, 1);
	int		er;

	if ( !arg_uuid(a, 0, &p, "choose") || !leave_ok("operate", "選ぶ") ) return;
	er = th_part_choose(&p, isnum, isnum ? arg_int(a, 1) : 0, s.c_str(), (unsigned)arg_int(a, 2));
	if ( er < 0 ) fail(er, "選ぶ");
}

static void n_part_text( ARGS a )
{
	TH_UUID		p;
	std::string	s = arg_str(a, 1);
	int		er;

	if ( !arg_uuid(a, 0, &p, "text") || !leave_ok("operate", "文字を入れる") ) return;
	er = th_part_text(&p, s.data(), (long)s.size(), (unsigned)arg_int(a, 2));
	if ( er < 0 ) fail(er, "文字を入れる");
}

static void n_part_watch( ARGS a )
{
	TH_UUID	p;
	int	er;

	if ( !arg_uuid(a, 0, &p, "changed") ) return;
	er = th_part_watch(&p, (unsigned)arg_int(a, 1));
	if ( er < 0 ) fail(er, "部品の変化を待つ");
}

static void n_part_unwatch( ARGS a )
{
	TH_UUID	p;

	if ( arg_uuid(a, 0, &p, "changed") ) (void)th_part_unwatch(&p);
}

static void n_func_add( ARGS a )
{
	TH_UUID	w;
	int	item = 0, er;

	if ( !arg_uuid(a, 0, &w, "add") || !leave_ok("operate", "〈機能〉に項目を出す") ) return;
	er = th_func_add(&w, arg_str(a, 1).c_str(), (unsigned)arg_int(a, 2), (unsigned)arg_int(a, 3), &item);
	if ( er < 0 ) fail(er, "〈機能〉に項目を出す"); else a.GetReturnValue().Set(item);
}

static void n_func_del( ARGS a ) { (void)th_func_del(arg_int(a, 0)); }

static void n_func_take( ARGS a )
{
	int	call = 0, er = th_func_take(arg_int(a, 0), &call);

	if ( er < 0 && th_err_class(er) != TH_EC_GONE ) fail(er, "呼出しを受け取る");
	else a.GetReturnValue().Set(er < 0 ? 0 : call);
}

static void n_func_text( ARGS a )
{
	char	*s = nullptr;
	long	n = 0;
	int	er = th_func_text(arg_int(a, 0), &s, &n);

	if ( er < 0 ) {
		fail(er, "選択の文字");
		return;
	}
	a.GetReturnValue().Set(S(s != nullptr ? s : "", s != nullptr ? n : 0));
	free(s);
}

static void n_func_end( ARGS a )
{
	int	er = th_func_end(arg_int(a, 0), a.Length() > 1 && a[1]->BooleanValue(iso));

	if ( er < 0 ) fail(er, "呼出しを終える");
}

/* The call the run was started for (TH_RUN_FUNC): its number, 0 none */
static void n_func_call( ARGS a ) { a.GetReturnValue().Set(th_func_call()); }

/* A call's [window, target, objects] */
static void n_func_target( ARGS a )
{
	TH_UUID			w;
	unsigned		target = 0;
	int			nobj = 0, er = th_func_target(arg_int(a, 0), &w, &target, &nobj);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();
	v8::Local<v8::Array>	r = v8::Array::New(iso, 3);

	if ( er < 0 ) {
		fail(er, "呼出し");
		return;
	}
	(void)r->Set(ctx, 0, uuid_val(w));
	(void)r->Set(ctx, 1, v8::Integer::New(iso, (int)target));
	(void)r->Set(ctx, 2, v8::Integer::New(iso, nobj));
	a.GetReturnValue().Set(r);
}

/* Object i of a call: [its UUID, what it holds] */
static void n_func_obj( ARGS a )
{
	TH_UUID			u;
	unsigned		kind = 0;
	int			er = th_func_obj(arg_int(a, 0), arg_int(a, 1), &u, &kind);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();
	v8::Local<v8::Array>	r = v8::Array::New(iso, 2);

	if ( er < 0 ) {
		fail(er, "呼出しの実身");
		return;
	}
	(void)r->Set(ctx, 0, uuid_val(u));
	(void)r->Set(ctx, 1, v8::Integer::New(iso, (int)kind));
	a.GetReturnValue().Set(r);
}

static void n_func_obj_read( ARGS a )
{
	char	*s = nullptr;
	long	n = 0;
	int	er = th_func_obj_read(arg_int(a, 0), arg_int(a, 1), &s, &n);

	if ( er < 0 ) {
		fail(er, "呼出しの実身を読む");
		return;
	}
	a.GetReturnValue().Set(S(s != nullptr ? s : "", s != nullptr ? n : 0));
	free(s);
}

static void n_func_obj_write( ARGS a )
{
	std::string	s = arg_bytes(a, 2);
	int		er = th_func_obj_write(arg_int(a, 0), arg_int(a, 1), s.data(), (long)s.size());

	if ( er < 0 ) fail(er, "呼出しの実身に書く");
}

static void n_func_step( ARGS a ) { (void)th_func_step(arg_int(a, 0), arg_int(a, 1), arg_int(a, 2)); }

/* (enc, bytes, fatal, stream, state): [text, bytes used, state], or null for an error with fatal */
static void n_text_decode( ARGS a )
{
	std::string		b = arg_bytes(a, 1);
	char			*out = nullptr;
	long			olen = 0, used = 0;
	int			state = arg_int(a, 4);
	int			er = th_text_decode(arg_int(a, 0), (const unsigned char *)b.data(), (long)b.size(),
						    a.Length() > 2 && a[2]->BooleanValue(iso), a.Length() > 3 && a[3]->BooleanValue(iso),
						    &state, &out, &olen, &used);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();
	v8::Local<v8::Array>	r;

	if ( er == th_err_code("E_PAR") ) {	/* the encodings are the runtime's own: E_PAR is fatal's error */
		a.GetReturnValue().SetNull();
		return;
	}
	if ( er < 0 ) {
		fail(er, "decode");
		return;
	}
	r = v8::Array::New(iso, 3);
	(void)r->Set(ctx, 0, S(out, olen));
	(void)r->Set(ctx, 1, v8::Number::New(iso, (double)used));
	(void)r->Set(ctx, 2, v8::Integer::New(iso, state));
	free(out);
	a.GetReturnValue().Set(r);
}

/* (enc, text, fatal): the bytes, or null for a character with no place there with fatal */
static void n_text_encode( ARGS a )
{
	std::string	s = arg_str(a, 1);
	unsigned char	*out = nullptr;
	long		olen = 0;
	int		er = th_text_encode(arg_int(a, 0), s.data(), (long)s.size(), a.Length() > 2 && a[2]->BooleanValue(iso),
					    &out, &olen);

	if ( er == th_err_code("E_PAR") ) {
		a.GetReturnValue().SetNull();
		return;
	}
	if ( er < 0 ) {
		fail(er, "encode");
		return;
	}
	a.GetReturnValue().Set(buffer(out, olen));
	free(out);
}

/* The names of the people of the system, the run's person first */
static void n_users( ARGS a )
{
	char			*s = th_users();
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();
	v8::Local<v8::Array>	r = v8::Array::New(iso, 0);
	uint32_t		n = 0;

	for ( char *p = s; p != nullptr && *p != 0; ) {
		char	*e = strchr(p, '\n');
		long	len = ( e != nullptr ) ? (long)( e - p ) : (long)strlen(p);

		(void)r->Set(ctx, n++, S(p, len));
		p = ( e != nullptr ) ? e + 1 : p + len;
	}
	free(s);
	a.GetReturnValue().Set(r);
}

/* (name, box, data): the file-form object made */
static void n_file_create( ARGS a )
{
	TH_UUID		box, u;
	bool		has = false;
	std::string	name = arg_str(a, 0), data = arg_bytes(a, 2);
	int		er;

	if ( !arg_opt_uuid(a, 1, &box, &has, "createFile") || !leave_ok("object", "ファイルの実身を作る")
	  || ( has && !write_ok(box, "ファイルの実身を作る") ) ) {
		return;
	}
	memset(&u, 0, sizeof(u));
	er = th_file_create(name.c_str(), has ? &box : nullptr, data.data(), (long)data.size(), &u);
	if ( er < 0 ) {
		fail(er, "ファイルの実身を作る");
		return;
	}
	reach_add(u);
	th_log_op("ファイルの実身を作った", &u);
	a.GetReturnValue().Set(uuid_val(u));
}

static void n_peek( ARGS a )
{
	int	er = th_peek_ask();

	if ( er < 0 ) fail(er, "ほかのプログラムのウインドウを扱う許可");
}

static void n_open( ARGS a )
{
	TH_UUID	u, p;
	int	er;

	if ( !arg_uuid(a, 0, &u, "open") ) return;
	memset(&p, 0, sizeof(p));
	er = th_open(&u, a.Length() > 1 && a[1]->BooleanValue(iso), &p);
	if ( er < 0 ) fail(er, "開く"); else a.GetReturnValue().Set(uuid_val(p));
}

static void n_msg( ARGS a )
{
	if ( a.Length() < 1 || a[0]->IsNull() ) {
		(void)th_msg(nullptr);
	} else {
		(void)th_msg(arg_str(a, 0).c_str());
	}
}

static void n_ask( ARGS a )
{
	std::vector<std::string>	l;
	std::vector<const char *>	p;
	v8::Local<v8::Context>		ctx = iso->GetCurrentContext();

	if ( a.Length() > 1 && a[1]->IsArray() ) {
		v8::Local<v8::Array>	arr = a[1].As<v8::Array>();

		/* as many as the panels of the most lines hold (TACL_PN_ASK9, TACL_PN_TELL9) */
		for ( uint32_t i = 0; i < arr->Length() && i < 9; i++ ) {
			v8::Local<v8::Value>	v;

			l.push_back(arr->Get(ctx, i).ToLocal(&v) ? str(v) : std::string());
		}
	}
	for ( auto &s : l ) p.push_back(s.c_str());
	int	r = th_ask(arg_int(a, 0), p.data(), (int)p.size());

	if ( r < 0 ) fail(r, "尋ねる"); else a.GetReturnValue().Set(r);
}

/* The log of the run opened for the person to read (〈実行記録を開く〉 of TACL_PN_TELL_LOG) */
static void n_log_show( ARGS a )
{
	int	er = th_log_show();

	if ( er < 0 ) fail(er, "実行記録を開く");
}

static void n_timer( ARGS a )
{
	g_timers[arg_int(a, 1)] = th_now_ms() + arg_int(a, 0);
}

static void n_untimer( ARGS a )
{
	g_timers.erase(arg_int(a, 0));
}

static void n_utf8( ARGS a )
{
	std::string	b = arg_bytes(a, 0);

	a.GetReturnValue().Set(S(b.data(), (long)b.size()));
}

static void n_bytes( ARGS a )
{
	std::string	s = arg_str(a, 0);

	a.GetReturnValue().Set(buffer((const unsigned char *)s.data(), (long)s.size()));
}

static void n_route_save( ARGS a )
{
	int	er = th_route_save(g_run, arg_str(a, 0).c_str());

	if ( er < 0 ) fail(er, "route.save");
}

/* ---------------------------------------------------------------- jobs, devices, content */

static v8::Local<v8::Array> uuid_array( const TH_UUID *l, int n )
{
	v8::Local<v8::Array>	r = v8::Array::New(iso, n > 0 ? n : 0);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();

	for ( int i = 0; i < n; i++ ) (void)r->Set(ctx, (uint32_t)i, uuid_val(l[i]));
	return r;
}

static v8::Local<v8::Array> id_array( const unsigned *l, int n )
{
	v8::Local<v8::Array>	r = v8::Array::New(iso, n > 0 ? n : 0);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();

	for ( int i = 0; i < n; i++ ) (void)r->Set(ctx, (uint32_t)i, v8::Integer::NewFromUnsigned(iso, l[i]));
	return r;
}

/*
 * A job started: (kind, tag, obj, box, text, url, head, data, rate,
 * channels, ms, tmo), its number
 */
static void n_job_start( ARGS a )
{
	TH_JOBREQ	q;
	bool		has = false, hasbox = false;
	std::string	text = arg_str(a, 4), url = arg_str(a, 5), head = arg_str(a, 6), data = arg_bytes(a, 7);
	int		id;

	memset(&q, 0, sizeof(q));
	q.kind = arg_int(a, 0);
	q.tag = (unsigned)arg_int(a, 1);
	if ( !arg_opt_uuid(a, 2, &q.obj, &has, "job") || !arg_opt_uuid(a, 3, &q.box, &hasbox, "job") ) return;
	q.has_box = hasbox;
	q.text = (char *)text.c_str();
	q.url = (char *)url.c_str();
	q.head = (char *)head.c_str();
	q.data = (unsigned char *)( data.empty() ? nullptr : &data[0] );
	q.dlen = (long)data.size();
	q.rate = arg_int(a, 8);
	q.channels = arg_int(a, 9);
	q.ms = arg_int(a, 10);
	q.tmo = arg_int(a, 11);
	/* the leave of each kind of job, as the runtime asks it; a change of content only through shcAsk */
	switch ( q.kind ) {
	case TH_J_NEWVER:
	case TH_J_DUP:
		if ( !leave_ok("object", q.kind == TH_J_NEWVER ? "新版作成" : "実身複製")
		  || ( hasbox && !write_ok(q.box, q.kind == TH_J_NEWVER ? "新版作成" : "実身複製") ) ) {
			return;
		}
		break;
	case TH_J_PRINT:
		if ( !leave_ok("operate", "印刷") ) return;
		break;
	case TH_J_SHCREQ:
		fail(th_err_code("E_PAR"), "仕事を始める: 中身の変更は content() の操作で行ってください");
		return;
	case TH_J_SPAWN:
		fail(th_err_code("E_PAR"), "仕事を始める: プログラムの出力は btron:prog の run で待ってください");
		return;
	default:
		break;
	}
	id = th_job_start(&q);
	if ( id < 0 ) {
		fail(id, "仕事を始める");
		return;
	}
	if ( q.kind == TH_J_NEWVER ) th_log_op("新版作成", &q.obj);
	else if ( q.kind == TH_J_DUP ) th_log_op("実身複製", &q.obj);
	else if ( q.kind == TH_J_PRINT ) th_log_op("印刷", &q.obj);
	a.GetReturnValue().Set(id);
}

/* What an ended job gave: [error, num, words or null, ArrayBuffer or null] */
static void n_job_take( ARGS a )
{
	int			num = 0;
	char			*json = nullptr;
	unsigned char		*b = nullptr;
	long			n = 0;
	int			er = th_job_take(arg_int(a, 0), &num, &json, &b, &n);
	v8::Local<v8::Array>	r = v8::Array::New(iso, 4);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();

	(void)r->Set(ctx, 0, v8::Integer::New(iso, er));
	(void)r->Set(ctx, 1, v8::Integer::New(iso, num));
	(void)r->Set(ctx, 2, json != nullptr ? S(json).As<v8::Value>() : v8::Null(iso).As<v8::Value>());
	(void)r->Set(ctx, 3, b != nullptr ? buffer(b, n).As<v8::Value>() : v8::Null(iso).As<v8::Value>());
	free(json);
	free(b);
	a.GetReturnValue().Set(r);
}

static void n_job_stop( ARGS a ) { th_job_stop(arg_int(a, 0)); }

/*
 * A program of bin started (th_spawn_start): its name and its arguments,
 * the strings of an array. Only one the main script declares as
 * spawn:<name>, looked at here, below the runtime's own check
 */
static void n_spawn( ARGS a )
{
	std::string			name = arg_str(a, 0);
	std::vector<std::string>	l;
	std::vector<char *>		p;
	v8::Local<v8::Context>		ctx = iso->GetCurrentContext();

	if ( name.empty() || name.find_first_of("/,") != std::string::npos ) {
		fail(th_err_code("E_PAR"), ( "プログラムの起動: プログラムの名前が正しくありません: " + name ).c_str());
		return;
	}
	if ( !leave_ok(( "spawn:" + name ).c_str(), ( "プログラム「" + name + "」の起動" ).c_str()) ) return;
	l.push_back(name);
	if ( a.Length() > 1 && a[1]->IsArray() ) {
		v8::Local<v8::Array>	arr = a[1].As<v8::Array>();

		for ( uint32_t i = 0; i < arr->Length(); i++ ) {
			v8::Local<v8::Value>	v;

			l.push_back(arr->Get(ctx, i).ToLocal(&v) ? str(v) : std::string());
		}
	}
	for ( auto &x : l ) p.push_back(&x[0]);
	int	id = th_spawn_start(name.c_str(), p.data(), (int)p.size());

	if ( id < 0 ) {
		fail(id, ( "プログラム「" + name + "」の起動" ).c_str());
		return;
	}
	a.GetReturnValue().Set(id);
}

/* The job that waits for the lines of program id or its end (TH_J_SPAWN), told with tag */
static void n_spawn_wait( ARGS a )
{
	TH_JOBREQ	q;
	int		id;

	memset(&q, 0, sizeof(q));
	q.kind = TH_J_SPAWN;
	q.tag = (unsigned)arg_int(a, 1);
	q.ms = arg_int(a, 0);
	id = th_job_start(&q);
	if ( id < 0 ) fail(id, "プログラムの出力を待つ"); else a.GetReturnValue().Set(id);
}

static void n_spawn_stop( ARGS a ) { th_spawn_stop(arg_int(a, 0)); }

/* The person's own box, their cabinet */
static void n_user_box( ARGS a )
{
	TH_UUID	u;
	int	er = th_user_box(&u);

	if ( er < 0 ) fail(er, "本人の箱"); else a.GetReturnValue().Set(uuid_val(u));
}
static void n_er_name( ARGS a ) { a.GetReturnValue().Set(S(th_err_name(arg_int(a, 0)))); }
static void n_er_class( ARGS a ) { a.GetReturnValue().Set(th_err_class(arg_int(a, 0))); }

static void n_devs( ARGS a )
{
	TH_UUID	*l = nullptr;
	int	n = th_devs(arg_str(a, 0).c_str(), &l);

	if ( n < 0 ) {
		fail(n, "デバイスの一覧");
		return;
	}
	a.GetReturnValue().Set(uuid_array(l, n));
	free(l);
}

static void n_snd_vol( ARGS a )
{
	TH_UUID	u;
	int	v;

	if ( !arg_uuid(a, 0, &u, "volume") ) return;
	v = th_sound_volume(&u);
	if ( v < 0 ) a.GetReturnValue().SetNull(); else a.GetReturnValue().Set(v);
}

static void n_snd_set_vol( ARGS a )
{
	TH_UUID	u;
	int	er;

	if ( !arg_uuid(a, 0, &u, "volume") ) return;
	er = th_sound_set_volume(&u, arg_int(a, 1));
	if ( er < 0 ) fail(er, "音量");
}

static void n_seal_dev( ARGS a )
{
	TH_UUID	u;

	if ( arg_uuid(a, 0, &u, "device") ) a.GetReturnValue().Set(th_seal_device(&u));
}

static void n_shc_open( ARGS a )
{
	TH_UUID	w;
	int	h;

	if ( !arg_uuid(a, 0, &w, "content") ) return;
	/* the window a function of 〈機能〉 was chosen on comes with the call: no leave asked */
	if ( !( g_run != nullptr && g_run->mode == TH_RUN_FUNC && memcmp(&w, &g_run->target, sizeof(w)) == 0 )
	  && !leave_ok("read", "中身") ) {
		return;
	}
	h = th_shc_open(&w);
	if ( h < 0 ) fail(h, "ウインドウの中身"); else a.GetReturnValue().Set(h);
}

static void n_shc_close( ARGS a ) { th_shc_close(arg_int(a, 0)); }
static void n_shc_head( ARGS a ) { ret_str_free(a, th_shc_head(arg_int(a, 0))); }
static void n_shc_elem( ARGS a ) { ret_str_free(a, th_shc_elem(arg_int(a, 0), (unsigned)arg_int(a, 1))); }

static void n_shc_find( ARGS a )
{
	int		key[4] = { arg_int(a, 2), arg_int(a, 3), arg_int(a, 4), arg_int(a, 5) };
	unsigned	*ids = nullptr;
	int		n = th_shc_find(arg_int(a, 0), (unsigned)arg_int(a, 1), key, &ids);

	if ( n < 0 ) {
		fail(n, "中身の要素を探す");
		return;
	}
	a.GetReturnValue().Set(id_array(ids, n));
	free(ids);
}

static void n_shc_changed( ARGS a )
{
	unsigned	*ids = nullptr;
	int		n = th_shc_changed(arg_int(a, 0), (unsigned)arg_int(a, 1), &ids);

	if ( n < 0 ) {
		fail(n, "変わった要素");
		return;
	}
	a.GetReturnValue().Set(id_array(ids, n));
	free(ids);
}

static void n_shc_text( ARGS a )
{
	char	*s = nullptr;
	long	n = 0;
	int	er = th_shc_text(arg_int(a, 0), (unsigned)arg_int(a, 1), &s, &n);

	if ( er < 0 ) {
		fail(er, "要素の文字");
		return;
	}
	a.GetReturnValue().Set(S(s != nullptr ? s : "", s != nullptr ? n : 0));
	free(s);
}

static void n_shc_watch( ARGS a )
{
	int	nid = th_shc_watch(arg_int(a, 0), (unsigned)arg_int(a, 1));

	if ( nid < 0 ) fail(nid, "中身の変化を待つ"); else a.GetReturnValue().Set(nid);
}

static void n_place( ARGS a )
{
	TH_UUID	box, o;
	int	er;

	if ( !arg_uuid(a, 0, &box, "place") || !arg_uuid(a, 1, &o, "place") || !write_ok(box, "仮身を置く") ) return;
	er = th_place(&box, &o);
	if ( er < 0 ) fail(er, "仮身を置く"); else th_log_op("仮身を置いた", &box);
}

/* (box, obj): the links to obj taken out of box, how many */
static void n_unplace( ARGS a )
{
	TH_UUID	box, o;
	int	n;

	if ( !arg_uuid(a, 0, &box, "unplace") || !arg_uuid(a, 1, &o, "unplace") ) return;
	if ( !write_ok(box, "仮身を取り除く") ) return;
	n = th_unplace(&box, &o);
	if ( n < 0 ) {
		fail(n, "仮身を取り除く");
		return;
	}
	if ( n > 0 ) th_log_op("仮身を取り除いた", &box);
	a.GetReturnValue().Set(n);
}

/*
 * (tag, win, op, flags, serial, id, value, data, tmo): a change asked of
 * the window's program as an operation of its own (TH_J_SHCREQ), its
 * job's number. The edit leave, and the leave to handle other
 * programs' windows, which the system's queue asks for again
 */
static void n_shc_ask( ARGS a )
{
	TH_JOBREQ	q;
	std::string	data = arg_bytes(a, 7);
	v8::Local<v8::Context>	ctx = iso->GetCurrentContext();
	int		id;

	if ( !g_edit ) {
		fail(th_err_code("E_OACV"), "中身を変える: 台本は「edit」の許可を宣言していません(tessronos.tacl.needs)");
		return;
	}
	memset(&q, 0, sizeof(q));
	q.kind = TH_J_SHCREQ;
	q.tag = (unsigned)arg_int(a, 0);
	if ( !arg_uuid(a, 1, &q.obj, "edit") ) return;
	if ( th_log_guard_win(&q.obj) < 0 ) {
		fail(th_err_code("E_OACV"), "中身を変える: TACLの実行記録と利用者の実身は、台本からは書き換えられません");
		return;
	}
	if ( ( id = th_peek_ask() ) < 0 ) {
		fail(id, "ほかのプログラムのウインドウを扱う許可");
		return;
	}
	q.op = arg_int(a, 2);
	q.qflags = (unsigned)arg_int(a, 3);
	q.serial = ( a.Length() > 4 ) ? a[4]->Uint32Value(ctx).FromMaybe(0) : 0;
	q.id = ( a.Length() > 5 ) ? a[5]->Uint32Value(ctx).FromMaybe(0) : 0;
	q.value = arg_int(a, 6);
	q.data = (unsigned char *)( data.empty() ? nullptr : &data[0] );
	q.dlen = (long)data.size();
	q.tmo = arg_int(a, 8);
	id = th_job_start(&q);
	if ( id < 0 ) {
		fail(id, "中身を変える");
		return;
	}
	if ( q.op != 5 ) {				/* SHC_Q_SELECT changes nothing */
		char	*j = th_attr(&q.obj, "tessronos.window.shows");
		TH_UUID	s;

		if ( j != nullptr && strlen(j) == 38 && j[0] == '"' ) {
			j[37] = '\0';
			if ( th_str_uuid(j + 1, &s) >= 0 ) th_log_op("中身を変えた", &s);
		}
		free(j);
	}
	a.GetReturnValue().Set(id);
}

static void n_needs( ARGS a )
{
	TH_UUID	u;

	if ( arg_uuid(a, 0, &u, "needs") ) ret_str_free(a, th_needs(&u));
}

static const struct {
	const char		*name;
	v8::FunctionCallback	fn;
} natives[] = {
	{ "out", n_out }, { "say", n_say }, { "er", n_er },
	{ "kind", n_kind }, { "name", n_name }, { "attr", n_attr }, { "alive", n_alive },
	{ "read", n_read }, { "write", n_write }, { "recs", n_recs }, { "links", n_links },
	{ "find", n_find }, { "fixed", n_fixed }, { "copy", n_copy }, { "create", n_create }, { "del", n_del },
	{ "watch", n_watch }, { "unwatch", n_unwatch }, { "evname", n_evname },
	{ "devOpen", n_dev_open }, { "devRead", n_dev_read }, { "devClose", n_dev_close }, { "hid", n_hid },
	{ "winFind", n_win_find }, { "winClose", n_win_close }, { "winShowing", n_win_showing },
	{ "partFind", n_part_find }, { "partGet", n_part_get }, { "partPush", n_part_push },
	{ "panelFind", n_panel_find }, { "partLookup", n_part_lookup }, { "menuCode", n_menu_code },
	{ "partChoose", n_part_choose }, { "partText", n_part_text },
	{ "partWatch", n_part_watch }, { "partUnwatch", n_part_unwatch },
	{ "funcAdd", n_func_add }, { "funcDel", n_func_del }, { "funcTake", n_func_take },
	{ "funcText", n_func_text }, { "funcEnd", n_func_end },
	{ "peek", n_peek }, { "open", n_open }, { "msg", n_msg }, { "ask", n_ask },
	{ "timer", n_timer }, { "untimer", n_untimer }, { "utf8", n_utf8 }, { "bytes", n_bytes },
	{ "routeSave", n_route_save },
	{ "jobStart", n_job_start }, { "jobTake", n_job_take }, { "jobStop", n_job_stop },
	{ "erName", n_er_name }, { "erClass", n_er_class },
	{ "devs", n_devs }, { "sndVol", n_snd_vol }, { "sndSetVol", n_snd_set_vol }, { "sealDevice", n_seal_dev },
	{ "shcOpen", n_shc_open }, { "shcClose", n_shc_close }, { "shcHead", n_shc_head }, { "shcElem", n_shc_elem },
	{ "shcFind", n_shc_find }, { "shcChanged", n_shc_changed }, { "shcText", n_shc_text },
	{ "shcWatch", n_shc_watch }, { "place", n_place }, { "needs", n_needs },
	{ "unplace", n_unplace }, { "shcAsk", n_shc_ask },
	{ "funcCall", n_func_call }, { "funcTarget", n_func_target }, { "funcObj", n_func_obj },
	{ "funcObjRead", n_func_obj_read }, { "funcObjWrite", n_func_obj_write }, { "funcStep", n_func_step },
	{ "textDecode", n_text_decode }, { "textEncode", n_text_encode },
	{ "users", n_users }, { "fileCreate", n_file_create }, { "userBox", n_user_box },
	{ "spawn", n_spawn }, { "spawnWait", n_spawn_wait }, { "spawnStop", n_spawn_stop },
	{ "logShow", n_log_show },
};

/* ---------------------------------------------------------------- what went wrong */

/*
 * An exception as words, with the line of the script it came from: the
 * first place of its stack in a script, past the runtime's own
 * (tacl_rt.js, the btron: modules) that made an error a call answered
 */
static std::string why( v8::Local<v8::Context> ctx, v8::Local<v8::Value> e )
{
	std::string		s = str(e), name;
	v8::Local<v8::StackTrace> st = v8::Exception::GetStackTrace(e);
	int			line = 0;

	if ( s.empty() ) s = "?";
	if ( !st.IsEmpty() ) {
		for ( int i = 0; i < st->GetFrameCount() && line == 0; i++ ) {
			v8::Local<v8::StackFrame>	f = st->GetFrame(iso, (uint32_t)i);
			std::string			n = f->GetScriptName().IsEmpty() ? std::string() : str(f->GetScriptName());

			if ( n == "tacl_rt.js" || n.compare(0, 6, "btron:") == 0 ) continue;
			line = f->GetLineNumber();
			name = n;
		}
	}
	/* an import that failed: the line of the script that asked for it (resolve) */
	if ( line == 0 && e->IsObject() ) {
		v8::Local<v8::Value>	w;

		if ( e.As<v8::Object>()->Get(ctx, S("taclWhere")).ToLocal(&w) && w->IsString() ) {
			return s + " (" + str(w) + "行)";
		}
	}
	if ( line == 0 ) {
		v8::Local<v8::Message>	m = v8::Exception::CreateMessage(iso, e);

		line = m.IsEmpty() ? 0 : m->GetLineNumber(ctx).FromMaybe(0);
		name = m.IsEmpty() ? std::string() : str(m->GetScriptResourceName());
		/* where the runtime made it is no line of the person's */
		if ( name == "tacl_rt.js" || name.compare(0, 6, "btron:") == 0 ) line = 0;
	}
	if ( line > 0 ) s += " (" + ( name.empty() ? std::string("台本") : name ) + " " + std::to_string(line) + "行)";
	return s;
}

/* ---------------------------------------------------------------- the modules */

static v8::MaybeLocal<v8::Module> compile( const std::string &src, const std::string &name )
{
	v8::ScriptOrigin	origin(S(name.c_str()), 0, 0, false, -1, v8::Local<v8::Value>(), false, false, true);
	v8::ScriptCompiler::Source source(S(src.data(), (long)src.size()), origin);

	return v8::ScriptCompiler::CompileModule(iso, &source);
}

/* One of the btron: modules: the members of __btron[name], and the whole of it as the default */
static v8::MaybeLocal<v8::Module> builtin( v8::Local<v8::Context> ctx, const std::string &name )
{
	v8::Local<v8::Value>	b, m;
	v8::Local<v8::Array>	keys;
	std::string		src;

	if ( !ctx->Global()->Get(ctx, S("__btron")).ToLocal(&b) || !b->IsObject()
	  || !b.As<v8::Object>()->Get(ctx, S(name.c_str())).ToLocal(&m) || !m->IsObject()
	  || !m.As<v8::Object>()->GetOwnPropertyNames(ctx).ToLocal(&keys) ) {
		fail(th_err_code("E_NOEXS"), ( "モジュール「btron:" + name + "」はありません" ).c_str());
		return v8::MaybeLocal<v8::Module>();
	}
	src = "const m = globalThis.__btron[\"" + name + "\"];";
	for ( uint32_t i = 0; i < keys->Length(); i++ ) {
		v8::Local<v8::Value>	k;

		if ( !keys->Get(ctx, i).ToLocal(&k) ) continue;
		std::string	ks = str(k);

		src += "export const " + ks + " = m[\"" + ks + "\"];";
	}
	src += "export default m;";
	return compile(src, "btron:" + name);
}

static std::map<int, std::string>			g_modname;	/* a module's identity -> its object's name */
static std::string					g_main;		/* the main script's module name */

/* What the script object declares it needs, as names */
static std::set<std::string> needs_of( const TH_UUID &u )
{
	std::set<std::string>	r;
	char			*n = th_needs(&u);
	std::string		s = ( n != nullptr ) ? n : "";
	size_t			at = 0;

	free(n);
	while ( at < s.size() ) {
		size_t	c = s.find(',', at);

		if ( c == std::string::npos ) c = s.size();
		if ( c > at ) r.insert(s.substr(at, c - at));
		at = c + 1;
	}
	return r;
}

/* A script's module out of its object, its links $v(n) */
static v8::MaybeLocal<v8::Module> script_module( const TH_UUID &u, int *p_er )
{
	TH_SRC		s;
	std::string	src = "const $v = globalThis.__taclV([";
	char		us[40], *name;
	int		er = th_load(&u, &s);

	*p_er = er;
	if ( er < 0 ) {
		fail(er, "台本を読む");
		return v8::MaybeLocal<v8::Module>();
	}
	reach_add(u);
	for ( int i = 0; i < s.nlinks; i++ ) {
		reach_add(s.links[i]);
		th_uuid_str(&s.links[i], us);
		src += ( i > 0 ? ",\"" : "\"" ) + std::string(us) + "\"";
	}
	src += "]);";
	src.append(s.src != nullptr ? s.src : "", (size_t)s.len);
	th_src_free(&s);
	name = th_name(&u);
	std::string	nm = ( name != nullptr ) ? name : "台本";

	free(name);
	return compile(src, nm);
}

static v8::MaybeLocal<v8::Module> module_of( v8::Local<v8::Context> ctx, const std::string &spec )
{
	auto	it = g_mods.find(spec);

	if ( it != g_mods.end() ) return it->second.Get(iso);
	v8::MaybeLocal<v8::Module>	m;

	if ( spec.compare(0, 6, "btron:") == 0 ) {
		m = builtin(ctx, spec.substr(6));
	} else if ( spec.compare(0, 9, "tacl:obj:") == 0 && spec.size() == 9 + 36 ) {
		TH_UUID	u;
		int	er = 0;

		if ( th_str_uuid(spec.c_str() + 9, &u) < 0 ) {
			fail(th_err_code("E_PAR"), "import");
			return v8::MaybeLocal<v8::Module>();
		}
		if ( spec != g_main ) {
			/* a script imported may need no leave the main one does not declare: the run's is their union */
			for ( auto &n : needs_of(u) ) {
				if ( g_needs.count(n) != 0 ) continue;
				char	*nm = th_name(&u);
				std::string	w = std::string("import した台本「") + ( nm != nullptr ? nm : "?" ) + "」は「" + n
						    + "」の許可を要りますが、主の台本は宣言していません(tessronos.tacl.needs)";

				free(nm);
				fail(th_err_code("E_OACV"), w.c_str());
				return v8::MaybeLocal<v8::Module>();
			}
		}
		m = script_module(u, &er);
		v8::Local<v8::Module>	l;
		char			*nm = th_name(&u);

		if ( m.ToLocal(&l) ) g_modname[l->GetIdentityHash()] = ( nm != nullptr ) ? nm : "台本";
		free(nm);
	} else {
		fail(th_err_code("E_PAR"), ( "import \"" + spec + "\": モジュールは仮身で指してください" ).c_str());
		return v8::MaybeLocal<v8::Module>();
	}
	v8::Local<v8::Module>	l;

	if ( m.ToLocal(&l) ) g_mods[spec].Reset(iso, l);
	return m;
}

/* The line of referrer that asks for spec: "<name> <line>", "" when it is not found */
static std::string where_asked( v8::Local<v8::Context> ctx, v8::Local<v8::Module> referrer, const std::string &spec )
{
	v8::Local<v8::FixedArray>	reqs = referrer->GetModuleRequests();
	auto				it = g_modname.find(referrer->GetIdentityHash());

	(void)ctx;

	for ( int i = 0; i < reqs->Length(); i++ ) {
		v8::Local<v8::ModuleRequest>	r = reqs->Get(i).As<v8::ModuleRequest>();

		if ( str(r->GetSpecifier()) != spec ) continue;
		int	line = referrer->SourceOffsetToLocation(r->GetSourceOffset()).GetLineNumber() + 1;

		return ( it != g_modname.end() ? it->second : std::string("台本") ) + " " + std::to_string(line);
	}
	return std::string();
}

static v8::MaybeLocal<v8::Module> resolve( v8::Local<v8::Context> ctx, v8::Local<v8::String> spec,
					   v8::Local<v8::FixedArray> attrs, v8::Local<v8::Module> referrer )
{
	v8::TryCatch			tc(iso);
	std::string			sp = str(spec);
	v8::MaybeLocal<v8::Module>	m = module_of(ctx, sp);

	(void)attrs;
	if ( m.IsEmpty() && tc.HasCaught() && !tc.HasTerminated() ) {
		v8::Local<v8::Value>	e = tc.Exception();
		v8::Local<v8::Message>	msg = v8::Exception::CreateMessage(iso, e);
		std::string		in = msg.IsEmpty() ? std::string() : str(msg->GetScriptResourceName());

		/* an error the runtime made has no line of a script: the import's is given it */
		if ( e->IsObject() && ( in.empty() || in == "tacl_rt.js" || in.compare(0, 6, "btron:") == 0 ) ) {
			std::string	w = where_asked(ctx, referrer, sp);

			if ( !w.empty() ) (void)e.As<v8::Object>()->Set(ctx, S("taclWhere"), S(w.c_str()));
		}
		tc.ReThrow();
	}
	return m;
}

/* import(): the module read, instantiated and evaluated, its namespace when it is done (__taclDyn) */
static v8::MaybeLocal<v8::Promise> dyn_import( v8::Local<v8::Context> ctx, v8::Local<v8::Data> opts,
					       v8::Local<v8::Value> res, v8::Local<v8::String> spec,
					       v8::Local<v8::FixedArray> attrs )
{
	v8::Local<v8::Promise::Resolver>	r;
	v8::Local<v8::Module>			m;
	v8::Local<v8::Value>			ev, p;

	(void)opts;
	(void)res;
	(void)attrs;
	if ( !v8::Promise::Resolver::New(ctx).ToLocal(&r) ) return v8::MaybeLocal<v8::Promise>();
	{
		v8::TryCatch	tc(iso);

		if ( module_of(ctx, str(spec)).ToLocal(&m) && m->InstantiateModule(ctx, resolve).FromMaybe(false)
		  && m->Evaluate(ctx).ToLocal(&ev) ) {
			v8::Local<v8::Value>	argv[2] = { ev, m->GetModuleNamespace() };
			v8::Local<v8::Value>	f;

			if ( ctx->Global()->Get(ctx, S("__taclDyn")).ToLocal(&f) && f->IsFunction()
			  && f.As<v8::Function>()->Call(ctx, v8::Undefined(iso), 2, argv).ToLocal(&p) ) {
				(void)r->Resolve(ctx, p);
				return r->GetPromise();
			}
		}
		if ( tc.HasTerminated() ) {
			tc.ReThrow();
			return v8::MaybeLocal<v8::Promise>();
		}
		(void)r->Reject(ctx, tc.HasCaught() ? tc.Exception() : v8::Exception::Error(S("import")).As<v8::Value>());
	}
	return r->GetPromise();
}

/* ---------------------------------------------------------------- the run */

static v8::Local<v8::Function> fn_of( v8::Local<v8::Context> ctx, const char *name )
{
	v8::Local<v8::Value>	v;

	if ( ctx->Global()->Get(ctx, S(name)).ToLocal(&v) && v->IsFunction() ) return v.As<v8::Function>();
	return v8::Local<v8::Function>();
}

static void set( v8::Local<v8::Context> ctx, v8::Local<v8::Object> o, const char *k, v8::Local<v8::Value> v )
{
	(void)o->Set(ctx, S(k), v);
}

static v8::Local<v8::Value> opt_str( const char *s )
{
	return ( s != nullptr ) ? S(s).As<v8::Value>() : v8::Null(iso).As<v8::Value>();
}

/* The time until the next timer, at most TICK_MS */
static int next_wait( void )
{
	long long	now = th_now_ms(), at = now + TICK_MS;

	for ( auto &t : g_timers ) {
		if ( t.second < at ) at = t.second;
	}
	return ( at <= now ) ? 0 : (int)( at - now );
}

static void fire_timers( v8::Local<v8::Context> ctx )
{
	long long		now = th_now_ms();
	std::vector<int>	due;

	for ( auto &t : g_timers ) {
		if ( t.second <= now ) due.push_back(t.first);
	}
	for ( int id : due ) {
		if ( g_terminated ) return;
		g_timers.erase(id);
		v8::Local<v8::Value>	argv[1] = { v8::Integer::New(iso, id) };
		v8::TryCatch		tc(iso);
		InJS			in;

		(void)g_timer.Get(iso)->Call(ctx, v8::Undefined(iso), 1, argv);
		if ( tc.HasCaught() && !tc.HasTerminated() ) th_say(( "タイマー: " + why(ctx, tc.Exception()) ).c_str());
	}
}

static void give_event( v8::Local<v8::Context> ctx, const TH_EV &ev )
{
	v8::Local<v8::Value>	argv[10] = {
		v8::Integer::New(iso, ev.kind), v8::Integer::New(iso, ev.type), v8::Integer::NewFromUnsigned(iso, ev.tag),
		v8::Integer::NewFromUnsigned(iso, ev.event), v8::Integer::New(iso, ev.code), v8::Integer::New(iso, ev.x),
		v8::Integer::New(iso, ev.y), v8::Integer::NewFromUnsigned(iso, ev.serial), v8::Integer::New(iso, ev.call),
		uuid_val(ev.obj) };
	v8::TryCatch		tc(iso);
	InJS			in;

	(void)g_event.Get(iso)->Call(ctx, v8::Undefined(iso), 10, argv);
	if ( tc.HasCaught() && !tc.HasTerminated() ) th_say(( "知らせ: " + why(ctx, tc.Exception()) ).c_str());
}

static int busy( v8::Local<v8::Context> ctx )
{
	v8::Local<v8::Value>	r;
	InJS			in;

	if ( !g_busy.Get(iso)->Call(ctx, v8::Undefined(iso), 0, nullptr).ToLocal(&r) ) return 0;
	return r->Int32Value(ctx).FromMaybe(0);
}

static int start_v8( void )
{
	static const char	flags[] = "--single-threaded --stack-size=900";
	char			zone[64];

	/*
	 * The scripts' Date in the system's time zone: V8 asks ICU, whose
	 * default zone is the IANA name in TZ, read once when it is first wanted
	 */
	if ( th_zone(zone, sizeof(zone)) > 0 ) setenv("TZ", zone, 1);
	v8::V8::SetFlagsFromString(flags, sizeof(flags) - 1);
	v8::V8::InitializeICU();
	platform = v8::platform::NewSingleThreadedDefaultPlatform();
	v8::V8::InitializePlatform(platform.get());
	v8::V8::Initialize();

	v8::Isolate::CreateParams	params;

	allocator = v8::ArrayBuffer::Allocator::NewDefaultAllocator();
	params.array_buffer_allocator = allocator;
	iso = v8::Isolate::New(params);
	if ( iso == nullptr ) return -1;
	held = new v8::Locker(iso);		/* taken once, kept to the end */
	iso->SetMicrotasksPolicy(v8::MicrotasksPolicy::kExplicit);
	iso->SetCaptureStackTraceForUncaughtExceptions(true, 16);	/* where an error came from (why) */
	iso->SetHostImportModuleDynamicallyCallback(dyn_import);	/* import(): modules by links, as import */
	return 0;
}

static void end_v8( void )
{
	g_mods.clear();
	g_modname.clear();
	g_mkerr.Reset();
	g_event.Reset();
	g_timer.Reset();
	g_abort.Reset();
	g_busy.Reset();
	g_ctx.Reset();
	delete held;
	held = nullptr;
	iso->Dispose();
	iso = nullptr;
	delete allocator;
	v8::V8::Dispose();
	v8::V8::DisposePlatform();
}

/* The script run in the context made: what the process ends with */
static int run_in( v8::Local<v8::Context> ctx, TH_RUN *r )
{
	char	us[40];

	/* the program's calls, then the script's surroundings made of them */
	{
		v8::Local<v8::Object>	h = v8::Object::New(iso);

		for ( auto &n : natives ) {
			v8::Local<v8::Function>	f;

			if ( v8::FunctionTemplate::New(iso, n.fn)->GetFunction(ctx).ToLocal(&f) ) set(ctx, h, n.name, f);
		}
		set(ctx, ctx->Global(), "__h", h);
	}
	{
		v8::TryCatch		tc(iso);
		v8::Local<v8::Script>	sc;
		v8::Local<v8::Value>	v;
		v8::ScriptOrigin	origin(S("tacl_rt.js"));
		InJS			in;

		if ( !v8::Script::Compile(ctx, S(tacl_js_rt, (long)( tacl_js_rt_end - tacl_js_rt )), &origin).ToLocal(&sc)
		  || !sc->Run(ctx).ToLocal(&v) ) {
			th_out(( "tacl_rt.js: " + why(ctx, tc.Exception()) ).c_str());
			return 2;
		}
	}
	g_mkerr.Reset(iso, fn_of(ctx, "__taclError"));
	g_event.Reset(iso, fn_of(ctx, "__taclEvent"));
	g_timer.Reset(iso, fn_of(ctx, "__taclTimer"));
	g_abort.Reset(iso, fn_of(ctx, "__taclAbort"));
	g_busy.Reset(iso, fn_of(ctx, "__taclBusy"));

	/* what the script is given: tacl */
	{
		v8::Local<v8::Object>	i = v8::Object::New(iso);
		char			*needs = th_needs(&r->script);
		v8::TryCatch		tc(iso);
		v8::Local<v8::Value>	argv[1] = { i };
		InJS			in;

		set(ctx, i, "mode", v8::Integer::New(iso, r->mode));
		set(ctx, i, "script", uuid_val(r->script));
		set(ctx, i, "target", r->has_target ? uuid_val(r->target) : v8::Null(iso).As<v8::Value>());
		set(ctx, i, "targetWin", v8::Boolean::New(iso, r->target_win != 0));
		set(ctx, i, "subject", r->has_subject ? uuid_val(r->subject) : v8::Null(iso).As<v8::Value>());
		set(ctx, i, "args", opt_str(r->args));
		set(ctx, i, "saved", opt_str(r->saved));
		set(ctx, i, "needs", S(needs != nullptr ? needs : ""));
		g_needs = needs_of(r->script);		/* what the scripts it imports may need (module_of) */
		g_object = g_needs.count("object") != 0;
		g_edit = g_needs.count("edit") != 0;
		g_objread = g_needs.count("objread") != 0 || g_object;
		reach_add(r->script);
		if ( r->has_target ) reach_add(r->target);
		if ( r->has_subject ) reach_add(r->subject);
		g_mine = g_reach;
		if ( r->has_target && r->target_win ) {
			/* the object the window given shows: its metadata's string, "UUID" */
			char	*j = th_attr(&r->target, "tessronos.window.shows");
			TH_UUID	w;

			if ( j != nullptr && strlen(j) == 38 && j[0] == '"' ) {
				j[37] = '\0';
				if ( th_str_uuid(j + 1, &w) >= 0 ) {
					char	ws[40];

					reach_add(w);
					th_uuid_str(&w, ws);
					g_mine.insert(ws);
				}
			}
			free(j);
		}
		th_uuid_str(&r->script, us);
		g_main = std::string("tacl:obj:") + us;
		/* the leave its 付箋 keeps, or the person asked for it (tacl_host.c th_seal_check) */
		int			leave = th_seal_check(r, needs);

		free(needs);
		if ( fn_of(ctx, "__taclInit")->Call(ctx, v8::Undefined(iso), 1, argv).IsEmpty() ) {
			th_say(( "tacl: " + why(ctx, tc.Exception()) ).c_str());
			return 1;
		}
		if ( leave < 0 ) {
			/* refused: the run ends with DeniedError before the script is read */
			v8::Local<v8::Value>	ev[4] = { v8::Integer::New(iso, th_err_class(leave)), v8::Integer::New(iso, leave),
							  S(th_err_name(leave)), S("台本の実行は許可されませんでした") };
			v8::Local<v8::Value>	e;
			std::string		w;

			if ( g_mkerr.IsEmpty() || !g_mkerr.Get(iso)->Call(ctx, v8::Undefined(iso), 4, ev).ToLocal(&e) ) {
				w = "DeniedError: 台本の実行は許可されませんでした";
			} else {
				w = why(ctx, e);
			}
			th_say(( "エラー: " + w ).c_str());
			r->error = strdup(w.c_str());
			return 1;
		}
	}

	/*
	 * The process shut out of what the script does not declare, before a
	 * line of it is read: what it imports declares no more than it does
	 * (module_of), so that its declaration is the whole run's (11.35.3)
	 */
	bool	net = false, spawn = false;

	for ( auto &n : g_needs ) {
		if ( n.compare(0, 7, "network") == 0 ) net = true;	/* network, network:<host>, network:local */
		if ( n.compare(0, 6, "spawn:") == 0 ) spawn = true;
	}
	if ( th_sandbox(net, g_needs.count("device") != 0, spawn) < 0 ) {
		th_say("エラー: 台本のプロセスを制限できません");
		r->error = strdup("台本のプロセスを制限できません");
		return 2;
	}

	/* the script's module read, its imports with it, and evaluated */
	v8::Local<v8::Promise>	done;
	{
		v8::TryCatch		tc(iso);
		v8::Local<v8::Module>	m;
		v8::Local<v8::Promise>	ev;
		v8::Local<v8::Value>	p;
		InJS			in;

		th_uuid_str(&r->script, us);
		if ( !module_of(ctx, std::string("tacl:obj:") + us).ToLocal(&m) ) {
			std::string	w = tc.HasCaught() ? why(ctx, tc.Exception()) : std::string("?");

			th_say(( "読めません: " + w ).c_str());
			r->error = strdup(w.c_str());
			return 2;
		}
		if ( !m->InstantiateModule(ctx, resolve).FromMaybe(false) || !m->Evaluate(ctx).ToLocal(&p) || !p->IsPromise() ) {
			if ( g_terminated || tc.HasTerminated() ) {
				/* stopped while the module's own lines ran, before they came to an await */
				iso->CancelTerminateExecution();
				th_say("止めました");
				r->error = strdup("止めました");
				return 3;
			}
			std::string	w = tc.HasCaught() ? why(ctx, tc.Exception()) : std::string("?");

			th_say(( "エラー: " + w ).c_str());
			r->error = strdup(w.c_str());
			return 1;
		}
		ev = p.As<v8::Promise>();
		v8::Local<v8::Value>	argv[4] = { ev, m->GetModuleNamespace(), v8::Integer::New(iso, r->mode),
						    S(r->fn != nullptr ? r->fn : "") };

		if ( !fn_of(ctx, "__taclRun")->Call(ctx, v8::Undefined(iso), 4, argv).ToLocal(&p) || !p->IsPromise() ) {
			std::string	w = tc.HasCaught() ? why(ctx, tc.Exception()) : std::string("?");

			th_say(( "エラー: " + w ).c_str());
			r->error = strdup(w.c_str());
			return 1;
		}
		done = p.As<v8::Promise>();
	}

	/* the loop */
	bool	aborted = false;

	for ( ;; ) {
		v8::HandleScope	hs(iso);
		TH_EV		ev;

		{
			InJS	in;

			iso->PerformMicrotaskCheckpoint();
		}
		if ( g_terminated ) break;
		if ( done->State() == v8::Promise::kRejected ) break;
		if ( done->State() == v8::Promise::kFulfilled && busy(ctx) == 0 ) break;
		if ( th_abort_flag && !aborted ) {
			v8::TryCatch	tc(iso);
			InJS		in;

			aborted = true;
			(void)g_abort.Get(iso)->Call(ctx, v8::Undefined(iso), 0, nullptr);
			continue;
		}
		if ( th_wait(next_wait(), &ev) ) {
			if ( ev.kind == TH_K_TL || ev.kind == TH_K_OBJ || ev.kind == TH_K_JOB ) give_event(ctx, ev);
		}
		fire_timers(ctx);
	}

	if ( g_terminated ) {
		iso->CancelTerminateExecution();
		th_say("止めました");
		r->error = strdup("止めました");
		return 3;
	}
	if ( done->State() == v8::Promise::kRejected ) {
		std::string	w = why(ctx, done->Result());

		th_say(( "エラー: " + w ).c_str());
		r->error = strdup(w.c_str());
		return aborted ? 3 : 1;
	}
	std::string	res = ( done->State() == v8::Promise::kFulfilled ) ? str(done->Result()) : std::string("null");

	th_say(( "result " + res ).c_str());
	r->result = strdup(res.c_str());
	return 0;
}

extern "C" int tj_run( TH_RUN *r )
{
	int	rc;

	g_run = r;
	if ( start_v8() < 0 ) {
		th_out("V8 cannot be started");
		return 2;
	}
	{
		v8::Isolate::Scope	is(iso);
		v8::HandleScope		hs(iso);
		v8::Local<v8::Context>	ctx = v8::Context::New(iso);
		v8::Context::Scope	cs(ctx);

		g_ctx.Reset(iso, ctx);
		rc = run_in(ctx, r);
	}
	end_v8();
	return rc;
}
