/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_drop.c
 *	Links dropped from the desktop on the windows of processes
 *	(design 16.5.21, 18.14)
 *
 *	The desktop is started as it starts on the machine, a cabinet of
 *	two texts is opened in it, and the pointer and its button are put
 *	in as the device would report them: a link is taken in the cabinet,
 *	carried over the window of an accessory running as a process and
 *	let go there. The accessory is told with OB_E_DROP, reads the drop
 *	from its window, answers it and does what the drop asked:
 *
 *	  ファイル変換	refused on its main window, where the media are
 *			listed; on the window of a disk it opened, the
 *			object written into the directory shown after its
 *			panel is answered; and the other way, two files of
 *			that window carried into a figure of the desktop
 *			become 実身 there, linked where they were let go
 *	  バックアップ	two links, picked and carried together, become the
 *			list and are marked to be saved; Enter saves both,
 *			and a restore puts them back into the cabinet
 *			beside where they were
 *
 *	What the accessories did is read from the console, where they say
 *	it; the files they wrote are looked for and taken away again.
 *
 *	Last, a process logged in as a user that is not an administrator
 *	(tests/uprog/svcprog.c, SP_DROP) is dropped an object only the
 *	system may open, and uses it as far as the drop grants.
 */

#include "ktest.h"
#include "tstdlib.h"
#include <ts/hid.h>
#include <ts/ob.h>
#include <ts/om.h>
#include <ts/wm.h>
#include <ts/fs.h>
#include <ts/tsfs.h>
#include <ts/proc.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include <ts/dtreq.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include "../../peripheral_kernel/obj/obj.h"
#include "../../outer_kernel/wm/wmobj.h"
#include "../../application/desktop/desktop.h"
#include "../../application/backup/bk_arg.h"

#define LOG_MAX		( 128 * 1024 )
#define PAGE_IN		10		/* a place inside a cabinet's page, clear of its corner */
#define SF_BYTES	( (UD)34816 * 1024 )	/* the superfloppy's size */

#define K_ENTER		0x28
#define K_BS		0x2A

/* Where the cabinet's two links are in its figure */
#define L1_LEFT		10
#define L1_TOP		10
#define L2_LEFT		10
#define L2_TOP		50
#define L_W		160
#define L_H		25

/* Where the accessories' windows are put: clear of the cabinet's */
#define ACC_LEFT	380
#define ACC_TOP		60

#define BKP_FILE	"/boot/\xEF\xBC\x91\xE3\x83\xBBKT\xE6\x8A\x95\xE4\xB8\x8B\xE6\x96\x87\xE7\xAB\xA0\x41.TAD"	/* １・KT投下文章A.TAD */

LOCAL UB	*logb;
LOCAL TS_UUID	cab0, txa, txb, cab;
LOCAL TS_UUID	back[2];		/* what a restore put back into the cabinet */
LOCAL INT	nback;
LOCAL BOOL	made, up;
LOCAL INT	cwid = -1;		/* the cabinet's window */

LOCAL INT s_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL INT find( CONST UB *s, INT n, CONST char *w, INT from )
{
	INT	i, k, wl = s_len(w);

	for ( i = from; i + wl <= n; i++ ) {
		for ( k = 0; k < wl && s[i + k] == (UB)w[k]; k++ ) ;
		if ( k == wl ) return i;
	}
	return -1;
}

/* How many times w is in s */
LOCAL INT count_of( CONST UB *s, INT n, CONST char *w )
{
	INT	at = 0, k = 0;

	while ( ( at = find(s, n, w, at) ) >= 0 ) {
		k++;
		at++;
	}
	return k;
}

LOCAL INT log_from( UD pos, UB *buf, INT max )
{
	INT	n = 0, k;

	while ( n < max && ( k = tm_log_read(&pos, buf + n, max - n) ) > 0 ) n += k;
	return n;
}

LOCAL UD log_now( void )
{
	UD	pos = 0;

	while ( tm_log_read(&pos, logb, LOG_MAX) > 0 ) ;
	return pos;
}

/* Waited for (tries tenths of a second) until the console says w after pos; the rest of its line */
LOCAL BOOL wait_for( UD pos, CONST char *w, INT tries, char *line, INT max )
{
	INT	i, n, at, k;

	for ( i = 0; i < tries; i++ ) {
		n = log_from(pos, logb, LOG_MAX);
		at = find(logb, n, w, 0);
		if ( at >= 0 ) {
			if ( line != NULL ) {
				at += s_len(w);
				for ( k = 0; k < max - 1 && at + k < n && logb[at + k] != '\n'; k++ ) line[k] = (char)logb[at + k];
				line[k] = 0;
			}
			return TRUE;
		}
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for \"%s\"\n", w);
	return FALSE;
}

/* ---------------------------------------------------------------- the objects */

/* An object of a name, a program and a record 0, on the system's volume */
LOCAL ER make( CONST char *name, CONST char *app, CONST char *win, CONST char *xml, TS_UUID *u )
{
	char	json[320];
	T_OBCRE	c;
	INT	rec = -1;
	SZ	asz = 0;
	ID	k;
	ER	er;

	tm_sprintf((UB *)json, (UB *)"{\"name\":\"%s\",\"applist\":{\"%s\":{\"name\":\"x\",\"defaultOpen\":true}}%s}",
		   name, app, win);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)json;
	c.jsonsz = s_len(json);
	c.near = cab0;
	er = ob_cre_obj(&c, u);
	if ( er < E_OK ) return er;
	k = ob_opn_obj(u, OB_OP_ALL);
	if ( k <= 0 ) return E_NOEXS;
	er = ob_apd_rec(k, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK ) er = ob_wri_rec(k, rec, 0, xml, s_len(xml), &asz);
	ob_cls_obj(k);
	return er;
}

LOCAL char	xk[1024];

/* The window whose attributes say it shows u, and its number */
LOCAL INT window_showing( CONST TS_UUID *u )
{
	TS_UUID	*list;
	char	us[40], want[64];
	UB	j[512];
	INT	cnt, i, p, wid = -1;
	SZ	asz = 0;
	D	d = 0;
	ID	kw;

	ts_uuid_to_str(u, us, sizeof(us));
	tm_sprintf((UB *)want, (UB *)"\"shows\":\"%s\"", us);
	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return -1;
	for ( i = 0; i < cnt && wid < 0; i++ ) {
		kw = ob_opn_obj(&list[i], OB_OP_ATRRD);
		if ( kw <= 0 ) continue;
		if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK && find(j, (INT)asz, want, 0) >= 0 ) {
			p = knl_oj_path(j, (INT)asz, "tessronos", "window");
			p = ( p >= 0 ) ? knl_oj_member(j, (INT)asz, p, "number") : -1;
			if ( p >= 0 && knl_oj_num(j, (INT)asz, p, &d) ) wid = (INT)d;
		}
		ob_cls_obj(kw);
	}
	Kfree(list);
	return wid;
}

/* The window of that name, and its number */
LOCAL INT window_named( CONST char *name, TS_UUID *out )
{
	TS_UUID	*list;
	T_OBREF	r;
	UB	j[256];
	INT	cnt, i, p, wid = -1;
	SZ	asz = 0;
	D	d = 0;
	ID	kw;

	if ( ( cnt = kt_lst_obj(OB_T_WINDOW, 0, &list) ) < 0 ) return -1;
	for ( i = 0; i < cnt; i++ ) {
		if ( ob_ref_obj(&list[i], &r) < E_OK || r.sub != OB_S_WINDOW
		  || !kt_name_has(&list[i], name) ) continue;
		*out = list[i];
		kw = ob_opn_obj(out, OB_OP_ATRRD);
		if ( kw > 0 ) {
			if ( ob_get_atr(kw, j, sizeof(j) - 1, &asz) >= E_OK ) {
				p = knl_oj_path(j, (INT)asz, "tessronos", "window");
				p = ( p >= 0 ) ? knl_oj_member(j, (INT)asz, p, "number") : -1;
				if ( p >= 0 && knl_oj_num(j, (INT)asz, p, &d) ) wid = (INT)d;
			}
			ob_cls_obj(kw);
		}
	}
	Kfree(list);
	return wid;
}

/* The desktop asked to open an object, as a process asks it; its answer */
LOCAL ER ask_open( CONST TS_UUID *u )
{
	TS_UUID	d, reply;
	T_DTREQ	rq;
	T_DTANS	an;
	T_OBCRE	c;
	SZ	asz = 0;
	ID	k, ka;
	INT	i;
	ER	er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) < E_OK ) return E_NOEXS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) < E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	knl_memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_OPEN;
	rq.seq = 7;
	rq.target = *u;
	rq.recno = -1;
	rq.reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, &rq, sizeof(rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	for ( i = 0; er >= E_OK && i < 150; i++ ) {
		if ( ob_rea_rec(ka, 0, 0, &an, sizeof(an), &asz) >= E_OK && asz == (SZ)sizeof(an) && an.seq == rq.seq ) {
			er = an.er;
			break;
		}
		tk_dly_tsk(20);
	}
	if ( i >= 150 ) er = E_TMOUT;
	if ( ka > 0 ) ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/* ---------------------------------------------------------------- the hand */

LOCAL void hid( UINT type, INT x, INT y, UINT mods )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.x = x;
	e.y = y;
	e.mods = mods;
	(void)kt_inject(&e);
	tk_dly_tsk(60);
}

/* Pressed and let go where it is, as a click */
LOCAL void click( INT x, INT y, UINT mods )
{
	hid(HID_EV_MOVE, x, y, 0);
	hid(HID_EV_BTN_DOWN, x, y, mods);
	hid(HID_EV_BTN_UP, x, y, 0);
	tk_dly_tsk(500);			/* not taken for a second press */
}

/* Pressed at one place, carried to another in steps, let go there */
LOCAL void drag( INT x0, INT y0, INT x1, INT y1, UINT mods )
{
	INT	k;

	hid(HID_EV_MOVE, x0, y0, 0);
	hid(HID_EV_BTN_DOWN, x0, y0, mods);
	for ( k = 1; k <= 8; k++ ) {
		hid(HID_EV_MOVE, x0 + ( x1 - x0 ) * k / 8, y0 + ( y1 - y0 ) * k / 8, 0);
	}
	hid(HID_EV_BTN_UP, x1, y1, 0);
	tk_dly_tsk(300);
}

/* A link of the cabinet on the screen: a point inside its box, clear of its edges */
LOCAL void link_at( INT left, INT top, INT *x, INT *y )
{
	T_WMWIN	w;

	*x = *y = -1;
	if ( cwid > 0 && wm_ref(cwid, &w) >= E_OK ) {
		*x = w.work.left + left + 20;	/* the figure starts at the frame */
		*y = w.work.top + top + L_H / 2;
	}
}

/* A place in the work area of a window, on the screen */
LOCAL BOOL at_work( INT wid, INT dx, INT dy, INT *x, INT *y )
{
	T_WMWIN	w;

	if ( wm_ref(wid, &w) < E_OK ) return FALSE;
	*x = w.work.left + dx;
	*y = w.work.top + dy;
	return TRUE;
}

/* A window put at (left, top), its size kept */
LOCAL void place_window( CONST TS_UUID *win )
{
	T_OBWPOS	wp;
	SZ		asz = 0;
	INT		w, h;
	ID		k = ob_opn_obj(win, OB_OP_ALL);

	if ( k <= 0 ) return;
	if ( ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
		w = wp.right - wp.left;
		h = wp.bottom - wp.top;
		wp.left = ACC_LEFT;
		wp.top = ACC_TOP;
		wp.right = ACC_LEFT + w;
		wp.bottom = ACC_TOP + h;
		wp.z = 0;
		wp.flags = OB_WP_SHOWN;
		(void)ob_wri_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	}
	ob_cls_obj(k);
	tk_dly_tsk(200);
}

