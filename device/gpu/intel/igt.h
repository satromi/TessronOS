/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	igt.h
 *	The render and copy engines of Intel's integrated graphics of the
 *	9th generation: what the files of the driver share
 *	(docs/design/13-gpu.md 13.11).
 *
 *	igt.c		the device, forcewake, power, workarounds, engines,
 *			submission, interrupts, reset, the common layer's backend
 *	igt_vm.c	page tables of the GPU (PPGTT) and address spaces
 *	igt_test.c	the tests at start-up
 *	igt_pm.c	forcewake, RC6, the frequency as the load asks (RPS)
 *	igt_compose.c	compositing windows: the choice of engine, the copy
 *			engine's way, the check against the processor
 *	igt_rcompose.c	compositing on the render engine (compute shaders)
 *	igt_rplan.c	its plan of rectangles, built for the host test too
 */

#ifndef _DEVICE_GPU_INTEL_IGT_H_
#define _DEVICE_GPU_INTEL_IGT_H_

#include "tkernel/pfalloc.h"
#include "../gpudev.h"
#include "sysdepend/x64/igt_ggtt.h"
#include "igt_regs.h"

#define IGT_RCS		0		/* the render engine */
#define IGT_BCS		1		/* the copy (blitter) engine */
#define IGT_VCS		2		/* the video engine (MFX), the kernel's jobs only */
#define IGT_NENG	3

#define IGT_RING_BYTES	( 16 * 1024 )	/* a context's ring */
#define IGT_KVA_TOP	0x100000000ULL	/* the kernel's space: 32 bit addresses */
#define IGT_KVA_LOW	0x10000ULL	/* none below this is handed out */

typedef struct igt_vm	IGTVM;

/* A logical ring context: one engine's state in one address space */
typedef struct {
	INT		eng;
	IGTVM		*vm;
	PFRAME		*pf;		/* the image, then the ring, contiguous */
	UINT		order;
	UB		*kva;
	UD		pa;
	UD		ggtt;		/* GGTT address of the image */
	UD		img_bytes;
	UD		ring_ggtt;
	UB		*ring;
	UW		tail;		/* bytes into the ring */
	UW		id;		/* in the descriptor, to tell its status entries */
	BOOL		fresh;		/* made anew from the first image before it runs */
	BOOL		force;		/* its image written here: the engine reads it whole (not a lite restore) */
} IGTCTX;

/* An address space: a four level page table of the GPU's */
struct igt_vm {
	UD		pml4_pa;
	BOOL		kernel;
	IGTCTX		*ctx[GPU_HWC_MAX][IGT_NENG];
	UD		npt;		/* tables beyond the top one, for the record */
	IGTVM		*dead_next;	/* gone with its process, kept while an engine still holds one of its contexts */
};

typedef struct {
	CONST char	*name;
	UW		base;
	UINT		iir;		/* the GT interrupt register its bits are in: 0, or 1 for the video engine */
	UINT		shift;		/* its bits in that register, and in its own RING_IMR */
	UW		grdom;		/* its reset bit */
	UW		mocs;		/* its table of memory object control states */
	BOOL		up;		/* started: takes jobs (the video engine may stay down while the others run) */
	UD		img_bytes;	/* its context image */
	PFRAME		*hwsp_pf;
	UW		*hwsp;		/* its status page */
	UD		hwsp_ggtt;
	UB		*golden;	/* the image saved after the workarounds ran; NULL before */
	UW		seqno;		/* of the last job handed to it */
	IGTCTX		*cur;		/* the context of the job running, NULL when idle */
	/*
	 * The context it ran last. The engine keeps it after the job: it is
	 * saved to its image again when the engine goes on to another, and
	 * RC6 saves and restores it. Its image, its ring and its space's
	 * tables are not freed while it is so, and the engine is given the
	 * kernel's context before it is parked.
	 */
	IGTCTX		*last;
	IGTCTX		*prev;		/* the one before: written back as the job of 'last' starts */
	BOOL		to_kernel;	/* a job of the kernel's context asked for, to take that one's place */
	BOOL		idle_seen;	/* its status said active to idle since the job started */
	UINT		csb_head;
	UD		t_kick;		/* when the job started (system counter) */
	UD		t_seq;		/* when its sequence number was first seen written */
	/* counts, for the record */
	UD		jobs, irq_user, irq_ctx, irq_err, by_poll, no_idle, resets;
	/* the last error a job raised, as the interrupt read it; told by the next kick */
	UW		err_eir, err_ipehr, err_ipeir, err_instdone;
	UD		err_acthd, err_bbaddr;
	UD		err_told;	/* errors told so far */
} IGTENG;

