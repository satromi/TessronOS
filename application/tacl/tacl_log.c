/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_log.c
 *	TACL: the log of the runs of the person's scripts
 *	(docs/design/11-desktop.md 11.35.7)
 *
 *	One object of the person's, 「TACLの実行記録」, linked from their own
 *	object in USERS as of the kind USRES_K_TACL_LOG (ob_fnd_usr): owned
 *	by the person and read and written by them alone (rw-------, no
 *	access control list). It is made by the first run that finds none.
 *
 *	  record 0  OB_RT_TAD      the runs as a text, the newest first,
 *	                           for the person to read in 基本文章編集;
 *	                           made again from record 1 at each write
 *	  record 1  OB_RT_SYSDATA  the runs, one JSON object a line, the
 *	                           oldest first: what is kept
 *
 *	A run is written twice: as it starts (once its leave is known, its
 *	result "running"), and as it ends, the line of the same id replaced.
 *	A run whose process went down between the two stays "running": its
 *	end not known. Each write keeps the others out (OB_O_EXCL) while it
 *	reads record 1, changes it and writes both records, so that runs at
 *	once do not lose each other's lines.
 *
 *	The oldest lines go while record 1 is longer than maxBytes, and
 *	those older than keepDays (0: kept whatever their age); the newest
 *	line stays whatever its length. Both are the object's metadata
 *	(tessronos.tacl.log), set by the person (tacl --log at the console).
 *
 *	Only this file writes it. The script's own calls are refused on it
 *	and on the person's own object that links to it (th_log_guard), so
 *	that a script can neither write the log nor take it away.
 */

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/sysdef.h>
#include <ts/tacl.h>
#include "route_int.h"
#include "tacl_host.h"

#define LOG_NAME	"TACLの実行記録"
/*
 * The program the log opens with: named in its applist, so that the
 * desktop, which runs as the system and cannot read the person's
 * rw------- records to find their kind, opens it in 基本文章編集 by a
 * double click and by 〈実行記録を開く〉 alike
 */
#define LOG_APPLIST	"{\"basic-text-editor\":{\"name\":\"基本文章編集\",\"defaultOpen\":true}}"
#define LOG_MAX_DFLT	( 1024 * 1024 )		/* bytes of record 1 kept by default */
#define LOG_DAYS_DFLT	0			/* days kept by default: no limit of age */
#define BUSY_TRIES	200			/* tenths of a second another writer is waited for */
#define DAY_MS		( 86400ULL * 1000ULL )

typedef struct {
	char	*op;
	TS_UUID	u;
	char	*name;
	long	n;
} LOGOP;

/* A program the script started: what it wrote, as JSON strings joined by commas */
typedef struct {
	char	*name;
	TS_UUID	u;
	char	*args;
	RTBUF	out;
	int	nout;
	int	ended, code;
} LOGPROG;

static struct {
	int	on;			/* the run is logged */
	TS_UUID	log, own;
	int	have_own;
	char	id[48];
	UD	start, end;
	TS_UUID	script;
	char	*name;
	char	*via, *from;
	char	*hash;
	char	*needs;
	char	*leave;
	LOGOP	*ops;
	int	nops, capops;
	LOGPROG	*progs;
	int	nprogs, capprogs;
	char	*result;
	char	*error;
	int	begun;			/* the starting line was written */
	int	show;			/* to be opened for the person once the run's end is written (th_log_show) */
} L;

static char *dup_or( const char *s, const char *dflt )
{
	return strdup(( s != NULL ) ? s : dflt);
}

static void set_str( char **p, const char *s )
{
	free(*p);
	*p = dup_or(s, "");
}

/* ---------------------------------------------------------------- the object */

