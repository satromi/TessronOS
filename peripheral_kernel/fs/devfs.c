/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	devfs.c
 *	The devices of characters a POSIX program expects, and the pseudo
 *	terminals (design 5.8.4), as device objects listed in the object dev.
 *
 *	null, zero, full, random, urandom, tty and ptmx are added to the
 *	device manager when the system starts (knl_ttydev_start), the slave
 *	side of a pseudo terminal, ptsN, each time ptmx is opened, and taken
 *	away once both sides are closed. Opened as files of the POSIX view
 *	(objfs, knl_ttydev_open) they work as below; read or written through
 *	the object layer, null, zero, full and random give and take bytes,
 *	and ptsN has the two sides of its pseudo terminal as records: 1 the
 *	master's (read what the programs wrote, write what is typed), 2 the
 *	slave's (read what was typed through the line discipline, write what
 *	a program puts out). Neither waits: E_TMOUT when there is nothing to
 *	read or no room, 0 bytes at the end. ptsN is owned by the user of the
 *	process that opened ptmx (rw--w----), so that only that user and the
 *	administrators reach the terminal through either. tty and ptmx are
 *	opened as files only. random and urandom read the random source as
 *	the caller. tty is the terminal of the caller's session.
 *
 *	A pseudo terminal has two sides. Opening ptmx makes one and gives
 *	its master side to the opener: what the master writes is what was
 *	typed, what it reads is what the programs wrote. The programs open
 *	the slave side, ptsN. Between them is the line discipline, as a
 *	terminal of Unix has it: with ICANON a line is edited (VERASE takes
 *	back a character -- a whole UTF-8 character with IUTF8 --, VWERASE a
 *	word, VKILL the line) and is read only once it is ended by a newline,
 *	VEOL or VEOF; without it, bytes are read as they come, by VMIN and
 *	VTIME. ECHO puts what was typed back out to the master; ISIG makes
 *	VINTR, VQUIT and VSUSP signals to the foreground process group;
 *	ICRNL turns a carriage return typed into a newline; OPOST with ONLCR
 *	writes a newline as carriage return and newline. The master sets
 *	the size (FS_IOC_SWINSZ), which tells the foreground group SIGWINCH.
 *
 *	A process that leads its session and has no terminal gets the first
 *	slave it opens (without FS_O_NOCTTY) as its session's terminal, and its
 *	group as the foreground group. A process of another group of the
 *	session that reads the terminal is sent SIGTTIN instead.
 *
 *	When the master is closed the session's terminal is hung up: its
 *	foreground group gets SIGHUP and SIGCONT, reads answer 0 and writes
 *	EX_IO.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/fs.h>
#include <ts/fswait.h>
#include <ts/ob.h>
#include <ts/psx.h>
#include <ts/dt.h>
#include <ts/time.h>
#include "../obj/obj.h"
#include "fs_int.h"

#define PTY_INQ		4096		/* bytes typed and not yet read */
#define PTY_OUTQ	16384		/* bytes written and not yet taken by the master */
#define PTY_LINES	256		/* lines ended and not yet read */
#define PTY_EDIT	1024		/* bytes of the line being edited */

/* The records of ptsN's object: the two sides of the terminal */
#define PTS_MASTER	1		/* read what the programs wrote, write what is typed */
#define PTS_SLAVE	2		/* read what was typed, write what a program puts out */
#define PTS_NREC	3

#define VDISABLE	0xFF

/* termios, NetBSD's values (include/ts/fs.h T_FSTERMIOS) */
#define T_ICRNL		0x00000100
#define T_INLCR		0x00000040
#define T_IGNCR		0x00000080
#define T_ISTRIP	0x00000020
#define T_IXON		0x00000200
#define T_IMAXBEL	0x00002000
#define T_IUTF8		0x00004000
#define T_OPOST		0x00000001
#define T_ONLCR		0x00000002
#define T_OCRNL		0x00000010
#define T_CREAD		0x00000800
#define T_CS8		0x00000300
#define T_HUPCL		0x00004000
#define T_ECHOKE	0x00000001
#define T_ECHOE		0x00000002
#define T_ECHOK		0x00000004
#define T_ECHO		0x00000008
#define T_ECHONL	0x00000010
#define T_ECHOCTL	0x00000040
#define T_ISIG		0x00000080
#define T_ICANON	0x00000100
#define T_IEXTEN	0x00000400
#define T_TOSTOP	0x00400000
#define T_NOFLSH	0x80000000

#define V_EOF		0
#define V_EOL		1
#define V_EOL2		2
#define V_ERASE		3
#define V_WERASE	4
#define V_KILL		5
#define V_REPRINT	6
#define V_INTR		8
#define V_QUIT		9
#define V_SUSP		10
#define V_DSUSP		11
#define V_START		12
#define V_STOP		13
#define V_LNEXT		14
#define V_DISCARD	15
#define V_MIN		16
#define V_TIME		17
#define V_STATUS	18

/* What an open file of /dev is (T_FILE.priv) */
#define DV_DIR		1
#define DV_PTSDIR	2
#define DV_NULL		3
#define DV_ZERO		4
#define DV_FULL		5
#define DV_RANDOM	6
#define DV_MASTER	7
#define DV_SLAVE	8

typedef struct {
	BOOL		used;
	INT		no;
	INT		masters;	/* open files of the master side */
	INT		slaves;		/* and of the slave side */
	BOOL		hung;		/* the master went: no more to read or write */
	T_FSTERMIOS	tio;
	T_FSWINSZ	ws;
	ID		pgrp;		/* the foreground group, 0 none */
	ID		sid;		/* the session whose terminal it is, 0 none */
	TS_TIME		mtime;

	/* typed: readable bytes, and where the lines end in them (ICANON) */
	UB		inq[PTY_INQ];
	INT		inhead, inlen;
	INT		lines[PTY_LINES];	/* bytes of each line ended, 0 for VEOF alone */
	INT		lhead, nlines;
	UB		edit[PTY_EDIT];		/* the line being edited */
	INT		nedit;
	BOOL		lnext;			/* the next byte is taken as it is */

	/* written: for the master to read */
	UB		outq[PTY_OUTQ];
	INT		outhead, outlen;
	INT		column;			/* where the echo is, for taking a tab back */
	T_OBEDGE	out_edge;		/* told on ptsN's record 1 (ts/ob.h): armed by a read that found nothing */
	T_OBEDGE	in_edge;		/* told on record 2 when the slave has something to read */

	TS_UUID		pts_u;		/* the slave's device object (ptsN), while pts_ok */
	BOOL		pts_ok;
	TS_UUID		owner;		/* the user of the process that opened the master: owns ptsN */
	UW		gen;		/* which terminal of this number it is: a key of ptsN knows its own */
	T_FSWQ		wq;		/* who waits on either side, and fs_poll (design 7.2, waits) */
} PTY;

/*
 * The terminals made, by number. Each lives in memory of its own for good
 * (the number is reused), and the table of them is replaced by a larger
 * one when full: the new one is published with one store, and the old
 * one is kept, since dv_which reads the table without the lock.
 */
typedef struct {
	INT	cap;
	PTY	*p[1];			/* cap of them */
} PTYTAB;

LOCAL PTYTAB	*pty_tab;
LOCAL ID	pty_mtxid = 0;
LOCAL UW	pty_gen = 0;		/* under the lock */
LOCAL TS_TIME	dev_mtime = 0;

/* Signals to send once the lock is let go */
typedef struct {
	ID	pgrp[4];
	INT	sig[4];
	INT	n;
} SIGOUT;

LOCAL void sig_add( SIGOUT *so, ID pgrp, INT sig )
{
	if ( pgrp > 0 && so->n < 4 ) {
		so->pgrp[so->n] = pgrp;
		so->sig[so->n] = sig;
		so->n++;
	}
}

