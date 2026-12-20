/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tray.c
 *	The tray (design 18.16)
 *
 *	Each session has a tray of its own (design 8.7.8): a storage object
 *	in memory, kept in a table by the session's number. A user's tray
 *	is made when the session is (knl_tray_ses_made), or the first time
 *	it is used, with a new UUID, owned by the session's owner and read
 *	and written by them alone (rw-------); it is closed and deleted when
 *	the session goes (knl_tray_ses_gone). The system's session has the
 *	tray of the fixed UUID SYSDEF_TRAY. A call works on the tray of the
 *	caller's session (knl_ses_of): for a task of the kernel, the session
 *	it works for. Session numbers are used again, so each tray keeps the
 *	UUID of its session's object, and one whose session is not the same
 *	any more is taken as gone and made again.
 *
 *	A tray's key is a task of the kernel's (process 0), and a key
 *	answers only the process that opened it; so a tray is made, closed
 *	and deleted only by a task of the kernel. One whose session goes in
 *	a process's context (the collection of a process) is put on a list
 *	that a task of the tray's own closes.
 *
 *	A tray's records:
 *
 *	  0     the levels in words (xmlTAD), written again at every change,
 *	        so that opening the tray shows what it holds
 *	  1     the place of its own (TR_PUT)
 *	  2-    the sets of the levels, in no order: which record holds which
 *	        level is kept here and in the metadata ("tessronos.tray"). A
 *	        record is added when every one is taken, so there is always
 *	        one more than the levels: a set is written whole to a spare
 *	        record before it takes the place of the one it grows from
 *
 *	A set is one record, whole: a head (how many tray records, when, the
 *	name's length, the name), an entry for each tray record (what it is,
 *	where its bytes start, how many), and the bytes after the entries.
 *	Numbers are little-endian and written a byte at a time, so a set
 *	reads the same wherever it is copied to. A tray is in memory and
 *	goes with the system, so no set of an earlier form is ever read.
 *
 *	How many levels are kept is the user's setting (TRAY_LEVELS, uconf.c),
 *	the same in every tray; the oldest set falls off below it.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/dt.h>
#include <ts/sysdef.h>
#include <ts/tray.h>
#include <ts/dlog.h>

#define SLOT_PUT	1
#define SLOT_FIRST	2
#define HEAD_FIX	( 4 + 4 + 8 + 4 )	/* magic, records, time, the name's length */
#define ENT_SIZE	( 4 * 4 + 8 + 8 )
#define TR_MAGIC	0x32535254		/* "TRS2" */
#define NAME_BIG	( 64 * 1024 )		/* a name longer than this is not one the tray wrote */

#define TR_RP_PRI	12			/* the task that closes the trays of sessions gone */
#define TR_RP_STK	( 16 * 1024 )

typedef struct tray	TRAY;
struct tray {
	ID	sid;			/* the session's number */
	TS_UUID	ses;			/* its object when the tray was made; zero for the system's */
	TS_UUID	uuid;			/* the tray's object */
	ID	key;			/* open for good once made, by a task of the kernel */
	INT	*lv;			/* the record of each level, [1..n] */
	INT	lvcap;			/* room in lv, counting [0] */
	INT	n;			/* levels that hold a set */
	INT	hand;
	INT	nslot;			/* records the tray has */
	INT	max;			/* levels kept: its person's TRAY_LEVELS, 0 not set yet (tr_max) */
	TRAY	*next;			/* on the list of those to close */
};

LOCAL ID	tr_mtx = 0;
LOCAL TRAY	**tr_tab = NULL;		/* by session number; NULL for none */
LOCAL INT	tr_cap = 0;			/* room in tr_tab */
LOCAL TRAY	*tr_dead = NULL;		/* out of the table, to be closed by a task of the kernel */
LOCAL TRAY	*tr = NULL;			/* the tray the call works on, under the lock */
LOCAL INT	tr_max = TR_LEVELS_DEFAULT;	/* levels kept by a tray whose person set none yet: the last set */
#define LEVELS(t)	( ( (t)->max > 0 ) ? (t)->max : tr_max )
LOCAL ID	tr_rp_sem = 0, tr_rp_tsk = 0;	/* the task that closes those on tr_dead */

/* ---------------------------------------------------------------- bytes */

LOCAL void wr32( UB *p, UW v )
{
	p[0] = (UB)v;  p[1] = (UB)( v >> 8 );  p[2] = (UB)( v >> 16 );  p[3] = (UB)( v >> 24 );
}

LOCAL UW rd32( CONST UB *p )
{
	return (UW)p[0] | ( (UW)p[1] << 8 ) | ( (UW)p[2] << 16 ) | ( (UW)p[3] << 24 );
}

LOCAL void wr64( UB *p, UD v )
{
	wr32(p, (UW)v);
	wr32(p + 4, (UW)( v >> 32 ));
}

LOCAL UD rd64( CONST UB *p )
{
	return (UD)rd32(p) | ( (UD)rd32(p + 4) << 32 );
}

/*
 * Text written to a buffer that grows: doubled as it fills. A buffer that
 * could not grow keeps what it had and is marked, so that nothing cut is
 * written as if whole.
 */
typedef struct {
	UB	*b;
	INT	at, cap;
	BOOL	bad;
} TBUF;

