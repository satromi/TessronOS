/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	program.ld
 *	Link script of a TessronOS program for x86-64 (design 6.2.2, 9.6).
 *
 *	The image is loaded at 0x40_0000, the base a process space gives to
 *	the program. Text and data are in separate pages so that the loader
 *	can make the text read only and executable and leave the data
 *	writable and non executable.
 */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

PROGRAM_BASE = 0x400000;
PAGE = 0x1000;

PHDRS
{
	text	PT_LOAD FLAGS(5);	/* R + X */
	note	PT_NOTE FLAGS(4);	/* the brand, .note.tessronos */
	rodata	PT_LOAD FLAGS(4);	/* R */
	data	PT_LOAD FLAGS(6);	/* R + W */
	stack	PT_GNU_STACK FLAGS(6);	/* R + W, never executable */
}

SECTIONS
{
	. = PROGRAM_BASE;

	/*
	 * The brand of a TessronOS program, first in the image: an ELF
	 * note named "TessronOS", type 1 (NT_TESSRONOS_ABI), whose 4 bytes
	 * are the version of the system call ABI (1, "tessronos-1"). The
	 * kernel starts an ELF without it as a Linux program, unless its
	 * object says otherwise (design 5.10.2).
	 */
	.note.tessronos : ALIGN(4) {
		LONG(10)
		LONG(4)
		LONG(1)
		BYTE(0x54) BYTE(0x65) BYTE(0x73) BYTE(0x73) BYTE(0x72) BYTE(0x6F)
		BYTE(0x6E) BYTE(0x4F) BYTE(0x53) BYTE(0x00) BYTE(0x00) BYTE(0x00)
		LONG(1)
	} :text :note

	.text : {
		*(.text.startup)
		*(.text .text.*)
	} :text

	. = ALIGN(PAGE);
	.rodata : {
		*(.rodata .rodata.*)
	} :rodata

	. = ALIGN(PAGE);
	.data : {
		*(.data .data.*)
		*(.got .got.plt)
	} :data

	.bss (NOLOAD) : {
		__bss_start = .;
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(8);
		__bss_end = .;
	} :data

	_end = .;

	/DISCARD/ : {
		*(.comment)
		*(.note.*)
		*(.eh_frame)
		*(.eh_frame_hdr)
	}
}
