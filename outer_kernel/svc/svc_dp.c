/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_dp.c
 *	Drawing, the letters and the pictures (class 8: dp_, fn_) as a
 *	process calls them. A process draws only in the environments it was
 *	given a window's of or opened itself, and what it hands by pointer
 *	is made sure of (user_ok) and copied through the kernel's own
 *	memory. The table is given to the gateway (sysman/svc_gate.h) as the
 *	windows start.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tm/tmonitor.h>
#include <ts/svc.h>
#include <ts/time.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/dp.h>
#include <ts/wm.h>
#include <ts/fn.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/img.h>
#include "obj/obj.h"
#include "svc_int.h"
#include "svclayer.h"

#define F(fn)	((FP)(fn))

/* ---------------------------------------------------------------- drawing, for a process */

/*
 * A drawing environment is handed to a process only through the key of
 * a window it may write (wm_obj_gid), and is its own from then on: what
 * it draws with is looked up here on every call, and a window that has
 * closed takes its environment's use with it. The table is read and
 * written under draw_mtx: processes on other processors open their
 * windows at the same time (the programs the desktop opens at its
 * start), and two that took the same free place unguarded would leave
 * one of them refused everything it draws, its window blank though it
 * had drawn and shown it.
 */
#define GRANT_MAX	32

typedef struct {
	INT	gid;
	ID	pid;
	INT	wid;
	TS_UUID	win;			/* the window object it was given for */
} GRANT;

LOCAL GRANT	grants[GRANT_MAX];

/*
 * Whether a grant still stands: the window object it was given for is
 * there, under the number and with the environment it had. A number
 * and an environment come back for the next window opened, perhaps a
 * window of another process; the object never does.
 */
LOCAL BOOL grant_live( CONST GRANT *g )
{
	return (BOOL)( g->pid != 0 && wm_obj_wid(&g->win) == g->wid && wm_gid(g->wid) == g->gid );
}

/*
 * Environments of memory a process opened (dp_open_mem): the kernel's
 * copy of the process's picture they draw into, and where in the
 * process it is written back as one is closed. Each is its process's
 * alone, and goes with it (knl_dp_prc_end). Under draw_mtx, as the
 * grants are.
 */
#define MEMENV_MAX	8

typedef struct {
	BOOL	used;
	INT	gid;
	ID	pid;
	UW	*px;			/* the kernel's copy, w by h */
	UW	*user;			/* the process's picture */
	INT	pitch, w, h;
} MEMENV;

LOCAL MEMENV	memenv[MEMENV_MAX];
LOCAL ID	draw_mtx;		/* the grants and the environments of memory */

LOCAL BOOL draw_lock( void )
{
	if ( draw_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( id <= 0 ) return FALSE;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&draw_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	return (BOOL)( tk_loc_mtx(draw_mtx, TMO_FEVR) >= E_OK );
}

/* Whether gid is an environment of memory of pid's. Under draw_mtx. */
LOCAL BOOL memenv_mine( ID pid, INT gid )
{
	INT	i;

	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used && memenv[i].gid == gid && memenv[i].pid == pid ) {
			return TRUE;
		}
	}
	return FALSE;
}

EXPORT BOOL knl_svc_dp_mine( INT gid )
{
	ID	pid = ts_get_pid();
	INT	i;

	BOOL	ok;

	if ( pid <= 0 || gid < 0 || !draw_lock() ) {
		return FALSE;
	}
	ok = memenv_mine(pid, gid);
	for ( i = 0; i < GRANT_MAX && !ok; i++ ) {
		ok = (BOOL)( grants[i].pid == pid && grants[i].gid == gid && grant_live(&grants[i]) );
	}
	tk_unl_mtx(draw_mtx);
	return ok;
}

