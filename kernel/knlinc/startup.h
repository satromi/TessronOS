/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	startup.h
 *	What a machine gives the start and the end of the system
 *	(kernel/sysinit/startup.c), which bring the layers up in an order
 *	that is the same on every machine: the drivers of the machine in the
 *	places between them, the volumes it starts from, and the names of
 *	the steps. A member that is NULL has nothing to do there.
 */

#ifndef _STARTUP_H_
#define _STARTUP_H_

/* The steps a machine may name before they run (T_STARTUP.name) */
#define SU_DRAW		0	/* drawing on the screen */
#define SU_WINDOW	1	/* windows */
#define SU_NET		2	/* the protocol stack */
#define SU_FS		3	/* file management, and the volumes started from */
#define SU_RNG		4	/* the random source */
#define SU_PROC		5	/* process management */
#define SU_OBJ		6	/* real objects */
#define SU_WINOBJ	7	/* windows among the objects */
#define SU_MOUNT	8	/* the mounts of the POSIX programs */
#define SU_INIT		9	/* the first program */
#define SU_NUM		10

#define SU_BOOT_VOLS	2

typedef struct {
	/* where a name goes, and the names; NULL for a step that is not told */
	void		(*tell)( CONST char *name );
	CONST char	*name[SU_NUM];

	/* the drivers, in the order the start calls them */
	void		(*to_screen)( void );	/* first of all, up to the screen */
	void		(*devices)( void );	/* after the windows: input, sound, USB, the network card */
	void		(*before_proc)( void );	/* after the random source, before the processes */
	void		(*after_obj)( void );	/* what uses the real objects */
	void		(*tests)( void );	/* the checks on the machine itself, before the first program */

	/*
	 * The volumes. vol_find looks for the disk started from, and
	 * fills in the names below; FALSE leaves all of them unmounted.
	 * /boot is on the first of boot_vol that can be mounted.
	 */
	BOOL		(*vol_find)( void );
	CONST char	*boot_vol[SU_BOOT_VOLS];
	UB		*log_vol;		/* on /tslog, before /boot; made "" when it cannot be mounted */
	void		(*boot_mounted)( void );

	BOOL		cpu_conf;	/* the processors' clock set to the settings' limit once the objects are there */

	/* the end, in the order it is called */
	void		(*off_first)( void );	/* while everything still works */
	BOOL		off_wifi;		/* the network joined is left */
	void		(*off_devices)( void );
	void		(*off_records)( void );	/* the volumes but /boot and /tslog are unmounted: the last records */
	void		(*off_last)( void );	/* no volume is mounted any more */
} T_STARTUP;

/* devinit.c of the machine */
IMPORT CONST T_STARTUP	knl_startup;

#endif /* _STARTUP_H_ */
