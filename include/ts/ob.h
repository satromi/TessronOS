/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ob.h
 *	Real objects of every kind and their basic operations (design 18)
 *
 *	Storage (files and volatile memory), devices, processes, channels
 *	and windows with their parts are all real objects: named by a UUID, opened into a key,
 *	read and written record by record, protected the same way. Which
 *	part of the peripheral kernel serves an object -- its manager -- is
 *	decided by the object's type and subtype; the name manager finds it
 *	and hands the call on, so a new kind of object is a new manager and
 *	not new system calls.
 *
 *	A process reaches these through the SVC gateway (class 7); code in
 *	the kernel calls them directly.
 */

#ifndef __TS_OB_H__
#define __TS_OB_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <ts/uuid.h>
#include <tk/errno.h>

/* ---------------------------------------------------------------- kinds */

/* Types */
#define OB_T_STORAGE	1		/* records kept somewhere */
#define OB_T_DEVICE	2
#define OB_T_PROCESS	3
#define OB_T_CHANNEL	4		/* messages between processes */
#define OB_T_WINDOW	5		/* a window, a panel, a menu or a part */

/* Subtypes */
#define OB_S_FILE	1		/* storage on a volume (TSFS) */
#define OB_S_MEMORY	2		/* storage in memory: shared memory, global names */
#define OB_S_GPUBO	3		/* storage: a BO of the GPU held as an object (include/ts/gpuapp.h) */
#define OB_S_DISK	1		/* device: blocks */
#define OB_S_CHAR	2		/* device: a stream */
#define OB_S_CLOCK	3		/* device: the clock */
#define OB_S_SOUND	4		/* device: sound, playing and recording */
#define OB_S_DEVLIST	5		/* device: the list of the devices */
#define OB_S_SYSTEM	6		/* device: the system itself */
#define OB_S_INPUT	7		/* device: a keyboard or a pointer, or the input they share */
#define OB_S_DISPLAY	8		/* device: a screen */
#define OB_S_GPIO	9		/* device: a bank of general purpose pins */
#define OB_S_USB	10		/* device: a device on a USB bus, hubs included */
#define OB_S_CAMERA	11		/* device: a camera (include/ts/cam.h) */
#define OB_S_VIDEODEC	12		/* device: a video decoder (include/ts/hevc.h) */
#define OB_S_POWER	13		/* device: what the firmware tells of power: a battery, the AC adapter, the lid, the power button */
#define OB_S_GPU	14		/* device: a GPU (the x64 PC: Intel's render and copy engines) */
#define OB_S_NET	15		/* device: the network adapters (x64: the list of them, the Wi-Fi) */
#define OB_S_QUEUE	1		/* channel: a queue of messages */
#define OB_S_SOCKET	2		/* channel: a socket of the network */
#define OB_S_STREAM	3		/* channel: one end of a pair of streams between processes */
#define OB_S_POLL	4		/* channel: keys waited on together (a poll set) */
#define OB_S_PRCLIST	1		/* process: the list of the processes, "proc" (obprc.c) */
#define OB_S_PRCFILE	2		/* process: what a process or the system is, as text in record 1 */
#define OB_S_PRCLINK	3		/* process: another name of one object, its one link in record 0 */
#define OB_S_PRCDIR	4		/* process: the descriptors of a process, a link for each */
#define OB_S_SESSION	5		/* process: a session, the people at the machine (obsess.c) */
#define OB_S_WINDOW	1		/* window: drawn in freely */
#define OB_S_PANEL	2		/* window: holds parts */
#define OB_S_MENU	3		/* window: a column of items */
#define OB_S_PART	4		/* window: a switch, a box, a selector */

/* What kind of object it is (T_OBREF.flags, T_OBCRE.flags) */
#define OB_F_VOLATILE	0x0001		/* gone when the system stops */
#define OB_F_VIRTUAL	0x0002		/* a device the manager makes itself */
#define OB_F_GLOBAL	0x0004		/* found by its name (ob_fnd_nam) */
#define OB_F_AUTOREF	0x0008		/* its store counts the links of its records */
/*
 * Memory: no name, not listed, reached only by a key handed on
 * (ob_dup_key), and gone by itself when no key is open on it, no
 * process has it mapped and nothing links to it -- shared memory
 * between processes (memfd_create of lib/libcxxrt, design 18.6)
 */
#define OB_F_TRANSIENT	0x0010
/*
 * T_OBREF.name, of the fixed form a program built before asks for: the
 * name did not fit and is cut at a whole letter; ob_ref_nam has it whole
 */
#define OB_F_NAMECUT	0x0020

/* ---------------------------------------------------------------- operations */

/*
 * What may be done to an object, one bit per basic operation. The
 * protection shows them as rwx; r, w and x stand for the groups below.
 */
#define OB_OP_READ	0x0001		/* read a data record */
#define OB_OP_ATRRD	0x0002		/* read the attributes, list the records */
#define OB_OP_WRITE	0x0004		/* write a data record, cut it short */
#define OB_OP_RECORD	0x0008		/* add or delete a record */
#define OB_OP_ATRWR	0x0010		/* write the attributes */
#define OB_OP_LINK	0x0020		/* count a virtual object in or out */
#define OB_OP_DELETE	0x0040		/* delete the object, end the process */
#define OB_OP_EXEC	0x0080		/* run the program, control the device */
#define OB_OP_PROT	0x0100		/* change the protection */

#define OB_OP_R		( OB_OP_READ | OB_OP_ATRRD )
#define OB_OP_W		( OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRWR \
			| OB_OP_LINK | OB_OP_DELETE )
#define OB_OP_X		OB_OP_EXEC
#define OB_OP_ALL	0x01FF

/* ob_opn_obj: do not wait (a channel that is full or empty) */
#define OB_O_NOWAIT	0x80000000

/*
 * ob_opn_obj: how a key to a stored object keeps others out while it is
 * open (BTRON's exclusive modes):
 *
 *	OB_O_EXCL	no other key that reads or writes the records opens
 *			the object; one that only reads the attributes
 *			(OB_OP_ATRRD alone, held to be told of changes) does
 *	OB_O_WEXCL	no other key opens it to write; keys that read open
 *			it (they see each record as the last change left it:
 *			ob_rpl_rec's whole, a write in place as far as it got)
 *	OB_O_NOEXCL	nobody kept out: other keys read it and write it
 *
 * Without any of them it is OB_O_NOEXCL, as BTRON has it: a key keeps
 * out only what the others' modes say. Each change of a record (a write,
 * a cut, ob_rpl_rec) is whole whoever else has the object open; a key
 * that makes several changes others are not to see half done asks for
 * OB_O_EXCL, and one that reads, changes and writes back what it read
 * asks for OB_O_WEXCL, so that no other writer comes between. A reader
 * may ask for OB_O_WEXCL too, to read every record as one version.
 * Keys of the other kinds of object take no notice of them.
 */
#define OB_O_EXCL	0x40000000
#define OB_O_WEXCL	0x20000000
#define OB_O_NOEXCL	0x10000000
#define OB_O_EXCLS	( OB_O_EXCL | OB_O_WEXCL | OB_O_NOEXCL )

/*
 * ob_opn_obj, the kernel's own: a writer kept open between its writes,
 * as an open file of the POSIX layer keeps its object (objfs.c). A key
 * opened later with OB_O_WEXCL does not count it as a writer, so that a
 * program of the system that reads, changes and writes back an object
 * (the code editor saving, xf_refresh, a copy) is not kept out while a
 * process has the file open; it is still kept out by such a key opened
 * before it, as any writer is, and by OB_O_EXCL. Each of its writes is
 * whole, as every write is. A reader kept open so (an open file read
 * only) keeps nobody out: a key opened later with OB_O_EXCL is let in,
 * and the kept reader's reads answer E_BUSY while that key is open, so
 * that the open file reads again through a key of its own, which waits.
 * Processes cannot ask for it.
 */
#define OB_O_KEPT	0x08000000

/*
 * The records of a sound device (design 18.7): record 0 says what it
 * is, record 1 is the PCM -- written, it plays; read, it gives what was
 * recorded -- and the rest are its attributes, each read or written
 * whole in the structures of include/ts/snd.h. Every opening is a
 * channel of its own, so several programs play at once.
 */
#define OB_SND_PCM	1		/* data number 0 */
#define OB_SND_INFO	2		/* SDPcmInfo, what each rate supports */
#define OB_SND_MODE	3		/* SDPcmMode */
#define OB_SND_CTL	4		/* SDPcmCtl: start, stop, record */
#define OB_SND_CNT	5		/* bytes processed since the start */
#define OB_SND_ENDCNT	6		/* stop after this many bytes */
#define OB_SND_BUFSZ	7		/* the PCM buffer's size */
#define OB_SND_STAT	8		/* SDStat */
#define OB_SND_SELIN	9		/* SDSel: the input */
#define OB_SND_SELOUT	10		/* SDSel: the output */
#define OB_SND_VOL	11		/* SDVol, the first of the levels: the rest follow
					   in the order of the data numbers, gain in and out,
					   main, treble, bass, PCM, beep, mic, line, CD,
					   music, aux 1, aux 2 */
#define OB_SND_OUTS	24		/* SDOut[]: "auto" and the outputs there are, in the
					   fixed form (ids and names cut, SND_OF_CUT), kept
					   for the programs that read it so */
#define OB_SND_OUTSEL	25		/* SDOutSel: the output chosen and the one playing,
					   in the fixed form (E_LIMIT when an id does not
					   fit); read only here: an output is chosen through
					   the system object's record 8 (OB_SYS_SOUND) */
#define OB_SND_MIX	26		/* SDMix: the whole's volume and the programs' */
#define OB_SND_MIXSET	27		/* SDMixSet written: a volume or a mute set */
#define OB_SND_MONITOR	28		/* SDMon: the channel records what is played */
#define OB_SND_MIXIN	29		/* SDMixIn: the microphone's volume, how it takes it, its level */
#define OB_SND_OUTV	30		/* SDOuts: the same as record 24, ids and names whole */
#define OB_SND_OUTSELV	31		/* SDOutSelV: the same as record 25, the ids whole; read only */
#define OB_SND_MIXV	32		/* SDMixes: the same as record 26, every program's name whole; read only */
#define OB_SND_NREC	33

/* A camera's records (include/ts/cam.h): record 1 its frames, the rest its attributes */
#define OB_CAM_FRAME	1		/* data number 0: T_CAMFRAME and the frame */
#define OB_CAM_INFO	2		/* T_CAMINFO */
#define OB_CAM_MODES	3		/* T_CAMMODE[] */
#define OB_CAM_MODE	4		/* T_CAMSETMODE: written, the mode is picked */
#define OB_CAM_STREAM	5		/* W: CAM_START or CAM_STOP */
#define OB_CAM_STAT	6		/* T_CAMSTAT */
#define OB_CAM_NREC	7

/*
 * The list of the processes, "proc" (ob_uuid_proc, OB_S_PRCLIST, design
 * 18.8): record 0 links to every process whose end has not been told
 * yet, each named by its number, to each session (OB_S_SESSION, named
 * as its owner) and to the files of the whole system (meminfo,
 * cpuinfo, stat, uptime, version, loadavg). A process or a session made
 * is told to whoever watches the list as OB_E_CHANGE on record 0, one
 * ended or gone as OB_E_EXIT, the notice naming it. Record 1 is a
 * table, a line for each of those processes after a line of the
 * names of the columns, the columns divided by tabs: the number, the
 * parent's, the state (R running, X ending, Z ended), the flags (s
 * the system needs it, e asked to end, k ended by force, - none),
 * the calls of its tasks under way in the kernel, its tasks, the
 * bytes mapped, the milliseconds its tasks have run, the number of
 * the user it acts for, the number of its session, its role and its
 * name, whole (a tab or a line feed in it as a space). A session's
 * record 0 links to its owner's user object, the owner's own object
 * in USRES and its processes; its metadata says its number, owner,
 * state, and when it logged in and was last locked
 * (tessronos.session), and a change of its state is told as
 * OB_E_CHANGE of record -1, its going as OB_E_EXIT. Each process links to exe (its
 * program, OB_S_PRCLINK), cmdline, status, statm, stat and maps
 * (OB_S_PRCFILE: Linux's text in record 1, the same as xmlTAD in
 * record 0) and fd (OB_S_PRCDIR: a link named by each descriptor's
 * number to the object it opens). All of them are read only.
 */
#define OB_PRC_LIST	0		/* links to the processes and the system's files */
#define OB_PRC_TABLE	1		/* the table of the processes */
#define OB_PRC_TEXT	1		/* OB_S_PRCFILE: its text */

/*
 * The records of the system object (ob_uuid_system, design 18.7): each
 * is "key value" lines of text (include/ts/conf.h), read to learn and,
 * where it may be, written to change.
 */
#define OB_SYS_INFO	1		/* the system, its processors and memory */
#define OB_SYS_POWER	2		/* write OFF or RESTART */
#define OB_SYS_DISPLAY	3		/* the screen */
#define OB_SYS_USB	4		/* the devices on the USB buses */
#define OB_SYS_SCHEME	5		/* the colour scheme; write its number */
#define OB_SYS_WALL	6		/* the wallpaper; write its object's UUID */
#define OB_SYS_NET	7		/* the network card and interface */
#define OB_SYS_SOUND	8		/* what plays sound */
#define OB_SYS_HW	9		/* the state of the hardware: temperature and clocks */
#define OB_SYS_LOG	10		/* the console's log: where it ends (tm_log_read reads it) */
#define OB_SYS_NOTE	11		/* システムの知らせ: the notices of failures (ts/sysnote.h) */
#define OB_SYS_NREC	12

/*
 * The records of an input device (OB_S_INPUT, design 18.7): each
 * keyboard and pointer on the bus, and 入力, the input they all feed,
 * which is there without any of them. Reading or writing the events
 * needs a key that may also control the device (OB_OP_EXEC, through
 * the record's own limit): what a person types is not everyone's to
 * read, nor to make up.
 *
 * Reading OB_IN_EVENTS gives, as T_HIDEV (include/ts/hid.h), what the
 * device reported since this key last read -- on 入力, every device's
 * and what was put in -- as a copy: the window manager still receives
 * all of it. Writing T_HIDEV puts them in as if the device had
 * reported them (how a test or a remote input drives the layers above).
 */
#define OB_IN_EVENTS	1
#define OB_IN_STATE	2		/* text: the kind, where the pointer is, the counts */
#define OB_IN_ATTR	3		/* 入力 only: T_HIDATTR, how the input is taken */
#define OB_IN_NREC	3		/* a device's records; 入力 has one more */

/*
 * The records of the screen (OB_S_DISPLAY): record 1 is "key value"
 * text -- SIZE, DEPTH, MODES, DRIVER -- and written "WIDTHxHEIGHT" it
 * sets the screen to that size where the hardware can (E_NOSPT where
 * it cannot). Record 2 is the pixels, rows of four bytes a pixel
 * (XRGB8888), read only, and only with a key that may also control the
 * device (OB_OP_EXEC).
 */
#define OB_DSP_MODE	1
#define OB_DSP_PIXELS	2
#define OB_DSP_NREC	3

/*
 * The record of a bank of general purpose pins (OB_S_GPIO): a line
 * "pin direction value pull" for each pin -- direction in, out, or
 * alt<n> for a pin given to one of the chip's functions; pull up, down,
 * none, or - where the bank cannot say. Writing such lines sets the
 * pins, a field of - leaving that part as it is. A pin a driver of the
 * kernel uses has "kernel" after it and is not set (E_BUSY). A change
 * of an input pin is told as OB_E_CHANGE on the record, the pin in the
 * notice's code and its value in x.
 */
#define OB_GPIO_PINS	1
#define OB_GPIO_NREC	2

/* The record of a device on the USB bus (OB_S_USB): "key value" text of what it is */
#define OB_USB_INFO	1
#define OB_USB_NREC	2

/*
 * A power device (OB_S_POWER, the x64 PC's ACPI): record 1 its state as
 * "key value" lines, told as OB_E_CHANGE on record 1 when it changes
 */
#define OB_PW_STATE	1
#define OB_PW_NREC	2

/*
 * A GPU (OB_S_GPU, "gpu0", the fixed UUID of gpuapp.h): record 1 its
 * state as "key value" lines (BACKEND registered or none, KIND, FEATURE,
 * then what the backend adds: what it is, whether it runs, its engines'
 * jobs and resets, compositing), told as OB_E_CHANGE on record 1 when a
 * backend registers or goes and when the backend's lines change. There
 * on every machine, with BACKEND none while no GPU is registered.
 */
#define OB_GP_STATE	1
#define OB_GP_NREC	2