/* A string of the process's, copied in with its terminator; FALSE when it cannot be */
LOCAL BOOL user_str( CONST UB *src, UB *dst, INT max )
{
	INT	i;

	for ( i = 0; i < max; i++ ) {
		if ( ( i == 0 || ( ( (UBINT)( src + i ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + i, 1, FALSE) ) {
			return FALSE;
		}
		dst[i] = UACCESS(src[i]);
		if ( dst[i] == 0 ) {
			return TRUE;
		}
	}
	dst[max - 1] = 0;
	return TRUE;
}

LOCAL ER svc_dp_fill_rect( INT gid, CONST T_DPRECT *r, UW colour )
{
	T_DPRECT	k;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return dp_fill_rect(gid, &k, colour);
}

LOCAL ER svc_dp_frame_rect( INT gid, CONST T_DPRECT *r, UW colour, INT width )
{
	T_DPRECT	k;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return dp_frame_rect(gid, &k, colour, width);
}

LOCAL ER svc_dp_line( INT gid, INT x0, INT y0, INT x1, INT y1, UW colour )
{
	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	return dp_line(gid, x0, y0, x1, y1, colour);
}

LOCAL ER svc_dp_put_argb( INT gid, INT x, INT y, CONST UW *pixels, INT pitch, INT w, INT h,
			  UW clear )
{
	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( w <= 0 || h <= 0 || pitch < w ) return E_PAR;
	if ( !user_ok(pixels, (SZ)pitch * ( h - 1 ) * 4 + (SZ)w * 4, FALSE) ) return E_MACV;
	return UACCESS(dp_put_argb(gid, x, y, pixels, pitch, w, h, clear));
}

#define TEXT_MAX	512

/*
 * A process's letters: the face set to their size and put back as it
 * was, all while the font layer is held, so that the kernel's own
 * drawing never finds the face set to a process's size. gid below zero
 * measures.
 */
LOCAL INT text_as( INT gid, ID fid, INT x, INT y, CONST UB *t, UW colour, INT px )
{
	T_FNSTATE	st;
	INT		r;

	fn_hold();
	(void)fn_state_get(fid, &st);
	if ( px > 0 ) (void)fn_set_size(fid, px);
	r = ( gid >= 0 ) ? fn_draw(gid, fid, x, y, t, colour) : fn_width(fid, t);
	(void)fn_state_set(fid, &st);
	fn_release();
	return r;
}

/* Letters in the system's face, px tall; how far they reached */
LOCAL INT svc_dp_text( INT gid, INT x, INT y, CONST UB *utf8, UW colour, INT px )
{
	UB	t[TEXT_MAX];
	ID	fid = fn_system();

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( !user_str(utf8, t, sizeof(t)) ) return E_MACV;
	if ( fid <= 0 ) return E_NOEXS;
	return text_as(gid, fid, x, y, t, colour, px);
}

LOCAL INT svc_dp_text_width( CONST UB *utf8, INT px )
{
	UB	t[TEXT_MAX];
	ID	fid = fn_system();

	if ( !user_str(utf8, t, sizeof(t)) ) return E_MACV;
	if ( fid <= 0 ) return E_NOEXS;
	return text_as(-1, fid, 0, 0, t, 0, px);
}

/* What draws a figure (svclayer.h): NULL until given */
LOCAL FP_FIGDRAW	fig_draw = NULL;

EXPORT void knl_svc_figdraw_regist( FP_FIGDRAW fn )
{
	__atomic_store_n(&fig_draw, fn, __ATOMIC_RELEASE);
}

#define TAD_DRAW_MAX	( 1024 * 1024 )

/*
 * A figure drawn at (ox, oy) inside `clip`, the paper left as it is. The
 * bytes are taken into the kernel first: the process may change its own
 * while they are read.
 */
LOCAL ER svc_dp_draw_tad( INT gid, CONST T_DPRECT *clip, INT ox, INT oy,
			  CONST UB *xml, SZ len )
{
	T_DPRECT	r;
	T_TAD		*doc;
	T_TVFIG		*f;
	UB		*copy;
	FP_FIGDRAW	draw = __atomic_load_n(&fig_draw, __ATOMIC_ACQUIRE);
	ER		er;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( draw == NULL ) return E_NOSPT;
	if ( len <= 0 || len > TAD_DRAW_MAX ) return E_PAR;
	if ( !user_ok(clip, sizeof(*clip), FALSE) || !user_ok(xml, len, FALSE) ) return E_MACV;
	knl_ua_get(&r, clip, sizeof(r));
	if ( r.right <= r.left || r.bottom <= r.top ) return E_OK;
	copy = (UB *)Kmalloc(len);
	if ( copy == NULL ) return E_NOMEM;
	knl_ua_get(copy, xml, len);
	er = tad_parse(copy, len, NULL, &doc);
	if ( er >= E_OK ) {
		if ( tv_kind(doc) == TV_KIND_FIG && ( er = tv_fig(doc, &f) ) >= E_OK ) {
			T_FNSTATE	st;
			ID		fid = fn_system();

			/* the faces the figure's words set, put back for the kernel's own drawing */
			fn_hold();
			(void)fn_state_get(fid, &st);
			er = draw(gid, f, &r, r.left - ox, r.top - oy, doc, TAD_COL_NONE);
			(void)fn_state_set(fid, &st);
			fn_release();
			tv_fig_free(f);
		} else if ( er >= E_OK ) {
			er = E_PAR;		/* not a figure */
		}
		tad_free(doc);
	}
	Kfree(copy);
	return er;
}

/* The drawing environment of a window, from a key that may write it */
EXPORT INT knl_svc_wm_obj_gid( ID key )
{
	TS_UUID	u;
	ID	pid = ts_get_pid();
	INT	wid, gid, i, free = -1;
	ER	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	if ( pid <= 0 ) return E_OBJ;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;		/* not a window: nothing to draw in */
	gid = wm_gid(wid);
	if ( gid < 0 ) return gid;
	if ( !draw_lock() ) return E_SYS;
	for ( i = 0; i < GRANT_MAX; i++ ) {
		if ( grants[i].pid == pid && grants[i].gid == gid && grants[i].wid == wid
		  && ts_uuid_cmp(&grants[i].win, &u) == 0 ) {
			tk_unl_mtx(draw_mtx);
			return gid;
		}
		/* a slot whose window has gone may be taken again */
		if ( free < 0 && !grant_live(&grants[i]) ) {
			free = i;
		}
	}
	if ( free >= 0 ) {
		grants[free].gid = gid;
		grants[free].pid = pid;
		grants[free].wid = wid;
		grants[free].win = u;
	}
	tk_unl_mtx(draw_mtx);
	return ( free >= 0 ) ? gid : E_LIMIT;
}

#define IMG_FILE_MAX	( 32 * 1024 * 1024 )

/*
 * A picture file (PNG, JPEG or BMP) turned into 0x00rrggbb pixels in the
 * process's buffer, row after row. With no buffer, or one of fewer than
 * w * h pixels, only the size is said; the second is E_LIMIT.
 */
LOCAL ER svc_dp_img_decode( CONST UB *data, SZ size, UW *px, SZ maxpx, INT *p_w, INT *p_h )
{
	UB	*copy;
	UW	*pix = NULL;
	INT	w = 0, h = 0;
	ER	er;

	if ( size <= 0 || size > IMG_FILE_MAX || maxpx < 0 ) return E_PAR;
	if ( !user_ok(data, size, FALSE) || !user_ok(p_w, sizeof(INT), TRUE)
	  || !user_ok(p_h, sizeof(INT), TRUE) ) return E_MACV;
	if ( px != NULL && !user_ok(px, maxpx * (SZ)sizeof(UW), TRUE) ) return E_MACV;
	copy = (UB *)Kmalloc(size);
	if ( copy == NULL ) return E_NOMEM;
	knl_ua_get(copy, data, size);
	er = img_size(copy, size, &w, &h);
	if ( er >= E_OK && px != NULL ) {
		if ( (SZ)w * h > maxpx ) {
			er = E_LIMIT;
		} else if ( ( er = img_decode(copy, size, &pix, &w, &h) ) >= E_OK ) {
			knl_ua_put(px, pix, (SZ)w * h * (SZ)sizeof(UW));
			Kfree(pix);
		}
	}
	Kfree(copy);
	if ( er >= E_OK || er == E_LIMIT ) {
		knl_ua_put(p_w, &w, sizeof(w));
		knl_ua_put(p_h, &h, sizeof(h));
	}
	return er;
}

/* ---------------------------------------------------------------- the drawing of documents in a process */

/*
 * The calls the drawing of documents and figures makes when it is
 * linked into a process (include/ts/tvport.h, design 11.11): each is the
 * kernel's function of the same name on the environment of a window the
 * process has, what it passes taken into the kernel first.
 */
#define SVC_PTS_ROOM	64		/* the points of a polygon kept on the stack, more taken from the heap */
#define SVC_TEXT_ROOM	256		/* the bytes of words kept on the stack */
#define SVC_FACES_MAX	4096		/* the bytes of a list of face names */

LOCAL ER svc_dp_set_visible( INT gid, CONST T_DPRECT *r )
{
	T_DPRECT	k;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( r == NULL ) return E_PAR;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return dp_set_visible(gid, &k);
}

LOCAL ER svc_dp_ref( INT gid, T_DPENV *env )
{
	T_DPENV	k;
	ER	er;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( env == NULL ) return E_PAR;
	if ( !user_ok(env, sizeof(*env), TRUE) ) return E_MACV;
	er = dp_ref(gid, &k);
	if ( er >= E_OK ) knl_ua_put(env, &k, sizeof(k));
	return er;
}

LOCAL ER svc_dp_set_mode( INT gid, UINT mode )
{
	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( mode != DP_MODE_COPY && mode != DP_MODE_XOR && mode != DP_MODE_AND ) return E_PAR;
	return dp_set_mode(gid, mode);
}

LOCAL ER svc_dp_put_pixel( INT gid, INT x, INT y, UW colour )
{
	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	return dp_put_pixel(gid, x, y, colour);
}

/*
 * A pattern of the process's taken in: a tile's pixels and its mask
 * copied into the kernel's heap, freed with pat_done
 */
LOCAL ER user_pat( CONST T_DPPAT *u, T_DPPAT *k )
{
	SZ	n, m;
	UW	*tile = NULL, *mask = NULL;

	if ( u == NULL ) return E_PAR;
	if ( !user_ok(u, sizeof(*u), FALSE) ) return E_MACV;
	knl_ua_get(k, u, sizeof(*k));
	if ( k->kind != DP_PAT_TILE ) {
		k->tile = NULL;
		k->mask = NULL;
		return ( k->kind == DP_PAT_TONE ) ? E_OK : E_PAR;
	}
	if ( k->hs <= 0 || k->vs <= 0 || k->tile == NULL ) return E_PAR;
	n = (SZ)k->hs * k->vs;
	m = (SZ)( ( k->hs + 31 ) / 32 ) * k->vs;
	if ( !user_ok(k->tile, n * (SZ)sizeof(UW), FALSE)
	  || ( k->mask != NULL && !user_ok(k->mask, m * (SZ)sizeof(UW), FALSE) ) ) return E_MACV;
	tile = (UW *)Kmalloc(n * (SZ)sizeof(UW));
	if ( k->mask != NULL ) mask = (UW *)Kmalloc(m * (SZ)sizeof(UW));
	if ( tile == NULL || ( k->mask != NULL && mask == NULL ) ) {
		if ( tile != NULL ) Kfree(tile);
		if ( mask != NULL ) Kfree(mask);
		return E_NOMEM;
	}
	knl_ua_get(tile, k->tile, n * (SZ)sizeof(UW));
	if ( mask != NULL ) knl_ua_get(mask, k->mask, m * (SZ)sizeof(UW));
	k->tile = tile;
	k->mask = mask;
	return E_OK;
}

LOCAL void pat_done( T_DPPAT *k )
{
	if ( k->kind == DP_PAT_TILE ) {
		if ( k->tile != NULL ) Kfree((void *)k->tile);
		if ( k->mask != NULL ) Kfree((void *)k->mask);
	}
}

/* The points of a polygon taken in: into room when they fit, else the heap (freed by the caller when not room) */
LOCAL ER user_pts( CONST T_DPPOINT *p, INT n, T_DPPOINT *room, T_DPPOINT **p_k )
{
	T_DPPOINT	*k = room;

	if ( n <= 0 || p == NULL ) return E_PAR;
	if ( !user_ok(p, (SZ)n * (SZ)sizeof(T_DPPOINT), FALSE) ) return E_MACV;
	if ( n > SVC_PTS_ROOM ) {
		k = (T_DPPOINT *)Kmalloc((SZ)n * (SZ)sizeof(T_DPPOINT));
		if ( k == NULL ) return E_NOMEM;
	}
	knl_ua_get(k, p, (SZ)n * (SZ)sizeof(T_DPPOINT));
	*p_k = k;
	return E_OK;
}

LOCAL ER svc_dp_fill_poly( INT gid, CONST T_DPPOINT *p, INT n, UINT rule, CONST T_DPPAT *pat )
{
	T_DPPOINT	room[SVC_PTS_ROOM], *k = NULL;
	T_DPPAT		kp;
	ER		er;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( ( er = user_pts(p, n, room, &k) ) < E_OK ) return er;
	if ( ( er = user_pat(pat, &kp) ) >= E_OK ) {
		er = dp_fill_poly(gid, k, n, rule, &kp);
		pat_done(&kp);
	}
	if ( k != room ) Kfree(k);
	return er;
}

LOCAL ER svc_dp_draw_poly( INT gid, CONST T_DPPOINT *p, INT n, BOOL closed, INT width, UINT kind,
			   CONST T_DPPAT *pat )
{
	T_DPPOINT	room[SVC_PTS_ROOM], *k = NULL;
	T_DPPAT		kp;
	ER		er;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( ( er = user_pts(p, n, room, &k) ) < E_OK ) return er;
	if ( ( er = user_pat(pat, &kp) ) >= E_OK ) {
		er = dp_draw_poly(gid, k, n, closed, width, kind, &kp);
		pat_done(&kp);
	}
	if ( k != room ) Kfree(k);
	return er;
}

LOCAL ER svc_dp_line_wide( INT gid, INT x0, INT y0, INT x1, INT y1, INT width, UINT kind,
			   CONST T_DPPAT *pat )
{
	T_DPPAT	kp;
	ER	er;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( ( er = user_pat(pat, &kp) ) < E_OK ) return er;
	er = dp_line_wide(gid, x0, y0, x1, y1, width, kind, &kp);
	pat_done(&kp);
	return er;
}

LOCAL ER svc_dp_frame_oval( INT gid, CONST T_DPRECT *r, INT width, CONST T_DPPAT *pat )
{
	T_DPRECT	k;
	T_DPPAT		kp;
	ER		er;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( r == NULL ) return E_PAR;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	if ( ( er = user_pat(pat, &kp) ) < E_OK ) return er;
	er = dp_frame_oval(gid, &k, width, &kp);
	pat_done(&kp);
	return er;
}

LOCAL ER svc_dp_put_image( INT gid, CONST T_DPRECT *box, CONST UW *px, INT pw, INT ph, INT pitch,
			   UW clear )
{
	T_DPRECT	k;

	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	if ( box == NULL || px == NULL || pw <= 0 || ph <= 0 || pitch < pw ) return E_PAR;
	if ( user_rect(box, &k) < E_OK ) return E_MACV;
	if ( !user_ok(px, (SZ)pitch * ( ph - 1 ) * 4 + (SZ)pw * 4, FALSE) ) return E_MACV;
	return UACCESS(dp_put_image(gid, &k, px, pw, ph, pitch, clear));
}

LOCAL INT svc_dp_scale( INT gid )
{
	if ( !knl_svc_dp_mine(gid) ) return E_ID;
	return dp_scale(gid);
}

/*
 * An environment of memory for a process: the picture taken into the
 * kernel as it is, and drawn into there until dp_close writes it back
 */
LOCAL INT svc_dp_open_mem( CONST T_DPBMP *bmp )
{
	T_DPBMP	k, kb;
	ID	pid = ts_get_pid();
	SZ	span;
	INT	i, y, gid, slot = -1;
	UW	*px;

	if ( pid <= 0 ) return E_OBJ;
	if ( !user_ok(bmp, sizeof(*bmp), FALSE) ) return E_MACV;
	knl_ua_get(&k, bmp, sizeof(k));
	if ( k.px == NULL || k.w <= 0 || k.h <= 0 || k.w > DP_MEM_MAX / k.h
	  || k.pitch < k.w * 4 || ( k.pitch & 3 ) != 0 ) {
		return E_PAR;
	}
	span = (SZ)k.pitch * ( k.h - 1 ) + (SZ)k.w * 4;
	if ( !user_ok(k.px, span, TRUE) ) return E_MACV;
	px = (UW *)Kmalloc((SZ)k.w * k.h * sizeof(UW));
	if ( px == NULL ) return E_NOMEM;
	for ( y = 0; y < k.h; y++ ) {
		knl_ua_get(px + (SZ)y * k.w, (CONST UB *)k.px + (SZ)y * k.pitch, (SZ)k.w * 4);
	}
	kb.px = px;
	kb.pitch = k.w * 4;
	kb.w = k.w;
	kb.h = k.h;
	if ( !draw_lock() ) {
		Kfree(px);
		return E_SYS;
	}
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( !memenv[i].used ) {
			slot = i;
			break;
		}
	}
	gid = ( slot < 0 ) ? E_LIMIT : dp_open_mem(&kb);
	if ( gid < 0 ) {
		tk_unl_mtx(draw_mtx);
		Kfree(px);
		return gid;
	}
	memenv[slot].used = TRUE;
	memenv[slot].gid = gid;
	memenv[slot].pid = pid;
	memenv[slot].px = px;
	memenv[slot].user = k.px;
	memenv[slot].pitch = k.pitch;
	memenv[slot].w = k.w;
	memenv[slot].h = k.h;
	tk_unl_mtx(draw_mtx);
	return gid;
}

/* One taken out of the table, its environment closed; the slot is the caller's to read */
LOCAL void memenv_drop( MEMENV *m )
{
	(void)dp_close(m->gid);
	m->used = FALSE;
}

/* An environment of memory of the process's closed, and its picture written back */
LOCAL ER svc_dp_close( INT gid )
{
	MEMENV	m;
	ID	pid = ts_get_pid();
	INT	i, y;
	ER	er = E_ID;

	if ( pid <= 0 ) return E_ID;
	if ( !draw_lock() ) return E_SYS;
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used && memenv[i].gid == gid && memenv[i].pid == pid ) {
			m = memenv[i];
			memenv_drop(&memenv[i]);
			er = E_OK;
			break;
		}
	}
	tk_unl_mtx(draw_mtx);
	if ( er < E_OK ) return er;
	if ( !user_ok(m.user, (SZ)m.pitch * ( m.h - 1 ) + (SZ)m.w * 4, TRUE) ) {
		er = E_MACV;			/* its picture is not there any more */
	} else {
		for ( y = 0; y < m.h; y++ ) {
			knl_ua_put((UB *)m.user + (SZ)y * m.pitch, m.px + (SZ)y * m.w, (SZ)m.w * 4);
		}
	}
	Kfree(m.px);
	return er;
}

