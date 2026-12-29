/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_lib.c
 *	What the tests of ブラウザ share: page objects made and read, the
 *	browser started and waited for, its windows found, the keys and the
 *	pointer sent to it, the colours on the screen looked at.
 */

#include "ktest_v8_int.h"

#ifndef KT_BR_WAIT
#define KT_BR_WAIT	120		/* s: how long BRREADY is waited for (make KT_BR_WAIT=<s> on a slow CPU) */
#endif
#define BR_TRIES	( KT_BR_WAIT * 10 )	/* the waits of 100 ms */
#define BRTITLE		"/tmp/BRTITLE.TXT"	/* the page's title, written by the browser as it ends */

#define BRBASE		"01a0d8c4-5b22-7b13-9d54-8a6f7e8c9d01"	/* the base in the template box */

EXPORT char	brmeta[KT_META_ROOM + 1];
EXPORT ID	mem_pid;		/* the browser run_browser started */
EXPORT CONST char *shot_later;	/* a second screen, shot_wait ms after the first */
EXPORT INT	shot_wait = 3000;
EXPORT void	(*shot_then)( void );	/* what is done to the page after the screens */
EXPORT char	brarg[1536];

EXPORT INT find_text( CONST char *s, INT n, CONST char *w )
{
	INT	i, j, k = (INT)knl_strlen(w);

	for ( i = 0; i + k <= n; i++ ) {
		for ( j = 0; j < k && s[i + j] == w[j]; j++ ) ;
		if ( j == k ) return i;
	}
	return -1;
}

/* An object's metadata into brmeta; its length */
EXPORT INT read_meta( CONST TS_UUID *u )
{
	SZ	asz = 0;
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);

	brmeta[0] = '\0';
	if ( k <= 0 ) return 0;
	if ( ob_get_atr(k, (UB *)brmeta, KT_META_ROOM, &asz) < E_OK ) asz = 0;
	ob_cls_obj(k);
	brmeta[asz] = '\0';
	return (INT)asz;
}

/*
 * The title of the page the browser showed last, which it writes into
 * BRTITLE as it ends ("title=" line), in brmeta as {"title": "<the
 * title>"}, the way a metadata member is written (not at the start, as
 * the checks look for it after it); its length. The page object does not
 * keep the title: the browser writes it there only when its home page is
 * set.
 */
EXPORT INT read_title( void )
{
	INT	fd, n = 0;

	brmeta[0] = '\0';
	fd = fs_open(BRTITLE, O_RDONLY);
	if ( fd < 0 ) return 0;
	knl_strcpy(brmeta, "{\"title\": \"");
	n = (INT)knl_strlen(brmeta);
	{
		INT	got = fs_read(fd, brmeta + n, KT_META_ROOM - n - 3);

		if ( got > 0 ) n += got;
	}
	(void)fs_close(fd);
	brmeta[n++] = '"';
	brmeta[n++] = '}';
	brmeta[n] = '\0';
	return n;
}

/* The window that says it shows u */
EXPORT BOOL window_of( CONST TS_UUID *u, TS_UUID *win )
{
	TS_UUID	*list;
	char	us[40], want[64];
	UB	j[512];
	INT	cnt, i;
	SZ	asz = 0;
	BOOL	yes = FALSE;
	ID	kw;

	ts_uuid_to_str(u, us, sizeof(us));
	tm_sprintf((UB *)want, (UB *)"\"shows\":\"%s\"", us);
	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return FALSE;
	for ( i = 0; i < cnt && !yes; i++ ) {
		kw = ob_opn_obj(&list[i], OB_OP_ATRRD);
		if ( kw <= 0 ) continue;
		if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK && find_text((char *)j, (INT)asz, want) >= 0 ) {
			*win = list[i];
			yes = TRUE;
		}
		ob_cls_obj(kw);
	}
	Kfree(list);
	return yes;
}

/*
 * ブラウザ started from its program object on the system volume, as the
 * desktop starts it on a page object ('page', or none), with lines for
 * the test after it; its exit code, or -1 when it did not end. The screen
 * is taken to 'shot' once it says the last page is shown, and a window
 * must then say it shows the page object.
 */
