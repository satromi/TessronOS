/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_host.h
 *	TACL: what the C side of the program (tacl_host.c, tacl_src.c,
 *	tacl_main.c) gives the V8 side (tacl_v8.cc), in plain C types only.
 *	tacl_v8.cc is compiled with V8's own flags, which do not see the
 *	system's headers, so nothing here names them.
 *
 *	Every call answers an error of the system (< 0) or 0 and more. A
 *	UUID is 16 bytes; text is UTF-8 ending in 0. What is given back in
 *	memory of its own is let go with free.
 */

#ifndef __TACL_HOST_H__
#define __TACL_HOST_H__

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { unsigned char b[16]; } TH_UUID;

/* ------------------------------------------------------------ the run */

#define TH_RUN_ONCE	1		/* the script run once: opened, or by name at the console */
#define TH_RUN_STICK	2		/* stuck on a window as a 付箋 (T_DTSTICK) */
#define TH_RUN_STEP	3		/* a step of a route (tacl --step) */
#define TH_RUN_FUNC	4		/* a function of 〈機能〉 the person keeps for the script (T_DTFUNCS) */

typedef struct {
	int	mode;			/* TH_RUN_* */
	TH_UUID	script;			/* the script's object */
	int	has_target;		/* TH_RUN_STICK: the window stuck on; once: the object it works on */
	TH_UUID	target;
	int	target_win;		/* target is a window */
	int	has_subject;		/* TH_RUN_STEP: the route's paper */
	TH_UUID	subject;
	int	has_link;		/* started from a link: the object that holds it and its id */
	TH_UUID	parent;
	TH_UUID	vobjid;
	char	*args;			/* JSON of the arguments, NULL none */
	char	*fn;			/* TH_RUN_STEP: the function, "" the default export */
	char	*saved;			/* TH_RUN_STEP: route.saved as JSON, NULL none */
	TH_UUID	route;			/* TH_RUN_STEP: the route and the step */
	int	step;
	void	*func_arg;		/* TH_RUN_FUNC: the start-up argument (T_DTFUNCS), taken by th_begin */
	long	func_size;
	/* the end, set by tj_run */
	char	*result;		/* JSON of what the script gave, NULL none */
	char	*error;			/* the exception's words when it threw, NULL none */
} TH_RUN;

/* The script run (tacl_v8.cc): 0 it ended well, else what the process ends with */
int  tj_run( TH_RUN *r );
/* From another thread: what V8 runs now stopped (TerminateExecution) */
void tj_terminate( void );
/* Counted up each time the V8 side comes back to its loop; odd while it runs JavaScript */
extern volatile unsigned long tj_gen;

/* ------------------------------------------------------------ the C side's state */

/* Set when the run is to stop (the 付箋 closed, the window it is on gone) */
extern volatile int th_abort_flag;
/* What the run needs ready before the script starts: the channel, the 付箋's window, the parts' layer */
int  th_begin( TH_RUN *r );
void th_end( void );
/* The 付箋's window is still to be shown (TH_RUN_STICK): the run waits for it to close */
int  th_stuck( void );

/* ------------------------------------------------------------ errors and words */

#define TH_EC_OTHER	0
#define TH_EC_TIMEOUT	1		/* E_TMOUT */
#define TH_EC_STALE	2		/* E_CTX: changed since it was read */
#define TH_EC_BUSY	3		/* E_BUSY: the person holds it down */
#define TH_EC_DENIED	4		/* E_OACV: not allowed */
#define TH_EC_LIMIT	5		/* E_LIMIT: no more room */
#define TH_EC_GONE	6		/* E_NOEXS, E_OBJ, E_ID: no such thing, or not so */
#define TH_EC_ABORT	7		/* E_ABORT */
int  th_err_class( int er );
const char *th_err_name( int er );	/* "E_NOEXS" */
int  th_err_code( const char *name );	/* the error of that name ("E_PAR"), E_SYS none */

void th_out( const char *s );		/* a line on the console, "tacl: " before it */
void th_say( const char *s );		/* and on the 付箋's window */
long long th_now_ms( void );
/* The system's time zone as its IANA name ("UTC" for UTC set by its offset): its length, 0 none */
int  th_zone( char *name, int max );
void th_uuid_str( const TH_UUID *u, char *out );	/* 37 bytes */
int  th_str_uuid( const char *s, TH_UUID *u );

/* ------------------------------------------------------------ objects */

