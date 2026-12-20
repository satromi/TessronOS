/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtlogin.c
 *	The screens of the login and the lock, and the one that makes the
 *	first user (design 8.7.8, 11.37)
 *
 *	Nobody uses the machine without logging in. The desktop puts these
 *	screens in the system's session: an ordinary window of its own,
 *	not moved nor closed, holding a panel of the data box
 *	SYSDEF_BOX_LOGIN (panel 1 the login and the lock, panel 2 the first
 *	user, panel 3 the power). The window has WM_ATTR_LOGIN, and the
 *	login gate of the window layer is on while it is up (wm_login_gate):
 *	only these windows are drawn and given the input, so that no
 *	program can lay a screen of its own that looks like this one over
 *	it or under it, and none sees what is typed into it.
 *
 *	The password is checked here (knl_ob_login_check) and given to no
 *	process. A wrong one is told and asked again, at once: no wait and
 *	no lock-out (U-5). A person's session is then made (knl_ses_create)
 *	and made the active one (knl_ses_switch). Several persons' sessions
 *	are kept at once: another person logs in beside a locked one, and a
 *	person who has a session is taken back to it.
 *
 *	With no person's account at all -- the first start, and a system
 *	updated from one where the machine was used as 利用者 -- the screen
 *	that makes the first user stands in its place: a name and a
 *	password, and on an update where 管理者 had a password, that
 *	password, which the first user takes as theirs when they leave
 *	theirs empty. The first user is of the administrators' group, and
 *	takes over what was 利用者's (knl_usres_adopt, knl_wifi_adopt).
 *
 *	The panels are worked by a loop of their own, dt_login_run, not by
 *	dt_pn_run: unlike every other panel, these give the second button's
 *	menu (SYSDEF_MENU_LOGIN), whose only item is the screen keyboard.
 *	That keyboard is started as the system, in the system's session, of
 *	no person's, and its keys reach these screens alone (the window
 *	layer gives them only to the windows the gate lets through); it ends
 *	with the screen. Nothing else is started from here.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/hid.h>
#include <ts/mn.h>
#include <ts/ob.h>
#include <ts/proc.h>
#include <ts/dt.h>
#include <ts/so.h>
#include <ts/look.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/lockup.h>
#include "desktop.h"
#include <ts/dlog.h>

#define KEY_ENTER	0x28

/* panel 1: the login and the lock */
#define LG_PANEL	1
#define LG_LIST		1
#define LG_NAME		2
#define LG_PW		3
#define LG_SAY		4
#define LG_CLOCK	5
#define LG_OK		11
#define LG_POWER	12
/* panel 2: the first user */
#define FU_PANEL	2
#define FU_NAME		1
#define FU_PW		2
#define FU_PW2		3
#define FU_OLD		4
#define FU_SAY		5
#define FU_SAY2		6
#define FU_OLDL		9
#define FU_OK		11
#define FU_POWER	12
/* panel 3: the power */
#define PW_PANEL	3
#define PW_DOWN		1
#define PW_RESTART	2
#define PW_SLEEP	3

#define LG_TICK_MS	500

/*
 * The answers of the screen's buttons. Both are of WM_ANS_ACT or more, told
 * once for the press that gave them: the screen stays up after a password
 * typed wrong, and a WM_ANS_OK, which ends a panel, would be answered again
 * for every input after it (wm_panel_event), each taken as 〈ログイン〉 pressed
 * once more on the box emptied for the password to be typed again.
 */
#define LG_ANS_POWER	WM_ANS_ACT
#define LG_ANS_GO	( WM_ANS_ACT + 1 )

IMPORT ER	knl_pm_sleep( CONST char *why ) __attribute__((weak));
IMPORT void	knl_wifi_adopt( CONST TS_UUID *to ) __attribute__((weak));
IMPORT ER	knl_ob_login_check( CONST TS_UUID *user, CONST UB *password, T_OBCRD *crd );

/* What one turn of the screen has */
typedef struct {
	INT		wid;		/* its window */
	INT		pid;		/* its panel, in the window */
	BOOL		first;		/* the first user's screen (panel 2), else the login's (panel 1) */
	BOOL		old;		/* 管理者 has a password the first user takes over */
	ID		locked;		/* the session locked, chosen to start with; 0 none */
	TS_UUID		*users;		/* the persons' accounts listed (knl_usres_users) */
	INT		nuser;
	INT		chosen;		/* the list's row chosen, 1 up; 0 none */
	INT		list_at;	/* the places among the parts (knl_pn_*) of LG_LIST, */
	INT		name_at;	/* LG_NAME or FU_NAME, */
	INT		pw_at;		/* LG_PW or FU_PW, */
	INT		old_at;		/* and FU_OLD; -1 one the panel has not */
	TS_TIME		shown;		/* the time the clock shows */
	DTWIN		host;		/* the window, for what asks over a window of the desktop's */
} LGSCR;

LOCAL ID	lg_skb = 0;		/* the screen keyboard started for these screens, 0 none */
LOCAL volatile INT dt_ses_asked = DT_SES_NONE;	/* ロック, ログアウト chosen as the first window closes */
LOCAL volatile BOOL lg_up = FALSE;

/* the steps' login (dtuitest.c): put in the boxes and pressed on the next turn */
LOCAL UB	*lg_test_name = NULL, *lg_test_pw = NULL;
LOCAL volatile BOOL lg_test_go = FALSE;

/* ---------------------------------------------------------------- what the session is asked to do */

