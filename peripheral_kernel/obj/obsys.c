/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obsys.c
 *	The system as an object (design 18.7, 16.5.23)
 *
 *	A virtual device of the device manager, as the clock is: the machine
 *	itself (ob_uuid_system). Each record past the description is lines
 *	of "key value" text (include/ts/conf.h), made when it is read:
 *
 *	  1 OB_SYS_INFO     the system: its name and version, the board, the
 *			    processors, the memory, how long it has run
 *	  2 OB_SYS_POWER    written "OFF" or "RESTART": the desktop saves and
 *			    closes its windows and the machine goes off or starts
 *			    again; written "ASK" (the power button): the desktop
 *			    asks the person on the screen what to do -- ロック,
 *			    ログアウト or OS終了, the going off on the screens of
 *			    the login and the lock --, E_NOEXS when its task is
 *			    not running; read, what it can do
 *	  3 OB_SYS_DISPLAY  the screen: the object 画面 named, and its record
 *			    1 -- its size, its pixels, what drives it, the
 *			    sizes it can be set to (obdisp.c)
 *	  4 OB_SYS_USB      a line for each device on the USB buses, made
 *			    from the objects of those devices (obusb.c)
 *	  5 OB_SYS_SCHEME   the colour scheme in use and those there are;
 *			    written a number, that one is used, and kept in
 *			    the writer's look (usres.conf.look)
 *	  6 OB_SYS_WALL     the wallpaper, as the object its picture is;
 *			    written a UUID (and how it is laid), that one,
 *			    kept in the writer's look as the scheme is
 *	  7 OB_SYS_NET      the network: the stack's host name, the card's
 *			    interface's number, the card, its link, the address
 *			    the interface has (and any others an administrator
 *			    added, whether it is up, the gateway of the default
 *			    route the stack has now), its IPv6 addresses with their
 *			    lifetimes, router and name servers, and how many
 *			    sockets other programs hold open
 *	  8 OB_SYS_SOUND    what plays sound, and how: the output playing,
 *			    the one chosen, and every output with its kind,
 *			    flags and name (OUT, OUT_KIND, OUT_FLAGS,
 *			    OUT_NAME, a set for each); written "SELECT id",
 *			    that output is chosen (include/ts/snd.h);
 *			    written "PLAY what" (buzzer, press, release,
 *			    tick, long, test; "tone" after it for an
 *			    object's tone), that sound is played on it and
 *			    the write answers whether it sounds (beep.c);
 *			    KEEP says whether the stream is kept going in
 *			    silence, and "KEEP 1" or "KEEP 0" written sets it
 *	  9 OB_SYS_HW       ハードウェアの状態: the temperature of the chip and
 *			    the rates of the ARM and V3D clocks, which the
 *			    Raspberry Pi's firmware tells, unknown on QEMU;
 *			    on a PC the temperature, the clock the processors
 *			    run at (CLOCK_MHZ, their mean, and CLOCK_MOST_MHZ)
 *			    from their counters and the base and turbo clocks
 *			    (BASE_MHZ, TURBO_MHZ) they name;
 *			    the limit of the processors' clock (CPU_MHZ) and
 *			    the range the firmware allows, the fan's slowing,
 *			    what the firmware says of the supply, and the
 *			    watchdog's seconds
 *
 *	 10 OB_SYS_LOG      where the console's log ends (tm_log_read reads it)
 *	 11 OB_SYS_NOTE     システムの知らせ: the notices of failures the kernel
 *			    and the drivers gave (knl_sys_note, obnote.c), those
 *			    for the reader's user and, once it is logged in, those
 *			    for every person; the system's tasks read them all
 *
 *	Reading is everyone's; writing is the administrators' and the
 *	ordinary users' (the object's protection, rw-rw-r-- with the
 *	administrators' group, and the ordinary users' group let write).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/disp.h>
#include <ts/usb.h>
#include <ts/net.h>
#include <ts/so.h>
#include <ts/soinfo.h>
#include <ts/snd.h>
#include <ts/wm.h>
#include <ts/conf.h>
#include <ts/board.h>
#include <ts/cpuclk.h>
#include <ts/lockup.h>
#include "tkernel/pfalloc.h"
#include "obj.h"
#include "sysdepend/cpu/cpu_ext.h"
#include "../../device/snd/snd_ext.h"
#include "../../lib/libtm/tm_log.h"

IMPORT INT	knl_netadp_label( UB *t, INT max ) __attribute__((weak));	/* dev/netadp.c; weak: not in every build */

/* The look and the sounds, which the window layer keeps: NULL until given */
LOCAL CONST T_SYSLOOK	*sys_look = NULL;

EXPORT void knl_obsys_look_regist( CONST T_SYSLOOK *t )
{
	__atomic_store_n(&sys_look, t, __ATOMIC_RELEASE);
}

EXPORT CONST T_SYSLOOK *knl_obsys_look( void )
{
	return __atomic_load_n(&sys_look, __ATOMIC_ACQUIRE);
}

LOCAL FP	sys_power = NULL;	/* what the desktop gives to be called: (INT how) */
LOCAL TS_UUID	sys_wall;		/* the wallpaper's object, as last laid */
LOCAL BOOL	sys_walled = FALSE;
LOCAL INT	sys_wall_mode = WM_WALL_FIT;

LOCAL INT put_ip( UB *t, INT n, INT max, CONST char *key, UW a )
{
	char	s[16];

	cf_ipstr(a, s);
	return knl_oj_put_line(t, n, max, key, s);
}

