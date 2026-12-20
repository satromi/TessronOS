/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_ino.c
 *	inotify of a Linux process (design 5.10.11).
 *
 *	An inotify is an object of kind LXO_INOTIFY of lx_ev.c, which hands
 *	it its reading, polling, ioctl and freeing; what it keeps is here
 *	(struct lxino): its watches, and the events not read yet.
 *
 *	What it is told comes from the objects themselves: every change of
 *	an object is told to whoever asked for its notices (ob_ntf_evt),
 *	whatever program made it -- a Linux program's write, コード編集
 *	saving a record (ob_rpl_rec), a link put in a box or taken out of
 *	it, a name changed. A watch of a path asks for the notices of the
 *	object the path names (knl_objfs_uuid_of), with a key of the calling
 *	process's that may read its attributes, so that only what the
 *	process may see is watched. The notices go to a queue the inotify
 *	holds (OB_S_QUEUE, T_OBKHOLD), one message each; a watcher on the
 *	queue (OBPWAIT with tell) wakes the inotify's wait queue as each
 *	comes. Reading the inotify turns the notices into events:
 *
 *	  the object watched:	OB_E_CHANGE of a record		IN_MODIFY, IN_CLOSE_WRITE
 *				OB_E_CHANGE of its attributes	IN_ATTRIB
 *				OB_E_DELETE			IN_DELETE_SELF, IN_IGNORED
 *	  a box watched:	its links changed		IN_CREATE, IN_DELETE,
 *								IN_MOVED_FROM / IN_MOVED_TO
 *	  an object in it:	OB_E_CHANGE			IN_MODIFY, IN_ATTRIB with its name
 *
 *	A box's entries (their names and objects, as the tree shows them)
 *	are compared with what they were: an entry of an object not there
 *	before is IN_CREATE, one gone IN_DELETE, the same object under
 *	another name IN_MOVED_FROM and IN_MOVED_TO with one cookie. A name
 *	changed is told to the boxes watched that link to the object
 *	(obname.c). Each object in a box watched is asked for its notices
 *	too; one that cannot be (no keys left), and notices lost on a full
 *	queue, are told as IN_Q_OVERFLOW, so that the program looks at
 *	everything again.
 *
 *	A path of another volume -- FAT, exFAT, NTFS: files, not objects --
 *	is taken as a watch and told nothing.
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/fs.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/proc.h>

#define IN_ACCESS		0x00000001
#define IN_MODIFY		0x00000002
#define IN_ATTRIB		0x00000004
#define IN_CLOSE_WRITE		0x00000008
#define IN_CLOSE_NOWRITE	0x00000010
#define IN_OPEN			0x00000020
#define IN_MOVED_FROM		0x00000040
#define IN_MOVED_TO		0x00000080
#define IN_CREATE		0x00000100
#define IN_DELETE		0x00000200
#define IN_DELETE_SELF		0x00000400
#define IN_MOVE_SELF		0x00000800
#define IN_ALL_EVENTS		0x00000FFF
#define IN_UNMOUNT		0x00002000
#define IN_Q_OVERFLOW		0x00004000
#define IN_IGNORED		0x00008000
#define IN_ONLYDIR		0x01000000
#define IN_DONT_FOLLOW		0x02000000
#define IN_EXCL_UNLINK		0x04000000
#define IN_MASK_CREATE		0x10000000
#define IN_MASK_ADD		0x20000000
#define IN_ISDIR		0x40000000
#define IN_ONESHOT		0x80000000
#define IN_KEEP			( ~(UW)( IN_MASK_ADD | IN_MASK_CREATE | IN_ONLYDIR | IN_DONT_FOLLOW ) )

#define IN_EVSZ			16		/* struct inotify_event before its name */
#define IN_QMAX			16384		/* events queued at most (max_queued_events) */
#define IN_WMAX			8192		/* watches of one inotify at most (max_user_watches) */
#define IN_MNT_MAX		64		/* mounts looked at for a path's volume */

