/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devreg.c
 *	What the peripheral kernel gives the drivers and the
 *	machine-dependent part (device/devhook.h)
 *
 *	The entries are the functions of the object layer, the processes and
 *	the sessions themselves wherever these take the same arguments, and
 *	small ones here otherwise. They may be called before those parts are
 *	started: each answers then as it does without its objects.
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/proc.h>
#include <ts/usb.h>
#include <ts/uuid.h>
#include <ts/sysnote.h>
#include "obj/obj.h"
#include "devprc.h"
#include "gpu_ext.h"
#include "../../device/devhook.h"

#define FW_LOOK_MS	500		/* a firmware's object looked for again */

/* ---------------------------------------------------------------- the devices and the system */

LOCAL void dv_note( INT level, CONST char *key, UINT about, CONST char *title, CONST char *text )
{
	knl_sys_note(level, key, NULL, ( about == DN_DISPLAY ) ? &ob_uuid_display : NULL, title, text);
}

LOCAL void dv_obj_post( CONST TS_UUID *uuid, INT recno, UINT event )
{
	knl_obdev_post(uuid, recno, event, NULL);
}

LOCAL ER dv_edge_add( T_OBEDGE *e, CONST UB *devnm, INT recno, BOOL (*look)( void ) )
{
	return knl_ob_edge_add(e, ( devnm == NULL ) ? &ob_uuid_system : NULL, devnm, recno, look);
}

LOCAL INT dv_fw_read( CONST char *uuid, INT wait_ms, UB **p_buf )
{
	TS_UUID	u;
	ID	key;
	INT	len, waited = 0;

	*p_buf = NULL;
	if ( ts_str_to_uuid(uuid, &u) < E_OK ) {
		return E_NOEXS;
	}
	for ( ;; ) {
		/* the volume may come later than the device: the object is not looked for before it */
		key = ( knl_obfile_first_vol() > 0 ) ? ob_opn_obj(&u, OB_OP_R) : 0;
		if ( key > 0 || waited >= wait_ms ) break;
		tk_dly_tsk(FW_LOOK_MS);
		waited += FW_LOOK_MS;
	}
	if ( key <= 0 ) {
		return E_NOEXS;
	}
	/* the record whole, however long the file is */
	len = knl_ob_rea_all(key, 1, 0, p_buf, NULL);
	(void)ob_cls_obj(key);
	return len;
}

LOCAL ER dv_power( BOOL ask )
{
	return knl_obsys_write(OB_SYS_POWER, (CONST UB *)( ask ? "ASK" : "OFF" ), 3);
}

/* The network adapters' manager is in a build that can choose a card (netadp.c) */
LOCAL void dv_net_start( void )
{
	if ( knl_netadp_start != NULL ) knl_netadp_start();
}

LOCAL void dv_net_link( void )
{
	if ( knl_netadp_link != NULL ) knl_netadp_link();
}

LOCAL ER dv_fs_sync( void )
{
	return (ER)fs_sync();
}

LOCAL CONST T_DEVHOOK	dev_hook = {
	.note		= dv_note,
	.obj_add	= knl_obdev_add,
	.obj_post	= dv_obj_post,
	.obj_changed	= knl_obdev_changed,
	.obj_media	= knl_obdev_media,
	.edge_add	= dv_edge_add,
	.edge_kick	= knl_ob_edge_kick,
	.input_sync	= knl_obinput_sync,
	.usb_changed	= knl_obusb_changed,
	.gpu_told	= knl_gpu_obj_told,
	.gpu_detail	= knl_gpu_obj_detail,
	.led		= knl_obgpio_led,
	.net_start	= dv_net_start,
	.net_link	= dv_net_link,
	.fw_read	= dv_fw_read,
	.power		= dv_power,
	.fs_sync	= dv_fs_sync
};

/* ---------------------------------------------------------------- whoever uses a device */

/* One ending, or ended and not yet waited for by its parent, asks nothing of a device any more */
LOCAL BOOL dv_running( ID pid )
{
	T_RPRC	r;

	return (BOOL)( ts_ref_prc(pid, &r) >= E_OK && r.state == PS_RUNNING );
}

LOCAL ER dv_prog( ID pid, TS_UUID *p_prog )
{
	return knl_prc_uuid(pid, NULL, p_prog);
}

LOCAL UB *dv_obj_name( CONST TS_UUID *uuid, SZ *p_len )
{
	return knl_ob_name(uuid, p_len, NULL);
}

LOCAL CONST T_DEVUSER	dev_user = {
	.pid		= ts_get_pid,
	.running	= dv_running,
	.prog		= dv_prog,
	.name		= knl_prc_name,
	.name_dup	= knl_prc_name_dup,
	.obj_name	= dv_obj_name,
	.ses_of		= knl_ses_of,
	.ses_front	= knl_ses_front,
	.at_front	= knl_ses_at_front
};

/* Before any device is started (sysinit.c), on the one processor that runs then */
EXPORT void knl_devhook_start( void )
{
	knl_devhook_regist(&dev_hook, &dev_user);
	knl_uusb_regist();
	if ( knl_netadp_regist != NULL ) knl_netadp_regist();
#ifdef X64
	knl_bootlogfs_regist();
#endif
}
