/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pndef.c
 *	Panels made from a data box object (design 18.15)
 *
 *	A data box is an object whose record 0 is xmlTAD with a <databox>
 *	element holding numbered <panel>s. A panel says its size, its name
 *	(what the window showing it is called) and what it is for, and holds
 *	its parts in the order they are drawn:
 *
 *	  <tags num rect inner value scroll down view><tag>＠名前</tag><tag>子名</tag>...</tags>
 *	  <text x y>words</text>			words on the base line y
 *	  <label num rect>words</label>			words in the middle of the rectangle
 *	  <box num rect max jp ascii digits>letters</box>
 *	  <secret num rect max/>			a box whose letters are hidden
 *	  <number num rect value/>
 *	  <serial num rect zero blank><f w lo hi zero left/>.<n w><name/>..</n></serial>
 *	  <switch num rect value>name</switch>		on or off
 *	  <button num rect answer emph pict>name</button>	pushed; pict="0_N.png" its
 *						picture, a PNG resource of the data box
 *	  <choice num rect group value>name</choice>	one of a group of selector switches:
 *						the parts of one group are a choice of one
 *	  <swatch num rect group/>			a colour, chosen by pressing it
 *	  <select num rect value across nosel double><name/>...</select>
 *	  <list num rect value cols><name/>...</list>
 *	  <popup num rect value emph cols><name/>...</popup>	one name, chosen from a list
 *	  <volume num rect lo hi value across emph box/>	box: its number box's num
 *	  <line rect/>
 *
 *	Every part may say sheet="n", the tag it is shown under, and
 *	off="true" when it cannot be worked. A rectangle is "l,t,r,b".
 *	Tags that say scroll="true" make their sheets scroll when the
 *	window leaves the panel shorter than it is defined: the panel ends
 *	at the window's foot, and the parts of the sheet shown move in what
 *	is left of the sheet, under the window's right bar. A part that
 *	says foot="true" -- the row of buttons along a sheet's foot, with
 *	whatever stands in that row -- does not scroll: it rises with the
 *	panel's foot and stays in sight, and the sheet scrolls above it.
 *	Tags that say down="true" stand one under another down the sheet's
 *	left side; view="true" says the program draws in the sheet itself,
 *	and its window is told to draw it again whenever the panel is drawn.
 *	A list, a selector or a pop-up whose names are parted into columns
 *	by tabs may say cols="0,72r,96": each column's width in pixels from
 *	the left, 0 for an equal share of what the others leave, and r
 *	after a width for a column set against its right end.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/ob.h>
#include <ts/part.h>
#include <ts/tad.h>
#include <ts/om.h>
#include <ts/uuid.h>
#include "pdraw.h"
#include <ts/dlog.h>

LOCAL BOOL str_same( CONST UB *a, CONST char *b )
{
	while ( *a != 0 && *a == (UB)*b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == 0 && *b == 0 );
}

LOCAL BOOL is( CONST T_TADNODE *nd, CONST char *name )
{
	return (BOOL)( nd->kind == TAD_ND_ELEM && nd->name != NULL && str_same(nd->name, name) );
}

LOCAL INT num( CONST T_TADNODE *nd, CONST char *name, INT dflt )
{
	CONST UB *v = tad_attr(nd, name);
	INT	x = 0;
	BOOL	neg = FALSE;

	if ( v == NULL ) {
		return dflt;
	}
	if ( *v == '-' ) {
		neg = TRUE;
		v++;
	}
	while ( *v >= '0' && *v <= '9' ) {
		x = x * 10 + ( *v++ - '0' );
	}
	return neg ? -x : x;
}

LOCAL BOOL yes( CONST T_TADNODE *nd, CONST char *name )
{
	CONST UB *v = tad_attr(nd, name);

	return (BOOL)( v != NULL && ( str_same(v, "true") || str_same(v, "1") ) );
}

/* "l,t,r,b" */
LOCAL BOOL rect( CONST T_TADNODE *nd, CONST char *name, T_DPRECT *r )
{
	CONST UB *v = tad_attr(nd, name);
	INT	a[4], k;

	if ( v == NULL ) {
		return FALSE;
	}
	for ( k = 0; k < 4; k++ ) {
		BOOL	neg = FALSE;

		a[k] = 0;
		while ( *v == ' ' || *v == ',' ) v++;
		if ( *v == '-' ) {
			neg = TRUE;
			v++;
		}
		if ( *v < '0' || *v > '9' ) {
			return FALSE;
		}
		while ( *v >= '0' && *v <= '9' ) {
			a[k] = a[k] * 10 + ( *v++ - '0' );
		}
		if ( neg ) a[k] = -a[k];
	}
	r->left = a[0];
	r->top = a[1];
	r->right = a[2];
	r->bottom = a[3];
	return TRUE;
}

