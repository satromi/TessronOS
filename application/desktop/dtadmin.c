/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtadmin.c
 *	The administrator's rights asked for (DT_RQ_ADMIN of ts/dtreq.h,
 *	docs/design/08-object.md 8.7)
 *
 *	A program the desktop started acts for the person at the machine,
 *	not as an administrator. When it is to do what only an
 *	administrator may -- set the clock, change the network's settings,
 *	open a disk -- it asks the desktop, and the desktop asks the person
 *	in a panel of its own for the password: their own when they are of
 *	the administrators' group, else the name and the password of a
 *	person who is. The program never sees what is typed. Typed right, the program acts as an
 *	administrator for that operation (knl_ob_adm_give), until it gives
 *	the rights back or OB_ADM_MS has gone by.
 *
 *	A machine whose administrator has no password yet asks for one to
 *	be chosen, typed twice; it is the administrator's from then on, and
 *	the program is given the rights as though it had been typed. Only
 *	the first password is set so: a later one is changed by one who
 *	knows the old.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/part.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/proc.h>
#include <ts/dtreq.h>
#include <ts/sysdef.h>
#include "obj/ob_ext.h"
#include "desktop.h"
#include <ts/dlog.h>

#define AD_TRIES	3		/* a wrong password typed this many times: refused */
#define AD_W		520

/*
 * Whether prog is one of the system's programs: on this machine's system
 * volume, owned by the system (an object of a medium put in is nobody's
 * whatever it says, obfile.c) and linked from プログラム箱. The name of
 * the program and what it says it is about are its own to choose; the
 * person is told which of the two it is, so that a program that names
 * itself after one of the system's is not taken for it.
 */
LOCAL BOOL prog_system( CONST TS_UUID *prog )
{
	TS_UUID	box, *lk = NULL;
	T_OBPRT	*prt;
	INT	cnt = 0, got = 0, i;
	BOOL	own, linked = FALSE;

	if ( !knl_obfile_on_sys(prog) ) {
		return FALSE;
	}
	prt = knl_ob_prt_get(prog);
	own = (BOOL)( prt != NULL && ts_uuid_cmp(&prt->owner, &ob_user_system) == 0 );
	if ( prt != NULL ) Kfree(prt);
	if ( !own || ob_fnd_sys(SYSROLE_PROGS, SYSDEF_PROG_BOX, &box) < E_OK
	  || !knl_obfile_on_sys(&box) || ob_lst_lnk(&box, NULL, NULL, 0, &cnt) < E_OK || cnt <= 0 ) {
		return FALSE;
	}
	lk = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)cnt);
	if ( lk == NULL ) {
		return FALSE;
	}
	if ( ob_lst_lnk(&box, NULL, lk, cnt, &got) >= E_OK ) {
		for ( i = 0; i < got && i < cnt && !linked; i++ ) {
			linked = (BOOL)( ts_uuid_cmp(&lk[i], prog) == 0 );
		}
	}
	Kfree(lk);
	return linked;
}

/* The line under "「name」が…": whether the program is the system's */
LOCAL CONST char *whose_prog( ID pid )
{
	TS_UUID	prog;

	if ( knl_prc_uuid(pid, NULL, &prog) >= E_OK && prog_system(&prog) ) {
		return "システムのプログラムです(プログラム箱にあり、所有者がシステム)";
	}
	return "システムのプログラムではありません。名前と説明はプログラムが示したものです";
}

/*
 * "「name」が…" for the asking process, the name of the program it runs
 * whole, in memory of its own (Kfree it); NULL without memory
 */
LOCAL UB *who_asks( ID pid )
{
	CONST char	*head = "「", *tail = "」が管理者の権限を求めています";
	TS_UUID		prog;
	UB		*name = NULL, *out;
	SZ		nl = 0;

	if ( knl_prc_uuid(pid, NULL, &prog) >= E_OK ) {
		name = om_store_name_dup(&prog, &nl);
	}
	if ( name != NULL && nl == 0 ) {
		Kfree(name);
		name = NULL;
	}
	out = (UB *)Kmalloc((size_t)( knl_strlen(head) + ( ( name != NULL ) ? nl : 32 )
				       + knl_strlen(tail) + 1 ));
	if ( out != NULL ) {
		knl_strcpy((char *)out, head);
		knl_strcat((char *)out, ( name != NULL ) ? (CONST char *)name : "プログラム");
		knl_strcat((char *)out, tail);
	}
	if ( name != NULL ) {
		Kfree(name);
	}
	return out;
}

LOCAL INT	admin_panels = 0;		/* how many have been shown, for the tests */

EXPORT INT dt_admin_panels( void )
{
	return admin_panels;
}

LOCAL void wipe( UB *s, INT n )
{
	volatile UB	*v = s;
	INT		i;

	for ( i = 0; i < n; i++ ) v[i] = 0;
}

/* A password read whole (wm_panel_text_all) wiped and let go */
LOCAL void pw_drop( UB **p_pw )
{
	if ( *p_pw != NULL ) {
		wipe(*p_pw, (INT)knl_strlen((CONST char *)*p_pw));
		Kfree(*p_pw);
		*p_pw = NULL;
	}
}

/*
 * The password asked for once: TRUE with it in pw when the panel was
 * agreed to, FALSE when it was put away. With p_name not NULL the panel
 * asks the name of an administrators' group's person too (for one who is
 * not of that group, who has no password of their own to give), read
 * into *p_name.
 */