EXPORT INT run_browser( CONST TS_UUID *page, CONST char *lines, CONST char *shot,
			void (*check)( CONST TS_UUID *page ) )
{
	T_OBCRE	c;
	T_PSTS	psts;
	T_FSTAT	st;
	TS_UUID	prog, pu;
	INT	i, n = 0;
	ID	pid = -1;
	ER	er;

	(void)fs_unlink(BRREADY);
	(void)fs_unlink(BRTITLE);
	if ( page != NULL ) {
		knl_memcpy(brarg, page, sizeof(*page));
		n = sizeof(*page);
		brarg[n++] = '\n';
	}
	knl_strcpy(brarg + n, lines);
	n += (INT)knl_strlen(lines);
	if ( boot_word("ktsingle") ) {
		/* the comparison: the pages in the browser's own process */
		if ( n > 0 && brarg[n - 1] != '\n' ) brarg[n++] = '\n';
		knl_strcpy(brarg + n, "process=single\n");
		n += (INT)knl_strlen("process=single\n");
	}
	if ( boot_word("ktnodev") ) {
		/*
		 * the renderers shut out of the devices too (design 14.13.9): what
		 * a test opens of the sound, the microphone and the cameras is the
		 * browser's, and a call of a renderer's to a device is said as refused
		 */
		if ( n > 0 && brarg[n - 1] != '\n' ) brarg[n++] = '\n';
		knl_strcpy(brarg + n, "sandbox_renderer=nodev\n");
		n += (INT)knl_strlen("sandbox_renderer=nodev\n");
	}
	if ( boot_word("ktnowin") ) {
		/* and out of the window layer: the tray, a share's pictures and the message line are the browser's */
		if ( n > 0 && brarg[n - 1] != '\n' ) brarg[n++] = '\n';
		knl_strcpy(brarg + n, "sandbox_renderer=nowin\n");
		n += (INT)knl_strlen("sandbox_renderer=nowin\n");
	}
	if ( boot_word("ktnoobj") ) {
		/* and out of the objects: the notifications, 印刷 and the files of speech recognition are the browser's */
		if ( n > 0 && brarg[n - 1] != '\n' ) brarg[n++] = '\n';
		knl_strcpy(brarg + n, "sandbox_renderer=noobj\n");
		n += (INT)knl_strlen("sandbox_renderer=noobj\n");
	}
	/* the page's title into BRTITLE when the browser ends (read_title) */
	if ( n > 0 && brarg[n - 1] != '\n' ) brarg[n++] = '\n';
	knl_strcpy(brarg + n, "title=" BRTITLE "\n");
	n += (INT)knl_strlen("title=" BRTITLE "\n");
#ifdef KT_BR_GPU
	/* make ... KT_BR_GPU=1: the page rastered on the GPU, whatever the OpenGL ES */
	if ( n > 0 && brarg[n - 1] != '\n' ) brarg[n++] = '\n';
	knl_strcpy(brarg + n, "gpu=on\n");
	n += (INT)knl_strlen("gpu=on\n");
#endif
	n += 1;
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_BROWSER, &prog), E_OK);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = brarg;
	c.argsz = n;
	er = ob_cre_obj(&c, &pu);
	KT_ASSERT_ER(er, E_OK);
	if ( er >= E_OK ) pid = knl_prc_of_uuid(&pu);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return -1;
	mem_pid = pid;

	for ( i = 0; i < BR_TRIES && fs_stat(BRREADY, &st) < EX_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < BR_TRIES);
	if ( i < BR_TRIES && page != NULL ) {
		TS_UUID	w;
		INT	wid;

		KT_ASSERT(window_of(page, &w));
		/*
		 * The person works in the page's window, as after opening the
		 * page with a double click: the keys typed go there. A program
		 * started without a person's act opens its window without the
		 * keys (design 10), and this one is started from here.
		 */
		wid = window_of(page, &w) ? wm_obj_wid(&w) : 0;
		if ( wid > 0 ) (void)wm_focus(wid);
	}
	if ( i < BR_TRIES && ( shot != NULL || check != NULL ) ) {
		tk_dly_tsk(1000);		/* the window manager's own drawing done */
	}
	if ( i < BR_TRIES && check != NULL ) check(page);
	if ( i < BR_TRIES && shot != NULL && kt_screen() ) {
		(void)kt_shot(shot);
		if ( shot_later != NULL ) {
#ifdef KT_SITE
			/* a site looked at: what the browser's process maps, every 10 s while it is waited for */
			INT	t;
			T_RPRC	rp;

			for ( t = 0; t < shot_wait; t += 10000 ) {
				if ( ts_ref_prc(pid, &rp) >= E_OK ) {
					tm_printf((UB*)"  at %d s the process maps %d KB\n", t / 1000, (INT)( rp.memsz / 1024 ));
				}
				tk_dly_tsk(shot_wait - t < 10000 ? shot_wait - t : 10000);
			}
#else
			tk_dly_tsk(shot_wait);
#endif
			(void)kt_shot(shot_later);
		}
		if ( shot_then != NULL ) shot_then();
	}
	(void)fs_unlink(BRREADY);
	psts.exitcd = -1;
	er = ts_wai_prc(pid, &psts, RUN_TMO);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return -1;
	}
	tm_printf((UB*)"  exit code %d\n", psts.exitcd);
	return psts.exitcd;
}

