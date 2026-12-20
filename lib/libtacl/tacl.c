/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl.c
 *	Other programs' windows worked as the person works them, by their
 *	parts, for a script of any language (include/ts/tacl.h,
 *	docs/design/11-desktop.md 11.35.1)
 *
 *	A window is an object of OB_T_WINDOW/OB_S_WINDOW whose metadata
 *	says what it shows (tessronos.window.shows) and its title (name).
 *	A part is found through the panels whose place (OB_WR_PLACE) names
 *	the window as their parent: their records OB_WR_KIND + n link their
 *	parts, and each part's metadata says its label (name), its number in
 *	the panel (part), its kind and its change serial. Its value is its
 *	record OB_WR_STATE; an operation is a T_OBWOPE written to its record
 *	OB_WR_OPE (docs/design/10-display.md 10.11.1).
 *
 *	A part watched is asked OB_E_CHANGE and OB_E_RELEASE at the channel
 *	with the id TL_NID + its place in the table here, so that tl_notice
 *	knows it by the id. The items of 〈機能〉 are put with tf_add, whose
 *	notices come with the id tf_add asks (TL_FNID); a call told is kept
 *	in a table until it is taken, and a call taken until it is ended
 *	(10.11.4). The tables double when full.
 */

#include <ts/tvport.h>
#include <ts/tacl.h>
#include <ts/ob.h>
#include <ts/json.h>
#include <ts/part.h>
#include <ts/shc.h>
#include <ts/tvfunc.h>
#include <ts/dtreq.h>
#include <ts/time.h>
#include <ts/proc.h>
#include <stddef.h>

#define TL_NID		0x5700		/* the id of a part's notices: this and its place */
#define TL_FNID		0x7446		/* the id of the notices tf_add asks (T_OBNTM.id) */
#define TL_NID_MAX	0x1000		/* places of parts watched, below TL_FNID */
#define ANSWER_MS	5000		/* how long the desktop's answer is waited for */
/*
 * The serial given out: the change serial and one, since a part nothing
 * changed yet has serial 0 and 0 names no serial (tacl.h). The one
 * serial in 2^32 that comes to 0 so is not checked.
 */
#define TL_SER_OF(s)	( (UINT)( (UW)(s) + 1 ) )

typedef struct {
	BOOL	used;
	TS_UUID	u;
	UW	tag;
	ID	nkey;			/* the key its notices are asked on */
} TLW;

typedef struct {
	BOOL	used;
	TS_UUID	win;
	UW	tag;
	UB	code[OB_FN_CODE_MAX];
	UB	name[OB_FN_NAME_MAX];
} TLF;

/* A call of an item: told (queued), then taken until it is ended */
typedef struct {
	BOOL	used;
	BOOL	taken;
	INT	item;			/* the item (1 up) it was chosen of */
	UW	order;			/* when it was told, to take the oldest first */
	ER	opened;			/* what tf_open answered */
	TV_FUNC	f;
} TLC;

struct tl_ctx {
	ID	chan;
	BOOL	who;
	TLW	*w;
	INT	nw, wcap;
	TLF	*fi;
	INT	nfi, ficap;
	TLC	*fc;
	INT	nfc, fccap;
	UW	order;
	UINT	codes;			/* items whose code was made here */
	TL_WAIT	wait;
	void	*warg;
	TS_UUID	ans_ch;			/* the desktop's answers come to it */
	ID	ans_key;
	UINT	seq;
	UB	*abuf;			/* an answer read whole, however long */
	SZ	acap;
	/*
	 * The screen's key, held once opened (tl_screen_hold, tl_peek_ask):
	 * a process restricted afterwards (ts/sbx.h), shut out of the devices,
	 * still asks for the leave through it
	 */
	ID	disp;
};

/* ---------------------------------------------------------------- helpers */

/*
 * The same in the kernel (a test of its own calls these as a task) and
 * in a process (built with TV_USER): the memory is Kmalloc's, which
 * ts/tvport.h makes the C library's in a process
 */
LOCAL void tl_free( void *p )
{
	if ( p != NULL ) Kfree(p);
}

/* s copied into out (room bytes), cut short to fit, a nought after it */
LOCAL void s_put( UB *out, SZ room, CONST UB *s )
{
	SZ	i;

	for ( i = 0; i + 1 < room && s[i] != 0; i++ ) out[i] = s[i];
	if ( room > 0 ) out[i] = 0;
}

/* The decimal digits of v after out[at] (room bytes in all): where they end */
LOCAL SZ s_num( UB *out, SZ room, SZ at, UW v )
{
	UB	d[12];
	INT	n = 0;

	do { d[n++] = (UB)( '0' + v % 10 ); v /= 10; } while ( v != 0 );
	while ( n > 0 && at + 1 < room ) out[at++] = d[--n];
	if ( room > 0 ) out[at] = 0;
	return at;
}

