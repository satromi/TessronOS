/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sysdepend.h
 *	System-dependent definition (x86-64 core)
 */

#ifndef _SYSDEPEND_CPU_CORE_SYSDEPEND_
#define _SYSDEPEND_CPU_CORE_SYSDEPEND_

#include "bootinfo.h"
#include <tk/syslib.h>

/* Exception and interrupt entries (vector.S, dispatch.S) */
IMPORT void knl_dispatch_entry(void);		/* dispatch entry (int SVC_DISPATCH) */
IMPORT void knl_dispatch_to_schedtsk(void);	/* force dispatch (int SVC_FORCE_DISPATCH) */
IMPORT void knl_return_inthdr(void);		/* interrupt return path (vector.S) */
IMPORT void knl_syscall_entry(void);		/* SYSCALL (vector.S) */

IMPORT FP knl_intvec_tbl[N_INTVEC];		/* Interrupt vector table: TA_HLNG handlers */

/* Default handlers (exc_hdl.c) */
IMPORT void Default_Handler(UINT intno);	/* unregistered interrupt */

/* Boot information and timer (reset_main.c, sys_timer.c) */
IMPORT CONST T_BOOTINFO	*knl_bootinfo;		/* what the loader handed over (linear map) */
IMPORT UD	knl_kimg_pa;			/* where the kernel image is, physically */
IMPORT UD	knl_cntfrq;			/* time stamp counter frequency (Hz) */

/* Real time clock (rtc.c): UNIX seconds. E_NOSPT/E_IO/E_TMOUT when unavailable */
IMPORT ER	knl_rtc_read( UD *p_sec );
IMPORT ER	knl_rtc_write( UD sec );

/*
 * Memory as the loader's map says (reset_main.c): the RAM ranges for
 * the page allocator, and what in them stays the firmware's or the
 * loader's. The same names as the device tree's on the other
 * architecture, which the common parts read.
 */
#define KNL_MAX_MEMRANGE	64
#define KNL_MAX_MEMRSV		64
#define KNL_MAX_CPU		CNF_MAX_PRCID
#define KNL_BOOTARGS_LEN	BI_CMDLINE_LEN

typedef struct {
	UD	start;		/* physical start address */
	UD	size;		/* bytes */
} T_MEMRANGE;

IMPORT T_MEMRANGE knl_mem_range[KNL_MAX_MEMRANGE];
IMPORT INT	knl_mem_range_n;
IMPORT T_MEMRANGE knl_mem_rsv[KNL_MAX_MEMRSV];
IMPORT INT	knl_mem_rsv_n;
IMPORT UB	knl_bootargs[KNL_BOOTARGS_LEN];	/* the ESP's cmdline.txt */

/*
 * There is no device tree on a PC (ACPI says what it says instead). The
 * names the common parts read stay, empty: knl_dtb_addr is 0 and
 * knl_dtb_prop finds nothing. knl_dtb_fb is the screen of the loader,
 * whose pages the page allocator keeps out of use like the firmware's
 * screen of the other architecture.
 */
#define KNL_FB_FORMAT_LEN	16

typedef struct {
	UD	pa;		/* where the pixels are, physically */
	UD	size;		/* bytes */
	UW	width;
	UW	height;
	UW	stride;		/* bytes from one row to the next */
	UB	format[KNL_FB_FORMAT_LEN];	/* "x8r8g8b8", "x8b8g8r8" */
} T_DTBFB;

IMPORT UBINT	knl_dtb_addr;
IMPORT UD	knl_dtb_size;
IMPORT T_DTBFB	knl_dtb_fb;
IMPORT CONST UB	*knl_dtb_prop( CONST char *path, CONST char *prop, INT *p_len );
IMPORT UW	knl_dtb_u32( CONST char *path, CONST char *prop, UW dflt );