/* A key pressed on a window */
LOCAL void key_on( INT wid, UINT code )
{
	T_WMEV	ev;

	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.wid = wid;
	ev.code = code;
	knl_wmobj_event(&ev);
	tk_dly_tsk(100);
}

LOCAL void type_on( INT wid, CONST char *s )
{
	for ( ; *s != 0; s++ ) {
		UINT	code = 0;

		if ( *s >= 'a' && *s <= 'z' ) code = 0x04 + ( *s - 'a' );
		else if ( *s >= '1' && *s <= '9' ) code = 0x1E + ( *s - '1' );
		else if ( *s == '0' ) code = 0x27;
		if ( code != 0 ) key_on(wid, code);
	}
}

/* An accessory started as a process: its process, its window put clear of the cabinet */
LOCAL ID start( CONST char *prog_id, CONST char *ready, CONST char *title, TS_UUID *win, INT *wid )
{
	TS_UUID	prog, pu;
	T_OBCRE	c;
	UD	pos = log_now();
	INT	i;
	ID	pid;

	*wid = -1;
	if ( ts_str_to_uuid(prog_id, &prog) < E_OK ) return E_SYS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	if ( ob_cre_obj(&c, &pu) < E_OK ) return E_OBJ;
	pid = knl_prc_of_uuid(&pu);
	if ( pid <= 0 || !wait_for(pos, ready, 100, NULL, 0) ) return E_TMOUT;
	for ( i = 0; i < 30 && *wid <= 0; i++ ) {
		*wid = window_named(title, win);
		if ( *wid <= 0 ) tk_dly_tsk(100);
	}
	if ( *wid > 0 ) place_window(win);
	return pid;
}

LOCAL void finish( ID pid, CONST TS_UUID *win )
{
	T_PSTS	psts;

	(void)ob_del_obj(win);
	psts.exitcd = -1;
	KT_ASSERT_ER(ts_wai_prc(pid, &psts, 5000), E_OK);
	KT_ASSERT_EQ(psts.exitcd, 0);
}

/* ---------------------------------------------------------------- the tests */

/* Two texts and a cabinet of links to them; the desktop up, the cabinet open in it */
LOCAL void test_setup( void )
{
	char	ia[40], ib[40];
	UD	pos;
	INT	i;

	KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_CABINET, &cab0), E_OK);
	KT_ASSERT_ER(make("KT投下文章A", "basic-text-editor", "",
			  "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>落とす文章 A</p></document></tad>\n",
			  &txa), E_OK);
	KT_ASSERT_ER(make("KT投下文章B", "basic-text-editor", "",
			  "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>落とす文章 B</p></document></tad>\n",
			  &txb), E_OK);
	ts_uuid_to_str(&txa, ia, sizeof(ia));
	ts_uuid_to_str(&txb, ib, sizeof(ib));
	tm_sprintf((UB *)xk, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-0000-7000-8000-00000000d001\" vobjleft=\"%d\" vobjtop=\"%d\""
		   " vobjright=\"%d\" vobjbottom=\"%d\" height=\"25\" chsz=\"14\"/>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-0000-7000-8000-00000000d002\" vobjleft=\"%d\" vobjtop=\"%d\""
		   " vobjright=\"%d\" vobjbottom=\"%d\" height=\"25\" chsz=\"14\"/>"
		   "</figure></tad>\n",
		   ia, L1_LEFT, L1_TOP, L1_LEFT + L_W, L1_TOP + L_H,
		   ib, L2_LEFT, L2_TOP, L2_LEFT + L_W, L2_TOP + L_H);
	KT_ASSERT_ER(make("KT投下箱", "virtual-object-list",
			  ",\"window\":{\"pos\":{\"x\":20,\"y\":80},\"width\":320,\"height\":240}", xk, &cab), E_OK);
	made = TRUE;

	/*
	 * A system volume made before has the system's containers by their
	 * old names: 書体 named 書体箱 again is renamed at the desktop's
	 * start; 壁紙 given a name of its own is left so.
	 */
	{
		TS_UUID	fb, wb;

		KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_FONT_BOX, &fb), E_OK);
		KT_ASSERT_ER(ts_str_to_uuid(SYSDEF_WALL_BOX, &wb), E_OK);
		KT_ASSERT_ER(knl_obj_rename(&fb, (CONST UB *)"書体箱"), E_OK);
		KT_ASSERT_ER(knl_obj_rename(&wb, (CONST UB *)"KTの壁紙"), E_OK);
	}
	pos = log_now();
	KT_ASSERT_ER(dt_start(), E_OK);
	up = wait_for(pos, "TessronOS desktop: start", 100, NULL, 0);
	KT_ASSERT(up);
	if ( !up ) return;
	KT_ASSERT(wait_for(pos, "TessronOS desktop: 書体箱 renamed 書体", 10, NULL, 0));
	{
		TS_UUID	fb, wb;
		(void)ts_str_to_uuid(SYSDEF_FONT_BOX, &fb);
		(void)ts_str_to_uuid(SYSDEF_WALL_BOX, &wb);
		KT_ASSERT(kt_name_is(&fb, "書体"));
		KT_ASSERT(kt_name_is(&wb, "KTの壁紙"));
		(void)knl_obj_rename(&wb, (CONST UB *)"壁紙");
	}
	for ( i = 0; i < 50; i++ ) {
		TS_UUID	d;

		if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) break;
		tk_dly_tsk(100);
	}
	tk_dly_tsk(1000);			/* the first cabinet opened, and drawn */
	KT_ASSERT_ER(ask_open(&cab), E_OK);
	for ( i = 0; i < 30 && cwid <= 0; i++ ) {
		cwid = window_showing(&cab);
		if ( cwid <= 0 ) tk_dly_tsk(100);
	}
	KT_ASSERT(cwid > 0);
}

/* A file of the medium taken away, whatever it was called; FALSE when there was none */
LOCAL BOOL rm_named( CONST char *dir, CONST char *name )
{
	char	p[FS_PATH_MAX];

	knl_strcpy(p, dir);
	knl_strcat(p, "/");
	knl_strcat(p, name);
	return (BOOL)( fs_unlink(p) >= 0 );
}

/* The superfloppy: the disk object whose blocks (record 1) are 34 MB */
LOCAL BOOL superfloppy( char *name, INT max )
{
	TS_UUID	list[64];
	T_OBREF	r;
	INT	cnt = 0, i;

	if ( ob_lst_obj(OB_T_DEVICE, OB_S_DISK, NULL, list, 64, &cnt) < E_OK ) return FALSE;
	for ( i = 0; i < cnt && i < 64; i++ ) {
		T_OBREC	rc[2];
		INT	nr = 0;
		ID	k;

		if ( ob_ref_obj(&list[i], &r) < E_OK || r.sub != OB_S_DISK ) continue;
		k = ob_opn_obj(&list[i], OB_OP_ATRRD);
		if ( k <= 0 ) continue;
		if ( ob_lst_rec(k, rc, 2, &nr) >= E_OK && nr >= 2 && rc[1].size == SF_BYTES ) {
			UB	*nm = kt_name(&list[i]);
			SZ	nl = ( nm != NULL ) ? knl_strlen((CONST char *)nm) : 0;

			ob_cls_obj(k);
			/* the whole name or none: a cut name would name another disk */
			if ( nm == NULL || nl == 0 || nl > (SZ)( max - 1 ) ) {
				if ( nm != NULL ) Kfree(nm);
				return FALSE;
			}
			knl_memcpy(name, nm, nl + 1);
			Kfree(nm);
			return TRUE;
		}
		ob_cls_obj(k);
	}
	return FALSE;
}

/*
 * The superfloppy also attached at its place in the file layer
 * (FS_MEDIA_DIR "/" name), for this test to look at what ファイル変換
 * wrote through the disk's root it opened (fs_opn_vol): the two share
 * the disk's mount. Taken off again with on FALSE.
 */
LOCAL ID	sf_key;

LOCAL void sf_attach( CONST char *name, BOOL on )
{
	TS_UUID	list[64];
	T_OBREF	r;
	INT	cnt = 0, i;

	if ( !on ) {
		if ( sf_key > 0 ) {
			(void)fs_detach_dev(sf_key);
			ob_cls_obj(sf_key);
		}
		sf_key = 0;
		return;
	}
	if ( sf_key > 0 || ob_lst_obj(OB_T_DEVICE, OB_S_DISK, NULL, list, 64, &cnt) < E_OK ) return;
	for ( i = 0; i < cnt && i < 64; i++ ) {
		if ( ob_ref_obj(&list[i], &r) < E_OK || !kt_name_is(&list[i], name) ) continue;
		sf_key = ob_opn_obj(&list[i], OB_OP_R | OB_OP_WRITE);
		if ( sf_key <= 0 || fs_attach_dev(sf_key, NULL, 0) < E_OK ) {
			tm_printf((UB *)"  %s not attached at its place\n", name);
			if ( sf_key > 0 ) ob_cls_obj(sf_key);
			sf_key = 0;
		}
		return;
	}
}

LOCAL INT links_to( CONST T_TAD *rec, CONST TS_UUID *u, T_VOBJ *v );
LOCAL T_TAD *win_rec( INT wid );

/* A key pressed on a window with the keys held */
LOCAL void key_mods( INT wid, UINT code, UINT mods )
{
	T_WMEV	ev;

	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.wid = wid;
	ev.code = code;
	ev.mods = mods;
	knl_wmobj_event(&ev);
	tk_dly_tsk(100);
}

/* A panel of the accessory's, by its name, answered with Enter */
LOCAL BOOL panel_enter( CONST char *name )
{
	TS_UUID	u;
	INT	i, pw = -1;

	for ( i = 0; i < 50 && pw <= 0; i++ ) {
		pw = window_named(name, &u);
		if ( pw <= 0 ) tk_dly_tsk(100);
	}
	if ( pw <= 0 ) {
		tm_printf((UB *)"  waited in vain for the panel \"%s\"\n", name);
		return FALSE;
	}
	tk_dly_tsk(200);
	key_on(pw, K_ENTER);
	return TRUE;
}

#define XF_ROW_X	40		/* the middle of the 仮身 of row i of a file list (xfc_draw.c) */
#define XF_ROW_Y(i)	( 10 + (i) * 32 + 3 + 12 )
#define K_DOWN		0x51

LOCAL TS_UUID	fig2;			/* the figure the files are carried into */

/*
 * The row of the file list that shows name, from the last listing the
 * accessory said since pos ("xfconv: dir ..." and a "- name" line for
 * each entry): the volume is row 0 and the entries follow in the order
 * said; -1 when it is not there
 */
LOCAL INT row_of( UD pos, CONST char *name )
{
	INT	n = log_from(pos, logb, LOG_MAX), at = 0, dir = -1, k, row, nl = s_len(name);

	while ( ( at = find(logb, n, "xfconv: dir ", at) ) >= 0 ) dir = at++;
	if ( dir < 0 ) return -1;
	row = 1;
	for ( at = dir; ( at = find(logb, n, "xfconv: - ", at) ) >= 0; at++ ) {
		k = at + 10;
		if ( k + nl < n && find(logb, k + nl + 1, name, k) == k
		  && ( logb[k + nl] == ' ' || logb[k + nl] == '/' ) ) return row;
		row++;
	}
	return -1;
}