#define LO_NONBLOCK		0x800
#define LO_CLOEXEC		0x80000

/* An object watched: the object a watch is of, or one in a box watched */
typedef struct {
	TS_UUID	u;
	ID	key;			/* its request goes with it; 0 none */
	ID	pid;			/* the process the key is of */
	ID	nid;
} INOBJ;

/* An entry of a box watched, as the tree shows it */
typedef struct {
	INOBJ	o;
	BOOL	dir;
	INT	len;
	UB	*name;			/* len bytes, no 0 */
} INENT;

typedef struct inw {
	struct inw *next;
	INT	wd;
	UW	mask;			/* events and IN_ONESHOT, IN_EXCL_UNLINK */
	BOOL	obj;			/* an object: told; else a file of another volume, told nothing */
	BOOL	dir;
	INOBJ	self;
	INENT	*ent;			/* a box: its entries as last looked at */
	INT	nent;
	INT	plen;
	char	path[1];		/* absolute, plen bytes and a 0 */
} INW;

typedef struct inev {
	struct inev *next;
	INT	wd;
	UW	mask, cookie;
	UW	len;			/* the name's bytes with its 0s, a multiple of IN_EVSZ; 0 for none */
	char	name[1];
} INEV;

struct lxino {
	OBPWAIT	 pw;			/* on the queue: first, cast back by ino_told */
	T_OBKHOLD q;			/* the queue the notices come to */
	TS_UUID	port;			/* its object, where the notices are asked to go */
	ID	mtx;			/* its watches and events; never held across a wait */
	INW	*w;
	INT	nw, nextwd;
	INEV	*head, *tail;
	INT	nq;
	UD	bytes;			/* what a read of everything would give (FIONREAD) */
	UW	cookie;
	BOOL	lostseen;		/* IN_Q_OVERFLOW queued and not read yet */
	T_FSWQ	*wq;			/* the object's */
	UW	*seq;
};

LOCAL void in_lk( struct lxino *in )	{ (void)tk_loc_mtx(in->mtx, TMO_FEVR); }
LOCAL void in_ulk( struct lxino *in )	{ (void)tk_unl_mtx(in->mtx); }

LOCAL INT slen( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != '\0' ) n++;
	return n;
}