LOCAL BOOL ask_password( DTWIN *host, CONST UB *who, CONST char *whose, CONST UB *what, UB **p_name, UB **p_pw )
{
	T_WMPANEL	*def;
	CONST char	*ask = ( p_name != NULL ) ? "管理者のグループの利用者の名前とパスワードを入力してください"
					  : "管理者のパスワードを入力してください";
	INT		pid, top = 10, w;
	UINT		ans;

	/*
	 * As wide as the desktop's own lines need, so that none of them is
	 * cut at the panel's edge; the program's name and what it says are
	 * its own, of any length, and are not let widen it
	 */
	w = dt_pn_fit_width(whose, ask, AD_W);
	def = dt_pn_new(DT_PNL_NONE, w, ( ( p_name != NULL ) ? 232 : 196 ) + ( ( whose != NULL ) ? 24 : 0 ));
	if ( def == NULL ) {
		return FALSE;
	}
	def->kind = WM_PNL_WARN;
	dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, (CONST char *)who);
	top += 24;
	if ( whose != NULL ) {
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, whose);
		top += 24;
	}
	if ( what != NULL && what[0] != 0 ) {
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, (CONST char *)what);
	}
	top += 30;
	if ( p_name != NULL ) {
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, ask);
		top += 28;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 120, 22, "名前");
		dt_pn_add(def, WM_PT_BOX | P_JP, 2, 140, top, w - 154, 26, "");
		top += 34;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 120, 22, "パスワード");
		dt_pn_add(def, WM_PT_SECRET, 1, 140, top, w - 154, 26, NULL);
	} else {
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, ask);
		top += 26;
		dt_pn_add(def, WM_PT_SECRET, 1, 14, top, w - 28, 26, NULL);
	}
	dt_pn_buttons(def, "許可");

	admin_panels++;
	ans = dt_pn_run(host, def, &pid);
	*p_pw = NULL;
	if ( p_name != NULL ) *p_name = NULL;
	if ( ans == WM_ANS_OK && pid >= 0 ) {
		/* the password whole, however long: its hash takes it as long as it is (knl_ob_login_check) */
		if ( wm_panel_text_all(pid, 1, p_pw) < 0 ) *p_pw = NULL;
		if ( p_name != NULL && wm_panel_text_all(pid, 2, p_name) < 0 ) *p_name = NULL;
	}
	dt_pn_done(host, pid);
	return (BOOL)( ans == WM_ANS_OK );
}

/*
 * A new password chosen: typed twice and the same, under the lines l1
 * .. l3 (l2, l3 may be NULL). With p_old, the password now is asked for
 * first, in the box at the top. E_OK with the new one in *p_new (and the
 * one now in *p_old), to be let go with pw_drop; E_ABORT when the panel
 * was put away. An empty box or two that differ is told and asked again.
 */
LOCAL ER pw_panel( DTWIN *host, CONST char *l1, CONST char *l2, CONST char *l3,
		   UB **p_old, UB **p_new )
{
	T_WMPANEL	*def;
	UB		*a = NULL, *b = NULL, *o = NULL;
	INT		pid, top;
	UINT		ans;
	ER		er = E_ABORT;

	for ( ;; ) {
		pw_drop(&a);
		pw_drop(&b);
		pw_drop(&o);
		def = dt_pn_new(DT_PNL_NONE, AD_W, ( p_old != NULL ) ? 288 : 254);
		if ( def == NULL ) {
			er = E_NOMEM;
			break;
		}
		def->kind = WM_PNL_WARN;
		top = 10;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top, AD_W - 28, 22, l1);
		top += 24;
		if ( l2 != NULL ) {
			dt_pn_add(def, WM_PT_LABEL, 0, 14, top, AD_W - 28, 22, l2);
		}
		top += 24;
		if ( l3 != NULL ) {
			dt_pn_add(def, WM_PT_LABEL, 0, 14, top, AD_W - 28, 22, l3);
		}
		top += 32;
		if ( p_old != NULL ) {
			dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 170, 22, "現在のパスワード");
			dt_pn_add(def, WM_PT_SECRET, 3, 190, top, AD_W - 204, 26, NULL);
			top += 34;
		}
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 170, 22, "新しいパスワード");
		dt_pn_add(def, WM_PT_SECRET, 1, 190, top, AD_W - 204, 26, NULL);
		top += 34;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 170, 22, "確認のためもう一度");
		dt_pn_add(def, WM_PT_SECRET, 2, 190, top, AD_W - 204, 26, NULL);
		dt_pn_buttons(def, "設定");

		admin_panels++;
		ans = dt_pn_run(host, def, &pid);
		/* each whole, however long */
		if ( ans == WM_ANS_OK && pid >= 0 ) {
			if ( wm_panel_text_all(pid, 1, &a) < 0 ) a = NULL;
			if ( wm_panel_text_all(pid, 2, &b) < 0 ) b = NULL;
			if ( p_old != NULL && wm_panel_text_all(pid, 3, &o) < 0 ) o = NULL;
		}
		dt_pn_done(host, pid);
		if ( ans != WM_ANS_OK ) {
			er = E_ABORT;
			break;
		}
		if ( ( ans == WM_ANS_OK && pid >= 0 )
		  && ( a == NULL || b == NULL || ( p_old != NULL && o == NULL ) ) ) {
			er = E_NOMEM;
			dt_tell(host, "メモリが足りないため、パスワードを読めませんでした", NULL);
			break;
		}
		if ( p_old != NULL && ( o == NULL || o[0] == 0 ) ) {
			dt_tell(host, "現在のパスワードが空です", "今のパスワードを入力してください");
			continue;
		}
		if ( a == NULL || a[0] == 0 ) {
			dt_tell(host, "パスワードが空です", "1文字以上のパスワードを決めてください");
			continue;
		}
		if ( b == NULL || knl_strcmp((CONST char *)a, (CONST char *)b) != 0 ) {
			DLOG(APP, (UB *)"desktop: the two passwords typed differ\n");
			dt_tell(host, "二つのパスワードが一致しません", "同じパスワードを二度入力してください");
			continue;
		}
		*p_new = a;
		a = NULL;
		if ( p_old != NULL ) {
			*p_old = o;
			o = NULL;
		}
		er = E_OK;
		break;
	}
	pw_drop(&a);
	pw_drop(&b);
	pw_drop(&o);
	return er;
}

/*
 * The window of the desktop's the panel is put over. Never the asking
 * program's: a panel over a window holds the keys of that window, and
 * what is typed would go to the program's own parts as well.
 */
LOCAL DTWIN *admin_host( void )
{
	DTWIN	*d = dt_first_win();
	INT	i;

	for ( i = 0; d == NULL && i < dt_win_room(); i++ ) {
		if ( dt_win_at(i) != NULL && dt_win_at(i)->used ) d = dt_win_at(i);
	}
	return d;
}

/*
 * The person asked, for process pid, about what (UTF-8, may be empty),
 * in a panel over a window of the desktop's: E_OK when the password
 * was typed right (knl_ob_admin_check for a person of the administrators'
 * group, the name and password of one such by anyone else,
 * knl_ob_admin_check_as), E_ABORT when the panel was put away, E_OACV after
 * AD_TRIES wrong ones. The keys go back to the asking program's window
 * win (NULL: none said) when the panel is put away.
 */
LOCAL ER admin_ask( DTWIN *host, CONST UB *who, CONST UB *what, CONST TS_UUID *win, ID pid );

