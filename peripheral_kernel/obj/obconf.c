/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obconf.c
 *	The settings objects: found, read and written
 *
 *	The system's objects are found from the root システム by the
 *	relationships of its links (ob_fnd_sys, knl_sys_find); a setting is
 *	a line of a settings object's record 1, or a link of its record 0
 *	told by its relationship. Of the settings only the processors' clock
 *	and roles are applied here, since the start applies them before
 *	there is a screen. What the others set -- the look, the input, the
 *	sound -- is applied by the window layer (uconf.c), which also
 *	watches the objects for a change.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/conf.h>
#include <ts/sysdef.h>
#include <ts/obrec.h>
#include <ts/cpuclk.h>
#include "obj.h"
#include "obconf.h"
#include <ts/dlog.h>
#include <ts/sysnote.h>

/*
 * A settings object opened. Writing one is exclusive, and the objects
 * are read and written by several at once -- the watcher reading what
 * was just written, the mixer's keeper, a program setting the keyboard
 * -- each for a moment: one that finds it busy waits for that moment
 * (up to a second) rather than failing.
 */
#define CONF_BUSY_TRIES	100
#define CONF_BUSY_MS	10

EXPORT ID knl_conf_open( CONST TS_UUID *u, UINT ops )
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
EXPORT INT knl_conf_text_of( CONST char *role, CONST char *fixed, UB **p_text )
{
	TS_UUID	u;
	ID	key;
	INT	len;

	*p_text = NULL;
	if ( !knl_sys_find(role, fixed, &u) ) {
		return E_SYS;
	}
	key = knl_conf_open(&u, OB_OP_READ);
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
	key = knl_conf_open(&u, OB_OP_READ);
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
	key = knl_conf_open(&u, OB_OP_READ | OB_OP_WRITE);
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
	key = knl_conf_open(&u, OB_OP_READ);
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
	key = knl_conf_open(&u, OB_OP_READ | OB_OP_WRITE);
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
	key = knl_conf_open(&root, OB_OP_READ | OB_OP_WRITE);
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
EXPORT char *knl_conf_dup( CONST UB *text, INT len, CONST char *key )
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
 * The processors' clock: at most CPU_MHZ MHz, 0 the most the firmware
 * allows; with no line, or one that is not a number, CPU_MHZ_DEFAULT
 * (cpuclk.c).
 */
EXPORT void knl_conf_cpu( CONST UB *text, INT len )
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
		char	*c = knl_conf_dup(text, len, "CPU_CHORE"), *r = knl_conf_dup(text, len, "CPU_RT");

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

	len = knl_conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len >= 0 ) {
		knl_conf_cpu(text, len);
		Kfree(text);
	}
	return ( len < 0 ) ? (ER)len : E_OK;
}

/* One line of record 1 of settings object u written: the key's value, "" for the key alone */
LOCAL ER conf_line_put( CONST TS_UUID *u, CONST char *key, CONST char *val )
{
	UB	*text;
	ID	k;
	SZ	asz = 0;
	INT	len, cap = 0, room;
	ER	er;

	k = knl_conf_open(u, OB_OP_R | OB_OP_WRITE);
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

	len = knl_conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
	if ( len < 0 ) {
		return FALSE;
	}
	if ( len > 0 ) got = cf_get(text, len, key, 0, v, max);
	Kfree(text);
	return got;
}

/* ---------------------------------------------------------------- the look, as an object */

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
	len = knl_conf_text_of(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &text);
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
	CONST T_SYSLOOK	*lk = knl_obsys_look();
	CONST T_OBCRD	*crd;
	TS_UUID		u;
	char		idb[TS_UUID_STRLEN + 1], v[CF_VAL_MAX];
	INT		n;
	ER		er;

	if ( w == NULL ) {
		return;
	}
	if ( lk != NULL ) {
		lk->wall_laid(w, mode);
	}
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

	key = knl_conf_open(dev, OB_OP_READ);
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
	key = knl_conf_open(&dev, OB_OP_READ);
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
		if ( knl_obj_links_set(&u, NULL, 0) >= E_OK ) {
			UB	*nm = knl_ob_name(&u, NULL, NULL);

			DLOG(WM, (UB *)"uconf: %s emptied at the start\n", ( nm != NULL ) ? nm : (UB *)"");
			if ( nm != NULL ) Kfree(nm);
		}
	}
	if ( text != NULL ) Kfree(text);

	/* shm (/dev/shm): the system's own, emptied at each start as Linux's tmpfs is */
	if ( ts_str_to_uuid(SYSDEF_DEVSHM, &u) >= E_OK && knl_obfile_on(&u, path)
	  && ob_ref_obj(&u, &r) >= E_OK && r.type == OB_T_STORAGE ) {
		(void)knl_obj_links_set(&u, NULL, 0);
	}
}
