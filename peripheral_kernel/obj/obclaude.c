/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obclaude.c
 *	/etc/claude-code/CLAUDE.md, the instructions Claude Code reads on
 *	Linux before any of a person's own (design 5.10.16): how objects
 *	and links are, and the rules for writing the xmlTAD of a document,
 *	a figure or a setting through a Linux program.
 *
 *	The text is part of the kernel (obclaude_data.S takes it from the
 *	source tree), so a new system, the update packages included, brings
 *	a new text with it. A task of the kernel's puts it, once the system
 *	volume is there, as /etc/passwd is put (obpasswd.c): /etc/claude-code
 *	is a plain object of links in /etc, CLAUDE.md an object of the
 *	file's form in it, both owned by the system. The file is r--r--r--
 *	and the box r-xr-xr-x, so that nobody but the system writes or
 *	takes away either. The file is written only when what the volume
 *	holds is not the text, and the task ends once it is there; when "/"
 *	cannot be written yet, it tries again each second.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/fs.h>
#include "obj.h"

#define CC_RETRY	1000		/* ms before trying again when /etc cannot be written */
#define CC_TRIES	600		/* tries before giving up: ten minutes */

#define CC_ETC		"/etc"
#define CC_DIR		"/etc/claude-code"
#define CC_FILE		"/etc/claude-code/CLAUDE.md"
#define CC_FMODE	0444
#define CC_DMODE	0555
#define CC_CHUNK	512

IMPORT CONST UB	knl_ob_claude_md[];	/* obclaude_data.S */
IMPORT CONST UB	knl_ob_claude_md_end[];

LOCAL BOOL	cc_started = FALSE;

/* The permission bits path has, or -1 when it is not there */
LOCAL INT cc_mode( CONST char *path )
{
	T_FSTAT	st;

	if ( fs_stat(path, &st) < EX_OK ) return -1;
	return (INT)( st.mode & 0777 );
}

/* Whether path holds the len bytes of t and nothing else */
LOCAL BOOL cc_file_is( CONST char *path, CONST UB *t, INT len )
{
	UB	b[CC_CHUNK];
	INT	fd, n, at = 0, i;
	BOOL	same = TRUE;

	fd = fs_open(path, O_RDONLY);
	if ( fd < 0 ) return FALSE;
	for ( ;; ) {
		n = fs_read(fd, b, sizeof(b));
		if ( n <= 0 ) {
			if ( n < 0 ) same = FALSE;
			break;
		}
		if ( at + n > len ) {
			same = FALSE;
			break;
		}
		for ( i = 0; i < n; i++ ) {
			if ( b[i] != t[at + i] ) {
				same = FALSE;
				break;
			}
		}
		if ( !same ) break;
		at += n;
	}
	(void)fs_close(fd);
	return (BOOL)( same && at == len );
}

/* The whole of t into path: made writable first, then read only again */
LOCAL ER cc_write( CONST char *path, CONST UB *t, INT len )
{
	INT	fd, w;
	ER	er = E_OK;

	if ( cc_mode(path) >= 0 ) (void)fs_chmod(path, 0644);
	fd = fs_open_mode(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if ( fd < 0 ) return (ER)fd;
	w = fs_write(fd, t, (SZ)len);
	if ( w < 0 ) {
		er = (ER)w;
	} else if ( w != len ) {
		er = EX_IO;
	}
	(void)fs_close(fd);
	if ( er < E_OK ) return er;
	return fs_chmod(path, CC_FMODE);
}

/* /etc/claude-code/CLAUDE.md as the kernel holds it: E_OK, or an error to try again for */
LOCAL ER cc_put( void )
{
	CONST UB	*t = knl_ob_claude_md;
	INT		len = (INT)( knl_ob_claude_md_end - knl_ob_claude_md );
	ER		er;

	er = fs_mkdir(CC_ETC);
	if ( er < EX_OK && er != EX_EXIST ) return er;
	er = fs_mkdir(CC_DIR);
	if ( er < EX_OK && er != EX_EXIST ) return er;
	if ( !cc_file_is(CC_FILE, t, len) ) {
		er = cc_write(CC_FILE, t, len);
		if ( er < E_OK ) return er;
		DLOG(OB, (UB *)"claude: %s written (%d bytes)\n", CC_FILE, len);
	} else if ( cc_mode(CC_FILE) != CC_FMODE ) {
		er = fs_chmod(CC_FILE, CC_FMODE);
		if ( er < E_OK ) return er;
	}
	if ( cc_mode(CC_DIR) != CC_DMODE ) {
		er = fs_chmod(CC_DIR, CC_DMODE);
		if ( er < E_OK ) return er;
	}
	return E_OK;
}

LOCAL void cc_task( INT stacd, void *exinf )
{
	ER	er = E_OK;
	INT	i;

	for ( i = 0; i < CC_TRIES; i++ ) {
		er = cc_put();
		if ( er >= E_OK ) break;
		tk_dly_tsk(CC_RETRY);
	}
	if ( er < E_OK ) {
		DLOG(OB, (UB *)"claude: %s not written (%d)\n", CC_FILE, (INT)er);
	}
	tk_exd_tsk();
}

/* The task that puts /etc/claude-code/CLAUDE.md, started once the system volume is there */
EXPORT ER knl_ob_claude_start( void )
{
	T_CTSK	ct;
	ID	tid;

	if ( cc_started ) return E_OK;
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)cc_task;
	ct.itskpri = 30;		/* low: the file is never urgent */
	ct.stksz = 8 * 1024;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 ) {
		DLOG(OB, (UB *)"claude: the task of %s did not start (%d)\n", CC_FILE, (INT)tid);
		return (ER)tid;
	}
	cc_started = TRUE;
	return tk_sta_tsk(tid, 0);
}
