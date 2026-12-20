/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	con_box.c
 *	コンソール: the place it is in (design 16.5.19)
 *
 *	The place is a real object whose record 0 links to others -- any
 *	such object, a box or a plain one -- and the way it was reached: the
 *	objects from "/" (SYSDEF_ROOT) down to it, kept as it goes, so that
 *	".." goes back up the way it came. It starts in bin (SYSDEF_BIN), a
 *	plain object "/" links to. A path names the links one after another
 *	by their objects' names, '/' between them; one that starts with '/'
 *	starts at "/"; ".." is the one before, "." this one; a
 *	UUID names that object itself. '\' takes the
 *	next letter as it is, a '/' or a space in a name among them. Names
 *	are compared with the full-width forms of ASCII taken as ASCII, as
 *	they are typed in either.
 */

#include "console.h"
#include <ts/json.h>
#include <ts/fs.h>
#include <ts/psx.h>

#define SHORT_ID	8		/* hex digits a UUID is shown by when there is no name */

/* What an object is, for the list and for finding a program */
#define K_OTHER		0
#define K_BOX		1
#define K_PROG		2

typedef struct {
	TS_UUID	u;
	UINT	type;
	UB	*name;			/* whole, in the line's memory (cm_name); "" none */
	UINT	kind;			/* K_* */
	CONST char *label;		/* what it is, in words */
	BOOL	exec;			/* a program with an executable */
	BOOL	link;			/* a symbolic link of the file layer (tessronos.file.link) */
	INT	execrec;		/* the record that holds it */
	INT	nrec;
	UD	size;
	BOOL	noatr;			/* the caller may not read its metadata */
	BOOL	nodata;			/* the caller may not read its records */
} ENT;

/*
 * The way from "/" down to the place, as deep as it goes: way[0] "/",
 * way[depth - 1] here, in room held for way_cap of them (way_room)
 */
LOCAL TS_UUID	way_base[2];		/* "/" and bin, where it starts */
LOCAL TS_UUID	*way = way_base;
LOCAL INT	way_cap = 2;
LOCAL INT	depth;
LOCAL TS_UUID	sysbox, binobj;
LOCAL UB	*here = NULL;		/* the place's name as shown, held (cm_hold) across lines */

/* ---------------------------------------------------------------- small helpers */

LOCAL BOOL same_uuid( CONST TS_UUID *a, CONST TS_UUID *b )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		if ( a->b[i] != b->b[i] ) return FALSE;
	}
	return TRUE;
}

LOCAL INT uuid_text( CONST TS_UUID *u, UB *out, INT digits )
{
	static CONST char hex[] = "0123456789abcdef";
	INT	i, n = 0;

	for ( i = 0; i < 16 && n < digits + 4; i++ ) {
		if ( i == 4 || i == 6 || i == 8 || i == 10 ) out[n++] = '-';
		out[n++] = (UB)hex[u->b[i] >> 4];
		out[n++] = (UB)hex[u->b[i] & 15];
		if ( digits == SHORT_ID && n >= SHORT_ID ) break;
	}
	out[n] = 0;
	return n;
}

/* A word that is a UUID, "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx" */
LOCAL BOOL is_uuid( CONST UB *s, TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < TS_UUID_STRLEN; i++ ) {
		UB	c = s[i];
		BOOL	dash = (BOOL)( i == 8 || i == 13 || i == 18 || i == 23 );

		if ( dash ? ( c != '-' )
			  : !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ) ) ) {
			return FALSE;
		}
	}
	return (BOOL)( s[i] == 0 && lt_uuid((CONST char *)s, u) >= E_OK );
}

LOCAL INT ustrlen( CONST UB *s )
{
	return (INT)strlen((CONST char *)s);
}

LOCAL void ucopy( UB *d, CONST UB *s, INT max )
{
	INT	i;

	for ( i = 0; s[i] != 0 && i < max - 1; i++ ) d[i] = s[i];
	d[i] = 0;
}

/*
 * The name of an object as it is shown: its own, whole, or the head of
 * its UUID when it has none (in the line's memory)
 */
LOCAL CONST UB *shown_name( CONST ENT *e )
{
	UB	*out;

	if ( e->name[0] != 0 ) {
		return e->name;
	}
	out = (UB *)cm_take(1 + SHORT_ID + 8);
	if ( out == NULL ) {
		cm_no_memory();
		return (CONST UB *)"(…)";
	}
	out[0] = '(';
	(void)uuid_text(&e->u, out + 1, SHORT_ID);
	ucopy(out + 1 + SHORT_ID, (CONST UB *)"…)", 8);
	return out;
}

