/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dtuitest.c
 *	Driving the desktop from outside, for the tests of what it shows
 *	(make DESKTOP=1 UITEST=1; tools/ui_run.py). The same lines come over
 *	the network in make TESTAGENT=1 (dttagent.c), one line done at a time
 *	whichever way it came.
 *
 *	A task reads lines from the second serial port (serb) and does
 *	what each says, answering "ok ..." or "err ..." on the console,
 *	each line marked "@ut ", when it is done, so that the one driving it goes on at once rather
 *	than waiting a fixed time. What it puts in goes in as the keyboard
 *	and the pointer would give it, written to the input object 入力
 *	(OB_IN_EVENTS) with a key kept open, at the place asked for, in one
 *	step. The lines:
 *
 *	  ready			answered once the desktop is up
 *	  move X Y		the pointer to X,Y
 *	  down [B] / up [B]	a button (0 the first, 1 the second) pressed, let go
 *	  click X Y [B]		there, pressed and let go at once
 *	  dclick X Y		two clicks, as close as a double press
 *	  hold X Y [B]		there, pressed and held (a menu opened and kept)
 *	  drag X1 Y1 X2 Y2 [B]	pressed at one place, carried in steps, let go at the other
 *	  key CODE [MODS]	a key by its usage code (hex), with the modifiers (hex)
 *	  text STRING		letters, digits and . - / : typed one after another
 *	  wheel N		the wheel turned N notches (up is positive)
 *	  open UUID		the object opened, as a double press on a link to it opens it
 *	  info UUID|big|bigN	管理情報 of the object opened over the first window
 *	  mktacl NEEDS		a TACL script made the large object made last (make_tacl)
 *	  run PATH [N ...]	the program file started as a process, the numbers (up
 *				to eight) its start-up argument: "ok PID"
 *	  runarg UUID TEXT	the program of the program object UUID started by the
 *				desktop with TEXT ("\n" a new line) as its start-up
 *				argument: "ok started", or "ok shown" when its window
 *				was up already and only brought to the front
 *	  win TITLE		the window whose band says TITLE: "ok L T R B" of its outside
 *	  wins			every window shown, nearest first: "ok N" then one line each
 *	  front TAG T1|T2|...	the windows shown whose bands say T1, T2, ... are the
 *				nearest ones, in that order: "ok TAG: in front"
 *	  hidden TAG T		no window shown says T: "ok TAG: hidden"; both are
 *				looked at again for up to two seconds while the screen settles,
 *				and the TAG lets a test expect each answer apart
 *	  accpos ID		where the program of the id stands among the
 *				accessories, of how many, and + when 小物 lists it
 *	  progrm UUID		the program taken out as 削除 does, without the panel
 *	  proginst UUID		the object installed or registered as a drop on
 *				the list does, without the panel
 *	  proginstq UUID	the same to replace what is there, for a process
 *				with no rights, answered at once: the password's
 *				panel is then up, and progres tells what came of it
 *	  progres		"ok -1" while that goes on, then its error code
 *	  adminpanels		how many of the administrator's panels have been shown
 *	  mkpkg			a small package (.tpk) of one accessory, as an object
 *				of a fixed UUID (UT_PKG), made if not there
 *	  mktree		a small package of a tree ("kind": "tree", ut-tree
 *				1.0-1: a box and a file in it), as an object of a fixed
 *				UUID (UT_TREE_PKG), made if not there
 *	  refs UUID		the object's count of references, -1 when it has gone
 *	  mkjunk [perm]		a document of the person's that nothing links to, with
 *				perm one that may not be deleted (OB_A_PERM): "ok UUID"
 *	  emurom		the ROMs of the tests of BeFC and BeSFC, objects of the
 *				fixed UUIDs of a test (UT_ROM_NES, UT_ROM_SFC), made if not there
 *	  emuromx UUID NAME KB COPIER TYPE MAP  a ROM of BeSFC's of the shape of a real
 *				cartridge (type and map byte in hex), MAP 0: bytes that are no ROM
 *	  wait MS		nothing for so long, and then the answer
 *	  idle			the input taken and the screen made up (a short wait)
 *	  lag MS		the pointer moved to and fro for MS ms: "ok WORST MOVES LATE",
 *				the longest the screen took to show a move (ms), the moves,
 *				and how many took longer than LAG_LATE_MS
 *	  look NUM VALUE	an entry of the look table set (LK_ROUND and the like)
 *				and the screen built again
 *	  stat			what was built and sent since the last stat: "ok BUILDS PARTS
 *				KPX_BUILT MOVES MOVES_BUILT RECTS_SENT KPX_SENT", the pointer's
 *				moves and how many of them came with something built
 *	  pnstat		since the last pnstat: "ok DRAWS TORN", the panels drawn
 *				whole and the builds that read the windows while one was drawn
 *	  lkstat		since the last lkstat: "ok N US MAX CPN CPUS CPMAX INN INUS
 *				INMAX QUEUED DROPPED", the takings of the window manager's lock
 *				that had to wait, the microseconds they waited and the longest
 *				(µs), for every task, for those behind the compositor and for
 *				the input's task; and the inputs put in the desktop's queue and
 *				dropped with it full
 *	  dtpanel [MS]		a question of the desktop's own (dt_confirm_timed) up over
 *				its first window for MS ms (5000), answered once it is up:
 *				the desktop then waits in a loop of its own for the panel
 *	  stall / unstall	the desktop's loop stopped where the tests stop it, answered
 *				once it is seen stopped; and let go on. The programs' windows
 *				go on taking their input meanwhile
 *	  wifitest		on a machine with no Wi-Fi card, the Wi-Fi manager's card
 *				for the tests (a build with the Wi-Fi): wlan0 with a scan's
 *				networks, its saved networks changed as on a card
 *	  xml TEXT		a line of xmlTAD kept, after the lines kept before it
 *	  focus TAG TITLE [S]	the window of that title has the keys (asked again for up
 *				to S seconds, two)
 *	  menu TAG open|closed [S]  a menu a program opened is up, or gone: "ok TAG:
 *				menu open" (asked again for up to S seconds, five)
 *	  xmlopen TITLE		the xmlTAD kept, a figure, made a new object named TITLE
 *				and opened with 仮身一覧 in a window at 100,60, 500 by 400,
 *				and forgotten; a document is refused
 *	  xmlbig		the xmlTAD kept written as record 0 of the large object made
 *				last (mkbig), and forgotten: a text of the test's own made an
 *				object, for the programs that open it. In it
 *				ffffffff-ffff-ffff-ffff-ffffffffffff stands for that object
 *				and eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee for the one made
 *				before it (big1): a link to itself, or to another made for
 *				the test
 *	  mkbig doc|fig|calc N [M [T [V]]]
 *				a large object for the tests of size, a copy of the
 *				template of its kind with record 0 made here: a text of N
 *				paragraphs, a figure of N rectangles and lines of M points
 *				and T pieces of text (ABC, 120 by 40, from 100 across and
 *				120 below the lines, 150 apart; with V 1 written down the
 *				line, 縦書き, in boxes 40 by 120), or a sheet of N rows and M
 *				columns: "ok UUID BYTES"
 *	  sum [show] [anon] [link] [keys] [res NAME] UUID|big|bigN
 *				record 0 of the object: "ok BYTES HASH" (FNV-1a, 64 bits);
 *				with show, said on the console too, 200 bytes a line ("rec: ");
 *				with anon, every UUID written in it counted as noughts (what
 *				is the same but for identities made new); with link, the
 *				record of the object its last link points at instead, its
 *				name after the hash; with res, the resource NAME beside the
 *				records instead ("_0_1.png", a picture the canvas painted);
 *				with keys, the stored record 0 of the object the window with
 *				the keys shows, and with keys link the stored record 0 of the
 *				object its last link points at. bigN is the large object
 *				made N before the last (1 to 7), wherever big is taken
 *	  objects [new]		how many objects the volumes keep: "ok N"; with new, how
 *				many more there are than at the last objects without it
 *	  paper [UUID|big|bigN]	the paper the object's metadata keeps: "ok RRGGBB", or
 *				"ok none" when it keeps none
 *	  ftdef			the palettes of the 道具パネル laid out as panels of a data
 *				box, said on the console ("ftdef: "): what the data box of
 *				基本図形編集 (SYSDEF_BOX_FIG) holds for the process's palettes
 *	  pfig UUID|big		the object opened with 基本図形編集, whatever program its
 *				applist names
 *	  pdoc UUID|big		the same with 基本文章編集
 *	  pcab UUID|big		the same with 仮身一覧
 *	  linkbig X Y		a link to the large object made last dropped on the window
 *				at X, Y of the screen, its corner there, as a link carried
 *				there is
 *	  linkpath PATH X Y	the same for the object a path of the object world names
 *	  nwin TITLE		how many windows say TITLE (spaces and all): "ok N"
 *	  mark			the time from which the next two count
 *	  waitwin TITLE [S]	a window that says TITLE (spaces and all) shown, looked for up to S seconds
 *				(60): "ok MS" since the mark
 *	  proginstf UUID	proginst replacing what is there whatever its version
 *	  fileobj PATH		an object holding the file as record 1, as the test
 *				agent's put makes one: "ok UUID", kept as the one put last
 *	  lastput		"ok UUID" of the object put (or made by fileobj) last
 *	  rmobj UUID		the object taken away: "ok ERCODE"
 *	  bksave ROOT PARENT [EXCL ...]  バックアップ saves ROOT, its link in PARENT
 *				kept, as volume objects in the first cabinet, EXCL left
 *				out: "ok started", then "backup: saved" on the console
 *	  bkrest VOLUME CABINET	バックアップ restores the backup the object VOLUME holds,
 *				the root back where it was linked from, else in CABINET:
 *				"ok started", then "backup: restored" on the console
 *	  sysup UUID [force]	the package of the system object put on, step by step by
 *				the desktop's loop as the panel of システム環境設定 has it:
 *				"ok" and starting again finishes it; "err sysup N"
 *	  sync [S]		the desktop's own task come round its loop and found no
 *				input left (all that was put in before taken and done),
 *				waited for up to S seconds (60): "ok MS" since the mark
 *	  kanji [S]		the かな漢字変換 engine (mozc) up, waited for up to S seconds
 *				(60): "ok MS" since the mark; "err no kanji" when it is not
 *				there or did not come up. It starts behind the desktop and
 *				may be up before the machine was kept, which a console line
 *				of a later run cannot tell
 *	  sysnote LEVEL KEY TITLE  a system notice for every person logged in, as a
 *				driver gives one (knl_sys_note, SN_INFO 0 to SN_ERROR 2),
 *				its text a fixed line: "ok"
 *	  sysnoteo UUID LEVEL KEY TITLE  the same about the object UUID, which its
 *				〈開く〉 opens
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/hid.h>
#include <ts/ser.h>
#include <ts/wm.h>
#include <ts/disp.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/dtreq.h>
#include <ts/sysdef.h>
#include <ts/proc.h>
#include <ts/om.h>
#include <ts/fs.h>
#include <ts/lockup.h>
#include <ts/figtool.h>
#include <ts/kconv.h>
#include <ts/sysnote.h>
#include "desktop.h"

#ifdef USE_UITEST
#include "../befc/emu_rom.h"
#include "../backup/bk_arg.h"

IMPORT void knl_wifi_test_card( void ) __attribute__((weak));	/* device/net/wifi/wifi.c, with the Wi-Fi */

#define UT_LINE		256
#define UT_STEPS	12		/* moves a drag is made of */
#define UT_GAP_MS	15		/* between the pieces of one action */
#define UT_DCLICK_MS	60		/* between the two presses of a double click */

LOCAL ID	ut_dd = 0;

/* The large object made last: what "open big" and "sum" with no object take */
LOCAL TS_UUID	ut_big;
LOCAL BOOL	ut_big_have = FALSE;
#define UT_BIG_BACK	7
LOCAL TS_UUID	ut_big_was[UT_BIG_BACK];	/* the ones made before it, the newest first */
LOCAL INT	ut_big_nwas = 0;
LOCAL INT	ut_objects = 0;			/* how many objects there were at the last "objects" */
LOCAL volatile INT ut_sync = 0;		/* 1 asked, 3 seen by the loop, 2 no input left after that */
LOCAL void	panel_poll( void );
LOCAL INT	ut_x = 0, ut_y = 0;
LOCAL UINT	ut_held = 0;		/* the modifiers of the keys held by keydown, put on the pointer's events too */

/*
 * An answer goes out on the console, each line marked "@ut ", which the
 * runner reads from the console's log: the console reaches the host
 * however busy the machine is.
 */
LOCAL char	ut_out[UT_LINE + 8];
LOCAL INT	ut_outn = 0;
LOCAL void	(*ut_sink)( CONST char *answer ) = NULL;	/* who else is told (dttagent.c) */

/* Gathered into whole lines, each written at once so that what other tasks print cannot come between */
LOCAL void say( CONST char *s )
{
	for ( ; *s != 0; s++ ) {
		if ( ut_outn == 0 ) {
			ut_out[0] = '@';  ut_out[1] = 'u';  ut_out[2] = 't';  ut_out[3] = ' ';
			ut_outn = 4;
		}
		if ( ut_outn < UT_LINE + 6 ) ut_out[ut_outn++] = *s;
		if ( *s == '\n' ) {
			ut_out[ut_outn] = 0;
			tm_putstring((UB *)ut_out);
			if ( ut_sink != NULL ) ut_sink(ut_out + 4);
			ut_outn = 0;
		}
	}
}

/*
 * A ROM of the tests, as an object: record 0 a word on what it is, record
 * 1 the ROM, as a game's object has it
 */
#define UT_PKG		"01a0d8c4-5500-7f03-8b12-3c4d5e6f7b72"
#define UT_PKG_PROG	"01a0d8c4-5500-7f04-8b12-3c4d5e6f7b73"
#define UT_TREE_PKG	"01a0d8c4-5500-7f05-8b12-3c4d5e6f7b74"
#define UT_TREE_TOP	"01a0d8c4-5d70-7f20-8b12-3c4d5e6f7e01"
#define UT_TREE_TXT	"01a0d8c4-5d70-7f20-8b12-3c4d5e6f7e02"
#if defined(_X64_)
#define UT_TREE_ARCH	"x86_64"
#else
#define UT_TREE_ARCH	"aarch64"
#endif
#define UT_NO_RIGHTS	9999		/* a process that does not exist has no rights */
#define UT_ROM_NES	"01a0d8c4-5500-7f01-8b12-3c4d5e6f7b70"
#define UT_ROM_SFC	"01a0d8c4-5501-7f01-8b12-3c4d5e6f7b71"

/*
 * An object of the given UUID holding the ROM in a record of its own, made
 * if not there. It is the person's, as a game the person keeps is: an
 * emulator given its link from a process's window (a figure) acts on it
 * with its own rights, and writes the states it keeps into it. The
 * protection is given, since an object made with a UUID of its own is the
 * system's otherwise.
 */
LOCAL ER ut_rom_store( CONST char *id, CONST char *json, CONST UB *rom, SZ n )
{
	CONST T_OBCRD	*pc = knl_ses_crd(knl_ses_of(0));
	T_OBCRE	c;
	T_OBPRT	prt;
	TS_UUID	u, got;
	INT	recno = -1;
	SZ	asz = 0;
	ID	key;
	ER	er;
	static CONST char	note[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>test</p></document></tad>";

	(void)ts_str_to_uuid(id, &u);
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key > 0 ) {
		(void)ob_cls_obj(key);
		return E_OK;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.uuid = u;
	c.json = (CONST UB *)json;
	c.jsonsz = (SZ)knl_strlen(json);
	knl_memset(&prt, 0, sizeof(prt));
	prt.mode = 0644;
	if ( pc != NULL ) {
		prt.owner = pc->user;
		if ( pc->ngrp > 0 ) prt.group = pc->grp[0];
	}
	c.prt = &prt;
	er = ob_cre_obj(&c, &got);
	if ( er >= E_OK ) {
		key = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
		er = ( key > 0 ) ? E_OK : (ER)key;
		if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_TAD, 0, &recno);
		if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, note, (SZ)( sizeof(note) - 1 ), &asz);
		if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_SYSDATA, 0, &recno);
		if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, rom, n, &asz);
		if ( key > 0 ) (void)ob_cls_obj(key);
	}
	return er;
}

LOCAL ER ut_rom_make( CONST char *id, CONST char *json, BOOL sfc )
{
	UB	*rom = (UB *)Kmalloc(EMU_ROM_MAX);
	INT	n, i;
	ER	er;

	if ( rom == NULL ) return E_NOMEM;
	for ( i = 0; i < EMU_ROM_MAX; i++ ) rom[i] = 0xea;
	n = sfc ? emu_rom_sfc(rom) : emu_rom_nes(rom);
	er = ut_rom_store(id, json, rom, n);
	Kfree(rom);
	return er;
}

LOCAL void ut_emurom( void );
LOCAL void ut_emuromx( CONST char *s );
LOCAL CONST char *skip( CONST char *s );
LOCAL BOOL num( CONST char **p, INT *v, BOOL hex );

LOCAL ID	ut_in_key = 0;		/* 入力, opened once to put events in */

/* One event put in, as a keyboard or the pointer would have reported it */
LOCAL void inject( CONST T_HIDEV *e )
{
	if ( ut_in_key <= 0 ) {
		ut_in_key = ob_opn_obj(&ob_uuid_input, OB_OP_WRITE | OB_OP_EXEC);
		if ( ut_in_key <= 0 ) {
			ut_in_key = 0;
			return;
		}
	}
	(void)ob_wri_rec(ut_in_key, OB_IN_EVENTS, 0, e, sizeof(*e), NULL);
}

LOCAL void ut_emurom( void )
{
	static CONST char	jn[] = "{\"name\":\"試験ROM(FC)\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}";
	static CONST char	js[] = "{\"name\":\"試験ROM(SFC)\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}";
	ER	a = ut_rom_make(UT_ROM_NES, jn, FALSE), b = ut_rom_make(UT_ROM_SFC, js, TRUE);
	char	t[48];

	(void)tm_sprintf((UB *)t, (UB *)"ok %d %d\n", (INT)a, (INT)b);
	say(t);
}

/*
 * A ROM of BeSFC's in the shape of a real cartridge, or (a map of 0) bytes that are
 * no ROM: emuromx UUID NAME KB COPIER TYPE MAP
 */
