/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shc.h
 *	The content object: what a document, a figure or a sheet holds
 *	while it is edited, kept in an object other processes may read,
 *	and found there by a point, a region, the selection or an ID
 *	(lib/libshc, design 10.11.3)
 *
 *	The program that edits a real object makes a memory object
 *	(OB_T_STORAGE, OB_S_MEMORY, OB_F_TRANSIENT) and keeps in it, at the
 *	end of every operation, the xmlTAD it is editing cut into
 *	elements: a figure's shapes, a document's paragraphs, a sheet's
 *	cells. Each element has an ID, a kind, a box in the content's own
 *	coordinates and its own bytes of xmlTAD; the bytes of all of them
 *	in their order are the document, and that is what saving writes to
 *	the real object's record. The boxes are indexed by an R-tree kept
 *	in the object as well, so a reader asks "what is under this point,
 *	what is in this rectangle" without the program's help.
 *
 *	The program is the only writer. Its window says where its content
 *	object is (record OB_WR_CONTENT of the window, ts/ob.h); another
 *	process reads it, and opens the object, only when it may look at
 *	other programs' windows (the leave of 10.11.1, knl_wmobj_peek).
 *
 *	Records of the object:
 *	  SHC_R_HEAD	T_SHCHEAD, written last in an operation. Watch it
 *			(ob_ntf_evt on this record, OB_E_CHANGE): one notice
 *			comes for each operation.
 *	  SHC_R_ELEM	T_SHCELEM for every slot, in the order of slots
 *	  SHC_R_TEXT	the elements' xmlTAD, each at its off for its len
 *	  SHC_R_TREE	T_SHCRNODE, the R-tree of the elements' boxes
 *	  SHC_R_BUSY	a UW: the serial the writer is writing. Written
 *			first in an operation, so a reader that read the
 *			header (serial s), then the other records, and finds
 *			BUSY still s has read one operation's state whole;
 *			if not, it reads again (a seqlock over records)
 *	  SHC_R_ANS	T_SHCANSR, the answers to the last SHC_ANS_MAX
 *			requests of other processes (see below)
 *
 *	One process reads with T_SHCRD (shc_open..shc_close), the program
 *	writes with T_SHCW (shc_make..shc_drop); the R-tree itself is
 *	T_SHCRT, a structure of arrays without pointers, the same in the
 *	writer's memory and in the record.
 */

#ifndef __TS_SHC_H__
#define __TS_SHC_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <tk/typedef.h>
#include <ts/uuid.h>

#define SHC_MAGIC	0x43485354	/* "TSHC" */
#define SHC_VERSION	1

/* The records */
#define SHC_R_HEAD	0
#define SHC_R_ELEM	1
#define SHC_R_TEXT	2
#define SHC_R_TREE	3
#define SHC_R_BUSY	4
#define SHC_R_ANS	5
#define SHC_NREC	6

/* What is edited (T_SHCHEAD.kind) */
#define SHC_C_FIG	1		/* 基本図形編集: a <figure> */
#define SHC_C_DOC	2		/* 基本文章編集: a <document> */
#define SHC_C_CALC	3		/* 基本表計算: a sheet */

/*
 * What an element is (T_SHCELEM.kind). SHC_K_GLUE is TAD that belongs
 * to no element -- the heading before the body, the space between, the
 * end -- kept so that the elements' bytes in order are the whole
 * document; it has no box and no reader is given it by an address.
 */
#define SHC_K_GLUE	0
#define SHC_K_SHAPE	1		/* a figure's line, rectangle, ellipse, polygon, curve */
#define SHC_K_GROUP	2		/* shapes grouped (a <group>) */
#define SHC_K_LINK	3		/* a virtual object (<link>) */
#define SHC_K_TEXT	4		/* a figure's piece of text, a document's paragraph (<p>) */
#define SHC_K_IMAGE	5		/* a picture */
#define SHC_K_CELL	6		/* a sheet's cell: aux[0] its column, aux[1] its row, from 1 */
#define SHC_K_CHART	7		/* a sheet's chart */
#define SHC_K_SETTING	8		/* not drawn: the paper, the view, the sizes of columns */
#define SHC_K_OTHER	9		/* drawn, of none of the kinds above */