/*
 * ファイル変換: a link let go on its main window, where the media are
 * listed, is refused; the superfloppy opened in a window of its own,
 * a link let go on it is written into its root after the panel is
 * answered; two files chosen there and carried into a figure of the
 * desktop become 実身 there, after their panel, with a link to each
 * put where they were let go.
 */
LOCAL void test_xfconv( void )
{
	TS_UUID	win, fwin, prog, u;
	T_OBREF	r;
	char	sf[16], dir[64], line[256], name[128], ia[40], fs[40];
	UD	pos;
	INT	wid, fwid, twid = -1, x0 = 0, y0 = 0, x1 = 0, y1 = 0, k;
	UD	lpos;
	ID	pid;

	if ( !up || cwid <= 0 ) KT_SKIP("no desktop");
	if ( ts_str_to_uuid(SYSDEF_PROG_XFCONV, &prog) < E_OK || ob_ref_obj(&prog, &r) < E_OK ) {
		KT_SKIP("no ファイル変換 program");
	}
	if ( !superfloppy(sf, sizeof(sf)) ) KT_SKIP("no superfloppy disk");
	pid = start(SYSDEF_PROG_XFCONV, "xfconv: ready", "ファイル変換", &win, &wid);
	KT_ASSERT(pid > 0 && wid > 0);
	if ( pid <= 0 || wid <= 0 ) return;
	ts_uuid_to_str(&txa, ia, sizeof(ia));

	/* the media listed: nowhere to write, refused */
	pos = log_now();
	link_at(L1_LEFT, L1_TOP, &x0, &y0);
	KT_ASSERT(at_work(wid, 200, 300, &x1, &y1));
	drag(x0, y0, x1, y1, 0);
	KT_ASSERT(wait_for(pos, "xfconv: drop 1 at ", 50, line, sizeof(line)));
	KT_ASSERT(find((CONST UB *)line, s_len(line), ia, 0) >= 0);
	KT_ASSERT(find((CONST UB *)line, s_len(line), "ops 3f", 0) >= 0);	/* read and write, not delete nor protect */
	KT_ASSERT(wait_for(pos, "xfconv: drop refused", 50, NULL, 0));

	/* the superfloppy opened: a window of its own, put where the main one is */
	pos = log_now();
	lpos = pos;
	type_on(wid, sf);
	key_on(wid, K_ENTER);
	KT_ASSERT(wait_for(pos, "xfconv: opened disk ", 100, NULL, 0));
	KT_ASSERT(wait_for(pos, "xfconv: - SUB/", 100, NULL, 0));
	fwid = -1;
	for ( k = 0; k < 30 && fwid <= 0; k++ ) {
		fwid = window_named(sf, &fwin);
		if ( fwid <= 0 ) tk_dly_tsk(100);
	}
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) {
		finish(pid, &win);
		return;
	}
	place_window(&fwin);
	knl_strcpy(dir, FS_MEDIA_DIR);
	knl_strcat(dir, "/");
	knl_strcat(dir, sf);
	sf_attach(sf, TRUE);

	/* a link let go on it: the panel, and written into the root */
	pos = log_now();
	KT_ASSERT(at_work(fwid, 300, 330, &x1, &y1));
	drag(x0, y0, x1, y1, 0);
	KT_ASSERT(wait_for(pos, "xfconv: drop taken", 50, NULL, 0));
	KT_ASSERT(wait_for(pos, "xfconv: asked how to export", 50, NULL, 0));
	KT_ASSERT(panel_enter("ファイルへの変換"));
	KT_ASSERT(wait_for(pos, "xfconv: exported ", 300, line, sizeof(line)));
	for ( k = 0; line[k] != 0 && !( line[k] == ' ' && line[k + 1] == 'f' ); k++ ) name[k] = line[k];
	name[k] = 0;
	KT_ASSERT(find((CONST UB *)name, k, "KT投下文章A", 0) == 0);
	knl_strcpy(fs, "xfconv: selected 1: ");
	KT_ASSERT(wait_for(pos, fs, 50, line, sizeof(line)));
	KT_ASSERT(find((CONST UB *)line, s_len(line), "KT投下文章A", 0) == 0);	/* shown, and chosen */
	KT_ASSERT(rm_named(dir, name));

	/* a figure of the desktop's to carry into, clear of the other windows */
	KT_ASSERT_ER(make("KT取込先", "virtual-object-list",
			  ",\"window\":{\"pos\":{\"x\":20,\"y\":360},\"width\":320,\"height\":200}",
			  "<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>\n", &fig2), E_OK);
	KT_ASSERT_ER(ask_open(&fig2), E_OK);
	for ( k = 0; k < 30 && twid <= 0; k++ ) {
		twid = window_showing(&fig2);
		if ( twid <= 0 ) tk_dly_tsk(100);
	}
	KT_ASSERT(twid > 0);

	/* DATA.BIN and HELLO.TXT chosen and carried there */
	if ( twid > 0 ) {
		TS_UUID	made[2];
		T_TAD	*d;

		pos = log_now();
		type_on(fwid, "data");
		key_mods(fwid, K_DOWN, HID_MOD_LSHIFT);
		KT_ASSERT(wait_for(pos, "xfconv: selected 2: DATA.BIN, HELLO.TXT", 30, NULL, 0));
		KT_ASSERT(at_work(fwid, XF_ROW_X, XF_ROW_Y(row_of(lpos, "DATA.BIN")), &x0, &y0));
		KT_ASSERT(at_work(twid, PAGE_IN + 60, PAGE_IN + 40, &x1, &y1));
		pos = log_now();
		drag(x0, y0, x1, y1, 0);
		ts_uuid_to_str(&fig2, fs, sizeof(fs));
		knl_strcpy(line, "xfconv: carried 2 into ");
		knl_strcat(line, fs);
		KT_ASSERT(wait_for(pos, line, 50, NULL, 0));
		KT_ASSERT(panel_enter("実身への変換"));
		KT_ASSERT(wait_for(pos, "xfconv: imported 2 of 2 objects 2 into ", 300, line, sizeof(line)));
		KT_ASSERT(wait_for(pos, "xfconv: placed 2 links", 100, NULL, 0));
		tk_dly_tsk(300);
		d = win_rec(twid);		/* as the window's program saves it */
		KT_ASSERT(d != NULL && tad_lnk_count(d) == 2);
		for ( k = 0; d != NULL && k < 2 && k < tad_lnk_count(d); k++ ) {
			T_VOBJ	v = { .recno = 0 };
			UB	*rec;
			SZ	size = 0;

			if ( tad_lnk_get(d, k, &v) < E_OK ) continue;
			made[k] = v.target;
			rec = knl_obj_record(&made[k], 1, &size);
			KT_ASSERT(rec != NULL && ( size == 4608 || ( size == 25 && find(rec, 25, "TessronOS FAT test file.", 0) == 0 ) ));
			if ( rec != NULL ) Kfree(rec);
			KT_ASSERT_EQ(links_to(d, &made[k], NULL), 1);
			tad_vobj_clear(&v);
		}
		if ( d != NULL ) tad_free(d);
		(void)u;
	}

	/* the file list closed: the disk taken off */
	pos = log_now();
	key_mods(fwid, 0x08, HID_MOD_LCTRL);		/* Ctrl+E */
	KT_ASSERT(wait_for(pos, "xfconv: closed disk ", 100, NULL, 0));
	sf_attach(sf, FALSE);
	finish(pid, &win);
}

/*
 * バックアップ: two links picked (the second with Shift) and carried
 * together become its list, marked to be saved; Enter saves both to
 * /boot, and the volume restored puts them back into the cabinet
 */
LOCAL void test_backup( void )
{
	TS_UUID	win, prog;
	T_OBREF	r;
	UD	pos;
	INT	wid, x0, y0, x1, y1;
	ID	pid;

	if ( !up || cwid <= 0 ) KT_SKIP("no desktop");
	if ( ts_str_to_uuid(SYSDEF_PROG_BACKUP, &prog) < E_OK || ob_ref_obj(&prog, &r) < E_OK ) {
		KT_SKIP("no backup program");
	}
	(void)fs_unlink(BKP_FILE);
	pid = start(SYSDEF_PROG_BACKUP, "backup: ready", "バックアップ", &win, &wid);
	KT_ASSERT(pid > 0 && wid > 0);
	if ( pid <= 0 || wid <= 0 ) return;
	/* the volume is a file on /boot, the administrators' (design 7.2): the rights, as when the password was typed */
	KT_ASSERT_ER(knl_ob_adm_give(pid, 0), E_OK);

	pos = log_now();
	link_at(L1_LEFT, L1_TOP, &x0, &y0);
	click(x0, y0, 0);
	link_at(L2_LEFT, L2_TOP, &x0, &y0);
	KT_ASSERT(at_work(wid, 200, 150, &x1, &y1));
	drag(x0, y0, x1, y1, HID_MOD_LSHIFT);
	KT_ASSERT(wait_for(pos, "backup: dropped 2", 50, NULL, 0));
	KT_ASSERT(wait_for(pos, "backup: drop taken", 50, NULL, 0));

	pos = log_now();
	key_on(wid, K_ENTER);
	KT_ASSERT(wait_for(pos, "backup: saved 2 objects in 1 volumes", 300, NULL, 0));
	KT_ASSERT(wait_for(pos, ", roots 2", 10, NULL, 0));
	{
		T_FSTAT	st;

		KT_ASSERT(fs_stat(BKP_FILE, &st) >= EX_OK && st.size > 0);
	}
	finish(pid, &win);

	/*
	 * Restored: the drop said which cabinet the links were in and where,
	 * so both new objects go back into it, each beside where it was
	 */
	{
		static T_BKARG	a;
		TS_UUID		got[8];
		UB		*x = NULL;
		SZ		size = 0;
		T_PSTS		psts;
		INT		i, n = 0;
		ID		p2;

		knl_memset(&a, 0, sizeof(a));
		a.magic = BK_ARG_MAGIC;
		a.op = BK_OP_RESTORE;
		a.obj = cab0;
		knl_strcpy((char *)a.path, BKP_FILE);
		{
			/* started as a program of the system's, which reaches /boot */
			T_CPRC	cp;

			knl_memset(&cp, 0, sizeof(cp));
			cp.prcatr = TS_PRC_SYSTEM;
			cp.arg = &a;
			cp.argsz = sizeof(a);
			pos = log_now();
			p2 = ts_cre_prc_obj(knl_obfile_vol_of(&prog), &prog, &cp);
		}
		psts.exitcd = -1;
		KT_ASSERT(p2 > 0 && ts_wai_prc(p2, &psts, 60000) >= E_OK);
		KT_ASSERT_EQ(psts.exitcd, 0);
		KT_ASSERT(wait_for(pos, ", roots 2 back 2", 10, NULL, 0));
		x = knl_obj_record(&cab, 0, &size);
		if ( x != NULL ) {
			n = knl_obj_links(x, size, got, 8);
			KT_ASSERT_EQ(count_of(x, (INT)size, "vobjleft=\"10\" vobjtop=\"10\""), 2);
			KT_ASSERT_EQ(count_of(x, (INT)size, "vobjleft=\"10\" vobjtop=\"50\""), 2);
			Kfree(x);
		}
		KT_ASSERT_EQ(n, 4);
		for ( i = 0; i < n; i++ ) {
			if ( ts_uuid_cmp(&got[i], &txa) != 0 && ts_uuid_cmp(&got[i], &txb) != 0 && nback < 2 ) {
				back[nback++] = got[i];
			}
		}
		KT_ASSERT_EQ(nback, 2);
	}
	(void)fs_unlink(BKP_FILE);
}

/* ---------------------------------------------------------------- a user's process */