static ER make_log( TS_UUID *p_u )
{
	static CONST char	text[] =
		"<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<p>TACLの実行記録です。まだ記録はありません。</p>\n"
		"</document>\n</tad>\n";
	char		meta[512];
	T_OBCRD		me;
	T_OBPRT		prt;
	T_OBCRE		cr;
	INT		recno = -1;
	SZ		asz = 0;
	ID		key;
	ER		er;

	if ( ob_get_crd(&me) < E_OK ) return E_SYS;
	snprintf(meta, sizeof(meta),
		 "{\"name\":\"" LOG_NAME "\",\"relationship\":[],\"linktype\":false,\"refCount\":0,"
		 "\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":" LOG_APPLIST ","
		 "\"tessronos\":{\"tacl\":{\"log\":{\"maxBytes\":%d,\"keepDays\":%d}},"
		 "\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}", LOG_MAX_DFLT, LOG_DAYS_DFLT);
	memset(&prt, 0, sizeof(prt));
	prt.owner = me.user;
	if ( me.ngrp > 0 ) prt.group = me.grp[0];
	prt.mode = 0600;
	memset(&cr, 0, sizeof(cr));
	cr.type = OB_T_STORAGE;
	cr.sub = OB_S_FILE;
	cr.json = (CONST UB *)meta;
	cr.jsonsz = (SZ)strlen(meta);
	cr.prt = &prt;
	if ( L.have_own ) cr.near = L.own;
	er = ob_cre_obj(&cr, p_u);
	if ( er < E_OK ) return er;
	key = ob_opn_obj(p_u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
	er = ( key > 0 ) ? E_OK : ( key < 0 ) ? (ER)key : E_SYS;
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
	if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, text, (SZ)strlen(text), &asz);
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_SYSDATA, 0, &recno);
	if ( key > 0 ) ob_cls_obj(key);
	/* held until the person's own object links to it */
	if ( er >= E_OK ) er = ob_lnk_obj(p_u);
	if ( er >= E_OK ) {
		er = ob_put_usr(USRES_K_TACL_LOG, p_u);
		(void)ob_unl_obj(p_u);
	}
	if ( er < E_OK ) (void)ob_del_obj(p_u);
	return er;
}

/* A log made before its applist named its program: LOG_APPLIST put in place of the empty one */
static void log_applist( const TS_UUID *u )
{
	ID	key = ob_opn_obj(u, OB_OP_ATRRD | OB_OP_ATRWR);
	UB	*j = NULL;
	T_JSON	root, al;
	RTBUF	b;
	INT	at, n;

	if ( key <= 0 ) return;
	n = ob_atr_read(key, 0, &j);
	if ( n > 0 && j != NULL && js_parse(j, n, &root) >= E_OK && js_get(&root, "applist", &al) >= E_OK
	  && js_type(&al) == JS_OBJECT && js_count(&al) == 0 ) {
		at = (INT)( al.s - j );
		memset(&b, 0, sizeof(b));
		rt_buf_add(&b, (const char *)j, at);
		rt_buf_str(&b, LOG_APPLIST);
		rt_buf_add(&b, (const char *)j + at + al.len, n - at - al.len);
		if ( !b.bad ) (void)ob_set_atr(key, (CONST UB *)b.s, (SZ)b.n);
		rt_buf_free(&b);
	}
	free(j);
	ob_cls_obj(key);
}

/* The person's log, made when there is none: E_PAR the system, which has no own object */
static ER find_log( TS_UUID *p_u )
{
	ER	er = ob_fnd_usr(USRES_K_TACL_LOG, OB_USR_FIND, p_u);

	if ( er == E_NOEXS ) er = make_log(p_u);
	else if ( er >= E_OK ) log_applist(p_u);
	return er;
}

int th_log_object( TH_UUID *u )
{
	ER	er = find_log((TS_UUID *)u);

	return ( er < E_OK ) ? er : E_OK;
}