/* What is said of an element (T_SHCELEM.flags) */
#define SHC_E_SEL	0x0001		/* selected */
#define SHC_E_BOX	0x0002		/* it has a box, and the R-tree has it */
#define SHC_E_HIDDEN	0x0004		/* not shown (a hidden link) */
#define SHC_E_LOCKED	0x0008		/* protected from change (固定, 保護) */

/*
 * A rectangle in the content's coordinates, the right and bottom edges
 * past the end, as T_DPRECT. The unit is the content's own: a figure's
 * and a sheet's pixels at 100%, a document laid out to its width.
 */
typedef struct {
	INT	left, top, right, bottom;
} T_SHCRECT;

typedef struct {
	INT	x, y;
} T_SHCPT;

/*
 * An element. Its ID names it for as long as the content object lives:
 * the low SHC_ID_BITS are its slot, the bits above a count of how many
 * times the slot was used, so an ID kept after its element went names
 * nothing (shc_elem gives NULL) rather than another. The order of the
 * elements is ord, from the back (the first drawn, the first in the
 * document) to the front; IDs say nothing of it.
 */
#define SHC_ID_BITS	24
#define SHC_ID_SLOT(id)	( (UW)(id) & ( ( 1U << SHC_ID_BITS ) - 1 ) )
#define SHC_SLOTS_MAX	( 1U << SHC_ID_BITS )

typedef struct {
	UW	id;			/* 0: a free slot */
	UH	kind;			/* SHC_K_* */
	UH	flags;			/* SHC_E_* */
	UW	ord;			/* the order: smaller is further back */
	UW	parent;			/* the element it is within, 0 the body */
	UW	ser;			/* the serial of the operation that last changed it */
	UW	len;			/* bytes of xmlTAD */
	UD	off;			/* where they are in SHC_R_TEXT */
	T_SHCRECT box;			/* with SHC_E_BOX */
	UW	aux[2];			/* the kind's own: a cell's column and row */
	/*
	 * The serial of the operation that last changed its xmlTAD, or put
	 * it in. Its box moved, its flags or the selection changed leave
	 * it: a request with SHC_QF_ELEM is looked at against this.
	 */
	UW	tser;
	UW	rsv;
} T_SHCELEM;

/*
 * How the window shows the content: a point of the window's work area
 * (x, y) is the content's point ((x + sx) * den / num, (y + sy) * den /
 * num). w and h: the work area. A document laid vertically says so in
 * flags.
 */
#define SHC_V_VERT	0x0001

typedef struct {
	INT	sx, sy;			/* scrolled to, in the work area's pixels */
	UW	num, den;		/* the zoom, num / den (1/1 at 100%) */
	INT	w, h;
	UW	flags;			/* SHC_V_* */
} T_SHCVIEW;

/* What the operation of serial changed (T_SHCHEAD.what) */
#define SHC_W_CONTENT	0x0001		/* elements added, changed or taken away */
#define SHC_W_ORDER	0x0002		/* elements put in another order */
#define SHC_W_SEL	0x0004		/* the selection */
#define SHC_W_VIEW	0x0008		/* scrolled, zoomed, the work area sized */
#define SHC_W_SAVED	0x0010		/* saved: the record holds this serial's content */
#define SHC_W_TEXT	0x0020		/* SHC_R_TEXT written anew from its start (made compact) */
#define SHC_W_ALL	0x0040		/* everything written anew: a document read again, an undo */
/*
 * The writer let the object go (shc_drop: the window closed): nothing
 * more will be written. Written as an operation of its own, so a reader
 * watching the header is told; shc_snap then answers E_NOEXS. A writer
 * that ended without it (the process ended abnormally) is known by its
 * window, gone: shc_snap of a reader opened by the window answers
 * E_NOEXS once the window is no more.
 */
#define SHC_W_END	0x0080

