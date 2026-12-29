/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtfuncset.c
 *	機能の設定 (docs/design/10-display.md 10.11.4): which functions
 *	〈機能〉 shows and in which order the programs that offer them come,
 *	as lines "FUNC<tab>id<tab>code<tab>show|hide" in record 1 of
 *	SYSDEF_CONF_FUNC (system.conf.functions of the system box), and the
 *	desktop's panel that 〈機能の設定...〉 puts up to change them.
 *
 *	A program is named by its id, which stays when a package updates it.
 *	The programs come in the order of their first lines; those with no
 *	line come after, by their names (dtfunc.c). A function with no line
 *	is shown. Nothing is written until the person changes something;
 *	then a line is written for every function there is, in the order
 *	the menu lists them, so the order stays as the person made it.
 *
 *	The panel (panel 1 of SYSDEF_BOX_FUNCSET) lists "program：function"
 *	and whether it is shown, and its buttons show or hide the function
 *	chosen and move its program one up or one down. Each change is
 *	written at once; 〈閉じる〉 puts the panel away.
 *
 *	A program of functions alone ("window": false) opened without a
 *	call is not started (dtprog.c); panel 2 of the same data box tells
 *	that it is used from 〈機能〉 and lists the functions it offers, with
 *	a button that puts up the panel of 機能の設定.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/hid.h>
#include <ts/om.h>
#include <ts/ob.h>
#include <ts/conf.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include "desktop.h"
#include <ts/dlog.h>

#define FS_KEY		"FUNC"
#define FS_RT		15		/* a record of text, as the other settings have */
#define FS_HEAD		"# 機能を提供するプログラムの順番と、〈機能〉のメニューに出すか(show)出さないか(hide)\n" \
			"# FUNC<タブ>プログラムのid<タブ>code<タブ>show|hide。行のない機能は出す\n"
#define FS_PANEL	1
#define FS_LIST		1		/* the parts of the panel, as the data box numbers them */
#define FS_SHOW		11
#define FS_HIDE		12
#define FS_UP		13
#define FS_DOWN		14
#define FS_CLOSE	15
#define KEY_ENTER	0x28
#define KEY_ESC		0x29
#define FO_PANEL	2		/* the panel of a program of functions alone */
#define FO_SAYS		1		/* what it is: "この小物は、..." */
#define FO_LIST		3		/* its functions */
#define FO_SET		11		/* 〈機能の設定...〉 */
#define FO_CLOSE	15

/* The settings' object: FALSE when the system has none */
LOCAL BOOL fcs_obj( TS_UUID *u )
{
	T_OBREF	r;

	return (BOOL)( knl_sys_find(SYSROLE_CONF_FUNC, SYSDEF_CONF_FUNC, u) && ob_ref_obj(u, &r) >= E_OK );
}

EXPORT UB *dt_func_conf_text( SZ *p_size )
{
	TS_UUID	u;

	*p_size = 0;
	return fcs_obj(&u) ? knl_obj_record(&u, 1, p_size) : NULL;
}

/* Whether a word of a line is the whole of s */
LOCAL BOOL word_is( CONST UB *w, INT wlen, CONST UB *s )
{
	INT	i;

	for ( i = 0; i < wlen && s[i] != 0 && s[i] == w[i]; i++ ) ;
	return (BOOL)( i == wlen && s[i] == 0 );
}

EXPORT INT dt_func_conf_rank( CONST UB *text, SZ size, CONST UB *id )
{
	CONST UB	*val, *w;
	INT		vlen, wlen, nth;

	for ( nth = 0; text != NULL && cf_find(text, (INT)size, FS_KEY, nth, &val, &vlen); nth++ ) {
		if ( cf_wfind(val, vlen, 0, &w, &wlen) && word_is(w, wlen, id) ) {
			return nth;
		}
	}
	return -1;
}