LOCAL INT hex( UB *t, INT n, INT max, UW v, INT digits )
{
	char	s[12];
	INT	i;

	for ( i = 0; i < digits; i++ ) {
		UW	d = ( v >> ( ( digits - 1 - i ) * 4 ) ) & 0xF;

		s[i] = (char)( d < 10 ? '0' + d : 'a' + d - 10 );
	}
	s[i] = 0;
	return knl_oj_put(t, n, max, s);
}

/*
 * The system's version, R and a number, a point and three digits: the
 * makefile gives it (make TS_VERSION=), and no other place knows it
 */
#ifndef TS_VERSION
#error "TS_VERSION is not defined: build_make/makefile gives it to this file"
#endif

/* ---------------------------------------------------------------- the records */

/* A set of the first k processors as the machine's settings write it: "1,3-4" */
EXPORT INT knl_prcset_text( UB *t, INT n, INT max, CONST T_PRCSET *s, INT k )
{
	INT	i, j;
	BOOL	first = TRUE;

	for ( i = prcset_next(s, 0, k); i >= 0; i = prcset_next(s, j + 1, k) ) {
		for ( j = i; j + 1 < k && prcset_has(s, j + 1); j++ ) ;
		if ( !first ) n = knl_oj_put(t, n, max, ",");
		n = knl_oj_put_num(t, n, max, i + 1);
		if ( j > i ) {
			n = knl_oj_put(t, n, max, "-");
			n = knl_oj_put_num(t, n, max, j + 1);
		}
		first = FALSE;
	}
	return n;
}

/*
 * The devices' interrupts (design 4.5), a line for each device whose
 * driver named them: IRQ, the device's name, its object's UUID, the
 * processor its object asks for (0 none), and each interrupt with the
 * processor it goes to now ("80:1,81:2")
 */
LOCAL INT irq_lines( UB *t, INT n, INT max )
{
	UB	(*nm)[L_DEVNM + 1] = NULL;
	UINT	*intno = NULL;
	ID	*prc = NULL, want;
	TS_UUID	u;
	INT	k, d, i, c, room = 0, cap;

	/*
	 * as many devices as there are: a list that did not hold them all
	 * (the count it answers is larger than its room) is asked for again
	 * in more room
	 */
	for ( cap = 16; ; cap = k * 2 ) {
		nm = Kmalloc(sizeof(*nm) * (SZ)cap);
		if ( nm == NULL ) {
			return E_NOMEM;
		}
		k = knl_int_dev_names(nm, cap);
		if ( k <= cap ) break;
		Kfree(nm);
	}
	for ( d = 0; d < k && n >= 0; d++ ) {
		c = knl_int_dev_info(nm[d], &want, NULL, NULL, 0);
		if ( c > room ) {
			if ( intno != NULL ) Kfree(intno);
			if ( prc != NULL ) Kfree(prc);
			intno = Kmalloc(sizeof(UINT) * (SZ)c);
			prc = Kmalloc(sizeof(ID) * (SZ)c);
			room = c;
			if ( intno == NULL || prc == NULL ) {
				n = E_NOMEM;
				break;
			}
		}
		c = knl_int_dev_info(nm[d], &want, intno, prc, room);
		if ( c > room ) c = room;		/* one came between the two asks */
		n = knl_oj_put(t, n, max, "IRQ\t");
		n = knl_oj_put(t, n, max, (CONST char *)nm[d]);
		n = knl_oj_put(t, n, max, " ");
		if ( knl_obdev_uuid(nm[d], &u) >= E_OK ) {
			char	us[TS_UUID_STRLEN + 1];

			(void)ts_uuid_to_str(&u, us, sizeof(us));
			n = knl_oj_put(t, n, max, us);
		} else {
			n = knl_oj_put(t, n, max, "-");
		}
		n = knl_oj_put(t, n, max, " ");
		n = knl_oj_put_num(t, n, max, want);
		n = knl_oj_put(t, n, max, " ");
		for ( i = 0; i < c; i++ ) {
			if ( i > 0 ) n = knl_oj_put(t, n, max, ",");
			n = knl_oj_put_num(t, n, max, intno[i]);
			n = knl_oj_put(t, n, max, ":");
			n = knl_oj_put_num(t, n, max, prc[i]);
		}
		n = knl_oj_put(t, n, max, "\n");
	}
	if ( nm != NULL ) Kfree(nm);
	if ( intno != NULL ) Kfree(intno);
	if ( prc != NULL ) Kfree(prc);
	return n;
}

/* The processors' roles as the system took them (design 4.5) */
LOCAL INT prc_roles( UB *t, INT n, INT max )
{
	T_PRCSET	c, r;

	knl_cpu_roles_get(&c, &r);
	n = knl_oj_put(t, n, max, "CPU_CHORE\t");
	n = knl_prcset_text(t, n, max, &c, knl_num_prc);
	n = knl_oj_put(t, n, max, "\nCPU_RT\t");
	n = knl_prcset_text(t, n, max, &r, knl_num_prc);
	n = knl_oj_put(t, n, max, "\n");
	return irq_lines(t, n, max);
}

