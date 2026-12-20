/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx.h
 *	Linux programs run as they are (design 5.10, peripheral_kernel/lx).
 *
 *	A Linux ELF program of the machine's architecture runs as it is:
 *	its system calls are Linux's, by Linux's numbers and structures,
 *	and never TessronOS's. Whether a program is one is the kernel's to
 *	find, from the program (design 5.10.2), whoever starts it. The
 *	kernel lays out its stack as Linux does (argc, argv, envp and the
 *	auxiliary vector) from the start-up argument. TS_SPN_LINUX (include/
 *	ts/psx.h) says the argument is in Linux's form: a T_LXARG followed
 *	by argc + envc strings, each ended by a 0 byte, the arguments first,
 *	then the environment, and the descriptors handed over (T_SPAWN.fds)
 *	its 0, 1, 2 and so on. Without it the argument is in the POSIX
 *	layer's form, and the kernel puts it in Linux's form for a Linux
 *	program, as it puts Linux's in the POSIX layer's for a TessronOS one.
 */

#ifndef __TS_LX_H__
#define __TS_LX_H__

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	UW	argc;			/* strings of argv */
	UW	envc;			/* strings of envp, after those of argv */
} T_LXARG;

#define LX_ARGC_MAX	4096		/* argv strings taken at most */
#define LX_ENVC_MAX	4096		/* envp strings taken at most */

#ifdef __cplusplus
}
#endif

#endif /* __TS_LX_H__ */
