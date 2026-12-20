/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ms_vobj.c
 *	Micro Script: virtual objects opened, closed and waited for
 *
 *	VOPEN asks the desktop (its channel DT_REQ_NAME) to open an object
 *	as a double click opens it, or to start an accessory by its name.
 *	When a process was started for it, the answer says which, and that
 *	is the segment's PID. The windows an object is open in are found by
 *	what each window says it shows; VCLOSE asks each to close as its
 *	close box does (OB_OPE_CLOSE of its record OB_WR_OPE): the program
 *	behind it is told OB_E_CLOSE as when the person closes it, and keeps
 *	or asks about what it has as it would then. VWAIT waits until none is left
 *	and the process started for it has ended. What VOPEN opened is kept
 *	in a table twice as long when it is full, the names of accessories
 *	whole; one not kept for want of memory is still opened, and VCLOSE
 *	and VWAIT then know it only by what its windows show.
 *
 *	VOPEN ...:1 asks the desktop to open the object off the screen
 *	(DT_F_UNSEEN): its window is made hidden and does not take the keys,
 *	for the script to work it by its parts alone. Such a window is shown
 *	before VCLOSE asks it to close, so that what its program asks the
 *	person then (whether to keep what changed) is seen, and when the
 *	script ends with it still open.
 */

#include "ms.h"
#include "ms_run.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ts/dtreq.h>
#include <ts/proc.h>
#include <ts/json.h>
#include <ts/obatr.h>
#include "../dtask.h"

#define ANSWER_MS	5000

typedef struct {
	BOOL	used;
	BOOL	tool;		/* an accessory, by name */
	TS_UUID	target;		/* the object, when not */
	TS_UUID	proc;		/* the process started; 0 none */
	BOOL	unseen;		/* opened off the screen (VOPEN ...:1) */
	const char *name;	/* the accessory's; in `opened` its own copy, elsewhere the table's */
} OPENED;

static OPENED	*opened;
static INT	nopened, opencap;

static BOOL uuid_zero( const TS_UUID *u )
{
	static const TS_UUID	zero;

	return (BOOL)( memcmp(u, &zero, sizeof(zero)) == 0 );
}

/* A process's number, as its object's metadata says it (tessronos.process.pid) */
INT ms_pid_of( const TS_UUID *pu )
{
	UB	b[16];
	SZ	asz = 0;
	ID	key;
	INT	i, n = 0;

	key = ob_opn_obj(pu, OB_OP_ATRRD);
	if ( key <= 0 ) return -1;
	if ( ob_get_atv(key, (const UB *)"tessronos.process.pid", b, sizeof(b) - 1, &asz) < E_OK ) asz = 0;
	ob_cls_obj(key);
	for ( i = 0; i < (INT)asz && b[i] >= '0' && b[i] <= '9'; i++ ) n = n * 10 + ( b[i] - '0' );
	return ( n > 0 ) ? n : -1;
}

/*
 * A request to the desktop, name (NULL none) the name it carries, whole
 * (DT_TAIL_NAME), and the process its answer names (tl_desk_ask: a
 * thread lets the others run while the answer is waited for)
 */
static ER ask( T_DTREQ *rq, const char *name, TS_UUID *p_proc )
{
	TL	*t = ms_tl();

	memset(p_proc, 0, sizeof(*p_proc));
	if ( t == NULL ) return E_NOMEM;
	return tl_desk_ask(t, rq, (const UB *)name, p_proc);
}

static OPENED *remember( BOOL tool, const TS_UUID *target, const char *name, const TS_UUID *proc,
			 BOOL unseen )
{
	INT	i, free_at = -1;
	char	*nm = NULL;

	for ( i = 0; i < nopened; i++ ) {
		OPENED	*o = &opened[i];

		if ( !o->used ) { if ( free_at < 0 ) free_at = i; continue; }
		if ( o->tool == tool && ( tool ? strcmp(o->name, name) == 0
					       : memcmp(&o->target, target, sizeof(TS_UUID)) == 0 ) ) {
			if ( !uuid_zero(proc) ) o->proc = *proc;
			o->unseen = (BOOL)( o->unseen || unseen );
			return o;
		}
	}
	if ( name != NULL ) {
		nm = strdup(name);
		if ( nm == NULL ) return NULL;
	}
	if ( free_at < 0 ) {
		if ( nopened == opencap ) {
			INT	ncap = ( opencap < 16 ) ? 16 : opencap * 2;
			OPENED	*no = (OPENED *)realloc(opened, sizeof(OPENED) * (size_t)ncap);

			if ( no == NULL ) {
				free(nm);
				return NULL;
			}
			opened = no;
			opencap = ncap;
		}
		free_at = nopened++;
	}
	memset(&opened[free_at], 0, sizeof(OPENED));
	opened[free_at].used = TRUE;
	opened[free_at].tool = tool;
	if ( target != NULL ) opened[free_at].target = *target;
	opened[free_at].name = nm;
	opened[free_at].proc = *proc;
	opened[free_at].unseen = unseen;
	return &opened[free_at];
}

