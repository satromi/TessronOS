/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_job.c
 *	TACL: what the V8 side is given beside the calls of tacl_host.c
 *	(docs/design/11-desktop.md 11.35.2)
 *
 *	- Jobs. What waits long is done by a thread of its own: a request
 *	  of the network (tacl_net.c), sound played, the microphone
 *	  recorded, a picture of the camera, 新版作成 and 実身複製 of
 *	  lib/libtv (whose panels wait for the person). Its end is told to
 *	  the run's channel, so that the loop of the run goes on meanwhile
 *	  and a run stopped stops its jobs.
 *	- The mark the camera and the microphone put up: while they are
 *	  used, a notice of the desktop's says which script uses which,
 *	  and stays; done with, it is taken back.
 *	- Devices of a subtype, and the volume of tacl's programs.
 *	- The shared content of a window (lib/libshc), read.
 *	- A link put in another object's record 0.
 *	- The panel of a run once: the script's name and 〈中止〉.
 *	- A notice of the script's, and text spoken with the system's speech
 *	  synthesis.
 *	- The people of the system by their names, and objects of the file's
 *	  form made; the person's own box.
 *	- A program of bin the script declares started on a pseudo terminal,
 *	  what it writes handed to the script line by line (spawn:<name>).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <tk/syscall.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/snd.h>
#include <ts/cam.h>
#include <ts/shc.h>
#include <ts/wm.h>
#include <ts/ui.h>
#include <ts/tvvop.h>
#include <ts/tacl.h>
#include <ts/sysdef.h>
#include <ts/proc.h>
#include "../dtask.h"
#include "../lterm/lterm.h"
#include "../lterm/lt_width.c"		/* lt_cp_width: tacl does not link the screen (lt_vt.c) */
#include "route_int.h"
#include "tacl_ids.h"
#include "tacl_host.h"

#define MARK_LOOK_MS	1000		/* how often the desktop's answers to the mark are looked at */
#define MARK_NOTE	1		/* the mark's number among the notices of its channel */
#define FRAME_TMO	5000		/* ms a picture is waited for */
#define PCM_CHUNK	16384
#define PCM_BUFSZ	65536

/* What tacl_net.c does for a job of TH_J_FETCH */
IMPORT int tn_fetch( const TH_JOBREQ *q, volatile int *stop, int *status, char **head, unsigned char **body, long *blen );

typedef struct job {
	struct job	*next;
	int		id;
	TH_JOBREQ	q;
	volatile int	stop;
	int		orphan;		/* stopped and forgotten: its thread lets it go */
	int		done;
	int		er, num;
	char		*json;
	unsigned char	*bytes;
	long		len;
} JOB;

static pthread_mutex_t	g_lock = PTHREAD_MUTEX_INITIALIZER;
static JOB		*g_jobs;
static int		g_next;
static char		g_name[128] = "TACL";

static void ms_sleep( int ms )
{
	(void)tk_dly_tsk((TMO)ms);
}

void th_job_name( const char *name )
{
	snprintf(g_name, sizeof(g_name), "%s", ( name != NULL && name[0] != 0 ) ? name : "TACL");
}

/* ---------------------------------------------------------------- the mark */

/*
 * While the camera or the microphone is used, a notice of the desktop's
 * (DT_RQ_NOTIFY, 11.28) says which script uses which. It is asked to stay
 * (DT_F_NOTE_STAY), so that it does not go by itself after DT_NOTE_MS,
 * and the desktop answers it at a channel of the mark's own: closed by
 * the person (or pressed) while the device is still used, it is put up
 * again within MARK_LOOK_MS, as the person is to see that it is used as
 * long as it is. A second device taken while it is up shows it anew with
 * both. When the last use ends it is taken back (DT_F_NOTE_CLOSE), and
 * so it is when the process ends (atexit); one whose process ended
 * without taking it back the desktop takes back itself (dtnotify.c).
 */
static pthread_mutex_t	g_mlock = PTHREAD_MUTEX_INITIALIZER;
static int		g_musers[2];		/* uses of the camera, of the microphone now (TH_MARK_*) */
static int		g_mthread;
static int		g_mshown;		/* the notice is up */
static UINT		g_mseq;			/* the seq of the notice put last */
static TS_UUID		g_mch;			/* where the desktop answers it */
static ID		g_mkey;

/* The notice put up, put up anew with what is used now, or taken back (close); under g_mlock */
static void mark_send( int close )
{
	static const char	*what[] = { "カメラ", "マイク", "カメラとマイク" };
	const char		*w = what[( g_musers[0] > 0 && g_musers[1] > 0 ) ? 2 : ( g_musers[0] > 0 ) ? 0 : 1];
	DTASK			q;
	T_DTREQ			rq;
	TS_UUID			d;
	char			t[400];
	UB			*msg;
	SZ			msz, asz = 0;
	ID			k;

	if ( g_mkey <= 0 ) return;
	dq_init(&q);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_NOTIFY;
	rq.seq = ++g_mseq;
	rq.reply = g_mch;
	rq.recno = MARK_NOTE;
	rq.flags = close ? DT_F_NOTE_CLOSE : DT_F_NOTE_STAY;
	if ( !close ) {
		snprintf(t, sizeof(t), "%sを使っています\n台本「%s」が%sを使っています", w, g_name, w);
		(void)dq_part(&q, DT_TAIL_TEXT, (CONST UB *)t, -1);
		(void)dq_part(&q, DT_TAIL_NAME, (CONST UB *)"TACL", -1);
	}
	if ( close ) g_mshown = 0;
	if ( q.er >= E_OK && ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d) >= E_OK ) {
		rq.tailsz = q.tailsz;
		msz = (SZ)sizeof(rq) + (SZ)q.tailsz;
		msg = (UB *)malloc((size_t)msz);
		if ( msg != NULL ) {
			memcpy(msg, &rq, sizeof(rq));
			if ( q.tailsz > 0 ) memcpy(msg + sizeof(rq), q.tail, q.tailsz);
			k = ob_opn_obj(&d, OB_OP_WRITE);
			if ( k > 0 ) {
				if ( ob_wri_rec(k, 0, 0, msg, msz, &asz) >= E_OK && !close ) g_mshown = 1;
				ob_cls_obj(k);
			}
			free(msg);
		}
	}
	dq_free(&q);
}

static int mark_used( void )
{
	return g_musers[0] > 0 || g_musers[1] > 0;
}

/* The desktop's answers looked at while something is used: the notice put up again when it went */
static void *mark_main( void *arg )
{
	UB	*buf = NULL;
	SZ	cap = 0;
	T_DTANS	an;

	(void)arg;
	for ( ;; ) {
		ms_sleep(MARK_LOOK_MS);
		pthread_mutex_lock(&g_mlock);
		while ( dq_read(g_mkey, &buf, &cap, TMO_POL) >= (SZ)sizeof(T_DTANS) ) {
			memcpy(&an, buf, sizeof(an));
			if ( an.seq == g_mseq && an.how != DT_HOW_NOTE_SHOWN ) g_mshown = 0;
		}
		if ( !mark_used() ) {
			g_mthread = 0;
			pthread_mutex_unlock(&g_mlock);
			break;
		}
		if ( !g_mshown ) mark_send(0);
		pthread_mutex_unlock(&g_mlock);
	}
	free(buf);
	return NULL;
}

/* The process ending: the notice taken back and its channel let go */
static void mark_quit( void )
{
	pthread_mutex_lock(&g_mlock);
	if ( g_mshown ) mark_send(1);
	if ( g_mkey > 0 ) {
		ob_cls_obj(g_mkey);
		(void)ob_del_obj(&g_mch);
		g_mkey = 0;
	}
	pthread_mutex_unlock(&g_mlock);
}

void th_mark_begin( int what )
{
	pthread_t	t;

	if ( what != TH_MARK_CAMERA && what != TH_MARK_MIC ) return;
	pthread_mutex_lock(&g_mlock);
	if ( g_mkey <= 0 ) {
		T_OBCRE	c;
		ID	k = 0;

		memset(&c, 0, sizeof(c));
		c.type = OB_T_CHANNEL;
		c.sub = OB_S_QUEUE;
		if ( ob_cre_key(&c, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT, &k, &g_mch) >= E_OK && k > 0 ) {
			g_mkey = k;
			atexit(mark_quit);
		}
	}
	/* the first use of this one: up, or up anew naming both */
	if ( ++g_musers[what] == 1 || !g_mshown ) mark_send(0);
	if ( !g_mthread && pthread_create(&t, NULL, mark_main, NULL) == 0 ) {
		pthread_detach(t);
		g_mthread = 1;
	}
	pthread_mutex_unlock(&g_mlock);
}

void th_mark_end( int what )
{
	if ( what != TH_MARK_CAMERA && what != TH_MARK_MIC ) return;
	pthread_mutex_lock(&g_mlock);
	if ( g_musers[what] > 0 && --g_musers[what] == 0 ) {
		/* nothing used: taken back; the other still used: up anew naming it alone */
		if ( !mark_used() ) {
			if ( g_mshown ) mark_send(1);
		} else {
			mark_send(0);
		}
	}
	pthread_mutex_unlock(&g_mlock);
}

int th_mark_kind( const TH_UUID *dev )
{
	T_OBREF	r;

	if ( ob_ref_obj((CONST TS_UUID *)dev, &r) < E_OK || r.type != OB_T_DEVICE ) return -1;
	return ( r.sub == OB_S_CAMERA ) ? TH_MARK_CAMERA : ( r.sub == OB_S_SOUND ) ? TH_MARK_MIC : -1;
}

/* ---------------------------------------------------------------- the sound device */

static ER word_w( ID key, INT rec, W v )
{
	SZ	a = 0;

	return ob_wri_rec(key, rec, 0, &v, sizeof(v), &a);
}

static W word_r( ID key, INT rec )
{
	W	v = 0;
	SZ	a = 0;

	if ( ob_rea_rec(key, rec, 0, &v, sizeof(v), &a) < E_OK ) return -1;
	return v;
}

static UW sampling( int rate )
{
	switch ( rate ) {
	case 8000:	return PCMST8K;
	case 11025:	return PCMST11K;
	case 16000:	return PCMST16K;
	case 22050:	return PCMST22K;
	case 44100:	return PCMST44K;
	default:	return PCMST48K;
	}
}

