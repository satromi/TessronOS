/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obnote.c
 *	システムの知らせ: the failures the kernel and the drivers find that
 *	the person has to know about (include/ts/sysnote.h, design 11.28.1)
 *
 *	knl_sys_note copies what it is given into a table of SN_MAX notices
 *	and returns. The table is held by a spin lock of its own, under which
 *	nothing else is called, so that a driver may call it holding any lock
 *	of its own. A notice with the same key and the same object as one in
 *	the table takes that one's place and becomes the newest; when the
 *	table is full the oldest goes. Each notice is given a serial that
 *	only grows, the one it took the place of included, so that whoever
 *	read the table knows what is new by its serial.
 *
 *	The notices are not told to anyone from the caller's task, which may
 *	hold the locks of the object layer: a task of this module is woken
 *	and tells those who watch the system object a change of its record
 *	OB_SYS_NOTE (knl_ob_post, OB_E_CHANGE). The desktop waits for that
 *	notice at its port and reads the record (knl_sysnote_text).
 *
 *	What the record shows depends on who reads it: the system's tasks
 *	(the desktop) every notice; a process the notices for its user, and
 *	those for every person once its user is logged in (has a session).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/sysnote.h>
#include "obj.h"
#include <ts/dlog.h>


#define SN_MAX		32		/* notices kept */
#define SN_KEY_MAX	32		/* bytes of a key, with its nought */
#define SN_TITLE_MAX	160		/* of a title */
#define SN_TEXT_MAX	512		/* of the text (three lines and some) */

typedef struct {
	UW	seq;			/* 0: the slot is free */
	INT	level;
	BOOL	has_person, has_obj;
	TS_UUID	person, obj;
	UW	when;			/* ms since the machine started */
	char	key[SN_KEY_MAX];
	char	title[SN_TITLE_MAX];
	char	text[SN_TEXT_MAX];
} SNOTE;

LOCAL SNOTE	sn_tab[SN_MAX];
LOCAL T_SPLOCK	sn_lock;		/* zero: free */
LOCAL UW	sn_seq = 0;		/* the serial given last */
LOCAL UW	sn_lost = 0;		/* notices dropped for want of room, ever */
LOCAL ID	sn_sem = 0;		/* wakes the task that tells the change */
LOCAL volatile UW sn_due = 0;		/* a change not yet told */

LOCAL BOOL same_uuid( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( a->d.hi == b->d.hi && a->d.lo == b->d.lo );
}

/* The bytes of the UTF-8 letter that starts with c */
LOCAL INT u8_len( UB c )
{
	if ( c < 0x80 ) return 1;
	if ( ( c & 0xE0 ) == 0xC0 ) return 2;
	if ( ( c & 0xF0 ) == 0xE0 ) return 3;
	return 4;
}

/*
 * s copied into d of max bytes, cut at a whole letter: a tab made a
 * space, a line feed kept only when lines is TRUE (a space otherwise),
 * other control letters left out
 */
LOCAL void copy_text( char *d, INT max, CONST char *s, BOOL lines )
{
	INT	k = 0;

	if ( s == NULL ) {
		d[0] = 0;
		return;
	}
	while ( *s != 0 ) {
		UB	c = (UB)*s;
		INT	l = u8_len(c), i;

		if ( c < 0x20 ) {
			if ( k + 1 >= max ) break;
			if ( c == '\n' && lines ) {
				d[k++] = '\n';
			} else if ( c == '\t' || c == '\n' ) {
				d[k++] = ' ';
			}
			s++;
			continue;
		}
		if ( k + l >= max ) break;
		for ( i = 0; i < l && s[i] != 0; i++ ) d[k + i] = s[i];
		if ( i < l ) break;		/* a letter cut short at the end of s */
		k += l;
		s += l;
	}
	d[k] = 0;
}

LOCAL UW now_ms( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return (UW)t.lo;
}

