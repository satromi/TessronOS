/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	so_etc.c
 *	The objects of /etc that say how names are looked up, for the
 *	programs that read them (the C library of a Linux program, design
 *	5.10.13): resolv.conf, the name servers the network settings have
 *	now, hosts, the machine's own names, and hostname, the name the
 *	network settings give the machine (what uname says).
 *
 *	/etc is a plain object of links under "/", as bin and tmp are, made
 *	here when it is not there; resolv.conf and hosts are objects of the
 *	file's form in it, so that a program reads them as files and a
 *	person sees and opens them as objects. Nothing of them is made up
 *	when they are read: resolv.conf is written again by a task of the
 *	kernel's whenever the network's settings change (knl_so_netchg ->
 *	knl_so_etc_kick), and only when what it says changed. hosts is made
 *	once, and a person's own lines in it are kept.
 *
 *	The objects are on the system volume, which is attached after the
 *	stack comes up: until "/" can be written, the task looks again
 *	each ETC_RETRY ms, as the task that keeps dev does.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/fs.h>
#include <ts/so.h>

#define ETC_RETRY	1000
#define ETC_TEXT_MAX	1024

#define ETC_DIR		"/etc"
#define ETC_RESOLV	"/etc/resolv.conf"
#define ETC_HOSTNAME	"/etc/hostname"
#define ETC_HOST_MAX	65		/* a name as uname holds it, the 0 included */
#define ETC_HOSTS	"/etc/hosts"

LOCAL ID	etc_flg = 0;
LOCAL char	etc_last[ETC_TEXT_MAX];	/* what resolv.conf was last written with */
LOCAL BOOL	etc_hosts_done = FALSE;
LOCAL char	etc_last_host[ETC_HOST_MAX + 2];	/* what hostname was last written with */

/* ---------------------------------------------------------------- text */

LOCAL INT put_str( char *b, INT n, CONST char *s )
{
	while ( *s != 0 && n < ETC_TEXT_MAX - 1 ) b[n++] = *s++;
	b[n] = 0;
	return n;
}

LOCAL INT put_dec( char *b, INT n, UINT v )
{
	char	d[12];
	INT	k = 0;

	do { d[k++] = (char)( '0' + v % 10 ); v /= 10; } while ( v != 0 );
	while ( k > 0 && n < ETC_TEXT_MAX - 1 ) b[n++] = d[--k];
	b[n] = 0;
	return n;
}

LOCAL INT put_hex( char *b, INT n, UINT v )
{
	LOCAL CONST char hx[] = "0123456789abcdef";
	char	d[4];
	INT	k = 0;

	do { d[k++] = hx[v & 15]; v >>= 4; } while ( v != 0 );
	while ( k > 0 && n < ETC_TEXT_MAX - 1 ) b[n++] = d[--k];
	b[n] = 0;
	return n;
}

/* An IPv4 address (network byte order) as a.b.c.d */
LOCAL INT put_ip4( char *b, INT n, UW a )
{
	CONST UB *p = (CONST UB *)&a;
	INT	i;

	for ( i = 0; i < 4; i++ ) {
		if ( i > 0 ) n = put_str(b, n, ".");
		n = put_dec(b, n, p[i]);
	}
	return n;
}

/* An IPv6 address as its eight groups, the form every reader takes */
LOCAL INT put_ip6( char *b, INT n, CONST UB *a )
{
	INT	i;

	for ( i = 0; i < 8; i++ ) {
		if ( i > 0 ) n = put_str(b, n, ":");
		n = put_hex(b, n, ( (UINT)a[2 * i] << 8 ) | a[2 * i + 1]);
	}
	return n;
}

LOCAL BOOL zero16( CONST UB *a )
{
	INT	i;

	for ( i = 0; i < 16; i++ ) {
		if ( a[i] != 0 ) return FALSE;
	}
	return TRUE;
}

/* What resolv.conf is to say now */
LOCAL void resolv_text( char *b )
{
	UB	a6[16];
	UW	a4 = 0;
	INT	n = 0, i;

	n = put_str(b, n, "# The name servers of the network settings, written again when they change\n");
	if ( so_getdns(&a4) >= E_OK && a4 != 0 ) {
		n = put_str(b, n, "nameserver ");
		n = put_ip4(b, n, a4);
		n = put_str(b, n, "\n");
	}
	for ( i = 0; i < 2; i++ ) {
		if ( so_getdns6(i, a6) < E_OK || zero16(a6) ) break;
		n = put_str(b, n, "nameserver ");
		n = put_ip6(b, n, a6);
		n = put_str(b, n, "\n");
	}
}

/* ---------------------------------------------------------------- writing */

