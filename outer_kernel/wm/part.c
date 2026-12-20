/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	part.c
 *	Parts, panels and menus (design 16.2.2, stage 10b)
 *
 *	A panel is a rectangle in a window's work area holding a list of
 *	parts. Everything it draws comes from its definition and from the
 *	numbered look table; nothing here carries a measurement of its own
 *	except the few this file names, and those are named once.
 *
 *	The definition is copied when the panel opens. A pointer into shared
 *	memory could be neither freed when its program died nor kept from
 *	being changed under another program's screen; a copy of a few
 *	hundred bytes rules out both (design 16.2.3).
 *
 *	A menu is a panel whose parts are one column of buttons. Saying it
 *	that way means a menu and a panel cannot drift apart in how they
 *	are drawn, hit or answered.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/part.h>
#include <ts/wm.h>
#include <ts/keymap.h>
#include <ts/dp.h>
#include <ts/hid.h>
#include <ts/fn.h>
#include <ts/dbox.h>
#include <ts/disp.h>
#include <ts/ob.h>
#include <ts/look.h>
#include <ts/kconv.h>
#include <ts/om.h>
#include <ts/img.h>
#include <ts/uuid.h>
#include "wmobj.h"
#include "pdraw.h"

/* What a panel takes for itself. One place, as with a window's frame. */
#define PN_EDGE		2		/* the line around a panel */
#define PN_GAP		4		/* between the edge and what is inside */
#define PN_MARK		6		/* the mark on a choice that is on */
#define PN_INSET	4		/* how far in from its outline a panel's frame is */
#define PN_FRAME_W	8		/* and how wide */

/*
 * The most of a window a panel will keep a copy of. A panel larger
 * than this is drawn over what is there and the program is told to
 * draw that part again when it closes, which is slower but wants no
 * memory.
 */
#define PN_UNDER_MAX	( 4 * 1024 * 1024 )

/* A colour no pixel of a saved rectangle can be, so all of it is laid */
#define PN_NO_CLEAR	0xFF000000U

typedef struct {
	BOOL		used;
	BOOL		is_menu;
	INT		wid;
	T_WMPANEL	def;			/* the copy this panel owns */
	INT		pressed;		/* the part being pressed, -1 for none */
	INT		focus;			/* the box the letters go into, -1 */
	INT		hot;			/* the menu item under the pointer */
	UINT		answer;
	INT		cmd;			/* what a menu answered */
	INT		child;			/* the menu open beside a row, 0 none */
	INT		parent;			/* the menu this one opened from */
	INT		at_row;			/* which row of the parent opened it */
	INT		pend;			/* the row whose list opens once the pointer has stayed, -1 */
	UD		pend_at;		/* since when (ns) */
	BOOL		kept;			/* the list beside a row stays: the row was clicked */

	/*
	 * What was under it before it opened. A menu covers part of a
	 * window that belongs to a program, and that program cannot be
	 * asked to draw itself again while the menu is up -- it is
	 * waiting for what the menu answers. So the pixels are kept here
	 * and laid back when the menu goes, which is the only way a menu
	 * can be opened over anything at all.
	 */
	UW		*under;
	INT		under_w, under_h;
	BOOL		under_dev;		/* under is the window's own pixels at a scale (dp_get_dev) */

	/* a menu's list is a popup window of its own: that window, and the
	   window the menu was opened from */
	INT		popup;
	INT		owner_wid;

	/*
	 * What a press is holding: the name of a selector or the tag held
	 * (1 up), the half of a field's marks, whether the pointer is still
	 * on what went down, and a scrolling selector's knob taken.
	 */
	INT		held_at;
	INT		held_half;
	BOOL		held_in;
	BOOL		held_knob;
	/* where a tag held went down, and its press as it came: a tag moved from there is pulled out (OB_E_PULL) */
	T_WMEV		held_ev;

	/*
	 * Beside what the program draws itself: a panel that is not the
	 * whole of its window's work area -- the buttons along the top of
	 * a window whose content is the program's. The keys are the
	 * content's, so none of its boxes has the letters until it is
	 * pressed, and a press on the content takes them away again.
	 */
	BOOL		beside;

	/*
	 * A panel of tags whose sheets scroll (P_SCROLL on its tags, the
	 * index scr; -1 none): the height it was defined with, how much
	 * shorter its window's work area has made it (cut), where the tags'
	 * foot and their sheet's foot were defined, and how far the sheet
	 * shown (sy_sheet) is scrolled. The parts of the sheet stand sy
	 * higher and are drawn only inside the sheet above its foot parts
	 * (P_FOOT), which rise by cut with the panel's foot.
	 */
	INT		scr;
	INT		full_h;
	INT		cut;
	INT		tag_b0, tag_ib0;
	INT		sy, sy_sheet;
	/* what shows of the sheet, worked out once for a whole drawing of the panel */
	T_DPRECT	vcache;
	BOOL		vvalid;
} PANEL;

/*
 * The panels, by number (1 up): pn_n of them in use or free, as many as
 * have been open at once. Each is allocated once and never freed, and a
 * larger table is made whole before it is put in place, the one before
 * kept, so that pn_of reads it without the panels' lock. The table grows
 * under that lock, as panels open.
 */
#define PN_FIRST	32

LOCAL PANEL	*pn_tab0[1];
LOCAL PANEL	**volatile pn_tab = pn_tab0;
LOCAL volatile INT	pn_n = 0;

/* A free panel's place (0 up), the table made larger when none is: E_NOMEM */
LOCAL INT pn_slot( void )
{
	PANEL	**t;
	INT	i, n = pn_n, nn;

	for ( i = 0; i < n; i++ ) {
		if ( !pn_tab[i]->used ) {
			return i;
		}
	}
	if ( n > 0x0FFFFFFF / 2 ) {
		return E_NOMEM;
	}
	nn = ( n > 0 ) ? n * 2 : PN_FIRST;
	t = (PANEL **)Kmalloc(sizeof(PANEL *) * (SZ)nn);
	if ( t == NULL ) {
		return E_NOMEM;
	}
	for ( i = 0; i < n; i++ ) {
		t[i] = pn_tab[i];
	}
	for ( i = n; i < nn; i++ ) {
		t[i] = (PANEL *)Kcalloc(1, sizeof(PANEL));
		if ( t[i] == NULL ) {
			while ( --i >= n ) Kfree(t[i]);
			Kfree(t);
			return E_NOMEM;
		}
	}
	__sync_synchronize();
	pn_tab = t;			/* the table before is not freed: it may be being read */
	__sync_synchronize();
	pn_n = nn;
	return n;
}

EXPORT INT wm_panel_last( void )
{
	return pn_n;
}

/*
 * What draws a panel, and what moves its sheet, one task at a time. A
 * panel is drawn by the task of the program that writes one of its parts
 * (ob_wri_rec), by the task that reads the input (a press, the caret's
 * blink, the wheel) and by the desktop's working a window's bar, on any
 * processor: two drawings at once lay the panel's ground over each
 * other's parts, and each narrows what its window's environment may draw
 * (a sheet that scrolls, a box's letters) and puts back what it found,
 * which may be the other's narrowing -- left so, the window draws in a
 * strip of itself from then on. The task holding it may take it again
 * (a drawing calls drawing); it is taken before the window manager's and
 * the objects' locks, never under them.
 */
LOCAL ID	pn_mtx = 0;
LOCAL ID	pn_owner = 0;
LOCAL INT	pn_depth = 0;

EXPORT ER knl_pn_init( void )
{
	T_CMTX	c;

	if ( pn_mtx > 0 ) {
		return E_OK;
	}
	knl_memset(&c, 0, sizeof(c));
	c.mtxatr = TA_INHERIT;
	pn_mtx = tk_cre_mtx(&c);
	return ( pn_mtx > 0 ) ? E_OK : (ER)pn_mtx;
}

LOCAL void pn_lock( void )
{
	ID	me = tk_get_tid();

	if ( pn_mtx <= 0 ) {
		return;
	}
	if ( pn_owner == me ) {
		pn_depth++;
		return;
	}
	tk_loc_mtx(pn_mtx, TMO_FEVR);
	pn_owner = me;
	pn_depth = 1;
}

LOCAL void pn_unlock( void )
{
	if ( pn_mtx <= 0 || pn_owner != tk_get_tid() ) {
		return;
	}
	if ( --pn_depth > 0 ) {
		return;
	}
	pn_owner = 0;
	tk_unl_mtx(pn_mtx);
}

/*
 * The list of a pop-up, open: one at a time on the whole screen, since
 * while it is open every input is its own. Its panel, the panel and the
 * part it was opened from, which name its first row is (0 up), when the
 * press that opened it was, and whether a press has been made in it
 * since -- before one, a release just after the opening press leaves
 * the list standing, which is how a click opens it.
 */
LOCAL INT	ls_pid = 0;
LOCAL INT	ls_owner = 0;
LOCAL INT	ls_part = -1;
LOCAL INT	ls_first = 0;
LOCAL INT	ls_hot0 = -1;		/* the row under the opening press: where a click stays */
LOCAL T_WMCLICK	ls_click;		/* the press that opened it, to its release */

LOCAL void pop_open( INT pid, INT i, CONST T_WMEV *ev );
LOCAL BOOL knl_pn_list_event_u( CONST T_WMEV *ev );
LOCAL void pop_close( BOOL draw );
LOCAL void pn_names_drop( T_WMPANEL *def );
LOCAL ER   pn_room( T_WMPANEL *def, INT want );
LOCAL void pn_def_drop( T_WMPANEL *def );
LOCAL INT  tlen( CONST UB *t );
LOCAL UB  *tx( T_WMPART *pt );
LOCAL UB  *bytes_dup( CONST UB *s, SZ n, SZ room );
LOCAL INT  s_len( CONST UB *s );
LOCAL BOOL text_room( T_WMPART *pt, INT len );

/*
 * The caret of the box with the keys blinks, and one conversion at a
 * time is under way in one box of one panel: the converter's session is
 * kept here for the panels' boxes, as the text windows keep theirs.
 */
LOCAL BOOL	pn_lit = TRUE;		/* the caret in the lit half of its blink */
LOCAL UD	pn_lit_at = 0;
LOCAL INT	pn_kid = 0;
LOCAL T_KCOUT	*pn_kout = NULL;
LOCAL T_PDCONV	*pn_conv = NULL;	/* what is being converted */
LOCAL INT	pn_conv_pid = 0;	/* in which panel's box */
LOCAL INT	pn_conv_i = -1;
LOCAL INT	pn_first = 0;		/* the number of the first candidate listed */
LOCAL INT	pn_roman = -1;		/* how the session is typed into, as last set */
/*
 * The candidates of the conversion, listed as a plain window's are
 * (knl_wm_cand_show): in a window of the system's own under the box,
 * with the standard frame and a scroll bar, whatever room the panel has
 */
LOCAL INT	pn_cpop = 0;		/* the list's window, 0 none */
LOCAL INT	pn_cpop_pid = 0;	/* the panel it is for */
LOCAL INT	pn_cn = 0;		/* the names it shows */
LOCAL T_WMBAR	pn_cbar;		/* what its bar shows */
LOCAL BOOL	pn_chold = FALSE;	/* its bar's knob held */
LOCAL INT	pn_chold_at = 0;	/* where the knob was last told to be */
LOCAL T_OBWCAND	pn_cw;			/* the list as it is put up */
/*
 * The input mode of the key being worked (knl_pn_key_in), under the
 * panels' lock: a key worked after it came -- once its program has read
 * up to it -- is worked in the mode it was typed in, not in the mode now
 */
LOCAL BOOL	pn_kmode_on = FALSE;
LOCAL UINT	pn_kmode = 0;

LOCAL INT  list_rowh( void );
LOCAL INT  list_rows( CONST T_DPRECT *r );
LOCAL void list_press( PANEL *p, T_WMPART *pt, INT x, INT y );
LOCAL BOOL box_key( T_WMPART *pt, UINT code, UINT mods );
LOCAL void menu_sub_open( INT pid, INT row );
LOCAL void menu_sub_keep( INT pid, INT row );
LOCAL INT  menu_deepest( INT pid );
LOCAL BOOL menu_in_child( CONST PANEL *p, INT wid );
LOCAL void menu_paint( PANEL *p );
typedef struct {
	INT	cw, ch, row, base, ind_w, ind_h, indent, hpad, vpad;
} MNMET;
LOCAL void mn_metrics( MNMET *m );


/*
 * The face panels and menus write with, at the size they write in. The
 * face is shared by everything on the screen and each user sets the
 * size it wants, so a panel that took the size as it found it would
 * measure a row at one size and draw it at another -- and a row
 * measured too narrow loses its last letters.
 */
#define PN_FONT_SIZE	16

LOCAL ID pn_font( void )
{
	ID	fid = fn_system();

	if ( fid > 0 ) {
		fn_set_size(fid, PN_FONT_SIZE);
	}

	return fid;
}

/* Whether a part is shown but cannot be worked */
#define PART_GREY(pt)	( ( (pt)->type & (P_DISABLE | P_INACT) ) != 0 )

/* The tag a panel's tags show, 0 when it has none */
LOCAL INT pn_sheet( CONST PANEL *p )
{
	INT	i;

	for ( i = 0; i < p->def.npart; i++ ) {
		if ( WM_PT_KIND(p->def.part[i].type) == TG_PARTS ) {
			return p->def.part[i].value;
		}
	}
	return 0;
}

/* Whether a part is shown: not put away, and under the tag shown or every one */
LOCAL BOOL pn_shown( CONST PANEL *p, CONST T_WMPART *pt )
{
	if ( ( pt->type & P_GONE ) != 0 ) {
		return FALSE;
	}
	return (BOOL)( pt->sheet == 0 || pt->sheet == pn_sheet(p) );
}

/* Whether a part takes the keys: a box of some kind, shown and able to be worked */
LOCAL BOOL pn_takes_keys( CONST PANEL *p, CONST T_WMPART *pt )
{
	UINT	k = WM_PT_KIND(pt->type);

	return (BOOL)( ( k == TB_PARTS || k == XB_PARTS || k == NB_PARTS || k == SB_PARTS )
		       && !PART_GREY(pt) && pn_shown(p, pt) );
}

/*
 * A part Tab moves to (design 11.34.2): the boxes that take letters, and
 * the parts that are pressed or chosen from -- the switches, the push
 * buttons, the selectors and the volume (not those showing a picture,
 * which have no look for it) -- so that a panel is worked
 * from the keys alone: Space or Enter presses the one chosen, the arrows
 * move what a selector or a volume shows.
 */
LOCAL BOOL pn_takes_tab( CONST PANEL *p, CONST T_WMPART *pt )
{
	UINT	k = WM_PT_KIND(pt->type);

	if ( pn_takes_keys(p, pt) ) {
		return TRUE;
	}
	return (BOOL)( ( k == AS_PARTS || k == MS_PARTS || k == WS_PARTS || k == SS_PARTS || k == VL_PARTS )
		       && !PART_GREY(pt) && pn_shown(p, pt) );
}

/* ---------------------------------------------------------------- shapes */


LOCAL BOOL rect_has( CONST T_DPRECT *r, INT x, INT y )
{
	return ( x >= r->left && x < r->right && y >= r->top && y < r->bottom );
}

LOCAL PANEL *pn_of( INT pid )
{
	INT	n = pn_n;		/* first: a table is in place before its count is */
	PANEL	**t;

	__sync_synchronize();
	t = pn_tab;
	if ( pid < 1 || pid > n ) {
		return NULL;
	}

	return ( t[pid - 1]->used ) ? t[pid - 1] : NULL;
}

LOCAL T_WMPART *part_of( PANEL *p, INT num )
{
	INT	i;

	for ( i = 0; i < p->def.npart; i++ ) {
		if ( p->def.part[i].num == num ) {
			return &p->def.part[i];
		}
	}

	return NULL;
}

/*
 * How far a part stands from its place in the definition, in a panel
 * whose sheets scroll: a part at the foot rises with the panel's foot,
 * the tags stay, and every other part is as far up as the sheet is
 * scrolled. Nought in any other panel.
 */
LOCAL INT part_dy( CONST PANEL *p, CONST T_WMPART *pt )
{
	if ( p->scr < 0 || WM_PT_KIND(pt->type) == TG_PARTS ) {
		return 0;
	}
	return ( ( pt->type & P_FOOT ) != 0 ) ? -p->cut : -p->sy;
}

/*
 * Where a panel of tags' own coordinates start in the work area: its tags
 * are laid out in the panel's coordinates (pd_tag_at, pd_tag_list), a
 * press and a part's rectangle are in the work area's
 */
LOCAL void tag_org( CONST PANEL *p, CONST T_WMPART *pt, INT *p_ox, INT *p_oy )
{
	*p_ox = p->def.r.left;
	*p_oy = p->def.r.top + part_dy(p, pt);
}

/* Whether a part moves as the sheet is scrolled: shown only inside the sheet (pn_view) */
LOCAL BOOL part_scrolls( CONST PANEL *p, CONST T_WMPART *pt )
{
	return (BOOL)( p->scr >= 0 && WM_PT_KIND(pt->type) != TG_PARTS && ( pt->type & P_FOOT ) == 0 );
}

/* A part's rectangle in the work area, from its place inside the panel */
LOCAL void part_rect( CONST PANEL *p, CONST T_WMPART *pt, T_DPRECT *out )
{
	INT	dy = part_dy(p, pt);

	out->left   = p->def.r.left + pt->r.left;
	out->top    = p->def.r.top + pt->r.top + dy;
	out->right  = p->def.r.left + pt->r.right;
	out->bottom = p->def.r.top + pt->r.bottom + dy;
}

/* The panel of tags that makes a panel's sheets scroll (P_SCROLL), found again as the parts change */
LOCAL void pn_find_scroller( PANEL *p )
{
	INT	i, was = p->scr;

	p->scr = -1;
	for ( i = 0; i < p->def.npart && !p->is_menu; i++ ) {
		if ( WM_PT_KIND(p->def.part[i].type) == TG_PARTS && ( p->def.part[i].type & P_SCROLL ) != 0 ) {
			p->scr = i;
			break;
		}
	}
	if ( p->scr >= 0 && was < 0 ) {
		/* the feet as defined: what the panel is made shorter from */
		p->tag_b0 = p->def.part[p->scr].r.bottom + p->cut;
		p->tag_ib0 = p->def.part[p->scr].inner.bottom + p->cut;
	}
}

/*
 * What of a scrolling panel's sheet shows its parts, in the work area:
 * the sheet of the tag shown (under the lower row of tags when it has
 * one) inside its outline, down to the head of the highest part at its
 * foot. *p_max is how far the sheet can be scrolled: how much further
 * down than that the lowest of its other parts reaches.
 */
LOCAL BOOL pn_view( CONST PANEL *p, T_DPRECT *v, INT *p_max )
{
	T_WMPART	*tg;
	T_DPRECT	s;
	INT		i, foot = 0x7FFFFFFF, low = 0;

	if ( p->scr < 0 || p->scr >= p->def.npart ) {
		return FALSE;
	}
	tg = (T_WMPART *)&p->def.part[p->scr];
	pd_tag_sheet(tg, &s);
	v->left = p->def.r.left + s.left + 2;
	v->top = p->def.r.top + s.top + 2;
	v->right = p->def.r.left + s.right - 2;
	v->bottom = p->def.r.top + s.bottom - 2;
	for ( i = 0; i < p->def.npart; i++ ) {
		CONST T_WMPART	*pt = &p->def.part[i];

		if ( i == p->scr || !pn_shown(p, pt) ) {
			continue;
		}
		if ( ( pt->type & P_FOOT ) != 0 ) {
			if ( pt->r.top - p->cut < foot ) foot = pt->r.top - p->cut;
		} else if ( pt->r.bottom > low ) {
			low = pt->r.bottom;
		}
	}
	if ( foot != 0x7FFFFFFF && p->def.r.top + foot < v->bottom ) {
		v->bottom = p->def.r.top + foot;
	}
	if ( v->bottom < v->top ) {
		v->bottom = v->top;
	}
	if ( p_max != NULL ) {
		*p_max = p->def.r.top + low - v->bottom;
		if ( *p_max < 0 ) *p_max = 0;
	}
	return TRUE;
}

/* How far the sheet is scrolled, kept within what it can be: from the top for a sheet shown anew */
LOCAL void pn_settle( PANEL *p )
{
	T_DPRECT	v;
	INT		mx = 0, sheet;

	if ( !pn_view(p, &v, &mx) ) {
		p->sy = 0;
		return;
	}
	sheet = p->def.part[p->scr].value;
	if ( sheet != p->sy_sheet ) {
		p->sy = 0;
		p->sy_sheet = sheet;
	}
	if ( p->sy > mx ) p->sy = mx;
	if ( p->sy < 0 ) p->sy = 0;
}

/*
 * The window's right bar, when it has one, as the panel's: all of the
 * sheet against what of it shows, in pixels. A sheet that shows whole
 * has the knob over the whole bar, and there is nothing to work.
 */
LOCAL void pn_bar( PANEL *p )
{
	T_WMWIN		w;
	T_WMBAR		b;
	T_DPRECT	v;
	INT		mx = 0, vh;

	if ( !pn_view(p, &v, &mx) || wm_ref(p->wid, &w) < E_OK || ( w.attr & WM_ATTR_RBAR ) == 0 ) {
		return;
	}
	vh = v.bottom - v.top;
	if ( vh < 1 ) vh = 1;
	knl_memset(&b, 0, sizeof(b));
	b.lo = 0;
	b.hi = vh + mx;
	b.clo = p->sy;
	b.chi = p->sy + vh;
	(void)wm_set_bar(p->wid, WM_BAR_R, &b);
}

/*
 * A scrolling panel made as tall as its window's work area lets it, up
 * to the height it was defined with: shorter, its foot and the tags'
 * sheet rise with the work area's foot, and its sheets scroll.
 */
LOCAL void pn_fit( PANEL *p )
{
	T_WMWIN		w;
	T_WMPART	*tg;
	INT		h, cut;

	if ( p->scr < 0 || wm_ref(p->wid, &w) < E_OK ) {
		return;
	}
	tg = &p->def.part[p->scr];
	h = ( w.work.bottom - w.work.top ) - p->def.r.top;
	cut = p->full_h - h;
	if ( cut > p->tag_ib0 - tg->inner.top - 1 ) cut = p->tag_ib0 - tg->inner.top - 1;
	if ( cut < 0 ) cut = 0;
	p->cut = cut;
	p->def.r.bottom = p->def.r.top + p->full_h - cut;
	tg->r.bottom = p->tag_b0 - cut;
	tg->inner.bottom = p->tag_ib0 - cut;
	pn_settle(p);
}

EXPORT void knl_pn_fit( INT pid )
{
	PANEL	*p = pn_of(pid);

	if ( p != NULL && !p->is_menu ) {
		pn_lock();
		pn_fit(p);
		pn_unlock();
	}
}

/* A part of the sheet brought into what shows of it: the box Tab gives the keys to */
LOCAL void pn_reveal( PANEL *p, INT i )
{
	T_DPRECT	v, r;

	pn_lock();
	if ( i < 0 || i >= p->def.npart || !part_scrolls(p, &p->def.part[i]) || !pn_view(p, &v, NULL) ) {
		pn_unlock();
		return;
	}
	part_rect(p, &p->def.part[i], &r);
	if ( r.top < v.top ) {
		p->sy -= v.top - r.top;
	} else if ( r.bottom > v.bottom ) {
		/* its foot into sight, but never its head out of it */
		p->sy += ( r.bottom - v.bottom < r.top - v.top ) ? r.bottom - v.bottom : r.top - v.top;
	}
	pn_settle(p);
	pn_unlock();
}

EXPORT BOOL knl_pn_scroll( INT wid, INT pos )
{
	INT	i;

	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( !p->used || p->is_menu || p->wid != wid || p->scr < 0 ) {
			continue;
		}
		pn_lock();
		p->sy = pos;
		pn_settle(p);
		pn_unlock();
		wm_panel_draw(i + 1);
		wm_update();
		return TRUE;
	}
	return FALSE;
}

/* ---------------------------------------------------------------- the object layer's view */

/* How many parts a panel has, and whether it is a menu */
EXPORT INT knl_pn_count( INT pid, BOOL *p_menu )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return E_ID;
	}
	if ( p_menu != NULL ) {
		*p_menu = p->is_menu;
	}
	return p->def.npart;
}

/*
 * A part put on a panel that is open, after the ones it has: its place
 * among them is answered. The caller draws the panel again.
 */
LOCAL INT knl_pn_add_u( INT pid, CONST T_WMPART *pt );

EXPORT INT knl_pn_add( INT pid, CONST T_WMPART *pt )
{
	INT	res;

	pn_lock();
	res = knl_pn_add_u(pid, pt);
	pn_unlock();
	return res;
}

LOCAL INT knl_pn_add_u( INT pid, CONST T_WMPART *pt )
{
	PANEL		*p = pn_of(pid);
	T_WMNAMES	*nm;
	INT		i;
	ER		er;

	if ( p == NULL || p->is_menu ) {
		return E_ID;
	}
	if ( pt == NULL ) {
		return E_PAR;
	}
	/* the table made larger under the panels' lock: nothing draws or works the panel meanwhile */
	er = pn_room(&p->def, p->def.npart + 1);
	if ( er < E_OK ) {
		return er;
	}
	nm = pd_names_dup(pt->names, &er);	/* the panel's own, as opening one copies them */
	if ( er < E_OK ) {
		return er;
	}
	i = p->def.npart;
	p->def.part[i] = *pt;
	p->def.part[i].names = nm;
	if ( !wm_part_long_dup(&p->def.part[i]) ) {
		pd_names_free(nm);
		knl_memset(&p->def.part[i], 0, sizeof(T_WMPART));
		return E_NOMEM;
	}
	p->def.npart++;
	pn_find_scroller(p);

	return i;
}

/* A part taken off a panel that is open; the ones after it move up one */
LOCAL ER knl_pn_del_u( INT pid, INT i );

EXPORT ER knl_pn_del( INT pid, INT i )
{
	ER	res;

	pn_lock();
	res = knl_pn_del_u(pid, i);
	pn_unlock();
	return res;
}

LOCAL ER knl_pn_del_u( INT pid, INT i )
{
	PANEL	*p = pn_of(pid);
	INT	k;

	if ( p == NULL || p->is_menu ) {
		return E_ID;
	}
	if ( i < 0 || i >= p->def.npart ) {
		return E_PAR;
	}
	if ( ls_owner == pid && ls_part >= i ) {
		pop_close(FALSE);		/* its part goes, or moves up one */
	}
	pd_names_free(p->def.part[i].names);
	wm_part_long_free(&p->def.part[i]);
	for ( k = i; k + 1 < p->def.npart; k++ ) {
		p->def.part[k] = p->def.part[k + 1];
	}
	p->def.npart--;
	if ( p->pressed == i ) p->pressed = -1; else if ( p->pressed > i ) p->pressed--;
	if ( p->focus == i ) p->focus = -1; else if ( p->focus > i ) p->focus--;
	if ( p->hot == i ) p->hot = -1; else if ( p->hot > i ) p->hot--;
	pn_find_scroller(p);
	wm_damage(p->wid, &p->def.r);

	return E_OK;
}

/*
 * The parts numbered first to first + n - 1 copied whole -- kind,
 * rectangle, flags, value, words, names and long words -- and put after
 * the panel's last part, in the order they stand (design 16.2.2). The
 * copies are numbered from one past the largest number the panel has,
 * each as far from that as its original is from first, so a row copied
 * keeps the same offsets between its parts. What a copied part names
 * among the copied ones is the copy's: a volume's number box (sub) and
 * a group of choices (group, a new one past the panel's groups), so
 * that the copy is worked on its own. map[k] is the number of the copy
 * of part first + k, 0 for a number the panel does not have; *p_at the
 * place of the first copy. The answer is how many were copied, E_NOEXS
 * none. E_NOMEM when the memory runs out on the way: the copies made by
 * then are taken off again and the panel is as it was.
 */
LOCAL INT knl_pn_clone_u( INT pid, INT first, INT n, INT *map, INT *p_at );

EXPORT INT knl_pn_clone( INT pid, INT first, INT n, INT *map, INT *p_at )
{
	INT	res;

	pn_lock();
	res = knl_pn_clone_u(pid, first, n, map, p_at);
	pn_unlock();
	return res;
}

LOCAL INT knl_pn_clone_u( INT pid, INT first, INT n, INT *map, INT *p_at )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	INT		i, k, was, cnt = 0, top = 0, gtop = 0, base;
	ER		er;

	if ( p == NULL || p->is_menu ) {
		return E_ID;
	}
	if ( n <= 0 || map == NULL || first > 0x7FFFFFFF - n ) {
		return E_PAR;
	}
	for ( k = 0; k < n; k++ ) {
		map[k] = 0;
	}
	was = p->def.npart;
	for ( i = 0; i < was; i++ ) {
		pt = &p->def.part[i];
		if ( pt->num > top ) top = pt->num;
		if ( WM_PT_KIND(pt->type) == WM_PT_CHOICE && pt->group > gtop ) gtop = pt->group;
		if ( pt->num >= first && pt->num - first < n ) cnt++;
	}
	if ( cnt == 0 ) {
		return E_NOEXS;
	}
	if ( top > 0x7FFFFFFF - n || gtop > 0x7FFFFFFF / 2 ) {
		return E_LIMIT;			/* past what a part's number holds */
	}
	base = top + 1;
	/* the table made large enough first: the parts copied from do not move while they are copied */
	er = pn_room(&p->def, was + cnt);
	if ( er < E_OK ) {
		return er;
	}
	for ( i = 0; i < was; i++ ) {
		T_WMPART	*c;

		pt = &p->def.part[i];
		if ( pt->num < first || pt->num - first >= n ) {
			continue;
		}
		c = &p->def.part[p->def.npart];
		*c = *pt;
		c->num = base + ( pt->num - first );
		c->names = pd_names_dup(pt->names, &er);
		if ( er < E_OK ) {
			knl_memset(c, 0, sizeof(T_WMPART));
			break;
		}
		if ( !wm_part_long_dup(c) ) {
			pd_names_free(c->names);
			knl_memset(c, 0, sizeof(T_WMPART));
			er = E_NOMEM;
			break;
		}
		/* a copy is a row of its own: the key of the row copied is not its key */
		(void)wm_part_set_ident(c, NULL, NULL, 0, 0, 0);
		if ( WM_PT_KIND(c->type) == VL_PARTS && c->sub >= first && c->sub - first < n ) {
			c->sub = base + ( c->sub - first );
		}
		if ( WM_PT_KIND(c->type) == WM_PT_CHOICE && c->group != 0 ) {
			c->group += gtop;
		}
		map[pt->num - first] = c->num;
		p->def.npart++;
	}
	if ( er < E_OK ) {
		while ( p->def.npart > was ) {
			pt = &p->def.part[--p->def.npart];
			pd_names_free(pt->names);
			wm_part_long_free(pt);
			knl_memset(pt, 0, sizeof(T_WMPART));
		}
		for ( k = 0; k < n; k++ ) {
			map[k] = 0;
		}
		return er;
	}
	pn_find_scroller(p);
	wm_damage(p->wid, &p->def.r);
	if ( p_at != NULL ) {
		*p_at = was;
	}
	return cnt;
}

