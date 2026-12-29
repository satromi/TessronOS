/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	disp_hold.h
 *	The hold on the screen, as the screen driver (disp.c) tells it
 */

#ifndef __DISP_HOLD_H__
#define __DISP_HOLD_H__

/* How many holds there are now; the task that took the first of them, and how many ms ago */
IMPORT INT  knl_disp_hold_note( ID *p_tsk, UW *p_ms );

#endif /* __DISP_HOLD_H__ */