/* The screen console (x64/fbcon.c) */
IMPORT void	knl_fbcon_init( CONST T_BOOTINFO *bi );
IMPORT void	knl_fbcon_stop( void );
IMPORT void	knl_fbcon_resume( void );
IMPORT void	knl_fbcon_stage( CONST char *s );	/* the step of the start-up, in the band at the top */
IMPORT CONST UB	*knl_fbcon_last_stage( void );
IMPORT void	knl_fbcon_tail( void );		/* the console's last lines, under the report of a stop */
IMPORT void	knl_fbcon_early_exc( UW vec, UD rip, UD cr2, UD err );	/* an exception before the console: drawn and kept */
IMPORT void	knl_fbcon_pin( CONST UB *line );	/* a line kept under the band, whatever the console says after it */
IMPORT void	knl_fbcon_repaint( void );	/* the screen cleared: the red band, the lines kept, the console's last lines */
IMPORT void	knl_exc_stop_all( void );	/* exc_hdl.c: the machine stopped once the records are written */
IMPORT void	knl_bootlog_stopped( CONST char *why );	/* bootlog.c: the records written at once by its task */

/* MMU (mmu.c) */
IMPORT UD	knl_pt_l0_k_pa;			/* the kernel's PML4 (the loader's, its low half emptied) */
IMPORT void	knl_mmu_init( void );		/* the kernel's tables taken over */
IMPORT void	knl_mmu_cpu_init( void );	/* each processor: PAT, NX, global pages, PCID */
IMPORT void	*knl_dev_va( UBINT pa );	/* device window address of a physical register block */
IMPORT void	knl_dev_set_wc( UD pa, UD size );	/* that part of the window write-combining */
IMPORT BOOL	knl_dev_fault( UBINT va );	/* a fault in the window: its gigabyte mapped */
IMPORT ER	knl_pt_map( UD l0_pa, UBINT va, UD pa, UD size, UD attr );	/* 4KB page mappings */
IMPORT ER	knl_pt_unmap( UD l0_pa, UBINT va, UD size );
IMPORT UD	knl_pt_lookup( UD l0_pa, UBINT va );	/* PA of a page mapping, ~0 if none */
IMPORT UD	knl_pt_entry( UD l0_pa, UBINT va );	/* the page's entry, 0 if none */
IMPORT UBINT	knl_pt_next( UD l0_pa, UBINT va, UBINT end );	/* first mapped page in [va, end), or end */
IMPORT BOOL	knl_dev_mapped( UD pa );	/* the device window shows pa now */
IMPORT BOOL	knl_tlb_nmi( void );		/* NMI: what this processor was asked to drop, dropped; FALSE: not for that */

/*
 * Copy on write (space.c, design 5.10.6): bits of a page's entry the
 * MMU ignores (52-58 without protection keys). PTE_SW_COW: the page is
 * mapped by another space as well since fork and is copied before it
 * is written; PTE_SW_COWW: it was writable, and is again once copied.
 */
#define PTE_SW_COW		U64(0x0100000000000000)	/* bit 56 */
#define PTE_SW_COWW		U64(0x0200000000000000)	/* bit 57 */
#define PTE_SET_RO(e)		( (e) & ~PTE_RW )
#define PTE_SET_RW(e)		( (e) | PTE_RW )
IMPORT void	knl_tlb_flush_va( UBINT va );
IMPORT void	knl_pt_prune( UD l0_pa, UBINT va, UD size );	/* tables left empty under it taken out (user half) */
IMPORT BOOL	knl_pt_reclaim( void );			/* those taken out given back once safe; TRUE: some wait */
IMPORT UW	knl_pt_pruned( INT *p_waiting );	/* tables taken out so far (the tests) */
IMPORT void	knl_icache_sync( UBINT va, UD size );	/* written instructions made fetchable */
IMPORT void	knl_mmu_space_init_root( UD l0_pa );	/* a new PML4: the kernel's half copied in */
IMPORT void	knl_mmu_space_drop( UD ttbr0 );		/* a space to be freed taken off every processor */
IMPORT void	knl_tlb_shootdown( UINT pcid, UBINT va, BOOL all );	/* the others drop it too */
IMPORT void	knl_tlb_note( UD ttbr0 );	/* the dispatcher: a task of this space about to run here (mmu.c) */

