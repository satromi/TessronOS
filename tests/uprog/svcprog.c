/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svcprog.c
 *	A program the kernel tests start as a process (tests/ktest/ktest_svcio.c)
 *	to reach files, mounts and sockets through the SVC gateway from EL0,
 *	built with lib/libts like any program.
 *
 *	The start-up argument is eight words: what to do, and what the test
 *	hands it for that. The exit code is 0 when every step went as it
 *	should, or the number of the first step that did not.
 *
 *	SP_HOLD	open two files and a socket, then wait for a message; its
 *		first byte says whether to end without closing them (0) or
 *		by a fault (1). The test looks at who owns what meanwhile.
 *		arg[1] is a descriptor of the kernel's, not to be reachable.
 *	SP_NET	talk to the test over TCP on 127.0.0.1:arg[2], also through
 *		the socket's object, and try the calls around it that a
 *		process may and may not make. arg[3] is a socket of the
 *		kernel's, not to be reachable.
 *	SP_MOUNT mount the volume of the disk device named in arg[1..3]
 *		(its bytes, "uda0") through its device object: found by
 *		listing the device objects, opened with the rights the mount
 *		needs, watched for the change, written to, taken off again.
 *	SP_BLOCK wait in the stack until the test ends the process: in
 *		so_recv on a connection to 127.0.0.1:arg[2] (arg[1] 0), or in
 *		so_accept on a socket listening there (arg[1] 1).
 *	SP_USER	log in as the user whose UUID is arg[1..4] (password
 *		"ktest-pw") and try, as someone who is not an administrator,
 *		what only one may do (among it, any use of /boot and /tslog);
 *		then mount the disk named in arg[5..7]
 *		through a key the test hands over in a message, as far as
 *		that key's rights go.
 *	SP_LIMITS open as many files as a process may, and one more; wait
 *		for a message while holding them.
 *	SP_OBPTR hand the object calls pointers that are not the
 *		process's to hand, or not writable by it.
 *	SP_BIGIO write a file of BIG_SZ bytes in the directory named in
 *		arg[1..7] and read it back, from and into buffers of the
 *		process's that start on a page and that do not, in one
 *		call and in pieces that begin and end inside sectors.
 *	SP_WATCH watch every device through the list of the devices with
 *		one request; hold a file open to say it is ready, and end
 *		when a disk has been told to go and then to come back.
 *	SP_KILLIO write, cut back, rename and make anew a file in the
 *		directory named in arg[1..7] without end, in writes larger
 *		than the pieces the gateway makes; the test ends it.
 *	SP_KFAULT wait for a message into a page of shared memory that
 *		another of its tasks takes away meanwhile: the kernel meets
 *		the address gone while it works for the process.
 *	SP_OBBIG write a record of BIG_SZ bytes of an object on the store
 *		attached at arg[1..7] and read it back, from and into
 *		buffers on a page and off it.
 *	SP_KILLOB write records of an object on that store without end;
 *		the test ends it.
 *	SP_TKOWN make objects of the core of its own -- a semaphore, an
 *		event flag, a mutex, a message buffer, tasks -- and use them;
 *		try what it may not ask for; fill its room for semaphores and
 *		tasks; then wait for a message: its first byte says whether to
 *		return (0), fault (1) or wait on until the test ends it (2).
 *	SP_TKHOLD make a semaphore and wait for messages until one of type
 *		2: 0 when exactly one other came and the semaphore is as it
 *		was made.
 *	SP_TKATK take in a message the numbers of another process, of its
 *		main task and its semaphore, of a semaphore of the kernel's and
 *		of a third process, and try the core's calls on them; as the
 *		administrator it is by its parent, end the third, look at the
 *		other and send it a message; then log in as the user whose
 *		UUID is arg[1..4] and try to end it, send to it, collect it,
 *		hand it a key.
 *	SP_KILLSUB as SP_KILLIO, but in a task of its own that the main task
 *		made, the main task only sleeping; the test ends it.
 *	SP_DROP	log in as the user whose UUID is arg[1..4], make a window
 *		that takes drops, and use the object dropped on it with the
 *		rights the drop granted: refuse the first drop and be unable
 *		to open it, take the second and read and write it but not
 *		delete it or change its protection; wait for a message.
 *	SP_KILLDRAW make a window and draw in it without end -- rectangles,
 *		lines, letters, a figure -- showing each round; the test ends
 *		it.
 *	SP_KILLMENU make a window and show on it the menu of the definition
 *		whose UUID is arg[1..4], waiting for an answer that does not
 *		come; the test ends it.
 *	SP_DTPTR hand the calendar and the console pointers that are not
 *		the process's, or not writable by it; then a line longer than
 *		the pieces the kernel takes it in.
 *	SP_CLOCK set the time (dt_settime, tk_set_tim, tk_set_utc) and the
 *		zone (dt_setsystz, to arg[5] minutes): logged in as the user
 *		in arg[1..4], who is refused each; with none, as the
 *		administrator, who is not.
 *	SP_PARALLEL start four tasks of its own that each keep a processor
 *		busy for a while, and answer 300 and how many of them were
 *		running at once: on a machine of several processors they are
 *		spread over them, and more than one runs at the same time.
 *	SP_KILLWIN make a window and a sub window of it, and then fault
 *		without closing either.
 *	SP_PAUSEWIN make a window "ktpause" and wait without end, outside
 *		any call that holds it; the test ends it from the keyboard.
 *	SP_DEVOB the device objects as a program sees them (devob): how
 *		long random bytes take, and what a user who is not an
 *		administrator is given and refused.
 *	SP_FAULT fault, after arg[2] milliseconds: arg[1] 0 writes to an
 *		address of its half that is not mapped (FAULT_VA), 1 runs an
 *		instruction that is none (UDF), 2 jumps to that address.
 *	SP_FLTBACK a fault handed back to the program (ts_def_flt): a
 *		write to FAULT_VA and a read a page above it go to its entry,
 *		which goes back past the access (ts_flt_ret); the address is
 *		the one met, a register of FP/SIMD the entry changed is put
 *		back, the picture is at the alignment of T_TSFLT (on x86-64
 *		also with the stack pointer 8 off a multiple of 16, the red
 *		zone below it kept), and the entry taken away leaves it as
 *		before.
 *	SP_BEHIND started for a session left behind (ktest_cred): the
 *		active session's process arg[1] is not there for it, and
 *		the converter, the person's look setting arg[2] (set to
 *		arg[3]) and the whole sound's volume are not worked from it.
 *	SP_PEEK	another program's part (its UUID in arg[1..4]), worked and
 *		watched (docs/design/10-display.md 10.11.1). arg[5] 0: as a
 *		program allowed to -- pushed through OB_WR_OPE, its panel
 *		watched with OB_N_WHO, the value written back without the
 *		writer being told, then a message from the test and two
 *		writes of the test's told with who wrote them and serials that
 *		move on. arg[5] 1: as one that may not -- every one of those
 *		refused. arg[5] 2: pushed once, whatever the person answers:
 *		0 when it was allowed, 2 when refused.
 *	SP_FUNC the side of a function of 〈機能〉 (10.11.4): an item put and its
 *		call taken, a declared call taken and what it lends tried,
 *		ended by a fault or without its end, with the sandbox shut
 *		(ktest_func, ktest_funcdt; the modes FN_M_* at funcs()).
 *	SP_STICK a program's window for a script to be stuck on
 *		(docs/design/11-desktop.md 11.34.1, ktest_stick): "ktstick",
 *		with a switch "turn" and a box "memo" on a panel. What happens to
 *		the switch is said on the console as "ktstick: told E by P how
 *		H" (the event, the process that worked it, OB_BY_*), as any
 *		program hears it. It ends with 0 when its window is asked to
 *		close (and closes it), 1 when nothing asks it to in arg[1] s.
 *	SP_IDS windows worked by what a script names their panels, parts
 *		and menu items by (docs/design/10-display.md 10.11.5,
 *		ktest_tacl's group taclid): "ktids", showing the object
 *		arg[10..13], with panels 1 (tags over two sheets, a 〈確認〉 22
 *		on each, a box 3 on both) and 3 (a box 3 of its own) of the data
 *		box arg[2..5], and "ktids-dlg" with its panel 2. The second
 *		button opens the menu of the definition arg[6..9], its list
 *		"kt.list" filled with alpha and beta. Said on the console:
 *		"ktids: chose CODE VALUE INDEX", "ktids: pushed NUM SHEET" (the
 *		part's number and sheet as its metadata says them; "side" and
 *		"dlg" for panels 3 and 2). Ends as SP_STICK does.
 *	SP_USBDEV a USB device of the program's own (us_, class 12): the
 *		FTDI serial converter the test plugged in is listed and its
 *		device descriptor read; opened (and not twice); a vendor
 *		request and GET_STATUS on its control endpoint; bytes written
 *		to its bulk OUT endpoint; the bytes its line gives read
 *		from its bulk IN endpoint (after the two of its status); an
 *		endpoint it does not
 *		have refused; the halt of one cleared; the device reset
 *		and answering again on both endpoints; closed;
 *		a keyboard, which a class driver has, not opened.
 *	SP_TRAY	put a set in the tray, read what the tray says of it and
 *		its bytes back, add a record to it, and hand the tray calls
 *		pointers that are not the process's; the set is left in the
 *		tray for the test to read.
 *	SP_SURF	make a window "ktsurf" and draw it through a surface of its
 *		work area (wm_obj_surf, wm_obj_put): blue, put whole; the
 *		same surface when asked again; calls with bad arguments
 *		refused. Then at each message from the test: 1 (the window
 *		was made larger) the old surface is still written and put,
 *		a new one of the new size asked for, the old one written
 *		again (it goes nowhere, and nothing faults) and the new one
 *		filled green and put; 2 (the window was closed) the surface
 *		is written (nothing faults) and putting it is refused, and
 *		it ends with 0; 3 it draws without end, for the test to end
 *		it. It makes a semaphore each time it is ready.
 *	SP_PAN	the kernel's way to its pages (PAN): a word of its own read
 *		by the kernel once made sure of (TSN_TM_PAN_PROBE, a kernel
 *		built for its tests), and one that is not its own refused;
 *		a message buffer, the time, a file's state and a line on
 *		the console as any program uses them; then the word read by
 *		the kernel straight, which PAN refuses: it ends there with
 *		TS_ABORT_FAULT, and returns 0 only where there is no PAN.
 *	SP_RIGHTS the calls that act on the whole system: logged in as the
 *		user in arg[1..4], the time, the look of the windows, the
 *		network interface and the volumes are refused it; the zone
 *		is let when arg[5] has bit 0, the key layouts when it has
 *		bit 1, and refused otherwise. With no user, as the
 *		administrator, they are let. What is set is set as it was.
 *	SP_CRED	started as the desktop starts a program (ktest_cred): it
 *		acts as the person logged in (their UUID in arg[2..5]), not
 *		as an administrator; the time, the
 *		network, the volumes, the clock and the network's settings
 *		are refused it, and what is the person's to set -- the zone,
 *		the key layouts, an entry of ユーザ環境設定, the user
 *		information, the machine's settings, the system object -- is
 *		let. Then it waits for the administrator's rights the test
 *		gives it, sets the time, gives them back and is refused
 *		again; and once more, keeping them past the time they were
 *		given for, after which it is refused. arg[1] says how long
 *		that was (ms).
 *	SP_BGWAIT no window: made ready, it sleeps until it is ended
 *		(ktest_fq, the list of 強制終了).
 *	SP_OBSTUCK with a window ("ktstuck") and made ready, it opens a
 *		key to a real object and closes it every 10 ms, without
 *		end: once the test holds the objects' lock it stays inside
 *		that call (ktest_fq, the second step of 強制終了). With
 *		arg[1] 1 it keeps one key open and calls ob_syn_obj on it
 *		every 10 ms instead (ktest_fq test_stuck_hold).
 *	SP_TONE	a tone of arg[1] Hz for arg[2] ms, played on the sound
 *		device's object with a channel of its own, over and over
 *		(ui_sndmix: two of these at once are two programs to the
 *		mixer).
 *	SP_RECORD records from the microphone for arg[1] ms, 16 kHz mono,
 *		reading what comes as it comes; with arg[2] 1 the input is
 *		the test's tone first ("TESTIN 1" of the system object's
 *		sound record, a kernel built with UITEST=1), let go after
 *		(ui_sndmix_mic: the mixer shows the recording and its level).
 *	SP_ADMINASK asks the desktop for the administrator's rights
 *		(ts_admin_ask), which shows its panel for it; ends with what
 *		came of it (ktest_fq, a panel the desktop shows for it).
 *	SP_TCHURN a task of its own made, run and deleted arg[1] times;
 *		each one's user stack is where the one before had it
 *		(ktest_prcobj).
 *	SP_SDNWIN a window "ktsdn" that, asked to close, writes /boot/SDNWIN.TXT
 *		and ends: what a program keeps as the machine goes off
 *	SP_SDNBG no window: writes /boot/SDNBG.TXT and sleeps until it is ended
 *	SP_SDNSTUCK no window: ignores being told to end, and has to be forced
 *	SP_SOLIM the limits on its sockets (so_getlimit, so_setlimit): its
 *		soft limit set to arg[1], that many made and one more
 *		refused, a wait over them and one longer refused, one closed
 *		and made again; held until a message, after which, with 1 in
 *		it, the table the test filled meanwhile refuses one more.
 *		arg[2] and arg[3] are the first soft and hard limits.
 *	SP_SLICE arg[1] 0: five tasks of its priority spin for arg[2] ms
 *		beside one more that notes the longest it went without
 *		running, which is the exit code (ms). arg[1] 1: one task
 *		sleeps 2 ms over and over for arg[2] ms and ends with the
 *		longest it woke late (ms). (ktest_prcobj, design 4.3.1)
 */

#include <config.h>		/* first: the core's types as wide as the kernel's */
#include <stdint.h>
#include <tk/typedef.h>
#include <tk/syscall.h>
#include <ts/uapp.h>
#include <ts/proc.h>
#include <ts/psx.h>
#include <ts/dt.h>
#include <ts/hid.h>
#include <ts/usb.h>
#include <ts/kconv.h>
#include <ts/svc.h>
#include <ts/tray.h>
#include <ts/wm.h>
#include <ts/look.h>
#include <ts/keymap.h>
#include <ts/sysdef.h>
#include <ts/snd.h>
#include <ts/dtreq.h>
#include <ts/fn.h>
#include <ts/time.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/sbx.h>

IMPORT ER ts_get_mono( UD *p_ns );

#define SP_HOLD		1
#define SP_NET		2
#define SP_MOUNT	3
#define SP_BLOCK	4
#define SP_USER		5
#define SP_LIMITS	6
#define SP_OBPTR	7
#define SP_BIGIO	8
#define SP_WATCH	9
#define SP_KILLIO	10
#define SP_KFAULT	11
#define SP_OBBIG	12
#define SP_KILLOB	13
#define SP_TKOWN	14
#define SP_TKHOLD	15
#define SP_TKATK	16
#define SP_KILLSUB	17
#define SP_DROP		18
#define SP_KILLDRAW	19
#define SP_KILLMENU	20
#define SP_DTPTR	21
#define SP_CLOCK	22
#define SP_PARALLEL	23
#define SP_KILLWIN	24
#define SP_PAUSEWIN	25
#define SP_FAULT	26
#define SP_DEVOB	27
#define SP_TRAY		28
#define SP_SURF		29
#define SP_PAN		30
#define SP_RIGHTS	31
#define SP_CRED		32
#define SP_BGWAIT	33
#define SP_OBSTUCK	34
#define SP_ADMINASK	35
#define SP_FLTBACK	36
#define SP_USBDEV	37
#define SP_TONE		38
#define SP_TCHURN	39
#define SP_SLICE	40
#define SP_PLACE	41
#define SP_SDNWIN	42
#define SP_SDNBG	43
#define SP_SDNSTUCK	44
#define SP_TVRTT	45
#define SP_TVSVC	46
#define SP_DPMEM	47
#define SP_FNFACE	48
#define SP_RECORD	49
#define SP_SOLIM	50
#define SP_KCMANY	51
#define SP_USRMETA	52
#define SP_LOGIN	53
#define SP_BEHIND	54
#define SP_PEEK		70
#define SP_STICK	71
#define SP_FUNC		72
#define SP_IDS		73
#define LIST_MAX	128
#define MNT_MAX		32		/* mounts looked at: the system's few and a test's */
#define BIG_SZ		( 160 * 1024 )
#define KILL_SZ		( 640 * 1024 )		/* more than the gateway's pieces */

#define PROG		"/boot/HELLO.ELF"
#define KERNEL_PTR	((void *)0xFFFF000000100000UL)	/* not the process's */

LOCAL UINT	arg[16];		/* 8 at least; SP_FUNC is given 12 */
LOCAL T_FSMNT	mnt[MNT_MAX];
LOCAL T_TSMSG	msg;
LOCAL TS_UUID	list[LIST_MAX];
LOCAL T_OBNTM	ntm;
LOCAL UB	atr[1024];
LOCAL T_OBCRD	crd;
LOCAL INT	fds[FS_PRC_FILE + 1];
LOCAL UB	wbuf[BIG_SZ + 64] __attribute__((aligned(4096)));
LOCAL UB	rbuf[BIG_SZ + 64] __attribute__((aligned(4096)));
LOCAL UB	kbuf[KILL_SZ];

/*
 * Whether an object's whole name is name: read with room for one byte
 * more than name, so that a longer name is seen as longer, not cut
 */
LOCAL BOOL same( CONST UB *a, CONST char *b );

LOCAL BOOL name_is( CONST TS_UUID *u, CONST char *name )
{
	UB	buf[64];
	SZ	n = 0, asize = 0;

	while ( name[n] != '\0' ) n++;
	if ( n + 2 > (SZ)sizeof(buf) ) return FALSE;
	if ( ob_ref_nam(u, buf, n + 2, &asize) != E_OK || asize != n + 1 ) return FALSE;
	return same(buf, name);
}

LOCAL BOOL same( CONST UB *a, CONST char *b )
{
	while ( *b != '\0' && *a == (UB)*b ) {
		a++;
		b++;
	}
	return ( *a == 0 && *b == '\0' );
}

LOCAL INT hold( void )
{
	UB	b[4];
	INT	fd, fd2, s;

	fd = fs_open(PROG, O_RDONLY);
	if ( fd < 0 ) return 1;
	if ( fs_read(fd, b, 4) != 4 || b[0] != 0x7f || b[1] != 'E' ) return 2;
	if ( fs_read((INT)arg[1], b, 4) != EX_BADF ) return 3;
	if ( fs_close((INT)arg[1]) != EX_BADF ) return 4;
	if ( fs_read(fd, KERNEL_PTR, 4) != EX_FAULT ) return 5;
	s = so_socket(AF_INET, SOCK_STREAM, 0);
	if ( s < 0 ) return 6;
	fd2 = fs_open(PROG, O_RDONLY);
	if ( fd2 < 0 ) return 7;

	if ( ts_rcv_msg(&msg, 10000) != E_OK ) return 8;
	if ( msg.body[0] == 1 ) {
		*(volatile UINT *)0 = 1;		/* a fault ends it here */
	}
	return 0;				/* and the files and the socket stay open */
}

/* Whether the text of len bytes has 'want' in it */
LOCAL BOOL has_text( CONST UB *t, SZ len, CONST char *want )
{
	SZ	i, k;

	for ( i = 0; i < len; i++ ) {
		for ( k = 0; want[k] != 0 && i + k < len && t[i + k] == (UB)want[k]; k++ ) ;
		if ( want[k] == 0 ) return TRUE;
	}
	return FALSE;
}

LOCAL INT net( void )
{
	struct sockaddr_in	sa, peer;
	struct pollfd		p;
	T_SOTIMEVAL		tv;
	socklen_t		len;
	TS_UUID			u, so;
	T_OBREF			ref;
	T_FSTAT			st;
	UB			b[16];
	static UB		meta[1024];
	SZ			asz;
	UINT			a = 0, m = 0, g = 0;
	INT			s, n, i;
	ID			key;
	BOOL			boot = FALSE;

	/* the connection to the test, and the bytes both ways */
	s = so_socket(AF_INET, SOCK_STREAM, 0);
	if ( s < 0 ) return 1;
	tv.sec = 5;
	tv.usec = 0;
	if ( so_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != E_OK ) return 2;
	memset(&sa, 0, sizeof(sa));
	sa.sin_len = sizeof(sa);
	sa.sin_family = AF_INET;
	sa.sin_port = so_htons((UH)arg[2]);
	sa.sin_addr.s_addr = SO_IPADDR(127, 0, 0, 1);
	if ( so_connect(s, (struct sockaddr *)&sa, sizeof(sa)) != E_OK ) return 3;
	len = sizeof(peer);
	if ( so_getpeername(s, (struct sockaddr *)&peer, &len) != E_OK ) return 4;
	if ( so_ntohs(peer.sin_port) != (UH)arg[2] ) return 5;
	if ( so_send(s, "ping", 4, 0) != 4 ) return 6;
	p.fd = s;
	p.events = POLLIN;
	p.revents = 0;
	if ( so_poll(&p, 1, 5000) != 1 || ( p.revents & POLLIN ) == 0 ) return 7;
	n = so_recv(s, b, sizeof(b), 0);
	if ( n != 4 || b[0] != 'P' || b[3] != 'G' ) return 8;

	/* the socket as an object: its own, connected, and data through record 1 */
	if ( so_getobj(s, &so) != E_OK ) return 32;
	if ( so_getobj((INT)arg[3], &u) != E_ID ) return 33;
	if ( so_getobj(s, KERNEL_PTR) != E_MACV ) return 34;
	if ( ob_ref_obj(&so, &ref) != E_OK || ref.type != OB_T_CHANNEL || ref.sub != OB_S_SOCKET ) return 35;
	key = ob_opn_obj(&so, OB_OP_R | OB_OP_W);
	if ( key <= 0 ) return 36;
	asz = 0;
	if ( ob_get_atr(key, meta, sizeof(meta), &asz) != E_OK || !has_text(meta, asz, "\"state\":\"connected\"") ) return 37;
	if ( ob_wri_rec(key, OB_SK_DATA, 0, "obj!", 4, &asz) != E_OK || asz != 4 ) return 38;
	asz = 0;
	if ( ob_rea_rec(key, OB_SK_DATA, 0, b, 4, &asz) != E_OK || asz != 4 || b[0] != 'P' || b[1] != 'O' ) return 39;
	ob_cls_obj(key);

	/* what is not its own is refused */
	if ( so_send(s, KERNEL_PTR, 4, 0) != E_MACV ) return 9;
	if ( so_close((INT)arg[3]) != E_ID ) return 10;
	if ( so_close(99) != E_ID ) return 11;
	if ( so_shutdown(s, SHUT_RDWR) != E_OK ) return 12;
	if ( so_close(s) != E_OK ) return 13;
	if ( so_close(s) != E_ID ) return 14;
	if ( ob_ref_obj(&so, &ref) != E_NOEXS ) return 40;	/* the object went with it */

	/* names and the interface */
	if ( so_resolve("127.0.0.1", &a) != E_OK || a != SO_IPADDR(127, 0, 0, 1) ) return 15;
	if ( so_getifaddr(&a, &m, &g) != E_OK ) return 16;
	if ( so_getifaddr(KERNEL_PTR, NULL, NULL) != E_MACV ) return 17;

	/* numbers of its own */
	if ( ts_gen_uuid(&u) != E_OK || ( u.b[6] >> 4 ) != 7 ) return 18;
	if ( ts_get_random(b, sizeof(b)) != E_OK ) return 19;
	if ( ts_get_random(KERNEL_PTR, 16) != E_MACV ) return 20;

	/* the mounts, listed */
	n = fs_mounts(mnt, MNT_MAX);
	if ( n < 1 ) return 21;
	for ( i = 0; i < n && i < MNT_MAX; i++ ) {
		if ( same(mnt[i].path, "/boot") && same(mnt[i].fimp, "fatfs") ) boot = TRUE;
	}
	if ( !boot ) return 22;
	if ( fs_mounts(KERNEL_PTR, 1) != EX_FAULT ) return 28;

	/* files by path */
	if ( fs_stat(PROG, &st) != EX_OK || st.size == 0 ) return 29;
	if ( fs_open("/boot/../boot/HELLO.ELF", O_RDONLY) != EX_ACCES ) return 30;
	if ( fs_stat(KERNEL_PTR, &st) != EX_FAULT ) return 31;
	return 0;
}

LOCAL BOOL same_uuid( CONST TS_UUID *a, CONST TS_UUID *b )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		if ( a->b[i] != b->b[i] ) return FALSE;
	}
	return TRUE;
}

/* Whether s is somewhere in the n bytes at j */
LOCAL BOOL has( CONST UB *j, SZ n, CONST char *s )
{
	SZ	len = 0, i, k;

	while ( s[len] != '\0' ) len++;
	for ( i = 0; i + len <= n; i++ ) {
		for ( k = 0; k < len && j[i + k] == (UB)s[k]; k++ ) ;
		if ( k == len ) return TRUE;
	}
	return FALSE;
}

LOCAL void cat( char *d, CONST char *a, CONST char *b )
{
	while ( *a != '\0' ) *d++ = *a++;
	while ( *b != '\0' ) *d++ = *b++;
	*d = '\0';
}

/* A notice of a change on u, among those waiting at the port */
LOCAL BOOL changed( ID port, CONST TS_UUID *u )
{
	SZ	asz = 0;

	while ( ob_rea_rec(port, 0, 0, &ntm, sizeof(ntm), &asz) == E_OK && asz == (SZ)sizeof(ntm) ) {
		if ( ntm.event == OB_E_CHANGE && same_uuid(&ntm.uuid, u) ) return TRUE;
	}
	return FALSE;
}