typedef struct {
	UW	magic;			/* SHC_MAGIC */
	UH	version;		/* SHC_VERSION */
	UH	kind;			/* SHC_C_* */
	UW	serial;			/* counted up by one for each operation, from 1 */
	UW	what;			/* SHC_W_*: what the operation of serial changed */
	ID	by;			/* who asked for it: 0 the person, else a process */
	ID	pid;			/* the writer */
	TS_UUID	obj;			/* the real object edited */
	INT	recno;			/* and its record the content is saved to */
	UW	saved;			/* the serial whose content the record holds, 0 none */
	UW	nslot;			/* slots in SHC_R_ELEM */
	UW	nelem;			/* elements, glue counted */
	UW	nsel;			/* elements selected */
	UW	rsv0;
	UD	textlen;		/* bytes of SHC_R_TEXT in use (some are no element's) */
	UW	troot;			/* the R-tree's root node, SHC_RT_NONE when empty */
	UW	tnode;			/* nodes in SHC_R_TREE */
	UW	theight;		/* levels of the R-tree, 0 empty */
	UW	rsv1;
	T_SHCRECT changed;		/* the boxes the operation changed, before and after; empty none */
	T_SHCRECT extent;		/* every box */
	T_SHCVIEW view;
	/*
	 * Where another process asks for a change (a queue, OB_S_QUEUE;
	 * zero none): the program does it as its own operation, by that
	 * process (design 10.11.3)
	 */
	TS_UUID	reqq;
	/*
	 * A document's selection within its paragraphs: it begins selfrom
	 * characters into the first element selected and ends selto into
	 * the last, 0 at its end. The characters are the element's text,
	 * what is between its tags in order, counted as Unicode characters
	 * (an entity is the one it stands for, the newlines the record is
	 * written with are counted, tags count nothing, and a <link> is one
	 * character whatever it holds, so that where a selection begins and
	 * ends tells whether a link is in it). Both 0 when whole
	 * elements are selected (a figure, a sheet) or none.
	 */
	UW	selfrom, selto;
	UW	rsv[2];
} T_SHCHEAD;

/* ---------------------------------------------------------------- the R-tree */

/*
 * A node of the R-tree: n entries, each a box and, in a leaf (level
 * 0), an element's ID, above it the index of a node one level down.
 * Nodes are named by their index in the array, so the array is the
 * same wherever it is read. A node other than the root holds at least
 * SHC_RT_MIN entries.
 */
#define SHC_RT_MAX	16
#define SHC_RT_MIN	6
#define SHC_RT_NONE	0xFFFFFFFFU

typedef struct {
	T_SHCRECT box;
	UW	ref;			/* leaf: an element's ID; else a node */
} T_SHCRENT;

typedef struct {
	UH	level;			/* 0 a leaf */
	UH	n;			/* entries; 0 a free node */
	UW	parent;			/* SHC_RT_NONE the root */
	T_SHCRENT e[SHC_RT_MAX];
} T_SHCRNODE;

/*
 * The tree as the writer keeps it. dirty has a bit for each node changed
 * since shc_rt_clean, so only those are written to the record.
 */
typedef struct {
	T_SHCRNODE *node;
	UW	nnode;			/* nodes in use or free, up to the highest used */
	UW	cap;
	UW	root;			/* SHC_RT_NONE empty */
	UW	height;
	UW	nfree;
	UW	freehead;		/* the free nodes, chained by parent; SHC_RT_NONE none */
	UW	*dirty;			/* a bit for each node */
	UW	dcap;			/* words of dirty */
	UW	count;			/* entries in the leaves */
} T_SHCRT;

/* How a region is matched (shc_rt_scan, shc_find) */
#define SHC_A_OVERLAP	0x0000		/* every box that meets it */
#define SHC_A_INSIDE	0x0010		/* every box wholly within it */
#define SHC_A_CONTAINS	0x0020		/* every box that holds it whole (a point: the box under it) */

/* fn gives FALSE to stop */
typedef BOOL (*FN_SHCRT)( void *arg, UW ref, CONST T_SHCRECT *box );

IMPORT void shc_rt_init( T_SHCRT *t );
IMPORT void shc_rt_free( T_SHCRT *t );
IMPORT ER   shc_rt_insert( T_SHCRT *t, CONST T_SHCRECT *box, UW ref );
IMPORT ER   shc_rt_delete( T_SHCRT *t, CONST T_SHCRECT *box, UW ref );	/* E_NOEXS: not there */
IMPORT void shc_rt_clean( T_SHCRT *t );		/* nothing dirty */
/* Over nodes read from wherever: the writer's, a record's copy. How many matched */
IMPORT INT  shc_rt_scan( CONST T_SHCRNODE *node, UW nnode, UW root, CONST T_SHCRECT *r,
			 UINT how, FN_SHCRT fn, void *arg );