/*
 * The words directly inside an element, line ends and tabs left out,
 * into out when it is given (room for them all and a nought): how many
 * bytes they are
 */
LOCAL INT words_in( CONST T_TADNODE *nd, UB *out )
{
	CONST T_TADNODE	*c;
	INT		n = 0;

	for ( c = nd->first; c != NULL; c = c->next ) {
		CONST UB *t = c->text;

		if ( c->kind != TAD_ND_TEXT || t == NULL ) {
			continue;
		}
		for ( ; *t != 0; t++ ) {
			if ( *t != '\n' && *t != '\r' && *t != '\t' ) {
				if ( out != NULL ) out[n] = *t;
				n++;
			}
		}
	}
	if ( out != NULL ) out[n] = 0;
	return n;
}

/* The words as long as they are, allocated (Kfree): NULL when there is not the memory */
LOCAL UB *words( CONST T_TADNODE *nd )
{
	UB	*w = (UB *)Kmalloc((SZ)words_in(nd, NULL) + 1);

	if ( w != NULL ) {
		(void)words_in(nd, w);
	}
	return w;
}

/*
 * The <name>s of an element put after the part's names: how many, and
 * in *p_at where the first of them went; *p_lost set when one could not
 * be kept
 */
LOCAL INT names( T_WMPART *pt, CONST T_TADNODE *nd, INT *p_at, CONST char *tag, BOOL *p_lost )
{
	CONST T_TADNODE	*c;
	UB		*w;
	INT		n = 0, at;

	*p_at = 0;
	for ( c = nd->first; c != NULL; c = c->next ) {
		if ( !is(c, tag) ) {
			continue;
		}
		w = words(c);
		at = ( w != NULL ) ? wm_part_name(pt, w) : E_NOMEM;
		if ( w != NULL ) Kfree(w);
		if ( at < 0 ) {
			*p_lost = TRUE;
			break;
		}
		if ( n == 0 ) {
			*p_at = at;
		}
		n++;
	}
	return n;
}

/* The words of an element as the part's label, whole: FALSE for no memory */
LOCAL BOOL label( T_WMPART *pt, CONST T_TADNODE *nd )
{
	UB	*w = words(nd);
	ER	er = ( w != NULL ) ? wm_part_set_label(pt, w, -1) : E_NOMEM;

	if ( w != NULL ) Kfree(w);
	return (BOOL)( er >= E_OK );
}

/* Fields along a line: the label with a run of hashes for each field */
LOCAL void serial( T_WMPART *pt, CONST T_TADNODE *nd, BOOL *p_lost )
{
	CONST T_TADNODE	*c;
	INT		n = 0, f = 0, k, len = 1, nf = 0;
	UB		*lab;
	T_WMSBF		*sb = NULL;

	/* how long the label is and how many fields there are, every one of them */
	for ( c = nd->first; c != NULL; c = c->next ) {
		if ( c->kind == TAD_ND_TEXT && c->text != NULL ) {
			len += (INT)knl_strlen((CONST char *)c->text);
		} else if ( is(c, "f") || is(c, "n") ) {
			INT	w = num(c, "w", 2);

			len += ( w > 0 ? w : 0 ) + 1;
			nf++;
		}
	}
	lab = (UB *)Kmalloc((SZ)len);
	if ( lab == NULL || ( nf > 0 && ( sb = wm_part_sb_room(pt, nf) ) == NULL ) ) {
		if ( lab != NULL ) Kfree(lab);
		*p_lost = TRUE;
		pt->sb_n = 0;
		return;
	}
	for ( c = nd->first; c != NULL; c = c->next ) {
		if ( c->kind == TAD_ND_TEXT && c->text != NULL ) {
			CONST UB *t = c->text;

			while ( *t != 0 && n < len - 1 ) {
				if ( *t != '\n' && *t != '\r' && *t != '\t' && *t != '#' ) {
					lab[n++] = *t;
				}
				t++;
			}
			continue;
		}
		if ( !is(c, "f") && !is(c, "n") ) {
			continue;
		}
		sb[f].w = num(c, "w", 2);
		for ( k = 0; k < sb[f].w && n < len - 1; k++ ) {
			lab[n++] = '#';
		}
		if ( is(c, "f") ) {
			sb[f].lo = num(c, "lo", 0);
			sb[f].hi = num(c, "hi", 0);
			sb[f].v = num(c, "value", sb[f].lo);
			if ( yes(c, "zero") ) sb[f].f |= SBF_ZERO;
			if ( yes(c, "left") ) sb[f].f |= SBF_LEFT;
		} else {
			INT	at, cnt = names(pt, c, &at, "name", p_lost);

			sb = WM_PT_SB(pt);	/* the names are kept beside the table, which stays where it is */
			sb[f].f = SBF_NAMES;
			sb[f].pool = at;
			sb[f].lo = 0;
			sb[f].hi = ( cnt > 0 ) ? cnt - 1 : 0;
			sb[f].v = num(c, "value", 0);
		}
		f++;
		/* two fields side by side are kept apart */
		if ( c->next != NULL && ( is(c->next, "f") || is(c->next, "n") ) && n < len - 1 ) {
			lab[n++] = ' ';
		}
	}
	lab[n] = 0;
	if ( wm_part_set_label(pt, lab, n) < E_OK ) {
		*p_lost = TRUE;
	}
	Kfree(lab);
	pt->sb_n = f;
	pt->sb_at = 0;
}