/* ---------------------------------------------------------------- what an object is */

/*
 * What the metadata says, a member at a time (ob_get_atv): the console
 * keeps no memory to read the metadata whole into, however long it is.
 * Whether the member is there; a string of it into out (without its
 * quotes, "" when it is longer than out has room for); a number of it.
 */
LOCAL BOOL atv_has( ID key, CONST char *path )
{
	SZ	asz = 0;

	return (BOOL)( ob_get_atv(key, (CONST UB *)path, NULL, 0, &asz) >= E_OK );
}

LOCAL BOOL atv_str( ID key, CONST char *path, UB *out, INT max )
{
	UB	b[64];
	SZ	asz = 0;
	INT	i;

	out[0] = 0;
	if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b), &asz) < E_OK
	  || asz < 2 || asz > (SZ)sizeof(b) || b[0] != '"' || b[asz - 1] != '"' || asz - 2 >= max ) {
		return FALSE;
	}
	for ( i = 0; i < (INT)asz - 2; i++ ) out[i] = b[i + 1];
	out[i] = 0;
	return TRUE;
}

LOCAL INT atv_num( ID key, CONST char *path, INT dflt )
{
	UB	b[24];
	SZ	asz = 0;
	INT	i, v = 0;

	if ( ob_get_atv(key, (CONST UB *)path, b, sizeof(b), &asz) < E_OK || asz <= 0 || asz >= (SZ)sizeof(b) ) {
		return dflt;
	}
	for ( i = 0; i < (INT)asz && b[i] >= '0' && b[i] <= '9'; i++ ) v = v * 10 + ( b[i] - '0' );
	return ( i == (INT)asz ) ? v : dflt;
}

LOCAL void look_at( CONST TS_UUID *u, ENT *e )
{
	T_OBREF	r;
	UB	kind[24];
	ID	key;

	memset(e, 0, sizeof(*e));
	e->u = *u;
	e->name = (UB *)"";
	e->label = "実身";
	e->execrec = 1;
	if ( ob_ref_obj(u, &r) < E_OK ) {
		e->label = "見えない実身";
		return;
	}
	e->type = r.type;
	{
		UB	*nm = cm_name(u);

		if ( nm != NULL ) e->name = nm;
	}
	e->nrec = r.nrec;
	e->size = r.size;
	if ( r.type != OB_T_STORAGE ) {
		e->label = ( r.type == OB_T_DEVICE ) ? "デバイス" : ( r.type == OB_T_PROCESS ) ? "プロセス"
			 : ( r.type == OB_T_CHANNEL ) ? "通信" : ( r.type == OB_T_WINDOW ) ? "ウインドウ" : "実身";
		return;
	}
	/* asked, not tried: an object the caller may not read is listed as such, not opened to be refused */
	e->noatr = (BOOL)( ob_acc_obj(u, OB_OP_ATRRD) < E_OK );
	e->nodata = (BOOL)( ob_acc_obj(u, OB_OP_READ) < E_OK );
	if ( e->noatr ) {
		return;
	}
	key = ob_opn_obj(u, OB_OP_ATRRD);
	if ( key <= 0 ) {
		return;
	}
	/* the boxes the kernel takes as directories (their x to look a name up in them) */
	if ( atv_has(key, "applist.virtual-object-list") || atv_has(key, "applist.base-file-manager")
	  || atv_has(key, "applist.accessory-box") ) {
		e->kind = K_BOX;
		e->label = "実身";
	}
	if ( atv_has(key, "tessronos.program") ) {
		e->kind = K_PROG;
		e->label = "プログラム";
		if ( atv_str(key, "tessronos.program.kind", kind, sizeof(kind)) && kind[0] != 0 ) {
			e->label = lt_same(kind, "command") ? "コマンド"
				 : lt_same(kind, "accessory") ? "小物"
				 : lt_same(kind, "app") ? "アプリ"
				 : lt_same(kind, "utility") ? "ツール" : "プログラム";
		}
	}
	e->link = atv_has(key, "tessronos.file.link");
	if ( atv_has(key, "tessronos.exec") ) {
		e->exec = TRUE;
		e->execrec = atv_num(key, "tessronos.exec.record", 1);
		if ( e->kind != K_PROG ) {
			e->kind = K_PROG;
			e->label = "プログラム";
		}
	}
	ob_cls_obj(key);
}