static int rate_of( int rate )
{
	static const int	all[] = { 8000, 11025, 16000, 22050, 44100, 48000 };

	return all[sampling(rate)];
}

/* The device's mode: 16 bit, rate and channels as asked */
static ER sound_mode( ID key, int rate, int channels )
{
	SDPcmMode	m;
	SZ		a = 0;

	(void)word_w(key, OB_SND_CTL, PCM_STOP);
	memset(&m, 0, sizeof(m));
	m.sampling = sampling(rate);
	m.datafmt = PCMFmt16;
	m.stereo = ( channels >= 2 ) ? 1 : 0;
	return ob_wri_rec(key, OB_SND_MODE, 0, &m, sizeof(m), &a);
}

/* The samples played out; the bytes the device took in *num */
static int do_play( JOB *j )
{
	ID		key = ob_opn_obj((CONST TS_UUID *)&j->q.obj, OB_OP_R | OB_OP_WRITE);
	long		at = 0, total = j->q.dlen;
	int		playing = 0;
	long long	until;
	ER		er;

	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	er = sound_mode(key, j->q.rate, j->q.channels);
	if ( er >= E_OK ) er = word_w(key, OB_SND_BUFSZ, PCM_BUFSZ);
	if ( er >= E_OK ) er = word_w(key, OB_SND_ENDCNT, (W)total);
	while ( er >= E_OK && at < total && !j->stop ) {
		SZ	a = 0;
		long	n = total - at;

		if ( n > PCM_CHUNK ) n = PCM_CHUNK;
		er = ob_wri_rec(key, OB_SND_PCM, 0, j->q.data + at, (SZ)n, &a);
		if ( er < E_OK ) break;
		at += a;
		if ( !playing && ( at >= PCM_BUFSZ / 2 || at >= total ) ) {
			er = word_w(key, OB_SND_CTL, PCM_PLAY);
			playing = 1;
		}
		if ( a == 0 ) ms_sleep(20);
	}
	/* until the device has played what it was given */
	until = th_now_ms() + 3000 + ( total * 1000 ) / ( (long)rate_of(j->q.rate) * 2 * ( j->q.channels >= 2 ? 2 : 1 ) );
	while ( er >= E_OK && !j->stop && th_now_ms() < until ) {
		W	c = word_r(key, OB_SND_CNT);

		if ( c >= (W)total || word_r(key, OB_SND_CTL) == PCM_STOP ) break;
		ms_sleep(20);
	}
	j->num = (int)word_r(key, OB_SND_CNT);
	(void)word_w(key, OB_SND_CTL, PCM_STOP);
	ob_cls_obj(key);
	if ( er >= E_OK && j->stop ) er = E_ABORT;
	return er;
}

/* ms of the microphone recorded: 16 bit samples, the rate in *num */
static int do_record( JOB *j )
{
	int		ch = ( j->q.channels >= 2 ) ? 2 : 1, rate = rate_of(j->q.rate);
	long		want = (long)rate * ch * 2 * ( j->q.ms > 0 ? j->q.ms : 1000 ) / 1000, got = 0;
	long long	until = th_now_ms() + ( j->q.ms > 0 ? j->q.ms : 1000 ) + 5000;
	ID		key;
	ER		er;

	want &= ~(long)( ch * 2 - 1 );
	j->bytes = (unsigned char *)malloc((size_t)want + 1);
	if ( j->bytes == NULL ) return E_NOMEM;
	key = ob_opn_obj((CONST TS_UUID *)&j->q.obj, OB_OP_R | OB_OP_WRITE);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	th_mark_begin(TH_MARK_MIC);
	er = sound_mode(key, rate, ch);
	if ( er >= E_OK ) er = word_w(key, OB_SND_BUFSZ, PCM_BUFSZ);
	if ( er >= E_OK ) er = word_w(key, OB_SND_ENDCNT, (W)want);
	if ( er >= E_OK ) er = word_w(key, OB_SND_CTL, PCM_REC);
	while ( er >= E_OK && got < want && !j->stop && th_now_ms() < until ) {
		SZ	a = 0;

		er = ob_rea_rec(key, OB_SND_PCM, 0, j->bytes + got, (SZ)( want - got ), &a);
		if ( er < E_OK ) break;
		got += a;
		if ( a == 0 ) ms_sleep(20);
	}
	(void)word_w(key, OB_SND_CTL, PCM_STOP);
	ob_cls_obj(key);
	th_mark_end(TH_MARK_MIC);
	j->len = got;
	j->num = rate;
	if ( er >= E_OK && j->stop ) er = E_ABORT;
	return er;
}

static const char *cam_format( int f )
{
	switch ( f ) {
	case CAMFMT_YUY2:	return "yuy2";
	case CAMFMT_NV12:	return "nv12";
	case CAMFMT_MJPEG:	return "mjpeg";
	case CAMFMT_UYVY:	return "uyvy";
	default:		return "none";
	}
}

/* One picture of the camera: its bytes, *num width << 16 | height, *json its format */
static int do_shoot( JOB *j )
{
	T_CAMINFO	in;
	T_CAMMODE	*modes = NULL;
	T_CAMSETMODE	sm;
	T_CAMFRAME	fh;
	SZ		a = 0;
	UB		*buf = NULL;
	long		room;
	long long	until;
	int		i, pick = 0;
	ID		key = ob_opn_obj((CONST TS_UUID *)&j->q.obj, OB_OP_R | OB_OP_WRITE);
	ER		er;

	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	memset(&in, 0, sizeof(in));
	er = ob_rea_rec(key, OB_CAM_INFO, 0, &in, sizeof(in), &a);
	if ( er >= E_OK && ( in.state == CAMST_NODEV || in.nmodes <= 0 ) ) er = E_NOEXS;
	if ( er >= E_OK ) {
		modes = (T_CAMMODE *)calloc((size_t)in.nmodes, sizeof(T_CAMMODE));
		er = ( modes == NULL ) ? E_NOMEM
		     : ob_rea_rec(key, OB_CAM_MODES, 0, modes, (SZ)sizeof(T_CAMMODE) * in.nmodes, &a);
	}
	if ( er >= E_OK ) {
		/* the mode asked by its number, else the first that is not compressed */
		pick = -1;
		if ( j->q.rate > 0 && j->q.rate <= in.nmodes ) pick = j->q.rate - 1;
		for ( i = 0; pick < 0 && i < in.nmodes; i++ ) {
			if ( modes[i].format != CAMFMT_MJPEG ) pick = i;
		}
		if ( pick < 0 ) pick = 0;
		memset(&sm, 0, sizeof(sm));
		sm.mode = pick;
		er = ob_wri_rec(key, OB_CAM_MODE, 0, &sm, sizeof(sm), &a);
	}
	if ( er >= E_OK ) {
		room = (long)sizeof(T_CAMFRAME) + ( modes[pick].maxBytes > 0 ? (long)modes[pick].maxBytes
						    : (long)modes[pick].width * modes[pick].height * 2 );
		buf = (UB *)malloc((size_t)room);
		if ( buf == NULL ) er = E_NOMEM;
	}
	if ( er >= E_OK ) {
		th_mark_begin(TH_MARK_CAMERA);
		er = word_w(key, OB_CAM_STREAM, CAM_START);
		until = th_now_ms() + ( j->q.tmo > 0 ? j->q.tmo : FRAME_TMO );
		for ( a = 0; er >= E_OK && !j->stop; ) {
			a = 0;
			er = ob_rea_rec(key, OB_CAM_FRAME, 0, buf, (SZ)room, &a);
			if ( er >= E_OK && a >= (SZ)sizeof(T_CAMFRAME) ) break;
			if ( th_now_ms() >= until ) {
				er = E_TMOUT;
				break;
			}
			ms_sleep(30);
		}
		(void)word_w(key, OB_CAM_STREAM, CAM_STOP);
		th_mark_end(TH_MARK_CAMERA);
		if ( er >= E_OK && j->stop ) er = E_ABORT;
		if ( er >= E_OK ) {
			memcpy(&fh, buf, sizeof(fh));
			j->len = (long)a - (long)sizeof(fh);
			j->bytes = (unsigned char *)malloc((size_t)j->len + 1);
			if ( j->bytes == NULL ) {
				er = E_NOMEM;
			} else {
				memcpy(j->bytes, buf + sizeof(fh), (size_t)j->len);
				j->num = ( (int)fh.width << 16 ) | fh.height;
				j->json = strdup(cam_format(fh.format));
			}
		}
	}
	free(buf);
	free(modes);
	ob_cls_obj(key);
	return er;
}

/* ---------------------------------------------------------------- 新版作成 and 実身複製 */

typedef struct {
	TS_UUID	copy;
	int	made;
} VOPRES;

static VOPRES	*g_vop;		/* the job's, while tv_vop_command runs on its thread */

static void vop_put_copy( T_TVLINK *l, CONST TS_UUID *copy, UINT why )
{
	(void)l;
	(void)why;
	if ( g_vop != NULL ) {
		g_vop->copy = *copy;
		g_vop->made = 1;
	}
}

static BOOL vop_put( T_TVLINK *l, UINT what, CONST T_TVPUT *p )
{
	(void)l;
	(void)what;
	(void)p;
	return TRUE;
}

static void vop_note( CONST char *s )
{
	th_out(s);
}

/*
 * The item of 実身操作 done for a link to the object, as a program does
 * it for a link of its own (tv_vop_command): the desktop makes the copy
 * (新版作成 under the same name; 実身複製 under the name it asks the
 * person in its panel), and the link to the copy goes in the box asked.
 */
static int do_vop( JOB *j )
{
	static pthread_mutex_t	one = PTHREAD_MUTEX_INITIALIZER;
	T_TVVOP			h;
	T_TVLINK		l;
	DTASK			q;
	DQTV			d;
	VOPRES			res;
	char			us[40];
	int			er = E_OK;

	memset(&h, 0, sizeof(h));
	memset(&l, 0, sizeof(l));
	memset(&res, 0, sizeof(res));
	dq_init(&q);
	dq_tv_asker(&h.ask, &d, &q, NULL, NULL);
	h.note = vop_note;
	h.put = vop_put;
	h.put_copy = vop_put_copy;
	l.target = *(CONST TS_UUID *)&j->q.obj;
	l.box.right = 160;
	l.box.bottom = 20;
	l.look.chsz = 16;
	pthread_mutex_lock(&one);
	g_vop = &res;
	(void)tv_vop_command(&h, &l, j->q.kind == TH_J_NEWVER ? "real.newversion" : "real.duplicate", 0);
	g_vop = NULL;
	pthread_mutex_unlock(&one);
	dq_free(&q);
	if ( !res.made ) return ( j->q.kind == TH_J_DUP ) ? E_ABORT : E_IO;
	if ( j->q.has_box ) er = rt_doc_put((CONST TS_UUID *)&j->q.box, &res.copy);
	th_uuid_str((CONST TH_UUID *)&res.copy, us);
	j->json = strdup(us);
	return er;
}