/*
 * The instruction fetch is coherent with the stores of every processor
 * on x86-64: a program's pages written through the linear map are seen
 * as they are. Only the pipeline of a processor that may have fetched
 * the old bytes needs a serializing instruction, which every return to
 * a process makes (IRET, or the CR3 change before SYSRET).
 */
Inline void knl_icache_sync_all( void )
{
	Asm("" ::: "memory");
}

/* Nothing to clean for the instruction fetch: it sees the stores as they are */
Inline void knl_dcache_clean_pou( UBINT va, UD size )
{
	(void)va;
	(void)size;
}

/*
 * The root of a process space as the MMU takes it (CR3): the physical
 * address of its PML4 and its PCID in bits 11:0. The kernel keeps that
 * value for each space and each task (ttbr0) and finds the space's
 * PCID again in it. A processor without PCIDs (CR4.PCIDE clear) reads
 * bits 11:0 as the cache bits of the PML4: the root then has the PCID
 * in bits 63:52 instead, which the dispatcher drops before it loads
 * CR3, and each change of CR3 empties the TLB of the old space.
 */
#define MMU_ASID_MAX	4095
#define MMU_ROOT_PA	U64(0x000FFFFFFFFFF000)

IMPORT BOOL	knl_pcid_on;			/* CR4.PCIDE set (mmu.c) */

Inline UD knl_mmu_space_root( UD l0_pa, UINT asid )
{
	return knl_pcid_on ? ( l0_pa | ( (UD)asid & MMU_ASID_MAX ) )
			   : ( l0_pa | ( (UD)asid << 52 ) );
}

Inline UINT knl_mmu_root_asid( UD root )
{
	return (UINT)( knl_pcid_on ? ( root & MMU_ASID_MAX ) : ( root >> 52 ) );
}

/* What is loaded into CR3 for a root (the dispatcher) */
Inline UD knl_mmu_root_cr3( UD root )
{
	return knl_pcid_on ? root : ( root & MMU_ROOT_PA );
}

Inline UINT knl_mmu_asid_top( void )
{
	return MMU_ASID_MAX;
}

/* Every processor's TLB entries of the ASID dropped (the space's tables are gone) */
Inline void knl_tlb_flush_asid( UINT asid )
{
	knl_tlb_shootdown(asid, 0, TRUE);
}

/* The machine of the programs the loader takes (ELF e_machine: EM_X86_64) */
#define KNL_ELF_MACHINE	62

/*
 * Task context block
 */
typedef struct {
	void	*ssp;		/* System stack pointer */
	UD	ttbr0;		/* process space (CR3 value with PCID); knl_ttbr0_null for kernel tasks */
	void	*usp;		/* initial user stack pointer (tasks of protection level 2/3) */
	void	*ustk;		/* user stack area base (NULL: none) */
	UD	ustk_npages;
	UD	fsbase;		/* TLS pointer (FS base) while not running */
	UD	uframe;		/* knl_tsk_set_uframe set its frame: tk_sta_tsk keeps it */
	/*
	 * lx: bit 0 a Linux program's task, bit 2 a signal for it to look
	 * at before it goes back to user mode (knl_lx_uret, vector.S)
	 */
	UD	lx;
} CTXB;

/*
 * Per-processor data (design 8.2). The GS base of each processor in the
 * kernel points at its own element, which starts with a pointer to
 * itself (knl_pcpu reads it with one load) and its prcid (spinlock.c
 * reads that). The fields replace the single-processor globals
 * knl_ctxtsk, knl_schedtsk, knl_dispatch_disabled, knl_taskindp,
 * knl_cur_ttbr0 and knl_fpu_ctx (macros in kernel.h / cpu_status.h).
 */