EXPORT void dt_ses_ask( INT what )
{
	dt_ses_asked = what;
}

EXPORT INT dt_ses_take( void )
{
	INT	w = dt_ses_asked;

	dt_ses_asked = DT_SES_NONE;
	return w;
}

EXPORT BOOL dt_login_up( void )
{
	return lg_up;
}

/* ---------------------------------------------------------------- helpers */

LOCAL INT lg_part( CONST T_WMPANEL *def, INT num )
{
	INT	i;

	for ( i = 0; i < def->npart; i++ ) {
		if ( def->part[i].num == num ) return i;
	}
	return -1;
}

/* A user's name, whole, in memory of its own (Kfree it); NULL none */
LOCAL UB *lg_name_of( CONST TS_UUID *user )
{
	UB	*b;
	SZ	asz = 0;

	if ( ob_ref_nam(user, NULL, 0, &asz) < E_OK || asz <= 0 || asz >= 0x10000 ) {
		return NULL;
	}
	b = (UB *)Kmalloc(asz + 1);
	if ( b != NULL && ob_ref_nam(user, b, asz + 1, &asz) >= E_OK ) {
		b[asz] = 0;
		return b;
	}
	if ( b != NULL ) Kfree(b);
	return NULL;
}

LOCAL BOOL lg_same( CONST UB *a, CONST UB *b )
{
	return (BOOL)( a != NULL && b != NULL && knl_strcmp((CONST char *)a, (CONST char *)b) == 0 );
}

/* The words of a box, whole (Kfree them); NULL none or no memory */
LOCAL UB *lg_text( INT pid, INT num )
{
	UB	*b = NULL;

	return ( wm_panel_text_all(pid, num, &b) >= 0 ) ? b : NULL;
}

/* A password let go of, overwritten first */
LOCAL void lg_drop( UB **p )
{
	if ( *p != NULL ) {
		knl_memset(*p, 0, knl_strlen((CONST char *)*p));
		Kfree(*p);
		*p = NULL;
	}
}

LOCAL void lg_say( LGSCR *g, CONST char *s )
{
	(void)wm_panel_set_text(g->pid, g->first ? FU_SAY : LG_SAY, (CONST UB *)( ( s != NULL ) ? s : " " ));
	wm_panel_draw(g->pid);
	wm_update();
}

/* The keys given to the box at place at among the parts (-1: left where they are) */
LOCAL void lg_keys_to( LGSCR *g, INT at )
{
	if ( at >= 0 ) {
		(void)knl_pn_set_flags(g->pid, at, knl_pn_flags(g->pid, at) | OB_WP_FOCUS);
	}
}

/* The session of user that is there and not ending, 0 none */
LOCAL ID lg_ses_of( CONST TS_UUID *user, ID *p_other )
{
	ID		*ids = NULL, sid = 0;
	INT		n, i;
	T_SESINFO	si;

	*p_other = 0;
	n = knl_ses_list(NULL, 0);
	if ( n <= 0 ) return 0;
	ids = (ID *)Kmalloc(sizeof(ID) * (SZ)n);
	if ( ids == NULL ) return 0;
	n = knl_ses_list(ids, n);
	for ( i = 0; i < n; i++ ) {
		if ( ids[i] == OB_SES_SYSTEM || knl_ses_info(ids[i], &si) < E_OK ) continue;
		if ( si.state != OB_SES_ENDING ) {
			if ( user != NULL && ts_uuid_cmp(&si.user, user) == 0 ) {
				sid = ids[i];
			} else if ( *p_other == 0 ) {
				*p_other = ids[i];
			}
		}
		if ( si.name != NULL ) Kfree(si.name);
	}
	Kfree(ids);
	return sid;
}

/* ---------------------------------------------------------------- the clock */

LOCAL void lg_clock( LGSCR *g )
{
	TS_TIME	t = 0;
	TS_TM	tm;
	char	host[64], line[160];

	if ( g->first || dt_gettime(&t) < E_OK || t == g->shown || dt_localtime(&t, &tm) < E_OK ) {
		return;
	}
	if ( g->shown != 0 && t / 60 == g->shown / 60 ) {
		g->shown = t;
		return;
	}
	g->shown = t;
	host[0] = 0;
	if ( so_gethostname(host, sizeof(host)) < E_OK ) host[0] = 0;
	host[sizeof(host) - 1] = 0;
	/* the time and the machine; never a notice, nor how many there are (U-13) */
	tm_sprintf((UB *)line, (UB *)"%d年%d月%d日 %d:%02d　%s", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		   tm.tm_hour, tm.tm_min, host);
	(void)wm_panel_set_text(g->pid, LG_CLOCK, (CONST UB *)line);
	wm_panel_draw(g->pid);
	wm_update();
}

/* ---------------------------------------------------------------- the screen keyboard */

/*
 * The screen keyboard for these screens: started by the desktop as the
 * system, in the system's session (no TS_PRC_USER), the gate letting
 * its windows through and its keys only (wm_login_gate's helper)
 */
/*
 * The screen keyboard that did not start told over these screens: with
 * no keyboard plugged in (a machine worked by touch alone) nobody can
 * type a password, so the person is told to plug one in
 */