EXPORT BOOL dt_func_conf_shown( CONST UB *text, SZ size, CONST UB *id, CONST UB *code )
{
	CONST UB	*val, *w;
	INT		vlen, wlen, nth;

	for ( nth = 0; text != NULL && cf_find(text, (INT)size, FS_KEY, nth, &val, &vlen); nth++ ) {
		if ( cf_wfind(val, vlen, 0, &w, &wlen) && word_is(w, wlen, id)
		  && cf_wfind(val, vlen, 1, &w, &wlen) && word_is(w, wlen, code) ) {
			return (BOOL)!( cf_wfind(val, vlen, 2, &w, &wlen) && word_is(w, wlen, (CONST UB *)"hide") );
		}
	}
	return TRUE;
}

/* ---------------------------------------------------------------- writing */

LOCAL SZ fcs_put( UB *b, SZ at, SZ max, CONST char *s )
{
	while ( *s != 0 && at < max ) {
		b[at++] = (UB)*s++;
	}
	return at;
}

/* The functions written in the order of r, every one */
LOCAL ER fcs_write( CONST DTFNREF *r, INT n )
{
	TS_UUID	u;
	SZ	max = (SZ)sizeof(FS_HEAD), at = 0;
	UB	*b;
	INT	i;
	ER	er;

	if ( !fcs_obj(&u) ) {
		return E_NOEXS;
	}
	for ( i = 0; i < n; i++ ) {
		max += (SZ)sizeof(FS_KEY) + knl_strlen((CONST char *)r[i].p->id)
		     + knl_strlen((CONST char *)r[i].p->func[r[i].fi].code) + 8;
	}
	b = (UB *)Kmalloc(max);
	if ( b == NULL ) {
		return E_NOMEM;
	}
	at = fcs_put(b, at, max, FS_HEAD);
	for ( i = 0; i < n; i++ ) {
		at = fcs_put(b, at, max, FS_KEY "\t");
		at = fcs_put(b, at, max, (CONST char *)r[i].p->id);
		at = fcs_put(b, at, max, "\t");
		at = fcs_put(b, at, max, (CONST char *)r[i].p->func[r[i].fi].code);
		at = fcs_put(b, at, max, r[i].show ? "\tshow\n" : "\thide\n");
	}
	er = knl_obj_record_put(&u, 1, FS_RT, 0, b, at);
	Kfree(b);
	return er;
}

/* The first and the last place of the functions of r[at]'s program, which stand together */
LOCAL void fcs_block( CONST DTFNREF *r, INT n, INT at, INT *p_first, INT *p_last )
{
	INT	f = at, l = at;

	while ( f > 0 && r[f - 1].p == r[at].p ) f--;
	while ( l + 1 < n && r[l + 1].p == r[at].p ) l++;
	*p_first = f;
	*p_last = l;
}

/*
 * The program of r[at] moved one place up (dir -1) or down (+1) among
 * the programs, its functions together, the two programs changing
 * places: the table as it is to be written, in a table of its own
 * (Kfree it); NULL when it is first or last already, or there is not
 * the memory.
 */
LOCAL DTFNREF *fcs_move( CONST DTFNREF *r, INT n, INT at, INT dir )
{
	DTFNREF	*t;
	INT	f, l, a1, a2, b1, b2, i, k = 0;

	fcs_block(r, n, at, &f, &l);
	if ( dir < 0 ) {
		if ( f == 0 ) return NULL;
		fcs_block(r, n, f - 1, &a1, &a2);
		b1 = f;
		b2 = l;
	} else {
		if ( l + 1 >= n ) return NULL;
		a1 = f;
		a2 = l;
		fcs_block(r, n, l + 1, &b1, &b2);
	}
	t = (DTFNREF *)Kmalloc(sizeof(DTFNREF) * (SZ)n);
	if ( t == NULL ) {
		return NULL;
	}
	/* what comes before, the later block, the earlier one, what comes after */
	for ( i = 0; i < a1; i++ ) t[k++] = r[i];
	for ( i = b1; i <= b2; i++ ) t[k++] = r[i];
	for ( i = a1; i <= a2; i++ ) t[k++] = r[i];
	for ( i = b2 + 1; i < n; i++ ) t[k++] = r[i];
	return t;
}

/* ---------------------------------------------------------------- the panel */