/*
 * The log of this run to be opened for the person to read, as a double
 * click opens it: in 基本文章編集, which its applist names. It is opened
 * by th_log_end, after the run's end is written: each write holds the
 * log alone (OB_O_EXCL) while it reads and writes both records, and the
 * program opening it at the same time could not read it. The script is
 * not given its UUID; E_NOEXS when the run is not logged.
 */
int th_log_show( void )
{
	if ( !L.on ) return E_NOEXS;
	L.show = 1;
	th_out("log: to be opened for the person once the run's end is written");
	return E_OK;
}

static int same( const TS_UUID *a, const TS_UUID *b )
{
	return memcmp(a, b, sizeof(*a)) == 0;
}

int th_log_guard( const TH_UUID *u )
{
	if ( !L.on || u == NULL ) return E_OK;
	if ( same((CONST TS_UUID *)u, &L.log) || ( L.have_own && same((CONST TS_UUID *)u, &L.own) ) ) return E_OACV;
	return E_OK;
}

int th_log_guard_win( const TH_UUID *win )
{
	char	*j;
	TH_UUID	w;
	int	er = E_OK;

	if ( !L.on || win == NULL ) return E_OK;
	if ( th_log_guard(win) < E_OK ) return E_OACV;
	j = th_attr(win, "tessronos.window.shows");
	if ( j != NULL && strlen(j) == 38 && j[0] == '"' ) {
		j[37] = 0;
		if ( th_str_uuid(j + 1, &w) >= E_OK ) er = th_log_guard(&w);
	}
	free(j);
	return er;
}

/* ---------------------------------------------------------------- what the run did */

void th_log_via( const char *via, const char *from )
{
	set_str(&L.via, via);
	set_str(&L.from, from);
}

void th_log_begin( const TH_RUN *r )
{
	TS_UUID	u;
	char	*n;

	memset(&u, 0, sizeof(u));
	L.start = rt_now();
	L.script = *(CONST TS_UUID *)&r->script;
	snprintf(L.id, sizeof(L.id), "%d-%llu", (int)ts_get_pid(), (unsigned long long)L.start);
	n = th_name(&r->script);
	set_str(&L.name, n);
	free(n);
	if ( L.via == NULL ) {
		static const char	*const vias[] = { "", "once", "stick", "step", "func" };

		set_str(&L.via, ( r->mode >= 1 && r->mode <= 4 ) ? vias[r->mode] : "");
	}
	if ( r->mode == TH_RUN_STEP ) {
		char	rs[40], f[96];

		th_uuid_str(&r->route, rs);
		snprintf(f, sizeof(f), "%s %d", rs, r->step);
		set_str(&L.from, f);
	}
	L.have_own = ( ob_fnd_usr(NULL, OB_USR_FIND, &L.own) >= E_OK );
	if ( find_log(&u) < E_OK ) {
		th_out("log: the person has no log of runs (the system's run)");
		return;
	}
	L.log = u;
	L.on = 1;
}

void th_log_leave( const char *hash, const char *needs, const char *how )
{
	if ( !L.on ) return;
	set_str(&L.hash, hash);
	set_str(&L.needs, needs);
	set_str(&L.leave, how);
	if ( !L.begun ) {
		L.begun = 1;
		(void)th_log_write();
	}
}

void th_log_op( const char *op, const TH_UUID *u )
{
	int	i;

	if ( !L.on || u == NULL ) return;
	for ( i = 0; i < L.nops; i++ ) {
		if ( strcmp(L.ops[i].op, op) == 0 && same(&L.ops[i].u, (CONST TS_UUID *)u) ) {
			L.ops[i].n++;
			return;
		}
	}
	if ( L.nops == L.capops ) {
		int	nc = ( L.capops == 0 ) ? 8 : L.capops * 2;
		LOGOP	*no = (LOGOP *)realloc(L.ops, sizeof(LOGOP) * (size_t)nc);

		if ( no == NULL ) return;
		L.ops = no;
		L.capops = nc;
	}
	L.ops[L.nops].op = strdup(op);
	L.ops[L.nops].u = *(CONST TS_UUID *)u;
	L.ops[L.nops].name = th_name(u);
	L.ops[L.nops].n = 1;
	if ( L.ops[L.nops].op == NULL ) return;
	L.nops++;
}