/* Whether the n bytes at a and at b are the same */
LOCAL BOOL s_eq( CONST void *a, CONST void *b, SZ n )
{
	CONST UB	*x = (CONST UB *)a, *y = (CONST UB *)b;
	SZ		i;

	for ( i = 0; i < n; i++ ) {
		if ( x[i] != y[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether a and b are the same in their first n bytes, or up to a nought before */
LOCAL BOOL s_same_n( CONST UB *a, CONST UB *b, SZ n )
{
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
		if ( a[i] == 0 ) break;
	}
	return TRUE;
}

/* The metadata of the object open as key, whole, in memory of its own with a nought after it: its length */
LOCAL INT meta_read( ID key, UB **p_buf )
{
	SZ	cap = 4096, asz;
	UB	*b;
	ER	er;

	*p_buf = NULL;
	for ( ;; ) {
		b = (UB *)Kmalloc((size_t)cap + 1);
		if ( b == NULL ) return E_NOMEM;
		asz = 0;
		er = ob_get_atr(key, b, cap, &asz);
		if ( er < E_OK ) {
			Kfree(b);
			return (INT)er;
		}
		if ( asz < cap ) {
			b[asz] = 0;
			*p_buf = b;
			return (INT)asz;
		}
		Kfree(b);
		if ( cap >= OB_META_LIMIT ) return E_LIMIT;
		cap *= 2;		/* it filled what it was read into: read again with more room */
	}
}

EXPORT UD tl_now_ms( void )
{
	UD	ns = 0;

	(void)ts_get_mono(&ns);
	return ns / 1000000;
}

EXPORT BOOL tl_alive( CONST TS_UUID *u )
{
	T_OBREF	r;

	return (BOOL)( u != NULL && ob_ref_obj(u, &r) >= E_OK );
}

LOCAL BOOL same( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( s_eq(a, b, (SZ)sizeof(*a)) );
}

/* "xxxxxxxx-xxxx-...", what follows the 32 digits not looked at */
LOCAL BOOL uuid_of( CONST char *s, TS_UUID *u )
{
	UB	*o = (UB *)u;
	INT	i, k = 0;

	if ( s == NULL ) return FALSE;
	for ( i = 0; s[i] != 0 && k < 32; i++ ) {
		char	c = s[i];
		INT	v;

		if ( c == '-' ) continue;
		if ( c >= '0' && c <= '9' ) v = c - '0';
		else if ( c >= 'a' && c <= 'f' ) v = c - 'a' + 10;
		else if ( c >= 'A' && c <= 'F' ) v = c - 'A' + 10;
		else return FALSE;
		if ( k % 2 == 0 ) o[k / 2] = (UB)( v << 4 );
		else o[k / 2] |= (UB)v;
		k++;
	}
	return (BOOL)( k == 32 );
}

/* A free entry of a table that doubles when full: its place, -1 no memory */
LOCAL INT grow( void **tab, INT *n, INT *cap, size_t one, size_t usedoff )
{
	INT	i;

	for ( i = 0; i < *n; i++ ) {
		if ( !*(BOOL *)( (char *)*tab + one * (size_t)i + usedoff ) ) return i;
	}
	if ( *n == *cap ) {
		INT	ncap = ( *cap < 8 ) ? 8 : *cap * 2;
		void	*nt = Krealloc(*tab, one * (size_t)ncap);

		if ( nt == NULL ) return -1;
		*tab = nt;
		*cap = ncap;
	}
	return (*n)++;
}

/* A record of the object open as k read whole into memory of its own (a nought after it): its length */
LOCAL ER rec_read( ID k, INT recno, UB **p_buf, SZ first, SZ *p_len )
{
	UB	*b = NULL;
	SZ	room = first, asz = 0;
	ER	er = E_NOMEM;

	*p_buf = NULL;
	for ( ;; ) {
		UB	*nb = (UB *)Krealloc(b, (size_t)room + 1);

		if ( nb == NULL ) { er = E_NOMEM; break; }
		b = nb;
		asz = 0;
		er = ob_rea_rec(k, recno, 0, b, room, &asz);
		if ( er < E_OK || asz <= room ) break;
		room = asz;		/* as long as it is: read again whole */
	}
	if ( er < E_OK ) {
		tl_free(b);
		return er;
	}
	if ( asz > room ) asz = room;
	b[asz] = 0;
	*p_buf = b;
	*p_len = asz;
	return E_OK;
}

EXPORT INT tl_objs_all( UINT type, UINT sub, TS_UUID **p_ids )
{
	TS_UUID	*ids = NULL, *ni;
	INT	n = 0, got;

	*p_ids = NULL;
	for ( ;; ) {
		ni = (TS_UUID *)Krealloc(ids, sizeof(TS_UUID) * (size_t)( n + 64 ));
		if ( ni == NULL ) break;
		ids = ni;
		got = 0;
		if ( ob_lst_obj(type, sub, ( n > 0 ) ? &ids[n - 1] : NULL, ids + n, 64, &got) < E_OK ) break;
		n += got;
		if ( got < 64 ) break;
	}
	*p_ids = ids;
	return n;
}

/* ---------------------------------------------------------------- what an object says of itself */

typedef struct {
	char	name[512];		/* its name: a window's title, a part's label */
	INT	num;			/* a part's number in its panel, -1 none said */
	UINT	kind;
	UW	serial;
	BOOL	has_shows;
	TS_UUID	shows;
	BOOL	is_panel;		/* "sub" says a panel */
	BOOL	has_box;		/* a panel made from a definition (10.11.5): box and panel */
	TS_UUID	box;
	INT	panel;
	BOOL	key_is;			/* its key is the one asked for */
} TLMETA;

/* Whether the string v is the same as s, however long either is */
LOCAL BOOL js_is( CONST T_JSON *v, CONST UB *s )
{
	SZ	n = (SZ)knl_strlen((CONST char *)s);
	UB	*b;
	BOOL	yes;

	if ( js_type(v) != JS_STRING || (SZ)v->len < n ) return FALSE;	/* escapes make it no shorter */
	b = (UB *)Kmalloc((size_t)v->len + 1);
	if ( b == NULL ) return FALSE;
	yes = (BOOL)( js_str(v, b, v->len + 1) == (INT)n && s_eq(b, s, n) );
	Kfree(b);
	return yes;
}

/* What the object says of itself; key not NULL: whether its key (a part's, 10.11.5) is that */
LOCAL BOOL meta_key( CONST TS_UUID *u, TLMETA *m, CONST UB *key )
{
	ID	k = ob_opn_obj(u, OB_OP_ATRRD);
	UB	*j = NULL, s[48];
	INT	n;
	T_JSON	root, tf, w, v;
	BOOL	ok = FALSE;

	knl_memset(m, 0, sizeof(*m));
	m->num = -1;
	if ( k <= 0 ) return FALSE;
	n = meta_read(k, &j);
	ob_cls_obj(k);
	if ( n >= 0 && js_parse(j, n, &root) >= E_OK ) {
		ok = TRUE;
		if ( js_get_str(&root, "name", (UB *)m->name, sizeof(m->name)) < 0 ) m->name[0] = 0;
		if ( js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "window", &w) >= E_OK ) {
			m->num = (INT)js_get_num(&w, "part", -1);
			m->kind = (UINT)js_get_num(&w, "kind", 0);
			m->serial = (UW)js_get_num(&w, "serial", 0);
			if ( js_get_str(&w, "shows", s, sizeof(s)) > 0 ) m->has_shows = uuid_of((CONST char *)s, &m->shows);
			m->is_panel = (BOOL)( js_get(&w, "sub", &v) >= E_OK && js_is(&v, (CONST UB *)"panel") );
			if ( js_get_str(&w, "box", s, sizeof(s)) > 0 && uuid_of((CONST char *)s, &m->box) ) {
				m->has_box = TRUE;
				m->panel = (INT)js_get_num(&w, "panel", 0);
			}
			m->key_is = (BOOL)( key != NULL && js_get(&w, "key", &v) >= E_OK && js_is(&v, key) );
		}
	}
	tl_free(j);
	return ok;
}

LOCAL BOOL meta_of( CONST TS_UUID *u, TLMETA *m )
{
	return meta_key(u, m, NULL);
}

/* ---------------------------------------------------------------- opening and closing */

/* The screen's key (OB_UUID_DISPLAY): 0 when it cannot be opened */
LOCAL ID disp_open( void )
{
	CONST TS_UUID	display = OB_UUID_DISPLAY_INIT;	/* the screen: a constant, as ob_uuid_display is the kernel's */
	ID		k = ob_opn_obj(&display, OB_OP_R);

	return ( k > 0 ) ? k : 0;
}

EXPORT ER tl_open( TL **p, ID chan )
{
	TL	*t;

	if ( p == NULL ) return E_PAR;
	*p = NULL;
	t = (TL *)Kcalloc(1, sizeof(TL));
	if ( t == NULL ) return E_NOMEM;
	t->chan = chan;
	*p = t;
	return E_OK;
}

EXPORT ER tl_screen_hold( TL *t )
{
	if ( t == NULL ) return E_PAR;
	if ( t->disp <= 0 ) t->disp = disp_open();
	return ( t->disp > 0 ) ? E_OK : E_OBJ;
}

/* Every call ended (given up) and every item taken off */
LOCAL void func_end( TL *t )
{
	INT	i;

	for ( i = 0; i < t->nfc; i++ ) {
		if ( t->fc[i].used && t->fc[i].taken ) tf_end(&t->fc[i].f, E_ABORT);
	}
	for ( i = 0; i < t->nfi; i++ ) {
		if ( t->fi[i].used ) (void)tf_del(&t->fi[i].win, t->fi[i].code);
	}
	tl_free(t->fc);
	tl_free(t->fi);
	t->fc = NULL;
	t->fi = NULL;
	t->nfc = t->fccap = t->nfi = t->ficap = 0;
}

EXPORT void tl_close( TL *t )
{
	INT	i;

	if ( t == NULL ) return;
	func_end(t);
	for ( i = 0; i < t->nw; i++ ) {
		if ( t->w[i].used && t->w[i].nkey > 0 ) ob_cls_obj(t->w[i].nkey);
	}
	tl_free(t->w);
	if ( t->ans_key > 0 ) {
		ob_cls_obj(t->ans_key);
		(void)ob_del_obj(&t->ans_ch);
	}
	tl_free(t->abuf);
	if ( t->disp > 0 ) ob_cls_obj(t->disp);
	tl_free(t);
}

EXPORT void tl_set_wait( TL *t, TL_WAIT wait, void *arg )
{
	if ( t == NULL ) return;
	t->wait = wait;
	t->warg = arg;
}

EXPORT void tl_who( TL *t, BOOL on )
{
	if ( t != NULL ) t->who = on;
}

/* ---------------------------------------------------------------- windows */

EXPORT INT tl_win_showing( CONST TS_UUID *obj, TS_UUID **p_list )
{
	TS_UUID	*list;
	INT	cnt, i, n = 0;
	UB	*j;
	char	got[40];
	TS_UUID	gu;

	/* every window there is, however many */
	cnt = tl_objs_all(OB_T_WINDOW, OB_S_WINDOW, &list);
	for ( i = 0; i < cnt && ( p_list != NULL || n == 0 ); i++ ) {
		ID	k = ob_opn_obj(&list[i], OB_OP_ATRRD);
		INT	asz;
		T_JSON	root, tf, w;

		if ( k <= 0 ) continue;
		asz = meta_read(k, &j);
		/* the UUID it says, in capitals or not */
		if ( asz >= 0 && js_parse(j, asz, &root) >= E_OK
		  && js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "window", &w) >= E_OK
		  && js_get_str(&w, "shows", (UB *)got, sizeof(got)) > 0
		  && knl_strlen(got) == 36 && uuid_of(got, &gu) && same(&gu, obj) ) {
			list[n++] = list[i];
		}
		tl_free(j);
		ob_cls_obj(k);
	}
	if ( p_list != NULL ) *p_list = list;
	else tl_free(list);
	return n;
}

EXPORT ER tl_win_find( TL *t, CONST TS_UUID *shows, CONST UB *title, TS_UUID *win )
{
	TS_UUID	*list = NULL;
	INT	n, i;
	ER	er = E_NOEXS;

	(void)t;
	if ( win == NULL || ( shows == NULL && title == NULL ) ) return E_PAR;
	if ( shows != NULL ) {
		n = tl_win_showing(shows, &list);
		if ( n > 0 ) {
			*win = list[0];
			er = E_OK;
		}
	} else {
		n = tl_objs_all(OB_T_WINDOW, OB_S_WINDOW, &list);
		for ( i = 0; i < n && er < E_OK; i++ ) {
			TLMETA	m;

			if ( meta_of(&list[i], &m) && knl_strcmp(m.name, (CONST char *)title) == 0 ) {
				*win = list[i];
				er = E_OK;
			}
		}
	}
	tl_free(list);
	return er;
}

EXPORT ER tl_win_close( TL *t, CONST TS_UUID *win )
{
	T_OBWOPE	op;
	SZ		asz = 0;
	ID		k;
	ER		er;

	(void)t;
	if ( win == NULL ) return E_PAR;
	k = ob_opn_obj(win, OB_OP_WRITE);
	if ( k <= 0 ) return (ER)k;
	knl_memset(&op, 0, sizeof(op));
	op.op = OB_OPE_CLOSE;
	er = ob_wri_rec(k, OB_WR_OPE, 0, &op, sizeof(op), &asz);
	ob_cls_obj(k);
	return er;
}

/* ---------------------------------------------------------------- menus */

#define MENU_WAIT_MS	3000		/* how long a menu asked for, or one under an item, is waited for */

/* An operation with no value and no serial written to object u */
LOCAL ER ope_plain( CONST TS_UUID *u, UINT op, INT value )
{
	T_OBWOPE	o;
	SZ		asz = 0;
	ID		k = ob_opn_obj(u, OB_OP_WRITE);
	ER		er;

	if ( k <= 0 ) return ( k < 0 ) ? (ER)k : E_NOEXS;
	knl_memset(&o, 0, sizeof(o));
	o.op = op;
	o.value = value;
	er = ob_wri_rec(k, OB_WR_OPE, 0, &o, sizeof(o), &asz);
	ob_cls_obj(k);
	return er;
}

LOCAL BOOL among( CONST TS_UUID *u, CONST TS_UUID *list, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( same(&list[i], u) ) return TRUE;
	}
	return FALSE;
}