/* The widths a list's columns are given, cols="0,72r,96" (w and f of the fields, sb_n) */
LOCAL void cols( T_WMPART *pt, CONST T_TADNODE *nd )
{
	CONST UB *v = tad_attr(nd, "cols");
	INT	k = 0, n = 0, i;
	T_WMSBF	*sb;

	pt->sb_n = 0;
	if ( v == NULL || *v == 0 ) {
		return;
	}
	/* as many widths as are written */
	for ( n = 1, i = 0; v[i] != 0; i++ ) {
		if ( v[i] == ',' ) n++;
	}
	sb = wm_part_sb_room(pt, n);
	if ( sb == NULL ) {
		DLOG(WM, (UB *)"pndef: no memory for the widths of %d columns: the widths come from the names\n", n);
		return;
	}
	while ( *v != 0 && k < n ) {
		INT	w = 0;

		while ( *v == ' ' ) v++;
		while ( *v >= '0' && *v <= '9' ) w = w * 10 + ( *v++ - '0' );
		sb[k].w = w;
		sb[k].f = 0;
		while ( *v != 0 && *v != ',' ) {
			if ( *v == 'r' || *v == 'R' ) sb[k].f |= SBF_RIGHT;
			v++;
		}
		k++;
		if ( *v == ',' ) v++;
	}
	pt->sb_n = k;
}

/* The part last added taken off again, with whatever names it was given */
LOCAL void unadd( T_WMPANEL *def )
{
	T_WMPART	*pt = &def->part[def->npart - 1];

	pd_names_free(pt->names);
	wm_part_long_free(pt);
	knl_memset(pt, 0, sizeof(*pt));
	def->npart--;
}

/*
 * One element of a <panel> as a part, appended: E_OK, also for what is
 * not a part (nothing is added), or E_NOMEM when the table of parts
 * could not be made larger.
 */