/* ---------------------------------------------------------------- printing */

/*
 * 印刷 of a window, as the person chooses it: the item of its menu whose
 * code is "print", then 〈印刷〉 of the panel 印刷設定 of 基本印刷 --
 * found by the definitions they come from (docs/design/10-display.md
 * 10.11.5), not by their words or titles. Done by the parts' layer
 * (tl_menu_choose_code and the panel's push button).
 */
#define PRINT_TMO	30000		/* ms the panel of 基本印刷 is waited for, and its end */
#define BP_PANEL	1		/* 印刷設定 in 基本印刷's data box (SYSDEF_BOX_BPRINT) */
#define BP_PRINT	13		/* its 〈印刷〉 */

static int print_on( TL *t, const TS_UUID *win, volatile int *stop )
{
	TS_UUID		pw, pp, pb, box;
	long long	until;
	ER		er;

	if ( ts_str_to_uuid(SYSDEF_BOX_BPRINT, &box) < E_OK ) return E_SYS;
	er = tl_menu_choose_code(t, win, NULL, (const UB *)"print", NULL, NULL);
	if ( er < E_OK ) return er;
	/* the panel 印刷設定 of 基本印刷, and its 〈印刷〉 pushed as the person pushes it */
	until = th_now_ms() + PRINT_TMO;
	for ( ;; ) {
		if ( *stop ) return E_ABORT;
		if ( tl_win_panel(t, &box, BP_PANEL, &pw) >= E_OK
		  && tl_panel_find(t, &pw, &box, BP_PANEL, &pp) >= E_OK
		  && tl_part_lookup(t, &pp, NULL, BP_PRINT, NULL, &pb) >= E_OK ) break;
		if ( th_now_ms() >= until ) return E_TMOUT;
		ms_sleep(100);
	}
	er = tl_part_push(t, &pb, 0);
	if ( er < E_OK ) return er;
	/* done when the panel has gone: the desktop has the pages written */
	while ( tl_alive(&pw) ) {
		if ( *stop ) return E_ABORT;
		if ( th_now_ms() >= until ) return E_TMOUT;
		ms_sleep(100);
	}
	return E_OK;
}

/*
 * The parts' layer on a thread of its own: a TL of its own, on a
 * channel of its own, so that the run's (tacl_host.c) is not touched
 */
int th_print_win( const TH_UUID *win, volatile int *stop )
{
	T_OBCRE	c;
	TS_UUID	ch;
	TL	*t = NULL;
	ID	port;
	ER	er;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) return E_NOMEM;
	port = ob_opn_obj(&ch, OB_OP_READ | OB_OP_WRITE | OB_O_NOWAIT);
	if ( port <= 0 ) {
		(void)ob_del_obj(&ch);
		return E_OBJ;
	}
	er = tl_open(&t, port);
	if ( er >= E_OK ) {
		er = print_on(t, (const TS_UUID *)win, stop);
		tl_close(t);
	}
	ob_cls_obj(port);
	(void)ob_del_obj(&ch);
	return er;
}

/* The leave of a device, until the seal's own is linked: nothing to say (E_NOSPT), the run goes on */
__attribute__((weak)) int th_seal_device( const TH_UUID *dev )
{
	(void)dev;
	return E_NOSPT;
}

/* ---------------------------------------------------------------- a notice of the script's */

#define NOTE_FIRST	100		/* the numbers of the script's notices, after the mark's */
#define NOTE_LOOK_MS	200		/* how often a stop is looked for while the notice waits */

static int	g_note_next = NOTE_FIRST;

/* A notice of the desktop's put up (close 0) or taken back, its answers to come at channel ch */
static ER note_send( const TS_UUID *ch, int no, unsigned flags, const JOB *j, UINT seq )
{
	DTASK	q;
	T_DTREQ	rq;
	TS_UUID	d;
	UB	*msg;
	SZ	msz, asz = 0;
	ID	k;
	ER	er;

	dq_init(&q);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_NOTIFY;
	rq.seq = seq;
	rq.reply = *ch;
	rq.recno = no;
	rq.flags = flags;
	if ( j != NULL ) {
		(void)dq_part(&q, DT_TAIL_TEXT, (CONST UB *)( j->q.text != NULL ? j->q.text : "" ), -1);
		(void)dq_part(&q, DT_TAIL_NAME, (CONST UB *)g_name, -1);
		(void)dq_part(&q, DT_TAIL_ASK1, (CONST UB *)( j->q.url != NULL ? j->q.url : "" ), -1);
		(void)dq_part(&q, DT_TAIL_ASK2, (CONST UB *)( j->q.head != NULL ? j->q.head : "" ), -1);
	}
	er = q.er;
	if ( er >= E_OK ) er = ob_fnd_nam((CONST UB *)DT_REQ_NAME, &d);
	if ( er >= E_OK ) {
		rq.tailsz = q.tailsz;
		msz = (SZ)sizeof(rq) + (SZ)q.tailsz;
		msg = (UB *)malloc((size_t)msz);
		if ( msg == NULL ) {
			er = E_NOMEM;
		} else {
			memcpy(msg, &rq, sizeof(rq));
			if ( q.tailsz > 0 ) memcpy(msg + sizeof(rq), q.tail, q.tailsz);
			k = ob_opn_obj(&d, OB_OP_WRITE);
			er = ( k > 0 ) ? ob_wri_rec(k, 0, 0, msg, msz, &asz) : (ER)k;
			if ( k > 0 ) ob_cls_obj(k);
			free(msg);
		}
	}
	dq_free(&q);
	return er;
}

/*
 * A notice shown the person in the run's session (DT_RQ_NOTIFY: the
 * desktop shows it to the session the request came from, never on
 * another's screen nor the lock screen), and what came of it waited for:
 * *num 0 〈開く〉, 1 and 2 the buttons, 8 closed, 9 gone by itself.
 * Stopped, it is taken back.
 */
static int do_notify( JOB *j )
{
	T_OBCRE		c;
	TS_UUID		ch;
	T_DTANS		an;
	UB		*buf = NULL;
	SZ		cap = 0, n;
	ID		key;
	int		no;
	UINT		seq = 1;
	ER		er;

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &ch) < E_OK ) return E_NOMEM;
	key = ob_opn_obj(&ch, OB_OP_READ | OB_O_NOWAIT);
	if ( key <= 0 ) {
		(void)ob_del_obj(&ch);
		return E_OBJ;
	}
	pthread_mutex_lock(&g_lock);
	no = g_note_next++;
	pthread_mutex_unlock(&g_lock);
	er = note_send(&ch, no, ( j->q.rate != 0 ) ? DT_F_NOTE_STAY : 0, j, seq);
	while ( er >= E_OK ) {
		if ( j->stop ) {
			(void)note_send(&ch, no, DT_F_NOTE_CLOSE, NULL, seq + 1);
			er = E_ABORT;
			break;
		}
		n = dq_read(key, &buf, &cap, NOTE_LOOK_MS);
		if ( n == E_TMOUT ) continue;
		if ( n < 0 ) {
			er = (ER)n;
			break;
		}
		if ( n < (SZ)sizeof(T_DTANS) ) continue;
		memcpy(&an, buf, sizeof(an));
		if ( an.seq != seq ) continue;
		if ( an.er < E_OK ) {
			er = an.er;
			break;
		}
		if ( an.how == DT_HOW_NOTE_CLICK ) {
			j->num = ( an.flags == 1 || an.flags == 2 ) ? (int)an.flags : 0;
			break;
		}
		if ( an.how == DT_HOW_NOTE_CLOSED || an.how == DT_HOW_NOTE_GONE ) {
			j->num = ( an.how == DT_HOW_NOTE_CLOSED ) ? 8 : 9;
			break;
		}
	}
	free(buf);
	ob_cls_obj(key);
	(void)ob_del_obj(&ch);
	return er;
}

/* ---------------------------------------------------------------- speech */

#ifdef TACL_TTS
#include <ts/tts.h>

/*
 * Text spoken on the sound device j->q.obj with the system's speech
 * synthesis (lib/libtts, the screen reader's): made into samples, then
 * played as a sound job plays them. The voice by the text, or as url
 * says ("ja", "en").
 */
static int do_speak( JOB *j )
{
	TTS_OPT	o;
	short	*pcm = NULL;
	INT	n = 0, hz = 0, lang = TTS_AUTO;
	int	er;

	if ( j->q.url != NULL && strcmp(j->q.url, "ja") == 0 ) lang = TTS_JA;
	if ( j->q.url != NULL && strcmp(j->q.url, "en") == 0 ) lang = TTS_EN;
	o.rate = ( j->q.rate > 0 ) ? j->q.rate / 100.0 : 1.0;
	o.pitch = ( j->q.channels > 0 ) ? j->q.channels / 100.0 : 1.0;
	o.volume = ( j->q.ms > 0 ) ? j->q.ms / 100.0 : 1.0;
	if ( tts_synth(j->q.text != NULL ? j->q.text : "", lang, &o, &pcm, &n, &hz) == 0 || pcm == NULL || n <= 0 ) {
		free(pcm);
		return E_NOEXS;			/* nothing to say, or the Japanese voice missing */
	}
	if ( j->stop ) {
		free(pcm);
		return E_ABORT;
	}
	free(j->q.data);
	j->q.data = (unsigned char *)pcm;
	j->q.dlen = (long)n * 2;
	j->q.rate = hz;
	j->q.channels = 1;
	er = do_play(j);
	return er;
}
#else
static int do_speak( JOB *j )
{
	(void)j;
	return E_NOSPT;				/* built without speech synthesis (TTS=1) */
}
#endif

/* ---------------------------------------------------------------- the people, and files made */