EXPORT ER dt_admin_ask( ID pid, CONST UB *what, CONST TS_UUID *win )
{
	UB	*who = who_asks(pid);
	ER	er;

	er = admin_ask(admin_host(), ( who != NULL ) ? who : (CONST UB *)"「プログラム」が管理者の権限を求めています",
		       what, win, pid);
	if ( who != NULL ) {
		Kfree(who);
	}
	return er;
}

/*
 * The same for what the desktop does itself from its menus, 'name' being
 * the menu ("ディスク操作"): no process is given the rights.
 */
EXPORT ER dt_admin_self( CONST char *name, CONST UB *what )
{
	return dt_admin_over(admin_host(), name, what);
}

/*
 * The same over the window host (the screen of the login, which is the
 * system's session's and the only one shown while it is up)
 */
EXPORT ER dt_admin_over( DTWIN *host, CONST char *name, CONST UB *what )
{
	UB	who[160];
	INT	n = 0, i;

	for ( i = 0; "「"[i] != 0 && n < (INT)sizeof(who) - 1; i++ ) who[n++] = (UB)"「"[i];
	for ( i = 0; name[i] != 0 && n < (INT)sizeof(who) - 1; i++ ) who[n++] = (UB)name[i];
	for ( i = 0; "」には管理者の権限が要ります"[i] != 0 && n < (INT)sizeof(who) - 1; i++ ) {
		who[n++] = (UB)"」には管理者の権限が要ります"[i];
	}
	who[n] = 0;
	return admin_ask(host, who, what, NULL, 0);
}

LOCAL ER admin_ask( DTWIN *host, CONST UB *who, CONST UB *what, CONST TS_UUID *win, ID pid )
{
	UB	*pw = NULL, *name = NULL;
	INT	t;
	BOOL	self;
	ER	er = E_OACV;

	if ( host == NULL ) {
		return E_NOEXS;
	}
	for ( t = 0; t < AD_TRIES; t++ ) {
		/* no administrator to ask (no person of the administrators' group has a password) */
		if ( knl_ob_admin_check(NULL) == E_NOEXS ) {
			dt_tell(host, "管理者の権限を与えられる利用者がいません", NULL);
			er = E_OACV;
			break;
		}
		/* the person of the administrators' group gives their own password; anyone else, a name and password of such a person */
		self = knl_ob_admin_self();
		if ( !ask_password(host, who, ( pid > 0 ) ? whose_prog(pid) : NULL, what, self ? NULL : &name, &pw) ) {
			er = E_ABORT;
			break;
		}
		if ( pw == NULL || ( !self && name == NULL ) ) {
			er = E_NOMEM;
		} else {
			er = self ? knl_ob_admin_check(pw) : knl_ob_admin_check_as(name, pw);
		}
		pw_drop(&pw);
		pw_drop(&name);
		if ( er == E_NOMEM ) {
			dt_tell(host, "メモリが足りないため、パスワードを確認できませんでした", NULL);
			break;
		}
		if ( er >= E_OK ) {
			break;
		}
		DLOG(APP, (UB *)"desktop: the administrator's password typed wrong (%d)\n", t + 1);
		if ( t < AD_TRIES - 1 ) {
			dt_tell(host, self ? "パスワードが違います" : "名前またはパスワードが違います", NULL);
		}
		er = E_OACV;
	}
	pw_drop(&pw);
	pw_drop(&name);
	if ( win != NULL && wm_obj_wid(win) > 0 ) {
		(void)wm_focus(wm_obj_wid(win));
		wm_update();
	}
	DLOG(APP, (UB *)"desktop: the administrator's rights for process %d: %s\n", (INT)pid,
		  ( er >= E_OK ) ? "given" : ( er == E_ABORT ) ? "not asked" : "refused");
	return er;
}

/*
 * DT_RQ_ADMIN: the rights for the process that wrote the request. One
 * that has them already is answered E_OK without a question.
 */
EXPORT ER dt_admin_req( CONST T_DTREQ *rq, ID pid )
{
	TS_UUID	proc;
	ER	er;

	if ( pid <= 0 || knl_ob_pid_admin(pid) ) {
		return E_OK;
	}
	/* the process that asked, by its UUID: its number may be another's once the panel is put away */
	if ( knl_prc_uuid(pid, &proc, NULL) < E_OK ) {
		return E_NOEXS;
	}
	er = dt_admin_ask(pid, dt_rq_word(rq, DT_TAIL_NAME, NULL), &rq->win);
	if ( er >= E_OK ) {
		er = knl_ob_adm_give_to(pid, &proc, 0);
		if ( er == E_NOEXS ) {
			DLOG(APP, (UB *)"desktop: process %d ended while the person was asked: no rights given\n", (INT)pid);
		}
	}
	return er;
}

/* ---------------------------------------------------------------- a user's own password */

LOCAL UB *acc_name( CONST TS_UUID *u );

/*
 * DT_RQ_PASSWORD: the password of the user process pid acts as -- its
 * credentials', never one the request names -- set or changed in a
 * panel over the asking program's window. A wrong password now is
 * asked again, AD_TRIES times at most, as the administrator's is.
 */