/*
 * Whether menu hangs where it is looked for: from row row of menu from,
 * or (from NULL) from no menu, opened on its own. A list the pointer
 * opens by resting on a row comes and goes beside the one a script asks
 * for; it is told apart by what it hangs from.
 */
LOCAL BOOL menu_hangs( CONST TS_UUID *menu, CONST TS_UUID *from, INT row )
{
	ID	k = ob_opn_obj(menu, OB_OP_ATRRD);
	UB	*j = NULL, s[48];
	INT	n;
	T_JSON	root, tf, w;
	TS_UUID	d;
	BOOL	has, ok = FALSE;

	if ( k <= 0 ) return FALSE;
	n = meta_read(k, &j);
	ob_cls_obj(k);
	if ( n < 0 ) return FALSE;
	if ( js_parse(j, n, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "window", &w) >= E_OK ) {
		has = (BOOL)( js_get_str(&w, "from", s, sizeof(s)) > 0 && uuid_of((CONST char *)s, &d) );
		ok = ( from == NULL ) ? !has
		   : (BOOL)( has && same(&d, from) && (INT)js_get_num(&w, "fromrow", -1) == row );
	}
	tl_free(j);
	return ok;
}

/*
 * A menu that was not among *p_old (n of them) when it was asked for and
 * hangs where menu_hangs looks (from, row), waited for: E_OK and *menu
 */
LOCAL ER menu_new( TL *t, CONST TS_UUID *old, INT nold, CONST TS_UUID *from, INT row, TS_UUID *menu )
{
	UD	until = tl_now_ms() + MENU_WAIT_MS;
	BOOL	again = FALSE;

	for ( ;; ) {
		TS_UUID	*list = NULL;
		INT	n = tl_objs_all(OB_T_WINDOW, OB_S_MENU, &list), i;

		for ( i = 0; i < n; i++ ) {
			if ( !among(&list[i], old, nold) && menu_hangs(&list[i], from, row) ) {
				*menu = list[i];
				tl_free(list);
				return E_OK;
			}
		}
		tl_free(list);
		if ( tl_now_ms() >= until ) return E_NOEXS;
		/* a thread lets the others run meanwhile; else a short sleep */
		if ( t->wait == NULL || !t->wait(t->warg, tl_now_ms() + 50, again) ) (void)tk_dly_tsk(50);
		again = TRUE;
	}
}

/* Whether a menu item's words name it: the same, or the same up to a tab (the key shown after it) */
LOCAL BOOL item_named( CONST UB *label, SZ len, CONST UB *name )
{
	SZ	n = (SZ)knl_strlen((CONST char *)name), i;

	for ( i = 0; i < len && label[i] != '\t' && label[i] != 0; i++ ) ;
	return (BOOL)( i == n && s_eq(label, name, n) );
}

/* The item of menu named name: its place (0 up) and state (OB_MI_*), E_NOEXS none */
LOCAL ER item_of_menu( CONST TS_UUID *menu, CONST UB *name, INT *at, UINT *state )
{
	T_OBREC	*r = NULL;
	INT	cap = 64, cnt = 0, i;
	ID	k = ob_opn_obj(menu, OB_OP_R);
	ER	er = E_NOEXS;

	if ( k <= 0 ) return ( k < 0 ) ? (ER)k : E_NOEXS;
	for ( ;; ) {
		r = (T_OBREC *)Kmalloc(sizeof(T_OBREC) * (size_t)cap);
		if ( r == NULL ) { ob_cls_obj(k); return E_NOMEM; }
		cnt = 0;
		if ( ob_lst_rec(k, r, cap, &cnt) < E_OK ) cnt = 0;
		if ( cnt < cap ) break;
		Kfree(r);
		cap *= 2;
	}
	for ( i = 0; i < cnt && er == E_NOEXS; i++ ) {
		UB	*b = NULL;
		SZ	len = 0;

		if ( r[i].recno < OB_WR_KIND ) continue;
		if ( rec_read(k, r[i].recno, &b, 256, &len) < E_OK ) continue;
		if ( item_named(b, len, name) ) {
			*at = r[i].recno - OB_WR_KIND;
			*state = r[i].sub;
			er = E_OK;
		}
		tl_free(b);
	}
	Kfree(r);
	ob_cls_obj(k);
	return er;
}

EXPORT ER tl_menu_choose( TL *t, CONST TS_UUID *win, CONST UB *CONST *path, INT n )
{
	TS_UUID	*old = NULL, root, menu;
	INT	nold, k, at = 0;
	UINT	state = 0;
	BOOL	opened = FALSE;
	ER	er;

	if ( t == NULL || win == NULL || path == NULL || n < 1 ) return E_PAR;
	for ( k = 0; k < n; k++ ) {
		if ( path[k] == NULL || path[k][0] == 0 ) return E_PAR;
	}
	/* the menus there are before: the one that comes after the window's is asked for is its */
	nold = tl_objs_all(OB_T_WINDOW, OB_S_MENU, &old);
	er = ope_plain(win, OB_OPE_MENU, 0);
	if ( er >= E_OK ) er = menu_new(t, old, nold, NULL, -1, &root);
	if ( er >= E_OK ) opened = TRUE;
	menu = root;
	for ( k = 0; er >= E_OK && k < n; k++ ) {
		TS_UUID	up;

		er = item_of_menu(&menu, path[k], &at, &state);
		if ( er < E_OK ) break;
		if ( ( state & OB_MI_GREY ) != 0 ) { er = E_OBJ; break; }
		if ( k < n - 1 && ( state & OB_MI_SUB ) == 0 ) { er = E_NOEXS; break; }
		/* the items before the last open the menu under them, which comes next */
		if ( k < n - 1 ) {
			TS_UUID	*no = (TS_UUID *)Krealloc(old, sizeof(TS_UUID) * (size_t)( nold + 1 ));

			if ( no == NULL ) { er = E_NOMEM; break; }
			old = no;
			old[nold++] = menu;
		}
		up = menu;
		er = ope_plain(&menu, OB_OPE_PUSH, at);
		if ( er >= E_OK && k < n - 1 ) er = menu_new(t, old, nold, &up, at, &menu);
	}
	/* not chosen: the menu put away as Esc puts it away, nothing left open over the window */
	if ( er < E_OK && opened ) (void)ope_plain(&root, OB_OPE_CLOSE, 0);
	tl_free(old);
	return er;
}

