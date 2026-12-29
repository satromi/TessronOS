/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	rtclocal.c
 *	A real time clock that may keep the local time (design 9.5.1), as a
 *	PC's does: the calendar's part of reading and writing it, and its
 *	setting.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dt.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/proc.h>
#include <ts/sysdef.h>
#include "sysdepend/x64/rtc.h"
#include "obj/obj.h"
#include "dtrtc.h"
#include <ts/dlog.h>

#define SEC_PER_MIN	60
#define SEC_PER_HOUR	3600
#define UNIX_TRON	( 473385600LL )	/* seconds from 1970-01-01 to 1985-01-01 */
#define RTC_OFS_NONE	( 0x7fffffff )
#define RTC_OFS_MAX	( 24 * 60 )
#define RTC_CHECK_MS	( 60 * 1000 )	/* how often the offset the RTC is to hold is looked at */

LOCAL BOOL	rtc_local = (BOOL)CNF_RTC_LOCAL;	/* the setting: the RTC keeps the local time */
LOCAL INT	rtc_kept = RTC_OFS_NONE;	/* minutes east the calendar says the RTC was written with */
LOCAL INT	rtc_held = RTC_OFS_NONE;	/* minutes east the RTC holds, as last read or written */
LOCAL BOOL	rtc_written;			/* written since the start */
LOCAL BOOL	rtc_seen;			/* read at the start, the system clock taken from it */
LOCAL D		rtc_boot_wall, rtc_boot_utc;	/* what it read then, and what that was taken as */
LOCAL BOOL	rtc_conf;			/* the calendar has said how it is kept */
LOCAL ID	rtc_tskid;
LOCAL ID	rtc_sem;			/* one writer of the calendar at a time (a mutex, TA_INHERIT): the volume takes one */
#ifdef USE_KTEST
LOCAL INT	rtc_fw_test = RTC_OFS_NONE;
#endif

/*
 * The CMOS clock of a PC holds a wall clock (kernel/sysdepend/x64/rtc.c):
 * the local time where Windows keeps it, else UTC. Which is the zone the
 * firmware gives it when it gives one (EFI_TIME.TimeZone, from the
 * loader), else the setting kept in the calendar (rtc_local; until the
 * calendar is read, CNF_RTC_LOCAL).
 *
 * A clock in the local time is read by the offset it was last written
 * with, which the calendar records (rtcofs), not by the zone's rules
 * alone: after the end or the start of summer time with the machine off
 * the clock still holds the old offset, and the hour that comes twice
 * at the end of summer time is told apart. With no record it is read by
 * the rules, that hour taken as summer time, as dt_mktime_local takes
 * it. Whenever the offset it is to hold changes -- summer time begins
 * or ends, the zone or the setting is changed -- it is written again
 * from the system clock, which stays as it is, and the offset recorded.
 */

/* The zone the firmware gave its clock, minutes east */
LOCAL BOOL rtc_fw( INT *p_minutes )
{
#ifdef USE_KTEST
	if ( rtc_fw_test != RTC_OFS_NONE ) {
		*p_minutes = rtc_fw_test;
		return TRUE;
	}
#endif
	return knl_rtc_fw_zone(p_minutes);
}

/* The system's zone, minutes east without summer time */
LOCAL INT zone_min( void )
{
	INT	tz = 0;

	(void)dt_getsystz(&tz);
	return tz;
}

/* The offset the RTC is to hold at a moment (UNIX seconds), minutes east */
LOCAL INT rtc_ofs_at( D utc )
{
	INT	fw;

	if ( rtc_fw(&fw) ) {
		return fw;
	}
	if ( !rtc_local ) {
		return 0;
	}
	return zone_min() + ( knl_dt_dst_at((TS_TIME)( utc - UNIX_TRON )) ? 60 : 0 );
}

/* The RTC's wall clock (seconds from 1970-01-01 of that clock) as UTC */
EXPORT D knl_dt_rtc_to_utc( D wall )
{
	INT	fw;
	D	utc;

	if ( rtc_fw(&fw) ) {
		utc = wall - (D)fw * SEC_PER_MIN;
	} else if ( !rtc_local ) {
		utc = wall;
	} else if ( rtc_kept != RTC_OFS_NONE ) {
		utc = wall - (D)rtc_kept * SEC_PER_MIN;
	} else {
		utc = wall - (D)zone_min() * SEC_PER_MIN;
		if ( knl_dt_dst_at((TS_TIME)( utc - SEC_PER_HOUR - UNIX_TRON )) ) {
			utc -= SEC_PER_HOUR;
		}
	}
	rtc_held = (INT)( ( wall - utc ) / SEC_PER_MIN );
	if ( !rtc_seen ) {
		rtc_seen = TRUE;
		rtc_boot_wall = wall;
		rtc_boot_utc = utc;
	}
	return utc;
}