EXPORT ER dt_pwd_req( CONST T_DTREQ *rq, ID pid )
{
	CONST T_OBCRD	*crd = ( pid > 0 ) ? knl_ob_crd_of(pid) : NULL;
	TS_UUID		user;
	DTWIN		*host;
	UB		*old = NULL, *pw = NULL, *name, *l1;
	INT		st, t = 0;
	ER		er;

	if ( crd == NULL ) {
		return E_PAR;
	}
	user = crd->user;
	st = knl_ob_pwd_state(&user);
	if ( st < 0 ) {
		return st;
	}
	if ( ( rq->flags & DT_F_PW_STATE ) != 0 ) {
		return ( st > 0 ) ? E_OK : E_NOEXS;
	}
	/* over a window of the desktop's, as the administrator's password is asked (admin_host) */
	host = admin_host();
	if ( host == NULL ) {
		return E_NOEXS;
	}
	/* the person's own name as their account gives it, however long */
	name = acc_name(&user);
	l1 = ( name != NULL ) ? dt_cat("「", (CONST char *)name,
				       ( st > 0 ) ? "」のパスワードを変更します" : "」のパスワードを設定します", NULL) : NULL;
	if ( name != NULL ) Kfree(name);
	for ( ;; ) {
		er = pw_panel(host, ( l1 != NULL ) ? (CONST char *)l1
					  : ( st > 0 ) ? "パスワードを変更します" : "パスワードを設定します",
			      ( st > 0 ) ? NULL : "パスワードはまだ設定されていません。", NULL,
			      ( st > 0 ) ? &old : NULL, &pw);
		if ( er < E_OK ) {
			break;
		}
		er = knl_ob_pwd_change(&user, old, pw);
		pw_drop(&old);
		pw_drop(&pw);
		if ( er == E_OACV && st > 0 ) {
			t++;
			DLOG(APP, (UB *)"desktop: the password now typed wrong (%d)\n", t);
			if ( t < AD_TRIES ) {
				dt_tell(host, "現在のパスワードが違います", NULL);
				continue;
			}
			dt_tell(host, "現在のパスワードが違います", "パスワードは変更しませんでした");
			break;
		}
		if ( er == E_NOMEM ) {
			dt_tell(host, "メモリが足りないため、パスワードを設定できませんでした", NULL);
		} else if ( er < E_OK ) {
			dt_tell(host, "パスワードを設定できませんでした", NULL);
		} else {
			dt_tell(host, ( st > 0 ) ? "パスワードを変更しました" : "パスワードを設定しました", NULL);
		}
		break;
	}
	pw_drop(&old);
	pw_drop(&pw);
	if ( l1 != NULL ) Kfree(l1);
	if ( wm_obj_wid(&rq->win) > 0 ) {
		(void)wm_focus(wm_obj_wid(&rq->win));
		wm_update();
	}
	DLOG(APP, (UB *)"desktop: the password of process %d's user: %d\n", (INT)pid, (INT)er);
	return er;
}

/* ---------------------------------------------------------------- watching other programs' windows */

/*
 * Leave to watch and work the parts of other programs' windows
 * (docs/design/10-display.md 10.11.1, DT_RQ_PEEK). The kernel asks it
 * through the hook below in the task of the process that would; the
 * desktop asks the person in a panel over a window of its own and keeps
 * the answer in the person's own object in USERS: each person decides
 * for themselves, and what one allowed is not allowed for the others.
 */
#define PK_W		480		/* the least width, as the desktop's other questions; wider for its lines */
#define PK_H		124		/* three lines and the buttons */
#define PK_NAME_MAX	256		/* bytes of the program's name shown, with its nought */
#define PK_ALLOW	(WM_ANS_ACT + 1)	/* 〈許可〉: Enter is 〈拒否〉's, the safe one */
#define PK_WAIT_MS	( 10 * 60 * 1000 )	/* a person may take a while to decide */
#define PK_POLL_MS	50

LOCAL INT	peek_panels = 0;		/* how many have been shown, for the tests */

EXPORT INT dt_peek_panels( void )
{
	return peek_panels;
}

/* Whether the program object says its program would watch (tessronos.program.peek) */
LOCAL BOOL peek_wants( CONST TS_UUID *prog )
{
	UB	b[8];
	SZ	asz = 0;
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD);
	BOOL	wants;

	if ( key <= 0 ) {
		return FALSE;
	}
	wants = (BOOL)( ob_get_atv(key, (CONST UB *)"tessronos.program.peek", b, sizeof(b), &asz) >= E_OK
			&& asz == 4 && b[0] == 't' && b[1] == 'r' && b[2] == 'u' && b[3] == 'e' );
	ob_cls_obj(key);
	return wants;
}

/*
 * The person's answers, in their own object in USERS (design 8.7.7):
 * "tessronos": { "peek": { "<the program's UUID>": 1 or 0 } }. The
 * system has no own object, and keeps none.
 */
#define PK_PATH		"tessronos.peek."
#define PK_PATH_LEN	15
#define PK_UUID_STR	40		/* a UUID as text, with its nought */

/* 1 allowed, 0 refused, -1 not asked yet, -2 the program does not say it would */
LOCAL INT peek_said( CONST TS_UUID *prog, CONST TS_UUID *user )
{
	TS_UUID	own;
	char	path[PK_PATH_LEN + PK_UUID_STR];
	UB	b[8];
	SZ	asz = 0;
	ID	key;
	INT	st = -1;

	if ( !peek_wants(prog) ) {
		return -2;
	}
	knl_strcpy(path, PK_PATH);
	if ( knl_usres_find(user, NULL, OB_USR_FIND, &own) < E_OK
	  || ts_uuid_to_str(prog, path + PK_PATH_LEN, PK_UUID_STR) < E_OK
	  || ( key = ob_opn_obj(&own, OB_OP_ATRRD) ) <= 0 ) {
		return -1;
	}
	if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b), &asz) >= E_OK
	  && asz == 1 && ( b[0] == '0' || b[0] == '1' ) ) {
		st = b[0] - '0';
	}
	ob_cls_obj(key);
	return st;
}

/* The person's answer for the program put in their own object: "1", "0", or NULL to take it away */
LOCAL ER peek_put( CONST TS_UUID *prog, CONST TS_UUID *user, CONST char *v )
{
	TS_UUID	own;
	char	id[PK_UUID_STR];
	UB	*j = NULL;
	INT	len, cap = 0, at, n;
	ID	key;
	ER	er;

	er = knl_usres_find(user, NULL, ( v != NULL ) ? OB_USR_MAKE : OB_USR_FIND, &own);
	if ( er >= E_OK ) er = ts_uuid_to_str(prog, id, sizeof(id));
	if ( er < E_OK ) {
		return er;
	}
	key = ob_opn_obj(&own, OB_OP_ATRRD | OB_OP_ATRWR);
	if ( key <= 0 ) {
		return (ER)key;
	}
	len = knl_ob_atr_all(key, PK_UUID_STR + 32, &j, &cap);
	er = ( len < 0 ) ? (ER)len : E_OK;
	if ( er >= E_OK ) {
		at = knl_oj_path(j, len, "tessronos", "peek");
		if ( at < 0 && v != NULL ) {
			len = knl_oj_set_path(j, len, cap, "tessronos", "peek", (CONST UB *)"{}", 2);
			at = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "peek") : -1;
		}
		if ( v == NULL ) {
			n = ( at >= 0 ) ? knl_oj_drop(j, len, at, id) : len;
		} else {
			n = ( at >= 0 ) ? knl_oj_set(j, len, cap, at, id, (CONST UB *)v, (INT)knl_strlen(v)) : -1;
		}
		er = ( n > 0 ) ? ob_set_atr(key, j, n) : E_OBJ;
	}
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	return er;
}