LOCAL BOOL same_bytes( CONST void *a, CONST void *b, INT n )
{
	CONST UB *x = (CONST UB *)a, *y = (CONST UB *)b;
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL BOOL same_path( CONST char *path, CONST INW *w )
{
	return (BOOL)( slen(path) == w->plen && same_bytes(path, w->path, w->plen) );
}

/* ---------------------------------------------------------------- events */

/* An event queued (in_lk held); TRUE when one was */
LOCAL BOOL ev_put( struct lxino *in, INT wd, UW mask, UW cookie, CONST UB *name, INT nlen )
{
	INEV	*e;
	UW	len = 0;

	if ( nlen > 0 ) len = (UW)( ( nlen + 1 + IN_EVSZ - 1 ) / IN_EVSZ * IN_EVSZ );

	/* the same event as the last one not read yet: one */
	e = in->tail;
	if ( e != NULL && e->wd == wd && e->mask == mask && e->cookie == cookie && e->len == len
	  && ( nlen == 0 || same_bytes(e->name, name, nlen) ) ) {
		return FALSE;
	}
	if ( in->nq >= IN_QMAX || mask == IN_Q_OVERFLOW ) {
		if ( in->lostseen ) return FALSE;
		in->lostseen = TRUE;
		wd = -1;
		mask = IN_Q_OVERFLOW;
		cookie = 0;
		len = 0;
		nlen = 0;
	}
	e = (INEV *)Kmalloc(sizeof(INEV) + len);
	if ( e == NULL ) return FALSE;
	knl_memset(e, 0, sizeof(INEV) + len);
	e->wd = wd;
	e->mask = mask;
	e->cookie = cookie;
	e->len = len;
	if ( nlen > 0 ) knl_memcpy(e->name, name, (SZ)nlen);
	if ( in->tail != NULL ) {
		in->tail->next = e;
	} else {
		in->head = e;
	}
	in->tail = e;
	in->nq++;
	in->bytes += IN_EVSZ + len;
	return TRUE;
}

/* ---------------------------------------------------------------- notices asked */

/*
 * The notices of object u asked for, to in's queue: a key of the calling
 * process's that may read its attributes, its request with wd as the
 * requester's number. E_OACV when the process may not read them.
 */
LOCAL ER obj_ask( struct lxino *in, INOBJ *o, CONST TS_UUID *u, INT wd )
{
	T_OBNTF	req;
	ID	key, port;
	ER	er;

	o->u = *u;
	o->key = 0;
	o->nid = 0;
	key = ob_opn_obj(u, OB_OP_ATRRD);
	if ( key < E_OK ) return (ER)key;
	port = ob_opn_obj(&in->port, OB_OP_WRITE);
	if ( port < E_OK ) {
		(void)ob_cls_obj(key);
		return (ER)port;
	}
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_DELETE;
	req.id = (UINT)wd;
	req.flags = OB_N_SELF;			/* the process's own writes too, as Linux tells them */
	er = ob_ntf_evt(key, OB_REC_ANY, &req, port);
	(void)ob_cls_obj(port);			/* the request names the port by its object */
	if ( er < E_OK ) {
		(void)ob_cls_obj(key);
		return er;
	}
	o->key = key;
	o->pid = ts_get_pid();
	o->nid = (ID)er;
	return E_OK;
}

/*
 * The notices of an object no longer asked for: its key closed, and its
 * request with it, by the process the key is of (another's go as it ends)
 */
LOCAL void obj_drop( INOBJ *o )
{
	if ( o->key > 0 && ts_get_pid() == o->pid ) {
		(void)ob_cls_obj(o->key);
	}
	o->key = 0;
	o->nid = 0;
}

/* ---------------------------------------------------------------- boxes */

LOCAL void ents_free( INENT *e, INT n, BOOL drop )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( drop ) obj_drop(&e[i].o);
		if ( e[i].name != NULL ) Kfree(e[i].name);
	}
	if ( e != NULL ) Kfree(e);
}

/*
 * The entries of the box at path as the tree shows them, each with its
 * object: *p_n of them. NULL with *p_n -1 when the box cannot be read.
 */
LOCAL INENT *ents_read( CONST char *path, INT plen, INT *p_n )
{
	T_DIRENT *d;
	INENT	*e = NULL, *ne;
	char	*full;
	INT	fd, n = 0, cap = 0, i, k, rec;
	BOOL	dir;

	*p_n = -1;
	d = (T_DIRENT *)Kmalloc(sizeof(T_DIRENT) + FS_PATH_MAX);
	if ( d == NULL ) return NULL;
	full = (char *)( d + 1 );
	fd = fs_open(path, O_RDONLY | O_DIRECTORY);
	if ( fd < 0 ) {
		Kfree(d);
		return NULL;
	}
	while ( fs_getdents(fd, d, 1) > 0 ) {
		for ( k = 0; k < FS_NAME_MAX && d->name[k] != 0; k++ ) ;
		if ( ( k == 1 && d->name[0] == '.' ) || ( k == 2 && d->name[0] == '.' && d->name[1] == '.' ) ) {
			continue;
		}
		if ( plen + 1 + k + 1 > FS_PATH_MAX ) continue;
		knl_memcpy(full, path, (SZ)plen);
		i = plen;
		if ( i > 1 ) full[i++] = '/';
		knl_memcpy(full + i, d->name, (SZ)k);
		full[i + k] = '\0';
		if ( n == cap ) {
			ne = (INENT *)Kmalloc(sizeof(INENT) * (SZ)( ( cap == 0 ) ? 16 : cap * 2 ));
			if ( ne == NULL ) break;
			cap = ( cap == 0 ) ? 16 : cap * 2;
			if ( e != NULL ) {
				knl_memcpy(ne, e, sizeof(INENT) * (SZ)n);
				Kfree(e);
			}
			e = ne;
		}
		knl_memset(&e[n], 0, sizeof(INENT));
		if ( knl_objfs_uuid_of(full, &e[n].o.u, &dir, &rec) < EX_OK ) continue;
		e[n].dir = dir;
		e[n].name = (UB *)Kmalloc((SZ)k);
		if ( e[n].name == NULL ) continue;
		knl_memcpy(e[n].name, d->name, (SZ)k);
		e[n].len = k;
		n++;
	}
	(void)fs_close(fd);
	Kfree(d);
	*p_n = n;
	return e;
}