int th_log_prog( const char *name, const TH_UUID *u, const char *args )
{
	LOGPROG	*p;

	if ( !L.on ) return -1;
	if ( L.nprogs == L.capprogs ) {
		int	nc = ( L.capprogs == 0 ) ? 4 : L.capprogs * 2;
		LOGPROG	*np = (LOGPROG *)realloc(L.progs, sizeof(LOGPROG) * (size_t)nc);

		if ( np == NULL ) return -1;
		L.progs = np;
		L.capprogs = nc;
	}
	p = &L.progs[L.nprogs];
	memset(p, 0, sizeof(*p));
	p->name = strdup(name);
	p->args = strdup(args);
	p->u = *(CONST TS_UUID *)u;
	if ( p->name == NULL || p->args == NULL ) {
		free(p->name);
		free(p->args);
		return -1;
	}
	return L.nprogs++;
}

void th_log_prog_line( int n, const char *line )
{
	LOGPROG	*p;

	if ( !L.on || n < 0 || n >= L.nprogs ) return;
	p = &L.progs[n];
	if ( p->nout > 0 ) rt_buf_str(&p->out, ",");
	rt_buf_json(&p->out, line);
	p->nout++;
}

void th_log_prog_end( int n, int code )
{
	if ( !L.on || n < 0 || n >= L.nprogs || L.progs[n].ended ) return;
	L.progs[n].ended = 1;
	L.progs[n].code = code;
	/* written as each ends, so that what came of it stays when the run is cut short */
	(void)th_log_write();
}

void th_log_end( int rc, const char *result, const char *error )
{
	static const char	*const how[] = { "ok", "error", "failed", "stopped" };

	if ( !L.on ) return;
	L.end = rt_now();
	set_str(&L.result, ( rc >= 0 && rc <= 3 ) ? how[rc] : "failed");
	set_str(&L.error, ( rc == 0 ) ? NULL : error);
	(void)result;
	(void)th_log_write();
	if ( L.show ) {
		TH_UUID	proc;

		L.show = 0;
		if ( th_open((const TH_UUID *)&L.log, 0, &proc) < E_OK ) th_out("log: the log of runs cannot be opened for the person");
		else th_out("log: opened for the person, the run's end written");
	}
}

/* ---------------------------------------------------------------- the lines */