LOCAL void lg_skb_failed( LGSCR *g )
{
	T_HIDSTAT	st;

	if ( ts_hid_stat(&st) >= E_OK && st.keyboards == 0 ) {
		dt_tell(&g->host, "ソフトウェアキーボードを起動できないため、ログインできません。",
			"キーボードをつないでから、パスワードを入力してください。");
	} else {
		dt_tell(&g->host, "ソフトウェアキーボードを起動できませんでした。",
			"つないであるキーボードで入力してください。");
	}
}

LOCAL void lg_skb_start( LGSCR *g )
{
	TS_UUID		prog;
	T_CPRC		cprc;
	T_PRCINFO	pi;
	ID		vol, pid;

	if ( lg_skb > 0 && knl_prc_info(lg_skb, &pi) >= E_OK && !pi.done ) {
		return;				/* up already */
	}
	if ( ts_str_to_uuid(SYSDEF_PROG_SOFTKB, &prog) < E_OK || ( vol = knl_obfile_vol_of(&prog) ) <= 0 ) {
		DLOG(APP, (UB *)"login: no screen keyboard\n");
		lg_skb_failed(g);
		return;
	}
	knl_memset(&cprc, 0, sizeof(cprc));
	pid = ts_cre_prc_obj(vol, &prog, &cprc);
	if ( pid <= 0 ) {
		DLOG(APP, (UB *)"login: the screen keyboard not started (%d)\n", (INT)pid);
		lg_skb_failed(g);
		return;
	}
	lg_skb = pid;
	wm_login_gate(TRUE, pid);
	DLOG(APP, (UB *)"login: the screen keyboard started, pid %d, as the system\n", (INT)pid);
}

LOCAL void lg_skb_end( void )
{
	T_PRCINFO	pi;

	if ( lg_skb > 0 && knl_prc_info(lg_skb, &pi) >= E_OK && !pi.done ) {
		(void)ts_ter_prc(lg_skb, TS_ABORT_TERM);
		DLOG(APP, (UB *)"login: the screen keyboard ended with the screen\n");
	}
	lg_skb = 0;
}

/* The second button pressed on the screen: its menu, the screen keyboard alone */
LOCAL void lg_menu( LGSCR *g, CONST T_WMEV *ev )
{
	TS_UUID	def;
	T_MNSEL	sel;
	ID	mid;
	INT	mpid, cmd = 0;

	if ( ts_str_to_uuid(SYSDEF_MENU_LOGIN, &def) < E_OK || mn_cre_men(&def, &mid) < E_OK ) {
		return;
	}
	mpid = mn_opn_men(mid, g->wid, ev->x, ev->y);
	if ( mpid >= 0 ) {
		DLOG(APP, (UB *)"desktop: menu login\n");		/* for the tests, as menu_at says it */
		cmd = dt_run_menu(&g->host, mpid, ev->when);
	}
	if ( mn_get_sel(mid, cmd, &sel) >= E_OK ) {
		DLOG(APP, (UB *)"desktop: chosen %s\n", sel.code);
		if ( mn_is(&sel, "login.softkb") ) {
			lg_skb_start(g);
		}
	}
	(void)mn_del_men(mid);
	wm_focus(g->wid);
	wm_update();
}

/* ---------------------------------------------------------------- the power */

EXPORT UB *dt_ses_others_names( ID asker, INT *p_n )
{
	ID		*ids = NULL;
	INT		n, i;
	T_SESINFO	si;
	UB		*line = NULL, *next;

	*p_n = 0;
	n = knl_ses_list(NULL, 0);
	if ( n <= 0 || ( ids = (ID *)Kmalloc(sizeof(ID) * (SZ)n) ) == NULL ) {
		return NULL;
	}
	n = knl_ses_list(ids, n);
	for ( i = 0; i < n; i++ ) {
		if ( ids[i] == OB_SES_SYSTEM || ids[i] == asker || knl_ses_info(ids[i], &si) < E_OK ) {
			continue;
		}
		if ( si.state != OB_SES_ENDING ) {
			CONST char	*name = ( si.name != NULL && si.name[0] != 0 ) ? (CONST char *)si.name : "名前のない利用者";

			(*p_n)++;
			next = ( line == NULL ) ? dt_cat(name, "さん", NULL)
						: dt_cat((CONST char *)line, "、", name, "さん", NULL);
			if ( line != NULL ) Kfree(line);
			line = next;
		}
		if ( si.name != NULL ) Kfree(si.name);
	}
	Kfree(ids);
	return line;
}

/*
 * As logind asks polkit for power-off-multiple-sessions: with nobody
 * else logged in the machine goes off as it is asked; with others, the
 * person is told whose sessions there are and that what they have not
 * saved is lost, and an administrator's password is asked for (the
 * person's own when they are of the administrators' group, else the name
 * and password of one who is). The power button of the machine comes
 * here as the person chooses OS終了 in what it asks.
 */
