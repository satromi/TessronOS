/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest.h
 *	In-kernel test framework (design 14.3).
 *
 *	Output: one line per result "KTEST <name> PASS|FAIL <detail>" and a
 *	final "KTEST SUMMARY <pass>/<total>". A failed assertion marks the
 *	current test as failed and continues; nothing panics.
 */

#ifndef _KTEST_H_
#define _KTEST_H_

#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/uuid.h>

typedef struct {
	const char	*name;		/* current test name */
	INT		fails;		/* assertion failures in the current test */
	INT		asserts;	/* assertions in the current test */
	INT		pass;		/* passed tests */
	INT		total;		/* run tests */
	INT		skipped;
	BOOL		cur_skipped;	/* current test called KT_SKIP */
} KT_STATE;

IMPORT KT_STATE	kt;

IMPORT void kt_begin( const char *name );
IMPORT void kt_end( void );
IMPORT void kt_fail( const char *file, INT line, const char *expr, BINT a, BINT b );
IMPORT void kt_skip( const char *name, const char *reason );

/*
 * The screen written to the test disk as a picture, for a person to
 * look at afterwards. Drawing is judged by reading pixels back in the
 * tests themselves; this is for the cases where what went wrong is
 * only visible to an eye.
 */
IMPORT ER   kt_shot( const char *path );
/* Whether a picture of need bytes may be written at path: what the suites need of its volume kept free */
IMPORT BOOL kt_room( const char *path, UD need );

/*
 * One event put in as if a keyboard or the pointer had reported it,
 * written to the input object 入力 (OB_IN_EVENTS) with a key the tests
 * keep open
 */
#include <ts/hid.h>
IMPORT ER   kt_inject( const T_HIDEV *ev );

/*
 * The person the tests are logged in as (design 8.7.8). Nobody is logged
 * in as the machine starts, and a process started for the person at the
 * machine (TS_PRC_USER) is refused then; so as they start, the tests make
 * a person's account "ktest" of the administrators' group (taking over
 * what was 利用者's, as the first user does) and make its session the
 * active one. kt_person: that account. kt_session: crd's person logged in
 * as the screen of the login does it, the session before ended unless it
 * is the test person's; NULL: back to the test person's session. KT_PW is
 * the test person's password.
 */
#include <ts/ob.h>
#define KT_PW	"ktest-login"
IMPORT CONST TS_UUID *kt_person( void );
IMPORT ER   kt_session( CONST T_OBCRD *crd );

/*
 * A file the system brings, as the object its box links to (the 書体箱
 * or the 壁紙箱, by the name the file had), and the bytes of that
 * object's data record read whole into memory to be freed with Kfree.
 */
IMPORT ER   kt_sysobj( const char *box, const char *file, TS_UUID *p_uuid );
IMPORT UB  *kt_obj_data( const TS_UUID *uuid, SZ *p_size );

/*
 * Every object of a type there is (of the subtype sub, 0 any), read a
 * page at a time from the last one given, as ob_lst_obj answers: how
 * many, in *p_list to be freed with Kfree; E_* when the list cannot be
 * read (*p_list NULL). The windows, panels and parts are more than one
 * page when many are up, and a list of one page would miss the rest.
 */
IMPORT INT  kt_lst_obj( UINT type, UINT sub, TS_UUID **p_list );

/*
 * An object's name, whole (knl_ob_name), in memory to be freed with
 * Kfree: "" when it has none or cannot be read, NULL only for want of
 * memory. kt_name_is: whether it is want, every byte of it; kt_name_has:
 * whether part is in it; kt_name_starts: whether it begins with pre.
 */
IMPORT UB  *kt_name( const TS_UUID *uuid );
IMPORT BOOL kt_name_is( const TS_UUID *uuid, const char *want );
IMPORT BOOL kt_name_has( const TS_UUID *uuid, const char *part );
IMPORT BOOL kt_name_starts( const TS_UUID *uuid, const char *pre );

/*
 * The system's face, as the desktop sets it when it starts: the suite
 * that sets it (fn) runs only when the whole book is run, so a suite
 * that draws letters, or starts a process that does, opens the face of
 * the 書体箱 and makes it the system's when there is none yet. The
 * system's face, or 0 when it cannot be had.
 */
IMPORT ID   kt_face( void );

/*
 * A touch screen of the tests' own (ktest_digi.c): put in, finger id
 * put down or moved (on) or lifted at a place of the screen, taken out.
 */
IMPORT BOOL kt_touch_plug( void );
IMPORT void kt_touch_at( INT id, BOOL on, INT sx, INT sy );
IMPORT void kt_touch_unplug( void );