LOCAL void ut_emuromx( CONST char *s )
{
	static char	id[40], name[32], js[256];
	INT		kb = 0, cp = 0, type = 0, map = 0, i;
	UB		*rom;
	long		n;
	ER		er = E_PAR;

	s = skip(s);
	for ( i = 0; i < 36 && *s != 0 && *s != ' '; i++ ) id[i] = *s++;
	id[i] = 0;
	s = skip(s);
	for ( i = 0; i < 31 && *s != 0 && *s != ' '; i++ ) name[i] = *s++;
	name[i] = 0;
	if ( num(&s, &kb, FALSE) && num(&s, &cp, FALSE) && num(&s, &type, TRUE) && num(&s, &map, TRUE) && kb > 0 ) {
		rom = (UB *)Kmalloc((SZ)kb * 1024 + 512);
		er = E_NOMEM;
		if ( rom != NULL ) {
			if ( map != 0 ) {
				n = emu_rom_sfc_shape(rom, (long)kb * 1024, cp, type, map);
			} else {
				n = (long)kb * 1024;
				for ( i = 0; i < n; i++ ) rom[i] = (UB)( 'a' + i % 26 );
			}
			(void)tm_sprintf((UB *)js, (UB *)"{\"name\":\"%s\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}", name);
			er = ut_rom_store(id, js, rom, (SZ)n);
			Kfree(rom);
		}
	}
	(void)tm_sprintf((UB *)js, (UB *)"ok %d\n", (INT)er);
	say(js);
}

/* A program taken out or put in by the desktop's own loop (dt_uitest_poll), as the requests are */
LOCAL volatile INT	ut_prog_state = 0;	/* 1 asked, 2 done */
LOCAL INT		ut_prog_what;
LOCAL TS_UUID		ut_prog_u;
LOCAL ER		ut_prog_er;
LOCAL BOOL		ut_prog_force = FALSE;
LOCAL ID		ut_prog_pid = 0;