char *th_user_list( void )
{
	DTASK	q;
	T_DTREQ	rq;
	T_DTANS	an;
	char	*s = NULL;

	dq_init(&q);
	memset(&rq, 0, sizeof(rq));
	rq.req = DT_RQ_USERS;
	if ( dq_ask(&q, &rq, &an, NULL, 5000) >= E_OK ) s = dq_ans_dup(&q, DT_TAIL_TEXT);
	dq_free(&q);
	return s;
}

char *th_users( void )
{
	char	*s = th_user_list(), *o, *p, *w;

	if ( s == NULL ) return NULL;
	/* the names alone: what the rights name a person by stays with the program */
	o = w = s;
	for ( p = s; *p != 0; ) {
		char	*t = strchr(p, '\t'), *e = strchr(p, '\n');

		if ( e == NULL ) e = p + strlen(p);
		if ( t != NULL && t < e ) {
			size_t	len = (size_t)( e - ( t + 1 ) );

			memmove(w, t + 1, len);
			w += len;
			*w++ = '\n';
		}
		p = ( *e != 0 ) ? e + 1 : e;
	}
	*w = 0;
	return o;
}

int th_file_create( const char *name, const TH_UUID *box, const void *data, long len, TH_UUID *out )
{
	ID	key;
	ER	er;

	if ( box == NULL ) return E_PAR;
	er = ts_xf_create((CONST UB *)name, (CONST TS_UUID *)box, (TS_UUID *)out);
	if ( er < E_OK ) return er;
	key = ob_opn_obj((CONST TS_UUID *)out, OB_OP_R | OB_OP_WRITE);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	er = ob_rpl_rec(key, 1, data, (SZ)len);
	ob_cls_obj(key);
	if ( er >= E_OK ) er = ts_xf_refresh((CONST TS_UUID *)out);
	return er;
}

int th_user_box( TH_UUID *out )
{
	if ( ob_fnd_usr(USRES_K_CABINET, OB_USR_FIND, (TS_UUID *)out) >= E_OK ) return E_OK;
	return ui_uuid(SYSDEF_CABINET, (TS_UUID *)out);
}

/* ---------------------------------------------------------------- programs started */

#define SP_POLL_MS	50		/* how often the terminal and the program's end are looked at */
#define SP_ROWS		24
#define SP_COLS		200

/*
 * The environment: a shell of コード編集's terminal's, with TERM that asks
 * for no escapes. lt_pty_start adds HOME, the person's own object, puts
 * its .local/bin before PATH, and starts the program in HOME.
 */
static const char *const sp_env[] = {
	"PATH=/bin", "TERM=dumb", "LANG=ja_JP.UTF-8", NULL
};

/*
 * A cell of the line being written: a letter in UTF-8 with the marks
 * that go on it (n 0: a blank), and the cells it takes (w 1 or 2; 0 the
 * right half of a wide letter)
 */
typedef struct {
	UB	b[8];
	UB	n;
	UB	w;
} SPCELL;

#define SP_MAXCOL	4096		/* cells of a line kept: what is written past them is left out */
#define SP_HIST		32		/* lines written kept, for the cursor moved up onto them */
#define SP_NPAR		8		/* parameters of a CSI looked at */

/*
 * The program running: its terminal, the lines it wrote not yet taken,
 * the line being written, and how it ended. Guarded by g_lock; the
 * terminal is read by the thread of the job that waits for it alone.
 */
static struct {
	int	id;			/* 0: none */
	LTPTY	pty;
	int	log;			/* its number in the log of the run */
	RTBUF	ready;			/* whole lines not taken, as JSON strings joined by commas */
	int	nready;
	SPCELL	*cell;			/* the line being written, as the terminal shows it */
	int	ncell, capcell;
	int	col, saved;		/* the cursor's column from 0, and the one ESC 7 saved */
	char	*hist[SP_HIST];		/* the lines written, the newest first */
	int	nhist;
	int	esc;			/* SP_TEXT, or where in an escape sequence (sp_bytes) */
	int	par[SP_NPAR], npar;	/* the parameters of the CSI being read (0: not given) */
	int	priv;			/* the CSI has a private marker or an intermediate: not one looked at */
	UB	u8[4];			/* a letter of UTF-8 being read */
	int	u8n, u8need;
	int	ended, code;
} g_sp;
static int	g_sp_next;

/* Where the bytes of the terminal are: in text, or in an escape sequence */
#define SP_TEXT		0
#define SP_ESC		1		/* after ESC */
#define SP_CSI		2		/* ESC [: up to a final byte 0x40-0x7e */
#define SP_STR		3		/* ESC ] P X ^ _: up to BEL or ESC \ */
#define SP_STR_ESC	4		/* ESC in such a string */
#define SP_NF		5		/* ESC and an intermediate 0x20-0x2f: up to a final 0x30-0x7e */

/* A program linked from bin by this name */
static int bin_named( const char *name, TS_UUID *p_u )
{
	TS_UUID	bin, *ids = NULL;
	INT	n, i;
	int	hit = 0;

	if ( ui_uuid(SYSDEF_BIN, &bin) < E_OK || ( n = ui_lst_lnk(&bin, &ids) ) <= 0 ) {
		free(ids);
		return 0;
	}
	for ( i = 0; i < n && !hit; i++ ) {
		UB	*nm = ui_obj_name(&ids[i]);

		if ( nm != NULL && strcmp((char *)nm, name) == 0 ) {
			*p_u = ids[i];
			hit = 1;
		}
		free(nm);
	}
	free(ids);
	return hit;
}

/* ---------------------------------------------------------------- the line as the terminal shows it */

/* Room for n cells of the line: FALSE when there is no memory */
static int sp_room( int n )
{
	SPCELL	*c;
	int	cap;

	if ( n <= g_sp.capcell ) return 1;
	cap = ( g_sp.capcell == 0 ) ? 256 : g_sp.capcell * 2;
	while ( cap < n ) cap *= 2;
	if ( cap > SP_MAXCOL ) cap = SP_MAXCOL;
	c = (SPCELL *)realloc(g_sp.cell, sizeof(SPCELL) * (size_t)cap);
	if ( c == NULL ) return 0;
	g_sp.cell = c;
	g_sp.capcell = cap;
	return 1;
}

static void sp_blank( int i )
{
	g_sp.cell[i].n = 0;
	g_sp.cell[i].w = 1;
}

/* The line written up to cell n, blanks put where nothing was */
static int sp_upto( int n )
{
	if ( n > SP_MAXCOL || !sp_room(n) ) return 0;
	while ( g_sp.ncell < n ) sp_blank(g_sp.ncell++);
	return 1;
}

/* A wide letter that cell i is half of made blank whole, before a part of it is written over */
static void sp_unwide( int i )
{
	if ( i < 0 || i >= g_sp.ncell ) return;
	if ( g_sp.cell[i].w == 0 && i > 0 ) sp_blank(i - 1);
	if ( g_sp.cell[i].w == 2 && i + 1 < g_sp.ncell ) sp_blank(i + 1);
	sp_blank(i);
}

/* A letter of w cells (0: a mark on the letter before) written at the cursor */
static void sp_put( const UB *b, int n, int w )
{
	SPCELL	*c;
	int	at;

	if ( w == 0 ) {
		at = g_sp.col - 1;
		if ( at >= 0 && at < g_sp.ncell && g_sp.cell[at].w == 0 ) at--;
		if ( at < 0 || at >= g_sp.ncell ) return;
		c = &g_sp.cell[at];
		if ( c->n > 0 && c->n + n <= (int)sizeof(c->b) ) {
			memcpy(c->b + c->n, b, (size_t)n);
			c->n = (UB)( c->n + n );
		}
		return;
	}
	if ( !sp_upto(g_sp.col + w) ) return;
	sp_unwide(g_sp.col);
	if ( w == 2 ) sp_unwide(g_sp.col + 1);
	c = &g_sp.cell[g_sp.col];
	memcpy(c->b, b, (size_t)n);
	c->n = (UB)n;
	c->w = (UB)w;
	if ( w == 2 ) {
		g_sp.cell[g_sp.col + 1].n = 0;
		g_sp.cell[g_sp.col + 1].w = 0;
	}
	g_sp.col += w;
}

/* A code point written at the cursor */
static void sp_cp( UW cp, const UB *b, int n )
{
	sp_put(b, n, (int)lt_cp_width(cp));
}

/* Cells from..to-1 made blank; the line ends at from when to is past its end */
static void sp_erase( int from, int to )
{
	int	i;

	if ( from < 0 ) from = 0;
	if ( to >= g_sp.ncell ) {
		if ( from < g_sp.ncell ) {
			sp_unwide(from);
			g_sp.ncell = from;
		}
		return;
	}
	for ( i = from; i < to; i++ ) sp_unwide(i);
}

/* The line as text: blanks as spaces, those at its end left out */
static void sp_text( RTBUF *o )
{
	int	i, end = g_sp.ncell;

	while ( end > 0 && g_sp.cell[end - 1].w != 0 && g_sp.cell[end - 1].n == 0 ) end--;
	for ( i = 0; i < end; i++ ) {
		if ( g_sp.cell[i].w == 0 ) continue;
		if ( g_sp.cell[i].n == 0 ) rt_buf_add(o, " ", 1);
		else rt_buf_add(o, (const char *)g_sp.cell[i].b, g_sp.cell[i].n);
	}
}

/* A line of text put in the cells, the cursor where it was */
static void sp_load( const char *s )
{
	const UB	*p = (const UB *)s;
	int		col = g_sp.col;

	g_sp.ncell = 0;
	g_sp.col = 0;
	while ( *p != 0 ) {
		UW	cp = *p;
		int	n = ( cp < 0x80 ) ? 1 : ( cp < 0xe0 ) ? 2 : ( cp < 0xf0 ) ? 3 : 4, k;

		for ( k = 1; k < n && p[k] != 0; k++ ) ;
		if ( k < n ) break;
		if ( n == 2 ) cp = ( ( cp & 0x1f ) << 6 ) | ( p[1] & 0x3f );
		else if ( n == 3 ) cp = ( ( cp & 0x0f ) << 12 ) | ( ( p[1] & 0x3f ) << 6 ) | ( p[2] & 0x3f );
		else if ( n == 4 ) cp = ( ( cp & 0x07 ) << 18 ) | ( ( p[1] & 0x3f ) << 12 ) | ( ( p[2] & 0x3f ) << 6 ) | ( p[3] & 0x3f );
		sp_cp(cp, p, n);
		p += n;
	}
	g_sp.col = col;
}