LOCAL INT info_text( UB *t, INT max )
{
	UD	ns = 0;
	INT	n = 0;

	n = knl_oj_put_line(t, n, max, "NAME", "TessronOS");
	n = knl_oj_put_line(t, n, max, "VERSION", TS_VERSION);
	n = knl_oj_put(t, n, max, "KERNEL\tmicroT-Kernel ");
	n = knl_oj_put_num(t, n, max, VER_MAJOR);
	n = knl_oj_put(t, n, max, ".");
	n = knl_oj_put_num(t, n, max, VER_MINOR);
	n = knl_oj_put(t, n, max, "\n");
	n = knl_oj_put_line(t, n, max, "BUILD", __DATE__ " " __TIME__);
	/* the board as the device tree and the firmware's revision name it (board.c) */
	n = knl_oj_put_line(t, n, max, "BOARD", ( knl_board.name != NULL ) ? knl_board.name : "unknown");
	if ( knl_board.rev != 0 ) {
		n = knl_oj_put(t, n, max, "BOARD_REV\t");
		n = hex(t, n, max, knl_board.rev, 6);
		n = knl_oj_put(t, n, max, "\n");
	}
#ifdef X64
	{
		char	brand[64];
		INT	pkgs = 0, cores = knl_cpu_cores(&pkgs);

		knl_cpu_brand(brand, sizeof(brand));
		n = knl_oj_put_line(t, n, max, "CPU", ( brand[0] != '\0' ) ? brand : "x86-64");
		n = knl_oj_put_line_num(t, n, max, "CPUS", knl_num_prc);
		n = knl_oj_put_line_num(t, n, max, "CPU_CORES", cores);		/* the threads of a core count once */
		n = knl_oj_put_line_num(t, n, max, "CPU_PACKAGES", pkgs);
	}
#elif defined(_RPI4_)
	n = knl_oj_put_line(t, n, max, "CPU", "Arm Cortex-A72 (AArch64)");	/* BCM2711 */
	n = knl_oj_put_line_num(t, n, max, "CPUS", knl_num_prc);
#else
	n = knl_oj_put_line(t, n, max, "CPU", "Arm Cortex-A76 (AArch64)");
	n = knl_oj_put_line_num(t, n, max, "CPUS", knl_num_prc);
#endif
	n = prc_roles(t, n, max);
	n = knl_oj_put_line_num(t, n, max, "MEMORY_MB", (D)( knl_pf_total_count(-1) >> 8 ));
	n = knl_oj_put_line_num(t, n, max, "FREE_MB", (D)( knl_pf_free_count(-1) >> 8 ));
	(void)ts_get_mono(&ns);
	n = knl_oj_put_line_num(t, n, max, "UPTIME_S", (D)( ns / 1000000000ULL ));
	return n;
}

/* The state of the hardware, as the firmware tells it (the property tags) */
#ifdef RPI_VCFW
#include "sysdepend/rpi/rpi_fw.h"
#ifdef RPI5
#include "sysdepend/rpi5/fan.h"
#endif
#define TAG_GET_TEMPERATURE	0x00030006U
#define TAG_GET_CLOCK_RATE	0x00030002U
#define CLOCK_ARM		3
#define CLOCK_V3D		5
#endif

/*
 * What the firmware says of the supply: low now, low at some time since
 * the start, or never
 */
LOCAL CONST char *undervolt( UW thr )
{
	return ( thr == 0xFFFFFFFFU ) ? "unknown" : ( thr & CPU_THR_UNDERVOLT ) ? "now"
		: ( thr & CPU_THR_UNDERVOLT_SEEN ) ? "before" : "no";
}