/* The entry of object u (and of name, unless NULL) among e, -1 none */
LOCAL INT ent_find( CONST INENT *e, INT n, CONST TS_UUID *u, CONST UB *name, INT len )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( ts_uuid_cmp(&e[i].o.u, u) == 0
		  && ( name == NULL || ( e[i].len == len && same_bytes(e[i].name, name, len) ) ) ) {
			return i;
		}
	}
	return -1;
}

/* The objects in a box asked for, each once (in_lk held): one that cannot be told as IN_Q_OVERFLOW */
LOCAL BOOL ents_ask( struct lxino *in, INW *w, INENT *e, INT n )
{
	INT	i, j;
	BOOL	put = FALSE;

	for ( i = 0; i < n; i++ ) {
		if ( e[i].o.key > 0 ) continue;
		for ( j = 0; j < i && ts_uuid_cmp(&e[j].o.u, &e[i].o.u) != 0; j++ ) ;
		if ( j < i ) continue;			/* an object of two entries: asked once */
		if ( obj_ask(in, &e[i].o, &e[i].o.u, w->wd) < E_OK ) {
			put |= ev_put(in, -1, IN_Q_OVERFLOW, 0, NULL, 0);	/* its changes will not be told */
		}
	}
	return put;
}

/*
 * The box of w looked at again (in_lk held): what changed told, the
 * objects in it asked for as they come and let go as they go
 */
LOCAL BOOL box_again( struct lxino *in, INW *w )
{
	INENT	*ne;
	INT	nn, i, j;
	UW	isdir, cookie;
	BOOL	put = FALSE;

	ne = ents_read(w->path, w->plen, &nn);
	if ( nn < 0 ) return FALSE;		/* not read this time: as it was */

	/* gone, or under another name */
	for ( i = 0; i < w->nent; i++ ) {
		INENT	*o = &w->ent[i];

		isdir = o->dir ? IN_ISDIR : 0;
		if ( ent_find(ne, nn, &o->o.u, o->name, o->len) >= 0 ) continue;
		j = ent_find(ne, nn, &o->o.u, NULL, 0);
		if ( j >= 0 && ent_find(w->ent, w->nent, &o->o.u, ne[j].name, ne[j].len) < 0 ) {
			cookie = ++in->cookie;
			if ( ( w->mask & IN_MOVED_FROM ) != 0 ) put |= ev_put(in, w->wd, IN_MOVED_FROM | isdir, cookie, o->name, o->len);
			if ( ( w->mask & IN_MOVED_TO ) != 0 ) put |= ev_put(in, w->wd, IN_MOVED_TO | isdir, cookie, ne[j].name, ne[j].len);
		} else if ( j < 0 && ( w->mask & IN_DELETE ) != 0 ) {
			put |= ev_put(in, w->wd, IN_DELETE | isdir, 0, o->name, o->len);
		}
	}
	/* come */
	for ( j = 0; j < nn; j++ ) {
		isdir = ne[j].dir ? IN_ISDIR : 0;
		if ( ent_find(w->ent, w->nent, &ne[j].o.u, NULL, 0) < 0 && ( w->mask & IN_CREATE ) != 0 ) {
			put |= ev_put(in, w->wd, IN_CREATE | isdir, 0, ne[j].name, ne[j].len);
		}
	}
	/* the requests of the objects still there kept, the rest asked for, those gone let go */
	for ( j = 0; j < nn; j++ ) {
		for ( i = 0; i < w->nent; i++ ) {
			if ( w->ent[i].o.key > 0 && ts_uuid_cmp(&w->ent[i].o.u, &ne[j].o.u) == 0 ) {
				ne[j].o = w->ent[i].o;
				w->ent[i].o.key = 0;
				break;
			}
		}
	}
	put |= ents_ask(in, w, ne, nn);
	ents_free(w->ent, w->nent, TRUE);
	w->ent = ne;
	w->nent = nn;
	return put;
}

