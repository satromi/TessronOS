/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	uconf.c
 *	The person's settings, as ユーザ環境設定 left them (design 16.5.23)
 *
 *	The user information object (SYSDEF_CONF_USER) keeps in its record 1
 *	a line for each thing the accessory sets (lib/libconf's table): the
 *	times, sizes and switches of the pointer, the keyboard, the screen
 *	and the sound, which are entries of the look table, and the name of
 *	the person who uses the machine. They are taken once the store is
 *	there; the look table's entries are what the window layer, the
 *	keyboard and the pointer read as they go, so nothing else is told.
 *	The name is taken once for each person: a name changed is the
 *	machine's from its next start, as the accessory says.
 *
 *	The machine's settings (SYSDEF_CONF_DEV) are taken here too: the
 *	keyboard's kind and the mode it starts in, and the output the sound
 *	plays on (SOUND_OUT). The network's are the network layer's
 *	(so_conf.c). The colour scheme and the wallpaper are each person's,
 *	in the look of their own object in USERS (usres.conf.look); the
 *	machine's own lines of them are the login screen's.
 *
 *	The objects are watched once taken: a program that writes one of
 *	them -- a settings accessory -- has it taken again, as a notice of
 *	the change (OB_E_CHANGE) reaches a task of this file. Nobody asks
 *	the system to take them; writing them is enough. Each time another
 *	session is made the active one (knl_ses_hook, and wm_conf_follow from
 *	the desktop), the new person's ユーザ情報 is taken -- what it does not
 *	say back at the defaults, not left as the one before set it -- and
 *	their objects are watched in place of the one before's.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/keymap.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/conf.h>
#include <ts/sysdef.h>
#include <ts/om.h>
#include <ts/hid.h>
#include <ts/so.h>
#include <ts/lockup.h>
#include <ts/xf.h>
#include <ts/cpuclk.h>
#include <ts/snd.h>
#include "obj/obj.h"
#include <ts/dlog.h>
#include <ts/sysnote.h>

LOCAL UB	user_name[CF_VAL_MAX];	/* UTF-8, the whole value of its line (a value is CF_VAL_MAX at most) */
LOCAL BOOL	user_named = FALSE;

/*
 * A settings object opened. Writing one is exclusive, and the objects
 * are read and written by several at once -- the watcher reading what
 * was just written, the mixer's keeper, a program setting the keyboard
 * -- each for a moment: one that finds it busy waits for that moment
 * (up to a second) rather than failing.
 */
#define CONF_BUSY_TRIES	100
#define CONF_BUSY_MS	10

LOCAL ID conf_open( CONST TS_UUID *u, UINT ops )
{
	ID	key;
	INT	i;

	/* a writer keeps other writers out, not the readers (each record is replaced whole) */
	if ( ( ops & ( OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRWR ) ) != 0 ) {
		ops |= OB_O_WEXCL;
	}
	for ( i = 0; ; i++ ) {
		key = ob_opn_obj(u, ops);
		if ( key != E_BUSY || i >= CONF_BUSY_TRIES ) {
			return key;
		}
		tk_dly_tsk(CONF_BUSY_MS);
	}
}

/*
 * A settings object's record read whole, however long, into a buffer of
 * its own (*p_text, Kfree it): its length or an error. The object is the
 * one システム links with role, fixed by default (knl_sys_find).
 */
LOCAL INT conf_text_of( CONST char *role, CONST char *fixed, UB **p_text )
{
	TS_UUID	u;
	ID	key;
	INT	len;

	*p_text = NULL;
	if ( !knl_sys_find(role, fixed, &u) ) {
		return E_SYS;
	}
	key = conf_open(&u, OB_OP_READ);
	if ( key < E_OK ) {
		return (INT)key;
	}
	len = knl_ob_rea_all(key, 1, 0, p_text, NULL);
	ob_cls_obj(key);
	return len;
}

/*
 * A setting that names an object is a link of the settings object's
 * record 0, told by its relationship (cf_link_get, ts/conf.h): the
 * object the link with role points at.
 */
EXPORT BOOL knl_conf_link_get( CONST char *uuid, CONST char *role, TS_UUID *p_u )
{
	TS_UUID	u;
	ID	key;
	UB	*text = NULL;
	INT	len;
	BOOL	hit;

	if ( ts_str_to_uuid(uuid, &u) < E_OK ) return FALSE;
	key = conf_open(&u, OB_OP_READ);
	if ( key < E_OK ) return FALSE;
	len = knl_ob_rea_all(key, 0, 0, &text, NULL);
	ob_cls_obj(key);
	hit = (BOOL)( len > 0 && cf_link_get(text, len, role, p_u) );
	if ( text != NULL ) Kfree(text);
	return hit;
}

/*
 * The link with role set to point at target, in place of the one there
 * or as a paragraph of its own after label; counted in, and the object
 * it pointed at before counted out, where the store does not count
 */
EXPORT ER knl_conf_link_put( CONST char *uuid, CONST char *role, CONST TS_UUID *target, CONST char *label )
{
	TS_UUID	u, vobj, old;
	T_OBREF	r;
	ID	key;
	UB	*text = NULL;
	INT	len, cap = 0, n;
	SZ	asz = 0;
	ER	er;
	static CONST TS_UUID zero;

	if ( ts_str_to_uuid(uuid, &u) < E_OK || ts_gen_uuid(&vobj) < E_OK ) return E_SYS;
	key = conf_open(&u, OB_OP_READ | OB_OP_WRITE);
	if ( key < E_OK ) return (ER)key;
	len = knl_ob_rea_all(key, 0, 640, &text, &cap);
	if ( len < 0 ) {
		ob_cls_obj(key);
		return (ER)len;
	}
	n = cf_link_put(text, len, cap, role, target, &vobj, label, &old);
	/* replaced in one change: a reader, let in meanwhile, sees the old record or the new one */
	er = ( n == -2 ) ? E_OBJ : ( n < 0 ) ? E_LIMIT : ob_rpl_rec(key, 0, text, (SZ)n);
	(void)asz;
	ob_cls_obj(key);
	Kfree(text);
	if ( er >= E_OK && ob_ref_obj(&u, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) == 0 ) {
		if ( ts_uuid_cmp(&old, target) != 0 ) {
			(void)ob_lnk_obj(target);
			if ( ts_uuid_cmp(&old, &zero) != 0 ) (void)ob_unl_obj(&old);
		}
	}
	return er;
}

/* Every link with role there: how many, up to max of them put in buf */
EXPORT INT knl_conf_links_get( CONST char *uuid, CONST char *role, TS_UUID *buf, INT max )
{
	TS_UUID	u, one;
	ID	key;
	UB	*text = NULL;
	INT	len, n = 0;

	if ( ts_str_to_uuid(uuid, &u) < E_OK ) return 0;
	key = conf_open(&u, OB_OP_READ);
	if ( key < E_OK ) return 0;
	len = knl_ob_rea_all(key, 0, 0, &text, NULL);
	ob_cls_obj(key);
	while ( len > 0 && cf_link_nth(text, len, role, n, &one) ) {
		if ( buf != NULL && n < max ) buf[n] = one;
		n++;
	}
	if ( text != NULL ) Kfree(text);
	return n;
}

/*
 * A link with role to target added, or taken out, of a list of objects
 * there; counted in or out where the store does not count, as
 * knl_conf_link_put does
 */
LOCAL ER conf_list_change( CONST char *uuid, CONST char *role, CONST TS_UUID *target, CONST char *label, BOOL add )
{
	TS_UUID	u, vobj;
	T_OBREF	r;
	ID	key;
	UB	*text = NULL;
	INT	len, cap = 0, n;
	ER	er;

	if ( ts_str_to_uuid(uuid, &u) < E_OK || ts_gen_uuid(&vobj) < E_OK ) return E_SYS;
	key = conf_open(&u, OB_OP_READ | OB_OP_WRITE);
	if ( key < E_OK ) return (ER)key;
	len = knl_ob_rea_all(key, 0, 640, &text, &cap);
	if ( len < 0 ) {
		ob_cls_obj(key);
		return (ER)len;
	}
	n = add ? cf_link_add(text, len, cap, role, target, &vobj, label) : cf_link_drop(text, len, role, target);
	er = ( n == -2 ) ? E_NOEXS : ( n == -1 ) ? E_LIMIT : ( n == len ) ? E_OK : ob_rpl_rec(key, 0, text, (SZ)n);
	ob_cls_obj(key);
	Kfree(text);
	if ( er >= E_OK && n != len && ob_ref_obj(&u, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) == 0 ) {
		(void)( add ? ob_lnk_obj(target) : ob_unl_obj(target) );
	}
	return er;
}

EXPORT ER knl_conf_link_add( CONST char *uuid, CONST char *role, CONST TS_UUID *target, CONST char *label )
{
	return conf_list_change(uuid, role, target, label, TRUE);
}

EXPORT ER knl_conf_link_drop( CONST char *uuid, CONST char *role, CONST TS_UUID *target )
{
	return conf_list_change(uuid, role, target, "", FALSE);
}

/*
 * The system's objects, found from the root システム (SYSDEF_SYSTEM_BOX,
 * the one identity the code is sure of) by the relationships of its
 * links: what the root links to with the relationship role. A root
 * whose link has gone, or one made before the links had relationships,
 * still answers: the identity each object was made with is the
 * default, and knl_sys_mark gives the links their relationships, or
 * puts a link that has gone back, at the start.
 */
LOCAL CONST struct {
	CONST char	*role;
	CONST char	*fixed;
} sys_roles[] = {
	{ SYSROLE_DEFS,		SYSDEF_BOX },
	{ SYSROLE_PROGS,	SYSDEF_PROG_BOX },
	{ SYSROLE_ACCS,		SYSDEF_ACC_BOX },
	{ SYSROLE_FONTS,	SYSDEF_FONT_BOX },
	{ SYSROLE_WALLS,	SYSDEF_WALL_BOX },
	{ SYSROLE_LEARN,	SYSDEF_LEARN_BOX },
	{ SYSROLE_DICTS,	SYSDEF_DICT_BOX },
	{ SYSROLE_XFCONV,	SYSDEF_XFCONV_BOX },
	{ SYSROLE_CALENDAR,	SYSDEF_CALENDAR },
	{ SYSROLE_CONF_NET,	SYSDEF_CONF_NET },
	{ SYSROLE_CONF_DEV,	SYSDEF_CONF_DEV },
	{ SYSROLE_CONF_USER,	SYSDEF_CONF_USER },
	{ SYSROLE_SOUNDS,	SYSDEF_SND_BOX },
	{ SYSROLE_CERTS,	SYSDEF_CA_CERTS },
	{ SYSROLE_ROOT,		SYSDEF_ROOT },
	{ SYSROLE_PROCS,	SYSDEF_PROC },		/* kept in memory by the process manager */
	{ SYSROLE_DEVS,		SYSDEF_DEVLIST },	/* and by the device manager */
	{ SYSROLE_USRES,	SYSDEF_USRES },		/* the users' own objects (design 8.7.7) */
};

EXPORT BOOL knl_sys_find( CONST char *role, CONST char *fixed, TS_UUID *p_u )
{
	T_OBREF	r;

	/* ユーザ情報, 小物の設定, 機能の設定: the person's own, in USERS (design 8.7.7) */
	if ( knl_usres_sys(role, p_u) ) {
		return TRUE;
	}
	/* the asker's own session (design 8.7.8): no link of システム, kept by the kernel */
	if ( knl_ses_sys(role, p_u) ) {
		return TRUE;
	}
	if ( role != NULL && knl_conf_link_get(SYSDEF_SYSTEM_BOX, role, p_u) && ob_ref_obj(p_u, &r) >= E_OK ) {
		return TRUE;
	}
	return (BOOL)( fixed != NULL && ts_str_to_uuid(fixed, p_u) >= E_OK );
}

/* The same for a program (TSN_OB_FND_SYS), and for the kernel by the name it has there */
EXPORT ER ob_fnd_sys( CONST char *role, CONST char *dflt, TS_UUID *p_uuid )
{
	TS_UUID	u;

	if ( role == NULL || p_uuid == NULL ) return E_PAR;
	if ( !knl_sys_find(role, dflt, &u) ) return E_NOEXS;
	*p_uuid = u;
	return E_OK;
}

EXPORT CONST char *knl_sys_id( CONST char *role, CONST char *fixed, char *buf )
{
	TS_UUID	u;

	if ( !knl_sys_find(role, fixed, &u) || ts_uuid_to_str(&u, buf, TS_UUID_STRLEN + 1) < E_OK ) {
		return fixed;
	}
	return buf;
}

EXPORT void knl_sys_mark( void )
{
	TS_UUID	root, u, any;
	T_OBREF	r;
	ID	key;
	UB	*text = NULL;
	INT	len, cap = 0, n;
	SZ	asz = 0;
	UINT	i;
	BOOL	wrote = FALSE;

	if ( ts_str_to_uuid(SYSDEF_SYSTEM_BOX, &root) < E_OK ) return;
	key = conf_open(&root, OB_OP_READ | OB_OP_WRITE);
	if ( key < E_OK ) return;			/* a root no one may write: read as it is */
	len = knl_ob_rea_all(key, 0, 64 * 40, &text, &cap);
	for ( i = 0; len >= 0 && i < sizeof(sys_roles) / sizeof(sys_roles[0]); i++ ) {
		if ( cf_link_get(text, len, sys_roles[i].role, &any) ) continue;
		if ( ts_str_to_uuid(sys_roles[i].fixed, &u) < E_OK || ob_ref_obj(&u, &r) < E_OK ) continue;
		n = cf_link_tag(text, len, cap, &u, sys_roles[i].role);
		if ( n == -2 ) {
			TS_UUID	vobj;

			/* the link gone: put back, and counted where the store does not count */
			if ( ts_gen_uuid(&vobj) < E_OK ) continue;
			n = cf_link_put(text, len, cap, sys_roles[i].role, &u, &vobj, "", NULL);
			if ( n >= 0 && ob_ref_obj(&root, &r) >= E_OK && ( r.flags & OB_F_AUTOREF ) == 0 ) {
				(void)ob_lnk_obj(&u);
			}
			if ( n >= 0 ) DLOG(WM, (UB *)"uconf: the link to %s put back in システム\n", sys_roles[i].role);
		}
		if ( n >= 0 && n != len ) {
			len = n;
			wrote = TRUE;
		}
	}
	if ( wrote ) {
		(void)ob_rpl_rec(key, 0, text, (SZ)len);	/* whole: a reader sees the old record or the new one */
		(void)asz;
	}
	ob_cls_obj(key);
	if ( text != NULL ) Kfree(text);
}

/*
 * A value of the record copied out whole, however long, as a string in
 * a buffer of its own (Kfree it): a list such as CPU_CHORE or KBMAP is
 * never cut to a buffer's size. NULL when there is no such line, or no
 * memory.
 */
LOCAL char *conf_dup( CONST UB *text, INT len, CONST char *key )
{
	CONST UB	*v;
	INT		n;
	char		*s;

	if ( !cf_find(text, len, key, 0, &v, &n) ) {
		return NULL;
	}
	s = (char *)Kmalloc((SZ)n + 1);
	if ( s != NULL ) {
		knl_memcpy(s, v, n);
		s[n] = '\0';
	}
	return s;
}

/*
 * The keyboard's and the pointer's attributes as the look table has
 * them, given to the device layer, which takes every report through
 * them: called whenever one of their entries is written. They are
 * written to the input object 入力 (OB_IN_ATTR), as whoever set the
 * entry -- the kernel, or the administrator's program that asked --
 * and directly only before the object layer is up.
 */
EXPORT void knl_input_sync( void )
{
	T_HIDATTR	a;
	ID		key;

	knl_memset(&a, 0, sizeof(a));
	a.pd_on = (UINT)wm_num(LK_PD_ON, 0);
	a.pd_off = (UINT)wm_num(LK_PD_OFF, 0);
	a.speed = (UINT)wm_num(LK_PD_SPEED, 12);
	a.accel = (UINT)wm_num(LK_PD_ACCEL, 7);
	a.main = (UINT)wm_num(LK_PD_MAIN, 0);
	a.absolute = (UINT)wm_num(LK_PD_ABS, 1);
	a.middbl = (UINT)wm_num(LK_PD_MIDDBL, 1);
	a.key_on = (UINT)wm_num(LK_KEY_ON, 0);
	a.key_off = (UINT)wm_num(LK_KEY_OFF, 0);
	a.key_sim = (UINT)wm_num(LK_KEY_SIM, 0);
	a.krp = (UINT)wm_num(LK_KRP, 1);
	a.krp_start = (UINT)wm_num(LK_KRP_START, 800);
	a.krp_int = (UINT)wm_num(LK_KRP_INT, 100);
	a.sclk = (UINT)wm_num(LK_SCLK, 0);
	a.tshift = (UINT)wm_num(LK_TSHIFT, 0);
	a.tch_off = ( wm_num(LK_TCH_ON, 1) == 0 );
	a.tch_dbl = (UINT)wm_num(LK_TCH_DBL, 50);
	a.tch_hold = (UINT)wm_num(LK_TCH_HOLD, 1000);
	a.tch_noscr = ( wm_num(LK_TCH_SCR, 1) == 0 );
	a.tch_scr = (UINT)wm_num(LK_TCH_STEP, 100);
	key = ob_opn_obj(&ob_uuid_input, OB_OP_WRITE);
	if ( key > 0 ) {
		(void)ob_wri_rec(key, OB_IN_ATTR, 0, &a, sizeof(a), NULL);
		(void)ob_cls_obj(key);
	} else if ( key == E_NOEXS ) {
		(void)ts_hid_setattr(&a);	/* before there are objects */
	}
}

/*
 * Whose ユーザ情報 the settings now in the look table are (conf_who): the
 * person they were last taken for. The ユーザ情報 read is that of the
 * person the reader works for (knl_usres_sys): the active session's for
 * the watcher.
 */
LOCAL TS_UUID	conf_who;
LOCAL BOOL	conf_who_ok = FALSE;

LOCAL void conf_person( TS_UUID *u )
{
	ID		pid = ts_get_pid();
	CONST T_OBCRD	*crd = ( pid > 0 ) ? knl_ob_crd_of(pid) : knl_ses_crd(knl_ses_of(0));

	*u = ( crd != NULL ) ? crd->user : ob_user_system;
}

/* Whether the settings in the look table are another person's than the one the reader works for */
LOCAL BOOL conf_moved( void )
{
	TS_UUID	u;

	conf_person(&u);
	return (BOOL)( !conf_who_ok || ts_uuid_cmp(&u, &conf_who) != 0 );
}

EXPORT ER wm_conf_apply( void )
{
	UB	*text;
	char	v[CF_VAL_MAX];
	INT	len, i, n, got = 0;
	TS_UUID	who;
	BOOL	moved;

	conf_person(&who);
	/* the first taking finds the table as the system starts it, which is what nothing said leaves */
	moved = (BOOL)( conf_who_ok && ts_uuid_cmp(&who, &conf_who) != 0 );
	len = conf_text_of(SYSROLE_CONF_USER, SYSDEF_CONF_USER, &text);
	if ( len < 0 ) {
		return (ER)len;
	}
	conf_who = who;
	conf_who_ok = TRUE;
	if ( moved ) {
		/* another person's: the name and what their ユーザ情報 does not say are not the one before's */
		user_name[0] = 0;
		user_named = FALSE;
	}
	for ( i = 0; i < cf_user_nitem; i++ ) {
		CONST CF_ITEM	*it = &cf_user_items[i];

		if ( !cf_get(text, len, it->key, 0, v, sizeof(v)) ) {
			if ( moved ) (void)knl_look_setting(it->look, (UW)it->dflt);
			continue;
		}
		n = cf_num(v, it->dflt);
		if ( n < it->lo ) n = it->lo;
		if ( n > it->hi ) n = it->hi;
		(void)knl_look_setting(it->look, (UW)n);
		got++;
	}
	if ( !user_named && cf_get(text, len, CF_USER_NAME, 0, v, sizeof(v)) ) {
		for ( i = 0; v[i] != 0 && i < (INT)sizeof(user_name) - 1; i++ ) {	/* v holds no more than this */
			user_name[i] = (UB)v[i];
		}
		user_name[i] = 0;
		user_named = TRUE;
	}
	Kfree(text);
	knl_input_sync();
	DLOG(WM, (UB *)"user: %d settings taken, the user is \"%s\"\n", got, user_name);
	return E_OK;
}

IMPORT void	knl_pm_policy( INT button_sleep, INT lid_sleep ) __attribute__((weak));

/*
 * The processors' clock: at most CPU_MHZ MHz, 0 the most the firmware
 * allows; with no line, or one that is not a number, CPU_MHZ_DEFAULT
 * (cpuclk.c).
 */
LOCAL void cpu_conf( CONST UB *text, INT len )
{
	char	v[CF_VAL_MAX];
	INT	n = CPU_MHZ_DEFAULT;

	if ( cf_get(text, len, "CPU_MHZ", 0, v, sizeof(v)) ) {
		n = cf_num(v, CPU_MHZ_DEFAULT);
		if ( n < 0 ) n = CPU_MHZ_DEFAULT;
	}
	(void)knl_cpu_limit((UW)n);

	/*
	 * The processors' roles (design 4.5): CPU_CHORE those for the
	 * system's chores, which take the devices' interrupts (PRC 1
	 * always), CPU_RT those kept for real time, which take none. No
	 * line: PRC 1 alone, and none for real time.
	 */
	{
		char	*c = conf_dup(text, len, "CPU_CHORE"), *r = conf_dup(text, len, "CPU_RT");

		(void)knl_cpu_roles_text(( c != NULL ) ? c : "", ( r != NULL ) ? r : "");
		if ( c != NULL ) Kfree(c);
		if ( r != NULL ) Kfree(r);
	}
}

/*
 * The same at the start, as soon as the store is there: the clock is
 * not to wait for the desktop, which takes all the settings later.
 */
EXPORT ER wm_cpu_conf_apply( void )
{
	UB	*text;
	INT	len;

	len = conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len >= 0 ) {
		cpu_conf(text, len);
		Kfree(text);
	}
	return ( len < 0 ) ? (ER)len : E_OK;
}

