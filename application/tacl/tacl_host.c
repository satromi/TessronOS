/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_host.c
 *	TACL: the calls of the system the V8 side (tacl_v8.cc) is given
 *	(docs/design/11-desktop.md 11.35.2)
 *
 *	The run has one channel (the 付箋's window's when it is stuck on a
 *	window). What the parts' layer (lib/libtacl) is told comes there,
 *	and so do the events of objects the script waits for (th_watch):
 *	their notices are named TH_NID and the script's tag. th_wait reads
 *	one notice and says what it was; the window's own notices -- to be
 *	drawn again, to close -- are taken here.
 *
 *	The 付箋's window (TH_RUN_STICK) is a window of its own with a
 *	frame, subordinate to the window it is stuck on ("sub"), standing up
 *	from that one's band toward its right end, its title the script's
 *	name. It shows the last lines the script said (console.log) and how
 *	the run went, in the plain letters of the window; nothing else is
 *	drawn on it.
 *
 *	A thread of its own watches for the run to be stopped while the V8
 *	side may be busy in JavaScript: the 付箋's window asked to close or
 *	gone, the window it is stuck on gone. It sets th_abort_flag, which
 *	the loop gives the script as its AbortSignal, and when the
 *	JavaScript has not come back to the loop in 2 s it is stopped
 *	(tj_terminate).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/ob.h>
#include <ts/obatr.h>
#include <ts/uuid.h>
#include <ts/uapp.h>
#include <ts/wm.h>
#include <ts/hid.h>
#include <ts/json.h>
#include <ts/ui.h>
#include <ts/time.h>
#include <ts/dt.h>
#include <ts/tacl.h>
#include <ts/sbx.h>
#include <ts/dtreq.h>
#include "tacl_ids.h"
#include "tacl_host.h"
#include "tacl_seal.h"
#include "route.h"
#include "route_int.h"
#include "../dtask.h"
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

#define TH_NID		0x54A00000	/* the id of the notices of an object watched: this and the tag */
#define TH_NJOB		0x54B00000	/* the id of what a job's thread tells of its end: this and the tag */
#define TH_NID_MASK	0xFFF00000
#define STOP_MS		2000		/* how long JavaScript is given to come back once stopped */
#define LOOK_MS		500		/* how often the window it is stuck on is looked for */

/* The 付箋's window, as マイクロスクリプト places its own */
#define TITLE_H		34
#define FRAME_W		16
#define STICK_RIGHT	72		/* how far from the right end of the band it stands */
#define STICK_ON_BAND	24		/* how far down it comes over the band */
#define STICK_W		320
#define STICK_H		120
#define LINES		8		/* lines it keeps to show */
#define LINE_PX		14
#define LINE_H		18
#define C_GROUND	0xFFFFFF
#define C_INK		0x000000

volatile int	th_abort_flag;

static TL	*g_tl;
static ID	g_port;			/* the run's channel */
static TS_UUID	g_ch;
static int	g_own_ch;		/* the channel was made here, not the window's */
static TS_UUID	g_win;			/* the 付箋's window */
static ID	g_kw;
static INT	g_gid = -1;
static TS_UUID	g_stuck;		/* the window it is stuck on */
static int	g_is_stuck;
static char	*g_lines[LINES];
static int	g_nlines;
static int	g_dirty;
static ID	g_wport;		/* the watching thread's channel */
static TS_UUID	g_wch;
static pthread_t g_watcher;
static int	g_watching;
static volatile int g_quit;
static int	g_fcall;		/* TH_RUN_FUNC: the call taken as the run began */

/* ---------------------------------------------------------------- errors and words */

int th_err_class( int er )
{
	switch ( er ) {
	case E_TMOUT:	return TH_EC_TIMEOUT;
	case E_CTX:	return TH_EC_STALE;
	case E_BUSY:	return TH_EC_BUSY;
	case E_OACV:	return TH_EC_DENIED;
	case E_LIMIT:	return TH_EC_LIMIT;
	case E_NOEXS:
	case E_OBJ:
	case E_ID:	return TH_EC_GONE;
	case E_ABORT:	return TH_EC_ABORT;
	default:	return TH_EC_OTHER;
	}
}

const char *th_err_name( int er )
{
	switch ( er ) {
	case E_OK:	return "E_OK";
	case E_NOSPT:	return "E_NOSPT";
	case E_PAR:	return "E_PAR";
	case E_ID:	return "E_ID";
	case E_CTX:	return "E_CTX";
	case E_OACV:	return "E_OACV";
	case E_NOMEM:	return "E_NOMEM";
	case E_LIMIT:	return "E_LIMIT";
	case E_OBJ:	return "E_OBJ";
	case E_NOEXS:	return "E_NOEXS";
	case E_TMOUT:	return "E_TMOUT";
	case E_BUSY:	return "E_BUSY";
	case E_ABORT:	return "E_ABORT";
	case E_IO:	return "E_IO";
	default:	return "E_SYS";
	}
}

int th_err_code( const char *name )
{
	static const int	all[] = { E_OK, E_NOSPT, E_PAR, E_ID, E_CTX, E_OACV, E_NOMEM, E_LIMIT, E_OBJ,
					  E_NOEXS, E_TMOUT, E_BUSY, E_ABORT, E_IO };
	size_t			i;

	for ( i = 0; i < sizeof(all) / sizeof(all[0]); i++ ) {
		if ( strcmp(th_err_name(all[i]), name) == 0 ) return all[i];
	}
	return E_SYS;
}

void th_out( const char *s )
{
	size_t	n = strlen(s);
	char	*line = (char *)malloc(n + 8);

	if ( line == NULL ) return;
	memcpy(line, "tacl: ", 6);
	memcpy(line + 6, s, n);
	line[n + 6] = '\n';
	line[n + 7] = 0;
	DLOG(APP, (CONST UB *)line);
	free(line);
}

void th_say( const char *s )
{
	char	*c;

	th_out(s);
	if ( g_kw <= 0 ) return;
	c = strdup(s);
	if ( c == NULL ) return;
	if ( g_nlines == LINES ) {
		free(g_lines[0]);
		memmove(g_lines, g_lines + 1, sizeof(g_lines[0]) * ( LINES - 1 ));
		g_nlines--;
	}
	g_lines[g_nlines++] = c;
	g_dirty = 1;
}

long long th_now_ms( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return (long long)( ns / 1000000 );
}

int th_zone( char *name, int max )
{
	char	z[DT_ZONE_MAX];
	INT	tz = 0, n;

	n = dt_getsyszone(z, sizeof(z));
	if ( n <= 0 ) {
		/* a zone set by its offset alone: only UTC has a name the dates can take */
		if ( dt_getsystz(&tz) < E_OK || tz != 0 ) return 0;
		strcpy(z, "UTC");
		n = 3;
	}
	if ( n >= max ) return 0;
	memcpy(name, z, (size_t)n + 1);
	return n;
}

void th_uuid_str( const TH_UUID *u, char *out )
{
	(void)ts_uuid_to_str((CONST TS_UUID *)u, out, 37);
}

int th_str_uuid( const char *s, TH_UUID *u )
{
	return ts_str_to_uuid(s, (TS_UUID *)u);
}

/* ---------------------------------------------------------------- objects */

static CONST TS_UUID *U( const TH_UUID *u )
{
	return (CONST TS_UUID *)u;
}

int th_kind( const TH_UUID *u, unsigned *type, unsigned *sub )
{
	T_OBREF	r;
	ER	er = ob_ref_obj(U(u), &r);

	if ( er < E_OK ) return er;
	*type = r.type;
	*sub = r.sub;
	return E_OK;
}

int th_alive( const TH_UUID *u )
{
	T_OBREF	r;

	return ob_ref_obj(U(u), &r) >= E_OK;
}

char *th_name( const TH_UUID *u )
{
	SZ	asz = 0;
	char	*s;

	if ( ob_ref_nam(U(u), NULL, 0, &asz) < E_OK && asz == 0 ) return NULL;
	s = (char *)malloc((size_t)asz + 1);
	if ( s == NULL ) return NULL;
	if ( ob_ref_nam(U(u), (UB *)s, asz + 1, &asz) < E_OK ) {
		free(s);
		return NULL;
	}
	s[asz] = 0;
	return s;
}

char *th_attr( const TH_UUID *u, const char *path )
{
	ID	k = ob_opn_obj(U(u), OB_OP_ATRRD);
	UB	*b = NULL;
	SZ	asz = 0;

	if ( k <= 0 ) return NULL;
	if ( path == NULL ) {
		if ( ob_atr_read(k, 0, &b) < 0 ) b = NULL;
	} else if ( ob_get_atv(k, (CONST UB *)path, NULL, 0, &asz) >= E_OK ) {
		b = (UB *)malloc((size_t)asz + 1);
		if ( b != NULL ) {
			if ( ob_get_atv(k, (CONST UB *)path, b, asz, &asz) < E_OK ) {
				free(b);
				b = NULL;
			} else {
				b[asz] = 0;
			}
		}
	}
	ob_cls_obj(k);
	return (char *)b;
}