/* Whether the executable a program names is there and is an ELF */
LOCAL BOOL has_elf( CONST ENT *e )
{
	UB	b[4];
	SZ	asz = 0;
	ID	key;
	BOOL	ok;

	if ( !e->exec ) return FALSE;
	key = ob_opn_obj(&e->u, OB_OP_READ);
	if ( key <= 0 ) return FALSE;
	ok = (BOOL)( ob_rea_rec(key, e->execrec, 0, b, 4, &asz) >= E_OK && asz == 4
		  && b[0] == 0x7F && b[1] == 'E' && b[2] == 'L' && b[3] == 'F' );
	ob_cls_obj(key);
	return ok;
}

/*
 * Whether the links of an object are its data, not the names of a
 * directory: an object known not to be a box. Its links are read with
 * its OB_OP_READ; a box's names are looked up with its OB_OP_EXEC (x),
 * listed with its OB_OP_READ (r), as the file layer does. An object
 * whose metadata the caller may not read is taken as a box.
 */
LOCAL BOOL links_are_data( CONST ENT *e )
{
	return (BOOL)( !e->noatr && e->kind != K_BOX );
}

/* Whether an object may be gone into: a box, or anything that links to others */
LOCAL BOOL enterable( CONST ENT *e )
{
	INT	cnt = 0;

	if ( e->type != OB_T_STORAGE || e->kind == K_PROG ) return FALSE;
	if ( !links_are_data(e) ) {
		return (BOOL)( !e->nodata || ob_acc_obj(&e->u, OB_OP_EXEC) >= E_OK );
	}
	if ( e->nodata ) return FALSE;	/* its links are in a record */
	return (BOOL)( ob_lst_lnk(&e->u, NULL, NULL, 0, &cnt) >= E_OK && cnt > 0 );
}

/*
 * The links of a box in the line's memory, every one (name NULL, the
 * box's OB_OP_READ) or those named so (ob_sch_lnk, the box's
 * OB_OP_EXEC): how many there are asked first, and asked again while
 * more came between; *p_n how many. NULL with *p_n 0 when there are
 * none, they may not be had or there is no memory.
 */
LOCAL TS_UUID *links_by( CONST TS_UUID *box, CONST UB *name, INT *p_n )
{
	TS_UUID	*l;
	INT	cnt = 0, all = 0;
	ER	er;

	*p_n = 0;
	er = ( name == NULL ) ? ob_lst_lnk(box, NULL, NULL, 0, &cnt) : ob_sch_lnk(box, name, NULL, 0, &cnt);
	if ( er < E_OK || cnt <= 0 ) return NULL;
	for ( ;; ) {
		l = (TS_UUID *)cm_take((SZ)sizeof(TS_UUID) * cnt);
		if ( l == NULL ) {
			cm_no_memory();
			return NULL;
		}
		er = ( name == NULL ) ? ob_lst_lnk(box, NULL, l, cnt, &all) : ob_sch_lnk(box, name, l, cnt, &all);
		if ( er < E_OK ) return NULL;
		if ( all <= cnt ) break;
		cnt = all;
	}
	*p_n = all;
	return l;
}

LOCAL TS_UUID *links_of( CONST TS_UUID *box, INT *p_n )
{
	return links_by(box, NULL, p_n);
}

/* Set by find_in: the box's names were not the caller's to look up */
LOCAL BOOL find_denied;

/*
 * Of links, the one whose object has the name (as con_same_name
 * compares): TRUE and what it is in e; with want_prog a program, or a
 * symbolic link, which may lead to one, first
 */
LOCAL BOOL pick_named( CONST TS_UUID *links, INT n, CONST UB *name, ENT *e, BOOL want_prog, BOOL *found )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		UB	*nm = cm_name(&links[i]);

		if ( nm == NULL || !con_same_name(nm, name) ) continue;
		look_at(&links[i], e);
		*found = TRUE;
		if ( !want_prog || e->kind == K_PROG || e->link ) return TRUE;
	}
	return FALSE;
}

/*
 * The link of an object whose object has the name: TRUE and what it is.
 * In a box the name is looked up with the box's x (ob_sch_lnk); the
 * full-width forms that con_same_name takes as ASCII are matched only
 * by going through every link, with the box's r as well. The links of
 * an object that is not a box (data) are read with its r.
 */