LOCAL void sig_send( SIGOUT *so )
{
	INT	i;

	for ( i = 0; i < so->n; i++ ) {
		(void)knl_psx_killpg(so->pgrp[i], so->sig[i]);
	}
	so->n = 0;
}

LOCAL void lock( void )
{
	tk_loc_mtx(pty_mtxid, TMO_FEVR);
}

LOCAL void unlock( void )
{
	tk_unl_mtx(pty_mtxid);
}

LOCAL void tio_default( T_FSTERMIOS *t )
{
	knl_memset(t, 0, sizeof(*t));
	t->c_iflag = T_ICRNL | T_IXON | T_IMAXBEL | T_IUTF8;
	t->c_oflag = T_OPOST | T_ONLCR;
	t->c_cflag = T_CREAD | T_CS8 | T_HUPCL;
	t->c_lflag = T_ECHOKE | T_ECHOE | T_ECHOK | T_ECHO | T_ECHOCTL | T_ISIG | T_ICANON | T_IEXTEN;
	t->c_cc[V_EOF] = 0x04;
	t->c_cc[V_EOL] = VDISABLE;
	t->c_cc[V_EOL2] = VDISABLE;
	t->c_cc[V_ERASE] = 0x7F;
	t->c_cc[V_WERASE] = 0x17;
	t->c_cc[V_KILL] = 0x15;
	t->c_cc[V_REPRINT] = 0x12;
	t->c_cc[7] = VDISABLE;
	t->c_cc[V_INTR] = 0x03;
	t->c_cc[V_QUIT] = 0x1C;
	t->c_cc[V_SUSP] = 0x1A;
	t->c_cc[V_DSUSP] = 0x19;
	t->c_cc[V_START] = 0x11;
	t->c_cc[V_STOP] = 0x13;
	t->c_cc[V_LNEXT] = 0x16;
	t->c_cc[V_DISCARD] = 0x0F;
	t->c_cc[V_MIN] = 1;
	t->c_cc[V_TIME] = 0;
	t->c_cc[V_STATUS] = 0x14;
	t->c_ispeed = t->c_ospeed = 38400;
}

/* ---------------------------------------------------------------- the queues */

/* Out to the master; what does not fit is dropped (echo never waits) */
LOCAL void out_put( PTY *p, CONST UB *s, INT n )
{
	INT	i;

	for ( i = 0; i < n && p->outlen < PTY_OUTQ; i++ ) {
		p->outq[( p->outhead + p->outlen ) % PTY_OUTQ] = s[i];
		p->outlen++;
	}
	if ( i > 0 ) {
		(void)knl_obedge_came(&p->out_edge);	/* told once the lock is let go (pty_tell) */
	}
}

LOCAL void out_byte( PTY *p, UB c )
{
	out_put(p, &c, 1);
}

/* Columns a UTF-8 character starting with these bytes takes */
LOCAL INT char_cols( CONST UB *s, INT n )
{
	UINT	c;

	if ( n <= 0 ) return 0;
	if ( s[0] < 0x80 ) return 1;
	if ( n >= 3 && ( s[0] & 0xF0 ) == 0xE0 ) {
		c = ( (UINT)( s[0] & 0x0F ) << 12 ) | ( (UINT)( s[1] & 0x3F ) << 6 ) | ( s[2] & 0x3F );
		if ( ( c >= 0x1100 && c <= 0x115F ) || ( c >= 0x2E80 && c <= 0xA4CF )
		  || ( c >= 0xAC00 && c <= 0xD7A3 ) || ( c >= 0xF900 && c <= 0xFAFF )
		  || ( c >= 0xFE30 && c <= 0xFE4F ) || ( c >= 0xFF00 && c <= 0xFF60 )
		  || ( c >= 0xFFE0 && c <= 0xFFE6 ) ) {
			return 2;
		}
		return 1;
	}
	if ( n >= 4 && ( s[0] & 0xF8 ) == 0xF0 ) return 2;
	return 1;
}

/* What was typed, echoed: control characters as ^X with ECHOCTL */
LOCAL void echo_byte( PTY *p, UB c )
{
	T_FSTERMIOS *t = &p->tio;

	if ( ( t->c_lflag & T_ECHO ) == 0 ) {
		if ( c == '\n' && ( t->c_lflag & ( T_ECHONL | T_ICANON ) ) == ( T_ECHONL | T_ICANON ) ) {
			out_put(p, (CONST UB *)"\r\n", 2);
		}
		return;
	}
	if ( c == '\n' ) {
		out_put(p, ( t->c_oflag & ( T_OPOST | T_ONLCR ) ) == ( T_OPOST | T_ONLCR )
			   ? (CONST UB *)"\r\n" : (CONST UB *)"\n", ( t->c_oflag & T_ONLCR ) ? 2 : 1);
		p->column = 0;
	} else if ( c == '\t' ) {
		out_byte(p, c);
		p->column = ( p->column + 8 ) & ~7;
	} else if ( c < 0x20 || c == 0x7F ) {
		if ( ( t->c_lflag & T_ECHOCTL ) != 0 ) {
			out_byte(p, '^');
			out_byte(p, ( c == 0x7F ) ? '?' : (UB)( c + '@' ));
			p->column += 2;
		} else {
			out_byte(p, c);
		}
	} else {
		out_byte(p, c);
		if ( c < 0x80 || ( c & 0xC0 ) == 0xC0 ) p->column++;
	}
}

/* The last character of the line being edited taken back, and from the screen */
LOCAL void erase_char( PTY *p )
{
	T_FSTERMIOS *t = &p->tio;
	INT	start, cols, i;

	if ( p->nedit <= 0 ) return;
	start = p->nedit - 1;
	if ( ( t->c_iflag & T_IUTF8 ) != 0 ) {
		while ( start > 0 && ( p->edit[start] & 0xC0 ) == 0x80 ) start--;
	}
	cols = char_cols(p->edit + start, p->nedit - start);
	if ( p->edit[start] < 0x20 || p->edit[start] == 0x7F ) {
		cols = ( p->edit[start] == '\t' ) ? 1 : ( ( t->c_lflag & T_ECHOCTL ) ? 2 : 0 );
	}
	p->nedit = start;
	if ( ( t->c_lflag & T_ECHO ) != 0 && ( t->c_lflag & T_ECHOE ) != 0 ) {
		for ( i = 0; i < cols; i++ ) out_put(p, (CONST UB *)"\b \b", 3);
		p->column -= cols;
		if ( p->column < 0 ) p->column = 0;
	}
}

/* The line being edited goes to the readable bytes; 'eof' ends it without a byte of its own */
LOCAL void line_commit( PTY *p, BOOL eof )
{
	INT	i, n = 0;

	for ( i = 0; i < p->nedit && p->inlen < PTY_INQ; i++ ) {
		p->inq[( p->inhead + p->inlen ) % PTY_INQ] = p->edit[i];
		p->inlen++;
		n++;
	}
	p->nedit = 0;
	if ( p->nlines < PTY_LINES ) {
		p->lines[( p->lhead + p->nlines ) % PTY_LINES] = n;
		p->nlines++;
	}
	(void)eof;
}

LOCAL void in_flush( PTY *p )
{
	p->inhead = p->inlen = 0;
	p->lhead = p->nlines = 0;
	p->nedit = 0;
}