/*
 * An item asked for by what it is (tl_menu_choose_code): looked for in
 * the items the menu's metadata lists, a row each, the items of the list
 * a row opens under it ("sub"), as deep as they go
 */
typedef struct {
	CONST TS_UUID	*def;
	CONST UB	*code;
	CONST D		*value;
	CONST UB	*label;
	INT		*at;		/* the rows from the menu to where the search is, nat of them */
	INT		nat, cap;
	INT		*path;		/* the rows to the first found, npath of them */
	INT		npath;
	INT		found;
	BOOL		grey;		/* it, or a row on the way to it, is grey */
	BOOL		nomem;
} TLMQ;

LOCAL BOOL mq_is( TLMQ *q, CONST T_JSON *it )
{
	T_JSON	v;
	UB	s[48];
	TS_UUID	d;

	if ( js_get(it, "code", &v) < E_OK || !js_is(&v, q->code) ) return FALSE;
	if ( q->def != NULL
	  && ( js_get_str(it, "def", s, sizeof(s)) <= 0 || !uuid_of((CONST char *)s, &d) || !same(&d, q->def) ) ) return FALSE;
	if ( q->value != NULL && js_get_num(it, "value", 0) != *q->value ) return FALSE;
	if ( q->label != NULL && ( js_get(it, "label", &v) < E_OK || !js_is(&v, q->label) ) ) return FALSE;
	return TRUE;
}

LOCAL void mq_walk( TLMQ *q, CONST T_JSON *items, BOOL grey )
{
	T_JSON	it, sub;

	it.s = NULL;
	while ( !q->nomem && js_next(items, &it) ) {
		BOOL	g = (BOOL)( grey || js_get_bool(&it, "grey", FALSE) );

		if ( q->nat == q->cap ) {
			INT	ncap = ( q->cap < 8 ) ? 8 : q->cap * 2;
			INT	*na = (INT *)Krealloc(q->at, sizeof(INT) * (size_t)ncap);

			if ( na == NULL ) { q->nomem = TRUE; return; }
			q->at = na;
			q->cap = ncap;
		}
		q->at[q->nat++] = (INT)js_get_num(&it, "row", -1);
		if ( mq_is(q, &it) && q->found++ == 0 ) {
			q->path = (INT *)Kmalloc(sizeof(INT) * (size_t)q->nat);
			if ( q->path == NULL ) { q->nomem = TRUE; return; }
			knl_memcpy(q->path, q->at, sizeof(INT) * (size_t)q->nat);
			q->npath = q->nat;
			q->grey = g;
		}
		if ( js_get(&it, "sub", &sub) >= E_OK && js_type(&sub) == JS_ARRAY ) mq_walk(q, &sub, g);
		q->nat--;
	}
}

/* The items menu lists searched for what q asks */
LOCAL ER mq_search( TLMQ *q, CONST TS_UUID *menu )
{
	ID	k = ob_opn_obj(menu, OB_OP_ATRRD);
	UB	*j = NULL;
	INT	n;
	T_JSON	root, tf, w, items;
	ER	er = E_NOEXS;

	if ( k <= 0 ) return E_NOEXS;
	n = meta_read(k, &j);
	ob_cls_obj(k);
	if ( n < 0 ) return (ER)n;
	if ( js_parse(j, n, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "window", &w) >= E_OK && js_get(&w, "items", &items) >= E_OK ) {
		mq_walk(q, &items, FALSE);
		er = q->nomem ? E_NOMEM : ( q->found == 0 ) ? E_NOEXS : ( q->found > 1 ) ? E_PAR : q->grey ? E_OBJ : E_OK;
	}
	tl_free(j);
	return er;
}

EXPORT ER tl_menu_choose_code( TL *t, CONST TS_UUID *win, CONST TS_UUID *def, CONST UB *code,
			       CONST D *value, CONST UB *label )
{
	TS_UUID	*old = NULL, root, menu;
	TLMQ	q;
	INT	nold, k;
	BOOL	opened = FALSE;
	ER	er;

	if ( t == NULL || win == NULL || code == NULL || code[0] == 0 ) return E_PAR;
	knl_memset(&q, 0, sizeof(q));
	q.def = def;
	q.code = code;
	q.value = value;
	q.label = label;
	/* the menus there are before: the one that comes after the window's is asked for is its */
	nold = tl_objs_all(OB_T_WINDOW, OB_S_MENU, &old);
	er = ope_plain(win, OB_OPE_MENU, 0);
	if ( er >= E_OK ) er = menu_new(t, old, nold, NULL, -1, &root);
	if ( er >= E_OK ) opened = TRUE;
	if ( er >= E_OK ) er = mq_search(&q, &root);
	menu = root;
	/* the rows on the way pushed in turn, each opening the list the next is in */
	for ( k = 0; er >= E_OK && k < q.npath; k++ ) {
		TS_UUID	up;

		if ( k < q.npath - 1 ) {
			TS_UUID	*no = (TS_UUID *)Krealloc(old, sizeof(TS_UUID) * (size_t)( nold + 1 ));

			if ( no == NULL ) { er = E_NOMEM; break; }
			old = no;
			old[nold++] = menu;
		}
		up = menu;
		er = ope_plain(&menu, OB_OPE_PUSH, q.path[k]);
		if ( er >= E_OK && k < q.npath - 1 ) er = menu_new(t, old, nold, &up, q.path[k], &menu);
	}
	if ( er < E_OK && opened ) (void)ope_plain(&root, OB_OPE_CLOSE, 0);
	tl_free(q.at);
	tl_free(q.path);
	tl_free(old);
	return er;
}

/* ---------------------------------------------------------------- parts */