LOCAL BOOL find_in( CONST TS_UUID *box, CONST UB *name, ENT *e, BOOL want_prog, BOOL data )
{
	INT	n;
	TS_UUID	*links;
	BOOL	found = FALSE;

	find_denied = FALSE;
	if ( !data ) {
		if ( ob_acc_obj(box, OB_OP_EXEC) < E_OK ) {
			find_denied = TRUE;
			return FALSE;
		}
		links = links_by(box, name, &n);
		if ( pick_named(links, n, name, e, want_prog, &found) ) return TRUE;
		if ( ob_acc_obj(box, OB_OP_READ) < E_OK ) return found;
	}
	links = links_of(box, &n);
	if ( pick_named(links, n, name, e, want_prog, &found) ) return TRUE;
	return found;			/* none a program: e is the last that had the name */
}

/* ---------------------------------------------------------------- paths */

/* The next name of a path from *pp, the escapes taken off: its length, -1 at the end */
LOCAL INT next_part( CONST UB **pp, UB *out, INT max )
{
	CONST UB *p = *pp;
	INT	n = 0;

	if ( *p == 0 ) return -1;
	while ( *p != 0 && *p != '/' ) {
		if ( *p == '\\' && p[1] != 0 ) p++;
		if ( n < max - 1 ) out[n++] = *p;
		p++;
	}
	out[n] = 0;
	if ( *p == '/' ) p++;
	*pp = p;
	return n;
}

/*
 * Room held for the way, n deep, the objects of the way kept in it; FALSE
 * when there is no memory, the way as it was
 */
LOCAL BOOL way_room( INT n )
{
	INT	cap = ( way_cap > 0 ) ? way_cap : 64, i;
	TS_UUID	*w;

	if ( n <= way_cap ) return TRUE;
	while ( cap < n ) {
		if ( cap > 0x0FFFFFFF ) return FALSE;
		cap *= 2;
	}
	w = (TS_UUID *)cm_room((SZ)sizeof(TS_UUID) * cap);
	if ( w == NULL ) return FALSE;
	for ( i = 0; i < depth; i++ ) w[i] = way[i];
	if ( way != way_base ) cm_let_go((UB *)way);
	way = w;
	way_cap = cap;
	return TRUE;
}

/*
 * A path followed from the place, into *pw (in the line's memory, as
 * deep as the path goes) and *pd as way[] and depth are kept; e is what
 * it ends at. FALSE when it cannot be followed, with the reason said.
 */
LOCAL BOOL follow( CONST UB *path, TS_UUID **pw, INT *pd, ENT *e )
{
	UB		*part;
	CONST UB	*p = path;
	INT		d = depth, i, n, parts = 1, plen;
	TS_UUID		u, *w;

	/* each name of the path goes one deeper at most: room for the way that deep */
	for ( i = 0; path[i] != 0; i++ ) {
		if ( path[i] == '/' ) parts++;
	}
	plen = i + 1;
	part = (UB *)cm_take((SZ)plen);		/* a name of the path: no longer than the path */
	w = (TS_UUID *)cm_take((SZ)sizeof(TS_UUID) * ( depth + parts ));
	if ( part == NULL || w == NULL ) {
		cm_no_memory();
		return FALSE;
	}
	*pw = w;
	for ( i = 0; i < depth; i++ ) w[i] = way[i];
	if ( *p == '/' ) {
		d = 1;
		while ( *p == '/' ) p++;
	}
	look_at(&w[d - 1], e);
	while ( ( n = next_part(&p, part, plen) ) >= 0 ) {
		if ( n == 0 || lt_same(part, ".") ) continue;
		if ( lt_same(part, "..") && part[2] == 0 ) {
			if ( d > 1 ) d--;
			look_at(&w[d - 1], e);
			continue;
		}
		if ( !enterable(e) ) {
			say_u(e->name);
			say(": 仮身を持つ実身ではありません\n");
			return FALSE;
		}
		if ( is_uuid(part, &u) ) {
			look_at(&u, e);
			if ( e->type == 0 ) {
				say_u(part);
				say(": その実身はありません\n");
				return FALSE;
			}
		} else if ( !find_in(&w[d - 1], part, e, FALSE, links_are_data(e)) ) {
			if ( find_denied ) {
				say_u(e->name);
				say(": 中の名前を引く権限がありません\n");
			} else {
				say_u(part);
				say(": 見つかりません\n");
			}
			return FALSE;
		}
		w[d++] = e->u;
	}
	*pd = d;
	return TRUE;
}

EXPORT INT box_quote( CONST UB *name, UB *out, INT max )
{
	INT	n = 0;

	for ( ; *name != 0 && n < max - 2; name++ ) {
		if ( *name == ' ' || *name == '/' || *name == '"' || *name == '\\' ) out[n++] = '\\';
		out[n++] = *name;
	}
	out[n] = 0;
	return n;
}

/* ---------------------------------------------------------------- the place */