/* The names of the list, one after another, each ending in a nought: "program：function<tab>出す" */
LOCAL UB *fcs_names( CONST DTFNREF *r, INT n, INT *p_len )
{
	SZ	total = 1, at = 0;
	UB	*b;
	INT	i;

	*p_len = 0;
	for ( i = 0; i < n; i++ ) {
		total += knl_strlen((CONST char *)r[i].p->name) + knl_strlen((CONST char *)r[i].p->func[r[i].fi].label) + 32;
	}
	b = (UB *)Kmalloc(total);
	if ( b == NULL ) {
		return NULL;
	}
	for ( i = 0; i < n; i++ ) {
		at = fcs_put(b, at, total, (CONST char *)r[i].p->name);
		at = fcs_put(b, at, total, "：");
		at = fcs_put(b, at, total, (CONST char *)r[i].p->func[r[i].fi].label);
		at = fcs_put(b, at, total, r[i].show ? "\t出す" : "\t出さない");
		b[at++] = 0;
	}
	*p_len = (INT)at;
	return b;
}

/* The part numbered num of a definition: its place among the parts, -1 none */
LOCAL INT fcs_part( CONST T_WMPANEL *def, INT num )
{
	INT	i;

	for ( i = 0; i < def->npart; i++ ) {
		if ( def->part[i].num == num ) return i;
	}
	return -1;
}

/* The list shown anew with the function at (0 up, -1 none) chosen */
LOCAL void fcs_show( INT pid, INT li, CONST DTFNREF *r, INT n, INT at )
{
	INT	len;
	UB	*names = fcs_names(r, n, &len);

	if ( names != NULL ) {
		(void)knl_pn_set_names(pid, li, names, len);
		Kfree(names);
	}
	(void)wm_panel_set(pid, FS_LIST, ( at >= 0 && at < n ) ? at + 1 : 0);
	wm_panel_draw(pid);
	wm_update();
#ifdef USE_UITEST
	{
		INT	i, shown = 0;

		for ( i = 0; i < n; i++ ) if ( r[i].show ) shown++;
		DLOG(APP, (UB *)"desktop: funcset %d of %d shown, chosen %d\n", shown, n, at + 1);	/* for the tests */
		for ( i = 0; i < n; i++ ) {
			DLOG(APP, (UB *)"desktop: funcset %d %s %s %s\n", i + 1, r[i].p->id,
				  r[i].p->func[r[i].fi].code, r[i].show ? "show" : "hide");
		}
	}
#endif
}

/* A change written (w, as long as the table), and the table read again as the menu will have it: where p's function fi is then */
LOCAL INT fcs_changed( DTFNREF **p_r, INT *p_n, CONST DTFNREF *w, CONST DTPROG *p, INT fi )
{
	ER	er = fcs_write(w, *p_n);
	INT	i;

	if ( er < E_OK ) {
		(void)wm_msg_put("機能の設定に書き込めませんでした");
		DLOG(APP, (UB *)"dtfuncset: not written (%d)\n", (INT)er);
	}
	if ( *p_r != NULL ) Kfree(*p_r);
	*p_n = dt_func_all(p_r);
	for ( i = 0; i < *p_n; i++ ) {
		if ( (*p_r)[i].p == p && (*p_r)[i].fi == fi ) return i;
	}
	return -1;
}

LOCAL void fcs_act( INT pid, INT li, INT num, DTFNREF **p_r, INT *p_n )
{
	CONST DTPROG	*p;
	INT		v = 0, at, fi;
	DTFNREF		*t;

	(void)wm_panel_get(pid, FS_LIST, &v);
	at = v - 1;
	if ( at < 0 || at >= *p_n ) {
		return;				/* nothing chosen */
	}
	p = (*p_r)[at].p;
	fi = (*p_r)[at].fi;
	if ( num == FS_SHOW || num == FS_HIDE ) {
		t = (DTFNREF *)Kmalloc(sizeof(DTFNREF) * (SZ)*p_n);
		if ( t == NULL ) return;
		knl_memcpy(t, *p_r, sizeof(DTFNREF) * (SZ)*p_n);
		t[at].show = (BOOL)( num == FS_SHOW );
	} else {
		t = fcs_move(*p_r, *p_n, at, ( num == FS_UP ) ? -1 : 1);
		if ( t == NULL ) return;	/* first or last already */
	}
	at = fcs_changed(p_r, p_n, t, p, fi);
	Kfree(t);
	fcs_show(pid, li, *p_r, *p_n, at);
}