LOCAL BOOL tb_room( TBUF *t, INT n )
{
	INT	ncap;
	UB	*nb;

	if ( t->bad ) return FALSE;
	if ( t->at + n + 1 <= t->cap ) return TRUE;
	ncap = ( t->cap < 1024 ) ? 1024 : t->cap;
	while ( ncap < t->at + n + 1 ) ncap *= 2;
	nb = (UB *)Kmalloc((SZ)ncap);
	if ( nb == NULL ) {
		t->bad = TRUE;
		return FALSE;
	}
	if ( t->b != NULL ) {
		knl_memcpy(nb, t->b, t->at);
		Kfree(t->b);
	}
	t->b = nb;
	t->cap = ncap;
	return TRUE;
}

LOCAL void tb_bytes( TBUF *t, CONST UB *s, INT n )
{
	if ( n > 0 && tb_room(t, n) ) {
		knl_memcpy(t->b + t->at, s, n);
		t->at += n;
		t->b[t->at] = 0;
	}
}

LOCAL void tb_put( TBUF *t, CONST char *s )
{
	INT	n;

	for ( n = 0; s[n] != 0; n++ ) ;
	tb_bytes(t, (CONST UB *)s, n);
}

LOCAL void tb_num( TBUF *t, INT v )
{
	char	d[12];
	UB	o[12];
	INT	n = 0, k = 0;

	do {
		d[n++] = (char)( '0' + v % 10 );
		v /= 10;
	} while ( v > 0 );
	while ( n > 0 ) o[k++] = (UB)d[--n];
	tb_bytes(t, o, k);
}

/* Text as the content of an XML element */
LOCAL void tb_xml( TBUF *t, CONST UB *s, INT n )
{
	INT	i, from = 0;

	for ( i = 0; i < n; i++ ) {
		CONST char *e = ( s[i] == '&' ) ? "&amp;" : ( s[i] == '<' ) ? "&lt;" : ( s[i] == '>' ) ? "&gt;" : NULL;

		if ( e != NULL ) {
			tb_bytes(t, s + from, i - from);
			tb_put(t, e);
			from = i + 1;
		}
	}
	tb_bytes(t, s + from, n - from);
}

/* ---------------------------------------------------------------- the object */

LOCAL void lock( void )
{
	if ( tr_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&tr_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);	/* another task made it first */
	}
	(void)tk_loc_mtx(tr_mtx, TMO_FEVR);
}

LOCAL void unlock( void )
{
	(void)tk_unl_mtx(tr_mtx);
}

LOCAL BOOL uuid_same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	CONST UB *x = (CONST UB *)a, *y = (CONST UB *)b;
	INT	i;

	for ( i = 0; i < (INT)sizeof(TS_UUID); i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL uuid_zero( CONST TS_UUID *u )
{
	TS_UUID	z;

	knl_memset(&z, 0, sizeof(z));
	return uuid_same(u, &z);
}

/* A tray's key closed, a user's object deleted, its memory given back: a task of the kernel's only */
LOCAL void tray_free( TRAY *t )
{
	if ( t->key > 0 ) {
		(void)ob_cls_obj(t->key);
	}
	if ( t->sid != OB_SES_SYSTEM && !uuid_zero(&t->uuid) ) {
		(void)ob_del_obj(&t->uuid);
	}
	if ( t->lv != NULL ) Kfree(t->lv);
	if ( tr == t ) tr = NULL;
	Kfree(t);
}

/* Those whose sessions went, closed now; only a task of the kernel can, so others leave them */
LOCAL void reap( void )
{
	TRAY	*t;

	if ( ts_get_pid() != 0 ) {
		return;
	}
	while ( ( t = tr_dead ) != NULL ) {
		tr_dead = t->next;
		tray_free(t);
	}
}

/* The tray of session sid out of the table, to be closed by a task of the kernel */
LOCAL void retire( ID sid )
{
	TRAY	*t;

	if ( sid < 0 || sid >= tr_cap || ( t = tr_tab[sid] ) == NULL ) {
		return;
	}
	tr_tab[sid] = NULL;
	if ( tr == t ) tr = NULL;
	t->next = tr_dead;
	tr_dead = t;
}

LOCAL void reaper( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		if ( tk_wai_sem(tr_rp_sem, 1, TMO_FEVR) < E_OK ) {
			continue;
		}
		lock();
		reap();
		unlock();
	}
}

/* The task that closes the trays of sessions gone in a process's context, made once; the lock held */
LOCAL void reaper_ready( void )
{
	T_CSEM	cs;
	T_CTSK	ct;

	if ( tr_rp_tsk > 0 ) {
		return;
	}
	if ( tr_rp_sem <= 0 ) {
		knl_memset(&cs, 0, sizeof(cs));
		cs.sematr = TA_TFIFO | TA_FIRST;
		cs.maxsem = 1;
		tr_rp_sem = tk_cre_sem(&cs);
		if ( tr_rp_sem <= 0 ) {
			tr_rp_sem = 0;
			return;
		}
	}
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)reaper;
	ct.itskpri = TR_RP_PRI;
	ct.stksz = TR_RP_STK;
	tr_rp_tsk = tk_cre_tsk(&ct);
	if ( tr_rp_tsk > 0 && tk_sta_tsk(tr_rp_tsk, 0) < E_OK ) {
		(void)tk_del_tsk(tr_rp_tsk);
		tr_rp_tsk = 0;
	}
	if ( tr_rp_tsk < 0 ) tr_rp_tsk = 0;
}