/* Every node consistent: boxes cover their children, the levels even, the counts. E_OK or E_SYS */
IMPORT ER   shc_rt_check( CONST T_SHCRT *t );

/* ---------------------------------------------------------------- reading (any process) */

/*
 * The addressing of shc_find: one class, and for a point or a region
 * how it is matched (SHC_A_OVERLAP...), and the order of what is found.
 * SHC_A_VIEW: the key is in the window's work area, taken to the
 * content's coordinates by the view the header says.
 */
#define SHC_A_POINT	0x0001		/* key.pt: the elements whose box holds it */
#define SHC_A_REGION	0x0002		/* key.rect */
#define SHC_A_SELECT	0x0003		/* the elements selected */
#define SHC_A_ID	0x0004		/* key.id */
#define SHC_A_EVERY	0x0005		/* every element but glue */
#define SHC_A_CLASS	0x000F
#define SHC_A_BACK	0x0100		/* from the back to the front (the order of ord) */
#define SHC_A_FRONT	0x0200		/* from the front to the back */
#define SHC_A_VIEW	0x1000

typedef union {
	UW	id;
	T_SHCPT	pt;
	T_SHCRECT rect;
} T_SHCKEY;

typedef struct t_shcrd T_SHCRD;

/* The content of the window win (its UUID), or the content object itself */
IMPORT ER   shc_open( CONST TS_UUID *win, T_SHCRD **p_rd );
IMPORT ER   shc_open_obj( CONST TS_UUID *content, T_SHCRD **p_rd );
/*
 * The content object of a key the process was given (it may read it),
 * which the reader then holds: shc_close closes it, and a failed open
 * closes it at once. For a process that
 * may not open the object by its UUID (T_DTFNOBJ.ckey of ts/dtreq.h).
 */
IMPORT ER   shc_open_key( ID key, T_SHCRD **p_rd );
IMPORT void shc_close( T_SHCRD *rd );
IMPORT ID   shc_key( CONST T_SHCRD *rd );	/* to watch SHC_R_HEAD with ob_ntf_evt */
/*
 * Its copy made the latest whole operation's (read again only when the
 * serial moved). E_OK; E_NOEXS when the writer let it go (SHC_W_END)
 * or, for one opened by its window, the window is gone: the copy is
 * then the last the writer made, and may still be read.
 */
IMPORT ER   shc_snap( T_SHCRD *rd );
IMPORT CONST T_SHCHEAD *shc_head( CONST T_SHCRD *rd );
/* How many were found; the first max of them in ids */
IMPORT INT  shc_find( T_SHCRD *rd, UINT mode, CONST T_SHCKEY *key, UW *ids, INT max );
IMPORT CONST T_SHCELEM *shc_elem( CONST T_SHCRD *rd, UW id );	/* NULL none */
/* An element's xmlTAD; id 0: the whole document, as saving writes it */
IMPORT ER   shc_text( T_SHCRD *rd, UW id, UB *buf, SZ size, SZ *p_asize );
/* Elements changed after serial since, in ids */
IMPORT INT  shc_changed( CONST T_SHCRD *rd, UW since, UW *ids, INT max );

/* ---------------------------------------------------------------- writing (the program) */

typedef struct t_shcw T_SHCW;

/* SHC_END_AT: shc_add puts the element at the front, after every other */
#define SHC_END_AT	0

IMPORT ER   shc_make( UINT kind, CONST TS_UUID *obj, INT recno, T_SHCW **p_w );
IMPORT ER   shc_show( T_SHCW *w, ID winkey );	/* said in the window's OB_WR_CONTENT */
IMPORT void shc_drop( T_SHCW *w );		/* the window's record cleared, the object let go */
IMPORT ID   shc_wkey( CONST T_SHCW *w );
IMPORT CONST TS_UUID *shc_uuid( CONST T_SHCW *w );

/* Between shc_begin and shc_end is one operation: one serial, one notice */
IMPORT void shc_begin( T_SHCW *w );
/* An element put before element before (SHC_END_AT: at the front); its ID, 0 when no room */
IMPORT UW   shc_add( T_SHCW *w, UW before, UINT kind, CONST T_SHCRECT *box,
		     CONST UB *tad, SZ len );