EXPORT void dt_func_set_open( INT wid )
{
	TS_UUID		box;
	T_WMPANEL	*def;
	T_WMEV		ev;
	DTFNREF		*r = NULL;
	UINT		ans = WM_ANS_NONE, taken;
	INT		n, pid, pwid, li, i, num;

	if ( wid < 0 || ts_str_to_uuid(SYSDEF_BOX_FUNCSET, &box) < E_OK ) {
		return;
	}
	def = wm_panel_new(0);
	if ( def == NULL ) {
		return;
	}
	if ( knl_pn_load(&box, FS_PANEL, def, NULL, 0) < E_OK || ( li = fcs_part(def, FS_LIST) ) < 0 ) {
		wm_panel_free(def);
		(void)wm_msg_put("機能の設定のパネルを出せませんでした");
		return;
	}
	/* the buttons that change something leave the panel open */
	for ( num = FS_SHOW; num <= FS_DOWN; num++ ) {
		if ( ( i = fcs_part(def, num) ) >= 0 ) def->part[i].answer = WM_ANS_ACT + (UINT)( num - FS_SHOW );
	}
	if ( ( i = fcs_part(def, FS_CLOSE) ) >= 0 ) def->part[i].answer = WM_ANS_OK;
	n = dt_func_all(&r);
	{
		/* over the middle of the window's work area (screen coordinates), kept on the screen */
		T_WMWIN	w;
		INT	pw = def->r.right - def->r.left, ph = def->r.bottom - def->r.top;

		pid = ( wid > 0 && wm_ref(wid, &w) >= E_OK )
		    ? wm_panel_open_at(wid, def, ( w.work.left + w.work.right ) / 2 - pw / 2,
				       ( w.work.top + w.work.bottom ) / 2 - ph / 2)
		    : wm_panel_open_centre(wid, def);
	}
	wm_panel_free(def);
	if ( pid < 0 ) {
		if ( r != NULL ) Kfree(r);
		return;
	}
	pwid = wm_panel_wid(pid);
	(void)wm_focus( ( wid > 0 ) ? wid : pwid );
	fcs_show(pid, li, r, n, ( n > 0 ) ? 0 : -1);
#ifdef USE_UITEST
	{
		/* where the parts are on the screen, for the steps that press them */
		static CONST INT nums[] = { FS_LIST, FS_SHOW, FS_HIDE, FS_UP, FS_DOWN, FS_CLOSE };
		T_DPRECT	pr;

		for ( i = 0; i < (INT)( sizeof(nums) / sizeof(nums[0]) ); i++ ) {
			if ( wm_panel_part_screen(pid, nums[i], &pr) >= E_OK ) {
				DLOG(APP, (UB *)"desktop: funcset part %d %d %d %d %d\n", nums[i],
					  (INT)pr.left, (INT)pr.top, (INT)pr.right, (INT)pr.bottom);
			}
		}
	}
#endif

	/* every input seen here while it is up, as the desktop's other panels take it */
	taken = wm_input_grab(WM_GRAB_SEE | WM_GRAB_KEYS);
	while ( ans != WM_ANS_OK && ans != WM_ANS_CANCEL ) {
		if ( dt_stopping() || wm_panel_wid(pid) <= 0 ) {
			break;			/* the session ends, or the window went */
		}
		dt_requests_short();
		if ( wm_read_event(&ev, 2000) < E_OK ) {
			continue;
		}
		if ( ( ev.type == HID_EV_KEY_DOWN || ev.type == HID_EV_KEY_UP ) && ev.wid != wid && ev.wid != pwid ) {
			continue;
		}
		if ( ev.type == HID_EV_KEY_DOWN && ev.code == KEY_ENTER ) {
			break;
		}
		ans = WM_ANS_NONE;
		if ( wm_panel_event(pid, &ev, &ans) < E_OK ) {
			break;
		}
		if ( ans >= WM_ANS_ACT ) {
			fcs_act(pid, li, FS_SHOW + (INT)( ans - WM_ANS_ACT ), &r, &n);
		}
		wm_update();
	}
	(void)wm_input_grab(taken);
	if ( wm_panel_wid(pid) > 0 ) (void)wm_panel_close(pid);
	wm_update();
	if ( r != NULL ) Kfree(r);
#ifdef USE_UITEST
	DLOG(APP, (UB *)"desktop: funcset closed\n");	/* for the tests */
#endif
}