/* Room in the table for session sid */
LOCAL ER tab_room( ID sid )
{
	TRAY	**nt;
	INT	ncap, i;

	if ( sid < tr_cap ) return E_OK;
	ncap = ( tr_cap < 4 ) ? 4 : tr_cap;
	while ( ncap <= sid ) ncap *= 2;
	nt = (TRAY **)Kmalloc(sizeof(TRAY *) * (SZ)ncap);
	if ( nt == NULL ) return E_NOMEM;
	for ( i = 0; i < ncap; i++ ) nt[i] = ( i < tr_cap ) ? tr_tab[i] : NULL;
	if ( tr_tab != NULL ) Kfree(tr_tab);
	tr_tab = nt;
	tr_cap = ncap;
	return E_OK;
}

/*
 * The tray of session sid made and opened: the system's of the fixed
 * UUID, found when it is there already; a user's new, owned by the
 * session's owner, rw-------, in the system's group. su is the UUID of
 * the session's object, kept to know the session again.
 */
LOCAL ER tray_make( ID sid, CONST TS_UUID *su, TRAY **p_t )
{
	CONST char *meta = "{\"name\":\"トレー\",\"refCount\":1,\"recordCount\":3,"
			   "\"tessronos\":{\"tray\":{\"hand\":0,\"levels\":[]}}}";
	CONST T_OBCRD *crd = NULL;
	T_OBCRE	c;
	T_OBPRT	p;
	T_OBREF	r;
	TRAY	*t;
	BOOL	made = FALSE;
	INT	i, rec;
	ER	er;

	if ( ts_get_pid() != 0 ) {
		return E_CTX;			/* the key would be the process's */
	}
	if ( sid != OB_SES_SYSTEM ) {
		crd = knl_ses_crd(sid);
		if ( crd == NULL ) return E_NOEXS;
	}
	er = tab_room(sid);
	if ( er < E_OK ) return er;
	t = (TRAY *)Kmalloc(sizeof(TRAY));
	if ( t == NULL ) return E_NOMEM;
	knl_memset(t, 0, sizeof(*t));
	t->sid = sid;
	if ( su != NULL ) t->ses = *su;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.name = (CONST UB *)"トレー";
	c.json = (CONST UB *)meta;
	for ( i = 0; meta[i] != 0; i++ ) ;
	c.jsonsz = i;
	if ( sid == OB_SES_SYSTEM ) {
		er = ts_str_to_uuid(SYSDEF_TRAY, &t->uuid);
		if ( er >= E_OK && ob_ref_obj(&t->uuid, &r) >= E_OK ) {
			t->nslot = r.nrec;
		} else if ( er >= E_OK ) {
			c.uuid = t->uuid;
			er = ob_cre_obj(&c, &t->uuid);
			made = TRUE;
		}
	} else {
		knl_memset(&p, 0, sizeof(p));
		p.owner = crd->user;
		p.group = ob_group_admin;	/* the system's group */
		p.mode = 0600;
		c.prt = &p;
		er = ob_cre_obj(&c, &t->uuid);	/* a new UUID, from the time */
		if ( er < E_OK ) knl_memset(&t->uuid, 0, sizeof(t->uuid));
		made = TRUE;
	}
	if ( er >= E_OK ) {
		t->key = ob_opn_obj(&t->uuid, OB_OP_ALL | OB_O_WEXCL);	/* the tray's only writer */
		if ( t->key <= 0 ) {
			er = ( t->key < 0 ) ? (ER)t->key : E_SYS;
			t->key = 0;
		}
	}
	/* the words, the place, and a spare for the first set */
	if ( er >= E_OK && made ) {
		for ( i = 0; i < SLOT_FIRST + 1 && er >= E_OK; i++ ) {
			er = ob_apd_rec(t->key, ( i == 0 ) ? OB_RT_TAD : OB_RT_SYSDATA, 0, &rec);
		}
		t->nslot = SLOT_FIRST + 1;
	}
	if ( er < E_OK ) {
		tray_free(t);			/* a user's made here deleted again; the system's kept */
		return er;
	}
	tr_tab[sid] = t;
	*p_t = t;
	return E_OK;
}

/*
 * The tray of session sid, set as the one the call works on (tr): one
 * of a session that is not the same any more taken out first; made when
 * there is none and make. The lock held.
 */
LOCAL ER tray_get( ID sid, BOOL make )
{
	TS_UUID	su;
	TRAY	*t;
	ER	er;

	tr = NULL;
	if ( sid < 0 ) {
		return E_NOEXS;
	}
	reap();
	knl_memset(&su, 0, sizeof(su));
	if ( sid != OB_SES_SYSTEM && knl_ses_uuid(sid, &su) < E_OK && knl_ses_crd(sid) == NULL ) {
		retire(sid);			/* the session is gone */
		reap();
		return E_NOEXS;
	}
	t = ( sid < tr_cap ) ? tr_tab[sid] : NULL;
	if ( t != NULL && sid != OB_SES_SYSTEM && !uuid_same(&t->ses, &su) ) {
		if ( uuid_zero(&t->ses) ) {
			t->ses = su;		/* made before the session had a UUID (no clock then) */
		} else {
			retire(sid);		/* another session of the same number */
			reap();
			t = NULL;
		}
	}
	if ( t == NULL ) {
		if ( !make ) {
			return E_NOEXS;
		}
		er = tray_make(sid, &su, &t);
		if ( er < E_OK ) {
			return er;
		}
	}
	tr = t;
	return E_OK;
}