IMPORT ER   shc_set_text( T_SHCW *w, UW id, CONST UB *tad, SZ len );
IMPORT ER   shc_set_box( T_SHCW *w, UW id, CONST T_SHCRECT *box );	/* NULL: none */
/* flags: SHC_E_HIDDEN, SHC_E_LOCKED; the selection and the box stay as they are */
IMPORT ER   shc_set_kind( T_SHCW *w, UW id, UINT kind, UINT flags );
IMPORT ER   shc_set_aux( T_SHCW *w, UW id, UW a0, UW a1, UW parent );
IMPORT ER   shc_move( T_SHCW *w, UW id, UW before );
IMPORT ER   shc_del( T_SHCW *w, UW id );
IMPORT void shc_clear( T_SHCW *w );		/* every element taken away (read again, undone) */
IMPORT ER   shc_sel( T_SHCW *w, UW id, BOOL on );
IMPORT void shc_sel_none( T_SHCW *w );
/* A document's selection within the first and last elements selected (T_SHCHEAD.selfrom, selto) */
IMPORT void shc_sel_text( T_SHCW *w, UW from, UW to );
IMPORT void shc_set_view( T_SHCW *w, CONST T_SHCVIEW *v );
IMPORT void shc_saved( T_SHCW *w );		/* the record now holds what is written */
/* The operation written: by, who asked (0 the person). One OB_E_CHANGE on SHC_R_HEAD */
IMPORT ER   shc_end( T_SHCW *w, ID by );

/* What the writer holds, read back */
IMPORT CONST T_SHCELEM *shc_welem( CONST T_SHCW *w, UW id );
IMPORT UW   shc_first( CONST T_SHCW *w );	/* in order, 0 at the end */
IMPORT UW   shc_next( CONST T_SHCW *w, UW id );
IMPORT CONST UB *shc_wtext( CONST T_SHCW *w, UW id, SZ *p_len );
/* The whole document as saving writes it, in memory of its own (free it); E_NOMEM */
IMPORT ER   shc_compose( CONST T_SHCW *w, UB **p_buf, SZ *p_len );

/* ---------------------------------------------------------------- asking for a change (another process) */

/*
 * Another process does not write the content object: it asks the
 * program, which does what is asked as an operation of its own, by that
 * process (T_SHCHEAD.by), and one 取消 takes it back (design 10.11.3).
 * The request is a message on the queue the header says (reqq): a
 * T_SHCREQ and len bytes after it. The queue is opened by another
 * program only to write, and only with the leave to look at other
 * programs' windows (E_OACV otherwise, from ob_opn_obj); who wrote a
 * message the program learns from the queue (OB_CH_FROM), not from it.
 *
 *   SHC_Q_INSERT	the elements of the xmlTAD (children of the body,
 *			without the body itself) put before element id;
 *			SHC_END_AT after the last. ans.id the first of them
 *   SHC_Q_DELETE	element id taken away
 *   SHC_Q_REPLACE	element id replaced by the one element of the
 *			xmlTAD, where it was; ans.id the new one (an ID
 *			names an element, and this is another)
 *   SHC_Q_ATTR		an attribute of element id set: the bytes are its
 *			name, a nought and its value
 *   SHC_Q_SELECT	the selection: value SHC_QS_ONLY element id alone
 *			(id 0: nothing), SHC_QS_ADD id as well, SHC_QS_OFF
 *			id no more, SHC_QS_RANGE from id to another (the bytes
 *			a T_SHCQSEL). The selection is not taken back by 取消
 *   SHC_Q_UNDO		取消: the last operation taken back
 *
 * A sheet (SHC_C_CALC) takes them of its cells: SHC_Q_REPLACE a cell's
 * piece as cx_write writes it (its <calcPos/> and what follows; the cell
 * keeps its element and ID, which name the place), SHC_Q_ATTR "text"
 * the words or formula as they are typed, SHC_Q_DELETE the cell emptied,
 * SHC_Q_SELECT SHC_QS_ONLY a cell or a chart and SHC_QS_RANGE the cells
 * between two corners. A cell with a link or an image, a piece with
 * one, and SHC_Q_INSERT are not taken (E_NOSPT), nor is a cell a join
 * hides changed (E_OBJ).
 *
 * With SHC_QF_SERIAL, serial is the header's serial the asker read: the
 * program does it only while the content is still that, and answers
 * E_CTX otherwise (as OB_OPE_SERIAL does). With SHC_QF_ELEM instead, it
 * is looked at against the element the request names alone: done while
 * that element's xmlTAD is as it was at serial (T_SHCELEM.tser), so a
 * change of another element meanwhile does not refuse it. The asker
 * reads again and asks again. An element is named by its whole ID, so
 * an ID whose slot was used again since (its upper bits moved on) names
 * nothing.
 *
 * The answer is put in SHC_R_ANS after the operation is written, so an
 * asker that finds it finds the header at that serial or later:
 *   E_OK	done; ans.serial the operation (0: nothing had to change)
 *   E_CTX	the content had changed since serial
 *   E_NOEXS	no such element (gone, or glue); the program let the
 *		content go (SHC_W_END) before doing it
 *   E_BUSY	the program cannot now: the person holds something down.
 *		A write that finds the queue full (requests not yet read
 *		take OB_CH_BYTES) answers E_BUSY too
 *   E_OBJ	the element protected (SHC_E_LOCKED), what is shown cannot
 *		be changed (sealed, 原稿), nothing to take back
 *   E_NOSPT	not a request this program takes, or an element with a
 *		link in it (links are changed by the program's own
 *		operations, which keep what they refer to). A document
 *		takes SHC_Q_REPLACE of a paragraph with links when the
 *		xmlTAD has the same links in the same order, written as
 *		they were: the links are kept as they are, the rest
 *		replaced
 *   E_PAR	not a request; xmlTAD that is no element of the body
 *   E_LIMIT	longer than SHC_Q_BYTES
 *   E_OACV	(from shc_req_open) not allowed to ask
 *
 * The program reads the queue at the end of each turn of its loop, after
 * what the person did is written; one turn does at most SHC_Q_TURN
 * requests, the rest in the next.
 */