LOCAL INT mount( void )
{
	T_OBREF	r;
	T_OBCRE	c;
	T_OBNTF	req;
	TS_UUID	u, clk, ch, boot;
	char	name[16], path[48], f[64], want[64];
	UB	b[4];
	SZ	asz = 0;
	INT	cnt = 0, i, n, fd;
	ID	kr, krw, kc, kb, port;
	BOOL	found = FALSE, fclk = FALSE, fboot = FALSE;

	memcpy(name, &arg[1], 12);
	name[12] = '\0';

	/* the device object of that name, and the clock's, among the devices */
	if ( ob_lst_obj(OB_T_DEVICE, 0, NULL, list, LIST_MAX, &cnt) != E_OK ) return 40;
	for ( i = 0; i < cnt && i < LIST_MAX; i++ ) {
		if ( ob_ref_obj(&list[i], &r) != E_OK ) continue;
		if ( r.sub == OB_S_DISK && name_is(&list[i], name) ) {
			u = list[i];
			found = TRUE;
		}
		if ( r.sub == OB_S_CLOCK ) {
			clk = list[i];
			fclk = TRUE;
		}
	}
	if ( !found ) return 41;
	if ( !fclk ) return 42;
	cat(path, FS_MEDIA_DIR "/", name);

	kr = ob_opn_obj(&u, OB_OP_R);
	krw = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE);
	kc = ob_opn_obj(&clk, OB_OP_R);
	if ( kr <= 0 || krw <= 0 || kc <= 0 ) return 43;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) != E_OK ) return 44;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( port <= 0 ) return 45;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	if ( ob_ntf_evt(kr, OB_REC_ANY, &req, port) <= 0 ) return 46;

	/* the key's rights are the permission; a clock is no disk */
	if ( fs_attach_dev(kr, "fatfs", 0) != EX_ACCES ) return 47;
	if ( fs_attach_dev(kc, "fatfs", FS_MNT_RDONLY) != EX_NOTBLK ) return 48;
	if ( fs_attach_dev(krw, KERNEL_PTR, 0) != EX_FAULT ) return 49;
	if ( fs_attach_dev(krw, "fatfs", 0) != EX_OK ) return 50;
	if ( fs_attach_dev(krw, "fatfs", 0) != EX_BUSY ) return 51;

	/* told, and shown on the object */
	if ( !changed(port, &u) ) return 52;
	cat(want, "\"path\":\"", path);
	if ( ob_get_atr(kr, atr, sizeof(atr), &asz) != E_OK || !has(atr, asz, want) ) return 53;

	/* a file written and read back */
	cat(f, path, "/SVCPROG.TXT");
	fd = fs_open(f, O_WRONLY | O_CREAT | O_TRUNC);
	if ( fd < 0 ) return 54;
	if ( fs_write(fd, "el0", 3) != 3 ) return 55;
	if ( fs_close(fd) != EX_OK ) return 56;
	fd = fs_open(f, O_RDONLY);
	if ( fd < 0 ) return 57;
	if ( fs_read(fd, b, 3) != 3 || b[0] != 'e' || b[2] != '0' ) return 58;

	/* taken off: not while the file is open, not with a key that only reads */
	if ( fs_detach_dev(krw) != EX_BUSY ) return 59;
	if ( fs_close(fd) != EX_OK ) return 60;
	if ( fs_unlink(f) != EX_OK ) return 61;
	if ( fs_detach_dev(kr) != EX_ACCES ) return 62;
	if ( fs_detach_dev(krw) != EX_OK ) return 63;
	if ( !changed(port, &u) ) return 64;
	asz = 0;
	if ( ob_get_atr(kr, atr, sizeof(atr), &asz) != E_OK || has(atr, asz, "\"mount\"") ) return 65;
	if ( fs_detach_dev(krw) != EX_NOENT ) return 66;

	/* what the system mounted stays: /boot, through its object from the list */
	n = fs_mounts(mnt, MNT_MAX);
	for ( i = 0; i < n && i < MNT_MAX; i++ ) {
		if ( same(mnt[i].path, "/boot") ) {
			boot = mnt[i].obj;
			fboot = TRUE;
		}
	}
	if ( !fboot ) return 67;
	kb = ob_opn_obj(&boot, OB_OP_R | OB_OP_WRITE);
	if ( kb <= 0 ) return 68;
	if ( fs_detach_dev(kb) != EX_ACCES ) return 69;

	ob_cls_obj(kb);
	ob_cls_obj(kc);
	ob_cls_obj(krw);
	ob_cls_obj(kr);
	ob_cls_obj(port);
	if ( ob_del_obj(&ch) != E_OK ) return 70;
	return 0;
}

/* A socket address of 127.0.0.1 at that port */
LOCAL void local( struct sockaddr_in *sa, UINT port )
{
	memset(sa, 0, sizeof(*sa));
	sa->sin_len = sizeof(*sa);
	sa->sin_family = AF_INET;
	sa->sin_port = so_htons((UH)port);
	sa->sin_addr.s_addr = SO_IPADDR(127, 0, 0, 1);
}

LOCAL INT block( void )
{
	struct sockaddr_in	sa;
	UB			b[4];
	INT			s;

	s = so_socket(AF_INET, SOCK_STREAM, 0);
	if ( s < 0 ) return 300;
	local(&sa, arg[2]);
	if ( arg[1] == 0 ) {
		if ( so_connect(s, (struct sockaddr *)&sa, sizeof(sa)) != E_OK ) return 301;
		if ( so_send(s, "r", 1, 0) != 1 ) return 302;
		(void)so_recv(s, b, sizeof(b), 0);	/* nothing comes: it is ended here */
		return 303;
	}
	if ( so_bind(s, (struct sockaddr *)&sa, sizeof(sa)) != E_OK ) return 304;
	if ( so_listen(s, 1) != E_OK ) return 305;
	(void)so_accept(s, NULL, NULL);		/* nobody comes: it is ended here */
	return 306;
}

/* The disk device object of that name */
LOCAL BOOL disk_named( CONST char *name, TS_UUID *u )
{
	T_OBREF	r;
	INT	cnt = 0, i;

	if ( ob_lst_obj(OB_T_DEVICE, 0, NULL, list, LIST_MAX, &cnt) != E_OK ) return FALSE;
	for ( i = 0; i < cnt && i < LIST_MAX; i++ ) {
		if ( ob_ref_obj(&list[i], &r) == E_OK && r.sub == OB_S_DISK && name_is(&list[i], name) ) {
			*u = list[i];
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL INT user( void )
{
	T_FSTAT	st;
	TS_UUID	me, dev;
	char	name[16], f[64], g[64];
	UB	b[4];
	INT	fd, n, i;
	ID	key;

	memcpy(&me, &arg[1], sizeof(me));
	memcpy(name, &arg[5], 12);
	name[12] = '\0';

	/* who it is now */
	if ( ob_login(&me, (CONST UB *)"wrong") != E_OACV ) return 400;
	if ( ob_login(&me, (CONST UB *)"ktest-pw") != E_OK ) return 401;
	if ( ob_get_crd(&crd) != E_OK || !same_uuid(&crd.user, &me) ) return 402;

	/* what the system mounted (the boot partition, the log's) is the administrators' alone */
	if ( fs_open(PROG, O_RDONLY) != EX_ACCES ) return 420;
	if ( fs_stat(PROG, &st) != EX_ACCES ) return 421;
	if ( fs_open("/boot/cmdline.txt", O_WRONLY | O_CREAT | O_TRUNC) != EX_ACCES ) return 422;
	if ( fs_open("/boot/USER.TXT", O_WRONLY | O_CREAT | O_TRUNC) != EX_ACCES ) return 423;
	if ( fs_unlink(PROG) != EX_ACCES ) return 424;
	if ( fs_rename(PROG, "/boot/USER.ELF") != EX_ACCES ) return 425;
	if ( fs_mkdir("/boot/USERDIR") != EX_ACCES ) return 426;
	if ( fs_truncate(PROG, 0) != EX_ACCES ) return 427;
	if ( fs_open("/boot/efi/../cmdline.txt", O_WRONLY) != EX_ACCES ) return 428;
	n = fs_mounts(mnt, MNT_MAX);
	for ( i = 0; i < n && i < MNT_MAX; i++ ) {
		if ( same(mnt[i].path, "/tslog")
		  && fs_open("/tslog/USER.TXT", O_WRONLY | O_CREAT | O_TRUNC) != EX_ACCES ) return 429;
	}

	/* what only an administrator may do */
	if ( so_setifaddr(SO_IPADDR(10, 9, 8, 7), SO_IPADDR(255, 0, 0, 0), 0, 0) != E_OACV ) return 403;
	if ( so_dhcp_start() != E_OACV ) return 404;
	if ( !disk_named(name, &dev) ) return 405;
	if ( ob_opn_obj(&dev, OB_OP_R) != E_OACV ) return 406;	/* the disk's protection */

	/* a key an administrator gives it: as far as that key goes */
	if ( ts_rcv_msg(&msg, 10000) != E_OK ) return 407;
	memcpy(&key, msg.body, sizeof(key));
	if ( fs_attach_dev(key, "fatfs", 0) != EX_ACCES ) return 408;
	if ( fs_attach_dev(key, "fatfs", FS_MNT_RDONLY) != EX_OK ) return 409;
	cat(g, FS_MEDIA_DIR "/", name);
	cat(f, g, "/HELLO.TXT");
	fd = fs_open(f, O_RDONLY);
	if ( fd < 0 ) return 410;
	if ( fs_read(fd, b, 1) != 1 || b[0] != 'T' ) return 411;
	if ( fs_close(fd) != EX_OK ) return 412;
	if ( fs_stat(f, &st) != EX_OK ) return 414;	/* the medium it mounted is its own */
	if ( fs_detach_dev(key) != EX_OK ) return 413;
	return 0;
}

LOCAL INT limits( void )
{
	T_FSTAT	st, st2;
	TS_UUID	boot;
	INT	i, n;
	BOOL	fboot = FALSE;

	for ( i = 0; i < FS_PRC_FILE; i++ ) {
		fds[i] = fs_open(PROG, O_RDONLY);
		if ( fds[i] < 0 ) return 500 + i;
	}
	if ( fs_open(PROG, O_RDONLY) != EX_MFILE ) return 520;

	/* each is an alias of a file on the volume of a device object */
	n = fs_mounts(mnt, MNT_MAX);
	for ( i = 0; i < n && i < MNT_MAX; i++ ) {
		if ( same(mnt[i].path, "/boot") ) {
			boot = mnt[i].obj;
			fboot = TRUE;
		}
	}
	if ( !fboot ) return 521;
	if ( fs_fstat(fds[0], &st) != EX_OK || !same_uuid(&st.dev, &boot) ) return 522;
	if ( fs_stat(PROG, &st2) != EX_OK || !same_uuid(&st2.dev, &boot) ) return 523;
	for ( i = 0; i < 16 && st.dev.b[i] == 0; i++ ) ;
	if ( i == 16 ) return 524;

	if ( ts_rcv_msg(&msg, 10000) != E_OK ) return 525;
	for ( i = 0; i < FS_PRC_FILE; i++ ) {
		if ( fs_close(fds[i]) != EX_OK ) return 530;
	}
	return 0;
}

/*
 * The limits on its sockets (so_getlimit): the first ones as the test
 * says them, the soft one set to arg[1] and that many sockets made, the
 * one past them refused with EX_MFILE, a wait over all of them taken and
 * one longer refused; one closed lets one more be made. Then it holds
 * them until a message: with 1 in it the soft limit goes back up and a
 * socket is asked for again, which the system's table, full by then,
 * refuses with E_LIMIT.
 */
#define SOLIM_MAX	64

LOCAL INT	socks[SOLIM_MAX + 1];

LOCAL INT solim( void )
{
	struct pollfd	p[SOLIM_MAX + 1];
	INT		cur = -1, max = -1, n = (INT)arg[1], i, s;

	if ( n <= 0 || n > SOLIM_MAX ) return 5000;
	if ( so_getlimit(&cur, &max) != E_OK ) return 5001;
	if ( cur != (INT)arg[2] || max != (INT)arg[3] ) return 5002;
	if ( so_setlimit(max, max - 1) != E_PAR ) return 5003;	/* the soft one past the hard one */
	if ( so_setlimit(n, max) != E_OK ) return 5004;
	if ( so_getlimit(&cur, &max) != E_OK || cur != n || max != (INT)arg[3] ) return 5005;
	for ( i = 0; i < n; i++ ) {
		socks[i] = so_socket(AF_INET, SOCK_DGRAM, 0);
		if ( socks[i] < 0 ) return 5100 + i;
	}
	if ( so_socket(AF_INET, SOCK_DGRAM, 0) != EX_MFILE ) return 5006;
	for ( i = 0; i < n; i++ ) {
		p[i].fd = socks[i];
		p[i].events = POLLOUT;
		p[i].revents = 0;
	}
	if ( so_poll(p, n, TMO_POL) != n ) return 5007;		/* every datagram socket may send */
	p[n] = p[0];
	if ( so_poll(p, n + 1, TMO_POL) != E_PAR ) return 5008;
	if ( so_close(socks[0]) != E_OK ) return 5009;
	socks[0] = so_socket(AF_INET, SOCK_DGRAM, 0);
	if ( socks[0] < 0 ) return 5010;
	if ( so_socket(AF_INET, SOCK_DGRAM, 0) != EX_MFILE ) return 5011;

	if ( ts_rcv_msg(&msg, 60000) != E_OK ) return 5012;
	if ( msg.body[0] == 1 ) {
		if ( so_setlimit((INT)arg[2], (INT)arg[3]) != E_OK ) return 5013;
		s = so_socket(AF_INET, SOCK_DGRAM, 0);
		if ( s >= 0 ) (void)so_close(s);
		if ( s != E_LIMIT ) return 5014;
	}
	for ( i = 0; i < n; i++ ) {
		if ( so_close(socks[i]) != E_OK ) return 5015;
	}
	return 0;
}

LOCAL INT obptr( void )
{
	T_OBREF	r;
	T_OBCRE	c;
	T_OBNTF	req;
	TS_UUID	clk, ch, u;
	SZ	asz = 0;
	INT	cnt = 0, i;
	ID	kc, port;
	BOOL	fclk = FALSE;
	void	*ro = (void *)same;		/* the program's text: read only */

	if ( ob_lst_obj(OB_T_DEVICE, 0, NULL, list, LIST_MAX, &cnt) != E_OK ) return 600;
	for ( i = 0; i < cnt && i < LIST_MAX; i++ ) {
		if ( ob_ref_obj(&list[i], &r) == E_OK && r.sub == OB_S_CLOCK ) {
			clk = list[i];
			fclk = TRUE;
		}
	}
	if ( !fclk ) return 601;
	kc = ob_opn_obj(&clk, OB_OP_R);
	if ( kc <= 0 ) return 602;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) != E_OK ) return 603;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( port <= 0 ) return 604;

	/* what the kernel would read */
	if ( ob_opn_obj(KERNEL_PTR, OB_OP_R) != E_MACV ) return 610;
	if ( ob_ref_obj(KERNEL_PTR, &r) != E_MACV ) return 611;
	if ( ob_fnd_nam(KERNEL_PTR, &u) != E_MACV ) return 612;
	if ( ob_cre_obj(KERNEL_PTR, &u) != E_MACV ) return 613;
	c.name = KERNEL_PTR;
	if ( ob_cre_obj(&c, &u) != E_MACV ) return 614;
	c.name = NULL;
	c.json = KERNEL_PTR;
	c.jsonsz = 16;
	if ( ob_cre_obj(&c, &u) != E_MACV ) return 615;
	c.json = NULL;
	c.jsonsz = 0;
	c.prt = KERNEL_PTR;
	if ( ob_cre_obj(&c, &u) != E_MACV ) return 616;
	c.prt = NULL;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	if ( ob_ntf_evt(kc, OB_REC_ANY, KERNEL_PTR, port) != E_MACV ) return 617;
	if ( ob_set_atr(kc, KERNEL_PTR, 16) != E_MACV ) return 618;
	if ( ob_att_vol(KERNEL_PTR, 0) != E_MACV ) return 619;
	if ( ob_login(KERNEL_PTR, (CONST UB *)"x") != E_MACV ) return 620;
	if ( ob_login(&clk, KERNEL_PTR) != E_MACV ) return 621;
	if ( ob_wri_rec(port, 0, 0, KERNEL_PTR, 16, NULL) != E_MACV ) return 622;

	/* where the kernel would write: not the process's, or read only */
	if ( ob_ref_obj(&clk, KERNEL_PTR) != E_MACV ) return 630;
	if ( ob_ref_obj(&clk, ro) != E_MACV ) return 631;
	if ( ob_lst_obj(OB_T_DEVICE, 0, NULL, KERNEL_PTR, 4, &cnt) != E_MACV ) return 632;
	if ( ob_lst_obj(OB_T_DEVICE, 0, NULL, list, 4, ro) != E_MACV ) return 633;
	if ( ob_rea_rec(kc, 1, 0, KERNEL_PTR, 16, NULL) != E_MACV ) return 634;
	if ( ob_rea_rec(kc, 1, 0, atr, 16, KERNEL_PTR) != E_MACV ) return 635;
	if ( ob_get_atr(kc, ro, 64, &asz) != E_MACV ) return 636;
	if ( ob_get_crd(KERNEL_PTR) != E_MACV ) return 637;
	if ( ob_get_prt(&clk, ro, 64, NULL) != E_MACV ) return 638;
	if ( ob_map_rec(kc, 0, 0, KERNEL_PTR) != E_MACV ) return 639;
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, KERNEL_PTR) != E_MACV ) return 640;

	/* and the calls still work with pointers that are the process's */
	if ( ob_ref_obj(&clk, &r) != E_OK || r.sub != OB_S_CLOCK ) return 650;
	if ( ob_rea_rec(kc, 1, 0, atr, 16, &asz) != E_OK || asz <= 0 ) return 651;
	if ( ob_ntf_evt(kc, OB_REC_ANY, &req, port) <= 0 ) return 652;

	ob_cls_obj(kc);
	ob_cls_obj(port);
	if ( ob_del_obj(&ch) != E_OK ) return 653;
	return 0;
}

/* ---------------------------------------------------------------- large transfers */

LOCAL UB pattern( INT i, INT seed )
{
	return (UB)( i * 7 + ( i >> 9 ) + seed );
}

/* Moves n bytes in the pieces 'cut' gives (0 ends them), or in one */
LOCAL INT io_pieces( INT fd, UB *p, INT n, CONST INT *cut, BOOL wr )
{
	INT	done = 0, want, got;

	while ( done < n ) {
		want = ( cut != NULL && *cut > 0 ) ? *cut++ : n - done;
		if ( want > n - done ) want = n - done;
		got = wr ? fs_write(fd, p + done, want) : fs_read(fd, p + done, want);
		if ( got != want ) return -1;
		done += got;
	}
	return done;
}

LOCAL INT bigio( void )
{
	static CONST INT wcut[] = { 700, 65536, 3, 4096, 0 };
	static CONST INT rcut[] = { 1000, 70001, 512, 1, 0 };
	char	dir[32], f[48];
	UB	*src, *dst;
	T_FSTAT	st;
	INT	k, i, fd;

	memcpy(dir, &arg[1], 28);
	dir[28] = '\0';
	cat(f, dir, "/BIGIO.BIN");

	for ( k = 0; k < 2; k++ ) {
		/* k 0: both on a page; k 1: neither on a sector */
		src = wbuf + ( ( k == 0 ) ? 0 : 1 );
		dst = rbuf + ( ( k == 0 ) ? 0 : 3 );
		for ( i = 0; i < BIG_SZ; i++ ) {
			src[i] = pattern(i, k);
		}
		fd = fs_open(f, O_WRONLY | O_CREAT | O_TRUNC);
		if ( fd < 0 ) return 800 + k * 20;
		if ( io_pieces(fd, src, BIG_SZ, ( k == 0 ) ? NULL : wcut, TRUE) != BIG_SZ ) return 801 + k * 20;
		if ( fs_close(fd) != EX_OK ) return 802 + k * 20;
		if ( fs_stat(f, &st) != EX_OK || st.size != BIG_SZ ) return 803 + k * 20;

		fd = fs_open(f, O_RDONLY);
		if ( fd < 0 ) return 804 + k * 20;
		memset(dst, 0, BIG_SZ);
		if ( io_pieces(fd, dst, BIG_SZ, ( k == 0 ) ? NULL : rcut, FALSE) != BIG_SZ ) return 805 + k * 20;
		if ( fs_read(fd, dst, 16) != 0 ) return 806 + k * 20;
		for ( i = 0; i < BIG_SZ; i++ ) {
			if ( dst[i] != pattern(i, k) ) return 807 + k * 20;
		}

		/* from the middle: a sector boundary and not, into an odd place */
		memset(dst, 0, 20000);
		if ( fs_lseek(fd, 3 * 512, SEEK_SET_) != 3 * 512 ) return 808 + k * 20;
		if ( fs_read(fd, dst + 5, 16384) != 16384 ) return 809 + k * 20;
		for ( i = 0; i < 16384; i++ ) {
			if ( dst[5 + i] != pattern(3 * 512 + i, k) ) return 810 + k * 20;
		}
		if ( fs_lseek(fd, 12345, SEEK_SET_) != 12345 ) return 811 + k * 20;
		if ( fs_read(fd, dst, 9000) != 9000 ) return 812 + k * 20;
		for ( i = 0; i < 9000; i++ ) {
			if ( dst[i] != pattern(12345 + i, k) ) return 813 + k * 20;
		}
		if ( fs_close(fd) != EX_OK ) return 814 + k * 20;
	}
	if ( fs_unlink(f) != EX_OK ) return 850;
	return 0;
}

/* ---------------------------------------------------------------- ended in the middle */

/* The directory, or the store's path, the test hands over in arg[1..7] */
LOCAL void arg_path( char *d )
{
	memcpy(d, &arg[1], 28);
	d[28] = '\0';
}

LOCAL INT killio( void )
{
	char	dir[32], f[48], g[48];
	INT	fd, k;

	arg_path(dir);
	cat(f, dir, "/KILLIO.BIN");
	cat(g, dir, "/KILLIO.OLD");
	for ( k = 0; k < KILL_SZ; k++ ) {
		kbuf[k] = pattern(k, 9);
	}
	fd = fs_open(f, O_RDWR | O_CREAT | O_TRUNC);	/* ready */
	if ( fd < 0 ) return 1000;
	for ( k = 0; ; k++ ) {
		if ( fs_write(fd, kbuf, KILL_SZ) != KILL_SZ ) return 1001;
		if ( fs_write(fd, kbuf + 1, 777) != 777 ) return 1002;
		switch ( k % 4 ) {
		  case 1:			/* cut back into a cluster */
			if ( fs_ftruncate(fd, 5000) != EX_OK ) return 1003;
			if ( fs_lseek(fd, 0, SEEK_END_) != 5000 ) return 1004;
			break;
		  case 3:			/* away under another name, and made anew */
			if ( fs_close(fd) != EX_OK ) return 1005;
			if ( fs_rename(f, g) != EX_OK ) return 1006;
			fd = fs_open(f, O_RDWR | O_CREAT | O_TRUNC);
			if ( fd < 0 ) return 1007;
			if ( fs_unlink(g) != EX_OK ) return 1008;
			break;
		  default:
			break;
		}
	}
}

/* A new object on the store at the path in arg[1..7], and a record of it opened */
LOCAL INT ob_new( TS_UUID *u, ID *p_key, INT *p_rec )
{
	char	vol[32];
	T_OBCRE	c;

	arg_path(vol);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.vol = vol;
	if ( ob_cre_obj(&c, u) != E_OK ) return 1;
	*p_key = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( *p_key <= 0 ) return 2;
	if ( ob_apd_rec(*p_key, OB_RT_SYSDATA, 0, p_rec) != E_OK ) return 3;
	return 0;
}

LOCAL INT obbig( void )
{
	TS_UUID	u;
	UB	*src, *dst;
	SZ	asz;
	INT	k, i, rec = 0;
	ID	key = 0;

	if ( ob_new(&u, &key, &rec) != 0 ) return 1200;
	for ( k = 0; k < 2; k++ ) {
		/* k 0: both on a page; k 1: neither on a sector */
		src = wbuf + ( ( k == 0 ) ? 0 : 1 );
		dst = rbuf + ( ( k == 0 ) ? 0 : 3 );
		for ( i = 0; i < BIG_SZ; i++ ) {
			src[i] = pattern(i, k + 4);
		}
		asz = 0;
		if ( ob_wri_rec(key, rec, 0, src, BIG_SZ, &asz) != E_OK || asz != BIG_SZ ) return 1201 + k * 10;
		memset(dst, 0, BIG_SZ);
		asz = 0;
		if ( ob_rea_rec(key, rec, 0, dst, BIG_SZ, &asz) != E_OK || asz != BIG_SZ ) return 1202 + k * 10;
		for ( i = 0; i < BIG_SZ; i++ ) {
			if ( dst[i] != pattern(i, k + 4) ) return 1203 + k * 10;
		}
	}
	ob_cls_obj(key);
	if ( ob_del_obj(&u) != E_OK ) return 1250;
	return 0;
}

