/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	xfc_main.c
 *	ファイル変換: the accessory (design 17.17)
 *
 *	The main window lists the media as 仮身: every disk the device
 *	manager has (the partitions among them), mounted or not, then
 *	ネットワーク(FTP) and the FTP connections kept. Opening a disk (a
 *	double click, or Enter) mounts it when it is not and opens a window
 *	of its own that lists the root of the volume as 仮身 coloured by
 *	what they are (xfc_draw.c); a double click on a directory goes into
 *	it. Opening ネットワーク(FTP), or a connection kept, asks for the
 *	server in a panel, and 接続 opens the same kind of window on it.
 *	Several may be open at once; closing one lets its volume go, and
 *	the message says the medium may be pulled out only when the file
 *	layer has no mount of the disk left (fs_ref_dev), else why it is
 *	still held. 〈取り外し〉 in a disk's file list closes it and takes off
 *	the place under FS_MEDIA_DIR this program mounted the disk at as
 *	well; quitting takes off every such place, and leaves what came of
 *	it on the message line.
 *
 *	A disk of the BTRON file system -- a BTRON CD-ROM, or a partition
 *	that is the image of one -- is not mounted: its window lists the
 *	実身 the root file links to (xfc_btron.c), a 実身 that links to
 *	others is gone into as a directory is, and a 実身 carried out or
 *	taken in brings every 実身 it links to with it, made xmlTAD 実身
 *	the way an archive is taken out. No panel asks how.
 *
 *	In a file list the 仮身 are chosen by a click, added to with Shift,
 *	or taken in a rectangle pulled out over them. Carried out of the
 *	window, the desktop moves their outline with the pointer (a carry,
 *	include/ts/dtreq.h); let go over a window of the desktop that takes
 *	links, a panel asks how the files are to be made 実身, they are
 *	made there, on that window's volume, and a link to each is put
 *	where they were let go. Let go anywhere else, nothing happens.
 *
 *	仮身 dropped from the desktop on a file list are written into the
 *	directory it shows (or the directory let go on) after a panel has
 *	asked how, and the list shows what was written.
 *
 *	The keyboard does the same without the pointer: the arrows move
 *	(with Shift they choose a run), Space chooses, Enter opens,
 *	Backspace goes up, a letter goes to the next name that starts with
 *	what was typed, Ctrl+I makes what is chosen 実身 in a new box of
 *	ファイル変換の箱 (or in the figure the accessory was started on),
 *	Ctrl+O writes the object the accessory was started on (or what was
 *	taken in last) into the directory shown, Ctrl+M mounts the disk
 *	chosen in the main window and Ctrl+D takes it off (in a disk's file
 *	list, that disk).
 *
 *	What it did is said on the console too ("xfconv: ..."), which is
 *	what the tests follow.
 */

#include "xfc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ts/json.h>
#include <ts/obdrop.h>
#include <ts/obatr.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include "../dtask.h"
#include <ts/dt.h>
#include <ts/time.h>
#include <ts/hid.h>
#include <ts/bytes.h>
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>
#ifdef USE_SSH
#include <ts/sftp.h>
#endif

#define TITLE_H		34
#define FRAME_W		16
#define MEDIA_W		380
#define MEDIA_H		360
#define FILES_W		560
#define FILES_H		430
#define DBL_NS		( 450ULL * 1000000ULL )	/* a second press within this is a double one */

/* Keys: the keyboard's usages */
#define K_ENTER		0x28
#define K_ESC		0x29
#define K_BS		0x2A
#define K_SPACE		0x2C
#define K_HOME		0x4A
#define K_PGUP		0x4B
#define K_END		0x4D
#define K_PGDN		0x4E
#define K_RIGHT		0x4F
#define K_LEFT		0x50
#define K_DOWN		0x51
#define K_UP		0x52
#define K_KPENTER	0x58
#define M_CTRL		( HID_MOD_LCTRL | HID_MOD_RCTRL )
#define M_SHIFT		( HID_MOD_LSHIFT | HID_MOD_RSHIFT )

/* ---------------------------------------------------------------- state */

static XWIN	**xw;			/* the windows, each in memory of its own (so that a pointer to one stays good); xw[0] the main one */
static INT	nxw;			/* windows made: those in use and those let go for the next */
static XWIN	*media;			/* the main window: xw[0] */
static TS_UUID	ch;
static ID	port;
static ID	klist;			/* the list of the devices, watched */
static BOOL	closing;
static BOOL	quitting;		/* the windows being closed as the program ends */
static char	quitmsg[600];		/* what came of the disks let go then, for the message line */

/* The disks this program mounted under FS_MEDIA_DIR (〈マウント〉), taken off again when it ends */
#define MINE_MAX	16
static struct {
	TS_UUID	disk;
	char	name[32];
	BOOL	removable;
} mine[MINE_MAX];
static INT	nmine;

static XFCCONN	*conn;		/* the connections kept, as many as the settings have */
static INT	nconn;

static BOOL	o_tadjs, o_layout, o_sjis, o_ro, o_argbox;
static TS_UUID	argobj;
static BOOL	hasarg, argfig;
static char	*argname = NULL;	/* the object's name, whole; NULL none */
static TS_UUID	lastbox, lasttop;
static BOOL	haslast;
static char	*lastname = NULL;	/* the first one taken in, whole; NULL none */

/* a job under way */
static BOOL	busy, cancel;
static XWIN	*jobw;
static INT	done_n;
static char	job_what[64];

static void rescan( XWIN *w );
static void event( CONST T_OBNTM *m );
static void where_text( XWIN *w, char *out, INT max );

/* ---------------------------------------------------------------- saying things */

EXPORT void xfc_log( CONST char *s )
{
	char	line[600];

	snprintf(line, sizeof(line), "xfconv: %s\n", s);
	DLOG(APP, (CONST UB *)line);
}

/* A line at the foot of the window, on the message line and the console */
static void say( XWIN *w, CONST char *s, BOOL err )
{
	if ( w == NULL ) w = media;
	strncpy(w->status, s, sizeof(w->status) - 1);
	w->status[sizeof(w->status) - 1] = 0;
	w->status_err = err;
	if ( quitting ) {
		/* each told in turn, and all of them left on the message line at the end */
		size_t	l = strlen(quitmsg);

		snprintf(quitmsg + l, sizeof(quitmsg) - l, "%s%s", ( l > 0 ) ? "／" : "", s);
	}
	(void)wm_msg_put(s);
	xfc_log(s);
	w->dirty = TRUE;
}

static CONST char *err_text( ER er )
{
	switch ( er ) {
	case E_NOEXS:	return "ありません";
	case E_OACV:	return "許されていません";
	case E_NOMEM:	return "メモリが足りません";
	case E_LIMIT:	return "大きすぎるか、場所がありません";
	case E_TMOUT:	return "応答がありません";
	case E_ABORT:	return "中止しました";
	case E_IO:	return "読み書きできません";
	case E_BUSY:	return "使用中です";
	case E_NOSPT:	return "扱えません";
	default:	return "失敗しました";
	}
}

static void paint_all( void )
{
	INT	i;

	for ( i = 0; i < nxw; i++ ) {
		if ( xw[i]->used && xw[i]->dirty ) xfc_paint(xw[i]);
	}
}

/* ---------------------------------------------------------------- windows */

static XWIN *win_of( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < nxw; i++ ) {
		if ( xw[i]->used && ts_uuid_same(&xw[i]->win, u) ) return xw[i];
	}
	return NULL;
}

/* A window that is not in use: one let go before, or a new one (the table grows by doubling); NULL for no memory */
static XWIN *win_free( void )
{
	INT	i;
	XWIN	*w;

	for ( i = 1; i < nxw; i++ ) {
		if ( !xw[i]->used ) return xw[i];
	}
	if ( ( nxw & ( nxw - 1 ) ) == 0 || xw == NULL ) {
		INT	cap = ( nxw > 0 ) ? nxw * 2 : 8;
		XWIN	**nt = (XWIN **)realloc(xw, sizeof(XWIN *) * (size_t)cap);

		if ( nt == NULL ) return NULL;
		xw = nt;
	}
	w = (XWIN *)calloc(1, sizeof(XWIN));
	if ( w == NULL ) return NULL;
	xw[nxw++] = w;
	return w;
}

/* The window's object made, its drawing, and its notices at the accessory's channel */
static ER win_open( XWIN *w, CONST char *title, INT x, INT y, INT ww, INT wh )
{
	T_OBCRE		c;
	T_OBNTF		req;
	T_OBWPOS	wp;
	SZ		asz = 0;
	char		json[192];
	TS_UUID		prog;

	if ( xfc_uuid_parse(SYSDEF_PROG_XFCONV, &prog) ) {
		char	ps[40];

		xfc_uuid_str(&prog, ps);
		snprintf(json, sizeof(json), "{\"rect\":[%d,%d,%d,%d],\"attr\":15,\"icon\":\"%s\"}",
			 x, y, x + ww + FRAME_W, y + wh + TITLE_H, ps);
	} else {
		snprintf(json, sizeof(json), "{\"rect\":[%d,%d,%d,%d],\"attr\":15}", x, y, x + ww + FRAME_W, y + wh + TITLE_H);
	}
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)title;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)strlen(json);
	if ( ob_cre_obj(&c, &w->win) < E_OK ) return E_OBJ;
	w->kw = ob_opn_obj(&w->win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	w->gid = ( w->kw > 0 ) ? wm_obj_gid(w->kw) : E_ID;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY | OB_E_REDRAW
		   | OB_E_DELETE | OB_E_DROP | OB_E_WHEEL | OB_E_SCROLL;
	if ( w->kw <= 0 || w->gid < 0 || ob_ntf_evt(w->kw, OB_REC_ANY, &req, port) <= 0 ) {
		if ( w->kw > 0 ) ob_cls_obj(w->kw);
		(void)ob_del_obj(&w->win);
		w->kw = 0;
		return E_OBJ;
	}
	/* the work area the size asked for, whatever the frame takes */
	if ( ob_rea_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		wp.right = wp.left + ww + ( ( wp.right - wp.left ) - ( wp.wright - wp.wleft ) );
		wp.bottom = wp.top + wh + ( ( wp.bottom - wp.top ) - ( wp.wbottom - wp.wtop ) );
		(void)ob_wri_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	}
	w->used = TRUE;
	w->dirty = TRUE;
	w->press_row = -1;
	return E_OK;
}