/*
 * A page object made from the base, its text (record 0, a TAD document)
 * the paragraphs 'paras' (the page opened is the first that is an address)
 */
EXPORT BOOL make_page_text( CONST char *paras, TS_UUID *page )
{
	TS_UUID	base;
	SZ	asz = 0;
	INT	n;
	ID	k;
	ER	er;

	KT_ASSERT_ER(ts_str_to_uuid(BRBASE, &base), E_OK);
	er = ob_cpy_obj(&base, NULL, page);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) return FALSE;
	{
		/*
		 * The test makes it as the system; the browser runs as the user
		 * (a process the kernel starts from its program object) and
		 * writes the page object, as the user's own copy lets it
		 */
	static UD	prt_b[KT_PRT_UD];	/* a protection with room for its entries */
	T_OBPRT		*prt = (T_OBPRT *)prt_b;

		if ( ob_get_prt(page, prt, KT_PRT_SIZE, NULL) >= E_OK ) {
			prt->mode |= 0066;
			KT_ASSERT_ER(ob_set_prt(page, prt), E_OK);
		}
	}
	n = tm_sprintf((UB *)brmeta, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"ブラウザ\">\n"
		       "<document>\n%s\n</document>\n</tad>\n", paras);
	k = ob_opn_obj(page, OB_OP_READ | OB_OP_WRITE);
	KT_ASSERT(k > 0);
	if ( k <= 0 ) {
		(void)ob_del_obj(page);
		return FALSE;
	}
	er = ob_wri_rec(k, 0, 0, brmeta, n, &asz);
	if ( er >= E_OK ) er = ob_trn_rec(k, 0, (UD)n);
	KT_ASSERT_ER(er, E_OK);
	ob_cls_obj(k);
	return er >= E_OK;
}

/* A page object made from the base, set to start at 'url' */
EXPORT BOOL make_page( CONST char *url, TS_UUID *page )
{
	char	p[96];

	tm_sprintf((UB *)p, (UB *)"<p>%s</p>", url);
	return make_page_text(p, page);
}

/* The page object's text (record 0) in brmeta, its length */
EXPORT INT read_text( CONST TS_UUID *page )
{
	SZ	asz = 0;
	ID	k = ob_opn_obj(page, OB_OP_READ);

	brmeta[0] = '\0';
	if ( k <= 0 ) return 0;
	if ( ob_rea_rec(k, 0, 0, brmeta, KT_META_ROOM - 1, &asz) < E_OK ) asz = 0;
	brmeta[asz] = '\0';
	ob_cls_obj(k);
	return (INT)asz;
}

/* The pointer kept moving while an answer is waited for (ask_open): where, and how far each move goes */
#define LAG_X		700
#define LAG_Y		500
#define LAG_STEP	24

EXPORT UW lag_now( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return (UW)t.lo;
}

LOCAL void lag_move( INT x, INT y )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = HID_EV_MOVE;
	e.x = x;
	e.y = y;
	(void)kt_inject(&e);
}