/* One byte typed, through the line discipline. Under the lock */
LOCAL void input_byte( PTY *p, UB c, SIGOUT *so )
{
	T_FSTERMIOS *t = &p->tio;
	UB	*cc = t->c_cc;

	if ( p->lnext ) {
		p->lnext = FALSE;
		goto plain;
	}
	if ( ( t->c_iflag & T_ISTRIP ) != 0 ) c &= 0x7F;
	if ( c == '\r' ) {
		if ( ( t->c_iflag & T_IGNCR ) != 0 ) return;
		if ( ( t->c_iflag & T_ICRNL ) != 0 ) c = '\n';
	} else if ( c == '\n' && ( t->c_iflag & T_INLCR ) != 0 ) {
		c = '\r';
	}
	if ( ( t->c_lflag & T_ISIG ) != 0 && c != VDISABLE ) {
		INT	sig = 0;

		if ( c == cc[V_INTR] ) sig = TS_SIGINT;
		else if ( c == cc[V_QUIT] ) sig = TS_SIGQUIT;
		else if ( c == cc[V_SUSP] ) sig = TS_SIGTSTP;
		else if ( c == cc[V_STATUS] ) sig = TS_SIGINFO;
		if ( sig != 0 ) {
			if ( ( t->c_lflag & T_NOFLSH ) == 0 && sig != TS_SIGINFO ) {
				in_flush(p);
			}
			if ( sig != TS_SIGINFO ) echo_byte(p, c);
			sig_add(so, p->pgrp, sig);
			return;
		}
	}
	if ( ( t->c_lflag & T_IEXTEN ) != 0 && c != VDISABLE && c == cc[V_LNEXT] ) {
		p->lnext = TRUE;
		if ( ( t->c_lflag & T_ECHO ) != 0 && ( t->c_lflag & T_ECHOCTL ) != 0 ) {
			out_put(p, (CONST UB *)"^\b", 2);
		}
		return;
	}
	if ( ( t->c_lflag & T_ICANON ) != 0 && c != VDISABLE ) {
		if ( c == cc[V_ERASE] || ( c == 0x08 && cc[V_ERASE] == 0x7F ) ) {
			erase_char(p);
			return;
		}
		if ( c == cc[V_KILL] ) {
			if ( ( t->c_lflag & T_ECHOKE ) != 0 && ( t->c_lflag & T_ECHO ) != 0 ) {
				while ( p->nedit > 0 ) erase_char(p);
			} else {
				p->nedit = 0;
				echo_byte(p, c);
				if ( ( t->c_lflag & T_ECHOK ) != 0 ) echo_byte(p, '\n');
			}
			return;
		}
		if ( ( t->c_lflag & T_IEXTEN ) != 0 && c == cc[V_WERASE] ) {
			while ( p->nedit > 0 && ( p->edit[p->nedit - 1] == ' ' || p->edit[p->nedit - 1] == '\t' ) ) {
				erase_char(p);
			}
			while ( p->nedit > 0 && p->edit[p->nedit - 1] != ' ' && p->edit[p->nedit - 1] != '\t' ) {
				erase_char(p);
			}
			return;
		}
		if ( ( t->c_lflag & T_IEXTEN ) != 0 && c == cc[V_REPRINT] ) {
			echo_byte(p, c);
			echo_byte(p, '\n');
			out_put(p, p->edit, p->nedit);
			return;
		}
		if ( c == cc[V_EOF] ) {
			line_commit(p, TRUE);
			return;
		}
	}
    plain:
	if ( ( t->c_lflag & T_ICANON ) != 0 ) {
		if ( c == '\n' || ( c != VDISABLE && ( c == cc[V_EOL] || c == cc[V_EOL2] ) ) ) {
			if ( p->nedit < PTY_EDIT ) p->edit[p->nedit++] = c;
			echo_byte(p, c);
			line_commit(p, FALSE);
			return;
		}
		if ( p->nedit >= PTY_EDIT - 1 ) {
			if ( ( t->c_iflag & T_IMAXBEL ) != 0 ) out_byte(p, 0x07);
			return;
		}
		p->edit[p->nedit++] = c;
		echo_byte(p, c);
		return;
	}
	if ( p->inlen < PTY_INQ ) {
		p->inq[( p->inhead + p->inlen ) % PTY_INQ] = c;
		p->inlen++;
		echo_byte(p, c);
	} else if ( ( t->c_iflag & T_IMAXBEL ) != 0 ) {
		out_byte(p, 0x07);
	}
}

/* The settings changed: a line being edited is readable once ICANON is off */
LOCAL void tio_set( PTY *p, CONST T_FSTERMIOS *nt )
{
	BOOL	was = ( ( p->tio.c_lflag & T_ICANON ) != 0 );

	p->tio = *nt;
	if ( was && ( nt->c_lflag & T_ICANON ) == 0 ) {
		INT	i;

		for ( i = 0; i < p->nedit && p->inlen < PTY_INQ; i++ ) {
			p->inq[( p->inhead + p->inlen ) % PTY_INQ] = p->edit[i];
			p->inlen++;
		}
		p->nedit = 0;
		p->nlines = 0;
		p->lhead = 0;
	} else if ( !was && ( nt->c_lflag & T_ICANON ) != 0 ) {
		p->nlines = 0;			/* what is there forms the line being edited */
		while ( p->inlen > 0 && p->nedit < PTY_EDIT ) {
			p->edit[p->nedit++] = p->inq[p->inhead];
			p->inhead = ( p->inhead + 1 ) % PTY_INQ;
			p->inlen--;
		}
		p->inhead = 0;
	}
}

/* Bytes the slave may read now (ICANON: of the first line, -1 for an end of file) */
LOCAL INT readable( PTY *p )
{
	if ( ( p->tio.c_lflag & T_ICANON ) != 0 ) {
		if ( p->nlines == 0 ) return 0;
		return ( p->lines[p->lhead] == 0 ) ? -1 : p->lines[p->lhead];
	}
	return p->inlen;
}

/* ---------------------------------------------------------------- making one */

LOCAL PTY *pty_new( void )
{
	INT	i, cap = ( pty_tab != NULL ) ? pty_tab->cap : 0;
	PTY	*p = NULL;

	for ( i = 0; i < cap; i++ ) {
		if ( pty_tab->p[i] == NULL ) {
			p = (PTY *)Kcalloc(1, sizeof(PTY));
			if ( p == NULL ) return NULL;
			pty_tab->p[i] = p;
			break;
		}
		if ( !pty_tab->p[i]->used ) {
			p = pty_tab->p[i];
			knl_memset(p, 0, sizeof(PTY));
			break;
		}
	}
	if ( p == NULL ) {
		/* all in use: a table twice as large, the numbers so far the same */
		INT	ncap = ( cap > 0 ) ? cap * 2 : 16;
		PTYTAB	*nt = (PTYTAB *)Kcalloc(1, sizeof(PTYTAB) + sizeof(PTY *) * (SZ)ncap);

		if ( nt == NULL ) return NULL;
		for ( i = 0; i < cap; i++ ) nt->p[i] = pty_tab->p[i];
		nt->cap = ncap;
		p = (PTY *)Kcalloc(1, sizeof(PTY));
		if ( p == NULL ) {
			Kfree(nt);
			return NULL;
		}
		nt->p[cap] = p;
		i = cap;
		pty_tab = nt;			/* the table before is not let go */
	}
	knl_fs_wq_init(&p->wq);
	p->used = TRUE;
	p->no = i;
	p->gen = ++pty_gen;
	tio_default(&p->tio);
	p->ws.ws_row = 24;
	p->ws.ws_col = 80;
	(void)dt_gettime(&p->mtime);
	return p;
}

LOCAL PTY *pty_of( INT no )
{
	PTYTAB	*t = pty_tab;

	return ( t != NULL && no >= 0 && no < t->cap && t->p[no] != NULL && t->p[no]->used ) ? t->p[no] : NULL;
}