/* A part moved within its panel: the rectangle is the panel's own coordinates */
LOCAL ER knl_pn_set_rect_u( INT pid, INT i, CONST T_DPRECT *r );

EXPORT BOOL knl_pn_name_off( INT pid, INT i, INT idx )
{
	PANEL	*p;
	BOOL	off = FALSE;

	pn_lock();
	p = pn_of(pid);
	if ( p != NULL && i >= 0 && i < p->def.npart ) {
		off = pd_name_off(&p->def.part[i], idx);
	}
	pn_unlock();
	return off;
}

EXPORT ER knl_pn_set_rect( INT pid, INT i, CONST T_DPRECT *r )
{
	ER	res;

	pn_lock();
	res = knl_pn_set_rect_u(pid, i, r);
	pn_unlock();
	return res;
}

LOCAL ER knl_pn_set_rect_u( INT pid, INT i, CONST T_DPRECT *r )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return E_ID;
	}
	if ( i < 0 || i >= p->def.npart || r == NULL || r->right <= r->left
	  || r->bottom <= r->top ) {
		return E_PAR;
	}
	p->def.part[i].r = *r;
	wm_damage(p->wid, &p->def.r);

	return E_OK;
}

/*
 * The sheet of a panel of tags moved within the panel: the program lays
 * out a panel that follows its window's size. Another kind of part has
 * no sheet (E_PAR).
 */
EXPORT ER knl_pn_set_inner( INT pid, INT i, CONST T_DPRECT *r )
{
	PANEL	*p;
	ER	res = E_OK;

	pn_lock();
	p = pn_of(pid);
	if ( p == NULL ) {
		res = E_ID;
	} else if ( i < 0 || i >= p->def.npart || r == NULL || r->right <= r->left || r->bottom <= r->top
		 || WM_PT_KIND(p->def.part[i].type) != TG_PARTS ) {
		res = E_PAR;
	} else {
		p->def.part[i].inner = *r;
		wm_damage(p->wid, &p->def.r);
	}
	pn_unlock();
	return res;
}

/* A panel made w by h where it stands: its ground is drawn over that much of the window */
EXPORT ER knl_pn_set_size( INT pid, INT w, INT h )
{
	PANEL	*p;
	ER	res = E_OK;

	if ( w <= 0 || h <= 0 ) {
		return E_PAR;
	}
	pn_lock();
	p = pn_of(pid);
	if ( p == NULL || p->is_menu ) {
		res = E_ID;
	} else {
		p->def.r.right = p->def.r.left + w;
		p->def.r.bottom = p->def.r.top + h;
		wm_damage(p->wid, &p->def.r);
	}
	pn_unlock();
	return res;
}

/* One of a panel's parts, copied out: nothing outside holds a pointer in */
LOCAL ER knl_pn_part_u( INT pid, INT i, T_WMPART *out );

EXPORT ER knl_pn_part( INT pid, INT i, T_WMPART *out )
{
	ER	res;

	pn_lock();
	res = knl_pn_part_u(pid, i, out);
	pn_unlock();
	return res;
}

LOCAL ER knl_pn_part_u( INT pid, INT i, T_WMPART *out )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return E_ID;
	}
	if ( i < 0 || i >= p->def.npart || out == NULL ) {
		return E_PAR;
	}
	*out = p->def.part[i];
	out->names = NULL;		/* the names stay the panel's: knl_pn_names copies them */
	out->lng = NULL;		/* and the long words: the fields hold their heads, knl_pn_state the whole */
	out->sb_n = 0;			/* nor the fields, which are kept with them: knl_pn_state gives their values */
	if ( p->def.part[i].lng != NULL && p->def.part[i].lng->text != NULL ) {
		INT	k;
		CONST UB *t = p->def.part[i].lng->text;

		for ( k = 0; k < WM_LABEL_MAX - 1 && t[k] != 0; k++ ) ;
		while ( k > 0 && t[k] != 0 && ( t[k] & 0xC0 ) == 0x80 ) k--;
		knl_memcpy(out->text, t, (SZ)k);
		out->text[k] = 0;
	}

	return E_OK;
}

/* ---------------------------------------------------------------- opening */

LOCAL INT wm_panel_open_u( INT wid, CONST T_WMPANEL *def );

EXPORT INT wm_panel_open( INT wid, CONST T_WMPANEL *def )
{
	INT	res;

	pn_lock();
	res = wm_panel_open_u(wid, def);
	pn_unlock();
	return res;
}

LOCAL INT wm_panel_open_u( INT wid, CONST T_WMPANEL *def )
{
	PANEL	*p;
	INT	i;

	if ( def == NULL || wid <= 0 ) {
		return E_PAR;
	}
	if ( def->npart < 0 || ( def->npart > 0 && ( def->part == NULL || def->npart > def->room ) ) ) {
		return E_PAR;
	}
	if ( def->lost ) {
		return E_NOMEM;			/* a part of it could not be kept */
	}
	if ( def->r.right <= def->r.left || def->r.bottom <= def->r.top ) {
		return E_PAR;
	}
	i = pn_slot();
	if ( i < 0 ) {
		return i;
	}
	p = pn_tab[i];
	p->def = *def;				/* the copy: see the head of this file */
	p->def.npart = 0;
	p->def.room = 0;
	p->def.part = NULL;
	{
		/* its parts, in a table as large as it has them, and their names and long words, the panel's own */
		INT	k;
		ER	er = pn_room(&p->def, def->npart);

		if ( er < E_OK ) {
			return er;
		}
		if ( def->npart > 0 ) {
			knl_memcpy(p->def.part, def->part, sizeof(T_WMPART) * (SZ)def->npart);
		}
		p->def.npart = def->npart;
		for ( k = 0; k < p->def.npart; k++ ) {
			p->def.part[k].names = ( er >= E_OK ) ? pd_names_dup(def->part[k].names, &er) : NULL;
			if ( er >= E_OK && !wm_part_long_dup(&p->def.part[k]) ) {
				er = E_NOMEM;
			} else if ( er < E_OK ) {
				p->def.part[k].lng = NULL;
			}
		}
		if ( er < E_OK ) {
			pn_def_drop(&p->def);
			return er;
		}
	}
	p->wid = wid;
	p->is_menu = FALSE;
	p->pressed = -1;
	p->focus   = -1;
	p->hot     = -1;
	p->pend    = -1;
	p->kept    = FALSE;
	/*
	 * The first box that can be typed in has the letters from the
	 * start. A panel that asks for a name and then wants a press on
	 * the box before it will take one is a panel that loses the first
	 * thing typed into it. One its program places beside its own
	 * drawing (knl_pn_set_beside) gives the letters up again.
	 */
	{
		INT	k;

		p->beside = FALSE;
		for ( k = 0; k < p->def.npart; k++ ) {
			T_WMPART	*pt = &p->def.part[k];

			if ( pn_takes_keys(p, pt) ) {
				p->focus = k;
				/* a box with all its letters chosen, what is typed first taking their place */
				if ( WM_PT_KIND(pt->type) == TB_PARTS ) {
					pt->caret = tlen(tx(pt));
					pt->sb_at = 0;
				}
				break;
			}
		}
	}
	p->answer = WM_ANS_NONE;
	p->cmd = 0;
	p->child  = 0;
	p->parent = 0;
	p->at_row = -1;
	p->under  = NULL;
	p->popup  = 0;
	p->owner_wid = 0;
	p->under_w = 0;
	p->under_h = 0;
	p->under_dev = FALSE;
	p->held_at = 0;
	p->held_half = 0;
	p->held_in = FALSE;
	p->held_knob = FALSE;
	p->full_h = p->def.r.bottom - p->def.r.top;
	p->cut = 0;
	p->sy = 0;
	p->sy_sheet = 0;
	p->scr = -1;
	p->vvalid = FALSE;
	pn_find_scroller(p);
	pn_fit(p);
	p->used = TRUE;
	/* an object with its parts, each of them one: a panel whose parts could not all be is not opened */
	{
		ER	er = knl_wmobj_panel(i + 1);

		if ( er < E_OK ) {
			p->used = FALSE;
			pn_def_drop(&p->def);
			return er;
		}
	}

	/* what it is about to cover */
	{
		INT	w = p->def.r.right - p->def.r.left;
		INT	h = p->def.r.bottom - p->def.r.top;
		INT	gid = wm_gid(wid);

		if ( gid >= 0 && w > 0 && h > 0 && dp_scale(gid) > 100 ) {
			/* at a scale, the window's own pixels it covers, put back as they were */
			UW	*px = NULL;
			INT	pw, ph;

			if ( dp_get_dev(gid, &p->def.r, &px, &pw, &ph) >= E_OK
			  && (SZ)pw * ph * sizeof(UW) <= PN_UNDER_MAX * 4 ) {
				p->under = px;
				p->under_w = pw;
				p->under_h = ph;
				p->under_dev = TRUE;
			} else if ( px != NULL ) {
				Kfree(px);
			}
		} else if ( gid >= 0 && w > 0 && h > 0
		  && (SZ)w * h * sizeof(UW) <= PN_UNDER_MAX ) {
			p->under = (UW *)Kmalloc((SZ)w * h * sizeof(UW));
			if ( p->under != NULL ) {
				p->under_w = w;
				p->under_h = h;
				dp_get_argb(gid, p->def.r.left, p->def.r.top,
					    p->under, w, w, h);
			}
		}
	}
	wm_damage(wid, &p->def.r);

	return i + 1;
}

EXPORT void knl_pn_set_beside( INT pid )
{
	PANEL	*p = pn_of(pid);

	if ( p != NULL && !p->is_menu ) {
		p->beside = TRUE;
		p->focus = -1;		/* what is typed is the content's until a box is pressed */
	}
}

EXPORT INT wm_panel_open_box( INT wid, INT num, ID owner )
{
	T_WMPANEL	*def;
	UB		*b;
	INT		n, size, pid;

	size = db_size(DB_PANEL, num, owner);
	if ( size < 0 ) {
		return size;
	}
	if ( (SZ)size < (SZ)sizeof(T_WMPANEL) ) {
		return E_PAR;
	}
	b = (UB *)Kmalloc((SZ)size);
	if ( b == NULL ) {
		return E_NOMEM;
	}
	n = db_get(DB_PANEL, num, owner, b, size);
	def = (T_WMPANEL *)b;
	if ( n < 0 || n != size || def->npart < 0
	  || (SZ)def->npart > ( (SZ)size - (SZ)sizeof(T_WMPANEL) ) / (SZ)sizeof(T_WMPART)
	  || (SZ)size != (SZ)WM_PANEL_BYTES(def->npart) ) {
		Kfree(b);
		return ( n < 0 ) ? n : E_PAR;
	}
	/* the parts follow the definition in the bytes the box keeps */
	def->room = def->npart;
	def->part = ( def->npart > 0 ) ? (T_WMPART *)( b + sizeof(T_WMPANEL) ) : NULL;
	/* the box keeps bytes: whatever names the definition pointed at are not its own */
	for ( n = 0; n < def->npart; n++ ) {
		T_WMPART	*pt = &def->part[n];
		UINT		k = WM_PT_KIND(pt->type);

		pt->names = NULL;
		pt->lng = NULL;		/* nor the long words: the fields hold their heads */
		pt->sb_n = 0;		/* nor the fields, kept with them: a box of fields counts them again from its label */
		if ( k == WS_PARTS || k == SS_PARTS || k == WM_PT_POPUP || k == TG_PARTS ) {
			pt->count = 0;
		}
	}
	pid = wm_panel_open(wid, def);
	Kfree(def);

	return pid;
}

/*
 * Where a panel sits, in the work area of its window. A menu is not
 * opened where it was asked for -- it is moved so that the item in
 * hand comes up under the pointer and so that none of it falls outside
 * -- so whoever wants to reach a row of it has to ask.
 */
EXPORT ER wm_panel_rect( INT pid, T_DPRECT *out )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return E_ID;
	}
	if ( out == NULL ) {
		return E_PAR;
	}
	*out = p->def.r;

	return E_OK;
}

/* How tall one row of a menu is, which is what a caller steps by */
EXPORT INT wm_menu_row_h( void )
{
	MNMET	m;

	mn_metrics(&m);

	return m.row;
}

/* The window a panel is drawn in: for a menu, its list's own */
EXPORT INT wm_panel_wid( INT pid )
{
	PANEL	*p = pn_of(pid);

	return ( p != NULL ) ? p->wid : E_ID;
}

/*
 * The window of the panel in its own window (wm_panel_open_centre) that
 * stands nearest the viewer, menus left out; 0 when none is open.
 */
EXPORT INT wm_panel_front( void )
{
	T_WMWIN	w;
	INT	i, best = 0, bz = 0;

	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( !p->used || p->is_menu || p->popup <= 0
		  || wm_ref(p->popup, &w) < E_OK || !w.visible ) {
			continue;
		}
		if ( best == 0 || w.z < bz ) {
			best = p->popup;
			bz = w.z;
		}
	}
	return best;
}

LOCAL ER wm_panel_close_u( INT pid );
LOCAL void pn_commit( void );
LOCAL void pn_cands_off( void );
LOCAL void pn_cands( void );

EXPORT ER wm_panel_close( INT pid )
{
	ER	res;

	pn_lock();
	res = wm_panel_close_u(pid);
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_close_u( INT pid )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return E_ID;
	}
	/*
	 * A conversion under way in one of its boxes is ended with it: the
	 * converter's session is the panels' one, and what is left in it
	 * would come up in the next box typed into
	 */
	if ( pn_conv_pid == pid ) {
		pn_commit();
	}
	if ( pn_cpop_pid == pid ) {
		pn_cands_off();
	}
	/* a pop-up's list goes with the panel it was opened from */
	if ( pid == ls_pid ) {
		ls_pid = 0;
		ls_owner = 0;
		ls_part = -1;
	} else if ( pid == ls_owner ) {
		pop_close(FALSE);
	}
	knl_wmobj_panel_close(pid);
	/*
	 * A menu that opened another takes it with it. The child is closed
	 * first, so that what was under the chain comes back from the far
	 * end inwards and no part of it is left drawn over.
	 */
	if ( p->child > 0 ) {
		INT	c = p->child;

		p->child = 0;
		wm_panel_close(c);
	}
	/* a list goes with its own window: nothing under it to lay back */
	if ( p->popup > 0 ) {
		if ( !p->is_menu && p->owner_wid > 0 ) {
			(void)wm_lit(p->owner_wid, FALSE);	/* the band of the window with the input again */
		}
		if ( p->under != NULL ) {
			Kfree(p->under);
			p->under = NULL;
		}
		wm_close(p->popup);
		p->popup = 0;
		pn_def_drop(&p->def);
		p->used = FALSE;
		return E_OK;
	}
	/* what was under it, laid back */
	if ( p->under != NULL ) {
		INT	gid = wm_gid(p->wid);

		if ( gid >= 0 && p->under_dev ) {
			(void)dp_put_dev(gid, &p->def.r, p->under, p->under_w, p->under_h);
		} else if ( gid >= 0 ) {
			dp_put_argb(gid, p->def.r.left, p->def.r.top,
				    p->under, p->under_w, p->under_w,
				    p->under_h, PN_NO_CLEAR);
		}
		Kfree(p->under);
		p->under = NULL;
	}
	wm_damage(p->wid, &p->def.r);
	pn_def_drop(&p->def);
	p->used = FALSE;

	return E_OK;
}

/*
 * The panels and menus standing in windows that are going, or whose
 * lists are those windows, closed with them: the desktop's tasks were
 * stopped and its windows go (knl_wm_tsk_end).
 */
EXPORT void knl_pn_wins_gone( CONST INT *wids, INT n )
{
	INT	i, k;

	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( !p->used ) {
			continue;
		}
		for ( k = 0; k < n; k++ ) {
			if ( p->wid == wids[k] || p->popup == wids[k] || p->owner_wid == wids[k] ) {
				(void)wm_panel_close(i + 1);
				break;
			}
		}
	}
	if ( pn_conv_pid > 0 && pn_of(pn_conv_pid) == NULL ) {
		/* the box being converted into went with them */
		if ( pn_conv != NULL ) {
			pn_conv->ncl = 0;
			pn_conv->list = FALSE;
		}
		pn_conv_pid = 0;
	}
	if ( pn_cpop_pid > 0 && pn_of(pn_cpop_pid) == NULL ) {
		pn_cands_off();
	}
}

/* ---------------------------------------------------------------- drawing */

/* The room a list keeps on its right for its own bar */
#define LIST_BAR_W	20

/* How tall one row of a list is, and how many fit in it */
LOCAL INT list_rowh( void )
{
	ID	fid = pn_font();
	T_FNMET	met;

	if ( fid > 0 && fn_metrics(fid, &met) >= E_OK ) {
		return met.ascent + met.descent + 2;
	}

	return 18;
}

LOCAL INT list_rows( CONST T_DPRECT *r )
{
	INT	rowh = list_rowh();
	INT	n = ( (r->bottom - r->top) - 4 ) / rowh;

	return ( n > 0 ) ? n : 1;
}

/* Half the letters' height, and never less than eight: how far in a
 * name starts, and the room the lamp has before it. */
LOCAL INT part_margin( void )
{
	ID	fid = pn_font();
	T_FNMET	met;

	if ( fid > 0 && fn_metrics(fid, &met) >= E_OK ) {
		INT	h = met.ascent + met.descent;

		return ( h / 2 > 8 ) ? h / 2 : 8;
	}

	return 8;
}

/*
 * A half-tone of white over what is there, leaving every other dot as
 * it was: the veil over a part that cannot be worked.
 */
LOCAL CONST UW	veil_tile[32 * 4] = { 0 };
LOCAL UW	veil_white[32 * 4];
LOCAL CONST UW	veil_mask[4] = {
	0xAAAAAAAAU, 0x55555555U, 0xAAAAAAAAU, 0x55555555U
};

LOCAL void veil_pat( T_DPPAT *pat )
{
	INT	i;

	for ( i = 0; i < 32 * 4; i++ ) {
		veil_white[i] = 0x00FFFFFFU;
	}
	knl_memset(pat, 0, sizeof(*pat));
	pat->kind = DP_PAT_TILE;
	pat->tile = veil_white;
	pat->hs = 32;
	pat->vs = 4;
	pat->mask = veil_mask;
	(void)veil_tile;
}

/* The height the names of parts are drawn at, and the room before them */
#define SW_FONT		16

/*
 * The panel itself: a black line all round, inside it a raised box --
 * light along the top and the left, dark along the foot and the right
 * -- in the panel's ground, and eight pixels in from the outline a
 * frame eight wide: the panel frame for an ordinary panel, the
 * warning's stripes for one that warns, and red, struck through from
 * corner to corner, for one that cannot be carried on from.
 */
LOCAL void panel_body( PANEL *p, INT gid )
{
	T_DPRECT	q = p->def.r, in;
	T_DPPAT		pat;
	INT		l = q.left, t = q.top, r = q.right, b = q.bottom;
	UINT		fno;

	if ( p->def.kind == WM_PNL_SHEET ) {
		dp_fill_rect(gid, &q, 0x00FFFFFFU);
		dp_frame_rect(gid, &q, wm_look(WM_LOOK_FRAME), 1);
		return;
	}
	if ( p->def.kind == WM_PNL_BARE ) {
		wm_look_pat(LK_PNLGROUND, &pat);
		dp_fill_rect_pat(gid, &q, &pat);
		return;
	}
	dp_fill_rect(gid, &q, wm_look(WM_LOOK_FRAME));
	in.left = l + 1;  in.top = t + 1;  in.right = r - 1;  in.bottom = b - 1;
	wm_look_pat(LK_PNLGROUND, &pat);
	dp_fill_rect_pat(gid, &in, &pat);
	dp_line(gid, l + 1, t + 1, r - 2, t + 1, wm_look(WM_LOOK_LIGHT));
	dp_line(gid, l + 1, t + 1, l + 1, b - 2, wm_look(WM_LOOK_LIGHT));
	dp_line(gid, l + 2, b - 2, r - 2, b - 2, wm_look(WM_LOOK_SHADOW));
	dp_line(gid, r - 2, t + 2, r - 2, b - 2, wm_look(WM_LOOK_SHADOW));

	fno = ( p->def.kind == WM_PNL_WARN ) ? LK_WRNFRAME
	    : ( p->def.kind == WM_PNL_FATAL ) ? LK_FATFRAME : LK_PNLFRAME;
	wm_look_pat(fno, &pat);
	in.left = l + PN_INSET;  in.top = t + PN_INSET;
	in.right = r - PN_INSET;  in.bottom = b - PN_INSET;
	dp_frame_rect_pat(gid, &in, &pat, PN_FRAME_W);
	if ( p->def.kind == WM_PNL_FATAL ) {
		dp_line_wide(gid, in.left, in.top, in.right - PN_FRAME_W,
			     in.bottom - PN_FRAME_W, PN_FRAME_W, 0, &pat);
	}
}

/* The rectangle round every choice of a group: the one selector they make */
LOCAL void group_rect( CONST PANEL *p, INT group, T_DPRECT *out )
{
	INT		i;
	BOOL		any = FALSE;
	T_DPRECT	r;

	for ( i = 0; i < p->def.npart; i++ ) {
		CONST T_WMPART	*pt = &p->def.part[i];

		if ( WM_PT_KIND(pt->type) != WM_PT_CHOICE || pt->count != 0 || pt->group != group ) {
			continue;
		}
		part_rect(p, pt, &r);
		if ( !any ) {
			*out = r;
			any = TRUE;
		} else {
			if ( r.left < out->left )     out->left = r.left;
			if ( r.top < out->top )       out->top = r.top;
			if ( r.right > out->right )   out->right = r.right;
			if ( r.bottom > out->bottom ) out->bottom = r.bottom;
		}
	}
}

/* Whether a part is the first choice of its group, where the box is drawn */
LOCAL BOOL group_first( CONST PANEL *p, INT i )
{
	INT	k;

	for ( k = 0; k < i; k++ ) {
		if ( WM_PT_KIND(p->def.part[k].type) == WM_PT_CHOICE && p->def.part[k].count == 0
		  && p->def.part[k].group == p->def.part[i].group ) {
			return FALSE;
		}
	}

	return TRUE;
}

/*
 * One part of a panel drawn, when it is shown. The kinds a program
 * works are drawn as BTRON's are (pdraw.c), with what the panel knows
 * of the part now: whether it has the keys, what is held of it, the
 * caret's blink and a conversion under way in it. A part that was given
 * looks of its own is drawn in them.
 */
/*
 * The icons icon parts show, decoded once and kept: an object's icon is
 * read when a part is given the object (knl_pn_set_state, in the task
 * of the program that sets it), never while the panel is being drawn.
 * Drawn in the middle of the part's rectangle, made smaller to fit
 * when it is larger, the icon's clear pixels leaving the panel as it is.
 */
#define ICON_KEEP	24

typedef struct {
	UB	*id;			/* the UUID as it was given, or a picture's href, whole (NULL: empty) */
	UW	*px;			/* NULL: the object has no icon */
	INT	w, h;
	UW	used_at;		/* for letting the oldest go */
} ICONKEEP;

LOCAL ICONKEEP	icon_keep[ICON_KEEP];
LOCAL UW	icon_tick = 0;

LOCAL BOOL icon_same( CONST UB *a, CONST UB *b )
{
	INT	i;

	for ( i = 0; a[i] == b[i] && a[i] != 0; i++ ) {
		;
	}
	return ( a[i] == b[i] );
}

LOCAL ICONKEEP *icon_find( CONST UB *id )
{
	INT	i;

	for ( i = 0; i < ICON_KEEP; i++ ) {
		if ( icon_keep[i].id != NULL && icon_same(icon_keep[i].id, id) ) {
			icon_keep[i].used_at = ++icon_tick;
			return &icon_keep[i];
		}
	}
	return NULL;
}

/* The icon of object id read and kept, unless it is kept already */
LOCAL void icon_load( CONST UB *id )
{
	TS_UUID		u;
	ICONKEEP	*k;
	UB		*ico;
	SZ		size = 0;
	INT		i, w = 0, h = 0;
	UW		*px = NULL;

	if ( id[0] == 0 || icon_find(id) != NULL || ts_str_to_uuid((CONST char *)id, &u) < E_OK ) {
		return;
	}
	ico = om_obj_icon(&u, &size);
	if ( ico != NULL ) {
		if ( img_ico_decode(ico, size, &px, &w, &h) < E_OK ) {
			px = NULL;
		}
		Kfree(ico);
	}
	k = &icon_keep[0];
	for ( i = 1; i < ICON_KEEP; i++ ) {
		if ( icon_keep[i].used_at < k->used_at ) {
			k = &icon_keep[i];
		}
	}
	if ( k->px != NULL ) {
		Kfree(k->px);
	}
	if ( k->id != NULL ) {
		Kfree(k->id);
	}
	knl_memset(k, 0, sizeof(*k));
	for ( i = 0; id[i] != 0; i++ ) ;
	k->id = bytes_dup(id, (SZ)i, (SZ)i + 1);	/* none kept when there is not the memory */
	if ( k->id == NULL ) {
		if ( px != NULL ) Kfree(px);
		return;
	}
	k->px = px;
	k->w = w;
	k->h = h;
	k->used_at = ++icon_tick;
}

/* A slot for something to keep: the one least lately used, emptied */
LOCAL ICONKEEP *icon_slot( void )
{
	ICONKEEP	*k = &icon_keep[0];
	INT		i;

	for ( i = 1; i < ICON_KEEP; i++ ) {
		if ( icon_keep[i].used_at < k->used_at ) {
			k = &icon_keep[i];
		}
	}
	if ( k->px != NULL ) {
		Kfree(k->px);
	}
	if ( k->id != NULL ) {
		Kfree(k->id);
	}
	knl_memset(k, 0, sizeof(*k));
	return k;
}

EXPORT void knl_pn_pict_load( CONST UB *href )
{
	TS_UUID		u;
	CONST UB	*name;
	ICONKEEP	*k;
	UB		*png;
	SZ		size = 0;
	UW		*px = NULL;
	INT		i, w = 0, h = 0;

	if ( href == NULL || href[0] == 0 || icon_find(href) != NULL || !om_obj_href(href, &u, &name) ) {
		return;
	}
	png = om_obj_res(&u, name, &size);
	if ( png != NULL ) {
		if ( img_png_decode(png, size, &px, &w, &h) < E_OK ) {
			px = NULL;
		}
		Kfree(png);
	}
	k = icon_slot();
	for ( i = 0; href[i] != 0; i++ ) ;
	k->id = bytes_dup(href, (SZ)i, (SZ)i + 1);	/* the href whole: one cut short would be another picture's */
	if ( k->id == NULL ) {
		if ( px != NULL ) Kfree(px);
		return;
	}
	k->px = px;
	k->w = w;
	k->h = h;
	k->used_at = ++icon_tick;
}

LOCAL void icon_draw( INT gid, CONST T_DPRECT *r, CONST UB *id )
{
	ICONKEEP	*k = icon_find(id);
	INT		rw = r->right - r->left, rh = r->bottom - r->top, s, w, h, x, y;
	UW		*sm;

	if ( k == NULL || k->px == NULL || rw <= 0 || rh <= 0 ) {
		return;
	}
	s = k->w;
	if ( k->h > s ) s = k->h;
	w = k->w;
	h = k->h;
	if ( s > rw || s > rh ) {
		INT	d = ( rw < rh ) ? rw : rh;

		w = k->w * d / s;
		h = k->h * d / s;
	}
	if ( w <= 0 || h <= 0 ) {
		return;
	}
	if ( dp_scale(gid) > 100 ) {
		T_DPRECT	b;

		/* at a scale the picture is taken again at the box's own pixels, from all of its detail */
		b.left = r->left + ( rw - w ) / 2;
		b.top = r->top + ( rh - h ) / 2;
		b.right = b.left + w;
		b.bottom = b.top + h;
		(void)dp_put_image(gid, &b, k->px, k->w, k->h, k->w, IMG_CLEAR);
		return;
	}
	if ( w == k->w && h == k->h ) {
		(void)dp_put_argb(gid, r->left + ( rw - w ) / 2, r->top + ( rh - h ) / 2, k->px, k->w, w, h, IMG_CLEAR);
		return;
	}
	sm = (UW *)Kmalloc((SZ)w * h * sizeof(UW));
	if ( sm == NULL ) {
		return;
	}
	for ( y = 0; y < h; y++ ) {
		for ( x = 0; x < w; x++ ) {
			sm[y * w + x] = k->px[( y * k->h / h ) * k->w + x * k->w / w];
		}
	}
	(void)dp_put_argb(gid, r->left + ( rw - w ) / 2, r->top + ( rh - h ) / 2, sm, w, w, h, IMG_CLEAR);
	Kfree(sm);
}

LOCAL void draw_part_body( PANEL *p, INT pid, INT gid, INT i, INT rad, INT margin );

/*
 * A part of a scrolling sheet is drawn only inside what shows of the
 * sheet, and not at all when none of it is there.
 */