/* The tray of the caller's session: for a task of the kernel, the session it works for */
LOCAL ER ready( void )
{
	ID	sid = knl_ses_of(ts_get_pid());

	return ( sid >= 0 ) ? tray_get(sid, TRUE) : (ER)sid;
}

/* Room for n levels in the table */
LOCAL ER lv_room( INT n )
{
	INT	ncap, *nl, i;

	if ( n + 1 <= tr->lvcap ) return E_OK;
	ncap = ( tr->lvcap < 16 ) ? 16 : tr->lvcap;
	while ( ncap < n + 1 ) ncap *= 2;
	nl = (INT *)Kmalloc(sizeof(INT) * (SZ)ncap);
	if ( nl == NULL ) return E_NOMEM;
	for ( i = 0; i < ncap; i++ ) nl[i] = ( i < tr->lvcap ) ? tr->lv[i] : 0;
	if ( tr->lv != NULL ) Kfree(tr->lv);
	tr->lv = nl;
	tr->lvcap = ncap;
	return E_OK;
}

/* The record a set is in: TR_PUT, a level, or the one in hand */
LOCAL INT slot_of( INT level )
{
	if ( tr == NULL ) return 0;	/* no tray: the call fails before it is used */
	if ( level == TR_HAND ) {
		level = tr->hand;
		if ( level == 0 ) return 0;
	}
	if ( level == TR_PUT ) return SLOT_PUT;
	if ( level < 1 || level > tr->n ) return 0;
	return tr->lv[level];
}

/* A set's head: its records, its time, its name's length, where the entries start */
typedef struct {
	INT	nrec;
	D	time;
	INT	namelen;
	SZ	ents;
} HEAD;

LOCAL ER read_head( INT slot, HEAD *h )
{
	UB	b[HEAD_FIX];
	SZ	asz = 0;
	ER	er;

	er = ob_rea_rec(tr->key, slot, 0, b, HEAD_FIX, &asz);
	if ( er < E_OK ) return er;
	if ( asz < HEAD_FIX || rd32(b) != TR_MAGIC || rd32(b + 16) > NAME_BIG ) return E_NOEXS;
	h->nrec = (INT)rd32(b + 4);
	h->time = (D)rd64(b + 8);
	h->namelen = (INT)rd32(b + 16);
	h->ents = HEAD_FIX + h->namelen;
	return E_OK;
}

/* A set's name, allocated with its terminator (Kfree) */
LOCAL UB *read_name( INT slot, CONST HEAD *h )
{
	UB	*s = (UB *)Kmalloc((SZ)h->namelen + 1);
	SZ	asz = 0;

	if ( s == NULL ) return NULL;
	if ( h->namelen > 0 && ( ob_rea_rec(tr->key, slot, HEAD_FIX, s, h->namelen, &asz) < E_OK
				 || asz != h->namelen ) ) {
		Kfree(s);
		return NULL;
	}
	s[h->namelen] = 0;
	return s;
}

LOCAL ER read_ent( INT slot, CONST HEAD *h, INT rec, UB *ent )
{
	SZ	asz = 0;
	ER	er;

	if ( rec < 0 || rec >= h->nrec ) return E_NOEXS;
	er = ob_rea_rec(tr->key, slot, h->ents + (SZ)rec * ENT_SIZE, ent, ENT_SIZE, &asz);
	return ( er >= E_OK && asz == ENT_SIZE ) ? E_OK : E_IO;
}

/* ---------------------------------------------------------------- what the tray says of itself */

LOCAL CONST char *kind_word( UINT kinds )
{
	if ( kinds == ( 1U << TR_TAD ) ) return "文章・図形・仮身";
	if ( kinds == ( 1U << TR_PNG ) ) return "画像";
	if ( kinds == ( 1U << TR_REC ) ) return "レコード";
	return "複数の種類";
}

/* What a set holds: its records, time and kinds, and its name (allocated, Kfree), NULL when there is none */
typedef struct {
	INT	nrec;
	D	time;
	UINT	kinds;
	UB	*name;
	INT	namelen;
} INFO;

LOCAL ER set_info( INT slot, INFO *s )
{
	UB	ent[ENT_SIZE];
	HEAD	h;
	INT	i;
	ER	er;

	knl_memset(s, 0, sizeof(*s));
	if ( slot == 0 || read_head(slot, &h) < E_OK ) {
		return E_OK;				/* nothing there */
	}
	s->nrec = h.nrec;
	s->time = h.time;
	s->namelen = h.namelen;
	s->name = read_name(slot, &h);
	if ( s->name == NULL ) {
		s->namelen = 0;
		return E_NOMEM;
	}
	for ( i = 0; i < s->nrec; i++ ) {
		er = read_ent(slot, &h, i, ent);
		if ( er < E_OK ) return er;
		s->kinds |= 1U << rd32(ent);
	}
	return E_OK;
}

LOCAL void info_free( INFO *s )
{
	if ( s->name != NULL ) Kfree(s->name);
	s->name = NULL;
}