/* A record of the object of key: stored, its size asked first; else as much as came, max at most (0: grown as it must) */
static int read_all( ID k, int rec, int stored, long max, unsigned char **buf, long *len )
{
	SZ	asz = 0, cap;
	UB	*b;
	ER	er;

	*buf = NULL;
	*len = 0;
	if ( stored && ob_rea_rec(k, rec, 0, NULL, 0, &asz) >= E_OK && asz >= 0 ) {
		cap = asz;
		if ( max > 0 && cap > max ) cap = max;
	} else {
		cap = ( max > 0 ) ? max : 4096;
	}
	for ( ;; ) {
		b = (UB *)malloc((size_t)cap + 1);
		if ( b == NULL ) return E_NOMEM;
		asz = 0;
		er = ob_rea_tmo(k, rec, 0, b, cap, &asz, TMO_POL);
		if ( er == E_NOSPT ) er = ob_rea_rec(k, rec, 0, b, cap, &asz);
		if ( ( er == E_LIMIT || er >= E_OK ) && asz > cap && max <= 0 ) {
			free(b);
			cap = asz;
			continue;
		}
		if ( er == E_TMOUT ) {
			asz = 0;
			er = E_OK;
		}
		if ( er < E_OK ) {
			free(b);
			return er;
		}
		if ( asz > cap ) asz = cap;
		b[asz] = 0;
		*buf = b;
		*len = (long)asz;
		return E_OK;
	}
}

int th_rec_read( const TH_UUID *u, int rec, long max, unsigned char **buf, long *len )
{
	T_OBREF	r;
	ID	k;
	int	mark, er = ob_ref_obj(U(u), &r);

	if ( er < E_OK ) return er;
	/* a camera or a microphone is read only with the leave given for it */
	if ( r.type == OB_T_DEVICE && ( r.sub == OB_S_CAMERA || r.sub == OB_S_SOUND )
	  && ( er = th_seal_device(u) ) < E_OK ) {
		return er;
	}
	k = ob_opn_obj(U(u), OB_OP_READ | ( r.type == OB_T_CHANNEL ? OB_O_NOWAIT : 0 ));
	if ( k <= 0 ) return ( k < 0 ) ? k : E_OBJ;
	mark = ( r.type == OB_T_DEVICE ) ? th_mark_kind(u) : -1;
	th_mark_begin(mark);
	er = read_all(k, rec, r.type == OB_T_STORAGE, max, buf, len);
	th_mark_end(mark);
	ob_cls_obj(k);
	return er;
}

int th_fixed( const char *name, TH_UUID *u )
{
	static CONST TS_UUID	random = OB_UUID_RANDOM_INIT, input = OB_UUID_INPUT_INIT,
				display = OB_UUID_DISPLAY_INIT, clock = OB_UUID_CLOCK_INIT,
				devlist = OB_UUID_DEVLIST_INIT, system = OB_UUID_SYSTEM_INIT,
				proclist = OB_UUID_PROC_INIT;
	CONST TS_UUID		*f = NULL;

	if ( strcmp(name, "random") == 0 ) f = &random;
	else if ( strcmp(name, "input") == 0 ) f = &input;
	else if ( strcmp(name, "display") == 0 ) f = &display;
	else if ( strcmp(name, "clock") == 0 ) f = &clock;
	else if ( strcmp(name, "devlist") == 0 ) f = &devlist;
	else if ( strcmp(name, "system") == 0 ) f = &system;
	else if ( strcmp(name, "proclist") == 0 ) f = &proclist;
	if ( f == NULL ) return E_NOEXS;
	memcpy(u, f, sizeof(*u));
	return E_OK;
}

int th_rec_write( const TH_UUID *u, int rec, const void *buf, long len )
{
	T_OBREF	r;
	ID	k;
	SZ	asz = 0;
	ER	er = ob_ref_obj(U(u), &r);

	if ( er < E_OK ) return er;
	/* the person's log of runs and their own object are not the script's to write */
	if ( ( er = th_log_guard(u) ) < E_OK ) return er;
	/* a device is written only with the leave given for that device */
	if ( r.type == OB_T_DEVICE && ( er = th_seal_device(u) ) < E_OK ) return er;
	/*
	 * a stored object a window shows is the editor's to write: its
	 * record replaced under it would be written over again at its next
	 * save, or it would save what it had over this. Changed through the
	 * window (content's edits, undone with 〈取消〉), or after it is closed
	 */
	if ( r.type == OB_T_STORAGE && tl_win_showing(U(u), NULL) > 0 ) return E_BUSY;
	k = ob_opn_obj(U(u), OB_OP_WRITE | ( r.type == OB_T_STORAGE ? OB_OP_RECORD : 0 ));
	if ( k <= 0 ) return ( k < 0 ) ? k : E_OBJ;
	if ( r.type == OB_T_STORAGE ) {
		/* a record of a stored object replaced whole; one past the last added */
		if ( rec == r.nrec ) {
			INT	n = -1;

			er = ob_apd_rec(k, rec == 0 ? OB_RT_TAD : OB_RT_SYSDATA, 0, &n);
			if ( er >= E_OK && n != rec ) er = E_PAR;
		}
		if ( er >= E_OK ) er = ob_rpl_rec(k, rec, buf, (SZ)len);
	} else {
		er = ob_wri_rec(k, rec, 0, buf, (SZ)len, &asz);
	}
	ob_cls_obj(k);
	if ( er >= E_OK ) th_log_op("書込み", u);
	return er;
}

int th_rec_count( const TH_UUID *u )
{
	T_OBREF	r;
	ER	er = ob_ref_obj(U(u), &r);

	return ( er < E_OK ) ? er : r.nrec;
}

int th_links( const TH_UUID *u, TH_UUID **list )
{
	INT	n = 0, got = 0;
	TS_UUID	*b;
	ER	er;

	*list = NULL;
	er = ob_lst_lnk(U(u), NULL, NULL, 0, &n);
	if ( er < E_OK ) return er;
	if ( n <= 0 ) return 0;
	b = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)n);
	if ( b == NULL ) return E_NOMEM;
	er = ob_lst_lnk(U(u), NULL, b, n, &got);
	if ( er < E_OK ) {
		free(b);
		return er;
	}
	*list = (TH_UUID *)b;
	return ( got < n ) ? got : n;
}

int th_find( const char *name, TH_UUID *u )
{
	return ob_fnd_nam((CONST UB *)name, (TS_UUID *)u);
}

int th_copy( const TH_UUID *u, const char *name, TH_UUID *out )
{
	ER	er = ob_dup_obj(U(u), (CONST UB *)name, (TS_UUID *)out);

	if ( er >= E_OK ) th_log_op("複製を作った", out);
	return er;
}

int th_create( const char *name, const char *xml, long len, const TH_UUID *near, TH_UUID *out )
{
	T_OBCRE	c;
	char	*json;
	size_t	n = strlen(name), i, k = 0;
	INT	rec = -1;
	SZ	asz = 0;
	ID	key;
	ER	er;

	json = (char *)malloc(n * 6 + 16);
	if ( json == NULL ) return E_NOMEM;
	k = (size_t)sprintf(json, "{\"name\":\"");
	for ( i = 0; i < n; i++ ) {
		unsigned char	ch = (unsigned char)name[i];

		if ( ch == '"' || ch == '\\' ) {
			json[k++] = '\\';
			json[k++] = (char)ch;
		} else if ( ch < 0x20 ) {
			k += (size_t)sprintf(json + k, "\\u%04x", ch);
		} else {
			json[k++] = (char)ch;
		}
	}
	k += (size_t)sprintf(json + k, "\"}");
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)k;
	if ( near != NULL ) c.near = *U(near);
	er = ob_cre_obj(&c, (TS_UUID *)out);
	free(json);
	if ( er < E_OK ) return er;
	key = ob_opn_obj(U(out), OB_OP_R | OB_OP_W);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	er = ob_apd_rec(key, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK && len > 0 ) er = ob_wri_rec(key, rec, 0, xml, (SZ)len, &asz);
	ob_cls_obj(key);
	if ( er < E_OK ) (void)ob_del_obj(U(out));
	if ( er >= E_OK ) th_log_op("作成", out);
	return er;
}

int th_delete( const TH_UUID *u )
{
	ER	er = th_log_guard(u);

	if ( er < E_OK ) return er;
	th_log_op("削除", u);		/* named before it goes */
	return ob_del_obj(U(u));
}