static void win_raise( XWIN *w )
{
	T_OBWPOS	wp;
	SZ		asz = 0;

	if ( ob_rea_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		wp.z = 0;
		wp.flags |= OB_WP_SHOWN;
		(void)ob_wri_rec(w->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	}
}

/* Where a new file list goes: stepped from the main window */
static void place_new( INT *x, INT *y )
{
	T_OBWPOS	wp;
	SZ		asz = 0;
	INT		i, n = 0;

	for ( i = 1; i < nxw; i++ ) {
		if ( xw[i]->used ) n++;
	}
	*x = wm_new_x(160 + n * 26);	/* from the corner of the screen new windows open on */
	*y = wm_new_y(110 + n * 26);
	if ( media->kw > 0 && ob_rea_rec(media->kw, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		*x = wp.left + 60 + n * 26;
		*y = wp.top + 40 + n * 26;
		if ( wp.sw > 0 && *x + FILES_W + FRAME_W > wp.sw ) *x = wp.sw - FILES_W - FRAME_W;
		if ( wp.sh > 0 && *y + FILES_H + TITLE_H > wp.sh ) *y = wp.sh - FILES_H - TITLE_H;
		if ( *x < 0 ) *x = 0;
		if ( *y < 0 ) *y = 0;
	}
}

/* ---------------------------------------------------------------- lists */

static INT ent_cmp( CONST void *a, CONST void *b )
{
	CONST XFCENT	*x = (CONST XFCENT *)a, *y = (CONST XFCENT *)b;

	if ( x->kind != y->kind ) return (INT)x->kind - (INT)y->kind;
	return strcmp((CONST char *)x->name, (CONST char *)y->name);
}

/* The entries of a list let go: the list is empty, its room kept */
static void ent_clear( XWIN *w )
{
	INT	i;

	for ( i = 0; i < w->nent; i++ ) {
		free(w->ent[i].name);
		w->ent[i].name = NULL;
	}
	w->nent = 0;
}

/*
 * An entry added: the list holds as many as the directory or the medium
 * has, its room doubling when full. NULL only when there is no memory,
 * which the list then says (w->nomem).
 */
static XFCENT *ent_add( XWIN *w, UINT kind, CONST UB *name )
{
	XFCENT	*e;
	UB	*nm;
	size_t	len = strlen((CONST char *)name);

	if ( w->nent >= w->entcap ) {
		INT	cap = ( w->entcap > 0 ) ? w->entcap * 2 : XFC_ENT_FIRST;
		XFCENT	*ne = (XFCENT *)realloc(w->ent, sizeof(XFCENT) * (size_t)cap);

		if ( ne == NULL ) {
			w->nomem = TRUE;
			return NULL;
		}
		w->ent = ne;
		w->entcap = cap;
	}
	nm = (UB *)malloc(len + 1);
	if ( nm == NULL ) {
		w->nomem = TRUE;
		return NULL;
	}
	memcpy(nm, name, len + 1);
	e = &w->ent[w->nent++];
	memset(e, 0, sizeof(*e));
	e->kind = kind;
	e->size = -1;
	e->name = nm;
	e->hidden = (BOOL)( name[0] == '.' );
	return e;
}

static void keep_cur( XWIN *w )
{
	INT	rows = xfc_rows(w);

	if ( w->cur >= w->nent ) w->cur = w->nent - 1;
	if ( w->cur < 0 ) w->cur = 0;
	if ( w->cur < w->top ) w->top = w->cur;
	if ( w->cur >= w->top + rows ) w->top = w->cur - rows + 1;
	if ( w->top > w->nent - rows ) w->top = w->nent - rows;
	if ( w->top < 0 ) w->top = 0;
}

static INT marked( XWIN *w )
{
	INT	i, n = 0;

	for ( i = 0; i < w->nent; i++ ) {
		if ( w->ent[i].marked ) n++;
	}
	return n;
}

/* What is chosen, said at the foot and on the console */
static void tell_chosen( XWIN *w )
{
	char	s[400];
	INT	i, n = 0, at;

	at = snprintf(s, sizeof(s), "selected %d:", marked(w));
	for ( i = 0; i < w->nent && at < (INT)sizeof(s) - 40; i++ ) {
		if ( !w->ent[i].marked ) continue;
		at += snprintf(s + at, sizeof(s) - at, "%s %s", ( n++ > 0 ) ? "," : "", w->ent[i].name);
		if ( at >= (INT)sizeof(s) ) at = (INT)sizeof(s) - 1;	/* a long name: the line ends there */
	}
	xfc_log(s);
	if ( w->kind == W_FILES ) {
		if ( n == 0 ) where_text(w, w->status, sizeof(w->status));
		else snprintf(w->status, sizeof(w->status), "%d 個を選択（運ぶと実身にします）", n);
		w->status_err = FALSE;
	}
	w->dirty = TRUE;
}

static void choose_none( XWIN *w )
{
	INT	i;

	for ( i = 0; i < w->nent; i++ ) w->ent[i].marked = FALSE;
}

/* Only entry i chosen */
static void choose_one( XWIN *w, INT i )
{
	choose_none(w);
	if ( i >= 0 && i < w->nent ) w->ent[i].marked = TRUE;
	w->cur = w->anchor = i;
	keep_cur(w);
}

/* The run from the anchor to i chosen */
static void choose_run( XWIN *w, INT i )
{
	INT	a = w->anchor, k;

	if ( a < 0 || a >= w->nent ) a = i;
	choose_none(w);
	for ( k = ( a < i ) ? a : i; k <= ( ( a < i ) ? i : a ); k++ ) {
		if ( w->ent[k].kind == E_DIR || w->ent[k].kind == E_FILE || w->kind == W_MEDIA ) w->ent[k].marked = TRUE;
	}
	w->cur = i;
	keep_cur(w);
}

/*
 * Where a disk is mounted, and what is on it, from its attributes
 * (tessronos.mount, tessronos.format): a kind no file system here
 * mounts is shown as such and not offered to be opened.
 */
static void disk_mount( ID key, XFCENT *e )
{
	T_JSON	root, tf, m;
	UB	*a = NULL, fs[FS_FIMPNM_MAX];
	INT	len;

	e->mount[0] = 0;
	e->ro = FALSE;
	e->fmt[0] = 0;
	e->nofs = FALSE;
	len = ob_atr_read(key, 0, &a);
	if ( len >= 0 && js_parse(a, len, &root) >= E_OK
	  && js_get(&root, "tessronos", &tf) >= E_OK ) {
		if ( js_get(&tf, "mount", &m) >= E_OK ) {
			(void)js_get_str(&m, "path", e->mount, sizeof(e->mount));
			e->ro = js_get_bool(&m, "readonly", FALSE);
		}
		if ( js_get(&tf, "format", &m) >= E_OK ) {
			(void)js_get_str(&m, "kind", (UB *)e->fmt, sizeof(e->fmt));
			fs[0] = 0;
			(void)js_get_str(&m, "fs", fs, sizeof(fs));
			e->nofs = (BOOL)( fs[0] == 0 );
		}
	}
	free(a);
}

/* Why a disk could not be mounted, in words */
static void mount_failed( XFCENT *e, ER er, char *s, INT max )
{
	if ( er == EX_NOTSUP && strcmp(e->fmt, "TSFS") == 0 ) {
		snprintf(s, max, "%s は実身のディスク（TSFS）です。ディスク操作の接続で使ってください", e->name);
	} else if ( er == EX_NOTSUP ) {
		snprintf(s, max, "%s：この形式は扱えません（%s）", e->name, e->fmt[0] != 0 ? e->fmt : "不明");
	} else {
		snprintf(s, max, "%s をマウントできません（%d）", e->name, (INT)er);
	}
}

/*
 * Every disk watched with one request on the list of the devices: a
 * disk that comes or goes, a medium put in or taken out, a volume
 * mounted or taken off, each told naming the disk.
 */
static void watch_devices( void )
{
	CONST TS_UUID	devlist = OB_UUID_DEVLIST_INIT;
	T_OBNTF		req;

	klist = ob_opn_obj(&devlist, OB_OP_ATRRD);
	if ( klist <= 0 ) return;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_ATTACH | OB_E_DETACH | OB_E_DELETE;
	req.id = 1;
	if ( ob_ntf_evt(klist, OB_REC_ANY, &req, port) <= 0 ) xfc_log("no notices of the devices");
}

/* The name a connection kept is shown by */
static void conn_label( CONST XFCCONN *c, UB *out, INT max )
{
	INT	n;

	if ( XS(c->name)[0] != 0 ) n = snprintf((char *)out, max, "%s", XS(c->name));
	else n = snprintf((char *)out, max, "%s://%s%s%s", c->ssh ? "sftp" : "ftp", XS(c->user),
			  XS(c->user)[0] != 0 ? "@" : "", XS(c->host));
	if ( n >= max && max > 0 ) {
		/* a label shown in the room there is: cut at a letter's end, never inside one */
		n = max - 1;
		while ( n > 0 && ( out[n] & 0xC0 ) == 0x80 ) n--;
		out[n] = 0;
	}
}

static void media_scan( XWIN *w )
{
	TS_UUID	*list;
	T_OBREF	r;
	XFCENT	*e;
	INT	cnt = 0, i, n0;
	UB	nm[256 + 32];
	ID	key;
	char	s[160], sz[40];
	UINT	sum = 0;

	ent_clear(w);
	w->nomem = FALSE;
	/* every disk and partition, a page at a time (ui_lst_obj) */
	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_DISK, &list);
	if ( cnt > 0 ) {
		for ( i = 0; i < cnt; i++ ) {
			if ( ob_ref_obj(&list[i], &r) < E_OK || r.sub != OB_S_DISK ) continue;
			{
				UB	*dn = ui_obj_name(&list[i]);	/* a T-Kernel device's name */

				e = ( dn != NULL ) ? ent_add(w, E_DISK, dn) : NULL;
				free(dn);
			}
			if ( e == NULL ) break;
			e->uuid = list[i];
			e->size = (D)r.size;
			key = ob_opn_obj(&list[i], OB_OP_ATRRD);
			if ( key > 0 ) {
				T_OBREC	rc[2];
				INT	nr = 0;

				disk_mount(key, e);
				if ( ob_lst_rec(key, rc, 2, &nr) >= E_OK && nr >= 2 ) e->size = (D)rc[1].size;
				ob_cls_obj(key);
			}
			e->faint = (BOOL)( e->size == 0 );
			/* the kernel said what is on it; the BTRON file system is read here, without mounting */
			if ( !e->faint && e->mount[0] == 0 && ( e->fmt[0] == 0 || strncmp(e->fmt, "BTRON", 5) == 0 ) ) {
				(void)xfc_bt_probe(&e->uuid, e->size, e->btron, sizeof(e->btron));
			}
		}
	}
	free(list);
	n0 = w->nent;
	qsort(w->ent, n0, sizeof(XFCENT), ent_cmp);
	(void)ent_add(w, E_NEWFTP, (CONST UB *)"ネットワーク(FTP)");
	for ( i = 0; i < nconn; i++ ) {
		conn_label(&conn[i], nm, sizeof(nm));
		e = ent_add(w, E_FTP, nm);
		if ( e != NULL ) e->conn = i;
	}
	keep_cur(w);

	/* said, and drawn, when it is not what it was */
	for ( i = 0; i < w->nent; i++ ) {
		sum = xfu_crc32(sum, w->ent[i].name, strlen((char *)w->ent[i].name) + 1);
		sum = xfu_crc32(sum, w->ent[i].mount, strlen((char *)w->ent[i].mount) + 1);
		sum = xfu_crc32(sum, (CONST UB *)&w->ent[i].ro, sizeof(w->ent[i].ro));
		sum = xfu_crc32(sum, (CONST UB *)w->ent[i].btron, strlen(w->ent[i].btron) + 1);
	}
	if ( sum == w->sum ) return;
	w->sum = sum;
	w->dirty = TRUE;
	for ( i = 0; i < n0; i++ ) {
		xfc_size_text(w->ent[i].size, sz, sizeof(sz));
		snprintf(s, sizeof(s), "media %s %s %s%s%s%s", w->ent[i].name, sz,
			 w->ent[i].mount[0] != 0 ? (CONST char *)w->ent[i].mount : "-", w->ent[i].ro ? " ro" : "",
			 w->ent[i].btron[0] != 0 ? " btron " : "", w->ent[i].btron);
		xfc_log(s);
	}
	snprintf(s, sizeof(s), "connections %d", nconn);
	xfc_log(s);
}

/* The names of the directory shown */
static INT list_put( void *arg, CONST T_XFUENT *x )
{
	XWIN	*w = (XWIN *)arg;
	XFCENT	*e;

	e = ent_add(w, ( x->kind == XFU_K_DIR ) ? E_DIR : E_FILE, x->name);
	if ( e == NULL ) return -1;
	e->size = x->size;
	e->mtime = x->mtime;
	e->iso = (BOOL)( w->bt != NULL );	/* a BTRON CD-ROM's ISO 9660 side */
	return 0;
}

/* The ISO 9660 side of a BTRON CD-ROM: its folder at the foot of the root, and its directories */
#define ISO_DIR		"@iso"
#define ISO_NAME	"ISO 9660"

static BOOL in_iso( CONST UB *dir )
{
	return (BOOL)( strncmp((CONST char *)dir, ISO_DIR, 4) == 0 && ( dir[4] == 0 || dir[4] == '/' ) );
}

/* A path of the window ("@iso/DOCS") as a path of the ISO 9660 tree ("DOCS") */
static CONST UB *iso_path( CONST UB *dir )
{
	return ( dir[4] == '/' ) ? dir + 5 : dir + 4;
}

/* A 実身 of a BTRON disk that the one shown links to */
static INT bt_put( void *arg, CONST UB *name, INT fid, BOOL links, D size )
{
	XWIN	*w = (XWIN *)arg;
	XFCENT	*e;

	e = ent_add(w, links ? E_DIR : E_FILE, name);
	if ( e == NULL ) return -1;
	e->fid = fid;
	e->size = size;
	e->hidden = FALSE;
	return 0;
}

/*
 * What the person is shown for the window's disk: the name of its device
 * object; an FTP connection by its address
 */
static CONST char *shown_of( CONST XWIN *w )
{
	return w->label;
}

/* What the window shows, for the line at its foot: a BTRON disk's by the names of its 実身 */
static void where_text( XWIN *w, char *out, INT max )
{
	char	d[XFU_PATH_MAX];

	if ( w->bt != NULL && in_iso(w->dir) ) snprintf(d, sizeof(d), "%s%s%s", ISO_NAME, iso_path(w->dir)[0] != 0 ? "/" : "",
							 iso_path(w->dir));
	else if ( w->bt != NULL ) xfc_bt_names(w, w->dir, d, sizeof(d));
	else snprintf(d, sizeof(d), "%s", w->dir);
	snprintf(out, max, "%s%s%s", shown_of(w), d[0] != 0 ? "/" : "", d);
}

/* The directory listed again; the names in keep (NUL between, NUL NUL at the end) chosen */
static ER files_scan( XWIN *w, CONST UB *keep )
{
	char	s[XFU_PATH_MAX + 64], where[XFU_PATH_MAX + 64];
	INT	i, n0;
	ER	er;
	CONST UB *k;

	ent_clear(w);
	w->nomem = FALSE;
	(void)ent_add(w, E_VOL, w->dev);
	if ( w->dir[0] != 0 ) (void)ent_add(w, E_UP, (CONST UB *)"..");
	n0 = w->nent;
	if ( w->bt != NULL && in_iso(w->dir) ) {
		/* the files beside the partition, by their names */
		er = ( w->niso > 0 ) ? w->tree.list(w->tree.ctx, iso_path(w->dir), list_put, w) : E_NOEXS;
		qsort(w->ent + n0, w->nent - n0, sizeof(XFCENT), ent_cmp);
	} else if ( w->bt != NULL ) {
		/* in the order of the link records, as the 実身 shows its 仮身; at the root, the ISO 9660 side after them */
		er = xfc_bt_list(w, xfc_bt_fid(w->dir), bt_put, w);
		if ( er >= E_OK && w->dir[0] == 0 && w->niso > 0 ) {
			XFCENT	*e = ent_add(w, E_DIR, (CONST UB *)ISO_NAME);

			if ( e != NULL ) {
				e->iso = TRUE;
				e->size = -1;
				e->fid = -1;
			}
		}
	} else {
		er = w->tree.list(w->tree.ctx, w->dir, list_put, w);
		qsort(w->ent + n0, w->nent - n0, sizeof(XFCENT), ent_cmp);
	}
	for ( k = keep; k != NULL && *k != 0; k += strlen((CONST char *)k) + 1 ) {
		for ( i = n0; i < w->nent; i++ ) {
			if ( strcmp((CONST char *)w->ent[i].name, (CONST char *)k) == 0 ) {
				w->ent[i].marked = TRUE;
				w->cur = i;
			}
		}
	}
	keep_cur(w);
	w->dirty = TRUE;
	where_text(w, where, sizeof(where));
	snprintf(s, sizeof(s), "dir %s %d entries", where, w->nent - n0);
	xfc_log(s);
	if ( er < E_OK ) {
		/* what went wrong, and for a server its last reply and how its data went */
		if ( w->is_ftp && w->ftp != NULL && w->ftp->ssh == NULL ) {
			snprintf(s, sizeof(s), "dir failed %d reply %d %s data %s", (INT)er, w->ftp->code, w->ftp->text,
				 w->ftp->active ? ( w->ftp->port ? "port" : "eprt" ) : w->ftp->pasv ? "pasv" : "epsv");
		} else {
			snprintf(s, sizeof(s), "dir failed %d", (INT)er);
		}
		xfc_log(s);
	}
	for ( i = n0; i < w->nent && i < n0 + 64; i++ ) {
		snprintf(s, sizeof(s), "- %s%s %d", w->ent[i].name, ( w->ent[i].kind == E_DIR ) ? "/" : "",
			 (INT)w->ent[i].size);
		xfc_log(s);
	}
	if ( w->nomem ) {
		/* the list could not hold every entry: said, not left to look whole */
		snprintf(w->status, sizeof(w->status), "%s：メモリが足りないため、%d 個までしか出せません", where, w->nent - n0);
		w->status_err = TRUE;
		xfc_log("dir short of memory");
		return E_NOMEM;
	}
	if ( er >= E_OK ) {
		snprintf(w->status, sizeof(w->status), "%s（%d 個）", where, w->nent - n0);
		w->status_err = FALSE;
	}
	return er;
}

static void rescan( XWIN *w )
{
	if ( w->kind == W_MEDIA ) {
		w->sum = 0;
		media_scan(w);
	} else if ( files_scan(w, NULL) < E_OK ) {
		say(w, "一覧を読めません", TRUE);
	}
}

/* ---------------------------------------------------------------- directories */

/* The directory shown remembered, the latest first, each once */
static void hist_put( XWIN *w )
{
	INT	i;

	if ( w->hist == NULL ) return;
	for ( i = 0; i < w->nhist; i++ ) {
		if ( strcmp((char *)w->hist[i], (char *)w->dir) == 0 ) break;
	}
	if ( i == w->nhist && w->nhist < XFC_HIST ) w->nhist++;
	if ( i >= XFC_HIST ) i = XFC_HIST - 1;
	memmove(w->hist[1], w->hist[0], (size_t)i * XFU_PATH_MAX);
	strcpy((char *)w->hist[0], (char *)w->dir);
}

static void go_to( XWIN *w, CONST UB *dir )
{
	UB	was[XFU_PATH_MAX];

	strcpy((char *)was, (char *)w->dir);
	snprintf((char *)w->dir, sizeof(w->dir), "%s", dir);
	w->cur = 0;
	w->top = 0;
	w->anchor = -1;
	if ( files_scan(w, NULL) < E_OK ) {
		say(w, "ディレクトリを読めません", TRUE);
		strcpy((char *)w->dir, (char *)was);
		(void)files_scan(w, NULL);
		return;
	}
	hist_put(w);
}

static void go_up( XWIN *w )
{
	UB	d[XFU_PATH_MAX];
	INT	i, cut = 0;

	if ( w->kind != W_FILES || w->dir[0] == 0 ) return;
	strcpy((char *)d, (char *)w->dir);
	for ( i = 0; d[i] != 0; i++ ) {
		if ( d[i] == '/' ) cut = i;
	}
	d[cut] = 0;
	go_to(w, d);
}

/* dir, '/', name into out */
static ER path_join( UB *out, INT max, CONST UB *dir, CONST UB *name )
{
	INT	n = snprintf((char *)out, max, "%s%s%s", dir, dir[0] != 0 ? "/" : "", name);

	return ( n < max ) ? E_OK : E_LIMIT;
}

/* ---------------------------------------------------------------- media opened */

static XWIN *files_new( CONST char *title )
{
	XWIN	*w = win_free();
	INT	x, y;

	if ( w == NULL ) {
		say(media, "メモリが足りないため、ウインドウを開けません", TRUE);
		return NULL;
	}
	memset(w, 0, sizeof(*w));
	w->kind = W_FILES;
	w->fsx = (T_XFUFS *)malloc(sizeof(T_XFUFS));
	w->hist = (UB (*)[XFU_PATH_MAX])malloc((size_t)XFC_HIST * XFU_PATH_MAX);
	place_new(&x, &y);
	if ( w->fsx == NULL || w->hist == NULL || win_open(w, title, x, y, FILES_W, FILES_H) < E_OK ) {
		free(w->fsx);
		free(w->hist);
		ent_clear(w);
		free(w->ent);
		memset(w, 0, sizeof(*w));
		say(media, "ウインドウを開けません", TRUE);
		return NULL;
	}
	w->anchor = -1;
	return w;
}

static void files_free( XWIN *w )
{
	if ( w->kw > 0 ) ob_cls_obj(w->kw);
	(void)ob_del_obj(&w->win);
	ent_clear(w);
	free(w->ent);
	free(w->fsx);
	free(w->ftx);
	free(w->ftp);
	free(w->hist);
	xfc_net_free(&w->xnet);
	memset(w, 0, sizeof(*w));
}

/* A server let go, by whichever way it was reached */
static void xfc_bye( T_FTP *f )
{
#ifdef USE_SSH
	if ( f->ssh != NULL ) {
		ssh_close((T_SSH *)f->ssh);
		f->ssh = NULL;
		return;
	}
#endif
	(void)ftp_close(f);
}

/* ---------------------------------------------------------------- disks let go */

/* Whether a disk is a medium that is pulled out: a USB disk, or a card */
static BOOL disk_removable( CONST XFCENT *e )
{
	return (BOOL)( e->name[0] == 'u' || e->name[0] == 's' || e->name[0] == 'm' );
}

static INT mine_find( CONST TS_UUID *disk )
{
	INT	i;

	for ( i = 0; i < nmine; i++ ) {
		if ( ts_uuid_same(&mine[i].disk, disk) ) return i;
	}
	return -1;
}

static void mine_add( CONST TS_UUID *disk, CONST char *name, BOOL removable )
{
	if ( mine_find(disk) >= 0 || nmine >= MINE_MAX ) return;
	mine[nmine].disk = *disk;
	snprintf(mine[nmine].name, sizeof(mine[nmine].name), "%s", name);
	mine[nmine].removable = removable;
	nmine++;
}

static void mine_drop( INT i )
{
	if ( i < 0 || i >= nmine ) return;
	memmove(&mine[i], &mine[i + 1], sizeof(mine[0]) * (size_t)( nmine - i - 1 ));
	nmine--;
}

/* How a disk's volume is in use now, asked through a key of its device object opened for that */
static ER disk_use( CONST TS_UUID *disk, T_FSRDEV *u )
{
	ID	key = ob_opn_obj(disk, OB_OP_R);
	ER	er;

	if ( key <= 0 ) return (ER)key;
	er = fs_ref_dev(key, u);
	ob_cls_obj(key);
	return er;
}

/* The place under FS_MEDIA_DIR taken off, with a key of the rights the mount was made with */
static ER detach_media( CONST TS_UUID *disk, UINT flags )
{
	ID	key = ob_opn_obj(disk, OB_OP_R | ( ( flags & FS_MNT_RDONLY ) ? 0 : OB_OP_WRITE ));
	ER	er = ( key > 0 ) ? fs_detach_dev(key) : (ER)key;

	if ( key > 0 ) ob_cls_obj(key);
	return er;
}

/*
 * What is said once a disk was let go -- its window closed, or taken
 * off: that the medium may be pulled out only when the file layer has
 * no mount of it left, else what still holds it. A mount goes only once
 * nothing of it is open, so closing this program's own root of the disk
 * does not take off what others hold. With eject, the place under
 * FS_MEDIA_DIR this program mounted it at goes too. Answers whether the
 * disk is still held.
 */
static BOOL disk_left( CONST char *name, CONST TS_UUID *disk, BOOL removable, BOOL eject, char *s, size_t n )
{
	T_FSRDEV u;
	char	l[200];
	INT	k = mine_find(disk), others;
	ER	er;

	er = disk_use(disk, &u);
	if ( er < E_OK ) {
		snprintf(s, n, "%s を閉じました（使用状況を調べられません：%d）", name, (INT)er);
		return TRUE;
	}
	if ( eject && u.mounted && u.media && k >= 0 ) {
		er = detach_media(disk, u.flags);
		if ( er == EX_BUSY ) {
			snprintf(l, sizeof(l), "unmount %s busy", name);
			xfc_log(l);
			snprintf(s, n, "%s を取り外せません：ほかのプログラムが %s のファイルを開いています",
				 name, (CONST char *)u.path);
			return TRUE;
		}
		if ( er < E_OK ) {
			snprintf(s, n, "%s を取り外せません（%d）", name, (INT)er);
			return TRUE;
		}
		mine_drop(k);
		k = -1;
		snprintf(l, sizeof(l), "unmounted %s", name);
		xfc_log(l);
		if ( disk_use(disk, &u) < E_OK ) u.mounted = FALSE;
	}
	if ( !u.mounted ) {
		mine_drop(k);
		snprintf(l, sizeof(l), "released %s", name);
		xfc_log(l);
		snprintf(s, n, removable ? "%s を取り外しました。媒体を取り出せます" : "%s を取り外しました", name);
		return FALSE;
	}
	others = u.nvol + u.nfile - u.nown;
	snprintf(l, sizeof(l), "held %s at %s vol %d file %d own %d", name,
		 u.path[0] != 0 ? (CONST char *)u.path : "-", (INT)u.nvol, (INT)u.nfile, (INT)u.nown);
	xfc_log(l);
	if ( u.media && k >= 0 ) {
		snprintf(s, n, "%s は %s にマウントしたままです。〈取り外し〉で外すと取り出せます",
			 name, (CONST char *)u.path);
	} else if ( u.media ) {
		snprintf(s, n, "%s は、ほかのプログラムが %s にマウントしているため、まだ取り出せません",
			 name, (CONST char *)u.path);
	} else if ( u.system ) {
		snprintf(s, n, "%s は、システムが使っているため取り出せません", name);
	} else if ( others > 0 ) {
		snprintf(s, n, "%s は、ほかのプログラムが使っているため、まだ取り出せません（開いているもの %d）",
			 name, (INT)others);
	} else {
		snprintf(s, n, "%s は、このプログラムがまだ使っているため、取り出せません", name);
	}
	return TRUE;
}

/*
 * A file list closed: its server let go, or its disk's root, and what
 * that came to told. With eject (〈取り外し〉, and the end of the
 * program) the place under FS_MEDIA_DIR this program mounted the disk
 * at is taken off as well.
 */
static void files_close_how( XWIN *w, BOOL eject )
{
	char	s[300];
	ER	er;

	if ( w->is_ftp && w->ftp != NULL ) {
		xfc_bye(w->ftp);
		snprintf(s, sizeof(s), "disconnected %s", w->label);
		xfc_log(s);
	}
	if ( w->bt != NULL ) {
		xfc_bt_close(w);
		snprintf(s, sizeof(s), "closed btron %s", w->dev);
		xfc_log(s);
		if ( w->removable ) {
			snprintf(s, sizeof(s), "%s を閉じました。媒体を取り出せます", w->dev);
			say(media, s, FALSE);
		}
	}
	if ( w->mounted ) {
		/* the disk's root let go, and the device object with it: the file layer lets the disk go with the last */
		er = fs_close(w->vd);
		if ( w->vkey > 0 ) ob_cls_obj(w->vkey);
		w->vkey = 0;
		w->mounted = FALSE;
		if ( er < 0 ) {
			snprintf(s, sizeof(s), "%s を取り外せません（%d）", w->dev, (INT)er);
			say(media, s, TRUE);
		} else {
			BOOL	held;

			snprintf(s, sizeof(s), "closed disk %s", w->dev);
			xfc_log(s);
			held = disk_left((CONST char *)w->dev, &w->disk, w->removable, eject, s, sizeof(s));
			say(media, s, held);
		}
	}
	files_free(w);
	if ( media != NULL && media->used ) {
		media->sum = 0;
		media_scan(media);
	}
}

static void files_close( XWIN *w )
{
	files_close_how(w, FALSE);
}

static XWIN *files_of_disk( CONST TS_UUID *disk )
{
	INT	i;

	for ( i = 1; i < nxw; i++ ) {
		if ( xw[i]->used && !xw[i]->is_ftp && ts_uuid_same(&xw[i]->disk, disk) ) return xw[i];
	}
	return NULL;
}

/* A disk of the BTRON file system shown in a window of its own: the 実身 its root file links to */
static void open_btron( XFCENT *e )
{
	XWIN	*w;
	char	s[200];
	ER	er;

	w = files_new(e->btron);
	if ( w == NULL ) return;
	w->disk = e->uuid;
	w->ro = TRUE;
	w->removable = disk_removable(e);
	er = xfc_bt_open(w, &e->uuid);
	if ( er < E_OK ) {
		snprintf(s, sizeof(s), "%s を読めません：%s（%d）", e->name, err_text(er), (INT)er);
		files_free(w);
		say(media, s, TRUE);
		return;
	}
	snprintf((char *)w->dev, sizeof(w->dev), "%s", xfc_bt_name(w));
	snprintf(w->label, sizeof(w->label), "%s", e->name);
	snprintf(w->source, sizeof(w->source), "btron");
	w->niso = xfc_bt_iso_tree(w, &w->tree);
	if ( w->niso > 0 ) {
		snprintf(s, sizeof(s), "iso %s %d entries", e->name, w->niso);
		xfc_log(s);
	}
	snprintf(s, sizeof(s), "window %s", e->name);
	xfc_log(s);
	go_to(w, (CONST UB *)"");
	snprintf(s, sizeof(s), "%s（%s）を開きました", w->dev, e->name);
	say(media, s, FALSE);
}

/* Whether a disk is one the system mounted for itself (the boot disk among them): mounted, but not under FS_MEDIA_DIR */
static BOOL disk_held( CONST XFCENT *e )
{
	return (BOOL)( e->mount[0] != 0
		    && strncmp((CONST char *)e->mount, FS_MEDIA_DIR "/", strlen(FS_MEDIA_DIR) + 1) != 0 );
}

/* The window of a disk's files, its names and what it is, once its tree is to be made */
static XWIN *disk_window( XFCENT *e, BOOL ro )
{
	XWIN	*w = files_new((CONST char *)e->name);

	if ( w == NULL ) return NULL;
	w->disk = e->uuid;
	w->ro = ro;
	w->removable = disk_removable(e);
	snprintf((char *)w->dev, sizeof(w->dev), "%s", e->name);
	snprintf(w->label, sizeof(w->label), "%s", e->name);
	snprintf(w->source, sizeof(w->source), "%s", ( e->name[0] == 'u' ) ? "usb"
		 : ( e->name[0] == 's' || e->name[0] == 'm' ) ? "sd" : "fat");
	return w;
}

/* The window shown at its root, and told */
static void disk_shown( XWIN *w )
{
	char	s[200];

	snprintf(s, sizeof(s), "window %s", w->dev);
	xfc_log(s);
	go_to(w, (CONST UB *)"");
	snprintf(s, sizeof(s), "%s を開きました", shown_of(w));
	say(media, s, FALSE);
	media->sum = 0;
	media_scan(media);
}

/*
 * A disk the system holds is not the person's as a device: its device
 * object gives the ordinary users its attributes only, and its blocks
 * are the system's. Its files are reached where the system mounted them,
 * each with the rights the file layer gives there, as any program reaches
 * them; the window shows the disk's name, not that place.
 */
static void open_held( XFCENT *e )
{
	XWIN	*w;
	char	s[200];

	w = disk_window(e, e->ro);
	if ( w == NULL ) return;
	w->mounted = FALSE;
	if ( xfu_fs_tree(w->fsx, (CONST char *)e->mount, &w->tree) < E_OK ) {
		say(media, "ディレクトリを開けません", TRUE);
		files_close(w);
		return;
	}
	snprintf(s, sizeof(s), "opened disk %s held%s", e->name, e->ro ? " ro" : "");
	xfc_log(s);
	disk_shown(w);
}

/*
 * A disk's file system shown in a window of its own from its root: opened
 * from the disk's device object (fs_opn_vol), its files named by paths
 * below its root only -- the place the file layer may also show it at is
 * never named. A disk the person may not write is opened for reading;
 * one the system holds for itself is reached as open_held says.
 */
static void open_disk( XFCENT *e )
{
	XWIN	*w;
	char	s[200];
	BOOL	ro = o_ro;
	ID	key;
	INT	vd;

	w = files_of_disk(&e->uuid);
	if ( w != NULL ) {
		win_raise(w);
		return;
	}
	if ( e->faint ) {
		snprintf(s, sizeof(s), "%s に媒体が入っていません", e->name);
		say(media, s, TRUE);
		return;
	}
	if ( e->btron[0] != 0 ) {
		open_btron(e);
		return;
	}
	if ( disk_held(e) ) {
		open_held(e);
		return;
	}
	key = ob_opn_obj(&e->uuid, OB_OP_R | ( ro ? 0 : OB_OP_WRITE ));
	if ( key == E_OACV && !ro ) {
		ro = TRUE;
		key = ob_opn_obj(&e->uuid, OB_OP_R);
	}
	if ( key <= 0 ) {
		snprintf(s, sizeof(s), "%s を開けません：%s", e->name, err_text((ER)key));
		say(media, s, TRUE);
		return;
	}
	/* the file system of the kind that is on it */
	vd = fs_opn_vol(key, NULL, ro ? FS_MNT_RDONLY : 0);
	if ( vd < 0 ) {
		ob_cls_obj(key);
		mount_failed(e, (ER)vd, s, sizeof(s));
		say(media, s, TRUE);
		snprintf(s, sizeof(s), "mount %s refused %d %s", e->name, (INT)vd, e->fmt);
		xfc_log(s);
		return;
	}
	snprintf(s, sizeof(s), "opened disk %s%s", e->name, ro ? " ro" : "");
	xfc_log(s);
	w = disk_window(e, ro);
	if ( w == NULL ) {
		(void)fs_close(vd);
		ob_cls_obj(key);
		return;
	}
	w->mounted = TRUE;
	w->vd = vd;
	w->vkey = key;
	if ( xfu_vol_tree(w->fsx, vd, "", &w->tree) < E_OK ) {
		say(media, "ディレクトリを開けません", TRUE);
		files_close(w);
		return;
	}
	disk_shown(w);
}

static void conn_drop( INT i );
static void open_ftp( CONST XFCCONN *from );

/* The entry of the main window under the cursor, NULL when there is none */
static XFCENT *media_cur( void )
{
	return ( media->cur >= 0 && media->cur < media->nent ) ? &media->ent[media->cur] : NULL;
}

/*
 * What 〈マウント〉 can do with an entry: a disk mounted nowhere and not
 * opened by a window, or a kept FTP connection, connected to
 */
static BOOL can_mount( CONST XFCENT *e )
{
	XWIN	*w;

	if ( e == NULL ) return FALSE;
	if ( e->kind == E_FTP ) return TRUE;
	if ( e->kind != E_DISK || e->mount[0] != 0 ) return FALSE;
	w = files_of_disk(&e->uuid);
	return (BOOL)( w == NULL || !w->mounted );
}

/*
 * What 〈取り外し〉 can do with an entry: a disk mounted by the person or
 * opened by a window of its own; the system's own mounts are not the
 * person's to take off. A kept FTP connection is let go and forgotten.
 */
static BOOL can_unmount( CONST XFCENT *e )
{
	XWIN	*w;

	if ( e == NULL ) return FALSE;
	if ( e->kind == E_FTP ) return TRUE;
	if ( e->kind != E_DISK ) return FALSE;
	w = files_of_disk(&e->uuid);
	if ( w != NULL && w->mounted ) return TRUE;
	return (BOOL)( e->mount[0] != 0 && !disk_held(e) );
}

/* 〈マウント〉: the disk under the cursor mounted, or the kept connection connected to */
static void mount_cur( void )
{
	XFCENT	*e = media_cur();
	XWIN	*w;
	char	s[200];
	ID	key;
	ER	er;

	if ( !can_mount(e) ) {
		say(media, "マウントするディスクを選んでください", TRUE);
		return;
	}
	if ( e->kind == E_FTP ) {
		open_ftp(&conn[e->conn]);
		return;
	}
	w = files_of_disk(&e->uuid);
	if ( w != NULL ) files_free(w);
	key = ob_opn_obj(&e->uuid, OB_OP_R | ( o_ro ? 0 : OB_OP_WRITE ));
	er = ( key > 0 ) ? fs_attach_dev(key, NULL, o_ro ? FS_MNT_RDONLY : 0) : (ER)key;
	if ( key > 0 ) ob_cls_obj(key);
	if ( er < 0 ) {
		mount_failed(e, er, s, sizeof(s));
		say(media, s, TRUE);
	} else {
		snprintf(s, sizeof(s), "mounted %s/%s%s", FS_MEDIA_DIR, e->name, o_ro ? " ro" : "");
		xfc_log(s);
		mine_add(&e->uuid, (CONST char *)e->name,
			 disk_removable(e));
		snprintf(s, sizeof(s), "%s をマウントしました", e->name);
		say(media, s, FALSE);
	}
	media->sum = 0;
	media_scan(media);
}

/* 〈取り外し〉: the disk under the cursor taken off, or the kept connection let go and forgotten */
static void unmount_cur( void )
{
	XFCENT	*e = media_cur();
	XWIN	*w;
	char	s[300];
	ID	key;
	ER	er;

	if ( e != NULL && e->kind == E_DISK && disk_held(e) ) {
		/* the system's own mount: not the person's to take off, nor its device to open */
		snprintf(s, sizeof(s), "%s を取り外せません：システムがマウントしたものです", e->name);
		say(media, s, TRUE);
		return;
	}
	if ( !can_unmount(e) ) {
		say(media, "取り外すディスクか FTP の接続を選んでください", TRUE);
		return;
	}
	if ( e->kind == E_FTP ) {
		conn_drop(e->conn);
		return;
	}
	w = files_of_disk(&e->uuid);
	if ( w != NULL && w->mounted ) {
		files_close_how(w, TRUE);	/* its window goes, and the volume with it */
		return;
	}
	key = ob_opn_obj(&e->uuid, OB_OP_R | ( e->ro ? 0 : OB_OP_WRITE ));
	er = ( key > 0 ) ? fs_detach_dev(key) : (ER)key;
	if ( key > 0 ) ob_cls_obj(key);
	if ( er < 0 ) {
		snprintf(s, sizeof(s), "%s を取り外せません（%d）%s", e->name, (INT)er,
			 ( er == EX_ACCES ) ? "：システムがマウントしたものです"
			 : ( er == EX_BUSY ) ? "：ほかのプログラムがファイルを開いています" : "");
		say(media, s, TRUE);
	} else {
		BOOL	held;

		mine_drop(mine_find(&e->uuid));
		snprintf(s, sizeof(s), "unmounted %s", e->name);
		xfc_log(s);
		/* the place is gone; the disk itself only when no one else holds it */
		held = disk_left((CONST char *)e->name, &e->uuid,
				 disk_removable(e), FALSE, s, sizeof(s));
		say(media, s, held);
	}
	media->sum = 0;
	media_scan(media);
}

/* ---------------------------------------------------------------- FTP */

static XWIN	*pend;			/* the window an FTP connection is being made for */
static XFCCONN	pconn;

/* Whether two connections are the same one: the same server, port and user */
static BOOL conn_same( CONST XFCCONN *a, CONST XFCCONN *b )
{
	return (BOOL)( strcmp(XS(a->host), XS(b->host)) == 0
		    && strcmp((CONST char *)a->port, (CONST char *)b->port) == 0
		    && strcmp(XS(a->user), XS(b->user)) == 0
		    && a->ssh == b->ssh );
}

/* The connection kept with the others, the same one replaced */
static void conn_keep( CONST XFCCONN *c )
{
	INT	i;

	for ( i = 0; i < nconn; i++ ) {
		if ( conn_same(&conn[i], c) ) break;
	}
	if ( i == nconn ) {
		/* a new one added: none kept before is dropped to make room */
		XFCCONN	*nc = (XFCCONN *)realloc(conn, sizeof(XFCCONN) * (size_t)( nconn + 1 ));

		if ( nc == NULL ) {
			xfc_log("connection not kept: no memory");
			say(media, "メモリが足りないため、接続を保存できません", TRUE);
			return;
		}
		conn = nc;
		memset(&conn[nconn], 0, sizeof(XFCCONN));
		nconn++;
	}
	{
		XFCCONN	k;

		if ( !xfc_conn_copy(&k, c) ) {
			xfc_log("connection not kept: no memory");
			say(media, "メモリが足りないため、接続を保存できません", TRUE);
			if ( i == nconn - 1 && conn[i].host == NULL ) nconn--;
			return;
		}
		xfc_conn_free(&conn[i]);
		conn[i] = k;
	}
	if ( !c->keep ) (void)xfc_conn_set(&conn[i].pass, NULL);
	if ( xfc_conf_save(conn, nconn) < E_OK ) xfc_log("settings not kept");
}

/*
 * A kept connection taken off: the windows it is open in closed, the
 * server let go, and the connection gone from the list and from the
 * person's settings
 */
static void conn_drop( INT i )
{
	XFCCONN	c;
	UB	lb[256 + 32];
	char	s[256 + 96];
	INT	k;

	if ( i < 0 || i >= nconn ) return;
	c = conn[i];			/* the fields are conn[i]'s, let go once the windows are closed */
	conn_label(&c, lb, sizeof(lb));
	for ( k = 1; k < nxw; k++ ) {
		if ( xw[k]->used && xw[k]->is_ftp && conn_same(&xw[k]->fc, &c) ) files_close(xw[k]);
	}
	xfc_conn_free(&c);
	memmove(&conn[i], &conn[i + 1], sizeof(XFCCONN) * (size_t)( nconn - i - 1 ));
	nconn--;
	memset(&conn[nconn], 0, sizeof(XFCCONN));	/* the password it held cleared */
	if ( xfc_conf_save(conn, nconn) < E_OK ) {
		xfc_log("settings not kept");
		snprintf(s, sizeof(s), "%s の接続を設定から消せません", lb);
		say(media, s, TRUE);
	} else {
		snprintf(s, sizeof(s), "dropped ftp %s", lb);
		xfc_log(s);
		snprintf(s, sizeof(s), "%s の接続を取り外しました", lb);
		say(media, s, FALSE);
	}
	media->sum = 0;
	media_scan(media);
}

#ifdef USE_SSH
/*
 * A server by SSH. Nothing secret goes to it until its key is one the
 * user has accepted: a key not seen before is shown, and the same key
 * met again on the next 接続 is taken as accepted; a key other than the
 * one kept for this connection ends it.
 */
static ER ssh_try( XFCCONN *c, UINT p, char *why, INT max )
{
	T_SSH	*s;
	UB	h[SSH_HASH_BYTES];
	char	hex[SSH_HASH_BYTES * 2 + 1];
	INT	i;
	ER	er;

	er = ssh_connect(&s, &ssh_net_so, XS(c->host), p, h);
	if ( er < E_OK ) {
		snprintf(why, max, "%s に接続できません（%d）", XS(c->host), (INT)er);
		xfc_log(why);
		return er;
	}
	for ( i = 0; i < SSH_HASH_BYTES; i++ ) snprintf(hex + i * 2, 3, "%02x", h[i]);
	if ( c->hostkey[0] != 0 ) {
		if ( strcmp((char *)c->hostkey, hex) != 0 ) {
			snprintf(why, max, "サーバの鍵が前と違います。接続しません。鍵 %s", hex);
			xfc_log("ssh: the server's key has changed");
			ssh_close(s);
			return E_OBJ;
		}
	} else if ( strcmp((char *)c->newkey, hex) != 0 ) {
		strcpy((char *)c->newkey, hex);
		snprintf(why, max, "初めてのサーバです。鍵 SHA-256 %s が正しければ、もう一度接続を押してください", hex);
		xfc_log(why);
		ssh_close(s);
		return E_OBJ;
	} else {
		strcpy((char *)c->hostkey, hex);
	}
	/* the person's key first, when there is one; then the password */
	{
		static char	pem[SSH_KEY_MAX + 1];
		INT		klen = ssh_key_load(pem, SSH_KEY_MAX);

		er = ( klen > 0 ) ? ssh_login_key(s, XS(c->user), pem, klen) : E_OACV;
		memset(pem, 0, sizeof(pem));
	}
	if ( er < E_OK ) er = ssh_login(s, XS(c->user), XS(c->pass));
	if ( er < E_OK ) {
		snprintf(why, max, "%s の名前かパスワードが違います", XS(c->host));
		xfc_log(why);
		ssh_close(s);
		return er;
	}
	er = sftp_start(s);
	if ( er < E_OK ) {
		snprintf(why, max, "%s は SFTP を受け付けません（%d）", XS(c->host), (INT)er);
		xfc_log(why);
		ssh_close(s);
		return er;
	}
	memset(pend->ftp, 0, sizeof(T_FTP));
	pend->ftp->ctl = -1;
	pend->ftp->ssh = s;
	pend->ftp->enc = TXC_UTF8;
	xfc_net_init(&pend->xnet, &pend->fnet, 20000, 0);
	return E_OK;
}
#endif

/* One 接続 of the panel: the server reached and logged in to, or why not */
static ER ftp_try( XFCCONN *c, char *why, INT max )
{
	UINT	p;
	ER	er;

#ifndef USE_SSH
	if ( c->ssh ) {
		xfc_log("ssh not supported");
		snprintf(why, max, "SSH（SFTP）での接続はこのビルドでは使えません。FTP なら SSH を外してください");
		return E_NOSPT;
	}
#endif
	p = (UINT)atoi((char *)c->port);
	if ( p == 0 || p > 65535 ) p = c->ssh ? 22 : FTP_PORT;
	er = xfc_net_up();
	if ( er < E_OK ) {
		snprintf(why, max, "網に繋がりません（%d）", (INT)er);
		xfc_log(why);
		return er;
	}
#ifdef USE_SSH
	if ( c->ssh ) {
		return ssh_try(c, p, why, max);
	}
#endif
	memset(pend->ftp, 0, sizeof(T_FTP));
	pend->ftp->ctl = -1;
	xfc_net_init(&pend->xnet, &pend->fnet, 20000, (UINT)atoi((char *)c->lport));
	er = ftp_open(pend->ftp, &pend->fnet, XS(c->host), p, XS(c->user)[0] != 0 ? c->user : NULL,
		      XS(c->user)[0] != 0 ? (CONST UB *)XS(c->pass) : NULL, c->enc);
	if ( er < E_OK ) {
		snprintf(why, max, "%s に接続できません：%s（%d %s）", XS(c->host), err_text(er), pend->ftp->code,
			 pend->ftp->text);
		xfc_log(why);
		return er;
	}
	return E_OK;
}

/* A connection asked for (c filled in from one kept, or NULL for a new one) and opened in a window */
static void open_ftp( CONST XFCCONN *from )
{
	XWIN	*w;
	char	s[300];
	UB	lb[256 + 32];

	xfc_conn_free(&pconn);
	memset(&pconn, 0, sizeof(pconn));
	if ( from != NULL ) {
		if ( !xfc_conn_copy(&pconn, from) ) {
			say(media, "メモリが足りないため、接続できません", TRUE);
			return;
		}
	} else {
		strcpy((char *)pconn.port, "21");
		pconn.enc = TXC_UTF8;
	}
	pend = (XWIN *)malloc(sizeof(XWIN));
	if ( pend == NULL ) return;
	memset(pend, 0, sizeof(*pend));
	pend->ftp = (T_FTP *)malloc(sizeof(T_FTP));
	pend->ftx = (T_XFUFTP *)malloc(sizeof(T_XFUFTP));
	if ( pend->ftp == NULL || pend->ftx == NULL || !xfc_ask_ftp(media, &pconn, ftp_try) ) {
		xfc_net_free(&pend->xnet);
		free(pend->ftp);
		free(pend->ftx);
		free(pend);
		pend = NULL;
		return;
	}
	if ( pconn.mode == XFC_DM_PASV ) pend->ftp->pasv = TRUE;
	if ( pconn.mode == XFC_DM_ACTIVE ) pend->ftp->active = TRUE;
	(void)dt_gettime(&pend->ftp->now);
	conn_keep(&pconn);
	snprintf(s, sizeof(s), "connected %s %s %s", XS(pconn.host), ( pend->ftp->enc == TXC_UTF8 ) ? "utf-8"
		 : txc_name(pend->ftp->enc), pconn.ssh ? "sftp" : pend->ftp->active ? "active" : pend->ftp->pasv ? "pasv" : "epsv");
	xfc_log(s);

	conn_label(&pconn, lb, sizeof(lb));
	w = files_new((CONST char *)lb);
	if ( w == NULL ) {
		xfc_bye(pend->ftp);
	} else {
		w->ftp = pend->ftp;
		w->ftx = pend->ftx;
		w->fnet = pend->fnet;
		xfc_net_init(&w->xnet, &w->fnet, 20000, (UINT)atoi((char *)pconn.lport));
		xfc_net_take(&w->xnet, &pend->xnet);
		w->ftp->net = &w->fnet;
		w->is_ftp = TRUE;
		if ( !xfc_conn_copy(&w->fc, &pconn) ) {
			memset(&w->fc, 0, sizeof(w->fc));	/* no memory: the window knows no connection to close with */
		}
		(void)xfc_conn_set(&w->fc.pass, NULL);
		snprintf((char *)w->dev, sizeof(w->dev), "%s", lb);
		snprintf(w->label, sizeof(w->label), "%s://%s", pconn.ssh ? "sftp" : "ftp", XS(pconn.host));
		strcpy(w->source, "ftp");
		(void)xfu_ftp_tree(w->ftx, w->ftp, (CONST UB *)"", &w->tree);
		pend->ftp = NULL;
		pend->ftx = NULL;
		snprintf(s, sizeof(s), "window %s", w->label);
		xfc_log(s);
		go_to(w, (CONST UB *)"");
		snprintf(s, sizeof(s), "%s に接続しました（%s）", XS(pconn.host), pconn.ssh ? (CONST UB *)"SFTP" : w->ftp->syst);
		say(w, s, FALSE);
	}
	xfc_net_free(&pend->xnet);
	free(pend->ftp);
	free(pend->ftx);
	free(pend);
	pend = NULL;
	media->sum = 0;
	media_scan(media);
}

/* ---------------------------------------------------------------- the jobs */

/* What came while a job ran or a panel was up: drawn, and Esc or a close stops the job */
EXPORT void xfc_meanwhile( CONST T_OBNTM *m )
{
	XWIN	*w = win_of(&m->uuid);

	if ( w == NULL ) {
		if ( m->id == 1 && media != NULL ) media_scan(media);	/* a disk: listed again later */
		return;
	}
	switch ( m->event ) {
	case OB_E_REDRAW:
		w->dirty = TRUE;
		break;
	case OB_E_KEY:
		if ( busy && ( m->code == K_ESC || ( ( m->mods & M_CTRL ) != 0 && wm_key_char(m->code, 0) == '.' ) ) ) {
			cancel = TRUE;
		}
		break;
	case OB_E_CLOSE:
	case OB_E_DELETE:
		cancel = TRUE;
		if ( w == media ) closing = TRUE;
		break;
	case OB_E_DROP: {
		T_OBDROP	*d = ob_drop_read(w->kw);
		T_OBDRANS	a;
		SZ		asz = 0;

		if ( d != NULL ) {
			memset(&a, 0, sizeof(a));
			a.seq = d->seq;
			a.answer = OB_DR_REFUSE;
			strcpy((char *)a.msg, "ファイル変換は作業中です");
			(void)ob_wri_rec(w->kw, OB_WR_DROP, 0, &a, sizeof(a), &asz);
			xfc_log("drop refused");
		}
		free(d);
		break;
	}
	default:
		break;
	}
	paint_all();
}

static void job_events( void )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( port > 0 && ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) >= E_OK && asz == (SZ)sizeof(m) ) {
		xfc_meanwhile(&m);
	}
}

