/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_shc.h
 *	What the tests of content objects share (tests/ktest/ktest_shc.c,
 *	ktest_shcfig.c, ktest_shcdoc.c; design 10.11.3)
 *
 *	kt_shc_prog	a program object of /boot/SHCPROG.ELF whose
 *			tessronos.program says said ("\"peek\":true,
 *			\"peekAnswer\":1" lets it read other programs'
 *			windows without asking; "\"kind\":\"app\"" does not)
 *	kt_shc_ask	that program run on window win: rq given it, and
 *			once it watches the content, between(arg) called
 *			(NULL none) for the test to change the content;
 *			what it found in *out. The program's exit code, or
 *			-1000 when it did not get ready, -2000 when it did
 *			not end, in tmo ms each
 *	kt_shc_prog_del	the program object let go
 */

#ifndef _KTEST_SHC_H_
#define _KTEST_SHC_H_

#include <ts/shc.h>
#include "../uprog/shcprog.h"

#define KT_SHCPROG	"/boot/SHCPROG.ELF"

IMPORT ER   kt_shc_prog( CONST char *said, TS_UUID *prog );
IMPORT void kt_shc_prog_del( CONST TS_UUID *prog );
IMPORT INT  kt_shc_ask( CONST TS_UUID *prog, CONST TS_UUID *win, CONST T_SHPREQ *rq,
			T_SHPOUT *out, void (*between)( void *arg ), void *arg, TMO tmo );

IMPORT void ktest_shcfig( void );	/* ktest_shcfig.c: 基本図形編集 */
IMPORT void ktest_shcdoc( void );	/* ktest_shcdoc.c: 基本文章編集 */

#endif /* _KTEST_SHC_H_ */
