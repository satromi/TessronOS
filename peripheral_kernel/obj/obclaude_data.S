/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obclaude_data.S
 *	The text obclaude.c puts in /etc/claude-code/CLAUDE.md, as the
 *	source tree holds it (etc/claude-code/CLAUDE.md). The path is from
 *	build_make, where make runs.
 */

	.section .rodata.obclaude, "a"

	.balign	8
	.global	knl_ob_claude_md
	.global	knl_ob_claude_md_end
knl_ob_claude_md:
	.incbin	"../etc/claude-code/CLAUDE.md"
knl_ob_claude_md_end:
