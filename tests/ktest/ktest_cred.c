/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_cred.c
 *	Who a program acts as (design 8.7): what the desktop starts acts
 *	for the person at the machine, not as an administrator, and is
 *	given the administrator's rights only for a while.
 *
 *	- desktop start: a program object started by the kernel, as the
 *	  desktop starts one (ob_cre_obj of a process object), acts as
 *	  利用者; the time, the network, the volumes, the clock and the
 *	  network's settings are refused it, what is the person's to set is
 *	  let; given the rights it sets the time, gives them back and is
 *	  refused again, and rights given for a while go by themselves
 *	  (tests/uprog/svcprog.c SP_CRED).
 *	- system start: a process the kernel starts with ts_cre_prc acts
 *	  as the system, as the system's own services do.
 *	- session: the user logged in at the desktop is whom its programs
 *	  act for, the administrators' group left out.
 *	- sessions: the table of the sessions (design 8.7.8). The system's
 *	  is there, a user has one at most, another is made locked and made
 *	  the active one by a switch; a process started for the person
 *	  joins the active one and acts as its owner, one the kernel starts
 *	  joins the system's; a session is an object linked from proc, its
 *	  owner's alone, found by SYSROLE_SESSION; locked, the system's is
 *	  active; ended, it stays while its process lives and goes with it.
 *	- bounds: the windows, the screen and the console's lines of a
 *	  session are its own (design 8.7.8 安全の境目), and a session logged
 *	  out of goes as its last program ends.
 *	- password: 管理者 is made the first time it is asked for, has no
 *	  password until one is set, and only the first is set so; the
 *	  right one is let, a wrong one is not.
 *	- password hashes: the salt and the hash of the users are not
 *	  readable by an ordinary user's program, their own included; a
 *	  hash of before (PBKDF2) is made again with yescrypt at the login
 *	  with the right password, and the same password lets them in after.
 *	- trusted: only a helper of the system's, on the system's volume
 *	  and closed to others, is trusted with the system's rights.
 *	- maker: what the desktop's task makes is the person's, what
 *	  another task of the kernel makes the system's.
 *	- media: a USB disk of which the system holds nothing is the
 *	  ordinary users' to read and write; the disk the system runs on
 *	  is not.
 *	- what only the kernel writes: an account's groups, its hash and
 *	  its protection, and what says whose a person's own object is, stay
 *	  as they were whatever metadata is written through a key; the list
 *	  of the persons is not changed by what a person's own object says;
 *	  a process logged in as a user of the administrators' group acts
 *	  without the group, and no empty password is set.
 */

#include "kernel.h"
#include "ktest.h"
#include <ts/proc.h>
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/wm.h>
#include <tm/tmonitor.h>
#include "obj/obj.h"
#include "../../lib/yescrypt/yescrypt.h"

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_TKHOLD	15		/* as tests/uprog/svcprog.c */
#define SP_CRED		32
#define SP_BEHIND	54

IMPORT BOOL wm_key_heard( INT wid, BOOL secret );	/* outer_kernel/wm/wmobj.h */
#define ADM_SHORT_MS	300		/* rights given for a while only */

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( ts_uuid_cmp(a, b) == 0 );
}

/* What the programs of the active session act as */
LOCAL CONST T_OBCRD *front_crd( void )
{
	return knl_ses_crd(knl_ses_front());
}

LOCAL BOOL in_group( CONST T_OBCRD *c, CONST TS_UUID *g )
{
	INT	i;

	for ( i = 0; i < c->ngrp && i < CNF_OB_MAX_GROUPS; i++ ) {
		if ( same(&c->grp[i], g) ) return TRUE;
	}
	return FALSE;
}

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL have_svcprog( void )
{
	T_FSTAT		st;

	return ( fs_stat(SVCPROG, &st) >= EX_OK );
}

/* A program object of SVCPROG, as a program the desktop starts is */
LOCAL ER make_prog( TS_UUID *prog )
{
	CONST char	*meta = "{\"name\":\"ktcred\",\"refCount\":0,"
				"\"tessronos\":{\"exec\":{\"record\":0,\"arch\":\"aarch64\"}}}";
	T_OBCRE		c;
	UB		*buf;
	SZ		asz;
	INT		fd, n, total = 0, recno;
	ID		key;
	ER		er = E_OK;

	fd = fs_open(SVCPROG, O_RDONLY);
	if ( fd < 0 ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)meta;
	c.jsonsz = s_len(meta);
	er = ob_cre_obj(&c, prog);
	if ( er < E_OK ) {
		fs_close(fd);
		return er;
	}
	key = ob_opn_obj(prog, OB_OP_R | OB_OP_W);
	buf = (UB *)Kmalloc(4096);
	if ( key <= 0 || buf == NULL || ob_apd_rec(key, OB_RT_PROG, 0, &recno) < E_OK ) {
		er = E_OBJ;
	}
	while ( er >= E_OK && ( n = fs_read(fd, buf, 4096) ) > 0 ) {
		er = ob_wri_rec(key, recno, total, buf, n, &asz);
		total += n;
	}
	fs_close(fd);
	if ( buf != NULL ) Kfree(buf);
	if ( key > 0 ) (void)ob_cls_obj(key);
	if ( er < E_OK ) (void)ob_del_obj(prog);
	return er;
}

/* The process a program object was started as, by the kernel: its id, or < 0 */
LOCAL ID start_obj( CONST TS_UUID *prog, UW *arg )
{
	T_OBCRE	c;
	TS_UUID	pu;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = *prog;
	c.arg = arg;
	c.argsz = 8 * sizeof(UW);
	er = ob_cre_obj(&c, &pu);
	return ( er < E_OK ) ? (ID)er : knl_prc_of_uuid(&pu);
}

LOCAL INT end_of( ID pid, TMO tmo )
{
	T_PSTS	psts;

	psts.exitcd = -1;
	if ( ts_wai_prc(pid, &psts, tmo) < E_OK ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
		return -2000;
	}
	if ( psts.exitcd != 0 ) {
		tm_printf((UB *)"  the program stopped at step %d\n", psts.exitcd);
	}
	return psts.exitcd;
}

/* ---------------------------------------------------------------- the desktop's way */

LOCAL void test_desktop_start( void )
{
	CONST T_OBCRD	*c;
	TS_UUID		prog;
	UW		arg[8];
	ID		pid;
	ER		er;

	er = make_prog(&prog);
	if ( er == E_NOEXS ) KT_SKIP("no " SVCPROG);
	KT_ASSERT_ER(er, E_OK);
	if ( er < E_OK ) return;

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_CRED;
	arg[1] = ADM_SHORT_MS;
	knl_memcpy(&arg[2], kt_person(), sizeof(TS_UUID));	/* whom it is to act as */
	pid = start_obj(&prog, arg);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) {
		(void)ob_del_obj(&prog);
		return;
	}
	/* the person logged in from its first instruction, of no administrators' group */
	c = knl_ob_crd_of(pid);
	KT_ASSERT(same(&c->user, kt_person()));
	KT_ASSERT(in_group(c, &ob_group_users));
	KT_ASSERT(!knl_ob_is_admin(c));
	KT_ASSERT(!knl_ob_adm_held(pid));

	/* what it is refused and let as 利用者 done, the rights for the time */
	tk_dly_tsk(2500);
	KT_ASSERT_ER(knl_ob_adm_give(pid, 0), E_OK);
	KT_ASSERT(knl_ob_adm_held(pid));
	KT_ASSERT(knl_ob_pid_admin(pid));

	/* given back by the program; then given for a while only */
	tk_dly_tsk(1500);
	KT_ASSERT(!knl_ob_adm_held(pid));
	KT_ASSERT(!knl_ob_pid_admin(pid));
	KT_ASSERT_ER(knl_ob_adm_give(pid, ADM_SHORT_MS), E_OK);
	tk_dly_tsk(ADM_SHORT_MS + 200);
	KT_ASSERT(!knl_ob_pid_admin(pid));		/* gone by itself */

	KT_ASSERT_EQ(end_of(pid, 20000), 0);
	KT_ASSERT_ER(ob_del_obj(&prog), E_OK);
}

/* ---------------------------------------------------------------- the kernel's own */

LOCAL ID start_path( UW what, ATR atr )
{
	T_CPRC	cprc;
	UW	arg[8];

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = what;
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.pri = KT_PRI_HIGH;
	cprc.prcatr = atr;
	cprc.arg = arg;
	cprc.argsz = sizeof(arg);
	return ts_cre_prc(SVCPROG, &cprc);
}

/* svcprog started with the whole of its argument */
LOCAL ID start_args( UW *arg, ATR atr )
{
	T_CPRC	cprc;

	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.pri = KT_PRI_HIGH;
	cprc.prcatr = atr;
	cprc.arg = arg;
	cprc.argsz = 8 * sizeof(UW);
	return ts_cre_prc(SVCPROG, &cprc);
}

LOCAL void stop( ID pid )
{
	T_PSTS	psts;

	if ( pid > 0 ) {
		(void)ts_ter_prc(pid, TS_ABORT_TERM);
		(void)ts_wai_prc(pid, &psts, 5000);
	}
}

LOCAL void test_system_start( void )
{
	CONST T_OBCRD	*c;
	ID		pid;
	T_RPRC		r;

	if ( !have_svcprog() ) KT_SKIP("no " SVCPROG);
	pid = start_path(SP_TKHOLD, 0);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	KT_ASSERT_ER(ts_ref_prc(pid, &r), E_OK);
	c = knl_ob_crd_of(pid);
	KT_ASSERT(same(&c->user, &ob_user_system));
	KT_ASSERT(knl_ob_is_admin(c));
	stop(pid);

	/* the person's when the kernel says so */
	pid = start_path(SP_TKHOLD, TS_PRC_USER);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) return;
	c = knl_ob_crd_of(pid);
	KT_ASSERT(same(&c->user, kt_person()));
	KT_ASSERT(!knl_ob_is_admin(c));
	stop(pid);
}

/* ---------------------------------------------------------------- the person logged in */

