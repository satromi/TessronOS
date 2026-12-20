/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sys/file.h
 *	flock, beside what newlib's header gives (LOCK_SH, LOCK_EX, LOCK_NB,
 *	LOCK_UN): the open file's lock of the whole file (design 7.2).
 */

#ifndef __POSIX_SYS_FILE_H__
#define __POSIX_SYS_FILE_H__

#include_next <sys/file.h>

#ifdef __cplusplus
extern "C" {
#endif

int	flock( int fd, int op );

#ifdef __cplusplus
}
#endif

#endif /* __POSIX_SYS_FILE_H__ */