int  th_kind( const TH_UUID *u, unsigned *type, unsigned *sub );
char *th_name( const TH_UUID *u );
char *th_attr( const TH_UUID *u, const char *path );	/* JSON text; path NULL the whole metadata */
/* A record read whole (max 0), or at most max bytes of it; a channel or a device: what came, 0 bytes none */
int  th_rec_read( const TH_UUID *u, int rec, long max, unsigned char **buf, long *len );
/* The system's fixed objects: "random", "input", "display", "clock", "devlist", "system" */
int  th_fixed( const char *name, TH_UUID *u );
int  th_rec_write( const TH_UUID *u, int rec, const void *buf, long len );
int  th_rec_count( const TH_UUID *u );
int  th_links( const TH_UUID *u, TH_UUID **list );	/* the objects record 0 links to: how many */
int  th_find( const char *name, TH_UUID *u );
int  th_copy( const TH_UUID *u, const char *name, TH_UUID *out );
int  th_create( const char *name, const char *xml, long len, const TH_UUID *near, TH_UUID *out );
int  th_delete( const TH_UUID *u );
int  th_alive( const TH_UUID *u );
/* The script object's tessronos.tacl.needs, the names joined by commas ("" none); NULL no memory */
char *th_needs( const TH_UUID *u );

/* An object's events told to the run's channel with tag: the request, or an error */
int  th_watch( const TH_UUID *u, int rec, unsigned events, unsigned tag );
void th_unwatch( int nid );
/* The OB_E_* of an event's name ("change", "delete", "attach", "detach", "exit"), 0 none */
unsigned th_event_bit( const char *name );
const char *th_event_name( unsigned ev );

/* A device read through a key kept open (a key is told only what came since it read last) */
int  th_dev_open( const TH_UUID *u );
int  th_dev_read( int key, int rec, long max, unsigned char **buf, long *len );	/* 0 bytes: nothing came */
void th_dev_close( int key );
/* The input's events (T_HIDEV) in buf made JSON: [{"type":..,"code":..,..}, ...] */
char *th_hid_json( const unsigned char *buf, long len );

/* ------------------------------------------------------------ the script's text */

typedef struct {
	char	*src;			/* the JavaScript, ending in 0 */
	long	len;
	TH_UUID	*links;			/* the links of the record, in their order: $v(1) ... */
	int	nlinks;
} TH_SRC;

/* Record 0 of the object read as a script: its text, a link $v(n), one after import a module */
int  th_load( const TH_UUID *u, TH_SRC *s );
void th_src_free( TH_SRC *s );
/* The same of an xmlTAD text in memory (tacl_src.c) */
int  th_src_of( const char *xml, long len, TH_SRC *s );
/* The 固有データ of an applist entry: the script's link and the <args> (JSON, NULL none) */
int  th_data_of( const char *data, TH_UUID *script, char **args );

/* ------------------------------------------------------------ the loop */

#define TH_K_TL		1		/* a notice of the parts' layer (tl_notice): type TL_E_* */
#define TH_K_OBJ	2		/* an object watched (th_watch): tag, event */
#define TH_K_CLOSE	3		/* the 付箋's window is to close, or the window it is on went */
#define TH_K_JOB	4		/* a job of a worker thread ended: tag is the job's */

#define TH_TL_CHANGE	1
#define TH_TL_RELEASE	2
#define TH_TL_FUNC	3
#define TH_TL_GONE	4

typedef struct {
	int	kind;			/* TH_K_* */
	int	type;			/* TH_K_TL: TH_TL_* */
	unsigned tag;
	unsigned event;			/* TH_K_OBJ: the OB_E_* */
	int	code, x, y;
	unsigned serial;
	int	call;
	int	recno;
	TH_UUID	obj;
} TH_EV;

/* One notice waited for at most tmo ms: 1 and *ev, 0 none came */
int  th_wait( int tmo, TH_EV *ev );

/* ------------------------------------------------------------ windows and parts (lib/libtacl) */

int  th_win_find( const TH_UUID *shows, const char *title, TH_UUID *win );
int  th_win_close( const TH_UUID *win );
int  th_win_showing( const TH_UUID *obj, TH_UUID *win );
int  th_part_find( const TH_UUID *win, const char *name, int index, TH_UUID *part );
/*
 * By the definitions they come from (docs/design/10-display.md
 * 10.11.5): a panel of window win, or (win NULL) the window it is on,
 * by its box and number; a part in a window or a panel by its name, its
 * number (index below 0 none) or its key; an item of the window's menu
 * by its code, in definition def (NULL any), of value (hasval 0 any), and
 * of a list the program filled by its words (label NULL any)
 */
