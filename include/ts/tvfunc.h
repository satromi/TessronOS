/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts/tvfunc.h
 *	For a program that offers functions of 〈機能〉 to other programs'
 *	windows (docs/design/10-display.md 10.11.4, lib/libtv/tv_func.c).
 *
 *	A program that declares its functions in its program object
 *	(tessronos.program.functions) is started with a T_DTFUNC, or told
 *	DT_HOW_FUNC at its DT_RQ_TELL channel when it says "once" and runs
 *	already: tf_take reads the call from either. tf_open opens the
 *	window's object, takes the call (OB_FN_TAKE of OB_WR_FCALL), opens
 *	the window's content object and its queue of requests, and asks the
 *	window's OB_E_DELETE at the program's channel. While the call goes
 *	on, the program may read the content and ask for changes through the
 *	queue without the leave to watch other programs' windows: choosing
 *	the item granted it that window. tf_step says how far it has come
 *	(called from tw_go), tf_end ends the call with its answer and closes
 *	what tf_open opened.
 *
 *	A running process may put items on one window for itself (tf_add,
 *	tf_del, record OB_WR_FUNC): one chosen is told to it as OB_E_FUNC,
 *	which tf_event reads into a call as tf_take does.
 *
 *	A call says what it works on (target): the letters selected, the
 *	whole content, or, with links alone selected, the real objects they
 *	point at, whose keys the desktop gives and tf_open takes (obj).
 */

#ifndef __TS_TVFUNC_H__
#define __TS_TVFUNC_H__

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/dtreq.h>
#include <ts/shc.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A real object a call of OB_FN_T_OBJS works on, its key given by the
 * desktop (T_DTFNOBJ of ts/dtreq.h): either its record 0 (key) or the
 * content of the window that shows it (rd, and rq to ask for changes)
 */
typedef struct {
	TS_UUID	obj;
	UINT	kind;			/* SHC_C_* of what it holds */
	ID	key;			/* record 0, read (and written: tf_obj_write); 0 when a window shows it */
	T_SHCRD	*rd;			/* the content of the window that shows it; NULL not */
	T_SHCRQ	*rq;			/* that content's queue of requests; NULL none */
} TV_FNOBJ;

/* One call of a function, from tf_take or tf_event to tf_end */
typedef struct {
	TS_UUID	win;			/* the window it was chosen on */
	INT	call;			/* the call's number (T_OBWFCALL.call) */
	UB	code[OB_FN_CODE_MAX];	/* the function's code */
	ID	wkey;			/* the window's object, open from tf_open; 0 not */
	T_OBWCONT cont;			/* the window's content and queue, as tf_open read them */
	T_SHCRD	*rd;			/* the content, open from tf_open; NULL not */
	T_SHCRQ	*rq;			/* its queue of requests; NULL none (OB_FN_CHANGES grey) */
	ID	nid;			/* the request of the window's notices at the program's channel */
	BOOL	taken;			/* OB_FN_TAKE written */
	BOOL	ended;			/* OB_FN_END written */
	/*
	 * What the call works on (OB_FN_T_* of ts/ob.h): the letters
	 * selected, the real objects the links selected point at, or the
	 * whole content. With OB_FN_T_OBJS, tf_open takes the keys the
	 * desktop gives (nobj of them asked, nobj after tf_open those that
	 * came, in obj).
	 */
	UINT	target;
	INT	nobj;
	TV_FNOBJ *obj;			/* (Kmalloc) */
} TV_FUNC;

/* tf_event's answers */
#define TF_NOT		0		/* not a call's notice */
#define TF_CALL		1		/* a call of an item the process put: f is filled as tf_take fills it */
#define TF_GONE		2		/* the window of the call went: the call is to be given up */

/*
 * The call the program was started for, read from its start-up argument
 * (arg, size bytes: a T_DTFUNC), or from what its DT_RQ_TELL channel was
 * told (ans, DT_HOW_FUNC; arg NULL). port is the program's channel: for
 * a program that says "once" (once TRUE), a channel named with
 * DT_RQ_TELL is opened there for the calls after the first, before the
 * program closes groups of calls (ts_set_sbx). E_OK; E_PAR when it is no
 * call.
 */