/*
 * How far a job is, on the line at the foot and the message line: at
 * most once in PROG_MS, as drawing it takes longer than a small file
 * does; what is said when a job starts and ends is not held back.
 */
#define PROG_MS		100

static UD	prog_at;		/* when it was last shown */

static BOOL prog_due( void )
{
	UD	now = 0;

	if ( ts_get_mono(&now) < E_OK ) return TRUE;
	if ( prog_at != 0 && now - prog_at < (UD)PROG_MS * 1000000ULL ) return FALSE;
	prog_at = now;
	return TRUE;
}

static void prog_show( void )
{
	if ( jobw == NULL ) return;
	jobw->status_err = FALSE;
	(void)wm_msg_put(jobw->status);
	xfc_paint_status(jobw);
}

/* Bytes in MB with one decimal, a small file in KB */
static void prog_size( D v, char *out, INT max )
{
	if ( v < 1024 * 1024 ) snprintf(out, max, "%d KB", (INT)( ( v + 1023 ) / 1024 ));
	else snprintf(out, max, "%d.%d MB", (INT)( v / ( 1024 * 1024 ) ),
		      (INT)( ( v % ( 1024 * 1024 ) ) * 10 / ( 1024 * 1024 ) ));
}

static ER note( void *arg, CONST UB *name, ER er )
{
	char	s[400];

	(void)arg;
	if ( er >= E_OK ) done_n++;
	if ( er < E_OK && er != E_ABORT ) {
		snprintf(s, sizeof(s), "skip %s %d", name, (INT)er);
		xfc_log(s);
	}
	if ( jobw != NULL && prog_due() ) {
		snprintf(jobw->status, sizeof(jobw->status), "%s %d 件：%s（Esc で中止）", job_what, done_n, name);
		prog_show();
	}
	job_events();
	return cancel ? E_ABORT : E_OK;
}