int  th_panel_find( const TH_UUID *win, const TH_UUID *box, int num, TH_UUID *out );
int  th_part_lookup( const TH_UUID *in, const char *name, int index, const char *key, TH_UUID *part );
int  th_menu_code( const TH_UUID *win, const char *code, const TH_UUID *def, int hasval, long long value,
		   const char *label );
/* Its value: *isnum and *num, or the letters in *str (freed by free); *serial read before it */
int  th_part_get( const TH_UUID *part, int *isnum, int *num, char **str, unsigned *serial );
int  th_part_push( const TH_UUID *part, unsigned serial );
int  th_part_choose( const TH_UUID *part, int isnum, int num, const char *s, unsigned serial );
int  th_part_text( const TH_UUID *part, const char *s, long len, unsigned serial );
int  th_part_watch( const TH_UUID *part, unsigned tag );
int  th_part_unwatch( const TH_UUID *part );
int  th_func_add( const TH_UUID *win, const char *name, unsigned flags, unsigned tag, int *item );
int  th_func_del( int item );
int  th_func_take( int item, int *call );
int  th_func_text( int call, char **s, long *len );
int  th_func_end( int call, int ok );
/*
 * TH_RUN_FUNC: the call the run was started for, taken by th_begin
 * before the process is restricted (0 none); what it works on (*target
 * OB_FN_T_*: 0 the whole content, 1 the letters selected, 2 objects),
 * its window, and the objects it was given: each one's real object and
 * what it holds (SHC_C_*), its xmlTAD read and written whole
 */
int  th_func_call( void );
int  th_func_target( int call, TH_UUID *win, unsigned *target, int *nobj );
int  th_func_obj( int call, int i, TH_UUID *obj, unsigned *kind );
int  th_func_obj_read( int call, int i, char **s, long *len );
int  th_func_obj_write( int call, int i, const char *s, long len );
int  th_func_step( int call, int done, int total );
int  th_peek_ask( void );
int  th_open( const TH_UUID *obj, int unseen, TH_UUID *proc );

/* ------------------------------------------------------------ the desktop */

int  th_msg( const char *s );		/* the message line; NULL takes it away */
/* A panel of tacl's data box asked (TACL_PN_*), its lines set: the button pushed, 0 Esc */
int  th_ask( int panel, const char *const *lines, int n );

/* ------------------------------------------------------------ jobs of worker threads (tacl_job.c) */

/*
 * What waits long -- the network, the sound and the camera, the
 * desktop's panels -- is done by a thread of its own, so that the loop
 * goes on and the run can be stopped: a job. Its end is told to the
 * run's channel (TH_K_JOB, the tag given), and th_job_take hands what it
 * gave. th_job_stop asks it to stop and forgets it: what it gives then
 * is thrown away.
 */
#define TH_J_FETCH	1
#define TH_J_PLAY	2
#define TH_J_RECORD	3
#define TH_J_SHOOT	4
#define TH_J_NEWVER	5
#define TH_J_DUP	6
#define TH_J_PRINT	7
#define TH_J_NOTIFY	8		/* a notice of the desktop's: text "title\nbody", url and head the buttons, rate 1 to stay */
#define TH_J_SPEAK	9		/* text spoken: url the language, rate the speed in per cent, channels the pitch, ms the volume */

typedef struct {
	int		kind;		/* TH_J_* */
	unsigned	tag;
	TH_UUID		obj;		/* the device, the object, the window */
	int		has_box;
	TH_UUID		box;		/* NEWVER, DUP: the object the link to the copy goes in */
	char		*text;		/* FETCH: the method; others: the script's name for the mark */
	char		*url;
	char		*head;		/* FETCH: "Name: value" lines */
	unsigned char	*data;		/* FETCH: the body; PLAY: the samples; SHCREQ: the request's data */
	long		dlen;
	int		rate, channels, ms, tmo;
	int		op;		/* SHCREQ: SHC_Q_* asked of the window obj */
	unsigned	qflags, serial, id;	/* SHCREQ: SHC_QF_*, the serial it was read at, the element */
	int		value;		/* SHCREQ: SHC_Q_SELECT's way, SHC_Q_INSERT's place (SHC_END_AT at the end) */
} TH_JOBREQ;