LOCAL INT killob( void )
{
	TS_UUID	u;
	SZ	asz;
	INT	k, rec = 0;
	ID	key = 0;

	for ( k = 0; k < BIG_SZ; k++ ) {
		wbuf[k] = pattern(k, 7);
	}
	if ( ob_new(&u, &key, &rec) != 0 ) return 1300;
	if ( fs_open(PROG, O_RDONLY) < 0 ) return 1301;		/* ready */
	for ( k = 0; ; k++ ) {
		asz = 0;
		if ( ob_wri_rec(key, rec, ( k % 3 ) * 1000, wbuf, BIG_SZ, &asz) != E_OK ) return 1302;
		if ( k % 5 == 4 && ob_trn_rec(key, rec, 3000) != E_OK ) return 1303;
		if ( ob_rea_rec(key, rec, 0, rbuf, BIG_SZ, &asz) != E_OK ) return 1304;
	}
}

/* ---------------------------------------------------------------- watching the devices */

LOCAL INT watch( void )
{
	CONST TS_UUID	devlist = OB_UUID_DEVLIST_INIT;
	T_OBREF		r;
	T_OBCRE		c;
	T_OBNTF		req;
	TS_UUID		ch, gone[8];
	SZ		asz = 0;
	INT		ngone = 0, t, i, fd;
	ID		key, port;

	if ( ob_ref_obj(&devlist, &r) != E_OK || r.sub != OB_S_DEVLIST ) return 900;
	key = ob_opn_obj(&devlist, OB_OP_R);
	if ( key <= 0 ) return 901;
	if ( ob_rea_rec(key, 0, 0, atr, sizeof(atr), &asz) != E_OK || !has(atr, asz, "<link id=") ) return 902;
	if ( ob_wri_rec(key, 0, 0, atr, 4, &asz) != E_OACV ) return 903;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) != E_OK ) return 904;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( port <= 0 ) return 905;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_ATTACH | OB_E_DETACH | OB_E_CHANGE;
	if ( ob_ntf_evt(key, OB_REC_ANY, &req, port) <= 0 ) return 906;

	fd = fs_open(PROG, O_RDONLY);		/* ready */
	if ( fd < 0 ) return 907;

	for ( t = 0; t < 400; t++ ) {		/* 20 seconds */
		while ( ob_rea_rec(port, 0, 0, &ntm, sizeof(ntm), &asz) == E_OK && asz == (SZ)sizeof(ntm) ) {
			if ( ntm.event == OB_E_DETACH && ngone < 8 ) {
				gone[ngone++] = ntm.uuid;
			}
			if ( ntm.event != OB_E_ATTACH ) continue;
			for ( i = 0; i < ngone; i++ ) {
				if ( same_uuid(&gone[i], &ntm.uuid) ) break;
			}
			if ( i < ngone && ob_ref_obj(&ntm.uuid, &r) == E_OK && r.sub == OB_S_DISK ) {
				fs_close(fd);
				ob_cls_obj(port);
				ob_cls_obj(key);
				if ( ob_del_obj(&ch) != E_OK ) return 908;
				return 0;
			}
		}
		tk_dly_tsk(50);
	}
	return ( ngone == 0 ) ? 910 : 911;
}

/* ---------------------------------------------------------------- tasks side by side */

#define PAR_N		4
#define PAR_BUSY_NS	300000000ULL	/* how long each keeps its processor */

LOCAL volatile UD	par_from[PAR_N], par_to[PAR_N];

/* Busy, without waiting or calling anything that waits, then says so */
LOCAL void par_task( INT stacd, void *exinf )
{
	INT	me = stacd & 0xFF;
	ID	sem = (ID)( stacd >> 8 );
	UD	t0 = 0, t = 0;

	(void)ts_get_mono(&t0);
	par_from[me] = t0;
	do {
		(void)ts_get_mono(&t);
	} while ( t - t0 < PAR_BUSY_NS );
	par_to[me] = t;
	(void)tk_sig_sem(sem, 1);
	tk_exd_tsk();
}

/*
 * Four tasks of the same priority. On one processor they cannot overlap:
 * a task is not preempted by another of its own priority, so each runs
 * to its end before the next starts. On several they run side by side,
 * and the moment the last of them started, the others still run.
 */
LOCAL INT parallel( void )
{
	T_CSEM	cs;
	T_CTSK	c;
	T_RTSK	rt;
	ID	sem, t;
	UD	last = 0;
	INT	i, n = 0;

	if ( tk_ref_tsk(TSK_SELF, &rt) != E_OK ) return 1;
	memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO;
	cs.maxsem = PAR_N;
	sem = tk_cre_sem(&cs);
	if ( sem <= 0 ) return 2;
	for ( i = 0; i < PAR_N; i++ ) {
		memset(&c, 0, sizeof(c));
		c.tskatr = TA_HLNG | TA_RNG3;
		c.task = (FP)par_task;
		c.itskpri = rt.tskbpri;
		c.stksz = 16 * 1024;
		t = tk_cre_tsk(&c);
		if ( t <= 0 ) return 3;
		if ( tk_sta_tsk(t, (INT)( ( sem << 8 ) | i )) != E_OK ) return 4;
	}
	for ( i = 0; i < PAR_N; i++ ) {
		if ( tk_wai_sem(sem, 1, 10000) != E_OK ) return 5;
	}
	for ( i = 0; i < PAR_N; i++ ) {
		if ( par_from[i] > last ) last = par_from[i];
	}
	for ( i = 0; i < PAR_N; i++ ) {
		if ( par_from[i] <= last && par_to[i] > last ) n++;
	}
	return 300 + n;
}

/* ---------------------------------------------------------------- objects of the core */

#define TK_SEM_ROOM	TS_PRC_SEM_MAX
#define TK_TSK_ROOM	TS_PRC_TSK_MAX

LOCAL volatile ER	sub_er[4];
LOCAL ID		main_tid;

/* A task of the process's own: signals the semaphore it was started with, and goes */
LOCAL void sub_signal( INT stacd, void *exinf )
{
	sub_er[0] = tk_sig_sem((ID)stacd, 1);
	tk_exd_tsk();
}

/* One that waits on its semaphore until it is ended */
LOCAL void sub_wait( INT stacd, void *exinf )
{
	(void)tk_wai_sem((ID)stacd, 1, TMO_FEVR);
	tk_exd_tsk();
}

/* One that tries to end the main task, and keeps what it was told */
LOCAL void sub_main( INT stacd, void *exinf )
{
	sub_er[1] = tk_ter_tsk(main_tid);
	sub_er[2] = tk_del_tsk(main_tid);
	sub_er[3] = tk_sta_tsk(main_tid, 0);
	(void)tk_sig_sem((ID)stacd, 1);
	tk_exd_tsk();
}

/* Asked at protection level 0: it runs at level 3 in this space all the same */
LOCAL ID new_task( void (*entry)( INT, void * ), PRI pri )
{
	T_CTSK	c;

	memset(&c, 0, sizeof(c));
	c.tskatr = TA_HLNG | TA_RNG0;
	c.task = (FP)entry;
	c.itskpri = pri;
	c.stksz = 16 * 1024;
	return tk_cre_tsk(&c);
}

LOCAL BOOL tsk_gone( ID tid )
{
	T_RTSK	r;
	INT	i;

	for ( i = 0; i < 200; i++ ) {
		if ( tk_ref_tsk(tid, &r) == E_NOEXS ) return TRUE;
		tk_dly_tsk(1);
	}
	return FALSE;
}

LOCAL BOOL tsk_waits( ID tid )
{
	T_RTSK	r;
	INT	i;

	for ( i = 0; i < 200; i++ ) {
		if ( tk_ref_tsk(tid, &r) == E_OK && r.tskstat == TTS_WAI ) return TRUE;
		tk_dly_tsk(1);
	}
	return FALSE;
}

LOCAL INT tkown( void )
{
	T_CSEM	cs;
	T_CFLG	cf;
	T_CMTX	cm;
	T_CMBF	cb;
	T_CMBX	cx;
	T_CCYC	cc;
	T_RSEM	rs;
	T_RTSK	rt;
	T_RMTX	rm;
	UINT	ptn = 0;
	UB	mb[64];
	INT	n;
	PRI	pri;
	ID	s, s2, f, m, b, t, w;
	ER	er;

	main_tid = tk_get_tid();
	if ( tk_ref_tsk(TSK_SELF, &rt) != E_OK ) return 1400;
	pri = rt.tskbpri;
	if ( tk_ref_tsk(TSK_SELF, KERNEL_PTR) != E_MACV ) return 1401;

	/* a semaphore */
	memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO;
	cs.isemcnt = 0;
	cs.maxsem = 4;
	s = tk_cre_sem(&cs);
	if ( s <= 0 ) return 1402;
	if ( tk_cre_sem(KERNEL_PTR) != E_MACV ) return 1403;
	if ( tk_sig_sem(s, 1) != E_OK || tk_wai_sem(s, 1, TMO_POL) != E_OK ) return 1404;
	if ( tk_wai_sem(s, 1, TMO_POL) != E_TMOUT ) return 1405;
	if ( tk_ref_sem(s, &rs) != E_OK || rs.semcnt != 0 ) return 1406;
	if ( tk_ref_sem(s, KERNEL_PTR) != E_MACV ) return 1407;

	/* an event flag */
	memset(&cf, 0, sizeof(cf));
	cf.flgatr = TA_TFIFO | TA_WMUL;
	f = tk_cre_flg(&cf);
	if ( f <= 0 ) return 1410;
	if ( tk_set_flg(f, 5) != E_OK || tk_wai_flg(f, 1, TWF_ORW, &ptn, TMO_POL) != E_OK
	  || ptn != 5 ) return 1411;
	if ( tk_wai_flg(f, 1, TWF_ORW, KERNEL_PTR, TMO_POL) != E_MACV ) return 1412;
	if ( tk_clr_flg(f, 0) != E_OK || tk_wai_flg(f, 1, TWF_ORW, &ptn, TMO_POL) != E_TMOUT ) return 1413;

	/* a mutex; a ceiling above the process is not to be had */
	memset(&cm, 0, sizeof(cm));
	cm.mtxatr = TA_INHERIT;
	m = tk_cre_mtx(&cm);
	if ( m <= 0 ) return 1420;
	if ( tk_loc_mtx(m, TMO_POL) != E_OK || tk_unl_mtx(m) != E_OK ) return 1421;
	if ( tk_ref_mtx(m, &rm) != E_OK || rm.htsk != 0 ) return 1422;
	cm.mtxatr = TA_CEILING;
	cm.ceilpri = 1;
	if ( pri > 1 && tk_cre_mtx(&cm) != E_PAR ) return 1423;

	/* a message buffer, the kernel's memory and no other */
	memset(&cb, 0, sizeof(cb));
	cb.mbfatr = TA_TFIFO;
	cb.bufsz = 256;
	cb.maxmsz = 64;
	b = tk_cre_mbf(&cb);
	if ( b <= 0 ) return 1430;
	if ( tk_snd_mbf(b, "hello", 5, TMO_POL) != E_OK ) return 1431;
	if ( tk_rcv_mbf(b, mb, TMO_POL) != 5 || mb[0] != 'h' || mb[4] != 'o' ) return 1432;
	if ( tk_snd_mbf(b, KERNEL_PTR, 5, TMO_POL) != E_MACV ) return 1433;
	cb.mbfatr = TA_TFIFO | TA_USERBUF;
	cb.bufptr = mb;
	if ( tk_cre_mbf(&cb) != E_RSATR ) return 1434;

	/* what a process has none of */
	memset(&cx, 0, sizeof(cx));
	memset(&cc, 0, sizeof(cc));
	if ( tk_cre_mbx(&cx) != E_NOSPT ) return 1440;
	if ( tk_cre_cyc(&cc) != E_NOSPT ) return 1441;
	if ( tk_dis_dsp() != E_NOSPT ) return 1442;

	/* a task of its own runs in this space and goes by itself */
	t = new_task(sub_signal, pri);
	if ( t <= 0 ) return 1450;
	if ( tk_sta_tsk(t, s) != E_OK || tk_wai_sem(s, 1, 2000) != E_OK || sub_er[0] != E_OK ) return 1451;
	if ( !tsk_gone(t) ) return 1452;
	if ( pri > 1 && new_task(sub_signal, pri - 1) != E_PAR ) return 1453;

	/* the main task is not another task's to end */
	t = new_task(sub_main, pri);
	if ( t <= 0 || tk_sta_tsk(t, s) != E_OK || tk_wai_sem(s, 1, 2000) != E_OK ) return 1454;
	if ( sub_er[1] != E_OACV || sub_er[2] != E_OACV || sub_er[3] != E_OACV ) return 1455;
	if ( !tsk_gone(t) ) return 1456;

	/* a task of its own that waits may be ended, held and let go */
	s2 = tk_cre_sem(&cs);
	w = new_task(sub_wait, pri);
	if ( s2 <= 0 || w <= 0 || tk_sta_tsk(w, s2) != E_OK || !tsk_waits(w) ) return 1460;
	if ( tk_ter_tsk(w) != E_OK || tk_del_tsk(w) != E_OK ) return 1461;
	w = new_task(sub_wait, pri);
	if ( w <= 0 || tk_sta_tsk(w, s2) != E_OK || !tsk_waits(w) ) return 1462;
	if ( tk_sus_tsk(w) != E_OK || tk_ref_tsk(w, &rt) != E_OK || rt.tskstat != TTS_WAS ) return 1463;
	if ( tk_rsm_tsk(w) != E_OK || tk_ref_tsk(w, &rt) != E_OK || rt.tskstat != TTS_WAI ) return 1464;

	/* room for so many of each; w stays, waiting */
	for ( n = 0, er = E_OK; n < TK_SEM_ROOM + 8; n++ ) {
		er = tk_cre_sem(&cs);
		if ( er <= 0 ) break;
	}
	if ( er != E_LIMIT || n + 2 != TK_SEM_ROOM ) return 1470;
	for ( n = 0, er = E_OK; n < TK_TSK_ROOM + 8; n++ ) {
		er = new_task(sub_wait, pri);
		if ( er <= 0 ) break;
	}
	if ( er != E_LIMIT || n + 2 != TK_TSK_ROOM ) return 1471;

	/* ended as the test says, holding all of it and the mutex */
	if ( tk_loc_mtx(m, TMO_POL) != E_OK ) return 1480;
	if ( ts_rcv_msg(&msg, 20000) != E_OK ) return 1481;
	if ( msg.body[0] == 1 ) {
		*(volatile UINT *)0 = 1;		/* a fault ends it here */
	}
	if ( msg.body[0] == 2 ) {
		(void)ts_rcv_msg(&msg, 20000);		/* the test ends it meanwhile */
		return 1482;
	}
	return 0;
}

/* The files written by a task of the process's own; a step that went wrong ends the process */
LOCAL void sub_killio( INT stacd, void *exinf )
{
	ts_ext_prc(killio());
}

LOCAL INT killsub( void )
{
	T_RTSK	rt;
	ID	t;

	if ( tk_ref_tsk(TSK_SELF, &rt) != E_OK ) return 1700;
	t = new_task(sub_killio, rt.tskbpri);
	if ( t <= 0 || tk_sta_tsk(t, 0) != E_OK ) return 1701;
	(void)tk_slp_tsk(TMO_FEVR);
	return 1702;
}

/*
 * A page the kernel is to write that goes while it waits: the main task
 * waits for a message into a record of memory mapped into the process,
 * made sure of when the call began; another task takes the record off
 * the process and sends the message. The kernel meets the address
 * gone as it hands the message over.
 */
LOCAL ID	kf_key;
LOCAL INT	kf_rec;
LOCAL T_TSMSG	kf_msg;

LOCAL void kf_unmap( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	tk_dly_tsk(200);
	(void)ob_unm_rec(kf_key, kf_rec, 0);
	memset(&kf_msg, 0, sizeof(kf_msg));
	kf_msg.type = 1;
	kf_msg.size = 1;
	(void)ts_snd_msg(ts_get_pid(), &kf_msg, 1000);
	tk_exd_tsk();
}

LOCAL INT kfault( void )
{
	T_OBCRE	c;
	T_OBMAP	m;
	T_RTSK	rt;
	TS_UUID	u;
	INT	rec = -1;
	ID	t;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.flags = OB_F_GLOBAL;			/* the test takes it away by its name */
	c.name = (CONST UB *)"ktkfault";
	if ( ob_cre_obj(&c, &u) != E_OK ) return 1101;
	kf_key = ob_opn_obj(&u, OB_OP_R | OB_OP_W);
	if ( kf_key <= 0 ) return 1102;
	if ( ob_apd_rec(kf_key, OB_RT_SYSDATA, 0, &rec) != E_OK ) return 1103;
	memset(&m, 0, sizeof(m));
	m.flags = OB_M_WRITE;
	m.size = sizeof(T_TSMSG);
	kf_rec = rec;
	if ( ob_map_rec(kf_key, rec, 0, &m) != E_OK || m.addr == NULL ) return 1104;
	if ( tk_ref_tsk(TSK_SELF, &rt) != E_OK ) return 1105;
	t = new_task(kf_unmap, rt.tskbpri);
	if ( t <= 0 || tk_sta_tsk(t, 0) != E_OK ) return 1106;
	(void)ts_rcv_msg((T_TSMSG *)m.addr, 5000);	/* the process ends as it returns */
	return 1107;
}

LOCAL INT tkhold( void )
{
	T_CSEM	cs;
	T_RSEM	rs;
	INT	got = 0;
	ID	s;

	memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO;
	cs.maxsem = 4;
	s = tk_cre_sem(&cs);
	if ( s <= 0 ) return 1500;
	for ( ;; ) {
		if ( ts_rcv_msg(&msg, 30000) != E_OK ) return 1501;
		if ( msg.type == 2 ) break;
		got++;
	}
	if ( tk_ref_sem(s, &rs) != E_OK || rs.semcnt != 0 ) return 1502;
	return ( got == 1 ) ? 0 : 1510 + got;
}

/* Whether proc's table (OB_PRC_TABLE) has a line for pid: 1 yes, 0 no, -1 not read */
LOCAL INT table_has( ID pid )
{
	static UB	t[16384];
	CONST TS_UUID	proc = OB_UUID_PROC_INIT;
	SZ		asz = 0;
	INT		i, v;
	ID		key = ob_opn_obj(&proc, OB_OP_READ);

	if ( key <= 0 ) return -1;
	if ( ob_rea_rec(key, OB_PRC_TABLE, 0, t, sizeof(t) - 1, &asz) != E_OK ) {
		ob_cls_obj(key);
		return -1;
	}
	ob_cls_obj(key);
	t[asz] = 0;
	for ( i = 0; i < (INT)asz; ) {
		for ( v = 0; t[i] >= '0' && t[i] <= '9'; i++ ) v = v * 10 + ( t[i] - '0' );
		if ( v == (INT)pid && t[i] == '\t' ) return 1;
		while ( i < (INT)asz && t[i] != '\n' ) i++;
		i++;
	}
	return 0;
}

/* The process object of pid, as proc links to it by its number */
LOCAL ER proc_link( ID pid, TS_UUID *u )
{
	CONST TS_UUID	proc = OB_UUID_PROC_INIT;
	UB		name[16], r[16];
	INT		n = 0, k = 0;

	do {
		r[n++] = (UB)( '0' + pid % 10 );
		pid /= 10;
	} while ( pid > 0 );
	while ( n > 0 ) name[k++] = r[--n];
	name[k] = 0;
	return ob_fnd_lnk(&proc, name, u);
}

LOCAL INT tkatk( void )
{
	CONST TS_UUID	clock = OB_UUID_CLOCK_INIT;
	TS_UUID		u, pu;
	T_PSXREF	px;
	ID		pids[256];
	T_RTSK		rt;
	T_RSEM		rs;
	T_RPRC		rp;
	T_PSTS		ps;
	UINT		id[5];
	INT		k;
	ID		key, k2, s;

	memcpy(&u, &arg[1], sizeof(u));
	if ( ts_rcv_msg(&msg, 20000) != E_OK || msg.size < (SZ)sizeof(id) ) return 1600;
	memcpy(id, msg.body, sizeof(id));

	/* the other process's main task */
	if ( tk_ter_tsk(id[1]) != E_ID ) return 1601;
	if ( tk_del_tsk(id[1]) != E_ID ) return 1602;
	if ( tk_sus_tsk(id[1]) != E_ID ) return 1603;
	if ( tk_chg_pri(id[1], TPRI_INI) != E_ID ) return 1604;
	if ( tk_rel_wai(id[1]) != E_ID ) return 1605;
	if ( tk_wup_tsk(id[1]) != E_ID ) return 1606;
	if ( tk_ref_tsk(id[1], &rt) != E_ID ) return 1607;
	if ( tk_rsm_tsk(id[1]) != E_ID ) return 1608;
	if ( tk_sta_tsk(id[1], 0) != E_ID ) return 1609;

	/* its semaphore, and one of the kernel's */
	for ( k = 0; k < 2; k++ ) {
		s = (ID)id[2 + k];
		if ( tk_sig_sem(s, 1) != E_ID ) return 1610 + k * 10;
		if ( tk_del_sem(s) != E_ID ) return 1611 + k * 10;
		if ( tk_wai_sem(s, 1, TMO_POL) != E_ID ) return 1612 + k * 10;
		if ( tk_ref_sem(s, &rs) != E_ID ) return 1613 + k * 10;
	}

	/* an administrator by its parent: it may end a process, look at one, send to one */
	if ( ts_ref_prc(id[0], &rp) != E_OK || rp.maintsk != (ID)id[1] ) return 1630;
	memset(&msg, 0, sizeof(msg));
	msg.type = 1;
	if ( ts_snd_msg(id[0], &msg, TMO_POL) != E_OK ) return 1631;
	if ( ts_ter_prc(id[4], -9) != E_OK ) return 1632;
	if ( ts_wai_prc(id[0], &ps, TMO_POL) != E_OACV ) return 1633;	/* not its child */
	if ( table_has(id[0]) != 1 ) return 1634;			/* proc lists it */
	if ( proc_link(id[0], &pu) != E_OK ) return 1635;
	key = ob_opn_obj(&pu, OB_OP_ATRRD);
	if ( key <= 0 ) return 1636;
	(void)ob_cls_obj(key);

	/* a user who is not an administrator */
	if ( ob_login(&u, (CONST UB *)"ktest-pw") != E_OK ) return 1640;
	/* another user's process is not there for it (design 8.5), whatever is asked of it */
	if ( ts_ter_prc(id[0], -9) != E_NOEXS ) return 1641;
	if ( ts_snd_msg(id[0], &msg, TMO_POL) != E_NOEXS ) return 1642;
	if ( ts_ref_prc(id[0], &rp) != E_NOEXS ) return 1643;
	if ( ts_wai_prc(id[0], &ps, TMO_POL) != E_NOEXS ) return 1644;
	if ( ts_ref_psx(id[0], &px) != E_NOEXS ) return 1650;
	if ( ts_get_pgid(id[0]) != E_NOEXS || ts_get_sid(id[0]) != E_NOEXS ) return 1651;
	k = ts_lst_prc(pids, 256);
	if ( k <= 0 ) return 1652;
	while ( k > 0 && pids[k - 1] != (ID)id[0] ) k--;
	if ( k > 0 ) return 1653;					/* not listed */
	if ( table_has(id[0]) != 0 || table_has(ts_get_pid()) != 1 ) return 1654;
	if ( proc_link(id[0], &u) != E_NOEXS ) return 1655;		/* nor linked */
	if ( ob_opn_obj(&pu, OB_OP_ATRRD) != E_NOEXS ) return 1656;	/* nor found by its UUID */
	if ( ob_acc_obj(&pu, OB_OP_ATRRD) != E_NOEXS ) return 1657;
	if ( ob_del_obj(&pu) != E_NOEXS ) return 1658;
	key = ob_opn_obj(&clock, OB_OP_READ);
	if ( key <= 0 ) return 1645;
	if ( ob_dup_key(key, OB_OP_READ, id[0]) != E_NOEXS ) return 1646;
	k2 = ob_dup_key(key, OB_OP_READ, ts_get_pid());
	if ( k2 <= 0 ) return 1647;
	(void)ob_cls_obj(k2);
	(void)ob_cls_obj(key);
	if ( tk_ter_tsk(id[1]) != E_ID ) return 1648;
	return 0;
}

LOCAL UD	drop_b[( OB_DROP_SIZE(4) + 7 ) / 8];	/* a drop of the one link the test lets go, and room */
#define drop	( *(T_OBDROP *)drop_b )

/* The next drop on the window, read from its record; FALSE none within 10 s */
LOCAL BOOL next_drop( ID port, ID kw )
{
	SZ	asz = 0;
	INT	t;

	for ( t = 0; t < 200; t++ ) {
		while ( ob_rea_rec(port, 0, 0, &ntm, sizeof(ntm), &asz) == E_OK && asz == (SZ)sizeof(ntm) ) {
			if ( ntm.event != OB_E_DROP ) continue;
			memset(drop_b, 0, sizeof(drop_b));
			return (BOOL)( ob_rea_rec(kw, OB_WR_DROP, 0, drop_b, sizeof(drop_b), &asz) == E_OK
				       && drop.n == 1 );
		}
		tk_dly_tsk(50);
	}
	return FALSE;
}

LOCAL ER drop_reply( ID kw, UINT answer )
{
	T_OBDRANS	a;
	SZ		asz = 0;

	memset(&a, 0, sizeof(a));
	a.seq = drop.seq;
	a.answer = answer;
	return ob_wri_rec(kw, OB_WR_DROP, 0, &a, sizeof(a), &asz);
}