LOCAL ER peek_keep( CONST TS_UUID *prog, CONST TS_UUID *user, BOOL yes )
{
	return peek_put(prog, user, yes ? "1" : "0");
}

/*
 * The answer the program object itself carries for everyone
 * (tessronos.program.peekAnswer, given with the program as it was put
 * in), which the kernel takes before anyone is asked: 1, 0, or -1 none.
 */
LOCAL INT peek_given( CONST TS_UUID *prog )
{
	UB	b[8];
	SZ	asz = 0;
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD);
	INT	st = -1;

	if ( key <= 0 ) {
		return -1;
	}
	if ( ob_get_atv(key, (CONST UB *)"tessronos.program.peekAnswer", b, sizeof(b), &asz) >= E_OK
	  && asz == 1 && ( b[0] == '0' || b[0] == '1' ) ) {
		st = b[0] - '0';
	}
	ob_cls_obj(key);
	return st;
}

/* The program object's answer for everyone made none ("-1"): everyone is asked for their own */
LOCAL ER peek_ungive( CONST TS_UUID *prog )
{
	ID	key = ob_opn_obj(prog, OB_OP_ATRRD | OB_OP_ATRWR);
	UB	*j = NULL;
	INT	len, cap = 0, at, n;
	ER	er;

	if ( key <= 0 ) {
		return (ER)key;
	}
	len = knl_ob_atr_all(key, 64, &j, &cap);
	er = ( len < 0 ) ? (ER)len : E_OK;
	if ( er >= E_OK ) {
		at = knl_oj_path(j, len, "tessronos", "program");
		n = ( at >= 0 ) ? knl_oj_set(j, len, cap, at, "peekAnswer", (CONST UB *)"-1", 2) : -1;
		er = ( n > 0 ) ? ob_set_atr(key, j, n) : E_OBJ;
	}
	if ( j != NULL ) Kfree(j);
	ob_cls_obj(key);
	return er;
}

/*
 * The answer for program prog taken back by the asker: their own, kept
 * in their own object, which an administrator's rights do not reach --
 * each person's answers are theirs. With none of their own, the answer
 * the program object carries for everyone, if any, is made none: taking
 * a permission back only ever has the persons asked again, so anyone
 * may (a kernel's task, asker 0, takes back that one alone).
 */
EXPORT ER dt_peek_revoke( CONST TS_UUID *prog, ID asker )
{
	CONST TS_UUID	*user = ( asker > 0 ) ? &knl_ob_crd_of(asker)->user : NULL;
	ER		er;

	if ( prog == NULL ) {
		return E_NOEXS;
	}
	if ( user != NULL && peek_said(prog, user) >= 0 ) {
		er = peek_put(prog, user, NULL);
	} else if ( peek_given(prog) >= 0 ) {
		er = peek_ungive(prog);
	} else {
		return E_NOEXS;			/* nothing kept to take back */
	}
	/* the processes running now hold the answer they were given: asked again, too */
	knl_wmobj_peek_forget_prog(prog);
	DLOG(APP, (UB *)"desktop: the answer for watching other programs' windows taken back (%d)\n", (INT)er);
	return er;
}

/*
 * The panel: TRUE allowed, FALSE refused; *p_kept whether the answer is
 * one to keep. Labels are one line each and draw nothing past their
 * rectangle, so the panel is as wide as its fixed lines measure at the
 * size parts are written at, and the program's name, which can be any
 * length, is cut with "…" to that width rather than at the panel's edge.
 */
LOCAL BOOL peek_panel( DTWIN *host, CONST UB *name, BOOL *p_kept )
{
	CONST char	*l2 = "ほかのプログラムのウインドウの部品を見て、操作しようとしています";
	CONST char	*l3 = "許可しますか";
	T_WMPANEL	*def;
	T_WMPART	*pt;
	UB		nm[PK_NAME_MAX], line[PK_NAME_MAX + 16];
	INT		pid, top = 10, w, lw, room;
	UINT		ans;

	*p_kept = FALSE;
	w = dt_pn_fit_width(l2, l3, PK_W);
	/* 「name」が: the brackets and が measured with an empty name, the name given the rest */
	room = w - dt_pn_fit_width("「」が", NULL, 0);
	lw = dt_pn_fit_name(nm, sizeof(nm), name, room);
	if ( lw > room ) {
		w += lw - room;			/* a single letter wider than the room: the panel widened for it */
	}
	knl_strcpy((char *)line, "「");
	knl_strcat((char *)line, (CONST char *)nm);
	knl_strcat((char *)line, "」が");
	def = dt_pn_new(DT_PNL_NONE, w, PK_H);
	if ( def == NULL ) {
		return FALSE;
	}
	def->kind = WM_PNL_WARN;
	dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, (CONST char *)line);
	top += 24;
	dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, l2);
	top += 24;
	dt_pn_add(def, WM_PT_LABEL, 0, 14, top, w - 28, 22, l3);
	pt = dt_pn_add(def, WM_PT_BUTTON | P_EMPHAS, DT_PN_OK, w - 196, PK_H - 36, 86, 26, "拒否");
	if ( pt != NULL ) pt->answer = WM_ANS_OK;
	pt = dt_pn_add(def, WM_PT_BUTTON, DT_PN_CANCEL, w - 100, PK_H - 36, 86, 26, "許可");
	if ( pt != NULL ) pt->answer = PK_ALLOW;

	peek_panels++;
	ans = dt_pn_run(host, def, &pid);
	dt_pn_done(host, pid);
	*p_kept = (BOOL)( ans == PK_ALLOW || ans == WM_ANS_OK );	/* put away: asked again next time */
	return (BOOL)( ans == PK_ALLOW );
}