#define KT_ASSERT(cond) \
	do { kt.asserts++; if ( !(cond) ) kt_fail(__FILE__, __LINE__, #cond, 0, 0); } while (0)

#define KT_ASSERT_EQ(a, b) \
	do { BINT _a = (BINT)(a), _b = (BINT)(b); kt.asserts++; \
	     if ( _a != _b ) kt_fail(__FILE__, __LINE__, #a " == " #b, _a, _b); } while (0)

#define KT_ASSERT_ER(er, expect) \
	do { BINT _a = (BINT)(er), _b = (BINT)(expect); kt.asserts++; \
	     if ( _a != _b ) kt_fail(__FILE__, __LINE__, #er " == " #expect, _a, _b); } while (0)

#define KT_RUN(fn) \
	do { kt_begin(#fn); fn(); kt_end(); } while (0)

#define KT_SKIP(reason) \
	do { kt_skip(kt.name, reason); return; } while (0)

/*
 * The machine the tests run on. The QEMU machine has the drawing layer
 * and a test disk made for the tests (vblka, tools/mkdisk.py). The
 * Raspberry Pi 5 has neither: its disk is the SD card it started from
 * (sda, tools/mksd.py), with /boot and the system volume on it, and
 * the USB disks, network and sound there are the user's.
 *
 *	KT_DISK		the whole disk the machine started from
 *	KT_BOOTDEV	its FAT partition, on /boot
 *	KT_DISK_PARTS	partitions that disk has at the least
 *	kt_scratch()	the partition the tests may format and write
 *			sectors of, or NULL when there is none. On the
 *			Raspberry Pi 5 that is only a partition the card
 *			was made with for the purpose (mksd.py
 *			--scratch-mb): nothing else on it is written to
 *			below the file system.
 *
 * The Raspberry Pi 4 family is a board in the same sense: KT_BOARD is 1
 * on either family and 0 under QEMU virt. The Raspberry Pi 4 image runs
 * under QEMU's raspi4b too, which then counts as the board. The x64 PC
 * is one as well, under QEMU's q35 too: it starts from the disk image
 * (nvmea, make TARGET=_X64_ KTEST=1 sdimg) with the EFI system
 * partition on /boot, the system volume and a scratch partition.
 */
#if defined(RPI5) || defined(RPI4) || defined(X64)
#define KT_BOARD	1
#else
#define KT_BOARD	0
#endif

#if defined(X64)
#define KT_DISK		"nvmea"
#define KT_BOOTDEV	"nvmea0"
#define KT_DISK_PARTS	2
#elif KT_BOARD
#define KT_DISK		"sda"
#define KT_BOOTDEV	"sda0"
#define KT_DISK_PARTS	2
#else
#define KT_DISK		"vblka"
#define KT_BOOTDEV	"vblka1"
#define KT_DISK_PARTS	3
#endif
IMPORT CONST char *kt_scratch( void );

#define KT_NO_SCRATCH	"no scratch partition (Raspberry Pi: the card needs one, make KTEST=1 sdimg)"

/*
 * A test that the Raspberry Pi boards do not run: on them the test is
 * reported skipped with the reason, and the function need not exist
 * there. Everywhere else it runs as KT_RUN does.
 */
#if defined(X64)
#define KT_RUN_EXCEPT_RPI5(fn, why) \
	do { kt_begin(#fn); kt_skip(#fn, "not run (x64: " why ")"); kt_end(); } while (0)
#elif KT_BOARD
#define KT_RUN_EXCEPT_RPI5(fn, why) \
	do { kt_begin(#fn); kt_skip(#fn, "not run (Raspberry Pi: " why ")"); kt_end(); } while (0)
#else
#define KT_RUN_EXCEPT_RPI5(fn, why)	KT_RUN(fn)
#endif

/*
 * The tests written for the USB devices of the QEMU test machine (the
 * keyboards, the disks, the hub with an audio function behind it, and
 * the second controller, plugged and unplugged through the QEMU
 * monitor): KT_QEMU_DEVS says whether they are built, KT_RUN_QEMU_DEVS
 * runs one. The x64 PC builds them and runs them when it was started on
 * that machine (tools/x64/ktest64.sh with USBQ=1: two xHCI controllers),
 * and otherwise says they were not run.
 */
#if defined(X64)
IMPORT BOOL kt_qemu_devs( void );
#define KT_QEMU_DEVS	1
#define KT_RUN_QEMU_DEVS(fn, why) \
	do { if ( kt_qemu_devs() ) { KT_RUN(fn); } else { kt_begin(#fn); \
	     kt_skip(#fn, "not run (x64 without the QEMU test machine's USB devices: " why ")"); \
	     kt_end(); } } while (0)
#else
#define KT_QEMU_DEVS	(!KT_BOARD)
#define KT_RUN_QEMU_DEVS(fn, why)	KT_RUN_EXCEPT_RPI5(fn, why)
#endif

/*
 * A test that needs the screen: the windows, the desktop, or a program
 * driven through its window. Without a screen -- the Raspberry Pi 5
 * found no framebuffer, or the machine was started without one -- it is
 * reported skipped with that reason.
 */
IMPORT BOOL kt_screen( void );

#define KT_NO_SCREEN	"no screen (no framebuffer was found at start)"

#define KT_RUN_SCREEN(fn) \
	do { if ( kt_screen() ) { KT_RUN(fn); } \
	     else { kt_begin(#fn); kt_skip(#fn, KT_NO_SCREEN); kt_end(); } } while (0)

/* progress marker for locating a hang */
#define KT_MARK() \
	tm_printf((UB*)"  @%s:%d\n", __FILE__, __LINE__)

/* Priorities: the test task runs at KT_PRI_MAIN */
/* Rounds of the tests that make and end processes or tasks over and over (make KT_CHURN_N=) */
#ifndef KT_CHURN_N
#define KT_CHURN_N	1000
#endif

#define KT_PRI_MAIN	20
#define KT_PRI_HIGH	5		/* preempts the test task */
#define KT_PRI_LOW	25		/* runs only while the test task waits */

/* Test groups */
IMPORT void ktest_task( void );
#ifdef X64
IMPORT void ktest_pcdev( void );	/* x86_64/ktest_pcdev.c */
IMPORT void ktest_igt( void );		/* x86_64/ktest_igt.c */
IMPORT void ktest_sysinst( void );	/* x86_64/ktest_sysinst.c */
IMPORT void ktest_camisp( void );	/* x86_64/ktest_camisp.c */
#endif
IMPORT void ktest_sync( void );
IMPORT void ktest_time( void );
IMPORT void ktest_mem( void );
IMPORT void ktest_el0( void );
IMPORT void ktest_smp( void );
IMPORT void ktest_klk( void );
IMPORT void ktest_lockup( void );
IMPORT void ktest_blk( void );
IMPORT void ktest_discard( void );
IMPORT void ktest_sd( void );
IMPORT void ktest_board( void );
IMPORT void ktest_ser( void );
IMPORT void ktest_fs( void );
IMPORT void ktest_fat( void );
IMPORT void ktest_proc( void );
IMPORT void ktest_prcobj( void );
IMPORT void ktest_sysnote( void );
IMPORT void ktest_pan( void );
IMPORT void ktest_stkg( void );
IMPORT void ktest_wg( void );
IMPORT void ktest_cred( void );
IMPORT void ktest_cxx( void );
IMPORT void ktest_chan2( void );
IMPORT void ktest_shm2( void );
IMPORT void ktest_sbx( void );
IMPORT void ktest_v8( void );
IMPORT void ktest_uuid( void );
IMPORT void ktest_tsfs( void );
IMPORT void ktest_tsfsblk( void );
IMPORT void ktest_tsfscut( void );
IMPORT void ktest_iob( void );
IMPORT void ktest_nicring( void );
IMPORT void ktest_tsfsbtree( void );
IMPORT void ktest_tsfsjrnl( void );
IMPORT void ktest_tsfsobj( void );
IMPORT void ktest_tsfsconv( void );
IMPORT void ktest_dfix( void );
IMPORT void ktest_ob( void );
IMPORT void ktest_tad( void );
IMPORT void ktest_om( void );
IMPORT void ktest_pcie( void );
IMPORT void ktest_usb( void );
IMPORT void ktest_bt( void );
IMPORT void ktest_btuart( void );
IMPORT void ktest_emu( void );
IMPORT void ktest_digi( void );
IMPORT void ktest_tpanel( void );
IMPORT void ktest_snd( void );
IMPORT void ktest_tts( void );
IMPORT void ktest_srdr( void );
IMPORT void ktest_cam( void );
IMPORT void ktest_disp( void );
IMPORT void ktest_dp( void );
IMPORT void ktest_wm( void );
IMPORT void ktest_cab( void );
IMPORT void ktest_tv( void );
IMPORT void ktest_vt( void );
IMPORT void ktest_prn( void );
IMPORT void ktest_store( void );
IMPORT void ktest_aplink( void );
IMPORT void ktest_sysup( void );
IMPORT void ktest_part( void );
IMPORT void ktest_mn( void );
IMPORT void ktest_ms( void );
IMPORT void ktest_lterm( void );
IMPORT void ktest_unp( void );
IMPORT void ktest_arc( void );
IMPORT void ktest_btbk( void );
IMPORT void ktest_bkp( void );
IMPORT void ktest_tray( void );
IMPORT void ktest_xf( void );
IMPORT void ktest_xfu( void );
IMPORT void ktest_xfc( void );
IMPORT void ktest_btcd( void );
IMPORT void ktest_vols( void );
IMPORT void ktest_grow( void );
IMPORT void ktest_drop( void );
IMPORT void ktest_peek( void );
IMPORT void ktest_func( void );	/* ktest_func.c: 〈機能〉, the items, the calls and their grants */
IMPORT void ktest_funcdt( void );	/* ktest_funcdt.c: 〈機能〉 with the desktop: declared functions started */
IMPORT void ktest_shc( void );	/* ktest_shc.c: content objects, with ktest_shcfig and ktest_shcdoc */
IMPORT void ktest_shrq( void );	/* ktest_shcreq.c: other processes asking for changes of the content */
IMPORT void ktest_fncv( void );	/* ktest_fnconv.c: 文字種の変換, the example of 〈機能〉, on a document */
IMPORT void ktest_stick( void );
IMPORT void ktest_tacl( void );	/* ktest_tacl.c: lib/libtacl, the parts of another program's window */
IMPORT void ktest_taclid( void );	/* ktest_tacl.c: the same by the definitions of panels, parts and items (10.11.5) */
IMPORT void ktest_taclv8( void );	/* ktest_taclv8.c: the program tacl, scripts run in V8 */
IMPORT void ktest_taclseal( void );	/* ktest_taclseal.c: the leave a TACL 付箋 keeps, and its seal */
IMPORT void kt_tacl_leave_answer( BOOL on );	/* 〈許可〉 pushed on every panel asking a script's leave */
IMPORT void ktest_route( void );	/* ktest_route.c: お回し, routes taken on by tacl --manager */
IMPORT void ktest_dtwin( void );
IMPORT void ktest_fault( void );
IMPORT void ktest_fq( void );
IMPORT void ktest_bt2( void );
IMPORT void ktest_devob( void );
IMPORT void ktest_fn( void );
IMPORT void ktest_net( void );
IMPORT void ktest_so( void );
IMPORT void ktest_rump( void );
IMPORT void ktest_svcio( void );
IMPORT void ktest_psx( void );
IMPORT void ktest_fsimp( void );
IMPORT void ktest_lx( void );
IMPORT void ktest_gpu( void );
IMPORT void ktest_gl( void );
IMPORT void ktest_cal( void );
IMPORT void ktest_calc( void );
IMPORT void ktest_kana( void );
IMPORT void ktest_applim( void );
IMPORT void ktest_udic( void );
IMPORT void ktest_calcu( void );
IMPORT void ktest_km( void );
IMPORT void ktest_skb( void );
IMPORT void ktest_mcard( void );
IMPORT void ktest_techo( void );
IMPORT void ktest_chs( void );
IMPORT void ktest_slide( void );
IMPORT void ktest_scr( void );
IMPORT void ktest_rt( void );

/* Helpers shared by the groups */
IMPORT ID kt_cre_tsk( FP task, PRI pri, void *exinf );	/* TA_HLNG|TA_RNG0, 4KB stack */
IMPORT ID kt_cre_tsk_any( FP task, PRI pri, void *exinf );	/* same, not pinned to a processor */
/*
 * The desktop just started (dt_start) waited for until its start is
 * over: the windows it opens by itself (自動起動) are up, so that the
 * windows a test opens after this stay in front of them. FALSE when it
 * is not over in 60 seconds.
 */
IMPORT BOOL kt_desk_settled( void );
/* A task created as c says, run on processor prc alone (any PRC, beyond 64 too: tk_set_asp) */
IMPORT ID kt_cre_on( T_CTSK *c, ID prc );

/*
 * Room for a protection a test reads with ob_get_prt (ts/ob.h): its head
 * and as many entries and limits as the tests give an object, and more.
 */
#define KT_PRT_UD	( ( OB_PRT_SIZE(64, 64) + 7 ) / 8 )
#define KT_PRT_SIZE	( (SZ)( KT_PRT_UD * 8 ) )

/*
 * Room for the metadata of an object a test made, read with ob_get_atr:
 * the tests' own objects have short metadata, and a test that reads
 * more than it has room for sees the length it is told is more than the
 * room (the length is the whole one).
 */
#define KT_META_ROOM	16384

/*
 * The panels a test looks through for one that opened (ts/part.h): the
 * table of panels grows as they open, so a test that keeps which were
 * open keeps it for no more than KT_PANEL_SEEN, more than a test opens.
 */
#define KT_PANEL_SEEN	1024
#define kt_panel_last()	( ( wm_panel_last() < KT_PANEL_SEEN ) ? wm_panel_last() : KT_PANEL_SEEN )

#endif /* _KTEST_H_ */
