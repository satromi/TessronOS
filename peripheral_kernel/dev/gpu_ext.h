/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	gpu_ext.h
 *	What the GPU's calls (gpu_svc.c) give the peripheral kernel, besides
 *	ts/gpu.h
 */

#ifndef __GPU_EXT_H__
#define __GPU_EXT_H__

#include <ts/svc.h>
#include <ts/gpuapp.h>

/* The pages of the buffers a process holds, and how many buffers */
IMPORT UD   knl_gpu_prc_pages( ID pid, INT *p_bos );

/* gp_ (class 10) */
IMPORT const FP	knl_gp_svc_tbl[TSN_GP_MAX + 1];

/*
 * The GPU's device object ("gpu0", gpu_obj.c): the common layer tells
 * it that a backend came or went, and a backend may give the lines it
 * adds to record OB_GP_STATE (device/devhook.h, knl_dev_gpu_told and
 * knl_dev_gpu_detail)
 */
IMPORT void	knl_gpu_obj_told( void );
IMPORT void	knl_gpu_obj_detail( CONST UB *text, INT len );

/*
 * gpu_svc.c: a BO of a context by its handle, given a name; a BO taken
 * into a context (gpu_obj.c)
 */
IMPORT T_GPUBO	*knl_gpu_bo_named( INT ctx, UINT handle, INT name );
IMPORT ER	knl_gpu_bo_import( INT ctx, T_GPUBO *bo, T_GPBO *out );

#endif /* __GPU_EXT_H__ */