/* Record 0 and the metadata, after a change */
LOCAL void tell( void )
{
	INFO	s;
	TS_TM	tm;
	TS_TIME	t;
	UB	when[32];
	TBUF	b;
	INT	i, k;

	knl_memset(&b, 0, sizeof(b));
	tb_put(&b, "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"トレー\"><document><p>トレー</p>");
	if ( tr->n == 0 ) {
		tb_put(&b, "<p>空です。</p>");
	}
	for ( i = 1; i <= tr->n; i++ ) {
		(void)set_info(tr->lv[i], &s);
		t = s.time;
		when[0] = 0;
		if ( dt_localtime(&t, &tm) >= E_OK ) {
			(void)dt_strftime((char *)when, sizeof(when), "%m/%d %H:%M", &tm);
		}
		for ( k = 0; when[k] != 0; k++ ) ;
		tb_put(&b, ( i == tr->hand ) ? "<p>▶" : "<p>　");
		tb_num(&b, i);
		tb_put(&b, " ");
		if ( s.name != NULL ) tb_xml(&b, s.name, s.namelen);
		tb_put(&b, "(");
		tb_put(&b, kind_word(s.kinds));
		tb_put(&b, " ");
		tb_xml(&b, when, k);
		tb_put(&b, ")</p>");
		info_free(&s);
	}
	tb_put(&b, "</document></tad>");
	if ( !b.bad ) {
		(void)ob_rpl_rec(tr->key, 0, b.b, (SZ)b.at);
	} else {
		DLOG(WM, (UB *)"tray: no memory for the list of the levels; it is not written again\n");
	}

	/* which record holds which level */
	b.at = 0;
	b.bad = FALSE;
	tb_put(&b, "{\"name\":\"トレー\",\"refCount\":1,\"recordCount\":");
	tb_num(&b, tr->nslot);
	tb_put(&b, ",\"tessronos\":{\"tray\":{\"hand\":");
	tb_num(&b, tr->hand);
	tb_put(&b, ",\"levels\":[");
	for ( i = 1; i <= tr->n; i++ ) {
		if ( i > 1 ) tb_put(&b, ",");
		tb_num(&b, tr->lv[i]);
	}
	tb_put(&b, "]}}}");
	if ( !b.bad ) {
		(void)ob_set_atr(tr->key, b.b, b.at);
	}
	if ( b.b != NULL ) Kfree(b.b);
}

/* ---------------------------------------------------------------- writing a set */

/* A set made of old records (from slot, when not 0) and new ones, written to 'to' */
LOCAL ER write_set( INT to, INT from, CONST T_TRREC *recs, INT n, CONST UB *name )
{
	UB	ent[ENT_SIZE], *b, *oldname = NULL;
	CONST UB *nm = name;
	HEAD	h;
	INT	old = 0, i, nlen = 0;
	SZ	total, off, ents, asz = 0;
	TS_TIME	now = 0;
	ER	er = E_OK;

	if ( from != 0 && read_head(from, &h) >= E_OK ) {
		old = h.nrec;
		oldname = read_name(from, &h);
		if ( oldname == NULL ) return E_NOMEM;
		nm = oldname;
	} else {
		from = 0;
	}
	for ( nlen = 0; nm != NULL && nm[nlen] != 0; nlen++ ) ;
	if ( nlen > NAME_BIG ) nlen = NAME_BIG;
	if ( old + n < old ) {
		if ( oldname != NULL ) Kfree(oldname);
		return E_PAR;
	}
	ents = HEAD_FIX + nlen;
	total = ents + (SZ)( old + n ) * ENT_SIZE;
	for ( i = 0; i < old && er >= E_OK; i++ ) {
		er = read_ent(from, &h, i, ent);
		total += (SZ)rd64(ent + 24);
	}
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		if ( recs[i].size < 0 || ( recs[i].size > 0 && recs[i].data == NULL ) ) {
			er = E_PAR;
		}
		total += recs[i].size;
	}
	b = ( er >= E_OK ) ? (UB *)Kmalloc(total) : NULL;
	if ( er >= E_OK && b == NULL ) {
		er = E_NOMEM;
	}
	if ( er < E_OK ) {
		if ( oldname != NULL ) Kfree(oldname);
		return er;
	}
	(void)dt_gettime(&now);
	wr32(b, TR_MAGIC);
	wr32(b + 4, (UW)( old + n ));
	wr64(b + 8, (UD)now);
	wr32(b + 16, (UW)nlen);
	if ( nlen > 0 ) knl_memcpy(b + HEAD_FIX, nm, nlen);
	off = ents + (SZ)( old + n ) * ENT_SIZE;
	for ( i = 0; i < old && er >= E_OK; i++ ) {
		UB	*e = b + ents + (SZ)i * ENT_SIZE;
		SZ	size;

		er = read_ent(from, &h, i, ent);
		size = (SZ)rd64(ent + 24);
		knl_memcpy(e, ent, ENT_SIZE);
		wr64(e + 16, (UD)off);
		if ( er >= E_OK && size > 0 ) {
			er = ob_rea_rec(tr->key, from, (D)rd64(ent + 16), b + off, size, &asz);
		}
		off += size;
	}
	for ( i = 0; i < n && er >= E_OK; i++ ) {
		UB	*e = b + ents + (SZ)( old + i ) * ENT_SIZE;

		wr32(e, recs[i].kind);
		wr32(e + 4, recs[i].rt);
		wr32(e + 8, recs[i].sub);
		wr32(e + 12, 0);
		wr64(e + 16, (UD)off);
		wr64(e + 24, (UD)recs[i].size);
		if ( recs[i].size > 0 ) {
			knl_memcpy(b + off, recs[i].data, recs[i].size);
		}
		off += recs[i].size;
	}
	if ( er >= E_OK ) {
		er = ob_rpl_rec(tr->key, to, b, total);
	}
	Kfree(b);
	if ( oldname != NULL ) Kfree(oldname);

	return er;
}

