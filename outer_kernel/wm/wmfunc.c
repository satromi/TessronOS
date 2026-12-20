/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wmfunc.c
 *	The functions of 〈機能〉 on the window manager's side
 *	(docs/design/10-display.md 10.11.4, ts/wm.h knl_wmfunc_*): for
 *	each plain window, the items running processes put there (record
 *	OB_WR_FUNC) and the calls made there (OB_WR_FCALL), with the process
 *	that took each call and what the call grants it of the window, held
 *	under a lock of this file's own. The grants are looked at where the
 *	leave to watch other programs' windows is (peek_check,
 *	knl_wmobj_content_peek, knl_wmobj_reqq_peek) before the answer kept,
 *	and by the sandbox's gate (knl_sbx_granted).
 *
 *	Only the windows something was put on or called on have a table
 *	here (FNWIN), made on the first item or call and freed as the window
 *	closes. Nothing of the window layer's is called with the lock held:
 *	what is needed of the window (its UUID, its content) is read first,
 *	and the notices and the message line are given after it is let go.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include <ts/wm.h>
#include <ts/uuid.h>
#include <ts/proc.h>
#include <ts/time.h>
#include <ts/shc.h>
#include "obj/obj.h"
#include "wmobj.h"
#include <ts/dlog.h>

typedef struct {
	ID	pid;			/* the process that put it */
	UINT	flags;			/* OB_FN_CHANGES, OB_FN_SELECTION */
	UB	code[OB_FN_CODE_MAX];
	UB	name[OB_FN_NAME_MAX];
} FNITEM;

typedef struct {
	BOOL	used;
	T_OBWFCALL c;			/* as the record answers it */
	ID	forpid;			/* an item's call: the process that put the item, which alone takes it */
	UB	name[OB_FN_NAME_MAX];	/* an item's call: the item's name, for the message line */
	UD	made;			/* ns since start, when it was made (moved back by the tests) */
	TS_UUID	content;		/* the window's content when it was taken; zero none */
	TS_UUID	reqq;			/* and its queue of requests */
	/*
	 * The contents and the queues of the other windows that show the
	 * objects the call works on (OB_FN_T_OBJS), granted as the window's
	 * own are: a content and its queue each pair (Kmalloc); NULL none
	 */
	TS_UUID	*more;
	INT	nmore;
} FNCALL;

typedef struct fnwin {
	struct fnwin *next;
	INT	wid;
	TS_UUID	win;			/* the window's object: a number used again is another window */
	INT	lastcall;		/* the last call's number */
	INT	nitem;
	FNITEM	item[OB_FN_ITEMS];	/* in the order they were put */
	FNCALL	call[OB_FN_CALLS];
} FNWIN;

LOCAL volatile ID	fn_mtx = 0;
LOCAL FNWIN		*fn_list = NULL;
LOCAL volatile INT	fn_ncall = 0;	/* calls of every window, read without the lock */
LOCAL volatile INT	fn_nwait = 0;	/* of them, not yet taken */

#define LOCK()		tk_loc_mtx(fn_mtx, TMO_FEVR)
#define UNLOCK()	tk_unl_mtx(fn_mtx)

/* A call taken away, kept to be told once the lock is let go */
typedef struct {
	TS_UUID	win;
	TS_UUID	prog;
	UB	code[OB_FN_CODE_MAX];
	UB	name[OB_FN_NAME_MAX];
} FNGONE;

#define FN_GONE_MAX	16		/* told at one go; more wait for the next round */

/* Made on first use: the window layer comes up before anything is put or called */
LOCAL BOOL fn_ready( void )
{
	T_CMTX	cm;
	ID	m, none = 0;

	if ( fn_mtx > 0 ) {
		return TRUE;
	}
	knl_memset(&cm, 0, sizeof(cm));
	cm.mtxatr = TA_INHERIT;
	m = tk_cre_mtx(&cm);
	if ( m <= 0 ) {
		return FALSE;
	}
	if ( !__atomic_compare_exchange_n(&fn_mtx, &none, m, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		(void)tk_del_mtx(m);		/* another task made it first */
	}
	return TRUE;
}

LOCAL BOOL uuid_same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( a->d.hi == b->d.hi && a->d.lo == b->d.lo );
}

LOCAL BOOL uuid_zero( CONST TS_UUID *a )
{
	return (BOOL)( a->d.hi == 0 && a->d.lo == 0 );
}