char *th_needs( const TH_UUID *u )
{
	/* the one reading the seal and the route's pins make of it too, every name whatever its length */
	return tsl_needs_of(U(u));
}

/* ---------------------------------------------------------------- objects watched */

static const struct {
	const char	*name;
	unsigned	ev;
} events[] = {
	{ "change", OB_E_CHANGE }, { "delete", OB_E_DELETE }, { "attach", OB_E_ATTACH },
	{ "detach", OB_E_DETACH }, { "exit", OB_E_EXIT }, { "close", OB_E_CLOSE },
};

unsigned th_event_bit( const char *name )
{
	size_t	i;

	for ( i = 0; i < sizeof(events) / sizeof(events[0]); i++ ) {
		if ( strcmp(events[i].name, name) == 0 ) return events[i].ev;
	}
	return 0;
}

const char *th_event_name( unsigned ev )
{
	size_t	i;

	for ( i = 0; i < sizeof(events) / sizeof(events[0]); i++ ) {
		if ( events[i].ev == ev ) return events[i].name;
	}
	return "other";
}

int th_watch( const TH_UUID *u, int rec, unsigned events_, unsigned tag )
{
	T_OBNTF	req;
	ID	k, nid;

	if ( g_port <= 0 ) return E_OBJ;
	k = ob_opn_obj(U(u), OB_OP_ATRRD);
	if ( k <= 0 ) return ( k < 0 ) ? k : E_OBJ;
	memset(&req, 0, sizeof(req));
	req.events = events_;
	req.id = TH_NID | ( tag & ~TH_NID_MASK );
	nid = ob_ntf_evt(k, rec, &req, g_port);
	ob_cls_obj(k);
	return ( nid > 0 ) ? nid : ( nid < 0 ) ? nid : E_OBJ;
}

void th_unwatch( int nid )
{
	if ( nid > 0 ) (void)ob_can_evt(nid);
}

int th_shc_watch_key( int key, unsigned tag )
{
	T_OBNTF	req;
	ID	nid;

	if ( g_port <= 0 || key <= 0 ) return E_OBJ;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.id = TH_NID | ( tag & ~TH_NID_MASK );
	nid = ob_ntf_evt(key, 0, &req, g_port);
	return ( nid > 0 ) ? nid : ( nid < 0 ) ? nid : E_OBJ;
}

/* A notice of the run's channel written as an object's notice is, its id TH_NJOB and the tag */
void th_job_told( unsigned tag )
{
	T_OBNTMW	m;
	SZ		asz = 0;

	if ( g_port <= 0 ) return;
	memset(&m, 0, sizeof(m));
	m.n.id = TH_NJOB | ( tag & ~TH_NID_MASK );
	(void)ob_wri_rec(g_port, 0, 0, &m, sizeof(m), &asz);
}

/* ---------------------------------------------------------------- devices */

/*
 * The keys of cameras and microphones a script holds open (th_dev_open),
 * with what each marks: the mark is up while one is open
 */
#define TH_DEV_MARKS	16
static struct {
	int	key;
	int	mark;
}	g_devmark[TH_DEV_MARKS];

int th_dev_open( const TH_UUID *u )
{
	ID	k;
	int	mark = th_mark_kind(u), i;

	if ( mark >= 0 ) {
		ER	er = th_seal_device(u);

		if ( er < E_OK ) return er;
	}
	k = ob_opn_obj(U(u), OB_OP_READ);
	if ( k <= 0 ) return ( k < 0 ) ? k : E_OBJ;
	if ( mark >= 0 ) {
		for ( i = 0; i < TH_DEV_MARKS && g_devmark[i].key > 0; i++ ) ;
		if ( i == TH_DEV_MARKS ) {
			/* more held at once than the table keeps: not opened, so that none is held unmarked */
			ob_cls_obj(k);
			return E_LIMIT;
		}
		g_devmark[i].key = k;
		g_devmark[i].mark = mark;
		th_mark_begin(mark);
	}
	return k;
}

int th_dev_read( int key, int rec, long max, unsigned char **buf, long *len )
{
	return read_all(key, rec, 0, max, buf, len);
}

void th_dev_close( int key )
{
	int	i;

	if ( key <= 0 ) return;
	for ( i = 0; i < TH_DEV_MARKS; i++ ) {
		if ( g_devmark[i].key == key ) {
			g_devmark[i].key = 0;
			th_mark_end(g_devmark[i].mark);
		}
	}
	ob_cls_obj(key);
}

char *th_hid_json( const unsigned char *buf, long len )
{
	long	n = len / (long)sizeof(T_HIDEV), i;
	char	*out = (char *)malloc((size_t)n * 96 + 3), *p;

	if ( out == NULL ) return NULL;
	p = out;
	*p++ = '[';
	for ( i = 0; i < n; i++ ) {
		T_HIDEV	e;

		memcpy(&e, buf + i * (long)sizeof(T_HIDEV), sizeof(e));
		p += sprintf(p, "%s{\"type\":%u,\"code\":%u,\"mods\":%u,\"x\":%d,\"y\":%d,\"dz\":%d}",
			     i > 0 ? "," : "", e.type, e.code, e.mods, e.x, e.y, e.dz);
	}
	*p++ = ']';
	*p = 0;
	return out;
}

/* ---------------------------------------------------------------- the 付箋's window */

static void work_size( INT *w, INT *h )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	*w = STICK_W;
	*h = STICK_H;
	if ( g_kw > 0 && ob_rea_rec(g_kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK && wp.wright > wp.wleft ) {
		*w = wp.wright - wp.wleft;
		*h = wp.wbottom - wp.wtop;
	}
}

static void draw( void )
{
	T_DPRECT	r;
	INT		w, h, i;

	if ( g_gid < 0 ) return;
	work_size(&w, &h);
	r.left = 0;
	r.top = 0;
	r.right = w;
	r.bottom = h;
	(void)dp_fill_rect(g_gid, &r, C_GROUND);
	for ( i = 0; i < g_nlines; i++ ) {
		(void)dp_text(g_gid, 6, 4 + i * LINE_H + LINE_PX, (CONST UB *)g_lines[i], C_INK, LINE_PX);
	}
	(void)wm_obj_flush(g_kw, NULL);
	g_dirty = 0;
}

static ER window_open( CONST TS_UUID *script )
{
	T_OBCRE	c;
	T_OBNTF	req;
	T_OBWPOS tp;
	char	json[256], ss[40], ws[40], *name;
	INT	l = 200, t = 100, w = STICK_W, h = STICK_H;
	SZ	asz = 0;
	ID	k;

	k = ob_opn_obj(&g_stuck, OB_OP_R);
	if ( k > 0 && ob_rea_rec(k, OB_WR_PLACE, 0, &tp, sizeof(tp), &asz) >= E_OK ) {
		/* over the band only, standing up from it, so that what is under the band stays seen */
		l = tp.right - ( w + FRAME_W ) - STICK_RIGHT;
		if ( l < tp.left ) l = tp.left;
		t = tp.top + STICK_ON_BAND - ( h + TITLE_H );
		if ( t < 0 ) t = 0;
	}
	if ( k > 0 ) ob_cls_obj(k);
	(void)ts_uuid_to_str(script, ss, sizeof(ss));
	(void)ts_uuid_to_str(&g_stuck, ws, sizeof(ws));
	snprintf(json, sizeof(json), "{\"rect\":[%d,%d,%d,%d],\"attr\":7,\"shows\":\"%s\",\"sub\":\"%s\"}",
		 l, t, l + w + FRAME_W, t + h + TITLE_H, ss, ws);
	name = th_name((CONST TH_UUID *)script);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)( name != NULL ? name : "TACL" );
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	if ( ob_cre_obj(&c, &g_win) < E_OK ) {
		free(name);
		return E_OBJ;
	}
	free(name);
	g_kw = ob_opn_obj(&g_win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	g_gid = ( g_kw > 0 ) ? wm_obj_gid(g_kw) : E_ID;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_REDRAW | OB_E_DELETE;
	if ( g_kw <= 0 || g_gid < 0 || ob_ntf_evt(g_kw, OB_REC_ANY, &req, g_port) <= 0 ) return E_OBJ;
	g_dirty = 1;
	return E_OK;
}

static void window_close( void )
{
	int	i;

	if ( g_kw > 0 ) ob_cls_obj(g_kw);
	if ( g_kw > 0 ) (void)ob_del_obj(&g_win);
	g_kw = 0;
	g_gid = -1;
	for ( i = 0; i < g_nlines; i++ ) free(g_lines[i]);
	g_nlines = 0;
}

int th_stuck( void )
{
	return g_kw > 0;
}

/* ---------------------------------------------------------------- the watching thread */