EXPORT ER dt_peek_req( ID pid )
{
	TS_UUID	prog;
	DTWIN	*host;
	UB	*name = NULL;
	SZ	nl = 0;
	BOOL	yes, kept;
	INT	st;
	TS_UUID	user;

	if ( pid <= 0 || knl_prc_uuid(pid, NULL, &prog) < E_OK ) {
		return E_OACV;
	}
	user = knl_ob_crd_of(pid)->user;	/* the person whose answer it is */
	st = peek_said(&prog, &user);
	if ( st >= 0 ) {
		return ( st == 1 ) ? E_OK : E_OACV;		/* answered before */
	}
	if ( st == -2 ) {
		return E_OACV;					/* it did not say it would */
	}
	host = admin_host();
	if ( host == NULL ) {
		return E_NOEXS;
	}
	name = om_store_name_dup(&prog, &nl);
	yes = peek_panel(host, ( name != NULL && nl > 0 ) ? name : (CONST UB *)"プログラム", &kept);
	if ( name != NULL ) Kfree(name);
	if ( kept && peek_keep(&prog, &user, yes) < E_OK ) {
		DLOG(APP, (UB *)"desktop: the answer for process %d could not be kept in its program\n", (INT)pid);
	}
	DLOG(APP, (UB *)"desktop: watching other programs' windows for process %d: %s%s\n", (INT)pid,
		  yes ? "allowed" : "refused", kept ? "" : " (not kept)");
	return yes ? E_OK : E_OACV;
}

/*
 * What the window manager calls, in the task of the asking process: the
 * request written to the desktop's channel as that process (the desktop
 * knows the asker by who wrote it) and its answer waited for. A process
 * ended meanwhile stops waiting.
 */
LOCAL ER peek_ask( ID pid )
{
	T_DTREQ	*rq;
	T_DTANS	an;
	T_OBCRE	c;
	TS_UUID	d, reply;
	SZ	asz = 0;
	ID	k, ka;
	INT	waited;
	ER	er;

	(void)pid;
	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) {
		return E_NOEXS;			/* no desktop to ask */
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) {
		return E_NOMEM;
	}
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	rq = (T_DTREQ *)Kcalloc(1, sizeof(T_DTREQ));
	if ( ka <= 0 || rq == NULL ) {
		if ( ka > 0 ) (void)ob_cls_obj(ka);
		if ( rq != NULL ) Kfree(rq);
		(void)ob_del_obj(&reply);
		return E_NOMEM;
	}
	rq->req = DT_RQ_PEEK;
	rq->seq = 1;
	rq->reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, rq, sizeof(*rq), &asz) : (ER)k;
	if ( k > 0 ) {
		(void)ob_cls_obj(k);
	}
	for ( waited = 0; er >= E_OK; waited += PK_POLL_MS ) {
		if ( ob_rea_rec(ka, 0, 0, &an, sizeof(an), &asz) >= E_OK && asz == (SZ)sizeof(an)
		  && an.seq == rq->seq ) {
			er = an.er;
			break;
		}
		if ( waited >= PK_WAIT_MS || knl_prc_ending() ) {
			er = E_TMOUT;
			break;
		}
		(void)tk_dly_tsk(PK_POLL_MS);
	}
	Kfree(rq);
	(void)ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

EXPORT void dt_peek_init( void )
{
	wm_obj_peek_asker(peek_ask);
}

/* ---------------------------------------------------------------- the people of the system */

/* One person's line, "UUID<tab>name": FALSE when it could not be put */
LOCAL BOOL user_line( T_DTANS *an, CONST TS_UUID *u )
{
	char	us[TS_UUID_STRLEN + 1];
	UB	*nm = NULL;
	SZ	n = 0;
	ER	er;

	if ( ob_ref_nam(u, NULL, 0, &n) >= E_OK && n > 0 ) {
		nm = (UB *)Kmalloc(n + 1);
		if ( nm != NULL && ob_ref_nam(u, nm, n + 1, &n) >= E_OK ) {
			nm[n] = 0;
		} else if ( nm != NULL ) {
			Kfree(nm);
			nm = NULL;
		}
	}
	ts_uuid_text(u, us);
	er = dt_ans_cat(an, (CONST UB *)us, -1);
	if ( er >= E_OK ) er = dt_ans_cat(an, (CONST UB *)"\t", 1);
	if ( er >= E_OK ) er = dt_ans_cat(an, ( nm != NULL ) ? nm : (CONST UB *)"", -1);
	if ( er >= E_OK ) er = dt_ans_cat(an, (CONST UB *)"\n", 1);
	if ( nm != NULL ) Kfree(nm);
	return (BOOL)( er >= E_OK );
}

/*
 * DT_RQ_USERS: the persons' accounts the system keeps (knl_usres_users,
 * the list 管理者 keeps, knl_ob_accounts), the asker first, each with the
 * name its object has: what a program shows its person to pick one from
 */
EXPORT ER dt_users_req( T_DTANS *an, ID asker )
{
	CONST TS_UUID	*me = ( asker > 0 ) ? &knl_ob_crd_of(asker)->user : NULL;
	TS_UUID		*list = NULL;
	INT		n = knl_usres_users(&list), i;
	BOOL		ok = TRUE;

	if ( n < 0 ) return (ER)n;
	/* the asker first, a system with no accounts made yet (利用者 alone) as well */
	if ( me != NULL ) ok = user_line(an, me);
	for ( i = 0; ok && i < n; i++ ) {
		if ( me != NULL && ts_uuid_cmp(&list[i], me) == 0 ) continue;
		ok = user_line(an, &list[i]);
	}
	if ( list != NULL ) Kfree(list);
	return ok ? E_OK : E_NOMEM;
}

/* ---------------------------------------------------------------- 〈ユーザ管理〉 */

/*
 * The persons' accounts managed for システム環境設定's 〈ユーザ管理〉
 * (DT_RQ_ACCOUNT, design 8.7.8). Whether the asker may change them is
 * judged here, by the person the asking process acts for and what their
 * account says now, never by what the program shows; the kernel refuses
 * the last administrator taken out or away and a person with a session
 * taken away (knl_ob_user_admin, knl_ob_user_drop). The accounts are made
 * as the first user's is (knl_ob_user_make), the name checked as the
 * first user's screen checks it (dt_user_name_bad); the password is typed
 * into a panel of the desktop's, which no process sees.
 */
#define AC_NAME		2		/* the panel's parts: the name, */
#define AC_PW		1		/* the password, */
#define AC_PW2		3		/* typed again, */
#define AC_ADMIN	4		/* and 管理者にする */
#define AC_OBJS		1		/* DT_PNL_USERDEL: このユーザの実身も削除する */

/* Whether the person process asker acts for is of the administrators' group, as their account says now */
LOCAL BOOL acc_admin( ID asker )
{
	CONST T_OBCRD	*crd = ( asker > 0 ) ? knl_ob_crd_of(asker) : NULL;
	BOOL		admin = FALSE;

	return (BOOL)( crd != NULL && knl_ob_is_user(&crd->user, &admin) && admin );
}