/*
 * The machine's settings: KBTYPE 0x41 or 0x40 (a Japanese or an English
 * keyboard), KBMODE (the input mode the desktop starts in: 0 かな, 1
 * 英数), the windows' look (WIN_*, cf_look_items), the watchdog (WATCHDOG
 * seconds, 0 off) and the processors' clock (CPU_MHZ). A line not there
 * leaves what is, but for the watchdog and the clock, which go back to
 * their defaults. Its SCHEME and WALLPAPER lines are drawn only while
 * nobody is at the machine (wm_look_apply).
 */

/*
 * The mixer's settings (include/ts/snd.h): the whole's volume as
 * "SOUND_VOL left right mute", each program's as "SOUND_APP uuid volume
 * mute", a line each, and the microphone's of each kind of input that
 * had its volume set as "SOUND_MIC kind volume mute ...", three words a
 * kind (usb, i2s, hda, bt) in one line. Taken as they are read, without being kept again;
 * the mixer has them kept, a second after they last changed, by
 * snd_keep. There are as many SOUND_APP lines as programs have had
 * a volume kept.
 */

/*
 * The mixer's lines as they were last kept or taken, summed. The
 * watcher takes them again only when they are not those: a write of
 * another line (the keyboard's, the output chosen), or the mixer's own
 * keeping, leaves them as the mixer had them a moment before, and a
 * volume or a mute changed since -- before the watcher came round, or
 * before the second the keeper waits -- would be set back by them and
 * then never kept, the mixer being set from the settings without
 * keeping them again.
 */
