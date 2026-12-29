/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_int.h
 *	What the files of the group v8 (ktest_v8*.c) give one another: the
 *	test server and its tables (ktest_v8_srv.c), the browser started and
 *	looked at (ktest_v8_lib.c), and the tests ktest_v8() runs.
 */

#ifndef __KTEST_V8_INT_H__
#define __KTEST_V8_INT_H__

#include "ktest.h"
#include "tstdlib.h"
#include <ts/proc.h>
#include <tk/dbgspt.h>
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/so.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/wm.h>
#include <ts/disp.h>
#include <ts/hid.h>
#include <ts/part.h>
#include <ts/tray.h>
#include <ts/xfu.h>
#include <ts/snd.h>
#include <ts/cam.h>
#include <ts/dt.h>
#include <ts/usb.h>
#include "tkernel/pfalloc.h"
#include <ts/blk.h>
#include <ts/tsfsblk.h>
#include <ts/lockup.h>
#include <ts/sbx.h>
#if defined(_QEMU_VIRT_) || defined(X64)
#include "../../device/usb/usbdev.h"
#include "../../device/gpu/gpudev.h"
#include "../../device/disp/disp_hw.h"
#include <tk/smem.h>
#include "../../device/usb/vhc.h"
#endif
#include "../../application/desktop/desktop.h"

/* The kernel's command line (/chosen/bootargs, the ESP's cmdline.txt) */
IMPORT UB	knl_bootargs[];

#define RUN_TMO		600000		/* ms: the interpreter (--jitless) under TCG */
#define SKPROG		"/boot/SKIAPROG.ELF"	/* on the volume when the browser's engine is built (make BROWSER=1) */

/*
 * What the browser and the test programs write for the tests is under
 * /tmp: they run as the person at the machine, and /boot is the
 * administrators' alone (design 7.2). What the tests themselves write
 * (the screens, *.PPM) stays on /boot, which the host can read.
 */
#define BRREADY		"/tmp/BROWSER.RDY"
#define BRSET		"/tmp/BRSET.TXT"	/* what 〈設定〉's window shows ("setstep=dump:") */
#define BRPROCS		"/tmp/BRPROCS.TXT"	/* what the renderers did ("procs=") */

/* ---------------------------------------------------------------- the test server (ktest_v8_srv.c) */

#define HTTP_PORT	18080		/* test_browser; test_desk the next */
#define LOOPBACK	0x7f000001UL
#define SEEN_MAX	64

/* A request as a handler is given it */
typedef struct {
	INT		s;		/* the connection */
	CONST char	*path;
	CONST char	*req;		/* the whole of it, its body too */
	INT		n;		/* its length */
} SRV_REQ;

/*
 * What is answered for a path. 'fn', when there is one, is called first.
 * With a body, 'head' is the status line and the header lines as far as
 * the name of the length, and the length and the body follow; without
 * one, 'head' is the whole answer, or NULL when 'fn' gives it.
 */
typedef struct {
	CONST char	*path;		/* NULL: the end of the table */
	INT		how;		/* SRV_SAME... */
	CONST char	*head;
	CONST void	*body;
	SZ		size;		/* the body's; 0: a text */
	void		(*fn)( CONST SRV_REQ *r );
} SRV_ENT;

#define SRV_SAME	0		/* the path itself */
#define SRV_QUERY	1		/* the path itself, or with "?..." after it */
#define SRV_BEGIN	2		/* every path that begins so */

#define SRV_LEN		"Content-Length: "
#define SRV_OK(type)	"HTTP/1.1 200 OK\r\nContent-Type: " type "\r\n"
#define SRV_HTML	SRV_OK("text/html; charset=utf-8")
#define SRV_FRESH	SRV_HTML "Cache-Control: no-store\r\n"
/* the cookies of a sign-in: two long-lived ones, one hidden from scripts, and one of the session */
#define SRV_SIGNIN	"Set-Cookie: SID=login; Max-Age=86400; Path=/; HttpOnly\r\n" \
			"Set-Cookie: SIDJS=login; Max-Age=86400; Path=/\r\n" \
			"Set-Cookie: SS=sess; Path=/\r\n"

#define SRV_BODY(path, how, head, text)	{ path, how, head SRV_LEN, text, 0, NULL }
#define SRV_TEXT(path, type, text)	SRV_BODY(path, SRV_SAME, SRV_OK(type), text)
#define SRV_PAGE(path, text)		SRV_BODY(path, SRV_SAME, SRV_HTML, text)
#define SRV_DATA(path, type, data)	{ path, SRV_SAME, SRV_OK(type) SRV_LEN, data, sizeof(data), NULL }
#define SRV_SAYS(path, how, answer)	{ path, how, answer, NULL, 0, NULL }
#define SRV_CALL(path, fn)		{ path, SRV_SAME, NULL, NULL, 0, fn }