/* The place's name, held across lines; the one before kept when there is no memory for it */
LOCAL void set_here( void )
{
	ENT	e;
	UB	*h;

	look_at(&way[depth - 1], &e);
	h = cm_hold(shown_name(&e));
	if ( h != NULL ) {
		cm_let_go(here);
		here = h;
	} else {
		cm_no_memory();
	}
}

EXPORT void box_init( void )
{
	(void)ob_fnd_sys(SYSROLE_ROOT, SYSDEF_ROOT, &sysbox);
	(void)lt_uuid(SYSDEF_BIN, &binobj);
	way[0] = sysbox;
	way[1] = binobj;
	depth = 2;
	set_here();
}

EXPORT CONST UB *box_here_name( void )
{
	return ( here != NULL ) ? here : (CONST UB *)"";
}

/* The object the console is in */
EXPORT void box_here_uuid( TS_UUID *p_u )
{
	*p_u = way[( depth > 0 ) ? depth - 1 : 0];
}

/* The path from "/", each name whole and quoted (each letter at most two) */
EXPORT UB *box_where( void )
{
	CONST UB **nm;
	UB	*buf;
	SZ	len = 2;
	INT	i, n = 0;
	ENT	e;

	if ( depth <= 1 ) {
		return cm_dup((CONST UB *)"/");
	}
	nm = (CONST UB **)cm_take((SZ)sizeof(UB *) * depth);
	if ( nm == NULL ) {
		cm_no_memory();
		return NULL;
	}
	for ( i = 1; i < depth; i++ ) {
		look_at(&way[i], &e);
		nm[i] = shown_name(&e);
		len += 1 + 2 * (SZ)ustrlen(nm[i]);
	}
	buf = (UB *)cm_take(len);
	if ( buf == NULL ) {
		cm_no_memory();
		return NULL;
	}
	for ( i = 1; i < depth; i++ ) {
		buf[n++] = '/';
		n += box_quote(nm[i], buf + n, (INT)( len - n ));
	}
	buf[n] = 0;
	return buf;
}

EXPORT void cmd_pwd( void )
{
	UB	*p = box_where();

	if ( p != NULL ) say_u(p);
	say("\n");
}

EXPORT void cmd_cd( INT argc, UB **argv )
{
	TS_UUID	*w;
	INT	d, i;
	ENT	e;

	if ( argc < 2 ) {
		way[0] = sysbox;
		way[1] = binobj;
		depth = 2;
		set_here();
		return;
	}
	if ( !follow(argv[1], &w, &d, &e) ) return;
	if ( !enterable(&e) ) {
		say_u(shown_name(&e));
		say(": 仮身を持つ実身ではありません(");
		say(e.label);
		say(")\n");
		return;
	}
	/* a box is gone into with its x, as chdir does: its names are looked up from there */
	if ( !links_are_data(&e) && ob_acc_obj(&e.u, OB_OP_EXEC) < E_OK ) {
		say_u(shown_name(&e));
		say(": 中の名前を引く権限がありません\n");
		return;
	}
	if ( !way_room(d) ) {
		cm_no_memory();
		return;
	}
	for ( i = 0; i < d; i++ ) way[i] = w[i];
	depth = d;
	set_here();
}

EXPORT void cmd_ls( INT argc, UB **argv )
{
	TS_UUID	*w, box, *mine;
	UB	id[TS_UUID_STRLEN + 1];
	BOOL	lng = FALSE;
	INT	i, n, d;
	ENT	e;
	CONST UB *path = NULL;

	for ( i = 1; i < argc; i++ ) {
		if ( lt_same(argv[i], "-l") ) lng = TRUE;
		else path = argv[i];
	}
	box = way[depth - 1];
	if ( path != NULL ) {
		if ( !follow(path, &w, &d, &e) ) return;
		if ( !enterable(&e) ) {
			say("  [");
			say(e.label);
			say("] ");
			say_u(shown_name(&e));
			say("\n");
			return;
		}
		box = w[d - 1];
	}
	mine = links_of(&box, &n);
	if ( n == 0 ) {
		say("(仮身はありません)\n");
		return;
	}
	{
		for ( i = 0; i < n; i++ ) {
			look_at(&mine[i], &e);
			say("  [");
			say(e.label);
			say("] ");
			say_u(shown_name(&e));
			if ( enterable(&e) ) say("/");	/* it has links: cd goes into it */
			if ( e.noatr || e.nodata ) say("  (読めません)");
			if ( lng ) {
				(void)uuid_text(&e.u, id, TS_UUID_STRLEN);
				say("  ");
				say_u(id);
				say("  レコード ");
				say_num(e.nrec);
				say("  ");
				say_num((D)e.size);
				say(" バイト");
			}
			say("\n");
		}
	}
}