LOCAL BOOL kinds_ok( CONST T_TRREC *recs, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( recs[i].kind < TR_TAD || recs[i].kind > TR_REC ) return FALSE;
	}
	return TRUE;
}

/* A record no level holds; one added to the tray when every one is taken */
LOCAL INT free_slot( void )
{
	INT	s, i, rec;
	BOOL	used;

	for ( s = SLOT_FIRST; s < tr->nslot; s++ ) {
		used = FALSE;
		for ( i = 1; i <= tr->n && !used; i++ ) {
			used = (BOOL)( tr->lv[i] == s );
		}
		if ( !used ) return s;
	}
	if ( ob_apd_rec(tr->key, OB_RT_SYSDATA, 0, &rec) < E_OK ) {
		return 0;
	}
	tr->nslot = rec + 1;
	return rec;
}

/* The levels below 'keep' let go: their records emptied */
LOCAL void cut_to( INT keep )
{
	while ( tr->n > keep ) {
		(void)ob_trn_rec(tr->key, tr->lv[tr->n], 0);
		tr->lv[tr->n] = 0;
		tr->n--;
	}
	if ( tr->hand > tr->n ) tr->hand = tr->n;
}

/* ---------------------------------------------------------------- the calls */

/*
 * The levels kept (the user's setting TRAY_LEVELS): at least 1. The
 * setting taken is that of the person at the machine (knl_look_setting,
 * wm_conf_apply), and so it is kept by the active session's tray alone:
 * each tray keeps its own person's, the others' are not cut by it.
 * Fewer than a tray holds lets the oldest go at once. A tray made
 * before its person's setting was taken keeps the last one taken.
 */
EXPORT void knl_tray_levels( INT n )
{
	ID	front = knl_ses_front();

	if ( n < 1 ) n = TR_LEVELS_DEFAULT;
	lock();
	tr_max = n;
	tr = ( front >= 0 && front < tr_cap ) ? tr_tab[front] : NULL;
	if ( tr != NULL ) {
		if ( n != tr->max ) {
			DLOG(WM, (UB *)"tray: %d levels kept in session %d's\n", n, (INT)front);
		}
		tr->max = n;
		if ( tr->key > 0 && tr->n > n ) {
			cut_to(n);
			tell();
		}
	}
	tr = NULL;
	unlock();
}

/*
 * The tray of session sid made, as the session is (design 8.7.8). A
 * process's context cannot hold its key; the tray is then made the first
 * time a task of the kernel uses it.
 */
EXPORT ER knl_tray_ses_made( ID sid )
{
	ER	er;

	if ( sid < 0 ) {
		return E_PAR;
	}
	if ( ts_get_pid() != 0 ) {
		return E_OK;
	}
	lock();
	reaper_ready();
	er = tray_get(sid, TRUE);
	tr = NULL;
	unlock();
	return er;
}

/*
 * The tray of session sid closed, its object deleted and its memory
 * given back, as the session leaves the table. In a process's context
 * (the collection of a process) that is left to the tray's task, the
 * key being a task of the kernel's. The system's tray stays.
 */
EXPORT void knl_tray_ses_gone( ID sid )
{
	if ( sid <= OB_SES_SYSTEM ) {
		return;
	}
	lock();
	retire(sid);
	if ( tr_dead != NULL && ts_get_pid() != 0 ) {
		reaper_ready();
		if ( tr_rp_sem > 0 ) (void)tk_sig_sem(tr_rp_sem, 1);
	}
	reap();
	unlock();
}

/* The UUID of the tray of session sid; E_NOEXS while there is none */
EXPORT ER knl_tray_uuid( ID sid, TS_UUID *p_uuid )
{
	TS_UUID	su;
	TRAY	*t;
	ER	er = E_NOEXS;

	if ( p_uuid == NULL || sid < 0 ) {
		return E_PAR;
	}
	knl_memset(&su, 0, sizeof(su));
	if ( sid != OB_SES_SYSTEM ) {
		(void)knl_ses_uuid(sid, &su);
	}
	lock();
	t = ( sid < tr_cap ) ? tr_tab[sid] : NULL;
	/* one of another session of the same number is not this session's */
	if ( t != NULL && ( sid == OB_SES_SYSTEM || uuid_zero(&t->ses) || uuid_same(&t->ses, &su) ) ) {
		*p_uuid = t->uuid;
		er = E_OK;
	}
	unlock();
	return er;
}