LOCAL INT dropped( void )
{
	CONST char	*j = "{\"rect\":[40,40,240,160],\"attr\":7}";
	static CONST char rj[] = "{\"name\":\"ktdrop refused\"}";
	T_OBCRE		c;
	T_OBNTF		req;
	static UD	p_b[( OB_PRT_SIZE(16, 16) + 7 ) / 8];	/* a protection and room for its entries */
	T_OBPRT		*p = (T_OBPRT *)p_b;
	TS_UUID		me, win, ch, t;
	UB		b[8];
	SZ		asz = 0;
	ID		kw, port, k;

	memcpy(&me, &arg[1], sizeof(me));
	if ( ob_login(&me, (CONST UB *)"ktest-pw") != E_OK ) return 1800;

	/* a window of its own that takes drops */
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktdrop";
	c.json = (CONST UB *)j;
	for ( c.jsonsz = 0; j[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return 1801;
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_W);
	if ( kw <= 0 ) return 1802;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) != E_OK ) return 1803;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( port <= 0 ) return 1804;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_DROP;
	if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 1805;

	/* the first drop: what the one who dropped it may do, until refused */
	if ( !next_drop(port, kw) ) return 1806;
	t = drop.v[0].target;
	if ( ( drop.v[0].ops & ( OB_OP_R | OB_OP_WRITE ) ) != ( OB_OP_R | OB_OP_WRITE ) ) return 1807;
	if ( ( drop.v[0].ops & ( OB_OP_DELETE | OB_OP_PROT | OB_OP_EXEC ) ) != 0 ) return 1808;
	k = ob_opn_obj(&t, OB_OP_R | OB_OP_WRITE);
	if ( k <= 0 ) return 1809;
	(void)ob_cls_obj(k);
	if ( drop_reply(kw, OB_DR_REFUSE) != E_OK ) return 1810;
	if ( ob_opn_obj(&t, OB_OP_R) != E_OACV ) return 1811;	/* its own rights give nothing */
	/* the test drops the second only after this: its grant would open it again */
	if ( ob_set_atr(kw, (CONST UB *)rj, (SZ)sizeof(rj) - 1) != E_OK ) return 1825;

	/* the second: taken, read and written, but not deleted nor its protection changed */
	if ( !next_drop(port, kw) || !same_uuid(&drop.v[0].target, &t) ) return 1812;
	k = ob_opn_obj(&t, OB_OP_R | OB_OP_WRITE);
	if ( k <= 0 ) return 1813;
	if ( ob_rea_rec(k, 0, 0, b, 6, &asz) != E_OK || asz != 6 || !same(b, "secret") ) return 1814;
	if ( ob_opn_obj(&t, OB_OP_DELETE) != E_OACV ) return 1815;
	if ( ob_opn_obj(&t, OB_OP_PROT) != E_OACV ) return 1816;
	if ( ob_del_obj(&t) != E_OACV ) return 1817;
	if ( ob_get_prt(&t, p, sizeof(p_b), NULL) != E_OK ) return 1818;
	p->mode = 0666;
	if ( ob_set_prt(&t, p) != E_OACV ) return 1819;
	if ( drop_reply(kw, OB_DR_ACCEPT) != E_OK ) return 1820;
	if ( ob_wri_rec(k, 0, 0, "opened", 6, &asz) != E_OK ) return 1821;	/* the test waits for this */
	(void)ob_cls_obj(k);

	/* taken, it stays granted as long as the process runs */
	if ( ts_rcv_msg(&msg, 20000) != E_OK ) return 1822;
	k = ob_opn_obj(&t, OB_OP_R);
	if ( k <= 0 ) return 1823;
	(void)ob_cls_obj(k);
	(void)ob_cls_obj(kw);
	if ( ob_del_obj(&win) != E_OK ) return 1824;
	(void)ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	return 0;
}

/* A request to the desktop, the answer waited for */
LOCAL ER ask_dt( T_DTREQ *rq, UINT seq )
{
	static T_DTANS	an;
	T_OBCRE		c;
	TS_UUID		d, reply;
	SZ		asz = 0;
	ID		k, ka;
	ER		er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) != E_OK ) return E_NOEXS;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) != E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	if ( ka <= 0 ) return ka;
	rq->seq = seq;
	rq->reply = reply;
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, rq, sizeof(*rq), &asz) : (ER)k;
	if ( k > 0 ) (void)ob_cls_obj(k);
	if ( er >= E_OK ) {
		er = ob_rea_tmo(ka, 0, 0, &an, sizeof(an), &asz, 20000);
		if ( er >= E_OK ) er = an.er;
	}
	(void)ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/*
 * A link carried to a figure's window and asked placed, for each object
 * the test sends while the hand is down: the first one this user may not
 * read, the second one it may. The window is its program's, and no window
 * of the desktop's takes links, so the carry goes to another program's
 * window (DT_F_TO_PROG).
 */
LOCAL INT placed( void )
{
	static T_DTREQ	rq;
	TS_UUID		me;
	INT		i;

	memcpy(&me, &arg[1], sizeof(me));
	if ( ob_login(&me, (CONST UB *)"ktest-pw") != E_OK ) return 4100;
	for ( i = 0; i < 2; i++ ) {
		UINT	seq = 10 + (UINT)i;
		ER	er;

		if ( ts_rcv_msg(&msg, 30000) != E_OK ) return 4101 + i;
		memset(&rq, 0, sizeof(rq));
		rq.req = DT_RQ_CARRY;
		rq.flags = DT_F_TO_PROG;
		rq.recno = -1;
		rq.look.w = 100;
		rq.look.h = 20;
		rq.look.frcol = rq.look.chcol = rq.look.tbcol = rq.look.bgcol = 0xFFFFFFFFU;
		if ( ask_dt(&rq, seq) != E_OK ) return 4103 + i;
		memset(&rq, 0, sizeof(rq));
		rq.req = DT_RQ_PLACE;
		memcpy(&rq.target, msg.body, sizeof(rq.target));
		rq.recno = -1;
		rq.look.w = 100;
		rq.look.h = 20;
		rq.look.frcol = rq.look.chcol = rq.look.tbcol = rq.look.bgcol = 0xFFFFFFFFU;
		rq.carry = seq;
		er = ask_dt(&rq, seq + 100);
		if ( er != ( ( i == 0 ) ? E_OACV : E_OK ) ) return 4105 + i;
	}
	return 0;
}