EXPORT BOOL dt_power_others_ok( DTWIN *host, ID asker, BOOL restart )
{
	CONST char	*what = restart ? "再起動" : "シャットダウン";
	UB		*names, *l1;
	INT		n;
	BOOL		yes;
	ER		er;

	names = dt_ses_others_names(asker, &n);
	if ( n == 0 ) {
		return TRUE;
	}
	if ( names == NULL || host == NULL ) {
		DLOG(APP, (UB *)"shutdown: %d others logged in, and no %s to ask with: not done\n",
			  n, ( names == NULL ) ? "memory" : "window");
		if ( names != NULL ) Kfree(names);
		return FALSE;
	}
	l1 = dt_cat("ほかに", (CONST char *)names, "がログインしています。", NULL);
	Kfree(names);
	DLOG(APP, (UB *)"shutdown: %d others logged in: asked\n", n);
	yes = dt_confirm(host, ( l1 != NULL ) ? (CONST char *)l1 : "ほかの利用者がログインしています。",
			 "保存していないデータは失われます。", "取消", what);
	if ( l1 != NULL ) Kfree(l1);
	if ( !yes ) {
		DLOG(APP, (UB *)"shutdown: the person did not go on with others logged in\n");
		return FALSE;
	}
	er = dt_admin_over(host, what, (CONST UB *)"ほかの利用者のセッションも終わります");
	DLOG(APP, (UB *)"shutdown: the administrator's password for the others' sessions: %s\n",
		  ( er >= E_OK ) ? "given" : "not given");
	return (BOOL)( er >= E_OK );
}

LOCAL void lg_power( LGSCR *g )
{
	TS_UUID		box;
	T_WMPANEL	*def;
	T_WMEV		ev;
	UINT		ans = WM_ANS_NONE;
	INT		pid, i, num;

	if ( ts_str_to_uuid(SYSDEF_BOX_LOGIN, &box) < E_OK || ( def = wm_panel_new(0) ) == NULL ) {
		return;
	}
	if ( knl_pn_load(&box, PW_PANEL, def, NULL, 0) < E_OK ) {
		wm_panel_free(def);
		return;
	}
	for ( num = PW_DOWN; num <= PW_SLEEP; num++ ) {
		if ( ( i = lg_part(def, num) ) >= 0 ) def->part[i].answer = WM_ANS_ACT + (UINT)( num - PW_DOWN );
	}
	if ( knl_pm_sleep == NULL && ( i = lg_part(def, PW_SLEEP) ) >= 0 ) {
		def->part[i].type |= P_DISABLE;
	}
	pid = wm_panel_open_centre(g->wid, def);
	wm_panel_free(def);
	if ( pid < 0 ) {
		return;
	}
	wm_panel_draw(pid);
	wm_update();
	while ( ans == WM_ANS_NONE && !dt_ending() ) {
		knl_wdog_alive();
		dt_requests_short();
		if ( wm_read_event(&ev, LG_TICK_MS) < E_OK ) {
			continue;
		}
		if ( ev.type == HID_EV_KEY_DOWN || ev.type == HID_EV_KEY_UP ) {
			ev.wid = g->wid;
		}
		if ( wm_panel_event(pid, &ev, &ans) < E_OK ) {
			ans = WM_ANS_CANCEL;
		}
		wm_update();
	}
	wm_panel_close(pid);
	wm_update();
	if ( ( ans == WM_ANS_ACT + 0 || ans == WM_ANS_ACT + 1 )
	  && !dt_power_others_ok(&g->host, OB_SES_SYSTEM, (BOOL)( ans == WM_ANS_ACT + 1 )) ) {
		wm_update();			/* the persons logged in stay: the screen of the login goes on */
	} else if ( ans == WM_ANS_ACT + 0 || ans == WM_ANS_ACT + 1 ) {
		/* the sessions left are ended as the machine goes off (programs_end) */
		DLOG(APP, (UB *)"login: the machine %s from the screen of the login\n",
			  ( ans == WM_ANS_ACT ) ? "turned off" : "started again");
		(void)dt_power_ask(( ans == WM_ANS_ACT ) ? 0 : 1);
	} else if ( ans == WM_ANS_ACT + 2 && knl_pm_sleep != NULL ) {
		(void)knl_pm_sleep("the screen of the login");
	}
}

/* ---------------------------------------------------------------- logging in */

/* The list's names, and その他の利用者 last */
LOCAL void lg_list( LGSCR *g, INT li )
{
	SZ	total = 64, at = 0, k;
	UB	*b, *nm;
	INT	i;
	ID	other;

	for ( i = 0; i < g->nuser; i++ ) {
		nm = lg_name_of(&g->users[i]);
		total += ( ( nm != NULL ) ? knl_strlen((CONST char *)nm) : 0 ) + 32;
		if ( nm != NULL ) Kfree(nm);
	}
	b = (UB *)Kmalloc(total);
	if ( b == NULL ) {
		return;
	}
	for ( i = 0; i < g->nuser; i++ ) {
		CONST char	*state = "";
		ID		sid = lg_ses_of(&g->users[i], &other);

		if ( sid > 0 ) {
			state = ( sid == g->locked || knl_ses_front() != sid ) ? "　ロック中" : "　ログイン中";
		}
		nm = lg_name_of(&g->users[i]);
		for ( k = 0; nm != NULL && nm[k] != 0 && at < total - 40; k++ ) b[at++] = nm[k];
		for ( k = 0; state[k] != 0 && at < total - 2; k++ ) b[at++] = (UB)state[k];
		b[at++] = 0;
		if ( nm != NULL ) Kfree(nm);
	}
	for ( k = 0; "その他の利用者"[k] != 0; k++ ) b[at++] = (UB)"その他の利用者"[k];
	b[at++] = 0;
	(void)knl_pn_set_names(g->pid, li, b, (INT)at);
	Kfree(b);
}

/*
 * The name box worked only with その他の利用者 chosen, and given the keys
 * then, the name being typed first; with a person chosen the password box
 * has them
 */
LOCAL void lg_chosen( LGSCR *g )
{
	INT	v = 0;
	UINT	f;
	BOOL	other;

	(void)wm_panel_get(g->pid, LG_LIST, &v);
	if ( v == g->chosen ) {
		return;
	}
	g->chosen = v;
	other = (BOOL)( v == g->nuser + 1 );
	if ( g->name_at >= 0 ) {
		f = knl_pn_flags(g->pid, g->name_at);
		f = other ? ( ( f & ~(UINT)OB_WP_OFF ) | OB_WP_FOCUS ) : ( ( f | OB_WP_OFF ) & ~(UINT)OB_WP_FOCUS );
		(void)knl_pn_set_flags(g->pid, g->name_at, f);
	}
	if ( !other || g->name_at < 0 ) {
		lg_keys_to(g, g->pw_at);
	}
	(void)wm_panel_set_text(g->pid, LG_PW, (CONST UB *)"");
	wm_panel_draw(g->pid);
	wm_update();
}

/*
 * user logged in with crd: their session made (or the one they have) and
 * made the active one, their own objects ready. 0 when done (*p_sid the
 * session), else what was told.
 */
LOCAL BOOL lg_enter( LGSCR *g, CONST TS_UUID *user, CONST T_OBCRD *crd, ID *p_sid )
{
	ID	sid;
	ER	er;
	UB	*nm;

	/* the session the person has, taken up again, or one made beside those of the others (8.7.8) */
	sid = knl_ses_create(crd);
	if ( sid == E_NOMEM ) {
		lg_say(g, "メモリが足りないので、新しくログインできません。ほかの利用者にログアウトしてもらってください。");
		return FALSE;
	}
	if ( sid < E_OK ) {
		lg_say(g, "ログインできませんでした。");
		DLOG(APP, (UB *)"login: no session (%d)\n", (INT)sid);
		return FALSE;
	}
	er = knl_usres_ready(user, NULL);
	if ( er < E_OK ) {
		DLOG(APP, (UB *)"login: the person's own object not ready (%d)\n", (INT)er);
	}
	er = knl_ses_switch(sid);
	if ( er < E_OK ) {
		lg_say(g, "ログインできませんでした。");
		DLOG(APP, (UB *)"login: not switched to session %d (%d)\n", (INT)sid, (INT)er);
		return FALSE;
	}
	nm = lg_name_of(user);
	DLOG(APP, (UB *)"TessronOS desktop: logged in: session %d, %s\n", (INT)sid,
		  ( nm != NULL ) ? (CONST char *)nm : "");
	if ( nm != NULL ) Kfree(nm);
	*p_sid = sid;
	return TRUE;
}

/* 〈ログイン〉: the person chosen, or named, and the password typed */
LOCAL BOOL lg_try( LGSCR *g, ID *p_sid )
{
	TS_UUID	user;
	T_OBCRD	*crd;
	UB	*pw, *nm, *un;
	INT	i;
	BOOL	found = FALSE, done = FALSE;
	ER	er;

	lg_chosen(g);
	if ( g->chosen >= 1 && g->chosen <= g->nuser ) {
		user = g->users[g->chosen - 1];
		found = TRUE;
	} else if ( g->chosen == g->nuser + 1 ) {
		nm = lg_text(g->pid, LG_NAME);
		for ( i = 0; nm != NULL && nm[0] != 0 && i < g->nuser && !found; i++ ) {
			un = lg_name_of(&g->users[i]);
			if ( lg_same(nm, un) ) {
				user = g->users[i];
				found = TRUE;
			}
			if ( un != NULL ) Kfree(un);
		}
		if ( nm != NULL ) Kfree(nm);
	} else {
		lg_say(g, "利用者を選んでください。");
		return FALSE;
	}
	pw = lg_text(g->pid, LG_PW);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	er = ( !found ) ? E_OACV : ( pw == NULL || crd == NULL ) ? E_NOMEM : knl_ob_login_check(&user, pw, crd);
	lg_drop(&pw);
	(void)wm_panel_set_text(g->pid, LG_PW, (CONST UB *)"");
	if ( er >= E_OK ) {
		done = lg_enter(g, &user, crd, p_sid);
	} else if ( er == E_NOMEM ) {
		lg_say(g, "メモリが足りないため、ログインできませんでした。");
	} else {
		/* told on the console and in KERNEL.TXT, the password never (U-5: asked again at once) */
		DLOG(APP, (UB *)"login: a wrong password, or no such person\n");
		lg_say(g, "パスワードが違います");
	}
	if ( !done ) {
		lg_keys_to(g, g->pw_at);	/* typed again at once, on the keyboard or the screen keyboard */
	}
	if ( crd != NULL ) {
		knl_memset(crd, 0, sizeof(*crd));
		Kfree(crd);
	}
	return done;
}

/*
 * Whether name may be a new person's: not empty, none of the system's
 * accounts, nobody's yet (knl_usres_users). What is wrong with it, said
 * as the panel says it; NULL when it may be. The first user's screen and
 * システム環境設定's 〈ユーザ管理〉 (dt_account_req) both ask it.
 */
EXPORT CONST char *dt_user_name_bad( CONST UB *name )
{
	TS_UUID	*users = NULL;
	INT	i, n;
	UB	*un;
	BOOL	taken = FALSE;

	if ( name == NULL || name[0] == 0 ) {
		return "名前を入力してください。";
	}
	if ( lg_same(name, (CONST UB *)"システム") || lg_same(name, (CONST UB *)"管理者")
	  || lg_same(name, (CONST UB *)"利用者") ) {
		return "この名前は使えません。";
	}
	n = knl_usres_users(&users);
	for ( i = 0; i < n && !taken; i++ ) {
		un = lg_name_of(&users[i]);
		taken = lg_same(name, un);
		if ( un != NULL ) Kfree(un);
	}
	if ( users != NULL ) Kfree(users);
	return taken ? "この名前はもう使われています。" : NULL;
}

/* 〈作成〉: the first user made, what was 利用者's given to them, and logged in */
LOCAL BOOL lg_make( LGSCR *g, ID *p_sid )
{
	UB		*name = lg_text(g->pid, FU_NAME), *a = lg_text(g->pid, FU_PW), *b = lg_text(g->pid, FU_PW2);
	UB		*o = g->old ? lg_text(g->pid, FU_OLD) : NULL, *pw;
	CONST char	*bad;
	TS_UUID		user;
	T_OBCRD		*crd = NULL;
	BOOL		done = FALSE;
	INT		fix = g->pw_at;	/* the box given the keys when it is not made */
	ER		er;

	bad = dt_user_name_bad(name);
	if ( bad != NULL ) {
		fix = g->name_at;
	}
	if ( bad == NULL && g->old ) {
		er = ( o != NULL ) ? knl_ob_admin_old(o) : E_OACV;
		if ( er == E_NOMEM ) {
			DLOG(APP, (UB *)"login: no memory to check the administrator's password of before\n");
			bad = "メモリが足りないため、管理者のパスワードを確認できませんでした。";
		} else if ( er < E_OK ) {
			DLOG(APP, (UB *)"login: the administrator's password of before typed wrong\n");
			bad = "管理者のパスワードが違います。";
			fix = g->old_at;
		}
	}
	/* on an update, both left empty: the administrator's password of before is theirs */
	pw = ( g->old && ( a == NULL || a[0] == 0 ) && ( b == NULL || b[0] == 0 ) ) ? o : a;
	if ( bad == NULL && ( pw == NULL || pw[0] == 0 ) ) {
		bad = "パスワードを入力してください。";
	}
	if ( bad == NULL && pw == a && !lg_same(a, b) ) {
		bad = "二つのパスワードが一致しません。";
	}
	if ( bad == NULL ) {
		/* the first user only: none made since the screen came up */
		TS_UUID	*had = NULL;
		INT	n = knl_usres_users(&had);

		if ( had != NULL ) Kfree(had);
		if ( n != 0 ) {
			DLOG(APP, (UB *)"login: a user is there already (%d): the first user not made\n", n);
			bad = "利用者はすでに作成されています。";
		}
	}
	if ( bad != NULL ) {
		lg_say(g, bad);
		goto out;
	}
	lg_say(g, "作成しています…");
	er = knl_ob_user_make(name, pw, TRUE, &user);
	if ( er < E_OK ) {
		DLOG(APP, (UB *)"login: the first user not made (%d)\n", (INT)er);
		lg_say(g, ( er == E_NOMEM ) ? "メモリが足りないため、利用者を作成できませんでした。"
					    : "利用者を作成できませんでした。");
		goto out;
	}
	er = knl_usres_adopt(&user);
	DLOG(APP, (UB *)"login: what was 利用者's taken over (%d)\n", (INT)er);
	if ( knl_wifi_adopt != NULL ) knl_wifi_adopt(&user);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	er = ( crd != NULL ) ? knl_ob_login_check(&user, pw, crd) : E_NOMEM;
	if ( er < E_OK ) {
		DLOG(APP, (UB *)"login: the first user cannot log in (%d)\n", (INT)er);
		lg_say(g, ( er == E_NOMEM ) ? "メモリが足りないため、作成した利用者でログインできませんでした。"
					    : "作成した利用者でログインできませんでした。");
		goto out;
	}
	DLOG(APP, (UB *)"TessronOS desktop: the first user made\n");
	done = lg_enter(g, &user, crd, p_sid);
    out:
	lg_drop(&a);
	lg_drop(&b);
	lg_drop(&o);
	if ( name != NULL ) Kfree(name);
	if ( crd != NULL ) {
		knl_memset(crd, 0, sizeof(*crd));
		Kfree(crd);
	}
	(void)wm_panel_set_text(g->pid, FU_PW, (CONST UB *)"");
	(void)wm_panel_set_text(g->pid, FU_PW2, (CONST UB *)"");
	if ( g->old ) (void)wm_panel_set_text(g->pid, FU_OLD, (CONST UB *)"");
	if ( !done ) {
		lg_keys_to(g, fix);
	}
	wm_panel_draw(g->pid);
	wm_update();
	return done;
}

/* The steps' login (UITEST): the boxes filled as a person types them, and 〈ログイン〉 or 〈作成〉 pressed */
LOCAL BOOL lg_test_take( LGSCR *g, ID *p_sid )
{
	INT	i;
	BOOL	done;

	if ( !lg_test_go ) {
		return FALSE;
	}
	lg_test_go = FALSE;
	if ( g->first ) {
		(void)wm_panel_set_text(g->pid, FU_NAME, lg_test_name);
		(void)wm_panel_set_text(g->pid, FU_PW, lg_test_pw);
		(void)wm_panel_set_text(g->pid, FU_PW2, lg_test_pw);
		if ( g->old ) (void)wm_panel_set_text(g->pid, FU_OLD, lg_test_pw);
		done = lg_make(g, p_sid);
	} else {
		UB	*un;
		INT	at = g->nuser + 1;

		for ( i = 0; i < g->nuser; i++ ) {
			un = lg_name_of(&g->users[i]);
			if ( lg_same(un, lg_test_name) ) at = i + 1;
			if ( un != NULL ) Kfree(un);
		}
		(void)wm_panel_set(g->pid, LG_LIST, at);
		lg_chosen(g);
		if ( at == g->nuser + 1 ) (void)wm_panel_set_text(g->pid, LG_NAME, lg_test_name);
		(void)wm_panel_set_text(g->pid, LG_PW, lg_test_pw);
		done = lg_try(g, p_sid);
	}
	lg_drop(&lg_test_pw);
	if ( lg_test_name != NULL ) Kfree(lg_test_name);
	lg_test_name = NULL;
	return done;
}