/*
 * While the bytes of one file go: the share done first, so that a long
 * name cut at the window's edge does not hide it. The console is told
 * at each quarter of a file.
 */
static ER tick( void *arg, CONST UB *name, BOOL check, D done, D total )
{
	static INT	quarter = -1;
	INT		pct = ( total > 0 ) ? (INT)( ( done < total ) ? done * 100 / total : 100 ) : -1;
	char		a[24], b[24], s[400];

	(void)arg;
	if ( pct >= 0 && pct / 25 != quarter ) {
		quarter = pct / 25;
		snprintf(s, sizeof(s), "progress %s %d%% of %lld %s", check ? "check" : "copy", pct, (long long)total, name);
		xfc_log(s);
	}
	if ( !prog_due() ) return cancel ? E_ABORT : E_OK;
	if ( jobw != NULL ) {
		prog_size(done, a, sizeof(a));
		if ( pct >= 0 ) {
			prog_size(total, b, sizeof(b));
			snprintf(jobw->status, sizeof(jobw->status), "%s %d 件目 %d%%（%s／%s）：%s（Esc で中止）",
				 check ? "内容を調べています" : job_what, done_n + 1, pct, a, b, name);
		} else {
			snprintf(jobw->status, sizeof(jobw->status), "%s %d 件目（%s）：%s（Esc で中止）",
				 check ? "内容を調べています" : job_what, done_n + 1, a, name);
		}
		prog_show();
	}
	job_events();
	return cancel ? E_ABORT : E_OK;
}