/* A window of the process's named "ktkill", its key, and its drawing environment */
LOCAL INT kill_window( ID *p_kw )
{
	CONST char	*j = "{\"rect\":[300,200,560,380],\"attr\":7}";
	T_OBCRE		c;
	TS_UUID		win;
	ID		kw;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktkill";
	c.json = (CONST UB *)j;
	for ( c.jsonsz = 0; j[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return -1;
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_W);
	if ( kw <= 0 ) return -2;
	*p_kw = kw;
	return wm_obj_gid(kw);
}

/* It is ready: a semaphore of its own the test counts */
LOCAL BOOL ready( void )
{
	T_CSEM	cs;

	memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO;
	cs.isemcnt = 0;
	cs.maxsem = 1;
	return (BOOL)( tk_cre_sem(&cs) > 0 );
}

LOCAL CONST char	kill_fig[] =
	"<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
	"<rect left=\"4\" top=\"4\" right=\"120\" bottom=\"60\" fillColor=\"#80a0ff\" strokeColor=\"#000000\"/>"
	"<ellipse left=\"20\" top=\"20\" right=\"200\" bottom=\"140\" fillColor=\"#ff8080\" strokeColor=\"#000000\"/>"
	"<polygon points=\"10,150 100,90 190,150 150,170 50,170\" fillColor=\"#80ff80\" strokeColor=\"#000000\"/>"
	"</figure></tad>";

/* Drawing without end, every kind of drawing a process may do; the test ends it */
LOCAL INT killdraw( void )
{
	T_DPRECT	r;
	UINT		n = 0;
	INT		gid, len;
	ID		kw = 0;

	gid = kill_window(&kw);
	if ( gid < 0 ) return 1900 - gid;
	for ( len = 0; kill_fig[len] != '\0'; len++ ) ;
	if ( !ready() ) return 1903;
	for ( ;; n++ ) {
		r.left = (INT)( n % 40 );
		r.top = (INT)( n % 30 );
		r.right = r.left + 200;
		r.bottom = r.top + 140;
		(void)dp_fill_rect(gid, &r, 0x00FFFFFF ^ ( n * 0x010305 ));
		(void)dp_line(gid, 0, 0, 250, (INT)( n % 170 ), 0x000000);
		(void)dp_text(gid, 8, 150, (CONST UB *)"描画を止める試験 ABC", n * 0x030201, 14 + (INT)( n % 10 ));
		r.left = 0;
		r.top = 0;
		r.right = 250;
		r.bottom = 170;
		if ( dp_draw_tad(gid, &r, (INT)( n % 20 ), 0, (CONST UB *)kill_fig, len) < E_OK ) return 1904;
		(void)wm_obj_flush(kw, NULL);
	}
	return 0;
}

/* A menu shown on its window and waited for, with nobody to answer it; the test ends it */
LOCAL INT killmenu( void )
{
	T_DPRECT	r;
	T_MNSEL		sel;
	TS_UUID		def;
	INT		gid;
	ID		kw = 0, mid;

	memcpy(&def, &arg[1], sizeof(def));
	gid = kill_window(&kw);
	if ( gid < 0 ) return 2000 - gid;
	r.left = 0;
	r.top = 0;
	r.right = 250;
	r.bottom = 170;
	if ( dp_fill_rect(gid, &r, 0x00C0E0FF) != E_OK ) return 2003;
	if ( wm_obj_flush(kw, NULL) != E_OK ) return 2004;
	if ( mn_cre_men(&def, &mid) != E_OK ) return 2005;
	if ( !ready() ) return 2006;
	for ( ;; ) {
		(void)mn_pop_men(mid, kw, 20, 20, 0, &sel);
	}
	return 0;
}

#define UNMAPPED	((void *)0x0000200000000000UL)	/* in its half, but not mapped */

/*
 * A window ("ktkill") and a sub window of it ("ktsub"), and then a fault:
 * a write where nothing is mapped. The process never closes them.
 */
LOCAL INT killwin( void )
{
	static CONST char	hex[] = "0123456789abcdef";
	static CONST char	head[] = "{\"rect\":[320,160,600,200],\"attr\":1,\"sub\":\"";
	char			j[sizeof(head) + TS_UUID_STRLEN + 4];
	T_OBCRE			c;
	TS_UUID			win, sub;
	INT			n, i;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktkill";
	c.json = (CONST UB *)"{\"rect\":[300,220,560,380],\"attr\":7}";
	for ( c.jsonsz = 0; c.json[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return 2400;

	/* the sub window names its window by UUID, 8-4-4-4-12 */
	for ( n = 0; head[n] != '\0'; n++ ) j[n] = head[n];
	for ( i = 0; i < 16; i++ ) {
		if ( i == 4 || i == 6 || i == 8 || i == 10 ) j[n++] = '-';
		j[n++] = hex[win.b[i] >> 4];
		j[n++] = hex[win.b[i] & 0x0F];
	}
	j[n++] = '"';
	j[n++] = '}';
	j[n] = '\0';
	c.name = (CONST UB *)"ktsub";
	c.json = (CONST UB *)j;
	c.jsonsz = (SZ)n;
	if ( ob_cre_obj(&c, &sub) != E_OK ) return 2401;
	if ( !ready() ) return 2402;
	tk_dly_tsk(300);
	*(volatile UW *)UNMAPPED = 1;		/* the fault that ends it */
	return 2403;
}

/* A window of its own, and a wait without end in it: Shift+Pause ends it */
LOCAL INT pausewin( void )
{
	CONST char	*j = "{\"rect\":[320,240,620,420],\"attr\":7}";
	T_OBCRE		c;
	TS_UUID		win;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktpause";
	c.json = (CONST UB *)j;
	for ( c.jsonsz = 0; j[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return 2500;
	if ( !ready() ) return 2501;
	for ( ;; ) {
		(void)tk_slp_tsk(TMO_FEVR);
	}
	return 2502;
}

/* Every pixel of a surface one colour */
LOCAL void surf_fill( CONST T_WMSURF *s, UW colour )
{
	INT	x, y;

	for ( y = 0; y < s->height; y++ ) {
		UW	*row = (UW *)( (UB *)s->addr + (SZ)y * s->pitch );

		for ( x = 0; x < s->width; x++ ) row[x] = colour;
	}
}

LOCAL INT surf( void )
{
	CONST char	*j = "{\"rect\":[300,200,560,380],\"attr\":7}";
	T_WMSURF	s, s2;
	T_DPRECT	r;
	T_OBCRE		c;
	TS_UUID		win;
	UINT		n = 0;
	ID		kw;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktsurf";
	c.json = (CONST UB *)j;
	for ( c.jsonsz = 0; j[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return 2900;
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_W);
	if ( kw <= 0 ) return 2901;
	if ( wm_obj_surf(kw, &s) != E_OK ) return 2902;
	if ( s.addr == NULL || s.width <= 0 || s.height <= 0 || s.pitch != s.width * 4 ) return 2903;
	surf_fill(&s, 0x0000C0);
	r.left = 0;
	r.top = 0;
	r.right = s.width;
	r.bottom = s.height;
	if ( wm_obj_put(kw, &r, 1) != E_OK ) return 2904;
	if ( wm_obj_surf(kw, &s2) != E_OK || s2.addr != s.addr || s2.serial != s.serial ) return 2905;
	if ( wm_obj_put(kw, &r, 0) != E_PAR || wm_obj_put(kw, &r, WM_PUT_MAX + 1) != E_PAR ) return 2906;
	if ( wm_obj_put(kw, KERNEL_PTR, 1) != E_MACV ) return 2907;
	if ( wm_obj_surf(kw, KERNEL_PTR) != E_MACV ) return 2908;
	if ( wm_obj_surf(kw, (T_WMSURF *)(void *)same) != E_MACV ) return 2909;	/* read only */
	if ( !ready() ) return 2910;
	for ( ;; ) {
		if ( ts_rcv_msg(&msg, 20000) != E_OK ) return 2911;
		switch ( msg.type ) {
		case 1:
			surf_fill(&s, 0xC00000);
			if ( wm_obj_put(kw, &r, 1) != E_OK ) return 2912;
			if ( wm_obj_surf(kw, &s2) != E_OK ) return 2913;
			if ( s2.addr == s.addr || s2.serial == s.serial || s2.width <= s.width
			  || s2.height <= s.height ) return 2914;
			surf_fill(&s, 0x123456);
			s = s2;
			surf_fill(&s, 0x00C000);
			r.right = s.width;
			r.bottom = s.height;
			if ( wm_obj_put(kw, &r, 1) != E_OK ) return 2915;
			if ( !ready() ) return 2916;
			break;
		case 2:
			surf_fill(&s, 0x654321);
			if ( wm_obj_put(kw, &r, 1) >= E_OK ) return 2917;
			if ( wm_obj_surf(kw, &s2) >= E_OK ) return 2918;
			return 0;
		case 3:
			for ( ;; n++ ) {
				surf_fill(&s, 0x010203 * n);
				(void)wm_obj_put(kw, &r, 1);
			}
		default:
			return 2919;
		}
	}
}

/* The exceptions the desktop tells of (design 5.5): the address and the three kinds */
#define FAULT_VA	0x0000200000001230UL

LOCAL INT faults( void )
{
	if ( arg[2] > 0 ) tk_dly_tsk(arg[2]);
	switch ( arg[1] ) {
	case 0:
		*(volatile UW *)FAULT_VA = 1;			/* データアボート */
		break;
	case 1:
#if defined(__x86_64__)
		__asm__ volatile ( "ud2" );			/* 未定義命令 */
#else
		__asm__ volatile ( "udf #0" );			/* 未定義命令 */
#endif
		break;
	case 2:
		( (void (*)( void ))( FAULT_VA & ~3UL ) )();	/* 命令アボート */
		break;
	default:
		return 2601;
	}
	return 2600;
}

LOCAL volatile INT	flt_seen;
LOCAL volatile UD	flt_far;
LOCAL volatile INT	flt_odd;		/* pictures not at the alignment of T_TSFLT */
#if defined(__x86_64__)
LOCAL volatile UD	flt_skip;		/* bytes of the instruction that faults */
#endif

/* The entry for faults: past the access, after spoiling FP/SIMD registers the kernel puts back */
LOCAL void flt_take( T_TSFLT *c )
{
	flt_seen++;
	flt_far = c->far;
	if ( ( (UD)c & ( __alignof__(T_TSFLT) - 1 ) ) != 0 ) flt_odd++;
#if defined(__x86_64__)
	c->pc += flt_skip;
	__asm__ volatile ( "pxor %xmm8, %xmm8\n\tpxor %xmm0, %xmm0" );	/* (the program keeps nothing in them) */
#else
	c->pc += 4;
	__asm__ volatile ( "movi v8.2d, #0\n\tmovi v0.2d, #0" ::: "v0", "v8" );
#endif
	(void)ts_flt_ret(c);
	for ( ;; ) ;
}

LOCAL INT fltback( void )
{
	UD	d8 = 0;

	if ( ts_def_flt(flt_take) != E_OK ) return 3600;
#if defined(__x86_64__)
	/* the accesses in instructions of a known length: movl $1, (%rax) and movl (%rax), %ecx */
	__asm__ volatile ( "movq %0, %%xmm8" :: "r"(0x4045000000000000ULL) );	/* 42.0 */
	flt_skip = 6;
	__asm__ volatile ( "movl $1, (%0)" :: "a"(FAULT_VA) : "memory" );
	__asm__ volatile ( "movq %%xmm8, %0" : "=r"(d8) );
#else
	__asm__ volatile ( "fmov d8, %0" :: "r"(0x4045000000000000ULL) : "v8" );	/* 42.0 */
	*(volatile UW *)FAULT_VA = 1;
	__asm__ volatile ( "fmov %0, d8" : "=r"(d8) );
#endif
	if ( flt_seen != 1 ) return 3601;
	if ( flt_far != FAULT_VA ) return 3602;
	if ( d8 != 0x4045000000000000ULL ) return 3603;
#if defined(__x86_64__)
	flt_skip = 2;
	__asm__ volatile ( "movl (%0), %%ecx" :: "a"(FAULT_VA + 0x1000) : "rcx", "memory" );
#else
	(void)*(volatile UW *)( FAULT_VA + 0x1000 );
#endif
	if ( flt_seen != 2 || flt_far != FAULT_VA + 0x1000 ) return 3604;
#if defined(__x86_64__)
	{
		/*
		 * A fault with the stack pointer 8 off a multiple of 16, as in
		 * code that has pushed one word, and with words in the red zone
		 * below it, which the picture must not overwrite
		 */
		UD	rz8, rz120, keep;

		flt_skip = 6;
		__asm__ volatile (
			"movq %%rsp, %2\n\t"
			"andq $-16, %%rsp\n\t"
			"subq $8, %%rsp\n\t"
			"movq %3, -8(%%rsp)\n\t"
			"movq %3, -120(%%rsp)\n\t"
			"movl $1, (%4)\n\t"
			"movq -8(%%rsp), %0\n\t"
			"movq -120(%%rsp), %1\n\t"
			"movq %2, %%rsp"
			: "=&r"(rz8), "=&r"(rz120), "=&r"(keep)
			: "r"(0x5a5a1234a5a5c3c3ULL), "a"(FAULT_VA) : "memory" );
		if ( flt_seen != 3 || flt_far != FAULT_VA ) return 3607;
		if ( rz8 != 0x5a5a1234a5a5c3c3ULL || rz120 != 0x5a5a1234a5a5c3c3ULL ) return 3608;
	}
#endif
	if ( flt_odd != 0 ) return 3609;
	if ( ts_def_flt(NULL) != E_OK ) return 3605;
	if ( ts_def_flt((void (*)( T_TSFLT * ))0x10) != E_PAR ) return 3606;
	return 0;
}

/* A line on the console: the words and a number */
LOCAL void say( CONST char *w, INT v )
{
	char	b[80];
	INT	n = 0, i, neg = ( v < 0 );
	char	d[12];
	UINT	u = neg ? (UINT)-v : (UINT)v;

	while ( *w != 0 && n < 60 ) b[n++] = *w++;
	if ( neg ) b[n++] = '-';
	i = 0;
	do { d[i++] = (char)( '0' + u % 10 ); u /= 10; } while ( u != 0 );
	while ( i > 0 ) b[n++] = d[--i];
	b[n++] = '\n';
	b[n] = 0;
	(void)tm_putstring((CONST UB *)b);
}

LOCAL INT usbdev( void )
{
	static T_USBDEV	l[32];
	UB		d[18], buf[64];
	UB		reset[8] = { 0x40, 3, 0x38, 0x41, 0, 0, 0, 0 };	/* FTDI: SIO_SET_BAUD_RATE, 9600 */
	UB		status[8] = { 0x80, 0, 0, 0, 0, 0, 2, 0 };	/* GET_STATUS of the device */
	char		got[64];
	INT		n, i, ud, dev = 0, kbd = 0, k, have = 0, tries;

	n = us_lst_dev(l, 32);
	for ( i = 0; i < n && i < 32; i++ ) {
		if ( l[i].vendor == 0x0403 && l[i].role == USB_ROLE_NONE ) dev = l[i].dev;
		if ( l[i].role == USB_ROLE_HID && kbd == 0 ) kbd = l[i].dev;
	}
	if ( dev == 0 ) return 3700;
	if ( us_get_dsc(dev, 1, 0, d, sizeof(d)) != 18 || d[1] != 1 || ( d[8] | ( d[9] << 8 ) ) != 0x0403 ) return 3701;
	ud = us_opn_dev(dev);
	if ( ud <= 0 ) return 3702;
	if ( us_opn_dev(dev) != E_BUSY ) return 3703;
	say("svcprog: usb: opened as ", ud);
	if ( us_ctl(ud, reset, NULL, 0, 1000) != 0 ) return 3704;
	if ( us_ctl(ud, status, buf, 2, 1000) != 2 ) return 3705;
	if ( us_xfer(ud, 0x02, (void *)"hello", 5, 1000) != 5 ) return 3706;
	say("svcprog: usb: control and bulk OUT done ", 0);
	for ( tries = 0; tries < 40 && have < 3; tries++ ) {
		k = us_xfer(ud, 0x81, buf, sizeof(buf), 500);
		if ( tries < 3 ) say("svcprog: usb: in ", k);
		if ( k < 0 && k != E_TMOUT ) return 3707;
		for ( i = 2; i < k && have < (INT)sizeof(got) - 1; i++ ) got[have++] = (char)buf[i];
	}
	if ( have < 3 ) return 3708;
	if ( us_xfer(ud, 0x85, buf, 4, 100) != E_NOEXS ) return 3709;
	if ( us_clr_hlt(ud, 0x81) != E_OK ) return 3710;
	if ( us_rst_dev(ud) != E_OK ) return 3715;
	if ( us_ctl(ud, status, buf, 2, 1000) != 2 ) return 3716;		/* there again after the reset */
	if ( us_xfer(ud, 0x02, (void *)"again", 5, 1000) != 5 ) return 3717;
	if ( us_cls_dev(ud) != E_OK ) return 3711;
	if ( us_cls_dev(ud) != E_ID ) return 3712;
	if ( kbd != 0 && us_opn_dev(kbd) != E_BUSY ) return 3713;
	return 0;
}

LOCAL char	longline[700];

/* The calendar and the console refuse pointers that are not the process's */
LOCAL INT dtptr( void )
{
	TS_TIME	t = 0;
	TS_TM	tm;
	INT	z = 0, i;
	void	*ro = (void *)same;		/* the program's text: read only */

	/* what the kernel would write */
	if ( dt_gettime(KERNEL_PTR) != E_MACV ) return 2100;
	if ( dt_gettime(UNMAPPED) != E_MACV ) return 2101;
	if ( dt_gettime(ro) != E_MACV ) return 2102;
	if ( dt_getsystz(KERNEL_PTR) != E_MACV ) return 2103;
	if ( dt_getsystz(ro) != E_MACV ) return 2104;
	if ( dt_gettime(&t) != E_OK || t <= 0 ) return 2105;
	if ( dt_gmtime(&t, KERNEL_PTR) != E_MACV ) return 2106;
	if ( dt_gmtime(&t, ro) != E_MACV ) return 2107;
	if ( dt_localtime(&t, UNMAPPED) != E_MACV ) return 2108;
	if ( dt_mktime(&tm, KERNEL_PTR) != E_MACV ) return 2109;
	if ( dt_mktime(&tm, ro) != E_MACV ) return 2110;

	/* what the kernel would read */
	if ( dt_gmtime(KERNEL_PTR, &tm) != E_MACV ) return 2111;
	if ( dt_localtime(UNMAPPED, &tm) != E_MACV ) return 2112;
	if ( dt_mktime(KERNEL_PTR, &t) != E_MACV ) return 2113;
	if ( tm_putstring(KERNEL_PTR) != E_MACV ) return 2114;
	if ( tm_putstring(UNMAPPED) != E_MACV ) return 2115;

	/* and what is the process's, as before */
	if ( dt_gmtime(&t, &tm) != E_OK || tm.tm_year < 85 ) return 2116;
	if ( dt_localtime(&t, &tm) != E_OK ) return 2117;
	if ( dt_mktime(&tm, &t) != E_OK ) return 2118;
	if ( dt_getsystz(&z) != E_OK ) return 2119;
	for ( i = 0; i < (INT)sizeof(longline) - 1; i++ ) longline[i] = (char)( 'a' + i % 26 );
	memcpy(&longline[sizeof(longline) - 12], "dtptr end\n", 11);
	if ( tm_putstring((CONST UB *)longline) != E_OK ) return 2120;
	return 0;
}

/*
 * Setting the time and the zone. With a user in arg[1..4] it logs in as
 * that one, who may not: each way of setting them is refused and
 * nothing changes. Without, it is the administrator its parent is, and
 * each way goes, the zone becoming arg[5].
 */
LOCAL INT clockset( void )
{
	CONST TS_UUID	clock = OB_UUID_CLOCK_INIT;
	TS_UUID		me, none;
	SYSTIM		s, u;
	TS_TIME		t = 0;
	INT		z0 = 0, z = 0, want = (INT)arg[5];
	ID		k;
	BOOL		user;

	memcpy(&me, &arg[1], sizeof(me));
	memset(&none, 0, sizeof(none));
	user = !same_uuid(&me, &none);
	if ( user && ob_login(&me, (CONST UB *)"ktest-pw") != E_OK ) return 2200;
	if ( dt_getsystz(&z0) != E_OK ) return 2201;
	if ( dt_gettime(&t) != E_OK || tk_get_tim(&s) != E_OK || tk_get_utc(&u) != E_OK ) return 2202;
	if ( user ) {
		if ( dt_settime(t) != E_OACV ) return 2210;
		if ( tk_set_tim(&s) != E_OACV ) return 2211;
		if ( tk_set_utc(&u) != E_OACV ) return 2212;
		if ( dt_setsystz(want) != E_OACV ) return 2213;
		if ( ob_opn_obj(&clock, OB_OP_WRITE) != E_OACV ) return 2214;
		if ( dt_getsystz(&z) != E_OK || z != z0 ) return 2215;
		k = ob_opn_obj(&clock, OB_OP_R);		/* reading it is everyone's */
		if ( k <= 0 ) return 2216;
		(void)ob_cls_obj(k);
		return 0;
	}
	if ( dt_settime(t) != E_OK ) return 2220;
	if ( tk_set_tim(&s) != E_OK ) return 2221;
	if ( tk_set_utc(&u) != E_OK ) return 2222;
	if ( dt_setsystz(want) != E_OK ) return 2223;
	if ( dt_getsystz(&z) != E_OK || z != want ) return 2224;
	if ( dt_setsystz(15 * 60) != E_PAR ) return 2225;
	return 0;
}

/*
 * The random bytes as programs built before asked for them: the system
 * call itself, which the kernel keeps as a read of 乱数
 */
LOCAL ER old_get_random( void *buf, SZ len )
{
#if defined(__x86_64__)
	register UD	rax __asm__("rax") = TSN_TS_GET_RANDOM;
	register UD	rdi __asm__("rdi") = (UD)buf;
	register UD	rsi __asm__("rsi") = (UD)len;

	__asm__ volatile("syscall" : "+r"(rax), "+r"(rdi), "+r"(rsi)
			 : : "rcx", "rdx", "r8", "r9", "r10", "r11", "memory", "cc");
	return (ER)rax;
#else
	register UD	x0 __asm__("x0") = (UD)buf;
	register UD	x1 __asm__("x1") = (UD)len;
	register UD	x8 __asm__("x8") = TSN_TS_GET_RANDOM;

	__asm__ volatile("svc #0" : "+r"(x0), "+r"(x1) : "r"(x8)
			 : "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12", "x13",
			   "x14", "x15", "x16", "x17", "x30", "memory", "cc");
	return (ER)x0;
#endif
}

/* A record of an object read into rbuf: its length, or an error */
LOCAL INT rec_text( CONST TS_UUID *u, UINT ops, INT recno )
{
	SZ	asz = 0;
	ER	er;
	ID	k = ob_opn_obj(u, ops);

	if ( k <= 0 ) return (INT)k;
	er = ob_rea_rec(k, recno, 0, rbuf, 4096, &asz);
	(void)ob_cls_obj(k);
	return ( er < E_OK ) ? (INT)er : (INT)asz;
}

/*
 * The device objects as a program sees them. arg[1]:
 *   1	how long ts_get_random (the library, reading 乱数) takes for
 *	arg[2] bytes: the exit code is nanoseconds a call
 *   2	the same for the old system call
 *   3	as the user arg[2..5], not an administrator: what is everyone's is
 *	given, the rest refused
 *   4	as the administrator its parent is: what needs x is given too
 */
LOCAL INT devob( void )
{
	CONST TS_UUID	rnd = OB_UUID_RANDOM_INIT;
	CONST TS_UUID	disp = OB_UUID_DISPLAY_INIT;
	CONST TS_UUID	in = OB_UUID_INPUT_INIT;
	TS_UUID		me;
	T_HIDEV		ev;
	UD		t0 = 0, t1 = 0;
	INT		i, n = 2000, cnt = 0;
	SZ		len = (SZ)arg[2], asz = 0;
	ID		k;

	if ( arg[1] == 1 || arg[1] == 2 ) {
		ER	(*fn)( void *, SZ ) = ( arg[1] == 1 ) ? ts_get_random : old_get_random;

		if ( len <= 0 || len > (SZ)sizeof(rbuf) ) return 2701;
		if ( fn(rbuf, len) != E_OK ) return 2702;
		(void)ts_get_mono(&t0);
		for ( i = 0; i < n; i++ ) {
			if ( fn(rbuf, len) != E_OK ) return 2703;
		}
		(void)ts_get_mono(&t1);
		return (INT)( ( t1 - t0 ) / (UD)n );
	}
	if ( arg[1] == 3 ) {
		memcpy(&me, &arg[2], sizeof(me));
		if ( ob_login(&me, (CONST UB *)"ktest-pw") != E_OK ) return 2710;
		/* random bytes are everyone's; stirring them is not */
		if ( ts_get_random(rbuf, 64) != E_OK ) return 2711;
		if ( old_get_random(rbuf, 64) != E_OK ) return 2712;
		if ( ob_opn_obj(&rnd, OB_OP_WRITE) != E_OACV ) return 2713;
		/* the screen's mode is everyone's to read, not to set; its pixels are not */
		if ( rec_text(&disp, OB_OP_R, OB_DSP_MODE) <= 0 ) return 2714;
		if ( rec_text(&disp, OB_OP_R, OB_DSP_PIXELS) != E_OACV ) return 2715;
		if ( ob_opn_obj(&disp, OB_OP_WRITE) != E_OACV ) return 2716;
		if ( ob_opn_obj(&disp, OB_OP_READ | OB_OP_EXEC) != E_OACV ) return 2717;
		/* what the input devices are is everyone's; what is typed is not, nor putting in */
		if ( rec_text(&in, OB_OP_R, OB_IN_STATE) <= 0 ) return 2718;
		if ( rec_text(&in, OB_OP_R, OB_IN_EVENTS) != E_OACV ) return 2719;
		if ( ob_opn_obj(&in, OB_OP_WRITE | OB_OP_EXEC) != E_OACV ) return 2720;
		k = ob_opn_obj(&in, OB_OP_R);
		if ( k <= 0 ) return 2721;
		memset(&ev, 0, sizeof(ev));
		ev.type = HID_EV_KEY_DOWN;
		if ( ob_wri_rec(k, OB_IN_EVENTS, 0, &ev, sizeof(ev), &asz) != E_OACV ) return 2722;
		(void)ob_cls_obj(k);
		/* the USB devices: listed, read, never written */
		if ( ob_lst_obj(OB_T_DEVICE, OB_S_USB, NULL, list, LIST_MAX, &cnt) != E_OK || cnt < 1 ) {
			return 2723;
		}
		if ( rec_text(&list[0], OB_OP_R, OB_USB_INFO) <= 0 ) return 2724;
		if ( ob_opn_obj(&list[0], OB_OP_WRITE) != E_OACV ) return 2725;
		return 0;
	}
	if ( arg[1] == 4 ) {
		if ( rec_text(&disp, OB_OP_R | OB_OP_EXEC, OB_DSP_PIXELS) != 4096 ) return 2730;
		if ( rec_text(&disp, OB_OP_R, OB_DSP_PIXELS) != E_OACV ) return 2731;	/* x asked for */
		k = ob_opn_obj(&in, OB_OP_R | OB_OP_EXEC);
		if ( k <= 0 ) return 2732;
		if ( ob_rea_rec(k, OB_IN_EVENTS, 0, rbuf, sizeof(T_HIDEV) * 4, &asz) != E_OK ) return 2733;
		(void)ob_cls_obj(k);
		k = ob_opn_obj(&rnd, OB_OP_WRITE);
		if ( k <= 0 ) return 2734;
		if ( ob_wri_rec(k, OB_RND_DATA, 0, rbuf, 32, &asz) != E_OK || asz != 32 ) return 2735;
		(void)ob_cls_obj(k);
		return 0;
	}
	return 2700;
}

/* The tray as a process uses it, through the kernel's task that does its calls */
LOCAL INT tray( void )
{
	static CONST char	frag[] = "<tad version=\"1.0\" encoding=\"UTF-8\"><figure>"
					 "<link id=\"0199ce60-532a-7670-b8bc-84c970de11dc_0.xtad\"/></figure></tad>";
	static CONST UB		png[] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
	static T_TRSTS		s;
	T_TRREC			r;
	T_TRINF			inf;
	SZ			asz = 0;
	INT			i, n = (INT)sizeof(frag) - 1;

	memset(&r, 0, sizeof(r));
	r.kind = TR_TAD;
	r.data = frag;
	r.size = n;
	if ( tr_psh_dat(&r, 1, (CONST UB *)"プロセスの組") != 1 ) return 2801;
	if ( tr_get_sts(&s) != E_OK || s.hand != 1 || s.nlevel < 1 ) return 2802;
	if ( !same(s.set[1].name, "プロセスの組") || ( s.set[1].kinds & ( 1U << TR_TAD ) ) == 0 ) return 2803;
	if ( tr_ref_rec(TR_HAND, 0, &inf) != E_OK || inf.kind != TR_TAD || inf.size != n ) return 2804;
	if ( tr_rea_rec(TR_HAND, 0, rbuf, n, &asz) != E_OK || asz != n ) return 2805;
	for ( i = 0; i < n; i++ ) {
		if ( rbuf[i] != (UB)frag[i] ) return 2806;
	}
	/* too little room: what fits, and how much there is */
	memset(rbuf, 0, 8);
	if ( tr_rea_rec(TR_HAND, 0, rbuf + 1, 4, &asz) != E_OK || asz != n || rbuf[1] != '<' || rbuf[5] != 0 ) {
		return 2807;
	}
	r.kind = TR_PNG;
	r.data = png;
	r.size = sizeof(png);
	if ( tr_add_dat(&r, 1) != 1 ) return 2808;
	if ( tr_ref_rec(TR_HAND, 1, &inf) != E_OK || inf.kind != TR_PNG || inf.size != (SZ)sizeof(png) ) {
		return 2809;
	}

	/* pointers that are not the process's */
	r.data = KERNEL_PTR;
	if ( tr_psh_dat(&r, 1, NULL) != E_MACV ) return 2810;
	if ( tr_psh_dat(KERNEL_PTR, 1, NULL) != E_MACV ) return 2811;
	r.data = png;
	if ( tr_psh_dat(&r, 1, KERNEL_PTR) != E_MACV ) return 2812;
	if ( tr_get_sts(KERNEL_PTR) != E_MACV ) return 2813;
	if ( tr_ref_rec(TR_HAND, 0, KERNEL_PTR) != E_MACV ) return 2814;
	if ( tr_rea_rec(TR_HAND, 0, KERNEL_PTR, 4, &asz) != E_MACV ) return 2815;
	if ( tr_rea_rec(TR_HAND, 0, (void *)same, 4, &asz) != E_MACV ) return 2816;	/* read only */
	if ( tr_psh_dat(&r, 0, NULL) != E_PAR ) return 2817;

	/* and the set as it was: no set went in for any of them */
	if ( tr_get_sts(&s) != E_OK || s.hand != 1 || !same(s.set[1].name, "プロセスの組") ) return 2818;

	/* a set of 40 records with a name of 300 bytes, and the tray whole through tr_get_stsv */
	{
		static T_TRREC	many[40];
		static UB	name[301];
		T_TRSTSV	*v = (T_TRSTSV *)rbuf, head;
		ER		need;

		for ( i = 0; i < 300; i++ ) name[i] = (UB)( 'a' + i % 26 );
		name[300] = 0;
		for ( i = 0; i < 40; i++ ) {
			many[i].kind = TR_TAD;
			many[i].rt = many[i].sub = 0;
			many[i].data = frag;
			many[i].size = n;
		}
		if ( tr_psh_dat(many, 40, name) != 40 ) return 2819;
		if ( tr_ref_rec(TR_HAND, 39, &inf) != E_OK || inf.size != n ) return 2820;
		if ( tr_ref_rec(TR_HAND, 40, &inf) != E_NOEXS ) return 2821;
		need = tr_get_stsv(NULL, 0);
		if ( need <= (ER)TR_STSV_HEAD ) return 2822;
		memset(&head, 0, sizeof(head));
		if ( tr_get_stsv(&head, TR_STSV_HEAD) != need || head.size != need || head.hand != 1 ) return 2823;
		if ( tr_get_stsv(v, need) != need || v->nlevel < 2 || v->set[1].nrec != 40 ) return 2824;
		if ( v->set[1].namelen != 300 || !same(TR_STSV_NAME(v, 1), (CONST char *)name) ) return 2825;
		if ( !same(TR_STSV_NAME(v, 2), "プロセスの組") ) return 2826;
		if ( tr_get_stsv(KERNEL_PTR, need) != E_MACV ) return 2827;
		/* the first form: the name cut to 63 bytes */
		if ( tr_get_sts(&s) != E_OK || s.set[1].name[TR_NAME_MAX - 2] != name[TR_NAME_MAX - 2]
		  || s.set[1].name[TR_NAME_MAX - 1] != 0 ) return 2828;
	}
	return 0;
}

/* ---------------------------------------------------------------- SP_PAN */

#define PAN_WORD	0x50414E2D6B746573ULL

LOCAL volatile UD	pan_word = PAN_WORD;

/* A word of the process's read by the kernel: opened 1 once it has made sure of it, 0 straight */
LOCAL UD pan_probe( CONST volatile void *p, UD opened )
{
#if defined(__x86_64__)
	register UD	rax __asm__("rax") = TSN_TM_PAN_PROBE;
	register UD	rdi __asm__("rdi") = (UD)p;
	register UD	rsi __asm__("rsi") = opened;

	__asm__ volatile("syscall" : "+r"(rax), "+r"(rdi), "+r"(rsi)
			 : : "rcx", "rdx", "r8", "r9", "r10", "r11", "memory", "cc");
	return rax;
#else
	register UD	x0 __asm__("x0") = (UD)p;
	register UD	x1 __asm__("x1") = opened;
	register UD	x8 __asm__("x8") = TSN_TM_PAN_PROBE;

	__asm__ volatile("svc #0" : "+r"(x0), "+r"(x1) : "r"(x8)
			 : "x2", "x3", "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12", "x13",
			   "x14", "x15", "x16", "x17", "x30", "memory", "cc");
	return x0;
#endif
}

LOCAL INT pan( void )
{
	T_CMBF	cm;
	T_FSTAT	st;
	TS_TIME	t = 0;
	ID	mbf;
	INT	i, n;

	if ( pan_probe(&pan_word, 1) != PAN_WORD ) return 3001;
	if ( (ER)pan_probe(KERNEL_PTR, 1) != E_MACV ) return 3002;

	/* a message through a buffer of its own, both ways through the kernel */
	memset(&cm, 0, sizeof(cm));
	cm.mbfatr = TA_TFIFO;
	cm.bufsz = 256;
	cm.maxmsz = 64;
	mbf = tk_cre_mbf(&cm);
	if ( mbf <= 0 ) return 3003;
	for ( i = 0; i < 64; i++ ) wbuf[i] = (UB)( i * 7 + 1 );
	memset(rbuf, 0, 64);
	if ( tk_snd_mbf(mbf, wbuf, 64, TMO_FEVR) != E_OK ) return 3004;
	n = tk_rcv_mbf(mbf, rbuf, TMO_FEVR);
	if ( n != 64 ) return 3005;
	for ( i = 0; i < 64; i++ ) {
		if ( rbuf[i] != wbuf[i] ) return 3005;
	}
	if ( tk_del_mbf(mbf) != E_OK ) return 3006;

	/* answers written back, a path and a line taken in */
	if ( dt_gettime(&t) != E_OK || t <= 0 ) return 3007;
	if ( fs_stat(PROG, &st) != EX_OK || st.size <= 0 ) return 3008;
	if ( tm_putstring((CONST UB *)"  svcprog: what it handed went in and out under PAN\n") != E_OK ) return 3009;

	/* the kernel reading the word straight: PAN refuses it, and this ends here */
	(void)pan_probe(&pan_word, 0);
	return 0;
}

/* ---------------------------------------------------------------- SP_RIGHTS */

LOCAL INT rights( void )
{
	T_KMSTATE	*ks = (T_KMSTATE *)rbuf;
	TS_UUID		me, none;
	TS_TIME		t = 0;
	INT		z = 0;
	UW		look;
	UINT		may = arg[5];
	BOOL		user;

	memcpy(&me, &arg[1], sizeof(me));
	memset(&none, 0, sizeof(none));
	user = !same_uuid(&me, &none);
	if ( user && ob_login(&me, (CONST UB *)"ktest-pw") != E_OK ) return 3100;
	if ( dt_gettime(&t) != E_OK || dt_getsystz(&z) != E_OK || km_get(ks) != E_OK ) return 3101;
	look = wm_look(LK_GROUND);
	if ( user ) {
		if ( dt_settime(t) != E_OACV ) return 3110;
		if ( dt_setsystz(z) != ( ( may & 1 ) ? E_OK : E_OACV ) ) return 3111;
		if ( km_set(ks, 0) != ( ( may & 2 ) ? E_OK : E_OACV ) ) return 3112;
		if ( wm_set_look(LK_GROUND, look) != E_OACV ) return 3113;
		if ( so_setifaddr(0, 0, 0, 0) != E_OACV ) return 3114;
		if ( so_dhcp_start() != E_OACV ) return 3115;
		if ( ob_att_vol("/ktest-none", 0) != E_OACV ) return 3116;
		if ( ob_det_vol("/ktest-none") != E_OACV ) return 3117;
		return 0;
	}
	if ( dt_setsystz(z) != E_OK ) return 3120;
	if ( km_set(ks, 0) != E_OK ) return 3121;
	if ( wm_set_look(LK_GROUND, look) == E_OACV ) return 3122;
	if ( ob_det_vol("/ktest-none") == E_OACV ) return 3123;
	return 0;
}

/* Whether the process acts as an administrator now */
LOCAL BOOL is_admin( void )
{
	CONST TS_UUID	adm = OB_GROUP_ADMIN_INIT;
	INT		g;

	if ( ob_get_crd(&crd) != E_OK ) return FALSE;
	for ( g = 0; g < crd.ngrp && g < CNF_OB_MAX_GROUPS; g++ ) {
		if ( same_uuid(&crd.grp[g], &adm) ) return TRUE;
	}
	return FALSE;
}

/* A UUID from its text, "01a0d8c4-52c0-..." */
LOCAL BOOL text_uuid( CONST char *s, TS_UUID *u )
{
	INT	i, n = 0, h;

	for ( i = 0; s[i] != 0 && n < 32; i++ ) {
		if ( s[i] == '-' ) continue;
		h = ( s[i] >= '0' && s[i] <= '9' ) ? s[i] - '0'
		  : ( s[i] >= 'a' && s[i] <= 'f' ) ? s[i] - 'a' + 10 : -1;
		if ( h < 0 ) return FALSE;
		if ( ( n & 1 ) == 0 ) u->b[n / 2] = (UB)( h << 4 );
		else u->b[n / 2] |= (UB)h;
		n++;
	}
	return ( n == 32 );
}

/* A settings object (its UUID as text) opened with ops: the key closed, and the answer */
LOCAL ER try_open( CONST char *s, UINT ops )
{
	TS_UUID	u;
	ID	k;

	if ( !text_uuid(s, &u) ) return E_SYS;
	k = ob_opn_obj(&u, ops);
	if ( k > 0 ) {
		(void)ob_cls_obj(k);
		return E_OK;
	}
	return (ER)k;
}

/* Waiting up to 'ms' for the administrator's rights the test gives */
LOCAL BOOL wait_admin( INT ms )
{
	INT	i;

	for ( i = 0; i < ms / 20; i++ ) {
		if ( is_admin() ) return TRUE;
		tk_dly_tsk(20);
	}
	return FALSE;
}

LOCAL INT credtest( void )
{
	T_KMSTATE	*ks = (T_KMSTATE *)rbuf;
	CONST TS_UUID	clock = OB_UUID_CLOCK_INIT;
	TS_UUID		person;
	CONST TS_UUID	system = OB_UUID_SYSTEM_INIT;
	TS_TIME		t = 0;
	INT		z = 0;
	UW		kana;
	ID		k;

	/* the person logged in, of no administrators' group */
	memcpy(&person, &arg[2], sizeof(person));
	if ( ob_get_crd(&crd) != E_OK || !same_uuid(&crd.user, &person) ) return 3200;
	if ( is_admin() ) return 3201;
	if ( dt_gettime(&t) != E_OK || dt_getsystz(&z) != E_OK || km_get(ks) != E_OK ) return 3202;
	kana = wm_look(LK_KANA);

	/* what acts on the whole machine: refused */
	if ( dt_settime(t) != E_OACV ) return 3210;
	if ( so_setifaddr(0, 0, 0, 0) != E_OACV ) return 3211;
	if ( so_dhcp_start() != E_OACV ) return 3212;
	if ( ob_att_vol("/ktest-none", 0) != E_OACV ) return 3213;
	if ( ob_det_vol("/ktest-none") != E_OACV ) return 3214;
	if ( wm_set_look(LK_GROUND, wm_look(LK_GROUND)) != E_OACV ) return 3215;
	if ( try_open(SYSDEF_CONF_NET, OB_OP_R | OB_OP_WRITE) != E_OACV ) return 3216;
	k = ob_opn_obj(&clock, OB_OP_R | OB_OP_WRITE);
	if ( k > 0 ) (void)ob_cls_obj(k);
	if ( k != E_OACV ) return 3217;

	/* what is the person's to set: let */
	if ( dt_setsystz(z) != E_OK ) return 3220;
	if ( km_set(ks, 0) != E_OK ) return 3221;
	if ( wm_set_look(LK_KANA, kana) != E_OK ) return 3222;
	if ( try_open(SYSDEF_CONF_USER, OB_OP_R | OB_OP_WRITE) != E_OK ) return 3223;
	if ( try_open(SYSDEF_CONF_DEV, OB_OP_R | OB_OP_WRITE) != E_OK ) return 3224;
	k = ob_opn_obj(&system, OB_OP_R | OB_OP_WRITE);
	if ( k <= 0 ) return 3225;
	(void)ob_cls_obj(k);
	if ( ob_end_adm() != E_OK ) return 3226;	/* none to give back */

	/* the administrator's rights, for a while: then the time is set */
	if ( !wait_admin(15000) ) return 3230;
	if ( dt_gettime(&t) != E_OK || dt_settime(t) != E_OK ) return 3231;
	if ( try_open(SYSDEF_CONF_NET, OB_OP_R | OB_OP_WRITE) != E_OK ) return 3232;
	if ( ob_end_adm() != E_OK || is_admin() ) return 3233;
	if ( dt_settime(t) != E_OACV ) return 3234;

	/* given again for arg[1] ms only, and kept past that: refused */
	if ( !wait_admin(15000) ) return 3240;
	tk_dly_tsk((RELTIM)arg[1] + 500);
	if ( is_admin() ) return 3241;
	if ( dt_gettime(&t) != E_OK || dt_settime(t) != E_OACV ) return 3242;
	return 0;
}

/* ---------------------------------------------------------------- 強制終了 */

LOCAL INT bgwait( void )
{
	if ( !ready() ) return 3300;
	for ( ;; ) {
		(void)tk_slp_tsk(TMO_FEVR);
	}
	return 3301;
}

/* A short file, closed, as a program keeps what it has */
LOCAL BOOL sdn_write( CONST char *path, CONST char *text )
{
	INT	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC), n;

	if ( fd < 0 ) return FALSE;
	for ( n = 0; text[n] != '\0'; n++ ) ;
	(void)fs_write(fd, text, n);
	(void)fs_close(fd);
	return TRUE;
}

LOCAL INT sdnwin( void )
{
	CONST char	*j = "{\"rect\":[360,280,660,460],\"attr\":7}";
	T_OBCRE		c;
	T_OBNTF		req;
	T_OBNTM		m;
	TS_UUID		win, ch;
	SZ		asz = 0;
	ID		kw, port;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktsdn";
	c.json = (CONST UB *)j;
	for ( c.jsonsz = 0; j[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return 4200;
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_W | OB_OP_PROT);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	port = ( ob_cre_obj(&c, &ch) >= E_OK ) ? ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE) : E_NOEXS;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_DELETE;
	if ( kw <= 0 || port <= 0 || ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 4201;
	if ( !ready() ) return 4202;
	while ( ob_rea_rec(port, 0, 0, &m, sizeof(m), &asz) < E_OK || m.event != OB_E_CLOSE ) {
		tk_dly_tsk(10);
	}
	/* as a program with something to keep: it takes its time, after the window has been asked */
	tk_dly_tsk(1000);
	if ( !sdn_write("/boot/SDNWIN.TXT", "kept by the window\n") ) return 4203;
	return 0;
}

LOCAL INT sdnbg( void )
{
	if ( !sdn_write("/boot/SDNBG.TXT", "kept without a window\n") ) return 4300;
	if ( !ready() ) return 4301;
	for ( ;; ) {
		(void)tk_slp_tsk(TMO_FEVR);
	}
	return 4302;
}

LOCAL INT sdnstuck( void )
{
	T_TSSIG	s;

	memset(&s, 0, sizeof(s));
	s.ign = 1ULL << TS_SIGTERM;
	if ( ts_sig_set(TS_SS_IGN, &s, NULL) < E_OK ) return 4400;
	if ( !ready() ) return 4401;
	for ( ;; ) {
		(void)tk_dly_tsk(1000);
	}
	return 4402;
}

LOCAL INT obstuck( void )
{
	CONST TS_UUID	devlist = OB_UUID_DEVLIST_INIT;
	CONST char	*j = "{\"rect\":[340,260,640,440],\"attr\":7}";
	T_OBCRE		c;
	TS_UUID		win;
	ID		k;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktstuck";
	c.json = (CONST UB *)j;
	for ( c.jsonsz = 0; j[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, &win) != E_OK ) return 3402;
	if ( !ready() ) return 3400;
	if ( arg[1] == 1 ) {
		/* one key kept, and a call on it over and over: each holds the object while it lasts */
		k = ob_opn_obj(&devlist, OB_OP_R);
		if ( k <= 0 ) return 3403;
		for ( ;; ) {
			(void)ob_syn_obj(k);
			tk_dly_tsk(10);
		}
	}
	for ( ;; ) {
		/* opening and closing a key take the objects' lock */
		k = ob_opn_obj(&devlist, OB_OP_R);
		if ( k > 0 ) (void)ob_cls_obj(k);
		tk_dly_tsk(10);
	}
	return 3401;
}

LOCAL INT adminask( void )
{
	ER	er;

	if ( !ready() ) return 3500;
	er = ts_admin_ask("ktest 強制終了", NULL);
	return ( er >= E_OK ) ? 0 : 3501;
}

/*
 * SP_SLICE: turns among the tasks of one priority (design 4.3.1). The
 * spinning tasks never wait; in the time-shared band the one that notes
 * its gaps still runs every few turns. In the other form one task of
 * the real-time band sleeps and wakes, and the time-shared band
 * spinning beside it does not hold it back.
 */
#define SL_SPIN		5

LOCAL volatile BOOL	sl_stop;
LOCAL volatile UD	sl_gap;
LOCAL volatile UW	sl_bad;

LOCAL void sl_spin( INT stacd, void *exinf )
{
	volatile UW	n = 0;

	if ( tk_chg_slt(TSK_SELF, 20) != E_OK ) sl_bad++;
	while ( !sl_stop ) n++;
	(void)tk_sig_sem((ID)stacd, 1);
	tk_ext_tsk();
}

LOCAL void sl_probe( INT stacd, void *exinf )
{
	UD	t, last = 0;

	while ( !sl_stop ) {
		(void)ts_get_mono(&t);
		if ( last != 0 && t - last > sl_gap ) sl_gap = t - last;
		last = t;
	}
	(void)tk_sig_sem((ID)stacd, 1);
	tk_ext_tsk();
}

LOCAL INT slice( void )
{
	T_CSEM	cs;
	T_CTSK	c;
	T_RTSK	rt;
	UD	t0 = 0, t = 0, late = 0, want;
	ID	sem, tid;
	INT	i;

	if ( tk_ref_tsk(TSK_SELF, &rt) != E_OK ) return 4000;
	if ( arg[1] == 1 ) {
		(void)ts_get_mono(&t0);
		for ( ;; ) {
			(void)ts_get_mono(&t);
			if ( t - t0 >= (UD)arg[2] * 1000000ULL ) break;
			want = t + 2000000ULL;
			(void)tk_dly_tsk(2);
			(void)ts_get_mono(&t);
			/* the first 200 ms bring its pages in and are not counted */
			if ( t - t0 > 200000000ULL && t > want && t - want > late ) late = t - want;
		}
		return (INT)( late / 1000000ULL );
	}
	memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO;
	cs.maxsem = SL_SPIN + 1;
	sem = tk_cre_sem(&cs);
	if ( sem <= 0 ) return 4001;
	sl_stop = FALSE;
	sl_gap = 0;
	sl_bad = 0;
	for ( i = 0; i <= SL_SPIN; i++ ) {
		memset(&c, 0, sizeof(c));
		c.tskatr = TA_HLNG | TA_RNG3;
		c.task = ( i < SL_SPIN ) ? (FP)sl_spin : (FP)sl_probe;
		c.itskpri = rt.tskbpri;
		c.stksz = 16 * 1024;
		tid = tk_cre_tsk(&c);
		if ( tid <= 0 ) return 4002;
		if ( tk_sta_tsk(tid, (INT)sem) != E_OK ) return 4003;
	}
	(void)tk_dly_tsk((TMO)arg[2]);
	sl_stop = TRUE;
	for ( i = 0; i <= SL_SPIN; i++ ) {
		if ( tk_wai_sem(sem, 1, 10000) != E_OK ) return 4004;
	}
	if ( sl_bad != 0 ) return 4005;
	return (INT)( sl_gap / 1000000ULL );
}

/*
 * SP_TCHURN: a task of its own made, run and deleted arg[1] times, one
 * at a time. Each one's user stack is to be where the one before had
 * it: the places of stacks given back are handed out again (design
 * 4.6.2), and a space that makes tasks without end does not grow.
 */
LOCAL volatile UBINT	tch_at;

LOCAL void tch_task( INT stacd, void *exinf )
{
	volatile INT	here = 0;

	tch_at = (UBINT)&here;
	(void)tk_sig_sem((ID)stacd, 1);
	tk_ext_tsk();
}

LOCAL INT tchurn( void )
{
	T_CSEM	cs;
	T_CTSK	c;
	T_RTSK	rt;
	UBINT	seen[4];
	UW	n = ( arg[1] > 0 ) ? arg[1] : 1000, i;
	INT	nseen = 0, k;
	ID	sem, t;
	ER	er;

	if ( tk_ref_tsk(TSK_SELF, &rt) != E_OK ) return 3900;
	memset(&cs, 0, sizeof(cs));
	cs.sematr = TA_TFIFO;
	cs.maxsem = 1;
	sem = tk_cre_sem(&cs);
	if ( sem <= 0 ) return 3901;
	for ( i = 0; i < n; i++ ) {
		memset(&c, 0, sizeof(c));
		c.tskatr = TA_HLNG | TA_RNG3;
		c.task = (FP)tch_task;
		c.itskpri = rt.tskbpri;
		c.stksz = 16 * 1024;
		t = tk_cre_tsk(&c);
		if ( t <= 0 ) return 3902;
		tch_at = 0;
		if ( tk_sta_tsk(t, (INT)sem) != E_OK ) return 3903;
		if ( tk_wai_sem(sem, 1, 10000) != E_OK ) return 3904;
		while ( ( er = tk_del_tsk(t) ) == E_OBJ ) {
			tk_dly_tsk(1);		/* not dormant yet */
		}
		if ( er != E_OK ) return 3905;
		for ( k = 0; k < nseen && seen[k] != ( tch_at >> 16 ); k++ ) ;
		if ( k == nseen ) {
			if ( nseen == 4 ) return 3906;	/* the stacks keep going somewhere new */
			seen[nseen++] = tch_at >> 16;
		}
	}
	return 0;
}

/* A triangle wave of arg[1] Hz, a second of it played over and over for arg[2] ms */
LOCAL INT tone( void )
{
	static H	pcm[48000 * 2];
	TS_UUID		dev;
	SDPcmMode	m;
	INT		cnt = 0, i, p, v, hz = ( arg[1] > 0 ) ? (INT)arg[1] : 440;
	W		w;
	SZ		asz = 0;
	ID		k;

	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, &dev, 1, &cnt) < E_OK || cnt < 1 ) return 3800;
	k = ob_opn_obj(&dev, OB_OP_R | OB_OP_WRITE);
	if ( k <= 0 ) return 3801;
	for ( i = 0; i < 48000; i++ ) {
		p = (INT)( ( (UW)i * (UW)hz ) % 48000U );
		v = ( p < 24000 ) ? p : 48000 - p;
		pcm[i * 2] = pcm[i * 2 + 1] = (H)( v * 12000 / 24000 - 6000 );
	}
	memset(&m, 0, sizeof(m));
	m.sampling = PCMST48K;
	m.datafmt = PCMFmt16;
	m.stereo = 1;
	(void)ob_wri_rec(k, OB_SND_MODE, 0, &m, sizeof(m), &asz);
	w = (W)sizeof(pcm);
	(void)ob_wri_rec(k, OB_SND_BUFSZ, 0, &w, sizeof(w), &asz);
	(void)ob_wri_rec(k, OB_SND_PCM, 0, pcm, sizeof(pcm), &asz);
	w = PCM_REPPLAY;
	if ( ob_wri_rec(k, OB_SND_CTL, 0, &w, sizeof(w), &asz) < E_OK ) {
		ob_cls_obj(k);
		return 3802;
	}
	tk_dly_tsk((TMO)arg[2]);
	w = PCM_STOP;
	(void)ob_wri_rec(k, OB_SND_CTL, 0, &w, sizeof(w), &asz);
	ob_cls_obj(k);
	return 0;
}

/* The system object's sound record written a line, for the tests */
LOCAL ER sys_sound( CONST char *line )
{
	SZ	asz = 0, n = 0;
	ER	er;
	/* the system object, SYSDEF_SYSTEM */
	static CONST TS_UUID	sys = { { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa6, 0x7c, 0x52,
					  0x9d, 0x6f, 0x3e, 0x72, 0xa0, 0xb1, 0x8f, 0x14 } };
	ID	k = ob_opn_obj(&sys, OB_OP_R | OB_OP_WRITE);

	if ( k <= 0 ) return (ER)k;
	while ( line[n] != 0 ) n++;
	er = ob_wri_rec(k, OB_SYS_SOUND, 0, line, n, &asz);
	ob_cls_obj(k);
	return er;
}

/* Recorded from the microphone for arg[1] ms, what comes read as it comes */
LOCAL INT record( void )
{
	static UB	buf[8192];
	TS_UUID		dev;
	SDPcmMode	m;
	INT		cnt = 0, t, got = 0;
	W		w;
	SZ		asz = 0;
	ID		k;
	ER		er;

	if ( arg[2] == 1 && sys_sound("TESTIN 1") < E_OK ) return 4900;
	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, &dev, 1, &cnt) < E_OK || cnt < 1 ) return 4901;
	k = ob_opn_obj(&dev, OB_OP_R | OB_OP_WRITE);
	if ( k <= 0 ) return 4902;
	memset(&m, 0, sizeof(m));
	m.sampling = PCMST16K;
	m.datafmt = PCMFmt16;
	m.stereo = 0;
	(void)ob_wri_rec(k, OB_SND_MODE, 0, &m, sizeof(m), &asz);
	w = 65536;
	(void)ob_wri_rec(k, OB_SND_BUFSZ, 0, &w, sizeof(w), &asz);
	w = PCM_REC;
	er = ob_wri_rec(k, OB_SND_CTL, 0, &w, sizeof(w), &asz);
	if ( er < E_OK ) {
		ob_cls_obj(k);
		if ( arg[2] == 1 ) (void)sys_sound("TESTIN 0");
		return 4903;
	}
	for ( t = 0; t < (INT)arg[1]; t += 50 ) {
		tk_dly_tsk(50);
		if ( ob_rea_rec(k, OB_SND_PCM, 0, buf, sizeof(buf), &asz) >= E_OK ) got += (INT)asz;
	}
	w = PCM_STOP;
	(void)ob_wri_rec(k, OB_SND_CTL, 0, &w, sizeof(w), &asz);
	ob_cls_obj(k);
	if ( arg[2] == 1 ) (void)sys_sound("TESTIN 0");
	return ( got > 0 ) ? 0 : 4904;
}

/*
 * SP_TVRTT: the time of one round trip into the kernel and back, as the
 * drawing of documents in a process makes them (design 11.11): arg[1]
 * calls (10000 when 0) of the lightest, fn_system, then as many measures
 * of five letters with fn_dra_txt, the face at 14 pixels. The nanoseconds
 * each took are said on the console.
 */
LOCAL INT tvrtt( void )
{
	INT	n = ( arg[1] > 0 ) ? (INT)arg[1] : 10000, i;
	UD	t0 = 0, t1 = 0;
	ID	fid = fn_system();
	T_FNTXT	pk;
	static CONST UB	five[] = "あいうえお";

	if ( fid <= 0 ) return 4501;
	(void)ts_get_mono(&t0);
	for ( i = 0; i < n; i++ ) (void)fn_system();
	(void)ts_get_mono(&t1);
	say("  svcprog: tvrtt fn_system ns ", (INT)( ( t1 - t0 ) / (UD)n ));
	pk.op = FN_OP_WIDTH;
	pk.gid = -1;
	pk.fid = fid;
	pk.x = pk.y = 0;
	pk.text = five;
	pk.len = (INT)( sizeof(five) - 1 );
	pk.colour = 0;
	pk.width = 0;
	pk.cp = 0;
	pk.st.px = 14;
	pk.st.style = 0;
	pk.st.xpx = 0;
	pk.st.angle = 0;
	if ( fn_dra_txt(&pk) <= 0 ) return 4502;
	(void)ts_get_mono(&t0);
	for ( i = 0; i < n; i++ ) (void)fn_dra_txt(&pk);
	(void)ts_get_mono(&t1);
	say("  svcprog: tvrtt fn_dra_txt width ns ", (INT)( ( t1 - t0 ) / (UD)n ));
	return 0;
}

/* A UUID written as text, read */
LOCAL BOOL uuid_of( CONST char *t, TS_UUID *u )
{
	INT	i, k = 0, h, l;

	for ( i = 0; i < 16; i++ ) {
		while ( t[k] == '-' ) k++;
		h = ( t[k] >= '0' && t[k] <= '9' ) ? t[k] - '0' : ( t[k] >= 'a' && t[k] <= 'f' ) ? t[k] - 'a' + 10 : -1;
		l = ( t[k + 1] >= '0' && t[k + 1] <= '9' ) ? t[k + 1] - '0'
		  : ( t[k + 1] >= 'a' && t[k + 1] <= 'f' ) ? t[k + 1] - 'a' + 10 : -1;
		if ( h < 0 || l < 0 ) return FALSE;
		u->b[i] = (UB)( h * 16 + l );
		k += 2;
	}
	return TRUE;
}

LOCAL BOOL bytes_same( CONST UB *a, CONST char *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != (UB)b[i] ) return FALSE;
	}
	return TRUE;
}