LOCAL UW	snd_lines_last = 0;

LOCAL UW snd_lines_sum( CONST UB *text, INT len )
{
	char	v[CF_VAL_MAX];
	UW	h = 2166136261U;
	INT	k, i;

	for ( k = -2; ; k++ ) {
		if ( !cf_get(text, len, ( k == -2 ) ? "SOUND_VOL" : ( k == -1 ) ? "SOUND_MIC" : "SOUND_APP",
			     ( k < 0 ) ? 0 : k, v, sizeof(v)) ) {
			if ( k >= 0 ) {
				break;
			}
			v[0] = 0;
		}
		for ( i = 0; v[i] != 0; i++ ) {
			h = ( h ^ (UB)v[i] ) * 16777619U;
		}
		h = ( h ^ '\n' ) * 16777619U;
	}
	return h;
}

LOCAL void snd_keep( void );

/*
 * The lines of the output chosen and of the stream kept going (SOUND_OUT,
 * SOUND_KEEP), as the mixer's: taken for a write the watcher heard of
 * only when the line is not the one taken last. Choosing an output or
 * keeping the stream through the system object's record 8 does not write
 * the settings, so a write of another line (the mixer's keeper saving
 * SOUND_VOL) would otherwise set them back to what the settings hold.
 * A sum of the line's value, read whole (an id has no length of its own),
 * and another for no line.
 */