/* Whether user has a session (logged in, locked) */
LOCAL BOOL acc_in_session( CONST TS_UUID *user )
{
	CONST T_OBCRD	*c;
	ID		*ids;
	INT		n, i;
	BOOL		in = FALSE;

	n = knl_ses_list(NULL, 0);
	if ( n <= 0 || ( ids = (ID *)Kmalloc(sizeof(ID) * (SZ)n) ) == NULL ) {
		return FALSE;
	}
	n = knl_ses_list(ids, n);
	for ( i = 0; i < n && !in; i++ ) {
		if ( ids[i] == OB_SES_SYSTEM ) continue;
		c = knl_ses_crd(ids[i]);
		in = (BOOL)( c != NULL && ts_uuid_cmp(&c->user, user) == 0 );
	}
	Kfree(ids);
	return in;
}

/* A name whole, in memory of its own (Kfree it): NULL when it has none */
LOCAL UB *acc_name( CONST TS_UUID *u )
{
	UB	*nm;
	SZ	n = 0;

	if ( ob_ref_nam(u, NULL, 0, &n) < E_OK || n <= 0 || ( nm = (UB *)Kmalloc(n + 1) ) == NULL ) {
		return NULL;
	}
	if ( ob_ref_nam(u, nm, n + 1, &n) < E_OK ) {
		Kfree(nm);
		return NULL;
	}
	nm[n] = 0;
	return nm;
}

/* One account's line of DT_ACC_LIST: FALSE when it could not be put */
LOCAL BOOL acc_line( T_DTANS *an, CONST TS_UUID *u, CONST TS_UUID *me )
{
	char	us[TS_UUID_STRLEN + 1], fl[8];
	UB	*nm = acc_name(u);
	BOOL	admin = FALSE;
	ER	er;

	(void)knl_ob_is_user(u, &admin);
	ts_uuid_text(u, us);
	fl[0] = '\t';
	fl[1] = admin ? '1' : '0';
	fl[2] = '\t';
	fl[3] = acc_in_session(u) ? '1' : '0';
	fl[4] = '\t';
	fl[5] = ( me != NULL && ts_uuid_cmp(u, me) == 0 ) ? '1' : '0';
	fl[6] = '\t';
	fl[7] = 0;
	er = dt_ans_cat(an, (CONST UB *)us, -1);
	if ( er >= E_OK ) er = dt_ans_cat(an, (CONST UB *)fl, -1);
	if ( er >= E_OK ) er = dt_ans_cat(an, ( nm != NULL ) ? nm : (CONST UB *)"", -1);
	if ( er >= E_OK ) er = dt_ans_cat(an, (CONST UB *)"\n", 1);
	if ( nm != NULL ) Kfree(nm);
	return (BOOL)( er >= E_OK );
}

LOCAL ER acc_list( T_DTANS *an, ID asker )
{
	CONST TS_UUID	*me = ( asker > 0 ) ? &knl_ob_crd_of(asker)->user : NULL;
	TS_UUID		*list = NULL;
	INT		n = knl_usres_users(&list), i;
	ER		er;

	if ( n < 0 ) return (ER)n;
	er = dt_ans_cat(an, (CONST UB *)( acc_admin(asker) ? "admin\t1\n" : "admin\t0\n" ), -1);
	for ( i = 0; er >= E_OK && i < n; i++ ) {
		if ( !acc_line(an, &list[i], me) ) er = E_NOMEM;
	}
	if ( list != NULL ) Kfree(list);
	return er;
}

/* 〈追加...〉: the name, the first password typed twice and 管理者にする asked, and the account made */
LOCAL ER acc_make( DTWIN *host )
{
	T_WMPANEL	*def;
	UB		*name = NULL, *a = NULL, *b = NULL, *msg;
	CONST char	*bad;
	INT		pid, top;
	BOOL		admin;
	UINT		ans;
	TS_UUID		u;
	ER		er = E_ABORT;

	for ( ;; ) {
		if ( name != NULL ) Kfree(name);
		name = NULL;
		pw_drop(&a);
		pw_drop(&b);
		def = dt_pn_new(DT_PNL_NONE, AD_W, 214);
		if ( def == NULL ) {
			er = E_NOMEM;
			break;
		}
		def->kind = WM_PNL_WARN;
		top = 10;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top, AD_W - 28, 22, "新しいユーザを作成します");
		top += 32;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 170, 22, "名前");
		dt_pn_add(def, WM_PT_BOX | P_JP, AC_NAME, 190, top, AD_W - 204, 26, "");
		top += 34;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 170, 22, "初期パスワード");
		dt_pn_add(def, WM_PT_SECRET, AC_PW, 190, top, AD_W - 204, 26, NULL);
		top += 34;
		dt_pn_add(def, WM_PT_LABEL, 0, 14, top + 2, 170, 22, "確認のためもう一度");
		dt_pn_add(def, WM_PT_SECRET, AC_PW2, 190, top, AD_W - 204, 26, NULL);
		top += 34;
		dt_pn_add(def, WM_PT_CHECK, AC_ADMIN, 190, top, AD_W - 204, 22, "管理者にする");
		dt_pn_buttons(def, "作成");

		admin_panels++;
		ans = dt_pn_run(host, def, &pid);
		admin = FALSE;
		if ( ans == WM_ANS_OK && pid >= 0 ) {
			if ( wm_panel_text_all(pid, AC_NAME, &name) < 0 ) name = NULL;
			if ( wm_panel_text_all(pid, AC_PW, &a) < 0 ) a = NULL;
			if ( wm_panel_text_all(pid, AC_PW2, &b) < 0 ) b = NULL;
			admin = (BOOL)( dt_pn_value(pid, AC_ADMIN) != 0 );
		}
		dt_pn_done(host, pid);
		if ( ans != WM_ANS_OK ) {
			er = E_ABORT;
			break;
		}
		bad = dt_user_name_bad(name);
		if ( bad == NULL && ( a == NULL || a[0] == 0 ) ) bad = "パスワードを入力してください。";
		if ( bad == NULL && ( b == NULL || knl_strcmp((CONST char *)a, (CONST char *)b) != 0 ) ) {
			bad = "二つのパスワードが一致しません。";
		}
		if ( bad != NULL ) {
			dt_tell(host, bad, NULL);
			continue;
		}
		er = knl_ob_user_make(name, a, admin, &u);
		DLOG(APP, (UB *)"desktop: 〈ユーザ管理〉: a user made%s (%d)\n", admin ? " of the administrators" : "", (INT)er);
		if ( er >= E_OK ) {
			msg = dt_cat("「", (CONST char *)name, "」を作成しました。", NULL);
			dt_tell(host, ( msg != NULL ) ? (CONST char *)msg : "ユーザを作成しました。", NULL);
			if ( msg != NULL ) Kfree(msg);
		} else {
			dt_tell(host, ( er == E_NOMEM ) ? "メモリが足りないため、ユーザを作成できませんでした。"
						: "ユーザを作成できませんでした。", NULL);
		}
		break;
	}
	if ( name != NULL ) Kfree(name);
	pw_drop(&a);
	pw_drop(&b);
	return er;
}

