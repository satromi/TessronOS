/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tvshc.h
 *	A parsed document (T_TAD) kept in a content object (ts/shc.h), an
 *	element for each child of its body (lib/libtv/tv_shc.c, design
 *	10.11.3)
 *
 *	基本図形編集 and 基本文章編集 edit the tree of their record's xmlTAD
 *	in place. After each operation tv_shc_sync makes the content object
 *	the same as the tree: what was before the body's first child is one
 *	piece of glue, each child of the body an element (a text of nothing
 *	but space between two of them glue), what follows the last child
 *	another piece of glue. A child whose generation (T_TADNODE.gen) has
 *	not moved is not written again. Its kind and box are the program's
 *	to say (fn): a figure's from its shapes, a document's from where its
 *	paragraphs are laid.
 *
 *	The bytes of the pieces in order are what tad_write_mem writes of the
 *	tree, so saving writes them (shc_compose) in its place.
 *
 *	  shc_begin(w);
 *	  tv_shc_sync(s, doc, 0, box, arg);
 *	  shc_sel(w, tv_shc_id(s, node), TRUE) ...
 *	  shc_end(w, 0);
 */

#ifndef __TS_TVSHC_H__
#define __TS_TVSHC_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <ts/tad.h>
#include <ts/shc.h>

typedef struct t_tvshc T_TVSHC;

/*
 * A child of the body: its kind (SHC_K_*) and its box in the content's
 * coordinates. FALSE: it has none (not drawn, or laid nowhere yet).
 */
typedef BOOL (*FN_TVSHC_BOX)( void *arg, CONST T_TADNODE *nd, UINT *p_kind, T_SHCRECT *box );

/* tv_shc_sync's flags */
#define TV_SHC_BOXES	0x0001		/* every child's box asked again, not only the changed ones' */

IMPORT ER   tv_shc_new( T_SHCW *w, T_TVSHC **p_s );
IMPORT void tv_shc_free( T_TVSHC *s );
/*
 * The content object made the same as doc, within the caller's
 * shc_begin..shc_end. A doc other than the one synced before (read
 * again, undone) is written anew whole. On an error (E_NOMEM) the content
 * object may hold part of the change: the next sync writes it anew whole,
 * and saving does not take it (ta_save writes the tree itself).
 */
IMPORT ER   tv_shc_sync( T_TVSHC *s, CONST T_TAD *doc, UINT flags, FN_TVSHC_BOX fn, void *arg );
/* The element nd is or is within (a child of the body), 0 none; and the child an element is */
IMPORT UW   tv_shc_id( CONST T_TVSHC *s, CONST T_TADNODE *nd );
IMPORT T_TADNODE *tv_shc_node( CONST T_TVSHC *s, UW id );

#ifdef __cplusplus
}
#endif

#endif /* __TS_TVSHC_H__ */