/* ---------------------------------------------------------------- a program of functions alone */

/*
 * The one noted by dt_func_only_tell, for dt_func_only_poll: the
 * program by its object, as the table of programs may be read again in
 * between. Only the desktop's task notes and takes it.
 */
LOCAL BOOL	fo_asked = FALSE;
LOCAL TS_UUID	fo_prog;
LOCAL INT	fo_wid = 0;

EXPORT void dt_func_only_tell( CONST DTPROG *p, INT wid )
{
	if ( p == NULL ) {
		return;
	}
	fo_prog = p->uuid;
	fo_wid = ( wid > 0 ) ? wid : 0;
	fo_asked = TRUE;
	DLOG(APP, (UB *)"desktop: %s has functions alone, not started\n", p->id);
}

/* The labels of p's functions, one after another, each ending in a nought */
LOCAL UB *fo_names( CONST DTPROG *p, INT *p_len )
{
	SZ	total = 1, at = 0;
	UB	*b;
	INT	i;

	*p_len = 0;
	for ( i = 0; i < p->nfunc; i++ ) {
		total += knl_strlen((CONST char *)p->func[i].label) + 1;
	}
	b = (UB *)Kmalloc(total);
	if ( b == NULL ) {
		return NULL;
	}
	for ( i = 0; i < p->nfunc; i++ ) {
		at = fcs_put(b, at, total, (CONST char *)p->func[i].label);
		b[at++] = 0;
	}
	*p_len = (INT)at;
	return b;
}