typedef struct {
	BOOL		ready;
	T_IGTDEV	dev;
	UBINT		mmio;
	UH		devid;
	UB		rev;
	BOOL		pre_c0;		/* a Kaby Lake stepping before C0 */
	UINT		intno;		/* 0: no interrupt, only the 1ms look */
	IGTENG		eng[IGT_NENG];
	INT		active;		/* the engine of the job running, -1 none */
	IGTVM		*kvm;		/* the kernel's space */
	UD		scratch_pa;	/* a page of zeroes, and tables of entries pointing at it */
	UD		scr_pt, scr_pd, scr_pdp;
	UW		slice_mask, ss_mask, eu_total, fuse2, eu_dis;
	UINT		rp0, rp1, rpn;	/* MHz */
	ID		cyc;
	BOOL		look_on;	/* the look every millisecond is running (igt_look_set, under 'lock') */
	T_SPLOCK	lock;		/* the engines' state between the interrupt, the look and the task */
	ID		mtx;		/* page tables and contexts */
	UD		irq_n, irq_spurious, irq_display;
	BOOL		irq_off;
	void		(*display_irq)( UW master );
	UW		next_ctx_id;
	IGTVM		*dead;		/* spaces gone with their processes, not yet freed (under 'mtx') */
	T_GPUBO		*idle_bo;	/* a batch of nothing, for the jobs that only give an engine the kernel's context */
	UW		idle_gpu;
	BOOL		want_kernel;	/* the look found the GT idle on a process's context: the task asks for the kernel's */
	UD		n_to_kernel, n_held, n_reaped;	/* those jobs; spaces kept at their process's end; freed later */
	UD		n_force;	/* contexts handed with their image to be read whole */

	/* forcewake, RC6 and RPS (igt_pm.c), under 'lock' */
	BOOL		fw_held;	/* the three wells are asked to stay awake */
	BOOL		fw_always;	/* and never let go of (RC6 off) */
	ID		fw_mtx;		/* who wakes them, one at a time */
	INT		fw_users;	/* who reach the GT's registers now (a job counts until it ends) */
	UD		fw_idle_since;	/* when the last let go (us) */
	BOOL		rc6_on, rps_on;
	BOOL		pm_ready;	/* set up: the look may park */
	BOOL		parked;		/* idle: RC6 asked for, the frequency at its lowest */
	UINT		f_min, f_max, f_rp1, f_eff, f_cur, f_last;	/* units of 50/3 MHz */
	INT		f_adj;
	INT		power_mode;	/* -1, or 0 low, 1 between, 2 high */
	UW		pm_iir;		/* PM events not yet handled */
	ID		pm_tsk;
	UD		n_park, n_unpark, n_up, n_down, n_wake, n_pm_irq, n_fw_kick, n_fw_stuck;
	INT		boost_waiters;	/* jobs waited for before they started, not over yet */
	UD		n_boost, n_boost_jobs;	/* times those went from none to some; the jobs */
	BOOL		inter_on;	/* frames of the screen come: the thresholds of the high mode */
	UD		inter_at;	/* when the last was told (us) */
	UD		n_inter;	/* times frames began to come */
	BOOL		pinned;		/* held at RP0 (the check at start) */
	UINT		f_unpin;	/* where it was before */
	/*
	 * The time parked (us, counted at each unpark, from park_at), and
	 * the look's samples, one a millisecond while unparked: awake, the
	 * frequency it ran at, asked, at RP0
	 */
	UD		st_parked, park_at, st_awake, st_cagf, st_asked, st_top;
} IGT;

IMPORT IGT	knl_igt;
IMPORT void	igt_look_set( BOOL on );	/* igt_pm.c, under 'lock' */
IMPORT UD	igt_parked_ms( void );		/* igt_pm.c, under 'lock' */

/* ---------------------------------------------------------------- igt.c */
Inline UW igt_rd( UW off )
{
	return *(volatile UW *)( knl_igt.mmio + off );
}
Inline void igt_wr( UW off, UW v )
{
	*(volatile UW *)( knl_igt.mmio + off ) = v;
}
Inline UW igt_erd( CONST IGTENG *e, UW off )
{
	return igt_rd(e->base + off);
}
Inline void igt_ewr( CONST IGTENG *e, UW off, UW v )
{
	igt_wr(e->base + off, v);
}

/* The processor's caches written back over a range (the GPU's tables, the commands) */
IMPORT void	igt_clflush( CONST void *p, UD len );

/* Microseconds from the system counter */
IMPORT UD	igt_now_us( void );

/* The state of an engine, for the record */
IMPORT void	igt_eng_dump( CONST char *why, IGTENG *e );

