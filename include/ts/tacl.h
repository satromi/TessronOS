/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts/tacl.h
 *	Other programs' windows worked as the person works them, by their
 *	parts, for a script of any language (lib/libtacl,
 *	docs/design/11-desktop.md 11.35.1)
 *
 *	A window is found by the object it shows, by the definition of a
 *	panel on it, or by its title, a part of it by its name (its label),
 *	by its number in its panel or by its key, and an item of its menu by
 *	its words or by its code in its definition: the definitions' names
 *	stay the same however the window is placed, scaled, coloured or
 *	titled (docs/design/10-display.md 10.11.5). A part's
 *	value is read with its change serial (tessronos.window.serial), and
 *	an operation (record OB_WR_OPE, docs/design/10-display.md
 *	10.11.1) names that serial (OB_OPE_SERIAL): when the part changed in
 *	between, nothing is done and the answer is E_CTX. Items of the
 *	window's 〈機能〉 are put on and their calls taken as tf_add and
 *	tf_event do (10.11.4). An object is opened as a double click opens
 *	it, or off the screen (DT_F_UNSEEN, 11.34.1).
 *
 *	What is watched and the calls of items are told on the channel
 *	given to tl_open (the window's channel of the caller); every notice
 *	read there is given to tl_notice, which says whether it was one of
 *	these. The errors are those the operations answer: E_TMOUT the
 *	desktop did not answer, E_CTX changed since it was read, E_BUSY the
 *	person holds it down, E_OACV the person did not allow this program
 *	to work other programs' windows, E_LIMIT no room for more items,
 *	E_NOEXS or E_OBJ no such window, part or call, or it cannot be
 *	worked so (grey, hidden, not that kind of part).
 *
 *	One TL a process; it is not for two tasks at once.
 */

#ifndef __TS_TACL_H__
#define __TS_TACL_H__

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/uuid.h>
#include <ts/ob.h>
#include <ts/dtreq.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tl_ctx TL;		/* one a process */

/* A value: a number, or letters (UTF-8, len bytes, a nought after them); str freed by tl_val_free */
typedef struct {
	INT	kind;			/* TL_V_NUM / TL_V_STR */
	INT	num;
	UB	*str;
	SZ	len;
} TL_VAL;
#define TL_V_NUM	1
#define TL_V_STR	2

/* What a notice was (TL_EVT.type) */
#define TL_E_NONE	0		/* one of TACL's that tells nothing to be done */
#define TL_E_CHANGE	1		/* a part's value changed */
#define TL_E_RELEASE	2		/* a part let go after a press */
#define TL_E_FUNC	3		/* a call of an item came: tl_func_take takes it */
#define TL_E_GONE	4		/* a window or a part is gone */

typedef struct {
	INT	type;			/* TL_E_* */
	UW	tag;			/* the tag of the part watched or of the item */
	TS_UUID	obj;			/* the part, or the window */
	UINT	serial;			/* the part's change serial after the change */
	ID	by;			/* who did it (T_OBNTMW.by) when tl_who asked it, else 0 */
	INT	how;			/* OB_BY_* when tl_who asked it, else -1 */
	INT	call;			/* TL_E_FUNC: the call's number on the window (T_OBWFCALL.call) */
	INT	item;			/* TL_E_FUNC: the item (tl_func_add's) it is a call of */
} TL_EVT;

/* chan: the key of the channel the notices come to (the caller's window's) */
IMPORT ER   tl_open( TL **p, ID chan );
/* Every call not ended ended (E_ABORT), every item taken off, every watch let go */
IMPORT void tl_close( TL *t );
/* A notice read at the channel, len bytes: TRUE and e when it is TACL's, FALSE another's */
IMPORT BOOL tl_notice( TL *t, CONST void *msg, SZ len, TL_EVT *e );

/* A window: by what it shows (shows) or by its title; both NULL E_PAR, none E_NOEXS */
IMPORT ER   tl_win_find( TL *t, CONST TS_UUID *shows, CONST UB *title, TS_UUID *win );
/* Asked to close as its close box asks it (OB_OPE_CLOSE): the person's path */
IMPORT ER   tl_win_close( TL *t, CONST TS_UUID *win );
/*
 * An item of the window's menu chosen as the person chooses it: the menu
 * asked for (OB_OPE_MENU, the right button on the window), then the item
 * named path[0] pushed in it (OB_OPE_PUSH of the menu), path[1] in the
 * menu under it, and so on, n names in all; an item's name is its words
 * up to a tab. A grey item E_OBJ; none of that name, or a menu that does
 * not come, E_NOEXS. Not chosen, the menu is put away (OB_OPE_CLOSE).
 */
IMPORT ER   tl_menu_choose( TL *t, CONST TS_UUID *win, CONST UB *CONST *path, INT n );
/*
 * The same, the item named by what it is rather than by its words
 * (docs/design/10-display.md 10.11.5): its code in its menu
 * definition, in definition def (NULL any), of value *value (NULL any);
 * an item of a list the program filled (whose items share the list's
 * code) also by its words, label (NULL any). Found wherever it is in the
 * menu, under the items that open the lists it is in, which are pushed
 * in turn. None E_NOEXS, more than one E_PAR, a grey one E_OBJ; not
 * chosen, the menu is put away.
 */
IMPORT ER   tl_menu_choose_code( TL *t, CONST TS_UUID *win, CONST TS_UUID *def, CONST UB *code,
				 CONST D *value, CONST UB *label );

/*
 * A panel by the definition it is made from (10.11.5): box, the UUID of
 * its data box or the one its program gave it, and its number there.
 * tl_panel_find looks among the panels on window win; tl_win_panel finds
 * the window a panel of that definition is on (a dialog, a panel of
 * tools), whatever its title. None E_NOEXS.
 */
IMPORT ER   tl_panel_find( TL *t, CONST TS_UUID *win, CONST TS_UUID *box, INT num, TS_UUID *panel );
IMPORT ER   tl_win_panel( TL *t, CONST TS_UUID *box, INT num, TS_UUID *win );

/*
 * A part of the window's panels: by name, or (name NULL) by its number in
 * its panel. When more than one has it, the one shown is taken: of a
 * panel of tags, the one on the sheet shown (or on every sheet) before
 * those on sheets put away. tl_part_lookup looks in a window or (in a
 * panel, tl_panel_find's) in that panel alone, and by key (not NULL) for
 * a part its program gave a key (ui_key): then the number, if not below
 * nought, and the name, if not NULL, are to be its too.
 */
IMPORT ER   tl_part_find( TL *t, CONST TS_UUID *win, CONST UB *name, INT index, TS_UUID *part );
IMPORT ER   tl_part_lookup( TL *t, CONST TS_UUID *in, CONST UB *name, INT index, CONST UB *key, TS_UUID *part );
/*
 * Its value: the letters of a box, a label or a button, the number of
 * anything else; *serial (NULL not wanted) the change serial, read before
 * the value so that a change made meanwhile leaves it behind, never ahead.
 * The serials tl_ gives (here and TL_EVT.serial) are the change serial
 * and one, never 0, as a part nothing changed yet has serial 0: compare
 * them with each other, not with tessronos.window.serial.
 */
IMPORT ER   tl_part_get( TL *t, CONST TS_UUID *part, TL_VAL *v, UINT *serial );
IMPORT void tl_val_free( TL_VAL *v );

/* Operations; serial not 0: written with OB_OPE_SERIAL, E_CTX when it changed since */
IMPORT ER   tl_part_push( TL *t, CONST TS_UUID *part, UINT serial );
/* A number (a selector's name, 1 up, a tag, a volume) or one of its names */
IMPORT ER   tl_part_choose( TL *t, CONST TS_UUID *part, CONST TL_VAL *v, UINT serial );
IMPORT ER   tl_part_text( TL *t, CONST TS_UUID *part, CONST UB *s, SZ len, UINT serial );
/* Its changes and releases told by tl_notice as TL_E_CHANGE/TL_E_RELEASE, e->tag tag */
IMPORT ER   tl_part_watch( TL *t, CONST TS_UUID *part, UW tag );
IMPORT ER   tl_part_unwatch( TL *t, CONST TS_UUID *part );
/*
 * Whether the parts watched from now on are told with who did it
 * (OB_N_WHO, TL_EVT.by and how): the channel's reader then reads
 * sizeof(T_OBNTMW) bytes of a notice, as one with less room is told
 * E_LIMIT and finds it first again. Off at first.
 */
IMPORT void tl_who( TL *t, BOOL on );

/* Items of the window's 〈機能〉 (10.11.4) */
#define TL_F_CHANGES	0x1		/* it asks for changes (OB_FN_CHANGES) */
#define TL_F_SELECTION	0x2		/* it works on what is selected, grey with nothing (OB_FN_SELECTION) */
/*
 * An item put on: code (NULL: one made) names it on the window and is
 * to be unlike any other process's there; the same name on the same
 * window is the item already put. *item 1 up.
 */
IMPORT ER   tl_func_add( TL *t, CONST TS_UUID *win, CONST UB *name, UINT flags, CONST UB *code, UW tag, INT *item );
/* Taken off, the calls told of it and not taken forgotten; E_OK when its window went with it */
IMPORT ER   tl_func_del( TL *t, INT item );
/* The oldest call of item told and not taken, taken (OB_FN_TAKE): *call 1 up; none E_NOEXS */
IMPORT ER   tl_func_take( TL *t, INT item, INT *call );
/* The letters selected in the call's window's content, a line a paragraph (an element), a link as the name it shows; freed with free */
IMPORT ER   tl_func_text( TL *t, INT call, UB **s, SZ *len );
/* The call ended with result (OB_FN_END): E_OK done, else given up */
IMPORT ER   tl_func_end( TL *t, INT call, ER result );
/* The item put of that name on that window, 0 none */
IMPORT INT  tl_func_find( TL *t, CONST TS_UUID *win, CONST UB *name );
/* An item's name and window (win NULL not wanted); NULL when it is not put */
IMPORT CONST UB *tl_func_name( TL *t, INT item, TS_UUID *win );
/* A call taken: its number on the window and what opening its content answered (tf_open) */
IMPORT ER   tl_func_info( TL *t, INT call, INT *callno, ER *opened );
/*
 * The call the process was started for (its start-up argument, arg of
 * size bytes: a T_DTFUNC) taken as tf_take and tf_open take it: *call
 * as tl_func_take gives one, worked with the same calls. E_PAR when it
 * is no call.
 */
IMPORT ER   tl_func_start( TL *t, CONST void *arg, SZ size, INT *call );
/* A call's window, what it works on (OB_FN_T_*) and how many objects of OB_FN_T_OBJS it was given (NULL not wanted) */
IMPORT ER   tl_func_target( TL *t, INT call, TS_UUID *win, UINT *target, INT *nobj );
/* Object i (0 up) of a call of OB_FN_T_OBJS: the real object and what it holds (SHC_C_*) */
IMPORT ER   tl_func_obj( TL *t, INT call, INT i, TS_UUID *obj, UINT *kind );
/* Its xmlTAD whole (free it), and written in its place, as tf_obj_read and tf_obj_write do */
IMPORT ER   tl_func_obj_read( TL *t, INT call, INT i, UB **buf, SZ *len );
IMPORT ER   tl_func_obj_write( TL *t, INT call, INT i, CONST UB *buf, SZ len );
/* How far it has come (OB_FN_STEP): done of total, total 0 not known */
IMPORT ER   tl_func_step( TL *t, INT call, INT done, INT total );

/* Opening; TL_O_UNSEEN off the screen (DT_F_UNSEEN) */
#define TL_O_UNSEEN	0x1
IMPORT ER   tl_obj_open( TL *t, CONST TS_UUID *obj, UINT flags );
/* The same, *proc the process started for it (all 0 none) */
IMPORT ER   tl_obj_open_proc( TL *t, CONST TS_UUID *obj, UINT flags, TS_UUID *proc );
/*
 * A request to the desktop (DT_REQ_NAME), name (NULL none) carried whole
 * (DT_TAIL_NAME): rq's seq and reply are set here. Its answer's er, and
 * *proc the process it names. E_TMOUT when no answer came in 5 s.
 */
IMPORT ER   tl_desk_ask( TL *t, T_DTREQ *rq, CONST UB *name, TS_UUID *proc );

/* The leave to watch and work other programs' windows (10.11.1): asked the first time, E_OACV refused */
IMPORT ER   tl_peek_ask( TL *t );
/*
 * The screen's key, which tl_peek_ask asks through, opened now and held
 * until tl_close: a process that restricts itself afterwards (ts/sbx.h),
 * shut out of the devices, calls it first. tl_peek_ask opens it itself
 * when it is not held.
 */
IMPORT ER   tl_screen_hold( TL *t );

/*
 * While an answer is waited for, wait(arg, until, again) is called each
 * time none came yet (until: ts_get_mono's ms): TRUE when it let other
 * work run and is to be called again soon, FALSE when the answer is to
 * be waited for at once until then. None set: waited for at once.
 */
typedef BOOL (*TL_WAIT)( void *arg, UD until, BOOL again );
IMPORT void tl_set_wait( TL *t, TL_WAIT wait, void *arg );

/* Helpers */
IMPORT BOOL tl_alive( CONST TS_UUID *u );		/* the object is there */
IMPORT INT  tl_objs_all( UINT type, UINT sub, TS_UUID **p_ids );	/* every object of a kind (free it) */
/* The windows that say they show obj, at the front of *p_list (free it); p_list NULL whether one is */
IMPORT INT  tl_win_showing( CONST TS_UUID *obj, TS_UUID **p_list );
IMPORT UD   tl_now_ms( void );

#ifdef __cplusplus
}
#endif
#endif /* __TS_TACL_H__ */