static void job_begin( XWIN *w, CONST char *what )
{
	busy = TRUE;
	cancel = FALSE;
	done_n = 0;
	prog_at = 0;
	jobw = w;
	snprintf(job_what, sizeof(job_what), "%s", what);
	say(w, what, FALSE);
	xfc_paint(w);
}

static void job_end( void )
{
	busy = FALSE;
	jobw = NULL;
}

/* What is asked of the desktop, and its answer waited for, at most wait_ms */
static ER ask_desktop( T_DTREQ *rq, T_DTANS *an, INT wait_ms )
{
	static DTASK	q;		/* the answer read whole, however long (dtask.h) */

	return dq_ask(&q, rq, an, NULL, wait_ms);
}

/* The desktop asked to open an object as a double click would */
static ER open_obj( CONST TS_UUID *u )
{
	T_DTREQ	rq;
	T_DTANS	an;

	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.target = *u;
	rq.recno = -1;
	return ask_desktop(&rq, &an, 3000);
}

/* The work of taking in a BTRON disk's 実身 goes on: what came meanwhile is seen to */
static void bt_tick( INT done, INT total )
{
	if ( jobw != NULL && prog_due() ) {
		snprintf(jobw->status, sizeof(jobw->status), "%s %d%%（%d／%d 件）", job_what,
			 ( total > 0 ) ? (INT)( (D)done * 100 / total ) : 0, done, total);
		prog_show();
	}
	job_events();
}

/* The object an entry names, taken in; E_OK and its UUID */
static ER import_one( XWIN *w, XFCENT *x, CONST XFCIMP *how, CONST TS_UUID *box, CONST TS_UUID *near,
		      TS_UUID *u, T_XFUSTAT *st )
{
	T_XFUOPT	opt;
	UB		path[XFU_PATH_MAX];

	if ( w->bt != NULL && ( x->iso || ( ( x->kind == E_UP || x->kind == E_VOL ) && in_iso(w->dir) ) ) ) {
		/* a file or a directory of the ISO 9660 side: as one of a mounted disk */
		if ( x->kind == E_UP || x->kind == E_VOL || ( x->kind == E_DIR && !in_iso(w->dir) ) ) {
			snprintf((char *)path, sizeof(path), "%s", in_iso(w->dir) ? iso_path(w->dir) : (CONST UB *)"");
		} else if ( path_join(path, sizeof(path), iso_path(w->dir), x->name) < E_OK ) {
			return E_LIMIT;
		}
		memset(&opt, 0, sizeof(opt));
		opt.source = "cdrom";
		opt.note = note;
		opt.tick = tick;
		opt.stat = st;
		if ( how != NULL ) {
			opt.as = how->as;
			opt.enc = how->enc;
			opt.shrink = how->shrink;
		}
		opt.near = near;
		return xfu_import(&w->tree, path, &opt, box, u);
	}
	if ( w->bt != NULL ) {
		TS_UUID	into;
		char	err[160], s[300];
		INT	fid = ( x->kind == E_UP || x->kind == E_VOL ) ? xfc_bt_fid(w->dir) : x->fid;
		ER	er;

		if ( near != NULL ) into = *near;
		else if ( box != NULL ) into = *box;
		else if ( !xfc_cabinet(&into) ) return E_SYS;				/* the person's cabinet */
		er = xfc_bt_import(w, fid, &into, u, &st->objects, bt_tick, err, sizeof(err));
		snprintf(s, sizeof(s), "btron import %s %d objects %d %s", x->name, (INT)er, st->objects, err);
		xfc_log(s);
		if ( note(NULL, x->name, er) < E_OK && er >= E_OK ) er = E_ABORT;
		return er;
	}
	if ( x->kind == E_UP || x->kind == E_VOL ) {
		snprintf((char *)path, sizeof(path), "%s", w->dir);	/* the directory itself */
	} else if ( path_join(path, sizeof(path), w->dir, x->name) < E_OK ) {
		return E_LIMIT;
	}
	memset(&opt, 0, sizeof(opt));
	opt.source = w->source;
	opt.note = note;
	opt.tick = tick;
	opt.stat = st;
	if ( how != NULL ) {
		opt.as = how->as;
		opt.enc = how->enc;
		opt.shrink = how->shrink;
	}
	opt.near = near;
	return xfu_import(&w->tree, path, &opt, box, u);
}

