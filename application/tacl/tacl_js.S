/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_js.S
 *	TACL: the JavaScript the program carries in itself (tacl_v8.cc).
 *	Assembled with -I application/tacl/js.
 */

	.section .rodata
	.p2align 4
	.global	tacl_js_rt
	.global	tacl_js_rt_end
tacl_js_rt:
	.incbin	"tacl_rt.js"
tacl_js_rt_end:
	.byte	0
