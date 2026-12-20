/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */
/*
 *	sysnote.h
 *	System notices: failures that the kernel and the drivers find and
 *	that the person has to know about, shown by the desktop as a notice
 *	(DT_RQ_NOTIFY, docs/design/11-desktop.md 11.28)
 *
 *	The console is for the developer (ts/dlog.h). What the person must
 *	know -- a disk that stopped writing, a volume opened read-only, a
 *	Wi-Fi password that was refused, a setting that was not saved -- is
 *	given to knl_sys_note, and every desktop that it concerns shows it.
 *
 *	knl_sys_note copies the text and returns at once: it does not wait
 *	for a desktop, takes no lock that a driver may hold, and may be
 *	called from a task (not from an interrupt handler). The notices wait
 *	in the kernel until a desktop takes them; when there is no room the
 *	oldest one is dropped. A notice with the same key as one still
 *	waiting or still shown takes its place, so that a failure that
 *	repeats is shown once.
 */

#ifndef __TS_SYSNOTE_H__
#define __TS_SYSNOTE_H__

#include <ts/uuid.h>

/* How bad it is */
#define SN_INFO		0		/* it happened; nothing to do */
#define SN_WARN		1		/* something does not work as it should */
#define SN_ERROR	2		/* data may be lost, or a device is not usable */

/*
 * level:  SN_INFO, SN_WARN or SN_ERROR
 * key:    a short fixed name of the failure, such as "fs.readonly" or
 *         "wifi.psk"; notices with the same key and the same obj replace
 *         one another
 * person: the person it concerns, as the user of the credentials
 *         (T_OBCRD.user, the same as a session's), or NULL for every
 *         person logged in (devices, the machine)
 * obj:    the object it is about (a volume, a device), or NULL; the
 *         notice's 〈開く〉 opens it
 * title:  the notice's title, in Japanese, one line
 * text:   what happened and what the person can do, in Japanese, up to
 *         three lines (separated by '\n'); NULL for none
 */
IMPORT void knl_sys_note( INT level, CONST char *key, CONST TS_UUID *person,
			  CONST TS_UUID *obj, CONST char *title, CONST char *text );

#endif /* __TS_SYSNOTE_H__ */