#define PC_OFFLINE	0
#define PC_BOOTING	1
#define PC_ONLINE	2
#define PC_STOPPED	3

/* What the lockup checks keep of a processor (lockup.c) */
typedef struct {
	volatile UD	beat;		/* the counter at its last timer interrupt (0: not started) */
	volatile UD	beats;
	/* where the last interrupt found it */
	volatile UD	s_pc, s_lr, s_sp, s_spsr, s_at;
	volatile ID	s_tsk;
	/* the spin lock it waits for too long (lk_spin_stall) */
	T_SPLOCK * volatile w_lock;
	volatile UBINT	w_pc;
	volatile UD	w_since;
	UW		w_told;
	BOOL		reported;	/* told it stopped: until it beats again */
	UD		rep_at;
	volatile BOOL	dump_req;	/* SGI_LOCKUP: say where you are */
	volatile BOOL	dump_done;
	volatile BOOL	nmi_req;	/* the same asked by NMI */
	volatile BOOL	nmi_done;
	volatile BOOL	halted;		/* stopped by an exception in the kernel */
	volatile BOOL	in_hook;
	volatile BOOL	mute;		/* the tests: looks stopped */
} T_LKCPU;

/*
 * What the idle states keep of a processor (kernel/sysdepend/x64/cpuidle.c):
 * the selection's history and each state's use. IDLE_ST_N is the polling
 * state and the most states of a table.
 */
#define IDLE_ST_N	9
#define IDLE_BUCKETS	6
#define IDLE_INTERVALS	8

typedef struct {
	UW	gen;			/* the settings this processor applied (cpuidle.c) */
	BOOL	needs_update;
	BOOL	tick_stopped;		/* the emulated tick is stopped until it leaves idle */
	BOOL	tick_wakeup;		/* the last sleep ended by that tick */
	UD	ctxsw_at;		/* its ctxsw_cnt when it last chose */
	UD	next_timer_ns;
	UW	bucket;
	UW	correction[IDLE_BUCKETS];
	UW	intervals[IDLE_INTERVALS];
	INT	interval_ptr;
	INT	last_idx;
	UD	last_res_ns;		/* 0: the state was not entered */
	BOOL	poll_limited;		/* the polling state ended on its time limit */
	UW	wake_tmr[3];		/* its timer's interrupts while idle: the tick, the lockup period, the system timer (apic.c) */
	UW	wake_tmr_last[3];
	UW	wake_none, wake_none_last;	/* sleeps ended with no interrupt pending (cpuidle.c, idlelog=1) */
	UD	usage[IDLE_ST_N];
	UD	time_ns[IDLE_ST_N];
	UD	above[IDLE_ST_N];
	UD	below[IDLE_ST_N];
} T_IDLECPU;

#define PT_BATCHES	4		/* page tables taken out, waiting to be given back (mmu.c) */

typedef struct {
	UW	reserved0;
	UD	rsp0;		/* the system stack of the task when it entered from user mode */
	UD	rsp1, rsp2;
	UD	reserved1;
	UD	ist[7];
	UD	reserved2;
	UH	reserved3;
	UH	iopb;
} __attribute__((packed)) T_TSS;