/* Kernel jobs: a batch in the kernel's space, waited for (igt_test.c, igt_compose.c) */
IMPORT ER	igt_kjob( INT eng, UD batch_va, UW len, T_GPUBO *CONST *bo, INT nbo );

/* Whether an engine holds a context of a process's (the caller holds 'lock') */
IMPORT BOOL	igt_holds_user( void );

/* Whether an engine holds a context of space vm, or may still be writing one back (takes 'lock') */
IMPORT BOOL	igt_holds_vm( CONST IGTVM *vm );

/* The kernel's context asked for on each engine that holds a process's: queued, not waited for (a task's) */
IMPORT void	igt_to_kernel( void );

/* ---------------------------------------------------------------- igt_pm.c */
IMPORT BOOL	igt_fw_init( void );		/* the three wells woken the first time, held by the caller */
IMPORT void	igt_fw_get( void );		/* the GT's registers needed: awake on return (a task's) */
IMPORT void	igt_fw_put( void );		/* no more: the GT may sleep once idle a while */
IMPORT void	igt_pm_init( void );		/* both off, the frequencies read, RP1 */
IMPORT void	igt_pm_start( void );		/* RC6 and RPS as cmdline.txt says (igtrc6=, igtrps=) */
IMPORT void	igt_pm_tick( void );		/* from the 1ms look: the GT parked when idle */
IMPORT BOOL	igt_pm_irq( UW iir );		/* GT interrupt register 2, under the lock: TRUE, igt_pm_wake */
IMPORT void	igt_pm_wake( void );		/* the task woken, after the lock */
IMPORT INT	igt_pm_text( char *t, INT max );	/* the state, a line */
IMPORT void	igt_pm_boost( void *priv, INT delta );	/* T_GPUOPS boost: jobs waited for before they started */
IMPORT void	igt_pm_pin( BOOL on );		/* the frequency held at RP0, and let go (a task's) */
IMPORT void	igt_pm_interactive( void *priv );	/* T_GPUOPS interactive: a frame of the screen built */
IMPORT INT	igt_pm_now_text( char *t );	/* the frequency, heat and limits now, for a line (a task's; 160 bytes) */
IMPORT INT	igt_setting( CONST char *word, INT dflt );	/* "word=N" of cmdline.txt */

/* ---------------------------------------------------------------- igt_vm.c */
IMPORT ER	igt_vm_init( void );
IMPORT IGTVM	*igt_vm_create( BOOL kernel );
IMPORT void	igt_vm_destroy( IGTVM *vm );	/* freed, or kept while an engine holds it (under 'mtx') */
IMPORT void	igt_vm_reap( void );		/* those kept freed once no engine holds them (under 'mtx') */
IMPORT ER	igt_vm_map( IGTVM *vm, UD va, CONST UD *pa, UD npages );
IMPORT void	igt_vm_unmap( IGTVM *vm, UD va, UD npages );
IMPORT UD	igt_vm_lookup( IGTVM *vm, UD va );	/* the entry, for tests and the record */
IMPORT ER	igt_kva_alloc( UD npages, UW *p_va );
IMPORT void	igt_kva_free( UW va, UD npages );
IMPORT UD	igt_kva_free_pages( void );

/* The backend's address space operations for the common layer */
IMPORT ER	igt_bo_bind( void *priv, T_GPUBO *bo, UD npages, UW *p_offset );
IMPORT void	igt_bo_unbind( void *priv, UW offset, UD npages );
IMPORT ER	igt_as_create( void *priv, void **p_as );
IMPORT void	igt_as_destroy( void *priv, void *as );
IMPORT ER	igt_as_bind( void *priv, void *as, T_GPUBO *bo, UD npages, UW *p_va );
IMPORT void	igt_as_unbind( void *priv, void *as, UW va, UD npages );
IMPORT ER	igt_as_bind_at( void *priv, void *as, T_GPUBO *bo, UD npages, UD va );
IMPORT void	igt_as_unbind_at( void *priv, void *as, UD va, UD npages );

/* Contexts (igt.c) are freed with their space */
IMPORT void	igt_ctx_free( IGTCTX *c );

/* ---------------------------------------------------------------- igt_test.c, igt_compose.c */
IMPORT void	igt_test_start( void );
IMPORT ER	igt_compose_init( void );
IMPORT BOOL	igt_compose_check( void );
IMPORT INT	igt_compose_used( void );	/* 0 the processor, 1 the copy engine, 2 the render engine */

/* ---------------------------------------------------------------- igt_vdec.c */
IMPORT void	igt_vdec_start( void );		/* the H.264 decoder on the video engine: checked, then offered */

/* igt_pm.c: after a sleep of the machine */
IMPORT void	igt_pm_again( void );

#endif /* _DEVICE_GPU_INTEL_IGT_H_ */