/* A copy of s in memory of its own (Kfree it); NULL no memory */
LOCAL UB *lg_dup( CONST UB *s )
{
	SZ	n = ( s != NULL ) ? (SZ)knl_strlen((CONST char *)s) : 0;
	UB	*d = (UB *)Kmalloc(n + 1);

	if ( d != NULL ) {
		if ( n > 0 ) knl_memcpy(d, s, n);
		d[n] = 0;
	}
	return d;
}

EXPORT ER dt_login_test( CONST UB *name, CONST UB *pw )
{
	if ( !lg_up ) {
		return E_OBJ;
	}
	if ( lg_test_name != NULL ) Kfree(lg_test_name);
	lg_drop(&lg_test_pw);
	lg_test_name = lg_dup(name);
	lg_test_pw = lg_dup(pw);
	if ( lg_test_name == NULL || lg_test_pw == NULL ) {
		return E_NOMEM;
	}
	lg_test_go = TRUE;
	return E_OK;
}

/*
 * The panel worked until a person's session is the active one (its
 * number), or the session of the desktop ends (0). Like dt_pn_run, but
 * the second button gives the screen's own menu, the panel's buttons do
 * not put it away, and the steps of the tests are taken here as in the
 * desktop's loop.
 */
LOCAL ID dt_login_run( LGSCR *g )
{
	T_WMEV	ev;
	UINT	ans, taken;
	ID	sid = 0;

	taken = wm_input_grab(WM_GRAB_SEE | WM_GRAB_KEYS);
	DLOG(APP, (UB *)"TessronOS desktop: login screen up (%s)\n", g->first ? "first" : g->locked ? "lock" : "login");
	while ( sid == 0 && !dt_ending() ) {
		knl_wdog_alive();
		dt_requests_short();	/* what programs ask that needs no answer of the person's */
		dt_uitest_poll();	/* nothing unless built with UITEST=1 */
		lg_clock(g);
		if ( lg_test_take(g, &sid) ) {
			break;
		}
		if ( dt_power_button_take() ) {
			/* the power button: ロック and ログアウト mean nothing here, the machine's going off is asked */
			DLOG(APP, (UB *)"login: the power button: the going off asked\n");
			lg_power(g);
			(void)dt_power_button_take();	/* pressed again while it was asked */
			wm_update();
			continue;
		}
		if ( wm_read_event(&ev, LG_TICK_MS) < E_OK ) {
			if ( wm_input_idle() ) {
				dt_uitest_idle();	/* no input left: what the steps put in has been taken */
			}
			continue;
		}
		if ( ev.type == HID_EV_BTN_DOWN && ev.code == 1 && ev.wid == g->wid ) {
			lg_menu(g, &ev);
			continue;
		}
		if ( ( ev.type == HID_EV_KEY_DOWN || ev.type == HID_EV_KEY_UP ) && ev.wid != g->wid ) {
			continue;		/* only what is typed to the screen */
		}
		if ( ev.type == HID_EV_KEY_DOWN && ev.code == KEY_ENTER ) {
			ans = LG_ANS_GO;
		} else {
			ans = WM_ANS_NONE;
			if ( wm_panel_event(g->pid, &ev, &ans) < E_OK ) {
				ans = WM_ANS_NONE;
			}
		}
		if ( !g->first ) {
			lg_chosen(g);
		}
		if ( ans == LG_ANS_GO ) {
			if ( g->first ? lg_make(g, &sid) : lg_try(g, &sid) ) {
				break;
			}
		} else if ( ans == LG_ANS_POWER ) {
			lg_power(g);
		}
		wm_update();
	}
	(void)wm_input_grab(taken);
	return sid;
}

/* The window over the middle of the main screen, as large as the panel it holds */
LOCAL INT lg_window( CONST T_WMPANEL *def, CONST char *title )
{
	T_DPRECT	o, on;
	T_WMWIN		w;
	INT		wid, pw = def->r.right - def->r.left, ph = def->r.bottom - def->r.top, fw, fh;
	UINT		sw = 0, sh = 0;

	(void)dt_screen_size(&sw, &sh);
	wm_screen_at(0, 0, &on);			/* the main screen: the view's corner is on it */
	if ( on.right <= on.left ) {
		on.left = on.top = 0;
		on.right = (INT)sw;
		on.bottom = (INT)sh;
	}
	o.left = on.left;
	o.top = on.top;
	o.right = o.left + pw + 32;
	o.bottom = o.top + ph + 64;
	wid = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE | WM_ATTR_LOGIN, title);
	if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) {
		return ( wid > 0 ) ? ( wm_close(wid), E_SYS ) : wid;
	}
	/* the frame as the look has it: the work area made the panel's size */
	fw = ( w.outer.right - w.outer.left ) - ( w.work.right - w.work.left );
	fh = ( w.outer.bottom - w.outer.top ) - ( w.work.bottom - w.work.top );
	o.left = on.left + ( ( on.right - on.left ) - ( pw + fw ) ) / 2;
	o.top = on.top + ( ( on.bottom - on.top ) - ( ph + fh ) ) / 2;
	if ( o.left < on.left ) o.left = on.left;
	if ( o.top < on.top ) o.top = on.top;
	o.right = o.left + pw + fw;
	o.bottom = o.top + ph + fh;
	(void)wm_place(wid, &o);
	return wid;
}