/* The window a panel stands on (its place's parent): FALSE when it cannot be read */
LOCAL BOOL panel_parent( CONST TS_UUID *pnl, TS_UUID *win )
{
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		pk = ob_opn_obj(pnl, OB_OP_R);
	BOOL		ok;

	if ( pk <= 0 ) return FALSE;
	ok = (BOOL)( ob_rea_rec(pk, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK );
	ob_cls_obj(pk);
	if ( ok ) *win = wp.parent;
	return ok;
}

/*
 * The first panel made from definition num of box, on window win (NULL
 * any): itself in *panel and its window in *on (NULL not wanted)
 */
LOCAL ER panel_of_def( CONST TS_UUID *win, CONST TS_UUID *box, INT num, TS_UUID *panel, TS_UUID *on )
{
	TS_UUID	*pl = NULL, pw;
	INT	np, i;
	ER	er = E_NOEXS;

	np = tl_objs_all(OB_T_WINDOW, OB_S_PANEL, &pl);
	for ( i = 0; i < np && er < E_OK; i++ ) {
		TLMETA	m;

		if ( !meta_of(&pl[i], &m) || !m.has_box || m.panel != num || !same(&m.box, box) ) continue;
		if ( !panel_parent(&pl[i], &pw) || ( win != NULL && !same(&pw, win) ) ) continue;
		*panel = pl[i];
		if ( on != NULL ) *on = pw;
		er = E_OK;
	}
	tl_free(pl);
	return er;
}

EXPORT ER tl_panel_find( TL *t, CONST TS_UUID *win, CONST TS_UUID *box, INT num, TS_UUID *panel )
{
	(void)t;
	if ( win == NULL || box == NULL || panel == NULL ) return E_PAR;
	return panel_of_def(win, box, num, panel, NULL);
}

EXPORT ER tl_win_panel( TL *t, CONST TS_UUID *box, INT num, TS_UUID *win )
{
	TS_UUID	pnl;

	(void)t;
	if ( box == NULL || win == NULL ) return E_PAR;
	return panel_of_def(NULL, box, num, &pnl, win);
}

/* Whether a part is shown now: on its panel, and of a panel of tags on the sheet shown or on every one */
LOCAL BOOL part_shown( CONST TS_UUID *part )
{
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k = ob_opn_obj(part, OB_OP_R);
	BOOL		yes;

	if ( k <= 0 ) return FALSE;
	yes = (BOOL)( ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK && ( wp.flags & OB_WP_SHOWN ) != 0 );
	ob_cls_obj(k);
	return yes;
}

/*
 * The parts of panel pk that are named so: the first shown in *part
 * (*shown TRUE), else the first in *part while none is yet (*any TRUE)
 */
LOCAL void parts_named( ID pk, CONST UB *name, INT index, CONST UB *key, TS_UUID *part, BOOL *any, BOOL *shown )
{
	TS_UUID	pu;
	SZ	asz;
	INT	k;

	/* its parts, by the records that link them */
	for ( k = 0; !*shown; k++ ) {
		TLMETA	m;

		asz = 0;
		if ( ob_rea_rec(pk, OB_WR_KIND + k, 0, &pu, sizeof(pu), &asz) < E_OK || asz < (SZ)sizeof(pu) ) break;
		if ( !meta_key(&pu, &m, key) ) continue;
		if ( key != NULL && !m.key_is ) continue;
		if ( index >= 0 && m.num != index ) continue;
		if ( name != NULL && knl_strcmp(m.name, (CONST char *)name) != 0 ) continue;
		if ( part_shown(&pu) ) {
			*part = pu;
			*shown = TRUE;
		} else if ( !*any ) {
			*part = pu;
		}
		*any = TRUE;
	}
}

EXPORT ER tl_part_lookup( TL *t, CONST TS_UUID *in, CONST UB *name, INT index, CONST UB *key, TS_UUID *part )
{
	TS_UUID	*pl = NULL, pw;
	TLMETA	m;
	INT	np, i;
	BOOL	any = FALSE, shown = FALSE;

	(void)t;
	if ( in == NULL || part == NULL || ( name == NULL && index < 0 && key == NULL ) ) return E_PAR;
	/* a panel: its parts alone */
	if ( meta_of(in, &m) && m.is_panel ) {
		ID	pk = ob_opn_obj(in, OB_OP_R);

		if ( pk <= 0 ) return E_NOEXS;
		parts_named(pk, name, index, key, part, &any, &shown);
		ob_cls_obj(pk);
		return any ? E_OK : E_NOEXS;
	}
	/* a window: the parts of every panel on it, one shown before one put away */
	np = tl_objs_all(OB_T_WINDOW, OB_S_PANEL, &pl);
	for ( i = 0; i < np && !shown; i++ ) {
		ID	pk;

		if ( !panel_parent(&pl[i], &pw) || !same(&pw, in) ) continue;
		pk = ob_opn_obj(&pl[i], OB_OP_R);
		if ( pk <= 0 ) continue;
		parts_named(pk, name, index, key, part, &any, &shown);
		ob_cls_obj(pk);
	}
	tl_free(pl);
	return any ? E_OK : E_NOEXS;
}

EXPORT ER tl_part_find( TL *t, CONST TS_UUID *win, CONST UB *name, INT index, TS_UUID *part )
{
	if ( name == NULL && index < 0 ) return E_PAR;
	return tl_part_lookup(t, win, name, ( name != NULL ) ? -1 : index, NULL, part);
}

LOCAL BOOL is_letters( UINT kind )
{
	return (BOOL)( kind == TB_PARTS || kind == XB_PARTS || kind == WM_PT_LABEL || kind == MS_PARTS );
}

EXPORT ER tl_part_get( TL *t, CONST TS_UUID *part, TL_VAL *v, UINT *serial )
{
	TLMETA	m;
	ID	k;
	UB	*b = NULL;
	SZ	n = 0;
	ER	er;

	(void)t;
	if ( part == NULL || v == NULL ) return E_PAR;
	knl_memset(v, 0, sizeof(*v));
	/* the serial first, so that a change made while the value is read leaves it behind */
	if ( !meta_of(part, &m) ) return E_NOEXS;
	k = ob_opn_obj(part, OB_OP_R);
	if ( k <= 0 ) return ( k < 0 ) ? (ER)k : E_NOEXS;
	er = rec_read(k, OB_WR_STATE, &b, 256, &n);
	ob_cls_obj(k);
	if ( er < E_OK ) return er;
	if ( serial != NULL ) *serial = TL_SER_OF(m.serial);
	if ( is_letters(m.kind) ) {
		v->kind = TL_V_STR;
		v->str = b;
		v->len = n;
	} else {
		INT	x = 0;

		if ( n >= (SZ)sizeof(INT) ) knl_memcpy(&x, b, sizeof(x));
		tl_free(b);
		v->kind = TL_V_NUM;
		v->num = x;
	}
	return E_OK;
}

EXPORT void tl_val_free( TL_VAL *v )
{
	if ( v == NULL ) return;
	tl_free(v->str);
	v->str = NULL;
	v->len = 0;
}

/* An operation written to the part, with the serial it was read at when that is not 0 */
LOCAL ER part_ope( CONST TS_UUID *part, UINT op, INT value, CONST UB *text, SZ tlen, UINT serial )
{
	size_t	tl = ( text != NULL ) ? (size_t)tlen + 1 : 0;
	UB	*buf;
	T_OBWOPE o;
	SZ	n = (SZ)sizeof(o), asz = 0;
	ID	k;
	ER	er;

	if ( part == NULL ) return E_PAR;
	buf = (UB *)Kmalloc(sizeof(T_OBWOPE) + sizeof(UW) + tl);
	if ( buf == NULL ) return E_NOMEM;
	knl_memset(&o, 0, sizeof(o));
	o.op = op;
	o.value = value;
	if ( serial != 0 ) {
		UW	s = (UW)( serial - 1 );	/* the change serial itself */

		o.flags = OB_OPE_SERIAL;
		knl_memcpy(buf + n, &s, sizeof(UW));
		n += (SZ)sizeof(UW);
	}
	knl_memcpy(buf, &o, sizeof(o));
	if ( tl > 0 ) {
		knl_memcpy(buf + n, text, (size_t)tlen);
		buf[n + tlen] = 0;
		n += (SZ)tl;
	}
	k = ob_opn_obj(part, OB_OP_WRITE);
	if ( k <= 0 ) {
		tl_free(buf);
		return ( k < 0 ) ? (ER)k : E_NOEXS;
	}
	er = ob_wri_rec(k, OB_WR_OPE, 0, buf, n, &asz);
	ob_cls_obj(k);
	tl_free(buf);
	return er;
}

EXPORT ER tl_part_push( TL *t, CONST TS_UUID *part, UINT serial )
{
	(void)t;
	return part_ope(part, OB_OPE_PUSH, 0, NULL, 0, serial);
}

/* The place (1 up) of name among a part's names (its record OB_WR_KIND), 0 none */
LOCAL INT name_index( CONST TS_UUID *part, CONST UB *name, SZ len )
{
	ID	k = ob_opn_obj(part, OB_OP_R);
	UB	*b = NULL;
	SZ	n = 0, i;
	INT	at = 0, idx = 1;

	if ( k <= 0 ) return 0;
	if ( rec_read(k, OB_WR_KIND, &b, 1024, &n) >= E_OK ) {
		/* the names one after another, each ending in a nought */
		for ( i = 0; i < n && at == 0; idx++ ) {
			CONST char *nm = (CONST char *)b + i;
			SZ	l = (SZ)knl_strlen(nm);

			if ( l == len && s_eq(nm, name, len) ) at = idx;
			i += l + 1;
		}
	}
	ob_cls_obj(k);
	tl_free(b);
	return at;
}

EXPORT ER tl_part_choose( TL *t, CONST TS_UUID *part, CONST TL_VAL *v, UINT serial )
{
	INT	value = 0;

	(void)t;
	if ( part == NULL || v == NULL ) return E_PAR;
	if ( v->kind == TL_V_NUM ) value = v->num;
	else if ( v->kind == TL_V_STR ) value = name_index(part, ( v->str != NULL ) ? v->str : (CONST UB *)"", ( v->str != NULL ) ? v->len : 0);
	if ( value == 0 ) return E_PAR;
	return part_ope(part, OB_OPE_CHOOSE, value, NULL, 0, serial);
}

EXPORT ER tl_part_text( TL *t, CONST TS_UUID *part, CONST UB *s, SZ len, UINT serial )
{
	(void)t;
	if ( s == NULL ) {
		s = (CONST UB *)"";
		len = 0;
	}
	if ( len < 0 ) return E_PAR;
	return part_ope(part, OB_OPE_TEXT, 0, s, len, serial);
}

LOCAL TLW *watch_of( TL *t, CONST TS_UUID *part )
{
	INT	i;

	for ( i = 0; i < t->nw; i++ ) {
		if ( t->w[i].used && same(&t->w[i].u, part) ) return &t->w[i];
	}
	return NULL;
}

EXPORT ER tl_part_watch( TL *t, CONST TS_UUID *part, UW tag )
{
	T_OBNTF	req;
	TLW	*w;
	ID	nid;
	INT	at;

	if ( t == NULL || part == NULL ) return E_PAR;
	if ( ( w = watch_of(t, part) ) != NULL ) {
		w->tag = tag;
		return E_OK;
	}
	at = grow((void **)&t->w, &t->nw, &t->wcap, sizeof(TLW), offsetof(TLW, used));
	if ( at < 0 ) return E_NOMEM;
	if ( at >= TL_NID_MAX ) {
		t->nw--;
		return E_LIMIT;
	}
	w = &t->w[at];
	knl_memset(w, 0, sizeof(*w));
	w->u = *part;
	w->tag = tag;
	w->nkey = ob_opn_obj(part, OB_OP_R);
	if ( w->nkey <= 0 ) {
		ER	er = ( w->nkey < 0 ) ? (ER)w->nkey : E_NOEXS;

		w->nkey = 0;
		return er;
	}
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_RELEASE;
	req.id = (UINT)( TL_NID + at );
	req.flags = t->who ? OB_N_WHO : 0;
	nid = ob_ntf_evt(w->nkey, OB_REC_ANY, &req, t->chan);
	if ( nid <= 0 ) {
		ob_cls_obj(w->nkey);
		w->nkey = 0;
		return ( nid < 0 ) ? (ER)nid : E_OBJ;
	}
	w->used = TRUE;
	return E_OK;
}

EXPORT ER tl_part_unwatch( TL *t, CONST TS_UUID *part )
{
	TLW	*w;

	if ( t == NULL || part == NULL ) return E_PAR;
	if ( ( w = watch_of(t, part) ) == NULL ) return E_NOEXS;
	/* closing the key takes its requests with it */
	if ( w->nkey > 0 ) ob_cls_obj(w->nkey);
	w->nkey = 0;
	w->used = FALSE;
	return E_OK;
}

/* ---------------------------------------------------------------- items of 〈機能〉 */

LOCAL TLF *item_of( TL *t, INT h )
{
	if ( t == NULL || h < 1 || h > t->nfi || !t->fi[h - 1].used ) return NULL;
	return &t->fi[h - 1];
}

LOCAL TLC *call_of( TL *t, INT h )
{
	if ( t == NULL || h < 1 || h > t->nfc || !t->fc[h - 1].used || !t->fc[h - 1].taken ) return NULL;
	return &t->fc[h - 1];
}

EXPORT INT tl_func_find( TL *t, CONST TS_UUID *win, CONST UB *name )
{
	INT	i;

	if ( t == NULL || win == NULL || name == NULL ) return 0;
	for ( i = 0; i < t->nfi; i++ ) {
		if ( t->fi[i].used && same(&t->fi[i].win, win)
		  && s_same_n(t->fi[i].name, name, (SZ)sizeof(t->fi[i].name) - 1) ) return i + 1;
	}
	return 0;
}

EXPORT ER tl_func_add( TL *t, CONST TS_UUID *win, CONST UB *name, UINT flags, CONST UB *code, UW tag, INT *item )
{
	UINT	fl = 0;
	INT	at, h;
	TLF	*it;
	ER	er;

	if ( item != NULL ) *item = 0;
	if ( t == NULL || win == NULL || name == NULL || name[0] == 0 ) return E_PAR;
	/* the same name on the same window: the item already put */
	if ( ( h = tl_func_find(t, win, name) ) > 0 ) {
		if ( item != NULL ) *item = h;
		return E_OK;
	}
	if ( flags & TL_F_CHANGES ) fl |= OB_FN_CHANGES;
	if ( flags & TL_F_SELECTION ) fl |= OB_FN_SELECTION;
	at = grow((void **)&t->fi, &t->nfi, &t->ficap, sizeof(TLF), offsetof(TLF, used));
	if ( at < 0 ) return E_NOMEM;
	it = &t->fi[at];
	knl_memset(it, 0, sizeof(*it));
	it->win = *win;
	it->tag = tag;
	if ( code != NULL ) {
		s_put(it->code, sizeof(it->code), code);
	} else {
		/* the process's number and a count: unlike any other process's on the window */
		SZ	at2;

		s_put(it->code, sizeof(it->code), (CONST UB *)"tl");
		at2 = s_num(it->code, sizeof(it->code), 2, (UW)ts_get_pid());
		s_put(it->code + at2, (SZ)sizeof(it->code) - at2, (CONST UB *)".");
		(void)s_num(it->code, sizeof(it->code), at2 + 1, (UW)++t->codes);
	}
	s_put(it->name, sizeof(it->name), name);
	er = tf_add(win, t->chan, it->code, fl, it->name);
	if ( er >= E_OK ) {
		it->used = TRUE;
		if ( item != NULL ) *item = at + 1;
	}
	return er;
}

/* The calls told of item h and not yet taken forgotten (they are taken away unanswered) */
LOCAL void calls_drop( TL *t, INT h )
{
	INT	i;

	for ( i = 0; i < t->nfc; i++ ) {
		if ( t->fc[i].used && !t->fc[i].taken && t->fc[i].item == h ) t->fc[i].used = FALSE;
	}
}

EXPORT ER tl_func_del( TL *t, INT item )
{
	TLF	*it = item_of(t, item);
	ER	er;

	if ( it == NULL ) return E_NOEXS;
	er = tf_del(&it->win, it->code);
	it->used = FALSE;
	calls_drop(t, item);
	/* the window gone took its items with it: nothing is left to take off */
	return ( er >= E_OK || !tl_alive(&it->win) ) ? E_OK : er;
}

EXPORT CONST UB *tl_func_name( TL *t, INT item, TS_UUID *win )
{
	TLF	*it = item_of(t, item);

	if ( it == NULL ) return NULL;
	if ( win != NULL ) *win = it->win;
	return it->name;
}

/* The oldest call told of item h and not taken: its place, -1 none */
LOCAL INT call_next( TL *t, INT h )
{
	INT	i, at = -1;

	for ( i = 0; i < t->nfc; i++ ) {
		if ( t->fc[i].used && !t->fc[i].taken && t->fc[i].item == h
		  && ( at < 0 || t->fc[i].order < t->fc[at].order ) ) at = i;
	}
	return at;
}

EXPORT ER tl_func_take( TL *t, INT item, INT *call )
{
	INT	at;

	if ( call != NULL ) *call = 0;
	if ( item_of(t, item) == NULL ) return E_NOEXS;
	while ( ( at = call_next(t, item) ) >= 0 ) {
		TLC	*c = &t->fc[at];

		c->opened = tf_open(&c->f, t->chan);
		if ( c->f.taken ) {
			/* taken: a window that shows no content is worked by its parts alone */
			c->taken = TRUE;
			if ( call != NULL ) *call = at + 1;
			return E_OK;
		}
		/* taken away meanwhile (not answered in time), or not this process's */
		c->used = FALSE;
	}
	return E_NOEXS;
}

EXPORT ER tl_func_info( TL *t, INT call, INT *callno, ER *opened )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL ) return E_NOEXS;
	if ( callno != NULL ) *callno = c->f.call;
	if ( opened != NULL ) *opened = c->opened;
	return E_OK;
}