/* The line written ends: kept for the script and the log, and to go back up to; the lock held */
static void sp_line_end( void )
{
	RTBUF	o;
	char	*h;

	memset(&o, 0, sizeof(o));
	sp_text(&o);
	h = strdup(( o.s != NULL ) ? o.s : "");
	if ( g_sp.nready > 0 ) rt_buf_str(&g_sp.ready, ",");
	rt_buf_json(&g_sp.ready, ( o.s != NULL ) ? o.s : "");
	g_sp.nready++;
	th_log_prog_line(g_sp.log, ( o.s != NULL ) ? o.s : "");
	rt_buf_free(&o);
	if ( h != NULL ) {
		if ( g_sp.nhist == SP_HIST ) free(g_sp.hist[--g_sp.nhist]);
		memmove(&g_sp.hist[1], &g_sp.hist[0], sizeof(g_sp.hist[0]) * (size_t)g_sp.nhist);
		g_sp.hist[0] = h;
		g_sp.nhist++;
	}
	g_sp.ncell = 0;
	g_sp.col = 0;
}

/*
 * The cursor moved up n lines (CSI A, ESC M): what is written next
 * writes over the line written there, as the terminal shows it. The
 * lines handed on are not taken back: the line written over is handed
 * on again as a line of its own when it ends. What the line being left
 * holds is handed on first.
 */
static void sp_up( int n )
{
	char	*s;

	s = strdup(( n >= 1 && n <= g_sp.nhist ) ? g_sp.hist[n - 1] : "");
	if ( g_sp.ncell > 0 ) {
		int	col = g_sp.col;

		sp_line_end();
		g_sp.col = col;
	}
	sp_load(( s != NULL ) ? s : "");
	free(s);
}

/* The parameter i of the CSI, d when it is not given or 0 */
static int sp_par( int i, int d )
{
	return ( i < SP_NPAR && g_sp.par[i] > 0 ) ? g_sp.par[i] : d;
}

static void sp_col( int col )
{
	g_sp.col = ( col < 0 ) ? 0 : ( col > SP_MAXCOL ) ? SP_MAXCOL : col;
}

/* A CSI ended by its final byte f: what it does to the line */
static void sp_csi( UB f )
{
	int	n, m, i;

	if ( g_sp.priv ) return;
	switch ( f ) {
	case 'C': case 'a':			/* to the right */
		sp_col(g_sp.col + sp_par(0, 1));
		break;
	case 'D':				/* to the left */
		sp_col(g_sp.col - sp_par(0, 1));
		break;
	case 'G': case '`':			/* to a column */
		sp_col(sp_par(0, 1) - 1);
		break;
	case 'H': case 'f':			/* to a place: its column */
		sp_col(sp_par(1, 1) - 1);
		break;
	case 'K': case 'J':			/* erased: to the end, from the start, whole */
		m = sp_par(0, 0);
		if ( m == 0 ) sp_erase(g_sp.col, SP_MAXCOL);
		else if ( m == 1 ) sp_erase(0, g_sp.col + 1);
		else sp_erase(0, SP_MAXCOL);
		break;
	case 'X':				/* n cells erased */
		sp_erase(g_sp.col, g_sp.col + sp_par(0, 1));
		break;
	case 'P':				/* n cells deleted, the rest moved left */
		n = sp_par(0, 1);
		if ( g_sp.col >= g_sp.ncell ) break;
		sp_unwide(g_sp.col);
		if ( g_sp.col + n >= g_sp.ncell ) {
			g_sp.ncell = g_sp.col;
			break;
		}
		sp_unwide(g_sp.col + n);
		memmove(&g_sp.cell[g_sp.col], &g_sp.cell[g_sp.col + n], sizeof(SPCELL) * (size_t)( g_sp.ncell - g_sp.col - n ));
		g_sp.ncell -= n;
		break;
	case '@':				/* n blanks put in, the rest moved right */
		n = sp_par(0, 1);
		if ( g_sp.col >= g_sp.ncell ) break;
		sp_unwide(g_sp.col);
		m = g_sp.ncell + n;
		if ( m > SP_MAXCOL ) m = SP_MAXCOL;
		if ( !sp_room(m) ) break;
		if ( g_sp.col + n < m ) {
			memmove(&g_sp.cell[g_sp.col + n], &g_sp.cell[g_sp.col], sizeof(SPCELL) * (size_t)( m - g_sp.col - n ));
		}
		for ( i = g_sp.col; i < g_sp.col + n && i < m; i++ ) sp_blank(i);
		g_sp.ncell = m;
		break;
	case 'A':				/* up */
		sp_up(sp_par(0, 1));
		break;
	case 'F':				/* up, to the start */
		sp_up(sp_par(0, 1));
		g_sp.col = 0;
		break;
	case 'B': case 'e':			/* down: the line ends */
		n = g_sp.col;
		sp_line_end();
		g_sp.col = n;
		break;
	case 'E':				/* down, to the start */
		sp_line_end();
		break;
	default:				/* colours, modes, the scrolling region: nothing shown */
		break;
	}
}

/* A two-byte escape sequence ESC f */
static void sp_esc2( UB f )
{
	switch ( f ) {
	case '7': g_sp.saved = g_sp.col; break;
	case '8': g_sp.col = g_sp.saved; break;
	case 'M': sp_up(1); break;
	case 'E': sp_line_end(); break;
	case 'D': { int c = g_sp.col; sp_line_end(); g_sp.col = c; } break;
	case 'c': g_sp.ncell = 0; g_sp.col = 0; break;
	default: break;
	}
}

/* A letter of UTF-8 not ended: written as U+FFFD */
static void sp_u8_cut( void )
{
	static const UB	bad[] = { 0xef, 0xbf, 0xbd };

	if ( g_sp.u8need > 0 ) sp_put(bad, 3, 1);
	g_sp.u8need = 0;
	g_sp.u8n = 0;
}

/* A byte of text: put into the letter of UTF-8 being read, which is written when it is whole */
static void sp_u8( UB c )
{
	UW	cp;

	if ( g_sp.u8need > 0 && ( c & 0xc0 ) == 0x80 ) {
		g_sp.u8[g_sp.u8n++] = c;
		if ( g_sp.u8n < g_sp.u8need ) return;
		cp = ( g_sp.u8need == 2 ) ? ( ( g_sp.u8[0] & 0x1fU ) << 6 ) | ( g_sp.u8[1] & 0x3fU )
		   : ( g_sp.u8need == 3 ) ? ( ( g_sp.u8[0] & 0x0fU ) << 12 ) | ( ( g_sp.u8[1] & 0x3fU ) << 6 ) | ( g_sp.u8[2] & 0x3fU )
		   : ( ( g_sp.u8[0] & 0x07U ) << 18 ) | ( ( g_sp.u8[1] & 0x3fU ) << 12 ) | ( ( g_sp.u8[2] & 0x3fU ) << 6 ) | ( g_sp.u8[3] & 0x3fU );
		sp_cp(cp, g_sp.u8, g_sp.u8n);
		g_sp.u8need = 0;
		g_sp.u8n = 0;
		return;
	}
	sp_u8_cut();
	if ( c < 0x80 ) {
		sp_put(&c, 1, 1);
	} else if ( c >= 0xc2 && c <= 0xf4 ) {
		g_sp.u8[0] = c;
		g_sp.u8n = 1;
		g_sp.u8need = ( c < 0xe0 ) ? 2 : ( c < 0xf0 ) ? 3 : 4;
	} else {
		g_sp.u8need = 1;	/* a byte that starts no letter */
		sp_u8_cut();
	}
}

/*
 * Bytes of the terminal cut into lines, each the text the terminal
 * shows on that line once the program has written it, so that the
 * script, the message line and the log read what the person would read
 * on the screen. The cursor is kept within the line: CR, BS, TAB and
 * the CSI that move it to the right, to the left or to a column (C, D,
 * G, `, a, H) place what comes next there, the cells skipped showing as
 * blanks; CSI K, J, X, P and @ erase, delete and put in cells. Moved up
 * (CSI A, F, ESC M), the next line writes over the line written there.
 * Left out: the strings OSC, DCS, SOS, PM and APC (ESC ] P X ^ _ ...
 * BEL or ESC \), the sequences with intermediates (ESC ( B, ESC # 8),
 * the CSI of colours and modes, the other two-byte sequences and
 * control characters. The lock held.
 */
static void sp_bytes( const UB *b, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) {
		UB	c = b[i];

		switch ( g_sp.esc ) {
		case SP_ESC:
			if ( c == '[' ) {
				g_sp.esc = SP_CSI;
				memset(g_sp.par, 0, sizeof(g_sp.par));
				g_sp.npar = 0;
				g_sp.priv = 0;
			} else if ( c == ']' || c == 'P' || c == 'X' || c == '^' || c == '_' ) {
				g_sp.esc = SP_STR;
			} else if ( c >= 0x20 && c <= 0x2f ) {
				g_sp.esc = SP_NF;
			} else if ( c != 0x1b ) {
				g_sp.esc = SP_TEXT;
				if ( c >= 0x30 && c <= 0x7e ) sp_esc2(c);
			}
			continue;
		case SP_CSI:
		case SP_NF:
			/* a new line or a cancel ends it as a terminal does */
			if ( c == '\n' || c == 0x18 || c == 0x1a ) {
				g_sp.esc = SP_TEXT;
				if ( c != '\n' ) continue;
				break;
			}
			if ( c == 0x1b ) {
				g_sp.esc = SP_ESC;
			} else if ( g_sp.esc == SP_NF ) {
				if ( c >= 0x30 && c <= 0x7e ) g_sp.esc = SP_TEXT;
			} else if ( c >= '0' && c <= '9' ) {
				if ( g_sp.npar < SP_NPAR && g_sp.par[g_sp.npar] < 100000 ) {
					g_sp.par[g_sp.npar] = g_sp.par[g_sp.npar] * 10 + ( c - '0' );
				}
			} else if ( c == ';' || c == ':' ) {
				g_sp.npar++;
			} else if ( ( c >= 0x3c && c <= 0x3f ) || ( c >= 0x20 && c <= 0x2f ) ) {
				g_sp.priv = 1;
			} else if ( c >= 0x40 && c <= 0x7e ) {
				g_sp.esc = SP_TEXT;
				sp_csi(c);
			}
			continue;
		case SP_STR:
			if ( c == 0x07 ) g_sp.esc = SP_TEXT;
			else if ( c == 0x1b ) g_sp.esc = SP_STR_ESC;
			continue;
		case SP_STR_ESC:
			g_sp.esc = ( c == '\\' ) ? SP_TEXT : ( c == 0x1b ) ? SP_STR_ESC : SP_STR;
			continue;
		default:
			break;
		}
		if ( c < 0x20 || c == 0x7f ) sp_u8_cut();
		if ( c == 0x1b ) {
			g_sp.esc = SP_ESC;
		} else if ( c == '\n' || c == 0x0b || c == 0x0c ) {
			sp_line_end();
		} else if ( c == '\r' ) {
			g_sp.col = 0;
		} else if ( c == '\b' ) {
			if ( g_sp.col > 0 ) g_sp.col--;
		} else if ( c == '\t' ) {
			sp_col(( g_sp.col / 8 + 1 ) * 8);
		} else if ( c >= 0x20 && c != 0x7f ) {
			sp_u8(c);
		}
	}
}