/* VOPEN of an object; the process started for it (its number), or -1 */
ER ms_vopen_obj( const TS_UUID *target, BOOL unseen, INT *p_pid )
{
	TS_UUID	pu;
	ER	er;

	*p_pid = -1;
	memset(&pu, 0, sizeof(pu));
	if ( ms_tl() == NULL ) return E_NOMEM;
	er = tl_obj_open_proc(ms_tl(), target, unseen ? TL_O_UNSEEN : 0, &pu);
	if ( er < E_OK ) return er;
	(void)remember(FALSE, target, NULL, &pu, unseen);
	if ( !uuid_zero(&pu) ) *p_pid = ms_pid_of(&pu);
	return E_OK;
}

/* VOPEN of an accessory by its name in the 小物 menu */
ER ms_vopen_tool( const char *name, INT *p_pid )
{
	T_DTREQ	rq;
	TS_UUID	pu;
	ER	er;

	*p_pid = -1;
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_TOOL;
	er = ask(&rq, name, &pu);
	if ( er < E_OK ) return er;
	(void)remember(TRUE, NULL, name, &pu, FALSE);
	if ( !uuid_zero(&pu) ) *p_pid = ms_pid_of(&pu);
	return E_OK;
}

/* Every object of a kind, however many (tl_objs_all): how many, the list in *p_ids (free it) */
INT ms_objs_all( UINT type, UINT sub, TS_UUID **p_ids )
{
	return tl_objs_all(type, sub, p_ids);
}

/*
 * The windows that say they show the object, every one of them, put at
 * the front of *p_list (free it); how many. p_list NULL: only whether
 * there is one (1) or none (0).
 */
INT ms_windows_showing( const TS_UUID *target, TS_UUID **p_list )
{
	return tl_win_showing(target, p_list);
}

/*
 * Whether the process is still running. An ended one nobody collects
 * stays an object for a while (PS_ZOMBIE): it has nothing open any more,
 * so it is taken as gone. One whose state cannot be read is taken as
 * running, as before.
 */
static BOOL proc_alive( const TS_UUID *pu )
{
	T_OBREF	r;
	T_RPRC	rp;
	UB	b[16];
	SZ	asz = 0;
	ID	k, pid = 0;
	INT	i;

	if ( uuid_zero(pu) || ob_ref_obj(pu, &r) < E_OK ) return FALSE;
	k = ob_opn_obj(pu, OB_OP_ATRRD);
	if ( k <= 0 ) return TRUE;
	if ( ob_get_atv(k, (const UB *)"tessronos.process.pid", b, sizeof(b) - 1, &asz) >= E_OK
	  && asz > 0 && asz < (SZ)sizeof(b) ) {
		for ( i = 0; i < (INT)asz && b[i] >= '0' && b[i] <= '9'; i++ ) pid = pid * 10 + ( b[i] - '0' );
	}
	ob_cls_obj(k);
	if ( pid <= 0 || ts_ref_prc(pid, &rp) < E_OK ) return TRUE;
	return (BOOL)( rp.state == PS_RUNNING || rp.state == PS_EXITING );
}

/* Whether what VOPEN opened, or anything open on the object, is still there */
static BOOL still_open( const OPENED *o )
{
	if ( proc_alive(&o->proc) ) return TRUE;
	return (BOOL)( !o->tool && ms_windows_showing(&o->target, NULL) > 0 );
}

/*
 * A window asked to close on the person's path (tl_win_close). Another
 * program's window is worked only with the leave the person gave this
 * program (asked the first time, docs/design/10-display.md 10.11.1):
 * the error when not.
 */
static ER close_window( const TS_UUID *w )
{
	return tl_win_close(ms_tl(), w);
}

/* A window kept off the screen shown, as another process's OB_WP_SHOWN shows it */
static void reveal( const TS_UUID *w )
{
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k = ob_opn_obj(w, OB_OP_R | OB_OP_W);

	if ( k <= 0 ) return;
	if ( ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK && ( wp.flags & OB_WP_SHOWN ) == 0 ) {
		wp.flags |= OB_WP_SHOWN;
		wp.z = 1;			/* not brought to the front: the person's work stays in front */
		(void)ob_wri_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	}
	ob_cls_obj(k);
}