/* UTC (UNIX seconds) as the RTC is to hold it */
EXPORT D knl_dt_utc_to_rtc( D utc )
{
	INT	ofs = rtc_ofs_at(utc);

	rtc_held = ofs;
	rtc_written = TRUE;
	return utc + (D)ofs * SEC_PER_MIN;
}

/* Whether the system clock says the time: set, or taken from an RTC that had one */
LOCAL BOOL rtc_clock_set( void )
{
	return (BOOL)( rtc_written || ( rtc_seen && rtc_boot_utc >= UNIX_TRON ) );
}

/* The RTC written from the system clock, which stays as it is */
LOCAL void rtc_resync( void )
{
	TS_TIME	t;

	if ( rtc_clock_set() && dt_gettime(&t) >= E_OK ) {
		(void)knl_rtc_write((UD)( t + UNIX_TRON ));
	}
}

/*
 * The calendar written by one of the calendar's own writers at a time
 * (the zone, the setting, the task that looks at the RTC): the volume
 * takes one transaction at a time and refuses another with E_BUSY
 */
LOCAL void rtc_lock( void )
{
	if ( rtc_sem > 0 ) {
		(void)tk_loc_mtx(rtc_sem, TMO_FEVR);
	}
}

LOCAL void rtc_unlock( void )
{
	if ( rtc_sem > 0 ) {
		(void)tk_unl_mtx(rtc_sem);
	}
}

/* The calendar written with the zone as it is, and what rtc_put adds */
LOCAL ER store_zone( ID key )
{
	char	name[DT_ZONE_MAX];

	(void)dt_getsyszone(name, sizeof(name));
	return knl_dt_zone_store(key, zone_min(), name);
}

/* The setting and the offset the RTC holds, recorded in the calendar (rtc_lock held) */
LOCAL void rtc_store( void )
{
	TS_UUID	cal;
	ID	key;

	if ( ob_fnd_sys(SYSROLE_CALENDAR, SYSDEF_CALENDAR, &cal) < E_OK ) {
		return;
	}
	key = ob_opn_obj(&cal, OB_OP_ATRRD | OB_OP_ATRWR | OB_O_WEXCL);	/* read, changed, written back */
	if ( key > 0 ) {
		(void)store_zone(key);
		ob_cls_obj(key);
	}
}

/* The calendar's word on the RTC: the setting, and the offset it was written with */
LOCAL void rtc_conf_read( ID key )
{
	UB	*j = NULL;
	UB	w[8];
	SZ	asz = 0;
	D	v = 0;
	INT	c, p, len;

	len = knl_ob_atr_all(key, 0, &j, NULL);
	if ( len < 0 ) {
		return;
	}
	asz = (SZ)len;
	{
		c = knl_oj_path(j, (INT)asz, "tessronos", "calendar");
		p = ( c >= 0 ) ? knl_oj_member(j, (INT)asz, c, "rtc") : -1;
		if ( p >= 0 && knl_oj_str(j, (INT)asz, p, w, sizeof(w)) >= 0 ) {
			if ( knl_strcmp((char *)w, "local") == 0 ) rtc_local = TRUE;
			if ( knl_strcmp((char *)w, "utc") == 0 ) rtc_local = FALSE;
		}
		p = ( c >= 0 ) ? knl_oj_member(j, (INT)asz, c, "rtcofs") : -1;
		if ( p >= 0 && knl_oj_num(j, (INT)asz, p, &v) && v >= -RTC_OFS_MAX && v <= RTC_OFS_MAX ) {
			rtc_kept = (INT)v;
		}
	}
	Kfree(j);
}

/* A moment (UNIX seconds) as "2026-10-19 21:00:05" */
LOCAL void rtc_text( D sec, char *b )
{
	TS_TIME	t = (TS_TIME)( sec - UNIX_TRON );
	TS_TM	tm;

	(void)dt_gmtime(&t, &tm);
	if ( dt_strftime(b, 24, "%F %T", &tm) < 0 ) b[0] = '\0';
}

/*
 * The calendar read: the system clock taken from the RTC again as the
 * calendar says it is kept, when nothing has set the clock since the
 * start. The RTC is left as it is.
 */
LOCAL BOOL	rtc_told;