LOCAL INT s_len( CONST UB *s, INT max )
{
	INT	n = 0;

	while ( n < max && s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL code_same( CONST UB *a, CONST UB *b )
{
	INT	i;

	for ( i = 0; i < OB_FN_CODE_MAX; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
		if ( a[i] == 0 ) return TRUE;
	}
	return TRUE;
}

/* Text copied into a field of max bytes, ending in a nought, not cut inside a letter of UTF-8 */
LOCAL void text_put( UB *to, INT max, CONST UB *from, INT len )
{
	if ( len > max - 1 ) {
		len = max - 1;
		while ( len > 0 && ( from[len] & 0xC0 ) == 0x80 ) len--;
	}
	knl_memcpy(to, from, len);
	knl_memset(to + len, 0, max - len);
}

LOCAL UD now_ns( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return ns;
}

/* The table of window wid whose object is win. Under the lock. */
LOCAL FNWIN *win_of( INT wid, CONST TS_UUID *win )
{
	FNWIN	*w;

	for ( w = fn_list; w != NULL; w = w->next ) {
		if ( w->wid == wid && uuid_same(&w->win, win) ) {
			return w;
		}
	}
	return NULL;
}

/* The same made when there is none: NULL no memory. Under the lock. */
LOCAL FNWIN *win_make( INT wid, CONST TS_UUID *win )
{
	FNWIN	*w = win_of(wid, win), **pp;

	if ( w != NULL ) {
		return w;
	}
	/* one of the same number left by a window that went unseen here: let go first */
	for ( pp = &fn_list; *pp != NULL; ) {
		if ( (*pp)->wid == wid ) {
			FNWIN	*old = *pp;
			INT	i;

			for ( i = 0; i < OB_FN_CALLS; i++ ) {
				if ( old->call[i].used ) {
					fn_ncall--;
					if ( old->call[i].c.state == OB_FN_WAIT ) fn_nwait--;
				}
				if ( old->call[i].more != NULL ) Kfree(old->call[i].more);
			}
			*pp = old->next;
			Kfree(old);
		} else {
			pp = &(*pp)->next;
		}
	}
	w = (FNWIN *)Kmalloc(sizeof(FNWIN));
	if ( w == NULL ) {
		return NULL;
	}
	knl_memset(w, 0, sizeof(*w));
	w->wid = wid;
	w->win = *win;
	w->next = fn_list;
	fn_list = w;
	return w;
}

LOCAL FNCALL *call_of( FNWIN *w, INT call )
{
	INT	i;

	for ( i = 0; w != NULL && i < OB_FN_CALLS; i++ ) {
		if ( w->call[i].used && w->call[i].c.call == call ) {
			return &w->call[i];
		}
	}
	return NULL;
}

/* A call taken off its window, what is told of it kept in g (NULL nothing). Under the lock. */
LOCAL void call_off( FNWIN *w, FNCALL *k, FNGONE *g )
{
	if ( g != NULL ) {
		g->win = w->win;
		g->prog = k->c.prog;
		knl_memcpy(g->code, k->c.code, OB_FN_CODE_MAX);
		knl_memcpy(g->name, k->name, OB_FN_NAME_MAX);
	}
	if ( k->c.state == OB_FN_WAIT ) {
		fn_nwait--;
	}
	fn_ncall--;
	if ( k->more != NULL ) Kfree(k->more);
	knl_memset(k, 0, sizeof(*k));
}

/*
 * The name a declared function shows: its label in the metadata of its
 * program object (tessronos.program.functions), read with the rights
 * of the task that asks. The code when it cannot be read.
 */
LOCAL void label_of( CONST TS_UUID *prog, CONST UB *code, UB *out, INT max )
{
	UB	*j = NULL;
	SZ	asz = 0;
	ID	key;
	INT	arr, pos, e, v, len;
	UB	c[OB_FN_CODE_MAX];

	text_put(out, max, code, s_len(code, OB_FN_CODE_MAX));
	if ( uuid_zero(prog) || ( key = ob_opn_obj(prog, OB_OP_ATRRD) ) <= 0 ) {
		return;
	}
	if ( ob_get_atv(key, (CONST UB *)"tessronos.program.functions", NULL, 0, &asz) >= E_OK
	  && asz > 0 && asz < 64 * 1024 && ( j = (UB *)Kmalloc(asz) ) != NULL
	  && ob_get_atv(key, (CONST UB *)"tessronos.program.functions", j, asz, &asz) >= E_OK ) {
		len = (INT)asz;
		arr = knl_oj_ws(j, len, 0);
		pos = arr;
		while ( arr >= 0 && arr < len && j[arr] == '[' && ( e = knl_oj_next(j, len, arr, &pos) ) >= 0 ) {
			v = knl_oj_member(j, len, e, "code");
			if ( v < 0 || knl_oj_str(j, len, v, c, sizeof(c)) <= 0 || !code_same(c, code) ) {
				continue;
			}
			v = knl_oj_member(j, len, e, "label");
			if ( v >= 0 ) {
				(void)knl_oj_str(j, len, v, out, max);
			}
			break;
		}
	}
	if ( j != NULL ) Kfree(j);
	(void)ob_cls_obj(key);
}

/* 「name」 and what follows, on the message line */
LOCAL void say_gone( CONST FNGONE *g, CONST char *tail )
{
	UB	name[OB_FN_NAME_MAX * 2];
	UB	msg[OB_FN_NAME_MAX * 2 + 64];
	INT	n = 0, i, l;

	if ( uuid_zero(&g->prog) ) {
		text_put(name, sizeof(name), g->name, s_len(g->name, OB_FN_NAME_MAX));
	} else {
		label_of(&g->prog, g->code, name, sizeof(name));
	}
	l = s_len(name, sizeof(name));
	knl_memcpy(msg, "\xE3\x80\x8C", 3);		/* 「 */
	n = 3;
	knl_memcpy(msg + n, name, l);
	n += l;
	knl_memcpy(msg + n, "\xE3\x80\x8D", 3);		/* 」 */
	n += 3;
	for ( i = 0; tail[i] != 0 && n < (INT)sizeof(msg) - 1; i++ ) {
		msg[n++] = (UB)tail[i];
	}
	msg[n] = 0;
	DLOG(WM, (UB *)"wmfunc: %s\n", msg);
	(void)wm_msg_put((CONST char *)msg);
}

/* The record of the calls changed: told to whoever watches it */
LOCAL void tell_calls( CONST TS_UUID *win, ID by, UINT how )
{
	knl_ob_post_by(win, win, OB_WR_FCALL, OB_E_CHANGE, NULL, by, how);
}

/*
 * The calls not taken in OB_FN_WAIT_MS taken away, and the person told
 * on the message line. From the input task's round, and as a call is
 * made or the menu asks what is busy, so that a window manager whose
 * input task is not running yet does not keep them. Not from within a
 * record read or written: telling the person reads the program object.
 */
LOCAL void expire( void )
{
	FNGONE	gone[FN_GONE_MAX];
	FNWIN	*w;
	UD	now;
	INT	i, n = 0;

	if ( fn_nwait <= 0 || fn_mtx <= 0 ) {
		return;
	}
	now = now_ns();
	LOCK();
	for ( w = fn_list; w != NULL && n < FN_GONE_MAX; w = w->next ) {
		for ( i = 0; i < OB_FN_CALLS && n < FN_GONE_MAX; i++ ) {
			FNCALL	*k = &w->call[i];

			if ( k->used && k->c.state == OB_FN_WAIT
			  && now - k->made >= (UD)OB_FN_WAIT_MS * 1000000ULL ) {
				call_off(w, k, &gone[n++]);
			}
		}
	}
	UNLOCK();
	for ( i = 0; i < n; i++ ) {
		tell_calls(&gone[i].win, 0, OB_BY_PERSON);
		say_gone(&gone[i], "\xE3\x81\x8C\xE5\xBF\x9C\xE7\xAD\x94\xE3\x81\x97\xE3\x81\xBE\xE3\x81\x9B\xE3\x82\x93"
				   "\xE3\x81\xA7\xE3\x81\x97\xE3\x81\x9F");	/* が応答しませんでした */
	}
}

EXPORT void knl_wmfunc_tick( void )
{
	expire();
}

/* The content header's serial now (T_SHCHEAD.serial), 0 when it cannot be read */
LOCAL UW serial_of( CONST TS_UUID *content )
{
	T_SHCHEAD	h;
	SZ		asz = 0;
	ID		key;
	UW		s = 0;

	if ( uuid_zero(content) || ( key = ob_opn_obj(content, OB_OP_READ) ) <= 0 ) {
		return 0;
	}
	if ( ob_rea_rec(key, SHC_R_HEAD, 0, &h, sizeof(h), &asz) >= E_OK && asz == (SZ)sizeof(h)
	  && h.magic == SHC_MAGIC ) {
		s = h.serial;
	}
	(void)ob_cls_obj(key);
	return s;
}

EXPORT ER knl_wmfunc_call( INT wid, CONST UB *code, CONST TS_UUID *prog, ID by, UINT how, INT *p_call )
{
	return knl_wmfunc_make(wid, code, prog, by, how, OB_FN_T_WHOLE, p_call);
}

EXPORT ID knl_wmfunc_taker( INT wid, INT call )
{
	TS_UUID	win;
	FNCALL	*k;
	ID	pid = E_NOEXS;

	if ( fn_mtx <= 0 || wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	LOCK();
	k = call_of(win_of(wid, &win), call);
	if ( k != NULL ) {
		pid = ( k->c.state == OB_FN_RUN ) ? k->c.pid : 0;
	}
	UNLOCK();
	return pid;
}

EXPORT ER knl_wmfunc_grant_more( INT wid, INT call, CONST TS_UUID *content, CONST TS_UUID *reqq )
{
	TS_UUID	win, *m;
	FNCALL	*k;
	ER	er = E_NOEXS;

	if ( content == NULL ) {
		return E_PAR;
	}
	if ( fn_mtx <= 0 || wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	LOCK();
	k = call_of(win_of(wid, &win), call);
	if ( k != NULL ) {
		m = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * 2 * (SZ)( k->nmore + 1 ));
		if ( m == NULL ) {
			er = E_NOMEM;
		} else {
			if ( k->nmore > 0 ) knl_memcpy(m, k->more, sizeof(TS_UUID) * 2 * (SZ)k->nmore);
			if ( k->more != NULL ) Kfree(k->more);
			m[k->nmore * 2] = *content;
			if ( reqq != NULL ) m[k->nmore * 2 + 1] = *reqq;
			else knl_memset(&m[k->nmore * 2 + 1], 0, sizeof(TS_UUID));
			k->more = m;
			k->nmore++;
			er = E_OK;
		}
	}
	UNLOCK();
	return er;
}

EXPORT ER knl_wmfunc_make( INT wid, CONST UB *code, CONST TS_UUID *prog, ID by, UINT how, UINT target,
			   INT *p_call )
{
	TS_UUID		win;
	T_OBWCONT	ct;
	T_OBNTM		n;
	FNWIN		*w;
	FNCALL		*k = NULL;
	ID		forpid = 0;
	UW		serial;
	INT		i, nb, num = 0;
	ER		er = E_OK;

	if ( code == NULL || code[0] == 0 || ( nb = s_len(code, OB_FN_CODE_MAX) ) >= OB_FN_CODE_MAX ) {
		return E_PAR;
	}
	if ( !fn_ready() ) {
		return E_NOMEM;
	}
	if ( wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	expire();
	serial = knl_wmobj_content_of(wid, &ct) ? serial_of(&ct.content) : 0;
	LOCK();
	w = ( prog != NULL ) ? win_make(wid, &win) : win_of(wid, &win);
	if ( w == NULL ) {
		er = ( prog != NULL ) ? E_NOMEM : E_NOEXS;
		goto out;
	}
	if ( prog == NULL ) {
		for ( i = 0; i < w->nitem && !code_same(w->item[i].code, code); i++ ) ;
		if ( i == w->nitem ) {
			er = E_NOEXS;
			goto out;
		}
		forpid = w->item[i].pid;
	}
	for ( i = 0; i < OB_FN_CALLS; i++ ) {
		FNCALL	*c = &w->call[i];

		if ( !c->used ) {
			if ( k == NULL ) k = c;
			continue;
		}
		if ( code_same(c->c.code, code)
		  && ( ( prog != NULL && uuid_same(&c->c.prog, prog) )
		    || ( prog == NULL && uuid_zero(&c->c.prog) && c->forpid == forpid ) ) ) {
			er = E_BUSY;		/* the same function there has not ended */
			goto out;
		}
	}
	if ( k == NULL ) {
		er = E_LIMIT;
		goto out;
	}
	knl_memset(k, 0, sizeof(*k));
	k->used = TRUE;
	num = ++w->lastcall;
	k->c.call = num;
	k->c.state = OB_FN_WAIT;
	k->c.by = ( by > 0 ) ? by : 0;
	k->c.how = how;
	k->c.permille = -1;
	k->c.serial = serial;
	k->c.target = ( target <= OB_FN_T_OBJS ) ? target : OB_FN_T_WHOLE;
	k->made = now_ns();
	k->c.when = k->made;
	if ( prog != NULL ) {
		k->c.prog = *prog;
	}
	knl_memcpy(k->c.code, code, nb);
	k->forpid = forpid;
	if ( prog == NULL ) {
		for ( i = 0; i < w->nitem && !code_same(w->item[i].code, code); i++ ) ;
		knl_memcpy(k->name, w->item[i].name, OB_FN_NAME_MAX);
	}
	fn_ncall++;
	fn_nwait++;
out:
	UNLOCK();
	if ( er < E_OK ) {
		return er;
	}
	if ( p_call != NULL ) {
		*p_call = num;
	}
	tell_calls(&win, 0, OB_BY_PERSON);
	if ( prog == NULL ) {
		/* the process that put the item, alone, is told the call (knl_ob_post_by with OB_E_FUNC) */
		knl_memset(&n, 0, sizeof(n));
		n.code = (UINT)num;
		n.when = now_ns();
		knl_ob_post_by(&win, &win, OB_WR_FCALL, OB_E_FUNC, &n, forpid, how);
	}
	return E_OK;
}

EXPORT void knl_wmfunc_drop( INT wid, INT call, ER er )
{
	TS_UUID	win;
	FNWIN	*w;
	FNCALL	*k;
	BOOL	gone = FALSE;

	if ( fn_mtx <= 0 || wm_obj_uuid(wid, &win) < E_OK ) {
		return;
	}
	LOCK();
	w = win_of(wid, &win);
	k = call_of(w, call);
	if ( k != NULL && k->c.state == OB_FN_WAIT ) {
		call_off(w, k, NULL);
		gone = TRUE;
	}
	UNLOCK();
	if ( gone ) {
		DLOG(WM, (UB *)"wmfunc: window %d: call %d taken away (%d)\n", wid, call, (INT)er);
		tell_calls(&win, 0, OB_BY_PERSON);
	}
}

/*
 * Whether process pid, of the program object prog (NULL not known),
 * holds a call that grants it what of the object uuid (NULL: of
 * anything). Under the lock.
 */
LOCAL BOOL grants( ID pid, CONST TS_UUID *prog, CONST TS_UUID *uuid, UINT what )
{
	FNWIN	*w;
	INT	i, j;

	for ( w = fn_list; w != NULL; w = w->next ) {
		for ( i = 0; i < OB_FN_CALLS; i++ ) {
			FNCALL	*k = &w->call[i];

			if ( !k->used ) {
				continue;
			}
			if ( k->c.state == OB_FN_WAIT ) {
				/* waiting: its window alone, to whoever may take it */
				if ( ( what & WM_FN_GRANT_TAKE ) == 0 || ( what & WM_FN_GRANT_WIN ) == 0 ) continue;
				if ( uuid_zero(&k->c.prog) ? ( k->forpid != pid )
				   : ( prog == NULL || !uuid_same(&k->c.prog, prog) ) ) continue;
				if ( uuid == NULL || uuid_same(uuid, &w->win) ) return TRUE;
				continue;
			}
			if ( k->c.pid != pid ) {
				continue;
			}
			if ( uuid == NULL ) {
				return TRUE;
			}
			if ( ( what & ( WM_FN_GRANT_WIN | WM_FN_GRANT_SUB ) ) != 0 && uuid_same(uuid, &w->win) ) {
				return TRUE;
			}
			if ( ( what & WM_FN_GRANT_CONTENT ) != 0 && !uuid_zero(&k->content)
			  && uuid_same(uuid, &k->content) ) {
				return TRUE;
			}
			if ( ( what & WM_FN_GRANT_REQQ ) != 0 && !uuid_zero(&k->reqq) && uuid_same(uuid, &k->reqq) ) {
				return TRUE;
			}
			for ( j = 0; j < k->nmore; j++ ) {
				CONST TS_UUID	*m = &k->more[j * 2];

				if ( ( what & WM_FN_GRANT_CONTENT ) != 0 && !uuid_zero(&m[0]) && uuid_same(uuid, &m[0]) ) {
					return TRUE;
				}
				if ( ( what & WM_FN_GRANT_REQQ ) != 0 && !uuid_zero(&m[1]) && uuid_same(uuid, &m[1]) ) {
					return TRUE;
				}
			}
		}
	}
	return FALSE;
}

EXPORT BOOL knl_wmfunc_granted( CONST TS_UUID *uuid, UINT what )
{
	TS_UUID	proc, prog;
	BOOL	has_prog = FALSE, yes;
	ID	pid;

	if ( fn_ncall <= 0 || fn_mtx <= 0 || ( pid = ts_get_pid() ) <= 0 ) {
		return FALSE;
	}
	if ( ( what & WM_FN_GRANT_TAKE ) != 0 ) {
		has_prog = (BOOL)( knl_prc_uuid(pid, &proc, &prog) >= E_OK && !uuid_zero(&prog) );
	}
	LOCK();
	yes = grants(pid, has_prog ? &prog : NULL, uuid, what);
	UNLOCK();
	return yes;
}

EXPORT ER knl_wmfunc_item( INT wid, INT i, T_OBWFITEM *item )
{
	TS_UUID	win;
	FNWIN	*w;
	ER	er = E_NOEXS;

	if ( item == NULL || i < 0 ) {
		return E_PAR;
	}
	if ( fn_mtx <= 0 || wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	LOCK();
	w = win_of(wid, &win);
	if ( w != NULL && i < w->nitem ) {
		knl_memset(item, 0, sizeof(*item));
		item->pid = w->item[i].pid;
		item->flags = w->item[i].flags;
		knl_memcpy(item->code, w->item[i].code, OB_FN_CODE_MAX);
		knl_memcpy(item->name, w->item[i].name, OB_FN_NAME_MAX);
		er = E_OK;
	}
	UNLOCK();
	return er;
}

EXPORT BOOL knl_wmfunc_busy( INT wid, CONST TS_UUID *prog, CONST UB *code, ID pid )
{
	TS_UUID	win;
	FNWIN	*w;
	INT	i;
	BOOL	busy = FALSE;

	if ( fn_ncall <= 0 || fn_mtx <= 0 || code == NULL || wm_obj_uuid(wid, &win) < E_OK ) {
		return FALSE;
	}
	expire();
	LOCK();
	w = win_of(wid, &win);
	for ( i = 0; w != NULL && i < OB_FN_CALLS && !busy; i++ ) {
		FNCALL	*k = &w->call[i];

		busy = (BOOL)( k->used && code_same(k->c.code, code)
			    && ( ( prog != NULL && uuid_same(&k->c.prog, prog) )
			      || ( prog == NULL && uuid_zero(&k->c.prog) && k->forpid == pid ) ) );
	}
	UNLOCK();
	return busy;
}

EXPORT ER knl_wmfunc_read( INT wid, INT recno, void *buf, SZ size, SZ *p_asz )
{
	TS_UUID	win;
	FNWIN	*w;
	SZ	n = 0;
	INT	i;

	if ( p_asz != NULL ) *p_asz = 0;
	if ( recno != OB_WR_FUNC && recno != OB_WR_FCALL ) {
		return E_PAR;
	}
	if ( buf == NULL && size > 0 ) {
		return E_PAR;
	}
	if ( wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	if ( fn_mtx <= 0 ) {
		return E_OK;			/* nothing ever put or called: empty */
	}
	LOCK();
	w = win_of(wid, &win);
	if ( w != NULL && recno == OB_WR_FUNC ) {
		for ( i = 0; i < w->nitem && n + (SZ)sizeof(T_OBWFITEM) <= size; i++ ) {
			T_OBWFITEM	*it = (T_OBWFITEM *)( (UB *)buf + n );

			knl_memset(it, 0, sizeof(*it));
			it->pid = w->item[i].pid;
			it->flags = w->item[i].flags;
			knl_memcpy(it->code, w->item[i].code, OB_FN_CODE_MAX);
			knl_memcpy(it->name, w->item[i].name, OB_FN_NAME_MAX);
			n += (SZ)sizeof(T_OBWFITEM);
		}
	} else if ( w != NULL ) {
		/* in the order they were made: by number */
		INT	last = 0;

		for ( ;; ) {
			FNCALL	*next = NULL;

			for ( i = 0; i < OB_FN_CALLS; i++ ) {
				if ( w->call[i].used && w->call[i].c.call > last
				  && ( next == NULL || w->call[i].c.call < next->c.call ) ) {
					next = &w->call[i];
				}
			}
			if ( next == NULL || n + (SZ)sizeof(T_OBWFCALL) > size ) {
				break;
			}
			knl_memcpy((UB *)buf + n, &next->c, sizeof(T_OBWFCALL));
			n += (SZ)sizeof(T_OBWFCALL);
			last = next->c.call;
		}
	}
	UNLOCK();
	if ( p_asz != NULL ) *p_asz = n;
	return E_OK;
}

/* Record OB_WR_FUNC written by process me: the leave to work others' windows was asked before */
LOCAL ER item_write( INT wid, CONST TS_UUID *win, ID me, CONST void *buf, SZ size )
{
	T_OBWFUNC	f;
	FNWIN		*w;
	INT		i, nb;
	ER		er = E_OK;

	if ( buf == NULL || size < (SZ)sizeof(f) ) {
		return E_PAR;
	}
	knl_memcpy(&f, buf, sizeof(f));
	nb = s_len(f.code, OB_FN_CODE_MAX);
	if ( nb == 0 || nb >= OB_FN_CODE_MAX || ( f.op != OB_FN_ADD && f.op != OB_FN_DEL )
	  || ( f.flags & ~(UINT)( OB_FN_CHANGES | OB_FN_SELECTION ) ) != 0 ) {
		return E_PAR;
	}
	LOCK();
	w = ( f.op == OB_FN_ADD ) ? win_make(wid, win) : win_of(wid, win);
	if ( w == NULL ) {
		er = ( f.op == OB_FN_ADD ) ? E_NOMEM : E_NOEXS;
		goto out;
	}
	for ( i = 0; i < w->nitem && !code_same(w->item[i].code, f.code); i++ ) ;
	if ( i < w->nitem && w->item[i].pid != me ) {
		/* a code names one item of the window: the call chosen names it by the code alone */
		er = ( f.op == OB_FN_ADD ) ? E_OBJ : E_NOEXS;
		goto out;
	}
	if ( f.op == OB_FN_DEL ) {
		if ( i == w->nitem ) {
			er = E_NOEXS;
			goto out;
		}
		for ( ; i + 1 < w->nitem; i++ ) {
			w->item[i] = w->item[i + 1];
		}
		w->nitem--;
		goto out;
	}
	if ( i == w->nitem ) {
		if ( w->nitem >= OB_FN_ITEMS ) {
			er = E_LIMIT;
			goto out;
		}
		w->nitem++;
	}
	knl_memset(&w->item[i], 0, sizeof(FNITEM));
	w->item[i].pid = me;
	w->item[i].flags = f.flags;
	knl_memcpy(w->item[i].code, f.code, nb);
	{
		CONST UB	*nm = (CONST UB *)buf + sizeof(f);
		SZ		rest = size - (SZ)sizeof(f);

		text_put(w->item[i].name, OB_FN_NAME_MAX, nm,
			 s_len(nm, ( rest < OB_FN_NAME_MAX * 4 ) ? (INT)rest : OB_FN_NAME_MAX * 4));
	}
out:
	UNLOCK();
	if ( er >= E_OK ) {
		knl_ob_post_by(win, win, OB_WR_FUNC, OB_E_CHANGE, NULL, me, OB_BY_WRITE);
	}
	return er;
}

/* Record OB_WR_FCALL written by process me: only the process that is to take the call */
LOCAL ER call_write( INT wid, CONST TS_UUID *win, ID me, CONST void *buf, SZ size )
{
	T_OBWFSET	s;
	T_OBWCONT	ct;
	TS_UUID		proc, prog;
	BOOL		has_prog, has_ct;
	FNWIN		*w;
	FNCALL		*k;
	ER		er = E_OK;

	if ( buf == NULL || size < (SZ)sizeof(s) ) {
		return E_PAR;
	}
	knl_memcpy(&s, buf, sizeof(s));
	if ( s.op != OB_FN_TAKE && s.op != OB_FN_STEP && s.op != OB_FN_END ) {
		return E_PAR;
	}
	has_prog = (BOOL)( me > 0 && knl_prc_uuid(me, &proc, &prog) >= E_OK && !uuid_zero(&prog) );
	has_ct = ( s.op == OB_FN_TAKE ) ? knl_wmobj_content_of(wid, &ct) : FALSE;
	LOCK();
	w = win_of(wid, win);
	k = call_of(w, s.call);
	if ( k == NULL ) {
		er = E_NOEXS;
	} else if ( s.op == OB_FN_TAKE ) {
		if ( k->c.state == OB_FN_RUN ) {
			er = ( k->c.pid == me ) ? E_OK : E_BUSY;
		} else if ( me <= 0 || ( uuid_zero(&k->c.prog) ? ( k->forpid != me )
					  : ( !has_prog || !uuid_same(&k->c.prog, &prog) ) ) ) {
			er = E_OACV;		/* neither the program that declared it nor the item's process */
		} else {
			k->c.state = OB_FN_RUN;
			k->c.pid = me;
			fn_nwait--;
			if ( has_ct ) {
				k->content = ct.content;
				k->reqq = ct.reqq;
			}
		}
	} else if ( k->c.state != OB_FN_RUN || k->c.pid != me ) {
		er = E_OACV;
	} else if ( s.op == OB_FN_STEP ) {
		k->c.permille = ( s.value < 0 ) ? -1 : ( s.value > 1000 ) ? 1000 : s.value;
	} else {
		call_off(w, k, NULL);	/* the grant ends with it */
	}
	UNLOCK();
	if ( er >= E_OK ) {
		tell_calls(win, me, OB_BY_WRITE);
	}
	return er;
}

EXPORT ER knl_wmfunc_write( INT wid, INT recno, CONST void *buf, SZ size )
{
	TS_UUID	win;
	ID	me = ts_get_pid();

	if ( recno != OB_WR_FUNC && recno != OB_WR_FCALL ) {
		return E_PAR;
	}
	if ( !fn_ready() ) {
		return E_NOMEM;
	}
	if ( wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	if ( me < 0 ) {
		me = 0;
	}
	return ( recno == OB_WR_FUNC ) ? item_write(wid, &win, me, buf, size)
				       : call_write(wid, &win, me, buf, size);
}

/* Whether process pid ended abnormally (a fault, ts_ter_prc): its end code is an abort's */
LOCAL BOOL ended_badly( ID pid )
{
	T_RPRC	r;

	knl_memset(&r, 0, sizeof(r));
	return (BOOL)( ts_ref_prc(pid, &r) >= E_OK && r.exitcd < 0 );
}

EXPORT void knl_wmfunc_prc_end( ID pid )
{
	FNGONE	gone[FN_GONE_MAX];
	TS_UUID	changed[FN_GONE_MAX];
	BOOL	bad, more = TRUE;
	FNWIN	*w;
	INT	i, j, n, nc;

	if ( fn_mtx <= 0 || pid <= 0 ) {
		return;
	}
	bad = ended_badly(pid);
	while ( more ) {
		more = FALSE;
		n = 0;
		nc = 0;
		LOCK();
		for ( w = fn_list; w != NULL; w = w->next ) {
			BOOL	touched = FALSE;

			if ( nc >= FN_GONE_MAX || n >= FN_GONE_MAX ) {
				more = TRUE;
				break;
			}
			for ( i = 0, j = 0; i < w->nitem; i++ ) {
				if ( w->item[i].pid != pid ) {
					w->item[j++] = w->item[i];
				} else {
					touched = TRUE;
				}
			}
			w->nitem = j;
			for ( i = 0; i < OB_FN_CALLS && n < FN_GONE_MAX; i++ ) {
				FNCALL	*k = &w->call[i];

				if ( !k->used ) {
					continue;
				}
				if ( k->c.state == OB_FN_RUN && k->c.pid == pid ) {
					call_off(w, k, &gone[n++]);
					touched = TRUE;
				} else if ( k->c.state == OB_FN_WAIT && uuid_zero(&k->c.prog) && k->forpid == pid ) {
					call_off(w, k, NULL);	/* an item's call nobody can take now */
					touched = TRUE;
				}
			}
			if ( touched ) {
				changed[nc++] = w->win;
			}
		}
		UNLOCK();
		for ( i = 0; i < nc; i++ ) {
			knl_ob_post(&changed[i], OB_WR_FUNC, OB_E_CHANGE, NULL);
			tell_calls(&changed[i], 0, OB_BY_PERSON);
		}
		for ( i = 0; i < n && bad; i++ ) {
			say_gone(&gone[i], "\xE3\x81\x8C\xE9\x80\x94\xE4\xB8\xAD\xE3\x81\xA7\xE7\xB5\x82\xE3\x82\x8F"
					   "\xE3\x82\x8A\xE3\x81\xBE\xE3\x81\x97\xE3\x81\x9F");	/* が途中で終わりました */
		}
	}
}

EXPORT void knl_wmfunc_win_end( INT wid )
{
	FNWIN	**pp, *w;
	INT	i;

	if ( fn_mtx <= 0 ) {
		return;
	}
	LOCK();
	for ( pp = &fn_list; *pp != NULL; ) {
		if ( (*pp)->wid != wid ) {
			pp = &(*pp)->next;
			continue;
		}
		w = *pp;
		for ( i = 0; i < OB_FN_CALLS; i++ ) {
			if ( w->call[i].used ) {
				call_off(w, &w->call[i], NULL);	/* the takers are told OB_E_DELETE by the window */
			}
		}
		*pp = w->next;
		Kfree(w);
	}
	UNLOCK();
}

#ifdef USE_KTEST
/* tests/ktest/ktest_func.c: call `call` of window wid made ms earlier, as if that long had gone */
EXPORT ER knl_wmfunc_age( INT wid, INT call, UINT ms )
{
	TS_UUID	win;
	FNCALL	*k;
	ER	er = E_NOEXS;

	if ( fn_mtx <= 0 || wm_obj_uuid(wid, &win) < E_OK ) {
		return E_NOEXS;
	}
	LOCK();
	k = call_of(win_of(wid, &win), call);
	if ( k != NULL ) {
		k->made -= (UD)ms * 1000000ULL;
		er = E_OK;
	}
	UNLOCK();
	return er;
}

/* The calls of every window, and of them those not taken (*p_wait) */
EXPORT INT knl_wmfunc_count( INT *p_wait )
{
	if ( p_wait != NULL ) *p_wait = fn_nwait;
	return fn_ncall;
}
#endif