#define SVCPROG		"/boot/SVCPROG.ELF"
#define SP_DROP		18		/* as tests/uprog/svcprog.c */
#define SP_PLACE	41

/* The object dropped on the window, as the desktop drops a link */
/* Whether a window's title is the one given */
LOCAL BOOL titled( INT wid, CONST char *title )
{
	char	b[64];

	return (BOOL)( wm_title(wid, b, sizeof(b)) >= 0 && knl_strcmp(b, title) == 0 );
}

LOCAL ER drop_one( INT wid, CONST TS_UUID *target )
{
	T_OBDROPV	v;
	T_WMWIN		w;
	UB		words[32];
	UINT		wsz = 0;

	if ( wm_ref(wid, &w) < E_OK ) return E_NOEXS;
	knl_memset(&v, 0, sizeof(v));
	v.target = *target;
	(void)ob_drop_put(words, &wsz, sizeof(words), (CONST UB *)"ktdrop-secret", -1, &v.name_at, &v.name_len);
	v.right = L_W;
	v.bottom = L_H;
	return wm_obj_drop(wid, w.work.left + 20, w.work.top + 20, 0, NULL, &v, 1, words, wsz);
}

/*
 * A process that is not an administrator's is dropped an object only
 * the system may open: while the drop is not answered it may open it
 * for reading and writing, as the one who dropped it may; refused, it
 * may not; taken, it may again, but it may not delete it nor change its
 * protection; and when the process ends, what it was granted goes.
 */
LOCAL void test_grant( void )
{
	CONST char	*uj = "{\"name\":\"ktdropuser\",\"tessronos\":{\"user\":{\"name\":\"ktdropuser\",\"groups\":[]}}}";
	T_OBCRE		c;
	T_OBPRT		*prt;
	T_FSTAT		st;
	T_CPRC		cprc;
	T_PSTS		psts;
	T_TSMSG		*m;
	TS_UUID		user, secret, win;
	UB		b[8];
	UW		arg[8];
	SZ		asz = 0;
	INT		wid = -1, recno = -1, t;
	ID		pid, taker = 0, k;
	ER		er;

	if ( fs_stat(SVCPROG, &st) < EX_OK ) KT_SKIP("no " SVCPROG);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)uj;
	c.jsonsz = s_len(uj);
	/* a user object is the system's, not made for a person: one a person made is no one to log in as */
	knl_ob_make_for_person(FALSE);
	er = ob_cre_obj(&c, &user);
	knl_ob_make_for_person(TRUE);
	if ( er < E_OK ) KT_SKIP("no store for a user object");
	KT_ASSERT_ER(ob_set_pwd(&user, (CONST UB *)"ktest-pw"), E_OK);

	/* the system's, and nobody else's */
	prt = (T_OBPRT *)Kmalloc(KT_PRT_SIZE);
	m = (T_TSMSG *)Kmalloc(sizeof(T_TSMSG));
	KT_ASSERT(prt != NULL && m != NULL);
	if ( prt == NULL || m == NULL ) goto done0;
	knl_memset(prt, 0, KT_PRT_SIZE);
	prt->owner = ob_user_system;
	prt->group = ob_group_admin;
	prt->mode = 0600;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.name = (CONST UB *)"ktdrop-secret";
	c.prt = prt;
	KT_ASSERT_ER(ob_cre_obj(&c, &secret), E_OK);
	k = ob_opn_obj(&secret, OB_OP_ALL);
	KT_ASSERT(k > 0);
	if ( k > 0 ) {
		KT_ASSERT_ER(ob_apd_rec(k, OB_RT_SYSDATA, 0, &recno), E_OK);
		KT_ASSERT_ER(ob_wri_rec(k, 0, 0, "secret", 6, &asz), E_OK);
		ob_cls_obj(k);
	}

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_DROP;
	knl_memcpy(&arg[1], &user, sizeof(user));
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = arg;
	cprc.argsz  = sizeof(arg);
	pid = ts_cre_prc(SVCPROG, &cprc);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) goto done1;
	for ( t = 0; t < 100 && ( wid <= 0 || !knl_ob_taker(&win, OB_E_DROP, &taker) ); t++ ) {
		tk_dly_tsk(50);
		wid = window_named("ktdrop", &win);
	}
	KT_ASSERT(wid > 0);
	KT_ASSERT_EQ(taker, pid);
	if ( wid > 0 && taker == pid ) {
		T_OBDROPV	dv;
		T_WMWIN		ww;

		/*
		 * Carried out of a process's window: the system may read it,
		 * the process that would take it may not; nor may the process
		 * give what it may not read. No drop, and nothing granted.
		 */
		KT_ASSERT_ER(wm_obj_drop_may(wid, 0, &secret), E_OACV);
		KT_ASSERT_ER(wm_obj_drop_may(wid, pid, &secret), E_OACV);
		KT_ASSERT_ER(wm_obj_drop_may(wid, 0, NULL), E_OK);
		knl_memset(&dv, 0, sizeof(dv));
		dv.target = secret;
		KT_ASSERT_ER(wm_ref(wid, &ww), E_OK);
		KT_ASSERT_ER(wm_obj_drop_for(wid, ww.work.left + 20, ww.work.top + 20, 0, NULL, 0, &dv, 1, NULL, 0), E_OACV);
		KT_ASSERT_ER(wm_obj_drop_for(wid, ww.work.left + 20, ww.work.top + 20, 0, NULL, pid, &dv, 1, NULL, 0), E_OACV);
		KT_ASSERT_EQ(knl_ob_granted(pid, &secret), 0);

		/* the first: granted until refused (the process opens it meanwhile) */
		KT_ASSERT_EQ(knl_ob_granted(pid, &secret), 0);
		KT_ASSERT_ER(drop_one(wid, &secret), E_OK);
		/* refused, and the process found it may not open it: the window renamed */
		for ( t = 0; t < 100 && !titled(wid, "ktdrop refused"); t++ ) tk_dly_tsk(50);
		KT_ASSERT(titled(wid, "ktdrop refused"));
		KT_ASSERT_EQ(knl_ob_granted(pid, &secret), 0);

		/* the second: taken, and used */
		KT_ASSERT_ER(drop_one(wid, &secret), E_OK);
		for ( t = 0; t < 100; t++ ) {
			k = ob_opn_obj(&secret, OB_OP_R);
			b[0] = 0;
			if ( k > 0 ) {
				(void)ob_rea_rec(k, 0, 0, b, 6, &asz);
				ob_cls_obj(k);
			}
			if ( b[0] == 'o' ) break;
			tk_dly_tsk(50);
		}
		KT_ASSERT_EQ(b[0], 'o');			/* "opened": written through the grant */
		KT_ASSERT_EQ(knl_ob_granted(pid, &secret), OB_DROP_OPS);
		KT_ASSERT_ER(ob_get_prt(&secret, prt, KT_PRT_SIZE, NULL), E_OK);
		KT_ASSERT_EQ(prt->mode, 0600);			/* as it was */
	}
	knl_memset(m, 0, sizeof(T_TSMSG));
	m->type = 1;
	m->size = 1;
	KT_ASSERT_ER(ts_snd_msg(pid, m, 1000), E_OK);
	psts.exitcd = -1;
	KT_ASSERT_ER(ts_wai_prc(pid, &psts, 20000), E_OK);
	if ( psts.exitcd != 0 ) tm_printf((UB *)"  the program stopped at step %d\n", psts.exitcd);
	KT_ASSERT_EQ(psts.exitcd, 0);
	KT_ASSERT_EQ(knl_ob_granted(pid, &secret), 0);	/* gone with it */
	if ( window_named("ktdrop", &win) > 0 ) {
		KT_ASSERT(FALSE);				/* the program takes its window away */
		(void)ob_del_obj(&win);
	}
done1:
	KT_ASSERT_ER(ob_del_obj(&secret), E_OK);
done0:
	if ( prt != NULL ) Kfree(prt);
	if ( m != NULL ) Kfree(m);
	KT_ASSERT_ER(ob_del_obj(&user), E_OK);
	wm_update();
}

/*
 * The record of the object a program's window shows, as its program
 * saves it (Ctrl+S to the window first): NULL when it shows none. The
 * caller frees it.
 */
LOCAL T_TAD *win_rec( INT wid )
{
	TS_UUID	u;
	UB	*x;
	SZ	len = 0;
	T_TAD	*rec = NULL;
	T_WMEV	ev;
	UD	pos = log_now();

	if ( wid <= 0 || !wm_obj_shown(wid, &u) ) return NULL;
	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.wid = wid;
	ev.code = 0x16;			/* S */
	ev.mods = HID_MOD_LCTRL;
	knl_wmobj_event(&ev);
	(void)wait_for(pos, "saved (", 50, NULL, 0);
	om_store_forget(&u);
	x = knl_obj_record(&u, 0, &len);
	if ( x != NULL && tad_parse(x, len, NULL, &rec) < E_OK ) rec = NULL;
	if ( x != NULL ) Kfree(x);
	return rec;
}

/* The links of a record to an object: how many, and the first's box */
LOCAL INT links_to( CONST T_TAD *rec, CONST TS_UUID *u, T_VOBJ *v )
{
	INT	i, n = 0, cnt = ( rec != NULL ) ? tad_lnk_count(rec) : 0;
	T_VOBJ	w = { .recno = 0 };

	for ( i = 0; i < cnt; i++ ) {
		if ( tad_lnk_get(rec, i, &w) >= E_OK && ts_uuid_cmp(&w.target, u) == 0 ) {
			if ( n++ == 0 && v != NULL ) (void)tad_vobj_copy(v, &w);
		}
	}
	tad_vobj_clear(&w);
	return n;
}

/*
 * A process carries a link to the window of a figure, which is its
 * program's (DT_F_TO_PROG), and asks it put there: of an object its
 * user may not read it is refused and no link is made; of one the user
 * may read it is put. What programs make and place themselves goes the
 * same way (test_unpack and the file conversion here).
 */