/*
 * The network adapters (OB_S_NET, the x64 PC): "netadp", record 1 the
 * adapters as "key value" lines (the one in use, the one chosen, each
 * with its link); the Wi-Fi "wlan0", record 1 its state (written: a
 * command, SCAN, CONNECT, DISCONNECT), record 2 the networks the last
 * scan found. A change is told as OB_E_CHANGE on the record.
 */
#define OB_NET_STATE	1
#define OB_NET_SCAN	2
#define OB_NET_NREC	3

/* The random source (乱数, OB_S_CHAR): read, random bytes; written, stirred in */
#define OB_RND_DATA	1
#define OB_RND_NREC	2

/*
 * A channel: writing record 0 sends one message, reading it takes one.
 * A message is as long as it is written. What a channel holds is bounded
 * by bytes, not by messages: the messages written and not yet read take
 * at most OB_CH_BYTES, as a socket's buffer bounds what it holds. A
 * writer waits for room (E_TMOUT with OB_O_NOWAIT); a message longer than
 * the whole room is refused (E_LIMIT) rather than cut. A reader with less
 * room than the message is not given part of it: E_LIMIT, *p_asize the
 * message's length, and the message stays first, to be read again with
 * room enough (as recvmsg tells MSG_TRUNC).
 */
#define OB_CH_BYTES	( 1024 * 1024 )	/* bytes the messages waiting on a channel take */
/*
 * Record OB_CH_FROM of a queue, read only: an ID, the process that wrote
 * the message the last read took (0 the kernel), so that a reader that
 * acts on what it is asked knows who asked without taking the asker's
 * word for it. It is the channel's, not the key's: a queue that more
 * than one task reads cannot tell which read it was.
 *
 * A queue told OB_E_CHANGE on record 0 (ob_ntf_evt) is told once each
 * time a message comes after a read of it found nothing (E_TMOUT), as
 * the edges of design 8.8.1 are: the reader that is told reads until
 * it finds nothing again. Asked for once, it is told for as long as the
 * queue is there.
 */
#define OB_CH_FROM	1

/*
 * A socket (OB_S_SOCKET, design 18.8): there from so_socket or so_accept
 * until so_close or the end of the process that made it, and owned by
 * that process's user. Record 0 says what it is, as xmlTAD, with a link
 * to the process. Record 1 is the data, a stream as a channel's record
 * 0 is a queue: reading it receives, writing it sends, and each waits
 * as the channel does unless the key was opened with OB_O_NOWAIT
 * (E_TMOUT: nothing there, or no room). Its size is what has come in
 * and not been read. The metadata's "socket" member tells its number,
 * process, family, type, protocol, the two ends and its state.
 * Deleting the object closes the socket.
 */
#define OB_SK_DATA	1
#define OB_SK_NREC	2

/*
 * A stream (OB_S_STREAM, design 18.8): one end of a pair. ob_cre_obj of
 * OB_T_CHANNEL with sub OB_S_STREAM makes both ends and answers the
 * first; the state of an end names the other (OB_ST_STATE). What one end
 * writes the other reads, bytes in order, as a socket of AF_UNIX and
 * SOCK_STREAM carries them. Neither end has a name, and no box links to
 * it: the processes that hold keys to it show it in their record 0.
 *
 * Record 1 (OB_ST_DATA) is the bytes. Read, those that came, at most
 * what was asked; 0 bytes once the other end is closed, or writes no
 * more, and everything is read. Written, they go to the other end;
 * E_IO when it is closed or this end said it writes no more. Each waits
 * unless the key was opened with OB_O_NOWAIT (E_TMOUT: nothing there, or
 * no room at all); a write that does not wait puts in what there is room
 * for. ob_rea_tmo waits up to its time.
 *
 * Record 2 (OB_ST_STATE): read, a T_OBSTSTAT; written, an INT: OB_SHUT_WR,
 * this end writes no more and the other end reads the end after what is
 * there.
 *
 * Record 3 (OB_ST_MSG): the bytes with keys carried beside them, as
 * SCM_RIGHTS carries descriptors. The buffer is a T_OBSTMSG with room
 * entries of key[], the bytes after them (OB_STM_DATA); *p_asize is the
 * bytes moved, the head not counted. Written, nkey keys go with the first
 * of the bytes (at least one byte): each must be the writer's, and the
 * reader is given a key of its own to the same opened object, with the
 * same operations and never more. A key of the pair itself is refused
 * (E_PAR). Read, the keys that came with the bytes read become the
 * reader's (nkey of them, with what they are keys of), and those beyond
 * room are let go (lost). A read stops before bytes that came with keys
 * of their own, so that keys never come later than their bytes. Keys
 * never read -- the end closed first, or the bytes read as record 1 --
 * are let go, and what they held open with them. flags say whether to
 * wait (OB_STM_WAIT, OB_STM_NOWAIT); 0 waits as the key says.
 *
 * When bytes come to be read, room comes to be written or the other end
 * goes, OB_E_CHANGE is told on record OB_ST_DATA.
 *
 * An end goes when its last key is closed, and also, never opened, when
 * the process that made the pair ends; the end of a process closes its
 * keys. The protection is the maker's, rw------- unless one was given.
 */
#define OB_ST_DATA	1
#define OB_ST_STATE	2
#define OB_ST_MSG	3
#define OB_ST_NREC	4

#define OB_ST_BUF	( 128 * 1024 )	/* bytes an end holds for its reader */
#define OB_ST_KEY_MAX	253		/* keys one write carries */
#define OB_ST_KEY_HELD	1024		/* keys waiting in one end */

#define OB_SHUT_WR	1

#define OB_SS_PEER	0x0001		/* the other end is there */
#define OB_SS_EOF	0x0002		/* nothing more will come: the other end is gone or writes no more */
#define OB_SS_SHUT	0x0004		/* this end writes no more */

typedef struct {
	TS_UUID	peer;			/* the other end; 0 once it is gone */
	UINT	flags;			/* OB_SS_* */
	INT	nkey;			/* keys waiting to be read */
	UD	ready;			/* bytes there to be read */
	UD	room;			/* bytes that may be written now */
} T_OBSTSTAT;

#define OB_STM_WAIT	0x0001
#define OB_STM_NOWAIT	0x0002

typedef struct {
	ID	key;
	UINT	type;			/* read: what it is a key of, OB_T_* */
	UINT	sub;			/* and OB_S_* (0: the manager takes any) */
} T_OBSTKEY;

typedef struct {
	UINT	flags;			/* OB_STM_* */
	INT	room;			/* entries of key[] */
	INT	nkey;			/* written: keys carried; read: keys that came */
	INT	lost;			/* read: keys that came without room, let go */
	T_OBSTKEY key[];
} T_OBSTMSG;

#define OB_STM_HEAD(room)	( sizeof(T_OBSTMSG) + sizeof(T_OBSTKEY) * (SZ)(room) )
#define OB_STM_DATA(m)		( (UB *)(m) + OB_STM_HEAD((m)->room) )

/*
 * A poll set (OB_S_POLL, design 18.8): keys of the process's watched
 * together, and a wait for those of them that are ready, as epoll waits
 * for descriptors. It has no name and a process makes it with
 * ob_cre_key; it goes with its last key. Only a key to an object whose
 * manager can say what holds for it is taken:
 * an end of a stream for now (E_NOSPT otherwise), and only one that may
 * read or write.
 *
 * Record 1 (OB_PL_REC) written: T_OBPLCTL entries, done in turn up to
 * the first that fails, whose error comes back (*p_asize the bytes of
 * those done). OB_PL_ADD puts a key in, with the events asked and a
 * value of the caller's (E_OBJ when it is there already), OB_PL_MOD
 * changes them, OB_PL_DEL takes it out (E_NOEXS when it is not there).
 * A key is named by itself: a key closed is out of the set once its
 * object goes, and a key of the same number that opens another object
 * is another key. OB_PL_CLEAR takes every key out; OB_PL_WAKE makes the
 * wait under way, or the next one, come back at once with nothing.
 *
 * Record 1 read: T_OBPLEV entries, one for each key ready, as many as
 * there is room for up to OB_PL_MAXEV, with what holds of what was
 * asked (OB_PL_ERR and OB_PL_HUP always) and the caller's value. ob_rea_tmo waits up to its
 * time for one (E_TMOUT); a read that may not wait does not wait.
 * After OB_PL_WAKE it comes back E_OK with none (*p_asize 0).
 *
 * A key is told again and again while it stays ready (level), unless
 * OB_PL_ET asks it once each time it changes (edge); with OB_PL_ONESHOT
 * it is told once and then not until OB_PL_MOD asks again. The bits
 * are those of epoll.
 */
#define OB_PL_REC	1
#define OB_PL_NREC	2
#define OB_PL_MAXEV	32		/* keys one read gives at most */

#define OB_PL_IN	0x0001		/* there is something to read, or the end */
#define OB_PL_OUT	0x0004		/* there is room to write */
#define OB_PL_ERR	0x0008
#define OB_PL_HUP	0x0010		/* the other end is gone, or both directions are shut */
#define OB_PL_RDHUP	0x2000		/* nothing more will come */
#define OB_PL_ONESHOT	0x40000000
#define OB_PL_ET	0x80000000

#define OB_PL_ADD	1
#define OB_PL_DEL	2
#define OB_PL_MOD	3
#define OB_PL_CLEAR	4
#define OB_PL_WAKE	5

typedef struct {
	INT	op;			/* OB_PL_ADD ... */
	ID	key;
	UINT	events;			/* OB_PL_* asked */
	UINT	resv;
	UD	data;			/* given back with the key when it is ready */
} T_OBPLCTL;

typedef struct {
	UINT	events;			/* OB_PL_* that hold */
	UINT	resv;
	UD	data;
} T_OBPLEV;

/* ---------------------------------------------------------------- records */

/* Record types: the BTRON numbers */
#define OB_RT_LINK	0
#define OB_RT_TAD	1		/* xmlTAD */
#define OB_RT_FFUSEN	7
#define OB_RT_MFUSEN	8
#define OB_RT_PROG	9		/* an executable */
#define OB_RT_DATABOX	10
#define OB_RT_FONT	11
#define OB_RT_DICT	12
#define OB_RT_SYSDATA	15		/* bytes with no type declared */

typedef struct {
	INT	recno;
	UINT	rt;			/* OB_RT_* */
	UINT	sub;
	UD	size;
} T_OBREC;

#define OB_REC_ANY	(-1)		/* ob_ntf_evt: every record */
#define OB_REC_END	(-1)		/* ob_trs_rec: added after the last */

/*
 * The records of a window (design 18.13). What follows the state
 * depends on the subtype: a switch's two looks, a menu's items (one a
 * record, the item's state in the record's subtype), a panel's links
 * to the parts placed on it.
 */
#define OB_WR_DRAW	0		/* xmlTAD: what the window shows */
#define OB_WR_SHAPE	1		/* xmlTAD figure: its outline */
#define OB_WR_PLACE	2		/* T_OBWPOS */
#define OB_WR_STATE	3		/* a part's value: an INT, or a box's text */
#define OB_WR_KIND	4		/* the first of the subtype's own */

#define OB_WR_OFF	4		/* a switch: how it looks released */
#define OB_WR_ON	5		/* and pressed */

/*
 * A panel of tags: record OB_WR_TAGS of its part, read only, the tags
 * that can be seen now -- the upper row and the lower row of the upper
 * tag shown -- one T_OBTAG each, in the window's work area as the
 * notices have it. An upper tag with a lower row has the number of the
 * tag of that row it stands for, so two may have the same number; the
 * one under a point is the one whose rectangle holds it. Empty on a
 * part of any other kind.
 */
#define OB_WR_TAGS	5
typedef struct {
	INT	num;			/* the tag's number, 1 up */
	INT	left, top, right, bottom;	/* the box of its name: what a press is taken in */
	INT	fleft, ftop, fright, fbottom;	/* the tag as drawn, its frame, up to the sheet it joins */
	UINT	flags;			/* OB_TAG_* */
} T_OBTAG;
#define OB_TAG_OFF	0x0001		/* it cannot be chosen (inact) */
#define OB_TAG_MAX	32		/* tags a reader first gives room for: OB_WR_TAGS answers all of them, and a longer list is read again */

/* A menu item's state, in its record's subtype */
#define OB_MI_GREY	0x0001		/* shown, but cannot be chosen */
#define OB_MI_TICK	0x0002		/* shown with a mark */
#define OB_MI_LINE	0x0004		/* a line between items */
#define OB_MI_SUB	0x0008		/* opens a menu beside it */
#define OB_MI_NOW	0x0010		/* the one in use now: its words underlined */

/* Where a window is: record OB_WR_PLACE */
#define OB_WP_SHOWN	0x0001
#define OB_WP_OFF	0x0002		/* a part: shown, but it cannot be worked */
#define OB_WP_FOCUS	0x0004		/* a box: the keys go to it (written: given them; read: has them); a window: read, has them */
#define OB_WP_FULL	0x0008		/* a window: in full screen (wm_full); written: put in it, or out of it when not set, the rectangle not looked at */
typedef struct {
	TS_UUID	parent;			/* the window it is in; 0 the screen */
	INT	left, top, right, bottom;	/* its outer edge */
	INT	z;			/* 0 nearest the viewer */
	UINT	flags;			/* OB_WP_* */
	/* its work area, as the screen has it; read only: a write moves the outer edge */
	INT	wleft, wtop, wright, wbottom;
	INT	sw, sh;			/* the screen's size; read only */
} T_OBWPOS;

/*
 * Links dropped on a window (design 16.5.21, 18.14): record OB_WR_DROP
 * of a plain window, the latest drop, told with OB_E_DROP. Only a
 * window someone has asked OB_E_DROP of takes drops; the first process
 * that asked is the taker. The taker is granted, for each object
 * dropped, what the one who dropped it may do to it, but never to
 * delete it, run it or change its protection (OB_DROP_OPS): it opens the
 * object by its UUID with those rights whatever its own credentials
 * say, as long as it runs. What the objects link to further is opened
 * with the taker's own credentials.
 *
 * Links carried out of another process's window (wm_obj_drop_for) grant
 * nothing: both processes must be able to read the object, and ops says
 * what both may do.
 *
 * Read, the record is a T_OBDROP whose v[] holds n entries, as many as
 * were let go, and after them the words of the links (each entry says
 * where its name, relationship and applist are, from the end of v[n],
 * and how long; each ends in 0): OB_DROP_SIZE(n) + strsz bytes.
 * ob_drop_name, ob_drop_rel and ob_drop_applist find them. A program reads it whole (in
 * memory of its own: ob_drop_read, ts/obdrop.h); one that reads less has
 * the first links. Written with a T_OBDRANS, it is answered: the one who
 * dropped is told whether it was taken, on the message line; a drop
 * refused takes its grants back.
 *
 * Letters carried out of a text and let go over a window are a drop as
 * well, with no links (n is 0) and the letters, one line of UTF-8 of any
 * length and its terminator, where v[] would be (OB_DROP_LETTERS). Only
 * a window someone has asked OB_E_TEXT of (beside OB_E_DROP) takes them;
 * (x, y) is then the corner of the outline that was carried, as the
 * letters go in where it stood.
 */
#define OB_WR_DROP	4		/* a plain window: the latest drop */
#define OB_WR_BARS	5		/* a plain window: its scroll bars, T_OBWBARS */
#define OB_WR_CAND	6		/* a plain window: the candidates the system lists for it, T_OBWCAND */
#define OB_DROP_MSG	128		/* bytes of what an answer says */
#define OB_DROP_OPS	( OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRWR | OB_OP_LINK )

typedef struct {
	TS_UUID	target;			/* the object the link points at */
	TS_UUID	vobjid;			/* the link itself */
	UINT	ops;			/* what the taker was granted: OB_OP_*, 0 nothing */
	UINT	name_at, name_len;	/* the name the link shows: where in the words, how long */
	UINT	rel_at, rel_len;	/* its relationship */
	UINT	appl_at, appl_len;	/* its applist */
	INT	left, top, right, bottom;	/* its box where it was */
	UINT	frcol, chcol, tbcol, bgcol;	/* 0x00rrggbb */
	INT	chsz;
	UINT	disp;			/* what it shows: TAD_D_* */
} T_OBDROPV;

typedef struct {
	UINT	seq;			/* counts the drops on this window */
	INT	n;			/* entries of v[] */
	INT	x, y;			/* where it was let go, in the work area */
	UINT	mods;			/* the keys held then */
	TS_UUID	from;			/* the window it came from; 0 none said */
	TS_UUID	fromobj;		/* the object that window shows (the record the
					   links are in); 0 none said */
	UINT	strsz;			/* bytes of the links' words after v[n] */
	T_OBDROPV v[];			/* n links; with none, the letters instead */
} T_OBDROP;

