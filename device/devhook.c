/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devhook.c
 *	The tables of the layers above, as the drivers call them
 *	(devhook.h)
 *
 *	A table is put in with its contents complete (release) and is never
 *	changed after: a processor that finds it (acquire) reads every entry
 *	as it was given.
 */

#include "kernel.h"
#include <tk/tkernel.h>
#include "devhook.h"

LOCAL CONST T_DEVHOOK	*dev_hook = NULL;
LOCAL CONST T_DEVUSER	*dev_user = NULL;

EXPORT void knl_devhook_regist( CONST T_DEVHOOK *h, CONST T_DEVUSER *u )
{
	__atomic_store_n(&dev_user, u, __ATOMIC_RELEASE);
	__atomic_store_n(&dev_hook, h, __ATOMIC_RELEASE);
}

Inline CONST T_DEVHOOK *hook_of( void )
{
	return __atomic_load_n(&dev_hook, __ATOMIC_ACQUIRE);
}

Inline CONST T_DEVUSER *user_of( void )
{
	return __atomic_load_n(&dev_user, __ATOMIC_ACQUIRE);
}

EXPORT void knl_dev_note( INT level, CONST char *key, UINT about, CONST char *title, CONST char *text )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->note(level, key, about, title, text);
}

EXPORT ER knl_dev_obj_add( CONST UB *name, CONST TS_UUID *fixed, CONST T_OBDVOPS *ops, void *ctx,
			   TS_UUID *p_uuid )
{
	CONST T_DEVHOOK	*h = hook_of();

	return ( h != NULL ) ? h->obj_add(name, fixed, ops, ctx, p_uuid) : E_NOEXS;
}

EXPORT void knl_dev_obj_post( CONST TS_UUID *uuid, INT recno, UINT event )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->obj_post(uuid, recno, event);
}

EXPORT void knl_dev_obj_changed( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->obj_changed();
}

EXPORT void knl_dev_obj_media( CONST UB *devnm, BOOL in )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->obj_media(devnm, in);
}

EXPORT ER knl_dev_edge_add( T_OBEDGE *e, CONST UB *devnm, INT recno, BOOL (*look)( void ) )
{
	CONST T_DEVHOOK	*h = hook_of();

	return ( h != NULL ) ? h->edge_add(e, devnm, recno, look) : E_NOEXS;
}

EXPORT void knl_dev_edge_kick( T_OBEDGE *e )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->edge_kick(e);
}

EXPORT void knl_dev_input_sync( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->input_sync();
}

EXPORT void knl_dev_usb_changed( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->usb_changed();
}

EXPORT void knl_dev_gpu_told( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->gpu_told();
}

EXPORT void knl_dev_gpu_detail( CONST UB *text, INT len )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->gpu_detail(text, len);
}

EXPORT ER knl_dev_led( UINT pin, BOOL on )
{
	CONST T_DEVHOOK	*h = hook_of();

	return ( h != NULL ) ? h->led(pin, on) : E_NOEXS;
}

EXPORT void knl_dev_net_start( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->net_start();
}

EXPORT void knl_dev_net_link( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	if ( h != NULL ) h->net_link();
}

EXPORT INT knl_dev_fw_read( CONST char *uuid, INT wait_ms, UB **p_buf )
{
	CONST T_DEVHOOK	*h = hook_of();

	return ( h != NULL ) ? h->fw_read(uuid, wait_ms, p_buf) : E_NOEXS;
}

EXPORT ER knl_dev_power( BOOL ask )
{
	CONST T_DEVHOOK	*h = hook_of();

	return ( h != NULL ) ? h->power(ask) : E_NOEXS;
}

EXPORT ER knl_dev_fs_sync( void )
{
	CONST T_DEVHOOK	*h = hook_of();

	return ( h != NULL ) ? h->fs_sync() : E_NOEXS;
}

EXPORT ID knl_dev_pid( void )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->pid() : 0;
}

EXPORT BOOL knl_dev_prc_running( ID pid )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->running(pid) : FALSE;
}

EXPORT ER knl_dev_prc_prog( ID pid, TS_UUID *p_prog )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->prog(pid, p_prog) : E_NOEXS;
}

EXPORT INT knl_dev_prc_name( ID pid, UB *buf, INT max )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->name(pid, buf, max) : E_NOEXS;
}

EXPORT UB *knl_dev_prc_name_dup( ID pid, SZ *p_len )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->name_dup(pid, p_len) : NULL;
}

EXPORT UB *knl_dev_obj_name( CONST TS_UUID *uuid, SZ *p_len )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->obj_name(uuid, p_len) : NULL;
}

EXPORT ID knl_dev_ses_of( ID pid )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->ses_of(pid) : OB_SES_SYSTEM;
}

EXPORT ID knl_dev_ses_front( void )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->ses_front() : OB_SES_SYSTEM;
}

EXPORT BOOL knl_dev_at_front( ID pid )
{
	CONST T_DEVUSER	*u = user_of();

	return ( u != NULL ) ? u->at_front(pid) : TRUE;
}