LOCAL INT hw_text( UB *t, INT max )
{
	INT		n = 0, wd;
	BOOL		hw = FALSE;
	T_CPUCLK	clk;
#ifdef RPI_VCFW
	UW	v = 0;
#endif

	knl_cpu_clock(&clk);
#ifdef RPI_VCFW
	if ( knl_fw_value(TAG_GET_TEMPERATURE, 0, &v) >= E_OK ) {
		n = knl_oj_put(t, n, max, "TEMPERATURE\t");
		n = knl_oj_put_num(t, n, max, v / 1000);
		n = knl_oj_put(t, n, max, ".");
		n = knl_oj_put_num(t, n, max, ( v % 1000 ) / 100);
		n = knl_oj_put(t, n, max, "\n");
		n = knl_oj_put_line_num(t, n, max, "TEMPERATURE_MC", v);
	} else {
		n = knl_oj_put_line(t, n, max, "TEMPERATURE", "unknown");
	}
	if ( clk.hz != 0 ) {
		n = knl_oj_put_line_num(t, n, max, "ARM_HZ", clk.hz);
	} else {
		n = knl_oj_put_line(t, n, max, "ARM_HZ", "unknown");
	}
	if ( knl_fw_value(TAG_GET_CLOCK_RATE, CLOCK_V3D, &v) >= E_OK ) {
		n = knl_oj_put_line_num(t, n, max, "V3D_HZ", v);
	} else {
		n = knl_oj_put_line(t, n, max, "V3D_HZ", "unknown");
	}
#ifdef RPI5
	{
		INT	level = 0, speed = 0;
		BOOL	pwm = FALSE;

		if ( knl_fan_state(&level, &speed, &pwm) >= E_OK ) {
			n = knl_oj_put_line_num(t, n, max, "FAN_LEVEL", level);
			n = knl_oj_put_line(t, n, max, "FAN_DRIVE", pwm ? "pwm" : "onoff");
			if ( speed >= 0 ) {
				n = knl_oj_put_line_num(t, n, max, "FAN_SPEED", speed);
			}
		}
	}
#endif
#elif defined(CPU_CORE_X86_64)
	/*
	 * A PC: the processors' own counters and sensor, read by the kernel
	 * (cpuclk.c), in MHz, beyond what ARM_HZ's 32 bits of Hz hold; none
	 * on a virtual machine
	 */
	{
		UW	mean = 0, most = 0, base = 0, top = 0;
		INT	deg = 0;

		if ( knl_cpu_x64_temp(&deg) >= E_OK ) {
			n = knl_oj_put_line_num(t, n, max, "TEMPERATURE", deg);
			n = knl_oj_put_line_num(t, n, max, "TEMPERATURE_MC", (D)deg * 1000);
		} else {
			n = knl_oj_put_line(t, n, max, "TEMPERATURE", "unknown");
		}
		n = knl_oj_put_line(t, n, max, "ARM_HZ", "unknown");
		if ( knl_cpu_x64_clock(&mean, &most) >= E_OK ) {
			n = knl_oj_put_line_num(t, n, max, "CLOCK_MHZ", mean);
			n = knl_oj_put_line_num(t, n, max, "CLOCK_MOST_MHZ", most);
		}
		if ( knl_cpu_x64_rated(&base, &top) >= E_OK ) {
			n = knl_oj_put_line_num(t, n, max, "BASE_MHZ", base);
			n = knl_oj_put_line_num(t, n, max, "TURBO_MHZ", top);
		}
	}
#else
	/* QEMU has no sensor and no firmware to ask */
	n = knl_oj_put_line(t, n, max, "TEMPERATURE", "unknown");
	n = knl_oj_put_line(t, n, max, "ARM_HZ", "unknown");
	n = knl_oj_put_line(t, n, max, "V3D_HZ", "unknown");
#endif
	/* the processors' clock as the settings limit it (cpuclk.c), and the supply */
	n = knl_oj_put_line_num(t, n, max, "ARM_LIMIT_MHZ", clk.limit_mhz);
	if ( clk.max_hz != 0 ) {
		n = knl_oj_put_line_num(t, n, max, "ARM_MIN_HZ", clk.min_hz);
		n = knl_oj_put_line_num(t, n, max, "ARM_MAX_HZ", clk.max_hz);
	}
	n = knl_oj_put_line_num(t, n, max, "ARM_HEAT_HZ", clk.heat_hz);
	if ( clk.throttled != 0xFFFFFFFFU ) {
		n = knl_oj_put(t, n, max, "THROTTLED\t0x");
		n = hex(t, n, max, clk.throttled, 8);
		n = knl_oj_put(t, n, max, "\n");
	}
	n = knl_oj_put_line(t, n, max, "UNDERVOLT", undervolt(clk.throttled));
	/* the watchdog: seconds from a stopped machine found to its reset, 0 off (lockup.c) */
	wd = knl_wdog_get(&hw);
	n = knl_oj_put_line_num(t, n, max, "WATCHDOG_S", wd);
	n = knl_oj_put_line(t, n, max, "WATCHDOG_HW", hw ? "yes" : "no");
	return n;
}

EXPORT INT knl_obhw_text( UB *t, INT max )
{
	return hw_text(t, max);
}

LOCAL INT scheme_text( UB *t, INT max )
{
	CONST T_SYSLOOK	*lk = knl_obsys_look();
	INT	n = 0, i;

	if ( lk == NULL ) return 0;
	n = knl_oj_put_line_num(t, n, max, "SCHEME", lk->scheme());
	for ( i = 0; i < WM_SCHEME_MAX; i++ ) {
		CONST char *nm = lk->scheme_name((UINT)i);

		if ( nm != NULL ) n = knl_oj_put_line(t, n, max, "NAME", nm);
	}
	return n;
}

LOCAL INT wall_text( UB *t, INT max )
{
	char	us[TS_UUID_STRLEN + 1];
	INT	n = 0;

	if ( sys_walled && ts_uuid_to_str(&sys_wall, us, sizeof(us)) >= E_OK ) {
		n = knl_oj_put_line(t, n, max, "WALLPAPER", us);
	}
	return knl_oj_put_line_num(t, n, max, "MODE", sys_wall_mode);
}

/* A lifetime in seconds, or "infinite" */
LOCAL INT life_word( char *s, INT at, UINT life )
{
	CONST char *inf = "infinite";

	s[at++] = ' ';
	if ( life == 0xffffffffU ) {
		while ( *inf != 0 ) s[at++] = *inf++;
		s[at] = 0;
		return at;
	}
	return at + cf_itoa((INT)life, s + at);
}

/* The stack's tables, there with the NetBSD stack only (so_info.c) */
IMPORT INT	knl_so_links( T_SOLINK **p_list ) __attribute__((weak));
IMPORT INT	knl_so_ifaddrs( T_SOIFADDR **p_list ) __attribute__((weak));
IMPORT INT	knl_so_routes( INT family, T_SOROUTE **p_list ) __attribute__((weak));

LOCAL UW ip4_of( CONST UB *b )
{
	return (UW)b[0] | ( (UW)b[1] << 8 ) | ( (UW)b[2] << 16 ) | ( (UW)b[3] << 24 );
}

/*
 * The gateway of interface index's default IPv4 route as the stack's
 * routing table has it now, 0 none: an administrator may have taken it
 * away or put another (ip route, design 5.10.15) since DHCP or the
 * settings gave theirs. *p_known FALSE: no table to ask
 */