/* The bytes of a drop of n links (before their words), and the letters of a drop of letters (n 0) */
#define OB_DROP_SIZE(n)		( sizeof(T_OBDROP) + sizeof(T_OBDROPV) * (SZ)(n) )
#define OB_DROP_LETTERS(d)	( (UB *)(d)->v )
#define OB_DROP_WORDS(d)	( (UB *)&(d)->v[(d)->n] )

/* A word of entry i of a drop read whole: its bytes, ending in 0 ("" when it has none), and *p_len */
static __inline__ CONST UB *ob_drop_word( CONST T_OBDROP *d, UINT at, UINT len, SZ *p_len )
{
	if ( p_len != NULL ) *p_len = 0;
	if ( len == 0 || (SZ)at + (SZ)len >= (SZ)d->strsz || OB_DROP_WORDS(d)[at + len] != 0 ) {
		return (CONST UB *)"";
	}
	if ( p_len != NULL ) *p_len = (SZ)len;
	return OB_DROP_WORDS(d) + at;
}
#define ob_drop_name(d, i, pl)		ob_drop_word((d), (d)->v[i].name_at, (d)->v[i].name_len, (pl))
#define ob_drop_rel(d, i, pl)		ob_drop_word((d), (d)->v[i].rel_at, (d)->v[i].rel_len, (pl))
#define ob_drop_applist(d, i, pl)	ob_drop_word((d), (d)->v[i].appl_at, (d)->v[i].appl_len, (pl))

/*
 * A word put after the entries of a drop being made: words is where they
 * start, *p_strsz how many bytes there are already, cap the room; the
 * entry's at and len set. E_LIMIT when the room does not hold it.
 */
static __inline__ ER ob_drop_put( UB *words, UINT *p_strsz, SZ cap, CONST UB *s, SZ len,
				  UINT *p_at, UINT *p_len )
{
	SZ	i;

	if ( s == NULL ) len = 0;
	else if ( len < 0 ) for ( len = 0; s[len] != 0; len++ ) ;
	*p_at = *p_strsz;
	*p_len = (UINT)len;
	if ( len == 0 ) {
		return E_OK;
	}
	if ( (SZ)*p_strsz + len + 1 > cap ) {
		return E_LIMIT;
	}
	for ( i = 0; i < len; i++ ) words[*p_strsz + i] = s[i];
	words[*p_strsz + len] = 0;
	*p_strsz += (UINT)( len + 1 );
	return E_OK;
}

#define OB_DR_ACCEPT	1
#define OB_DR_REFUSE	2
typedef struct {
	UINT	seq;			/* the drop answered */
	UINT	answer;			/* OB_DR_* */
	UB	msg[OB_DROP_MSG];	/* said on the message line; "" the usual words */
} T_OBDRANS;

/*
 * A question before links are let go on a window (wm_obj_ask): whether
 * it would take them where the hand is, asked of a program that makes the
 * objects only once they would be taken. It is told OB_E_ASK on the
 * record OB_WR_ASK of a plain window, code the question's number, x and
 * y where the hand is in the work area, mods the keys held; it answers by
 * writing a T_OBDRANS of that number to OB_WR_ASK (OB_DR_ACCEPT: it would
 * take links there; OB_DR_REFUSE: not, msg is not said). Only a window
 * someone has asked OB_E_ASK of (beside OB_E_DROP) is asked; one not
 * answered in a while is taken to have refused. The record is written
 * only: nothing is read from it.
 * A question about letters (wm_obj_ask_text), before letters carried out
 * of another program's window are let go there as a move, has
 * OB_ASK_LETTERS in mods: whether it would take letters there
 * (OB_E_TEXT). Only a window someone has asked OB_E_ASK of beside
 * OB_E_TEXT is asked it.
 */
#define OB_WR_ASK	7
#define OB_ASK_LETTERS	0x00040000

/*
 * An operation (docs/design/10-display.md 10.11.1): record OB_WR_OPE
 * of a part, a panel, a menu or a window, written only (nothing is read
 * from it), with a T_OBWOPE and, for OB_OPE_TEXT, the letters after it.
 * The window manager works it on the same path as the person's press
 * on the screen: the part is drawn as it would be, and the notices that
 * follow (OB_E_PRESS, OB_E_RELEASE, OB_E_CHANGE, OB_E_CLOSE) are those a
 * press would raise, so the program the part is of tells them from the
 * person's only by asking who did it (OB_N_WHO). The keys and the front
 * stay where they are.
 *
 *   OB_OPE_PUSH	a part pressed and let go over its middle: a switch
 *			turned, a button pushed. On a menu, the item value
 *			(0 up, as its record OB_WR_KIND + value) chosen: one
 *			with a menu under it opens that, held open, as a
 *			click on its row does. On a panel, its part value
 *			(0 up, as its link record).
 *   OB_OPE_CHOOSE	the choice value made of a part of several: a switch
 *			of several (its number, 1 up), a list, a pop-up's
 *			name, a tag, a slider's value
 *   OB_OPE_TEXT	a box's text set to the letters after the structure
 *			(UTF-8, up to a nought or the end of what is written)
 *   OB_OPE_CLOSE	a window asked to close, as its close box asks it. On
 *			a menu, put away as Esc or a press off it puts it
 *			away: nothing chosen
 *   OB_OPE_MENU	a window's menu asked for, as the person's right
 *			button on the middle of its work area asks for it:
 *			the program is told that press and its release
 *			(OB_E_PRESS, OB_E_RELEASE, code 1) and opens its menu
 *			as for the person's click, which then stays open
 *			until an item is chosen (OB_OPE_PUSH of the menu) or
 *			it is put away
 *
 * E_OBJ: the part is grey or not shown, the item grey, the window has no
 * close box, or no menu (a pop-up); E_BUSY: the person holds it down now (a knob or a list
 * being dragged), the operation not done; E_NOSPT: the operation is not
 * one for that kind of part. Another program's parts are worked only by
 * a program allowed to (10.11.1): E_OACV otherwise.
 *
 * With OB_OPE_SERIAL in flags, a UINT follows the structure (before the
 * letters of OB_OPE_TEXT): the change serial the writer read of the
 * object it writes to (tessronos.window.serial, or a notice's serial).
 * The operation is done only while the serial is still that, looked at
 * under the same lock as the operation itself, so that what the writer
 * read is what it works on: E_CTX, nothing done, when it has moved on
 * since. Serials share slots, so E_CTX may come when nothing changed;
 * read again and work again.
 */
#define OB_WR_OPE	0x20000		/* above every link record a panel or a menu can have */
#define OB_OPE_PUSH	1
#define OB_OPE_CHOOSE	2
#define OB_OPE_TEXT	3
#define OB_OPE_CLOSE	4
#define OB_OPE_MENU	5
#define OB_OPE_SERIAL	0x0001		/* flags: the serial read follows the structure */
typedef struct {
	UINT	op;			/* OB_OPE_* */
	INT	value;
	UINT	flags;			/* OB_OPE_SERIAL, or 0 */
} T_OBWOPE;

/*
 * Buffers of the GPU a plain window's work area is shown from (record
 * OB_WR_GSURF; docs/design/10-display.md 10.2.4): a program whose
 * pictures are drawn by the GPU into BOs gives the window two of them,
 * by keys to their objects (OB_S_GPUBO of include/ts/gpuapp.h), and says
 * which to show each time one is drawn. The window then shows that
 * BO's pixels over its work area from its corner, as far as both reach,
 * instead of its own; nothing is copied when the window is solid and
 * the screen's scale is 100, and the processor copies the BO into the
 * window when not.
 *
 * Written with a T_OBWGSURF, by a key that may write the window:
 *   OB_GS_SET	the two BOs, by keys of the writer's own that may read
 *		them (E_OACV not, E_OBJ a key to something else), w by h
 *		pixels, rows 'pitch' bytes (a multiple of OB_GS_PITCH, at
 *		least w * 4; each BO at least pitch * h bytes), in
 *		OB_GS_XRGB8888. The keys may be closed after: the window
 *		holds the BOs. Two given before are let go of, the one
 *		shown copied into the window first. None is shown until one
 *		is asked for.
 *   OB_GS_SHOW	BO idx (0 or 1) to be shown, under the writer's serial,
 *		changed in nrect rectangles of the work area (0: all of
 *		it). It is shown at the first build of the screen after no
 *		job of the GPU that uses it is left, and the window is then
 *		told OB_E_CHANGE on this record, code idx, x the serial. The
 *		write returns at once. The BO shown before is not read once
 *		this one is. A later SHOW before the one waiting is shown
 *		takes its place, its rectangles with it.
 *   OB_GS_DROP	the BOs let go of, the one shown copied into the window.
 * The process that set them is the only one that may show or drop
 * them. They go as well when the window closes and when that process
 * ends, the one shown copied into the window first.
 *
 * Read, it is a T_OBWGSTAT.
 */
#define OB_WR_GSURF	8
#define OB_GS_SET	1
#define OB_GS_SHOW	2
#define OB_GS_DROP	3
#define OB_GS_BUFS	2
#define OB_GS_RECTS	16
#define OB_GS_PITCH	256
#define OB_GS_XRGB8888	1		/* 0x00RRGGBB in a word, as a window's own pixels */

typedef struct {
	INT	left, top, right, bottom;	/* the right and bottom edges past the end, as T_DPRECT */
} T_OBGSRECT;

typedef struct {
	UINT	op;			/* OB_GS_* */
	ID	bo[OB_GS_BUFS];		/* SET: keys to the BOs' objects */
	INT	w, h;			/* SET: pixels */
	UINT	pitch;			/* SET: bytes from one row to the next */
	UINT	format;			/* SET: OB_GS_XRGB8888 */
	INT	idx;			/* SHOW: the BO to show */
	UW	serial;			/* SHOW: the writer's, told back when it is shown */
	INT	nrect;			/* SHOW: rectangles changed, 0 all of it */
	T_OBGSRECT rect[OB_GS_RECTS];	/* SHOW: in the work area */
} T_OBWGSURF;

typedef struct {
	BOOL	set;			/* two BOs are given */
	INT	shown;			/* the BO shown, -1 none */
	UW	shown_serial;		/* and the serial it was asked under */
	INT	waiting;		/* the BO to be shown once its jobs are over, -1 none */
	UW	waiting_serial;
	BOOL	laid;			/* the last build laid the BO itself over the work area */
} T_OBWGSTAT;

/*
 * A plain window's content object (ts/shc.h, design 10.11.3): what the
 * program that owns the window is editing in it, kept where other
 * processes may read it. Written by the owner alone, a T_OBWCONT, its
 * UUID zero when there is none; read by another program only when it may
 * look at other programs' windows (knl_wmobj_peek), and so opened: the
 * object is found by this record and opened, read or watched only under
 * the same leave. It is cleared when the window closes.
 */
#define OB_WR_CONTENT	9

typedef struct {
	TS_UUID	content;		/* the memory object (OB_S_MEMORY, OB_F_TRANSIENT); zero none */
	UINT	kind;			/* SHC_C_* */
	UINT	rsv;
	/*
	 * Where other processes ask the program for changes (a queue,
	 * OB_S_QUEUE; zero none, as T_SHCHEAD.reqq says it). Another
	 * program opens it only to write, and only with the leave to look
	 * at other programs' windows; reading it is the owner's alone
	 */
	TS_UUID	reqq;
} T_OBWCONT;

/*
 * The functions of 〈機能〉 (docs/design/10-display.md 10.11.4): items
 * that other programs add to a plain window's menu, and the calls made
 * when one is chosen.
 *
 * Record OB_WR_FUNC of a plain window holds the items running processes
 * put there for that window alone. A T_OBWFUNC written with op
 * OB_FN_ADD adds the writer's item code, its name following the
 * structure (UTF-8, up to a nought or the end of what is written, less
 * than OB_FN_NAME_MAX bytes); OB_FN_DEL takes the writer's item of that
 * code away. Read, the record answers the items there now, a T_OBWFITEM
 * each, in the order they were put. Writing asks the leave to work
 * other programs' windows, as OB_WR_OPE does (knl_wmobj_peek). A window
 * holds OB_FN_ITEMS of them (E_LIMIT past that); they go when the
 * process that put them ends and when the window closes, and are never
 * kept in an object.
 *
 * Record OB_WR_FCALL holds the calls of the window that have not ended
 * (OB_FN_CALLS at most), a T_OBWFCALL each when read. Only the process
 * that is to take a call writes it, a T_OBWFSET: OB_FN_TAKE takes it
 * (the first such process to write it does), OB_FN_STEP says how far it
 * has come (value per mille, -1 not known), OB_FN_END ends it (value the
 * ER it ended with). A call made, changed and ended is told as
 * OB_E_CHANGE on the record; the process that put the item is told the
 * call as OB_E_FUNC (recno OB_WR_FCALL, code the call's number). A call
 * not taken in OB_FN_WAIT_MS ms is taken away.
 */
#define OB_WR_FUNC	10
#define OB_WR_FCALL	11
#define OB_FN_ITEMS	32		/* items put on one window */
#define OB_FN_CALLS	8		/* calls of one window not ended */
#define OB_FN_WAIT_MS	30000		/* a call not taken in this long is taken away */
#define OB_FN_CODE_MAX	32		/* bytes of a code with its nought: as MN_CODE_MAX of ts/mn.h */
#define OB_FN_NAME_MAX	64		/* bytes of an item's name with its nought */

/*
 * The other objects a plain window shows (design 10.4.11): besides the one
 * "shows" of its metadata names, those its program has open in it at the
 * same time, as コード編集 has the files of its tags. Record OB_WR_ALSO
 * holds their UUIDs one after another, OB_ALSO_MAX at most; the process
 * that made the window writes it whole each time (an empty write: none),
 * and anyone who may read the window reads it. wm_obj_showing finds a
 * window by these too, so that opening such an object again brings its
 * window forward instead of opening a second one.
 */
#define OB_WR_ALSO	12
#define OB_ALSO_MAX	256

/* T_OBWFUNC.op */
#define OB_FN_ADD	1
#define OB_FN_DEL	2
/* T_OBWFUNC.flags, T_OBWFITEM.flags: what the function asks of the window */
#define OB_FN_CHANGES	0x0001		/* it asks for changes: grey without a queue of requests */
#define OB_FN_SELECTION	0x0002		/* it works on what is selected: grey with nothing selected */

typedef struct {
	UINT	op;			/* OB_FN_ADD, OB_FN_DEL */
	UINT	flags;			/* OB_FN_CHANGES, OB_FN_SELECTION */
	UB	code[OB_FN_CODE_MAX];	/* ending in a nought */
} T_OBWFUNC;

typedef struct {
	ID	pid;			/* the process that put it */
	UINT	flags;			/* OB_FN_CHANGES, OB_FN_SELECTION */
	UB	code[OB_FN_CODE_MAX];
	UB	name[OB_FN_NAME_MAX];
} T_OBWFITEM;

/* T_OBWFCALL.state */
#define OB_FN_WAIT	0		/* waiting for the process that is to take it */
#define OB_FN_RUN	1		/* taken */
/*
 * T_OBWFCALL.target: what the call works on, by the selection of the
 * window when it was chosen. With letters selected (links among them
 * or not) it is the letters: a function that changes the content leaves
 * the links among them as they are, one that reads takes each as the
 * letters of its name. With links alone selected it is the real objects
 * they point at, whose keys the desktop gives the process that takes
 * the call (T_DTFNKEYS of ts/dtreq.h). With nothing selected it is the
 * whole content. The field was a reserved one, nought, before: a reader
 * built before it reads the whole, and the size is as it was.
 */
#define OB_FN_T_WHOLE	0
#define OB_FN_T_RANGE	1
#define OB_FN_T_OBJS	2
/* T_OBWFSET.op */
#define OB_FN_TAKE	1
#define OB_FN_STEP	2
#define OB_FN_END	3

typedef struct {
	INT	call;			/* the call's number: from 1 up for each window, never used again */
	UINT	state;			/* OB_FN_WAIT, OB_FN_RUN */
	ID	pid;			/* the process that took it, 0 before */
	ID	by;			/* who chose it, as T_OBNTMW: 0 the person */
	UINT	how;			/* OB_BY_PERSON, OB_BY_OPE */
	INT	permille;		/* how far it has come, 0 to 1000; -1 not known */
	UW	serial;			/* the content header's serial when it was chosen (T_SHCHEAD.serial) */
	UINT	target;			/* what it works on, OB_FN_T_* (0 before it was said: the whole) */
	UD	when;			/* ns since the machine started, when it was chosen */
	TS_UUID	prog;			/* the program object that declared it; zero an item a process put */
	UB	code[OB_FN_CODE_MAX];	/* the function's code */
} T_OBWFCALL;