LOCAL void draw_part_at( PANEL *p, INT pid, INT gid, INT i, INT rad, INT margin )
{
	T_WMPART	*pt = &p->def.part[i];
	T_DPRECT	r, v, c;
	T_DPENV		env;

	if ( !part_scrolls(p, pt) ) {
		draw_part_body(p, pid, gid, i, rad, margin);
		return;
	}
	if ( p->vvalid ) {
		v = p->vcache;
	} else if ( !pn_view(p, &v, NULL) ) {
		draw_part_body(p, pid, gid, i, rad, margin);
		return;
	}
	part_rect(p, pt, &r);
	if ( r.bottom <= v.top || r.top >= v.bottom || dp_ref(gid, &env) < E_OK ) {
		return;
	}
	c = env.visible;
	if ( c.left < v.left )     c.left = v.left;
	if ( c.top < v.top )       c.top = v.top;
	if ( c.right > v.right )   c.right = v.right;
	if ( c.bottom > v.bottom ) c.bottom = v.bottom;
	if ( c.right <= c.left || c.bottom <= c.top ) {
		return;
	}
	dp_set_visible(gid, &c);
	draw_part_body(p, pid, gid, i, rad, margin);
	dp_set_visible(gid, &env.visible);
}


/* ---------------------------------------------------------------- choosing a colour */

#define CHOOSER_ROW	512		/* pixels of a row laid at once */

LOCAL UW chooser_rgb( INT h, INT s, INT v )
{
	INT	f = h % 60;
	INT	p = v * ( 255 - s ) / 255;
	INT	q = v * ( 255 - s * f / 60 ) / 255;
	INT	t = v * ( 255 - s * ( 60 - f ) / 60 ) / 255;
	INT	r, g, b;

	switch ( h / 60 ) {
	case 0:		r = v; g = t; b = p;	break;
	case 1:		r = q; g = v; b = p;	break;
	case 2:		r = p; g = v; b = t;	break;
	case 3:		r = p; g = q; b = v;	break;
	case 4:		r = t; g = p; b = v;	break;
	default:	r = v; g = p; b = q;	break;
	}

	return ( (UW)r << 16 ) | ( (UW)g << 8 ) | (UW)b;
}

#define HUE_MARK	16		/* across the hue bar's mark, and how high its rectangle should be */
#define HUE_BAR_H	10

LOCAL void chooser_oval( INT gid, INT x, INT y, INT d, UW colour, INT frame )
{
	T_DPRECT	m;
	T_DPPAT		pat;

	m.left = x - d / 2;  m.top = y - d / 2;
	m.right = m.left + d;  m.bottom = m.top + d;
	dp_pat_colour(&pat, colour);
	if ( frame > 0 ) {
		dp_frame_oval(gid, &m, frame, &pat);
	} else {
		dp_fill_oval(gid, &m, &pat);
	}
}

LOCAL void svmap_draw( INT gid, CONST T_DPRECT *r, INT value )
{
	UW	row[CHOOSER_ROW];
	INT	w = r->right - r->left, h = r->bottom - r->top, x, y, hue = WM_SVMAP_H(value);
	INT	s = WM_SVMAP_S(value), v = WM_SVMAP_V(value);
	UW	c;

	if ( w <= 1 || h <= 1 || w > CHOOSER_ROW || hue >= 360 ) {
		return;
	}
	for ( y = 0; y < h; y++ ) {
		INT	vy = 255 - y * 255 / ( h - 1 );

		for ( x = 0; x < w; x++ ) {
			row[x] = chooser_rgb(hue, x * 255 / ( w - 1 ), vy);
		}
		dp_put_argb(gid, r->left, r->top + y, row, w, w, 1, 0xFFFFFFFFU);
	}
	/* the ring dark on what is light and light on what is dark */
	c = chooser_rgb(hue, s, v);
	x = (INT)( ( c >> 16 ) & 0xFF ) * 3 + (INT)( ( c >> 8 ) & 0xFF ) * 6 + (INT)( c & 0xFF );
	chooser_oval(gid, r->left + s * ( w - 1 ) / 255, r->top + ( 255 - v ) * ( h - 1 ) / 255,
		     14, ( x > 1280 ) ? 0x00000000U : 0x00FFFFFFU, 2);
}

/* The bar lies this far in from its rectangle's ends, so that the mark stays inside at either */
LOCAL void huebar_draw( INT gid, CONST T_DPRECT *r, INT value )
{
	UW	row[CHOOSER_ROW];
	INT	w = r->right - r->left - HUE_MARK, h = HUE_BAR_H, x, y, k;
	INT	l = r->left + HUE_MARK / 2, t = r->top + ( r->bottom - r->top - h ) / 2;

	dp_fill_rect(gid, r, 0x00FFFFFFU);
	if ( w <= 1 || w > CHOOSER_ROW ) {
		return;
	}
	for ( x = 0; x < w; x++ ) {
		row[x] = chooser_rgb(359 - x * 359 / ( w - 1 ), 255, 255);
	}
	for ( y = 0; y < h; y++ ) {
		/* the ends round: what a row leaves out at each end */
		INT	dy = 2 * y + 1 - h, in = 0;

		for ( k = 0; k < h / 2; k++ ) {
			INT	dx = h - 2 * k - 1;

			if ( dx * dx + dy * dy <= h * h ) {
				break;
			}
			in = k + 1;
		}
		dp_put_argb(gid, l + in, t + y, row + in, w, w - 2 * in, 1, 0xFFFFFFFFU);
	}
	x = l + ( 359 - value ) * ( w - 1 ) / 359;
	y = t + h / 2;
	chooser_oval(gid, x, y, HUE_MARK, 0x00FFFFFFU, 0);
	chooser_oval(gid, x, y, HUE_MARK - 4, chooser_rgb(value, 255, 255), 0);
	chooser_oval(gid, x, y, HUE_MARK, 0x00808080U, 1);
}

LOCAL void coldot_draw( INT gid, CONST T_DPRECT *r, UW colour )
{
	T_DPPAT	pat;

	dp_pat_colour(&pat, colour);
	dp_fill_oval(gid, r, &pat);
	dp_pat_colour(&pat, 0x00A0A0A0U);
	dp_frame_oval(gid, r, 1, &pat);
}

/* A dropper leaning to the right: its stem, the collar across it, and the bulb */
LOCAL void dropper_draw( INT gid, CONST T_DPRECT *r )
{
	T_DPPAT	pat;
	INT	x = r->left + ( r->right - r->left - 18 ) / 2, y = r->top + ( r->bottom - r->top - 18 ) / 2;

	dp_pat_colour(&pat, 0x00000000U);
	dp_line_wide(gid, x + 1, y + 16, x + 9, y + 8, 2, 0, &pat);
	dp_line_wide(gid, x + 7, y + 4, x + 13, y + 10, 2, 0, &pat);
	dp_line_wide(gid, x + 10, y + 7, x + 15, y + 2, 5, 0, &pat);
}

/* Where the pointer stands, held to the part's ends, taken into its value */
LOCAL void chooser_at( T_WMPART *pt, CONST T_DPRECT *r, INT px, INT py )
{
	INT	w = r->right - r->left - 1, h = r->bottom - r->top - 1;
	INT	x = px - r->left, y = py - r->top;

	if ( WM_PT_KIND(pt->type) == WM_PT_HUEBAR ) {
		w -= HUE_MARK;
		x -= HUE_MARK / 2;
		if ( w <= 0 ) {
			return;
		}
		if ( x < 0 ) x = 0;
		if ( x > w ) x = w;
		pt->value = 359 - x * 359 / w;
		return;
	}
	if ( w <= 0 || h <= 0 ) {
		return;
	}
	if ( x < 0 ) x = 0;
	if ( x > w ) x = w;
	if ( y < 0 ) y = 0;
	if ( y > h ) y = h;
	pt->value = WM_SVMAP_VALUE(WM_SVMAP_H(pt->value), x * 255 / w, 255 - y * 255 / h);
}

LOCAL void draw_part_body( PANEL *p, INT pid, INT gid, INT i, INT rad, INT margin )
{
	T_WMPART	*pt = &p->def.part[i];
	T_DPRECT	r;
	UINT		kind = WM_PT_KIND(pt->type);
	UW		face;

	if ( !pn_shown(p, pt) ) {
		return;
	}
	part_rect(p, pt, &r);
	face = wm_look(PART_GREY(pt) ? WM_LOOK_PART_OFF : WM_LOOK_PART_FACE);
	if ( pid > 0 && knl_wmobj_part_look(pid, i, gid, &r,
					    p->pressed == i || ( kind != MS_PARTS && pt->value != 0 ) ) ) {
		return;
	}
	switch ( kind ) {
	case WM_PT_ICON:
		icon_draw(gid, &r, WM_PT_LABEL_S(pt));
		break;

	case WM_PT_SVMAP:
		svmap_draw(gid, &r, pt->value);
		break;

	case WM_PT_HUEBAR:
		huebar_draw(gid, &r, pt->value);
		break;

	case WM_PT_COLDOT:
		coldot_draw(gid, &r, pt->colour);
		break;

	case WM_PT_DROPPER:
		dropper_draw(gid, &r);
		break;

	case WM_PT_SWATCH:
		dp_fill_rect(gid, &r, pt->colour);
		dp_frame_rect(gid, &r, wm_look(WM_LOOK_FRAME), 1);
		if ( pt->value != 0 ) {
			T_DPRECT	e = r;

			e.left += 2;  e.top += 2;
			e.right -= 2; e.bottom -= 2;
			if ( e.right > e.left && e.bottom > e.top ) {
				dp_frame_rect(gid, &e,
					      wm_look(WM_LOOK_PART_EMPH), 2);
			}
		}
		break;

	default: {
		T_PDCTX	c;

		knl_memset(&c, 0, sizeof(c));
		c.gid = gid;
		c.focus = (BOOL)( p->focus == i );
		c.held = ( p->pressed == i && p->held_in ) ? ( ( p->held_half != 0 ) ? p->held_half : 1 ) : 0;
		c.held_at = ( p->pressed == i && p->held_in ) ? p->held_at : 0;
		c.caret = pn_lit;
		if ( kind == WM_PT_CHOICE && pt->count == 0 ) {
			c.first = group_first(p, i);
			group_rect(p, pt->group, &c.group);
		}
		if ( kind == WM_PT_POPUP ) {
			c.held = ( ls_pid > 0 && ls_owner == pid && ls_part == i ) ? 1 : 0;
		}
		if ( pn_conv != NULL && pn_conv_pid == pid && pn_conv_i == i ) {
			c.conv = pn_conv;
		}
		pd_part(pt, &r, &c);
		if ( kind == MS_PARTS && WM_PT_TEXT_S(pt)[0] != 0 ) {
			/* a button with a picture: in the middle, inside its edge */
			T_DPRECT	in = r;

			in.left += 3;  in.top += 3;
			in.right -= 3; in.bottom -= 3;
			icon_draw(gid, &in, WM_PT_TEXT_S(pt));
		}
		return;
	}
	}
	/* a part that cannot be worked is veiled in a half-tone of white */
	if ( PART_GREY(pt) ) {
		T_DPPAT	v;

		veil_pat(&v);
		dp_fill_round(gid, &r, rad, rad, &v);
	}
	(void)face;
	(void)margin;
}

LOCAL ER panel_draw( INT pid );

#if USE_UITEST
/* The panels drawn whole, and one being drawn now: read by the UI tests' pnstat (dtuitest.c) */
EXPORT volatile UW	knl_pn_draws = 0;
EXPORT volatile UW	knl_pn_drawing = 0;
#endif

EXPORT ER wm_panel_draw( INT pid )
{
	ER	er;
	INT	view = 0, i;

	pn_lock();
#if USE_UITEST
	knl_pn_draws++;
	knl_pn_drawing = 1;
#endif
	er = panel_draw(pid);
#if USE_UITEST
	knl_pn_drawing = 0;
#endif
	/*
	 * A sheet of tags the program draws in (P_VIEW): the panel's ground
	 * went over what it drew there, and the window is told to draw it
	 * again, once the panel's lock is let go
	 */
	if ( er >= E_OK ) {
		PANEL	*p = pn_of(pid);

		for ( i = 0; p != NULL && !p->is_menu && i < p->def.npart; i++ ) {
			if ( WM_PT_KIND(p->def.part[i].type) == TG_PARTS && ( p->def.part[i].type & P_VIEW ) != 0 ) {
				view = p->wid;
				break;
			}
		}
	}
	pn_unlock();
	if ( view > 0 ) {
		knl_wmobj_view_drawn(view);
	}
	return er;
}

LOCAL ER panel_draw( INT pid )
{
	PANEL		*p = pn_of(pid);
	INT		gid, i, rad, margin;

	if ( p == NULL ) {
		return E_ID;
	}
	gid = wm_gid(p->wid);
	if ( gid < 0 ) {
		return (ER)gid;
	}
	if ( p->is_menu ) {
		menu_paint(p);
		return E_OK;
	}
	rad = (INT)wm_look(WM_LOOK_PART_RAD);
	if ( rad <= 0 ) {
		rad = 12;
	}
	margin = part_margin();
	if ( p->scr >= 0 ) {
		pn_settle(p);			/* another sheet shown starts from its top */
	}

	panel_body(p, gid);

	p->vvalid = (BOOL)( p->scr >= 0 && pn_view(p, &p->vcache, NULL) );
	for ( i = 0; i < p->def.npart; i++ ) {
		draw_part_at(p, pid, gid, i, rad, margin);
	}
	p->vvalid = FALSE;
	wm_damage(p->wid, &p->def.r);
	if ( p->scr >= 0 ) {
		pn_bar(p);
	}
	if ( pid == pn_conv_pid || pid == pn_cpop_pid ) {
		pn_cands();
	}

	return E_OK;
}

/*
 * One part drawn again, and only it put on the screen. While a knob is
 * carried the part changes with every move of the pointer; drawing the
 * whole panel each time paints its ground over every part first, and
 * whoever builds the screen meanwhile shows the panel half drawn.
 */
LOCAL void pn_draw_part( PANEL *p, INT pid, INT i )
{
	T_DPRECT	r;
	INT		gid, rad, margin;

	if ( i < 0 || i >= p->def.npart || p->is_menu ) {
		return;
	}
	gid = wm_gid(p->wid);
	if ( gid < 0 ) {
		return;
	}
	rad = (INT)wm_look(WM_LOOK_PART_RAD);
	if ( rad <= 0 ) {
		rad = 12;
	}
	margin = part_margin();
	pn_lock();
	draw_part_at(p, pid, gid, i, rad, margin);
	part_rect(p, &p->def.part[i], &r);
	pn_unlock();
	r.left -= margin + 2;   r.top -= margin + 2;
	r.right += margin + 2;  r.bottom += margin + 2;
	wm_damage(p->wid, &r);
}

/* A volume and the number box that follows it, drawn again */
LOCAL void vl_draw( PANEL *p, INT pid, INT i )
{
	T_WMPART	*pt = &p->def.part[i], *nb;

	pn_draw_part(p, pid, i);
	if ( pt->sub != 0 && ( nb = part_of(p, pt->sub) ) != NULL ) {
		pn_draw_part(p, pid, (INT)( nb - p->def.part ));
	}
}

/* ---------------------------------------------------------------- events */

/* A key as a letter, in the latin layout in use (ts/keymap.h) */
EXPORT UB wm_key_char( UINT code, UINT mods )
{
	return km_char(code, mods);
}


/* A letter typed into a box, or the caret moved. TRUE when something
 * changed and the panel wants drawing again. */
/* A digit typed into a number, or the number stepped */
LOCAL BOOL num_key( T_WMPART *pt, UINT code, UINT mods )
{
	UB	c = wm_key_char(code, mods);
	INT	v = pt->value;

	switch ( code ) {
	case 0x52:				/* up */
		pt->value = v + 1;
		return TRUE;
	case 0x51:				/* down */
		pt->value = v - 1;
		return TRUE;
	case 0x2A:				/* what was typed last */
		pt->value = v / 10;
		return TRUE;
	default:
		break;
	}
	if ( c >= '0' && c <= '9' ) {
		pt->value = v * 10 + ( c - '0' );
		return TRUE;
	}
	if ( c == '-' ) {
		pt->value = -v;
		return TRUE;
	}

	return FALSE;
}

/*
 * Where the letter before or after a place in UTF-8 text starts. A byte
 * of the form 10xxxxxx is the middle of a letter, never its start.
 */
LOCAL INT utf8_back( CONST UB *t, INT at )
{
	if ( at > 0 ) {
		at--;
	}
	while ( at > 0 && ( t[at] & 0xC0 ) == 0x80 ) {
		at--;
	}

	return at;
}

LOCAL INT utf8_next( CONST UB *t, INT at, INT len )
{
	if ( at < len ) {
		at++;
	}
	while ( at < len && ( t[at] & 0xC0 ) == 0x80 ) {
		at++;
	}

	return at;
}

LOCAL BOOL box_key( T_WMPART *pt, UINT code, UINT mods )
{
	INT	len = 0, i;
	UB	c;

	if ( PART_GREY(pt) ) {
		return FALSE;
	}
	if ( WM_PT_KIND(pt->type) == WM_PT_NUMBOX ) {
		return num_key(pt, code, mods);
	}
	if ( WM_PT_KIND(pt->type) == SB_PARTS ) {
		/* the field the caret is in takes the digits */
		INT	f = pt->sb_at;
		T_WMSBF	*sb = WM_PT_SB(pt);

		if ( sb == NULL || pt->sb_n <= 0 ) {
			return FALSE;
		}
		if ( f < 0 || f >= pt->sb_n ) {
			f = 0;
		}
		if ( code == 0x4F && f + 1 < pt->sb_n ) {
			pt->sb_at = f + 1;
			return TRUE;
		}
		if ( code == 0x50 && f > 0 ) {
			pt->sb_at = f - 1;
			return TRUE;
		}
		{
			UB	d = wm_key_char(code, mods);

			if ( d >= '0' && d <= '9' ) {
				INT	v = sb[f].v * 10 + ( d - '0' );

				if ( sb[f].hi != sb[f].lo && v > sb[f].hi ) {
					v = d - '0';
				}
				sb[f].v = v;
				return TRUE;
			}
			if ( code == 0x2A ) {
				sb[f].v /= 10;
				return TRUE;
			}
		}
		return FALSE;
	}
	if ( WM_PT_KIND(pt->type) != WM_PT_BOX ) {
		return FALSE;
	}
	while ( tx(pt)[len] != 0 ) {
		len++;
	}
	if ( pt->caret > len ) {
		pt->caret = len;
	}
	/*
	 * The text is UTF-8, and the caret moves and deletes by letter, not
	 * by byte: a letter of a Japanese name is three bytes, and taking
	 * one of them away leaves bytes that are no letter at all.
	 */
	switch ( code ) {
	case 0x50:				/* left */
		if ( pt->caret > 0 ) {
			pt->caret = utf8_back(tx(pt), pt->caret);
			return TRUE;
		}
		return FALSE;
	case 0x4F:				/* right */
		if ( pt->caret < len ) {
			pt->caret = utf8_next(tx(pt), pt->caret, len);
			return TRUE;
		}
		return FALSE;
	case 0x4A:				/* home */
		pt->caret = 0;
		return TRUE;
	case 0x4D:				/* end */
		pt->caret = len;
		return TRUE;
	case 0x2A:				/* the letter before the caret */
		if ( pt->caret <= 0 ) {
			return FALSE;
		}
		{
			INT	from = utf8_back(tx(pt), pt->caret);
			INT	gone = pt->caret - from;

			for ( i = from; i + gone <= len; i++ ) {
				tx(pt)[i] = tx(pt)[i + gone];
			}
			pt->caret = from;
		}
		return TRUE;
	case 0x4C:				/* and the one after it */
		if ( pt->caret >= len ) {
			return FALSE;
		}
		{
			INT	gone = utf8_next(tx(pt), pt->caret, len)
				     - pt->caret;

			for ( i = pt->caret; i + gone <= len; i++ ) {
				tx(pt)[i] = tx(pt)[i + gone];
			}
		}
		return TRUE;
	default:
		break;
	}
	c = wm_key_char(code, mods);
	if ( c < 0x20 || c == 0x7F || !text_room(pt, len + 1) ) {
		return FALSE;
	}
	for ( i = len; i > pt->caret; i-- ) {
		tx(pt)[i] = tx(pt)[i - 1];
	}
	tx(pt)[pt->caret] = c;
	tx(pt)[len + 1] = 0;
	pt->caret++;

	return TRUE;
}

/*
 * A press in a list: on a row it chooses that name, on the bar it winds
 * the list to where the knob was taken. Nothing here scrolls by itself;
 * a list shows what it was told to show.
 */
LOCAL void list_press( PANEL *p, T_WMPART *pt, INT x, INT y )
{
	T_DPRECT	r;
	INT		rowh = list_rowh(), rows, k, len, off, klen, at;
	T_WMBAR		bar;

	part_rect(p, pt, &r);
	rows = list_rows(&r);
	pt->rows = rows;
	if ( x >= r.right - LIST_BAR_W ) {
		/* the bar: the knob's middle goes where the press was */
		len = (r.bottom - r.top) - 2;
		bar.lo = 0;
		bar.hi = ( pt->count > 0 ) ? pt->count : 1;
		bar.clo = ( pt->top > 0 ) ? pt->top - 1 : 0;
		bar.chi = bar.clo + rows;
		if ( bar.chi > bar.hi ) {
			bar.chi = bar.hi;
		}
		if ( bar.hi <= rows ) {
			return;			/* all of it is shown */
		}
		wm_bar_knob(&bar, len, &off, &klen);
		at = y - (r.top + 1) - klen / 2;
		if ( at < 0 ) {
			at = 0;
		}
		if ( at > len - klen ) {
			at = len - klen;
		}
		pt->top = 1 + ( ( len - klen > 0 )
				? (INT)(((D)at * (bar.hi - rows)) / (len - klen))
				: 0 );
		if ( pt->top < 1 ) {
			pt->top = 1;
		}
		if ( pt->top > pt->count - rows + 1 ) {
			pt->top = pt->count - rows + 1;
		}
		return;
	}
	k = ( y - (r.top + 2) ) / rowh;
	if ( k >= 0 && k < rows ) {
		INT	idx = pt->top + k;

		if ( idx >= 1 && idx <= pt->count ) {
			pt->value = idx;
		}
	}
}


/* Which part is at a place in the work area, or -1 */
LOCAL INT part_at( PANEL *p, INT x, INT y )
{
	T_DPRECT	r, v;
	INT		i;
	BOOL		in_view;

	in_view = (BOOL)( pn_view(p, &v, NULL) && rect_has(&v, x, y) );
	for ( i = p->def.npart - 1; i >= 0; i-- ) {
		T_WMPART *pt = &p->def.part[i];

		if ( WM_PT_KIND(pt->type) == WM_PT_LABEL || WM_PT_KIND(pt->type) == WM_PT_LINE || WM_PT_KIND(pt->type) == WM_PT_ICON
		  || PART_GREY(pt) || !pn_shown(p, pt) ) {
			continue;		/* it takes nothing */
		}
		if ( part_scrolls(p, pt) && !in_view ) {
			continue;		/* scrolled out of what shows of the sheet */
		}
		part_rect(p, pt, &r);
		if ( rect_has(&r, x, y) ) {
			return i;
		}
	}

	return -1;
}

/*
 * Pressing a part. A choice turns its whole group off and itself on, so
 * that at most one of a group is ever on and the check for it can be an
 * invariant rather than a hope.
 */
LOCAL void take_press( PANEL *p, INT i )
{
	T_WMPART	*pt = &p->def.part[i];
	INT		k;

	switch ( WM_PT_KIND(pt->type) ) {
	case WM_PT_CHOICE:
		for ( k = 0; k < p->def.npart; k++ ) {
			if ( WM_PT_KIND(p->def.part[k].type) == WM_PT_CHOICE
			  && p->def.part[k].group == pt->group ) {
				p->def.part[k].value = 0;
			}
		}
		pt->value = 1;
		break;
	case WM_PT_CHECK:
		pt->value = ( pt->value != 0 ) ? 0 : 1;
		break;
	case WM_PT_SWATCH:
		for ( k = 0; k < p->def.npart; k++ ) {
			if ( WM_PT_KIND(p->def.part[k].type) == WM_PT_SWATCH
			  && p->def.part[k].group == pt->group ) {
				p->def.part[k].value = 0;
			}
		}
		pt->value = 1;
		break;
	default:
		break;
	}
}

LOCAL ER menu_event( INT pid, CONST T_WMEV *ev, UINT *p_answer )
{
	PANEL	*p = pn_of(pid);
	INT	i;

	if ( p == NULL ) {
		return E_ID;
	}
	if ( ev == NULL ) {
		return E_PAR;
	}
	if ( p_answer != NULL ) {
		*p_answer = WM_ANS_NONE;
	}
	/*
	 * A panel in a window of its own takes the pointer there, and the
	 * keys through the window it was opened for, which is the one
	 * that has the input.
	 */
	if ( ev->wid != p->wid
	  && !( p->popup > 0 && !p->is_menu && ev->wid == p->owner_wid
	     && ( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_KEY_UP ) ) ) {
		return E_OK;			/* another window's business */
	}
	switch ( ev->type ) {
	case HID_EV_MOVE:
		/* a menu follows the pointer; a panel does not */
		if ( p->is_menu ) {
			/*
			 * While the pointer is in a menu this one opened, the
			 * row it came from stays lit and stays open: the
			 * pointer has not left the row, it has gone into what
			 * the row holds.
			 */
			if ( menu_in_child(p, ev->wid) ) {
				break;
			}
			/*
			 * A list opened by a click on its row is held open: the
			 * pointer passing over the other rows on the way to it,
			 * or anywhere else, does not put it away. Only a click
			 * on another row does (HID_EV_BTN_UP below).
			 */
			if ( p->kept && p->child > 0 ) {
				break;
			}
			p->kept = FALSE;
			i = part_at(p, ev->x, ev->y);
			if ( i != p->hot ) {
				p->hot = i;
				if ( p->child > 0 ) {
					INT	c = p->child;

					p->child = 0;
					wm_panel_close(c);
				}
				wm_panel_draw(pid);
				/*
				 * The list a row holds opens once the pointer has
				 * stayed on it as long as ユーザ環境設定 says (メニュー
				 * 反応時間); passing over rows opens nothing.
				 */
				p->pend = -1;
				if ( i >= 0 ) {
					if ( wm_num(LK_MENU_DLY, 100) <= 0 ) {
						menu_sub_open(pid, i);
					} else {
						p->pend = i;
						p->pend_at = ev->when;
					}
				}
			}
		}
		break;
	case HID_EV_BTN_DOWN:
		i = part_at(p, ev->x, ev->y);
		p->pressed = i;
		if ( i >= 0 ) {
			T_WMPART	*pt = &p->def.part[i];
			INT		was = pt->value;

			if ( ( WM_PT_KIND(pt->type) == WM_PT_BOX
			    || WM_PT_KIND(pt->type) == WM_PT_NUMBOX
			    || WM_PT_KIND(pt->type) == SB_PARTS )
			  && !PART_GREY(pt) ) {
				p->focus = i;		/* letters go here now */
			} else if ( WM_PT_KIND(pt->type) == WM_PT_LIST && !PART_GREY(pt) ) {
				list_press(p, pt, ev->x, ev->y);
			}
			take_press(p, i);
			wm_panel_draw(pid);
			knl_wmobj_part(pid, i, OB_E_PRESS, ev);
			if ( pt->value != was ) {
				knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
			}
		}
		break;
	case HID_EV_BTN_UP:
		i = p->pressed;
		p->pressed = -1;
		/*
		 * A menu is chosen in by letting go over a row, wherever
		 * the button went down: the press that opened it was not
		 * in it, and carrying the pointer to a row and letting go
		 * there is one of the two ways a menu is used.
		 */
		if ( i < 0 && p->is_menu ) {
			i = part_at(p, ev->x, ev->y);
		}
		if ( i >= 0 && i < p->def.npart ) {
			T_WMPART *pt = &p->def.part[i];

			/* the answer is given on the release, not the press:
			   pressing and moving away is how a person changes
			   their mind */
			if ( part_at(p, ev->x, ev->y) == i ) {
				if ( p->is_menu && pt->sub != 0 ) {
					/* a row with a list under it is not chosen: its list is held open */
					menu_sub_keep(pid, i);
				} else if ( p->is_menu && pt->num != 0 ) {
					p->cmd = pt->num;
					p->answer = WM_ANS_OK;
				} else if ( pt->answer != WM_ANS_NONE ) {
					p->answer = pt->answer;
				}
			}
			wm_panel_draw(pid);
			knl_wmobj_part(pid, i, OB_E_RELEASE, ev);
		}
		if ( p_answer != NULL ) {
			*p_answer = p->answer;
		}
		break;
	case HID_EV_KEY_DOWN:
		if ( ev->code == 0x29 ) {	/* escape abandons it */
			p->answer = WM_ANS_CANCEL;
			if ( p_answer != NULL ) {
				*p_answer = p->answer;
			}
		} else if ( p->focus >= 0 && p->focus < p->def.npart ) {
			if ( box_key(&p->def.part[p->focus], ev->code, ev->mods) ) {
				wm_panel_draw(pid);
				knl_wmobj_part(pid, p->focus, OB_E_CHANGE, ev);
			}
		}
		break;
	default:
		break;
	}

	return E_OK;
}

/* ---------------------------------------------------------------- a panel's parts worked */

#define K_ENTER		0x28
#define K_ESC		0x29
#define K_BS		0x2A
#define K_TAB		0x2B
#define K_DEL		0x4C
#define K_HOME		0x4A
#define K_END		0x4D
#define K_RIGHT		0x4F
#define K_LEFT		0x50
#define K_DOWN		0x51
#define K_UP		0x52
#define K_KPENTER	0x58
#define K_SPACE		0x2C
#define K_HENKAN	0x8A
#define K_MUHENKAN	0x8B
#define M_SHIFT		( HID_MOD_LSHIFT | HID_MOD_RSHIFT )
#define M_CTRL		( HID_MOD_LCTRL | HID_MOD_RCTRL )

LOCAL INT tlen( CONST UB *t )
{
	INT	n = 0;

	while ( t[n] != 0 ) n++;
	return n;
}

