/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dp_int.h
 *	What the files of the drawing layer give one another. The file that
 *	defines each reads this header too, so that a declaration that
 *	differs from its definition does not compile.
 */

#ifndef __DP_INT_H__
#define __DP_INT_H__

#include <ts/dp.h>

/* dp.c: a shape handed on whole when the environment records */
IMPORT BOOL knl_dp_rec_draw( INT gid, CONST T_DPRECOP *op, CONST T_DPPAT *pat );

#endif /* __DP_INT_H__ */
