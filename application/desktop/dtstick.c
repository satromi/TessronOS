/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtstick.c
 *	スクリプトの付箋 (docs/design/11-desktop.md 11.34.1): a script's
 *	link stuck on another program's window
 *
 *	A script is an object マイクロスクリプト opens (a figure with SCRIPT
 *	texts linked into it). Its link let go on the band of another
 *	program's window, or 〈実行〉's 付箋として貼る with the window picked
 *	from a list, starts マイクロスクリプト with the script and the window
 *	(T_DTSTICK of ts/dtreq.h). マイクロスクリプト opens the script's
 *	window as a subordinate window of that one ("sub"), at its band: the
 *	付箋. What is stuck where is the 付箋's window object itself -- it
 *	shows the script ("shows") and is subordinate to the window it is
 *	stuck on ("sub") -- so nothing else is kept: closing the 付箋's
 *	window takes it off, and it goes when the window it is on closes.
 *	The link stays where it was, as a 機能付箋 stays where it was put.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/om.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/uuid.h>
#include <ts/dtreq.h>
#include "desktop.h"
#include "../tacl/tacl_ids.h"
#include <ts/dlog.h>

#define MS_PROG		"microscript"
#define NAME_MAX	96		/* bytes of a name said on the message line */

LOCAL BOOL same_id( CONST UB *a, CONST char *b )
{
	while ( *a != 0 && *a == (UB)*b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == 0 && *b == 0 );
}

EXPORT BOOL dt_stick_able( CONST T_VOBJ *v )
{
	UB		*id = dt_link_app(v, -1);
	CONST DTPROG	*p;
	BOOL		ok;

	if ( id == NULL ) {
		return FALSE;
	}
	p = dt_prog_find(id);
	ok = (BOOL)( p != NULL && !p->builtin && ( same_id(p->id, MS_PROG) || same_id(p->id, TACL_APP_ID) ) );
	Kfree(id);
	return ok;
}

/* The window the script is stuck on now (a window that shows it), 0 none */
LOCAL INT stuck_at( CONST TS_UUID *script )
{
	INT	n = knl_wm_nwin(), wid;
	TS_UUID	u;

	for ( wid = 1; wid <= n; wid++ ) {
		if ( wm_obj_shown(wid, &u) && ts_uuid_cmp(&u, script) == 0 ) {
			return wid;
		}
	}
	return 0;
}

/*
 * Whether a script can be stuck on window wid: another program's window
 * of its own (with a name band), not one of the desktop's, whose parts
 * are not other programs' to work, and not a subordinate one (a tool
 * panel, another 付箋)
 */
LOCAL BOOL stickable_win( INT wid )
{
	T_WMWIN	w;

	if ( wid <= 0 || dt_win_of(wid) != NULL || wm_obj_maker(wid) <= 0 ) {
		return FALSE;
	}
	if ( wm_ref(wid, &w) < E_OK || ( w.attr & WM_ATTR_TITLE ) == 0 || w.parent > 0 ) {
		return FALSE;
	}
	return TRUE;
}

/* A name said on the message line: the object's, or the window's title, cut at a letter */
LOCAL void name_of( CONST TS_UUID *obj, INT wid, UB *out )
{
	UB	*n = NULL;
	char	t[WM_TITLE_MAX];

	out[0] = 0;
	if ( obj != NULL ) {
		n = om_store_name_dup(obj, NULL);
		(void)dt_fit(out, NAME_MAX, ( n != NULL ) ? n : (CONST UB *)"");
		if ( n != NULL ) Kfree(n);
	} else if ( wm_title(wid, t, sizeof(t)) >= 0 ) {
		(void)dt_fit(out, NAME_MAX, (CONST UB *)t);
	}
}

/* The link the next stick is of (dt_stick_link): its record's object and vobjid */
LOCAL struct {
	BOOL	on;
	TS_UUID	parent;
	TS_UUID	vobjid;
} stick_link;

EXPORT void dt_stick_link( CONST TS_UUID *parent, CONST TS_UUID *vobjid )
{
	stick_link.on = (BOOL)( parent != NULL && vobjid != NULL );
	if ( stick_link.on ) {
		stick_link.parent = *parent;
		stick_link.vobjid = *vobjid;
	}
}