LOCAL ER part( T_WMPANEL *def, CONST T_TADNODE *nd, CONST TS_UUID *box )
{
	T_WMPART	*pt;
	BOOL		lost = FALSE;
	INT		at;

	if ( nd->kind != TAD_ND_ELEM ) {
		return E_OK;
	}
	pt = wm_panel_part_add(def);
	if ( pt == NULL ) {
		return E_NOMEM;
	}
	pt->num = num(nd, "num", 0);
	pt->sheet = num(nd, "sheet", 0);
	pt->sb_at = -1;
	(void)rect(nd, "rect", &pt->r);
	if ( yes(nd, "off") ) pt->type |= P_DISABLE;
	if ( yes(nd, "emph") ) pt->type |= P_EMPHAS;
	if ( yes(nd, "across") ) pt->type |= P_HALIGN;
	if ( yes(nd, "foot") ) pt->type |= P_FOOT;

	if ( is(nd, "text") ) {
		INT	x = num(nd, "x", 0), y = num(nd, "y", 0);

		pt->type |= WM_PT_LABEL | P_BASE;
		if ( !label(pt, nd) ) lost = TRUE;
		pt->r.left = x;
		pt->r.top = y - 16;
		pt->r.right = def->r.right - def->r.left;
		pt->r.bottom = y + 4;
		if ( pt->r.right <= x ) pt->r.right = x + 1;
	} else if ( is(nd, "label") ) {
		/* words in the middle of the rectangle's height, four in from its left */
		pt->type |= WM_PT_LABEL;
		if ( !label(pt, nd) ) lost = TRUE;
	} else if ( is(nd, "tags") ) {
		pt->type |= TG_PARTS;
		if ( yes(nd, "scroll") ) pt->type |= P_SCROLL;
		if ( yes(nd, "down") ) pt->type |= P_DOWN;
		if ( yes(nd, "view") ) pt->type |= P_VIEW;
		(void)rect(nd, "inner", &pt->inner);
		pt->count = names(pt, nd, &at, "tag", &lost);
		pt->value = num(nd, "value", 1);
	} else if ( is(nd, "box") || is(nd, "secret") ) {
		pt->type |= is(nd, "box") ? TB_PARTS : XB_PARTS;
		pt->max = num(nd, "max", 0);
		if ( yes(nd, "jp") ) pt->type |= P_JP;
		if ( yes(nd, "digits") ) pt->type |= P_DIGITS;
		if ( yes(nd, "ascii") ) pt->type |= P_ASCII;
		{
			UB	*w = words(nd);

			if ( w == NULL || wm_part_set_text(pt, w, -1) < E_OK ) lost = TRUE;
			if ( w != NULL ) Kfree(w);
		}
	} else if ( is(nd, "number") ) {
		pt->type |= NB_PARTS;
		pt->value = num(nd, "value", 0);
	} else if ( is(nd, "serial") ) {
		pt->type |= SB_PARTS;
		if ( yes(nd, "zero") ) pt->type |= P_ZERO;
		if ( yes(nd, "blank") ) pt->type |= P_BLANK;
		serial(pt, nd, &lost);
	} else if ( is(nd, "switch") ) {
		pt->type |= AS_PARTS;
		pt->value = num(nd, "value", 0);
		if ( !label(pt, nd) ) lost = TRUE;
	} else if ( is(nd, "button") ) {
		CONST UB *a = tad_attr(nd, "answer");
		CONST UB *pict = tad_attr(nd, "pict");

		pt->type |= MS_PARTS;
		if ( !label(pt, nd) ) lost = TRUE;
		pt->answer = ( a == NULL ) ? WM_ANS_NONE : str_same(a, "ok") ? WM_ANS_OK
			   : str_same(a, "cancel") ? WM_ANS_CANCEL : WM_ANS_NONE;
		if ( pict != NULL && pict[0] != 0 ) {
			/* its picture, kept where a box keeps its letters: the resource's href */
			char	us[TS_UUID_STRLEN + 1];
			INT	k = 0, i, pn;
			UB	*h;

			for ( pn = 0; pict[pn] != 0; pn++ ) ;
			h = (UB *)Kmalloc(sizeof(us) + 1 + (SZ)pn + 1);
			if ( h == NULL ) {
				lost = TRUE;
			} else if ( ts_uuid_to_str(box, us, sizeof(us)) >= E_OK ) {
				/* "<uuid>_<pict>", whole: a name cut short would be another picture's */
				for ( i = 0; us[i] != 0; i++ ) h[k++] = (UB)us[i];
				h[k++] = '_';
				for ( i = 0; i < pn; i++ ) h[k++] = pict[i];
				h[k] = 0;
				pt->label[0] = 0;
				if ( wm_part_set_text(pt, h, k) < E_OK ) {
					lost = TRUE;
				} else {
					knl_pn_pict_load(WM_PT_TEXT_S(pt));
				}
			}
			if ( h != NULL ) Kfree(h);
		}
	} else if ( is(nd, "choice") ) {
		/* one of a group of selector switches, each its own part, one of them on (WM_PT_CHOICE) */
		pt->type |= WM_PT_CHOICE;
		pt->count = 0;
		pt->group = num(nd, "group", 0);
		pt->value = num(nd, "value", 0);
		if ( !label(pt, nd) ) lost = TRUE;
	} else if ( is(nd, "swatch") ) {
		pt->type |= WM_PT_SWATCH;
		pt->group = num(nd, "group", 0);
		pt->colour = 0x00FFFFFFU;
	} else if ( is(nd, "select") || is(nd, "list") ) {
		pt->type |= is(nd, "select") ? WS_PARTS : SS_PARTS;
		if ( yes(nd, "nosel") ) pt->type |= P_NOSEL;
		if ( yes(nd, "double") ) pt->type |= P_DOUBLE;
		pt->count = names(pt, nd, &at, "name", &lost);
		pt->value = num(nd, "value", 0);
		pt->now = num(nd, "now", 0);
		pt->top = 1;
		cols(pt, nd);
		if ( is(nd, "select") && pt->count == 0 ) {
			unadd(def);		/* a selector with no names is nothing */
			return E_OK;
		}
	} else if ( is(nd, "popup") ) {
		/* its names may also be set only once the panel is open */
		pt->type |= WM_PT_POPUP;
		pt->count = names(pt, nd, &at, "name", &lost);
		pt->value = num(nd, "value", ( pt->count > 0 ) ? 1 : 0);
		cols(pt, nd);
	} else if ( is(nd, "volume") ) {
		pt->type |= VL_PARTS;
		pt->lo = num(nd, "lo", 0);
		pt->hi = num(nd, "hi", 100);
		pt->value = num(nd, "value", pt->lo);
		pt->sub = num(nd, "box", 0);
	} else if ( is(nd, "icon") ) {
		pt->type |= WM_PT_ICON;
		if ( !label(pt, nd) ) lost = TRUE;
	} else if ( is(nd, "line") ) {
		pt->type |= WM_PT_LINE;
		if ( pt->r.bottom <= pt->r.top ) pt->r.bottom = pt->r.top + 1;
		if ( pt->r.right <= pt->r.left ) pt->r.right = pt->r.left + 1;
	} else {
		unadd(def);			/* not a part */
	}
	if ( lost ) {
		def->lost = TRUE;		/* opening it says so: no panel stands with its words cut */
		return E_NOMEM;
	}
	return E_OK;
}