/* ---------------------------------------------------------------- programs */

/* s with its escapes ('\' and the letter after it) taken off, in place */
LOCAL void unquote( UB *s )
{
	INT	i, j = 0;

	for ( i = 0; s[i] != 0; i++ ) {
		if ( s[i] == '\\' && s[i + 1] != 0 ) i++;
		s[j++] = s[i];
	}
	s[j] = 0;
}

/*
 * The path from "/" of the place, as the file layer names it, when that
 * path reaches the place itself (the console's names are the objects',
 * the file layer's those it shows); NULL otherwise. In the line's memory.
 */
LOCAL UB *here_path( void )
{
	UB	*p = box_where();
	TS_UUID	at;

	if ( p == NULL ) return NULL;
	unquote(p);
	if ( p[0] != '/' || ts_lkp_obj((CONST char *)p, &at) < E_OK || !same_uuid(&at, &way[depth - 1]) ) {
		return NULL;
	}
	return p;
}

/*
 * The person's own programs, HOME's .local/bin (XDG): its path in
 * home_bin and its object, FALSE when there is none. The programs on a
 * pty have it before bin in PATH (lt_pty_start), and a name is looked
 * for in the same order.
 */
LOCAL char	home_bin[FS_PATH_MAX];

LOCAL BOOL home_bin_box( TS_UUID *u )
{
	static CONST char	tail[] = "/.local/bin";
	INT			n, i;

	if ( ts_home(home_bin, (INT)( sizeof(home_bin) - sizeof(tail) )) < E_OK || home_bin[0] != '/' ) return FALSE;
	n = ustrlen((CONST UB *)home_bin);
	if ( n == 1 ) n = 0;		/* HOME "/": "/.local/bin" */
	for ( i = 0; tail[i] != 0; i++ ) home_bin[n++] = tail[i];
	home_bin[n] = 0;
	return (BOOL)( ts_lkp_obj(home_bin, u) >= E_OK );
}

/*
 * Where the symbolic link e leads: its target (tessronos.file.link) from
 * "/", or after dir, the path of the box it is in, followed as the file
 * layer follows it, through every link on the way, as execve follows
 * one. FALSE when it leads nowhere or its target is relative and the
 * box has no path.
 */
LOCAL BOOL link_lead( CONST ENT *e, CONST UB *dir, ENT *to )
{
	CONST char	*path = "tessronos.file.link";
	UB		one[1], *t, *full;
	SZ		asz = 0;
	INT		i, j, n, dl;
	ID		key;
	TS_UUID		u;
	BOOL		ok;

	key = ob_opn_obj(&e->u, OB_OP_ATRRD);
	if ( key <= 0 ) return FALSE;
	t = NULL;
	if ( ob_get_atv(key, (CONST UB *)path, one, 0, &asz) >= E_OK && asz >= 2 ) {
		t = (UB *)cm_take(asz + 1);
		if ( t != NULL && ( ob_get_atv(key, (CONST UB *)path, t, asz, &asz) < E_OK || t[0] != '"' ) ) t = NULL;
	}
	ob_cls_obj(key);
	if ( t == NULL ) return FALSE;
	/* the JSON string's text: its quotes and escapes taken off */
	for ( i = 1, j = 0; i < (INT)asz - 1; i++ ) {
		if ( t[i] == '\\' && i + 1 < (INT)asz - 1 ) i++;
		t[j++] = t[i];
	}
	t[j] = 0;
	if ( j == 0 ) return FALSE;
	if ( t[0] == '/' ) {
		full = t;
	} else {
		if ( dir == NULL ) return FALSE;
		dl = ustrlen(dir);
		full = (UB *)cm_take((SZ)( dl + 1 + j + 1 ));
		if ( full == NULL ) {
			cm_no_memory();
			return FALSE;
		}
		for ( n = 0; n < dl; n++ ) full[n] = dir[n];
		if ( n == 0 || full[n - 1] != '/' ) full[n++] = '/';
		for ( i = 0; i <= j; i++ ) full[n++] = t[i];
	}
	ok = (BOOL)( ts_lkp_obj((CONST char *)full, &u) >= E_OK );
	if ( ok ) look_at(&u, to);
	return ok;
}

/*
 * The box a path typed names its last part in, as a path from "/": the
 * path's head, after the place's path when it does not start with '/'
 * (NULL when the place has none)
 */
