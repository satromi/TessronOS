/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	obpwh.c
 *	The hash of a user's password (design 8.7.8): one entry for every
 *	method, and the hashes made one at a time
 *
 *	A user's object keeps the name of the method and its costs beside
 *	the salt and the hash (obuser.c), so each user is checked with what
 *	their hash was made with, and a hash made with another method or
 *	lower costs than the current ones is made again at the next login.
 *
 *	New passwords are hashed with yescrypt (lib/yescrypt), flavour
 *	YESCRYPT_DEFAULTS, without a ROM and without its encryption of the
 *	hash (the key would lie on the same disk as the hashes). PBKDF2 is
 *	known only to check a hash made before, once, at the login that
 *	makes it again.
 *
 *	yescrypt takes its memory for each hash and wipes it before giving
 *	it back (lib/yescrypt/yescrypt-platform.c). Hashes are made one at a
 *	time: whoever asks while one is being made waits for its turn in the
 *	queue of a mutex (TA_TFIFO), so that the memory in use is that of one
 *	hash however many logins are tried at once, without a fixed number
 *	of them. A process's call (ob_login, ob_set_pwd) waits first in the
 *	queue of a second mutex, so that one of them at most is in the queue
 *	of the hashes: a program that asks again and again keeps the
 *	desktop's checks (the screen of the login, the panel of the
 *	administrator's password) waiting for one hash at most, not for all
 *	it asked for.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/proc.h>
#include "obj.h"
#include "../../lib/yescrypt/yescrypt.h"
#include <ts/dlog.h>

typedef struct {
	CONST char	*name;
	BOOL		(*fit)( CONST T_OBPWH *a );	/* whether the method takes these costs */
	ER		(*make)( CONST T_OBPWH *a, CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
				 UB out[OB_PWH_LEN] );
} PWH_METHOD;

/* ---------------------------------------------------------------- yescrypt */

#define YES_MEM_MAX	( 1024 * 1024 * 1024 )	/* the most memory a hash may cost, bytes */

LOCAL BOOL yes_fit( CONST T_OBPWH *a )
{
	/* N a power of two, and at least 4 of it to each thread (YESCRYPT_RW) */
	return (BOOL)( a->p >= 1 && a->p <= 16 && a->n >= 4 * a->p && ( a->n & ( a->n - 1 ) ) == 0
		    && a->r >= 1 && a->r <= 256 && a->t <= 64
		    && (UD)128 * a->r * a->n <= (UD)YES_MEM_MAX );
}

LOCAL ER yes_make( CONST T_OBPWH *a, CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
		   UB out[OB_PWH_LEN] )
{
	yescrypt_local_t	local;
	yescrypt_params_t	prm;
	INT			rc;

	knl_memset(&prm, 0, sizeof(prm));
	prm.flags = YESCRYPT_DEFAULTS;
	prm.N = a->n;
	prm.r = a->r;
	prm.p = a->p;
	prm.t = a->t;
	if ( yescrypt_init_local(&local) != 0 ) {
		return E_SYS;
	}
	rc = yescrypt_kdf(NULL, &local, pw, (size_t)pwlen, salt, (size_t)saltlen, &prm, out, OB_PWH_LEN);
	(void)yescrypt_free_local(&local);	/* the memory wiped and given back */

	/* the costs are checked before (yes_fit): what fails is the memory */
	return ( rc == 0 ) ? E_OK : E_NOMEM;
}

/* ---------------------------------------------------------------- PBKDF2, to check hashes made before */

LOCAL BOOL pbkdf2_fit( CONST T_OBPWH *a )
{
	return (BOOL)( a->t >= 1 && a->t <= 1000000 );
}

LOCAL ER pbkdf2_make( CONST T_OBPWH *a, CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
		      UB out[OB_PWH_LEN] )
{
	knl_ob_pbkdf2(pw, pwlen, salt, saltlen, (INT)a->t, out);
	return E_OK;
}

LOCAL CONST PWH_METHOD pwh_methods[] = {
	{ OB_PWH_YESCRYPT, yes_fit, yes_make },
	{ OB_PWH_PBKDF2, pbkdf2_fit, pbkdf2_make },
};

#define PWH_NMETHOD	( (INT)( sizeof(pwh_methods) / sizeof(pwh_methods[0]) ) )

/*
 * What a new password is hashed with: a login of 0.3 to 0.5 seconds
 * (design 8.7.8). yescrypt spends its time filling and reading its
 * memory, so the memory is as large as the smallest machine (a Raspberry
 * Pi 4 of 1GB) can give for a moment, 64 MiB, and t makes up the rest of
 * the time. The parameters are the same on every machine, so that a
 * volume carried from one machine to another can still be logged in to.
 */
LOCAL CONST T_OBPWH pwh_current = { OB_PWH_YESCRYPT, 16384, 32, 4, 1 };	/* 64 MiB */

LOCAL BOOL same_name( CONST char *a, CONST char *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && a[i] == b[i]; i++ ) ;
	return (BOOL)( a[i] == b[i] );
}