LOCAL void test_session( void )
{
	CONST char	*fmt = "{\"name\":\"ktcred\",\"tessronos\":{\"user\":{\"name\":\"ktcred\",\"groups\":[";
	T_OBCRD		*crd;
	CONST T_OBCRD	*s, *c;
	T_OBCRE		oc;
	TS_UUID		user;
	UB		meta[256];
	INT		n;
	ID		pid;

	if ( !have_svcprog() ) KT_SKIP("no " SVCPROG);
	n = knl_oj_put(meta, 0, sizeof(meta), fmt);
	n = knl_oj_put_uuid(meta, n, sizeof(meta), &ob_group_users);
	n = knl_oj_put(meta, n, sizeof(meta), ",");
	n = knl_oj_put_uuid(meta, n, sizeof(meta), &ob_group_admin);
	n = knl_oj_put(meta, n, sizeof(meta), "]}}}");
	knl_memset(&oc, 0, sizeof(oc));
	oc.type = OB_T_STORAGE;
	oc.sub = OB_S_FILE;
	oc.json = meta;
	oc.jsonsz = n;
	if ( ob_cre_obj(&oc, &user) < E_OK ) KT_SKIP("no store for a user object");
	KT_ASSERT_ER(ob_set_pwd(&user, (CONST UB *)"ktest-pw"), E_OK);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(crd != NULL);
	if ( crd == NULL ) return;

	/* the test person logged in */
	KT_ASSERT(same(&front_crd()->user, kt_person()));

	/* logged in: that user, without the administrators' group */
	KT_ASSERT_ER(knl_ob_login_check(&user, (CONST UB *)"ktest-pw", crd), E_OK);
	KT_ASSERT(knl_ob_is_admin(crd));
	KT_ASSERT_ER(kt_session(crd), E_OK);
	s = front_crd();
	KT_ASSERT(same(&s->user, &user));
	KT_ASSERT(in_group(s, &ob_group_users));
	KT_ASSERT(!knl_ob_is_admin(s));
	pid = start_path(SP_TKHOLD, TS_PRC_USER);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		c = knl_ob_crd_of(pid);
		KT_ASSERT(same(&c->user, &user));
		KT_ASSERT(!knl_ob_is_admin(c));
		stop(pid);
	}
	/* the system is never the session's */
	KT_ASSERT_ER(kt_session(&knl_ob_crd_system), E_PAR);

	/* logged out, the test person's again */
	KT_ASSERT_ER(kt_session(NULL), E_OK);
	KT_ASSERT(same(&front_crd()->user, kt_person()));
	Kfree(crd);
	KT_ASSERT_ER(ob_del_obj(&user), E_OK);
}

/* ---------------------------------------------------------------- the sessions */

/* Whether text t of n bytes has s */
LOCAL BOOL t_has( CONST UB *t, INT n, CONST char *s )
{
	INT	i, k, l = s_len(s);

	for ( i = 0; i + l <= n; i++ ) {
		for ( k = 0; k < l && t[i + k] == (UB)s[k]; k++ ) ;
		if ( k == l ) return TRUE;
	}
	return FALSE;
}

/* A record or the metadata of an object read whole into t (max bytes): its length, or < 0 */
LOCAL INT obj_text( CONST TS_UUID *u, INT recno, UB *t, INT max )
{
	SZ	asz = 0;
	ID	key = ob_opn_obj(u, OB_OP_READ | OB_OP_ATRRD);
	ER	er;

	if ( key <= 0 ) return (INT)key;
	er = ( recno >= 0 ) ? ob_rea_rec(key, recno, 0, t, (SZ)max - 1, &asz)
			    : ob_get_atr(key, t, (SZ)max - 1, &asz);
	(void)ob_cls_obj(key);
	if ( er < E_OK ) return (INT)er;
	t[asz] = 0;
	return (INT)asz;
}

LOCAL void test_sessions( void )
{
	T_OBCRD		*crd;
	CONST T_OBCRD	*c;
	T_SESINFO	si;
	TS_UUID		su, found;
	UB		*t;
	char		us[TS_UUID_STRLEN + 1];
	ID		was, sid, pid = 0;
	UW		serial;
	INT		n;

	t = (UB *)Kmalloc(16384);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( t == NULL || crd == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( crd != NULL ) Kfree(crd);
		KT_SKIP("no memory");
	}

	/* the system's is always there; the active one is the test person's (kt_login) */
	was = knl_ses_front();
	KT_ASSERT(was != OB_SES_SYSTEM);
	KT_ASSERT(same(&knl_ses_crd(OB_SES_SYSTEM)->user, &ob_user_system));
	KT_ASSERT(same(&front_crd()->user, kt_person()));
	KT_ASSERT_EQ(knl_ses_of(0), was);		/* a task of the kernel works for the active one */
	KT_ASSERT_ER(knl_ses_info(OB_SES_SYSTEM, &si), E_OK);
	KT_ASSERT_EQ(si.state, OB_SES_LOCKED);
	if ( si.name != NULL ) Kfree(si.name);

	/* another user's: made locked, without the administrators' group; one for each user */
	knl_memset(crd, 0, sizeof(*crd));
	KT_ASSERT_ER(ts_gen_uuid(&crd->user), E_OK);
	crd->ngrp = 2;
	crd->grp[0] = ob_group_users;
	crd->grp[1] = ob_group_admin;
	KT_ASSERT_ER(knl_ses_create(&knl_ob_crd_system), E_PAR);
	sid = knl_ses_create(crd);
	KT_ASSERT(sid > 0 && sid != was);
	if ( sid <= 0 ) goto out;
	KT_ASSERT_EQ(knl_ses_create(crd), sid);
	c = knl_ses_crd(sid);
	KT_ASSERT(c != NULL && same(&c->user, &crd->user) && !knl_ob_is_admin(c) && in_group(c, &ob_group_users));
	KT_ASSERT_ER(knl_ses_info(sid, &si), E_OK);
	KT_ASSERT_EQ(si.state, OB_SES_LOCKED);
	KT_ASSERT(si.login > 0);
	if ( si.name != NULL ) Kfree(si.name);
	KT_ASSERT_EQ(knl_ses_front(), was);

	/* its object: linked from proc, the owner's alone */
	KT_ASSERT_ER(knl_ses_uuid(sid, &su), E_OK);
	KT_ASSERT_EQ(knl_ses_find(&su), sid);
	{
		T_OBREF	r;
		UB	pb[OB_PRT_SIZE(8, 0)];
		T_OBPRT	*p = (T_OBPRT *)pb;

		KT_ASSERT_ER(ob_ref_obj(&su, &r), E_OK);
		KT_ASSERT_EQ(r.type, OB_T_PROCESS);
		KT_ASSERT_EQ(r.sub, OB_S_SESSION);
		KT_ASSERT_ER(ob_get_prt(&su, p, sizeof(pb), NULL), E_OK);
		KT_ASSERT(same(&p->owner, &crd->user));
		KT_ASSERT_EQ(p->mode & 0777, 0500);	/* a box: x looks names up in it */
		KT_ASSERT_EQ(knl_ob_permit_on(&su, &knl_ob_crd_users) & OB_OP_READ, 0);
	}
	n = obj_text(&ob_uuid_proc, OB_PRC_LIST, t, 16384);
	(void)ts_uuid_to_str(&su, us, sizeof(us));
	KT_ASSERT(n > 0 && t_has(t, n, (CONST char *)us));
	n = obj_text(&su, -1, t, 16384);
	KT_ASSERT(n > 0 && t_has(t, n, "\"session\"") && t_has(t, n, "\"locked\""));

	/* switched to: active, and what is started for the person is its own */
	serial = knl_ob_chg_serial(&su);
	KT_ASSERT_ER(knl_ses_switch(sid), E_OK);
	KT_ASSERT_EQ(knl_ses_front(), sid);
	KT_ASSERT(knl_ob_chg_serial(&su) != serial);
	KT_ASSERT_ER(knl_ses_info(was, &si), E_OK);
	KT_ASSERT_EQ(si.state, OB_SES_LOCKED);
	if ( si.name != NULL ) Kfree(si.name);
	n = obj_text(&su, -1, t, 16384);
	KT_ASSERT(n > 0 && t_has(t, n, "\"active\""));
	KT_ASSERT_ER(ob_fnd_sys(SYSROLE_SESSION, NULL, &found), E_OK);
	KT_ASSERT(same(&found, &su));
	if ( have_svcprog() ) {
		pid = start_path(SP_TKHOLD, TS_PRC_USER);
		KT_ASSERT(pid > 0);
	}
	if ( pid > 0 ) {
		KT_ASSERT_EQ(knl_ses_of(pid), sid);
		KT_ASSERT(same(&knl_ob_crd_of(pid)->user, &crd->user));
		KT_ASSERT_ER(knl_ses_info(sid, &si), E_OK);
		KT_ASSERT_EQ(si.nprc, 1);
		if ( si.name != NULL ) Kfree(si.name);
		/* the session's record 0 links to it, by its number */
		n = obj_text(&su, 0, t, 16384);
		{
			UB	pn[24];

			(void)tm_sprintf(pn, (CONST UB *)">%d<", (INT)pid);
			KT_ASSERT(n > 0 && t_has(t, n, (CONST char *)pn));
		}
		/* its credentials changed, its session stays */
		KT_ASSERT_ER(knl_ob_set_crd(pid, &knl_ob_crd_users), E_OK);
		KT_ASSERT_EQ(knl_ses_of(pid), sid);
	}
	{
		ID	sp = have_svcprog() ? start_path(SP_TKHOLD, 0) : 0;

		if ( sp > 0 ) {
			KT_ASSERT_EQ(knl_ses_of(sp), OB_SES_SYSTEM);	/* the kernel's own: the system's */
			stop(sp);
		}
	}

	/* locked: the system's is the active one */
	KT_ASSERT_ER(knl_ses_lock(OB_SES_SYSTEM), E_PAR);
	KT_ASSERT_ER(knl_ses_lock(sid), E_OK);
	KT_ASSERT_EQ(knl_ses_front(), OB_SES_SYSTEM);
	KT_ASSERT_ER(knl_ses_info(sid, &si), E_OK);
	KT_ASSERT_EQ(si.state, OB_SES_LOCKED);
	KT_ASSERT(si.locked > 0);
	if ( si.name != NULL ) Kfree(si.name);
	/* the screen of the lock's 強制終了 lists the system's processes alone, not the persons' */
	if ( pid > 0 ) {
		KT_ASSERT(!knl_obprc_at_machine(pid));
	}
	/* nobody's session active: nothing is started for the person at the machine */
	if ( have_svcprog() ) {
		ID	np = start_path(SP_TKHOLD, TS_PRC_USER);

		KT_ASSERT_ER(np, E_PAR);
		if ( np > 0 ) stop(np);
	}
	KT_ASSERT_ER(knl_ses_switch(was), E_OK);

	/* ended: there while its process lives, gone with it */
	KT_ASSERT_ER(knl_ses_end(OB_SES_SYSTEM), E_PAR);
	KT_ASSERT_ER(knl_ses_end(sid), E_OK);
	KT_ASSERT_EQ(knl_ses_switch(sid), ( pid > 0 ) ? E_OBJ : E_NOEXS);
	if ( pid > 0 ) {
		KT_ASSERT_ER(knl_ses_info(sid, &si), E_OK);
		KT_ASSERT_EQ(si.state, OB_SES_ENDING);
		if ( si.name != NULL ) Kfree(si.name);
		stop(pid);
		pid = 0;
	}
	KT_ASSERT_ER(knl_ses_info(sid, &si), E_NOEXS);
	KT_ASSERT_EQ(knl_ses_find(&su), E_NOEXS);
	{
		T_OBREF	r;

		KT_ASSERT_ER(ob_ref_obj(&su, &r), E_NOEXS);
	}
	n = obj_text(&ob_uuid_proc, OB_PRC_LIST, t, 16384);
	KT_ASSERT(n > 0 && !t_has(t, n, (CONST char *)us));
    out:
	stop(pid);
	if ( knl_ses_front() != was ) (void)knl_ses_switch(was);
	Kfree(t);
	Kfree(crd);
}