/* Panel 2 put up for p over window wid (0: the screen) until it is closed: TRUE for 〈機能の設定...〉 */
LOCAL BOOL fo_show( CONST DTPROG *p, INT wid )
{
	TS_UUID		box;
	T_WMPANEL	*def;
	T_WMEV		ev;
	T_WMWIN		w;
	UB		*names;
	UINT		ans = WM_ANS_NONE, taken;
	INT		pid, pwid, li, i, len;
	BOOL		set = FALSE;

	if ( ts_str_to_uuid(SYSDEF_BOX_FUNCSET, &box) < E_OK || ( def = wm_panel_new(0) ) == NULL ) {
		return FALSE;
	}
	if ( knl_pn_load(&box, FO_PANEL, def, NULL, 0) < E_OK || ( li = fcs_part(def, FO_LIST) ) < 0 ) {
		wm_panel_free(def);
		(void)wm_msg_put("機能から使うプログラムです");
		return FALSE;
	}
	/* the data box says it of an accessory; another kind is said as a program */
	if ( p->kind != DT_PK_ACCESSORY && ( i = fcs_part(def, FO_SAYS) ) >= 0 ) {
		(void)wm_part_set_label(&def->part[i],
			(CONST UB *)"このプログラムは、ウインドウのメニューの〈機能〉から使います。", -1);
	}
	if ( ( i = fcs_part(def, FO_SET) ) >= 0 ) def->part[i].answer = WM_ANS_ACT;
	if ( ( i = fcs_part(def, FO_CLOSE) ) >= 0 ) def->part[i].answer = WM_ANS_OK;
	{
		INT	pw = def->r.right - def->r.left, ph = def->r.bottom - def->r.top;

		pid = ( wid > 0 && wm_ref(wid, &w) >= E_OK )
		    ? wm_panel_open_at(wid, def, ( w.work.left + w.work.right ) / 2 - pw / 2,
				       ( w.work.top + w.work.bottom ) / 2 - ph / 2)
		    : wm_panel_open_centre(0, def);
	}
	wm_panel_free(def);
	if ( pid < 0 ) {
		return FALSE;
	}
	names = fo_names(p, &len);
	if ( names != NULL ) {
		(void)knl_pn_set_names(pid, li, names, len);
		Kfree(names);
	}
	pwid = wm_panel_wid(pid);
	(void)wm_focus( ( pwid > 0 ) ? pwid : wid );
	wm_panel_draw(pid);
	wm_update();
#ifdef USE_UITEST
	{
		/* what it shows and where its buttons are, for the steps that press them */
		static CONST INT nums[] = { FO_SET, FO_CLOSE };
		T_DPRECT	pr;

		DLOG(APP, (UB *)"desktop: funconly %s %d functions\n", p->id, p->nfunc);
		for ( i = 0; i < p->nfunc; i++ ) {
			DLOG(APP, (UB *)"desktop: funconly %d %s\n", i + 1, p->func[i].label);
		}
		for ( i = 0; i < (INT)( sizeof(nums) / sizeof(nums[0]) ); i++ ) {
			if ( wm_panel_part_screen(pid, nums[i], &pr) >= E_OK ) {
				DLOG(APP, (UB *)"desktop: funconly part %d %d %d %d %d\n", nums[i],
					  (INT)pr.left, (INT)pr.top, (INT)pr.right, (INT)pr.bottom);
			}
		}
	}
#endif

	/* every input seen here while it is up, as the desktop's other panels take it */
	taken = wm_input_grab(WM_GRAB_SEE | WM_GRAB_KEYS);
	while ( ans != WM_ANS_OK && ans != WM_ANS_CANCEL && ans != WM_ANS_ACT ) {
		if ( dt_stopping() || wm_panel_wid(pid) <= 0 ) {
			break;			/* the session ends, or the panel went */
		}
		dt_requests_short();
		if ( wm_read_event(&ev, 2000) < E_OK ) {
			continue;
		}
		if ( ( ev.type == HID_EV_KEY_DOWN || ev.type == HID_EV_KEY_UP ) && ev.wid != wid && ev.wid != pwid ) {
			continue;		/* typed into another window: that window's */
		}
		if ( ev.type == HID_EV_KEY_DOWN && ( ev.code == KEY_ENTER || ev.code == KEY_ESC ) ) {
			UINT	code = ev.code;
			INT	k;

			/* its release taken here as well, before a window has the keys again */
			for ( k = 0; k < 10 && wm_read_event(&ev, 100) >= E_OK; k++ ) {
				if ( ev.type == HID_EV_KEY_UP && ev.code == code ) break;
			}
			break;
		}
		ans = WM_ANS_NONE;
		if ( wm_panel_event(pid, &ev, &ans) < E_OK ) {
			break;
		}
		wm_update();
	}
	(void)wm_input_grab(taken);
	set = (BOOL)( ans == WM_ANS_ACT );
	if ( wm_panel_wid(pid) > 0 ) (void)wm_panel_close(pid);
	wm_update();
#ifdef USE_UITEST
	DLOG(APP, (UB *)"desktop: funconly closed%s\n", set ? ", 機能の設定" : "");	/* for the tests */
#endif
	return set;
}

EXPORT void dt_func_only_poll( void )
{
	CONST DTPROG	*p;
	T_WMWIN		w;
	INT		wid;

	if ( !fo_asked ) {
		return;
	}
	fo_asked = FALSE;
	wid = ( fo_wid > 0 && wm_ref(fo_wid, &w) >= E_OK ) ? fo_wid : 0;
	p = dt_prog_of(&fo_prog);
	if ( p == NULL || p->nfunc <= 0 ) {
		return;				/* taken away meanwhile */
	}
	if ( fo_show(p, wid) ) {
		dt_func_set_open(wid);
	}
}