LOCAL void test_place( void )
{
	CONST char	*uj = "{\"name\":\"ktplaceuser\",\"tessronos\":{\"user\":{\"name\":\"ktplaceuser\",\"groups\":[]}}}";
	CONST TS_UUID	*which[2];
	T_OBCRE		c;
	T_OBPRT		*prt;
	T_FSTAT		st;
	T_CPRC		cprc;
	T_PSTS		psts;
	T_TSMSG		*m;
	TS_UUID		user, secret, open_u, fig;
	UW		arg[8];
	INT		twid = -1, i, k, x0 = 900, y0 = 700, x1 = 0, y1 = 0;
	ID		pid;
	ER		er;
	T_TAD		*d;

	if ( !up ) KT_SKIP("no desktop");
	if ( fs_stat(SVCPROG, &st) < EX_OK ) KT_SKIP("no " SVCPROG);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)uj;
	c.jsonsz = s_len(uj);
	knl_ob_make_for_person(FALSE);
	er = ob_cre_obj(&c, &user);
	knl_ob_make_for_person(TRUE);
	if ( er < E_OK ) KT_SKIP("no store for a user object");
	KT_ASSERT_ER(ob_set_pwd(&user, (CONST UB *)"ktest-pw"), E_OK);
	prt = (T_OBPRT *)Kmalloc(KT_PRT_SIZE);
	m = (T_TSMSG *)Kmalloc(sizeof(T_TSMSG));
	KT_ASSERT(prt != NULL && m != NULL);
	if ( prt == NULL || m == NULL ) goto done0;
	knl_memset(prt, 0, KT_PRT_SIZE);
	prt->owner = ob_user_system;
	prt->group = ob_group_admin;
	prt->mode = 0600;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.name = (CONST UB *)"ktplace-secret";
	c.prt = prt;
	KT_ASSERT_ER(ob_cre_obj(&c, &secret), E_OK);
	prt->mode = 0644;
	c.name = (CONST UB *)"ktplace-open";
	KT_ASSERT_ER(ob_cre_obj(&c, &open_u), E_OK);
	KT_ASSERT_ER(make("KT置き先", "virtual-object-list",
			  ",\"window\":{\"pos\":{\"x\":20,\"y\":360},\"width\":320,\"height\":200}",
			  "<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>\n", &fig), E_OK);
	KT_ASSERT_ER(ask_open(&fig), E_OK);
	for ( k = 0; k < 30 && twid <= 0; k++ ) {
		twid = window_showing(&fig);
		if ( twid <= 0 ) tk_dly_tsk(100);
	}
	KT_ASSERT(twid > 0);
	if ( twid <= 0 ) goto done1;
	(void)at_work(twid, 60, 60, &x1, &y1);

	knl_memset(arg, 0, sizeof(arg));
	arg[0] = SP_PLACE;
	knl_memcpy(&arg[1], &user, sizeof(user));
	cprc.pri    = KT_PRI_HIGH;
	cprc.prcatr = 0;
	cprc.stksz  = 0;
	cprc.arg    = arg;
	cprc.argsz  = sizeof(arg);
	pid = ts_cre_prc(SVCPROG, &cprc);
	KT_ASSERT(pid > 0);
	if ( pid <= 0 ) goto done1;
	/* logged in: checking the password takes seconds on a slow machine */
	for ( k = 0; k < 200; k++ ) {
		CONST T_OBCRD	*crd = knl_ob_crd_of(pid);

		if ( crd != NULL && ts_uuid_cmp(&crd->user, &user) == 0 ) break;
		tk_dly_tsk(100);
	}
	KT_ASSERT(k < 200);
	tk_dly_tsk(300);
	which[0] = &secret;
	which[1] = &open_u;
	for ( i = 0; i < 2; i++ ) {
		hid(HID_EV_MOVE, x0, y0, 0);
		hid(HID_EV_BTN_DOWN, x0, y0, 0);
		knl_memset(m, 0, sizeof(T_TSMSG));
		m->type = 1;
		m->size = sizeof(TS_UUID);
		knl_memcpy(m->body, which[i], sizeof(TS_UUID));
		KT_ASSERT_ER(ts_snd_msg(pid, m, 1000), E_OK);
		tk_dly_tsk(800);		/* the outline up */
		for ( k = 1; k <= 8; k++ ) {
			hid(HID_EV_MOVE, x0 + ( x1 - x0 ) * k / 8, y0 + ( y1 - y0 ) * k / 8, 0);
		}
		hid(HID_EV_BTN_UP, x1, y1, 0);
		tk_dly_tsk(800);
	}
	psts.exitcd = -1;
	KT_ASSERT_ER(ts_wai_prc(pid, &psts, 20000), E_OK);
	if ( psts.exitcd != 0 ) tm_printf((UB *)"  the program stopped at step %d\n", psts.exitcd);
	KT_ASSERT_EQ(psts.exitcd, 0);
	d = win_rec(twid);		/* as the window's program saves it */
	KT_ASSERT_EQ(links_to(d, &secret, NULL), 0);
	KT_ASSERT_EQ(links_to(d, &open_u, NULL), 1);
	if ( d != NULL ) tad_free(d);
done1:
	if ( twid > 0 ) {
		TS_UUID	w;

		if ( wm_obj_uuid(twid, &w) >= E_OK ) (void)ob_del_obj(&w);
		tk_dly_tsk(300);
	}
	(void)ob_del_obj(&fig);
	(void)ob_del_obj(&secret);
	(void)ob_del_obj(&open_u);
done0:
	if ( prt != NULL ) Kfree(prt);
	if ( m != NULL ) Kfree(m);
	KT_ASSERT_ER(ob_del_obj(&user), E_OK);
	wm_update();
}

/* ---------------------------------------------------------------- an archive taken out where it is carried */

#define UNP_ARCHIVE	"01a0d8c4-52a8-7d42-8c6f-4a2e9b7d3fa1"	/* the sample archive object */
#define UNP_TITLE	"20251018発表資料公開用"
#define UNP_ROOT	"BTRON　CLUB発表公開用"
#define UNP_NOBJ	33
#define UNP_ROOT_X	(16 + 8)		/* in the book's 付箋 in 書庫管理's window */
#define UNP_ROOT_Y	(30 + 24 + 4 + 14 + 6)
#define UNP_FAT		"/boot/UNPFAT"

/* The program started on an archive object: its process, its window put clear of the cabinet */
LOCAL ID start_on( CONST char *prog_id, CONST TS_UUID *arg, CONST char *ready, CONST char *title,
		   TS_UUID *win, INT *wid )
{
	TS_UUID	prog, pu;
	T_OBCRE	c;
	UD	pos = log_now();
	INT	i;
	ID	pid;

	*wid = -1;
	if ( ts_str_to_uuid(prog_id, &prog) < E_OK ) return E_SYS;
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_PROCESS;
	c.prog = prog;
	c.arg = arg;
	c.argsz = sizeof(*arg);
	if ( ob_cre_obj(&c, &pu) < E_OK ) return E_OBJ;
	pid = knl_prc_of_uuid(&pu);
	if ( pid <= 0 || !wait_for(pos, ready, 100, NULL, 0) ) return E_TMOUT;
	for ( i = 0; i < 30 && *wid <= 0; i++ ) {
		*wid = window_named(title, win);
		if ( *wid <= 0 ) tk_dly_tsk(100);
	}
	if ( *wid > 0 ) place_window(win);
	return pid;
}

/* A key pressed and let go as the keyboard reports it, to whatever has the keys */
LOCAL void key_hid( UINT code )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = HID_EV_KEY_DOWN;
	e.code = code;
	(void)kt_inject(&e);
	tk_dly_tsk(60);
	e.type = HID_EV_KEY_UP;
	(void)kt_inject(&e);
	tk_dly_tsk(200);
}

/*
 * The root's link taken in the program's window and carried to (x, y)
 * of the window twid, the desktop's question answered yes with Enter:
 * the objects are taken out and the link put. The root, from what the
 * program said; FALSE when it did not get that far.
 */
/* How many panels are open */
LOCAL INT open_panels( void )
{
	INT	pid, n = 0;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( wm_panel_wid(pid) > 0 ) n++;
	}
	return n;
}

/*
 * Until more than 'before' panels are open, for up to 'tries' tenths of
 * a second. A panel comes up in its own time, later on a larger screen;
 * a key pressed before it is there goes to whatever else has the focus.
 */
LOCAL BOOL wait_panel( INT before, INT tries )
{
	INT	i;

	for ( i = 0; i < tries; i++ ) {
		if ( open_panels() > before ) {
			tk_dly_tsk(100);	/* and taking keys */
			return TRUE;
		}
		tk_dly_tsk(100);
	}
	tm_printf((UB *)"  waited in vain for a panel\n");
	return FALSE;
}

LOCAL BOOL carry_root( INT uwid, INT twid, INT tx, INT ty, TS_UUID *root )
{
	char	line[128];
	UD	pos = log_now();
	INT	x0, y0, x1, y1, np = open_panels();

	if ( !at_work(uwid, UNP_ROOT_X, UNP_ROOT_Y, &x0, &y0) || !at_work(twid, tx, ty, &x1, &y1) ) return FALSE;
	drag(x0, y0, x1, y1, 0);
	if ( !wait_panel(np, 50) ) return FALSE;	/* the question up */
	key_hid(K_ENTER);
	if ( !wait_for(pos, "archive: unpacked 33 objects, root ", 600, line, sizeof(line)) ) return FALSE;
	line[TS_UUID_STRLEN] = 0;
	return (BOOL)( ts_str_to_uuid(line, root) >= E_OK );
}

/*
 * Every object from the root on: each counted once, with a name and
 * an icon, its record 0 a whole xmlTAD; the root the text of 27 links.
 * How many there were; into objs, and the links each is pointed at by
 * from the others into nref (plus what the caller counts itself).
 */
LOCAL INT walk_root( CONST TS_UUID *root, TS_UUID *objs, INT *nref, INT max )
{
	TS_UUID	list[64];
	UB	*x, *name;
	SZ	len = 0;
	INT	nobj = 0, i, k, j, nl;

	objs[nobj] = *root;
	nref[nobj++] = 0;
	for ( i = 0; i < nobj; i++ ) {
		ID	key;
		SZ	asz = 0;

		name = om_store_name_dup(&objs[i], NULL);
		KT_ASSERT(name != NULL);
		key = ob_opn_obj(&objs[i], OB_OP_R);
		KT_ASSERT(key > 0);
		if ( key > 0 ) {
			KT_ASSERT(ob_get_ico(key, NULL, 0, &asz) >= E_OK && asz > 0);
			ob_cls_obj(key);
		}
		x = knl_obj_record(&objs[i], 0, &len);
		KT_ASSERT(x != NULL);
		if ( x == NULL ) {
			if ( name != NULL ) Kfree(name);
			continue;
		}
		KT_ASSERT(find(x, (INT)len, "<tad version=\"1.0\"", 0) >= 0 && find(x, (INT)len, "</tad>", 0) >= 0);
		nl = knl_obj_links(x, len, list, 64);
		if ( nl > 64 ) nl = 64;
		if ( i == 0 ) {
			KT_ASSERT(name != NULL && find(name, s_len((CONST char *)name), UNP_ROOT, 0) == 0);
			KT_ASSERT(find(x, (INT)len, "<document>", 0) >= 0);
			KT_ASSERT_EQ(nl, 27);
		}
		if ( name != NULL ) Kfree(name);
		for ( k = 0; k < nl; k++ ) {
			for ( j = 0; j < nobj && ts_uuid_cmp(&objs[j], &list[k]) != 0; j++ ) ;
			if ( j < nobj ) {
				nref[j]++;
			} else if ( nobj < max ) {
				objs[nobj] = list[k];
				nref[nobj++] = 1;
			}
		}
		Kfree(x);
	}
	return nobj;
}

/* The links of an object given up: its xmlTAD records emptied, its link table made again on close */
LOCAL void links_let_go( CONST TS_UUID *u )
{
	T_OBREC	r[32];
	INT	cnt = 0, i;
	ID	k = ob_opn_obj(u, OB_OP_ALL);

	if ( k <= 0 ) return;
	if ( ob_lst_rec(k, r, 32, &cnt) >= E_OK ) {
		for ( i = 0; i < cnt && i < 32; i++ ) {
			if ( r[i].rt == OB_RT_TAD ) (void)ob_trn_rec(k, r[i].recno, 0);
		}
	}
	ob_cls_obj(k);
}

/*
 * 書庫管理 on an archive taken in from a .bpk file: the book's 付箋,
 * shown in the program's window, carried into the cabinet and let go;
 * asked, and answered yes, the archive is taken out onto the cabinet's
 * volume and the link to the root is put where it was let go, looking
 * as the archive says. The cabinet saved, every
 * object is counted. A click on the root, or a carry let go on the
 * ground, takes nothing out.
 */