IMPORT CONST SRV_ENT	v8_srv_win[], v8_srv_keep[], v8_srv_page[], v8_srv_input[], v8_srv_gpu[], v8_srv_media[];
IMPORT CONST SRV_ENT	v8_srv_net[], v8_srv_store[], v8_srv_sw[], v8_srv_ext[], v8_srv_dev[], v8_srv_proc[];

IMPORT volatile BOOL	srv_stop;
IMPORT volatile INT	srv_seen;
IMPORT char		srv_path[SEEN_MAX][40];
IMPORT char	srv_body[128];		/* what the last POST carried */
IMPORT void srv_put( INT s, CONST char *t );
IMPORT void srv_num( char *b, UW v, INT base );
IMPORT void srv_sha1( CONST UB *m, INT n, UB out[20] );
IMPORT void srv_base64( CONST UB *m, INT n, char *out );
IMPORT BOOL srv_wait( INT s, INT ms );
IMPORT BOOL srv_read( INT s, UB *p, INT n );
IMPORT volatile BOOL	push_busy;		/* a push task has a connection */
IMPORT BOOL		srv_taken;		/* the connection is another task's to close */
IMPORT INT		srv_family;
IMPORT BOOL srv_start( UH port );
IMPORT void srv_end( void );
IMPORT BOOL srv_begins( CONST char *s, CONST char *p );
IMPORT void srv_keep( INT s );
IMPORT void srv_body_out( INT s, CONST char *head, CONST void *body, SZ size );

/* ---------------------------------------------------------------- the browser and the screen (ktest_v8_lib.c) */

IMPORT char	brmeta[KT_META_ROOM + 1];
IMPORT ID	mem_pid;		/* the browser run_browser started */
IMPORT CONST char *shot_later;	/* a second screen, shot_wait ms after the first */
IMPORT INT	shot_wait;
IMPORT void	(*shot_then)( void );	/* what is done to the page after the screens */
IMPORT char	brarg[1536];
IMPORT INT find_text( CONST char *s, INT n, CONST char *w );
IMPORT INT read_meta( CONST TS_UUID *u );
IMPORT INT read_title( void );
IMPORT BOOL window_of( CONST TS_UUID *u, TS_UUID *win );
IMPORT INT run_browser( CONST TS_UUID *page, CONST char *lines, CONST char *shot,
			void (*check)( CONST TS_UUID *page ) );
IMPORT BOOL make_page_text( CONST char *paras, TS_UUID *page );
IMPORT BOOL make_page( CONST char *url, TS_UUID *page );
IMPORT INT read_text( CONST TS_UUID *page );
IMPORT UW lag_now( void );
IMPORT ER ask_open( CONST TS_UUID *u, T_DTANS *an, UW *p_lag );
#define BAR_H		0		/* the page fills the work area; the address is on the tool panel (br_main.cc) */
IMPORT BOOL near_rgb( UW a, UW b, INT tol );
IMPORT UW screen_px( INT x, INT y );
IMPORT INT count_px( CONST T_OBWPOS *wp, UW rgb, INT tol, INT step );

/*
 * What the screen shows, waited for: 'cond' reads the screen every 100 ms
 * until it says that what is wanted is there, for at most 'ms'. A loaded
 * machine draws and takes input later than an idle one, so a check looks
 * until the state comes instead of once after a fixed time; it ends as
 * soon as the state is there. What the last call of 'cond' read stays in
 * 'arg' for the test to judge. The time waited, or -1 when it never came.
 */
#define SCREEN_WAIT	20000		/* the most a check waits for the screen */
IMPORT INT screen_wait( BOOL (*cond)( void *arg ), void *arg, INT ms );

/* A point of the work area (from its top left) and the colour it should have, within 'tol' */
typedef struct {
	INT	x, y;
	UW	rgb;
	INT	tol;
} PX_AT;

#define PX_EVERY	0xFFFFFFFF	/* every point waited for */
IMPORT void px_wait( CONST T_OBWPOS *wp, CONST PX_AT *at, INT n, UW mask, INT *ok, CONST char *CONST *name, INT ms );