EXPORT ER tr_psh_dat( CONST T_TRREC *recs, INT n, CONST UB *name )
{
	INT	slot, i;
	ER	er;

	if ( recs == NULL || n <= 0 || !kinds_ok(recs, n) ) {
		return E_PAR;
	}
	lock();
	er = ready();
	if ( er >= E_OK ) {
		er = lv_room(tr->n + 1);
	}
	if ( er >= E_OK ) {
		/* the oldest falls off when every level kept is full */
		if ( tr->n >= LEVELS(tr) ) {
			cut_to(LEVELS(tr) - 1);
		}
		slot = free_slot();
		er = ( slot > 0 ) ? write_set(slot, 0, recs, n, name) : E_NOMEM;
		if ( er >= E_OK ) {
			for ( i = tr->n + 1; i > 1; i-- ) {
				tr->lv[i] = tr->lv[i - 1];
			}
			tr->lv[1] = slot;
			tr->n++;
			tr->hand = 1;
			tell();
		}
	}
	unlock();
	return ( er >= E_OK ) ? (ER)n : er;
}

EXPORT ER tr_add_dat( CONST T_TRREC *recs, INT n )
{
	INT	slot;
	ER	er;

	if ( recs == NULL || n <= 0 || !kinds_ok(recs, n) ) {
		return E_PAR;
	}
	lock();
	er = ready();
	slot = slot_of(TR_HAND);
	if ( er >= E_OK && slot == 0 ) {
		er = E_NOEXS;
	}
	if ( er >= E_OK ) {
		/* written whole to a spare record, then that record becomes the level */
		INT	spare = free_slot();

		er = ( spare > 0 ) ? write_set(spare, slot, recs, n, NULL) : E_NOMEM;
		if ( er >= E_OK ) {
			(void)ob_trn_rec(tr->key, slot, 0);
			tr->lv[tr->hand] = spare;
			tell();
		}
	}
	unlock();
	return ( er >= E_OK ) ? (ER)n : er;
}

EXPORT ER tr_set_dat( CONST T_TRREC *recs, INT n )
{
	ER	er;

	if ( n < 0 || ( n > 0 && ( recs == NULL || !kinds_ok(recs, n) ) ) ) {
		return E_PAR;
	}
	lock();
	er = ready();
	if ( er >= E_OK ) {
		er = ( n == 0 ) ? ob_trn_rec(tr->key, SLOT_PUT, 0)
				: write_set(SLOT_PUT, 0, recs, n, NULL);
	}
	unlock();
	return er;
}

/* A name cut to fit 'max' bytes with its terminator, where a character of UTF-8 ends */
LOCAL void name_cut( UB *dst, INT max, CONST UB *src, INT n )
{
	if ( n > max - 1 ) {
		n = max - 1;
		while ( n > 0 && ( src[n] & 0xC0 ) == 0x80 ) n--;
	}
	if ( n > 0 ) knl_memcpy(dst, src, n);
	dst[n] = 0;
}

/* The first form: the first TR_LEVELS levels, the names cut */
EXPORT ER tr_get_sts( T_TRSTS *sts )
{
	INFO	s;
	INT	i;
	ER	er;

	if ( sts == NULL ) {
		return E_PAR;
	}
	knl_memset(sts, 0, sizeof(*sts));
	lock();
	er = ready();
	if ( er >= E_OK ) {
		sts->nlevel = ( tr->n < TR_LEVELS ) ? tr->n : TR_LEVELS;
		sts->hand = tr->hand;
		for ( i = 0; i <= sts->nlevel; i++ ) {
			(void)set_info(( i == TR_PUT ) ? SLOT_PUT : tr->lv[i], &s);
			sts->set[i].nrec = s.nrec;
			sts->set[i].time = s.time;
			sts->set[i].kinds = s.kinds;
			if ( s.name != NULL ) name_cut(sts->set[i].name, TR_NAME_MAX, s.name, s.namelen);
			info_free(&s);
		}
	}
	unlock();
	return er;
}

/*
 * The tray whole (T_TRSTSV): the bytes it takes, written when they fit
 * in 'size'; only the head when they do not (see tray.h)
 */
EXPORT ER tr_get_stsv( T_TRSTSV *sts, SZ size )
{
	INFO	*s;
	SZ	need, at;
	INT	i, n;
	ER	er;

	if ( size < 0 || ( size > 0 && sts == NULL ) ) {
		return E_PAR;
	}
	lock();
	er = ready();
	if ( er < E_OK ) {
		unlock();
		return er;
	}
	n = tr->n;
	s = (INFO *)Kmalloc(sizeof(INFO) * (SZ)( n + 1 ));
	if ( s == NULL ) {
		unlock();
		return E_NOMEM;
	}
	knl_memset(s, 0, sizeof(INFO) * (SZ)( n + 1 ));
	need = TR_STSV_HEAD + (SZ)sizeof(T_TRSETV) * ( n + 1 );
	for ( i = 0; i <= n && er >= E_OK; i++ ) {
		er = set_info(( i == TR_PUT ) ? SLOT_PUT : tr->lv[i], &s[i]);
		need += s[i].namelen + 1;
	}
	if ( er >= E_OK && need > 0x7FFFFFFF ) {
		er = E_NOMEM;
	}
	if ( er >= E_OK && size >= TR_STSV_HEAD ) {
		sts->nlevel = n;
		sts->hand = tr->hand;
		sts->levels = LEVELS(tr);
		sts->size = (INT)need;
	}
	if ( er >= E_OK && size >= need ) {
		at = TR_STSV_HEAD + (SZ)sizeof(T_TRSETV) * ( n + 1 );
		for ( i = 0; i <= n; i++ ) {
			T_TRSETV *v = &sts->set[i];

			v->nrec = s[i].nrec;
			v->time = s[i].time;
			v->kinds = s[i].kinds;
			v->name = (INT)at;
			v->namelen = s[i].namelen;
			if ( s[i].namelen > 0 ) knl_memcpy((UB *)sts + at, s[i].name, s[i].namelen);
			((UB *)sts)[at + s[i].namelen] = 0;
			at += s[i].namelen + 1;
		}
	}
	for ( i = 0; i <= n; i++ ) {
		info_free(&s[i]);
	}
	Kfree(s);
	unlock();
	return ( er >= E_OK ) ? (ER)need : er;
}