EXPORT ER ask_open( CONST TS_UUID *u, T_DTANS *an, UW *p_lag )
{
	TS_UUID	d, reply;
	T_DTREQ	rq;
	T_OBCRE	c;
	T_DPRECT to;
	SZ	asz = 0;
	ID	k, ka;
	INT	i, x = LAG_X, lx, ly, side;
	UW	sent = 0, worst = 0, waited;
	BOOL	moving = FALSE;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 19;
	rq.target = *u;
	rq.recno = -1;
	rq.reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	for ( i = 0; er >= E_OK && i < 750; i++ ) {
		if ( ob_rea_rec(ka, 0, 0, an, sizeof(*an), &asz) >= E_OK && asz == (SZ)sizeof(*an) && an->seq == rq.seq ) {
			er = an->er;
			break;
		}
		if ( p_lag != NULL ) {
			if ( moving ) {
				waited = lag_now() - sent;	/* shown or not, at least this long */
				if ( waited > worst ) worst = waited;
				if ( wm_pointer_last(&lx, &ly, &side) && lx == to.left && ly == to.top ) {
					moving = FALSE;
				}
			}
			if ( !moving ) {
				x = ( x == LAG_X ) ? LAG_X + LAG_STEP : LAG_X;
				wm_pointer_box(x, LAG_Y, &to);
				lag_move(x, LAG_Y);
				sent = lag_now();
				moving = TRUE;
			}
		}
		tk_dly_tsk(20);
	}
	if ( i >= 750 ) er = E_TMOUT;
	if ( ka > 0 ) ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	if ( p_lag != NULL ) *p_lag = worst;
	return er;
}

/*
 * Whether the kernel's command line has the word w: "ktsingle", every
 * browser the tests start runs its pages in its own process (14.13), to
 * be compared with renderers of their own; "ktextkeep", the browsers
 * test_blink_ext opens are left as they are at its end
 */
EXPORT BOOL boot_word( CONST char *w )
{
	CONST char	*a = (CONST char *)knl_bootargs;
	INT		i, j;

	for ( i = 0; a[i] != '\0'; i++ ) {
		if ( i > 0 && a[i - 1] != ' ' ) continue;
		for ( j = 0; w[j] != '\0' && a[i + j] == w[j]; j++ ) ;
		if ( w[j] == '\0' && ( a[i + j] == '\0' || a[i + j] == ' ' ) ) return TRUE;
	}
	return FALSE;
}

#ifdef KT_BROWSER_BLINK

/* Whether two colours differ by no more than 'tol' in each component */
EXPORT BOOL near_rgb( UW a, UW b, INT tol )
{
	INT	i, d;

	for ( i = 0; i < 24; i += 8 ) {
		d = (INT)( ( a >> i ) & 0xFF ) - (INT)( ( b >> i ) & 0xFF );
		if ( d > tol || d < -tol ) return FALSE;
	}
	return TRUE;
}

EXPORT UW screen_px( INT x, INT y )
{
	T_DISPSPEC	spec;
	UB		*fb;

	if ( ts_disp_ref(&spec) < E_OK || ( fb = (UB *)ts_disp_buffer() ) == NULL ) return 0xFFFFFFFF;
	if ( x < 0 || y < 0 || x >= (INT)spec.width || y >= (INT)spec.height ) return 0xFFFFFFFF;
	return ((UW *)( fb + (UBINT)y * spec.pitch ))[x] & 0x00FFFFFF;
}

/* The pixels of the work area near a colour, every 'step' pixels across and down */
EXPORT INT count_px( CONST T_OBWPOS *wp, UW rgb, INT tol, INT step )
{
	INT	x, y, n = 0;

	for ( y = wp->wtop + BAR_H; y < wp->wbottom; y += step ) {
		for ( x = wp->wleft; x < wp->wright; x += step ) {
			if ( near_rgb(screen_px(x, y), rgb, tol) ) n++;
		}
	}
	return n;
}

EXPORT INT screen_wait( BOOL (*cond)( void *arg ), void *arg, INT ms )
{
	INT	t;

	for ( t = 0; !cond(arg); t += 100 ) {
		if ( t >= ms ) return -1;
		tk_dly_tsk(100);
	}
	return t;
}

