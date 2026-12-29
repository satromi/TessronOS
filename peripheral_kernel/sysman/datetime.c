/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	datetime.c
 *	Calendar (T2EX dt_, design 12.3).
 *
 *	The conversion between a day number and a civil date uses the
 *	era based formulas, which are exact for the whole range of a 64 bit
 *	second count and need no table of leap years.
 *
 *	Setting the time and the zone goes through objects (design 12.3.1).
 *	The time is the clock device's: whoever sets it must be one who may
 *	write the clock. The zone is kept in the metadata of the calendar
 *	object (SYSDEF_CALENDAR, tessronos.calendar.tz and .zone): setting it
 *	is writing that object's attributes, as its protection lets the
 *	caller, and it is read back from there when a volume comes. Either
 *	change is told on the clock with OB_E_CHANGE; the zone's also on the
 *	calendar, as any change of attributes is.
 *
 *	The zone is its standard offset, in minutes east of UTC, and the name
 *	of the IANA time zone it stands for ("Asia/Tokyo"), which programs
 *	with a time zone database of their own (the browser's ICU) use. The
 *	local time follows summer time in the zones whose name is in the
 *	table of rules below (the United States and Canada, the European
 *	Union, the south-east of Australia, New Zealand).
 *
 *	On a PC the RTC may keep the local time, as Windows keeps it, or UTC:
 *	the calendar says which (tessronos.calendar.rtc, "local" or "utc"),
 *	and the offset from UTC it was last written with (.rtcofs, minutes
 *	east), by which it is read (rtclocal.c, which such a machine has).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/dt.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/proc.h>
#include <ts/sysdef.h>
#include "obj/obj.h"
#include "sysman.h"
#include "dtrtc.h"
#include <ts/dlog.h>

#define SEC_PER_MIN	60
#define SEC_PER_HOUR	3600
#define SEC_PER_DAY	86400

#define TZ_MIN		( -12 * 60 )
#define TZ_MAX		( 14 * 60 )

LOCAL INT	sys_tz = CNF_TIMEZONE;	/* minutes east of UTC, until the calendar says */
LOCAL char	sys_zone[DT_ZONE_MAX] = CNF_TIMEZONE_NAME;	/* its IANA name, "" when none */

/* The summer time rules, and the zones that keep them */
#define DST_NONE	0
#define DST_US		1	/* 2nd Sunday of March 2:00 to 1st Sunday of November 2:00, local */
#define DST_EU		2	/* last Sunday of March to last Sunday of October, 1:00 UTC */
#define DST_AU		3	/* 1st Sunday of October 2:00 to 1st Sunday of April 3:00, local */
#define DST_NZ		4	/* last Sunday of September 2:00 to 1st Sunday of April 3:00, local */

LOCAL CONST struct {
	CONST char	*name;
	UB		rule;
} dst_zones[] = {
	{ "America/Anchorage", DST_US },	{ "America/Los_Angeles", DST_US },
	{ "America/Denver", DST_US },		{ "America/Chicago", DST_US },
	{ "America/New_York", DST_US },		{ "America/Halifax", DST_US },
	{ "Atlantic/Azores", DST_EU },		{ "Europe/London", DST_EU },
	{ "Europe/Paris", DST_EU },		{ "Europe/Berlin", DST_EU },
	{ "Europe/Athens", DST_EU },		{ "Australia/Adelaide", DST_AU },
	{ "Australia/Sydney", DST_AU },		{ "Australia/Melbourne", DST_AU },
	{ "Pacific/Auckland", DST_NZ },
};

LOCAL UB	sys_dst = DST_NONE;	/* the rule of sys_zone */

#define ZONE_V_MAX	( 96 + DT_ZONE_MAX * 2 )	/* the zone, and what the RTC's part adds, as JSON */

LOCAL CONST T_DTRTC	*dt_rtc = NULL;	/* a clock that may keep the local time, NULL with none */

LOCAL CONST char *wday_short[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
LOCAL CONST char *wday_long[]  = { "Sunday", "Monday", "Tuesday", "Wednesday",
				   "Thursday", "Friday", "Saturday" };
LOCAL CONST char *mon_short[]  = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
				   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
LOCAL CONST char *mon_long[]   = { "January", "February", "March", "April",
				   "May", "June", "July", "August",
				   "September", "October", "November", "December" };

/*
 * Days since 1985-01-01 to a civil date. The arithmetic counts from
 * 0000-03-01; 1985-01-01 is day 724947 of it.
 */
LOCAL void civil_from_days( D days, D *p_y, INT *p_m, INT *p_d )
{
	D	era, doe, yoe, y, doy, mp;
	INT	m, d;

	days += 724947;
	era = ( (days >= 0) ? days : days - 146096 ) / 146097;
	doe = days - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y   = yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp  = (5 * doy + 2) / 153;
	d   = (INT)(doy - (153 * mp + 2) / 5 + 1);
	m   = (INT)(mp + ( mp < 10 ? 3 : -9 ));

	*p_y = y + ( (m <= 2) ? 1 : 0 );
	*p_m = m;
	*p_d = d;
}

/*
 * A civil date to days since 1985-01-01
 */
LOCAL D days_from_civil( D y, INT m, INT d )
{
	D	era, yoe, doy, doe;

	y -= ( m <= 2 ) ? 1 : 0;
	era = ( (y >= 0) ? y : y - 399 ) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + ( (m > 2) ? -3 : 9 )) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

	return era * 146097 + doe - 724947;
}

/* The day of the week of a day number, Sunday 0 (1985-01-01 was a Tuesday) */
LOCAL INT wday_of( D days )
{
	D	w = ( days + 2 ) % 7;

	return (INT)( ( w < 0 ) ? w + 7 : w );
}

/* The n-th Sunday of a month (the last when n is 0), as a day number */
LOCAL D sunday_of( D y, INT m, INT n )
{
	D	d;

	if ( n > 0 ) {
		d = days_from_civil(y, m, 1);
		return d + ( 7 - wday_of(d) ) % 7 + (D)( n - 1 ) * 7;
	}
	d = ( ( m == 12 ) ? days_from_civil(y + 1, 1, 1) : days_from_civil(y, m + 1, 1) ) - 1;
	return d - wday_of(d);
}

/* The rule of a zone's name */
LOCAL UB dst_rule( CONST char *name )
{
	INT	i;

	for ( i = 0; i < (INT)( sizeof(dst_zones) / sizeof(dst_zones[0]) ); i++ ) {
		if ( knl_strcmp(dst_zones[i].name, name) == 0 ) {
			return dst_zones[i].rule;
		}
	}
	return DST_NONE;
}

LOCAL ER to_tm( TS_TIME t, TS_TM *tm );

/* Whether the system's zone keeps summer time at a moment (UTC) */
EXPORT BOOL knl_dt_dst_at( TS_TIME t )
{
	TS_TM	tm;
	TS_TIME	std = (TS_TIME)sys_tz * SEC_PER_MIN, a, b;
	D	y;

	if ( sys_dst == DST_NONE ) {
		return FALSE;
	}
	(void)to_tm(t + std, &tm);
	y = (D)tm.tm_year + 1900;
	switch ( sys_dst ) {
	case DST_US:
		a = sunday_of(y, 3, 2) * SEC_PER_DAY + 2 * SEC_PER_HOUR - std;
		b = sunday_of(y, 11, 1) * SEC_PER_DAY + 1 * SEC_PER_HOUR - std;
		return (BOOL)( t >= a && t < b );
	case DST_EU:
		a = sunday_of(y, 3, 0) * SEC_PER_DAY + 1 * SEC_PER_HOUR;
		b = sunday_of(y, 10, 0) * SEC_PER_DAY + 1 * SEC_PER_HOUR;
		return (BOOL)( t >= a && t < b );
	case DST_AU:
	case DST_NZ:
		a = sunday_of(y, ( sys_dst == DST_AU ) ? 10 : 9, ( sys_dst == DST_AU ) ? 1 : 0) * SEC_PER_DAY
		  + 2 * SEC_PER_HOUR - std;
		b = sunday_of(y, 4, 1) * SEC_PER_DAY + 2 * SEC_PER_HOUR - std;
		return (BOOL)( t >= a || t < b );
	default:
		return FALSE;
	}
}

LOCAL BOOL is_leap( D y )
{
	return ( (y % 4) == 0 && ((y % 100) != 0 || (y % 400) == 0) );
}

/* ---------------------------------------------------------------- the objects */

/* The time, or the zone, changed: those who watch the clock are told */
LOCAL void clock_told( void )
{
	knl_ob_post(&ob_uuid_clock, 1, OB_E_CHANGE, NULL);
}

/*
 * Whether the caller may set the time: it may write the clock device.
 * The kernel's own tasks act as the system, before the objects are
 * there as well.
 */
EXPORT ER knl_dt_may_set( void )
{
	ID	pid = ts_get_pid();

	if ( pid <= 0 ) {
		return E_OK;
	}
	return ( knl_ob_permit_on(&ob_uuid_clock, knl_ob_crd_of(pid)) & OB_OP_WRITE )
		? E_OK : E_OACV;
}

/* The time was set, by whatever call: told on the clock */
EXPORT void knl_dt_time_set( void )
{
	clock_told();
}

/* The zone written into the calendar's metadata, through a key that may */
EXPORT ER knl_dt_zone_store( ID key, INT minutes, CONST char *name )
{
	UB	*j = NULL;
	UB	v[ZONE_V_MAX];
	SZ	asz = 0;
	INT	n, len, cap = 0;
	ER	er;

	/* the metadata whole, with room for the zone written into it */
	len = knl_ob_atr_all(key, ZONE_V_MAX + 64, &j, &cap);
	er = ( len < 0 ) ? (ER)len : E_OK;
	asz = ( len > 0 ) ? (SZ)len : 0;
	if ( er >= E_OK ) {
		n = knl_oj_put(v, 0, sizeof(v), "{\"tz\":");
		n = knl_oj_put_num(v, n, sizeof(v), minutes);
		n = knl_oj_put(v, n, sizeof(v), ",\"zone\":");
		n = knl_oj_put_str(v, n, sizeof(v), (CONST UB *)name);
		if ( dt_rtc != NULL ) {
			n = dt_rtc->put(v, n, sizeof(v));
		}
		n = knl_oj_put(v, n, sizeof(v), "}");
		len = knl_oj_set_path(j, (INT)asz, cap, "tessronos", "calendar", v, n);
		er = ( len > 0 ) ? ob_set_atr(key, j, len) : E_LIMIT;
		if ( er >= E_OK && dt_rtc != NULL ) {
			dt_rtc->stored();
		}
	}
	if ( j != NULL ) Kfree(j);
	return er;
}

/*
 * The zone the calendar's metadata says, and its name into name ("" when
 * it names none); FALSE when it says no zone
 */
LOCAL BOOL zone_read( ID key, INT *p_minutes, char *name )
{
	UB	*j = NULL;
	SZ	asz = 0;
	D	v = 0;
	INT	p, c, len;
	BOOL	got = FALSE;

	name[0] = '\0';
	len = knl_ob_atr_all(key, 0, &j, NULL);
	if ( len < 0 ) {
		return FALSE;
	}
	asz = (SZ)len;
	{
		c = knl_oj_path(j, (INT)asz, "tessronos", "calendar");
		p = ( c >= 0 ) ? knl_oj_member(j, (INT)asz, c, "tz") : -1;
		got = (BOOL)( p >= 0 && knl_oj_num(j, (INT)asz, p, &v) && v >= TZ_MIN && v <= TZ_MAX );
		p = ( c >= 0 ) ? knl_oj_member(j, (INT)asz, c, "zone") : -1;
		if ( p < 0 || knl_oj_str(j, (INT)asz, p, (UB *)name, DT_ZONE_MAX) < 0 ) {
			name[0] = '\0';
		}
	}
	Kfree(j);
	if ( got ) {
		*p_minutes = (INT)v;
	}
	return got;
}

/*
 * The zone kept in the calendar, taken as the system's: at the start,
 * and whenever a volume comes, since the calendar may be on it.
 */
LOCAL void zone_load_cal( void )
{
	TS_UUID	cal;
	INT	z = 0;
	char	name[DT_ZONE_MAX];
	ID	key;

	if ( ob_fnd_sys(SYSROLE_CALENDAR, SYSDEF_CALENDAR, &cal) < E_OK ) {
		return;
	}
	key = ob_opn_obj(&cal, OB_OP_ATRRD);
	if ( key <= 0 ) {
		return;
	}
	if ( zone_read(key, &z, name) ) {
		if ( name[0] == '\0' && z == CNF_TIMEZONE ) {
			knl_strcpy(name, CNF_TIMEZONE_NAME);	/* kept before zones had names: the default's */
		}
		if ( z != sys_tz || knl_strcmp(name, sys_zone) != 0 ) {
			sys_tz = z;
			knl_strcpy(sys_zone, name);
			sys_dst = dst_rule(sys_zone);
			clock_told();
			knl_ob_passwd_kick();		/* /etc/localtime written again */
		}
	}
	if ( dt_rtc != NULL ) {
		dt_rtc->conf_read(key);
	}
	ob_cls_obj(key);
}

EXPORT void knl_dt_zone_load( void )
{
	zone_load_cal();
	if ( dt_rtc != NULL ) {
		dt_rtc->loaded();
	}
}

/* From the start, before anything reads the time */
EXPORT void knl_dt_rtc_def( CONST T_DTRTC *rtc )
{
	sys_dst = dst_rule(sys_zone);	/* the zone of the build, until the calendar's */
	dt_rtc = rtc;
}

/* ---------------------------------------------------------------- zone */

EXPORT ER dt_getsystz( INT *p_minutes )
{
	if ( p_minutes == NULL ) {
		return E_PAR;
	}
	*p_minutes = sys_tz;

	return E_OK;
}

/* The zone's IANA name into name (max bytes with the 0): its length, 0 when it has none */
EXPORT INT dt_getsyszone( char *name, INT max )
{
	INT	n = (INT)knl_strlen(sys_zone);

	if ( name == NULL || max <= n ) {
		return E_PAR;
	}
	knl_strcpy(name, sys_zone);
	return n;
}

/*
 * The zone set by its offset alone: the name kept when the offset is the
 * zone's already, dropped otherwise (it would say another offset)
 */
EXPORT ER dt_setsystz( INT minutes )
{
	char	name[DT_ZONE_MAX];

	knl_strcpy(name, ( minutes == sys_tz ) ? sys_zone : "");
	return dt_setsyszone(name, minutes);
}

/*
 * The zone set, its name and its standard offset: written into the
 * calendar as the caller may write its attributes. With no calendar to
 * write -- no volume yet -- only an administrator may set it, and only
 * until the calendar says otherwise. A name is letters, digits and
 * "/_+-", as the IANA names are.
 */
LOCAL ER zone_set( CONST char *name, INT minutes )
{
	TS_UUID	cal;
	ID	key;
	ER	er;
	INT	i;

	if ( minutes < TZ_MIN || minutes > TZ_MAX || name == NULL ) {
		return E_PAR;
	}
	for ( i = 0; name[i] != '\0'; i++ ) {
		char	c = name[i];

		if ( i >= DT_ZONE_MAX - 1 || !( ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' )
		  || ( c >= '0' && c <= '9' ) || c == '/' || c == '_' || c == '+' || c == '-' ) ) {
			return E_PAR;
		}
	}
	if ( ob_fnd_sys(SYSROLE_CALENDAR, SYSDEF_CALENDAR, &cal) < E_OK ) {
		return E_SYS;
	}
	key = ob_opn_obj(&cal, OB_OP_ATRRD | OB_OP_ATRWR | OB_O_WEXCL);	/* read, changed, written back */
	if ( key > 0 ) {
		er = knl_dt_zone_store(key, minutes, name);
		ob_cls_obj(key);
		if ( er < E_OK ) {
			return er;
		}
	} else if ( key != E_NOEXS || !knl_ob_is_admin(knl_ob_crd_of(ts_get_pid())) ) {
		return ( key == E_NOEXS ) ? E_OACV : (ER)key;
	}
	if ( minutes != sys_tz || knl_strcmp(name, sys_zone) != 0 ) {
		sys_tz = minutes;
		knl_strcpy(sys_zone, name);
		sys_dst = dst_rule(sys_zone);
		clock_told();
		knl_ob_passwd_kick();		/* /etc/localtime written again */
		if ( dt_rtc != NULL ) {
			dt_rtc->zone_moved();
		}
	}
	return E_OK;
}

/* The zone set; one writer of the calendar at a time where the RTC's part writes it too */
EXPORT ER dt_setsyszone( CONST char *name, INT minutes )
{
	ER	er;

	if ( dt_rtc != NULL ) dt_rtc->lock();
	er = zone_set(name, minutes);
	if ( dt_rtc != NULL ) dt_rtc->unlock();
	return er;
}

/* ---------------------------------------------------------------- convert */

LOCAL ER to_tm( TS_TIME t, TS_TM *tm )
{
	D	days = t / SEC_PER_DAY;
	D	rem  = t % SEC_PER_DAY;
	D	y;
	INT	m, d;

	if ( rem < 0 ) { rem += SEC_PER_DAY; days--; }

	civil_from_days(days, &y, &m, &d);

	tm->tm_sec  = (INT)(rem % SEC_PER_MIN);
	tm->tm_min  = (INT)((rem / SEC_PER_MIN) % SEC_PER_MIN);
	tm->tm_hour = (INT)(rem / SEC_PER_HOUR);
	tm->tm_mday = d;
	tm->tm_mon  = m - 1;
	tm->tm_year = (INT)(y - 1900);
	/* 1985-01-01 was a Tuesday */
	tm->tm_wday = (INT)(((days % 7) + 9) % 7);
	tm->tm_yday = (INT)(days - days_from_civil(y, 1, 1));
	tm->tm_isdst = 0;

	return E_OK;
}

EXPORT ER dt_gmtime( CONST TS_TIME *t, TS_TM *tm )
{
	if ( t == NULL || tm == NULL ) {
		return E_PAR;
	}
	return to_tm(*t, tm);
}

EXPORT ER dt_localtime( CONST TS_TIME *t, TS_TM *tm )
{
	if ( t == NULL || tm == NULL ) {
		return E_PAR;
	}
	BOOL	dst = knl_dt_dst_at(*t);
	ER	er = to_tm(*t + (TS_TIME)( sys_tz + ( dst ? 60 : 0 ) ) * SEC_PER_MIN, tm);

	tm->tm_isdst = dst ? 1 : 0;
	return er;
}

EXPORT ER dt_mktime( CONST TS_TM *tm, TS_TIME *p_t )
{
	D	y, days;
	INT	m;

	if ( tm == NULL || p_t == NULL ) {
		return E_PAR;
	}
	/* months outside 0-11 are carried into the year */
	y = (D)tm->tm_year + 1900 + tm->tm_mon / 12;
	m = tm->tm_mon % 12;
	if ( m < 0 ) { m += 12; y--; }

	days = days_from_civil(y, m + 1, tm->tm_mday);
	*p_t = days * SEC_PER_DAY
	     + (TS_TIME)tm->tm_hour * SEC_PER_HOUR
	     + (TS_TIME)tm->tm_min * SEC_PER_MIN
	     + tm->tm_sec;

	return E_OK;
}

EXPORT ER dt_mktime_local( CONST TS_TM *tm, TS_TIME *p_t )
{
	ER	er = dt_mktime(tm, p_t);

	if ( er >= E_OK ) {
		/* in summer time the clock is an hour ahead of the standard offset */
		*p_t -= (TS_TIME)sys_tz * SEC_PER_MIN;
		if ( knl_dt_dst_at(*p_t - SEC_PER_HOUR) ) {
			*p_t -= SEC_PER_HOUR;
		}
	}
	return er;
}

/* ---------------------------------------------------------------- clock */

EXPORT ER dt_gettime( TS_TIME *p_t )
{
	SYSTIM	tim;
	ER	er;

	if ( p_t == NULL ) {
		return E_PAR;
	}
	er = tk_get_tim(&tim);
	if ( er < E_OK ) {
		return er;
	}
	*p_t = (D)((((UD)(UW)tim.hi << 32) | tim.lo) / 1000);

	return E_OK;
}

/* The clock set, the caller's right to already known */
EXPORT ER knl_dt_set_clock( TS_TIME t )
{
	SYSTIM	tim;
	UD	ms;

	if ( t < 0 ) {
		return E_PAR;		/* before the origin of the system time */
	}
	ms = (UD)t * 1000;
	tim.hi = (W)(ms >> 32);
	tim.lo = (UW)ms;

	return tk_set_tim(&tim);
}

/* The clock set, as the caller may write the clock device; told on it */
EXPORT ER dt_settime( TS_TIME t )
{
	ER	er;

	if ( t < 0 ) {
		return E_PAR;
	}
	er = knl_dt_may_set();
	if ( er >= E_OK ) {
		er = knl_dt_set_clock(t);
	}
	if ( er >= E_OK ) {
		clock_told();
	}
	return er;
}

/* ---------------------------------------------------------------- the zone for C libraries */

/*
 * The zone as POSIX's TZ says it, for a C library without the zone
 * database (musl, newlib): the name of the standard time, its offset
 * (west of UTC positive), and for a zone of summer time its name and
 * when it begins and ends, as the rules above (dst_at) put it. The
 * names are those the zones are known by; a zone without one is named
 * by its offset (<+0530>), as the zone database names them.
 */
LOCAL CONST struct {
	CONST char	*zone, *std, *dst;
} tz_abbr[] = {
	{ "Asia/Tokyo", "JST", NULL },			{ "Asia/Seoul", "KST", NULL },
	{ "Asia/Shanghai", "CST", NULL },		{ "Asia/Kolkata", "IST", NULL },
	{ "UTC", "UTC", NULL },
	{ "America/Anchorage", "AKST", "AKDT" },	{ "America/Los_Angeles", "PST", "PDT" },
	{ "America/Denver", "MST", "MDT" },		{ "America/Chicago", "CST", "CDT" },
	{ "America/New_York", "EST", "EDT" },		{ "America/Halifax", "AST", "ADT" },
	{ "Europe/London", "GMT", "BST" },		{ "Europe/Paris", "CET", "CEST" },
	{ "Europe/Berlin", "CET", "CEST" },		{ "Europe/Athens", "EET", "EEST" },
	{ "Australia/Adelaide", "ACST", "ACDT" },	{ "Australia/Sydney", "AEST", "AEDT" },
	{ "Australia/Melbourne", "AEST", "AEDT" },	{ "Pacific/Auckland", "NZST", "NZDT" },
};

typedef struct {
	char	*b;
	INT	n, max;
} TZBUF;

LOCAL void tz_put( TZBUF *t, CONST char *s )
{
	while ( *s != '\0' ) {
		if ( t->n < t->max - 1 ) t->b[t->n] = *s;
		t->n++;
		s++;
	}
}

LOCAL void tz_num( TZBUF *t, INT v, INT digits )
{
	char	d[12], c[2];
	INT	k = 0;

	do {
		d[k++] = (char)( '0' + v % 10 );
		v /= 10;
	} while ( v != 0 || k < digits );
	c[1] = '\0';
	while ( k > 0 ) {
		c[0] = d[--k];
		tz_put(t, c);
	}
}

/* An offset of minutes east as POSIX writes it: west positive, [-]h[:mm] */
LOCAL void tz_ofs( TZBUF *t, INT min )
{
	INT	a = ( min < 0 ) ? -min : min;

	if ( min > 0 ) tz_put(t, "-");
	tz_num(t, a / 60, 1);
	if ( a % 60 != 0 ) {
		tz_put(t, ":");
		tz_num(t, a % 60, 2);
	}
}

/* A name of the zone database's form for an offset of minutes east: <+09>, <-0330> */
LOCAL void tz_numname( TZBUF *t, INT min )
{
	INT	a = ( min < 0 ) ? -min : min;

	tz_put(t, ( min < 0 ) ? "<-" : "<+");
	tz_num(t, a / 60, 2);
	if ( a % 60 != 0 ) tz_num(t, a % 60, 2);
	tz_put(t, ">");
}

/* The names of the zone: std and dst (NULL for none), or FALSE when it has none of its own */
LOCAL BOOL tz_names( CONST char **p_std, CONST char **p_dst )
{
	INT	i;

	for ( i = 0; i < (INT)( sizeof(tz_abbr) / sizeof(tz_abbr[0]) ); i++ ) {
		if ( knl_strcmp(tz_abbr[i].zone, sys_zone) == 0 ) {
			*p_std = tz_abbr[i].std;
			*p_dst = tz_abbr[i].dst;
			return TRUE;
		}
	}
	if ( sys_zone[0] == '\0' && sys_tz == 540 ) {
		*p_std = "JST";		/* the zone of the build named by its offset alone */
		*p_dst = NULL;
		return TRUE;
	}
	return FALSE;
}

/* "/h" after a date of a rule, at h:00 local (h may be below 0 or past 24, as POSIX lets it) */
LOCAL void tz_at( TZBUF *t, INT h )
{
	if ( h == 2 ) return;			/* POSIX's default */
	tz_put(t, "/");
	if ( h < 0 ) {
		tz_put(t, "-");
		h = -h;
	}
	tz_num(t, h, 1);
}

/* POSIX TZ of the zone into buf (max bytes with the 0): its length, more than max - 1 when it did not fit */
EXPORT INT knl_dt_posix_tz( char *buf, INT max )
{
	TZBUF		t;
	CONST char	*std = NULL, *dst = NULL;
	INT		h = sys_tz / 60;
	BOOL		named = tz_names(&std, &dst);

	t.b = buf;
	t.n = 0;
	t.max = max;
	if ( named ) tz_put(&t, std); else tz_numname(&t, sys_tz);
	tz_ofs(&t, sys_tz);
	if ( sys_dst != DST_NONE ) {
		if ( named && dst != NULL ) tz_put(&t, dst); else tz_numname(&t, sys_tz + 60);
		switch ( sys_dst ) {
		case DST_US:	tz_put(&t, ",M3.2.0,M11.1.0"); break;
		case DST_EU:	/* at 1:00 UTC, as local standard time and local summer time say it */
			tz_put(&t, ",M3.5.0");
			tz_at(&t, 1 + h);
			tz_put(&t, ",M10.5.0");
			tz_at(&t, 2 + h);
			break;
		case DST_AU:	tz_put(&t, ",M10.1.0,M4.1.0/3"); break;
		case DST_NZ:	tz_put(&t, ",M9.5.0,M4.1.0/3"); break;
		}
	}
	if ( max > 0 ) buf[( t.n < max ) ? t.n : max - 1] = '\0';
	return t.n;
}

/*
 * The zone as the file /etc/localtime of Linux holds it (TZif, version
 * 2; RFC 8536), for a C library that reads it when it is given no TZ:
 * one type, the standard time, from a time before any, and the TZ of
 * knl_dt_posix_tz after it, which the library follows from then on,
 * the summer time too. Its length into buf of max bytes, or E_PAR when
 * it does not fit.
 */
#define TZIF_HEAD	44

LOCAL UB *tzif_be( UB *p, UD v, INT n )
{
	INT	i;

	for ( i = n - 1; i >= 0; i-- ) {
		p[i] = (UB)v;
		v >>= 8;
	}
	return p + n;
}

LOCAL UB *tzif_head( UB *p, UINT timecnt, UINT charcnt )
{
	knl_memset(p, 0, TZIF_HEAD);
	p[0] = 'T'; p[1] = 'Z'; p[2] = 'i'; p[3] = 'f'; p[4] = '2';
	(void)tzif_be(p + 32, timecnt, 4);	/* isutcnt, isstdcnt, leapcnt are 0 */
	(void)tzif_be(p + 36, 1, 4);		/* typecnt */
	(void)tzif_be(p + 40, charcnt, 4);
	return p + TZIF_HEAD;
}

EXPORT INT knl_dt_tzif( UB *buf, INT max )
{
	char		tz[64], abbr[16];
	CONST char	*std = NULL, *dst = NULL;
	INT		tzl, al, need, a;
	UB		*p = buf;
	TZBUF		t;

	t.b = abbr;
	t.n = 0;
	t.max = sizeof(abbr);
	tzl = knl_dt_posix_tz(tz, sizeof(tz));
	if ( tz_names(&std, &dst) ) {
		tz_put(&t, std);
	} else {
		a = ( sys_tz < 0 ) ? -sys_tz : sys_tz;
		tz_put(&t, ( sys_tz < 0 ) ? "-" : "+");		/* the database's name without its <> */
		tz_num(&t, a / 60, 2);
		if ( a % 60 != 0 ) tz_num(&t, a % 60, 2);
	}
	abbr[( t.n < (INT)sizeof(abbr) ) ? t.n : (INT)sizeof(abbr) - 1] = '\0';
	al = (INT)knl_strlen(abbr) + 1;
	need = TZIF_HEAD + 6 + al + TZIF_HEAD + 8 + 1 + 6 + al + 1 + tzl + 1;
	if ( tzl >= (INT)sizeof(tz) || need > max ) {
		return E_PAR;
	}
	/* version 1: no transitions, the one type */
	p = tzif_head(p, 0, (UINT)al);
	p = tzif_be(p, (UD)(D)( sys_tz * SEC_PER_MIN ), 4);
	*p++ = 0;				/* isdst */
	*p++ = 0;				/* abbreviation's index */
	knl_memcpy(p, abbr, al);
	p += al;
	/* version 2: one transition, before any time, to the one type */
	p = tzif_head(p, 1, (UINT)al);
	p = tzif_be(p, (UD)( -( 1LL << 59 ) ), 8);
	*p++ = 0;
	p = tzif_be(p, (UD)(D)( sys_tz * SEC_PER_MIN ), 4);
	*p++ = 0;
	*p++ = 0;
	knl_memcpy(p, abbr, al);
	p += al;
	*p++ = '\n';
	knl_memcpy(p, tz, tzl);
	p += tzl;
	*p++ = '\n';
	return (INT)( p - buf );
}

/* ---------------------------------------------------------------- format */

LOCAL INT put_str( char *buf, SZ bufsz, INT n, CONST char *s )
{
	while ( *s != '\0' ) {
		if ( n >= (INT)bufsz - 1 ) return -1;
		buf[n++] = *s++;
	}
	return n;
}

LOCAL INT put_num( char *buf, SZ bufsz, INT n, D v, INT width, char pad )
{
	char	tmp[24];
	INT	i = 0, neg = 0;

	if ( v < 0 ) { neg = 1; v = -v; }
	do {
		tmp[i++] = (char)('0' + (v % 10));
		v /= 10;
	} while ( v > 0 && i < (INT)sizeof(tmp) );
	if ( neg && i < (INT)sizeof(tmp) ) tmp[i++] = '-';

	while ( i < width ) {
		if ( n >= (INT)bufsz - 1 ) return -1;
		buf[n++] = pad;
		width--;
	}
	while ( i > 0 ) {
		if ( n >= (INT)bufsz - 1 ) return -1;
		buf[n++] = tmp[--i];
	}
	return n;
}

EXPORT INT dt_strftime( char *buf, SZ bufsz, CONST char *fmt, CONST TS_TM *tm )
{
	INT	n = 0;
	INT	h12;

	if ( buf == NULL || fmt == NULL || tm == NULL || bufsz < 1 ) {
		return E_PAR;
	}
	while ( *fmt != '\0' ) {
		if ( *fmt != '%' ) {
			if ( n >= (INT)bufsz - 1 ) return E_PAR;
			buf[n++] = *fmt++;
			continue;
		}
		fmt++;
		switch ( *fmt ) {
		  case 'Y': n = put_num(buf, bufsz, n, tm->tm_year + 1900, 4, '0'); break;
		  case 'y': n = put_num(buf, bufsz, n, (tm->tm_year + 1900) % 100, 2, '0'); break;
		  case 'm': n = put_num(buf, bufsz, n, tm->tm_mon + 1, 2, '0'); break;
		  case 'd': n = put_num(buf, bufsz, n, tm->tm_mday, 2, '0'); break;
		  case 'e': n = put_num(buf, bufsz, n, tm->tm_mday, 2, ' '); break;
		  case 'H': n = put_num(buf, bufsz, n, tm->tm_hour, 2, '0'); break;
		  case 'M': n = put_num(buf, bufsz, n, tm->tm_min, 2, '0'); break;
		  case 'S': n = put_num(buf, bufsz, n, tm->tm_sec, 2, '0'); break;
		  case 'j': n = put_num(buf, bufsz, n, tm->tm_yday + 1, 3, '0'); break;
		  case 'I':
			h12 = tm->tm_hour % 12;
			if ( h12 == 0 ) h12 = 12;
			n = put_num(buf, bufsz, n, h12, 2, '0');
			break;
		  case 'p': n = put_str(buf, bufsz, n, ( tm->tm_hour < 12 ) ? "AM" : "PM"); break;
		  case 'a': n = put_str(buf, bufsz, n, wday_short[tm->tm_wday % 7]); break;
		  case 'A': n = put_str(buf, bufsz, n, wday_long[tm->tm_wday % 7]); break;
		  case 'b': n = put_str(buf, bufsz, n, mon_short[tm->tm_mon % 12]); break;
		  case 'B': n = put_str(buf, bufsz, n, mon_long[tm->tm_mon % 12]); break;
		  case 'Z': n = put_str(buf, bufsz, n, ( sys_tz == 0 ) ? "UTC" : "LOC"); break;
		  case 'F':
			n = put_num(buf, bufsz, n, tm->tm_year + 1900, 4, '0');
			if ( n >= 0 ) n = put_str(buf, bufsz, n, "-");
			if ( n >= 0 ) n = put_num(buf, bufsz, n, tm->tm_mon + 1, 2, '0');
			if ( n >= 0 ) n = put_str(buf, bufsz, n, "-");
			if ( n >= 0 ) n = put_num(buf, bufsz, n, tm->tm_mday, 2, '0');
			break;
		  case 'T':
		  case 'X':
			n = put_num(buf, bufsz, n, tm->tm_hour, 2, '0');
			if ( n >= 0 ) n = put_str(buf, bufsz, n, ":");
			if ( n >= 0 ) n = put_num(buf, bufsz, n, tm->tm_min, 2, '0');
			if ( n >= 0 ) n = put_str(buf, bufsz, n, ":");
			if ( n >= 0 ) n = put_num(buf, bufsz, n, tm->tm_sec, 2, '0');
			break;
		  case 'D':
		  case 'x':
			n = put_num(buf, bufsz, n, tm->tm_mon + 1, 2, '0');
			if ( n >= 0 ) n = put_str(buf, bufsz, n, "/");
			if ( n >= 0 ) n = put_num(buf, bufsz, n, tm->tm_mday, 2, '0');
			if ( n >= 0 ) n = put_str(buf, bufsz, n, "/");
			if ( n >= 0 ) n = put_num(buf, bufsz, n, (tm->tm_year + 1900) % 100, 2, '0');
			break;
		  case 'n': n = put_str(buf, bufsz, n, "\n"); break;
		  case 't': n = put_str(buf, bufsz, n, "\t"); break;
		  case '%': n = put_str(buf, bufsz, n, "%"); break;
		  case '\0': return E_PAR;
		  default:
			/* an unknown conversion is copied through */
			if ( n >= (INT)bufsz - 2 ) return E_PAR;
			buf[n++] = '%';
			buf[n++] = *fmt;
			break;
		}
		if ( n < 0 ) {
			return E_PAR;		/* the buffer is too small */
		}
		fmt++;
	}
	buf[n] = '\0';

	return n;
}

/* Kept for the leap year rule, which the file systems need */
EXPORT BOOL knl_is_leap_year( D y )
{
	return is_leap(y);
}