/* ---------------------------------------------------------------- notices taken in */

/* A watch let go (in_lk held): its requests, IN_IGNORED told */
LOCAL void w_drop( struct lxino *in, INW *w, BOOL tell )
{
	INW	**pp;

	for ( pp = &in->w; *pp != NULL && *pp != w; pp = &(*pp)->next ) ;
	if ( *pp == NULL ) return;
	*pp = w->next;
	if ( tell ) (void)ev_put(in, w->wd, IN_IGNORED, 0, NULL, 0);
	obj_drop(&w->self);
	ents_free(w->ent, w->nent, TRUE);
	in->nw--;
	Kfree(w);
}

/* One notice turned into events (in_lk held); TRUE when one was queued */
LOCAL BOOL take( struct lxino *in, CONST T_OBNTM *m )
{
	INW	*w;
	INT	i;
	UW	ev;
	BOOL	put = FALSE;

	if ( m->lost > 0 ) put |= ev_put(in, -1, IN_Q_OVERFLOW, 0, NULL, 0);
	for ( w = in->w; w != NULL && w->wd != (INT)m->id; w = w->next ) ;
	if ( w == NULL ) return put;		/* of a watch let go */

	if ( ts_uuid_cmp(&m->uuid, &w->self.u) == 0 ) {
		if ( m->event == OB_E_DELETE ) {
			if ( ( w->mask & IN_DELETE_SELF ) != 0 ) (void)ev_put(in, w->wd, IN_DELETE_SELF, 0, NULL, 0);
			w_drop(in, w, TRUE);
			return TRUE;
		}
		if ( m->event != OB_E_CHANGE ) return put;
		if ( w->dir ) {
			if ( m->recno >= 0 ) put |= box_again(in, w);	/* its links, or a name of one of them */
			if ( m->recno < 0 && ( w->mask & IN_ATTRIB ) != 0 ) {
				put |= ev_put(in, w->wd, IN_ATTRIB | IN_ISDIR, 0, NULL, 0);
			}
		} else if ( m->recno < 0 ) {
			if ( ( w->mask & IN_ATTRIB ) != 0 ) put |= ev_put(in, w->wd, IN_ATTRIB, 0, NULL, 0);
		} else {
			if ( ( w->mask & IN_MODIFY ) != 0 ) put |= ev_put(in, w->wd, IN_MODIFY, 0, NULL, 0);
			/* a record is written whole: the change is done as it is told */
			if ( ( w->mask & IN_CLOSE_WRITE ) != 0 ) put |= ev_put(in, w->wd, IN_CLOSE_WRITE, 0, NULL, 0);
		}
	} else if ( w->dir && m->event == OB_E_CHANGE ) {
		/* an object in the box: told with every name it has there */
		for ( i = 0; i < w->nent; i++ ) {
			INENT	*e = &w->ent[i];

			if ( ts_uuid_cmp(&e->o.u, &m->uuid) != 0 ) continue;
			ev = ( m->recno < 0 ) ? IN_ATTRIB : IN_MODIFY;
			if ( ( w->mask & ev ) != 0 ) {
				put |= ev_put(in, w->wd, ev | ( e->dir ? IN_ISDIR : 0 ), 0, e->name, e->len);
			}
			if ( ev == IN_MODIFY && !e->dir && ( w->mask & IN_CLOSE_WRITE ) != 0 ) {
				put |= ev_put(in, w->wd, IN_CLOSE_WRITE, 0, e->name, e->len);
			}
		}
	}
	if ( put && ( w->mask & IN_ONESHOT ) != 0 ) {
		w_drop(in, w, TRUE);
	}
	return put;
}