typedef struct {
	CONST T_OBWPOS	*wp;
	CONST PX_AT	*at;
	INT		n;
	UW		mask;		/* the points waited for (bit i: at[i]) */
	UW		*got;		/* the pixels last read */
} PX_WANT;

/* Whether every point waited for has its colour */
LOCAL BOOL px_all( void *arg )
{
	PX_WANT	*w = (PX_WANT *)arg;
	INT	i;
	BOOL	all = TRUE;

	for ( i = 0; i < w->n; i++ ) {
		w->got[i] = screen_px(w->wp->wleft + w->at[i].x, w->wp->wtop + BAR_H + w->at[i].y);
		if ( ( w->mask & ( 1U << i ) ) != 0 && !near_rgb(w->got[i], w->at[i].rgb, w->at[i].tol) ) all = FALSE;
	}
	return all;
}

/*
 * The points looked at until each in 'mask' has its colour, for at most
 * 'ms': ok[i] is 1 or 0 as the point was last read, and each is said
 * with its name
 */
#define PX_MAX		8

EXPORT void px_wait( CONST T_OBWPOS *wp, CONST PX_AT *at, INT n, UW mask, INT *ok, CONST char *CONST *name, INT ms )
{
	UW	got[PX_MAX];
	PX_WANT	w;
	INT	i, t;

	w.wp = wp;
	w.at = at;
	w.n = ( n < PX_MAX ) ? n : PX_MAX;
	w.mask = mask;
	w.got = got;
	t = screen_wait(px_all, &w, ms);
	tm_printf((UB*)"  the points looked at for %d ms%s\n", ( t < 0 ) ? ms : t, ( t < 0 ) ? ", not all as wanted" : "");
	for ( i = 0; i < w.n; i++ ) {
		ok[i] = near_rgb(got[i], at[i].rgb, at[i].tol) ? 1 : 0;
		tm_printf((UB*)"  %s: 0x%06x (0x%06x within %d)\n", name[i], got[i], at[i].rgb, at[i].tol);
	}
}

EXPORT BOOL px_counted( void *arg )
{
	PX_COUNT	*c = (PX_COUNT *)arg;
	INT		i;
	BOOL		all = TRUE;

	for ( i = 0; i < c->n; i++ ) {
		c->out[i] = count_px(c->wp, c->rgb[i], c->tol, c->step);
		if ( ( c->want == PX_SOME ) ? ( c->out[i] <= 0 ) : ( c->out[i] != 0 ) ) all = FALSE;
	}
	return all;
}

/* The desktop started for a test that gives the window input, and ended after it */
EXPORT BOOL desk_up( void )
{
	TS_UUID	d;
	INT	i;

	KT_ASSERT_ER(dt_start(), E_OK);
	for ( i = 0; i < 100 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK; i++ ) {
		tk_dly_tsk(100);
	}
	KT_ASSERT(i < 100);
	KT_ASSERT(kt_desk_settled());	/* the windows the start opens by itself are up first */
	return (BOOL)( i < 100 );
}

IMPORT void kt_say_task( CONST char *pre, ID tid );

EXPORT void desk_down( void )
{
	TS_UUID	d;

	dt_quit();
	wm_update();
	/* one that has not ended in dt_quit's ten seconds is still there for the next test's dt_start */
	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) {
		T_RTSK	rt;
		ID	t = knl_wdog_watched();

		knl_memset(&rt, 0, sizeof(rt));
		if ( t > 0 ) (void)tk_ref_tsk(t, &rt);
		tm_printf((UB *)"  the desktop has not ended: task %d state %x waits %x for %d\n",
			  (INT)t, (UINT)rt.tskstat, (UINT)rt.tskwait, (INT)rt.wid);
		kt_say_task("  ", t);
		{
			INT	ms;

			for ( ms = 0; ms < 60000 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK; ms += 100 ) {
				tk_dly_tsk(100);
			}
			tm_printf((UB *)"  the desktop %s %d ms later\n", ( ms < 60000 ) ? "ended" : "is still there", ms);
		}
	}
}

EXPORT void hid_ev( UINT type, UINT code, INT x, INT y, UINT mods, INT dz )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.code = code;
	e.x = x;
	e.y = y;
	e.mods = mods;
	e.dz = dz;
	(void)kt_inject(&e);
	tk_dly_tsk(80);
}