EXPORT ER tl_func_start( TL *t, CONST void *arg, SZ size, INT *call )
{
	TLC	*c;
	INT	at;
	ER	er;

	if ( call != NULL ) *call = 0;
	if ( t == NULL || arg == NULL ) return E_PAR;
	at = grow((void **)&t->fc, &t->nfc, &t->fccap, sizeof(TLC), offsetof(TLC, used));
	if ( at < 0 ) return E_NOMEM;
	c = &t->fc[at];
	knl_memset(c, 0, sizeof(*c));
	er = tf_take(&c->f, arg, size, NULL, t->chan, FALSE);
	if ( er < E_OK ) return er;
	c->used = TRUE;
	c->order = ++t->order;
	c->opened = tf_open(&c->f, t->chan);
	if ( !c->f.taken ) {
		/* taken away before the process came up, or not its own */
		c->used = FALSE;
		return ( c->opened < E_OK ) ? c->opened : E_NOEXS;
	}
	c->taken = TRUE;
	if ( call != NULL ) *call = at + 1;
	return E_OK;
}

EXPORT ER tl_func_target( TL *t, INT call, TS_UUID *win, UINT *target, INT *nobj )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL ) return E_NOEXS;
	if ( win != NULL ) *win = c->f.win;
	if ( target != NULL ) *target = c->f.target;
	if ( nobj != NULL ) *nobj = ( c->f.obj != NULL ) ? c->f.nobj : 0;
	return E_OK;
}

