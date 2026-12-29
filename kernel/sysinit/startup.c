/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	startup.c
 *	The layers brought up in turn by the initial task, and the volumes
 *	and the devices put away before the machine goes off.
 *
 *	The start belongs to no layer: it calls each of them, from the
 *	drivers up. The order is the same on every machine; what a machine
 *	has of its own, its drivers and the volumes it starts from, comes in
 *	between by its knl_startup (startup.h, devinit.c).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/so.h>
#include <ts/dp.h>
#include <ts/wm.h>
#include <ts/uuid.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include "startup.h"
#include "bt/bt_ext.h"

LOCAL void step( INT n )
{
	if ( knl_startup.tell != NULL && knl_startup.name[n] != NULL ) {
		knl_startup.tell(knl_startup.name[n]);
	}
}

LOCAL void run( void (*fn)( void ) )
{
	if ( fn != NULL ) fn();
}

/* The volumes the machine starts from (design 12.2.3) */
LOCAL void mount_volumes( void )
{
	CONST T_STARTUP	*su = &knl_startup;
	INT		i;

	if ( su->vol_find != NULL && !su->vol_find() ) {
		return;
	}
	if ( su->log_vol != NULL && su->log_vol[0] != '\0'
	  && fs_attach("fatfs", (CONST char *)su->log_vol, "/tslog", 0) < EX_OK ) {
		su->log_vol[0] = '\0';
	}
	for ( i = 0; i < SU_BOOT_VOLS && su->boot_vol[i] != NULL; i++ ) {
		if ( fs_attach("fatfs", su->boot_vol[i], "/boot", 0) >= EX_OK ) {
			run(su->boot_mounted);
			break;
		}
	}
}

/* From the initial task */
EXPORT ER knl_start_device( void )
{
	CONST T_STARTUP	*su = &knl_startup;

	run(su->to_screen);
	step(SU_DRAW);
	knl_dp_init();		/* drawing on the screen (design 16.4) */
	step(SU_WINDOW);
	knl_wm_init();		/* and windows (design 16.5.5) */
	knl_bt_init();		/* what the Bluetooth controllers' drivers call (design 6.8), before they start */
	run(su->devices);
	step(SU_NET);
	so_main();		/* the protocol stack on top of the network card (design 12.6) */

	/* File management and the mount table (design 12.2.3) */
	step(SU_FS);
	if ( fs_main() >= E_OK ) {
		fs_regist(&knl_fimp_fat);
		fs_regist(&knl_fimp_exfat);
		fs_regist(&knl_fimp_ntfs);
		mount_volumes();
	}

	step(SU_RNG);
	knl_rng_init();		/* random source and UUID v7 (design 11.4) */
	run(su->before_proc);
	step(SU_PROC);
	knl_proc_init();	/* process management (design 9.4) */
	step(SU_OBJ);
	knl_ob_init();		/* real objects of every kind (design 18) */
	run(su->after_obj);
	if ( su->cpu_conf ) {
		(void)wm_cpu_conf_apply();
	}
	step(SU_WINOBJ);
	knl_wmobj_init();	/* windows among the objects (design 18.13) */
	run(su->tests);
	step(SU_MOUNT);
	knl_fs_posix_mounts();	/* "/", /dev and /tmp for the POSIX programs (design 5.8.1) */
	step(SU_INIT);
	knl_start_init(CNF_INIT_PATH);	/* the first program, when there is one */
	return E_OK;
}

#if USE_SHUTDOWN
/* the Wi-Fi manager's; weak: a build without the Wi-Fi has none */
IMPORT void	knl_wifi_shutdown( void ) __attribute__((weak));

/*
 * Before the machine goes off or starts again. The file systems were
 * written out by whoever turned it off (the desktop, before usermain
 * returns); here they are unmounted, those with the machine's records
 * last, so that the records hold the rest of this.
 */
EXPORT ER knl_finish_device( void )
{
	CONST T_STARTUP	*su = &knl_startup;

	run(su->off_first);
	if ( su->off_wifi && knl_wifi_shutdown != NULL ) {
		knl_wifi_shutdown();	/* the access point told, so that it drops the station at once */
	}
	run(su->off_devices);
	if ( su->off_records != NULL ) {
		knl_fs_finish("/boot", "/tslog");
		su->off_records();
	}
	knl_fs_finish(NULL, NULL);
	run(su->off_last);
	return E_OK;
}
#endif /* USE_SHUTDOWN */