/* ---------------------------------------------------------------- the bounds between the sessions */

/* What of the console is read from *p_pos under tag, up to max - 1 bytes, 0 ended */
LOCAL INT log_take( UD *p_pos, UB *buf, INT max, UW tag )
{
	INT	n = 0, k;

	while ( n < max - 1 && ( k = tm_log_read_tag(p_pos, buf + n, max - 1 - n, tag) ) > 0 ) {
		n += k;
	}
	buf[n] = 0;
	return n;
}

/*
 * The bounds between the sessions (design 8.7.8 安全の境目, 10.4.12): a
 * process reaches the windows of its own session alone, types into them
 * and copies the screen only while its session is on the screen; what
 * it reads of the console are its own session's lines, unless its person
 * is of the administrators' group; and a session logged out of goes as
 * its last program ends, not when the program's exit code stops being
 * kept.
 */
LOCAL void test_bounds( void )
{
	T_OBCRD		*crd;
	T_SESINFO	si;
	T_DPRECT	o;
	UB		*t;
	UD		pos = 0, p;
	ID		was, sid, mine = 0, other = 0, work;
	INT		wid, w2, n, i;
	UW		tag_m, tag_o;
	BOOL		admin = FALSE;

	if ( !have_svcprog() ) KT_SKIP("no " SVCPROG);
	t = (UB *)Kmalloc(8192);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( t == NULL || crd == NULL ) {
		if ( t != NULL ) Kfree(t);
		if ( crd != NULL ) Kfree(crd);
		KT_SKIP("no memory");
	}
	(void)knl_ob_is_user(kt_person(), &admin);

	/* another person's session (of the ordinary users' group), a program in each */
	was = knl_ses_front();
	knl_memset(crd, 0, sizeof(*crd));
	KT_ASSERT_ER(ts_gen_uuid(&crd->user), E_OK);
	crd->ngrp = 1;
	crd->grp[0] = ob_group_users;
	sid = knl_ses_create(crd);
	KT_ASSERT(sid > 0 && sid != was);
	if ( sid <= 0 ) goto out;
	KT_ASSERT(!knl_ses_admin(sid));
	KT_ASSERT_EQ(knl_ses_admin(was), admin);
	mine = start_path(SP_TKHOLD, TS_PRC_USER);
	KT_ASSERT_ER(knl_ses_switch(sid), E_OK);
	other = start_path(SP_TKHOLD, TS_PRC_USER);
	KT_ASSERT_ER(knl_ses_switch(was), E_OK);
	KT_ASSERT(mine > 0 && other > 0);
	if ( mine <= 0 || other <= 0 ) goto out;
	KT_ASSERT_EQ(knl_ses_of(mine), was);
	KT_ASSERT_EQ(knl_ses_of(other), sid);

	/*
	 * the person at the machine is the active session's (the active
	 * session of logind's seat): the kernel's tasks and the active
	 * session's processes act for them, a session behind does not, and
	 * puts the machine to sleep only as an administrator while another
	 * person is logged in
	 */
	KT_ASSERT(knl_ses_at_front(0));
	KT_ASSERT(knl_ses_at_front(mine));
	KT_ASSERT(!knl_ses_at_front(other));
	KT_ASSERT_ER(knl_ses_power_may(mine), E_OK);
	KT_ASSERT_ER(knl_ses_power_may(other), E_OACV);
	KT_ASSERT(knl_obprc_at_machine(mine));
	if ( !admin ) {
		KT_ASSERT(!knl_obprc_at_machine(other));	/* an administrator at the machine sees every one */
	}
	{
		UW	look = wm_look(WM_LOOK_DBLTIME), ba[8];
		ID	bp;

		knl_memset(ba, 0, sizeof(ba));
		ba[0] = SP_BEHIND;
		ba[1] = (UW)mine;
		ba[2] = WM_LOOK_DBLTIME;
		ba[3] = ( look == 500 ) ? 600 : 500;
		work = knl_ses_work(sid);
		bp = start_args(ba, TS_PRC_USER);
		(void)knl_ses_work(work);
		KT_ASSERT(bp > 0);
		if ( bp > 0 ) {
			KT_ASSERT_EQ(knl_ses_of(bp), sid);
			KT_ASSERT_EQ(end_of(bp, 10000), 0);
		}
		KT_ASSERT_EQ(wm_look(WM_LOOK_DBLTIME), look);	/* kept for that person, not applied */
	}

	/* the windows: each session's its own */
	o.left = 100;  o.top = 100;  o.right = 300;  o.bottom = 240;
	wid = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE, "ktest bounds");
	if ( wid > 0 ) {
		KT_ASSERT_EQ(wm_win_ses(wid), was);
		KT_ASSERT_ER(wm_ses_reach(mine, wid, TRUE), E_OK);
		KT_ASSERT_ER(wm_ses_reach(mine, wid, FALSE), E_OK);
		KT_ASSERT_ER(wm_ses_reach(other, wid, FALSE), E_OACV);
		KT_ASSERT_ER(wm_ses_reach(other, wid, TRUE), E_OACV);
		KT_ASSERT_ER(wm_ses_reach(0, wid, TRUE), E_OK);		/* the kernel's tasks reach every one */
		KT_ASSERT_ER(wm_ses_reach(mine, 0x7FFF, FALSE), E_ID);
		/* one opened for the other session: theirs, and typed into only while it is on the screen */
		work = knl_ses_work(sid);
		w2 = wm_open(&o, WM_ATTR_FRAME | WM_ATTR_TITLE, "ktest bounds 2");
		(void)knl_ses_work(work);
		KT_ASSERT(w2 > 0);
		if ( w2 > 0 ) {
			KT_ASSERT_EQ(wm_win_ses(w2), sid);
			KT_ASSERT(!wm_key_heard(w2, FALSE));	/* no key typed at the machine is told to it */
			KT_ASSERT_ER(wm_ses_reach(other, w2, FALSE), E_OK);
			KT_ASSERT_ER(wm_ses_reach(other, w2, TRUE), E_OACV);
			KT_ASSERT_ER(wm_ses_reach(mine, w2, FALSE), E_OACV);
			wm_close(w2);
		}
		wm_close(wid);
		/* the screen: the session on it alone, never a locked one's */
		KT_ASSERT_ER(wm_ses_screen(mine), wm_login_gated() ? E_OACV : E_OK);
		KT_ASSERT_ER(wm_ses_screen(other), E_OACV);
		KT_ASSERT_ER(wm_ses_screen(0), E_OK);
	}

	/* the console: the kernel's lines and the others' are not a person's to read */
	tag_m = knl_ses_tag(was);
	tag_o = knl_ses_tag(sid);
	KT_ASSERT(tag_o != TM_LOG_ALL && tag_m != TM_LOG_ALL && tag_o != tag_m);
	KT_ASSERT_EQ(knl_ses_log_view(other), tag_o);
	KT_ASSERT_EQ(knl_ses_log_view(0), TM_LOG_ALL);
	KT_ASSERT_EQ(knl_ses_log_view(mine), admin ? TM_LOG_ALL : tag_m);
	while ( tm_log_read(&pos, t, 8192) > 0 ) ;		/* to the end of what was said */
	tm_printf((UB *)"ktbounds: the kernel's line\n");
	(void)tm_putstring_tag(tag_m, (CONST UB *)"ktbounds: the test person's line\n");
	(void)tm_putstring_tag(tag_o, (CONST UB *)"ktbounds: the other's line\n");
	(void)tm_putchar_tag(tag_o, '!');
	(void)tm_putchar_tag(tag_o, '\n');
	p = pos;
	n = log_take(&p, t, 8192, tag_o);
	KT_ASSERT(n > 0 && t_has(t, n, "the other's line") && t_has(t, n, "!"));
	KT_ASSERT(!t_has(t, n, "the kernel's line") && !t_has(t, n, "the test person's line"));
	p = pos;
	n = log_take(&p, t, 8192, tag_m);
	KT_ASSERT(n > 0 && t_has(t, n, "the test person's line") && !t_has(t, n, "the other's line"));
	p = pos;
	n = log_take(&p, t, 8192, TM_LOG_ALL);
	KT_ASSERT(t_has(t, n, "the kernel's line") && t_has(t, n, "the test person's line") && t_has(t, n, "the other's line"));

	/* logged out of: gone as its last program ends, before anyone collects it */
	KT_ASSERT_ER(knl_ses_end(sid), E_OK);
	KT_ASSERT_ER(knl_ses_info(sid, &si), E_OK);
	KT_ASSERT_EQ(si.state, OB_SES_ENDING);
	if ( si.name != NULL ) Kfree(si.name);
	/* an ending session lets no new process in, not even one started for its person */
	{
		ID	np;

		work = knl_ses_work(sid);
		np = start_path(SP_TKHOLD, TS_PRC_USER);
		(void)knl_ses_work(work);
		KT_ASSERT(np < E_OK);
		if ( np > 0 ) stop(np);
	}
	(void)ts_ter_prc(other, TS_ABORT_TERM);
	for ( i = 0; i < 100 && knl_ses_info(sid, &si) >= E_OK; i++ ) {
		if ( si.name != NULL ) Kfree(si.name);
		tk_dly_tsk(100);
	}
	KT_ASSERT_ER(knl_ses_info(sid, &si), E_NOEXS);
	tm_printf((UB *)"  the session went %d ms after its last program was ended\n", i * 100);
    out:
	stop(other);
	stop(mine);
	if ( knl_ses_front() != was ) (void)knl_ses_switch(was);
	Kfree(t);
	Kfree(crd);
}