/* Colours counted in the work area (count_px), and what the counts should come to */
typedef struct {
	CONST T_OBWPOS	*wp;
	CONST UW	*rgb;
	INT		n;
	INT		*out;		/* the counts last made */
	INT		tol, step;
	INT		want;		/* PX_SOME: each > 0, PX_NONE: each 0 */
} PX_COUNT;

#define PX_SOME		1
#define PX_NONE		0
IMPORT BOOL px_counted( void *arg );
IMPORT BOOL desk_up( void );
IMPORT void desk_down( void );
IMPORT void hid_ev( UINT type, UINT code, INT x, INT y, UINT mods, INT dz );
IMPORT void type_key( UINT code, UINT mods );
IMPORT BOOL asked_for( CONST char *p, INT ms );
IMPORT UW px_wait1( CONST T_OBWPOS *wp, INT x, INT y, UW rgb, INT tol, INT ms, CONST char *what );
IMPORT void caret_press( CONST TS_UUID *page );
IMPORT INT seen_count( CONST char *p );
IMPORT BOOL stuck_window( CONST TS_UUID *page, T_OBWPOS *wp );
IMPORT BOOL title_came( CONST TS_UUID *win, CONST char *w, INT ms );
IMPORT INT saved_links( void );
IMPORT void share_press( INT x, INT y );
IMPORT BOOL msg_came( CONST char *w, INT ms );
IMPORT void not_came( CONST char *what );
IMPORT INT set_read( char *out, INT max );
IMPORT INT panels_up( void );
IMPORT void panel_corner( CONST T_OBWPOS *wp, INT pw, INT ph, INT *px, INT *py );
IMPORT BOOL panel_came( INT was, INT ms );
IMPORT char	procs_text[2048];
IMPORT BOOL boot_word( CONST char *w );

/* ---------------------------------------------------------------- the tests, by file */

/* ktest_v8_win.c */
IMPORT void test_browser( void );
IMPORT void test_blink_hide( void );
IMPORT void test_blink_print( void );
IMPORT void test_blink_subaddr( void );
IMPORT void test_blink_windows( void );
IMPORT void test_blink_spa( void );
IMPORT void test_blink_ui( void );
IMPORT void test_blink_pdf( void );
IMPORT void test_blink_menu( void );
IMPORT void test_blink_home( void );
IMPORT void test_blink_stuck( void );
IMPORT void test_blink_tool( void );
IMPORT void test_blink_frame( void );
IMPORT void test_desk( void );

/* ktest_v8_keep.c */
IMPORT void test_blink_keep( void );
IMPORT void test_blink_pw( void );
IMPORT void test_blink_settings( void );
IMPORT void test_blink_clear( void );
IMPORT void test_blink_users( void );
IMPORT void test_blink_history( void );
IMPORT void test_blink_hist_many( void );
IMPORT void test_blink_hsts( void );
IMPORT void test_blink_dl( void );
IMPORT void test_blink_dlatt( void );
IMPORT void test_blink_dlmime( void );
IMPORT void test_blink_dlslow( void );
IMPORT void test_blink_autofill( void );

/* ktest_v8_page.c */
IMPORT void test_blink( void );
IMPORT void test_blink_image( void );
IMPORT void test_blink_mem( void );
IMPORT void test_blink_wasm( void );
IMPORT void test_blink_worker( void );
IMPORT void test_blink_iframe( void );
IMPORT void test_blink_api( void );
IMPORT void test_blink_shared( void );
IMPORT void test_blink_session( void );
IMPORT void test_blink_owl( void );
IMPORT void test_blink_glw( void );
IMPORT void test_blink_csp( void );
IMPORT void test_blink_hist( void );
IMPORT void test_blink_api2( void );
IMPORT void test_blink_coi( void );
IMPORT void test_blink_api3( void );
IMPORT void test_blink_api4( void );
IMPORT void test_blink_api5( void );
IMPORT void test_blink_face( void );
IMPORT void test_blink_ai( void );
IMPORT void test_blink_iwa( void );
IMPORT void test_blink_aa( void );
IMPORT void test_blink_zone( void );
IMPORT void test_blink_jit( void );

/* ktest_v8_input.c */
IMPORT void test_blink_input( void );
IMPORT void test_blink_caret( void );
IMPORT void test_blink_ctrll( void );
IMPORT void test_blink_hwheel( void );
IMPORT void test_blink_barstep( void );
IMPORT void test_blink_dialog( void );
IMPORT void test_blink_clip( void );
IMPORT void test_blink_file( void );
IMPORT void test_blink_drag( void );
IMPORT void test_blink_urldrag( void );
IMPORT void test_blink_clipa( void );
IMPORT void test_blink_find( void );
IMPORT void test_blink_dir( void );
IMPORT void test_blink_spell( void );