LOCAL CONST PWH_METHOD *pwh_method( CONST T_OBPWH *a )
{
	INT	i;

	for ( i = 0; i < PWH_NMETHOD; i++ ) {
		if ( same_name(pwh_methods[i].name, a->alg) ) {
			return &pwh_methods[i];
		}
	}
	return NULL;
}

/* Bytes wiped, through a pointer the compiler may not leave the stores out of */
EXPORT void knl_ob_wipe( void *p, SZ n )
{
	volatile UB	*v = (volatile UB *)p;
	SZ		i;

	if ( p == NULL ) return;
	for ( i = 0; i < n; i++ ) v[i] = 0;
}

EXPORT void knl_ob_pwh_current( T_OBPWH *a )
{
	*a = pwh_current;
}

/*
 * Whether a hash made with a is to be made again with the current method
 * and costs: another method, less memory, or as much memory and less
 * time. A hash that costs more than the current ones (made on a machine
 * of more memory) is kept.
 */
EXPORT BOOL knl_ob_pwh_stale( CONST T_OBPWH *a )
{
	CONST T_OBPWH	*c = &pwh_current;
	UD		ma = (UD)a->n * a->r, mc = (UD)c->n * c->r;

	return (BOOL)( !same_name(a->alg, c->alg) || ma < mc || ( ma == mc && a->t < c->t ) );
}

/* ---------------------------------------------------------------- one at a time */

LOCAL ID	pwh_mtx = 0;		/* the hashes, one at a time */
LOCAL ID	pwh_prc_mtx = 0;	/* the processes' calls, one at a time in the queue of pwh_mtx */

LOCAL ER pwh_lock_make( ID *p )
{
	T_CMTX	cm;
	ID	m, none = 0;

	if ( __atomic_load_n(p, __ATOMIC_ACQUIRE) > 0 ) {
		return E_OK;
	}
	cm.exinf = NULL;
	cm.mtxatr = TA_TFIFO;
	m = tk_cre_mtx(&cm);
	if ( m <= 0 ) {
		DLOG(OB, (UB *)"obpwh: a lock of the password hashes cannot be made (%d)\n", (INT)m);
		return ( m < E_OK ) ? (ER)m : E_SYS;
	}
	if ( !__atomic_compare_exchange_n(p, &none, m, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ) {
		tk_del_mtx(m);
	}
	return E_OK;
}

/*
 * The locks made as the object manager starts (knl_ob_seal_init): a
 * kernel object made by a process's task in its call would be the
 * process's, and go when it ends
 */
EXPORT ER knl_ob_pwh_init( void )
{
	ER	er = pwh_lock_make(&pwh_mtx);

	return ( er < E_OK ) ? er : pwh_lock_make(&pwh_prc_mtx);
}

/*
 * The hash of pw with salt by the method and costs of a, into out. E_PAR
 * for costs the method does not take or a salt shorter than
 * OB_PWH_SALT_MIN, E_NOSPT for a method not known, E_NOMEM when the
 * memory it costs is not there.
 */
EXPORT ER knl_ob_pwh_make( CONST T_OBPWH *a, CONST UB *pw, SZ pwlen, CONST UB *salt, SZ saltlen,
			   UB out[OB_PWH_LEN] )
{
	CONST PWH_METHOD	*me;
	SYSTIM			t0, t1;
	BOOL			prc;
	ER			er;

	if ( a == NULL || ( pw == NULL && pwlen != 0 ) || pwlen < 0 || salt == NULL || out == NULL ) {
		return E_PAR;
	}
	me = pwh_method(a);
	if ( me == NULL ) {
		return E_NOSPT;
	}
	if ( saltlen < OB_PWH_SALT_MIN || saltlen > OB_PWH_SALT_MAX || !me->fit(a) ) {
		return E_PAR;
	}
	er = knl_ob_pwh_init();
	if ( er < E_OK ) {
		return er;
	}
	prc = (BOOL)( ts_get_pid() > 0 );
	if ( prc ) {
		er = tk_loc_mtx(pwh_prc_mtx, TMO_FEVR);
		if ( er < E_OK ) {
			return er;
		}
	}
	er = tk_loc_mtx(pwh_mtx, TMO_FEVR);
	if ( er < E_OK ) {
		if ( prc ) tk_unl_mtx(pwh_prc_mtx);
		return er;
	}
	(void)tk_get_otm(&t0);
	er = me->make(a, pw, pwlen, salt, saltlen, out);
	(void)tk_get_otm(&t1);
	tk_unl_mtx(pwh_mtx);
	if ( prc ) tk_unl_mtx(pwh_prc_mtx);
	if ( a->n > 0 ) {
		/* the time of a hash that costs memory: what the costs of each machine are set by */
		DLOG(OB, (UB *)"obpwh: %s N=%d r=%d t=%d p=%d: %d ms (%d)\n", a->alg, (INT)a->n, (INT)a->r,
			  (INT)a->t, (INT)a->p, (INT)( t1.lo - t0.lo ), (INT)er);
	}
	if ( er < E_OK ) {
		knl_ob_wipe(out, OB_PWH_LEN);
	}
	return er;
}