#define SHC_Q_MAGIC	0x51485354	/* "TSHQ" */
#define SHC_Q_INSERT	1
#define SHC_Q_DELETE	2
#define SHC_Q_REPLACE	3
#define SHC_Q_ATTR	4
#define SHC_Q_SELECT	5
#define SHC_Q_UNDO	6

#define SHC_QS_ONLY	0
#define SHC_QS_ADD	1
#define SHC_QS_OFF	2
#define SHC_QS_RANGE	3

#define SHC_QF_SERIAL	0x0001		/* serial: the header's, the whole content as it was */
#define SHC_QF_ELEM	0x0002		/* serial: the element id alone as it was (not with SHC_Q_UNDO) */
/*
 * SHC_QF_JOIN: a change joined to the asker's change before it, so that
 * one 取消 takes both back -- what a script changes as one (several
 * elements, or none of them should one fail). Done only when nothing
 * was written since the asker's last request (the person's operation,
 * another asker's), else answered E_CTX; not with SHC_Q_UNDO or
 * SHC_Q_SELECT. A program whose 取消 cannot take back more than one
 * change answers E_NOSPT.
 */
#define SHC_QF_JOIN	0x0004

/*
 * What follows a SHC_Q_SELECT of SHC_QS_RANGE: the elements from id to
 * 'to' (0: id alone) selected, nothing else. A sheet's cells: id and to
 * two corners of the cells taken, from and end 0. A document's
 * paragraphs: id the first, to the last, and within them the characters
 * from 'from' of id up to 'end' of the last, counted as T_SHCHEAD's
 * selfrom and selto are (end 0: to its end).
 */
typedef struct {
	UW	to;
	UW	from;
	UW	end;
	UW	rsv;
} T_SHCQSEL;

#define SHC_Q_BYTES	( 64 * 1024 )	/* a request at most, what follows it counted */
#define SHC_Q_TURN	16		/* requests done in one turn of the program's loop */

typedef struct {
	UW	magic;			/* SHC_Q_MAGIC */
	UH	op;			/* SHC_Q_* */
	UH	flags;			/* SHC_QF_* */
	UW	seq;			/* the asker's, told back in the answer */
	UW	serial;			/* with SHC_QF_SERIAL: the header's serial read */
	UW	id;			/* the element */
	UW	value;			/* SHC_Q_SELECT: SHC_QS_* */
	UW	len;			/* bytes after the structure */
	UW	rsv;
} T_SHCREQ;