static void *watcher( void *arg )
{
	T_OBNTM		m;
	SZ		asz = 0;
	long long	stop_at = 0;
	unsigned long	gen = 0;
	long long	look = 0;

	(void)arg;
	while ( !g_quit ) {
		ER	er = ob_rea_tmo(g_wport, 0, 0, &m, sizeof(m), &asz, 200);
		long long now = th_now_ms();

		if ( er >= E_OK && ( m.event == OB_E_CLOSE || m.event == OB_E_DELETE ) ) th_abort_flag = 1;
		if ( th_panel_look() ) th_abort_flag = 1;		/* 〈中止〉 of the run's panel */
		if ( g_is_stuck && now >= look ) {
			look = now + LOOK_MS;
			if ( !tl_alive(&g_stuck) ) th_abort_flag = 1;
		}
		if ( !th_abort_flag ) continue;
		if ( stop_at == 0 ) {
			stop_at = now + STOP_MS;
			gen = tj_gen;
		} else if ( now >= stop_at ) {
			/* still in the same piece of JavaScript it was in when asked to stop */
			if ( ( tj_gen & 1 ) != 0 && tj_gen == gen ) tj_terminate();
			stop_at = now + STOP_MS;
			gen = tj_gen;
		}
	}
	return NULL;
}

static void watcher_start( void )
{
	T_OBCRE	c;
	T_OBNTF	req;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &g_wch) < E_OK ) return;
	g_wport = ob_opn_obj(&g_wch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( g_wport <= 0 ) {
		(void)ob_del_obj(&g_wch);
		g_wport = 0;
		return;
	}
	if ( g_kw > 0 ) {
		memset(&req, 0, sizeof(req));
		req.events = OB_E_CLOSE | OB_E_DELETE;
		req.id = 1;
		(void)ob_ntf_evt(g_kw, OB_REC_ANY, &req, g_wport);
	}
	g_quit = 0;
	g_watching = ( pthread_create(&g_watcher, NULL, watcher, NULL) == 0 );
}

static void watcher_stop( void )
{
	if ( g_watching ) {
		g_quit = 1;
		(void)pthread_join(g_watcher, NULL);
		g_watching = 0;
	}
	if ( g_wport > 0 ) {
		ob_cls_obj(g_wport);
		(void)ob_del_obj(&g_wch);
		g_wport = 0;
	}
}

/* ---------------------------------------------------------------- the run */

/* Whether the script declares "stay" (tessronos.tacl.needs) */
static int needs_stay( const TH_UUID *script )
{
	char	*n = th_needs(script);
	int	yes = ( n != NULL && tsl_scope_hasn(n, "stay", 4) );

	free(n);
	return yes;
}

int th_begin( TH_RUN *r )
{
	T_OBCRE	c;
	ER	er;

	th_abort_flag = 0;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &g_ch) < E_OK ) return E_NOMEM;
	g_port = ob_opn_obj(&g_ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( g_port <= 0 ) {
		(void)ob_del_obj(&g_ch);
		g_port = 0;
		return E_OBJ;
	}
	g_own_ch = 1;
	if ( r->mode == TH_RUN_STICK && r->has_target ) {
		g_stuck = *U(&r->target);
		g_is_stuck = 1;
		er = window_open(U(&r->script));
		if ( er < E_OK ) return er;
		draw();
	}
	er = tl_open(&g_tl, g_port);
	if ( er < E_OK ) return er;
	if ( r->mode == TH_RUN_FUNC && r->func_arg != NULL ) {
		INT	call = 0;

		/* taken now, while the objects' keys may still come (the process is restricted later) */
		er = tl_func_start(g_tl, r->func_arg, (SZ)r->func_size, &call);
		if ( er < E_OK ) return er;
		g_fcall = call;
	}
	{
		char	*name = th_name(&r->script);

		th_job_name(name);
		/*
		 * a run once, or for 〈機能〉, is stopped with 〈中止〉 of its panel,
		 * up while the script runs; one once that declares "stay" with
		 * 〈止める〉 of a notice that stays instead
		 */
		if ( r->mode == TH_RUN_ONCE && needs_stay(&r->script) ) {
			th_stay_open(name != NULL ? name : "TACL");
		} else if ( r->mode == TH_RUN_ONCE || r->mode == TH_RUN_FUNC ) {
			th_panel_open(name != NULL ? name : "TACL");
		}
		free(name);
	}
	watcher_start();
	return E_OK;
}

void th_end( void )
{
	watcher_stop();
	th_job_stop_all();
	th_panel_close();
	if ( g_tl != NULL ) tl_close(g_tl);
	g_tl = NULL;
	window_close();
	if ( g_port > 0 ) {
		ob_cls_obj(g_port);
		if ( g_own_ch ) (void)ob_del_obj(&g_ch);
		g_port = 0;
	}
}

int th_wait( int tmo, TH_EV *ev )
{
	T_OBNTMW	m;
	SZ		asz = 0;
	TL_EVT		e;

	if ( g_dirty && g_kw > 0 ) draw();
	for ( ;; ) {
		ER	er;

		memset(&m, 0, sizeof(m));
		er = ob_rea_tmo(g_port, 0, 0, &m, sizeof(m), &asz, ( tmo <= 0 ) ? TMO_POL : (TMO)tmo);
		if ( er < E_OK ) return 0;
		tmo = 0;
		memset(ev, 0, sizeof(*ev));
		if ( ( m.n.id & TH_NID_MASK ) == TH_NJOB ) {
			ev->kind = TH_K_JOB;
			ev->tag = m.n.id & ~TH_NID_MASK;
			return 1;
		}
		if ( g_tl != NULL && tl_notice(g_tl, &m, asz, &e) ) {
			if ( e.type == TL_E_NONE ) continue;
			ev->kind = TH_K_TL;
			ev->type = e.type;
			ev->tag = e.tag;
			ev->serial = e.serial;
			ev->call = e.call;
			ev->obj = *(TH_UUID *)&e.obj;
			return 1;
		}
		if ( ( m.n.id & TH_NID_MASK ) == TH_NID ) {
			ev->kind = TH_K_OBJ;
			ev->tag = m.n.id & ~TH_NID_MASK;
			ev->event = m.n.event;
			ev->code = (int)m.n.code;
			ev->x = m.n.x;
			ev->y = m.n.y;
			ev->recno = m.n.recno;
			ev->serial = m.n.serial;
			ev->obj = *(TH_UUID *)&m.n.uuid;
			return 1;
		}
		if ( g_kw > 0 && memcmp(&m.n.uuid, &g_win, sizeof(g_win)) == 0 ) {
			if ( m.n.event == OB_E_REDRAW ) {
				draw();
				continue;
			}
			if ( m.n.event == OB_E_CLOSE || m.n.event == OB_E_DELETE ) {
				ev->kind = TH_K_CLOSE;
				th_abort_flag = 1;
				if ( m.n.event == OB_E_CLOSE || !tl_alive(&g_win) ) window_close();
				return 1;
			}
		}
	}
}

/* ---------------------------------------------------------------- windows and parts */

int th_win_find( const TH_UUID *shows, const char *title, TH_UUID *win )
{
	return tl_win_find(g_tl, U(shows), (CONST UB *)title, (TS_UUID *)win);
}

int th_win_close( const TH_UUID *win )
{
	return tl_win_close(g_tl, U(win));
}

int th_win_showing( const TH_UUID *obj, TH_UUID *win )
{
	TS_UUID	*l = NULL;
	INT	n = tl_win_showing(U(obj), &l);

	if ( n > 0 && l != NULL ) *(TS_UUID *)win = l[0];
	free(l);
	return ( n > 0 ) ? E_OK : ( n < 0 ) ? n : E_NOEXS;
}

int th_part_find( const TH_UUID *win, const char *name, int index, TH_UUID *part )
{
	return tl_part_find(g_tl, U(win), (CONST UB *)name, index, (TS_UUID *)part);
}

int th_panel_find( const TH_UUID *win, const TH_UUID *box, int num, TH_UUID *out )
{
	if ( win == NULL ) return tl_win_panel(g_tl, U(box), num, (TS_UUID *)out);
	return tl_panel_find(g_tl, U(win), U(box), num, (TS_UUID *)out);
}

int th_part_lookup( const TH_UUID *in, const char *name, int index, const char *key, TH_UUID *part )
{
	return tl_part_lookup(g_tl, U(in), (CONST UB *)name, index, (CONST UB *)key, (TS_UUID *)part);
}

int th_menu_code( const TH_UUID *win, const char *code, const TH_UUID *def, int hasval, long long value,
		  const char *label )
{
	D	v = (D)value;

	return tl_menu_choose_code(g_tl, U(win), U(def), (CONST UB *)code, hasval ? &v : NULL, (CONST UB *)label);
}