/* The environments of memory of a process that has ended, let go of */
EXPORT void knl_dp_prc_end( ID pid )
{
	UW	*gone[MEMENV_MAX];
	INT	i, n = 0;

	if ( pid <= 0 || !draw_lock() ) return;
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used && memenv[i].pid == pid ) {
			gone[n++] = memenv[i].px;
			memenv_drop(&memenv[i]);
		}
	}
	tk_unl_mtx(draw_mtx);
	for ( i = 0; i < n; i++ ) {
		Kfree(gone[i]);
	}
}

#ifdef USE_KTEST
/* How many environments of memory processes hold now, for the tests */
EXPORT INT knl_dp_mem_count( void )
{
	INT	i, n = 0;

	if ( !draw_lock() ) return E_SYS;
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used ) n++;
	}
	tk_unl_mtx(draw_mtx);
	return n;
}
#endif

LOCAL ID svc_fn_system( void )
{
	ID	fid = fn_system();

	return ( fid > 0 ) ? fid : E_NOEXS;
}

LOCAL ID svc_fn_find_style( CONST UB *names, UINT want, UINT *p_has )
{
	UB	*k;
	UINT	has = 0;
	ID	fid;

	if ( names == NULL ) return E_PAR;
	if ( p_has != NULL && !user_ok(p_has, sizeof(*p_has), TRUE) ) return E_MACV;
	k = (UB *)Kmalloc(SVC_FACES_MAX);
	if ( k == NULL ) return E_NOMEM;
	if ( !user_str(names, k, SVC_FACES_MAX) ) {
		Kfree(k);
		return E_MACV;
	}
	fid = fn_find_style(k, want, &has);
	Kfree(k);
	if ( p_has != NULL ) knl_ua_put(p_has, &has, sizeof(has));
	return fid;
}

