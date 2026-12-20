/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	objalias.h
 *	The second names of an object other than its own (objalias.c):
 *	a hard link a POSIX program made under another name
 */

#ifndef __OBJALIAS_H__
#define __OBJALIAS_H__

#include <ts/uuid.h>

/*
 * The links of a box as names: knl_ob_lnk_all's, each object once for
 * its own name (alias[i] NULL; not when the box links it only under
 * second names) and once more for each second name it has in the box
 * (alias[i] Kmalloc'd, the caller frees it). *p_cnt may be more than
 * max: only max were given.
 */
IMPORT ER   knl_ob_lnk_all_alias( CONST TS_UUID *box, TS_UUID *ids, UB **alias, INT max, INT *p_cnt );

/*
 * The same from metadata the caller read already (the object's whole
 * metadata, len bytes): whether the box shows the object by its own name
 * (*p_own), and its second names in the box, Kmalloc'd into alias (at
 * most max): how many there are, or an error.
 */
IMPORT INT  knl_objal_parse( CONST UB *meta, INT len, CONST TS_UUID *box, UB **alias, INT max, BOOL *p_own );

/* Whether name (as the object layer keeps it) is a second name of u in box */
IMPORT BOOL knl_objal_find( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name );

/* A second name of u in box, the box linking u when it does not yet (under the box's lock) */
IMPORT ER   knl_objal_add( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name );

/*
 * A name of u in box taken away: name a second name, or NULL for the
 * object's own. 1 when the box's link to u was taken out with it (the
 * box holds no name of u any more), 0 when the link stays, or an error.
 * file: u is of the file's form (its name is its file name, xf_rename).
 */
IMPORT INT  knl_objal_del( CONST TS_UUID *box, CONST TS_UUID *u, CONST UB *name, BOOL file );

/* The box shows u by its own name again (the own name moved or linked into it) */
IMPORT ER   knl_objal_own( CONST TS_UUID *box, CONST TS_UUID *u );

/* The names of u more than the links to it (st_nlink is the links and this) */
IMPORT INT  knl_objal_extra( CONST TS_UUID *u );

/*
 * A link of box to u went (the box's link table changed): the box's
 * entries are taken out of u's metadata soon after, by a task of
 * objalias.c's own. Takes no lock that sleeps: called under a volume's.
 */
IMPORT void knl_objal_note( CONST TS_UUID *box, CONST TS_UUID *u );

/* The task that takes them out started, once the objects are up */
IMPORT void knl_objal_start( void );

/* Whether none waits to be taken out */
IMPORT BOOL knl_objal_idle( void );

#endif /* __OBJALIAS_H__ */