EXPORT ER dt_stick_on( CONST T_VOBJ *v, INT wid )
{
	UB		*id = dt_link_app(v, -1);
	CONST DTPROG	*p;
	T_DTSTICKL	al;
	T_DTSTICK	a;
	UB		sn[NAME_MAX], wn[NAME_MAX], msg[2 * NAME_MAX + 96];
	INT		was;
	ER		er;

	/* the program that opens the script runs it: マイクロスクリプト or TACL, the same argument to either */
	p = ( id != NULL ) ? dt_prog_find(id) : NULL;
	if ( p == NULL || !same_id(p->id, TACL_APP_ID) ) p = dt_prog_find((CONST UB *)MS_PROG);
	if ( id != NULL ) Kfree(id);
	if ( p == NULL || p->builtin ) {
		(void)wm_msg_put("台本を動かすプログラムがないので、付箋を貼れません");
		return E_NOEXS;
	}
	name_of(&v->target, 0, sn);
	if ( !stickable_win(wid) ) {
		(void)wm_msg_put("このウインドウには付箋を貼れません");
		return E_OBJ;
	}
	/* one object is open in one window: a script stuck already is brought forward */
	if ( ( was = stuck_at(&v->target) ) > 0 ) {
		tm_sprintf(msg, (UB *)"付箋「%s」はもう貼ってあります", sn);
		(void)wm_msg_put((CONST char *)msg);
		wm_raise(was);
		wm_update();
		return E_OBJ;
	}
	knl_memset(&a, 0, sizeof(a));
	knl_memcpy(a.magic, DT_STICK_MAGIC, sizeof(a.magic));
	a.script = v->target;
	er = wm_obj_uuid(wid, &a.win);
	if ( er >= E_OK && stick_link.on && same_id(p->id, TACL_APP_ID) ) {
		/* the link stuck named, for TACL to keep the leave in its 付箋 */
		knl_memset(&al, 0, sizeof(al));
		al.s = a;
		knl_memcpy(al.magic, DT_STICK_LINK, sizeof(al.magic));
		al.parent = stick_link.parent;
		al.vobjid = stick_link.vobjid;
		er = dt_prog_run_arg(NULL, p, &al, sizeof(al));
	} else if ( er >= E_OK ) {
		er = dt_prog_run_arg(NULL, p, &a, sizeof(a));
	}
	stick_link.on = FALSE;
	name_of(NULL, wid, wn);
	DLOG(APP, (UB *)"desktop: script stuck on window %d: %d\n", wid, (INT)er);
	if ( er < E_OK ) {
		(void)wm_msg_put("付箋を貼れませんでした");
		return er;
	}
	/*
	 * the window it went on brought to the front with the keys: a
	 * subordinate window is out of sight while another group is in use,
	 * and the person is to see the 付箋 come up on it
	 */
	wm_raise(wid);
	(void)wm_focus(wid);
	wm_update();
	tm_sprintf(msg, (UB *)"付箋「%s」を「%s」に貼りました", sn, wn);
	(void)wm_msg_put((CONST char *)msg);
	return E_OK;
}