LOCAL INT tletters( CONST UB *t, INT n )
{
	INT	i, k = 0;

	for ( i = 0; i < n; i++ ) {
		if ( ( t[i] & 0xC0 ) != 0x80 ) k++;
	}
	return k;
}

/* Letters put into a box at its caret, whole letters and as many as it may hold */
LOCAL BOOL box_put( T_WMPART *pt, CONST UB *s, INT n )
{
	INT	len = tlen(tx(pt)), have = tletters(tx(pt), len), i, k = 0;

	if ( pt->caret < 0 || pt->caret > len ) pt->caret = len;
	while ( k < n ) {
		INT	m = 1;

		while ( k + m < n && ( s[k + m] & 0xC0 ) == 0x80 ) m++;
		if ( ( pt->max > 0 && have >= pt->max ) || !text_room(pt, len + m) ) {
			break;
		}
		for ( i = len; i >= pt->caret; i-- ) tx(pt)[i + m] = tx(pt)[i];
		for ( i = 0; i < m; i++ ) tx(pt)[pt->caret + i] = s[k + i];
		pt->caret += m;
		len += m;
		have++;
		k += m;
	}
	return (BOOL)( k > 0 );
}

/* The letters chosen in a box taken out */
LOCAL BOOL box_cut( T_WMPART *pt )
{
	INT	len = tlen(tx(pt)), a = pt->sb_at, b = pt->caret, i;

	if ( a < 0 || a == b ) {
		pt->sb_at = -1;
		return FALSE;
	}
	if ( a > b ) { INT t = a; a = b; b = t; }
	if ( b > len ) b = len;
	for ( i = a; i + ( b - a ) <= len; i++ ) tx(pt)[i] = tx(pt)[i + ( b - a )];
	pt->caret = a;
	pt->sb_at = -1;
	return TRUE;
}

/* The highest a field may hold: its range, or as many nines as it is wide */
LOCAL INT sb_hi( CONST T_WMPART *pt, INT f )
{
	CONST T_WMSBF *sb = WM_PT_SB(pt);
	INT	m = 1, k;

	if ( sb[f].hi != sb[f].lo ) return sb[f].hi;
	for ( k = 0; k < sb[f].w && k < 9; k++ ) m *= 10;
	return m - 1;
}

/* Whether the part has a field f: the table holds sb_n of them */
LOCAL BOOL sb_has( CONST T_WMPART *pt, INT f )
{
	return (BOOL)( f >= 0 && f < pt->sb_n && WM_PT_SB(pt) != NULL );
}

LOCAL void sb_keep( T_WMPART *pt, INT f )
{
	T_WMSBF	*sb = WM_PT_SB(pt);

	if ( !sb_has(pt, f) || ( sb[f].f & SBF_NAMES ) ) return;
	if ( sb[f].v < sb[f].lo ) sb[f].v = sb[f].lo;
	if ( sb[f].v > sb_hi(pt, f) ) sb[f].v = sb_hi(pt, f);
}

/* Every field at the start of its range, as a blank box is when it is first worked */
LOCAL void sb_unblank( T_WMPART *pt )
{
	T_WMSBF	*sb = WM_PT_SB(pt);
	INT	k;

	for ( k = 0; sb != NULL && k < pt->sb_n; k++ ) sb[k].v = ( sb[k].f & SBF_NAMES ) ? 0 : sb[k].lo;
	pt->type &= ~P_BLANK;
}

/* A field stepped up or down, round from one end to the other */
LOCAL BOOL sb_step( T_WMPART *pt, INT f, INT d )
{
	T_WMSBF	*sb = WM_PT_SB(pt);
	INT	lo, hi;

	if ( !sb_has(pt, f) ) return FALSE;
	lo = ( sb[f].f & SBF_NAMES ) ? 0 : sb[f].lo;
	hi = sb_hi(pt, f);
	if ( pt->type & P_BLANK ) {
		sb_unblank(pt);
	}
	sb[f].v += d;
	if ( sb[f].v > hi ) sb[f].v = lo;
	if ( sb[f].v < lo ) sb[f].v = hi;
	return TRUE;
}

/* A key into a box of some kind that has the keys: TRUE when it changed */
LOCAL BOOL pn_box_key( T_WMPART *pt, UINT code, UINT mods )
{
	UINT	kind = WM_PT_KIND(pt->type);
	UB	c = wm_key_char(code, mods);
	INT	len = tlen(tx(pt)), f;

	if ( PART_GREY(pt) ) return FALSE;
	if ( kind == NB_PARTS ) return num_key(pt, code, mods);
	if ( kind == SB_PARTS ) {
		T_WMSBF	*sb = WM_PT_SB(pt);

		if ( sb == NULL || pt->sb_n <= 0 ) return FALSE;
		f = ( pt->sb_at >= 0 && pt->sb_at < pt->sb_n ) ? pt->sb_at : 0;
		if ( c >= '0' && c <= '9' && !( sb[f].f & SBF_NAMES ) ) {
			INT	v, hi = sb_hi(pt, f);

			if ( pt->type & P_BLANK ) {
				sb_unblank(pt);
				sb[f].v = 0;
			}
			v = sb[f].v * 10 + ( c - '0' );
			if ( v > hi ) v = c - '0';
			sb[f].v = v;
			/* the field full: on to the next, as the words read */
			if ( v * 10 > hi && f + 1 < pt->sb_n ) {
				sb_keep(pt, f);
				pt->sb_at = f + 1;
			}
			return TRUE;
		}
		switch ( code ) {
		case K_BS:
			if ( sb[f].f & SBF_NAMES ) return FALSE;
			sb[f].v /= 10;
			return TRUE;
		case K_RIGHT:
			sb_keep(pt, f);
			if ( f + 1 < pt->sb_n ) pt->sb_at = f + 1;
			return FALSE;
		case K_LEFT:
			sb_keep(pt, f);
			if ( f > 0 ) pt->sb_at = f - 1;
			return FALSE;
		case K_UP:
		case K_HENKAN:
			return sb_step(pt, f, 1);
		case K_DOWN:
		case K_MUHENKAN:
			return sb_step(pt, f, -1);
		default:
			if ( c == '.' || c == ':' || c == '/' || c == '-' ) {
				sb_keep(pt, f);
				if ( f + 1 < pt->sb_n ) pt->sb_at = f + 1;
			}
			return FALSE;
		}
	}
	if ( kind == XB_PARTS ) {
		/*
		 * marks standing in for letters kept elsewhere (XB_STANDIN, a
		 * password saved): the first key takes them all away, and what is
		 * typed then is the new letters
		 */
		if ( len > 0 && tx(pt)[0] == XB_STANDIN && ( code == K_BS || ( c >= 0x20 && c < 0x7F ) ) ) {
			tx(pt)[0] = 0;
			len = 0;
			pt->caret = 0;
			if ( code == K_BS ) return TRUE;
		}
		/* letters go on the end and come off it, one at a time */
		pt->caret = len;
		if ( code == K_BS ) {
			INT	i = len;

			if ( len == 0 ) return FALSE;
			while ( i > 0 && ( tx(pt)[--i] & 0xC0 ) == 0x80 ) ;
			tx(pt)[i] = 0;
			pt->caret = i;
			return TRUE;
		}
		if ( c < 0x20 || c >= 0x7F ) return FALSE;
		return box_put(pt, &c, 1);
	}
	if ( kind != TB_PARTS ) return FALSE;
	switch ( code ) {
	case K_LEFT:
		pt->sb_at = -1;
		if ( pt->caret > 0 ) pt->caret = utf8_back(tx(pt), pt->caret);
		return FALSE;
	case K_RIGHT:
		pt->sb_at = -1;
		if ( pt->caret < len ) pt->caret = utf8_next(tx(pt), pt->caret, len);
		return FALSE;
	case K_HOME:
		pt->sb_at = -1;
		pt->caret = 0;
		return FALSE;
	case K_END:
		pt->sb_at = -1;
		pt->caret = len;
		return FALSE;
	case K_BS:
	case K_DEL:
		if ( box_cut(pt) ) return TRUE;
		if ( code == K_BS ) {
			INT	from, i;

			if ( pt->caret <= 0 ) return FALSE;
			from = utf8_back(tx(pt), pt->caret);
			for ( i = from; i + ( pt->caret - from ) <= len; i++ ) tx(pt)[i] = tx(pt)[i + pt->caret - from];
			pt->caret = from;
			return TRUE;
		} else {
			INT	gone, i;

			if ( pt->caret >= len ) return FALSE;
			gone = utf8_next(tx(pt), pt->caret, len) - pt->caret;
			for ( i = pt->caret; i + gone <= len; i++ ) tx(pt)[i] = tx(pt)[i + gone];
			return TRUE;
		}
	default:
		break;
	}
	if ( c < 0x20 || c >= 0x7F ) return FALSE;
	if ( ( pt->type & P_DIGITS ) && ( c < '0' || c > '9' ) ) return FALSE;
	(void)box_cut(pt);
	return box_put(pt, &c, 1);
}

/* ---------------------------------------------------------------- かな漢字変換 in a box */

LOCAL BOOL pn_busy( INT pid, INT i )
{
	return (BOOL)( pn_conv != NULL && pn_conv_pid == pid && pn_conv_i == i && pn_conv->ncl > 0 );
}

LOCAL void pn_take( PANEL *p, INT pid, INT i, INT flags );
LOCAL BOOL pn_send( PANEL *p, INT pid, INT i, UINT code, UINT stat );

/* The list of the conversion taken away */
LOCAL void pn_cands_off( void )
{
	INT	pop = pn_cpop;

	pn_cpop = 0;
	pn_cpop_pid = 0;
	pn_cn = 0;
	if ( pn_chold ) {
		pn_chold = FALSE;
		(void)wm_set_pointer(WM_PT_SELECT);
	}
	if ( pop > 0 ) {
		(void)wm_close(pop);
		wm_update();
	}
}

/* The list of the conversion put up as it now is under its box, or taken away when there is none */
LOCAL void pn_cands( void )
{
	PANEL		*p = pn_of(pn_conv_pid);
	T_DPRECT	r;
	INT		pop, n;

	if ( pn_conv == NULL || p == NULL || p->is_menu || pn_conv_i < 0 || pn_conv_i >= p->def.npart
	  || !pn_conv->list || pn_conv->ncand <= 0 ) {
		pn_cands_off();
		return;
	}
	if ( pn_cpop > 0 && pn_cpop_pid != pn_conv_pid ) {
		pn_cands_off();			/* another panel's list */
	}
	part_rect(p, &p->def.part[pn_conv_i], &r);
	pn_cw.x = r.left;
	pn_cw.top = r.top;
	pn_cw.bottom = r.bottom;
	pn_cw.n = pn_conv->ncand;
	pn_cw.chosen = pn_conv->chosen;
	pn_cw.first = pn_conv->first;
	pn_cw.total = pn_conv->total;
	n = ( PD_CAND_MAX < OB_CAND_BYTES ) ? PD_CAND_MAX : OB_CAND_BYTES;
	knl_memcpy(pn_cw.names, pn_conv->cand, n);
	pn_cw.names[n - 1] = 0;
	pop = knl_wm_cand_show(p->wid, pn_cpop, &pn_cw, &pn_cn, &pn_cbar);
	if ( pop <= 0 ) {
		pn_cands_off();
		return;
	}
	pn_cpop = pop;
	pn_cpop_pid = pn_conv_pid;
}

/*
 * The list's pages turned as code (OB_CAND_PREV, OB_CAND_NEXT, OB_CAND_TO)
 * asks, with the page keys the converter takes as the list's
 */
LOCAL void pn_cands_turn( PANEL *q, UINT code )
{
	INT	steps = ob_cand_pages(code, pn_first, pn_conv->total);

	for ( ; steps != 0; steps += ( steps > 0 ) ? -1 : 1 ) {
		if ( !pn_send(q, pn_conv_pid, pn_conv_i, ( steps > 0 ) ? TSMOZC_K_LIST_NEXT : TSMOZC_K_LIST_PREV, 0) ) {
			break;
		}
	}
}

/*
 * An input on the list of the conversion: a press on a name chooses
 * it, on a page mark at its foot or on its bar's track turns a page,
 * on the knob takes hold of it, which then follows the pointer until it
 * is let go. The list's own: it goes to no window under it, and the box
 * keeps the keys. FALSE for an input that is not the list's.
 */
LOCAL BOOL pn_cands_event( CONST T_WMEV *ev )
{
	PANEL	*q;
	T_WMWIN	w;
	T_WMBAR	b;
	INT	pid, i, row, hit, px = 0, py = 0;
	UINT	which = 0, btn = 0;

	if ( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_KEY_UP ) {
		return FALSE;			/* the keys stay the box's */
	}
	pn_lock();
	pid = pn_cpop_pid;
	i = pn_conv_i;
	q = pn_of(pid);
	if ( pn_cpop <= 0 || q == NULL || pn_conv == NULL || pn_conv_pid != pid || pn_conv_i < 0 ) {
		pn_unlock();
		return FALSE;
	}
	if ( pn_chold ) {
		if ( ev->type == HID_EV_MOVE ) {
			if ( ts_hid_pointer(&px, &py, &btn) >= E_OK ) {
				(void)wm_bar_drag(pn_cpop, WM_BAR_R, px, py);
				if ( wm_num(LK_SCR_LIVE, 1) != 0 && wm_bar(pn_cpop, WM_BAR_R, &b) >= E_OK
				  && b.clo != pn_chold_at ) {
					pn_chold_at = b.clo;
					pn_cands_turn(q, OB_CAND_TO | (UINT)b.clo);
					wm_panel_draw(pid);
				}
				wm_update();
			}
		} else if ( ev->type == HID_EV_BTN_UP && ev->code == 0 ) {
			pn_chold = FALSE;
			(void)wm_set_pointer(WM_PT_SELECT);
			if ( wm_bar(pn_cpop, WM_BAR_R, &b) >= E_OK && b.clo != pn_chold_at ) {
				pn_cands_turn(q, OB_CAND_TO | (UINT)b.clo);
			}
			wm_panel_draw(pid);		/* the knob back over the page shown */
			wm_update();
		}
		pn_unlock();
		return (BOOL)( ev->type == HID_EV_MOVE || ev->type == HID_EV_BTN_UP || ev->type == HID_EV_BTN_DOWN );
	}
	if ( ev->wid != pn_cpop ) {
		pn_unlock();
		return FALSE;
	}
	if ( ev->type == HID_EV_BTN_DOWN && ev->code == 0 && wm_ref(pn_cpop, &w) >= E_OK ) {
		row = pd_cand_row(ev->x, ev->y, w.work.right - w.work.left, w.work.bottom - w.work.top, pn_cn);
		if ( row >= 0 ) {
			INT	r2 = kc_choose(pn_kid, pn_first + row, pn_kout);

			if ( r2 >= 0 && r2 != KC_NOTMINE ) pn_take(q, pid, i, r2);
		} else if ( row == PD_CAND_PREV || row == PD_CAND_NEXT ) {
			pn_cands_turn(q, ( row == PD_CAND_PREV ) ? OB_CAND_PREV : OB_CAND_NEXT);
		} else {
			hit = wm_bar_at(pn_cpop, w.work.left + ev->x, w.work.top + ev->y, &which);
			if ( hit != WM_BARHIT_NONE && which == WM_BAR_R && wm_bar(pn_cpop, WM_BAR_R, &b) >= E_OK ) {
				if ( hit == WM_BARHIT_KNOB ) {
					pn_chold = TRUE;
					pn_chold_at = b.clo;
					(void)wm_set_pointer(WM_PT_VGRIP);
				} else {
					pn_cands_turn(q, ( hit == WM_BARHIT_BEFORE ) ? OB_CAND_PREV : OB_CAND_NEXT);
				}
			}
		}
		if ( !pn_chold ) {
			wm_panel_draw(pid);
			knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
		}
		wm_update();
	}
	pn_unlock();
	return TRUE;
}

EXPORT BOOL wm_panel_composing( INT pid )
{
	BOOL	busy;

	pn_lock();
	busy = (BOOL)( pn_conv != NULL && pn_conv_pid == pid && pn_conv_i >= 0 && pn_conv->ncl > 0 );
	pn_unlock();
	return busy;
}

LOCAL BOOL pn_ready( BOOL roman )
{
	if ( pn_kout == NULL ) {
		pn_kout = (T_KCOUT *)Kmalloc(sizeof(T_KCOUT));
		pn_conv = (T_PDCONV *)Kmalloc(sizeof(T_PDCONV));
		if ( pn_kout == NULL || pn_conv == NULL ) return FALSE;
		knl_memset(pn_kout, 0, sizeof(*pn_kout));
		knl_memset(pn_conv, 0, sizeof(*pn_conv));
	}
	if ( pn_kid <= 0 ) {
		pn_kid = kc_open();
		pn_roman = -1;
	}
	if ( pn_kid > 0 && pn_roman != (INT)roman ) {
		(void)kc_input(pn_kid, roman ? TSMOZC_M_ROMAN : 0);
		pn_roman = roman;
	}
	return (BOOL)( pn_kid > 0 );
}

/*
 * What the converter gave, taken: the committed clauses into the box at
 * its caret, the rest kept as what the box shows being converted, and
 * the candidates fetched when there is a list to show.
 */
LOCAL void pn_take( PANEL *p, INT pid, INT i, INT flags )
{
	T_KCOUT		*o = pn_kout;
	T_PDCONV	*cv = pn_conv;
	T_WMPART	*pt = &p->def.part[i];
	INT		base = 0, k, n;

	if ( o->n_out > 0 && o->cl[o->n_out] > 0 ) {
		base = o->cl[o->n_out];
		(void)box_cut(pt);
		(void)box_put(pt, (CONST UB *)o->text, base);
	}
	n = o->cl[o->n_cl] - base;
	cv->ncl = 0;
	cv->list = FALSE;
	if ( n > 0 && n < PD_CONV_TEXT ) {
		knl_memcpy(cv->text, o->text + base, n);
		cv->text[n] = 0;
		for ( k = o->n_out; k <= o->n_cl && k - o->n_out <= PD_CONV_CL; k++ ) {
			cv->cl[k - o->n_out] = o->cl[k] - base;
		}
		cv->ncl = o->n_cl - o->n_out;
		cv->clause = o->yomi ? -1 : o->clause - o->n_out;
		if ( ( flags & TSMOZC_LIST ) != 0 ) {
			INT	total = 0, sel = kc_list(pn_kid, cv->cand, PD_CAND_MAX, &cv->ncand, &pn_first, &total);

			if ( sel > 0 && cv->ncand > 0 ) {
				cv->list = TRUE;
				cv->chosen = sel - pn_first;
				cv->first = pn_first;
				cv->total = total;
			}
		}
	}
	pn_conv_pid = ( cv->ncl > 0 ) ? pid : 0;
	pn_conv_i = ( cv->ncl > 0 ) ? i : -1;
}

LOCAL BOOL pn_send( PANEL *p, INT pid, INT i, UINT code, UINT stat )
{
	INT	r = kc_key(pn_kid, code, stat, pn_kout);

	if ( r == KC_NOTMINE || r < 0 ) return FALSE;
	pn_take(p, pid, i, r);
	return TRUE;
}

/* Whatever is being converted, committed into the box it was begun in */
LOCAL void pn_commit( void )
{
	PANEL	*p = pn_of(pn_conv_pid);

	if ( p != NULL && pn_conv_i >= 0 && pn_busy(pn_conv_pid, pn_conv_i) ) {
		(void)pn_send(p, pn_conv_pid, pn_conv_i, TSMOZC_K_CR, 0);
	}
	if ( pn_conv != NULL ) {
		pn_conv->ncl = 0;
		pn_conv->list = FALSE;
	}
	pn_conv_pid = 0;
	pn_conv_i = -1;
	pn_cands_off();
}

/*
 * A key into a box of Japanese (P_JP) in 日本語: a letter to the
 * converter, romaji or the kana on the key; a key that is not a letter
 * to the converter while it is working. TRUE when the key was taken.
 */
LOCAL BOOL pn_conv_key( PANEL *p, INT pid, INT i, UINT key, UINT mods )
{
	UINT	m = pn_kmode_on ? pn_kmode : wm_msg_get_mode(), code, tc;
	BOOL	shift = (BOOL)( ( mods & M_SHIFT ) != 0 );
	UINT	stat = shift ? TSMOZC_S_SHIFT : 0;
	UB	ch = wm_key_char(key, mods);
	BOOL	busy = pn_busy(pid, i);

	if ( ( m & WM_MODE_ALPH ) != 0 || !pn_ready(( m & WM_MODE_ROMAN ) != 0) ) {
		return FALSE;
	}
	if ( m & WM_MODE_KANA ) stat |= TSMOZC_S_KANA;
	if ( busy && pn_conv->list && ch >= '1' && ch <= '9' && ch - '1' < pn_conv->ncand ) {
		INT	r = kc_choose(pn_kid, pn_first + ( ch - '1' ), pn_kout);

		if ( r >= 0 && r != KC_NOTMINE ) pn_take(p, pid, i, r);
		return TRUE;
	}
	code = kc_code_key(key, mods);
	if ( code != 0 ) {
		if ( !busy ) return FALSE;
		if ( pn_conv->list && code == TSMOZC_K_PG_U ) code = TSMOZC_K_LIST_PREV;
		if ( pn_conv->list && code == TSMOZC_K_PG_D ) code = TSMOZC_K_LIST_NEXT;
		(void)pn_send(p, pid, i, code, stat);
		return TRUE;
	}
	tc = ( m & WM_MODE_ROMAN ) ? ( ( ch > 0x20 && ch < 0x7F ) ? ch : 0 ) : kc_kana_key_m(key, mods);
	if ( tc != 0 ) {
		(void)box_cut(&p->def.part[i]);
		return (BOOL)( pn_send(p, pid, i, tc, stat) || busy );
	}
	return busy;
}

LOCAL BOOL wm_panel_type_u( INT wid, CONST UB *s, INT n );

EXPORT BOOL wm_panel_type( INT wid, CONST UB *s, INT n )
{
	BOOL	res;

	pn_lock();
	res = wm_panel_type_u(wid, s, n);
	pn_unlock();
	return res;
}

LOCAL BOOL wm_panel_type_u( INT wid, CONST UB *s, INT n )
{
	INT	i, k;

	if ( s == NULL || n <= 0 ) return FALSE;
	for ( i = 0; i < pn_n; i++ ) {
		PANEL		*p = pn_tab[i];
		T_WMPART	*pt;

		if ( !p->used || p->is_menu || p->wid != wid || p->focus < 0 || p->focus >= p->def.npart ) {
			continue;
		}
		pt = &p->def.part[p->focus];
		if ( WM_PT_KIND(pt->type) != TB_PARTS || PART_GREY(pt) || !pn_shown(p, pt) ) {
			continue;
		}
		for ( k = 0; k < n; k++ ) {
			if ( ( pt->type & ( P_ASCII | P_DIGITS ) ) != 0 && ( s[k] < 0x20 || s[k] >= 0x7F ) ) return FALSE;
			if ( ( pt->type & P_DIGITS ) != 0 && ( s[k] < '0' || s[k] > '9' ) ) return FALSE;
		}
		if ( pn_conv_pid == i + 1 && pn_conv_i == p->focus ) {
			pn_commit();
		}
		(void)box_cut(pt);
		if ( !box_put(pt, s, n) ) {
			return FALSE;
		}
		(void)wm_panel_draw(i + 1);
		knl_wmobj_part(i + 1, p->focus, OB_E_CHANGE, NULL);
		return TRUE;
	}
	return FALSE;
}

/*
 * Whether the letters typed on window wid go into a box whose letters
 * are hidden (WM_PT_SECRET): a password being typed, of which nothing is
 * told but to the window's own program (knl_wmobj_key_seen,
 * knl_wmobj_press_seen)
 */
EXPORT BOOL knl_pn_secret_at( INT wid )
{
	BOOL	secret = FALSE;
	INT	i;

	if ( wid <= 0 ) return FALSE;
	pn_lock();
	for ( i = 0; i < pn_n && !secret; i++ ) {
		PANEL	*p = pn_tab[i];

		secret = (BOOL)( p->used && !p->is_menu && p->wid == wid && p->def.part != NULL
				 && p->focus >= 0 && p->focus < p->def.npart
				 && WM_PT_KIND(p->def.part[p->focus].type) == XB_PARTS );
	}
	pn_unlock();
	return secret;
}

/* ---------------------------------------------------------------- presses and keys */

/* The keys given to a part: a box has all its letters chosen as it takes them */
LOCAL void pn_focus( PANEL *p, INT i, BOOL choose )
{
	BOOL	moved = (BOOL)( p->focus != i );
	INT	k;

	if ( moved ) {
		pn_commit();
		if ( p->focus >= 0 && p->focus < p->def.npart ) {
			sb_keep(&p->def.part[p->focus], p->def.part[p->focus].sb_at);
		}
	}
	p->focus = i;
	/* the part that has the keys now, told to who follows them (OB_E_FOCUS) */
	for ( k = 0; moved && i >= 0 && k < pn_n; k++ ) {
		if ( pn_tab[k] == p ) {
			knl_wmobj_part_focus(k + 1, i);
			break;
		}
	}
	if ( i >= 0 && choose ) {
		T_WMPART	*pt = &p->def.part[i];
		UINT		k = WM_PT_KIND(pt->type);

		if ( k == TB_PARTS ) {
			pt->caret = tlen(tx(pt));
			pt->sb_at = 0;
		} else if ( k == XB_PARTS ) {
			pt->caret = tlen(tx(pt));
			pt->sb_at = -1;
		} else if ( k == SB_PARTS ) {
			pt->sb_at = 0;
		}
	}
	pn_lit = TRUE;
	(void)ts_get_mono(&pn_lit_at);
}

/* The next part Tab moves to, after (d 1) or before (-1) the one that has the keys */
LOCAL void pn_focus_next( PANEL *p, INT d )
{
	INT	n = p->def.npart, at = p->focus, k;

	if ( at < 0 && d < 0 ) {
		at = 0;				/* Shift+Tab with none chosen: the last */
	}
	for ( k = 0; k < n; k++ ) {
		at = ( at + d + n ) % n;
		if ( pn_takes_tab(p, &p->def.part[at]) ) {
			pn_focus(p, at, TRUE);
			pn_reveal(p, at);
			return;
		}
	}
}

/*
 * The keys come to window wid by Ctrl+Tab (wminput.c): a panel on it that
 * has no part chosen is given its first part Tab moves to (d 1), or its
 * last (d -1). FALSE when no panel on it has one.
 */
EXPORT BOOL knl_pn_tab_enter( INT wid, INT d )
{
	INT	i, k, n;
	BOOL	got = FALSE;

	pn_lock();
	for ( i = 0; i < pn_n && !got; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( !p->used || p->is_menu || p->wid != wid ) {
			continue;
		}
		n = p->def.npart;
		if ( p->focus >= 0 && p->focus < n && pn_takes_tab(p, &p->def.part[p->focus]) ) {
			got = TRUE;		/* it keeps the part it had */
			break;
		}
		for ( k = 0; k < n; k++ ) {
			INT	at = ( d < 0 ) ? n - 1 - k : k;

			if ( pn_takes_tab(p, &p->def.part[at]) ) {
				pn_focus(p, at, TRUE);
				pn_reveal(p, at);
				wm_panel_draw(i + 1);
				got = TRUE;
				break;
			}
		}
	}
	pn_unlock();
	return got;
}

LOCAL void pn_focus_first( PANEL *p )
{
	INT	k;

	for ( k = 0; k < p->def.npart; k++ ) {
		if ( pn_takes_keys(p, &p->def.part[k]) ) {
			pn_focus(p, k, TRUE);
			return;
		}
	}
	pn_focus(p, -1, FALSE);
}

LOCAL BOOL name_off( CONST T_WMPART *pt, INT idx )
{
	return pd_name_off(pt, idx);
}

/* A volume's number box, told what the volume is set to */
LOCAL void vl_follow( PANEL *p, CONST T_WMPART *pt )
{
	T_WMPART	*nb;

	if ( pt->sub != 0 && ( nb = part_of(p, pt->sub) ) != NULL && WM_PT_KIND(nb->type) == NB_PARTS ) {
		nb->value = pt->value;
	}
}

LOCAL void pn_press_part( PANEL *p, INT pid, INT i, CONST T_WMEV *ev );

LOCAL void pn_press( PANEL *p, INT pid, CONST T_WMEV *ev )
{
	pn_press_part(p, pid, part_at(p, ev->x, ev->y), ev);
}