/* 〈削除...〉: asked first, what the person owns kept unless the person at the machine says otherwise */
LOCAL ER acc_drop( DTWIN *host, CONST TS_UUID *u )
{
	T_WMPANEL	*def;
	UB		*nm = acc_name(u), *l1;
	INT		pid;
	UINT		ans;
	BOOL		objs = FALSE;
	ER		er;

	if ( acc_in_session(u) ) {
		dt_tell(host, "ログインしているユーザは削除できません。", "先にログアウトさせてください。");
		if ( nm != NULL ) Kfree(nm);
		return E_BUSY;
	}
	l1 = dt_cat("「", ( nm != NULL ) ? (CONST char *)nm : "", "」を削除します。", NULL);
	def = dt_pn_new(DT_PNL_USERDEL, AD_W, 130);
	if ( def == NULL ) {
		if ( nm != NULL ) Kfree(nm);
		if ( l1 != NULL ) Kfree(l1);
		return E_NOMEM;
	}
	def->kind = WM_PNL_WARN;
	dt_pn_add(def, WM_PT_LABEL, 0, 14, 10, AD_W - 28, 22, ( l1 != NULL ) ? (CONST char *)l1 : "ユーザを削除します。");
	dt_pn_add(def, WM_PT_LABEL, 0, 14, 34, AD_W - 28, 22, "削除したユーザは元に戻せません。");
	dt_pn_add(def, WM_PT_CHECK, AC_OBJS, 14, 62, AD_W - 28, 22, "このユーザの実身も削除する");
	dt_pn_buttons(def, "削除");
	ans = dt_pn_run(host, def, &pid);
	if ( ans == WM_ANS_OK && pid >= 0 ) {
		objs = (BOOL)( dt_pn_value(pid, AC_OBJS) != 0 );
	}
	dt_pn_done(host, pid);
	if ( l1 != NULL ) Kfree(l1);
	if ( ans != WM_ANS_OK ) {
		if ( nm != NULL ) Kfree(nm);
		return E_ABORT;
	}
	er = knl_ob_user_drop(u);
	DLOG(APP, (UB *)"desktop: 〈ユーザ管理〉: a user taken away (%d)%s\n", (INT)er, objs ? ", with what they own" : "");
	if ( er >= E_OK ) {
		INT	k = knl_usres_drop(u, objs);

		DLOG(APP, (UB *)"desktop: 〈ユーザ管理〉: %d objects of theirs deleted\n", (INT)k);
		l1 = dt_cat("「", ( nm != NULL ) ? (CONST char *)nm : "", "」を削除しました。", NULL);
		dt_tell(host, ( l1 != NULL ) ? (CONST char *)l1 : "ユーザを削除しました。", NULL);
		if ( l1 != NULL ) Kfree(l1);
	} else if ( er == E_LIMIT ) {
		dt_tell(host, "最後の管理者は削除できません。", NULL);
	} else if ( er == E_BUSY ) {
		dt_tell(host, "ログインしているユーザは削除できません。", "先にログアウトさせてください。");
	} else {
		dt_tell(host, "ユーザを削除できませんでした。", NULL);
	}
	if ( nm != NULL ) Kfree(nm);
	return er;
}

EXPORT ER dt_account_req( CONST T_DTREQ *rq, T_DTANS *an, ID asker )
{
	CONST T_OBCRD	*crd = ( asker > 0 ) ? knl_ob_crd_of(asker) : NULL;
	DTWIN		*host;
	ER		er;

	if ( rq->recno == DT_ACC_LIST ) {
		return acc_list(an, asker);
	}
	/* an administrator's alone, whatever the asking program shows */
	if ( !acc_admin(asker) ) {
		DLOG(APP, (UB *)"desktop: 〈ユーザ管理〉 asked by one not of the administrators: refused\n");
		return E_OACV;
	}
	if ( rq->recno != DT_ACC_MAKE && !knl_ob_is_user(&rq->target, NULL) ) {
		return E_PAR;
	}
	host = admin_host();
	if ( host == NULL ) {
		return E_NOEXS;
	}
	switch ( rq->recno ) {
	case DT_ACC_MAKE:
		er = acc_make(host);
		break;
	case DT_ACC_ADMIN:
		er = knl_ob_user_admin(&rq->target, (BOOL)( ( rq->flags & DT_F_ACC_OFF ) == 0 ));
		DLOG(APP, (UB *)"desktop: 〈ユーザ管理〉: administrator %s (%d)\n",
			  ( ( rq->flags & DT_F_ACC_OFF ) == 0 ) ? "given" : "taken", (INT)er);
		if ( er == E_LIMIT ) {
			dt_tell(host, "最後の管理者の権限は外せません。", NULL);
		} else if ( er < E_OK ) {
			dt_tell(host, "管理者の権限を変更できませんでした。", NULL);
		}
		break;
	case DT_ACC_DROP:
		er = acc_drop(host, &rq->target);
		break;
	case DT_ACC_LOGOUT:
		if ( crd != NULL && ts_uuid_cmp(&crd->user, &rq->target) == 0 ) {
			er = E_PAR;		/* one's own session: ログアウト of the first window */
		} else if ( !acc_in_session(&rq->target) ) {
			dt_tell(host, "このユーザはログインしていません。", NULL);
			er = E_NOEXS;
		} else {
			dt_ses_others_for(&rq->target);	/* asked and done by the loop, as ほかの利用者をログアウト is */
			er = E_OK;
		}
		break;
	default:
		er = E_PAR;
		break;
	}
	if ( wm_obj_wid(&rq->win) > 0 ) {
		(void)wm_focus(wm_obj_wid(&rq->win));
		wm_update();
	}
	return er;
}