EXPORT ER tl_func_obj( TL *t, INT call, INT i, TS_UUID *obj, UINT *kind )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL || c->f.obj == NULL || i < 0 || i >= c->f.nobj ) return E_NOEXS;
	if ( obj != NULL ) *obj = c->f.obj[i].obj;
	if ( kind != NULL ) *kind = c->f.obj[i].kind;
	return E_OK;
}

EXPORT ER tl_func_obj_read( TL *t, INT call, INT i, UB **buf, SZ *len )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL ) return E_NOEXS;
	return tf_obj_read(&c->f, i, buf, len);
}

EXPORT ER tl_func_obj_write( TL *t, INT call, INT i, CONST UB *buf, SZ len )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL ) return E_NOEXS;
	return tf_obj_write(&c->f, i, buf, len);
}

EXPORT ER tl_func_step( TL *t, INT call, INT done, INT total )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL ) return E_NOEXS;
	tf_step(&c->f, done, total);
	return E_OK;
}

/* Letters gathered, as long as they come */
typedef struct {
	UB	*s;
	SZ	n, cap;
	BOOL	nomem;
} TLBUF;

LOCAL void tb_put( TLBUF *b, CONST UB *s, SZ n )
{
	if ( b->nomem ) return;
	if ( b->n + n + 1 > b->cap ) {
		SZ	ncap = ( b->cap < 256 ) ? 256 : b->cap;
		UB	*nb;

		while ( ncap < b->n + n + 1 ) ncap *= 2;
		nb = (UB *)Krealloc(b->s, (size_t)ncap);
		if ( nb == NULL ) { b->nomem = TRUE; return; }
		b->s = nb;
		b->cap = ncap;
	}
	knl_memcpy(b->s + b->n, s, (size_t)n);
	b->n += n;
	b->s[b->n] = 0;
}

LOCAL void tb_putcp( TLBUF *b, UW cp )
{
	UB	u[4];
	SZ	n;

	if ( cp < 0x80 ) { u[0] = (UB)cp; n = 1; }
	else if ( cp < 0x800 ) { u[0] = (UB)( 0xC0 | ( cp >> 6 ) ); u[1] = (UB)( 0x80 | ( cp & 0x3F ) ); n = 2; }
	else if ( cp < 0x10000 ) {
		u[0] = (UB)( 0xE0 | ( cp >> 12 ) ); u[1] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) );
		u[2] = (UB)( 0x80 | ( cp & 0x3F ) ); n = 3;
	} else {
		u[0] = (UB)( 0xF0 | ( ( cp >> 18 ) & 0x07 ) ); u[1] = (UB)( 0x80 | ( ( cp >> 12 ) & 0x3F ) );
		u[2] = (UB)( 0x80 | ( ( cp >> 6 ) & 0x3F ) ); u[3] = (UB)( 0x80 | ( cp & 0x3F ) ); n = 4;
	}
	tb_put(b, u, n);
}

LOCAL void put_cp( void *arg, UW cp )
{
	tb_putcp((TLBUF *)arg, cp);
}

/*
 * The text of one element's xmlTAD from its from-th character to its
 * to-th (0: to its end), counted as the header counts them (tf_chars):
 * the newlines the record is written with counted and not shown, a link
 * one character given as the letters of the name it shows
 */
LOCAL void elem_text( CONST UB *s, INT len, UW from, UW to, TLBUF *out )
{
	(void)tf_chars(s, (SZ)len, from, to, TF_C_NAMES, put_cp, out);
}

/* The letters selected in the content rd into out, a link as its name: E_OK, E_NOSPT no header */
LOCAL ER sel_text( T_SHCRD *rd, TLBUF *out )
{
	CONST T_SHCHEAD	*hd;
	UW		*ids = NULL, from, to;
	UB		*buf = NULL;
	SZ		cap = 0, need, got;
	INT		n, i, room = 64;
	ER		er;

	er = shc_snap(rd);
	if ( er < E_OK && er != E_NOEXS ) return er;
	hd = shc_head(rd);
	if ( hd == NULL ) return E_NOSPT;
	/* a document's letters within its paragraphs; a figure's or a sheet's elements selected whole */
	from = ( hd->kind == SHC_C_DOC ) ? hd->selfrom : 0;
	to = ( hd->kind == SHC_C_DOC ) ? hd->selto : 0;
	for ( ;; ) {
		UW	*ni = (UW *)Krealloc(ids, sizeof(UW) * (size_t)room);

		if ( ni == NULL ) { tl_free(ids); return E_NOMEM; }
		ids = ni;
		n = shc_find(rd, SHC_A_SELECT | SHC_A_BACK, NULL, ids, room);
		if ( n <= room ) break;
		room = n;
	}
	for ( i = 0; i < n; i++ ) {
		need = 0;
		if ( shc_text(rd, ids[i], NULL, 0, &need) < E_OK ) continue;
		if ( need + 1 > cap ) {
			UB	*nb = (UB *)Krealloc(buf, (size_t)need + 1);

			if ( nb == NULL ) { er = E_NOMEM; break; }
			buf = nb;
			cap = need + 1;
		}
		got = 0;
		if ( shc_text(rd, ids[i], buf, cap, &got) < E_OK ) continue;
		if ( got > cap ) got = cap;
		if ( out->n > 0 ) tb_put(out, (CONST UB *)"\n", 1);
		elem_text(buf, (INT)got, ( i == 0 ) ? from : 0, ( i == n - 1 ) ? to : 0, out);
	}
	tl_free(ids);
	tl_free(buf);
	if ( out->nomem ) er = E_NOMEM;
	return ( er == E_NOMEM ) ? er : E_OK;
}

EXPORT ER tl_func_text( TL *t, INT call, UB **s, SZ *len )
{
	TLC	*c = call_of(t, call);
	TLBUF	b;
	ER	er;

	if ( s == NULL ) return E_PAR;
	*s = NULL;
	if ( len != NULL ) *len = 0;
	if ( c == NULL || c->f.rd == NULL ) return E_NOEXS;
	knl_memset(&b, 0, sizeof(b));
	er = sel_text(c->f.rd, &b);
	if ( er < E_OK ) {
		tl_free(b.s);
		return er;
	}
	if ( b.s == NULL ) {
		b.s = (UB *)Kcalloc(1, 1);
		if ( b.s == NULL ) return E_NOMEM;
	}
	*s = b.s;
	if ( len != NULL ) *len = b.n;
	return E_OK;
}

EXPORT ER tl_func_end( TL *t, INT call, ER result )
{
	TLC	*c = call_of(t, call);

	if ( c == NULL ) return E_NOEXS;
	tf_end(&c->f, result);
	c->used = FALSE;
	return E_OK;
}