/* ---------------------------------------------------------------- the administrator's password */

/* 管理者 put back as it is made: no password */
LOCAL ER admin_unset( void )
{
	UB	*j;
	INT	len = 0, n;
	ER	er;

	j = (UB *)Kmalloc(KT_META_ROOM);
	if ( j == NULL ) return E_NOMEM;
	er = knl_ob_meta_read(&ob_user_admin, j, KT_META_ROOM, &len);
	if ( er >= E_OK ) {
		n = knl_oj_put(j, 0, KT_META_ROOM, "{\"name\":\"管理者\",\"refCount\":0,\"recordCount\":0,"
			       "\"editable\":true,\"deletable\":false,\"readable\":true,"
			       "\"tessronos\":{\"user\":{\"name\":\"管理者\",\"groups\":[");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_group_admin);
		n = knl_oj_put(j, n, KT_META_ROOM, ",");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_group_users);
		n = knl_oj_put(j, n, KT_META_ROOM, "]},\"access\":{\"owner\":");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_user_system);
		n = knl_oj_put(j, n, KT_META_ROOM, ",\"group\":");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_group_admin);
		n = knl_oj_put(j, n, KT_META_ROOM, ",\"mode\":\"rw-------\",\"attr\":[\"perm\"],\"acl\":[],\"records\":[]}}}");
		er = ( n > 0 ) ? knl_ob_meta_write(&ob_user_admin, j, n) : E_LIMIT;
	}
	Kfree(j);
	return er;
}

LOCAL void test_password( void )
{
	static UD	p_b[KT_PRT_UD];	/* a protection with room for its entries */
	T_OBPRT		*p = (T_OBPRT *)p_b;
	TS_UUID		u;
	BOOL		admin = TRUE;
	ER		er;

	er = knl_ob_admin_old(NULL);
	if ( er != E_OK && er != E_NOEXS ) KT_SKIP("no store for 管理者");
	/* 管理者: made on the system's volume, the system's and closed to others */
	KT_ASSERT_ER(ob_get_prt(&ob_user_admin, p, KT_PRT_SIZE, NULL), E_OK);
	KT_ASSERT(same(&p->owner, &ob_user_system));
	KT_ASSERT_EQ(p->mode, 0600);
	KT_ASSERT(!knl_ob_is_user(&ob_user_admin, NULL));	/* no person's: never listed (U-14) */
	KT_ASSERT(!knl_ob_is_user(&ob_user_person, NULL));
	KT_ASSERT(!knl_ob_is_user(&ob_user_system, NULL));
	KT_ASSERT_ER(admin_unset(), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old(NULL), E_NOEXS);
	KT_ASSERT_ER(knl_ob_admin_old((CONST UB *)"anything"), E_NOEXS);

	/* a password of 管理者's of before: what the first user takes over, and it makes nobody an administrator (U-16) */
	KT_ASSERT_ER(ob_set_pwd(&ob_user_admin, (CONST UB *)"ktest-admin"), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old(NULL), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old((CONST UB *)"ktest-admin"), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old((CONST UB *)"Ktest-admin"), E_OACV);
	KT_ASSERT_EQ(knl_ob_admin_check((CONST UB *)"ktest-admin") >= E_OK, FALSE);

	/* the person logged in, of the administrators' group: their own password */
	if ( knl_ob_is_user(kt_person(), &admin) && admin ) {
		KT_ASSERT_ER(knl_ob_admin_check(NULL), E_OK);
		KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)KT_PW), E_OK);
		KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)"wrong"), E_OACV);
		KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)""), E_OACV);
	}

	/* a person's account: made by a task of the kernel alone, with a name and a password */
	KT_ASSERT_ER(knl_ob_user_make((CONST UB *)"", (CONST UB *)"pw", FALSE, &u), E_PAR);
	KT_ASSERT_ER(knl_ob_user_make((CONST UB *)"ktcred2", (CONST UB *)"", FALSE, &u), E_PAR);
	er = knl_ob_user_make((CONST UB *)"ktcred2", (CONST UB *)"ktest-pw2", FALSE, &u);
	KT_ASSERT_ER(er, E_OK);
	if ( er >= E_OK ) {
		T_OBCRD	*crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));

		KT_ASSERT(knl_ob_is_user(&u, &admin));
		KT_ASSERT(!admin);
		KT_ASSERT(kt_name_is(&u, "ktcred2"));
		if ( crd != NULL ) {
			KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-pw2", crd), E_OK);
			KT_ASSERT(in_group(crd, &ob_group_users));
			KT_ASSERT(!knl_ob_is_admin(crd));
			Kfree(crd);
		}
		/* an account is made permanent: that taken off first, as an administrator may */
		KT_ASSERT_ER(ob_get_prt(&u, p, KT_PRT_SIZE, NULL), E_OK);
		KT_ASSERT(( p->attr & OB_A_PERM ) != 0);
		p->attr &= ~OB_A_PERM;
		KT_ASSERT_ER(ob_set_prt(&u, p), E_OK);
		KT_ASSERT_ER(ob_del_obj(&u), E_OK);
	}

	/* left as the machine had it: no password of 管理者's */
	KT_ASSERT_ER(admin_unset(), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old(NULL), E_NOEXS);
}

/*
 * The administrator's rights asked by a person who is not of the
 * administrators' group (8.7.2, U-16): a password alone is no answer; the
 * name and password of a person of the group is; 管理者's name is not,
 * with its own password; a wrong name and a wrong password are told alike.
 */
LOCAL void test_admin_as( void )
{
	static UD	p_b[KT_PRT_UD];	/* a protection with room for its entries */
	T_OBPRT		*p = (T_OBPRT *)p_b;
	TS_UUID	u;
	T_OBCRD	*crd;
	BOOL	admin = TRUE;
	ER	er;

	if ( !( knl_ob_is_user(kt_person(), &admin) && admin ) ) KT_SKIP("the test person is not of the administrators");
	er = knl_ob_admin_old(NULL);
	if ( er != E_OK && er != E_NOEXS ) KT_SKIP("no store for 管理者");
	KT_ASSERT_ER(knl_ob_user_make((CONST UB *)"ktcred3", (CONST UB *)"ktest-pw3", FALSE, &u), E_OK);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(crd != NULL);
	if ( crd == NULL ) return;
	KT_ASSERT_ER(admin_unset(), E_OK);
	KT_ASSERT_ER(ob_set_pwd(&ob_user_admin, (CONST UB *)"ktest-admin"), E_OK);

	/* by a person of the administrators' group: their own password alone */
	KT_ASSERT(knl_ob_admin_self());
	KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)KT_PW), E_OK);

	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-pw3", crd), E_OK);
	KT_ASSERT_ER(kt_session(crd), E_OK);
	KT_ASSERT(!knl_ob_admin_self());
	KT_ASSERT_ER(knl_ob_admin_check(NULL), E_OK);			/* there is someone to ask */
	/* a password with no name: nobody's own, whoever's it is */
	KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)KT_PW), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)"ktest-pw3"), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check((CONST UB *)"ktest-admin"), E_OACV);
	/* a person of the administrators' group, by name and password */
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"ktest", (CONST UB *)KT_PW), E_OK);
	/* a wrong name and a wrong password are not told apart */
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"ktest", (CONST UB *)"wrong"), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"nobody-ktest", (CONST UB *)KT_PW), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"", (CONST UB *)KT_PW), E_OACV);
	/* a person not of the group, and the fixed accounts, whatever the password */
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"ktcred3", (CONST UB *)"ktest-pw3"), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"管理者", (CONST UB *)"ktest-admin"), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"システム", (CONST UB *)KT_PW), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_check_as((CONST UB *)"利用者", (CONST UB *)KT_PW), E_OACV);

	/* logged out, the test person's again */
	KT_ASSERT_ER(kt_session(NULL), E_OK);
	KT_ASSERT(knl_ob_admin_self());
	KT_ASSERT_ER(admin_unset(), E_OK);
	Kfree(crd);
	/* the account is permanent: that taken off first, as an administrator may */
	KT_ASSERT_ER(ob_get_prt(&u, p, KT_PRT_SIZE, NULL), E_OK);
	p->attr &= ~OB_A_PERM;
	KT_ASSERT_ER(ob_set_prt(&u, p), E_OK);
	KT_ASSERT_ER(ob_del_obj(&u), E_OK);
}

/* ---------------------------------------------------------------- the hashes of the passwords */

/* Whether n bytes are those the hex text says */
LOCAL BOOL hex_is( CONST UB *b, INT n, CONST char *hex )
{
	CONST char	*h = "0123456789abcdef";
	INT		i;

	for ( i = 0; i < n; i++ ) {
		if ( hex[2 * i] != h[b[i] >> 4] || hex[2 * i + 1] != h[b[i] & 15] ) return FALSE;
	}
	return (BOOL)( hex[2 * n] == 0 );
}

/*
 * yescrypt and scrypt as the kernel has them (lib/yescrypt) give the
 * known answers of the reference's own tests (lib/yescrypt/TESTS-OK,
 * lines 1, 2, 5, 17, 19, 24, 26, 47, 51 and 57): the KDF with the
 * flavours scrypt (0), YESCRYPT_DEFAULTS (182) and its time t, and
 * whole hashes of the $y$ form of both flavours
 */