EXPORT void knl_sys_note( INT level, CONST char *key, CONST TS_UUID *person,
			  CONST TS_UUID *obj, CONST char *title, CONST char *text )
{
	SNOTE	n;
	UINT	im;
	INT	i, at = -1, old = -1;

	if ( key == NULL || title == NULL ) {
		return;
	}
	/* made outside the lock: under it, only the table is touched */
	knl_memset(&n, 0, sizeof(n));
	n.level = ( level < SN_INFO ) ? SN_INFO : ( level > SN_ERROR ) ? SN_ERROR : level;
	n.has_person = (BOOL)( person != NULL );
	if ( person != NULL ) n.person = *person;
	n.has_obj = (BOOL)( obj != NULL );
	if ( obj != NULL ) n.obj = *obj;
	n.when = now_ms();
	copy_text(n.key, sizeof(n.key), key, FALSE);
	copy_text(n.title, sizeof(n.title), title, FALSE);
	copy_text(n.text, sizeof(n.text), text, TRUE);

	ISpinLock(&sn_lock, &im);
	for ( i = 0; i < SN_MAX; i++ ) {
		SNOTE	*e = &sn_tab[i];

		if ( e->seq == 0 ) {
			if ( at < 0 ) at = i;
			continue;
		}
		if ( knl_strcmp(e->key, n.key) == 0 && e->has_obj == n.has_obj
		  && ( !n.has_obj || same_uuid(&e->obj, &n.obj) ) ) {
			at = i;			/* the same failure: its place taken */
			old = -2;
			break;
		}
		if ( old == -1 || (W)( e->seq - sn_tab[old].seq ) < 0 ) {
			old = i;
		}
	}
	if ( at < 0 ) {
		at = old;			/* full: the oldest goes */
		sn_lost++;
	}
	if ( ++sn_seq == 0 ) sn_seq = 1;
	n.seq = sn_seq;
	sn_tab[at] = n;
	ISpinUnlock(&sn_lock, &im);

	DLOG(SYS, (UB *)"sysnote %u [%d] %s: %s%s%s\n", (UINT)n.seq, (INT)n.level, n.key, n.title,
		  ( n.text[0] != 0 ) ? " -- " : "", n.text);
	__atomic_store_n(&sn_due, 1, __ATOMIC_SEQ_CST);
	if ( sn_sem > 0 ) {
		(void)tk_sig_sem(sn_sem, 1);
	}
}

/* A UUID as text, not quoted */
LOCAL INT put_uuid( UB *t, INT n, INT max, CONST TS_UUID *u )
{
	char	s[TS_UUID_STRLEN + 1];

	if ( ts_uuid_to_str(u, s, sizeof(s)) < E_OK ) {
		return -1;
	}
	return knl_oj_put(t, n, max, s);
}

/*
 * The text of the notices as the reader sees them, in the order they
 * came, as lines of "key value" (include/ts/conf.h):
 *
 *	SEQ	the serial given last
 *	LOST	how many were dropped for want of room since the start
 *	then for each notice:
 *	NOTE	its serial
 *	LEVEL	SN_INFO, SN_WARN, SN_ERROR (0, 1, 2)
 *	KEY	its key
 *	PERSON	the user it is for (left out: every person)
 *	OBJ	the object it is about (left out: none)
 *	WHEN	ms since the machine started
 *	TITLE	its title
 *	TEXT	a line of what it says, one for each line
 *
 * all: every notice; otherwise those for user, and those for every
 * person when loggedin.
 */
LOCAL INT notes_text( BOOL all, CONST TS_UUID *user, BOOL loggedin, UB *t, INT max )
{
	SNOTE	*cp;
	UW	seq, lost;
	INT	cnt = 0, i, j, n;
	UINT	im;

	/* a copy taken under the lock, the text made from it outside */
	cp = (SNOTE *)Kmalloc(sizeof(SNOTE) * SN_MAX);
	if ( cp == NULL ) {
		return E_NOMEM;
	}
	ISpinLock(&sn_lock, &im);
	for ( i = 0; i < SN_MAX; i++ ) {
		SNOTE	*e = &sn_tab[i];

		if ( e->seq == 0 ) continue;
		if ( !all && ( e->has_person ? ( user == NULL || !same_uuid(&e->person, user) ) : !loggedin ) ) {
			continue;
		}
		cp[cnt++] = *e;
	}
	seq = sn_seq;
	lost = sn_lost;
	ISpinUnlock(&sn_lock, &im);

	/* oldest first */
	for ( i = 1; i < cnt; i++ ) {
		SNOTE	x = cp[i];

		for ( j = i; j > 0 && (W)( cp[j - 1].seq - x.seq ) > 0; j-- ) cp[j] = cp[j - 1];
		cp[j] = x;
	}
	n = knl_oj_put(t, 0, max, "SEQ\t");
	n = knl_oj_put_num(t, n, max, (D)seq);
	n = knl_oj_put(t, n, max, "\nLOST\t");
	n = knl_oj_put_num(t, n, max, (D)lost);
	n = knl_oj_put(t, n, max, "\n");
	for ( i = 0; i < cnt && n >= 0; i++ ) {
		SNOTE	*e = &cp[i];
		char	*s, *l;

		n = knl_oj_put(t, n, max, "NOTE\t");
		n = knl_oj_put_num(t, n, max, (D)e->seq);
		n = knl_oj_put(t, n, max, "\nLEVEL\t");
		n = knl_oj_put_num(t, n, max, (D)e->level);
		n = knl_oj_put(t, n, max, "\nKEY\t");
		n = knl_oj_put(t, n, max, e->key);
		if ( e->has_person ) {
			n = knl_oj_put(t, n, max, "\nPERSON\t");
			n = put_uuid(t, n, max, &e->person);
		}
		if ( e->has_obj ) {
			n = knl_oj_put(t, n, max, "\nOBJ\t");
			n = put_uuid(t, n, max, &e->obj);
		}
		n = knl_oj_put(t, n, max, "\nWHEN\t");
		n = knl_oj_put_num(t, n, max, (D)e->when);
		n = knl_oj_put(t, n, max, "\nTITLE\t");
		n = knl_oj_put(t, n, max, e->title);
		n = knl_oj_put(t, n, max, "\n");
		for ( s = e->text; *s != 0 && n >= 0; s = ( *l != 0 ) ? l + 1 : l ) {
			char	c;

			for ( l = s; *l != 0 && *l != '\n'; l++ ) {
				;
			}
			c = *l;
			*l = 0;
			n = knl_oj_put(t, n, max, "TEXT\t");
			n = knl_oj_put(t, n, max, s);
			n = knl_oj_put(t, n, max, "\n");
			*l = c;
		}
	}
	Kfree(cp);
	return n;
}