static void put_entry( RTBUF *b )
{
	char	t[24], us[40];
	int	i;

	rt_buf_str(b, "{\"id\":");
	rt_buf_json(b, L.id);
	rt_iso(L.start, t);
	rt_buf_fmt(b, ",\"start\":\"%s\"", t);
	if ( L.end != 0 ) {
		rt_iso(L.end, t);
		rt_buf_fmt(b, ",\"end\":\"%s\"", t);
	}
	rt_uuid_text(&L.script, us);
	rt_buf_fmt(b, ",\"script\":\"%s\",\"name\":", us);
	rt_buf_json(b, L.name != NULL ? L.name : "");
	rt_buf_str(b, ",\"hash\":");
	rt_buf_json(b, L.hash != NULL ? L.hash : "");
	rt_buf_str(b, ",\"via\":");
	rt_buf_json(b, L.via != NULL ? L.via : "");
	rt_buf_str(b, ",\"from\":");
	rt_buf_json(b, L.from != NULL ? L.from : "");
	rt_buf_str(b, ",\"needs\":");
	rt_buf_json(b, L.needs != NULL ? L.needs : "");
	rt_buf_str(b, ",\"leave\":");
	rt_buf_json(b, L.leave != NULL ? L.leave : "");
	rt_buf_str(b, ",\"ops\":[");
	for ( i = 0; i < L.nops; i++ ) {
		rt_uuid_text(&L.ops[i].u, us);
		rt_buf_fmt(b, "%s{\"op\":", i > 0 ? "," : "");
		rt_buf_json(b, L.ops[i].op);
		rt_buf_fmt(b, ",\"uuid\":\"%s\",\"name\":", us);
		rt_buf_json(b, L.ops[i].name != NULL ? L.ops[i].name : "");
		rt_buf_fmt(b, ",\"n\":%ld}", L.ops[i].n);
	}
	rt_buf_str(b, "],\"progs\":[");
	for ( i = 0; i < L.nprogs; i++ ) {
		rt_uuid_text(&L.progs[i].u, us);
		rt_buf_fmt(b, "%s{\"name\":", i > 0 ? "," : "");
		rt_buf_json(b, L.progs[i].name);
		rt_buf_fmt(b, ",\"uuid\":\"%s\",\"args\":", us);
		rt_buf_json(b, L.progs[i].args);
		if ( L.progs[i].ended ) rt_buf_fmt(b, ",\"code\":%d", L.progs[i].code);
		else rt_buf_str(b, ",\"code\":null");
		rt_buf_str(b, ",\"out\":[");
		if ( L.progs[i].out.s != NULL ) rt_buf_str(b, L.progs[i].out.s);
		rt_buf_str(b, "]}");
	}
	rt_buf_str(b, "],\"result\":");
	rt_buf_json(b, L.result != NULL ? L.result : "running");
	rt_buf_str(b, ",\"error\":");
	rt_buf_json(b, L.error != NULL ? L.error : "");
	rt_buf_str(b, "}\n");
}

/* A member of the metadata of the log read as a number, dflt when it has none */
static long meta_num( ID key, const char *path, long dflt )
{
	UB	b[32];
	SZ	asz = 0;

	if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b) - 1, &asz) < E_OK || asz <= 0 || asz >= (SZ)sizeof(b) ) {
		return dflt;
	}
	b[asz] = 0;
	return ( b[0] >= '0' && b[0] <= '9' ) ? strtol((const char *)b, NULL, 10) : dflt;
}

/* The date a line says it started, as rt_now's ms: 0 not read */
static UD line_start( const char *s, size_t n )
{
	const char	*p = strstr(s, "\"start\":\"");
	char		t[24];
	UD		ms = 0;

	if ( p == NULL || (size_t)( p - s ) >= n ) return 0;
	p += 9;
	memcpy(t, p, 20);
	t[20] = 0;
	return rt_time(t, &ms) ? ms : 0;
}

/* Whether the line is the run's own (its id) */
static int line_mine( const char *s, size_t n )
{
	char	want[64];
	size_t	w;

	snprintf(want, sizeof(want), "{\"id\":\"%s\"", L.id);
	w = strlen(want);
	return n >= w && memcmp(s, want, w) == 0;
}

/*
 * Record 1 written anew: the lines as they were, the run's own line
 * put in place of the one it wrote before (else last), then the oldest
 * dropped while it is longer than max or they are older than days
 */