LOCAL void test_unpack( void )
{
	TS_UUID	arc, win, root, objs[UNP_NOBJ + 8];
	INT	nref[UNP_NOBJ + 8];
	T_OBREF	r;
	T_VOBJ	v = { .recno = 0 };
	T_TAD	*d;
	UD	pos;
	INT	wid = -1, nobj, i, x, y;
	ID	pid;

	if ( !up || cwid <= 0 ) KT_SKIP("no desktop");
	KT_ASSERT_ER(ts_str_to_uuid(UNP_ARCHIVE, &arc), E_OK);
	if ( ob_ref_obj(&arc, &r) < E_OK ) KT_SKIP("no sample archive");
	pid = start_on(SYSDEF_PROG_ARCHIVE, &arc, "archive: ready book", UNP_TITLE, &win, &wid);
	KT_ASSERT(pid > 0 && wid > 0);
	if ( pid <= 0 || wid <= 0 ) return;
	d = NULL;

	/* a click is no carry, and let go on the ground takes nothing out */
	pos = log_now();
	if ( at_work(wid, UNP_ROOT_X, UNP_ROOT_Y, &x, &y) ) click(x, y, 0);
	drag(x, y, 900, 700, 0);
	tk_dly_tsk(500);
	KT_ASSERT(!wait_for(pos, "archive: unpacked", 10, NULL, 0));

	/* carried into the cabinet, beside its two links, and saved by its program */
	KT_ASSERT(carry_root(wid, cwid, PAGE_IN + 200, PAGE_IN + 100, &root));
	d = win_rec(cwid);
	KT_ASSERT_EQ(links_to(d, &root, &v), 1);
	KT_ASSERT(v.left >= 150 && v.right - v.left > 40);	/* where it was let go, as wide as the archive says */

	nobj = walk_root(&root, objs, nref, UNP_NOBJ + 8);
	KT_ASSERT_EQ(nobj, UNP_NOBJ);
	for ( i = 0; i < nobj; i++ ) {
		KT_ASSERT_ER(ob_ref_obj(&objs[i], &r), E_OK);
		KT_ASSERT(r.refcnt >= 1);
	}

	/* the program ends when its window is asked to close; what it made taken away */
	finish(pid, &win);
	if ( d != NULL ) {
		/* the link taken out of the cabinet again, as the person would: taken, Delete, saved */
		T_WMWIN	cw;
		T_TAD	*after;

		if ( links_to(d, &root, &v) == 1 && wm_ref(cwid, &cw) >= E_OK ) {
			click(cw.work.left + ( v.left + v.right ) / 2, cw.work.top + ( v.top + v.bottom ) / 2, 0);
			key_mods(cwid, 0x4C, 0);		/* Delete */
			after = win_rec(cwid);
			KT_ASSERT_EQ(links_to(after, &root, NULL), 0);
			if ( after != NULL ) tad_free(after);
		}
		tad_free(d);
	}
	/*
	 * The book's objects link to one another (two of them to each other),
	 * so their counts stay above zero when they are deleted one by one,
	 * and those two would be left on the system volume as 隠れ屑実身
	 * for the volume's later checks to find: their links go first.
	 */
	for ( i = 0; i < nobj; i++ ) links_let_go(&objs[i]);
	for ( i = nobj - 1; i >= 0; i-- ) (void)ob_del_obj(&objs[i]);
	tad_vobj_clear(&v);
	wm_update();
}

/*
 * The same onto a store that does not count the links of its records (a
 * FAT directory): a figure there opened with 基本図形編集 (a process), the
 * root carried into it. Saved, every object's count is the number of
 * links to it -- from the others, and the root's from the figure. Then
 * all of it let go of and deleted, and nothing is left.
 */

/* Ctrl+S in a program's window, as the person saves; whether the program then said 'said' */
LOCAL BOOL save_key( INT wid, CONST char *said )
{
	T_WMEV	ev;
	UD	pos = log_now();

	knl_memset(&ev, 0, sizeof(ev));
	ev.type = HID_EV_KEY_DOWN;
	ev.wid = wid;
	ev.code = 0x16;			/* S */
	ev.mods = HID_MOD_LCTRL;
	knl_wmobj_event(&ev);
	return wait_for(pos, said, 100, NULL, 0);
}

/* The window of that name closed, and the figure editor's word that it closed */
LOCAL void fig_close( CONST char *name )
{
	TS_UUID	fwin;
	UD	pos = log_now();

	if ( window_named(name, &fwin) > 0 ) {
		(void)ob_del_obj(&fwin);
		(void)wait_for(pos, "figure: closed", 50, NULL, 0);
	}
}

/*
 * The same with a text opened with 基本文章編集 running as a process: the
 * question whether its window would take the link is answered by the
 * process (OB_E_ASK) before 書庫管理 makes the objects, and the root's
 * link goes into the text where it was let go.
 */
#define DOC_PROG	"01a0d6d1-08d1-781f-8f58-35c45aeacef9"	/* 基本文章編集 */

LOCAL void unpack_fat( BOOL doc );
LOCAL INT fig_open( CONST TS_UUID *fig, CONST char *name );

LOCAL void test_unpack_fat( void )
{
	unpack_fat(FALSE);
}

LOCAL void test_unpack_fat_doc( void )
{
	unpack_fat(TRUE);
}

LOCAL void unpack_fat( BOOL doc )
{
	TS_UUID	arc, win, fig, root, list[64], objs[UNP_NOBJ + 8], dwin;
	INT	nref[UNP_NOBJ + 8];
	T_OBCRE	c;
	T_OBREF	r;
	CONST char *j = doc
			? "{\"name\":\"KT解凍先\",\"applist\":{\"basic-text-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
			  "\"window\":{\"pos\":{\"x\":20,\"y\":380},\"width\":320,\"height\":200}}"
			: "{\"name\":\"KT解凍先\",\"applist\":{\"basic-figure-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
			  "\"window\":{\"pos\":{\"x\":20,\"y\":380},\"width\":320,\"height\":200}}";
	CONST char *fx = doc
			 ? "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>解凍先</p></document></tad>\n"
			 : "<tad version=\"1.0\" encoding=\"UTF-8\"><figure></figure></tad>\n";
	CONST char *who = doc ? "document" : "figure";
	char	said[48];
	UB	*x;
	SZ	asz = 0, len = 0;
	INT	wid = -1, fwid = -1, nobj, i, k, nl, rec = -1;
	ID	pid, key, dpid = 0;	/* the text editor's process, when doc */
	UD	pos;
	BOOL	att = FALSE;

	if ( !up ) KT_SKIP("no desktop");
	KT_ASSERT_ER(ts_str_to_uuid(UNP_ARCHIVE, &arc), E_OK);
	if ( ob_ref_obj(&arc, &r) < E_OK ) KT_SKIP("no sample archive");
	if ( ob_att_vol(UNP_FAT, TSFS_STORE_FAT) < E_OK ) KT_SKIP("no FAT store");
	att = TRUE;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)j;
	c.jsonsz = s_len(j);
	c.vol = UNP_FAT;
	KT_ASSERT_ER(ob_cre_obj(&c, &fig), E_OK);
	key = ob_opn_obj(&fig, OB_OP_ALL);
	KT_ASSERT(key > 0);
	if ( key > 0 ) {
		KT_ASSERT_ER(ob_apd_rec(key, OB_RT_TAD, 0, &rec), E_OK);
		KT_ASSERT_ER(ob_wri_rec(key, rec, 0, fx, s_len(fx), &asz), E_OK);
		ob_cls_obj(key);
	}
	if ( doc ) {
		/* the text editor as a process, whatever its program object says */
		dpid = start_on(DOC_PROG, &fig, "document: opened KT解凍先", "KT解凍先", &dwin, &fwid);
		KT_ASSERT(dpid > 0);
		if ( fwid > 0 ) {
			/* back where its metadata says, out from under 書庫管理's window, which start_on puts there too */
			T_OBWPOS	wp;
			ID		wk = ob_opn_obj(&dwin, OB_OP_ALL);

			if ( wk > 0 && ob_rea_rec(wk, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) >= E_OK ) {
				wp.right = 20 + ( wp.right - wp.left );
				wp.bottom = 380 + ( wp.bottom - wp.top );
				wp.left = 20;
				wp.top = 380;
				wp.flags = OB_WP_SHOWN;
				(void)ob_wri_rec(wk, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
			}
			if ( wk > 0 ) ob_cls_obj(wk);
			tk_dly_tsk(200);
		}
	} else {
		/* opened to the end, its tool panel up: a panel coming up later is taken for the question */
		fwid = fig_open(&fig, "KT解凍先");
	}
	KT_ASSERT(fwid > 0);
	pid = start_on(SYSDEF_PROG_ARCHIVE, &arc, "archive: ready book", UNP_TITLE, &win, &wid);
	KT_ASSERT(pid > 0 && wid > 0);
	if ( fwid <= 0 || pid <= 0 || wid <= 0 ) goto out;

	pos = log_now();
	KT_ASSERT(carry_root(wid, fwid, PAGE_IN + 20, PAGE_IN + 20, &root));
	tm_sprintf((UB *)said, (UB *)"%s: asked to take links at ", who);
	KT_ASSERT(wait_for(pos, said, 100, NULL, 0));			/* asked before the objects were made */
	tm_sprintf((UB *)said, (UB *)"%s: dropped 1", who);
	KT_ASSERT(wait_for(pos, said, 100, NULL, 0));			/* the link put before it is saved */
	tm_sprintf((UB *)said, (UB *)"%s: saved (0)", who);
	KT_ASSERT(save_key(fwid, said));
	finish(pid, &win);

	/* the counts: the root's from the figure, the rest from each other */
	nobj = walk_root(&root, objs, nref, UNP_NOBJ + 8);
	KT_ASSERT_EQ(nobj, UNP_NOBJ);
	nref[0]++;
	for ( i = 0; i < nobj; i++ ) {
		KT_ASSERT_ER(ob_ref_obj(&objs[i], &r), E_OK);
		KT_ASSERT_EQ(r.flags & OB_F_AUTOREF, 0);
		KT_ASSERT_EQ(r.refcnt, nref[i]);
		if ( r.refcnt != nref[i] ) tm_printf((UB *)"  object %d: refcnt %d, links %d\n", i, r.refcnt, nref[i]);
	}

	/* the figure's window closed; every link let go of, then each object deleted */
	if ( doc ) {
		pos = log_now();
		(void)ob_del_obj(&dwin);
		(void)wait_for(pos, "document: closed", 50, NULL, 0);
	} else {
		fig_close("KT解凍先");
	}
	tk_dly_tsk(300);
	for ( i = -1; i < nobj; i++ ) {
		x = knl_obj_record(( i < 0 ) ? &fig : &objs[i], 0, &len);
		if ( x == NULL ) continue;
		nl = knl_obj_links(x, len, list, 64);
		for ( k = 0; k < nl && k < 64; k++ ) KT_ASSERT_ER(ob_unl_obj(&list[k]), E_OK);
		Kfree(x);
	}
	for ( i = nobj - 1; i >= 0; i-- ) KT_ASSERT_ER(ob_del_obj(&objs[i]), E_OK);
	for ( i = 0; i < nobj; i++ ) KT_ASSERT(ob_ref_obj(&objs[i], &r) < E_OK);
out:
	(void)ob_del_obj(&fig);
	if ( att ) KT_ASSERT_ER(ob_det_vol(UNP_FAT), E_OK);
	wm_update();
}

/*
 * Letters let go over a figure opened with 基本図形編集 (a process), as a
 * carry of letters ends over its window (wm_obj_drop_text): on the
 * ground, a new piece of text whose corner is where the outline's was,
 * holding them; over a piece of text, into that piece. The record
 * saved then has both.
 */