/* Every notice that came, taken in (in_lk held) */
LOCAL void take_all( struct lxino *in )
{
	union {
		T_OBNTM	 m;
		T_OBNTMW mw;
	} b;
	SZ	asz;
	ER	er;

	for ( ;; ) {
		asz = 0;
		er = knl_ob_hold_rtm(&in->q, 0, &b, sizeof(b), &asz, TMO_POL);
		if ( er < E_OK ) break;
		if ( asz < (SZ)sizeof(b.m) ) {
			(void)ev_put(in, -1, IN_Q_OVERFLOW, 0, NULL, 0);	/* not a notice: what it stood for is unknown */
			continue;
		}
		(void)take(in, &b.m);
	}
}

/* A message came to the queue, told with the lock of the watchers' lists held: only wake */
LOCAL void ino_told( OBPWAIT *w )
{
	struct lxino *in = (struct lxino *)w;

	__atomic_add_fetch(in->seq, 1, __ATOMIC_ACQ_REL);
	knl_fs_wake_q(in->wq);
}

/* ---------------------------------------------------------------- the object */

/* A new inotify's own part, telling its object's queue wq and changes seq; NULL when it cannot be made */
EXPORT struct lxino *knl_lx_ino_new( T_FSWQ *wq, UW *seq )
{
	struct lxino *in;
	T_OBCRE	c;
	T_CMTX	cm;
	ID	key = 0;
	ER	er;

	in = (struct lxino *)Kmalloc(sizeof(struct lxino));
	if ( in == NULL ) return NULL;
	knl_memset(in, 0, sizeof(*in));
	in->q.hnd = -1;
	in->nextwd = 1;
	in->wq = wq;
	in->seq = seq;
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	in->mtx = tk_cre_mtx(&cm);
	if ( in->mtx <= 0 ) {
		Kfree(in);
		return NULL;
	}

	/* the queue, held by the inotify and not by a key of the process's */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.sub = OB_S_QUEUE;
	er = ob_cre_key(&c, OB_OP_R | OB_OP_W, &key, &in->port);
	if ( er >= E_OK ) {
		er = knl_ob_key_hold(key, &in->q, NULL);
		(void)ob_cls_obj(key);
	}
	if ( er < E_OK ) {
		knl_ob_key_drop(&in->q);
		(void)tk_del_mtx(in->mtx);
		Kfree(in);
		return NULL;
	}
	in->pw.tell = ino_told;
	(void)knl_ob_hold_pol(&in->q, &in->pw);
	return in;
}

EXPORT void knl_lx_ino_free( struct lxino *in )
{
	INEV	*e;

	knl_obpoll_unlink(&in->pw);		/* no tell under way or to come */
	in_lk(in);
	while ( in->w != NULL ) w_drop(in, in->w, FALSE);
	in_ulk(in);
	knl_ob_key_drop(&in->q);
	while ( ( e = in->head ) != NULL ) {
		in->head = e->next;
		Kfree(e);
	}
	(void)tk_del_mtx(in->mtx);
	Kfree(in);
}

/*
 * Events into ubuf of len bytes, as many whole ones as fit: the bytes,
 * 0 for none queued, -EINVAL when the first does not fit
 */
