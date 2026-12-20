/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sr_say.h
 *	画面読み上げ: the words said of a window and of a part
 *	(docs/design/11-desktop.md 11.34.2). Nothing here calls the
 *	system, so the kernel's test links sr_say.c as well.
 */

#ifndef __SR_SAY_H__
#define __SR_SAY_H__

#include <tk/typedef.h>

/* A part as it was read: its words, its kind (WM_PT_KIND), what it holds */
typedef struct {
	char	label[256];
	INT	kind;
	INT	value;			/* a switch, a selector (1 up), a volume, a tag */
	char	text[512];		/* a box's letters */
	char	names[1024];		/* a selector's names, each ending in a nought */
	INT	nnames;			/* bytes of them */
} SR_PART;

/* Whether what the part holds is letters (record OB_WR_STATE as text) */
IMPORT BOOL sr_kind_text( INT kind );
/* Whether it has names to choose from (record OB_WR_KIND) */
IMPORT BOOL sr_kind_names( INT kind );

/*
 * What is said of a part given the keys (focus), changed (a button
 * pushed is a change), or let go (released, never said: its change said
 * it): FALSE when nothing is said of it -- words alone, a line. The
 * letters of a secret box are never said.
 */
IMPORT BOOL sr_say_part( CONST SR_PART *p, BOOL focus, BOOL released, char *out, INT max );

/* What is said of a window given the keys: the object it shows, and its title when that says more */
IMPORT void sr_say_window( CONST char *title, CONST char *shown, char *out, INT max );

#endif /* __SR_SAY_H__ */