/* Part i (-1 none) pressed, at the place ev says: by the person, or by an operation (knl_pn_operate) */
LOCAL void pn_press_part( PANEL *p, INT pid, INT i, CONST T_WMEV *ev )
{
	T_WMPART	*pt;
	T_DPRECT	r;
	INT		k, half = 0, was, ox, oy;
	BOOL		changed = FALSE;

	if ( pn_conv_pid == pid && pn_conv_i >= 0 && i != pn_conv_i ) {
		pn_commit();
	}
	p->pressed = i;
	p->held_at = 0;
	p->held_half = 0;
	p->held_in = TRUE;
	p->held_knob = FALSE;
	if ( i < 0 ) {
		if ( p->beside && p->focus >= 0 ) {
			p->focus = -1;		/* pressed on the content: the keys are its again */
		}
		wm_panel_draw(pid);
		return;
	}
	pt = &p->def.part[i];
	part_rect(p, pt, &r);
	was = pt->value;
	switch ( WM_PT_KIND(pt->type) ) {
	case TB_PARTS:
		pn_focus(p, i, FALSE);
		pt->caret = pd_tb_at(pt, &r, ev->x);
		pt->sb_at = -1;
		break;
	case XB_PARTS:
	case NB_PARTS:
		pn_focus(p, i, FALSE);
		pt->caret = tlen(tx(pt));
		break;
	case SB_PARTS:
		if ( p->focus != i ) {
			pn_focus(p, i, FALSE);
		}
		k = pd_sb_at(pt, &r, ev->x, ev->y, &half);
		if ( half != 0 ) {
			p->held_half = half;
			changed = sb_step(pt, pt->sb_at, ( half == -1 ) ? 1 : -1);
		} else if ( k >= 0 ) {
			sb_keep(pt, pt->sb_at);
			pt->sb_at = k;
		}
		break;
	case WS_PARTS:
		if ( pt->count > 0 ) {
			k = pd_ws_at(pt, &r, ev->x, ev->y);
			if ( k >= 0 && !name_off(pt, k + 1) ) {
				p->held_at = k + 1;
			} else {
				p->pressed = -1;
			}
		}
		break;
	case SS_PARTS:
		k = pd_ss_at(pt, &r, ev->x, ev->y);
		if ( k > 0 && !name_off(pt, k) ) {
			pt->value = k;
			p->held_at = k;
		} else if ( k == -1 ) {
			pt->top -= ( pt->rows > 0 ) ? pt->rows : 1;
		} else if ( k == -3 ) {
			pt->top += ( pt->rows > 0 ) ? pt->rows : 1;
		} else if ( k == -2 ) {
			p->held_knob = TRUE;
		}
		break;
	case VL_PARTS:
		pt->value = pd_vl_at(pt, &r, ev->x, ev->y);
		vl_follow(p, pt);
		break;
	case TG_PARTS:
		tag_org(p, pt, &ox, &oy);
		k = pd_tag_at(pt, ev->x - ox, ev->y - oy, NULL);
		if ( k > 0 ) {
			p->held_at = k;
			p->held_ev = *ev;
		} else {
			p->pressed = -1;
		}
		break;
	case WM_PT_POPUP:
		/*
		 * The list opens and takes every input from here on, the
		 * release of this press as well: the part itself holds
		 * nothing.
		 */
		p->pressed = -1;
		wm_panel_draw(pid);
		knl_wmobj_part(pid, i, OB_E_PRESS, ev);
		pop_open(pid, i, ev);
		return;
	case WM_PT_SWATCH:
		if ( pt->answer == WM_ANS_NONE ) {
			take_press(p, i);
		}
		break;
	case WM_PT_SVMAP:
	case WM_PT_HUEBAR:
		chooser_at(pt, &r, ev->x, ev->y);
		break;
	default:
		break;
	}
	wm_panel_draw(pid);
	knl_wmobj_part(pid, i, OB_E_PRESS, ev);
	if ( pt->value != was || changed ) {
		knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
	}
}

LOCAL void pn_move( PANEL *p, INT pid, CONST T_WMEV *ev )
{
	INT		i = p->pressed, k, ox, oy;
	T_WMPART	*pt;
	T_DPRECT	r;
	BOOL		in, draw = FALSE;

	if ( i < 0 || i >= p->def.npart ) return;
	pt = &p->def.part[i];
	part_rect(p, pt, &r);
	in = rect_has(&r, ev->x, ev->y);
	switch ( WM_PT_KIND(pt->type) ) {
	case WM_PT_SVMAP:
	case WM_PT_HUEBAR:
		k = pt->value;
		chooser_at(pt, &r, ev->x, ev->y);
		if ( k != pt->value ) {
			wm_panel_draw(pid);	/* a ring may stand over its rectangle's edge */
			knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
		}
		return;
	case VL_PARTS:
		k = pd_vl_at(pt, &r, ev->x, ev->y);
		if ( k != pt->value ) {
			pt->value = k;
			vl_follow(p, pt);
			vl_draw(p, pid, i);
			knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
		}
		return;
	case SS_PARTS:
		if ( p->held_knob ) {
			k = pd_ss_top_at(pt, &r, ev->y);
			if ( k != pt->top ) {
				pt->top = k;
				pn_draw_part(p, pid, i);
			}
			return;
		} else if ( p->held_at > 0 ) {
			k = pd_ss_at(pt, &r, ev->x, ev->y);
			if ( k > 0 && k != pt->value && !name_off(pt, k) ) {
				pt->value = p->held_at = k;
				wm_panel_draw(pid);
				knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
				return;
			}
		}
		break;
	case WS_PARTS:
		if ( pt->count > 0 ) {
			in = (BOOL)( pd_ws_at(pt, &r, ev->x, ev->y) + 1 == p->held_at );
		}
		draw = ( in != p->held_in );
		p->held_in = in;
		break;
	case TG_PARTS:
		if ( p->held_at > 0 && knl_wmobj_pulls(pid, i) ) {
			INT	d = wm_num(LK_DRAG_W, 2);
			INT	dx = ev->x - p->held_ev.x, dy = ev->y - p->held_ev.y;

			if ( dx > d || dx < -d || dy > d || dy < -d ) {
				/*
				 * Pulled out: the tag is not chosen, it is drawn as
				 * it was, and the program is told once where it went
				 * down. The press is the panel's no longer, so its
				 * release chooses nothing.
				 */
				T_WMEV	e = p->held_ev;

				e.code = (UINT)p->held_at;
				p->pressed = -1;
				p->held_at = 0;
				p->held_in = FALSE;
				wm_panel_draw(pid);
				knl_wmobj_part(pid, i, OB_E_PULL, &e);
				return;
			}
		}
		tag_org(p, pt, &ox, &oy);
		in = (BOOL)( pd_tag_at(pt, ev->x - ox, ev->y - oy, NULL) == p->held_at );
		draw = ( in != p->held_in );
		p->held_in = in;
		break;
	case AS_PARTS:
	case MS_PARTS:
		draw = ( in != p->held_in );
		p->held_in = in;
		break;
	default:
		break;
	}
	if ( draw ) wm_panel_draw(pid);
}

LOCAL void pn_release( PANEL *p, INT pid, CONST T_WMEV *ev )
{
	INT		i = p->pressed, was, k, ox, oy;
	T_WMPART	*pt;
	T_DPRECT	r;
	BOOL		in, pushed = FALSE;

	p->pressed = -1;
	if ( i < 0 || i >= p->def.npart ) return;
	pt = &p->def.part[i];
	part_rect(p, pt, &r);
	was = pt->value;
	in = (BOOL)( p->held_in && rect_has(&r, ev->x, ev->y) );
	switch ( WM_PT_KIND(pt->type) ) {
	case AS_PARTS:
		if ( in ) pt->value = ( pt->value != 0 ) ? 0 : 1;
		break;
	case WM_PT_DROPPER:
	case WM_PT_SWATCH:
		if ( in && pt->answer != WM_ANS_NONE ) {
			pushed = TRUE;
			p->answer = pt->answer;
		}
		break;
	case MS_PARTS:
		if ( in ) {
			pushed = TRUE;
			if ( pt->answer != WM_ANS_NONE ) p->answer = pt->answer;
		}
		break;
	case WS_PARTS:
		if ( pt->count > 0 ) {
			k = pd_ws_at(pt, &r, ev->x, ev->y) + 1;
			if ( p->held_at > 0 && k == p->held_at ) {
				pt->value = ( pt->value == k && ( pt->type & P_NOSEL ) ) ? 0 : k;
			}
		} else if ( in ) {
			if ( pt->value != 0 && ( pt->type & P_NOSEL ) ) {
				pt->value = 0;
			} else {
				take_press(p, i);
			}
		}
		break;
	case TG_PARTS:
		tag_org(p, pt, &ox, &oy);
		if ( p->held_at > 0 && pd_tag_at(pt, ev->x - ox, ev->y - oy, NULL) == p->held_at
		  && pd_tag_show(pt, p->held_at) > 0 ) {
			pn_focus_first(p);
		}
		break;
	default:
		break;
	}
	p->held_at = 0;
	p->held_half = 0;
	p->held_knob = FALSE;
	wm_panel_draw(pid);
	knl_wmobj_part(pid, i, OB_E_RELEASE, ev);
	if ( pt->value != was || pushed ) {
		knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
	}
}

LOCAL BOOL pn_part_key( PANEL *p, INT pid, INT i, CONST T_WMEV *ev );

LOCAL void pn_key( PANEL *p, INT pid, CONST T_WMEV *ev )
{
	INT		i = p->focus, k;
	T_WMPART	*pt = ( i >= 0 && i < p->def.npart ) ? &p->def.part[i] : NULL;

	pn_lit = TRUE;
	(void)ts_get_mono(&pn_lit_at);
	if ( ( ev->mods & M_CTRL ) != 0 && !pn_busy(pid, i) ) {
		return;				/* Ctrl with a key: the program's command, not a letter */
	}
	if ( pt != NULL && !pn_takes_keys(p, pt) ) {
		/* a switch, a button, a selector or a volume chosen with Tab: worked from the keys */
		if ( pn_part_key(p, pid, i, ev) ) {
			return;
		}
		if ( ev->code != K_TAB && ev->code != K_ESC && ev->code != K_ENTER && ev->code != K_KPENTER ) {
			return;			/* no letters go into what is not a box */
		}
	}
	if ( pt != NULL && WM_PT_KIND(pt->type) == TB_PARTS && ( pt->type & P_JP )
	  && ( pn_busy(pid, i) || ( ev->code != K_TAB && ev->code != K_ENTER && ev->code != K_KPENTER
				  && ev->code != K_ESC ) )
	  && pn_conv_key(p, pid, i, ev->code, ev->mods) ) {
		wm_panel_draw(pid);
		knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
		return;
	}
	switch ( ev->code ) {
	case K_ESC:
		p->answer = WM_ANS_CANCEL;
		return;
	case K_TAB:
		pn_focus_next(p, ( ev->mods & M_SHIFT ) ? -1 : 1);
		wm_panel_draw(pid);
		return;
	case K_ENTER:
	case K_KPENTER:
		/* the button that answers is pressed */
		for ( k = 0; k < p->def.npart; k++ ) {
			T_WMPART	*b = &p->def.part[k];

			if ( WM_PT_KIND(b->type) == MS_PARTS && ( b->type & P_EMPHAS )
			  && !PART_GREY(b) && pn_shown(p, b) ) {
				if ( b->answer != WM_ANS_NONE ) p->answer = b->answer;
				knl_wmobj_part(pid, k, OB_E_PRESS, ev);
				knl_wmobj_part(pid, k, OB_E_RELEASE, ev);
				knl_wmobj_part(pid, k, OB_E_CHANGE, ev);
				return;
			}
		}
		break;
	default:
		break;
	}
	if ( pt != NULL && pn_box_key(pt, ev->code, ev->mods) ) {
		wm_panel_draw(pid);
		knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
	} else if ( pt != NULL ) {
		wm_panel_draw(pid);
	}
}

/*
 * The wheel over a list rolls it, as its knob would, a few rows a notch
 * (turned away from the person, up the list); the list's drawing keeps
 * the first row within it. Lists and the sheet go only up and down, so
 * the wheel across is let go, not taken for the upright one.
 */
#define WHEEL_ROWS	3

LOCAL void pn_wheel( PANEL *p, INT pid, CONST T_WMEV *ev )
{
	T_WMPART	*pt;
	T_DPRECT	r, v;
	INT		i, was, mx = 0;
	BOOL		in_view;

	if ( ev->dz == 0 || ev->code != HID_WHEEL_V || wm_num(LK_PD_WHEEL, 1) == 0 ) {
		return;
	}
	in_view = (BOOL)( pn_view(p, &v, &mx) && rect_has(&v, ev->x, ev->y) );
	for ( i = 0; i < p->def.npart; i++ ) {
		pt = &p->def.part[i];
		if ( WM_PT_KIND(pt->type) != SS_PARTS || !pn_shown(p, pt) ) {
			continue;
		}
		if ( part_scrolls(p, pt) && !in_view ) {
			continue;
		}
		part_rect(p, pt, &r);
		if ( !rect_has(&r, ev->x, ev->y) ) {
			continue;
		}
		was = pt->top;
		pt->top -= ev->dz * WHEEL_ROWS;
		if ( pt->rows > 0 && pt->top > pt->count - pt->rows + 1 ) {
			pt->top = pt->count - pt->rows + 1;	/* the last row at the foot */
		}
		if ( pt->top < 1 ) {
			pt->top = 1;
		}
		if ( pt->top != was ) {
			pn_draw_part(p, pid, i);
		}
		return;
	}
	/* anywhere else in a scrolling panel: its sheet, as many rows of a list a notch */
	if ( p->scr >= 0 && mx > 0 ) {
		pn_lock();
		was = p->sy;
		p->sy -= ev->dz * WHEEL_ROWS * list_rowh();
		pn_settle(p);
		pn_unlock();
		if ( p->sy != was ) {
			wm_panel_draw(pid);
		}
	}
}

LOCAL ER wm_panel_event_u( INT pid, CONST T_WMEV *ev, UINT *p_answer );

EXPORT ER wm_panel_event( INT pid, CONST T_WMEV *ev, UINT *p_answer )
{
	ER	res;

	pn_lock();
	res = wm_panel_event_u(pid, ev, p_answer);
	pn_unlock();
	return res;
}

EXPORT ER knl_pn_key_in( INT pid, CONST T_WMEV *ev, UINT imode, UINT *p_answer )
{
	ER	res;

	pn_lock();
	pn_kmode = imode;
	pn_kmode_on = TRUE;
	res = wm_panel_event_u(pid, ev, p_answer);
	pn_kmode_on = FALSE;
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_event_u( INT pid, CONST T_WMEV *ev, UINT *p_answer )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return E_ID;
	}
	if ( ev == NULL ) {
		return E_PAR;
	}
	if ( p->is_menu ) {
		return menu_event(pid, ev, p_answer);
	}
	if ( p_answer != NULL ) {
		*p_answer = WM_ANS_NONE;
	}
	/*
	 * A list this panel opened is given what comes after the press that
	 * opened it. The input's task hands every input to an open list before
	 * anything else (knl_pn_list_event), but a panel the desktop works
	 * reads its input from the desktop's queue, where what came while the
	 * desktop opened the list waits: that is the list's too.
	 */
	if ( ls_pid > 0 && ls_owner == pid && knl_pn_list_event_u(ev) ) {
		return E_OK;
	}
	if ( ev->wid != p->wid
	  && !( p->popup > 0 && ev->wid == p->owner_wid
	     && ( ev->type == HID_EV_KEY_DOWN || ev->type == HID_EV_KEY_UP ) ) ) {
		return E_OK;			/* another window's business */
	}
	switch ( ev->type ) {
	case HID_EV_BTN_DOWN:
		pn_press(p, pid, ev);
		break;
	case HID_EV_MOVE:
		pn_move(p, pid, ev);
		break;
	case HID_EV_BTN_UP:
		pn_release(p, pid, ev);
		break;
	case HID_EV_KEY_DOWN:
		pn_key(p, pid, ev);
		break;
	case HID_EV_WHEEL:
		pn_wheel(p, pid, ev);
		break;
	default:
		break;
	}
	if ( p_answer != NULL ) {
		*p_answer = p->answer;
	}
	if ( p->answer >= WM_ANS_ACT ) {
		p->answer = WM_ANS_NONE;	/* told once; the panel goes on */
	}
	return E_OK;
}

/* ---------------------------------------------------------------- operations */

/*
 * Who works the parts now: the process whose operation (knl_pn_operate)
 * is being done, read by what tells the notices (knl_wmobj_part) while
 * the panels' lock is held, as both are done under it; 0 and
 * OB_BY_PERSON for the person's input.
 */
LOCAL ID	pn_ope_pid = 0;
LOCAL UINT	pn_ope_how = OB_BY_PERSON;

EXPORT ID knl_pn_ope_by( UINT *p_how )
{
	BOOL	mine = (BOOL)( pn_owner == tk_get_tid() );

	if ( p_how != NULL ) {
		*p_how = mine ? pn_ope_how : OB_BY_PERSON;
	}
	return mine ? pn_ope_pid : 0;
}

EXPORT INT knl_pn_owner_wid( INT pid )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return 0;
	}
	return ( p->owner_wid > 0 ) ? p->owner_wid : p->wid;
}

EXPORT INT knl_pn_menu_root( INT pid )
{
	PANEL	*p = pn_of(pid);
	INT	n = 0;

	while ( p != NULL && p->is_menu && p->parent > 0 && n++ < 64 ) {
		pid = p->parent;
		p = pn_of(pid);
	}
	return ( p != NULL ) ? pid : 0;
}

/* Whether name k (1 up) of a part of several can be chosen */
LOCAL BOOL ope_name_ok( CONST T_WMPART *pt, INT k )
{
	return (BOOL)( k >= 1 && k <= pt->count && !name_off(pt, k) );
}

LOCAL ER ope_u( PANEL *p, INT pid, INT i, CONST T_OBWOPE *op, CONST UB *text, INT tlen, INT *p_cmd )
{
	T_WMPART	*pt = &p->def.part[i];
	T_WMEV		e;
	T_DPRECT	r;
	UINT		k = WM_PT_KIND(pt->type);
	INT		v;
	UD		now = 0;
	ER		er;

	if ( PART_GREY(pt) || ( !p->is_menu && !pn_shown(p, pt) ) ) {
		return E_OBJ;
	}
	if ( p->pressed == i ) {
		return E_BUSY;			/* the person holds it down: not taken from under the hand */
	}
	/* the press as the person's would come, over the part's middle */
	part_rect(p, pt, &r);
	knl_memset(&e, 0, sizeof(e));
	(void)ts_get_mono(&now);
	e.wid = p->wid;
	e.x = ( r.left + r.right ) / 2;
	e.y = ( r.top + r.bottom ) / 2;
	e.when = now;			/* ns, as the input has it */
	if ( p->is_menu ) {
		if ( op->op != OB_OPE_PUSH ) {
			return E_NOSPT;
		}
		/* a click on its row, as menu_event takes it */
		e.type = HID_EV_BTN_DOWN;
		take_press(p, i);
		knl_wmobj_part(pid, i, OB_E_PRESS, &e);
		e.type = HID_EV_BTN_UP;
		if ( pt->sub != 0 ) {
			menu_sub_keep(pid, i);		/* its list held open */
		} else if ( pt->num != 0 ) {
			p->cmd = pt->num;
			p->answer = WM_ANS_OK;
			if ( p_cmd != NULL ) *p_cmd = pt->num;
		}
		wm_panel_draw(pid);
		knl_wmobj_part(pid, i, OB_E_RELEASE, &e);
		return E_OK;
	}
	switch ( op->op ) {
	case OB_OPE_PUSH:
		if ( k == WM_PT_POPUP || k == SS_PARTS || k == VL_PARTS || k == TG_PARTS
		  || ( k == WS_PARTS && pt->count > 0 ) || k == TB_PARTS || k == XB_PARTS
		  || k == NB_PARTS || k == SB_PARTS || k == WM_PT_SVMAP || k == WM_PT_HUEBAR ) {
			return E_NOSPT;		/* what is chosen or typed there is said with the operation */
		}
		/* pressed and let go where it went down, as a click */
		e.type = HID_EV_BTN_DOWN;
		pn_press_part(p, pid, i, &e);
		e.type = HID_EV_BTN_UP;
		pn_release(p, pid, &e);
		return E_OK;
	case OB_OPE_CHOOSE:
		v = op->value;
		if ( ( k == SS_PARTS || k == WM_PT_POPUP || k == WS_PARTS ) && !ope_name_ok(pt, v) ) {
			return E_PAR;
		}
		if ( k == WS_PARTS && pt->count <= 0 ) {
			return E_NOSPT;
		}
		if ( k == TG_PARTS && v <= 0 ) {
			return E_PAR;
		}
		if ( k != SS_PARTS && k != WM_PT_POPUP && k != WS_PARTS && k != TG_PARTS && k != VL_PARTS
		  && k != WM_PT_SVMAP && k != WM_PT_HUEBAR ) {
			return E_NOSPT;
		}
		e.type = HID_EV_BTN_DOWN;
		knl_wmobj_part(pid, i, OB_E_PRESS, &e);
		er = knl_pn_set_state(pid, i, (CONST UB *)&v, (INT)sizeof(v));
		if ( k == TG_PARTS && er > E_OK ) {
			pn_focus_first(p);
		}
		wm_panel_draw(pid);
		e.type = HID_EV_BTN_UP;
		knl_wmobj_part(pid, i, OB_E_RELEASE, &e);
		if ( er > E_OK ) {
			knl_wmobj_part(pid, i, OB_E_CHANGE, &e);
		}
		return ( er < E_OK ) ? er : E_OK;
	case OB_OPE_TEXT:
		if ( k != TB_PARTS && k != XB_PARTS && k != NB_PARTS && k != SB_PARTS ) {
			return E_NOSPT;
		}
		er = knl_pn_set_state(pid, i, ( text != NULL ) ? text : (CONST UB *)"", tlen);
		wm_panel_draw(pid);
		if ( er > E_OK ) {
			knl_wmobj_part(pid, i, OB_E_CHANGE, &e);
		}
		return ( er < E_OK ) ? er : E_OK;
	default:
		return E_NOSPT;
	}
}

/*
 * A key to the part Tab chose that is not a box (design 11.34.2): Space
 * or Enter presses a switch or a push button, the arrows move what a
 * selector chooses (to the next name that can be chosen) and what a
 * volume is set to. It is worked as an operation is (ope_u, the body of
 * knl_pn_operate), so the part is drawn and its program told as a press
 * there would; it stays the person's (OB_BY_PERSON), since the person
 * pressed the key. Under the panels' lock. TRUE when the key was taken.
 */
LOCAL BOOL pn_part_key( PANEL *p, INT pid, INT i, CONST T_WMEV *ev )
{
	T_WMPART	*pt = &p->def.part[i];
	UINT		k = WM_PT_KIND(pt->type);
	T_OBWOPE	op;
	INT		d = 0, v, n;

	knl_memset(&op, 0, sizeof(op));
	if ( ev->code == K_SPACE || ev->code == K_ENTER || ev->code == K_KPENTER ) {
		if ( k == AS_PARTS || k == MS_PARTS || ( k == WS_PARTS && pt->count <= 0 ) ) {
			op.op = OB_OPE_PUSH;
			(void)ope_u(p, pid, i, &op, NULL, 0, NULL);
			return TRUE;
		}
		return (BOOL)( ev->code == K_SPACE );
	}
	if ( ev->code == K_UP || ev->code == K_LEFT ) d = -1;
	if ( ev->code == K_DOWN || ev->code == K_RIGHT ) d = 1;
	if ( d == 0 ) {
		return FALSE;
	}
	op.op = OB_OPE_CHOOSE;
	if ( k == VL_PARTS ) {
		INT	step = ( pt->hi - pt->lo ) / 20;

		if ( step < 1 ) step = 1;
		v = pt->value + d * step;
		if ( v < pt->lo ) v = pt->lo;
		if ( v > pt->hi ) v = pt->hi;
		op.value = v;
		(void)ope_u(p, pid, i, &op, NULL, 0, NULL);
		return TRUE;
	}
	if ( ( k == WS_PARTS && pt->count > 0 ) || k == SS_PARTS ) {
		v = pt->value;
		for ( n = 0; n < pt->count; n++ ) {
			v += d;
			if ( v < 1 || v > pt->count ) break;	/* at the end: it stays */
			if ( ope_name_ok(pt, v) ) {
				op.value = v;
				(void)ope_u(p, pid, i, &op, NULL, 0, NULL);
				break;
			}
		}
		return TRUE;
	}
	return FALSE;
}

IMPORT UW knl_ob_chg_serial( CONST TS_UUID *uuid );	/* peripheral_kernel/obj/obj.h */

EXPORT ER knl_pn_operate( INT pid, INT i, CONST T_OBWOPE *op, CONST UB *text, INT tlen, ID by, INT *p_cmd )
{
	return knl_pn_operate_if(pid, i, op, text, tlen, by, p_cmd, NULL, 0);
}

EXPORT ER knl_pn_operate_if( INT pid, INT i, CONST T_OBWOPE *op, CONST UB *text, INT tlen, ID by, INT *p_cmd,
			     CONST TS_UUID *u, UW serial )
{
	PANEL	*p;
	ER	er;

	if ( p_cmd != NULL ) {
		*p_cmd = 0;
	}
	if ( op == NULL || tlen < 0 ) {
		return E_PAR;
	}
	pn_lock();
	p = pn_of(pid);
	if ( p == NULL || i < 0 || i >= p->def.npart ) {
		pn_unlock();
		return E_NOEXS;
	}
	/*
	 * The serial looked at under the lock every change of a part's value
	 * is made under (the person's, an operation's, a program's write of
	 * record 3): what the writer read is what is worked, or nothing is
	 */
	if ( u != NULL && knl_ob_chg_serial(u) != serial ) {
		pn_unlock();
		return E_CTX;
	}
	pn_ope_pid = by;
	pn_ope_how = OB_BY_OPE;
	er = ope_u(p, pid, i, op, text, tlen, p_cmd);
	pn_ope_pid = 0;
	pn_ope_how = OB_BY_PERSON;
	pn_unlock();
	return er;
}

/* ---------------------------------------------------------------- the caret's blink */

EXPORT INT knl_pn_wait( void )
{
	INT	blink = wm_num(LK_BLINK, 0), i;
	UD	now = 0, due;

	if ( blink <= 0 ) return -1;
	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( p->used && !p->is_menu && p->focus >= 0 && p->wid == wm_focused() ) {
			(void)ts_get_mono(&now);
			due = pn_lit_at + (UD)blink * 1000000ULL;
			return ( due <= now ) ? 0 : (INT)( ( due - now ) / 1000000ULL ) + 1;
		}
	}
	return -1;
}

EXPORT void knl_pn_tick( void )
{
	INT	blink = wm_num(LK_BLINK, 0), i;
	UD	now = 0;
	BOOL	drew = FALSE;

	if ( blink <= 0 ) {
		pn_lit = TRUE;
		return;
	}
	(void)ts_get_mono(&now);
	if ( now - pn_lit_at < (UD)blink * 1000000ULL ) {
		return;
	}
	pn_lit_at = now;
	pn_lit = (BOOL)!pn_lit;
	/*
	 * Which box has the caret, and its drawing, under the panels' lock:
	 * a panel's parts are made, changed and let go of by other tasks (a
	 * program's, through its calls; a reader working a key), and a panel
	 * whose place is being taken again holds its parts only once the lock
	 * is let go. Only the window with the keys has a caret; what of it is
	 * drawn is told once the lock is let go.
	 */
	{
		INT		fwid = wm_focused();
		T_DPRECT	all, r;

		pn_lock();
		for ( i = 0; i < pn_n; i++ ) {
			PANEL		*p = pn_tab[i];
			INT		gid;
			UINT		k;

			if ( !p->used || p->is_menu || p->focus < 0 || p->focus >= p->def.npart
			  || p->def.part == NULL || p->wid != fwid || fwid <= 0 ) {
				continue;
			}
			k = WM_PT_KIND(p->def.part[p->focus].type);
			if ( k != TB_PARTS && k != XB_PARTS && k != NB_PARTS ) {
				continue;
			}
			gid = wm_gid(p->wid);
			if ( gid < 0 ) continue;
			draw_part_at(p, i + 1, gid, p->focus, 12, 0);
			part_rect(p, &p->def.part[p->focus], &r);
			if ( !drew ) {
				all = r;
			} else {
				if ( r.left < all.left ) all.left = r.left;
				if ( r.top < all.top ) all.top = r.top;
				if ( r.right > all.right ) all.right = r.right;
				if ( r.bottom > all.bottom ) all.bottom = r.bottom;
			}
			drew = TRUE;
		}
		pn_unlock();
		if ( drew ) {
			wm_damage(fwid, &all);
		}
	}
	if ( drew ) wm_update();
}

/* ---------------------------------------------------------------- what a part holds */

/*
 * A part's state as its record carries it (design 18.13): a box's
 * letters, the words of a label or a push button, the numbers of fields
 * along a line (an INT each), a selector's name chosen and the name in
 * use now (two INTs), anything else its value (an INT).
 */
LOCAL INT knl_pn_state_u( INT pid, INT i, UB *buf, INT max );

/* A panel of tags: the tags that can be seen (OB_WR_TAGS), at most max; 0 for a part of another kind */
EXPORT INT knl_pn_tags( INT pid, INT i, T_OBTAG *out, INT max )
{
	PANEL		*p;
	T_WMPART	*pt;
	INT		*num = NULL, n = 0, k;
	T_DPRECT	*r = NULL, *fr = NULL;
	BOOL		*off = NULL;
	INT		ox = 0, oy = 0;

	if ( max <= 0 ) {
		return 0;
	}
	/* room for max of them, outside the lock */
	num = (INT *)Kmalloc(sizeof(INT) * (SZ)max);
	r = (T_DPRECT *)Kmalloc(sizeof(T_DPRECT) * (SZ)max);
	fr = (T_DPRECT *)Kmalloc(sizeof(T_DPRECT) * (SZ)max);
	off = (BOOL *)Kmalloc(sizeof(BOOL) * (SZ)max);
	if ( num == NULL || r == NULL || fr == NULL || off == NULL ) {
		n = E_NOMEM;
		goto done;
	}
	pn_lock();
	p = pn_of(pid);
	if ( p == NULL || p->is_menu || i < 0 || i >= p->def.npart ) {
		pn_unlock();
		n = E_ID;
		goto done;
	}
	pt = &p->def.part[i];
	if ( WM_PT_KIND(pt->type) == TG_PARTS ) {
		n = pd_tag_list(pt, num, r, fr, off, max);
		tag_org(p, pt, &ox, &oy);
	}
	pn_unlock();
	/* in the work area, as the notices have it */
	for ( k = 0; k < n; k++ ) {
		out[k].num = num[k];
		out[k].left = r[k].left + ox;
		out[k].top = r[k].top + oy;
		out[k].right = r[k].right + ox;
		out[k].bottom = r[k].bottom + oy;
		out[k].fleft = fr[k].left + ox;
		out[k].ftop = fr[k].top + oy;
		out[k].fright = fr[k].right + ox;
		out[k].fbottom = fr[k].bottom + oy;
		out[k].flags = off[k] ? OB_TAG_OFF : 0;
	}
done:
	if ( num != NULL ) Kfree(num);
	if ( r != NULL ) Kfree(r);
	if ( fr != NULL ) Kfree(fr);
	if ( off != NULL ) Kfree(off);
	return n;
}

EXPORT INT knl_pn_state( INT pid, INT i, UB *buf, INT max )
{
	INT	res;

	pn_lock();
	res = knl_pn_state_u(pid, i, buf, max);
	pn_unlock();
	return res;
}