LOCAL UB *path_dir( CONST UB *name )
{
	UB	*p, *h = NULL;
	INT	n = ustrlen(name), hl = 0, k = 0, i, last = 0;

	if ( name[0] != '/' ) {
		h = here_path();
		if ( h == NULL ) return NULL;
		hl = ustrlen(h);
	}
	p = (UB *)cm_take((SZ)( hl + 1 + n + 1 ));
	if ( p == NULL ) {
		cm_no_memory();
		return NULL;
	}
	for ( i = 0; i < hl; i++ ) p[k++] = h[i];
	if ( h != NULL ) p[k++] = '/';
	for ( i = 0; i <= n; i++ ) p[k++] = name[i];
	unquote(p);
	for ( i = 0; p[i] != 0; i++ ) {
		if ( p[i] == '/' ) last = i;
	}
	p[( last > 0 ) ? last : 1] = 0;
	return p;
}

EXPORT ER box_find_prog( CONST UB *name, TS_UUID *prog, UB **p_pname )
{
	CONST UB *pname, *dir = NULL;
	TS_UUID	*w, hb;
	INT	d, i, nw = 0;
	ENT	e;
	BOOL	slash = FALSE, seen = FALSE;
	CONST TS_UUID *where[3];
	CONST UB *dirs[3];

	for ( i = 0; name[i] != 0; i++ ) {
		if ( name[i] == '\\' && name[i + 1] != 0 ) i++;
		else if ( name[i] == '/' ) slash = TRUE;
	}
	if ( slash ) {
		if ( !follow(name, &w, &d, &e) ) return E_OBJ;
		seen = TRUE;
		if ( e.link ) dir = path_dir(name);
	} else {
		INT	nl = ustrlen(name) + 1;
		UB	*plain = (UB *)cm_take((SZ)nl);	/* the name, its escapes taken off: no longer than it */
		CONST UB *p = name;

		if ( plain == NULL ) {
			cm_no_memory();
			return E_OBJ;
		}
		(void)next_part(&p, plain, nl);
		/* the place, then the person's own programs, then bin, as PATH has them on a pty */
		where[nw] = &way[depth - 1];
		dirs[nw++] = NULL;
		if ( home_bin_box(&hb) ) {
			where[nw] = &hb;
			dirs[nw++] = (CONST UB *)home_bin;
		}
		where[nw] = &binobj;
		dirs[nw++] = (CONST UB *)"/bin";
		for ( i = 0; i < nw; i++ ) {
			ENT	b;

			if ( i > 0 && same_uuid(where[0], where[i]) ) continue;
			look_at(where[i], &b);
			if ( find_in(where[i], plain, &e, TRUE, links_are_data(&b)) ) {
				seen = TRUE;
				dir = ( i == 0 ) ? NULL : dirs[i];
				if ( i == 0 && e.link ) dir = here_path();
				if ( e.kind == K_PROG || e.link ) break;
			}
		}
		if ( !seen ) return E_NOEXS;
	}
	pname = shown_name(&e);
	*p_pname = (UB *)pname;
	if ( e.link ) {
		ENT	to;

		/* the program the link leads to, started under the link's name, as execve does */
		if ( !link_lead(&e, dir, &to) ) {
			say_u(pname);
			say(": リンクの先が見つかりません\n");
			return E_OBJ;
		}
		e = to;
	}
	if ( e.kind != K_PROG ) {
		say_u(pname);
		say(": プログラムではありません(");
		say(e.label);
		say(")\n");
		return E_OBJ;
	}
	if ( !has_elf(&e) ) {
		say_u(pname);
		say(": 実行形式を持たないプログラムです\n");
		return E_OBJ;
	}
	*prog = e.u;
	return E_OK;
}

EXPORT ER box_prog_named( CONST TS_UUID *u, UB **p_pname )
{
	ENT	e;

	look_at(u, &e);
	*p_pname = (UB *)shown_name(&e);
	return ( e.kind == K_PROG && has_elf(&e) ) ? E_OK : E_OBJ;
}

/* ---------------------------------------------------------------- completion */

LOCAL INT common_len( CONST UB *a, CONST UB *b )
{
	INT	n = 0, last = 0;

	while ( a[n] != 0 && a[n] == b[n] ) {
		n++;
		if ( ( a[n] & 0xC0 ) != 0x80 ) last = n;	/* only whole letters */
	}
	return last;
}

