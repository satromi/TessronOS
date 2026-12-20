/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fc.h
 *	文字種の変換: a function of 〈機能〉 (docs/design/11-desktop.md
 *	11.34.4). fc_conv.c holds what reads the content and asks for its
 *	changes, the same in the program and in the kernel's test (ktest
 *	group fncv); fc_main.c is the program.
 */

#ifndef __FC_H__
#define __FC_H__

#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/shc.h>
#include <ts/tvfunc.h>

#define FC_CODE_ZEN2HAN	"zen2han"	/* 全角英数を半角に */
#define FC_CODE_COUNT	"count"		/* 文字数を数える */

/*
 * The full-width letters and digits (U+FF10-FF19, FF21-FF3A, FF41-FF5A)
 * of the xmlTAD of one element (in, len bytes) made half-width, in the
 * element's text alone (what is between its tags: not a tag's name or
 * attribute), from the from-th character of the text to the to-th (to
 * 0: to its end), the characters counted as T_SHCHEAD.selfrom counts
 * them. A link is one character and is left as it is, what it holds
 * too: its name is no letter of the text to change. out has room for
 * len bytes (it is never longer). How many were changed; *p_olen the
 * bytes of out.
 */
IMPORT INT fc_zen2han( CONST UB *in, SZ len, UW from, UW to, UB *out, SZ *p_olen );

/*
 * The characters of the text of xmlTAD (in, len bytes), the newlines not
 * counted, and for each link the letters of the name it shows
 * (tf_link_name): a link is not changed by 全角英数を半角に but is
 * counted
 */
IMPORT INT fc_count( CONST UB *in, SZ len );

/* How far the change has come: FALSE asks it to stop (E_ABORT) */
typedef BOOL (*FC_STEP)( void *arg, INT done, INT total );

/*
 * 全角英数を半角に on the document rd: each element selected, in the
 * range of characters the header says (selfrom of the first, selto of
 * the last), replaced through the queue rq (SHC_Q_REPLACE, SHC_QF_ELEM
 * under the serial read). An element changed meanwhile (E_CTX) is read
 * again and asked again. *p_changed: the characters changed. E_OK;
 * E_NOSPT not a document, E_OBJ nothing selected, E_ABORT stopped, or
 * what the program answered.
 */
IMPORT ER  fc_convert( T_SHCRD *rd, T_SHCRQ *rq, FC_STEP step, void *arg, INT *p_changed );
/*
 * The same on every paragraph (or cell) of the content whole: a real
 * object a window shows, the call's object (OB_FN_T_OBJS). Nothing need
 * be selected.
 */
IMPORT ER  fc_convert_all( T_SHCRD *rd, T_SHCRQ *rq, FC_STEP step, void *arg, INT *p_changed );

/* The characters of the whole content rd (文字数を数える): how many, or an error */
IMPORT INT fc_count_all( T_SHCRD *rd );
/*
 * The characters selected in rd: in a document from selfrom of the first
 * paragraph selected to selto of the last, in a figure or a sheet the
 * elements selected whole; a link among them counted by its name
 */
IMPORT INT fc_count_sel( T_SHCRD *rd );

/*
 * The real objects of a call of OB_FN_T_OBJS (f->obj, the keys the
 * desktop gave). fc_convert_objs changes those that hold a document or
 * a sheet: one a window shows through that window's queue
 * (fc_convert_all), one no window shows by its record 0 written anew
 * (tf_obj_write), the text outside the tags changed. *p_changed the
 * characters changed in all, and each object's in changed[] when it is
 * given (f->nobj of them, -1 one passed over or not changed for an
 * error). fc_count_obj counts object i whole.
 */
IMPORT ER  fc_convert_objs( TV_FUNC *f, FC_STEP step, void *arg, INT *p_changed, INT *changed );
IMPORT INT fc_count_obj( TV_FUNC *f, INT i );

#endif /* __FC_H__ */