/*
 * SP_FNFACE: the faces of the kernel's listed by a process (fn_nface,
 * fn_face_at, fn_family). As many are in use as the kernel says
 * (arg[1]), the first is the one it says (arg[2]), each has a family
 * name, which a short room cuts; a place past them is none, and what
 * is wrong is refused.
 */
/*
 * SP_KCMANY: arg[1] sessions of かな漢字変換 open at once through the
 * gateway, more than the 16 it once kept for all the processes; each
 * takes a letter, and each is closed. 0, or the step that went wrong.
 */
#define KC_MANY_MAX	64

LOCAL INT kcmany( UW n )
{
	INT	kid[KC_MANY_MAX], i, r;
	T_KCOUT	out;

	if ( n > KC_MANY_MAX ) n = KC_MANY_MAX;
	for ( i = 0; i < (INT)n; i++ ) {
		kid[i] = kc_open();
		if ( kid[i] <= 0 ) return 1;
	}
	for ( i = 0; i < (INT)n; i++ ) {
		memset(&out, 0, sizeof(out));
		r = kc_hid_key(kid[i], 0x04, 0, 0, &out);	/* the A key (a HID usage) */
		if ( r == E_ID ) return 2;
	}
	for ( i = 0; i < (INT)n; i++ ) kc_close(kid[i]);
	/* closed: a key to one of them is no session any more */
	memset(&out, 0, sizeof(out));
	if ( n > 0 && kc_hid_key(kid[0], 0x04, 0, 0, &out) != E_ID ) return 3;
	return 0;
}

LOCAL INT fnface( UW n_k, UW first_k )
{
	UB	name[64], cut[4];
	INT	n = fn_nface(), i, len;
	ID	fid;

	say("  svcprog: fnface faces ", n);
	if ( n <= 0 ) return 4801;
	if ( (UW)n != n_k ) return 4802;
	if ( (UW)fn_face_at(0) != first_k ) return 4803;
	if ( fn_face_at(-1) != E_NOEXS ) return 4804;
	if ( fn_face_at(n) != E_NOEXS ) return 4805;
	for ( i = 0; i < n; i++ ) {
		fid = fn_face_at(i);
		if ( fid <= 0 ) return 4806;
		len = fn_family(fid, name, sizeof(name));
		if ( len <= 0 || len >= (INT)sizeof(name) || name[len] != 0 ) return 4807;
	}
	fid = fn_face_at(0);
	len = fn_family(fid, name, sizeof(name));
	cut[2] = cut[3] = 0x55;
	if ( len >= 3 && ( fn_family(fid, cut, 3) != 2 || cut[2] != 0 || cut[3] != 0x55
			   || cut[0] != name[0] || cut[1] != name[1] ) ) return 4808;
	if ( fn_family(fid, NULL, 64) != E_PAR ) return 4809;
	if ( fn_family(fid, name, 0) != E_PAR ) return 4810;
	if ( fn_family(fid, (UB *)0x10, 64) != E_MACV ) return 4811;
	if ( fn_family(0, name, sizeof(name)) != E_PAR ) return 4812;
	return 0;
}

/*
 * SP_TVSVC: the calls the drawing of documents in a process makes
 * (design 11.11). ob_ref_vob answers the look of a link to an object
 * there is (the program object of スライド) as the store has it, a link
 * to none as a 虚身, and refuses what is wrong; fn_dra_txt measures at
 * the size handed to it and leaves the kernel's face as it was, and
 * refuses what is wrong. ob_ref_vid answers the volume an object is on
 * and this machine, and refuses what is wrong. ob_dup_obj copies the
 * template of a document under a name, and refuses what is wrong.
 */
/* The form of T_OBREF before the name was taken out, as the SVC of then answers it */
typedef struct {
	TS_UUID	uuid;
	UINT	type, sub, flags;
	UB	name[64];
	INT	refcnt, nrec;
	UD	size;
} OBREF_V1;
IMPORT ER ob_ref_obj_v1( CONST TS_UUID *uuid, OBREF_V1 *pk_ref );

LOCAL BOOL same_bytes( CONST UB *a, CONST UB *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		if ( a[i] != b[i] ) return FALSE;
	}
	return TRUE;
}

/*
 * A name longer than the 63 bytes of before (150 letters of three
 * bytes): ob_ref_nam has it whole, T_OBREF says its length, and the SVC
 * of before cuts it at a whole letter and says so with OB_F_NAMECUT
 */
LOCAL INT longname( void )
{
	static UB	nm[150 * 3 + 1], got[150 * 3 + 1];
	T_OBCRE		c;
	T_OBREF		r;
	OBREF_V1	o;
	TS_UUID		u;
	SZ		need = 0;
	INT		i, n, er = 0;

	for ( i = 0; i < 150; i++ ) {
		UW	ch = 0x3042 + (UW)( i % 80 );

		nm[i * 3] = (UB)( 0xE0 | ( ch >> 12 ) );
		nm[i * 3 + 1] = (UB)( 0x80 | ( ( ch >> 6 ) & 0x3F ) );
		nm[i * 3 + 2] = (UB)( 0x80 | ( ch & 0x3F ) );
	}
	nm[150 * 3] = 0;
	for ( i = 0; i < (INT)sizeof(c); i++ ) ((UB *)&c)[i] = 0;
	c.type = OB_T_STORAGE;
	c.sub = OB_S_MEMORY;
	c.name = nm;
	if ( ob_cre_obj(&c, &u) < E_OK ) return 4620;
	if ( ob_ref_nam(&u, got, sizeof(got), &need) < E_OK || need != (SZ)sizeof(got)
	  || !same_bytes(got, nm, (INT)sizeof(got)) ) er = 4621;
	if ( er == 0 && ( ob_ref_obj(&u, &r) < E_OK || r.namelen != 150 * 3 ) ) er = 4622;
	if ( er == 0 && ob_ref_obj_v1(&u, &o) < E_OK ) er = 4623;
	if ( er == 0 && ( o.flags & OB_F_NAMECUT ) == 0 ) er = 4624;
	for ( n = 0; er == 0 && n < 64 && o.name[n] != 0; n++ ) ;
	if ( er == 0 && ( n == 0 || n > 63 || n % 3 != 0 || !same_bytes(o.name, nm, n) ) ) er = 4625;
	if ( er == 0 && o.type != r.type ) er = 4626;
	say("  svcprog: tvsvc long name, the form before kept bytes ", n);
	(void)ob_del_obj(&u);
	return er;
}

LOCAL INT tvsvc( void )
{
	static T_OBRVOB	q[2];
	static UW	icon[64 * 64];
	static UB	nm[256], lb[256];
	static CONST UB	three[] = "あいう";
	T_FNTXT		pk;
	ID		fid = fn_system();
	INT		a, b, c, i;

	if ( ob_ref_vob(NULL, 1) != E_PAR ) return 4601;
	if ( ob_ref_vob(q, 0) != E_PAR ) return 4602;
	if ( ob_ref_vob(q, OB_RVOB_MAX + 1) != E_PAR ) return 4603;
	if ( ob_ref_vob((T_OBRVOB *)0x10, 1) != E_MACV ) return 4604;
	if ( !uuid_of(SYSDEF_PROG_SLIDE, &q[0].vobj.target) ) return 4605;
	q[0].vobj.disp = TAD_D_DEFAULT;
	q[0].want = OB_VW_NAME | OB_VW_LABEL | OB_VW_ICON | OB_VW_PAPER | OB_VW_STATE;
	q[0].icon = icon;
	q[0].icon_max = 64 * 64;
	q[0].name = nm;
	q[0].name_max = (INT)sizeof(nm);
	q[0].label = lb;
	q[0].label_max = (INT)sizeof(lb);
	for ( i = 0; i < 16; i++ ) q[1].vobj.target.b[i] = (UB)( 0xA0 + i );	/* no such object */
	q[1].want = OB_VW_NAME | OB_VW_STATE;
	if ( ob_ref_vob(q, 2) != 2 ) return 4606;
	say("  svcprog: tvsvc name bytes ", q[0].name_len);
	say("  svcprog: tvsvc label bytes ", q[0].label_len);
	say("  svcprog: tvsvc icon width ", q[0].icon_w);
	if ( q[0].er != E_OK || q[0].name_len <= 0 ) return 4607;
	if ( ( q[0].state & TV_ST_GONE ) != 0 ) return 4608;
	if ( ( q[1].state & TV_ST_GONE ) == 0 || q[1].er >= E_OK ) return 4609;
	{
		INT	lr = longname();

		if ( lr != 0 ) return lr;
	}

	if ( fid <= 0 ) return 4610;
	pk.op = FN_OP_WIDTH;
	pk.gid = -1;
	pk.fid = fid;
	pk.x = pk.y = 0;
	pk.text = three;
	pk.len = (INT)( sizeof(three) - 1 );
	pk.colour = 0;
	pk.width = 0;
	pk.cp = 0;
	pk.st.px = 0;
	pk.st.style = 0;
	pk.st.xpx = 0;
	pk.st.angle = 0;
	a = fn_dra_txt(&pk);			/* the face as the kernel has it */
	pk.st.px = 14;
	b = fn_dra_txt(&pk);
	pk.st.px = 28;
	c = fn_dra_txt(&pk);
	say("  svcprog: tvsvc width at 14 ", b);
	say("  svcprog: tvsvc width at 28 ", c);
	if ( b <= 0 || c < b * 2 - 4 || c > b * 2 + 4 ) return 4611;
	pk.st.px = 0;
	if ( fn_dra_txt(&pk) != a ) return 4612;	/* the kernel's face left as it was */
	pk.op = 99;
	if ( fn_dra_txt(&pk) != E_PAR ) return 4613;
	pk.op = FN_OP_WIDTH;
	pk.len = -1;
	if ( fn_dra_txt(&pk) != E_PAR ) return 4614;
	pk.len = 3;
	pk.st.px = 600;
	if ( fn_dra_txt(&pk) != E_PAR ) return 4615;
	pk.st.px = 14;
	pk.op = FN_OP_DRAW;
	pk.gid = 1;				/* not a window of its own */
	if ( fn_dra_txt(&pk) != E_ID ) return 4616;
	if ( fn_dra_txt((T_FNTXT *)0x10) != E_MACV ) return 4617;

	/* ob_ref_vid: the volume the program object is on and this machine, and what it refuses */
	{
		TS_UUID	vol, mach;

		if ( ob_ref_vid(&q[0].vobj.target, &vol, &mach) != E_OK ) return 4618;
		if ( ob_ref_vid(NULL, &vol, NULL) != E_PAR ) return 4619;
		if ( ob_ref_vid(&q[0].vobj.target, NULL, NULL) != E_PAR ) return 4620;
		if ( ob_ref_vid(NULL, NULL, &mach) != E_OK ) return 4621;
		if ( ob_ref_vid(&q[1].vobj.target, &vol, NULL) != E_NOEXS ) return 4622;
		if ( ob_ref_vid(&q[0].vobj.target, (TS_UUID *)0x10, NULL) != E_MACV ) return 4623;
	}

	/*
	 * ob_dup_obj: the template of a document copied under a name, as
	 * the desktop copies one -- the copy has the name, is counted by no
	 * link and has its record 0 -- and thrown away again; and what it
	 * refuses
	 */
	{
		TS_UUID	tpl, cp;
		UB	nm[64];
		SZ	asz = 0;
		ID	k;

		if ( !uuid_of("019a1132-762b-7b02-ba2a-a918a9b37c39", &tpl) ) return 4624;
		if ( ob_dup_obj(&tpl, (CONST UB *)"svcprog copy", &cp) != E_OK ) return 4625;
		k = ob_opn_obj(&cp, OB_OP_READ | OB_OP_ATRRD);
		if ( k <= 0 ) return 4626;
		if ( ob_get_atv(k, (CONST UB *)"name", nm, sizeof(nm) - 1, &asz) != E_OK
		  || asz != 14 || !bytes_same(nm, "\"svcprog copy\"", 14) ) {
			ob_cls_obj(k);
			return 4627;
		}
		if ( ob_get_atv(k, (CONST UB *)"refCount", nm, sizeof(nm) - 1, &asz) != E_OK
		  || asz != 1 || nm[0] != '0' ) {
			ob_cls_obj(k);
			return 4628;
		}
		if ( ob_rea_rec(k, 0, 0, nm, 4, &asz) != E_OK || asz != 4 || !bytes_same(nm, "<tad", 4) ) {
			ob_cls_obj(k);
			return 4629;
		}
		ob_cls_obj(k);
		if ( ob_del_obj(&cp) != E_OK ) return 4630;
		if ( ob_dup_obj(&tpl, (CONST UB *)"", &cp) != E_PAR ) return 4631;
		if ( ob_dup_obj(&tpl, NULL, NULL) != E_PAR ) return 4632;
		if ( ob_dup_obj(&q[1].vobj.target, NULL, &cp) != E_NOEXS ) return 4633;
		if ( ob_dup_obj(&tpl, NULL, (TS_UUID *)0x10) != E_MACV ) return 4634;
		if ( ob_dup_obj(&tpl, (CONST UB *)0x10, &cp) != E_MACV ) return 4635;
	}
	return 0;
}