typedef struct pcpu {
	struct pcpu *self;		/* this element (GS base + 0) */
	ID	prcid;			/* 1..CNF_MAX_PRCID (GS base + 8) */
	UINT	state;			/* PC_* */
	UD	mpidr;			/* the Local APIC ID */
	struct task_control_block *ctxtsk;	/* task in execution (NULL: idle) */
	struct task_control_block *schedtsk;	/* task to execute */
	INT	dispatch_disabled;	/* DDS_* */
	W	taskindp;		/* task independent part nesting */
	UD	cur_ttbr0;		/* CR3 installed */
	struct task_control_block *fpu_ctx;	/* task owning the x87/SSE/AVX state */
	void	*tmp_stack;		/* dispatcher/idle stack (top) */
	void	*irq_stack;		/* interrupt stack (top) */
	UD	ctxsw_cnt;		/* context switches */
	UD	ipi_cnt;		/* SGI_DISPATCH received */
	UD	user_rsp;		/* the user's rsp at SYSCALL, until it is in the frame */
	UD	kstack;			/* the running task's system stack top (= tss.rsp0) */
	volatile UD tlb_req;		/* SGI_TLB: what to drop (mmu.c) */
	volatile UW tlb_ack;
	UW	apic_id;
	/*
	 * What each part of the kernel keeps of a processor, here rather
	 * than in arrays of CNF_MAX_PRCID, so that only the processors
	 * found take memory
	 */
	UW	tlb_seen;		/* its tlb_ack when asked (mmu.c) */
	/*
	 * The process spaces (their PML4's address) whose translations it may
	 * hold: those it ran a task of since it last dropped all its own
	 * (mmu.c, knl_tlb_note). A change in a space's user half is asked of
	 * these processors only. tlb_spn beyond TLB_SP_N: any space.
	 */
#define TLB_SP_N	16
	UD	tlb_sp[TLB_SP_N];
	volatile UW tlb_spn;
	volatile UW tlb_flushes;	/* times it dropped all its own */
	UW	tlb_flushes_seen;	/* tlb_flushes when the list was last made again */
	UD	sync_seen;		/* its ipi_cnt when asked (knl_sync_cores) */
	UD	pt_seen[PT_BATCHES];	/* its ctxsw_cnt when a batch of tables was taken out (mmu.c) */
	struct task_control_block *acct_tsk;	/* the task it is charging (smp.c) */
	UD	acct_at;
	UD	acct_busy;		/* counts spent running tasks */
	struct task_control_block *sch_task;	/* the scheduler's choice for it, under the lock */
	UD	apic_sys_dl;		/* its timer's deadlines (apic.c) */
	UD	apic_lk_dl;
	UD	apic_idle_dl;		/* the emulated tick of the idle states (cpuidle.c) */
	volatile BOOL apic_idle_got;	/* that tick woke it */
	T_IDLECPU idle;
	volatile BOOL exc_saying;	/* telling an exception (exc_hdl.c) */
	UW	core_key;		/* the APIC ID above the threads' bits: same for the threads of a core */
	UW	pkg_key;		/* above the cores' bits: same for one package */
	UW	id_sig;			/* what it says of itself (cpu_note, smp.c): CPUID 1 EAX */
	UW	id_7b, id_7c, id_7d;	/* CPUID 7 */
	UW	id_addr;		/* CPUID 80000008h EAX: virtual and physical address bits */
	UW	id_xsave;		/* CPUID 0Dh EBX: the bytes its XSAVE takes */
	UB	id_kind;		/* CPUID 1Ah: 0x40 a performance core, 0x20 an efficient one, 0 not hybrid */
	T_LKCPU	lk;
	T_SPHELD spin_held[SPIN_HELD_N];	/* the spin locks it holds, for the lockup report */
#if KLK_FINE
	T_KLKCPU klk;			/* the kernel's locks it holds (klk.c) */
	T_PRCSET ipi_due;		/* the processors to be told, once the scheduler's lock is let go */
#endif
	UB	gdt[8 * 8] __attribute__((aligned(16)));	/* its own GDT: the segments and its TSS */
	T_TSS	tss;
	UB	ist_stack[3][IST_STACK_SIZE] __attribute__((aligned(16)));
} T_PCPU;

/*
 * The processors' data: PRC 1's from the start (knl_pcpu_boot), each
 * other's taken as it is started. knl_pcpu_p[i] is PRC i+1's, for i
 * below knl_num_prc.
 */
IMPORT T_PCPU	knl_pcpu_boot;
IMPORT T_PCPU	*knl_pcpu_p[];
IMPORT INT	knl_num_prc;			/* processors online */

Inline T_PCPU *knl_pcpu_of( INT i )
{
	return knl_pcpu_p[i];
}

