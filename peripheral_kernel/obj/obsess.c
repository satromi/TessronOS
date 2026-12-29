/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obsess.c
 *	The sessions: the people at the machine, and which processes are
 *	whose (design 8.7.8)
 *
 *	A session is what one person uses at the machine from the login to
 *	the logout: the screen, the input and the processes. Session 0 is
 *	the system's -- the kernel's tasks, the processes it starts as the
 *	system, the screens of the login and the lock -- and is always
 *	there. The others are the users' sessions, one at most for each
 *	user. One of them at a time, or the system's when none is, is the
 *	active session: the one on the screen that gets the input.
 *
 *	The table has no fixed bound: it grows by doubling when a session is
 *	made and no slot is free, and whether one more can be made is judged
 *	by the free memory at the login (CNF_SES_MIN_FREE). A session's
 *	number is used again once the session is gone; its UUID, made new
 *	(by the clock, v7) for each session, never is, so that a link to a
 *	session that is gone never reaches someone else's.
 *
 *	Every process belongs to one session: one the kernel starts as the
 *	system to the system's, one the kernel starts for the person at the
 *	machine (TS_PRC_USER) to the session the start is for, any other to
 *	its parent's. A process does not change its session, not even when
 *	it changes its credentials (ob_login) or acts as an administrator
 *	for a while: the credentials say what it may do, the session where
 *	its screen and input belong. A session that ends (knl_ses_end) stays
 *	in the table, ending, while processes are left in it, and goes with
 *	the last of them.
 *
 *	The process manager shows each session as an object (OB_S_SESSION,
 *	obprc.c), linked from proc; a process finds its own by the
 *	relationship SYSROLE_SESSION (knl_ses_sys). What the Micro Script
 *	programs of a session share -- $GV and the global names -- is a
 *	memory object of the session's own, its owner's alone, found by
 *	SYSROLE_MS_SHARED and gone at the logout (ses_ms_ready).
 *
 *	The subsystems that keep something of the person at the machine
 *	(かな漢字変換, the person's settings, the networks saved, the media)
 *	follow the changes of the active session and the logouts by the
 *	hooks they set (knl_ses_hook), called after the windows followed.
 *
 *	The lock of the table is taken under the object layer's lock and
 *	never the other way round: nothing of the object layer is called
 *	holding it, and the notices are posted after it is let go.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include <ts/dt.h>
#include <ts/uuid.h>
#include <ts/bytes.h>
#include <ts/sysdef.h>
#include "tkernel/pfalloc.h"
#include "obj.h"
#include <ts/dlog.h>

/*
 * The window layer: which windows are shown and given the input follows
 * the active session, and each session has a tray. NULL until given
 */
LOCAL CONST T_SESWIN	*ses_win = NULL;

EXPORT void knl_seswin_regist( CONST T_SESWIN *t )
{
	__atomic_store_n(&ses_win, t, __ATOMIC_RELEASE);
}

EXPORT CONST T_SESWIN *knl_seswin( void )
{
	return __atomic_load_n(&ses_win, __ATOMIC_ACQUIRE);
}

/* the subsystems that follow the person at the machine (knl_ses_hook) */
LOCAL void ses_call( UINT ev, ID sid, ID other, CONST TS_UUID *user );

/*
 * The free memory below which no other person may log in while someone
 * is logged in already: the sessions left locked keep their processes
 * and the pixels of their windows.
 */
#ifndef CNF_SES_MIN_FREE
#define CNF_SES_MIN_FREE	( 256ULL * 1024 * 1024 )
#endif

#define SES_PG		4096
#define UNIX_TRON	473385600LL	/* seconds from 1970-01-01 to 1985-01-01 */

typedef struct {
	TS_UUID		uuid;		/* zero until there is a clock to make it by */
	TS_UUID		user;		/* whose */
	CONST T_OBCRD	*crd;		/* what its programs act as: a kept set (knl_ob_crd_keep) */
	UB		*name;		/* the owner's name, only shown (Kmalloc) */
	UINT		state;		/* OB_SES_* */
	INT		nprc;		/* its processes, not yet gone */
	D		login;		/* when it was made, seconds since 1970 */
	D		locked;		/* when it was last locked, 0 never */
	UD		input_ms;	/* the system time of the last input in it, 0 none */
	UINT		bad_pw;		/* the passwords typed wrong at its lock screen in a row */
	ID		focus;		/* the window that had the input focus when it was left, 0 none */
	TS_UUID		ms;		/* what its scripts share (SYSROLE_MS_SHARED), zero none yet */
	UW		serial;		/* never given to another session: the tag of what it writes to the console */
	BOOL		admin;		/* its owner logged in as one of the administrators' group */
} SESSION;

LOCAL SESSION	**ses_tab = NULL;	/* by number; NULL a free slot */
LOCAL INT	ses_cap = 0;
LOCAL ID	ses_active = OB_SES_SYSTEM;
LOCAL ID	ses_mtx = 0;
LOCAL ID	ses_pid[CNF_PID_MAX];	/* each process's session + 1; 0 none */
LOCAL ID	*ses_work = NULL;	/* by task ID, [1..MAX_TSKID]: the session a task of the
					   kernel works for + 1, 0 none; made when first set */
LOCAL UW	ses_serial = 0;		/* the serial given last (SESSION.serial) */

/*
 * A serial for a new session. 0 is the tag of the kernel's own lines and
 * TM_LOG_NONE matches no line, so neither is given; after the 2^32 - 2
 * others the count goes round, by which time nothing an earlier session
 * of that serial wrote is left among the lines the console keeps. Under
 * the lock.
 */
#define TM_LOG_NONE	(~(UW)0)

LOCAL UW ses_serial_new( void )
{
	do {
		ses_serial++;
	} while ( ses_serial == TM_LOG_ALL || ses_serial == TM_LOG_NONE );
	return ses_serial;
}

#define LOCK()		(void)tk_loc_mtx(ses_mtx, TMO_FEVR)
#define UNLOCK()	(void)tk_unl_mtx(ses_mtx)

/* The session of number sid, NULL when there is none. Under the lock. */
LOCAL SESSION *ses_get( ID sid )
{
	return ( sid >= 0 && sid < ses_cap ) ? ses_tab[sid] : NULL;
}

/* The UUID of a session, made once there is a clock. Under the lock. */
LOCAL void ses_uuid_fill( SESSION *s )
{
	if ( knl_ob_uuid_zero(&s->uuid) && ts_gen_uuid(&s->uuid) < E_OK ) {
		knl_memset(&s->uuid, 0, sizeof(s->uuid));
	}
}

LOCAL D unix_now( void )
{
	TS_TIME	t = 0;

	return ( dt_gettime(&t) >= E_OK ) ? (D)t + UNIX_TRON : 0;
}

/*
 * A free number for a new session, from 1, the table made larger when
 * none is free: the number, or E_NOMEM. Under the lock.
 */
LOCAL ID ses_slot( void )
{
	SESSION	**nt;
	INT	i, cap;

	for ( i = 1; i < ses_cap; i++ ) {
		if ( ses_tab[i] == NULL ) {
			return i;
		}
	}
	cap = ( ses_cap > 0 ) ? ses_cap * 2 : 4;
	nt = (SESSION **)Kcalloc((SZ)cap, sizeof(SESSION *));
	if ( nt == NULL ) {
		return E_NOMEM;
	}
	if ( ses_tab != NULL ) {
		knl_memcpy(nt, ses_tab, (INT)( sizeof(SESSION *) * (SZ)ses_cap ));
		Kfree(ses_tab);
	}
	ses_tab = nt;
	i = ( ses_cap > 0 ) ? ses_cap : 1;
	ses_cap = cap;
	return i;
}

/* Whether a user's session other than 'but' is in the table and not ending. Under the lock. */
LOCAL BOOL ses_others( ID but )
{
	INT	i;

	for ( i = 1; i < ses_cap; i++ ) {
		if ( i != but && ses_tab[i] != NULL && ses_tab[i]->state != OB_SES_ENDING ) {
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL void ses_free( SESSION *s )
{
	if ( s->name != NULL ) Kfree(s->name);
	Kfree(s);
}

/* A copy of a name (Kmalloc), NULL for no memory */
LOCAL UB *name_dup( CONST UB *n, INT len )
{
	UB	*d = (UB *)Kmalloc((SZ)len + 1);

	if ( d != NULL ) {
		knl_memcpy(d, n, len);
		d[len] = 0;
	}
	return d;
}

/*
 * The name a session shows: its owner's, as the user object is named,
 * read whole however long; the fixed names of the system and 利用者
 * when their accounts are not objects. Kmalloc, NULL for no memory.
 */
LOCAL UB *owner_name( CONST TS_UUID *user )
{
	UB	*b;
	SZ	asz = 0;

	if ( ob_ref_nam(user, NULL, 0, &asz) >= E_OK && asz > 0 && asz < 0x10000 ) {
		b = (UB *)Kmalloc(asz + 1);
		if ( b != NULL && ob_ref_nam(user, b, asz + 1, &asz) >= E_OK ) {
			b[asz] = 0;
			return b;
		}
		if ( b != NULL ) Kfree(b);
	}
	if ( ts_uuid_same(user, &ob_user_system) ) {
		return name_dup((CONST UB *)"システム", 12);
	}
	if ( ts_uuid_same(user, &ob_user_person) ) {
		return name_dup((CONST UB *)"利用者", 9);
	}
	return name_dup((CONST UB *)"", 0);
}

/* proc's watchers told of a session, those who may know of it alone */
LOCAL void tell_list( CONST TS_UUID *u, CONST TS_UUID *user, UINT event )
{
	if ( knl_ob_uuid_zero(u) ) {
		return;
	}
	knl_ob_chg_bump(&ob_uuid_proc);
	knl_ob_post_for(&ob_uuid_proc, u, OB_PRC_LIST, event, user);
}

/* The watchers of a session told that it changed (OB_E_CHANGE) or went (OB_E_EXIT) */
LOCAL void tell_ses( CONST TS_UUID *u, UINT event )
{
	if ( knl_ob_uuid_zero(u) ) {
		return;
	}
	knl_ob_chg_bump(u);
	knl_ob_post(u, -1, event, NULL);
}

/*
 * What the scripts of session sid share (design 8.7.8), into *p_u when
 * p_u is not NULL: a memory object of two records, owned by the
 * session's owner and closed to everyone else (rw-------), made the
 * first time it is wanted -- as the session is made, or when it is
 * asked for and there is none (the system's, made before the object
 * layer can make anything, or one whose making failed). Record 0 is
 * the scripts' variables and the lock of the names, mapped by each
 * script: the pages a mapping first takes are zeros, which a script
 * reads as nothing set yet. Record 1 is the names. None is made for an
 * ending session, nor for a process acting as someone other than the
 * session's owner, as the object would then be made that one's. It
 * goes at the logout (knl_ses_end).
 */
LOCAL ER ses_ms_ready( ID sid, TS_UUID *p_u )
{
	SESSION		*s;
	T_OBCRE		c;
	T_OBPRT		p;
	TS_UUID		u, owner, su, made;
	CONST T_OBCRD	*me;
	INT		i, recno = -1;
	ID		key;
	ER		er;
	BOOL		kept = FALSE;

	if ( ses_mtx <= 0 ) {
		return E_NOEXS;
	}
	LOCK();
	s = ses_get(sid);
	if ( s == NULL || s->state == OB_SES_ENDING ) {
		UNLOCK();
		return E_NOEXS;
	}
	ses_uuid_fill(s);
	u = s->ms;
	su = s->uuid;
	owner = s->user;
	UNLOCK();
	if ( !knl_ob_uuid_zero(&u) ) {
		if ( p_u != NULL ) *p_u = u;
		return E_OK;
	}
	if ( knl_ob_uuid_zero(&su) ) {
		return E_NOEXS;			/* no clock yet: nothing told apart by time */
	}
	me = knl_ob_crd_of(ts_get_pid());
	if ( !knl_ob_is_admin(me) && !ts_uuid_same(&me->user, &owner) ) {
		return E_NOEXS;
	}

	knl_memset(&p, 0, sizeof(p));
	p.owner = owner;
	p.group = ob_group_users;
	p.mode = 0600;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.name = (CONST UB *)"マイクロスクリプトの共有";
	c.prt = &p;
	er = ob_cre_obj(&c, &made);
	if ( er < E_OK ) {
		return er;
	}
	key = ob_opn_obj(&made, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD);
	er = ( key > 0 ) ? E_OK : ( key < 0 ) ? (ER)key : E_SYS;
	for ( i = 0; i < 2 && er >= E_OK; i++ ) {
		er = ob_apd_rec(key, OB_RT_SYSDATA, 0, &recno);
	}
	if ( key > 0 ) {
		ob_cls_obj(key);
	}
	if ( er >= E_OK ) {
		/* kept unless another made one first, or the session went meanwhile */
		LOCK();
		s = ses_get(sid);
		if ( s != NULL && s->state != OB_SES_ENDING && ts_uuid_same(&s->uuid, &su) ) {
			if ( knl_ob_uuid_zero(&s->ms) ) {
				s->ms = made;
				kept = TRUE;
			}
			u = s->ms;
		} else {
			er = E_NOEXS;
		}
		UNLOCK();
	}
	if ( !kept ) {
		(void)ob_del_obj(&made);
	}
	if ( er >= E_OK && p_u != NULL ) {
		*p_u = u;
	}
	return er;
}

/* ---------------------------------------------------------------- the table */

/*
 * The session of the user crd names: the one the user has, or one made
 * for them, locked until it is switched to. What its programs act as is
 * crd without the administrators' group, as a program does not act as
 * an administrator because the person is one (8.7.2); asked again for
 * a user who has one, it acts so from then on. Another session than the
 * first is refused (E_NOMEM) while the free memory is short of
 * CNF_SES_MIN_FREE. The system has none of its own (E_PAR).
 */
EXPORT ID knl_ses_create( CONST T_OBCRD *crd )
{
	CONST T_SESWIN	*win = knl_seswin();
	T_OBCRD		*t;
	CONST T_OBCRD	*c;
	SESSION		*s;
	TS_UUID		u, user;
	UB		*name;
	INT		g, i;
	ID		sid;
	BOOL		admin = FALSE;

	if ( ses_mtx <= 0 ) {
		return E_NOEXS;
	}
	if ( crd == NULL || ts_uuid_same(&crd->user, &ob_user_system) || knl_ob_uuid_zero(&crd->user) ) {
		return E_PAR;
	}
	for ( g = 0; g < crd->ngrp && g < CNF_OB_MAX_GROUPS; g++ ) {
		if ( ts_uuid_same(&crd->grp[g], &ob_group_admin) ) {
			admin = TRUE;
		}
	}
	t = (T_OBCRD *)Kmalloc(sizeof(T_OBCRD));
	if ( t == NULL ) {
		return E_NOMEM;
	}
	knl_memset(t, 0, sizeof(*t));
	t->user = crd->user;
	for ( g = 0; g < crd->ngrp && g < CNF_OB_MAX_GROUPS; g++ ) {
		if ( !ts_uuid_same(&crd->grp[g], &ob_group_admin) ) {
			t->grp[t->ngrp++] = crd->grp[g];
		}
	}
	c = knl_ob_crd_keep(t);
	Kfree(t);
	if ( c == NULL ) {
		return E_NOMEM;
	}
	name = owner_name(&crd->user);
	if ( name == NULL ) {
		return E_NOMEM;
	}

	LOCK();
	for ( i = 1; i < ses_cap; i++ ) {
		s = ses_tab[i];
		if ( s != NULL && s->state != OB_SES_ENDING && ts_uuid_same(&s->user, &crd->user) ) {
			s->crd = c;
			s->admin = admin;
			UNLOCK();
			Kfree(name);
			return i;
		}
	}
	if ( ses_others(0) && knl_pf_free_count(-1) * SES_PG < (UD)CNF_SES_MIN_FREE ) {
		UNLOCK();
		Kfree(name);
		DLOG(OB, (UB *)"session: no memory for another person to log in\n");
		return E_NOMEM;
	}
	s = (SESSION *)Kmalloc(sizeof(SESSION));
	sid = ( s != NULL ) ? ses_slot() : E_NOMEM;
	if ( sid < E_OK ) {
		UNLOCK();
		if ( s != NULL ) Kfree(s);
		Kfree(name);
		return sid;
	}
	knl_memset(s, 0, sizeof(*s));
	s->user = crd->user;
	s->crd = c;
	s->name = name;
	s->state = OB_SES_LOCKED;
	s->login = unix_now();
	s->serial = ses_serial_new();
	s->admin = admin;
	ses_uuid_fill(s);
	ses_tab[sid] = s;
	u = s->uuid;
	user = s->user;
	UNLOCK();

	tell_list(&u, &user, OB_E_CHANGE);
	if ( win != NULL ) (void)win->tray_made(sid);	/* its own tray (8.7.8); made when first used should this fail */
	(void)ses_ms_ready(sid, NULL);	/* asked for again later when it cannot be made now */
	return sid;
}

/*
 * Session sid made the active one: the one active before is locked,
 * its time of locking kept. sid OB_SES_SYSTEM leaves only the system's
 * on the screen (the screen of the login). An ending session is not
 * switched to (E_OBJ).
 */
EXPORT ER knl_ses_switch( ID sid )
{
	CONST T_SESWIN	*win = knl_seswin();
	SESSION	*s, *was;
	TS_UUID	u0, u1, owner;
	ID	before;

	if ( ses_mtx <= 0 ) {
		return E_NOEXS;
	}
	knl_memset(&u0, 0, sizeof(u0));
	knl_memset(&u1, 0, sizeof(u1));
	LOCK();
	s = ses_get(sid);
	if ( s == NULL ) {
		UNLOCK();
		return E_NOEXS;
	}
	if ( s->state == OB_SES_ENDING ) {
		UNLOCK();
		return E_OBJ;
	}
	before = ses_active;
	if ( before == sid ) {
		UNLOCK();
		return E_OK;
	}
	was = ses_get(before);
	if ( was != NULL ) {
		was->state = OB_SES_LOCKED;
		if ( before != OB_SES_SYSTEM ) {
			was->locked = unix_now();
		}
		ses_uuid_fill(was);
		u0 = was->uuid;
	}
	s->state = OB_SES_ACTIVE;
	ses_active = sid;
	ses_uuid_fill(s);
	u1 = s->uuid;
	owner = s->user;
	UNLOCK();

	if ( win != NULL ) win->switched(before, sid);
	ses_call(OB_SES_EV_SWITCH, sid, before, &owner);
	tell_ses(&u0, OB_E_CHANGE);
	tell_ses(&u1, OB_E_CHANGE);
	return E_OK;
}

/*
 * Session sid locked: when it is the active one, the system's is
 * active from then on (the screen of the lock). A locked one stays so;
 * the system's is not locked (E_PAR).
 */
EXPORT ER knl_ses_lock( ID sid )
{
	SESSION	*s;
	BOOL	active;

	if ( sid == OB_SES_SYSTEM ) {
		return E_PAR;			/* the system's is what a lock leaves on the screen */
	}
	if ( ses_mtx <= 0 ) {
		return E_NOEXS;
	}
	LOCK();
	s = ses_get(sid);
	if ( s == NULL ) {
		UNLOCK();
		return E_NOEXS;
	}
	if ( s->state == OB_SES_ENDING ) {
		UNLOCK();
		return E_OBJ;
	}
	active = (BOOL)( ses_active == sid );
	UNLOCK();
	return active ? knl_ses_switch(OB_SES_SYSTEM) : E_OK;
}

/* What the windows and the trays keep for session sid let go, as it left the table */
LOCAL void ses_win_gone( ID sid )
{
	CONST T_SESWIN	*win = knl_seswin();

	if ( win != NULL ) {
		win->tray_gone(sid);
		win->gone(sid);
	}
}

/*
 * Session sid ending (the logout): no process joins it from then on but
 * the children of its own, and it goes from the table with the last of
 * its processes, at once when it has none. When it was the active one,
 * the system's is active from then on. The system's never ends (E_PAR).
 */
EXPORT ER knl_ses_end( ID sid )
{
	CONST T_SESWIN	*win = knl_seswin();
	SESSION	*s;
	TS_UUID	u, user, ms;
	BOOL	gone, active;

	if ( sid == OB_SES_SYSTEM ) {
		return E_PAR;
	}
	if ( ses_mtx <= 0 ) {
		return E_NOEXS;
	}
	LOCK();
	s = ses_get(sid);
	if ( s == NULL || s->state == OB_SES_ENDING ) {
		UNLOCK();
		return ( s == NULL ) ? E_NOEXS : E_OK;
	}
	active = (BOOL)( ses_active == sid );
	if ( active ) {
		SESSION	*sys = ses_get(OB_SES_SYSTEM);

		ses_active = OB_SES_SYSTEM;
		if ( sys != NULL ) sys->state = OB_SES_ACTIVE;
	}
	s->state = OB_SES_ENDING;
	ses_uuid_fill(s);
	u = s->uuid;
	user = s->user;
	ms = s->ms;
	knl_memset(&s->ms, 0, sizeof(s->ms));
	gone = (BOOL)( s->nprc == 0 );
	if ( gone ) {
		ses_tab[sid] = NULL;
		ses_free(s);
	}
	UNLOCK();

	if ( active && win != NULL ) win->switched(sid, OB_SES_SYSTEM);
	if ( active ) {
		ses_call(OB_SES_EV_SWITCH, OB_SES_SYSTEM, sid, &ob_user_system);
	}
	ses_call(OB_SES_EV_END, sid, 0, &user);
	/* what its scripts shared: gone now, or with the last of them that still has it open */
	if ( !knl_ob_uuid_zero(&ms) ) {
		(void)ob_del_obj(&ms);
	}
	if ( active ) {
		TS_UUID	su;

		if ( knl_ses_uuid(OB_SES_SYSTEM, &su) >= E_OK ) {
			tell_ses(&su, OB_E_CHANGE);
		}
	}
	if ( gone ) {
		ses_win_gone(sid);
		ses_call(OB_SES_EV_GONE, sid, 0, &user);
		tell_ses(&u, OB_E_EXIT);
		tell_list(&u, &user, OB_E_EXIT);
	} else {
		tell_ses(&u, OB_E_CHANGE);
	}
	return E_OK;
}

/* The active session: a user's, or the system's when none is on the screen */
EXPORT ID knl_ses_front( void )
{
	return __atomic_load_n(&ses_active, __ATOMIC_ACQUIRE);
}

/*
 * The session of process pid; for a task of the kernel (pid 0), the
 * session it works for, which is the active one. E_NOEXS for a process
 * that has none (gone, or not yet made).
 */
EXPORT ID knl_ses_of( ID pid )
{
	ID	v;

	if ( pid <= 0 ) {
		ID	*w = __atomic_load_n(&ses_work, __ATOMIC_ACQUIRE);
		ID	tid = tk_get_tid();

		v = ( w != NULL && tid > 0 && tid <= MAX_TSKID ) ? __atomic_load_n(&w[tid], __ATOMIC_ACQUIRE) : 0;
		return ( v > 0 ) ? v - 1 : knl_ses_front();
	}
	if ( pid >= CNF_PID_MAX ) {
		return E_NOEXS;
	}
	v = __atomic_load_n(&ses_pid[pid], __ATOMIC_ACQUIRE);
	return ( v > 0 ) ? v - 1 : E_NOEXS;
}

/*
 * The calling task of the kernel works for session sid (negative: for
 * none, the active one again): what knl_ses_of(0) answers it, as a task
 * that does a process's call does it for that process's session. The
 * one set before, negative for none; E_CTX for a process's task, E_NOMEM
 * when the table could not be made.
 */
EXPORT ID knl_ses_work( ID sid )
{
	ID	*w, tid = tk_get_tid(), was;

	if ( ts_get_pid() != 0 ) {
		return E_CTX;
	}
	if ( tid <= 0 || tid > MAX_TSKID ) {
		return E_CTX;
	}
	w = __atomic_load_n(&ses_work, __ATOMIC_ACQUIRE);
	if ( w == NULL ) {
		if ( sid < 0 ) {
			return -1;		/* none set, none to set */
		}
		w = (ID *)Kmalloc(sizeof(ID) * (SZ)( MAX_TSKID + 1 ));
		if ( w == NULL ) {
			return E_NOMEM;
		}
		knl_memset(w, 0, sizeof(ID) * (SZ)( MAX_TSKID + 1 ));
		/* the first to set it wins; tasks on other processors race here */
		{
			ID	*none = NULL;

			if ( !__atomic_compare_exchange_n(&ses_work, &none, w, FALSE,
							  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
				Kfree(w);
				w = none;
			}
		}
	}
	was = __atomic_exchange_n(&w[tid], ( sid >= 0 ) ? sid + 1 : 0, __ATOMIC_ACQ_REL);
	return ( was > 0 ) ? was - 1 : -1;
}

/*
 * What the programs of session sid act as: the system for the system's,
 * the owner without the administrators' group for a user's. NULL when
 * there is no such session. A kept set, never freed, so that it may be
 * used after the session has gone.
 */
EXPORT CONST T_OBCRD *knl_ses_crd( ID sid )
{
	SESSION		*s;
	CONST T_OBCRD	*c = NULL;

	if ( sid == OB_SES_SYSTEM ) {
		return &knl_ob_crd_system;
	}
	if ( ses_mtx <= 0 || sid < 0 ) {
		return NULL;
	}
	LOCK();
	s = ses_get(sid);
	if ( s != NULL ) {
		c = s->crd;
	}
	UNLOCK();
	return c;
}

EXPORT ER knl_ses_uuid( ID sid, TS_UUID *p_uuid )
{
	SESSION	*s;
	ER	er = E_NOEXS;

	if ( ses_mtx <= 0 || p_uuid == NULL ) {
		return E_NOEXS;
	}
	LOCK();
	s = ses_get(sid);
	if ( s != NULL ) {
		ses_uuid_fill(s);
		if ( !knl_ob_uuid_zero(&s->uuid) ) {
			*p_uuid = s->uuid;
			er = E_OK;
		}
	}
	UNLOCK();
	return er;
}

/* The number of the session whose object is uuid, E_NOEXS when it is none */
EXPORT ID knl_ses_find( CONST TS_UUID *uuid )
{
	INT	i;
	ID	sid = E_NOEXS;

	if ( ses_mtx <= 0 || uuid == NULL || knl_ob_uuid_zero(uuid) ) {
		return E_NOEXS;
	}
	LOCK();
	for ( i = 0; i < ses_cap; i++ ) {
		if ( ses_tab[i] != NULL && ts_uuid_same(&ses_tab[i]->uuid, uuid) ) {
			sid = i;
			break;
		}
	}
	UNLOCK();
	return sid;
}

/*
 * What session sid is, its name in memory of its own (Kfree p->name;
 * NULL when there was no memory for it)
 */
EXPORT ER knl_ses_info( ID sid, T_SESINFO *p )
{
	SESSION	*s;

	if ( ses_mtx <= 0 || p == NULL ) {
		return E_NOEXS;
	}
	LOCK();
	s = ses_get(sid);
	if ( s == NULL ) {
		UNLOCK();
		return E_NOEXS;
	}
	ses_uuid_fill(s);
	p->sid = sid;
	p->uuid = s->uuid;
	p->user = s->user;
	p->crd = s->crd;
	p->state = s->state;
	p->nprc = s->nprc;
	p->login = s->login;
	p->locked = s->locked;
	/* the name never changes; copied here, Kmalloc touches nothing of the object layer */
	p->name = ( s->name != NULL ) ? name_dup(s->name, (INT)knl_strlen((CONST char *)s->name)) : NULL;
	UNLOCK();
	return E_OK;
}

/*
 * The numbers of the sessions in the table, at most max of them put in
 * buf: how many there are, more than max when buf was short
 */
EXPORT INT knl_ses_list( ID *buf, INT max )
{
	INT	i, n = 0;

	if ( ses_mtx <= 0 ) {
		return 0;
	}
	LOCK();
	for ( i = 0; i < ses_cap; i++ ) {
		if ( ses_tab[i] != NULL ) {
			if ( buf != NULL && n < max ) buf[n] = i;
			n++;
		}
	}
	UNLOCK();
	return n;
}

EXPORT ID knl_ses_of_user( CONST TS_UUID *user )
{
	INT	i;
	ID	sid = E_NOEXS;

	if ( ses_mtx <= 0 || user == NULL ) {
		return E_NOEXS;
	}
	LOCK();
	for ( i = 0; i < ses_cap; i++ ) {
		if ( ses_tab[i] != NULL && ses_tab[i]->state != OB_SES_ENDING && ts_uuid_same(&ses_tab[i]->user, user) ) {
			sid = i;
			break;
		}
	}
	UNLOCK();
	return sid;
}

/* ---------------------------------------------------------------- those who follow the sessions */

/*
 * The hooks (knl_ses_hook), newest first. A node is put at the head by a
 * compare and swap and never taken out, so the list is walked without a
 * lock while another is being added.
 */
typedef struct seshook {
	struct seshook	*next;
	FP_SESHOOK	fn;
} SESHOOK;

LOCAL SESHOOK	*ses_hooks = NULL;

EXPORT ER knl_ses_hook( FP_SESHOOK fn )
{
	SESHOOK	*h, *head;

	if ( fn == NULL ) {
		return E_PAR;
	}
	h = (SESHOOK *)Kmalloc(sizeof(SESHOOK));
	if ( h == NULL ) {
		return E_NOMEM;
	}
	h->fn = fn;
	head = __atomic_load_n(&ses_hooks, __ATOMIC_ACQUIRE);
	do {
		h->next = head;
	} while ( !__atomic_compare_exchange_n(&ses_hooks, &head, h, FALSE, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE) );
	return E_OK;
}

/* Every hook told: never under the lock of the table */
LOCAL void ses_call( UINT ev, ID sid, ID other, CONST TS_UUID *user )
{
	SESHOOK	*h;

	for ( h = __atomic_load_n(&ses_hooks, __ATOMIC_ACQUIRE); h != NULL; h = h->next ) {
		h->fn(ev, sid, other, user);
	}
}

LOCAL BOOL role_is( CONST char *role, CONST char *want )
{
	INT	k;

	for ( k = 0; role[k] != 0 && role[k] == want[k]; k++ ) ;
	return (BOOL)( role[k] == want[k] );
}

/*
 * For knl_sys_find: SYSROLE_SESSION is the session of whoever asks --
 * a process's own, for a task of the kernel the one it works for --
 * and SYSROLE_MS_SHARED what the scripts of that session share
 */
EXPORT BOOL knl_ses_sys( CONST char *role, TS_UUID *p_uuid )
{
	if ( role == NULL || p_uuid == NULL ) {
		return FALSE;
	}
	if ( role_is(role, SYSROLE_SESSION) ) {
		return (BOOL)( knl_ses_uuid(knl_ses_of(ts_get_pid()), p_uuid) >= E_OK );
	}
	if ( role_is(role, SYSROLE_MS_SHARED) ) {
		return (BOOL)( ses_ms_ready(knl_ses_of(ts_get_pid()), p_uuid) >= E_OK );
	}
	return FALSE;
}

/* What the scripts of session sid share, made already: for its object's record 0 */
EXPORT ER knl_ses_shared( ID sid, TS_UUID *p_uuid )
{
	SESSION	*s;
	ER	er = E_NOEXS;

	if ( ses_mtx <= 0 || p_uuid == NULL ) {
		return E_NOEXS;
	}
	LOCK();
	s = ses_get(sid);
	if ( s != NULL && !knl_ob_uuid_zero(&s->ms) ) {
		*p_uuid = s->ms;
		er = E_OK;
	}
	UNLOCK();
	return er;
}

/* ---------------------------------------------------------------- the processes */

/*
 * Process pid made (knl_ob_prc_start, before the object layer's lock):
 * it joins its parent's session; one the kernel starts joins the
 * system's, or, for a person (person), the session the starting task
 * works for (knl_ses_work: the desktop says whose operation the start
 * is; the active one when it said none). *p_crd is what such a one acts
 * as: the session's. A start for a person with no user's session to
 * work for is refused before it comes here (cre_prc_as); one whose
 * session went or began to end in between (the logout) is refused here
 * (E_NOEXS), and so is a child of a process of an ending session: it
 * never joins the system's session in its place, which is shown on
 * every screen while the credentials stay a person's (design 8.7.8),
 * as logind lets no new process into a scope that is stopping.
 */
EXPORT ID knl_ses_join( ID pid, ID ppid, BOOL person, CONST T_OBCRD **p_crd )
{
	SESSION	*s;
	ID	sid = OB_SES_SYSTEM, v, work;

	*p_crd = person ? &knl_ob_crd_users : &knl_ob_crd_system;
	if ( ses_mtx <= 0 || pid <= 0 || pid >= CNF_PID_MAX ) {
		return OB_SES_SYSTEM;
	}
	work = knl_ses_of(0);		/* the session the starting task works for: the desktop sets it */
	LOCK();
	if ( ppid > 0 ) {
		v = ( ppid < CNF_PID_MAX ) ? ses_pid[ppid] : 0;
		sid = ( v > 0 ) ? v - 1 : OB_SES_SYSTEM;
	} else if ( person ) {
		sid = work;
	}
	s = ses_get(sid);
	if ( s != NULL && s->state == OB_SES_ENDING ) {
		UNLOCK();
		return E_NOEXS;
	}
	if ( s == NULL ) {
		if ( person && ppid <= 0 ) {
			UNLOCK();
			return E_NOEXS;
		}
		sid = OB_SES_SYSTEM;
		s = ses_get(sid);
	}
	if ( person && ppid <= 0 ) {
		*p_crd = ( sid != OB_SES_SYSTEM && s != NULL ) ? s->crd : &knl_ob_crd_users;
	}
	if ( s != NULL ) {
		s->nprc++;
	}
	__atomic_store_n(&ses_pid[pid], sid + 1, __ATOMIC_RELEASE);
	UNLOCK();
	return sid;
}

/*
 * Process pid out of its session, and an ending session goes with its
 * last process: as soon as the process has ended and given back its
 * tasks and its space (proc.c, prc_reap_ended), not only once its
 * control block is freed (knl_ob_prc_gone), which for one nobody waits
 * for is a minute later; so a session logged out of goes as its last
 * program ends, as a session of logind ends with the last process of its
 * scope. Asked again when the control block goes, it does nothing then.
 * A process is gone under the process table's lock only when its start
 * failed; it was then the child of a process of its session, or of a
 * kernel's task that joined it to the active one, never ending, so the
 * session does not go then.
 */
EXPORT void knl_ses_leave( ID pid )
{
	SESSION	*s;
	TS_UUID	u, user;
	ID	v;
	BOOL	gone = FALSE;

	if ( ses_mtx <= 0 || pid <= 0 || pid >= CNF_PID_MAX ) {
		return;
	}
	knl_memset(&u, 0, sizeof(u));
	knl_memset(&user, 0, sizeof(user));
	LOCK();
	v = ses_pid[pid];
	__atomic_store_n(&ses_pid[pid], 0, __ATOMIC_RELEASE);
	s = ( v > 0 ) ? ses_get(v - 1) : NULL;
	if ( s != NULL && s->nprc > 0 ) {
		s->nprc--;
		if ( s->nprc == 0 && s->state == OB_SES_ENDING ) {
			u = s->uuid;
			user = s->user;
			ses_tab[v - 1] = NULL;
			ses_free(s);
			gone = TRUE;
		}
	}
	UNLOCK();
	if ( gone ) {
		ses_win_gone(v - 1);
		ses_call(OB_SES_EV_GONE, v - 1, 0, &user);
		tell_ses(&u, OB_E_EXIT);
		tell_list(&u, &user, OB_E_EXIT);
	}
}

/*
 * The tag of what the processes of session sid write to the console
 * (tm_putstring_tag): its serial, never another session's; TM_LOG_ALL
 * (the kernel's) when there is no such session.
 */
EXPORT UW knl_ses_tag( ID sid )
{
	SESSION	*s;
	UW	tag = TM_LOG_ALL;

	if ( ses_mtx <= 0 ) {
		return TM_LOG_ALL;
	}
	LOCK();
	s = ses_get(sid);
	if ( s != NULL ) {
		tag = s->serial;
	}
	UNLOCK();
	return tag;
}

/* Whether the owner of session sid logged in as one of the administrators' group */
EXPORT BOOL knl_ses_admin( ID sid )
{
	SESSION	*s;
	BOOL	admin = FALSE;

	if ( ses_mtx <= 0 ) {
		return FALSE;
	}
	LOCK();
	s = ses_get(sid);
	if ( s != NULL ) {
		admin = s->admin;
	}
	UNLOCK();
	return admin;
}

/*
 * What of the console process pid may read (tm_log_read_tag): every
 * line (TM_LOG_ALL) for a task of the kernel, a process acting as an
 * administrator or the system, and one of a session whose owner is of
 * the administrators' group, as on Linux the journal is the adm and
 * wheel groups' to read whole; else the lines of its own session's
 * processes alone (its tag), as dmesg_restrict keeps the kernel's log
 * from the others; TM_LOG_NONE, no line, for a process of no session.
 */
EXPORT UW knl_ses_log_view( ID pid )
{
	ID	sid;
	SESSION	*s;
	UW	view = TM_LOG_NONE;

	if ( pid <= 0 || knl_ob_pid_admin(pid) ) {
		return TM_LOG_ALL;
	}
	sid = knl_ses_of(pid);
	if ( ses_mtx <= 0 || sid < 0 ) {
		return TM_LOG_NONE;
	}
	LOCK();
	s = ses_get(sid);
	if ( s != NULL ) {
		view = ( s->admin ) ? TM_LOG_ALL : s->serial;
	}
	UNLOCK();
	return view;
}

/*
 * The session that bounds process pid on the screen and at the devices
 * (design 8.7.8): its session, but none (E_NOEXS) for a process of the
 * system's session that does not act as the system. Such a one is not
 * the system's to be shown on every screen and to reach every window: a
 * person's credentials in the system's session belong to no seat.
 */
EXPORT ID knl_ses_bound( ID pid )
{
	ID	sid = knl_ses_of(pid);

	if ( pid > 0 && sid == OB_SES_SYSTEM
	  && ts_uuid_cmp(&knl_ob_crd_of(pid)->user, &ob_user_system) != 0 ) {
		return E_NOEXS;
	}
	return sid;
}

/*
 * Whether process pid acts for the person at the machine now, as an
 * active session of logind's seat does: a process of the active session,
 * or the system's (a task of the kernel working for no other session, a
 * process of the system's session acting as the system). The devices and
 * the subsystems kept for the person at the machine -- かな漢字変換, the
 * settings of the input, the sound, the wireless network -- are worked by
 * these alone; a session left locked, and every one while the screens of
 * the login and the lock are up, works them no more until it is active.
 */
EXPORT BOOL knl_ses_at_front( ID pid )
{
	ID	sid = knl_ses_bound(pid);

	return (BOOL)( sid == OB_SES_SYSTEM || ( sid >= 0 && sid == knl_ses_front() ) );
}

/*
 * Whether process pid may put the machine to sleep or set what its
 * power button and lid do, as it may turn it off (the desktop's
 * dt_power): from the active session, the system's, or with no other
 * person logged in; from a session left locked while another person is
 * logged in only as an administrator (polkit's auth_admin for another
 * seat's session), E_OACV otherwise.
 */
EXPORT ER knl_ses_power_may( ID pid )
{
	ID	sid;
	BOOL	others;

	if ( pid <= 0 || knl_ses_at_front(pid) ) {
		return E_OK;
	}
	sid = knl_ses_bound(pid);
	if ( ses_mtx <= 0 ) {
		return E_OK;
	}
	LOCK();
	others = ses_others(sid);
	UNLOCK();
	if ( !others || knl_ob_pid_admin(pid) ) {
		return E_OK;
	}
	return E_OACV;
}

/*
 * Whether memory runs short while sessions are kept: free memory below
 * what another person needs to log in (CNF_SES_MIN_FREE) while a user's
 * session other than the active one is there, its processes and the
 * pixels of its windows taking memory nobody on the screen uses
 * (design 8.7.8, メモリ). The desktop tells the person at the machine.
 */
EXPORT BOOL knl_ses_mem_short( void )
{
	BOOL	others;

	if ( ses_mtx <= 0 ) {
		return FALSE;
	}
	LOCK();
	others = ses_others(ses_active);
	UNLOCK();
	return (BOOL)( others && knl_pf_free_count(-1) * SES_PG < (UD)CNF_SES_MIN_FREE );
}

/* ---------------------------------------------------------------- start-up */

/*
 * The table, with the system's session, active: nobody uses the machine
 * before logging in (the screen of the login, design 8.7.8)
 */
EXPORT ER knl_ses_init( void )
{
	T_CMTX	c;
	SESSION	*s;

	if ( ses_mtx > 0 ) {
		return E_OK;
	}
	c.exinf = NULL;
	c.mtxatr = TA_TFIFO;
	ses_mtx = tk_cre_mtx(&c);
	if ( ses_mtx <= 0 ) {
		ER	er = (ER)ses_mtx;

		ses_mtx = 0;
		return er;
	}
	s = (SESSION *)Kmalloc(sizeof(SESSION));
	ses_tab = (SESSION **)Kcalloc(4, sizeof(SESSION *));
	if ( s == NULL || ses_tab == NULL ) {
		return E_NOMEM;
	}
	ses_cap = 4;
	knl_memset(s, 0, sizeof(*s));
	s->user = ob_user_system;
	s->crd = &knl_ob_crd_system;
	s->name = name_dup((CONST UB *)"システム", 12);
	s->state = OB_SES_ACTIVE;
	s->login = unix_now();
	s->serial = ses_serial_new();
	ses_uuid_fill(s);
	ses_tab[OB_SES_SYSTEM] = s;
	ses_active = OB_SES_SYSTEM;
	return E_OK;
}