EXPORT ER tr_ref_rec( INT level, INT rec, T_TRINF *inf )
{
	UB	ent[ENT_SIZE];
	HEAD	h;
	INT	slot;
	ER	er;

	if ( inf == NULL ) {
		return E_PAR;
	}
	lock();
	er = ready();
	slot = slot_of(level);
	if ( er >= E_OK ) {
		er = ( slot != 0 ) ? read_head(slot, &h) : E_NOEXS;
	}
	if ( er >= E_OK ) {
		er = read_ent(slot, &h, rec, ent);
	}
	if ( er >= E_OK ) {
		inf->kind = rd32(ent);
		inf->rt = rd32(ent + 4);
		inf->sub = rd32(ent + 8);
		inf->size = (SZ)rd64(ent + 24);
	}
	unlock();
	return er;
}

EXPORT ER tr_rea_rec( INT level, INT rec, void *buf, SZ size, SZ *p_asize )
{
	UB	ent[ENT_SIZE];
	HEAD	h;
	SZ	have, asz = 0;
	INT	slot;
	ER	er;

	lock();
	er = ready();
	slot = slot_of(level);
	if ( er >= E_OK ) {
		er = ( slot != 0 ) ? read_head(slot, &h) : E_NOEXS;
	}
	if ( er >= E_OK ) {
		er = read_ent(slot, &h, rec, ent);
	}
	if ( er >= E_OK ) {
		have = (SZ)rd64(ent + 24);
		if ( p_asize != NULL ) *p_asize = have;
		if ( buf != NULL && size > 0 && have > 0 ) {
			er = ob_rea_rec(tr->key, slot, (D)rd64(ent + 16), buf,
					( size < have ) ? size : have, &asz);
		}
	}
	unlock();
	return er;
}

EXPORT ER tr_sel_dat( INT level )
{
	ER	er;

	lock();
	er = ready();
	if ( er >= E_OK ) {
		if ( level < 1 || level > tr->n ) {
			er = E_PAR;
		} else {
			tr->hand = level;
			tell();
		}
	}
	unlock();
	return er;
}

EXPORT ER tr_mov_dat( INT level, INT to )
{
	INT	n, slot, i;
	ER	er;

	lock();
	er = ready();
	n = ( er >= E_OK ) ? tr->n : 0;
	if ( er >= E_OK && level == TR_HAND ) level = tr->hand;
	if ( er >= E_OK && ( level < 1 || level > n || to < 1 || to > n ) ) {
		er = E_PAR;
	}
	if ( er >= E_OK && level != to ) {
		slot = tr->lv[level];
		if ( level < to ) {
			for ( i = level; i < to; i++ ) tr->lv[i] = tr->lv[i + 1];
		} else {
			for ( i = level; i > to; i-- ) tr->lv[i] = tr->lv[i - 1];
		}
		tr->lv[to] = slot;
		if ( tr->hand == level ) tr->hand = to;
		tell();
	}
	unlock();
	return er;
}

EXPORT ER tr_del_dat( INT level )
{
	INT	n, i;
	ER	er;

	lock();
	er = ready();
	n = ( er >= E_OK ) ? tr->n : 0;
	if ( er >= E_OK && level == TR_HAND ) level = tr->hand;
	if ( er >= E_OK && level == TR_PUT ) {
		er = ob_trn_rec(tr->key, SLOT_PUT, 0);
	} else if ( er >= E_OK && ( level < 1 || level > n ) ) {
		er = E_NOEXS;
	} else if ( er >= E_OK ) {
		(void)ob_trn_rec(tr->key, tr->lv[level], 0);
		for ( i = level; i < n; i++ ) tr->lv[i] = tr->lv[i + 1];
		tr->lv[n] = 0;
		tr->n = --n;
		/* the hand stays on the set it was on; on the one taken out, the next */
		if ( tr->hand > level ) {
			tr->hand--;
		} else if ( tr->hand == level ) {
			tr->hand = ( level <= n ) ? level : n;
		}
		tell();
	}
	unlock();
	return er;
}

EXPORT ER tr_clr_tra( void )
{
	INT	i;
	ER	er;

	lock();
	er = ready();
	if ( er >= E_OK ) {
		for ( i = 1; i < tr->nslot; i++ ) {
			(void)ob_trn_rec(tr->key, i, 0);
		}
		for ( i = 0; i < tr->lvcap; i++ ) tr->lv[i] = 0;
		tr->n = 0;
		tr->hand = 0;
		tell();
	}
	unlock();
	return er;
}