static ER close_one( const OPENED *o )
{
	TS_UUID	*w = NULL;
	INT	n, i;
	ER	er = E_OK, e;

	if ( !o->tool ) {
		n = ms_windows_showing(&o->target, &w);
		for ( i = 0; i < n; i++ ) {
			if ( o->unseen ) reveal(&w[i]);
			e = close_window(&w[i]);
			if ( e < E_OK && e != E_NOEXS && er >= E_OK ) er = e;
		}
		free(w);
	}
	/* an accessory has only its process to end it by */
	if ( o->tool && proc_alive(&o->proc) ) (void)ob_del_obj(&o->proc);
	return er;
}

/*
 * The objects and accessories a VCLOSE or VWAIT names: `targets` and
 * `names`. None named: every object the figure points at, and every
 * accessory VOPEN started. The list is made as long as they can be,
 * in *p_out (free it); how many, or E_NOMEM.
 */
static INT gather( const TS_UUID *targets, INT nt, const char *const *names, INT nn, OPENED **p_out )
{
	INT	i, k, n = 0;
	OPENED	*out;

	*p_out = NULL;
	out = (OPENED *)calloc((size_t)( ( nt == 0 && nn == 0 ) ? ms_fig.nlink + nopened : nt + nn ) + 1,
			       sizeof(OPENED));
	if ( out == NULL ) return E_NOMEM;
	*p_out = out;
	if ( nt == 0 && nn == 0 ) {
		for ( i = 0; i < ms_fig.nlink; i++ ) {
			memset(&out[n], 0, sizeof(OPENED));
			out[n].target = ms_fig.link[i].target;
			n++;
		}
		for ( i = 0; i < nopened; i++ ) {
			if ( !opened[i].used ) continue;
			if ( !opened[i].tool ) {
				/* its process, with the object already listed */
				for ( k = 0; k < n; k++ ) {
					if ( !out[k].tool && memcmp(&out[k].target, &opened[i].target, sizeof(TS_UUID)) == 0 ) break;
				}
				if ( k < n ) { out[k].proc = opened[i].proc; out[k].unseen = opened[i].unseen; continue; }
			}
			out[n++] = opened[i];
		}
		return n;
	}
	for ( i = 0; i < nt; i++ ) {
		memset(&out[n], 0, sizeof(OPENED));
		out[n].target = targets[i];
		for ( k = 0; k < nopened; k++ ) {
			if ( opened[k].used && !opened[k].tool
			  && memcmp(&opened[k].target, &targets[i], sizeof(TS_UUID)) == 0 ) {
				out[n].proc = opened[k].proc;
				out[n].unseen = opened[k].unseen;
			}
		}
		n++;
	}
	for ( i = 0; i < nn; i++ ) {
		for ( k = 0; k < nopened; k++ ) {
			if ( opened[k].used && opened[k].tool && strcmp(opened[k].name, names[i]) == 0 ) {
				out[n++] = opened[k];
				break;
			}
		}
	}
	return n;
}

ER ms_vclose( const TS_UUID *targets, INT nt, const char *const *names, INT nn )
{
	OPENED	*list;
	INT	n = gather(targets, nt, names, nn, &list), i;
	ER	er = E_OK, e;

	for ( i = 0; i < n; i++ ) {
		e = close_one(&list[i]);
		if ( e < E_OK && er >= E_OK ) er = e;
	}
	free(list);
	return ( n < 0 ) ? n : er;
}

/* Whether any of them is still open; without memory to look, taken as closed */
BOOL ms_vopen_any( const TS_UUID *targets, INT nt, const char *const *names, INT nn )
{
	OPENED	*list;
	INT	n = gather(targets, nt, names, nn, &list), i;
	BOOL	any = FALSE;

	for ( i = 0; i < n && !any; i++ ) any = still_open(&list[i]);
	free(list);
	return any;
}

/* Before the program ends: what it opened off the screen shown, the channel the answers came to */
void ms_vobj_end( void )
{
	INT	i, n, k;

	for ( i = 0; i < nopened; i++ ) {
		TS_UUID	*w = NULL;

		if ( !opened[i].used || opened[i].tool || !opened[i].unseen ) continue;
		n = ms_windows_showing(&opened[i].target, &w);
		for ( k = 0; k < n; k++ ) reveal(&w[k]);
		free(w);
	}
	/* the channel the answers came to is closed with the TL (ms_win_end) */
}