typedef struct {
	ID	by;			/* the process that asked */
	UW	seq;			/* its T_SHCREQ.seq */
	ER	er;
	UW	id;			/* the element made (SHC_Q_INSERT, SHC_Q_REPLACE), else 0 */
	UW	serial;			/* the operation that did it, 0 none */
	UW	rsv;
} T_SHCANS;

/* SHC_R_ANS: the count-th answer (from 0) is a[count % SHC_ANS_MAX] */
#define SHC_ANS_MAX	64

typedef struct {
	UW	count;			/* answers given since the object was made */
	UW	rsv;
	T_SHCANS a[SHC_ANS_MAX];
} T_SHCANSR;

typedef struct t_shcrq T_SHCRQ;

/*
 * The queue the content rd's header names (after shc_snap), opened to
 * ask: E_NOSPT the program takes none, E_NOEXS it let the content go,
 * E_OACV not allowed
 */
IMPORT ER   shc_req_open( T_SHCRD *rd, T_SHCRQ **p_q );
/* The same with a key of the queue the process was given (to write), which the asker then holds (closed when it fails) */
IMPORT ER   shc_req_open_key( T_SHCRD *rd, ID qkey, T_SHCRQ **p_q );
IMPORT void shc_req_close( T_SHCRQ *q );
/*
 * A request sent without waiting: r's magic, len and seq filled, data
 * its len bytes. E_BUSY the queue is full, E_NOEXS the program let it go
 */
IMPORT ER   shc_req_send( T_SHCRQ *q, T_SHCREQ *r, CONST void *data, SZ len );
/* The answer to seq, waited for up to tmo ms: E_OK and *ans; E_TMOUT; E_NOEXS the program went without one */
IMPORT ER   shc_req_wait( T_SHCRQ *q, UW seq, T_SHCANS *ans, TMO tmo );
/* Both: the answer's er, or what sending or waiting answered (ans->er the same) */
IMPORT ER   shc_req_do( T_SHCRQ *q, UINT op, UINT flags, UW serial, UW id, UW value,
			CONST void *data, SZ len, T_SHCANS *ans, TMO tmo );

/* The program's side */
IMPORT void shc_set_reqq( T_SHCW *w, CONST TS_UUID *q );	/* in the header, and said by shc_show */
IMPORT UW   shc_wserial( CONST T_SHCW *w );		/* the serial of the last operation written */
IMPORT ER   shc_answer( T_SHCW *w, CONST T_SHCANS *a );	/* put in SHC_R_ANS */
/*
 * Whether r may be done on the content as w holds it now, by its
 * SHC_QF_SERIAL or SHC_QF_ELEM: E_OK, E_CTX changed since, E_NOEXS no
 * such element, E_PAR SHC_QF_ELEM with nothing to look at it by
 */
IMPORT ER   shc_req_check( CONST T_SHCW *w, CONST T_SHCREQ *r );

/*
 * The program's queue (OB_S_QUEUE, a channel of its own): made with the
 * content object before shc_show, so that the header says it, and its
 * coming watched at the program's channel port (a notice of the
 * queue's UUID). At the end of each turn of its loop the program reads
 * what was asked, at most SHC_Q_TURN, and answers each (shc_answer):
 *
 *   shc_wq_read	the next request in *r, the bytes after it in
 *			*p_data, who asked (OB_CH_FROM, not the request's
 *			word) in *p_by. E_TMOUT none left; E_PAR, E_LIMIT
 *			one taken off that is no request, to be answered so
 *			(*r as much of it as came)
 *   shc_wq_more	more may wait: the program's channel told, so that
 *			the next turn comes without the person
 *   shc_wq_drop	taken away (written to from now on: E_DLT), once
 *			what is left was read and answered E_NOEXS
 */
typedef struct t_shcwq T_SHCWQ;

IMPORT ER   shc_wq_make( T_SHCW *w, ID port, T_SHCWQ **p_q );
IMPORT CONST TS_UUID *shc_wq_uuid( CONST T_SHCWQ *q );
IMPORT ER   shc_wq_read( T_SHCWQ *q, T_SHCREQ *r, CONST UB **p_data, ID *p_by );
IMPORT void shc_wq_more( T_SHCWQ *q );
IMPORT void shc_wq_drop( T_SHCWQ *q );

#ifdef __cplusplus
}
#endif

#endif /* __TS_SHC_H__ */