LOCAL INT str_len( CONST char *s )
{
	INT	n = 0;

	while ( s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL same_str( CONST char *a, CONST char *b )
{
	while ( *a != 0 && *a == *b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == *b );
}

/* The whole of text into path (made when it is not there, flags as fs_open's) */
LOCAL ER put_file( CONST char *path, CONST char *text, UINT flags )
{
	INT	fd, len = str_len(text), w;
	ER	er = E_OK;

	fd = fs_open(path, O_WRONLY | O_CREAT | flags);
	if ( fd < 0 ) return (ER)fd;
	w = fs_write(fd, text, (SZ)len);
	if ( w < 0 ) {
		er = (ER)w;
	} else if ( w != len ) {
		er = EX_IO;
	}
	(void)fs_close(fd);
	return er;
}

/*
 * /etc/hostname: the machine's name as the network settings give it,
 * the one uname tells (design 5.10.15), written when it changed
 */
LOCAL ER hostname_write( void )
{
	char	text[ETC_HOST_MAX + 2];
	INT	n;
	ER	er;

	if ( so_gethostname(text, ETC_HOST_MAX) < E_OK ) return E_OK;
	n = str_len(text);
	text[n] = '\n';
	text[n + 1] = '\0';
	if ( same_str(text, etc_last_host) ) return E_OK;
	er = put_file(ETC_HOSTNAME, text, O_TRUNC);
	if ( er < EX_OK ) return er;
	knl_memcpy(etc_last_host, text, (INT)sizeof(etc_last_host));
	return E_OK;
}

/* /etc and what is in it as the settings say: E_OK, or an error to look again for */
LOCAL ER etc_write( void )
{
	char	text[ETC_TEXT_MAX];
	ER	er;

	er = fs_mkdir(ETC_DIR);
	if ( er < EX_OK && er != EX_EXIST ) return er;
	if ( !etc_hosts_done ) {
		er = put_file(ETC_HOSTS, "127.0.0.1\tlocalhost\n::1\tlocalhost\n", O_EXCL);
		if ( er < EX_OK && er != EX_EXIST ) return er;
		etc_hosts_done = TRUE;
	}
	er = hostname_write();
	if ( er < EX_OK ) return er;
	resolv_text(text);
	if ( same_str(text, etc_last) ) return E_OK;
	er = put_file(ETC_RESOLV, text, O_TRUNC);
	if ( er < EX_OK ) return er;
	knl_memcpy(etc_last, text, (INT)sizeof(etc_last));
	return E_OK;
}

LOCAL void etc_task( INT stacd, void *exinf )
{
	UINT	ptn;
	ER	er, said = 1;		/* no answer yet */

	for ( ;; ) {
		(void)tk_clr_flg(etc_flg, 0);
		er = etc_write();
		if ( er != said ) {		/* each new answer once: why it is not written, and when it is */
			if ( er < E_OK ) {
				DLOG(NET, (UB *)"net: /etc not written yet (%d), looking again\n", (INT)er);
			} else {
				DLOG(NET, (UB *)"net: /etc/resolv.conf and /etc/hosts written\n");
			}
			said = er;
		}
		(void)tk_wai_flg(etc_flg, 1, TWF_ORW, &ptn, ( er < E_OK ) ? ETC_RETRY : TMO_FEVR);
	}
}

LOCAL ER etc_start( void )
{
	T_CFLG	cf;
	T_CTSK	ct;
	ID	flg, tid;

	if ( etc_flg > 0 ) return E_OK;
	knl_memset(&cf, 0, sizeof(cf));
	cf.flgatr = TA_TFIFO | TA_WSGL;
	flg = tk_cre_flg(&cf);
	if ( flg <= 0 ) return (ER)flg;
	knl_memset(&ct, 0, sizeof(ct));
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)etc_task;
	ct.itskpri = 30;		/* low, as the time client's: writing /etc is never urgent */
	ct.stksz = 16 * 1024;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 ) {
		(void)tk_del_flg(flg);
		return (ER)tid;
	}
	etc_flg = flg;
	return tk_sta_tsk(tid, 0);
}

/* The task that keeps /etc, started as the stack comes up; a failure is said, /etc then stays as it is */
EXPORT ER knl_so_etc_start( void )
{
	ER	er = etc_start();

	if ( er < E_OK ) DLOG(NET, (UB *)"net: the task of /etc did not start (%d)\n", (INT)er);
	return er;
}

/* The network's settings changed: resolv.conf is to say so (never waits) */
EXPORT void knl_so_etc_kick( void )
{
	if ( etc_flg > 0 ) (void)tk_set_flg(etc_flg, 1);
}