/* The foreground group of terminal no (Linux's tpgid in proc's stat), 0 for none */
EXPORT ID knl_ttydev_fg( INT no )
{
	PTY	*p;
	ID	g = 0;

	if ( pty_mtxid <= 0 ) {
		return 0;
	}
	tk_loc_mtx(pty_mtxid, TMO_FEVR);
	p = pty_of(no);
	if ( p != NULL ) g = p->pgrp;
	tk_unl_mtx(pty_mtxid);
	return g;
}

/* ---------------------------------------------------------------- the device objects */

/*
 * The devices served here, as objects of the device manager: their
 * names in /dev, the kind of each, and the UUID the manager gave it. The
 * slave side of a pseudo terminal is added as "ptsN" when its master is
 * opened, and taken away once both sides are closed.
 */
typedef struct {
	CONST char	*name;
	UINT		kind;
	UINT		mode;
	TS_UUID		u;
	BOOL		ok;
} DVOBJ;

LOCAL DVOBJ dv_objs[] = {
	{ .name = "null",	.kind = DV_NULL,	.mode = 0666 },
	{ .name = "zero",	.kind = DV_ZERO,	.mode = 0666 },
	{ .name = "full",	.kind = DV_FULL,	.mode = 0666 },
	{ .name = "random",	.kind = DV_RANDOM,	.mode = 0644 },
	{ .name = "urandom",	.kind = DV_RANDOM,	.mode = 0644 },
	{ .name = "tty",	.kind = DV_SLAVE,	.mode = 0666 },
	{ .name = "ptmx",	.kind = DV_MASTER,	.mode = 0666 },
};
#define DV_NOBJS	( (INT)( sizeof(dv_objs) / sizeof(dv_objs[0]) ) )


/* What a read or write through the object (ob_rea_rec, not a file of the POSIX view) does */
LOCAL INT dvo_text( void *ctx, UB *t, INT n, INT max )
{
	(void)ctx;
	return knl_oj_put(t, n, max, "<p>A device of characters of the POSIX programs (design 5.8.4): "
			  "opened as a file of /dev.</p>");
}

LOCAL INT dvo_attr( void *ctx, UB *j, INT n, INT max )
{
	(void)ctx;
	return knl_oj_put(j, n, max, ",\"virtual\":true,\"posix\":true");
}

LOCAL ER dvo_rea( void *ctx, UD *pos, INT recno, D off, void *buf, SZ size, SZ *p_asize )
{
	UINT	kind = (UINT)(UBINT)ctx;
	SZ	i;

	(void)pos;
	(void)off;
	if ( recno != 1 ) return E_NOEXS;
	if ( size < 0 ) return E_PAR;
	switch ( kind ) {
	  case DV_NULL:
		*p_asize = 0;
		return E_OK;
	  case DV_ZERO:
	  case DV_FULL:
		for ( i = 0; i < size; i++ ) ((UB *)buf)[i] = 0;
		*p_asize = size;
		return E_OK;
	  case DV_RANDOM:
		*p_asize = size;
		return ts_get_random(buf, size);
	  default:
		return E_NOSPT;			/* a terminal: opened as a file only */
	}
}

LOCAL ER dvo_wri( void *ctx, UD *pos, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize )
{
	UINT	kind = (UINT)(UBINT)ctx;

	(void)pos;
	(void)off;
	(void)buf;
	if ( recno != 1 ) return E_NOEXS;
	if ( size < 0 ) return E_PAR;
	switch ( kind ) {
	  case DV_NULL:
	  case DV_ZERO:
		*p_asize = size;
		return E_OK;
	  case DV_FULL:
		return E_LIMIT;
	  default:
		return E_NOSPT;
	}
}

#define DVO_OPS(mode)	{ OB_S_CHAR, "posix", 2, (mode), 0, 0, dvo_text, dvo_attr, dvo_rea, dvo_wri, NULL, NULL }

LOCAL CONST T_OBDVOPS dvo_ops_666 = DVO_OPS(0666);
LOCAL CONST T_OBDVOPS dvo_ops_644 = DVO_OPS(0644);

/*
 * ptsN through the object layer: the pseudo terminal it is the slave
 * of (ctx), as a key opened on it found it. The terminal of a number is
 * made again for another opener with the same object (its UUID is kept
 * under the name), so a key remembers which one it was opened on (pos)
 * and reaches nothing once that one is gone.
 */
LOCAL INT	master_read( PTY *p, UB *d, SZ len, BOOL nonblock );
LOCAL INT	master_write( PTY *p, CONST UB *s, SZ len );
LOCAL INT	slave_take( PTY *p, UB *d, SZ len );
LOCAL INT	slave_write( PTY *p, CONST UB *s, SZ len, BOOL nonblock );
LOCAL void	pty_tell( PTY *p );

LOCAL INT pts_text( void *ctx, UB *t, INT n, INT max )
{
	(void)ctx;
	return knl_oj_put(t, n, max, "<p>The slave side of a pseudo terminal (design 5.8.4). "
			  "Record 1 is the master's side: what the programs wrote is read, "
			  "what is typed is written. Record 2 is the slave's: what was typed is read "
			  "through the line discipline, what a program puts out is written.</p>");
}

LOCAL INT pts_attr( void *ctx, UB *j, INT n, INT max )
{
	PTY	*p = (PTY *)ctx;

	n = knl_oj_put(j, n, max, ",\"virtual\":true,\"posix\":true,\"pty\":");
	return knl_oj_put_num(j, n, max, p->no);
}

/* The terminal a key reaches: the one it was opened on, still in use; NULL none */
LOCAL PTY *pts_of( void *ctx, CONST UD *pos )
{
	PTY	*p = (PTY *)ctx;

	return ( p != NULL && p->used && p->pts_ok && (UD)p->gen == *pos ) ? p : NULL;
}

LOCAL void pts_opened( void *ctx, UD *pos )
{
	PTY	*p = (PTY *)ctx;

	lock();
	*pos = ( p->used ) ? (UD)p->gen : 0;
	unlock();
}

LOCAL ER pts_owner( void *ctx, TS_UUID *p_user )
{
	PTY	*p = (PTY *)ctx;

	lock();
	*p_user = p->owner;
	unlock();
	return E_OK;
}

LOCAL ER pts_rea( void *ctx, UD *pos, INT recno, D off, void *buf, SZ size, SZ *p_asize )
{
	PTY	*p;
	INT	n;

	(void)off;
	*p_asize = 0;
	if ( recno != PTS_MASTER && recno != PTS_SLAVE ) return E_NOEXS;
	if ( size < 0 || size > 0x7FFFFFFF ) return E_PAR;
	if ( ( p = pts_of(ctx, pos) ) == NULL ) return E_NOEXS;
	if ( recno == PTS_MASTER ) {
		n = master_read(p, (UB *)buf, size, TRUE);
		if ( n == EX_AGAIN ) return E_TMOUT;
	} else {
		lock();
		n = slave_take(p, (UB *)buf, size);
		if ( n < 0 ) knl_obedge_arm(&p->in_edge);	/* nothing to read: told of what comes next */
		unlock();
		if ( n < 0 ) return E_TMOUT;
		if ( n > 0 ) knl_fs_wake_q(&p->wq);
	}
	if ( n < 0 ) return E_IO;
	*p_asize = n;
	return E_OK;
}

LOCAL ER pts_wri( void *ctx, UD *pos, INT recno, D off, CONST void *buf, SZ size, SZ *p_asize )
{
	PTY	*p;
	INT	n;

	(void)off;
	*p_asize = 0;
	if ( recno != PTS_MASTER && recno != PTS_SLAVE ) return E_NOEXS;
	if ( size < 0 || size > 0x7FFFFFFF ) return E_PAR;
	if ( ( p = pts_of(ctx, pos) ) == NULL ) return E_NOEXS;
	n = ( recno == PTS_MASTER ) ? master_write(p, (CONST UB *)buf, size)
				    : slave_write(p, (CONST UB *)buf, size, TRUE);
	if ( n == EX_AGAIN ) return E_TMOUT;
	if ( n < 0 ) return E_IO;
	*p_asize = n;
	return E_OK;
}