EXPORT void type_key( UINT code, UINT mods )
{
	hid_ev(HID_EV_KEY_DOWN, code, 0, 0, mods, 0);
	hid_ev(HID_EV_KEY_UP, code, 0, 0, mods, 0);
}

/* Whether the server was asked for 'p' within 'ms' */
EXPORT BOOL asked_for( CONST char *p, INT ms )
{
	INT	i, t;

	for ( t = 0; t < ms; t += 100 ) {
		for ( i = 0; i < srv_seen && i < SEEN_MAX; i++ ) {
			if ( knl_strcmp(srv_path[i], p) == 0 ) return TRUE;
		}
		tk_dly_tsk(100);
	}
	return FALSE;
}

/* One point of the work area waited for until it has its colour; the colour last read */
EXPORT UW px_wait1( CONST T_OBWPOS *wp, INT x, INT y, UW rgb, INT tol, INT ms, CONST char *what )
{
	PX_AT	at;
	PX_WANT	w;
	UW	got = 0xFFFFFFFF;
	INT	t;

	at.x = x;
	at.y = y;
	at.rgb = rgb;
	at.tol = tol;
	w.wp = wp;
	w.at = &at;
	w.n = 1;
	w.mask = PX_EVERY;
	w.got = &got;
	t = screen_wait(px_all, &w, ms);
	tm_printf((UB*)"  %s: 0x%06x after %d ms (0x%06x wanted)\n", what, got, ( t < 0 ) ? ms : t, rgb);
	return got;
}

EXPORT void caret_press( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		fx, fy;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	fx = wp.wleft + 100;
	fy = wp.wtop + BAR_H + 25;
	hid_ev(HID_EV_MOVE, 0, fx, fy, 0, 0);
	tk_dly_tsk(300);
	hid_ev(HID_EV_BTN_DOWN, 0, fx, fy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, fx, fy, 0, 0);
	tk_dly_tsk(500);
}

EXPORT INT seen_count( CONST char *p )
{
	INT	i, n = 0;

	for ( i = 0; i < srv_seen && i < SEEN_MAX; i++ ) {
		if ( knl_strcmp(srv_path[i], p) == 0 ) n++;
	}
	return n;
}