/* The figure opened as the desktop opens it, and its window; -1 when it did not open */
LOCAL INT fig_open( CONST TS_UUID *fig, CONST char *name )
{
	char	w[64];
	UD	pos = log_now();
	INT	fwid = -1, i;

	if ( ask_open(fig) < E_OK ) return -1;
	tm_sprintf((UB *)w, (UB *)"figure: opened %s ", name);
	if ( !wait_for(pos, w, 100, NULL, 0) ) return -1;
	for ( i = 0; i < 30 && fwid <= 0; i++ ) {
		fwid = window_showing(fig);
		if ( fwid <= 0 ) tk_dly_tsk(100);
	}
	return fwid;
}

/* Record 0 of the object as saved, with a nought after it; its length into *n */
LOCAL UB *saved_rec( CONST TS_UUID *u, INT *n )
{
	SZ	len = 0;
	UB	*x = knl_obj_record(u, 0, &len), *b;

	*n = 0;
	if ( x == NULL ) return NULL;
	b = (UB *)Kmalloc(len + 1);
	if ( b != NULL ) {
		knl_memcpy(b, x, len);
		b[len] = 0;
		*n = (INT)len;
	}
	Kfree(x);
	return b;
}

/* Letters let go at (dx, dy) of the window's work area; whether the figure editor took them */
LOCAL BOOL text_drop( INT fwid, INT dx, INT dy, CONST char *s )
{
	char	w[64];
	UD	pos = log_now();
	INT	x, y;

	if ( !at_work(fwid, dx, dy, &x, &y)
	  || wm_obj_drop_text(fwid, x, y, 0, NULL, (CONST UB *)s, s_len(s)) < E_OK ) return FALSE;
	tm_sprintf((UB *)w, (UB *)"figure: letters dropped at %d,%d (0)", dx, dy);
	return wait_for(pos, w, 50, NULL, 0);
}

LOCAL void test_figtext( void )
{
	static CONST char a1[] = "図形へ落とす文字";
	static CONST char a2[] = "二度目";
	CONST char *fx = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
			 "<rect round=\"0\" lineType=\"0\" lineWidth=\"1\" l_pat=\"1\" f_pat=\"0\" angle=\"0\""
			 " left=\"20\" top=\"120\" right=\"120\" bottom=\"180\" zIndex=\"1\"/>"
			 "<document><docView viewleft=\"20\" viewtop=\"20\" viewright=\"260\" viewbottom=\"70\"/>"
			 "<docDraw drawleft=\"20\" drawtop=\"20\" drawright=\"260\" drawbottom=\"70\"/>"
			 "<docScale hunit=\"-72\" vunit=\"-72\"/><text lang=\"0\" bpat=\"0\" zIndex=\"2\"/>"
			 "<p>既存の文</p></document></figure></tad>\n";
	TS_UUID		fig;
	UB		*b;
	INT		fwid, n, e, at, x = 0, y = 0;

	if ( !up ) KT_SKIP("no desktop");
	KT_ASSERT_ER(make("KT図形文字", "basic-figure-editor",
			  ",\"window\":{\"pos\":{\"x\":360,\"y\":300},\"width\":420,\"height\":300}", fx, &fig), E_OK);
	fwid = fig_open(&fig, "KT図形文字");
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) goto out;

	/* on the ground: a new piece of text there */
	KT_ASSERT(text_drop(fwid, 200, 150, a1));
	KT_ASSERT(save_key(fwid, "figure: saved (0)"));
	b = saved_rec(&fig, &n);
	KT_ASSERT(b != NULL);
	if ( b == NULL ) goto out;
	KT_ASSERT_EQ(count_of(b, n, "<document>"), 2);
	at = find(b, n, a1, 0);
	KT_ASSERT(at > 0);
	e = find(b, n, "<docView viewleft=\"200\" viewtop=\"150\"", 0);
	KT_ASSERT(e > 0 && e < at);
	if ( e < 0 ) tm_putstring(b);
	Kfree(b);

	/* over the piece that was there: into it, with what it had */
	KT_ASSERT(text_drop(fwid, 30, 24, a2));
	KT_ASSERT(save_key(fwid, "figure: saved (0)"));
	b = saved_rec(&fig, &n);
	KT_ASSERT(b != NULL);
	if ( b == NULL ) goto out;
	KT_ASSERT_EQ(count_of(b, n, "<document>"), 2);
	at = find(b, n, a2, 0);
	e = find(b, n, "</document>", 0);
	KT_ASSERT(at > 0 && at < e && find(b, n, "既存", 0) < e);
	KT_ASSERT(find(b, n, a1, 0) > 0);
	if ( at < 0 || at > e ) tm_putstring(b);
	Kfree(b);

	/* nothing for an empty carry */
	KT_ASSERT(at_work(fwid, 200, 150, &x, &y));
	KT_ASSERT_ER(wm_obj_drop_text(fwid, x, y, 0, NULL, (CONST UB *)a1, 0), E_PAR);
out:
	fig_close("KT図形文字");
	tk_dly_tsk(300);
	(void)ob_del_obj(&fig);
	wm_update();
}

/*
 * A link in the figure editor is never lower than it is closed. One
 * whose record gives it a box lower than its letters is shown at the
 * closed height (fourteen point: 19), the record left as it was; its
 * foot carried up stops there; carried a little down it stays closed,
 * and carried well down it is opened to where it was let go. All of
 * it is done to a link that has an identity of its own (vobjid) and to
 * one written without (as TADjs and older records have them), which is
 * given one as it is read: the changes reach the record saved either
 * way, and the one without has its identity written then. The figure
 * is 基本図形編集 as a process: saved after each carry, at 100% (z 8)
 * and not scrolled, its page from the work area's corner.
 */

/* The decimal number written at s */
LOCAL INT num_at( CONST UB *s )
{
	INT	v = 0;

	while ( *s >= '0' && *s <= '9' ) v = v * 10 + ( *s++ - '0' );
	return v;
}

/* Saved with Ctrl+S; the height of the link of the record then, -1 when it has none */
LOCAL INT saved_link_h( INT fwid, CONST TS_UUID *fig, UB **rec, INT *len )
{
	INT	at, t = -1, b = -1;

	*rec = NULL;
	*len = 0;
	if ( !save_key(fwid, "figure: saved (0)") ) return -1;
	*rec = saved_rec(fig, len);
	if ( *rec == NULL ) return -1;
	at = find(*rec, *len, "vobjtop=\"", 0);
	if ( at >= 0 ) t = num_at(*rec + at + 9);
	at = find(*rec, *len, "vobjbottom=\"", 0);
	if ( at >= 0 ) b = num_at(*rec + at + 12);
	return ( t >= 0 && b >= 0 ) ? b - t : -1;
}

/*
 * A drag of the link's foot, waited for until the figure says it sized
 * the link: the drag goes in where the devices' events go and is handed
 * on by the desktop, while the key that saves goes to the window
 * straight away (save_key), so the save is not to be asked before the
 * let go has been taken
 */
LOCAL BOOL figlink_drag( INT x, INT y0, INT y1 )
{
	UD	pos = log_now();

	drag(x, y0, x, y1, 0);
	return wait_for(pos, "figure: sized 0 to ", 100, NULL, 0);
}

LOCAL void figlink_run( BOOL with_id )
{
	CONST char	*name = with_id ? "KT図形仮身" : "KT図形仮身無";
	char		*fx, ia[40];
	TS_UUID		fig;
	UB		*rec = NULL;
	INT		fwid = -1, x = 0, yb = 0, h, len = 0;
	CONST INT	ch = tad_closed_h(14, TAD_D_DEFAULT);	/* 19 */

	if ( !up ) KT_SKIP("no desktop");
	fx = (char *)Kmalloc(1024);
	KT_ASSERT(fx != NULL);
	if ( fx == NULL ) return;
	ts_uuid_to_str(&txa, ia, sizeof(ia));
	tm_sprintf((UB *)fx, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\"%s vobjleft=\"20\" vobjtop=\"20\" vobjright=\"180\" vobjbottom=\"32\""
		   " height=\"12\" chsz=\"14\" frcol=\"#000000\" chcol=\"#000000\" tbcol=\"#ffffff\""
		   " bgcol=\"#ffffff\" zIndex=\"1\"/></figure></tad>\n", ia,
		   with_id ? " vobjid=\"01a0d8c4-52a8-7d42-8c6f-4a2e9b7d3fb2\"" : "");
	tm_printf((UB *)"  %s vobjid\n", with_id ? "with a" : "without a");
	KT_ASSERT_ER(make(name, "basic-figure-editor",
			  ",\"window\":{\"pos\":{\"x\":360,\"y\":300},\"width\":420,\"height\":300}", fx, &fig), E_OK);
	fwid = fig_open(&fig, name);
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) goto out;
	tk_dly_tsk(500);

	/* read: the record as it was */
	h = saved_link_h(fwid, &fig, &rec, &len);
	tm_printf((UB *)"  the record %d\n", h);
	KT_ASSERT_EQ(h, 12);
	if ( rec != NULL ) Kfree(rec);

	/* the foot of the box as it is shown, closed, and a place along it */
	KT_ASSERT(at_work(fwid, 100, 20 + ch, &x, &yb));

	/* carried up: it stops at the closed height */
	KT_ASSERT(figlink_drag(x, yb - 2, yb - 2 - 30));
	h = saved_link_h(fwid, &fig, &rec, &len);
	tm_printf((UB *)"  carried up: %d high\n", h);
	KT_ASSERT_EQ(h, ch);
	if ( rec != NULL ) Kfree(rec);
	tk_dly_tsk(500);

	/* a little down: still closed */
	KT_ASSERT(figlink_drag(x, yb - 2, yb - 2 + 4));
	h = saved_link_h(fwid, &fig, &rec, &len);
	tm_printf((UB *)"  a little down: %d high\n", h);
	KT_ASSERT_EQ(h, ch);
	if ( rec != NULL ) Kfree(rec);
	tk_dly_tsk(500);

	/* well down: opened, as tall as it was carried */
	KT_ASSERT(figlink_drag(x, yb - 2, yb - 2 + 60));
	h = saved_link_h(fwid, &fig, &rec, &len);
	tm_printf((UB *)"  well down: %d high\n", h);
	KT_ASSERT_EQ(h, ch + 60);
	KT_ASSERT(rec != NULL);
	if ( rec != NULL ) {
		/* saved: one identity, the one it had when it had one */
		KT_ASSERT_EQ(count_of(rec, len, "vobjid="), 1);
		if ( with_id ) {
			KT_ASSERT(find(rec, len, "01a0d8c4-52a8-7d42-8c6f-4a2e9b7d3fb2", 0) > 0);
		}
		Kfree(rec);
	}
out:
	fig_close(name);
	tk_dly_tsk(300);
	(void)ob_del_obj(&fig);
	Kfree(fx);
	wm_update();
}

LOCAL void test_figlink( void )
{
	figlink_run(TRUE);
	figlink_run(FALSE);
}

/*
 * 新版作成 in 基本図形編集 running as a process, on a store that does not
 * count the links of a record itself (a FAT store): the copy is linked
 * to by nothing when the desktop makes it, and the link the figure puts
 * to it is counted when the figure is saved, as every link is. Y, a text
 * that links to nothing, keeps the one link of the figure to it.
 */
#define FC_LEFT		40		/* the link to Y in the figure */
#define FC_TOP		40

/* The panels open now, those that were not in had */
LOCAL INT panel_new( CONST BOOL *had )
{
	INT	pid;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) {
		if ( !had[pid] && wm_panel_wid(pid) > 0 ) return pid;
	}
	return 0;
}

LOCAL void panels_had( BOOL *had )
{
	INT	pid;

	for ( pid = 1; pid <= kt_panel_last(); pid++ ) had[pid] = (BOOL)( wm_panel_wid(pid) > 0 );
}