EXPORT BINT knl_lx_ino_read( struct lxino *in, UD ubuf, UD len )
{
	UB	hd[IN_EVSZ];
	INEV	*e;
	UD	n = 0;
	BINT	r = 0;
	INT	wd;

	in_lk(in);
	take_all(in);
	while ( ( e = in->head ) != NULL ) {
		if ( n + IN_EVSZ + e->len > len ) {
			if ( n == 0 ) r = -LX_EINVAL;
			break;
		}
		wd = e->wd;
		knl_memcpy(hd + 0, &wd, 4);
		knl_memcpy(hd + 4, &e->mask, 4);
		knl_memcpy(hd + 8, &e->cookie, 4);
		knl_memcpy(hd + 12, &e->len, 4);
		if ( !knl_lx_cpout(ubuf + n, hd, IN_EVSZ)
		  || ( e->len > 0 && !knl_lx_cpout(ubuf + n + IN_EVSZ, e->name, e->len) ) ) {
			r = -LX_EFAULT;
			break;
		}
		n += IN_EVSZ + e->len;
		if ( e->mask == IN_Q_OVERFLOW ) in->lostseen = FALSE;
		in->head = e->next;
		if ( in->head == NULL ) in->tail = NULL;
		in->nq--;
		in->bytes -= IN_EVSZ + e->len;
		Kfree(e);
	}
	in_ulk(in);
	return ( n > 0 ) ? (BINT)n : r;
}

/* Whether events are queued, or notices came that may make some */
EXPORT BOOL knl_lx_ino_ready( struct lxino *in )
{
	INT	p;

	if ( __atomic_load_n(&in->nq, __ATOMIC_ACQUIRE) > 0 ) return TRUE;
	p = knl_ob_hold_pol(&in->q, NULL);
	return (BOOL)( p > 0 && ( p & OB_PL_IN ) != 0 );
}

/* FIONREAD: the bytes queued, the notices that came taken in first */
EXPORT BINT knl_lx_ino_ioctl( struct lxino *in, UD cmd, UD arg )
{
	INT	n;

	if ( cmd != 0x541B ) return -LX_ENOTTY;		/* FIONREAD */
	in_lk(in);
	take_all(in);
	n = (INT)in->bytes;
	in_ulk(in);
	return knl_lx_cpout(arg, &n, sizeof(n)) ? 0 : -LX_EFAULT;
}

/* ---------------------------------------------------------------- calls */

EXPORT BINT lx_inotify_init1( UD flags, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	if ( ( flags & ~(UD)( LO_NONBLOCK | LO_CLOEXEC ) ) != 0 ) return -LX_EINVAL;
	return knl_lx_obj_new_ino((BOOL)( ( flags & LO_NONBLOCK ) != 0 ), (BOOL)( ( flags & LO_CLOEXEC ) != 0 ));
}

EXPORT BINT lx_inotify_init( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_inotify_init1(0, 0, 0, 0, 0, 0);
}

/* Whether path is on the tree of objects (objfs), not on a volume mounted below it */
LOCAL BOOL on_objects( CONST char *path )
{
	T_FSMNT	*m;
	INT	n, i, best = -1, blen = -1, k;
	BOOL	yes = FALSE;

	m = (T_FSMNT *)Kmalloc(sizeof(T_FSMNT) * IN_MNT_MAX);
	if ( m == NULL ) return FALSE;
	n = fs_mounts(m, IN_MNT_MAX);
	for ( i = 0; i < n && i < IN_MNT_MAX; i++ ) {
		k = slen((CONST char *)m[i].path);
		if ( k > 1 && m[i].path[k - 1] == '/' ) k--;
		if ( !same_bytes(path, m[i].path, k) ) continue;
		if ( !( k <= 1 || path[k] == '/' || path[k] == '\0' ) ) continue;
		if ( k > blen ) {
			blen = k;
			best = i;
		}
	}
	if ( best >= 0 ) {
		CONST UB *f = m[best].fimp;

		yes = (BOOL)( f[0] == 'o' && f[1] == 'b' && f[2] == 'j' && f[3] == 'f' && f[4] == 's' && f[5] == 0 );
	}
	Kfree(m);
	return yes;
}