static void lines_of( const char *was, long len, RTBUF *mine, long max, long days, RTBUF *out )
{
	const char	**at = NULL;
	size_t		*ln = NULL;
	int		n = 0, cap = 0, i, first = 0, put = 0;
	long		total = 0;
	const char	*p = was, *e = was + len;
	UD		now = rt_now();

	for ( ;; ) {
		const char	*nl = ( p < e ) ? memchr(p, '\n', (size_t)( e - p )) : NULL;
		size_t		l = ( nl != NULL ) ? (size_t)( nl - p ) + 1 : (size_t)( e - p );

		/* room for this line and for the run's own line after the last */
		if ( n + 1 >= cap ) {
			int		nc = ( cap == 0 ) ? 64 : cap * 2;
			const char	**na = (const char **)realloc(at, sizeof(char *) * (size_t)nc);
			size_t		*nn;

			if ( na == NULL ) break;
			at = na;
			nn = (size_t *)realloc(ln, sizeof(size_t) * (size_t)nc);
			if ( nn == NULL ) break;
			ln = nn;
			cap = nc;
		}
		if ( p >= e ) break;
		if ( l > 1 && *p == '{' ) {
			if ( line_mine(p, l) ) {
				at[n] = mine->s;
				ln[n] = (size_t)mine->n;
				put = 1;
			} else {
				at[n] = p;
				ln[n] = l;
			}
			n++;
		}
		p += l;
	}
	if ( at == NULL || ln == NULL || p < e || n + 1 > cap ) {
		/* memory ran out: nothing written, the record stays as it was */
		out->bad = TRUE;
		free(at);
		free(ln);
		return;
	}
	if ( !put ) {
		at[n] = mine->s;
		ln[n] = (size_t)mine->n;
		n++;
	}
	for ( i = 0; i < n; i++ ) total += (long)ln[i];
	while ( first < n - 1 ) {
		UD	t = ( days > 0 ) ? line_start(at[first], ln[first]) : 0;
		int	old = ( days > 0 && t != 0 && now > t && now - t > (UD)days * DAY_MS );

		if ( !( max > 0 && total > max ) && !old ) break;
		if ( at[first] == mine->s ) break;		/* the run's own line stays */
		total -= (long)ln[first];
		first++;
	}
	for ( i = first; i < n; i++ ) rt_buf_add(out, at[i], (INT)ln[i]);
	free(at);
	free(ln);
}

/* ---------------------------------------------------------------- the text of record 0 */

static const char *via_words( const char *via )
{
	static const struct { const char *v, *w; } all[] = {
		{ "stick", "ウインドウに貼った付箋" }, { "tag", "実身の付箋" }, { "open", "〈実行〉(台本を開いた)" },
		{ "console", "端末" }, { "func", "〈機能〉" }, { "step", "お回しの手順" }, { "once", "起動" },
	};
	size_t	i;

	for ( i = 0; i < sizeof(all) / sizeof(all[0]); i++ ) {
		if ( strcmp(all[i].v, via) == 0 ) return all[i].w;
	}
	return via;
}

static const char *result_words( const char *r )
{
	if ( strcmp(r, "ok") == 0 ) return "成功";
	if ( strcmp(r, "error") == 0 ) return "失敗(例外)";
	if ( strcmp(r, "stopped") == 0 ) return "中止";
	if ( strcmp(r, "running") == 0 ) return "実行中、または終わりを記録できなかった";
	return "失敗";
}

static void para( RTBUF *b, const char *head, const char *val )
{
	rt_buf_str(b, "<p>");
	rt_buf_xml(b, head);
	rt_buf_xml(b, val);
	rt_buf_str(b, "</p>\n");
}

static void str_of( const T_JSON *o, const char *k, char *out, INT max )
{
	if ( js_get_str(o, k, (UB *)out, max) < 0 ) out[0] = 0;
}

