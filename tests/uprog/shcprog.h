/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	shcprog.h
 *	What the tests and tests/uprog/shcprog.c (/boot/SHCPROG.ELF) say to
 *	each other: another process reading a window's content object
 *	(ts/shc.h, design 10.11.3)
 *
 *	The test makes a memory object of two records and starts the
 *	program with the window's UUID and that object's (T_SHPARG). The
 *	program reads record 0 (T_SHPREQ), opens the window's content
 *	object, watches its header and says it is ready (T_SHPOUT.ready in
 *	record 1); waits for as many notices as it was asked to, noting
 *	the serial each one's header had; then makes the queries and reads
 *	an element's xmlTAD, writes record 1 whole and ends with 0 (or the
 *	number of the step that went wrong).
 *
 *	With requests (nreq, design 10.11.3, ts/shc.h SHC_Q_*), the program
 *	opens the queue of requests too before it says it is ready. Once
 *	the notices are seen (and with wait_end, once the program let the
 *	content go), it sends each request and waits for its answer,
 *	noting it and the header's serial and asker after it. With rawq it
 *	first opens that queue by its UUID, to write and to read, and notes
 *	what each answered.
 */

#ifndef __SHCPROG_H__
#define __SHCPROG_H__

#include <ts/shc.h>

#define SHP_MAXQ	16
#define SHP_MAXID	32
#define SHP_SEEN	16
#define SHP_TEXT	8192
#define SHP_NOTEXT	0xFFFFFFFFU	/* T_SHPREQ.text_id: no xmlTAD read */
#define SHP_MAXR	12
#define SHP_RDATA	240

/* T_SHPR.flags */
#define SHP_F_SER_NOW	0x0001		/* the serial the header has now (SHC_QF_SERIAL) */
#define SHP_F_SER_OLD	0x0002		/* one before it: the content changed since */
#define SHP_F_ID_ANS	0x0004		/* id is the number of an earlier request: the element it made */
#define SHP_F_ELEM	0x0008		/* SHC_QF_ELEM, not SHC_QF_SERIAL: the element alone looked at */
#define SHP_F_SER_FIRST	0x0010		/* the serial the header had before the first request */

typedef struct {
	UINT	op;			/* SHC_Q_* */
	UINT	flags;			/* SHP_F_* */
	UW	id;
	UW	value;
	UINT	len;
	UB	data[SHP_RDATA];
} T_SHPR;

typedef struct {
	TS_UUID	win;			/* the window whose content is read */
	TS_UUID	io;			/* the object of T_SHPREQ and T_SHPOUT */
} T_SHPARG;

typedef struct {
	UINT	mode;			/* SHC_A_* as shc_find takes it */
	T_SHCKEY key;
} T_SHPQ;

typedef struct {
	UINT	nq;
	UINT	watch;			/* notices on SHC_R_HEAD to wait for first */
	UINT	tmo;			/* ms to wait for each */
	UW	text_id;		/* the element whose xmlTAD is read; 0 the document; SHP_NOTEXT none */
	T_SHPQ	q[SHP_MAXQ];
	UINT	nreq;			/* requests made, after the notices */
	UINT	wait_end;		/* 1: only once shc_snap says E_NOEXS (the content let go) */
	TS_UUID	rawq;			/* opened as it is when not zero */
	T_SHPR	r[SHP_MAXR];
} T_SHPREQ;

typedef struct {
	UW	ready;			/* 1: watching, the test may change the content */
	ER	open;			/* shc_open */
	ER	notice;			/* ob_ntf_evt on the header */
	ER	snap;			/* shc_snap after the notices */
	T_SHCHEAD head;
	UINT	nseen;
	UW	seen[SHP_SEEN];		/* the header's serial after each notice */
	UINT	seen_what[SHP_SEEN];	/* and what it said had changed */
	INT	n[SHP_MAXQ];		/* shc_find: how many */
	UW	id[SHP_MAXQ][SHP_MAXID];
	ER	text;			/* shc_text */
	SZ	textlen;
	UB	text_buf[SHP_TEXT];
	ID	pid;			/* the program's own */
	ER	rqopen;			/* shc_req_open */
	ER	raw_w, raw_r;		/* rawq opened to write, to read */
	ER	ended;			/* with wait_end: shc_snap's answer once waited */
	T_SHCANS ans[SHP_MAXR];		/* each request's answer (er what shc_req_do answered) */
	UW	ser[SHP_MAXR];		/* the header after it: its serial */
	ID	by[SHP_MAXR];		/* and who asked for that operation */
} T_SHPOUT;

#endif /* __SHCPROG_H__ */