/*
 * The addresses a fetch may reach, as the run's script declares
 * (tessronos.tacl.needs): network, any host of the Internet;
 * network:<host>, that host only; network:local, an address of this
 * machine, of a private network, a link-local, shared or multicast one.
 * The address is the one the name resolved to, looked at as the
 * connection is made, so that a name made to resolve to one of them
 * later is still kept out. th_net_leave gives for a host of a URL its
 * TH_NET_* bits, 0 when it may not be reached at all.
 */
#define TH_NET_LOCAL	0x01
#define TH_NET_PUBLIC	0x02
int  th_net_leave( const char *host );

/*
 * A change asked of a window's content as the program showing it makes
 * one of its own, so that 〈取消〉 undoes it (lib/libshc, ts/shc.h
 * shc_req_do): done by a job's thread, which waits for the answer. Its
 * json is the answer's (the element made, the serial after), num the
 * answer's code.
 */
#define TH_J_SHCREQ	16

/* What a job of TH_J_FETCH does (tacl_net.c), in its thread: until *stop is set */
int  tn_fetch( const TH_JOBREQ *q, volatile int *stop, int *status, char **head, unsigned char **body, long *blen );

/* The job started: its number (> 0), or an error. The strings and bytes of q are copied */
int  th_job_start( const TH_JOBREQ *q );
/*
 * What an ended job gave: its error (< 0) or 0, *num (FETCH: the status;
 * SHOOT: width << 16 | height; RECORD: the rate), *json (FETCH: the
 * header lines; SHOOT: the format's name; NEWVER, DUP: the copy's UUID),
 * *bytes (the body, the samples, the picture). Taken, it is forgotten.
 */
int  th_job_take( int id, int *num, char **json, unsigned char **bytes, long *len );
void th_job_stop( int id );
void th_job_stop_all( void );
/* The run's channel told that job id of tag ended (from its thread) */
void th_job_told( unsigned tag );
/* The script's name, for the mark the camera and the microphone put up while they are used */
void th_job_name( const char *name );
/*
 * The mark of a camera or a microphone in use (TH_MARK_*): a notice of the
 * desktop's (DT_RQ_NOTIFY, DT_F_NOTE_STAY) up from the first begin to the
 * last end, put up again when the person closes it meanwhile, and taken
 * back (DT_F_NOTE_CLOSE) when nothing uses them any more or the process ends
 */
#define TH_MARK_CAMERA	0
#define TH_MARK_MIC	1
void th_mark_begin( int what );
void th_mark_end( int what );
/* What th_rec_read and th_dev_open read: TH_MARK_* for a camera or a microphone, else -1 */
int  th_mark_kind( const TH_UUID *dev );

/* ------------------------------------------------------------ devices of a kind (tacl_job.c) */

/* Every device of the subtype ("gpio", "sound", "camera", "power", "usb", ...): how many */
int  th_devs( const char *kind, TH_UUID **list );
/* The volume of tacl's programs in the mixer of the sound device: 0..100, or an error */
int  th_sound_volume( const TH_UUID *dev );
int  th_sound_set_volume( const TH_UUID *dev, int vol );

/*
 * A script named at the console: of the stored objects of that name,
 * the one whose applist has tacl, else the first (tacl_job.c)
 */
int  th_find_script( const char *name, TH_UUID *u );

/* ------------------------------------------------------------ the content of a window (tacl_job.c) */

/* The window's shared content: a handle (> 0), or an error */
int  th_shc_open( const TH_UUID *win );
void th_shc_close( int h );
/* The latest operation read: the header as JSON {"serial":..,"kind":..,"selfrom":..,..} */
char *th_shc_head( int h );
/* The elements found: mode SHC_A_* of ts/shc.h, the key's four numbers (a point: x, y) */
int  th_shc_find( int h, unsigned mode, const int *key, unsigned **ids );
char *th_shc_elem( int h, unsigned id );		/* JSON of the element, NULL none */
int  th_shc_text( int h, unsigned id, char **s, long *len );	/* its xmlTAD */
int  th_shc_changed( int h, unsigned since, unsigned **ids );
/* Its header's changes told to the run's channel as an object watched (TH_K_OBJ, tag) */
int  th_shc_watch( int h, unsigned tag );
int  th_shc_watch_key( int key, unsigned tag );		/* tacl_host.c: the key's OB_E_CHANGE of record 0 */

/* ------------------------------------------------------------ text (tacl_text.c) */

