/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	rtc.h (x64 PC)
 *	The wall clock the CMOS clock holds, as UTC and back
 */

#ifndef _SYSDEPEND_X64_RTC_H_
#define _SYSDEPEND_X64_RTC_H_

/*
 * rtc.c: how the clock is kept is the calendar's to say. Both take and
 * answer seconds from 1970-01-01; given once at the start, before the
 * clock is read. Without them the clock is taken as UTC.
 */
IMPORT void	knl_rtc_wall_def( D (*to_utc)( D wall ), D (*from_utc)( D utc ) );

#endif /* _SYSDEPEND_X64_RTC_H_ */