/* The row of panel mp whose words begin with label pressed and let go; FALSE when there is none */
LOCAL BOOL panel_row( INT mp, CONST char *label, UD when )
{
	T_WMPART	pt;
	T_WMEV		ev;
	INT		i;

	for ( i = 0; knl_pn_part(mp, i, &pt) >= E_OK; i++ ) {
		if ( find(pt.label, s_len((CONST char *)pt.label), label, 0) != 0 ) continue;
		knl_memset(&ev, 0, sizeof(ev));
		ev.wid = wm_panel_wid(mp);
		ev.x = ( pt.r.left + pt.r.right ) / 2;
		ev.y = ( pt.r.top + pt.r.bottom ) / 2;
		ev.when = when;
		ev.type = HID_EV_MOVE;
		knl_wmobj_event(&ev);
		ev.type = HID_EV_BTN_DOWN;
		knl_wmobj_event(&ev);
		ev.type = HID_EV_BTN_UP;
		knl_wmobj_event(&ev);
		tk_dly_tsk(300);
		return TRUE;
	}
	tm_printf((UB *)"  no row %s in the menu\n", label);
	return FALSE;
}

/* The menu of the second button at (x, y) of the window's work area, a row of one of its lists chosen */
LOCAL BOOL menu_pick( INT wid, INT x, INT y, CONST char *row, CONST char *sub )
{
	BOOL	had[KT_PANEL_SEEN + 1];
	T_WMEV	ev;
	INT	mp = 0, cp = 0, i;

	panels_had(had);
	knl_memset(&ev, 0, sizeof(ev));
	ev.wid = wid;
	ev.x = x;
	ev.y = y;
	ev.code = 1;
	ev.when = 1000000000ULL;
	ev.type = HID_EV_BTN_DOWN;
	knl_wmobj_event(&ev);
	ev.type = HID_EV_BTN_UP;
	knl_wmobj_event(&ev);
	for ( i = 0; i < 30 && mp == 0; i++ ) {
		tk_dly_tsk(100);
		mp = panel_new(had);
	}
	if ( mp == 0 ) return FALSE;
	tk_dly_tsk(200);			/* the program waits on it by now */
	panels_had(had);
	if ( !panel_row(mp, row, 9000000000ULL) ) return FALSE;
	if ( sub == NULL ) return TRUE;
	/* a row with a list under it: the list opens at once on the click */
	for ( i = 0; i < 30 && cp == 0; i++ ) {
		cp = panel_new(had);
		if ( cp == 0 ) tk_dly_tsk(100);
	}
	if ( cp == 0 ) return FALSE;
	return panel_row(cp, sub, 9500000000ULL);
}

LOCAL INT refs_of( CONST TS_UUID *u )
{
	T_OBREF	r;

	return ( ob_ref_obj(u, &r) >= E_OK ) ? r.refcnt : -1;
}

LOCAL void test_figcopy( void )
{
	CONST char	*jy = "{\"name\":\"KT新版の元\",\"applist\":{\"basic-text-editor\":{\"name\":\"x\",\"defaultOpen\":true}}}";
	CONST char	*xy = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>新版の元</p></document></tad>\n";
	CONST char	*jf = "{\"name\":\"KT新版の図形\",\"applist\":{\"basic-figure-editor\":{\"name\":\"x\",\"defaultOpen\":true}},"
			      "\"window\":{\"pos\":{\"x\":360,\"y\":300},\"width\":420,\"height\":300}}";
	CONST DTPROG	*p;
	DTPROG		*q = NULL;
	T_VOBJ		*v = NULL;
	TS_UUID		y, fig, cp, list[8], fwin;
	T_OBCRE		c;
	T_OBREF		r;
	UD		pos;
	UB		*x;
	SZ		asz = 0, len = 0;
	INT		rec, fwid = -1, i, nl;
	char		*fx = NULL, iy[40];
	BOOL		att = FALSE, have_y = FALSE, have_f = FALSE, have_cp = FALSE;
	ID		key;

	if ( !up ) KT_SKIP("no desktop");
	p = dt_prog_find((CONST UB *)"basic-figure-editor");
	if ( p == NULL ) KT_SKIP("no figure editor");
	if ( ob_att_vol(UNP_FAT, TSFS_STORE_FAT) < E_OK ) KT_SKIP("no FAT store");
	att = TRUE;
	fx = (char *)Kmalloc(1024);
	q = (DTPROG *)Kmalloc(sizeof(DTPROG));
	v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	KT_ASSERT(fx != NULL && q != NULL && v != NULL);
	if ( fx == NULL || q == NULL || v == NULL ) goto out;

	/* Y, and the figure of one link to it: the store does not count it, so it is counted here */
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)jy;
	c.jsonsz = s_len(jy);
	c.vol = UNP_FAT;
	KT_ASSERT_ER(ob_cre_obj(&c, &y), E_OK);
	have_y = TRUE;
	key = ob_opn_obj(&y, OB_OP_ALL);
	KT_ASSERT(key > 0);
	if ( key > 0 ) {
		rec = -1;
		KT_ASSERT_ER(ob_apd_rec(key, OB_RT_TAD, 0, &rec), E_OK);
		KT_ASSERT_ER(ob_wri_rec(key, rec, 0, xy, s_len(xy), &asz), E_OK);
		ob_cls_obj(key);
	}
	ts_uuid_to_str(&y, iy, sizeof(iy));
	tm_sprintf((UB *)fx, (UB *)"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
		   "<link id=\"%s_0.xtad\" vobjid=\"01a0d8c4-0000-7000-8000-00000000fc01\" vobjleft=\"%d\" vobjtop=\"%d\""
		   " vobjright=\"%d\" vobjbottom=\"%d\" height=\"25\" chsz=\"14\" zIndex=\"1\"/></figure></tad>\n",
		   iy, FC_LEFT, FC_TOP, FC_LEFT + L_W, FC_TOP + L_H);
	c.json = (CONST UB *)jf;
	c.jsonsz = s_len(jf);
	KT_ASSERT_ER(ob_cre_obj(&c, &fig), E_OK);
	have_f = TRUE;
	key = ob_opn_obj(&fig, OB_OP_ALL);
	KT_ASSERT(key > 0);
	if ( key > 0 ) {
		rec = -1;
		KT_ASSERT_ER(ob_apd_rec(key, OB_RT_TAD, 0, &rec), E_OK);
		KT_ASSERT_ER(ob_wri_rec(key, rec, 0, fx, s_len(fx), &asz), E_OK);
		ob_cls_obj(key);
	}
	KT_ASSERT_ER(ob_lnk_obj(&y), E_OK);
	KT_ASSERT(ob_ref_obj(&fig, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) == 0);
	KT_ASSERT_EQ(refs_of(&y), 1);

	/* opened with 基本図形編集 as a process, whatever its program object says */
	pos = log_now();
	*q = *p;
	q->builtin = FALSE;
	knl_memset(v, 0, sizeof(*v));
	v->target = fig;
	v->recno = -1;
	KT_ASSERT_ER(dt_prog_run(NULL, q, v), E_OK);
	{
		char	line[96];

		line[0] = 0;
		KT_ASSERT(wait_for(pos, "figure: opened KT新版の図形 ", 100, line, sizeof(line)));
		KT_ASSERT(find((CONST UB *)line, s_len(line), "links 1 autoref 0", 0) >= 0);
	}
	for ( i = 0; i < 30 && fwid <= 0; i++ ) {
		fwid = window_showing(&fig);
		if ( fwid <= 0 ) tk_dly_tsk(100);
	}
	KT_ASSERT(fwid > 0);
	if ( fwid <= 0 ) goto out;
	tk_dly_tsk(500);

	/* 実身操作 / 新版作成 on the link, then saved with Ctrl+S */
	pos = log_now();
	KT_ASSERT(menu_pick(fwid, FC_LEFT + 60, FC_TOP + L_H / 2, "実身操作", "新版作成"));
	KT_ASSERT(wait_for(pos, "figure: chosen real.newversion", 50, NULL, 0));
	KT_ASSERT(wait_for(pos, "figure: new version", 100, NULL, 0));
	pos = log_now();
	{
		T_WMEV	ev;

		knl_memset(&ev, 0, sizeof(ev));
		ev.type = HID_EV_KEY_DOWN;
		ev.wid = fwid;
		ev.code = 0x16;			/* S */
		ev.mods = HID_MOD_LCTRL;
		knl_wmobj_event(&ev);
	}
	KT_ASSERT(wait_for(pos, "figure: saved (0)", 100, NULL, 0));

	/* the copy, the link of the record that is not Y's */
	x = knl_obj_record(&fig, 0, &len);
	KT_ASSERT(x != NULL);
	nl = ( x != NULL ) ? knl_obj_links(x, len, list, 8) : 0;
	if ( x != NULL ) Kfree(x);
	KT_ASSERT_EQ(nl, 2);
	for ( i = 0; i < nl && i < 8; i++ ) {
		if ( ts_uuid_cmp(&list[i], &y) != 0 ) {
			cp = list[i];
			have_cp = TRUE;
		}
	}
	KT_ASSERT(have_cp);
	if ( have_cp ) {
		tm_printf((UB *)"  the copy: refcnt %d, the original's target %d\n", refs_of(&cp), refs_of(&y));
		KT_ASSERT_EQ(refs_of(&cp), 1);		/* the figure's link to it */
	}
	KT_ASSERT_EQ(refs_of(&y), 1);			/* the figure's link to it, as before */

out:
	if ( fwid > 0 ) {
		pos = log_now();
		if ( window_named("KT新版の図形", &fwin) > 0 ) (void)ob_del_obj(&fwin);
		(void)wait_for(pos, "figure: closed", 50, NULL, 0);
	}
	tk_dly_tsk(300);
	if ( have_cp ) {
		x = knl_obj_record(&cp, 0, &len);
		nl = ( x != NULL ) ? knl_obj_links(x, len, list, 8) : 0;
		for ( i = 0; i < nl && i < 8; i++ ) (void)ob_unl_obj(&list[i]);
		if ( x != NULL ) Kfree(x);
		(void)ob_del_obj(&cp);
	}
	if ( have_f ) (void)ob_del_obj(&fig);
	if ( have_y ) (void)ob_del_obj(&y);
	if ( att ) KT_ASSERT_ER(ob_det_vol(UNP_FAT), E_OK);
	if ( fx != NULL ) Kfree(fx);
	if ( q != NULL ) Kfree(q);
	if ( v != NULL ) {
		tad_vobj_clear(v);
		Kfree(v);
	}
	wm_update();
}

EXPORT void ktest_drop( void )
{
	logb = (UB *)Kmalloc(LOG_MAX);
	if ( logb == NULL ) return;
	/* the objects made here are the person's, as the desktop makes them (design 8.7.4) */
	knl_ob_make_for_person(TRUE);
	KT_RUN(test_setup);
	KT_RUN(test_xfconv);
	KT_RUN(test_backup);
	KT_RUN(test_grant);
	KT_RUN(test_place);
	KT_RUN(test_unpack);
	KT_RUN(test_unpack_fat);
	KT_RUN(test_unpack_fat_doc);
	KT_RUN(test_figtext);
	KT_RUN(test_figlink);
	KT_RUN(test_figcopy);
	if ( up ) {
		dt_quit();
		up = FALSE;
	}
	if ( made ) {
		(void)ob_del_obj(&cab);
		while ( nback > 0 ) (void)ob_del_obj(&back[--nback]);
		(void)ob_del_obj(&txa);
		(void)ob_del_obj(&txb);
		made = FALSE;
	}
	wm_update();
	knl_ob_make_for_person(FALSE);
	Kfree(logb);
	logb = NULL;
}