/* A notice of tv_func.c's: a call of an item queued, a window of a call gone */
LOCAL BOOL func_notice( TL *t, CONST T_OBNTM *m, TL_EVT *e )
{
	TV_FUNC	f;
	INT	i, at;

	if ( m->id != TL_FNID ) return FALSE;
	if ( m->event == OB_E_DELETE ) {
		/* tl_func_text and tl_func_end find the window gone */
		e->type = TL_E_GONE;
		e->obj = m->uuid;
		return TRUE;
	}
	if ( tf_event(&f, m) != TF_CALL ) return TRUE;
	for ( i = 0; i < t->nfi; i++ ) {
		if ( t->fi[i].used && same(&t->fi[i].win, &f.win)
		  && knl_strcmp((CONST char *)t->fi[i].code, (CONST char *)f.code) == 0 ) break;
	}
	if ( i >= t->nfi ) return TRUE;			/* taken off since: taken away unanswered */
	at = grow((void **)&t->fc, &t->nfc, &t->fccap, sizeof(TLC), offsetof(TLC, used));
	if ( at < 0 ) return TRUE;
	knl_memset(&t->fc[at], 0, sizeof(t->fc[at]));
	t->fc[at].used = TRUE;
	t->fc[at].item = i + 1;
	t->fc[at].order = ++t->order;
	t->fc[at].f = f;
	e->type = TL_E_FUNC;
	e->tag = t->fi[i].tag;
	e->obj = f.win;
	e->call = f.call;
	e->item = i + 1;
	return TRUE;
}

EXPORT BOOL tl_notice( TL *t, CONST void *msg, SZ len, TL_EVT *e )
{
	T_OBNTM	m;
	TL_EVT	dummy;
	INT	i;

	if ( t == NULL || msg == NULL || len < (SZ)sizeof(T_OBNTM) ) return FALSE;
	if ( e == NULL ) e = &dummy;
	knl_memcpy(&m, msg, sizeof(m));
	knl_memset(e, 0, sizeof(*e));
	e->type = TL_E_NONE;
	e->how = -1;
	if ( func_notice(t, &m, e) ) return TRUE;
	i = (INT)m.id - TL_NID;
	if ( m.id < TL_NID || i >= t->nw ) return FALSE;
	if ( !t->w[i].used ) return TRUE;		/* let go since */
	e->tag = t->w[i].tag;
	e->obj = m.uuid;
	e->serial = TL_SER_OF(m.serial);
	if ( len >= (SZ)sizeof(T_OBNTMW) ) {
		T_OBNTMW	w;

		knl_memcpy(&w, msg, sizeof(w));
		e->by = w.by;
		e->how = (INT)w.how;
	}
	if ( m.event == OB_E_CHANGE ) e->type = TL_E_CHANGE;
	else if ( m.event == OB_E_RELEASE ) e->type = TL_E_RELEASE;
	else if ( m.event == OB_E_DELETE ) e->type = TL_E_GONE;
	return TRUE;
}

/* ---------------------------------------------------------------- the desktop */

/* One message of channel k read whole into *p_buf (*p_cap bytes, made larger as it must be): its size, or an error */
LOCAL SZ msg_read( ID k, UB **p_buf, SZ *p_cap, TMO tmo )
{
	SZ	asz = 0;
	ER	er;

	for ( ;; ) {
		if ( *p_buf == NULL || *p_cap < (SZ)sizeof(T_DTANS) ) {
			UB	*b = (UB *)Krealloc(*p_buf, sizeof(T_DTANS) + 256);

			if ( b == NULL ) return E_NOMEM;
			*p_buf = b;
			*p_cap = (SZ)sizeof(T_DTANS) + 256;
		}
		er = ob_rea_tmo(k, 0, 0, *p_buf, *p_cap, &asz, tmo);
		if ( er == E_LIMIT && asz > *p_cap ) {
			UB	*b = (UB *)Krealloc(*p_buf, (size_t)asz);

			if ( b == NULL ) return E_NOMEM;
			*p_buf = b;
			*p_cap = asz;
			continue;		/* the message stays first on the channel: read again, whole */
		}
		return ( er < E_OK ) ? (SZ)er : asz;
	}
}

EXPORT ER tl_desk_ask( TL *t, T_DTREQ *rq, CONST UB *name, TS_UUID *proc )
{
	TS_UUID	d;
	T_DTANS	an;
	T_OBCRE	c;
	SZ	asz = 0, room = ( name != NULL ) ? dt_tail_room((SZ)knl_strlen((CONST char *)name)) : 0, n;
	UB	*msg;
	ID	k;
	ER	er;
	UD	until, now;
	BOOL	again, block = FALSE;

	if ( t == NULL || rq == NULL ) return E_PAR;
	if ( proc != NULL ) knl_memset(proc, 0, sizeof(*proc));
	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	if ( t->ans_key <= 0 ) {
		knl_memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		if ( ob_cre_obj(&c, &t->ans_ch) < E_OK ) return E_NOMEM;
		t->ans_key = ob_opn_obj(&t->ans_ch, OB_OP_READ | OB_O_NOWAIT);
		if ( t->ans_key <= 0 ) { (void)ob_del_obj(&t->ans_ch); t->ans_key = 0; return E_OBJ; }
	}
	rq->seq = ++t->seq;
	rq->reply = t->ans_ch;
	/* the request and its tail in one message */
	msg = (UB *)Kmalloc(sizeof(*rq) + (size_t)room);
	if ( msg == NULL ) return E_NOMEM;
	rq->tailsz = 0;
	if ( name != NULL ) (void)dt_tail_put(msg + sizeof(*rq), &rq->tailsz, room, DT_TAIL_NAME, name, -1);
	knl_memcpy(msg, rq, sizeof(*rq));
	k = ob_opn_obj(&d, OB_OP_WRITE);
	if ( k <= 0 ) {
		tl_free(msg);
		return E_OBJ;
	}
	er = ob_wri_rec(k, 0, 0, msg, (SZ)sizeof(*rq) + (SZ)rq->tailsz, &asz);
	ob_cls_obj(k);
	tl_free(msg);
	if ( er < E_OK ) return er;
	/*
	 * Nothing tells the caller's channel of the answer: the answer's
	 * channel is looked at, and then waited on at once until the time
	 * is up, or looked at again after the caller's wait let other work
	 * run
	 */
	until = tl_now_ms() + ANSWER_MS;
	for ( again = FALSE; ( now = tl_now_ms() ) < until; again = TRUE ) {
		BOOL	coop = (BOOL)( t->wait != NULL && !block );
		TMO	wait = coop ? TMO_POL : (TMO)( until - now );

		while ( ( n = msg_read(t->ans_key, &t->abuf, &t->acap, wait) ) >= 0 ) {
			wait = TMO_POL;
			if ( n < (SZ)sizeof(an) ) continue;
			knl_memcpy(&an, t->abuf, sizeof(an));
			if ( an.seq != rq->seq ) continue;
			if ( proc != NULL ) *proc = an.proc;
			return an.er;
		}
		if ( n == E_NOMEM ) return E_NOMEM;
		/* no other work to run: waited on at once from here */
		if ( coop && !t->wait(t->warg, until, again) ) block = TRUE;
	}
	return E_TMOUT;
}

EXPORT ER tl_obj_open_proc( TL *t, CONST TS_UUID *obj, UINT flags, TS_UUID *proc )
{
	T_DTREQ	rq;

	if ( obj == NULL ) return E_PAR;
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.flags = ( flags & TL_O_UNSEEN ) ? DT_F_UNSEEN : 0;
	rq.target = *obj;
	rq.recno = -1;
	return tl_desk_ask(t, &rq, NULL, proc);
}

EXPORT ER tl_obj_open( TL *t, CONST TS_UUID *obj, UINT flags )
{
	return tl_obj_open_proc(t, obj, flags, NULL);
}

/* ---------------------------------------------------------------- the leave */

EXPORT ER tl_peek_ask( TL *t )
{
	T_OBNTF		req;
	ID		nid;

	if ( t == NULL ) return E_PAR;
	/*
	 * Where the keys go (OB_E_FOCUS of the screen) is told only to a
	 * program with the leave, and asking it asks the person the first
	 * time (knl_wmobj_peek_self): the request is taken back at once. The
	 * screen's key is held from then on (tl_screen_hold)
	 */
	if ( t->disp <= 0 && ( t->disp = disp_open() ) <= 0 ) return E_OBJ;
	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_FOCUS;
	req.id = TL_NID + TL_NID_MAX;
	nid = ob_ntf_evt(t->disp, OB_REC_ANY, &req, t->chan);
	if ( nid > 0 ) (void)ob_can_evt(nid);
	return ( nid > 0 ) ? E_OK : ( nid < 0 ) ? (ER)nid : E_OBJ;
}