LOCAL void rtc_follow( void )
{
	char	w[24], u[24], zone[DT_ZONE_MAX];
	INT	fw;
	D	utc, d = 0;

	if ( !rtc_seen ) {
		return;
	}
	if ( !rtc_written && rtc_boot_utc >= UNIX_TRON ) {
		utc = knl_dt_rtc_to_utc(rtc_boot_wall);
		d = utc - rtc_boot_utc;
		if ( d != 0 ) {
			knl_rtc_shift(d);
			rtc_boot_utc = utc;
			knl_dt_time_set();
		}
	}
	if ( rtc_told && d == 0 ) {
		return;
	}
	rtc_told = TRUE;
	rtc_text(rtc_boot_wall, w);
	rtc_text(rtc_boot_utc, u);
	if ( rtc_fw(&fw) ) {
		DLOG(SYS, (UB *)"rtc: read %s at the start, in the firmware's zone (%d min east): UTC %s\n",
			  w, fw, u);
	} else if ( rtc_local ) {
		(void)dt_getsyszone(zone, sizeof(zone));
		DLOG(SYS, (UB *)"rtc: read %s at the start, kept as the local time (%s, %d min east, %s): UTC %s\n",
			  w, ( zone[0] != 0 ) ? zone : "no name", (INT)( ( rtc_boot_wall - rtc_boot_utc ) / SEC_PER_MIN ),
			  ( rtc_kept != RTC_OFS_NONE ) ? "as last written" : "by the zone's rules", u);
	} else {
		DLOG(SYS, (UB *)"rtc: read %s at the start, kept as UTC: UTC %s\n", w, u);
	}
	if ( d != 0 ) {
		DLOG(SYS, (UB *)"rtc: the system clock moved %d s, as the calendar says the RTC is kept\n", (INT)d);
	}
}

/*
 * The offset the RTC is to hold looked at: written again when it has
 * changed (summer time began or ended, here or while the machine was
 * off), and recorded in the calendar
 */
EXPORT void knl_dt_rtc_check( void )
{
	TS_TIME	t;
	INT	fw, want;

	if ( !rtc_conf || !rtc_clock_set() || dt_gettime(&t) < E_OK ) {
		return;
	}
	want = rtc_ofs_at((D)t + UNIX_TRON);
	if ( !rtc_fw(&fw) && rtc_held != RTC_OFS_NONE && want != rtc_held ) {
		DLOG(SYS, (UB *)"rtc: written again: %d min east of UTC, it held %d\n", want, rtc_held);
		(void)knl_rtc_write((UD)( t + UNIX_TRON ));
	}
	if ( rtc_held != RTC_OFS_NONE && rtc_held != rtc_kept ) {
		rtc_lock();
		rtc_store();
		rtc_unlock();
		rtc_kept = rtc_held;		/* not asked again every time, whether or not the calendar took it */
	}
}

LOCAL void rtc_task( INT stacd, void *exinf )
{
	for (;;) {
		knl_dt_rtc_check();
		(void)tk_slp_tsk(RTC_CHECK_MS);
	}
}

/* The zone changed: an RTC in the local time written again for it, the system clock kept */
LOCAL void rtc_zone_moved( void )
{
	INT	fw;

	if ( rtc_conf && rtc_local && !rtc_fw(&fw) ) {
		rtc_resync();
		if ( rtc_held != rtc_kept ) {
			rtc_store();
		}
	}
}

/* The calendar was read, or there is none */
LOCAL void rtc_loaded( void )
{
	T_CMTX	cmtx;
	T_CTSK	ctsk;
	ID	id;

	rtc_conf = TRUE;		/* the calendar's word, or none: the defaults stand */
	rtc_follow();
	if ( rtc_tskid > 0 ) {
		return;
	}
	if ( rtc_sem <= 0 ) {
		cmtx.exinf   = NULL;
		cmtx.mtxatr  = TA_INHERIT;
		cmtx.ceilpri = 0;
		id = tk_cre_mtx(&cmtx);
		if ( id > 0 ) {
			rtc_sem = id;
		}
	}
	ctsk.exinf   = NULL;
	ctsk.tskatr  = TA_HLNG | TA_RNG0;
	ctsk.task    = (FP)rtc_task;
	ctsk.itskpri = 30;
	ctsk.stksz   = 16 * 1024;
	id = tk_cre_tsk(&ctsk);
	if ( id > 0 && tk_sta_tsk(id, 0) >= E_OK ) {
		rtc_tskid = id;
	}
}

