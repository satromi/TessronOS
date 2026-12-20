/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	frame.h
 *	Assembler macros for the exception entry frame (see cpu_task.h).
 *	Frame layout (offsets from SP after SAVE_EXC_FRAME):
 *	  0..151 x0-x18, 152 x29, 160 x30, 168 ELR_EL1, 176 SPSR_EL1,
 *	  184 SP_EL0, 192 TPIDR_EL0, 200 pad
 */

#ifndef _SYSDEPEND_CPU_CORE_FRAME_
#define _SYSDEPEND_CPU_CORE_FRAME_

#define SSF_EXC_SIZE	208
#define SSF_CALLEE_SIZE	80

#define SSF_OFF_X29	152
#define SSF_OFF_ELR	168
#define SSF_OFF_SPSR	176
#define SSF_OFF_SP_EL0	184

	.macro	SAVE_EXC_FRAME
	sub	sp, sp, #SSF_EXC_SIZE
	stp	x0, x1, [sp, #0]
	stp	x2, x3, [sp, #16]
	stp	x4, x5, [sp, #32]
	stp	x6, x7, [sp, #48]
	stp	x8, x9, [sp, #64]
	stp	x10, x11, [sp, #80]
	stp	x12, x13, [sp, #96]
	stp	x14, x15, [sp, #112]
	stp	x16, x17, [sp, #128]
	str	x18, [sp, #144]
	stp	x29, x30, [sp, #152]
	mrs	x0, elr_el1
	mrs	x1, spsr_el1
	stp	x0, x1, [sp, #168]
	mrs	x0, sp_el0
	mrs	x1, tpidr_el0
	stp	x0, x1, [sp, #184]
	.endm

	.macro	RESTORE_EXC_FRAME_ERET
	ldp	x0, x1, [sp, #184]
	msr	sp_el0, x0
	msr	tpidr_el0, x1
	ldp	x0, x1, [sp, #168]
	msr	elr_el1, x0
	msr	spsr_el1, x1
	ldp	x29, x30, [sp, #152]
	ldr	x18, [sp, #144]
	ldp	x16, x17, [sp, #128]
	ldp	x14, x15, [sp, #112]
	ldp	x12, x13, [sp, #96]
	ldp	x10, x11, [sp, #80]
	ldp	x8, x9, [sp, #64]
	ldp	x6, x7, [sp, #48]
	ldp	x4, x5, [sp, #32]
	ldp	x2, x3, [sp, #16]
	ldp	x0, x1, [sp, #0]
	add	sp, sp, #SSF_EXC_SIZE
	eret
	.endm

	.macro	SAVE_CALLEE_REGS
	sub	sp, sp, #SSF_CALLEE_SIZE
	stp	x19, x20, [sp, #0]
	stp	x21, x22, [sp, #16]
	stp	x23, x24, [sp, #32]
	stp	x25, x26, [sp, #48]
	stp	x27, x28, [sp, #64]
	.endm

	.macro	RESTORE_CALLEE_REGS
	ldp	x19, x20, [sp, #0]
	ldp	x21, x22, [sp, #16]
	ldp	x23, x24, [sp, #32]
	ldp	x25, x26, [sp, #48]
	ldp	x27, x28, [sp, #64]
	add	sp, sp, #SSF_CALLEE_SIZE
	.endm

/*
 * A Linux program's task keeps its x19-x28 in its TCB (CTXB.ucallee)
 * where the kernel may read or set them: system calls, faults and the
 * signals taken on the way back to EL0. These need offset.h.
 */
	.macro	LX_SAVE_UCALLEE reg
	stp	x19, x20, [\reg, #0]
	stp	x21, x22, [\reg, #16]
	stp	x23, x24, [\reg, #32]
	stp	x25, x26, [\reg, #48]
	stp	x27, x28, [\reg, #64]
	.endm

/*
 * x19-x28 set for the running task to go on with (rt_sigreturn, execve,
 * a signal's handler): CTXB.lx bit 1, cleared so that a bit another
 * processor sets meanwhile (bit 2) is kept. x1-x4 are lost.
 */
	.macro	LX_LOAD_UCALLEE
	mrs	x2, tpidr_el1
	ldr	x2, [x2, #PCPU_ctxtsk]
	ldr	x1, [x2, #(TCB_tskctxb + CTXB_lx)]
	tbz	x1, #1, 8f
	add	x3, x2, #(TCB_tskctxb + CTXB_lx)
7:	ldxr	x1, [x3]
	and	x1, x1, #~2
	stxr	w4, x1, [x3]
	cbnz	w4, 7b
	add	x1, x2, #(TCB_tskctxb + CTXB_ucallee)
	ldp	x19, x20, [x1, #0]
	ldp	x21, x22, [x1, #16]
	ldp	x23, x24, [x1, #32]
	ldp	x25, x26, [x1, #48]
	ldp	x27, x28, [x1, #64]
8:
	.endm

/*
 * The frame at sp about to go back to EL0, outside any interrupt and
 * with dispatching allowed: a Linux program's task with a signal to
 * look at (CTXB.lx bit 2) takes it first; knl_lx_uret rewrites the
 * frame and may set x19-x28. x0-x4 are lost (the frame holds them).
 */
	.macro	LX_URET_CHK
	ldr	x0, [sp, #SSF_OFF_SPSR]
	tst	x0, #0x1f			/* M[4:0] 0: EL0t */
	b.ne	9f
	mrs	x2, tpidr_el1
	ldr	x2, [x2, #PCPU_ctxtsk]
	cbz	x2, 9f
	ldr	x1, [x2, #(TCB_tskctxb + CTXB_lx)]
	tbz	x1, #2, 9f
	add	x1, x2, #(TCB_tskctxb + CTXB_ucallee)
	LX_SAVE_UCALLEE x1
	mov	x0, sp
	bl	knl_lx_uret			/* returns with interrupts masked */
	LX_LOAD_UCALLEE
9:
	.endm

#endif /* _SYSDEPEND_CPU_CORE_FRAME_ */
