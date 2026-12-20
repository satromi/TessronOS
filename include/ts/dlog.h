/*
 * dlog.h -- console output for investigation, compiled in only on request
 *
 * Messages that only a developer reads (progress of a driver, a protocol's
 * exchanges, retries, the reason of a failure that the code recovers from)
 * are written with DLOG(area, fmt, ...). The normal build leaves them out:
 * the console stays quiet. They are compiled in with "make DLOG=net,bt" (one
 * or more areas, comma separated) or "make DLOG=all"; the test builds
 * (KTEST=1, UITEST=1) use DLOG=all, since the tests wait for some of the
 * lines (docs/design/12-development.md 12.2.2).
 *
 * The arguments are compiled in every build, so that a message does not go
 * stale while it is left out; the call itself is removed by the compiler.
 *
 * What the console still shows in the normal build: a kernel fault, a panic
 * and what is needed to report one. A failure the user has to know about is
 * shown on the screen (a notice or a panel), not on the console.
 *
 * Areas (the names after DLOG=, in lower case):
 *   knl   kernel core, scheduler, memory, interrupts, SMP
 *   sys   system manager, SVC gate, processes, power and thermal
 *   fs    file systems, block devices, SD, NVMe, partitions
 *   ob    objects (jitsu), protection, users, USRES
 *   net   network stack, Ethernet, TCP/IP, TLS, HTTP, DNS, SNTP
 *   wifi  Wi-Fi drivers and net80211
 *   bt    Bluetooth
 *   usb   USB host controllers and class drivers, HID
 *   snd   sound
 *   cam   camera
 *   gpu   GPU
 *   disp  display output, framebuffer, panels, touch
 *   wm    window manager, menus, panels
 *   lx    Linux compatibility layer
 *   app   desktop and applications
 */

#ifndef __TS_DLOG_H__
#define __TS_DLOG_H__

#ifndef DLOG_PRINTF
#define DLOG_PRINTF	tm_printf
#endif

#ifndef DLOG_ON_KNL
#define DLOG_ON_KNL	0
#endif
#ifndef DLOG_ON_SYS
#define DLOG_ON_SYS	0
#endif
#ifndef DLOG_ON_FS
#define DLOG_ON_FS	0
#endif
#ifndef DLOG_ON_OB
#define DLOG_ON_OB	0
#endif
#ifndef DLOG_ON_NET
#define DLOG_ON_NET	0
#endif
#ifndef DLOG_ON_WIFI
#define DLOG_ON_WIFI	0
#endif
#ifndef DLOG_ON_BT
#define DLOG_ON_BT	0
#endif
#ifndef DLOG_ON_USB
#define DLOG_ON_USB	0
#endif
#ifndef DLOG_ON_SND
#define DLOG_ON_SND	0
#endif
#ifndef DLOG_ON_CAM
#define DLOG_ON_CAM	0
#endif
#ifndef DLOG_ON_GPU
#define DLOG_ON_GPU	0
#endif
#ifndef DLOG_ON_DISP
#define DLOG_ON_DISP	0
#endif
#ifndef DLOG_ON_WM
#define DLOG_ON_WM	0
#endif
#ifndef DLOG_ON_LX
#define DLOG_ON_LX	0
#endif
#ifndef DLOG_ON_APP
#define DLOG_ON_APP	0
#endif

#ifdef DLOG_ALL
#define DLOG_ON(area)	1
#else
#define DLOG_ON(area)	DLOG_ON_##area
#endif

/* DLOG(NET, "dhcp: lease %d s\n", t); */
#define DLOG(area, ...) \
	do { if ( DLOG_ON(area) ) (void)DLOG_PRINTF(__VA_ARGS__); } while ( 0 )

#endif /* __TS_DLOG_H__ */