EXPORT void dt_stick_choose( DTWIN *host, CONST T_VOBJ *v )
{
	INT		max = knl_wm_nwin() + 1, n, i, k = 0, pick;
	INT		*wids = (INT *)Kmalloc(sizeof(INT) * (SZ)max);
	INT		*ok = (INT *)Kmalloc(sizeof(INT) * (SZ)max);
	char		**names = (char **)Kcalloc((SZ)max, sizeof(char *));
	UB		sn[NAME_MAX], title[NAME_MAX + 64];

	DLOG(APP, (UB *)"desktop: script to stick: the window asked for\n");
	if ( host == NULL ) {
		host = dt_first_win();
	}
	if ( wids == NULL || ok == NULL || names == NULL || host == NULL ) {
		(void)wm_msg_put("付箋を貼れませんでした");
		goto out;
	}
	/* the windows it can go on, nearest first, as ウインドウ lists them */
	n = wm_list(wids, max);
	for ( i = 0; i < n; i++ ) {
		char	t[WM_TITLE_MAX];

		if ( !stickable_win(wids[i]) || wm_title(wids[i], t, sizeof(t)) < 0 ) {
			continue;
		}
		names[k] = (char *)Kmalloc(sizeof(t));
		if ( names[k] == NULL ) {
			break;
		}
		(void)dt_fit((UB *)names[k], sizeof(t), (CONST UB *)t);
		ok[k++] = wids[i];
	}
	if ( k == 0 ) {
		(void)wm_msg_put("付箋を貼れるウインドウがありません");
		goto out;
	}
	name_of(&v->target, 0, sn);
	tm_sprintf(title, (UB *)"付箋「%s」を貼るウインドウ：", sn);
	pick = dt_list_form(host, (CONST char *)title, (CONST char *CONST *)names, k, 0);
	if ( pick >= 0 && pick < k ) {
		(void)dt_stick_on(v, ok[pick]);
	}
out:
	for ( i = 0; names != NULL && i < max; i++ ) {
		if ( names[i] != NULL ) Kfree(names[i]);
	}
	if ( names != NULL ) Kfree(names);
	if ( wids != NULL ) Kfree(wids);
	if ( ok != NULL ) Kfree(ok);
}

EXPORT BOOL dt_stick_carry( CONST T_DTREQ *rq, INT px, INT py )
{
	T_VOBJ	*v;
	INT	wid = 0;
	UINT	bar = 0;
	INT	part;
	BOOL	is;

	if ( ( rq->flags & ( DT_F_TEXT | DT_F_FRAG ) ) != 0 ) {
		return FALSE;			/* letters or a piece of a figure, not a link */
	}
	part = wm_part_at(px, py, &wid, &bar);
	if ( ( part != WM_PART_TITLE && part != WM_PART_PICT ) || wid <= 0 || dt_win_of(wid) != NULL ) {
		return FALSE;			/* not on the band of a program's window */
	}
	v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	if ( v == NULL ) {
		return FALSE;
	}
	tad_vobj_init(v);
	v->target = rq->target;
	v->recno = -1;
	is = (BOOL)( dt_req_applist(rq, v) >= E_OK && dt_stick_able(v) );
	if ( is ) {
		(void)dt_stick_on(v, wid);
	}
	tad_vobj_clear(v);
	Kfree(v);
	return is;
}

/*
 * 付箋として貼る asked by a program (DT_RQ_EXEC of DT_STICK_APP): the
 * request is answered at once, and the panel that waits for the person
 * comes up after it, from the loop (dt_stick_later_run), so that the
 * program does not wait for the person's choice. One at a time: a later
 * ask takes the place of one not yet run.
 */
LOCAL struct {
	BOOL	on;
	TS_UUID	win;			/* the program's window the panel stands over */
	TS_UUID	script;
	BOOL	named;			/* the program named the link (DT_F_LINK) */
	TS_UUID	parent;
	TS_UUID	vobjid;
} stick_later;

EXPORT ER dt_stick_later( CONST TS_UUID *win, CONST TS_UUID *script )
{
	stick_later.win = *win;
	stick_later.script = *script;
	stick_later.named = dt_plink_now(&stick_later.parent, &stick_later.vobjid);
	stick_later.on = TRUE;
	return E_OK;
}

EXPORT void dt_stick_later_run( void )
{
	T_VOBJ	*v;

	if ( !stick_later.on ) {
		return;
	}
	stick_later.on = FALSE;
	v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	if ( v == NULL ) {
		(void)wm_msg_put("付箋を貼れませんでした");
		return;
	}
	tad_vobj_init(v);
	v->target = stick_later.script;
	v->recno = -1;
	wm_obj_quiet(TRUE);		/* the keys that answer are the panel's, not the program's */
	if ( stick_later.named ) dt_stick_link(&stick_later.parent, &stick_later.vobjid);
	dt_stick_choose(dt_host_of(&stick_later.win), v);
	dt_stick_link(NULL, NULL);
	wm_obj_quiet(FALSE);
	tad_vobj_clear(v);
	Kfree(v);
}