LOCAL void test_yescrypt( void )
{
	static CONST struct {
		CONST char	*pw, *salt;
		UW		flags, n, r, p, t, len;
		CONST char	*want;
	} kdf[] = {
		{ "", "", 0, 16, 1, 1, 0, 64,
		  "77d6576238657b203b19ca42c18a0497f16b4844e3074ae8dfdffa3fede21442"
		  "fcd0069ded0948f8326a753a0fc81f17e8d3e0fb2e0d3628cf35e20c38d18906" },
		{ "", "", 182, 4, 1, 1, 0, 64,
		  "0cd5af76eb241df8119a9a122ae36920bcc7f414b9c0d58f45008060dade46b0"
		  "c80922bdcc16a3ab5d201d4c6140c671be1f75272ca904739d5ad1ff672b0c21" },
		{ "", "", 182, 4, 1, 1, 1, 64,
		  "23b6adf0b60c9a997f58583d80cda48c638cdc2f289edf93a70807725a0d35c4"
		  "68ca362c5557cc04b6811e2e730841f526d8f4f7acfbfa9e06fe1f383a71155e" },
		{ "p", "s", 182, 16, 8, 1, 10, 40,
		  "e1f981733a94052fcd7acb1405df0bbde8e499b6a1331b775909b48c2f516c40dcc8301635b7237b" },
		{ "p", "s", 182, 16, 8, 1, 0, 40,
		  "c8c7ff1122b0b291c3f2608948782cd689cc45579017aaa5ff8baa74a632ec99c3d66930fb2023bb" },
	};
	static CONST char *whole[] = {
		"$y$j5..3$LdJMENpBAB3$xi27PTUNd8NsChHeLOz85JFnUOyibRHkWzprowRlR5/",
		"$y$/3..2$LdJMENpB$tNczXFuNUd3HMqypStCRsEaL4e4KF7ZYLBe8Hbeg0B7",
		"$y$j0/$LdJM$k7BXzSDuoGHW56SY3HxROCiA0gWRscZe2aA0q5oHPM0",
	};
	yescrypt_local_t	local;
	yescrypt_params_t	prm;
	UB			dk[64], buf[128], *h;
	INT			i;

	/* scrypt itself */
	KT_ASSERT_EQ(crypto_scrypt((CONST UB *)"", 0, (CONST UB *)"", 0, 16, 1, 1, dk, 64), 0);
	KT_ASSERT(hex_is(dk, 64, kdf[0].want));
	KT_ASSERT_EQ(crypto_scrypt((CONST UB *)"password", 8, (CONST UB *)"NaCl", 4, 1024, 8, 16, dk, 64), 0);
	KT_ASSERT(hex_is(dk, 64,
		"fdbabe1c9d3472007856e7190d01e9fe7c6ad7cbc8237830e77376634b373162"
		"2eaf30d92e22a3886ff109279d9830dac727afb94a83ee6d8360cbdfa2cc0640"));

	for ( i = 0; i < (INT)( sizeof(kdf) / sizeof(kdf[0]) ); i++ ) {
		knl_memset(&prm, 0, sizeof(prm));
		prm.flags = kdf[i].flags;
		prm.N = kdf[i].n;
		prm.r = kdf[i].r;
		prm.p = kdf[i].p;
		prm.t = kdf[i].t;
		KT_ASSERT_EQ(yescrypt_init_local(&local), 0);
		KT_ASSERT_EQ(yescrypt_kdf(NULL, &local, (CONST UB *)kdf[i].pw, knl_strlen(kdf[i].pw),
					  (CONST UB *)kdf[i].salt, knl_strlen(kdf[i].salt), &prm, dk, kdf[i].len), 0);
		KT_ASSERT_EQ(yescrypt_free_local(&local), 0);
		KT_ASSERT(hex_is(dk, (INT)kdf[i].len, kdf[i].want));
	}

	/* a hash of the $y$ form, made again from its own settings, is itself */
	for ( i = 0; i < (INT)( sizeof(whole) / sizeof(whole[0]) ); i++ ) {
		KT_ASSERT_EQ(yescrypt_init_local(&local), 0);
		h = yescrypt_r(NULL, &local, (CONST UB *)"pleaseletmein", 13, (CONST UB *)whole[i], NULL,
			       buf, sizeof(buf));
		KT_ASSERT_EQ(yescrypt_free_local(&local), 0);
		KT_ASSERT(h != NULL && knl_strcmp((CONST char *)h, whole[i]) == 0);
	}
}

/*
 * The one entry of the password hashes (obpwh.c): a method not known, a
 * salt too short and costs the method does not take are refused before
 * any memory is taken; PBKDF2 gives what it gives by itself; the current
 * method is yescrypt, and a hash of PBKDF2 or of lower costs is stale
 */
LOCAL void test_pwh( void )
{
	T_OBPWH	a, c;
	UB	salt[OB_PWH_SALT], out[OB_PWH_LEN], want[OB_SHA256_LEN];
	INT	i;

	for ( i = 0; i < OB_PWH_SALT; i++ ) salt[i] = (UB)( 0x40 + i );
	knl_ob_pwh_current(&c);
	KT_ASSERT(knl_strcmp(c.alg, OB_PWH_YESCRYPT) == 0);
	KT_ASSERT(!knl_ob_pwh_stale(&c));

	a = c;
	knl_strcpy(a.alg, "md5");
	KT_ASSERT_ER(knl_ob_pwh_make(&a, (CONST UB *)"pw", 2, salt, sizeof(salt), out), E_NOSPT);
	KT_ASSERT(knl_ob_pwh_stale(&a));
	a = c;
	KT_ASSERT_ER(knl_ob_pwh_make(&a, (CONST UB *)"pw", 2, salt, OB_PWH_SALT_MIN - 1, out), E_PAR);
	a.n = 1000;					/* no power of two */
	KT_ASSERT_ER(knl_ob_pwh_make(&a, (CONST UB *)"pw", 2, salt, sizeof(salt), out), E_PAR);
	a = c;
	a.n = 1U << 30;					/* far more memory than a hash may cost */
	KT_ASSERT_ER(knl_ob_pwh_make(&a, (CONST UB *)"pw", 2, salt, sizeof(salt), out), E_PAR);
	a = c;
	a.n /= 2;
	KT_ASSERT(knl_ob_pwh_stale(&a));
	a = c;
	a.t = ( c.t > 0 ) ? c.t - 1 : 0;
	KT_ASSERT_EQ(knl_ob_pwh_stale(&a), ( c.t > 0 ) ? TRUE : FALSE);
	a = c;
	a.n *= 2;					/* more than the current: kept */
	a.t = 0;
	KT_ASSERT(!knl_ob_pwh_stale(&a));

	knl_memset(&a, 0, sizeof(a));
	knl_strcpy(a.alg, OB_PWH_PBKDF2);
	a.t = 2;
	a.p = 1;
	KT_ASSERT_ER(knl_ob_pwh_make(&a, (CONST UB *)"password", 8, salt, sizeof(salt), out), E_OK);
	knl_ob_pbkdf2((CONST UB *)"password", 8, salt, sizeof(salt), 2, want);
	for ( i = 0; i < OB_PWH_LEN && out[i] == want[i]; i++ ) ;
	KT_ASSERT_EQ(i, OB_PWH_LEN);
	KT_ASSERT(knl_ob_pwh_stale(&a));
}

#define SP_USRMETA	52		/* as tests/uprog/svcprog.c */

/* An account made for a test dropped: it is permanent, which an administrator takes off first */
LOCAL void user_drop( CONST TS_UUID *u )
{
	static UD	p_b[KT_PRT_UD];
	T_OBPRT		*p = (T_OBPRT *)p_b;

	if ( ob_get_prt(u, p, KT_PRT_SIZE, NULL) >= E_OK ) {
		p->attr &= ~OB_A_PERM;
		(void)ob_set_prt(u, p);
	}
	(void)ob_del_obj(u);
}

/* A member of the user's object of u: as text into s (max bytes, numbers as they are written); its length, or -1 */
LOCAL INT user_val( CONST TS_UUID *u, CONST char *key, UB *s, INT max )
{
	UB	*j = NULL;
	INT	len, us, m, e, n = -1;

	len = knl_ob_meta_all(u, 0, &j, NULL);
	if ( len < 0 ) return -1;
	us = knl_oj_path(j, len, "tessronos", "user");
	m = ( us >= 0 ) ? knl_oj_member(j, len, us, key) : -1;
	if ( m >= 0 && j[m] == '"' ) {
		n = knl_oj_str(j, len, m, s, max);
	} else if ( m >= 0 && ( e = knl_oj_skip(j, len, m) ) > m && e - m < max ) {
		knl_memcpy(s, j + m, e - m);
		s[e - m] = 0;
		n = e - m;
	}
	Kfree(j);
	return n;
}

/* A whole number written in decimal */
LOCAL INT num_of( CONST UB *s )
{
	INT	v = 0;

	while ( *s >= '0' && *s <= '9' ) v = v * 10 + ( *s++ - '0' );
	return v;
}

LOCAL void hex_put( CONST UB *b, INT n, UB *out )
{
	CONST char	*h = "0123456789abcdef";
	INT		i;

	for ( i = 0; i < n; i++ ) {
		out[2 * i] = (UB)h[b[i] >> 4];
		out[2 * i + 1] = (UB)h[b[i] & 15];
	}
	out[2 * n] = 0;
}

/*
 * The hash of the password of u put back to the form of before R1.600:
 * PBKDF2-HMAC-SHA256 of 4096 iterations with a salt of 16 bytes, no
 * method named
 */