int th_part_get( const TH_UUID *part, int *isnum, int *num, char **str, unsigned *serial )
{
	TL_VAL	v;
	UINT	s = 0;
	ER	er;

	memset(&v, 0, sizeof(v));
	*str = NULL;
	er = tl_part_get(g_tl, U(part), &v, &s);
	if ( er < E_OK ) return er;
	*serial = s;
	*isnum = ( v.kind == TL_V_NUM );
	*num = v.num;
	if ( v.kind == TL_V_STR ) {
		*str = (char *)malloc((size_t)v.len + 1);
		if ( *str != NULL ) {
			if ( v.str != NULL ) memcpy(*str, v.str, (size_t)v.len);
			(*str)[v.len] = 0;
		}
	}
	tl_val_free(&v);
	return E_OK;
}

int th_part_push( const TH_UUID *part, unsigned serial )
{
	ER	er = tl_part_push(g_tl, U(part), serial);

	if ( er >= E_OK ) th_log_op("部品を押した", part);
	return er;
}

int th_part_choose( const TH_UUID *part, int isnum, int num, const char *s, unsigned serial )
{
	TL_VAL	v;
	ER	er;

	memset(&v, 0, sizeof(v));
	if ( isnum ) {
		v.kind = TL_V_NUM;
		v.num = num;
	} else {
		v.kind = TL_V_STR;
		v.str = (UB *)s;
		v.len = (SZ)strlen(s);
	}
	er = tl_part_choose(g_tl, U(part), &v, serial);
	if ( er >= E_OK ) th_log_op("部品の値を選んだ", part);
	return er;
}

int th_part_text( const TH_UUID *part, const char *s, long len, unsigned serial )
{
	ER	er = tl_part_text(g_tl, U(part), (CONST UB *)s, (SZ)len, serial);

	if ( er >= E_OK ) th_log_op("部品に文字を入れた", part);
	return er;
}

int th_part_watch( const TH_UUID *part, unsigned tag )
{
	return tl_part_watch(g_tl, U(part), tag);
}

int th_part_unwatch( const TH_UUID *part )
{
	return tl_part_unwatch(g_tl, U(part));
}

int th_func_add( const TH_UUID *win, const char *name, unsigned flags, unsigned tag, int *item )
{
	UINT	f = 0;
	INT	it = 0;
	ER	er;

	if ( flags & 1 ) f |= TL_F_CHANGES;
	if ( flags & 2 ) f |= TL_F_SELECTION;
	er = tl_func_add(g_tl, U(win), (CONST UB *)name, f, NULL, tag, &it);
	*item = it;
	return er;
}

int th_func_del( int item )
{
	return tl_func_del(g_tl, item);
}

int th_func_take( int item, int *call )
{
	INT	c = 0;
	ER	er = tl_func_take(g_tl, item, &c);

	*call = c;
	return er;
}

int th_func_text( int call, char **s, long *len )
{
	UB	*t = NULL;
	SZ	n = 0;
	ER	er = tl_func_text(g_tl, call, &t, &n);

	*s = (char *)t;
	*len = (long)n;
	return er;
}

int th_func_end( int call, int ok )
{
	return tl_func_end(g_tl, call, ok ? E_OK : E_ABORT);
}

int th_func_call( void )
{
	return g_fcall;
}

int th_func_target( int call, TH_UUID *win, unsigned *target, int *nobj )
{
	UINT	t = 0;
	INT	n = 0;
	ER	er = tl_func_target(g_tl, call, (TS_UUID *)win, &t, &n);

	*target = t;
	*nobj = n;
	return er;
}

int th_func_obj( int call, int i, TH_UUID *obj, unsigned *kind )
{
	UINT	k = 0;
	ER	er = tl_func_obj(g_tl, call, i, (TS_UUID *)obj, &k);

	*kind = k;
	return er;
}

int th_func_obj_read( int call, int i, char **s, long *len )
{
	UB	*b = NULL;
	SZ	n = 0;
	ER	er = tl_func_obj_read(g_tl, call, i, &b, &n);

	*s = (char *)b;
	*len = (long)n;
	return er;
}

int th_func_obj_write( int call, int i, const char *s, long len )
{
	TS_UUID	o;
	UINT	kind = 0;
	ER	er = tl_func_obj(g_tl, call, i, &o, &kind);

	/* the person's log and own object are not written even when a call hands them */
	if ( er >= E_OK && ( er = th_log_guard((TH_UUID *)&o) ) < E_OK ) return er;
	er = tl_func_obj_write(g_tl, call, i, (CONST UB *)s, (SZ)len);
	if ( er >= E_OK ) th_log_op("〈機能〉の実身に書いた", (TH_UUID *)&o);
	return er;
}

int th_func_step( int call, int done, int total )
{
	return tl_func_step(g_tl, call, done, total);
}

int th_peek_ask( void )
{
	return tl_peek_ask(g_tl);
}

int th_open( const TH_UUID *obj, int unseen, TH_UUID *proc )
{
	return tl_obj_open_proc(g_tl, U(obj), unseen ? TL_O_UNSEEN : 0, (TS_UUID *)proc);
}

/* ---------------------------------------------------------------- the desktop */

int th_msg( const char *s )
{
	return wm_msg_put(s);
}

int th_ask( int panel, const char *const *lines, int n )
{
	UI	u;
	T_OBCRE	c;
	TS_UUID	ch;
	INT	a;

	memset(&u, 0, sizeof(u));
	if ( ui_uuid(TACL_BOX_UUID, &u.box) < E_OK ) return E_NOEXS;
	/* a channel of its own, so that what the run waits for is not read by the panel */
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) return E_NOMEM;
	u.port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( u.port <= 0 ) {
		(void)ob_del_obj(&ch);
		return E_OBJ;
	}
	u.kw = g_kw;
	a = ui_ask(&u, panel, lines, n);
	ob_cls_obj(u.port);
	(void)ob_del_obj(&ch);
	return a;
}

/* ---------------------------------------------------------------- the seal */

/*
 * Where the 付箋 the run came from is, what it said, and the leave it
 * has now: g_seal.ok when scope is what the person gave this script as
 * it is (sealed and fitting, or just allowed). A run with no 付箋 keeps
 * what is allowed for this run only, and is asked again the next time.
 */
static struct {
	int		where;			/* TH_SEAL_* */
	TS_UUID		holder;
	TS_UUID		vobjid;
	char		*data;			/* the 付箋's 固有データ, NULL none */
	const TH_RUN	*run;
	TS_UUID		user;
	char		hash[TSL_HASH_HEX];
	char		scope[TSL_SCOPE_MAX];
	int		ok;
	char		*halt;			/* a step's script not as its route was pinned: why, NULL fits */
} g_seal;

/*
 * The record 0 of the script and of every module it imports, as they
 * were read for its hash (seal_now): what the run then reads them from
 * (th_src_take), so that what runs is what was hashed, however they are
 * written in between.
 */
typedef struct {
	TS_UUID		u;
	unsigned char	*rec;
	long		len;
} KEPT;

static KEPT	*g_kept;
static int	g_nkept, g_capkept;

static KEPT *kept_of( const TS_UUID *u )
{
	int	i;

	for ( i = 0; i < g_nkept; i++ ) {
		if ( memcmp(&g_kept[i].u, u, sizeof(*u)) == 0 ) return &g_kept[i];
	}
	return NULL;
}

static unsigned char *bytes_dup( const unsigned char *b, long n )
{
	unsigned char	*c = (unsigned char *)malloc((size_t)n + 1);

	if ( c == NULL ) return NULL;
	if ( n > 0 ) memcpy(c, b, (size_t)n);
	c[n] = 0;
	return c;
}

static int kept_put( const TS_UUID *u, const unsigned char *rec, long len )
{
	KEPT	*k = kept_of(u);

	if ( k != NULL ) return E_OK;
	if ( g_nkept == g_capkept ) {
		int	nc = ( g_capkept == 0 ) ? 8 : g_capkept * 2;
		KEPT	*nk = (KEPT *)realloc(g_kept, sizeof(KEPT) * (size_t)nc);

		if ( nk == NULL ) return E_NOMEM;
		g_kept = nk;
		g_capkept = nc;
	}
	k = &g_kept[g_nkept];
	k->u = *u;
	k->rec = bytes_dup(rec, len);
	k->len = len;
	if ( k->rec == NULL ) return E_NOMEM;
	g_nkept++;
	return E_OK;
}

/* The reader tsl_digest is given: record 0 read now, and kept */
static int kept_read( void *arg, const TS_UUID *u, unsigned char **rec, long *len )
{
	KEPT	*k = kept_of(u);
	int	er;

	(void)arg;
	if ( k != NULL ) {
		*rec = bytes_dup(k->rec, k->len);
		*len = k->len;
		return ( *rec != NULL ) ? E_OK : E_NOMEM;
	}
	er = th_rec_read((const TH_UUID *)u, 0, 0, rec, len);
	if ( er < E_OK ) return er;
	return kept_put(u, *rec, *len);
}