/* One line of record 1 as paragraphs */
static void entry_text( RTBUF *b, const char *s, size_t n )
{
	T_JSON	root, ops, it;
	char	*v = (char *)malloc(n + 1), t[80];

	if ( v == NULL || js_parse((CONST UB *)s, (INT)n, &root) < E_OK ) {
		free(v);
		return;
	}
	str_of(&root, "start", v, (INT)n + 1);
	str_of(&root, "end", t, sizeof(t));
	rt_buf_str(b, "<p>――――――――――――――――</p>\n");
	{
		RTBUF	h;

		memset(&h, 0, sizeof(h));
		rt_buf_fmt(&h, "%s 〜 %s", v, t[0] != 0 ? t : "");
		para(b, "日時: ", h.s != NULL ? h.s : "");
		rt_buf_free(&h);
	}
	str_of(&root, "name", v, (INT)n + 1);
	para(b, "台本: ", v);
	str_of(&root, "script", v, (INT)n + 1);
	para(b, "台本のUUID: ", v);
	str_of(&root, "hash", v, (INT)n + 1);
	para(b, "封印のハッシュ: ", v);
	str_of(&root, "via", v, (INT)n + 1);
	para(b, "きっかけ: ", via_words(v));
	str_of(&root, "from", v, (INT)n + 1);
	if ( v[0] != 0 ) para(b, "起動元: ", v);
	str_of(&root, "needs", v, (INT)n + 1);
	para(b, "宣言した許可: ", v[0] != 0 ? v : "なし");
	str_of(&root, "leave", v, (INT)n + 1);
	if ( v[0] != 0 ) para(b, "許可の判定: ", v);
	if ( js_get(&root, "ops", &ops) >= E_OK && js_type(&ops) == JS_ARRAY && js_count(&ops) > 0 ) {
		rt_buf_str(b, "<p>操作した実身:</p>\n");
		memset(&it, 0, sizeof(it));
		while ( js_next(&ops, &it) ) {
			char	op[64], us[40];
			RTBUF	h;

			str_of(&it, "op", op, sizeof(op));
			str_of(&it, "uuid", us, sizeof(us));
			str_of(&it, "name", v, (INT)n + 1);
			memset(&h, 0, sizeof(h));
			rt_buf_fmt(&h, "%s「%s」(%s) %ld回", op, v, us, (long)js_get_num(&it, "n", 1));
			para(b, "・", h.s != NULL ? h.s : "");
			rt_buf_free(&h);
		}
	} else {
		para(b, "操作した実身: ", "なし");
	}
	if ( js_get(&root, "progs", &ops) >= E_OK && js_type(&ops) == JS_ARRAY && js_count(&ops) > 0 ) {
		rt_buf_str(b, "<p>起動したプログラム:</p>\n");
		memset(&it, 0, sizeof(it));
		while ( js_next(&ops, &it) ) {
			T_JSON	out, ln, c;
			RTBUF	h;
			char	nm[128];

			str_of(&it, "name", nm, sizeof(nm));
			str_of(&it, "args", v, (INT)n + 1);
			memset(&h, 0, sizeof(h));
			rt_buf_fmt(&h, "%s %s", nm, v);
			if ( js_get(&it, "code", &c) >= E_OK && js_type(&c) == JS_NUMBER ) {
				rt_buf_fmt(&h, "(終了コード %ld)", (long)js_get_num(&it, "code", 0));
			} else {
				rt_buf_str(&h, "(終わりを記録していません)");
			}
			para(b, "・", h.s != NULL ? h.s : "");
			rt_buf_free(&h);
			if ( js_get(&it, "out", &out) >= E_OK && js_type(&out) == JS_ARRAY ) {
				memset(&ln, 0, sizeof(ln));
				while ( js_next(&out, &ln) ) {
					INT	l = js_str(&ln, (UB *)v, (INT)n + 1);

					para(b, "　", l >= 0 ? v : "");
				}
			}
		}
	}
	str_of(&root, "result", v, (INT)n + 1);
	para(b, "結果: ", result_words(v));
	str_of(&root, "error", v, (INT)n + 1);
	if ( v[0] != 0 ) para(b, "エラー: ", v);
	free(v);
}