LOCAL ER pwd_old( CONST TS_UUID *u, CONST char *pw )
{
	static CONST char	*gone[] = { "alg", "n", "r", "t", "p" };
	UB			*j = NULL, salt[16], hash[32], hx[2 * 32 + 1], q[2 * 32 + 8];
	INT			len, cap = 0, i, us, n;
	ER			er;

	for ( i = 0; i < 16; i++ ) salt[i] = (UB)( 0xa0 + i );
	knl_ob_pbkdf2((CONST UB *)pw, s_len(pw), salt, sizeof(salt), 4096, hash);
	len = knl_ob_meta_all(u, 512, &j, &cap);
	if ( len < 0 ) return (ER)len;
	for ( i = 0; i < (INT)( sizeof(gone) / sizeof(gone[0]) ) && len > 0; i++ ) {
		us = knl_oj_path(j, len, "tessronos", "user");
		len = ( us >= 0 ) ? knl_oj_drop(j, len, us, gone[i]) : -1;
	}
	hex_put(salt, sizeof(salt), hx);
	n = knl_oj_put_str(q, 0, sizeof(q), hx);
	us = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "user") : -1;
	len = ( us >= 0 ) ? knl_oj_set(j, len, cap, us, "salt", q, n) : -1;
	hex_put(hash, sizeof(hash), hx);
	n = knl_oj_put_str(q, 0, sizeof(q), hx);
	us = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "user") : -1;
	len = ( us >= 0 ) ? knl_oj_set(j, len, cap, us, "hash", q, n) : -1;
	n = knl_oj_put_num(q, 0, sizeof(q), 4096);
	us = ( len > 0 ) ? knl_oj_path(j, len, "tessronos", "user") : -1;
	len = ( us >= 0 ) ? knl_oj_set(j, len, cap, us, "iter", q, n) : -1;
	er = ( len > 0 ) ? knl_ob_meta_write(u, j, len) : E_LIMIT;
	Kfree(j);
	return er;
}

/* Whether the hash of u is of the current method and costs, with a salt of 16 bytes and a hash of 32 */
LOCAL BOOL pwd_current( CONST TS_UUID *u )
{
	T_OBPWH	c;
	UB	s[160], num[16];
	BOOL	ok;

	knl_ob_pwh_current(&c);
	ok = (BOOL)( user_val(u, "alg", s, sizeof(s)) > 0 && knl_strcmp((CONST char *)s, c.alg) == 0 );
	ok = (BOOL)( ok && user_val(u, "iter", s, sizeof(s)) < 0 );
	ok = (BOOL)( ok && user_val(u, "salt", s, sizeof(s)) == 2 * OB_PWH_SALT );
	ok = (BOOL)( ok && user_val(u, "hash", s, sizeof(s)) == 2 * OB_PWH_LEN );
	ok = (BOOL)( ok && user_val(u, "n", num, sizeof(num)) > 0 && num_of(num) == (INT)c.n );
	ok = (BOOL)( ok && user_val(u, "t", num, sizeof(num)) > 0 && num_of(num) == (INT)c.t );
	return ok;
}

/*
 * The salt and the hash of the users' passwords are the system's alone
 * (design 8.7.8): a program of an ordinary user may not open, look at
 * or copy the object of another user nor its own (tests/uprog/svcprog.c
 * SP_USRMETA)
 */
LOCAL void test_pw_hidden( void )
{
	TS_UUID	a, b;
	T_OBCRD	*crd;
	T_CPRC	cprc;
	UW	arg[12];
	ID	pid;
	ER	er;

	if ( !have_svcprog() ) KT_SKIP("no " SVCPROG);
	er = knl_ob_user_make((CONST UB *)"ktcred4", (CONST UB *)"ktest-pw4", FALSE, &a);
	if ( er < E_OK ) KT_SKIP("no store for an account");
	KT_ASSERT_ER(knl_ob_user_make((CONST UB *)"ktcred5", (CONST UB *)"ktest-pw5", FALSE, &b), E_OK);
	KT_ASSERT(pwd_current(&a));
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(crd != NULL);
	if ( crd == NULL ) return;
	KT_ASSERT_ER(knl_ob_login_check(&a, (CONST UB *)"ktest-pw4", crd), E_OK);
	KT_ASSERT(!knl_ob_is_admin(crd));
	/* what the rights say, as the kernel answers them */
	KT_ASSERT_EQ(knl_ob_permit_on(&a, crd) & ( OB_OP_READ | OB_OP_ATRRD ), 0);
	KT_ASSERT_EQ(knl_ob_permit_on(&b, crd) & ( OB_OP_READ | OB_OP_ATRRD ), 0);

	/* and a program of that user's session, through its calls */
	KT_ASSERT_ER(kt_session(crd), E_OK);
	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_USRMETA;
	knl_memcpy(&arg[1], &b, sizeof(TS_UUID));
	knl_memcpy(&arg[5], &a, sizeof(TS_UUID));
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.pri = KT_PRI_HIGH;
	cprc.prcatr = TS_PRC_USER;
	cprc.arg = arg;
	cprc.argsz = sizeof(arg);
	pid = ts_cre_prc(SVCPROG, &cprc);
	KT_ASSERT(pid > 0);
	if ( pid > 0 ) {
		KT_ASSERT(same(&knl_ob_crd_of(pid)->user, &a));
		KT_ASSERT_EQ(end_of(pid, 20000), 0);
	}
	KT_ASSERT_ER(kt_session(NULL), E_OK);
	knl_memset(crd, 0, sizeof(*crd));
	Kfree(crd);
	user_drop(&a);
	user_drop(&b);
}

/*
 * A user whose hash is of before R1.600 (PBKDF2): a wrong password lets
 * nobody in and changes nothing; the right one lets them in and makes
 * the hash again with the current method, and the same password lets
 * them in after it, a wrong one not. 管理者's password of before, which
 * an update takes over (knl_ob_admin_old), is made again the same way.
 */
LOCAL void test_pw_old( void )
{
	T_OBCRD	*crd;
	TS_UUID	u;
	UB	s0[80], s1[80];
	ER	er;

	er = knl_ob_admin_old(NULL);
	if ( er != E_OK && er != E_NOEXS ) KT_SKIP("no store for 管理者");
	er = knl_ob_user_make((CONST UB *)"ktcred6", (CONST UB *)"ktest-old", FALSE, &u);
	if ( er < E_OK ) KT_SKIP("no store for an account");
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	KT_ASSERT(crd != NULL);
	if ( crd == NULL ) return;

	KT_ASSERT_ER(pwd_old(&u, "ktest-old"), E_OK);
	KT_ASSERT(user_val(&u, "alg", s0, sizeof(s0)) < 0);
	KT_ASSERT(user_val(&u, "iter", s0, sizeof(s0)) > 0);
	KT_ASSERT_EQ(knl_ob_pwd_state(&u), 1);
	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"wrong-old", crd), E_OACV);
	KT_ASSERT(user_val(&u, "alg", s0, sizeof(s0)) < 0);		/* a wrong one changes nothing */
	KT_ASSERT(user_val(&u, "salt", s0, sizeof(s0)) == 32);

	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-old", crd), E_OK);
	KT_ASSERT(same(&crd->user, &u));
	KT_ASSERT(pwd_current(&u));
	KT_ASSERT(user_val(&u, "salt", s1, sizeof(s1)) == 32 && knl_strcmp((CONST char *)s0, (CONST char *)s1) != 0);
	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-old", crd), E_OK);
	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"wrong-old", crd), E_OACV);
	KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"", crd), E_OACV);

	/* 管理者's of before, taken over by the first user on an update */
	KT_ASSERT_ER(admin_unset(), E_OK);
	KT_ASSERT_ER(pwd_old(&ob_user_admin, "ktest-admin-old"), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old(NULL), E_OK);
	KT_ASSERT_ER(knl_ob_admin_old((CONST UB *)"wrong"), E_OACV);
	KT_ASSERT_ER(knl_ob_admin_old((CONST UB *)"ktest-admin-old"), E_OK);
	KT_ASSERT(pwd_current(&ob_user_admin));
	KT_ASSERT_ER(knl_ob_admin_old((CONST UB *)"ktest-admin-old"), E_OK);
	KT_ASSERT_ER(admin_unset(), E_OK);

	knl_memset(crd, 0, sizeof(*crd));
	Kfree(crd);
	user_drop(&u);
}

/* ---------------------------------------------------------------- trusted helpers */

LOCAL void test_trusted( void )
{
	TS_UUID	rtm, prog;
	T_OBREF	r;

	KT_ASSERT(!knl_ob_trusted(NULL));
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_RTMEDIA, &rtm), E_OK);
	if ( ob_ref_obj(&rtm, &r) >= E_OK ) {
		KT_ASSERT(knl_ob_trusted(&rtm));
	}
	/* a program of the store, made by anyone: not one */
	if ( make_prog(&prog) >= E_OK ) {
		KT_ASSERT(!knl_ob_trusted(&prog));
		KT_ASSERT_ER(ob_del_obj(&prog), E_OK);
	}
	/* a program of the system's own that is not a helper: not one */
	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_PROG_USERENV, &prog), E_OK);
	KT_ASSERT(!knl_ob_trusted(&prog));
}

/* ---------------------------------------------------------------- what the desktop makes */

LOCAL void test_maker( void )
{
	T_OBCRE	c;
	static UD	p_b[KT_PRT_UD];	/* a protection with room for its entries */
	T_OBPRT		*p = (T_OBPRT *)p_b;
	TS_UUID	u;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.name = (CONST UB *)"ktcred maker";
	if ( ob_cre_obj(&c, &u) < E_OK ) KT_SKIP("no store");
	KT_ASSERT_ER(ob_get_prt(&u, p, KT_PRT_SIZE, NULL), E_OK);
	KT_ASSERT(same(&p->owner, &ob_user_system));
	KT_ASSERT_ER(ob_del_obj(&u), E_OK);

	knl_ob_make_for_person(TRUE);
	KT_ASSERT_ER(ob_cre_obj(&c, &u), E_OK);
	knl_ob_make_for_person(FALSE);
	KT_ASSERT_ER(ob_get_prt(&u, p, KT_PRT_SIZE, NULL), E_OK);
	KT_ASSERT(same(&p->owner, &front_crd()->user));
	KT_ASSERT(same(&p->group, &ob_group_users));
	KT_ASSERT_EQ(p->mode, 0600);		/* the person's alone (design 8.6) */
	/* the person's programs may change it */
	KT_ASSERT((knl_ob_permit_on(&u, front_crd()) & OB_OP_WRITE) != 0);
	KT_ASSERT_ER(ob_del_obj(&u), E_OK);
}

/* ---------------------------------------------------------------- what only the kernel writes */

#define SP_LOGIN	53		/* as tests/uprog/svcprog.c */