/* The window that shows the page, its place; waited for */
EXPORT BOOL stuck_window( CONST TS_UUID *page, T_OBWPOS *wp )
{
	TS_UUID	win;
	SZ	asz = 0;
	ID	k;
	INT	i;

	for ( i = 0; i < 300 && !window_of(page, &win); i++ ) tk_dly_tsk(100);
	if ( i >= 300 ) return FALSE;
	tk_dly_tsk(2000);			/* the page asked for, its thread held */
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return FALSE;
	knl_memset(wp, 0, sizeof(*wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, wp, sizeof(*wp), &asz);
	ob_cls_obj(k);
	return TRUE;
}

/*
 * Up to ms for the window's title (the page's title) to have w in it:
 * whether it came. The title bar's (WM_TITLE_MAX) is read, and the
 * object's name when the window has no number
 */
EXPORT BOOL title_came( CONST TS_UUID *win, CONST char *w, INT ms )
{
	static UB	j[512];
	char		t[WM_TITLE_MAX];
	SZ		asz = 0;
	ID		k;
	INT		wid;
	BOOL		got = FALSE;

	for ( ; ms > 0 && !got; ms -= 200 ) {
		wid = wm_obj_wid(win);
		t[0] = '\0';
		if ( wid > 0 && wm_title(wid, t, sizeof(t)) >= E_OK ) {
			got = (BOOL)( find_text(t, (INT)knl_strlen(t), w) >= 0 );
		} else {
			k = ob_opn_obj(win, OB_OP_ATRRD);
			if ( k > 0 ) {
				if ( ob_get_atr(k, j, sizeof(j) - 1, &asz) >= E_OK ) {
					j[asz] = '\0';
					got = (BOOL)( find_text((char *)j, (INT)asz, w) >= 0 );
				}
				ob_cls_obj(k);
			}
		}
		if ( !got ) tk_dly_tsk(200);
	}
	return got;
}

/* The links in ブラウザの保存箱 (its record 0), -1 when it cannot be read */
EXPORT INT saved_links( void )
{
	static char	buf[16384];
	TS_UUID		box;
	SZ		asz = 0;
	ID		k;
	INT		i, n = 0;

	if ( ts_str_to_uuid(SYSDEF_BROWSER_SAVE, &box) < E_OK ) return -1;
	k = ob_opn_obj(&box, OB_OP_READ);
	if ( k <= 0 ) return -1;
	if ( ob_rea_rec(k, 0, 0, buf, sizeof(buf) - 1, &asz) < E_OK ) asz = 0;
	ob_cls_obj(k);
	buf[asz] = '\0';
	for ( i = 0; buf[i] != '\0'; i++ ) {
		if ( buf[i] == '<' && buf[i + 1] == 'l' && buf[i + 2] == 'i' && buf[i + 3] == 'n' && buf[i + 4] == 'k' ) n++;
	}
	return n;
}

EXPORT void share_press( INT x, INT y )
{
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	tk_dly_tsk(200);
}

/* Up to ms for the message line to have w in it: whether it came */
EXPORT BOOL msg_came( CONST char *w, INT ms )
{
	char	m[256];

	for ( ; ms > 0; ms -= 100 ) {
		m[0] = '\0';
		(void)wm_msg_text(m, sizeof(m));
		if ( find_text(m, (INT)knl_strlen(m), w) >= 0 ) return TRUE;
		tk_dly_tsk(100);
	}
	return FALSE;
}

/* What a check waited for and did not see, said */
EXPORT void not_came( CONST char *what )
{
	tm_printf((UB *)"  did not come: %s\n", what);
}

EXPORT INT set_read( char *out, INT max )
{
	INT	fd = fs_open(BRSET, O_RDONLY), n = 0;

	out[0] = '\0';
	if ( fd < 0 ) return 0;
	n = fs_read(fd, out, max - 1);
	(void)fs_close(fd);
	if ( n < 0 ) n = 0;
	out[n] = '\0';
	return n;
}

/* The panels up on the screen */
EXPORT INT panels_up( void )
{
	T_DPRECT	r;
	INT		pid, n = 0;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_rect(pid, &r) >= E_OK ) n++;
	}
	return n;
}

/*
 * Where the panel of a size (its window's work area, pw by ph) stands:
 * ui_dlg_open puts a program's question in the middle of the screen, not
 * over its window, so a press on it is reckoned from where it is. The
 * latest such panel; when none is up, the middle of the window wp is
 * taken, and that is said.
 */
EXPORT void panel_corner( CONST T_OBWPOS *wp, INT pw, INT ph, INT *px, INT *py )
{
	T_DPRECT	r;
	INT		pid, found = 0;

	*px = wp->wleft + ( wp->wright - wp->wleft - pw ) / 2;
	*py = wp->wtop + ( wp->wbottom - wp->wtop - ph ) / 2;
	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		T_WMWIN	w;
		INT	wid;

		if ( wm_panel_rect(pid, &r) < E_OK ) continue;
		if ( r.right - r.left < pw - 8 || r.right - r.left > pw + 8 ) continue;
		if ( r.bottom - r.top < ph - 8 || r.bottom - r.top > ph + 8 ) continue;
		/* the panel's rectangle is in its window's work area */
		wid = wm_panel_wid(pid);
		if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) continue;
		found = pid;
		tm_printf((UB *)"  the panel %dx%d is at %d,%d (the window's middle would put it at %d,%d)\n",
			  pw, ph, w.work.left + r.left, w.work.top + r.top, *px, *py);
		*px = w.work.left + r.left;
		*py = w.work.top + r.top;
	}
	if ( found == 0 ) tm_printf((UB *)"  no panel %dx%d is up: pressed over the window's middle\n", pw, ph);
}

/* Up to ms for more panels than 'was' to be up: whether they came */
EXPORT BOOL panel_came( INT was, INT ms )
{
	for ( ; ms > 0 && panels_up() <= was; ms -= 100 ) tk_dly_tsk(100);
	return (BOOL)( panels_up() > was );
}

EXPORT char	procs_text[2048];
#endif