LOCAL UW	snd_out_last = 0, snd_keep_last = 0;

LOCAL UW line_sum( CONST UB *text, INT len, CONST char *key, CONST UB **p_v, INT *p_vlen )
{
	UW	h = 2166136261U;
	INT	i;

	if ( !cf_find(text, len, key, 0, p_v, p_vlen) ) {
		*p_v = NULL;
		*p_vlen = 0;
		return 1;			/* no line */
	}
	for ( i = 0; i < *p_vlen; i++ ) {
		h = ( h ^ (*p_v)[i] ) * 16777619U;
	}
	return ( h == 1 ) ? 2 : h;
}

/* SOUND_OUT and SOUND_KEEP taken; when 'changed' only, only a line that is not the one taken last */
LOCAL void snd_out_conf( CONST UB *text, INT len, BOOL changed )
{
	CONST UB	*v;
	INT		n;
	UW		sum;

	/* the output the sound plays on (include/ts/snd.h); no line leaves it as it is */
	sum = line_sum(text, len, "SOUND_OUT", &v, &n);
	if ( !changed || sum != snd_out_last ) {
		snd_out_last = sum;
		if ( v != NULL && n > 0 ) {
			UB	*id = (UB *)Kmalloc((SZ)n + 1);

			if ( id == NULL ) {
				DLOG(WM, (UB *)"settings: no memory for SOUND_OUT\n");
				snd_out_last = 0;	/* taken again at the next write */
			} else {
				knl_memcpy(id, v, (SZ)n);
				id[n] = 0;
				(void)knl_snd_select(id);
				Kfree(id);
			}
		}
	}
	/* whether the stream is kept going in silence; no line leaves it as it is */
	sum = line_sum(text, len, "SOUND_KEEP", &v, &n);
	if ( !changed || sum != snd_keep_last ) {
		char	kv[CF_VAL_MAX];

		snd_keep_last = sum;
		if ( cf_get(text, len, "SOUND_KEEP", 0, kv, sizeof(kv)) && kv[0] != 0 ) {
			(void)knl_snd_keep(cf_num(kv, 0) != 0);	/* a number: no longer than a value */
		}
	}
}

/* The mixer's lines taken; when 'changed' only, only when they are not those last kept or taken */
LOCAL void snd_conf( CONST UB *text, INT len, BOOL changed )
{
	SDMixSet	s;
	char		v[CF_VAL_MAX], w[48];
	INT		k;
	TS_UUID		u;
	UW		sum = snd_lines_sum(text, len);

	knl_snd_mix_keeper(snd_keep);
	if ( changed && sum == snd_lines_last ) {
		return;
	}
	snd_lines_last = sum;
	if ( cf_get(text, len, "SOUND_VOL", 0, v, sizeof(v)) && cf_word(v, 1, w, sizeof(w)) ) {
		knl_memset(&s, 0, sizeof(s));
		s.what = SND_MIX_ALL;
		(void)cf_word(v, 0, w, sizeof(w));
		s.lv = (UW)cf_num(w, SND_VOL_MAX);
		(void)cf_word(v, 1, w, sizeof(w));
		s.rv = (UW)cf_num(w, SND_VOL_MAX);
		s.mute = ( cf_word(v, 2, w, sizeof(w)) && cf_num(w, 0) != 0 );
		(void)knl_snd_mix_set(&s, FALSE);
	}
	if ( cf_get(text, len, "SOUND_MIC", 0, v, sizeof(v)) ) {
		for ( k = 0; cf_word(v, k * 3, w, sizeof(w)); k++ ) {
			INT	kind = knl_snd_mic_kind(w);

			if ( kind < 0 ) {
				continue;		/* a kind this machine does not know */
			}
			knl_memset(&s, 0, sizeof(s));
			s.what = SND_MIX_IN;
			s.pid = kind;
			s.lv = s.rv = ( cf_word(v, k * 3 + 1, w, sizeof(w)) ) ? (UW)cf_num(w, SND_MIC_UNITY) : SND_MIC_UNITY;
			if ( s.lv > SND_VOL_MAX ) s.lv = s.rv = SND_VOL_MAX;
			s.mute = ( cf_word(v, k * 3 + 2, w, sizeof(w)) && cf_num(w, 0) != 0 );
			(void)knl_snd_mix_set(&s, FALSE);
		}
	}
	for ( k = 0; cf_get(text, len, "SOUND_APP", k, v, sizeof(v)); k++ ) {
		if ( !cf_word(v, 0, w, sizeof(w)) || ts_str_to_uuid(w, &u) < E_OK ) {
			continue;			/* a line left empty */
		}
		knl_memset(&s, 0, sizeof(s));
		s.what = SND_MIX_APP;
		knl_memcpy(s.prog, &u, 16);
		s.lv = s.rv = ( cf_word(v, 1, w, sizeof(w)) ) ? (UW)cf_num(w, SND_VOL_MAX) : SND_VOL_MAX;
		s.mute = ( cf_word(v, 2, w, sizeof(w)) && cf_num(w, 0) != 0 );
		(void)knl_snd_mix_set(&s, FALSE);
	}
}