/* The faces in use: how many, the one at a place among them, and what one is called */
LOCAL INT svc_fn_nface( void )
{
	return fn_nface();
}

LOCAL ID svc_fn_face_at( INT i )
{
	ID	fid = fn_face_at(i);

	return ( fid > 0 ) ? fid : E_NOEXS;
}

#define SVC_FAMILY_MAX	256		/* the longest name of a family given back */

LOCAL INT svc_fn_family( ID fid, UB *buf, INT max )
{
	UB	k[SVC_FAMILY_MAX];
	INT	n;

	if ( buf == NULL || max <= 0 ) return E_PAR;
	if ( max > SVC_FAMILY_MAX ) max = SVC_FAMILY_MAX;
	if ( !user_ok(buf, max, TRUE) ) return E_MACV;
	n = fn_family(fid, k, max);
	if ( n < 0 ) return n;
	if ( n >= max ) n = max - 1;
	k[n] = 0;
	knl_ua_put(buf, k, (SZ)n + 1);
	return n;
}

#ifdef USE_UITEST
/*
 * Where the time of the letters of processes goes, for a measurement:
 * taking the layer, setting the face as the process keeps it and back,
 * and the drawing or measuring itself. Said every FNM_EVERY calls.
 */
#define FNM_EVERY	1000
LOCAL UD	fnm_n, fnm_hold, fnm_set, fnm_op, fnm_back, fnm_all;