/* What the line model holds let go, for the next program */
static void sp_line_free( void )
{
	int	i;

	free(g_sp.cell);
	g_sp.cell = NULL;
	g_sp.ncell = g_sp.capcell = 0;
	g_sp.col = g_sp.saved = 0;
	for ( i = 0; i < g_sp.nhist; i++ ) free(g_sp.hist[i]);
	g_sp.nhist = 0;
	g_sp.esc = SP_TEXT;
	g_sp.u8n = g_sp.u8need = 0;
}

int th_spawn_start( const char *name, char *const *argv, int argc )
{
	TS_UUID	prog;
	RTBUF	args;
	int	i, id;
	ER	er;

	if ( argc < 1 ) return E_PAR;
	if ( !bin_named(name, &prog) ) return E_NOEXS;
	pthread_mutex_lock(&g_lock);
	if ( g_sp.id != 0 ) {
		pthread_mutex_unlock(&g_lock);
		return E_BUSY;
	}
	er = lt_pty_start(&g_sp.pty, 0, &prog, (CONST UB *)name, argc, (UB **)argv, sp_env, NULL,
			  SP_ROWS, SP_COLS, 0);
	if ( er < E_OK ) {
		pthread_mutex_unlock(&g_lock);
		return er;
	}
	id = ++g_sp_next;
	g_sp.id = id;
	g_sp.ended = 0;
	g_sp.code = 0;
	sp_line_free();
	g_sp.nready = 0;
	memset(&g_sp.ready, 0, sizeof(g_sp.ready));
	memset(&args, 0, sizeof(args));
	for ( i = 1; i < argc; i++ ) {
		if ( i > 1 ) rt_buf_str(&args, " ");
		rt_buf_str(&args, argv[i]);
	}
	g_sp.log = th_log_prog(name, (const TH_UUID *)&prog, ( args.s != NULL ) ? args.s : "");
	rt_buf_free(&args);
	pthread_mutex_unlock(&g_lock);
	{
		char	s[160];

		snprintf(s, sizeof(s), "spawn %d: %s started (pid %d)", id, name, (int)g_sp.pty.pid);
		th_out(s);
	}
	return id;
}

/* What it wrote read, and its end looked at; the lock held. TRUE when something is to be told */
static int sp_look( void )
{
	UB	b[1024];
	INT	n;
	T_PSTS	ps;

	while ( ( n = lt_pty_read(&g_sp.pty, b, sizeof(b)) ) > 0 ) sp_bytes(b, n);
	if ( !g_sp.ended && g_sp.pty.pid > 0 ) {
		memset(&ps, 0, sizeof(ps));
		if ( ts_wai_prc(g_sp.pty.pid, &ps, TMO_POL) != E_TMOUT ) {
			/* what it wrote last, then the line it did not end */
			while ( ( n = lt_pty_read(&g_sp.pty, b, sizeof(b)) ) > 0 ) sp_bytes(b, n);
			sp_u8_cut();
			if ( g_sp.ncell > 0 ) sp_line_end();
			lt_pty_ended(&g_sp.pty);
			lt_pty_close(&g_sp.pty);
			g_sp.ended = 1;
			g_sp.code = ps.exitcd;
			th_log_prog_end(g_sp.log, ps.exitcd);
		}
	}
	return g_sp.nready > 0 || g_sp.ended;
}

/* A job of TH_J_SPAWN: lines, or the end, waited for */
static int do_spawn( JOB *j )
{
	RTBUF	o;

	for ( ;; ) {
		pthread_mutex_lock(&g_lock);
		if ( g_sp.id != j->q.ms ) {
			pthread_mutex_unlock(&g_lock);
			return E_NOEXS;
		}
		if ( sp_look() ) break;
		pthread_mutex_unlock(&g_lock);
		if ( j->stop ) return E_ABORT;
		ms_sleep(SP_POLL_MS);
	}
	memset(&o, 0, sizeof(o));
	rt_buf_str(&o, "{\"lines\":[");
	if ( g_sp.ready.s != NULL ) rt_buf_str(&o, g_sp.ready.s);
	if ( g_sp.ended ) rt_buf_fmt(&o, "],\"code\":%d}", (int)g_sp.code);
	else rt_buf_str(&o, "],\"code\":null}");
	rt_buf_free(&g_sp.ready);
	memset(&g_sp.ready, 0, sizeof(g_sp.ready));
	g_sp.nready = 0;
	j->num = g_sp.ended;
	pthread_mutex_unlock(&g_lock);
	if ( o.bad ) {
		rt_buf_free(&o);
		return E_NOMEM;
	}
	j->json = o.s;
	return E_OK;
}

void th_spawn_stop( int id )
{
	T_PSTS	ps;
	ID	pid;
	char	s[80];

	pthread_mutex_lock(&g_lock);
	if ( g_sp.id == 0 || ( id != 0 && g_sp.id != id ) ) {
		pthread_mutex_unlock(&g_lock);
		return;
	}
	pid = g_sp.ended ? 0 : g_sp.pty.pid;
	if ( pid > 0 ) {
		/* the terminal hung up, then the program ended if that did not end it */
		lt_pty_close(&g_sp.pty);
		if ( ts_wai_prc(pid, &ps, 500) == E_TMOUT ) {
			(void)ts_ter_prc(pid, TS_ABORT_TERM);
			(void)ts_wai_prc(pid, &ps, 2000);
		}
		lt_pty_ended(&g_sp.pty);
		th_log_prog_end(g_sp.log, TS_ABORT_TERM);
		snprintf(s, sizeof(s), "spawn %d: stopped", g_sp.id);
		th_out(s);
	}
	lt_pty_close(&g_sp.pty);
	rt_buf_free(&g_sp.ready);
	sp_line_free();
	memset(&g_sp.ready, 0, sizeof(g_sp.ready));
	g_sp.id = 0;
	pthread_mutex_unlock(&g_lock);
}

/*
 * A change asked of the window's program (TH_J_SHCREQ): the content
 * opened of its own, its queue to ask, and the answer waited for. What
 * the program made and the operation that did it are the json
 */
static int do_shcreq( JOB *j )
{
	T_SHCRD		*rd = NULL;
	T_SHCRQ		*rq = NULL;
	T_SHCANS	ans;
	ER		er = shc_open((CONST TS_UUID *)&j->q.obj, &rd);

	if ( er < E_OK ) return er;
	(void)shc_snap(rd);
	er = shc_req_open(rd, &rq);
	if ( er >= E_OK ) {
		memset(&ans, 0, sizeof(ans));
		er = shc_req_do(rq, (UINT)j->q.op, (UINT)j->q.qflags, (UW)j->q.serial, (UW)j->q.id, (UW)j->q.value,
				j->q.data, (SZ)j->q.dlen, &ans, ( j->q.tmo > 0 ) ? j->q.tmo : 10000);
		shc_req_close(rq);
		if ( er >= E_OK ) {
			j->json = (char *)malloc(64);
			if ( j->json != NULL ) {
				snprintf(j->json, 64, "{\"id\":%u,\"serial\":%u}", (unsigned)ans.id, (unsigned)ans.serial);
			}
		}
	}
	shc_close(rd);
	return er;
}

/* ---------------------------------------------------------------- the jobs */

static void *job_main( void *arg )
{
	JOB	*j = (JOB *)arg;
	int	er, orphan;
	char	*head = NULL;

	switch ( j->q.kind ) {
	case TH_J_FETCH:
		er = tn_fetch(&j->q, &j->stop, &j->num, &head, &j->bytes, &j->len);
		j->json = head;
		break;
	case TH_J_PLAY:		er = do_play(j);	break;
	case TH_J_RECORD:	er = do_record(j);	break;
	case TH_J_SHOOT:	er = do_shoot(j);	break;
	case TH_J_NEWVER:
	case TH_J_DUP:		er = do_vop(j);		break;
	case TH_J_PRINT:	er = th_print_win(&j->q.obj, &j->stop);	break;
	case TH_J_NOTIFY:	er = do_notify(j);	break;
	case TH_J_SPEAK:	er = do_speak(j);	break;
	case TH_J_SHCREQ:	er = do_shcreq(j);	break;
	case TH_J_SPAWN:	er = do_spawn(j);	break;
	default:		er = E_PAR;		break;
	}
	pthread_mutex_lock(&g_lock);
	j->er = er;
	j->done = 1;
	orphan = j->orphan;
	if ( orphan ) {
		JOB	**p;

		for ( p = &g_jobs; *p != NULL; p = &(*p)->next ) {
			if ( *p == j ) {
				*p = j->next;
				break;
			}
		}
	}
	pthread_mutex_unlock(&g_lock);
	if ( orphan ) {
		free(j->q.text);
		free(j->q.url);
		free(j->q.head);
		free(j->q.data);
		free(j->json);
		free(j->bytes);
		free(j);
	} else {
		th_job_told(j->q.tag);
	}
	return NULL;
}

static char *dup_or_null( const char *s )
{
	return ( s != NULL ) ? strdup(s) : NULL;
}