/*
 * The task this processor runs, read in one instruction relative to the
 * GS base: a task moved to another processor between two instructions
 * (the T_PCPU's address, then its ctxtsk) would read the other
 * processor's task; one instruction cannot be split so
 */
Inline struct task_control_block *knl_self_ctxtsk( void )
{
	struct task_control_block *t;

	Asm( "movq %%gs:%c1, %0" : "=r"(t) : "i"(__builtin_offsetof(T_PCPU, ctxtsk)) );
	return t;
}

Inline T_PCPU *knl_pcpu( void )
{
	T_PCPU	*p;

	Asm("movq %%gs:0, %0" : "=r"(p));
	return p;
}

/* Multiprocessor support (smp.c) */
IMPORT UINT	knl_lock_kernel( void );		/* big kernel lock: DI + lock, re-entrant per processor */
IMPORT void	knl_unlock_kernel( UINT intsts );	/* unlock + restore interrupts */
IMPORT void	knl_unlock_kernel_keep( void );		/* unlock, interrupts stay as they are */
IMPORT BOOL	knl_kernel_locked( void );
IMPORT void	knl_reschedule( void );			/* assign ready tasks to processors */
IMPORT struct task_control_block *knl_dispatch_pick( void );	/* dispatcher: take schedtsk under the lock */
IMPORT void	knl_acct_leave( void );			/* dispatcher: the task that ran charged its time */
IMPORT void	knl_send_ipi( CONST T_PRCSET *prcs, UINT sgino );
IMPORT void	knl_send_ipi_one( INT i, UINT sgino );	/* to processor i (PRC i+1) */
IMPORT void	knl_send_ipi_others( UINT sgino );	/* to every processor online but this one */
IMPORT void	knl_sync_cores( UD ttbr0 );		/* the others running in a space take an interrupt */
IMPORT void	knl_smp_init_primary( void );
IMPORT void	knl_smp_init_interrupt( void );
IMPORT void	knl_smp_start_secondaries( void );
IMPORT void	knl_cpu_init( T_PCPU *pc );		/* this processor's GDT, TSS, IDT, GS base (smp.c) */

/*
 * smp.c: the big kernel lock, for the lockup report: its holder (a PRC
 * ID, 0 none), where and when it was taken and how many times
 */
IMPORT T_SPLOCK	knl_klock;
IMPORT volatile ID	knl_klock_holder;
IMPORT volatile UBINT	knl_klock_pc;
IMPORT volatile UD	knl_klock_since;
IMPORT volatile UD	knl_klock_count;

/* smp.c: the other processors stopped, and started again after a sleep of the machine */
IMPORT INT	knl_stop_others( void );
IMPORT BOOL	knl_smp_stop_nmi( void );
IMPORT UD	knl_smp_wake_vector( void (*entry)( INT ) );
IMPORT void	knl_smp_wake_others( void );

/* interrupt.c: the IDT filled, and taken by this processor */
IMPORT void	knl_idt_init( void );
IMPORT void	knl_idt_load( void );

/* Local APIC and IOAPIC (apic.c) */
IMPORT void	knl_apic_init( void );			/* the boot processor's, and the IOAPICs */
IMPORT void	knl_apic_cpu_init( void );		/* this processor's Local APIC */
IMPORT UW	knl_apic_id( void );
IMPORT void	knl_apic_send( UW apic_id, UW vec, UW mode );	/* an interrupt to another processor */
IMPORT void	knl_apic_eoi( void );
IMPORT void	knl_apic_timer_deadline( UD tsc );	/* the system timer's expiry, 0: none */
IMPORT void	knl_apic_timer_isr( UINT intno, UW iar );
IMPORT BOOL	knl_x2apic_on;
#define APIC_DM_FIXED	0x000
#define APIC_DM_NMI	0x400
#define APIC_DM_INIT	0x500
#define APIC_DM_SIPI	0x600