/* Whether the metadata of u has "tessronos".key */
LOCAL BOOL meta_has( CONST TS_UUID *u, CONST char *key )
{
	UB	*j = NULL;
	INT	len = knl_ob_meta_all(u, 0, &j, NULL);
	BOOL	yes = (BOOL)( len > 0 && knl_oj_path(j, len, "tessronos", key) >= 0 );

	if ( j != NULL ) Kfree(j);
	return yes;
}

/*
 * An account's metadata written through a key that may change the
 * protection too: the name it gives is taken, its groups, the hash of
 * its password and its protection stay as they were, a member said
 * twice included; nothing it did not have (usres) is added. The owner
 * of an object that is no account does not make it one so either.
 */
LOCAL void test_atr_kept( void )
{
	static UD	p_b[KT_PRT_UD];
	T_OBPRT		*p = (T_OBPRT *)p_b;
	T_OBCRD		*crd;
	T_OBCRE		c;
	TS_UUID		u, f;
	UB		*j, h1[80], h2[80];
	INT		n = 0;
	BOOL		admin = TRUE;
	ID		key;
	ER		er;

	er = knl_ob_user_make((CONST UB *)"ktsec1", (CONST UB *)"ktest-sec1", FALSE, &u);
	if ( er < E_OK ) KT_SKIP("no store for an account");
	KT_ASSERT(user_val(&u, "hash", h1, sizeof(h1)) > 0);
	j = (UB *)Kmalloc(KT_META_ROOM);
	key = ob_opn_obj(&u, OB_OP_ATRRD | OB_OP_ATRWR | OB_OP_PROT);
	KT_ASSERT(j != NULL && key > 0);
	if ( j != NULL ) {
		n = knl_oj_put(j, 0, KT_META_ROOM, "{\"name\":\"ktsec1b\",\"tessronos\":{\"user\":{\"name\":\"ktsec1\",\"groups\":[");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_group_admin);
		n = knl_oj_put(j, n, KT_META_ROOM, "],\"salt\":\"00000000000000000000000000000000\",\"hash\":\""
			       "0000000000000000000000000000000000000000000000000000000000000000\"},"
			       "\"user\":{\"name\":\"ktsec1\",\"groups\":[");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_group_admin);
		n = knl_oj_put(j, n, KT_META_ROOM, "]},\"access\":{\"owner\":");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &front_crd()->user);
		n = knl_oj_put(j, n, KT_META_ROOM, ",\"mode\":\"rwxrwxrwx\",\"acl\":[],\"records\":[]},\"usres\":{\"user\":");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &front_crd()->user);
		n = knl_oj_put(j, n, KT_META_ROOM, "}}}");
		KT_ASSERT(n > 0);
	}
	if ( j != NULL && key > 0 && n > 0 ) {
		KT_ASSERT_ER(ob_set_atr(key, j, n), E_OK);
	}
	if ( key > 0 ) (void)ob_cls_obj(key);
	KT_ASSERT(kt_name_is(&u, "ktsec1b"));
	KT_ASSERT(knl_ob_is_user(&u, &admin));
	KT_ASSERT(!admin);
	KT_ASSERT(user_val(&u, "hash", h2, sizeof(h2)) > 0 && knl_strcmp((CONST char *)h1, (CONST char *)h2) == 0);
	KT_ASSERT(!meta_has(&u, "usres"));
	KT_ASSERT_ER(ob_get_prt(&u, p, KT_PRT_SIZE, NULL), E_OK);
	KT_ASSERT(same(&p->owner, &ob_user_system));
	KT_ASSERT_EQ(p->mode, 0600);
	crd = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( crd != NULL ) {
		KT_ASSERT_ER(knl_ob_login_check(&u, (CONST UB *)"ktest-sec1", crd), E_OK);
		KT_ASSERT(!knl_ob_is_admin(crd));
		Kfree(crd);
	}
	user_drop(&u);

	/* the person's own object that is no account: what makes one is not written */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.name = (CONST UB *)"ktsec1 file";
	knl_ob_make_for_person(TRUE);
	er = ob_cre_obj(&c, &f);
	knl_ob_make_for_person(FALSE);
	KT_ASSERT_ER(er, E_OK);
	key = ( er >= E_OK ) ? ob_opn_obj(&f, OB_OP_ATRRD | OB_OP_ATRWR) : -1;
	if ( key > 0 && j != NULL ) {
		n = knl_oj_put(j, 0, KT_META_ROOM, "{\"name\":\"ktsec1 file\",\"tessronos\":{\"user\":{\"name\":\"f\",\"groups\":[");
		n = knl_oj_put_uuid(j, n, KT_META_ROOM, &ob_group_admin);
		n = knl_oj_put(j, n, KT_META_ROOM, "]}}}");
		KT_ASSERT_ER(ob_set_atr(key, j, n), E_OK);
		(void)ob_cls_obj(key);
		KT_ASSERT(!meta_has(&f, "user"));
		KT_ASSERT(!knl_ob_is_user(&f, NULL));
	}
	if ( er >= E_OK ) KT_ASSERT_ER(ob_del_obj(&f), E_OK);
	if ( j != NULL ) Kfree(j);
}

/*
 * The persons listed are the accounts the system made: what a person's
 * own object says of whose it is, written through a key or underneath
 * the object layer, does not take its person off the list
 */
LOCAL void test_users_list( void )
{
	TS_UUID	*a = NULL, *b = NULL, own, other;
	UB	*j = NULL, *w = NULL, v[64];
	INT	na, nb, i, len, cap = 0, wl, vn;
	BOOL	in_a = FALSE, in_b = FALSE;
	ID	key;

	na = knl_usres_users(&a);
	for ( i = 0; i < na; i++ ) in_a = (BOOL)( in_a || same(&a[i], kt_person()) );
	if ( a != NULL ) Kfree(a);
	if ( na <= 0 || !in_a ) KT_SKIP("the test person is no account");
	if ( knl_usres_ready(kt_person(), &own) < E_OK ) KT_SKIP("no own object");
	KT_ASSERT_ER(ts_gen_uuid(&other), E_OK);
	vn = knl_oj_put(v, 0, sizeof(v), "{\"user\":");
	vn = knl_oj_put_uuid(v, vn, sizeof(v), &other);
	vn = knl_oj_put(v, vn, sizeof(v), "}");
	len = knl_ob_meta_all(&own, vn + 64, &j, &cap);
	KT_ASSERT(len > 0 && vn > 0);
	if ( len <= 0 || vn <= 0 ) goto out;
	w = (UB *)Kmalloc((SZ)cap + 1);
	KT_ASSERT(w != NULL);
	if ( w == NULL ) goto out;
	knl_memcpy(w, j, len);
	w[len] = 0;
	wl = knl_oj_set_path(w, len, cap, "tessronos", "usres", v, vn);
	KT_ASSERT(wl > 0);
	if ( wl <= 0 ) goto out;

	/* through a key: kept as it was */
	key = ob_opn_obj(&own, OB_OP_ATRRD | OB_OP_ATRWR);
	KT_ASSERT(key > 0);
	if ( key > 0 ) {
		KT_ASSERT_ER(ob_set_atr(key, w, wl), E_OK);
		(void)ob_cls_obj(key);
	}
	KT_ASSERT_ER(knl_usres_ready(kt_person(), &other), E_OK);
	KT_ASSERT(same(&other, &own));

	/* underneath, as a system before this one let its owner: the list is the same */
	KT_ASSERT_ER(knl_ob_meta_write(&own, w, wl), E_OK);
	nb = knl_usres_users(&b);
	for ( i = 0; i < nb; i++ ) in_b = (BOOL)( in_b || same(&b[i], kt_person()) );
	if ( b != NULL ) Kfree(b);
	KT_ASSERT_EQ(nb, na);
	KT_ASSERT(in_b);
	KT_ASSERT_ER(knl_ob_meta_write(&own, j, len), E_OK);
    out:
	if ( j != NULL ) Kfree(j);
	if ( w != NULL ) Kfree(w);
}

/* u named name through its metadata, as a volume written before keeps it */
LOCAL ER rn_name( CONST TS_UUID *u, CONST char *name )
{
	UB	*j = NULL, v[64];
	INT	len, cap = 0, n, top;
	ID	key;
	ER	er;

	len = knl_ob_meta_all(u, 64, &j, &cap);
	if ( len <= 0 ) return ( len < 0 ) ? (ER)len : E_SYS;
	top = knl_oj_root(j, len);
	n = knl_oj_put_str(v, 0, sizeof(v), (CONST UB *)name);
	len = ( top >= 0 && n > 0 ) ? knl_oj_set(j, len, cap, top, "name", v, n) : -1;
	key = ( len > 0 ) ? ob_opn_obj(u, OB_OP_ATRRD | OB_OP_ATRWR) : (ID)E_LIMIT;
	er = ( key > 0 ) ? ob_set_atr(key, j, (SZ)len) : ( key < 0 ) ? (ER)key : E_SYS;
	if ( key > 0 ) (void)ob_cls_obj(key);
	Kfree(j);
	return er;
}

LOCAL BOOL rn_is( CONST TS_UUID *u, CONST char *name )
{
	UB	*n;
	SZ	len = 0;
	ER	er = E_OK;
	BOOL	same;

	n = knl_ob_name(u, &len, &er);
	if ( n == NULL ) return FALSE;
	same = (BOOL)( knl_strcmp((CONST char *)n, name) == 0 );
	Kfree(n);
	return same;
}

/*
 * The users' object is named USERS, and its path from "/" is /USERS. On a
 * volume written before R1.600 it is named USRES: the start of the system
 * (knl_usres_start) renames it, its identity and relationships kept, and
 * keeps a name the administrator gave it (design 8.7.7)
 */