LOCAL CONST T_OBDVOPS dvo_ops_pts = {
	OB_S_CHAR, "posix", PTS_NREC, 0620, 0, 0, pts_text, pts_attr, pts_rea, pts_wri, NULL,
	pts_opened, NULL, pts_owner
};

/* The name of the slave side of pty no: "ptsN" */
#define PTS_NAME_MAX	16		/* "pts" and the digits of an INT */

LOCAL void pts_name( INT no, UB *name )
{
	INT	k = 0, n = 0;
	UB	d[12];

	name[k++] = 'p';
	name[k++] = 't';
	name[k++] = 's';
	do { d[n++] = (UB)( '0' + no % 10 ); no /= 10; } while ( no > 0 );
	while ( n > 0 ) name[k++] = d[--n];
	name[k] = 0;
}

LOCAL void pts_add( PTY *p )
{
	UB	name[PTS_NAME_MAX];

	pts_name(p->no, name);
	p->pts_ok = ( knl_obdev_add(name, NULL, &dvo_ops_pts, p, &p->pts_u) >= E_OK );
	if ( p->pts_ok ) {
		/*
		 * linked in dev here, by the opener as the kernel, before the
		 * opening of the master returns: the opener finds ptsN at once
		 * without waiting for the task that keeps dev (objfs.c)
		 */
		(void)knl_objfs_dev_link(&p->pts_u, TRUE);
	}
}

LOCAL void pts_del( PTY *p )
{
	UB	name[PTS_NAME_MAX];

	if ( !p->pts_ok ) return;
	pts_name(p->no, name);
	(void)knl_obdev_del(name);
	(void)knl_objfs_dev_link(&p->pts_u, FALSE);	/* out of dev as the terminal goes */
	p->pts_ok = FALSE;
}

EXPORT void knl_ttydev_start( void )
{
	T_CMTX	c;
	INT	i;

	if ( pty_mtxid <= 0 ) {
		c.exinf = NULL;
		c.mtxatr = TA_TFIFO;
		pty_mtxid = tk_cre_mtx(&c);
		if ( pty_mtxid <= 0 ) return;
	}
	(void)dt_gettime(&dev_mtime);
	for ( i = 0; i < DV_NOBJS; i++ ) {
		DVOBJ	*d = &dv_objs[i];

		d->ok = ( knl_obdev_add((CONST UB *)d->name, NULL,
					( d->mode == 0644 ) ? &dvo_ops_644 : &dvo_ops_666,
					(void *)(UBINT)d->kind, &d->u) >= E_OK );
	}
}

/* ---------------------------------------------------------------- opened as a file */

/* A slave opened: becomes the session's terminal when the caller leads one that has none */
LOCAL void slave_open( PTY *p, UINT oflags )
{
	ID	sid = knl_psx_sid();

	if ( ( oflags & FS_O_NOCTTY ) != 0 || sid <= 0 || p->sid != 0 ) {
		return;
	}
	if ( sid != ts_get_pid() || knl_psx_ctty() >= 0 ) {
		return;				/* only the leader takes one, and only the first */
	}
	if ( knl_psx_set_ctty(p->no) >= E_OK ) {
		p->sid = sid;
		p->pgrp = knl_psx_pgid();
	}
}

/* The kind of a device object of these, and for ptsN its pty; EX_NOENT for another */
LOCAL ER dv_which( CONST TS_UUID *u, UINT *p_kind, INT *p_no )
{
	INT	i;
	PTYTAB	*t;

	*p_no = -1;
	for ( i = 0; i < DV_NOBJS; i++ ) {
		if ( dv_objs[i].ok && ts_uuid_cmp(&dv_objs[i].u, u) == 0 ) {
			*p_kind = dv_objs[i].kind;
			return EX_OK;
		}
	}
	t = pty_tab;
	for ( i = 0; t != NULL && i < t->cap; i++ ) {
		PTY	*p = t->p[i];

		if ( p != NULL && p->pts_ok && ts_uuid_cmp(&p->pts_u, u) == 0 ) {
			*p_kind = DV_SLAVE;
			*p_no = i;
			return EX_OK;
		}
	}
	return EX_NOENT;
}

/* Which of dv_objs the device u is, -1 for a slave by its own name (ptsN) or none */
LOCAL INT dv_index( CONST TS_UUID *u )
{
	INT	i;

	for ( i = 0; i < DV_NOBJS; i++ ) {
		if ( dv_objs[i].ok && ts_uuid_cmp(&dv_objs[i].u, u) == 0 ) return i;
	}
	return -1;
}

EXPORT BOOL knl_ttydev_is( CONST TS_UUID *u )
{
	UINT	kind;
	INT	no;

	return ( pty_mtxid > 0 && dv_which(u, &kind, &no) >= EX_OK );
}

EXPORT ER knl_ttydev_open( CONST TS_UUID *u, UINT oflags, T_FILE *f )
{
	UINT	kind;
	INT	no;
	PTY	*p;
	ER	er;
	TS_UUID	who;

	if ( pty_mtxid <= 0 ) {
		return EX_NOENT;
	}
	er = dv_which(u, &kind, &no);
	if ( er < EX_OK ) {
		return er;
	}
	f->priv = kind;
	f->obj = NULL;
	f->mode = FS_IFCHR;
	f->dir_sect = (UD)( dv_index(u) + 1 );	/* the device file opened: its name and stat (0: ptsN) */
	switch ( kind ) {
	  case DV_MASTER:
		who = knl_ob_crd_of(ts_get_pid())->user;	/* before the lock: the object layer's lock is not taken under it */
		lock();
		p = pty_new();
		if ( p != NULL ) {
			p->masters = 1;
			p->owner = who;
		}
		unlock();
		if ( p == NULL ) return EX_NOSPC;
		pts_add(p);
		f->obj = p;
		f->ino = 0x100 + (UD)p->no;
		return EX_OK;
	  case DV_SLAVE:
		if ( no < 0 ) {
			no = knl_psx_ctty();
			if ( no < 0 ) return EX_NXIO;
		}
		lock();
		p = pty_of(no);
		if ( p == NULL || p->masters == 0 || p->hung ) {
			unlock();
			return ( p == NULL ) ? EX_NOENT : EX_IO;
		}
		p->slaves++;
		unlock();
		slave_open(p, oflags);
		f->obj = p;
		f->ino = 0x200 + (UD)p->no;
		return EX_OK;
	  default:
		f->ino = kind;
		return EX_OK;
	}
}

LOCAL ER dv_close( T_FILE *f )
{
	PTY	*p = (PTY *)f->obj;
	SIGOUT	so;
	INT	no = -1;
	BOOL	gone = FALSE;

	so.n = 0;
	if ( p == NULL ) {
		return EX_OK;
	}
	lock();
	if ( f->priv == DV_MASTER ) {
		p->masters--;
		if ( p->masters == 0 ) {
			p->hung = TRUE;
			(void)knl_obedge_came(&p->in_edge);	/* the end, for a reader of the slave's record */
			if ( p->pgrp > 0 ) {
				sig_add(&so, p->pgrp, TS_SIGHUP);
				sig_add(&so, p->pgrp, TS_SIGCONT);
			}
			if ( p->sid != 0 ) no = p->no;
		}
	} else {
		p->slaves--;
	}
	if ( p->masters == 0 && p->slaves == 0 ) {
		if ( p->sid != 0 ) no = p->no;
		gone = TRUE;		/* kept until its slave's object is gone too */
	}
	unlock();
	f->obj = NULL;
	pty_tell(p);
	knl_fs_wake_q(&p->wq);		/* before it may be made anew (pty_new) */
	sig_send(&so);
	if ( no >= 0 ) {
		knl_psx_tty_gone(no);
	}
	if ( gone ) {
		pts_del(p);
		lock();
		if ( p->masters == 0 && p->slaves == 0 ) p->used = FALSE;
		unlock();
	}
	return EX_OK;
}