/*
 * SP_DPMEM: an environment of memory (dp_open_mem, design A class 8).
 * arg[1] 0: a picture of DPM_W by DPM_H, its rows DPM_PITCH pixels
 * apart, drawn into with the calls a window is drawn with and closed;
 * what it holds then, summed, must be arg[2], the sum of the same drawn
 * by the kernel (tests/ktest/ktest_slide.c), and what is past each row
 * left alone; what is wrong is refused. arg[1] 1: one opened and the
 * process ended with it open, for the kernel to see it let go of.
 */
#define DPM_W		64
#define DPM_H		48
#define DPM_PITCH	( DPM_W + 3 )
#define DPM_PAST	0x00ABCDEFU

LOCAL UW	dpm_px[DPM_H * DPM_PITCH];

LOCAL void dpm_fill( UW *px )
{
	INT	x, y;

	for ( y = 0; y < DPM_H; y++ ) {
		for ( x = 0; x < DPM_PITCH; x++ ) {
			px[y * DPM_PITCH + x] = ( x < DPM_W ) ? (UW)( 0x00102030U + x * 3 + y * 0x100 ) : DPM_PAST;
		}
	}
}

LOCAL UW dpm_sum( CONST UW *px )
{
	UW	h = 2166136261U;
	INT	x, y;

	for ( y = 0; y < DPM_H; y++ ) {
		for ( x = 0; x < DPM_W; x++ ) {
			h = ( h ^ px[y * DPM_PITCH + x] ) * 16777619U;
		}
	}
	return h;
}

LOCAL INT dpmem( void )
{
	static UW	img[8 * 6];
	T_DPBMP		b, w;
	T_DPRECT	r;
	INT		gid, i;
	UW		sum;

	dpm_fill(dpm_px);
	b.px = dpm_px;
	b.pitch = DPM_PITCH * 4;
	b.w = DPM_W;
	b.h = DPM_H;
	if ( arg[1] == 1 ) {
		return ( dp_open_mem(&b) >= 0 ) ? 0 : 4701;
	}
	if ( dp_open_mem((CONST T_DPBMP *)0x10) != E_MACV ) return 4702;
	w = b;  w.w = 0;
	if ( dp_open_mem(&w) != E_PAR ) return 4703;
	w = b;  w.pitch = DPM_W * 4 - 4;
	if ( dp_open_mem(&w) != E_PAR ) return 4704;
	w = b;  w.px = (UW *)0x10;
	if ( dp_open_mem(&w) != E_MACV ) return 4705;
	r.left = 0;  r.top = 0;  r.right = 4;  r.bottom = 4;
	if ( dp_fill_rect(1234, &r, 0) != E_ID ) return 4706;
	gid = dp_open_mem(&b);
	if ( gid < 0 ) return 4707;
	for ( i = 0; i < 8 * 6; i++ ) img[i] = (UW)( 0x00010203U * (UW)i );
	r.left = 4;  r.top = 4;  r.right = 30;  r.bottom = 20;
	(void)dp_fill_rect(gid, &r, 0x00FF0000U);
	r.left = 10;  r.top = 10;  r.right = 50;  r.bottom = 40;
	(void)dp_frame_rect(gid, &r, 0x0000FF00U, 2);
	(void)dp_line(gid, 0, DPM_H - 1, DPM_W - 1, 0, 0x000000FFU);
	(void)dp_put_argb(gid, 40, 30, img, 8, 8, 6, 0x00010203U);
	(void)dp_put_pixel(gid, 1, 1, 0x00FFFFFFU);
	r.left = -10;  r.top = -10;  r.right = DPM_W + 10;  r.bottom = 2;	/* cut to the picture */
	(void)dp_fill_rect(gid, &r, 0x00808080U);
	if ( dp_close(gid) != E_OK ) return 4708;
	if ( dp_close(gid) != E_ID ) return 4709;
	r.left = 0;  r.top = 0;  r.right = 4;  r.bottom = 4;
	if ( dp_fill_rect(gid, &r, 0) != E_ID ) return 4710;
	sum = dpm_sum(dpm_px);
	say("  svcprog: dpmem sum ", (INT)sum);
	if ( sum != (UW)arg[2] ) return 4711;
	for ( i = 0; i < DPM_H; i++ ) {
		if ( dpm_px[i * DPM_PITCH + DPM_W] != DPM_PAST ) return 4712;
	}
	return 0;
}

/* SP_PEEK: another program's part worked and watched */
/*
 * The metadata of the users' objects (the salt and the hash of their
 * passwords) is the system's alone: a program of an ordinary user may
 * not open, look at or copy the object of another user (arg[1..4]) nor
 * its own (arg[5..8]), which the system owns too
 */
LOCAL INT usrmeta( void )
{
	TS_UUID	u, copy;
	ID	key;
	INT	i;

	for ( i = 0; i < 2; i++ ) {
		memcpy(&u, &arg[1 + 4 * i], sizeof(u));
		key = ob_opn_obj(&u, OB_OP_ATRRD);
		if ( key > 0 ) (void)ob_cls_obj(key);
		if ( key != E_OACV ) return 1 + 10 * i;
		key = ob_opn_obj(&u, OB_OP_READ);
		if ( key > 0 ) (void)ob_cls_obj(key);
		if ( key != E_OACV ) return 2 + 10 * i;
		if ( ob_acc_obj(&u, OB_OP_ATRRD) != E_OACV ) return 3 + 10 * i;
		if ( ob_dup_obj(&u, NULL, &copy) >= E_OK ) {
			(void)ob_del_obj(&copy);
			return 4 + 10 * i;
		}
	}
	return 0;
}

/*
 * SP_LOGIN: logged in as a user of the administrators' group (arg[1..4],
 * password "ktest-sec4"), the process acts as that user without the
 * group; an empty password is refused it
 */
LOCAL INT loginas( void )
{
	TS_UUID	u;

	memcpy(&u, &arg[1], sizeof(u));
	if ( ob_login(&u, (CONST UB *)"wrong") != E_OACV ) return 1;
	if ( ob_login(&u, (CONST UB *)"ktest-sec4") != E_OK ) return 2;
	if ( ob_get_crd(&crd) != E_OK || !same_uuid(&crd.user, &u) ) return 3;
	if ( is_admin() ) return 4;
	if ( ob_set_pwd(&u, (CONST UB *)"") != E_PAR ) return 5;
	return 0;
}

/*
 * SP_BEHIND: started for a session left behind while another person's is
 * the active one (ktest_cred, the bounds between the sessions). arg[1]
 * is a process of the active session: it is not there for this one.
 * What is kept for the person at the machine is not worked from here:
 * the converter answers E_BUSY, the person's look setting arg[2] set to
 * arg[3] is kept and not applied (the test reads it unchanged), and the
 * whole sound's volume is refused, whether at the device's object or at
 * the setting.
 */
LOCAL INT behind( void )
{
	T_RPRC		rp;
	T_KCOUT		out;
	SDMixSet	m;
	TS_UUID		dev;
	UB		b[256];
	INT		kid, cnt = 0, first = 0, total = 0, r;
	SZ		asz = 0;
	ID		k;
	ER		er;

	if ( ts_ref_prc((ID)arg[1], &rp) != E_NOEXS ) return 1;
	if ( ts_ter_prc((ID)arg[1], TS_ABORT_TERM) != E_NOEXS ) return 2;
	kid = kc_open();
	if ( kid >= 0 ) {
		r = kc_hid_key(kid, 0x04, 0, 0, &out);		/* the A key, in 日本語 */
		cnt = kc_list(kid, b, (INT)sizeof(b), &cnt, &first, &total);
		kc_close(kid);
		if ( r != E_BUSY ) return 3;
		if ( cnt != E_BUSY ) return 4;
	}
	er = wm_set_look((UINT)arg[2], (UW)arg[3]);
	if ( er != E_OK && er != E_OACV ) return 5;
	cnt = 0;
	if ( ob_lst_obj(OB_T_DEVICE, OB_S_SOUND, NULL, &dev, 1, &cnt) >= E_OK && cnt > 0 ) {
		k = ob_opn_obj(&dev, OB_OP_R | OB_OP_WRITE);
		if ( k > 0 ) {
			memset(&m, 0, sizeof(m));
			m.what = SND_MIX_ALL;
			m.lv = m.rv = 1;
			er = ob_wri_rec(k, OB_SND_MIXSET, 0, &m, sizeof(m), &asz);
			ob_cls_obj(k);
			if ( er >= E_OK ) return 6;
		}
	}
	return 0;
}

LOCAL INT peek( void )
{
	TS_UUID		part;
	T_OBWPOS	wp;
	T_OBWOPE	op;
	T_OBNTF		req;
	T_OBNTMW	m;
	T_OBCRE		c;
	TS_UUID		ch;
	SZ		asz = 0;
	ID		kp, kpn, port;
	UW		ser1;
	INT		v;
	ER		er;

	memcpy(&part, &arg[1], sizeof(part));
	kp = ob_opn_obj(&part, OB_OP_READ | OB_OP_WRITE);
	if ( kp <= 0 ) return 1;
	memset(&op, 0, sizeof(op));
	op.op = OB_OPE_PUSH;
	er = ob_wri_rec(kp, OB_WR_OPE, 0, &op, sizeof(op), &asz);
	if ( arg[5] == 2 ) return ( er >= E_OK ) ? 0 : ( er == E_OACV ) ? 2 : 3;
	if ( arg[5] == 1 ) {
		if ( er != E_OACV ) return 2;
	} else if ( er < E_OK ) {
		return 3;
	}
	if ( ob_rea_rec(kp, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz) < E_OK ) return 4;
	kpn = ob_opn_obj(&wp.parent, OB_OP_READ | OB_OP_ATRRD);
	if ( kpn <= 0 ) return 5;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) return 6;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	if ( port <= 0 ) return 7;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CHANGE;
	req.flags = OB_N_WHO;
	er = ob_ntf_evt(kpn, OB_REC_ANY, &req, port);
	v = 0;
	if ( arg[5] == 1 ) {
		if ( er != E_OACV ) return 8;
		return ( ob_wri_rec(kp, OB_WR_STATE, 0, &v, sizeof(v), &asz) == E_OACV ) ? 0 : 9;
	}
	if ( er <= 0 ) return 10;
	/* its own write is not told back to it */
	if ( ob_wri_rec(kp, OB_WR_STATE, 0, &v, sizeof(v), &asz) < E_OK ) return 11;
	if ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, 300) != E_TMOUT ) return 12;
	if ( ts_rcv_msg(&msg, 20000) != E_OK ) return 13;
	/* the test writes the value twice: each told, with who wrote it, the serial moving on */
	if ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, 5000) < E_OK ) return 14;
	if ( asz != (SZ)sizeof(T_OBNTMW) || m.n.event != OB_E_CHANGE || m.n.recno != OB_WR_KIND ) return 15;
	if ( m.by != 0 || m.how != OB_BY_WRITE || m.n.serial == 0 ) return 16;
	ser1 = m.n.serial;
	if ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, 5000) < E_OK ) return 17;
	if ( asz != (SZ)sizeof(T_OBNTMW) || m.n.event != OB_E_CHANGE || m.n.serial == ser1 ) return 18;
	ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	ob_cls_obj(kpn);
	ob_cls_obj(kp);
	return 0;
}

/* A part of the panel pk: made from its kind and name, placed at x, y; its key */
LOCAL ID stick_part( ID pk, CONST char *name, CONST char *json, INT x, INT y, TS_UUID *u )
{
	T_OBCRE	c;
	T_OBMAP	m;
	ID	k;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_PART;
	c.name = (CONST UB *)name;		/* its label */
	c.json = (CONST UB *)json;
	for ( c.jsonsz = 0; json[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( ob_cre_obj(&c, u) < E_OK ) return E_OBJ;
	k = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( k <= 0 ) return E_OBJ;
	memset(&m, 0, sizeof(m));
	m.x = x;
	m.y = y;
	return ( ob_map_rec(k, 0, pk, &m) >= E_OK ) ? k : E_OBJ;
}

LOCAL INT stickapp( void )
{
	CONST char	*wj = "{\"rect\":[120,120,720,400],\"attr\":7}";
	CONST char	*pj = "{\"rect\":[0,0,380,200]}";
	TS_UUID		win, pnl, turn, memo, ch;
	T_OBCRE		c;
	T_OBMAP		m;
	T_OBNTF		req;
	T_OBNTMW	n;
	SZ		asz = 0;
	ID		kw, kp, kt, km, port;
	UD		ns = 0, until;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) return 2;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktstick";
	c.json = (CONST UB *)wj;
	for ( c.jsonsz = 0; wj[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( port <= 0 || ob_cre_obj(&c, &win) < E_OK ) return 3;
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_W);
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_PANEL;
	c.json = (CONST UB *)pj;
	for ( c.jsonsz = 0; pj[c.jsonsz] != '\0'; c.jsonsz++ ) ;
	if ( kw <= 0 || ob_cre_obj(&c, &pnl) < E_OK ) return 4;
	kp = ob_opn_obj(&pnl, OB_OP_R | OB_OP_W);
	memset(&m, 0, sizeof(m));
	m.x = 10;
	m.y = 10;
	if ( kp <= 0 || ob_map_rec(kp, 0, kw, &m) < E_OK ) return 5;
	kt = stick_part(kp, "turn", "{\"name\":\"turn\",\"tessronos\":{\"part\":{\"kind\":5,\"rect\":[0,0,80,24]}}}",
			20, 20, &turn);
	km = stick_part(kp, "memo", "{\"name\":\"memo\",\"tessronos\":{\"part\":{\"kind\":1,\"rect\":[0,0,160,24]}}}",
			20, 60, &memo);
	if ( kt <= 0 || km <= 0 ) return 6;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_DELETE;
	if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 7;
	req.events = OB_E_PRESS | OB_E_RELEASE | OB_E_CHANGE;
	req.flags = OB_N_WHO;
	if ( ob_ntf_evt(kt, OB_REC_ANY, &req, port) <= 0 ) return 8;
	(void)tm_putstring((CONST UB *)"ktstick: up\n");
	(void)ts_get_mono(&ns);
	until = ns + (UD)arg[1] * 1000000000ULL;
	for ( ;; ) {
		(void)ts_get_mono(&ns);
		if ( ns >= until ) return 1;
		memset(&n, 0, sizeof(n));
		if ( ob_rea_tmo(port, 0, 0, &n, sizeof(n), &asz, 500) < E_OK ) continue;
		if ( n.n.event == OB_E_CLOSE || n.n.event == OB_E_DELETE ) break;
		say("ktstick: told ", (INT)n.n.event);
		say("ktstick: by ", (INT)n.by);
		say("ktstick: how ", (INT)n.how);
	}
	ob_cls_obj(kt);
	ob_cls_obj(km);
	ob_cls_obj(kp);
	ob_cls_obj(kw);
	(void)ob_del_obj(&win);
	ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	return 0;
}

/*
 * SP_FUNC: 〈機能〉 from the side of the process that provides a function
 * (docs/design/10-display.md 10.11.4, tests/ktest/ktest_func.c and
 * ktest_funcdt.c). arg[1..4] the window's UUID, arg[5] what to do
 * (FN_M_*), arg[6] the call's number, arg[7] a flag of the step,
 * arg[8..11] another window's UUID, one that lends it nothing. The exit
 * code is 0, or the step that went otherwise.
 */
#define FN_M_ITEM	1	/* put item "kt.item", take the call OB_E_FUNC tells, end it once woken (tk_wup_tsk); arg[7] 1: take the item away */
#define FN_M_TAKE	2	/* take declared call arg[6], and try what it lends and what it does not */
#define FN_M_STRANGER	3	/* try to take call arg[6], not being its program: refused */
#define FN_M_CRASH	4	/* take it and fault */
#define FN_M_QUIT	5	/* take it and end without OB_FN_END */
#define FN_M_WINEND	6	/* take it and wait for the window to go */
#define FN_M_SBX	7	/* as FN_M_TAKE, shut out of the objects and the windows first */
#define FN_M_PROVIDE	8	/* a declared function's provider: take call arg[6], read the content, end with E_OK */

LOCAL ER fn_set( ID kw, INT call, UINT op, INT value )
{
	T_OBWFSET	s;
	SZ		asz = 0;

	memset(&s, 0, sizeof(s));
	s.call = call;
	s.op = op;
	s.value = value;
	return ob_wri_rec(kw, OB_WR_FCALL, 0, &s, sizeof(s), &asz);
}

/* A port of its own that needs no object made by name: a sandbox shut out of them keeps it */
LOCAL ID fn_port( void )
{
	T_OBCRE	c;
	TS_UUID	u;
	ID	k[2] = { 0, 0 };

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	c.sub = OB_S_QUEUE;
	return ( ob_cre_key(&c, OB_OP_R | OB_OP_W, k, &u) >= E_OK ) ? k[0] : E_OBJ;
}

/* The next notice of event in tmo ms, the others passed over */
LOCAL BOOL fn_told( ID port, UINT event, TMO tmo, T_OBNTM *out )
{
	T_OBNTM	m;
	SZ	asz = 0;

	while ( ob_rea_tmo(port, 0, 0, &m, sizeof(m), &asz, tmo) >= E_OK ) {
		if ( m.event == event ) {
			if ( out != NULL ) *out = m;
			return TRUE;
		}
	}
	return FALSE;
}

/* A UUID as text, as the metadata's "sub" takes it: n bytes put at out */
LOCAL INT fn_uuid_text( CONST TS_UUID *u, char *out )
{
	CONST char	*hex = "0123456789abcdef";
	INT		i, n = 0;

	for ( i = 0; i < 16; i++ ) {
		if ( i == 4 || i == 6 || i == 8 || i == 10 ) out[n++] = '-';
		out[n++] = hex[u->b[i] >> 4];
		out[n++] = hex[u->b[i] & 0x0F];
	}
	return n;
}

/*
 * The steps of a declared call once taken, from 10 up: what the call
 * lends is open to it, the rest of the window and the other window are
 * not, and after OB_FN_END the lending is gone but the keys opened stay
 */
LOCAL INT fn_lent( ID kw, INT call, CONST TS_UUID *win, CONST TS_UUID *other, BOOL sbx )
{
	T_OBWFCALL	fc[2];
	T_OBWCONT	ct;
	T_OBWOPE	op;
	T_OBNTF		req;
	T_OBCRE		c;
	TS_UUID		sub;
	UB		b[16];
	char		js[160];
	SZ		asz = 0;
	ID		kc, kq, ko, port, ks;
	INT		n;
	CONST char	*h;
	struct { T_OBWFUNC f; char name[8]; } it;

	if ( ob_rea_rec(kw, OB_WR_FCALL, 0, fc, sizeof(fc), &asz) < E_OK ) return 10;
	if ( asz != (SZ)sizeof(T_OBWFCALL) || fc[0].call != call || fc[0].state != OB_FN_RUN
	  || fc[0].pid != ts_get_pid() ) return 11;
	asz = 0;
	if ( ob_rea_rec(kw, OB_WR_CONTENT, 0, &ct, sizeof(ct), &asz) < E_OK || asz != (SZ)sizeof(ct) ) return 12;
	kc = ob_opn_obj(&ct.content, OB_OP_READ);
	if ( kc <= 0 ) return 13;
	kq = ob_opn_obj(&ct.reqq, OB_OP_WRITE);
	if ( kq <= 0 ) return 14;
	if ( ob_opn_obj(&ct.reqq, OB_OP_READ) != E_OACV ) return 15;	/* what is asked is the owner's to read */
	memset(&op, 0, sizeof(op));
	op.op = OB_OPE_PUSH;
	if ( ob_wri_rec(kw, OB_WR_OPE, 0, &op, sizeof(op), &asz) != E_OACV ) return 16;
	memset(&it, 0, sizeof(it));
	it.f.op = OB_FN_ADD;
	memcpy(it.f.code, "kt.no", 6);
	if ( ob_wri_rec(kw, OB_WR_FUNC, 0, &it, sizeof(it), &asz) != E_OACV ) return 17;
	/* the other window: nothing of it lent */
	ko = ob_opn_obj(other, OB_OP_READ);
	if ( sbx ) {
		if ( ko != E_OACV ) return 18;		/* the sandbox's: the objects are shut out */
	} else {
		if ( ko <= 0 ) return 18;
		asz = 0;
		if ( ob_rea_rec(ko, OB_WR_CONTENT, 0, b, sizeof(b), &asz) != E_OACV ) return 19;
		(void)ob_cls_obj(ko);
	}
	port = fn_port();
	if ( port <= 0 ) return 20;
	memset(&req, 0, sizeof(req));
	req.events = OB_E_DELETE | OB_E_CLOSE | OB_E_FUNC;
	if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 21;
	req.events = OB_E_KEY;
	if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) != E_OACV ) return 22;
	/* a window of its own under the window lent it */
	n = 0;
	for ( h = "{\"rect\":[10,10,110,60],\"hidden\":1,\"sub\":\""; *h != 0; h++ ) js[n++] = *h;
	n += fn_uuid_text(win, js + n);
	js[n++] = '"';
	js[n++] = '}';
	js[n] = 0;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)"ktfunc-sub";
	c.json = (CONST UB *)js;
	c.jsonsz = n;
	if ( ob_cre_obj(&c, &sub) < E_OK ) return 23;
	ks = ob_opn_obj(&sub, OB_OP_READ | OB_OP_WRITE);
	if ( ks <= 0 ) return 24;
	(void)ob_cls_obj(ks);
	(void)ob_del_obj(&sub);
	if ( sbx ) {
		/* an object of its own made by name: still shut out */
		memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		if ( ob_cre_obj(&c, &sub) != E_OACV ) return 25;
	}
	if ( fn_set(kw, call, OB_FN_STEP, 500) < E_OK ) return 26;
	asz = 0;
	if ( ob_rea_rec(kw, OB_WR_FCALL, 0, fc, sizeof(fc), &asz) < E_OK || fc[0].permille != 500 ) return 27;
	if ( fn_set(kw, call + 1000, OB_FN_STEP, 1) != E_NOEXS ) return 28;
	if ( fn_set(kw, call, OB_FN_END, E_OK) < E_OK ) return 29;
	/* the lending is over: the record and the content are not open to it; the keys it has are */
	asz = 0;
	if ( ob_rea_rec(kw, OB_WR_FCALL, 0, fc, sizeof(fc), &asz) != E_OACV ) return 30;
	if ( ob_opn_obj(&ct.content, OB_OP_READ) != E_OACV ) return 31;
	if ( fn_set(kw, call, OB_FN_STEP, 1) != E_NOEXS ) return 32;
	asz = 0;
	if ( ob_rea_rec(kc, 0, 0, b, sizeof(b), &asz) < E_OK || asz < 4 ) return 33;
	if ( b[0] != 'T' || b[1] != 'S' || b[2] != 'H' || b[3] != 'C' ) return 34;	/* SHC_MAGIC, little end first */
	(void)ob_cls_obj(kc);
	(void)ob_cls_obj(kq);
	(void)ob_cls_obj(port);
	return 0;
}

/*
 * A call taken on the window of key kw, said on the console as
 * "svcprog: func took <call> <code>", the content read and the call
 * ended with E_OK: what a declared function's program does
 */
LOCAL INT fn_provide( ID kw, INT call, CONST UB *code )
{
	T_OBWCONT	ct;
	char		line[96];
	char		d[12];
	SZ		asz = 0;
	ID		kc;
	INT		n = 0, i;
	UINT		u = ( call < 0 ) ? 0 : (UINT)call;
	CONST char	*h;

	if ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) return 4;
	for ( h = "svcprog: func took "; *h != 0; h++ ) line[n++] = *h;
	i = 0;
	do { d[i++] = (char)( '0' + u % 10 ); u /= 10; } while ( u != 0 );
	while ( i > 0 ) line[n++] = d[--i];
	line[n++] = ' ';
	for ( i = 0; code != NULL && code[i] != 0 && i < 32; i++ ) line[n++] = (char)code[i];
	line[n++] = '\n';
	line[n] = 0;
	(void)tm_putstring((CONST UB *)line);
	if ( ob_rea_rec(kw, OB_WR_CONTENT, 0, &ct, sizeof(ct), &asz) < E_OK ) return 5;
	if ( asz == (SZ)sizeof(ct) ) {
		kc = ob_opn_obj(&ct.content, OB_OP_READ);
		if ( kc <= 0 ) return 6;
		(void)ob_cls_obj(kc);
	}
	return ( fn_set(kw, call, OB_FN_END, E_OK) < E_OK ) ? 7 : 0;
}

