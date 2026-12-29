/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	v3d_test.c
 *	Tests of the V3D on the board (docs/design/13-gpu.md 13.8.2).
 *
 *	Built with V3D=2, they run once in a task of their own after the
 *	driver has set the GPU up, and write "v3d test:" lines to the
 *	console: one line a test, then the driver's counts and a summary.
 *	Every job has a time limit and the common layer resets the GPU when
 *	a job does not end, so a test that fails lets the next one run and
 *	the system go on starting. The tests that could leave the GPU in a
 *	bad state (the overflow and the MMU fault) come last, followed by a
 *	job that shows whether the GPU recovered. Then compositing on the
 *	GPU is checked against the processor (v3d_compose.c, its lines begin
 *	"v3d compose:") and counted as one more test.
 *
 *	The jobs are the smallest frames the hardware renders: a binner
 *	list with no draws and a renderer list that clears the tile buffer
 *	to one colour (or loads it from memory) and stores every tile to a
 *	raster buffer in memory. The packets are packed by the code
 *	generated from Mesa's packet description (mesa/, MIT).
 *
 *	The address spaces of the processes (13-gpu.md 13.5) are checked
 *	here too, at start whatever V3D is (v3d_as_check, lines "v3d:
 *	address spaces"): a frame in a space of its own, a store from such a
 *	space to an address where the kernel has a BO, which must fault and
 *	leave the BO as it was, and a frame in the kernel's table after.
 *	Processes get spaces, and so the V3D, only when all three pass.
 *
 *	The texture formatting unit is checked at start too (v3d_tfu_check,
 *	lines "v3d: TFU"): three conversions laid out as Mesa lays out its
 *	textures, each compared pixel by pixel with what the processor makes
 *	of the same input. TFU jobs are offered only when all three match.
 */

#include <sys/machine.h>

#ifdef RPI5

#include "kernel.h"
#include <tk/tkernel.h>
#include <tk/smem.h>
#include <tm/tmonitor.h>
#include <sys/sysdef.h>
#include "sysdepend/sysdepend.h"
#include "tkernel/pfalloc.h"
#include "../gpudev.h"
#include "v3d.h"
#include "v3d_regs.h"

#ifndef CNF_V3D
#define CNF_V3D		0
#endif

/* The generated packing: here a GPU address is a plain 32 bit number */
#define __gen_user_data		void
#define __gen_address_type	UW
#define __gen_address_offset(a)	(*(a))
#define __gen_emit_reloc(d, a)	((void)0)
#include "mesa/v3d_packet_v71_pack.h"
#include <ts/dlog.h>

#define TEST_PRI		30		/* below everything that starts the system */
#define TEST_STKSZ		32768
#define TEST_DELAY_MS		3000		/* let the boot messages go by first */
#define JOB_TMO_US		( 3 * 1000 * 1000 )	/* the common layer resets at 2 s */

/*
 * One render target of 32 bits a pixel (RGBA8UI) and no multisampling
 * fits the colour tile buffer at the largest tile size, 64 x 64.
 */
#define TILE			64
#define LOG2_TILE_ENUM		3		/* 8 << 3 = 64 */
#define MAX_SUPERTILES		256
#define TILE_ALLOC_BLOCK	128		/* the initial block of each tile's list */
#define TILE_ALLOC_BLOCK_ENUM	1		/* 128 bytes */
#define TILE_ALLOC_MORE_ENUM	0		/* 64 byte blocks when a list grows */
#define TILE_STATE_BYTES	256		/* tile state data a tile */

/* Where the lists sit in their BO */
#define LISTS_BYTES		( 32 * 1024 )
#define BCL_AT			0
#define RCL_AT			4096
#define GTL_AT			( 12 * 1024 )	/* the generic tile list */
#define RCL_ROOM		( GTL_AT - RCL_AT )
#define GTL_ROOM		4096

/* An address the driver never hands out: accesses there fault */
#define INVALID_GPU_ADDR	0x8000U

/* ---------------------------------------------------------------- building lists */

typedef struct {
	UB	*buf;		/* built here, then copied into the BO */
	UW	room;
	UW	len;
	UW	base;		/* GPU address of buf[0] */
	BOOL	over;
} CL;

LOCAL UB *cl_space( CL *cl, UW n )
{
	UB	*p;

	if ( cl->len + n > cl->room ) {
		cl->over = TRUE;
		return NULL;
	}
	p = cl->buf + cl->len;
	cl->len += n;
	return p;
}

LOCAL UW cl_addr( CL *cl )
{
	return cl->base + cl->len;
}

/* Pack one packet with its header's defaults and the fields given */
#define EMIT(cl, pkt, ...) do { \
		struct V3D71_##pkt _v = { V3D71_##pkt##_header, __VA_ARGS__ }; \
		UB *_p = cl_space((cl), V3D71_##pkt##_length); \
		if ( _p != NULL ) V3D71_##pkt##_pack(NULL, _p, &_v); \
	} while ( 0 )

/* ---------------------------------------------------------------- the memory of BOs */

LOCAL void *bo_va( T_GPUBO *bo, UD off )
{
	return (UB *)PA2VA(knl_gpu_bo_page(bo, off >> PAGE_SHIFT)) + ( off & ( PAGE_SIZE - 1 ) );
}

/* Copy into a BO through the cache, then write the lines to memory */
LOCAL void bo_put( T_GPUBO *bo, UD off, CONST void *src, UD len )
{
	CONST UB	*s = src;

	while ( len > 0 ) {
		UD	in = off & ( PAGE_SIZE - 1 );
		UD	n = PAGE_SIZE - in;
		void	*d = bo_va(bo, off);

		if ( n > len ) n = len;
		knl_memcpy(d, s, n);
		knl_gpu_dcache_clean_inval((UBINT)d, n);
		off += n;
		s += n;
		len -= n;
	}
}

/* Forget what the cache holds of a BO, so that reads see memory */
LOCAL void bo_fresh( T_GPUBO *bo, UD off, UD len )
{
	while ( len > 0 ) {
		UD	in = off & ( PAGE_SIZE - 1 );
		UD	n = PAGE_SIZE - in;

		if ( n > len ) n = len;
		knl_gpu_dcache_clean_inval((UBINT)bo_va(bo, off), n);
		off += n;
		len -= n;
	}
}

LOCAL UW bo_word( T_GPUBO *bo, UD i )
{
	return *(volatile UW *)bo_va(bo, i * 4);
}

LOCAL void bo_set_word( T_GPUBO *bo, UD i, UW v )
{
	*(volatile UW *)bo_va(bo, i * 4) = v;
}

/*
 * The frames are built in the kernel's table, or in an address space of
 * a process's (frame_as, the check of the spaces): the BOs are then
 * entered there, and their addresses are those of that table
 */
#define AS_BOS		8
LOCAL T_GPUAS	*frame_as;
LOCAL struct {
	T_GPUBO	*bo;
	UW	va;
} as_bos[AS_BOS];

LOCAL UW bo_gpu_kernel( T_GPUBO *bo )
{
	T_GPUBOINFO	bi;

	knl_gpu_bo_ref(bo, &bi);
	return bi.offset;
}

LOCAL T_GPUBO *tbo_create( SZ size, ER *p_er )
{
	T_GPUBO	*bo;
	INT	i;
	UW	va;

	if ( frame_as == NULL ) {
		return knl_gpu_bo_create(size, 0, p_er);
	}
	bo = knl_gpu_bo_create(size, GPU_BO_NOGPU, p_er);
	if ( bo == NULL ) {
		return NULL;
	}
	for ( i = 0; i < AS_BOS && as_bos[i].bo != NULL; i++ ) ;
	if ( i == AS_BOS || ( *p_er = knl_gpu_as_bind(frame_as, bo, &va) ) < E_OK ) {
		if ( i == AS_BOS ) *p_er = E_LIMIT;
		knl_gpu_bo_put(bo);
		return NULL;
	}
	as_bos[i].bo = bo;
	as_bos[i].va = va;
	return bo;
}

LOCAL void tbo_put( T_GPUBO *bo )
{
	INT	i;

	for ( i = 0; frame_as != NULL && i < AS_BOS; i++ ) {
		if ( as_bos[i].bo == bo ) {
			knl_gpu_as_unbind(frame_as, bo, as_bos[i].va);
			as_bos[i].bo = NULL;
		}
	}
	knl_gpu_bo_put(bo);
}

LOCAL UW bo_gpu( T_GPUBO *bo )
{
	T_GPUBOINFO	bi;
	INT		i;

	for ( i = 0; frame_as != NULL && i < AS_BOS; i++ ) {
		if ( as_bos[i].bo == bo ) return as_bos[i].va;
	}
	knl_gpu_bo_ref(bo, &bi);
	return bi.offset;
}

/* ---------------------------------------------------------------- time */

LOCAL UD ticks( void )
{
	UD	v;

	Asm("isb; mrs %0, cntvct_el0" : "=r"(v) :: "memory");
	return v;
}

LOCAL UD ticks_us( UD t )
{
	UD	f;

	Asm("mrs %0, cntfrq_el0" : "=r"(f));
	return ( f == 0 ) ? 0 : t * 1000000 / f;
}

/* ---------------------------------------------------------------- one frame */

typedef struct {
	UINT	w, h;		/* pixels */
	BOOL	fill;		/* clear to 'color' (otherwise load from 'src') */
	UW	color;
	UW	src;		/* GPU address of the raster to load */
	UW	dst;		/* GPU address of the raster to store */
	BOOL	small_qms;	/* tell the binner less tile memory than it needs */
} FRAME;

typedef struct {
	T_GPUBO	*lists;
	T_GPUBO	*tile_alloc;
	T_GPUBO	*tile_state;
	T_GPUJOB job;
} FRAMEJOB;

LOCAL UB	stage[LISTS_BYTES];		/* lists are built here */

LOCAL void frame_free( FRAMEJOB *fj )
{
	if ( fj->lists != NULL ) tbo_put(fj->lists);
	if ( fj->tile_alloc != NULL ) tbo_put(fj->tile_alloc);
	if ( fj->tile_state != NULL ) tbo_put(fj->tile_state);
	fj->lists = fj->tile_alloc = fj->tile_state = NULL;
}

/*
 * The binner list, the renderer list and the generic tile list of one
 * frame, with the BOs they need. The frame is binned with no draws, so
 * each tile's list holds nothing and the renderer runs the generic
 * list once a tile.
 */
LOCAL ER frame_build( FRAMEJOB *fj, CONST FRAME *f )
{
	UINT	tx, ty, sw, sh, fsw, fsh, i, x, y, maxx, maxy;
	UW	ta_size, ts_size, lists, gtl_start, gtl_end;
	CL	bcl, rcl, gtl;
	UB	*zs;
	UW	one = 0x3F800000U;		/* 1.0f, the depth clear value */
	ER	er;

	knl_memset(fj, 0, sizeof(*fj));
	tx = ( f->w + TILE - 1 ) / TILE;
	ty = ( f->h + TILE - 1 ) / TILE;

	/* Supertiles grow until there are no more than the hardware takes */
	sw = sh = 1;
	for (;;) {
		fsw = ( tx + sw - 1 ) / sw;
		fsh = ( ty + sh - 1 ) / sh;
		if ( fsw < MAX_SUPERTILES && fsh < MAX_SUPERTILES && fsw * fsh <= MAX_SUPERTILES ) {
			break;
		}
		if ( sw < sh ) sw++; else sh++;
	}

	/* The initial blocks, rounded to 4KB, and the two 4KB chunks the binner takes first */
	ta_size = ( ( tx * ty * TILE_ALLOC_BLOCK + 4095 ) & ~4095U ) + 8192;
	ts_size = tx * ty * TILE_STATE_BYTES;

	fj->lists = tbo_create(LISTS_BYTES, &er);
	if ( fj->lists == NULL ) goto fail;
	fj->tile_alloc = tbo_create(ta_size, &er);
	if ( fj->tile_alloc == NULL ) goto fail;
	fj->tile_state = tbo_create(ts_size, &er);
	if ( fj->tile_state == NULL ) goto fail;
	lists = bo_gpu(fj->lists);

	knl_memset(stage, 0, sizeof(stage));
	bcl = (CL){ stage + BCL_AT, RCL_AT - BCL_AT, 0, lists + BCL_AT, FALSE };
	rcl = (CL){ stage + RCL_AT, RCL_ROOM, 0, lists + RCL_AT, FALSE };
	gtl = (CL){ stage + GTL_AT, GTL_ROOM, 0, lists + GTL_AT, FALSE };

	/* the binner: set up the tiles, bin nothing, flush */
	EMIT(&bcl, NUMBER_OF_LAYERS, .number_of_layers = 1);
	EMIT(&bcl, TILE_BINNING_MODE_CFG,
	     .width_in_pixels = f->w,
	     .height_in_pixels = f->h,
	     .log2_tile_width = LOG2_TILE_ENUM,
	     .log2_tile_height = LOG2_TILE_ENUM,
	     .tile_allocation_initial_block_size = TILE_ALLOC_BLOCK_ENUM,
	     .tile_allocation_block_size = TILE_ALLOC_MORE_ENUM);
	EMIT(&bcl, FLUSH_VCD_CACHE);
	EMIT(&bcl, START_TILE_BINNING);
	EMIT(&bcl, FLUSH);

	/* the renderer: the frame and its one render target */
	EMIT(&rcl, TILE_RENDERING_MODE_CFG_COMMON,
	     .early_z_disable = true,
	     .image_width_pixels = f->w,
	     .image_height_pixels = f->h,
	     .number_of_render_targets = 1,
	     .log2_tile_width = LOG2_TILE_ENUM,
	     .log2_tile_height = LOG2_TILE_ENUM,
	     .internal_depth_type = V3D_INTERNAL_TYPE_DEPTH_32F);
	EMIT(&rcl, TILE_RENDERING_MODE_CFG_RENDER_TARGET_PART1,
	     .clear_color_low_bits = f->fill ? f->color : 0,
	     .internal_bpp = V3D_INTERNAL_BPP_32,
	     .internal_type_and_clamping = V3D_RENDER_TARGET_TYPE_CLAMP_8UI_CLAMPED,
	     .stride = TILE * 1 / 2,		/* 128 bit units covering two rows */
	     .base_address = 0,
	     .render_target_number = 0);
	zs = rcl.buf + rcl.len;
	EMIT(&rcl, TILE_RENDERING_MODE_CFG_ZS_CLEAR_VALUES, .stencil_clear_value = 0);
	if ( !rcl.over ) knl_memcpy(zs + 3, &one, 4);	/* the float field, packed by hand */
	EMIT(&rcl, TILE_LIST_INITIAL_BLOCK_SIZE,
	     .use_auto_chained_tile_lists = true,
	     .size_of_first_block_in_chained_tile_lists = TILE_ALLOC_BLOCK_ENUM);
	EMIT(&rcl, MULTICORE_RENDERING_TILE_LIST_SET_BASE, .address = bo_gpu(fj->tile_alloc));
	EMIT(&rcl, MULTICORE_RENDERING_SUPERTILE_CFG,
	     .number_of_bin_tile_lists = 1,
	     .total_frame_width_in_tiles = tx,
	     .total_frame_height_in_tiles = ty,
	     .supertile_width_in_tiles = sw,
	     .supertile_height_in_tiles = sh,
	     .total_frame_width_in_supertiles = fsw,
	     .total_frame_height_in_supertiles = fsh);

	/* two dummy tiles first, the first one clearing the tile buffer */
	for ( i = 0; i < 2; i++ ) {
		EMIT(&rcl, TILE_COORDINATES, .tile_row_number = 0, .tile_column_number = 0);
		EMIT(&rcl, END_OF_LOADS);
		EMIT(&rcl, STORE_TILE_BUFFER_GENERAL, .buffer_to_store = NONE);
		if ( f->fill && i == 0 ) {
			EMIT(&rcl, CLEAR_RENDER_TARGETS);
		}
		EMIT(&rcl, END_OF_TILE_MARKER);
	}
	EMIT(&rcl, FLUSH_VCD_CACHE);

	/* what every tile does: (load,) run its binned list, store */
	gtl_start = cl_addr(&gtl);
	EMIT(&gtl, TILE_COORDINATES_IMPLICIT);
	if ( !f->fill ) {
		EMIT(&gtl, LOAD_TILE_BUFFER_GENERAL,
		     .buffer_to_load = RENDER_TARGET_0,
		     .address = f->src,
		     .input_image_format = V3D_OUTPUT_IMAGE_FORMAT_RGBA8UI,
		     .memory_format = V3D_MEMORY_FORMAT_RASTER,
		     .height_in_ub_or_stride = f->w * 4,
		     .decimate_mode = V3D_DECIMATE_MODE_SAMPLE_0);
	}
	EMIT(&gtl, END_OF_LOADS);
	EMIT(&gtl, BRANCH_TO_IMPLICIT_TILE_LIST);
	EMIT(&gtl, STORE_TILE_BUFFER_GENERAL,
	     .buffer_to_store = RENDER_TARGET_0,
	     .address = f->dst,
	     .clear_buffer_being_stored = false,
	     .output_image_format = V3D_OUTPUT_IMAGE_FORMAT_RGBA8UI,
	     .memory_format = V3D_MEMORY_FORMAT_RASTER,
	     .height_in_ub_or_stride = f->w * 4,
	     .decimate_mode = V3D_DECIMATE_MODE_SAMPLE_0);
	EMIT(&gtl, END_OF_TILE_MARKER);
	EMIT(&gtl, RETURN_FROM_SUB_LIST);
	gtl_end = cl_addr(&gtl);

	EMIT(&rcl, START_ADDRESS_OF_GENERIC_TILE_LIST, .start = gtl_start, .end = gtl_end);
	maxx = ( f->w - 1 ) / ( TILE * sw );
	maxy = ( f->h - 1 ) / ( TILE * sh );
	for ( y = 0; y <= maxy; y++ ) {
		for ( x = 0; x <= maxx; x++ ) {
			EMIT(&rcl, SUPERTILE_COORDINATES,
			     .row_number_in_supertiles = y,
			     .column_number_in_supertiles = x);
		}
	}
	EMIT(&rcl, END_OF_RENDERING);

	if ( bcl.over || rcl.over || gtl.over ) {
		DLOG(GPU, (UB *)"v3d test: the lists do not fit\n");
		er = E_LIMIT;
		goto fail;
	}
	bo_put(fj->lists, 0, stage, LISTS_BYTES);

	fj->job.kind = GPU_JOB_CL;
	fj->job.u.cl.bcl_start = bcl.base;
	fj->job.u.cl.bcl_end = cl_addr(&bcl);
	fj->job.u.cl.rcl_start = rcl.base;
	fj->job.u.cl.rcl_end = cl_addr(&rcl);
	fj->job.u.cl.qma = bo_gpu(fj->tile_alloc);
	fj->job.u.cl.qms = f->small_qms ? ( ( tx * ty * TILE_ALLOC_BLOCK + 4095 ) & ~4095U ) : ta_size;
	fj->job.u.cl.qts = bo_gpu(fj->tile_state);
	fj->job.u.cl.flags = GPU_CL_FLUSH_CACHE;
	return E_OK;

fail:
	frame_free(fj);
	return er;
}

/* Submit a built frame that writes 'dst' (and reads 'src') */
LOCAL D frame_submit( FRAMEJOB *fj, T_GPUBO *dst, T_GPUBO *src )
{
	T_GPUBO	*bos[5];
	INT	n = 0;

	bos[n++] = fj->lists;
	bos[n++] = fj->tile_alloc;
	bos[n++] = fj->tile_state;
	if ( dst != NULL ) bos[n++] = dst;
	if ( src != NULL ) bos[n++] = src;
	return knl_gpu_submit_as(&fj->job, bos, n, frame_as);
}

/* Build, run and wait for one frame; answers the job's result */
LOCAL ER frame_run( CONST FRAME *f, T_GPUBO *dst, T_GPUBO *src, UD *p_us )
{
	FRAMEJOB	fj;
	UD		t0;
	D		fence;
	ER		er;

	er = frame_build(&fj, f);
	if ( er < E_OK ) {
		return er;
	}
	t0 = ticks();
	fence = frame_submit(&fj, dst, src);
	er = ( fence > 0 ) ? knl_gpu_wait(fence, JOB_TMO_US) : (ER)fence;
	if ( p_us != NULL ) *p_us = ticks_us(ticks() - t0);
	frame_free(&fj);
	return er;
}

/* ---------------------------------------------------------------- checking results */

/* Words of the raster that are not 'want', and of the guard after it that are not 0 */
LOCAL UD count_bad( T_GPUBO *bo, UD words, UW want, UD guard, UD *p_guard_bad, UD *p_first )
{
	UD	i, bad = 0, gbad = 0;

	*p_first = (UD)-1;
	bo_fresh(bo, 0, ( words + guard ) * 4);
	for ( i = 0; i < words; i++ ) {
		if ( bo_word(bo, i) != want ) {
			if ( bad == 0 ) *p_first = i;
			bad++;
		}
	}
	for ( ; i < words + guard; i++ ) {
		if ( bo_word(bo, i) != 0 ) gbad++;
	}
	*p_guard_bad = gbad;
	return bad;
}

#define NTESTS		16

LOCAL struct {
	CONST char	*name;
	BOOL		ok;
} result[NTESTS];
LOCAL INT	nresult;

LOCAL void note( CONST char *name, BOOL ok )
{
	if ( nresult < NTESTS ) {
		result[nresult].name = name;
		result[nresult].ok = ok;
		nresult++;
	}
}

LOCAL CONST char *ername( ER er )
{
	switch ( er ) {
	case E_OK:	return "E_OK";
	case E_IO:	return "E_IO";
	case E_TMOUT:	return "E_TMOUT";
	case E_NOMEM:	return "E_NOMEM";
	case E_LIMIT:	return "E_LIMIT";
	default:	return "error";
	}
}

/* ---------------------------------------------------------------- the tests */

/* Clear a w x h frame to one colour and read it back; the page after it stays 0 */
LOCAL BOOL test_fill( CONST char *name, UINT w, UINT h, UW color )
{
	FRAME	f;
	T_GPUBO	*dst;
	UD	words = (UD)w * h, guard = PAGE_SIZE / 4, gbad, first, bad, us = 0;
	ER	er;
	BOOL	ok;

	dst = knl_gpu_bo_create(words * 4 + PAGE_SIZE, 0, &er);
	if ( dst == NULL ) {
		DLOG(GPU, (UB *)"v3d test: %s FAIL: no BO (%d)\n", name, er);
		note(name, FALSE);
		return FALSE;
	}
	knl_memset(&f, 0, sizeof(f));
	f.w = w;
	f.h = h;
	f.fill = TRUE;
	f.color = color;
	f.dst = bo_gpu(dst);
	er = frame_run(&f, dst, NULL, &us);
	bad = count_bad(dst, words, color, guard, &gbad, &first);
	ok = ( er == E_OK && bad == 0 && gbad == 0 );
	DLOG(GPU, (UB *)"v3d test: %s %dx%d %s: job %s, %ld of %ld pixels wrong",
		  name, w, h, ok ? "ok" : "FAIL", ername(er), bad, words);
	if ( bad != 0 ) {
		DLOG(GPU, (UB *)" (first at %ld: %08x)", first, bo_word(dst, first));
	}
	DLOG(GPU, (UB *)", %ld written past the end, %ld us", gbad, us);
	if ( us != 0 ) {
		DLOG(GPU, (UB *)", %ld MB/s", words * 4 / us);
	}
	DLOG(GPU, (UB *)", first page %lx\n", knl_gpu_bo_page(dst, 0));
	knl_gpu_bo_put(dst);
	note(name, ok);
	return ok;
}

/* Load a raster the processor wrote and store it to another */
LOCAL void test_copy( void )
{
	CONST UINT	w = 256, h = 256;
	UD		words = (UD)w * h, i, bad = 0, us = 0;
	T_GPUBO		*src, *dst;
	FRAME		f;
	ER		er;
	BOOL		ok;

	src = knl_gpu_bo_create(words * 4, 0, &er);
	dst = knl_gpu_bo_create(words * 4, 0, &er);
	if ( src == NULL || dst == NULL ) {
		DLOG(GPU, (UB *)"v3d test: copy FAIL: no BO\n");
		goto out;
	}
	for ( i = 0; i < words; i++ ) {
		bo_set_word(src, i, (UW)( i * 0x9E3779B1U ));
	}
	bo_fresh(src, 0, words * 4);
	knl_memset(&f, 0, sizeof(f));
	f.w = w;
	f.h = h;
	f.src = bo_gpu(src);
	f.dst = bo_gpu(dst);
	er = frame_run(&f, dst, src, &us);
	bo_fresh(dst, 0, words * 4);
	for ( i = 0; i < words; i++ ) {
		if ( bo_word(dst, i) != (UW)( i * 0x9E3779B1U ) ) bad++;
	}
	ok = ( er == E_OK && bad == 0 );
	DLOG(GPU, (UB *)"v3d test: copy %dx%d %s: job %s, %ld of %ld pixels wrong, %ld us\n",
		  w, h, ok ? "ok" : "FAIL", ername(er), bad, words, us);
	note("copy", ok);
	goto done;
out:
	note("copy", FALSE);
done:
	if ( src != NULL ) knl_gpu_bo_put(src);
	if ( dst != NULL ) knl_gpu_bo_put(dst);
}

/* Four frames submitted at once end in order, each with its own colour */
LOCAL void test_queue( void )
{
	FRAMEJOB	fj[4];
	T_GPUBO		*dst[4];
	D		fence[4];
	UD		gbad, first, bad = 0;
	FRAME		f;
	INT		i, built = 0;
	ER		er = E_OK;
	BOOL		ok, order = TRUE;

	knl_memset(dst, 0, sizeof(dst));
	knl_memset(fj, 0, sizeof(fj));
	for ( i = 0; i < 4; i++ ) {
		dst[i] = knl_gpu_bo_create(64 * 64 * 4, 0, &er);
		if ( dst[i] == NULL ) goto out;
		knl_memset(&f, 0, sizeof(f));
		f.w = f.h = 64;
		f.fill = TRUE;
		f.color = 0x01010101U * (UW)( i + 1 );
		f.dst = bo_gpu(dst[i]);
		er = frame_build(&fj[i], &f);
		if ( er < E_OK ) goto out;
		built++;
	}
	for ( i = 0; i < 4; i++ ) {
		fence[i] = frame_submit(&fj[i], dst[i], NULL);
		if ( i > 0 && fence[i] <= fence[i - 1] ) order = FALSE;
	}
	er = ( fence[3] > 0 ) ? knl_gpu_wait(fence[3], 4 * JOB_TMO_US) : (ER)fence[3];
	for ( i = 0; i < 3 && er == E_OK; i++ ) {
		if ( knl_gpu_wait(fence[i], 0) != E_OK ) er = E_IO;
	}
	for ( i = 0; i < 4; i++ ) {
		bad += count_bad(dst[i], 64 * 64, 0x01010101U * (UW)( i + 1 ), 0, &gbad, &first);
	}
out:
	ok = ( built == 4 && er == E_OK && bad == 0 && order );
	DLOG(GPU, (UB *)"v3d test: queue of 4 %s: last %s, %ld pixels wrong, fences %s\n",
		  ok ? "ok" : "FAIL", ername(er), bad, order ? "in order" : "OUT OF ORDER");
	for ( i = 0; i < built; i++ ) frame_free(&fj[i]);
	for ( i = 0; i < 4; i++ ) {
		if ( dst[i] != NULL ) knl_gpu_bo_put(dst[i]);
	}
	note("queue", ok);
}

/*
 * Whether the GPU and the processor's caches see each other. The
 * source holds A in memory and B only in the processor's cache; the
 * destination's lines are in the cache before the GPU writes it.
 */
LOCAL void test_coherence( void )
{
	CONST UINT	w = 64, h = 64;
	CONST UD	words = (UD)w * h;
	T_GPUBO		*src, *dst;
	UD		i, na = 0, nb = 0, nz = 0, fa = 0, fb = 0;
	volatile UW	sink = 0;
	FRAME		f;
	ER		er;
	BOOL		ok;

	src = knl_gpu_bo_create(words * 4, 0, &er);
	dst = knl_gpu_bo_create(words * 4, 0, &er);
	if ( src == NULL || dst == NULL ) {
		DLOG(GPU, (UB *)"v3d test: coherence FAIL: no BO\n");
		note("coherence", FALSE);
		goto done;
	}
	for ( i = 0; i < words; i++ ) bo_set_word(src, i, 0xAAAA0000U | (UW)i);
	bo_fresh(src, 0, words * 4);			/* memory: A */
	for ( i = 0; i < words; i++ ) bo_set_word(src, i, 0xBBBB0000U | (UW)i);	/* cache only: B */
	for ( i = 0; i < words; i++ ) sink += bo_word(dst, i);	/* the destination's lines cached */

	knl_memset(&f, 0, sizeof(f));
	f.w = w;
	f.h = h;
	f.src = bo_gpu(src);
	f.dst = bo_gpu(dst);
	er = frame_run(&f, dst, src, NULL);

	/* before forgetting the cache: what the processor sees at once */
	for ( i = 0; i < words; i++ ) {
		UW v = bo_word(dst, i);
		if ( v == ( 0xAAAA0000U | (UW)i ) ) na++;
		else if ( v == ( 0xBBBB0000U | (UW)i ) ) nb++;
		else if ( v == 0 ) nz++;
	}
	/* after: what the GPU wrote to memory */
	bo_fresh(dst, 0, words * 4);
	for ( i = 0; i < words; i++ ) {
		UW v = bo_word(dst, i);
		if ( v == ( 0xAAAA0000U | (UW)i ) ) fa++;
		else if ( v == ( 0xBBBB0000U | (UW)i ) ) fb++;
	}
	bo_fresh(src, 0, words * 4);

	ok = ( er == E_OK && fa + fb == words );
	DLOG(GPU, (UB *)"v3d test: coherence %s: job %s; the GPU read %s (A %ld, B %ld); "
		  "the processor saw the GPU's writes %s (new %ld, stale %ld)\n",
		  ok ? "ok" : "FAIL", ername(er),
		  ( fb == words ) ? "the processor's cache" : ( fa == words ) ? "memory only" : "a mixture",
		  fa, fb,
		  ( na + nb == words ) ? "without invalidating" : ( nz == words ) ? "only after invalidating" : "partly",
		  na + nb, nz);
	note("coherence", ok);
done:
	if ( src != NULL ) knl_gpu_bo_put(src);
	if ( dst != NULL ) knl_gpu_bo_put(dst);
}

/* The binner is told of less tile memory than it takes: the overflow memory must serve */
LOCAL void test_overflow( void )
{
	CONST UINT	w = 1920, h = 1080;
	CONST UD	words = (UD)w * h;
	T_V3DSTAT	a, b;
	T_GPUBO		*dst;
	UD		gbad, first, bad = words, us = 0;
	FRAME		f;
	ER		er;
	BOOL		ok;

	dst = knl_gpu_bo_create(words * 4, 0, &er);
	if ( dst == NULL ) {
		DLOG(GPU, (UB *)"v3d test: overflow FAIL: no BO\n");
		note("overflow", FALSE);
		return;
	}
	v3d_stat(&a);
	knl_memset(&f, 0, sizeof(f));
	f.w = w;
	f.h = h;
	f.fill = TRUE;
	f.color = 0x5A5A5A5AU;
	f.dst = bo_gpu(dst);
	f.small_qms = TRUE;
	er = frame_run(&f, dst, NULL, &us);
	v3d_stat(&b);
	if ( er == E_OK ) {
		bad = count_bad(dst, words, f.color, 0, &gbad, &first);
	}
	ok = ( er == E_OK && bad == 0 );
	DLOG(GPU, (UB *)"v3d test: overflow %s: job %s, out of memory %d time(s), %ld pixels wrong, %ld us\n",
		  ok ? "ok" : "FAIL", ername(er), (INT)( b.outomem - a.outomem ), bad, us);
	knl_gpu_bo_put(dst);
	note("overflow", ok);
}

/* A store to an address not in the MMU: the fault is reported and the job fails */
LOCAL void test_fault( void )
{
	T_V3DSTAT	a, b;
	FRAME		f;
	UD		i, nscratch = 0, us = 0;
	UW		*scratch;
	ER		er;
	BOOL		ok;

	v3d_stat(&a);
	knl_memset(&f, 0, sizeof(f));
	f.w = f.h = 64;
	f.fill = TRUE;
	f.color = 0xDEADBEEFU;
	f.dst = INVALID_GPU_ADDR;
	er = frame_run(&f, NULL, NULL, &us);
	v3d_stat(&b);

	scratch = (UW *)PA2VA(b.scratch_pa);
	knl_gpu_dcache_clean_inval((UBINT)scratch, PAGE_SIZE);
	for ( i = 0; i < PAGE_SIZE / 4; i++ ) {
		if ( scratch[i] == f.color ) nscratch++;
	}
	knl_memset(scratch, 0, PAGE_SIZE);
	knl_gpu_dcache_clean_inval((UBINT)scratch, PAGE_SIZE);

	ok = ( er == E_IO && b.faults > a.faults );
	DLOG(GPU, (UB *)"v3d test: MMU fault %s: job %s after %ld us, %d fault(s), last %08x at %08x "
		  "(client %08x), %ld words reached the scratch page\n",
		  ok ? "ok" : "FAIL", ername(er), us, (INT)( b.faults - a.faults ),
		  b.fault_sts, b.fault_addr, b.fault_id, nscratch);
	note("MMU fault", ok);
}

/* ---------------------------------------------------------------- the address spaces */

#define AS_W		64
#define AS_H		64
#define AS_KEEP		0xA5A5A5A5U	/* what the kernel's BO holds */
#define AS_TRIES	64

EXPORT BOOL v3d_as_check( void )
{
	T_GPUBO		*t = NULL, *k = NULL, *skipped[AS_TRIES];
	INT		nskip = 0;
	T_V3DSTAT	a, b;
	FRAME		f;
	UD		words = (UD)AS_W * AS_H, guard = PAGE_SIZE / 4, i, bad = 0, changed = 0;
	UD		gbad, first, us = 0;
	UW		kva;
	ER		er, er_fill = E_SYS, er_store = E_SYS, er_back = E_SYS;
	BOOL		ok_fill, ok_store, ok_back;

	frame_as = knl_gpu_as_create(&er);
	if ( frame_as == NULL ) {
		DLOG(GPU, (UB *)"v3d: address spaces FAIL: none made (%d); processes do not draw on the V3D\n", er);
		return FALSE;
	}
	knl_memset(as_bos, 0, sizeof(as_bos));
	knl_memset(&f, 0, sizeof(f));
	f.w = AS_W;
	f.h = AS_H;
	f.fill = TRUE;

	/* a frame stored to a BO of the space's own */
	t = tbo_create((SZ)( words * 4 + PAGE_SIZE ), &er);
	if ( t != NULL ) {
		f.color = 0x13579BDFU;
		f.dst = bo_gpu(t);
		er_fill = frame_run(&f, t, NULL, &us);
		bad = count_bad(t, words, f.color, guard, &gbad, &first) + gbad;
	}
	ok_fill = ( t != NULL && er_fill == E_OK && bad == 0 );
	DLOG(GPU, (UB *)"v3d: address spaces: a frame in a table of its own %s: job %s, %ld pixels wrong, %ld us\n",
		  ok_fill ? "ok" : "FAIL", ername(er_fill), bad, us);

	/*
	 * A store from the space to where the kernel's table has a BO: a
	 * fault, the BO as it was. The two tables hand out addresses apart,
	 * so the kernel's BOs are made until one lies where the space has
	 * nothing (the ones passed over go at the end)
	 */
	kva = 0;
	for ( i = 0; i < AS_TRIES; i++ ) {
		k = knl_gpu_bo_create((SZ)( words * 4 ), 0, &er);
		if ( k == NULL ) break;
		kva = bo_gpu_kernel(k);
		if ( v3d_mmu_lookup(v3d_as_mmu(knl_gpu_as_priv(frame_as)), kva) == 0
		  && v3d_mmu_lookup(v3d_as_mmu(knl_gpu_as_priv(frame_as)), kva + (UW)( words * 4 ) - 4) == 0 ) {
			break;
		}
		skipped[nskip++] = k;
		k = NULL;
	}
	if ( k != NULL ) {
		for ( i = 0; i < words; i++ ) bo_set_word(k, i, AS_KEEP);
		bo_fresh(k, 0, words * 4);
		v3d_stat(&a);
		f.color = 0xDEADBEEFU;
		f.dst = kva;
		er_store = frame_run(&f, NULL, NULL, &us);
		v3d_stat(&b);
		bo_fresh(k, 0, words * 4);
		for ( i = 0; i < words; i++ ) {
			if ( bo_word(k, i) != AS_KEEP ) changed++;
		}
		ok_store = ( er_store == E_IO && changed == 0 && b.faults > a.faults );
		DLOG(GPU, (UB *)"v3d: address spaces: a store to the kernel's BO at %08x %s: job %s, %d fault(s), "
			  "last at %08x, %ld words changed\n", kva, ok_store ? "ok" : "FAIL", ername(er_store),
			  (INT)( b.faults - a.faults ), b.fault_addr, changed);
	} else {
		ok_store = FALSE;
		DLOG(GPU, (UB *)"v3d: address spaces: a store to the kernel's BO FAIL: no BO, or its address in use\n");
	}

	/* and the kernel's table again */
	if ( t != NULL ) tbo_put(t);
	knl_gpu_as_put(frame_as);
	frame_as = NULL;
	if ( k != NULL ) {
		f.color = 0x2468ACE0U;
		f.dst = kva;
		er_back = frame_run(&f, k, NULL, &us);
		bad = count_bad(k, words, f.color, 0, &gbad, &first);
		knl_gpu_bo_put(k);
	}
	while ( nskip > 0 ) knl_gpu_bo_put(skipped[--nskip]);
	ok_back = ( er_back == E_OK && bad == 0 );
	DLOG(GPU, (UB *)"v3d: address spaces: a frame in the kernel's table after %s: job %s, %ld pixels wrong\n",
		  ok_back ? "ok" : "FAIL", ername(er_back), bad);

	ok_fill = ok_fill && ok_store && ok_back;
	DLOG(GPU, (UB *)"v3d: address spaces %s: processes %s on the V3D\n",
		  ok_fill ? "ok" : "FAIL", ok_fill ? "draw" : "do not draw");
	return ok_fill;
}

/* ---------------------------------------------------------------- the TFU */

/*
 * The conversions of 4 bytes a pixel: a utile is 4 x 4 pixels (64
 * bytes), a UIF block 2 x 2 utiles (8 x 8 pixels, 256 bytes), and a UIF
 * image is columns four blocks wide, each column its height in blocks
 * from top to bottom.
 */
#define TFU_CPP		4
#define UT_W		4
#define UT_H		4
#define UB_W		( 2 * UT_W )
#define UB_H		( 2 * UT_H )
#define TFU_READAHEAD	64		/* the TFU reads up to this past its input */
#define TFU_MARK	0xDEADBEEFU	/* what the output BO holds before the job */
#define TFU_SHOWN	4		/* wrong pixels told a conversion */

/* Byte offset of pixel (x, y) in a UIF image without XOR, 'ph' rows high (a multiple of UB_H) */
LOCAL UW uif_offset( UW ph, UW x, UW y )
{
	UW	mb_x = x / UB_W, mb_y = y / UB_H;
	UW	px = x % UB_W, py = y % UB_H;
	UW	mb_h = ph / UB_H;
	UW	mb_id = ( mb_x / 4 ) * ( mb_h * 4 ) + mb_y * 4 + ( mb_x % 4 );

	return mb_id * 256 + ( ( py >= UT_H ) ? 128 : 0 ) + ( ( px >= UT_W ) ? 64 : 0 )
	       + ( py % UT_H ) * UT_W * TFU_CPP + ( px % UT_W ) * TFU_CPP;
}

/* A pixel of the input: every bit of it depends on x and y */
LOCAL UW tfu_pat( UW x, UW y )
{
	UW	v = ( x * 0x9E3779B1U ) ^ ( y * 0x85EBCA77U ) ^ 0x5A5A0F0FU;

	v ^= v >> 13;
	v *= 0xC2B2AE3DU;
	v ^= v >> 16;
	return v;
}

/* The 2 x 2 box of level 0 at (2x, 2y), each byte rounded to nearest */
LOCAL UW tfu_box( UW x, UW y )
{
	UW	a = tfu_pat(2 * x, 2 * y), b = tfu_pat(2 * x + 1, 2 * y);
	UW	c = tfu_pat(2 * x, 2 * y + 1), d = tfu_pat(2 * x + 1, 2 * y + 1);
	UW	r = 0;
	INT	k;

	for ( k = 0; k < 32; k += 8 ) {
		UW s = ( ( a >> k ) & 0xFF ) + ( ( b >> k ) & 0xFF ) + ( ( c >> k ) & 0xFF ) + ( ( d >> k ) & 0xFF );

		r |= ( ( s + 2 ) / 4 ) << k;
	}
	return r;
}

/* Each byte within 'tol' of the one wanted */
LOCAL BOOL tfu_near( UW got, UW want, UW tol )
{
	INT	k;

	for ( k = 0; k < 32; k += 8 ) {
		INT d = (INT)( ( got >> k ) & 0xFF ) - (INT)( ( want >> k ) & 0xFF );

		if ( d > (INT)tol || d < -(INT)tol ) return FALSE;
	}
	return TRUE;
}

LOCAL CONST char *tfu_name[V3D_TFU_T_N] = { "raster to raster", "raster to UIF", "mipmap level 1" };

LOCAL void tfu_bad( INT which, UD *bad, CONST char *what, UW x, UW y, UW got, UW want )
{
	if ( *bad < TFU_SHOWN ) {
		DLOG(GPU, (UB *)"v3d: TFU: %s: %s (%u, %u) is %08x, not %08x\n",
			  tfu_name[which], what, x, y, got, want);
	}
	(*bad)++;
}

/* The words of a BO from 'from' to its end still TFU_MARK */
LOCAL void tfu_guard( INT which, T_GPUBO *bo, UD from, UD size, UD *bad )
{
	UD	i;

	bo_fresh(bo, from * 4, size - from * 4);
	for ( i = from; i < size / 4; i++ ) {
		UW v = bo_word(bo, i);

		if ( v != TFU_MARK ) tfu_bad(which, bad, "past the image, word", (UW)i, 0, v, TFU_MARK);
	}
}

/*
 * One conversion on the TFU, compared with the processor's: the wrong
 * pixels (and words written past the image), or an error when the job
 * did not run or did not end.
 *
 *  raster to raster  100 x 37, input rows 128 pixels apart, output rows
 *		      112, as R32F: the copy Mesa's blits ask for.
 *  raster to UIF     96 x 40 into a UIF image of 40 rows (5 blocks, so
 *		      a column is not a power of two), as R32F: the upload
 *		      of a texture.
 *  mipmap level 1    a 64 x 64 RGBA8 UIF image, level 1 (32 x 32 UIF)
 *		      made from it in place, level 0 not written, laid out
 *		      as Mesa lays out a texture of two levels: level 1 at
 *		      the start and level 0 one page on. Level 1 is compared
 *		      with the 2 x 2 box of level 0, each byte within 1,
 *		      since the rounding of the filter is not published.
 */
EXPORT INT v3d_tfu_run( INT which )
{
	T_GPUBO		*bo[2] = { NULL, NULL };	/* output, input */
	T_GPUJOB	job;
	UW		*stage = NULL;
	UW		w, h, x, y, in_va, out_va;
	UD		in_size, out_size, bad = 0, i;
	INT		nbo = 2;
	D		fence;
	ER		er = E_OK;

	knl_memset(&job, 0, sizeof(job));
	job.kind = GPU_JOB_TFU;
	switch ( which ) {
	case V3D_TFU_T_RASTER:	w = 100; h = 37; in_size = 128 * h * 4; out_size = 112 * h * 4;	break;
	case V3D_TFU_T_UIF:	w = 96; h = 40; in_size = 100 * h * 4; out_size = 96 * 40 * 4;	break;
	case V3D_TFU_T_MIPMAP:	w = 64; h = 64; in_size = 0; out_size = 4096 + 64 * 64 * 4;	nbo = 1; break;
	default:		return E_PAR;
	}
	/* a page more each: the TFU's read ahead, and room to see a write past the image */
	in_size = ( in_size + TFU_READAHEAD + PAGE_SIZE ) & ~(UD)( PAGE_SIZE - 1 );
	out_size = ( out_size + 2 * PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );

	stage = (UW *)Kmalloc(( in_size > out_size ) ? in_size : out_size);
	bo[0] = knl_gpu_bo_create(out_size, 0, &er);
	if ( nbo == 2 && bo[0] != NULL ) {
		bo[1] = knl_gpu_bo_create(in_size, 0, &er);
	}
	if ( stage == NULL || bo[0] == NULL || ( nbo == 2 && bo[1] == NULL ) ) {
		if ( er >= E_OK ) er = E_NOMEM;
		goto out;
	}
	out_va = bo_gpu_kernel(bo[0]);

	/* the output BO marked throughout, then the input written */
	for ( i = 0; i < out_size / 4; i++ ) stage[i] = TFU_MARK;
	if ( which == V3D_TFU_T_MIPMAP ) {
		for ( y = 0; y < h; y++ ) {
			for ( x = 0; x < w; x++ ) {
				stage[( 4096 + uif_offset(64, x, y) ) / 4] = tfu_pat(x, y);
			}
		}
	}
	bo_put(bo[0], 0, stage, out_size);
	if ( nbo == 2 ) {
		UW	stride = ( which == V3D_TFU_T_RASTER ) ? 128 : 100;

		knl_memset(stage, 0, in_size);
		for ( y = 0; y < h; y++ ) {
			for ( x = 0; x < w; x++ ) stage[y * stride + x] = tfu_pat(x, y);
		}
		bo_put(bo[1], 0, stage, in_size);
		in_va = bo_gpu_kernel(bo[1]);
		job.u.tfu.iia = in_va;
		job.u.tfu.iis = stride;
		job.u.tfu.icfg = ( V3D_TFU_FMT_RASTER << V3D_TFU_ICFG_IFORMAT_SHIFT )
			       | ( V3D_TEX_R32F << V3D_TFU_ICFG_OTYPE_SHIFT );
		job.u.tfu.ioa = out_va;
		if ( which == V3D_TFU_T_RASTER ) {
			job.u.tfu.ioc = ( V3D_TFU_FMT_RASTER << V3D_TFU_IOC_FORMAT_SHIFT )
				      | ( 112U << V3D_TFU_IOC_STRIDE_SHIFT );
		} else {
			job.u.tfu.ioc = ( V3D_TFU_FMT_UIF_NO_XOR << V3D_TFU_IOC_FORMAT_SHIFT )
				      | ( ( 40U / UB_H ) << V3D_TFU_IOC_STRIDE_SHIFT );
		}
	} else {
		job.u.tfu.iia = out_va + 4096;
		job.u.tfu.iis = 64 / UB_H;
		job.u.tfu.icfg = ( V3D_TFU_FMT_UIF_NO_XOR << V3D_TFU_ICFG_IFORMAT_SHIFT )
			       | ( V3D_TEX_RGBA8 << V3D_TFU_ICFG_OTYPE_SHIFT );
		job.u.tfu.ioa = out_va + 4096;
		job.u.tfu.ioc = V3D_TFU_IOC_DIMTW | ( 1U << V3D_TFU_IOC_NUMMM_SHIFT )
			      | ( V3D_TFU_FMT_UIF_NO_XOR << V3D_TFU_IOC_FORMAT_SHIFT )
			      | ( ( 64U / UB_H ) << V3D_TFU_IOC_STRIDE_SHIFT );
	}
	job.u.tfu.ios = ( h << 16 ) | w;

	fence = knl_gpu_submit(&job, bo, nbo);
	er = ( fence > 0 ) ? knl_gpu_wait(fence, JOB_TMO_US) : (ER)fence;
	if ( er < E_OK ) {
		goto out;
	}

	bo_fresh(bo[0], 0, out_size);
	switch ( which ) {
	case V3D_TFU_T_RASTER:
		for ( y = 0; y < h; y++ ) {
			for ( x = 0; x < w; x++ ) {
				UW v = bo_word(bo[0], y * 112 + x);

				if ( v != tfu_pat(x, y) ) tfu_bad(which, &bad, "pixel", x, y, v, tfu_pat(x, y));
			}
		}
		tfu_guard(which, bo[0], 112 * h, out_size, &bad);
		break;
	case V3D_TFU_T_UIF:
		for ( y = 0; y < h; y++ ) {
			for ( x = 0; x < w; x++ ) {
				UW v = bo_word(bo[0], uif_offset(40, x, y) / 4);

				if ( v != tfu_pat(x, y) ) tfu_bad(which, &bad, "pixel", x, y, v, tfu_pat(x, y));
			}
		}
		tfu_guard(which, bo[0], 96 * 40, out_size, &bad);
		break;
	default:
		for ( y = 0; y < h / 2; y++ ) {
			for ( x = 0; x < w / 2; x++ ) {
				UW v = bo_word(bo[0], uif_offset(32, x, y) / 4);

				if ( !tfu_near(v, tfu_box(x, y), 1) ) {
					tfu_bad(which, &bad, "level 1 pixel", x, y, v, tfu_box(x, y));
				}
			}
		}
		for ( y = 0; y < h; y++ ) {
			for ( x = 0; x < w; x++ ) {
				UW v = bo_word(bo[0], ( 4096 + uif_offset(64, x, y) ) / 4);

				if ( v != tfu_pat(x, y) ) tfu_bad(which, &bad, "level 0 pixel", x, y, v, tfu_pat(x, y));
			}
		}
		tfu_guard(which, bo[0], ( 4096 + 64 * 64 * 4 ) / 4, out_size, &bad);
		break;
	}
out:
	if ( bo[0] != NULL ) knl_gpu_bo_put(bo[0]);
	if ( bo[1] != NULL ) knl_gpu_bo_put(bo[1]);
	if ( stage != NULL ) Kfree(stage);
	return ( er < E_OK ) ? (INT)er : (INT)( ( bad > 0x7FFFFFFF ) ? 0x7FFFFFFF : bad );
}

LOCAL BOOL	tfu_ok = FALSE;

/*
 * The conversions at start, the first one failing ending the check: TFU
 * jobs are offered for them and stay offered only when all three match.
 */
EXPORT BOOL v3d_tfu_check( void )
{
	INT	i, r;
	UD	t0;
	BOOL	ok = TRUE;

	v3d_tfu_offer(TRUE);
	for ( i = 0; i < V3D_TFU_T_N && ok; i++ ) {
		t0 = ticks();
		r = v3d_tfu_run(i);
		DLOG(GPU, (UB *)"v3d: TFU: %s: %s (%d) in %lu us\n", tfu_name[i],
			  ( r == 0 ) ? "matches the processor" : ( r > 0 ) ? "wrong pixels" : ername((ER)r),
			  r, ticks_us(ticks() - t0));
		ok = ( r == 0 );
	}
	v3d_tfu_offer(ok);
	tfu_ok = ok;
	DLOG(GPU, (UB *)"v3d: TFU: %s\n", ok ? "offered (texture uploads, blits and mipmaps on the TFU)"
					     : "not offered; textures are converted on the processor");
	return ok;
}

/* ---------------------------------------------------------------- the task */

LOCAL void test_task( INT stacd, void *exinf )
{
	T_V3DSTAT	st;
	INT		i, npass = 0;

	tk_dly_tsk(TEST_DELAY_MS);
	DLOG(GPU, (UB *)"v3d test: start\n");

	test_fill("fill", 64, 64, 0x11223344U);
	test_fill("fill uneven", 100, 37, 0x55AA00FFU);
	test_fill("fill large", 1920, 1080, 0xC0FFEE11U);
	test_copy();
	test_queue();
	test_coherence();
	test_overflow();
	test_fault();
	test_fill("after fault", 64, 64, 0x0F1E2D3CU);
	note("address spaces", v3d_as_check());
	if ( v3d_tfu_present() ) {
		note("tfu", tfu_ok);		/* checked at start (v3d.c) */
	}

	v3d_stat(&st);
	DLOG(GPU, (UB *)"v3d test: interrupts: core %d (frames %d, flushes %d, out of memory %d), "
		  "hub %d (MMU faults %d), turned off %d\n",
		  (INT)st.core_ints, (INT)st.frdone, (INT)st.fldone, (INT)st.outomem,
		  (INT)st.hub_ints, (INT)st.faults, (INT)st.storms);
	note("interrupts", st.frdone > 0 && st.fldone > 0 && st.storms == 0);

	/* last, with the GPU known to work: compositing on it, against the processor */
	note("compose", v3d_compose_check());

	for ( i = 0; i < nresult; i++ ) {
		if ( result[i].ok ) npass++;
	}
	DLOG(GPU, (UB *)"v3d test: summary %d/%d passed", npass, nresult);
	for ( i = 0; i < nresult; i++ ) {
		if ( !result[i].ok ) DLOG(GPU, (UB *)", FAIL %s", result[i].name);
	}
	DLOG(GPU, (UB *)"\n");
	tk_ext_tsk();
}

EXPORT void v3d_test_start( void )
{
	T_CTSK	ctsk;
	ID	tskid;

	if ( CNF_V3D != 2 ) {
		return;
	}
	knl_memset(&ctsk, 0, sizeof(ctsk));
	ctsk.tskatr = TA_HLNG | TA_RNG0;
	ctsk.task = (FP)test_task;
	ctsk.itskpri = TEST_PRI;
	ctsk.stksz = TEST_STKSZ;
	tskid = tk_cre_tsk(&ctsk);
	if ( tskid <= 0 || tk_sta_tsk(tskid, 0) < E_OK ) {
		DLOG(GPU, (UB *)"v3d test: could not start (%d)\n", (INT)tskid);
	}
}

#endif /* RPI5 */
