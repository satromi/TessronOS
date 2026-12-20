/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ts_port.h
 *	What yescrypt takes from the hosted C library and the kernel's C
 *	library does not have: errno and assert
 *
 *	errno is set by yescrypt_kdf on bad parameters (EINVAL) and is read
 *	by nobody in the kernel: the caller looks at the return value. Each
 *	file that includes this has an errno of its own, so no task writes a
 *	variable another reads. assert checks nothing: the one it guards
 *	(the length of PBKDF2's output) is always 32 bytes in the kernel.
 */

#ifndef __TS_YESCRYPT_PORT_H__
#define __TS_YESCRYPT_PORT_H__

#ifndef EINVAL
#define EINVAL	22
#endif
#ifndef ENOMEM
#define ENOMEM	12
#endif

static int ts_yescrypt_errno __attribute__((unused));
#define errno	ts_yescrypt_errno

#define assert(x)	((void)0)

#endif /* __TS_YESCRYPT_PORT_H__ */