/* The mixer's settings into the machine's settings: one write for all the lines */
LOCAL void snd_keep( void )
{
	SDMix		*m = (SDMix *)Kmalloc(sizeof(SDMix));
	SDMixSet	*a = NULL;
	UB		*text = NULL;
	char		v[CF_VAL_MAX], w[CF_VAL_MAX], us[40];
	TS_UUID		u;
	SZ		asz = 0;
	INT		len, n = 0, k, cap = 0, room = 0;
	ID		key = E_NOMEM;
	ER		er = E_NOMEM;

	if ( m != NULL && knl_sys_find(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) ) {
		key = conf_open(&u, OB_OP_R | OB_OP_WRITE);
	}
	if ( key > 0 ) {
		(void)knl_snd_mix_get(m, 0);
		/* every program kept: as many as the mixer says, asked again while that grows */
		for ( ;; ) {
			n = knl_snd_mix_kept(a, room);
			if ( n <= room ) {
				break;
			}
			if ( a != NULL ) Kfree(a);
			room = n + 8;
			a = (SDMixSet *)Kmalloc(sizeof(SDMixSet) * (SZ)room);
			if ( a == NULL ) {
				room = 0;
				n = 0;
				break;
			}
		}
		/* room for the volume's and the microphone's lines and a line for each program, whatever the record holds */
		len = knl_ob_rea_all(key, 1, ( n + 2 ) * ( CF_VAL_MAX + 16 ), &text, &cap);
		if ( len < 0 ) {
			len = 0;
			text = (UB *)Kmalloc(( n + 2 ) * ( CF_VAL_MAX + 16 ) + 1);
			cap = ( text != NULL ) ? ( n + 2 ) * ( CF_VAL_MAX + 16 ) : 0;
		}
		tm_sprintf((UB *)v, (CONST UB *)"%d %d %d", (INT)m->lv, (INT)m->rv, (INT)( m->mute != 0 ));
		len = ( text != NULL ) ? cf_put(text, len, cap, "SOUND_VOL", 0, v) : -1;
		/* the microphone's: every kind of input that had its volume set, in one line */
		{
			SDMixSet	mk[8];
			INT		nm = knl_snd_mic_kept(mk, 8), at = 0, i;

			v[0] = 0;
			for ( i = 0; i < nm && i < 8 && at < CF_VAL_MAX - 24; i++ ) {
				at += tm_sprintf((UB *)v + at, (CONST UB *)"%s%s %d %d", ( at > 0 ) ? " " : "",
						 knl_snd_mic_kind_name(mk[i].pid), (INT)mk[i].lv, (INT)( mk[i].mute != 0 ));
			}
			if ( len >= 0 && ( nm > 0 || cf_get(text, len, "SOUND_MIC", 0, w, sizeof(w)) ) ) {
				len = cf_put(text, len, cap, "SOUND_MIC", 0, v);
			}
		}
		for ( k = 0; len >= 0; k++ ) {
			if ( k < n ) {
				knl_memcpy(&u, a[k].prog, 16);
				(void)ts_uuid_to_str(&u, us, sizeof(us));
				tm_sprintf((UB *)v, (CONST UB *)"%s %d %d", us, (INT)a[k].lv, (INT)( a[k].mute != 0 ));
				len = cf_put(text, len, cap, "SOUND_APP", k, v);
			} else if ( cf_get(text, len, "SOUND_APP", k, v, sizeof(v)) ) {
				len = cf_put(text, len, cap, "SOUND_APP", k, "");	/* one no longer kept */
			} else {
				break;
			}
		}
		if ( len >= 0 ) {
			snd_lines_last = snd_lines_sum(text, len);	/* what the watcher is not to take again */
		}
		/* replaced in one change: a cut in the power leaves the old record or the new one */
		er = ( len < 0 ) ? E_LIMIT : ob_rpl_rec(key, 1, text, (SZ)len);
		(void)asz;
		ob_cls_obj(key);
	}
	if ( er < E_OK ) {
		DLOG(WM, (UB *)"wm: the mixer's settings not kept (%d)\n", (INT)er);
		knl_sys_note(SN_WARN, "conf.mixer", NULL, NULL, "ミキサーの設定を保存できません",
			     "音量の設定を保存できませんでした。次に起動したときは、前の音量に戻ります。\n"
			     "システムのディスクの空きを確かめてください。");
	}
	if ( m != NULL ) Kfree(m);
	if ( a != NULL ) Kfree(a);
	if ( text != NULL ) Kfree(text);
}

LOCAL ER dev_conf_apply( BOOL watched );

EXPORT ER wm_dev_conf_apply( void )
{
	return dev_conf_apply(FALSE);
}

/* The machine's settings applied; 'watched': for a write the watcher heard of (snd_conf) */
LOCAL ER dev_conf_apply( BOOL watched )
{
	UB	*text;
	char	v[CF_VAL_MAX], *map;
	INT	len, i, n;
	BOOL	looked = FALSE;

	len = conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len < 0 ) {
		return (ER)len;
	}
	/* its colour scheme and wallpaper written while they are what is drawn: nobody at the machine */
	{
		TS_UUID	lk;

		if ( watched && !knl_usres_sys(SYSROLE_CONF_LOOK, &lk) ) {
			(void)wm_look_apply();
		}
	}
	for ( i = 0; i < cf_look_nitem; i++ ) {
		CONST CF_ITEM	*it = &cf_look_items[i];

		if ( !cf_get(text, len, it->key, 0, v, sizeof(v)) ) {
			continue;
		}
		n = cf_num(v, it->dflt);
		if ( n < it->lo ) n = it->lo;
		if ( n > it->hi ) n = it->hi;
		if ( knl_wm_look(it->look, n) > 0 ) {
			looked = TRUE;
		}
	}
	if ( looked ) {
		(void)wm_composite();		/* the windows in their look */
	}
	/* the watchdog: seconds from a stopped machine found to its reset, 0 none (lockup.c) */
	knl_wdog_set(cf_get(text, len, "WATCHDOG", 0, v, sizeof(v)) ? cf_num(v, LK_RESET_S_DEFAULT)
								 : LK_RESET_S_DEFAULT);
	cpu_conf(text, len);
	/* what the power button and the lid do, where the machine sleeps (kernel/sysdepend/x64/pm.c) */
	if ( knl_pm_policy != NULL ) {
		INT	b = cf_get(text, len, "BUTTON_SLEEP", 0, v, sizeof(v)) ? cf_num(v, -1) : -1;
		INT	l = cf_get(text, len, "LID_SLEEP", 0, v, sizeof(v)) ? cf_num(v, -1) : -1;

		if ( b >= 0 || l >= 0 ) knl_pm_policy(b, l);
	}
	snd_out_conf(text, len, watched);
	snd_conf(text, len, watched);
	if ( cf_get(text, len, "KBTYPE", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_US, ( cf_num(v, 0x41) == 0x40 ) ? 1 : 0);
	}
	if ( cf_get(text, len, "KBMODE", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_MODE, (UW)( cf_num(v, 1) & 3 ));
	}
	/* the layouts and the keys given other numbers (キー配列) */
	if ( cf_get(text, len, "KBLAYOUT", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_LAYOUT, (UW)cf_num(v, KM_LATIN_KEYS));
	}
	if ( cf_get(text, len, "KBKANA", 0, v, sizeof(v)) ) {
		(void)knl_look_setting(LK_KBD_KANA, (UW)cf_num(v, KM_KANA_JIS));
	}
	/* the keys given other numbers: a list, taken whole however long */
	map = conf_dup(text, len, "KBMAP");
	km_map_parse(( map != NULL ) ? (CONST char *)map : "");
	if ( map != NULL ) Kfree(map);
	Kfree(text);
	return E_OK;
}

/* One line of record 1 of settings object u written: the key's value, "" for the key alone */
LOCAL ER conf_line_put( CONST TS_UUID *u, CONST char *key, CONST char *val )
{
	UB	*text;
	ID	k;
	SZ	asz = 0;
	INT	len, cap = 0, room;
	ER	er;

	k = conf_open(u, OB_OP_R | OB_OP_WRITE);
	if ( k < E_OK ) {
		return (ER)k;
	}
	/* the record whole, with room for the line however long it is */
	room = (INT)knl_strlen(key) + (INT)( ( val != NULL ) ? knl_strlen(val) : 0 ) + 4;
	len = knl_ob_rea_all(k, 1, room, &text, &cap);
	if ( len < 0 ) {
		ob_cls_obj(k);
		return (ER)len;
	}
	len = cf_put(text, len, cap, key, 0, val);
	/* replaced in one change: a cut in the power leaves the old record or the new one */
	er = ( len < 0 ) ? E_LIMIT : ob_rpl_rec(k, 1, text, (SZ)len);
	(void)asz;
	ob_cls_obj(k);
	Kfree(text);
	return er;
}