/* The encodings of TextDecoder and btron:text */
#define TH_ENC_UTF8	1
#define TH_ENC_SJIS	2
#define TH_ENC_EUCJP	3
#define TH_ENC_TRON	4		/* TRON code, 16 bits a character, little endian */
#define TH_ENC_TRON_BE	5
/*
 * Bytes read as text of enc, as the WHATWG Encoding Standard decodes:
 * an error U+FFFD, or E_PAR with fatal. With stream an incomplete
 * sequence at the end is left (*used short of n); *state carries what
 * a stream needs between calls (0 at its start). The text in *out (UTF-8,
 * free it), *olen bytes.
 */
int  th_text_decode( int enc, const unsigned char *b, long n, int fatal, int stream, int *state, char **out, long *olen,
		     long *used );
/* UTF-8 written in enc: a character with no place there 〓, or E_PAR with fatal; *out freed by free */
int  th_text_encode( int enc, const char *s, long n, int fatal, unsigned char **out, long *olen );

/* ------------------------------------------------------------ the people and the files (tacl_job.c) */

/* The names of the people of the system, a line each, the run's person first (DT_RQ_USERS): free it; NULL none */
char *th_users( void );
/* The same as the desktop answers it, "UUID<tab>name" a line, for the program's own windows (お回し) */
char *th_user_list( void );
/*
 * A file-form object made (ts/xf.h): its name, the bytes of its data,
 * and a link to it put in box (NULL: where the system puts what a
 * program makes). *out the object.
 */
int  th_file_create( const char *name, const TH_UUID *box, const void *data, long len, TH_UUID *out );
/*
 * The person's own box: the first window, their cabinet (USRES_K_CABINET
 * of their own object in USRES), else the machine's (SYSDEF_CABINET)
 */
int  th_user_box( TH_UUID *out );

/* ------------------------------------------------------------ programs started (tacl_job.c) */

/*
 * A program of bin, found by the name of its link there, started on a
 * pseudo terminal of its own with argv[0..argc-1] (argv[0] its name),
 * the environment of a shell of コード編集's terminal (HOME, PATH with
 * HOME's .local/bin, LANG) and TERM=dumb, in HOME. What it writes is
 * cut into lines, the terminal's escapes left out, a line written over
 * by a carriage return kept as it was last. The script may start the
 * programs its main script declares (spawn:<name>, tacl_v8.cc checks
 * it); the child is restricted as the run's process is (ts/sbx.h). One
 * runs at a time: E_BUSY while one runs. th_spawn_start: its number
 * (> 0), or an error (E_NOEXS no program of the name in bin).
 *
 * A job of TH_J_SPAWN (obj unused, ms the number) waits for lines or the
 * end: its json is {"lines":[...],"code":null} while it runs, with the
 * code it ended with ("code": n) at the end, and num 1 then. th_spawn_stop
 * hangs up its terminal and ends it when it still runs, and forgets it.
 */
#define TH_J_SPAWN	17
int  th_spawn_start( const char *name, char *const *argv, int argc );
void th_spawn_stop( int id );

/* ------------------------------------------------------------ links put (tacl_job.c) */

/* A link to obj put at the end of box's record 0, as a route puts one */
int  th_place( const TH_UUID *box, const TH_UUID *obj );
/*
 * The links to obj taken out of box's record 0: through the window that
 * shows box, as an operation of its program (〈取消〉 puts them back),
 * else in the record. How many were taken (0: none was there)
 */
int  th_unplace( const TH_UUID *box, const TH_UUID *obj );

/* ------------------------------------------------------------ the run's panel (tacl_job.c) */

/*
 * The panel of a run once (TACL_PN_STOP): the script's name and
 * 〈中止〉, up while the script runs. Pushed (or the panel closed), the
 * run is to stop: th_panel_look answers 1, and is asked by the watching
 * thread.
 */
void th_panel_open( const char *name );
int  th_panel_look( void );
void th_panel_close( void );
/*
 * A run once of a script that declares "stay": no panel, but a notice
 * that says it stays, with 〈止める〉, put up again whenever it goes;
 * th_panel_look answers 1 for 〈止める〉 and th_panel_close takes it back
 */
void th_stay_open( const char *name );

/* ------------------------------------------------------------ the leave and its seal */

/*
 * The leave a TACL 付箋 keeps for its script (11-desktop.md 11.35.3,
 * tacl_seal.h). th_seal_origin says, before the run, where the 付箋 it
 * was started from is: the applist of an object (TH_SEAL_OBJ, holder the
 * object), the applist of a link (TH_SEAL_LINK, holder the object whose
 * record holds it and its vobjid), or none (TH_SEAL_NONE: at the console,
 * by its UUID); data its 固有データ (NULL none). th_seal_check is called
 * as the run starts: E_OK when the seal fits, the script is as it was
 * sealed and the leave covers what it declares (tessronos.tacl.needs), or
 * when the person, asked in a panel, allows it -- then the 付箋 is sealed
 * anew (th_seal_record) -- and E_OACV when the person refuses: the run
 * ends with DeniedError. th_seal_device asks for a device written to
 * (or a camera, a microphone read) that the leave does not name yet.
 */
