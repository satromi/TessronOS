/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_dt.c
 *	The calls of the date and the time (dt_, class 3) as a process makes
 *	them. Called by the gateway (svc_gate.c).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <ts/svc.h>
#include <ts/time.h>
#include <ts/proc.h>
#include "sysman.h"
#include "svc_gate.h"
#include "svc_int.h"

#define F(fn)	((FP)(fn))

/*
 * dt_ from a process: what it hands by pointer is made sure of and
 * copied through the kernel's own, as for the other classes. The
 * system process's tasks (pid 0) call the calendar as it is.
 */
LOCAL ER svc_dt_gettime( TS_TIME *p_t )
{
	TS_TIME	t = 0;
	ER	er;

	if ( !user_ok(p_t, sizeof(*p_t), TRUE) ) {
		return E_MACV;
	}
	er = dt_gettime(&t);
	if ( er >= E_OK ) {
		knl_ua_put(p_t, &t, sizeof(t));
	}
	return er;
}

/* A time turned into its fields, in UTC or in the system's zone */
LOCAL ER dt_fields( CONST TS_TIME *t, TS_TM *tm, BOOL local )
{
	TS_TIME	v;
	TS_TM	f;
	ER	er;

	if ( !user_ok(t, sizeof(*t), FALSE) || !user_ok(tm, sizeof(*tm), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&v, t, sizeof(v));
	er = local ? dt_localtime(&v, &f) : dt_gmtime(&v, &f);
	if ( er >= E_OK ) {
		knl_ua_put(tm, &f, sizeof(f));
	}
	return er;
}

LOCAL ER svc_dt_gmtime( CONST TS_TIME *t, TS_TM *tm )
{
	return dt_fields(t, tm, FALSE);
}

LOCAL ER svc_dt_localtime( CONST TS_TIME *t, TS_TM *tm )
{
	return dt_fields(t, tm, TRUE);
}

LOCAL ER svc_dt_mktime( CONST TS_TM *tm, TS_TIME *p_t )
{
	TS_TM	f;
	TS_TIME	t = 0;
	ER	er;

	if ( !user_ok(tm, sizeof(*tm), FALSE) || !user_ok(p_t, sizeof(*p_t), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&f, tm, sizeof(f));
	er = dt_mktime(&f, &t);
	if ( er >= E_OK ) {
		knl_ua_put(p_t, &t, sizeof(t));
	}
	return er;
}

LOCAL ER svc_dt_getsystz( INT *p_minutes )
{
	INT	z = 0;
	ER	er;

	if ( !user_ok(p_minutes, sizeof(*p_minutes), TRUE) ) {
		return E_MACV;
	}
	er = dt_getsystz(&z);
	if ( er >= E_OK ) {
		knl_ua_put(p_minutes, &z, sizeof(z));
	}
	return er;
}

LOCAL INT svc_dt_getsyszone( char *name, INT max )
{
	char	z[DT_ZONE_MAX];
	INT	n;

	if ( max <= 0 || !user_ok(name, (SZ)max, TRUE) ) {
		return E_MACV;
	}
	n = dt_getsyszone(z, sizeof(z));
	if ( n >= 0 ) {
		if ( n >= max ) return E_PAR;
		knl_ua_put(name, z, n + 1);
	}
	return n;
}

LOCAL ER svc_dt_setsyszone( CONST char *name, INT minutes )
{
	char	z[DT_ZONE_MAX];
	INT	i;

	for ( i = 0; i < DT_ZONE_MAX; i++ ) {
		if ( !user_ok(name + i, 1, FALSE) ) return E_MACV;
		knl_ua_get(&z[i], name + i, 1);
		if ( z[i] == '\0' ) return dt_setsyszone(z, minutes);
	}
	return E_PAR;
}

#ifdef TSN_DT_GETRTC
LOCAL ER svc_dt_getrtc( INT *p_mode )
{
	INT	m = 0;
	ER	er;

	if ( !user_ok(p_mode, sizeof(*p_mode), TRUE) ) {
		return E_MACV;
	}
	er = dt_getrtc(&m);
	if ( er >= E_OK ) {
		knl_ua_put(p_mode, &m, sizeof(m));
	}
	return er;
}
#endif

EXPORT const FP knl_dt_prc_tbl[TSN_DT_MAX + 1] = {
	[TSN_NUMBER(TSN_DT_GETTIME)]	= F(svc_dt_gettime),
	[TSN_NUMBER(TSN_DT_SETTIME)]	= F(dt_settime),
	[TSN_NUMBER(TSN_DT_GMTIME)]	= F(svc_dt_gmtime),
	[TSN_NUMBER(TSN_DT_LOCALTIME)]	= F(svc_dt_localtime),
	[TSN_NUMBER(TSN_DT_MKTIME)]	= F(svc_dt_mktime),
	[TSN_NUMBER(TSN_DT_GETSYSTZ)]	= F(svc_dt_getsystz),
	[TSN_NUMBER(TSN_DT_SETSYSTZ)]	= F(dt_setsystz),
	[TSN_NUMBER(TSN_DT_GETSYSZONE)]	= F(svc_dt_getsyszone),
	[TSN_NUMBER(TSN_DT_SETSYSZONE)]	= F(svc_dt_setsyszone),
#ifdef TSN_DT_GETRTC
	[TSN_NUMBER(TSN_DT_GETRTC)]	= F(svc_dt_getrtc),
	[TSN_NUMBER(TSN_DT_SETRTC)]	= F(dt_setrtc),
#endif
};

EXPORT const FP knl_dt_svc_tbl[TSN_DT_MAX + 1] = {
	[TSN_NUMBER(TSN_DT_GETTIME)]	= F(dt_gettime),
	[TSN_NUMBER(TSN_DT_SETTIME)]	= F(dt_settime),
	[TSN_NUMBER(TSN_DT_GMTIME)]	= F(dt_gmtime),
	[TSN_NUMBER(TSN_DT_LOCALTIME)]	= F(dt_localtime),
	[TSN_NUMBER(TSN_DT_MKTIME)]	= F(dt_mktime),
	[TSN_NUMBER(TSN_DT_GETSYSTZ)]	= F(dt_getsystz),
	[TSN_NUMBER(TSN_DT_SETSYSTZ)]	= F(dt_setsystz),
	[TSN_NUMBER(TSN_DT_GETSYSZONE)]	= F(dt_getsyszone),
	[TSN_NUMBER(TSN_DT_SETSYSZONE)]	= F(dt_setsyszone),
#ifdef TSN_DT_GETRTC
	[TSN_NUMBER(TSN_DT_GETRTC)]	= F(dt_getrtc),
	[TSN_NUMBER(TSN_DT_SETRTC)]	= F(dt_setrtc),
#endif
};