/* One line of the machine's settings written */
EXPORT ER wm_dev_conf_put( CONST char *key, CONST char *val )
{
	TS_UUID	u;

	if ( !knl_sys_find(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) ) {
		return E_SYS;
	}
	return conf_line_put(&u, key, val);
}

/* The same in any settings object, named by its UUID as text */
EXPORT ER knl_conf_line_put( CONST char *uuid, CONST char *key, CONST char *val )
{
	TS_UUID	u;

	if ( uuid == NULL || key == NULL || ts_str_to_uuid(uuid, &u) < E_OK ) {
		return E_PAR;
	}
	return conf_line_put(&u, key, val);
}

/* A setting of the machine's read: the value's words into v; FALSE when there is no such line */
EXPORT BOOL wm_dev_conf_get( CONST char *key, char *v, INT max )
{
	UB	*text;
	INT	len;
	BOOL	got = FALSE;

	len = conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len < 0 ) {
		return FALSE;
	}
	if ( len > 0 ) got = cf_get(text, len, key, 0, v, max);
	Kfree(text);
	return got;
}

/* ---------------------------------------------------------------- the look: the colour scheme and the wallpaper */

/*
 * 外観の設定 (usres.conf.look, design 8.7.8). The colour scheme is the
 * line SCHEME n; the wallpaper is the link of record 0 whose
 * relationship is CF_ROLE_WALL, with how it is laid in the line
 * WALLPAPER uuid [mode] (a system before kept the picture in that line
 * alone: it is followed, and the link made from it, once). What is
 * drawn is the look of the person at the machine (knl_usres_sys: the
 * one of their own object in USERS); while there is none -- the login
 * screen, a volume without USERS -- it is the machine's settings, whose
 * lines are kept as the login screen's. A look with no SCHEME line is
 * the light scheme the system starts in, so that a person who chose
 * none is not drawn in the one before's.
 *
 * The picture is read again only when it is not the one laid: writing
 * another line is not to load a picture the size of the screen again.
 */
LOCAL char	wall_line[CF_VAL_MAX];		/* the wallpaper laid, "uuid mode"; "" none of a look's */

LOCAL void wall_mark( CONST TS_UUID *u, INT mode )
{
	char	now[CF_VAL_MAX];
	INT	n, i;

	if ( u == NULL || ts_uuid_to_str(u, now, sizeof(now)) < E_OK ) {
		wall_line[0] = 0;
		return;
	}
	n = (INT)knl_strlen(now);
	now[n++] = ' ';
	n += cf_itoa(mode, now + n);
	now[n] = 0;
	for ( i = 0; now[i] != 0 && i < (INT)sizeof(wall_line) - 1; i++ ) {
		wall_line[i] = now[i];
	}
	wall_line[i] = 0;
}

LOCAL BOOL wall_same( CONST TS_UUID *u, INT mode )
{
	char	now[CF_VAL_MAX];
	INT	n;

	if ( ts_uuid_to_str(u, now, sizeof(now)) < E_OK ) {
		return FALSE;
	}
	n = (INT)knl_strlen(now);
	now[n++] = ' ';
	n += cf_itoa(mode, now + n);
	now[n] = 0;
	return (BOOL)( knl_strcmp(now, wall_line) == 0 );
}

EXPORT ER wm_look_apply( void )
{
	TS_UUID	u, w;
	UB	*text = NULL, *t0 = NULL;
	char	v[CF_VAL_MAX], word[TS_UUID_STRLEN + 1], m[8], idb[TS_UUID_STRLEN + 1];
	INT	len, len0, scheme = WM_SCHEME_LIGHT, mode = WM_WALL_FIT;
	BOOL	person, line, has = FALSE;
	ID	key;
	ER	er;

	person = knl_usres_sys(SYSROLE_CONF_LOOK, &u);
	if ( !person && !knl_sys_find(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) ) {
		return E_SYS;
	}
	key = conf_open(&u, OB_OP_READ);
	if ( key < E_OK ) {
		return (ER)key;
	}
	len = knl_ob_rea_all(key, 1, 0, &text, NULL);
	len0 = knl_ob_rea_all(key, 0, 0, &t0, NULL);
	ob_cls_obj(key);

	if ( len > 0 && cf_get(text, len, "SCHEME", 0, v, sizeof(v)) && cf_num(v, -1) >= 0 ) {
		scheme = cf_num(v, -1);
	}
	if ( (UINT)scheme != wm_scheme() && wm_set_scheme((UINT)scheme) >= E_OK ) {
		knl_obsys_changed(OB_SYS_SCHEME);
	}

	line = (BOOL)( len > 0 && cf_get(text, len, "WALLPAPER", 0, v, sizeof(v)) && cf_word(v, 0, word, sizeof(word)) );
	if ( line && cf_word(v, 1, m, sizeof(m)) ) {
		mode = cf_num(m, WM_WALL_FIT);
	}
	if ( len0 > 0 && cf_link_get(t0, len0, CF_ROLE_WALL, &w) ) {
		has = TRUE;
	} else if ( line && ts_str_to_uuid(word, &w) >= E_OK ) {
		has = TRUE;
		if ( ts_uuid_to_str(&u, idb, sizeof(idb)) >= E_OK ) {
			(void)knl_conf_link_put(idb, CF_ROLE_WALL, &w, "壁紙：");
		}
	}
	if ( text != NULL ) Kfree(text);
	if ( t0 != NULL ) Kfree(t0);
	DLOG(WM, (UB *)"look: the %s's, scheme %d%s\n", person ? "person" : "machine", scheme,
		  has ? "" : ", no wallpaper of its own");
	if ( !has ) {
		wall_mark(NULL, 0);
		return E_NOEXS;
	}
	if ( wall_same(&w, mode) ) {
		return E_OK;
	}
	er = wm_load_wall_obj(&w, xf_data_rec(&w), (UINT)mode);
	if ( er < E_OK ) {
		wall_mark(NULL, 0);		/* a picture gone: the desktop lays the system's (E_NOEXS) */
		return er;
	}
	knl_obsys_wall(&w, mode);
	knl_obsys_changed(OB_SYS_WALL);
	wall_mark(&w, mode);
	return E_OK;
}

/*
 * A look made for one who had the machine's before (obusres.c, once):
 * the machine's SCHEME and WALLPAPER lines and its wallpaper link
 * written into it, those the machine has
 */
EXPORT ER knl_look_take_machine( CONST TS_UUID *look )
{
	UB	*text = NULL;
	char	v[CF_VAL_MAX], idb[TS_UUID_STRLEN + 1], db[TS_UUID_STRLEN + 1];
	CONST char *dev = knl_sys_id(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, db);
	TS_UUID	w;
	INT	len;
	ER	er = E_OK;

	if ( look == NULL || ts_uuid_to_str(look, idb, sizeof(idb)) < E_OK ) {
		return E_PAR;
	}
	len = conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len < 0 ) {
		return (ER)len;
	}
	if ( cf_get(text, len, "SCHEME", 0, v, sizeof(v)) && v[0] != 0 ) {
		er = knl_conf_line_put(idb, "SCHEME", v);
	}
	if ( er >= E_OK && cf_get(text, len, "WALLPAPER", 0, v, sizeof(v)) && v[0] != 0 ) {
		er = knl_conf_line_put(idb, "WALLPAPER", v);
	}
	Kfree(text);
	if ( er >= E_OK && knl_conf_link_get(dev, CF_ROLE_WALL, &w) ) {
		er = knl_conf_link_put(idb, CF_ROLE_WALL, &w, "壁紙：");
	}
	return er;
}

/*
 * The look of the calling process's person, written with its rights;
 * FALSE for a task of the kernel and for the system's processes, which
 * have none
 */