typedef struct {
	INT	call;
	UINT	op;			/* OB_FN_TAKE, OB_FN_STEP, OB_FN_END */
	INT	value;			/* OB_FN_STEP: per mille; OB_FN_END: the ER */
} T_OBWFSET;

/*
 * The scroll bars of a plain window: record OB_WR_BARS, one T_OBWBAR
 * for each side in OB_BAR_* order. A window has the bars its "attr"
 * asked for (WM_ATTR_RBAR, BBAR, LBAR); what its owner writes here is
 * what they show: everything there is (lo..hi) and the part of it the
 * work area shows (clo..chi), in whatever unit the owner chooses. A
 * write shorter than the whole sets the first bars only.
 *
 * The bars are worked by the user, not by the owner: a press on the
 * track before or after the knob, and the knob carried, are told with
 * OB_E_SCROLL, code the bar, x where its start (clo) is asked to go,
 * already kept inside lo..hi, y how (OB_SCR_*). The owner scrolls to x
 * and writes the record again; the knob itself moves while it is
 * carried.
 */
#define OB_BAR_R	0		/* down the right side */
#define OB_BAR_B	1		/* along the foot */
#define OB_BAR_L	2		/* down the left side */
#define OB_BAR_MAX	3

#define OB_SCR_PAGE	1		/* the track pressed: a page back or on */
#define OB_SCR_KNOB	2		/* the knob is being carried */
#define OB_SCR_DONE	3		/* and was let go */

typedef struct {
	INT	lo, hi;			/* everything there is */
	INT	clo, chi;		/* what is shown of it */
} T_OBWBAR;

typedef struct {
	T_OBWBAR bar[OB_BAR_MAX];
} T_OBWBARS;

/*
 * The candidates of a conversion, listed by the system in a window of
 * their own over a plain window (its record OB_WR_CAND): the program
 * that converts writes what to list, and the list stands under the
 * composition -- the box from x across, top to bottom, in the window's
 * work area -- or over it where there is no room below. n names, each
 * ending in a nought, one after another; chosen is the one chosen of
 * them (0 up, -1 none), first where they start among all total (from
 * 1, as kc_list counts). n 0 takes the list away; so does closing the
 * window. The list is a window with the standard frame and a scroll
 * bar down its right side, the bar's knob over the names shown among
 * all total. A press on a name is told to the window as OB_E_PRESS on
 * the record OB_WR_CAND (a press on the window itself is on no record),
 * its code the name's number (0 up) on the page. The bar worked is told
 * the same way with a code no name has: OB_CAND_PREV or OB_CAND_NEXT
 * for the track before or after the knob, OB_CAND_TO with the number
 * of the candidate (as first counts) the knob was carried to. The
 * program turns its converter's list that many pages with the page keys
 * (OB_CAND_PGUP, OB_CAND_PGDN) and writes the list again; ob_cand_pages
 * says how many pages on (or back, below nought) the code asks for. A program built before these codes takes them for a name
 * past the page and does nothing.
 */
#define OB_CAND_MAX	9		/* names on a page */
#define OB_CAND_BYTES	1024		/* bytes of them together */

#define OB_CAND_PREV	0x00000100U	/* the page before */
#define OB_CAND_NEXT	0x00000101U	/* the page after */
#define OB_CAND_TO	0x00010000U	/* | k: the page candidate k is on */
#define OB_CAND_POS	0x0000FFFFU	/* the k of OB_CAND_TO */

/* The keys (HID usages) that turn the list's pages in the converter (kc_hid_key) */
#define OB_CAND_PGUP	0x4B		/* Page Up: a page back */
#define OB_CAND_PGDN	0x4E		/* Page Down: a page on */

typedef struct {
	INT	x, top, bottom;
	INT	n;
	INT	chosen;
	INT	first, total;
	UB	names[OB_CAND_BYTES];
} T_OBWCAND;

/* ---------------------------------------------------------------- objects */

/*
 * What an object is. Its name is read with ob_ref_nam, as long as it is;
 * namelen says how long it was when this was answered (bytes, the nought
 * not counted). A program built before, with the name in the structure
 * (64 bytes), calls the SVC of before and is given the name cut at a
 * whole letter, with OB_F_NAMECUT when it did not fit.
 */
typedef struct {
	TS_UUID	uuid;
	UINT	type;			/* OB_T_* */
	UINT	sub;			/* OB_S_* */
	UINT	flags;			/* OB_F_* */
	UINT	namelen;		/* bytes of the name (ob_ref_nam) */
	INT	refcnt;
	INT	nrec;
	UD	size;			/* bytes of every record together */
} T_OBREF;

/* ---------------------------------------------------------------- protection */

/* Attributes */
#define OB_A_RONLY	0x0001		/* no writing */
#define OB_A_PERM	0x0002		/* no deleting */

/* One entry of the access control list */
#define OB_ACE_USER	1
#define OB_ACE_GROUP	2
typedef struct {
	UINT	kind;			/* OB_ACE_* */
	TS_UUID	who;
	UINT	ops;			/* OB_OP_* given */
} T_OBACE;

/*
 * A record's own limit: only what it lets through is allowed on it.
 * A limit that names OB_OP_EXEC lets it through only to a key that may
 * also control the object (run it, control the device): a device's
 * record that shows or makes up what a person sees or does.
 */
typedef struct {
	INT	recno;
	UINT	ops;
} T_OBRMASK;

/*
 * The protection of an object. The mode is Unix's nine bits, 0400 the
 * owner's r down to 0001 the others' x. An owner of all zeroes is no
 * owner, as data written by the TADjs Desktop has.
 *
 * The access control list and the records' own limits are as long as
 * the protection has them: nacl entries in acl[], then nrmask limits
 * after them (OB_PRT_RMASK), OB_PRT_SIZE bytes in all. A T_OBPRT with
 * neither is the head alone (sizeof(T_OBPRT)). ob_get_prt says how
 * large the protection is with a size of 0, and answers E_LIMIT, and
 * the size, when the room given is less.
 */
typedef struct {
	TS_UUID	owner;
	TS_UUID	group;
	UINT	mode;
	UINT	attr;			/* OB_A_* */
	INT	nacl;
	INT	nrmask;
	T_OBACE	acl[];			/* nacl of them, then the limits */
} T_OBPRT;

#define OB_PRT_SIZE(nacl, nrmask)	( sizeof(T_OBPRT) + sizeof(T_OBACE) * (SZ)(nacl) \
					  + sizeof(T_OBRMASK) * (SZ)(nrmask) )
#define OB_PRT_LEN(p)			OB_PRT_SIZE((p)->nacl, (p)->nrmask)
#define OB_PRT_RMASK(p)			( (T_OBRMASK *)( (p)->acl + (p)->nacl ) )

/* ---------------------------------------------------------------- credentials */

#ifndef CNF_OB_MAX_GROUPS
#define CNF_OB_MAX_GROUPS	64
#endif

/* Who a process acts as: a user and the groups it belongs to, the first of them its own */
typedef struct {
	TS_UUID	user;
	INT	ngrp;
	TS_UUID	grp[CNF_OB_MAX_GROUPS];
} T_OBCRD;

/* The fixed objects (design 18.4, 18.10) */
#define OB_USER_SYSTEM_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa0, 0x75, 0xb3, \
				    0xbd, 0x7d, 0x07, 0x5e, 0x14, 0x21, 0x7c, 0xd2 } }
#define OB_GROUP_ADMIN_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa1, 0x79, 0x22, \
				    0xae, 0x79, 0xba, 0x5c, 0xbb, 0xaa, 0x20, 0x37 } }
#define OB_UUID_CLOCK_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa2, 0x7e, 0x93, \
				    0x94, 0xde, 0xcc, 0xe6, 0x17, 0x97, 0xda, 0xd4 } }
#define OB_UUID_DEVBOX_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa3, 0x73, 0xe6, \
				    0x9a, 0x3e, 0xfe, 0x2e, 0x66, 0xff, 0x8f, 0xb1 } }
#define OB_UUID_DOMAIN_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa4, 0x70, 0x9d, \
				    0x92, 0x96, 0xd8, 0x36, 0x41, 0x59, 0x3c, 0x9c } }
#define OB_UUID_DEVLIST_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa5, 0x7b, 0x41, \
				    0x8c, 0x5e, 0x2d, 0x61, 0x9f, 0x07, 0x43, 0xa8 } }
#define OB_UUID_SYSTEM_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa6, 0x7c, 0x52, \
				    0x9d, 0x6f, 0x3e, 0x72, 0xa0, 0xb1, 0x8f, 0x14 } }

#define OB_UUID_RANDOM_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa7, 0x71, 0x3c, \
				    0x8e, 0x52, 0x6b, 0x0d, 0x4f, 0x93, 0x27, 0xe1 } }
#define OB_UUID_INPUT_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa8, 0x76, 0x1f, \
				    0xb4, 0x08, 0x5d, 0xc2, 0x39, 0x7a, 0xe6, 0x50 } }
#define OB_UUID_DISPLAY_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xa9, 0x7d, 0x84, \
				    0x93, 0x6e, 0x21, 0xfa, 0x0c, 0x57, 0xb8, 0x4d } }
#define OB_UUID_PROC_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xae, 0x72, 0xc4, \
				    0x9b, 0x13, 0x5f, 0x6e, 0x88, 0x2d, 0xa1, 0x7c } }

/*
 * The users there are before anyone logs in (design 18.10). 利用者 is
 * the ordinary user a program started from the desktop acts as when no
 * one has logged in; 利用者 the group is every ordinary user's. 管理者
 * is the account whose password lets a program act as an administrator
 * for a while (ob_end_adm), a user of the administrators' group.
 */
#define OB_USER_PERSON_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xaa, 0x7a, 0x61, \
				    0x8d, 0x2c, 0x5e, 0x91, 0x07, 0xb3, 0x4f, 0x6a } }
#define OB_GROUP_USERS_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xab, 0x7c, 0x05, \
				    0x9e, 0x47, 0x13, 0xd8, 0x6a, 0x2f, 0xc1, 0x58 } }
#define OB_USER_ADMIN_INIT	{ { 0x01, 0xa0, 0xd6, 0x80, 0x3a, 0xac, 0x75, 0x3e, \
				    0xa2, 0x91, 0x6f, 0x0b, 0xd4, 0x58, 0x2e, 0x97 } }

IMPORT CONST TS_UUID	ob_user_system;		/* the system, and init */
IMPORT CONST TS_UUID	ob_group_admin;		/* administrators */
IMPORT CONST TS_UUID	ob_uuid_clock;		/* the clock device */
IMPORT CONST TS_UUID	ob_uuid_devlist;	/* the list of the devices */
IMPORT CONST TS_UUID	ob_uuid_system;		/* the system itself (obsys.c) */
IMPORT CONST TS_UUID	ob_uuid_devbox;		/* where device names meet UUIDs */
IMPORT CONST TS_UUID	ob_uuid_domain;		/* a volume's protection domain, on each volume */
IMPORT CONST TS_UUID	ob_uuid_random;		/* the random source, 乱数 */
IMPORT CONST TS_UUID	ob_uuid_input;		/* the input the keyboards and pointers feed, 入力 */
IMPORT CONST TS_UUID	ob_uuid_display;	/* the screen, 画面 */
IMPORT CONST TS_UUID	ob_uuid_proc;		/* the list of the processes, proc (obprc.c) */
IMPORT CONST TS_UUID	ob_user_person;		/* the ordinary user, 利用者 */
IMPORT CONST TS_UUID	ob_group_users;		/* the ordinary users' group, 利用者 */
IMPORT CONST TS_UUID	ob_user_admin;		/* the administrator's account, 管理者 */

/* ---------------------------------------------------------------- creation */

typedef struct {
	UINT	type;			/* OB_T_* */
	UINT	sub;			/* OB_S_* */
	UINT	flags;			/* OB_F_GLOBAL */
	CONST UB *name;			/* NULL for none */
	CONST UB *json;			/* storage: the metadata, NULL for a default */
	SZ	jsonsz;
	TS_UUID	near;			/* file: made on the volume of this object */
	CONST char *vol;		/* file: or on the volume attached with this path;
					   neither: the first volume */
	TS_UUID	prog;			/* process: the program to start */
	CONST void *arg;		/* process: the start-up argument */
	SZ	argsz;
	CONST T_OBPRT *prt;		/* NULL: the creator's default */
	TS_UUID	uuid;			/* file, memory: the identity to give it, for
					   an object the system knows by a fixed UUID
					   (an administrator only); 0: a new one */
	CONST void *icon;		/* storage: its icon (ob_set_ico), NULL for none */
	SZ	iconsz;
} T_OBCRE;

/* ---------------------------------------------------------------- events */

/*
 * What happened to an object, sent to another object -- the port -- as
 * one record (design 18.14). A channel takes it as one message; storage
 * adds it as a record at the end, which keeps a log of them.
 */
#define OB_E_PRESS	0x0001		/* a button went down */
#define OB_E_RELEASE	0x0002		/* and came up */
#define OB_E_MOVE	0x0004		/* the pointer moved */
#define OB_E_KEY	0x0008		/* a key */
#define OB_E_ENTER	0x0010		/* the pointer came in */
#define OB_E_LEAVE	0x0020		/* and went out */
#define OB_E_REDRAW	0x0040		/* a window drawn directly wants drawing again */
#define OB_E_CLOSE	0x0080		/* a window is asked to close */
#define OB_E_CHANGE	0x0100		/* a record or a part's value changed */
#define OB_E_DELETE	0x0200		/* the object is gone */
#define OB_E_ATTACH	0x0400		/* a medium came */
#define OB_E_DETACH	0x0800		/* and went */
#define OB_E_EXIT	0x1000		/* the process ended */
#define OB_E_DROP	0x2000		/* links were dropped on a window (OB_WR_DROP) */
#define OB_E_WHEEL	0x4000		/* a wheel turned over a window: code HID_WHEEL_*, dz */
#define OB_E_SCROLL	0x8000		/* a scroll bar was worked: code OB_BAR_*, x, y OB_SCR_* */
/*
 * Asked with OB_E_DROP: letters dropped on the window are taken too
 * (OB_WR_DROP). Never told by itself: a drop of letters is OB_E_DROP.
 */
#define OB_E_TEXT	0x10000
/*
 * A button or a key pressed anywhere -- on another window, a menu, a
 * panel or the ground as well as on the window itself -- told to a
 * window that asked for it, before the press itself is told; code is
 * the button, or 0 for a key (which key, and the modifiers, are not
 * told: they were typed into another program's window), x and y are 0.
 * A program that shows something by turns, as the frames of what is
 * taken in a figure, counts the turn again from it, as the desktop does
 * for its own windows at every press. Told only to a window the input
 * could reach -- shown, of the active session or the system's, nothing
 * while the screens of the login and the lock are up but to theirs --,
 * and while a password is typed (WM_PT_SECRET) to the windows of the
 * program typed into alone (design 10.4.12). A notice of its own, so
 * that what waits for a press of the window's does not take it for one.
 */
#define OB_E_PRESSED	0x20000
/* Asked whether links would be taken where the hand is (OB_WR_ASK) */
#define OB_E_ASK	0x40000
/*
 * A tag of a panel of tags pulled out: pressed, and moved further than
 * LK_DRAG_W from where it went down before it was let go. Told once, to
 * the part and to its panel, in place of choosing the tag: the press is
 * let go of there, the tag drawn as it was, and what the pointer does
 * from then on is the desktop's to carry (DT_RQ_CARRY). code is the tag's
 * number, x and y where the button went down, in the window's work area;
 * the tag's rectangle is read from the part's record OB_WR_TAGS. Only
 * the tags of a panel someone asked OB_E_PULL of, of the panel or of the
 * part, are pulled out; on any other a press that moves still chooses.
 */
#define OB_E_PULL	0x80000
/*
 * Asked of the screen (ob_uuid_display): the keys went to another window
 * (uuid that window, code OB_FC_WINDOW) or to another part of a panel
 * (uuid that part, code OB_FC_PART), recno -1. A screen reader follows
 * the person with it (docs/design/11-desktop.md 11.34.2). Only a
 * program allowed to watch other programs' windows (10.11.1,
 * tessronos.program.peek) may ask it, E_OACV otherwise; a request that
 * does not ask it is never told it.
 */
#define OB_E_FOCUS	0x100000
#define OB_FC_WINDOW	1
#define OB_FC_PART	2
/*
 * A function of 〈機能〉 was chosen on a window, and a call made there
 * for an item a process put (OB_WR_FUNC): recno OB_WR_FCALL, code the
 * call's number (docs/design/10-display.md 10.11.4). Asked of
 * another program's window, it needs the leave to watch other programs'
 * windows (10.11.1) or an item of the asker's on the window; a request
 * that does not ask it is never told it.
 */