int th_src_take( const TH_UUID *u, unsigned char **buf, long *len )
{
	KEPT	*k = kept_of(U(u));

	*buf = NULL;
	*len = 0;
	if ( k == NULL ) return E_NOEXS;
	*buf = bytes_dup(k->rec, k->len);
	*len = k->len;
	return ( *buf != NULL ) ? E_OK : E_NOMEM;
}

const char *th_seal_halt( void )
{
	return g_seal.halt;
}

void th_seal_origin( int where, const TH_UUID *holder, const TH_UUID *vobjid, const char *data )
{
	free(g_seal.data);
	g_seal.data = NULL;
	g_seal.where = where;
	memset(&g_seal.holder, 0, sizeof(g_seal.holder));
	memset(&g_seal.vobjid, 0, sizeof(g_seal.vobjid));
	if ( holder != NULL ) memcpy(&g_seal.holder, holder, sizeof(g_seal.holder));
	if ( vobjid != NULL ) memcpy(&g_seal.vobjid, vobjid, sizeof(g_seal.vobjid));
	if ( where == TH_SEAL_LINK && data == NULL && holder != NULL && vobjid != NULL ) {
		g_seal.data = th_link_data(holder, vobjid);
	} else if ( data != NULL ) {
		g_seal.data = strdup(data);
	}
}

/* A character reference or one of the five entities at s: the code point, *p_n the bytes it takes; -1 none */
static long ref_at( const char *s, int *p_n )
{
	static const struct { const char *e; char c; } ent[] = {
		{ "&quot;", '"' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' }, { "&apos;", '\'' },
	};
	const char	*e;
	char		*end;
	long		v;
	int		i;

	for ( i = 0; i < (int)( sizeof(ent) / sizeof(ent[0]) ); i++ ) {
		size_t	l = strlen(ent[i].e);

		if ( strncmp(s, ent[i].e, l) == 0 ) {
			*p_n = (int)l;
			return ent[i].c;
		}
	}
	if ( s[0] != '&' || s[1] != '#' || ( e = strchr(s, ';') ) == NULL || e - s > 12 ) return -1;
	v = ( s[2] == 'x' || s[2] == 'X' ) ? strtol(s + 3, &end, 16) : strtol(s + 2, &end, 10);
	if ( end != e ) return -1;
	*p_n = (int)( e - s ) + 1;
	return v;
}

/* An attribute's value with its references made letters again, ending in 0; NULL no memory */
static char *attr_text( const char *s, size_t n )
{
	char	*o = (char *)malloc(n * 4 + 1);
	size_t	i = 0, k = 0;

	if ( o == NULL ) return NULL;
	while ( i < n ) {
		int	l = 0;
		long	c = ( s[i] == '&' ) ? ref_at(s + i, &l) : -1;

		if ( c < 0 ) {
			o[k++] = s[i++];
			continue;
		}
		i += (size_t)l;
		if ( c < 0x80 ) {
			o[k++] = (char)c;
		} else if ( c < 0x800 ) {
			o[k++] = (char)( 0xC0 | ( c >> 6 ) );
			o[k++] = (char)( 0x80 | ( c & 0x3F ) );
		} else if ( c < 0x10000 ) {
			o[k++] = (char)( 0xE0 | ( c >> 12 ) );
			o[k++] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
			o[k++] = (char)( 0x80 | ( c & 0x3F ) );
		} else {
			o[k++] = (char)( 0xF0 | ( c >> 18 ) );
			o[k++] = (char)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
			o[k++] = (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
			o[k++] = (char)( 0x80 | ( c & 0x3F ) );
		}
	}
	o[k] = 0;
	return o;
}

/* The data of the entry "tacl" of an applist (JSON), unescaped, in memory of its own; NULL none */
static char *apl_tacl_data( const char *apl, size_t n )
{
	T_JSON	root, e, d;
	UB	*o;
	INT	l;

	if ( apl == NULL || n == 0 || js_parse((CONST UB *)apl, (INT)n, &root) < E_OK
	  || js_get(&root, TACL_APP_ID, &e) < E_OK || js_get(&e, "data", &d) < E_OK || js_type(&d) != JS_STRING ) {
		return NULL;
	}
	o = (UB *)malloc((size_t)d.len + 1);
	if ( o == NULL ) return NULL;
	l = js_str(&d, o, d.len + 1);
	if ( l < 0 ) {
		free(o);
		return NULL;
	}
	return (char *)o;
}

char *th_link_data( const TH_UUID *parent, const TH_UUID *vobjid )
{
	unsigned char	*rec = NULL;
	long		len = 0;
	char		vs[TS_UUID_STRLEN + 1], want[TS_UUID_STRLEN + 16], *t, *at, *out = NULL;

	if ( th_rec_read(parent, 0, 0, &rec, &len) < E_OK || rec == NULL || len <= 0 ) {
		free(rec);
		return NULL;
	}
	t = (char *)realloc(rec, (size_t)len + 1);
	if ( t == NULL ) {
		free(rec);
		return NULL;
	}
	t[len] = 0;
	ts_uuid_text(U(vobjid), vs);
	snprintf(want, sizeof(want), "vobjid=\"%s\"", vs);
	for ( at = strstr(t, want); at != NULL && out == NULL; at = strstr(at + 1, want) ) {
		char	*l = at, *e, *a;

		/* the <link> it is in: from its start to its end, the applist attribute within */
		while ( l > t && strncmp(l, "<link", 5) != 0 ) l--;
		if ( strncmp(l, "<link", 5) != 0 || ( e = strchr(at, '>') ) == NULL ) continue;
		for ( a = strstr(l, " applist=\""); a != NULL && a < e; a = NULL ) {
			char	*v = a + 10, *q = strchr(v, '"'), *j;

			if ( q == NULL || q > e ) break;
			j = attr_text(v, (size_t)( q - v ));
			if ( j != NULL ) out = apl_tacl_data(j, strlen(j));
			free(j);
		}
		break;
	}
	free(t);
	return out;
}

char *th_obj_data( const TH_UUID *u )
{
	char	*j = th_attr(u, "applist"), *out;

	if ( j == NULL ) return NULL;
	out = apl_tacl_data(j, strlen(j));
	free(j);
	return out;
}

/*
 * The person and the script as they are now: the user who runs it, the
 * hash of the script with the modules it imports (tsl_digest), their
 * records kept for the run to read
 */
static void seal_now( const TH_RUN *r )
{
	T_OBCRD		*crd = (T_OBCRD *)malloc(sizeof(T_OBCRD));

	memset(&g_seal.user, 0, sizeof(g_seal.user));
	if ( crd != NULL && ob_get_crd(crd) >= E_OK ) g_seal.user = crd->user;
	free(crd);
	{
		char	us[TS_UUID_STRLEN + 1], s[80];

		ts_uuid_text(&g_seal.user, us);
		snprintf(s, sizeof(s), "leave: asked of %s", us);
		th_out(s);
	}
	if ( tsl_digest(U(&r->script), kept_read, NULL, g_seal.hash) < E_OK ) strcpy(g_seal.hash, "-");
}

/* The panel of the leave asked: TRUE when the person allows it */
/*
 * The half-width columns a line of the leave's panel shows (its text
 * 500 dots wide less the margins, 8 dots a column): an item longer than
 * this would be cut off on the screen, so that what the person sees is
 * not what they allow
 */
#define ASK_COLS	56

/* The columns a character of UTF-8 starting at s takes, and its bytes in *len */
static void seal_say( const char *what, int er );

static int col_of( const char *s, int *len )
{
	unsigned char	c = (unsigned char)*s;
	int		n = 1;

	if ( c < 0x80 ) {
		*len = 1;
		return 1;
	}
	while ( ( (unsigned char)s[n] & 0xC0 ) == 0x80 ) n++;
	*len = n;
	return 2;
}

/*
 * The lines a text takes on the panel, ASK_COLS columns each, the
 * lines after the first begun with a full-width space; put after the
 * *n lines of out when they fit in max lines: FALSE when they do not
 */
static int wrap_into( char out[][192], int *n, int max, const char *text )
{
	const char	*p = text;
	int		k = *n;

	while ( *p != 0 ) {
		int	cols = 0, at = 0, len;

		if ( k >= max ) return FALSE;
		if ( p != text ) {
			strcpy(out[k], "　");	/* U+3000 */
			at = 3;
			cols = 2;
		}
		while ( *p != 0 ) {
			int	c = col_of(p, &len);

			if ( cols + c > ASK_COLS || at + len >= 192 ) break;
			memcpy(out[k] + at, p, (size_t)len);
			at += len;
			cols += c;
			p += len;
		}
		out[k][at] = 0;
		k++;
	}
	*n = k;
	return TRUE;
}

/*
 * The panel of the leave asked, every item of it on the screen whole:
 * TRUE when the person allows it, FALSE when they refuse, -1 when the
 * items cannot all be shown (then it is never asked). Each item is its
 * words, broken over as many lines as it takes; when they are more than
 * the panel's lines, the items are named instead, one after another.
 * Each line is said on the console too
 */
static int seal_ask( const char *head, const char *items, const char *why, int deny_first )
{
	const char	*lines[TACL_ASK_LINES];
	char		buf[TACL_ASK_LINES][192];
	int		n = 0, a, i, room, k, fits = TRUE;
	const char	*p;

	/* the lines for the items: all but the head, why, and the question */
	room = TACL_ASK_LINES - 2 - ( why != NULL ? 1 : 0 );
	k = 0;
	for ( p = items; fits && p != NULL && *p != 0; ) {
		const char	*e = strchr(p, ',');
		size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);
		char		hb[512];
		const char	*w = tsl_need_line(p, l, hb, sizeof(hb));

		if ( w != NULL && !tsl_is_device(p, l) ) {
			char	*line = (char *)malloc(strlen(w) + 8);

			if ( line == NULL || ( w == hb && strlen(hb) + 1 >= sizeof(hb) ) ) {
				free(line);
				fits = FALSE;
				break;
			}
			sprintf(line, "・%s", w);
			fits = wrap_into(buf, &k, room, line);
			free(line);
		}
		p = ( e != NULL ) ? e + 1 : NULL;
	}
	if ( !fits ) {
		/* named instead, the names of what is known parted by commas */
		RTBUF	t;

		memset(&t, 0, sizeof(t));
		rt_buf_str(&t, "・");
		for ( p = items; p != NULL && *p != 0; ) {
			const char	*e = strchr(p, ',');
			size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);
			char		hb[8];

			if ( tsl_need_line(p, l, hb, sizeof(hb)) != NULL && !tsl_is_device(p, l) ) {
				if ( t.n > 3 ) rt_buf_str(&t, "、");
				rt_buf_add(&t, p, (INT)l);
			}
			p = ( e != NULL ) ? e + 1 : NULL;
		}
		k = 0;
		fits = !t.bad && wrap_into(buf, &k, room, t.s);
		rt_buf_free(&t);
		if ( !fits ) {
			seal_say("the leave cannot be shown whole on the panel", E_LIMIT);
			return -1;
		}
	}
	lines[n++] = head;
	for ( i = 0; i < k; i++ ) lines[n++] = buf[i];
	if ( why != NULL ) lines[n++] = why;
	lines[n++] = "許可しますか";
	for ( i = 0; i < n; i++ ) {
		char	s[224];

		snprintf(s, sizeof(s), "leave: line %s", lines[i]);
		th_out(s);
	}
	while ( n < TACL_ASK_LINES ) lines[n++] = " ";
	a = th_ask(deny_first ? TACL_PN_LEAVE_NO : TACL_PN_LEAVE, lines, n);
	return a == TACL_B_ALLOW;
}