/* random bytes, as the caller may read the random source */
LOCAL INT rnd_read( void *buf, SZ len )
{
	SZ	asz = 0;
	ID	key;
	ER	er;

	key = ob_opn_obj(&ob_uuid_random, OB_OP_READ);
	if ( key < E_OK ) {
		return EX_ACCES;
	}
	er = ob_rea_rec(key, OB_RND_DATA, 0, buf, len, &asz);
	(void)ob_cls_obj(key);
	return ( er < E_OK ) ? EX_IO : (INT)asz;
}

/* Whether the caller is to read or write its terminal: SIGTTIN/SIGTTOU to a group in the background */
LOCAL ER background( PTY *p, INT sig )
{
	ID	pg;

	if ( p->sid == 0 || knl_psx_ctty() != p->no ) {
		return EX_OK;			/* not the caller's terminal: no group to judge by */
	}
	pg = knl_psx_pgid();
	if ( pg <= 0 || p->pgrp == 0 || pg == p->pgrp ) {
		return EX_OK;
	}
	if ( knl_psx_sig_blocked(sig) ) {
		return ( sig == TS_SIGTTIN ) ? EX_IO : EX_OK;
	}
	(void)knl_psx_killpg(pg, sig);
	return EX_INTR;
}

/*
 * What the slave may read now taken, under the lock: the bytes (at most
 * len), 0 at the end (the master gone, or VEOF at the start of a line),
 * -1 when there is nothing yet
 */
LOCAL INT slave_take( PTY *p, UB *d, SZ len )
{
	INT	n, i;

	if ( p->hung ) {
		return 0;
	}
	n = readable(p);
	if ( n < 0 ) {				/* VEOF at the start of a line */
		p->lhead = ( p->lhead + 1 ) % PTY_LINES;
		p->nlines--;
		return 0;
	}
	if ( n == 0 ) {
		return -1;
	}
	if ( n > len ) n = (INT)len;
	for ( i = 0; i < n; i++ ) {
		d[i] = p->inq[p->inhead];
		p->inhead = ( p->inhead + 1 ) % PTY_INQ;
	}
	p->inlen -= n;
	if ( ( p->tio.c_lflag & T_ICANON ) != 0 ) {
		p->lines[p->lhead] -= n;
		if ( p->lines[p->lhead] == 0 ) {
			p->lhead = ( p->lhead + 1 ) % PTY_LINES;
			p->nlines--;
		}
	}
	return n;
}