/* Whether a file of the ISO 9660 side is among what is chosen (or is under the cursor) */
static BOOL iso_chosen( XWIN *w )
{
	INT	i;

	if ( w->bt == NULL ) return FALSE;
	if ( in_iso(w->dir) ) return TRUE;
	for ( i = 0; i < w->nent; i++ ) {
		if ( ( marked(w) > 0 ) ? w->ent[i].marked && w->ent[i].iso : ( i == w->cur && w->ent[i].iso ) ) return TRUE;
	}
	return FALSE;
}

/* The name of the first entry chosen, or of the cursor's */
static CONST UB *first_chosen( XWIN *w )
{
	INT	i;

	for ( i = 0; i < w->nent; i++ ) {
		if ( w->ent[i].marked ) return w->ent[i].name;
	}
	return ( w->cur >= 0 && w->cur < w->nent ) ? w->ent[w->cur].name : (CONST UB *)"";
}

/*
 * What is chosen (or the entry under the cursor) made 実身 in a new box,
 * a figure of links in ファイル変換の箱, or in the figure the accessory
 * was started on when asked to; the desktop then opens the box.
 */
static void do_import( XWIN *w )
{
	T_XFUSTAT	st;
	XFCIMP		how;
	TS_UUID		boxu, u, home, *tops;
	UB		*bname;
	char		s[400], a[40], b[40];
	INT		i, k, n, made = 0, fails = 0, objs = 0, skipped = 0, geta = 0;
	BOOL		newbox;
	ER		er = E_OK, e;

	if ( w->kind != W_FILES ) {
		say(w, "実身にするファイルのあるウインドウで選んでください", TRUE);
		return;
	}
	n = marked(w);
	if ( n == 0 && w->cur >= 0 && w->cur < w->nent ) n = 1;
	if ( n == 0 ) return;
	memset(&how, 0, sizeof(how));
	if ( ( w->bt == NULL || iso_chosen(w) ) && !xfc_ask_import(w, n, first_chosen(w), &how) ) return;
	tops = (TS_UUID *)malloc(sizeof(TS_UUID) * ( w->nent + 1 ));
	if ( tops == NULL ) {
		say(w, "メモリが足りません", TRUE);
		return;
	}
	newbox = !( o_argbox && hasarg && argfig );
	job_begin(w, "実身にしています");
	for ( i = 0; i < w->nent && !cancel; i++ ) {
		XFCENT	*x = &w->ent[i];

		if ( marked(w) > 0 ? !x->marked : ( i != w->cur ) ) continue;
		memset(&st, 0, sizeof(st));
		e = import_one(w, x, &how, newbox ? NULL : &argobj, NULL, &u, &st);
		if ( e >= E_OK ) {
			tops[made++] = u;
			objs += st.objects;
		} else {
			fails++;
			er = e;
			snprintf(s, sizeof(s), "%s を実身にできません：%s（%d）", x->name, err_text(e), (INT)e);
			say(w, s, TRUE);
		}
		skipped += st.skipped;
		geta += st.geta;
	}
	job_end();
	boxu = argobj;
	if ( made > 0 && newbox ) {
		/* a box of its own, put in the person's cabinet as a new object of theirs is, and opened */
		size_t	bl = strlen(shown_of(w)) + 16;

		bname = (UB *)malloc(bl);
		if ( bname != NULL ) snprintf((char *)bname, bl, "取込 %s", shown_of(w));
		e = ( bname == NULL ) ? E_NOMEM
		  : xfc_cabinet(&home) ? xfu_make_box(bname, &home, &boxu) : E_SYS;
		free(bname);
		if ( e >= E_OK ) e = xfu_box_link(&home, &boxu);
		for ( k = 0; e >= E_OK && k < made; k++ ) e = xfu_box_link(&boxu, &tops[k]);
		if ( e < E_OK ) {
			snprintf(s, sizeof(s), "取り込んだものを箱に入れられません：%s", err_text(e));
			say(w, s, TRUE);
			er = e;
		}
	}
	if ( made > 0 ) {
		haslast = TRUE;
		lastbox = boxu;
		lasttop = tops[0];
		free(lastname);
		lastname = (char *)ui_obj_name(&tops[0]);
	}
	xfc_uuid_str(&boxu, a);
	if ( made > 0 ) xfc_uuid_str(&tops[0], b);
	else b[0] = 0;
	snprintf(s, sizeof(s), "imported %d of %d objects %d box %s first %s", made, made + fails, objs, a, b);
	xfc_log(s);
	if ( cancel ) {
		snprintf(s, sizeof(s), "中止しました（%d 件は実身にしました）", made);
		say(w, s, TRUE);
	} else if ( made > 0 ) {
		snprintf(s, sizeof(s), "%d 件を実身にしました（実身 %d、飛ばした %d、〓 %d）%s", made, objs,
			 skipped, geta, ( fails > 0 ) ? " 失敗もあります" : "");
		say(w, s, fails > 0 || er < E_OK);
	}
	if ( made > 0 && open_obj(&boxu) < E_OK ) xfc_log("the desktop did not open the box");
	free(tops);
}

/* ---------------------------------------------------------------- carried out of a file list */

/* How a link to an object made from entry e looks where it is put */
static void look_of( CONST XFCENT *e, T_DTLOOK *look )
{
	INT	w = dp_text_width(e->name, 18) + 40;

	memset(look, 0, sizeof(*look));
	look->w = ( w < 120 ) ? 120 : ( w > 400 ) ? 400 : w;
	look->h = VOBJ_CLOSED_H(0, 1, 1);	/* closed, at the letters it is given (none: 14) */
	look->frcol = look->chcol = look->tbcol = look->bgcol = 0xFFFFFFFFU;
}

/*
 * The 仮身 chosen carried out, held where the press was: the desktop
 * follows the pointer with their outline and says where they were let
 * go. Over a window that takes links -- a 仮身一覧 and the first window
 * of BTRON are programs' windows, each asked first whether it takes
 * them there (DT_F_TO_PROG with DT_F_ASK) -- a panel asks how the files
 * are made 実身; only then are they made, on the volume of the object
 * that window shows, and a link to each is put where it was let go, as
 * they lay in the list. What was made and could not be put is deleted,
 * as nothing would link to it.
 */
static void carry_out( XWIN *w, INT px, INT py )
{
	T_DTREQ		rq;
	T_DTANS		an;
	T_DPRECT	bb, r;
	T_XFUSTAT	st;
	XFCIMP		how;
	TS_UUID		*tops;
	INT		*rx, *ry, *who;
	INT		i, n = 0, made = 0, fails = 0, objs = 0, placed = 0, below = 0;
	char		s[400], a[40], b[40];
	UINT		seq;
	ER		er;

	/* the outline: the box round the chosen 仮身 that are shown */
	bb.left = bb.top = 1 << 30;
	bb.right = bb.bottom = -1;
	for ( i = 0; i < w->nent; i++ ) {
		if ( !w->ent[i].marked || ( w->ent[i].kind != E_DIR && w->ent[i].kind != E_FILE ) ) continue;
		n++;
		if ( !xfc_vobj_rect(w, i, &r) ) continue;
		if ( r.left < bb.left ) bb.left = r.left;
		if ( r.top < bb.top ) bb.top = r.top;
		if ( r.right > bb.right ) bb.right = r.right;
		if ( r.bottom > bb.bottom ) bb.bottom = r.bottom;
	}
	if ( n == 0 || bb.right < 0 ) return;
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_CARRY;
	rq.flags = DT_F_TO_PROG | DT_F_ASK;
	rq.look.w = bb.right - bb.left;
	rq.look.h = bb.bottom - bb.top;
	rq.look.frcol = rq.look.chcol = rq.look.tbcol = rq.look.bgcol = 0xFFFFFFFFU;
	rq.grab_x = px - bb.left;
	rq.grab_y = py - bb.top;
	memset(&an, 0, sizeof(an));
	er = ask_desktop(&rq, &an, 30 * 60 * 1000);
	seq = rq.seq;
	if ( er == E_OBJ ) {
		/* a click: what was pressed alone is chosen */
		i = xfc_hit(w, px, py);
		if ( i >= 0 && marked(w) > 1 ) {
			choose_one(w, i);
			tell_chosen(w);
		}
		return;
	}
	if ( er < E_OK ) {
		snprintf(s, sizeof(s), "carry %d", (INT)er);
		xfc_log(s);
		return;
	}
	xfc_uuid_str(&an.into, a);
	snprintf(s, sizeof(s), "carried %d into %s", n, a);
	xfc_log(s);
	memset(&how, 0, sizeof(how));
	if ( ( w->bt == NULL || iso_chosen(w) ) && !xfc_ask_import(w, n, first_chosen(w), &how) ) return;

	tops = (TS_UUID *)malloc(sizeof(TS_UUID) * n);
	rx = (INT *)malloc(sizeof(INT) * n * 3);
	if ( tops == NULL || rx == NULL ) {
		free(tops);
		free(rx);
		say(w, "メモリが足りません", TRUE);
		return;
	}
	ry = rx + n;
	who = ry + n;
	job_begin(w, "実身にしています");
	for ( i = 0; i < w->nent && !cancel; i++ ) {
		XFCENT	*x = &w->ent[i];
		ER	e;

		if ( !x->marked || ( x->kind != E_DIR && x->kind != E_FILE ) ) continue;
		memset(&st, 0, sizeof(st));
		e = import_one(w, x, &how, NULL, &an.into, &tops[made], &st);
		if ( e < E_OK ) {
			fails++;
			snprintf(s, sizeof(s), "%s を実身にできません：%s（%d）", x->name, err_text(e), (INT)e);
			say(w, s, TRUE);
			continue;
		}
		objs += st.objects;
		if ( xfc_vobj_rect(w, i, &r) ) {
			rx[made] = r.left - bb.left;
			ry[made] = r.top - bb.top;
		} else {
			rx[made] = 0;
			ry[made] = bb.bottom - bb.top + 6 + ( below++ ) * XFC_ROW_H;
		}
		who[made] = i;
		made++;
	}
	job_end();

	/* the links put where they were let go, each where it lay in the outline */
	for ( i = 0; i < made; i++ ) {
		T_DTREQ	pq;
		T_DTANS	pa;

		memset(&pq, 0, sizeof(pq));
		pq.req = ( i + 1 < made ) ? DT_RQ_PLACE_MORE : DT_RQ_PLACE;
		pq.target = tops[i];
		pq.recno = -1;
		look_of(&w->ent[who[i]], &pq.look);
		pq.grab_x = rx[i];
		pq.grab_y = ry[i];
		pq.carry = seq;
		memset(&pa, 0, sizeof(pa));
		if ( ask_desktop(&pq, &pa, 5000) >= E_OK ) {
			placed++;
		} else {
			(void)ob_del_obj(&tops[i]);	/* nothing would link to it */
		}
	}
	if ( made > 0 ) {
		haslast = TRUE;
		lastbox = an.into;
		lasttop = tops[0];
		free(lastname);
		lastname = (char *)ui_obj_name(&tops[0]);
		xfc_uuid_str(&tops[0], b);
	} else {
		b[0] = 0;
	}
	snprintf(s, sizeof(s), "imported %d of %d objects %d into %s first %s", made, made + fails, objs, a, b);
	xfc_log(s);
	snprintf(s, sizeof(s), "placed %d links", placed);
	xfc_log(s);
	if ( cancel ) {
		snprintf(s, sizeof(s), "中止しました（%d 件は実身にしました）", made);
		say(w, s, TRUE);
	} else if ( placed > 0 ) {
		snprintf(s, sizeof(s), "%d 件を実身にして置きました（実身 %d）%s", placed, objs,
			 ( fails > 0 || placed < made ) ? " 失敗もあります" : "");
		say(w, s, fails > 0 || placed < made);
	}
	free(tops);
	free(rx);
}

/* ---------------------------------------------------------------- written out */

/* Objects written into directory dir of a file list; the names written, for choosing them after */
static INT export_to( XWIN *w, CONST TS_UUID *src, INT n, CONST UB *dir, CONST XFCEXP *how, UB *names, INT max )
{
	T_XFUOPT	opt;
	T_XFUSTAT	st;
	UB		name[XFU_NAME_MAX];
	char		s[400];
	INT		i, done = 0, at = 0;
	ER		er;

	job_begin(w, "ファイルにしています");
	for ( i = 0; i < n && !cancel; i++ ) {
		memset(&opt, 0, sizeof(opt));
		opt.flags = how->flags;
		opt.outenc = how->outenc;
		opt.name = ( n == 1 && how->name[0] != 0 ) ? how->name : NULL;
		opt.note = note;
		opt.tick = tick;
		memset(&st, 0, sizeof(st));
		opt.stat = &st;
		er = xfu_export(&src[i], &w->tree, dir, &opt, name, sizeof(name));
		if ( er < E_OK ) {
			snprintf(s, sizeof(s), "exported none %d", (INT)er);
			xfc_log(s);
			snprintf(s, sizeof(s), "書き出せません：%s", err_text(er));
			say(w, s, TRUE);
			continue;
		}
		snprintf(s, sizeof(s), "exported %s files %d objects %d skipped %d", name, st.files, st.objects, st.skipped);
		xfc_log(s);
		snprintf(s, sizeof(s), "%s を書き出しました（ファイル %d、飛ばした %d、〓 %d）", name, st.files,
			 st.skipped, st.geta);
		say(w, s, FALSE);
		done++;
		if ( names != NULL && at + (INT)strlen((char *)name) + 2 < max ) {
			strcpy((char *)names + at, (char *)name);
			at += (INT)strlen((char *)name) + 1;
			names[at] = 0;
		}
	}
	job_end();
	return done;
}