int th_job_start( const TH_JOBREQ *q )
{
	JOB		*j = (JOB *)calloc(1, sizeof(JOB));
	pthread_t	t;
	pthread_attr_t	at;

	if ( j == NULL ) return E_NOMEM;
	j->q = *q;
	j->q.text = dup_or_null(q->text);
	j->q.url = dup_or_null(q->url);
	j->q.head = dup_or_null(q->head);
	j->q.data = NULL;
	if ( q->dlen > 0 ) {
		j->q.data = (unsigned char *)malloc((size_t)q->dlen);
		if ( j->q.data != NULL ) memcpy(j->q.data, q->data, (size_t)q->dlen);
	}
	if ( ( q->text != NULL && j->q.text == NULL ) || ( q->url != NULL && j->q.url == NULL )
	  || ( q->head != NULL && j->q.head == NULL ) || ( q->dlen > 0 && j->q.data == NULL ) ) {
		free(j->q.text);
		free(j->q.url);
		free(j->q.head);
		free(j->q.data);
		free(j);
		return E_NOMEM;
	}
	pthread_mutex_lock(&g_lock);
	j->id = ++g_next;
	j->next = g_jobs;
	g_jobs = j;
	pthread_mutex_unlock(&g_lock);
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&at, 256 * 1024);
	if ( pthread_create(&t, &at, job_main, j) != 0 ) {
		pthread_attr_destroy(&at);
		pthread_mutex_lock(&g_lock);
		g_jobs = j->next;
		pthread_mutex_unlock(&g_lock);
		free(j->q.text);
		free(j->q.url);
		free(j->q.head);
		free(j->q.data);
		free(j);
		return E_LIMIT;
	}
	pthread_attr_destroy(&at);
	return j->id;
}

/* The job of the number, taken out of the list when take; the lock held */
static JOB *job_of( int id, int take )
{
	JOB	**p;

	for ( p = &g_jobs; *p != NULL; p = &(*p)->next ) {
		if ( (*p)->id == id ) {
			JOB	*j = *p;

			if ( take ) *p = j->next;
			return j;
		}
	}
	return NULL;
}

int th_job_take( int id, int *num, char **json, unsigned char **bytes, long *len )
{
	JOB	*j;
	int	er;

	*num = 0;
	*json = NULL;
	*bytes = NULL;
	*len = 0;
	pthread_mutex_lock(&g_lock);
	j = job_of(id, 0);
	if ( j == NULL || !j->done ) {
		pthread_mutex_unlock(&g_lock);
		return ( j == NULL ) ? E_NOEXS : E_BUSY;
	}
	(void)job_of(id, 1);
	pthread_mutex_unlock(&g_lock);
	er = j->er;
	*num = j->num;
	*json = j->json;
	*bytes = j->bytes;
	*len = j->len;
	free(j->q.text);
	free(j->q.url);
	free(j->q.head);
	free(j->q.data);
	free(j);
	return er;
}

void th_job_stop( int id )
{
	JOB	*j;
	int	done = 0;

	pthread_mutex_lock(&g_lock);
	j = job_of(id, 0);
	if ( j != NULL ) {
		j->stop = 1;
		j->orphan = 1;
		done = j->done;
		if ( done ) (void)job_of(id, 1);
	}
	pthread_mutex_unlock(&g_lock);
	if ( j != NULL && done ) {
		free(j->q.text);
		free(j->q.url);
		free(j->q.head);
		free(j->q.data);
		free(j->json);
		free(j->bytes);
		free(j);
	}
}

void th_job_stop_all( void )
{
	long long	until = th_now_ms() + 3000;

	for ( ;; ) {
		int	id = 0, busy = 0;
		JOB	*j;

		pthread_mutex_lock(&g_lock);
		for ( j = g_jobs; j != NULL; j = j->next ) {
			if ( !j->orphan ) id = j->id;
			if ( !j->done ) busy = 1;
		}
		pthread_mutex_unlock(&g_lock);
		if ( id != 0 ) {
			th_job_stop(id);
			continue;
		}
		/* the threads given a moment to let the devices go */
		if ( !busy || th_now_ms() >= until ) break;
		ms_sleep(20);
	}
	/* a program the script started does not outlive the run */
	th_spawn_stop(0);
}

/* ---------------------------------------------------------------- devices of a kind */

static const struct {
	const char	*name;
	UINT		sub;
} kinds[] = {
	{ "disk", OB_S_DISK }, { "char", OB_S_CHAR }, { "clock", OB_S_CLOCK }, { "sound", OB_S_SOUND },
	{ "devlist", OB_S_DEVLIST }, { "system", OB_S_SYSTEM }, { "input", OB_S_INPUT },
	{ "display", OB_S_DISPLAY }, { "gpio", OB_S_GPIO }, { "usb", OB_S_USB }, { "camera", OB_S_CAMERA },
	{ "power", OB_S_POWER }, { "gpu", OB_S_GPU }, { "net", OB_S_NET },
};

int th_devs( const char *kind, TH_UUID **list )
{
	TS_UUID	*ids = NULL;
	size_t	i;
	INT	n;

	*list = NULL;
	for ( i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++ ) {
		if ( strcmp(kinds[i].name, kind) == 0 ) break;
	}
	if ( i == sizeof(kinds) / sizeof(kinds[0]) ) return E_PAR;
	n = ui_lst_obj(OB_T_DEVICE, kinds[i].sub, &ids);
	if ( n < 0 ) return n;
	*list = (TH_UUID *)ids;
	return n;
}

int th_sound_volume( const TH_UUID *dev )
{
	TS_UUID	prog;
	UB	*b = NULL;
	INT	n = ui_rec_all((CONST TS_UUID *)dev, OB_SND_MIX, 0, &b), vol = E_NOEXS;
	UINT	i;

	if ( n < 0 ) return n;
	if ( ui_uuid(TACL_PROG_UUID, &prog) >= E_OK && n >= (INT)sizeof(SDMix) ) {
		SDMix	*m = (SDMix *)b;

		for ( i = 0; i < m->napp && SND_MIX_SIZE(i + 1) <= (SZ)n; i++ ) {
			if ( memcmp(m->app[i].prog, &prog, sizeof(prog)) == 0 ) {
				vol = (INT)m->app[i].vol;
				break;
			}
		}
	}
	free(b);
	return vol;
}

int th_sound_set_volume( const TH_UUID *dev, int vol )
{
	SDMixSet	s;
	TS_UUID		prog;
	SZ		a = 0;
	ID		key;
	ER		er;

	if ( vol < 0 || vol > SND_VOL_MAX ) return E_PAR;
	if ( ui_uuid(TACL_PROG_UUID, &prog) < E_OK ) return E_SYS;
	memset(&s, 0, sizeof(s));
	s.what = SND_MIX_APP;
	memcpy(s.prog, &prog, sizeof(prog));
	s.lv = s.rv = (UINT)vol;
	key = ob_opn_obj((CONST TS_UUID *)dev, OB_OP_WRITE);
	if ( key <= 0 ) return ( key < 0 ) ? key : E_OBJ;
	er = ob_wri_rec(key, OB_SND_MIXSET, 0, &s, sizeof(s), &a);
	ob_cls_obj(key);
	return er;
}

/* ---------------------------------------------------------------- a script by its name */

int th_find_script( const char *name, TH_UUID *u )
{
	TS_UUID	*ids = NULL;
	INT	n = ui_lst_obj(OB_T_STORAGE, OB_S_FILE, &ids), i;
	int	found = 0;

	for ( i = 0; i < n; i++ ) {
		char	*nm = th_name((const TH_UUID *)&ids[i]), *app;
		int	same = ( nm != NULL && strcmp(nm, name) == 0 );

		free(nm);
		if ( !same ) continue;
		/* of the objects of that name, the one tacl opens */
		app = th_attr((const TH_UUID *)&ids[i], "applist.tacl");
		if ( !found || app != NULL ) {
			*u = *(const TH_UUID *)&ids[i];
			found = ( app != NULL ) ? 2 : 1;
		}
		free(app);
		if ( found == 2 ) break;
	}
	free(ids);
	return found ? E_OK : E_NOEXS;
}

/* ---------------------------------------------------------------- the content of a window */

#define SHC_HANDLES	16

static T_SHCRD	*g_shc[SHC_HANDLES];

static T_SHCRD *rd_of( int h )
{
	return ( h >= 1 && h <= SHC_HANDLES ) ? g_shc[h - 1] : NULL;
}

int th_shc_open( const TH_UUID *win )
{
	int	i;
	ER	er;

	for ( i = 0; i < SHC_HANDLES && g_shc[i] != NULL; i++ ) ;
	if ( i == SHC_HANDLES ) return E_LIMIT;
	er = shc_open((CONST TS_UUID *)win, &g_shc[i]);
	if ( er < E_OK ) {
		g_shc[i] = NULL;
		return er;
	}
	return i + 1;
}

void th_shc_close( int h )
{
	T_SHCRD	*rd = rd_of(h);

	if ( rd != NULL ) {
		shc_close(rd);
		g_shc[h - 1] = NULL;
	}
}

char *th_shc_head( int h )
{
	T_SHCRD			*rd = rd_of(h);
	CONST T_SHCHEAD		*hd;
	char			*s, obj[40];

	if ( rd == NULL ) return NULL;
	(void)shc_snap(rd);
	hd = shc_head(rd);
	if ( hd == NULL ) return NULL;
	s = (char *)malloc(512);
	if ( s == NULL ) return NULL;
	th_uuid_str((CONST TH_UUID *)&hd->obj, obj);
	snprintf(s, 512, "{\"serial\":%u,\"what\":%u,\"kind\":%u,\"by\":%d,\"object\":\"%s\",\"elements\":%u,"
		 "\"selected\":%u,\"selfrom\":%u,\"selto\":%u,\"saved\":%u,\"extent\":[%d,%d,%d,%d]}",
		 (unsigned)hd->serial, (unsigned)hd->what, (unsigned)hd->kind, (int)hd->by, obj, (unsigned)hd->nelem,
		 (unsigned)hd->nsel, (unsigned)hd->selfrom, (unsigned)hd->selto, (unsigned)hd->saved,
		 (int)hd->extent.left, (int)hd->extent.top, (int)hd->extent.right, (int)hd->extent.bottom);
	return s;
}