/* The setting and the offset the RTC holds, beside the zone in the calendar's metadata */
LOCAL INT rtc_put( UB *v, INT n, INT max )
{
	n = knl_oj_put(v, n, max, rtc_local ? ",\"rtc\":\"local\"" : ",\"rtc\":\"utc\"");
	if ( rtc_held != RTC_OFS_NONE ) {
		n = knl_oj_put(v, n, max, ",\"rtcofs\":");
		n = knl_oj_put_num(v, n, max, rtc_held);
	}
	return n;
}

LOCAL void rtc_stored( void )
{
	rtc_kept = rtc_held;
}

LOCAL CONST T_DTRTC	rtc_part = {
	rtc_put, rtc_stored, rtc_conf_read, rtc_loaded, rtc_lock, rtc_unlock, rtc_zone_moved
};

EXPORT void knl_dt_rtc_init( void )
{
	knl_dt_rtc_def(&rtc_part);
	knl_rtc_wall_def(knl_dt_rtc_to_utc, knl_dt_utc_to_rtc);
}

/* ---------------------------------------------------------------- the RTC's setting */

EXPORT ER dt_getrtc( INT *p_mode )
{
	INT	fw;

	if ( p_mode == NULL ) {
		return E_PAR;
	}
	if ( rtc_fw(&fw) ) {
		*p_mode = DT_RTC_FIRMWARE | ( ( fw != 0 ) ? DT_RTC_LOCAL : DT_RTC_UTC );
	} else {
		*p_mode = rtc_local ? DT_RTC_LOCAL : DT_RTC_UTC;
	}
	return E_OK;
}

/*
 * The RTC kept in the local time or in UTC: written into the calendar
 * as the caller may write its attributes (as the zone is), and the RTC
 * written again from the system clock, which stays as it is. With no
 * calendar to write -- no volume yet -- only an administrator may set
 * it, until the calendar says otherwise.
 */
EXPORT ER dt_setrtc( INT mode )
{
	TS_UUID	cal;
	ID	key;
	ER	er = E_OK;
	BOOL	was = rtc_local;

	if ( mode != DT_RTC_UTC && mode != DT_RTC_LOCAL ) {
		return E_PAR;
	}
	if ( ob_fnd_sys(SYSROLE_CALENDAR, SYSDEF_CALENDAR, &cal) < E_OK ) {
		return E_SYS;
	}
	rtc_lock();
	key = ob_opn_obj(&cal, OB_OP_ATRRD | OB_OP_ATRWR | OB_O_WEXCL);	/* read, changed, written back */
	if ( key <= 0 && ( key != E_NOEXS || !knl_ob_is_admin(knl_ob_crd_of(ts_get_pid())) ) ) {
		rtc_unlock();
		return ( key == E_NOEXS ) ? E_OACV : (ER)key;
	}
	rtc_local = (BOOL)( mode == DT_RTC_LOCAL );
	if ( rtc_local != was ) {
		rtc_resync();
	}
	if ( key > 0 ) {
		er = store_zone(key);
		ob_cls_obj(key);
		if ( er < E_OK && rtc_local != was ) {
			rtc_local = was;
			rtc_resync();
		}
	}
	rtc_unlock();
	if ( er >= E_OK && rtc_local != was ) {
		DLOG(SYS, (UB *)"rtc: kept as %s from now\n", rtc_local ? "the local time" : "UTC");
		knl_dt_time_set();
	}
	return er;
}

#ifdef USE_KTEST
/*
 * For the tests: the firmware's zone as if it gave one (RTC_OFS_NONE: as
 * it does), the offset recorded, the one held, and the start taken
 * again -- the RTC read as at the start with the setting given, and the
 * system clock set from it -- before the calendar is read again
 */
EXPORT void knl_dt_rtc_test_fw( INT minutes )
{
	rtc_fw_test = minutes;
}

EXPORT void knl_dt_rtc_test_kept( INT minutes )
{
	rtc_kept = minutes;
}

EXPORT INT knl_dt_rtc_test_held( void )
{
	return rtc_held;
}

EXPORT ER knl_dt_rtc_test_start( BOOL local )
{
	TS_TIME	t;
	D	wall;
	ER	er = knl_rtc_read_wall(&wall);

	if ( er < E_OK || dt_gettime(&t) < E_OK ) {
		return ( er < E_OK ) ? er : E_SYS;
	}
	rtc_local = local;
	rtc_seen = FALSE;
	rtc_written = FALSE;
	rtc_told = FALSE;
	(void)knl_dt_rtc_to_utc(wall);
	knl_rtc_shift(rtc_boot_utc - ( (D)t + UNIX_TRON ));
	return E_OK;
}
#endif /* USE_KTEST */