LOCAL UW net_gw_now( INT index, BOOL *p_known )
{
	T_SOROUTE	*r = NULL;
	INT		k, i;
	UW		g = 0;

	*p_known = FALSE;
	if ( knl_so_routes == NULL || ( k = knl_so_routes(AF_INET, &r) ) < 0 ) return 0;
	*p_known = TRUE;
	for ( i = 0; i < k; i++ ) {
		if ( r[i].plen == 0 && r[i].index == index && ( r[i].flags & SO_RT_GATEWAY ) != 0
		  && ( r[i].flags & ( SO_RT_BLACKHOLE | SO_RT_REJECT ) ) == 0 ) {
			g = ip4_of(r[i].gw);
			break;
		}
	}
	if ( r != NULL ) Kfree(r);
	return g;
}

/*
 * What an administrator changed of the card's interface beside the
 * settings (ip, ifconfig, design 5.10.15): IFUP down when the interface
 * is taken down, and ADDRESS_MORE, address/prefix length, for each IPv4
 * address of it other than ADDRESS, the first
 */
LOCAL INT net4_more( UB *t, INT n, INT max, INT index, UW first )
{
	T_SOLINK	*l = NULL;
	T_SOIFADDR	*a = NULL;
	INT		k, i;
	char		s[24];

	if ( knl_so_links != NULL && ( k = knl_so_links(&l) ) >= 0 ) {
		for ( i = 0; i < k; i++ ) {
			if ( l[i].index == index ) n = knl_oj_put_line(t, n, max, "IFUP", ( l[i].flags & SO_LIF_UP ) ? "up" : "down");
		}
		if ( l != NULL ) Kfree(l);
	}
	if ( knl_so_ifaddrs != NULL && ( k = knl_so_ifaddrs(&a) ) >= 0 ) {
		for ( i = 0; i < k; i++ ) {
			if ( a[i].index != index || a[i].family != AF_INET || ip4_of(a[i].addr) == first ) continue;
			cf_ipstr(ip4_of(a[i].addr), s);
			n = knl_oj_put(t, n, max, "ADDRESS_MORE\t");
			n = knl_oj_put(t, n, max, s);
			n = knl_oj_put(t, n, max, "/");
			n = knl_oj_put_num(t, n, max, (D)a[i].plen);
			n = knl_oj_put(t, n, max, "\n");
		}
		if ( a != NULL ) Kfree(a);
	}
	return n;
}

/*
 * IPv6: how the settings have it, then a line for each address of the
 * card's interface -- the address and its prefix length, what kind it
 * is, the seconds left of its valid and preferred lifetimes, and what
 * is wrong with it if anything -- the router of the default route and
 * the name servers asked.
 */
LOCAL INT net6_text( UB *t, INT n, INT max )
{
	T_SOIF6	*l = NULL;
	UB	gw[16];
	char	s[CF_IP6_STRLEN + 64];
	UINT	mode = so_getip6();
	INT	k, i, at, cap;

	switch ( mode & SO_IP6_MODE ) {
	case SO_IP6_OFF:	n = knl_oj_put_line(t, n, max, "IPV6", "off");	break;
	case SO_IP6_LINK:	n = knl_oj_put_line(t, n, max, "IPV6", "none");	break;
	case SO_IP6_FIXED:	n = knl_oj_put_line(t, n, max, "IPV6", "fixed");	break;
	default:		n = knl_oj_put_line(t, n, max, "IPV6", ( mode & SO_IP6_TEMP ) ? "auto temp" : "auto"); break;
	}
	/* every address the interface has: a list that came back full is asked for again in twice the room */
	for ( cap = 8; ; cap *= 2 ) {
		l = (T_SOIF6 *)Kmalloc(sizeof(T_SOIF6) * (SZ)cap);
		if ( l == NULL ) {
			k = E_NOMEM;
			break;
		}
		k = so_getifaddr6(l, cap, gw);
		if ( k < cap ) break;		/* the addresses are finite: the room comes to be larger than their number */
		Kfree(l);
	}
	for ( i = 0; i < k; i++ ) {
		CONST UB	*a = l[i].addr;

		cf_ip6str(a, s);
		at = (INT)knl_strlen(s);
		s[at++] = '/';
		at += cf_itoa(l[i].plen, s + at);
		knl_strcpy(s + at, ( a[0] == 0xfe && ( a[1] & 0xc0 ) == 0x80 ) ? " link"
				 : ( l[i].flags & SO_IF6_TEMPORARY ) ? " temp"
				 : ( l[i].flags & SO_IF6_AUTOCONF ) ? " auto" : " fixed");
		at = (INT)knl_strlen(s);
		at = life_word(s, at, l[i].vltime);
		at = life_word(s, at, l[i].pltime);
		if ( l[i].flags & SO_IF6_TENTATIVE ) at += (INT)knl_strlen(knl_strcpy(s + at, " tentative"));
		if ( l[i].flags & SO_IF6_DUPLICATED ) at += (INT)knl_strlen(knl_strcpy(s + at, " duplicated"));
		if ( l[i].flags & SO_IF6_DEPRECATED ) at += (INT)knl_strlen(knl_strcpy(s + at, " deprecated"));
		n = knl_oj_put_line(t, n, max, "ADDRESS6", s);
	}
	if ( k >= 0 && !cf_ip6zero(gw) ) {
		cf_ip6str(gw, s);
		n = knl_oj_put_line(t, n, max, "GATEWAY6", s);
	}
	/* every name server there is: the list ends where so_getdns6 answers E_NOEXS */
	for ( i = 0; so_getdns6(i, gw) == E_OK; i++ ) {
		cf_ip6str(gw, s);
		n = knl_oj_put_line(t, n, max, "DNS6", s);
	}
	if ( l != NULL ) Kfree(l);
	return n;
}