#define OB_E_FUNC	0x200000
#define OB_E_ALL	0x3FFFFF

#define OB_E_INPUT	( OB_E_PRESS | OB_E_RELEASE | OB_E_MOVE | OB_E_KEY \
			| OB_E_ENTER | OB_E_LEAVE | OB_E_REDRAW | OB_E_CLOSE | OB_E_DROP \
			| OB_E_WHEEL | OB_E_SCROLL )

/* A request: which events, the number the caller knows them by */
#define OB_N_ONCE	0x0001		/* sent once, then the request goes */
#define OB_N_KEYUP	0x0002		/* with OB_E_KEY: a key let go is told too, OB_KEY_UP in mods */
#define OB_N_KEYSEEN	0x0004		/* with OB_E_KEY, on a window that never has the keys
					   (WM_ATTR_NOFOCUS): every key, OB_KEY_SEEN in mods */
#define OB_N_SELF	0x0010		/* with OB_E_CHANGE: what the requester's own process wrote is told too
					   (Linux's inotify tells a process of its own writes) */

/*
 * In a notice's mods beside the shifts (HID_MOD_*): OB_E_KEY for a key
 * let go, told only to a request with OB_N_KEYUP. A program that judges
 * what is held -- keys pressed together -- asks for it; others hear
 * only the presses.
 *
 * OB_KEY_SEEN: a key pressed (or, with OB_KEY_UP, let go) on the
 * keyboard, whichever window it went to, told to a screen keyboard that
 * lights the keys held; only a request with OB_N_KEYSEEN hears it.
 */
#define OB_KEY_UP	0x00010000
#define OB_KEY_SEEN	0x00020000
typedef struct {
	UINT	events;			/* OB_E_* */
	UINT	id;			/* carried in every notice */
	UINT	flags;			/* OB_N_* */
} T_OBNTF;

/* A notice, as it arrives at the port */
typedef struct {
	UINT	id;			/* the requester's number */
	ID	nid;			/* the request */
	TS_UUID	uuid;			/* where it happened */
	INT	recno;			/* on which record, -1 the object */
	UINT	event;			/* one OB_E_* */
	UINT	code;			/* a key or a button */
	UINT	mods;
	INT	x, y;			/* in the window's work area */
	UINT	lost;			/* notices dropped before this one */
	/*
	 * The change serial of the object where it happened (uuid) once it
	 * had happened. The metadata of a window, a panel, a part or a menu
	 * says the serial now ("serial" in tessronos.window, ob_get_atr): a
	 * reader that finds it moved on since the notice knows something
	 * else changed in between, and reads again before it acts. Serials
	 * share slots (docs/design/08-object.md 8.8.2), so it may move
	 * when nothing changed; it never stays when something did. It sits
	 * where the structure was padded to the next UD, so the notice is
	 * as large as before.
	 */
	UINT	serial;
	UD	when;			/* ns since the machine started */
	INT	dz;			/* a wheel: the notches it turned */
	/*
	 * The keyboard's input mode (WM_MODE_* of ts/wm.h) as it stood once
	 * this happened: for a key, after the key was worked, in the order
	 * the keys came. What a key means -- the converter's or a letter
	 * as it is -- is taken from this, not from the mode now, which a
	 * key typed after it may already have changed.
	 */
	UINT	imode;
} T_OBNTM;

/*
 * A request with OB_N_WHO is sent this larger notice: the T_OBNTM as any
 * request has it, and after it who did what it tells of. Only who asks
 * gets it, so a program that reads sizeof(T_OBNTM) bytes of every
 * notice is not given more than it reads. by is the process that wrote
 * the record or the operation, 0 for the person at the screen and for
 * the system's own tasks.
 */
#define OB_N_WHO	0x0008		/* the notice is a T_OBNTMW */
#define OB_BY_PERSON	0		/* the person, through the keyboard and the pointer */
#define OB_BY_WRITE	1		/* a program wrote the record: a part's value, place or names */
#define OB_BY_OPE	2		/* a program worked it through OB_WR_OPE */
typedef struct {
	T_OBNTM	n;
	ID	by;			/* the process, 0 the person or the system */
	UINT	how;			/* OB_BY_* */
} T_OBNTMW;

/* ---------------------------------------------------------------- calls */

IMPORT ID  ob_opn_obj( CONST TS_UUID *uuid, UINT ops );
IMPORT ER  ob_cls_obj( ID key );
IMPORT ER  ob_cre_obj( CONST T_OBCRE *pk_cre, TS_UUID *p_uuid );
/*
 * An object without a name made and opened at once, as memfd_create and
 * socketpair give descriptors and no names: a queue or a pair of
 * streams (OB_T_CHANNEL), memory that goes with its last key
 * (OB_T_STORAGE, OB_S_MEMORY, OB_F_TRANSIENT), or a BO of the GPU
 * (OB_T_STORAGE, OB_S_GPUBO, with only its T_OBGBMAKE in arg; it goes
 * with its last key), with nothing else said of it (E_PAR otherwise). Its keys, opened with ops, come back in
 * keys: one, or both ends of a pair; its UUID in p_uuid when that is
 * not NULL. A restricted process (include/ts/sbx.h), which opens
 * nothing by its UUID, makes them so.
 */
IMPORT ER  ob_cre_key( CONST T_OBCRE *pk_cre, UINT ops, ID *keys, TS_UUID *p_uuid );
IMPORT ER  ob_del_obj( CONST TS_UUID *uuid );
IMPORT ER  ob_ref_obj( CONST TS_UUID *uuid, T_OBREF *pk_ref );
/*
 * An object's name, of any length (UTF-8): at most size bytes put in
 * buf, cut at a whole letter and ended by a nought, and the bytes the
 * whole name takes with its nought in *p_asize. A reader whose room
 * was short reads again with that much (size 0 asks it alone). An
 * object without a name answers "" (*p_asize 1). Who may ask is as
 * for ob_ref_obj. knl_ob_name gives the whole name in memory of its
 * own (Kfree it), NULL with *p_er the error; ui_obj_name (ts/ui.h) the
 * same for a program.
 */
IMPORT ER  ob_ref_nam( CONST TS_UUID *uuid, UB *buf, SZ size, SZ *p_asize );
IMPORT UB *knl_ob_name( CONST TS_UUID *uuid, SZ *p_len, ER *p_er );
/*
 * Whether the caller may do every one of ops (OB_OP_*) to an object,
 * answered without opening it, as access(2) answers: E_OK when
 * ob_opn_obj would open it with them, E_OACV when not, E_NOEXS when
 * there is no such object. A list of objects asks this before it
 * opens one, and shows one it may not read as such. The answer is not
 * noted on the console as a refusal is.
 */
IMPORT ER  ob_acc_obj( CONST TS_UUID *uuid, UINT ops );

/*
 * The times of a stored object to the nanosecond (design 7.3): seconds
 * since 1985-01-01 UTC, signed, and the nanoseconds within that second.
 * The metadata's makeDate, updateDate and accessDate are the same times
 * to the second. updated moves only when the records or the resources
 * change; changed (Linux's ctime) moves with any change of the object,
 * and is updated on a volume of the format's version 4 or 5, which
 * keeps no time of its own for it.
 *
 * ob_ref_tim answers them to whoever may read the attributes
 * (OB_OP_ATRRD). ob_set_tim sets those of mask (OB_TIM_MADE,
 * OB_TIM_UPDATED, OB_TIM_READ): to now with OB_TIM_NOW, which whoever
 * may write the object or change its protection may do, else to what
 * pk holds, which only one who may change its protection (its owner,
 * an administrator) may do -- the rule of Linux's utimensat. E_OACV
 * when the caller may not, E_PAR for nsec past 999999999, E_RONLY on a
 * volume opened to read. A time a volume cannot hold is kept as its
 * nearer end.
 */
typedef struct {
	D	sec;
	UW	nsec;
	UW	resv;
} T_OBTS;

typedef struct {
	T_OBTS	made;
	T_OBTS	updated;
	T_OBTS	read;
	T_OBTS	changed;
} T_OBTIM;

#define OB_TIM_MADE	0x0001
#define OB_TIM_UPDATED	0x0002
#define OB_TIM_READ	0x0004
#define OB_TIM_NOW	0x0100		/* the times of mask set to now; pk may be NULL */

IMPORT ER  ob_ref_tim( CONST TS_UUID *uuid, T_OBTIM *pk );
IMPORT ER  ob_set_tim( CONST TS_UUID *uuid, UINT mask, CONST T_OBTIM *pk );
IMPORT ER  ob_lst_obj( UINT type, UINT sub, CONST TS_UUID *from, TS_UUID *buf, INT n,
			INT *p_cnt );
IMPORT ER  ob_lnk_obj( CONST TS_UUID *uuid );
IMPORT ER  ob_unl_obj( CONST TS_UUID *uuid );

/*
 * ob_rea_rec with buf NULL and size 0 on stored objects answers in
 * *p_asize how many bytes the record holds, under the right to read it
 * (OB_OP_READ): a reader that reads a record whole asks first and reads
 * it once (knl_ob_rea_all, ui_rec_all).
 */
IMPORT ER  ob_rea_rec( ID key, INT recno, D off, void *buf, SZ size, SZ *p_asize );

/*
 * ob_rea_rec waited for up to tmo ms, whatever the key was opened with:
 * TMO_POL not at all, TMO_FEVR until there is something (E_TMOUT when
 * the time runs out). For what comes in -- a channel's messages, the
 * notices a program waits for on its port instead of looking again and
 * again; an object that has nothing to wait for answers E_NOSPT.
 */
IMPORT ER  ob_rea_tmo( ID key, INT recno, D off, void *buf, SZ size, SZ *p_asize, TMO tmo );
IMPORT ER  ob_wri_rec( ID key, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize );

/*
 * The system's list of candidates for the plain window key is open on
 * (OB_WR_CAND): n names one after another, each ending in a nought (n 0
 * takes it away), under the box of the composition from x across, top
 * to bottom in the work area; chosen the one chosen of them (0 up), first
 * where they start among all total. What a program that converts calls
 * each time the list changes.
 */
static __inline__ ER ob_cand_put( ID key, INT x, INT top, INT bottom, CONST UB *names, INT n,
				  INT chosen, INT first, INT total )
{
	T_OBWCAND	c;
	SZ		asz = 0;
	INT		i, at = 0;

	c.x = x;
	c.top = top;
	c.bottom = bottom;
	c.chosen = chosen;
	c.first = first;
	c.total = total;
	for ( i = 0; i < n && i < OB_CAND_MAX && names != NULL; i++ ) {
		INT	k = 0;

		while ( names[k] != 0 && at + k < OB_CAND_BYTES - 1 ) {
			c.names[at + k] = names[k];
			k++;
		}
		if ( names[k] != 0 ) break;		/* no room for it whole */
		c.names[at + k] = 0;
		at += k + 1;
		names += k + 1;
	}
	c.n = i;
	return ob_wri_rec(key, OB_WR_CAND, 0, &c, (SZ)( (UB *)&c.names[at] - (UB *)&c ), &asz);
}

/*
 * What a press on the list's bar (code OB_CAND_PREV and above, from
 * the notice on OB_WR_CAND) asks of the list now starting at first
 * (from 1) of total: how many pages of OB_CAND_MAX on, back when below
 * nought, 0 for none (the page shown, or a code of a name).
 */
static __inline__ INT ob_cand_pages( UINT code, INT first, INT total )
{
	INT	k;

	if ( code == OB_CAND_PREV ) return -1;
	if ( code == OB_CAND_NEXT ) return 1;
	if ( ( code & ~OB_CAND_POS ) != OB_CAND_TO || first < 1 ) return 0;
	k = (INT)( code & OB_CAND_POS );
	if ( k > total ) k = total;
	if ( k < 1 ) k = 1;
	return ( k - 1 ) / OB_CAND_MAX - ( first - 1 ) / OB_CAND_MAX;
}
IMPORT ER  ob_apd_rec( ID key, UINT rt, UINT sub, INT *p_recno );
IMPORT ER  ob_trn_rec( ID key, INT recno, UD size );

/*
 * A record's bytes replaced whole: the new bytes are written to a new
 * place and the record is made to be them in one change, so that after
 * a cut in the power it holds either what it held or the new bytes,
 * never part of each (the native store). A store that cannot keep both
 * writes over the record and cuts it to the new size.
 */
IMPORT ER  ob_rpl_rec( ID key, INT recno, CONST void *buf, SZ size );

/*
 * A part of an xmlTAD record changed in place (the kernel's own, design
 * 7.3): the bytes at off replaced by buf -- the record ending after them
 * with end, else as long as it was -- and the links the record makes
 * counted with them, in one change that a cut in the power leaves all
 * old or all new. The record is expect bytes long and the caller keeps
 * other writers out; the bytes taken out and put in hold whole elements.
 * E_NOSPT when the store cannot: the caller writes the record whole.
 */
IMPORT ER  ob_pat_rec( ID key, INT recno, UD expect, UD off, CONST void *buf, SZ size, BOOL end );

/*
 * What has been written through the key made sure to be on the medium
 * (design 7.3). Writing, adding, cutting and taking out records may wait
 * for the next batch of the log, at most a few seconds; closing the key
 * waits for them, and so does this. A replacement (ob_rpl_rec), the
 * metadata, the icon and the resources are on the medium when their
 * call returns. fsync and fdatasync of the POSIX layer come here.
 */
IMPORT ER  ob_syn_obj( ID key );
IMPORT ER  ob_del_rec( ID key, INT recno );
IMPORT ER  ob_lst_rec( ID key, T_OBREC *buf, INT n, INT *p_cnt );

/* The first record from 'from' on of type rt whose subtype & mask is sub */
IMPORT ER  ob_sch_rec( ID key, INT from, UINT rt, UINT sub, UINT mask, INT *p_recno );

/* n records copied, type and all, from src's srec on to dst's drec on */
IMPORT ER  ob_trs_rec( ID dst, INT drec, ID src, INT srec, INT n );

/*
 * A new object with the records, resources and metadata of another.
 * pk_cre says where it goes and may change its kind (a part's
 * definition becoming a window); NULL, or a type of 0, keeps the kind.
 */
IMPORT ER  ob_cpy_obj( CONST TS_UUID *uuid, CONST T_OBCRE *pk_cre, TS_UUID *p_uuid );

/*
 * A real object copied as a new one in the way the desktop copies one
 * (om_store_copy, not deep): the copy is named name (NULL keeps the
 * original's), its dates are now, it is counted by no link yet, and
 * the objects its records link to are linked to once more. What the
 * desktop makes a new object from a template with, for a program that
 * makes one itself (仮身化 in a figure's text). The caller needs the
 * right to read the original's records and attributes. E_NOSPT: it is
 * not a real object.
 */
IMPORT ER  ob_dup_obj( CONST TS_UUID *uuid, CONST UB *name, TS_UUID *p_uuid );

/*
 * A record of one object mapped onto another (design 18.5).
 *
 * Onto a window: a part placed on a panel, a panel or a menu on a
 * window, at (x, y) in the target (design 18.13). Record 0 is the
 * object as a whole.
 *
 * Onto a process: a record of storage in memory mapped into the
 * process's space, in the shared memory window, at the same address in
 * every process it is mapped into (design 6.8) -- shared memory. The
 * target is the process's object, or 0 for the caller's own process.
 * The record then stays in the pages it was given, at least 'size'
 * bytes of them, and cannot grow past them. The address comes back in
 * 'addr'.
 *
 * Unmapping takes it off again; the object stays.
 */
#define OB_M_WRITE	0x0001		/* mapped writable: the key must allow writing */

typedef struct {
	INT	x, y;			/* a window: where, in the target */
	UINT	flags;			/* OB_M_* */
	SZ	size;			/* a process: room to keep, 0 the record's size */
	void	*addr;			/* a process: where it was mapped (out) */
} T_OBMAP;

IMPORT ER  ob_map_rec( ID key, INT recno, ID target, T_OBMAP *pk_map );
IMPORT ER  ob_unm_rec( ID key, INT recno, ID target );

/* Notices of what happens on a record of key's object, sent to port */
IMPORT ID  ob_ntf_evt( ID key, INT recno, CONST T_OBNTF *pk_ntf, ID port );
IMPORT ER  ob_can_evt( ID nid );

/*
 * Resources: bytes kept beside the records -- a picture, a sound, the
 * icon -- named by what follows the object's UUID in the file name a
 * TADjs Desktop gives them: "_0_1.png", "_0_bgm.mp3", ".ico". A record
 * or the metadata is not a resource. ob_lst_res gives the names one
 * after another, each ending in 0, as many as fit; with buf NULL, how
 * many there are, and the answer is the bytes all of them take.
 * The extension may be up to 767 bytes on a native volume of version 5,
 * so the room is taken from the answer: OB_RES_NAME is the room of a
 * name of the usual length, OB_RES_NAME_MAX that of the longest.
 */
#define OB_RES_NAME	64		/* bytes of a resource's name of the usual length */
#define OB_RES_NAME_MAX	800		/* "_", two numbers, ".", 767 bytes of extension, 0 */

IMPORT ER  ob_rea_res( ID key, CONST UB *name, D off, void *buf, SZ size, SZ *p_asize );
IMPORT ER  ob_wri_res( ID key, CONST UB *name, CONST void *buf, SZ size );
IMPORT ER  ob_del_res( ID key, CONST UB *name );
IMPORT ER  ob_lst_res( ID key, UB *buf, SZ size, INT *p_cnt );

/*
 * The attributes: the metadata, JSON, as long as the object's is. The
 * native store keeps, on a volume of version 4, what one transaction of
 * its journal holds (about 492KB; longer is E_PAR), and on one of version
 * 5 any length (peripheral_kernel/fs/tsfsobj.c, the volume's
 * ts_blk_lim); the other managers keep any length. ob_get_atr copies at most size bytes from the start and says
 * how many: a reader that fills its room reads again with more (ts/
 * obatr.h, knl_ob_atr_all). OB_META_LIMIT is where such a reader stops,
 * as a reader of a record does (knl_ob_rea_all).
 */
#define OB_META_LIMIT	( 64 * 1024 * 1024 )

IMPORT ER  ob_get_atr( ID key, UB *json, SZ size, SZ *p_asize );
/*
 * One member of the metadata, named by its path (the keys parted by
 * '.', as "tessronos.program.kind"), as its JSON text: at most size bytes
 * of it from its start into buf, and its whole length in *p_asize (size
 * 0 asks only that). E_NOEXS when the metadata has no such member. A
 * program with no memory of its own to read the metadata whole into
 * reads what it needs of it this way.
 */
#define OB_ATV_PATH	256		/* bytes of a path, with its terminator */
IMPORT ER  ob_get_atv( ID key, CONST UB *path, UB *buf, SZ size, SZ *p_asize );
IMPORT ER  ob_set_atr( ID key, CONST UB *json, SZ size );

/*
 * The icon (ピクトグラム): a part of the object beside its attributes,
 * read and written the same way and under the same rights -- reading it
 * needs OB_OP_ATRRD, writing it OB_OP_ATRWR -- and told of by the same
 * notice (OB_E_CHANGE on record -1). It is an ICO or a PNG, whole, of at
 * most OB_ICO_MAX bytes. ob_get_ico answers its size in *p_asize (size 0
 * with buf NULL asks only that) and E_NOEXS when there is none;
 * ob_set_ico with size 0 takes it away. It may also be given when the
 * object is made (T_OBCRE.icon), and a copy carries it. The resource
 * name ".ico" names the same thing.
 */
#define OB_ICO_MAX	65536

IMPORT ER  ob_get_ico( ID key, UB *buf, SZ size, SZ *p_asize );
IMPORT ER  ob_set_ico( ID key, CONST UB *buf, SZ size );

IMPORT ER  ob_get_prt( CONST TS_UUID *uuid, T_OBPRT *pk_prt, SZ size, SZ *p_asize );
IMPORT ER  ob_set_prt( CONST TS_UUID *uuid, CONST T_OBPRT *pk_prt );

/* A key with fewer operations, held by another process (0: the kernel) */
IMPORT ID  ob_dup_key( ID key, UINT ops, ID pid );

IMPORT ER  ob_fnd_nam( CONST UB *name, TS_UUID *p_uuid );

/*
 * The links of a box (a 書体箱, a 壁紙箱, the プログラム箱): the objects
 * the <link>s of its record 0 point at, in the order they are written,
 * one for every link. ob_lst_lnk gives those named 'name' -- every one
 * for NULL or "" -- as many as fit in buf (n 0 and buf NULL ask only
 * how many), and in *p_cnt how many there are; ob_fnd_lnk gives the
 * first of them, E_NOEXS when there is none. A link is named by its
 * object's name or by the file name its metadata keeps
 * (tessronos.file.name), without regard to case and with or without
 * the file name's extension. The box is read with the caller's rights
 * (OB_OP_READ); an object whose metadata the caller may not read is
 * named by its object name only.
 */
IMPORT ER  ob_fnd_lnk( CONST TS_UUID *box, CONST UB *name, TS_UUID *p_uuid );
IMPORT ER  ob_lst_lnk( CONST TS_UUID *box, CONST UB *name, TS_UUID *buf, INT n, INT *p_cnt );
/*
 * The links of a box named 'name', named as ob_lst_lnk names them, but
 * looked up as a name in a directory is: the box's OB_OP_EXEC (x) is
 * asked instead of its OB_OP_READ (r), so that a box the caller may go
 * through and not list is gone through. 'name' is needed (E_PAR for
 * NULL or ""): every link is a listing. E_OACV without OB_OP_EXEC.
 */
IMPORT ER  ob_sch_lnk( CONST TS_UUID *box, CONST UB *name, TS_UUID *buf, INT n, INT *p_cnt );

/*
 * A system object: the one the root システム (SYSDEF_SYSTEM_BOX) links
 * to with the relationship role (SYSROLE_FONTS, include/ts/sysdef.h),
 * read with the caller's rights. When the root has no such link, or the
 * object it points at is not there, the object of the identity dflt
 * (its UUID as text, NULL for none) is the answer, as the system was
 * made with it; E_NOEXS when there is neither.
 */
IMPORT ER  ob_fnd_sys( CONST char *role, CONST char *dflt, TS_UUID *p_uuid );

/*
 * The caller's own objects, kept in USRES (design 8.7.7, ts/sysdef.h).
 * ob_fnd_usr: the object of kind (USRES_K_*) the caller's own object
 * links to; kind NULL, the caller's own object itself. With
 * OB_USR_MAKE, one missing is made as a copy of 標準's object of that
 * kind, the caller's alone, and linked; E_NOEXS when 標準 has none
 * either (the program makes it and puts it in with ob_put_usr), or when
 * the caller has no own object yet. An object found is used only when
 * the caller's user owns it and it gives the group and the others
 * nothing. ob_put_usr: an object the caller made, theirs alone, linked
 * from their own object as of kind, in place of the one linked before.
 * The system has no own object: E_PAR. knl_usres_*: the same for the
 * kernel, for a user given; knl_usres_ready makes the person's own
 * object from 標準 when there is none (a task of the kernel only), and
 * knl_usres_start readies USRES, 標準 and the own objects of 利用者 and
 * 管理者 once the system volume is there.
 */
#define OB_USR_FIND	0
#define OB_USR_MAKE	1

IMPORT ER  ob_fnd_usr( CONST char *kind, UINT mode, TS_UUID *p_uuid );
IMPORT ER  ob_put_usr( CONST char *kind, CONST TS_UUID *uuid );
/*
 * /etc/passwd and /etc/group written again by the kernel as the accounts
 * and the programs in /bin are now (design 8.7.10): what a program that
 * put in a shell calls (lxpkg). Never waits; the files are written by a
 * task of the kernel's soon after.
 */
IMPORT ER  ob_syn_etc( void );
IMPORT ER  knl_usres_start( void );
IMPORT ER  knl_usres_ready( CONST TS_UUID *user, TS_UUID *p_uuid );
IMPORT ER  knl_usres_find( CONST TS_UUID *user, CONST char *kind, UINT mode, TS_UUID *p_uuid );
IMPORT ER  knl_usres_put( CONST TS_UUID *user, CONST char *kind, CONST TS_UUID *uuid );
IMPORT BOOL knl_usres_sys( CONST char *role, TS_UUID *p_uuid );	/* a setting of システム that is the person's */
IMPORT BOOL knl_usres_cabinet( ID sid, TS_UUID *p_uuid );	/* the first window of the owner of session sid */
/*
 * knl_usres_users: the persons' accounts the system made (knl_ob_is_user,
 * as 管理者 keeps the list of them), in memory of its own (Kfree *p_list;
 * NULL when there are none): how many, or an error when the list could
 * not be read. knl_usres_adopt: what was 利用者's -- its own
 * object and what is in it, the objects it owns on the native volumes
 * attached, its seal key -- made user's, without copying (the first
 * user, design 8.7.8); once only, E_NOEXS when there is nothing.
 */
IMPORT INT  knl_usres_users( TS_UUID **p_list );
IMPORT ER   knl_usres_adopt( CONST TS_UUID *user );
/*
 * knl_usres_drop: an account taken away (knl_ob_user_drop) forgotten by
 * USRES and, with objs, every object the person owns on the native
 * volumes attached deleted: how many, E_BUSY while the account is there
 */
IMPORT INT  knl_usres_drop( CONST TS_UUID *user, BOOL objs );
IMPORT BOOL knl_ses_sys( CONST char *role, TS_UUID *p_uuid );	/* SYSROLE_SESSION, SYSROLE_MS_SHARED: the asker's own session's */

IMPORT ER  ob_get_crd( T_OBCRD *pk_crd );
IMPORT ER  ob_login( CONST TS_UUID *user, CONST UB *password );
IMPORT ER  ob_set_pwd( CONST TS_UUID *user, CONST UB *password );

/*
 * Seals (design 8.7.5): HMAC-SHA256 of len bytes of data with a secret
 * key of the calling user's own, which the object layer makes when the
 * user first seals and keeps where no process reads it. ob_seal writes
 * the seal (OB_SEAL_LEN bytes); ob_unseal answers E_OK when the seal is
 * the one the data has for the calling user, E_OBJ when it is not -- the
 * data changed, another user or another machine made it, or the key was
 * made anew. ob_seal_reset makes the key of a user anew (NULL: the
 * caller's), so that every seal made with it before no longer matches:
 * the user itself, or an administrator. Up to OB_SEAL_MAX bytes.
 * knl_ob_seal_as and knl_ob_unseal_as are the kernel's, for a user given.
 */
#define OB_SEAL_LEN	32
#define OB_SEAL_MAX	( 1024 * 1024 )

IMPORT ER  ob_seal( CONST void *data, SZ len, UB seal[OB_SEAL_LEN] );
IMPORT ER  ob_unseal( CONST void *data, SZ len, CONST UB seal[OB_SEAL_LEN] );
IMPORT ER  ob_seal_reset( CONST TS_UUID *user );

/*
 * A file taken in (an object of the file's form, "tessronos.file" in its
 * metadata) whose record 1 a program has written again: its record 0
 * (the xmlTAD that shows it) and its metadata (the size, the kind, the
 * time it was changed) made again from what record 1 now holds, as the
 * POSIX view does when a file written through it is closed. Only for a
 * process that may write the object (E_OACV otherwise); E_PAR for an
 * object not of the file's form. The object is not to be open for
 * writing by the caller then.
 */
IMPORT ER  ts_xf_refresh( CONST TS_UUID *uuid );

/*
 * An empty object of the file's form made on the volume of box and
 * linked from it, named by the file's name, as the POSIX view makes one
 * when a program creates a file there; its UUID in *p_uuid. The bytes
 * are then written into its record 1 and ts_xf_refresh called. Only for
 * a process that may write box (E_OACV otherwise).
 */
IMPORT ER  ts_xf_create( CONST UB *filename, CONST TS_UUID *box, TS_UUID *p_uuid );
IMPORT ER  knl_ob_seal_as( CONST TS_UUID *user, CONST void *data, SZ len, UB seal[OB_SEAL_LEN] );
IMPORT ER  knl_ob_unseal_as( CONST TS_UUID *user, CONST void *data, SZ len, CONST UB seal[OB_SEAL_LEN] );

/*
 * The administrator's rights a process was given for one operation --
 * by the desktop, once the person typed the administrator's password
 * (DT_RQ_ADMIN of ts/dtreq.h) -- given back: the process acts again as
 * it did before. They go by themselves after OB_ADM_MS, and they are
 * never passed on to a child. E_OK also when there were none.
 */
#define OB_ADM_MS	120000
IMPORT ER  ob_end_adm( void );

/*
 * Several changes to objects on the volume 'on' is on, made real
 * together: a record written and the counts it changes. E_NOSPT on a
 * volume that keeps no log (the FAT store), where each change is made
 * as it comes.
 */
IMPORT ER  ob_beg_trx( CONST TS_UUID *on );
IMPORT ER  ob_end_trx( CONST TS_UUID *on, BOOL commit );

/*
 * The volume an object of the file manager is on (NULL, or a UUID of 0:
 * the first volume, where objects made with no place given go): how big
 * it is and how much of it is free, in blocks. Asking of an object needs
 * the right to read its attributes. E_NOSPT: the object is on no volume
 * (memory, a device, a window).
 */
typedef struct {
	UD	blocks;			/* all of it */
	UD	bfree;			/* not in use */
	UINT	bsize;			/* bytes of a block */
	INT	nobj;			/* objects on it */
} T_OBVOL;

IMPORT ER  ob_ref_vol( CONST TS_UUID *near, T_OBVOL *pk_vol );

/*
 * The UUID of the volume an object of the file manager is on, and this
 * machine's UUID (design 8.3): what the id of a link names, before the
 * object's own UUID, when the object is on another volume than the
 * record that holds the link. A program that writes links in its own
 * records says with them where their objects are, as the desktop does
 * when it saves (om_store_save). p_vol or p_mach may be NULL; obj may be
 * NULL only when p_vol is. Asking of an object needs the right to read
 * its attributes. E_NOEXS: there is no such object; E_NOSPT: it is on no
 * volume (memory, a device, a window).
 */
IMPORT ER  ob_ref_vid( CONST TS_UUID *obj, TS_UUID *p_vol, TS_UUID *p_mach );

/*
 * The journal of the volume an object is on written over with zeroes,
 * once all it holds is in place: what was written before leaves no copy
 * there (a record written again to put a secret out of it). Asking of
 * an object needs the right to write its records. E_OK at once on a
 * volume with no journal, E_NOSPT on an object on no volume.
 */
IMPORT ER  ob_wip_vol( CONST TS_UUID *near );

/* Volumes of the file manager: a TSFS store (ts_opn_vol's path and flags) */
IMPORT ER  ob_att_vol( CONST char *path, UINT flags );
IMPORT ER  ob_det_vol( CONST char *path );

/*
 * The protection domain of a volume (design 18.9): protection that
 * every object on it is looked at through before its own. What the
 * domain allows is an upper bound on what the object's own protection
 * gives, except that the owner of an object may still change its
 * protection. A volume without one bounds nothing. Setting it is an
 * administrator's; NULL takes it away. It is kept on the volume, so it
 * goes where the medium goes.
 */
IMPORT ER  ob_get_dom( CONST char *vol, T_OBPRT *pk_prt, SZ size, SZ *p_asize );
IMPORT ER  ob_set_dom( CONST char *vol, CONST T_OBPRT *pk_prt );

/* ---------------------------------------------------------------- the kernel's */

IMPORT ER   knl_ob_init( void );

/*
 * The volumes attached (ob_att_vol, and the system's at the start): the
 * path each was attached with, cut to 'stride' bytes, one after another
 * in buf, the first volume first. Answers how many there are, at most max.
 */
IMPORT INT  knl_obfile_vols( UB *buf, INT stride, INT max );
/* How many volumes are attached: room for knl_obfile_vols */
IMPORT INT  knl_obfile_nvol( void );

/*
 * A volume attached, by its path (design 7.6): whether it is the native
 * store, its own UUID, its top object (the object a disk is shown by,
 * zero while it has none), and how many objects of it are open.
 * 'system' is the first volume, where the system's objects are. Its
 * label, of any length, is read with knl_obfile_vol_label.
 */
typedef struct {
	BOOL	native;
	BOOL	system;
	BOOL	rdonly;
	TS_UUID	vuuid;
	TS_UUID	top;
	INT	open;
	BOOL	foreign;		/* another machine's system volume (knl_obfile_foreign) */
} T_OBFVREF;

IMPORT ER   knl_obfile_vol_ref( CONST char *path, T_OBFVREF *pk );
/*
 * The label of a volume attached, whole: the name of its top object,
 * or, on a volume without one, the copy the superblock keeps. As
 * ob_ref_nam puts a name: at most size bytes, the whole size in
 * *p_asize.
 */
IMPORT ER   knl_obfile_vol_label( CONST char *path, UB *buf, SZ size, SZ *p_asize );
/*
 * After an object was renamed: when it is the top of its native volume,
 * the superblock's copy of the label is written again, cut at a whole
 * letter, and the name the volume is known by follows (E_OK for an
 * object that is no volume's top).
 */
IMPORT ER   knl_obfile_label_sync( CONST TS_UUID *uuid );
/*
 * An object's times read and set by the kernel itself, with no rights
 * asked (OB_TIM_* in mask): for a write the store makes on its own
 * behalf that is no change of the contents (a record's name for itself
 * following a rename), whose time of modification is put back after.
 */
IMPORT ER   knl_obfile_get_tim( CONST TS_UUID *uuid, T_OBTIM *pk );
IMPORT ER   knl_obfile_set_tim( CONST TS_UUID *uuid, UINT mask, CONST T_OBTIM *pk );
/*
 * The top of a native volume just made (knl_tsfs_format) given the
 * default protection of an object crd makes, as ob_cre_obj gives one made
 * with none said; a top protected already is left as it is.
 */
IMPORT ER   knl_obfile_top_prot( CONST char *path, CONST T_OBCRD *crd );

/*
 * The top object of a native volume set: an object on it, held once so
 * that it is never garbage; NULL takes it away.
 */
IMPORT ER   knl_obfile_set_top( CONST char *path, CONST TS_UUID *uuid );

/* The path the volume an object is on was attached with (E_NOEXS: on none attached) */
IMPORT ER   knl_obfile_path_of( CONST TS_UUID *uuid, UB *buf, INT max );

/*
 * A number that changes whenever a volume is attached, detached or
 * goes with its medium, for one that shows the volumes to look again.
 */
IMPORT UW   knl_obfile_serial( void );

/* Entries of the volume table made so far, and how many are volumes attached now */
IMPORT INT  knl_obfile_slots( INT *p_used );

/*
 * Volumes by their own UUIDs (design 8.3): the name of one attached
 * since the start, attached now or not; the UUID of the volume an object
 * is on; whether one is attached now; and this machine's UUID, as the
 * outer part of a link's id names it (its system volume's).
 */
/* The name, whole: as ob_ref_nam puts a name, at most size bytes, the whole size in *p_asize */
IMPORT ER   knl_obfile_vol_nam( CONST TS_UUID *vuuid, UB *buf, SZ size, SZ *p_asize );
IMPORT ER   knl_obfile_vuuid_of( CONST TS_UUID *uuid, TS_UUID *p_vuuid );
IMPORT BOOL knl_obfile_vuuid_on( CONST TS_UUID *vuuid );
IMPORT ER   knl_obfile_machine( TS_UUID *p_uuid );

/*
 * Whether the volume attached with a path had been attached before since
 * the start (its disk taken out and put back): what is emptied at each
 * start is emptied the first time only.
 */
IMPORT BOOL knl_obfile_again( CONST char *path );

/*
 * The volume (TSFS's number) an object is on, E_NOEXS when on none
 * attached; the one attached with a path; the first, the system's
 */
IMPORT ID   knl_obfile_vol_of( CONST TS_UUID *uuid );
IMPORT ID   knl_obfile_vol_path( CONST char *path );
IMPORT ID   knl_obfile_first_vol( void );

/*
 * The devices: a number that changes whenever one or a medium came or
 * went, and the names of the disks and partitions there are now
 * (OB_DV_NAME bytes each, at most max).
 */
IMPORT UW   knl_obdev_serial( void );
IMPORT INT  knl_obdev_disks( UB *buf, INT max );

/*
 * The volumes of objects to be attached again at the next start (design
 * 11.26), kept in the device box: their UUIDs and their top objects, at
 * most max; and one put in (keep) or taken out.
 */
IMPORT INT  knl_obdev_vols_get( TS_UUID *vuuid, TS_UUID *top, INT max );
IMPORT ER   knl_obdev_vols_put( CONST TS_UUID *vuuid, CONST TS_UUID *top, BOOL keep );

/* The native volumes attached now: TSFS's numbers and their own UUIDs, at most max */
IMPORT INT  knl_obfile_natives( ID *ids, TS_UUID *vu, INT max );

/*
 * Links between volumes (design 8.3). A volume keeps a record of the
 * links objects of other volumes make to its objects -- which volume,
 * which object, how many -- in an object of its own the superblock names
 * (T_TSFSBLK_SB.xref_uuid), whose xmlTAD record links to each such object
 * once for each of them, so that they are counted, never garbage, and
 * reached for the check. knl_obxref_move moves the record by one link;
 * knl_obxref_drain takes what the link tables of the native volumes made
 * and gave up (ts_obj_xq_take) into the records; knl_obxref_sync makes
 * the records of a volume just attached and of the others agree with the
 * link tables of the volumes there now, which is how a link made or
 * given up while the other volume was away is put right.
 * knl_obxref_list gives a volume's record: the volume and the object
 * linking, the object linked to, how many.
 */
typedef struct {
	TS_UUID	from_vol;
	TS_UUID	from_obj;
	TS_UUID	target;
	INT	count;
} T_OBXREF;

IMPORT void knl_obxref_init( void );
IMPORT ER   knl_obxref_move( CONST TS_UUID *hvol, CONST TS_UUID *host, CONST TS_UUID *target, INT d );
IMPORT void knl_obxref_drain( void );
IMPORT ER   knl_obxref_sync( ID vol );
IMPORT INT  knl_obxref_list( ID vol, T_OBXREF *buf, INT max );
/*
 * Whether the object a UUID names is on the volume attached with this
 * path: the object found by the UUID (knl_obfile_vol_of), not merely one
 * of the same UUID on that volume, which another machine's system
 * volume holds for every object of the system (knl_obfile_foreign)
 */
IMPORT BOOL knl_obfile_on( CONST TS_UUID *uuid, CONST char *path );
/*
 * Whether the volume attached with this path is another machine's
 * system volume (design 8.3): a native volume holding the system box
 * that is not this machine's system volume. Its objects of the same
 * UUIDs as this system's are found after those of the other volumes;
 * nothing of it is emptied at the start.
 */
IMPORT BOOL knl_obfile_foreign( CONST char *path );
/*
 * The UUID of the volume an object a link names is on, as seen from a
 * record of the volume 'near': an object of that UUID on 'near' itself
 * when there is one (a link without a volume in a record means the
 * record's own volume), else the one knl_obfile_vol_of finds.
 */
IMPORT ER   knl_obfile_vuuid_near( CONST TS_UUID *uuid, CONST TS_UUID *near, TS_UUID *p_vuuid );
/*
 * An object as the store below the object layer knows it: the volume
 * (TSFS's number) it is on and the UUID it has there. An alias (an
 * object of another machine's system volume that has the UUID of one of
 * this system's, design 8.3) is that object of the other volume under
 * its own UUID; any other UUID is itself, on the volume knl_obfile_vol_of
 * finds. What calls knl_tsfs_* or ts_* on an object found by its UUID
 * passes the volume and the UUID this answers. E_NOEXS on no volume.
 */
IMPORT ER   knl_obfile_real( CONST TS_UUID *in, ID *p_vol, TS_UUID *p_real );
/*
 * The alias of the object of a UUID on the volume attached with a path
 * (another machine's system volume): E_NOEXS when that volume gives the
 * UUID none, the object being reached by the UUID itself
 */
IMPORT ER   knl_obfile_alias( CONST char *path, CONST TS_UUID *orig, TS_UUID *p_alias );
/*
 * Whether a disk ("uda", "uda0") is a USB medium the person at the
 * machine may attach and detach volumes of without the administrator
 * (design 8.7.1): one the system uses nothing of -- the system volume
 * is not on it, nor anything mounted outside FS_MEDIA_DIR (the disk
 * the machine started from). Volumes the person attached from it do
 * not make it the system's.
 */
IMPORT BOOL knl_obdev_medium_person( CONST UB *name );
IMPORT ER   knl_ob_prc_start( ID pid, ID ppid, BOOL person );	/* a process was made: E_NOEXS, no session to join (knl_ses_join) */
IMPORT void knl_ob_act_arm( UINT ticket );	/* what this task starts now carries wm_act_ticket's; 0 ends it */
IMPORT UINT knl_ob_act_take( ID pid );		/* the ticket the process was started with, once; 0 none */
IMPORT void knl_ob_rank_arm( UINT group, UINT rank );	/* what this task starts now is of a group opened together (wm_set_rank); 0 ends it */
IMPORT UINT knl_ob_rank_take( ID pid, UINT *p_rank );	/* the group the process was started in and its place, once; 0 none */
IMPORT void knl_ob_prc_end( ID pid );		/* it is going: its keys close */
IMPORT void knl_ob_prc_gone( ID pid );		/* it is gone: its credentials go */
IMPORT UINT knl_ob_permit( CONST T_OBCRD *crd, CONST T_OBPRT *prt, INT recno );

/*
 * The kernel's protections, in memory of their own (Kfree them): one of
 * nacl entries and nrmask limits, zeroed; a copy; and an object's, as
 * ob_get_prt reads it. NULL when there is no memory, or no such object.
 * knl_ob_prt_room makes p (which it frees) one of nacl entries and
 * nrmask limits, keeping those it had.
 */
IMPORT T_OBPRT *knl_ob_prt_new( INT nacl, INT nrmask );
IMPORT T_OBPRT *knl_ob_prt_dup( CONST T_OBPRT *p );
IMPORT T_OBPRT *knl_ob_prt_get( CONST TS_UUID *uuid );
IMPORT T_OBPRT *knl_ob_prt_room( T_OBPRT *p, INT nacl, INT nrmask );

/*
 * The kernel's: the metadata read whole, however long -- of an open
 * key, or of an object by its UUID without asking anyone's leave -- in a
 * buffer of its own (Kfree it) with room bytes more after the text and a
 * nought after that. The length, the bytes the buffer holds in *p_cap
 * (NULL: not wanted), or an error.
 */
IMPORT INT  knl_ob_atr_all( ID key, INT room, UB **p_buf, INT *p_cap );
IMPORT INT  knl_ob_meta_all( CONST TS_UUID *uuid, INT room, UB **p_buf, INT *p_cap );

/*
 * The kernel's: the count of links to a stored object set to cnt, for
 * what has counted the links itself -- a copy made (om_copy.c), the
 * counts made again from the records (om_store_recount) -- in one hold
 * of its volume's lock (knl_tsfs_set_ref), and told as a change of its
 * attributes, as ob_lnk_obj tells it. The count is not a member that a
 * text written by ob_set_atr can change (design 7.2).
 */
IMPORT ER   knl_ob_set_ref( CONST TS_UUID *uuid, INT cnt );

/* Who wrote the message last read from a channel (0 the kernel), and whether a process is an administrator */
IMPORT ID   knl_obchan_last_from( CONST TS_UUID *uuid );
IMPORT BOOL knl_ob_pid_admin( ID pid );

/*
 * The sessions (design 8.7.8, obsess.c): what one person uses at the
 * machine from the login to the logout. Session 0 (OB_SES_SYSTEM) is
 * the system's and is always there; a user has one session at most.
 * The table has no fixed bound. One session at a time is the active one
 * (on the screen, given the input): a user's, or the system's when none
 * is. Every process belongs to one: one the kernel starts as the system
 * to the system's, one started for the person (TS_PRC_USER) to the
 * active one, any other to its parent's; changing its credentials does
 * not change it.
 *
 * knl_ses_create: the session of the user crd names, the one they have
 * or a new one (locked until switched to), its programs acting as crd
 * without the administrators' group; E_NOMEM for another than the
 * first while memory is short, E_PAR for the system. knl_ses_switch:
 * sid made the active one, the one before locked (OB_SES_SYSTEM: the
 * system's alone on the screen). knl_ses_lock: sid locked, the system's
 * active when it was. knl_ses_end: sid ending, gone with its last
 * process. knl_ses_front: the active one. knl_ses_of: a process's, for
 * a task of the kernel (pid 0) the one it works for (the one it set by
 * knl_ses_work, else the active one); E_NOEXS for none. knl_ses_work:
 * the calling task of the kernel works for session sid until it sets
 * another, a negative sid for none (the active one again); the one set
 * before, negative for none, E_CTX for a process's task. knl_ses_crd: what the programs of sid act as (the
 * system for OB_SES_SYSTEM), a kept set never freed; NULL for no such
 * session. knl_ses_uuid: its object's UUID (OB_S_SESSION). knl_ses_find:
 * the number of the session of an object. knl_ses_info: what it is, the
 * name in memory of its own (Kfree it). knl_ses_list: the numbers there
 * are, at most max put in buf; how many there are.
 */
#define OB_SES_SYSTEM	0		/* the system's session */

#define OB_SES_ACTIVE	1		/* on the screen, given the input */
#define OB_SES_LOCKED	2		/* logged in, not on the screen */
#define OB_SES_ENDING	3		/* logging out: gone with its last process */

typedef struct {
	ID		sid;		/* its number */
	TS_UUID		uuid;		/* its object; zero before there was a clock */
	TS_UUID		user;		/* its owner */
	CONST T_OBCRD	*crd;		/* what its programs act as */
	UINT		state;		/* OB_SES_* */
	INT		nprc;		/* its processes */
	D		login;		/* when it was made, seconds since 1970 */
	D		locked;		/* when it was last locked, 0 never */
	UB		*name;		/* its owner's name (Kfree it); NULL for no memory */
} T_SESINFO;

IMPORT ID   knl_ses_create( CONST T_OBCRD *crd );
IMPORT ER   knl_ses_switch( ID sid );
IMPORT ER   knl_ses_lock( ID sid );
IMPORT ER   knl_ses_end( ID sid );
IMPORT ID   knl_ses_front( void );
IMPORT ID   knl_ses_of( ID pid );
IMPORT ID   knl_ses_work( ID sid );
IMPORT CONST T_OBCRD *knl_ses_crd( ID sid );
IMPORT ER   knl_ses_uuid( ID sid, TS_UUID *p_uuid );
IMPORT ID   knl_ses_find( CONST TS_UUID *uuid );
IMPORT ER   knl_ses_info( ID sid, T_SESINFO *p );
IMPORT INT  knl_ses_list( ID *buf, INT max );

/*
 * knl_ses_of_user: the number of the session user has, one that is not
 * ending; E_NOEXS when they have none (OB_SES_SYSTEM for the system).
 *
 * knl_ses_hook: fn is called from then on whenever the sessions change,
 * as the subsystems that keep something of the person at the machine
 * (かな漢字変換, the person's settings, the networks saved, the media)
 * follow them. OB_SES_EV_SWITCH: sid made the active session, other the
 * one before, user sid's owner (the system for OB_SES_SYSTEM). It is
 * called for every change of the active one, by knl_ses_switch,
 * knl_ses_lock and knl_ses_end alike. OB_SES_EV_END: sid began to end
 * (the logout), user its owner. OB_SES_EV_GONE: sid went from the table,
 * user its owner. fn is called in the task that changed the session,
 * after the lock of the sessions is let go, and the windows have
 * followed (knl_wm_ses_switched); it does little and does not wait for
 * anything slow: reading and writing objects is handed to a task of the
 * subsystem's own. A hook is never taken back; there is no bound on how
 * many there are.
 */
#define OB_SES_EV_SWITCH	1
#define OB_SES_EV_END		2
#define OB_SES_EV_GONE		3

typedef void (*FP_SESHOOK)( UINT ev, ID sid, ID other, CONST TS_UUID *user );

IMPORT ID   knl_ses_of_user( CONST TS_UUID *user );
IMPORT ER   knl_ses_hook( FP_SESHOOK fn );

/*
 * The seat (design 8.7.8 安全の境目), as logind's active session of a
 * seat. knl_ses_bound: the session that bounds process pid on the screen
 * and at the devices -- knl_ses_of, but E_NOEXS for a process of the
 * system's session that does not act as the system, which is shown on
 * no screen rather than on every one. knl_ses_at_front: whether pid acts
 * for the person at the machine now -- a process of the active session,
 * or the system's (a task of the kernel working for no other session, a
 * process of the system's session acting as the system); かな漢字変換,
 * the look table, the sound of the whole machine, the wireless network
 * and the raw USB devices are worked by these alone. knl_ses_power_may:
 * whether pid may put the machine to sleep or set its power policy --
 * E_OK at the front or with no other person logged in, else for an
 * administrator alone (E_OACV).
 */
IMPORT ID   knl_ses_bound( ID pid );
IMPORT BOOL knl_ses_at_front( ID pid );
IMPORT ER   knl_ses_power_may( ID pid );

/*
 * The bounds between the sessions (design 8.7.8, 安全の境目).
 * knl_ses_tag: the tag of what the processes of sid write to the
 * console (tm_putstring_tag), a serial never given to another session;
 * TM_LOG_ALL for none. knl_ses_admin: whether sid's owner logged in as
 * one of the administrators' group. knl_ses_log_view: what of the
 * console process pid may read (tm_log_read_tag): everything for an
 * administrator, the system, a task of the kernel and a session of a
 * person of the administrators' group, else its own session's lines
 * alone. knl_ses_mem_short: free memory is short of what another login
 * needs while a user's session other than the active one is kept.
 */
IMPORT UW   knl_ses_tag( ID sid );
IMPORT BOOL knl_ses_admin( ID sid );
IMPORT UW   knl_ses_log_view( ID pid );
IMPORT BOOL knl_ses_mem_short( void );

/*
 * The person at the machine (design 18.10, 8.7.8). Nobody uses the
 * machine without logging in: the desktop logs a person in by making
 * their session (knl_ses_create) and switching to it (knl_ses_switch).
 * knl_ob_crd_users: the ordinary users' group alone, for judging what
 * that group may do (its user is 利用者, whom no process acts as).
 * knl_ob_user_make: a person's account made (a task of the kernel only),
 * of the ordinary users' group and, with admin, the administrators'.
 * knl_ob_is_user: whether an account is a person's (none of the system,
 * 管理者, 利用者), *p_admin whether of the administrators' group.
 * knl_ob_admin_self: whether the owner of the session the asker works for
 * is of the administrators' group and has a password.
 * knl_ob_admin_check: whether password is that owner's own, for one who
 * is (E_OK; E_OACV when not, and for anyone else, who is asked the name
 * too); E_NOEXS when there is nobody to ask; password NULL asks only
 * that (E_OK: there is). knl_ob_admin_check_as: whether name (UTF-8) and
 * password are a person's of the administrators' group (E_OK; E_OACV
 * when not, the name and the password not told apart; E_NOEXS none to
 * ask). 管理者 is the system's own account and makes nobody an
 * administrator. knl_ob_admin_old: whether
 * password is 管理者's as a system before R1.600 set it (E_NOEXS none),
 * for the first user to take over. knl_ob_seal_move: the seal key of
 * one user kept as another's too. knl_ob_adm_give: process pid an
 * administrator for ms (0: OB_ADM_MS), until ob_end_adm; knl_ob_adm_give_to
 * the same only while pid is still the process of UUID proc (E_NOEXS
 * when it is gone, its number another's now); knl_ob_adm_held
 * whether it is one so. knl_ob_trusted: whether a program the kernel
 * starts is one the system trusts with its own rights (knl_ob_crd_system).
 */
IMPORT CONST T_OBCRD knl_ob_crd_users;
IMPORT ER   knl_ob_user_make( CONST UB *name, CONST UB *password, BOOL admin, TS_UUID *p_user );
IMPORT BOOL knl_ob_is_user( CONST TS_UUID *user, BOOL *p_admin );
IMPORT BOOL knl_ob_admin_self( void );
IMPORT ER   knl_ob_admin_check( CONST UB *password );
IMPORT ER   knl_ob_admin_check_as( CONST UB *name, CONST UB *password );
IMPORT ER   knl_ob_admin_old( CONST UB *password );
IMPORT ER   knl_ob_seal_move( CONST TS_UUID *from, CONST TS_UUID *to );
IMPORT ER   knl_ob_adm_give( ID pid, UINT ms );
IMPORT ER   knl_ob_adm_give_to( ID pid, CONST TS_UUID *proc, UINT ms );
IMPORT BOOL knl_ob_adm_held( ID pid );
IMPORT BOOL knl_ob_trusted( CONST TS_UUID *prog );
/*
 * The persons' accounts changed for an administrator (システム環境設定's
 * 〈ユーザ管理〉, design 8.7.8), by a task of the kernel only (E_OACV for
 * a process): the desktop checks first that the asker is a person of the
 * administrators' group. knl_ob_user_admin: user made one of the
 * administrators' group, or taken out of it. knl_ob_user_drop: user's
 * account taken away. Both answer E_LIMIT for the last person of the
 * administrators' group taken out or away; knl_ob_user_drop answers
 * E_BUSY while the person has a session. E_PAR for none of the persons'
 * accounts.
 */
IMPORT ER   knl_ob_user_admin( CONST TS_UUID *user, BOOL admin );
IMPORT ER   knl_ob_user_drop( CONST TS_UUID *user );

/*
 * A user's own password, for the desktop that asks the person for it
 * (DT_RQ_PASSWORD). knl_ob_pwd_state: 1 when user has a password, 0
 * when not, E_PAR for the system,
 * E_OBJ when user is no account. knl_ob_pwd_change: the password set to
 * password (not empty: E_PAR); when one was set before, old must be it
 * (E_OACV when it is not, or NULL), and when none was, old is not
 * looked at. 利用者's account is made then, owned by the system as
 * 管理者's is. Who may change whose is the caller's to decide: these ask
 * no credentials.
 */
IMPORT INT  knl_ob_pwd_state( CONST TS_UUID *user );
IMPORT ER   knl_ob_pwd_change( CONST TS_UUID *user, CONST UB *old, CONST UB *password );

/*
 * A call of a process refused for want of a right (E_OACV): told on the
 * console as "!OACV! pid=N "program" at obj=UUID type=T.S "name"
 * want=0x.. may=0x.." when built with make UITEST=1 or OACVLOG=1, and
 * nothing otherwise. 'at' says what was refused (open, record, key,
 * object, run, protection, svc, ...); u may be NULL, when the line has
 * no obj, type and name, and for a call of the table of rights want is
 * the function code and may the right.
 */
IMPORT void knl_ob_deny_note( CONST char *at, CONST TS_UUID *u, UINT want, UINT may );

/*
 * The calling task of the kernel makes objects for the person at the
 * machine (on) or as the system (off): a real object it makes with no
 * protection given is the owner's of the session the task works for
 * (knl_ses_of, knl_ses_crd) -- what the
 * desktop's tasks make as the person works.
 */
IMPORT void knl_ob_make_for_person( BOOL on );

/*
 * An edge of what comes in to be read -- the console's log, a serial
 * port's bytes, what a pseudo terminal has for its master -- told as
 * OB_E_CHANGE of a record once each time something comes after a read
 * of it found nothing.
 *
 * The read that finds nothing arms the edge (knl_obedge_arm), and what
 * puts something in says so (knl_obedge_came), both under the lock of
 * what is read: what comes after a read that found nothing always finds
 * the edge armed, and makes the notice due. A reader that is told reads
 * until it finds nothing again, which arms the edge once more, and then
 * waits; what came while it read is read with the rest, and what comes
 * after it found nothing is told again. Nothing that comes is left
 * untold, and a notice may at most find nothing left to read.
 *
 * knl_obedge_came only marks the notice due. Whoever may post it -- a
 * task, out of the lock of what is read -- takes it once with
 * knl_obedge_take. Where nobody may post (an interrupt handler, the
 * console's lock), knl_ob_edge_kick wakes the task that posts the due
 * notices of the edges given it with knl_ob_edge_add, at once or, from
 * under a lock of the kernel, as that lock is let go: the record recno
 * of the object uuid, or of the device object of the device devnm; look,
 * when there is one, is called each time the task comes round, for a
 * device that says nothing of what comes in (a port without an
 * interrupt), and answers whether it is to be looked at again soon.
 */
typedef struct {
	volatile UW	armed;		/* a read found nothing */
	volatile UW	due;		/* something came after it: to be told */
} T_OBEDGE;

static __inline__ void knl_obedge_arm( T_OBEDGE *e )
{
	__atomic_store_n(&e->armed, 1, __ATOMIC_SEQ_CST);
}

static __inline__ BOOL knl_obedge_came( T_OBEDGE *e )
{
	if ( __atomic_exchange_n(&e->armed, 0, __ATOMIC_SEQ_CST) == 0 ) {
		return FALSE;
	}
	__atomic_store_n(&e->due, 1, __ATOMIC_SEQ_CST);
	return TRUE;
}

static __inline__ BOOL knl_obedge_take( T_OBEDGE *e )
{
	return (BOOL)( __atomic_exchange_n(&e->due, 0, __ATOMIC_SEQ_CST) != 0 );
}

IMPORT ER   knl_ob_edge_add( T_OBEDGE *e, CONST TS_UUID *uuid, CONST UB *devnm, INT recno,
			     BOOL (*look)( void ) );
IMPORT void knl_ob_edge_kick( T_OBEDGE *e );

/*
 * Something happened on an object: the notices asked for it are sent.
 * 'n' gives the details (code, place, when) and may be NULL. A manager
 * calls it holding none of its own locks, since a notice may go to an
 * object the same manager keeps.
 */
IMPORT void knl_ob_post( CONST TS_UUID *uuid, INT recno, UINT event, CONST T_OBNTM *n );

/*
 * The same, told to those who watch 'watched' -- an object that stands
 * for a whole class, such as the list of the devices -- with the notice
 * naming 'uuid', the object it happened on.
 */
IMPORT void knl_ob_post_as( CONST TS_UUID *watched, CONST TS_UUID *uuid, INT recno,
			    UINT event, CONST T_OBNTM *n );

/*
 * The same with who did it (T_OBNTMW, for a request with OB_N_WHO): by
 * the process, how OB_BY_*. A change written (OB_BY_WRITE), called in
 * the writer's task, is not told back to the writer: what it wrote it
 * knows. A process is known by its number (by), and the system's tasks,
 * all process 0, each by the task that made the request. knl_ob_post
 * and knl_ob_post_as tell OB_BY_PERSON, by 0.
 */
IMPORT void knl_ob_post_by( CONST TS_UUID *watched, CONST TS_UUID *uuid, INT recno,
			    UINT event, CONST T_OBNTM *n, ID by, UINT how );

/*
 * An input's notice to the object uuid, as knl_ob_post tells it (record
 * -1, by the person), whose first copy that goes into a channel of a
 * request of process pid is marked: when that process's reader takes it
 * off the channel, mark is told in the reader's task before the read
 * returns, or, when the channel goes with it still on it, that it was
 * thrown away (knl_obchan_hooks). TRUE when a copy went in marked; FALSE
 * when none did (no such request, a port that is not a channel, a full
 * channel), and nothing will be told of the mark.
 */
IMPORT BOOL knl_ob_post_mark( CONST TS_UUID *uuid, UINT event, CONST T_OBNTM *n, ID pid, UW mark );
IMPORT void knl_obchan_hooks( void (*taken)( UW mark ), void (*dropped)( UW mark ) );

/*
 * The change serial of an object moved on (8.8.2) for a change that did
 * not come through a record written: a part's value the person changed.
 */
IMPORT void knl_ob_chg_bump( CONST TS_UUID *uuid );

/*
 * Whether anyone asked to be told 'event' on the object, and which
 * process asked first (0: the kernel): the one something handed to the
 * object with that event goes to (a drop, OB_E_DROP).
 */
IMPORT BOOL knl_ob_taker( CONST TS_UUID *uuid, UINT event, ID *p_pid );

/*
 * A grant: process pid may open the object by its UUID with 'ops' as
 * well as with what its credentials allow, until it ends or the grant
 * is taken back (ops 0). The oldest grant gives way when there is no
 * room.
 */
IMPORT void knl_ob_grant( ID pid, CONST TS_UUID *uuid, UINT ops );

/* What process pid holds granted on the object, 0 nothing */
IMPORT UINT knl_ob_granted( ID pid, CONST TS_UUID *uuid );

/*
 * What a driver says to the device manager: a medium put in or taken
 * out of the device of that name (OB_E_ATTACH / OB_E_DETACH on its
 * object), and the list of devices changed -- one registered or taken
 * away -- which is told the same way for each that came or went.
 */
IMPORT void knl_obdev_media( CONST UB *devnm, BOOL in );
IMPORT void knl_obdev_changed( void );

/*
 * Whether a process with these credentials may name a path through
 * fs_: only a plain path, and not into an object store's directory
 * unless it is an administrator (design 18.9); a volume the system
 * mounted for itself (/boot, /tslog) not at all unless it is one, and a
 * medium under FS_MEDIA_DIR only when it mounted it (knl_fs_mount_kind,
 * design 7.2).
 */
IMPORT BOOL knl_fs_path_let( CONST char *path, CONST T_OBCRD *crd );

/*
 * The object a key names, when the key is the calling process's and
 * allows at least 'ops': what a layer outside the object layer uses to
 * take a key as the right to act on the object (a window drawn in).
 * knl_ob_key_rec asks it of one record, through the record's own limit
 * as reading or writing that record would (the blocks of a disk
 * mounted). E_ID: not a key; E_OACV: another's, or not allowed.
 */
IMPORT ER   knl_ob_key_uuid( ID key, UINT ops, TS_UUID *p_uuid );
IMPORT ER   knl_ob_key_rec( ID key, UINT ops, INT recno, TS_UUID *p_uuid );

/* The object of the device of that name (E_NOEXS: none) */
IMPORT ER   knl_obdev_uuid( CONST UB *devnm, TS_UUID *p_uuid );

/*
 * The name of the disk (a device of the device management with blocks
 * larger than a byte, a partition among them) whose object u is: E_OK,
 * the name in name (L_DEVNM bytes and a subunit's number, at most max
 * with its nought); E_NOEXS for another device or none.
 */
IMPORT ER   knl_obdev_disk_name( CONST TS_UUID *u, UB *name, INT max );

/*
 * A device the device management does not have: a keyboard, the
 * screen, a bank of pins, a device on the USB bus, the random source.
 * Whoever serves it adds it under a name and says in T_OBDVOPS what its
 * records are; the device manager gives it a UUID (the fixed one given,
 * or one kept in the device box under the name), lists it, protects it
 * and tells of it coming and going as of any device.
 *
 * The ops are called holding none of the manager's locks. 'pos' is a
 * word of the key's own, zero when the key was opened, for a record
 * read as a stream or for what the device keeps for that key (opened
 * may set it; closed is called once when the key is closed, its process
 * ending included); 'ops' are what the key may do.
 */
#define OB_DV_NAME	32		/* bytes of a name */

typedef struct {
	UINT	sub;			/* OB_S_* */
	CONST char *kind;		/* the attribute device.kind */
	INT	nrec;			/* records, the description included */
	UINT	mode;			/* the protection: owner the system, group the administrators */
	INT	xrec;			/* a record only a key that may control the device reaches, 0 none */
	UINT	xops;			/* what that record lets through then: OB_OP_READ, OB_OP_WRITE */
	INT	(*text)( void *ctx, UB *t, INT n, INT max );		/* record 0's paragraphs */
	INT	(*attr)( void *ctx, UB *j, INT n, INT max );		/* members of "device" */
	ER	(*rea)( void *ctx, UD *pos, INT recno, D off, void *buf, SZ size, SZ *p_asize );
	ER	(*wri)( void *ctx, UD *pos, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize );
	UD	(*size)( void *ctx, INT recno );
	void	(*opened)( void *ctx, UD *pos );		/* a key opened: where it starts */
	void	(*closed)( void *ctx, UD *pos );		/* a key closed: what it held let go */
	/*
	 * the user who owns the device, in place of the system: a device
	 * made for one process's use (the slave of a pseudo terminal, owned
	 * by whoever opened its master). E_OK with *p_user set; anything
	 * else, or NULL, leaves the system the owner
	 */
	ER	(*owner)( void *ctx, TS_UUID *p_user );
} T_OBDVOPS;

IMPORT ER   knl_obdev_add( CONST UB *name, CONST TS_UUID *fixed, CONST T_OBDVOPS *ops, void *ctx,
			   TS_UUID *p_uuid );
IMPORT ER   knl_obdev_del( CONST UB *name );

/* Something happened on such a device: told on it and on the list of the devices */
IMPORT void knl_obdev_post( CONST TS_UUID *uuid, INT recno, UINT event, CONST T_OBNTM *n );

/* A paragraph of record 0 that links to an object */
IMPORT INT  knl_obdev_link( UB *t, INT n, INT max, CONST TS_UUID *u, CONST UB *name );

/*
 * The devices that are not in the device management are made objects
 * once the object layer is up (knl_obdev_start), and the ones on the
 * USB bus again whenever one comes or goes (knl_obusb_changed, called
 * by the USB manager holding none of its locks).
 */
IMPORT void knl_obdev_start( void );
IMPORT void knl_obusb_changed( void );
IMPORT ER   knl_obusb_uuid( INT usbdev, TS_UUID *p_uuid );	/* the object of a USB device */
IMPORT ER   knl_obinput_uuid( UINT hid, TS_UUID *p_uuid );	/* of a keyboard or pointer */
IMPORT INT  knl_obusb_text( UB *t, INT max );			/* the system's record 4 */
IMPORT INT  knl_obdisp_text( UB *t, INT max );			/* the system's record 3 */
IMPORT void knl_obdisp_changed( void );				/* the screen came to another size */
IMPORT INT  knl_obhw_text( UB *t, INT max );			/* the system's record 9 */

/* What a subject may do to an object: its own protection within its volume's domain */
IMPORT UINT knl_ob_permit_on( CONST TS_UUID *uuid, CONST T_OBCRD *crd );

#ifdef __cplusplus
}
#endif

#endif /* __TS_OB_H__ */
