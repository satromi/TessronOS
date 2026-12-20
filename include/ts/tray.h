/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tray.h
 *	The tray: what is taken from one place until it is put into another
 *	(design 18.16)
 *
 *	What is put in the tray goes in as a set: a name, the time, and one
 *	or more tray records -- an xmlTAD fragment, a picture, a record of a
 *	real object as it is. Sets are kept in levels, the newest at level
 *	1; the oldest falls off below the last level kept (TRAY_LEVELS in
 *	the user's settings, 10 when it is not set). The level in hand is
 *	the one copying and moving from the tray take; it is level 1 after
 *	something is put in, and any level can be chosen instead. Level 0
 *	is a place of its own for a set a program puts down and picks up
 *	again without it going into the levels.
 *
 *	Each session has a tray of its own (design 8.7.8), a real object in
 *	memory: a user's owned by the session's owner and read and written
 *	by them alone (rw-------), the system's session's of the fixed UUID
 *	SYSDEF_TRAY. Record 0 lists the levels in words, and each set is one
 *	record of its own. What goes in is copied in, what comes out is
 *	copied out. The calls work on the tray of the caller's session: for
 *	a task of the kernel, the session it works for.
 *
 *	A process makes the same calls (lib/libts): they are done for it by
 *	a task of the kernel's, which holds every tray's key.
 */

#ifndef __TS_TRAY_H__
#define __TS_TRAY_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <ts/uuid.h>

/*
 * The sizes of the first form of tr_get_sts (T_TRSTS), kept for the
 * programs made for it: it shows the first TR_LEVELS levels and the
 * first TR_NAME_MAX - 1 bytes of each name (cut where a character
 * ends). The tray itself has neither bound: tr_get_stsv shows every
 * level and the names whole. A set holds as many tray records as are
 * put in it: they are read until tr_ref_rec answers E_NOEXS.
 */
#define TR_LEVELS	10
#define TR_NAME_MAX	64
#define TR_LEVELS_DEFAULT	10	/* levels kept when the settings name none */

/* Which set: a level from 1, the place of its own, or the one in hand */
#define TR_PUT		0
#define TR_HAND		( -1 )

/* What a tray record holds */
#define TR_TAD		1		/* an xmlTAD fragment: text, figures, <link>s */
#define TR_PNG		2		/* a picture, PNG */
#define TR_REC		3		/* a record of a real object, as it is */

/* A tray record going in */
typedef struct {
	UINT	kind;			/* TR_* */
	UINT	rt, sub;		/* TR_REC: the record's type and subtype */
	CONST void *data;
	SZ	size;
} T_TRREC;

/* A tray record in a set */
typedef struct {
	UINT	kind;
	UINT	rt, sub;
	SZ	size;
} T_TRINF;

/* A set */
typedef struct {
	INT	nrec;			/* 0: nothing there */
	D	time;			/* when it went in, TS_TIME */
	UINT	kinds;			/* ( 1 << TR_* ) of each kind it holds */
	UB	name[TR_NAME_MAX];
} T_TRSET;

typedef struct {
	INT	nlevel;			/* levels that hold a set */
	INT	hand;			/* the level in hand, 0 when the tray is empty */
	T_TRSET	set[TR_LEVELS + 1];	/* [TR_PUT], then levels 1..TR_LEVELS */
} T_TRSTS;

/* A set put in at level 1; the others move down one. It becomes the one in hand */
IMPORT ER  tr_psh_dat( CONST T_TRREC *recs, INT n, CONST UB *name );

/* Records added to the set in hand, so that several takings make one set */
IMPORT ER  tr_add_dat( CONST T_TRREC *recs, INT n );

/* A set put down in the place of its own; n of 0 empties it */
IMPORT ER  tr_set_dat( CONST T_TRREC *recs, INT n );

IMPORT ER  tr_get_sts( T_TRSTS *sts );

/*
 * The tray whole: every level and the names as long as they are. The
 * sets come after the head, [TR_PUT] then the levels 1..nlevel, and the
 * names after the sets, each with its terminator, at 'name' bytes from
 * the start of the T_TRSTSV (TR_STSV_NAME). tr_get_stsv answers the
 * bytes the whole takes; when 'size' is less, only the head (nlevel,
 * hand, levels, size) is written, when there is room for it, so that
 * the caller asks again with room for all. A set put in between the two
 * calls makes the second answer more than the room again.
 */
typedef struct {
	INT	nrec;			/* 0: nothing there */
	D	time;			/* when it went in, TS_TIME */
	UINT	kinds;			/* ( 1 << TR_* ) of each kind it holds */
	INT	name;			/* where its name is, from the start of the T_TRSTSV */
	INT	namelen;		/* bytes of the name, without the terminator */
} T_TRSETV;

typedef struct {
	INT	nlevel;			/* levels that hold a set */
	INT	hand;			/* the level in hand, 0 when the tray is empty */
	INT	levels;			/* levels kept: the oldest falls off below it */
	INT	size;			/* bytes of the whole */
	T_TRSETV set[1];		/* nlevel + 1 of them: [TR_PUT], then the levels */
} T_TRSTSV;

#define TR_STSV_HEAD		( (SZ)sizeof(T_TRSTSV) - (SZ)sizeof(T_TRSETV) )
#define TR_STSV_NAME(s, i)	( (CONST UB *)(s) + (s)->set[i].name )

IMPORT ER  tr_get_stsv( T_TRSTSV *sts, SZ size );

/* One tray record of a set: what it is, and its bytes */
IMPORT ER  tr_ref_rec( INT level, INT rec, T_TRINF *inf );
IMPORT ER  tr_rea_rec( INT level, INT rec, void *buf, SZ size, SZ *p_asize );

IMPORT ER  tr_sel_dat( INT level );		/* the level in hand */
IMPORT ER  tr_mov_dat( INT level, INT to );	/* a set moved to another level */
IMPORT ER  tr_del_dat( INT level );		/* a set taken out */
IMPORT ER  tr_clr_tra( void );			/* everything taken out */

/*
 * The kernel's side of the sessions' trays (outer_kernel/wm/tray.c).
 * knl_tray_ses_made: the tray of session sid made, as the session is
 * (outside the object layer's lock). knl_tray_ses_gone: that tray
 * closed, its object deleted and its memory given back, as the session
 * leaves the table (outside the object layer's lock; in a process's
 * context the tray's own task does it). knl_tray_uuid: the UUID of the
 * tray of sid, E_NOEXS while there is none.
 */
IMPORT ER   knl_tray_ses_made( ID sid );
IMPORT void knl_tray_ses_gone( ID sid );
IMPORT ER   knl_tray_uuid( ID sid, TS_UUID *p_uuid );

#ifdef __cplusplus
}
#endif

#endif /* __TS_TRAY_H__ */