LOCAL INT knl_pn_state_u( INT pid, INT i, UB *buf, INT max )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	INT		n = 0, v[2], whole;
	UINT		k;
	CONST UB	*s;

	if ( p == NULL || i < 0 || i >= p->def.npart ) return E_ID;
	pt = &p->def.part[i];
	k = WM_PT_KIND(pt->type);
	if ( k == TB_PARTS || k == XB_PARTS || k == WM_PT_LABEL || k == MS_PARTS ) {
		/* words: as many bytes as they are whole, max of them copied */
		s = ( k == TB_PARTS || k == XB_PARTS ) ? WM_PT_TEXT_S(pt) : WM_PT_LABEL_S(pt);
		whole = tlen(s);
		n = ( whole > max ) ? max : whole;
		if ( n > 0 ) knl_memcpy(buf, s, n);
		return whole;
	} else if ( k == SB_PARTS ) {
		/* the value of every field, an INT each: the whole length answered, what fits copied */
		CONST T_WMSBF	*sb = WM_PT_SB(pt);
		INT		f, at = 0;

		for ( f = 0; sb != NULL && f < pt->sb_n; f++ ) {
			INT	x = sb[f].v, q;

			for ( q = 0; q < (INT)sizeof(INT) && at < max; q++, at++ ) buf[at] = ( (UB *)&x )[q];
		}
		return ( sb != NULL ) ? pt->sb_n * (INT)sizeof(INT) : 0;
	} else if ( k == WS_PARTS || k == SS_PARTS ) {
		v[0] = pt->value;
		v[1] = ( pt->count == 0 ) ? ( ( pt->type & P_NOW ) ? 1 : 0 ) : pt->now;
		n = ( max < (INT)sizeof(v) ) ? max : (INT)sizeof(v);
		knl_memcpy(buf, v, n);
	} else {
		n = ( max < (INT)sizeof(INT) ) ? max : (INT)sizeof(INT);
		knl_memcpy(buf, &pt->value, n);
	}
	return n;
}

LOCAL ER knl_pn_set_state_u( INT pid, INT i, CONST UB *buf, INT len );

/*
 * What a part was before it is written, to tell whether the write changed
 * anything drawn: the part whole, its words longer than their fields,
 * which part has the keys, and whether a conversion is under way in it
 * (its letters are committed by the write). knl_pn_set_state and
 * knl_pn_set_flags return 1 when the part changed and E_OK when it is as
 * it was, so that a program that writes again what a part already holds
 * -- a page read again every second, a window filled as it opens -- does
 * not have the panel drawn again and built. Long words that could not be
 * copied to compare count as changed.
 */
typedef struct {
	T_WMPART	part;
	UB		*lab, *key, *txt;	/* copies of the long words, NULL none */
	T_WMSBF		*sb;			/* a copy of the fields, sbn of them; NULL none */
	INT		sbn;
	BOOL		lost;			/* one could not be copied */
	INT		focus;
	BOOL		conv;
	BOOL		ok;
} PNWAS;

LOCAL UB *was_dup( CONST UB *s, BOOL *p_lost )
{
	UB	*d;
	INT	n;

	if ( s == NULL ) {
		return NULL;
	}
	n = tlen(s);
	d = bytes_dup(s, (SZ)n, (SZ)n + 1);
	if ( d == NULL ) *p_lost = TRUE;
	return d;
}

LOCAL void pn_was_take( INT pid, INT i, PNWAS *w )
{
	PANEL		*p = pn_of(pid);
	T_WMLONG	*l;

	w->lab = w->key = w->txt = NULL;
	w->sb = NULL;
	w->sbn = 0;
	w->lost = FALSE;
	w->ok = (BOOL)( p != NULL && i >= 0 && i < p->def.npart );
	if ( !w->ok ) {
		return;
	}
	knl_memcpy(&w->part, &p->def.part[i], sizeof(w->part));
	l = p->def.part[i].lng;
	if ( l != NULL ) {
		w->lab = was_dup(l->label, &w->lost);
		w->key = was_dup(l->key, &w->lost);
		w->txt = was_dup(l->text, &w->lost);
		if ( l->sb != NULL && l->sbroom > 0 ) {
			w->sb = (T_WMSBF *)bytes_dup((CONST UB *)l->sb, sizeof(T_WMSBF) * (SZ)l->sbroom,
						     sizeof(T_WMSBF) * (SZ)l->sbroom + 1);	/* bytes_dup ends it with a nought */
			if ( w->sb == NULL ) w->lost = TRUE;
			else w->sbn = l->sbroom;
		}
	}
	w->focus = p->focus;
	w->conv = (BOOL)( pn_conv_pid == pid && pn_conv_i == i );
}

/* Whether two long words are the same: both none, or the same bytes */
LOCAL BOOL was_same( CONST UB *a, CONST UB *b )
{
	INT	k;

	if ( a == NULL || b == NULL ) {
		return (BOOL)( a == b );
	}
	for ( k = 0; a[k] != 0 && a[k] == b[k]; k++ ) ;
	return (BOOL)( a[k] == b[k] );
}

/* Whether two tables of n fields hold the same */
LOCAL BOOL sb_same( CONST T_WMSBF *a, CONST T_WMSBF *b, INT n )
{
	INT	k;

	for ( k = 0; k < n; k++ ) {
		if ( a[k].v != b[k].v || a[k].w != b[k].w || a[k].lo != b[k].lo || a[k].hi != b[k].hi
		  || a[k].pool != b[k].pool || a[k].f != b[k].f ) return FALSE;
	}
	return TRUE;
}

LOCAL ER pn_was_res( INT pid, INT i, PNWAS *w, ER res )
{
	PANEL		*p = pn_of(pid);
	CONST UB	*a, *b;
	T_WMLONG	*l;
	SZ		k, at = (SZ)( (UB *)&w->part.lng - (UB *)&w->part );
	BOOL		same = TRUE;

	if ( res >= E_OK ) {
		if ( !w->ok || p == NULL || w->conv || p->focus != w->focus || w->lost ) {
			same = FALSE;
		} else {
			a = (CONST UB *)&w->part;
			b = (CONST UB *)&p->def.part[i];
			for ( k = 0; k < (SZ)sizeof(w->part) && same; k++ ) {
				/* the long words compared by what they say, not where they are */
				if ( k >= at && k < at + (SZ)sizeof(w->part.lng) ) continue;
				if ( a[k] != b[k] ) same = FALSE;
			}
			l = p->def.part[i].lng;
			if ( same && !( was_same(w->lab, ( l != NULL ) ? l->label : NULL )
				     && was_same(w->key, ( l != NULL ) ? l->key : NULL )
				     && was_same(w->txt, ( l != NULL ) ? l->text : NULL ) ) ) {
				same = FALSE;
			}
			/* the fields compared by what they hold */
			if ( same ) {
				INT	nb = WM_PT_SBROOM(&p->def.part[i]);

				if ( nb != w->sbn || !sb_same(w->sb, l->sb, nb) ) {
					same = FALSE;
				}
			}
		}
	}
	if ( w->lab != NULL ) Kfree(w->lab);
	if ( w->key != NULL ) Kfree(w->key);
	if ( w->txt != NULL ) Kfree(w->txt);
	if ( w->sb != NULL ) Kfree(w->sb);
	if ( res < E_OK ) {
		return res;
	}
	return same ? E_OK : 1;
}

EXPORT ER knl_pn_set_state( INT pid, INT i, CONST UB *buf, INT len )
{
	PNWAS	was;
	ER	res;

	pn_lock();
	pn_was_take(pid, i, &was);
	res = knl_pn_set_state_u(pid, i, buf, len);
	res = pn_was_res(pid, i, &was, res);
	pn_unlock();
	return res;
}

LOCAL ER knl_pn_set_state_u( INT pid, INT i, CONST UB *buf, INT len )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	UINT		k;
	INT		n, v[3];

	if ( p == NULL || i < 0 || i >= p->def.npart ) return E_ID;
	pt = &p->def.part[i];
	k = WM_PT_KIND(pt->type);
	if ( k == WM_PT_SWATCH && len >= (INT)sizeof(INT) ) {
		/* a swatch: the colour it shows, and with a second INT whether it is marked as chosen */
		knl_memcpy(v, buf, ( len >= 2 * (INT)sizeof(INT) ) ? 2 * (INT)sizeof(INT) : (INT)sizeof(INT));
		pt->colour = (UW)v[0] & 0x00FFFFFFU;
		if ( len >= 2 * (INT)sizeof(INT) ) {
			pt->value = ( v[1] != 0 ) ? 1 : 0;
		}
		return E_OK;
	}
	if ( k == VL_PARTS && len >= (INT)sizeof(v) ) {
		/* a volume: its value and the two ends it runs between */
		knl_memcpy(v, buf, sizeof(v));
		pt->lo = v[1];
		pt->hi = v[2];
		pt->value = v[0];
		vl_follow(p, pt);
		return E_OK;
	}
	if ( k == TB_PARTS || k == XB_PARTS || k == WM_PT_LABEL || k == MS_PARTS || k == WM_PT_ICON ) {
		BOOL	box = (BOOL)( k == TB_PARTS || k == XB_PARTS );
		/*
		 * a box that has the keys with all of its letters chosen, as one
		 * has when the panel comes up, keeps the letters it is given chosen
		 */
		BOOL	whole = (BOOL)( k == TB_PARTS && p->focus == i && pt->sb_at == 0
				     && pt->caret == tlen(WM_PT_TEXT_S(pt)) );
		ER	er;

		for ( n = 0; n < len && buf[n] != 0; n++ ) ;	/* the words, to a nought in them */
		if ( k == WM_PT_ICON ) {
			/* an object's UUID: no more than the field */
			n = ( n < WM_LABEL_MAX - 1 ) ? n : WM_LABEL_MAX - 1;
			knl_memcpy(pt->label, buf, n);
			pt->label[n] = 0;
			icon_load(pt->label);	/* read now, in the caller's task: drawing only shows it */
			return E_OK;
		}
		/* as long as they are; E_NOMEM leaves the part as it was */
		er = box ? wm_part_set_text(pt, buf, n) : wm_part_set_label(pt, buf, n);
		if ( er < E_OK ) {
			return er;
		}
		if ( box ) {
			pt->caret = n;
			pt->sb_at = whole ? 0 : -1;
			if ( pn_conv_pid == pid && pn_conv_i == i ) pn_commit();
		}
		return E_OK;
	}
	if ( k == SB_PARTS ) {
		if ( len <= 0 ) {
			pt->type |= P_BLANK;
			return E_OK;
		}
		/* a value for each field, as many as the record has */
		{
			T_WMSBF	*sb;
			INT	f;

			n = len / (INT)sizeof(INT);
			sb = wm_part_sb_room(pt, ( n > pt->sb_n ) ? n : pt->sb_n);
			if ( sb == NULL ) return E_NOMEM;
			for ( f = 0; f < n; f++ ) knl_memcpy(&sb[f].v, buf + f * (INT)sizeof(INT), sizeof(INT));
		}
		pt->type &= ~P_BLANK;
		return E_OK;
	}
	if ( len < (INT)sizeof(INT) ) return E_PAR;
	if ( k == TG_PARTS && len > 2 * (INT)sizeof(INT) ) {
		/* the tags that cannot be chosen: the bits after the first INT, as many words as the record has */
		UW	*w = (UW *)Kmalloc((SZ)( len / (INT)sizeof(INT) - 1 ) * sizeof(UW));
		ER	er;

		if ( w == NULL ) return E_NOMEM;
		knl_memcpy(w, buf + sizeof(INT), (SZ)( len / (INT)sizeof(INT) - 1 ) * sizeof(UW));
		er = pd_names_set_off(pt, w, len / (INT)sizeof(INT) - 1);
		Kfree(w);
		if ( er < E_OK ) return er;
	}
	knl_memcpy(v, buf, ( len >= 2 * (INT)sizeof(INT) ) ? 2 * (INT)sizeof(INT) : (INT)sizeof(INT));
	if ( k == TG_PARTS ) {
		/* with a second INT, the tags that cannot be chosen: a bit each from bit 0 for tag 1 */
		if ( len == 2 * (INT)sizeof(INT) ) {
			UW	w = (UW)v[1];

			if ( pd_names_set_off(pt, &w, 1) < E_OK ) return E_NOMEM;
		}
		/* a sheet no tag names -- a page opened from another -- is shown as well */
		if ( pd_tag_show(pt, v[0]) < 0 ) pt->value = v[0];
		pn_focus_first(p);
		return E_OK;
	}
	pt->value = v[0];
	if ( ( k == WS_PARTS || k == SS_PARTS ) && len >= 2 * (INT)sizeof(INT) ) {
		if ( pt->count == 0 ) {
			pt->type = ( v[1] != 0 ) ? ( pt->type | P_NOW ) : ( pt->type & ~P_NOW );
		} else {
			pt->now = v[1];
		}
	}
	if ( k == WS_PARTS && pt->count == 0 && v[0] != 0 ) {
		take_press(p, i);
	}
	if ( k == SS_PARTS && pt->value > 0 ) {
		if ( pt->value < pt->top ) pt->top = pt->value;
		if ( pt->rows > 0 && pt->value >= pt->top + pt->rows ) pt->top = pt->value - pt->rows + 1;
	}
	if ( k == VL_PARTS ) vl_follow(p, pt);
	return E_OK;
}

EXPORT ER knl_pn_defid( INT pid, TS_UUID *box, INT *p_num, ID *p_owner )
{
	PANEL	*p;
	ER	er = E_ID;

	pn_lock();
	p = pn_of(pid);
	if ( p != NULL ) {
		if ( box != NULL ) *box = p->def.box;
		if ( p_num != NULL ) *p_num = p->def.defnum;
		if ( p_owner != NULL ) *p_owner = p->def.owner;
		er = E_OK;
	}
	pn_unlock();
	return er;
}

EXPORT ER knl_pn_menu_from( INT pid, INT *p_parent, INT *p_row )
{
	PANEL	*p;
	ER	er = E_ID;

	pn_lock();
	p = pn_of(pid);
	if ( p != NULL ) {
		er = p->is_menu ? E_OK : E_OBJ;
		if ( p_parent != NULL ) *p_parent = ( p->is_menu && p->parent > 0 ) ? p->parent : 0;
		if ( p_row != NULL ) *p_row = ( p->is_menu && p->parent > 0 ) ? p->at_row : -1;
	}
	pn_unlock();
	return er;
}

EXPORT ER knl_pn_ident( INT pid, INT i, T_WMIDENT **p_id, INT *p_sheet )
{
	PANEL		*p;
	CONST T_WMIDENT	*id;
	T_WMIDENT	*c = NULL;
	ER		er = E_OK;

	if ( p_id != NULL ) *p_id = NULL;
	pn_lock();
	p = pn_of(pid);
	if ( p == NULL ) {
		er = E_ID;
	} else if ( i < 0 || i >= p->def.npart ) {
		er = E_PAR;
	} else {
		if ( p_sheet != NULL ) *p_sheet = p->def.part[i].sheet;
		id = WM_PT_ID(&p->def.part[i]);
		if ( p_id != NULL && id != NULL ) {
			SZ	n = (SZ)s_len(id->code);

			c = (T_WMIDENT *)Kmalloc(sizeof(T_WMIDENT) + n + 1);
			if ( c == NULL ) {
				er = E_NOMEM;
			} else {
				knl_memcpy(c, id, sizeof(T_WMIDENT) + n + 1);
				*p_id = c;
			}
		}
	}
	pn_unlock();
	return er;
}

EXPORT ER knl_pn_set_key( INT pid, INT i, CONST UB *key, INT n )
{
	PANEL	*p;
	ER	er = E_ID;

	pn_lock();
	p = pn_of(pid);
	if ( p != NULL && ( i < 0 || i >= p->def.npart || p->is_menu ) ) {
		er = E_PAR;
	} else if ( p != NULL ) {
		er = wm_part_set_ident(&p->def.part[i], NULL, key, n, 0, 0);
	}
	pn_unlock();
	return er;
}

/* Whether a part can be worked and is shown, and has the keys: OB_WP_SHOWN, OB_WP_OFF, OB_WP_FOCUS */
EXPORT UINT knl_pn_flags( INT pid, INT i )
{
	PANEL	*p;
	UINT	f = 0;

	pn_lock();
	p = pn_of(pid);
	if ( p != NULL && i >= 0 && i < p->def.npart ) {
		if ( pn_shown(p, &p->def.part[i]) ) f |= OB_WP_SHOWN;
		if ( p->def.part[i].type & P_DISABLE ) f |= OB_WP_OFF;
		if ( p->focus == i ) f |= OB_WP_FOCUS;
	}
	pn_unlock();
	return f;
}

LOCAL ER knl_pn_set_flags_u( INT pid, INT i, UINT f );

EXPORT ER knl_pn_set_flags( INT pid, INT i, UINT f )
{
	PNWAS	was;
	ER	res;

	pn_lock();
	pn_was_take(pid, i, &was);
	res = knl_pn_set_flags_u(pid, i, f);
	res = pn_was_res(pid, i, &was, res);
	pn_unlock();
	return res;
}

LOCAL ER knl_pn_set_flags_u( INT pid, INT i, UINT f )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;

	if ( p == NULL || i < 0 || i >= p->def.npart ) return E_ID;
	pt = &p->def.part[i];
	/*
	 * Shown or not changes only when asked to be other than it reads:
	 * a part of a sheet not shown now reads as not shown, and writing
	 * that back with only OB_WP_OFF changed is not to hide it for good.
	 */
	if ( ( f ^ knl_pn_flags(pid, i) ) & OB_WP_SHOWN ) {
		pt->type = ( f & OB_WP_SHOWN ) ? ( pt->type & ~P_GONE ) : ( pt->type | P_GONE );
	}
	pt->type = ( f & OB_WP_OFF ) ? ( pt->type | P_DISABLE ) : ( pt->type & ~P_DISABLE );
	if ( p->focus == i && !pn_takes_tab(p, pt) ) pn_focus_first(p);
	/*
	 * The program gives the box the keys, as a press on it would: what
	 * is typed next goes on after what it holds. Written without the
	 * flag, the keys stay where they are (the flags are read and written
	 * back to change the others).
	 */
	if ( ( f & OB_WP_FOCUS ) != 0 && p->focus != i && pn_takes_keys(p, pt) ) {
		pn_focus(p, i, FALSE);
		if ( WM_PT_KIND(pt->type) == TB_PARTS || WM_PT_KIND(pt->type) == XB_PARTS ) {
			pt->caret = tlen(tx(pt));
			pt->sb_at = -1;
		}
	}
	if ( ls_owner == pid && ls_part == i && ( PART_GREY(pt) || !pn_shown(p, pt) ) ) {
		pop_close(TRUE);
	}
	return E_OK;
}

/*
 * The names a selector shows, each ending in a nought: how many bytes,
 * copied for the caller under the lock, so that what it reads is the
 * names of one moment however long they are.
 */
LOCAL INT knl_pn_names_u( INT pid, INT i, UB **p_buf );

EXPORT INT knl_pn_names( INT pid, INT i, UB **p_buf )
{
	INT	res;

	pn_lock();
	res = knl_pn_names_u(pid, i, p_buf);
	pn_unlock();
	return res;
}

LOCAL INT knl_pn_names_u( INT pid, INT i, UB **p_buf )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	UB		*b;
	INT		n;

	if ( p_buf == NULL ) return E_PAR;
	*p_buf = NULL;
	if ( p == NULL || i < 0 || i >= p->def.npart ) return E_ID;
	pt = &p->def.part[i];
	n = pd_names_len(pt, pt->count);
	if ( n <= 0 ) return 0;
	b = (UB *)Kmalloc((SZ)n);
	if ( b == NULL ) return E_NOMEM;
	knl_memcpy(b, pt->names->b, n);
	*p_buf = b;
	return n;
}

/*
 * The names a selector shows, or a list's, set anew. names holds count
 * names, each ending in a nought, as many as the program has: they go
 * into a block of the part's own made for them, and the block they
 * replace is let go. No other part's names move, and when there is not
 * the memory for the new block the part keeps the names it had.
 */
LOCAL ER knl_pn_set_names_u( INT pid, INT i, CONST UB *names, INT len );

EXPORT ER knl_pn_set_names( INT pid, INT i, CONST UB *names, INT len )
{
	ER	res;

	pn_lock();
	res = knl_pn_set_names_u(pid, i, names, len);
	pn_unlock();
	return res;
}

LOCAL ER knl_pn_set_names_u( INT pid, INT i, CONST UB *names, INT len )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	T_WMNAMES	*nb = NULL;
	INT		k, count = 0;

	if ( p == NULL || i < 0 || i >= p->def.npart ) return E_ID;
	if ( len < 0 || ( names == NULL && len > 0 ) ) return E_PAR;
	pt = &p->def.part[i];
	for ( k = 0; k < len; k++ ) {
		if ( names[k] == 0 ) count++;
	}
	/*
	 * the names it has already, written again (a program that reads
	 * what it shows every second and sets it each time): nothing
	 * changes, and a list opened from the part stays open
	 */
	if ( pt->count == count && count > 0 && pd_names_len(pt, count) == len ) {
		for ( k = 0; k < len && pt->names->b[k] == names[k]; k++ ) ;
		if ( k == len ) return E_OK;
	}
	if ( len > 0 ) {
		nb = pd_names_new(len);
		if ( nb == NULL ) return E_NOMEM;
		knl_memcpy(nb->b, names, len);
		nb->b[len] = 0;
		nb->len = len;
	}
	if ( ls_owner == pid && ls_part == i ) {
		pop_close(TRUE);		/* the list shows names no longer the part's */
	}
	pd_names_free(pt->names);
	pt->names = nb;
	pt->count = count;
	return E_OK;
}

LOCAL ER wm_panel_get_u( INT pid, INT num, INT *p_value );

EXPORT ER wm_panel_get( INT pid, INT num, INT *p_value )
{
	ER	res;

	pn_lock();
	res = wm_panel_get_u(pid, num, p_value);
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_get_u( INT pid, INT num, INT *p_value )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;

	if ( p == NULL ) {
		return E_ID;
	}
	pt = part_of(p, num);
	if ( pt == NULL ) {
		return E_NOEXS;
	}
	if ( p_value != NULL ) {
		*p_value = pt->value;
	}

	return E_OK;
}

LOCAL ER wm_panel_set_u( INT pid, INT num, INT value );

EXPORT ER wm_panel_set( INT pid, INT num, INT value )
{
	ER	res;

	pn_lock();
	res = wm_panel_set_u(pid, num, value);
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_set_u( INT pid, INT num, INT value )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;

	if ( p == NULL ) {
		return E_ID;
	}
	pt = part_of(p, num);
	if ( pt == NULL ) {
		return E_NOEXS;
	}
	pt->value = value;

	return E_OK;
}

EXPORT ER wm_panel_show( INT pid, INT num, BOOL shown )
{
	PANEL		*p;
	T_WMPART	*pt;
	ER		er = E_NOEXS;

	pn_lock();
	p = pn_of(pid);
	if ( p == NULL ) {
		er = E_ID;
	} else if ( ( pt = part_of(p, num) ) != NULL ) {
		pt->type = shown ? ( pt->type & ~P_GONE ) : ( pt->type | P_GONE );
		if ( p->focus < 0 || ( p->def.part[p->focus].type & P_GONE ) != 0 ) {
			pn_focus_first(p);
		}
		er = E_OK;
	}
	pn_unlock();

	return er;
}

LOCAL ER wm_panel_part_screen_u( INT pid, INT num, T_DPRECT *out )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	T_WMWIN		w;
	T_DPRECT	r;

	if ( p == NULL ) {
		return E_ID;
	}
	pt = part_of(p, num);
	if ( pt == NULL || wm_ref(p->wid, &w) < E_OK ) {
		return E_NOEXS;
	}
	part_rect(p, pt, &r);
	out->left = w.work.left + r.left;
	out->top = w.work.top + r.top;
	out->right = w.work.left + r.right;
	out->bottom = w.work.top + r.bottom;

	return E_OK;
}

EXPORT ER wm_panel_part_screen( INT pid, INT num, T_DPRECT *out )
{
	ER	er;

	pn_lock();
	er = wm_panel_part_screen_u(pid, num, out);
	pn_unlock();
	return er;
}

EXPORT ER wm_panel_set_colour( INT pid, INT num, UW colour )
{
	PANEL		*p;
	T_WMPART	*pt;
	ER		er = E_NOEXS;

	pn_lock();
	p = pn_of(pid);
	if ( p == NULL ) {
		er = E_ID;
	} else if ( ( pt = part_of(p, num) ) != NULL ) {
		pt->colour = colour & 0x00FFFFFFU;
		er = E_OK;
	}
	pn_unlock();

	return er;
}

EXPORT ER wm_panel_colour( INT pid, INT num, UW *p_colour )
{
	PANEL		*p;
	T_WMPART	*pt;
	ER		er = E_NOEXS;

	pn_lock();
	p = pn_of(pid);
	if ( p == NULL ) {
		er = E_ID;
	} else if ( ( pt = part_of(p, num) ) != NULL ) {
		if ( p_colour != NULL ) {
			*p_colour = pt->colour;
		}
		er = E_OK;
	}
	pn_unlock();

	return er;
}

/* ---------------------------------------------------------------- menus */

/* ---------------------------------------------------------------- menus */

/*
 * The measures of a menu, from the size of its letters in the look
 * table: a row is the size and a quarter more; the name's base line is
 * an eighth of the size up from the row's foot; a mark is three
 * quarters of the size wide and a third of it high; the indent that
 * makes room for a mark is the size and an eighth; a list's body has a
 * quarter of the size and two more of padding at either side, none
 * above and below; and a list is framed in one line and throws a shadow
 * four wide to the right and below.
 */
#define MN_FRAME	1
#define MN_SHADOW	4

LOCAL void mn_metrics( MNMET *m )
{
	INT	size = (INT)wm_num(WM_LOOK_MENU_H, 16);

	if ( size < 8 ) {
		size = 16;
	}
	m->cw = size;
	m->ch = size;
	m->row = size + size / 4;
	m->base = m->row - size / 8;
	m->ind_h = size / 3;
	m->ind_w = size * 3 / 4;
	m->indent = size + size / 8;
	m->vpad = 0;
	m->hpad = size / 4 + 2;
}

/* The face the lists are written in, at the menus' size */
LOCAL ID mn_font( void )
{
	ID	fid = fn_system();

	if ( fid > 0 ) {
		fn_set_size(fid, (INT)wm_num(WM_LOOK_MENU_H, 16));
	}

	return fid;
}

LOCAL BOOL mn_is_rule( CONST T_WMITEM *it )
{
	return (BOOL)( it->cmd == 0 && it->sub == 0 && it->label[0] == 0 );
}

/*
 * A menu read out of the data box, size bytes: an item's whole words are
 * read only where they lie after its items and end inside its bytes; any
 * other place is not followed, the field's head shown instead
 */
LOCAL BOOL mn_words_in( CONST T_WMMENU *def, SZ size, UINT off )
{
	CONST UB	*b = (CONST UB *)def;
	SZ		k;

	if ( off < (UINT)WM_MENU_SIZE(def->nitem) || (SZ)off >= size ) {
		return FALSE;
	}
	for ( k = off; k < size; k++ ) {
		if ( b[k] == 0 ) return TRUE;
	}
	return FALSE;
}

LOCAL void mn_words_keep( T_WMMENU *def, SZ size )
{
	INT	i;

	for ( i = 0; i < def->nitem; i++ ) {
		T_WMITEM	*it = &def->item[i];

		if ( it->llabel != 0 && !mn_words_in(def, size, it->llabel) ) it->llabel = 0;
		if ( it->lkey != 0 && !mn_words_in(def, size, it->lkey) ) it->lkey = 0;
		if ( it->lcode != 0 && !mn_words_in(def, size, it->lcode) ) it->lcode = 0;
		it->label[WM_LABEL_MAX - 1] = 0;
		it->key[WM_KEY_MAX - 1] = 0;
	}
}

EXPORT INT knl_mn_list_get( INT num, ID owner, T_WMMENU **p_def )
{
	T_WMMENU	*def;
	INT		size;

	*p_def = NULL;
	size = db_size(DB_MENU, num, owner);
	if ( size < (INT)sizeof(T_WMMENU) ) {
		return E_NOEXS;
	}
	def = (T_WMMENU *)Kmalloc((SZ)size);
	if ( def == NULL ) {
		return E_NOMEM;
	}
	if ( db_get(DB_MENU, num, owner, def, (SZ)size) < 0
	  || def->nitem <= 0 || (SZ)size < (SZ)WM_MENU_SIZE(def->nitem) ) {
		Kfree(def);
		return E_NOEXS;
	}
	mn_words_keep(def, (SZ)size);
	def->owner = owner;
	*p_def = def;
	return size;
}

/*
 * How wide a list's body is: its widest name, and room for the key
 * letters a name carries, and for a mark when any name in the list is
 * set.
 */
LOCAL INT mn_body_width( CONST T_WMMENU *def, CONST MNMET *m, BOOL *p_marks )
{
	ID	fid = mn_font();
	INT	i, wide = 0;
	BOOL	marks = FALSE;

	for ( i = 0; i < def->nitem; i++ ) {
		CONST T_WMITEM	*it = &def->item[i];
		INT		w;

		if ( mn_is_rule(it) ) {
			continue;
		}
		w = ( fid > 0 ) ? fn_width(fid, WM_ITEM_LABEL(def, it)) : 8 * m->cw;
		if ( it->key[0] != 0 ) {
			w += m->cw + ( ( fid > 0 ) ? fn_width(fid, WM_ITEM_KEY(def, it)) : 2 * m->cw );
		}
		if ( it->tick ) {
			marks = TRUE;
		}
		if ( w > wide ) {
			wide = w;
		}
	}
	if ( marks ) {
		wide += m->indent;
	}
	*p_marks = marks;

	return wide;
}