IMPORT ER   tf_take( TV_FUNC *f, CONST void *arg, SZ size, CONST T_DTANS *ans, ID port, BOOL once );
/*
 * The window's object opened, the call taken, the content and the queue
 * opened, the window's OB_E_DELETE asked at port. With OB_FN_T_OBJS the
 * keys of the objects are then taken from the process's messages
 * (DT_FN_MSG from the kernel; other messages that come meanwhile are
 * read and let go), waited for up to TF_KEYS_MS. E_OK; E_NOEXS when the
 * call is gone (taken away, taken by another), E_OBJ when the window
 * shows no content.
 */
#define TF_KEYS_MS	5000
IMPORT ER   tf_open( TV_FUNC *f, ID port );
/* How far it has come (OB_FN_STEP): done of total, total 0 not known */
IMPORT void tf_step( TV_FUNC *f, INT done, INT total );
/* The call ended with er (OB_FN_END), and what tf_open opened closed */
IMPORT void tf_end( TV_FUNC *f, ER er );
/* A notice at the program's channel: TF_NOT, TF_CALL or TF_GONE */
IMPORT INT  tf_event( TV_FUNC *f, CONST T_OBNTM *m );
/*
 * An item put on, or taken off, the window object win for this process
 * (OB_WR_FUNC): code, flags OB_FN_CHANGES and OB_FN_SELECTION, and the
 * name shown. The process's OB_E_FUNC of the window is asked at port.
 */
IMPORT ER   tf_add( CONST TS_UUID *win, ID port, CONST UB *code, UINT flags, CONST UB *name );
IMPORT ER   tf_del( CONST TS_UUID *win, CONST UB *code );

/*
 * The xmlTAD of object i of a call of OB_FN_T_OBJS whole: its record 0,
 * or the content of the window that shows it, in memory of its own
 * (Kfree it) ending in a nought. tf_obj_write puts bytes in place of its
 * record 0 whole (ob_rpl_rec): only for an object no window shows,
 * whose key the desktop gave to write (E_OACV otherwise).
 */
IMPORT ER   tf_obj_read( TV_FUNC *f, INT i, UB **p_buf, SZ *p_len );
IMPORT ER   tf_obj_write( TV_FUNC *f, INT i, CONST UB *buf, SZ len );

/*
 * The characters of xmlTAD (s, len bytes) from the from-th to the to-th
 * (to 0: to its end), counted as T_SHCHEAD.selfrom counts them: what is
 * between the tags, an entity as the one it stands for, a UTF-8
 * sequence as one, the newlines counted, and a <link> as one character
 * whatever it holds. Each is given to put (NULL: only counted), but the
 * newlines; with TF_C_NAMES a link gives the letters of its name
 * (tf_link_name) in its place, and without it nothing. How many were
 * given.
 */
#define TF_C_NAMES	0x0001
typedef void (*FP_TFPUT)( void *arg, UW cp );
IMPORT INT  tf_chars( CONST UB *s, SZ len, UW from, UW to, UINT how, FP_TFPUT put, void *arg );
/*
 * A link's element at s ("<link", len bytes from there): the bytes it
 * takes, up to its end tag when it is not written empty; 0 when s is no
 * link. tf_link_name puts the name it shows in buf (UTF-8, ending in a
 * nought): the name of the real object it points at (ob_ref_nam), or,
 * when that cannot be read, the link's own (its name attribute, or what
 * it holds). The bytes of the name.
 */
IMPORT SZ   tf_link_len( CONST UB *s, SZ len );
IMPORT INT  tf_link_name( CONST UB *s, SZ len, UB *buf, INT max );
/* The real object a link's element points at (its id attribute): FALSE none */
IMPORT BOOL tf_link_obj( CONST UB *s, SZ len, TS_UUID *p_obj );
/*
 * The links among the characters from the from-th to the to-th of
 * xmlTAD s (to 0: to its end, counted as tf_chars counts them), each
 * given to fn (NULL: only counted) as its element's bytes; how many
 * characters there are among them that are no link, the newlines not
 * counted. A selection is of links alone when that is 0 and a link was
 * given.
 */
typedef void (*FP_TFLINK)( void *arg, CONST UB *link, SZ len );
IMPORT INT  tf_links( CONST UB *s, SZ len, UW from, UW to, FP_TFLINK fn, void *arg );

#ifdef __cplusplus
}
#endif
#endif /* __TS_TVFUNC_H__ */