LOCAL void prog_ask( CONST char *us, INT what )
{
	char	t[48];
	INT	tries;

	if ( ts_str_to_uuid(us, &ut_prog_u) < E_OK ) {
		say("err no uuid\n");
		return;
	}
	if ( what == 2 ) {
		(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", om_store_refs(&ut_prog_u));
		say(t);
		return;
	}
	ut_prog_what = what;
	ut_prog_force = (BOOL)( what == 3 || what == 4 );
	ut_prog_pid = ( what == 3 ) ? UT_NO_RIGHTS : 0;
	ut_prog_state = 1;
	if ( what == 3 ) {
		say("ok\n");
		return;
	}
	for ( tries = 0; tries < 12000 && ut_prog_state != 2; tries++ ) {
		tk_dly_tsk(50);
	}
	(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", (INT)ut_prog_er);
	say(t);
	ut_prog_state = 0;
}

/*
 * The system's package put on by the desktop's loop, a step each time
 * round, so that the screen stays alive through what takes minutes
 */
LOCAL volatile INT	ut_su_state = 0;	/* 1 asked, 3 going, 2 done */
LOCAL TS_UUID		ut_su_u;
LOCAL BOOL		ut_su_force = FALSE;
LOCAL ER		ut_su_er;
LOCAL INT		ut_su_total = 0;

LOCAL void sysup_poll( void )
{
	INT	done = 0, total = 0;

	if ( ut_su_state == 1 ) {
		ut_su_state = 3;
		ut_su_er = dt_sysup_begin(&ut_su_u, ut_su_force, 0, &ut_su_total);
		if ( ut_su_er < E_OK || ut_su_total <= 0 ) {
			ut_su_state = 2;
		}
	} else if ( ut_su_state == 3 ) {
		ut_su_er = dt_sysup_step(0, &done, &total);
		if ( ut_su_er < E_OK || done >= total ) {
			ut_su_state = 2;
		}
	}
}

LOCAL void sysup_ask( CONST char *s )
{
	char	t[32];
	INT	k;

	if ( ts_str_to_uuid(s, &ut_su_u) < E_OK ) {
		say("err no uuid\n");
		return;
	}
	for ( k = 0; s[k] != 0 && s[k] != ' '; k++ ) ;
	ut_su_force = (BOOL)( s[k] == ' ' );
	ut_su_state = 1;
	while ( ut_su_state != 2 ) {
		tk_dly_tsk(100);
	}
	ut_su_state = 0;
	if ( ut_su_er < E_OK ) {
		(void)tm_sprintf((UB *)t, (UB *)"err sysup %d\n", (INT)ut_su_er);
		say(t);
	} else {
		say("ok\n");
	}
}

LOCAL void progres_say( void )
{
	char	t[32];

	(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", ( ut_prog_state == 2 ) ? (INT)ut_prog_er : -1);
	say(t);
}

LOCAL void adminpanels_say( void )
{
	char	t[32];

	(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", dt_admin_panels());
	say(t);
}

/* One entry of a package: its name, where its bytes are, how many, and the record's type */
LOCAL void pk_entry( UB *d, CONST char *name, UW off, UW size, UW rt )
{
	INT	i;

	knl_memset(d, 0, 64);
	for ( i = 0; name[i] != 0; i++ ) d[i] = (UB)name[i];
	for ( i = 0; i < 4; i++ ) {
		d[48 + i] = (UB)( off >> ( 8 * i ) );
		d[52 + i] = (UB)( size >> ( 8 * i ) );
		d[56 + i] = (UB)( rt >> ( 8 * i ) );
	}
}

LOCAL void mkpkg_say( void )
{
	static CONST char	pk[] = "{\"format\":1,\"program\":\"" UT_PKG_PROG "\",\"id\":\"ut-acc\",\"name\":\"UT小物\",\"version\":\"R1.000\",\"objects\":[]}";
	static CONST char	pm[] = "{\"name\":\"UT小物\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":0,\"editable\":false,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"program\":{\"id\":\"ut-acc\",\"kind\":\"accessory\",\"name\":\"UT小物\",\"version\":\"R1.000\",\"menu\":true,\"builtin\":false,\"base\":[]}}}";
	static CONST char	note[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>test</p></document></tad>";
	static CONST char	om[] = "{\"name\":\"UT小物のパッケージ\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}";
	UW	pl = (UW)knl_strlen(pk), ml = (UW)knl_strlen(pm), off = 16 + 2 * 64, all = off + pl + ml;
	UB	*b = (UB *)Kcalloc(1, (SZ)all);
	T_OBCRE	c;
	TS_UUID	u, got;
	T_OBREF	r;
	ER	er;
	char	t[32];

	(void)ts_str_to_uuid(UT_PKG, &u);
	if ( b == NULL ) {
		say("err no memory\n");
		return;
	}
	if ( ob_ref_obj(&u, &r) >= E_OK ) {
		Kfree(b);
		say("ok 0\n");
		return;
	}
	b[0] = 'T';  b[1] = 'S';  b[2] = 'P';  b[3] = 'K';
	b[4] = 1;
	b[6] = 2;
	pk_entry(b + 16, "package.json", off, pl, 15);
	pk_entry(b + 16 + 64, UT_PKG_PROG ".json", off + pl, ml, 15);
	knl_memcpy(b + off, pk, pl);
	knl_memcpy(b + off + pl, pm, ml);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.uuid = u;
	c.json = (CONST UB *)om;
	c.jsonsz = (SZ)knl_strlen(om);
	er = ob_cre_obj(&c, &got);
	if ( er >= E_OK ) {
		(void)ob_lnk_obj(&u);
		er = om_obj_record_put(&u, 0, 1, 0, (CONST UB *)note, (SZ)knl_strlen(note));
		if ( er >= E_OK ) er = om_obj_record_put(&u, 1, 15, 0, b, (SZ)all);
	}
	Kfree(b);
	(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", (INT)er);
	say(t);
}

/* One entry of a package of a tree: as pk_entry, with the permission bits in the subtype */
LOCAL void pk_entry_mode( UB *d, CONST char *name, UW off, UW size, UW rt, UW mode )
{
	INT	i;

	pk_entry(d, name, off, size, rt);
	for ( i = 0; i < 4; i++ ) d[60 + i] = (UB)( mode >> ( 8 * i ) );
}

LOCAL void mktree_say( void )
{
	static CONST char	man[] = "{\"format\":1,\"kind\":\"tree\",\"id\":\"ut-tree\",\"name\":\"ut-tree\","
		"\"version\":\"1.0-1\",\"arch\":\"" UT_TREE_ARCH "\",\"top\":\"" UT_TREE_TOP "\","
		"\"files\":1,\"bytes\":6,\"objects\":[\"" UT_TREE_TXT "\",\"" UT_TREE_TOP "\"]}";
	static CONST char	fmeta[] = "{\"name\":\"hello\",\"refCount\":0,\"recordCount\":2,\"editable\":true,"
		"\"deletable\":true,\"readable\":true,\"applist\":{\"basic-text-editor\":{\"defaultOpen\":true}},"
		"\"tessronos\":{\"file\":{\"name\":\"hello.txt\",\"mediatype\":\"text/plain\",\"size\":6,"
		"\"source\":\"package\"}}}";
	static CONST char	frec0[] = "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"hello\"><document>"
		"<p>hello</p></document></tad>";
	static CONST char	fbin[] = "hello\n";
	static CONST char	tmeta[] = "{\"name\":\"ut-tree\",\"refCount\":0,\"recordCount\":2,\"editable\":true,"
		"\"deletable\":true,\"readable\":true,"
		"\"applist\":{\"virtual-object-list\":{\"name\":\"仮身一覧\",\"defaultOpen\":true}}}";
	static CONST char	trec0[] = "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"ut-tree\">\n<figure>\n"
		"<link id=\"" UT_TREE_TXT "_0.xtad\" vobjid=\"01a0d8c4-5d70-7f20-8b12-3c4d5e6f7e03\" vobjleft=\"8\""
		" vobjtop=\"8\" vobjright=\"120\" vobjbottom=\"28\" height=\"20\" chsz=\"14\" frcol=\"#000000\""
		" chcol=\"#000000\" tbcol=\"#ffffff\" bgcol=\"#ffffff\" pictdisp=\"true\" namedisp=\"true\""
		" framedisp=\"true\"/>\n</figure>\n</tad>\n";
	static CONST char	note[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>ut-tree.tpk</p></document></tad>";
	static CONST char	om[] = "{\"name\":\"ut-treeのパッケージ\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}";
	CONST char	*nm[7] = { "package.json", UT_TREE_TXT ".json", UT_TREE_TXT "_0.xtad", UT_TREE_TXT "_1.bin",
				   UT_TREE_TOP ".json", UT_TREE_TOP "_0.xtad", NULL };
	CONST char	*dt[6] = { man, fmeta, frec0, fbin, tmeta, trec0 };
	UW		rt[6] = { 15, 15, 1, 15, 15, 1 }, md[6] = { 0, 0644, 0, 0, 0755, 0 };
	UW		off = 16 + 6 * 64, all = off, at;
	UB		*b;
	T_OBCRE		c;
	TS_UUID		u, got;
	T_OBREF		r;
	INT		i;
	ER		er;
	char		t[32];

	for ( i = 0; i < 6; i++ ) all += (UW)knl_strlen(dt[i]);
	(void)ts_str_to_uuid(UT_TREE_PKG, &u);
	if ( ob_ref_obj(&u, &r) >= E_OK ) {
		say("ok 0\n");
		return;
	}
	b = (UB *)Kcalloc(1, (SZ)all);
	if ( b == NULL ) {
		say("err no memory\n");
		return;
	}
	b[0] = 'T';  b[1] = 'S';  b[2] = 'P';  b[3] = 'K';
	b[4] = 1;
	b[6] = 6;
	for ( i = 0, at = off; i < 6; i++ ) {
		UW	l = (UW)knl_strlen(dt[i]);

		pk_entry_mode(b + 16 + 64 * i, nm[i], at, l, rt[i], md[i]);
		knl_memcpy(b + at, dt[i], l);
		at += l;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.uuid = u;
	c.json = (CONST UB *)om;
	c.jsonsz = (SZ)knl_strlen(om);
	er = ob_cre_obj(&c, &got);
	if ( er >= E_OK ) {
		(void)ob_lnk_obj(&u);
		er = om_obj_record_put(&u, 0, 1, 0, (CONST UB *)note, (SZ)knl_strlen(note));
		if ( er >= E_OK ) er = om_obj_record_put(&u, 1, 15, 0, b, (SZ)all);
	}
	Kfree(b);
	(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", (INT)er);
	say(t);
}

LOCAL void accpos_say( CONST char *id )
{
	char	t[48];
	INT	n = 0, at;
	BOOL	show = FALSE;

	at = dt_acc_pos((CONST UB *)id, &n, &show);
	(void)tm_sprintf((UB *)t, (UB *)"ok %d %d %c\n", at, n, show ? '+' : '-');
	say(t);
}

LOCAL void ev( UINT type, UINT code, UINT mods )
{
	T_HIDEV	e;

	knl_memset(&e, 0, sizeof(e));
	e.type = type;
	e.code = code;
	e.mods = ( type == HID_EV_KEY_DOWN || type == HID_EV_KEY_UP ) ? mods : ( mods | ut_held );
	e.x = ut_x;
	e.y = ut_y;
	inject(&e);
}

LOCAL void move( INT x, INT y )
{
	ut_x = x;
	ut_y = y;
	ev(HID_EV_MOVE, 0, 0);
}

/* ---------------------------------------------------------------- the words of a line */

LOCAL CONST char *skip( CONST char *s )
{
	while ( *s == ' ' || *s == '\t' ) s++;
	return s;
}

/* A number, decimal or with 0x hex; FALSE when there is none */
LOCAL BOOL num( CONST char **p, INT *v, BOOL hex )
{
	CONST char	*s = skip(*p);
	INT		n = 0, sign = 1, d, any = 0;

	if ( *s == '-' ) {
		sign = -1;
		s++;
	}
	if ( s[0] == '0' && ( s[1] == 'x' || s[1] == 'X' ) ) {
		hex = TRUE;
		s += 2;
	}
	for ( ;; s++, any++ ) {
		if ( *s >= '0' && *s <= '9' ) d = *s - '0';
		else if ( hex && *s >= 'a' && *s <= 'f' ) d = *s - 'a' + 10;
		else if ( hex && *s >= 'A' && *s <= 'F' ) d = *s - 'A' + 10;
		else break;
		n = n * ( hex ? 16 : 10 ) + d;
	}
	*p = s;
	/* no number there: *v is left as it was, the default a word that may be left out keeps */
	if ( any > 0 ) *v = n * sign;
	return (BOOL)( any > 0 );
}

LOCAL BOOL word( CONST char **p, CONST char *w )
{
	CONST char	*s = skip(*p);
	INT		i;

	for ( i = 0; w[i] != 0; i++ ) {
		if ( s[i] != w[i] ) return FALSE;
	}
	if ( s[i] != 0 && s[i] != ' ' && s[i] != '\t' ) return FALSE;
	*p = s + i;
	return TRUE;
}

/* The usage code a letter, digit or sign is typed with, and whether with Shift */
LOCAL UINT usage_of( char c, BOOL *p_shift )
{
	*p_shift = FALSE;
	if ( c >= 'a' && c <= 'z' ) return 0x04 + (UINT)( c - 'a' );
	if ( c >= 'A' && c <= 'Z' ) { *p_shift = TRUE; return 0x04 + (UINT)( c - 'A' ); }
	if ( c >= '1' && c <= '9' ) return 0x1E + (UINT)( c - '1' );
	if ( c == '0' ) return 0x27;
	if ( c == ' ' ) return 0x2C;
	if ( c == '.' ) return 0x37;
	if ( c == '-' ) return 0x2D;
	if ( c == '/' ) return 0x38;
	if ( c == ':' ) return 0x34;		/* the Japanese keyboard's colon, unshifted */
	if ( c == ',' ) return 0x36;
	if ( c == ';' ) return 0x33;
	if ( c == '[' ) return 0x30;
	if ( c == ']' ) return 0x31;
	if ( c == '@' ) return 0x2F;
	if ( c == '^' ) return 0x2E;
	if ( c == '\\' ) return 0x87;		/* ろ: \ unshifted on the Japanese keyboard */
	{
		/* the signs over the digits and the other keys, shifted, as the Japanese keyboard has them */
		static CONST char	sh[] = "!\"#$%&'()";
		INT			i;

		for ( i = 0; sh[i] != 0; i++ ) {
			if ( c == sh[i] ) {
				*p_shift = TRUE;
				return 0x1E + (UINT)i;
			}
		}
	}
	*p_shift = TRUE;
	if ( c == '=' ) return 0x2D;
	if ( c == '+' ) return 0x33;
	if ( c == '*' ) return 0x34;
	if ( c == '<' ) return 0x36;
	if ( c == '>' ) return 0x37;
	if ( c == '?' ) return 0x38;
	if ( c == '{' ) return 0x30;
	if ( c == '}' ) return 0x31;
	if ( c == '_' ) return 0x87;
	*p_shift = FALSE;
	return 0;
}

/* ---------------------------------------------------------------- the windows */

LOCAL BOOL same_title( CONST char *a, CONST char *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && b[i] != 0; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return (BOOL)( a[i] == 0 && b[i] == 0 );
}

LOCAL void put_num( char *b, INT *n, INT v )
{
	char	t[12];
	INT	k = 0;

	if ( v < 0 ) {
		b[(*n)++] = '-';
		v = -v;
	}
	do {
		t[k++] = (char)( '0' + v % 10 );
		v /= 10;
	} while ( v > 0 );
	while ( k > 0 ) b[(*n)++] = t[--k];
}

LOCAL void say_rect( CONST char *head, INT wid, CONST char *tail )
{
	T_WMWIN	w;
	char	b[UT_LINE];
	INT	n = 0, i;

	if ( wm_ref(wid, &w) < E_OK ) {
		say("err no window\n");
		return;
	}
	for ( i = 0; head[i] != 0; i++ ) b[n++] = head[i];
	put_num(b, &n, w.outer.left);  b[n++] = ' ';
	put_num(b, &n, w.outer.top);   b[n++] = ' ';
	put_num(b, &n, w.outer.right); b[n++] = ' ';
	put_num(b, &n, w.outer.bottom);
	for ( i = 0; tail != NULL && tail[i] != 0 && n < UT_LINE - 2; i++ ) b[n++] = tail[i];
	b[n++] = '\n';
	b[n] = 0;
	say(b);
}

/*
 * The windows shown with a band, front first, however many there are:
 * the list asked for again into twice the room while it filled all it
 * was given. Freed by the caller (Kfree); NULL with *p_n 0 when there
 * is no memory.
 */
LOCAL INT *ut_windows( INT *p_n )
{
	INT	cap = 32, n;
	INT	*wids;

	for ( ;; ) {
		wids = (INT *)Kmalloc((SZ)cap * sizeof(INT));
		if ( wids == NULL ) {
			*p_n = 0;
			return NULL;
		}
		n = wm_list(wids, cap);
		if ( n < cap ) {
			*p_n = n;
			return wids;
		}
		Kfree(wids);
		cap *= 2;
	}
}

/* The first window shown with a band that says title, 0 when there is none */
LOCAL INT ut_named( CONST char *title )
{
	INT	n, i, got = 0;
	INT	*wids = ut_windows(&n);
	char	t[WM_TITLE_MAX];

	for ( i = 0; i < n && got == 0; i++ ) {
		if ( wm_title(wids[i], t, sizeof(t)) >= 0 && same_title(t, title) ) got = wids[i];
	}
	if ( wids != NULL ) Kfree(wids);
	return got;
}

/* The window of that name, looked for again for up to two seconds while it opens */
LOCAL void find_win( CONST char *title )
{
	INT	tries, wid;

	for ( tries = 0; tries < 20; tries++ ) {
		if ( ( wid = ut_named(title) ) > 0 ) {
			say_rect("ok ", wid, NULL);
			return;
		}
		tk_dly_tsk(100);
	}
	say("err no such window\n");
}

/* A word of a line, up to the next space, into w; FALSE when there is none */
LOCAL BOOL token( CONST char **p, char *w, INT max )
{
	CONST char	*s = skip(*p);
	INT		i = 0;

	while ( s[i] != 0 && s[i] != ' ' && s[i] != '\t' && i < max - 1 ) {
		w[i] = s[i];
		i++;
	}
	w[i] = 0;
	*p = s + i;
	return (BOOL)( i > 0 );
}

/*
 * Where the link to an object of that name stands in the window of that
 * name (a figure of links, as a 原紙箱 or a cabinet is), on the screen:
 * looked for over the work area, the box of the first one found. FALSE
 * when there is none.
 */
/*
 * The link to the object named name in the window titled title, where it
 * is on the screen: a program's window showing a figure (仮身一覧, the
 * 原紙箱, the first window) as its object's record 0 is stored, laid out
 * from its corner, unscrolled: what the program changed and has not
 * saved is not seen.
 */
LOCAL BOOL link_named( CONST char *title, CONST char *name, T_DPRECT *p_box )
{
	T_WMWIN		w;
	T_DPRECT	page, box;
	T_VOBJ		*v;
	T_TAD		*rec = NULL, *own = NULL;
	T_TVFIG		*fig = NULL, *made = NULL;
	TS_UUID		shown;
	UB		*nm;
	INT		wid = 0, tries, x, y, which, cw, ch, sx = 0, sy = 0;
	BOOL		found = FALSE;

	knl_memset(p_box, 0, sizeof(*p_box));
	for ( tries = 0; tries < 20 && ( wid = ut_named(title) ) <= 0; tries++ ) {
		tk_dly_tsk(100);
	}
	if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) {
		return FALSE;
	}
	cw = w.work.right - w.work.left;
	ch = w.work.bottom - w.work.top;
	if ( dt_win_of(wid) == NULL && wm_obj_shown(wid, &shown) ) {
		SZ	size = 0;
		UB	*xml = om_obj_record(&shown, 0, &size);

		if ( xml != NULL && tad_parse(xml, size, NULL, &own) >= E_OK && tv_fig(own, &made) >= E_OK ) {
			fig = made;
			rec = own;
		}
		if ( xml != NULL ) Kfree(xml);
		page.left = page.top = 0;
		page.right = cw;
		page.bottom = ch;
	}
	v = ( fig != NULL ) ? (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ)) : NULL;
	for ( y = 0; v != NULL && y < ch && !found; y += 4 ) {
		for ( x = 0; x < cw && !found; x += 8 ) {
			if ( tv_fig_at(fig, &page, sx, sy, rec, x, y, v, &box, &which) < E_OK ) {
				continue;
			}
			nm = om_store_name_dup(&v->target, NULL);	/* compared whole */
			if ( nm != NULL && nm[0] != 0 && same_title((CONST char *)nm, name) ) {
				p_box->left = w.work.left + box.left;
				p_box->top = w.work.top + box.top;
				p_box->right = w.work.left + box.right;
				p_box->bottom = w.work.top + box.bottom;
				found = TRUE;
			}
			if ( nm != NULL ) Kfree(nm);
		}
	}
	if ( v != NULL ) {
		tad_vobj_clear(v);
		Kfree(v);
	}
	if ( made != NULL ) tv_fig_free(made);
	if ( own != NULL ) tad_free(own);
	return found;
}

LOCAL void all_wins( void )
{
	INT	n, i, k = 0;
	INT	*wids = ut_windows(&n);
	char	b[16], t[WM_TITLE_MAX + 2];

	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, n);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
	for ( i = 0; i < n; i++ ) {
		t[0] = ' ';
		if ( wm_title(wids[i], t + 1, WM_TITLE_MAX) < 0 ) t[1] = 0;
		say_rect("", wids[i], t);
	}
	if ( wids != NULL ) Kfree(wids);
}

/* How many windows on the screen say the title: one object is open in one window */
LOCAL void count_wins( CONST char *title )
{
	INT	n, i, k = 0, c = 0;
	INT	*wids = ut_windows(&n);
	char	b[16], t[WM_TITLE_MAX];

	for ( i = 0; i < n; i++ ) {
		if ( wm_title(wids[i], t, sizeof(t)) >= 0 && same_title(t, title) ) c++;
	}
	if ( wids != NULL ) Kfree(wids);
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, c);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/*
 * The tag of a front or hidden line, and where what follows it begins:
 * FALSE when there is no tag
 */
LOCAL BOOL tag_of( CONST char **p, char *tag, INT max )
{
	CONST char	*s = skip(*p);
	INT		n = 0;

	while ( *s != 0 && *s != ' ' && *s != '\t' && n < max - 1 ) tag[n++] = *s++;
	tag[n] = 0;
	*p = skip(s);
	return (BOOL)( n > 0 );
}

LOCAL void say_tagged( CONST char *tag, CONST char *what )
{
	char	b[UT_LINE];
	INT	n = 0, i;

	b[n++] = 'o';  b[n++] = 'k';  b[n++] = ' ';
	for ( i = 0; tag[i] != 0 && n < UT_LINE - 40; i++ ) b[n++] = tag[i];
	b[n++] = ':';  b[n++] = ' ';
	for ( i = 0; what[i] != 0 && n < UT_LINE - 2; i++ ) b[n++] = what[i];
	b[n++] = '\n';
	b[n] = 0;
	say(b);
}

/* Whether the n names of 'names' (split by '|') are the first n windows of the list, in that order */
LOCAL BOOL front_is( CONST char *names )
{
	INT	n, i = 0, k;
	INT	*wids = ut_windows(&n);
	char	want[WM_TITLE_MAX], t[WM_TITLE_MAX];
	BOOL	yes = TRUE;

	while ( *names != 0 && yes ) {
		for ( k = 0; names[k] != 0 && names[k] != '|' && k < WM_TITLE_MAX - 1; k++ ) {
			want[k] = names[k];
		}
		want[k] = 0;
		names += k;
		if ( *names == '|' ) names++;
		if ( i >= n || wm_title(wids[i], t, sizeof(t)) < 0 || !same_title(t, want) ) {
			yes = FALSE;
		}
		i++;
	}
	if ( wids != NULL ) Kfree(wids);
	return (BOOL)( yes && i > 0 );
}

LOCAL BOOL shown_named( CONST char *title )
{
	return (BOOL)( ut_named(title) > 0 );
}

LOCAL void front_check( CONST char *s )
{
	char	tag[32];
	INT	tries;

	if ( !tag_of(&s, tag, sizeof(tag)) || *s == 0 ) {
		say("err front TAG T1|T2\n");
		return;
	}
	for ( tries = 0; tries < 20; tries++ ) {
		if ( front_is(s) ) {
			say_tagged(tag, "in front");
			return;
		}
		tk_dly_tsk(100);
	}
	say("err not in front\n");
}

/* Asked until the window of that title has the keys: a window of a program comes when it is ready */
LOCAL void focus_check( CONST char *s )
{
	char	tag[32], t[WM_TITLE_MAX], title[WM_TITLE_MAX];
	INT	tries, wid, n, k, tenths = 20;

	if ( !tag_of(&s, tag, sizeof(tag)) || *s == 0 ) {
		say("err focus TAG TITLE\n");
		return;
	}
	/* the rest of the line is the title; a number last is the seconds, as waitwin takes them */
	for ( n = 0; s[n] != 0 && s[n] != '\r' && s[n] != '\n'; n++ ) {
	}
	while ( n > 0 && s[n - 1] == ' ' ) n--;
	for ( k = n; k > 0 && s[k - 1] >= '0' && s[k - 1] <= '9'; k-- ) {
	}
	if ( k < n && k > 0 && s[k - 1] == ' ' ) {
		CONST char	*d = s + k;
		INT		secs = 2;

		(void)num(&d, &secs, FALSE);
		tenths = secs * 10;
		for ( n = k; n > 0 && s[n - 1] == ' '; n-- ) {
		}
	}
	for ( k = 0; k < n && k < WM_TITLE_MAX - 1; k++ ) title[k] = s[k];
	title[k] = 0;
	for ( tries = 0; tries < tenths; tries++ ) {
		wid = wm_focused();
		if ( wid > 0 && wm_title(wid, t, sizeof(t)) >= 0 && same_title(t, title) ) {
			say_tagged(tag, "has the keys");
			return;
		}
		tk_dly_tsk(100);
	}
	say("err keys elsewhere\n");
}

/*
 * Asked until a menu a program opened (mn_pop_men) is up, or (closed)
 * gone: a menu is no window, and is up a moment after the program has
 * said it opens it
 */
LOCAL void menu_check( CONST char *s )
{
	char	tag[32];
	BOOL	want_open;
	INT	tries, secs = 5;

	if ( !tag_of(&s, tag, sizeof(tag)) ) {
		say("err menu TAG open|closed\n");
		return;
	}
	if ( word(&s, "open") ) {
		want_open = TRUE;
	} else if ( word(&s, "closed") ) {
		want_open = FALSE;
	} else {
		say("err menu TAG open|closed\n");
		return;
	}
	(void)num(&s, &secs, FALSE);		/* how long, in seconds, when given */
	for ( tries = 0; tries < secs * 10; tries++ ) {
		if ( knl_wmobj_menu_up() == want_open ) {
			say_tagged(tag, want_open ? "menu open" : "menu closed");
			return;
		}
		tk_dly_tsk(100);
	}
	say(want_open ? "err no menu open\n" : "err menu still open\n");
}

LOCAL void hidden_check( CONST char *s )
{
	char	tag[32];
	INT	tries;

	if ( !tag_of(&s, tag, sizeof(tag)) || *s == 0 ) {
		say("err hidden TAG T\n");
		return;
	}
	for ( tries = 0; tries < 20; tries++ ) {
		if ( !shown_named(s) ) {
			say_tagged(tag, "hidden");
			return;
		}
		tk_dly_tsk(100);
	}
	say("err still shown\n");
}

/* An object opened as a double press on a link to it opens it, asked of the desktop as a program asks */
/*
 * "pfig UUID": the object opened with 基本図形編集 (application/fig, its
 * program object's record 1) whatever program the object's applist
 * names; "pdoc UUID" likewise with 基本文章編集 (application/doc) and
 * "pcab UUID" with 仮身一覧 (application/cab)
 */
/*
 * "big" (the large object made last) or "bigN" (made N before it) at the
 * start of us, standing alone: that object in *u and TRUE
 */
LOCAL BOOL big_of( CONST char *us, TS_UUID *u )
{
	INT	n = 0;

	if ( !ut_big_have || us[0] != 'b' || us[1] != 'i' || us[2] != 'g' ) {
		return FALSE;
	}
	if ( us[3] >= '1' && us[3] <= '9' ) {
		n = us[3] - '0';
		us++;
	}
	if ( us[3] != 0 && us[3] != ' ' ) {
		return FALSE;
	}
	if ( n == 0 ) {
		*u = ut_big;
		return TRUE;
	}
	if ( n > ut_big_nwas ) {
		return FALSE;
	}
	*u = ut_big_was[n - 1];
	return TRUE;
}

LOCAL void pfig( CONST char *prog, CONST char *us )
{
	CONST DTPROG	*p = dt_prog_find((CONST UB *)prog);
	T_VOBJ		*v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	ER		er = E_NOEXS;

	if ( v == NULL ) {
		say("err no memory\n");
		return;
	}
	knl_memset(v, 0, sizeof(*v));
	v->recno = -1;
	/* no link stands behind it: no colours said, as a double press on no link gives */
	v->frcol = v->chcol = v->tbcol = v->bgcol = TAD_COL_NONE;
	if ( big_of(us, &v->target) ) {
		er = E_OK;
	} else {
		er = ts_str_to_uuid(us, &v->target);
	}
	if ( p == NULL ) er = E_NOEXS;
	if ( er >= E_OK ) {
		er = dt_prog_run(NULL, p, v);
	}
	tad_vobj_clear(v);
	Kfree(v);
	say(( er >= E_OK ) ? "ok\n" : "err not started\n");
}

/*
 * "linkbig X Y": a link to the large object made last put in the window
 * at X, Y of the screen, its corner there, as a link carried there is
 * put: what a test then opens from a link of a window of the desktop's
 */
LOCAL void link_drop( CONST TS_UUID *u, INT x, INT y );

LOCAL void linkbig( CONST char *s )
{
	INT	x = 0, y = 0;

	if ( !ut_big_have || !num(&s, &x, FALSE) || !num(&s, &y, FALSE) ) {
		say("err linkbig X Y, after mkbig\n");
		return;
	}
	link_drop(&ut_big, x, y);
}

/*
 * "linkpath PATH X Y": a link to the object a path of the object world
 * names (/tmp/x.img, as cpfile made it) put in the window at X, Y of the
 * screen, as a link carried there is put
 */
LOCAL void linkpath( CONST char *s )
{
	char	path[UT_LINE];
	TS_UUID	u;
	INT	i, x = 0, y = 0;

	s = skip(s);
	for ( i = 0; *s != 0 && *s != ' ' && i < UT_LINE - 1; ) path[i++] = *s++;
	path[i] = 0;
	if ( !num(&s, &x, FALSE) || !num(&s, &y, FALSE) ) {
		say("err linkpath PATH X Y\n");
		return;
	}
	if ( knl_objfs_obj_of(path, &u) < E_OK ) {
		say("err no such object\n");
		return;
	}
	link_drop(&u, x, y);
}

LOCAL void link_drop( CONST TS_UUID *u, INT x, INT y )
{
	T_VOBJ	*v;
	UB	*nm;
	BOOL	ok;

	v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	if ( v == NULL ) {
		say("err no memory\n");
		return;
	}
	v->target = *u;
	v->recno = -1;
	v->frcol = v->chcol = v->tbcol = v->bgcol = TAD_COL_NONE;
	v->disp = TAD_D_DEFAULT;
	v->zoom = 100;
	if ( ( nm = om_store_name_dup(u, NULL) ) != NULL ) {
		(void)tad_vobj_set(v, TAD_W_NAME, nm, -1);
		Kfree(nm);
	}
	v->right = tad_lnk_least_w(v) * 4;
	v->bottom = tad_lnk_closed_h(v);
	v->height = v->bottom;
	ok = dt_drop_links_at(NULL, x, y, x, y, v, 1);
	tad_vobj_clear(v);
	Kfree(v);
	say(ok ? "ok\n" : "err no window there takes links\n");
}

/* "info UUID|big|bigN": 管理情報 of the object, as 実身操作 > 管理情報 of a link of the first window opens it */
LOCAL void info_obj( CONST char *us )
{
	T_VOBJ	*v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	ER	er = E_OK;

	if ( v == NULL ) {
		say("err no memory\n");
		return;
	}
	tad_vobj_init(v);
	v->recno = -1;
	if ( !big_of(us, &v->target) ) er = ts_str_to_uuid(us, &v->target);
	if ( er >= E_OK ) dt_real_info(dt_first_win(), v);
	tad_vobj_clear(v);
	Kfree(v);
	say(( er >= E_OK ) ? "ok\n" : "err no such object\n");
}

LOCAL void open_obj( CONST char *us )
{
	T_DTREQ	*rq = (T_DTREQ *)Kmalloc(sizeof(T_DTREQ));
	TS_UUID	d;
	SZ	asz = 0;
	ID	k;
	ER	er;

	if ( rq == NULL ) {
		say("err no memory\n");
		return;
	}
	knl_memset(rq, 0, sizeof(*rq));
	rq->req = DT_RQ_OPEN;
	rq->recno = -1;
	if ( big_of(us, &rq->target) ) {
		er = E_OK;
	} else {
		er = ts_str_to_uuid(us, &rq->target);
	}
	if ( er >= E_OK ) er = ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d);
	k = ( er >= E_OK ) ? ob_opn_obj(&d, OB_OP_WRITE) : (ID)er;
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, rq, sizeof(*rq), &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	Kfree(rq);
	say(( er >= E_OK ) ? "ok\n" : "err not opened\n");
}

/*
 * "openapp UUID APPLIST": the object opened as a link of a program's
 * window opens it, carrying its applist (DT_F_APPLIST, design 11.3):
 * the rest of the line is the link's applist, its 固有データ with it.
 * "openput": the object the last DT_RQ_LINK_PUT put on the desktop
 * opened, as a double press on its link opens it.
 */
IMPORT TS_UUID	dt_ut_put_last;

LOCAL void open_app( CONST char *s )
{
	T_DTREQ	*rq;
	TS_UUID	d;
	char	us[40];
	SZ	asz = 0, al, cap;
	ID	k;
	INT	i;
	ER	er;

	s = skip(s);
	for ( i = 0; i < (INT)sizeof(us) - 1 && s[i] != 0 && s[i] != ' '; i++ ) us[i] = s[i];
	us[i] = 0;
	s = skip(s + i);
	for ( al = 0; s[al] != 0; al++ ) ;
	/* the applist in the request's tail (DT_TAIL_APPLIST), as long as it is */
	cap = dt_tail_room(al);
	rq = (T_DTREQ *)Kmalloc(sizeof(T_DTREQ) + (size_t)cap);
	if ( rq == NULL ) {
		say("err no memory\n");
		return;
	}
	knl_memset(rq, 0, sizeof(*rq));
	rq->req = DT_RQ_OPEN;
	rq->recno = -1;
	er = ts_str_to_uuid(us, &rq->target);
	if ( al > 0 ) {
		rq->flags |= DT_F_APPLIST;
		(void)dt_tail_put((UB *)( rq + 1 ), &rq->tailsz, cap, DT_TAIL_APPLIST, (CONST UB *)s, al);
	}
	if ( er >= E_OK ) er = ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d);
	k = ( er >= E_OK ) ? ob_opn_obj(&d, OB_OP_WRITE) : (ID)er;
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, rq, (SZ)sizeof(T_DTREQ) + (SZ)rq->tailsz, &asz) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	Kfree(rq);
	say(( er >= E_OK ) ? "ok\n" : "err not opened\n");
}

LOCAL void open_put( void )
{
	char	us[40];

	(void)ts_uuid_to_str(&dt_ut_put_last, us, sizeof(us));
	open_obj(us);
}

/*
 * "openputlink": the link the last DT_RQ_LINK_PUT put in the first window,
 * read back from the cabinet's record as the first window saved it (its
 * own applist with it), opened as a double press on it opens it
 */
LOCAL void open_put_link( void )
{
	TS_UUID	cab;
	UB	*x;
	SZ	n = 0;
	T_TAD	*doc = NULL;
	T_VOBJ	v = { .recno = 0 }, e = { .recno = 0 };
	INT	i, k;
	BOOL	found = FALSE;

	tad_vobj_init(&v);
	tad_vobj_init(&e);
	if ( !dt_first_obj(&cab) || ( x = om_obj_record(&cab, 0, &n) ) == NULL ) {
		say("err no cabinet\n");
		return;
	}
	if ( tad_parse(x, n, NULL, &doc) >= E_OK && doc != NULL ) {
		k = tad_lnk_count(doc);
		for ( i = 0; i < k; i++ ) {
			if ( tad_lnk_get(doc, i, &e) >= E_OK && ts_uuid_cmp(&e.target, &dt_ut_put_last) == 0 ) {
				found = ( tad_vobj_copy(&v, &e) >= E_OK );
			}
		}
		tad_free(doc);
	}
	Kfree(x);
	tad_vobj_clear(&e);
	if ( !found ) {
		say("err not there\n");
		return;
	}
	tm_printf((UB *)"uitest: link put has applist of %d bytes\n", (INT)v.vapplist_len);
	dt_open_vobj(NULL, &v);
	tad_vobj_clear(&v);
	say("ok\n");
}

/*
 * The object's 機能付箋 written anew: "apps UUID|big id id ...", the program of
 * each id under its id's name, the first the one it opens with. An object
 * with as many programs as a test wants, without 付箋指定's panel.
 */
LOCAL void set_apps( CONST char *s )
{
	CONST UB	*ids[UT_LINE / 2];
	char		line[UT_LINE];
	TS_UUID		u;
	INT		n = 0, i = 0, k = 0;
	ER		er;

	s = skip(s);
	while ( s[i] != 0 && i < UT_LINE - 1 ) {
		line[i] = s[i];
		i++;
	}
	line[i] = 0;
	while ( line[k] != 0 && line[k] != ' ' ) k++;
	if ( line[k] == 0 ) {
		say("err no programs\n");
		return;
	}
	line[k++] = 0;
	if ( big_of(line, &u) ) {
		er = E_OK;
	} else {
		er = ts_str_to_uuid(line, &u);
	}
	while ( er >= E_OK && line[k] != 0 ) {
		ids[n++] = (CONST UB *)&line[k];
		while ( line[k] != 0 && line[k] != ' ' ) k++;
		if ( line[k] != 0 ) line[k++] = 0;
	}
	if ( er >= E_OK ) er = om_store_set_apps(&u, ids, ids, n, 0);
	say(( er >= E_OK ) ? "ok\n" : "err not set\n");
}

/* A program file started as a process, with up to eight numbers as its argument */
LOCAL void run_prog( CONST char *s )
{
	T_CPRC	cprc;
	UW	arg[8];
	char	path[UT_LINE], b[24];
	INT	n = 0, k = 0, v;
	ID	pid;

	s = skip(s);
	while ( *s != 0 && *s != ' ' && *s != '\t' && n < UT_LINE - 1 ) {
		path[n++] = *s++;
	}
	path[n] = 0;
	knl_memset(arg, 0, sizeof(arg));
	for ( n = 0; n < 8 && num(&s, &v, FALSE); n++ ) {
		arg[n] = (UW)v;
	}
	knl_memset(&cprc, 0, sizeof(cprc));
	cprc.arg = arg;
	cprc.argsz = sizeof(arg);
	pid = ts_cre_prc(path, &cprc);
	if ( pid <= 0 ) {
		say("err not started\n");
		return;
	}
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, pid);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/*
 * "runarg UUID TEXT": the program of the program object UUID started as
 * the desktop starts it with a start-up argument of its own
 * (dt_prog_run_arg), the argument TEXT, the rest of the line, with "\n"
 * standing for a new line, "\t" for a tab and "\\" for a backslash, and
 * a 0 after it. "ok started" when it was started, "ok shown" when a
 * window standing for the program object was up already and was only
 * brought to the front (the text not given to it). A program whose
 * window shows the object it opened (the browser's shows its page) is
 * started again each time.
 */
LOCAL void run_arg( CONST char *s )
{
	CONST DTPROG	*p;
	TS_UUID		u;
	char		us[40], *a;
	INT		i, n;
	BOOL		up;
	ER		er;

	s = skip(s);
	for ( i = 0; i < (INT)sizeof(us) - 1 && s[i] != 0 && s[i] != ' ' && s[i] != '\t'; i++ ) us[i] = s[i];
	us[i] = 0;
	if ( ts_str_to_uuid(us, &u) < E_OK ) {
		say("err runarg UUID TEXT\n");
		return;
	}
	if ( ( p = dt_prog_of(&u) ) == NULL ) {
		say("err no program\n");
		return;
	}
	if ( p->builtin ) {
		say("err desktop's own\n");
		return;
	}
	s = skip(s + i);
	for ( n = 0; s[n] != 0; n++ ) ;
	if ( n == 0 ) {
		say("err no text\n");
		return;
	}
	a = (char *)Kmalloc((size_t)n + 1);
	if ( a == NULL ) {
		say("err no memory\n");
		return;
	}
	for ( i = 0, n = 0; s[i] != 0; i++ ) {
		if ( s[i] == '\\' && s[i + 1] == 'n' ) {
			a[n++] = '\n';
			i++;
		} else if ( s[i] == '\\' && s[i + 1] == 't' ) {
			a[n++] = '\t';
			i++;
		} else if ( s[i] == '\\' && s[i + 1] == '\\' ) {
			a[n++] = '\\';
			i++;
		} else {
			a[n++] = s[i];
		}
	}
	a[n++] = 0;
	up = (BOOL)( wm_obj_showing(&p->uuid) > 0 );
	er = dt_prog_run_arg(NULL, p, a, (SZ)n);
	Kfree(a);
	if ( er < E_OK ) {
		say("err not started\n");
	} else {
		say(up ? "ok shown\n" : "ok started\n");
	}
}

/* ---------------------------------------------------------------- objects carried in, backups */

/* The object the test agent's put (or fileobj) made last */
LOCAL TS_UUID	ut_put;
LOCAL BOOL	ut_put_have = FALSE;

EXPORT void dt_uitest_put( CONST TS_UUID *u )
{
	ut_put = *u;
	ut_put_have = TRUE;
}

/* "ok UUID" of an object, the line ended */
LOCAL void say_uuid( CONST TS_UUID *u )
{
	char	t[TS_UUID_STRLEN + 8];

	knl_memcpy(t, "ok ", 3);
	(void)ts_uuid_to_str(u, t + 3, TS_UUID_STRLEN + 1);
	say(t);
	say("\n");
}

/*
 * "session lock" / "session logout": the person's session locked, or
 * logged out of, as 〈ロック〉 and 〈ログアウト〉 of the menu ask it: the
 * desktop's loop puts the screen of the lock or of the login up
 */
/*
 * "session list": "ok" and, for each session, its number, state (a
 * active, l locked, e ending) and number of processes, as "N:S:P"
 */
LOCAL void ut_sessions( void )
{
	ID		*ids;
	INT		n, i;
	T_SESINFO	si;
	char		t[48];

	n = knl_ses_list(NULL, 0);
	ids = ( n > 0 ) ? (ID *)Kmalloc(sizeof(ID) * (SZ)n) : NULL;
	n = ( ids != NULL ) ? knl_ses_list(ids, n) : 0;
	say("ok");
	for ( i = 0; i < n; i++ ) {
		if ( knl_ses_info(ids[i], &si) < E_OK ) continue;
		tm_sprintf((UB *)t, (UB *)" %d:%c:%d", (INT)ids[i],
			   ( si.state == OB_SES_ACTIVE ) ? 'a' : ( si.state == OB_SES_LOCKED ) ? 'l' : 'e', (INT)si.nprc);
		say(t);
		if ( si.name != NULL ) Kfree(si.name);
	}
	say("\n");
	if ( ids != NULL ) Kfree(ids);
}

IMPORT ER dt_power_from( INT how, ID sid );	/* desktop.c, UITEST */

LOCAL void ut_session( CONST char *s )
{
	if ( word(&s, "lock") ) {
		dt_ses_ask(DT_SES_LOCK);
	} else if ( word(&s, "logout") ) {
		dt_ses_ask(DT_SES_LOGOUT);
	} else if ( word(&s, "switch") ) {
		dt_ses_ask(DT_SES_SWITCH);
	} else if ( word(&s, "others") ) {
		dt_ses_ask(DT_SES_OTHERS);
	} else if ( word(&s, "list") ) {
		ut_sessions();
		return;
	} else if ( word(&s, "power") ) {
		/* as a program of the session on the screen writes the power record: the others logged in asked about */
		INT	how = word(&s, "restart") ? 1 : word(&s, "off") ? 0 : -1;

		if ( how < 0 ) {
			say("err power off|restart\n");
			return;
		}
		say("ok\n");
		(void)dt_power_from(how, knl_ses_front());
		return;
	} else {
		say("err lock|logout|switch|others|list|power\n");
		return;
	}
	say("ok\n");
}

/*
 * "mkuser NAME PASSWORD": a person's account of the ordinary users'
 * group made, with their own object, so that the screen of the login
 * lists them (there is no screen that makes another person yet)
 */
LOCAL void ut_mkuser( CONST char *s )
{
	char	name[128], pw[128];
	TS_UUID	u;
	ER	er;

	if ( !token(&s, name, sizeof(name)) || !token(&s, pw, sizeof(pw)) ) {
		say("err mkuser NAME PASSWORD\n");
		return;
	}
	er = knl_ob_user_make((CONST UB *)name, (CONST UB *)pw, FALSE, &u);
	knl_memset(pw, 0, sizeof(pw));
	if ( er >= E_OK ) {
		er = knl_usres_ready(&u, NULL);
	}
	say(( er >= E_OK ) ? "ok\n" : "err not made\n");
}

/*
 * "login NAME PASSWORD": typed into the screen of the login (or of the
 * first user, which makes NAME) and pressed, once the screen is up
 * (waited for up to 60 seconds). What came of it the console says.
 */
LOCAL void ut_login( CONST char *s )
{
	char	name[128], pw[128];
	INT	i;
	ER	er = E_OBJ;

	if ( !token(&s, name, sizeof(name)) || !token(&s, pw, sizeof(pw)) ) {
		say("err login NAME PASSWORD\n");
		return;
	}
	for ( i = 0; i < 600 && ( er = dt_login_test((CONST UB *)name, (CONST UB *)pw) ) == E_OBJ; i++ ) {
		tk_dly_tsk(100);
	}
	knl_memset(pw, 0, sizeof(pw));
	say(( er >= E_OK ) ? "ok\n" : "err no screen of the login\n");
}

/*
 * "firstobj": whose the first window's cabinet is, "ok admin", "ok person"
 * (利用者) or "ok other", and whether it is up ("up" or "down" after it)
 */
LOCAL void ut_firstobj( void )
{
	UB	pbuf[OB_PRT_SIZE(16, 4)];
	T_OBPRT	*prt = (T_OBPRT *)pbuf;
	TS_UUID	cab;
	SZ	asz = 0;
	CONST char	*who = "other";

	if ( !dt_first_obj(&cab) || ob_get_prt(&cab, prt, sizeof(pbuf), &asz) < E_OK ) {
		say("err no cabinet\n");
		return;
	}
	if ( ts_uuid_cmp(&prt->owner, &ob_user_admin) == 0 ) who = "admin";
	else if ( ts_uuid_cmp(&prt->owner, &ob_user_person) == 0 ) who = "person";
	else if ( knl_ob_is_user(&prt->owner, NULL) ) who = "user";
	say("ok ");
	say(who);
	say(( wm_obj_showing(&cab) > 0 ) ? " up\n" : " down\n");
}

/* The UUID that begins s, its end in *p_end */
LOCAL BOOL uuid_word( CONST char *s, TS_UUID *u, CONST char **p_end )
{
	char	us[40];
	INT	i;

	s = skip(s);
	for ( i = 0; i < (INT)sizeof(us) - 1 && s[i] != 0 && s[i] != ' ' && s[i] != '\t'; i++ ) us[i] = s[i];
	us[i] = 0;
	if ( p_end != NULL ) *p_end = s + i;
	return (BOOL)( i > 0 && ts_str_to_uuid(us, u) >= E_OK );
}

/*
 * "fileobj PATH": an object holding the file's bytes as record 1, made
 * as the test agent's put makes one from the bytes it is sent (a word on
 * what it is as record 0), and kept as the one put last: "ok UUID"
 */
LOCAL void file_obj( CONST char *s )
{
	static CONST char	js[] = "{\"name\":\"試験用の受取り\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":2,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{},\"tessronos\":{\"records\":[{\"n\":0,\"rt\":1},{\"n\":1,\"rt\":15}]}}";
	static CONST char	note[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>test</p></document></tad>";
	T_OBCRE	c;
	TS_UUID	u;
	UB	*buf;
	INT	fd, n, rec = -1;
	D	at = 0;
	ID	key = 0;
	SZ	asz = 0;
	BOOL	made = FALSE;
	ER	er;

	s = skip(s);
	fd = fs_open(s, O_RDONLY);
	buf = ( fd >= 0 ) ? (UB *)Kmalloc(65536) : NULL;
	if ( buf == NULL ) {
		if ( fd >= 0 ) fs_close(fd);
		say(( fd < 0 ) ? "err no such file\n" : "err no memory\n");
		return;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)js;
	c.jsonsz = (SZ)knl_strlen(js);
	knl_ob_make_for_person(TRUE);
	er = ob_cre_obj(&c, &u);
	knl_ob_make_for_person(FALSE);
	made = (BOOL)( er >= E_OK );
	if ( er >= E_OK ) {
		(void)ob_lnk_obj(&u);
		key = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_O_EXCL);
		er = ( key > 0 ) ? E_OK : (ER)key;
	}
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_TAD, 0, &rec);
	if ( er >= E_OK ) er = ob_wri_rec(key, rec, 0, note, (SZ)( sizeof(note) - 1 ), &asz);
	if ( er >= E_OK ) er = ob_apd_rec(key, OB_RT_SYSDATA, 0, &rec);
	while ( er >= E_OK && ( n = fs_read(fd, buf, 65536) ) > 0 ) {
		er = ob_wri_rec(key, rec, at, buf, n, &asz);
		at += n;
	}
	fs_close(fd);
	Kfree(buf);
	if ( key > 0 ) (void)ob_cls_obj(key);
	if ( er < E_OK ) {
		if ( made ) {
			(void)ob_unl_obj(&u);
			(void)ob_del_obj(&u);
		}
		say("err not made\n");
		return;
	}
	dt_uitest_put(&u);
	say_uuid(&u);
}

/*
 * "cpfile FROM TO": the file at FROM (/boot, which only the system
 * sees) copied by the file layer to TO, made by the person logged in
 * with the mode 0755, so that a program of the test disk's /boot runs
 * as one the person put in: "ok BYTES"
 */
LOCAL void cp_file( CONST char *s )
{
	char	from[UT_LINE], to[UT_LINE], b[24];
	UB	*buf;
	INT	in, out, n, w, i, k = 0;
	D	all = 0;
	ER	er = EX_OK;

	s = skip(s);
	for ( i = 0; *s != 0 && *s != ' ' && i < UT_LINE - 1; ) from[i++] = *s++;
	from[i] = 0;
	s = skip(s);
	for ( i = 0; *s != 0 && *s != ' ' && i < UT_LINE - 1; ) to[i++] = *s++;
	to[i] = 0;
	in = fs_open(from, O_RDONLY);
	if ( in < 0 || to[0] != '/' ) {
		if ( in >= 0 ) fs_close(in);
		say("err no such file\n");
		return;
	}
	knl_ob_make_for_person(TRUE);
	out = fs_open_mode(to, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	knl_ob_make_for_person(FALSE);
	buf = ( out >= 0 ) ? (UB *)Kmalloc(65536) : NULL;
	if ( buf == NULL ) {
		if ( out >= 0 ) fs_close(out);
		fs_close(in);
		say("err not made\n");
		return;
	}
	while ( er >= EX_OK && ( n = fs_read(in, buf, 65536) ) > 0 ) {
		w = fs_write(out, buf, n);
		if ( w != n ) er = ( w < 0 ) ? w : EX_NOSPC;
		all += n;
	}
	Kfree(buf);
	fs_close(in);
	fs_close(out);
	/* the mode once the bytes are there: the file layer reads the ELF's head for tessronos.exec */
	if ( er >= EX_OK ) er = fs_chmod(to, 0755);
	if ( er < EX_OK ) {
		say("err not written\n");
		return;
	}
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, (INT)all);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/* "lastput": "ok UUID" of the object put (or made by fileobj) last, "err none" before any */
LOCAL void last_put( void )
{
	if ( !ut_put_have ) {
		say("err none\n");
		return;
	}
	say_uuid(&ut_put);
}

/*
 * "mkjunk [perm]": a document of the person's that nothing links to (a
 * 屑実身, for 屑実身操作), with perm one its attributes say may not be
 * deleted (OB_A_PERM): "ok UUID"
 */
LOCAL void mk_junk( CONST char *s )
{
	static CONST char	js[] = "{\"name\":\"試験の屑実身\",\"relationship\":[],\"linktype\":false,\"refCount\":0,\"recordCount\":1,\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":{\"basic-text-editor\":{\"defaultOpen\":true}}}";
	static CONST char	rec0[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><document><p>junk</p></document></tad>";
	T_OBCRE	c;
	T_OBPRT	*prt;
	TS_UUID	u;
	ER	er;

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = (CONST UB *)js;
	c.jsonsz = (SZ)knl_strlen(js);
	knl_ob_make_for_person(TRUE);
	er = ob_cre_obj(&c, &u);
	knl_ob_make_for_person(FALSE);
	if ( er >= E_OK ) er = om_obj_record_put(&u, 0, OB_RT_TAD, 0, (CONST UB *)rec0, (SZ)( sizeof(rec0) - 1 ));
	if ( er >= E_OK && word(&s, "perm") ) {
		prt = knl_ob_prt_get(&u);
		er = ( prt != NULL ) ? E_OK : E_NOMEM;
		if ( prt != NULL ) {
			prt->attr |= OB_A_PERM;
			er = ob_set_prt(&u, prt);
			Kfree(prt);
		}
	}
	if ( er < E_OK ) {
		char	t[32];

		(void)tm_sprintf((UB *)t, (UB *)"err %d\n", (INT)er);
		say(t);
		return;
	}
	say_uuid(&u);
}

/* "rmobj UUID": the object taken away, as the test agent's rmobj does it: "ok ERCODE" */
LOCAL void rm_obj( CONST char *s )
{
	TS_UUID	u;
	char	t[32];
	ER	er = uuid_word(s, &u, NULL) ? E_OK : E_PAR;

	if ( er >= E_OK ) {
		(void)ob_unl_obj(&u);
		er = ob_del_obj(&u);
	}
	(void)tm_sprintf((UB *)t, (UB *)"ok %d\n", (INT)er);
	say(t);
}

/* バックアップ started with its argument for the work without the window */
LOCAL void backup_run( T_BKARG *a, SZ size )
{
	TS_UUID		bu;
	CONST DTPROG	*p = NULL;

	if ( ts_str_to_uuid(SYSDEF_PROG_BACKUP, &bu) >= E_OK ) p = dt_prog_of(&bu);
	if ( p == NULL ) {
		say("err no backup\n");
		return;
	}
	say(( dt_prog_run_arg(NULL, p, a, size) >= E_OK ) ? "ok started\n" : "err not started\n");
}

/*
 * "bksave ROOT PARENT [EXCL ...]": the root and what it links to saved by
 * バックアップ as volume objects in the first cabinet, the root's link in
 * PARENT kept for a restore to put it back there, the objects EXCL left
 * out (a link to one stays a link to it). "ok started"; the console says
 * "backup: saved" when it is done
 */
#define UT_BK_EXCL	8

LOCAL void bk_save_ask( CONST char *s )
{
	T_BKARG	*a;
	TS_UUID	ex[UT_BK_EXCL];
	INT	n = 0, i;
	SZ	size;

	a = (T_BKARG *)Kcalloc(1, BK_ARG_SIZE(0, UT_BK_EXCL));
	if ( a == NULL ) {
		say("err no memory\n");
		return;
	}
	if ( !uuid_word(s, &a->obj, &s) || !uuid_word(s, &a->objparent, &s) ) {
		Kfree(a);
		say("err bksave ROOT PARENT [EXCL ...]\n");
		return;
	}
	while ( n < UT_BK_EXCL && uuid_word(s, &ex[n], &s) ) n++;
	a->magic = BK_ARG_MAGIC;
	a->op = BK_OP_SAVE;
	a->nexcl = n;
	for ( i = 0; i < n; i++ ) BK_ARG_EXCL(a)[i] = ex[i];
	size = (SZ)BK_ARG_SIZE(0, n);
	backup_run(a, size);
	Kfree(a);
}

/*
 * "bkrest VOLUME CABINET": the backup the object VOLUME holds (a volume
 * object, or an object put or made by fileobj) restored by バックアップ:
 * its root back in the object it was linked from when that is there,
 * else in CABINET. "ok started"; the console says "backup: restored"
 */
LOCAL void bk_rest_ask( CONST char *s )
{
	static T_BKARG	a;

	knl_memset(&a, 0, sizeof(a));
	if ( !uuid_word(s, &a.into, &s) || !uuid_word(s, &a.obj, &s) ) {
		say("err bkrest VOLUME CABINET\n");
		return;
	}
	a.magic = BK_ARG_MAGIC;
	a.op = BK_OP_RESTORE;
	backup_run(&a, (SZ)sizeof(a));
}

/* ---------------------------------------------------------------- how the pointer keeps up */

#define LAG_STEP_MS	50		/* between two moves of the probe */
#define LAG_POLL_MS	5		/* how often it looks whether the screen shows the move */
#define LAG_LATE_MS	200		/* a move shown later than this is counted late */
#define LAG_GIVEUP_MS	120000		/* a move not shown by then is not waited for */

LOCAL UW ut_now( void )
{
	SYSTIM	t;

	(void)tk_get_otm(&t);
	return (UW)t.lo;
}

/*
 * For 'ms' milliseconds, the pointer moved to and fro every LAG_STEP_MS,
 * and each time, how long the screen took to show it at the place it
 * was sent to (wm_pointer_last): "ok WORST MOVES LATE", the longest
 * wait in ms, the moves made, and how many were shown later than
 * LAG_LATE_MS. A move is not made before the last one is shown, so a
 * screen that stood still for a second shows as one move of a second.
 */
LOCAL void lag( INT ms )
{
	T_DPRECT	to;
	char		b[48];
	INT		x0 = ut_x, y0 = ut_y, x, lx, ly, side, n = 0, late = 0, k = 0;
	UW		start = ut_now(), sent, waited, worst = 0;

	while ( (INT)( ut_now() - start ) < ms ) {
		x = ( ( n & 1 ) != 0 ) ? x0 + 24 : x0;
		move(x, y0);
		sent = ut_now();
		wm_pointer_box(x, y0, &to);
		for ( ;; ) {
			waited = ut_now() - sent;
			if ( ( wm_pointer_last(&lx, &ly, &side) && lx == to.left && ly == to.top )
			  || waited >= LAG_GIVEUP_MS ) {
				break;
			}
			tk_dly_tsk(LAG_POLL_MS);
		}
		if ( waited > worst ) worst = waited;
		if ( waited > LAG_LATE_MS ) late++;
		n++;
		if ( waited < LAG_STEP_MS ) tk_dly_tsk((RELTIM)( LAG_STEP_MS - waited ));
	}
	move(x0, y0);
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, (INT)worst);  b[k++] = ' ';
	put_num(b, &k, n);  b[k++] = ' ';
	put_num(b, &k, late);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/*
 * The counts of the window manager and the screen since the last time
 * they were asked for
 */
LOCAL T_WMSTAT		ut_wm_was;
LOCAL T_DISPSTAT	ut_disp_was;

LOCAL void ut_stat( void )
{
	T_WMSTAT	w;
	T_DISPSTAT	d;
	char		b[160];
	INT		k = 0;

	knl_memset(&w, 0, sizeof(w));
	knl_memset(&d, 0, sizeof(d));
	(void)wm_stat(&w);
	(void)ts_disp_stat(&d);
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, (INT)( w.composites - ut_wm_was.composites ));  b[k++] = ' ';
	put_num(b, &k, (INT)( w.parts - ut_wm_was.parts ));  b[k++] = ' ';
	put_num(b, &k, (INT)( ( w.pixels - ut_wm_was.pixels ) / 1000 ));  b[k++] = ' ';
	put_num(b, &k, (INT)( w.ptr_moves - ut_wm_was.ptr_moves ));  b[k++] = ' ';
	put_num(b, &k, (INT)( w.ptr_built - ut_wm_was.ptr_built ));  b[k++] = ' ';
	put_num(b, &k, (INT)( d.rects - ut_disp_was.rects ));  b[k++] = ' ';
	put_num(b, &k, (INT)( ( d.pixels - ut_disp_was.pixels ) / 1000 ));
	b[k++] = '\n';
	b[k] = 0;
	ut_wm_was = w;
	ut_disp_was = d;
	say(b);
}

/*
 * The calls of processes, the takes of the process table's lock and
 * those of them that waited, since the last time they were asked for
 */
IMPORT volatile UD	knl_svc_calls;
IMPORT void knl_prc_lock_stat( UD *p_takes, UD *p_waits );
LOCAL UD	ut_svc_was[3];

LOCAL void svc_stat( void )
{
	UD	v[3];
	char	b[96];
	INT	k = 0, i;

	v[0] = knl_svc_calls;
	knl_prc_lock_stat(&v[1], &v[2]);
	b[k++] = 'o';  b[k++] = 'k';
	for ( i = 0; i < 3; i++ ) {
		b[k++] = ' ';
		put_num(b, &k, (INT)( v[i] - ut_svc_was[i] ));
		ut_svc_was[i] = v[i];
	}
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/*
 * What the tasks are doing now: how many run, are ready, and wait for
 * each kind of thing, and the three objects most waited on with how
 * many wait on each ("m12x30": mutex 12, thirty tasks)
 */
#define UT_WAIT_TOP	3

LOCAL void waits_say( void )
{
	T_RTSK	r;
	INT	run = 0, rdy = 0, dly = 0, slp = 0, sem = 0, flg = 0, mtx = 0, mbf = 0, oth = 0, sus = 0;
	INT	topid[UT_WAIT_TOP], topn[UT_WAIT_TOP], topk[UT_WAIT_TOP];
	INT	tid, i, j, k = 0, n;
	ID	ids[64];
	INT	idn[64], idk[64], nid = 0;
	char	b[200];

	for ( tid = 1; tid <= CNF_MAX_TSKID; tid++ ) {
		INT	kind = 0;

		if ( tk_ref_tsk(tid, &r) < E_OK ) continue;
		if ( ( r.tskstat & TTS_RUN ) != 0 ) run++;
		else if ( ( r.tskstat & TTS_RDY ) != 0 ) rdy++;
		else if ( ( r.tskstat & TTS_WAI ) != 0 ) {
			if ( r.tskwait & TTW_DLY ) dly++;
			else if ( r.tskwait & TTW_SLP ) slp++;
			else if ( r.tskwait & TTW_SEM ) { sem++; kind = 's'; }
			else if ( r.tskwait & TTW_FLG ) { flg++; kind = 'f'; }
			else if ( r.tskwait & TTW_MTX ) { mtx++; kind = 'm'; }
			else if ( r.tskwait & ( TTW_SMBF | TTW_RMBF ) ) { mbf++; kind = 'b'; }
			else oth++;
		} else if ( ( r.tskstat & TTS_SUS ) != 0 ) sus++;
		if ( kind != 0 && r.wid > 0 ) {
			for ( i = 0; i < nid && !( ids[i] == r.wid && idk[i] == kind ); i++ ) ;
			if ( i == nid && nid < 64 ) { ids[nid] = r.wid; idk[nid] = kind; idn[nid] = 0; nid++; }
			if ( i < nid ) idn[i]++;
		}
	}
	for ( j = 0; j < UT_WAIT_TOP; j++ ) {
		topid[j] = 0; topn[j] = 0; topk[j] = 0;
		for ( i = 0; i < nid; i++ ) {
			if ( idn[i] > topn[j] ) { topn[j] = idn[i]; topid[j] = ids[i]; topk[j] = idk[i]; n = i; }
		}
		if ( topn[j] > 0 ) idn[n] = 0;
	}
	b[k++] = 'o';  b[k++] = 'k';
	{
		CONST char	*lab[10] = { " run ", " rdy ", " dly ", " slp ", " sem ", " flg ", " mtx ", " mbf ", " oth ", " sus " };
		INT		v[10];

		v[0] = run; v[1] = rdy; v[2] = dly; v[3] = slp; v[4] = sem; v[5] = flg; v[6] = mtx; v[7] = mbf; v[8] = oth; v[9] = sus;
		for ( i = 0; i < 10; i++ ) {
			for ( j = 0; lab[i][j] != 0; j++ ) b[k++] = lab[i][j];
			put_num(b, &k, v[i]);
		}
	}
	for ( j = 0; j < UT_WAIT_TOP && topn[j] > 0; j++ ) {
		b[k++] = ' ';
		b[k++] = (char)topk[j];
		put_num(b, &k, topid[j]);
		b[k++] = 'x';
		put_num(b, &k, topn[j]);
	}
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/* xmlTAD gathered a line at a time for xmlopen */
LOCAL UB	*ut_xml = NULL;
LOCAL SZ	ut_xml_n = 0, ut_xml_max = 0;

LOCAL void xml_keep( CONST char *s )
{
	SZ	n = 0;

	while ( s[n] != 0 ) n++;
	if ( ut_xml_n + n + 2 > ut_xml_max ) {
		SZ	m = ( ut_xml_max > 0 ) ? ut_xml_max * 2 : 4096;
		UB	*b;

		while ( m < ut_xml_n + n + 2 ) m *= 2;
		b = (UB *)Kmalloc(m);
		if ( b == NULL ) {
			say("err no memory\n");
			return;
		}
		if ( ut_xml != NULL ) {
			knl_memcpy(b, ut_xml, ut_xml_n);
			Kfree(ut_xml);
		}
		ut_xml = b;
		ut_xml_max = m;
	}
	knl_memcpy(ut_xml + ut_xml_n, s, n);
	ut_xml_n += n;
	ut_xml[ut_xml_n++] = '\n';
	say("ok\n");
}

/*
 * The object is made and opened by the desktop's own task, in its loop
 * (dt_uitest_poll), as a double click opens one. This task waits for it.
 */
LOCAL T_TAD	*ut_open_rec = NULL;
LOCAL char	ut_open_title[UT_LINE];
LOCAL volatile INT ut_open_state = 0;	/* 1 asked, 2 opened, 3 not */

/*
 * The desktop's loop asked for input and none was there. A sync is
 * answered by the first such answer after the loop has seen the ask
 * (dt_uitest_poll, before it reads the input): the keys put in before
 * the ask are read and done by then. Coming round the loop is not
 * enough, nor is an answer the loop had before it saw the ask (it may
 * lay paragraphs for a while after one, with keys come meanwhile).
 */
/*
 * "redraw": the window typed into drawn again whole, by the desktop's
 * task in its loop -- one of the desktop's drawn and built again, one of
 * a process's told to draw itself again (OB_E_REDRAW, as when its size
 * changes) -- for a test to compare with what a part drawn again left.
 */
IMPORT void knl_wmobj_moved( INT wid, BOOL resized );

LOCAL volatile INT ut_redraw_state = 0;	/* 1 asked, 2 done */

LOCAL void redraw_focused( void )
{
	INT		wid = wm_focused();
	DTWIN		*d = dt_win_of(wid);
	T_WMWIN		w;
	T_DPRECT	all;

	if ( d == NULL ) {
		knl_wmobj_moved(wid, TRUE);
		return;
	}
	dt_draw(d);		/* a part's window */
	if ( wm_ref(d->wid, &w) >= E_OK ) {
		all.left = 0;
		all.top = 0;
		all.right = w.work.right - w.work.left;
		all.bottom = w.work.bottom - w.work.top;
		(void)wm_damage(d->wid, &all);
	}
	wm_update();
}

LOCAL void redraw_ask( void )
{
	UW	start = ut_now();

	ut_redraw_state = 1;
	while ( ut_redraw_state == 1 && (INT)( ut_now() - start ) < 10000 ) {
		tk_dly_tsk(10);
	}
	if ( ut_redraw_state != 2 ) {
		ut_redraw_state = 0;
		say("err desktop busy\n");
		return;
	}
	ut_redraw_state = 0;
	say("ok\n");
}

EXPORT void dt_uitest_idle( void )
{
	if ( ut_sync == 3 ) {
		ut_sync = 2;
	}
}

/* The figure rec made a new object named title, its window at o, and opened with 仮身一覧 */
LOCAL ER xml_made( T_TAD *rec, CONST char *title, CONST T_DPRECT *o )
{
	T_VOBJ	*v;
	TS_UUID	u;
	UB	*xml;
	SZ	size = 0;
	ER	er;

	er = om_cre_obj(NULL, (CONST UB *)title, OM_BODY_FIG, &u);
	if ( er < E_OK ) {
		return er;
	}
	(void)tad_write_mem(rec, NULL, 0, &size);
	xml = (UB *)Kmalloc(size + 1);
	if ( xml == NULL ) {
		return E_NOMEM;
	}
	er = tad_write_mem(rec, xml, size + 1, &size);
	if ( er >= E_OK ) {
		er = ( om_store_get(&u, 0) != NULL && om_store_restore(&u, 0, xml, size) != NULL )
		     ? om_store_save(&u, 0) : E_IO;
	}
	Kfree(xml);
	if ( er < E_OK ) {
		return er;
	}
	om_store_set_window(&u, o);
	v = (T_VOBJ *)Kcalloc(1, sizeof(T_VOBJ));
	if ( v == NULL ) {
		return E_NOMEM;
	}
	knl_memset(v, 0, sizeof(*v));
	v->target = u;
	v->recno = -1;
	v->frcol = v->chcol = v->tbcol = v->bgcol = TAD_COL_NONE;
	er = dt_open_as(NULL, v, (CONST UB *)"virtual-object-list");
	tad_vobj_clear(v);
	Kfree(v);
	return er;
}

EXPORT void dt_uitest_poll( void )
{
	T_DPRECT	o;

	if ( ut_sync == 1 ) {
		ut_sync = 3;
	}
	panel_poll();
	sysup_poll();
	if ( ut_prog_state == 1 ) {
		UINT	how = 0;

		/* a panel keeps the loop's events going in here: not started twice */
		ut_prog_state = 3;
		ut_prog_er = ( ut_prog_what == 0 ) ? dt_prog_remove(&ut_prog_u)
			   : dt_pkg_install(&ut_prog_u, ut_prog_force, ut_prog_pid, NULL, NULL, &how);
		ut_prog_state = 2;
	}
	if ( ut_redraw_state == 1 ) {
		redraw_focused();
		ut_redraw_state = 2;
	}
	if ( ut_open_state != 1 ) {
		return;
	}
	/* on the main screen, wherever it is in the view */
	wm_screen_main_rect(&o);
	o.left += 100;  o.top += 60;  o.right = o.left + 500;  o.bottom = o.top + 400;
	ut_open_state = ( xml_made(ut_open_rec, ut_open_title, &o) >= E_OK ) ? 2 : 3;
	tad_free(ut_open_rec);
	ut_open_rec = NULL;
}

LOCAL void xml_open( CONST char *title )
{
	T_TAD	*rec = NULL;
	INT	i, tries;

	if ( ut_xml == NULL || tad_parse(ut_xml, ut_xml_n, NULL, &rec) < E_OK ) {
		ut_xml_n = 0;
		say("err not xmlTAD\n");
		return;
	}
	ut_xml_n = 0;
	if ( tv_kind(rec) != TV_KIND_FIG ) {
		tad_free(rec);
		say("err not a figure\n");
		return;
	}
	for ( i = 0; title[i] != 0 && i < UT_LINE - 1; i++ ) {
		ut_open_title[i] = title[i];
	}
	ut_open_title[i] = 0;
	ut_open_rec = rec;
	ut_open_state = 1;
	for ( tries = 0; tries < 100 && ut_open_state == 1; tries++ ) {
		tk_dly_tsk(50);
	}
	say(( ut_open_state == 2 ) ? "ok\n" : "err not opened\n");
	ut_open_state = 0;
}

/* "xmlbig": record 0 of the large object made last replaced by the xmlTAD kept, and that forgotten */
LOCAL void xml_big( void )
{
	T_TAD	*rec = NULL;
	ID	k;
	ER	er;

	if ( !ut_big_have || ut_xml == NULL || tad_parse(ut_xml, ut_xml_n, NULL, &rec) < E_OK ) {
		ut_xml_n = 0;
		say("err not xmlTAD, or no mkbig\n");
		return;
	}
	tad_free(rec);
	{
		/*
		 * ffffffff-ffff-ffff-ffff-ffffffffffff stands for the object itself
		 * (a link to itself), eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee for the
		 * one made before it
		 */
		CONST char	*mark[2] = { "ffffffff-ffff-ffff-ffff-ffffffffffff",
					     "eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee" };
		char		us[2][TS_UUID_STRLEN + 1];
		SZ		i, j;
		INT		m;

		ts_uuid_text(&ut_big, us[0]);
		if ( ut_big_nwas > 0 ) {
			ts_uuid_text(&ut_big_was[0], us[1]);
		} else {
			knl_memcpy(us[1], mark[1], TS_UUID_STRLEN + 1);
		}
		for ( i = 0; i + 36 <= ut_xml_n; i++ ) {
			for ( m = 0; m < 2; m++ ) {
				for ( j = 0; j < 36 && ut_xml[i + j] == (UB)mark[m][j]; j++ ) ;
				if ( j < 36 ) continue;
				for ( j = 0; j < 36; j++ ) ut_xml[i + j] = (UB)us[m][j];
			}
		}
	}
	k = ob_opn_obj(&ut_big, OB_OP_R | OB_OP_W);
	er = ( k > 0 ) ? ob_rpl_rec(k, 0, ut_xml, ut_xml_n) : (ER)k;
	if ( k > 0 ) ob_cls_obj(k);
	if ( er >= E_OK ) om_store_forget(&ut_big);
	ut_xml_n = 0;
	say(( er >= E_OK ) ? "ok\n" : "err not written\n");
}

/* ---------------------------------------------------------------- objects of size */

/* The templates the large objects are copies of: 基本文章編集, 画用紙, 基本表計算 */
LOCAL CONST char *CONST ut_tpl[3] = {
	"019a1132-762b-7b02-ba2a-a918a9b37c39",
	"019a0f91-066f-706f-93da-ffe8150d6207",
	"019b54a4-6ccf-72f7-e320-c98e4a0bab4e"
};

/* What is written, a buffer at a time */
typedef struct {
	ID	key;
	UB	*buf;
	SZ	n, max, at;
	ER	er;
} UTOUT;

LOCAL void out_flush( UTOUT *o )
{
	SZ	asz = 0;
	ER	er;

	if ( o->n == 0 || o->er < E_OK ) {
		o->n = 0;
		return;
	}
	er = ob_wri_rec(o->key, 0, (D)o->at, o->buf, o->n, &asz);
	if ( er < E_OK || asz != o->n ) {
		o->er = ( er < E_OK ) ? er : E_IO;
	}
	o->at += o->n;
	o->n = 0;
}

LOCAL void out_str( UTOUT *o, CONST char *s )
{
	for ( ; *s != 0; s++ ) {
		if ( o->n >= o->max ) {
			out_flush(o);
		}
		o->buf[o->n++] = (UB)*s;
	}
}

LOCAL void out_num( UTOUT *o, INT v )
{
	char	b[16];
	INT	k = 0;

	put_num(b, &k, v);
	b[k] = 0;
	out_str(o, b);
}

/* "A", "Z", "AA": a column's letters */
LOCAL void out_col( UTOUT *o, INT col )
{
	char	b[8];
	INT	k = 0, i;

	col++;
	while ( col > 0 && k < 7 ) {
		b[k++] = (char)( 'A' + ( col - 1 ) % 26 );
		col = ( col - 1 ) / 26;
	}
	for ( i = 0; i < k / 2; i++ ) {
		char	t = b[i];

		b[i] = b[k - 1 - i];
		b[k - 1 - i] = t;
	}
	b[k] = 0;
	out_str(o, b);
}

LOCAL void big_doc( UTOUT *o, INT n )
{
	INT	i;

	out_str(o, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<document>\n<text lang=\"0\" bpat=\"0\"/>\n");
	for ( i = 0; i < n && o->er >= E_OK; i++ ) {
		out_str(o, "<p>段落");
		out_num(o, i);
		out_str(o, " あいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわをん");
		out_str(o, "ABCDEFGHIJKLMNOPQRSTUVWXYZ</p>\n");
	}
	out_str(o, "</document>\n</tad>\n");
}

LOCAL void big_fig( UTOUT *o, INT n, INT m, INT t, BOOL vert )
{
	INT	i, k;

	out_str(o, "<tad version=\"1.0\" encoding=\"UTF-8\">\n<figure>\n");
	for ( i = 0; i < n && o->er >= E_OK; i++ ) {
		INT	x = ( i % 100 ) * 12, y = ( i / 100 ) * 12;

		out_str(o, "<rect round=\"0\" lineType=\"0\" lineWidth=\"1\" l_pat=\"1\" f_pat=\"0\" angle=\"0\" left=\"");
		out_num(o, x);
		out_str(o, "\" top=\"");
		out_num(o, y);
		out_str(o, "\" right=\"");
		out_num(o, x + 8);
		out_str(o, "\" bottom=\"");
		out_num(o, y + 8);
		out_str(o, "\" zIndex=\"");
		out_num(o, i);
		out_str(o, "\"/>\n");
	}
	/* two lines of many points: a zigzag across under the rectangles */
	for ( k = 0; k < 2 && m > 1; k++ ) {
		out_str(o, "<polyline lineType=\"0\" lineWidth=\"1\" l_pat=\"1\" f_pat=\"0\" points=\"");
		for ( i = 0; i < m && o->er >= E_OK; i++ ) {
			if ( i > 0 ) out_str(o, " ");
			out_num(o, i * 1200 / m);
			out_str(o, ",");
			out_num(o, ( n / 100 ) * 12 + 20 + k * 40 + ( ( i & 1 ) ? 30 : 0 ));
		}
		out_str(o, "\" zIndex=\"");
		out_num(o, n + k);
		out_str(o, "\"/>\n");
	}
	/* pieces of text, each in its box */
	for ( k = 0; k < t && o->er >= E_OK; k++ ) {
		INT	l = 100 + k * 150, tp = ( n / 100 ) * 12 + 120;
		INT	bw = vert ? 40 : 120, bh = vert ? 120 : 40;

		out_str(o, "<document><docView viewleft=\"");
		out_num(o, l);
		out_str(o, "\" viewtop=\"");
		out_num(o, tp);
		out_str(o, "\" viewright=\"");
		out_num(o, l + bw);
		out_str(o, "\" viewbottom=\"");
		out_num(o, tp + bh);
		out_str(o, "\"/><docDraw drawleft=\"");
		out_num(o, l);
		out_str(o, "\" drawtop=\"");
		out_num(o, tp);
		out_str(o, "\" drawright=\"");
		out_num(o, l + bw);
		out_str(o, "\" drawbottom=\"");
		out_num(o, tp + bh);
		out_str(o, vert ? "\"/><docScale hunit=\"-72\" vunit=\"-72\"/><text lang=\"0\" bpat=\"0\" direction=\"2\" zIndex=\""
				: "\"/><docScale hunit=\"-72\" vunit=\"-72\"/><text lang=\"0\" bpat=\"0\" zIndex=\"");
		out_num(o, n + 2 + k);
		out_str(o, "\"/><font size=\"14\" face=\"sans-serif\" color=\"#000000\"/><p>ABC</p></document>\n");
	}
	out_str(o, "</figure>\n</tad>\n");
}

LOCAL void big_calc( UTOUT *o, INT rows, INT cols )
{
	INT	r, c;

	out_str(o, "<tad version=\"1.0\" filename=\"基本表計算\" encoding=\"UTF-8\">\n<document>\n");
	for ( r = 0; r < rows && o->er >= E_OK; r++ ) {
		out_str(o, "<p>");
		for ( c = 0; c < cols; c++ ) {
			if ( c > 0 ) out_str(o, "\t");
			out_str(o, "<calcPos cell=\"");
			out_col(o, c);
			out_num(o, r + 1);
			out_str(o, "\"/>");
			if ( c == cols - 1 && cols > 2 ) {
				/* the last column a formula of the first two */
				out_str(o, "=A");
				out_num(o, r + 1);
				out_str(o, "+B");
				out_num(o, r + 1);
			} else {
				out_num(o, r * cols + c);
			}
		}
		out_str(o, "</p>\n");
	}
	out_str(o, "</document>\n</tad>\n");
}

/*
 * The palettes of the 道具パネル as the panels of a data box would
 * define them, laid out by the figure editor's code with the system's
 * letters (figtool.c): what the process's figure editor's data box
 * (SYSDEF_BOX_FIG) holds, written out once to be put there. Each line
 * is said as "ftdef: ..." on the console.
 */
LOCAL void ftdef_rect( UB *b, INT *k, CONST char *name, INT l, INT t, INT r, INT bt )
{
	CONST char	*p;
	INT		v[4], i;

	v[0] = l;  v[1] = t;  v[2] = r;  v[3] = bt;
	b[( *k )++] = ' ';
	for ( p = name; *p != 0; p++ ) b[( *k )++] = (UB)*p;
	b[( *k )++] = '=';
	b[( *k )++] = '"';
	for ( i = 0; i < 4; i++ ) {
		*k = ft_put_num(b, *k, v[i]);
		if ( i < 3 ) b[( *k )++] = ',';
	}
	b[( *k )++] = '"';
	b[*k] = 0;
}

LOCAL void ftdef_str( UB *b, INT *k, CONST char *s )
{
	while ( *s != 0 ) b[( *k )++] = (UB)*s++;
	b[*k] = 0;
}

LOCAL void ftdef_num( UB *b, INT *k, CONST char *name, INT v )
{
	ftdef_str(b, k, " ");
	ftdef_str(b, k, name);
	ftdef_str(b, k, "=\"");
	*k = ft_put_num(b, *k, v);
	ftdef_str(b, k, "\"");
}

LOCAL void ftdef_say( UB *b, INT *k )
{
	tm_printf((UB *)"ftdef: %s\n", b);
	*k = 0;
	b[0] = 0;
}

LOCAL void ftdef( void )
{
	static CONST INT	which[] = { FT_PAL_FILL, FT_PAL_STROKE, FT_PAL_LSTYLE, FT_PAL_CORNER,
					    FT_PAL_PAINT, FT_PAL_ZOOM, FT_PAL_GRID, FT_PAL_FONT };
	T_FTPOP		p;
	T_DPRECT	c;
	UB		b[512];
	INT		w, i, j, k = 0, y;

	b[0] = 0;
	for ( w = 0; w < (INT)( sizeof(which) / sizeof(which[0]) ); w++ ) {
		if ( !ft_palette(which[w], &p) ) continue;
		ftdef_str(b, &k, "<panel kind=\"bare\"");
		ftdef_num(b, &k, "num", 10 + which[w]);
		ftdef_rect(b, &k, "rect", 0, 0, FT_POP_W, ft_pop_height(&p));
		ftdef_str(b, &k, " title=\"\">");
		ftdef_say(b, &k);
		for ( i = 0; i < p.n; i++ ) {
			T_FTITEM	*it = &p.it[i];

			y = it->r.top;
			if ( it->label != NULL && it->label[0] != 0 && it->type != FT_PI_CHECK
			  && it->type != FT_PI_BUTTON ) {
				/*
				 * where the desktop's label part (8 from the left, its row less
				 * 2 above and 4 below) puts its words: four in from its left,
				 * the system's letters in its middle
				 */
				ftdef_str(b, &k, "<text");
				ftdef_num(b, &k, "x", 8 + 4);
				ftdef_num(b, &k, "y", y + FT_ROW_H - 7);
				ftdef_str(b, &k, ">");
				ftdef_str(b, &k, it->label);
				ftdef_str(b, &k, "</text>");
				ftdef_say(b, &k);
			}
			switch ( it->type ) {
			case FT_PI_CHOICE:
				for ( j = 0; j < it->n; j++ ) {
					(void)ft_choice_at(it, j, &c);
					ftdef_str(b, &k, "<choice");
					ftdef_num(b, &k, "num", FT_PN_ITEM(i, j));
					ftdef_rect(b, &k, "rect", c.left, c.top, c.right, c.bottom);
					ftdef_num(b, &k, "group", i + 1);
					ftdef_str(b, &k, ">");
					ftdef_str(b, &k, it->names[j]);
					ftdef_str(b, &k, "</choice>");
					ftdef_say(b, &k);
				}
				break;
			case FT_PI_CHECK:
				ftdef_str(b, &k, "<switch");
				ftdef_num(b, &k, "num", FT_PN_ITEM(i, 0));
				ftdef_rect(b, &k, "rect", 8, y + 1, FT_POP_W - 8, y + FT_ROW_H - 3);
				ftdef_str(b, &k, ">");
				ftdef_str(b, &k, it->label);
				ftdef_str(b, &k, "</switch>");
				ftdef_say(b, &k);
				break;
			case FT_PI_TEXT:
				ftdef_str(b, &k, "<box");
				ftdef_num(b, &k, "num", FT_PN_ITEM(i, 0));
				ftdef_rect(b, &k, "rect", FT_LABEL_W, y + 1, FT_LABEL_W + 110, y + FT_ROW_H - 3);
				ftdef_num(b, &k, "max", it->max - 1);
				ftdef_str(b, &k, " ascii=\"true\"></box>");
				ftdef_say(b, &k);
				break;
			case FT_PI_COLOUR:
				ftdef_str(b, &k, "<swatch");
				ftdef_num(b, &k, "num", FT_PN_ITEM(i, 0));
				ftdef_rect(b, &k, "rect", FT_LABEL_W, y + 1, FT_LABEL_W + 110, y + FT_ROW_H - 3);
				ftdef_str(b, &k, "/>");
				ftdef_say(b, &k);
				break;
			case FT_PI_SWATCH:
				for ( j = 0; j < it->n; j++ ) {
					ftdef_str(b, &k, "<swatch");
					ftdef_num(b, &k, "num", FT_PN_ITEM(i, j));
					ftdef_rect(b, &k, "rect", FT_LABEL_W + j * 20, y + 3,
						   FT_LABEL_W + j * 20 + 18, y + 21);
					ftdef_num(b, &k, "group", i + 1);
					ftdef_str(b, &k, "/>");
					ftdef_say(b, &k);
				}
				break;
			case FT_PI_BUTTON:
				ftdef_str(b, &k, "<button");
				ftdef_num(b, &k, "num", FT_PN_ITEM(i, 0));
				ftdef_rect(b, &k, "rect", 8, y + 1, 8 + ft_str_w(it->label, FT_PART_FH) + 24,
					   y + FT_ROW_H - 3);
				ftdef_str(b, &k, ">");
				ftdef_str(b, &k, it->label);
				ftdef_str(b, &k, "</button>");
				ftdef_say(b, &k);
				break;
			default:
				break;
			}
		}
		ftdef_str(b, &k, "</panel>");
		ftdef_say(b, &k);
	}
	say("ok\n");
}

LOCAL void make_big( CONST char *s )
{
	INT	kind, n = 0, m = 0, t = 0, v = 0, k = 0;
	TS_UUID	tpl, u;
	UTOUT	o;
	char	b[80];
	ER	er;

	s = skip(s);
	kind = ( s[0] == 'd' ) ? 0 : ( s[0] == 'f' ) ? 1 : ( s[0] == 'c' ) ? 2 : -1;
	while ( *s != 0 && *s != ' ' ) s++;
	if ( kind < 0 || !num(&s, &n, FALSE) ) {
		say("err mkbig doc|fig|calc N [M]\n");
		return;
	}
	(void)num(&s, &m, FALSE);
	(void)num(&s, &t, FALSE);
	(void)num(&s, &v, FALSE);
	er = ts_str_to_uuid(ut_tpl[kind], &tpl);
	/* the person's, as a copy made from a template on the desktop is, so that a program may write it */
	knl_ob_make_for_person(TRUE);
	if ( er >= E_OK ) er = ob_cpy_obj(&tpl, NULL, &u);
	knl_ob_make_for_person(FALSE);
	if ( er < E_OK ) {
		say("err no copy\n");
		return;
	}
	knl_memset(&o, 0, sizeof(o));
	o.max = 64 * 1024;
	o.buf = (UB *)Kmalloc(o.max);
	o.key = ob_opn_obj(&u, OB_OP_R | OB_OP_W);
	if ( o.buf == NULL || o.key <= 0 ) {
		if ( o.buf != NULL ) Kfree(o.buf);
		if ( o.key > 0 ) ob_cls_obj(o.key);
		say("err not opened\n");
		return;
	}
	if ( kind == 0 )      big_doc(&o, n);
	else if ( kind == 1 ) big_fig(&o, n, m, t, (BOOL)( v != 0 ));
	else                  big_calc(&o, n, m);
	out_flush(&o);
	if ( o.er >= E_OK ) o.er = ob_trn_rec(o.key, 0, (UD)o.at);
	ob_cls_obj(o.key);
	Kfree(o.buf);
	if ( o.er < E_OK ) {
		say("err not written\n");
		return;
	}
	if ( ut_big_have ) {
		for ( k = UT_BIG_BACK - 1; k > 0; k-- ) {
			ut_big_was[k] = ut_big_was[k - 1];
		}
		ut_big_was[0] = ut_big;
		if ( ut_big_nwas < UT_BIG_BACK ) ut_big_nwas++;
	}
	k = 0;
	ut_big = u;
	ut_big_have = TRUE;
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	(void)ts_uuid_to_str(&u, b + k, sizeof(b) - k);
	while ( b[k] != 0 ) k++;
	b[k++] = ' ';
	put_num(b, &k, (INT)o.at);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/*
 * "mktacl NEEDS": a TACL script (docs/design/11-desktop.md 11.35.3), a
 * copy of the template TACL台本 the person's, its tessronos.tacl.needs
 * the names given parted by commas ("-" none), kept as the large object
 * made last: xmlbig writes its text, linkbig drops a link to it
 */
#define UT_TACL_TPL	"01a0d8c4-5c12-7a03-8b14-3c4d5e6f5c12"

LOCAL void make_tacl( CONST char *s )
{
	TS_UUID	tpl, u;
	UB	*j = NULL, *o = NULL;
	INT	len, cap = 0, k, n = 0, i;
	ID	key;
	char	b[80];
	ER	er;

	er = ts_str_to_uuid(UT_TACL_TPL, &tpl);
	knl_ob_make_for_person(TRUE);
	if ( er >= E_OK ) er = ob_cpy_obj(&tpl, NULL, &u);
	knl_ob_make_for_person(FALSE);
	if ( er < E_OK ) {
		say("err no copy\n");
		return;
	}
	key = ob_opn_obj(&u, OB_OP_ATRRD | OB_OP_ATRWR);
	len = ( key > 0 ) ? knl_ob_atr_all(key, 64, &j, &cap) : -1;
	o = ( len > 0 ) ? (UB *)Kmalloc((SZ)len + 256) : NULL;
	if ( o == NULL ) {
		if ( j != NULL ) Kfree(j);
		if ( key > 0 ) ob_cls_obj(key);
		say("err not opened\n");
		return;
	}
	/* {"tessronos":{"tacl":{"needs":["read",...]}}, and the rest after it */
	for ( i = 0; i < len && j[i] != '{'; i++ ) o[n++] = j[i];
	o[n++] = '{';
	{
		CONST char	*h = "\"tessronos\":{\"tacl\":{\"needs\":[";

		while ( *h != 0 ) o[n++] = (UB)*h++;
	}
	for ( k = 0; s[k] != 0 && s[k] != ' ' && !( s[0] == '-' && s[1] == 0 ) && n < len + 200; ) {
		o[n++] = '"';
		while ( s[k] != 0 && s[k] != ',' && s[k] != ' ' ) o[n++] = (UB)s[k++];
		o[n++] = '"';
		if ( s[k] == ',' ) {
			o[n++] = ',';
			k++;
		}
	}
	o[n++] = ']';
	o[n++] = '}';
	o[n++] = '}';
	o[n++] = ',';
	for ( i++; i < len; i++ ) o[n++] = j[i];
	er = ob_set_atr(key, o, n);
	ob_cls_obj(key);
	Kfree(j);
	Kfree(o);
	om_store_forget(&u);
	if ( er < E_OK ) {
		say("err not written\n");
		return;
	}
	if ( ut_big_have ) {
		for ( k = UT_BIG_BACK - 1; k > 0; k-- ) ut_big_was[k] = ut_big_was[k - 1];
		ut_big_was[0] = ut_big;
		if ( ut_big_nwas < UT_BIG_BACK ) ut_big_nwas++;
	}
	ut_big = u;
	ut_big_have = TRUE;
	k = 0;
	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	(void)ts_uuid_to_str(&u, b + k, sizeof(b) - k);
	while ( b[k] != 0 ) k++;
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/* Record 0 of an object, as long as it is and a hash of it */
/* Record 0 of an object read whole: its bytes (Kfree them) and how many, or NULL */
LOCAL UB *rec_whole_n( CONST TS_UUID *u, INT recno, SZ *p_len )
{
	ID	k;
	UB	*buf = NULL, *more;
	SZ	at = 0, cap = 0, asz = 0;
	ER	er;

	*p_len = 0;
	if ( ( k = ob_opn_obj(u, OB_OP_R) ) <= 0 ) {
		return NULL;
	}
	for ( ;; ) {
		if ( at + 64 * 1024 > cap ) {
			more = (UB *)Kmalloc(cap + 256 * 1024 + 1);
			if ( more == NULL ) {
				break;
			}
			if ( buf != NULL ) {
				knl_memcpy(more, buf, at);
				Kfree(buf);
			}
			buf = more;
			cap += 256 * 1024;
		}
		er = ob_rea_rec(k, recno, (D)at, buf + at, 64 * 1024, &asz);
		if ( er < E_OK || asz <= 0 ) {
			break;
		}
		at += asz;
	}
	ob_cls_obj(k);
	if ( buf != NULL ) {
		buf[at] = 0;
	}
	*p_len = at;
	return buf;
}

LOCAL UB *rec_whole( CONST TS_UUID *u, SZ *p_len )
{
	return rec_whole_n(u, 0, p_len);
}

/* The time a PDF file says it was made (/CreationDate (D:...)) made noughts: the same file but for when */
LOCAL void pdf_date_blank( UB *s, SZ n )
{
	CONST char	*key = "/CreationDate (D:";
	SZ		i, j, kl = 0;

	while ( key[kl] != 0 ) kl++;
	for ( i = 0; i + kl < n; i++ ) {
		for ( j = 0; j < kl && s[i + j] == (UB)key[j]; j++ ) ;
		if ( j < kl ) continue;
		for ( j = i + kl; j < n && s[j] >= '0' && s[j] <= '9'; j++ ) s[j] = '0';
		return;
	}
}

LOCAL BOOL hex_at( CONST UB *s, SZ n )
{
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		UB	c = s[i];

		if ( !( ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' ) || ( c >= 'A' && c <= 'F' ) ) ) {
			return FALSE;
		}
	}
	return TRUE;
}

/* Every UUID written in the text (8-4-4-4-12) made all noughts: what is the same but for new identities */
LOCAL void uuids_blank( UB *s, SZ n )
{
	SZ	i, j;

	for ( i = 0; i + 36 <= n; i++ ) {
		if ( s[i + 8] == '-' && s[i + 13] == '-' && s[i + 18] == '-' && s[i + 23] == '-'
		  && hex_at(s + i, 8) && hex_at(s + i + 9, 4) && hex_at(s + i + 14, 4)
		  && hex_at(s + i + 19, 4) && hex_at(s + i + 24, 12) ) {
			for ( j = 0; j < 36; j++ ) {
				if ( s[i + j] != '-' ) s[i + j] = '0';
			}
			i += 35;
		}
	}
}

/* The object the last link of the record of u points at */
LOCAL BOOL last_link( CONST TS_UUID *u, TS_UUID *p_to )
{
	UB	*x;
	SZ	n = 0;
	T_TAD	*doc = NULL;
	T_VOBJ	v = { .recno = 0 };
	INT	c;
	BOOL	got = FALSE;

	x = rec_whole(u, &n);
	if ( x == NULL ) {
		return FALSE;
	}
	tad_vobj_init(&v);
	if ( tad_parse(x, n, NULL, &doc) >= E_OK && doc != NULL ) {
		c = tad_lnk_count(doc);
		if ( c > 0 && tad_lnk_get(doc, c - 1, &v) >= E_OK ) {
			*p_to = v.target;
			got = TRUE;
		}
		tad_free(doc);
	}
	tad_vobj_clear(&v);
	Kfree(x);
	return got;
}

LOCAL void sum_bytes( UD *h, CONST UB *buf, SZ n, BOOL show )
{
	SZ	i;

	for ( i = 0; i < n; i++ ) {
		*h ^= buf[i];
		*h *= 0x100000001B3ULL;
	}
	for ( i = 0; show && i < n; i += 200 ) {
		UB	part[201];
		INT	j;

		for ( j = 0; j < 200 && i + j < n; j++ ) {
			part[j] = ( buf[i + j] == 0x0A ) ? (UB)' ' : buf[i + j];
		}
		part[j] = 0;
		tm_printf((UB *)"rec: %s\n", part);
	}
}

LOCAL void rec_sum( CONST char *us )
{
	TS_UUID	u, to;
	ID	k;
	UB	*buf;
	SZ	at = 0, asz = 0;
	UD	h = 0xCBF29CE484222325ULL;
	char	b[64];
	UB	*nm;
	INT	n = 0, i;
	ER	er = E_OK;
	BOOL	show = FALSE, anon = FALSE, link = FALSE, res = FALSE, pdf = FALSE, keys = FALSE;
	UB	rn[UT_LINE];

	for ( ;; ) {
		if ( word(&us, "pdf") ) {
			/*
			 * the file 印刷 wrote last: record 1 of what the last link of
			 * the desktop's first window points at, its time made noughts
			 */
			pdf = TRUE;
			link = TRUE;
		} else if ( word(&us, "res") ) {
			res = TRUE;		/* a resource beside the records, by its name ("_0_1.png") */
			us = skip(us);
			for ( i = 0; us[i] != 0 && us[i] != ' ' && i < (INT)sizeof(rn) - 1; i++ ) rn[i] = (UB)us[i];
			rn[i] = 0;
			us += i;
		} else if ( word(&us, "show") ) {
			show = TRUE;		/* the record said on the console as well */
		} else if ( word(&us, "anon") ) {
			anon = TRUE;		/* the UUIDs written in it made noughts */
		} else if ( word(&us, "link") ) {
			link = TRUE;		/* the object its last link points at, and that one's name */
		} else if ( word(&us, "keys") ) {
			keys = TRUE;		/* the record of the desktop's window with the keys, as it is now */
		} else {
			break;
		}
	}
	us = skip(us);
	if ( keys ) {
		/* the object the window with the keys shows, as the store keeps it */
		if ( !wm_obj_shown(wm_focused(), &u) ) {
			say("err no window\n");
			return;
		}
		if ( link ) {
			if ( !last_link(&u, &to) ) {
				say("err no link\n");
				return;
			}
			u = to;
		}
		goto read;
	}
	if ( pdf ) {
		if ( dt_first_win() == NULL ) {
			say("err no window\n");
			return;
		}
		u = dt_first_win()->id;		/* the first window's object, the cabinet */
	} else if ( *us == 0 && ut_big_have ) {
		u = ut_big;
	} else if ( big_of(us, &u) ) {
		/* one of the large objects made */
	} else if ( ts_str_to_uuid(us, &u) < E_OK ) {
		say("err no object\n");
		return;
	}
	if ( link ) {
		if ( !last_link(&u, &to) ) {
			say("err no link\n");
			return;
		}
		u = to;
	}
read:
	if ( res ) {
		if ( ( k = ob_opn_obj(&u, OB_OP_R) ) <= 0 ) {
			say("err no object\n");
			return;
		}
		buf = (UB *)Kmalloc(64 * 1024);
		while ( buf != NULL ) {
			er = ob_rea_res(k, rn, (D)at, buf, 64 * 1024, &asz);
			if ( er < E_OK || asz <= 0 ) break;
			sum_bytes(&h, buf, asz, FALSE);
			at += asz;
		}
		ob_cls_obj(k);
		if ( buf != NULL ) Kfree(buf);
	} else if ( anon || link ) {
		buf = pdf ? rec_whole_n(&u, 1, &at) : rec_whole(&u, &at);
		if ( buf == NULL ) {
			say("err no object\n");
			return;
		}
		if ( anon ) {
			uuids_blank(buf, at);
		}
		if ( pdf ) {
			pdf_date_blank(buf, at);
		}
		sum_bytes(&h, buf, at, show && !pdf);
		Kfree(buf);
	} else {
		if ( ( k = ob_opn_obj(&u, OB_OP_R) ) <= 0 ) {
			say("err no object\n");
			return;
		}
		buf = (UB *)Kmalloc(64 * 1024);
		while ( buf != NULL ) {
			er = ob_rea_rec(k, 0, (D)at, buf, 64 * 1024, &asz);
			if ( er < E_OK || asz <= 0 ) break;
			sum_bytes(&h, buf, asz, show);
			at += asz;
		}
		ob_cls_obj(k);
		if ( buf != NULL ) Kfree(buf);
	}
	b[n++] = 'o';  b[n++] = 'k';  b[n++] = ' ';
	put_num(b, &n, (INT)at);
	b[n++] = ' ';
	for ( i = 15; i >= 0; i-- ) {
		b[n++] = "0123456789abcdef"[( h >> ( i * 4 ) ) & 0xF];
	}
	b[n] = 0;
	say(b);
	/* the object's name, whole, after it */
	nm = link ? om_store_name_dup(&u, NULL) : NULL;
	if ( nm != NULL && nm[0] != 0 ) {
		say(" ");
		say((CONST char *)nm);
	}
	if ( nm != NULL ) Kfree(nm);
	say("\n");
}

/* "objects [new]": how many objects the volumes keep, or how many more than at the last count */
LOCAL void objects_say( CONST char *s )
{
	INT	n = om_store_objects(NULL, 0), k = 0;
	char	b[24];

	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	if ( word(&s, "new") ) {
		put_num(b, &k, n - ut_objects);
	} else {
		ut_objects = n;
		put_num(b, &k, n);
	}
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/* "paper [UUID|big|bigN]": the paper the object's metadata keeps */
LOCAL void paper_say( CONST char *us )
{
	TS_UUID	u;
	UW	col = TV_PAPER_LOOK;
	char	b[24];

	us = skip(us);
	if ( *us == 0 && ut_big_have ) {
		u = ut_big;
	} else if ( !big_of(us, &u) && ts_str_to_uuid(us, &u) < E_OK ) {
		say("err no object\n");
		return;
	}
	if ( om_store_paper(&u, &col) < E_OK || col == TV_PAPER_LOOK ) {
		say("ok none\n");
		return;
	}
	tm_sprintf((UB *)b, (UB *)"ok %06X\n", (UINT)( col & 0x00FFFFFFU ));
	say(b);
}

LOCAL UW	ut_mark = 0;

LOCAL void say_ms( UW ms )
{
	char	b[24];
	INT	k = 0;

	b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
	put_num(b, &k, (INT)ms);
	b[k++] = '\n';
	b[k] = 0;
	say(b);
}

/* Up to S seconds for the window that says TITLE */
LOCAL void wait_win( CONST char *s )
{
	INT	i, secs = 60;
	char	title[WM_TITLE_MAX];
	UW	start = ut_now();

	INT	n, k;

	/* the rest of the line is the title, spaces and all; a number last is the seconds */
	s = skip(s);
	for ( n = 0; s[n] != 0 && s[n] != '\r' && s[n] != '\n'; n++ ) {
	}
	while ( n > 0 && s[n - 1] == ' ' ) n--;
	for ( k = n; k > 0 && s[k - 1] >= '0' && s[k - 1] <= '9'; k-- ) {
	}
	if ( k < n && k > 0 && s[k - 1] == ' ' ) {
		CONST char	*d = s + k;

		(void)num(&d, &secs, FALSE);
		for ( n = k; n > 0 && s[n - 1] == ' '; n-- ) {
		}
	}
	for ( i = 0; i < n && i < WM_TITLE_MAX - 1; i++ ) {
		title[i] = s[i];
	}
	title[i] = 0;
	while ( (INT)( ut_now() - start ) < secs * 1000 ) {
		if ( ut_named(title) > 0 ) {
			say_ms(ut_now() - ut_mark);
			return;
		}
		tk_dly_tsk(20);
	}
	say("err no such window\n");
}

/* Up to S seconds for the desktop's task to come round its loop: what it was doing done */
LOCAL void sync_desk( CONST char *s )
{
	INT	secs = 60;
	UW	start = ut_now();

	(void)num(&s, &secs, FALSE);
	ut_sync = 1;
	while ( ( ut_sync == 1 || ut_sync == 3 ) && (INT)( ut_now() - start ) < secs * 1000 ) {
		tk_dly_tsk(10);
	}
	if ( ut_sync != 2 ) {
		ut_sync = 0;
		say("err desktop busy\n");
		return;
	}
	ut_sync = 0;
	say_ms(ut_now() - ut_mark);
}

/*
 * The desktop's loop stopped where the tests stop it (dt_test_stall),
 * answered once it is seen stopped there, for up to five seconds; and let
 * go on again
 */
LOCAL void stall_desk( BOOL on )
{
	UW	start = ut_now();

	if ( !on ) {
		dt_test_stall = 0;
		say("ok\n");
		return;
	}
	dt_test_stall = 1;
	while ( !dt_test_stalled && (INT)( ut_now() - start ) < 5000 ) {
		tk_dly_tsk(10);
	}
	if ( !dt_test_stalled ) {
		dt_test_stall = 0;
		say("err desktop not stopped\n");
		return;
	}
	say("ok\n");
}

/*
 * A question of the desktop's own up over its first window for ms
 * milliseconds (dt_confirm_timed, a loop of its own that waits for the
 * panel), put up by the desktop's loop: answered once the loop has begun
 * it, while it is up
 */
LOCAL volatile INT	ut_panel_state = 0;	/* 1 asked, 3 up, 2 gone */
LOCAL INT		ut_panel_ms = 0;

LOCAL void panel_poll( void )
{
	static CONST char	*CONST lines[] = { "試験のための問い合わせです。" };
	DTWIN			*d;

	if ( ut_panel_state != 1 ) {
		return;
	}
	ut_panel_state = 3;
	d = dt_first_win();
	if ( d != NULL ) {
		(void)dt_confirm_timed(d, lines, 1, "いいえ", "はい", ut_panel_ms);
	}
	ut_panel_state = 2;
}

LOCAL void panel_up( CONST char *s )
{
	INT	ms = 5000;
	UW	start = ut_now();

	(void)num(&s, &ms, FALSE);
	if ( ms <= 0 ) ms = 5000;
	ut_panel_ms = ms;
	ut_panel_state = 1;
	while ( ut_panel_state == 1 && (INT)( ut_now() - start ) < 5000 ) {
		tk_dly_tsk(10);
	}
	if ( ut_panel_state != 3 ) {
		say("err no panel\n");
		return;
	}
	tk_dly_tsk(300);		/* drawn */
	say("ok\n");
}

/*
 * The waits for the window manager's lock since the last lkstat (the
 * longest since then too), and the inputs put in the desktop's queue and
 * dropped from it
 */
LOCAL void lock_stat( void )
{
	static T_WMLKSTAT	was;
	T_WMLKSTAT		now;
	char			b[160];
	INT			k = 0;

	wm_lock_stat(&now);
	b[k++] = 'o';  b[k++] = 'k';
#define LK_PUT(v)	do { b[k++] = ' '; put_num(b, &k, (INT)(v)); } while ( 0 )
	LK_PUT(now.all.n - was.all.n);
	LK_PUT(now.all.us - was.all.us);
	LK_PUT(now.all.max_us);
	LK_PUT(now.cp.n - was.cp.n);
	LK_PUT(now.cp.us - was.cp.us);
	LK_PUT(now.cp.max_us);
	LK_PUT(now.input.n - was.input.n);
	LK_PUT(now.input.us - was.input.us);
	LK_PUT(now.input.max_us);
	LK_PUT(now.queued - was.queued);
	LK_PUT(now.dropped - was.dropped);
#undef LK_PUT
	b[k++] = '\n';
	b[k] = 0;
	was = now;
	say(b);
}

/* Up to S seconds for the かな漢字変換 engine to be up */
LOCAL void kanji_up( CONST char *s )
{
	INT	secs = 60;
	UW	start = ut_now();

	(void)num(&s, &secs, FALSE);
	while ( !kc_kanji() && (INT)( ut_now() - start ) < secs * 1000 ) {
		tk_dly_tsk(20);
	}
	if ( !kc_kanji() ) {
		say("err no kanji\n");
		return;
	}
	say_ms(ut_now() - ut_mark);
}

/* ---------------------------------------------------------------- a line done */

IMPORT ER dt_tagent_power( INT how );

/* The test program's three ways of being there as the machine goes off (tests/uprog/svcprog.c) */
LOCAL void sdn_start( void )
{
	static CONST UW	mode[3] = { 42, 43, 44 };	/* SP_SDNWIN, SP_SDNBG, SP_SDNSTUCK */
	ID		pid[3];
	INT		i;

	for ( i = 0; i < 3; i++ ) {
		T_CPRC	cprc;
		UW	arg[8];

		knl_memset(arg, 0, sizeof(arg));
		arg[0] = mode[i];
		cprc.pri = 5;
		cprc.prcatr = 0;
		cprc.stksz = 0;
		cprc.arg = arg;
		cprc.argsz = sizeof(arg);
		pid[i] = ts_cre_prc("/boot/SVCPROG.ELF", &cprc);
		if ( pid[i] <= 0 ) {
			say("err no process\n");
			return;
		}
	}
	tk_dly_tsk(1500);
	{
		char	b[64];

		tm_sprintf((UB *)b, (UB *)"ok %d %d %d\n", (INT)pid[0], (INT)pid[1], (INT)pid[2]);
		say(b);
	}
}

/* How long a file is: what an earlier start wrote, read on this one */
LOCAL void file_has( CONST char *path )
{
	T_FSTAT	st;

	if ( fs_stat(path, &st) < EX_OK ) {
		say("err none\n");
	} else {
		char	b[32];

		tm_sprintf((UB *)b, (UB *)"ok %d\n", (INT)st.size);
		say(b);
	}
}

LOCAL void line( CONST char *s )
{
	INT	x, y, x2, y2, b = 0, i, m = 0;

	if ( word(&s, "ready") ) {
		/*
		 * The desktop is up once processes can ask it for things: its
		 * request channel (DT_REQ_NAME) is made after its settings and
		 * programs are taken, which on a slow start is seconds after
		 * this task begins. Until then an open would be refused.
		 */
		TS_UUID	rq;

		for ( i = 0; i < 1000 && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &rq) < E_OK; i++ ) {
			tk_dly_tsk(50);
		}
		/*
		 * and the steps of its start over (the first screen, the windows
		 * it puts up): its loop has come round. A window put up by a step
		 * after a test opened its own would stand in front of it.
		 */
		for ( ; i < 1000 && dt_test_loops() == 0; i++ ) {
			tk_dly_tsk(50);
		}
		say(( i < 1000 ) ? "ok\n" : "err the desktop has no request channel\n");
	} else if ( word(&s, "move") && num(&s, &x, FALSE) && num(&s, &y, FALSE) ) {
		move(x, y);
		say("ok\n");
	} else if ( word(&s, "down") ) {
		(void)num(&s, &b, FALSE);
		ev(HID_EV_BTN_DOWN, (UINT)b, 0);
		say("ok\n");
	} else if ( word(&s, "up") ) {
		(void)num(&s, &b, FALSE);
		ev(HID_EV_BTN_UP, (UINT)b, 0);
		say("ok\n");
	} else if ( word(&s, "click") && num(&s, &x, FALSE) && num(&s, &y, FALSE) ) {
		(void)num(&s, &b, FALSE);
		move(x, y);
		tk_dly_tsk(UT_GAP_MS);
		ev(HID_EV_BTN_DOWN, (UINT)b, 0);
		tk_dly_tsk(UT_GAP_MS);
		ev(HID_EV_BTN_UP, (UINT)b, 0);
		say("ok\n");
	} else if ( word(&s, "clickin") && num(&s, &x, FALSE) && num(&s, &y, FALSE) && num(&s, &b, FALSE) ) {
		/* "clickin DX DY BUTTON TITLE": at DX, DY from the corner of the work area of the window of that name */
		T_WMWIN	w;
		INT	wid = 0;

		for ( i = 0; i < 20 && ( wid = ut_named(skip(s)) ) <= 0; i++ ) {
			tk_dly_tsk(100);
		}
		if ( wid <= 0 || wm_ref(wid, &w) < E_OK ) {
			say("err no such window\n");
		} else {
			move(w.work.left + x, w.work.top + y);
			tk_dly_tsk(UT_GAP_MS);
			ev(HID_EV_BTN_DOWN, (UINT)b, 0);
			tk_dly_tsk(UT_GAP_MS);
			ev(HID_EV_BTN_UP, (UINT)b, 0);
			say("ok\n");
		}
	} else if ( word(&s, "dclick") && num(&s, &x, FALSE) && num(&s, &y, FALSE) ) {
		move(x, y);
		for ( i = 0; i < 2; i++ ) {
			tk_dly_tsk(i == 0 ? UT_GAP_MS : UT_DCLICK_MS);
			ev(HID_EV_BTN_DOWN, 0, 0);
			tk_dly_tsk(UT_GAP_MS);
			ev(HID_EV_BTN_UP, 0, 0);
		}
		say("ok\n");
	} else if ( word(&s, "hold") && num(&s, &x, FALSE) && num(&s, &y, FALSE) ) {
		(void)num(&s, &b, FALSE);
		move(x, y);
		tk_dly_tsk(UT_GAP_MS);
		ev(HID_EV_BTN_DOWN, (UINT)b, 0);
		say("ok\n");
	} else if ( word(&s, "dragn") && num(&s, &x, FALSE) && num(&s, &y, FALSE)
		 && num(&s, &x2, FALSE) && num(&s, &y2, FALSE) ) {
		/*
		 * dragn X Y X2 Y2 STEPS GAP [BUTTON]: a drag made of STEPS
		 * moves GAP ms apart, as a mouse reporting at 1000 / GAP Hz
		 * moves the pointer
		 */
		INT	steps = UT_STEPS, gap = UT_GAP_MS;

		(void)num(&s, &steps, FALSE);
		(void)num(&s, &gap, FALSE);
		(void)num(&s, &b, FALSE);
		if ( steps < 1 ) steps = 1;
		if ( gap < 1 ) gap = 1;
		move(x, y);
		tk_dly_tsk(UT_GAP_MS);
		ev(HID_EV_BTN_DOWN, (UINT)b, 0);
		for ( i = 1; i <= steps; i++ ) {
			tk_dly_tsk(gap);
			move(x + ( x2 - x ) * i / steps, y + ( y2 - y ) * i / steps);
		}
		tk_dly_tsk(UT_GAP_MS * 4);
		ev(HID_EV_BTN_UP, (UINT)b, 0);
		say("ok\n");
	} else if ( word(&s, "drag") && num(&s, &x, FALSE) && num(&s, &y, FALSE)
		 && num(&s, &x2, FALSE) && num(&s, &y2, FALSE) ) {
		(void)num(&s, &b, FALSE);
		move(x, y);
		tk_dly_tsk(UT_GAP_MS);
		ev(HID_EV_BTN_DOWN, (UINT)b, 0);
		for ( i = 1; i <= UT_STEPS; i++ ) {
			tk_dly_tsk(UT_GAP_MS);
			move(x + ( x2 - x ) * i / UT_STEPS, y + ( y2 - y ) * i / UT_STEPS);
		}
		tk_dly_tsk(UT_GAP_MS * 4);
		ev(HID_EV_BTN_UP, (UINT)b, 0);
		say("ok\n");
	} else if ( word(&s, "linkdrag") ) {
		/*
		 * linkdrag WINDOW NAME X Y [BUTTON]: the link to the object
		 * NAME in the window WINDOW dragged from its middle to X, Y,
		 * wherever it stands among the others
		 */
		char		title[WM_TITLE_MAX], name[UT_LINE];
		T_DPRECT	box;

		if ( !token(&s, title, sizeof(title)) || !token(&s, name, sizeof(name))
		  || !num(&s, &x2, FALSE) || !num(&s, &y2, FALSE) ) {
			say("err linkdrag WINDOW NAME X Y\n");
		} else if ( !link_named(title, name, &box) ) {
			say("err no such link\n");
		} else {
			b = 0;
			(void)num(&s, &b, FALSE);
			x = ( box.left + box.right ) / 2;
			y = ( box.top + box.bottom ) / 2;
			move(x, y);
			tk_dly_tsk(UT_GAP_MS);
			ev(HID_EV_BTN_DOWN, (UINT)b, 0);
			for ( i = 1; i <= UT_STEPS; i++ ) {
				tk_dly_tsk(UT_GAP_MS);
				move(x + ( x2 - x ) * i / UT_STEPS, y + ( y2 - y ) * i / UT_STEPS);
			}
			tk_dly_tsk(UT_GAP_MS * 4);
			ev(HID_EV_BTN_UP, (UINT)b, 0);
			say("ok\n");
		}
	} else if ( word(&s, "key") && num(&s, &x, TRUE) ) {
		(void)num(&s, &m, TRUE);
		ev(HID_EV_KEY_DOWN, (UINT)x, (UINT)m);
		tk_dly_tsk(UT_GAP_MS);
		ev(HID_EV_KEY_UP, (UINT)x, (UINT)m);
		say("ok\n");
	} else if ( word(&s, "keydown") && num(&s, &x, TRUE) ) {
		/* held until its keyup: keys pressed together, a shift held over others and over the pointer's presses */
		(void)num(&s, &m, TRUE);
		ut_held = (UINT)m;
		ev(HID_EV_KEY_DOWN, (UINT)x, (UINT)m);
		say("ok\n");
	} else if ( word(&s, "keyup") && num(&s, &x, TRUE) ) {
		(void)num(&s, &m, TRUE);
		ut_held = (UINT)m;		/* the modifiers still held after it */
		ev(HID_EV_KEY_UP, (UINT)x, (UINT)m);
		say("ok\n");
	} else if ( word(&s, "text") ) {
		s = skip(s);
		for ( ; *s != 0; s++ ) {
			BOOL	sh;
			UINT	u = usage_of(*s, &sh);

			if ( u == 0 ) continue;
			ev(HID_EV_KEY_DOWN, u, sh ? HID_MOD_LSHIFT : 0);
			tk_dly_tsk(UT_GAP_MS);
			ev(HID_EV_KEY_UP, u, sh ? HID_MOD_LSHIFT : 0);
			tk_dly_tsk(UT_GAP_MS);
		}
		say("ok\n");
	} else if ( word(&s, "wheel") && num(&s, &x, FALSE) ) {
		T_HIDEV	e;

		knl_memset(&e, 0, sizeof(e));
		e.type = HID_EV_WHEEL;
		e.code = HID_WHEEL_V;
		e.x = ut_x;
		e.y = ut_y;
		e.dz = x;
		inject(&e);
		say("ok\n");
	} else if ( ( b = word(&s, "sysnoteo") ) || word(&s, "sysnote") ) {
		char	key[40];
		TS_UUID	o;
		BOOL	has_obj = FALSE, ok = TRUE;

		/* "sysnoteo UUID ...": about that object (its 〈開く〉 opens it) */
		if ( b ) {
			ok = has_obj = (BOOL)( token(&s, key, sizeof(key)) && ts_str_to_uuid(key, &o) >= E_OK );
		}
		if ( ok && num(&s, &x, FALSE) && token(&s, key, sizeof(key)) && *skip(s) != 0 ) {
			knl_sys_note(x, key, NULL, has_obj ? &o : NULL, skip(s), "UITEST から出した知らせです");
			say("ok\n");
		} else {
			say("err sysnote LEVEL KEY TITLE\n");
		}
	} else if ( word(&s, "accpos") ) {
		accpos_say(skip(s));
	} else if ( word(&s, "mkpkg") ) {
		mkpkg_say();
	} else if ( word(&s, "mktree") ) {
		mktree_say();
	} else if ( word(&s, "proginstq") ) {
		prog_ask(skip(s), 3);
	} else if ( word(&s, "proginstf") ) {
		prog_ask(skip(s), 4);
	} else if ( word(&s, "sysup") ) {
		sysup_ask(skip(s));
	} else if ( word(&s, "fileobj") ) {
		file_obj(s);
	} else if ( word(&s, "cpfile") ) {
		cp_file(s);
	} else if ( word(&s, "lastput") ) {
		last_put();
	} else if ( word(&s, "mkjunk") ) {
		mk_junk(s);
	} else if ( word(&s, "rmobj") ) {
		rm_obj(s);
	} else if ( word(&s, "bksave") ) {
		bk_save_ask(s);
	} else if ( word(&s, "bkrest") ) {
		bk_rest_ask(s);
	} else if ( word(&s, "progres") ) {
		progres_say();
	} else if ( word(&s, "adminpanels") ) {
		adminpanels_say();
	} else if ( word(&s, "progrm") ) {
		prog_ask(skip(s), 0);
	} else if ( word(&s, "proginst") ) {
		prog_ask(skip(s), 1);
	} else if ( word(&s, "refs") ) {
		prog_ask(skip(s), 2);
	} else if ( word(&s, "emurom") ) {
		ut_emurom();
	} else if ( word(&s, "emuromx") ) {
		ut_emuromx(s);
	} else if ( word(&s, "linkbig") ) {
		linkbig(s);
	} else if ( word(&s, "linkpath") ) {
		linkpath(s);
	} else if ( word(&s, "pfig") ) {
		pfig("basic-figure-editor", skip(s));
	} else if ( word(&s, "pdoc") ) {
		pfig("basic-text-editor", skip(s));
	} else if ( word(&s, "pcab") ) {
		pfig("virtual-object-list", skip(s));
	} else if ( word(&s, "openapp") ) {
		open_app(s);
	} else if ( word(&s, "session") ) {
		ut_session(s);
	} else if ( word(&s, "login") ) {
		ut_login(s);
	} else if ( word(&s, "mkuser") ) {
		ut_mkuser(s);
	} else if ( word(&s, "firstobj") ) {
		ut_firstobj();
	} else if ( word(&s, "openputlink") ) {
		open_put_link();
	} else if ( word(&s, "openput") ) {
		open_put();
	} else if ( word(&s, "open") ) {
		open_obj(skip(s));
	} else if ( word(&s, "info") ) {
		info_obj(skip(s));
	} else if ( word(&s, "apps") ) {
		set_apps(s);
	} else if ( word(&s, "runarg") ) {
		run_arg(s);
	} else if ( word(&s, "run") ) {
		run_prog(s);
	} else if ( word(&s, "sdnstart") ) {
		sdn_start();
	} else if ( word(&s, "filehas") ) {
		file_has(skip(s));
	} else if ( word(&s, "poweroff") ) {
		say("ok\n");
		(void)dt_tagent_power(0);
	} else if ( word(&s, "offlimit") && num(&s, &x, FALSE) ) {
		knl_off_limit((UW)x, 0);	/* the going off not finished in time, with nothing going off */
		say("ok\n");
	} else if ( word(&s, "reboot") ) {
		say("ok\n");
		(void)dt_tagent_power(1);
	} else if ( word(&s, "win") ) {
		find_win(skip(s));
	} else if ( word(&s, "wins") ) {
		all_wins();
	} else if ( word(&s, "nwin") ) {
		count_wins(skip(s));
	} else if ( word(&s, "front") ) {
		front_check(s);
	} else if ( word(&s, "focus") ) {
		focus_check(s);
	} else if ( word(&s, "menu") ) {
		menu_check(s);
	} else if ( word(&s, "hidden") ) {
		hidden_check(s);
	} else if ( word(&s, "wait") && num(&s, &x, FALSE) ) {
		tk_dly_tsk(( x > 0 ) ? x : 0);
		say("ok\n");
	} else if ( word(&s, "idle") ) {
		tk_dly_tsk(150);
		say("ok\n");
	} else if ( word(&s, "lag") && num(&s, &x, FALSE) ) {
		lag(x);
	} else if ( word(&s, "svcstat") ) {
		svc_stat();
	} else if ( word(&s, "stkuse") ) {
		/* the deepest use of every stack, to the console (design 4.7.7) */
#if CNF_STK_USAGE
		IMPORT void knl_stk_usage_say( void );

		knl_stk_usage_say();
#endif
		say("ok\n");
	} else if ( word(&s, "waits") ) {
		waits_say();
	} else if ( word(&s, "pnstat") ) {
		/* the panels drawn whole, and the builds that read the windows while one was drawn */
		IMPORT volatile UW	knl_pn_draws, knl_wm_torn;
		static UW		pn_was, torn_was;
		char			b[48];
		INT			k = 0;
		UW			d = knl_pn_draws, t = knl_wm_torn;

		b[k++] = 'o';  b[k++] = 'k';  b[k++] = ' ';
		put_num(b, &k, (INT)( d - pn_was ));  b[k++] = ' ';
		put_num(b, &k, (INT)( t - torn_was ));
		b[k++] = '\n';
		b[k] = 0;
		pn_was = d;
		torn_was = t;
		say(b);
	} else if ( word(&s, "stat") ) {
		ut_stat();
	} else if ( word(&s, "xmlopen") ) {
		xml_open(skip(s));
	} else if ( word(&s, "xmlbig") ) {
		xml_big();
	} else if ( word(&s, "xml") ) {
		xml_keep(skip(s));
	} else if ( word(&s, "redraw") ) {
		redraw_ask();
	} else if ( word(&s, "mkbig") ) {
		make_big(s);
	} else if ( word(&s, "mktacl") ) {
		make_tacl(skip(s));
	} else if ( word(&s, "ftdef") ) {
		ftdef();
	} else if ( word(&s, "sum") ) {
		rec_sum(s);
	} else if ( word(&s, "objects") ) {
		objects_say(s);
	} else if ( word(&s, "paper") ) {
		paper_say(s);
	} else if ( word(&s, "mark") ) {
		ut_mark = ut_now();
		say("ok\n");
	} else if ( word(&s, "waitwin") ) {
		wait_win(s);
	} else if ( word(&s, "sync") ) {
		sync_desk(s);
	} else if ( word(&s, "stall") ) {
		stall_desk(TRUE);
	} else if ( word(&s, "unstall") ) {
		stall_desk(FALSE);
	} else if ( word(&s, "lkstat") ) {
		lock_stat();
	} else if ( word(&s, "dtpanel") ) {
		panel_up(s);
	} else if ( word(&s, "kanji") ) {
		kanji_up(s);
	} else if ( word(&s, "wifitest") ) {
		if ( knl_wifi_test_card != NULL ) {
			knl_wifi_test_card();
			say("ok\n");
		} else {
			say("err no wifi\n");
		}
	} else if ( word(&s, "look") && num(&s, &x, FALSE) && num(&s, &y, FALSE) ) {
		if ( wm_set_look((UINT)x, (UW)y) >= E_OK ) {
			(void)wm_composite();
			say("ok\n");
		} else {
			say("err look\n");
		}
	} else {
		say("err what\n");
	}
}

/* One line at a time, whichever way it came (a mutex, TA_INHERIT) */
LOCAL ID	ut_one = 0;

LOCAL void one_line( CONST char *s, void (*sink)( CONST char *answer ) )
{
	if ( ut_one > 0 ) (void)tk_loc_mtx(ut_one, TMO_FEVR);
	say("> ");			/* what came, in the log beside what was answered */
	say(s);
	say("\n");
	ut_sink = sink;
	line(s);
	ut_sink = NULL;
	if ( ut_one > 0 ) (void)tk_unl_mtx(ut_one);
}

#ifdef USE_TESTAGENT
EXPORT void dt_uitest_line( CONST char *s, void (*sink)( CONST char *answer ) )
{
	one_line(s, sink);
}
#endif

#ifdef USE_UT_SERIAL
LOCAL void ut_task( INT stacd, void *exinf )
{
	char	buf[UT_LINE];
	UB	c;
	INT	n = 0;
	SZ	asz = 0;
	TMO	tmo = 200;

	(void)stacd;
	(void)exinf;
	(void)tk_swri_dev(ut_dd, TDN_SER_RCVTMO, &tmo, sizeof(tmo), &asz);
	tm_printf((UB *)"uitest: ready\n");
	for ( ;; ) {
		asz = 0;
		if ( tk_srea_dev(ut_dd, 0, &c, 1, &asz) < E_OK || asz == 0 ) {
			continue;
		}
		if ( c == '\r' ) continue;
		if ( c != '\n' ) {
			if ( n < UT_LINE - 1 ) buf[n++] = (char)c;
			continue;
		}
		buf[n] = 0;
		n = 0;
		one_line(buf, NULL);
	}
}
#endif /* USE_UT_SERIAL */

EXPORT void dt_uitest_start( void )
{
#ifdef USE_UT_SERIAL
	T_CTSK	ct;
	ID	tid;
#endif
	T_CMTX	cs;

	knl_memset(&cs, 0, sizeof(cs));
	cs.mtxatr = TA_INHERIT;
	ut_one = tk_cre_mtx(&cs);
#ifdef USE_TESTAGENT
	dt_tagent_start();
#endif
#ifdef USE_UT_SERIAL
	ut_dd = tk_opn_dev((UB *)"serb", TD_UPDATE);
	if ( ut_dd <= 0 ) {
		tm_printf((UB *)"uitest: no second serial port\n");
		return;
	}
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)ut_task;
	ct.itskpri = 6;		/* above the desktop, which may be busy for a while; it mostly waits on the port */
	ct.stksz = 32768;	/* it draws windows (linkbig): the letters of a CFF face are made on this stack */
	tid = tk_cre_tsk(&ct);
	if ( tid > 0 ) {
		(void)tk_sta_tsk(tid, 0);
	}
#endif /* USE_UT_SERIAL */
}

#else

EXPORT void dt_uitest_start( void )
{
}

EXPORT void dt_uitest_poll( void )
{
}

EXPORT void dt_uitest_idle( void )
{
}

#endif /* USE_UITEST */