/* What the leave's check said last, for the log of runs */
static char	g_seal_said[160];

static void seal_say( const char *what, int er )
{
	char	s[160];

	snprintf(s, sizeof(s), "leave: %s (%d)", what, er);
	th_out(s);
	snprintf(g_seal_said, sizeof(g_seal_said), "%s", what);
}

/* What the run's script declares, for th_net_leave: kept from th_seal_check on, read by the jobs' threads */
static char	*g_net_needs;

int th_net_leave( const char *host )
{
	const char	*p = ( g_net_needs != NULL ) ? g_net_needs : "";
	size_t		hl = strlen(host);
	int		any = 0, local = 0, named = 0;

	while ( *p != 0 ) {
		const char	*c = strchr(p, ',');
		size_t		l = ( c != NULL ) ? (size_t)( c - p ) : strlen(p);

		if ( l == 7 && strncmp(p, "network", 7) == 0 ) any = 1;
		else if ( l == 13 && strncmp(p, "network:local", 13) == 0 ) local = 1;
		else if ( l == 8 + hl && strncmp(p, "network:", 8) == 0 && strncasecmp(p + 8, host, hl) == 0 ) named = 1;
		p += l;
		if ( *p == ',' ) p++;
	}
	return ( any || named ? TH_NET_PUBLIC : 0 ) | ( local ? TH_NET_LOCAL : 0 );
}

static int seal_check( const TH_RUN *r, const char *needs );

/* The leave checked, and the run's starting line written in the log with the script's hash and what came of it */
int th_seal_check( const TH_RUN *r, const char *needs )
{
	int	er;

	g_seal_said[0] = 0;
	er = seal_check(r, needs);
	if ( g_seal_said[0] == 0 ) {
		snprintf(g_seal_said, sizeof(g_seal_said), "%s", ( er < E_OK ) ? "refused"
			 : ( r->mode == TH_RUN_STEP ) ? "pinned by the route" : "nothing to allow");
	} else if ( r->mode == TH_RUN_STEP && er >= E_OK ) {
		snprintf(g_seal_said, sizeof(g_seal_said), "pinned by the route");
	}
	th_log_leave(g_seal.hash, ( needs != NULL ) ? needs : "", g_seal_said);
	return er;
}

static int seal_check( const TH_RUN *r, const char *needs )
{
	char		want[TSL_SCOPE_MAX], head[256], *name;
	const char	*why;
	TSL_SEAL	*s;
	const char	*nd = ( needs != NULL ) ? needs : "";
	int		allowed;

	free(g_net_needs);
	g_net_needs = strdup(nd);
	g_seal.run = r;
	g_seal.ok = 0;
	g_seal.scope[0] = 0;
	seal_now(r);
	if ( r->mode == TH_RUN_STEP ) {
		char	w[320];

		/*
		 * a step of a route runs with the rights of the person who started
		 * it, asked of no one: only the script and what it declares as they
		 * were pinned when that person started the route (route.h), hashed
		 * from the records the run reads
		 */
		if ( route_pin_check((CONST TS_UUID *)&r->route, U(&r->script), g_seal.hash, w, sizeof(w)) < E_OK ) {
			free(g_seal.halt);
			g_seal.halt = strdup(w[0] != 0 ? w : "台本を確かめられません");
			seal_say("the step is not as its route was started", E_OACV);
			return E_OACV;
		}
		g_seal.ok = 1;
		return E_OK;
	}
	if ( tsl_scope_of(nd, want, sizeof(want)) < 0 ) {
		seal_say("the leave declared is too long to be sealed", E_LIMIT);
		return E_LIMIT;
	}
	s = (TSL_SEAL *)malloc(sizeof(TSL_SEAL));
	if ( s == NULL ) return E_NOMEM;
	if ( g_seal.where == TH_SEAL_NONE ) {
		why = "付箋から動かしていないので、動かすたびに尋ねます";
	} else if ( !tsl_seal_read(g_seal.data, s) ) {
		why = "この付箋ではまだ許可していません";
	} else if ( memcmp(&s->user, &g_seal.user, sizeof(s->user)) != 0
		 || !tsl_seal_fits(s, U(&r->script), g_seal.data, &g_seal.holder, &g_seal.vobjid) ) {
		why = "付箋の封印が合いません(ほかの所から写した付箋か、ほかの利用者の許可です)";
		seal_say("the seal does not fit", E_OBJ);
	} else if ( strcmp(s->hash, g_seal.hash) != 0 ) {
		why = "許可した後に、台本が書き換えられています";
		seal_say("the script was changed", E_OBJ);
	} else {
		strcpy(g_seal.scope, s->scope);
		g_seal.ok = 1;
		if ( tsl_scope_covers(s->scope, nd) ) {
			free(s);
			seal_say("sealed, as it was allowed", E_OK);
			return E_OK;
		}
		why = "台本が、許可した範囲より多くのことを宣言しています";
	}
	free(s);
	if ( want[0] == 0 ) {
		/* nothing to allow but devices, asked as each is written */
		return E_OK;
	}
	name = th_name(&r->script);
	snprintf(head, sizeof(head), "台本「%s」は次のことをします：", ( name != NULL ) ? name : "");
	free(name);
	seal_say(why, E_OK);
	allowed = seal_ask(head, want, why, tsl_scope_has(want, TACL_NEED_NETWORK));
	if ( allowed < 0 ) return E_LIMIT;
	if ( allowed != 1 ) {
		seal_say("refused", E_OACV);
		return E_OACV;
	}
	/* what is allowed now, and the devices allowed before for this script as it is */
	if ( g_seal.ok ) {
		const char	*p = g_seal.scope;

		while ( p != NULL && *p != 0 ) {
			const char	*e = strchr(p, ',');
			size_t		l = ( e != NULL ) ? (size_t)( e - p ) : strlen(p);
			char		w[64];

			if ( l > 7 && l < sizeof(w) && strncmp(p, "device:", 7) == 0 ) {
				memcpy(w, p, l);
				w[l] = 0;
				(void)tsl_scope_add(want, sizeof(want), w);
			}
			p = ( e != NULL ) ? e + 1 : NULL;
		}
	}
	strcpy(g_seal.scope, want);
	g_seal.ok = 1;
	seal_say("allowed", E_OK);
	(void)th_seal_record(r, nd);
	return E_OK;
}