/* The screen's size, which a list is kept inside, shadow and all */
LOCAL void mn_screen( INT *p_w, INT *p_h )
{
	T_DISPSPEC	spec;
	INT		x, y;

	*p_w = 1280;
	*p_h = 800;
	if ( ts_disp_ref(&spec) >= E_OK ) {
		/* the main screen, in the view the windows are laid in */
		if ( ts_disp_screen(0, &x, &y, p_w, p_h) < E_OK ) {
			*p_w = (INT)( ( spec.view_w > 0 ) ? spec.view_w : spec.width );
			*p_h = (INT)( ( spec.view_h > 0 ) ? spec.view_h : spec.height );
		}
	}
}

/* A list's body moved back onto the screen, frame, padding and shadow */
LOCAL void mn_keep_on( T_DPRECT *b, CONST MNMET *m )
{
	INT		d;
	INT		gx = MN_FRAME + m->hpad, gy = MN_FRAME + m->vpad;
	T_DPRECT	on;

	/* on the screen where it opens, not across two */
	wm_screen_at(( b->left + b->right ) / 2, ( b->top + b->bottom ) / 2, &on);
	d = on.right - ( b->right + gx + MN_SHADOW );
	if ( d < 0 ) { b->left += d;  b->right += d; }
	d = on.bottom - ( b->bottom + gy + MN_SHADOW );
	if ( d < 0 ) { b->top += d;  b->bottom += d; }
	d = on.left - ( b->left - gx );
	if ( d > 0 ) { b->left += d;  b->right += d; }
	d = on.top - ( b->top - gy );
	if ( d > 0 ) { b->top += d;  b->bottom += d; }
}

/*
 * How a list of n rows is laid: as many rows to a column as the screen
 * has room for, and as many columns side by side as that takes.
 */
LOCAL void mn_columns( INT n, CONST MNMET *m, INT *p_rows, INT *p_cols )
{
	INT	sw, sh, fit;

	mn_screen(&sw, &sh);
	fit = ( sh - 2 * ( MN_FRAME + m->vpad ) - MN_SHADOW ) / m->row;
	if ( fit < 1 ) fit = 1;
	if ( n < 1 ) n = 1;
	*p_rows = ( n < fit ) ? n : fit;
	*p_cols = ( n + *p_rows - 1 ) / *p_rows;
}

/*
 * A list opened, its body at a place on the screen: a popup window of
 * its own as large as its frame and its shadow, so that it stands over
 * every window and reaches past the one it was opened from. Its rows
 * are the parts of a panel in that window, one to a row across the
 * body and the padding either side, which is the part a press lands on
 * and the part that is inverted. A list taller than the screen is in
 * columns, as many rows to each as the body is high (mn_columns).
 */
LOCAL INT mn_open_body( INT owner, CONST T_WMMENU *def, CONST T_DPRECT *body,
			CONST MNMET *m, BOOL marks )
{
	T_WMPANEL	*pn;
	PANEL		*p;
	T_DPRECT	o;
	INT		i, n = 0, pid, pop, gx, gy, rows, cols, colw;

	gx = MN_FRAME + m->hpad;
	gy = MN_FRAME + m->vpad;
	o.left   = body->left - gx;
	o.top    = body->top - gy;
	o.right  = body->right + gx + MN_SHADOW;
	o.bottom = body->bottom + gy + MN_SHADOW;
	pop = wm_open(&o, WM_ATTR_POPUP | WM_ATTR_MENU, NULL);
	if ( pop < 0 ) {
		return pop;
	}
	/* a row for every item the menu has */
	pn = wm_panel_new(( def->nitem > 0 ) ? def->nitem : 0);
	if ( pn == NULL ) {
		wm_close(pop);
		return E_NOMEM;
	}
	pn->num   = def->num;
	pn->owner = def->owner;
	pn->kind  = WM_PNL_PLAIN;
	pn->r.left   = 0;
	pn->r.top    = 0;
	pn->r.right  = ( o.right - o.left ) - MN_SHADOW;
	pn->r.bottom = ( o.bottom - o.top ) - MN_SHADOW;
	rows = ( body->bottom - body->top ) / m->row;
	if ( rows < 1 ) rows = 1;
	cols = ( def->nitem + rows - 1 ) / rows;
	if ( cols < 1 ) cols = 1;
	colw = ( body->right - body->left ) / cols;

	for ( i = 0; i < def->nitem; i++ ) {
		T_WMPART	*pt = &pn->part[n];
		CONST T_WMITEM	*it = &def->item[i];
		INT		c = i / rows;

		pt->type   = mn_is_rule(it) ? WM_PT_LABEL : WM_PT_BUTTON;
		if ( it->grey ) {
			pt->type |= P_DISABLE;
		}
		if ( it->now ) {
			pt->type |= P_NOW;
		}
		pt->num    = it->cmd;
		pt->sub    = it->sub;
		pt->answer = WM_ANS_OK;
		pt->value  = it->tick ? 1 : 0;
		pt->group  = marks ? 1 : 0;	/* the list keeps room for marks */
		pt->r.left   = ( c == 0 ) ? MN_FRAME : gx + c * colw;
		pt->r.top    = gy + ( i % rows ) * m->row;
		pt->r.right  = ( c == cols - 1 ) ? pn->r.right - MN_FRAME : gx + ( c + 1 ) * colw;
		pt->r.bottom = pt->r.top + m->row;
		/* the words whole: a row is never shown with its words cut short */
		n++;
		pn->npart = n;
		if ( wm_part_set_label(pt, WM_ITEM_LABEL(def, it), -1) < E_OK
		  || wm_part_set_key(pt, WM_ITEM_KEY(def, it), -1) < E_OK ) {
			pn->lost = TRUE;
		}
		/* the item it is, as its definition names it, for a script */
		if ( it->lcode != 0 && wm_part_set_ident(pt, &it->def, WM_ITEM_CODE(def, it), -1,
							  it->value, it->inlist) < E_OK ) {
			pn->lost = TRUE;
		}
	}
	pn->npart = n;
	pid = wm_panel_open(pop, pn);
	wm_panel_free(pn);
	if ( pid < 0 ) {
		wm_close(pop);
		return pid;
	}
	p = pn_of(pid);
	if ( p != NULL ) {
		p->is_menu = TRUE;
		p->popup = pop;
		p->owner_wid = owner;
	}

	return pid;
}

/*
 * The main list: the names one under another, the one in hand -- the
 * one chosen last time -- half a letter to the right of the press and
 * with the press half a row into it, so that choosing the same thing
 * again is no movement at all.
 */
LOCAL INT wm_menu_open_u( INT wid, CONST T_WMMENU *def, INT x, INT y );

EXPORT INT wm_menu_open( INT wid, CONST T_WMMENU *def, INT x, INT y )
{
	INT	res;

	pn_lock();
	res = wm_menu_open_u(wid, def, x, y);
	pn_unlock();
	return res;
}

LOCAL INT wm_menu_open_u( INT wid, CONST T_WMMENU *def, INT x, INT y )
{
	MNMET		m;
	T_WMWIN		w;
	T_DPRECT	body;
	BOOL		marks;
	INT		wide, cur, sx = x, sy = y, rows, cols;

	if ( def == NULL || def->nitem <= 0 ) {
		return E_PAR;
	}
	if ( wm_ref(wid, &w) >= E_OK ) {
		sx = w.work.left + x;
		sy = w.work.top + y;
	}
	mn_metrics(&m);
	wide = mn_body_width(def, &m, &marks) + 2 * m.hpad;
	mn_columns(def->nitem, &m, &rows, &cols);
	cur  = ( def->cur > 0 && def->cur < def->nitem ) ? def->cur : 0;
	body.left   = sx - m.cw / 2 - ( cur / rows ) * wide;
	body.top    = sy - ( cur % rows ) * m.row - m.row / 2;
	body.right  = body.left + wide * cols - 2 * m.hpad;
	body.bottom = body.top + rows * m.row;
	mn_keep_on(&body, &m);

	return mn_open_body(wid, def, &body, &m, marks);
}

/*
 * The list under a row: beside the list it hangs from and level with
 * the row, to the right -- or to the left, ending half a letter into
 * the list it hangs from, when there is no room on the right.
 *
 * Nothing is opened for a row with no list under it, for a row that
 * cannot be worked, or once the chain is as deep as it may go: a list
 * that names itself would otherwise open for ever.
 */
LOCAL void menu_sub_open( INT pid, INT row )
{
	PANEL		*p = pn_of(pid);
	T_WMMENU	*def;
	T_WMWIN		pw;
	T_DPRECT	body, parent;
	MNMET		m;
	BOOL		marks;
	INT		child, wide, top, size, rows, cols, rowr;

	if ( p == NULL || row < 0 || row >= p->def.npart ) {
		return;
	}
	if ( p->def.part[row].sub == 0 || PART_GREY(&p->def.part[row]) ) {
		return;
	}
	if ( wm_ref(p->wid, &pw) < E_OK ) {
		return;
	}
	/* the list as large as the box keeps it */
	size = knl_mn_list_get(p->def.part[row].sub, p->def.owner, &def);
	if ( size < 0 ) {
		return;
	}
	mn_metrics(&m);
	wide = mn_body_width(def, &m, &marks) + 2 * m.hpad;
	mn_columns(def->nitem, &m, &rows, &cols);
	wide = wide * cols - 2 * m.hpad;
	/* the parent's frame, on the screen */
	parent.left   = pw.work.left + p->def.r.left;
	parent.top    = pw.work.top + p->def.r.top;
	parent.right  = pw.work.left + p->def.r.right;
	parent.bottom = pw.work.top + p->def.r.bottom;
	top = pw.work.top + p->def.part[row].r.top;
	rowr = pw.work.left + p->def.part[row].r.right;	/* the right of the row's column */

	body.left   = rowr;
	body.top    = top;
	body.right  = body.left + wide;
	body.bottom = top + rows * m.row;
	mn_keep_on(&body, &m);
	if ( rowr - m.cw > body.left ) {
		/* pushed back over its parent: it goes on the left instead */
		body.right  = parent.left + m.cw / 2;
		body.left   = body.right - wide;
		body.top    = top;
		body.bottom = top + rows * m.row;
		mn_keep_on(&body, &m);
	}
	child = mn_open_body(p->owner_wid, def, &body, &m, marks);
	Kfree(def);
	if ( child > 0 ) {
		PANEL	*c = pn_of(child);

		p->child = child;
		if ( c != NULL ) {
			c->parent = pid;
			c->at_row = row;
		}
		wm_panel_draw(child);
	}
}

/*
 * A click (a release over the row it was pressed on, or over a row of
 * the menu after the press that opened it) on a row with a list under
 * it. The row is not an item that can be chosen: its list opens at
 * once, without waiting for the menu's delay, and is held open, as is
 * every list of the chain it hangs from, until an item is chosen in it
 * or another row is clicked. A list open under another row goes first.
 * Clicked again, the row keeps its list as it is.
 */
LOCAL void menu_sub_keep( INT pid, INT row )
{
	PANEL	*p = pn_of(pid), *a;
	INT	depth = 0;

	if ( p == NULL || row < 0 || row >= p->def.npart ) {
		return;
	}
	if ( p->child > 0 ) {
		PANEL	*c = pn_of(p->child);

		if ( c == NULL || c->at_row != row ) {
			INT	k = p->child;

			p->child = 0;
			p->kept = FALSE;
			wm_panel_close(k);
		}
	}
	p->pend = -1;
	if ( p->hot != row ) {
		p->hot = row;
		wm_panel_draw(pid);
	}
	if ( p->child <= 0 ) {
		menu_sub_open(pid, row);
	}
	if ( p->child <= 0 ) {
		return;				/* nothing to open: the row stays lit */
	}
	/* the lists it hangs from stay as they are, too */
	for ( a = p; a != NULL && depth < pn_n; depth++ ) {
		a->kept = TRUE;
		a = ( a->parent > 0 ) ? pn_of(a->parent) : NULL;
	}
}

/*
 * A list drawn: filled in its ground and framed in one line, the shadow
 * laid a half-tone of black over what is below and to the right of it,
 * then each row -- a rule as a dotted line through its middle, a name
 * on the base line in the list's colour or the barred one, a mark in
 * the indent when the list has room for marks, the key letters two in
 * from the right. The row under the pointer is inverted.
 */
LOCAL void menu_paint_body( PANEL *p );

LOCAL void menu_paint( PANEL *p )
{
	pn_lock();
	menu_paint_body(p);
	pn_unlock();
}

LOCAL void menu_paint_body( PANEL *p )
{
	INT		gid = wm_gid(p->wid), i;
	MNMET		m;
	T_DPPAT		ground, frame, shade;
	T_DPRECT	f = p->def.r, s;
	BOOL		sub = (BOOL)( p->parent > 0 );
	ID		fid;
	T_FNMET		met;

	if ( gid < 0 ) {
		return;
	}
	mn_metrics(&m);
	wm_look_pat(sub ? LK_SUBMGROUND : LK_MENUGROUND, &ground);
	wm_look_pat(sub ? LK_SUBMFRAME : LK_MENUFRAME, &frame);
	dp_fill_rect_pat(gid, &f, &ground);
	dp_frame_rect_pat(gid, &f, &frame, MN_FRAME);

	dp_pat_tone(&shade, 4, 0x00000000U, WM_CLEAR);
	s.left = f.left + MN_SHADOW;  s.right = f.right + MN_SHADOW;
	s.top = f.bottom;             s.bottom = f.bottom + MN_SHADOW;
	dp_fill_rect_pat(gid, &s, &shade);
	s.left = f.right;             s.right = f.right + MN_SHADOW;
	s.top = f.top + MN_SHADOW;    s.bottom = f.bottom;
	dp_fill_rect_pat(gid, &s, &shade);

	fid = mn_font();
	if ( fid <= 0 || fn_metrics(fid, &met) < E_OK ) {
		fid = 0;
	}
	for ( i = 0; i < p->def.npart; i++ ) {
		T_WMPART	*pt = &p->def.part[i];
		T_DPRECT	r = pt->r;
		INT		l = r.left + m.hpad, rr = r.right - m.hpad;
		BOOL		grey = PART_GREY(pt);
		UW		col;

		if ( WM_PT_KIND(pt->type) == WM_PT_LABEL && pt->label[0] == 0 ) {
			/* a rule: dotted, two on and two off */
			INT	y = ( r.top + r.bottom ) / 2, x;

			for ( x = l; x < rr; x++ ) {
				if ( ( ( x - l ) & 3 ) < 2 ) {
					dp_put_pixel(gid, x, y, wm_look(LK_MENUFRAME));
				}
			}
			continue;
		}
		if ( pt->group != 0 ) {
			/* the list keeps room for a mark at the head of each row */
			if ( pt->value != 0 ) {
				T_DPRECT	b;
				T_DPPAT		in, lt;

				b.left = l + ( m.indent - m.ind_w ) / 2;
				b.top = r.top + ( m.row - m.ind_h ) / 2;
				b.right = b.left + m.ind_w;
				b.bottom = b.top + m.ind_h;
				wm_look_pat(LK_MARKON_IN, &in);
				wm_look_pat(LK_MARKON_LT, &lt);
				dp_fill_rect_pat(gid, &b, &in);
				dp_frame_rect_pat(gid, &b, &lt, 2);
			}
			l += m.indent;
		}
		if ( fid <= 0 ) {
			continue;
		}
		col = wm_look(grey ? LK_MENUINACT : LK_MENUCHCOL);
		fn_draw(gid, fid, l, r.top + m.base - 1, WM_PT_LABEL_S(pt), col);
		if ( ( pt->type & P_NOW ) != 0 ) {
			/* the one in use now: underlined as a part's name in use now is */
			pd_now_line(gid, l, r.top + m.base - 1, fn_width(fid, WM_PT_LABEL_S(pt)), grey);
		}
		if ( WM_PT_KEY_S(pt)[0] != 0 ) {
			INT	kw = fn_width(fid, WM_PT_KEY_S(pt));

			fn_draw(gid, fid, rr - kw - 2, r.top + m.base - 1, WM_PT_KEY_S(pt),
				wm_look(grey ? LK_MENUKEYINACT : LK_MENUKEYCOL));
		}
	}

	/* the row in hand, inverted */
	if ( p->hot >= 0 && p->hot < p->def.npart ) {
		T_WMPART	*pt = &p->def.part[p->hot];

		if ( !PART_GREY(pt) && ( pt->num != 0 || pt->sub != 0 ) ) {
			dp_set_mode(gid, DP_MODE_XOR);
			dp_fill_rect(gid, &pt->r, 0x00FFFFFFU);
			dp_set_mode(gid, DP_MODE_COPY);
		}
	}
	(void)met;
	wm_damage(p->wid, &f);
	{
		T_DPRECT	all = f;

		all.right += MN_SHADOW;
		all.bottom += MN_SHADOW;
		wm_damage(p->wid, &all);
	}
}

/* The one furthest down the chain: what the pointer is working in */
LOCAL INT menu_deepest( INT pid )
{
	PANEL	*p = pn_of(pid);
	INT	depth = 0;

	/* the count is what stops a ring of panels, not a limit on menus:
	   a chain cannot be longer than there are panels to make it of */
	while ( p != NULL && p->child > 0 && depth < pn_n ) {
		pid = p->child;
		p = pn_of(pid);
		depth++;
	}

	return pid;
}

/* Whether a window is one of this menu's lists, or one opened from it */
LOCAL BOOL menu_in_child( CONST PANEL *p, INT wid )
{
	INT	depth = 0;

	while ( p != NULL && p->child > 0 && depth < pn_n ) {
		p = pn_of(p->child);
		if ( p != NULL && p->wid == wid ) {
			return TRUE;
		}
		depth++;
	}

	return FALSE;
}

/* Whether a row is waiting for its list to open: the time left (ms), -1 none */
EXPORT INT knl_menu_wait( void )
{
	UD	now = 0, due;
	INT	i, left = -1;

	(void)ts_get_mono(&now);
	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( !p->used || !p->is_menu || p->pend < 0 || p->pend != p->hot || p->child > 0 ) {
			continue;
		}
		due = p->pend_at + (UD)wm_num(LK_MENU_DLY, 100) * 1000000ULL;
		left = ( due <= now ) ? 0 : (INT)( ( due - now ) / 1000000ULL ) + 1;
		break;
	}
	return left;
}

/*
 * Rows the pointer has stayed on long enough: their lists opened. From
 * the input's task (wminput.c), while the desktop's task may be working
 * a menu of its own (wm_menu_event): the row waited for is taken under
 * the panels' lock.
 */
EXPORT void knl_menu_tick( void )
{
	UD	now = 0;
	INT	i;
	BOOL	opened;

	(void)ts_get_mono(&now);
	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];

		if ( !p->used || !p->is_menu || p->pend < 0 || p->pend != p->hot || p->child > 0 ) {
			continue;
		}
		if ( now - p->pend_at >= (UD)wm_num(LK_MENU_DLY, 100) * 1000000ULL ) {
			opened = FALSE;
			pn_lock();
			if ( p->used && p->is_menu && p->pend >= 0 && p->pend == p->hot && p->child <= 0 ) {
				INT	row = p->pend;

				p->pend = -1;
				menu_sub_open(i + 1, row);
				opened = TRUE;
			}
			pn_unlock();
			if ( opened ) wm_update();
		}
	}
}

EXPORT BOOL wm_menu_has( INT pid, INT wid )
{
	PANEL	*p = pn_of(pid);

	if ( p == NULL ) {
		return FALSE;
	}

	return (BOOL)( p->wid == wid || menu_in_child(p, wid) );
}

LOCAL ER wm_menu_event_u( INT pid, CONST T_WMEV *ev, INT *p_cmd );

EXPORT ER wm_menu_event( INT pid, CONST T_WMEV *ev, INT *p_cmd )
{
	ER	res;

	pn_lock();
	res = wm_menu_event_u(pid, ev, p_cmd);
	pn_unlock();
	return res;
}

LOCAL ER wm_menu_event_u( INT pid, CONST T_WMEV *ev, INT *p_cmd )
{
	PANEL	*p = pn_of(pid);
	UINT	answer = WM_ANS_NONE;
	ER	er;
	INT	deep;

	if ( p == NULL ) {
		return E_ID;
	}
	if ( p_cmd != NULL ) {
		*p_cmd = 0;
	}
	/*
	 * An item is chosen with the main button only. The other button
	 * opens the menu; pressed or let go over it again, it chooses
	 * nothing, and the menu stays as it is.
	 */
	if ( ( ev->type == HID_EV_BTN_DOWN || ev->type == HID_EV_BTN_UP ) && ev->code != 0 ) {
		return E_OK;
	}
	/*
	 * A chain of menus answers as one. The event goes to every menu in
	 * it from the far end inwards: the far end is where the pointer is
	 * when a child is open, and the one it was opened from still has
	 * to see the pointer leave. Whichever of them is chosen in, the
	 * command comes back here, because here is where the whole chain
	 * was opened from.
	 */
	deep = menu_deepest(pid);
	while ( deep > 0 && deep != pid ) {
		PANEL	*d = pn_of(deep);
		UINT	sub_answer = WM_ANS_NONE;
		INT	up;

		if ( d == NULL ) {
			break;
		}
		up = d->parent;
		if ( wm_panel_event(deep, ev, &sub_answer) >= E_OK
		  && sub_answer == WM_ANS_OK ) {
			if ( p_cmd != NULL ) {
				*p_cmd = d->cmd;
			}
			p->answer = WM_ANS_OK;
			p->cmd = d->cmd;
			if ( p->child > 0 ) {
				INT	c = p->child;

				p->child = 0;
				wm_panel_close(c);
			}
			return E_OK;
		}
		deep = up;
	}
	er = wm_panel_event(pid, ev, &answer);
	if ( er < E_OK ) {
		return er;
	}
	if ( answer == WM_ANS_OK && p_cmd != NULL ) {
		*p_cmd = p->cmd;
	}
	if ( answer == WM_ANS_CANCEL && p_cmd != NULL ) {
		*p_cmd = 0;			/* abandoned: no command */
	}

	return E_OK;
}

/* ---------------------------------------------------------------- a pop-up's list */

/*
 * A name of a pop-up as a row of its list: the words before a tab as
 * the row's name, and those after it as the row's keys, which a list
 * sets against its right end as a pop-up's body sets them against its
 * mark.
 */
LOCAL BOOL pop_row_words( CONST UB *s, T_WMPART *r )
{
	INT	i = 0;

	while ( s[i] != 0 && s[i] != 0x09 ) i++;
	if ( wm_part_set_label(r, s, i) < E_OK ) {
		return FALSE;
	}
	if ( s[i] == 0x09 ) {
		return (BOOL)( wm_part_set_key(r, s + i + 1, -1) >= E_OK );
	}
	r->key[0] = 0;
	return TRUE;
}

/*
 * The list of pop-up i of panel pid opened. It is a menu's list -- a
 * popup window of its own in front of every window, framed, with its
 * shadow, the row under the pointer turned over -- whose rows are the
 * part's names, the one chosen marked. It stands so that the row of
 * the name chosen lies over the part, its names starting where the
 * part's name starts, and it is at least as wide as the part; then it
 * is moved onto the screen as a menu is. A list longer than the screen
 * shows the rows round the name chosen.
 */
LOCAL void pop_open( INT pid, INT i, CONST T_WMEV *ev )
{
	PANEL		*p = pn_of(pid), *l;
	T_WMPART	*pt;
	T_WMPANEL	*pn;
	T_WMWIN		w;
	T_DPRECT	ps, body, o;
	MNMET		m;
	ID		fid;
	CONST UB	*nm;
	INT		n, fit, first, cur, k, wide = 0, sw, sh, gx, gy, pop, lp;

	if ( p == NULL || ls_pid > 0 || i < 0 || i >= p->def.npart ) {
		return;
	}
	pt = &p->def.part[i];
	n = pt->count;
	if ( n <= 0 || PART_GREY(pt) || wm_ref(p->wid, &w) < E_OK ) {
		return;
	}
	mn_metrics(&m);
	mn_screen(&sw, &sh);
	gx = MN_FRAME + m.hpad;
	gy = MN_FRAME + m.vpad;
	fit = ( sh - 2 * gy - MN_SHADOW ) / m.row;
	if ( fit < 1 ) fit = 1;
	cur = ( pt->value >= 1 && pt->value <= n ) ? pt->value - 1 : 0;
	first = 0;
	if ( n > fit ) {
		first = cur - fit / 2;
		if ( first > n - fit ) first = n - fit;
		if ( first < 0 ) first = 0;
		n = fit;
	}
	/* a row for each name the screen shows */
	pn = wm_panel_new(n);
	if ( pn == NULL ) {
		return;
	}

	/* the rows, and how wide the widest of them is */
	fid = mn_font();
	nm = pd_name(pt, first);
	for ( k = 0; k < n; k++, nm = pd_name_next(pt, nm) ) {
		T_WMPART	*r = &pn->part[k];
		INT		ww;

		if ( nm == NULL ) {
			break;
		}
		pn->npart = k + 1;		/* its words let go with the definition, however this ends */
		if ( !pop_row_words(nm, r) ) pn->lost = TRUE;
		r->type = WM_PT_BUTTON;
		if ( pd_name_off(pt, first + k + 1) ) {
			r->type |= P_DISABLE;
		}
		r->num = first + k + 1;
		r->answer = WM_ANS_OK;
		r->group = 1;			/* the list keeps room for the mark */
		r->value = ( pt->value == first + k + 1 ) ? 1 : 0;
		ww = ( fid > 0 ) ? fn_width(fid, WM_PT_LABEL_S(r)) : 8 * m.cw;
		if ( WM_PT_KEY_S(r)[0] != 0 ) {
			ww += m.cw + ( ( fid > 0 ) ? fn_width(fid, WM_PT_KEY_S(r)) : 2 * m.cw );
		}
		if ( ww > wide ) wide = ww;
	}
	n = k;
	if ( n <= 0 ) {
		wm_panel_free(pn);
		return;
	}
	wide += m.indent;

	/* the part on the screen, and the list's body over it */
	part_rect(p, pt, &ps);
	ps.left += w.work.left;   ps.right += w.work.left;
	ps.top += w.work.top;     ps.bottom += w.work.top;
	body.left = ps.left + PD_FH - m.indent;
	body.right = body.left + wide;
	if ( body.right < ps.right - gx ) {
		body.right = ps.right - gx;
	}
	body.top = ( ps.top + ps.bottom ) / 2 - m.row / 2 - ( cur - first ) * m.row;
	body.bottom = body.top + n * m.row;
	mn_keep_on(&body, &m);

	o.left = body.left - gx;
	o.top = body.top - gy;
	o.right = body.right + gx + MN_SHADOW;
	o.bottom = body.bottom + gy + MN_SHADOW;
	pop = wm_open(&o, WM_ATTR_POPUP | WM_ATTR_MENU, NULL);
	if ( pop < 0 ) {
		wm_panel_free(pn);
		return;
	}
	pn->num = p->def.num;
	pn->owner = p->def.owner;
	pn->kind = WM_PNL_PLAIN;
	pn->r.right = ( o.right - o.left ) - MN_SHADOW;
	pn->r.bottom = ( o.bottom - o.top ) - MN_SHADOW;
	for ( k = 0; k < n; k++ ) {
		T_WMPART	*r = &pn->part[k];

		r->r.left = MN_FRAME;
		r->r.top = gy + k * m.row;
		r->r.right = pn->r.right - MN_FRAME;
		r->r.bottom = r->r.top + m.row;
	}
	pn->npart = n;
	lp = wm_panel_open(pop, pn);
	wm_panel_free(pn);
	if ( lp < 0 ) {
		wm_close(pop);
		return;
	}
	l = pn_of(lp);
	l->is_menu = TRUE;
	l->popup = pop;
	l->owner_wid = p->wid;
	l->hot = ( cur - first >= 0 && cur - first < n && !PART_GREY(&l->def.part[cur - first]) )
		 ? cur - first : -1;
	ls_pid = lp;
	ls_owner = pid;
	ls_part = i;
	ls_first = first;
	/* the row the pointer is on as the list opens over the part, -1 none */
	{
		T_WMWIN	lw;

		ls_hot0 = -1;
		if ( wm_ref(l->wid, &lw) >= E_OK ) {
			ls_hot0 = part_at(l, w.work.left + ev->x - lw.work.left, w.work.top + ev->y - lw.work.top);
		}
	}
	wm_click_begin(&ls_click, ev->when, ev->code);
	wm_panel_draw(lp);
	pn_draw_part(p, pid, i);
	wm_update();
}

/* The list put away, and the part it was opened from drawn as it is now */
LOCAL void pop_close( BOOL draw )
{
	INT	l = ls_pid, o = ls_owner, i = ls_part;
	PANEL	*p;

	if ( l <= 0 ) {
		return;
	}
	ls_pid = 0;
	ls_owner = 0;
	ls_part = -1;
	(void)wm_panel_close(l);
	p = pn_of(o);
	if ( draw && p != NULL && i >= 0 && i < p->def.npart ) {
		pn_draw_part(p, o, i);
	}
	if ( draw ) {
		wm_update();
	}
}

/* Row k of the list chosen: its name becomes the part's, and the list goes */
LOCAL void pop_choose( INT k, CONST T_WMEV *ev )
{
	PANEL		*l = pn_of(ls_pid), *p = pn_of(ls_owner);
	INT		pid = ls_owner, i = ls_part, was;
	T_WMPART	*pt;

	if ( l == NULL || p == NULL || k < 0 || k >= l->def.npart || i < 0 || i >= p->def.npart
	  || PART_GREY(&l->def.part[k]) ) {
		pop_close(TRUE);
		return;
	}
	pt = &p->def.part[i];
	was = pt->value;
	pt->value = l->def.part[k].num;
	pop_close(TRUE);
	knl_wmobj_part(pid, i, OB_E_RELEASE, ev);
	if ( pt->value != was ) {
		knl_wmobj_part(pid, i, OB_E_CHANGE, ev);
	}
}

/* The row lit moved by d over the rows that can be chosen; it stays at either end */
LOCAL void pop_step( PANEL *l, INT d )
{
	INT	k = l->hot;

	if ( k < 0 ) {
		k = ( d > 0 ) ? -1 : l->def.npart;
	}
	for ( k += d; k >= 0 && k < l->def.npart; k += d ) {
		if ( !PART_GREY(&l->def.part[k]) ) {
			l->hot = k;
			menu_paint(l);
			wm_update();
			return;
		}
	}
}