LOCAL INT net_text( UB *t, INT max )
{
	T_NETSTAT	st;
	UB		mac[6];
	UINT		a = 0, m = 0, g = 0, d = 0;
	INT		n = 0, i;

	{
		UB	nm[48];
		INT	k = ( knl_netadp_label != NULL ) ? knl_netadp_label(nm, sizeof(nm) - 1) : 0;

		/* the card the stack uses, when the machine has several to choose from */
		if ( k > 0 ) {
			nm[k] = '\0';
			n = knl_oj_put_line(t, n, max, "ADAPTER", (CONST char *)nm);
		} else {
#if defined(RPI5)
			n = knl_oj_put_line(t, n, max, "ADAPTER", "RP1 Gigabit Ethernet (GEM)");
#elif defined(RPI4)
			n = knl_oj_put_line(t, n, max, "ADAPTER", "BCM2711 Gigabit Ethernet (GENET)");
#else
			n = knl_oj_put_line(t, n, max, "ADAPTER", "virtio-net");
#endif
		}
	}
	{
		char	h[32];

		/* the stack's host name, and the number of the card's interface (a link-local address's scope) */
		if ( so_gethostname(h, sizeof(h)) >= E_OK ) n = knl_oj_put_line(t, n, max, "HOSTNAME", h);
		n = knl_oj_put_line_num(t, n, max, "IFINDEX", (D)so_ifnametoindex("neta0"));
	}
	if ( net_get_mac(mac) >= E_OK ) {
		n = knl_oj_put(t, n, max, "MAC\t");
		for ( i = 0; i < 6; i++ ) {
			n = hex(t, n, max, mac[i], 2);
			if ( i < 5 ) n = knl_oj_put(t, n, max, ":");
		}
		n = knl_oj_put(t, n, max, "\n");
	}
	if ( net_stat(&st) >= E_OK ) {
		n = knl_oj_put_line(t, n, max, "LINK", st.up ? "up" : "down");
		n = knl_oj_put_line_num(t, n, max, "SENT", (D)st.sent);
		n = knl_oj_put_line_num(t, n, max, "RECEIVED", (D)st.recv);
	}
	if ( so_getifaddr((UW *)&a, (UW *)&m, (UW *)&g) >= E_OK ) {
		INT	ix = so_ifnametoindex("neta0");
		BOOL	known;
		UW	now = net_gw_now(ix, &known);

		/* what the stack has now, not what DHCP or the settings gave, as an administrator may change it */
		if ( known ) g = now;
		n = put_ip(t, n, max, "ADDRESS", a);
		n = put_ip(t, n, max, "MASK", m);
		n = put_ip(t, n, max, "GATEWAY", g);
		n = net4_more(t, n, max, ix, a);
		if ( so_getdns((UW *)&d) >= E_OK ) n = put_ip(t, n, max, "DNS", d);
		n = knl_oj_put_line(t, n, max, "DHCP", so_dhcp_on() ? "on" : "off");
	}
	n = net6_text(t, n, max);
	/* the sockets of programs other than the one reading this */
	n = knl_oj_put_line_num(t, n, max, "BUSY", so_busy(ts_get_pid()));
	{
		D	ms = 0;

		if ( so_sntp_state(&ms) >= E_OK ) n = knl_oj_put_line_num(t, n, max, "NTP_SET_S", ms / 1000);
	}
	return n;
}

LOCAL INT sound_text( UB *t, INT max )
{
	INT	n = 0;
	ID	dd = tk_opn_dev((UB *)SND_DEVNM, TD_READ);
	SDStat	st;
	SZ	asz = 0;

	if ( dd < E_OK ) {
		return knl_oj_put_line(t, n, max, "DEVICE", "none");
	}
	n = knl_oj_put_line(t, n, max, "DEVICE", SND_DEVNM);
	if ( tk_srea_dev(dd, DN_SDSTAT, &st, sizeof(st), &asz) >= E_OK ) {
		n = knl_oj_put_line_num(t, n, max, "RATE", st.out_rate);
		n = knl_oj_put_line_num(t, n, max, "CHANNELS", st.out_channels);
	}
	tk_cls_dev(dd, 0);
	{
		SDOutSelV	*s = NULL;
		SDOuts		*l = NULL;
		SDOutV		*e;
		SZ		room = 0, need;
		UINT		k;
		LOCAL CONST char *CONST kind[] = { "none", "usb", "i2s", "hdmi", "hda", "bt" };

		knl_snd_arm();			/* a change after this read is told (device/snd/snd.c) */
		/* the choice and every output, ids and names whole: read again with the room they say they need */
		while ( ( need = knl_snd_sel_v(s, room) ) > room ) {
			if ( s != NULL ) Kfree(s);
			room = need;
			s = (SDOutSelV *)Kmalloc(room);
			if ( s == NULL ) break;
		}
		if ( s == NULL || need < 0 ) {
			if ( s != NULL ) Kfree(s);
			return knl_oj_put_line(t, n, max, "ERROR", "no memory for the outputs");
		}
		n = knl_oj_put_line(t, n, max, "OUTPUT", ( SND_OUTSELV_NOW(s)[0] != 0 ) ? (CONST char *)SND_OUTSELV_NOW(s) : "none");
		n = knl_oj_put_line(t, n, max, "SELECT", (CONST char *)s->id);
		Kfree(s);
		n = knl_oj_put_line(t, n, max, "KEEP", knl_snd_keeping() ? "1" : "0");
		n = knl_oj_put_line_num(t, n, max, "HW_NOTE", (D)knl_snd_note());
		/* every output: its id, kind, flags (SND_OF_*) and name, a line of each */
		room = 0;
		while ( ( need = knl_snd_outputs_v(l, room) ) > room ) {
			if ( l != NULL ) Kfree(l);
			room = need;
			l = (SDOuts *)Kmalloc(room);
			if ( l == NULL ) break;
		}
		if ( l == NULL || need < 0 ) {
			if ( l != NULL ) Kfree(l);
			return knl_oj_put_line(t, n, max, "ERROR", "no memory for the outputs");
		}
		for ( k = 0, e = SND_OUTS_FIRST(l); k < l->n; k++, e = SND_OUTV_NEXT(e) ) {
			n = knl_oj_put_line(t, n, max, "OUT", (CONST char *)e->id);
			n = knl_oj_put_line(t, n, max, "OUT_KIND", kind[( e->kind <= SND_BE_BT ) ? e->kind : 0]);
			n = knl_oj_put_line_num(t, n, max, "OUT_FLAGS", (D)e->flags);
			n = knl_oj_put_line(t, n, max, "OUT_NAME", (CONST char *)SND_OUTV_NAME(e));
		}
		Kfree(l);
	}
	return n;
}