LOCAL UD fnm_now( void )
{
	UD	t = 0;

	(void)ts_get_mono(&t);
	return t;
}

LOCAL void fnm_say( void )
{
	if ( ++fnm_n < FNM_EVERY ) return;
	tm_printf((UB *)"fnsvc: %d calls all %d us hold %d set %d op %d back %d\n", (INT)fnm_n,
		  (INT)( fnm_all / 1000 ), (INT)( fnm_hold / 1000 ), (INT)( fnm_set / 1000 ),
		  (INT)( fnm_op / 1000 ), (INT)( fnm_back / 1000 ));
	fnm_n = fnm_hold = fnm_set = fnm_op = fnm_back = fnm_all = 0;
}
#define FNM_MARK(v)	UD v = fnm_now()
#define FNM_ADD(acc, from)	( (acc) += fnm_now() - (from) )
#else
#define FNM_MARK(v)
#define FNM_ADD(acc, from)
#endif

/*
 * Letters of a process: the face set as the process keeps it for as
 * long as they are drawn or measured, and put back after, all while the
 * layer is held (as text_as does for dp_text)
 */
LOCAL INT svc_fn_dra_txt( T_FNTXT *pk )
{
	T_FNTXT		k;
	T_FNSTATE	was;
	UB		room[SVC_TEXT_ROOM], *t = room;
	INT		r = E_PAR;
	BOOL		draws;

	if ( pk == NULL ) return E_PAR;
	if ( !user_ok(pk, sizeof(*pk), TRUE) ) return E_MACV;
	knl_ua_get(&k, pk, sizeof(k));
	if ( k.op < FN_OP_DRAW || k.op > FN_OP_HAS_VERT ) return E_PAR;
	draws = (BOOL)( k.op == FN_OP_DRAW || k.op == FN_OP_VDRAW );
	if ( draws && !knl_svc_dp_mine(k.gid) ) return E_ID;
	if ( k.st.px < 0 || k.st.px > 512 || k.st.xpx < 0 || k.st.xpx > 1024
	  || k.st.angle < 0 || k.st.angle >= 360 ) return E_PAR;
	t[0] = 0;
	if ( k.op != FN_OP_METRICS && k.op != FN_OP_HAS_VERT ) {
		if ( k.len < 0 || ( k.len > 0 && k.text == NULL ) ) return E_PAR;
		if ( k.len > 0 && !user_ok(k.text, k.len, FALSE) ) return E_MACV;
		if ( k.len >= SVC_TEXT_ROOM ) {
			t = (UB *)Kmalloc((SZ)k.len + 1);
			if ( t == NULL ) return E_NOMEM;
		}
		if ( k.len > 0 ) knl_ua_get(t, k.text, k.len);
		t[k.len] = 0;
	}
	FNM_MARK(m0);
	fn_hold();
	FNM_ADD(fnm_hold, m0);
	if ( fn_state_get(k.fid, &was) < E_OK ) {
		fn_release();
		if ( t != room ) Kfree(t);
		return E_ID;
	}
	FNM_MARK(m1);
	if ( k.st.px > 0 && fn_state_set(k.fid, &k.st) < E_OK ) {
		(void)fn_state_set(k.fid, &was);
		fn_release();
		if ( t != room ) Kfree(t);
		return E_OBJ;
	}
	FNM_ADD(fnm_set, m1);
	FNM_MARK(m2);
	switch ( k.op ) {
	case FN_OP_DRAW:	r = fn_draw(k.gid, k.fid, k.x, k.y, t, k.colour);	break;
	case FN_OP_WIDTH:	r = fn_width(k.fid, t);					break;
	case FN_OP_VDRAW:	r = fn_vdraw(k.gid, k.fid, k.x, k.y, t, k.colour);	break;
	case FN_OP_VWIDTH:	r = fn_vwidth(k.fid, t);				break;
	case FN_OP_EXTENT:	r = fn_extent(k.fid, t, &k.above, &k.below);		break;
	case FN_OP_FIT:		r = fn_fit(k.fid, t, k.width);				break;
	case FN_OP_METRICS:	r = fn_metrics(k.fid, &k.met);				break;
	case FN_OP_HAS_VERT:	r = fn_has_vert(k.fid, k.cp) ? 1 : 0;			break;
	default:		break;
	}
	FNM_ADD(fnm_op, m2);
	FNM_MARK(m3);
	(void)fn_state_set(k.fid, &was);
	FNM_ADD(fnm_back, m3);
	fn_release();
	if ( t != room ) Kfree(t);
#ifdef USE_UITEST
	FNM_ADD(fnm_all, m0);
	fnm_say();
#endif
	if ( k.op == FN_OP_EXTENT ) {
		knl_ua_put(&pk->above, &k.above, sizeof(k.above));
		knl_ua_put(&pk->below, &k.below, sizeof(k.below));
	} else if ( k.op == FN_OP_METRICS ) {
		knl_ua_put(&pk->met, &k.met, sizeof(k.met));
	}
	return r;
}