static void text_of( const char *lines, long len, RTBUF *b )
{
	const char	*e = lines + len, *p = e;

	rt_buf_str(b, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<p>TACLの実行記録(新しいものが先)</p>\n");
	/* the newest first: the lines read from the end */
	while ( p > lines ) {
		const char	*s = p - 1;

		while ( s > lines && s[-1] != '\n' ) s--;
		size_t		n = (size_t)( p - s );

		if ( n > 0 && s[n - 1] == '\n' ) n--;
		if ( n > 1 ) entry_text(b, s, n);
		p = s;
	}
	rt_buf_str(b, "</document>\n</tad>\n");
}

/* ---------------------------------------------------------------- the write */

int th_log_write( void )
{
	ID	key = 0;
	INT	t, len, cap = 0;
	UB	*was = NULL;
	RTBUF	mine, out, text;
	long	max, days;
	ER	er;

	if ( !L.on ) return E_OK;
	for ( t = 0; t < BUSY_TRIES; t++ ) {
		key = ob_opn_obj(&L.log, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
		if ( key != E_BUSY ) break;
		tk_dly_tsk(100);
	}
	if ( key <= 0 ) {
		th_out("log: the log of runs cannot be opened");
		return ( key < 0 ) ? key : E_OBJ;
	}
	memset(&mine, 0, sizeof(mine));
	memset(&out, 0, sizeof(out));
	memset(&text, 0, sizeof(text));
	put_entry(&mine);
	max = meta_num(key, "tessronos.tacl.log.maxBytes", LOG_MAX_DFLT);
	days = meta_num(key, "tessronos.tacl.log.keepDays", LOG_DAYS_DFLT);
	len = ui_key_all(key, 1, 0, &was, &cap);
	if ( len < 0 ) len = 0;
	lines_of((const char *)was, len, &mine, max, days, &out);
	er = ( mine.bad || out.bad ) ? E_NOMEM : ob_rpl_rec(key, 1, out.s, (SZ)out.n);
	/*
	 * the text made again unless a window shows it, whose program would
	 * write over it at its next save: then at the next write after it closed
	 */
	if ( er >= E_OK && tl_win_showing(&L.log, NULL) <= 0 ) {
		text_of(out.s, out.n, &text);
		if ( !text.bad ) er = ob_rpl_rec(key, 0, text.s, (SZ)text.n);
	}
	ob_cls_obj(key);
	if ( er >= E_OK ) {
		char	m[96];

		snprintf(m, sizeof(m), "log: written, record 1 %ld bytes, record 0 %ld bytes", (long)out.n, (long)text.n);
		th_out(m);
	}
	free(was);
	rt_buf_free(&mine);
	rt_buf_free(&out);
	rt_buf_free(&text);
	if ( er < E_OK ) th_out("log: the log of runs cannot be written");
	return er;
}

/* ---------------------------------------------------------------- the person's settings */

int th_log_set( long max, long days )
{
	TS_UUID	u;
	ID	key;
	UB	*j = NULL;
	char	v[96];
	T_JSON	root, ts, tc, lg;
	RTBUF	b;
	INT	at, n;
	ER	er = find_log(&u);

	if ( er < E_OK ) return er;
	key = ob_opn_obj(&u, OB_OP_ATRRD | OB_OP_ATRWR);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	n = ob_atr_read(key, 0, &j);
	er = ( n > 0 && j != NULL ) ? js_parse(j, n, &root) : E_OBJ;
	if ( er >= E_OK && ( js_get(&root, "tessronos", &ts) < E_OK || js_get(&ts, "tacl", &tc) < E_OK
			     || js_get(&tc, "log", &lg) < E_OK ) ) {
		er = E_OBJ;
	}
	if ( er >= E_OK ) {
		snprintf(v, sizeof(v), "{\"maxBytes\":%ld,\"keepDays\":%ld}", max, days);
		at = (INT)( lg.s - j );
		memset(&b, 0, sizeof(b));
		rt_buf_add(&b, (const char *)j, at);
		rt_buf_str(&b, v);
		rt_buf_add(&b, (const char *)j + at + lg.len, n - at - lg.len);
		er = b.bad ? E_NOMEM : ob_set_atr(key, (CONST UB *)b.s, (SZ)b.n);
		rt_buf_free(&b);
	}
	free(j);
	ob_cls_obj(key);
	return er;
}