/* What the file list writes when asked from the keyboard: the object started on, or what was taken in last */
static void do_export( XWIN *w )
{
	XFCEXP	how;
	TS_UUID	*src;
	UB	names[1024];
	char	s[80];

	if ( w->kind != W_FILES ) {
		say(w, "書き出す先のウインドウで選んでください", TRUE);
		return;
	}
	if ( w->bt != NULL ) {
		say(w, "BTRON のディスクには書き出せません", TRUE);
		return;
	}
	if ( hasarg ) src = &argobj;
	else if ( haslast ) src = &lasttop;
	else {
		say(w, "書き出す実身がありません（仮身をこのウインドウに置くと、その実身をファイルにします）", TRUE);
		return;
	}
	if ( !xfc_ask_export(w, 1, (CONST UB *)( hasarg ? ( argname != NULL ? argname : "" ) : ( lastname != NULL ? lastname : "" ) ),
			     w->dir, &how, o_tadjs, o_layout,
			     o_sjis) ) {
		return;
	}
	names[0] = names[1] = 0;
	snprintf(s, sizeof(s), "export into %s", w->dir);
	xfc_log(s);
	(void)export_to(w, src, 1, w->dir, &how, names, sizeof(names));
	(void)files_scan(w, names);
	tell_chosen(w);
}

/* The drop answered: taken or not, and what the one who dropped it is told */
static void drop_answer( XWIN *w, CONST T_OBDROP *d, UINT answer, CONST char *msg )
{
	T_OBDRANS	a;
	SZ		asz = 0;

	memset(&a, 0, sizeof(a));
	a.seq = d->seq;
	a.answer = answer;
	strncpy((char *)a.msg, msg, sizeof(a.msg) - 1);
	(void)ob_wri_rec(w->kw, OB_WR_DROP, 0, &a, sizeof(a), &asz);
	xfc_log(( answer == OB_DR_ACCEPT ) ? "drop taken" : "drop refused");
}

/* The object started on or dropped: its name, and whether it is a figure */
static void arg_look( void )
{
	T_OBREF	r;
	UB	head[512];
	SZ	asz = 0;
	ID	key;

	if ( ob_ref_obj(&argobj, &r) < E_OK ) {
		hasarg = FALSE;
		return;
	}
	free(argname);
	argname = (char *)ui_obj_name(&argobj);
	key = ob_opn_obj(&argobj, OB_OP_R);
	if ( key > 0 ) {
		if ( ob_rea_rec(key, 0, 0, head, sizeof(head) - 1, &asz) >= E_OK ) {
			head[asz] = 0;
			argfig = (BOOL)( strstr((char *)head, "<figure") != NULL );
		}
		ob_cls_obj(key);
	}
}

/*
 * 仮身 dropped on a window. On a file list each object is written into
 * the directory it shows, or into the directory whose 仮身 it was let
 * go on, after the panel has asked how; the list then shows the files
 * written, chosen. The main window takes none.
 */
static void dropped( XWIN *w )
{
	T_OBDROP	*d;
	XFCEXP		how;
	TS_UUID		*src;
	UB		dir[XFU_PATH_MAX], *names;
	char		s[400], id[40];
	INT		i, row;

	d = ob_drop_read(w->kw);
	if ( d == NULL ) return;
	if ( d->n <= 0 ) {
		free(d);
		return;
	}
	xfc_uuid_str(&d->v[0].target, id);
	snprintf(s, sizeof(s), "drop %d at %d,%d first %s ops %x", d->n, d->x, d->y, id, d->v[0].ops);
	xfc_log(s);
	if ( busy ) {
		drop_answer(w, d, OB_DR_REFUSE, "ファイル変換は作業中です");
		free(d);
		return;
	}
	if ( w->kind != W_FILES ) {
		drop_answer(w, d, OB_DR_REFUSE, "ディスクを開き、ファイル一覧のウインドウに置いてください");
		free(d);
		return;
	}
	if ( w->bt != NULL ) {
		drop_answer(w, d, OB_DR_REFUSE, "BTRON のディスクには書き出せません");
		free(d);
		return;
	}
	strncpy((char *)dir, (char *)w->dir, sizeof(dir) - 1);
	dir[sizeof(dir) - 1] = 0;
	row = xfc_hit(w, d->x, d->y);
	if ( row >= 0 && w->ent[row].kind == E_DIR && path_join(dir, sizeof(dir), w->dir, w->ent[row].name) < E_OK ) {
		strncpy((char *)dir, (char *)w->dir, sizeof(dir) - 1);
	}
	snprintf(s, sizeof(s), "%d 個の実身を %s/%s に書き出します", d->n, shown_of(w), dir);
	drop_answer(w, d, OB_DR_ACCEPT, s);
	/* every object let go */
	src = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)d->n);
	if ( src == NULL ) {
		drop_answer(w, d, OB_DR_REFUSE, "作業の場所がありません");
		free(d);
		return;
	}
	for ( i = 0; i < d->n; i++ ) src[i] = d->v[i].target;
	if ( d->n == 1 ) {
		argobj = src[0];
		hasarg = TRUE;
		argfig = FALSE;
		arg_look();
	}
	snprintf(s, sizeof(s), "drop into %s", dir);
	xfc_log(s);
	if ( xfc_ask_export(w, d->n, ob_drop_name(d, 0, NULL), dir, &how, o_tadjs, o_layout, o_sjis) ) {
		names = (UB *)malloc(2048);
		if ( names != NULL ) names[0] = names[1] = 0;
		(void)export_to(w, src, d->n, dir, &how, names, 2048);
		(void)files_scan(w, ( strcmp((char *)dir, (char *)w->dir) == 0 ) ? names : NULL);
		tell_chosen(w);
		free(names);
	}
	free(src);
	free(d);
}

/* ---------------------------------------------------------------- commands */

static void toggle( XWIN *w, BOOL *o, CONST char *what )
{
	char	s[128];

	*o = (BOOL)!*o;
	snprintf(s, sizeof(s), "%s：%s", what, *o ? "する" : "しない");
	say(w, s, FALSE);
}

static void close_win( XWIN *w )
{
	if ( w == media ) closing = TRUE;
	else files_close(w);
}

/*
 * What 〈取り外し〉 can do in a file list: let its disk go -- a disk this
 * window opened from its device object, or a disk of the BTRON file
 * system, whose device the window reads by itself. An FTP server is let
 * go by closing its window, and a disk the system mounted for itself is
 * not the person's to take off.
 */
static BOOL can_unmount_win( CONST XWIN *w )
{
	return (BOOL)( w->kind == W_FILES && !w->is_ftp && ( w->mounted || w->bt != NULL ) );
}

/* 〈取り外し〉 in a file list: the window closed and its disk let go, with what this program mounted it at */
static void unmount_win( XWIN *w )
{
	if ( !can_unmount_win(w) ) {
		say(w, w->is_ftp ? "FTP の接続は、ウインドウを閉じると切れます"
			 : "このディスクはシステムがマウントしたものなので、取り外せません", TRUE);
		return;
	}
	files_close_how(w, TRUE);
}

/* What an entry does when it is opened */
static void open_entry( XWIN *w, INT i )
{
	XFCENT	*e;
	UB	d[XFU_PATH_MAX];

	if ( i < 0 || i >= w->nent ) return;
	e = &w->ent[i];
	switch ( e->kind ) {
	case E_DISK:
		open_disk(e);
		break;
	case E_FTP:
		open_ftp(&conn[e->conn]);
		break;
	case E_NEWFTP:
		open_ftp(NULL);
		break;
	case E_VOL:
		go_to(w, (CONST UB *)"");
		break;
	case E_UP:
		go_up(w);
		break;
	case E_DIR:
		if ( w->bt != NULL && e->iso ) {
			if ( !in_iso(w->dir) ) snprintf((char *)d, sizeof(d), "%s", ISO_DIR);
			else if ( path_join(d, sizeof(d), w->dir, e->name) < E_OK ) {
				say(w, "ディレクトリが深すぎます", TRUE);
				break;
			}
			go_to(w, d);
			break;
		}
		if ( w->bt != NULL ) {
			char	id[16];

			snprintf(id, sizeof(id), "%d", e->fid);
			if ( path_join(d, sizeof(d), w->dir, (CONST UB *)id) < E_OK ) {
				say(w, "仮身の入れ子が深すぎます", TRUE);
				break;
			}
			go_to(w, d);
			break;
		}
		if ( path_join(d, sizeof(d), w->dir, e->name) < E_OK ) {
			say(w, "ディレクトリが深すぎます", TRUE);
			break;
		}
		go_to(w, d);
		break;
	default:
		say(w, ( w->bt != NULL && !e->iso ) ? "仮身を TessronOS のウインドウへ運ぶと、結ばれた実身ごと取り込みます"
			 : "ファイルは、仮身を TessronOS のウインドウへ運ぶと実身になります", FALSE);
		break;
	}
}

static void command( XWIN *w, CONST char *code, INT index )
{
	if ( busy ) return;
	if ( strcmp(code, "close") == 0 ) close_win(w);
	else if ( strcmp(code, "open") == 0 ) open_entry(w, w->cur);
	else if ( strcmp(code, "import") == 0 ) do_import(w);
	else if ( strcmp(code, "export") == 0 ) do_export(w);
	else if ( strcmp(code, "mount") == 0 ) {
		if ( w != media ) say(w, "マウントは、ファイル変換のウインドウでディスクを選んで行います", TRUE);
		else mount_cur();
	} else if ( strcmp(code, "unmount") == 0 ) {
		if ( w == media ) unmount_cur();
		else unmount_win(w);
	} else if ( strcmp(code, "ftp") == 0 ) open_ftp(NULL);
	else if ( strcmp(code, "up") == 0 ) go_up(w);
	else if ( strcmp(code, "root") == 0 && w->kind == W_FILES ) go_to(w, (CONST UB *)"");
	else if ( strcmp(code, "dir.hist") == 0 && w->kind == W_FILES && index >= 0 && index < w->nhist ) {
		UB	d[XFU_PATH_MAX];

		strcpy((char *)d, (char *)w->hist[index]);
		go_to(w, d);
	} else if ( strcmp(code, "all") == 0 && w->kind == W_FILES ) {
		INT	i;

		for ( i = 0; i < w->nent; i++ ) {
			w->ent[i].marked = (BOOL)( w->ent[i].kind == E_DIR || w->ent[i].kind == E_FILE );
		}
		tell_chosen(w);
	} else if ( strcmp(code, "refresh") == 0 ) rescan(w);
	else if ( strcmp(code, "tadjs") == 0 ) toggle(w, &o_tadjs, "TADjs の組で書き出す");
	else if ( strcmp(code, "layout") == 0 ) toggle(w, &o_layout, "図形の配置も書き出す");
	else if ( strcmp(code, "sjis") == 0 ) toggle(w, &o_sjis, "文章を Shift_JIS で書き出す");
	else if ( strcmp(code, "ro") == 0 ) toggle(w, &o_ro, "読込みのみでマウント");
	else if ( strcmp(code, "argbox") == 0 ) {
		if ( hasarg && argfig ) toggle(w, &o_argbox, "起動した実身に取り込む");
		else say(w, "起動した実身が図形ではないので、新しい箱に取り込みます", TRUE);
	}
	w->dirty = TRUE;
}

/* Ctrl and a letter: the menu's item of that letter */
static CONST struct {
	UB		key;
	CONST char	*code;
} ctrl_key[] = {
	{ 'e', "close" }, { 'i', "import" }, { 'o', "export" }, { 'm', "mount" }, { 'd', "unmount" }, { 'f', "ftp" },
	{ 'u', "up" }, { 'r', "refresh" }, { 't', "tadjs" }, { 'l', "layout" }, { 'j', "sjis" },
	{ 'w', "ro" }, { 'b', "argbox" }, { 'a', "all" },
};

static void menu( XWIN *w, CONST T_OBNTM *m )
{
	TS_UUID	def, dirdef;
	T_MNSEL	s;
	ID	mid;
	BOOL	chosen, files = (BOOL)( w->kind == W_FILES );

	if ( !xfc_uuid_parse(SYSDEF_MENU_XFCONV, &def) || mn_cre_men(&def, &mid) < E_OK ) return;
	if ( o_tadjs ) (void)mn_chg_atr(mid, NULL, "tadjs", MN_TICK);
	if ( o_layout ) (void)mn_chg_atr(mid, NULL, "layout", MN_TICK);
	if ( o_sjis ) (void)mn_chg_atr(mid, NULL, "sjis", MN_TICK);
	if ( o_ro ) (void)mn_chg_atr(mid, NULL, "ro", MN_TICK);
	if ( o_argbox ) (void)mn_chg_atr(mid, NULL, "argbox", MN_TICK);
	if ( !( hasarg && argfig ) ) (void)mn_chg_atr(mid, NULL, "argbox", MN_GREY);
	if ( !files ) {
		(void)mn_chg_atr(mid, NULL, "import", MN_GREY);
		(void)mn_chg_atr(mid, NULL, "export", MN_GREY);
		(void)mn_chg_atr(mid, NULL, "dir", MN_GREY);
		(void)mn_chg_atr(mid, NULL, "all", MN_GREY);
	} else {
		(void)mn_chg_atr(mid, NULL, "mount", MN_GREY);
		if ( !can_unmount_win(w) ) (void)mn_chg_atr(mid, NULL, "unmount", MN_GREY);
		(void)mn_chg_atr(mid, NULL, "ro", MN_GREY);
	}
	if ( !files ) {
		if ( !can_mount(media_cur()) ) (void)mn_chg_atr(mid, NULL, "mount", MN_GREY);
		if ( !can_unmount(media_cur()) ) (void)mn_chg_atr(mid, NULL, "unmount", MN_GREY);
	}
	if ( files && xfc_uuid_parse(SYSDEF_MENU_XFC_DIR, &dirdef) && w->nhist > 0 ) {
		/* each directory whole after a slash, one after another ending in 0 (stride 0) */
		size_t	total = 1, at = 0;
		UB	*lb;
		INT	i;

		for ( i = 0; i < w->nhist; i++ ) total += strlen((char *)w->hist[i]) + 2;
		lb = (UB *)malloc(total);
		if ( lb != NULL ) {
			for ( i = 0; i < w->nhist; i++ ) {
				size_t	l = strlen((char *)w->hist[i]);

				lb[at++] = '/';
				memcpy(lb + at, w->hist[i], l + 1);
				at += l + 1;
			}
			(void)mn_set_lst(mid, &dirdef, "dir.hist", lb, 0, w->nhist);
			free(lb);
		}
		if ( w->dir[0] == 0 ) (void)mn_chg_atr(mid, &dirdef, "up", MN_GREY);
	}
	chosen = (BOOL)( mn_pop_men(mid, w->kw, m->x, m->y, m->when, &s) >= E_OK );
	(void)mn_del_men(mid);
	if ( chosen ) command(w, (CONST char *)s.code, s.index);
}