EXPORT INT knl_pn_list( INT *p_wid )
{
	PANEL	*l = pn_of(ls_pid);

	if ( l == NULL ) {
		return 0;
	}
	if ( p_wid != NULL ) {
		*p_wid = l->wid;
	}
	return ls_pid;
}

/*
 * An input while a list is open. The pointer over the list lights the
 * row under it; a release on a row chooses it, and a release anywhere
 * else puts the list away unchanged -- except the release that ends the
 * opening press while it is still a click (within the double click's
 * time, or with the pointer not moved, wm_click_take), after which the
 * list stands until a row is pressed and let go on, or a press is made
 * off it. The second button does nothing, nor does any other button
 * while the opening one is held. Up and Down move the lit row, Enter
 * chooses it, Escape puts the list away.
 */
LOCAL BOOL knl_pn_list_event_u( CONST T_WMEV *ev );

EXPORT BOOL knl_pn_list_event( CONST T_WMEV *ev )
{
	BOOL	res;

	/*
	 * No list open: nothing to take, and the panels' lock is not waited
	 * for. The input's task asks this of every input, and the lock may be
	 * held a while by a program's task working a key on its panel
	 * (10.11.2); a list opened meanwhile is opened by a task working an
	 * input that came before this one, and is given what comes after it
	 * by that task's panel (wm_panel_event) as before.
	 */
	/* the list of a box's conversion takes what is made on it */
	if ( __atomic_load_n(&pn_cpop, __ATOMIC_ACQUIRE) > 0 && ev != NULL && pn_cands_event(ev) ) {
		return TRUE;
	}
	if ( __atomic_load_n(&ls_pid, __ATOMIC_ACQUIRE) <= 0 ) {
		return FALSE;
	}
	pn_lock();
	res = knl_pn_list_event_u(ev);
	pn_unlock();
	return res;
}

LOCAL BOOL knl_pn_list_event_u( CONST T_WMEV *ev )
{
	PANEL	*l, *p;
	INT	row = -1;

	if ( ls_pid <= 0 || ev == NULL ) {
		return FALSE;
	}
	l = pn_of(ls_pid);
	p = pn_of(ls_owner);
	if ( l == NULL || p == NULL || ls_part < 0 || ls_part >= p->def.npart ) {
		pop_close(FALSE);
		return FALSE;
	}
	if ( ( ev->type == HID_EV_MOVE || ev->type == HID_EV_BTN_DOWN || ev->type == HID_EV_BTN_UP )
	  && ev->wid == l->wid ) {
		row = part_at(l, ev->x, ev->y);
	}
	/* carried off the row it opened on: no longer a click, whenever it is let go */
	if ( ls_click.live && ( ev->type == HID_EV_MOVE || ev->type == HID_EV_BTN_UP ) && row != ls_hot0 ) {
		ls_click.moved = TRUE;
	}
	if ( wm_click_take(&ls_click, ev) != WM_CK_PASS ) {
		return TRUE;		/* a click: the list stays; another button while it is held */
	}
	switch ( ev->type ) {
	case HID_EV_MOVE:
		if ( row != l->hot ) {
			l->hot = row;
			menu_paint(l);
			wm_update();
		}
		break;
	case HID_EV_BTN_DOWN:
		if ( ev->code != 0 ) {
			break;
		}
		if ( ev->wid != l->wid ) {
			pop_close(TRUE);		/* pressed off the list */
			break;
		}
		if ( row != l->hot ) {
			l->hot = row;
			menu_paint(l);
			wm_update();
		}
		break;
	case HID_EV_BTN_UP:
		if ( ev->code != 0 ) {
			break;
		}
		if ( row >= 0 ) {
			pop_choose(row, ev);
		} else {
			pop_close(TRUE);
		}
		break;
	case HID_EV_KEY_DOWN:
		switch ( ev->code ) {
		case K_ESC:
			pop_close(TRUE);
			break;
		case K_UP:
			pop_step(l, -1);
			break;
		case K_DOWN:
			pop_step(l, 1);
			break;
		case K_ENTER:
		case K_KPENTER:
			if ( l->hot >= 0 ) {
				pop_choose(l->hot, ev);
			} else {
				pop_close(TRUE);
			}
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
	return TRUE;
}

/*
 * A panel in a window of its own, in the middle of the screen: the way
 * a panel that asks something stands in front of everything until it
 * is answered. Only the size of def->r counts; the parts are placed in
 * the panel as they are for any panel. The keys reach it through
 * 'owner', the window it asks for.
 */
EXPORT INT wm_panel_open_centre( INT owner, CONST T_WMPANEL *def )
{
	INT	sw = 0, sh = 0;

	if ( def == NULL ) {
		return E_PAR;
	}
	mn_screen(&sw, &sh);

	return wm_panel_open_at(owner, def, ( sw - ( def->r.right - def->r.left ) ) / 2,
				( sh - ( def->r.bottom - def->r.top ) ) / 2);
}

EXPORT INT wm_panel_open_at( INT owner, CONST T_WMPANEL *def, INT x, INT y )
{
	T_WMPANEL	pn;
	PANEL		*p;
	T_DPRECT	o;
	INT		w, h, sw = 0, sh = 0, pop, pid;

	if ( def == NULL ) {
		return E_PAR;
	}
	w = def->r.right - def->r.left;
	h = def->r.bottom - def->r.top;
	if ( w <= 0 || h <= 0 ) {
		return E_PAR;
	}
	mn_screen(&sw, &sh);
	{
		/* on the screen it opens on (10.4.8): with one screen, the screen */
		T_DPRECT	on;

		wm_screen_at(x + w / 2, y + h / 2, &on);
		if ( ts_disp_screens() <= 1 ) {
			on.left = on.top = 0;
			on.right = sw;
			on.bottom = sh;
		}
		o.left = ( x + w > on.right ) ? on.right - w : x;
		o.top = ( y + h > on.bottom ) ? on.bottom - h : y;
		if ( o.left < on.left ) o.left = on.left;
		if ( o.top < on.top )  o.top = on.top;
	}
	o.right = o.left + w;
	o.bottom = o.top + h;
	pop = wm_open(&o, WM_ATTR_POPUP, NULL);
	if ( pop < 0 ) {
		return pop;
	}
	/* the caller's definition where its window has it: the parts are its, and copied as it opens */
	pn = *def;
	pn.r.left = 0;
	pn.r.top = 0;
	pn.r.right = w;
	pn.r.bottom = h;
	pid = wm_panel_open(pop, &pn);
	if ( pid < 0 ) {
		wm_close(pop);
		return pid;
	}
	p = pn_of(pid);
	if ( p != NULL ) {
		p->popup = pop;
		p->owner_wid = owner;
	}
	/* a window that never has the keys shows as having them while it is up (E_OBJ for one that can) */
	if ( owner > 0 ) {
		(void)wm_lit(owner, TRUE);
	}

	return pid;
}

/* ---------------------------------------------------------------- checking */

/*
 * A name put after a definition's part's names. The block is made twice
 * as large as it must be when it is full, so that a list of n names put
 * one at a time is copied a few times over and not n.
 */
EXPORT INT wm_part_name( T_WMPART *pt, CONST UB *name )
{
	T_WMNAMES	*nm;
	INT		n = 0, at;

	if ( pt == NULL || name == NULL ) {
		return E_PAR;
	}
	while ( name[n] != 0 ) {
		n++;
	}
	nm = pt->names;
	at = ( nm != NULL ) ? nm->len : 0;
	if ( nm == NULL || at + n + 1 >= nm->size ) {
		INT	want = ( at + n + 1 ) * 2;
		T_WMNAMES *g = pd_names_new(( want > 64 ) ? want : 64);

		if ( g == NULL ) {
			return E_NOMEM;
		}
		if ( nm != NULL ) {
			knl_memcpy(g->b, nm->b, at);
			g->len = at;
			pd_names_free(nm);
		}
		pt->names = nm = g;
	}
	knl_memcpy(nm->b + at, name, n);
	nm->b[at + n] = 0;
	nm->len = at + n + 1;
	nm->b[nm->len] = 0;
	nm->ncol = 0;			/* measured again */

	return at;
}

/* ---------------------------------------------------------------- words longer than their fields */

/* n bytes of s into a field of max, cut at a letter's end */
LOCAL void field_put( UB *f, INT max, CONST UB *s, INT n )
{
	if ( n > max - 1 ) {
		n = max - 1;
		while ( n > 0 && ( s[n] & 0xC0 ) == 0x80 ) n--;
	}
	if ( n > 0 ) knl_memcpy(f, s, (SZ)n);
	f[( n > 0 ) ? n : 0] = 0;
}

LOCAL UB *bytes_dup( CONST UB *s, SZ n, SZ room )
{
	UB	*d = (UB *)Kmalloc(room);

	if ( d != NULL ) {
		knl_memcpy(d, s, n);
		d[n] = 0;
	}
	return d;
}

LOCAL INT s_len( CONST UB *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

/* The part's long words, made when it has none: NULL for no memory */
LOCAL T_WMLONG *long_of( T_WMPART *pt )
{
	if ( pt->lng == NULL ) {
		pt->lng = (T_WMLONG *)Kcalloc(1, sizeof(T_WMLONG));
	}
	return pt->lng;
}

/* The long words let go once none is left */
LOCAL void long_tidy( T_WMPART *pt )
{
	T_WMLONG	*l = pt->lng;

	if ( l != NULL && l->label == NULL && l->key == NULL && l->text == NULL && l->sb == NULL && l->id == NULL ) {
		Kfree(l);
		pt->lng = NULL;
	}
}

/*
 * Words into the label (key FALSE) or the keys: into the field or,
 * longer, whole beside the part. FALSE for no memory, nothing then
 * changed.
 */
LOCAL BOOL words_put( T_WMPART *pt, BOOL key, CONST UB *s, INT n )
{
	UB	*field = key ? pt->key : pt->label, *d, **slot;
	INT	fmax = key ? WM_KEY_MAX : WM_LABEL_MAX;

	d = NULL;
	if ( n >= fmax ) {
		if ( long_of(pt) == NULL ) {
			return FALSE;
		}
		d = bytes_dup(s, (SZ)n, (SZ)n + 1);
		if ( d == NULL ) {
			long_tidy(pt);
			return FALSE;
		}
	}
	if ( pt->lng != NULL ) {
		slot = key ? &pt->lng->key : &pt->lng->label;
		if ( *slot != NULL ) Kfree(*slot);
		*slot = d;
		long_tidy(pt);
	}
	field_put(field, fmax, s, n);
	return TRUE;
}

EXPORT ER wm_part_set_label( T_WMPART *pt, CONST UB *s, INT n )
{
	if ( pt == NULL || s == NULL ) return E_PAR;
	if ( n < 0 ) n = s_len(s);
	return words_put(pt, FALSE, s, n) ? E_OK : E_NOMEM;
}

EXPORT ER wm_part_set_key( T_WMPART *pt, CONST UB *s, INT n )
{
	if ( pt == NULL || s == NULL ) return E_PAR;
	if ( n < 0 ) n = s_len(s);
	return words_put(pt, TRUE, s, n) ? E_OK : E_NOMEM;
}

/*
 * Room in a box for len bytes of letters and a nought, the letters there
 * kept: in text[] while they fit, and moved whole beside the part when
 * they do not. FALSE for no memory, the box then as it was.
 */
LOCAL BOOL text_room( T_WMPART *pt, INT len )
{
	T_WMLONG	*l = pt->lng;
	INT		room;
	UB		*d;

	if ( l != NULL && l->text != NULL ) {
		if ( len < l->room ) return TRUE;
		if ( len > 0x3FFFFFFE ) return FALSE;
		room = l->room * 2;
		if ( room <= len ) room = len + 1;
		d = bytes_dup(l->text, (SZ)s_len(l->text), (SZ)room);
		if ( d == NULL ) return FALSE;
		Kfree(l->text);
		l->text = d;
		l->room = room;
		return TRUE;
	}
	if ( len < WM_LABEL_MAX ) return TRUE;
	if ( len > 0x3FFFFFFE || long_of(pt) == NULL ) return FALSE;
	room = WM_LABEL_MAX * 2;
	while ( room <= len ) room *= 2;
	d = bytes_dup(pt->text, (SZ)s_len(pt->text), (SZ)room);
	if ( d == NULL ) {
		long_tidy(pt);
		return FALSE;
	}
	pt->lng->text = d;
	pt->lng->room = room;
	return TRUE;
}

/* A box's letters, where they are kept now, and the bytes they have room for */
LOCAL UB *tx( T_WMPART *pt )
{
	return ( pt->lng != NULL && pt->lng->text != NULL ) ? pt->lng->text : pt->text;
}

EXPORT ER wm_part_set_text( T_WMPART *pt, CONST UB *s, INT n )
{
	UB	*t, *copy = NULL;
	volatile UB	*v;
	INT	k;
	BOOL	secret;

	if ( pt == NULL || s == NULL ) return E_PAR;
	if ( n < 0 ) n = s_len(s);
	/*
	 * A box of hidden letters (a password) has what it held wiped whole
	 * first, the field and the long letters to their room, so that no
	 * part of what was typed is left in memory given back or moved; s,
	 * should it be the box's own letters, is copied before, and the copy
	 * wiped too.
	 */
	secret = (BOOL)( WM_PT_KIND(pt->type) == WM_PT_SECRET );
	if ( secret ) {
		if ( ( s >= pt->text && s < pt->text + WM_LABEL_MAX )
		  || ( pt->lng != NULL && pt->lng->text != NULL && s >= pt->lng->text
		       && s < pt->lng->text + pt->lng->room ) ) {
			copy = bytes_dup(s, (SZ)n, (SZ)n + 1);
			if ( copy == NULL ) return E_NOMEM;
			s = copy;
		}
		v = pt->text;
		for ( k = 0; k < WM_LABEL_MAX; k++ ) v[k] = 0;
		if ( pt->lng != NULL && pt->lng->text != NULL ) {
			v = pt->lng->text;
			for ( k = 0; k < pt->lng->room; k++ ) v[k] = 0;
		}
	}
	if ( n < WM_LABEL_MAX ) {
		/* in the field, the long letters (which s may be) let go after */
		for ( k = 0; k < n; k++ ) pt->text[k] = s[k];
		pt->text[n] = 0;
		if ( pt->lng != NULL && pt->lng->text != NULL ) {
			Kfree(pt->lng->text);
			pt->lng->text = NULL;
			pt->lng->room = 0;
			long_tidy(pt);
		}
		pt->caret = n;
		if ( copy != NULL ) {
			knl_memset(copy, 0, n);
			Kfree(copy);
		}
		return E_OK;
	}
	if ( copy == NULL && pt->lng != NULL && pt->lng->text != NULL
	  && s >= pt->lng->text && s < pt->lng->text + pt->lng->room ) {
		copy = bytes_dup(s, (SZ)n, (SZ)n + 1);	/* the box's own letters: kept while the room moves */
		if ( copy == NULL ) return E_NOMEM;
		s = copy;
	}
	if ( !text_room(pt, n) ) {
		if ( copy != NULL ) {
			if ( secret ) knl_memset(copy, 0, n);
			Kfree(copy);
		}
		return E_NOMEM;
	}
	t = tx(pt);
	for ( k = 0; k < n; k++ ) t[k] = s[k];
	t[n] = 0;
	pt->caret = n;
	if ( copy != NULL ) {
		if ( secret ) knl_memset(copy, 0, n);
		Kfree(copy);
	}
	return E_OK;
}

EXPORT BOOL wm_part_long_dup( T_WMPART *dst )
{
	T_WMLONG	*s = dst->lng, *d;

	if ( s == NULL ) {
		return TRUE;
	}
	dst->lng = NULL;
	d = (T_WMLONG *)Kcalloc(1, sizeof(T_WMLONG));
	if ( d == NULL ) {
		return FALSE;
	}
	if ( s->label != NULL ) d->label = bytes_dup(s->label, (SZ)s_len(s->label), (SZ)s_len(s->label) + 1);
	if ( s->key != NULL ) d->key = bytes_dup(s->key, (SZ)s_len(s->key), (SZ)s_len(s->key) + 1);
	if ( s->text != NULL ) {
		d->text = bytes_dup(s->text, (SZ)s_len(s->text), (SZ)s->room);
		d->room = s->room;
	}
	if ( s->sb != NULL && s->sbroom > 0 ) {
		d->sb = (T_WMSBF *)bytes_dup((CONST UB *)s->sb, sizeof(T_WMSBF) * (SZ)s->sbroom,
					     sizeof(T_WMSBF) * (SZ)s->sbroom + 1);	/* bytes_dup ends it with a nought */
		d->sbroom = ( d->sb != NULL ) ? s->sbroom : 0;
	}
	if ( s->id != NULL ) {
		SZ	n = sizeof(T_WMIDENT) + (SZ)s_len(s->id->code) + 1;

		d->id = (T_WMIDENT *)bytes_dup((CONST UB *)s->id, n - 1, n);	/* the code's nought put by bytes_dup */
	}
	if ( ( s->label != NULL && d->label == NULL ) || ( s->key != NULL && d->key == NULL )
	  || ( s->text != NULL && d->text == NULL ) || ( s->sb != NULL && d->sb == NULL )
	  || ( s->id != NULL && d->id == NULL ) ) {
		dst->lng = d;
		wm_part_long_free(dst);
		return FALSE;
	}
	dst->lng = d;
	return TRUE;
}

EXPORT void wm_part_long_free( T_WMPART *pt )
{
	T_WMLONG	*l = pt->lng;

	if ( l == NULL ) {
		return;
	}
	if ( l->text != NULL ) {
		/* the head of the letters back in the field, for whoever reads it after */
		field_put(pt->text, WM_LABEL_MAX, l->text, s_len(l->text));
		Kfree(l->text);
	}
	if ( l->label != NULL ) Kfree(l->label);
	if ( l->key != NULL ) Kfree(l->key);
	if ( l->sb != NULL ) Kfree(l->sb);
	if ( l->id != NULL ) Kfree(l->id);
	Kfree(l);
	pt->lng = NULL;
}

EXPORT ER wm_part_set_ident( T_WMPART *pt, CONST TS_UUID *def, CONST UB *code, INT n, D value, INT inlist )
{
	T_WMIDENT	*id = NULL;

	if ( pt == NULL ) return E_PAR;
	if ( code != NULL && n < 0 ) n = s_len(code);
	if ( code != NULL && n > 0 ) {
		if ( n > 0x3FFFFFFE || long_of(pt) == NULL ) return E_NOMEM;
		id = (T_WMIDENT *)Kcalloc(1, sizeof(T_WMIDENT) + (SZ)n + 1);
		if ( id == NULL ) {
			long_tidy(pt);
			return E_NOMEM;
		}
		if ( def != NULL ) id->def = *def;
		id->value = value;
		id->inlist = inlist;
		knl_memcpy(id->code, code, (SZ)n);
		id->code[n] = 0;
	}
	if ( pt->lng != NULL ) {
		if ( pt->lng->id != NULL ) Kfree(pt->lng->id);
		pt->lng->id = id;
		long_tidy(pt);
	}
	return E_OK;
}

EXPORT T_WMSBF *wm_part_sb_room( T_WMPART *pt, INT n )
{
	T_WMLONG	*l;
	T_WMSBF		*t;
	INT		cap;

	if ( pt == NULL || n < 0 ) {
		return NULL;
	}
	l = long_of(pt);
	if ( l == NULL ) {
		return NULL;
	}
	if ( l->sb != NULL && n <= l->sbroom ) {
		return l->sb;
	}
	cap = ( l->sbroom > 0 ) ? l->sbroom : 4;
	while ( cap < n ) cap *= 2;
	t = (T_WMSBF *)Kcalloc((SZ)cap, sizeof(T_WMSBF));
	if ( t == NULL ) {
		long_tidy(pt);
		return NULL;
	}
	if ( l->sb != NULL ) {
		knl_memcpy(t, l->sb, sizeof(T_WMSBF) * (SZ)l->sbroom);
		Kfree(l->sb);
	}
	l->sb = t;
	l->sbroom = cap;
	return t;
}

/* The names and long words of a definition's parts let go */
LOCAL void pn_names_drop( T_WMPANEL *def )
{
	INT	k;

	for ( k = 0; def->part != NULL && k < def->npart && k < def->room; k++ ) {
		pd_names_free(def->part[k].names);
		def->part[k].names = NULL;
		wm_part_long_free(&def->part[k]);
	}
}

/* The names of a definition's parts and its table let go: it has no parts and no room */
LOCAL void pn_def_drop( T_WMPANEL *def )
{
	pn_names_drop(def);
	if ( def->part != NULL ) {
		Kfree(def->part);
	}
	def->part = NULL;
	def->room = 0;
	def->npart = 0;
}

/*
 * The most parts a table may be asked to hold: as many as its bytes can
 * be counted in an INT. The memory runs out long before; this only keeps
 * the sum of the bytes from overflowing.
 */
#define PN_ROOM_TOP	( (INT)( 0x7FFFFFFF / sizeof(T_WMPART) ) )

#if USE_KTEST
LOCAL INT	pn_nomem_parts = 0;	/* tables still to be refused, as though the memory had run out */

EXPORT void knl_pn_test_nomem_parts( INT n )
{
	pn_nomem_parts = n;
}
#endif

/*
 * A definition's table with room for want parts at least: as it is when
 * it has, made just that large when it has none, and otherwise twice as
 * large (or want, when that is more), so that parts put one at a time
 * are copied a few times over and not once each. The new room is
 * nought; the parts in use are kept. E_NOMEM when there is not the
 * memory, the table then as it was.
 */
LOCAL ER pn_room( T_WMPANEL *def, INT want )
{
	T_WMPART	*t;
	INT		room;

	if ( want < 0 || want > PN_ROOM_TOP || def->room < 0 ) {
		return ( want < 0 || def->room < 0 ) ? E_PAR : E_NOMEM;
	}
	if ( want <= def->room ) {
		return E_OK;
	}
	room = ( def->room == 0 ) ? want
	     : ( def->room > PN_ROOM_TOP / 2 ) ? PN_ROOM_TOP : def->room * 2;
	if ( room < want ) {
		room = want;
	}
#if USE_KTEST
	if ( pn_nomem_parts > 0 ) {
		pn_nomem_parts--;
		return E_NOMEM;
	}
#endif
	t = (T_WMPART *)Kmalloc(sizeof(T_WMPART) * (SZ)room);
	if ( t == NULL ) {
		return E_NOMEM;
	}
	if ( def->part != NULL && def->room > 0 ) {
		knl_memcpy(t, def->part, sizeof(T_WMPART) * (SZ)def->room);
		Kfree(def->part);
	}
	knl_memset(t + def->room, 0, sizeof(T_WMPART) * (SZ)( room - def->room ));
	def->part = t;
	def->room = room;

	return E_OK;
}

EXPORT T_WMPANEL *wm_panel_new( INT room )
{
	T_WMPANEL	*def;

	if ( room < 0 ) {
		return NULL;
	}
	def = (T_WMPANEL *)Kcalloc(1, sizeof(T_WMPANEL));
	if ( def != NULL && pn_room(def, room) < E_OK ) {
		Kfree(def);
		def = NULL;
	}
	return def;
}

EXPORT T_WMPART *wm_panel_part_add( T_WMPANEL *def )
{
	T_WMPART	*pt;

	if ( def == NULL ) {
		return NULL;
	}
	if ( def->npart < 0 || def->npart >= PN_ROOM_TOP
	  || ( def->part == NULL && def->room > 0 ) || def->npart > def->room
	  || pn_room(def, def->npart + 1) < E_OK ) {
		def->lost = TRUE;		/* opening it says so: no panel stands with a part missing */
		return NULL;
	}
	pt = &def->part[def->npart++];
	knl_memset(pt, 0, sizeof(*pt));

	return pt;
}

EXPORT void wm_panel_free( T_WMPANEL *def )
{
	if ( def == NULL ) {
		return;
	}
	pn_def_drop(def);
	Kfree(def);
}

EXPORT ER wm_panel_field( INT pid, INT num, INT field, INT *p_value )
{
	PANEL		*p;
	T_WMPART	*pt;
	ER		er = E_PAR;

	pn_lock();
	p = pn_of(pid);
	if ( p == NULL ) {
		er = E_ID;
	} else if ( ( pt = part_of(p, num) ) != NULL && p_value != NULL
		 && field >= 0 && field < WM_PT_SBROOM(pt) ) {
		*p_value = WM_PT_SB(pt)[field].v;
		er = E_OK;
	}
	pn_unlock();

	return er;
}

LOCAL ER wm_panel_set_field_u( INT pid, INT num, INT field, INT value );

EXPORT ER wm_panel_set_field( INT pid, INT num, INT field, INT value )
{
	ER	res;

	pn_lock();
	res = wm_panel_set_field_u(pid, num, field, value);
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_set_field_u( INT pid, INT num, INT field, INT value )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;
	T_WMSBF		*sb;

	if ( p == NULL ) {
		return E_ID;
	}
	pt = part_of(p, num);
	if ( pt == NULL || field < 0 ) {
		return E_PAR;
	}
	sb = wm_part_sb_room(pt, field + 1);
	if ( sb == NULL ) {
		return E_NOMEM;
	}
	if ( sb[field].lo != sb[field].hi ) {
		if ( value < sb[field].lo ) value = sb[field].lo;
		if ( value > sb[field].hi ) value = sb[field].hi;
	}
	sb[field].v = value;

	return E_OK;
}

LOCAL ER wm_panel_text_u( INT pid, INT num, UB *buf, INT max );

EXPORT ER wm_panel_text( INT pid, INT num, UB *buf, INT max )
{
	ER	res;

	pn_lock();
	res = wm_panel_text_u(pid, num, buf, max);
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_text_u( INT pid, INT num, UB *buf, INT max )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;

	if ( p == NULL ) {
		return E_ID;
	}
	pt = part_of(p, num);
	if ( pt == NULL || buf == NULL || max <= 0 ) {
		return E_PAR;
	}
	field_put(buf, max, WM_PT_TEXT_S(pt), tlen(WM_PT_TEXT_S(pt)));

	return E_OK;
}

EXPORT INT knl_pn_label( INT pid, INT i, UB **p_buf )
{
	PANEL		*p;
	INT		n;
	UB		*b;

	*p_buf = NULL;
	pn_lock();
	p = pn_of(pid);
	if ( p == NULL || i < 0 || i >= p->def.npart ) {
		pn_unlock();
		return E_ID;
	}
	n = tlen(WM_PT_LABEL_S(&p->def.part[i]));
	b = bytes_dup(WM_PT_LABEL_S(&p->def.part[i]), (SZ)n, (SZ)n + 1);
	pn_unlock();
	if ( b == NULL ) {
		return E_NOMEM;
	}
	*p_buf = b;
	return n;
}

EXPORT INT wm_panel_text_all( INT pid, INT num, UB **p_buf )
{
	PANEL		*p;
	T_WMPART	*pt;
	INT		n;
	UB		*b;

	if ( p_buf == NULL ) {
		return E_PAR;
	}
	*p_buf = NULL;
	pn_lock();
	p = pn_of(pid);
	pt = ( p != NULL ) ? part_of(p, num) : NULL;
	if ( pt == NULL ) {
		pn_unlock();
		return ( p == NULL ) ? E_ID : E_PAR;
	}
	n = tlen(WM_PT_TEXT_S(pt));
	b = bytes_dup(WM_PT_TEXT_S(pt), (SZ)n, (SZ)n + 1);
	pn_unlock();
	if ( b == NULL ) {
		return E_NOMEM;
	}
	*p_buf = b;
	return n;
}

LOCAL ER wm_panel_set_text_u( INT pid, INT num, CONST UB *str );

EXPORT ER wm_panel_set_text( INT pid, INT num, CONST UB *str )
{
	ER	res;

	pn_lock();
	res = wm_panel_set_text_u(pid, num, str);
	pn_unlock();
	return res;
}

LOCAL ER wm_panel_set_text_u( INT pid, INT num, CONST UB *str )
{
	PANEL		*p = pn_of(pid);
	T_WMPART	*pt;

	if ( p == NULL ) {
		return E_ID;
	}
	pt = part_of(p, num);
	if ( pt == NULL || str == NULL ) {
		return E_PAR;
	}
	if ( WM_PT_KIND(pt->type) == WM_PT_LABEL ) {
		return wm_part_set_label(pt, str, -1);	/* words alone: what they say */
	}
	return wm_part_set_text(pt, str, -1);
}

EXPORT INT wm_panel_self_check( void )
{
	INT	faults = 0;
	INT	i, j, k;

	pn_lock();
	for ( i = 0; i < pn_n; i++ ) {
		PANEL	*p = pn_tab[i];
		INT	w, h;

		if ( !p->used ) {
			continue;
		}
		w = p->def.r.right - p->def.r.left;
		h = p->def.r.bottom - p->def.r.top;
		if ( p->scr >= 0 ) {
			h = p->full_h;		/* a scrolling sheet's parts are inside the panel as defined */
		}
		for ( j = 0; j < p->def.npart; j++ ) {
			T_WMPART *a = &p->def.part[j];

			/* every part is inside the panel it belongs to */
			if ( a->r.left < 0 || a->r.top < 0
			  || a->r.right > w || a->r.bottom > h ) {
				faults++;
			}
			if ( a->r.right <= a->r.left || a->r.bottom <= a->r.top ) {
				faults++;
			}
			/* no two parts of one panel answer to the same number */
			for ( k = j + 1; k < p->def.npart; k++ ) {
				if ( a->num != 0 && p->def.part[k].num == a->num ) {
					faults++;
				}
			}
			/* at most one choice of a group is on */
			if ( WM_PT_KIND(a->type) == WM_PT_CHOICE && a->value != 0 ) {
				for ( k = 0; k < p->def.npart; k++ ) {
					if ( k != j
					  && WM_PT_KIND(p->def.part[k].type) == WM_PT_CHOICE
					  && p->def.part[k].group == a->group
					  && p->def.part[k].value != 0 ) {
						faults++;
					}
				}
			}
		}
	}
	pn_unlock();

	return faults;
}