/*
 * The screen of the login (locked 0), or of the lock of session locked,
 * or with no person's account that of the first user, put up until a
 * person's session is the active one: its number, or 0 when the
 * desktop's session ended meanwhile (the power, 強制終了). The gate of
 * the window layer is on while it is up.
 */
EXPORT ID dt_login( ID locked )
{
	LGSCR		g;
	TS_UUID		box;
	T_WMPANEL	*def = NULL;
	INT		i;
	ID		sid = 0;

	knl_memset(&g, 0, sizeof(g));
	g.locked = locked;
	wm_login_gate(TRUE, 0);
	lg_up = TRUE;
	for ( ;; ) {
		if ( g.users != NULL ) Kfree(g.users);
		g.users = NULL;
		g.nuser = knl_usres_users(&g.users);
		/* the list not read is no machine without users: the login's screen, with 「その他の利用者」 */
		g.first = (BOOL)( g.nuser == 0 );
		if ( g.nuser < 0 ) g.nuser = 0;
		g.old = (BOOL)( g.first && knl_ob_admin_old(NULL) >= E_OK );
		def = wm_panel_new(0);
		if ( def == NULL || ts_str_to_uuid(SYSDEF_BOX_LOGIN, &box) < E_OK
		  || knl_pn_load(&box, g.first ? FU_PANEL : LG_PANEL, def, NULL, 0) < E_OK ) {
			DLOG(APP, (UB *)"login: the data box of the login cannot be read\n");
			if ( def != NULL ) wm_panel_free(def);
			def = NULL;
			tk_dly_tsk(1000);
			if ( dt_ending() ) break;
			continue;
		}
		if ( ( i = lg_part(def, g.first ? FU_POWER : LG_POWER) ) >= 0 ) def->part[i].answer = LG_ANS_POWER;
		if ( ( i = lg_part(def, g.first ? FU_OK : LG_OK) ) >= 0 ) def->part[i].answer = LG_ANS_GO;
		g.list_at = g.first ? -1 : lg_part(def, LG_LIST);
		g.name_at = lg_part(def, g.first ? FU_NAME : LG_NAME);
		g.pw_at = lg_part(def, g.first ? FU_PW : LG_PW);
		g.old_at = g.first ? lg_part(def, FU_OLD) : -1;
		if ( !g.first && g.name_at >= 0 ) def->part[g.name_at].type |= P_DISABLE;
		/* the window frames it: the panel is its ground alone, without a frame of its own inside the window's */
		def->kind = WM_PNL_BARE;
		def->r.right -= def->r.left;
		def->r.bottom -= def->r.top;
		def->r.left = def->r.top = 0;
		g.wid = lg_window(def, g.first ? "最初の利用者の作成" : locked ? "ロック中" : "ログイン");
		g.pid = ( g.wid > 0 ) ? wm_panel_open(g.wid, def) : -1;
		wm_panel_free(def);
		def = NULL;
		if ( g.pid < 0 ) {
			DLOG(APP, (UB *)"login: the screen cannot be put up (%d, %d)\n", (INT)g.wid, (INT)g.pid);
			if ( g.wid > 0 ) wm_close(g.wid);
			tk_dly_tsk(1000);
			if ( dt_ending() ) break;
			continue;
		}
		g.host.used = TRUE;
		g.host.wid = g.wid;
		if ( g.first ) {
			if ( !g.old ) {
				(void)wm_panel_show(g.pid, FU_OLD, FALSE);
				(void)wm_panel_show(g.pid, FU_OLDL, FALSE);
			} else {
				(void)wm_panel_set_text(g.pid, FU_SAY2, (CONST UB *)"パスワードを空にすると、管理者のパスワードと同じになります。");
			}
		} else {
			INT	at = 0;

			for ( i = 0; i < g.nuser && at == 0; i++ ) {
				ID	other;

				if ( locked > 0 && lg_ses_of(&g.users[i], &other) == locked ) at = i + 1;
			}
			if ( g.list_at >= 0 ) lg_list(&g, g.list_at);
			(void)wm_panel_set(g.pid, LG_LIST, ( at > 0 ) ? at : ( g.nuser == 1 ) ? 1 : 0);
			g.chosen = -1;
			lg_chosen(&g);
		}
		wm_raise(g.wid);
		wm_focus(g.wid);
		wm_panel_draw(g.pid);
		(void)wm_composite();
		sid = dt_login_run(&g);
		wm_panel_close(g.pid);
		wm_close(g.wid);
		g.wid = 0;
		g.pid = -1;
		break;
	}
	if ( g.users != NULL ) Kfree(g.users);
	lg_skb_end();
	lg_up = FALSE;
	if ( sid > 0 ) {
		wm_login_gate(FALSE, 0);
	}
	(void)wm_composite();
	return sid;
}