/* ---------------------------------------------------------------- for the device manager */

/* The machine's sleep (kernel/sysdepend/x64/pm.c); weak: other machines have none */
IMPORT BOOL	knl_pm_can_sleep( void ) __attribute__((weak));
IMPORT ER	knl_pm_sleep( CONST char *why ) __attribute__((weak));
IMPORT void	knl_pm_policy( INT button_sleep, INT lid_sleep ) __attribute__((weak));
IMPORT INT	knl_pm_policy_get( INT *p_button, INT *p_lid ) __attribute__((weak));

EXPORT INT knl_obsys_text( INT recno, UB *t, INT max )
{
	switch ( recno ) {
	case OB_SYS_INFO:	return info_text(t, max);
	case OB_SYS_POWER:
	{
		INT	n, b = 0, l = 0;

		n = knl_oj_put_line(t, 0, max, "CAN", ( knl_pm_can_sleep != NULL && knl_pm_can_sleep() )
			? ( sys_power != NULL ? "OFF RESTART SLEEP" : "SLEEP" )
			: ( sys_power != NULL ? "OFF RESTART" : "" ));
		if ( knl_pm_policy_get != NULL && knl_pm_can_sleep() ) {
			(void)knl_pm_policy_get(&b, &l);
			n = knl_oj_put_line(t, n, max, "BUTTON_SLEEP", b ? "1" : "0");
			n = knl_oj_put_line(t, n, max, "LID_SLEEP", l ? "1" : "0");
		}
		return n;
	}
	case OB_SYS_DISPLAY:	return knl_obdisp_text(t, max);
	case OB_SYS_USB:	return knl_obusb_text(t, max);
	case OB_SYS_SCHEME:	return scheme_text(t, max);
	case OB_SYS_WALL:	return wall_text(t, max);
	case OB_SYS_NET:	return net_text(t, max);
	case OB_SYS_SOUND:	return sound_text(t, max);
	case OB_SYS_HW:		return hw_text(t, max);
	case OB_SYS_LOG:	return knl_oj_put_line_num(t, 0, max, "END", (D)tm_log_at());
	case OB_SYS_NOTE:	return knl_sysnote_text(t, max);
	default:		return E_NOEXS;
	}
}

/* A word of what was written, as a string */
LOCAL void first_word( CONST UB *buf, SZ size, INT nth, char *out, INT max )
{
	char	s[CF_VAL_MAX];
	INT	i;

	for ( i = 0; i < (INT)size && i < (INT)sizeof(s) - 1 && buf[i] != '\n' && buf[i] != 0; i++ ) {
		s[i] = (char)buf[i];
	}
	s[i] = 0;
	if ( !cf_word(s, nth, out, max) ) out[0] = 0;
}