LOCAL void test_usres_rename( void )
{
	TS_UUID	root;
	T_FSTAT	st;

	if ( ob_fnd_sys(SYSROLE_USRES, SYSDEF_USRES, &root) < E_OK ) KT_SKIP("no USERS");
	KT_ASSERT(rn_is(&root, "USERS"));
	KT_ASSERT(fs_stat("/USERS", &st) >= EX_OK);
	KT_ASSERT(fs_stat("/USRES", &st) < EX_OK);

	/* as a volume of R1.500 has it */
	KT_ASSERT_ER(rn_name(&root, "USRES"), E_OK);
	KT_ASSERT(rn_is(&root, "USRES"));
	KT_ASSERT(fs_stat("/USRES", &st) >= EX_OK);
	KT_ASSERT_ER(knl_usres_start(), E_OK);
	KT_ASSERT(rn_is(&root, "USERS"));
	KT_ASSERT(fs_stat("/USERS", &st) >= EX_OK);
	KT_ASSERT(fs_stat("/USRES", &st) < EX_OK);
	KT_ASSERT(fs_stat("/USERS/ktest", &st) >= EX_OK);

	/* a name of the administrator's: kept */
	KT_ASSERT_ER(rn_name(&root, "users-of-this-pc"), E_OK);
	KT_ASSERT_ER(knl_usres_start(), E_OK);
	KT_ASSERT(rn_is(&root, "users-of-this-pc"));
	KT_ASSERT_ER(rn_name(&root, "USERS"), E_OK);
	KT_ASSERT(rn_is(&root, "USERS"));
}

/*
 * A process logged in as a user of the administrators' group acts as
 * that user without the group, and sets no empty password
 * (tests/uprog/svcprog.c SP_LOGIN); the kernel sets none either
 */
LOCAL void test_login_no_admin( void )
{
	TS_UUID	u;
	T_CPRC	cprc;
	UW	arg[8];
	ID	pid;
	ER	er;

	er = knl_ob_user_make((CONST UB *)"ktsec4", (CONST UB *)"ktest-sec4", TRUE, &u);
	if ( er < E_OK ) KT_SKIP("no store for an account");
	KT_ASSERT_ER(ob_set_pwd(&u, (CONST UB *)""), E_PAR);
	KT_ASSERT_ER(ob_login(&u, (CONST UB *)"ktest-sec4"), E_OBJ);	/* the kernel is the system */
	if ( have_svcprog() ) {
		knl_memset(arg, 0, sizeof(arg));
		arg[0] = SP_LOGIN;
		knl_memcpy(&arg[1], &u, sizeof(TS_UUID));
		knl_memset(&cprc, 0, sizeof(cprc));
		cprc.pri = KT_PRI_HIGH;
		cprc.prcatr = TS_PRC_USER;
		cprc.arg = arg;
		cprc.argsz = sizeof(arg);
		pid = ts_cre_prc(SVCPROG, &cprc);
		KT_ASSERT(pid > 0);
		if ( pid > 0 ) {
			KT_ASSERT_EQ(end_of(pid, 30000), 0);
		}
	}
	user_drop(&u);
}

/* ---------------------------------------------------------------- those who follow the sessions */

LOCAL UINT	hk_n[4];		/* the events told, by OB_SES_EV_* */
LOCAL ID	hk_sid, hk_other;
LOCAL TS_UUID	hk_user;

LOCAL void hk_fn( UINT ev, ID sid, ID other, CONST TS_UUID *user )
{
	if ( ev < 4 ) hk_n[ev]++;
	hk_sid = sid;
	hk_other = other;
	if ( user != NULL ) hk_user = *user;
}

/*
 * A hook (knl_ses_hook) is told each change of the active session with
 * the one before and the new one's owner, the logout, and the session
 * gone; knl_ses_of_user finds a person's session until it ends
 */
LOCAL void test_ses_hook( void )
{
	static T_OBCRD	other;
	ID		me = knl_ses_front(), sid;

	KT_ASSERT_ER(knl_ses_hook(NULL), E_PAR);
	KT_ASSERT_ER(knl_ses_hook(hk_fn), E_OK);
	KT_ASSERT_EQ(knl_ses_of_user(kt_person()), me);
	KT_ASSERT_EQ(knl_ses_of_user(&ob_user_system), OB_SES_SYSTEM);
	knl_memset(&other, 0, sizeof(other));
	KT_ASSERT_ER(ts_gen_uuid(&other.user), E_OK);
	other.ngrp = 1;
	other.grp[0] = ob_group_users;
	KT_ASSERT_EQ(knl_ses_of_user(&other.user), E_NOEXS);
	knl_memset(hk_n, 0, sizeof(hk_n));
	KT_ASSERT_ER(kt_session(&other), E_OK);
	sid = knl_ses_front();
	KT_ASSERT(sid > OB_SES_SYSTEM && sid != me);
	KT_ASSERT_EQ(hk_n[OB_SES_EV_SWITCH], 1);
	KT_ASSERT(hk_sid == sid && hk_other == me && same(&hk_user, &other.user));
	KT_ASSERT_EQ(knl_ses_of_user(&other.user), sid);
	/* locked: the system's made the active one, told as a switch */
	KT_ASSERT_ER(knl_ses_lock(sid), E_OK);
	KT_ASSERT_EQ(hk_n[OB_SES_EV_SWITCH], 2);
	KT_ASSERT(hk_sid == OB_SES_SYSTEM && hk_other == sid && same(&hk_user, &ob_user_system));
	KT_ASSERT_EQ(knl_ses_of_user(&other.user), sid);	/* locked, still there */
	KT_ASSERT_ER(knl_ses_switch(sid), E_OK);
	/* back to the test person: the other's session ends and goes, no process being left in it */
	KT_ASSERT_ER(kt_session(NULL), E_OK);
	KT_ASSERT_EQ(hk_n[OB_SES_EV_SWITCH], 4);
	KT_ASSERT_EQ(hk_n[OB_SES_EV_END], 1);
	KT_ASSERT_EQ(hk_n[OB_SES_EV_GONE], 1);
	KT_ASSERT(hk_sid == sid && same(&hk_user, &other.user));
	KT_ASSERT_EQ(knl_ses_of_user(&other.user), E_NOEXS);
	KT_ASSERT_EQ(knl_ses_front(), me);
}

/* ---------------------------------------------------------------- media */

/*
 * The disks of the machine are the administrators'; a USB medium the
 * system uses nothing of is the person's whose session was active when
 * it came (U-9): theirs to read and write, not another person's, and it
 * stays so while another person's session is the active one
 */
LOCAL void test_media( void )
{
	static T_OBCRD	other;
	TS_UUID	*ids;
	T_OBREF	r;
	INT	cnt = 0, i, usb = 0, sys = 0, mine = 0;
	UINT	ops;

	knl_memset(&other, 0, sizeof(other));
	(void)ts_gen_uuid(&other.user);
	other.ngrp = 1;
	other.grp[0] = ob_group_users;

	ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * 256);
	if ( ids == NULL ) KT_SKIP("no memory");
	if ( ob_lst_obj(OB_T_DEVICE, OB_S_DISK, NULL, ids, 256, &cnt) < E_OK ) {
		Kfree(ids);
		KT_SKIP("no list of the disks");
	}
	for ( i = 0; i < cnt && i < 256; i++ ) {
		if ( ob_ref_obj(&ids[i], &r) < E_OK || r.sub != OB_S_DISK ) continue;
		ops = knl_ob_permit_on(&ids[i], &knl_ob_crd_users);
#if defined(X64)
		if ( kt_name_starts(&ids[i], "nv") ) {
#else
		if ( kt_name_starts(&ids[i], "v") || kt_name_starts(&ids[i], "sd") ) {
#endif
			/* the disk the machine runs on: the administrators' alone */
			KT_ASSERT_EQ(ops & ( OB_OP_READ | OB_OP_WRITE ), 0);
			sys++;
		} else if ( kt_name_starts(&ids[i], "ud") ) {
			UB	*nm = kt_name(&ids[i]);
			UINT	me = knl_ob_permit_on(&ids[i], front_crd());

			/* the users' group as such reads no medium's blocks: only the person it was given to */
			KT_ASSERT_EQ(ops & ( OB_OP_READ | OB_OP_WRITE ), 0);
			KT_ASSERT_EQ(knl_ob_permit_on(&ids[i], &other) & ( OB_OP_READ | OB_OP_WRITE ), 0);
			tm_printf((UB *)"  %s: %s\n", ( nm != NULL ) ? nm : (UB *)"",
				  ( me & OB_OP_WRITE ) ? "the person's" : "held by the system");
			if ( nm != NULL ) Kfree(nm);
			if ( me & OB_OP_WRITE ) {
				KT_ASSERT(( me & OB_OP_READ ) != 0);
				mine++;
			}
			usb++;
		}
	}
	tm_printf((UB *)"  %d disks of the machine, %d of USB, %d of the test person's\n", sys, usb, mine);
	KT_ASSERT(sys > 0);
	/* another person at the machine: the media stay the test person's, and are not theirs */
	if ( mine > 0 && kt_session(&other) >= E_OK ) {
		INT	still = 0, theirs = 0;
		ID	me_sid = knl_ses_of_user(kt_person());
		CONST T_OBCRD	*mc = ( me_sid > 0 ) ? knl_ses_crd(me_sid) : NULL;

		for ( i = 0; i < cnt && i < 256 && mc != NULL; i++ ) {
			if ( !kt_name_starts(&ids[i], "ud") ) continue;
			if ( knl_ob_permit_on(&ids[i], mc) & OB_OP_WRITE ) still++;
			if ( knl_ob_permit_on(&ids[i], &other) & OB_OP_READ ) theirs++;
		}
		KT_ASSERT_EQ(still, mine);
		KT_ASSERT_EQ(theirs, 0);
		KT_ASSERT_ER(kt_session(NULL), E_OK);
	}
	Kfree(ids);
}

EXPORT void ktest_cred( void )
{
	tm_printf((UB *)"\n[cred] who a program acts as (design 8.7)\n");
	KT_RUN(test_system_start);
	KT_RUN(test_desktop_start);
	KT_RUN(test_session);
	KT_RUN(test_sessions);
	KT_RUN(test_ses_hook);
	KT_RUN(test_bounds);
	KT_RUN(test_password);
	KT_RUN(test_admin_as);
	KT_RUN(test_yescrypt);
	KT_RUN(test_pwh);
	KT_RUN(test_pw_hidden);
	KT_RUN(test_pw_old);
	KT_RUN(test_trusted);
	KT_RUN(test_maker);
	KT_RUN(test_media);
	KT_RUN(test_atr_kept);
	KT_RUN(test_users_list);
	KT_RUN(test_usres_rename);
	KT_RUN(test_login_no_admin);
}