/* To the next name that starts with what was typed (within a second) */
static void type_ahead( XWIN *w, UB c )
{
	UD	now = 0;
	INT	n, i, k;

	(void)ts_get_mono(&now);
	if ( now - w->typed_at > 1000000000ULL ) w->typed[0] = 0;
	w->typed_at = now;
	n = (INT)strlen(w->typed);
	if ( n < (INT)sizeof(w->typed) - 1 ) {
		w->typed[n++] = (char)c;
		w->typed[n] = 0;
	}
	for ( k = 0; k < w->nent; k++ ) {
		i = ( w->cur + k ) % w->nent;
		if ( strncasecmp((char *)w->ent[i].name, w->typed, n) == 0 ) {
			choose_one(w, i);
			tell_chosen(w);
			return;
		}
	}
}

static void key( XWIN *w, CONST T_OBNTM *m )
{
	UB	c = wm_key_char(m->code, 0);
	INT	i, to = -1;
	BOOL	shift = (BOOL)( ( m->mods & M_SHIFT ) != 0 );

	/* what was typed to find a name starts again at any other key */
	if ( ( m->mods & M_CTRL ) != 0 || c <= 0x20 || c >= 0x7F ) w->typed[0] = 0;
	if ( ( m->mods & M_CTRL ) != 0 ) {
		for ( i = 0; i < (INT)( sizeof(ctrl_key) / sizeof(ctrl_key[0]) ); i++ ) {
			if ( c == ctrl_key[i].key || c == ctrl_key[i].key - 'a' + 'A' ) {
				command(w, ctrl_key[i].code, -1);
				return;
			}
		}
		return;
	}
	if ( busy ) return;
	switch ( m->code ) {
	case K_UP:	to = w->cur - 1; break;
	case K_DOWN:	to = w->cur + 1; break;
	case K_PGUP:	to = w->cur - xfc_rows(w); break;
	case K_PGDN:	to = w->cur + xfc_rows(w); break;
	case K_HOME:	to = 0; break;
	case K_END:	to = w->nent - 1; break;
	case K_ENTER:
	case K_KPENTER:	open_entry(w, w->cur); return;
	case K_BS:	go_up(w); return;
	case K_ESC:
		choose_none(w);
		tell_chosen(w);
		return;
	case K_SPACE:
		if ( w->cur < w->nent && ( w->ent[w->cur].kind == E_DIR || w->ent[w->cur].kind == E_FILE ) ) {
			w->ent[w->cur].marked = (BOOL)!w->ent[w->cur].marked;
			w->anchor = w->cur;
			if ( w->cur + 1 < w->nent ) w->cur++;
			keep_cur(w);
			tell_chosen(w);
		}
		return;
	default:
		c = wm_key_char(m->code, m->mods);
		if ( c > 0x20 && c < 0x7F ) type_ahead(w, c);
		return;
	}
	if ( to < 0 ) to = 0;
	if ( to >= w->nent ) to = w->nent - 1;
	if ( shift && w->kind == W_FILES ) {
		if ( w->anchor < 0 ) w->anchor = w->cur;
		choose_run(w, to);
	} else {
		choose_one(w, to);
	}
	tell_chosen(w);
}

/* ---------------------------------------------------------------- the pointer */

/*
 * The window's scroll bar (WM_ATTR_RBAR) worked: its start asked to go
 * to x, already inside what there is
 */
static void scrolled( XWIN *w, CONST T_OBNTM *m )
{
	INT	rows = xfc_rows(w);

	if ( m->code != OB_BAR_R ) return;
	w->top = m->x;
	if ( w->top > w->nent - rows ) w->top = w->nent - rows;
	if ( w->top < 0 ) w->top = 0;
	w->dirty = TRUE;
}

/*
 * A rectangle whose button was let go over another window is never told
 * of it: it is put away when anything is next pressed.
 */
static void band_drop( void )
{
	INT	i;

	for ( i = 0; i < nxw; i++ ) {
		if ( xw[i]->used && xw[i]->band ) {
			xw[i]->band = FALSE;
			xw[i]->dirty = TRUE;
		}
	}
}

static void press( XWIN *w, CONST T_OBNTM *m )
{
	INT	i;
	BOOL	shift = (BOOL)( ( m->mods & M_SHIFT ) != 0 );

	if ( busy ) return;
	band_drop();			/* a rectangle let go outside its window ends here */
	i = xfc_hit(w, m->x, m->y);
	if ( i < 0 ) {
		/* a rectangle begins: what it takes is chosen when it is let go */
		if ( !shift ) choose_none(w);
		w->band = TRUE;
		w->bx0 = w->bx1 = m->x;
		w->by0 = w->by1 = m->y;
		w->press_row = -1;
		w->dirty = TRUE;
		return;
	}
	if ( i == w->press_row && m->when - w->press_at < DBL_NS ) {
		w->press_row = -1;
		choose_one(w, i);
		open_entry(w, i);
		return;
	}
	w->press_row = i;
	w->press_at = m->when;
	if ( shift ) {
		w->ent[i].marked = (BOOL)!w->ent[i].marked;
		w->cur = w->anchor = i;
		tell_chosen(w);
		return;
	}
	if ( !w->ent[i].marked ) choose_one(w, i);
	w->cur = i;
	tell_chosen(w);
	xfc_paint(w);
	if ( w->kind == W_FILES && ( w->ent[i].kind == E_DIR || w->ent[i].kind == E_FILE ) ) {
		carry_out(w, m->x, m->y);
	}
}

static void band_take( XWIN *w )
{
	T_DPRECT	b, r;
	INT		i;

	b.left = ( w->bx0 < w->bx1 ) ? w->bx0 : w->bx1;
	b.right = ( w->bx0 < w->bx1 ) ? w->bx1 : w->bx0;
	b.top = ( w->by0 < w->by1 ) ? w->by0 : w->by1;
	b.bottom = ( w->by0 < w->by1 ) ? w->by1 : w->by0;
	for ( i = 0; i < w->nent; i++ ) {
		if ( w->kind == W_FILES && w->ent[i].kind != E_DIR && w->ent[i].kind != E_FILE ) continue;
		if ( !xfc_vobj_rect(w, i, &r) ) continue;
		if ( r.left < b.right && r.right > b.left && r.top < b.bottom && r.bottom > b.top ) {
			w->ent[i].marked = TRUE;
			w->cur = i;
		}
	}
}

static void moved( XWIN *w, CONST T_OBNTM *m )
{
	if ( w->band ) {
		w->bx1 = m->x;
		w->by1 = m->y;
		w->dirty = TRUE;
	}
}

static void released( XWIN *w, CONST T_OBNTM *m )
{
	if ( w->band ) {
		w->bx1 = m->x;
		w->by1 = m->y;
		w->band = FALSE;
		band_take(w);
		tell_chosen(w);
	}
}

static void wheel( XWIN *w, CONST T_OBNTM *m )
{
	INT	rows = xfc_rows(w);

	if ( m->code != HID_WHEEL_V ) return;
	w->top -= m->dz * 3;
	if ( w->top > w->nent - rows ) w->top = w->nent - rows;
	if ( w->top < 0 ) w->top = 0;
	w->dirty = TRUE;
}

/* ---------------------------------------------------------------- notices */

/* A notice about a disk: the list made again; a file list whose volume went closed */
static void disk_notice( CONST T_OBNTM *m )
{
	XWIN	*w;
	char	s[200];
	T_FSSTAT vs;

	if ( m->event == OB_E_ATTACH || m->event == OB_E_DETACH || m->event == OB_E_DELETE ) {
		xfc_bt_forget(&m->uuid);	/* a medium put in or taken out: looked at again */
	}
	if ( m->event == OB_E_DETACH || m->event == OB_E_DELETE ) {
		mine_drop(mine_find(&m->uuid));	/* its mount went with it: nothing left to take off */
	}
	w = files_of_disk(&m->uuid);
	if ( w != NULL && w->bt != NULL ) {
		if ( m->event == OB_E_DETACH || m->event == OB_E_DELETE ) {
			snprintf(s, sizeof(s), "%s が外されました", shown_of(w));
			files_close(w);
			say(media, s, TRUE);
			return;
		}
		media_scan(media);
		return;
	}
	if ( w != NULL && ( m->event == OB_E_DETACH || m->event == OB_E_DELETE || m->event == OB_E_CHANGE )
	  && w->mounted && fs_fstatvfs(w->vd, &vs) < 0 ) {
		snprintf(s, sizeof(s), "%s が外されました", shown_of(w));
		/* the root that answers EX_IO now still closed, so that the gone mount is let go */
		(void)fs_close(w->vd);
		if ( w->vkey > 0 ) ob_cls_obj(w->vkey);
		w->vkey = 0;
		w->mounted = FALSE;
		files_close(w);
		say(media, s, TRUE);
		return;
	}
	media_scan(media);
}

static void event( CONST T_OBNTM *m )
{
	XWIN	*w = win_of(&m->uuid);

	if ( w == NULL ) {
		if ( m->id == 1 ) disk_notice(m);
		return;
	}
	switch ( m->event ) {
	case OB_E_CLOSE:
	case OB_E_DELETE:
		close_win(w);
		break;
	case OB_E_PRESS:
		if ( m->code == 1 ) menu(w, m);
		else if ( m->code == 0 ) press(w, m);
		break;
	case OB_E_RELEASE:
		if ( m->code == 0 ) released(w, m);
		break;
	case OB_E_MOVE:
		moved(w, m);
		break;
	case OB_E_WHEEL:
		wheel(w, m);
		break;
	case OB_E_SCROLL:
		scrolled(w, m);
		break;
	case OB_E_KEY:
		key(w, m);
		break;
	case OB_E_REDRAW:
		w->dirty = TRUE;
		break;
	case OB_E_DROP:
		dropped(w);
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- start and end */

int main( void )
{
	T_OBNTM	m;
	T_OBCRE	c;
	SZ	asz = 0;
	char	s[700];
	INT	i;

	xw = (XWIN **)calloc(8, sizeof(XWIN *));
	media = ( xw != NULL ) ? (XWIN *)calloc(1, sizeof(XWIN)) : NULL;
	if ( media == NULL ) {
		xfc_log("no memory");
		free(xw);
		return 3;
	}
	xw[nxw++] = media;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	port = ( ob_cre_obj(&c, &ch) >= E_OK ) ? ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) : E_NOEXS;
	if ( port <= 0 ) {
		xfc_log("no channel");
		return 3;
	}
	xfc_dlg_init(port);
	hasarg = (BOOL)( ts_get_arg(&argobj, sizeof(argobj)) >= (SZ)sizeof(argobj) );
	if ( hasarg ) arg_look();
	nconn = xfc_conf_load(&conn);
	media->kind = W_MEDIA;
	if ( win_open(media, "ファイル変換", 120, 90, MEDIA_W, MEDIA_H) < E_OK ) {
		xfc_log("no window");
		ob_cls_obj(port);
		(void)ob_del_obj(&ch);
		return 3;
	}
	watch_devices();
	media_scan(media);
	if ( hasarg ) {
		char	id[40];

		xfc_uuid_str(&argobj, id);
		snprintf(s, sizeof(s), "ready arg %s %s", id, argfig ? "figure" : "object");
	} else {
		snprintf(s, sizeof(s), "ready");
	}
	xfc_log(s);
	say(media, "ディスクを開くと、そのファイルを仮身で示します", FALSE);
	xfc_paint(media);

	/* the window's channel waited on: the first notice of a round for as long as it takes, the rest as they are */
	while ( !closing ) {
		for ( TMO tmo = TMO_FEVR; !closing && ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK;
		      tmo = TMO_POL ) {
			event(&m);
		}
		paint_all();
	}
	/*
	 * Every window closed and every disk this program mounted taken off,
	 * each told; what came of them all stays on the message line
	 */
	quitting = TRUE;
	quitmsg[0] = 0;
	for ( i = 1; i < nxw; i++ ) {
		if ( xw[i]->used ) files_close_how(xw[i], TRUE);
	}
	while ( nmine > 0 ) {
		TS_UUID	d = mine[nmine - 1].disk;
		char	nm[32];
		BOOL	held;

		snprintf(nm, sizeof(nm), "%s", mine[nmine - 1].name);
		held = disk_left(nm, &d, mine[nmine - 1].removable, TRUE, s, sizeof(s));
		mine_drop(mine_find(&d));	/* told once, held or not */
		say(media, s, held);
	}
	media = NULL;
	if ( klist > 0 ) ob_cls_obj(klist);
	if ( xw[0]->kw > 0 ) ob_cls_obj(xw[0]->kw);
	(void)ob_del_obj(&xw[0]->win);
	free(xw[0]->ent);
	for ( i = 0; i < nxw; i++ ) free(xw[i]);
	free(xw);
	ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	if ( quitmsg[0] != 0 ) {
		(void)wm_msg_put(quitmsg);
		snprintf(s, sizeof(s), "quit: %s", quitmsg);
		xfc_log(s);
	} else {
		(void)wm_msg_put(NULL);
	}
	xfc_log("closed");
	return 0;
}