EXPORT ER knl_obsys_write( INT recno, CONST UB *buf, SZ size )
{
	CONST T_SYSLOOK	*lk = knl_obsys_look();
	char	w[64];
	ER	er;

	first_word(buf, size, 0, w, sizeof(w));
	switch ( recno ) {
	case OB_SYS_POWER:
		/*
		 * the machine asleep, and what the power button and the lid do
		 * (kernel/sysdepend/x64/pm.c): from a session behind while
		 * another person is logged in, an administrator's alone, as the
		 * machine's going off is (knl_ses_power_may)
		 */
		if ( knl_strcmp(w, "SLEEP") == 0 ) {
			er = knl_ses_power_may(ts_get_pid());
			if ( er < E_OK ) return er;
			return ( knl_pm_sleep != NULL ) ? knl_pm_sleep("the system object") : E_NOSPT;
		}
		if ( knl_strcmp(w, "POLICY") == 0 ) {
			char	b[8], l[8];

			er = knl_ses_power_may(ts_get_pid());
			if ( er < E_OK ) return er;
			if ( knl_pm_policy == NULL ) return E_NOSPT;
			first_word(buf, size, 1, b, sizeof(b));
			first_word(buf, size, 2, l, sizeof(l));
			knl_pm_policy(cf_num(b, -1), cf_num(l, -1));
			return E_OK;
		}
		if ( sys_power == NULL ) return E_NOSPT;
		{
			ER	(*power)( INT how ) = (ER (*)(INT))(void (*)(void))sys_power;

			if ( knl_strcmp(w, "OFF") == 0 ) return (*power)(0);
			if ( knl_strcmp(w, "RESTART") == 0 ) return (*power)(1);
			if ( knl_strcmp(w, "ASK") == 0 ) return (*power)(2);
		}
		return E_PAR;
	case OB_SYS_SCHEME:
		/* the writer's own (design 8.7.8): kept in their look, which they must be let write */
		er = knl_look_may();
		if ( er < E_OK ) return er;
		er = ( lk != NULL ) ? lk->set_scheme((UINT)cf_num(w, -1)) : E_NOSPT;
		if ( er >= E_OK ) {
			knl_look_keep_scheme((UINT)cf_num(w, -1));
			knl_obsys_changed(OB_SYS_SCHEME);
		}
		return er;
	case OB_SYS_WALL:
	{
		TS_UUID	u;
		char	m[8];
		INT	mode;

		if ( ts_str_to_uuid(w, &u) < E_OK ) return E_PAR;
		er = knl_look_may();
		if ( er < E_OK ) return er;
		first_word(buf, size, 1, m, sizeof(m));
		mode = cf_num(m, sys_wall_mode);
		er = ( lk != NULL ) ? lk->lay_wall(&u, mode) : E_NOSPT;
		if ( er >= E_OK ) {
			sys_wall = u;
			sys_walled = TRUE;
			sys_wall_mode = mode;
			knl_look_keep_wall(&u, mode);
			knl_obsys_changed(OB_SYS_WALL);
		}
		return er;
	}
	case OB_SYS_SOUND:
	{
		char	a[16];			/* the word after PLAY, KEEP or TESTIN: none is longer; a longer one is no word of them */

		/* "PLAY what [tone]": one of the system's sounds, on the output chosen */
		if ( knl_strcmp(w, "PLAY") == 0 ) {
			LOCAL CONST char *CONST what[] = { "buzzer", "press", "release", "tick", "long", "test" };
			char	t[16];
			UINT	k;

			first_word(buf, size, 1, a, sizeof(a));
			first_word(buf, size, 2, t, sizeof(t));
			for ( k = 0; k < sizeof(what) / sizeof(what[0]) && knl_strcmp(a, what[k]) != 0; k++ ) {
				;
			}
			if ( k >= sizeof(what) / sizeof(what[0]) ) {
				return E_PAR;
			}
			if ( lk == NULL ) return E_NOSPT;
			return lk->beep(k | ( ( knl_strcmp(t, "tone") == 0 ) ? WM_BEEP_TONE : 0 ));
		}
#ifdef USE_UITEST
		/* "TESTIN 1" or "TESTIN 0": for the tests of the screen, an input that makes a tone */
		if ( knl_strcmp(w, "TESTIN") == 0 ) {
			first_word(buf, size, 1, a, sizeof(a));
			knl_snd_test_in(knl_strcmp(a, "1") == 0);
			return E_OK;
		}
#endif
		/* "KEEP 1" or "KEEP 0": the stream kept going, or let stop */
		if ( knl_strcmp(w, "KEEP") == 0 ) {
			first_word(buf, size, 1, a, sizeof(a));
			if ( knl_strcmp(a, "1") != 0 && knl_strcmp(a, "0") != 0 ) {
				return E_PAR;
			}
			er = knl_snd_keep(knl_strcmp(a, "1") == 0);
			if ( er >= E_OK ) knl_obsys_changed(OB_SYS_SOUND);
			return er;
		}
		/* "SELECT id", or the id alone: the id as long as it is written, up to the line's end */
		{
			CONST UB	*v;
			UB		*sel;
			INT		len, vlen;

			for ( vlen = 0; vlen < (INT)size && buf[vlen] != '\n' && buf[vlen] != 0; vlen++ ) {
				;
			}
			if ( !cf_wfind(buf, vlen, ( knl_strcmp(w, "SELECT") == 0 ) ? 1 : 0, &v, &len) || len <= 0 ) {
				return E_PAR;
			}
			sel = (UB *)Kmalloc((SZ)len + 1);
			if ( sel == NULL ) {
				return E_NOMEM;
			}
			knl_memcpy(sel, v, (SZ)len);
			sel[len] = 0;
			er = knl_snd_select(sel);
			Kfree(sel);
		}
		if ( er >= E_OK ) knl_obsys_changed(OB_SYS_SOUND);
		return er;
	}
	default:
		return E_RONLY;
	}
}

/* What the desktop gives to be called to end the session: how 0 off, 1 start again */
EXPORT void knl_obsys_power( FP fn )
{
	sys_power = fn;
}

/* The wallpaper laid by the desktop itself at its start */
EXPORT void knl_obsys_wall( CONST TS_UUID *u, INT mode )
{
	sys_wall = *u;
	sys_walled = TRUE;
	sys_wall_mode = mode;
}

/* Something the system object shows changed: told to those who watch it */
EXPORT void knl_obsys_changed( INT recno )
{
	knl_ob_post(&ob_uuid_system, recno, OB_E_CHANGE, NULL);
}