LOCAL INT slave_read( T_FILE *f, PTY *p, UB *d, SZ len )
{
	UD	start = 0, now, until;
	INT	n, r;
	ER	er;
	T_FSWAITER w;
	BOOL	waiting = FALSE;

	er = background(p, TS_SIGTTIN);
	if ( er < EX_OK ) {
		return er;
	}
	(void)ts_get_mono(&start);
	for ( ;; ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		until = 0;
		lock();
		n = slave_take(p, d, len);
		if ( n >= 0 ) {
			unlock();
			if ( n > 0 ) knl_fs_wake_q(&p->wq);
			r = n;
			break;
		}
		if ( ( p->tio.c_lflag & T_ICANON ) == 0 ) {
			UINT	vmin = p->tio.c_cc[V_MIN], vtime = p->tio.c_cc[V_TIME];

			if ( vmin == 0 && vtime == 0 ) {
				unlock();
				r = 0;
				break;
			}
			if ( vmin == 0 ) {
				(void)ts_get_mono(&now);
				if ( ( now - start ) / 100000000ULL >= vtime ) {
					unlock();
					r = 0;
					break;
				}
				until = start + (UD)vtime * 100000000ULL;	/* VTIME, in tenths of a second */
			}
		}
		unlock();
		if ( ( f->oflags & FS_O_NONBLOCK ) != 0 ) {
			r = EX_AGAIN;
			break;
		}
		if ( !waiting ) {
			/* on the queue first, then looked at again */
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				r = EX_NOMEM;
				break;
			}
			(void)knl_fs_wait_add(&w, &p->wq);
			waiting = TRUE;
			continue;
		}
		if ( knl_fs_wait(&w, until) == EX_INTR ) {
			r = EX_INTR;
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return r;
}

/*
 * What the master has to read, told to whoever watches record 1 of the
 * slave's device object (ptsN) once the lock is let go: the edge was
 * marked under it when the bytes were put out (out_put)
 */
LOCAL void pty_tell( PTY *p )
{
	if ( knl_obedge_take(&p->out_edge) && p->pts_ok ) {
		knl_obdev_post(&p->pts_u, PTS_MASTER, OB_E_CHANGE, NULL);
	}
	if ( knl_obedge_take(&p->in_edge) && p->pts_ok ) {
		knl_obdev_post(&p->pts_u, PTS_SLAVE, OB_E_CHANGE, NULL);
	}
}

LOCAL INT slave_write( PTY *p, CONST UB *s, SZ len, BOOL nonblock )
{
	SZ	done = 0;
	ER	er;
	T_FSWAITER w;
	BOOL	waiting = FALSE;
	INT	r = 0;

	if ( ( p->tio.c_lflag & T_TOSTOP ) != 0 ) {
		er = background(p, TS_SIGTTOU);
		if ( er < EX_OK ) return er;
	}
	while ( done < len ) {
		INT	room;

		if ( waiting ) knl_fs_wait_arm(&w);
		lock();
		if ( p->hung ) {
			unlock();
			r = EX_IO;
			break;
		}
		room = PTY_OUTQ - p->outlen;
		if ( room >= 2 ) {
			BOOL post = ( ( p->tio.c_oflag & T_OPOST ) != 0 );

			while ( done < len && PTY_OUTQ - p->outlen >= 2 ) {
				UB	c = s[done++];

				if ( post && c == '\n' && ( p->tio.c_oflag & T_ONLCR ) != 0 ) {
					out_byte(p, '\r');
					p->column = 0;
				} else if ( post && c == '\r' && ( p->tio.c_oflag & T_OCRNL ) != 0 ) {
					c = '\n';
				}
				out_byte(p, c);
				if ( c == '\r' || c == '\n' ) p->column = 0;
				else if ( c >= 0x20 && ( c < 0x80 || ( c & 0xC0 ) == 0xC0 ) ) p->column++;
			}
			(void)dt_gettime(&p->mtime);
			unlock();
			pty_tell(p);
			knl_fs_wake_q(&p->wq);
			continue;
		}
		unlock();
		if ( nonblock ) {
			r = EX_AGAIN;
			break;
		}
		if ( !waiting ) {
			/* on the queue first, then looked at again */
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				r = EX_NOMEM;
				break;
			}
			(void)knl_fs_wait_add(&w, &p->wq);
			waiting = TRUE;
			continue;
		}
		if ( knl_fs_wait(&w, 0) == EX_INTR ) {
			r = EX_INTR;
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return ( done > 0 || r == 0 ) ? (INT)done : r;
}

LOCAL INT master_read( PTY *p, UB *d, SZ len, BOOL nonblock )
{
	INT	n, i, r;
	T_FSWAITER w;
	BOOL	waiting = FALSE;

	for ( ;; ) {
		if ( waiting ) knl_fs_wait_arm(&w);
		lock();
		if ( p->outlen > 0 ) {
			n = ( len < p->outlen ) ? (INT)len : p->outlen;
			for ( i = 0; i < n; i++ ) {
				d[i] = p->outq[p->outhead];
				p->outhead = ( p->outhead + 1 ) % PTY_OUTQ;
			}
			p->outlen -= n;
			unlock();
			knl_fs_wake_q(&p->wq);
			r = n;
			break;
		}
		if ( nonblock ) {
			knl_obedge_arm(&p->out_edge);	/* nothing to read: told of what comes next */
			unlock();
			r = EX_AGAIN;
			break;
		}
		unlock();
		if ( !waiting ) {
			/* on the queue first, then looked at again */
			if ( knl_fs_wait_begin(&w) < E_OK ) {
				r = EX_NOMEM;
				break;
			}
			(void)knl_fs_wait_add(&w, &p->wq);
			waiting = TRUE;
			continue;
		}
		if ( knl_fs_wait(&w, 0) == EX_INTR ) {
			r = EX_INTR;
			break;
		}
	}
	if ( waiting ) knl_fs_wait_end(&w);
	return r;
}

LOCAL INT master_write( PTY *p, CONST UB *s, SZ len )
{
	SIGOUT	so;
	SZ	i;

	so.n = 0;
	lock();
	for ( i = 0; i < len; i++ ) {
		input_byte(p, s[i], &so);
	}
	if ( readable(p) != 0 ) {
		(void)knl_obedge_came(&p->in_edge);	/* told once the lock is let go (pty_tell) */
	}
	unlock();
	pty_tell(p);
	knl_fs_wake_q(&p->wq);
	sig_send(&so);
	return (INT)len;
}

LOCAL INT dv_read( T_FILE *f, void *buf, SZ len )
{
	UB	*d = (UB *)buf;
	SZ	i;

	switch ( f->priv ) {
	  case DV_NULL:		return 0;
	  case DV_ZERO:
	  case DV_FULL:
		for ( i = 0; i < len; i++ ) d[i] = 0;
		return (INT)len;
	  case DV_RANDOM:	return rnd_read(buf, len);
	  case DV_MASTER:	return master_read((PTY *)f->obj, d, len, ( f->oflags & FS_O_NONBLOCK ) != 0);
	  case DV_SLAVE:	return slave_read(f, (PTY *)f->obj, d, len);
	  default:		return EX_ISDIR;
	}
}

LOCAL INT dv_write( T_FILE *f, CONST void *buf, SZ len )
{
	switch ( f->priv ) {
	  case DV_NULL:
	  case DV_ZERO:
	  case DV_RANDOM:	return (INT)len;
	  case DV_FULL:		return EX_NOSPC;
	  case DV_MASTER:	return master_write((PTY *)f->obj, (CONST UB *)buf, len);
	  case DV_SLAVE:	return slave_write((PTY *)f->obj, (CONST UB *)buf, len, ( f->oflags & FS_O_NONBLOCK ) != 0);
	  default:		return EX_ISDIR;
	}
}

/*
 * Reading and writing at an offset (pread, pwrite): the devices whose
 * bytes do not depend on where they are read (null, zero, full, random)
 * take it as a read or write; a terminal has no offset (ESPIPE).
 */
LOCAL INT dv_prwv( T_FILE *f, CONST T_FSIOV *iov, INT cnt, BOOL wr )
{
	SZ	total = 0;
	INT	i, r = 0;

	if ( f->priv != DV_NULL && f->priv != DV_ZERO && f->priv != DV_FULL && f->priv != DV_RANDOM ) {
		return EX_SPIPE;
	}
	for ( i = 0; i < cnt; i++ ) {
		if ( iov[i].len == 0 ) continue;
		r = wr ? dv_write(f, iov[i].base, iov[i].len) : dv_read(f, iov[i].base, iov[i].len);
		if ( r < 0 ) break;
		total += r;
		if ( r < iov[i].len ) break;
	}
	return ( total > 0 || r >= 0 ) ? (INT)total : r;
}

LOCAL INT dv_preadv( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off )	{ return dv_prwv(f, iov, cnt, FALSE); }
LOCAL INT dv_pwritev( T_FILE *f, CONST T_FSIOV *iov, INT cnt, UD off )	{ return dv_prwv(f, iov, cnt, TRUE); }

/*
 * Under the lock: wait until the master has taken what was written
 * (tcdrain, TCSETSW), or the master is gone. The lock is let go while
 * it waits, and held again when it returns.
 */
LOCAL ER out_drain( PTY *p )
{
	T_FSWAITER w;
	ER	er = EX_OK;

	if ( p->outlen == 0 || p->hung ) {
		return EX_OK;
	}
	unlock();
	if ( knl_fs_wait_begin(&w) < E_OK ) {
		lock();
		return EX_NOMEM;
	}
	(void)knl_fs_wait_add(&w, &p->wq);
	for ( ;; ) {
		knl_fs_wait_arm(&w);
		lock();
		if ( p->outlen == 0 || p->hung ) break;
		unlock();
		if ( knl_fs_wait(&w, 0) == EX_INTR ) {
			lock();
			er = EX_INTR;
			break;
		}
	}
	knl_fs_wait_end(&w);
	return er;
}

LOCAL ER dv_ioctl( T_FILE *f, UINT cmd, void *arg )
{
	PTY	*p = (PTY *)f->obj;
	SIGOUT	so;
	ER	er = EX_OK;
	INT	v;

	so.n = 0;
	if ( p == NULL ) {
		return EX_NOTTY;
	}
	lock();
	switch ( cmd ) {
	  case FS_IOC_ISTTY:
		break;
	  case FS_IOC_TCGETS:
		*(T_FSTERMIOS *)arg = p->tio;
		break;
	  case FS_IOC_TCSETSF:
	  case FS_IOC_TCSETSW:
		er = out_drain(p);		/* once what was written has been taken (unlocks while it waits) */
		if ( er < EX_OK ) break;
		if ( cmd == FS_IOC_TCSETSF ) in_flush(p);
		/* FALLTHROUGH */
	  case FS_IOC_TCSETS:
		tio_set(p, (CONST T_FSTERMIOS *)arg);
		if ( readable(p) != 0 ) {
			(void)knl_obedge_came(&p->in_edge);	/* a line being edited readable now */
		}
		break;
	  case FS_IOC_GWINSZ:
		*(T_FSWINSZ *)arg = p->ws;
		break;
	  case FS_IOC_SWINSZ:
		{
			CONST T_FSWINSZ *w = (CONST T_FSWINSZ *)arg;

			if ( w->ws_row != p->ws.ws_row || w->ws_col != p->ws.ws_col ) {
				sig_add(&so, p->pgrp, TS_SIGWINCH);
			}
			p->ws = *w;
		}
		break;
	  case FS_IOC_GPGRP:
		*(INT *)arg = ( p->pgrp > 0 ) ? (INT)p->pgrp : 0;
		break;
	  case FS_IOC_GSID:
		*(INT *)arg = (INT)p->sid;
		if ( p->sid == 0 ) er = EX_NOTTY;
		break;
	  case FS_IOC_SPGRP:
		v = *(CONST INT *)arg;
		if ( f->priv == DV_SLAVE && ( p->sid == 0 || p->sid != knl_psx_sid() ) ) {
			er = EX_NOTTY;
		} else if ( v <= 0 || ( p->sid != 0 && !knl_psx_pg_in_sid((ID)v, p->sid) ) ) {
			er = EX_PERM;
		} else {
			p->pgrp = (ID)v;
		}
		break;
	  case FS_IOC_SCTTY:
		if ( p->sid != 0 && p->sid != knl_psx_sid() ) {
			er = EX_PERM;
		} else if ( knl_psx_sid() != ts_get_pid() ) {
			er = EX_PERM;
		} else {
			unlock();
			er = knl_psx_set_ctty(p->no);
			lock();
			if ( er >= E_OK ) {
				p->sid = knl_psx_sid();
				p->pgrp = knl_psx_pgid();
				er = EX_OK;
			} else {
				er = EX_PERM;
			}
		}
		break;
	  case FS_IOC_NOTTY:
		if ( p->sid != 0 && p->sid == knl_psx_sid() ) {
			v = p->no;
			p->sid = 0;
			p->pgrp = 0;
			unlock();
			knl_psx_tty_gone(v);
			lock();
		}
		break;
	  case FS_IOC_GPTN:
		/* the master's request: a slave is not asked which it is (ENOTTY, as Linux) */
		if ( f->priv != DV_MASTER ) {
			er = EX_NOTTY;
		} else {
			*(INT *)arg = p->no;
		}
		break;
	  case FS_IOC_NREAD:
		v = ( f->priv == DV_MASTER ) ? p->outlen : readable(p);
		*(INT *)arg = ( v < 0 ) ? 0 : v;
		break;
	  case FS_IOC_FLUSH:
		v = *(CONST INT *)arg;
		if ( v == 0 || v == 2 ) in_flush(p);
		if ( v == 1 || v == 2 ) p->outhead = p->outlen = 0;
		break;
	  case FS_IOC_DRAIN:
		er = out_drain(p);
		break;
	  case FS_IOC_SPTLCK:
		/* the master's request; a slave is never locked: opened once ptmx gave its number */
		if ( f->priv != DV_MASTER ) er = EX_NOTTY;
		break;
	  default:
		er = EX_NOTTY;
		break;
	}
	unlock();
	pty_tell(p);
	knl_fs_wake_q(&p->wq);
	sig_send(&so);
	return er;
}

LOCAL UINT dv_poll( T_FILE *f, UINT events )
{
	PTY	*p = (PTY *)f->obj;
	UINT	r = 0;

	(void)events;
	switch ( f->priv ) {
	  case DV_MASTER:
		lock();
		if ( p->outlen > 0 ) r |= FS_POLL_IN;
		r |= FS_POLL_OUT;
		unlock();
		return r;
	  case DV_SLAVE:
		lock();
		if ( p->hung ) {
			r = FS_POLL_IN | FS_POLL_HUP;
		} else {
			if ( readable(p) != 0 ) r |= FS_POLL_IN;
			if ( PTY_OUTQ - p->outlen >= 256 ) r |= FS_POLL_OUT;
		}
		unlock();
		return r;
	  default:
		return FS_POLL_IN | FS_POLL_OUT;
	}
}

/* A waiter of fs_poll put on the terminal's queue; the other files of /dev never wait */
LOCAL void dv_pollwait( T_FILE *f, UINT events, struct fs_waiter *w )
{
	PTY	*p = (PTY *)f->obj;

	(void)events;
	if ( p != NULL && ( f->priv == DV_MASTER || f->priv == DV_SLAVE ) ) {
		(void)knl_fs_wait_add(w, &p->wq);
	}
}

LOCAL void st_of( UINT kind, INT no, T_FSXSTAT *st )
{
	st->st.mode = ( kind == DV_DIR || kind == DV_PTSDIR ) ? ( FS_IFDIR | 0755 ) : ( FS_IFCHR | 0666 );
	if ( kind == DV_SLAVE ) st->st.mode = FS_IFCHR | 0620;
	st->st.size = 0;
	st->st.mtime = (UD)dev_mtime;
	st->st.ino = ( kind == DV_SLAVE && no >= 0 ) ? 0x200 + (UD)no : kind;
	st->rdev = ( kind == DV_SLAVE && no >= 0 ) ? 0x500 + (UINT)no : kind;
}

/*
 * What stat tells of the device file u beyond what its object tells (the
 * mode and owner are the object's protection): its number, the device's
 * number, the size (0) and the time of the last change. The same for a path (stat) and
 * for a descriptor opened by that path (fstat), as on Linux; a master
 * opened through ptmx is the file ptmx. FALSE when u is not a device of
 * this file.
 */
EXPORT BOOL knl_ttydev_st( CONST TS_UUID *u, T_FSXSTAT *st )
{
	T_FSXSTAT x;
	UINT	kind;
	INT	no;
	PTY	*p;

	if ( pty_mtxid <= 0 ) return FALSE;
	knl_memset(&x, 0, sizeof(x));
	lock();
	if ( dv_which(u, &kind, &no) < EX_OK ) {
		unlock();
		return FALSE;
	}
	st_of(kind, no, &x);
	p = ( kind == DV_SLAVE && no >= 0 ) ? pty_of(no) : NULL;
	if ( p != NULL ) x.st.mtime = (UD)p->mtime;
	unlock();
	st->st.ino = x.st.ino;
	st->st.size = 0;
	st->st.mtime = x.st.mtime;
	st->rdev = x.rdev;
	return TRUE;
}

/* The device object an open file of this file was opened by: FALSE once a ptsN has gone */
EXPORT BOOL knl_ttydev_uuid( T_FILE *f, TS_UUID *u )
{
	PTY	*p = (PTY *)f->obj;
	BOOL	ok = FALSE;

	if ( f->dir_sect >= 1 && f->dir_sect <= (UD)DV_NOBJS ) {
		*u = dv_objs[f->dir_sect - 1].u;
		return TRUE;
	}
	if ( p == NULL || pty_mtxid <= 0 ) return FALSE;
	lock();
	if ( p->pts_ok ) {
		*u = p->pts_u;
		ok = TRUE;
	}
	unlock();
	return ok;
}

/*
 * The path that names the device file an open file was opened by:
 * "/dev/null", "/dev/ptmx" for a master, "/dev/ptsN" for a slave opened
 * by its own name, "/dev/tty" for one opened as the caller's terminal.
 */
EXPORT ER knl_ttydev_name_of( T_FILE *f, char *path, INT max )
{
	UB	name[PTS_NAME_MAX];
	CONST char *nm;
	PTY	*p = (PTY *)f->obj;
	INT	n, k;

	if ( f->dir_sect >= 1 && f->dir_sect <= (UD)DV_NOBJS ) {
		nm = dv_objs[f->dir_sect - 1].name;
	} else if ( p != NULL && f->priv == DV_SLAVE ) {
		pts_name(p->no, name);
		nm = (CONST char *)name;
	} else {
		return EX_NOTSUP;
	}
	for ( k = 0; nm[k] != 0; k++ ) ;
	if ( 5 + k >= max ) return EX_NAMETOOLONG;
	knl_memcpy(path, "/dev/", 5);
	for ( n = 0; n <= k; n++ ) path[5 + n] = nm[n];
	return EX_OK;
}

LOCAL ER dv_fxstat( T_FILE *f, T_FSXSTAT *st )
{
	PTY	*p = (PTY *)f->obj;
	TS_UUID	u;

	st_of((UINT)f->priv, ( p != NULL && f->dir_sect == 0 ) ? p->no : -1, st);
	if ( p != NULL ) st->st.mtime = (UD)p->mtime;
	/* the numbers of the device file it was opened by, as stat of its path gives them */
	if ( knl_ttydev_uuid(f, &u) ) (void)knl_ttydev_st(&u, st);
	return EX_OK;
}

EXPORT CONST T_FIMP knl_fimp_ttydev = {
	.name     = "ttydev",
	.close    = dv_close,
	.read     = dv_read,
	.write    = dv_write,
	.preadv   = dv_preadv,
	.pwritev  = dv_pwritev,
	.fxstat   = dv_fxstat,
	.ioctl    = dv_ioctl,
	.poll     = dv_poll,
	.pollwait = dv_pollwait,
};