LOCAL const FP dp_svc_tbl[TSN_DP_MAX + 1] = {
	[TSN_NUMBER(TSN_DP_FILL_RECT)]	= F(svc_dp_fill_rect),
	[TSN_NUMBER(TSN_DP_FRAME_RECT)]	= F(svc_dp_frame_rect),
	[TSN_NUMBER(TSN_DP_LINE)]	= F(svc_dp_line),
	[TSN_NUMBER(TSN_DP_PUT_ARGB)]	= F(svc_dp_put_argb),
	[TSN_NUMBER(TSN_DP_TEXT)]	= F(svc_dp_text),
	[TSN_NUMBER(TSN_DP_TEXT_WIDTH)]	= F(svc_dp_text_width),
	[TSN_NUMBER(TSN_DP_DRAW_TAD)]	= F(svc_dp_draw_tad),
	[TSN_NUMBER(TSN_DP_IMG_DECODE)]	= F(svc_dp_img_decode),
	[TSN_NUMBER(TSN_DP_SET_VISIBLE)] = F(svc_dp_set_visible),
	[TSN_NUMBER(TSN_DP_REF)]	= F(svc_dp_ref),
	[TSN_NUMBER(TSN_DP_SET_MODE)]	= F(svc_dp_set_mode),
	[TSN_NUMBER(TSN_DP_PUT_PIXEL)]	= F(svc_dp_put_pixel),
	[TSN_NUMBER(TSN_DP_FILL_POLY)]	= F(svc_dp_fill_poly),
	[TSN_NUMBER(TSN_DP_DRAW_POLY)]	= F(svc_dp_draw_poly),
	[TSN_NUMBER(TSN_DP_LINE_WIDE)]	= F(svc_dp_line_wide),
	[TSN_NUMBER(TSN_DP_FRAME_OVAL)]	= F(svc_dp_frame_oval),
	[TSN_NUMBER(TSN_DP_PUT_IMAGE)]	= F(svc_dp_put_image),
	[TSN_NUMBER(TSN_DP_SCALE)]	= F(svc_dp_scale),
	[TSN_NUMBER(TSN_FN_SYSTEM)]	= F(svc_fn_system),
	[TSN_NUMBER(TSN_FN_FIND_STYLE)]	= F(svc_fn_find_style),
	[TSN_NUMBER(TSN_FN_DRA_TXT)]	= F(svc_fn_dra_txt),
	[TSN_NUMBER(TSN_DP_OPEN_MEM)]	= F(svc_dp_open_mem),
	[TSN_NUMBER(TSN_DP_CLOSE)]	= F(svc_dp_close),
	[TSN_NUMBER(TSN_FN_NFACE)]	= F(svc_fn_nface),
	[TSN_NUMBER(TSN_FN_FACE_AT)]	= F(svc_fn_face_at),
	[TSN_NUMBER(TSN_FN_FAMILY)]	= F(svc_fn_family),
};

EXPORT void knl_svc_dp_regist( void )
{
	(void)knl_svc_regist(TSN_CLASS_DP, dp_svc_tbl);
}