/* The same on the window win: opened for it and closed after */
LOCAL INT fn_provide_on( CONST TS_UUID *win, INT call, CONST UB *code )
{
	ID	kw = ob_opn_obj(win, OB_OP_R | OB_OP_WRITE);
	INT	r;

	if ( kw <= 0 ) return 3;
	r = fn_provide(kw, call, code);
	(void)ob_cls_obj(kw);
	return r;
}

LOCAL INT fn_hexval( char c )
{
	if ( c >= '0' && c <= '9' ) return c - '0';
	if ( c >= 'a' && c <= 'f' ) return c - 'a' + 10;
	if ( c >= 'A' && c <= 'F' ) return c - 'A' + 10;
	return -1;
}

/* A UUID read from its text (dashes passed over): the bytes after it, NULL not one */
LOCAL CONST UB *fn_uuid_read( CONST UB *t, CONST UB *end, TS_UUID *u )
{
	INT	i = 0, hi, lo;

	while ( i < 16 && t + 1 < end ) {
		if ( *t == '-' ) { t++; continue; }
		hi = fn_hexval((char)t[0]);
		lo = fn_hexval((char)t[1]);
		if ( hi < 0 || lo < 0 ) return NULL;
		u->b[i++] = (UB)( ( hi << 4 ) | lo );
		t += 2;
	}
	return ( i == 16 ) ? t : NULL;
}

/*
 * The channel ch named for the program id with DT_RQ_TELL: the desktop
 * tells a "once" program the later calls there (DT_HOW_FUNC)
 */
LOCAL ER fn_tell( CONST char *id, CONST TS_UUID *ch )
{
	static UB	buf[sizeof(T_DTREQ) + 256];
	static T_DTANS	an;
	T_DTREQ		*rq = (T_DTREQ *)buf;
	T_OBCRE		c;
	TS_UUID		d, reply;
	char		t[40];
	SZ		asz = 0, il;
	ID		k, ka;
	INT		n;
	ER		er;

	if ( ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) != E_OK ) return E_NOEXS;
	n = fn_uuid_text(ch, t);
	t[n] = 0;
	for ( il = 0; id[il] != 0; il++ ) ;
	memset(buf, 0, sizeof(buf));
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &reply) != E_OK ) return E_NOMEM;
	ka = ob_opn_obj(&reply, OB_OP_READ | OB_O_NOWAIT);
	if ( ka <= 0 ) return ka;
	rq->req = DT_RQ_TELL;
	rq->seq = 1;
	rq->reply = reply;
	(void)dt_tail_put(buf + sizeof(T_DTREQ), &rq->tailsz, (SZ)sizeof(buf) - (SZ)sizeof(T_DTREQ),
			  DT_TAIL_NAME, (CONST UB *)id, il);
	(void)dt_tail_put(buf + sizeof(T_DTREQ), &rq->tailsz, (SZ)sizeof(buf) - (SZ)sizeof(T_DTREQ),
			  DT_TAIL_TEXT, (CONST UB *)t, n);
	k = ob_opn_obj(&d, OB_OP_WRITE);
	er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, rq, (SZ)sizeof(T_DTREQ) + (SZ)rq->tailsz, &asz) : (ER)k;
	if ( k > 0 ) (void)ob_cls_obj(k);
	if ( er >= E_OK ) {
		asz = 0;
		er = ob_rea_tmo(ka, 0, 0, &an, sizeof(an), &asz, 20000);
		if ( er == E_LIMIT && asz >= (SZ)sizeof(an) ) er = E_OK;	/* a tail after it */
		if ( er >= E_OK ) er = an.er;
	}
	(void)ob_cls_obj(ka);
	(void)ob_del_obj(&reply);
	return er;
}

/*
 * Started by the desktop for a declared function: the start-up argument
 * is a T_DTFUNC (ts/dtreq.h), not SP_FUNC's. The call is taken and ended
 * as FN_M_PROVIDE does. A function of code "once" names a channel of
 * DT_RQ_TELL for "ktfn-once" first, and after the first call waits up to
 * 60 s for one more told there (DT_HOW_FUNC: the window's UUID, the call
 * and the code, split by tabs), which it takes and ends the same way.
 */
LOCAL INT funcdt( void )
{
	static UB	got[sizeof(T_DTANS) + 256];
	T_DTFUNC	f;
	T_DTANS		*an = (T_DTANS *)got;
	T_OBCRE		c;
	TS_UUID		ch, win;
	CONST UB	*t, *end, *p;
	UB		code[DT_FUNC_CODE_MAX];
	SZ		asz, tl;
	ID		kt = 0;
	INT		r, call, i;
	BOOL		once;
	ER		er;

	memset(&f, 0, sizeof(f));
	memcpy(&f, arg, ( sizeof(f) < sizeof(arg) ) ? sizeof(f) : sizeof(arg));
	f.code[DT_FUNC_CODE_MAX - 1] = 0;
	once = (BOOL)( f.code[0] == 'o' && f.code[1] == 'n' && f.code[2] == 'c' && f.code[3] == 'e' && f.code[4] == 0 );
	if ( once ) {
		memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		if ( ob_cre_obj(&c, &ch) != E_OK ) return 40;
		kt = ob_opn_obj(&ch, OB_OP_READ | OB_OP_ATRRD);
		if ( kt <= 0 ) return 41;
		if ( fn_tell("ktfn-once", &ch) != E_OK ) return 42;
	}
	r = fn_provide_on(&f.win, f.call, f.code);
	if ( r != 0 || !once ) {
		if ( kt > 0 ) {
			(void)ob_cls_obj(kt);
			(void)ob_del_obj(&ch);
		}
		return r;
	}
	for ( ;; ) {
		asz = 0;
		er = ob_rea_tmo(kt, 0, 0, got, sizeof(got), &asz, 60000);
		if ( er < E_OK ) {
			r = 43;			/* nothing told in 60 s */
			break;
		}
		if ( asz < (SZ)sizeof(T_DTANS) || an->how != DT_HOW_FUNC ) {
			continue;		/* another of what the desktop tells */
		}
		t = dt_tail_get(got + sizeof(T_DTANS), an->tailsz, DT_TAIL_TEXT, &tl);
		if ( t == NULL ) {
			t = an->text;
			for ( tl = 0; tl < DT_TEXT_MAX && t[tl] != 0; tl++ ) ;
		}
		end = t + tl;
		memset(&win, 0, sizeof(win));
		p = fn_uuid_read(t, end, &win);
		if ( p == NULL || p >= end || *p != '\t' ) {
			r = 44;
			break;
		}
		for ( p++, call = 0; p < end && *p >= '0' && *p <= '9'; p++ ) call = call * 10 + ( *p - '0' );
		if ( p >= end || *p != '\t' ) {
			r = 45;
			break;
		}
		/* the code up to the tab before what the call works on */
		for ( p++, i = 0; p < end && i < DT_FUNC_CODE_MAX - 1 && *p != 0 && *p != '\t'; p++ ) code[i++] = *p;
		code[i] = 0;
		r = fn_provide_on(&win, call, code);
		break;
	}
	(void)ob_cls_obj(kt);
	(void)ob_del_obj(&ch);
	return r;
}

LOCAL INT funcs( void )
{
	TS_UUID		win, other;
	T_OBWFCALL	fc;
	T_OBNTM		m;
	T_OBNTF		req;
	SZ		asz = 0;
	ID		kw, port;
	INT		call = (INT)arg[6];
	INT		r;
	struct { T_OBWFUNC f; char name[16]; } it;

	memcpy(&win, &arg[1], sizeof(win));
	memcpy(&other, &arg[8], sizeof(other));
	if ( arg[5] == FN_M_SBX ) {
		/* as the desktop shuts a declared function's program in (tessronos.program.sandbox) */
		if ( ts_set_sbx(TS_SBX_OBJ | TS_SBX_WIN | TS_SBX_NET | TS_SBX_DEV | TS_SBX_PROC | TS_SBX_SYS,
				TS_SBX_REFUSE) < E_OK ) return 2;
	}
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_WRITE);
	if ( kw <= 0 ) return 3;
	switch ( arg[5] ) {
	  case FN_M_ITEM:
		port = fn_port();
		if ( port <= 0 ) return 4;
		memset(&req, 0, sizeof(req));
		req.events = OB_E_FUNC;
		if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 5;
		memset(&it, 0, sizeof(it));
		it.f.op = OB_FN_ADD;
		it.f.flags = OB_FN_SELECTION;
		memcpy(it.f.code, "kt.item", 8);
		memcpy(it.name, "\xE9\xA0\x85\xE7\x9B\xAE", 7);	/* 項目 */
		if ( ob_wri_rec(kw, OB_WR_FUNC, 0, &it, sizeof(it), &asz) < E_OK ) return 6;
		if ( !fn_told(port, OB_E_FUNC, 20000, &m) ) return 7;
		if ( m.recno != OB_WR_FCALL || m.code == 0 ) return 8;
		call = (INT)m.code;
		if ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) return 9;
		asz = 0;
		if ( ob_rea_rec(kw, OB_WR_FCALL, 0, &fc, sizeof(fc), &asz) < E_OK || asz != (SZ)sizeof(fc)
		  || fc.state != OB_FN_RUN || fc.pid != ts_get_pid() || fc.prog.d.hi != 0 || fc.prog.d.lo != 0 ) return 10;
		/*
		 * The call is kept running until the test, which calls the item
		 * again meanwhile and is refused, wakes the process: ended at once,
		 * the second call could come after it and be taken.
		 */
		if ( tk_slp_tsk(20000) != E_OK ) return 13;
		if ( fn_set(kw, call, OB_FN_END, E_OK) < E_OK ) return 11;
		if ( arg[7] == 1 ) {
			it.f.op = OB_FN_DEL;
			if ( ob_wri_rec(kw, OB_WR_FUNC, 0, &it, sizeof(it.f), &asz) < E_OK ) return 12;
		}
		(void)ob_cls_obj(port);
		r = 0;
		break;
	  case FN_M_TAKE:
	  case FN_M_SBX:
		/* before it is taken nothing is lent */
		asz = 0;
		if ( ob_rea_rec(kw, OB_WR_FCALL, 0, &fc, sizeof(fc), &asz) != E_OACV ) return 4;
		if ( fn_set(kw, call, OB_FN_STEP, 1) != E_OACV ) return 5;
		if ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) return 6;
		if ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) return 7;	/* taken again by its taker: as it was */
		r = fn_lent(kw, call, &win, &other, (BOOL)( arg[5] == FN_M_SBX ));
		break;
	  case FN_M_STRANGER:
		r = ( fn_set(kw, call, OB_FN_TAKE, 0) == E_OACV ) ? 0 : 4;
		break;
	  case FN_M_CRASH:
		if ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) return 4;
		*(volatile INT *)0 = 1;			/* a fault: it ends abnormally */
		r = 5;
		break;
	  case FN_M_QUIT:
		r = ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) ? 4 : 0;
		break;
	  case FN_M_WINEND:
		port = fn_port();
		if ( port <= 0 ) return 4;
		/* the window is lent once the call is taken: watched from then */
		if ( fn_set(kw, call, OB_FN_TAKE, 0) < E_OK ) return 5;
		memset(&req, 0, sizeof(req));
		req.events = OB_E_DELETE;
		if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 6;
		/* watched: said by the step, which the test waits for before it deletes the window */
		if ( fn_set(kw, call, OB_FN_STEP, 1) < E_OK ) return 9;
		if ( !fn_told(port, OB_E_DELETE, 20000, NULL) ) return 7;
		/* the window and its calls went with it */
		r = ( fn_set(kw, call, OB_FN_END, E_OK) == E_OK ) ? 8 : 0;
		(void)ob_cls_obj(port);
		break;
	  case FN_M_PROVIDE:
		r = fn_provide(kw, call, NULL);
		break;
	  default:
		r = 99;
		break;
	}
	(void)ob_cls_obj(kw);
	return r;
}

/*
 * SP_IDS: a program whose windows a script works by what it names their
 * panels, parts and menu items by (docs/design/10-display.md 10.11.5;
 * ktest_tacl's group taclid). See the list of modes at the top.
 */
#define ID_PANELS	3		/* panel 1 and panel 3 on "ktids", panel 2 on "ktids-dlg" */

/* What part i of a panel is: its number and its sheet, from its metadata */
typedef struct {
	ID	key;
	INT	num;
	INT	sheet;
} IDPART;

/* The number after "name": in the metadata text j, -1 none */
LOCAL INT id_meta_num( CONST UB *j, SZ n, CONST char *name )
{
	SZ	i, k, len = 0;
	INT	v = 0;
	BOOL	neg = FALSE;

	while ( name[len] != '\0' ) len++;
	for ( i = 0; i + len < n; i++ ) {
		for ( k = 0; k < len && j[i + k] == (UB)name[k]; k++ ) ;
		if ( k < len ) continue;
		i += len;
		if ( i < n && j[i] == '-' ) { neg = TRUE; i++; }
		if ( i >= n || j[i] < '0' || j[i] > '9' ) return -1;
		while ( i < n && j[i] >= '0' && j[i] <= '9' ) v = v * 10 + ( j[i++] - '0' );
		return neg ? -v : v;
	}
	return -1;
}

/* A line on the console: the words, then each of the n numbers after a space */
LOCAL void id_say( CONST char *w, CONST UB *s, INT n, INT v1, INT v2, INT v3 )
{
	char	b[128];
	INT	at = 0, k, vs[3];

	vs[0] = v1;
	vs[1] = v2;
	vs[2] = v3;
	while ( *w != '\0' && at < 60 ) b[at++] = *w++;
	while ( s != NULL && *s != 0 && at < 100 ) b[at++] = (char)*s++;
	for ( k = 0; k < n; k++ ) {
		char	d[12];
		INT	i = 0, neg = ( vs[k] < 0 );
		UINT	u = neg ? (UINT)-vs[k] : (UINT)vs[k];

		b[at++] = ' ';
		if ( neg ) b[at++] = '-';
		do { d[i++] = (char)( '0' + u % 10 ); u /= 10; } while ( u != 0 );
		while ( i > 0 ) b[at++] = d[--i];
	}
	b[at++] = '\n';
	b[at] = 0;
	(void)tm_putstring((CONST UB *)b);
}

/* A window of the program's: titled name, showing the object shows when it is not all nought */
LOCAL ER id_window( CONST char *name, CONST char *rect, CONST TS_UUID *shows, TS_UUID *win )
{
	char	j[160];
	INT	n = 0, i;
	T_OBCRE	c;
	BOOL	has = FALSE;

	for ( i = 0; i < 16; i++ ) {
		if ( shows->b[i] != 0 ) has = TRUE;
	}
	while ( *rect != '\0' ) j[n++] = *rect++;
	if ( has ) {
		CONST char *s = ",\"shows\":\"";

		while ( *s != '\0' ) j[n++] = *s++;
		n += fn_uuid_text(shows, j + n);
		j[n++] = '"';
	}
	j[n++] = '}';
	j[n] = 0;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_WINDOW;
	c.name = (CONST UB *)name;
	c.json = (CONST UB *)j;
	c.jsonsz = n;
	return ob_cre_obj(&c, win);
}

/* Panel num of the data box placed on the window kw at (x, y): its key */
LOCAL ID id_panel( CONST TS_UUID *box, INT num, ID kw, INT x, INT y )
{
	char	j[160];
	INT	n = 0;
	CONST char *s = "{\"tessronos\":{\"part\":{\"box\":\"";
	T_OBCRE	c;
	T_OBMAP	m;
	TS_UUID	u;
	ID	k;

	while ( *s != '\0' ) j[n++] = *s++;
	n += fn_uuid_text(box, j + n);
	s = "\",\"num\":";
	while ( *s != '\0' ) j[n++] = *s++;
	j[n++] = (char)( '0' + num );
	s = "}}}";
	while ( *s != '\0' ) j[n++] = *s++;
	j[n] = 0;
	memset(&c, 0, sizeof(c));
	c.type = OB_T_WINDOW;
	c.sub = OB_S_PANEL;
	c.json = (CONST UB *)j;
	c.jsonsz = n;
	if ( ob_cre_obj(&c, &u) < E_OK ) return E_OBJ;
	k = ob_opn_obj(&u, OB_OP_R | OB_OP_W);
	if ( k <= 0 ) return E_OBJ;
	memset(&m, 0, sizeof(m));
	m.x = x;
	m.y = y;
	return ( ob_map_rec(k, 0, kw, &m) >= E_OK ) ? k : E_OBJ;
}

/* The parts of panel pk opened and told to port with the id (panel << 12) + their place: how many */
LOCAL INT id_parts( ID pk, INT panel, ID port, IDPART *out, INT room )
{
	TS_UUID	pu;
	T_OBNTF	req;
	UB	j[2048];
	SZ	asz = 0;
	INT	i;

	for ( i = 0; i < room; i++ ) {
		if ( ob_rea_rec(pk, OB_WR_KIND + i, 0, &pu, sizeof(pu), &asz) < E_OK || asz < (SZ)sizeof(pu) ) break;
		out[i].key = ob_opn_obj(&pu, OB_OP_R);
		out[i].num = out[i].sheet = -1;
		if ( out[i].key <= 0 ) continue;
		asz = 0;
		if ( ob_get_atr(out[i].key, j, sizeof(j), &asz) >= E_OK && asz <= (SZ)sizeof(j) ) {
			out[i].num = id_meta_num(j, asz, "\"part\":");
			out[i].sheet = id_meta_num(j, asz, "\"sheet\":");
		}
		memset(&req, 0, sizeof(req));
		req.events = OB_E_RELEASE;
		req.id = (UINT)( ( panel << 12 ) + i );
		(void)ob_ntf_evt(out[i].key, OB_REC_ANY, &req, port);
	}
	return i;
}

LOCAL INT idsapp( void )
{
	static IDPART	parts[ID_PANELS][32];
	TS_UUID		box, def, shows, none, win, dlg, ch;
	INT		nparts[ID_PANELS], p, i;
	ID		kw, kd, kp[ID_PANELS], port;
	T_OBCRE		c;
	T_OBNTF		req;
	T_OBNTMW	n;
	SZ		asz = 0;
	UD		ns = 0, until;

	memcpy(&box, &arg[2], sizeof(box));
	memcpy(&def, &arg[6], sizeof(def));
	memcpy(&shows, &arg[10], sizeof(shows));
	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) return 2;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE);
	if ( port <= 0 ) return 3;
	if ( id_window("ktids", "{\"rect\":[120,120,660,400],\"attr\":7", &shows, &win) < E_OK ) return 4;
	memset(&none, 0, sizeof(none));
	if ( id_window("ktids-dlg", "{\"rect\":[680,140,960,300],\"attr\":7", &none, &dlg) < E_OK ) return 5;
	kw = ob_opn_obj(&win, OB_OP_R | OB_OP_W);
	kd = ob_opn_obj(&dlg, OB_OP_R | OB_OP_W);
	if ( kw <= 0 || kd <= 0 ) return 6;
	kp[0] = id_panel(&box, 1, kw, 0, 0);
	kp[1] = id_panel(&box, 3, kw, 370, 10);
	kp[2] = id_panel(&box, 2, kd, 0, 0);
	for ( p = 0; p < ID_PANELS; p++ ) {
		if ( kp[p] <= 0 ) return 7;
		nparts[p] = id_parts(kp[p], p, port, parts[p], 32);
	}
	memset(&req, 0, sizeof(req));
	req.events = OB_E_CLOSE | OB_E_DELETE | OB_E_PRESS;
	req.id = 0xF000;
	if ( ob_ntf_evt(kw, OB_REC_ANY, &req, port) <= 0 ) return 8;
	req.events = OB_E_CLOSE | OB_E_DELETE;
	if ( ob_ntf_evt(kd, OB_REC_ANY, &req, port) <= 0 ) return 9;
	(void)tm_putstring((CONST UB *)"ktids: up\n");
	(void)ts_get_mono(&ns);
	until = ns + (UD)arg[1] * 1000000000ULL;
	for ( ;; ) {
		(void)ts_get_mono(&ns);
		if ( ns >= until ) return 1;
		memset(&n, 0, sizeof(n));
		if ( ob_rea_tmo(port, 0, 0, &n, sizeof(n), &asz, 500) < E_OK ) continue;
		if ( n.n.event == OB_E_CLOSE || n.n.event == OB_E_DELETE ) break;
		if ( n.n.id == 0xF000 && n.n.event == OB_E_PRESS && n.n.code == 1 ) {
			/* the second button: the menu of the definition, its list filled */
			T_MNSEL	sel;
			ID	mid = 0;
			ER	er;

			if ( mn_cre_men(&def, &mid) < E_OK ) {
				(void)tm_putstring((CONST UB *)"ktids: no menu\n");
				continue;
			}
			(void)mn_set_lst(mid, &def, "kt.list", (CONST UB *)"alpha\0beta", 0, 2);
			memset(&sel, 0, sizeof(sel));
			er = mn_pop_men(mid, kw, n.n.x, n.n.y, n.n.when, &sel);
			if ( er >= E_OK ) id_say("ktids: chose ", sel.code, 2, (INT)sel.value, sel.index, 0);
			else id_say("ktids: chose nothing", NULL, 1, (INT)er, 0, 0);
			(void)mn_del_men(mid);
			continue;
		}
		p = (INT)( n.n.id >> 12 );
		i = (INT)( n.n.id & 0xFFF );
		if ( n.n.event == OB_E_RELEASE && p < ID_PANELS && i < nparts[p] ) {
			id_say(( p == 2 ) ? "ktids: dlg pushed" : ( p == 1 ) ? "ktids: side pushed" : "ktids: pushed",
			       NULL, 2, parts[p][i].num, parts[p][i].sheet, 0);
		}
	}
	for ( p = 0; p < ID_PANELS; p++ ) {
		for ( i = 0; i < nparts[p]; i++ ) {
			if ( parts[p][i].key > 0 ) ob_cls_obj(parts[p][i].key);
		}
		ob_cls_obj(kp[p]);
	}
	ob_cls_obj(kd);
	ob_cls_obj(kw);
	(void)ob_del_obj(&dlg);
	(void)ob_del_obj(&win);
	ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	return 0;
}

int main( void )
{
	SZ	n = ts_get_arg(arg, sizeof(arg));

	/* no argument: 100 and the error, or 200 and the size there was */
	if ( n < (SZ)( sizeof(UINT) * 8 ) ) {
		return ( n < 0 ) ? 100 - (INT)n : 200 + (INT)n;
	}
	/* started by the desktop for a declared function of 〈機能〉: its argument is a T_DTFUNC */
	if ( ( (CONST UB *)arg )[0] == 'T' && ( (CONST UB *)arg )[1] == 'S' && ( (CONST UB *)arg )[2] == 'F'
	  && ( (CONST UB *)arg )[3] == 'U' && ( (CONST UB *)arg )[4] == 'N' && ( (CONST UB *)arg )[5] == 'C'
	  && ( (CONST UB *)arg )[6] == '0' && ( (CONST UB *)arg )[7] == '1' ) {
		return funcdt();
	}
	switch ( arg[0] ) {
	  case SP_HOLD:	return hold();
	  case SP_NET:	return net();
	  case SP_MOUNT: return mount();
	  case SP_BLOCK: return block();
	  case SP_USER:	return user();
	  case SP_LIMITS: return limits();
	  case SP_OBPTR: return obptr();
	  case SP_BIGIO: return bigio();
	  case SP_WATCH: return watch();
	  case SP_KILLIO: return killio();
	  case SP_KFAULT: return kfault();
	  case SP_OBBIG: return obbig();
	  case SP_KILLOB: return killob();
	  case SP_TKOWN: return tkown();
	  case SP_TKHOLD: return tkhold();
	  case SP_TKATK: return tkatk();
	  case SP_KILLSUB: return killsub();
	  case SP_DROP:	return dropped();
	  case SP_PLACE: return placed();
	  case SP_KILLDRAW: return killdraw();
	  case SP_KILLMENU: return killmenu();
	  case SP_DTPTR: return dtptr();
	  case SP_CLOCK: return clockset();
	  case SP_PARALLEL: return parallel();
	  case SP_KILLWIN: return killwin();
	  case SP_PAUSEWIN: return pausewin();
	  case SP_FAULT: return faults();
	  case SP_FLTBACK: return fltback();
	  case SP_USBDEV: return usbdev();
	  case SP_DEVOB: return devob();
	  case SP_TRAY:	return tray();
	  case SP_SURF:	return surf();
	  case SP_PAN:	return pan();
	  case SP_RIGHTS: return rights();
	  case SP_CRED:	return credtest();
	  case SP_BGWAIT: return bgwait();
	  case SP_OBSTUCK: return obstuck();
	  case SP_ADMINASK: return adminask();
	  case SP_TONE:	return tone();
	  case SP_RECORD: return record();
	  case SP_SOLIM: return solim();
	  case SP_TCHURN: return tchurn();
	  case SP_SLICE: return slice();
	  case SP_SDNWIN: return sdnwin();
	  case SP_SDNBG: return sdnbg();
	  case SP_SDNSTUCK: return sdnstuck();
	  case SP_TVRTT: return tvrtt();
	  case SP_TVSVC: return tvsvc();
	  case SP_DPMEM: return dpmem();
	  case SP_FNFACE: return fnface(arg[1], arg[2]);
	  case SP_KCMANY: return kcmany(arg[1]);
	  case SP_USRMETA: return usrmeta();
	  case SP_LOGIN: return loginas();
	  case SP_BEHIND: return behind();
	  case SP_PEEK:	return peek();
	  case SP_STICK: return stickapp();
	  case SP_FUNC:	return funcs();
	  case SP_IDS:	return idsapp();
	  default:	return 101;
	}
}