#define TH_SEAL_NONE	0
#define TH_SEAL_OBJ	1
#define TH_SEAL_LINK	2
void th_seal_origin( int where, const TH_UUID *holder, const TH_UUID *vobjid, const char *data );
/* The 固有データ of the tacl entry of a link's own applist, read from its record: in memory of its own, NULL none */
char *th_link_data( const TH_UUID *parent, const TH_UUID *vobjid );
/* The 固有データ of the tacl entry of an object's own applist: in memory of its own, NULL none */
char *th_obj_data( const TH_UUID *u );
int  th_seal_check( const TH_RUN *r, const char *needs );
int  th_seal_record( const TH_RUN *r, const char *needs );
int  th_seal_device( const TH_UUID *dev );

/*
 * What the seal covers is the script with the modules it imports
 * (tsl_digest), their record 0 read once for it and kept: th_src_take
 * gives a copy of one as it was hashed (E_NOEXS one not read so).
 * th_seal_extra is asked for a module that was not, before it is read:
 * E_OK when the person allows it for this run (then kept), E_OACV when
 * they refuse, and always in a step of a route, whose scripts run only
 * as they were pinned. th_seal_halt: why a step's script is not as its
 * route was pinned, NULL when it is (route.h, route_pin_check).
 */
int  th_src_take( const TH_UUID *u, unsigned char **buf, long *len );
int  th_seal_extra( const TH_UUID *mod );
const char *th_seal_halt( void );

/*
 * The run's process restricted (include/ts/sbx.h, 05-process.md 5.9) as
 * its script declares, before the script is read: shut out of the GPU,
 * the system's own always, of the other processes unless it declares a
 * program to start (spawn:<name>; the children start restricted as it
 * is), of the network unless it declares network, of the devices
 * unless it declares device.
 * The calls shut out are refused (TS_SBX_REFUSE). The objects and the
 * window layer stay open: the run's own calls need them whatever the
 * script declares (11-desktop.md 11.35.3). E_OK, or why not.
 */
int  th_sandbox( int network, int device, int spawn );

/* ------------------------------------------------------------ the route (route.h) */

int  th_route_save( const TH_RUN *r, const char *json );

/* ------------------------------------------------------------ the log of runs (tacl_log.c) */

/*
 * Every run kept in the person's 「TACLの実行記録」 (11-desktop.md
 * 11.35.7), written by the C side alone. th_log_via says, before the
 * run, how it was started ("stick", "tag", "open", "console", "func",
 * "step") and from where; th_log_begin finds the log (made when there
 * is none; none for the system's runs) before the process is
 * restricted; th_log_leave writes the starting line once the leave is
 * known; th_log_op counts an object the script changed (op the kind of
 * change); th_log_end writes the run's end (rc as tj_run answers it).
 * th_log_guard answers E_OACV for the log and the person's own object
 * that links to it, th_log_guard_win for a window that shows them or
 * is one: the script's calls are refused on them. th_log_set: the
 * person's limits (bytes of the lines kept, days kept, 0 none).
 */
void th_log_via( const char *via, const char *from );
void th_log_begin( const TH_RUN *r );
void th_log_leave( const char *hash, const char *needs, const char *how );
void th_log_op( const char *op, const TH_UUID *u );
void th_log_end( int rc, const char *result, const char *error );
int  th_log_write( void );
int  th_log_guard( const TH_UUID *u );
int  th_log_guard_win( const TH_UUID *win );
int  th_log_object( TH_UUID *u );
int  th_log_show( void );			/* the log opened for the person to read (TACL_PB_LOG) */
int  th_log_set( long max, long days );
/*
 * A program the script started (th_spawn_start) kept in the run's line:
 * its name, its object, its arguments joined by spaces; th_log_prog
 * gives its number among the run's. Each line it wrote, and its end.
 */
int  th_log_prog( const char *name, const TH_UUID *u, const char *args );
void th_log_prog_line( int n, const char *line );
void th_log_prog_end( int n, int code );

#ifdef __cplusplus
}
#endif
#endif /* __TACL_HOST_H__ */