/* The ids of a search, n first counted; the list in memory of its own */
static int ids_of( INT n, UW **out, INT (*again)( void *arg, UW *ids, INT max ), void *arg )
{
	UW	*ids;

	*out = NULL;
	if ( n <= 0 ) return n;
	ids = (UW *)malloc(sizeof(UW) * (size_t)n);
	if ( ids == NULL ) return E_NOMEM;
	n = again(arg, ids, n);
	*out = ids;
	return n;
}

typedef struct {
	T_SHCRD		*rd;
	UINT		mode;
	T_SHCKEY	key;
	UW		since;
} SHCQ;

static INT find_again( void *arg, UW *ids, INT max )
{
	SHCQ	*q = (SHCQ *)arg;

	return shc_find(q->rd, q->mode, &q->key, ids, max);
}

static INT changed_again( void *arg, UW *ids, INT max )
{
	SHCQ	*q = (SHCQ *)arg;

	return shc_changed(q->rd, q->since, ids, max);
}

int th_shc_find( int h, unsigned mode, const int *key, unsigned **ids )
{
	SHCQ	q;
	UW	one;

	*ids = NULL;
	q.rd = rd_of(h);
	if ( q.rd == NULL ) return E_ID;
	(void)shc_snap(q.rd);
	q.mode = mode;
	memset(&q.key, 0, sizeof(q.key));
	switch ( mode & SHC_A_CLASS ) {
	case SHC_A_POINT:
		q.key.pt.x = key[0];
		q.key.pt.y = key[1];
		break;
	case SHC_A_REGION:
		q.key.rect.left = key[0];
		q.key.rect.top = key[1];
		q.key.rect.right = key[2];
		q.key.rect.bottom = key[3];
		break;
	case SHC_A_ID:
		q.key.id = (UW)key[0];
		break;
	default:
		break;
	}
	return ids_of(shc_find(q.rd, q.mode, &q.key, &one, 0), (UW **)ids, find_again, &q);
}

int th_shc_changed( int h, unsigned since, unsigned **ids )
{
	SHCQ	q;
	UW	one;

	*ids = NULL;
	q.rd = rd_of(h);
	if ( q.rd == NULL ) return E_ID;
	(void)shc_snap(q.rd);
	q.since = since;
	return ids_of(shc_changed(q.rd, since, &one, 0), (UW **)ids, changed_again, &q);
}

static const char *kind_name( unsigned k )
{
	static const char	*n[] = { "glue", "shape", "group", "link", "text", "image", "cell", "chart",
					 "setting", "other" };

	return ( k < sizeof(n) / sizeof(n[0]) ) ? n[k] : "other";
}

char *th_shc_elem( int h, unsigned id )
{
	T_SHCRD			*rd = rd_of(h);
	CONST T_SHCELEM		*e;
	char			*s, box[80];

	if ( rd == NULL ) return NULL;
	e = shc_elem(rd, id);
	if ( e == NULL ) return NULL;
	if ( e->flags & SHC_E_BOX ) {
		snprintf(box, sizeof(box), "[%d,%d,%d,%d]", (int)e->box.left, (int)e->box.top, (int)e->box.right,
			 (int)e->box.bottom);
	} else {
		strcpy(box, "null");
	}
	s = (char *)malloc(384);
	if ( s == NULL ) return NULL;
	snprintf(s, 384, "{\"id\":%u,\"kind\":\"%s\",\"order\":%u,\"parent\":%u,\"serial\":%u,\"tser\":%u,\"box\":%s,"
		 "\"selected\":%s,\"hidden\":%s,\"locked\":%s,\"aux\":[%u,%u]}",
		 (unsigned)e->id, kind_name(e->kind), (unsigned)e->ord, (unsigned)e->parent, (unsigned)e->ser,
		 (unsigned)e->tser, box,
		 ( e->flags & SHC_E_SEL ) ? "true" : "false", ( e->flags & SHC_E_HIDDEN ) ? "true" : "false",
		 ( e->flags & SHC_E_LOCKED ) ? "true" : "false", (unsigned)e->aux[0], (unsigned)e->aux[1]);
	return s;
}

int th_shc_text( int h, unsigned id, char **s, long *len )
{
	T_SHCRD	*rd = rd_of(h);
	SZ	n = 0;
	ER	er;

	*s = NULL;
	*len = 0;
	if ( rd == NULL ) return E_ID;
	er = shc_text(rd, id, NULL, 0, &n);
	if ( er < E_OK && er != E_LIMIT ) return er;
	*s = (char *)malloc((size_t)n + 1);
	if ( *s == NULL ) return E_NOMEM;
	er = shc_text(rd, id, (UB *)*s, n + 1, &n);
	if ( er < E_OK ) {
		free(*s);
		*s = NULL;
		return er;
	}
	(*s)[n] = 0;
	*len = (long)n;
	return E_OK;
}

int th_shc_watch( int h, unsigned tag )
{
	T_SHCRD	*rd = rd_of(h);

	if ( rd == NULL ) return E_ID;
	return th_shc_watch_key(shc_key(rd), tag);
}

/* ---------------------------------------------------------------- links put */

/*
 * Called once the script's leave to write box is judged (write_ok of
 * tacl_v8.cc, the rule of need()): a window that shows box is changed
 * as a write of box, which the run's log says
 */
LOCAL void held_note( ID key, BOOL shown, ER er, CONST TH_UUID *box )
{
	if ( shown && key > 0 && er >= E_OK ) th_log_op("表示中のウインドウの内容を書込みの許可で変えた", box);
	if ( shown && key <= 0 && er >= E_OK ) th_log_op("表示中のウインドウの内容をほかのプログラムのウインドウを見る許可で変えた", box);
}

int th_place( const TH_UUID *box, const TH_UUID *obj )
{
	BOOL	shown;
	ID	key = rt_write_hold((CONST TS_UUID *)box, &shown);
	ER	er = rt_doc_put((CONST TS_UUID *)box, (CONST TS_UUID *)obj);

	rt_write_drop(key);
	held_note(key, shown, er, box);
	return er;
}

int th_unplace( const TH_UUID *box, const TH_UUID *obj )
{
	INT	n = 0;
	BOOL	shown;
	ID	key = rt_write_hold((CONST TS_UUID *)box, &shown);
	ER	er = rt_doc_take((CONST TS_UUID *)box, (CONST TS_UUID *)obj, &n);

	rt_write_drop(key);
	held_note(key, shown, er, box);
	return ( er < E_OK ) ? er : n;
}

/* ---------------------------------------------------------------- the run's panel */

static UI	g_pu;
static int	g_pu_up;

void th_panel_open( const char *name )
{
	const char	*l[1];

	memset(&g_pu, 0, sizeof(g_pu));
	ui_attr(UI_ATTR_HIDDEN);		/* filled hidden, and shown once (ui_reveal) */
	if ( ui_open(&g_pu, TACL_BOX_UUID, TACL_PN_STOP, 240, 160) < E_OK ) return;
	l[0] = name;
	ui_set_text(&g_pu, 1, l[0]);
	ui_reveal(&g_pu);
	g_pu_up = 1;
}

/*
 * A script that declares "stay" runs once without the panel: a notice
 * of the desktop's says it stays and has 〈止める〉 (DT_RQ_NOTIFY,
 * DT_F_NOTE_STAY, shown in the run's session alone). Closed or opened
 * meanwhile, it is put up again at once, as the mark of the camera is,
 * so that the person sees it as long as the script runs; 〈止める〉
 * stops the run as 〈中止〉 does.
 */
#define STAY_NOTE	2		/* its number among the notices of its channel */

static TS_UUID	g_sch;
static ID	g_skey;
static UINT	g_sseq;
static JOB	g_sjob;			/* what the notice says, as a job of TH_J_NOTIFY would */
static UB	*g_sbuf;
static SZ	g_scap;

void th_stay_open( const char *name )
{
	T_OBCRE		c;
	static char	text[400];

	memset(&c, 0, sizeof(c));
	c.type = OB_T_CHANNEL;
	if ( ob_cre_obj(&c, &g_sch) < E_OK ) return;
	g_skey = ob_opn_obj(&g_sch, OB_OP_READ | OB_O_NOWAIT);
	if ( g_skey <= 0 ) {
		(void)ob_del_obj(&g_sch);
		g_skey = 0;
		return;
	}
	snprintf(text, sizeof(text), "台本が常駐しています\n台本「%s」が動いています。〈止める〉で止まります", name);
	memset(&g_sjob, 0, sizeof(g_sjob));
	g_sjob.q.text = text;
	g_sjob.q.url = (char *)"止める";
	g_sjob.q.head = (char *)"";
	(void)note_send(&g_sch, STAY_NOTE, DT_F_NOTE_STAY, &g_sjob, ++g_sseq);
}

/* The stay notice's answers: 1 when 〈止める〉 was pushed; put up again when it went */
static int stay_look( void )
{
	T_DTANS	an;
	int	again = 0;

	while ( dq_read(g_skey, &g_sbuf, &g_scap, TMO_POL) >= (SZ)sizeof(T_DTANS) ) {
		memcpy(&an, g_sbuf, sizeof(an));
		if ( an.seq != g_sseq || an.how == DT_HOW_NOTE_SHOWN ) continue;
		if ( an.how == DT_HOW_NOTE_CLICK && an.flags == 1 ) return 1;
		again = 1;
	}
	if ( again ) (void)note_send(&g_sch, STAY_NOTE, DT_F_NOTE_STAY, &g_sjob, ++g_sseq);
	return 0;
}

static void stay_close( void )
{
	if ( g_skey <= 0 ) return;
	(void)note_send(&g_sch, STAY_NOTE, DT_F_NOTE_CLOSE, NULL, ++g_sseq);
	ob_cls_obj(g_skey);
	(void)ob_del_obj(&g_sch);
	g_skey = 0;
	free(g_sbuf);
	g_sbuf = NULL;
	g_scap = 0;
}

int th_panel_look( void )
{
	T_OBNTM	m;
	INT	num = 0, ev;

	if ( g_skey > 0 ) return stay_look();
	if ( !g_pu_up ) return 0;
	while ( ui_wait(&g_pu, &m, TMO_POL) >= E_OK ) {
		ev = ui_event(&g_pu, &m, &num);
		if ( ( ev == UI_EV_BUTTON && num == TACL_PB_STOP ) || ev == UI_EV_CLOSE ) return 1;
	}
	return 0;
}

void th_panel_close( void )
{
	stay_close();
	if ( g_pu_up ) ui_close(&g_pu);
	g_pu_up = 0;
}