LOCAL BOOL look_caller( TS_UUID *p_u, CONST T_OBCRD **p_crd )
{
	ID		pid = ts_get_pid();
	CONST T_OBCRD	*crd = ( pid > 0 ) ? knl_ob_crd_of(pid) : NULL;

	*p_crd = crd;
	if ( crd == NULL || ts_uuid_cmp(&crd->user, &ob_user_system) == 0 ) {
		return FALSE;
	}
	return knl_usres_sys(SYSROLE_CONF_LOOK, p_u);
}

EXPORT ER knl_look_may( void )
{
	CONST T_OBCRD	*crd;
	TS_UUID		u;

	if ( !look_caller(&u, &crd) ) {
		/* the kernel's and the system's own; a person without a look sets what is drawn alone */
		return ( ts_get_pid() > 0 && crd == NULL ) ? E_OACV : E_OK;
	}
	return ( ( knl_ob_permit_on(&u, crd) & OB_OP_WRITE ) != 0 ) ? E_OK : E_OACV;
}

EXPORT void knl_look_keep_scheme( UINT n )
{
	CONST T_OBCRD	*crd;
	TS_UUID		u;
	char		idb[TS_UUID_STRLEN + 1], v[16];
	ER		er;

	if ( !look_caller(&u, &crd) || ts_uuid_to_str(&u, idb, sizeof(idb)) < E_OK ) {
		return;
	}
	(void)cf_itoa((INT)n, v);
	er = knl_conf_line_put(idb, "SCHEME", v);
	if ( er < E_OK ) {
		DLOG(WM, (UB *)"look: the colour scheme not kept (%d)\n", (INT)er);
		knl_sys_note(SN_WARN, "conf.scheme", ( crd != NULL ) ? &crd->user : NULL, NULL, "配色を保存できません",
			     "配色を保存できませんでした。次にログインしたときは、前の配色に戻ります。\n"
			     "システムのディスクの空きを確かめてください。");
	}
}

/* The wallpaper the system object just laid: marked as laid, and kept as the caller's */
EXPORT void knl_look_keep_wall( CONST TS_UUID *w, INT mode )
{
	CONST T_OBCRD	*crd;
	TS_UUID		u;
	char		idb[TS_UUID_STRLEN + 1], v[CF_VAL_MAX];
	INT		n;
	ER		er;

	if ( w == NULL ) {
		return;
	}
	wall_mark(w, mode);
	if ( !look_caller(&u, &crd) || ts_uuid_to_str(&u, idb, sizeof(idb)) < E_OK ) {
		return;
	}
	/* the picture is the link; the line keeps how it is laid, and the picture for a system before */
	er = knl_conf_link_put(idb, CF_ROLE_WALL, w, "壁紙：");
	if ( er >= E_OK && ts_uuid_to_str(w, v, sizeof(v)) >= E_OK ) {
		n = (INT)knl_strlen(v);
		v[n++] = ' ';
		(void)cf_itoa(mode, v + n);
		er = knl_conf_line_put(idb, "WALLPAPER", v);
	}
	if ( er < E_OK ) {
		DLOG(WM, (UB *)"look: the wallpaper not kept (%d)\n", (INT)er);
		knl_sys_note(SN_WARN, "conf.wallpaper", ( crd != NULL ) ? &crd->user : NULL, NULL, "壁紙を保存できません",
			     "壁紙を保存できませんでした。次にログインしたときは、前の壁紙に戻ります。\n"
			     "システムのディスクの空きを確かめてください。");
	}
}

/* ---------------------------------------------------------------- emptied at each start */

/*
 * The list of what is emptied at each start is the links of 機器の設定's
 * record 0 with the word CF_ROLE_CLEAR: a list of the objects, so that
 * the start never walks a whole volume for them. 機器の設定 is the
 * system's (only it and the administrator may write it), so no one else
 * can have an object of theirs emptied. A settings object made before
 * there was a list (R1.110 and before: no CF_CLEAR_LIST line) is given
 * tmp in it, once; a list the administrator has changed since is left
 * as it is.
 */
LOCAL void clear_list_make( CONST TS_UUID *dev, CONST char *devid )
{
	TS_UUID	tmp, any;
	T_OBREF	r;
	UB	*text = NULL;
	INT	len;
	CONST UB *v;
	INT	vn;
	BOOL	made, listed;
	ID	key;

	key = conf_open(dev, OB_OP_READ);
	if ( key < E_OK ) return;
	len = knl_ob_rea_all(key, 1, 0, &text, NULL);
	made = (BOOL)( len >= 0 && cf_find(text, len, CF_CLEAR_LIST, 0, &v, &vn) );
	if ( text != NULL ) Kfree(text);
	text = NULL;
	if ( made ) {
		ob_cls_obj(key);
		return;
	}
	len = knl_ob_rea_all(key, 0, 0, &text, NULL);
	listed = (BOOL)( len > 0 && cf_link_get(text, len, CF_ROLE_CLEAR, &any) );
	if ( text != NULL ) Kfree(text);
	ob_cls_obj(key);
	if ( !listed && ts_str_to_uuid(SYSDEF_TMP, &tmp) >= E_OK && ob_ref_obj(&tmp, &r) >= E_OK ) {
		if ( knl_conf_link_put(devid, CF_ROLE_CLEAR, &tmp, "起動のたびに空にする実身：") < E_OK ) return;
		DLOG(WM, (UB *)"uconf: tmp put in the list of what is emptied at each start\n");
	}
	(void)wm_dev_conf_put(CF_CLEAR_LIST, "1");
}

EXPORT void knl_sys_clear_start( CONST char *path )
{
	TS_UUID	dev, u;
	T_OBREF	r;
	UB	*text = NULL;
	INT	len, i;
	ID	key;
	char	idb[TS_UUID_STRLEN + 1];
	CONST char *devid;

	if ( path == NULL || !knl_sys_find(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &dev)
	  || ob_ref_obj(&dev, &r) < E_OK ) {
		return;				/* no settings yet: on a volume still to come */
	}
	devid = knl_sys_id(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, idb);
	if ( knl_obfile_on(&dev, path) ) {
		clear_list_make(&dev, devid);
	}
	key = conf_open(&dev, OB_OP_READ);
	if ( key < E_OK ) return;
	len = knl_ob_rea_all(key, 0, 0, &text, NULL);
	ob_cls_obj(key);
	for ( i = 0; len > 0 && cf_link_nth(text, len, CF_ROLE_CLEAR, i, &u); i++ ) {
		if ( !knl_obfile_on(&u, path) || ob_ref_obj(&u, &r) < E_OK || r.type != OB_T_STORAGE ) {
			continue;		/* on another volume, emptied as that one is attached */
		}
		/*
		 * The list is a record of the settings object, which the ordinary
		 * users' group may write, and what a line says is not kept with who
		 * wrote it. What the list may do is therefore what that group may
		 * do: an object is emptied only when the group may write it, as
		 * for tmp. One closed to the group (another person's, the system's)
		 * is left as it is, whoever put it in the list.
		 */
		if ( ( knl_ob_permit_on(&u, &knl_ob_crd_users) & OB_OP_WRITE ) == 0 ) {
			DLOG(WM, (UB *)"uconf: not emptied at the start: the users may not write it\n");
			continue;
		}
		if ( om_obj_links_set(&u, NULL, 0) >= E_OK ) {
			UB	*nm = knl_ob_name(&u, NULL, NULL);

			DLOG(WM, (UB *)"uconf: %s emptied at the start\n", ( nm != NULL ) ? nm : (UB *)"");
			if ( nm != NULL ) Kfree(nm);
		}
	}
	if ( text != NULL ) Kfree(text);

	/* shm (/dev/shm): the system's own, emptied at each start as Linux's tmpfs is */
	if ( ts_str_to_uuid(SYSDEF_DEVSHM, &u) >= E_OK && knl_obfile_on(&u, path)
	  && ob_ref_obj(&u, &r) >= E_OK && r.type == OB_T_STORAGE ) {
		(void)om_obj_links_set(&u, NULL, 0);
	}
}

