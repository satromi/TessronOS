/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	limits.h
 *	newlib's, with the POSIX and BSD limits it leaves out (design 5.8.3)
 */

/*
 * GCC's limits.h reads its syslimits.h with "...", and that one's
 * #include_next <limits.h> for the system's limits.h then searches the
 * whole list again and comes back here. Passed on down from here (to
 * GCC's limits.h, which goes on to newlib's), so that newlib's is read
 * and MB_LEN_MAX is newlib's (the most bytes of a character in the
 * locales it has, as MB_CUR_MAX is at most) and not GCC's fallback 1.
 */
#if defined(__POSIX_LIMITS_H__) && defined(_GCC_NEXT_LIMITS_H)
#include_next <limits.h>
#endif

#ifndef __POSIX_LIMITS_H__
#define __POSIX_LIMITS_H__

#include_next <limits.h>
#include <sys/syslimits.h>

#ifndef PATH_MAX
#define PATH_MAX		1024
#endif
#ifndef _POSIX2_LINE_MAX
#define _POSIX2_LINE_MAX	2048
#endif
#ifndef LINE_MAX
#define LINE_MAX		2048
#endif
#ifndef _POSIX_NAME_MAX
#define _POSIX_NAME_MAX		14
#endif
#ifndef _POSIX_PATH_MAX
#define _POSIX_PATH_MAX		256
#endif
/*
 * Bytes of one name of a path, the nought not counted: the most a name
 * of the file systems takes in UTF-8 (FS_NAME_MAX, 255 UTF-16 units of
 * FAT, exFAT and NTFS), as struct dirent's d_name holds it. newlib's
 * 255 is replaced.
 */
#undef NAME_MAX
#define NAME_MAX		767
#ifndef NL_TEXTMAX
#define NL_TEXTMAX		2048
#endif
#ifndef NL_ARGMAX
#define NL_ARGMAX		9
#endif
#ifndef SIZE_T_MAX
#define SIZE_T_MAX		__SIZE_MAX__
#endif
#ifndef SSIZE_MAX
#define SSIZE_MAX		__LONG_MAX__
#endif
#ifndef _POSIX2_RE_DUP_MAX
#define _POSIX2_RE_DUP_MAX	255
#endif
#ifndef RE_DUP_MAX
#define RE_DUP_MAX		255
#endif
#ifndef ARG_MAX
#define ARG_MAX			( 256 * 1024 )
#endif
#ifndef CHILD_MAX
#define CHILD_MAX		1000
#endif
#ifndef OPEN_MAX
#define OPEN_MAX		256
#endif
#ifndef LOGIN_NAME_MAX
#define LOGIN_NAME_MAX		64
#endif
#ifndef PIPE_BUF
#define PIPE_BUF		512
#endif
#ifndef QUAD_MAX
#define QUAD_MAX		__LONG_LONG_MAX__
#define QUAD_MIN		( -__LONG_LONG_MAX__ - 1 )
#define UQUAD_MAX		( __LONG_LONG_MAX__ * 2ULL + 1 )
#endif
#ifndef _POSIX_ARG_MAX
#define _POSIX_ARG_MAX		4096
#endif
#ifndef _POSIX_TTY_NAME_MAX
#define _POSIX_TTY_NAME_MAX	9
#endif
#ifndef TTY_NAME_MAX
#define TTY_NAME_MAX		32
#endif
#ifndef HOST_NAME_MAX
#define HOST_NAME_MAX		255
#endif
#ifndef _POSIX_HOST_NAME_MAX
#define _POSIX_HOST_NAME_MAX	255
#endif
#ifndef _POSIX_SYMLOOP_MAX
#define _POSIX_SYMLOOP_MAX	8
#endif

#endif /* __POSIX_LIMITS_H__ */