/* The applist of metadata with the tacl entry's data made data, written back whole */
static int seal_meta( const TS_UUID *obj, const char *data )
{
	ID	k = ob_opn_obj(obj, OB_OP_ATRRD | OB_OP_ATRWR);
	UB	*m = NULL, *apl, *out;
	INT	n, an, need;
	T_JSON	root, a;
	ER	er = E_OBJ;

	if ( k <= 0 ) return ( k < 0 ) ? k : E_OBJ;
	n = ob_atr_read(k, 0, &m);
	if ( n > 0 && js_parse(m, n, &root) >= E_OK && js_get(&root, "applist", &a) >= E_OK ) {
		need = js_apl_put(a.s, a.len, TACL_APP_ID, NULL, (CONST UB *)data, 0, NULL, 0);
		apl = ( need > 0 ) ? (UB *)malloc((size_t)need + 1) : NULL;
		an = ( apl != NULL ) ? js_apl_put(a.s, a.len, TACL_APP_ID, NULL, (CONST UB *)data, 0, apl, need + 1) : -1;
		out = ( an > 0 ) ? (UB *)malloc((size_t)( n - a.len + an + 1 )) : NULL;
		if ( out != NULL ) {
			INT	at = (INT)( a.s - m );

			memcpy(out, m, (size_t)at);
			memcpy(out + at, apl, (size_t)an);
			memcpy(out + at + an, m + at + a.len, (size_t)( n - at - a.len ));
			er = ob_set_atr(k, out, (SZ)( n - a.len + an ));
		} else {
			er = E_NOMEM;
		}
		free(out);
		free(apl);
	}
	free(m);
	ob_cls_obj(k);
	return er;
}

/* The 付箋 of the link given its data, by the desktop (DT_RQ_TACL_SEAL) */
static int seal_link( const TH_RUN *r, const char *data )
{
	DTASK	q;
	T_DTREQ	rq;
	T_DTANS	an;
	char	t[2 * ( TS_UUID_STRLEN + 1 ) + 1], *name = th_name(&r->script);
	ER	er;

	dq_init(&q);
	ts_uuid_text(&g_seal.holder, t);
	t[TS_UUID_STRLEN] = '\t';
	ts_uuid_text(&g_seal.vobjid, t + TS_UUID_STRLEN + 1);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_TACL_SEAL;
	rq.target = *U(&r->script);
	rq.recno = -1;
	(void)dq_part(&q, DT_TAIL_TEXT, (CONST UB *)t, -1);
	(void)dq_part(&q, DT_TAIL_DATA, (CONST UB *)data, -1);
	(void)dq_part(&q, DT_TAIL_NAME, (CONST UB *)( name != NULL ? name : "" ), -1);
	memset(&an, 0, sizeof(an));
	er = dq_ask(&q, &rq, &an, NULL, 10000);
	dq_free(&q);
	free(name);
	return er;
}

int th_seal_record( const TH_RUN *r, const char *needs )
{
	char	*seal = (char *)malloc(TSL_SEAL_TEXT), *data = NULL;
	ER	er;

	(void)needs;
	if ( g_seal.where == TH_SEAL_NONE || r->mode == TH_RUN_STEP ) {
		free(seal);
		return E_OK;			/* nowhere to keep it: asked again next time */
	}
	if ( seal == NULL ) return E_NOMEM;
	er = tsl_seal_make(seal, g_seal.scope, &g_seal.user, g_seal.hash, U(&r->script), g_seal.data,
			   &g_seal.holder, &g_seal.vobjid);
	if ( er < E_OK ) seal_say("the seal cannot be made", er);
	if ( er >= E_OK ) {
		data = tsl_data_sealed(g_seal.data, seal);
		if ( data == NULL ) er = E_NOMEM;
	}
	if ( er >= E_OK ) {
		er = ( g_seal.where == TH_SEAL_LINK ) ? seal_link(r, data) : seal_meta(&g_seal.holder, data);
	}
	if ( er >= E_OK ) {
		free(g_seal.data);
		g_seal.data = data;
		data = NULL;
	}
	seal_say(( g_seal.where == TH_SEAL_LINK ) ? "kept in the link's 付箋" : "kept in the object's 付箋", er);
	free(data);
	free(seal);
	return er;
}

int th_seal_device( const TH_UUID *dev )
{
	char	item[TS_UUID_STRLEN + 8], head[320], *sn, *dn;
	T_OBREF	ref;
	int	look = 0, allowed;

	if ( g_seal.run == NULL || g_seal.run->mode == TH_RUN_STEP ) return E_OK;
	if ( ob_ref_obj(U(dev), &ref) < E_OK || ref.type != OB_T_DEVICE ) return E_OK;
	look = ( ref.sub == OB_S_CAMERA || ref.sub == OB_S_SOUND );
	strcpy(item, "device:");
	ts_uuid_text(U(dev), item + 7);
	sn = th_name(&g_seal.run->script);
	dn = th_name(dev);
	if ( !( g_seal.ok && tsl_scope_has(g_seal.scope, item) ) ) {
		snprintf(head, sizeof(head), "台本「%s」はデバイス「%s」を%s", ( sn != NULL ) ? sn : "",
			 ( dn != NULL ) ? dn : item + 7, look ? "使います" : "書き換えます");
		seal_say("a device asked", E_OK);
		allowed = seal_ask(head, "", ( g_seal.where == TH_SEAL_NONE ) ? "付箋から動かしていないので、動かすたびに尋ねます"
				   : "このデバイスはまだ許可していません", 0);
		if ( allowed != 1 ) {
			free(sn);
			free(dn);
			seal_say("the device refused", E_OACV);
			return E_OACV;
		}
		if ( !g_seal.ok ) g_seal.scope[0] = 0;
		g_seal.ok = 1;
		if ( tsl_scope_add(g_seal.scope, sizeof(g_seal.scope), item) >= 0 ) {
			(void)th_seal_record(g_seal.run, NULL);
		}
	}
	/* the mark of a camera or a microphone in use is put up where it is read (th_mark_begin) */
	free(sn);
	free(dn);
	return E_OK;
}

int th_seal_extra( const TH_UUID *mod )
{
	char		head[384], *sn, *mn;
	unsigned char	*rec = NULL;
	long		len = 0;
	int		allowed, er;

	if ( g_seal.run == NULL ) return E_OK;		/* no leave asked for this run: nothing it holds is wider */
	if ( g_seal.run->mode == TH_RUN_STEP ) {
		seal_say("a module not pinned with its route refused", E_OACV);
		return E_OACV;
	}
	sn = th_name(&g_seal.run->script);
	mn = th_name(mod);
	snprintf(head, sizeof(head), "台本「%s」は、許可したときに含まれていなかった台本「%s」を読み込みます",
		 ( sn != NULL ) ? sn : "", ( mn != NULL ) ? mn : "");
	free(sn);
	free(mn);
	seal_say("a module asked", E_OK);
	allowed = seal_ask(head, "", "読み込んだ台本は、この台本の権限で動きます", 0);
	if ( allowed != 1 ) {
		seal_say("the module refused", E_OACV);
		return E_OACV;
	}
	/* allowed for this run: kept, so that it is read once and asked of once */
	er = th_rec_read(mod, 0, 0, &rec, &len);
	if ( er >= E_OK ) er = kept_put(U(mod), rec, len);
	free(rec);
	return er;
}

/* ---------------------------------------------------------------- the sandbox */

int th_sandbox( int network, int device, int spawn )
{
	UINT	groups = TS_SBX_GPU | TS_SBX_SYS;
	char	t[80];

	if ( !network ) groups |= TS_SBX_NET;
	if ( !device ) groups |= TS_SBX_DEV;
	/* a program declared to be started: which one is tacl_v8.cc's to tell, the children restricted as this is */
	if ( !spawn ) groups |= TS_SBX_PROC;
	/* the screen's key the leave to work other windows is asked through, held before the devices close */
	(void)tl_screen_hold(g_tl);
	if ( ts_sandbox_enter(groups, TS_SBX_REFUSE) != 0 ) {
		snprintf(t, sizeof(t), "the sandbox (%x) cannot be entered", (unsigned)groups);
		th_out(t);
		return E_SYS;
	}
	snprintf(t, sizeof(t), "sandbox %x", (unsigned)ts_get_sbx());
	th_out(t);
	return E_OK;
}