EXPORT BINT lx_inotify_add_watch( UD fd, UD upath, UD mask, UD a3, UD a4, UD a5 )
{
	struct lxino *in;
	struct lxobj *o;
	char	*path;
	T_FSTAT	st;
	TS_UUID	u;
	INW	*w;
	INT	plen, rec = -1;
	BOOL	obj = FALSE, dir = FALSE, odir;
	BINT	r;
	ER	er;

	if ( ( mask & ( IN_ALL_EVENTS | IN_UNMOUNT ) ) == 0 ) return -LX_EINVAL;
	if ( ( mask & IN_MASK_ADD ) != 0 && ( mask & IN_MASK_CREATE ) != 0 ) return -LX_EINVAL;
	in = knl_lx_obj_ino(fd, &o, &r);
	if ( in == NULL ) return r;
	path = (char *)Kmalloc(FS_PATH_MAX);
	if ( path == NULL ) {
		knl_lx_obj_drop(o);
		return -LX_ENOMEM;
	}
	r = knl_lx_path(knl_lx_me(), upath, path);
	if ( r >= 0 && fs_stat(path, &st) < EX_OK ) r = -LX_ENOENT;
	if ( r >= 0 ) dir = (BOOL)( ( st.mode & FS_IFMT ) == FS_IFDIR );
	if ( r >= 0 && ( mask & IN_ONLYDIR ) != 0 && !dir ) r = -LX_ENOTDIR;
	if ( r >= 0 && on_objects(path) && knl_objfs_uuid_of(path, &u, &odir, &rec) >= EX_OK ) {
		obj = TRUE;
	}
	if ( r < 0 ) goto out;
	plen = slen(path);

	in_lk(in);
	for ( w = in->w; w != NULL && !same_path(path, w); w = w->next ) ;
	if ( w != NULL ) {
		if ( ( mask & IN_MASK_CREATE ) != 0 ) {
			r = -LX_EEXIST;
		} else {
			w->mask = ( ( mask & IN_MASK_ADD ) != 0 ) ? ( w->mask | (UW)mask ) : (UW)mask;
			w->mask &= IN_KEEP;
			r = w->wd;
		}
	} else if ( in->nw >= IN_WMAX ) {
		r = -LX_ENOSPC;
	} else if ( ( w = (INW *)Kmalloc(sizeof(INW) + (SZ)plen) ) == NULL ) {
		r = -LX_ENOMEM;
	} else {
		knl_memset(w, 0, sizeof(INW) + (SZ)plen);
		w->wd = in->nextwd++;
		w->mask = (UW)mask & IN_KEEP;
		w->obj = obj;
		w->dir = dir;
		w->plen = plen;
		knl_memcpy(w->path, path, (SZ)plen);
		er = obj ? obj_ask(in, &w->self, &u, w->wd) : E_OK;
		if ( er < E_OK ) {
			r = ( er == E_OACV ) ? -LX_EACCES : -LX_ENOSPC;
			Kfree(w);
		} else {
			w->next = in->w;
			in->w = w;
			in->nw++;
			if ( obj && dir ) {
				w->ent = ents_read(w->path, w->plen, &w->nent);
				if ( w->nent < 0 ) w->nent = 0;
				(void)ents_ask(in, w, w->ent, w->nent);
			}
			r = w->wd;
		}
	}
	in_ulk(in);
    out:
	Kfree(path);
	knl_lx_obj_drop(o);
	return r;
}

EXPORT BINT lx_inotify_rm_watch( UD fd, UD wd, UD a2, UD a3, UD a4, UD a5 )
{
	struct lxino *in;
	struct lxobj *o;
	INW	*w;
	BINT	r;

	in = knl_lx_obj_ino(fd, &o, &r);
	if ( in == NULL ) return r;
	in_lk(in);
	for ( w = in->w; w != NULL && w->wd != (INT)wd; w = w->next ) ;
	if ( w != NULL ) {
		w_drop(in, w, TRUE);
		r = 0;
	} else {
		r = -LX_EINVAL;
	}
	in_ulk(in);
	if ( r == 0 ) {
		__atomic_add_fetch(in->seq, 1, __ATOMIC_ACQ_REL);
		knl_fs_wake_q(in->wq);		/* IN_IGNORED to read */
	}
	knl_lx_obj_drop(o);
	return r;
}