LOCAL CONST char *pn_kinds[] = { "plain", "warn", "fatal", "bare" };

EXPORT ER knl_pn_load( CONST TS_UUID *box, INT n, T_WMPANEL *def, UB *title, INT tmax )
{
	CONST T_TADNODE	*db = NULL, *c, *pn = NULL;
	T_TAD		*doc = NULL;
	UB		*rec;
	SZ		size = 0;
	ER		er;
	INT		k;

	if ( box == NULL || def == NULL || def->npart < 0 || def->npart > def->room ) {
		return E_PAR;
	}
	/*
	 * nought from the start but its table, its parts let go, so that a
	 * definition not loaded is one wm_panel_free lets go
	 */
	{
		T_WMPART	*t = def->part;
		INT		room = def->room;

		for ( k = 0; t != NULL && k < def->npart; k++ ) {
			pd_names_free(t[k].names);
			wm_part_long_free(&t[k]);
			knl_memset(&t[k], 0, sizeof(t[k]));
		}
		knl_memset(def, 0, sizeof(*def));
		def->part = t;
		def->room = room;
	}
	rec = knl_obj_record(box, 0, &size);
	if ( rec == NULL ) {
		return E_NOEXS;
	}
	er = tad_parse(rec, size, NULL, &doc);
	if ( er >= E_OK ) {
		for ( c = tad_root(doc)->first; c != NULL && db == NULL; c = c->next ) {
			if ( is(c, "databox") ) db = c;
		}
		for ( c = ( db != NULL ) ? db->first : NULL; c != NULL && pn == NULL; c = c->next ) {
			if ( is(c, "panel") && num(c, "num", -1) == n ) pn = c;
		}
		er = ( pn != NULL ) ? E_OK : E_NOEXS;
	}
	if ( er >= E_OK ) {
		CONST UB *kind = tad_attr(pn, "kind");

		def->num = n;
		def->box = *box;		/* the definition it is made from, which a script names it by */
		def->defnum = n;
		if ( !rect(pn, "rect", &def->r) || def->r.right <= def->r.left
		  || def->r.bottom <= def->r.top ) {
			er = E_OBJ;
		}
		for ( k = 0; kind != NULL && k < 4; k++ ) {
			if ( str_same(kind, pn_kinds[k]) ) def->kind = (UINT)k;
		}
		if ( title != NULL && tmax > 0 ) {
			CONST UB *t = tad_attr(pn, "title");
			INT	 i = 0;

			while ( t != NULL && t[i] != 0 && i < tmax - 1 ) {
				title[i] = t[i];
				i++;
			}
			while ( i > 0 && t != NULL && t[i] != 0 && ( t[i] & 0xC0 ) == 0x80 ) i--;	/* at a letter's end */
			title[i] = 0;
		}
		for ( c = pn->first; er >= E_OK && c != NULL; c = c->next ) {
			er = part(def, c, box);
		}
	}
	if ( doc != NULL ) tad_free(doc);
	Kfree(rec);
	return er;
}