/* ---------------------------------------------------------------- watched */

#define WATCH_PRI	30		/* low, and within 1..CNF_MAX_TSKPRI: beyond it the task is not made */

#define WATCH_RETRY	10		/* rounds of 200 ms: an object whose disk is out looked for again every 2 s */

LOCAL ID	watch_tsk = 0;

/* Settings object u watched at port: its key, 0 when it cannot be */
LOCAL ID conf_watch_one( CONST TS_UUID *u, ID port )
{
	T_OBNTF	req;
	ID	key;

	knl_memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE | OB_E_DETACH;
	key = ob_opn_obj(u, OB_OP_ATRRD);
	if ( key > 0 && ob_ntf_evt(key, 1, &req, port) <= 0 ) {
		(void)ob_cls_obj(key);
		key = 0;
	}
	return ( key > 0 ) ? key : 0;
}

/*
 * The settings objects watched: the network's, the person's ユーザ情報, the
 * machine's and the person's look (W_LOOK, none while nobody is at the
 * machine). Their disk taken out (the system's, OB_E_DETACH), each key is
 * let go at once so that the volume is not held, and the objects are
 * looked for again until they are back. Another person at the machine
 * (watch_moved, wm_conf_follow), the person's two are that person's.
 */
#define W_NET		0
#define W_USER		1
#define W_DEV		2
#define W_LOOK		3
#define NWATCH		4

LOCAL volatile BOOL	watch_moved = FALSE;

LOCAL void conf_watch( INT stacd, void *exinf )
{
	CONST char *CONST which[NWATCH] = { SYSDEF_CONF_NET, SYSDEF_CONF_USER, SYSDEF_CONF_DEV, NULL };
	CONST char *CONST role[NWATCH] = { SYSROLE_CONF_NET, SYSROLE_CONF_USER, SYSROLE_CONF_DEV, SYSROLE_CONF_LOOK };
	CONST INT	person[2] = { W_USER, W_LOOK };
	TS_UUID	u[NWATCH], ch;
	T_OBCRE	c;
	T_OBNTM	m;
	ID	port = 0, key[NWATCH];
	SZ	asz = 0;
	INT	i, k, lost_rounds = 0;
	BOOL	found[NWATCH];

	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK || ( port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT) ) <= 0 ) {
		watch_tsk = 0;
		tk_exd_tsk();
	}
	/*
	 * The network's settings, taken behind the desktop's start: the
	 * interface may have to ask the network for an address, which is
	 * not to hold up the first window. A machine run for its tests
	 * keeps the interface its tests set.
	 */
#if !USE_KTEST
	(void)so_conf(SO_CONF_APPLY);
#endif
	for ( i = 0; i < NWATCH; i++ ) {
		key[i] = 0;
		found[i] = knl_sys_find(role[i], which[i], &u[i]);
		if ( found[i] ) key[i] = conf_watch_one(&u[i], port);
	}
	for ( ;; ) {
		BOOL	got[NWATCH] = { FALSE, FALSE, FALSE, FALSE };
		BOOL	lost = FALSE;

		if ( watch_moved ) {
			watch_moved = FALSE;
			/* the person now at the machine: their ユーザ情報 taken, unless the desktop took it already */
			if ( conf_moved() ) (void)wm_conf_apply();
			for ( k = 0; k < 2; k++ ) {
				i = person[k];
				if ( key[i] > 0 ) (void)ob_cls_obj(key[i]);
				key[i] = 0;
				found[i] = knl_sys_find(role[i], which[i], &u[i]);
				if ( found[i] ) key[i] = conf_watch_one(&u[i], port);
			}
		}
		if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) < E_OK || asz == 0 ) {
			for ( i = 0; i < NWATCH; i++ ) {
				if ( found[i] && key[i] == 0 ) lost = TRUE;
			}
			if ( lost && ++lost_rounds >= WATCH_RETRY ) {
				lost_rounds = 0;
				for ( i = 0; i < NWATCH; i++ ) {
					if ( found[i] && key[i] == 0 && ( key[i] = conf_watch_one(&u[i], port) ) > 0 ) {
						DLOG(WM, (UB *)"settings: %s watched again\n", role[i]);
					}
				}
			}
			(void)tk_slp_tsk(200);		/* nothing yet: woken at once by a change of the session (conf_ses) */
			continue;
		}
		/* a write and the cut after it are one change: what else comes soon is the same */
		for ( ;; ) {
			for ( i = 0; i < NWATCH; i++ ) {
				if ( !found[i] || ts_uuid_cmp(&m.uuid, &u[i]) != 0 ) continue;
				if ( m.event == OB_E_DETACH ) {
					if ( key[i] > 0 ) (void)ob_cls_obj(key[i]);
					key[i] = 0;
					lost_rounds = 0;
				} else {
					got[i] = TRUE;
				}
			}
			tk_dly_tsk(100);
			if ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) < E_OK || asz == 0 ) break;
		}
#if !USE_KTEST
		if ( got[0] ) {
			DLOG(WM, (UB *)"settings: the network's were written\n");
			(void)so_conf(SO_CONF_APPLY);
		}
#endif
		if ( got[1] ) {
			DLOG(WM, (UB *)"settings: the person's were written\n");
			(void)wm_conf_apply();
		}
		if ( got[W_DEV] ) {
			DLOG(WM, (UB *)"settings: the machine's were written\n");
			(void)dev_conf_apply(TRUE);
		}
		if ( got[W_LOOK] ) {
			DLOG(WM, (UB *)"settings: the person's look was written\n");
			(void)wm_look_apply();
		}
	}
}

/* Another person at the machine: their ユーザ情報 taken, and their settings watched */
EXPORT void wm_conf_follow( void )
{
	(void)wm_conf_apply();
	watch_moved = TRUE;
	if ( watch_tsk > 0 ) (void)tk_wup_tsk(watch_tsk);
}

/*
 * Another session made the active one (knl_ses_hook): the watcher takes
 * the new person's ユーザ情報 and watches their settings, whoever
 * switched the session. Nothing is read here, in the task that switched.
 */
LOCAL void conf_ses( UINT ev, ID sid, ID other, CONST TS_UUID *user )
{
	(void)sid;
	(void)other;
	(void)user;
	if ( ev != OB_SES_EV_SWITCH ) {
		return;
	}
	watch_moved = TRUE;
	if ( watch_tsk > 0 ) (void)tk_wup_tsk(watch_tsk);
}

/* The settings objects watched from now on */
EXPORT ER wm_conf_watch( void )
{
	T_CTSK	ct;

	if ( watch_tsk > 0 ) {
		return E_OK;
	}
	(void)knl_ses_hook(conf_ses);
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)conf_watch;
	ct.itskpri = WATCH_PRI;
	ct.stksz = 16 * 1024;
	watch_tsk = tk_cre_tsk(&ct);
	if ( watch_tsk <= 0 ) {
		DLOG(WM, (UB *)"settings: the watcher could not be made (%d)\n", (INT)watch_tsk);
		return (ER)watch_tsk;
	}
	return tk_sta_tsk(watch_tsk, 0);
}

EXPORT INT wm_user_name( UB *buf, INT max )
{
	INT	i;

	if ( buf == NULL || max <= 0 ) {
		return 0;
	}
	/* what fits, cut at a letter's end; the whole length answered, as snprintf does */
	for ( i = 0; user_name[i] != 0 && i < max - 1; i++ ) {
		buf[i] = user_name[i];
	}
	if ( user_name[i] != 0 ) {
		while ( i > 0 && ( user_name[i] & 0xC0 ) == 0x80 ) i--;
	}
	buf[i] = 0;
	while ( user_name[i] != 0 ) i++;
	return i;
}