/* ktest_v8_gpu.c */
IMPORT void test_blink_gpu( void );
IMPORT void test_blink_gpuproc( void );
IMPORT void test_blink_gsurf( void );
IMPORT void test_blink_gpulost( void );
IMPORT void test_blink_glproc( void );
IMPORT void test_blink_gltex( void );
IMPORT void test_blink_gpuwgpu( void );
IMPORT void test_blink_webgpu( void );
IMPORT void test_blink_webnn( void );
IMPORT void test_blink_wgw( void );
IMPORT void test_blink_glgpu( void );
IMPORT void test_blink_v3dfall( void );

/* ktest_v8_media.c */
IMPORT void test_blink_media( void );
IMPORT void test_blink_codecs( void );
IMPORT void test_blink_mpa( void );
IMPORT void test_blink_wv( void );
IMPORT void test_blink_av1( void );
IMPORT void test_blink_mseav1( void );
IMPORT void test_blink_mchunk( void );
IMPORT void test_blink_speech( void );
IMPORT void test_blink_audio( void );

/* ktest_v8_net.c */
#ifdef KT_NET_USER
IMPORT UW   user_net_addr( void );
#endif
IMPORT void test_site( void );
IMPORT void test_blink_socket( void );
IMPORT void test_blink_ipv6( void );
IMPORT void test_https( void );
IMPORT void test_http3( void );
IMPORT void test_netswitch( void );

/* ktest_v8_store.c */
IMPORT void test_blink_storage( void );
IMPORT void test_blink_cache( void );
IMPORT void test_blink_cachekeep( void );
IMPORT void test_blink_cachefull( void );
IMPORT void test_blink_csevict( void );
IMPORT void test_blink_csquota( void );
IMPORT void test_blink_csvolume( void );
IMPORT void test_blink_cspersist( void );
IMPORT void test_blink_cachecut( void );
IMPORT void test_blink_fsa( void );
IMPORT void test_blink_cookie( void );
IMPORT void test_blink_storebusy( void );
IMPORT void test_blink_cookieshare( void );
IMPORT void test_blink_storeshare( void );
IMPORT void test_blink_storelog( void );
IMPORT void test_blink_idb( void );

/* ktest_v8_sw.c */
IMPORT void test_blink_sw( void );
IMPORT void test_blink_swidle( void );
IMPORT void test_blink_swframe( void );
IMPORT void test_blink_swredir( void );
IMPORT void test_blink_notify( void );
IMPORT void test_blink_push( void );
IMPORT void test_blink_sync( void );

/* ktest_v8_ext.c */
IMPORT void test_blink_ext( void );
IMPORT void test_blink_ubol( void );

/* ktest_v8_dev.c */
IMPORT void test_blink_devices( void );
IMPORT void test_blink_capture( void );
IMPORT void test_blink_serial( void );
IMPORT void test_blink_rtc( void );
IMPORT void test_blink_meet( void );
IMPORT void test_blink_share( void );
IMPORT void test_blink_share2( void );
IMPORT void test_blink_pad( void );
IMPORT void test_blink_midi( void );
IMPORT void test_blink_mic( void );
IMPORT void test_blink_wam( void );
IMPORT void test_blink_cam( void );
IMPORT void test_blink_cam_mjpeg( void );
IMPORT void test_blink_webusb( void );
IMPORT void test_blink_webhid( void );
IMPORT void test_blink_webusb_iso( void );

/* ktest_v8_proc.c */
IMPORT void test_blink_mp( void );
IMPORT void test_blink_crashlog( void );
IMPORT void test_blink_mpnest( void );
IMPORT void test_blink_mpleave( void );
IMPORT void test_blink_mpnav( void );
IMPORT void test_blink_mpeme( void );
IMPORT void test_blink_cdmproc( void );
IMPORT void test_blink_cdmframe( void );
IMPORT void test_blink_mpck( void );
IMPORT void test_blink_mpsock( void );
IMPORT void test_blink_sbx( void );
IMPORT void test_blink_webtransport( void );
IMPORT void test_blink_mpkeep( void );
IMPORT void test_blink_mpstore( void );
IMPORT void test_blink_sbxobj( void );
IMPORT void test_blink_sbxgpu( void );
IMPORT void test_blink_vdecgpu( void );
IMPORT void test_blink_devprobe( void );

#endif /* __KTEST_V8_INT_H__ */