/* Whether the name begins with pre, both folded (in the line's memory, as long as they are) */
LOCAL BOOL starts( CONST UB *name, CONST UB *pre )
{
	UB	*a = cm_dup(name), *b = cm_dup(pre);
	INT	i;

	if ( a == NULL || b == NULL ) {
		cm_no_memory();
		return FALSE;
	}
	con_fold(a);
	con_fold(b);
	for ( i = 0; b[i] != 0; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

EXPORT INT box_complete( CONST UB *pre, BOOL cmd, UB **p_common, BOOL list )
{
	/* every name that begins so, in the line's memory: the table doubled when full */
	CONST UB	**names = NULL;
	BOOL		*boxes = NULL;
	INT		cap = 0;
	UB		*dir, *last, *q, *common;
	TS_UUID		*w, from[2], *mine;
	INT		cut = -1, i, k, n, nb = 0, cnt = 0, d, c, cmax, plen = ustrlen(pre) + 1;
	CONST UB	*p;
	ENT		e;

	*p_common = NULL;
	/* the path to the box and the name after it: no longer than what was typed */
	dir = (UB *)cm_take((SZ)plen);
	last = (UB *)cm_take((SZ)plen);
	if ( dir == NULL || last == NULL ) {
		cm_no_memory();
		return 0;
	}

	/* the part before the last unescaped '/' is a path to the box to look in */
	for ( i = 0; pre[i] != 0; i++ ) {
		if ( pre[i] == '\\' && pre[i + 1] != 0 ) i++;
		else if ( pre[i] == '/' ) cut = i;
	}
	from[0] = way[depth - 1];
	nb = 1;
	if ( cut >= 0 ) {
		for ( i = 0; i <= cut; i++ ) dir[i] = pre[i];
		dir[i] = 0;
		if ( !follow(dir, &w, &d, &e) ) return 0;
		from[0] = w[d - 1];
		cmd = FALSE;
	} else {
		dir[0] = 0;
		if ( cmd && !same_uuid(&from[0], &binobj) ) from[nb++] = binobj;
	}
	p = pre + cut + 1;
	last[0] = 0;
	(void)next_part(&p, last, plen);

	for ( k = 0; k < nb; k++ ) {
		mine = links_of(&from[k], &n);
		for ( i = 0; i < n; i++ ) {
			INT	j;
			BOOL	dup = FALSE;

			look_at(&mine[i], &e);
			if ( e.name[0] == 0 || !starts(e.name, last) ) continue;
			if ( cmd && k == 1 && e.kind != K_PROG ) continue;
			for ( j = 0; j < cnt; j++ ) {
				if ( con_same_name(names[j], e.name) ) dup = TRUE;
			}
			if ( dup ) continue;
			if ( cnt == cap ) {
				INT		nc = ( cap > 0 ) ? cap * 2 : 64;
				CONST UB	**nn = (CONST UB **)cm_take((SZ)sizeof(UB *) * nc);
				BOOL		*nbx = (BOOL *)cm_take((SZ)sizeof(BOOL) * nc);

				if ( nn == NULL || nbx == NULL ) {
					cm_no_memory();
					return 0;
				}
				for ( j = 0; j < cnt; j++ ) {
					nn[j] = names[j];
					nbx[j] = boxes[j];
				}
				names = nn;
				boxes = nbx;
				cap = nc;
			}
			names[cnt] = e.name;		/* the line's memory: kept to the end of the completion */
			boxes[cnt] = enterable(&e);
			cnt++;
		}
	}
	if ( cnt == 0 ) return 0;

	c = ustrlen(names[0]);
	for ( i = 1; i < cnt; i++ ) {
		k = common_len(names[0], names[i]);
		if ( k < c ) c = k;
	}
	/* the path, the shared part quoted (each letter at most two), and a '/' or a space after it */
	cmax = ustrlen(dir) + 2 * c + 3;
	common = (UB *)cm_take((SZ)cmax);
	q = (UB *)cm_take((SZ)c + 1);
	if ( common == NULL || q == NULL ) {
		cm_no_memory();
		return 0;
	}
	ucopy(common, dir, cmax);
	n = ustrlen(common);
	ucopy(q, names[0], c + 1);
	n += box_quote(q, common + n, cmax - n);
	if ( cnt == 1 && n < cmax - 2 ) {
		common[n++] = boxes[0] ? '/' : ' ';
		common[n] = 0;
	}
	*p_common = common;
	if ( list && cnt > 1 ) {
		for ( i = 0; i < cnt; i++ ) {
			say("  ");
			say_u(names[i]);
			if ( boxes[i] ) say("/");
		}
		say("\n");
	}
	return cnt;
}