/* The processor's priority class and the vectors waiting (apic.c) */
IMPORT void	knl_apic_set_tpr( UW tpr );
IMPORT UW	knl_apic_get_tpr( void );
IMPORT BOOL	knl_apic_pending( UINT vec );
IMPORT BOOL	knl_apic_any_pending( void );

/*
 * The inputs of the IOAPICs (apic.c): masked, their trigger and
 * polarity, kept over a sleep of the machine
 */
IMPORT void	knl_ioapic_mask( UINT gsi, BOOL mask );
IMPORT void	knl_ioapic_mode( UINT gsi, UINT mode );
IMPORT INT	knl_ioapic_save( UW *buf, INT max );
IMPORT void	knl_ioapic_restore( CONST UW *buf );

/*
 * This processor's timer besides the system timer's expiry (apic.c):
 * the lockup checks' period, the tick of the idle states
 */
IMPORT void	knl_apic_lk_arm( UD period );
IMPORT void	(*knl_apic_lk_hook)( void );
IMPORT void	knl_apic_idle_tick( UD tsc );
IMPORT UD	knl_apic_next_event( void );

/* Around a sleep of the machine (apic.c) */
IMPORT void	knl_apic_sleep_quiet( void );
IMPORT void	knl_apic_wake_init( void );

/*
 * The interrupts that ended an idle state, by vector, and of the
 * timer's by their reason (apic.c)
 */
IMPORT volatile UW	knl_idle_irq[256];
IMPORT volatile UW	knl_idle_tmr[3];

/* cpuclk.c: the clock sampled, from this processor's timer interrupt */
IMPORT void	knl_cpu_freq_tick( ID prcid );

/* ACPI tables (kernel/sysdepend/acpi) */
#include "../../../acpi/acpi.h"

/* Finding the machine stopped (lockup.c, design 4.7) */
IMPORT void	knl_lockup_cpu_init( void );
IMPORT void	knl_lockup_init_interrupt( void );
IMPORT void	knl_lockup_arm( void );			/* the checks begin */
IMPORT BOOL	knl_wdog_hw_feed( UW ms );		/* the board's watchdog: reset ms from now; FALSE: none */
IMPORT void	knl_wdog_hw_stop( void );
IMPORT void	knl_lockup_say_task( CONST char *pre, struct task_control_block *t );	/* urgent output */
IMPORT void	knl_lockup_say_frames( CONST char *pre, UBINT fp );

/* TCB system dependent initialization/finalization (called by tk_cre_tsk / task deletion) */
#define DEFINE_TSK_SYSDEPEND
IMPORT ER	knl_tcb_sysdep_cre( TCB *tcb, CONST T_CTSK *pk_ctsk );
IMPORT ER	knl_tcb_sysdep_del( TCB *tcb );

/* User stack size and process space of the next user task (cpu_cntl.c) */
IMPORT UD	knl_ustack_size;
IMPORT void	knl_set_ustack_size( UD size );
IMPORT ER	knl_tsk_set_space( ID tskid, UD ttbr0 );
IMPORT UD	knl_tsk_ustack_top( ID tskid );
IMPORT ER	knl_tsk_set_lx( ID tskid, BOOL on );
IMPORT void	knl_tsk_exec_space( UD ttbr0, void *ustk, UD npages, void *usp );
IMPORT ER	knl_tsk_set_ustart( ID tskid, UD sp );

/* The x87/SSE/AVX state (cpu_cntl.c): XSAVE when there is, else FXSAVE */
IMPORT UW	knl_xsave_size;			/* bytes of a task's area, 64 aligned */
IMPORT BOOL	knl_xsave_on;
IMPORT UD	knl_xcr0;
IMPORT void	knl_fpu_cpu_init( void );

/* Supervisor mode access prevention: the way to the user pages (cpu_uaccess.h) */
#include "cpu_uaccess.h"

#endif /* _SYSDEPEND_CPU_CORE_SYSDEPEND_ */