/* Record OB_SYS_NOTE of the system object, as the calling process sees it (obsys.c) */
EXPORT INT knl_sysnote_text( UB *t, INT max )
{
	ID		pid = ts_get_pid();
	CONST T_OBCRD	*crd = knl_ob_crd_of(pid);

	if ( pid <= 0 || crd == NULL || same_uuid(&crd->user, &ob_user_system) ) {
		return notes_text(TRUE, NULL, TRUE, t, max);
	}
	return notes_text(FALSE, &crd->user, (BOOL)( knl_ses_of_user(&crd->user) > 0 ), t, max);
}

/* The task that tells the changes: out of every caller's locks */
LOCAL void sn_task( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		(void)tk_wai_sem(sn_sem, 1, TMO_FEVR);
		while ( __atomic_exchange_n(&sn_due, 0, __ATOMIC_SEQ_CST) != 0 ) {
			knl_ob_post(&ob_uuid_system, OB_SYS_NOTE, OB_E_CHANGE, NULL);
			DLOG(SYS, (UB *)"sysnote: the change told\n");
		}
	}
}

/*
 * A session made active -- a person logged in, or back from the lock --
 * changes what the record shows a process of that person (those for
 * every person), and is when the desktop shows what waited: told as a
 * change of the record. Called out of the sessions' lock (knl_ses_hook).
 */
LOCAL void sn_ses_hook( UINT ev, ID sid, ID other, CONST TS_UUID *user )
{
	(void)sid;
	(void)other;
	(void)user;
	if ( ev == OB_SES_EV_SWITCH ) {
		__atomic_store_n(&sn_due, 1, __ATOMIC_SEQ_CST);
		if ( sn_sem > 0 ) {
			(void)tk_sig_sem(sn_sem, 1);
		}
	}
}

/* At the start of the object layer (knl_ob_init): the task made; what came before it, told */
EXPORT ER knl_sysnote_init( void )
{
	T_CSEM	cs;
	T_CTSK	ct;
	ID	tid;
	ER	er;

	if ( sn_sem > 0 ) {
		return E_OK;
	}
	knl_memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO | TA_FIRST;
	cs.isemcnt = 0;
	cs.maxsem = 1;
	sn_sem = tk_cre_sem(&cs);
	if ( sn_sem <= 0 ) {
		er = (ER)sn_sem;
		sn_sem = 0;
		return er;
	}
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = sn_task;
	ct.itskpri = 12;			/* only posts, briefly: not left behind busy tasks */
	ct.stksz = 8192;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 ) {
		return (ER)tid;
	}
	er = tk_sta_tsk(tid, 0);
	if ( er >= E_OK ) {
		er = knl_ses_hook(sn_ses_hook);
	}
	if ( er >= E_OK && __atomic_load_n(&sn_due, __ATOMIC_SEQ_CST) != 0 ) {
		(void)tk_sig_sem(sn_sem, 1);
	}
	return er;
}

#if USE_KTEST
/* For the tests: the table emptied */
EXPORT void knl_sysnote_reset( void )
{
	UINT	im;

	ISpinLock(&sn_lock, &im);
	knl_memset(sn_tab, 0, sizeof(sn_tab));
	sn_lost = 0;
	ISpinUnlock(&sn_lock, &im);
}

/* For the tests: the text as one would see it (all, or user and whether logged in); Kfree *p_buf */
typedef struct {
	BOOL		all, loggedin;
	CONST TS_UUID	*user;
} SNTEST;

LOCAL INT test_make( void *ctx, UB *t, INT max )
{
	SNTEST	*c = (SNTEST *)ctx;

	return notes_text(c->all, c->user, c->loggedin, t, max);
}

EXPORT INT knl_sysnote_text_as( BOOL all, CONST TS_UUID *user, BOOL loggedin, UB **p_buf )
{
	SNTEST	c;

	c.all = all;
	c.user = user;
	c.loggedin = loggedin;
	return knl_oj_make(test_make, &c, p_buf);
}

EXPORT INT knl_sysnote_max( void )
{
	return SN_MAX;
}
#endif
