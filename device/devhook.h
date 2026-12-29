/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devhook.h
 *	What the drivers and the machine-dependent part ask of the layers
 *	above: the objects of the devices, the notices to the person, the
 *	process and the session that uses a device (design 2.1)
 *
 *	The peripheral kernel gives its functions in two tables, one for the
 *	devices and the system (T_DEVHOOK) and one for whoever uses a device
 *	(T_DEVUSER). It registers them once, before any device is started
 *	(knl_devhook_start, peripheral_kernel/dev/devreg.c), and every entry
 *	of both is there. The drivers call the knl_dev_* functions below,
 *	which take the table; before it is registered they answer as said at
 *	each, as a system without the layers above would.
 */

#ifndef __DEVHOOK_H__
#define __DEVHOOK_H__

#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/sysnote.h>

/* What a notice is about (knl_dev_note) */
#define DN_NONE		0		/* nothing that has an object */
#define DN_DISPLAY	1		/* the display's object */

typedef struct {
	/* notices to the person */
	void	(*note)( INT level, CONST char *key, UINT about, CONST char *title, CONST char *text );
	/* the objects of the devices */
	ER	(*obj_add)( CONST UB *name, CONST TS_UUID *fixed, CONST T_OBDVOPS *ops, void *ctx,
			    TS_UUID *p_uuid );
	void	(*obj_post)( CONST TS_UUID *uuid, INT recno, UINT event );
	void	(*obj_changed)( void );
	void	(*obj_media)( CONST UB *devnm, BOOL in );
	ER	(*edge_add)( T_OBEDGE *e, CONST UB *devnm, INT recno, BOOL (*look)( void ) );
	void	(*edge_kick)( T_OBEDGE *e );
	void	(*input_sync)( void );
	void	(*usb_changed)( void );
	void	(*gpu_told)( void );
	void	(*gpu_detail)( CONST UB *text, INT len );
	ER	(*led)( UINT pin, BOOL on );
	/* the network adapters' manager */
	void	(*net_start)( void );
	void	(*net_link)( void );
	/* the system */
	INT	(*fw_read)( CONST char *uuid, INT wait_ms, UB **p_buf );
	ER	(*power)( BOOL ask );
	ER	(*fs_sync)( void );
} T_DEVHOOK;

typedef struct {
	ID	(*pid)( void );
	BOOL	(*running)( ID pid );
	ER	(*prog)( ID pid, TS_UUID *p_prog );
	INT	(*name)( ID pid, UB *buf, INT max );
	UB	*(*name_dup)( ID pid, SZ *p_len );
	UB	*(*obj_name)( CONST TS_UUID *uuid, SZ *p_len );
	ID	(*ses_of)( ID pid );
	ID	(*ses_front)( void );
	BOOL	(*at_front)( ID pid );
} T_DEVUSER;

IMPORT void	knl_devhook_regist( CONST T_DEVHOOK *h, CONST T_DEVUSER *u );

/*
 * A notice to the person (ts/sysnote.h, knl_sys_note), which concerns
 * everybody logged in; about: DN_*. From a task, not from an interrupt
 * handler. Not registered: dropped.
 */
IMPORT void	knl_dev_note( INT level, CONST char *key, UINT about, CONST char *title, CONST char *text );

/*
 * A device outside the device management made an object (knl_obdev_add);
 * E_NOEXS when not registered. A change of its record told with its
 * watchers; the devices of the device management changed; a removable
 * medium came or went.
 */
IMPORT ER	knl_dev_obj_add( CONST UB *name, CONST TS_UUID *fixed, CONST T_OBDVOPS *ops, void *ctx,
				 TS_UUID *p_uuid );
IMPORT void	knl_dev_obj_post( CONST TS_UUID *uuid, INT recno, UINT event );
IMPORT void	knl_dev_obj_changed( void );
IMPORT void	knl_dev_obj_media( CONST UB *devnm, BOOL in );

/*
 * An edge of what comes in to be read (ts/ob.h, T_OBEDGE), of record
 * recno of the device object of devnm, or of the system object when
 * devnm is NULL. The kick may be made in an interrupt handler and under
 * a lock of the kernel; not registered, it wakes nobody.
 */
IMPORT ER	knl_dev_edge_add( T_OBEDGE *e, CONST UB *devnm, INT recno, BOOL (*look)( void ) );
IMPORT void	knl_dev_edge_kick( T_OBEDGE *e );

IMPORT void	knl_dev_input_sync( void );	/* a keyboard or a pointer came or went */
IMPORT void	knl_dev_usb_changed( void );	/* the tree of the USB devices changed */

/* The GPU's object: a backend registered, or its state changed; the lines the backend adds to its record */
IMPORT void	knl_dev_gpu_told( void );
IMPORT void	knl_dev_gpu_detail( CONST UB *text, INT len );

/* The activity LED set through the object of its bank; E_NOEXS while there is none */
IMPORT ER	knl_dev_led( UINT pin, BOOL on );

/* The network adapters' manager started; a card's link came up or went down, or a card came or went */
IMPORT void	knl_dev_net_start( void );
IMPORT void	knl_dev_net_link( void );

/*
 * A firmware read whole from record 1 of the object uuid (as text): its
 * length, the bytes in *p_buf (Kfree it) with a nought after them. The
 * object is looked for once a volume is there, again for up to wait_ms.
 * E_NOEXS: no such object by then; another error: it could not be read.
 */
IMPORT INT	knl_dev_fw_read( CONST char *uuid, INT wait_ms, UB **p_buf );

/* The power button: ask, the desktop asks the person what to do; otherwise the machine turns off */
IMPORT ER	knl_dev_power( BOOL ask );

IMPORT ER	knl_dev_fs_sync( void );	/* what the file layer keeps, written out */

/*
 * Whoever uses a device. pid: the calling task's process, 0 for a task
 * of the kernel, and when not registered. running: whether process pid is
 * there and is not ending. prog: the object of its program. name: what it
 * is called, cut to max bytes; name_dup and obj_name (an object's name):
 * whole (Kfree it), NULL when there is none.
 */
IMPORT ID	knl_dev_pid( void );
IMPORT BOOL	knl_dev_prc_running( ID pid );
IMPORT ER	knl_dev_prc_prog( ID pid, TS_UUID *p_prog );
IMPORT INT	knl_dev_prc_name( ID pid, UB *buf, INT max );
IMPORT UB	*knl_dev_prc_name_dup( ID pid, SZ *p_len );
IMPORT UB	*knl_dev_obj_name( CONST TS_UUID *uuid, SZ *p_len );

/*
 * The session of process pid (an error when it has none), the active
 * session, and whether pid is of the active session or of the system.
 * They only read, and may be asked at any level. Not registered: there
 * is the system's session only.
 */
IMPORT ID	knl_dev_ses_of( ID pid );
IMPORT ID	knl_dev_ses_front( void );
IMPORT BOOL	knl_dev_at_front( ID pid );

#endif /* __DEVHOOK_H__ */
